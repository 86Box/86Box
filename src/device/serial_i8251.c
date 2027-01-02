/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the Intel 8251A UART.
 *
 *          Based on Intel 8251 emulation in MAME
 *          (src/devices/machine/i8251.cpp),
 *          copyright-holders: smf, Robbbert.
 *
 *          Only the asynchronous mode is modelled; the synchronous mode's
 *          sync characters are accepted and discarded. Transmit and receive
 *          timing comes from the TxC/RxC rate supplied by the machine, which
 *          on the Tandy 2000 is an 8253 channel.
 *
 * Authors: WNT50, <wnt2195@gmail.com>
 *
 *          Copyright 2026 WNT50.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/pic.h>
#include <86box/char.h>
#include <86box/serial.h>
#include <86box/plat_unused.h>

#ifdef ENABLE_I8251_LOG
int i8251_do_log = ENABLE_I8251_LOG;

static void
i8251_log(const char *fmt, ...)
{
    va_list ap;

    if (i8251_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define i8251_log(fmt, ...)
#endif

/* `device_t.local` carries the COM port index in the low byte (0xff = the
   board owns the chip, no COM port), the same convention the SCN2661 uses. */
#define I8251_PORT_NONE 0xff

typedef struct i8251_t {
    uint8_t mode;
    uint8_t command;
    uint8_t tx_data;
    uint8_t rx_data;

    int expect_mode; /* the next control write is a mode word */
    int rx_ready;
    int txrdy;
    int txe;
    int tx_shifting; /* the shift register holds a character */

    int pe; /* error flags, cleared by the ER command bit */
    int oe;
    int fe;

    int cts; /* CTS input, idle asserted (the pin is active low) */

    int port; /* COM port this chip is wired to */

    double clock; /* TxC/RxC in Hz, 0 = not programmed */

    int irq_mask; /* IRQ line as a PIC bit mask, 0 = not connected */

    /* Status-change callbacks for a board that gates the interrupt itself
       (the PC-98 enables sit in the system PPI, not in the command word). */
    void         *cb_opaque;
    i8251_line_cb rxrdy_cb;
    i8251_line_cb txrdy_cb;
    i8251_line_cb txempty_cb;

    /* The chip's end of the seam; it owns the backend storage. */
    serial_endpoint_t       ep;

    uint32_t modem;     /* modem lines driven by an in-machine device */
    uint8_t  modem_set; /* set once a device drives them */

    pc_timer_t rx_timer;
    pc_timer_t tx_timer;
    pc_timer_t tx_done_timer;
} i8251_t;

/* Fire the board's status callbacks on any RXRDY/TXRDY/TXEMPTY transition. */
static void
i8251_publish(i8251_t *dev, int old_rx_ready, int old_txrdy, int old_txe)
{
    if (old_rx_ready != dev->rx_ready) {
        if (dev->rxrdy_cb != NULL)
            dev->rxrdy_cb(dev->cb_opaque, dev->rx_ready);
    }
    if (old_txrdy != dev->txrdy) {
        if (dev->txrdy_cb != NULL)
            dev->txrdy_cb(dev->cb_opaque, dev->txrdy);
    }
    if (old_txe != dev->txe) {
        if (dev->txempty_cb != NULL)
            dev->txempty_cb(dev->cb_opaque, dev->txe);
    }
}

static void
i8251_update_irq(i8251_t *dev)
{
    /* The ready flags stay visible in the status register regardless of the
       enables; only the interrupt output is gated by them (and by CTS on the
       transmit side, the pin semantics), so that an idle transmitter cannot
       hold the line into the 8259 forever. */
    int active = (dev->rx_ready && (dev->command & 0x04)) ||
                 (dev->txrdy && (dev->command & 0x01) && dev->cts);

    if (dev->irq_mask == 0)
        return;

    if (active)
        picint(dev->irq_mask);
    else
        picintc(dev->irq_mask);
}

static int
i8251_baud_factor(const i8251_t *dev)
{
    switch (dev->mode & 0x03) {
        case 0x01:
            return 1;
        case 0x03:
            return 64;
        default:
            /* 00 selects synchronous mode, which the clock is not scaled for. */
            return 16;
    }
}

static int
i8251_data_bits(const i8251_t *dev)
{
    return 5 + ((dev->mode >> 2) & 0x03);
}

static int
i8251_stop_bits(const i8251_t *dev)
{
    switch ((dev->mode >> 6) & 0x03) {
        case 0x02:
            return 2; /* 1.5 stop bits, rounded up for the host backend */
        case 0x03:
            return 2;
        default:
            return 1;
    }
}

static int
i8251_char_bits(const i8251_t *dev)
{
    return 1 + i8251_data_bits(dev) + i8251_stop_bits(dev) + ((dev->mode & 0x10) ? 1 : 0);
}

static double
i8251_bit_period(const i8251_t *dev)
{
    double hz = dev->clock;

    /* Keep the port usable while the guest has not programmed its clock yet. */
    if (hz < 1.0)
        hz = 153600.0;

    return ((double) i8251_baud_factor(dev) * 1000000.0) / hz;
}

static void
i8251_update_backend(i8251_t *dev)
{
    double  hz;
    uint8_t parity;

    if ((dev->ep.be == NULL) || (dev->ep.be->set_format == NULL))
        return;

    hz = dev->clock;
    if (hz < 1.0)
        hz = 153600.0;

    if (dev->mode & 0x10)
        parity = (dev->mode & 0x20) ? CHAR_COM_PARITY_EVEN : CHAR_COM_PARITY_ODD;
    else
        parity = 0;

    dev->ep.be->set_format(dev->ep.be->priv, (int) ((hz / (double) i8251_baud_factor(dev)) + 0.5),
                        (int) i8251_data_bits(dev), parity, (int) i8251_stop_bits(dev));
}

/* Called by the seam after a backend is installed or released. */
static void i8251_update_lines(i8251_t *dev);

static void
i8251_backend_changed(void *priv)
{
    i8251_t *dev = (i8251_t *) priv;

    i8251_update_lines(dev);
    /* A backend attached after the guest set the chip up still needs the
       character format and bit rate. */
    i8251_update_backend(dev);
}

/* ---- device side: what an in-machine device can do to this chip --------- */

static void
i8251_chip_receive(void *priv, uint8_t byte)
{
    i8251_t *dev = (i8251_t *) priv;
    int      old_rx_ready = dev->rx_ready;

    /* Overrun: the new character replaces the lost one and the flag is set. */
    if (dev->rx_ready)
        dev->oe = 1;

    dev->rx_ready = 1;
    dev->rx_data  = byte;
    i8251_update_irq(dev);
    i8251_publish(dev, old_rx_ready, dev->txrdy, dev->txe);
}

static int
i8251_chip_can_receive(void *priv)
{
    i8251_t *dev = (i8251_t *) priv;

    /* A device pushing through the endpoint must not consume its byte when
       the receiver is disabled: i8251_receive() would drop it. */
    return !dev->rx_ready && (dev->command & 0x04);
}

static void
i8251_chip_set_line(void *priv, uint32_t line, int on)
{
    i8251_t *dev = (i8251_t *) priv;

    dev->modem_set = 1;

    if (on)
        dev->modem |= line;
    else
        dev->modem &= ~line;
}

static int
i8251_chip_get_line(void *priv, uint32_t line)
{
    i8251_t *dev = (i8251_t *) priv;

    if (line == CHAR_COM_RTS)
        return (dev->command & 0x20) ? 1 : 0;
    if (line == CHAR_COM_DTR)
        return (dev->command & 0x02) ? 1 : 0;

    return (dev->modem & line) ? 1 : 0;
}

static const serial_port_ops_t i8251_chip_ops = {
    .can_receive = i8251_chip_can_receive,
    .set_line    = i8251_chip_set_line,
    .get_line    = i8251_chip_get_line,
    .receive     = i8251_chip_receive
};

static void
i8251_update_lines(i8251_t *dev)
{
    uint32_t flags = 0;

    if ((dev->ep.be == NULL) || (dev->ep.be->control == NULL))
        return;

    if (dev->command & 0x02)
        flags |= CHAR_COM_DTR;
    if (dev->command & 0x20)
        flags |= CHAR_COM_RTS;
    if (dev->command & 0x08)
        flags |= CHAR_COM_BREAK;

    dev->ep.be->control(dev->ep.be->priv, flags);
}

static void
i8251_reset_state(i8251_t *dev)
{
    int old_rx_ready = dev->rx_ready;
    int old_txrdy    = dev->txrdy;
    int old_txe      = dev->txe;

    dev->mode        = 0x00;
    dev->command     = 0x00;
    dev->expect_mode = 1;
    dev->rx_ready    = 0;
    dev->txrdy       = 1;
    dev->txe         = 1;
    dev->tx_shifting = 0;
    dev->cts         = 1;
    dev->pe          = 0;
    dev->oe          = 0;
    dev->fe          = 0;

    timer_disable(&dev->tx_timer);
    timer_disable(&dev->tx_done_timer);

    i8251_update_irq(dev);
    i8251_publish(dev, old_rx_ready, old_txrdy, old_txe);
}

/* The byte moves to the shift register, so the buffer is free again.  A status
   callback may refill it at once, so the byte goes out first. */
static void
i8251_tx_shift(i8251_t *dev)
{
    int old_txrdy = dev->txrdy;

    dev->tx_shifting = 1;
    dev->txrdy       = 1;
    if ((dev->ep.be != NULL) && (dev->ep.be->write_byte != NULL))
        dev->ep.be->write_byte(dev->ep.be->priv, dev->tx_data);

    i8251_update_irq(dev);
    i8251_publish(dev, dev->rx_ready, old_txrdy, dev->txe);
}

static void
i8251_tx_done(void *priv)
{
    i8251_t *dev = (i8251_t *) priv;
    int      old_txe = dev->txe;

    if (!dev->txrdy) {
        /* Another byte is waiting, and follows without a gap. */
        timer_advance_u64(&dev->tx_done_timer,
                          (uint64_t) ((double) i8251_char_bits(dev) * i8251_bit_period(dev) * TIMER_USEC));
        i8251_tx_shift(dev);
        return;
    }

    dev->tx_shifting = 0;
    dev->txe         = 1;
    i8251_update_irq(dev);
    i8251_publish(dev, dev->rx_ready, dev->txrdy, old_txe);
}

static void
i8251_tx_start(void *priv)
{
    i8251_t *dev  = (i8251_t *) priv;
    int      bits = i8251_char_bits(dev) - 1;

    if (bits < 1)
        bits = 1;
    timer_set_delay_u64(&dev->tx_done_timer,
                        (uint64_t) ((double) bits * i8251_bit_period(dev) * TIMER_USEC));
    i8251_tx_shift(dev);
}

/* The backend is polled once per bit, as the 16550 does, and after a character
   once the line could have carried the next one.  With nothing to read from, or
   the receiver off, once per ms is enough; the limits keep odd clock settings
   from flooding the timers or stopping the poll. */
#define I8251_RX_PERIOD_IDLE 1000.0
#define I8251_RX_PERIOD_MIN  8.0
#define I8251_RX_PERIOD_MAX  1000000.0

static void
i8251_rx_poll(void *priv)
{
    i8251_t *dev    = (i8251_t *) priv;
    double   period = I8251_RX_PERIOD_IDLE;

    if ((dev->command & 0x04) && (dev->ep.be != NULL) && (dev->ep.be->read_byte != NULL)) {
        int byte = dev->rx_ready ? -1 : dev->ep.be->read_byte(dev->ep.be->priv);

        if (i8251_bit_period(dev) < period)
            period = i8251_bit_period(dev);

        if (byte >= 0) {
            int old_rx_ready = dev->rx_ready;

            period        = i8251_bit_period(dev) * (double) i8251_char_bits(dev);
            dev->rx_data  = (uint8_t) byte;
            dev->rx_ready = 1;
            i8251_update_irq(dev);
            i8251_publish(dev, old_rx_ready, dev->txrdy, dev->txe);
        }
    }

    if (period < I8251_RX_PERIOD_MIN)
        period = I8251_RX_PERIOD_MIN;
    else if (period > I8251_RX_PERIOD_MAX)
        period = I8251_RX_PERIOD_MAX;
    timer_advance_u64(&dev->rx_timer, (uint64_t) (period * (double) TIMER_USEC));
}

/* Compose the status byte; no side effects, also used by i8251_get_status(). */
static uint8_t
i8251_compose_status(i8251_t *dev)
{
    uint8_t ret = (dev->rx_ready ? 0x02 : 0x00) |
                  (dev->txrdy ? 0x01 : 0x00) |
                  (dev->txe ? 0x04 : 0x00) |
                  (dev->pe ? 0x08 : 0x00) |
                  (dev->oe ? 0x10 : 0x00) |
                  (dev->fe ? 0x20 : 0x00);

    /* A device driving the modem lines wins over the host backend; with
       nothing attached the inputs float high. */
    if (dev->modem_set) {
        if (dev->modem & CHAR_COM_DSR)
            ret |= 0x80;
    } else if ((dev->ep.be == NULL) || (dev->ep.be->status == NULL) ||
               (dev->ep.be->status(dev->ep.be->priv) & CHAR_COM_DSR))
        ret |= 0x80;

    return ret;
}

uint8_t
i8251_read(uint16_t addr, void *priv)
{
    if (addr & 0x0001)
        return 0xff;

    return i8251_read_ctl(priv, (addr & 0x0002) ? 1 : 0);
}

uint8_t
i8251_read_ctl(void *priv, int control)
{
    i8251_t *dev = (i8251_t *) priv;
    uint8_t  ret;

    if (control) {
        ret = i8251_compose_status(dev);
    } else {
        int old_rx_ready = dev->rx_ready;

        ret           = dev->rx_data;
        dev->rx_ready = 0;
        i8251_update_irq(dev);
        i8251_publish(dev, old_rx_ready, dev->txrdy, dev->txe);
    }

    i8251_log("i8251_read_ctl(%d) = %02X\n", control, ret);
    return ret;
}

void
i8251_write(uint16_t addr, uint8_t val, void *priv)
{
    if (addr & 0x0001)
        return;

    i8251_write_ctl(priv, (addr & 0x0002) ? 1 : 0, val);
}

void
i8251_write_ctl(void *priv, int control, uint8_t val)
{
    i8251_t *dev = (i8251_t *) priv;

    i8251_log("i8251_write_ctl(%d, %02X)\n", control, val);

    if (!control) {
        int old_txrdy = dev->txrdy;
        int old_txe   = dev->txe;

        if (!dev->txrdy)
            return;

        dev->txe     = 0;
        dev->txrdy   = 0;
        dev->tx_data = val;
        i8251_update_irq(dev);
        i8251_publish(dev, dev->rx_ready, old_txrdy, old_txe);
        /* While a character is being sent, tx_done takes this one. */
        if (!dev->tx_shifting)
            timer_set_delay_u64(&dev->tx_timer, (uint64_t) (i8251_bit_period(dev) * TIMER_USEC));
        return;
    }

    if (dev->expect_mode) {
        dev->expect_mode = 0;
        dev->mode        = val;
        i8251_update_backend(dev);
        return;
    }

    if (val & 0x40) {
        /* Internal reset: the next control write is taken as a mode word. */
        i8251_reset_state(dev);
        i8251_update_backend(dev);
        return;
    }

    dev->command = val;

    if (val & 0x10) {
        /* Error Reset (ER): clears PE/OE/FE, nothing else. */
        dev->pe = 0;
        dev->oe = 0;
        dev->fe = 0;
    }

    i8251_update_lines(dev);
    i8251_update_irq(dev);
}

/* Board-driven receive: the machine hands the chip an assembled character
   with its error flags, exactly what the modem side would have delivered. */
void
i8251_receive(void *priv, uint8_t val, int parity_error, int framing_error)
{
    i8251_t *dev = (i8251_t *) priv;
    int      old_rx_ready;

    if (!(dev->command & 0x04))
        return; /* RxE */

    old_rx_ready = dev->rx_ready;

    if (dev->rx_ready)
        dev->oe = 1;

    dev->rx_data = val;
    if (parity_error)
        dev->pe = 1;
    if (framing_error)
        dev->fe = 1;
    dev->rx_ready = 1;
    i8251_update_irq(dev);
    i8251_publish(dev, old_rx_ready, dev->txrdy, dev->txe);
}

void
i8251_set_cts(void *priv, int asserted)
{
    i8251_t *dev = (i8251_t *) priv;

    if (dev == NULL)
        return;

    dev->cts = !!asserted;
    i8251_update_irq(dev);
}

void
i8251_set_dsr(void *priv, int asserted)
{
    i8251_t *dev = (i8251_t *) priv;

    if (dev == NULL)
        return;

    if (asserted)
        dev->modem |= CHAR_COM_DSR;
    else
        dev->modem &= ~((uint32_t) CHAR_COM_DSR);
    dev->modem_set = 1;
}

uint8_t
i8251_get_status(void *priv)
{
    return i8251_compose_status((i8251_t *) priv);
}

uint32_t
i8251_get_modem_status(void *priv)
{
    const i8251_t *dev = (const i8251_t *) priv;

    if (dev == NULL)
        return 0;

    /* Same arbitration as the DSR status bit: an in-machine device wins over
       the host backend; with nothing attached CTS/DSR/DCD float asserted and
       RI stays idle. */
    if (dev->modem_set)
        return dev->modem & (CHAR_COM_CTS | CHAR_COM_DSR | CHAR_COM_RI | CHAR_COM_DCD);
    if ((dev->ep.be != NULL) && (dev->ep.be->status != NULL))
        return dev->ep.be->status(dev->ep.be->priv) & (CHAR_COM_CTS | CHAR_COM_DSR | CHAR_COM_RI | CHAR_COM_DCD);

    return CHAR_COM_CTS | CHAR_COM_DSR | CHAR_COM_DCD;
}

void
i8251_set_irq(void *priv, int irq_mask)
{
    i8251_t *dev = (i8251_t *) priv;

    if (dev == NULL)
        return;

    if (dev->irq_mask != 0)
        picintc(dev->irq_mask);

    dev->irq_mask = irq_mask;
}

void
i8251_set_clock(void *priv, double hz)
{
    i8251_t *dev = (i8251_t *) priv;

    if (dev == NULL)
        return;

    dev->clock = hz;
    i8251_update_backend(dev);
}

double
i8251_get_char_period(void *priv)
{
    const i8251_t *dev = (const i8251_t *) priv;

    return i8251_bit_period(dev) * (double) i8251_char_bits(dev);
}

void
i8251_set_status_callbacks(void *priv, void *opaque, i8251_line_cb rxrdy_cb,
                           i8251_line_cb txrdy_cb, i8251_line_cb txempty_cb)
{
    i8251_t *dev = (i8251_t *) priv;

    if (dev == NULL)
        return;

    dev->cb_opaque  = opaque;
    dev->rxrdy_cb   = rxrdy_cb;
    dev->txrdy_cb   = txrdy_cb;
    dev->txempty_cb = txempty_cb;
}

/* The board's handle on the chip's end of the seam. */
serial_endpoint_t *
i8251_endpoint(void *priv)
{
    return (priv != NULL) ? &((i8251_t *) priv)->ep : NULL;
}

static i8251_t *
i8251_alloc(int port)
{
    i8251_t *dev = (i8251_t *) calloc(1, sizeof(i8251_t));

    if (dev == NULL)
        return NULL;

    dev->expect_mode = 1;
    dev->irq_mask    = 0;
    dev->txrdy       = 1;
    dev->txe         = 1;
    dev->cts         = 1;

    timer_add(&dev->rx_timer, i8251_rx_poll, dev, 0);
    timer_add(&dev->tx_timer, i8251_tx_start, dev, 0);
    timer_add(&dev->tx_done_timer, i8251_tx_done, dev, 0);
    timer_set_delay_u64(&dev->rx_timer, 1000 * TIMER_USEC);

    dev->port = port;

    /* The port table drives the chardev; the 16550 path does the same through
       serial_t, this chip has no serial_t to register. */
    serial_endpoint_init(&dev->ep, dev, &i8251_chip_ops);
    dev->ep.on_attach = i8251_backend_changed;

    if ((port != I8251_PORT_NONE) && (port < SERIAL_MAX) && com_ports[port].enabled)
        com_ports[port].ep = &dev->ep;

    return dev;
}

static void *
i8251_init(const device_t *info)
{
    return i8251_alloc((int) (info->local & 0xff));
}

static void
i8251_close(void *priv)
{
    i8251_t *dev = (i8251_t *) priv;

    if (dev == NULL)
        return;

    timer_disable(&dev->rx_timer);
    timer_disable(&dev->tx_timer);
    timer_disable(&dev->tx_done_timer);

    if (dev->irq_mask != 0)
        picintc(dev->irq_mask);

    dev->ep.be = NULL;

    if ((dev->port != I8251_PORT_NONE) && (dev->port < SERIAL_MAX) && (com_ports[dev->port].ep == &dev->ep))
        com_ports[dev->port].ep = NULL;

    free(dev);
}

static void
i8251_reset(void *priv)
{
    i8251_t *dev = (i8251_t *) priv;

    if (dev == NULL)
        return;

    i8251_reset_state(dev);
    i8251_update_lines(dev);
}

void *
i8251_create(void)
{
    return i8251_alloc(I8251_PORT_NONE);
}

void
i8251_destroy(void *priv)
{
    i8251_close(priv);
}

void
i8251_reset_chip(void *priv)
{
    i8251_reset(priv);
}

const device_t i8251_device = {
    .name          = "Intel 8251A UART",
    .internal_name = "i8251",
    .flags         = 0,
    .local         = 0,
    .init          = i8251_init,
    .close         = i8251_close,
    .reset         = i8251_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
