/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Advanced Core AC-520 REV 3.2: ISA-16 AIC-6360Q SCSI card
 *          with a 27128 BIOS and a GAL16V8 address decoder.
 *
 *          The GAL is not the original fuse readback (the part is secured);
 *          it is the equivalent fuse map reconstructed from all 4096 T48
 *          truth-table points.  The board wires the GAL as follows:
 *            pins 1-6   = A14-A19        pin 7  = /SMEMR
 *            pin 12     = 74LS245 /OE    pin 13 = AIC-6360Q pin 60 BSY*
 *            pin 14/15/16 = ROM2/ROM1/ROM0 pin 17 = BUSY LIGHT cathode
 *          ON is a low level.  The 74LS245 has DIR grounded (ROM -> ISA).
 *          The T48 decode has ROM1/ROM2-ON-only swapped vs. the silkscreen;
 *          the address selection below follows the measured T48 truth table.
 *          The BUSY LIGHT (GAL pin 17) and GAL pin 13 BSY input are not
 *          modelled; only the pin 12 ROM-buffer enable is evaluated.
 *
 *          SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pic.h>
#include <86box/rom.h>
#include <86box/plat_unused.h>
#include <86box/scsi.h>
#include <86box/scsi_aic6360.h>
#include <86box/gal16v8.h>
#include "ac520_data.h"

#define AC520_IO_SIZE   0x20
#define AC520_ROM_SIZE  0x4000
/* 27128 dump: sha256 6c59d5c02d0dff37cf6700d09a1976e043fde4f84c463e7afc3222aac8acb8d1 */
#define AC520_ROM       "roms/scsi/advanced_core/ac520_27128_v200.bin"

typedef struct ac520_t {
    uint16_t          base;
    uint8_t           irq;
    uint8_t           irq_active;
    uint32_t          bios_addr;
    uint8_t           jumper;   /* R2,R1,R0 pin levels: bit 2, bit 1, bit 0 */
    void             *aic;
    gal16v8_t        *gal;
    gal16v8_params_t  gal_params;
    rom_t             bios;
    mem_mapping_t     rom_mapping;
    uint8_t           rom_open; /* GAL pin 12 low for the selected window */
} ac520_t;

/* Actual T48-measured window for each R2 R1 R0 pin-level triple:
 * 111 C8000, 110 CC000, 100 D0000, 101 D4000, 011 D8000, 010 DC000,
 * 001 and 000 Disabled.  (ON pulls a pin low; see the board header above.) */
static uint8_t
ac520_jumper_for_addr(uint32_t addr)
{
    switch (addr) {
        case 0xc8000: return 7;
        case 0xcc000: return 6;
        case 0xd0000: return 4;
        case 0xd4000: return 5;
        case 0xd8000: return 3;
        case 0xdc000: return 2;
        default:      return 7;
    }
}

/* AIC-6360 IRQ output -> ISA IRQ. */
static void
ac520_irq_out(void *priv, int level)
{
    ac520_t *ac = (ac520_t *) priv;

    ac->irq_active = level ? 1 : 0;
    if (level)
        picint(1 << ac->irq);
    else
        picintc(1 << ac->irq);
}

static uint8_t
ac520_read(uint16_t port, void *priv)
{
    ac520_t *ac = (ac520_t *) priv;
    uint8_t  ret = aic6360_read(port, ac->aic);

    return ret;
}

static uint16_t
ac520_readw(uint16_t port, void *priv)
{
    ac520_t *ac = (ac520_t *) priv;
    uint16_t ret = aic6360_readw(port, ac->aic);

    return ret;
}

static uint32_t
ac520_readl(uint16_t port, void *priv)
{
    ac520_t *ac = (ac520_t *) priv;
    uint32_t ret = (uint32_t) aic6360_readw(port, ac->aic);

    ret |= ((uint32_t) aic6360_readw(port + 2, ac->aic)) << 16;
    return ret;
}

static void
ac520_write(uint16_t port, uint8_t val, void *priv)
{
    ac520_t *ac = (ac520_t *) priv;

    aic6360_write(port, val, ac->aic);
}

static void
ac520_writew(uint16_t port, uint16_t val, void *priv)
{
    ac520_t *ac = (ac520_t *) priv;

    aic6360_writew(port, val, ac->aic);
}

static void
ac520_writel(uint16_t port, uint32_t val, void *priv)
{
    ac520_t *ac = (ac520_t *) priv;

    aic6360_writew(port, (uint16_t) val, ac->aic);
    aic6360_writew(port + 2, (uint16_t) (val >> 16), ac->aic);
}

/* Set the GAL's external pins to the levels for one memory read in the
   selected 16 KiB window and settle its combinational network. */
static void
ac520_gal_read_cycle(ac520_t *ac, uint32_t addr)
{
    uint32_t levels = 0;

    /* GAL pins 1-6 = A14-A19; /SMEMR (pin 7) is low for a memory read. */
    levels |= ((addr >> 14) & 0x3f);

    /* Pin 11 is the JP1 common rail.  It does not affect any output in the
       measured 4096-point table; its value here only keeps the pin defined. */
    levels |= (1U << 10);

    /* Pin 13 = BSY* (active low) is tied inactive.  BUSY (and the pin
       17-19 outputs after the GAL) are not modelled; the 4096-point table
       shows pin 13 has no effect on pin 12, the only output used here. */
    levels |= (1U << 12);

    /* Pins 14, 15, 16 = R2, R1, R0 levels (ON = low). */
    levels |= (uint32_t) (((ac->jumper >> 2) & 1) << 13);
    levels |= (uint32_t) (((ac->jumper >> 1) & 1) << 14);
    levels |= (uint32_t) ((ac->jumper & 1) << 15);

    gal16v8_set_pins(ac->gal, levels);
    gal16v8_eval(ac->gal);
}

/* The 74LS245 is enabled by GAL pin 12 (low).  It has no write path from
   ISA to the ROM; a write in the window therefore does nothing.

   Once the option ROM starts executing in place, every instruction fetch
   is a read from this mapping.  Evaluating the GAL on each fetch made the
   CPU spend most of its time in gal16v8_settle(); a 486-class guest then
   crawled at single-digit speed percent inside BIOS delay loops.  With
   /SMEMR low and pin 13 tied inactive, pin 12 depends only on the fixed
   16 KiB window and the jumpers, so evaluate it once at init and latch it. */
static uint8_t
ac520_rom_read(uint32_t addr, void *priv)
{
    ac520_t *ac = (ac520_t *) priv;
    uint32_t offset = addr & (AC520_ROM_SIZE - 1);

    if (!ac->rom_open)
        return 0xff;
    return ac->bios.rom[offset];
}

static void
ac520_rom_write(UNUSED(uint32_t addr), UNUSED(uint8_t val), UNUSED(void *priv))
{
}

static void
ac520_reset(void *priv)
{
    ac520_t *ac = (ac520_t *) priv;

    aic6360_reset(ac->aic);
}

static void *
ac520_init(const device_t *info)
{
    ac520_t *ac = calloc(1, sizeof(*ac));
    uint8_t  bus, porta, portb;

    if (ac == NULL)
        return NULL;

    ac->base       = (uint16_t) device_get_config_hex16("base");
    ac->irq        = (uint8_t) device_get_config_int("irq");
    ac->bios_addr  = (uint32_t) device_get_config_hex20("bios_addr");
    ac->jumper     = ac520_jumper_for_addr(ac->bios_addr);

    /* Let the ROM helper load and validate the 27128 image.  Its standard
       mapping is disabled below; our own mapping evaluates the GAL for every
       CPU read.  Use a harmless dummy address when the ROM window is off. */
    if (rom_init(&ac->bios, AC520_ROM, ac->bios_addr ? ac->bios_addr : 0xc8000,
                 AC520_ROM_SIZE, AC520_ROM_SIZE - 1, 0, MEM_MAPPING_EXTERNAL) != 0) {
        free(ac);
        return NULL;
    }
    mem_mapping_disable(&ac->bios.mapping);

    bus = scsi_get_bus();
    if (bus == 0xff) {
        free(ac->bios.rom);
        free(ac);
        return NULL;
    }

    porta = (uint8_t) (7 | ((ac->irq - 9) << 3));
    portb = (uint8_t) (0x14 | (ac->bios_addr ? 0x40 : 0));
    ac->aic = aic6360_chip_init(bus, porta, portb, ac520_irq_out, ac);
    if (ac->aic == NULL) {
        free(ac->bios.rom);
        free(ac);
        return NULL;
    }

    ac->gal_params.jed  = ac520_jed_text;
    ac->gal_params.name = "AC-520";
    ac->gal = (gal16v8_t *) device_add_params(&gal16v8_device, &ac->gal_params);
    if (ac->gal == NULL) {
        aic6360_chip_close(ac->aic);
        free(ac->bios.rom);
        free(ac);
        return NULL;
    }

    io_sethandler(ac->base, AC520_IO_SIZE, ac520_read, ac520_readw, ac520_readl,
                  ac520_write, ac520_writew, ac520_writel, ac);

    if (ac->bios_addr != 0) {
        ac520_gal_read_cycle(ac, ac->bios_addr);
        ac->rom_open = (gal16v8_get_pin(ac->gal, 12) == 0);
        mem_mapping_add(&ac->rom_mapping, ac->bios_addr, AC520_ROM_SIZE,
                        ac520_rom_read, NULL, NULL, ac520_rom_write, NULL, NULL,
                        NULL, MEM_MAPPING_EXTERNAL, ac);
    }

    return ac;
}

static void
ac520_close(void *priv)
{
    ac520_t *ac = (ac520_t *) priv;

    if (ac == NULL)
        return;

    io_removehandler(ac->base, AC520_IO_SIZE, ac520_read, ac520_readw, ac520_readl,
                     ac520_write, ac520_writew, ac520_writel, ac);

    if (ac->bios_addr != 0)
        mem_mapping_disable(&ac->rom_mapping);

    mem_mapping_disable(&ac->bios.mapping);
    free(ac->bios.rom);

    if (ac->irq_active)
        picintc(1 << ac->irq);

    aic6360_chip_close(ac->aic);
    free(ac);
}

static int
ac520_available(void)
{
    return rom_present(AC520_ROM);
}

// clang-format off
static const device_config_t ac520_config[] = {
    {
        .name = "bios_addr", .description = "BIOS address", .type = CONFIG_HEX20, .default_int = 0xc8000,
        .selection = {
            { .description = "Disabled",     .value = 0 },
            { .description = "C8000-CBFFF",  .value = 0xc8000 },
            { .description = "CC000-CFFFF",  .value = 0xcc000 },
            { .description = "D0000-D3FFF",  .value = 0xd0000 },
            { .description = "D4000-D7FFF",  .value = 0xd4000 },
            { .description = "D8000-DBFFF",  .value = 0xd8000 },
            { .description = "DC000-DFFFF",  .value = 0xdc000 },
            { .description = "" }
        }
    },
    {
        .name = "base", .description = "Address", .type = CONFIG_HEX16, .default_int = 0x340,
        .selection = {
            { .description = "140-15F", .value = 0x140 },
            { .description = "340-35F", .value = 0x340 },
            { .description = "" }
        }
    },
    {
        .name = "irq", .description = "IRQ", .type = CONFIG_SELECTION, .default_int = 11,
        .selection = {
            { .description = "IRQ 9",  .value = 9 },
            { .description = "IRQ 10", .value = 10 },
            { .description = "IRQ 11", .value = 11 },
            { .description = "IRQ 12", .value = 12 },
            { .description = "" }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t ac520_device = {
    .name          = "Advanced Core AC-520",
    .internal_name = "ac520",
    .flags         = DEVICE_ISA16,
    .local         = 0,
    .init          = ac520_init,
    .close         = ac520_close,
    .reset         = ac520_reset,
    .available     = ac520_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = ac520_config,
    .short_name    = "AC-520"
};
