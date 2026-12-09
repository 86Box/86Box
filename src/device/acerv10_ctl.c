/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the Acer V10 board control logic: port F37F,
 *          which decodes the 16 kB onboard SCSI BIOS window.
 *
 *          Bits 3-2: 00 = disabled, 01 = C8000, 10 = D0000, 11 = D8000.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2026 Miran Grca.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/plat_unused.h>
#include <86box/chipset.h>

typedef struct acerv10_t {
    uint8_t ctl;
    rom_t   scsi_rom;
} acerv10_t;

static void
acerv10_update_scsi_rom(acerv10_t *dev)
{
    static const uint32_t bases[4] = { 0x00000000, 0x000c8000, 0x000d0000, 0x000d8000 };
    uint32_t              base     = bases[(dev->ctl >> 2) & 3];

    if (base == 0x00000000)
        mem_mapping_disable(&dev->scsi_rom.mapping);
    else {
        mem_mapping_set_addr(&dev->scsi_rom.mapping, base, 0x4000);
        mem_mapping_enable(&dev->scsi_rom.mapping);
    }
}

static void
acerv10_write(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    acerv10_t *dev = (acerv10_t *) priv;

    dev->ctl = val;
    acerv10_update_scsi_rom(dev);
}

static uint8_t
acerv10_read(UNUSED(uint16_t port), void *priv)
{
    const acerv10_t *dev = (acerv10_t *) priv;

    return dev->ctl;
}

static void
acerv10_reset(void *priv)
{
    acerv10_t *dev = (acerv10_t *) priv;

    dev->ctl = 0xf3;
    acerv10_update_scsi_rom(dev);
}

static void *
acerv10_init(UNUSED(const device_t *info))
{
    acerv10_t *dev = (acerv10_t *) calloc(1, sizeof(acerv10_t));

    /* The SCSI BIOS is the first 16 kB of the 128 kB ROM image. */
    rom_init_data(&dev->scsi_rom, rom, 0x000c8000, 0x4000, 0x3fff, MEM_MAPPING_EXTERNAL);

    io_sethandler(0xf37f, 1, acerv10_read, NULL, NULL, acerv10_write, NULL, NULL, dev);

    acerv10_reset(dev);

    return dev;
}

static void
acerv10_close(void *priv)
{
    acerv10_t *dev = (acerv10_t *) priv;

    free(dev->scsi_rom.rom);
    free(dev);
}

const device_t acerv10_device = {
    .name          = "Acer V10 Control Logic",
    .internal_name = "acerv10_ctl",
    .flags         = 0,
    .local         = 0,
    .init          = acerv10_init,
    .close         = acerv10_close,
    .reset         = acerv10_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
