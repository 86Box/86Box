/* NEC PC-98 onboard bus mouse: its counters, 8255 and interrupt. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <86box/86box.h>
#include <86box/ini.h>
#include <86box/config.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/io.h>
#include <86box/m_pc98.h>
#include <86box/mouse.h>
#include <86box/mouse_logibus.h>
#include <86box/pic.h>
#include <86box/plat.h>
#include <86box/ppi.h>
#include <86box/video.h>

struct pc98_mouse_t {
    pc98_model_t      model;
    i8255_t           ppi; /* 7FD9h-7FDFh */
    uint8_t           quiet; /* suppress pin callbacks during reset */
    logibus_counter_t counter;
    uint8_t           divider;  /* BFDBh: INT6 rate 120 Hz >> divider */
    uint8_t           irq_ctrl; /* 98D7h: interrupt vector & enable */
    uint8_t           dsw1;
    uint8_t           dsw3;
    uint8_t           da_spdsw;
    pc_timer_t        timer;
};

static uint64_t
pc98_mouse_period(const pc98_mouse_t *d)
{
    return (uint64_t) ((1000000.0 / (120u >> d->divider)) * TIMER_USEC);
}

static int
pc98_mouse_poll(void *priv)
{
    pc98_mouse_t *d = (pc98_mouse_t *) priv;
    int           dx;
    int           dy;

    if (mouse_type != MOUSE_TYPE_INTERNAL || mouse_input_mode != 0 || (!mouse_capture && !mouse_automation && !(video_fullscreen && !fullscreen_ui_visible)))
        return 1;

    /* The physical quadrature counters are eight bits and wrap at 256. */
    mouse_subtract_coords(&dx, &dy, NULL, NULL, -32768, 32767, 0, 0);
    logibus_counter_motion(&d->counter, dx, dy);
    logibus_counter_set_buttons(&d->counter, mouse_get_buttons_ex() & 3); /* two buttons */
    return 0;
}

static uint8_t
pc98_mouse_irq_num(const pc98_mouse_t *d)
{
    static const uint8_t vec_to_irq[7] = { 3, 5, 6, 9, 10, 12, 13 };
    if (!pc98_has(d->model, PC98_FEAT_EXT_IO))
        return 13u;
    const unsigned vec = (d->irq_ctrl >> 1) & 0x0fu;

    return (vec < 7u) ? vec_to_irq[vec] : 13u;
}

static uint8_t
pc98_mouse_irq_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_mouse_t *) priv)->irq_ctrl;
}

static void
pc98_mouse_irq_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mouse_t *d = (pc98_mouse_t *) priv;
    (void) port;
    picintc(1u << pc98_mouse_irq_num(d));
    d->irq_ctrl = val & 0xdfu;
}

static void
pc98_mouse_tick(void *priv)
{
    pc98_mouse_t *d = (pc98_mouse_t *) priv;
    pc98_mouse_poll(d);
    /* INT6 belongs to slave IR5. It is a periodic hardware clock, including
     * when no motion occurs: some games also use it for animation timing. */
    timer_advance_u64(&d->timer, pc98_mouse_period(d));
    if (!(d->counter.control & LOGIBUS_IRQ_OFF) && (!pc98_has(d->model, PC98_FEAT_EXT_IO) || (d->irq_ctrl & 1u)))
        picint(1u << pc98_mouse_irq_num(d));
}

static void
pc98_mouse_rate_out(uint16_t port, uint8_t value, void *priv)
{
    pc98_mouse_t *d = (pc98_mouse_t *) priv;
    (void) port;
    d->divider = value & 3u;
    timer_set_delay_u64(&d->timer, pc98_mouse_period(d));
}

static uint8_t
pc98_mouse_port_a_in(void *priv)
{
    return logibus_counter_data(&((const pc98_mouse_t *) priv)->counter);
}

static uint8_t
pc98_mouse_port_b_in(void *priv)
{
    const pc98_mouse_t *d = (const pc98_mouse_t *) priv;

    /* 7FDBh: PB1 is the DA panel switch (1 = 16 MHz, 0 = 20 MHz),
     * independent of CPU multiplication. PB6 is inverted SW3-6
     * (0 = 640 KB, 1 = 512 KB). */
    return (uint8_t) (((d->dsw3 & 0x20u) << 1) | d->da_spdsw);
}

static uint8_t
pc98_mouse_port_c_in(void *priv)
{
    const pc98_mouse_t *d = (const pc98_mouse_t *) priv;

    /* Port C (7FDDh):
     * Bit 0: DIP SW1-5 (RS-232C)
     * Bit 1: DIP SW1-6 (RS-232C)
     * Bit 2: DIP SW3-8 (CPU mode: 0 = 80x86, 1 = 70116/V30).
     *        Follows the selected CPU so the firmware's CPU-specific
     *        initialization matches the core that is running. Must
     *        be 0 for 80286 (PC-9801VX) so firmware runs
     *        protected-mode RAM sizing!
     * Bit 3: Machine mode (1 = normal mode)
     * Bits 4..7: 0
     */
    uint8_t val = 0x08u; /* normal mode */
    if (d->dsw1 & PC98_SW1_5)
        val |= 0x01u;
    if (d->dsw1 & PC98_SW1_6)
        val |= 0x02u;
    if ((d->dsw3 & 0x80u) || (cpu_s && (cpu_s->cpu_type < CPU_286)))
        val |= 0x04u; /* SW3-8: 0 for 80286 */
    return val;
}

static void
pc98_mouse_port_c_out(uint8_t value, void *priv)
{
    pc98_mouse_t *d = (pc98_mouse_t *) priv;

    /* An input nibble floats high, so INT# is inhibited after a reset. */
    if (!d->quiet)
        (void) logibus_counter_control(&d->counter, value);
}

static uint8_t
pc98_mouse_ppi_in(uint16_t port, void *priv)
{
    pc98_mouse_t *d = (pc98_mouse_t *) priv;

    pc98_mouse_poll(d);
    return i8255_read(&d->ppi, (port - 0x7fd9u) >> 1);
}

static void
pc98_mouse_ppi_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mouse_t *d = (pc98_mouse_t *) priv;

    /* Account for host motion up to the latch edge, including when a driver
     * polls without mouse interrupts or selects a slower interrupt divisor. */
    pc98_mouse_poll(d);
    i8255_write(&d->ppi, (port - 0x7fd9u) >> 1, val);
}

void
pc98_mouse_set_switches(pc98_mouse_t *d, uint8_t dsw1, uint8_t dsw3)
{
    d->dsw1 = dsw1;
    d->dsw3 = dsw3;
}

static void
pc98_mouse_reset(void *priv)
{
    pc98_mouse_t *d = (pc98_mouse_t *) priv;

    d->quiet = 1;
    i8255_reset(&d->ppi);
    d->quiet         = 0;
    d->ppi.output[0] = d->ppi.output[1] = 0;
    d->ppi.output[2] = 0x10; /* INT# inhibited until the driver clears it */
    logibus_counter_reset(&d->counter, LOGIBUS_IRQ_OFF); /* INT# inhibited until firmware configures the PPI */
    d->divider  = 0;
    d->irq_ctrl = 0x0d; /* INT6 (IRQ 13), enabled */
    picintc(1u << 13);
    timer_set_delay_u64(&d->timer, pc98_mouse_period(d));
}

static void
pc98_mouse_close(void *priv)
{
    pc98_mouse_t *d = (pc98_mouse_t *) priv;

    timer_disable(&d->timer);
    if (mouse_type == MOUSE_TYPE_INTERNAL)
        mouse_set_poll(NULL, NULL);
    free(d);
}

static void *
pc98_mouse_init(const device_t *info)
{
    pc98_mouse_t *d = (pc98_mouse_t *) calloc(1, sizeof(pc98_mouse_t));

    if (!d)
        return NULL;
    d->model = (pc98_model_t) info->local;
    if (d->model == PC98_MODEL_DA && config_get_int("NEC PC-9801DA", "cpu_clock", 20) == 16)
        d->da_spdsw = 0x02u;

    timer_add(&d->timer, pc98_mouse_tick, d, 0);
    if (mouse_type == MOUSE_TYPE_INTERNAL) {
        mouse_set_buttons(2);
        mouse_set_poll(pc98_mouse_poll, d);
    }

    i8255_set_priv(&d->ppi, d);
    i8255_set_in(&d->ppi, I8255_PORT_A, pc98_mouse_port_a_in);
    i8255_set_in(&d->ppi, I8255_PORT_B, pc98_mouse_port_b_in);
    i8255_set_in(&d->ppi, I8255_PORT_C, pc98_mouse_port_c_in);
    i8255_set_out(&d->ppi, I8255_PORT_C, pc98_mouse_port_c_out);

    for (uint16_t p = 0x7fd9; p <= 0x7fdf; p += 2)
        io_sethandler(p, 1, pc98_mouse_ppi_in, NULL, NULL, pc98_mouse_ppi_out, NULL, NULL, d);
    io_sethandler(0xbfdb, 1, NULL, NULL, NULL, pc98_mouse_rate_out, NULL, NULL, d);
    if (pc98_has(d->model, PC98_FEAT_EXT_IO))
        io_sethandler(0x98d7, 1, pc98_mouse_irq_in, NULL, NULL, pc98_mouse_irq_out, NULL, NULL, d);

    pc98_mouse_reset(d);
    return d;
}

const device_t mouse_pc98_device = {
    .name          = "NEC PC-98 Bus Mouse",
    .internal_name = "mouse_pc98",
    .flags         = 0,
    .local         = 0, /* pc98_model_t */
    .init          = pc98_mouse_init,
    .close         = pc98_mouse_close,
    .reset         = pc98_mouse_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
