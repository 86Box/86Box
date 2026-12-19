/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          PCI video capture cards, added at hard reset in their configured
 *          instances so each board can have its own video input route.
 *
 *          Copyright 2026 Xeon3D.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/pci.h>
#include <86box/vid_capture.h>
#include <86box/vid_video_input.h>

_Static_assert(CAPTURE_CARD_MAX <= PCI_CARDS_NUM, "Capture card slots exceed PCI capacity");

int capture_cards[CAPTURE_CARD_MAX];

static const struct {
    const device_t *dev;
} cards[] = {
    // clang-format off
    { &device_none   },
    { &bt848_device  },
    { &bt848a_device },
    { &bt849a_device },
    { &cx878a_device },
    { NULL           }
    // clang-format on
};

void
capture_card_add(int slot)
{
    const int card = capture_cards[slot];
    if (card > CAPTURE_CARD_NONE && card < CAPTURE_CARD_COUNT && device_is_valid(capture_card_get_device(card), machine))
        device_add_inst(capture_card_get_device(card), slot);
}

const char *
capture_card_get_internal_name(int card)
{
    return device_get_internal_name(capture_card_get_device(card));
}

int
capture_card_get_from_internal_name(const char *str)
{
    if (str) {
        int c = 0;
        while (cards[c].dev != NULL) {
            if (!strcmp(cards[c].dev->internal_name, str))
                return c;
            c++;
        }
    }
    return CAPTURE_CARD_NONE;
}

const device_t *
capture_card_get_device(int card)
{
    return cards[card].dev;
}
