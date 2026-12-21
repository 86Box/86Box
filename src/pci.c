/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation the PCI bus.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2023 Miran Grca.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/automation.h>
#include <86box/machine.h>
#include "cpu.h"
#include "x86.h"
#include <86box/ui.h>
#include <86box/io.h>
#include <86box/pic.h>
#include <86box/mem.h>
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/pci.h>
#include <86box/pci_slot_pin.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/chipset.h>
#include <86box/keyboard.h>
#include <86box/plat_unused.h>

#define PCI_ENABLED 0x80000000
#define PCI_APIC_INTIN_NUM 24
#define PCI_APIC_INTIN_INVALID 0xff

typedef struct pci_card_t {
    uint8_t     bus;
    uint8_t     id;
    uint8_t     type;
    /* 1-based physical slot number of an add-in slot, in the order the machine
       registers them; 0 for an on-board device, which is not a slot. */
    uint8_t     slot_number;
    uint8_t     irq_routing[PCI_INT_PINS_NUM];

    void *      priv;
    void        (*write)(int func, int addr, int len, uint8_t val, void *priv);
    uint8_t     (*read)(int func, int addr, int len, void *priv);
} pci_card_t;

typedef struct pci_card_desc_t {
    uint8_t     type;
    void *      priv;
    void        (*write)(int func, int addr, int len, uint8_t val, void *priv);
    uint8_t     (*read)(int func, int addr, int len, void *priv);
    uint8_t     *slot;
    /* Slot pinning, for an add-in card only: the config section of the
       device instance that added it (NULL if none), the key the slot number
       is kept under there, the slot number asked for (0 for none), and
       whether the pinning pass has placed the card. */
    char   *pin_section;
    char    pin_key[24];
    uint8_t pin_request;
    uint8_t pinned;
} pci_card_desc_t;

typedef struct pci_mirq_t {
    uint8_t     enabled;
    uint8_t     irq_line;
    uint8_t     irq_level;
    uint8_t     pad;
} pci_mirq_t;

int         pci_burst_time;
int         agp_burst_time;
int         pci_nonburst_time;
int         agp_nonburst_time;

int         pci_flags;
/* Set while a configuration read comes from the UI rather than from a
   configuration cycle; a read callback with side effects skips them. */
int         pci_config_peek = 0;

uint32_t    pci_base = 0xc000;
uint32_t    pci_size = 0x1000;

static pci_card_t  pci_cards[PCI_CARDS_NUM];
static pci_card_desc_t  pci_card_descs[PCI_CARDS_NUM];
/* Cards dropped without an add-in slot during the last registration. */
static const char *pci_dropped_cards[PCI_CARDS_NUM];
/* Numbering of the add-in slots, in the order the machine registers them. */
static uint8_t     last_slot_number;
static uint8_t     pci_dropped_num;
/* A card's remembered slot was written to the config in the last pass. */
static int         pci_pins_changed;
/* The slot the bridge will take when the add-in cards overflow, kept free
   until the bridge is added (PCI_IGNORE_NO_SLOT when none is coming). */
static uint8_t     pci_bridge_slot_held = PCI_IGNORE_NO_SLOT;
static uint8_t     pci_pmc = 0;
static uint8_t     last_pci_card = 0;
static uint8_t     last_normal_pci_card = 0;
static uint8_t     last_normal_pci_card_id = 0;
static uint8_t     last_pci_bus = 1;
static uint8_t     next_pci_card = 0;
static uint8_t     normal_pci_cards = 0;
static uint8_t     next_normal_pci_card = 0;
static uint8_t     pci_card_to_slot_mapping[256][PCI_CARDS_NUM];
static uint8_t     pci_bus_number_to_index_mapping[256];
static uint8_t     pci_irqs[PCI_IRQS_NUM];
static uint8_t     pci_irq_level[PCI_IRQS_NUM];
static uint8_t     pci_apic_intin_route[256][PCI_CARDS_NUM][PCI_INT_PINS_NUM];
#ifdef ENABLE_PCI_LOG
static uint8_t     pci_apic_intin_route_log_seen[256][PCI_CARDS_NUM][PCI_INT_PINS_NUM];
static uint8_t     pci_irq_route_log_seen[256][PCI_CARDS_NUM][PCI_INT_PINS_NUM];
#endif
static uint16_t    pci_apic_intin_level_count[PCI_APIC_INTIN_NUM];
static uint8_t     pci_apic_intin_level_asserted[PCI_APIC_INTIN_NUM];
static uint64_t    pci_irq_hold[PCI_IRQS_NUM];
/* The level sources currently asserted through each PIRQ, so that a routing
   change can move them to the new IRQ the way the router's steering does.
   Any number of devices can share one PIRQ, so each list grows in steps of
   PCI_PIRQ_SRCS. */
#define PCI_PIRQ_SRCS 16
static uint8_t   **pci_pirq_src[PCI_IRQS_NUM];
static int         pci_pirq_srcs[PCI_IRQS_NUM];
static pci_mirq_t  pci_mirqs[PCI_MIRQS_NUM];
static int         pci_index;
static int         pci_func;
static int         pci_card;
static int         pci_bus;
static int         pci_key;
static int         pci_trc_reg = 0;
static int         pci_access_len = 0;
static uint32_t    pci_enable = 0x00000000;

static void        pci_reset_regs(void);

#ifdef ENABLE_PCI_LOG
static const char *
pci_irq_name(uint8_t irq)
{
    static char buf[4][4];
    static int  index = 0;
    char       *dst;

    if (irq != (uint8_t) PCI_IRQ_DISABLED) {
        snprintf(buf[index], sizeof(buf[index]), "%u", irq);
        dst = buf[index];
        index = (index + 1) & 3;
        return dst;
    }

    return "off";
}
#endif

#ifdef ENABLE_PCI_LOG
int pci_do_log = ENABLE_PCI_LOG;

static void
pci_log(const char *fmt, ...)
{
    va_list ap;

    if (pci_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define pci_log(fmt, ...)
#endif

static void
pci_pirq_track(int pirq, uint8_t *irq_state, int set)
{
    uint8_t **src = pci_pirq_src[pirq];
    int       num = pci_pirq_srcs[pirq];
    int       i;

    for (i = 0; (i < num) && (src[i] != irq_state); i++)
        ;
    if (!set) {
        if (i < num)
            src[i] = NULL;
    } else if (i == num) {
        for (i = 0; (i < num) && (src[i] != NULL); i++)
            ;
        if (i == num) {
            src = (uint8_t **) realloc(src, (num + PCI_PIRQ_SRCS) * sizeof(uint8_t *));
            if (src == NULL) {
                fatal("PCI: Out of memory tracking the sources of PIRQ %i\n", pirq);
                return;
            }
            memset(&src[num], 0x00, PCI_PIRQ_SRCS * sizeof(uint8_t *));
            pci_pirq_src[pirq]  = src;
            pci_pirq_srcs[pirq] = num + PCI_PIRQ_SRCS;
        }
        src[i] = irq_state;
    }
}

void
pci_set_irq_routing(int pci_int, int irq)
{
    uint8_t old = pci_irqs[pci_int - 1];
    uint8_t new;

    pci_irqs[pci_int - 1] = irq;
    new                   = pci_irqs[pci_int - 1];
    if (new == old)
        return;

    /* Every source asserted through the PIRQ moves from the old IRQ input to
       the new one, on the same side pci_irq() drove it: where the board
       wires the PIRQ to an I/O APIC input of its own, only the 8259 side
       follows the steering, and the PIRQ's own input stays as it is. */
    int wired = (ioapic_pirq_intin(pci_int - 1) != PCI_APIC_INTIN_INVALID) && !ioapic_pirq_steered_isa();

    for (int i = 0; i < pci_pirq_srcs[pci_int - 1]; i++) {
        uint8_t *irq_state = pci_pirq_src[pci_int - 1][i];

        if (irq_state == NULL)
            continue;
        if (old <= PCI_IRQ_MAX) {
            if (wired)
                picint_steered(1 << old, PIC_IRQ_LEVEL, 0, irq_state);
            else
                picintclevel(1 << old, irq_state);
        }
        if (new <= PCI_IRQ_MAX) {
            if (wired)
                picint_steered(1 << new, PIC_IRQ_LEVEL, 1, irq_state);
            else
                picintlevel(1 << new, irq_state);
        }
    }
}

void
pci_set_irq_level(int pci_int, int level)
{
    pci_irq_level[pci_int - 1] = !!level;
}

static void
pci_apic_set_intin_route_index(uint8_t bus, uint8_t device, uint8_t intpin, uint8_t intin)
{
    if ((device >= PCI_CARDS_NUM) || (intpin >= PCI_INT_PINS_NUM) ||
        (intin >= PCI_APIC_INTIN_NUM))
        return;

#ifdef ENABLE_PCI_LOG
    if ((pci_apic_intin_route[bus][device][intpin] != intin) ||
        !pci_apic_intin_route_log_seen[bus][device][intpin]) {
        pci_log("PCI APIC INTIN route: bus=%u dev=%u INT%c -> INTIN%u\n",
              bus, device, 'A' + intpin, intin);
        pci_apic_intin_route_log_seen[bus][device][intpin] = 1;
    }
#endif

    pci_apic_intin_route[bus][device][intpin] = intin;
}

void
pci_apic_set_intin_route(uint8_t bus, uint8_t device, uint8_t intpin, uint8_t intin)
{
    uint8_t bus_index = pci_bus_number_to_index_mapping[bus];

    if (bus_index == PCI_BUS_INVALID)
        bus_index = bus;

    pci_apic_set_intin_route_index(bus_index, device, intpin, intin);
}

void
pci_apic_clear_intin_routes(void)
{
    memset(pci_apic_intin_route, PCI_APIC_INTIN_INVALID, sizeof(pci_apic_intin_route));
#ifdef ENABLE_PCI_LOG
    memset(pci_apic_intin_route_log_seen, 0, sizeof(pci_apic_intin_route_log_seen));
#endif
}

uint16_t
pci_apic_save_intin_routes(ioapic_pci_intin_route_state_t *routes, uint16_t capacity)
{
    uint16_t count = 0;

    if ((routes == NULL) || (capacity == 0))
        return 0;

    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t device = 0; device < PCI_CARDS_NUM; device++) {
            for (uint8_t intpin = 0; intpin < PCI_INT_PINS_NUM; intpin++) {
                uint8_t intin = pci_apic_intin_route[bus][device][intpin];

                if (intin == PCI_APIC_INTIN_INVALID)
                    continue;

                if (count >= capacity)
                    return count;

                routes[count].bus    = bus;
                routes[count].device = device;
                routes[count].intpin = intpin;
                routes[count].intin  = intin;
                count++;
            }
        }
    }

    return count;
}

void
pci_apic_load_intin_routes(const ioapic_pci_intin_route_state_t *routes, uint16_t count)
{
    pci_apic_clear_intin_routes();

    if (routes == NULL)
        return;

    for (uint16_t i = 0; i < count; i++)
        pci_apic_set_intin_route_index(routes[i].bus, routes[i].device,
                                       routes[i].intpin, routes[i].intin);
}

void
pci_enable_mirq(int mirq)
{
    pci_mirqs[mirq].enabled = 1;
}

void
pci_set_mirq_routing(int mirq, uint8_t irq)
{
    pci_mirqs[mirq].irq_line = irq;
}

uint8_t
pci_get_mirq_level(int mirq)
{
    return pci_mirqs[mirq].irq_level;
}

void
pci_set_mirq_level(int mirq, uint8_t level)
{
    pci_mirqs[mirq].irq_level = level;
}

static int
pci_apic_intin_level_track(uint8_t intin, int level, int set, int old_state)
{
    uint16_t count;
    int      asserted;

    if ((intin >= PCI_APIC_INTIN_NUM) || !level)
        return 0;

    if (!!old_state == !!set)
        return 0;

    count = pci_apic_intin_level_count[intin];
    if (set) {
        if (count != UINT16_MAX)
            count++;
    } else if (count != 0)
        count--;

    pci_apic_intin_level_count[intin] = count;
    asserted = (count != 0);
    if (pci_apic_intin_level_asserted[intin] == asserted)
        return 0;

    pci_apic_intin_level_asserted[intin] = asserted;
    return 1;
}

static int
pci_apic_intin_irq(uint8_t intin, int level, int set, uint8_t *irq_state)
{
    int old_state = (irq_state != NULL) ? !!*irq_state : 0;

    if (intin >= PCI_APIC_INTIN_NUM)
        return 0;

    if (!ioapic_legacy_irq_enabled()) {
        if (irq_state != NULL)
            pci_apic_intin_level_track(intin, level, set, old_state);
        return 0;
    }

    if (!level || (irq_state == NULL)) {
        ioapic_intin_irq(intin, level, set);
        if (level && (irq_state != NULL))
            *irq_state = !!set;
        return 1;
    }

    if (old_state == !!set)
        return 1;

    if (pci_apic_intin_level_track(intin, level, set, old_state))
        ioapic_intin_irq(intin, level, pci_apic_intin_level_asserted[intin]);
    *irq_state = !!set;
    return 1;
}

/* A PCI INTx on the I/O APIC input the MP table gives it, when that is a
   wire of its own (ioapic_pci_intin_own_wire). Both this and the 8259
   side see the line's state before this change: *irq_state is updated by
   picint_common, so this side works on a copy of it. */
static void
pci_apic_direct_intin(uint8_t intin, uint8_t irq_line, int set, uint8_t *irq_state)
{
    if (!ioapic_pci_intin_own_wire(intin, irq_line))
        return;

    if (irq_state != NULL) {
        uint8_t direct_state = *irq_state;

        (void) pci_apic_intin_irq(intin, 1, set, &direct_state);
        /* Steered nowhere, nothing else keeps the line's state. */
        if (irq_line == 0xff)
            *irq_state = direct_state;
    } else
        (void) pci_apic_intin_irq(intin, 1, set, NULL);
}

/* PCI raise IRQ: the first parameter is slot if < PCI_MIRQ_BASE, MIRQ if >= PCI_MIRQ_BASE
                  and < PCI_DIRQ_BASE, and direct IRQ line if >= PCI_DIRQ_BASE (RichardG's
                  hack that may no longer be needed). */
void
pci_irq(uint8_t slot, uint8_t pci_int, int level, int set, uint8_t *irq_state)
{
    uint8_t irq_routing   = 0;
    uint8_t pci_int_index = pci_int - PCI_INTA;
    uint8_t irq_line      = 0;
    uint8_t is_vfio       = 0;
    uint8_t intin;
    uint8_t direct_intin_route = 0;
    uint8_t pirq_wired         = 0;

    /* The fast path out an invalid PCI card. */
    if (slot == PCI_CARD_INVALID)
        return;

    switch (slot) {
        default:
            return;

        case 0x00 ... PCI_CARD_MAX:
            /* PCI card. */
            if (!last_pci_card)
                return;

            if (pci_int_index >= PCI_INT_PINS_NUM)
                return;

            /* An I/O APIC input the MP table gives this INTx: driven at the
               end, once the IRQ it is steered to is known (it may be the
               same wire). */
            intin = pci_apic_intin_route[pci_cards[slot].bus][pci_cards[slot].id][pci_int_index];
            direct_intin_route = (intin != PCI_APIC_INTIN_INVALID);

            if (pci_flags & FLAG_NO_IRQ_STEERING)
                irq_line = pci_cards[slot].read(0, PCI_REG_INT_LINE, 1, pci_cards[slot].priv);
            else {
                irq_routing = pci_cards[slot].irq_routing[pci_int_index];

                switch (irq_routing) {
                    default:
                    case 0x00:
                        /* Steered nowhere: an input of its own is all it reaches. */
                        if (direct_intin_route)
                            pci_apic_direct_intin(intin, 0xff, set, irq_state);
                        return;

                    case 0x01 ... PCI_IRQS_NUM:
                        is_vfio     = pci_cards[slot].type & PCI_CARD_VFIO;
                        irq_routing = (irq_routing - PCI_INTA) & PCI_IRQ_MAX;

                        /* A PIRQ line the board wires to an I/O APIC input
                           reaches it there, whatever it is steered to. */
                        if (ioapic_pirq_intin(irq_routing) != PCI_APIC_INTIN_INVALID) {
                            intin              = ioapic_pirq_intin(irq_routing);
                            direct_intin_route = 1;
                            pirq_wired         = !ioapic_pirq_steered_isa();
                        }

                        irq_line = pci_irqs[irq_routing];
                        /* Ignore what was provided to us as a parameter and override it with whatever
                           the chipset is set to. */
                        level    = !!pci_irq_level[irq_routing];
                        if (level && is_vfio)
                            level--;
                        if (irq_state != NULL)
                            pci_pirq_track(irq_routing, irq_state, set && level);
                        break;

                    /* Sometimes, PCI devices are mapped to direct IRQ's. */
                    case (PCI_DIRQ_BASE | 0x00) ... (PCI_DIRQ_BASE | PCI_DIRQ_MAX):
                        /* Direct IRQ line, always edge-triggered. */
                        irq_line = irq_routing & PCI_DIRQ_MAX;
                        break;
                }
            }
#ifdef ENABLE_PCI_LOG
            if (!pci_irq_route_log_seen[pci_cards[slot].bus][pci_cards[slot].id][pci_int_index]) {
                pci_log("PCI IRQ route first: slot=%u bus=%u dev=%u INT%c direct=%s INTIN=%s PIRQ=%02X irq=%s level=%u set=%u\n",
                      slot, pci_cards[slot].bus, pci_cards[slot].id,
                      'A' + pci_int_index, direct_intin_route ? "hit" : "miss",
                      direct_intin_route ? pci_irq_name(intin) : "none",
                      pci_cards[slot].irq_routing[pci_int_index],
                      pci_irq_name(irq_line), level, !!set);
                pci_irq_route_log_seen[pci_cards[slot].bus][pci_cards[slot].id][pci_int_index] = 1;
            }
#endif
            break;
        case (PCI_IIRQ_BASE | 0x00) ... (PCI_IIRQ_BASE | PCI_IIRQS_NUM):
            /* PCI internal routing. */
            if (slot > 0x00) {
                slot = (slot - 1) & PCI_INT_PINS_MAX;

                /* A function inside the south bridge on one of its own
                   PIRQs (the PIIX's UHCI on PIRQD) is on that PIRQ's wire,
                   so it reaches the PIRQ's own I/O APIC input the same way
                   a card on it does. */
                if (ioapic_pirq_intin(slot) != PCI_APIC_INTIN_INVALID) {
                    intin              = ioapic_pirq_intin(slot);
                    direct_intin_route = 1;
                    pirq_wired         = !ioapic_pirq_steered_isa();
                }

                irq_line    = pci_irqs[slot];

                /* Ignore what was provided to us as a parameter and override it with whatever
                   the chipset is set to. */
                level       = !!pci_irq_level[slot];
                if (irq_state != NULL)
                    pci_pirq_track(slot, irq_state, set && level);
            } else {
                irq_line    = 0xff;
                level       = 0;
            }
            break;
        case (PCI_MIRQ_BASE | 0x00) ... (PCI_MIRQ_BASE | PCI_MIRQ_MAX):
            /* MIRQ */
            slot &= PCI_MIRQ_MAX;

            if (!pci_mirqs[slot].enabled)
                return;

            irq_line = pci_mirqs[slot].irq_line;
            break;
        case (PCI_DIRQ_BASE | 0x00) ... (PCI_DIRQ_BASE | PCI_DIRQ_MAX):
            /* Direct IRQ line (RichardG's ACPI workaround, may no longer be needed). */
            irq_line = slot & PCI_IRQ_MAX;
            break;
    }

    if (irq_line > PCI_IRQ_MAX) {
        /* Steered to no IRQ (the router's PIRQ off): an input of its own
           is still wired to the device. */
        if (direct_intin_route)
            pci_apic_direct_intin(intin, 0xff, set, irq_state);
        return;
    }

    /* A steered PIRQ the board wires to the I/O APIC drives its own input
       and the 8259's, and not the I/O APIC input of the IRQ it is steered
       to (picint_steered); which of the two the operating system listens
       to is its choice, made in the redirection table and the 8259 masks,
       not ours. Where the I/O APIC's inputs are the IRQ lines themselves
       (the ESC, or one inside the south bridge, ioapic_pirq_steered_isa),
       or the board does not say how it is wired, the 8259 side mirrors it
       there as well. */
    if (direct_intin_route)
        pci_apic_direct_intin(intin, irq_line, set, irq_state);

#ifdef USE_VFIO
    /* VFIO is an edge to the 8259 (see above), which keeps no state for it, and
       which the I/O APIC input of the IRQ would see as a pulse. Track the level
       here, and hold that input like the level it is, as VFIO only finds out
       whether the device is still asserting when the I/O APIC asks on EOI. */
    if (is_vfio && (irq_state != NULL)) {
        picint_steered(1 << irq_line, level, set, irq_state);
        if (pirq_wired)
            *irq_state = !!set;
        else
            picint_ioapic_level(1 << irq_line, set, irq_state);
        return;
    }
#endif

    if (pirq_wired)
        picint_steered(1 << irq_line, level, set, irq_state);
    else
        picint_common(1 << irq_line, level, set, irq_state);
}

uint8_t
pci_get_int(uint8_t slot, uint8_t pci_int)
{
    return pci_cards[slot].irq_routing[pci_int - PCI_INTA];
}

/* Get the IRQ line a PCI card's interrupt pin currently reaches, or 0xff if none.
   This follows the PCI card path of pci_irq(). */
uint8_t
pci_get_irq_line(uint8_t slot, uint8_t pci_int)
{
    uint8_t irq_routing;
    uint8_t irq_line;

    if ((slot > PCI_CARD_MAX) || !last_pci_card || (pci_int < PCI_INTA) || (pci_int > PCI_INTD))
        return 0xff;

    if (pci_flags & FLAG_NO_IRQ_STEERING)
        irq_line = pci_cards[slot].read(0, 0x3c, 1, pci_cards[slot].priv);
    else {
        irq_routing = pci_cards[slot].irq_routing[pci_int - PCI_INTA];

        switch (irq_routing) {
            default:
                return 0xff;

            case 0x01 ... PCI_IRQS_NUM:
                irq_line = pci_irqs[(irq_routing - PCI_INTA) & PCI_IRQ_MAX];
                break;

            case (PCI_DIRQ_BASE | 0x00) ... (PCI_DIRQ_BASE | PCI_DIRQ_MAX):
                irq_line = slot & PCI_IRQ_MAX;
                break;
        }
    }

    return (irq_line > PCI_IRQ_MAX) ? 0xff : irq_line;
}

/* Get the I/O APIC inputs a PCI card's interrupt pin currently reaches, as a mask,
   or 0 if none. This follows the PCI card path of pci_irq(). */
uint32_t
pci_get_irq_intins(uint8_t slot, uint8_t pci_int)
{
    uint8_t  irq_routing;
    uint8_t  irq_line   = 0xff;
    uint8_t  pirq_wired = 0;
    uint8_t  intin;
    uint32_t ret = 0;

    if ((slot > PCI_CARD_MAX) || !last_pci_card || (pci_int < PCI_INTA) || (pci_int > PCI_INTD) ||
        !ioapic_legacy_irq_enabled())
        return 0;

    intin = pci_apic_intin_route[pci_cards[slot].bus][pci_cards[slot].id][pci_int - PCI_INTA];

    if (pci_flags & FLAG_NO_IRQ_STEERING)
        irq_line = pci_cards[slot].read(0, PCI_REG_INT_LINE, 1, pci_cards[slot].priv);
    else {
        irq_routing = pci_cards[slot].irq_routing[pci_int - PCI_INTA];

        switch (irq_routing) {
            default:
                break;

            case 0x01 ... PCI_IRQS_NUM:
                irq_routing = (irq_routing - PCI_INTA) & PCI_IRQ_MAX;
                if (ioapic_pirq_intin(irq_routing) != PCI_APIC_INTIN_INVALID) {
                    intin      = ioapic_pirq_intin(irq_routing);
                    pirq_wired = !ioapic_pirq_steered_isa();
                }
                irq_line = pci_irqs[irq_routing];
                break;

            case (PCI_DIRQ_BASE | 0x00) ... (PCI_DIRQ_BASE | PCI_DIRQ_MAX):
                irq_line = irq_routing & PCI_DIRQ_MAX;
                break;
        }
    }

    if (irq_line > PCI_IRQ_MAX)
        irq_line = 0xff;

    /* An input of its own, and the input of the IRQ the 8259 side drives. */
    if ((intin < PCI_APIC_INTIN_NUM) && ioapic_pci_intin_own_wire(intin, irq_line))
        ret |= 1u << intin;
    if ((irq_line != 0xff) && !pirq_wired) {
        intin = ioapic_legacy_irq_intin((irq_line == 2) ? 9 : irq_line);
        if (intin < PCI_APIC_INTIN_NUM)
            ret |= 1u << intin;
    }

    return ret;
}

static void
pci_clear_slot(int card)
{
    pci_card_to_slot_mapping[pci_cards[card].bus][pci_cards[card].id] = PCI_CARD_INVALID;

    pci_cards[card].id   = 0xff;
    pci_cards[card].type = 0xff;

    for (uint8_t i = 0; i < 4; i++)
        pci_cards[card].irq_routing[i] = 0;

    pci_cards[card].read  = NULL;
    pci_cards[card].write = NULL;
    pci_cards[card].priv  = NULL;
}

/* Relocate a PCI device to a new slot, required for the configurable
   IDSEL's of ALi M1543(c). */
void
pci_relocate_slot(int type, int new_slot)
{
    int     card = -1;
    int     old_slot;

    if ((new_slot < 0) || (new_slot > 31))
        return;

    for (uint8_t i = 0; i < PCI_CARDS_NUM; i++) {
        if ((pci_cards[i].bus == 0) && (pci_cards[i].type == type)) {
            card = i;
            break;
        }
    }

    if (card == -1)
        return;

    old_slot                              = pci_cards[card].id;
    pci_cards[card].id                    = new_slot;

    if (pci_card_to_slot_mapping[0][old_slot] == card)
        pci_card_to_slot_mapping[0][old_slot] = PCI_CARD_INVALID;

    if (pci_card_to_slot_mapping[0][new_slot] == PCI_CARD_INVALID)
        pci_card_to_slot_mapping[0][new_slot] = card;
}

/* Write PCI enable/disable key, split for the ALi M1435. */
void
pci_key_write(uint8_t val)
{
    pci_key = val & 0xf0;

    if (pci_key)
        pci_flags |= FLAG_CONFIG_IO_ON;
    else
        pci_flags &= ~FLAG_CONFIG_IO_ON;
}

static void
pci_io_handlers(int set)
{
    io_handler(set, 0x0cf8, 4, pci_read, pci_readw, pci_readl, pci_write, pci_writew, pci_writel, NULL);

    if (pci_flags & FLAG_MECHANISM_1)
        io_handler(set, 0x0cfc, 4, pci_read, pci_readw, pci_readl, pci_write, pci_writew, pci_writel, NULL);

    if (pci_flags & FLAG_MECHANISM_2) {
        if (set && pci_key)
            pci_flags |= FLAG_CONFIG_IO_ON;
        else
            pci_flags &= ~FLAG_CONFIG_IO_ON;
    }
}

/* Set PMC (ie. change PCI configuration mechanism), 0 = #2, 1 = #1. */
void
pci_set_pmc(uint8_t pmc)
{
    pci_log("pci_set_pmc(%02X)\n", pmc);

    pci_io_handlers(0);

    pci_flags &= ~FLAG_MECHANISM_MASK;
    pci_flags |= (FLAG_MECHANISM_1 + !(pmc & 0x01));

    pci_io_handlers(1);

    pci_pmc = (pmc & 0x01);
}

static void
pci_reg_write(uint16_t port, uint8_t val)
{
    uint8_t slot = 0;

    if (port >= 0xc000) {
        pci_card  = (port >> 8) & 0xf;
        pci_index = port & 0xfc;
    }

    slot = pci_card_to_slot_mapping[pci_bus_number_to_index_mapping[pci_bus]][pci_card];
    if (slot != PCI_CARD_INVALID) {
        if (pci_cards[slot].write)
            pci_cards[slot].write(pci_func, pci_index | (port & 0x03), pci_access_len, val, pci_cards[slot].priv);
    }
    pci_log("PCI: [WB] Mechanism #%i, slot %02X, %s card %02X:%02X, function %02X, index %02X, length %i = %02X\n",
            (port >= 0xc000) ? 2 : 1, slot,
            (slot == PCI_CARD_INVALID) ? "non-existent" : (pci_cards[slot].write ? "used" : "unused"),
            pci_card, pci_bus, pci_func, pci_index | (port & 0x03), pci_access_len, val);
}

static void
pci_reset_regs(void)
{
    pci_index = pci_card = pci_func = pci_bus = pci_key = 0;
    pci_enable = 0x00000000;

    pci_flags &= ~(FLAG_CONFIG_IO_ON | FLAG_CONFIG_M1_IO_ON);

    pci_access_len = 1;
}

void
pci_pic_reset(void)
{
    pic_reset();
    pic_set_pci_flag(last_pci_card > 0);
}

static void
pci_reset_hard(void)
{
    pci_reset_regs();

    for (uint8_t i = 0; i < PCI_IRQS_NUM; i++) {
        if (pci_irq_hold[i]) {
            pci_irq_hold[i] = 0;

            picintc(1 << i);
        }
    }

    /* The PIC drops its sources on reset, so the PIRQ source lists are
       emptied too. */
    for (uint8_t i = 0; i < PCI_IRQS_NUM; i++) {
        if (pci_pirq_src[i] != NULL)
            memset(pci_pirq_src[i], 0x00, pci_pirq_srcs[i] * sizeof(uint8_t *));
    }

    memset(pci_apic_intin_level_count, 0, sizeof(pci_apic_intin_level_count));
    memset(pci_apic_intin_level_asserted, 0, sizeof(pci_apic_intin_level_asserted));
#ifdef ENABLE_PCI_LOG
    memset(pci_irq_route_log_seen, 0, sizeof(pci_irq_route_log_seen));
#endif

    pci_pic_reset();
}

void
pci_reset(void)
{
    if (pci_flags & FLAG_MECHANISM_SWITCH) {
        pci_log("pci_reset(): Switchable configuration mechanism\n");
        pci_set_pmc(0x00);
    }

    pci_reset_hard();
}

static void
pci_trc_reset(uint8_t val)
{
    if (val & 2) {
        dma_reset();
        dma_set_at(1);

        device_reset_all(DEVICE_ALL);

        cpu_alt_reset = 0;

        pci_reset();

        mem_a20_alt = 0;
        mem_a20_recalc();

        flushmmucache();

#ifdef USE_DYNAREC
        if (cpu_use_dynarec)
            cpu_init = 1;
        else
            resetx86();
#else
        resetx86();
#endif
    } else {
        /* Soft reset: INIT# only. Chipset state and SMBASE are kept. */
        softresetx86();
    }
}

/* A chipset's own system-wide reset: what a hard reset through CF9h does. */
void
pci_system_reset(void)
{
    pci_trc_reset(0x02);
}

void
pci_write(uint16_t port, uint8_t val, UNUSED(void *priv))
{
    pci_log("PCI: [WB] Mechanism #%i port %04X = %02X\n", ((port >= 0xcfc) && (port <= 0xcff)) ? 1 : 2, port, val);

    switch (port) {
        case 0xcf8:
            if (pci_flags & FLAG_MECHANISM_2) {
                pci_func = (val >> 1) & 7;
                pci_key_write(val);

                pci_log("PCI: Mechanism #2 CF8: %sllocating ports %04X-%04X...\n", (pci_flags & FLAG_CONFIG_IO_ON) ? "A" : "Dea",
                        pci_base, pci_base + pci_size - 1);
            }
            break;
        case 0xcf9:
            if (pci_flags & FLAG_TRC_CONTROLS_CPURST)
                cpu_cpurst_on_sr = !(val & 0x10);

            if (!(pci_trc_reg & 4) && (val & 4))
                pci_trc_reset(val);

            pci_trc_reg = val & 0xfd;

            if (val & 2)
                pci_trc_reg &= 0xfb;
            break;
        case 0xcfa:
            if (pci_flags & FLAG_MECHANISM_2)
                pci_bus = val;
            break;
        case 0xcfb:
            if (pci_flags & FLAG_MECHANISM_SWITCH)
                pci_set_pmc(val);
            break;

        case 0xcfc:
        case 0xcfd:
        case 0xcfe:
        case 0xcff:
            if ((pci_flags & FLAG_MECHANISM_1) && (pci_flags & FLAG_CONFIG_M1_IO_ON))
                pci_reg_write(port, val);
           break;

        case 0xc000 ... 0xc0ff:
            if ((pci_flags & FLAG_MECHANISM_2) && (pci_flags & (FLAG_CONFIG_IO_ON | FLAG_CONFIG_DEV0_IO_ON)))
                pci_reg_write(port, val);
            break;

        case 0xc100 ... 0xcfff:
            if ((pci_flags & FLAG_MECHANISM_2) && (pci_flags & FLAG_CONFIG_IO_ON))
                pci_reg_write(port, val);
            break;

        default:
            break;
    }
}

void
pci_writew(uint16_t port, uint16_t val, UNUSED(void *priv))
{
    if (port & 0x0001) {
        /* Non-aligned access, split into two byte accesses. */
        if (pci_access_len == 1)
            pci_access_len = 2;
        pci_write(port, val & 0xff, priv);
        pci_write(port + 1, val >> 8, priv);
        if (pci_access_len == 2)
            pci_access_len = 1;
    } else {
        /* Aligned access, still split because we cheat. */
        switch (port) {
            case 0xcfc:
            case 0xcfe:
            case 0xc000 ... 0xcffe:
                if (pci_access_len == 1)
                    pci_access_len = 2;
                pci_write(port, val & 0xff, priv);
                pci_write(port + 1, val >> 8, priv);
                if (pci_access_len == 2)
                    pci_access_len = 1;
                break;

            default:
                break;
        }
    }
}

void
pci_writel(uint16_t port, uint32_t val, UNUSED(void *priv))
{
    if (port & 0x0003) {
        /* Non-aligned access, split into two word accesses. */
        pci_access_len = 4;
        pci_writew(port, val & 0xffff, priv);
        pci_writew(port + 2, val >> 16, priv);
        pci_access_len = 1;
    } else {
        /* Aligned access. */
        switch (port) {
            case 0xcf8:
                /* No split here, actual 32-bit access. */
                if (pci_flags & FLAG_MECHANISM_1) {
                    pci_log("PCI: [WL] Mechanism #1 port 0CF8 = %08X\n", val);

                    pci_index  = val & 0xfc;
                    pci_func   = (val >> 8) & 7;
                    pci_card   = (val >> 11) & 31;
                    pci_bus    = (val >> 16) & 0xff;
                    pci_enable = (val & PCI_ENABLED);

                    if (pci_enable)
                        pci_flags |= FLAG_CONFIG_M1_IO_ON;
                    else
                        pci_flags &= ~FLAG_CONFIG_M1_IO_ON;
                    break;
                }
                break;
            case 0xcfc:
            case 0xc000 ... 0xcffc:
                /* Still split because we cheat. */
                pci_access_len = 4;
                pci_writew(port, val & 0xffff, priv);
                pci_writew(port + 2, val >> 16, priv);
                pci_access_len = 1;
                break;

            default:
                break;
        }
    }
}

static uint8_t
pci_reg_read(uint16_t port)
{
    uint8_t slot = 0;
    uint8_t ret  = 0xff;

    if (port >= 0xc000) {
        pci_card  = (port >> 8) & 0xf;
        pci_index = port & 0xfc;
    }

    slot = pci_card_to_slot_mapping[pci_bus_number_to_index_mapping[pci_bus]][pci_card];
    if (slot != PCI_CARD_INVALID) {
        if (pci_cards[slot].read)
            ret = pci_cards[slot].read(pci_func, pci_index | (port & 0x03), pci_access_len, pci_cards[slot].priv);
    }
    pci_log("PCI: [RB] Mechanism #%i, slot %02X, %s card %02X:%02X, function %02X, index %02X, length %i = %02X\n",
            (port >= 0xc000) ? 2 : 1, slot,
            (slot == PCI_CARD_INVALID) ? "non-existent" : (pci_cards[slot].read ? "used" : "unused"),
            pci_card, pci_bus, pci_func, pci_index | (port & 0x03), pci_access_len, ret);

    return ret;
}

uint8_t
pci_read(uint16_t port, UNUSED(void *priv))
{
    uint8_t ret  = 0xff;

    switch (port) {
        case 0xcf8:
            if (pci_flags & FLAG_MECHANISM_2)
                ret = pci_key | (pci_func << 1);
            break;
        case 0xcf9:
            ret = pci_trc_reg & 0xfb;
            break;
        case 0xcfa:
            if (pci_flags & FLAG_MECHANISM_2)
                ret = pci_bus;
            break;
       case 0xcfb:
            if (pci_flags & FLAG_MECHANISM_SWITCH)
                ret = pci_pmc;
            break;

        case 0xcfc:
        case 0xcfd:
        case 0xcfe:
        case 0xcff:
            if ((pci_flags & FLAG_MECHANISM_1) && (pci_flags & FLAG_CONFIG_M1_IO_ON))
                ret = pci_reg_read(port);
            break;

        case 0xc000 ... 0xc0ff:
            if ((pci_flags & FLAG_MECHANISM_2) && (pci_flags & (FLAG_CONFIG_IO_ON | FLAG_CONFIG_DEV0_IO_ON)))
                ret = pci_reg_read(port);
            break;

        case 0xc100 ... 0xcfff:
            if ((pci_flags & FLAG_MECHANISM_2) && (pci_flags & FLAG_CONFIG_IO_ON))
                ret = pci_reg_read(port);
            break;

        default:
            break;
    }

    pci_log("PCI: [RB] Mechanism #%i port %04X = %02X\n", ((port >= 0xcfc) && (port <= 0xcff)) ? 1 : 2, port, ret);

    return ret;
}

uint16_t
pci_readw(uint16_t port, UNUSED(void *priv))
{
    uint16_t ret  = 0xffff;

    if (port & 0x0001) {
        /* Non-aligned access, split into two byte accesses. */
        ret = pci_read(port, priv);
        ret |= ((uint16_t) pci_read(port + 1, priv)) << 8;
    } else {
        /* Aligned access, still split because we cheat. */
        switch (port) {
            case 0xcfc:
            case 0xcfe:
            case 0xc000 ... 0xcffe:
                if (pci_access_len == 1)
                    pci_access_len = 2;
                ret = pci_read(port, priv);
                ret |= ((uint16_t) pci_read(port + 1, priv)) << 8;
                if (pci_access_len == 2)
                    pci_access_len = 1;
                break;

            default:
                break;
        }
    }

    return ret;
}

uint32_t
pci_readl(uint16_t port, UNUSED(void *priv))
{
    uint32_t ret  = 0xffffffff;

    if (port & 0x0003) {
        /* Non-aligned access, split into two word accesses. */
        pci_access_len = 4;
        ret = pci_readw(port, priv);
        ret |= ((uint32_t) pci_readw(port + 2, priv)) << 16;
        pci_access_len = 1;
    } else {
        /* Aligned access. */
        switch (port) {
            case 0xcf8:
                /* No split here, actual 32-bit access. */
                if (pci_flags & FLAG_MECHANISM_1) {
                    ret = pci_index | (pci_func << 8) | (pci_card << 11) | (pci_bus << 16);
                    if (pci_flags & FLAG_CONFIG_M1_IO_ON)
                        ret |= PCI_ENABLED;

                    pci_log("PCI: [RL] Mechanism #1 port 0CF8 = %08X\n", ret);

                    return ret;
                }
                break;
            case 0xcfc:
            case 0xc000 ... 0xcffc:
                /* Still split because we cheat. */
                pci_access_len = 4;
                ret = pci_readw(port, priv);
                ret |= ((uint32_t) pci_readw(port + 2, priv)) << 16;
                pci_access_len = 1;
                break;
        }
    }

    return ret;
}

static uint8_t
pci_direct_slot(uint8_t bus, uint8_t dev)
{
    if (dev >= PCI_CARDS_NUM)
        return PCI_CARD_INVALID;
    return pci_card_to_slot_mapping[pci_bus_number_to_index_mapping[bus]][dev];
}

/* Configuration space reads and writes straight to a function, as a
   configuration cycle of len bytes (1, 2 or 4) would reach it, without the
   configuration mechanism and so without disturbing the guest's 0CF8. For
   debuggers and the automation socket. pci_config_read() returns 0 when no
   card sits at bus:dev, leaving vals at FF. */
int
pci_config_read(uint8_t bus, uint8_t dev, uint8_t func, uint8_t reg, int len, uint8_t *vals)
{
    uint8_t slot = pci_direct_slot(bus, dev);

    memset(vals, 0xff, len);
    if ((slot == PCI_CARD_INVALID) || !pci_cards[slot].read)
        return 0;
    for (int i = 0; i < len; i++)
        vals[i] = pci_cards[slot].read(func, (reg + i) & 0xff, len, pci_cards[slot].priv);
    return 1;
}

int
pci_config_write(uint8_t bus, uint8_t dev, uint8_t func, uint8_t reg, int len, const uint8_t *vals)
{
    uint8_t slot = pci_direct_slot(bus, dev);

    if ((slot == PCI_CARD_INVALID) || !pci_cards[slot].write)
        return 0;
    for (int i = 0; i < len; i++)
        pci_cards[slot].write(func, (reg + i) & 0xff, len, vals[i], pci_cards[slot].priv);
    return 1;
}

uint8_t
pci_register_bus(void)
{
    return last_pci_bus++;
}

void
pci_remap_bus(uint8_t bus_index, uint8_t bus_number)
{
    uint8_t i = 1;
    do {
        if (pci_bus_number_to_index_mapping[i] == bus_index)
            pci_bus_number_to_index_mapping[i] = PCI_BUS_INVALID;
    } while (i++ < 0xff);

    if ((bus_number > 0) && (bus_number < 0xff))
        pci_bus_number_to_index_mapping[bus_number] = bus_index;
}

void
pci_register_bus_slot(int bus, int card, int type, int inta, int intb, int intc, int intd)
{
    pci_card_t *dev = &pci_cards[last_pci_card];

    dev->bus                            = bus;
    dev->id                             = card;
    dev->type                           = type;
    dev->irq_routing[0]                 = inta;
    dev->irq_routing[1]                 = intb;
    dev->irq_routing[2]                 = intc;
    dev->irq_routing[3]                 = intd;
    dev->read                           = NULL;
    dev->write                          = NULL;
    dev->priv                           = NULL;

    pci_card_to_slot_mapping[bus][card] = last_pci_card;
    dev->slot_number = (type == PCI_CARD_NORMAL) ? ++last_slot_number : 0;
    pci_log("pci_register_slot(): pci_cards[%i].bus = %02X; .id = %02X\n", last_pci_card, bus, card);

    if (type == PCI_CARD_NORMAL) {
        last_normal_pci_card++;
        /* This is needed to know at what position to add the bridge. */
        last_normal_pci_card_id = last_pci_card;
    }

    last_pci_card++;
}

/* Register one more slot on the bus a slot of the given type already
   sits on, as the next device number, with the bus's INTA-D rotated by
   one as a bridge does for its downstream devices. For a card that
   presents two IDSELs on one connector (the Rage Fury MAXX: two chips
   as AGP-bus devices 0 and 1). 1 on success, 0 when no such slot exists
   or the table is full. */
int
pci_register_sibling_slot(int type)
{
    for (uint8_t i = 0; i < last_pci_card; i++) {
        const pci_card_t *dev = &pci_cards[i];

        if ((dev->type != type) || (last_pci_card >= PCI_CARDS_NUM)
            || (dev->id + 1 >= PCI_CARDS_NUM)
            || (pci_card_to_slot_mapping[dev->bus][dev->id + 1] != PCI_CARD_INVALID))
            continue;
        pci_register_bus_slot(dev->bus, dev->id + 1, type,
                              dev->irq_routing[1], dev->irq_routing[2],
                              dev->irq_routing[3], dev->irq_routing[0]);
        return 1;
    }

    return 0;
}

static uint8_t
pci_find_slot(uint8_t add_type, uint8_t ignore_slot)
{
    const pci_card_t *dev;
    /* Is the device being added with a strict slot type matching requirement? */
    uint8_t           strict = (add_type & PCI_ADD_STRICT);
    /* The actual type of the device being added, with the strip flag, if any,
       masked. */
    uint8_t           masked_add_type = (add_type & PCI_ADD_MASK);
    /* Is the device being added normal, ie. without the possibility of ever
       being used as an on-board device? */
    uint8_t           normal_add_type = (masked_add_type >= PCI_CARD_NORMAL);
    uint8_t           match;
    uint8_t           normal;
    uint8_t           empty;
    uint8_t           process;
    uint8_t           ret = PCI_CARD_INVALID;

    /* Iterate i until we have either exhausted all the slot or the value of
       ret has changed to something other than PCI_CARD_INVALID. */
    for (uint8_t i = 0; (ret == PCI_CARD_INVALID) && (i < last_pci_card); i++) {
        dev = &pci_cards[i];

        /* Is the slot we are looking at of the exact same type as the device being
           added? */
        match = (dev->type == masked_add_type);
        /* Is the slot we are looking at a normal slot (ie. not an on-board chip)? */
        normal = (dev->type == PCI_CARD_NORMAL);
        /* Is the slot we are looking at empty? */
        empty = !dev->read && !dev->write;
        /* Should we process this slot, ie. were we told to ignore it, if any at all? */
        process = (ignore_slot == PCI_IGNORE_NO_SLOT) || (i != ignore_slot);

        /* This condition is now refactored and made to be easily human-readable. */
        if (empty && process && (match || (!strict && normal && normal_add_type)))
            ret = i;
    }

    return ret;
}

/* Note where an add-in card's slot is remembered: in the config section of
   the device instance adding it, as pci_slot (pci_slot_2, ... for a further
   card the same instance adds), and read the slot asked for. */
static void
pci_pin_prepare(pci_card_desc_t *dev)
{
    const char *section = device_context_get_name();
    int         nth     = 0;
    int         req;

    dev->pin_section = NULL;
    dev->pin_request = 0;
    dev->pinned      = 0;

    if (section == NULL)
        return;

    for (uint8_t i = 0; i < next_pci_card; i++) {
        if ((pci_card_descs[i].pin_section != NULL) && !strcmp(pci_card_descs[i].pin_section, section))
            nth++;
    }

    dev->pin_section = strdup(section);
    if (dev->pin_section == NULL)
        return;

    if (nth > 0)
        snprintf(dev->pin_key, sizeof(dev->pin_key), "pci_slot_%i", nth + 1);
    else
        snprintf(dev->pin_key, sizeof(dev->pin_key), "pci_slot");

    req              = config_get_int(dev->pin_section, dev->pin_key, 0);
    dev->pin_request = ((req > 0) && (req < 256)) ? (uint8_t) req : 0;
}

/* Place the add-in cards that remember a slot, before any card goes
   first-fit. The slot a bridge will take when the cards overflow is kept
   free for it.

   Pinning only changes the order the slots are given out, not how many
   cards fit: a card whose slot does not exist, is taken or is kept for the
   bridge goes first-fit, and is dropped only where it would be without
   pinning. A dropped card keeps the slot it remembers.

   The slots behind a bridge go on with the machine's slot numbering, and
   they do not exist yet here, so a pin to one of them is never honoured:
   those cards go first-fit behind the bridge, in the order they were added.
   On a machine change the numbers stay as they are: cards in 1, 2, 3 and
   5, 6 behind a bridge in slot 4 keep 1, 2, 3, 5, 6 on a machine with 8
   slots, with slot 4 left empty. tests/pci/pci_slot_pin_machine_test.c
   checks these cases. */
static void
pci_pin_place(void)
{
    pci_pin_slot_t slots[PCI_CARDS_NUM];
    uint8_t        requests[PCI_CARDS_NUM];
    int            out[PCI_CARDS_NUM];
    int            bridge = (normal_pci_cards > last_normal_pci_card) && !(pci_flags & FLAG_NO_BRIDGES);

    for (uint8_t i = 0; i < last_pci_card; i++) {
        const pci_card_t *card = &pci_cards[i];

        slots[i].number = card->slot_number;
        slots[i].usable = (card->type == PCI_CARD_NORMAL) && !card->read && !card->write && !(bridge && (i == last_normal_pci_card_id));
    }

    for (uint8_t i = 0; i < next_pci_card; i++)
        requests[i] = pci_card_descs[i].pin_request;

    /* A pinned card can take a slot before the cards that come ahead of it,
       so first-fit could reach the bridge's slot before the bridge does. */
    pci_bridge_slot_held = bridge ? last_normal_pci_card_id : PCI_IGNORE_NO_SLOT;

    pci_pin_assign(slots, last_pci_card, requests, next_pci_card, out);

    for (uint8_t i = 0; i < next_pci_card; i++) {
        pci_card_desc_t *dev = &pci_card_descs[i];
        pci_card_t      *card;

        if (out[i] < 0)
            continue;

        card        = &pci_cards[out[i]];
        card->read  = dev->read;
        card->write = dev->write;
        card->priv  = dev->priv;
        card->type |= (dev->type & PCI_CARD_VFIO);

        *(dev->slot) = (uint8_t) out[i];
        dev->pinned  = 1;
        pci_log("pci_pin_place(): %s pinned to slot %i\n", dev->pin_section, dev->pin_request);
    }
}

/* Remember the slot each add-in card ended up in, so that it stays there
   when other cards come and go. */
static void
pci_pin_save(void)
{
    for (uint8_t i = 0; i < next_pci_card; i++) {
        const pci_card_desc_t *dev = &pci_card_descs[i];
        uint8_t                s;

        if (dev->pin_section == NULL)
            continue;

        s = *(dev->slot);
        if ((s == PCI_CARD_INVALID) || (s >= last_pci_card) || (pci_cards[s].slot_number == 0))
            continue;

        if (pci_cards[s].slot_number != dev->pin_request) {
            if (dev->pin_request != 0)
                pci_log("pci_pin_save(): %s asked for slot %i, got slot %i\n",
                        dev->pin_section, dev->pin_request, pci_cards[s].slot_number);
            config_set_int(dev->pin_section, (char *) dev->pin_key, pci_cards[s].slot_number);
            pci_pins_changed = 1;
        }
    }
}

static void
pci_pin_free(void)
{
    for (uint8_t i = 0; i < PCI_CARDS_NUM; i++) {
        free(pci_card_descs[i].pin_section);
        pci_card_descs[i].pin_section = NULL;
        pci_card_descs[i].pin_request = 0;
        pci_card_descs[i].pinned      = 0;
    }
}

int
pci_slot_pins_changed(void)
{
    int ret = pci_pins_changed;

    pci_pins_changed = 0;

    return ret;
}

/* Add a PCI card. */
void
pci_add_card(uint8_t add_type, uint8_t (*read)(int func, int addr, int len, void *priv),
             void (*write)(int func, int addr, int len, uint8_t val, void *priv), void *priv, uint8_t *slot)
{
    pci_card_desc_t *dev;

    pci_log("pci_add_card(): PCI card #%02i: type = %i\n", next_pci_card, add_type);

    if (next_pci_card < PCI_CARDS_NUM) {
        dev = &pci_card_descs[next_pci_card];

        dev->type  = add_type | PCI_ADD_STRICT;
        dev->read  = read;
        dev->write = write;
        dev->priv  = priv;
        dev->slot  = slot;

        *(dev->slot) = PCI_CARD_INVALID;

        if (add_type == PCI_ADD_NORMAL)
            pci_pin_prepare(dev);
        else {
            dev->pin_section = NULL;
            dev->pin_request = 0;
            dev->pinned      = 0;
        }

        next_pci_card++;
        if (add_type == PCI_ADD_NORMAL)
            normal_pci_cards++;
    }
}

static void
pci_clear_card(UNUSED(int pci_card))
{
    pci_card_desc_t *dev;

    if (next_pci_card < PCI_CARDS_NUM) {
        dev = &pci_card_descs[next_pci_card];

        memset(dev, 0x00, sizeof(pci_card_desc_t));
    }
}

static uint8_t
pci_register_card(int pci_card)
{
    pci_card_desc_t *dev;
    pci_card_t *card;
    uint8_t     i;
    uint8_t     ret = PCI_CARD_INVALID;

    if (pci_card < PCI_CARDS_NUM) {
        dev = &pci_card_descs[pci_card];

        if (last_pci_card) {
            /* First, find the next available slot. */
            i = pci_find_slot(dev->type, pci_bridge_slot_held);

            if (i != PCI_CARD_INVALID) {
                card = &pci_cards[i];
                card->read  = dev->read;
                card->write = dev->write;
                card->priv  = dev->priv;
                card->type |= (dev->type & PCI_CARD_VFIO);

                *(dev->slot) = i;

                ret = i;
            } else if ((dev->type & PCI_ADD_MASK) == PCI_CARD_NORMAL) {
                /* A card the user selected has nowhere to go: keep its name for
                   the single report shown after the whole registration pass. */
                const char *name = device_get_name_from_priv(dev->priv);

                pci_log("pci_register_card(): no free slot for %s, dropping it\n",
                        name ? name : "a PCI card");
                if (pci_dropped_num < PCI_CARDS_NUM)
                    pci_dropped_cards[pci_dropped_num++] = name ? name : "a selected card";
            }
        }

        pci_clear_card(pci_card);
    }

    return ret;
}

int
pci_get_nr_slots(void)
{
    return last_pci_card;
}

uint8_t
pci_get_slot_number(int index)
{
    if ((index < 0) || (index >= last_pci_card))
        return 0;

    return pci_cards[index].slot_number;
}

const char *
pci_get_slot_device_name(int index)
{
    if ((index < 0) || (index >= last_pci_card))
        return NULL;

    if ((pci_cards[index].read == NULL) && (pci_cards[index].write == NULL))
        return NULL;

    return device_get_name_from_priv(pci_cards[index].priv);
}

/* Returns 0 for an empty slot, 1 for an occupied one. */
int
pci_get_slot_info(int index, uint8_t *bus, uint8_t *dev, uint8_t *type, uint8_t *irq_routing,
                  uint16_t *vendor, uint16_t *device)
{
    const pci_card_t *card;

    if ((index < 0) || (index >= last_pci_card))
        return 0;

    card = &pci_cards[index];

    if ((card->read == NULL) && (card->write == NULL))
        return 0;

    /* The bus number the guest reaches the card at; a bus behind a bridge
       the guest has not numbered yet keeps its index. */
    if (bus != NULL) {
        *bus = card->bus;
        for (int i = 0; i < 256; i++) {
            if (pci_bus_number_to_index_mapping[i] == card->bus) {
                *bus = i;
                break;
            }
        }
    }
    if (dev != NULL)
        *dev = card->id;
    if (type != NULL)
        *type = card->type;
    if (irq_routing != NULL) {
        for (uint8_t i = 0; i < PCI_INT_PINS_NUM; i++)
            irq_routing[i] = card->irq_routing[i];
    }

    if (vendor != NULL)
        *vendor = pci_get_slot_config(index, 0, 0x00) | (pci_get_slot_config(index, 0, 0x01) << 8);
    if (device != NULL)
        *device = pci_get_slot_config(index, 0, 0x02) | (pci_get_slot_config(index, 0, 0x03) << 8);

    return 1;
}

/* Read one byte of the configuration space of a function of the card in a
   registered slot, for the UI, without the side effects a configuration read
   cycle may have; FF when the slot is empty. */
uint8_t
pci_get_slot_config(int index, uint8_t func, uint8_t addr)
{
    const pci_card_t *card;
    uint8_t           ret;

    if ((index < 0) || (index >= last_pci_card))
        return 0xff;

    card = &pci_cards[index];

    if (card->read == NULL)
        return 0xff;

    pci_config_peek = 1;
    ret             = card->read(func, addr, 1, card->priv);
    pci_config_peek = 0;

    return ret;
}

/* Add an instance of the PCI bridge. */
void
pci_add_bridge(uint8_t add_type, uint8_t (*read)(int func, int addr, int len, void *priv),
               void (*write)(int func, int addr, int len, uint8_t val, void *priv), void *priv, uint8_t *slot)
{
    pci_card_t *card;
    uint8_t bridge_slot = (add_type == PCI_ADD_NORMAL) ? last_normal_pci_card_id :
                                                         pci_find_slot(add_type | PCI_ADD_STRICT, 0xff);

    if (bridge_slot != PCI_CARD_INVALID) {
        card = &pci_cards[bridge_slot];
        card->read  = read;
        card->write = write;
        card->priv  = priv;
    }

    *slot = bridge_slot;
}

/* Register the cards that have been added into slots. */
void
pci_register_cards(void)
{
    uint8_t normal;
#ifdef ENABLE_PCI_LOG
    uint8_t type;
    uint8_t *slot;
#endif

    pci_dropped_num      = 0;
    next_normal_pci_card = 0;

    if (next_pci_card > 0) {
        pci_pin_place();

        for (uint8_t i = 0; i < next_pci_card; i++) {
#ifdef ENABLE_PCI_LOG
            type = pci_card_descs[i].type;
            slot = pci_card_descs[i].slot;
#endif
            normal = ((pci_card_descs[i].type & ~PCI_ADD_STRICT) == PCI_CARD_NORMAL);

            /* If this is a normal card, increase the next normal card index. */
            if (normal)
                next_normal_pci_card++;

            /* If this is a normal card and the next one is going to be beyond the last slot,
               add the bridge. Pinned cards can fill the slots before that: add it as well
               when a card going first-fit finds no slot but the one kept for the bridge. */
            if ((normal && (next_normal_pci_card >= last_normal_pci_card) &&
                 (normal_pci_cards > last_normal_pci_card) && !(pci_flags & FLAG_NO_BRIDGES)) ||
                (normal && !pci_card_descs[i].pinned && (pci_bridge_slot_held != PCI_IGNORE_NO_SLOT) &&
                 (pci_find_slot(pci_card_descs[i].type, pci_bridge_slot_held) == PCI_CARD_INVALID))) {
                pci_bridge_slot_held = PCI_IGNORE_NO_SLOT;
                device_add_inst(&dec21150_device, last_pci_bus);
            }

            if (pci_card_descs[i].pinned)
                continue;

            pci_register_card(i);
            pci_log("pci_register_cards(): PCI card #%02i: type = %02X, pci device = %02X:%02X\n",
                    i, type, pci_cards[*slot].bus, pci_cards[*slot].id);
        }
    }

    pci_bridge_slot_held = PCI_IGNORE_NO_SLOT;
    pci_pin_save();
    pci_pin_free();

    if (pci_dropped_num > 0) {
        char message[4096];
        int  len = snprintf(message, sizeof(message),
                            "The following PCI cards could not be placed in any add-in slot:");

        for (int i = 0; (i < pci_dropped_num) && (len > 0) && (len < (int) sizeof(message)); i++)
            len += snprintf(&message[len], sizeof(message) - (size_t) len, "\n\n%s",
                            pci_dropped_cards[i]);

        pci_log("%s\n", message);
        /* With an automation client, nobody may be there to dismiss the dialog,
           and while it's up the machine and the socket are stuck; the message
           is in the log. */
#ifdef USE_AUTOMATION
        if (automation_path[0] == '\0')
#endif
            ui_msgbox(MBX_WARNING, message);

        pci_dropped_num = 0;
    }

    next_pci_card = 0;
    normal_pci_cards = 0;

    next_normal_pci_card = 0;
}

static void
pci_slots_clear(void)
{
    uint8_t i;

    /* Registered slot layout: built by pci_register_bus() and
       pci_register_bus_slot(), then fixed for the life of the machine. */
    last_normal_pci_card = 0;
    last_slot_number     = 0;
    last_pci_card        = 0;
    last_pci_bus         = 1;

    /* Pending card counters: filled by pci_add_card(), then consumed and
       cleared by pci_register_cards(). */
    next_pci_card        = 0;
    normal_pci_cards     = 0;
    next_normal_pci_card = 0;
    pci_pin_free();

    for (i = 0; i < PCI_CARDS_NUM; i++)
        pci_clear_slot(i);

    i = 0;
    do {
        for (uint8_t j = 0; j < PCI_CARDS_NUM; j++)
            pci_card_to_slot_mapping[i][j] = PCI_CARD_INVALID;
        pci_bus_number_to_index_mapping[i] = PCI_BUS_INVALID;
    } while (i++ < 0xff);

    pci_bus_number_to_index_mapping[0] = 0; /* always map bus 0 to index 0 */
}

void
pci_init(int flags)
{
    int c;

    pci_base = 0xc000;
    pci_size = 0x1000;

    pci_slots_clear();

    pci_reset_hard();

    pci_trc_reg = 0;
    pci_flags   = flags;

    if (pci_flags & FLAG_NO_IRQ_STEERING) {
        pic_elcr_io_handler(0);
        pic_elcr_set_enabled(0);
    } else {
        pic_elcr_io_handler(1);
        pic_elcr_set_enabled(1);
    }

    pci_pmc = (pci_flags & FLAG_MECHANISM_1) ? 0x01 : 0x00;

    if ((pci_flags & FLAG_MECHANISM_2) && (pci_flags & FLAG_CONFIG_DEV0_IO_ON)) {
        pci_log("PCI: Always expose device 0\n");
        pci_base = 0xc100;
        pci_size = 0x0f00;
    }

    if (pci_flags & FLAG_MECHANISM_SWITCH) {
        pci_log("PCI: Switchable configuration mechanism\n");
        pci_set_pmc(pci_pmc);
    } else
        pci_io_handlers(1);

    for (c = 0; c < PCI_IRQS_NUM; c++) {
        pci_irqs[c]      = PCI_IRQ_DISABLED;
        pci_irq_level[c] = (pci_flags & FLAG_NO_IRQ_STEERING) ? 0 : 1;
    }

    pci_apic_clear_intin_routes();
    memset(pci_apic_intin_level_count, 0, sizeof(pci_apic_intin_level_count));
    memset(pci_apic_intin_level_asserted, 0, sizeof(pci_apic_intin_level_asserted));
#ifdef ENABLE_PCI_LOG
    memset(pci_irq_route_log_seen, 0, sizeof(pci_irq_route_log_seen));
#endif

    for (c = 0; c < PCI_MIRQS_NUM; c++) {
        pci_mirqs[c].enabled  = 0;
        pci_mirqs[c].irq_line = PCI_IRQ_DISABLED;
    }

    pic_set_pci_flag(1);
}
