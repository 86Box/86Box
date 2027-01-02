/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the IBM LAN Adapter/A for Ethernet
 *          (MCA, POS ID 0xFFE0, FRU 48G7172, DP83934 SONIC-T).
 *
 * Authors: 86Box contributors
 *
 *          Copyright 2026 86Box contributors.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/mca.h>
#include <86box/pic.h>
#include <86box/random.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/network.h>
#include <86box/net_dp8393x.h>
#include <86box/plat_unused.h>

#define IBMLANA_IO_RANGE 0x00a0
#define IBMLANA_RAM_MAX  0x8000
#define IBMLANA_ROM_SIZE 0x4000

#define ROM_PATH_IBMLANA_V110 "roms/network/ibm_lana/60G3315.BIN"
#define ROM_PATH_IBMLANA_V22  "roms/network/ibm_lana/25H3518.BIN"

/* Board Control Register (base + 0x80) */
#define BCMREG_RAMEN     0x80
#define BCMREG_IPEND     0x40
#define BCMREG_ONES      0x30 /* reserved, always read as 1 */
#define BCMREG_RESET     0x08
#define BCMREG_16BIT     0x04
#define BCMREG_RAMWIN    0x02
#define BCMREG_IEN       0x01

typedef struct ibmlana_t {
    dp8393x_t     sonic;
    mem_mapping_t ram_mapping;
    mem_mapping_t rom_mapping;
    uint8_t       ram[IBMLANA_RAM_MAX];
    uint8_t       rom[IBMLANA_ROM_SIZE];
    bool          has_rom;
    uint8_t       prom[16];
    uint8_t       pos_regs[8];
    uint8_t       bcmreg;
    uint8_t       maclocal[6];
    uint16_t      base_address;
    uint32_t      ram_addr;
    uint32_t      ram_size;
    int           irq;
    uint8_t       irq_state;
    bool          io_enabled;
    bool          ram_valid;
    bool          link_down;
} ibmlana_t;

#ifdef ENABLE_IBMLANA_LOG
int ibmlana_do_log = ENABLE_IBMLANA_LOG;

static void
ibmlana_log(const char *fmt, ...)
{
    va_list ap;

    if (ibmlana_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define ibmlana_log(fmt, ...)
#endif

static const int ibmlana_irq_table[4] = { 5, 15, 10, 11 };

static void
ibmlana_update_irq(ibmlana_t *dev)
{
    int assert = (dev->pos_regs[2] & 0x01) &&
                 (dev->bcmreg & BCMREG_IEN) &&
                 dev->sonic.irq_level;

    if (assert)
        picintlevel(1 << dev->irq, &dev->irq_state);
    else
        picintclevel(1 << dev->irq, &dev->irq_state);
}

static void
ibmlana_sonic_irq(void *priv, UNUSED(int level))
{
    ibmlana_t *dev = (ibmlana_t *) priv;
    ibmlana_update_irq(dev);
}

static int
ibmlana_rx(void *priv, uint8_t *buf, int pkt_size)
{
    ibmlana_t *dev = (ibmlana_t *) priv;

    if (dev->link_down)
        return 1;

    return dp8393x_rx(&dev->sonic, buf, pkt_size);
}

static int
ibmlana_set_link_state(void *priv, uint32_t link_state)
{
    ibmlana_t *dev = (ibmlana_t *) priv;

    dev->link_down = !!(link_state & NET_LINK_DOWN);
    return 0;
}

static void
ibmlana_sonic_mem_read(void *priv, uint32_t addr, uint8_t *buf, int len)
{
    const ibmlana_t *dev  = (const ibmlana_t *) priv;
    uint32_t         mask = dev->ram_size ? (dev->ram_size - 1) : 0x3fffU;

    for (int i = 0; i < len; i++)
        buf[i] = dev->ram[(addr + (uint32_t) i) & mask];
}

static void
ibmlana_sonic_mem_write(void *priv, uint32_t addr, const uint8_t *buf, int len)
{
    ibmlana_t *dev  = (ibmlana_t *) priv;
    uint32_t   mask = dev->ram_size ? (dev->ram_size - 1) : 0x3fffU;

    for (int i = 0; i < len; i++)
        dev->ram[(addr + (uint32_t) i) & mask] = buf[i];
}

static uint8_t
ibmlana_ram_readb(uint32_t addr, void *priv)
{
    const ibmlana_t *dev = (const ibmlana_t *) priv;
    return dev->ram[addr & (dev->ram_size - 1)];
}

static uint16_t
ibmlana_ram_readw(uint32_t addr, void *priv)
{
    const ibmlana_t *dev  = (const ibmlana_t *) priv;
    uint32_t         mask = dev->ram_size - 1;

    return (uint16_t) dev->ram[addr & mask] |
           ((uint16_t) dev->ram[(addr + 1) & mask] << 8);
}

static uint32_t
ibmlana_ram_readl(uint32_t addr, void *priv)
{
    const ibmlana_t *dev  = (const ibmlana_t *) priv;
    uint32_t         mask = dev->ram_size - 1;

    return (uint32_t) dev->ram[addr & mask] |
           ((uint32_t) dev->ram[(addr + 1) & mask] << 8) |
           ((uint32_t) dev->ram[(addr + 2) & mask] << 16) |
           ((uint32_t) dev->ram[(addr + 3) & mask] << 24);
}

static void
ibmlana_ram_writeb(uint32_t addr, uint8_t val, void *priv)
{
    ibmlana_t *dev = (ibmlana_t *) priv;
    dev->ram[addr & (dev->ram_size - 1)] = val;
}

static void
ibmlana_ram_writew(uint32_t addr, uint16_t val, void *priv)
{
    ibmlana_t *dev  = (ibmlana_t *) priv;
    uint32_t   mask = dev->ram_size - 1;

    dev->ram[addr & mask]       = val & 0xff;
    dev->ram[(addr + 1) & mask] = (val >> 8) & 0xff;
}

static void
ibmlana_ram_writel(uint32_t addr, uint32_t val, void *priv)
{
    ibmlana_t *dev  = (ibmlana_t *) priv;
    uint32_t   mask = dev->ram_size - 1;

    dev->ram[addr & mask]       = val & 0xff;
    dev->ram[(addr + 1) & mask] = (val >> 8) & 0xff;
    dev->ram[(addr + 2) & mask] = (val >> 16) & 0xff;
    dev->ram[(addr + 3) & mask] = (val >> 24) & 0xff;
}

static uint8_t
ibmlana_rom_readb(uint32_t addr, void *priv)
{
    const ibmlana_t *dev = (const ibmlana_t *) priv;
    return dev->rom[addr & (IBMLANA_ROM_SIZE - 1)];
}

static uint16_t
ibmlana_rom_readw(uint32_t addr, void *priv)
{
    return (uint16_t) ibmlana_rom_readb(addr, priv) |
           ((uint16_t) ibmlana_rom_readb(addr + 1, priv) << 8);
}

static uint32_t
ibmlana_rom_readl(uint32_t addr, void *priv)
{
    return (uint32_t) ibmlana_rom_readw(addr, priv) |
           ((uint32_t) ibmlana_rom_readw(addr + 2, priv) << 16);
}

/*
 * The boot ROM and the shared RAM share one memory window (POS 3).  The ROM
 * is visible there while BCMREG_RAMEN (boot ROM / shared RAM select) is
 * clear, whatever BCMREG_RAMWIN (memory window enable) says: both are 0
 * after reset, when the system BIOS has to find the ROM.  POST/RPL v1.10
 * sets only BCMREG_RAMWIN and then calls back into the ROM window, while
 * v2.2 sets RAMEN | RAMWIN to reach the shared RAM after copying itself to
 * the top of conventional memory.  In a 32K window the ROM fills only the
 * first 16K; a mirror there would make the system BIOS run the ROM twice.
 */
static void
ibmlana_update_mem(ibmlana_t *dev)
{
    bool win_on = (dev->pos_regs[2] & 0x01) && dev->ram_valid;

    mem_mapping_set_addr(&dev->ram_mapping, dev->ram_addr, dev->ram_size);

    if (win_on && (dev->bcmreg & BCMREG_RAMEN) && (dev->bcmreg & BCMREG_RAMWIN)) {
        mem_mapping_enable(&dev->ram_mapping);
    } else {
        mem_mapping_disable(&dev->ram_mapping);
    }

    if (dev->has_rom) {
        mem_mapping_set_addr(&dev->rom_mapping, dev->ram_addr, IBMLANA_ROM_SIZE);

        if (win_on && !(dev->bcmreg & BCMREG_RAMEN))
            mem_mapping_enable(&dev->rom_mapping);
        else
            mem_mapping_disable(&dev->rom_mapping);
    }
}

static void ibmlana_io_set(ibmlana_t *dev, uint16_t base);
static void ibmlana_io_remove(ibmlana_t *dev, uint16_t base);

static void
ibmlana_apply_config(ibmlana_t *dev)
{
    uint8_t size_bits = dev->pos_regs[3] & 0x03;

    picintclevel(1 << dev->irq, &dev->irq_state);

    if (dev->io_enabled) {
        ibmlana_io_remove(dev, dev->base_address);
        dev->io_enabled = false;
    }

    dev->base_address = (uint16_t) ((dev->pos_regs[2] & 0xe0) << 7);
    dev->irq          = ibmlana_irq_table[(dev->pos_regs[2] >> 1) & 0x03];

    if ((dev->pos_regs[2] & 0x01) && (dev->base_address != 0)) {
        ibmlana_io_set(dev, dev->base_address);
        dev->io_enabled = true;
    }

    dev->ram_valid = false;
    if (size_bits == 0x02) {
        uint8_t sel = (dev->pos_regs[3] >> 5) & 0x07;
        dev->ram_size = 0x4000U;
        if ((sel == 1) || (sel == 2) || (sel == 4) || (sel == 5) || (sel == 6)) {
            dev->ram_addr  = 0xc0000U + ((uint32_t) sel << 14);
            dev->ram_valid = true;
        }
    } else if (size_bits == 0x03) {
        uint8_t sel = (dev->pos_regs[3] >> 6) & 0x03;
        dev->ram_size = 0x8000U;
        if (sel != 0) {
            dev->ram_addr  = 0xc0000U + ((uint32_t) sel << 15);
            dev->ram_valid = true;
        }
    } else {
        dev->ram_size = 0x4000U;
    }

    ibmlana_update_mem(dev);
    ibmlana_update_irq(dev);
}

static uint8_t
ibmlana_io_readb(uint16_t port, void *priv)
{
    ibmlana_t *dev = (ibmlana_t *) priv;
    uint16_t   off = port - dev->base_address;

    if (off < 0x80) {
        uint16_t val = dp8393x_reg_read(&dev->sonic, off >> 1);
        return (off & 1) ? (val >> 8) : (val & 0xff);
    }

    if (off == 0x80) {
        return (dev->bcmreg & (BCMREG_RAMEN | BCMREG_RESET | BCMREG_RAMWIN | BCMREG_IEN)) | BCMREG_ONES |
               (dev->sonic.irq_level ? BCMREG_IPEND : 0x00);
    }

    if (off == 0x82)
        return dev->pos_regs[2];

    if (off == 0x83)
        return (dev->pos_regs[3] & 0xe3) | (dev->link_down ? 0x08 : 0x00) | 0x04;

    if (off < 0x90)
        return 0x00;

    if (off < 0xa0)
        return dev->prom[off - 0x90];

    return 0xff;
}

static uint16_t
ibmlana_io_readw(uint16_t port, void *priv)
{
    ibmlana_t *dev = (ibmlana_t *) priv;
    uint16_t   off = port - dev->base_address;

    if (off < 0x80)
        return dp8393x_reg_read(&dev->sonic, off >> 1);

    return (uint16_t) ibmlana_io_readb(port, priv) |
           ((uint16_t) ibmlana_io_readb(port + 1, priv) << 8);
}

static void
ibmlana_reg_writeb(ibmlana_t *dev, uint16_t off, uint8_t val)
{
    if (off < 0x80) {
        if (off & 1) {
            uint16_t cur = dp8393x_reg_read(&dev->sonic, off >> 1);
            dp8393x_reg_write(&dev->sonic, off >> 1, (cur & 0x00ff) | ((uint16_t) val << 8));
        } else {
            dp8393x_reg_write(&dev->sonic, off >> 1, val);
        }
        return;
    }

    if (off == 0x80) {
        uint8_t old = dev->bcmreg;
        dev->bcmreg = val & (BCMREG_RAMEN | BCMREG_RESET | BCMREG_RAMWIN | BCMREG_IEN);
        if (!(old & BCMREG_RESET) && (dev->bcmreg & BCMREG_RESET))
            dp8393x_reset(&dev->sonic);
        ibmlana_update_mem(dev);
        ibmlana_update_irq(dev);
    } else if (off == 0x82) {
        dev->pos_regs[2] = val;
        ibmlana_apply_config(dev);
    } else if (off == 0x83) {
        dev->pos_regs[3] = (dev->pos_regs[3] & ~0xe3) | (val & 0xe3);
        ibmlana_apply_config(dev);
    }
}

static void
ibmlana_io_writeb(uint16_t port, uint8_t val, void *priv)
{
    ibmlana_t *dev = (ibmlana_t *) priv;
    uint16_t   off = port - dev->base_address;

    ibmlana_reg_writeb(dev, off, val);
}

static void
ibmlana_io_writew(uint16_t port, uint16_t val, void *priv)
{
    ibmlana_t *dev = (ibmlana_t *) priv;
    uint16_t   off = port - dev->base_address;

    if (off < 0x80) {
        dp8393x_reg_write(&dev->sonic, off >> 1, val);
        return;
    }

    ibmlana_reg_writeb(dev, off, val & 0xff);
    ibmlana_reg_writeb(dev, off + 1, (val >> 8) & 0xff);
}

static void
ibmlana_io_set(ibmlana_t *dev, uint16_t base)
{
    io_sethandler(base, IBMLANA_IO_RANGE,
                  ibmlana_io_readb, ibmlana_io_readw, NULL,
                  ibmlana_io_writeb, ibmlana_io_writew, NULL,
                  dev);
}

static void
ibmlana_io_remove(ibmlana_t *dev, uint16_t base)
{
    io_removehandler(base, IBMLANA_IO_RANGE,
                     ibmlana_io_readb, ibmlana_io_readw, NULL,
                     ibmlana_io_writeb, ibmlana_io_writew, NULL,
                     dev);
}

static uint8_t
ibmlana_mca_read(const uint16_t port, void *priv)
{
    const ibmlana_t *dev = (const ibmlana_t *) priv;
    return dev->pos_regs[port & 7];
}

static void
ibmlana_mca_write(const uint16_t port, uint8_t val, void *priv)
{
    ibmlana_t *dev = (ibmlana_t *) priv;

    if (port < 0x0102)
        return;

    dev->pos_regs[port & 7] = val;
    ibmlana_apply_config(dev);

    ibmlana_log("IBMLANA: POS write port=%04X val=%02X -> IO=%04X IRQ=%d RAM=%05X (%u KB) valid=%d en=%d\n",
                port, val, dev->base_address, dev->irq, dev->ram_addr,
                dev->ram_size >> 10, dev->ram_valid, !!(dev->pos_regs[2] & 0x01));
}

static uint8_t
ibmlana_mca_feedb(void *priv)
{
    const ibmlana_t *dev = (const ibmlana_t *) priv;
    return !!(dev->pos_regs[2] & 0x01);
}

static void
ibmlana_mca_reset(void *priv)
{
    ibmlana_t *dev = (ibmlana_t *) priv;

    dev->bcmreg = 0;
    dp8393x_reset(&dev->sonic);
    ibmlana_update_mem(dev);
    ibmlana_update_irq(dev);
}

static void
ibmlana_build_prom(ibmlana_t *dev)
{
    uint8_t sum = 0;

    memset(dev->prom, 0, sizeof(dev->prom));
    for (int i = 0; i < 6; i++)
        dev->prom[2 + i] = dev->maclocal[i];

    dev->prom[14] = 0x5a;
    for (int i = 0; i < 15; i++)
        sum = (uint8_t) (sum + dev->prom[i]);
    dev->prom[15] = (uint8_t) (0 - sum);
}

static void *
ibmlana_init(const device_t *info)
{
    ibmlana_t  *dev = calloc(1, sizeof(ibmlana_t));
    const char *rom_fn;
    uint32_t    mac;

    rom_fn = device_get_bios_file(info, device_get_config_bios("bios"), 0);
    if ((rom_fn != NULL) && (rom_fn[0] != 0)) {
        memset(dev->rom, 0xff, sizeof(dev->rom));
        dev->has_rom = rom_load_linear(rom_fn, 0x000000, IBMLANA_ROM_SIZE, 0, dev->rom);
        if (!dev->has_rom)
            ibmlana_log("IBMLANA: unable to load boot ROM %s\n", rom_fn);
    }

    dev->maclocal[0] = 0x08;
    dev->maclocal[1] = 0x00;
    dev->maclocal[2] = 0x5a;

    mac = device_get_config_mac("mac", -1);
    if (mac & 0xff000000U) {
        dev->maclocal[3] = random_generate();
        dev->maclocal[4] = random_generate();
        dev->maclocal[5] = random_generate();
        mac              = ((uint32_t) dev->maclocal[3] << 16) |
                           ((uint32_t) dev->maclocal[4] << 8) |
                           ((uint32_t) dev->maclocal[5]);
        device_set_config_mac("mac", (int) mac);
    } else {
        dev->maclocal[3] = (mac >> 16) & 0xff;
        dev->maclocal[4] = (mac >> 8) & 0xff;
        dev->maclocal[5] = mac & 0xff;
    }

    ibmlana_build_prom(dev);

    dev->pos_regs[0] = 0xe0;
    dev->pos_regs[1] = 0xff;
    dev->ram_addr    = 0xc8000U;
    dev->ram_size    = 0x8000U;
    dev->irq         = 5;

    dp8393x_init(&dev->sonic, SONIC_SR_DP83934, SONIC_DCR2_MASK_DP83934,
                 0x0000, false,
                 ibmlana_sonic_mem_read, ibmlana_sonic_mem_write,
                 ibmlana_sonic_irq, dev);

    mem_mapping_add(&dev->ram_mapping, dev->ram_addr, dev->ram_size,
                    ibmlana_ram_readb, ibmlana_ram_readw, ibmlana_ram_readl,
                    ibmlana_ram_writeb, ibmlana_ram_writew, ibmlana_ram_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->ram_mapping);

    if (dev->has_rom) {
        mem_mapping_add(&dev->rom_mapping, dev->ram_addr, IBMLANA_ROM_SIZE,
                        ibmlana_rom_readb, ibmlana_rom_readw, ibmlana_rom_readl,
                        NULL, NULL, NULL,
                        NULL, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, dev);
        mem_mapping_disable(&dev->rom_mapping);
    }

    dev->sonic.nic = network_attach(dev, dev->maclocal, ibmlana_rx, ibmlana_set_link_state);

    mca_add(ibmlana_mca_read, ibmlana_mca_write, ibmlana_mca_feedb, ibmlana_mca_reset, dev);

    ibmlana_log("IBMLANA: initialized MAC=%02X:%02X:%02X:%02X:%02X:%02X\n",
                dev->maclocal[0], dev->maclocal[1], dev->maclocal[2],
                dev->maclocal[3], dev->maclocal[4], dev->maclocal[5]);

    return dev;
}

static void
ibmlana_close(void *priv)
{
    ibmlana_t *dev = (ibmlana_t *) priv;

    if (dev->io_enabled)
        ibmlana_io_remove(dev, dev->base_address);

    picintclevel(1 << dev->irq, &dev->irq_state);
    dp8393x_close(&dev->sonic);
    netcard_close(dev->sonic.nic);
    free(dev);
}

/*
 * Note: with a boot ROM enabled, leave the network cable connected.  The
 * POST/RPL code expects a good link, so a disconnected cable will make the
 * ROM fail or stall during boot.
 */
static const device_config_t ibmlana_config[] = {
    {
        .name           = "bios",
        .description    = "Boot ROM",
        .type           = CONFIG_BIOS,
        .default_string = "none",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "Disabled",
                .internal_name = "none",
                .bios_type     = BIOS_NORMAL,
                .files_no      = -1,
                .local         = 0,
                .size          = 0,
                .files         = { "" }
            },
            {
                .name          = "POST/RPL v1.10 (60G3315)",
                .internal_name = "v110",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = IBMLANA_ROM_SIZE,
                .files         = { ROM_PATH_IBMLANA_V110, "" }
            },
            {
                .name          = "POST/RPL v2.2 (25H3518)",
                .internal_name = "v22",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = IBMLANA_ROM_SIZE,
                .files         = { ROM_PATH_IBMLANA_V22, "" }
            },
            { .files_no = 0 }
        }
    },
    {
        .name           = "mac",
        .description    = "MAC Address",
        .type           = CONFIG_MAC,
        .default_string = NULL,
        .default_int    = -1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

const device_t ibm_lana_device = {
    .name          = "IBM LAN Adapter/A for Ethernet",
    .internal_name = "ibm_lana",
    .flags         = DEVICE_MCA,
    .local         = 0,
    .init          = ibmlana_init,
    .close         = ibmlana_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = ibmlana_config
};
