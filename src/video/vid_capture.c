/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The video capture cards: one per machine, a PCI card
 *          (Settings > Display, `capture_card` in
 *          [Other peripherals]), added at the hard reset.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/vid_capture.h>

int capture_card_type = CAPTURE_CARD_NONE;

static const device_t *const cards[CAPTURE_CARD_COUNT] = {
    [CAPTURE_CARD_NONE]   = &device_none,
    [CAPTURE_CARD_BT848]  = &bt848_device,
    [CAPTURE_CARD_BT848A] = &bt848a_device,
    [CAPTURE_CARD_BT849A] = &bt849a_device,
    [CAPTURE_CARD_CX878A] = &cx878a_device,
};

void
capture_card_reset(void)
{
    if (capture_card_type > CAPTURE_CARD_NONE && capture_card_type < CAPTURE_CARD_COUNT)
        device_add(capture_card_get_device(capture_card_type));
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
        for (int c = CAPTURE_CARD_NONE; c < CAPTURE_CARD_COUNT; ++c) {
            if (!strcmp(cards[c]->internal_name, str))
                return c;
        }
    }
    return CAPTURE_CARD_NONE;
}

const device_t *
capture_card_get_device(int card)
{
    if (card < CAPTURE_CARD_NONE || card >= CAPTURE_CARD_COUNT)
        return cards[CAPTURE_CARD_NONE];
    return cards[card];
}
