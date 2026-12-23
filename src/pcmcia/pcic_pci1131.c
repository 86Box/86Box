/*
 * 86Box       A hypervisor and IBM PC system emulator.
 *
 *             The Texas Instruments PCI1131 PCI-to-CardBus controller: two
 *             PCI functions (one per socket, header type 82h) around the
 *             82365SL-compatible register set of pcic_exca.c, the CardBus
 *             socket registers, and the legacy index/data window.  The PC
 *             Card controller of the ThinkPad EPR dock, among others.
 *
 *             Each function is also a CardBus bridge: the bus number
 *             registers (18h-1Ah) number a one-device PCI bus behind it
 *             (pci.c, as pci_bridge.c does for PCI-PCI bridges), on which a
 *             CardBus card (pcmcia.h, cardbus_card_t) answers once its
 *             socket is powered through Socket Control and out of CRST#
 *             (bridge control bit 6).  The function claims host memory and
 *             I/O cycles inside its windows (1Ch-38h) and passes them to
 *             the card, which decodes them by its own BARs.  A socket holds
 *             a 16-bit card or a CardBus card.
 *
 * ---------------------------------------------------------------------------
 *
 * Sources.  The PCI1131 data sheet (XCPS011, December 1997) has no register
 * chapter.  Registers here come from the *PCI1130* data manual (SCPS003A,
 * February 1996, in the TI 1996 PCIbus Solutions Data Book), which it
 * calls its register-compatible predecessor, and from TI SCPA007 (PCI1131
 * interrupts).  Everything is therefore a PCI1130 fact applied to the
 * PCI1131 unless marked otherwise.  Marked [I] below: inference, no document.
 *
 *   PCI ID           104Ch:AC15h, revision 00h [I].  AC15h is from pci.ids
 *                    only (the PCI1130 is AC12h, revision 02h).
 *   Class            060700h.  Function 0 is socket A (INTA#), function 1
 *                    socket B (INTB#).  Functions 2-7 do not answer.
 *   10h              Socket/ExCA base: a 4 KiB memory BAR.  +000h the
 *                    CardBus socket registers, +800h the function's own
 *                    socket's ExCA registers (indexes 00h-3Fh).
 *   40h-43h          Subsystem vendor and device ID, per function, reset 0.
 *                    Read/write while 80h bit 5 is 0, else read only: Linux
 *                    (drivers/pcmcia/ti113x.h) names bit 5 TI113X_SCR_SUBSYSRW,
 *                    the PCI1211 data sheet (SCPS033A) describes it; the
 *                    PCI1130 data manual has 40h-43h read only (0) [I: which
 *                    the PCI1131 follows].  The ThinkPad 380D BIOS writes
 *                    them after setting bit 5, so they stay 0 there.
 *   44h              Legacy index/data: an I/O address (bits 15:2), Index at
 *                    base and Data at base+1, shared by both functions, ExCA
 *                    indexes 00h-3Fh socket A and 40h-7Fh socket B.  Zero
 *                    (its reset, bit 0 reads 1): not decoded.
 *   80h              System control.  Bit 5 (reset 1) makes ExCA 00h and
 *                    40h-43h read only.  [I] the reset value 00041020h: the data manual's
 *                    OCR'd default is garbled.
 *   90h-93h          retry status, card control (bits 5/4/3 PCI interrupt
 *                    enable, functional and CSC to PCI interrupt; bit 0 the
 *                    interrupt flag, write 1 to clear), device control,
 *                    buffer control.
 *   ExCA 00h         84h: 16-bit I/O and memory cards, 82365SL-DF revision 4.
 *   ExCA 3Ch         Memory window page register: A31-A24 of all five
 *                    windows of the socket.
 *
 * Socket registers (BAR0 + 00h-20h), per function: Socket Event, Mask,
 * Present State, Force Event, Socket Control, Socket Power Management.
 * Present State is derived from the socket: no card reads 30000006h (3.3 V
 * and 5 V sockets, CCD1 and CCD2 high); a 16-bit card sets bit 4, clears
 * the CCD bits and reads as a 5 V card [I: its voltage cannot be known]; a
 * CardBus card sets bit 5 instead, with the voltages it declares in bits
 * 13:10, CINT# in bit 6 while it is live, and BadVccReq (bit 9) for a Vcc
 * it cannot run on [I: the data manual does not say when it is set].
 * Writing Socket Control's Vcc field powers a 16-bit card through the same
 * switch as ExCA 02h bit 4; the PowerCycle event comes at once [I: the
 * data manual has it follow the TPS2202A power stream].
 *
 * Interrupts.  A card's functional interrupt is steered to the ISA IRQ in
 * ExCA 03h; when that field is 0 it goes to the socket's PCI INTx# if card
 * control enables it (bit 5 and bit 4) [I, from SCPA007 and the later TI
 * parts].  Status changes likewise use the ISA IRQ in ExCA 05h, else INTx#
 * (card control bits 5 and 3).  The Socket Event register's unmasked
 * events raise INTx# the same way.  Device control's interrupt mode (92h
 * bits 2:1) is kept but does not gate delivery [I].
 *
 * ExCA 16h (Card Detect and General Control): bits 7:6 the VS2/VS1 pins
 * (read only; open, so high [I: cards here are 5 V]), bit 5 the software
 * card detect interrupt (write only; Windows 98 probes which ISA IRQs work
 * with it), bits 4 and 1 read/write.  The data manual has the interrupt
 * only when ExCA 05h enables card detect; the core raises it regardless.
 *
 * Windows (1Ch-38h), per function.  Memory: base and limit bits 31:12, the
 * limit's low 12 bits taken as 1s.  I/O: base bits 31:2, of which 31:16 page
 * the limit too; limit bits 15:2, its low 2 bits taken as 1s; bits 1:0 of
 * both read 0 (no 16/32-bit indicator on this chip).  A window claims cycles
 * while the function's Command bit (0 I/O, 1 memory) is set and base <=
 * limit; [I] it claims nothing while its base or its limit register reads 0
 * (the data manual: "must not be 0 for the PCI1130 to claim"; the stricter
 * reading); [I] and only while a CardBus card is in the socket (the data
 * manual describes these windows for CardBus cards only; Windows 98 sets
 * them over a 16-bit card's ExCA windows, which decode that card).  An I/O
 * window paged above 64 KiB is out of reach of x86 port
 * cycles.  Where windows 0 and 1 overlap, a cycle reaches the card once.  Bridge
 * control bit 2 (ISA enable, per socket) keeps the last 768 bytes of each
 * 1 KiB below 64 KiB from being claimed.  A claimed cycle the card does not
 * take (in reset, unpowered, outside its BARs) is a CardBus master abort:
 * Secondary Status bit 13, reads all 1s [I: PCI-to-PCI bridge convention],
 * and with bridge control bit 5 set also Status bit 11 (signalled target
 * abort; the abort itself and SERR# are not signalled to the CPU).  Bridge
 * control bits 5, 3, 1 and 0 are common to both functions.
 *
 * Not modelled: the CardBus bus's own timing and arbitration, suspend and clock stop, distributed DMA
 * (94h, 98h kept), ring indicate, SMI, the retry flags, VGA enable (bridge
 * control bit 3: kept and logged, no forwarding of VGA addresses), prefetch
 * (bits 9:8: no effect), the card's own bus-master cycles (it reaches host
 * memory directly, without the bridge's Command bit 2 or inverse decoding).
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

#define PCI1131_VENDOR   0x104c
#define PCI1131_DEVICE   0xac15
#define PCI1131_REVISION 0x00

#define PCI1131_IDENT    0x84

#define CMD_IO           0x0001
#define CMD_MEM          0x0002
#define CMD_RW           0x0147 /* I/O, memory, master, parity response, SERR */
#define STATUS_W1C       0xf900 /* bits 15:11 and 8 */
#define STATUS_RESET     0x0200
#define STATUS_TABORT    0x0800
#define SEC_MASTER_ABORT 0x2000
#define BRIDGE_RW        0x07ef
#define BRIDGE_RESET     0x0340
#define BRIDGE_IREQ_ISA  0x0080
#define BRIDGE_CRST      0x0040
#define BRIDGE_MABORT    0x0020
#define BRIDGE_VGA       0x0008
#define BRIDGE_ISA       0x0004
#define BRIDGE_SHARED    0x002b /* bits 5, 3, 1, 0: common to both sockets */

#define SYS_RESET        0x00041020
#define SYS_RW           0x052f003f
#define SYS_IDENT_RO     0x00000020 /* ExCA 00h and 40h-43h read only */
#define SYS_FIXED        0x00001000 /* bit 12 reads 1 */
#define DEVCTL_RESET     0x70

#define CARD_IFG         0x01
#define CARD_CSC_PCI     0x08
#define CARD_FUNC_PCI    0x10
#define CARD_PCI_ENABLE  0x20

#define SOCK_EVENT       0x00
#define SOCK_MASK        0x04
#define SOCK_PRESENT     0x08
#define SOCK_FORCE       0x0c
#define SOCK_CONTROL     0x10
#define SOCK_PM          0x20
#define SOCK_REGS_END    0x24
#define EXCA_WINDOW      0x800
#define EXCA_WINDOW_END  0x840

#define EV_PWRCYCLE      0x08
#define EV_CCD           0x06
#define EV_ALL           0x0f

#define PS_SOCK_VOLTS    0x30000000 /* 3.3 V and 5 V capable socket     */
#define PS_5V_CARD       0x00000400
#define PS_3V_CARD       0x00000800
#define PS_XV_CARD       0x00001000
#define PS_YV_CARD       0x00002000
#define PS_BADVCC        0x00000200
#define PS_CBCARD        0x00000020
#define PS_PWRCYCLE      0x00000008
#define PS_CCD_ABSENT    0x00000006
#define PS_16BIT         0x00000010
#define PS_READY         0x00000040

#define CTL_VCC_SHIFT    4
#define CTL_VCC_5V       2
#define CTL_VCC_3V       3
#define CTL_VCC_XV       4
#define CTL_VCC_YV       5
#define CTL_RW           0xf7

struct pci1131_t;

typedef struct pci1131_fn_t {
    struct pci1131_t *dev;
    int               fn;
    mem_mapping_t     map;
    uint16_t          command;
    uint16_t          status;
    uint16_t          sec_status;
    uint16_t          bridge_ctl;
    uint32_t          bar;
    uint32_t          subsys;            /* 40h                          */
    uint8_t           int_line;
    uint8_t           cache_line;
    uint8_t           latency;
    uint8_t           bus[4];            /* 18h-1Bh                      */
    uint32_t          mem_base[2], mem_limit[2];
    uint32_t          io_base[2], io_limit[2];
    uint8_t           card_ctl;          /* 91h                          */
    uint8_t           event;
    uint8_t           mask;
    uint8_t           control;
    uint32_t          pm;
    int               int_out;           /* the INTx# output             */
    uint8_t           irq_state;
    uint8_t           bus_index;         /* the CardBus bus's index in pci.c */
    uint8_t           cb_slot;
    const cardbus_card_t *cb_card;       /* the CardBus card in the socket */
    int               cb_live;           /* powered and out of CRST#     */
    int               cb_badvcc;         /* BadVccReq                    */
    int               cint;              /* the card's CINT#             */
} pci1131_fn_t;

/* One memory or I/O window of a function, as claimed in the host. */
typedef struct pci1131_win_t {
    pci1131_fn_t *f;
    int           n;    /* window 0 or 1 */
    uint32_t      base; /* the range claimed in the host; size 0: none */
    uint32_t      size;
    mem_mapping_t map; /* a memory window's mapping */
} pci1131_win_t;

typedef struct pci1131_t {
    exca_t        exca; /* first: the core's callbacks get it */
    pci1131_fn_t  fn[2];
    pci1131_win_t io_win[2][2]; /* [function][window] */
    pci1131_win_t mem_win[2][2];
    uint32_t      legacy;  /* 44h */
    uint32_t      sys_ctl; /* 80h */
    uint8_t       retry;   /* 90h */
    uint8_t       dev_ctl; /* 92h */
    uint8_t       buf_ctl; /* 93h */
    uint32_t      dma[2];  /* 94h, 98h */
    uint8_t       pci_slot;
    uint16_t      isa_lines; /* ISA IRQs raised */
    uint16_t      io_base;   /* legacy index/data port; 0: not decoded */
    int           in_ctl;    /* Socket Control is driving ExCA power */
} pci1131_t;

#ifdef ENABLE_PCI1131_LOG
int pci1131_do_log = ENABLE_PCI1131_LOG;

static void
pci1131_log(const char *fmt, ...)
{
    va_list ap;

    if (pci1131_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define pci1131_log(fmt, ...)
#endif

/* --- Socket state --------------------------------------------------------- */

/* The CardBus cards in the machine's sockets, whether their controller
   exists yet or not; which controller has a socket is pcic_exca.c's. */
static const cardbus_card_t *cardbus_fitted[PCMCIA_SOCKETS];

static const exca_chip_t pci1131_chip;

/* The PCI1131 that has the machine's socket, and its own number for it. */
static struct pci1131_t *
pci1131_owner(int socket, int *s)
{
    exca_t *exca = exca_socket_owner(socket, s);

    return (exca && (exca->chip == &pci1131_chip)) ? (struct pci1131_t *) exca->host : NULL;
}

/* Socket s's letter, as the machine names it. */
#define SOCK_LETTER(dev, s) ('A' + (((dev)->exca.first < 0) ? 0 : (dev)->exca.first) + (s))

static uint32_t
pci1131_present(const pci1131_t *dev, int s)
{
    const pci1131_fn_t *f    = &dev->fn[s];
    const exca_socket_t *sock = &dev->exca.sock[s];
    uint32_t             ret  = PS_SOCK_VOLTS;

    if (f->cb_card) {
        const uint8_t v = f->cb_card->voltages;

        ret |= PS_CBCARD;
        if (v & CARDBUS_5V)
            ret |= PS_5V_CARD;
        if (v & CARDBUS_3V)
            ret |= PS_3V_CARD;
        if (v & CARDBUS_XV)
            ret |= PS_XV_CARD;
        if (v & CARDBUS_YV)
            ret |= PS_YV_CARD;
        if (f->cb_badvcc)
            ret |= PS_BADVCC;
        if (f->cb_live && f->cint)
            ret |= PS_READY;   /* bit 6 is CINT# for a CardBus card */
        if ((f->control >> CTL_VCC_SHIFT) & 7)
            ret |= PS_PWRCYCLE;
        return ret;
    }
    if (!sock->card)
        return ret | PS_CCD_ABSENT;
    ret |= PS_16BIT | PS_5V_CARD;
    if (sock->live)
        ret |= PS_READY;
    if ((f->control >> CTL_VCC_SHIFT) & 7)
        ret |= PS_PWRCYCLE;
    return ret;
}

/* --- CardBus cards -------------------------------------------------------- */

static void pci1131_irq_update(exca_t *exca);

/* Whether the card is powered, on a Vcc it can run on, and out of CRST#;
   it is reset whenever it stops being. */
static void
pci1131_cb_update(pci1131_t *dev, int s)
{
    pci1131_fn_t *f   = &dev->fn[s];
    const int     vcc = (f->control >> CTL_VCC_SHIFT) & 7;
    int           live = 0;
    int           bad  = 0;

    if (f->cb_card && vcc) {
        const uint8_t need = (vcc == CTL_VCC_5V) ? CARDBUS_5V : (vcc == CTL_VCC_3V) ? CARDBUS_3V : (vcc == CTL_VCC_XV) ? CARDBUS_XV : (vcc == CTL_VCC_YV) ? CARDBUS_YV : 0;

        if (need & f->cb_card->voltages)
            live = !(f->bridge_ctl & BRIDGE_CRST);
        else
            bad = 1;
    }
    f->cb_badvcc = bad;
    if (live != f->cb_live) {
        pci1131_log("PCI1131: socket %c CardBus card %s\n", SOCK_LETTER(dev, s), live ? "live" : "off / in reset");
        if (!live && f->cb_card && f->cb_card->reset)
            f->cb_card->reset(f->cb_card->priv);
        f->cb_live = live;
        if (!live)
            f->cint = 0;
    }
    exca_irq_refresh(&dev->exca);
}

static uint8_t
pci1131_cb_read(int func, int addr, int len, void *priv)
{
    const pci1131_fn_t *f = (pci1131_fn_t *) priv;

    if (!f->cb_card || !f->cb_live || !f->cb_card->pci_read)
        return 0xff;
    return f->cb_card->pci_read(func, addr, len, f->cb_card->priv);
}

static void
pci1131_cb_write(int func, int addr, int len, uint8_t val, void *priv)
{
    const pci1131_fn_t *f = (pci1131_fn_t *) priv;

    if (f->cb_card && f->cb_live && f->cb_card->pci_write)
        f->cb_card->pci_write(func, addr, len, val, f->cb_card->priv);
}

/* Put what socket s should hold into it.  A different card from before is
   a card detect change, and takes the power with it. */
static void
pci1131_cb_set(pci1131_t *dev, int s)
{
    pci1131_fn_t         *f    = &dev->fn[s];
    const cardbus_card_t *card = cardbus_fitted[dev->exca.first + s];

    if (card && dev->exca.sock[s].card) {
        pclog("PCI1131: socket %c holds a 16-bit card: CardBus card refused\n", SOCK_LETTER(dev, s));
        cardbus_fitted[dev->exca.first + s] = NULL;
        card              = NULL;
    }
    if (f->cb_card == card)
        return;
    pci1131_log("PCI1131: socket %c CardBus card %s\n", SOCK_LETTER(dev, s), card ? "inserted" : "removed");
    f->control &= ~(7 << CTL_VCC_SHIFT);
    pci1131_cb_update(dev, s);   /* resets the old card */
    f->cb_card = card;
    f->cint    = 0;
    if (dev->exca.running)
        f->event |= EV_CCD;
    pci1131_cb_update(dev, s);
}

void
cardbus_insert(int socket, const cardbus_card_t *card)
{
    pci1131_t *dev;
    int        s;

    if ((socket < 0) || (socket >= PCMCIA_SOCKETS))
        return;
    cardbus_fitted[socket] = card;
    if ((dev = pci1131_owner(socket, &s)))
        pci1131_cb_set(dev, s);
}

int
pcmcia_socket_is_cardbus(int socket)
{
    int s;

    return pci1131_owner(socket, &s) != NULL;
}

void
cardbus_card_irq(int socket, int level)
{
    int        s;
    pci1131_t *dev = pci1131_owner(socket, &s);

    if (!dev)
        return;
    dev->fn[s].cint = !!level;
    exca_irq_refresh(&dev->exca);
}

/* --- Interrupts ----------------------------------------------------------- */

static void
pci1131_irq_update(exca_t *exca)
{
    pci1131_t *dev = (pci1131_t *) exca->host;
    uint16_t   isa = 0;
    int        out[2] = { 0, 0 };

    for (int s = 0; s < EXCA_SOCKETS; s++) {
        const pci1131_fn_t *f = &dev->fn[s];
        const int           pci_on = (f->card_ctl & CARD_PCI_ENABLE) != 0;
        exca_irq_t          irq;

        exca_socket_irq(exca, s, &irq);

        if (irq.card_on) {
            if (irq.card_level)
                isa |= 1 << irq.card_level;
            else if (pci_on && (f->card_ctl & CARD_FUNC_PCI))
                out[s] = 1;
        }
        if (irq.mgmt_on) {
            if (irq.mgmt_level)
                isa |= 1 << irq.mgmt_level;
            else if (pci_on && (f->card_ctl & CARD_CSC_PCI))
                out[s] = 1;
        }
        if ((f->event & f->mask) && pci_on && (f->card_ctl & CARD_CSC_PCI))
            out[s] = 1;
        /* A CardBus card's CINT# (Present State bit 6, always enabled): with bridge
           control bit 7 clear it goes to the socket's PCI INTx# if functional
           interrupts are enabled there; with it set, to the ISA IRQ in the low
           nibble of ExCA 03h, as a 16-bit card's IREQ# does (no IRQ: no line)
           [PCI1130 data manual, bridge control register, bit 7]. */
        if (f->cb_live && f->cint) {
            if (f->bridge_ctl & BRIDGE_IREQ_ISA) {
                if (irq.card_level)
                    isa |= 1 << irq.card_level;
            } else if (pci_on && (f->card_ctl & CARD_FUNC_PCI))
                out[s] = 1;
        }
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
    if (isa != dev->isa_lines)
        pci1131_log("PCI1131: ISA IRQ lines %04X -> %04X\n", dev->isa_lines, isa);
    dev->isa_lines = isa;

    for (int s = 0; s < EXCA_SOCKETS; s++) {
        pci1131_fn_t *f = &dev->fn[s];

        if (out[s] != f->int_out) {
            if (out[s]) {
                pci_set_irq(dev->pci_slot, PCI_INTA + s, &f->irq_state);
                f->card_ctl |= CARD_IFG;
            } else
                pci_clear_irq(dev->pci_slot, PCI_INTA + s, &f->irq_state);
            f->int_out = out[s];
        }
    }
}

/* --- ExCA hooks ----------------------------------------------------------- */

static uint8_t
pci1131_ext_read(UNUSED(exca_t *exca), UNUSED(int s), UNUSED(uint8_t idx))
{
    return 0x00;   /* 2Eh/2Fh are reserved */
}

static void
pci1131_ext_write(UNUSED(exca_t *exca), UNUSED(int s), UNUSED(uint8_t idx), UNUSED(uint8_t val))
{
}

static uint8_t
pci1131_reg_write(exca_t *exca, int s, int r, uint8_t val)
{
    pci1131_t *dev = (pci1131_t *) exca->host;

    if ((r == EXCA_IDENT) && (dev->sys_ctl & SYS_IDENT_RO))
        return exca->reg[s][r];
    if (r == EXCA_MISC1) {
        /* Card Detect and General Control: VS2/VS1 read only (open, so
           high), bit 5 the software card detect interrupt (the core acts
           on it and clears it), bits 4 and 1 read/write, the rest 0. */
        return (val & 0x32) | 0xc0;
    }
    if ((r == EXCA_POWER) && !dev->in_ctl) {
        /* The same switch Socket Control's Vcc field works. */
        pci1131_fn_t *f = &dev->fn[s];

        /* Bits 4-3 are the Vcc request: 10 = 5 V, 11 = 3.3 V, 00 and 01 off
           [D30].  Windows 95 sets 3.3 V for a CardBus card through here as
           well as through Socket Control, and a 3.3 V-only card must not be
           given 5 V by it. */
        const int req = (val >> 3) & 3;

        f->control &= ~(7 << CTL_VCC_SHIFT);
        if (req == 2)
            f->control |= CTL_VCC_5V << CTL_VCC_SHIFT;
        else if (req == 3)
            f->control |= CTL_VCC_3V << CTL_VCC_SHIFT;
        pci1131_cb_update(dev, s);
    }
    return val;
}

static void
pci1131_card_changed(exca_t *exca, int s)
{
    pci1131_t    *dev = (pci1131_t *) exca->host;
    pci1131_fn_t *f   = &dev->fn[s];

    if (!exca->sock[s].card)
        f->control &= ~(7 << CTL_VCC_SHIFT);   /* power goes with the card [I] */
    if (exca->running)
        f->event |= EV_CCD;
}

static const exca_chip_t pci1131_chip = {
    .name         = "PCI1131",
    .ident        = PCI1131_IDENT,
    .chip_info    = 0,
    .status_set   = 0x00,
    .irq_levels   = 0xdeb8, /* 3, 4, 5, 7, 9-12, 14, 15 [I] */
    .flags        = EXCA_IDENT_RW | EXCA_MEM_PAGE_REG | EXCA_NO_INFO | EXCA_SW_IRQ,
    .ext_read     = pci1131_ext_read,
    .ext_write    = pci1131_ext_write,
    .reg_write    = pci1131_reg_write,
    .card_changed = pci1131_card_changed,
    .irq_update   = pci1131_irq_update,
};

/* --- Socket registers and the memory window -------------------------------- */

static uint32_t
pci1131_sock_read(pci1131_t *dev, int s, uint32_t off)
{
    const pci1131_fn_t *f = &dev->fn[s];

    switch (off) {
        case SOCK_EVENT:
            return f->event;
        case SOCK_MASK:
            return f->mask;
        case SOCK_PRESENT:
            return pci1131_present(dev, s);
        case SOCK_CONTROL:
            return f->control;
        case SOCK_PM:
            return f->pm;
        default:
            return 0;
    }
}

/* A write of the bytes m selects of val to the dword at off. */
static void
pci1131_sock_write(pci1131_t *dev, int s, uint32_t off, uint32_t val, uint32_t m)
{
    pci1131_fn_t *f = &dev->fn[s];
    const uint32_t cur = pci1131_sock_read(dev, s, off);
    const uint32_t mrg = (cur & ~m) | (val & m);

    pci1131_log("PCI1131: socket %c register %02X write %08X (bytes %08X)\n", SOCK_LETTER(dev, s), off, val, m);

    switch (off) {
        case SOCK_EVENT:
            f->event &= ~(val & m & EV_ALL);
            break;
        case SOCK_MASK:
            f->mask = mrg & EV_ALL;
            break;
        case SOCK_FORCE:
            f->event |= val & m & EV_ALL;
            break;
        case SOCK_CONTROL: {
            const uint8_t old = f->control;

            f->control = mrg & CTL_RW;
            if ((old ^ f->control) & (7 << CTL_VCC_SHIFT)) {
                const int vcc = (f->control >> CTL_VCC_SHIFT) & 7;
                const int on  = (vcc == CTL_VCC_5V) || (vcc == CTL_VCC_3V);

                pci1131_log("PCI1131: socket %c Vcc %d, Vpp %d\n", SOCK_LETTER(dev, s), vcc, f->control & 7);
                f->event |= EV_PWRCYCLE;
                dev->in_ctl = 1;
                /* The same request in ExCA 02h: bits 4-3 = 10 for 5 V, 11 for 3.3 V. */
                exca_reg_write(&dev->exca, s, EXCA_POWER,
                               (dev->exca.reg[s][EXCA_POWER] & ~0x18) | (on ? ((vcc == CTL_VCC_3V) ? 0x18 : 0x10) : 0));
                dev->in_ctl = 0;
                pci1131_cb_update(dev, s);
            }
            break;
        }
        case SOCK_PM:
            f->pm = mrg & 0x00010001;
            break;
        default:
            break;
    }
    exca_irq_refresh(&dev->exca);
}

static uint8_t
pci1131_mem_readb(uint32_t addr, void *priv)
{
    pci1131_fn_t *f   = (pci1131_fn_t *) priv;
    const uint32_t off = addr & 0xfff;

    if ((off >= EXCA_WINDOW) && (off < EXCA_WINDOW_END))
        return exca_reg_read(&f->dev->exca, f->fn, off - EXCA_WINDOW);
    if (off < SOCK_REGS_END)
        return pci1131_sock_read(f->dev, f->fn, off & ~3u) >> ((off & 3) << 3);
    return 0x00;
}

static uint16_t
pci1131_mem_readw(uint32_t addr, void *priv)
{
    return pci1131_mem_readb(addr, priv) | (pci1131_mem_readb(addr + 1, priv) << 8);
}

static uint32_t
pci1131_mem_readl(uint32_t addr, void *priv)
{
    return pci1131_mem_readw(addr, priv) | ((uint32_t) pci1131_mem_readw(addr + 2, priv) << 16);
}

static void
pci1131_mem_writeb(uint32_t addr, uint8_t val, void *priv)
{
    pci1131_fn_t *f   = (pci1131_fn_t *) priv;
    const uint32_t off = addr & 0xfff;

    if ((off >= EXCA_WINDOW) && (off < EXCA_WINDOW_END))
        exca_reg_write(&f->dev->exca, f->fn, off - EXCA_WINDOW, val);
    else if (off < SOCK_REGS_END)
        pci1131_sock_write(f->dev, f->fn, off & ~3u, (uint32_t) val << ((off & 3) << 3), 0xffu << ((off & 3) << 3));
}

static void
pci1131_mem_writew(uint32_t addr, uint16_t val, void *priv)
{
    pci1131_mem_writeb(addr, val & 0xff, priv);
    pci1131_mem_writeb(addr + 1, val >> 8, priv);
}

static void
pci1131_mem_writel(uint32_t addr, uint32_t val, void *priv)
{
    const uint32_t off = addr & 0xfff;

    if ((off < SOCK_REGS_END) && !(off & 3)) {
        pci1131_fn_t *f = (pci1131_fn_t *) priv;

        pci1131_sock_write(f->dev, f->fn, off, val, 0xffffffff);
        return;
    }
    pci1131_mem_writew(addr, val & 0xffff, priv);
    pci1131_mem_writew(addr + 2, val >> 16, priv);
}

/* --- Decoding ------------------------------------------------------------- */

static void
pci1131_io_write(uint16_t port, uint8_t val, void *priv)
{
    pci1131_t *dev = (pci1131_t *) priv;

    if ((port - dev->io_base) < 2)
        exca_write(&dev->exca, port, val);
}

static uint8_t
pci1131_io_read(uint16_t port, void *priv)
{
    pci1131_t *dev = (pci1131_t *) priv;

    if ((port - dev->io_base) >= 2)
        return 0xff;
    return exca_read(&dev->exca, port);
}

/* --- Windows to the CardBus card ----------------------------------------- */

/* The address range memory window n of function f claims: 0 if none. */
static int
pci1131_mem_window(const pci1131_fn_t *f, int n, uint32_t *lo, uint32_t *hi)
{
    if (!(f->command & CMD_MEM) || !f->mem_base[n] || !f->mem_limit[n])
        return 0;
    *lo = f->mem_base[n];
    *hi = f->mem_limit[n] | 0xfff;
    return *lo <= *hi;
}

/* Likewise I/O window n: the base's bits 31:16 page the limit too. */
static int
pci1131_io_window(const pci1131_fn_t *f, int n, uint32_t *lo, uint32_t *hi)
{
    if (!(f->command & CMD_IO) || !f->io_base[n] || !f->io_limit[n])
        return 0;
    *lo = f->io_base[n];
    *hi = (f->io_base[n] & 0xffff0000) | f->io_limit[n] | 3;
    return *lo <= *hi;
}

/* Whether window w claims the cycle at addr: inside it, and for I/O not cut
   out by ISA enable nor already claimed by window 0 (io.c runs every handler
   on a port; mem.c runs one mapping per address, so memory needs no check). */
static int
pci1131_claims(const pci1131_win_t *w, int mem, uint32_t addr)
{
    const pci1131_fn_t *f = w->f;
    uint32_t            lo;
    uint32_t            hi;

    if (!f->cb_card)
        return 0;   /* no CardBus interface: a 16-bit card has its ExCA windows */
    if (mem)
        return pci1131_mem_window(f, w->n, &lo, &hi) && (addr >= lo) && (addr <= hi);
    if (!pci1131_io_window(f, w->n, &lo, &hi) || (addr < lo) || (addr > hi))
        return 0;
    if ((f->bridge_ctl & BRIDGE_ISA) && (addr < 0x10000) && (addr & 0x300))
        return 0;
    return !w->n || !pci1131_io_window(f, 0, &lo, &hi) || (addr < lo) || (addr > hi);
}

/* A claimed cycle no CardBus target took. */
static void
pci1131_master_abort(pci1131_fn_t *f, int mem, uint32_t addr)
{
    pci1131_log("PCI1131: socket %c %s %08X: master abort on CardBus\n", 'A' + f->fn, mem ? "memory" : "I/O", addr);
    f->sec_status |= SEC_MASTER_ABORT;
    if (f->bridge_ctl & BRIDGE_MABORT)
        f->status |= STATUS_TABORT;
}

static uint32_t
pci1131_fwd_read(pci1131_win_t *w, int mem, uint32_t addr, int len)
{
    pci1131_fn_t         *f    = w->f;
    const cardbus_card_t *card = f->cb_card;
    const uint32_t        ones = (len == 4) ? 0xffffffff : ((1u << (len << 3)) - 1);
    uint32_t              val  = ones;

    if (!pci1131_claims(w, mem, addr))
        return ones;
    if (f->cb_live && card) {
        int (*rd)(uint32_t, int, uint32_t *, void *) = mem ? card->mem_read : card->io_read;

        if (rd && rd(addr, len, &val, card->priv))
            return val & ones;
    }
    pci1131_master_abort(f, mem, addr);
    return ones;
}

static void
pci1131_fwd_write(pci1131_win_t *w, int mem, uint32_t addr, int len, uint32_t val)
{
    pci1131_fn_t         *f    = w->f;
    const cardbus_card_t *card = f->cb_card;

    if (!pci1131_claims(w, mem, addr))
        return;
    if (f->cb_live && card) {
        int (*wr)(uint32_t, int, uint32_t, void *) = mem ? card->mem_write : card->io_write;

        if (wr && wr(addr, len, val, card->priv))
            return;
    }
    pci1131_master_abort(f, mem, addr);
}

static uint8_t
pci1131_win_inb(uint16_t port, void *priv)
{
    return pci1131_fwd_read(priv, 0, port, 1);
}

static uint16_t
pci1131_win_inw(uint16_t port, void *priv)
{
    return pci1131_fwd_read(priv, 0, port, 2);
}

static uint32_t
pci1131_win_inl(uint16_t port, void *priv)
{
    return pci1131_fwd_read(priv, 0, port, 4);
}

static void
pci1131_win_outb(uint16_t port, uint8_t val, void *priv)
{
    pci1131_fwd_write(priv, 0, port, 1, val);
}

static void
pci1131_win_outw(uint16_t port, uint16_t val, void *priv)
{
    pci1131_fwd_write(priv, 0, port, 2, val);
}

static void
pci1131_win_outl(uint16_t port, uint32_t val, void *priv)
{
    pci1131_fwd_write(priv, 0, port, 4, val);
}

static uint8_t
pci1131_win_readb(uint32_t addr, void *priv)
{
    return pci1131_fwd_read(priv, 1, addr, 1);
}

static uint16_t
pci1131_win_readw(uint32_t addr, void *priv)
{
    return pci1131_fwd_read(priv, 1, addr, 2);
}

static uint32_t
pci1131_win_readl(uint32_t addr, void *priv)
{
    return pci1131_fwd_read(priv, 1, addr, 4);
}

static void
pci1131_win_writeb(uint32_t addr, uint8_t val, void *priv)
{
    pci1131_fwd_write(priv, 1, addr, 1, val);
}

static void
pci1131_win_writew(uint32_t addr, uint16_t val, void *priv)
{
    pci1131_fwd_write(priv, 1, addr, 2, val);
}

static void
pci1131_win_writel(uint32_t addr, uint32_t val, void *priv)
{
    pci1131_fwd_write(priv, 1, addr, 4, val);
}

/* Install (on) or remove an I/O window's port handlers, in pieces io.c can take. */
static void
pci1131_io_handlers(pci1131_win_t *w, int on)
{
    for (uint32_t off = 0; off < w->size; off += 0x8000) {
        const uint16_t base = (uint16_t) (w->base + off);
        const uint16_t size = (uint16_t) (((w->size - off) > 0x8000) ? 0x8000 : (w->size - off));

        if (on)
            io_sethandler(base, size, pci1131_win_inb, pci1131_win_inw, pci1131_win_inl,
                          pci1131_win_outb, pci1131_win_outw, pci1131_win_outl, w);
        else
            io_removehandler(base, size, pci1131_win_inb, pci1131_win_inw, pci1131_win_inl,
                             pci1131_win_outb, pci1131_win_outw, pci1131_win_outl, w);
    }
}

/* Claim in the host what function s's windows cover.  ISA enable and the
   overlap of the two windows are decided per cycle (pci1131_claims). */
static void
pci1131_windows(pci1131_t *dev, int s)
{
    const pci1131_fn_t *f = &dev->fn[s];

    for (int n = 0; n < 2; n++) {
        pci1131_win_t *w    = &dev->io_win[s][n];
        pci1131_win_t *m    = &dev->mem_win[s][n];
        uint32_t       base = 0;
        uint32_t       size = 0;
        uint32_t       lo;
        uint32_t       hi;

        if (pci1131_io_window(f, n, &lo, &hi)) {
            if (lo & 0xffff0000)
                pci1131_log("PCI1131: socket %c I/O window %d at %08X: above 64 KiB, no port reaches it\n", SOCK_LETTER(dev, s), n, lo);
            else {
                base = lo;
                size = hi - lo + 1;
            }
        }
        if ((base != w->base) || (size != w->size)) {
            if (w->size)
                pci1131_io_handlers(w, 0);
            w->base = base;
            w->size = size;
            if (size) {
                pci1131_io_handlers(w, 1);
                pci1131_log("PCI1131: socket %c I/O window %d %04X-%04X\n", SOCK_LETTER(dev, s), n, base, base + size - 1);
            }
        }

        base = 0;
        size = 0;
        if (pci1131_mem_window(f, n, &lo, &hi)) {
            base = lo;
            size = hi - lo + 1;
        }
        if ((base != m->base) || (size != m->size)) {
            m->base = base;
            m->size = size;
            if (size) {
                mem_mapping_set_addr(&m->map, base, size);
                pci1131_log("PCI1131: socket %c memory window %d %08X-%08X\n", SOCK_LETTER(dev, s), n, base, base + size - 1);
            } else
                mem_mapping_disable(&m->map);
        }
    }
}

static void
pci1131_decode(pci1131_t *dev)
{
    const uint16_t cmd  = dev->fn[0].command | dev->fn[1].command;
    const uint16_t base = (cmd & CMD_IO) ? (dev->legacy & 0xfffc) : 0;

    if (base != dev->io_base) {
        if (dev->io_base)
            io_removehandler(dev->io_base, 2, pci1131_io_read, NULL, NULL, pci1131_io_write, NULL, NULL, dev);
        dev->io_base = base;
        if (base) {
            io_sethandler(base, 2, pci1131_io_read, NULL, NULL, pci1131_io_write, NULL, NULL, dev);
            pci1131_log("PCI1131: legacy Index/Data at %04X\n", base);
        }
    }
    for (int s = 0; s < 2; s++) {
        pci1131_fn_t *f = &dev->fn[s];

        if ((f->command & CMD_MEM) && f->bar)
            mem_mapping_set_addr(&f->map, f->bar, 0x1000);
        else
            mem_mapping_disable(&f->map);
        pci1131_windows(dev, s);
    }
    exca_set_decode(&dev->exca, cmd & CMD_IO, cmd & CMD_MEM);
}

/* --- PCI configuration ---------------------------------------------------- */

static uint8_t
pci1131_pci_read(int func, int addr, UNUSED(int len), void *priv)
{
    pci1131_t          *dev = (pci1131_t *) priv;
    const pci1131_fn_t *f;
    uint32_t            v = 0;

    if ((func < 0) || (func > 1))
        return 0xff;
    f = &dev->fn[func];

    switch (addr & ~3) {
        case 0x00:
            v = PCI1131_VENDOR | (PCI1131_DEVICE << 16);
            break;
        case 0x04:
            v = (f->command & CMD_RW) | ((uint32_t) f->status << 16);
            break;
        case 0x08:
            v = PCI1131_REVISION | 0x06070000;
            break;
        case 0x0c:
            v = f->cache_line | (f->latency << 8) | (0x82u << 16);
            break;
        case 0x10:
            v = f->bar;
            break;
        case 0x14:
            v = (uint32_t) f->sec_status << 16;
            break;
        case 0x18:
            v = f->bus[0] | (f->bus[1] << 8) | (f->bus[2] << 16) | ((uint32_t) f->bus[3] << 24);
            break;
        case 0x1c:
            v = f->mem_base[0];
            break;
        case 0x20:
            v = f->mem_limit[0];
            break;
        case 0x24:
            v = f->mem_base[1];
            break;
        case 0x28:
            v = f->mem_limit[1];
            break;
        case 0x2c:
            v = f->io_base[0];
            break;
        case 0x30:
            v = f->io_limit[0];
            break;
        case 0x34:
            v = f->io_base[1];
            break;
        case 0x38:
            v = f->io_limit[1];
            break;
        case 0x3c:
            v = f->int_line | ((uint32_t) (func + 1) << 8) | ((uint32_t) f->bridge_ctl << 16);
            break;
        case 0x40:
            v = f->subsys;
            break;
        case 0x44:
            v = dev->legacy | 1;
            break;
        case 0x80:
            v = dev->sys_ctl | SYS_FIXED;
            break;
        case 0x90:
            v = dev->retry | ((uint32_t) f->card_ctl << 8) | ((uint32_t) dev->dev_ctl << 16) | ((uint32_t) dev->buf_ctl << 24);
            break;
        case 0x94:
            v = dev->dma[0];
            break;
        case 0x98:
            v = dev->dma[1];
            break;
        default:
            break;
    }
    return v >> ((addr & 3) << 3);
}

static void
pci1131_pci_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    pci1131_t    *dev = (pci1131_t *) priv;
    pci1131_fn_t *f;
    const int     sh = (addr & 3) << 3;

    pci1131_log("PCI1131: function %d config %02X = %02X\n", func, addr, val);
    uint32_t      m  = 0xffu << sh;
    uint32_t      v  = (uint32_t) val << sh;

    if ((func < 0) || (func > 1))
        return;
    f = &dev->fn[func];

#define MERGE(old, mask) (((old) & ~(m & (mask))) | (v & (m & (mask))))

    switch (addr & ~3) {
        case 0x04:
            f->command = (uint16_t) MERGE((uint32_t) f->command, CMD_RW);
            if (addr >= 0x06)
                f->status &= ~((v >> 16) & STATUS_W1C);
            pci1131_decode(dev);
            break;
        case 0x0c:
            if ((addr & 3) == 0)
                f->cache_line = val;
            else if ((addr & 3) == 1)
                f->latency = val;
            break;
        case 0x10:
            f->bar = MERGE(f->bar, 0xfffff000);
            pci1131_decode(dev);
            break;
        case 0x14:
            if (addr >= 0x16)
                f->sec_status &= ~((v >> 16) & STATUS_W1C);
            break;
        case 0x18:
            f->bus[addr & 3] = val;
            if ((addr & 3) == 1) {
                pci1131_log("PCI1131: function %d CardBus bus number %02X\n", func, val);
                pci_remap_bus(f->bus_index, val);
            }
            break;
        case 0x1c:
            f->mem_base[0] = MERGE(f->mem_base[0], 0xfffff000);
            pci1131_windows(dev, func);
            break;
        case 0x20:
            f->mem_limit[0] = MERGE(f->mem_limit[0], 0xfffff000);
            pci1131_windows(dev, func);
            break;
        case 0x24:
            f->mem_base[1] = MERGE(f->mem_base[1], 0xfffff000);
            pci1131_windows(dev, func);
            break;
        case 0x28:
            f->mem_limit[1] = MERGE(f->mem_limit[1], 0xfffff000);
            pci1131_windows(dev, func);
            break;
        case 0x2c:
            f->io_base[0] = MERGE(f->io_base[0], 0xfffffffc);
            pci1131_windows(dev, func);
            break;
        case 0x30:
            f->io_limit[0] = MERGE(f->io_limit[0], 0x0000fffc);
            pci1131_windows(dev, func);
            break;
        case 0x34:
            f->io_base[1] = MERGE(f->io_base[1], 0xfffffffc);
            pci1131_windows(dev, func);
            break;
        case 0x38:
            f->io_limit[1] = MERGE(f->io_limit[1], 0x0000fffc);
            pci1131_windows(dev, func);
            break;
        case 0x3c:
            if ((addr & 3) == 0)
                f->int_line = val;
            else if (addr >= 0x3e) {
                const uint16_t old = f->bridge_ctl;

                f->bridge_ctl = (uint16_t) (MERGE((uint32_t) f->bridge_ctl << 16, (uint32_t) BRIDGE_RW << 16) >> 16);
                /* Bits 5, 3, 1 and 0 are one register for both sockets. */
                dev->fn[func ^ 1].bridge_ctl = (dev->fn[func ^ 1].bridge_ctl & ~BRIDGE_SHARED) | (f->bridge_ctl & BRIDGE_SHARED);
                if ((f->bridge_ctl & ~old) & BRIDGE_VGA)
                    pci1131_log("PCI1131: VGA enable set: VGA addresses are not forwarded (not modelled)\n");
                pci1131_cb_update(dev, func);
            }
            break;
        case 0x40:
            if (!(dev->sys_ctl & SYS_IDENT_RO))
                f->subsys = MERGE(f->subsys, 0xffffffff);
            break;
        case 0x44:
            dev->legacy = MERGE(dev->legacy, 0x0000fffc);
            pci1131_decode(dev);
            break;
        case 0x80:
            dev->sys_ctl = MERGE(dev->sys_ctl, SYS_RW);
            break;
        case 0x90:
            if ((addr & 3) == 0)
                dev->retry = (dev->retry & ~(val & 0x3f) & 0x3f) | (val & 0xc0);
            else if ((addr & 3) == 1) {
                f->card_ctl = (f->card_ctl & CARD_IFG) | (val & 0xfe);
                if (val & CARD_IFG)
                    f->card_ctl &= ~CARD_IFG;
                exca_irq_refresh(&dev->exca);
            } else if ((addr & 3) == 2)
                dev->dev_ctl = (val & 0x6f) | 0x10;
            else
                dev->buf_ctl = val;
            break;
        case 0x94:
            dev->dma[0] = MERGE(dev->dma[0], 0xffffffff);
            break;
        case 0x98:
            dev->dma[1] = MERGE(dev->dma[1], 0xffffffff);
            break;
        default:
            break;
    }
#undef MERGE
}

/* --- Device --------------------------------------------------------------- */

static void
pci1131_reset(void *priv)
{
    pci1131_t *dev = (pci1131_t *) priv;

    for (int s = 0; s < 2; s++) {
        pci1131_fn_t         *f      = &dev->fn[s];
        const mem_mapping_t   map    = f->map;
        const uint8_t         bus    = f->bus_index;
        const uint8_t         slot   = f->cb_slot;
        const cardbus_card_t *card   = f->cb_card;

        if (f->cb_live && card && card->reset)
            card->reset(card->priv);   /* power goes with the reset */
        memset(f, 0, sizeof(*f));
        f->map        = map;
        f->bus_index  = bus;
        f->cb_slot    = slot;
        f->cb_card    = card;
        pci_remap_bus(bus, 0);
        f->dev        = dev;
        f->fn         = s;
        f->status     = STATUS_RESET;
        f->sec_status = STATUS_RESET;
        f->bridge_ctl = BRIDGE_RESET;
        f->int_line   = 0xff;
    }
    dev->legacy  = 0;
    dev->sys_ctl = SYS_RESET;
    dev->retry   = 0;
    dev->dev_ctl = DEVCTL_RESET;
    dev->buf_ctl = 0;
    memset(dev->dma, 0, sizeof(dev->dma));
    pci1131_decode(dev);
    exca_reset(&dev->exca);
    for (int s = 0; s < 2; s++)
        dev->exca.reg[s][EXCA_MISC1] = 0xc0;   /* VS2, VS1 high */
}

static void *
pci1131_init(UNUSED(const device_t *info))
{
    pci1131_t *dev = (pci1131_t *) calloc(1, sizeof(pci1131_t));

    for (int s = 0; s < 2; s++) {
        dev->fn[s].dev = dev;
        dev->fn[s].fn  = s;
        mem_mapping_add(&dev->fn[s].map, 0, 0, pci1131_mem_readb, pci1131_mem_readw, pci1131_mem_readl,
                        pci1131_mem_writeb, pci1131_mem_writew, pci1131_mem_writel,
                        NULL, MEM_MAPPING_EXTERNAL, &dev->fn[s]);
        mem_mapping_disable(&dev->fn[s].map);
        for (int n = 0; n < 2; n++) {
            pci1131_win_t *m = &dev->mem_win[s][n];

            dev->io_win[s][n].f = m->f = &dev->fn[s];
            dev->io_win[s][n].n = m->n = n;
            mem_mapping_add(&m->map, 0, 0, pci1131_win_readb, pci1131_win_readw, pci1131_win_readl,
                            pci1131_win_writeb, pci1131_win_writew, pci1131_win_writel,
                            NULL, MEM_MAPPING_EXTERNAL, m);
            mem_mapping_disable(&m->map);
        }
    }
    for (int s = 0; s < 2; s++) {
        /* Each function's CardBus bus holds one device, number 0. */
        dev->fn[s].bus_index = pci_register_bus();
        pci_register_bus_slot(dev->fn[s].bus_index, 0, PCI_CARD_CARDBUS, 0, 0, 0, 0);
    }
    exca_init(&dev->exca, &pci1131_chip, dev);
    for (int s = 0; s < 2; s++)   /* seated at power-on */
        dev->fn[s].cb_card = (dev->exca.first < 0) ? NULL : cardbus_fitted[dev->exca.first + s];
    pci1131_reset(dev);
    pci_add_card(PCI_ADD_NORMAL, pci1131_pci_read, pci1131_pci_write, dev, &dev->pci_slot);
    for (int s = 0; s < 2; s++)
        pci_add_card(PCI_ADD_CARDBUS, pci1131_cb_read, pci1131_cb_write, &dev->fn[s], &dev->fn[s].cb_slot);
    return dev;
}

static void
pci1131_close(void *priv)
{
    pci1131_t *dev = (pci1131_t *) priv;

    if (dev->io_base)
        io_removehandler(dev->io_base, 2, pci1131_io_read, NULL, NULL, pci1131_io_write, NULL, NULL, dev);
    for (int s = 0; s < 2; s++) {
        mem_mapping_disable(&dev->fn[s].map);
        for (int n = 0; n < 2; n++) {
            if (dev->io_win[s][n].size)
                pci1131_io_handlers(&dev->io_win[s][n], 0);
            mem_mapping_disable(&dev->mem_win[s][n].map);
        }
    }
    for (int s = 0; s < 2; s++) {
        pci1131_fn_t *f = &dev->fn[s];

        if (f->cb_live && f->cb_card && f->cb_card->reset)
            f->cb_card->reset(f->cb_card->priv);
        f->cb_card = NULL;
        f->cb_live = 0;
    }
    exca_close(&dev->exca);
    free(dev);
}

const device_t pcic_pci1131_device = {
    .name          = "Texas Instruments PCI1131 CardBus controller",
    .internal_name = "pcic_pci1131",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = pci1131_init,
    .close         = pci1131_close,
    .reset         = pci1131_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
