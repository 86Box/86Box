/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * 86Box    Texas Instruments TMS3631 tone generator.
 */
#include "tms3631_internal.h"

#include <string.h>

bool
tms3631_init(tms3631 *chip, tms3631_variant variant, uint32_t clock_hz)
{
    if ((variant != TMS3631_RI104 && variant != TMS3631_RI105) || clock_hz == 0) {
        return false;
    }

    chip->variant  = variant;
    chip->clock_hz = clock_hz;
    tms3631_reset(chip);
    return true;
}

void
tms3631_reset(tms3631 *chip)
{
    memset(chip->phase, 0, sizeof chip->phase);
    memset(chip->keys, 0, sizeof chip->keys);
    chip->write_count   = 0;
    chip->wclk          = false;
    chip->write_pending = false;
    chip->running       = false;
}

void
tms3631_set_pins(tms3631 *chip, bool ce, bool wclk, uint8_t data)
{
    if (!ce) {
        chip->write_count   = 0;
        chip->write_pending = false;
    } else if (wclk && !chip->wclk) {
        chip->write_pending = true;
    } else if (!wclk && chip->write_pending) {
        chip->write_pending = false;
        if (chip->write_count < TMS3631_CHANNELS) {
            chip->keys[chip->write_count] = data & 0x3f;
            ++chip->write_count;
        } else if (chip->write_count == TMS3631_CHANNELS) {
            memset(chip->phase, 0, sizeof chip->phase);
            chip->running = true;
            ++chip->write_count;
        }
    }
    chip->wclk = wclk;
}

bool
tms3631_write_channels(tms3631 *chip, const uint8_t *keys, size_t count,
                       bool sync)
{
    size_t i;

    if (count > TMS3631_CHANNELS || (sync && count != TMS3631_CHANNELS) || (count != 0 && keys == NULL)) {
        return false;
    }

    tms3631_set_pins(chip, false, false, 0);
    tms3631_set_pins(chip, true, false, 0);
    for (i = 0; i < count; ++i) {
        tms3631_set_pins(chip, true, true, keys[i]);
        tms3631_set_pins(chip, true, false, keys[i]);
    }
    if (sync) {
        tms3631_set_pins(chip, true, true, 0);
        tms3631_set_pins(chip, true, false, 0);
    }
    tms3631_set_pins(chip, false, false, 0);
    return true;
}

uint8_t
tms3631_encode_key(unsigned key_index)
{
    if (key_index >= TMS3631_KEYS) {
        return TMS3631_KEY_OFF;
    }
    if (key_index == TMS3631_KEYS - 1) {
        return 0x3d;
    }
    return (uint8_t) ((key_index / 12) * 16 + key_index % 12 + 1);
}

int
tms3631_decode_key(uint8_t data)
{
    const unsigned note   = data & 0x0f;
    const unsigned octave = data >> 4;

    if (data == 0x3d) {
        return TMS3631_KEYS - 1;
    }
    if (octave > 3 || note == 0 || note > 12) {
        return -1;
    }
    return (int) (octave * 12 + note - 1);
}

uint8_t
tms3631_tap_mask(tms3631_variant variant, unsigned channel)
{
    if (channel == 1) {
        return (uint8_t) (1u << (variant == TMS3631_RI104 ? TMS3631_TAP_D
                                                          : TMS3631_TAP_C));
    }
    return channel >= 2 && channel <= TMS3631_CHANNELS ? 0x0f : 0;
}
