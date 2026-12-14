/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * 86Box    Texas Instruments TMS3631 tone generator.
 */
#include "tms3631_internal.h"

/* Fig. 3 and Table 2. C starts one octave higher so C8 shares the chain. */
static const uint16_t tos_divisor[TMS3631_PITCH_CLASSES] = {
    239, 451, 426, 402, 379, 358, 338, 319, 301, 284, 268, 253
};

uint32_t
tms3631_period(tms3631_variant variant, unsigned key_index,
               unsigned tap)
{
    const unsigned note       = key_index % TMS3631_PITCH_CLASSES;
    const unsigned octave     = key_index / TMS3631_PITCH_CLASSES + tap;
    const unsigned top_octave = note == 0 ? 7 : 6;
    const uint32_t scale      = variant == TMS3631_RI104 ? 6 : 4;

    return (scale * tos_divisor[note]) << (top_octave - octave);
}

static void
advance(tms3631 *chip, uint64_t steps, uint32_t subticks_per_step)
{
    unsigned note;

    if (!chip->running || steps == 0) {
        return;
    }
    for (note = 0; note < TMS3631_PITCH_CLASSES; ++note) {
        const uint32_t period = tms3631_period(chip->variant, note, TMS3631_TAP_A);
        const uint32_t delta  = (uint32_t) (steps % period) * subticks_per_step;

        chip->phase[note] = (chip->phase[note] + delta) % period;
    }
}

void
tms3631_advance(tms3631 *chip, uint64_t clock_ticks)
{
    advance(chip, clock_ticks, TMS3631_SUBTICKS_PER_CLOCK);
}

void
tms3631_advance_subticks(tms3631 *chip, uint64_t subticks)
{
    advance(chip, subticks, 1);
}

tms3631_output
tms3631_read(const tms3631 *chip, unsigned channel)
{
    tms3631_output result    = { 0, 0 };
    const uint8_t  available = tms3631_tap_mask(chip->variant, channel);
    int            key_index;
    unsigned       tap;

    if (!chip->running || available == 0) {
        return result;
    }
    key_index = tms3631_decode_key(chip->keys[channel - 1]);
    if (key_index < 0) {
        return result;
    }

    result.active = available;
    for (tap = 0; tap < TMS3631_TAPS; ++tap) {
        if ((available & (1u << tap)) != 0) {
            const uint32_t period = tms3631_period(chip->variant, (unsigned) key_index, tap);
            const uint32_t phase  = chip->phase[key_index % TMS3631_PITCH_CLASSES];

            if (phase % period < period / 2) {
                result.high |= (uint8_t) (1u << tap);
            }
        }
    }
    return result;
}

double
tms3631_frequency(const tms3631 *chip, unsigned channel,
                  uint8_t data, tms3631_tap tap)
{
    const int      key_index = tms3631_decode_key(data);
    const unsigned tap_index = (unsigned) tap;

    if (key_index < 0 || tap_index >= TMS3631_TAPS || (tms3631_tap_mask(chip->variant, channel) & (1u << tap_index)) == 0) {
        return 0.0;
    }
    return (double) chip->clock_hz * TMS3631_SUBTICKS_PER_CLOCK / tms3631_period(chip->variant, (unsigned) key_index, tap_index);
}
