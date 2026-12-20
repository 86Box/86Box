/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Preliminary emulation of the MIC 461/462 chipset.
 *
 * Authors: nerd73, <nerd7b@gmail.com>
 *
 *          Copyright 2026 nerd73.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <math.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/io.h>
#include <86box/timer.h>
#include <86box/pit.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/device.h>
#include <86box/keyboard.h>
#include <86box/machine.h>
#include <86box/plat_unused.h>
#include <86box/chipset.h>

typedef struct mic461_t {
    mem_mapping_t regs_mapping;
	mem_mapping_t dup_c;
	mem_mapping_t dup_e;
    mem_mapping_t dup_f;

    uint8_t shadow_c;
    uint8_t shadow_e;
    uint8_t shadow_f;

    uint8_t wp_c;
    uint8_t wp_e;
    uint8_t wp_f;
	
} mic461_t;

static void
mic461_dup_b(uint32_t addr, uint8_t val, UNUSED(void *priv))
{
    const uint32_t low = addr - 0x00f00000;

    mem_write_ramb_page(addr, val, &pages[addr >> 12]);
    mem_write_ramb_page(low, val, &pages[low >> 12]);
}

static void
mic461_dup_w(uint32_t addr, uint16_t val, UNUSED(void *priv))
{
    const uint32_t low = addr - 0x00f00000;

    mem_write_ramw_page(addr, val, &pages[addr >> 12]);
    mem_write_ramw_page(low, val, &pages[low >> 12]);
}

static void
mic461_dup_l(uint32_t addr, uint32_t val, UNUSED(void *priv))
{
    const uint32_t low = addr - 0x00f00000;

    mem_write_raml_page(addr, val, &pages[addr >> 12]);
    mem_write_raml_page(low, val, &pages[low >> 12]);
}

static void
mic461_add_dup(mic461_t *dev, mem_mapping_t *map, uint32_t base)
{
    mem_mapping_add(map, base, 0x10000,
                    NULL, NULL, NULL,
                    mic461_dup_b, mic461_dup_w, mic461_dup_l,
                    NULL, MEM_MAPPING_INTERNAL, dev);
}

static void
mic461_set_dup(mem_mapping_t *map, uint8_t wp)
{
    if (map->enable == !wp)
        return;

    if (wp)
        mem_mapping_disable(map);
    else
        mem_mapping_enable(map);
}

static void
mic461_set_shadow(uint32_t base, uint32_t size,
                  uint8_t enabled, uint8_t wp)
{
    uint32_t state;

    if (enabled)
        state = MEM_READ_INTERNAL |
                (wp ? MEM_WRITE_DISABLED : MEM_WRITE_INTERNAL);
    else
        state = MEM_READ_EXTANY | MEM_WRITE_EXTANY;

    mem_set_mem_state(base, size, state);
}

static void
mic461_recalc_shadow(mic461_t *dev)
{
    for (uint8_t i = 0; i < 4; i++)
        mic461_set_shadow(0x000c0000 + (i << 14), 0x4000,
                          dev->shadow_c & (1 << i), dev->wp_c);

    mic461_set_shadow(0x000e0000, 0x10000,
                      dev->shadow_e, dev->wp_e);

    mic461_set_shadow(0x000f0000, 0x10000,
                      dev->shadow_f, dev->wp_f);

    shadowbios       = dev->shadow_f;
    shadowbios_write = dev->shadow_f && !dev->wp_f;

    if (mem_size >= 16384) {
        mic461_set_dup(&dev->dup_c, dev->wp_c);
        mic461_set_dup(&dev->dup_e, dev->wp_e);
        mic461_set_dup(&dev->dup_f, dev->wp_f);
    }

    flushmmucache();
}

static void
mic461_write(uint32_t addr, UNUSED(uint8_t val), void *priv)
{
    mic461_t     *dev = (mic461_t *) priv;
    const uint8_t set = !(addr & 4);

    addr &= 0xfff;

    switch (addr) {
        case 0x010:
        case 0x014:
            dev->wp_f = set;
            break;

        case 0x040:
        case 0x044:
        case 0x050:
        case 0x054:
        case 0x060:
        case 0x064:
        case 0x070:
        case 0x074: {
            const uint8_t i    = (addr - 0x40) >> 4;
            const uint8_t mask = 1 << i;

            if (set)
                dev->shadow_c |= mask;
            else
                dev->shadow_c &= ~mask;
            break;
        }

        case 0x080:
        case 0x084:
            dev->shadow_e = set;
            break;

        case 0x090:
        case 0x094:
            dev->wp_e = set;
            break;

        case 0x0a0:
        case 0x0a4:
            dev->wp_c = set;
            break;

        case 0x0b0:
        case 0x0b4:
            dev->shadow_f = set;
            break;

        default:
            return;
    }

    mic461_recalc_shadow(dev);
}

static uint8_t
mic461_read(UNUSED(uint32_t addr), UNUSED(void *priv))
{
    return 0xff;
}

static void
mic461_reset(void *priv)
{
    mic461_t *dev = (mic461_t *) priv;

    dev->shadow_c = 0;
    dev->shadow_e = 0;
    dev->shadow_f = 0;
    dev->wp_c = 0;
    dev->wp_e = 0;
    dev->wp_f = 0;

    mic461_recalc_shadow(dev);
}

static void
mic461_close(void *priv)
{
    mic461_t *dev = (mic461_t *) priv;

    free(dev);
}

static void *
mic461_init(UNUSED(const device_t *info))
{
    mic461_t *dev = (mic461_t *) calloc(1, sizeof(mic461_t));

    mem_mapping_add(&dev->regs_mapping,
                    0x80c00000,
                    0x00001000,
                    mic461_read, NULL, NULL,
                    mic461_write, NULL, NULL,
                    NULL,
                    MEM_MAPPING_INTERNAL,
                    dev);

    mem_set_mem_state(0x80c00000, 0x00001000,
                      MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);

    if (mem_size < 16384)
        mem_remap_top_ex_nomid(384, 16000);
    else {
        mic461_add_dup(dev, &dev->dup_c, 0x00fc0000);
        mic461_add_dup(dev, &dev->dup_e, 0x00fe0000);
        mic461_add_dup(dev, &dev->dup_f, 0x00ff0000);
    }

    mic461_reset(dev);

    return dev;
}

const device_t mic461_device = {
    .name          = "Micronics MIC 461",
    .internal_name = "mic461",
    .flags         = 0,
    .local         = 0,
    .init          = mic461_init,
    .close         = mic461_close,
    .reset         = mic461_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
