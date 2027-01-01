/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the Chips & Technologies CS4031 chipset.
 *
 * Authors: Tiseno100
 *
 *          Copyright 2021 Tiseno100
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
#include <86box/mem.h>
#include <86box/plat_unused.h>
#include <86box/port_92.h>
#include <86box/chipset.h>

typedef struct cs4031_t {
    uint8_t    index;
    uint8_t    regs[256];
    port_92_t *port_92;

    /* DRAM blocks, as the registers have them and as fitted. All in MB. */
    uint8_t       block_size[4];
    uint8_t       block_base[4];
    int16_t       pages[128];  /* the MB of RAM behind each MB of addresses, or -1 */
    uint8_t       narrow[128]; /* 256K deep chips addressed as deeper ones */
    mem_mapping_t dram_mapping;
} cs4031_t;

#ifdef ENABLE_CS4031_LOG
int cs4031_do_log = ENABLE_CS4031_LOG;

static void
cs4031_log(const char *fmt, ...)
{
    va_list ap;

    if (cs4031_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define cs4031_log(fmt, ...)
#endif

static void
cs4031_shadow_recalc(cs4031_t *dev)
{
    mem_set_mem_state_both(0xa0000, 0x10000, (dev->regs[0x18] & 0x01) ? (MEM_READ_INTERNAL | MEM_WRITE_INTERNAL) : (MEM_READ_EXTANY | MEM_WRITE_EXTANY));
    mem_set_mem_state_both(0xb0000, 0x10000, (dev->regs[0x18] & 0x02) ? (MEM_READ_INTERNAL | MEM_WRITE_INTERNAL) : (MEM_READ_EXTANY | MEM_WRITE_EXTANY));

    for (uint32_t i = 0; i < 7; i++) {
        if (i < 4)
            mem_set_mem_state_both(0xc0000 + (i << 14), 0x4000, ((dev->regs[0x19] & (1 << i)) ? MEM_READ_INTERNAL : MEM_READ_EXTANY) | ((dev->regs[0x1a] & (1 << i)) ? MEM_WRITE_INTERNAL : MEM_WRITE_EXTANY));
        else
            mem_set_mem_state_both(0xd0000 + ((i - 4) << 16), 0x10000, ((dev->regs[0x19] & (1 << i)) ? MEM_READ_INTERNAL : MEM_READ_EXTANY) | ((dev->regs[0x1a] & (1 << i)) ? MEM_WRITE_INTERNAL : MEM_WRITE_EXTANY));
    }
    shadowbios       = !!(dev->regs[0x19] & 0x40);
    shadowbios_write = !!(dev->regs[0x1a] & 0x40);
}

/* Where an address is in RAM, or -1. The row address of 1M and 4M deep chips has
   A20 in place of A11, which is their column address 9; 256K deep chips do not
   have that one, so they ignore A11. */
static int
cs4031_dram_addr(const cs4031_t *dev, uint32_t addr)
{
    const int page = (addr >> 20) & 0x7f;

    if (dev->pages[page] < 0)
        return -1;
    if (dev->narrow[page])
        addr = (addr & 0xff7ff) | ((addr >> 9) & 0x800);

    return (dev->pages[page] << 20) | (addr & 0xfffff);
}

static uint8_t
cs4031_dram_read(uint32_t addr, void *priv)
{
    const int pos = cs4031_dram_addr((cs4031_t *) priv, addr);

    return (pos < 0) ? 0xff : ram[pos];
}

static uint16_t
cs4031_dram_readw(uint32_t addr, void *priv)
{
    return cs4031_dram_read(addr, priv) | (cs4031_dram_read(addr + 1, priv) << 8);
}

static uint32_t
cs4031_dram_readl(uint32_t addr, void *priv)
{
    return cs4031_dram_readw(addr, priv) | (cs4031_dram_readw(addr + 2, priv) << 16);
}

static void
cs4031_dram_write(uint32_t addr, uint8_t val, void *priv)
{
    const int pos = cs4031_dram_addr((cs4031_t *) priv, addr);

    if (pos >= 0)
        ram[pos] = val;
}

static void
cs4031_dram_writew(uint32_t addr, uint16_t val, void *priv)
{
    cs4031_dram_write(addr, val & 0xff, priv);
    cs4031_dram_write(addr + 1, val >> 8, priv);
}

static void
cs4031_dram_writel(uint32_t addr, uint32_t val, void *priv)
{
    cs4031_dram_writew(addr, val & 0xffff, priv);
    cs4031_dram_writew(addr + 2, val >> 16, priv);
}

/* The blocks that can be interleaved, as pairs with the same start address. */
static int
cs4031_interleaved(const cs4031_t *dev, int a, int b)
{
    const int type_a = (dev->regs[0x12 + (a >> 1)] >> ((a & 1) << 2)) & 0x07;
    const int type_b = (dev->regs[0x12 + (b >> 1)] >> ((b & 1) << 2)) & 0x07;

    return (dev->regs[0x11] & (1 << a)) && (dev->regs[0x11] & (1 << b)) && (type_a == type_b) &&
           (dev->regs[0x14 + a] == dev->regs[0x14 + b]);
}

/* The four DRAM blocks. A BIOS finds out what is fitted by enabling a block as
   if it had 4M deep chips: an empty one does not answer, and smaller chips
   repeat. RAM is only accessed through this mapping while the registers do not
   add up to all of the RAM from address 0 up. */
static void
cs4031_block_recalc(cs4031_t *dev)
{
    const int mbs    = mem_size >> 10;
    int       linear = 1;

    for (int i = 0; i < 128; i++) {
        dev->pages[i]  = -1;
        dev->narrow[i] = 0;
    }

    for (int i = 0; i < 4; i++) {
        const int type  = (dev->regs[0x12 + (i >> 1)] >> ((i & 1) << 2)) & 0x07;
        const int size  = ((type >= 1) && (type <= 3)) ? (1 << ((type - 1) << 1)) : 0;
        const int start = dev->regs[0x14 + i] & 0x7f;
        int       pair  = 0;

        if (!dev->block_size[i])
            continue;

        /* Pages of two blocks take turns: that is all of the RAM of both. */
        for (int j = i + 1; j < 4; j += 2)
            pair |= (dev->block_size[j] == dev->block_size[i]) && (size == dev->block_size[i]) &&
                    (dev->block_base[j] == (dev->block_base[i] + size)) && cs4031_interleaved(dev, i, j);

        for (int j = 0; j < (size << pair); j++) {
            dev->pages[(start + j) & 0x7f]  = dev->block_base[i] + (j % (dev->block_size[i] << pair));
            dev->narrow[(start + j) & 0x7f] = (dev->block_size[i] == 1) && (size > 1);
        }

        if (pair)
            i++;
    }

    for (int i = 0; i < 128; i++) {
        linear &= (dev->pages[i] == ((i < mbs) ? i : -1)) && !dev->narrow[i];

        if ((i > 0) && (i >= mbs)) {
            const int state = (dev->pages[i] < 0) ? (MEM_READ_EXTANY | MEM_WRITE_EXTANY) :
                                                    (MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
            mem_set_mem_state_both(i << 20, 1 << 20, state);
        }
    }

    if (linear)
        mem_mapping_disable(&dev->dram_mapping);
    else
        mem_mapping_enable(&dev->dram_mapping);

    flushmmucache();
}

/* Fits the RAM in one or two blocks. Sizes that need more are always accessible
   as a whole, whatever the registers say. */
static void
cs4031_block_init(cs4031_t *dev)
{
    int left = mem_size >> 10;
    int base = 0;

    for (int i = 0; i < 2; i++) {
        dev->block_size[i] = (left >= 16) ? 16 : (left >= 4) ? 4 : (left >= 1) ? 1 : 0;
        dev->block_base[i] = base;
        base += dev->block_size[i];
        left -= dev->block_size[i];
    }

    if (left || (mem_size & 1023)) {
        dev->block_size[0] = 0;
        return;
    }

    mem_mapping_add(&dev->dram_mapping, 0x00000000, 0x08000000,
                    cs4031_dram_read, cs4031_dram_readw, cs4031_dram_readl,
                    cs4031_dram_write, cs4031_dram_writew, cs4031_dram_writel,
                    NULL, MEM_MAPPING_INTERNAL, dev);
    cs4031_block_recalc(dev);
}

static void
cs4031_write(uint16_t addr, uint8_t val, void *priv)
{
    cs4031_t *dev = (cs4031_t *) priv;

    switch (addr) {
        case 0x22:
            dev->index = val;
            break;
        case 0x23:
            cs4031_log("CS4031: dev->regs[%02x] = %02x\n", dev->index, val);
            switch (dev->index) {
                case 0x05:
                    dev->regs[dev->index] = val & 0x3f;
                    break;

                case 0x06:
                    dev->regs[dev->index] = val & 0xbc;
                    break;

                case 0x07:
                    dev->regs[dev->index] = val & 0x0f;
                    break;

                case 0x10:
                    dev->regs[dev->index] = val & 0x3d;
                    break;

                case 0x11:
                    dev->regs[dev->index] = val & 0x8f;
                    if (dev->block_size[0])
                        cs4031_block_recalc(dev);
                    break;

                case 0x12:
                case 0x13:
                    dev->regs[dev->index] = val & 0x77;
                    if (dev->block_size[0])
                        cs4031_block_recalc(dev);
                    break;

                case 0x14:
                case 0x15:
                case 0x16:
                case 0x17:
                    dev->regs[dev->index] = val & 0x7f;
                    if (dev->block_size[0])
                        cs4031_block_recalc(dev);
                    break;

                case 0x18:
                    dev->regs[dev->index] = val & 0xf3;
                    cs4031_shadow_recalc(dev);
                    break;

                case 0x19:
                case 0x1a:
                    dev->regs[dev->index] = val & 0x7f;
                    cs4031_shadow_recalc(dev);
                    break;

                case 0x1b:
                    dev->regs[dev->index] = val;
                    break;

                case 0x1c:
                    dev->regs[dev->index] = val & 0xb3;
                    port_92_set_features(dev->port_92, val & 0x10, val & 0x20);
                    break;

                default:
                    break;
            }
            break;

            default:
                break;
    }
}

static uint8_t
cs4031_read(uint16_t addr, void *priv)
{
    const cs4031_t *dev = (cs4031_t *) priv;

    return (addr == 0x23) ? dev->regs[dev->index] : 0xff;
}

static void
cs4031_close(void *priv)
{
    cs4031_t *dev = (cs4031_t *) priv;

    free(dev);
}

static void *
cs4031_init(UNUSED(const device_t *info))
{
    cs4031_t *dev = (cs4031_t *) calloc(1, sizeof(cs4031_t));

    dev->port_92 = device_add(&port_92_device);

    dev->regs[0x05] = 0x05;
    dev->regs[0x1b] = 0x60;

    cs4031_block_init(dev);

    io_sethandler(0x0022, 0x0002, cs4031_read, NULL, NULL, cs4031_write, NULL, NULL, dev);

    return dev;
}

const device_t cs4031_device = {
    .name          = "Chips & Technogies CS4031",
    .internal_name = "cs4031",
    .flags         = 0,
    .local         = 0,
    .init          = cs4031_init,
    .close         = cs4031_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
