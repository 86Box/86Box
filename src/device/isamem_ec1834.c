/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Second memory expansion card of the EC 1834, after
 *          "Personalcomputer EC 1834", section 3.2.2.
 *
 *          Two of the 384 KB cards can share 40000h-9FFFFh. A reset selects
 *          the first one, which is part of the machine's memory, and bit 0
 *          of port 1E8h swaps it for the second one, which is this device.
 *
 *
 * Authors: Falk Ahlendorf
 *
 *          Copyright 2026 Falk Ahlendorf.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/isamem.h>
#include <86box/mem.h>
#include <86box/plat_unused.h>

#define BANK_PORT 0x01e8
#define BANK_BASE 0x40000
#define BANK_SIZE 0x60000

typedef struct ec1834_mem_t {
    uint8_t      *ram;
    mem_mapping_t mapping;
} ec1834_mem_t;

static uint8_t
ec1834_mem_readb(uint32_t addr, void *priv)
{
    const ec1834_mem_t *dev = (ec1834_mem_t *) priv;

    return dev->ram[addr - BANK_BASE];
}

static uint16_t
ec1834_mem_readw(uint32_t addr, void *priv)
{
    const ec1834_mem_t *dev = (ec1834_mem_t *) priv;

    return *(uint16_t *) &dev->ram[addr - BANK_BASE];
}

static void
ec1834_mem_writeb(uint32_t addr, uint8_t val, void *priv)
{
    ec1834_mem_t *dev = (ec1834_mem_t *) priv;

    dev->ram[addr - BANK_BASE] = val;
}

static void
ec1834_mem_writew(uint32_t addr, uint16_t val, void *priv)
{
    ec1834_mem_t *dev = (ec1834_mem_t *) priv;

    *(uint16_t *) &dev->ram[addr - BANK_BASE] = val;
}

static void
ec1834_mem_bank(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    ec1834_mem_t *dev = (ec1834_mem_t *) priv;

    if (val & 1)
        mem_mapping_enable(&dev->mapping);
    else
        mem_mapping_disable(&dev->mapping);
}

static void
ec1834_mem_reset(void *priv)
{
    ec1834_mem_bank(BANK_PORT, 0, priv);
}

static void *
ec1834_mem_init(UNUSED(const device_t *info))
{
    ec1834_mem_t *dev = (ec1834_mem_t *) calloc(1, sizeof(ec1834_mem_t));

    dev->ram = (uint8_t *) calloc(1, BANK_SIZE);

    /* Added after the machine's memory, so it covers that while enabled. */
    mem_mapping_add(&dev->mapping, BANK_BASE, BANK_SIZE,
                    ec1834_mem_readb, ec1834_mem_readw, NULL,
                    ec1834_mem_writeb, ec1834_mem_writew, NULL,
                    dev->ram, 0, dev);
    mem_mapping_disable(&dev->mapping);

    io_sethandler(BANK_PORT, 1, NULL, NULL, NULL, ec1834_mem_bank, NULL, NULL, dev);

    return dev;
}

static void
ec1834_mem_close(void *priv)
{
    ec1834_mem_t *dev = (ec1834_mem_t *) priv;

    free(dev->ram);
    free(dev);
}

const device_t ec1834_mem_device = {
    .name          = "Robotron EC 1834 Second Memory Expansion (K3575.10)",
    .internal_name = "ec1834_mem",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = ec1834_mem_init,
    .close         = ec1834_mem_close,
    .reset         = ec1834_mem_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
