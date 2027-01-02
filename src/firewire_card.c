/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          PCI IEEE 1394 (FireWire) OHCI host controller cards:
 *          - Texas Instruments TSB12LV22 (onboard for ASUS P2B-AE / Sony VAIO PCV-R6x)
 *          - Texas Instruments TSB12LV26 (OHCI 1.1, PCI add-in card)
 *          - VIA VT6306 (OHCI 1.1, PCI add-in card)
 *
 *          Written from:
 *          - 1394 Open Host Controller Interface Specification, Release 1.1,
 *            January 6, 2000 ("OHCI 1.1"), Annex A.
 *
 * Authors: Cacodemon345
 *
 *          Copyright 2027 Cacodemon345.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/firewire.h>
#include <86box/plat_unused.h>

enum {
    FW_CHIP_TSB12LV22 = 1,
    FW_CHIP_TSB12LV26 = 2,
    FW_CHIP_VT6306    = 3
};

typedef struct fw_pci_chip_t {
    uint16_t vendor;
    uint16_t device;
    uint8_t  rev;
    uint32_t ohci_version;
    uint32_t ohci_vendor_id;
    uint32_t guid_hi;
    uint32_t guid_lo;
    uint32_t phy_oui;
    uint32_t phy_product_id;
    uint8_t  num_ports;
    uint8_t  pci_add_type;
} fw_pci_chip_t;

static const fw_pci_chip_t fw_chip_tsb12lv22 = {
    .vendor         = 0x104C,
    .device         = 0x8009,
    .rev            = 0x02,
    .ohci_version   = 0x00010000u, /* OHCI 1.0 */
    .ohci_vendor_id = 0x00080028u, /* TI OUI */
    .guid_hi        = 0x08002801u,
    .guid_lo        = 0x00122200u,
    .phy_oui        = 0x080028u,
    .phy_product_id = 0x423101u,   /* TSB41LV03/02 */
    .num_ports      = 2,
    .pci_add_type   = PCI_ADD_FIREWIRE
};

static const fw_pci_chip_t fw_chip_tsb12lv26 = {
    .vendor         = 0x104C,
    .device         = 0x8020,
    .rev            = 0x00,
    .ohci_version   = 0x00010010u, /* OHCI 1.1 */
    .ohci_vendor_id = 0x00080028u, /* TI OUI */
    .guid_hi        = 0x08002802u,
    .guid_lo        = 0x00122600u,
    .phy_oui        = 0x080028u,
    .phy_product_id = 0x423103u,   /* TSB41AB3 */
    .num_ports      = 3,
    .pci_add_type   = PCI_ADD_NORMAL
};

static const fw_pci_chip_t fw_chip_vt6306 = {
    .vendor         = 0x1106,
    .device         = 0x3044,
    .rev            = 0x46,
    .ohci_version   = 0x00010010u, /* OHCI 1.1 */
    .ohci_vendor_id = 0x00004063u, /* VIA OUI */
    .guid_hi        = 0x00406301u,
    .guid_lo        = 0x00630600u,
    .phy_oui        = 0x004063u,
    .phy_product_id = 0x006306u,
    .num_ports      = 3,
    .pci_add_type   = PCI_ADD_NORMAL
};

typedef struct fw_pci_t {
    fw_ohci_t           *hc;
    const fw_pci_chip_t *chip;
    uint8_t              conf[256];
    uint8_t              slot;
    uint8_t              irq_state;
    uint8_t              int_level;
    uint8_t              inta;
} fw_pci_t;

static void
fw_pci_update_irq(fw_pci_t *dev)
{
    uint8_t pm_state = dev->conf[0x48] & 0x03u;
    uint8_t level    = dev->int_level && (dev->conf[0x04] & 0x02u) && (pm_state == 0);

    if (level == dev->inta)
        return;

    dev->inta = level;
    if (level)
        pci_set_irq(dev->slot, PCI_INTA, &dev->irq_state);
    else
        pci_clear_irq(dev->slot, PCI_INTA, &dev->irq_state);
}

static void
fw_pci_irq_cb(void *priv, int level)
{
    fw_pci_t *dev = (fw_pci_t *) priv;
    dev->int_level = (uint8_t) (!!level);
    fw_pci_update_irq(dev);
}

static void
fw_pci_update_bar(fw_pci_t *dev)
{
    uint32_t bar0 = ((uint32_t) dev->conf[0x13] << 24) |
                    ((uint32_t) dev->conf[0x12] << 16) |
                    ((uint32_t) dev->conf[0x11] << 8) |
                    (dev->conf[0x10] & 0xF8u);

    fw_ohci_update_mem_mapping(dev->hc, bar0, (dev->conf[0x04] & 0x02u) != 0);
    fw_ohci_set_bus_master(dev->hc, (dev->conf[0x04] & 0x04u) != 0);
    fw_pci_update_irq(dev);
}

static void
fw_pci_conf_reset(fw_pci_t *dev)
{
    const fw_pci_chip_t *c = dev->chip;

    memset(dev->conf, 0, sizeof(dev->conf));
    dev->conf[0x00] = (uint8_t) c->vendor;
    dev->conf[0x01] = (uint8_t) (c->vendor >> 8);
    dev->conf[0x02] = (uint8_t) c->device;
    dev->conf[0x03] = (uint8_t) (c->device >> 8);
    dev->conf[0x06] = 0x10; /* Capabilities List (OHCI 1.1 Table A-2) */
    dev->conf[0x07] = 0x02; /* DEVSEL# medium */
    dev->conf[0x08] = c->rev;
    dev->conf[0x09] = 0x10; /* ProgIf: OHCI (Table A-3) */
    dev->conf[0x0A] = 0x00; /* SubClass: IEEE 1394 */
    dev->conf[0x0B] = 0x0C; /* BaseClass: Serial Bus */
    dev->conf[0x2C] = dev->conf[0x00];
    dev->conf[0x2D] = dev->conf[0x01];
    dev->conf[0x2E] = dev->conf[0x02];
    dev->conf[0x2F] = dev->conf[0x03];
    dev->conf[0x34] = 0x44; /* CAP_PTR -> PCI PM 1.1 */
    dev->conf[0x3D] = 0x01; /* INTA# */
    /* PCI Power Management 1.1 capability at 0x44 (OHCI 1.1 sA.3.8). */
    dev->conf[0x44] = 0x01; /* Capability ID: Power Management */
    dev->conf[0x45] = 0x00; /* Next Item Pointer */
    dev->conf[0x46] = 0x02; /* PMC: Version 1.1 */
    dev->conf[0x47] = 0x00;
}

static uint8_t
fw_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    const fw_pci_t *dev = (const fw_pci_t *) priv;

    if (addr < 0 || addr >= 256)
        return 0xFF;

    return dev->conf[addr];
}

static void
fw_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    fw_pci_t *dev = (fw_pci_t *) priv;

    if (addr < 0 || addr >= 256)
        return;

    switch (addr) {
        case 0x04:
            dev->conf[0x04] = val & 0x46u; /* Memory Space, Bus Master, Parity Error Response */
            fw_pci_update_bar(dev);
            break;
        case 0x0C:
        case 0x0D:
        case 0x3C:
            dev->conf[addr] = val;
            break;
        case 0x10:
            /* 2 KB non-prefetchable 32-bit BAR0 (OHCI 1.1 Table A-4). */
            dev->conf[0x10] = 0x00;
            break;
        case 0x11:
            dev->conf[0x11] = val & 0xF8u;
            fw_pci_update_bar(dev);
            break;
        case 0x12:
        case 0x13:
            dev->conf[addr] = val;
            fw_pci_update_bar(dev);
            break;
        case 0x40:
            /* PCI_HCI_Control bit 0: PCI_Global_Swap (OHCI 1.1 Table A-6). */
            dev->conf[0x40] = val & 0x01u;
            fw_ohci_set_global_swap(dev->hc, val & 0x01u);
            break;
        case 0x48: {
            /* PMCSR low byte: PowerState [1:0] (OHCI 1.1 Table A-10 & sA.4.1). */
            uint8_t old_ps  = dev->conf[0x48] & 0x03u;
            uint8_t new_ps  = val & 0x03u;
            dev->conf[0x48] = new_ps;
            if (old_ps == 3 && new_ps == 0) {
                /* D3hot -> D0 transition triggers internal reset preserving GUID. */
                fw_ohci_soft_reset(dev->hc);
            }
            fw_pci_update_irq(dev);
            break;
        }
        case 0x49:
            /* PMCSR high byte: PME_EN (bit 0) and PME_STS (bit 7, W1C). */
            dev->conf[0x49] = (uint8_t) ((dev->conf[0x49] & 0x80u) & ~(val & 0x80u));
            dev->conf[0x49] |= (val & 0x01u);
            break;
        default:
            break;
    }
}

static void
fw_pci_reset(void *priv)
{
    fw_pci_t *dev = (fw_pci_t *) priv;

    fw_pci_conf_reset(dev);
    dev->int_level = 0;
    dev->inta      = 0;
    if (dev->hc != NULL) {
        fw_ohci_update_mem_mapping(dev->hc, 0, 0);
        fw_ohci_set_bus_master(dev->hc, 0);
        fw_ohci_set_global_swap(dev->hc, 0);
        fw_ohci_hard_reset(dev->hc);
    }
}

static const fw_pci_chip_t *
fw_chip_for_local(uint32_t local)
{
    switch (local) {
        case FW_CHIP_TSB12LV22:
            return &fw_chip_tsb12lv22;
        case FW_CHIP_TSB12LV26:
            return &fw_chip_tsb12lv26;
        case FW_CHIP_VT6306:
        default:
            return &fw_chip_vt6306;
    }
}

static void *
fw_pci_init(const device_t *info)
{
    fw_pci_t *dev = (fw_pci_t *) calloc(1, sizeof(fw_pci_t));
    if (dev == NULL)
        return NULL;

    dev->chip = fw_chip_for_local(info->local);
    dev->hc   = fw_ohci_create(dev->chip->ohci_version,
                               dev->chip->ohci_vendor_id,
                               dev->chip->guid_hi,
                               dev->chip->guid_lo,
                               dev->chip->num_ports);
    if (dev->hc == NULL) {
        free(dev);
        return NULL;
    }

    fw_ohci_set_phy_vendor(dev->hc, dev->chip->phy_oui, dev->chip->phy_product_id);
    fw_ohci_set_irq_handler(dev->hc, fw_pci_irq_cb, dev);
    fw_pci_conf_reset(dev);

    pci_add_card(dev->chip->pci_add_type, fw_pci_read, fw_pci_write, dev, &dev->slot);
    return dev;
}

static void
fw_pci_close(void *priv)
{
    fw_pci_t *dev = (fw_pci_t *) priv;
    if (dev == NULL)
        return;

    if (dev->hc != NULL)
        fw_ohci_destroy(dev->hc);
    free(dev);
}

const device_t fw_ti_tsb12lv22_onboard_device = {
    .name          = "TI TSB12LV22 IEEE 1394 OHCI (Onboard)",
    .internal_name = "ti_tsb12lv22_onboard",
    .flags         = DEVICE_PCI | DEVICE_ONBOARD,
    .local         = FW_CHIP_TSB12LV22,
    .init          = fw_pci_init,
    .close         = fw_pci_close,
    .reset         = fw_pci_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fw_ti_tsb12lv26_device = {
    .name          = "Texas Instruments TSB12LV26",
    .internal_name = "ti_tsb12lv26",
    .flags         = DEVICE_PCI,
    .local         = FW_CHIP_TSB12LV26,
    .init          = fw_pci_init,
    .close         = fw_pci_close,
    .reset         = fw_pci_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t fw_via_vt6306_device = {
    .name          = "VIA VT6306",
    .internal_name = "via_vt6306",
    .flags         = DEVICE_PCI,
    .local         = FW_CHIP_VT6306,
    .init          = fw_pci_init,
    .close         = fw_pci_close,
    .reset         = fw_pci_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

/* Card registry (mirrors usb_card.c). */
static const device_t *const firewire_card_devices[] = {
    &device_none,
    &fw_ti_tsb12lv26_device,
    &fw_via_vt6306_device,
    NULL
};

int firewire_card_type    = 0;
int firewire_card_pending = -1;

int
firewire_card_get_ndev(void)
{
    return (int) (sizeof(firewire_card_devices) / sizeof(firewire_card_devices[0])) - 1;
}

const device_t *
firewire_card_get_device(int card)
{
    return firewire_card_devices[card];
}

const char *
firewire_card_get_internal_name(int card)
{
    return device_get_internal_name(firewire_card_devices[card]);
}

int
firewire_card_get_from_internal_name(const char *s)
{
    for (int c = 0; firewire_card_devices[c] != NULL; c++) {
        if (!strcmp(firewire_card_devices[c]->internal_name, s))
            return c;
    }
    return 0;
}

int
firewire_card_has_bus(int mch)
{
    int card = (firewire_card_pending >= 0) ? firewire_card_pending : firewire_card_type;

    return (card > 0) && (card < firewire_card_get_ndev()) &&
           device_is_valid(firewire_card_devices[card], mch);
}

void
firewire_card_reset(void)
{
    if (firewire_card_type > 0 && firewire_card_type < firewire_card_get_ndev())
        device_add(firewire_card_devices[firewire_card_type]);
}
