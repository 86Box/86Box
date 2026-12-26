/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * 86Box    Texas Instruments TMS3631 tone generator.
 */
#ifndef TMS3631_INTERNAL_H
#define TMS3631_INTERNAL_H

#include "tms3631.h"

enum { TMS3631_SUBTICKS_PER_CLOCK = 6,
       TMS3631_PITCH_CLASSES      = 12 };

uint8_t  tms3631_tap_mask(tms3631_variant variant, unsigned channel);
uint32_t tms3631_period(tms3631_variant variant, unsigned key_index,
                        unsigned tap);
void     tms3631_advance_subticks(tms3631 *chip, uint64_t subticks);

#endif
