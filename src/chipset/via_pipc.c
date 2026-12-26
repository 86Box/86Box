/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the VIA PIPC southbridges.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2016-2020 Miran Grca.
 *          Copyright 2020-2021 RichardG.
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
#include <86box/scsi_device.h>
#include <86box/dma.h>
#include <86box/io.h>
#include <86box/device.h>
#include <86box/apm.h>
#include <86box/mem.h>
#include <86box/timer.h>
#include <86box/nvr.h>
#include <86box/acpi.h>
#include <86box/ddma.h>
#include <86box/pci.h>
#include <86box/pic.h>
#include <86box/plat_fallthrough.h>
#include <86box/plat_unused.h>
#include <86box/port_92.h>
#include <86box/hdc.h>
#include <86box/hdc_ide.h>
#include <86box/hdc_ide_sff8038i.h>
#include <86box/keyboard.h>
#include <86box/usb.h>
#include <86box/machine.h>
#include <86box/smbus.h>
#include <86box/chipset.h>
#include <86box/sio.h>
#include <86box/hwm.h>
#include <86box/gameport.h>
#include <86box/sound.h>
#include <86box/snd_ac97.h>
#include <86box/snd_sb.h>
#include <86box/nmi.h>

/* Most revision numbers (PCI-ISA bridge or otherwise) were lifted from PCI device
   listings on forums, as VIA's datasheets are not very helpful regarding those. */
#define VIA_PIPC_586A         0x05862500
#define VIA_PIPC_586B         0x05864700
#define VIA_PIPC_586          0x0586
#define VIA_PIPC_596A         0x05960900
#define VIA_PIPC_596B         0x05962300
#define VIA_PIPC_596          0x0596
#define VIA_PIPC_686A         0x06861400
#define VIA_PIPC_686B         0x06864000
#define VIA_PIPC_8231         0x82311000

#define VIA_PIPC_FM_EMULATION 1

enum {
    TRAP_DRQ = 0,
    TRAP_PIRQ,
    TRAP_PIDE_MAIN,
    TRAP_PIDE_SIDE,
    TRAP_SIDE_MAIN,
    TRAP_SIDE_SIDE,
    TRAP_FLP_MAIN,
    TRAP_FLP_SIDE,
    TRAP_COM1,
    TRAP_COM3,
    TRAP_COM2,
    TRAP_COM4,
    TRAP_LPT1,
    TRAP_LPT2,
    TRAP_VGA,
    TRAP_KBC,
    TRAP_AUD_MIDI_0,
    TRAP_AUD_MIDI_1,
    TRAP_AUD_MIDI_2,
    TRAP_AUD_MIDI_3,
    TRAP_AUD_SB_0,
    TRAP_AUD_SB_1,
    TRAP_AUD_SB_2,
    TRAP_AUD_SB_3,
    TRAP_AUD_GAME,
    TRAP_AUD_WSS_0,
    TRAP_AUD_WSS_1,
    TRAP_AUD_WSS_2,
    TRAP_AUD_WSS_3,
    TRAP_GR0,
    TRAP_GR1,
    TRAP_GR2,
    TRAP_GR3,
    TRAP_MAX
};

typedef struct {
    struct _pipc_ *dev;
    void          *trap;
    uint32_t      *sts_reg;
    uint32_t      *en_reg;
    uint32_t       mask;
} pipc_io_trap_t;

typedef struct _pipc_ {
    uint8_t  max_func;
    uint8_t  max_pcs;
    uint8_t  pci_slot;
    uint8_t  pad;

    uint8_t pci_isa_regs[256];
    uint8_t ide_regs[256];
    uint8_t usb_regs[2][256];
    uint8_t power_regs[256];
    uint8_t ac97_regs[2][256];
    uint8_t fmnmi_regs[4];
    uint8_t fmnmi_status;

    uint32_t local;

    sff8038i_t    *bm[2];
    nvr_t         *nvr;
    int            nvr_enabled;
    ddma_t        *ddma;
    smbus_piix4_t *smbus;
    usb_t         *usb[2];
    uint8_t        usb_irq_level[2];
    uint8_t        usb_irq_state[2];
    uint8_t        usb_irq_line[2]; /* IRQ driven now, 0xff = none */
    uint8_t        usb_smi_level[2]; /* legacy USB event sources last seen */
    uint8_t        usb_a20[2];       /* LEGSUP A20GATE pass-through position */

    acpi_t        *acpi;
    pipc_io_trap_t io_traps[TRAP_MAX];

    pc_timer_t     gp_timer[2];

    void    *gameport;
    void    *ac97;
    void    *sio;
    void    *hwm;
    void    *ioapic; /* the 686A/B's internal I/O APIC, where the board uses it */
    uint8_t  apic_irq_state; /* Rx58's sources asserted, in its bit order */
    uint32_t apic_irq_pins;  /* the APIC[23:16] inputs they drive */
    sb_t    *sb;
    void    *src_snd;
    uint16_t midigame_base;
    uint16_t sb_base;
    uint16_t fmnmi_base;
} pipc_t;

#ifdef ENABLE_PIPC_LOG
int pipc_do_log = ENABLE_PIPC_LOG;

static void
pipc_log(const char *fmt, ...)
{
    va_list ap;

    if (pipc_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define pipc_log(fmt, ...)
#endif

static void    pipc_sgd_handlers(pipc_t *dev, uint8_t modem);
static void    pipc_codec_handlers(pipc_t *dev, uint8_t modem);
static void    pipc_sb_handlers(pipc_t *dev, uint8_t modem);
static uint8_t pipc_read(int func, int addr, int len, void *priv);
static void    pipc_write(int func, int addr, int len, uint8_t val, void *priv);

static void
pipc_io_trap_pact(UNUSED(const uint16_t size), UNUSED(const uint16_t port), UNUSED(const uint8_t write), UNUSED(const uint8_t val), void *priv)
{
    pipc_io_trap_t *trap = (pipc_io_trap_t *) priv;

    if (*(trap->en_reg) & trap->mask) {
        *(trap->sts_reg) |= trap->mask;
        trap->dev->acpi->regs.glbsts |= 0x0001;
        if (trap->dev->acpi->regs.glben & 0x0001)
            acpi_raise_smi(trap->dev->acpi, 1);
    }
}

static void
pipc_io_trap_glb(UNUSED(const uint16_t size), UNUSED(const uint16_t port), const uint8_t write, UNUSED(const uint8_t val), void *priv)
{
    pipc_io_trap_t *trap = (pipc_io_trap_t *) priv;

    if (*(trap->en_reg) & trap->mask) {
        *(trap->sts_reg) |= trap->mask;
        if (trap->dev->local >= VIA_PIPC_686A) {
            if (write)
                trap->dev->acpi->regs.extsmi_val |= 0x1000;
            else
                trap->dev->acpi->regs.extsmi_val &= ~0x1000;
        }
        acpi_raise_smi(trap->dev->acpi, 1);
    }
}

/*
   Function 0 Rx48 bit 2 disables USB function 2 and Rx85 bit 4 function 3;
   a disabled function decodes no I/O, masters nothing and drives no IRQ.
 */
static int
pipc_usb_disabled(const pipc_t *dev, int n)
{
    return n ? !!(dev->pci_isa_regs[0x85] & 0x10) : !!(dev->pci_isa_regs[0x48] & 0x04);
}

static void pipc_apic_irq_set(pipc_t *dev, int src, int set);

/* The UHCI interrupt goes straight to the ISA IRQ named by bits 3-0 of its
   own Interrupt Line (Rx3C), not through a PIRQ line. 0 is off and 2 is
   reserved. Fh is IRQ15 on the 586B (VT82C586B p. 38 / PDF 44) and off on
   the 596B and later (VT82C596B p. 55 / PDF 61; VT82C686A p. 76 / PDF 82);
   the 586A data sheet does not describe the field. */
static void
pipc_usb_update_irq(pipc_t *dev, int n)
{
    uint8_t irq = dev->usb_regs[n][0x3c] & 0x0f;

    /* With Function 0 Rx58 bit n set, the same interrupt also drives
       APIC[16 + Rx3C bits 2-0] on the 686A/B's own I/O APIC (VT82C686A
       p. 59 / PDF 65; see pipc_apic_irq_line). */
    pipc_apic_irq_set(dev, n, dev->usb_irq_level[n] && !pipc_usb_disabled(dev, n));

    if (!dev->usb_irq_level[n] || pipc_usb_disabled(dev, n) || (irq == 0x00) || (irq == 0x02) || ((irq == 0x0f) && (dev->local > VIA_PIPC_586B)))
        irq = 0xff;

    if (irq == dev->usb_irq_line[n])
        return;
    if (dev->usb_irq_line[n] != 0xff)
        pci_clear_dirq(dev->usb_irq_line[n], &dev->usb_irq_state[n]);
    if (irq != 0xff)
        pci_set_dirq(irq, &dev->usb_irq_state[n]);
    dev->usb_irq_line[n] = irq;
}

/* The VIA data sheets list Legacy Support C1-C0 only as "UHCI v1.1
   Compliant", 2000h (VT82C586B p. 39 / PDF 45), so it is the UHCI 1.1
   s5.2.1 register (p. 39-40 / PDF 45-46): USBIRQS (bit 12) shows the USB
   interrupt. A new legacy USB event (the interrupt with USBSMIEN, an enabled
   keyboard trap, or A20PTS with SMIEPTE) sets PM Global Status LEG_USB_STS
   (bit 4) and asserts SMI# when Global Enable LEG_USB_EN (bit 4) is set
   (VT82C586B p. 50 / PDF 56). No event is raised during an A20GATE
   pass-through sequence. */
static void
pipc_usb_update_legacy(pipc_t *dev, int n)
{
    uint8_t sources = pipc_usb_disabled(dev, n) ? 0x00 : uhci_legsup_event(&dev->usb_regs[n][0xc0], dev->usb_irq_level[n]);
    uint8_t event   = (sources & ~dev->usb_smi_level[n]) && !(dev->usb_regs[n][0xc0] & 0x40);

    if (dev->usb_irq_level[n])
        dev->usb_regs[n][0xc1] |= 0x10;
    else
        dev->usb_regs[n][0xc1] &= ~0x10;

    if (event && (dev->acpi != NULL)) {
        dev->acpi->regs.glbsts |= 0x0010;
        if (dev->acpi->regs.glben & 0x0010)
            acpi_raise_smi(dev->acpi, 1);
    }
    dev->usb_smi_level[n] = sources;
}

/* Rx41 bit 1 set keeps the A20GATE sequence's final 64h <- FFh write from
   the 8042. Bit 2, "Trap Option", sets the 60h/64h trap statuses without
   checking their enable bits when 0 on the 586A/B (VT82C586A p. 35 /
   PDF 41; VT82C586B p. 39 / PDF 45) and when 1 on the 596B and later
   (VT82C596B p. 56 / PDF 62; VT82C686A p. 77 / PDF 83). */
static int
pipc_usb_kbc_opts(const pipc_t *dev, int n)
{
    uint8_t rx41 = dev->usb_regs[n][0x41];
    int     opts = (rx41 & 0x02) ? UHCI_LEGSUP_A20_FF_TRAPPED : 0;

    if ((dev->local <= VIA_PIPC_586B) ? !(rx41 & 0x04) : !!(rx41 & 0x04))
        opts |= UHCI_LEGSUP_STATUS_ALWAYS;

    return opts;
}

/* LEGSUP keyboard controller traps: a cycle trapped by either UHCI never
   reaches the 8042, and the SMI handler stands in for it (UHCI 1.1 s5.2.2,
   p. 41 / PDF 47). */
static int
pipc_usb_kbc_claim(uint16_t port, uint8_t write, uint8_t val, void *priv)
{
    pipc_t *dev     = (pipc_t *) priv;
    int     trapped = 0;

    for (int n = 0; n < 2; n++) {
        if ((dev->usb[n] == NULL) || pipc_usb_disabled(dev, n))
            continue;
        if (uhci_legsup_kbc_cycle(&dev->usb_regs[n][0xc0], &dev->usb_a20[n], port, write, val, pipc_usb_kbc_opts(dev, n))) {
            trapped = 1;
        }
        pipc_usb_update_legacy(dev, n);
    }

    return trapped;
}

static void
pipc_usb_update_kbc_claim(pipc_t *dev)
{
    int armed = 0;

    for (int n = 0; n < 2; n++) {
        if ((dev->usb[n] != NULL) && !pipc_usb_disabled(dev, n) &&
            uhci_legsup_kbc_armed(&dev->usb_regs[n][0xc0], pipc_usb_kbc_opts(dev, n)))
            armed = 1;
    }

    io_set_claim(0x60, armed ? pipc_usb_kbc_claim : NULL, dev);
    io_set_claim(0x64, armed ? pipc_usb_kbc_claim : NULL, dev);
}

static void
pipc_usb_irq(pipc_t *dev, int n, int level)
{
    dev->usb_irq_level[n] = !!level;
    pipc_usb_update_irq(dev, n);
    pipc_usb_update_legacy(dev, n);
}

static void
pipc_usb0_irq(void *priv, int level)
{
    pipc_usb_irq((pipc_t *) priv, 0, level);
}

static void
pipc_usb1_irq(void *priv, int level)
{
    pipc_usb_irq((pipc_t *) priv, 1, level);
}

/* The 686A (CG silicon) and the 686B have an I/O APIC of their own
   (VT82C686A data sheet 1.82 and VT82C686B data sheet 1.8, p. 116). */
static int
pipc_has_ioapic(const pipc_t *dev)
{
    return (dev->local == VIA_PIPC_686A) || (dev->local == VIA_PIPC_686B);
}

/* Rx58, External APIC IRQ Output Control: each bit sends an on-chip
   interrupt to APIC[23:16], the input picked by the low three bits of its
   function's Interrupt Line, or for ACPI of F4 Rx42 (VT82C686A data sheet
   1.82, p. 58; the 686B's is the same). Bit 0 is USB ports 0-1 (function
   2), bit 1 USB ports 2-3 (function 3), bit 2 AC97, bit 3 MC97, bit 4
   ACPI. The interrupt still goes where its function's own steering sends
   it, too. */
static uint8_t
pipc_apic_irq_line(const pipc_t *dev, int src)
{
    switch (src) {
        case 0:
        case 1:
            return dev->usb_regs[src][0x3c];
        case 2:
        case 3:
            return dev->ac97_regs[src - 2][0x3c];
        default:
            return dev->power_regs[0x42];
    }
}

static void
pipc_apic_irq_update(pipc_t *dev)
{
    uint32_t pins = 0;
    uint32_t changed;

    if (!pipc_has_ioapic(dev) || (dev->ioapic == NULL))
        return;

    for (int src = 0; src < 5; src++) {
        if ((dev->pci_isa_regs[0x58] & dev->apic_irq_state) & (1 << src))
            pins |= 1u << (16 + (pipc_apic_irq_line(dev, src) & 0x07));
    }

    changed = pins ^ dev->apic_irq_pins;
    dev->apic_irq_pins = pins;
    for (uint8_t pin = 16; pin < 24; pin++) {
        if (changed & (1u << pin))
            ioapic_chip_irq(dev->ioapic, pin, !!(pins & (1u << pin)));
    }
}

static void
pipc_apic_irq_set(pipc_t *dev, int src, int set)
{
    if (set)
        dev->apic_irq_state |= (1 << src);
    else
        dev->apic_irq_state &= ~(1 << src);
    pipc_apic_irq_update(dev);
}

static void
pipc_ac97_irq(void *priv, int modem, int set)
{
    pipc_apic_irq_set((pipc_t *) priv, 2 + !!modem, set);
}

static void
pipc_acpi_sci(void *priv, int set)
{
    pipc_apic_irq_set((pipc_t *) priv, 4, set);
}

/*
   One UHCI function's configuration space at its defaults, as at power-on
   and on PCIRST#; LEGSUP back at 2000h disarms the keyboard traps.
 */
static void
pipc_usb_reset_regs(pipc_t *dev, int i)
{
    memset(dev->usb_regs[i], 0, 256);

    dev->usb_regs[i][0x00] = 0x06;
    dev->usb_regs[i][0x01] = 0x11;
    dev->usb_regs[i][0x02] = 0x38;
    dev->usb_regs[i][0x03] = 0x30;
    dev->usb_regs[i][0x04] = 0x00;
    dev->usb_regs[i][0x05] = 0x00;
    dev->usb_regs[i][0x06] = 0x00;
    dev->usb_regs[i][0x07] = 0x02;
    switch (dev->local) {
        case VIA_PIPC_586A:
        case VIA_PIPC_586B:
        case VIA_PIPC_596A:
            dev->usb_regs[i][0x08] = 0x02;
            break;

        case VIA_PIPC_596B:
            dev->usb_regs[i][0x08] = 0x08;
            break;

        case VIA_PIPC_686A:
            dev->usb_regs[i][0x08] = 0x06;
            break;

        case VIA_PIPC_686B:
            dev->usb_regs[i][0x08] = 0x1a;
            break;

        case VIA_PIPC_8231:
            dev->usb_regs[i][0x08] = 0x1e;
            break;
        default:
            break;
    }

    dev->usb_regs[i][0x0a] = 0x03;
    dev->usb_regs[i][0x0b] = 0x0c;
    dev->usb_regs[i][0x0d] = 0x16;
    dev->usb_regs[i][0x20] = 0x01;
    dev->usb_regs[i][0x21] = 0x03;
    if (dev->local == VIA_PIPC_686B)
        dev->usb_regs[i][0x34] = 0x80;
    dev->usb_regs[i][0x3d] = 0x04;

    dev->usb_regs[i][0x60] = 0x10;
    if (dev->local >= VIA_PIPC_686A) {
        dev->usb_regs[i][0x80] = 0x01;
        dev->usb_regs[i][0x82] = 0x02;
    }
    dev->usb_regs[i][0xc1] = 0x20;
    dev->usb_smi_level[i]  = 0;
    if (dev->usb[i] != NULL)
        uhci_set_babble_keep_port(dev->usb[i], 0);
    pipc_usb_update_irq(dev, i);
    pipc_usb_update_legacy(dev, i);
}

static void
pipc_reset_hard(void *priv)
{
    int i;

    pipc_log("PIPC: reset_hard()\n");

    pipc_t  *dev      = (pipc_t *) priv;

    sff_bus_master_reset(dev->bm[0]);
    sff_bus_master_reset(dev->bm[1]);

    memset(dev->pci_isa_regs, 0, 256);
    memset(dev->ide_regs, 0, 256);
    memset(dev->usb_regs, 0, 512);
    memset(dev->power_regs, 0, 256);
    memset(dev->ac97_regs, 0, 512);

    /* PCI-ISA bridge registers. */
    dev->pci_isa_regs[0x00] = 0x06;
    dev->pci_isa_regs[0x01] = 0x11;
    dev->pci_isa_regs[0x02] = dev->local >> 16;
    dev->pci_isa_regs[0x03] = dev->local >> 24;
    dev->pci_isa_regs[0x04] = (dev->local <= VIA_PIPC_586B) ? 0x0f : 0x87;
    dev->pci_isa_regs[0x07] = 0x02;
    dev->pci_isa_regs[0x08] = dev->local >> 8;
    dev->pci_isa_regs[0x0a] = 0x01;
    dev->pci_isa_regs[0x0b] = 0x06;
    dev->pci_isa_regs[0x0e] = 0x80;

    dev->pci_isa_regs[0x48] = 0x01;
    dev->pci_isa_regs[0x4a] = 0x04;
    dev->pci_isa_regs[0x4f] = 0x03;

    /* 686A/B default value does not line up with default bits */
    dev->pci_isa_regs[0x50] = (dev->local >= VIA_PIPC_686A) ? 0x0e : 0x24;
    dev->pci_isa_regs[0x59] = 0x04;
    if (dev->local >= VIA_PIPC_686A)
        dev->pci_isa_regs[0x5a] = dev->pci_isa_regs[0x5f] = 0x04;
    /* "Offset 77 - GPIO Control 4 Control (10h)": the Internal APIC Enable
       is set out of reset (VT82C686A data sheet 1.82 and VT82C686B data
       sheet 1.8, p. 62). */
    if (pipc_has_ioapic(dev)) {
        dev->pci_isa_regs[0x77] = 0x10;
        ioapic_set_window_enabled(dev->ioapic, 1);
    }

    dma_e = 0x00;
    for (i = 0; i < 8; i++) {
        dma[i].ab &= 0xffff000f;
        dma[i].ac &= 0xffff000f;
    }

    pic_set_shadow(0);

    dev->max_pcs = (dev->local >= VIA_PIPC_686A) ? 3 : 1;

    /* IDE registers. */
    dev->max_func++;
    dev->ide_regs[0x00] = 0x06;
    dev->ide_regs[0x01] = 0x11;
    dev->ide_regs[0x02] = 0x71;
    dev->ide_regs[0x03] = 0x05;
    dev->ide_regs[0x04] = 0x80;
    dev->ide_regs[0x06] = (dev->local == VIA_PIPC_686A) ? 0x90 : 0x80;
    dev->ide_regs[0x07] = 0x02;
    dev->ide_regs[0x08] = (dev->local == VIA_PIPC_596B) ? 0x10 : 0x06; /* only 596B has rev 0x10? */
    dev->ide_regs[0x09] = 0x85;
    dev->ide_regs[0x0a] = 0x01;
    dev->ide_regs[0x0b] = 0x01;

    dev->ide_regs[0x10] = 0xf1;
    dev->ide_regs[0x11] = 0x01;
    dev->ide_regs[0x14] = 0xf5;
    dev->ide_regs[0x15] = 0x03;
    dev->ide_regs[0x18] = 0x71;
    dev->ide_regs[0x19] = 0x01;
    dev->ide_regs[0x1c] = 0x75;
    dev->ide_regs[0x1d] = 0x03;
    dev->ide_regs[0x20] = 0x01;
    dev->ide_regs[0x21] = 0xcc;
    if (dev->local >= VIA_PIPC_686A)
        dev->ide_regs[0x34] = 0xc0;
    dev->ide_regs[0x3c] = 0x0e;

    if (dev->local <= VIA_PIPC_586B)
        dev->ide_regs[0x40] = 0x04;
    dev->ide_regs[0x41] = (dev->local == VIA_PIPC_686B) ? 0x06 : 0x02;
    dev->ide_regs[0x42] = 0x09;
    dev->ide_regs[0x43] = (dev->local >= VIA_PIPC_686A) ? 0x0a : 0x3a;
    dev->ide_regs[0x44] = 0x68;
    if (dev->local == VIA_PIPC_686B)
        dev->ide_regs[0x45] = 0x20;
    else if (dev->local >= VIA_PIPC_8231)
        dev->ide_regs[0x45] = 0x03;
    dev->ide_regs[0x46] = 0xc0;
    dev->ide_regs[0x48] = 0xa8;
    dev->ide_regs[0x49] = 0xa8;
    dev->ide_regs[0x4a] = 0xa8;
    dev->ide_regs[0x4b] = 0xa8;
    dev->ide_regs[0x4c] = 0xff;
    if (dev->local != VIA_PIPC_686B)
        dev->ide_regs[0x4e] = dev->ide_regs[0x4f] = 0xff;
    dev->ide_regs[0x50] = dev->ide_regs[0x51] = dev->ide_regs[0x52] = dev->ide_regs[0x53] = ((dev->local == VIA_PIPC_686A) || (dev->local == VIA_PIPC_686B)) ? 0x07 : 0x03;
    if (dev->local >= VIA_PIPC_596A)
        dev->ide_regs[0x54] = ((dev->local == VIA_PIPC_686A) || (dev->local == VIA_PIPC_686B)) ? 0x04 : 0x06;

    dev->ide_regs[0x61] = 0x02;
    dev->ide_regs[0x69] = 0x02;

    if (dev->local >= VIA_PIPC_686A) {
        dev->ide_regs[0xc0] = 0x01;
        dev->ide_regs[0xc2] = 0x02;
    }

    /* USB registers. */
    for (i = 0; i <= (dev->local >= VIA_PIPC_686A); i++) {
        dev->max_func++;
        pipc_usb_reset_regs(dev, i);
    }
    pipc_usb_update_kbc_claim(dev);

    /* Power management registers. */
    if (dev->acpi) {
        dev->max_func++;
        dev->power_regs[0x00] = 0x06;
        dev->power_regs[0x01] = 0x11;
        if (dev->local >= VIA_PIPC_8231) {
            /* The VT8231 preliminary datasheet lists *two* inaccurate
               device IDs (3068 and 3057). Real dumps have 8235. */
            dev->power_regs[0x02] = 0x35;
            dev->power_regs[0x03] = 0x82;
        } else {
            if (dev->local <= VIA_PIPC_586B)
                dev->power_regs[0x02] = 0x40;
            else if (dev->local <= VIA_PIPC_596B)
                dev->power_regs[0x02] = 0x50;
            else
                dev->power_regs[0x02] = 0x57;
            dev->power_regs[0x03] = 0x30;
        }
        dev->power_regs[0x04] = 0x00;
        dev->power_regs[0x05] = 0x00;
        dev->power_regs[0x06] = (dev->local == VIA_PIPC_686B) ? 0x90 : 0x80;
        dev->power_regs[0x07] = 0x02;
        switch (dev->local) {
            case VIA_PIPC_586B:
            case VIA_PIPC_686A:
            case VIA_PIPC_8231:
                dev->power_regs[0x08] = 0x10;
                break;

            case VIA_PIPC_596A:
                dev->power_regs[0x08] = 0x20;
                break;

            case VIA_PIPC_596B:
                dev->power_regs[0x08] = 0x30;
                break;

            case VIA_PIPC_686B:
                dev->power_regs[0x08] = 0x40;
                break;

            default:
                break;
        }
        if (dev->local == VIA_PIPC_686B)
            dev->power_regs[0x34] = 0x68;
        dev->power_regs[0x40] = 0x20;

        dev->power_regs[0x42] = ((dev->local >> 16) == VIA_PIPC_586) ? 0x00 : 0x50;
        acpi_set_irq_line(dev->acpi, 0x00);
        acpi_set_via_pri_irq(dev->acpi, 0x0000);

        dev->power_regs[0x48] = 0x01;

        if (dev->local == VIA_PIPC_686B) {
            dev->power_regs[0x68] = 0x01;
            dev->power_regs[0x6a] = 0x02;
        }

        if (dev->local >= VIA_PIPC_686A)
            dev->power_regs[0x70] = 0x01;

        if (dev->local == VIA_PIPC_596A)
            dev->power_regs[0x80] = 0x01;
        else if (dev->local >= VIA_PIPC_596B)
            dev->power_regs[0x90] = 0x01;

        /* Set up PCS I/O traps. */
        pipc_io_trap_t *trap;
        for (i = 0; i <= dev->max_pcs; i++) {
            trap       = &dev->io_traps[TRAP_GR0 + i];
            trap->dev  = dev;
            trap->trap = io_trap_add(pipc_io_trap_glb, trap);
            if (i & 2) {
                trap->sts_reg = (uint32_t *) &dev->acpi->regs.extiotrapsts;
                trap->en_reg  = (uint32_t *) &dev->acpi->regs.extiotrapen;
                trap->mask    = 0x01 << (i & 1);
            } else {
                trap->sts_reg = &dev->acpi->regs.glbsts;
                trap->en_reg  = &dev->acpi->regs.glben;
                trap->mask    = 0x4000 << i;
            }
        }
    }

    /* AC97/MC97 registers. */
    if (dev->local >= VIA_PIPC_686A) {
        for (i = 0; i <= 1; i++) {
            dev->max_func++;
            dev->ac97_regs[i][0x00] = 0x06;
            dev->ac97_regs[i][0x01] = 0x11;
            dev->ac97_regs[i][0x02] = 0x58 + (0x10 * i);
            dev->ac97_regs[i][0x03] = 0x30;
            dev->ac97_regs[i][0x06] = 0x10 * (1 - i);
            dev->ac97_regs[i][0x07] = 0x02;
            switch (dev->local) {
                case VIA_PIPC_686A:
                    dev->ac97_regs[i][0x08] = (i == 0) ? 0x12 : 0x01;
                    break;

                case VIA_PIPC_686B:
                    dev->ac97_regs[i][0x08] = (i == 0) ? 0x50 : 0x30;
                    break;

                case VIA_PIPC_8231:
                    dev->ac97_regs[i][0x08] = (i == 0) ? 0x40 : 0x20;
                    break;

                default:
                    break;
            }

            if (i == 0) {
                dev->ac97_regs[i][0x0a] = 0x01;
                dev->ac97_regs[i][0x0b] = 0x04;
            } else {
                dev->ac97_regs[i][0x0a] = 0x80;
                dev->ac97_regs[i][0x0b] = 0x07;
            }

            dev->ac97_regs[i][0x10] = 0x01;
            if (i == 0) {
                dev->ac97_regs[i][0x14] = 0x01;
                dev->ac97_regs[i][0x18] = 0x01;
            }
            dev->ac97_regs[i][0x1c] = 0x01;

            if (i == 0) {
                dev->ac97_regs[i][0x34] = 0xc0;

                dev->ac97_regs[i][0xc0] = 0x01;
                dev->ac97_regs[i][0xc1] = 0x00;
                dev->ac97_regs[i][0xc2] = 0x03;
                dev->ac97_regs[i][0xc3] = 0x00;

                dev->ac97_regs[i][0xc4] = 0x00;
                dev->ac97_regs[i][0xc5] = 0x00;
                dev->ac97_regs[i][0xc6] = 0x00;
                dev->ac97_regs[i][0xc7] = 0x00;
            }

            dev->ac97_regs[i][0x3d] = 0x03;

            if (i == 0) {
                dev->ac97_regs[i][0x40] = 0x01;
                dev->ac97_regs[i][0x43] = 0x1c;
                dev->ac97_regs[i][0x48] = 0x01;
                /* Game port base 200h. The VT8231 datasheet documents this default;
                   the XP VIA AC'97 driver reads it as the game port's I/O resource on
                   revision 20h and later, and BIOSes such as the 6VIA90AP's leave it. */
                dev->ac97_regs[i][0x4a] = 0x00;
                dev->ac97_regs[i][0x4b] = 0x02;
            }

            pipc_sgd_handlers(dev, i);
            pipc_codec_handlers(dev, i);
            pipc_sb_handlers(dev, i);
        }
    }

    if (dev->gameport)
        gameport_remap(dev->gameport, 0x200);

    pci_set_irq_routing(PCI_INTA, PCI_IRQ_DISABLED);
    pci_set_irq_routing(PCI_INTB, PCI_IRQ_DISABLED);
    pci_set_irq_routing(PCI_INTC, PCI_IRQ_DISABLED);
    pci_set_irq_routing(PCI_INTD, PCI_IRQ_DISABLED);

    if (dev->local <= VIA_PIPC_586B) {
        pci_set_mirq_routing(PCI_MIRQ0, PCI_IRQ_DISABLED);
        pci_set_mirq_routing(PCI_MIRQ1, PCI_IRQ_DISABLED);
        if (dev->local == VIA_PIPC_586B)
            pci_set_mirq_routing(PCI_MIRQ2, PCI_IRQ_DISABLED);
    }

    ide_pri_disable();
    ide_sec_disable();

    nvr_via_wp_set(0x00, 0x32, dev->nvr);
    nvr_via_wp_set(0x00, 0x0d, dev->nvr);
}

static void
pipc_ide_handlers(pipc_t *dev)
{
    uint16_t main;
    uint16_t side;

    ide_pri_disable();
    ide_sec_disable();

    if (dev->ide_regs[0x09] & 0x01) {
        main = (dev->ide_regs[0x11] << 8) | (dev->ide_regs[0x10] & 0xf8);
        side = ((dev->ide_regs[0x15] << 8) | (dev->ide_regs[0x14] & 0xfc)) + 2;
    } else {
        main = 0x1f0;
        side = 0x3f6;
    }
    ide_set_base(0, main);
    ide_set_side(0, side);

    if (dev->ide_regs[0x09] & 0x04) {
        main = (dev->ide_regs[0x19] << 8) | (dev->ide_regs[0x18] & 0xf8);
        side = ((dev->ide_regs[0x1d] << 8) | (dev->ide_regs[0x1c] & 0xfc)) + 2;
    } else {
        main = 0x170;
        side = 0x376;
    }
    ide_set_base(1, main);
    ide_set_side(1, side);

    if (dev->ide_regs[0x04] & PCI_COMMAND_IO) {
        if (dev->ide_regs[0x40] & 0x02)
            ide_pri_enable();
        if (dev->ide_regs[0x40] & 0x01)
            ide_sec_enable();
    }
}

static void
pipc_ide_irqs(pipc_t *dev)
{
    int irq_mode[2] = { IRQ_MODE_LEGACY, IRQ_MODE_LEGACY };

    if (dev->ide_regs[0x09] & 0x01)
        irq_mode[0] = (dev->ide_regs[0x3d] & 0x01) ? IRQ_MODE_PCI_IRQ_PIN : IRQ_MODE_LEGACY;

    if (dev->ide_regs[0x09] & 0x04)
        irq_mode[1] = (dev->ide_regs[0x3d] & 0x01) ? IRQ_MODE_PCI_IRQ_PIN : IRQ_MODE_LEGACY;

    sff_set_irq_mode(dev->bm[0], irq_mode[0]);

    sff_set_irq_mode(dev->bm[1], irq_mode[1]);
}

static void
pipc_bus_master_handlers(pipc_t *dev)
{
    uint16_t base = (dev->ide_regs[0x20] & 0xf0) | (dev->ide_regs[0x21] << 8);

    sff_bus_master_handler(dev->bm[0], (dev->ide_regs[0x04] & 1), base);
    sff_bus_master_handler(dev->bm[1], (dev->ide_regs[0x04] & 1), base + 8);
}

static void
pipc_pcs_update(pipc_t *dev)
{
    uint8_t  io_base_reg;
    uint8_t  io_mask_reg;
    uint8_t  io_mask_shift;
    uint8_t  enable;
    uint16_t io_base;
    uint16_t io_mask;

    for (uint8_t i = 0; i <= dev->max_pcs; i++) {
        if (i & 2) {
            io_base_reg = 0x8c;
            io_mask_reg = 0x8a;
        } else {
            io_base_reg = 0x78;
            io_mask_reg = 0x80;
        }
        io_base_reg |= (i & 1) << 1;
        io_mask_shift = (i & 1) << 2;

        if (dev->local <= VIA_PIPC_596B)
            enable = dev->pci_isa_regs[0x76] & (0x10 << i);
        else
            enable = dev->pci_isa_regs[0x8b] & (0x01 << i);

        io_base = dev->pci_isa_regs[io_base_reg] | (dev->pci_isa_regs[io_base_reg | 1] << 8);
        io_mask = (dev->pci_isa_regs[io_mask_reg] >> io_mask_shift) & 0x000f;

        pipc_log("PIPC: Mapping PCS%d to %04X-%04X (enable %d)\n", i, io_base, io_base + io_mask, enable);
        io_trap_remap(dev->io_traps[TRAP_GR0 + i].trap, enable, io_base & ~io_mask, io_mask + 1);
    }
}

static void
pipc_trap_update_paden(pipc_t *dev, uint8_t trap_id,
                       uint32_t paden_mask, uint8_t enable,
                       uint16_t addr, uint16_t size)
{
    pipc_io_trap_t *trap = &dev->io_traps[trap_id];
    enable               = (dev->acpi->regs.paden & paden_mask) && enable;

    /* Set up Primary Activity Detect I/O traps dynamically. */
    if (enable && !trap->trap) {
        trap->dev     = dev;
        trap->trap    = io_trap_add(pipc_io_trap_pact, trap);
        trap->sts_reg = &dev->acpi->regs.padsts;
        trap->en_reg  = &dev->acpi->regs.paden;
        trap->mask    = paden_mask;
    }

    /* Remap I/O trap. */
    io_trap_remap(trap->trap, enable, addr, size);
}

static void
pipc_trap_update_586(void *priv)
{
    pipc_t *dev = (pipc_t *) priv;

    /* TRAP_DRQ (00000001) and TRAP_PIRQ (00000002) not implemented. */

    pipc_trap_update_paden(dev, TRAP_PIDE_MAIN, 0x00000008, 1, 0x1f0, 8);
    pipc_trap_update_paden(dev, TRAP_SIDE_MAIN, 0x00000008, 1, 0x170, 8);
    pipc_trap_update_paden(dev, TRAP_FLP_MAIN, 0x00000008, 1, 0x3f5, 1);

    pipc_trap_update_paden(dev, TRAP_VGA, 0x00000010, 1, 0x3b0, 48);
    /* [A0000:BFFFF] memory trap not implemented. */

    pipc_trap_update_paden(dev, TRAP_LPT1, 0x00000020, 1, 0x378, 8);
    pipc_trap_update_paden(dev, TRAP_LPT2, 0x00000020, 1, 0x278, 8);

    pipc_trap_update_paden(dev, TRAP_COM1, 0x00000040, 1, 0x3f8, 8);
    pipc_trap_update_paden(dev, TRAP_COM2, 0x00000040, 1, 0x2f8, 8);
    pipc_trap_update_paden(dev, TRAP_COM3, 0x00000040, 1, 0x3e8, 8);
    pipc_trap_update_paden(dev, TRAP_COM4, 0x00000040, 1, 0x2e8, 8);

    pipc_trap_update_paden(dev, TRAP_KBC, 0x00000080, 1, 0x60, 1);
}

static void
pipc_trap_update_596(void *priv)
{
    pipc_t *dev = (pipc_t *) priv;

    /* TRAP_DRQ (00000001) and TRAP_PIRQ (00000002) not implemented. */

    pipc_trap_update_paden(dev, TRAP_PIDE_MAIN, 0x00000004, 1, 0x1f0, 8);
    pipc_trap_update_paden(dev, TRAP_PIDE_SIDE, 0x00000004, 1, 0x3f6, 1);

    pipc_trap_update_paden(dev, TRAP_SIDE_MAIN, 0x00000008, 1, 0x170, 8);
    pipc_trap_update_paden(dev, TRAP_SIDE_SIDE, 0x00000008, 1, 0x376, 1);

    pipc_trap_update_paden(dev, TRAP_FLP_MAIN, 0x00000010, 1, 0x3f0, 6);
    pipc_trap_update_paden(dev, TRAP_FLP_SIDE, 0x00000010, 1, 0x3f7, 1);

    pipc_trap_update_paden(dev, TRAP_COM1, 0x00000020, 1, 0x3f8, 8);
    pipc_trap_update_paden(dev, TRAP_COM3, 0x00000020, 1, 0x3e8, 8);

    pipc_trap_update_paden(dev, TRAP_COM2, 0x00000040, 1, 0x2f8, 8);
    pipc_trap_update_paden(dev, TRAP_COM4, 0x00000040, 1, 0x2e8, 8);

    pipc_trap_update_paden(dev, TRAP_LPT1, 0x00000080, 1, 0x378, 8);
    pipc_trap_update_paden(dev, TRAP_LPT2, 0x00000080, 1, 0x278, 8);

    pipc_trap_update_paden(dev, TRAP_VGA, 0x00000100, 1, 0x3b0, 48);
    /* [A0000:BFFFF] memory trap not implemented. */

    pipc_trap_update_paden(dev, TRAP_KBC, 0x00000200, 1, 0x60, 1);

    /* The following traps are poorly documented and assumed to operate on all ranges allowed
       by the Positive Decoding Control registers. I couldn't probe this behavior on hardware.
       It's better to be safe and cover all of them than to assume Intel-like behavior (one range). */

    for (uint8_t i = 0; i < 3; i++) {
        pipc_trap_update_paden(dev, TRAP_AUD_MIDI_0 + i,
                               0x00000400, (dev->local <= VIA_PIPC_596B) || (dev->power_regs[0x40] & 0x01),
                               0x300 + (0x10 * i), 4);

        pipc_trap_update_paden(dev, TRAP_AUD_SB_0 + i,
                               0x00000400, (dev->local <= VIA_PIPC_596B) || (dev->power_regs[0x40] & 0x02),
                               0x220 + (0x20 * i), 20);
    }

    pipc_trap_update_paden(dev, TRAP_AUD_GAME, 0x00000400, (dev->local <= VIA_PIPC_596B) || (dev->power_regs[0x40] & 0x04), 0x200, 8);

    pipc_trap_update_paden(dev, TRAP_AUD_WSS_0, 0x00000400, (dev->local <= VIA_PIPC_596B) || (dev->power_regs[0x40] & 0x08), 0x530, 8);
    pipc_trap_update_paden(dev, TRAP_AUD_WSS_1, 0x00000400, (dev->local <= VIA_PIPC_596B) || (dev->power_regs[0x40] & 0x08), 0x604, 8);
    pipc_trap_update_paden(dev, TRAP_AUD_WSS_2, 0x00000400, (dev->local <= VIA_PIPC_596B) || (dev->power_regs[0x40] & 0x08), 0xe80, 8);
    pipc_trap_update_paden(dev, TRAP_AUD_WSS_3, 0x00000400, (dev->local <= VIA_PIPC_596B) || (dev->power_regs[0x40] & 0x08), 0xf40, 8);
}

static void
pipc_sgd_handlers(pipc_t *dev, uint8_t modem)
{
    if (!dev->ac97)
        return;

    if (modem)
        ac97_via_remap_modem_sgd(dev->ac97, dev->ac97_regs[1][0x11] << 8, dev->ac97_regs[1][0x04] & PCI_COMMAND_IO);
    else
        ac97_via_remap_audio_sgd(dev->ac97, dev->ac97_regs[0][0x11] << 8, dev->ac97_regs[0][0x04] & PCI_COMMAND_IO);
}

static void
pipc_codec_handlers(pipc_t *dev, uint8_t modem)
{
    if (!dev->ac97)
        return;

    uint32_t base = (dev->ac97_regs[modem][0x1d] << 8);

    if (modem)
        ac97_via_remap_modem_codec(dev->ac97, base, dev->ac97_regs[1][0x04] & PCI_COMMAND_IO);
    else
        ac97_via_remap_audio_codec(dev->ac97, base, dev->ac97_regs[0][0x04] & PCI_COMMAND_IO);
}

static uint8_t
pipc_fmnmi_read(uint16_t addr, void *priv)
{
    const pipc_t *dev = (pipc_t *) priv;
    uint8_t       ret = dev->fmnmi_regs[addr & 0x03];

    pipc_log("PIPC: fmnmi_read(%02X) = %02X\n", addr & 0x03, ret);

#ifdef VIA_PIPC_FM_EMULATION
    /* Clear NMI/SMI if enabled. */
    if (dev->ac97_regs[0][0x48] & 0x01) {
        if (dev->ac97_regs[0][0x48] & 0x04)
            smi_line = 0;
        else
            nmi = 0;
    }
#endif

    return ret;
}

static void
pipc_fmnmi_handlers(pipc_t *dev, uint8_t modem)
{
    if (!dev->ac97 || modem)
        return;

    if (dev->fmnmi_base)
        io_removehandler(dev->fmnmi_base, 4, pipc_fmnmi_read, NULL, NULL, NULL, NULL, NULL, dev);

    dev->fmnmi_base = (dev->ac97_regs[0][0x15] << 8) | (dev->ac97_regs[0][0x14] & 0xfc);

    if (dev->fmnmi_base && (dev->ac97_regs[0][0x04] & PCI_COMMAND_IO))
        io_sethandler(dev->fmnmi_base, 4, pipc_fmnmi_read, NULL, NULL, NULL, NULL, NULL, dev);
}

static uint8_t
pipc_fm_read(uint16_t addr, void *priv)
{
    const pipc_t *dev = (pipc_t *) priv;
#ifdef VIA_PIPC_FM_EMULATION
    uint8_t ret = ((addr & 0x03) == 0x00) ? dev->fmnmi_status : 0x00;
#else
    uint8_t ret = dev->sb->opl.read(addr, dev->sb->opl.priv);
#endif

    pipc_log("PIPC: fm_read(%02X) = %02X\n", addr & 0x03, ret);

    return ret;
}

static void
pipc_fm_write(uint16_t addr, uint8_t val, void *priv)
{
    pipc_t *dev = (pipc_t *) priv;

    pipc_log("PIPC: fm_write(%02X, %02X)\n", addr & 0x03, val);

#ifdef VIA_PIPC_FM_EMULATION
    /* Real 686B only updates the bank ID register when writing to the
       index port, and only fires NMI/SMI when writing to the data port. */
    if (!(addr & 0x01)) {
        dev->fmnmi_regs[0x00] = (addr & 0x02) ? 0x02 : 0x01;
        dev->fmnmi_regs[0x02] = val;
    } else {
        dev->fmnmi_regs[0x01] = val;

        /* TODO: Probe how real hardware handles OPL timers. This assumed implementation
           just sets the relevant interrupt flags as soon as a timer is started. */
        if (!(addr & 0x02) && (dev->fmnmi_regs[0x02] == 0x04)) {
            if (val & 0x80)
                dev->fmnmi_status = 0x00;
            if ((val & 0x41) == 0x01)
                dev->fmnmi_status |= 0x40;
            if ((val & 0x22) == 0x02)
                dev->fmnmi_status |= 0x20;
            if (dev->fmnmi_status & 0x60)
                dev->fmnmi_status |= 0x80;
        }

        /* Fire NMI/SMI if enabled. */
        if (dev->ac97_regs[0][0x48] & 0x01) {
            pipc_log("PIPC: Raising %s\n", (dev->ac97_regs[0][0x48] & 0x04) ? "SMI" : "NMI");
            if (dev->ac97_regs[0][0x48] & 0x04)
                smi_raise();
            else
                nmi_raise();
        }
    }
#else
    dev->sb->opl.write(addr, val, dev->sb->opl.priv);
#endif
}

static void
pipc_sb_handlers(pipc_t *dev, uint8_t modem)
{
    if (!dev->ac97 || modem)
        return;

    sb_dsp_setaddr(&dev->sb->dsp, 0);
    if (dev->sb_base) {
        io_removehandler(dev->sb_base, 4, dev->sb->opl.read, NULL, NULL, dev->sb->opl.write, NULL, NULL, dev->sb->opl.priv);
        io_removehandler(dev->sb_base + 8, 2, dev->sb->opl.read, NULL, NULL, dev->sb->opl.write, NULL, NULL, dev->sb->opl.priv);
        io_removehandler(dev->sb_base + 4, 2, sb_ct1345_mixer_read, NULL, NULL, sb_ct1345_mixer_write, NULL, NULL, dev->sb);
    }

    mpu401_change_addr(dev->sb->mpu, 0);
    mpu401_setirq(dev->sb->mpu, 0);

    io_removehandler(0x388, 4, dev->sb->opl.read, NULL, NULL, dev->sb->opl.write, NULL, NULL, dev->sb->opl.priv);

    if (dev->ac97_regs[0][0x42] & 0x01) {
        dev->sb_base = 0x220 + (0x20 * (dev->ac97_regs[0][0x43] & 0x03));
        sb_dsp_setaddr(&dev->sb->dsp, dev->sb_base);
        if (dev->ac97_regs[0][0x42] & 0x04) {
            io_sethandler(dev->sb_base, 4, dev->sb->opl.read, NULL, NULL, dev->sb->opl.write, NULL, NULL, dev->sb->opl.priv);
            io_sethandler(dev->sb_base + 8, 2, dev->sb->opl.read, NULL, NULL, dev->sb->opl.write, NULL, NULL, dev->sb->opl.priv);
        }
        io_sethandler(dev->sb_base + 4, 2, sb_ct1345_mixer_read, NULL, NULL, sb_ct1345_mixer_write, NULL, NULL, dev->sb);

        uint8_t irq = 5 + (2 * ((dev->ac97_regs[0][0x43] >> 6) & 0x03));
        sb_dsp_setirq(&dev->sb->dsp, (irq == 11) ? 10 : irq);

        sb_dsp_setdma8(&dev->sb->dsp, (dev->ac97_regs[0][0x43] >> 4) & 0x03);

        /* Set up CD audio filter. This might not actually work if VIAUDIO writes to CD volume through AC97. */
        sound_set_cd_audio_filter(sbpro_filter_cd_audio, dev->sb);
    }

    if (dev->ac97_regs[0][0x42] & 0x02) {
        /* BAR 2 is a mess. The MPU and game port remapping registers that VIA claims to be there don't
           seem to actually exist on a real 686B. Remapping the MPU to BAR 2 itself does work, though. */
        if (dev->ac97_regs[0][0x42] & 0x80)
            mpu401_change_addr(dev->sb->mpu, (dev->ac97_regs[0][0x19] << 8) | (dev->ac97_regs[0][0x18] & 0xfc));
        else
            mpu401_change_addr(dev->sb->mpu, 0x300 | ((dev->ac97_regs[0][0x43] << 2) & 0x30));

        if (!(dev->ac97_regs[0][0x42] & 0x40))
            mpu401_setirq(dev->sb->mpu, dev->sb->dsp.sb_irqnum);
    }

    if (dev->ac97_regs[0][0x42] & 0x04) {
        io_sethandler(0x388, 4, pipc_fm_read, NULL, NULL, pipc_fm_write, NULL, NULL, dev);
#ifndef VIA_PIPC_FM_EMULATION
        dev->sb->opl_enabled = 1;
    } else {
        dev->sb->opl_enabled = 0;
#endif
    }
}

static void
pipc_sb_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    pipc_t *dev = (pipc_t *) priv;

    /* Poll SB audio only if the legacy block is enabled. */
#ifdef VIA_PIPC_FM_EMULATION
    if (dev->ac97_regs[0][0x42] & 0x01)
#else
    if (dev->ac97_regs[0][0x42] & 0x05)
#endif
        sb_get_buffer_sbpro(buffer, len, dev->sb);
}

static uint8_t
pipc_read(int func, int addr, UNUSED(int len), void *priv)
{
    pipc_t *dev = (pipc_t *) priv;
    uint8_t ret = 0xff;
    int     c;
    uint8_t pm_func = dev->usb[1] ? 4 : 3;

    /* A function disabled through function 0 Rx48 or Rx85 answers no
       configuration cycle and reads FFh. Each branch tests its own function
       number, so a disabled function does not fall into the next branch's
       register bank. */
    if (func > dev->max_func)
        return ret;
    else if (func == 0) {                       /* PCI-ISA bridge */
        if ((addr >= 0x60) && (addr <= 0x6f)) { /* DMA shadow registers */
            c = (addr & 0x0e) >> 1;
            if (addr & 0x01)
                ret = (dma[c].ab & 0x0000ff00) >> 8;
            else {
                ret = (dma[c].ab & 0x000000f0);
                ret |= (!!(dma_e & (1 << c)) << 3);
            }
        } else
            ret = dev->pci_isa_regs[addr];
    } else if ((func == 1) && !(dev->pci_isa_regs[0x48] & 0x02)) { /* IDE */
        ret = dev->ide_regs[addr];
        if ((addr >= 0x50) && (addr <= 0x53)) { /* UDMA timing registers */
            /* Set or clear bit 5 according to UDMA mode. Documentation is unclear, but a real
               686B does set bit 5 when UDMA is enabled through the method specified in bit 7. */
            c = 0x53 - addr;
            if (ret & 0x80) /* bit 7 set = use bit 6 */
                c = ret & 0x40;
            else if (ide_drives[c]) /* bit 7 clear = use SET FEATURES mode */
                c = (ide_drives[c]->mdma_mode & 0x300) == 0x300;
            else /* no drive here */
                c = 0;
            /* 586A/B datasheet claims bit 5 must be clear for UDMA, unlike later models where
               it must be set, but the Windows driver doesn't care and always checks if it's set. */
            if (c)
                ret |= 0x20;
            else
                ret &= ~0x20;
        }
    } else if ((func >= 2) && (func < pm_func) && !((func == 2) ? (dev->pci_isa_regs[0x48] & 0x04) : (dev->pci_isa_regs[0x85] & 0x10))) /* USB */
        ret = dev->usb_regs[func - 2][addr];
    else if (func == pm_func) { /* Power */
        ret = dev->power_regs[addr];
        if (addr == 0x42) {
            if (dev->nvr->regs[0x0d] & 0x40)
                ret |= 0x10;
            else
                ret &= ~0x10;
        } else if ((addr == 0xd2) && (dev->local == VIA_PIPC_686B)) {
            /* SMBus clock select bit. */
            if (dev->smbus->clock == 16384)
                ret &= ~0x10;
            else
                ret |= 0x10;
        }
    } else if ((func > pm_func) && (func <= (pm_func + 2)) && !(dev->pci_isa_regs[0x85] & ((func == (pm_func + 1)) ? 0x04 : 0x08))) { /* AC97 / MC97 */
        if (addr == 0x40) {
            if (dev->local >= VIA_PIPC_686A)
                ret = ac97_via_read_status(dev->ac97);
            else
                ret = 0x00;
        } else
            ret = dev->ac97_regs[func - pm_func - 1][addr];
    }

    pipc_log("PIPC: read(%d, %02X) = %02X\n", func, addr, ret);

    return ret;
}

static void
nvr_update_io_mapping(pipc_t *dev)
{
    const int enabled = !!((dev->pci_isa_regs[0x5b] & 0x02) || (dev->pci_isa_regs[0x48] & 0x08));

    if (enabled != dev->nvr_enabled) {
        nvr_at_handler(enabled, 0x0074, dev->nvr);
        dev->nvr_enabled = enabled;
    }
}

static void
usb_update_io_mapping(pipc_t *dev, int func)
{
    int on = !pipc_usb_disabled(dev, func - 2);

    uhci_set_present(dev->usb[func - 2], on);
    uhci_update_io_mapping(dev->usb[func - 2], dev->usb_regs[func - 2][0x20] & ~0x1f, dev->usb_regs[func - 2][0x21], on && (dev->usb_regs[func - 2][PCI_REG_COMMAND] & PCI_COMMAND_IO));
    uhci_set_bus_master(dev->usb[func - 2], on && (dev->usb_regs[func - 2][PCI_REG_COMMAND] & PCI_COMMAND_L_BM));
}

/* A USB function disable bit changed in function 0. */
static void
pipc_usb_update_enable(pipc_t *dev, int n)
{
    if (dev->usb[n] == NULL)
        return;
    usb_update_io_mapping(dev, n + 2);
    pipc_usb_update_irq(dev, n);
    pipc_usb_update_legacy(dev, n);
    pipc_usb_update_kbc_claim(dev);
}

static void
pipc_ddma_update(pipc_t *dev, int addr)
{
    uint32_t base;

    if (dev->local >= VIA_PIPC_8231)
        return;

    base = (dev->pci_isa_regs[addr] & 0xf0) | (((uint32_t) dev->pci_isa_regs[addr | 0x01]) << 8);
    ddma_update_io_mapping(dev->ddma, (addr & 0x0e) >> 1, (dev->pci_isa_regs[addr] & 0xf0), dev->pci_isa_regs[addr | 0x01], (dev->pci_isa_regs[addr] & 0x08) && (base != 0x0000));
}

static void
pipc_gp_timer_start(pipc_t *dev, int n)
{
    static const double base_us[4] = { 0.0, 62500.0, 1000000.0, 60000000.0 };
    uint32_t ctl = dev->power_regs[0x50] | (dev->power_regs[0x51] << 8) |
                   (dev->power_regs[0x52] << 16) | ((uint32_t) dev->power_regs[0x53] << 24);
    int      start = (ctl >> (n ? 7 : 3)) & 1;
    int      base  = (ctl >> (n ? 4 : 0)) & 3;
    int      count = (ctl >> (n ? 16 : 8)) & 0xff;

    timer_stop(&dev->gp_timer[n]);
    if (start && base && count)
        timer_on_auto(&dev->gp_timer[n], base_us[base] * (double) count);
}

static void
pipc_gp_timer_expire(pipc_t *dev, int n)
{
    uint32_t ctl = dev->power_regs[0x50] | (dev->power_regs[0x51] << 8) |
                   (dev->power_regs[0x52] << 16) | ((uint32_t) dev->power_regs[0x53] << 24);

    acpi_gp_timer_timeout(dev->acpi, n);

    /* Auto-reload: GP0 = bit 2, GP1 = bit 6 */
    if (ctl & (n ? 0x40 : 0x04))
        pipc_gp_timer_start(dev, n);
}

static void pipc_gp0_expire(void *priv) { pipc_gp_timer_expire((pipc_t *) priv, 0); }
static void pipc_gp1_expire(void *priv) { pipc_gp_timer_expire((pipc_t *) priv, 1); }

static void
pipc_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    pipc_t *dev = (pipc_t *) priv;
    int     c;
    uint8_t pm_func = dev->usb[1] ? 4 : 3;

    if (func > dev->max_func)
        return;

    pipc_log("PIPC: write(%d, %02X, %02X)\n", func, addr, val);

    if (func == 0) { /* PCI-ISA bridge */
        /* Read-only addresses. */
        if ((addr < 4) || (addr == 5) || ((addr >= 8) && (addr < 0x40)) || (addr == 0x49) || (addr == 0x4b) || (addr == 0x53) || ((addr >= 0x5d) && (addr < 0x5f)) || (addr >= 0x90))
            return;

        if ((dev->local <= VIA_PIPC_586A) && ((addr >= 0x58) && (addr < 0x80)))
            return;

        if ((dev->local <= VIA_PIPC_586B) && (addr >= 0x74))
            return;

        if ((dev->local <= VIA_PIPC_596A) && ((addr == 0x51) || (addr == 0x52) || (addr == 0x5f) || (addr == 0x85) || (addr == 0x86) || ((addr >= 0x8a) && (addr < 0x90))))
            return;

        switch (addr) {
            case 0x04:
                dev->pci_isa_regs[0x04] = (val & 8) | 7;
                break;
            case 0x07:
                dev->pci_isa_regs[0x07] &= ~(val & 0xb0);
                break;

            case 0x42:
                dev->pci_isa_regs[0x42] = val & 0xcf;

                switch (val & 0xf) {
                    /* Divisors on the PCI clock. */
                    case 0x8:
                        cpu_set_isa_pci_div(3);
                        break;

                    case 0x9:
                        cpu_set_isa_pci_div(2);
                        break;

                        /* case 0xa: same as default */

                    case 0xb:
                        cpu_set_isa_pci_div(6);
                        break;

                    case 0xc:
                        cpu_set_isa_pci_div(5);
                        break;

                    case 0xd:
                        cpu_set_isa_pci_div(10);
                        break;

                    case 0xe:
                        cpu_set_isa_pci_div(12);
                        break;

                    /* Half oscillator clock. */
                    case 0xf:
                        cpu_set_isa_speed(7159091);
                        break;

                    /* Divisor 4 on the PCI clock whenever bit 3 is clear. */
                    default:
                        cpu_set_isa_pci_div(4);
                        break;
                }

                break;

            case 0x44:
                dev->pci_isa_regs[0x44] = val;
                break;

            case 0x47:
                /* "Software PCI Reset ... write 1 to generate PCI reset"
                   (VT82C686A data sheet 1.82, p. 57): PCIRST# resets every
                   device, the keyboard controller with them, whichever of
                   CPURST and INIT bit 7 picks for the processor. A CPU-only
                   reset leaves the 8042's system flag set and the BIOS on
                   its warm path with SMBASE back at 30000h. */
                if (val & 0x01)
                    pci_write(0x0cf9, 0x06, NULL);
                pic_set_shadow(!!(val & 0x10));
                pic_elcr_io_handler(!!(val & 0x20));
                dev->pci_isa_regs[0x47] = val & 0xfe;
                break;
            case 0x48:
                c                       = (dev->pci_isa_regs[0x48] ^ val) & 0x04;
                dev->pci_isa_regs[0x48] = val;
                nvr_update_io_mapping(dev);
                if (c)
                    pipc_usb_update_enable(dev, 0);
                break;

            case 0x50:
            case 0x51:
            case 0x52:
            case 0x85:
                c                       = (addr == 0x85) && ((dev->pci_isa_regs[0x85] ^ val) & 0x10);
                dev->pci_isa_regs[addr] = val;
                /* Forward Super I/O-related registers to sio_vt82c686.c */
                if (dev->sio)
                    vt82c686_sio_write(addr, val, dev->sio);
                if (c)
                    pipc_usb_update_enable(dev, 1);
                break;

            case 0x54:
                pci_set_irq_level(PCI_INTA, !(val & 8));
                pci_set_irq_level(PCI_INTB, !(val & 4));
                pci_set_irq_level(PCI_INTC, !(val & 2));
                pci_set_irq_level(PCI_INTD, !(val & 1));
                dev->pci_isa_regs[0x54] = val & 0x0f;
                break;
            case 0x55:
                pipc_log("PIPC: Steering PIRQ%c to IRQ %d\n", (dev->local >= VIA_PIPC_596A) ? 'A' : 'D', val >> 4);
                pci_set_irq_routing((dev->local >= VIA_PIPC_596A) ? PCI_INTA : PCI_INTD, (val & 0xf0) ? (val >> 4) : PCI_IRQ_DISABLED);
                if (dev->local <= VIA_PIPC_586B) {
                    pipc_log("PIPC: Steering MIRQ0 to IRQ %d\n", val & 0x0f);
                    pci_set_mirq_routing(PCI_MIRQ0, (val & 0x0f) ? (val & 0x0f) : PCI_IRQ_DISABLED);
                }
                dev->pci_isa_regs[0x55] = val;
                break;
            case 0x56:
                pipc_log("PIPC: Steering PIRQ%c to IRQ %d\n", (dev->local >= VIA_PIPC_596A) ? 'C' : 'A', val >> 4);
                pipc_log("PIPC: Steering PIRQB to IRQ %d\n", val & 0x0f);
                pci_set_irq_routing((dev->local >= VIA_PIPC_596A) ? PCI_INTC : PCI_INTA, (val & 0xf0) ? (val >> 4) : PCI_IRQ_DISABLED);
                pci_set_irq_routing(PCI_INTB, (val & 0x0f) ? (val & 0x0f) : PCI_IRQ_DISABLED);
                dev->pci_isa_regs[0x56] = val;
                break;
            case 0x57:
                pipc_log("PIPC: Steering PIRQ%c to IRQ %d\n", (dev->local >= VIA_PIPC_596A) ? 'D' : 'C', val >> 4);
                pci_set_irq_routing((dev->local >= VIA_PIPC_596A) ? PCI_INTD : PCI_INTC, (val & 0xf0) ? (val >> 4) : PCI_IRQ_DISABLED);
                if (dev->local <= VIA_PIPC_586B) {
                    pipc_log("PIPC: Steering MIRQ1 to IRQ %d\n", val & 0x0f);
                    pci_set_mirq_routing(PCI_MIRQ1, (val & 0x0f) ? (val & 0x0f) : PCI_IRQ_DISABLED);
                }
                dev->pci_isa_regs[0x57] = val;
                break;
            case 0x58:
                /* On the 686A/B, External APIC IRQ Output Control: bits 7-5
                   always read 0 (VT82C686A data sheet 1.82 and VT82C686B
                   data sheet 1.8, p. 58). */
                if (pipc_has_ioapic(dev))
                    val &= 0x1f;
                if (dev->local == VIA_PIPC_586B) {
                    pipc_log("PIPC: Steering MIRQ2 to IRQ %d\n", val & 0x0f);
                    pci_set_mirq_routing(PCI_MIRQ2, (val & 0x0f) ? (val & 0x0f) : PCI_IRQ_DISABLED);
                }
                dev->pci_isa_regs[0x58] = val;
                pipc_apic_irq_update(dev);
                break;
            case 0x5b:
                dev->pci_isa_regs[0x5b] = val;
                nvr_update_io_mapping(dev);
                break;

            case 0x60:
            case 0x62:
            case 0x64:
            case 0x66:
            case 0x6a:
            case 0x6c:
            case 0x6e:
                dev->pci_isa_regs[addr] = val & 0xf8;
                pipc_ddma_update(dev, addr);
                break;
            case 0x61:
            case 0x63:
            case 0x65:
            case 0x67:
            case 0x6b:
            case 0x6d:
            case 0x6f:
                dev->pci_isa_regs[addr] = val;
                pipc_ddma_update(dev, addr & 0xfe);
                break;

            case 0x70:
            case 0x71:
            case 0x72:
            case 0x73:
                dev->pci_isa_regs[addr - 0x44] = val;
                break;

            case 0x74:
            case 0x8b:
            case 0x78:
            case 0x79:
            case 0x7a:
            case 0x7b:
            case 0x8c:
            case 0x8d:
            case 0x8e:
            case 0x8f:
            case 0x80:
            case 0x8a:
                dev->pci_isa_regs[addr] = val;
                pipc_pcs_update(dev);
                break;

            case 0x77:
                /* The Acorp 6VIA90AP's BIOS enables the I/O APIC but has neither
                   an MP table nor an ACPI MADT, so no OS can ever use it. */
                if ((dev->local >= VIA_PIPC_686A) && (val & 0x10) && (dev->ioapic == NULL) &&
                    (machines[machine].init != machine_at_6via90ap_init))
                    warning("PIPC: Warning: Internal I/O APIC enabled.\n");
                dev->pci_isa_regs[0x77] = val;
                /* Internal APIC Enable: the I/O APIC's window decoded
                   (VT82C686B data sheet 1.8, p. 62). */
                ioapic_set_window_enabled(dev->ioapic, !!(val & 0x10));
                nvr_via_wp_set(!!(val & 0x04), 0x32, dev->nvr);
                nvr_via_wp_set(!!(val & 0x02), 0x0d, dev->nvr);
                break;

            default:
                dev->pci_isa_regs[addr] = val;
                break;
        }
    } else if (func == 1) { /* IDE */
        /* Read-only addresses. */
        if ((addr < 4) || (addr == 5) || (addr == 8) || ((addr >= 0xa) && (addr < 0x0d)) || ((addr >= 0x0e) && (addr < 0x10)) || ((addr >= 0x12) && (addr < 0x13)) || ((addr >= 0x16) && (addr < 0x17)) || ((addr >= 0x1a) && (addr < 0x1b)) || ((addr >= 0x1e) && (addr < 0x1f)) || ((addr >= 0x22) && (addr < 0x3c)) || ((addr >= 0x3e) && (addr < 0x40)) || ((addr >= 0x55) && (addr < 0x60)) || ((addr >= 0x62) && (addr < 0x68)) || ((addr >= 0x6a) && (addr < 0x70)) || (addr == 0x72) || (addr == 0x73) || (addr == 0x76) || (addr == 0x77) || (addr == 0x7a) || (addr == 0x7b) || (addr == 0x7e) || (addr == 0x7f) || ((addr >= 0x84) && (addr < 0x88)) || (addr >= 0x8c))
            return;

        if ((dev->local <= VIA_PIPC_586B) && ((addr == 0x54) || (addr >= 0x70)))
            return;

        /* Check disable bit. */
        if (dev->pci_isa_regs[0x48] & 0x02)
            return;

        switch (addr) {
            case 0x04:
                dev->ide_regs[0x04] = val & 0x85;
                pipc_ide_handlers(dev);
                pipc_bus_master_handlers(dev);
                break;
            case 0x07:
                dev->ide_regs[0x07] &= ~(val & 0xf1);
                break;

            case 0x09:
                dev->ide_regs[0x09] = (val & 0x05) | 0x8a;
                pipc_ide_handlers(dev);
                pipc_ide_irqs(dev);
                break;

            case 0x10:
                dev->ide_regs[0x10] = (val & 0xf8) | 1;
                pipc_ide_handlers(dev);
                break;
            case 0x11:
                dev->ide_regs[0x11] = val;
                pipc_ide_handlers(dev);
                break;

            case 0x14:
                dev->ide_regs[0x14] = (val & 0xfc) | 1;
                pipc_ide_handlers(dev);
                break;
            case 0x15:
                dev->ide_regs[0x15] = val;
                pipc_ide_handlers(dev);
                break;

            case 0x18:
                dev->ide_regs[0x18] = (val & 0xf8) | 1;
                pipc_ide_handlers(dev);
                break;
            case 0x19:
                dev->ide_regs[0x19] = val;
                pipc_ide_handlers(dev);
                break;

            case 0x1c:
                dev->ide_regs[0x1c] = (val & 0xfc) | 1;
                pipc_ide_handlers(dev);
                break;
            case 0x1d:
                dev->ide_regs[0x1d] = val;
                pipc_ide_handlers(dev);
                break;

            case 0x20:
                dev->ide_regs[0x20] = (val & 0xf0) | 1;
                pipc_bus_master_handlers(dev);
                break;
            case 0x21:
                dev->ide_regs[0x21] = val;
                pipc_bus_master_handlers(dev);
                break;

            case 0x3d:
                dev->ide_regs[0x3d] = val & 0x01;
                pipc_ide_irqs(dev);
                break;

            case 0x40:
                if (dev->local <= VIA_PIPC_586B)
                    dev->ide_regs[0x40] = (val & 0x03) | 0x04;
                else
                    dev->ide_regs[0x40] = val & 0x0f;
                pipc_ide_handlers(dev);
                break;

            case 0x41:
                if (dev->local <= VIA_PIPC_686A)
                    dev->ide_regs[0x41] = val;
                else if (dev->local == VIA_PIPC_8231)
                    dev->ide_regs[0x41] = val & 0xf6;
                else
                    dev->ide_regs[0x41] = val & 0xf2;
                break;

            case 0x43:
                if (dev->local <= VIA_PIPC_586A)
                    dev->ide_regs[0x43] = (val & 0x6f) | 0x10;
                else if (dev->local <= VIA_PIPC_586B)
                    dev->ide_regs[0x43] = (val & 0xef) | 0x10;
                else
                    dev->ide_regs[0x43] = val & 0x0f;
                break;

            case 0x44:
                if (dev->local <= VIA_PIPC_586A)
                    dev->ide_regs[0x44] = val & 0x78;
                else if (dev->local <= VIA_PIPC_586B)
                    dev->ide_regs[0x44] = val & 0x7b;
                else if (dev->local <= VIA_PIPC_596B)
                    dev->ide_regs[0x44] = val & 0x7f;
                else if ((dev->local <= VIA_PIPC_686A) || (dev->local == VIA_PIPC_8231))
                    dev->ide_regs[0x44] = val & 0x69;
                else
                    dev->ide_regs[0x44] = val & 0x7d;
                break;

            case 0x45:
                if (dev->local <= VIA_PIPC_586B)
                    dev->ide_regs[0x45] = val & 0x40;
                else if ((dev->local <= VIA_PIPC_596B) || (dev->local == VIA_PIPC_8231))
                    dev->ide_regs[0x45] = val & 0x4f;
                else if (dev->local <= VIA_PIPC_686A)
                    dev->ide_regs[0x45] = val & 0x5f;
                else
                    dev->ide_regs[0x45] = (val & 0x5c) | 0x20;
                break;

            case 0x46:
                if ((dev->local <= VIA_PIPC_686A) || (dev->local == VIA_PIPC_8231))
                    dev->ide_regs[0x46] = val & 0xf3;
                else
                    dev->ide_regs[0x46] = val & 0xc0;
                break;

            case 0x50:
            case 0x51:
            case 0x52:
            case 0x53:
                if (dev->local <= VIA_PIPC_586B)
                    dev->ide_regs[addr] = val & 0xc3;
                else if (dev->local <= VIA_PIPC_596B)
                    dev->ide_regs[addr] = val & ((addr & 1) ? 0xc3 : 0xcb);
                else if ((dev->local <= VIA_PIPC_686A) || (dev->local == VIA_PIPC_8231))
                    dev->ide_regs[addr] = val & ((addr & 1) ? 0xc7 : 0xcf);
                else
                    dev->ide_regs[addr] = val & 0xd7;
                break;

            case 0x61:
            case 0x69:
                dev->ide_regs[addr] = val & 0x0f;
                break;

            default:
                dev->ide_regs[addr] = val;
                break;
        }
    } else if (func < pm_func) { /* USB */
        /* Read-only addresses. */
        if ((addr < 4) || (addr == 5) || (addr == 6) || ((addr >= 8) && (addr < 0xd)) || ((addr >= 0xe) && (addr < 0x20)) || ((addr >= 0x22) && (addr < 0x3c)) || ((addr >= 0x3e) && (addr < 0x40)) || ((addr >= 0x42) && (addr < 0x44)) || ((addr >= 0x46) && (addr < 0x84)) || ((addr >= 0x85) && (addr < 0xc0)) || (addr >= 0xc2))
            return;

        if ((dev->local <= VIA_PIPC_596B) && (addr == 0x84))
            return;

        /* Check disable bits for both controllers. */
        if ((func == 2) ? (dev->pci_isa_regs[0x48] & 0x04) : (dev->pci_isa_regs[0x85] & 0x10))
            return;

        switch (addr) {
            case 0x04:
                dev->usb_regs[func - 2][0x04] = val & 0x97;
                usb_update_io_mapping(dev, func);
                break;
            case 0x07:
                dev->usb_regs[func - 2][0x07] &= ~(val & 0x78);
                break;

            case 0x20:
                dev->usb_regs[func - 2][0x20] = (val & ~0x1f) | 1;
                usb_update_io_mapping(dev, func);
                break;
            case 0x21:
                dev->usb_regs[func - 2][0x21] = val;
                usb_update_io_mapping(dev, func);
                break;

            case 0x3c:
                dev->usb_regs[func - 2][0x3c] = val & 0x0f;
                pipc_usb_update_irq(dev, func - 2);
                pipc_apic_irq_update(dev);
                break;

            case 0x40:
                /* Bit 6, Babble Option: when set, a port that babbles at EOF
                   is not disabled (VT82C586B p. 39 / PDF 45). */
                dev->usb_regs[func - 2][0x40] = val;
                uhci_set_babble_keep_port(dev->usb[func - 2], val & 0x40);
                break;
            case 0x41:
                dev->usb_regs[func - 2][0x41] = val;
                pipc_usb_update_kbc_claim(dev);
                break;

            case 0xc0:
                uhci_legsup_write_c0(&dev->usb_regs[func - 2][0xc0], val);
                pipc_usb_update_kbc_claim(dev);
                pipc_usb_update_legacy(dev, func - 2);
                break;
            case 0xc1:
                /* LEGSUP bits 15 and 11-8 are write-1-to-clear, bit 13 is
                   read/write, bit 12 read-only and bit 14 reserved (UHCI 1.1
                   s5.2.1, p. 39 / PDF 45). */
                dev->usb_regs[func - 2][0xc1] = (dev->usb_regs[func - 2][0xc1] & 0x9f & ~(val & 0x8f)) | (val & 0x20);
                pipc_usb_update_legacy(dev, func - 2);
                break;

            default:
                dev->usb_regs[func - 2][addr] = val;
                break;
        }
    } else if (func == pm_func) { /* Power */
        /* Read-only addresses */
        if ((addr < 0xd) || ((addr >= 0xe) && (addr < 0x40)) || (addr == 0x43) || (addr == 0x4a) || (addr == 0x4b) || (addr == 0x4e) || (addr == 0x4f) || (addr == 0x56) || (addr == 0x57) || ((addr >= 0x5c) && (addr < 0x61)) || ((addr >= 0x64) && (addr < 0x70)) || (addr == 0x72) || (addr == 0x73) || ((addr >= 0x75) && (addr < 0x80)) || (addr == 0x83) || ((addr >= 0x85) && (addr < 0x90)) || ((addr >= 0x92) && (addr < 0xd2)) || (addr >= 0xd7))
            return;

        if ((dev->local <= VIA_PIPC_586B) && ((addr == 0x48) || (addr == 0x4c) || (addr == 0x4d) || (addr >= 0x54)))
            return;

        if ((dev->local <= VIA_PIPC_596B) && ((addr >= 0x64) && (addr < (dev->local == VIA_PIPC_596A ? 0x80 : 0x85))))
            return;

        /* 596A has the SMBus I/O base and host configuration at 80h-84h instead. */
        if ((dev->local == VIA_PIPC_596A) && ((addr == 0x90) || (addr == 0x91) || (addr == 0xd2)))
            return;

        switch (addr) {
            case 0x41:
            case 0x48:
            case 0x49:
                if (addr == 0x48) {
                    if (dev->local >= VIA_PIPC_596A)
                        val = (val & 0x80) | 0x01;
                    else
                        val = 0x01;
                }

                dev->power_regs[addr] = val;
                c                     = (dev->power_regs[0x49] << 8);
                if (dev->local >= VIA_PIPC_596A)
                    c |= (dev->power_regs[0x48] & 0x80);
                acpi_set_timer32(dev->acpi, dev->power_regs[0x41] & 0x08);
                acpi_update_io_mapping(dev->acpi, c, dev->power_regs[0x41] & 0x80);
                break;

            case 0x42:
                dev->power_regs[addr] = (dev->power_regs[addr] & 0xf0) | (val & 0x0f);
                acpi_set_irq_line(dev->acpi, dev->power_regs[addr] & 0x0f);
                pipc_apic_irq_update(dev);
                break;

            case 0x44:
            case 0x45:
                /* Primary Interrupt Channel: the IRQs that set PIRSM_STS
                   (acpi_irq_resume()); IRQ 2 is reserved (VT82C596B p. 60 /
                   PDF 66). */
                dev->power_regs[addr] = (addr == 0x44) ? (val & 0xfb) : val;
                acpi_set_via_pri_irq(dev->acpi, dev->power_regs[0x44] | (dev->power_regs[0x45] << 8));
                break;

            case 0x50:
            case 0x51:
            case 0x52:
            case 0x53:
                dev->power_regs[addr] = val;
                /* A dword write arrives byte by byte, so restart from the current value each time. */
                pipc_gp_timer_start(dev, 0);
                pipc_gp_timer_start(dev, 1);
                break;

            case 0x54:
                if (dev->local <= VIA_PIPC_596B)
                    dev->power_regs[addr] = val; /* write-only on 686A+ */
                else
                    smbus_piix4_setclock(dev->smbus, (val & 0x80) ? 65536 : 16384); /* final clock undocumented on 686A, assume RTC*2 like 686B */
                break;

            case 0x61:
            case 0x62:
            case 0x63:
                dev->power_regs[addr - 0x58] = val;
                break;

            case 0x70:
            case 0x71:
            case 0x74:
                dev->power_regs[addr] = val;
                /* Forward hardware monitor-related registers to hwm_vt82c686.c */
                if (dev->hwm)
                    vt82c686_hwm_write(addr, val, dev->hwm);
                break;

            case 0x80:
            case 0x81:
            case 0x84: /* 596A has the SMBus I/O base and enable bit here instead. */
                if ((addr == 0x80) && (dev->local == VIA_PIPC_596A))
                    val = (val & 0xf0) | 0x01;
                dev->power_regs[addr] = val;
                smbus_piix4_remap(dev->smbus, (dev->power_regs[0x81] << 8) | (dev->power_regs[0x80] & 0xf0), dev->power_regs[0x84] & 0x01);
                break;

            case 0xd2:
                if (dev->local == VIA_PIPC_686B)
                    smbus_piix4_setclock(dev->smbus, (val & 0x04) ? 65536 : 16384);
                fallthrough;

            case 0x90:
            case 0x91:
                if (addr == 0x90)
                    val = (val & 0xf0) | 0x01;
                dev->power_regs[addr] = val;
                smbus_piix4_remap(dev->smbus, (dev->power_regs[0x91] << 8) | (dev->power_regs[0x90] & 0xf0), dev->power_regs[0xd2] & 0x01);
                break;

            default:
                dev->power_regs[addr] = val;
                break;
        }
    } else if (func <= pm_func + 2) { /* AC97 / MC97 */
        /* Small shortcut. */
        func = func - pm_func - 1;

        /* Check disable bits. */
        if ((func == 0) && (dev->pci_isa_regs[0x85] & 0x04))
            return;

        if ((func == 1) && (dev->pci_isa_regs[0x85] & 0x08))
            return;

        switch (addr) {
            case 0x04:
                dev->ac97_regs[func][addr] = val & 0x01;
                pipc_sgd_handlers(dev, func);
                if (func == 0) {
                    pipc_fmnmi_handlers(dev, func);
                    pipc_sb_handlers(dev, func);
                }
                pipc_codec_handlers(dev, func);
                break;

            case 0x09:
            case 0x0a:
            case 0x0b:
                /* Not writable on audio, only on modem. */
                if ((func == 1) && (dev->ac97_regs[func][0x44] & 0x20))
                    dev->ac97_regs[func][addr] = val;
                break;

            /*
               The lowest 10 bytes are always 0x01, indicating
               a 256-byte I/O space.
             */
            case 0x11:
                dev->ac97_regs[func][addr] = val;
                pipc_sgd_handlers(dev, func);
                break;

            case 0x14:
            case 0x15:
                /* Not present on modem. */
                if (func == 0) {
                    if (addr == 0x14)
                        val = (val & 0xfc) | 1;
                    dev->ac97_regs[func][addr] = val;
                    pipc_fmnmi_handlers(dev, func);
                }
                break;

            case 0x18:
            case 0x19:
                /* Not present on modem. */
                if (func == 0) {
                    if (addr == 0x18)
                        val = (val & 0xfc) | 1;
                    dev->ac97_regs[func][addr] = val;
                    pipc_sb_handlers(dev, func);
                }
                break;

            case 0x1d:
                dev->ac97_regs[func][addr] = val;
                pipc_codec_handlers(dev, func);
                break;

            case 0x2c:
            case 0x2d:
            case 0x2e:
            case 0x2f:
                if (((func == 0) && (dev->ac97_regs[func][0x42] & 0x20)) ||
                    ((func == 1) && (dev->ac97_regs[func][0x44] & 0x10)))
                    dev->ac97_regs[func][addr] = val;
                break;

            case 0x3c:
                dev->ac97_regs[func][addr] = val & 0x0f;
                pipc_apic_irq_update(dev);
                break;

            case 0x41:
                /* One AC-link, one control register: the modem function sees the audio
                   function's PCM and FM output bits, and keeps them when it updates it. */
                dev->ac97_regs[0][addr] = dev->ac97_regs[1][addr] = val;
                ac97_via_write_control(dev->ac97, val);
                break;

            case 0x42:
            case 0x4a ... 0x4b:
                if (func == 0) {
                    dev->ac97_regs[func][addr] = val;
                    gameport_remap(dev->gameport, (dev->ac97_regs[func][0x42] & 0x08) ?
                                                  ((dev->ac97_regs[func][0x4b] << 8) |
                                                  (dev->ac97_regs[func][0x4a] & 0xf8)) : 0);

                    if (addr == 0x42)
                        pipc_sb_handlers(dev, func);
                }
                break;

            case 0x43:
                if (func == 0)
                    dev->ac97_regs[func][addr] = val;
                break;

            case 0x44:
                if (func == 1)
                    dev->ac97_regs[func][addr] = val & 0xf0;
                break;

            case 0x48:
                if (func == 0)
                    dev->ac97_regs[func][addr] = val & 0x0f;
                break;

            case 0x80:
            case 0x81:
            case 0x82:
                dev->ac97_regs[func][addr] = val;
                break;
            case 0x83:
                dev->ac97_regs[func][addr] = ((dev->ac97_regs[func][addr] & 0x01) |
                                              (val & 0xc0)) & ~(val & 0x0a);
                break;

            case 0x88:
            case 0x89:
                dev->ac97_regs[func][addr] = val;
                break;
            case 0x8a:
            case 0x8b:
                dev->ac97_regs[func][addr] &= ~val;
                break;

            case 0x8e:
            case 0x8f:
                dev->ac97_regs[func][addr] = val;
                break;

            case 0xc4:
                if (func == 0)
                    dev->ac97_regs[func][addr] = (dev->ac97_regs[func][addr] & 0x0c) |
                                                 (val & 0x03);
                break;
            case 0xc5:
                if (func == 0)
                    dev->ac97_regs[func][addr] = (dev->ac97_regs[func][addr] & 0x60) |
                                                 (val & 0x9f);
                break;

            default:
                break;
        }
    }
}

static void
pipc_reset(void *priv)
{
    pipc_t *dev     = (pipc_t *) priv;
    uint8_t pm_func = dev->usb[1] ? 4 : 3;

    timer_stop(&dev->gp_timer[0]);
    timer_stop(&dev->gp_timer[1]);

    pipc_write(pm_func, 0x41, 1, 0x00, priv);
    pipc_write(pm_func, 0x48, 1, 0x01, priv);
    pipc_write(pm_func, 0x49, 1, 0x00, priv);

    dev->power_regs[0x42] = ((dev->local >> 16) == VIA_PIPC_586) ? 0x00 : 0x50;
    acpi_set_irq_line(dev->acpi, 0x00);

    pipc_write(1, 0x04, 1, 0x80, priv);
    pipc_write(1, 0x09, 1, 0x85, priv);
    pipc_write(1, 0x10, 1, 0xf1, priv);
    pipc_write(1, 0x11, 1, 0x01, priv);
    pipc_write(1, 0x14, 1, 0xf5, priv);
    pipc_write(1, 0x15, 1, 0x03, priv);
    pipc_write(1, 0x18, 1, 0x71, priv);
    pipc_write(1, 0x19, 1, 0x01, priv);
    pipc_write(1, 0x1c, 1, 0x75, priv);
    pipc_write(1, 0x1d, 1, 0x03, priv);
    pipc_write(1, 0x20, 1, 0x01, priv);
    pipc_write(1, 0x21, 1, 0xcc, priv);
    if (dev->local <= VIA_PIPC_586B)
        pipc_write(1, 0x40, 1, 0x04, priv);
    else
        pipc_write(1, 0x40, 1, 0x00, priv);

    if (dev->local < VIA_PIPC_586B)
        pipc_write(0, 0x44, 1, 0x00, priv);

    pipc_write(0, 0x77, 1, 0x00, priv);
    /* The 686A/B's Internal APIC Enable is set out of reset (VT82C686A data
       sheet 1.82 and VT82C686B data sheet 1.8, p. 62). */
    if (pipc_has_ioapic(dev)) {
        dev->pci_isa_regs[0x77] = 0x10;
        ioapic_set_window_enabled(dev->ioapic, 1);

        /* Rx58 comes up 00h: no on-chip interrupt on APIC[23:16]. */
        dev->apic_irq_state = 0;
        pipc_write(0, 0x58, 1, 0x00, priv);
    }

    for (int i = 0; i <= (dev->local >= VIA_PIPC_686A); i++) {
        pipc_usb_reset_regs(dev, i);
        usb_update_io_mapping(dev, i + 2);
    }
    pipc_usb_update_kbc_claim(dev);

    sff_set_slot(dev->bm[0], dev->pci_slot);
    sff_set_slot(dev->bm[1], dev->pci_slot);

    if (dev->local >= VIA_PIPC_686A)
        ac97_via_set_slot(dev->ac97, dev->pci_slot, PCI_INTC);
    if (dev->acpi)
        acpi_set_slot(dev->acpi, dev->pci_slot);
}

static void *
pipc_init(const device_t *info)
{
    pipc_t *dev = (pipc_t *) calloc(1, sizeof(pipc_t));

    pipc_log("PIPC: init()\n");

    timer_add(&dev->gp_timer[0], pipc_gp0_expire, dev, 0);
    timer_add(&dev->gp_timer[1], pipc_gp1_expire, dev, 0);

    dev->local = info->local;
    pci_add_card(PCI_ADD_SOUTHBRIDGE, pipc_read, pipc_write, dev, &dev->pci_slot);

    dev->bm[0] = device_add_inst(&sff8038i_device, 1);
    sff_set_irq_mode(dev->bm[0], IRQ_MODE_LEGACY);
    sff_set_irq_pin(dev->bm[0], PCI_INTA);

    dev->bm[1] = device_add_inst(&sff8038i_device, 2);
    sff_set_irq_mode(dev->bm[1], IRQ_MODE_LEGACY);
    sff_set_irq_pin(dev->bm[1], PCI_INTA);

    if (dev->local == VIA_PIPC_686B)
        dev->smbus = device_add(&via_smbus_device);
    else if (dev->local >= VIA_PIPC_596A)
        dev->smbus = device_add(&piix4_smbus_device);

    dev->nvr = device_add_params(&nvr_at_device, (void *) (uintptr_t) NVR_VIA);

    if (dev->local >= VIA_PIPC_596A) {
        dev->acpi = device_add(&acpi_via_596b_device);
        acpi_set_trap_update(dev->acpi, pipc_trap_update_596, dev);
        if (pipc_has_ioapic(dev))
            acpi_set_sci_hook(dev->acpi, pipc_acpi_sci, dev);
    } else if (dev->local >= VIA_PIPC_586B) {
        dev->acpi = device_add(&acpi_via_device);
        acpi_set_trap_update(dev->acpi, pipc_trap_update_586, dev);
    }

    dev->usb_irq_line[0] = dev->usb_irq_line[1] = 0xff;
    dev->usb[0] = device_add_inst(&usb_device, 1);
    uhci_set_irq_handler(dev->usb[0], pipc_usb0_irq, dev);
    if (dev->local >= VIA_PIPC_686A) {
        dev->usb[1] = device_add_inst(&usb_device, 2);
        uhci_set_irq_handler(dev->usb[1], pipc_usb1_irq, dev);

        dev->ac97 = device_add(&ac97_via_device);
        ac97_via_set_irq_hook(dev->ac97, pipc_ac97_irq, dev);

        dev->sb = device_add_inst(&sb_pro_compat_device, -1);
        dev->src_snd = sound_source_add_stream(I_NORMAL, pipc_sb_get_buffer, dev);

        dev->gameport = gameport_add(&gameport_sio_device);

        dev->sio = device_add(&via_vt82c686_sio_device);
        dev->hwm = device_add(&via_vt82c686_hwm_device);
    }

    pipc_reset_hard(dev);

    device_add(&port_92_pci_device);

    cpu_set_isa_pci_div(4);

    dma_alias_set();

    if (dev->local <= VIA_PIPC_586B) {
        pci_enable_mirq(0);
        pci_enable_mirq(1);
        if (dev->local == VIA_PIPC_586B)
            pci_enable_mirq(2);
    }

    if (dev->local < VIA_PIPC_8231)
        dev->ddma = device_add(&ddma_device);

    if (dev->acpi) {
        acpi_set_nvr(dev->acpi, dev->nvr);

        acpi_init_gporeg(dev->acpi, 0xff, 0xbf, 0xff, 0x7f);

        acpi_set_irq_mode(dev->acpi, 0);
    }

    uint32_t kbc_params = 0x00424600;
    /*
       NOTE: The VIA VT82C42N returns 0x46 ('F') in command 0xA1 (so it
             emulates the AMI KF/AMIKey KBC firmware), and 0x42 ('B') in
             command 0xAF.

            The version on the VIA VT82C686B southbridge also returns
            'F' in command 0xA1, but 0x45 ('E') in command 0xAF.
            The version on the VIA VT82C586B southbridge also returns
            'F' in command 0xA1, but 0x44 ('D') in command 0xAF.
            The version on the VIA VT82C586A southbridge also returns
            'F' in command 0xA1, but 0x43 ('C') in command 0xAF.
     */
    switch (dev->local) {
        /* 596A, 596B, 686B, and 8231 are guesses because we have no probes yet. */
        case VIA_PIPC_586A: case VIA_PIPC_596A:
            kbc_params = 0x00434600;
            break;
        case VIA_PIPC_586B: case VIA_PIPC_596B:
            kbc_params = 0x00444600;
            break;
        case VIA_PIPC_686A: case VIA_PIPC_686B:
        case VIA_PIPC_8231:
            kbc_params = 0x00454600;
            break;
    }

    kbc_params |= (KBC_VEN_VIA | KBC_FLAG_IS_ASIC);

    if ((machine_get_kbc_device(machine) == NULL) && !(info->local & VIA_PIPC_NO_KBC))
        device_add_params(&kbc_at_device, (void *) (uintptr_t) kbc_params);

    return dev;
}

static void
pipc_close(void *priv)
{
    pipc_t *dev = (pipc_t *) priv;

    pipc_log("PIPC: close()\n");

    for (uint8_t i = 0; i < TRAP_MAX; i++)
        io_trap_remove(dev->io_traps[i].trap);

    io_set_claim(0x60, NULL, NULL);
    io_set_claim(0x64, NULL, NULL);

    sound_source_remove(dev->src_snd);
    free(dev);
}

const device_t via_vt82c586b_device = {
    .name          = "VIA VT82C586B",
    .internal_name = "via_vt82c586b",
    .flags         = DEVICE_PCI,
    .local         = VIA_PIPC_586B,
    .init          = pipc_init,
    .close         = pipc_close,
    .reset         = pipc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t via_vt82c596a_device = {
    .name          = "VIA VT82C596A",
    .internal_name = "via_vt82c596a",
    .flags         = DEVICE_PCI,
    .local         = VIA_PIPC_596A,
    .init          = pipc_init,
    .close         = pipc_close,
    .reset         = pipc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t via_vt82c596b_device = {
    .name          = "VIA VT82C596B",
    .internal_name = "via_vt82c596b",
    .flags         = DEVICE_PCI,
    .local         = VIA_PIPC_596B,
    .init          = pipc_init,
    .close         = pipc_close,
    .reset         = pipc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t via_vt82c686a_device = {
    .name          = "VIA VT82C686A",
    .internal_name = "via_vt82c686a",
    .flags         = DEVICE_PCI,
    .local         = VIA_PIPC_686A,
    .init          = pipc_init,
    .close         = pipc_close,
    .reset         = pipc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

/* The board wires the 686A/B's internal I/O APIC (IOAPIC_VARIANT_VIA) and
   hands it over here: Rx77[4] decodes its window from then on, and Rx58
   sends the on-chip interrupts to its inputs 16-23. */
void
via_pipc_set_ioapic(void *priv, void *ioapic)
{
    pipc_t *dev = (pipc_t *) priv;

    dev->ioapic = ioapic;
    ioapic_set_window_enabled(ioapic, !!(dev->pci_isa_regs[0x77] & 0x10));
}

const device_t via_vt82c686b_device = {
    .name          = "VIA VT82C686B",
    .internal_name = "via_vt82c686b",
    .flags         = DEVICE_PCI,
    .local         = VIA_PIPC_686B,
    .init          = pipc_init,
    .close         = pipc_close,
    .reset         = pipc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t via_vt8231_device = {
    .name          = "VIA VT8231",
    .internal_name = "via_vt8231",
    .flags         = DEVICE_PCI,
    .local         = VIA_PIPC_8231,
    .init          = pipc_init,
    .close         = pipc_close,
    .reset         = pipc_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
