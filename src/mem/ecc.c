/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Simulated correctable errors in ECC memory.
 *
 *          The memory contents never change. At the configured rate, a
 *          random address in the installed memory is handed to the
 *          chipset, which logs a corrected single-bit error for it in its
 *          error registers if its ECC mode is on, as it would after reading
 *          a 64-bit word with one flipped bit.
 *
 * Authors: Andreas Zdziarstek (https://github.com/gmcn42)
 *
 *          Copyright 2026 Andreas Zdziarstek.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/ecc.h>
#include <86box/plat_unused.h>

typedef struct ecc_t {
    pc_timer_t   timer;
    ecc_report_t report;
    void        *priv;
    uint32_t     rng;
    int          active;
} ecc_t;

static ecc_t *ecc_dev;

#ifdef ENABLE_ECC_LOG
int ecc_do_log = ENABLE_ECC_LOG;

static void
ecc_log(const char *fmt, ...)
{
    va_list ap;

    if (ecc_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define ecc_log(fmt, ...)
#endif

static const device_t ecc_device;

/* A private generator (xorshift32) with a fixed seed, so that a run gets the
   same error addresses every time and other users of random_generate() are
   not disturbed. */
static uint32_t
ecc_random(ecc_t *dev)
{
    dev->rng ^= dev->rng << 13;
    dev->rng ^= dev->rng >> 17;
    dev->rng ^= dev->rng << 5;

    return dev->rng;
}

static void
ecc_timer(void *priv)
{
    ecc_t         *dev  = (ecc_t *) priv;
    const uint64_t ram  = ((uint64_t) mem_size) << 10;
    uint64_t       addr = ((uint64_t) ecc_random(dev) << 32) | ecc_random(dev);

    addr = (addr % ram) & ~7ULL;

    ecc_log("ECC: Simulated correctable error at %08X\n", (uint32_t) addr);
    if (dev->report)
        dev->report((uint32_t) addr, dev->priv);

    timer_on_auto(&dev->timer, 3600000000.0 / (double) mem_ecc_rate);
}

void
ecc_register(ecc_report_t report, void *priv)
{
    if (!mem_ecc || !mem_ecc_rate)
        return;

    ecc_dev         = device_add(&ecc_device);
    ecc_dev->report = report;
    ecc_dev->priv   = priv;
}

void
ecc_set_active(int active)
{
    if ((ecc_dev == NULL) || (!!active == ecc_dev->active))
        return;

    ecc_dev->active = !!active;
    ecc_log("ECC: Simulated errors %s\n", active ? "started" : "stopped");

    if (active)
        timer_on_auto(&ecc_dev->timer, 3600000000.0 / (double) mem_ecc_rate);
    else
        timer_stop(&ecc_dev->timer);
}

static void
ecc_close(void *priv)
{
    ecc_t *dev = (ecc_t *) priv;

    ecc_dev = NULL;
    free(dev);
}

static void *
ecc_init(UNUSED(const device_t *info))
{
    ecc_t *dev = (ecc_t *) calloc(1, sizeof(ecc_t));

    dev->rng = 0x86b0ecc1;

    timer_add(&dev->timer, ecc_timer, dev, 0);

    ecc_log("ECC: %u simulated correctable errors per hour\n", mem_ecc_rate);

    return dev;
}

static const device_t ecc_device = {
    .name          = "Simulated ECC memory errors",
    .internal_name = "ecc",
    .flags         = 0,
    .local         = 0,
    .init          = ecc_init,
    .close         = ecc_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
