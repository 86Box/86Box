/*
 * 86Box       A hypervisor and IBM PC system emulator.
 *
 *             The Cirrus Logic CL-PD6729 PCI-to-PCMCIA host adapter: the
 *             82365SL-compatible register set of pcic_exca.c, two sockets,
 *             behind a relocatable PCI I/O BAR.  The PC Card slots of the
 *             IBM ThinkPad 380D, among other laptops, and of PCI PC Card
 *             adapters.
 *
 * ---------------------------------------------------------------------------
 *
 * Sources: the CL-PD6729 Preliminary Data Sheet v2.0 (January 1997), and
 * a physical ThinkPad 380D (PCI configuration space, Linux 2.4 and Windows
 * 98 SE boot logs).  Where a choice rests on neither, it says so.
 *
 * PCI configuration space (data sheet chapter 5; the 380D's agrees):
 *
 *   00  1013h:1100h       08  revision 07h (the 380D's), class 060500h
 *   04  command: I/O (bit 0) and memory (bit 1) space enables gate the
 *       Operation registers and every window; bits 6 and 8 kept; bit 7
 *       (stepping) reads 1.  Status reads 0400h: slow DEVSEL
 *   10  Base Address 0: four I/O ports, Index at +0 and Data at +1; +2 and
 *       +3 are ignored
 *   3C  interrupt line kept, pin 01h (INTA#)
 *
 * What it adds to the 82365SL register set (data sheet chapters 7-10):
 *
 *   00h  Chip Revision 82h: memory and I/O interface, revision 2
 *   01h  Interface Status bit 7 always reads 1
 *   03h  bit 4 (Manage Int Enable) set: no management interrupts
 *   16h  Misc Control 1: kept; bits 6:5 are scratchpad, *not* the 82365
 *        software interrupt.  (Consistent with the 380D: its Linux 2.4
 *        i82365 probe found no status change IRQ, polled, and listed
 *        the default ISA IRQs.)
 *   1Fh  Chip Information bits 5:0 = 21h, the revision that has the
 *        identification registers behind 2Fh (data sheet: 21h/E1h).
 *        Inference: the 380D's chip (PCI revision 07h) is that late.
 *   36h  Card I/O Map 0-1 offsets
 *   2Fh, behind 2Eh (Extended Index, 8 bits):
 *     03h  Extension Control 1: bit 0 VCC Power locked, bit 1 VCC Power
 *          kept when a card is removed (else cleared), bits 3 and 4
 *          card and management IRQ outputs active-low open-drain (PCI
 *          INT#) instead of active-high (ISA IRQ), bit 5 card detect and
 *          voltage sense pull-ups off
 *     05h-09h  memory windows 0-4, A31-A24
 *     0Ah  socket B only (6Fh): External Data, the voltage sense pins.
 *          Every card here reads as a 5 V card, VS1 and VS2 open (high),
 *          as an empty socket does; with the pull-ups off, low
 *          (inference)
 *     25h  Misc Control 3, kept
 *     34h-37h  read-only: mask revision (07h: data sheet, the PCI revision
 *          for revision E and later), product ID 20h, capabilities 21h, 00h
 *     38h-3Bh  Device Implementation bytes, read/write, chip-wide, reset
 *          to the data sheet's 09h, 53h, 04h, 00h
 *   Other extended indexes below 40h are kept per socket; at and above it
 *   they read FFh and ignore writes, logged.
 *
 * Interrupts.  Ten pins, IRQ3/INTA#, IRQ4/INTB#, IRQ5/INTC#, IRQ7/INTD#,
 * IRQ9-12, IRQ14 and IRQ15, each steered to by its level in 03h (card) and
 * 05h (management).  How they are wired is the board's ("Interrupt
 * wiring"):
 *
 *   - ISA IRQs, the default, as on the 380D (its PCI interrupt line is
 *     unassigned, Linux found it with ISA IRQs and Windows 98 used them):
 *     each pin is its ISA IRQ.  Windows 98's in-box driver assumes this:
 *     it steers cards to ISA levels and never sets Extension Control 1
 *     (emulation, Windows 98 SE on a P2B-LS).  A pin made open-drain on an
 *     ISA line is not modelled: logged, no interrupt.
 *   - PCI INTA#, as on an add-in card: only IRQ3/INTA# is connected, to
 *     the slot's INTA#.  Open-drain, an active output asserts it.  Left
 *     active-high, the pin drives the line low -- asserts it -- while the
 *     output is inactive (inference from the pin types), logged.
 *
 * Not modelled: suspend and the low-power modes, ring indicate and
 * speaker, timing registers (kept), ATA mode, Zoomed Video (Misc Control
 * 1 bit 0, Misc Control 3).
 *
 * Authors:    Dizzy O'Malley-Morrison
 *
 *             Copyright 2026 Dizzy O'Malley-Morrison.
 *
 *             Released under the GNU General Public License version 2 or
 *             later.  See COPYING for more information.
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
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/pic.h>
#include <86box/timer.h>
#include <86box/pcmcia.h>
#include <86box/pcic_exca.h>
#include <86box/plat_unused.h>

#define PD6729_VENDOR   0x1013
#define PD6729_DEVICE   0x1100
#define PD6729_REVISION 0x07

#define PD6729_IDENT    0x82 /* memory and I/O, 82365SL A-step revision 2 */
#define PD6729_INFO     0x21 /* has the identification registers          */

#define INTCTL_NO_MGMT  0x10 /* Manage Int Enable: no management interrupts */

#define EXT_CTL1        0x03
#define EXT_UPPER0      0x05
#define EXT_EXTERNAL    0x0a
#define EXT_MASK_REV    0x34
#define EXT_PRODUCT     0x35
#define EXT_CAP_A       0x36
#define EXT_CAP_B       0x37
#define EXT_IMPL_A      0x38
#define EXT_IMPL_D      0x3b

#define CTL1_VCC_LOCK   0x01
#define CTL1_VCC_KEEP   0x02
#define CTL1_CARD_INV   0x08
#define CTL1_MGMT_INV   0x10
#define CTL1_PULLUP_OFF 0x20

#define CMD_IO          0x01
#define CMD_MEM         0x02
#define CMD_RW_LOW      0x43 /* I/O, memory, parity error response */
#define CMD_STEPPING    0x80

#define WIRING_PCI      0
#define WIRING_ISA      1

typedef struct pd6729_t {
    exca_t   exca;      /* first: the core's callbacks get it            */
    uint16_t command;
    uint32_t bar;
    uint8_t  int_line;
    uint8_t  impl[4];   /* Device Implementation bytes A-D               */
    int      wiring;
    uint8_t  pci_slot;
    uint8_t  irq_state;
    int      inta;      /* INTA# asserted                                */
    uint16_t isa_lines; /* ISA IRQs raised                               */
    uint16_t io_base;   /* the Operation registers' ports; 0: not decoded */
    int      warned;    /* an interrupt wiring problem has been logged    */
} pd6729_t;

static const uint8_t impl_reset[4] = { 0x09, 0x53, 0x04, 0x00 };

#ifdef ENABLE_PD6729_LOG
int pd6729_do_log = ENABLE_PD6729_LOG;

static void
pd6729_log(const char *fmt, ...)
{
    va_list ap;

    if (pd6729_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define pd6729_log(fmt, ...)
#endif

/* --- Interrupts ----------------------------------------------------------- */

/* One interrupt output onto the board: the pin its level selects, active
   or not, open-drain or not. */
static void
pd6729_irq_output(pd6729_t *dev, int s, const char *what, int level, int on, int inverted, uint16_t *isa, int *inta)
{
    if (!level)
        return;

    if (dev->wiring == WIRING_ISA) {
        if (!inverted) {
            if (on)
                *isa |= 1 << level;
        } else if (!(dev->warned & 1)) {
            dev->warned |= 1;
            pclog("PD6729: socket %c %s IRQ %d is open-drain on an ISA line: not modelled\n", 'A' + s, what, level);
        }
        return;
    }

    /* An add-in card: IRQ3/INTA# is the only pin connected. */
    if (level != 3)
        return;
    if (inverted)
        *inta |= on;
    else {
        *inta |= !on;
        if (!(dev->warned & 2)) {
            dev->warned |= 2;
            pclog("PD6729: socket %c %s IRQ on INTA# is active-high: INTA# held while inactive\n", 'A' + s, what);
        }
    }
}

static void
pd6729_irq_update(exca_t *exca)
{
    pd6729_t *dev  = (pd6729_t *) exca->host;
    uint16_t  isa  = 0;
    int       inta = 0;

    for (int s = 0; s < EXCA_SOCKETS; s++) {
        const uint8_t ctl1 = exca->ext[s][EXT_CTL1];
        exca_irq_t    irq;

        exca_socket_irq(exca, s, &irq);
        if (exca->reg[s][EXCA_INTCTL] & INTCTL_NO_MGMT)
            irq.mgmt_on = 0;
        pd6729_irq_output(dev, s, "card", irq.card_level, irq.card_on, ctl1 & CTL1_CARD_INV, &isa, &inta);
        pd6729_irq_output(dev, s, "management", irq.mgmt_level, irq.mgmt_on, ctl1 & CTL1_MGMT_INV, &isa, &inta);
    }

    for (int irq = 0; irq < 16; irq++) {
        const uint16_t bit = 1 << irq;
        if ((isa ^ dev->isa_lines) & bit) {
            if (isa & bit)
                picint(bit);
            else
                picintc(bit);
        }
    }
    dev->isa_lines = isa;

    if (inta != dev->inta) {
        if (inta)
            pci_set_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
        else
            pci_clear_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
        dev->inta = inta;
    }
}

/* --- Extension registers -------------------------------------------------- */

static uint8_t
pd6729_ext_read(exca_t *exca, int s, uint8_t idx)
{
    const pd6729_t *dev = (pd6729_t *) exca->host;
    uint8_t         ret;

    switch (idx) {
        case EXT_UPPER0 ... (EXT_UPPER0 + EXCA_MEMWIN - 1):
            return exca->sock[s].mem_upper[idx - EXT_UPPER0];

        case EXT_EXTERNAL:
            if (s == 0)
                break;
            /* Socket B's: bits 3:2 its VS2/VS1, bits 1:0 socket A's. */
            ret = exca->ext[1][EXT_EXTERNAL] & 0xf0;
            if (!(exca->ext[0][EXT_CTL1] & CTL1_PULLUP_OFF))
                ret |= 0x03;
            if (!(exca->ext[1][EXT_CTL1] & CTL1_PULLUP_OFF))
                ret |= 0x0c;
            return ret;

        case EXT_MASK_REV:
            return PD6729_REVISION;
        case EXT_PRODUCT:
            return 0x20;
        case EXT_CAP_A:
            return 0x21;
        case EXT_CAP_B:
            return 0x00;
        case EXT_IMPL_A ... EXT_IMPL_D:
            return dev->impl[idx - EXT_IMPL_A];

        default:
            if (idx >= 0x40) {
                pd6729_log("PD6729: socket %c read of extended index %02X\n", 'A' + s, idx);
                return 0xff;
            }
            break;
    }
    return exca->ext[s][idx];
}

static void
pd6729_ext_write(exca_t *exca, int s, uint8_t idx, uint8_t val)
{
    pd6729_t *dev = (pd6729_t *) exca->host;

    pd6729_log("PD6729: socket %c extended %02X = %02X\n", 'A' + s, idx, val);
    switch (idx) {
        case EXT_CTL1:
            exca->ext[s][idx] = val;
            exca_irq_refresh(exca);
            break;

        case EXT_UPPER0 ... (EXT_UPPER0 + EXCA_MEMWIN - 1):
            exca->sock[s].mem_upper[idx - EXT_UPPER0] = val;
            exca_mem_remap(exca, s, idx - EXT_UPPER0);
            break;

        case EXT_EXTERNAL:
            /* Socket B's External Data: the voltage sense bits read only. */
            exca->ext[s][idx] = (s == 1) ? (val & 0xf0) : val;
            break;

        case EXT_MASK_REV ... EXT_CAP_B:
            break;

        case EXT_IMPL_A ... EXT_IMPL_D:
            dev->impl[idx - EXT_IMPL_A] = val;
            break;

        default:
            if (idx >= 0x40) {
                pd6729_log("PD6729: socket %c write of extended index %02X = %02X ignored\n", 'A' + s, idx, val);
                break;
            }
            exca->ext[s][idx] = val;
            break;
    }
}

/* VCC Power locked: a write leaves Power Control bit 4 as it is. */
static uint8_t
pd6729_reg_write(exca_t *exca, int s, int r, uint8_t val)
{
    if ((r == EXCA_POWER) && (exca->ext[s][EXT_CTL1] & CTL1_VCC_LOCK))
        val = (val & ~EXCA_POWER_VCC) | (exca->reg[s][EXCA_POWER] & EXCA_POWER_VCC);
    return val;
}

/* A card removed clears VCC Power, unless Extension Control 1 keeps it. */
static void
pd6729_card_changed(exca_t *exca, int s)
{
    if (!exca->sock[s].card && !(exca->ext[s][EXT_CTL1] & CTL1_VCC_KEEP))
        exca->reg[s][EXCA_POWER] &= ~EXCA_POWER_VCC;
}

static const exca_chip_t pd6729_chip = {
    .name         = "CL-PD6729",
    .ident        = PD6729_IDENT,
    .chip_info    = PD6729_INFO,
    .status_set   = 0x80,
    .irq_levels   = 0xdeb8, /* 3, 4, 5, 7, 9-12, 14, 15 */
    .flags        = EXCA_IO_OFF | EXCA_MEM_UPPER,
    .ext_read     = pd6729_ext_read,
    .ext_write    = pd6729_ext_write,
    .reg_write    = pd6729_reg_write,
    .card_changed = pd6729_card_changed,
    .irq_update   = pd6729_irq_update,
};

/* --- PCI ------------------------------------------------------------------ */

static uint8_t
pd6729_io_read(uint16_t port, void *priv)
{
    pd6729_t *dev = (pd6729_t *) priv;

    if ((port - dev->io_base) >= 2)
        return 0xff;   /* +2 and +3: ignored */
    return exca_read(&dev->exca, port);
}

static void
pd6729_io_write(uint16_t port, uint8_t val, void *priv)
{
    pd6729_t *dev = (pd6729_t *) priv;

    if ((port - dev->io_base) < 2)
        exca_write(&dev->exca, port, val);
}

/* The Operation registers at Base Address 0 while I/O space is on; every
   window only while its space is. */
static void
pd6729_decode(pd6729_t *dev)
{
    const uint16_t base = ((dev->command & CMD_IO) && !(dev->bar & 0xffff0000)) ? (dev->bar & 0xfffc) : 0;

    if (base != dev->io_base) {
        if (dev->io_base)
            io_removehandler(dev->io_base, 4, pd6729_io_read, NULL, NULL, pd6729_io_write, NULL, NULL, dev);
        dev->io_base = base;
        if (base) {
            io_sethandler(base, 4, pd6729_io_read, NULL, NULL, pd6729_io_write, NULL, NULL, dev);
            pd6729_log("PD6729: Operation registers at %04X\n", base);
        }
    }
    exca_set_decode(&dev->exca, dev->command & CMD_IO, dev->command & CMD_MEM);
}

static uint8_t
pd6729_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    const pd6729_t *dev = (pd6729_t *) priv;

    switch (addr) {
        case 0x00:
            return PD6729_VENDOR & 0xff;
        case 0x01:
            return PD6729_VENDOR >> 8;
        case 0x02:
            return PD6729_DEVICE & 0xff;
        case 0x03:
            return PD6729_DEVICE >> 8;
        case 0x04:
            return (dev->command & CMD_RW_LOW) | CMD_STEPPING;
        case 0x05:
            return dev->command >> 8;
        case 0x07:
            return 0x04;   /* DEVSEL# timing: slow */
        case 0x08:
            return PD6729_REVISION;
        case 0x0a:
            return 0x05;   /* class 060500h: PCI-to-PCMCIA bridge */
        case 0x0b:
            return 0x06;
        case 0x10:
            return (dev->bar & 0xfc) | 0x01;
        case 0x11 ... 0x13:
            return dev->bar >> ((addr & 3) << 3);
        case 0x3c:
            return dev->int_line;
        case 0x3d:
            return PCI_INTA;
        default:
            return 0x00;
    }
}

static void
pd6729_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    pd6729_t *dev = (pd6729_t *) priv;

    switch (addr) {
        case 0x04:
            dev->command = (dev->command & 0x0100) | (val & CMD_RW_LOW);
            pd6729_decode(dev);
            break;
        case 0x05:
            dev->command = (dev->command & 0x00ff) | ((val & 0x01) << 8);
            break;
        case 0x10 ... 0x13: {
            const int shift = (addr & 3) << 3;

            dev->bar = (dev->bar & ~(0xffu << shift)) | ((uint32_t) val << shift);
            dev->bar &= 0xfffffffc;
            pd6729_decode(dev);
            break;
        }
        case 0x3c:
            dev->int_line = val;
            break;
        default:
            break;
    }
}

/* --- Device --------------------------------------------------------------- */

static void
pd6729_reset(void *priv)
{
    pd6729_t *dev = (pd6729_t *) priv;

    dev->command  = 0;
    dev->bar      = 0;
    dev->int_line = 0;
    memcpy(dev->impl, impl_reset, sizeof(dev->impl));
    pd6729_decode(dev);
    exca_reset(&dev->exca);
}

static void *
pd6729_init(const device_t *info)
{
    pd6729_t *dev = (pd6729_t *) calloc(1, sizeof(pd6729_t));

    dev->wiring = info->local ? WIRING_ISA : device_get_config_int("irq_wiring");
    memcpy(dev->impl, impl_reset, sizeof(dev->impl));
    exca_init(&dev->exca, &pd6729_chip, dev);
    exca_set_decode(&dev->exca, 0, 0);   /* PCI command clear */
    pci_add_card(PCI_ADD_NORMAL, pd6729_pci_read, pd6729_pci_write, dev, &dev->pci_slot);
    pd6729_log("PD6729: %s interrupt wiring\n", (dev->wiring == WIRING_ISA) ? "ISA" : "PCI");
    return dev;
}

static void
pd6729_close(void *priv)
{
    pd6729_t *dev = (pd6729_t *) priv;

    if (dev->io_base)
        io_removehandler(dev->io_base, 4, pd6729_io_read, NULL, NULL, pd6729_io_write, NULL, NULL, dev);
    exca_close(&dev->exca);
    free(dev);
}

static const device_config_t pd6729_config[] = {
    // clang-format off
    {
        .name        = "irq_wiring",
        .description = "Interrupt wiring",
        .type        = CONFIG_SELECTION,
        .default_int = WIRING_ISA,
        .selection   = {
            { .description = "ISA IRQs (laptop)",       .value = WIRING_ISA },
            { .description = "PCI INTA# (add-in card)", .value = WIRING_PCI },
            { .description = ""                                             }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t pcic_pd6729_device = {
    .name          = "Cirrus Logic CL-PD6729 PC Card controller",
    .internal_name = "pcic_pd6729",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = pd6729_init,
    .close         = pd6729_close,
    .reset         = pd6729_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = pd6729_config
};

/* On a board, its interrupt pins wired to ISA IRQs (the ThinkPad 380D). */
const device_t pcic_pd6729_onboard_device = {
    .name          = "Cirrus Logic CL-PD6729 PC Card controller (on board)",
    .internal_name = "pcic_pd6729_onboard",
    .flags         = DEVICE_PCI,
    .local         = 1,
    .init          = pd6729_init,
    .close         = pd6729_close,
    .reset         = pd6729_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
