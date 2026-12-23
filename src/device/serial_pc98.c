/* NEC PC-98 RS-232C clock, modem signals and 8251 interface. */

#include "pc98_board.h"
#include <86box/io.h>
#include <86box/pic.h>
#include <86box/plat_unused.h>

static uint8_t
pc98_rs_modem_bits_active(const pc98_mb_t *d)
{
    uint8_t bits = 0;

    if (!d->rs_enabled || (d->usart_rs == NULL))
        return 0;

    const uint32_t lines = i8251_get_modem_status(d->usart_rs);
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
pc98_rs_poll_modem(pc98_mb_t *d)
{
    const uint8_t cur     = pc98_rs_modem_bits_active(d);
    const uint8_t changed = (uint8_t) (cur ^ d->rs_msr_prev);

    if (changed) {
        d->rs_msr_prev = cur;
        d->rs_msr_delta |= (uint8_t) (changed >> 4);
        if (d->rs_ext_irq_ctrl & 0x80u) {
            if (((changed & 0x80u) && (d->rs_ext_irq_ctrl & 0x20u)) ||
                ((changed & 0x20u) && (d->rs_ext_irq_ctrl & 0x10u)) ||
                ((changed & 0x10u) && (d->rs_ext_irq_ctrl & 0x08u)))
                d->rs_sig_irq_latched = 1;
        }
    }
}

static int
pc98_rs_active(const pc98_mb_t *d)
{
    if (!d->rs_enabled || (d->usart_rs == NULL))
        return 0;
    if (pc98_has(d->model, PC98_FEAT_MBCFG) && (!(d->mbcfg_regs[0x81] & 1u) || (d->rs_ext_ctrl & 1u)))
        return 0;
    return 1;
}

void
pc98_rs_recalc_irq(pc98_mb_t *d)
{
    uint8_t pending = 0;

    if (!pc98_rs_active(d)) {
        d->rs_irq_pending = 0;
        picintc(1u << 4);
        return;
    }
    pc98_rs_poll_modem(d);

    if (d->rs_ext_irq_ctrl & 0x80u) {
        pending = d->rs_sig_irq_latched;
    } else {
        const uint8_t status = i8251_get_status(d->usart_rs);
        if ((d->rs_irq_mask & 1) && (status & I8251_ST_RXRDY))
            pending = 1;
        if ((d->rs_irq_mask & 2) && (status & I8251_ST_TXRDY))
            pending = 1;
        if ((d->rs_irq_mask & 4) && (status & I8251_ST_TXEMPTY))
            pending = 1;
    }
    d->rs_irq_pending = pending;
    if (pending)
        picint(1u << 4);
    else
        picintc(1u << 4);
}

static void
pc98_rs_line(void *opaque, int level)
{
    (void) level;
    pc98_rs_recalc_irq((pc98_mb_t *) opaque);
}

void
pc98_rs_update_clock(pc98_mb_t *d)
{
    if (!d || !d->usart_rs)
        return;

    if ((d->rs_vfast & 0x80u) && (d->rs_vfast & 0x0fu)) {
        i8251_set_clock(d->usart_rs, (115200.0 / (double) (d->rs_vfast & 0x0fu)) * 16.0);
        return;
    }

    if (d->rs_pit_count > 0) {
        double hz = (double) pc98_pit_clock(d->model) / (double) d->rs_pit_count;
        if (d->rs_ext_ctrl & 0x40u)
            hz *= 4.0;
        i8251_set_clock(d->usart_rs, hz);
    }
}

static uint8_t
usart_rs_in(uint16_t port, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    if (!pc98_rs_active(d))
        return 0xff;
    return i8251_read_ctl(d->usart_rs, (port >> 1) & 1);
}
static void
usart_rs_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    if (!pc98_rs_active(d))
        return;
    i8251_write_ctl(d->usart_rs, (port >> 1) & 1, val);
    pc98_rs_recalc_irq(d);
}

static uint8_t
pc98_rs_ext_irq_in(uint16_t port, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    if (!pc98_rs_active(d))
        return 0xff;
    pc98_rs_poll_modem(d);
    const uint8_t cur = pc98_rs_modem_bits_active(d);
    return (uint8_t) ((d->rs_ext_irq_ctrl & 0xb8u) |
                      ((cur & 0x80u) ? 0x04u : 0u) |
                      ((cur & 0x20u) ? 0x02u : 0u) |
                      ((cur & 0x10u) ? 0x01u : 0u));
}

static void
pc98_rs_ext_irq_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    if (!pc98_rs_active(d))
        return;
    d->rs_ext_irq_ctrl    = val & 0xb8u;
    d->rs_sig_irq_latched = 0;
    pc98_rs_recalc_irq(d);
}

uint8_t
pc98_rs_ext_ctrl_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_mb_t *) priv)->rs_ext_ctrl;
}

void
pc98_rs_ext_ctrl_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    d->rs_ext_ctrl = val & 0x41u;
    pc98_rs_update_clock(d);
    pc98_rs_recalc_irq(d);
}

static uint8_t
pc98_rs_fifo_in(uint16_t port, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    if (!pc98_rs_active(d))
        return 0xff;

    switch (port) {
        case 0x0130:
            if (!(d->rs_fcr & 1u))
                return 0xff;
            {
                const uint8_t data = i8251_read_ctl(d->usart_rs, 0);
                pc98_rs_recalc_irq(d);
                return data;
            }
        case 0x0132:
            {
                const uint8_t st = i8251_get_status(d->usart_rs);
                return (uint8_t) (((st & I8251_ST_PE) ? 0x20u : 0u) |
                                  ((st & I8251_ST_OE) ? 0x10u : 0u) |
                                  ((st & I8251_ST_RXRDY) ? 0x04u : 0u) |
                                  ((st & I8251_ST_TXRDY) ? 0x02u : 0u) |
                                  ((st & I8251_ST_TXEMPTY) ? 0x01u : 0u));
            }
        case 0x0134:
            {
                pc98_rs_poll_modem(d);
                const uint8_t val = (uint8_t) (pc98_rs_modem_bits_active(d) | (d->rs_msr_delta & 0x0fu));
                d->rs_msr_delta   = 0;
                return val;
            }
        case 0x0136:
            {
                const uint8_t st = i8251_get_status(d->usart_rs);
                uint8_t       id = 0x01u;

                pc98_rs_poll_modem(d);
                d->rs_iir_toggle ^= 1u;
                if ((d->rs_irq_mask & 1u) && (st & I8251_ST_RXRDY))
                    id = 0x04u;
                else if ((d->rs_irq_mask & 2u) && (st & I8251_ST_TXRDY))
                    id = 0x02u;
                else if (d->rs_msr_delta & 0x0fu)
                    id = 0x00u;
                return (uint8_t) ((d->rs_iir_toggle ? 0x40u : 0x00u) | id);
            }
        case 0x0138:
            return d->rs_fcr;
        case 0x013a:
            return d->rs_vfast;
        default:
            return 0xff;
    }
}

static void
pc98_rs_fifo_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    if (!pc98_rs_active(d))
        return;

    switch (port) {
        case 0x0130:
            if (d->rs_fcr & 1u) {
                i8251_write_ctl(d->usart_rs, 0, val);
                pc98_rs_recalc_irq(d);
            }
            break;
        case 0x0138:
            d->rs_fcr = val & 0x01u;
            break;
        case 0x013a:
            d->rs_vfast = val & 0x8fu;
            pc98_rs_update_clock(d);
            break;
        default:
            break;
    }
}

void
pc98_serial_install_io(pc98_mb_t *d)
{
    /* RS-232 8251: even byte lane.  Disabling COM1 in the Ports settings
     * removes the interface, so 30h/32h float like an empty bus. */
    if (d->rs_enabled) {
        io_sethandler(0x30, 1, usart_rs_in, NULL, NULL, usart_rs_out, NULL, NULL, d);
        io_sethandler(0x32, 1, usart_rs_in, NULL, NULL, usart_rs_out, NULL, NULL, d);
        if (pc98_has(d->model, PC98_FEAT_MBCFG)) {
            io_sethandler(0x34, 1, pc98_rs_ext_irq_in, NULL, NULL, pc98_rs_ext_irq_out, NULL, NULL, d);
            for (uint16_t p = 0x0130; p <= 0x013a; p += 2)
                io_sethandler(p, 1, pc98_rs_fifo_in, NULL, NULL, pc98_rs_fifo_out, NULL, NULL, d);
        }
    }
}

void
pc98_serial_reset(pc98_mb_t *d)
{
    d->rs_irq_mask = d->rs_irq_pending = 0;
    d->rs_ext_irq_ctrl = d->rs_ext_ctrl = d->rs_fcr = d->rs_vfast = 0;
    d->rs_iir_toggle = d->rs_msr_delta = d->rs_sig_irq_latched = 0;
    d->rs_msr_prev = pc98_rs_modem_bits_active(d);
    pc98_rs_update_clock(d);
}

void
pc98_serial_init(pc98_mb_t *d)
{
    /* RS-232C runs the shared 8251 core on the COM1 slot: the port table hands
     * the endpoint its chardev and PIT channel 2 sets the baud clock.  The
     * chip is kept when COM1 is disabled so the board code needs no special
     * cases, but it gets no ports, no COM1 backend and no interrupt. */
    d->rs_enabled = !!com_ports[0].enabled;
    d->usart_rs   = device_add_params(&i8251_device, (void *) 0);
    i8251_set_status_callbacks(d->usart_rs, d, pc98_rs_line, pc98_rs_line, pc98_rs_line);
}
