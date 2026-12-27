/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the G2 GC100/GC100A chipset.
 *
 *          NOTE: As documentation is currently available only for the
 *          GC100 chipset, the GC100A chipset has been reverese-engineered.
 *          Thus, its behavior may not be fully accurate.
 *
 * Authors: EngiNerd, <webmaster.crrc@yahoo.it>
 *
 *          Copyright 2020-2021 EngiNerd.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/nmi.h>
#include "cpu.h"
#include <86box/timer.h>
#include <86box/pit.h>
#include <86box/mem.h>
#include <86box/device.h>
#include <86box/fdd.h>
#include <86box/fdc.h>
#include <86box/fdc_ext.h>
#include <86box/hdc.h>
#include <86box/gameport.h>
#include <86box/ibm_5161.h>
#include <86box/keyboard.h>
#include <86box/rom.h>
#include <86box/machine.h>
#include <86box/chipset.h>
#include <86box/io.h>
#include <86box/video.h>
#include <86box/plat_unused.h>

#define GC100A_EXT_RAM_BASE 0x000d0000
#define GC100A_EXT_RAM_SIZE 0x00020000
#define GC100A_EXT_RAM_OFF  0x000a0000

typedef struct gc100_t {
    uint8_t       reg[0x10];
    uint8_t       is_gc100a;
    uint8_t       ram_ext_enabled;
    uint8_t       ram_512_hidden;
    mem_mapping_t ram_ext_mapping;
    mem_mapping_t ram_512_hide_mapping;
} gc100_t;

static uint8_t
gc100a_hole_readb(UNUSED(uint32_t addr), UNUSED(void *priv))
{
    return 0xff;
}

static uint16_t
gc100a_hole_readw(UNUSED(uint32_t addr), UNUSED(void *priv))
{
    return 0xffff;
}

static uint32_t
gc100a_hole_readl(UNUSED(uint32_t addr), UNUSED(void *priv))
{
    return 0xffffffff;
}

static void
gc100a_hole_writeb(UNUSED(uint32_t addr), UNUSED(uint8_t val), UNUSED(void *priv))
{
}

static void
gc100a_hole_writew(UNUSED(uint32_t addr), UNUSED(uint16_t val), UNUSED(void *priv))
{
}

static void
gc100a_hole_writel(UNUSED(uint32_t addr), UNUSED(uint32_t val), UNUSED(void *priv))
{
}

static uint8_t
gc100a_ram_readb(uint32_t addr, void *priv)
{
    (void) priv;
    return ram[GC100A_EXT_RAM_OFF + (addr - GC100A_EXT_RAM_BASE)];
}

static uint16_t
gc100a_ram_readw(uint32_t addr, void *priv)
{
    (void) priv;
    return *(const uint16_t *) &ram[GC100A_EXT_RAM_OFF + (addr - GC100A_EXT_RAM_BASE)];
}

static uint32_t
gc100a_ram_readl(uint32_t addr, void *priv)
{
    (void) priv;
    return *(const uint32_t *) &ram[GC100A_EXT_RAM_OFF + (addr - GC100A_EXT_RAM_BASE)];
}

static void
gc100a_ram_writeb(uint32_t addr, uint8_t val, void *priv)
{
    (void) priv;
    ram[GC100A_EXT_RAM_OFF + (addr - GC100A_EXT_RAM_BASE)] = val;
}

static void
gc100a_ram_writew(uint32_t addr, uint16_t val, void *priv)
{
    (void) priv;
    *(uint16_t *) &ram[GC100A_EXT_RAM_OFF + (addr - GC100A_EXT_RAM_BASE)] = val;
}

static void
gc100a_ram_writel(uint32_t addr, uint32_t val, void *priv)
{
    (void) priv;
    *(uint32_t *) &ram[GC100A_EXT_RAM_OFF + (addr - GC100A_EXT_RAM_BASE)] = val;
}

static void
gc100a_update_ram(gc100_t *dev)
{
    uint8_t enable;
    uint8_t hide_512;

    if (!dev->is_gc100a || (mem_size < 768))
        return;

    /* On GC100A (Philips P3120) with 768 KB installed:
       - Port 0xc6 bit 0 = 1 hides 512-640 KB (80000-9FFFF); POST starts with
         bit 0 = 1, fails the 8000:0000 probe, clears bit 0, retries and
         passes, which selects the 768 KB (three 256 KB bank) layout.
       - Port 0xc6 bit 1 = 1 enables the 128 KB window at D0000-EFFFF when
         bit 0 is 0. */
    hide_512 = !!(dev->reg[0x6] & 0x01);
    if (hide_512 != dev->ram_512_hidden) {
        dev->ram_512_hidden = hide_512;
        if (hide_512)
            mem_mapping_enable(&dev->ram_512_hide_mapping);
        else
            mem_mapping_disable(&dev->ram_512_hide_mapping);
    }

    enable = ((dev->reg[0x6] & 0x03) == 0x02);
    if (enable == dev->ram_ext_enabled)
        return;

    dev->ram_ext_enabled = enable;
    if (enable) {
        mem_mapping_enable(&dev->ram_ext_mapping);
        mem_set_mem_state_both(GC100A_EXT_RAM_BASE, GC100A_EXT_RAM_SIZE,
                               MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
    } else {
        mem_mapping_disable(&dev->ram_ext_mapping);
        mem_set_mem_state_both(GC100A_EXT_RAM_BASE, GC100A_EXT_RAM_SIZE,
                               MEM_READ_EXTANY | MEM_WRITE_EXTANY);
    }
}

#ifdef ENABLE_GC100_LOG
int gc100_do_log = ENABLE_GC100_LOG;

static void
gc100_log(const char *fmt, ...)
{
    va_list ap;

    if (gc100_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define gc100_log(fmt, ...)
#endif

static uint8_t
get_fdd_switch_settings(void)
{
    uint8_t fdd_count = 0;

    for (uint8_t i = 0; i < 4; i++) {
        if (fdd_get_flags(&drives[i]))
            fdd_count++;
    }

    if (!fdd_count)
        return 0x00;
    else
        return ((fdd_count - 1) << 6) | 0x01;
}

static uint8_t
get_videomode_switch_settings(void)
{
    if (video_is_mda())
        return 0x30;
    else if (video_is_cga())
        return 0x20; /* 0x10 would be 40x25 */
    else
        return 0x00;
}

static void
gc100_write(uint16_t port, uint8_t val, void *priv)
{
    gc100_t *dev  = (gc100_t *) priv;
    uint16_t addr = port & 0xf;

    dev->reg[addr] = val;

    switch (addr) {
        /* addr 0x2
         * bits 5-7: not used
         * bit 4: intenal memory wait states
         * bits 2-3: external memory wait states
         * bits 0-1: i/o access wait states
         */
        case 2:
            break;

        /* addr 0x3
         * bits 1-7: not used
         * bit 0: turbo 0 xt 1
         */
        case 3:
            if (val & 1)
                cpu_dynamic_switch(0);
            else
                cpu_dynamic_switch(cpu);
            break;

            /* addr 0x5
             * programmable dip-switches
             * bits 6-7: floppy drive number
             * bits 4-5: video mode
             * bits 2-3: memory size
             * bit 1: fpu
             * bit 0: not used
             */

            /* addr 0x6
             * bit 0: bank/size error flag (0 when 512-576 KB probes OK)
             * bit 1: 128 KB RAM window enable at D0000-EFFFF (when bit 0 is 0)
             * bit 3: parity disabled mirror
             * bit 7: set after POST
             */
        case 6:
            gc100a_update_ram(dev);
            break;

            /* addr 0x7 */

        default:
            break;
    }

    gc100_log("GC100: Write %02x at %02x\n", val, port);
}

static uint8_t
gc100_read(uint16_t port, void *priv)
{
    const gc100_t *dev  = (gc100_t *) priv;
    uint8_t        ret  = 0xff;
    uint16_t       addr = port & 0xf;

    ret = dev->reg[addr];

    gc100_log("GC100: Read %02x at %02x\n", ret, port);

    switch (addr) {
        /* addr 0x2
         * bits 5-7: not used
         * bit 4: intenal memory wait states
         * bits 2-3: external memory wait states
         * bits 0-1: i/o access wait states
         */
        case 0x2:
            break;

        /* addr 0x3
         * bits 1-7: not used
         * bit 0: turbo 0 xt 1
         */
        case 0x3:
            break;

        /* addr 0x5
         * programmable dip-switches
         * bits 6-7: floppy drive number
         * bits 4-5: video mode
         * bits 2-3: memory size
         * bit 1: fpu
         * bit 0: not used
         */
        case 0x5:
            ret = ret & 0x0c;
            ret |= get_fdd_switch_settings();
            ret |= get_videomode_switch_settings();
            if (hasfpu)
                ret |= 0x02;
            break;

            /* addr 0x6 */

            /* addr 0x7 */

        default:
            break;
    }

    return ret;
}

static void
gc100_close(void *priv)
{
    gc100_t *dev = (gc100_t *) priv;

    free(dev);
}

static void
gc100_reset(void *priv)
{
    gc100_t *dev = (gc100_t *) priv;

    dev->reg[0x2] = 0xff;
    dev->reg[0x3] = 0x0;
    dev->reg[0x5] = 0x0;
    dev->reg[0x6] = 0x0;
    dev->reg[0x7] = 0x0;

    if (dev->is_gc100a) {
        gc100a_update_ram(dev);
        cpu_dynamic_switch(cpu);
    }
}

static void *
gc100_init(const device_t *info)
{
    gc100_t *dev = (gc100_t *) calloc(1, sizeof(gc100_t));

    dev->is_gc100a = (uint8_t) info->local;
    dev->reg[0x2]  = 0xff;
    dev->reg[0x3]  = 0x0;
    dev->reg[0x5]  = 0x0;
    dev->reg[0x6]  = 0x0;
    dev->reg[0x7]  = 0x0;

    if (dev->is_gc100a) {
        /* GC100A */
        if (mem_size >= 768) {
            mem_mapping_add(&dev->ram_512_hide_mapping,
                            0x00080000, 0x00020000,
                            gc100a_hole_readb, gc100a_hole_readw, gc100a_hole_readl,
                            gc100a_hole_writeb, gc100a_hole_writew, gc100a_hole_writel,
                            NULL, MEM_MAPPING_INTERNAL, dev);
            mem_mapping_disable(&dev->ram_512_hide_mapping);

            mem_mapping_add(&dev->ram_ext_mapping,
                            GC100A_EXT_RAM_BASE, GC100A_EXT_RAM_SIZE,
                            gc100a_ram_readb, gc100a_ram_readw, gc100a_ram_readl,
                            gc100a_ram_writeb, gc100a_ram_writew, gc100a_ram_writel,
                            ram + GC100A_EXT_RAM_OFF, MEM_MAPPING_INTERNAL, dev);
            mem_mapping_disable(&dev->ram_ext_mapping);
        }
        io_sethandler(0x0c2, 0x02, gc100_read, NULL, NULL, gc100_write, NULL, NULL, dev);
        io_sethandler(0x0c5, 0x03, gc100_read, NULL, NULL, gc100_write, NULL, NULL, dev);
    } else {
        /* GC100 */
        io_sethandler(0x022, 0x02, gc100_read, NULL, NULL, gc100_write, NULL, NULL, dev);
        io_sethandler(0x025, 0x01, gc100_read, NULL, NULL, gc100_write, NULL, NULL, dev);
    }

    return dev;
}

const device_t gc100_device = {
    .name          = "G2 GC100",
    .internal_name = "gc100",
    .flags         = 0,
    .local         = 0,
    .init          = gc100_init,
    .close         = gc100_close,
    .reset         = gc100_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t gc100a_device = {
    .name          = "G2 GC100A",
    .internal_name = "gc100a",
    .flags         = 0,
    .local         = 1,
    .init          = gc100_init,
    .close         = gc100_close,
    .reset         = gc100_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
