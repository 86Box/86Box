/* NEC PC-98 RS-232C clock, modem signals and 8251 interface. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/fifo.h>
#include <86box/timer.h>
#include <86box/io.h>
#include <86box/m_pc98.h>
#include <86box/pic.h>
#include <86box/serial.h>

/* System PPI port B bits 7-5 are the RS-232C CI, CS and CD receivers, all
 * active low. */
#define PC98_SYS_B_CI 0x80u
#define PC98_SYS_B_CS 0x40u
#define PC98_SYS_B_CD 0x20u

/* System PPI port C bits 2-0 enable the RS-232C interrupts. */
#define PC98_RS_IE_RXRDY   0x01u /* RXRE */
#define PC98_RS_IE_TXEMPTY 0x02u /* TXEE */
#define PC98_RS_IE_TXRDY   0x04u /* TXRE */

/* 0138h.  UNDOCUMENTED 9801/9821 (io_rs.txt) knows only bits 2-0.  The rest is
 * read out of Windows 98's ser8251f.vxd, which reads the register back to
 * change single bits: it puts the receive trigger in bits 7-6, as on a 16550,
 * and clears bit 4 to hold off modem status interrupts.  It sets bit 3 with
 * bit 0; what that does is not known. */
#define PC98_RS_FCR_ENABLE   0x01u
#define PC98_RS_FCR_RX_RESET 0x02u
#define PC98_RS_FCR_TX_RESET 0x04u
#define PC98_RS_FCR_MODEM_IE 0x10u
#define PC98_RS_FCR_LATCHED  0xd9u

/* 0136h bits 3-0 */
#define PC98_RS_INT_MODEM      0x00u
#define PC98_RS_INT_NONE       0x01u
#define PC98_RS_INT_TX         0x02u
#define PC98_RS_INT_RX         0x04u
#define PC98_RS_INT_RX_TIMEOUT 0x0cu

struct pc98_serial_t {
    pc98_model_t model;
    void        *usart;           /* the 8251, a device_t instance of the shared core */
    int          pit_count;       /* last PIT ch2 divider */
    uint8_t      enabled;         /* COM1 enabled in the Ports settings */
    uint8_t      connected;       /* motherboard configurator 81h bit 0 */
    uint8_t      irq_mask;        /* system PPI port C bits 2-0 */
    uint8_t      ext_irq_ctrl;    /* 0034h: signal-change interrupt control */
    uint8_t      ext_ctrl;        /* 0434h: extended RS-232C clock/detach */
    uint8_t      fcr;             /* 0138h: FIFO control register */
    uint8_t      vfast;           /* 013Ah: V-FAST divider */
    uint8_t      iir_toggle;      /* 0136h: bit 6 FIFO ID toggle */
    uint8_t      msr_prev;        /* 0134h: previous modem status */
    uint8_t      msr_delta;       /* 0134h: latched modem delta bits */
    uint8_t      sig_irq_latched; /* 0034h: edge-triggered modem IRQ */
    uint8_t      rx_timeout;      /* the receive FIFO was left below its trigger level */
    void        *rx_fifo;
    void        *tx_fifo;
    pc_timer_t   rx_timer;        /* receive timeout */
    pc_timer_t   modem_timer;     /* watches the modem lines for their FIFO mode interrupt */
};

static uint8_t
pc98_rs_modem_bits_active(const pc98_serial_t *d)
{
    uint8_t bits = 0;

    if (!d->enabled || (d->usart == NULL))
        return 0;

    const uint32_t lines = i8251_get_modem_status(d->usart);
    if (lines & CHAR_COM_DCD)
        bits |= 0x80u;
    if (lines & CHAR_COM_RI)
        bits |= 0x40u;
    if (lines & CHAR_COM_DSR)
        bits |= 0x20u;
    if (lines & CHAR_COM_CTS)
        bits |= 0x10u;
    return bits;
}

static void
pc98_rs_poll_modem(pc98_serial_t *d)
{
    const uint8_t cur     = pc98_rs_modem_bits_active(d);
    const uint8_t changed = (uint8_t) (cur ^ d->msr_prev);

    if (changed) {
        d->msr_prev = cur;
        d->msr_delta |= (uint8_t) (changed >> 4);
        if (d->ext_irq_ctrl & 0x80u) {
            if (((changed & 0x80u) && (d->ext_irq_ctrl & 0x20u)) ||
                ((changed & 0x20u) && (d->ext_irq_ctrl & 0x10u)) ||
                ((changed & 0x10u) && (d->ext_irq_ctrl & 0x08u)))
                d->sig_irq_latched = 1;
        }
    }
}

static int
pc98_rs_active(const pc98_serial_t *d)
{
    return d->enabled && (d->usart != NULL) && d->connected && !(d->ext_ctrl & 1u);
}

static int
pc98_rs_fifo_on(const pc98_serial_t *d)
{
    return !!(d->fcr & PC98_RS_FCR_ENABLE);
}

/* The 8251's status with the FIFOs taken into account.  TxRDY means the whole
 * transmit FIFO is free, as on a 16550: ser8251f.vxd writes 16 bytes on it. */
static uint8_t
pc98_rs_status(const pc98_serial_t *d)
{
    uint8_t st = i8251_get_status(d->usart);

    if (pc98_rs_fifo_on(d)) {
        st &= (uint8_t) ~(I8251_ST_RXRDY | I8251_ST_TXRDY);
        st |= I8251_ST_TXRDY;
        if (fifo_get_count(d->rx_fifo))
            st |= I8251_ST_RXRDY;
    }
    if (fifo_get_count(d->tx_fifo))
        st &= (uint8_t) ~(I8251_ST_TXRDY | I8251_ST_TXEMPTY);
    return st;
}

/* Four characters without a read or another byte. */
static void
pc98_rs_rearm_timeout(pc98_serial_t *d)
{
    if (fifo_get_count(d->rx_fifo))
        timer_set_delay_u64(&d->rx_timer,
                            (uint64_t) (4.0 * i8251_get_char_period(d->usart) * (double) TIMER_USEC));
    else
        timer_disable(&d->rx_timer);
}

/* Move bytes between the FIFOs and the 8251.  A full receive FIFO leaves the
 * byte in the 8251, which then stops taking more from the host. */
static void
pc98_rs_pump(pc98_serial_t *d)
{
    while (pc98_rs_fifo_on(d) && fifo_get_remaining(d->rx_fifo) &&
           (i8251_get_status(d->usart) & I8251_ST_RXRDY)) {
        fifo_write(i8251_read_ctl(d->usart, 0), d->rx_fifo);
        pc98_rs_rearm_timeout(d);
    }
    /* What is left when the FIFOs are turned off still goes out. */
    while (fifo_get_count(d->tx_fifo) && (i8251_get_status(d->usart) & I8251_ST_TXRDY))
        i8251_write_ctl(d->usart, 0, fifo_read(d->tx_fifo));
}

/* What is asking for an interrupt, as 0136h reports it. */
static uint8_t
pc98_rs_cause(const pc98_serial_t *d)
{
    static const uint8_t triggers[4] = { 1, 4, 8, 14 };
    const uint8_t        st          = pc98_rs_status(d);

    if (d->irq_mask & PC98_RS_IE_RXRDY) {
        if (!pc98_rs_fifo_on(d)) {
            if (st & I8251_ST_RXRDY)
                return PC98_RS_INT_RX;
        } else if (fifo_get_count(d->rx_fifo) >= triggers[d->fcr >> 6])
            return PC98_RS_INT_RX;
        else if (d->rx_timeout)
            return PC98_RS_INT_RX_TIMEOUT;
    }
    if (((d->irq_mask & PC98_RS_IE_TXRDY) && (st & I8251_ST_TXRDY)) ||
        ((d->irq_mask & PC98_RS_IE_TXEMPTY) && (st & I8251_ST_TXEMPTY)))
        return PC98_RS_INT_TX;
    if (pc98_rs_fifo_on(d) && (d->fcr & PC98_RS_FCR_MODEM_IE) && d->msr_delta)
        return PC98_RS_INT_MODEM;
    return PC98_RS_INT_NONE;
}

static void
pc98_rs_recalc_irq(pc98_serial_t *d)
{
    uint8_t pending = 0;

    if (!pc98_rs_active(d)) {
        picintc(1u << 4);
        return;
    }
    pc98_rs_pump(d);
    pc98_rs_poll_modem(d);

    if (d->ext_irq_ctrl & 0x80u)
        pending = d->sig_irq_latched;
    else
        pending = pc98_rs_cause(d) != PC98_RS_INT_NONE;
    if (pending)
        picint(1u << 4);
    else
        picintc(1u << 4);
}

static void
pc98_rs_line(void *opaque, int level)
{
    (void) level;
    pc98_rs_recalc_irq((pc98_serial_t *) opaque);
}

static void
pc98_rs_rx_timeout(void *priv)
{
    pc98_serial_t *d = (pc98_serial_t *) priv;

    d->rx_timeout = 1;
    pc98_rs_recalc_irq(d);
}

/* Nothing tells the port when a modem line changes. */
static void
pc98_rs_modem_poll(void *priv)
{
    pc98_serial_t *d = (pc98_serial_t *) priv;

    timer_advance_u64(&d->modem_timer, 1000 * TIMER_USEC);
    pc98_rs_poll_modem(d);
    if (d->msr_delta)
        pc98_rs_recalc_irq(d);
}

static void
pc98_rs_clear_rx(pc98_serial_t *d)
{
    fifo_reset(d->rx_fifo);
    d->rx_timeout = 0;
    timer_disable(&d->rx_timer);
}

/* In FIFO mode the data register is the FIFO, at 0030h too. */
static uint8_t
pc98_rs_data_in(pc98_serial_t *d)
{
    uint8_t data;

    if (!pc98_rs_fifo_on(d))
        return i8251_read_ctl(d->usart, 0);
    data          = fifo_read(d->rx_fifo);
    d->rx_timeout = 0;
    pc98_rs_rearm_timeout(d);
    pc98_rs_recalc_irq(d);
    return data;
}

static void
pc98_rs_data_out(pc98_serial_t *d, uint8_t val)
{
    if (!pc98_rs_fifo_on(d))
        i8251_write_ctl(d->usart, 0, val);
    else if (fifo_get_remaining(d->tx_fifo))
        fifo_write(val, d->tx_fifo);
    pc98_rs_recalc_irq(d);
}

static void
pc98_rs_update_clock(pc98_serial_t *d)
{
    if (!d->usart)
        return;

    if ((d->vfast & 0x80u) && (d->vfast & 0x0fu)) {
        i8251_set_clock(d->usart, (115200.0 / (double) (d->vfast & 0x0fu)) * 16.0);
        return;
    }

    if (d->pit_count > 0) {
        double hz = (double) pc98_pit_clock(d->model) / (double) d->pit_count;
        if (d->ext_ctrl & 0x40u)
            hz *= 4.0;
        i8251_set_clock(d->usart, hz);
    }
}

static uint8_t
usart_rs_in(uint16_t port, void *priv)
{
    pc98_serial_t *d = (pc98_serial_t *) priv;
    if (!pc98_rs_active(d))
        return 0xff;
    if (port & 2)
        return pc98_rs_status(d);
    return pc98_rs_data_in(d);
}

static void
usart_rs_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_serial_t *d = (pc98_serial_t *) priv;
    if (!pc98_rs_active(d))
        return;
    if (port & 2) {
        i8251_write_ctl(d->usart, 1, val);
        pc98_rs_recalc_irq(d);
    } else
        pc98_rs_data_out(d, val);
}

static uint8_t
pc98_rs_ext_irq_in(uint16_t port, void *priv)
{
    pc98_serial_t *d = (pc98_serial_t *) priv;
    (void) port;
    if (!pc98_rs_active(d))
        return 0xff;
    pc98_rs_poll_modem(d);
    const uint8_t cur = pc98_rs_modem_bits_active(d);
    return (uint8_t) ((d->ext_irq_ctrl & 0xb8u) |
                      ((cur & 0x80u) ? 0x04u : 0u) |
                      ((cur & 0x20u) ? 0x02u : 0u) |
                      ((cur & 0x10u) ? 0x01u : 0u));
}

static void
pc98_rs_ext_irq_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_serial_t *d = (pc98_serial_t *) priv;
    (void) port;
    if (!pc98_rs_active(d))
        return;
    d->ext_irq_ctrl    = val & 0xb8u;
    d->sig_irq_latched = 0;
    pc98_rs_recalc_irq(d);
}

static uint8_t
pc98_rs_ext_ctrl_in(uint16_t port, void *priv)
{
    (void) port;
    /* A PC-9821Xe10 reads BEh at the DOS prompt (MiSTer PC-9821 core,
     * docs/probes/PORTS.TXT): the unused bits are high. */
    return ((const pc98_serial_t *) priv)->ext_ctrl | 0xbeu;
}

static void
pc98_rs_ext_ctrl_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_serial_t *d = (pc98_serial_t *) priv;
    (void) port;
    d->ext_ctrl = val & 0x41u;
    pc98_rs_update_clock(d);
    pc98_rs_recalc_irq(d);
}

static uint8_t
pc98_rs_fifo_in(uint16_t port, void *priv)
{
    pc98_serial_t *d = (pc98_serial_t *) priv;
    if (!pc98_rs_active(d))
        return 0xff;

    switch (port) {
        case 0x0130:
            return pc98_rs_fifo_on(d) ? pc98_rs_data_in(d) : 0xff;
        case 0x0132:
            /* FFh outside FIFO mode, as the same probe read it. */
            if (!pc98_rs_fifo_on(d))
                return 0xff;
            {
                const uint8_t st = pc98_rs_status(d);
                return (uint8_t) (((st & I8251_ST_PE) ? 0x20u : 0u) |
                                  ((st & I8251_ST_OE) ? 0x10u : 0u) |
                                  ((st & I8251_ST_RXRDY) ? 0x04u : 0u) |
                                  ((st & I8251_ST_TXRDY) ? 0x02u : 0u) |
                                  ((st & I8251_ST_TXEMPTY) ? 0x01u : 0u));
            }
        case 0x0134:
            {
                pc98_rs_poll_modem(d);
                const uint8_t val = (uint8_t) (pc98_rs_modem_bits_active(d) | (d->msr_delta & 0x0fu));
                d->msr_delta = 0;
                pc98_rs_recalc_irq(d);
                return val;
            }
        case 0x0136:
            pc98_rs_poll_modem(d);
            d->iir_toggle ^= 1u;
            return (uint8_t) ((d->iir_toggle ? 0x40u : 0x00u) | pc98_rs_cause(d));
        case 0x0138:
            return d->fcr;
        case 0x013a:
            return d->vfast;
        default:
            return 0xff;
    }
}

static void
pc98_rs_fifo_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_serial_t *d = (pc98_serial_t *) priv;
    if (!pc98_rs_active(d))
        return;

    switch (port) {
        case 0x0130:
            if (pc98_rs_fifo_on(d))
                pc98_rs_data_out(d, val);
            break;
        case 0x0138:
            if ((val & PC98_RS_FCR_RX_RESET) || ((val ^ d->fcr) & PC98_RS_FCR_ENABLE))
                pc98_rs_clear_rx(d);
            if (val & PC98_RS_FCR_TX_RESET)
                fifo_reset(d->tx_fifo);
            d->fcr = val & PC98_RS_FCR_LATCHED;
            if (pc98_rs_fifo_on(d) && (d->fcr & PC98_RS_FCR_MODEM_IE))
                timer_set_delay_u64(&d->modem_timer, 1000 * TIMER_USEC);
            else
                timer_disable(&d->modem_timer);
            pc98_rs_recalc_irq(d);
            break;
        case 0x013a:
            d->vfast = val & 0x8fu;
            pc98_rs_update_clock(d);
            break;
        default:
            break;
    }
}

/* CI, CS and CD for the system PPI's port B.  With the port disabled nothing
 * drives the receivers and they read inactive. */
uint8_t
pc98_serial_modem_in(const pc98_serial_t *d)
{
    uint32_t lines;
    uint8_t  ret = PC98_SYS_B_CI | PC98_SYS_B_CS | PC98_SYS_B_CD;

    if (!d->enabled || (d->usart == NULL))
        return ret;

    lines = i8251_get_modem_status(d->usart);
    if (lines & CHAR_COM_RI)
        ret &= ~PC98_SYS_B_CI;
    if (lines & CHAR_COM_CTS)
        ret &= ~PC98_SYS_B_CS;
    if (lines & CHAR_COM_DCD)
        ret &= ~PC98_SYS_B_CD;

    return ret;
}

void
pc98_serial_set_irq_mask(pc98_serial_t *d, uint8_t mask)
{
    d->irq_mask = mask & 7;
    pc98_rs_recalc_irq(d);
}

void
pc98_serial_set_pit_count(pc98_serial_t *d, int count)
{
    d->pit_count = count;
    pc98_rs_update_clock(d);
}

void
pc98_serial_set_connected(pc98_serial_t *d, int connected)
{
    d->connected = !!connected;
    pc98_rs_recalc_irq(d);
}

static void
pc98_serial_reset(void *priv)
{
    pc98_serial_t *d = (pc98_serial_t *) priv;

    /* The 8251 is a device of its own and resets after this, coming up with
     * CTS asserted. */
    picintc(1u << 4);
    d->connected = 1;
    d->irq_mask = 0;
    d->ext_irq_ctrl = d->ext_ctrl = d->fcr = d->vfast = 0;
    d->iir_toggle = d->msr_delta = d->sig_irq_latched = 0;
    pc98_rs_clear_rx(d);
    fifo_reset(d->tx_fifo);
    timer_disable(&d->modem_timer);
    d->msr_prev = pc98_rs_modem_bits_active(d);
    pc98_rs_update_clock(d);
}

static void
pc98_serial_close(void *priv)
{
    pc98_serial_t *d = (pc98_serial_t *) priv;

    timer_disable(&d->rx_timer);
    timer_disable(&d->modem_timer);
    fifo_close(d->rx_fifo);
    fifo_close(d->tx_fifo);
    free(d);
}

static void *
pc98_serial_init(const device_t *info)
{
    pc98_serial_t *d = (pc98_serial_t *) calloc(1, sizeof(pc98_serial_t));

    if (!d)
        return NULL;
    d->model   = (pc98_model_t) info->local;
    d->rx_fifo = fifo16_init();
    d->tx_fifo = fifo16_init();
    timer_add(&d->rx_timer, pc98_rs_rx_timeout, d, 0);
    timer_add(&d->modem_timer, pc98_rs_modem_poll, d, 0);

    /* RS-232C runs the shared 8251 core on the COM1 slot: the port table hands
     * the endpoint its chardev and PIT channel 2 sets the baud clock.  The
     * chip is kept when COM1 is disabled so the code here needs no special
     * cases, but it gets no ports, no COM1 backend and no interrupt. */
    d->enabled = !!com_ports[0].enabled;
    d->usart   = device_add_params(&i8251_device, (void *) 0);
    i8251_set_status_callbacks(d->usart, d, pc98_rs_line, pc98_rs_line, pc98_rs_line);

    /* RS-232 8251: even byte lane.  Disabling COM1 in the Ports settings
     * removes the interface, so 30h/32h float like an empty bus. */
    if (d->enabled) {
        io_sethandler(0x30, 1, usart_rs_in, NULL, NULL, usart_rs_out, NULL, NULL, d);
        io_sethandler(0x32, 1, usart_rs_in, NULL, NULL, usart_rs_out, NULL, NULL, d);
        if (pc98_has(d->model, PC98_FEAT_RS_FIFO)) {
            for (uint16_t p = 0x0130; p <= 0x0138; p += 2)
                io_sethandler(p, 1, pc98_rs_fifo_in, NULL, NULL, pc98_rs_fifo_out, NULL, NULL, d);
        }
        if (pc98_has(d->model, PC98_FEAT_MBCFG)) {
            io_sethandler(0x34, 1, pc98_rs_ext_irq_in, NULL, NULL, pc98_rs_ext_irq_out, NULL, NULL, d);
            io_sethandler(0x013a, 1, pc98_rs_fifo_in, NULL, NULL, pc98_rs_fifo_out, NULL, NULL, d);
        }
    }
    /* 0434h answers with COM1 disabled too. */
    if (pc98_has(d->model, PC98_FEAT_MBCFG))
        io_sethandler(0x0434, 1, pc98_rs_ext_ctrl_in, NULL, NULL, pc98_rs_ext_ctrl_out, NULL, NULL, d);

    pc98_serial_reset(d);
    return d;
}

const device_t serial_pc98_device = {
    .name          = "NEC PC-98 RS-232C Interface",
    .internal_name = "serial_pc98",
    .flags         = 0,
    .local         = 0, /* pc98_model_t */
    .init          = pc98_serial_init,
    .close         = pc98_serial_close,
    .reset         = pc98_serial_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
