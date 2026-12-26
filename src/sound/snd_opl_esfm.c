/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ESFMu ESFM emulator.
 *
 * Authors: Fred N. van Kempen, <decwiz@yahoo.com>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Alexey Khokholov (Nuke.YKT)
 *          Cacodemon345
 *
 *          Copyright 2017-2020 Fred N. van Kempen.
 *          Copyright 2016-2020 Miran Grca.
 *          Copyright 2013-2018 Alexey Khokholov (Nuke.YKT)
 *          Copyright 2024 Cacodemon345
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esfmu/esfm.h"

#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/sound.h>
#include <86box/device.h>
#include "cpu.h"
#include <86box/timer.h>
#include <86box/video.h>
#include <86box/snd_opl.h>
#include <86box/snd_worker.h>
#include <86box/plat_unused.h>

#define RSM_FRAC 10

/* How often the emulation thread lets the worker render up to now. */
#define ESFM_ADVANCE_US 1000.0

/* Worker accesses: a port write (the port), or a buffered register write
   (the address with this bit). */
#define ESFM_APPLY_REG 0x10000

typedef struct {
    esfm_chip opl;
    int8_t    flags;

    int8_t    pad;
    int8_t    is_cs;

    uint8_t  status;
    uint8_t  timer_ctrl;
    uint16_t timer_count[2];
    uint16_t timer_cur_count[2];

    pc_timer_t timers[2];

    int16_t samples[2];

    const int *clock;
    int32_t buffer[MUSICBUFLEN * 2];

    /* The core belongs to the worker. The emulation thread keeps its own
       copy of the address latch and the mode to decode the accesses. */
    snd_worker_t *worker;
    pc_timer_t   advance_timer;
    uint16_t     addr_latch;
    uint8_t      native_mode;
    uint8_t      native_pending; /* A switch to native mode may be due. */
} esfm_drv_t;

enum {
    FLAG_CYCLES = 0x02,
    FLAG_OPL3   = 0x01
};

enum {
    STAT_TMR_OVER  = 0x60,
    STAT_TMR1_OVER = 0x40,
    STAT_TMR2_OVER = 0x20,
    STAT_TMR_ANY   = 0x80
};

enum {
    CTRL_RESET      = 0x80,
    CTRL_TMR_MASK   = 0x60,
    CTRL_TMR1_MASK  = 0x40,
    CTRL_TMR2_MASK  = 0x20,
    CTRL_TMR2_START = 0x02,
    CTRL_TMR1_START = 0x01
};

#ifdef ENABLE_OPL_LOG
int esfm_do_log = ENABLE_OPL_LOG;

static void
esfm_log(const char *fmt, ...)
{
    va_list ap;

    if (esfm_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define esfm_log(fmt, ...)
#endif

void
esfm_generate_raw(esfm_drv_t *dev, int32_t *bufp)
{
    ESFM_generate(&dev->opl, bufp);
}

void
esfm_drv_generate_stream(esfm_drv_t *dev, int32_t *sndptr, uint32_t num)
{
    for (uint32_t i = 0; i < num; i++) {
        esfm_generate_raw(dev, sndptr);
        sndptr += 2;
    }
}

#define ESFM_CLOCK     14318181.0
#define ESFM_UCLOCK    14318181ULL
#define ESFM_OPERATORS       36.0
#define ESFM_PRESCALE         8.0

static void    esfm_timer_tick(esfm_drv_t *dev, int tmr);
static void    esfm_drv_render(void *priv, int from, int to);
static void    esfm_drv_apply(void *priv, uint32_t addr, uint8_t val);
static void    esfm_drv_advance(void *priv);

static void
esfm_timer_advance(esfm_drv_t *dev, int tmr, int start)
{
    if (dev->is_cs && start)
        esfm_timer_tick(dev, tmr);
    else {
        const double clock_us = (1000000.0 / ESFM_CLOCK) * ESFM_OPERATORS * ESFM_PRESCALE;
        double       period;

        if (tmr == 1) {
            if (start) {
                /*
                   This emulates the behavior found on everything but the Crystal OPL
                   clone - the information in the YM262 (OPL3) datasheet is a typo,
                   and YMFM explains what actually goes on.

                   TSC = Currently elapsed CPU cycles, (cpu speed in Hz) cycles per second,
                   What we need is elapsed OPL clocks, (opl speed in Hz) cycles per second,
                   so we divide the TSC by (cpu speed in Hz) to get the time, then multiply
                   it by (opl speed in Hz).
                   */
                uint64_t total_clocks = ((tsc * ESFM_UCLOCK) / (uint64_t) cpuclock);
                period = clock_us * (16.0 - (double) (total_clocks & 15));
            } else
                period = clock_us * 16.0;
        } else
            period = clock_us * 4.0;

        timer_on_auto(&dev->timers[tmr], period);
    }
}

static void
esfm_timer_tick(esfm_drv_t *dev, int tmr)
{
    dev->timer_cur_count[tmr] = (dev->timer_cur_count[tmr] + 1) & 0xff;

    esfm_log("Ticking timer %i, count now %02X...\n", tmr, dev->timer_cur_count[tmr]);

    if (dev->timer_cur_count[tmr] == 0x00) {
        dev->status |= ((STAT_TMR1_OVER >> tmr) & ~dev->timer_ctrl);
        dev->timer_cur_count[tmr] = dev->timer_count[tmr];

        esfm_log("Count wrapped around to zero, reloading timer %i (%02X), status = %02X...\n", tmr, (STAT_TMR1_OVER >> tmr), dev->status);
    }

    esfm_timer_advance(dev, tmr, 0);
}

static void
esfm_timer_control(esfm_drv_t *dev, int tmr, int start)
{
    timer_on_auto(&dev->timers[tmr], 0.0);

    if (start) {
        esfm_log("Loading timer %i count: %02X = %02X\n", tmr, dev->timer_cur_count[tmr], dev->timer_count[tmr]);
        dev->timer_cur_count[tmr] = dev->timer_count[tmr];

        esfm_timer_advance(dev, tmr, 1);
    } else {
        esfm_log("Timer %i stopped\n", tmr);
        if (tmr == 1) {
            dev->status &= ~STAT_TMR2_OVER;
        } else
            dev->status &= ~STAT_TMR1_OVER;
    }
}

static void
esfm_timer_1(void *priv)
{
    esfm_drv_t *dev = (esfm_drv_t *) priv;

    esfm_timer_tick(dev, 0);
}

static void
esfm_timer_2(void *priv)
{
    esfm_drv_t *dev = (esfm_drv_t *) priv;

    esfm_timer_tick(dev, 1);
}

static void
esfm_drv_set_clock(void *priv, const int *clock)
{
    esfm_drv_t *dev = (esfm_drv_t *) priv;

    dev->clock = clock;
}

static void
esfm_drv_set_do_cycles(void *priv, int8_t do_cycles)
{
    esfm_drv_t *dev = (esfm_drv_t *) priv;

    if (do_cycles)
        dev->flags |= FLAG_CYCLES;
    else
        dev->flags &= ~FLAG_CYCLES;
}

static void *
esfm_drv_init(UNUSED(const device_t *info))
{
    esfm_drv_t *dev = (esfm_drv_t *) calloc(1, sizeof(esfm_drv_t));
    dev->flags      = FLAG_CYCLES | FLAG_OPL3;

    dev->is_cs      = !!(info->local & FM_CRYSTAL);

    /* Initialize the ESFMu object. */
    ESFM_init(&dev->opl);

    timer_add(&dev->timers[0], esfm_timer_1, dev, 0);
    timer_add(&dev->timers[1], esfm_timer_2, dev, 0);

    dev->worker = snd_worker_create(dev, esfm_drv_render, esfm_drv_apply);
    timer_add(&dev->advance_timer, esfm_drv_advance, dev, 0);
    timer_on_auto(&dev->advance_timer, ESFM_ADVANCE_US);

    return dev;
}

static void
esfm_drv_close(void *priv)
{
    esfm_drv_t *dev = (esfm_drv_t *) priv;

    snd_worker_close(dev->worker);
    free(dev);
}

static int
esfm_drv_clock(const esfm_drv_t *dev)
{
    return (dev->clock != NULL) ? *dev->clock : music_pos_global;
}

/* Renders samples [from, to) of the block. */
static void
esfm_drv_render(void *priv, const int from, const int to)
{
    esfm_drv_t *dev = (esfm_drv_t *) priv;

    esfm_drv_generate_stream(dev, &dev->buffer[from * 2], to - from);

    for (int c = from; c < to; c++) {
        dev->buffer[c * 2] /= 2;
        dev->buffer[(c * 2) + 1] /= 2;
    }
}

/* An access to the core. Runs on the worker. */
static void
esfm_drv_apply(void *priv, const uint32_t addr, const uint8_t val)
{
    esfm_drv_t *dev = (esfm_drv_t *) priv;

    if (addr & ESFM_APPLY_REG)
        ESFM_write_reg_buffered_fast(&dev->opl, (uint16_t) addr, val);
    else
        ESFM_write_port(&dev->opl, addr & 3, val);
}

static int32_t *
esfm_drv_update(void *priv)
{
    esfm_drv_t *dev = (esfm_drv_t *) priv;

    snd_worker_sync(dev->worker, esfm_drv_clock(dev));

    return dev->buffer;
}

static void
esfm_drv_reset_buffer(void *priv)
{
    esfm_drv_t *dev = (esfm_drv_t *) priv;

    snd_worker_reset(dev->worker);
}

/* Lets the worker render up to now while the guest doesn't touch the chip. */
static void
esfm_drv_advance(void *priv)
{
    esfm_drv_t *dev = (esfm_drv_t *) priv;

    snd_worker_advance(dev->worker, esfm_drv_clock(dev));
    timer_on_auto(&dev->advance_timer, ESFM_ADVANCE_US);
}

/* The emulation thread's view of the mode. A switch to native mode is a
   buffered register write: the core carries it out when it renders the
   next sample, in the mode it is in by then (a write queued in native mode
   switches as well, if the guest has left native mode in between). So while
   such a write may wait in the core, ask the core. */
static int
esfm_drv_native(esfm_drv_t *dev)
{
    if (dev->native_pending) {
        snd_worker_sync(dev->worker, esfm_drv_clock(dev));
        dev->native_mode = dev->opl.native_mode;
        if (!dev->opl.write_buf[dev->opl.write_buf_start].valid)
            dev->native_pending = 0;
    }

    return dev->native_mode;
}

/* A port write that isn't a register write: the address latch, or in
   native mode, the switch back to emulation mode. */
static void
esfm_drv_write_port(esfm_drv_t *dev, const uint8_t port, const uint8_t val)
{
    /* The same as ESFM_write_port() does to the latch and the mode. */
    if (dev->native_mode) {
        switch (port) {
            case 0:
                dev->native_mode = 0;
                dev->addr_latch  = val;
                break;
            case 2:
                dev->addr_latch = (dev->addr_latch & 0xff00) | val;
                break;
            case 3:
                dev->addr_latch = (dev->addr_latch & 0x00ff) | ((uint16_t) val << 8);
                break;
            default:
                break;
        }
    } else {
        switch (port) {
            case 0:
                dev->addr_latch = val;
                break;
            case 2:
                dev->addr_latch = val | 0x100;
                break;
            default:
                break;
        }
    }

    snd_worker_write(dev->worker, esfm_drv_clock(dev), port, val);
}

static uint8_t
esfm_drv_read(uint16_t port, void *priv)
{
    esfm_drv_t *dev = (esfm_drv_t *) priv;

    if (dev->flags & FLAG_CYCLES)
        cycles -= ((int) (isa_timing * 8));

    uint8_t ret = 0xff;

    switch (port & 0x0003) {
        case 0x0000:
            ret = dev->status;
            if (dev->status & STAT_TMR_OVER)
                ret |= STAT_TMR_ANY;
            break;

        case 0x0001:
            if (esfm_drv_native(dev)) {
                /* Native mode reads the registers back from the core. */
                snd_worker_sync(dev->worker, esfm_drv_clock(dev));
                ret = ESFM_read_port(&dev->opl, port & 3);
            } else
                ret = 0; /* What ESFM_read_port() gives in emulation mode. */
            switch (dev->addr_latch & 0x5ff) {
                case 0x402:
                    ret = dev->timer_count[0];
                    break;
                case 0x403:
                    ret = dev->timer_count[1];
                    break;
                case 0x404:
                    ret = dev->timer_ctrl;
                    break;
            }
            break;

        case 0x0002:
        case 0x0003:
            ret = 0xff;
            break;
    }

    return ret;
}

static void
esfm_drv_write_buffered(esfm_drv_t *dev, uint8_t val)
{
    const uint16_t addr   = dev->addr_latch;
    const int      native = esfm_drv_native(dev);
    uint16_t       p      = addr & 0x07ff;

    if (native) {
        p -= 0x400;
    }
    p &= 0x1ff;

    switch (p) {
        case 0x002: /* Timer 1 */
            dev->timer_count[0] = val;
            esfm_log("Timer 0 count now: %i\n", dev->timer_count[0]);
            break;

        case 0x003: /* Timer 2 */
            dev->timer_count[1] = val;
            esfm_log("Timer 1 count now: %i\n", dev->timer_count[1]);
            break;

        case 0x004: /* Timer control */
            if (val & CTRL_RESET) {
                esfm_log("Resetting timer status...\n");
                dev->status &= ~STAT_TMR_OVER;
            } else {
                dev->timer_ctrl = val;
                esfm_timer_control(dev, 0, val & CTRL_TMR1_START);
                esfm_timer_control(dev, 1, val & CTRL_TMR2_START);
                esfm_log("Status mask now %02X (val = %02X)\n", (val & ~CTRL_TMR_MASK) & CTRL_TMR_MASK, val);
            }
            break;

        default:
            break;
    }

    /* Register 105h bit 7 switches to native mode, if the core is in
       emulation mode when it carries the write out. */
    if (((addr & 0x1ff) == 0x105) && (val & 0x80))
        dev->native_pending = 1;

    snd_worker_write(dev->worker, esfm_drv_clock(dev), ESFM_APPLY_REG | addr, val);
}

static void
esfm_drv_write(uint16_t port, uint8_t val, void *priv)
{
    esfm_drv_t *dev = (esfm_drv_t *) priv;

    if (dev->flags & FLAG_CYCLES)
        cycles -= ((int) (isa_timing * 8));

    if (esfm_drv_native(dev)) {
        if ((port & 0x0003) == 0x0001)
            esfm_drv_write_buffered(dev, val);
        else {
            esfm_drv_write_port(dev, port & 3, val);
        }
    } else {
        if ((port & 0x0001) == 0x0001)
            esfm_drv_write_buffered(dev, val);
        else {
            esfm_drv_write_port(dev, port & 3, val);
        }
    }
}

const device_t esfm_esfmu_device = {
    .name          = "ESS Technology ESFM (ESFMu)",
    .internal_name = "esfm_esfmu",
    .flags         = 0,
    .local         = FM_ESFM,
    .init          = esfm_drv_init,
    .close         = esfm_drv_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const fm_drv_t esfmu_opl_drv = {
    .read          = &esfm_drv_read,
    .write         = &esfm_drv_write,
    .update        = &esfm_drv_update,
    .reset_buffer  = &esfm_drv_reset_buffer,
    .set_do_cycles = &esfm_drv_set_do_cycles,
    .set_clock     = &esfm_drv_set_clock,
    .priv          = NULL,
    .generate      = NULL,
};
