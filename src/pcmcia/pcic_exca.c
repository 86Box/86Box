/*
 * 86Box       A hypervisor and IBM PC system emulator.
 *
 *             The Intel 82365SL-compatible ("ExCA") PC Card controller core:
 *             two sockets behind an Index and a Data port.  The chips around
 *             it (pcic_pd6722.c on ISA, pcic_pd6729.c on PCI) say how they
 *             identify themselves, which IRQ levels they steer to, what they
 *             add to the register set and how their interrupts are wired.
 *
 * ---------------------------------------------------------------------------
 *
 * What a driver *identifies* the chip by:
 *
 *   0x00  revision (the chip's)
 *   0x1F  chip information: bits 7:6 read 11 then 00 alternately (the Cirrus
 *         signature; a write restarts it), bits 5:0 the chip's
 *   0x2E  extended index, read back (Linux tells a PD67xx from a VIA VT83C469
 *         by it); 0x2F extended data behind it
 *
 * and, for each socket, what drives a card:
 *
 *   0x01  status: card detect, battery good, power, ready
 *   0x02  power: VCC on (bit 4) and outputs enabled (bit 7) power the card
 *   0x03  bits 3:0 the IRQ the card's IREQ is steered to, bit 5 I/O card,
 *         bit 6 clear = card held in RESET
 *   0x04  card status change: bit 3 card detect changed (a card went in or
 *         came out), bit 2 ready changed, bits 1:0 battery; reading it clears
 *         it
 *   0x05  status change interrupt: bits 7:4 the IRQ, bits 3:0 which changes
 *         raise it (the same bits as 0x04)
 *   0x06  window enables: memory windows 0-4 (bits 0-4), I/O 0-1 (bits 6-7)
 *   0x08  I/O windows: start and stop, 16 bits each (0x08-0x0F)
 *   0x10  memory windows, eight registers apart: start, stop (4 KB units,
 *         ISA's 16 MB) and the offset to the card address, whose bit 14
 *         selects attribute memory -- clear, the card's common memory -- and
 *         bit 15 write-protects the window
 *   0x16  bit 5, software interrupt (EXCA_SW_IRQ chips): a card detect
 *         change on the socket's status change IRQ, whatever 0x05's enables
 *         say, until 0x04 is read (Linux's i82365 IRQ scan)
 *   0x36  Card I/O Map offsets (EXCA_IO_OFF chips): added to the host port
 *         to give the card's
 *
 * Everything else a driver writes is kept and read back.  Each socket has
 * its own status changes and its own status change IRQ; the two sockets and
 * their cards may share an IRQ, so every IRQ line is worked out from all of
 * them together (exca_irq_refresh()).
 *
 * Index 0x00-0x3F is socket A, 0x40-0x7F socket B; there is no socket C or D,
 * and those indexes read 0xFF, which is how the drivers tell.  A machine with
 * two controllers (a ThinkPad 380D in its port replicator) numbers the second
 * one's sockets C and D: its socket A is the machine's socket C.
 *
 * Cards are hot-pluggable (the PC Card status bar icon, pcmcia.c): a request
 * from the UI thread is carried out by the controller's poll on the
 * emulation thread; a card going in or out latches a card detect change, and
 * a card gone stops answering in its windows.
 *
 * Authors:    Marcos Alves
 *             Dizzy O'Malley-Morrison
 *
 *             Copyright 2026 Marcos Alves.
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
#include <86box/pic.h>
#include <86box/timer.h>
#include <86box/pcmcia.h>
#include <86box/pcic_exca.h>

#define STATUS_BVD   0x03 /* BVD1/BVD2: battery good (STSCHG/SPKR idle) */
#define STATUS_CD    0x0c /* CD1/CD2: card fully inserted               */
#define STATUS_READY 0x20
#define STATUS_POWER 0x40

#define MISC1_SW_IRQ 0x20

#define POLL_US      10000.0   /* hot-plug requests, every 10 ms */

#if (PCMCIA_SOCKETS % EXCA_SOCKETS) != 0
#    error "the machine's sockets come two to a controller"
#endif

/* The machine's sockets: the controller that has each, two to a controller
   in the order they are made, and the cards in them, whether their
   controller exists yet or not. */
static exca_t         *exca_owner[PCMCIA_SOCKETS];
static const pccard_t *exca_fitted[PCMCIA_SOCKETS];

/* Socket s's letter, as the machine names it. */
#define SOCK_LETTER(dev, s) ('A' + (((dev)->first < 0) ? 0 : (dev)->first) + (s))

#ifdef ENABLE_PCIC_LOG
int pcic_do_log = ENABLE_PCIC_LOG;

static void
pcic_log(const char *fmt, ...)
{
    va_list ap;

    if (pcic_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define pcic_log(fmt, ...)
#endif

/* --- Interrupts ----------------------------------------------------------- */

static int
exca_level_valid(const exca_t *dev, int level)
{
    return (level > 0) && (level < 16) && (dev->chip->irq_levels & (1 << level));
}

void
exca_socket_irq(const exca_t *dev, int s, exca_irq_t *irq)
{
    const exca_socket_t *sock = &dev->sock[s];
    const uint8_t        ctl  = dev->reg[s][EXCA_INTCTL];
    const int            cirq = dev->reg[s][EXCA_CSCINT] >> 4;

    irq->card_level = exca_level_valid(dev, ctl & EXCA_INTCTL_IRQ) ? (ctl & EXCA_INTCTL_IRQ) : 0;
    irq->card_on    = sock->card && sock->live && sock->ireq && (ctl & EXCA_INTCTL_IOCARD);
    irq->mgmt_level = exca_level_valid(dev, cirq) ? cirq : 0;
    irq->mgmt_on    = sock->sw_irq || (dev->reg[s][EXCA_CSC] & dev->reg[s][EXCA_CSCINT] & EXCA_CSC_EVENTS);
}

/* Every IRQ line from everything that may drive one: each socket's status
   changes on its status change IRQ, each card's IREQ on the IRQ it is
   steered to.  Only the lines that change are told to the PIC. */
static void
exca_isa_irq_update(exca_t *dev)
{
    uint16_t want = 0;

    for (int s = 0; s < EXCA_SOCKETS; s++) {
        exca_irq_t irq;

        exca_socket_irq(dev, s, &irq);
        if (irq.mgmt_level && irq.mgmt_on)
            want |= 1 << irq.mgmt_level;
        if (irq.card_level && irq.card_on)
            want |= 1 << irq.card_level;
    }

    for (int irq = 0; irq < 16; irq++) {
        const uint16_t bit = 1 << irq;
        if ((want ^ dev->irq_lines) & bit) {
            if (want & bit)
                picint(bit);
            else
                picintc(bit);
        }
    }
    dev->irq_lines = want;
}

void
exca_irq_refresh(exca_t *dev)
{
    if (dev->chip->irq_update)
        dev->chip->irq_update(dev);
    else
        exca_isa_irq_update(dev);
}

/* A status change on a socket: latched in 0x04, an interrupt if 0x05
   enables it. */
static void
exca_status_change(exca_t *dev, int s, uint8_t bits)
{
    dev->reg[s][EXCA_CSC] |= bits;
    exca_irq_refresh(dev);
}

/* The Vcc switch: Power Control's bit, as far as the chip lets it. */
static int
exca_vcc_on(const exca_t *dev, int s)
{
    if (!(dev->reg[s][EXCA_POWER] & EXCA_POWER_VCC))
        return 0;
    return !dev->chip->vcc_gate || dev->chip->vcc_gate(dev, s);
}

/* The card is live when powered, its outputs enabled and RESET released;
   going live or dropping out of it resets the card.  Live, its READY comes
   up: a ready change. */
void
exca_card_power_update(exca_t *dev, int s)
{
    exca_socket_t *sock = &dev->sock[s];
    const int      live = sock->card && exca_vcc_on(dev, s) && (dev->reg[s][EXCA_POWER] & EXCA_POWER_OUT) &&
                         (dev->reg[s][EXCA_INTCTL] & EXCA_INTCTL_NRESET);

    if (live != sock->live) {
        pcic_log("PCIC: socket %c card %s\n", SOCK_LETTER(dev, s), live ? "live" : "off / in reset");
        sock->live = live;
        if (sock->card && sock->card->reset)
            sock->card->reset(sock->card->priv);
        if (live && !(dev->reg[s][EXCA_INTCTL] & EXCA_INTCTL_IOCARD))
            dev->reg[s][EXCA_CSC] |= EXCA_CSC_READY;
    }
    exca_irq_refresh(dev);
}

/* --- I/O windows ---------------------------------------------------------- */

/* The socket behind an I/O window, if its card answers I/O now; and the
   port the card sees. */
static const exca_socket_t *
exca_io_socket(const exca_win_t *win, uint16_t port, uint16_t *cport)
{
    const exca_t        *dev  = win->dev;
    const exca_socket_t *sock = &dev->sock[win->socket];

    if (!sock->card || !sock->live || !(dev->reg[win->socket][EXCA_INTCTL] & EXCA_INTCTL_IOCARD) || !sock->card->io_read)
        return NULL;
    *cport = port;
    if (dev->chip->flags & EXCA_IO_OFF) {
        const uint8_t *r = &dev->reg[win->socket][EXCA_IO_OFFSET + (win->win << 1)];
        *cport += (r[0] & 0xfe) | (r[1] << 8);
    }
    return sock;
}

static uint8_t
exca_io_readb(uint16_t port, void *priv)
{
    uint16_t             cport;
    const exca_socket_t *sock = exca_io_socket((exca_win_t *) priv, port, &cport);

    return sock ? sock->card->io_read(cport, sock->card->priv) : 0xff;
}

static uint16_t
exca_io_readw(uint16_t port, void *priv)
{
    uint16_t             cport;
    const exca_socket_t *sock = exca_io_socket((exca_win_t *) priv, port, &cport);

    if (!sock)
        return 0xffff;
    if (sock->card->io_readw)
        return sock->card->io_readw(cport, sock->card->priv);
    return sock->card->io_read(cport, sock->card->priv) | (sock->card->io_read(cport + 1, sock->card->priv) << 8);
}

static void
exca_io_writeb(uint16_t port, uint8_t val, void *priv)
{
    uint16_t             cport;
    const exca_socket_t *sock = exca_io_socket((exca_win_t *) priv, port, &cport);

    if (sock && sock->card->io_write)
        sock->card->io_write(cport, val, sock->card->priv);
}

static void
exca_io_writew(uint16_t port, uint16_t val, void *priv)
{
    uint16_t             cport;
    const exca_socket_t *sock = exca_io_socket((exca_win_t *) priv, port, &cport);

    if (!sock || !sock->card->io_write)
        return;
    if (sock->card->io_writew)
        sock->card->io_writew(cport, val, sock->card->priv);
    else {
        sock->card->io_write(cport, val & 0xff, sock->card->priv);
        sock->card->io_write(cport + 1, val >> 8, sock->card->priv);
    }
}

static void
exca_io_remap(exca_t *dev, int s, int w)
{
    exca_socket_t *sock  = &dev->sock[s];
    const uint8_t *r     = &dev->reg[s][EXCA_IO_BASE + (w << 2)];
    const uint16_t start = r[0] | (r[1] << 8);
    const uint16_t stop  = r[2] | (r[3] << 8);
    const int      on    = sock->card && dev->io_on && (dev->reg[s][EXCA_WINEN] & (0x40 << w)) && (stop >= start);

    if (sock->io_len[w]) {
        io_removehandler(sock->io_base[w], sock->io_len[w],
                         exca_io_readb, exca_io_readw, NULL, exca_io_writeb, exca_io_writew, NULL, &sock->io_win[w]);
        sock->io_len[w] = 0;
    }
    if (on) {
        sock->io_base[w] = start;
        sock->io_len[w]  = stop - start + 1;
        io_sethandler(sock->io_base[w], sock->io_len[w],
                      exca_io_readb, exca_io_readw, NULL, exca_io_writeb, exca_io_writew, NULL, &sock->io_win[w]);
        pcic_log("PCIC: socket %c I/O window %d = %04X-%04X\n", SOCK_LETTER(dev, s), w, start, stop);
    }
}

/* --- Memory windows ------------------------------------------------------- */

/* The card address behind a host address: 1 for attribute memory, 0 for
   common memory, -1 when the card is not answering. */
static int
exca_mem_card_addr(const exca_win_t *win, uint32_t addr, uint32_t *caddr)
{
    const exca_t  *dev = win->dev;
    const uint8_t *r   = &dev->reg[win->socket][EXCA_MEM_BASE + (win->win << 3)];
    const uint32_t off = (r[4] | ((r[5] & 0x3f) << 8)) << 12;

    if (!dev->sock[win->socket].card || !dev->sock[win->socket].live)
        return -1;
    *caddr = (addr + off) & 0x3ffffff;
    return !!(r[5] & 0x40);
}

static uint8_t
exca_mem_readb(uint32_t addr, void *priv)
{
    const exca_win_t *win = (exca_win_t *) priv;
    const pccard_t   *card;
    uint32_t          caddr;

    switch (exca_mem_card_addr(win, addr, &caddr)) {
        case 1:
            card = win->dev->sock[win->socket].card;
            return card->attr_read ? card->attr_read(caddr, card->priv) : 0xff;
        case 0:
            card = win->dev->sock[win->socket].card;
            return card->common_read ? card->common_read(caddr, card->priv) : 0xff;
        default:
            return 0xff;
    }
}

static uint16_t
exca_mem_readw(uint32_t addr, void *priv)
{
    const exca_win_t *win = (exca_win_t *) priv;
    uint32_t          caddr;

    if (exca_mem_card_addr(win, addr, &caddr) == 0) {
        const pccard_t *card = win->dev->sock[win->socket].card;
        if (card->common_readw)
            return card->common_readw(caddr, card->priv);
    }
    return exca_mem_readb(addr, priv) | (exca_mem_readb(addr + 1, priv) << 8);
}

static void
exca_mem_writeb(uint32_t addr, uint8_t val, void *priv)
{
    const exca_win_t *win = (exca_win_t *) priv;
    const uint8_t    *r   = &win->dev->reg[win->socket][EXCA_MEM_BASE + (win->win << 3)];
    const pccard_t   *card;
    uint32_t          caddr;

    if (r[5] & 0x80) /* write-protected window */
        return;
    switch (exca_mem_card_addr(win, addr, &caddr)) {
        case 1:
            card = win->dev->sock[win->socket].card;
            if (card->attr_write)
                card->attr_write(caddr, val, card->priv);
            break;
        case 0:
            card = win->dev->sock[win->socket].card;
            if (card->common_write)
                card->common_write(caddr, val, card->priv);
            break;
        default:
            break;
    }
}

static void
exca_mem_writew(uint32_t addr, uint16_t val, void *priv)
{
    const exca_win_t *win = (exca_win_t *) priv;
    const uint8_t    *r   = &win->dev->reg[win->socket][EXCA_MEM_BASE + (win->win << 3)];
    uint32_t          caddr;

    if (r[5] & 0x80)
        return;
    if (exca_mem_card_addr(win, addr, &caddr) == 0) {
        const pccard_t *card = win->dev->sock[win->socket].card;
        if (card->common_writew) {
            card->common_writew(caddr, val, card->priv);
            return;
        }
    }
    exca_mem_writeb(addr, val & 0xff, priv);
    exca_mem_writeb(addr + 1, val >> 8, priv);
}

void
exca_mem_remap(exca_t *dev, int s, int w)
{
    exca_socket_t *sock  = &dev->sock[s];
    const uint8_t *r     = &dev->reg[s][EXCA_MEM_BASE + (w << 3)];
    uint32_t       start = (r[0] | ((r[1] & 0x0f) << 8)) << 12;
    uint32_t       stop  = ((r[2] | ((r[3] & 0x0f) << 8)) << 12) | 0xfff;

    if (dev->chip->flags & (EXCA_MEM_UPPER | EXCA_MEM_PAGE_REG)) {
        start |= (uint32_t) sock->mem_upper[w] << 24;
        stop |= (uint32_t) sock->mem_upper[w] << 24;
    }
    if (sock->card && dev->mem_on && (dev->reg[s][EXCA_WINEN] & (1 << w)) && (stop > start)) {
        mem_mapping_set_addr(&sock->mem[w], start, stop - start + 1);
        pcic_log("PCIC: socket %c memory window %d = %08X-%08X, %s memory\n", SOCK_LETTER(dev, s), w, start, stop,
                 (r[5] & 0x40) ? "attribute" : "common");
    } else
        mem_mapping_disable(&sock->mem[w]);
}

void
exca_remap_all(exca_t *dev, int s)
{
    for (int w = 0; w < EXCA_IOWIN; w++)
        exca_io_remap(dev, s, w);
    for (int w = 0; w < EXCA_MEMWIN; w++)
        exca_mem_remap(dev, s, w);
}

void
exca_set_decode(exca_t *dev, int io_on, int mem_on)
{
    if ((!!io_on == dev->io_on) && (!!mem_on == dev->mem_on))
        return;
    dev->io_on  = !!io_on;
    dev->mem_on = !!mem_on;
    for (int s = 0; s < EXCA_SOCKETS; s++)
        exca_remap_all(dev, s);
}

/* --- Registers ------------------------------------------------------------ */

uint8_t
exca_reg_read(exca_t *dev, int s, int r)
{
    const exca_socket_t *sock = &dev->sock[s];
    uint8_t              ret;

    if (dev->chip->reg_read) {
        const int v = dev->chip->reg_read(dev, s, r);

        if (v >= 0)
            return (uint8_t) v;
    }

    switch (r) {
        case EXCA_IDENT:
            return (dev->chip->flags & EXCA_IDENT_RW) ? dev->reg[s][r] : dev->chip->ident;

        case EXCA_STATUS:
            /* No card: both card-detect bits clear, no power, not ready. */
            if (!sock->card)
                return dev->chip->status_set;
            ret = STATUS_CD | STATUS_BVD | dev->chip->status_set;
            if (exca_vcc_on(dev, s))
                ret |= STATUS_POWER;
            if (sock->live)
                ret |= STATUS_READY;
            return ret;

        case EXCA_CSC:
            ret                 = dev->reg[s][r];
            dev->reg[s][r]      = 0x00;
            dev->sock[s].sw_irq = 0;
            exca_irq_refresh(dev);
            return ret;

        case EXCA_CHIP_INFO:
            if (dev->chip->flags & EXCA_NO_INFO)
                return dev->reg[s][r];
            ret = (dev->info_toggle ? 0x00 : 0xc0) | dev->chip->chip_info;
            dev->info_toggle ^= 1;
            return ret;

        case EXCA_EXT_DATA:
            if (dev->chip->ext_read)
                return dev->chip->ext_read(dev, s, dev->reg[s][EXCA_EXT_INDEX]);
            return dev->ext[s][dev->reg[s][EXCA_EXT_INDEX] & 0x3f];

        default:
            return dev->reg[s][r];
    }
}

void
exca_reg_write(exca_t *dev, int s, int r, uint8_t val)
{
    if (dev->chip->reg_write)
        val = dev->chip->reg_write(dev, s, r, val);

    switch (r) {
        case EXCA_IDENT:
            if (dev->chip->flags & EXCA_IDENT_RW)
                dev->reg[s][r] = val;
            break;

        case EXCA_STATUS:
        case EXCA_CSC:
            break;

        case EXCA_MEM_PAGE:
            /* One page byte, A31-A24, for all of the socket's memory windows.
               On a chip without it, a plain register (Cirrus: Recovery Timing 0). */
            dev->reg[s][r] = val;
            if (dev->chip->flags & EXCA_MEM_PAGE_REG) {
                for (int w = 0; w < EXCA_MEMWIN; w++)
                    dev->sock[s].mem_upper[w] = val;
                exca_remap_all(dev, s);
            }
            break;

        case EXCA_CHIP_INFO:
            dev->info_toggle = 0;
            break;

        case EXCA_EXT_DATA:
            if (dev->chip->ext_write)
                dev->chip->ext_write(dev, s, dev->reg[s][EXCA_EXT_INDEX], val);
            else
                dev->ext[s][dev->reg[s][EXCA_EXT_INDEX] & 0x3f] = val;
            break;

        case EXCA_MISC1:
            /* The software interrupt fires once per write that sets it; the
               bit does not stay set, so the next probe can fire it again. */
            if ((dev->chip->flags & EXCA_SW_IRQ) && (val & MISC1_SW_IRQ)) {
                val &= ~MISC1_SW_IRQ;
                dev->reg[s][EXCA_CSC] |= EXCA_CSC_DETECT;
                dev->sock[s].sw_irq = 1;
                pcic_log("PCIC: socket %c software interrupt on IRQ %d\n", SOCK_LETTER(dev, s), dev->reg[s][EXCA_CSCINT] >> 4);
            }
            dev->reg[s][r] = val;
            exca_irq_refresh(dev);
            break;

        case EXCA_CSCINT:
            pcic_log("PCIC: socket %c status change IRQ %d, events %X\n", SOCK_LETTER(dev, s), val >> 4, val & EXCA_CSC_EVENTS);
            dev->reg[s][r] = val;
            exca_irq_refresh(dev);
            break;

        case EXCA_POWER:
        case EXCA_INTCTL:
            pcic_log("PCIC: socket %c %s = %02X\n", SOCK_LETTER(dev, s), (r == EXCA_POWER) ? "power" : "interrupt control", val);
            dev->reg[s][r] = val;
            exca_card_power_update(dev, s);
            break;

        case EXCA_WINEN:
            dev->reg[s][r] = val;
            exca_remap_all(dev, s);
            break;

        default:
            dev->reg[s][r] = val;
            if ((r >= EXCA_IO_BASE) && (r < EXCA_MEM_BASE))
                exca_io_remap(dev, s, (r - EXCA_IO_BASE) >> 2);
            else if ((r >= EXCA_MEM_BASE) && (r < (EXCA_MEM_BASE + (EXCA_MEMWIN << 3))) && (((r - EXCA_MEM_BASE) & 7) < 6))
                exca_mem_remap(dev, s, (r - EXCA_MEM_BASE) >> 3);
            break;
    }
}

uint8_t
exca_read(exca_t *dev, uint16_t port)
{
    if (!(port & 1))
        return dev->index;
    if ((dev->index >> 6) >= EXCA_SOCKETS)
        return 0xff;
    return exca_reg_read(dev, dev->index >> 6, dev->index & 0x3f);
}

void
exca_write(exca_t *dev, uint16_t port, uint8_t val)
{
    if (!(port & 1)) {
        dev->index = val;
        return;
    }
    if ((dev->index >> 6) < EXCA_SOCKETS)
        exca_reg_write(dev, dev->index >> 6, dev->index & 0x3f, val);
}

/* --- Cards ---------------------------------------------------------------- */

/* Put what socket s should hold into it.  A different card from before --
   one in, one out, or one for another -- is a card detect change. */
static void
exca_socket_set(exca_t *dev, int s)
{
    exca_socket_t  *sock = &dev->sock[s];
    const pccard_t *card = exca_fitted[dev->first + s];

    if (sock->card == card)
        return;
    pcic_log("PCIC: socket %c %s\n", SOCK_LETTER(dev, s), card ? "card inserted" : "card removed");
    if (sock->live && sock->card && sock->card->reset)
        sock->card->reset(sock->card->priv);   /* power gone from the old one */
    sock->card = card;
    sock->live = 0;
    sock->ireq = 0;
    if (dev->chip->card_changed)
        dev->chip->card_changed(dev, s);
    exca_remap_all(dev, s);
    exca_card_power_update(dev, s);
    if (dev->running)
        exca_status_change(dev, s, EXCA_CSC_DETECT);
}

exca_t *
exca_socket_owner(int socket, int *s)
{
    exca_t *dev;

    if ((socket < 0) || (socket >= PCMCIA_SOCKETS) || !(dev = exca_owner[socket]))
        return NULL;
    if (s)
        *s = socket - dev->first;
    return dev;
}

void
pcmcia_insert(int socket, const pccard_t *card)
{
    exca_t *dev;
    int     s;

    if ((socket < 0) || (socket >= PCMCIA_SOCKETS))
        return;
    exca_fitted[socket] = card;
    if ((dev = exca_socket_owner(socket, &s)))
        exca_socket_set(dev, s);
}

void
pcmcia_card_irq(int socket, int level)
{
    int     s;
    exca_t *dev = exca_socket_owner(socket, &s);

    if (!dev)
        return;
    dev->sock[s].ireq = !!level;
    exca_irq_refresh(dev);
}

const char *
pcmcia_socket_card_name(int socket)
{
    if ((socket < 0) || (socket >= PCMCIA_SOCKETS) || !exca_fitted[socket])
        return NULL;
    return exca_fitted[socket]->name ? exca_fitted[socket]->name : "PC Card";
}

int
pcmcia_controller_present(void)
{
    for (int i = 0; i < PCMCIA_SOCKETS; i++)
        if (exca_owner[i])
            return 1;
    return 0;
}

int
pcmcia_socket_count(void)
{
    int n = EXCA_SOCKETS;

    for (int i = 0; i < PCMCIA_SOCKETS; i++)
        if (exca_owner[i])
            n = (i + 1 > n) ? i + 1 : n;
    return n;
}

/* --- The controller ------------------------------------------------------- */

/* The UI's hot-plug requests, on the emulation thread. */
static void
exca_poll(void *priv)
{
    exca_t *dev = (exca_t *) priv;

    timer_on_auto(&dev->poll_timer, POLL_US);
    dev->running = 1;
    /* One poll for all the sockets: the first controller's.  A second one
       would halve the time a socket is seen empty between two cards. */
    for (int i = 0; i < PCMCIA_SOCKETS; i++) {
        if (exca_owner[i]) {
            if (exca_owner[i] == dev)
                pcmcia_slots_poll();
            break;
        }
    }
}

void
exca_reset(exca_t *dev)
{
    memset(dev->reg, 0, sizeof(dev->reg));
    memset(dev->ext, 0, sizeof(dev->ext));
    dev->index       = 0;
    dev->info_toggle = 0;
    if (dev->chip->flags & EXCA_IDENT_RW) {
        for (int s = 0; s < EXCA_SOCKETS; s++)
            dev->reg[s][EXCA_IDENT] = dev->chip->ident;
    }

    /* Power off, RESET asserted, every window closed, nothing pending. */
    for (int s = 0; s < EXCA_SOCKETS; s++) {
        dev->sock[s].ireq   = 0;
        dev->sock[s].sw_irq = 0;
        memset(dev->sock[s].mem_upper, 0, sizeof(dev->sock[s].mem_upper));
        exca_remap_all(dev, s);
        exca_card_power_update(dev, s);
    }
    exca_irq_refresh(dev);
}

void
exca_init(exca_t *dev, const exca_chip_t *chip, void *host)
{
    dev->chip   = chip;
    dev->host   = host;
    dev->io_on  = 1;
    dev->mem_on = 1;

    /* The next two of the machine's sockets. */
    dev->first = -1;
    for (int i = 0; i + EXCA_SOCKETS <= PCMCIA_SOCKETS; i += EXCA_SOCKETS) {
        if (!exca_owner[i]) {
            dev->first = i;
            for (int s = 0; s < EXCA_SOCKETS; s++)
                exca_owner[i + s] = dev;
            break;
        }
    }
    if (dev->first < 0)
        pclog("PCIC: %s: no sockets left, its own stay empty\n", chip->name);

    for (int s = 0; s < EXCA_SOCKETS; s++) {
        /* A card fitted at power-on is simply there: no change to report. */
        dev->sock[s].card = (dev->first < 0) ? NULL : exca_fitted[dev->first + s];
        for (int w = 0; w < EXCA_IOWIN; w++)
            dev->sock[s].io_win[w] = (exca_win_t) { .dev = dev, .socket = s, .win = w };
        for (int w = 0; w < EXCA_MEMWIN; w++) {
            dev->sock[s].mem_win[w] = (exca_win_t) { .dev = dev, .socket = s, .win = w };
            mem_mapping_add(&dev->sock[s].mem[w], 0, 0,
                            exca_mem_readb, exca_mem_readw, NULL,
                            exca_mem_writeb, exca_mem_writew, NULL,
                            NULL, MEM_MAPPING_EXTERNAL, &dev->sock[s].mem_win[w]);
            mem_mapping_disable(&dev->sock[s].mem[w]);
        }
        if (dev->sock[s].card) {
            pcic_log("PCIC: socket %c holds a card\n", 'A' + s);
        }
    }

    timer_add(&dev->poll_timer, exca_poll, dev, 1);
    timer_on_auto(&dev->poll_timer, POLL_US);
}

void
exca_close(exca_t *dev)
{
    timer_stop(&dev->poll_timer);
    for (int s = 0; s < EXCA_SOCKETS; s++) {
        /* Close the windows before the card goes away. */
        dev->sock[s].card     = NULL;
        dev->sock[s].sw_irq   = 0;
        dev->reg[s][EXCA_CSC] = 0;
        exca_remap_all(dev, s);
    }
    exca_irq_refresh(dev);   /* every line down */
    for (int i = 0; i < PCMCIA_SOCKETS; i++)
        if (exca_owner[i] == dev)
            exca_owner[i] = NULL;
}
