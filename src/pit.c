/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the Intel 8253/8254 Programmable Interval
 *          Timer.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2019 Miran Grca.
 */
#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/cassette.h>
#include <86box/dma.h>
#include <86box/io.h>
#include <86box/nmi.h>
#include <86box/pic.h>
#include <86box/timer.h>
#include <86box/pit.h>
#include <86box/pit_fast.h>
#include <86box/ppi.h>
#include <86box/machine.h>
#include <86box/sound.h>
#include <86box/snd_speaker.h>
#include <86box/video.h>
#include <86box/plat_unused.h>

pit_intf_t pit_devs[2];

double cpuclock;
double PITCONSTD;
double PAS16CONSTD;
double PAS16CONST2D;
double PASSCSICONSTD;
double SYSCLK;
double isa_timing;
double bus_timing;
double pci_timing;
double agp_timing;
double PCICLK;
double AGPCLK;

uint64_t PITCONST;
uint64_t PAS16CONST;
uint64_t PAS16CONST2;
uint64_t PASSCSICONST;
uint64_t ISACONST;
uint64_t CGACONST;
uint64_t MDACONST;
uint64_t HERCCONST;
uint64_t VGACONST1;
uint64_t VGACONST2;
uint64_t RTCCONST;
uint64_t ACPICONST;

int refresh_at_enable = 1;

int io_delay = 5;
int io_delay_multi = 0;

int64_t firsttime = 1;

#define PIT_PS2          16  /* The PIT is the PS/2's second PIT. */
#define PIT_EXT_IO       32  /* The PIT has externally specified port I/O. */
#define PIT_CUSTOM_CLOCK 64  /* The PIT uses custom clock inputs provided by another provider. */
#define PIT_SECONDARY    128 /* The PIT is secondary (ports 0048-004B). */

enum {
    PIT_FAST_NONE       = 0,
    PIT_FAST_XT_REFRESH = 1,
    PIT_FAST_MODE0_LOAD = 2
};

#ifdef ENABLE_PIT_LOG
int pit_do_log = ENABLE_PIT_LOG;

static void
pit_log(const char *fmt, ...)
{
    va_list ap;

    if (pit_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define pit_log(fmt, ...)
#endif

#ifdef PIT_TEST_FORCE_EVERY_EDGE
static int pit_test_every_edge = 0;
#endif

/* Match the fast PIT's ISA bus I/O delay on 386+ CPUs (leaving 808x/286
   cycle-exact timing untouched) and bring the TSC up to date when using
   the dynarec, so back-to-back PIT accesses see time advance as on real
   hardware. */
static __inline void
pit_io_sync(void)
{
    if (is386)
        cycles -= ISA_CYCLES(8);
#ifdef USE_DYNAREC
    if (cpu_use_dynarec)
        update_tsc();
#endif
}

static void
ctr_set_out(ctr_t *ctr, int out, void *priv)
{
    pit_t *pit = (pit_t *)priv;

    if (ctr == NULL)
        return;

    if (ctr->out_func != NULL)
        ctr->out_func(out, ctr->out, pit);

    ctr->out = out;
}

static void
ctr_decrease_count(ctr_t *ctr)
{
    if (ctr->bcd) {
        ctr->units--;
        if (ctr->units == -1) {
            ctr->units = -7;
            ctr->tens--;
            if (ctr->tens == -1) {
                ctr->tens = -7;
                ctr->hundreds--;
                if (ctr->hundreds == -1) {
                    ctr->hundreds = -7;
                    ctr->thousands--;
                    if (ctr->thousands == -1) {
                        ctr->thousands = -7;
                        ctr->myriads--;
                        if (ctr->myriads == -1)
                            ctr->myriads = -7; /* 0 - 1 should wrap around to 9999. */
                    }
                }
            }
        }
    } else
        ctr->count = (ctr->count - 1) & 0xffff;
}

static void
ctr_load_count(ctr_t *ctr)
{
    int l = ctr->l ? ctr->l : 0x10000;

    ctr->count = l;
    pit_log("ctr->count = %i\n", l);
    ctr->null_count = 0;
    ctr->newcount   = !!(l & 1);

    /* Undocumented feature - writing MSB after reload after writing LSB causes an instant reload. */
    ctr->incomplete = !!(ctr->wm & 0x80);
}

static void
ctr_tick(ctr_t *ctr, void *priv)
{
    pit_t *pit = (pit_t *)priv;
    uint8_t state = ctr->state;

    if ((state & 0x03) == 0x01) {
        /* This is true for all modes */
        ctr_load_count(ctr);
        ctr->state++;
        if (((ctr->m & 0x07) == 0x01) && (ctr->state == 2))
            ctr_set_out(ctr, 0, pit);
    } else  switch (ctr->m & 0x07) {
        case 0:
            /* Interrupt on terminal count */
            switch (state) {
                case 2:
                    if (ctr->gate && (ctr->count >= 1)) {
                        ctr_decrease_count(ctr);
                        if (ctr->count < 1) {
                            ctr->state = 3;
                            ctr_set_out(ctr, 1, pit);
                        }
                    }
                    break;
                case 3:
                    ctr_decrease_count(ctr);
                    break;

                default:
                    break;
            }
            break;
        case 1:
            /* Hardware retriggerable one-shot */
            switch (state) {
                case 2:
                    if (ctr->count >= 1) {
                        ctr_decrease_count(ctr);
                        if (ctr->count < 1) {
                            ctr->state = 3;
                            ctr_set_out(ctr, 1, pit);
                        }
                    }
                    break;
                case 3:
                case 6:
                    ctr_decrease_count(ctr);
                    break;

                default:
                    break;
            }
            break;
        case 2:
        case 6:
            /* Rate generator */
            switch (state) {
                case 3:
                    ctr_load_count(ctr);
                    ctr->state = 2;
                    ctr_set_out(ctr, 1, pit);
                    break;
                case 2:
                    if (ctr->gate == 0)
                        break;
                    else if (ctr->count >= 2) {
                        ctr_decrease_count(ctr);
                        if (ctr->count < 2) {
                            ctr->state = 3;
                            ctr_set_out(ctr, 0, pit);
                        }
                    }
                    break;

                default:
                    break;
            }
            break;
        case 3:
        case 7:
            /* Square wave mode */
            switch (state) {
                case 2:
                    if (ctr->gate == 0)
                        break;
                    else if (ctr->count >= 0) {
                        if (ctr->bcd) {
                            ctr_decrease_count(ctr);
                            if (!ctr->newcount)
                                ctr_decrease_count(ctr);
                        } else
                            ctr->count -= (ctr->newcount ? 1 : 2);
                        if (ctr->count == 0) {
                            ctr_set_out(ctr, 0, pit);
                            ctr_load_count(ctr);
                            ctr->state = 3;
                        } else if (ctr->newcount)
                            ctr->newcount = 0;
                    }
                    break;
                case 3:
                    if (ctr->gate == 0)
                        break;
                    else if (ctr->count >= 0) {
                        if (ctr->bcd) {
                            ctr_decrease_count(ctr);
                            ctr_decrease_count(ctr);
                            if (ctr->newcount)
                                ctr_decrease_count(ctr);
                        } else
                            ctr->count -= (ctr->newcount ? 3 : 2);
                        if (ctr->count == 0) {
                            ctr_set_out(ctr, 1, pit);
                            ctr_load_count(ctr);
                            ctr->state = 2;
                        } else if (ctr->newcount)
                            ctr->newcount = 0;
                    }
                    break;

                default:
                    break;
            }
            break;
        case 4:
        case 5:
            /* Software triggered strobe */
            /* Hardware triggered strobe */
            if ((ctr->gate != 0) || (ctr->m != 4)) {
                switch (state) {
                    case 0:
                        /* A mode control word inhibits counting until reload. */
                        if (ctr->null_count)
                            break;
                        /* fallthrough */
                    case 6:
                        ctr_decrease_count(ctr);
                        break;
                    case 2:
                        if (ctr->count >= 1) {
                            ctr_decrease_count(ctr);
                            if (ctr->count < 1) {
                                ctr->state = 3;
                                ctr_set_out(ctr, 0, pit);
                            }
                        }
                        break;
                    case 3:
                        ctr->state = 0;
                        ctr_set_out(ctr, 1, pit);
                        break;

                    default:
                        break;
                }
            }
            break;
        default:
            break;
    }
}

static __inline uint64_t
bcd_steps_to_zero(int32_t count)
{
    const uint32_t c = (uint32_t) count;
    return (uint64_t) (c & 0xfU) +
           10ULL * ((c >> 4) & 0xfU) +
           100ULL * ((c >> 8) & 0xfU) +
           1000ULL * ((c >> 12) & 0xfU) +
           10000ULL * ((c >> 16) & 0xfU);
}

static __inline int32_t
bcd_sub_n(int32_t count, uint64_t n)
{
    if (n == 0)
        return count;

    uint32_t res    = (uint32_t) count & 0xfff00000U;
    uint64_t borrow = n;

    for (int shift = 0; shift < 20; shift += 4) {
        uint64_t d = ((uint32_t) count >> shift) & 0xfU;
        if (borrow <= d) {
            d -= borrow;
            borrow = 0;
        } else {
            uint64_t rem = borrow - d - 1;
            d            = 9 - (rem % 10);
            borrow       = 1 + (rem / 10);
        }
        res |= (uint32_t) (d << shift);
    }

    return (int32_t) res;
}

static __inline int32_t
ctr_dec_n(const ctr_t *ctr, int32_t count, uint64_t n)
{
    if (n == 0)
        return count;
    if (ctr->bcd)
        return bcd_sub_n(count, n);
    return (int32_t) (((uint64_t) (uint32_t) count - n) & 0xffffULL);
}

static __inline uint64_t
ctr_steps_to_zero(const ctr_t *ctr, int32_t count)
{
    return ctr->bcd ? bcd_steps_to_zero(count) : (uint64_t) (uint32_t) count;
}

static __inline uint64_t
ctr_reload_period(const ctr_t *ctr)
{
    const int32_t l = ctr->l ? (int32_t) ctr->l : 0x10000;
    return ctr_steps_to_zero(ctr, l);
}

static __inline int
ctr_is_transient(const ctr_t *ctr)
{
    if (ctr->latch || ((ctr->state & 0x03) == 0x01))
        return 1;
    if (((ctr->m & 0x03) == 3) && ((ctr->state == 2) || (ctr->state == 3)) &&
        ctr->gate && (ctr->newcount || (ctr->count == 0)))
        return 1;
    return 0;
}

static __inline void
ctr_set_out_silent(ctr_t *ctr, int out, int *out_called, int *new_out_val, int *old_out_val)
{
    *out_called  = 1;
    *old_out_val = ctr->out;
    *new_out_val = out;
    ctr->out     = out;
}

static void
ctr_tick_silent(ctr_t *ctr, int *out_called, int *new_out_val, int *old_out_val)
{
    uint8_t state = ctr->state;

    if ((state & 0x03) == 0x01) {
        /* This is true for all modes */
        ctr_load_count(ctr);
        ctr->state++;
        if (((ctr->m & 0x07) == 0x01) && (ctr->state == 2))
            ctr_set_out_silent(ctr, 0, out_called, new_out_val, old_out_val);
    } else switch (ctr->m & 0x07) {
        case 0:
            /* Interrupt on terminal count */
            switch (state) {
                case 2:
                    if (ctr->gate && (ctr->count >= 1)) {
                        ctr_decrease_count(ctr);
                        if (ctr->count < 1) {
                            ctr->state = 3;
                            ctr_set_out_silent(ctr, 1, out_called, new_out_val, old_out_val);
                        }
                    }
                    break;
                case 3:
                    ctr_decrease_count(ctr);
                    break;

                default:
                    break;
            }
            break;
        case 1:
            /* Hardware retriggerable one-shot */
            switch (state) {
                case 2:
                    if (ctr->count >= 1) {
                        ctr_decrease_count(ctr);
                        if (ctr->count < 1) {
                            ctr->state = 3;
                            ctr_set_out_silent(ctr, 1, out_called, new_out_val, old_out_val);
                        }
                    }
                    break;
                case 3:
                case 6:
                    ctr_decrease_count(ctr);
                    break;

                default:
                    break;
            }
            break;
        case 2:
        case 6:
            /* Rate generator */
            switch (state) {
                case 3:
                    ctr_load_count(ctr);
                    ctr->state = 2;
                    ctr_set_out_silent(ctr, 1, out_called, new_out_val, old_out_val);
                    break;
                case 2:
                    if (ctr->gate == 0)
                        break;
                    else if (ctr->count >= 2) {
                        ctr_decrease_count(ctr);
                        if (ctr->count < 2) {
                            ctr->state = 3;
                            ctr_set_out_silent(ctr, 0, out_called, new_out_val, old_out_val);
                        }
                    }
                    break;

                default:
                    break;
            }
            break;
        case 3:
        case 7:
            /* Square wave mode */
            switch (state) {
                case 2:
                    if (ctr->gate == 0)
                        break;
                    else if (ctr->count >= 0) {
                        if (ctr->bcd) {
                            ctr_decrease_count(ctr);
                            if (!ctr->newcount)
                                ctr_decrease_count(ctr);
                        } else
                            ctr->count -= (ctr->newcount ? 1 : 2);
                        if (ctr->count == 0) {
                            ctr_set_out_silent(ctr, 0, out_called, new_out_val, old_out_val);
                            ctr_load_count(ctr);
                            ctr->state = 3;
                        } else if (ctr->newcount)
                            ctr->newcount = 0;
                    }
                    break;
                case 3:
                    if (ctr->gate == 0)
                        break;
                    else if (ctr->count >= 0) {
                        if (ctr->bcd) {
                            ctr_decrease_count(ctr);
                            ctr_decrease_count(ctr);
                            if (ctr->newcount)
                                ctr_decrease_count(ctr);
                        } else
                            ctr->count -= (ctr->newcount ? 3 : 2);
                        if (ctr->count == 0) {
                            ctr_set_out_silent(ctr, 1, out_called, new_out_val, old_out_val);
                            ctr_load_count(ctr);
                            ctr->state = 2;
                        } else if (ctr->newcount)
                            ctr->newcount = 0;
                    }
                    break;

                default:
                    break;
            }
            break;
        case 4:
        case 5:
            /* Software triggered strobe */
            /* Hardware triggered strobe */
            if ((ctr->gate != 0) || (ctr->m != 4)) {
                switch (state) {
                    case 0:
                        /* A mode control word inhibits counting until reload. */
                        if (ctr->null_count)
                            break;
                        /* fallthrough */
                    case 6:
                        ctr_decrease_count(ctr);
                        break;
                    case 2:
                        if (ctr->count >= 1) {
                            ctr_decrease_count(ctr);
                            if (ctr->count < 1) {
                                ctr->state = 3;
                                ctr_set_out_silent(ctr, 0, out_called, new_out_val, old_out_val);
                            }
                        }
                        break;
                    case 3:
                        ctr->state = 0;
                        ctr_set_out_silent(ctr, 1, out_called, new_out_val, old_out_val);
                        break;

                    default:
                        break;
                }
            }
            break;
        default:
            break;
    }
}

static void ctr_set_state_1(ctr_t *ctr);

static __inline void
ctr_step_one_edge_silent(ctr_t *ctr, int *out_called, int *new_out_val, int *old_out_val)
{
    int old = ctr->clock;

    ctr->clock = !old;

    if (ctr->using_timer && ctr->latch) {
        if (old && !ctr->clock) {
            ctr_set_state_1(ctr);
            ctr->latch = 0;
        }
    } else if (ctr->using_timer && !ctr->latch) {
        if (ctr->state == 1) {
            if (!old && ctr->clock)
                ctr->s1_det = 1; /* Rising edge. */
            else if (old && !ctr->clock) {
                ctr->s1_det++; /* Falling edge. */
                if (ctr->s1_det >= 2) {
                    ctr->s1_det = 0;
                    ctr_tick_silent(ctr, out_called, new_out_val, old_out_val);
                }
            }
        } else if (old && !ctr->clock)
            ctr_tick_silent(ctr, out_called, new_out_val, old_out_val);
    }
}

/* Precondition: !ctr_is_transient(ctr). Returns falling edges until the next
   ctr_set_out (or next 0->1 ctr_set_out if rising_only), or 0 if never. */
static uint64_t
ctr_next_falling_edges(const ctr_t *ctr, int rising_only)
{
    const uint8_t state = ctr->state;

    switch (ctr->m & 0x07) {
        case 0:
            if ((state == 2) && ctr->gate && (ctr->count >= 1)) {
                if (rising_only && ctr->out)
                    return 0;
                return ctr_steps_to_zero(ctr, ctr->count);
            }
            return 0;
        case 1:
            if ((state == 2) && (ctr->count >= 1)) {
                if (rising_only && ctr->out)
                    return 0;
                return ctr_steps_to_zero(ctr, ctr->count);
            }
            return 0;
        case 2:
        case 6:
            if (state == 3) {
                if (!rising_only || !ctr->out)
                    return 1;
                if (!ctr->gate)
                    return 0;
                const uint64_t p = ctr_reload_period(ctr);
                if (p < 2)
                    return 0;
                return 1 + p;
            }
            if (state == 2) {
                if (!ctr->gate || (ctr->count < 2))
                    return 0;
                const uint64_t t = ctr_steps_to_zero(ctr, ctr->count) - 1;
                return rising_only ? (t + 1) : t;
            }
            return 0;
        case 3:
        case 7:
            if (!ctr->gate || (ctr->count < 0) || ((state != 2) && (state != 3)) || (ctr->count & 1))
                return 0;
            {
                const uint64_t t = ctr_steps_to_zero(ctr, ctr->count) >> 1;
                if (state == 2) {
                    if (!rising_only)
                        return t;
                    const uint64_t p = ctr_reload_period(ctr);
                    if (p >= 2)
                        return t + (p >> 1);
                    return ctr->bcd ? (t + 50000ULL) : 0;
                } else {
                    if (!rising_only || !ctr->out)
                        return t;
                    const uint64_t p = ctr_reload_period(ctr);
                    if (p >= 2)
                        return t + p;
                    return ctr->bcd ? (t + 50001ULL) : 0;
                }
            }
        case 4:
        case 5:
            if ((ctr->gate == 0) && (ctr->m == 4))
                return 0;
            if ((state == 2) && (ctr->count >= 1)) {
                const uint64_t t = ctr_steps_to_zero(ctr, ctr->count);
                return rising_only ? (t + 1) : t;
            }
            if (state == 3)
                return (!rising_only || !ctr->out) ? 1 : 0;
            return 0;
        default:
            return 0;
    }
}

/* Precondition: !ctr_is_transient(ctr) and f > 0. Cold path for wrap-around,
   multi-cycle, BCD, and modes 1/4/5. */
#ifdef _MSC_VER
__declspec(noinline)
#else
__attribute__((noinline))
#endif
static void
ctr_advance_falling_silent_slow(ctr_t *ctr, uint64_t f, int *refresh_toggles)
{
    switch (ctr->m & 0x07) {
        case 0:
            if (ctr->state == 2) {
                if (ctr->gate && (ctr->count >= 1)) {
                    const uint64_t t = ctr_steps_to_zero(ctr, ctr->count);
                    if (f < t)
                        ctr->count = ctr_dec_n(ctr, ctr->count, f);
                    else {
                        if (!ctr->out)
                            *refresh_toggles ^= 1;
                        ctr->out   = 1;
                        ctr->state = 3;
                        ctr->count = ctr_dec_n(ctr, 0, f - t);
                    }
                }
            } else if (ctr->state == 3)
                ctr->count = ctr_dec_n(ctr, ctr->count, f);
            break;

        case 1:
            if (ctr->state == 2) {
                if (ctr->count >= 1) {
                    const uint64_t t = ctr_steps_to_zero(ctr, ctr->count);
                    if (f < t)
                        ctr->count = ctr_dec_n(ctr, ctr->count, f);
                    else {
                        if (!ctr->out)
                            *refresh_toggles ^= 1;
                        ctr->out   = 1;
                        ctr->state = 3;
                        ctr->count = ctr_dec_n(ctr, 0, f - t);
                    }
                }
            } else if ((ctr->state == 3) || (ctr->state == 6))
                ctr->count = ctr_dec_n(ctr, ctr->count, f);
            break;

        case 2:
        case 6:
            if (ctr->state == 3) {
                ctr_load_count(ctr);
                ctr->state = 2;
                if (!ctr->out)
                    *refresh_toggles ^= 1;
                ctr->out = 1;
                f--;
                if (f == 0)
                    break;
            }
            if (ctr->state == 2) {
                if (!ctr->gate || (ctr->count < 2))
                    break;
                const uint64_t t = ctr_steps_to_zero(ctr, ctr->count) - 1;
                if (f < t) {
                    ctr->count = ctr_dec_n(ctr, ctr->count, f);
                    break;
                }
                ctr->count = 1;
                ctr->state = 3;
                ctr->out   = 0;
                f -= t;
                if (f == 0)
                    break;

                ctr_load_count(ctr);
                ctr->state = 2;
                *refresh_toggles ^= 1;
                ctr->out = 1;
                f--;
                if (f == 0)
                    break;

                const uint64_t p = ctr_reload_period(ctr);
                if (p < 2)
                    break;
                uint64_t full;
                uint64_t rem;
                if (f < p) {
                    full = 0;
                    rem  = f;
                } else if (f <= 0xffffffffULL) {
                    full = (uint32_t) f / (uint32_t) p;
                    rem  = (uint32_t) f % (uint32_t) p;
                } else {
                    full = f / p;
                    rem  = f % p;
                }
                *refresh_toggles ^= (int) (full & 1ULL);
                if (rem < (p - 1))
                    ctr->count = ctr_dec_n(ctr, ctr->count, rem);
                else {
                    ctr->count = 1;
                    ctr->state = 3;
                    ctr->out   = 0;
                }
            }
            break;

        case 3:
        case 7:
            if (!ctr->gate || (ctr->count < 0) || ((ctr->state != 2) && (ctr->state != 3)))
                break;
            if (ctr->count & 1) {
                if (!ctr->bcd) {
                    const uint64_t ticks = ((uint64_t) ctr->count + 1) >> 1;
                    ctr->count           = (f >= ticks) ? -1 : (ctr->count - (int32_t) (2 * f));
                } else
                    ctr->count = bcd_sub_n(ctr->count, 2 * f);
                break;
            }
            {
                const uint64_t t = ctr_steps_to_zero(ctr, ctr->count) >> 1;
                if (f < t) {
                    ctr->count = ctr->bcd ? bcd_sub_n(ctr->count, 2 * f) : (ctr->count - (int32_t) (2 * f));
                    break;
                }
                if (ctr->state == 2) {
                    ctr->out = 0;
                    ctr_load_count(ctr);
                    ctr->state = 3;
                } else {
                    if (!ctr->out)
                        *refresh_toggles ^= 1;
                    ctr->out = 1;
                    ctr_load_count(ctr);
                    ctr->state = 2;
                }
                f -= t;
                if (f == 0)
                    break;

                const uint64_t p = ctr_reload_period(ctr);
                if (p >= 2) {
                    const uint64_t t2 = (p + 1) >> 1;
                    const uint64_t t3 = p >> 1;
                    if (ctr->state == 3) {
                        if (f >= t3) {
                            if (!ctr->out)
                                *refresh_toggles ^= 1;
                            ctr->out = 1;
                            ctr_load_count(ctr);
                            ctr->state = 2;
                            f -= t3;
                            if (f == 0)
                                break;
                        } else {
                            const uint64_t sub = 2 * f + (uint64_t) ctr->newcount;
                            ctr->count         = ctr->bcd ? bcd_sub_n(ctr->count, sub) : (ctr->count - (int32_t) sub);
                            ctr->newcount      = 0;
                            break;
                        }
                    }
                    uint64_t full;
                    uint64_t rem;
                    if (f < p) {
                        full = 0;
                        rem  = f;
                    } else if (f <= 0xffffffffULL) {
                        full = (uint32_t) f / (uint32_t) p;
                        rem  = (uint32_t) f % (uint32_t) p;
                    } else {
                        full = f / p;
                        rem  = f % p;
                    }
                    *refresh_toggles ^= (int) (full & 1ULL);
                    if (rem == 0)
                        break;
                    if (rem < t2) {
                        const uint64_t sub = 2 * rem - (uint64_t) ctr->newcount;
                        ctr->count         = ctr->bcd ? bcd_sub_n(ctr->count, sub) : (ctr->count - (int32_t) sub);
                        ctr->newcount      = 0;
                    } else if (rem == t2) {
                        ctr->out = 0;
                        ctr_load_count(ctr);
                        ctr->state = 3;
                    } else {
                        ctr->out = 0;
                        ctr_load_count(ctr);
                        ctr->state         = 3;
                        const uint64_t rem2 = rem - t2;
                        const uint64_t sub  = 2 * rem2 + (uint64_t) ctr->newcount;
                        ctr->count          = ctr->bcd ? bcd_sub_n(ctr->count, sub) : (ctr->count - (int32_t) sub);
                        ctr->newcount       = 0;
                    }
                } else {
                    while (f > 0) {
                        if (!ctr->bcd) {
                            if (ctr->state == 2) {
                                ctr->out = 0;
                                ctr_load_count(ctr);
                                ctr->state = 3;
                                f--;
                            }
                            if ((f > 0) && (ctr->state == 3)) {
                                ctr->count    = -2;
                                ctr->newcount = 0;
                                f             = 0;
                            }
                        } else {
                            if (ctr->state == 2) {
                                ctr->out = 0;
                                ctr_load_count(ctr);
                                ctr->state = 3;
                                f--;
                            }
                            if ((f > 0) && (ctr->state == 3)) {
                                ctr->count    = 0x99998;
                                ctr->newcount = 0;
                                f--;
                                if (f < 49999) {
                                    ctr->count = bcd_sub_n(ctr->count, 2 * f);
                                    f          = 0;
                                } else {
                                    *refresh_toggles ^= 1;
                                    ctr->out = 1;
                                    ctr_load_count(ctr);
                                    ctr->state = 2;
                                    f -= 49999;
                                }
                            }
                        }
                    }
                }
            }
            break;

        case 4:
        case 5:
            if ((ctr->gate == 0) && (ctr->m == 4))
                break;
            if (ctr->state == 0) {
                if (!ctr->null_count)
                    ctr->count = ctr_dec_n(ctr, ctr->count, f);
            } else if (ctr->state == 6)
                ctr->count = ctr_dec_n(ctr, ctr->count, f);
            else if (ctr->state == 2) {
                if (ctr->count >= 1) {
                    const uint64_t t = ctr_steps_to_zero(ctr, ctr->count);
                    if (f < t)
                        ctr->count = ctr_dec_n(ctr, ctr->count, f);
                    else {
                        ctr->count = 0;
                        ctr->state = 3;
                        ctr->out   = 0;
                        f -= t;
                        if (f > 0) {
                            ctr->state = 0;
                            *refresh_toggles ^= 1;
                            ctr->out = 1;
                            f--;
                            if ((f > 0) && !ctr->null_count)
                                ctr->count = ctr_dec_n(ctr, 0, f);
                        }
                    }
                }
            } else if (ctr->state == 3) {
                ctr->state = 0;
                if (!ctr->out)
                    *refresh_toggles ^= 1;
                ctr->out = 1;
                f--;
                if ((f > 0) && !ctr->null_count)
                    ctr->count = ctr_dec_n(ctr, ctr->count, f);
            }
            break;

        default:
            break;
    }
}

static __inline void
ctr_advance_falling_silent(ctr_t *ctr, uint64_t f, int *refresh_toggles)
{
    if (!ctr->bcd) {
        const uint8_t state = (uint8_t) ctr->state;
        const uint8_t mode  = ctr->m & 0x07;

        if ((state == 0) && ctr->null_count)
            return;

        if (state == 2) {
            if (mode == 2 || mode == 6) {
                if (!ctr->gate || (ctr->count < 2))
                    return;
                if (f < (uint64_t) (ctr->count - 1)) {
                    ctr->count -= (int32_t) f;
                    return;
                }
            } else if (mode == 0) {
                if (!ctr->gate || (ctr->count < 1))
                    return;
                if (f < (uint64_t) ctr->count) {
                    ctr->count -= (int32_t) f;
                    return;
                }
            } else if (mode == 3 || mode == 7) {
                if (!ctr->gate || (ctr->count < 0))
                    return;
                if (!(ctr->count & 1) && (f < ((uint64_t) ctr->count >> 1))) {
                    ctr->count -= (int32_t) (f << 1);
                    return;
                }
            }
        } else if ((state == 3) && (mode == 0)) {
            ctr->count = (ctr->count - (int32_t) (f & 0xffffULL)) & 0xffff;
            return;
        } else if ((state == 3) && ((mode == 3) || (mode == 7))) {
            if (!ctr->gate || (ctr->count < 0))
                return;
            if (!(ctr->count & 1) && (f < ((uint64_t) ctr->count >> 1))) {
                ctr->count -= (int32_t) (f << 1);
                return;
            }
        }
    }

    ctr_advance_falling_silent_slow(ctr, f, refresh_toggles);
}

#ifdef _MSC_VER
__declspec(noinline)
#else
__attribute__((noinline))
#endif
static uint64_t
ctr_next_base_edges_transient(const pit_t *dev, const ctr_t *ctr, int rising_only)
{
    const int      base_clk   = (int) ((ctr->sync_edge ^ dev->clock_base) & 1ULL);
    const uint64_t align_edge = ((ctr->clock_div <= 1) && (ctr->clock != base_clk)) ? 1ULL : 0ULL;
    ctr_t          tmp        = *ctr;
    uint64_t       prefix     = 0;
    uint64_t       e          = 0;

    while (ctr_is_transient(&tmp)) {
        int out_called = 0, new_out = 0, old_out = 0;
        ctr_step_one_edge_silent(&tmp, &out_called, &new_out, &old_out);
        prefix++;
        if (out_called && (!rising_only || (new_out && !old_out))) {
            e = prefix;
            break;
        }
    }

    if (e == 0) {
        const uint64_t f = ctr_next_falling_edges(&tmp, rising_only);
        if (f == 0)
            return 0;
        e = prefix + ((f << 1) - (uint64_t) tmp.clock);
    }

    if (ctr->clock_div > 1)
        return e * (uint64_t) ctr->clock_div - (uint64_t) ctr->clock_phase;
    return align_edge + e;
}

static __inline uint64_t
ctr_next_edges_raw(const pit_t *dev, const ctr_t *ctr, int rising_only)
{
    if (!ctr->using_timer)
        return 0;

    const int base_clk = (int) ((ctr->sync_edge ^ dev->clock_base) & 1ULL);

    /* Fast path: Mode 0 binary load pending (16 kHz PC speaker PWM). */
    if (ctr->latch && !ctr->bcd && (ctr->clock_div <= 1) && (ctr->m == 0) &&
        (ctr->state == 0) && ctr->gate && !(rising_only && ctr->out)) {
        const uint64_t l = ctr->l ? (uint64_t) ctr->l : 0x10000ULL;
        const uint64_t e = ((l + 2ULL) << 1) - (uint64_t) ctr->clock;
        return e + (uint64_t) (ctr->clock != base_clk);
    }

    if (!ctr_is_transient(ctr)) {
        uint64_t f;

        if (!ctr->bcd) {
            const uint8_t state = (uint8_t) ctr->state;
            const uint8_t mode  = ctr->m & 0x07;

            if (mode == 2 || mode == 6) {
                if (state == 2) {
                    if (!ctr->gate || (ctr->count < 2))
                        return 0;
                    f = (uint64_t) (ctr->count - 1 + rising_only);
                    goto have_f;
                }
                if ((state == 3) && (!rising_only || !ctr->out)) {
                    f = 1;
                    goto have_f;
                }
            } else if (mode == 0) {
                if ((state == 2) && ctr->gate && (ctr->count >= 1) && !(rising_only && ctr->out)) {
                    f = (uint64_t) ctr->count;
                    goto have_f;
                }
                return 0;
            } else if ((mode == 3 || mode == 7) && !rising_only) {
                if (!ctr->gate || (ctr->count <= 0) || (ctr->count & 1) || ((state != 2) && (state != 3)))
                    return 0;
                f = (uint64_t) ctr->count >> 1;
                goto have_f;
            }
        }

        f = ctr_next_falling_edges(ctr, rising_only);
        if (f == 0)
            return 0;
    have_f:
        {
            const uint64_t e = (f << 1) - (uint64_t) ctr->clock;
            if (ctr->clock_div <= 1)
                return e + (uint64_t) (ctr->clock != base_clk);
            return e * (uint64_t) ctr->clock_div - (uint64_t) ctr->clock_phase;
        }
    }

    return ctr_next_base_edges_transient(dev, ctr, rising_only);
}

static __inline void
ctr_update_next_out_edge(pit_t *dev, int idx)
{
    ctr_t *ctr     = &dev->counters[idx];
    ctr->fast_mode = PIT_FAST_NONE;

    if ((idx == 1) && (ctr->out_func == pit_refresh_timer_at)) {
        dev->next_out_edge[1]  = UINT64_MAX;
        const uint64_t re      = ctr_next_edges_raw(dev, ctr, 1);
        dev->refresh_next_edge = (re > 0) ? (ctr->sync_edge + re) : UINT64_MAX;
        return;
    }

    if (!ctr->using_timer || (ctr->out_func == NULL) || (ctr->out_func == pit_refresh_timer_at)) {
        dev->next_out_edge[idx] = UINT64_MAX;
        return;
    }

    const int      rising_only = (ctr->out_func == pit_refresh_timer_xt);
    const uint64_t e           = ctr_next_edges_raw(dev, ctr, rising_only);
    dev->next_out_edge[idx]    = (e > 0) ? (ctr->sync_edge + e) : UINT64_MAX;

    if ((e > 0) && !ctr->bcd && (ctr->clock_div <= 1) && ctr->gate && !(ctr->wm & 0x80)) {
        const int base_clk = (int) ((ctr->sync_edge ^ dev->clock_base) & 1ULL);
        if (ctr->clock == base_clk) {
            if (rising_only && (ctr->m == 2) && (ctr->state == 2) && !ctr->latch && (ctr->l != 1)) {
                const int l = ctr->l ? (int) ctr->l : 0x10000;
                if (ctr->count == l)
                    ctr->fast_mode = PIT_FAST_XT_REFRESH;
            } else if (!rising_only && ctr->latch && (ctr->m == 0) && (ctr->state == 0))
                ctr->fast_mode = PIT_FAST_MODE0_LOAD;
        }
    }
}

void
ctr_clock(void *data, int counter_id)
{
    pit_t *pit = (pit_t *) data;
    ctr_t *ctr = &pit->counters[counter_id];

    /* FIXME: Is this even needed? */
    if ((ctr->state == 3) && (ctr->m != 2) && (ctr->m != 3))
        return;

    if (ctr->using_timer)
        return;

    ctr_tick(ctr, pit);
}

static void
ctr_set_state_1(ctr_t *ctr)
{
    uint8_t mode = (ctr->m & 0x03);
    int do_reload = !!ctr->incomplete || (mode == 0) || (ctr->state == 0);

    ctr->incomplete = 0;

    if (do_reload)
        ctr->state = 1 + ((mode == 1) << 2);
}

static __inline void
ctr_load(ctr_t *ctr)
{
    if (ctr->l == 1) {
        /* Count of 1 is illegal in modes 2 and 3. What happens here was
           determined experimentally. */
        if (ctr->m == 2)
            ctr->l = 2;
        else if (ctr->m == 3)
            ctr->l = 0;
    }

    if (ctr->using_timer)
        ctr->latch = 1;
    else
        ctr_set_state_1(ctr);

    if (ctr->load_func != NULL) {
        uint32_t count = ctr->l ? ctr->l : 0x10000;
        if (ctr->bcd) {
            uint32_t bcd_count = (((count >> 16) & 0xf) * 10000) |
                                 (((count >> 12) & 0xf) * 1000 ) |
                                 (((count >> 8 ) & 0xf) * 100  ) |
                                 (((count >> 4 ) & 0xf) * 10   ) |
                                 (count & 0xf);
            ctr->load_func(ctr->m, bcd_count);
        } else
            ctr->load_func(ctr->m, ctr->l ? ctr->l : 0x10000);
    }

    pit_log("Counter loaded, state = %i, gate = %i, latch = %i\n", ctr->state, ctr->gate, ctr->latch);
}

static __inline void
ctr_latch_status(ctr_t *ctr)
{
    ctr->read_status    = (ctr->ctrl & 0x3f) | (ctr->out ? 0x80 : 0) | (ctr->null_count ? 0x40 : 0);
    ctr->do_read_status = 1;
}

static __inline void
ctr_latch_count(ctr_t *ctr)
{
    int count = (ctr->latch || (ctr->state == 1)) ? ctr->l : ctr->count;

    switch (ctr->rm & 0x03) {
        case 0x00:
            /* This should never happen. */
            break;
        case 0x01:
            /* Latch bits 0-7 only. */
            ctr->rl      = ((count << 8) & 0xff00) | (count & 0xff);
            ctr->latched = 1;
            break;
        case 0x02:
            /* Latch bit 8-15 only. */
            ctr->rl      = (count & 0xff00) | ((count >> 8) & 0xff);
            ctr->latched = 1;
            break;
        case 0x03:
            /* Latch all 16 bits. */
            ctr->rl      = count;
            ctr->latched = 2;
            break;

        default:
            break;
    }

    pit_log("rm = %x, latched counter = %04X\n", ctr->rm & 0x03, ctr->rl & 0xffff);
}

uint16_t
pit_ctr_get_count(void *data, int counter_id)
{
    const pit_t *pit = (pit_t *) data;
    const ctr_t *ctr = &pit->counters[counter_id];

    return (uint16_t) ctr->l;
}

static __inline void pit_catch_up_time(pit_t *dev);
static __inline void ctr_sync(pit_t *dev, int idx);
static void          pit_reschedule(pit_t *dev);

int
pit_ctr_get_outlevel(void *data, int counter_id)
{
    pit_t       *pit = (pit_t *) data;
    const ctr_t *ctr = &pit->counters[counter_id];

    pit_catch_up_time(pit);
    ctr_sync(pit, counter_id);
    return (int) ctr->out;
}

void
pit_ctr_set_load_func(void *data, int counter_id, void (*func)(uint8_t new_m, int new_count))
{
    if (data == NULL)
        return;

    pit_t *pit = (pit_t *) data;
    ctr_t *ctr = &pit->counters[counter_id];

    ctr->load_func = func;
}

void
pit_ctr_set_out_func(void *data, int counter_id, void (*func)(int new_out, int old_out, void *priv))
{
    if (data == NULL)
        return;

    pit_t *pit = (pit_t *) data;
    ctr_t *ctr = &pit->counters[counter_id];

    pit_catch_up_time(pit);
    ctr_sync(pit, counter_id);
    ctr->out_func = func;
    if (func == pit_refresh_timer_at)
        pit->refresh_at_mask |= (uint8_t) (1u << counter_id);
    else
        pit->refresh_at_mask &= (uint8_t) ~(1u << counter_id);
    if (counter_id == 1)
        pit->refresh_next_edge = 0;
    ctr_update_next_out_edge(pit, counter_id);
    pit_reschedule(pit);
}

void
pit_ctr_set_gate(void *data, int counter_id, int gate)
{
    pit_t *pit = (pit_t *) data;
    ctr_t *ctr = &pit->counters[counter_id];

    if (ctr->gate == gate)
        return;

    pit_catch_up_time(pit);
    ctr_sync(pit, counter_id);

    int     old  = ctr->gate;
    uint8_t mode = ctr->m & 3;

    switch (mode) {
        case 1:
        case 2:
        case 3:
        case 5:
        case 6:
        case 7:
            if (!old && gate) {
                /* Here we handle the rising edges. */
                if (mode & 1) {
                    if (mode != 1)
                        ctr_set_out(ctr, 1, pit);
                    ctr->state = 1;
                } else if (mode == 2)
                    ctr->state = 3;
            } else if (old && !gate) {
                /* Here we handle the lowering edges. */
                if (mode & 2)
                    ctr_set_out(ctr, 1, pit);
            }
            break;

        default:
            break;
    }

    ctr->gate = gate;
    ctr_update_next_out_edge(pit, counter_id);
    pit_reschedule(pit);
}

static __inline void
pit_ctr_set_clock_common(ctr_t *ctr, int clock, void *priv)
{
    pit_t *pit = (pit_t *)priv;
    int old = ctr->clock;

    ctr->clock = clock;

    if (ctr->using_timer && ctr->latch) {
        if (old && !ctr->clock) {
            ctr_set_state_1(ctr);
            ctr->latch = 0;
        }
    } else if (ctr->using_timer && !ctr->latch) {
        if (ctr->state == 1) {
            if (!old && ctr->clock)
                ctr->s1_det = 1; /* Rising edge. */
            else if (old && !ctr->clock) {
                ctr->s1_det++; /* Falling edge. */
                if (ctr->s1_det >= 2) {
                    ctr->s1_det = 0;
                    ctr_tick(ctr, pit);
                }
            }
        } else if (old && !ctr->clock)
            ctr_tick(ctr, pit);
    }
}

void
pit_ctr_set_clock(ctr_t *ctr, int clock, void *priv)
{
    pit_ctr_set_clock_common(ctr, clock, priv);
}

void
pit_ctr_set_using_timer(void *data, int counter_id, int using_timer)
{
    if (tsc > 0)
        timer_process();
    pit_t *pit = (pit_t *) data;
    ctr_t *ctr = &pit->counters[counter_id];

    pit_catch_up_time(pit);
    ctr_sync(pit, counter_id);
    ctr->using_timer = using_timer;
    ctr_update_next_out_edge(pit, counter_id);
    pit_reschedule(pit);
}

static __inline uint8_t
pit_log2_u64(uint64_t v)
{
#ifdef _MSC_VER
    unsigned long idx;
    _BitScanReverse64(&idx, v);
    return (uint8_t) idx;
#else
    return (uint8_t) (63 - __builtin_clzll(v));
#endif
}

static void
pit_update_const_cache(pit_t *pit)
{
    const uint64_t half = pit->pit_const >> 1ULL;

    pit->half_const = half;
    if (half == 0) {
        pit->max_batch_edges = 1;
        pit->half_recip      = 0;
        pit->half_shift      = 0;
    } else {
        uint64_t limit = 0x3fffffff00000000ULL / half;
        if (limit < 1)
            limit = 1;
        if (limit > 0x80000ULL)
            limit = 0x80000ULL;
        pit->max_batch_edges = limit;

        const uint8_t sh = pit_log2_u64(half);
        pit->half_shift  = sh;
        pit->half_recip  = (uint64_t) ((((uint128_t) 1 << (64 + sh)) - 1) / half);
    }
}

static __inline uint64_t
pit_div_half(const pit_t *dev, uint64_t d64)
{
    const uint64_t half = dev->half_const;

    if (d64 < (half << 1))
        return 1;
    uint64_t q = (uint64_t) (((uint128_t) d64 * dev->half_recip) >> 64) >> dev->half_shift;
    if ((q + 1) * half <= d64)
        q++;
    return q;
}

static __inline void
ctr_sync_to(pit_t *dev, ctr_t *ctr, uint64_t target_edge)
{
    const uint64_t n = target_edge - ctr->sync_edge;
    if (n == 0)
        return;

    const int old_dev_clock = (int) ((ctr->sync_edge ^ dev->clock_base) & 1ULL);
    uint64_t  e;

    ctr->sync_edge = target_edge;
    ctr->fast_mode = PIT_FAST_NONE;

    if (ctr->clock_div <= 1)
        e = (ctr->clock != old_dev_clock) ? (n - 1) : n;
    else {
        const uint64_t total = (uint64_t) ctr->clock_phase + n;
        e                    = total / (uint64_t) ctr->clock_div;
        ctr->clock_phase     = (int) (total % (uint64_t) ctr->clock_div);
    }

    if (e == 0)
        return;

    if (!ctr->using_timer) {
        ctr->clock ^= (int) (e & 1ULL);
        return;
    }

    int refresh_toggles = 0;
    if (ctr_is_transient(ctr)) {
        do {
            int out_called = 0, new_out = 0, old_out = 0;
            ctr_step_one_edge_silent(ctr, &out_called, &new_out, &old_out);
            if (out_called && new_out && !old_out)
                refresh_toggles ^= 1;
            e--;
        } while ((e > 0) && ctr_is_transient(ctr));
    }

    if (e > 0) {
        const uint64_t f = (e + (uint64_t) ctr->clock) >> 1;
        ctr->clock ^= (int) (e & 1ULL);
        if (f > 0)
            ctr_advance_falling_silent(ctr, f, &refresh_toggles);
    }

    if ((refresh_toggles & 1) && (ctr->out_func == pit_refresh_timer_at) && refresh_at_enable)
        ppi.pb ^= 0x10;
}

static __inline void
ctr_sync(pit_t *dev, int idx)
{
    const uint64_t target = (dev->in_callback_step && (idx > (int) dev->callback_idx))
                                ? (dev->total_edges - 1)
                                : dev->total_edges;
    ctr_sync_to(dev, &dev->counters[idx], target);
}

static __inline uint64_t
pit_compute_next_edges(const pit_t *dev)
{
#ifdef PIT_TEST_FORCE_EVERY_EDGE
    if (pit_test_every_edge)
        return 1;
#endif
    uint64_t m = dev->next_out_edge[0];
    if (dev->next_out_edge[1] < m)
        m = dev->next_out_edge[1];
    if (dev->next_out_edge[2] < m)
        m = dev->next_out_edge[2];

    if (m == UINT64_MAX)
        return 0;
    return (m > dev->total_edges) ? (m - dev->total_edges) : 1;
}

static __inline void
pit_sync_tsc_shift(pit_t *dev)
{
    if (dev->callback_timer.ts_integer != dev->cached_sched_int) {
        const uint64_t delta  = dev->callback_timer.ts_integer - dev->cached_sched_int;
        dev->next_edge_int   += delta;
        dev->cached_sched_int = dev->callback_timer.ts_integer;
    }
}

static __inline void
pit_catch_up_time(pit_t *dev)
{
    const uint64_t k = dev->scheduled_edges;
    if ((k <= 1) || dev->half_const_pending)
        return;

    const uint64_t half = dev->half_const;
    if (half == 0)
        return;

    pit_sync_tsc_shift(dev);

    uint64_t n;
    if (!timer_cb_active) {
        const int64_t d_int = (int64_t) (tsc - dev->next_edge_int);
        if (d_int < 0)
            return;

        if ((uint64_t) d_int < 0x100000000ULL) {
            const uint64_t d_rem = ((uint64_t) d_int << 32) | (0xffffffffU - dev->next_edge_frac);
            if (d_rem < half)
                n = 1;
            else if (d_rem < (half << 1))
                n = 2;
            else {
                const uint64_t max_rem = (k - 1) * half;
                n                      = (d_rem >= max_rem) ? (k - 1) : (1 + pit_div_half(dev, d_rem));
            }
        } else {
            const uint128_t t_next = ((uint128_t) dev->next_edge_int << 32) | dev->next_edge_frac;
            const uint128_t cutoff = ((uint128_t) tsc << 32) | 0xffffffffULL;
            const int128_t  diff   = (((int128_t) (cutoff - t_next)) << 32) >> 32;
            if (diff < 0)
                return;
            const uint128_t udiff   = (uint128_t) diff;
            const uint64_t  max_rem = (k - 1) * half;
            n                       = (udiff >= max_rem) ? (k - 1) : (1 + pit_div_half(dev, (uint64_t) udiff));
        }
    } else {
        const uint128_t t_next = ((uint128_t) dev->next_edge_int << 32) | dev->next_edge_frac;
        const int128_t  diff   = (((int128_t) (timer_cb_ts - t_next)) << 32) >> 32;
        if (diff <= 0)
            return;
        const uint128_t udiff   = (uint128_t) (diff - 1);
        const uint64_t  max_rem = (k - 1) * half;
        if (udiff < half)
            n = 1;
        else if (udiff >= max_rem)
            n = k - 1;
        else
            n = 1 + pit_div_half(dev, (uint64_t) udiff);
    }

    if (n >= k)
        n = k - 1;
    if (n > 0) {
        const uint64_t adv   = (n == 1) ? half : ((n == 2) ? (half << 1) : (n * half));
        const uint64_t sum_f = (uint64_t) dev->next_edge_frac + (uint32_t) adv;

        dev->next_edge_int  += (adv >> 32) + (sum_f >> 32);
        dev->next_edge_frac  = (uint32_t) sum_f;
        dev->total_edges    += n;
        dev->clock           = (int) ((dev->total_edges ^ dev->clock_base) & 1ULL);
        dev->scheduled_edges = k - n;
    }
}

#ifdef PIT_TEST_FORCE_EVERY_EDGE
static void
pit_catch_up_all(pit_t *dev)
{
    pit_catch_up_time(dev);
    for (int i = 0; i < NUM_COUNTERS; i++)
        ctr_sync(dev, i);
}
#endif

static __inline void
pit_schedule_from_timer(pit_t *dev)
{
    const uint64_t half  = dev->half_const;
    const uint64_t max_k = dev->max_batch_edges;
    uint64_t       k     = pit_compute_next_edges(dev);

    if ((k == 0) || (k > max_k))
        k = max_k;

    const uint64_t sum_f  = (uint64_t) dev->callback_timer.ts_frac + (uint32_t) half;
    dev->next_edge_int    = dev->callback_timer.ts_integer + (half >> 32) + (sum_f >> 32);
    dev->next_edge_frac   = (uint32_t) sum_f;
    dev->scheduled_edges  = k;
    timer_advance_u64(&dev->callback_timer, k * half);
    dev->cached_sched_int = dev->callback_timer.ts_integer;
}

static void
pit_reschedule(pit_t *dev)
{
    if (dev->in_callback_step || (dev->scheduled_edges == 0) || dev->half_const_pending ||
        !timer_is_enabled(&dev->callback_timer))
        return;

    const uint64_t half = dev->half_const;
    if (half == 0)
        return;

    const uint64_t max_k = dev->max_batch_edges;
    uint64_t       k_new = pit_compute_next_edges(dev);

    if ((k_new == 0) || (k_new > max_k))
        k_new = max_k;

    const uint64_t k_old = dev->scheduled_edges;
    if (k_new == k_old)
        return;

    pit_sync_tsc_shift(dev);

    const uint64_t rem   = (k_new - 1) * half;
    const uint64_t sum_f = (uint64_t) dev->next_edge_frac + (uint32_t) rem;
    const uint64_t n_int = dev->next_edge_int + (rem >> 32) + (sum_f >> 32);

    dev->scheduled_edges = k_new;
    timer_disable(&dev->callback_timer);
    dev->callback_timer.ts_integer = n_int;
    dev->callback_timer.ts_frac    = (uint32_t) sum_f;
    dev->cached_sched_int          = n_int;
    timer_enable(&dev->callback_timer);
}

static void
pit_timer_over(void *priv)
{
    pit_t         *dev = (pit_t *) priv;
    const uint64_t k   = dev->scheduled_edges;

    dev->scheduled_edges    = 0;
    dev->half_const_pending = 0;
    dev->in_callback_step   = 1;

    if (k >= 1) {
        const uint64_t target_edge = dev->total_edges + k;
        dev->total_edges           = target_edge;
        dev->clock                 = (int) ((target_edge ^ dev->clock_base) & 1ULL);

        if (
#ifdef PIT_TEST_FORCE_EVERY_EDGE
            !pit_test_every_edge &&
#endif
            (dev->next_out_edge[1] == target_edge) &&
            (dev->next_out_edge[0] > target_edge) &&
            (dev->next_out_edge[2] > target_edge) &&
            (dev->counters[1].fast_mode == PIT_FAST_XT_REFRESH)) {
            ctr_t         *ctr  = &dev->counters[1];
            const int      l    = ctr->l ? (int) ctr->l : 0x10000;
            const uint64_t step = (uint64_t) l << 1;
            const uint64_t next = target_edge + step;

            dev->callback_idx     = 1;
            ctr->sync_edge        = target_edge;
            ctr->clock            = 0;
            ctr->count            = l;
            ctr->null_count       = 0;
            ctr->newcount         = l & 1;
            ctr->incomplete       = 0;
            ctr->out              = 1;
            dev->next_out_edge[1] = next;
            pit_refresh_timer_xt(1, 0, dev);
            dev->in_callback_step = 0;

            if ((next <= dev->next_out_edge[0]) && (next <= dev->next_out_edge[2]) &&
                (step <= dev->max_batch_edges) && !dev->half_const_pending) {
                const uint64_t half   = dev->half_const;
                const uint64_t sum_f  = (uint64_t) dev->callback_timer.ts_frac + (uint32_t) half;
                dev->next_edge_int    = dev->callback_timer.ts_integer + (half >> 32) + (sum_f >> 32);
                dev->next_edge_frac   = (uint32_t) sum_f;
                dev->scheduled_edges  = step;
                timer_advance_u64(&dev->callback_timer, step * half);
                dev->cached_sched_int = dev->callback_timer.ts_integer;
                return;
            }
            pit_schedule_from_timer(dev);
            return;
        }

        for (uint8_t i = 0; i < NUM_COUNTERS; i++) {
            ctr_t *ctr = &dev->counters[i];

#ifdef PIT_TEST_FORCE_EVERY_EDGE
            if (!pit_test_every_edge && (dev->next_out_edge[i] != target_edge))
                continue;
#else
            if (dev->next_out_edge[i] != target_edge)
                continue;
#endif
            dev->callback_idx = i;

#ifdef PIT_TEST_FORCE_EVERY_EDGE
            if (!pit_test_every_edge)
#endif
            {
                if (ctr->fast_mode == PIT_FAST_XT_REFRESH) {
                    const int l           = ctr->l ? (int) ctr->l : 0x10000;
                    ctr->sync_edge        = target_edge;
                    ctr->clock            = 0;
                    ctr->count            = l;
                    ctr->null_count       = 0;
                    ctr->newcount         = l & 1;
                    ctr->incomplete       = 0;
                    ctr->out              = 1;
                    dev->next_out_edge[i] = target_edge + ((uint64_t) l << 1);
                    pit_refresh_timer_xt(1, 0, dev);
                    continue;
                }

                if (ctr->fast_mode == PIT_FAST_MODE0_LOAD) {
                    const int l           = ctr->l ? (int) ctr->l : 0x10000;
                    ctr->sync_edge        = target_edge;
                    ctr->clock            = 0;
                    ctr->latch            = 0;
                    ctr->s1_det           = 0;
                    ctr->incomplete       = 0;
                    ctr->null_count       = 0;
                    ctr->newcount         = l & 1;
                    ctr->count            = 0;
                    ctr->state            = 3;
                    ctr->fast_mode        = PIT_FAST_NONE;
                    dev->next_out_edge[i] = UINT64_MAX;
                    ctr_set_out(ctr, 1, dev);
                    continue;
                }
            }

            if (ctr->sync_edge < (target_edge - 1))
                ctr_sync_to(dev, ctr, target_edge - 1);

            ctr->sync_edge = target_edge;
            if (ctr->clock_div <= 1)
                pit_ctr_set_clock_common(ctr, dev->clock, dev);
            else {
                if (++ctr->clock_phase >= ctr->clock_div) {
                    ctr->clock_phase = 0;
                    pit_ctr_set_clock_common(ctr, !ctr->clock, dev);
                }
            }
            ctr_update_next_out_edge(dev, i);
        }
    }

    dev->in_callback_step = 0;
    pit_schedule_from_timer(dev);
}

static void
pit_write(uint16_t addr, uint8_t val, void *priv)
{
    pit_t *dev             = (pit_t *) priv;
    int    t               = (addr & 3);
    int    need_reschedule = 0;
    ctr_t *ctr;

    pit_io_sync();

    if ((dev->flags & (PIT_8254 | PIT_EXT_IO))) {
        pit_log("[%04X:%08X] pit_write(%04X, %02X, %016" PRIX64 ")\n",
                CS, cpu_state.pc, addr, val, (uint64_t) (uintptr_t) priv);
    }

    switch (addr & 3) {
        case 3: /* control */
            t = val >> 6;

            if (t == 3) {
                if (dev->flags & PIT_8254) {
                    /* This is 8254-only. */
                    if (!(val & 0x20) || !(val & 0x10)) {
                        pit_catch_up_time(dev);
                        if (val & 2)
                            ctr_sync(dev, 0);
                        if (val & 4)
                            ctr_sync(dev, 1);
                        if (val & 8)
                            ctr_sync(dev, 2);
                    }
                    if (!(val & 0x20)) {
                        if (val & 2)
                            ctr_latch_count(&dev->counters[0]);
                        if (val & 4)
                            ctr_latch_count(&dev->counters[1]);
                        if (val & 8)
                            ctr_latch_count(&dev->counters[2]);
                        if ((dev->flags & (PIT_8254 | PIT_EXT_IO))) {
                            pit_log("PIT %i: Initiated readback command\n", t);
                        }
                    }
                    if (!(val & 0x10)) {
                        if (val & 2)
                            ctr_latch_status(&dev->counters[0]);
                        if (val & 4)
                            ctr_latch_status(&dev->counters[1]);
                        if (val & 8)
                            ctr_latch_status(&dev->counters[2]);
                    }
                }
            } else {
                dev->ctrl = val;
                ctr       = &dev->counters[t];
                pit_catch_up_time(dev);
                ctr_sync(dev, t);

                if (!(dev->ctrl & 0x30)) {
                    ctr_latch_count(ctr);
                    if ((dev->flags & (PIT_8254 | PIT_EXT_IO))) {
                        pit_log("PIT %i: Initiated latched read, %i bytes latched\n",
                            t, ctr->latched);
                    }
                } else {
                    ctr->ctrl = val;
                    ctr->rm = ctr->wm = (ctr->ctrl >> 4) & 3;
                    ctr->m            = (val >> 1) & 7;
                    if (ctr->m > 5)
                        ctr->m &= 3;
                    ctr->null_count = 1;
                    ctr->bcd        = (ctr->ctrl & 0x01);
                    ctr_set_out(ctr, !!ctr->m, dev);
                    /* Reprogramming counter 0 drops OUT0 to the mode's starting level, which
                       withdraws an IRQ0 request pit_irq0_timer() kept while IRQ0 was masked. The
                       IBM PS/1 2121's POST masks IRQ0, sets mode 0, unmasks IRQ0 and waits for the
                       terminal count: a stale tick came in at the unmask instead, and it stopped
                       at "103" (system timer interrupt). */
                    if (!ctr->out && (t == 0) && (dev == pit_devs[0].data))
                        picintc(1);
                    ctr->state             = 0;
                    ctr->fast_mode         = PIT_FAST_NONE;
                    dev->next_out_edge[t]  = UINT64_MAX;
                    if (t == 1)
                        dev->refresh_next_edge = 0;
                    if (ctr->latched) {
                        if ((dev->flags & (PIT_8254 | PIT_EXT_IO))) {
                            pit_log("PIT %i: Reload while counter is latched\n", t);
                        }
                        ctr->rl--;
                    }

                    if ((dev->flags & (PIT_8254 | PIT_EXT_IO))) {
                        pit_log("PIT %i: M = %i, RM/WM = %i, State = %i, Out = %i\n", t, ctr->m, ctr->rm, ctr->state, ctr->out);
                    }
                }
            }
            break;

        case 0:
        case 1:
        case 2: /* the actual timers */
            ctr = &dev->counters[t];
            pit_catch_up_time(dev);
            ctr_sync(dev, t);

            switch (ctr->wm) {
                case 0:
                    /* This should never happen. */
                    break;
                case 1:
                    ctr->l = val;
                    ctr->lback = ctr->l;
                    ctr->lback2 = ctr->l;
                    if ((dev->flags & (PIT_8254 | PIT_EXT_IO))) {
                        pit_log("PIT %i (1): Written byte %02X, latch now %04X\n", t, val, ctr->l);
                    }
                    if (ctr->m == 0)
                        ctr_set_out(ctr, 0, dev);
                    ctr_load(ctr);
                    ctr_update_next_out_edge(dev, t);
                    need_reschedule = 1;
                    break;
                case 2:
                    ctr->l = (val << 8);
                    ctr->lback = ctr->l;
                    ctr->lback2 = ctr->l;
                    if ((dev->flags & (PIT_8254 | PIT_EXT_IO))) {
                        pit_log("PIT %i (2): Written byte %02X, latch now %04X\n", t, val, ctr->l);
                    }
                    if (ctr->m == 0)
                        ctr_set_out(ctr, 0, dev);
                    ctr_load(ctr);
                    ctr_update_next_out_edge(dev, t);
                    need_reschedule = 1;
                    break;
                case 3:
                case 0x83:
                    if (ctr->wm & 0x80) {
                        ctr->l = (ctr->l & 0x00ff) | (val << 8);
                        ctr->lback = ctr->l;
                        ctr->lback2 = ctr->l;
                        if ((dev->flags & (PIT_8254 | PIT_EXT_IO))) {
                            pit_log("PIT %i (0x83): Written high byte %02X, latch now %04X\n", t, val, ctr->l);
                        }
                        ctr->wm &= ~0x80;
                        ctr_load(ctr);
                        ctr_update_next_out_edge(dev, t);
                        need_reschedule = 1;
                    } else {
                        ctr->l = (ctr->l & 0xff00) | val;
                        ctr->lback = ctr->l;
                        ctr->lback2 = ctr->l;
                        if ((dev->flags & (PIT_8254 | PIT_EXT_IO))) {
                            pit_log("PIT %i (3): Written low byte %02X, latch now %04X\n", t, val, ctr->l);
                        }
                        if (ctr->m == 0) {
                            ctr->state            = 0;
                            ctr->fast_mode        = PIT_FAST_NONE;
                            dev->next_out_edge[t] = UINT64_MAX;
                            if (t == 1)
                                dev->refresh_next_edge = 0;
                            ctr_set_out(ctr, 0, dev);
                        } else if ((t == 1) && (ctr->out_func == pit_refresh_timer_at))
                            dev->refresh_next_edge = 0;
                        if (ctr->out_func == pit_refresh_timer_xt) {
                            ctr_update_next_out_edge(dev, t);
                            need_reschedule = 1;
                        }
                        ctr->wm |= 0x80;
                    }
                    break;

                default:
                    break;
            }
            break;

        default:
            break;
    }

    if (need_reschedule)
        pit_reschedule(dev);
}

extern uint8_t *ram;

uint8_t
pit_read_reg(void *priv, uint8_t reg)
{
    pit_t  *dev = (pit_t *) priv;
    uint8_t ret = 0xff;

    switch (reg) {
        case 0x00:
        case 0x02:
        case 0x04:
            ret = dev->counters[reg >> 1].l & 0xff;
            break;
        case 0x01:
        case 0x03:
        case 0x05:
            ret = (dev->counters[reg >> 1].l >> 8) & 0xff;
            break;
        case 0x06:
            ret = dev->ctrl;
            break;
        case 0x07:
            /* The SiS 551x datasheet is unclear about how exactly
               this register is structured.
               Update: But the SiS 5571 datasheet is clear. */
            ret = (dev->counters[0].rm & 0x80) ? 0x01 : 0x00;
            ret |= (dev->counters[1].rm & 0x80) ? 0x02 : 0x00;
            ret |= (dev->counters[2].rm & 0x80) ? 0x04 : 0x00;
            ret |= (dev->counters[0].wm & 0x80) ? 0x08 : 0x00;
            ret |= (dev->counters[1].wm & 0x80) ? 0x10 : 0x00;
            ret |= (dev->counters[2].wm & 0x80) ? 0x20 : 0x00;
            break;
    }

    return ret;
}

static uint8_t
pit_read(uint16_t addr, void *priv)
{
    pit_t  *dev = (pit_t *) priv;
    uint8_t ret = 0xff;
    int     count;
    int     t = (addr & 3);
    ctr_t  *ctr;

    pit_io_sync();

    switch (addr & 3) {
        case 3: /* Control. */
            /* This is 8254-only, 8253 returns 0x00. */
            ret = (dev->flags & PIT_8254) ? dev->ctrl : 0x00;
            break;

        case 0:
        case 1:
        case 2: /* The actual timers. */
            ctr = &dev->counters[t];

            if (ctr->do_read_status) {
                ctr->do_read_status = 0;
                ret                 = ctr->read_status;
                break;
            }

            if (ctr->latched) {
                ret = (ctr->rl) >> ((ctr->rm & 0x80) ? 8 : 0);
                ctr->rm ^= 0x80;
                ctr->latched--;
            } else {
                pit_catch_up_time(dev);
                ctr_sync(dev, t);
                count = (ctr->state == 1) ? ctr->l : ctr->count;

                switch (ctr->rm) {
                    case 0:
                    case 0x80:
                        ret = 0x00;
                        break;

                    case 1:
                        ret = count & 0xff;
                        break;

                    case 2:
                        ret = count >> 8;
                        break;

                    case 3:
                    case 0x83:
                        /* Yes, wm is correct here - this is to ensure correct readout while the
                           count is being written. */
                        if (ctr->wm & 0x80)
                            ret = ~(ctr->l & 0xff);
                        else
                            ret = count >> ((ctr->rm & 0x80) ? 8 : 0);

                        ctr->rm ^= 0x80;
                        break;

                    default:
                        break;
                }
            }
            break;

        default:
            break;
    }

    if ((dev->flags & (PIT_8254 | PIT_EXT_IO))) {
        pit_log("[%04X:%08X] pit_read(%04X, %016" PRIX64 ") = %02X\n",
                CS, cpu_state.pc, addr, (uint64_t) (uintptr_t) priv, ret);
    }

    return ret;
}

/* The 8253 sits on the 16-bit bus, so its A0/A1 come from CPU A1/A2
   and the four registers appear on even addresses. */
uint8_t
pit_read_even(uint16_t addr, void *priv)
{
    return pit_read((uint16_t) ((addr & 0x0006u) >> 1), priv);
}

void
pit_write_even(uint16_t addr, uint8_t val, void *priv)
{
    pit_write((uint16_t) ((addr & 0x0006u) >> 1), val, priv);
}

void
pit_irq0_timer_ps2(int new_out, int old_out, UNUSED(void *priv))
{
    if (new_out && !old_out) {
        picint(1);
        pit_devs[1].set_gate(pit_devs[1].data, 0, 1);
    }

    if (!new_out)
        picintc(1);

    if (!new_out && old_out)
        pit_devs[1].ctr_clock(pit_devs[1].data, 0);
}

void
pit_refresh_timer_xt(int new_out, int old_out, UNUSED(void *priv))
{
    if (new_out && !old_out)
        dma_channel_read(0);
}

void
pit_refresh_timer_at(int new_out, int old_out, UNUSED(void *priv))
{
    if (refresh_at_enable && new_out && !old_out)
        ppi.pb ^= 0x10;
}

void
pit_speaker_timer(int new_out, UNUSED(int old_out), UNUSED(void *priv))
{
    if (cassette != NULL)
        pc_cas_set_out(cassette, new_out);

    speaker_set_out(new_out);

    ppispeakon = new_out;
}

void
pit_nmi_timer_ps2(int new_out, UNUSED(int old_out), UNUSED(void *priv))
{
    nmi = new_out;

    if (nmi)
        nmi_auto_clear = 1;
}

static void
ctr_reset(ctr_t *ctr)
{
    ctr->ctrl        = 0;
    ctr->m           = 0;
    ctr->gate        = 0;
    ctr->l           = 0xffff;
    ctr->using_timer = 1;
    ctr->state       = 0;
    ctr->null_count  = 1;

    ctr->latch = 0;

    ctr->s1_det    = 0;
    ctr->l_det     = 0;
    ctr->fast_mode = PIT_FAST_NONE;
}

void
pit_device_reset(pit_t *dev)
{
    pit_catch_up_time(dev);
    for (uint8_t i = 0; i < NUM_COUNTERS; i++)
        ctr_sync(dev, i);

    dev->clock             = 0;
    dev->clock_base        = (uint8_t) (dev->total_edges & 1ULL);
    dev->refresh_next_edge = 0;

    for (uint8_t i = 0; i < NUM_COUNTERS; i++) {
        ctr_reset(&dev->counters[i]);
        dev->counters[i].sync_edge = dev->total_edges;
        dev->next_out_edge[i]      = UINT64_MAX;
    }

    pit_reschedule(dev);
}

void
pit_reset(pit_t *dev)
{
    memset(dev, 0, sizeof(pit_t));

    dev->clock = 0;

    for (uint8_t i = 0; i < NUM_COUNTERS; i++) {
        ctr_reset(&dev->counters[i]);
        dev->next_out_edge[i] = UINT64_MAX;
    }

    /* Disable speaker gate. */
    dev->counters[2].gate = 0;
}

void
pit_handler(int set, uint16_t base, int size, void *priv)
{
    io_handler(set, base, size, pit_read, NULL, NULL, pit_write, NULL, NULL, priv);
}

void
pit_set_pit_const(void *data, uint64_t pit_const)
{
    pit_t *pit = (pit_t *) data;

    pit_catch_up_time(pit);
    if (!pit->in_callback_step && timer_is_enabled(&pit->callback_timer)) {
        if (!pit->half_const_pending && (pit->scheduled_edges > 1)) {
            pit_sync_tsc_shift(pit);
            pit->scheduled_edges = 1;
            timer_disable(&pit->callback_timer);
            pit->callback_timer.ts_integer = pit->next_edge_int;
            pit->callback_timer.ts_frac    = pit->next_edge_frac;
            pit->cached_sched_int          = pit->next_edge_int;
            timer_enable(&pit->callback_timer);
        }
        pit->half_const_pending = 1;
    }
    pit->pit_const = pit_const;
    pit_update_const_cache(pit);
}

void
pit_restart_timer(pit_t *dev)
{
    if ((dev == NULL) || (dev->flags & (PIT_PS2 | PIT_CUSTOM_CLOCK)))
        return;

    dev->half_const_pending = 0;
    dev->scheduled_edges    = 1;
    timer_set_delay_u64(&dev->callback_timer, dev->half_const);
    dev->next_edge_int      = dev->callback_timer.ts_integer;
    dev->next_edge_frac     = dev->callback_timer.ts_frac;
    dev->cached_sched_int   = dev->callback_timer.ts_integer;
    pit_reschedule(dev);
}

static void
pit_speed_changed(void *priv)
{
    pit_set_pit_const(priv, PITCONST);
}

static void
pit_close(void *priv)
{
    pit_t *dev = (pit_t *) priv;

    if (dev == pit_devs[0].data)
        pit_devs[0].data = NULL;

    if (dev == pit_devs[1].data)
        pit_devs[1].data = NULL;
    if (dev == pit_ps2_watchdog)
        pit_ps2_watchdog = NULL;

    if (dev != NULL) {
        timer_disable(&dev->callback_timer);
        free(dev);
    }
}

static void *
pit_init(const device_t *info)
{
    pit_t *dev = (pit_t *) calloc(1, sizeof(pit_t));

    pit_reset(dev);

    pit_set_pit_const(dev, PITCONST);

    dev->flags = info->local;

    if (!(dev->flags & PIT_PS2) && !(dev->flags & PIT_CUSTOM_CLOCK)) {
        timer_add(&dev->callback_timer, pit_timer_over, (void *) dev, 0);
        dev->scheduled_edges = 1;
        timer_set_delay_u64(&dev->callback_timer, dev->half_const);
        dev->next_edge_int    = dev->callback_timer.ts_integer;
        dev->next_edge_frac   = dev->callback_timer.ts_frac;
        dev->cached_sched_int = dev->callback_timer.ts_integer;
        pit_reschedule(dev);
    }

    dev->dev_priv = NULL;

    if (!(dev->flags & PIT_EXT_IO)) {
        io_sethandler((dev->flags & PIT_SECONDARY) ? 0x0048 : 0x0040, 0x0004,
                      pit_read, NULL, NULL, pit_write, NULL, NULL, dev);
    }

    return dev;
}

const device_t i8253_device = {
    .name          = "Intel 8253/8253-5 Programmable Interval Timer",
    .internal_name = "i8253",
    .flags         = DEVICE_ISA | DEVICE_PIT,
    .local         = PIT_8253,
    .init          = pit_init,
    .close         = pit_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = pit_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t i8253_ext_io_device = {
    .name          = "Intel 8253 Programmable Interval Timer (External I/O)",
    .internal_name = "i8253_ext_io",
    .flags         = DEVICE_ISA,
    .local         = PIT_8253 | PIT_EXT_IO,
    .init          = pit_init,
    .close         = pit_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t i8254_device = {
    .name          = "Intel 8254 Programmable Interval Timer",
    .internal_name = "i8254",
    .flags         = DEVICE_ISA | DEVICE_PIT,
    .local         = PIT_8254,
    .init          = pit_init,
    .close         = pit_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = pit_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t i8254_sec_device = {
    .name          = "Intel 8254 Programmable Interval Timer (Secondary)",
    .internal_name = "i8254_sec",
    .flags         = DEVICE_ISA,
    .local         = PIT_8254 | PIT_SECONDARY,
    .init          = pit_init,
    .close         = pit_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = pit_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t i8254_ext_io_device = {
    .name          = "Intel 8254 Programmable Interval Timer (External I/O)",
    .internal_name = "i8254_ext_io",
    .flags         = DEVICE_ISA,
    .local         = PIT_8254 | PIT_EXT_IO,
    .init          = pit_init,
    .close         = pit_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t i8254_ps2_device = {
    .name          = "Intel 8254 Programmable Interval Timer (PS/2)",
    .internal_name = "i8254_ps2",
    .flags         = DEVICE_ISA,
    .local         = PIT_8254 | PIT_PS2 | PIT_EXT_IO,
    .init          = pit_init,
    .close         = pit_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = pit_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

pit_t *
pit_common_init(int type, void (*out0)(int new_out, int old_out, void *priv), void (*out1)(int new_out, int old_out, void *priv))
{
    void *pit;

    pit_intf_t *pit_intf = &pit_devs[0];

    switch (type) {
        default:
        case PIT_8253:
            pit       = device_add(&i8253_device);
            *pit_intf = pit_classic_intf;
            break;
        case PIT_8254:
            pit       = device_add(&i8254_device);
            *pit_intf = pit_classic_intf;
            break;
        case PIT_8253_FAST:
            pit       = device_add(&i8253_fast_device);
            *pit_intf = pit_fast_intf;
            break;
        case PIT_8254_FAST:
            pit       = device_add(&i8254_fast_device);
            *pit_intf = pit_fast_intf;
            break;
    }

    pit_intf->data = pit;

    for (uint8_t i = 0; i < 3; i++) {
        pit_intf->set_gate(pit_intf->data, i, 1);
        pit_intf->set_using_timer(pit_intf->data, i, 1);
    }

    pit_intf->set_out_func(pit_intf->data, 0, out0);
    pit_intf->set_out_func(pit_intf->data, 1, out1);
    pit_intf->set_out_func(pit_intf->data, 2, pit_speaker_timer);
    pit_intf->set_load_func(pit_intf->data, 2, speaker_set_count);

    pit_intf->set_gate(pit_intf->data, 2, 0);

    return pit;
}

pit_t *
pit_ps2_init(int type)
{
    void *pit;

    pit_intf_t *ps2_pit = &pit_devs[1];

    switch (type) {
        default:
        case PIT_8254:
            pit      = device_add(&i8254_ps2_device);
            *ps2_pit = pit_classic_intf;
            break;

        case PIT_8254_FAST:
            pit      = device_add(&i8254_ps2_fast_device);
            *ps2_pit = pit_fast_intf;
            break;
    }

    ps2_pit->data    = pit;
    pit_ps2_watchdog = pit;

    ps2_pit->set_gate(ps2_pit->data, 0, 0);
    for (int i = 0; i < 3; i++) {
        ps2_pit->set_using_timer(ps2_pit->data, i, 0);
    }

    io_sethandler(0x0044, 0x0001, ps2_pit->read, NULL, NULL, ps2_pit->write, NULL, NULL, pit);
    io_sethandler(0x0047, 0x0001, ps2_pit->read, NULL, NULL, ps2_pit->write, NULL, NULL, pit);

    pit_devs[0].set_out_func(pit_devs[0].data, 0, pit_irq0_timer_ps2);
    ps2_pit->set_out_func(ps2_pit->data, 0, pit_nmi_timer_ps2);

    return pit;
}

void
pit_change_pas16_consts(double prescale)
{
    PAS16CONST  = (uint64_t) ((PAS16CONSTD / prescale) * (double) (1ULL << 32));
    PAS16CONST2 = (uint64_t) ((PAS16CONST2D / prescale) * (double) (1ULL << 32));
}

void
pit_set_clock(uint32_t clock)
{
    /* Set default CPU/crystal clock and xt_cpu_multi. */
    if (cpu_s->cpu_type >= CPU_286) {
        uint32_t remainder = (clock % 100000000);
        if (remainder == 66666666)
            cpuclock = (double) (clock - remainder) + (200000000.0 / 3.0);
        else if (remainder == 33333333)
            cpuclock = (double) (clock - remainder) + (100000000.0 / 3.0);
        else
            cpuclock = (double) clock;

        PITCONSTD    = (cpuclock / 1193182.0);
        PITCONST     = (uint64_t) (PITCONSTD * (double) (1ULL << 32));
#ifdef IMPRECISE_CGACONST
        CGACONST     = (uint64_t) ((cpuclock / (19687503.0 / 11.0)) * (double) (1ULL << 32));
#else
        CGACONST     = (uint64_t) ((cpuclock / (157500000.0 / 88.0)) * (double) (1ULL << 32));
#endif
        ISACONST     = (uint64_t) ((cpuclock / (double) cpu_isa_speed) * (double) (1ULL << 32));
        xt_cpu_multi = 1ULL;
    } else {
        cpuclock     = (157500000.0 / 11.0);
        PITCONSTD    = 12.0;
        PITCONST     = (12ULL << 32ULL);
        CGACONST     = (8ULL << 32ULL);
        xt_cpu_multi = 3ULL;

        switch (cpu_s->rspeed) {
            case 4915200:
                /* EC 1834: 14.7456 MHz crystal, CPU at a third of it. */
                cpuclock = 14745600.0;
                break;
            case 6000000:
                /* 6 MHz 80186/80188 core with xt_cpu_multi = 3. */
                cpuclock = 18000000.0;
                break;
            case 7159092:
                if (cpu_s->cpu_flags & CPU_ALTERNATE_XTAL) {
                    cpuclock     = 28636368.0;
                    xt_cpu_multi = 4ULL;
                } else
                    xt_cpu_multi = 2ULL;
                break;

            case 8000000:
                if ((strcmp(machine_get_internal_name(), "ibmps2_m25") == 0) ||
                    (strcmp(machine_get_internal_name(), "ibmps2_m30") == 0)) {
                    cpuclock = 48000000.0;
                    xt_cpu_multi = 6ULL;
                } else
                    cpuclock = 24000000.0;
                break;
            case 9545456:
                cpuclock = 28636368.0;
                break;
            case 10000000:
                cpuclock = 30000000.0;
                break;
            case 12000000:
                cpuclock = 36000000.0;
                break;
            case 16000000:
                cpuclock = 48000000.0;
                break;

            default:
                if (cpu_s->cpu_flags & CPU_ALTERNATE_XTAL) {
                    cpuclock     = 28636368.0;
                    xt_cpu_multi = 6ULL;
                }
                break;
        }

        if (cpuclock == 28636368.0) {
            PITCONSTD = 24.0;
            PITCONST  = (24ULL << 32LL);
            CGACONST  = (16ULL << 32LL);
        } else if (cpuclock != 14318184.0) {
            PITCONSTD = (cpuclock / 1193182.0);
            PITCONST  = (uint64_t) (PITCONSTD * (double) (1ULL << 32));
#ifdef IMPRECISE_CGACONST
            CGACONST  = (uint64_t) ((cpuclock / (19687503.0 / 11.0)) * (double) (1ULL << 32));
#else
            CGACONST  = (uint64_t) ((cpuclock / (157500000.0 / 88.0)) * (double) (1ULL << 32));
#endif
        }
        
        if ((cpuclock == 18000000.0) || (cpuclock == 24000000.0) || (cpuclock == 48000000.0))
            ISACONST     = (uint64_t) ((cpuclock / 14318184.0) * (double) (1ULL << 32));
        else
            ISACONST = (1ULL << 32ULL);
    }

    /* The Multistation family clocks its 8253 from a 2.0 MHz source instead of
       the PC's 1.19318 MHz, on the 8086 (5550) and the 286 (5535-M) alike, so
       this must stay outside the CPU family branch above. */
    if ((machines[machine].init == machine_xt_ibm5550_init) 
    || (machines[machine].init == machine_xt_ibm5550m_init)
    || (machines[machine].init == machine_xt_ibm5535_init)) {
        PITCONSTD = (cpuclock / 2000000.0); /* CLK input 2.0 MHz */
        PITCONST  = (uint64_t) (PITCONSTD * (double) (1ULL << 32));
    }

    /* The EC 1834 divides its 14.7456 MHz crystal by 12: 1.2288 MHz. */
    if (machines[machine].init == machine_xt_ec1834_init) {
        PITCONSTD = 12.0;
        PITCONST  = (12ULL << 32ULL);
    }

    xt_cpu_multi <<= 32ULL;

    /* Delay for empty I/O ports. */
#if 0
    io_delay = (int) round(((double) cpu_s->rspeed) / 3000000.0);
    if ((machines[machine].init == machine_xt_ibm5550_init) || (machines[machine].init == machine_xt_ibm5535_init))
        io_delay = 8;
#endif

#ifdef WRONG_MDACONST
    MDACONST  = (uint64_t) (cpuclock / 2032125.0 * (double) (1ULL << 32));
#else
    MDACONST  = (uint64_t) (cpuclock / (16257000.0 / 9.0) * (double) (1ULL << 32));
#endif
    HERCCONST = (uint64_t) (cpuclock / 16000000.0 * (double) (1ULL << 32));
    VGACONST1 = (uint64_t) (cpuclock / 25175000.0 * (double) (1ULL << 32));
    VGACONST2 = (uint64_t) (cpuclock / 28322000.0 * (double) (1ULL << 32));
    RTCCONST  = (uint64_t) (cpuclock / 32768.0 * (double) (1ULL << 32));

    TIMER_USEC = (uint64_t) ((cpuclock / 1000000.0) * (double) (1ULL << 32));

    PAS16CONSTD = (cpuclock / 441000.0);
    PAS16CONST  = (uint64_t) (PAS16CONSTD * (double) (1ULL << 32));

    PAS16CONST2D = (cpuclock / 1008000.0);
    PAS16CONST2  = (uint64_t) (PAS16CONST2D * (double) (1ULL << 32));

    PASSCSICONSTD = (cpuclock / (28224000.0 / 14.0));
    PASSCSICONST  = (uint64_t) (PASSCSICONSTD * (double) (1ULL << 32));

    isa_timing = (cpuclock / (double) cpu_isa_speed);
    if (cpu_64bitbus)
        bus_timing = (cpuclock / (cpu_busspeed / 2));
    else
        bus_timing = (cpuclock / cpu_busspeed);
    pci_timing = (cpuclock / (double) cpu_pci_speed);
    agp_timing = (cpuclock / (double) cpu_agp_speed);

    /* PCICLK in us for use with timer_on_auto(). */
    PCICLK = pci_timing / (cpuclock / 1000000.0);
    AGPCLK = agp_timing / (cpuclock / 1000000.0);

    if (cpu_busspeed >= 30000000)
        SYSCLK = bus_timing * 4.0;
    else
        SYSCLK = bus_timing * 3.0;

    video_update_timing();

    device_speed_changed();
}

void *pit_ps2_watchdog = NULL;

static void
pit_ctr_set_clock_div(void *data, int counter_id, int div)
{
    pit_t *pit = (pit_t *) data;
    ctr_t *ctr = &pit->counters[counter_id];

    pit_catch_up_time(pit);
    ctr_sync(pit, counter_id);
    ctr->clock_div   = (div > 1) ? div : 1;
    ctr->clock_phase = 0;
    ctr_update_next_out_edge(pit, counter_id);
    pit_reschedule(pit);
}

static __inline void
pit_refresh_sync_force(pit_t *dev)
{
    const uint8_t mask = dev->refresh_at_mask;
#ifdef USE_DYNAREC
    if (cpu_use_dynarec)
        update_tsc();
#endif
    pit_catch_up_time(dev);
    if (mask & 1)
        ctr_sync(dev, 0);
    if (mask & 2)
        ctr_sync(dev, 1);
    if (mask & 4)
        ctr_sync(dev, 2);
    dev->refresh_next_edge = 0;
}

void
pit_refresh_sync(void)
{
    if ((pit_devs[0].data != NULL) && (pit_devs[0].read == pit_classic_intf.read)) {
        pit_t        *dev  = (pit_t *) pit_devs[0].data;
        const uint8_t mask = dev->refresh_at_mask;
        if (!mask)
            return;

        if ((mask == 2) && !dev->in_callback_step) {
#ifdef USE_DYNAREC
            if (cpu_use_dynarec)
                update_tsc();
#endif
            pit_catch_up_time(dev);
            if (dev->total_edges < dev->refresh_next_edge)
                return;
            ctr_sync_to(dev, &dev->counters[1], dev->total_edges);
            const uint64_t re      = ctr_next_edges_raw(dev, &dev->counters[1], 1);
            dev->refresh_next_edge = (re > 0) ? (dev->total_edges + re) : UINT64_MAX;
            return;
        }

        pit_refresh_sync_force(dev);
    }
}

void
pit_set_refresh_at_enable(int enable)
{
    if (refresh_at_enable != enable) {
        if ((pit_devs[0].data != NULL) && (pit_devs[0].read == pit_classic_intf.read)) {
            pit_t *dev = (pit_t *) pit_devs[0].data;
            if (dev->refresh_at_mask)
                pit_refresh_sync_force(dev);
        }
        refresh_at_enable = enable;
    }
}

const pit_intf_t pit_classic_intf = {
    .read            = &pit_read,
    .write           = &pit_write,
    .get_count       = &pit_ctr_get_count,
    .get_outlevel    = &pit_ctr_get_outlevel,
    .set_gate        = &pit_ctr_set_gate,
    .set_using_timer = &pit_ctr_set_using_timer,
    .set_out_func    = &pit_ctr_set_out_func,
    .set_load_func   = &pit_ctr_set_load_func,
    .ctr_clock       = &ctr_clock,
    .set_pit_const   = &pit_set_pit_const,
    .set_clock_div   = &pit_ctr_set_clock_div,
    .data            = NULL,
};
