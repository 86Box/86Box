/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * 86Box    Texas Instruments TMS3631 tone generator.
 */
/* Stereo box-filtered output for hosts that mix individual TMS3631 channels. */
#ifndef TMS3631_STEREO_H
#define TMS3631_STEREO_H

#include "tms3631.h"

typedef struct {
    float stop[TMS3631_TAPS];
    float channel[TMS3631_CHANNELS][2];
} tms3631_mix;

/* Remainder is in units of sample_rate and starts at zero. Gains are in
 * output sample units, and each left/right pair is written to output. */
void tms3631_render_stereo(tms3631 *chip, const tms3631_mix *mix,
                           uint32_t sample_rate, uint32_t *remainder,
                           int32_t *output, size_t frames);

#endif
