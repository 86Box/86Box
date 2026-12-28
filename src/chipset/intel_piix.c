/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          Emulation of the Intel PIIX, PIIX3, PIIX4, PIIX4E, and SMSC
 *          SLC90E66 (Victory66) Xcelerators.
 *
 *          PRD format :
 *              word 0 - base address
 *              word 1 - bits 1-15 = byte count, bit 31 = end of transfer
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2016-2020 Miran Grca.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/dma.h>
#include <86box/io.h>
#include <86box/device.h>
#include <86box/apm.h>
#include <86box/keyboard.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/timer.h>
#include <86box/nvr.h>
#include <86box/acpi.h>
#include <86box/ddma.h>
#include <86box/pci.h>
#include <86box/pic.h>
#include <86box/pit.h>
#include <86box/nmi.h>
#include <86box/plat.h>
#include <86box/port_92.h>
#include <86box/scsi_device.h>
#include <86box/hdc.h>
#include <86box/hdc_ide.h>
#include <86box/hdc_ide_sff8038i.h>
#include <86box/usb.h>
#include <86box/lpt.h>
#include <86box/machine.h>
#include <86box/smbus.h>
#include <86box/chipset.h>
#include <86box/flash.h>

typedef struct piix_io_trap_t {
    struct _piix_ *dev;
    void          *trap;
    uint8_t        dev_id;
    uint32_t      *sts_reg, *en_reg, sts_mask, en_mask;
} piix_io_trap_t;

typedef struct _piix_ {
    uint8_t        rev;
    uint8_t        type;
    uint8_t        func_shift;
    uint8_t        max_func;
    uint8_t        pci_slot;
    uint8_t        no_mirq0;
    uint8_t        no_usb;
    uint8_t        regs[4][256];
    uint16_t       func0_id;
    uint16_t       nvr_io_base;
    uint16_t       acpi_io_base;
    uint16_t       irq_state;
    uint8_t        usb_irq_level;
    uint8_t        usb_irq_state;
    uint8_t        usb_smi_level; /* legacy USB event sources last seen */
    uint8_t        usb_a20;       /* LEGSUP A20GATE pass-through position */
    double         fast_off_period;
    sff8038i_t    *bm[2];
    smbus_piix4_t *smbus;
    apm_t         *apm;
    nvr_t         *nvr;
    ddma_t        *ddma;
    usb_t         *usb;
    acpi_t        *acpi;
    piix_io_trap_t io_traps[26];
    port_92_t     *port_92;
    pc_timer_t     fast_off_timer;
    /* MPIIX (type PIIX_TYPE_MPIIX) only; its registers are regs[0]. */
    void         (*pcs_cb)(uint16_t base, uint16_t size, int enable, void *priv);
    void          *pcs_priv;
    void         (*smout_cb)(uint8_t val, void *priv);
    void          *smout_priv;
    void         (*suspend_cb)(int suspended); /* The embedded controller drives SRBTN#. */
    pc_timer_t     swsmi_timer;
    uint8_t        shdw_index; /* The next shadow register SHDW reads. */
    uint8_t        wake_armed; /* Suspended with every key up: the next press resumes. */
    uint8_t        resuming;   /* In the reset that ends a suspend. */
    uint8_t        suspended;  /* In suspend: SRBTN# resumes. */
    uint8_t        srbtn_wake; /* SRBTN# was asserted while suspended. */
} piix_t;

/* 82371MX: one PCI function with its own register map, sharing the PIIX
   state, entry points and device plumbing. */
#define PIIX_TYPE_MPIIX 6

#ifdef ENABLE_PIIX_LOG
int piix_do_log = ENABLE_PIIX_LOG;

static void
piix_log(const char *fmt, ...)
{
    va_list ap;

    if (piix_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define piix_log(fmt, ...)
#endif

static void
smsc_ide_irqs(piix_t *dev)
{
    int irq_line = 3;
    uint8_t irq_mode[2] = { IRQ_MODE_LEGACY, IRQ_MODE_LEGACY };

    if (dev->regs[1][0x09] & 0x01)
        irq_mode[0] = (dev->regs[0][0xe1] & 0x01) ? IRQ_MODE_PCI_IRQ_LINE : IRQ_MODE_PCI_IRQ_PIN;

    if (dev->regs[1][0x09] & 0x04)
        irq_mode[1] = (dev->regs[0][0xe1] & 0x01) ? IRQ_MODE_PCI_IRQ_LINE : IRQ_MODE_PCI_IRQ_PIN;

    switch ((dev->regs[0][0xe1] >> 1) & 0x07) {
        case 0x00:
            irq_line = 3;
            break;
        case 0x01:
            irq_line = 5;
            break;
        case 0x02:
            irq_line = 7;
            break;
        case 0x03:
            irq_line = 8;
            break;
        case 0x04:
            irq_line = 11;
            break;
        case 0x05:
            irq_line = 12;
            break;
        case 0x06:
            irq_line = 14;
            break;
        case 0x07:
            irq_line = 15;
            break;
        default:
            break;
    }

    sff_set_irq_line(dev->bm[0], irq_line);
    sff_set_irq_mode(dev->bm[0], irq_mode[0]);

    sff_set_irq_line(dev->bm[1], irq_line);
    sff_set_irq_mode(dev->bm[1], irq_mode[1]);
}

static void
piix_ide_handlers(piix_t *dev, int bus)
{
    uint16_t main;
    uint16_t side;

    if (dev->type == PIIX_TYPE_MPIIX) {
        /* One PIO-only channel (IDE board 0), decoded at the primary or the
           secondary addresses as IDETIM bit 14 selects [D]. */
        const uint16_t idetim = dev->regs[0][0x6c] | (dev->regs[0][0x6d] << 8);
        const int      sec    = !!(idetim & 0x4000);

        ide_pri_disable();
        ide_set_base(0, sec ? HDC_SECONDARY_BASE : HDC_PRIMARY_BASE);
        ide_set_side(0, sec ? HDC_SECONDARY_SIDE : HDC_PRIMARY_SIDE);
        ide_set_irq(0, sec ? HDC_SECONDARY_IRQ : HDC_PRIMARY_IRQ);
        if (idetim & 0x8000) {
            piix_log("MPIIX: IDE decode enabled, %s\n", sec ? "secondary" : "primary");
            ide_pri_enable();
        }
        return;
    }

    if (bus & 0x01) {
        piix_log("Disabling primary IDE...\n");
        ide_pri_disable();

        if (dev->type == 5) {
            if (dev->regs[1][0x09] & 0x01) {
                main = (dev->regs[1][0x11] << 8) | (dev->regs[1][0x10] & 0xf8);
                side = ((dev->regs[1][0x15] << 8) | (dev->regs[1][0x14] & 0xfc)) + 2;
            } else {
                main = 0x1f0;
                side = 0x3f6;
            }

            ide_set_base(0, main);
            ide_set_side(0, side);
        }

        if ((dev->regs[1][0x04] & 0x01) && (dev->regs[1][0x41] & 0x80)) {
            piix_log("Enabling primary IDE...\n");
            ide_pri_enable();
        }
    }

    if (bus & 0x02) {
        piix_log("Disabling secondary IDE...\n");
        ide_sec_disable();

        if (dev->type == 5) {
            if (dev->regs[1][0x09] & 0x04) {
                main = (dev->regs[1][0x19] << 8) | (dev->regs[1][0x18] & 0xf8);
                side = ((dev->regs[1][0x1d] << 8) | (dev->regs[1][0x1c] & 0xfc)) + 2;
            } else {
                main = 0x170;
                side = 0x376;
            }

            ide_set_base(1, main);
            ide_set_side(1, side);
        }

        if ((dev->regs[1][0x04] & 0x01) && (dev->regs[1][0x43] & 0x80)) {
            piix_log("Enabling secondary IDE...\n");
            ide_sec_enable();
        }
    }
}

static void
piix_ide_bm_handlers(piix_t *dev)
{
    uint16_t base = (dev->regs[1][0x20] & 0xf0) | (dev->regs[1][0x21] << 8);

    sff_bus_master_handler(dev->bm[0], (dev->regs[1][0x04] & 1), base);
    sff_bus_master_handler(dev->bm[1], (dev->regs[1][0x04] & 1), base + 8);
}

static uint8_t
kbc_alias_reg_read(UNUSED(uint16_t addr), UNUSED(void *priv))
{
    uint8_t ret = inb(0x61);

    return ret;
}

static void
kbc_alias_reg_write(UNUSED(uint16_t addr), uint8_t val, UNUSED(void *priv))
{
    outb(0x61, val);
}

static void
kbc_alias_update_io_mapping(piix_t *dev)
{
    io_removehandler(0x0063, 1, kbc_alias_reg_read, NULL, NULL, kbc_alias_reg_write, NULL, NULL, dev);
    io_removehandler(0x0065, 1, kbc_alias_reg_read, NULL, NULL, kbc_alias_reg_write, NULL, NULL, dev);
    io_removehandler(0x0067, 1, kbc_alias_reg_read, NULL, NULL, kbc_alias_reg_write, NULL, NULL, dev);

    if (dev->regs[0][0x4e] & 0x08) {
        io_sethandler(0x0063, 1, kbc_alias_reg_read, NULL, NULL, kbc_alias_reg_write, NULL, NULL, dev);
        io_sethandler(0x0065, 1, kbc_alias_reg_read, NULL, NULL, kbc_alias_reg_write, NULL, NULL, dev);
        io_sethandler(0x0067, 1, kbc_alias_reg_read, NULL, NULL, kbc_alias_reg_write, NULL, NULL, dev);
    }
}

static void
smbus_update_io_mapping(piix_t *dev)
{
    smbus_piix4_remap(dev->smbus, ((uint16_t) (dev->regs[3][0x91] << 8)) | (dev->regs[3][0x90] & 0xf0), (dev->regs[3][PCI_REG_COMMAND] & PCI_COMMAND_IO));
}

static void
nvr_update_io_mapping(piix_t *dev)
{
    if (dev->nvr_io_base != 0x0000) {
        piix_log("Removing NVR at %04X...\n", dev->nvr_io_base);
        nvr_at_handler(0, dev->nvr_io_base, dev->nvr);
        nvr_at_handler(0, dev->nvr_io_base + 0x0002, dev->nvr);
        nvr_at_handler(0, dev->nvr_io_base + 0x0004, dev->nvr);
    }

    if (dev->type == 5)
        dev->nvr_io_base = (dev->regs[0][0xd5] << 8) | (dev->regs[0][0xd4] & 0xf0);
    else
        dev->nvr_io_base = 0x70;
    piix_log("New NVR I/O base: %04X\n", dev->nvr_io_base);

    if (dev->regs[0][0xcb] & 0x01) {
        piix_log("Adding low NVR at %04X...\n", dev->nvr_io_base);
        if (dev->nvr_io_base != 0x0000) {
            nvr_at_handler(1, dev->nvr_io_base, dev->nvr);
            nvr_at_handler(1, dev->nvr_io_base + 0x0004, dev->nvr);
        }
    }
    if (dev->regs[0][0xcb] & 0x04) {
        piix_log("Adding high NVR at %04X...\n", dev->nvr_io_base + 0x0002);
        if (dev->nvr_io_base != 0x0000)
            nvr_at_handler(1, dev->nvr_io_base + 0x0002, dev->nvr);
    }
}

static void
piix_trap_io(UNUSED(const uint16_t size), UNUSED(const uint16_t port), UNUSED(const uint8_t write), UNUSED(const uint8_t val), void *priv)
{
    piix_io_trap_t *trap = (piix_io_trap_t *) priv;

    if (*(trap->en_reg) & trap->en_mask) {
        *(trap->sts_reg) |= trap->sts_mask;
        acpi_raise_smi(trap->dev->acpi, 1);
    }
}

static void
piix_trap_io_ide(uint16_t size, const uint16_t port, const uint8_t write, const uint8_t val, void *priv)
{
    const piix_io_trap_t *trap = (piix_io_trap_t *) priv;

    /* IDE traps are per drive, not per channel. */
    if (ide_drives[trap->dev_id]->selected)
        piix_trap_io(size, port, write, val, priv);
}

static void
piix_trap_update_devctl(piix_t *dev, uint8_t trap_id, uint8_t dev_id,
                        uint32_t devctl_mask, uint8_t enable,
                        uint16_t addr, uint16_t size)
{
    piix_io_trap_t *trap = &dev->io_traps[trap_id];
    enable               = (dev->acpi->regs.devctl & devctl_mask) && enable;

    /* Set up Device I/O traps dynamically. */
    if (enable && !trap->trap) {
        trap->dev      = dev;
        trap->trap     = io_trap_add((dev_id <= 3) ? piix_trap_io_ide : piix_trap_io, trap);
        trap->dev_id   = dev_id;
        trap->sts_reg  = &dev->acpi->regs.devsts;
        trap->sts_mask = 0x00010000 << dev_id;
        trap->en_reg   = &dev->acpi->regs.devctl;
        trap->en_mask  = devctl_mask;
    }

#ifdef ENABLE_PIIX_LOG
    if ((dev_id == 9) || (dev_id == 10) || (dev_id == 12) || (dev_id == 13))
        piix_log("PIIX: Mapping trap device %d to %04X-%04X (enable %d)\n", dev_id, addr, addr + size - 1, enable);
#endif

    /* Remap I/O trap. */
    io_trap_remap(trap->trap, enable, addr, size);
}

static void
piix_trap_update(void *priv)
{
    piix_t        *dev     = (piix_t *) priv;
    uint8_t        trap_id = 0;
    const uint8_t *fregs   = dev->regs[3];
    uint16_t       temp;

    piix_trap_update_devctl(dev, trap_id++, 0, 0x00000002, 1, 0x1f0, 8);
    piix_trap_update_devctl(dev, trap_id++, 0, 0x00000002, 1, 0x3f6, 1);

    piix_trap_update_devctl(dev, trap_id++, 1, 0x00000008, 1, 0x1f0, 8);
    piix_trap_update_devctl(dev, trap_id++, 1, 0x00000008, 1, 0x3f6, 1);

    piix_trap_update_devctl(dev, trap_id++, 2, 0x00000020, 1, 0x170, 8);
    piix_trap_update_devctl(dev, trap_id++, 2, 0x00000020, 1, 0x376, 1);

    piix_trap_update_devctl(dev, trap_id++, 3, 0x00000080, 1, 0x170, 8);
    piix_trap_update_devctl(dev, trap_id++, 3, 0x00000080, 1, 0x376, 1);

    piix_trap_update_devctl(dev, trap_id++, 4, 0x00000200, fregs[0x5c] & 0x08, 0x220 + (0x20 * ((fregs[0x5c] >> 5) & 0x03)), 20);
    piix_trap_update_devctl(dev, trap_id++, 4, 0x00000200, fregs[0x5c] & 0x10, 0x200, 8);
    piix_trap_update_devctl(dev, trap_id++, 4, 0x00000200, fregs[0x5c] & 0x08, 0x388, 4);
    switch (fregs[0x5d] & 0x03) {
        case 0x00:
            temp = 0x530;
            break;
        case 0x01:
            temp = 0x604;
            break;
        case 0x02:
            temp = 0xe80;
            break;
        default:
            temp = 0xf40;
            break;
    }
    piix_trap_update_devctl(dev, trap_id++, 4, 0x00000200, fregs[0x5c] & 0x80, temp, 8);
    piix_trap_update_devctl(dev, trap_id++, 4, 0x00000200, fregs[0x5c] & 0x01, 0x300 + (0x10 * ((fregs[0x5c] >> 1) & 0x03)), 4);

    piix_trap_update_devctl(dev, trap_id++, 5, 0x00000800, fregs[0x51] & 0x10, 0x370 + (0x80 * !(fregs[0x63] & 0x10)), 6);
    piix_trap_update_devctl(dev, trap_id++, 5, 0x00000800, fregs[0x51] & 0x10, 0x377 + (0x80 * !(fregs[0x63] & 0x10)), 1);

    switch (fregs[0x67] & 0x07) {
        case 0x00:
            temp = 0x3f8;
            break;
        case 0x01:
            temp = 0x2f8;
            break;
        case 0x02:
            temp = 0x220;
            break;
        case 0x03:
            temp = 0x228;
            break;
        case 0x04:
            temp = 0x238;
            break;
        case 0x05:
            temp = 0x2e8;
            break;
        case 0x06:
            temp = 0x338;
            break;
        default:
            temp = 0x3e8;
            break;
    }
    piix_trap_update_devctl(dev, trap_id++, 6, 0x00002000, fregs[0x51] & 0x40, temp, 8);

    switch (fregs[0x67] & 0x70) {
        case 0x00:
            temp = 0x3f8;
            break;
        case 0x10:
            temp = 0x2f8;
            break;
        case 0x20:
            temp = 0x220;
            break;
        case 0x30:
            temp = 0x228;
            break;
        case 0x40:
            temp = 0x238;
            break;
        case 0x50:
            temp = 0x2e8;
            break;
        case 0x60:
            temp = 0x338;
            break;
        default:
            temp = 0x3e8;
            break;
    }
    piix_trap_update_devctl(dev, trap_id++, 7, 0x00008000, fregs[0x52] & 0x01, temp, 8);

    switch (fregs[0x63] & 0x06) {
        case 0x00:
            piix_trap_update_devctl(dev, trap_id++, 8, 0x00020000, fregs[0x52] & 0x04, 0x3bc, 4);
            piix_trap_update_devctl(dev, trap_id++, 8, 0x00020000, fregs[0x52] & 0x04, 0x7bc, 3);
            break;

        case 0x02:
            piix_trap_update_devctl(dev, trap_id++, 8, 0x00020000, fregs[0x52] & 0x04, 0x378, 8);
            piix_trap_update_devctl(dev, trap_id++, 8, 0x00020000, fregs[0x52] & 0x04, 0x778, 3);
            break;

        case 0x04:
            piix_trap_update_devctl(dev, trap_id++, 8, 0x00020000, fregs[0x52] & 0x04, 0x278, 8);
            piix_trap_update_devctl(dev, trap_id++, 8, 0x00020000, fregs[0x52] & 0x04, 0x678, 3);
            break;

        default:
            piix_trap_update_devctl(dev, trap_id++, 8, 0x00020000, fregs[0x52] & 0x04, 0, 0);
            piix_trap_update_devctl(dev, trap_id++, 8, 0x00020000, fregs[0x52] & 0x04, 0, 0);
            break;
    }

    temp = fregs[0x62] & 0x0f;
    piix_trap_update_devctl(dev, trap_id++, 9, 0x00080000, fregs[0x62] & 0x20, (fregs[0x60] | (fregs[0x61] << 8)) & ~temp, temp + 1);

    temp = fregs[0x66] & 0x0f;
    piix_trap_update_devctl(dev, trap_id++, 10, 0x00200000, fregs[0x66] & 0x20, (fregs[0x64] | (fregs[0x65] << 8)) & ~temp, temp + 1);

    piix_trap_update_devctl(dev, trap_id++, 11, 0x00800000, fregs[0x5f] & 0x04, 0x3b0, 48);
    piix_trap_update_devctl(dev, trap_id++, 11, 0x00800000, fregs[0x5f] & 0x10, 0x60, 1);
    piix_trap_update_devctl(dev, trap_id++, 11, 0x00800000, fregs[0x5f] & 0x10, 0x64, 1);
    /* [A0000:BFFFF] memory trap not implemented. */

    temp = fregs[0x6a] & 0x0f;
    piix_trap_update_devctl(dev, trap_id++, 12, 0x01000000, fregs[0x6a] & 0x10, (fregs[0x68] | (fregs[0x69] << 8)) & ~temp, temp + 1);
    /* Programmable memory trap not implemented. */

    temp = fregs[0x72] & 0x0f;
    piix_trap_update_devctl(dev, trap_id++, 13, 0x02000000, fregs[0x72] & 0x10, (fregs[0x70] | (fregs[0x71] << 8)) & ~temp, temp + 1);
    /* Programmable memory trap not implemented. */
}

/*
   EXTSMI#: asserted by board logic (e.g. a Super I/O GPIO pin).  A falling edge
   latches the EXTSMI# status bit and, if SMI# is gated on, asserts SMI#.  Per the
   82371SB datasheet the SMIREQ bits are set independently of CSMIGATE, so a
   pending event fires as soon as software sets that gate.
 */
static piix_t *piix_ext = NULL;

static void
piix_irq(uint16_t num, int set, void *priv)
{
    piix_t        *dev    = (piix_t *) priv;
    uint8_t       *fregs  = dev->regs[0];
    const uint16_t rising = num & ~dev->irq_state;
    uint8_t        status;

    if (!set) {
        dev->irq_state &= ~num;
        return;
    }

    dev->irq_state |= num;
    /* SMIEN/SMIREQ bits 0-4 correspond to IRQ1, IRQ3, IRQ4, IRQ8 and IRQ12. */
    status = ((rising >> 1) & 0x01) | ((rising >> 2) & 0x06) |
             ((rising >> 5) & 0x08) | ((rising >> 8) & 0x10);
    status &= fregs[0xa2];
    fregs[0xaa] |= status;
    if (status && (fregs[0xa0] & 0x01))
        smi_raise();
}

void
piix_extsmi_raise(void)
{
    uint8_t *fregs;

    if (piix_ext == NULL)
        return;

    fregs = (uint8_t *) piix_ext->regs[0];

    /* SMIREQ (AAh) bit 6 = EXTSMI# SMI status. */
    fregs[0xaa] |= 0x40;

    /* SMICNTL (A0h) bit 0 = CSMIGATE. */
    if (fregs[0xa0] & 0x01)
        smi_raise();
}

/* The UHCI interrupt shows in LEGSUP bit 12 (USBIRQS) and reaches PIRQD
   only while LEGSUP bit 13 (USBPIRQDEN) is set (PIIX3 2.4.14, p. 59 / PDF 59;
   PIIX4 6.1.12, p. 107 / PDF 107). The line is the chip's own PIRQD input,
   not the board's slot entry for the south bridge. */
static void
piix_usb_update_irq(piix_t *dev)
{
    uint8_t *fregs = dev->regs[2];
    uint8_t  sources;
    uint8_t  smi;

    if (dev->usb_irq_level)
        fregs[0xc1] |= 0x10;
    else
        fregs[0xc1] &= ~0x10;

    if (dev->usb_irq_level && (fregs[0xc1] & 0x20))
        pci_set_iirq(PCI_INTD, &dev->usb_irq_state);
    else
        pci_clear_iirq(PCI_INTD, &dev->usb_irq_state);

    /* A legacy USB event is the USB interrupt with USBSMIEN, an enabled
       keyboard trap, or A20PTS with SMIEPTE; only a source that was not
       already pending makes a new event. On both chips the event sets its
       status bit and asserts SMI#, gated only by the SMI# gate, whether or not
       the chip's legacy USB enable bit is set, although the datasheets make
       that bit the enable: SMIEN bit 8 on the PIIX3 (2.2.19, p. 43 / PDF 43),
       GLBEN LEGACY_USB_EN on the PIIX4 (7.2.12, p. 144 / PDF 144). The Award
       BIOSes on the ECS P5VX-B (PIIX3) and ABIT AB-BF6 (PIIX4) run USB legacy
       keyboard support from this SMI, arm only LEGSUP USBSMIEN and never set
       the enable bit; the AMI BIOSes set it together with USBSMIEN and clear
       it together with USBSMIEN, so LEGSUP alone decides for both. On the
       PIIX3 the status is SMIREQ bit 8 (RLUSB), which marks an SMI caused by
       the USB legacy keyboard logic (2.2.22, p. 46 / PDF 46). No event is
       raised while an A20GATE pass-through sequence runs (UHCI 1.1 s5.2.1
       bit 5, p. 40 / PDF 46). */
    sources = uhci_legsup_event(&fregs[0xc0], dev->usb_irq_level);
    smi     = (sources & ~dev->usb_smi_level) && !(fregs[0xc0] & 0x40);
    if (dev->type == 3) {
        /* RLUSB also clears by itself once no enabled legacy source is
           pending. The datasheet only names a software write of 0 (PIIX3
           2.2.22, p. 46 / PDF 46), but the AMI SMI handlers on the Biostar
           MB-8500TUC and FIC KN-6000 never write SMIREQ on the USB path and
           end the SMI by toggling SMICNTL CSMIGATE. A sticky RLUSB would
           re-raise SMI# on every reopen of the gate (see the 0xa0 write). */
        if (smi) {
            dev->regs[0][0xab] |= 0x01;
            if (dev->regs[0][0xa0] & 0x01)
                smi_raise();
        } else if (!sources)
            dev->regs[0][0xab] &= ~0x01;
    } else if (dev->acpi != NULL) {
        /* LEGACY_USB_STS can only be cleared by clearing its child statuses
           in LEGSUP (PIIX4 7.2.10 bit 1, p. 143 / PDF 143), so it drops once
           no enabled legacy source is pending. The LEGSUP enable bits pick
           which child statuses count (6.1.12, p. 107-108 / PDF 107-108). */
        if (smi)
            dev->acpi->regs.glbsts |= 0x0002;
        else if (!sources)
            dev->acpi->regs.glbsts &= ~0x0002;
        if (smi) {
            /* With GLBCTL EOS (bit 16) clear, only the status is set; the
               SMI# follows when the handler sets EOS again while the status
               is still set (PIIX4 11.5.1, p. 262 / PDF 262). */
            if (dev->acpi->regs.glbctl & 0x00010000)
                acpi_raise_smi(dev->acpi, 1);
        }
    }
    dev->usb_smi_level = sources;
}

/* LEGSUP keyboard controller traps: a trapped cycle at 60h/64h never
   reaches the 8042, and the SMI handler stands in for it (UHCI 1.1 s5.2.2,
   p. 41 / PDF 47). */
static int
piix_usb_kbc_claim(uint16_t port, uint8_t write, uint8_t val, void *priv)
{
    piix_t  *dev   = (piix_t *) priv;
    uint8_t *fregs = dev->regs[2];
    int      trapped;

    trapped = uhci_legsup_kbc_cycle(&fregs[0xc0], &dev->usb_a20, port, write, val, 0);
    piix_usb_update_irq(dev);

    return trapped;
}

static void
piix_usb_update_kbc_claim(piix_t *dev)
{
    int armed = uhci_legsup_kbc_armed(&dev->regs[2][0xc0], 0);

    io_set_claim(0x60, armed ? piix_usb_kbc_claim : NULL, dev);
    io_set_claim(0x64, armed ? piix_usb_kbc_claim : NULL, dev);
}

static void
piix_usb_irq(void *priv, int level)
{
    piix_t *dev = (piix_t *) priv;

    dev->usb_irq_level = !!level;
    piix_usb_update_irq(dev);
}

/* The SLC90E66's OHCI interrupts on the chip's own nPIRQD, with no enable
   of its own (SMSC SLC90E66 pin description, p. 24 / PDF 24). */
static void
slc90e66_usb_irq(void *priv, int level)
{
    piix_t *dev = (piix_t *) priv;

    if (level)
        pci_set_iirq(PCI_INTD, &dev->usb_irq_state);
    else
        pci_clear_iirq(PCI_INTD, &dev->usb_irq_state);
}

/* The OHCI's SMI output is the SLC90E66's legacy USB event. A rising edge
   sets GLBSTS USB_STS (bit 1) and asserts nSMI when GLBEN USB_EN (bit 0)
   and GLBCTL EOS are both set; with EOS clear, the nSMI follows when the
   handler sets EOS (SMSC SLC90E66 7.3.10 and 7.3.12, p. 143-144 /
   PDF 143-144; 11.4.1, p. 243-244 / PDF 243-244). */
static void
slc90e66_usb_smi(void *priv, int level)
{
    piix_t *dev = (piix_t *) priv;

    if (level && !dev->usb_smi_level && (dev->acpi != NULL)) {
        dev->acpi->regs.glbsts |= 0x0002;
        if ((dev->acpi->regs.glben & 0x0001) && (dev->acpi->regs.glbctl & 0x00010000))
            acpi_raise_smi(dev->acpi, 1);
    }
    dev->usb_smi_level = !!level;
}

/*
 * Intel 82371MX Mobile PCI I/O IDE Xcelerator (MPIIX), PCI device 1 on the
 * 430MX PCIset (Intel 290525-001).
 *
 * The MPIIX is a single-function PCI device. It integrates the AT core (DMA,
 * PIC, PIT, port 61h/92h, CF9h, APM), one PIO-only IDE channel, PIRQ/MIRQ
 * steering, the forwarding ranges to the Extended I/O bus and the power
 * management/SMI block. It has no RTC and no keyboard controller, only chip
 * selects for them.
 *
 * Not modelled yet (stored and logged only): the forwarding enables decode
 * nothing positively, so the devices behind them stay reachable at their
 * fixed ports; BIOSE does not gate the flash; the local and global standby
 * timers, the hardware suspend request inputs and resume masks, the
 * clock-throttle machinery, the local traps and the peripheral access detect
 * logic.
 *
 * Suspend (CCh, SUSRSMC1) stops the CPU with memory kept; a resume is a
 * CPU and PCI reset with CCh/CDh kept, after which the BIOS finds SUS_STAT
 * set. SHDW (E0h) reads back the write-only AT registers the suspend code
 * has to save.
 */

static void
mpiix_swsmi_expire(void *priv)
{
    piix_t *dev = (piix_t *) priv;

    dev->regs[0][0xc6] |= 0x40;
    dev->regs[0][0xc8] |= 0x40; /* SWEXT_STAT */
    if ((dev->regs[0][0xc0] & 0x03) == 0x03)
        smi_raise();
}

/*
   A board device asserts SRBTN# (the 380D's embedded controller does, to report an event
   [I: the BIOS enables only this and BATLOW# of the hardware SMI inputs]). While suspended
   that resumes the system [D: 82371MX 4.8.4]; otherwise it is an SMI if C2h bit 2
   (SUSP_SMI_EN_SRBTN) and C3h bit 1 (SUSP_SMI_EN) allow it, with SUSP_STAT_SRBTN in C7h
   and SUSP_STAT in C8h [D: 3.2.50-3.2.54].
 */
void
mpiix_srbtn(void *priv)
{
    piix_t *dev = (piix_t *) priv;

    if (dev->suspended) {
        dev->srbtn_wake = 1;
        return;
    }
    if (!(dev->regs[0][0xc2] & 0x04) || !(dev->regs[0][0xc3] & 0x02))
        return;

    dev->regs[0][0xc7] |= 0x04;
    dev->regs[0][0xc8] |= 0x02;
    if ((dev->regs[0][0xc0] & 0x03) == 0x03)
        smi_raise();
}

/*
   The shadowed AT write-only registers, by the index written to SHDW
   [D: 82371MX 3.2.68, tables 3-5]. The COM port FIFO control shadows
   (32h-35h) and the RTC address (31h bits 6:0) read as zero here.
 */
static uint8_t
mpiix_shadow_read(uint8_t index)
{
    uint8_t  ret = 0x00;
    uint16_t word;
    int      ch;

    if (index < 0x10) {
        /* DMA channels 0-3: base address, then base count, low byte first. */
        ch   = index >> 2;
        word = (index & 0x02) ? dma[ch].cb : (uint16_t) dma[ch].ab;
        ret  = (index & 0x01) ? (word >> 8) : (word & 0xff);
    } else if ((index >= 0x16) && (index < 0x22)) {
        /* Channels 5-7: word addresses, so A16:A1. */
        ch   = 5 + ((index - 0x16) >> 2);
        word = ((index - 0x16) & 0x02) ? dma[ch].cb : (uint16_t) (dma[ch].ab >> 1);
        ret  = ((index - 0x16) & 0x01) ? (word >> 8) : (word & 0xff);
    } else
        switch (index) {
            case 0x10:
                ret = dma_get_command(0);
                break;
            case 0x11 ... 0x14:
                ret = (dma[index - 0x11].mode & 0xfc) | (index - 0x11);
                break;
            case 0x15:
                ret = dma_m & 0x0f;
                break;
            case 0x22:
                ret = dma_get_command(1);
                break;
            case 0x23 ... 0x25:
                ret = (dma[5 + (index - 0x23)].mode & 0xfc) | (index - 0x22);
                break;
            case 0x26:
                ret = dma_m >> 4;
                break;
            case 0x27:
                ret = pic.icw1;
                break;
            case 0x28:
                ret = pic.icw2;
                break;
            case 0x29:
                ret = pic.icw3;
                break;
            case 0x2a:
                ret = pic.icw4;
                break;
            case 0x2b:
                ret = pic.ocw2;
                break;
            case 0x2c:
                ret = pic2.icw1;
                break;
            case 0x2d:
                ret = pic2.icw2;
                break;
            case 0x2e:
                ret = pic2.icw3;
                break;
            case 0x2f:
                ret = pic2.icw4;
                break;
            case 0x30:
                ret = pic2.ocw2;
                break;
            case 0x31:
                ret = nmi_mask ? 0x00 : 0x80;
                break;
            case 0x36:
            case 0x37:
                if (pit_devs[0].data != NULL) {
                    const pit_t *pit = (const pit_t *) pit_devs[0].data;

                    ret = pit->counters[0].l >> ((index & 0x01) ? 8 : 0);
                }
                break;
            case 0x38:
                ret = pic.ocw3;
                break;
            case 0x39:
                ret = pic2.ocw3;
                break;
            default:
                break;
        }

    return ret;
}

static int
mpiix_key_down(void)
{
    for (uint16_t key = 1; key < 0x200; key++) {
        if (keyboard_recv(key))
            return 1;
    }

    return 0;
}

/* With a machine-specific wake source, wait for SRBTN# instead of any key. */
void
mpiix_set_suspend_handler(void *priv, void (*cb)(int suspended))
{
    piix_t *dev = (piix_t *) priv;

    dev->suspend_cb = cb;
}

/*
   Polled while suspended. On the real machine SRBTN#, EXTSMI#, COMRI# or the
   RTC alarm resume (82371MX 4.8.4), which the laptop's lid, power switch and
   embedded controller drive; here any new key press stands in for those [I].
   The resume itself is the reset sequence the resume logic runs, with the
   resume well (CCh/CDh) keeping its contents [D].
 */
static int
mpiix_resume_poll(void *priv)
{
    piix_t *dev = (piix_t *) priv;

    if (dev->srbtn_wake) {
        dev->srbtn_wake = 0;
    } else if (dev->suspend_cb)
        return 0;
    else if (!mpiix_key_down()) {
        dev->wake_armed = 1;
        return 0;
    } else if (!dev->wake_armed)
        return 0;

    piix_log("MPIIX: resume\n");
    if (dev->suspend_cb)
        dev->suspend_cb(0);
    dev->suspended       = 0;
    dev->resuming        = 1;
    acpi_external_resume = 1;

    dma_reset();
    dma_set_at(1);
    device_reset_all(DEVICE_ALL);

    cpu_alt_reset = 0;

    pci_reset();

    mem_a20_alt = 0;
    mem_a20_recalc();

    flushmmucache();
    resetx86();

    dev->resuming        = 0;
    acpi_external_resume = 0;

    return 1;
}

static void
mpiix_suspend(piix_t *dev)
{
    piix_log("MPIIX: suspend, mode %d\n", dev->regs[0][0xcc] & 0x03);
    dev->wake_armed = 0;
    dev->srbtn_wake = 0;
    dev->suspended  = 1;
    if (dev->suspend_cb)
        dev->suspend_cb(1);
    acpi_sleep_external(mpiix_resume_poll, dev);
}

void
mpiix_set_pcs_handler(void *priv, void (*cb)(uint16_t base, uint16_t size, int enable, void *cb_priv), void *cb_priv)
{
    piix_t *dev = (piix_t *) priv;

    dev->pcs_cb   = cb;
    dev->pcs_priv = cb_priv;
}

/* Called with the new SMOUT value (0CEh) after every software write and at reset. */
void
mpiix_set_smout_handler(void *priv, void (*cb)(uint8_t val, void *cb_priv), void *cb_priv)
{
    piix_t *dev = (piix_t *) priv;

    dev->smout_cb   = cb;
    dev->smout_priv = cb_priv;
    if (cb)
        cb(dev->regs[0][0xce], cb_priv);
}

/* Reset values of the 82371MX's own registers; the PCI IDs come from
   piix_reset_hard()'s shared setup. */
static void
mpiix_reset_regs(piix_t *dev)
{
    uint8_t *regs = dev->regs[0];

    regs[0x04] = 0x07;
    regs[0x06] = 0x80;
    regs[0x07] = 0x02;
    regs[0x08] = dev->rev; /* Stepping measured on the 380D [M]. */
    regs[0x0a] = 0x80;
    regs[0x0b] = 0x06;
    regs[0x4c] = 0x48;
    regs[0x4e] = 0x08;
    regs[0x4f] = 0x21;
    regs[0x60] = regs[0x61] = 0x80;
    regs[0x6a] = 0x00; /* MSTAT bit 0: SYSCLK strap, 0 = PCI/4 (30 or 33 MHz PCI). */
    regs[0x70] = 0x80;
    regs[0x76] = regs[0x77] = regs[0x78] = 0x04;
    regs[0x7f] = 0xe0;
    regs[0x88] = regs[0x89] = 0x08;
    regs[0xc0] = 0x04;
    regs[0xcc] = 0x70;
    regs[0xce] = 0x3f;
}

/* The registers the 82371MX shares with the PIIX family (command, status,
   IORT, XBCS, PIRQ and MIRQ routing, ISA clock/DMA control): piix_write()
   handles those. */
static int
mpiix_shared_reg(int addr)
{
    return ((addr >= 0x04) && (addr <= 0x07)) || (addr == 0x4c) || (addr == 0x4e) || (addr == 0x4f) ||
           (addr == 0x60) || (addr == 0x61) || (addr == 0x70) || ((addr >= 0x76) && (addr <= 0x78));
}

/* Everything else in the 82371MX's single configuration space: IDETIM,
   chip selects, power management and SMI control, SMOUT and SHDW. Registers
   that are not listed are reserved or read-only [D]. */
static void
mpiix_write_reg(piix_t *dev, int addr, uint8_t val)
{
    uint8_t *regs = dev->regs[0];
    uint8_t  old  = regs[addr];

    switch (addr) {
        case 0x49:
            regs[addr] = val & 0x7f;
            break;
        case 0x6c:
            regs[addr] = val & 0x77;
            piix_ide_handlers(dev, 0x01);
            break;
        case 0x6d:
            regs[addr] = val & 0xf3;
            piix_ide_handlers(dev, 0x01);
            break;
        case 0x7e:
            regs[addr] = val & 0x8c;
            break;
        case 0x7f:
            regs[addr] = val & 0xe0;
            break;
        case 0x9d:
            regs[addr] = val & 0x03;
            break;
        case 0x90: /* Chip select decode. */
        case 0x92:
        case 0x93:
        case 0x9a:
            regs[addr] = val;
            {
                const uint16_t base = regs[0x92] | (regs[0x93] << 8);
                const uint16_t mask = regs[0x9a] & 0x0f;
                const int      en   = regs[0x90] & 0x01;

                piix_log("MPIIX: PCSC %s, base %04X, mask %X\n", en ? "on" : "off", base, mask);
                if (dev->pcs_cb)
                    dev->pcs_cb(base & ~mask, mask + 1, en, dev->pcs_priv);
            }
            break;
        case 0xc0:
            regs[addr] = val & 0x07;
            /* An APMC write raises an SMI only with SM_EN, SMI_GATE and APMC_SMI_EN all set. */
            apm_set_do_smi(dev->apm, ((regs[0xc0] & 0x03) == 0x03) && (regs[0xc1] & 0x40));
            break;
        case 0xc1:
            regs[addr] = val & 0x7f;
            apm_set_do_smi(dev->apm, ((regs[0xc0] & 0x03) == 0x03) && (regs[0xc1] & 0x40));
            break;
        case 0xc2:
            regs[addr] = val & 0x0e;
            break;
        case 0xc3:
            regs[addr] = val & 0xdf;
            if ((val & 0x01) && !(old & 0x01)) {
                /* Software SMI: delayed by SESMIT, in ms (00h is illegal; use 1). */
                timer_on_auto(&dev->swsmi_timer, 1000.0 * (regs[0xbc] ? regs[0xbc] : 1));
            }
            break;
        case 0xcc:
            regs[addr] = val;
            /* SUS_REF also sets SUS_STAT, which starts the suspend when a mode
               (10 = to DRAM, 11 = to disk) is selected [82371MX 3.2.55]. */
            if (regs[0xcc] & 0x08)
                regs[0xcc] |= 0x04;
            if ((regs[0xcc] & 0x04) && !(old & 0x04) && (regs[0xcc] & 0x02))
                mpiix_suspend(dev);
            break;
        case 0xcd:
            regs[addr] = val & 0x01;
            break;
        case 0xce:
            regs[addr] = val & 0x3f;
            if (dev->smout_cb)
                dev->smout_cb(regs[0xce], dev->smout_priv);
            break;
        case 0xd4:
            regs[addr] = val & 0x9f;
            break;
        case 0xe0: /* SHDW: a write sets which shadow register is read next. */
            dev->shdw_index = val;
            break;

        /* Write-0-to-clear status registers. */
        case 0xae:
        case 0xb2:
            regs[addr] &= val;
            break;
        case 0xc6:
            regs[addr] &= (val | 0x80);
            break;
        case 0xc7: /* Bit 3 is a plain read/write flag; bits 2:1 are write-0-to-clear. */
            regs[addr] = (old & val & 0x06) | (val & 0x08);
            break;
        case 0xc8:
            regs[addr] &= (val | 0x01);
            break;

        /* Fully writable. */
        case 0x80:
        case 0x88 ... 0x8f:
        case 0x91:
        case 0x94 ... 0x99:
        case 0x9b ... 0x9c:
        case 0xa0 ... 0xab:
        case 0xb0 ... 0xb1:
        case 0xb4 ... 0xbf:
        case 0xd0 ... 0xd3:
        case 0xd6 ... 0xda:
        case 0xe4 ... 0xea:
        case 0xec ... 0xf2:
            regs[addr] = val;
            break;
        default:
            piix_log("MPIIX: write %02X = %02X ignored (reserved or read-only)\n", addr, val);
            break;
    }
}

static void
piix_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    piix_t  *dev = (piix_t *) priv;
    uint8_t *fregs;
    uint16_t base;

    const int mx = (dev->type == PIIX_TYPE_MPIIX);

    /* The 82371MX is a single-function device. */
    if (mx && (func != 0))
        return;

    /* Dell OptiPlex Gn+ shows that register 02:FF is aliased in 01:FF. */
    if ((dev->type == 4) && (func == 1) && (addr == 0xff))
        func = 2;

    if ((func == 1) || (addr == 0xf8) || (addr == 0xf9)) {
        piix_log("[W] %02X:%02X = %02X\n", func, addr, val);
    }

    /* Return on unsupported function. */
    if (dev->max_func > 0) {
        if (func > dev->max_func)
            return;
    } else {
        if (func > 1)
            return;
    }

    /* A machine without the USB function: function 2 does not decode. */
    if (dev->no_usb && (func == 2))
        return;

    /* Ignore the new IDE BAR's on the Intel chips. */
    if ((dev->type < 5) && (func == 1) && (addr >= 0x10) && (addr <= 0x1f))
        return;

    piix_log("PIIX function %i write: %02X to %02X\n", func, val, addr);
    fregs = (uint8_t *) dev->regs[func];

    if (mx && !mpiix_shared_reg(addr)) {
        mpiix_write_reg(dev, addr, val);
        return;
    }

    if (func == 0)
        switch (addr) {
            case 0x04:
                fregs[0x04] = (val & 0x08) | 0x07;
                break;
            case 0x05:
                if ((dev->type > 1) && !mx)
                    fregs[0x05] = (val & 0x01);
                break;
            case 0x07:
                if ((val & 0x40) && (dev->type > 1) && !mx)
                    fregs[0x07] &= 0xbf;
                if (val & 0x20)
                    fregs[0x07] &= 0xdf;
                if (val & 0x10)
                    fregs[0x07] &= 0xef;
                if (val & 0x08)
                    fregs[0x07] &= 0xf7;
                if ((val & 0x04) && !mx)
                    fregs[0x07] &= 0xfb;
                break;
            case 0x4c:
                fregs[0x4c] = mx ? (val & 0x78) : val;
                if (dev->type > 1)
                    dma_alias_remove();
                else
                    dma_alias_remove_piix();
                if (!(fregs[0x4c] & 0x80)) {
                    if (dev->type > 1)
                        dma_alias_set();
                    else
                        dma_alias_set_piix();
                }
                break;
            case 0x4e:
                fregs[0x4e] = mx ? (val & 0xfc) : val;
                if ((dev->type >= 4) && !mx)
                    kbc_alias_update_io_mapping(dev);
                if (mx) {
                    /* What the flash is selected for changed. */
                    flash_bios_decode_changed();
                    flushmmucache_nopc();
                }
                break;
            case 0x4f:
                if (mx)
                    fregs[0x4f] = val & 0xfb;
                else if (dev->type > 3)
                    fregs[0x4f] = val & 0x07;
                else if (dev->type == 3)
                    fregs[0x4f] = val & 0x01;
                break;
            case 0x60:
            case 0x61:
            case 0x62:
            case 0x63:
                if (mx && (addr & 0x02))
                    break;
                piix_log("Set IRQ routing: INT %c -> %02X\n", 0x41 + (addr & 0x03), val);
                fregs[addr] = val & 0x8f;
                if (val & 0x80)
                    pci_set_irq_routing(PCI_INTA + (addr & 0x03), PCI_IRQ_DISABLED);
                else
                    pci_set_irq_routing(PCI_INTA + (addr & 0x03), val & 0xf);
                break;
            case 0x64:
                if (dev->type > 3)
                    fregs[0x64] = val;
                break;
            case 0x65:
                if (dev->type > 4)
                    fregs[0x65] = val;
                break;
            case 0x66:
                if (dev->type > 4)
                    fregs[0x66] = val & 0x81;
                break;
            case 0x69:
                if (dev->type > 1)
                    fregs[0x69] = val & 0xfe;
                else
                    fregs[0x69] = val & 0xfa;
                break;
            case 0x6a:
                switch (dev->type) {
                    default:
                    case 1:
                        fregs[0x6a] = (fregs[0x6a] & 0xfb) | (val & 0x04);
                        fregs[0x0e] = (val & 0x04) ? 0x80 : 0x00;
                        piix_log("PIIX: Write %02X\n", val);
                        dev->max_func = 0 + !!(val & 0x04);
                        break;
                    case 3:
                        fregs[0x6a] = val & 0xd1;
                        piix_log("PIIX3: Write %02X\n", val);
                        dev->max_func = 1 + !!(val & 0x10);
                        break;
                    case 4:
                        fregs[0x6a] = val & 0x80;
                        break;
                    case 5:
                        /* This case is needed so it doesn't behave the PIIX way on the SMSC. */
                        break;
                }
                break;
            case 0x6b:
                if ((dev->type > 1) && (dev->type <= 4) && (val & 0x80))
                    fregs[0x6b] &= 0x7f;
                return;
            case 0x70:
            case 0x71:
                if ((dev->type > 1) && (addr == 0x71))
                    break;
                if ((dev->type < 4) || mx) {
                    piix_log("Set MIRQ routing: MIRQ%i -> %02X\n", addr & 0x01, val);
                    if ((dev->type > 1) && !mx)
                        fregs[addr] = val & 0xef;
                    else
                        fregs[addr] = val & 0xcf;
                    if (val & 0x80)
                        pci_set_mirq_routing(PCI_MIRQ0 + (addr & 0x01), PCI_IRQ_DISABLED);
                    else
                        pci_set_mirq_routing(PCI_MIRQ0 + (addr & 0x01), val & 0xf);
                    if (dev->type == 3) {
                        if (val & 0x20)
                            sff_set_irq_mode(dev->bm[1], IRQ_MODE_LEGACY);
                        else
                            sff_set_irq_mode(dev->bm[1], IRQ_MODE_MIRQ_0);
                    }
                    piix_log("MIRQ%i is %s\n", addr & 0x01, (val & 0x20) ? "disabled" : "enabled");
                }
                break;
            case 0x76:
                if (dev->type > 1)
                    fregs[addr] = val & 0x87;
                else if (dev->type <= 4)
                    fregs[addr] = val & 0x8f;
                if ((dev->type == 1) && machine_has_jumpered_ecp_dma(machine, MACHINE_DMA_USE_MBDMA))
                    lpt1_dma(((val & 0x08) || ((val & 0x07) == 0x04)) ? 0xff : (val & 0x07));
                break;
            case 0x77:
                if (dev->type > 1)
                    fregs[addr] = val & 0x87;
                else if (dev->type <= 4)
                    fregs[addr] = val & 0x8f;
                break;
            case 0x78:
            case 0x79:
                if (mx)
                    fregs[addr] = val & 0x87;
                else if (dev->type < 4)
                    fregs[addr] = val;
                break;
            case 0x80:
                if (dev->type > 1)
                    fregs[addr] = val & 0x7f;
                break;
            case 0x81:
                if (dev->type > 1)
                    fregs[addr] = val & 0x0f;
                break;
            case 0x82:
                if (dev->type > 3)
                    fregs[addr] = val & 0x0f;
                break;
            case 0x90:
                if (dev->type > 3)
                    fregs[addr] = val;
                break;
            case 0x91:
                if (dev->type > 3)
                    fregs[addr] = val & 0xfc;
                break;
            case 0x92:
            case 0x93:
            case 0x94:
            case 0x95:
                if (dev->type > 3) {
                    if (addr & 0x01)
                        fregs[addr] = val & 0xff;
                    else
                        fregs[addr] = val & 0xc0;

                    base = fregs[addr | 0x01] << 8;
                    base |= fregs[addr & 0xfe];

                    for (uint8_t i = 0; i < 4; i++)
                        ddma_update_io_mapping(dev->ddma, (addr & 4) + i, fregs[addr & 0xfe] + (i << 4), fregs[addr | 0x01], (base != 0x0000));
                }
                break;
            case 0xa0:
                if (dev->type < 4) {
                    const uint8_t old = fregs[addr];

                    fregs[addr] = val & 0x1f;
                    apm_set_do_smi(dev->apm, !!(val & 0x01) && !!(fregs[0xa2] & 0x80));
                    if ((val & 0x01) && !(old & 0x01) && (fregs[0xaa] || ((dev->type == 3) && (fregs[0xab] & 0x01))))
                        smi_raise();
                    switch ((val & 0x18) >> 3) {
                        case 0x00:
                            dev->fast_off_period = PCICLK * 32768.0 * 60000.0;
                            break;
                        case 0x01:
                        default:
                            dev->fast_off_period = 0.0;
                            break;
                        case 0x02:
                            dev->fast_off_period = PCICLK;
                            break;
                        case 0x03:
                            dev->fast_off_period = PCICLK * 32768.0;
                            break;
                    }
                    cpu_fast_off_count = cpu_fast_off_val + 1;
                    cpu_fast_off_period_set(cpu_fast_off_val, dev->fast_off_period);
                }
                break;
            case 0xa2:
                if (dev->type < 4) {
                    fregs[addr] = val & 0xff;
                    apm_set_do_smi(dev->apm, !!(fregs[0xa0] & 0x01) && !!(val & 0x80));
                }
                break;
            case 0xac:
            case 0xae:
                if (dev->type < 4)
                    fregs[addr] = val & 0xff;
                break;
            case 0xa3:
                if (dev->type == 3)
                    fregs[addr] = val & 0x01;
                break;
            case 0xa4:
                if (dev->type < 4) {
                    fregs[addr]        = val & 0xfb;
                    cpu_fast_off_flags = (cpu_fast_off_flags & 0xffffff00) | fregs[addr];
                }
                break;
            case 0xa5:
                if (dev->type < 4) {
                    fregs[addr]        = val & 0xff;
                    cpu_fast_off_flags = (cpu_fast_off_flags & 0xffff00ff) | (fregs[addr] << 8);
                }
                break;
            case 0xa6:
                if (dev->type < 4) {
                    fregs[addr]        = val & 0xff;
                    cpu_fast_off_flags = (cpu_fast_off_flags & 0xff00ffff) | (fregs[addr] << 16);
                }
                break;
            case 0xa7:
                if (dev->type == 3)
                    fregs[addr] = val & 0xef;
                else if (dev->type < 3)
                    fregs[addr] = val;
                if (dev->type < 4)
                    cpu_fast_off_flags = (cpu_fast_off_flags & 0x00ffffff) | (fregs[addr] << 24);
                break;
            case 0xa8:
                if (dev->type < 3) {
                    fregs[addr]        = val & 0xff;
                    cpu_fast_off_val   = val;
                    cpu_fast_off_count = val + 1;
                    cpu_fast_off_period_set(cpu_fast_off_val, dev->fast_off_period);
                }
                break;
            case 0xaa:
                if (dev->type < 4)
                    fregs[addr] &= val;
                break;
            case 0xab:
                if (dev->type == 3)
                    fregs[addr] &= (val & 0x01);
                else if (dev->type < 3)
                    fregs[addr] = val;
                break;
            case 0xb0:
                if (val & 0x10)
                    warning("Write %02X to B0\n", val);
                if (dev->type == 4)
                    fregs[addr] = (fregs[addr] & 0x8c) | (val & 0x73);
                else if (dev->type == 5)
                    fregs[addr] = val & 0x7f;

                if (dev->type >= 4)
                    alt_access = !!(val & 0x20);
                break;
            case 0xb1:
                if (val & 0x18)
                    warning("Write %02X to B1\n", val);
                if (dev->type > 3)
                    fregs[addr] = val & 0xdf;
                break;
            case 0xb2:
                if (dev->type > 3)
                    fregs[addr] = val;
                break;
            case 0xb3:
                if (dev->type > 3)
                    fregs[addr] = val & 0xfb;
                break;
            case 0xcb:
                if (dev->type > 3) {
                    fregs[addr] = val & 0x3d;

                    nvr_update_io_mapping(dev);

                    nvr_wp_set(!!(val & 0x08), 0, dev->nvr);
                    nvr_wp_set(!!(val & 0x10), 1, dev->nvr);
                }
                break;
            case 0xd4:
                if ((dev->type > 4) && !(fregs[addr] & 0x01)) {
                    fregs[addr] = val & 0xf1;
                    nvr_update_io_mapping(dev);
                }
                break;
            case 0xd5:
                if ((dev->type > 4) && !(fregs[0xd4] & 0x01)) {
                    fregs[addr] = val & 0xff;
                    nvr_update_io_mapping(dev);
                }
                break;
            case 0xe0:
                if (dev->type > 4)
                    fregs[addr] = val & 0xe7;
                break;
            case 0xe1:
            case 0xe4:
            case 0xe5:
            case 0xe6:
            case 0xe7:
            case 0xe8:
            case 0xe9:
            case 0xea:
            case 0xeb:
                if (dev->type > 4) {
                    fregs[addr] = val;
                    if ((dev->type == 5) && (addr == 0xe1)) {
                        smsc_ide_irqs(dev);
                        port_92_set_features(dev->port_92, !!(val & 0x40), !!(val & 0x40));
                    }
                }
                break;
            default:
                break;
        }
    else if (func == 1)
        switch (addr) { /* IDE */
            case 0x04:
                fregs[0x04] = (val & 5);
                if (dev->type <= 3)
                    fregs[0x04] |= 0x02;
                piix_ide_handlers(dev, 0x03);
                piix_ide_bm_handlers(dev);
                break;
            case 0x07:
                fregs[0x07] &= ~(val & 0x38);
                break;
            case 0x09:
                if (dev->type == 5) {
                    fregs[0x09] = (fregs[0x09] & 0xfa) | (val & 0x05);
                    piix_ide_handlers(dev, 0x03);
                    smsc_ide_irqs(dev);
                }
                break;
            case 0x0d:
                fregs[0x0d] = val & 0xf0;
                break;
            case 0x10:
                if (dev->type == 5) {
                    fregs[0x10] = (val & 0xf8) | 1;
                    piix_ide_handlers(dev, 0x01);
                }
                break;
            case 0x11:
                if (dev->type == 5) {
                    fregs[0x11] = val;
                    piix_ide_handlers(dev, 0x01);
                }
                break;
            case 0x14:
                if (dev->type == 5) {
                    fregs[0x14] = (val & 0xfc) | 1;
                    piix_ide_handlers(dev, 0x01);
                }
                break;
            case 0x15:
                if (dev->type == 5) {
                    fregs[0x15] = val;
                    piix_ide_handlers(dev, 0x01);
                }
                break;
            case 0x18:
                if (dev->type == 5) {
                    fregs[0x18] = (val & 0xf8) | 1;
                    piix_ide_handlers(dev, 0x02);
                }
                break;
            case 0x19:
                if (dev->type == 5) {
                    fregs[0x19] = val;
                    piix_ide_handlers(dev, 0x02);
                }
                break;
            case 0x1c:
                if (dev->type == 5) {
                    fregs[0x1c] = (val & 0xfc) | 1;
                    piix_ide_handlers(dev, 0x02);
                }
                break;
            case 0x1d:
                if (dev->type == 5) {
                    fregs[0x1d] = val;
                    piix_ide_handlers(dev, 0x02);
                }
                break;
            case 0x20:
                fregs[0x20] = (val & 0xf0) | 1;
                piix_ide_bm_handlers(dev);
                break;
            case 0x21:
                fregs[0x21] = val;
                piix_ide_bm_handlers(dev);
                break;
            case 0x3c:
                if (dev->type == 5)
                    fregs[0x3c] = val;
                break;
            case 0x3d:
                if (dev->type == 5)
                    fregs[0x3d] = val;
                break;
            case 0x40:
            case 0x42:
                fregs[addr] = val;
                break;
            case 0x41:
            case 0x43:
                fregs[addr] = val & ((dev->type > 1) ? 0xf3 : 0xb3);
                piix_ide_handlers(dev, 1 << !!(addr & 0x02));
                break;
            case 0x44:
                if (dev->type > 1)
                    fregs[0x44] = val;
                break;
            case 0x45:
                if (dev->type > 4)
                    fregs[0x45] = val;
                break;
            case 0x46:
                if (dev->type > 4)
                    fregs[0x46] = val & 0x03;
                break;
            case 0x48:
                if (dev->type > 3)
                    fregs[0x48] = val & 0x0f;
                break;
            case 0x4a:
            case 0x4b:
                if (dev->type > 3)
                    fregs[addr] = val & 0x33;
                break;
            case 0x5c:
            case 0x5d:
                if (dev->type > 4)
                    fregs[addr] = val;
                break;
            case 0xf8:
            case 0xf9:
                /* Undocumented! */
                if (dev->type == 4)
                    fregs[addr] = val;
                break;
            default:
                break;
        }
    else if (func == 2)
        switch (addr) { /* USB */
            case 0x04:
                if (dev->type > 4) {
                    fregs[0x04] = (val & 7);
                    ohci_update_mem_mapping(dev->usb, fregs[0x11], fregs[0x12], fregs[0x13], fregs[PCI_REG_COMMAND] & PCI_COMMAND_MEM);
                    ohci_set_bus_master(dev->usb, fregs[PCI_REG_COMMAND] & PCI_COMMAND_L_BM);
                } else {
                    fregs[0x04] = (val & 5);
                    uhci_update_io_mapping(dev->usb, fregs[0x20] & ~0x1f, fregs[0x21], fregs[PCI_REG_COMMAND] & PCI_COMMAND_IO);
                    uhci_set_bus_master(dev->usb, fregs[PCI_REG_COMMAND] & PCI_COMMAND_L_BM);
                }
                break;
            case 0x07:
                if (dev->type > 4) {
                    if (val & 0x80)
                        fregs[0x07] &= 0x7f;
                    if (val & 0x40)
                        fregs[0x07] &= 0xbf;
                }
                if (val & 0x20)
                    fregs[0x07] &= 0xdf;
                if (val & 0x10)
                    fregs[0x07] &= 0xef;
                if (val & 0x08)
                    fregs[0x07] &= 0xf7;
                break;
            case 0x0c:
                if (dev->type > 4)
                    fregs[0x0c] = val;
                break;
            case 0x0d:
                if (dev->type < 5)
                    fregs[0x0d] = val & 0xf0;
                break;
            case 0x11:
                if (dev->type > 4) {
                    fregs[addr] = val & 0xf0;
                    ohci_update_mem_mapping(dev->usb, fregs[0x11], fregs[0x12], fregs[0x13], fregs[PCI_REG_COMMAND] & PCI_COMMAND_MEM);
                }
                break;
            case 0x12:
            case 0x13:
                if (dev->type > 4) {
                    fregs[addr] = val;
                    ohci_update_mem_mapping(dev->usb, fregs[0x11], fregs[0x12], fregs[0x13], fregs[PCI_REG_COMMAND] & PCI_COMMAND_MEM);
                }
                break;
            case 0x20:
                if (dev->type < 5) {
                    fregs[0x20] = (val & 0xe0) | 1;
                    uhci_update_io_mapping(dev->usb, fregs[0x20] & ~0x1f, fregs[0x21], fregs[PCI_REG_COMMAND] & PCI_COMMAND_IO);
                }
                break;
            case 0x21:
                if (dev->type < 5) {
                    fregs[0x21] = val;
                    uhci_update_io_mapping(dev->usb, fregs[0x20] & ~0x1f, fregs[0x21], fregs[PCI_REG_COMMAND] & PCI_COMMAND_IO);
                }
                break;
            case 0x3c:
                fregs[0x3c] = val;
                break;
            case 0x3e:
            case 0x3f:
            case 0x40:
            case 0x41:
            case 0x43:
                if (dev->type > 4)
                    fregs[addr] = val;
                break;
            case 0x42:
                if (dev->type > 4)
                    fregs[addr] = val & 0x8f;
                break;
            case 0x44:
            case 0x45:
                if (dev->type > 4)
                    fregs[addr] = val & 0x01;
                break;
            case 0x6a:
                if (dev->type <= 4)
                    fregs[0x6a] = val & 0x01;
                break;
            case 0xc0:
                if (dev->type <= 4) {
                    uhci_legsup_write_c0(&fregs[0xc0], val);
                    piix_usb_update_kbc_claim(dev);
                    piix_usb_update_irq(dev);
                }
                break;
            case 0xc1:
                if (dev->type <= 4) {
                    fregs[0xc1] = (fregs[0xc1] & 0x9f & ~(val & 0x8f)) | (val & 0x20);
                    piix_usb_update_irq(dev);
                }
                break;
            case 0xff:
                if (dev->type == 4) {
                    fregs[addr] = val & 0x10;
                    nvr_read_addr_set(!!(val & 0x10), dev->nvr);
                }
                break;
            default:
                break;
        }
    else if (func == 3)
        switch (addr) { /* Power Management */
            case 0x04:
                fregs[0x04] = (val & 0x01);
                smbus_update_io_mapping(dev);
                apm_set_do_smi(dev->acpi->apm, !!(fregs[0x5b] & 0x02) && !!(val & 0x01));
                break;
            case 0x07:
                if (val & 0x08)
                    fregs[0x07] &= 0xf7;
                break;
#if 0
            case 0x3c:
                fregs[0x3c] = val;
                break;
#endif
            case 0x40:
                fregs[0x40]       = (val & 0xc0) | 1;
                dev->acpi_io_base = (dev->regs[3][0x41] << 8) | (dev->regs[3][0x40] & 0xc0);
                acpi_update_io_mapping(dev->acpi, dev->acpi_io_base, (dev->regs[3][0x80] & 0x01));
                break;
            case 0x41:
                fregs[0x41]       = val;
                dev->acpi_io_base = (dev->regs[3][0x41] << 8) | (dev->regs[3][0x40] & 0xc0);
                acpi_update_io_mapping(dev->acpi, dev->acpi_io_base, (dev->regs[3][0x80] & 0x01));
                break;
            case 0x44:
            case 0x45:
            case 0x46:
            case 0x47:
            case 0x48:
            case 0x49:
            case 0x4c:
            case 0x4d:
            case 0x4e:
            case 0x54:
            case 0x55:
            case 0x56:
            case 0x57:
            case 0x59:
            case 0x5a:
            case 0x5c:
            case 0x5d:
            case 0x5e:
            case 0x5f:
            case 0x60:
            case 0x61:
            case 0x62:
            case 0x64:
            case 0x65:
            case 0x67:
            case 0x68:
            case 0x69:
            case 0x6c:
            case 0x6e:
            case 0x6f:
            case 0x70:
            case 0x71:
            case 0x74:
            case 0x77:
            case 0x78:
            case 0x79:
            case 0x7c:
            case 0x7d:
            case 0xd3:
            case 0xd4:
            case 0xd5:
                fregs[addr] = val;
                if ((addr == 0x5c) || (addr == 0x60) || (addr == 0x61) || (addr == 0x62) || (addr == 0x64) || (addr == 0x65) || (addr == 0x68) || (addr == 0x69) || (addr == 0x70) || (addr == 0x71))
                    piix_trap_update(dev);
                break;
            case 0x4a:
                fregs[addr] = val & 0x73;
                break;
            case 0x4b:
                fregs[addr] = val & 0x01;
                break;
            case 0x4f:
            case 0x80:
            case 0xd2:
                fregs[addr] = val & 0x0f;
                if (addr == 0x80)
                    acpi_update_io_mapping(dev->acpi, dev->acpi_io_base, (dev->regs[3][0x80] & 0x01));
                else if (addr == 0xd2)
                    smbus_update_io_mapping(dev);
                break;
            case 0x50:
                fregs[addr] = val & 0x3f;
                break;
            case 0x51:
                fregs[addr] = val & 0x58;
                piix_trap_update(dev);
                break;
            case 0x52:
                fregs[addr] = val & 0x7f;
                piix_trap_update(dev);
                break;
            case 0x58:
                fregs[addr] = val & 0x77;
                break;
            case 0x5b:
                fregs[addr] = val & 0x03;
                apm_set_do_smi(dev->acpi->apm, !!(val & 0x02) && !!(fregs[0x04] & 0x01));
                break;
            case 0x63:
                fregs[addr] = val & 0xf7;
                piix_trap_update(dev);
                break;
            case 0x66:
                fregs[addr] = val & 0xef;
                piix_trap_update(dev);
                break;
            case 0x6a:
            case 0x72:
            case 0x7a:
            case 0x7e:
                fregs[addr] = val & 0x1f;
                if ((addr == 0x6a) || (addr == 0x72))
                    piix_trap_update(dev);
                break;
            case 0x6d:
            case 0x75:
                fregs[addr] = val & 0x80;
                break;
            case 0x90:
                fregs[0x90] = (val & 0xf0) | 1;
                smbus_update_io_mapping(dev);
                break;
            case 0x91:
                fregs[0x91] = val;
                smbus_update_io_mapping(dev);
                break;
            default:
                break;
        }
}

static uint8_t
piix_read(int func, int addr, UNUSED(int len), void *priv)
{
    piix_t        *dev = (piix_t *) priv;
    uint8_t        ret = 0xff;
    const uint8_t *fregs;

    if (dev->type == PIIX_TYPE_MPIIX) {
        if (func != 0)
            return ret;
        /* SHDW steps to the next shadow register on each read. */
        return (addr == 0xe0) ? mpiix_shadow_read(dev->shdw_index++) : dev->regs[0][addr];
    }

    /* Dell OptiPlex Gn+ shows that register 02:FF is aliased in 01:FF. */
    if ((dev->type == 4) && (func == 1) && (addr == 0xff))
        func = 2;

    if ((dev->type == 3) && (func == 2) && (dev->max_func == 1) && (addr >= 0x40))
        ret = 0x00;

    /* Return on unsupported function. */
    if (((func <= dev->max_func) || ((func == 1) && (dev->max_func == 0))) &&
                                    !(dev->no_usb && (func == 2))) {
        fregs = (uint8_t *) dev->regs[func];
        ret   = fregs[addr];

        piix_log("PIIX function %i read: %02X from %02X\n", func, ret, addr);
    }

    return ret;
}

static void
piix_reset_hard(piix_t *dev)
{
    uint8_t *fregs;
    const int mx = (dev->type == PIIX_TYPE_MPIIX);

    if (!mx) {
        sff_bus_master_reset(dev->bm[0]);
        sff_bus_master_reset(dev->bm[1]);
    }

    if ((dev->type >= 4) && !mx) {
        sff_set_slot(dev->bm[0], dev->pci_slot);
        sff_set_irq_pin(dev->bm[0], PCI_INTA);
        sff_set_irq_line(dev->bm[0], 14);
        sff_set_irq_mode(dev->bm[0], IRQ_MODE_LEGACY);

        sff_set_slot(dev->bm[1], dev->pci_slot);
        sff_set_irq_pin(dev->bm[1], PCI_INTA);
        sff_set_irq_line(dev->bm[1], 15);
        sff_set_irq_mode(dev->bm[1], IRQ_MODE_LEGACY);
    }

#ifdef ENABLE_PIIX_LOG
    piix_log("piix_reset_hard()\n");
#endif
    ide_pri_disable();
    ide_sec_disable();

    if ((dev->type > 3) && !mx) {
        nvr_at_handler(0, 0x0072, dev->nvr);
        nvr_wp_set(0, 0, dev->nvr);
        nvr_wp_set(0, 1, dev->nvr);
        nvr_at_handler(1, 0x0074, dev->nvr);
        dev->nvr_io_base = 0x0070;
    }

    /* Clear all 4 functions' arrays and set their vendor and device ID's. */
    for (uint8_t i = 0; i < 4; i++) {
        memset(dev->regs[i], 0, 256);
        if (dev->type == 5) {
            dev->regs[i][0x00] = 0x55;
            dev->regs[i][0x01] = 0x10; /* SMSC/EFAR */
            if (i == 1) {              /* IDE controller is 9130, breaking convention */
                dev->regs[i][0x02] = 0x30;
                dev->regs[i][0x03] = 0x91;
            } else {
                dev->regs[i][0x02] = (dev->func0_id & 0xff) + (i << dev->func_shift);
                dev->regs[i][0x03] = (dev->func0_id >> 8);
            }
        } else {
            dev->regs[i][0x00] = 0x86;
            dev->regs[i][0x01] = 0x80; /* Intel */
            dev->regs[i][0x02] = (dev->func0_id & 0xff) + (i << dev->func_shift);
            dev->regs[i][0x03] = (dev->func0_id >> 8);
        }
    }

    if (mx) {
        mpiix_reset_regs(dev);
        /* BIOSE is back at its default, which leaves the lower BIOS unselected. */
        flash_bios_decode_changed();
        flushmmucache_nopc();
        dev->max_func = 0;
        pci_set_irq_routing(PCI_INTA, PCI_IRQ_DISABLED);
        pci_set_irq_routing(PCI_INTB, PCI_IRQ_DISABLED);
        pci_set_mirq_routing(PCI_MIRQ0, PCI_IRQ_DISABLED);
        return;
    }

    /* Function 0: PCI to ISA Bridge */
    fregs = (uint8_t *) dev->regs[0];
    piix_log("PIIX Function 0: %02X%02X:%02X%02X\n", fregs[0x01], fregs[0x00], fregs[0x03], fregs[0x02]);
    fregs[0x04] = 0x07;
    fregs[0x06] = 0x80;
    fregs[0x07] = 0x02;
    if (dev->type == 4)
        fregs[0x08] = (dev->rev & 0x08) ? 0x02 : (dev->rev & 0x07);
    else
        fregs[0x08] = dev->rev;
    fregs[0x09] = 0x00;
    fregs[0x0a] = 0x01;
    fregs[0x0b] = 0x06;
    fregs[0x0e] = ((dev->type > 1) || (dev->rev != 2)) ? 0x80 : 0x00;
    fregs[0x4c] = 0x4d;
    fregs[0x4e] = 0x03;
    fregs[0x60] = fregs[0x61] = fregs[0x62] = fregs[0x63] = 0x80;
    fregs[0x64]                                           = (dev->type > 3) ? 0x10 : 0x00;
    fregs[0x69]                                           = 0x02;
    if ((dev->type == 1) && (dev->rev != 2))
        fregs[0x6a] = 0x04;
    fregs[0x70] = (dev->type < 4) ? 0x80 : 0x00;
    fregs[0x71] = (dev->type < 3) ? 0x80 : 0x00;
    if (dev->type <= 4) {
        fregs[0x76] = fregs[0x77] = (dev->type > 1) ? 0x04 : 0x0c;
    }
    fregs[0x78] = (dev->type < 4) ? 0x02 : 0x00;
    fregs[0xa0] = (dev->type < 4) ? 0x08 : 0x00;
    fregs[0xa8] = (dev->type < 4) ? 0x0f : 0x00;
    if (dev->type > 3)
        fregs[0xb0] = is_pentium ? 0x00 : 0x04;
    fregs[0xcb] = (dev->type > 3) ? 0x21 : 0x00;
    if (dev->type > 4) {
        fregs[0xd4] = 0x70;
        fregs[0xe1] = 0x40;
        fregs[0xe6] = 0x12;
        fregs[0xe8] = 0x02;
        fregs[0xea] = 0x12;
    }
    dev->max_func = 0;

    /* Function 1: IDE */
    fregs = (uint8_t *) dev->regs[1];
    piix_log("PIIX Function 1: %02X%02X:%02X%02X\n", fregs[0x01], fregs[0x00], fregs[0x03], fregs[0x02]);
    if (dev->type < 4)
        fregs[0x04] = 0x02;
    fregs[0x06] = 0x80;
    fregs[0x07] = 0x02;
    if (dev->type == 4)
        fregs[0x08] = dev->rev & 0x07;
    else if (dev->type == 3)
        fregs[0x08] = 0x00;
    else
        fregs[0x08] = dev->rev;
    if (dev->type == 5)
        fregs[0x09] = 0x8a;
    else
        fregs[0x09] = 0x80;
    fregs[0x0a] = 0x01;
    fregs[0x0b] = 0x01;
    if (dev->type == 5) {
        fregs[0x10] = 0xf1;
        fregs[0x11] = 0x01;
        fregs[0x14] = 0xf5;
        fregs[0x15] = 0x03;
        fregs[0x18] = 0x71;
        fregs[0x19] = 0x01;
        fregs[0x1c] = 0x75;
        fregs[0x1d] = 0x03;
    }
    fregs[0x20] = 0x01;
    if (dev->type == 5) {
        fregs[0x3c] = 0x0e;
        fregs[0x3d] = 0x01;
        fregs[0x45] = 0x55;
        fregs[0x46] = 0x01;
    }
    if (dev->type == 4) {
        fregs[0xf8] = 0x30;
        fregs[0xf9] = 0x0f;
    }
    if ((dev->type == 1) && (dev->rev == 2))
        dev->max_func = 0; /* It starts with IDE disabled, then enables it. */
    else
        dev->max_func = 1;

    /* Function 2: USB */
    if (dev->type > 1) {
        fregs = (uint8_t *) dev->regs[2];
        piix_log("PIIX Function 2: %02X%02X:%02X%02X\n", fregs[0x01], fregs[0x00], fregs[0x03], fregs[0x02]);
        fregs[0x06] = 0x80;
        fregs[0x07] = 0x02;
        if (dev->type == 4)
            fregs[0x08] = dev->rev & 0x07;
        else if (dev->type < 4)
            fregs[0x08] = 0x01;
        else
            fregs[0x08] = 0x02;
        if (dev->type > 4)
            fregs[0x09] = 0x10; /* SMSC has OHCI rather than UHCI */
        fregs[0x0a] = 0x03;
        fregs[0x0b] = 0x0c;
        if (dev->type < 5)
            fregs[0x20] = 0x01;
        fregs[0x3d] = 0x04;
        if (dev->type < 5) {
            fregs[0x60] = (dev->type > 3) ? 0x10 : 0x00;
            fregs[0x6a] = (dev->type == 3) ? 0x01 : 0x00;
            fregs[0xc1] = 0x20;
            fregs[0xff] = (dev->type > 3) ? 0x10 : 0x00;
        }
        /* PIIX3 starts with USB disabled, then enables it. */
        if (dev->type > 3)
            dev->max_func = 2;
    }

    /* Function 3: Power Management */
    if (dev->type > 3) {
        fregs = (uint8_t *) dev->regs[3];
        piix_log("PIIX Function 3: %02X%02X:%02X%02X\n", fregs[0x01], fregs[0x00], fregs[0x03], fregs[0x02]);
        fregs[0x06] = 0x80;
        fregs[0x07] = 0x02;
        if (dev->type > 4)
            fregs[0x08] = 0x02;
        else
            fregs[0x08] = (dev->rev & 0x08) ? 0x02 : 0x01 /*(dev->rev & 0x07)*/;
        fregs[0x0a] = 0x80;
        fregs[0x0b] = 0x06;
        /* NOTE: The Specification Update says this should default to 0x00 and be read-only. */
#ifdef WRONG_SPEC
        if (dev->type == 4)
            fregs[0x3d] = 0x01;
#endif
        fregs[0x40]   = 0x01;
        fregs[0x90]   = 0x01;
        dev->max_func = 3;
    }

    pci_set_irq_routing(PCI_INTA, PCI_IRQ_DISABLED);
    pci_set_irq_routing(PCI_INTB, PCI_IRQ_DISABLED);
    pci_set_irq_routing(PCI_INTC, PCI_IRQ_DISABLED);
    pci_set_irq_routing(PCI_INTD, PCI_IRQ_DISABLED);

    if (dev->type < 4)
        pci_set_mirq_routing(PCI_MIRQ0, PCI_IRQ_DISABLED);
    if (dev->type < 3)
        pci_set_mirq_routing(PCI_MIRQ1, PCI_IRQ_DISABLED);

    if (dev->type >= 4)
        acpi_init_gporeg(dev->acpi, 0xff, 0xbf, 0xff, 0x7f);
}

static void
piix_apm_out(UNUSED(uint16_t port), UNUSED(uint8_t val), void *priv)
{
    piix_t *dev = (piix_t *) priv;

    if (dev->apm->do_smi) {
        if (dev->type == PIIX_TYPE_MPIIX)
            dev->regs[0][0xc8] |= 0x20; /* APM_STAT */
        else if (dev->type < 4)
            dev->regs[0][0xaa] |= 0x80;
    }
}

static void
piix_fast_off_count(void *priv)
{
    piix_t  *dev   = (piix_t *) priv;
    uint8_t *fregs = dev->regs[0];

    /*
     * The timer reloads when it expires, and it only generates an SMI while
     * SMIEN bit 5 enables it (82371FB/SB datasheet 290550-001, FTMR and
     * SMIEN). Like the IRQ events in piix_irq(), only an enabled event sets
     * its SMIREQ bit, and CSMIGATE gates SMI# but not the request. The IBM
     * PC 7x0 BIOS clears the enable at its last power-saving level and
     * expects no further timer SMIs.
     */
    cpu_fast_off_advance();
    if (fregs[0xa2] & 0x20) {
        fregs[0xaa] |= 0x20;
        if (fregs[0xa0] & 0x01)
            smi_raise();
    }
}

static void
piix_reset(void *priv)
{
    piix_t *dev = (piix_t *) priv;

    if (dev->type == PIIX_TYPE_MPIIX) {
        /* A resume from suspend is a reset that keeps CCh/CDh, after which
           the BIOS finds SUS_STAT set. */
        const uint8_t cc = dev->regs[0][0xcc];
        const uint8_t cd = dev->regs[0][0xcd];

        timer_disable(&dev->swsmi_timer);
        if (!dev->resuming)
            dev->suspended = 0;
        piix_reset_hard(dev);
        if (dev->resuming) {
            dev->regs[0][0xcc] = cc;
            dev->regs[0][0xcd] = cd;
        } else
            acpi_sleep_external(NULL, NULL);
        if (dev->smout_cb)
            dev->smout_cb(dev->regs[0][0xce], dev->smout_priv);

        piix_write(0, 0x6c, 1, dev->regs[0][0x6c], priv);
        piix_write(0, 0x90, 1, dev->regs[0][0x90], priv);
        piix_write(0, 0xc0, 1, dev->regs[0][0xc0], priv);
        return;
    }

    if (dev->type > 3) {
        piix_write(3, 0x04, 1, 0x00, priv);
        piix_write(3, 0x5b, 1, 0x00, priv);
    } else {
        dev->irq_state    = 0;
        dev->regs[0][0xaa] = dev->regs[0][0xab] = 0;
        piix_write(0, 0xa0, 1, 0x08, priv);
        piix_write(0, 0xa2, 1, 0x00, priv);
        piix_write(0, 0xa4, 1, 0x00, priv);
        piix_write(0, 0xa5, 1, 0x00, priv);
        piix_write(0, 0xa6, 1, 0x00, priv);
        piix_write(0, 0xa7, 1, 0x00, priv);
        piix_write(0, 0xa8, 1, 0x0f, priv);
    }

    /* Disable the PIC mouse latch. */
    piix_write(0, 0x4e, 1, 0x03, priv);

    if (dev->type == 5)
        piix_write(0, 0xe1, 1, 0x40, priv);
    piix_write(1, 0x04, 1, 0x00, priv);
    if (dev->type == 5) {
        piix_write(1, 0x09, 1, 0x8a, priv);
        piix_write(1, 0x10, 1, 0xf1, priv);
        piix_write(1, 0x11, 1, 0x01, priv);
        piix_write(1, 0x14, 1, 0xf5, priv);
        piix_write(1, 0x15, 1, 0x03, priv);
        piix_write(1, 0x18, 1, 0x71, priv);
        piix_write(1, 0x19, 1, 0x01, priv);
        piix_write(1, 0x1c, 1, 0x75, priv);
        piix_write(1, 0x1d, 1, 0x03, priv);
    } else
        piix_write(1, 0x09, 1, 0x80, priv);
    piix_write(1, 0x20, 1, 0x01, priv);
    piix_write(1, 0x21, 1, 0x00, priv);
    piix_write(1, 0x41, 1, 0x00, priv);
    piix_write(1, 0x43, 1, 0x00, priv);

    ide_pri_disable();
    ide_sec_disable();

    if (dev->type >= 3) {
        piix_write(2, 0x04, 1, 0x00, priv);
        if (dev->type == 5) {
            piix_write(2, 0x10, 1, 0x00, priv);
            piix_write(2, 0x11, 1, 0x00, priv);
            piix_write(2, 0x12, 1, 0x00, priv);
            piix_write(2, 0x13, 1, 0x00, priv);
        } else {
            piix_write(2, 0x20, 1, 0x01, priv);
            piix_write(2, 0x21, 1, 0x00, priv);
            piix_write(2, 0x22, 1, 0x00, priv);
            piix_write(2, 0x23, 1, 0x00, priv);

            piix_write(2, 0xc0, 1, 0x00, priv);
            /* LEGSUP resets to 2000h: the write-1-to-clear statuses cleared,
               USBPIRQDEN set (PIIX3 2.4.14, p. 59 / PDF 59; PIIX4 6.1.12,
               p. 107 / PDF 107). */
            piix_write(2, 0xc1, 1, 0xaf, priv);
        }
    }

    if (dev->type >= 4) {
        piix_write(0, 0xb0, 1, is_pentium ? 0x00 : 0x04, priv);
        piix_write(3, 0x40, 1, 0x01, priv);
        piix_write(3, 0x41, 1, 0x00, priv);
        piix_write(3, 0x5b, 1, 0x00, priv);
        piix_write(3, 0x80, 1, 0x00, priv);
        piix_write(3, 0x90, 1, 0x01, priv);
        piix_write(3, 0x91, 1, 0x00, priv);
        piix_write(3, 0xd2, 1, 0x00, priv);
    }

    sff_set_irq_mode(dev->bm[0], IRQ_MODE_LEGACY);

    if (dev->no_mirq0 || (dev->type >= 4))
        sff_set_irq_mode(dev->bm[1], IRQ_MODE_LEGACY);
    else
        sff_set_irq_mode(dev->bm[1], IRQ_MODE_MIRQ_0);
}

/* BIOSCS# for a read: the MPIIX claims the lower 64K of the BIOS space only
   while BIOSE (4Eh) enables it -- bits 5 and 4 for 0E0000h-0E3FFFh, bit 6 for
   0E4000h-0EFFFFh, with the same alias at FFFE0000h -- and the extended 128K
   at FFFC0000h with bit 7 (82371MX 3.2.10, 4.1.3). A cycle nothing claims
   reads as FFh. The 380D's BIOS enables the lower half for the POST code that
   runs there (BIOSE 78h) and turns it off again at the end of POST (08h) [E:
   register sampling through POST], so after POST the E segment reads FFh [M],
   which EMM386 sees as free upper memory. The top 64K is left selected: the
   BIOS leaves bit 3 set and the PAM shadows it. */
static int
mpiix_bios_read_gate(uint32_t addr, void *priv)
{
    const piix_t  *dev   = (const piix_t *) priv;
    const uint8_t  biose = dev->regs[0][0x4e];
    const uint32_t low   = addr & 0xffff;

    if (((addr >= 0x000e0000) && (addr <= 0x000effff)) || ((addr >= 0xfffe0000) && (addr <= 0xfffeffff)))
        return (low < 0x4000) ? ((biose & 0x30) == 0x30) : !!(biose & 0x40);
    if ((addr >= 0xfffc0000) && (addr <= 0xfffdffff))
        return !!(biose & 0x80);

    return 1;
}

/* BIOSCS# for a write: the PIIX4 asserts it only while XBCS bit 2, BIOSCS#
   Write Protect Enable, is set, and only in the BIOS space the XBCS decodes
   -- the top 64K always, the lower 64K with bit 6, the extended 384K with
   bit 7 and the 1-Meg extended 512K with bit 9 (82371AB 4.1.9, 8.1.3). The
   flash never sees any other write cycle. */
static int
piix4_bios_write_gate(uint32_t addr, void *priv)
{
    const piix_t  *dev  = (const piix_t *) priv;
    const uint16_t xbcs = dev->regs[0][0x4e] | (dev->regs[0][0x4f] << 8);

    if (!(xbcs & 0x0004))
        return 0;

    /* The top 64K: 0F0000h-0FFFFFh and FFFF0000h-FFFFFFFFh. */
    if (((addr >= 0x000f0000) && (addr <= 0x000fffff)) || (addr >= 0xffff0000))
        return 1;
    /* The lower 64K: 0E0000h-0EFFFFh and FFFE0000h-FFFEFFFFh. */
    if ((xbcs & 0x0040) && (((addr >= 0x000e0000) && (addr <= 0x000effff)) || ((addr >= 0xfffe0000) && (addr <= 0xfffeffff))))
        return 1;
    /* Extended BIOS: FFF80000h-FFFDFFFFh. */
    if ((xbcs & 0x0080) && (addr >= 0xfff80000) && (addr <= 0xfffdffff))
        return 1;
    /* 1-Meg Extended BIOS: FFF00000h-FFF7FFFFh. */
    if ((xbcs & 0x0200) && (addr >= 0xfff00000) && (addr <= 0xfff7ffff))
        return 1;

    return 0;
}

static void
piix_close(void *priv)
{
    piix_t *dev = (piix_t *) priv;

    if (dev->type == PIIX_TYPE_MPIIX)
        acpi_sleep_external(NULL, NULL);

    if (flash_bios_write_gate_priv == dev) {
        flash_bios_write_gate      = NULL;
        flash_bios_write_gate_priv = NULL;
    }
    if (flash_bios_read_gate_priv == dev) {
        flash_bios_read_gate      = NULL;
        flash_bios_read_gate_priv = NULL;
    }

    if (dev->type < 4)
        pic_set_irq_callback(NULL, NULL);
    if (piix_ext == dev)
        piix_ext = NULL;

    for (int i = 0; i < (sizeof(dev->io_traps) / sizeof(dev->io_traps[0])); i++)
        io_trap_remove(dev->io_traps[i].trap);

    if (uhci_legsup_kbc_armed(&dev->regs[2][0xc0], 0)) {
        io_set_claim(0x60, NULL, NULL);
        io_set_claim(0x64, NULL, NULL);
    }

    free(dev);
}

static void
piix_speed_changed(void *priv)
{
    piix_t *dev = (piix_t *) priv;
    if (!dev)
        return;

    int to = timer_is_on(&dev->fast_off_timer);

    timer_stop(&dev->fast_off_timer);
    if (to)
        timer_on_auto(&dev->fast_off_timer, ((double) cpu_fast_off_val + 1) * dev->fast_off_period);
}

static void *
piix_init(const device_t *info)
{
    piix_t *dev = (piix_t *) calloc(1, sizeof(piix_t));

    piix_ext = dev;
    
    dev->type = info->local & 0x0f;
    if (dev->type < 4)
        pic_set_irq_callback(piix_irq, dev);
    /* If (dev->type == 4) and (dev->rev & 0x08), then this is PIIX4E. */
    dev->rev        = (info->local >> 4) & 0x0f;
    dev->func_shift = (info->local >> 8) & 0x0f;
    dev->no_mirq0   = (info->local >> 12) & 0x0f;
    dev->func0_id   = (info->local >> 16) & 0xffff;
    dev->no_usb     = !!(info->local & PIIX4_NO_USB);

    pci_add_card(PCI_ADD_SOUTHBRIDGE, piix_read, piix_write, dev, &dev->pci_slot);
    piix_log("PIIX%i: Added to slot: %02X\n", dev->type, dev->pci_slot);
    piix_log("PIIX%i: Added to slot: %02X\n", dev->type, dev->pci_slot);

    /* The BIOS flash's chip select is the PIIX4's; see piix4_bios_write_gate. */
    if (dev->type == 4) {
        flash_bios_write_gate      = piix4_bios_write_gate;
        flash_bios_write_gate_priv = dev;
    }

    if (dev->type == PIIX_TYPE_MPIIX) {
        flash_bios_read_gate      = mpiix_bios_read_gate;
        flash_bios_read_gate_priv = dev;
        /* The one PIO-only IDE channel; its decode stays off until IDETIM enables it. */
        device_add(&ide_pci_device);
        timer_add(&dev->swsmi_timer, mpiix_swsmi_expire, dev, 0);
    } else {
        dev->bm[0] = device_add_inst(&sff8038i_device, 1);
        dev->bm[1] = device_add_inst(&sff8038i_device, 2);
    }
    if ((dev->type == 1) && (dev->rev == 2)) {
        /* PIIX rev. 02 has faulty bus mastering on real hardware,
           so set our devices IDE devices to force ATA-3 (no DMA). */
        ide_board_set_force_ata3(0, 1);
        ide_board_set_force_ata3(1, 1);
    }

    if (dev->type != PIIX_TYPE_MPIIX) {
        sff_set_irq_mode(dev->bm[0], IRQ_MODE_LEGACY);

        if (dev->no_mirq0 || (dev->type >= 4))
            sff_set_irq_mode(dev->bm[1], IRQ_MODE_LEGACY);
        else
            sff_set_irq_mode(dev->bm[1], IRQ_MODE_MIRQ_0);
    }

    if ((dev->type >= 3) && !dev->no_usb) {
        dev->usb   = device_add(&usb_device);
        if (dev->type <= 4)
            uhci_set_irq_handler(dev->usb, piix_usb_irq, dev);
        else {
            ohci_set_irq_handler(dev->usb, slc90e66_usb_irq, dev);
            ohci_set_smi_handler(dev->usb, slc90e66_usb_smi, dev);
        }
    }

    if (dev->type == PIIX_TYPE_MPIIX) {
        /* No NVR, ACPI or fast-off timer: its power management is mpiix_write_reg(). */
    } else if (dev->type > 3) {
        if (info->local & PIIX4_NVR_AMI_1995J)
            dev->nvr   = device_add_params(&nvr_at_device, (void *) (uintptr_t) NVR_PIIX4_AMI_1995J);
        else if (info->local & PIIX4_NVR_AMI_1995)
            dev->nvr   = device_add_params(&nvr_at_device, (void *) (uintptr_t) NVR_PIIX4_AMI_1995);
        else
            dev->nvr   = device_add_params(&nvr_at_device, (void *) (uintptr_t) NVR_PIIX4);
        dev->smbus = device_add(&piix4_smbus_device);

        dev->acpi = device_add(&acpi_intel_device);
        acpi_set_slot(dev->acpi, dev->pci_slot);
        acpi_set_nvr(dev->acpi, dev->nvr);
        /*
           TriGem Richmond:
           - Bit 5: Manufacturing jumper, must be set;
           - Bit 4: CMOS clear jumper, must be clear;
           - Bit 0: Password switch, must be clear.
         */
        if (machines[machine].init == machine_at_richmond_init)
            acpi_set_gpireg2_default(dev->acpi, 0xee);
        /* Dell OptiPlex E1: Bit 4 must be cleared to disable FVS
           mode when the onboard ATi Rage IIc graphics is used. */
        else if (machines[machine].init == machine_at_optiplexe1_init)
            acpi_set_gpireg2_default(dev->acpi, 0xcd);
        else
            acpi_set_gpireg2_default(dev->acpi, (dev->type > 4) ? 0xf1 : 0xdd);
        acpi_set_trap_update(dev->acpi, piix_trap_update, dev);
        if (dev->type > 4)
            acpi_set_usb_sts_w1c(dev->acpi, 1);
        /* The 82371AB's throttling, before the PIIX4E's (PIIX4
           specification update nos. 13 and 14, pp. 16-17). */
        else if (!(dev->rev & 0x08))
            acpi_set_piix4_ab(dev->acpi, 1);

        dev->ddma = device_add(&ddma_device);
    } else
        timer_add(&dev->fast_off_timer, piix_fast_off_count, dev, 0);

    piix_reset_hard(dev);
    piix_log("Maximum function: %i\n", dev->max_func);
    cpu_fast_off_flags = 0x00000000;
    if (dev->type < 4) {
        cpu_fast_off_val   = dev->regs[0][0xa8];
        cpu_fast_off_count = cpu_fast_off_val + 1;
        cpu_register_fast_off_handler(&dev->fast_off_timer);
    } else
        cpu_fast_off_val = cpu_fast_off_count = 0;

    /* On PIIX4, PIIX4E, and SMSC, APM is added by the ACPI device. */
    if ((dev->type < 4) || (dev->type == PIIX_TYPE_MPIIX)) {
        dev->apm = device_add(&apm_pci_device);
        /* APM intercept handler to update PIIX/PIIX3 and PIIX4/4E/SMSC ACPI SMI status on APM SMI. */
        io_sethandler(0x00b2, 0x0001, NULL, NULL, NULL, piix_apm_out, NULL, NULL, dev);
    }

    dev->port_92 = device_add(&port_92_pci_device);

    if (cpu_busspeed > 50000000)
        cpu_set_isa_pci_div(4);
    else
        cpu_set_isa_pci_div(3);

    if (dev->type > 1)
        dma_alias_set();
    else
        dma_alias_set_piix();

    if ((dev->type < 4) || (dev->type == PIIX_TYPE_MPIIX))
        pci_enable_mirq(0);
    if (dev->type < 3)
        pci_enable_mirq(1);

    /* Applies IDETIM, the chip selects and the SMI gate now that the APM device exists. */
    if (dev->type == PIIX_TYPE_MPIIX)
        piix_reset(dev);

#if 0
    device_add(&i8254_sec_device);
#endif

    return dev;
}

const device_t piix_device = {
    .name          = "Intel 82371FB (PIIX)",
    .internal_name = "piix",
    .flags         = DEVICE_PCI,
    .local         = 0x122e0101,
    .init          = piix_init,
    .close         = piix_close,
    .reset         = piix_reset,
    .available     = NULL,
    .speed_changed = piix_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t piix_no_mirq_device = {
    .name          = "Intel 82371FB (PIIX) (No MIRQ)",
    .internal_name = "piix_no_mirq",
    .flags         = DEVICE_PCI,
    .local         = 0x122e1101,
    .init          = piix_init,
    .close         = piix_close,
    .reset         = piix_reset,
    .available     = NULL,
    .speed_changed = piix_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t piix_rev02_device = {
    .name          = "Intel 82371FB (PIIX) (Faulty BusMastering!!)",
    .internal_name = "piix_rev02",
    .flags         = DEVICE_PCI,
    .local         = 0x122e0121,
    .init          = piix_init,
    .close         = piix_close,
    .reset         = piix_reset,
    .available     = NULL,
    .speed_changed = piix_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t piix3_device = {
    .name          = "Intel 82371SB (PIIX3)",
    .internal_name = "piix3",
    .flags         = DEVICE_PCI,
    .local         = 0x70000413,
    .init          = piix_init,
    .close         = piix_close,
    .reset         = piix_reset,
    .available     = NULL,
    .speed_changed = piix_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t piix3_ioapic_device = {
    .name          = "Intel 82371SB (PIIX3) (Boards with I/O APIC)",
    .internal_name = "piix3_ioapic",
    .flags         = DEVICE_PCI,
    .local         = 0x70001413,
    .init          = piix_init,
    .close         = piix_close,
    .reset         = piix_reset,
    .available     = NULL,
    .speed_changed = piix_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t piix4_device = {
    .name          = "Intel 82371AB/EB (PIIX4/PIIX4E)",
    .internal_name = "piix4",
    .flags         = DEVICE_PCI,
    .local         = 0x71100004,
    .init          = piix_init,
    .close         = piix_close,
    .reset         = piix_reset,
    .available     = NULL,
    .speed_changed = piix_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t piix4e_device = {
    .name          = "Intel 82371EB (PIIX4E)",
    .internal_name = "piix4e",
    .flags         = DEVICE_PCI,
    .local         = 0x71100094,
    .init          = piix_init,
    .close         = piix_close,
    .reset         = piix_reset,
    .available     = NULL,
    .speed_changed = piix_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t slc90e66_device = {
    .name          = "SMSC SLC90E66 (Victory66)",
    .internal_name = "slc90e66",
    .flags         = DEVICE_PCI,
    .local         = 0x94600005,
    .init          = piix_init,
    .close         = piix_close,
    .reset         = piix_reset,
    .available     = NULL,
    .speed_changed = piix_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t mpiix_device = {
    .name          = "Intel 82371MX (MPIIX)",
    .internal_name = "mpiix",
    .flags         = DEVICE_PCI,
    .local         = 0x12340036 | PIIX4_NO_USB, /* ID 8086:1234, stepping 3 */
    .init          = piix_init,
    .close         = piix_close,
    .reset         = piix_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
