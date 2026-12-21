/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Pinning add-in PCI cards to the slot they were last in.
 *
 * Authors: lotarkiss, <144259980+lotarkiss@users.noreply.github.com>
 *
 *          Copyright 2026 lotarkiss.
 */
#ifndef EMU_PCI_SLOT_PIN_H
#define EMU_PCI_SLOT_PIN_H

#include <stdint.h>

/* One entry of the machine's slot table, as the pinning pass sees it. */
typedef struct pci_pin_slot_t {
    uint8_t number; /* 1-based add-in slot number, 0 if not an add-in slot */
    uint8_t usable; /* empty, and a pinned card may take it now */
} pci_pin_slot_t;

/* For every request (a slot number, 0 for none), sets out[] to the index
   of the slot table entry the card gets, or -1 if it gets none here and is
   left to the normal first-fit placement: no such slot, the slot is not
   usable, or an earlier request already took it. Returns how many cards
   got a slot. */
extern int pci_pin_assign(const pci_pin_slot_t *slots, int nslots,
                          const uint8_t *requests, int nrequests, int *out);

#endif /*EMU_PCI_SLOT_PIN_H*/
