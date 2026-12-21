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
 *          Without this, add-in cards take the free slots first-fit, in
 *          the order the emulator adds them (video, sound, network, storage,
 *          ...). Adding a sound card then moves the network card one slot
 *          down, to another device number and IRQ, and the guest sees new
 *          hardware. With a slot remembered per card, the cards that have
 *          one are placed first, and only the rest go first-fit.
 *
 * Authors: lotarkiss, <144259980+lotarkiss@users.noreply.github.com>
 *
 *          Copyright 2026 lotarkiss.
 */
#include <stdint.h>
#include <86box/pci_slot_pin.h>

int
pci_pin_assign(const pci_pin_slot_t *slots, int nslots,
               const uint8_t *requests, int nrequests, int *out)
{
    int     placed     = 0;
    uint8_t taken[256] = { 0 };

    for (int r = 0; r < nrequests; r++) {
        out[r] = -1;

        if (requests[r] == 0)
            continue;

        for (int s = 0; (s < nslots) && (s < 256); s++) {
            if ((slots[s].number == requests[r]) && slots[s].usable && !taken[s]) {
                taken[s] = 1;
                out[r]   = s;
                placed++;
                break;
            }
        }
    }

    return placed;
}
