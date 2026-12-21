/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests of slot pinning across a machine change: the real slot
 *          registration (pci.c) with machines of different slot counts and
 *          the DEC 21150 bridge. Every card must still go into the machine,
 *          and the slots written back must be valid on the machine in use.
 *          The behaviour documented in doc/specifications/pci-slot-pinning.md
 *          is checked here.
 *
 * Authors: lotarkiss, <144259980+lotarkiss@users.noreply.github.com>
 *
 *          Copyright 2026 lotarkiss.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/pci.h>

#define MAX_CARDS 8

static int failed;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, \
                    #cond);                                            \
            failed++;                                                  \
        }                                                              \
    } while (0)

/* The configuration, kept in memory. */
static ini_t       cfg;
/* The config section of the device being added, as device.c reports it. */
static const char *context_name;
static int         bridges_added;
static int         cards_dropped;
/* A pin was written in the last boot, as 86box.c asks after registering. */
static int         pins_changed;

/* --- What pci.c needs from the rest of the emulator. ------------------- */

#ifndef _WIN32
#    include <strings.h>
int stricmp(const char *a, const char *b) { return strcasecmp(a, b); }
#endif
FILE *plat_fopen(const char *path, const char *mode) { (void) path; (void) mode; return NULL; }
FILE *rom_fopen(const char *fn, char *mode) { (void) fn; (void) mode; return NULL; }

ini_t config_get_ini(void) { return cfg; }
const char *device_context_get_name(void) { return context_name; }
const char *device_get_name_from_priv(void *priv) { return (const char *) priv; }
void device_reset_all(uint32_t match_flags) { (void) match_flags; }

int  ui_msgbox(int flags, char *message) { (void) flags; (void) message; cards_dropped++; return 0; }
void fatal(const char *fmt, ...) { (void) fmt; abort(); }

int  cpu_alt_reset;
int  cpu_cpurst_on_sr;
void resetx86(void) { }
void softresetx86(void) { }
void flushmmucache(void) { }
void dma_reset(void) { }
int  mem_a20_alt;
void mem_a20_recalc(void) { }
void dma_set_at(uint8_t at) { (void) at; }

void pic_reset(void) { }
void pic_set_pci_flag(int pci) { (void) pci; }
void pic_elcr_io_handler(int set) { (void) set; }
void pic_elcr_set_enabled(int enabled) { (void) enabled; }
void picint_common(uint16_t num, int level, int set, uint8_t *irq_state) { (void) num; (void) level; (void) set; (void) irq_state; }
void picint_steered(uint16_t num, int level, int set, uint8_t *irq_state) { (void) num; (void) level; (void) set; (void) irq_state; }

void    ioapic_intin_irq(uint8_t pin, int level, int set) { (void) pin; (void) level; (void) set; }
int     ioapic_legacy_irq_enabled(void) { return 0; }
uint8_t ioapic_legacy_irq_intin(uint8_t irq) { return irq; }
int     ioapic_pci_intin_own_wire(uint8_t intin, uint8_t irq_line) { (void) intin; (void) irq_line; return 0; }
uint8_t ioapic_pirq_intin(uint8_t pirq) { return pirq; }
int     ioapic_pirq_steered_isa(void) { return 0; }

void
io_handler(uint8_t set, uint16_t base, uint16_t size,
           uint8_t (*inb)(uint16_t port, void *priv),
           uint16_t (*inw)(uint16_t port, void *priv),
           uint32_t (*inl)(uint16_t port, void *priv),
           void (*outb)(uint16_t port, uint8_t val, void *priv),
           void (*outw)(uint16_t port, uint16_t val, void *priv),
           void (*outl)(uint16_t port, uint32_t val, void *priv),
           void *priv)
{
    (void) set; (void) base; (void) size; (void) inb; (void) inw; (void) inl;
    (void) outb; (void) outw; (void) outl; (void) priv;
}

/* --- The bridge, as pci_bridge.c adds the DEC 21150: 9 slots. ---------- */

static uint8_t
card_read(int func, int addr, int len, void *priv)
{
    (void) func; (void) addr; (void) len; (void) priv;
    return 0xff;
}

static void
card_write(int func, int addr, int len, uint8_t val, void *priv)
{
    (void) func; (void) addr; (void) len; (void) val; (void) priv;
}

const device_t dec21150_device = {
    .name          = "DEC 21150 PCI Bridge",
    .internal_name = "dec21150",
    .flags         = DEVICE_PCI
};

static uint8_t bridge_slot;

void *
device_add_inst(const device_t *dev, int inst)
{
    int bus;

    (void) inst;

    if (dev != &dec21150_device)
        return NULL;

    bridges_added++;
    bus = pci_register_bus();
    pci_add_bridge(PCI_ADD_NORMAL, card_read, card_write, (void *) "bridge", &bridge_slot);
    for (int i = 0; i < 9; i++)
        pci_register_bus_slot(bus, i, PCI_CARD_NORMAL, 1, 2, 3, 4);

    return (void *) dev;
}

/* --- Booting a machine. ------------------------------------------------ */

static const char *names[MAX_CARDS] = {
    "Card A", "Card B", "Card C", "Card D", "Card E", "Card F", "Card G", "Card H"
};

/* Boots a machine with nslots add-in slots and the first ncards cards, and
   gives the slot number each card got (0: none). */
static void
boot(int nslots, int bridges, int ncards, int *got)
{
    uint8_t slot[MAX_CARDS];

    bridges_added = 0;
    cards_dropped = 0;

    pci_init(PCI_CONFIG_TYPE_1 | (bridges ? 0 : PCI_NO_BRIDGES));
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    for (int i = 0; i < nslots; i++)
        pci_register_slot(0x10 - i, PCI_CARD_NORMAL, 1, 2, 3, 4);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 0, 0, 0, 0);

    for (int i = 0; i < ncards; i++) {
        context_name = names[i];
        pci_add_card(PCI_ADD_NORMAL, card_read, card_write, (void *) names[i], &slot[i]);
    }
    context_name = NULL;

    pci_register_cards();
    pins_changed = pci_slot_pins_changed();

    for (int i = 0; i < ncards; i++)
        got[i] = (slot[i] == PCI_CARD_INVALID) ? 0 : pci_get_slot_number(slot[i]);
}

static int
pin_of(int card)
{
    return ini_get_int(cfg, names[card], "pci_slot", 0);
}

static void
fresh_config(void)
{
    if (cfg != NULL)
        ini_close(cfg);
    cfg = ini_new();
}

/* --- The cases. -------------------------------------------------------- */

/* On one machine, removing a card leaves the others where they were. */
static void
test_same_machine(void)
{
    int got[MAX_CARDS];

    fresh_config();
    boot(4, 1, 3, got);
    CHECK((got[0] == 1) && (got[1] == 2) && (got[2] == 3));
    CHECK(pins_changed);

    /* Card A taken out: B and C stay, slot 1 is left empty. */
    ini_delete_var(cfg, names[0], "pci_slot");
    {
        uint8_t slot[2];

        pci_init(PCI_CONFIG_TYPE_1);
        pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
        for (int i = 0; i < 4; i++)
            pci_register_slot(0x10 - i, PCI_CARD_NORMAL, 1, 2, 3, 4);
        for (int i = 0; i < 2; i++) {
            context_name = names[i + 1];
            pci_add_card(PCI_ADD_NORMAL, card_read, card_write, (void *) names[i + 1], &slot[i]);
        }
        context_name = NULL;
        pci_register_cards();
        pins_changed = pci_slot_pins_changed();
        CHECK(pci_get_slot_number(slot[0]) == 2);
        CHECK(pci_get_slot_number(slot[1]) == 3);
        CHECK(!pins_changed);
    }
}

/* 4 cards in slots 1-4, moved to a machine with 2 slots: card A stays in
   slot 1, the bridge takes slot 2 (card B's pin is not honoured there), and
   B, C and D go first-fit behind the bridge. Nothing is dropped. */
static void
test_fewer_slots(void)
{
    int got[MAX_CARDS];

    fresh_config();
    boot(4, 1, 4, got);
    CHECK((got[0] == 1) && (got[1] == 2) && (got[2] == 3) && (got[3] == 4));
    CHECK(bridges_added == 0);

    boot(2, 1, 4, got);
    CHECK(bridges_added == 1);
    CHECK(cards_dropped == 0);
    CHECK(got[0] == 1);
    CHECK((got[1] == 3) && (got[2] == 4) && (got[3] == 5)); /* slot 2 is the bridge */
    CHECK((pin_of(0) == 1) && (pin_of(1) == 3) && (pin_of(2) == 4) && (pin_of(3) == 5));

    /* The next boot on the same machine keeps it so. */
    boot(2, 1, 4, got);
    CHECK((got[0] == 1) && (got[1] == 3) && (got[2] == 4) && (got[3] == 5));
    CHECK(!pins_changed);
}

/* 5 cards on 4 slots: 1, 2, 3, the bridge in slot 4, then 5 and 6 behind
   it, as the bridge's slots go on with the numbering. Moved to a machine
   with 8 slots, the bridge goes away and the cards keep 1, 2, 3, 5, 6:
   slot 4 stays empty. This is the accepted behaviour, see the spec. */
static void
test_more_slots(void)
{
    int got[MAX_CARDS];

    fresh_config();
    boot(4, 1, 5, got);
    CHECK(bridges_added == 1);
    CHECK((got[0] == 1) && (got[1] == 2) && (got[2] == 3) && (got[3] == 5) && (got[4] == 6));

    boot(8, 1, 5, got);
    CHECK(bridges_added == 0);
    CHECK(cards_dropped == 0);
    CHECK((got[0] == 1) && (got[1] == 2) && (got[2] == 3) && (got[3] == 5) && (got[4] == 6));

    /* And back: the bridge comes again, the cards behind it first-fit. */
    boot(4, 1, 5, got);
    CHECK(bridges_added == 1);
    CHECK(cards_dropped == 0);
    CHECK((got[0] == 1) && (got[1] == 2) && (got[2] == 3) && (got[3] == 5) && (got[4] == 6));
}

/* A machine that cannot take a bridge drops the card that does not fit,
   as without pinning, and the dropped card keeps the slot it remembers. */
static void
test_dropped_keeps_pin(void)
{
    int got[MAX_CARDS];

    fresh_config();
    boot(4, 1, 3, got);
    CHECK((got[0] == 1) && (got[1] == 2) && (got[2] == 3));

    boot(2, 0, 3, got);
    CHECK(bridges_added == 0);
    CHECK(cards_dropped == 1);
    CHECK((got[0] == 1) && (got[1] == 2) && (got[2] == 0));
    CHECK(pin_of(2) == 3);

    boot(4, 1, 3, got);
    CHECK((got[0] == 1) && (got[1] == 2) && (got[2] == 3));
}

/* A pin that is out of range or not a number counts as none. */
static void
test_bad_value(void)
{
    int got[MAX_CARDS];

    fresh_config();
    ini_section_set_int(ini_find_or_create_section(cfg, names[0]), "pci_slot", -3);
    ini_section_set_int(ini_find_or_create_section(cfg, names[1]), "pci_slot", 300);
    boot(4, 1, 2, got);
    CHECK((got[0] == 1) && (got[1] == 2));
    CHECK((pin_of(0) == 1) && (pin_of(1) == 2));
}

int
main(void)
{
    test_same_machine();
    test_fewer_slots();
    test_more_slots();
    test_dropped_keeps_pin();
    test_bad_value();

    if (failed)
        return 1;

    printf("pci_slot_pin_machine: all tests passed\n");
    return 0;
}
