/* SPDX-License-Identifier: GPL-2.0-or-later
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          DEC EtherWORKS Turbo TP/BNC (DE202) ISA adapter.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/random.h>
#include <86box/rom.h>
#include <86box/thread.h>
#include <86box/timer.h>
#include <86box/network.h>
#include <86box/net_lance.h>

#define DE202_NICSR 0x00
#define DE202_RDP   0x04
#define DE202_RAP   0x06
#define DE202_PROM  0x0c

#define NICSR_LED   0x0001
#define NICSR_IEN   0x0002
#define NICSR_IM    0x0004
#define NICSR_RBE   0x0010
#define NICSR_BUF   0x0020
#define NICSR_BS    0x0040
#define NICSR_SHE   0x0080
#define NICSR_TO    0x0100 /* Set for the 30-second position of SW7. */
#define NICSR_RW    (NICSR_SHE | NICSR_BS | NICSR_IM | NICSR_IEN | NICSR_LED)

#define DE202_RAM_SIZE 0x10000
#define DE202_ROM_SIZE 0x4000
#define DE202_ROM_OFF  (DE202_RAM_SIZE - DE202_ROM_SIZE)
#define DE202_BANK     0x8000
#define DE202_ROM_PATH "roms/network/de202/23-414E5-00.bin"

typedef struct de202_t {
    lance_t       lance;
    mem_mapping_t ram_mapping;
    mem_mapping_t upper_mapping;
    uint32_t      mem_base;
    uint16_t      io_base;
    uint16_t      switches;
    uint16_t      nicsr;
    uint8_t       prom_index;
    uint8_t       rom_present;
    uint8_t       prom[32];
    uint8_t       rom[DE202_ROM_SIZE];
    uint8_t       ram[DE202_RAM_SIZE];
} de202_t;

/* In 32 KiB mode the ISA window covers the upper half of the 64 KiB
   address range. BS selects the lower bank through that same window.
   The LANCE can address all of its RAM independently of BS and SHE. */
static uint32_t
de202_bank_xor(const de202_t *dev)
{
    return ((dev->switches & NICSR_BUF) && (dev->nicsr & NICSR_BS)) ? DE202_BANK : 0;
}

static uint8_t
de202_ram_read(uint32_t addr, void *priv)
{
    const de202_t *dev = priv;
    return dev->ram[(addr - dev->mem_base) ^ de202_bank_xor(dev)];
}

static void
de202_ram_write(uint32_t addr, uint8_t val, void *priv)
{
    de202_t *dev = priv;
    dev->ram[(addr - dev->mem_base) ^ de202_bank_xor(dev)] = val;
}

static uint8_t
de202_upper_read(uint32_t addr, void *priv)
{
    const de202_t *dev = priv;
    if (dev->nicsr & NICSR_SHE)
        return de202_ram_read(addr, priv);
    return dev->rom[addr - dev->mem_base - DE202_ROM_OFF];
}

static void
de202_upper_write(uint32_t addr, uint8_t val, void *priv)
{
    const de202_t *dev = priv;
    if (dev->nicsr & NICSR_SHE)
        de202_ram_write(addr, val, priv);
}

static void
de202_update_memory(de202_t *dev)
{
    const uint32_t bank = de202_bank_xor(dev);
    const uint32_t start = (dev->switches & NICSR_BUF) ? DE202_BANK : 0;

    mem_mapping_set_exec(&dev->ram_mapping, &dev->ram[start ^ bank]);
    if (dev->nicsr & NICSR_SHE) {
        mem_mapping_set_exec(&dev->upper_mapping, &dev->ram[DE202_ROM_OFF ^ bank]);
        mem_mapping_enable(&dev->upper_mapping);
    } else if (dev->rom_present) {
        mem_mapping_set_exec(&dev->upper_mapping, dev->rom);
        mem_mapping_enable(&dev->upper_mapping);
    } else
        mem_mapping_disable(&dev->upper_mapping);
}

static uint8_t
de202_nicsr_read(uint16_t addr, void *priv)
{
    const de202_t *dev = priv;
    return (dev->nicsr | dev->switches) >> ((addr & 1) * 8);
}

static uint16_t
de202_nicsr_readw(uint16_t addr, void *priv)
{
    const de202_t *dev = priv;
    if (addr & 1)
        return 0xff00 | de202_nicsr_read(addr, priv);
    return dev->nicsr | dev->switches;
}

static void
de202_nicsr_write(uint16_t addr, uint8_t val, void *priv)
{
    de202_t *dev = priv;
    if (addr & 1)
        return;

    uint16_t changed = dev->nicsr ^ (val & NICSR_RW);
    dev->nicsr = val & NICSR_RW;
    if (changed & (NICSR_BS | NICSR_SHE))
        de202_update_memory(dev);
    if (changed & (NICSR_IM | NICSR_IEN))
        lance_set_irq_gate(&dev->lance, (val & (NICSR_IM | NICSR_IEN)) == NICSR_IEN);
}

static void
de202_nicsr_writew(uint16_t addr, uint16_t val, void *priv)
{
    de202_nicsr_write(addr, val, priv);
}

static void
de202_rap_write(uint16_t addr, uint16_t val, void *priv)
{
    lance_rap_write(addr, val & 3, priv);
}

static uint8_t
de202_prom_read(uint16_t addr, void *priv)
{
    de202_t *dev = priv;
    const uint8_t val = dev->prom[dev->prom_index];
    (void) addr;

    /* On the Turbo, the station ROM counter is always clocked on reads. */
    dev->prom_index = (dev->prom_index + 1) & (sizeof(dev->prom) - 1);
    return val;
}

static void
de202_init_prom(de202_t *dev)
{
    static const uint8_t signature[] = { 0xff, 0x00, 0x55, 0xaa, 0xff, 0x00, 0x55, 0xaa };
    uint8_t *mac = dev->lance.mac;
    int      suffix = device_get_config_mac("mac", -1);
    uint32_t checksum = 0;

    if (suffix == -1) {
        suffix = (random_generate() << 16) | (random_generate() << 8) | random_generate();
        device_set_config_mac("mac", suffix);
    }

    mac[0] = 0x08;
    mac[1] = 0x00;
    mac[2] = 0x2b;
    mac[3] = suffix >> 16;
    mac[4] = suffix >> 8;
    mac[5] = suffix;

    /* DEC's 32-byte Ethernet address ROM stores the station address and
       its end-around-carry checksum, a reversed copy, a repeat and sync. */
    for (unsigned i = 0; i < 6; i += 2)
        checksum = ((checksum << 1) + mac[i] + (mac[i + 1] << 8)) % 0xffff;

    memcpy(dev->prom, mac, 6);
    dev->prom[6] = checksum;
    dev->prom[7] = checksum >> 8;
    for (unsigned i = 0; i < 8; i++)
        dev->prom[8 + i] = dev->prom[7 - i];
    memcpy(dev->prom + 16, dev->prom, 8);
    memcpy(dev->prom + 24, signature, sizeof(signature));
}

static void
de202_reset(void *priv)
{
    de202_t *dev = priv;
    dev->nicsr = 0;
    dev->prom_index = 0;
    lance_reset(&dev->lance);
    lance_set_irq_gate(&dev->lance, 0);
    de202_update_memory(dev);
}

static void *
de202_init(const device_t *info)
{
    de202_t *dev = calloc(1, sizeof(*dev));
    (void) info;

    if (!dev)
        return NULL;

    dev->io_base = device_get_config_hex16("base");
    dev->mem_base = device_get_config_hex20("mem_base");
    lance_init_state(&dev->lance, device_get_config_int("irq"));
    dev->lance.local_ram = dev->ram;

    if (device_get_config_int("buffer_size") == 32)
        dev->switches |= NICSR_BUF;
    if (device_get_config_int("remote_boot"))
        dev->switches |= NICSR_RBE;
    if (device_get_config_int("boot_timeout") == 30)
        dev->switches |= NICSR_TO;

    if (device_get_config_int("rom_installed")) {
        const char *rom_path = device_get_config_string("rom_file");
        FILE *rom = rom_fopen((rom_path && *rom_path) ? rom_path : DE202_ROM_PATH, "rb");
        if (rom) {
            dev->rom_present = fread(dev->rom, 1, sizeof(dev->rom), rom) == sizeof(dev->rom) &&
                               fgetc(rom) == EOF && !ferror(rom);
            fclose(rom);
        }
    }

    const uint32_t start = (dev->switches & NICSR_BUF) ? DE202_BANK : 0;
    mem_mapping_add(&dev->ram_mapping, dev->mem_base + start, DE202_ROM_OFF - start,
                    de202_ram_read, NULL, NULL, de202_ram_write, NULL, NULL,
                    dev->ram + start, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_add(&dev->upper_mapping, dev->mem_base + DE202_ROM_OFF, DE202_ROM_SIZE,
                    de202_upper_read, NULL, NULL, de202_upper_write, NULL, NULL,
                    dev->rom, MEM_MAPPING_EXTERNAL, dev);

    de202_init_prom(dev);
    de202_reset(dev);

    io_sethandler(dev->io_base + DE202_NICSR, 2, de202_nicsr_read, de202_nicsr_readw, NULL,
                  de202_nicsr_write, de202_nicsr_writew, NULL, dev);
    io_sethandler(dev->io_base + DE202_RDP, 2, NULL, lance_rdp_read, NULL,
                  NULL, lance_rdp_write, NULL, &dev->lance);
    io_sethandler(dev->io_base + DE202_RAP, 2, NULL, lance_rap_read, NULL,
                  NULL, de202_rap_write, NULL, &dev->lance);
    io_sethandler(dev->io_base + DE202_PROM, 1, de202_prom_read, NULL, NULL,
                  NULL, NULL, NULL, dev);

    dev->lance.card = network_attach(&dev->lance, dev->lance.mac, lance_rx, NULL);
    return dev;
}

static void
de202_close(void *priv)
{
    de202_t *dev = priv;

    io_removehandler(dev->io_base + DE202_NICSR, 2, de202_nicsr_read, de202_nicsr_readw, NULL,
                     de202_nicsr_write, de202_nicsr_writew, NULL, dev);
    io_removehandler(dev->io_base + DE202_RDP, 2, NULL, lance_rdp_read, NULL,
                     NULL, lance_rdp_write, NULL, &dev->lance);
    io_removehandler(dev->io_base + DE202_RAP, 2, NULL, lance_rap_read, NULL,
                     NULL, de202_rap_write, NULL, &dev->lance);
    io_removehandler(dev->io_base + DE202_PROM, 1, de202_prom_read, NULL, NULL,
                     NULL, NULL, NULL, dev);

    lance_set_irq_gate(&dev->lance, 0);
    timer_stop(&dev->lance.tx_timer);
    if (dev->lance.card)
        netcard_close(dev->lance.card);
    free(dev);
}

// clang-format off
static const device_config_t de202_config[] = {
    {
        .name        = "base",
        .description = "Address",
        .type        = CONFIG_HEX16,
        .default_int = 0x0300,
        .selection   = {
            { .description = "0x0300", .value = 0x0300 },
            { .description = "0x0200", .value = 0x0200 },
            { .description = "" }
        }
    },
    {
        .name        = "mem_base",
        .description = "Memory Address",
        .type        = CONFIG_HEX20,
        .default_int = 0xd0000,
        .selection   = {
            { .description = "0xC0000 / 0xC8000", .value = 0xc0000 },
            { .description = "0xD0000 / 0xD8000", .value = 0xd0000 },
            { .description = "0xE0000 / 0xE8000", .value = 0xe0000 },
            { .description = "" }
        }
    },
    {
        .name        = "buffer_size",
        .description = "RAM Size",
        .type        = CONFIG_SELECTION,
        .default_int = 64,
        .selection   = {
            { .description = "64 KB", .value = 64 },
            { .description = "32 KB", .value = 32 },
            { .description = "" }
        }
    },
    {
        .name        = "irq",
        .description = "IRQ",
        .type        = CONFIG_SELECTION,
        .default_int = 5,
        .selection   = {
            { .description = "5", .value = 5 },
            { .description = "9", .value = 9 },
            { .description = "10", .value = 10 },
            { .description = "11", .value = 11 },
            { .description = "15", .value = 15 },
            { .description = "" }
        }
    },
    {
        .name        = "rom_installed",
        .description = "Boot ROM installed",
        .type        = CONFIG_BINARY,
        .default_int = 1
    },
    {
        .name        = "remote_boot",
        .description = "Remote boot (SW6)",
        .type        = CONFIG_BINARY,
        .default_int = 0
    },
    {
        .name        = "boot_timeout",
        .description = "Remote boot timeout (SW7)",
        .type        = CONFIG_SELECTION,
        .default_int = 30,
        .selection   = {
            { .description = "30 seconds", .value = 30 },
            { .description = "150 seconds", .value = 150 },
            { .description = "" }
        }
    },
    {
        .name           = "rom_file",
        .description    = "Boot ROM image",
        .type           = CONFIG_FNAME,
        .default_string = "",
        .file_filter    = "ROM images (*.bin *.rom)"
    },
    {
        .name        = "mac",
        .description = "MAC Address",
        .type        = CONFIG_MAC,
        .default_int = -1
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t de202_device = {
    .name          = "DEC EtherWORKS Turbo TP/BNC (DE202)",
    .internal_name = "de202",
    .flags         = DEVICE_ISA16,
    .init          = de202_init,
    .close         = de202_close,
    .reset         = de202_reset,
    .config        = de202_config
};
