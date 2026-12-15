/*
 * 86Box       The TI PCI1131 CardBus controller (src/pcmcia/pcic_pci1131.c
 *             on pcic_exca.c) against a fake 16-bit card, PCI bus, I/O
 *             space, memory map and PIC: its two functions, the socket
 *             registers and ExCA window at BAR0, the legacy index/data
 *             ports, and its interrupts.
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

extern const device_t pcic_pci1131_device;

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

static uint32_t
memrl(uint32_t a)
{
    mem_mapping_t *m = map_at(a);
    return m ? m->read_l(a, m->priv) : 0xffffffff;
}

static void
memwb(uint32_t a, uint8_t v)
{
    mem_mapping_t *m = map_at(a);
    if (m)
        m->write_b(a, v, m->priv);
}

static void
memwl(uint32_t a, uint32_t v)
{
    mem_mapping_t *m = map_at(a);
    if (m)
        m->write_l(a, v, m->priv);
}

/* The PIC and the slot's INTA#. */
static int irq_up[16];
static int pin_up[2];   /* INTA#, INTB# */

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

/* The two CardBus slots the controller adds, and the bus numbers it maps. */
static struct {
    uint8_t (*read)(int, int, int, void *);
    void (*write)(int, int, int, uint8_t, void *);
    void *priv;
} cb_slot[2];
static int     n_cb;
static uint8_t bus_number[8];
static int     buses_made, cb_slots_made;

uint8_t pci_register_bus(void) { return ++buses_made; }
void    pci_remap_bus(uint8_t index, uint8_t number) { bus_number[index] = number; }
void
pci_register_bus_slot(UNUSED(int bus), UNUSED(int card), int type, UNUSED(int a), UNUSED(int b), UNUSED(int c), UNUSED(int d))
{
    if (type == PCI_CARD_CARDBUS)
        cb_slots_made++;
}

void
pci_add_card(uint8_t add_type, uint8_t (*read)(int, int, int, void *), void (*write)(int, int, int, uint8_t, void *),
             void *priv, uint8_t *slot)
{
    if (add_type == PCI_ADD_CARDBUS) {
        cb_slot[n_cb].read  = read;
        cb_slot[n_cb].write = write;
        cb_slot[n_cb].priv  = priv;
        n_cb++;
    } else {
        cfg_read  = read;
        cfg_write = write;
        cfg_priv  = priv;
    }
    *slot = 7;
}

void
pci_irq(UNUSED(uint8_t slot), uint8_t pci_int, UNUSED(int level), int set, UNUSED(uint8_t *irq_state))
{
    if ((pci_int == PCI_INTA) || (pci_int == PCI_INTB))
        pin_up[pci_int - PCI_INTA] = set;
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

#define LEGACY 0x03e0
#define BAR0   0xd0000000u
#define BAR1   0xd0001000u

static uint8_t cfg(int f, int a) { return cfg_read(f, a, 1, cfg_priv); }
static void    setcfg(int f, int a, uint8_t v) { cfg_write(f, a, 1, v, cfg_priv); }

static uint32_t
cfgl(int f, int a)
{
    return cfg(f, a) | (cfg(f, a + 1) << 8) | (cfg(f, a + 2) << 16) | ((uint32_t) cfg(f, a + 3) << 24);
}

static void
setcfgl(int f, int a, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        setcfg(f, a + i, v >> (i * 8));
}

/* ExCA through the legacy ports */
static uint8_t
reg(int s, int r)
{
    outb(LEGACY, (s << 6) | r);
    return inb(LEGACY + 1);
}

static void
setreg(int s, int r, uint8_t v)
{
    outb(LEGACY, (s << 6) | r);
    outb(LEGACY + 1, v);
}

static void
test_config_space(void)
{
    for (int f = 0; f < 2; f++) {
        CHECK(cfg(f, 0) == 0x4c && cfg(f, 1) == 0x10 && cfg(f, 2) == 0x15 && cfg(f, 3) == 0xac, "fn %d: 104Ch:AC15h", f);
        CHECK(cfg(f, 8) == 0x00 && cfg(f, 9) == 0x00 && cfg(f, 0x0a) == 0x07 && cfg(f, 0x0b) == 0x06, "fn %d: class 060700h", f);
        CHECK(cfg(f, 0x0e) == 0x82, "fn %d: header type 82h (%02X)", f, cfg(f, 0x0e));
        CHECK(cfg(f, 0x3d) == f + 1, "fn %d: interrupt pin", f);
        CHECK(cfg(f, 0x3c) == 0xff, "fn %d: interrupt line resets to FFh", f);
        CHECK(cfg(f, 0x06) == 0x00 && cfg(f, 0x07) == 0x02, "fn %d: status 0200h", f);
        CHECK(cfgl(f, 0x3c) >> 16 == 0x0340, "fn %d: bridge control 0340h (%04X)", f, cfgl(f, 0x3c) >> 16);
    }
    CHECK(cfg(2, 0) == 0xff, "no function 2");

    setcfgl(0, 0x10, 0xffffffff);
    CHECK(cfgl(0, 0x10) == 0xfffff000, "BAR0 sizing: 4 KiB memory (%08X)", cfgl(0, 0x10));
    setcfgl(0, 0x10, BAR0);
    setcfgl(1, 0x10, BAR1);
    CHECK(cfgl(0, 0x10) == BAR0 && cfgl(1, 0x10) == BAR1, "BARs set");

    CHECK(memrl(BAR0 + 8) == 0xffffffff, "no registers while memory space is off");
    setcfg(0, 0x04, 0x02);
    setcfg(1, 0x04, 0x02);
    CHECK(memrl(BAR0 + 8) == 0x30000006, "present state, no card: 30000006h (%08X)", memrl(BAR0 + 8));
    CHECK(cfg(0, 0x04) == 0x02, "command memory bit");

    CHECK(cfgl(0, 0x44) == 1, "legacy base resets to 00000001h");
    CHECK(inb(LEGACY) == 0xff, "legacy ports not decoded");
    setcfgl(0, 0x44, LEGACY | 0x3);
    CHECK(cfgl(1, 0x44) == (LEGACY | 1), "legacy base is chip-wide, bits 1:0 fixed (%08X)", cfgl(1, 0x44));
    CHECK(inb(LEGACY + 1) == 0xff, "legacy ports need I/O space");
    setcfg(0, 0x04, 0x03);
    CHECK(reg(0, 0x00) == 0x84, "ExCA ident 84h (%02X)", reg(0, 0x00));
    CHECK(reg(2, 0x00) == 0xff, "no socket C");
    CHECK(reg(0, 0x1f) == 0x00, "no chip information register");

    CHECK((cfgl(0, 0x80) & 0xffff) == 0x1020, "system control resets with bit 5 set (%08X)", cfgl(0, 0x80));
    CHECK(cfg(0, 0x92) == 0x70, "device control 70h");
}

static void
test_exca_alias(void)
{
    /* BAR0+800h is the function's own socket, BAR1+800h the other. */
    setreg(0, 0x20, 0x5a);
    setreg(1, 0x20, 0xa5);
    CHECK(memrb(BAR0 + 0x820) == 0x5a, "fn 0 sees socket A");
    CHECK(memrb(BAR1 + 0x820) == 0xa5, "fn 1 sees socket B");
    memwb(BAR1 + 0x821, 0x33);
    CHECK(reg(1, 0x21) == 0x33 && reg(0, 0x21) == 0x00, "a write through fn 1 reaches socket B");
    CHECK(memrb(BAR0 + 0x800) == 0x84, "ExCA ident through the window");

    /* Identification is read-only while system control bit 5 is set. */
    setreg(0, 0x00, 0x00);
    CHECK(reg(0, 0x00) == 0x84, "ident read-only at reset");
    setcfg(0, 0x80, 0x00);   /* bit 5 clear */
    setreg(0, 0x00, 0x97);
    CHECK(reg(0, 0x00) == 0x97, "ident writable once bit 5 is clear (%02X)", reg(0, 0x00));
    setcfg(0, 0x80, 0x20);
    setreg(0, 0x00, 0x84);
    CHECK(reg(0, 0x00) == 0x97, "and read-only again");
    setcfg(0, 0x80, 0x00);
    setreg(0, 0x00, 0x84);
    setcfg(0, 0x80, 0x20);
}

/* ---- a CardBus card ------------------------------------------------------ */

static uint8_t cb_cfg[256];
static int     cb_resets;
static uint8_t cb_voltages = CARDBUS_3V | CARDBUS_5V;

static uint8_t cb_card_read(UNUSED(int f), int a, UNUSED(int l), UNUSED(void *p)) { return cb_cfg[a & 0xff]; }
static void    cb_card_write(UNUSED(int f), int a, UNUSED(int l), uint8_t v, UNUSED(void *p)) { cb_cfg[a & 0xff] = v; }
static void    cb_card_reset(UNUSED(void *p)) { cb_resets++; }

static cardbus_card_t cb_card = {
    .name     = "test CardBus card",
    .pci_read = cb_card_read,
    .pci_write = cb_card_write,
    .reset    = cb_card_reset,
};

static uint8_t cbcfg(int s, int a) { return cb_slot[s].read(0, a, 1, cb_slot[s].priv); }

static void
test_cardbus(void)
{
    cb_card.voltages = cb_voltages;
    cb_cfg[0] = 0x4c;
    cb_cfg[1] = 0x10;

    CHECK(cb_slots_made == 2 && n_cb == 2, "two CardBus buses, one slot each (%d, %d)", cb_slots_made, n_cb);
    CHECK(cbcfg(0, 0) == 0xff, "empty socket: no answer");

    /* Bus numbering: 19h maps the bus. */
    setcfg(0, 0x19, 5);
    CHECK(bus_number[1] == 5 && bus_number[2] == 0, "fn 0's bus numbered 5 (%d, %d)", bus_number[1], bus_number[2]);
    setcfg(1, 0x19, 6);
    CHECK(bus_number[2] == 6, "fn 1's bus numbered 6");
    CHECK(cfg(0, 0x19) == 5, "and read back");

    poll_cb(poll_priv);
    cardbus_insert(0, &cb_card);
    CHECK((memrl(BAR0 + 0x08) & 0x30003c76) == 0x30000c20, "present: CardBus card, 3 V and 5 V (%08X)", memrl(BAR0 + 0x08));
    CHECK(memrl(BAR0 + 0x00) == 0x06, "insertion latched CCD1/CCD2 (%08X)", memrl(BAR0 + 0x00));
    memwl(BAR0 + 0x00, 0x0f);
    CHECK(cbcfg(0, 0) == 0xff, "unpowered: no answer");

    /* Power: Vcc 3.3 V, then out of CRST#. */
    memwl(BAR0 + 0x10, 0x30);
    CHECK(cbcfg(0, 0) == 0xff, "powered but CRST# still asserted: no answer");
    CHECK(cb_resets == 0, "no reset yet");
    setcfg(0, 0x3e, 0x00);   /* bridge control: CRST# released */
    CHECK(cbcfg(0, 0) == 0x4c && cbcfg(0, 1) == 0x10, "live: config space answers");
    CHECK(cbcfg(1, 0) == 0xff, "socket B still empty");
    setcfg(0, 0x3f, 0x03);
    CHECK(cbcfg(0, 0) == 0x4c, "bridge control high byte leaves it live");

    /* Interrupts: CINT# to INTA# (fn 0) when card control enables it. */
    memset(pin_up, 0, sizeof(pin_up));
    cardbus_card_irq(0, 1);
    CHECK(memrl(BAR0 + 0x08) & 0x40, "present state shows CINT#");
    CHECK(!pin_up[0], "card control still off");
    setcfg(0, 0x91, 0x30);
    CHECK(pin_up[0] && !pin_up[1], "CINT# on INTA# with 91h bits 5 and 4");
    cardbus_card_irq(0, 0);
    CHECK(!pin_up[0] && !(memrl(BAR0 + 0x08) & 0x40), "and off again");
    cardbus_card_irq(0, 1);
    setcfg(0, 0x3e, 0x40);   /* CRST# asserted: the card is reset, loses CINT# */
    CHECK(cb_resets == 1, "CRST# reset the card");
    CHECK(!pin_up[0], "its interrupt drops");
    CHECK(cbcfg(0, 0) == 0xff, "and it stops answering");
    setcfg(0, 0x3e, 0x00);
    setcfg(0, 0x91, 0x00);

    /* Bridge control bit 7: CINT# goes to the ISA IRQ in ExCA 03h instead of INTA#. */
    memset(pin_up, 0, sizeof(pin_up));
    memset(irq_up, 0, sizeof(irq_up));
    setcfg(0, 0x91, 0x30);
    setreg(0, 0x03, 0x0b);
    setcfg(0, 0x3e, 0x80);   /* CRST# released, functional interrupts by ExCA */
    CHECK(cbcfg(0, 0) == 0x4c, "live with bit 7 set");
    cardbus_card_irq(0, 1);
    CHECK(irq_up[11] && !pin_up[0], "CINT# on ISA IRQ 11, not INTA#");
    setreg(0, 0x03, 0x06);
    CHECK(!irq_up[11] && !irq_up[6], "an IRQ the chip cannot drive: no line");
    setreg(0, 0x03, 0x0a);
    CHECK(irq_up[10] && !irq_up[11], "re-routed to IRQ 10");
    cardbus_card_irq(0, 0);
    CHECK(!irq_up[10], "card drops CINT#: IRQ off");
    cardbus_card_irq(0, 1);
    setcfg(0, 0x3e, 0x00);   /* bit 7 clear again: back to INTA# */
    CHECK(!irq_up[10] && pin_up[0], "bit 7 clear: INTA# again, ISA line off");
    cardbus_card_irq(0, 0);
    setreg(0, 0x03, 0x00);
    setcfg(0, 0x91, 0x00);

    /* A Vcc the card cannot run on. */
    cardbus_insert(0, NULL);
    CHECK((memrl(BAR0 + 0x08) & 0x30000026) == 0x30000006, "removed: empty again (%08X)", memrl(BAR0 + 0x08));
    CHECK(memrl(BAR0 + 0x00) & 0x06, "removal latched CCD changes");
    CHECK(((memrl(BAR0 + 0x10) >> 4) & 7) == 0, "power went with the card");
    memwl(BAR0 + 0x00, 0x0f);
    cb_card.voltages = CARDBUS_3V;
    cardbus_insert(0, &cb_card);
    memwl(BAR0 + 0x00, 0x0f);
    memwl(BAR0 + 0x10, 0x20);   /* 5 V */
    CHECK(memrl(BAR0 + 0x08) & 0x200, "BadVccReq for 5 V on a 3 V-only card (%08X)", memrl(BAR0 + 0x08));
    CHECK(cbcfg(0, 0) == 0xff, "not live");
    memwl(BAR0 + 0x10, 0x30);
    CHECK(!(memrl(BAR0 + 0x08) & 0x200) && (cbcfg(0, 0) == 0x4c), "3.3 V is fine");

    /* A 16-bit card and a CardBus card exclude each other. */
    pcmcia_insert(1, &card);
    cardbus_insert(1, &cb_card);
    CHECK((memrl(BAR1 + 0x08) & 0x30) == 0x10, "socket B holds the 16-bit card (%08X)", memrl(BAR1 + 0x08));
    pcmcia_insert(1, NULL);
    cardbus_insert(1, NULL);
    cardbus_insert(0, NULL);
    memwl(BAR0 + 0x00, 0x0f);
    memwl(BAR1 + 0x00, 0x0f);
}

static void
test_card_detect_control(void)
{
    /* ExCA 16h: VS2/VS1 read only and high, bit 5 the software card detect interrupt. */
    CHECK(reg(0, 0x16) == 0xc0, "16h: VS1 and VS2 high (%02X)", reg(0, 0x16));
    setreg(0, 0x16, 0x00);
    CHECK(reg(0, 0x16) == 0xc0, "VS bits cannot be cleared");
    setreg(0, 0x16, 0x12);
    CHECK(reg(0, 0x16) == 0xd2, "bits 4 and 1 read/write (%02X)", reg(0, 0x16));
    setreg(0, 0x16, 0x00);

    memset(irq_up, 0, sizeof(irq_up));
    setreg(0, 0x05, 0x58);   /* IRQ 5, card detect enabled */
    setreg(0, 0x16, 0x20);
    CHECK(irq_up[5], "software card detect interrupt raises IRQ 5");
    CHECK(!(reg(0, 0x16) & 0x20), "bit 5 reads 0");
    CHECK(reg(0, 0x04) & 0x08, "card detect latched in ExCA 04h");
    CHECK(!irq_up[5], "and cleared by reading it");
    setreg(0, 0x05, 0x00);
}

static void
test_page_register(void)
{
    /* Memory window 0 at D0D00000h: 3Ch is A31-A24 of every window. */
    const uint16_t off = (0x4000000 - 0xd00000) >> 12;

    pcmcia_insert(0, &card);
    setreg(0, 0x02, 0x90);
    setreg(0, 0x03, 0x40 | 0x20);
    memset(card_attr, 0, sizeof(card_attr));
    card_attr[0] = 0x01;
    setreg(0, 0x10, 0x00);
    setreg(0, 0x11, 0x0d);
    setreg(0, 0x12, 0x00);
    setreg(0, 0x13, 0x0d);
    setreg(0, 0x14, off & 0xff);
    setreg(0, 0x15, 0x40 | (off >> 8));
    setreg(0, 0x06, 0x01);
    CHECK(memrb(0x00d00000) == 0x01, "window below 16 MB with page 0");
    setreg(0, 0x3c, 0xe0);
    CHECK(reg(0, 0x3c) == 0xe0, "page register kept");
    CHECK(memrb(0x00d00000) == 0xff, "the window left 00D00000h");
    CHECK(memrb(0xe0d00000) == 0x01, "and sits at E0D00000h");
    setreg(0, 0x3c, 0x00);
    setreg(0, 0x06, 0x00);
    setreg(0, 0x02, 0x00);
    setreg(0, 0x03, 0x00);
    pcmcia_insert(0, NULL);
}

static void
test_socket_registers(void)
{
    poll_cb(poll_priv);   /* running: card changes are reported */
    CHECK(memrl(BAR0 + 0x08) == 0x30000006, "present: empty (%08X)", memrl(BAR0 + 0x08));
    pcmcia_insert(0, &card);
    CHECK((memrl(BAR0 + 0x08) & 0x30000076) == 0x30000010, "present: 16-bit card, CCD low (%08X)", memrl(BAR0 + 0x08));
    CHECK(memrl(BAR0 + 0x00) == 0x06, "insertion latched CCD1/CCD2 in the event register (%08X)", memrl(BAR0 + 0x00));
    CHECK(memrl(BAR1 + 0x00) == 0x00, "socket B's own event register");
    memwl(BAR0 + 0x00, 0x02);
    CHECK(memrl(BAR0 + 0x00) == 0x04, "write 1 to clear");
    memwb(BAR0 + 0x00, 0x04);
    CHECK(memrl(BAR0 + 0x00) == 0x00, "byte write 1 to clear");
    memwl(BAR0 + 0x04, 0xffffffff);
    CHECK(memrl(BAR0 + 0x04) == 0x0f, "mask bits (%08X)", memrl(BAR0 + 0x04));
    memwl(BAR0 + 0x0c, 0x08);
    CHECK(memrl(BAR0 + 0x00) == 0x08, "force event");
    memwl(BAR0 + 0x00, 0x0f);
    memwl(BAR0 + 0x04, 0);

    /* Socket control: Vcc powers the card like ExCA 02h bit 4. */
    memwl(BAR0 + 0x10, 0x20);
    CHECK(reg(0, 0x02) & 0x10, "5 V in Socket Control sets ExCA power bit 4 (%02X)", reg(0, 0x02));
    CHECK(memrl(BAR0 + 0x00) & 0x08, "PowerCycle event");
    CHECK(memrl(BAR0 + 0x08) & 0x08, "PowerCycle in present state");
    memwl(BAR0 + 0x10, 0x00);
    CHECK(!(reg(0, 0x02) & 0x10), "and Vcc off clears it");
    setreg(0, 0x02, 0x10);
    CHECK(((memrl(BAR0 + 0x10) >> 4) & 7) == 2, "ExCA power on reads back as 5 V");
    setreg(0, 0x02, 0x00);
    memwl(BAR0 + 0x00, 0x0f);
    pcmcia_insert(0, NULL);
    CHECK(memrl(BAR0 + 0x08) == 0x30000006, "removed: back to 30000006h (%08X)", memrl(BAR0 + 0x08));
    CHECK(memrl(BAR0 + 0x00) == 0x06, "removal latched CCD changes");
    memwl(BAR0 + 0x00, 0x0f);
}

static void
test_interrupts(void)
{
    memset(irq_up, 0, sizeof(irq_up));
    memset(pin_up, 0, sizeof(pin_up));

    /* Event register, unmasked, to INTA# only with card control enabling it. */
    memwl(BAR0 + 0x04, 0x06);
    memwl(BAR0 + 0x0c, 0x02);
    CHECK(!pin_up[0], "masked in, but card control has PCI interrupts off");
    setcfg(0, 0x91, 0x20 | 0x08);
    CHECK(pin_up[0] && !pin_up[1], "CSC to INTA# once 91h bits 5 and 3 are set");
    CHECK(cfg(0, 0x91) & 0x01, "interrupt flag set");
    memwl(BAR0 + 0x00, 0x0f);
    CHECK(!pin_up[0], "cleared with the event");
    setcfg(0, 0x91, 0x20 | 0x08 | 0x01);
    CHECK(!(cfg(0, 0x91) & 0x01), "flag write 1 to clear");
    memwl(BAR0 + 0x04, 0x00);

    /* Socket B's CSC through ExCA 04h/05h on an ISA IRQ. */
    setreg(1, 0x05, 0xa8);   /* IRQ 10, card detect */
    memwl(BAR1 + 0x0c, 0x00);
    pcmcia_insert(1, &card);
    CHECK(irq_up[10], "socket B card detect on IRQ 10");
    CHECK(!pin_up[1], "and not on INTB#");
    CHECK(reg(1, 0x04) & 0x08, "latched in ExCA 04h");
    CHECK(!irq_up[10], "read clears it");
    setreg(1, 0x05, 0x08);   /* no IRQ chosen: INTB# when enabled */
    setcfg(1, 0x91, 0x28);
    pcmcia_insert(1, NULL);
    CHECK(pin_up[1] && !pin_up[0], "level 0 and card control: INTB#");
    reg(1, 0x04);
    CHECK(!pin_up[1], "INTB# down after read");
    setcfg(1, 0x91, 0x00);
    memwl(BAR1 + 0x00, 0x0f);
}

int
main(void)
{
    void *dev;

    pcmcia_insert(1, NULL);
    dev = device_add(&pcic_pci1131_device);
    test_config_space();
    test_exca_alias();
    test_card_detect_control();
    test_page_register();
    test_socket_registers();
    test_interrupts();
    test_cardbus();
    pcic_pci1131_device.close(dev);
    CHECK(!pcmcia_controller_present(), "closed");
    CHECK(inb(LEGACY) == 0xff, "and its legacy ports gone");

    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
