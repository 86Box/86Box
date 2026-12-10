/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NEC PC-9801BX4 internal PCI bus: host bridge.
 *
 *          The BX4 has no PCI slots, but its firmware carries a PCI BIOS
 *          (logical flash bank 0, shown at D8000h by port 063Ch, see
 *          vid_pc98.c) that accesses configuration space through mechanism
 *          #1 at CF8h/CFCh and serves INT AH=B1h, the NEC AH=CCh functions
 *          and a BIOS32 service directory.  POST itself makes no
 *          configuration cycles; the bus is there for the PCI BIOS clients
 *          (DOS and Windows display drivers) and the onboard GD5430, which is
 *          its only other device.
 *
 *          NEC never documented the BX4's bridge.  The IDs are those of
 *          NEC's "PCI to 486-like bus bridge" (1033h:0001h), the device
 *          NP2kai also reports for the PC-9821 PCI-to-C-Bus bridge; the
 *          class is host bridge.  Device-specific registers 40h-FFh are kept
 *          as plain read/write storage, because nothing in the BX4 firmware
 *          is known to depend on them.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/pci.h>
#include <86box/chipset.h>
#include <86box/plat_unused.h>

#define BX4_PCI_VENDOR_NEC 0x1033
#define BX4_PCI_DEVICE_ID  0x0001

typedef struct nec_bx4_pci_t {
    uint8_t slot;
    uint8_t regs[256];
} nec_bx4_pci_t;

static uint8_t
nec_bx4_pci_read(int func, int addr, UNUSED(int len), void *priv)
{
    const nec_bx4_pci_t *dev = (const nec_bx4_pci_t *) priv;

    if (func != 0)
        return 0xff;

    return dev->regs[addr & 0xff];
}

static void
nec_bx4_pci_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    nec_bx4_pci_t *dev = (nec_bx4_pci_t *) priv;

    if (func != 0)
        return;

    addr &= 0xff;
    switch (addr) {
        case PCI_REG_COMMAND_L:
            /* Memory and I/O decode are always on; bus master and the rest
               of the low byte are writable. */
            dev->regs[addr] = (val & 0x4c) | 0x06;
            break;
        case PCI_REG_COMMAND_H:
            dev->regs[addr] = val & 0x01;
            break;
        case PCI_REG_STATUS_H:
            /* Error bits are write-one-to-clear. */
            dev->regs[addr] &= ~(val & 0xf8);
            break;
        case PCI_REG_LATENCY_TIMER:
            dev->regs[addr] = val;
            break;
        default:
            if (addr >= 0x40)
                dev->regs[addr] = val;
            break;
    }
}

static void
nec_bx4_pci_reset(void *priv)
{
    nec_bx4_pci_t *dev = (nec_bx4_pci_t *) priv;

    memset(dev->regs, 0x00, sizeof(dev->regs));
    dev->regs[PCI_REG_VENDOR_ID_L] = BX4_PCI_VENDOR_NEC & 0xff;
    dev->regs[PCI_REG_VENDOR_ID_H] = BX4_PCI_VENDOR_NEC >> 8;
    dev->regs[PCI_REG_DEVICE_ID_L] = BX4_PCI_DEVICE_ID & 0xff;
    dev->regs[PCI_REG_DEVICE_ID_H] = BX4_PCI_DEVICE_ID >> 8;
    dev->regs[PCI_REG_COMMAND_L]   = 0x06;
    dev->regs[PCI_REG_STATUS_H]    = PCI_DEVSEL_MEDIUM;
    dev->regs[PCI_REG_REVISION]    = 0x01;
    dev->regs[PCI_REG_SUBCLASS]    = 0x00; /* host bridge */
    dev->regs[PCI_REG_CLASS]       = 0x06; /* bridge */
}

static void *
nec_bx4_pci_init(UNUSED(const device_t *info))
{
    nec_bx4_pci_t *dev = (nec_bx4_pci_t *) calloc(1, sizeof(nec_bx4_pci_t));

    pci_add_card(PCI_ADD_NORTHBRIDGE, nec_bx4_pci_read, nec_bx4_pci_write, dev, &dev->slot);
    nec_bx4_pci_reset(dev);

    return dev;
}

static void
nec_bx4_pci_close(void *priv)
{
    free(priv);
}

const device_t nec_bx4_pci_device = {
    .name          = "NEC PC-9801BX4 PCI host bridge",
    .internal_name = "nec_bx4_pci",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = nec_bx4_pci_init,
    .close         = nec_bx4_pci_close,
    .reset         = nec_bx4_pci_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
