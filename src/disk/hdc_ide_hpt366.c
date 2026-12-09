/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the HighPoint HPT366 and HPT370 IDE controllers.
 *
 * Authors: James Weidner, <jamesr@theweidners.us>
 *
 *          Copyright 2026 James Weidner.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/hdc.h>
#include <86box/hdc_ide.h>
#include <86box/hdc_ide_sff8038i.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/plat_unused.h>
#include <86box/rom.h>

#define HPT366_BIOS_FILE "roms/machines/be6ii/rom_hpt_125.bin"
#define HPT366_BIOS_SIZE 0x00008000

typedef struct hpt366_t hpt366_t;

typedef struct hpt366_func_t {
    hpt366_t *dev;
    int       id;
} hpt366_func_t;

struct hpt366_t {
    uint8_t     pci_slot;
    uint8_t     regs[2][256];
    sff8038i_t *bm[2];
    uint16_t    bm_base[2];
    hpt366_func_t func[2];
    rom_t       bios_rom;
    uint32_t    rom_addr;
};

static void    hpt366_pci_write(int func, int addr, int len, uint8_t val, void *priv);
static uint8_t hpt366_pci_read(int func, int addr, int len, void *priv);
static uint8_t hpt366_io_read(uint16_t port, void *priv);
static void    hpt366_io_write(uint16_t port, uint8_t val, void *priv);
static uint8_t hpt366_bm_read(uint16_t port, uint8_t val, void *priv);

#ifdef ENABLE_HPT366_LOG
int hpt366_do_log = ENABLE_HPT366_LOG;

static void
hpt366_log(const char *fmt, ...)
{
    va_list ap;

    if (hpt366_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define hpt366_log(fmt, ...)
#endif

static void
hpt366_ide_handler(hpt366_t *dev, int func)
{
    const int channel = func + 2;
    const int channel_enabled = dev->regs[0][0x50] & (0x10 << func);
    uint16_t  main;
    uint16_t  side;

    ide_handlers(channel, 0);

    main = (dev->regs[func][0x11] << 8) | (dev->regs[func][0x10] & 0xf8);
    side = ((dev->regs[func][0x15] << 8) | (dev->regs[func][0x14] & 0xfc)) + 2;

    ide_set_base(channel, main);
    ide_set_side(channel, side);

    if (hdc_onboard_enabled && channel_enabled && (dev->regs[func][0x04] & 0x01) && main && side)
        ide_handlers(channel, 1);

    hpt366_log("HPT366 function %i: IDE %i at %04X/%04X\n", func, channel, main, side);
}

static void
hpt366_bm_handler(hpt366_t *dev, int func)
{
    const uint16_t base = dev->regs[func][0x21] << 8;
    const int      enabled = hdc_onboard_enabled && ((dev->regs[func][0x04] & 0x05) == 0x05);

    if (dev->bm_base[func])
        io_removehandler(dev->bm_base[func] + 0x20, 0x5c,
                         hpt366_io_read, NULL, NULL,
                         hpt366_io_write, NULL, NULL, &dev->func[func]);

    sff_bus_master_handler(dev->bm[func], enabled, base);

    dev->bm_base[func] = base;
    if (hdc_onboard_enabled && (dev->regs[func][0x04] & 0x01) && base)
        io_sethandler(base + 0x20, 0x5c,
                      hpt366_io_read, NULL, NULL,
                      hpt366_io_write, NULL, NULL, &dev->func[func]);
}

static uint8_t
hpt366_io_read(uint16_t port, void *priv)
{
    hpt366_func_t *ctx = (hpt366_func_t *) priv;
    uint8_t         ret = hpt366_pci_read(ctx->id, port - ctx->dev->bm_base[ctx->id], 1, ctx->dev);

    hpt366_log("HPT366 F%i I/O read %04X [%02X] = %02X\n",
               ctx->id, port, port - ctx->dev->bm_base[ctx->id], ret);
    return ret;
}

static void
hpt366_io_write(uint16_t port, uint8_t val, void *priv)
{
    hpt366_func_t *ctx = (hpt366_func_t *) priv;

    hpt366_log("HPT366 F%i I/O write %04X [%02X] = %02X\n",
               ctx->id, port, port - ctx->dev->bm_base[ctx->id], val);
    hpt366_pci_write(ctx->id, port - ctx->dev->bm_base[ctx->id], 1, val, ctx->dev);
}

static uint8_t
hpt366_bm_read(uint16_t port, uint8_t val, void *priv)
{
    hpt366_func_t *ctx = (hpt366_func_t *) priv;

    /*
     * The generic SFF device's reset callback signals an inactive IDE IRQ by
     * setting status bit 0.  On the HPT366 that bit is the bus-master active
     * flag, and its option ROM waits for it to clear before every transfer.
     * Keep the status coherent with the command register after reset.
     */
    if (((port & 7) == 2) && !(ctx->dev->bm[ctx->id]->command & 1))
        val &= ~1;

    return val;
}

static void
hpt366_bios_handler(hpt366_t *dev)
{
#ifdef NOT_ON_BOARD
    uint32_t addr = (dev->regs[0][0x30] | (dev->regs[0][0x31] << 8) |
                     (dev->regs[0][0x32] << 16) | (dev->regs[0][0x33] << 24));

    dev->rom_addr       = addr & 0xffff8000;

    if (hdc_onboard_enabled && (dev->regs[0][0x04] & 0x02) && (addr & 0x01))
        mem_mapping_set_addr(&dev->bios_rom.mapping, dev->rom_addr, HPT366_BIOS_SIZE);
    else
        mem_mapping_disable(&dev->bios_rom.mapping);
#endif
}

static void
hpt366_set_irq_0(uint8_t status, void *priv)
{
    hpt366_t *dev = (hpt366_t *) priv;

    sff_bus_master_set_irq(status, dev->bm[0]);
}

static void
hpt366_set_irq_1(uint8_t status, void *priv)
{
    hpt366_t *dev = (hpt366_t *) priv;

    sff_bus_master_set_irq(status, dev->bm[1]);
}

static int
hpt366_bus_master_dma_0(uint8_t *data, int transfer_length, int total_length, int out, void *priv)
{
    hpt366_t *dev = (hpt366_t *) priv;

    return sff_bus_master_dma(data, transfer_length, total_length, out, dev->bm[0]);
}

static int
hpt366_bus_master_dma_1(uint8_t *data, int transfer_length, int total_length, int out, void *priv)
{
    hpt366_t *dev = (hpt366_t *) priv;

    return sff_bus_master_dma(data, transfer_length, total_length, out, dev->bm[1]);
}

static void
hpt366_pci_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    hpt366_t *dev = (hpt366_t *) priv;

    if (func > 1)
        return;

    hpt366_log("HPT366 F%i PCI write %02X = %02X\n", func, addr, val);

    switch (addr) {
        case 0x04:
            dev->regs[func][addr] = val & 0x07;
            hpt366_ide_handler(dev, func);
            hpt366_bm_handler(dev, func);
            if (!func)
                hpt366_bios_handler(dev);
            break;
        case 0x05:
            dev->regs[func][addr] = val & 0x01;
            break;
        case 0x07:
            dev->regs[func][addr] &= ~(val & 0xb8);
            break;
        case 0x0d:
            dev->regs[func][addr] = val;
            break;
        case 0x10:
            dev->regs[func][addr] = (val & 0xf8) | 0x01;
            hpt366_ide_handler(dev, func);
            break;
        case 0x11 ... 0x13:
            dev->regs[func][addr] = val;
            hpt366_ide_handler(dev, func);
            break;
        case 0x14:
            dev->regs[func][addr] = (val & 0xfc) | 0x01;
            hpt366_ide_handler(dev, func);
            break;
        case 0x15 ... 0x17:
            dev->regs[func][addr] = val;
            hpt366_ide_handler(dev, func);
            break;
        case 0x20:
            dev->regs[func][addr] = 0x01;
            hpt366_bm_handler(dev, func);
            break;
        case 0x21 ... 0x23:
            dev->regs[func][addr] = val;
            hpt366_bm_handler(dev, func);
            break;
        case 0x28 ... 0x2b:
        case 0x2c ... 0x2f:
        case 0x3c:
            dev->regs[func][addr] = val;
            break;
        case 0x30:
            if (!func) {
                dev->regs[0][addr] = val & 0x01;
                hpt366_bios_handler(dev);
            }
            break;
        case 0x32:
            if (!func) {
                dev->regs[0][addr] = val & 0xfe;
                hpt366_bios_handler(dev);
            }
            break;
        case 0x33:
            if (!func) {
                dev->regs[0][addr] = val;
                hpt366_bios_handler(dev);
            }
            break;
        case 0x50:
            /* Channel enables are shared and visible through both functions. */
            dev->regs[0][addr] = dev->regs[1][addr] = val & 0xf3;
            hpt366_ide_handler(dev, 0);
            hpt366_ide_handler(dev, 1);
            break;
        case 0x51:
            /* Reset/flush bits are pulses; only persistent control bits read back. */
            dev->regs[0][addr] = dev->regs[1][addr] = val & 0xf0;
            break;
        case 0x52 ... 0x5a:
            dev->regs[0][addr] = dev->regs[1][addr] = val;
            break;
        case 0x40 ... 0x4f:
        case 0x5b ... 0xff:
            dev->regs[func][addr] = val;
            break;
        default:
            break;
    }
}

static uint8_t
hpt366_pci_read(int func, int addr, UNUSED(int len), void *priv)
{
    hpt366_t *dev = (hpt366_t *) priv;

    if (func > 1)
        return 0xff;

    return dev->regs[func][addr];
}

static void
hpt366_reset(void *priv)
{
    hpt366_t *dev = (hpt366_t *) priv;

    for (int func = 0; func < 2; func++) {
        sff_bus_master_reset(dev->bm[func]);
        memset(dev->regs[func], 0x00, sizeof(dev->regs[func]));

        dev->regs[func][0x00] = 0x03; /* HighPoint Technologies */
        dev->regs[func][0x01] = 0x11;
        dev->regs[func][0x02] = 0x04; /* HPT366 */
        dev->regs[func][0x03] = 0x00;
        dev->regs[func][0x07] = 0x02;
        dev->regs[func][0x08] = 0x01;
        dev->regs[func][0x09] = 0x00;
        dev->regs[func][0x0a] = 0x80; /* Other mass-storage controller. */
        dev->regs[func][0x0b] = 0x01;
        dev->regs[func][0x0e] = 0x80;
        dev->regs[func][0x10] = 0x01;
        dev->regs[func][0x14] = 0x01;
        dev->regs[func][0x20] = 0x01;
        dev->regs[func][0x2c] = 0x03;
        dev->regs[func][0x2d] = 0x11;
        dev->regs[func][0x2e] = 0x04;
        dev->regs[func][0x2f] = 0x00;
        dev->regs[func][0x3d] = func ? PCI_INTB : PCI_INTA;

        /* 33 MHz safe PIO defaults for both devices on each channel. */
        dev->regs[func][0x40] = 0xa7;
        dev->regs[func][0x41] = 0xa7;
        dev->regs[func][0x42] = 0x20;
        dev->regs[func][0x43] = 0x01;
        dev->regs[func][0x44] = 0xa7;
        dev->regs[func][0x45] = 0xa7;
        dev->regs[func][0x46] = 0x20;
        dev->regs[func][0x47] = 0x01;

        sff_set_slot(dev->bm[func], dev->pci_slot);
        sff_set_irq_pin(dev->bm[func], func ? PCI_INTB : PCI_INTA);
        sff_set_irq_mode(dev->bm[func], IRQ_MODE_PCI_IRQ_PIN);

        hpt366_ide_handler(dev, func);
        hpt366_bm_handler(dev, func);
    }

    dev->regs[0][0x50] = dev->regs[1][0x50] = 0x30;
    hpt366_ide_handler(dev, 0);
    hpt366_ide_handler(dev, 1);
    hpt366_bios_handler(dev);
}

static void
hpt366_close(void *priv)
{
    hpt366_t *dev = (hpt366_t *) priv;

    for (int func = 0; func < 2; func++)
        if (dev->bm_base[func])
            io_removehandler(dev->bm_base[func] + 0x20, 0x5c,
                             hpt366_io_read, NULL, NULL,
                             hpt366_io_write, NULL, NULL, &dev->func[func]);

    free(dev);
}

static void *
hpt366_init(UNUSED(const device_t *info))
{
    hpt366_t *dev = (hpt366_t *) calloc(1, sizeof(hpt366_t));

    dev->func[0].dev = dev;
    dev->func[0].id  = 0;
    dev->func[1].dev = dev;
    dev->func[1].id  = 1;

    device_add(&ide_pci_ter_qua_2ch_device);
    pci_add_card(PCI_ADD_IDE, hpt366_pci_read, hpt366_pci_write, dev, &dev->pci_slot);

    dev->bm[0] = device_add_inst(&sff8038i_device, 3);
    dev->bm[1] = device_add_inst(&sff8038i_device, 4);

    sff_set_ven_handlers(dev->bm[0], NULL, hpt366_bm_read, &dev->func[0]);
    sff_set_ven_handlers(dev->bm[1], NULL, hpt366_bm_read, &dev->func[1]);

#ifdef NOT_ON_BOARD
    rom_init(&dev->bios_rom, HPT366_BIOS_FILE,
             0x000d0000, HPT366_BIOS_SIZE, HPT366_BIOS_SIZE - 1, 0, MEM_MAPPING_EXTERNAL);
    mem_mapping_disable(&dev->bios_rom.mapping);
#endif

    ide_set_bus_master(2, hpt366_bus_master_dma_0, hpt366_set_irq_0, dev);
    ide_set_bus_master(3, hpt366_bus_master_dma_1, hpt366_set_irq_1, dev);

    hpt366_reset(dev);

    return dev;
}

/* HPT370: single PCI function with two channels sharing one bus-master BAR. */
#define HPT370_MIRROR_BASE 0x20
#define HPT370_MIRROR_SIZE 0x80

static void
hpt370_ide_handler(hpt366_t *dev, int ch)
{
    const int      channel = ch + 2;
    const uint8_t *regs    = dev->regs[0];
    const int      channel_enabled = regs[0x50 + (ch << 2)] & 0x04;
    uint16_t       main;
    uint16_t       side;

    ide_handlers(channel, 0);

    main = (regs[0x11 + (ch << 3)] << 8) | (regs[0x10 + (ch << 3)] & 0xf8);
    side = ((regs[0x15 + (ch << 3)] << 8) | (regs[0x14 + (ch << 3)] & 0xfc)) + 2;

    ide_set_base(channel, main);
    ide_set_side(channel, side);

    if (hdc_onboard_enabled && channel_enabled && (regs[0x04] & 0x01) && main && side)
        ide_handlers(channel, 1);

    hpt366_log("HPT370: IDE %i at %04X/%04X\n", channel, main, side);
}

static uint8_t hpt370_pci_read(int func, int addr, int len, void *priv);
static void    hpt370_pci_write(int func, int addr, int len, uint8_t val, void *priv);

static uint8_t
hpt370_io_read(uint16_t port, void *priv)
{
    hpt366_func_t *ctx = (hpt366_func_t *) priv;

    return hpt370_pci_read(0, port - ctx->dev->bm_base[0] - HPT370_MIRROR_BASE, 1, ctx->dev);
}

static void
hpt370_io_write(uint16_t port, uint8_t val, void *priv)
{
    hpt366_func_t *ctx = (hpt366_func_t *) priv;

    hpt370_pci_write(0, port - ctx->dev->bm_base[0] - HPT370_MIRROR_BASE, 1, val, ctx->dev);
}

static void
hpt370_bm_handler(hpt366_t *dev)
{
    const uint16_t base    = dev->regs[0][0x21] << 8;
    const int      enabled = hdc_onboard_enabled && ((dev->regs[0][0x04] & 0x05) == 0x05);

    if (dev->bm_base[0])
        io_removehandler(dev->bm_base[0] + HPT370_MIRROR_BASE, HPT370_MIRROR_SIZE,
                         hpt370_io_read, NULL, NULL,
                         hpt370_io_write, NULL, NULL, &dev->func[0]);

    sff_bus_master_handler(dev->bm[0], enabled, base);
    sff_bus_master_handler(dev->bm[1], enabled, base ? (base + 8) : 0);

    dev->bm_base[0] = base;
    if (hdc_onboard_enabled && (dev->regs[0][0x04] & 0x01) && base)
        io_sethandler(base + HPT370_MIRROR_BASE, HPT370_MIRROR_SIZE,
                      hpt370_io_read, NULL, NULL,
                      hpt370_io_write, NULL, NULL, &dev->func[0]);
}

static void
hpt370_pci_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    hpt366_t *dev  = (hpt366_t *) priv;
    uint8_t  *regs = dev->regs[0];

    if (func > 0)
        return;

    hpt366_log("HPT370 PCI write %02X = %02X\n", addr, val);

    switch (addr) {
        case 0x04:
            regs[addr] = val & 0x07;
            hpt370_ide_handler(dev, 0);
            hpt370_ide_handler(dev, 1);
            hpt370_bm_handler(dev);
            hpt366_bios_handler(dev);
            break;
        case 0x05:
            regs[addr] = val & 0x01;
            break;
        case 0x07:
            regs[addr] &= ~(val & 0xb8);
            break;
        case 0x0c:
        case 0x0d:
        case 0x3c:
        case 0x28 ... 0x2b:
        case 0x2e:
            regs[addr] = val;
            break;
        case 0x10:
        case 0x18:
            regs[addr] = (val & 0xf8) | 0x01;
            hpt370_ide_handler(dev, (addr >> 3) & 1);
            break;
        case 0x11 ... 0x13:
        case 0x19 ... 0x1b:
            regs[addr] = val;
            hpt370_ide_handler(dev, (addr >> 3) & 1);
            break;
        case 0x14:
        case 0x1c:
            regs[addr] = (val & 0xfc) | 0x01;
            hpt370_ide_handler(dev, (addr >> 3) & 1);
            break;
        case 0x15 ... 0x17:
        case 0x1d ... 0x1f:
            regs[addr] = val;
            hpt370_ide_handler(dev, (addr >> 3) & 1);
            break;
        case 0x20:
            regs[addr] = 0x01;
            hpt370_bm_handler(dev);
            break;
        case 0x21 ... 0x23:
            regs[addr] = val;
            hpt370_bm_handler(dev);
            break;
        case 0x30:
            regs[addr] = val & 0x01;
            hpt366_bios_handler(dev);
            break;
        case 0x32:
            regs[addr] = val & 0xfe;
            hpt366_bios_handler(dev);
            break;
        case 0x33:
            regs[addr] = val;
            hpt366_bios_handler(dev);
            break;
        case 0x40 ... 0x4f:
            regs[addr] = val;
            break;
        case 0x50:
        case 0x54:
            /* Clear/flush bits are pulses; channel enable (bit 2) and read flush persist. */
            regs[addr] = val & 0x44;
            hpt370_ide_handler(dev, (addr >> 2) & 1);
            break;
        case 0x51:
        case 0x55:
            regs[addr] = val & 0x03;
            break;
        case 0x53:
        case 0x57:
            regs[addr] = (regs[addr] & 0x3f) | (val & 0xc0);
            break;
        case 0x59:
            regs[addr] = val;
            break;
        case 0x5a:
            regs[addr] = (regs[addr] & 0x03) | (val & 0xfc);
            break;
        case 0x5b:
            regs[addr] = (val & 0x3f) | 0x80;
            break;
        case 0x5c ... 0x5f:
            regs[addr] = val;
            break;
        default:
            break;
    }
}

static uint8_t
hpt370_pci_read(int func, int addr, UNUSED(int len), void *priv)
{
    hpt366_t *dev = (hpt366_t *) priv;

    if (func > 0)
        return 0xff;

    hpt366_log("HPT370 PCI read  %02X = %02X\n", addr, dev->regs[0][addr & 0xff]);

    return dev->regs[0][addr & 0xff];
}

static void
hpt370_reset(void *priv)
{
    hpt366_t *dev  = (hpt366_t *) priv;
    uint8_t  *regs = dev->regs[0];

    for (int ch = 0; ch < 2; ch++)
        sff_bus_master_reset(dev->bm[ch]);

    memset(dev->regs, 0x00, sizeof(dev->regs));

    regs[0x00] = 0x03; /* HighPoint Technologies */
    regs[0x01] = 0x11;
    regs[0x02] = 0x04; /* HPT370 */
    regs[0x03] = 0x00;
    regs[0x06] = 0x10; /* Capabilities list present. */
    regs[0x07] = 0x02;
    regs[0x08] = 0x03;
    regs[0x09] = 0x00;
    regs[0x0a] = 0x80; /* Other mass-storage controller. */
    regs[0x0b] = 0x01;
    regs[0x0e] = 0x00;
    regs[0x10] = regs[0x14] = regs[0x18] = regs[0x1c] = 0x01;
    regs[0x20] = 0x01;
    regs[0x2c] = 0x03;
    regs[0x2d] = 0x11;
    regs[0x2e] = 0x01;
    regs[0x34] = 0x60;
    regs[0x3d] = PCI_INTA;

    /* PIO 0 timings for all four drives. */
    for (int i = 0x40; i < 0x50; i += 4) {
        regs[i]     = 0x8a;
        regs[i + 1] = 0x4e;
        regs[i + 2] = 0x91;
        regs[i + 3] = 0x06;
    }

    regs[0x50] = regs[0x54] = 0x04;
    regs[0x5b] = 0xa2;
    regs[0x78] = 0x16; /* DPLL input frequency count, 33 MHz PCI clock. */

    regs[0x60] = 0x01; /* Power management capability. */
    regs[0x62] = 0x22;
    regs[0x63] = 0x02;

    for (int ch = 0; ch < 2; ch++) {
        sff_set_slot(dev->bm[ch], dev->pci_slot);
        sff_set_irq_pin(dev->bm[ch], PCI_INTA);
        sff_set_irq_mode(dev->bm[ch], IRQ_MODE_PCI_IRQ_PIN);
        hpt370_ide_handler(dev, ch);
    }
    hpt370_bm_handler(dev);
}

static void
hpt370_close(void *priv)
{
    hpt366_t *dev = (hpt366_t *) priv;

    if (dev->bm_base[0])
        io_removehandler(dev->bm_base[0] + HPT370_MIRROR_BASE, HPT370_MIRROR_SIZE,
                         hpt370_io_read, NULL, NULL,
                         hpt370_io_write, NULL, NULL, &dev->func[0]);

    free(dev);
}

static void *
hpt370_init(UNUSED(const device_t *info))
{
    hpt366_t *dev = (hpt366_t *) calloc(1, sizeof(hpt366_t));

    dev->func[0].dev = dev;
    dev->func[0].id  = 0;
    dev->func[1].dev = dev;
    dev->func[1].id  = 1;

    device_add(&ide_pci_ter_qua_2ch_device);
    pci_add_card(PCI_ADD_IDE, hpt370_pci_read, hpt370_pci_write, dev, &dev->pci_slot);

    dev->bm[0] = device_add_inst(&sff8038i_device, 3);
    dev->bm[1] = device_add_inst(&sff8038i_device, 4);

    sff_set_ven_handlers(dev->bm[0], NULL, hpt366_bm_read, &dev->func[0]);
    sff_set_ven_handlers(dev->bm[1], NULL, hpt366_bm_read, &dev->func[1]);

    ide_set_bus_master(2, hpt366_bus_master_dma_0, hpt366_set_irq_0, dev);
    ide_set_bus_master(3, hpt366_bus_master_dma_1, hpt366_set_irq_1, dev);

    hpt370_reset(dev);

    return dev;
}

const device_t ide_hpt370_ter_qua_onboard_device = {
    .name          = "HighPoint HPT370 (tertiary and quaternary) On-Board",
    .internal_name = "ide_hpt370_ter_qua_onboard",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = hpt370_init,
    .close         = hpt370_close,
    .reset         = hpt370_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "HighPoint HPT370",
    .ide_boards    = ide_boards_ter_qua
};

const device_t ide_hpt366_ter_qua_onboard_device = {
    .name          = "HighPoint HPT366 (tertiary and quaternary) On-Board",
    .internal_name = "ide_hpt366_ter_qua_onboard",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = hpt366_init,
    .close         = hpt366_close,
    .reset         = hpt366_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL,
    .short_name    = "HighPoint HPT366",
    .ide_boards    = ide_boards_ter_qua
};
