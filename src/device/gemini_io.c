/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the Micronics Gemini VL-Bus configuration registers.
 *
 * Authors: nerd73/plant (nerd7b@gmail.com)
 *
 *          Copyright 2026 nerd73.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/timer.h>
#include <86box/io.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/chipset.h>
#include <86box/plat_unused.h>
#include <86box/hdc_ide.h>

typedef struct gemini_io_t {
    uint8_t setup;
    uint8_t regs[2];
} gemini_io_t;

static uint8_t
gemini_io_read(uint16_t port, void *priv)
{
    gemini_io_t *dev = (gemini_io_t *) priv;
    uint8_t      ret = 0xff;

    switch (port) {
        case 0x009c:
            ret = dev->setup;
            break;

        case 0x0102:
        case 0x0103:
            if (!(dev->setup & 0x80))
                ret = dev->regs[port & 1];
            break;
    }

    return ret;
}

static void
gemini_io_write(uint16_t port, uint8_t val, void *priv)
{
    gemini_io_t *dev = (gemini_io_t *) priv;
    uint8_t      valxor;

    switch (port) {
        case 0x009c:
            dev->setup = val;
            break;

        case 0x0102:
        case 0x0103:
            if (dev->setup & 0x80)
                break;

            valxor = dev->regs[port & 1] ^ val;
            dev->regs[port & 1] = val;

            if (port == 0x0103) {
                if (valxor & 0x02) {
                    if (val & 0x02)
                        ide_pri_disable();
                    else
                        ide_pri_enable();
                }

                if (valxor & 0x01) {
                    if (val & 0x01)
                        ide_sec_disable();
                    else
                        ide_sec_enable();
                }
            }
            break;
    }
}

static void
gemini_io_close(void *priv)
{
    gemini_io_t *dev = (gemini_io_t *) priv;

    free(dev);
}

static void
gemini_io_reset(void *priv)
{
    gemini_io_t *dev = (gemini_io_t *) priv;

    if (dev->regs[1] & 0x02)
        ide_pri_enable();

    if (dev->regs[1] & 0x01)
        ide_sec_enable();

    dev->setup   = 0xff;
    dev->regs[0] = 0xff;
    dev->regs[1] = 0x00;
}

static void *
gemini_io_init(UNUSED(const device_t *info))
{
    gemini_io_t *dev = (gemini_io_t *) calloc(1, sizeof(gemini_io_t));
    gemini_io_reset(dev);

    io_sethandler(0x009c, 0x0001, gemini_io_read, NULL, NULL, gemini_io_write, NULL, NULL, dev);
    io_sethandler(0x0102, 0x0002, gemini_io_read, NULL, NULL, gemini_io_write, NULL, NULL, dev);
	
    return dev;
}

const device_t gemini_io_device = {
    .name          = "Micronics Gemini I/O Control",
    .internal_name = "gemini_io",
    .flags         = 0,
    .local         = 0,
    .init          = gemini_io_init,
    .close         = gemini_io_close,
    .reset         = gemini_io_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
