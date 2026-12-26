/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Zilog Z80 SIO serial controller (also made as the UA 8560 D).
 *
 *          The asynchronous mode is complete. In the synchronous modes the
 *          registers work, but no data is transferred.
 *
 *          Zilog, Z80 SIO Technical Manual.
 *
 * Authors: Falk Ahlendorf
 *
 *          Copyright 2026 Falk Ahlendorf.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/plat_unused.h>
#include <86box/char.h>
#include <86box/serial.h>
#include <86box/z80sio.h>

#define RR0_RX_AVAIL    0x01
#define RR0_INT_PENDING 0x02
#define RR0_TX_EMPTY    0x04
#define RR0_DCD         0x08
#define RR0_CTS         0x20
#define RR0_TX_UNDERRUN 0x40
#define RR0_EXT_BITS    (RR0_DCD | RR0_CTS)

#define RR1_ALL_SENT    0x01
#define RR1_RESIDUE     0x06
#define RR1_OVERRUN     0x20

#define WR1_EXT_IE      0x01
#define WR1_TX_IE       0x02
#define WR1_STATUS_VEC  0x04 /* channel B */
#define WR1_RX_MODE     0x18
#define WR1_RX_OFF      0x00
#define WR1_RX_FIRST    0x08

#define WR3_RX_EN       0x01
#define WR3_AUTO        0x20

#define WR5_RTS         0x02
#define WR5_TX_EN       0x08
#define WR5_BREAK       0x10
#define WR5_DTR         0x80

#define RX_FIFO_SIZE    3
#define IDLE_POLL_US    1000.0
#define MIN_POLL_US     100.0

/* Interrupt sources of a channel, in the order of their priority. */
enum {
    INT_RX = 0, /* received character or special receive condition */
    INT_TX,
    INT_EXT,
    INT_SOURCES
};

typedef struct z80sio_ch_t {
    z80sio_t *sio;

    uint8_t wr[8];

    uint8_t rx_fifo[RX_FIFO_SIZE];
    uint8_t rx_count;
    uint8_t rx_overrun; /* latched until an error reset */
    uint8_t rx_armed;   /* interrupt on the first character */

    uint8_t tx_data;
    uint8_t tx_full; /* tx_data waits for the shift register */
    uint8_t tx_shift;
    uint8_t tx_busy; /* the shift register is sending */

    uint8_t ext_latched;
    uint8_t ext_state;   /* RR0_EXT_BITS as RR0 shows them */
    uint8_t pending;     /* 1 << INT_* */
    uint8_t in_service;  /* 1 << INT_* */

    double   clock;
    uint32_t modem;     /* lines driven by an in-machine device */
    uint8_t  modem_set; /* set once a device drives them */
    uint32_t loop_lines;

    pc_timer_t tx_timer;
    pc_timer_t poll_timer;

    serial_endpoint_t ep;
} z80sio_ch_t;

struct z80sio_t {
    z80sio_ch_t ch[2];

    uint8_t loopback;
    uint8_t int_level;

    void (*int_cb)(void *priv, int level);
    void *int_priv;
};

static void tx_start(z80sio_ch_t *ch);

/*
 * Interrupts
 */

/* The first request in the order channel A, channel B that no interrupt in
   service blocks. Returns its number, or -1. */
static int
int_find(const z80sio_t *dev)
{
    for (int i = 0; i < (2 * INT_SOURCES); i++) {
        const z80sio_ch_t *ch  = &dev->ch[i / INT_SOURCES];
        const uint8_t      bit = 1 << (i % INT_SOURCES);

        if (ch->in_service & bit)
            break;
        if (ch->pending & bit)
            return i;
    }

    return -1;
}

static void
int_update(z80sio_t *dev)
{
    const uint8_t level = (int_find(dev) >= 0);

    if (level != dev->int_level) {
        dev->int_level = level;
        if (dev->int_cb != NULL)
            dev->int_cb(dev->int_priv, level);
    }
}

static uint8_t
int_vector(const z80sio_t *dev, int num)
{
    uint8_t vector = dev->ch[Z80SIO_CH_B].wr[2];
    uint8_t code   = 3; /* special receive condition of channel B: no request */

    if (!(dev->ch[Z80SIO_CH_B].wr[1] & WR1_STATUS_VEC))
        return vector;

    if (num >= 0) {
        const z80sio_ch_t *ch = &dev->ch[num / INT_SOURCES];

        switch (num % INT_SOURCES) {
            case INT_RX:
                code = ch->rx_overrun ? 3 : 2;
                break;
            case INT_TX:
                code = 0;
                break;
            default:
                code = 1;
                break;
        }
        if (num < INT_SOURCES)
            code |= 4;
    }

    return (vector & 0xf1) | (code << 1);
}

static void
rx_int_update(z80sio_ch_t *ch)
{
    const uint8_t mode   = ch->wr[1] & WR1_RX_MODE;
    int           active = 0;

    if (mode == WR1_RX_FIRST)
        active = (ch->rx_count && ch->rx_armed) || ch->rx_overrun;
    else if (mode != WR1_RX_OFF)
        active = ch->rx_count || ch->rx_overrun;

    if (active)
        ch->pending |= 1 << INT_RX;
    else
        ch->pending &= ~(1 << INT_RX);
}

/*
 * Modem lines
 */

static uint32_t
modem_read(z80sio_ch_t *ch)
{
    const serial_backend_t *be = ch->ep.be;

    if (ch->sio->loopback) {
        uint32_t lines = ch->loop_lines;

        if (ch->wr[5] & WR5_RTS)
            lines |= CHAR_COM_CTS;
        if (ch->wr[5] & WR5_DTR)
            lines |= CHAR_COM_DSR;
        return lines;
    }

    if (ch->modem_set)
        return ch->modem;
    /* An open V.24 input is off. */
    if (be == NULL)
        return 0;
    if (be->status != NULL)
        return be->status(be->priv);

    return CHAR_COM_CTS | CHAR_COM_DSR | CHAR_COM_DCD;
}

/* The first change of an input freezes the bits in RR0 until the program
   resets the external/status interrupt. */
static void
ext_update(z80sio_ch_t *ch)
{
    const uint32_t lines = modem_read(ch);
    uint8_t        state = 0;

    if (lines & CHAR_COM_CTS)
        state |= RR0_CTS;
    if (lines & CHAR_COM_DCD)
        state |= RR0_DCD;

    if (ch->ext_latched || (state == ch->ext_state))
        return;

    ch->ext_state   = state;
    ch->ext_latched = 1;
    if (ch->wr[1] & WR1_EXT_IE)
        ch->pending |= 1 << INT_EXT;
}

static void
lines_update(z80sio_ch_t *ch)
{
    const serial_backend_t *be    = ch->ep.be;
    uint32_t                flags = 0;

    if ((be == NULL) || (be->control == NULL))
        return;

    if (!ch->sio->loopback) {
        if (ch->wr[5] & WR5_DTR)
            flags |= CHAR_COM_DTR;
        if (ch->wr[5] & WR5_RTS)
            flags |= CHAR_COM_RTS;
        if (ch->wr[5] & WR5_BREAK)
            flags |= CHAR_COM_BREAK;
    }

    be->control(be->priv, flags);
}

/*
 * Character format
 */

/* 00 = 5, 01 = 7, 10 = 6, 11 = 8 bits */
static int
data_bits(uint8_t code)
{
    static const uint8_t bits[4] = { 5, 7, 6, 8 };

    return bits[code & 3];
}

static double
bit_us(const z80sio_ch_t *ch)
{
    static const uint8_t factor[4] = { 1, 16, 32, 64 };

    return (ch->clock > 0.0) ? ((factor[ch->wr[4] >> 6] * 1000000.0) / ch->clock) : 0.0;
}

/* Length of a character, 0 in a synchronous mode or without a clock. */
static double
char_us(const z80sio_ch_t *ch, int bits)
{
    static const double stop[4] = { 0.0, 1.0, 1.5, 2.0 };
    const uint8_t       code    = (ch->wr[4] >> 2) & 3;

    if (!code)
        return 0.0;

    return bit_us(ch) * (1 + bits + (ch->wr[4] & 1) + stop[code]);
}

static void
format_update(z80sio_ch_t *ch)
{
    const serial_backend_t *be     = ch->ep.be;
    const double            us     = bit_us(ch);
    int                     parity = 0;

    if ((be == NULL) || (be->set_format == NULL) || (us <= 0.0) || !(ch->wr[4] & 0x0c))
        return;

    if (ch->wr[4] & 1)
        parity = (ch->wr[4] & 2) ? CHAR_COM_PARITY_EVEN : CHAR_COM_PARITY_ODD;

    be->set_format(be->priv, (int) ((1000000.0 / us) + 0.5), data_bits(ch->wr[5] >> 5),
                   parity, ((ch->wr[4] & 0x0c) == 0x04) ? 1 : 2);
}

/*
 * Receiver
 */

static int
rx_enabled(const z80sio_ch_t *ch)
{
    return (ch->wr[3] & WR3_RX_EN) && (ch->wr[4] & 0x0c) &&
           (!(ch->wr[3] & WR3_AUTO) || (ch->ext_state & RR0_DCD));
}

static void
rx_char(z80sio_ch_t *ch, uint8_t val)
{
    if (!rx_enabled(ch))
        return;

    /* The unused bits of a short character read as ones. */
    val |= (uint8_t) (0xff << data_bits(ch->wr[3] >> 6));

    if (ch->rx_count == RX_FIFO_SIZE) {
        ch->rx_fifo[RX_FIFO_SIZE - 1] = val;
        ch->rx_overrun                = 1;
    } else
        ch->rx_fifo[ch->rx_count++] = val;

    rx_int_update(ch);
    int_update(ch->sio);
}

static void
poll_schedule(z80sio_ch_t *ch)
{
    double us = char_us(ch, data_bits(ch->wr[3] >> 6));

    if (us <= 0.0)
        us = IDLE_POLL_US;
    else if (us < MIN_POLL_US)
        us = MIN_POLL_US;

    timer_set_delay_u64(&ch->poll_timer, (uint64_t) (us * (double) TIMER_USEC));
}

/* Once per character: takes the next one from the host and looks at the modem
   lines. A character is only taken when there is room for it, so that a slow
   program cannot lose data the host could keep. */
static void
rx_poll(void *priv)
{
    z80sio_ch_t            *ch = (z80sio_ch_t *) priv;
    const serial_backend_t *be = ch->ep.be;

    ext_update(ch);

    if (!ch->sio->loopback && (be != NULL) && (be->read_byte != NULL) && (ch->clock > 0.0) &&
        rx_enabled(ch) && (ch->rx_count < RX_FIFO_SIZE)) {
        const int val = be->read_byte(be->priv);

        if (val >= 0)
            rx_char(ch, (uint8_t) val);
    }

    tx_start(ch); /* CTS may have released it */
    int_update(ch->sio);
    poll_schedule(ch);
}

/*
 * Transmitter
 */

static void
tx_start(z80sio_ch_t *ch)
{
    const int    bits = data_bits(ch->wr[5] >> 5);
    const double us   = char_us(ch, bits);

    if (ch->tx_busy || !ch->tx_full || !(ch->wr[5] & WR5_TX_EN) || (us <= 0.0) ||
        ((ch->wr[3] & WR3_AUTO) && !(ch->ext_state & RR0_CTS)))
        return;

    ch->tx_shift = ch->tx_data & (0xff >> (8 - bits));
    ch->tx_busy  = 1;
    ch->tx_full  = 0;
    if (ch->wr[1] & WR1_TX_IE)
        ch->pending |= 1 << INT_TX;

    timer_set_delay_u64(&ch->tx_timer, (uint64_t) (us * (double) TIMER_USEC));
}

static void
tx_done(void *priv)
{
    z80sio_ch_t            *ch = (z80sio_ch_t *) priv;
    const serial_backend_t *be = ch->ep.be;

    ch->tx_busy = 0;

    if (ch->sio->loopback)
        rx_char(ch, ch->tx_shift);
    else if ((be != NULL) && (be->write_byte != NULL))
        be->write_byte(be->priv, ch->tx_shift);

    tx_start(ch);
    int_update(ch->sio);
}

/*
 * Registers
 */

static void
channel_reset(z80sio_ch_t *ch)
{
    const uint8_t vector = ch->wr[2];

    timer_disable(&ch->tx_timer);

    memset(ch->wr, 0, sizeof(ch->wr));
    ch->wr[2]       = vector;
    ch->rx_count    = 0;
    ch->rx_overrun  = 0;
    ch->rx_armed    = 0;
    ch->tx_full     = 0;
    ch->tx_busy     = 0;
    ch->ext_latched = 0;
    ch->ext_state   = 0;
    ch->pending     = 0;
    ch->in_service  = 0;

    ext_update(ch);
    ch->ext_latched = 0;
    lines_update(ch);
}

static void
command(z80sio_ch_t *ch, uint8_t val)
{
    z80sio_t *dev = ch->sio;

    switch ((val >> 3) & 7) {
        case 2: /* reset external/status interrupts */
            ch->ext_latched = 0;
            ch->pending &= ~(1 << INT_EXT);
            ext_update(ch);
            break;
        case 3: /* channel reset */
            channel_reset(ch);
            break;
        case 4: /* enable interrupt on the next character */
            ch->rx_armed = 1;
            rx_int_update(ch);
            break;
        case 5: /* reset transmitter interrupt */
            ch->pending &= ~(1 << INT_TX);
            break;
        case 6: /* error reset */
            ch->rx_overrun = 0;
            rx_int_update(ch);
            break;
        case 7: /* return from interrupt, for both channels */
            if (ch != &dev->ch[Z80SIO_CH_A])
                break;
            for (int i = 0; i < (2 * INT_SOURCES); i++) {
                const uint8_t bit = 1 << (i % INT_SOURCES);

                if (dev->ch[i / INT_SOURCES].in_service & bit) {
                    dev->ch[i / INT_SOURCES].in_service &= ~bit;
                    break;
                }
            }
            break;
        default: /* null, or for SDLC only */
            break;
    }
}

uint8_t
z80sio_read(z80sio_t *dev, int num, int control)
{
    z80sio_ch_t  *ch  = &dev->ch[num];
    const uint8_t reg = ch->wr[0] & 7;
    uint8_t       ret = 0xff;

    if (!control) {
        ret = ch->rx_fifo[0];
        if (ch->rx_count) {
            ch->rx_count--;
            memmove(&ch->rx_fifo[0], &ch->rx_fifo[1], RX_FIFO_SIZE - 1);
        }
        ch->rx_armed = 0;
        rx_int_update(ch);
        int_update(dev);
        return ret;
    }

    ch->wr[0] = 0;
    switch (reg) {
        case 0:
            ret = RR0_TX_UNDERRUN | ch->ext_state;
            if (ch->rx_count)
                ret |= RR0_RX_AVAIL;
            if (!ch->tx_full)
                ret |= RR0_TX_EMPTY;
            if ((num == Z80SIO_CH_A) && (dev->ch[0].pending || dev->ch[1].pending))
                ret |= RR0_INT_PENDING;
            break;
        case 1:
            ret = RR1_RESIDUE;
            if (!ch->tx_full && !ch->tx_busy)
                ret |= RR1_ALL_SENT;
            if (ch->rx_overrun)
                ret |= RR1_OVERRUN;
            break;
        case 2:
            if (num == Z80SIO_CH_B)
                ret = int_vector(dev, int_find(dev));
            break;
        default:
            break;
    }

    return ret;
}

void
z80sio_write(z80sio_t *dev, int num, int control, uint8_t val)
{
    z80sio_ch_t  *ch  = &dev->ch[num];
    const uint8_t reg = ch->wr[0] & 7;

    if (!control) {
        ch->tx_data = val;
        ch->tx_full = 1;
        ch->pending &= ~(1 << INT_TX);
        tx_start(ch);
        int_update(dev);
        return;
    }

    ch->wr[0] = 0;
    if (reg == 0) {
        ch->wr[0] = val & 7;
        command(ch, val);
    } else {
        const uint8_t changed = ch->wr[reg] ^ val;

        ch->wr[reg] = val;
        switch (reg) {
            case 1:
                if (!(val & WR1_EXT_IE))
                    ch->pending &= ~(1 << INT_EXT);
                if (!(val & WR1_TX_IE))
                    ch->pending &= ~(1 << INT_TX);
                if ((val & WR1_RX_MODE) == WR1_RX_FIRST)
                    ch->rx_armed = 1;
                rx_int_update(ch);
                break;
            case 3:
                poll_schedule(ch);
                break;
            case 4:
                format_update(ch);
                poll_schedule(ch);
                break;
            case 5:
                if (changed & 0x60)
                    format_update(ch);
                lines_update(ch);
                if (dev->loopback)
                    ext_update(ch);
                tx_start(ch);
                break;
            default:
                break;
        }
    }

    int_update(dev);
}

uint8_t
z80sio_iack(z80sio_t *dev)
{
    const int num = int_find(dev);
    uint8_t   ret;

    if (num < 0)
        return 0xff;

    ret = int_vector(dev, num);
    dev->ch[num / INT_SOURCES].in_service |= 1 << (num % INT_SOURCES);
    int_update(dev);

    return ret;
}

/*
 * Board side
 */

void
z80sio_set_int_callback(z80sio_t *dev, void (*int_cb)(void *priv, int level), void *priv)
{
    dev->int_cb   = int_cb;
    dev->int_priv = priv;
}

void
z80sio_set_clock(z80sio_t *dev, int num, double hz)
{
    z80sio_ch_t *ch = &dev->ch[num];

    if (ch->clock == hz)
        return;

    ch->clock = hz;
    format_update(ch);
    poll_schedule(ch);
    tx_start(ch);
    int_update(dev);
}

void
z80sio_set_loopback(z80sio_t *dev, int on, uint32_t lines_a, uint32_t lines_b)
{
    dev->loopback                   = !!on;
    dev->ch[Z80SIO_CH_A].loop_lines = lines_a;
    dev->ch[Z80SIO_CH_B].loop_lines = lines_b;

    for (int i = 0; i < 2; i++) {
        ext_update(&dev->ch[i]);
        lines_update(&dev->ch[i]);
    }
    int_update(dev);
}

uint32_t
z80sio_get_modem(z80sio_t *dev, int num)
{
    return modem_read(&dev->ch[num]);
}

serial_endpoint_t *
z80sio_endpoint(z80sio_t *dev, int num)
{
    return &dev->ch[num].ep;
}

/*
 * What an in-machine device can do to a channel
 */

static int
ep_can_receive(void *priv)
{
    const z80sio_ch_t *ch = (z80sio_ch_t *) priv;

    return !ch->sio->loopback && rx_enabled(ch) && (ch->rx_count < RX_FIFO_SIZE);
}

static void
ep_receive(void *priv, uint8_t val)
{
    z80sio_ch_t *ch = (z80sio_ch_t *) priv;

    if (!ch->sio->loopback)
        rx_char(ch, val);
}

static void
ep_set_line(void *priv, uint32_t line, int on)
{
    z80sio_ch_t *ch = (z80sio_ch_t *) priv;

    ch->modem_set = 1;
    if (on)
        ch->modem |= line;
    else
        ch->modem &= ~line;

    ext_update(ch);
    int_update(ch->sio);
}

static int
ep_get_line(void *priv, uint32_t line)
{
    z80sio_ch_t *ch = (z80sio_ch_t *) priv;

    if (line == CHAR_COM_RTS)
        return !!(ch->wr[5] & WR5_RTS);
    if (line == CHAR_COM_DTR)
        return !!(ch->wr[5] & WR5_DTR);

    return !!(modem_read(ch) & line);
}

static const serial_port_ops_t z80sio_ops = {
    .can_receive = ep_can_receive,
    .receive     = ep_receive,
    .set_line    = ep_set_line,
    .get_line    = ep_get_line
};

static void
ep_attached(void *priv)
{
    z80sio_ch_t *ch = (z80sio_ch_t *) priv;

    if (ch->ep.be == NULL) {
        ch->modem     = 0;
        ch->modem_set = 0;
    }
    lines_update(ch);
    format_update(ch);
}

void
z80sio_reset(z80sio_t *dev)
{
    for (int i = 0; i < 2; i++) {
        channel_reset(&dev->ch[i]);
        poll_schedule(&dev->ch[i]);
    }
    int_update(dev);
}

static void
z80sio_device_reset(void *priv)
{
    z80sio_reset((z80sio_t *) priv);
}

static void *
z80sio_init(UNUSED(const device_t *info))
{
    z80sio_t *dev = (z80sio_t *) calloc(1, sizeof(z80sio_t));

    for (int i = 0; i < 2; i++) {
        z80sio_ch_t *ch = &dev->ch[i];

        ch->sio = dev;
        serial_endpoint_init(&ch->ep, ch, &z80sio_ops);
        ch->ep.on_attach = ep_attached;
        timer_add(&ch->tx_timer, tx_done, ch, 0);
        timer_add(&ch->poll_timer, rx_poll, ch, 0);
    }

    z80sio_reset(dev);

    return dev;
}

static void
z80sio_close(void *priv)
{
    z80sio_t *dev = (z80sio_t *) priv;

    for (int i = 0; i < 2; i++) {
        timer_disable(&dev->ch[i].tx_timer);
        timer_disable(&dev->ch[i].poll_timer);
    }

    free(dev);
}

const device_t z80sio_device = {
    .name          = "Zilog Z80 SIO",
    .internal_name = "z80sio",
    .flags         = 0,
    .local         = 0,
    .init          = z80sio_init,
    .close         = z80sio_close,
    .reset         = z80sio_device_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
