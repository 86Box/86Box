/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the VLSI VL82c480 chipset.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2020 Miran Grca.
 */

#ifdef ENABLE_VL82C48X_LOG
#include <stdarg.h>
#endif

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/nmi.h>
#include <86box/pic.h>
#include <86box/port_92.h>
#include <86box/chipset.h>
#include <86box/log.h>
#include <86box/plat_unused.h>

#ifdef ENABLE_VL82C48X_LOG
int vl82c48x_do_log = ENABLE_VL82C48X_LOG;

static void
vl82c48x_log(void *priv, const char *fmt, ...)
{
    if (vl82c48x_do_log) {
        va_list ap;
        va_start(ap, fmt);
        log_out(priv, fmt, ap);
        va_end(ap);
    }
}
#else
#    define vl82c48x_log(fmt, ...)
#endif

typedef struct vl82c480_t {
    uint8_t  idx;
    uint8_t  regs[256];
    uint32_t banks[4];

    uint32_t      sram_size;
    uint8_t      *sram;
    mem_mapping_t sram_mapping;

    pc_timer_t suspend_timer;

    void *  log; // New logging system
} vl82c480_t;

static int
vl82c480_shflags(uint8_t access)
{
    int ret = MEM_READ_EXTANY | MEM_WRITE_EXTANY;

    switch (access) {
        default:
        case 0x00:
            ret = MEM_READ_EXTANY | MEM_WRITE_EXTANY;
            break;
        case 0x01:
            ret = MEM_READ_EXTANY | MEM_WRITE_INTERNAL;
            break;
        case 0x02:
            ret = MEM_READ_INTERNAL | MEM_WRITE_EXTANY;
            break;
        case 0x03:
            ret = MEM_READ_INTERNAL | MEM_WRITE_INTERNAL;
            break;
    }

    return ret;
}

static void
vl82c480_recalc_shadow(vl82c480_t *dev)
{
    uint32_t base;
    uint8_t  access;

    shadowbios       = 0;
    shadowbios_write = 0;

    for (uint8_t i = 0; i < 6; i++) {
        for (uint8_t j = 0; j < 8; j += 2) {
            base    = 0x000a0000 + (i << 16) + (j << 13);
            access  = (dev->regs[0x0d + i] >> j) & 3;
            mem_set_mem_state(base, 0x4000, vl82c480_shflags(access));
            shadowbios |= ((base >= 0xe0000) && (access & 0x02));
            shadowbios_write |= ((base >= 0xe0000) && (access & 0x01));
        }
    }

    /* Implement ROMCS# disable portion of ROMMOV behavior */
    if ((dev->regs[0x11] == 0x00) && ((dev->regs[0x0c] & 0x20) || (dev->regs[0x0c] & 0x10)))
        mem_set_mem_state(0xe0000, 0x10000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
    if (!(dev->regs[0x0f] & 0x0f) && !(dev->regs[0x0c] & 0x20))
        mem_set_mem_state(0xc0000, 0x8000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
    if (!(dev->regs[0x0f] & 0xf0) && !((dev->regs[0x0c] & 0x30) == 0x30))
        mem_set_mem_state(0xc8000, 0x8000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);

    flushmmucache();
}

static void
vl82c480_recalc_banks(vl82c480_t *dev)
{
    uint32_t sizes[8]  = { 0, 0, 1024, 2048, 4096, 8192, 16384, 32768 };
    uint8_t  shifts[4] = { 0, 4, 0, 4 };
    uint8_t  regs[4]   = { 0x02, 0x02, 0x03, 0x03 };
    uint32_t total     = 0;

    for (uint8_t i = 0; i < 4; i++) {
        uint8_t  shift = shifts[i];
        uint8_t  reg   = regs[i];
        uint8_t  cfg   = (dev->regs[reg] >> shift) & 0x7;
        uint32_t size  = sizes[cfg];

        total += MIN(dev->banks[i], size);
    }

    if (total > 1024) {
        mem_mapping_set_addr(&ram_low_mapping, 0x00000000, 0x000a0000);
        mem_mapping_set_addr(&ram_high_mapping, 0x00100000, (total - 1024) << 10);
    } else {
        if (total >= 1024)
            mem_mapping_set_addr(&ram_low_mapping, 0x00000000, 0x000a0000);
        else
            mem_mapping_disable(&ram_low_mapping);
        mem_mapping_disable(&ram_high_mapping);
    }

    flushmmucache();
}

/*
   CACHCTL size 111 = Direct Access: the cache data SRAM replaces the DRAM at
   the bottom of memory, so that the BIOS can size and test it. With two banks
   installed but CACHCTL still in single bank mode, A3 does not select between
   the banks, so the BIOS sees a doubleword at 8 alias the one at 0.
 */
static uint32_t
vl82c480_sram_addr(const vl82c480_t *dev, uint32_t addr)
{
    addr &= (dev->sram_size - 1);

    if ((dev->sram_size > (128 << 10)) && !(dev->regs[0x19] & 0x80))
        addr &= ~0x00000008;

    return addr;
}

static uint8_t
vl82c480_sram_readb(uint32_t addr, void *priv)
{
    const vl82c480_t *dev = (vl82c480_t *) priv;

    return dev->sram[vl82c480_sram_addr(dev, addr)];
}

static uint16_t
vl82c480_sram_readw(uint32_t addr, void *priv)
{
    return vl82c480_sram_readb(addr, priv) | (vl82c480_sram_readb(addr + 1, priv) << 8);
}

static uint32_t
vl82c480_sram_readl(uint32_t addr, void *priv)
{
    return vl82c480_sram_readw(addr, priv) | (vl82c480_sram_readw(addr + 2, priv) << 16);
}

static void
vl82c480_sram_writeb(uint32_t addr, uint8_t val, void *priv)
{
    vl82c480_t *dev = (vl82c480_t *) priv;

    dev->sram[vl82c480_sram_addr(dev, addr)] = val;
}

static void
vl82c480_sram_writew(uint32_t addr, uint16_t val, void *priv)
{
    vl82c480_sram_writeb(addr, val & 0xff, priv);
    vl82c480_sram_writeb(addr + 1, val >> 8, priv);
}

static void
vl82c480_sram_writel(uint32_t addr, uint32_t val, void *priv)
{
    vl82c480_sram_writew(addr, val & 0xffff, priv);
    vl82c480_sram_writew(addr + 2, val >> 16, priv);
}

static void
vl82c480_recalc_cache(vl82c480_t *dev)
{
    if (dev->sram_size == 0)
        return;

    if ((dev->regs[0x19] & 0x07) == 0x07)
        mem_mapping_enable(&dev->sram_mapping);
    else
        mem_mapping_disable(&dev->sram_mapping);

    flushmmucache();
}

/* Writing F4h/F5h puts the chipset in suspend/standby; the BIOS then halts
   with interrupts disabled and a resume vector set, and a wake-up event
   restarts the CPU. */
static void
vl82c480_suspend_poll(void *priv)
{
    vl82c480_t *dev = (vl82c480_t *) priv;

    /* Only a CPU halted with interrupts disabled is suspended; BIOSes also
       write these ports without suspending, which must not reset. */
    if (cpu_halted && !(cpu_state.flags & I_FLAG) && pic_any_pending()) {
        softresetx86();
        cpu_set_edx();
    } else
        timer_on_auto(&dev->suspend_timer, 1000.0);
}

static void
vl82c480_suspend_write(UNUSED(uint16_t addr), UNUSED(uint8_t val), void *priv)
{
    vl82c480_t *dev = (vl82c480_t *) priv;

    timer_on_auto(&dev->suspend_timer, 1000.0);
}

static void
vl82c480_write(uint16_t addr, uint8_t val, void *priv)
{
    vl82c480_t *dev = (vl82c480_t *) priv;

    vl82c48x_log(dev->log, "[%04X:%08X] VL82c48x: [W] %04X = %02X\n", CS, cpu_state.pc, addr, val);

    switch (addr) {
        case 0xec:
            dev->idx = val;
            break;

        case 0xed:
            if (((dev->idx >= 0x01) && (dev->idx <= 0x19)) ||
                ((dev->idx >= 0x20) && (dev->idx <= 0x24))) {
                switch (dev->idx) {
                    default:
                        dev->regs[dev->idx] = val;
                        break;
                    case 0x02: case 0x03:
                        dev->regs[dev->idx] = val;
                        if ((machines[machine].init == machine_at_martin_init) ||
                            (machines[machine].init == machine_at_martin_scsi_init) ||
                            (machines[machine].init == machine_at_monsoon_init))
                            vl82c480_recalc_banks(dev);
                        break;
                    case 0x04:
                        if (dev->regs[0x00] == 0x98)
                            dev->regs[dev->idx] = (dev->regs[dev->idx] & 0x08) | (val & 0xf7);
                        else
                            dev->regs[dev->idx] = val;
                        break;
                    case 0x05:
                        dev->regs[dev->idx] = (dev->regs[dev->idx] & 0x10) | (val & 0xef);
                        break;
                    case 0x07:
                        dev->regs[dev->idx] = (dev->regs[dev->idx] & 0x40) | (val & 0xbf);
                        break;
                    case 0x0c:
                        dev->regs[dev->idx] = val;
                        vl82c480_recalc_shadow(dev);
                        break;
                    case 0x0d ... 0x12:
                        dev->regs[dev->idx] = val;
                        vl82c480_recalc_shadow(dev);
                        break;
                    case 0x19:
                        dev->regs[dev->idx] = val;
                        vl82c480_recalc_cache(dev);
                        break;
                }
            }
            break;

        case 0xee:
            mem_a20_alt = 0x00;
            mem_a20_recalc();
            break;

        default:
            break;
    }
}

static uint8_t
vl82c480_read(uint16_t addr, void *priv)
{
    const vl82c480_t *dev = (vl82c480_t *) priv;
    uint8_t           ret = 0xff;

    switch (addr) {
        case 0xec:
            ret = dev->idx;
            break;

        case 0xed:
            if (((dev->idx >= 0x01) && (dev->idx <= 0x19)) ||
                ((dev->idx >= 0x20) && (dev->idx <= 0x24)))
                ret = dev->regs[dev->idx];
            break;

        case 0xee:
            mem_a20_alt = 0x02;
            mem_a20_recalc();
            break;

        case 0xef:
            softresetx86();
            cpu_set_edx();
            break;

        default:
            break;
    }

    vl82c48x_log(dev->log, "[%04X:%08X] VL82c48x: [R] %04X = %02X\n", CS, cpu_state.pc, addr, ret);

    return ret;
}

static void
vl82c480_close(void *priv)
{
    vl82c480_t *dev = (vl82c480_t *) priv;

    timer_stop(&dev->suspend_timer);

    if (dev->sram != NULL)
        free(dev->sram);

    if (dev->log != NULL) {
        log_close(dev->log);
        dev->log = NULL;
    }

    free(dev);
}

static void *
vl82c480_init(const device_t *info)
{
    vl82c480_t *dev      = (vl82c480_t *) calloc(1, sizeof(vl82c480_t));
    uint32_t    sizes[8] = { 0, 0, 1024, 2048, 4096, 8192, 16384, 32768 };
    uint32_t    ms       = mem_size;
    uint8_t     min_i    = (machines[machine].init == machine_at_monsoon_init) ? 1 : 0;
    uint8_t     max_i    = (machines[machine].init == machine_at_monsoon_init) ? 2 : 4;
    uint8_t     min_j    = (machines[machine].init == machine_at_monsoon_init) ? 2 : 2;
    uint8_t     max_j    = (machines[machine].init == machine_at_monsoon_init) ? 7 : 7;

    dev->log = log_open("VL82c48x");

    dev->regs[0x00] = info->local & 0xff;
    dev->regs[0x01] = 0xff;
    dev->regs[0x02] = 0x8a;
    dev->regs[0x03] = 0x88;
    dev->regs[0x06] = 0x1b;
    if (info->local == 0x98)
        dev->regs[0x07] = 0x21;
    dev->regs[0x08] = 0x38;

    if (machines[machine].init == machine_at_monsoon_init) {
        if (ms >= 16384) {
            dev->banks[0] = 0;
            min_i = 0;
        } else
            dev->banks[0] = 4096;
    }

    if (ms > 0)  for (uint8_t i = min_i; i < max_i; i++) {
        for (uint8_t j = min_j; j < max_j; j++) {
            if (ms >= sizes[j])
                dev->banks[i] = sizes[j];
            else
                break;
        }

        ms -= dev->banks[i];

        if ((ms == 0) || (dev->banks[i] == 0))
            break;
    }

    dev->sram_size = ((info->local >> VL82C480_CACHE_SHIFT) & 0xff) << 15;
    if (dev->sram_size != 0) {
        dev->sram = (uint8_t *) calloc(1, dev->sram_size);
        mem_mapping_add(&dev->sram_mapping, 0x00000000, dev->sram_size,
                        vl82c480_sram_readb, vl82c480_sram_readw, vl82c480_sram_readl,
                        vl82c480_sram_writeb, vl82c480_sram_writew, vl82c480_sram_writel,
                        dev->sram, MEM_MAPPING_INTERNAL, dev);
        mem_mapping_disable(&dev->sram_mapping);
    }

    io_sethandler(0x00ec, 0x0004, vl82c480_read, NULL, NULL, vl82c480_write, NULL, NULL, dev);

    timer_add(&dev->suspend_timer, vl82c480_suspend_poll, dev, 0);
    io_sethandler(0x00f4, 0x0002, NULL, NULL, NULL, vl82c480_suspend_write, NULL, NULL, dev);

    device_add(&port_92_pci_device);

    return dev;
}

const device_t vl82c480_device = {
    .name          = "VLSI VL82c480",
    .internal_name = "vl82c480",
    .flags         = 0,
    .local         = 0x90,
    .init          = vl82c480_init,
    .close         = vl82c480_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t vl82c486_device = {
    .name          = "VLSI VL82c486",
    .internal_name = "vl82c486",
    .flags         = 0,
    .local         = 0x98,
    .init          = vl82c480_init,
    .close         = vl82c480_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
