/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of Slot 2 machines.
 *
 *          Slot 2 is quite a rare type of Slot. Used mostly by Pentium II & III Xeons
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2016-2025 Miran Grca.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include <86box/mem.h>
#include <86box/io.h>
#include <86box/rom.h>
#include <86box/device.h>
#include <86box/pci.h>
#include <86box/chipset.h>
#include <86box/ioapic_routes.h>
#include <86box/hdc.h>
#include <86box/hdc_ide.h>
#include <86box/keyboard.h>
#include <86box/flash.h>
#include <86box/sio.h>
#include <86box/hwm.h>
#include <86box/i2c.h>
#include <86box/spd.h>
#include <86box/nvr.h>
#include <86box/video.h>
#include <86box/clock.h>
#include <86box/timer.h>
#include <86box/network.h>
#include <86box/scsi.h>
#include <86box/plat_unused.h>
#include "cpu.h"
#include <86box/machine.h>

/* i440GX */
static const device_config_t gxbm_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "gxbm",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "AwardBIOS v4.51PG - Revision 9520",
                .internal_name = "gxbm_9520",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/gxbm/GXB09520.BIN", "" }
            },
            {
                .name          = "AwardBIOS v4.51PG - Revision 05/20/1999 (NMC)",
                .internal_name = "gxbm_nmc0520",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/gxbm/2gaxd2005.bin", "" }
            },
            {
                .name          = "AwardBIOS v6.00PG - Revision 0A16",
                .internal_name = "gxbm",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/gxbm/gxb60a16.bin", "" }
            },
            {
                .name          = "AwardBIOS v6.00PG - Revision 12/14/2000 (NMC)",
                .internal_name = "gxbm_nmc1214",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/gxbm/gx1412.bin", "" }
            },
            { .files_no = 0 }
        }
    },
    {
        .name           = "disable_apic",
        .description    = "Disable APIC",
        .type           = CONFIG_BINARY,
        .default_int    = 0,
        .default_string = NULL,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t gxbm_device = {
    .name          = "EPoX EP-GXB-M",
    .internal_name = "gxbm",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = gxbm_config
};

int
machine_at_gxbm_init(const machine_t *model)
{
    int         ret = 0;
    const char *fn;

    /* No ROMs available */
    if (!device_available(model->device))
        return ret;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear(fn, 0x000c0000, 262144, 0);
    device_context_restore();

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x08, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x09, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x0A, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x0B, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x0C, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&i440gx_device);
    device_add(&piix4e_device);
    device_add_params(&w83977_device, (void *) (W83977TF | W83977_AMI | W83977_NO_NVR)); /* TF variant assumed by BIOS string */
    device_add(&winbond_flash_w29c020_device);
    spd_register(SPD_TYPE_SDRAM, 0xF, 512);

    /* Keep the APIC wiring local: install IOAPIC, then bind board IRQ map. */
    static const ioapic_legacy_irq_routing_t gxbm_irq_routing = {
        .irq_to_intin  = IOAPIC_LEGACY_IRQ_ROUTE_ISA,
        .pirq_to_intin = IOAPIC_PIRQ_ROUTE_82093AA
    };
    void *ioapic = device_add_params(&ioapic_validated_up_device,
                                     (void *) (IOAPIC_TOPOLOGY_UP_APIC_DEFAULT));

    ioapic_set_legacy_irq_routing(ioapic, &gxbm_irq_routing);

    device_add(&lm78_device); /* fans: CPU2, CPU1, chassis; voltages: Vcore, VTT, I/O;
                                 temperature values have no effect for whatever reason */
    hwm_values.voltages[1] = 1500; /* needed for correct VTT display on AwardBIOS v4.51PG */

    return ret;
}

int
machine_at_6gxu_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/6gxu/6gxu.f1c",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 1, 2, 3, 4);
    pci_register_slot(0x08, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x09, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x0A, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x0B, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x0C, PCI_CARD_SCSI,        1, 2, 3, 4);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   1, 2, 3, 4);

    device_add(&i440gx_device);
    device_add(&piix4e_device);
    device_add_params(&w83977_device, (void *) (W83977EF | W83977_AMI | W83977_NO_NVR));
    device_add(&sst_flash_39sf020_device);
    if ((scsi_card_current[0] == SCSI_CARD_INTERNAL) && machine_get_scsi_device(machine))
        device_add(machine_get_scsi_device(machine));
    spd_register(SPD_TYPE_SDRAM, 0xF, 512);
    device_add(&w83782d_device);       /* fans: CPU, Power, System; temperatures: System, CPU, unused */
    hwm_values.temperatures[2] = 0;    /* unused */
    hwm_values.voltages[1]     = 1500; /* VGTL */

    return ret;
}

static const device_config_t s2dge_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "s2dge_rev16",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "AMIBIOS 6 (063100) - Revision 1.0",
                .internal_name = "s2dge",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/s2dge/2gu7301.rom", "" }
            },
            {
                .name          = "AMIBIOS 6 (063100) - Revision 1.6",
                .internal_name = "s2dge_rev16",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/s2dge/2gu2241.rom", "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "disable_apic",
        .description    = "Disable APIC",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t s2dge_device = {
    .name          = "Supermicro S2DGU/DGE",
    .internal_name = "s2dge",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = s2dge_config
};

static void
machine_at_s2dg_common_init(const machine_t *model)
{
    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x0D, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x0E, PCI_CARD_SCSI,        1, 2, 3, 4);
    pci_register_slot(0x0F, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x10, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x12, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x14, PCI_CARD_NORMAL,      4, 1, 2, 3);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   2, 3, 0, 0);

    device_add(&i440gx_device);
    device_add(&piix4e_device);
    device_add_params(&w83977_device, (void *) (W83977TF | W83977_AMI | W83977_NO_NVR));
    device_add(&intel_flash_bxt_device);
    if ((scsi_card_current[0] == SCSI_CARD_INTERNAL) && machine_get_scsi_device(machine))
        device_add(machine_get_scsi_device(machine));
    spd_register(SPD_TYPE_SDRAM, 0xF, 512);
    {
        /* Keep S2DG APIC wiring local: install IOAPIC, then bind board IRQ map. */
        static const ioapic_legacy_irq_routing_t s2dge_irq_routing = {
            .irq_to_intin  = IOAPIC_LEGACY_IRQ_ROUTE_ISA,
            .pirq_to_intin = IOAPIC_PIRQ_ROUTE_82093AA
        };
        /* An AMI BIOS: its last POST code before booting is 00h, and its
           MP table is built by then (IOAPIC_POST_TRIGGER_AMI). */
        void *ioapic = device_add_params(&ioapic_validated_up_device,
                                         (void *) (IOAPIC_TOPOLOGY_UP_APIC_DEFAULT | IOAPIC_POST_TRIGGER_AMI));

        ioapic_set_legacy_irq_routing(ioapic, &s2dge_irq_routing);
    }
    device_add(&w83781d_device);    /* fans: CPU1, CPU2, Thermal Control; temperatures: unused, CPU1, CPU2? */
    hwm_values.fans[1]         = 0; /* no CPU2 fan */
    hwm_values.temperatures[0] = 0; /* unused */
    hwm_values.temperatures[2] = 0; /* CPU2? */
}

int
machine_at_s2dg2_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/s2dg2/s2dg2.rom",
                           0x000c0000, 262144, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_s2dg_common_init(model);

    return ret;
}

int
machine_at_s2dge_init(const machine_t *model)
{
    int         ret;
    const char *fn;

    if (!device_available(model->device))
        return 0;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear(fn, 0x000c0000, 262144, 0);
    device_context_restore();

    if (bios_only || !ret)
        return ret;

    machine_at_s2dg_common_init(model);

    return ret;
}

typedef struct m21a_cpld_t {
    uint8_t  regs[16];
    uint8_t  pcf_regs[4];
    uint8_t  lm80_regs[64];
    uint8_t  lm80_reg;
    uint8_t  lm80_addr_phase;
    uint8_t  eeprom[8192];
    uint16_t eeprom_addr;
    uint8_t  eeprom_tx_read;
    uint8_t  eeprom_tx_writes;
    uint8_t  eeprom_dirty;
    uint8_t  spd_addr;
} m21a_cpld_t;

static const uint8_t m21a_pcf_addrs[4] = { 0x20, 0x24, 0x25, 0x27 };

static int
m21a_pcf_index(uint8_t addr)
{
    for (int i = 0; i < 4; i++) {
        if (m21a_pcf_addrs[i] == addr)
            return i;
    }
    return -1;
}

static uint8_t
m21a_pcf_start(UNUSED(void *bus), UNUSED(uint8_t addr), UNUSED(uint8_t read), UNUSED(void *priv))
{
    return 1;
}

static uint8_t
m21a_pcf_read(UNUSED(void *bus), uint8_t addr, void *priv)
{
    const m21a_cpld_t *dev = (const m21a_cpld_t *) priv;
    const int          idx = m21a_pcf_index(addr);

    if (idx < 0)
        return 0xff;

    /* PCF8574 @ 0x24 (0x49): bits 3:0 are external fuse-fault inputs (0 = Fuse Good,
       1 = Fuse Bad), which stay pulled low even when configured as inputs (0xFF). */
    if (idx == 1)
        return dev->pcf_regs[idx] & 0xf0;

    return dev->pcf_regs[idx];
}

static uint8_t
m21a_pcf_write(UNUSED(void *bus), uint8_t addr, uint8_t data, void *priv)
{
    m21a_cpld_t *dev = (m21a_cpld_t *) priv;
    const int    idx = m21a_pcf_index(addr);

    if (idx >= 0)
        dev->pcf_regs[idx] = data;

    return 1;
}

static uint8_t
m21a_lm80_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    m21a_cpld_t *dev = (m21a_cpld_t *) priv;

    if (!read)
        dev->lm80_addr_phase = 1;

    return 1;
}

static uint8_t
m21a_lm80_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    m21a_cpld_t  *dev = (m21a_cpld_t *) priv;
    const uint8_t ret = dev->lm80_regs[dev->lm80_reg & 0x3f];

    dev->lm80_reg = (dev->lm80_reg + 1) & 0x3f;
    return ret;
}

static uint8_t
m21a_lm80_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    m21a_cpld_t *dev = (m21a_cpld_t *) priv;

    if (dev->lm80_addr_phase) {
        dev->lm80_reg        = data & 0x3f;
        dev->lm80_addr_phase = 0;
    } else {
        const uint8_t reg = dev->lm80_reg & 0x3f;

        /* Interrupt Status 1/2 (0x01-0x02) and Value RAM (0x20-0x29) are read-only. */
        if ((reg != 0x01) && (reg != 0x02) && ((reg < 0x20) || (reg > 0x29)))
            dev->lm80_regs[reg] = data;
        dev->lm80_reg = (dev->lm80_reg + 1) & 0x3f;
    }

    return 1;
}

static void
m21a_lm80_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    m21a_cpld_t *dev = (m21a_cpld_t *) priv;

    dev->lm80_addr_phase = 0;
}

static uint8_t
m21a_eeprom_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    m21a_cpld_t *dev = (m21a_cpld_t *) priv;

    dev->eeprom_tx_read   = read;
    dev->eeprom_tx_writes = 0;

    return 1;
}

static uint8_t
m21a_eeprom_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    m21a_cpld_t *dev = (m21a_cpld_t *) priv;

    /* SMBus Read Byte Data (read=1 with 1-byte offset write) targets DIMM0 SPD. */
    if (dev->eeprom_tx_read && (dev->eeprom_tx_writes == 1))
        return spd_modules[0] ? spd_modules[0]->data[dev->spd_addr++] : 0xff;

    /* SMBus Receive Byte (read=1 with no offset write) reads the 8 KB 24C64 NVRAM EEPROM. */
    const uint8_t ret = dev->eeprom[dev->eeprom_addr & 0x1fff];
    dev->eeprom_addr  = (dev->eeprom_addr + 1) & 0x1fff;
    return ret;
}

static uint8_t
m21a_eeprom_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t data, void *priv)
{
    m21a_cpld_t *dev = (m21a_cpld_t *) priv;

    if (dev->eeprom_tx_read) {
        dev->spd_addr = data;
        dev->eeprom_tx_writes++;
        return 1;
    }

    if (dev->eeprom_tx_writes == 0)
        dev->eeprom_addr = (uint16_t) data << 8;
    else if (dev->eeprom_tx_writes == 1)
        dev->eeprom_addr = (dev->eeprom_addr & 0xff00) | data;
    else {
        dev->eeprom[dev->eeprom_addr & 0x1fff] = data;
        dev->eeprom_addr                       = (dev->eeprom_addr + 1) & 0x1fff;
        dev->eeprom_dirty                      = 1;
    }
    dev->eeprom_tx_writes++;
    return 1;
}

static void
m21a_eeprom_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    m21a_cpld_t *dev = (m21a_cpld_t *) priv;

    dev->eeprom_tx_read   = 0;
    dev->eeprom_tx_writes = 0;
}

static const int m21a_irq_map[8] = { 3, 4, 9, 10, 11, 12, 14, 15 };

static int
m21a_decode_irq(uint8_t nibble)
{
    return (nibble & 0x08) ? m21a_irq_map[nibble & 0x07] : PCI_IRQ_DISABLED;
}

static uint8_t
m21a_cpld_read(uint16_t port, void *priv)
{
    const m21a_cpld_t *dev = (const m21a_cpld_t *) priv;

    return dev->regs[port & 0x0f];
}

static void
m21a_cpld_write(uint16_t port, uint8_t val, void *priv)
{
    m21a_cpld_t  *dev = (m21a_cpld_t *) priv;
    const uint8_t reg = port & 0x0f;

    dev->regs[reg] = val;

    switch (reg) {
        case 0x0b: /* 0x04AB: Secondary PCI bus Links 5 (high nibble) & 6 (low nibble) */
            pci_set_irq_routing(5, m21a_decode_irq((val >> 4) & 0x0f));
            pci_set_irq_routing(6, m21a_decode_irq(val & 0x0f));
            break;

        case 0x0f: /* 0x04AF: Secondary PCI bus Links 7 (high nibble) & 8 (low nibble) */
            pci_set_irq_routing(7, m21a_decode_irq((val >> 4) & 0x0f));
            pci_set_irq_routing(8, m21a_decode_irq(val & 0x0f));
            break;

        default:
            break;
    }
}

static void
m21a_cpld_reset(void *priv)
{
    m21a_cpld_t *dev = (m21a_cpld_t *) priv;

    /* Preserve 0x04A0 across CF9 soft resets: POST compares its upper nibble
       against the configured CPU multiplier and issues a CF9 reset after
       updating it. */
    dev->regs[0x07] = 0xff;
    dev->regs[0x09] = 0x00;
    dev->regs[0x0b] = 0x00;
    dev->regs[0x0f] = 0x00;

    memset(dev->pcf_regs, 0xff, sizeof(dev->pcf_regs));
    dev->pcf_regs[1] = 0xf0; /* 0x24: bits 3:0 = 0 (all fuses good) */

    memset(dev->lm80_regs, 0x00, sizeof(dev->lm80_regs));
    dev->lm80_regs[0x00] = 0x01; /* Configuration: Start */
    dev->lm80_regs[0x02] = 0x02; /* Interrupt Status 2: BTI# (bit 1) active-low = 1 (normal temp) */
    dev->lm80_regs[0x05] = 0x14; /* Fan Divisor */
    for (int i = 0x20; i <= 0x26; i++)
        dev->lm80_regs[i] = 0x80; /* Nominal voltage readings */
    dev->lm80_regs[0x27] = 0x1e;  /* Temperature: 30 C */
    dev->lm80_regs[0x28] = 0x80;  /* Fan 1 */
    dev->lm80_regs[0x29] = 0x80;  /* Fan 2 */
    dev->lm80_reg         = 0x00;
    dev->lm80_addr_phase  = 0;
    dev->eeprom_addr      = 0x0000;
    dev->eeprom_tx_read   = 0;
    dev->eeprom_tx_writes = 0;
    dev->spd_addr         = 0x00;

    for (int pirq = 5; pirq <= 8; pirq++) {
        pci_set_irq_routing(pirq, PCI_IRQ_DISABLED);
        pci_set_irq_level(pirq, 1);
    }
}

static void *
m21a_cpld_init(UNUSED(const device_t *info))
{
    m21a_cpld_t *dev = (m21a_cpld_t *) calloc(1, sizeof(m21a_cpld_t));

    memset(dev->regs, 0xff, sizeof(dev->regs));
    /* Upper nibble 0xF0 is not in the BIOS multiplier table, so a fresh power-on
       always triggers the BIOS's intended 0x0CF9 reset after loading A!10 CMOS
       defaults; that hard reset re-runs F000:70E0 to set CMOS 0x55 bit 0 (ECC
       present) before POST A2, preventing a first-boot "RAM Parity Error". */
    dev->regs[0x00] = 0xf0;

    FILE *fp = nvr_fopen("acerm21a_eeprom.bin", "rb");
    if (fp != NULL) {
        if (fread(dev->eeprom, 1, sizeof(dev->eeprom), fp) != sizeof(dev->eeprom))
            memset(dev->eeprom, 0x00, sizeof(dev->eeprom));
        fclose(fp);
    }

    m21a_cpld_reset(dev);

    io_sethandler(0x04a0, 0x0010,
                  m21a_cpld_read, NULL, NULL,
                  m21a_cpld_write, NULL, NULL, dev);

    for (int i = 0; i < 4; i++)
        i2c_sethandler(i2c_smbus, m21a_pcf_addrs[i], 1,
                       m21a_pcf_start, m21a_pcf_read, m21a_pcf_write, NULL, dev);

    i2c_sethandler(i2c_smbus, 0x2d, 1,
                   m21a_lm80_start, m21a_lm80_read, m21a_lm80_write, m21a_lm80_stop, dev);

    /* Registered before spd_register() so 0x50 serves both 16-bit 24C64 NVRAM
       EEPROM (SMBus Write Byte/Word + Receive Byte) and DIMM0 SPD (Read Byte Data). */
    i2c_sethandler(i2c_smbus, 0x50, 1,
                   m21a_eeprom_start, m21a_eeprom_read, m21a_eeprom_write, m21a_eeprom_stop, dev);

    return dev;
}

static void
m21a_cpld_close(void *priv)
{
    m21a_cpld_t *dev = (m21a_cpld_t *) priv;

    if (dev->eeprom_dirty) {
        FILE *fp = nvr_fopen("acerm21a_eeprom.bin", "wb");
        if (fp != NULL) {
            fwrite(dev->eeprom, 1, sizeof(dev->eeprom), fp);
            fclose(fp);
        }
    }

    i2c_removehandler(i2c_smbus, 0x50, 1,
                      m21a_eeprom_start, m21a_eeprom_read, m21a_eeprom_write, m21a_eeprom_stop, dev);

    i2c_removehandler(i2c_smbus, 0x2d, 1,
                      m21a_lm80_start, m21a_lm80_read, m21a_lm80_write, m21a_lm80_stop, dev);

    for (int i = 0; i < 4; i++)
        i2c_removehandler(i2c_smbus, m21a_pcf_addrs[i], 1,
                          m21a_pcf_start, m21a_pcf_read, m21a_pcf_write, NULL, dev);

    io_removehandler(0x04a0, 0x0010,
                     m21a_cpld_read, NULL, NULL,
                     m21a_cpld_write, NULL, NULL, dev);

    free(dev);
}

static const device_t m21a_cpld_device = {
    .name          = "Acer M21A Board CPLD",
    .internal_name = "m21a_cpld",
    .flags         = 0,
    .local         = 0,
    .init          = m21a_cpld_init,
    .close         = m21a_cpld_close,
    .reset         = m21a_cpld_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

static const device_config_t acerm21a_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "acerm21a_r01c8",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "Acer BIOS V3.1 - Revision R01-C4",
                .internal_name = "acerm21a_r01c4",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 524288,
                .files         = { "roms/machines/m21a/M21a_r1c4.bin", "" }
            },
            {
                .name          = "Acer BIOS V3.1 - Revision R01-C8",
                .internal_name = "acerm21a_r01c8",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 524288,
                .files         = { "roms/machines/m21a/B901c8.bin", "" }
            },
            {
                .name          = "Acer BIOS V3.1 - Revision R1.07 (AOpen DX2G Plus)",
                .internal_name = "dx2gp_r107",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 524288,
                .files         = { "roms/machines/m21a/dx2gr107.bin", "" }
            },
            { .files_no = 0 }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t acerm21a_device = {
    .name          = "Acer M21A",
    .internal_name = "acerm21a",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = acerm21a_config
};

int
machine_at_acerm21a_init(const machine_t *model)
{
    int         ret = 0;
    const char *fn;
    uint8_t     bus_index;

    if (!device_available(model->device))
        return 0;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear(fn, 0x00080000, 524288, 0);
    device_context_restore();

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x01, PCI_CARD_AGPBRIDGE,   3, 2, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 0, 0, 0, 4);
    pci_register_slot(0x0C, PCI_CARD_NORMAL,      1, 2, 3, 4); /* PCI Slot 1 */
    pci_register_slot(0x0D, PCI_CARD_NORMAL,      2, 3, 4, 1); /* PCI Slot 2 */
    pci_register_slot(0x0E, PCI_CARD_NORMAL,      3, 4, 1, 2); /* PCI Slot 3 */
    pci_register_slot(0x0F, PCI_CARD_BRIDGE,      1, 2, 3, 4); /* Intel 21152 PCI-to-PCI Bridge */
    pci_register_slot(0x10, PCI_CARD_NETWORK,     4, 0, 0, 0); /* Intel SB82558B Onboard LAN */

    device_add(&i440gx_device);
    device_add(&piix4e_device);

    /* Secondary PCI bus behind Intel 21152 (Bus 2): Slots 4-6 and Adaptec AIC-7896. */
    bus_index = pci_bridge_get_bus_index(device_add(&dec21152_device));
    pci_register_bus_slot(bus_index, 0x04, PCI_CARD_NORMAL, 5, 6, 7, 8); /* PCI Slot 4 */
    pci_register_bus_slot(bus_index, 0x05, PCI_CARD_NORMAL, 6, 7, 8, 5); /* PCI Slot 5 */
    pci_register_bus_slot(bus_index, 0x06, PCI_CARD_NORMAL, 7, 8, 5, 6); /* PCI Slot 6 */
    pci_register_bus_slot(bus_index, 0x09, PCI_CARD_SCSI,   8, 8, 0, 0); /* Adaptec AIC-7896 */

    device_add(&m21a_cpld_device);
    device_add_params(&w83977_device, (void *) (W83977TF | W83977_3F0 | W83977_AMI | W83977_NO_NVR));
    device_add_params(&winbond_flash_w29c040_device, (void *) SST_FORCE_128);
    spd_register(SPD_TYPE_SDRAM, 0xF, 512);

    if ((net_cards_conf[0].device_num == NET_INTERNAL) && machine_get_net_device(machine))
        device_add(machine_get_net_device(machine));

    if ((scsi_card_current[0] == SCSI_CARD_INTERNAL) && machine_get_scsi_device(machine))
        device_add(machine_get_scsi_device(machine));

    {
        /* Primary PCI bus PIRQ A-D -> INTIN 16-19; secondary PCI bus Links 5-8 -> INTIN 20-23. */
        static const ioapic_legacy_irq_routing_t acerm21a_irq_routing = {
            .irq_to_intin  = IOAPIC_LEGACY_IRQ_ROUTE_ISA,
            .pirq_to_intin = IOAPIC_PIRQ_ROUTE_82093AA_8
        };
        void *ioapic = device_add_params(&ioapic_validated_up_device,
                                         (void *) (IOAPIC_TOPOLOGY_UP_APIC_DEFAULT | IOAPIC_POST_TRIGGER_ACER));

        ioapic_set_legacy_irq_routing(ioapic, &acerm21a_irq_routing);
    }

    return ret;
}
