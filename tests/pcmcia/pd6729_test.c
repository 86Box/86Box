/*
 * 86Box       The CL-PD6729 PCI PC Card controller (src/pcmcia/pcic_pd6729.c
 *             on pcic_exca.c) against a fake card, PCI bus, I/O space,
 *             memory map and PIC: its configuration space and BAR, what it
 *             adds to the 82365SL register set, and its interrupt pins wired
 *             to ISA IRQs (a laptop) or to INTA# (an add-in card).
 *
 *             No test framework; returns non-zero on failure.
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
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/pic.h>
#include <86box/timer.h>
#include <86box/pcmcia.h>
#include <86box/plat_unused.h>

extern const device_t pcic_pd6729_device;

static int checks, failures;
#define CHECK(c, ...)                                     \
    do {                                                  \
        checks++;                                         \
        if (!(c)) {                                       \
            failures++;                                   \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);   \
            printf(__VA_ARGS__);                          \
            printf("\n");                                 \
        }                                                 \
    } while (0)

/* ---- the platform ---------------------------------------------------- */

void pclog_ex(UNUSED(const char *f), UNUSED(va_list a)) { }
void pclog(UNUSED(const char *f), ...) { }

static int wiring;   /* the "irq_wiring" setting: 1 ISA, 0 PCI */
int        device_get_config_int(UNUSED(const char *name)) { return wiring; }

void *
device_add(const device_t *d)
{
    return d->init(d);
}

/* I/O space: one handler set per port. */
static struct {
    uint8_t (*inb)(uint16_t, void *);
    void (*outb)(uint16_t, uint8_t, void *);
    void *priv;
} port[0x10000];

void
io_sethandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t, void *), UNUSED(uint16_t (*inw)(uint16_t, void *)),
              UNUSED(uint32_t (*inl)(uint16_t, void *)), void (*outb)(uint16_t, uint8_t, void *),
              UNUSED(void (*outw)(uint16_t, uint16_t, void *)), UNUSED(void (*outl)(uint16_t, uint32_t, void *)), void *priv)
{
    for (int i = 0; i < size; i++) {
        port[base + i].inb  = inb;
        port[base + i].outb = outb;
        port[base + i].priv = priv;
    }
}

void
io_removehandler(uint16_t base, uint16_t size, UNUSED(uint8_t (*inb)(uint16_t, void *)), UNUSED(uint16_t (*inw)(uint16_t, void *)),
                 UNUSED(uint32_t (*inl)(uint16_t, void *)), UNUSED(void (*outb)(uint16_t, uint8_t, void *)),
                 UNUSED(void (*outw)(uint16_t, uint16_t, void *)), UNUSED(void (*outl)(uint16_t, uint32_t, void *)), UNUSED(void *priv))
{
    for (int i = 0; i < size; i++)
        memset(&port[base + i], 0, sizeof(port[0]));
}

uint8_t
inb(uint16_t p)
{
    return port[p].inb ? port[p].inb(p, port[p].priv) : 0xff;
}

void
outb(uint16_t p, uint8_t v)
{
    if (port[p].outb)
        port[p].outb(p, v, port[p].priv);
}

/* The memory map: the mappings the controller made. */
static mem_mapping_t *maps[64];
static int            n_maps;

void
mem_mapping_add(mem_mapping_t *m, uint32_t base, uint32_t size, uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *),
                uint32_t (*rl)(uint32_t, void *), void (*wb)(uint32_t, uint8_t, void *), void (*ww)(uint32_t, uint16_t, void *),
                void (*wl)(uint32_t, uint32_t, void *), uint8_t *exec, uint32_t flags, void *priv)
{
    memset(m, 0, sizeof(*m));
    m->base    = base;
    m->size    = size;
    m->read_b  = rb;
    m->read_w  = rw;
    m->read_l  = rl;
    m->write_b = wb;
    m->write_w = ww;
    m->write_l = wl;
    m->exec    = exec;
    m->flags   = flags;
    m->priv    = priv;
    m->enable  = size > 0;
    maps[n_maps++] = m;
}

void
mem_mapping_set_addr(mem_mapping_t *m, uint32_t base, uint32_t size)
{
    m->base   = base;
    m->size   = size;
    m->enable = 1;
}

void mem_mapping_disable(mem_mapping_t *m) { m->enable = 0; }

static mem_mapping_t *
map_at(uint32_t a)
{
    for (int i = 0; i < n_maps; i++)
        if (maps[i]->enable && (a >= maps[i]->base) && (a - maps[i]->base < maps[i]->size))
            return maps[i];
    return NULL;
}

static uint8_t
memrb(uint32_t a)
{
    mem_mapping_t *m = map_at(a);
    return m ? m->read_b(a, m->priv) : 0xff;
}

/* The PIC and the slot's INTA#. */
static int irq_up[16];
static int inta_up;

void
picint_common(uint16_t num, UNUSED(int level), int set, UNUSED(uint8_t *st))
{
    for (int i = 0; i < 16; i++)
        if (num & (1 << i))
            irq_up[i] = set;
}

static uint8_t (*cfg_read)(int, int, int, void *);
static void (*cfg_write)(int, int, int, uint8_t, void *);
static void *cfg_priv;

void
pci_add_card(UNUSED(uint8_t add_type), uint8_t (*read)(int, int, int, void *), void (*write)(int, int, int, uint8_t, void *),
             void *priv, uint8_t *slot)
{
    cfg_read  = read;
    cfg_write = write;
    cfg_priv  = priv;
    *slot     = 7;
}

void
pci_irq(UNUSED(uint8_t slot), uint8_t pci_int, UNUSED(int level), int set, UNUSED(uint8_t *irq_state))
{
    if (pci_int == PCI_INTA)
        inta_up = set;
}

/* The poll timer: run by hand. */
static void (*poll_cb)(void *);
static void *poll_priv;

void
timer_add(UNUSED(pc_timer_t *t), void (*cb)(void *), void *priv, UNUSED(int start))
{
    poll_cb   = cb;
    poll_priv = priv;
}
void timer_on_auto(UNUSED(pc_timer_t *t), UNUSED(double period)) { }
void timer_stop(UNUSED(pc_timer_t *t)) { }

void pcmcia_slots_poll(void) { }

/* ---- the card -------------------------------------------------------- */

static uint8_t card_attr[0x1000];
static int     card_io_port;

static uint8_t card_attr_read(uint32_t a, UNUSED(void *p)) { return (a < sizeof(card_attr)) ? card_attr[a] : 0xff; }
static uint8_t card_io_read(uint16_t p, UNUSED(void *x)) { card_io_port = p; return 0x5a; }
static void    card_io_write(uint16_t p, UNUSED(uint8_t v), UNUSED(void *x)) { card_io_port = p; }

static const pccard_t card = {
    .name      = "test card",
    .attr_read = card_attr_read,
    .io_read   = card_io_read,
    .io_write  = card_io_write,
};

/* ---- the controller, as a driver sees it ------------------------------ */

#define BAR 0xfc00

static uint8_t cfg(int a) { return cfg_read(0, a, 1, cfg_priv); }
static void    setcfg(int a, uint8_t v) { cfg_write(0, a, 1, v, cfg_priv); }

static uint8_t
reg(int s, int r)
{
    outb(BAR, (s << 6) | r);
    return inb(BAR + 1);
}

static void
setreg(int s, int r, uint8_t v)
{
    outb(BAR, (s << 6) | r);
    outb(BAR + 1, v);
}

static uint8_t
ext(int s, uint8_t i)
{
    setreg(s, 0x2e, i);
    return reg(s, 0x2f);
}

static void
setext(int s, uint8_t i, uint8_t v)
{
    setreg(s, 0x2e, i);
    setreg(s, 0x2f, v);
}

static void *
controller_up(int w)
{
    wiring = w;
    return device_add(&pcic_pd6729_device);
}

static void
test_config_space(void)
{
    CHECK(cfg(0) == 0x13 && cfg(1) == 0x10 && cfg(2) == 0x00 && cfg(3) == 0x11, "1013h:1100h");
    CHECK(cfg(8) == 0x07 && cfg(9) == 0x00 && cfg(0x0a) == 0x05 && cfg(0x0b) == 0x06, "rev 07, class 060500h");
    CHECK(cfg(0x0e) == 0x00, "header type 00h");
    CHECK(cfg(0x04) == 0x80, "command: stepping reads 1, spaces off (%02X)", cfg(0x04));
    CHECK(cfg(0x06) == 0x00 && cfg(0x07) == 0x04, "status: slow DEVSEL");
    CHECK(cfg(0x3d) == 0x01, "interrupt pin INTA#");
    setcfg(0x3c, 0xff);
    CHECK(cfg(0x3c) == 0xff, "interrupt line kept");

    for (int a = 0x10; a < 0x14; a++)
        setcfg(a, 0xff);
    CHECK(cfg(0x10) == 0xfd && cfg(0x11) == 0xff && cfg(0x13) == 0xff, "BAR sizing: four I/O ports (%02X)", cfg(0x10));
    setcfg(0x10, BAR & 0xff);
    setcfg(0x11, BAR >> 8);
    setcfg(0x12, 0);
    setcfg(0x13, 0);
    CHECK(cfg(0x10) == 0x01 && cfg(0x11) == 0xfc, "BAR at FC00h");

    CHECK(reg(0, 0x00) == 0xff, "no registers while I/O space is off");
    setcfg(0x04, 0x03);
    CHECK(cfg(0x04) == 0x83, "I/O and memory space on (%02X)", cfg(0x04));
    CHECK(reg(0, 0x00) == 0x82, "the registers at the BAR: revision 82h (%02X)", reg(0, 0x00));
    CHECK(inb(BAR + 2) == 0xff && inb(BAR + 3) == 0xff, "+2 and +3 ignored");
}

static void
test_identify(void)
{
    setreg(0, 0x1f, 0);
    const uint8_t a = reg(0, 0x1f), b = reg(0, 0x1f);
    CHECK(a == 0xe1 && b == 0x21, "chip information toggles E1h/21h (%02X %02X)", a, b);
    CHECK(reg(2, 0x00) == 0xff, "no socket C");
    CHECK(reg(1, 0x01) == 0x80, "an empty socket: only bit 7 (%02X)", reg(1, 0x01));
    CHECK((reg(0, 0x01) & 0x8c) == 0x8c, "socket A: bit 7 and card detect (%02X)", reg(0, 0x01));
    CHECK(ext(0, 0x34) == 0x07 && ext(0, 0x35) == 0x20 && ext(0, 0x36) == 0x21 && ext(0, 0x37) == 0x00,
          "identification bytes");
    setext(0, 0x35, 0x00);
    CHECK(ext(0, 0x35) == 0x20, "product ID read-only");
    CHECK(ext(0, 0x38) == 0x09 && ext(0, 0x39) == 0x53 && ext(0, 0x3a) == 0x04 && ext(0, 0x3b) == 0x00,
          "implementation bytes at reset");
    setext(0, 0x38, 0x5a);
    CHECK(ext(1, 0x38) == 0x5a, "implementation bytes are chip-wide");
    CHECK(ext(1, 0x0a) == 0x0f, "voltage sense: 5 V cards or empty (%02X)", ext(1, 0x0a));
    setext(0, 0x03, 0x20);
    CHECK(ext(1, 0x0a) == 0x0c, "socket A's pull-ups off");
    setext(0, 0x03, 0x00);
    CHECK(ext(0, 0x45) == 0xff, "extended indexes from 40h read FFh");
}

/* Timer sets 0 and 1 (data sheet 11.1-11.3): Setup, Command and Recovery
   Timing at 3Ah-3Fh, read/write and per socket.  The ThinkPad 380D's POST
   fails with error 08082 when 3Ch does not read back. */
static void
test_timing(void)
{
    CHECK(reg(0, 0x3c) == 0x00 && reg(1, 0x3c) == 0x00, "Recovery Timing 0 resets to 00h");
    for (int r = 0x3a; r <= 0x3f; r++) {
        setreg(0, r, 0xa5 ^ r);
        setreg(1, r, 0x5a ^ r);
    }
    for (int r = 0x3a; r <= 0x3f; r++)
        CHECK(reg(0, r) == (0xa5 ^ r) && reg(1, r) == (0x5a ^ r),
              "timing register %02Xh reads back per socket (%02X %02X)", r, reg(0, r), reg(1, r));
}

static void
power_up(void)
{
    setreg(0, 0x02, 0x90);
    setreg(0, 0x03, 0x40 | 0x20);   /* out of RESET, I/O card, no IRQ */
}

static void
test_windows(void)
{
    /* Memory window 0 at 80D00000h: A31-A24 from extended index 05h. */
    const uint16_t off = (0x4000000 - 0xd00000) >> 12;

    power_up();
    card_attr[0] = 0x01;
    setreg(0, 0x10, 0x00);
    setreg(0, 0x11, 0x0d);
    setreg(0, 0x12, 0x00);
    setreg(0, 0x13, 0x0d);
    setreg(0, 0x14, off & 0xff);
    setreg(0, 0x15, ((off >> 8) & 0x3f) | 0x40);
    setext(0, 0x05, 0x80);
    setreg(0, 0x06, 0x01);
    CHECK(memrb(0x80d00000) == 0x01, "attribute memory at 80D00000h (%02X)", memrb(0x80d00000));
    CHECK(memrb(0x00d00000) == 0xff, "not at D00000h");
    setcfg(0x04, 0x01);
    CHECK(memrb(0x80d00000) == 0xff, "memory space off: no memory window");
    setcfg(0x04, 0x03);

    /* I/O window 0, 300h-31Fh, card offset 100h. */
    setreg(0, 0x08, 0x00);
    setreg(0, 0x09, 0x03);
    setreg(0, 0x0a, 0x1f);
    setreg(0, 0x0b, 0x03);
    setreg(0, 0x36, 0x00);
    setreg(0, 0x37, 0x01);
    setreg(0, 0x06, 0x41);
    CHECK(inb(0x310) == 0x5a && card_io_port == 0x410, "host 310h is the card's 410h (%04X)", card_io_port);
    setcfg(0x04, 0x02);
    CHECK(inb(0x310) == 0xff, "I/O space off: no I/O window");
    setcfg(0x04, 0x03);
    setreg(0, 0x36, 0x00);
    setreg(0, 0x37, 0x00);
}

static void
test_isa_irqs(void)
{
    power_up();
    setreg(0, 0x03, 0x40 | 0x20 | 5);
    pcmcia_card_irq(0, 1);
    CHECK(irq_up[5] && !inta_up, "card IREQ on ISA IRQ 5");
    pcmcia_card_irq(0, 0);
    CHECK(!irq_up[5], "released");

    setreg(0, 0x03, 0x40 | 0x20 | 6);
    pcmcia_card_irq(0, 1);
    CHECK(!irq_up[6], "IRQ 6 is reserved: no pin");
    setreg(0, 0x03, 0x40 | 0x20 | 15);
    CHECK(irq_up[15], "IRQ 15 is a pin");
    setext(0, 0x03, 0x08);
    CHECK(!irq_up[15], "open-drain on an ISA line: no interrupt");
    setext(0, 0x03, 0x00);
    pcmcia_card_irq(0, 0);

    /* Misc Control 1 bit 5: scratchpad, not the software interrupt. */
    setreg(0, 0x05, 0x38);
    setreg(0, 0x16, 0x20);
    CHECK(!irq_up[3] && reg(0, 0x04) == 0x00, "no software interrupt");
    CHECK(reg(0, 0x16) == 0x20, "the bit is kept");
    setreg(0, 0x16, 0x00);

    /* A card detect change, and Manage Int Enable suppressing it. */
    poll_cb(poll_priv);
    pcmcia_insert(0, NULL);
    CHECK(irq_up[3], "card removed: management interrupt on IRQ 3");
    reg(0, 0x04);
    CHECK(!irq_up[3], "read: down");
    CHECK(!(reg(0, 0x02) & 0x10), "card removed: VCC Power cleared");
    setreg(0, 0x03, 0x40 | 0x20 | 0x10);
    pcmcia_insert(0, &card);
    CHECK(!irq_up[3] && (reg(0, 0x04) & 0x08), "Manage Int Enable: latched, no interrupt");
    setreg(0, 0x03, 0x40 | 0x20);
    setreg(0, 0x05, 0x00);

    /* VCC Power locked, and kept across a removal. */
    setreg(0, 0x02, 0x90);
    setext(0, 0x03, 0x03);
    setreg(0, 0x02, 0x80);
    CHECK(reg(0, 0x02) & 0x10, "VCC Power locked");
    pcmcia_insert(0, NULL);
    CHECK(reg(0, 0x02) & 0x10, "and kept when the card is removed");
    setext(0, 0x03, 0x00);
    pcmcia_insert(0, &card);
    reg(0, 0x04);
}

static void
test_pci_irq(void)
{
    power_up();
    setreg(0, 0x03, 0x40 | 0x20 | 3);
    setext(0, 0x03, 0x08);   /* card IRQ open-drain */
    CHECK(!inta_up, "INTA# idle");
    pcmcia_card_irq(0, 1);
    CHECK(inta_up && !irq_up[3], "card IREQ on INTA#");
    pcmcia_card_irq(0, 0);
    CHECK(!inta_up, "released");

    setreg(0, 0x03, 0x40 | 0x20 | 9);
    pcmcia_card_irq(0, 1);
    CHECK(!inta_up && !irq_up[9], "IRQ 9's pin is not connected on a card");
    pcmcia_card_irq(0, 0);

    setext(0, 0x03, 0x00);
    setreg(0, 0x03, 0x40 | 0x20 | 3);
    CHECK(inta_up, "left active-high, the pin holds INTA# while inactive");
    pcmcia_card_irq(0, 1);
    CHECK(!inta_up, "and lets it go while active");
    pcmcia_card_irq(0, 0);
    setreg(0, 0x03, 0x40 | 0x20);
    CHECK(!inta_up, "no level: the pin is not driven");

    /* Management interrupt on INTA#. */
    poll_cb(poll_priv);   /* running: card changes are reported */
    setext(0, 0x03, 0x10);
    setreg(0, 0x05, 0x38);
    pcmcia_insert(0, NULL);
    CHECK(inta_up, "card removed: management interrupt on INTA#");
    reg(0, 0x04);
    CHECK(!inta_up, "read: INTA# released");
    setreg(0, 0x05, 0x00);
    pcmcia_insert(0, &card);
    reg(0, 0x04);
}

int
main(void)
{
    void *dev;

    /* A laptop: the pins on ISA IRQs. */
    pcmcia_insert(0, &card);
    dev = controller_up(1);
    test_config_space();
    test_identify();
    test_timing();
    test_windows();
    test_isa_irqs();
    pcic_pd6729_device.close(dev);
    CHECK(!pcmcia_controller_present(), "closed");

    CHECK(inb(BAR) == 0xff, "and its registers gone");

    /* An add-in card: IRQ3/INTA# on the slot's INTA#. */
    memset(irq_up, 0, sizeof(irq_up));
    n_maps = 0;   /* the closed one's mappings were freed with it */
    dev = controller_up(0);
    test_config_space();
    test_pci_irq();
    pcic_pd6729_device.close(dev);

    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
