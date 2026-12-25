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

/* I/O space: handler sets stack on a port as in io.c (reads ANDed, writes to
   all); removal takes out the set with the same priv. */
#define PORT_SETS 4
typedef struct {
    uint8_t (*inb)(uint16_t, void *);
    uint32_t (*inl)(uint16_t, void *);
    void (*outb)(uint16_t, uint8_t, void *);
    void (*outl)(uint16_t, uint32_t, void *);
    void *priv;
} port_set_t;
static port_set_t port[0x10000][PORT_SETS];

void
io_sethandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t, void *), UNUSED(uint16_t (*inw)(uint16_t, void *)),
              uint32_t (*inl)(uint16_t, void *), void (*outb)(uint16_t, uint8_t, void *),
              UNUSED(void (*outw)(uint16_t, uint16_t, void *)), void (*outl)(uint16_t, uint32_t, void *), void *priv)
{
    for (int i = 0; i < size; i++) {
        for (int k = 0; k < PORT_SETS; k++) {
            port_set_t *h = &port[(uint16_t) (base + i)][k];

            if (!h->priv) {
                *h = (port_set_t) { inb, inl, outb, outl, priv };
                break;
            }
        }
    }
}

void
io_removehandler(uint16_t base, uint16_t size, UNUSED(uint8_t (*inb)(uint16_t, void *)), UNUSED(uint16_t (*inw)(uint16_t, void *)),
                 UNUSED(uint32_t (*inl)(uint16_t, void *)), UNUSED(void (*outb)(uint16_t, uint8_t, void *)),
                 UNUSED(void (*outw)(uint16_t, uint16_t, void *)), UNUSED(void (*outl)(uint16_t, uint32_t, void *)), void *priv)
{
    for (int i = 0; i < size; i++)
        for (int k = 0; k < PORT_SETS; k++)
            if (port[(uint16_t) (base + i)][k].priv == priv)
                memset(&port[(uint16_t) (base + i)][k], 0, sizeof(port_set_t));
}

uint8_t
inb(uint16_t p)
{
    uint8_t ret = 0xff;

    for (int k = 0; k < PORT_SETS; k++)
        if (port[p][k].inb)
            ret &= port[p][k].inb(p, port[p][k].priv);
    return ret;
}

static uint32_t
port_inl(uint16_t p)
{
    uint32_t ret = 0xffffffff;

    for (int k = 0; k < PORT_SETS; k++)
        if (port[p][k].inl)
            ret &= port[p][k].inl(p, port[p][k].priv);
    return ret;
}

void
outb(uint16_t p, uint8_t v)
{
    for (int k = 0; k < PORT_SETS; k++)
        if (port[p][k].outb)
            port[p][k].outb(p, v, port[p][k].priv);
}

static void
port_outl(uint16_t p, uint32_t v)
{
    for (int k = 0; k < PORT_SETS; k++)
        if (port[p][k].outl)
            port[p][k].outl(p, v, port[p][k].priv);
}

static int
port_handlers(uint16_t p)
{
    int n = 0;

    for (int k = 0; k < PORT_SETS; k++)
        n += !!port[p][k].priv;
    return n;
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
} cb_slot[4];   /* two controllers' */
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

static void
test_subsystem_id(void)
{
    /* 40h-43h: per function, writable only while system control bit 5 is clear. */
    for (int f = 0; f < 2; f++)
        CHECK(cfgl(f, 0x40) == 0, "fn %d: subsystem ID resets to 0 (%08X)", f, cfgl(f, 0x40));
    setcfgl(0, 0x40, 0x00831014);
    CHECK(cfgl(0, 0x40) == 0, "subsystem ID read-only at reset (%08X)", cfgl(0, 0x40));
    setcfg(0, 0x80, 0x00);   /* bit 5 clear */
    setcfgl(0, 0x40, 0x00831014);
    setcfgl(1, 0x40, 0x12345678);
    CHECK(cfgl(0, 0x40) == 0x00831014, "fn 0 subsystem ID writable once bit 5 is clear (%08X)", cfgl(0, 0x40));
    CHECK(cfgl(1, 0x40) == 0x12345678, "fn 1 has its own (%08X)", cfgl(1, 0x40));
    setcfg(0, 0x80, 0x20);
    setcfgl(0, 0x40, 0);
    CHECK(cfgl(0, 0x40) == 0x00831014, "and read-only again (%08X)", cfgl(0, 0x40));
    setcfg(0, 0x80, 0x00);
    setcfgl(1, 0x40, 0);
    setcfg(0, 0x80, 0x20);
}

/* ---- a CardBus card ------------------------------------------------------ */

static uint8_t cb_cfg[256];
static int     cb_resets;
static uint8_t cb_voltages = CARDBUS_3V | CARDBUS_5V;

static uint8_t cb_card_read(UNUSED(int f), int a, UNUSED(int l), UNUSED(void *p)) { return cb_cfg[a & 0xff]; }
static void    cb_card_write(UNUSED(int f), int a, UNUSED(int l), uint8_t v, UNUSED(void *p)) { cb_cfg[a & 0xff] = v; }
static void    cb_card_reset(UNUSED(void *p)) { cb_resets++; }

/* The card's own decoding: a 256-byte I/O BAR and a 4 KiB memory BAR, each
   answered while cb_decode is set; every cycle that reaches it is counted. */
static uint32_t cb_io_bar  = 0x1000;
static uint32_t cb_mem_bar = 0x08200000;
static int      cb_decode  = 1;
static int      cb_cycles;   /* cycles the card claimed */
static uint32_t cb_addr, cb_val;
static int      cb_len;

static int
cb_claim(uint32_t a, int len, uint32_t bar, uint32_t size)
{
    if (!cb_decode || ((a - bar) >= size))
        return 0;
    cb_cycles++;
    cb_addr = a;
    cb_len  = len;
    return 1;
}

static int
cb_io_read(uint32_t a, int len, uint32_t *v, UNUSED(void *p))
{
    if (!cb_claim(a, len, cb_io_bar, 0x100))
        return 0;
    *v = 0x12345678 ^ a;
    return 1;
}

static int
cb_io_write(uint32_t a, int len, uint32_t v, UNUSED(void *p))
{
    if (!cb_claim(a, len, cb_io_bar, 0x100))
        return 0;
    cb_val = v;
    return 1;
}

static int
cb_mem_read(uint32_t a, int len, uint32_t *v, UNUSED(void *p))
{
    if (!cb_claim(a, len, cb_mem_bar, 0x1000))
        return 0;
    *v = 0x9abcdef0 ^ a;
    return 1;
}

static int
cb_mem_write(uint32_t a, int len, uint32_t v, UNUSED(void *p))
{
    if (!cb_claim(a, len, cb_mem_bar, 0x1000))
        return 0;
    cb_val = v;
    return 1;
}

static cardbus_card_t cb_card = {
    .name      = "test CardBus card",
    .pci_read  = cb_card_read,
    .pci_write = cb_card_write,
    .reset     = cb_card_reset,
    .io_read   = cb_io_read,
    .io_write  = cb_io_write,
    .mem_read  = cb_mem_read,
    .mem_write = cb_mem_write,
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

    /* ExCA 02h bits 4-3 are a Vcc request too (10 = 5 V, 11 = 3.3 V): the
       3.3 V that Windows 95 writes there must not turn into 5 V. */
    memwb(BAR0 + 0x802, 0x98);
    CHECK((memrl(BAR0 + 0x10) & 0x70) == 0x30, "ExCA 02h 3.3 V is Vcc 3.3 V in Socket Control (%08X)", memrl(BAR0 + 0x10));
    CHECK(cbcfg(0, 0) == 0x4c, "and the card stays live");
    memwb(BAR0 + 0x802, 0x90);
    CHECK((memrl(BAR0 + 0x10) & 0x70) == 0x20, "ExCA 02h 5 V is Vcc 5 V (%08X)", memrl(BAR0 + 0x10));
    memwb(BAR0 + 0x802, 0x98);
    CHECK(cbcfg(0, 0) == 0x4c, "back to 3.3 V: live again");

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

/* I/O and memory reads through the windows, and whether the card saw them. */
static int
io_hits(uint16_t p)
{
    const int before = cb_cycles;

    inb(p);
    return cb_cycles - before;
}

static int
mem_hits(uint32_t a)
{
    const int before = cb_cycles;

    memrl(a);
    return cb_cycles - before;
}

static int
master_abort(int f)
{
    const int ret = !!(cfg(f, 0x17) & 0x20);   /* Secondary Status bit 13 */

    setcfg(f, 0x17, 0x20);                       /* write 1 to clear */
    return ret;
}

static void
test_windows(void *dev)
{
    cb_card.voltages = CARDBUS_3V;
    cardbus_insert(0, &cb_card);
    memwl(BAR0 + 0x10, 0x30);   /* 3.3 V */
    setcfg(0, 0x3e, 0x00);      /* CRST# released */
    setcfg(0, 0x04, 0x03);
    memwl(BAR0 + 0x00, 0x0f);
    master_abort(0);
    master_abort(1);

    /* Register bits. */
    setcfgl(0, 0x2c, 0xffffffff);
    setcfgl(0, 0x30, 0xffffffff);
    setcfgl(0, 0x1c, 0xffffffff);
    setcfgl(0, 0x20, 0xffffffff);
    CHECK(cfgl(0, 0x2c) == 0xfffffffc, "I/O base: bits 31:2 (%08X)", cfgl(0, 0x2c));
    CHECK(cfgl(0, 0x30) == 0x0000fffc, "I/O limit: bits 15:2 (%08X)", cfgl(0, 0x30));
    CHECK(cfgl(0, 0x1c) == 0xfffff000 && cfgl(0, 0x20) == 0xfffff000, "memory base/limit: bits 31:12");
    setcfgl(0, 0x2c, 0);
    setcfgl(0, 0x30, 0);
    setcfgl(0, 0x1c, 0);
    setcfgl(0, 0x20, 0);
    CHECK(port_handlers(0x1000) == 0, "no window: nothing claimed");
    CHECK(io_hits(0x1000) == 0 && !master_abort(0), "and nothing forwarded");

    /* I/O window 0: 1000h-10FFh, dword granular. */
    setcfgl(0, 0x2c, 0x1000);
    setcfgl(0, 0x30, 0x10fc);
    CHECK(port_handlers(0x1000) == 1 && port_handlers(0x10ff) == 1, "I/O window 0 claims 1000h-10FFh");
    CHECK(port_handlers(0x0fff) == 0 && port_handlers(0x1100) == 0, "and not 0FFFh or 1100h");
    CHECK(inb(0x1000) == (uint8_t) (0x12345678 ^ 0x1000) && cb_addr == 0x1000 && cb_len == 1, "byte read reaches the card");
    CHECK(io_hits(0x10ff) == 1, "last port (limit + 3) forwarded");
    CHECK(port_inl(0x1004) == (0x12345678 ^ 0x1004) && cb_len == 4, "dword read forwarded whole");
    port_outl(0x1008, 0xcafef00d);
    CHECK(cb_addr == 0x1008 && cb_val == 0xcafef00d && cb_len == 4, "dword write forwarded");
    CHECK(!master_abort(0), "no master abort");

    /* Command bit 0 gates it. */
    setcfg(0, 0x04, 0x02);
    CHECK(port_handlers(0x1000) == 0 && io_hits(0x1000) == 0, "Command I/O off: window not claimed");
    setcfg(0, 0x04, 0x03);
    CHECK(io_hits(0x1000) == 1, "and back on");

    /* The card decodes its BAR inside the window: the rest is a master abort. */
    cb_io_bar = 0x1080;
    setcfgl(0, 0x30, 0x11fc);   /* 1000h-11FFh */
    CHECK(io_hits(0x1080) == 1 && !master_abort(0), "card at 1080h answers");
    CHECK(inb(0x1000) == 0xff && master_abort(0), "inside the window, outside the BAR: master abort, all 1s");
    CHECK(io_hits(0x11ff) == 0 && master_abort(0), "same past the BAR");
    CHECK(!master_abort(0), "Secondary Status bit 13 is write 1 to clear");
    CHECK(!(cfg(0, 0x07) & 0x08), "no signalled target abort with bridge control bit 5 clear");
    setcfg(0, 0x3e, 0x20);
    CHECK(cfg(1, 0x3e) & 0x20, "bridge control bit 5 is common to both functions");
    inb(0x1000);
    CHECK((cfg(0, 0x07) & 0x08) && master_abort(0), "bit 5 set: Status bit 11 too");
    setcfg(0, 0x07, 0x08);
    CHECK(!(cfg(0, 0x07) & 0x08), "Status bit 11 write 1 to clear");
    setcfg(0, 0x3e, 0x00);
    CHECK(!(cfg(1, 0x3e) & 0x20), "and clear in both");
    cb_io_bar = 0x1000;
    setcfgl(0, 0x30, 0x10fc);

    /* Closed windows: base > limit, or a zero base or limit [I]. */
    setcfgl(0, 0x2c, 0x1100);
    CHECK(port_handlers(0x1100) == 0 && port_handlers(0x10fc) == 0, "base > limit: closed");
    setcfgl(0, 0x2c, 0x1000);
    setcfgl(0, 0x30, 0);
    CHECK(port_handlers(0x1000) == 0, "limit 0: closed");
    setcfgl(0, 0x2c, 0);
    setcfgl(0, 0x30, 0x10fc);
    CHECK(port_handlers(0x0000) == 0 && port_handlers(0x1000) == 0, "base 0: closed");
    CHECK(reg(0, 0x00) == 0x84, "legacy ports untouched");

    /* A window equal to one dword. */
    setcfgl(0, 0x2c, 0x1004);
    setcfgl(0, 0x30, 0x1004);
    CHECK(port_handlers(0x1003) == 0 && port_handlers(0x1004) == 1 && port_handlers(0x1007) == 1 && port_handlers(0x1008) == 0,
          "base = limit: one dword");

    /* A window paged above 64 KiB: no port cycle reaches it. */
    setcfgl(0, 0x2c, 0x00011000);
    setcfgl(0, 0x30, 0x10fc);
    CHECK(cfgl(0, 0x2c) == 0x00011000, "page kept in base bits 31:16");
    CHECK(port_handlers(0x1000) == 0, "I/O window above 64 KiB: no port claimed");

    /* I/O window 1, and the two overlapping: one claim. */
    setcfgl(0, 0x2c, 0);
    setcfgl(0, 0x30, 0);
    setcfgl(0, 0x34, 0x1000);
    setcfgl(0, 0x38, 0x10fc);
    CHECK(port_handlers(0x1000) == 1 && io_hits(0x10ff) == 1 && io_hits(0x1100) == 0, "I/O window 1 claims 1000h-10FFh");
    setcfgl(0, 0x2c, 0x0f00);
    setcfgl(0, 0x30, 0x13fc);
    CHECK(port_handlers(0x1000) == 2, "both windows cover 1000h");
    CHECK(io_hits(0x1000) == 1, "a read is claimed once");
    {
        const int before = cb_cycles;

        outb(0x1001, 0x77);
        CHECK(cb_cycles - before == 1 && cb_val == 0x77, "a write reaches the card once");
    }
    setcfgl(0, 0x34, 0);
    setcfgl(0, 0x38, 0);
    CHECK(port_handlers(0x1000) == 1, "window 1 closed: only window 0 left");

    /* ISA enable: the last 768 bytes of each 1 KiB are not forwarded. */
    cb_io_bar = 0x1100;
    setcfg(0, 0x3e, 0x04);
    CHECK(io_hits(0x1100) == 0 && !master_abort(0), "ISA enable: 1100h not claimed (offset 100h in its 1 KiB)");
    CHECK(io_hits(0x13ff) == 0, "nor 13FFh");
    cb_io_bar = 0x1000;
    CHECK(io_hits(0x1000) == 1 && io_hits(0x10ff) == 1, "1000h-10FFh still forwarded");
    CHECK(!(cfg(1, 0x3e) & 0x04), "bit 2 is per socket");
    setcfg(0, 0x3e, 0x00);
    cb_io_bar = 0x1100;
    CHECK(io_hits(0x1100) == 1, "ISA enable clear: 1100h forwarded");
    cb_io_bar = 0x1000;
    setcfgl(0, 0x2c, 0x1000);
    setcfgl(0, 0x30, 0x10fc);

    /* Memory window 0: 4 KiB granular, limit's low 12 bits taken as 1s. */
    setcfgl(0, 0x1c, 0x08200000);
    setcfgl(0, 0x20, 0x08200fff);
    CHECK(cfgl(0, 0x20) == 0x08200000, "memory limit bits 11:0 read 0");
    CHECK(memrl(0x08200000) == (0x9abcdef0 ^ 0x08200000) && cb_len == 4, "memory window 0: dword read reaches the card");
    CHECK(mem_hits(0x08200ffc) == 1, "last dword forwarded");
    CHECK(mem_hits(0x08201000) == 0 && memrl(0x08201000) == 0xffffffff, "past the limit: not claimed");
    CHECK(mem_hits(0x081ffffc) == 0, "below the base: not claimed");
    memwb(0x08200010, 0x42);
    CHECK(cb_addr == 0x08200010 && cb_val == 0x42 && cb_len == 1, "byte write forwarded");
    CHECK(!master_abort(0), "no master abort");
    setcfg(0, 0x04, 0x01);
    CHECK(mem_hits(0x08200000) == 0, "Command memory off: not claimed");
    setcfg(0, 0x04, 0x03);

    /* A 1 MiB window 1 with the card's BAR inside it. */
    cb_mem_bar = 0x08380000;
    setcfgl(0, 0x24, 0x08300000);
    setcfgl(0, 0x28, 0x083ff000);
    CHECK(mem_hits(0x08380ffc) == 1, "memory window 1 reaches the card's BAR");
    CHECK(mem_hits(0x08300000) == 0 && master_abort(0), "and the rest of it is a master abort");
    CHECK(mem_hits(0x083ffffc) == 0 && master_abort(0), "up to the limit");
    CHECK(memrl(0x08400000) == 0xffffffff && !master_abort(0), "past the limit: not claimed at all");

    /* Overlapping memory windows: one claim. */
    setcfgl(0, 0x1c, 0x08380000);
    setcfgl(0, 0x20, 0x08380000);
    CHECK(mem_hits(0x08380000) == 1, "overlap: claimed once");
    cb_mem_bar = 0x08200000;
    setcfgl(0, 0x24, 0);
    setcfgl(0, 0x28, 0);

    /* Closed memory windows. */
    setcfgl(0, 0x1c, 0x08201000);
    setcfgl(0, 0x20, 0x08200000);
    CHECK(mem_hits(0x08200000) == 0 && mem_hits(0x08201000) == 0, "memory base > limit: closed");
    setcfgl(0, 0x1c, 0);
    CHECK(mem_hits(0x08200000) == 0 && mem_hits(0x00000000) == 0, "memory base 0: closed");
    setcfgl(0, 0x1c, 0x08200000);
    setcfgl(0, 0x20, 0);
    CHECK(mem_hits(0x08200000) == 0, "memory limit 0: closed");
    setcfgl(0, 0x20, 0x08200000);
    CHECK(mem_hits(0x08200000) == 1, "reopened");

    /* The card not taking cycles: in reset, unpowered, decoding off, gone. */
    setcfg(0, 0x3e, 0x40);
    CHECK(mem_hits(0x08200000) == 0 && master_abort(0), "CRST# asserted: master abort");
    setcfg(0, 0x3e, 0x00);
    cb_decode = 0;
    CHECK(io_hits(0x1000) == 0 && master_abort(0), "card's own decoding off: master abort");
    cb_decode = 1;
    memwl(BAR0 + 0x10, 0x00);
    CHECK(io_hits(0x1000) == 0 && master_abort(0), "socket unpowered: master abort");
    memwl(BAR0 + 0x10, 0x30);
    setcfg(0, 0x3e, 0x00);
    CHECK(io_hits(0x1000) == 1, "powered and live again");

    /* Function 1's windows forward to socket B only. */
    setcfg(1, 0x04, 0x03);
    setcfgl(1, 0x2c, 0x1800);
    setcfgl(1, 0x30, 0x18fc);
    cb_io_bar = 0x1800;
    CHECK(io_hits(0x1800) == 0 && !master_abort(1) && !master_abort(0), "socket B empty: not claimed [I], socket A's card untouched");

    /* A 16-bit card in socket B, the windows set over its ExCA window [I]. */
    pcmcia_insert(1, &card);
    setreg(1, 0x08, 0x00);
    setreg(1, 0x09, 0x18);
    setreg(1, 0x0a, 0x0f);
    setreg(1, 0x0b, 0x18);
    setreg(1, 0x07, 0x00);
    setreg(1, 0x02, 0x90);
    setreg(1, 0x03, 0x60);   /* I/O card, out of reset */
    setreg(1, 0x06, 0x40);   /* I/O window 0: 1800h-180Fh */
    card_io_port = 0;
    CHECK(inb(0x1800) == 0x5a && card_io_port == 0x1800, "16-bit card answers through its ExCA window");
    CHECK(!master_abort(1) && io_hits(0x1800) == 0, "the CardBus window does not claim it");
    setreg(1, 0x06, 0x00);
    setreg(1, 0x02, 0x00);
    setreg(1, 0x03, 0x00);
    pcmcia_insert(1, NULL);
    memwl(BAR1 + 0x00, 0x0f);
    cb_io_bar = 0x1000;
    setcfgl(1, 0x2c, 0);
    setcfgl(1, 0x30, 0);
    setcfg(1, 0x04, 0x02);

    /* Taken out: the windows stay set but claim nothing [I]. */
    cardbus_insert(0, NULL);
    CHECK(port_handlers(0x1000) == 1 && io_hits(0x1000) == 0 && !master_abort(0), "card removed: not claimed");
    memwl(BAR0 + 0x00, 0x0f);

    /* A reset closes every window. */
    setcfgl(0, 0x1c, 0x08200000);
    setcfgl(0, 0x20, 0x08200000);
    pcic_pci1131_device.reset(dev);
    CHECK(port_handlers(0x1000) == 0 && mem_hits(0x08200000) == 0, "reset: all windows closed");
    CHECK(cfgl(0, 0x2c) == 0 && cfgl(0, 0x1c) == 0, "and their registers zero");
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

/* A second controller, as in a ThinkPad 380D's port replicator (the first
   is the 380D's own): it has sockets C and D, and the CardBus cards for them
   go to it.  Its configuration space is the one cfg() reaches from now on. */
#define BAR2 0xd0002000u
#define BAR3 0xd0003000u

static void
test_second_controller(void)
{
    void *dev2;

    /* The first controller's registers where test_config_space() put them. */
    setcfgl(0, 0x10, BAR0);
    setcfgl(1, 0x10, BAR1);
    setcfg(0, 0x04, 0x02);
    setcfg(1, 0x04, 0x02);
    CHECK(memrl(BAR1 + 0x08) == 0x30000006, "B empty (%08X)", memrl(BAR1 + 0x08));
    cardbus_insert(3, &cb_card);   /* before the controller, as at a hard reset */
    CHECK(!(memrl(BAR1 + 0x08) & 0x30), "a card for D is not in the first controller's B (%08X)", memrl(BAR1 + 0x08));
    dev2 = device_add(&pcic_pci1131_device);
    CHECK(pcmcia_socket_count() == 4, "four sockets (%d)", pcmcia_socket_count());
    CHECK(n_cb == 4, "two more CardBus slots (%d)", n_cb);
    setcfgl(0, 0x10, BAR2);
    setcfgl(1, 0x10, BAR3);
    setcfg(0, 0x04, 0x02);
    setcfg(1, 0x04, 0x02);
    CHECK(memrl(BAR2 + 0x08) == 0x30000006, "C empty (%08X)", memrl(BAR2 + 0x08));
    CHECK((memrl(BAR3 + 0x08) & 0x36) == 0x20, "D holds the CardBus card (%08X)", memrl(BAR3 + 0x08));

    pcmcia_insert(2, &card);
    CHECK((memrl(BAR2 + 0x08) & 0x36) == 0x10, "a 16-bit card in C (%08X)", memrl(BAR2 + 0x08));
    cardbus_insert(2, &cb_card);
    CHECK((memrl(BAR2 + 0x08) & 0x36) == 0x10, "a CardBus card for C refused while it holds one");
    CHECK(memrl(BAR0 + 0x08) == 0x30000006, "and A, the first controller's, still empty (%08X)", memrl(BAR0 + 0x08));
    pcmcia_insert(2, NULL);
    cardbus_insert(3, NULL);
    CHECK(memrl(BAR3 + 0x08) == 0x30000006, "D's card out");

    /* No memory access after this: the test's map keeps the closed one's. */
    pcic_pci1131_device.close(dev2);
    CHECK(pcmcia_socket_count() == 2, "closed: two sockets again");
    cardbus_insert(2, &cb_card);   /* nothing has C now */
    cardbus_insert(2, NULL);
}

int
main(void)
{
    void *dev;

    pcmcia_insert(1, NULL);
    dev = device_add(&pcic_pci1131_device);
    test_config_space();
    test_exca_alias();
    test_subsystem_id();
    test_card_detect_control();
    test_page_register();
    test_socket_registers();
    test_interrupts();
    test_cardbus();
    test_windows(dev);
    test_second_controller();
    pcic_pci1131_device.close(dev);
    CHECK(!pcmcia_controller_present(), "closed");
    CHECK(inb(LEGACY) == 0xff, "and its legacy ports gone");

    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
