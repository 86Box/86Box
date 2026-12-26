/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * 86Box    Texas Instruments TMS3631 tone generator.
 */
#include "tms3631_internal.h"
#include "tms3631_stereo.h"

typedef struct {
    unsigned note;
    uint32_t period;
    float    left;
    float    right;
} tap_route;

static int32_t
square_integral(uint32_t phase, uint32_t period)
{
    return (int32_t) (phase < period / 2 ? phase : period - phase);
}

void
tms3631_render_stereo(tms3631 *chip, const tms3631_mix *mix, uint32_t sample_rate,
                      uint32_t *remainder, int32_t *output, size_t frames)
{
    tap_route      routes[TMS3631_CHANNELS * TMS3631_TAPS];
    unsigned       route_count = 0;
    const uint64_t rate        = (uint64_t) chip->clock_hz * TMS3631_SUBTICKS_PER_CLOCK;

    if (chip->running) {
        for (unsigned ch = 0; ch < TMS3631_CHANNELS; ++ch) {
            const int key = tms3631_decode_key(chip->keys[ch]);
            if (key < 0 || (mix->channel[ch][0] == 0 && mix->channel[ch][1] == 0))
                continue;

            const uint8_t mask = tms3631_tap_mask(chip->variant, ch + 1);
            for (unsigned tap = 0; tap < TMS3631_TAPS; ++tap) {
                if (!(mask & (1u << tap)) || mix->stop[tap] == 0)
                    continue;

                tap_route *route = &routes[route_count++];
                route->note      = (unsigned) key % TMS3631_PITCH_CLASSES;
                route->period    = tms3631_period(chip->variant, (unsigned) key, tap);
                route->left      = mix->channel[ch][0] * mix->stop[tap];
                route->right     = mix->channel[ch][1] * mix->stop[tap];
            }
        }
    }

    for (size_t frame = 0; frame < frames; ++frame) {
        const uint64_t elapsed  = rate + *remainder;
        const uint64_t duration = elapsed / sample_rate;
        float          left     = 0.0f;
        float          right    = 0.0f;

        *remainder = (uint32_t) (elapsed % sample_rate);
        for (unsigned i = 0; i < route_count; ++i) {
            const tap_route *route  = &routes[i];
            const uint32_t   start  = chip->phase[route->note] % route->period;
            const uint32_t   end    = (uint32_t) ((start + duration) % route->period);
            const int32_t    area   = square_integral(end, route->period) - square_integral(start, route->period);
            const float      sample = duration ? (float) area / (float) duration : (start < route->period / 2 ? 1.0f : -1.0f);

            left += sample * route->left;
            right += sample * route->right;
        }
        output[frame * 2]     = (int32_t) left;
        output[frame * 2 + 1] = (int32_t) right;
        tms3631_advance_subticks(chip, duration);
    }
}
