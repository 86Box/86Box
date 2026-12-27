/* NEC PC-98 PIT, serial baud generator and ARTIC counter. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/io.h>
#include <86box/m_pc98.h>
#include <86box/pic.h>
#include <86box/pit.h>
#include <86box/pit_fast.h>
#include <86box/snd_speaker.h>
#include <86box/video.h>

struct pc98_pit_t {
    pc98_model_t   model;
    void          *pit;
    int            fast;
    int            buzzer_on; /* system PPI port C, BUZ */
    pc98_serial_t *serial;    /* clocked by channel 2 */
};

/* The RS-232C baud generator is PIT channel 2: its load count sets the
 * TxC/RxC rate, which the 8251 divides further by its mode-word factor.
 * The PIT load hook carries no priv, so the instance is parked here
 * (cleared on close). */
static pc98_pit_t *pc98_baud_pit;

/* MOD (port 42h bit 5) and BDA 0501h bit 7 select the system clock family.
 * The 8 MHz position clocks the 8253 at X1/16 = 1.9968 MHz and the 10 MHz
 * position at X1/13 = 2.4576 MHz. On the DA, PIT channel 2 counted
 * 43559 ticks per frame at 20 and 35392 at both 16 and V.
 *
 * The Ap2, An, BX4 and Xe10 always clock the 8253 at 2.4576 MHz. */
uint32_t
pc98_pit_clock(pc98_model_t model)
{
    if (pc98_has(model, PC98_FEAT_EXT_IO))
        return PC98_PIT_CLOCK_10M;

    if (model == PC98_MODEL_DA)
        return pc98_da_board_mhz(machine_get_config_int("cpu_clock")) == 20 ? PC98_PIT_CLOCK_10M : PC98_PIT_CLOCK_8M;

    uint32_t rspeed = (cpu_s && (cpu_s->cpu_type <= CPU_286)) ? cpu_s->rspeed : 0u;

    switch (rspeed) {
        case 10000000:
            return PC98_PIT_CLOCK_10M;
        case 8000000:
        default:
            return PC98_PIT_CLOCK_8M;
    }
}

static void
pc98_rs_baud_load(uint8_t new_m, int new_count)
{
    (void) new_m;
    if ((pc98_baud_pit != NULL) && (pc98_baud_pit->serial != NULL))
        pc98_serial_set_pit_count(pc98_baud_pit->serial, new_count);
}

static unsigned
pc98_pit_reg(uint16_t port)
{
    if (port >= 0x3fd9u && port <= 0x3fdfu)
        return (port - 0x3fd9u) >> 1;

    return (port - 0x71u) >> 1;
}

static uint8_t
pc98_pit_in(uint16_t port, void *priv)
{
    pc98_pit_t *d = (pc98_pit_t *) priv;
    return pit_devs[0].read((uint16_t) pc98_pit_reg(port), d->pit);
}

static void
pc98_pit_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_pit_t *d = (pc98_pit_t *) priv;
    pit_devs[0].write((uint16_t) pc98_pit_reg(port), val, d->pit);
}

static void
pc98_pit_irq(int new_out, int old_out, void *priv)
{
    (void) priv;
    /* Reprogramming the PIT can report OUT high while it is already high.
     * Only a rising edge should request another IRQ0. */
    if (new_out && !old_out)
        picint(1u << 0);
    else if (!new_out)
        picintc(1u << 0);
}

static void
pc98_pit_speaker(int new_out, int old_out, void *priv)
{
    const pc98_pit_t *d = (const pc98_pit_t *) ((pit_t *) priv)->dev_priv;
    (void) old_out;
    speaker_set_pc98_state(d->buzzer_on, new_out);
}

static void
pc98_pitf_speaker(int new_out, int old_out, void *priv)
{
    const pc98_pit_t *d = (const pc98_pit_t *) ((pitf_t *) priv)->dev_priv;
    (void) old_out;
    speaker_set_pc98_state(d->buzzer_on, new_out);
}

void
pc98_pit_set_buzzer(pc98_pit_t *d, int on)
{
    d->buzzer_on = !!on;
    speaker_set_pc98_state(d->buzzer_on, pit_devs[0].get_outlevel(d->pit, 1));
}

void
pc98_pit_set_serial(pc98_pit_t *d, pc98_serial_t *serial)
{
    d->serial = serial;
}

/* PC-9801VX drives all three 8253 CLK inputs from the same source, with
 * the GATE inputs tied active: X1/16 = 1.9968 MHz in the 8 MHz position and
 * X1/13 = 2.4576 MHz in the 10 MHz one.  86Box's pit_set_clock() changes the
 * *global machine/CPU timing basis* and must not be used here.  Instead give
 * this PIT instance the CPU-cycles-per-PIT-half-clock constant. */
static void
pc98_pit_speed_changed(void *priv)
{
    pc98_pit_t    *d         = (pc98_pit_t *) priv;
    const uint32_t pit_clock = pc98_pit_clock(d->model);
    const uint64_t pit_const = (uint64_t) ((cpuclock / (double) pit_clock) * (double) (1ULL << 32));

    pit_devs[0].set_pit_const(d->pit, pit_const);
    if (!d->fast)
        timer_set_delay_u64(&((pit_t *) d->pit)->callback_timer, pit_const >> 1);
}

static void
pc98_pit_reset(void *priv)
{
    pc98_pit_t *d = (pc98_pit_t *) priv;

    picintc(1u << 0);
    if (d->fast)
        pitf_device_reset((pitf_t *) d->pit);
    else
        pit_device_reset((pit_t *) d->pit);

    for (int i = 0; i < 3; i++) {
        pit_devs[0].set_using_timer(d->pit, i, 1);
        pit_devs[0].set_gate(d->pit, i, 1);
    }
    pit_devs[0].set_out_func(d->pit, 0, pc98_pit_irq);
    pit_devs[0].set_out_func(d->pit, 1, d->fast ? pc98_pitf_speaker : pc98_pit_speaker);
    pit_devs[0].set_load_func(d->pit, 2, pc98_rs_baud_load);
    pc98_pit_speed_changed(d);
    pc98_pit_set_buzzer(d, 0);
}

static void
pc98_pit_close(void *priv)
{
    speaker_set_pc98_state(0, 0);
    pc98_baud_pit = NULL;
    free(priv);
}

static void *
pc98_pit_init(const device_t *info)
{
    const uint8_t cpu_requires_fast_pit = (is486 || (!is286 && is8086 && cpu_s && (cpu_s->rspeed >= 8000000))) && !cpu_16bitbus;
    pc98_pit_t   *d                     = (pc98_pit_t *) calloc(1, sizeof(pc98_pit_t));

    if (!d)
        return NULL;
    d->model = (pc98_model_t) info->local;
    d->fast  = ((pit_mode == -1) && cpu_requires_fast_pit) || (pit_mode == 1);
    if (d->fast) {
        d->pit                        = device_add(&i8253_ext_io_fast_device);
        ((pitf_t *) d->pit)->dev_priv = d;
        pit_devs[0]                   = pit_fast_intf;
    } else {
        d->pit                       = device_add(&i8253_ext_io_device);
        ((pit_t *) d->pit)->dev_priv = d;
        pit_devs[0]                  = pit_classic_intf;
    }
    pc98_baud_pit    = d;
    pit_devs[0].data = d->pit;

    /* PIT shares 70h-7fh with display/GRCG on the opposite byte lane. */
    for (uint16_t p = 0x71; p <= 0x77; p += 2)
        io_sethandler(p, 1, pc98_pit_in, NULL, NULL, pc98_pit_out, NULL, NULL, d);
    for (uint16_t p = 0x3fd9; p <= 0x3fdf; p += 2)
        io_sethandler(p, 1, pc98_pit_in, NULL, NULL, pc98_pit_out, NULL, NULL, d);

    pc98_pit_reset(d);
    return d;
}

const device_t pc98_pit_device = {
    .name          = "NEC PC-98 Interval Timer",
    .internal_name = "pc98_pit",
    .flags         = 0,
    .local         = 0, /* pc98_model_t */
    .init          = pc98_pit_init,
    .close         = pc98_pit_close,
    .reset         = pc98_pit_reset,
    .available     = NULL,
    .speed_changed = pc98_pit_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

/* ARTIC at 5Ch-5Fh: 24-bit counter at 307.2 kHz (PC-9800 Technical Data
 * Book, Hardware 1993, p.89).  Word 5Ch = bits 15:0, 5Eh = bits 23:8;
 * 5Fh reads bits 23:16 (UNDOCUMENTED 9801/9821, io_tstmp.txt). */
#define PC98_ARTIC_HZ 307200.0

typedef struct pc98_artic_t {
    pc98_model_t model;
    uint8_t      wait_ctrl; /* 045Fh: OUT 5Fh wait length */
    double       ratio;     /* ARTIC counts per CPU clock */
} pc98_artic_t;

static uint32_t
pc98_artic_count(const pc98_artic_t *d)
{
    return (uint32_t) (tsc * d->ratio) & 0x00ffffffu;
}

static uint8_t
pc98_artic_inb(uint16_t port, void *priv)
{
    static const uint8_t sh[4] = { 0u, 8u, 8u, 16u };
    return (uint8_t) (pc98_artic_count((const pc98_artic_t *) priv) >> sh[(port - 0x5cu) & 3u]);
}

static uint16_t
pc98_artic_inw(uint16_t port, void *priv)
{
    const unsigned off = (unsigned) ((port - 0x5cu) >> 1);
    return (uint16_t) (pc98_artic_count((const pc98_artic_t *) priv) >> (off * 8u));
}

static void
pc98_artic_wait(uint16_t port, uint8_t val, void *priv)
{
    const pc98_artic_t *d = (const pc98_artic_t *) priv;
    (void) port;
    (void) val;
    /* cpu_pc98_io_wait() supplies the baseline ~1.2 us C-BUS I/O wait on 486
     * boards; add extra clocks if the guest programs a longer 045Fh wait. */
    if (pc98_has(d->model, PC98_FEAT_EXT_IO) && (d->wait_ctrl & 1u)) {
        const unsigned clocks = (unsigned) (d->wait_ctrl >> 1);
        if (clocks > 20u)
            cpu_bus_stall((int) (clocks - 20u));
    }
}

static uint8_t
pc98_artic_wait_ctrl_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_artic_t *) priv)->wait_ctrl;
}

static void
pc98_artic_wait_ctrl_out(uint16_t port, uint8_t val, void *priv)
{
    (void) port;
    ((pc98_artic_t *) priv)->wait_ctrl = val;
}

static void
pc98_artic_speed_changed(void *priv)
{
    ((pc98_artic_t *) priv)->ratio = PC98_ARTIC_HZ / cpuclock;
}

static void
pc98_artic_reset(void *priv)
{
    ((pc98_artic_t *) priv)->wait_ctrl = 0x29;
}

static void
pc98_artic_close(void *priv)
{
    free(priv);
}

static void *
pc98_artic_init(const device_t *info)
{
    pc98_artic_t *d = (pc98_artic_t *) calloc(1, sizeof(pc98_artic_t));

    if (!d)
        return NULL;
    d->model = (pc98_model_t) info->local;

    io_sethandler(0x5c, 3, pc98_artic_inb, pc98_artic_inw, NULL, NULL, NULL, NULL, d);
    io_sethandler(0x5f, 1, pc98_artic_inb, pc98_artic_inw, NULL, pc98_artic_wait, NULL, NULL, d);
    if (pc98_has(d->model, PC98_FEAT_EXT_IO))
        io_sethandler(0x045f, 1, pc98_artic_wait_ctrl_in, NULL, NULL,
                      pc98_artic_wait_ctrl_out, NULL, NULL, d);

    pc98_artic_speed_changed(d);
    pc98_artic_reset(d);
    return d;
}

const device_t pc98_artic_device = {
    .name          = "NEC PC-98 ARTIC counter",
    .internal_name = "pc98_artic",
    .flags         = 0,
    .local         = 0, /* pc98_model_t */
    .init          = pc98_artic_init,
    .close         = pc98_artic_close,
    .reset         = pc98_artic_reset,
    .available     = NULL,
    .speed_changed = pc98_artic_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};
