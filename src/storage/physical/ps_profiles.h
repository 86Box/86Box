/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_PROFILES_H
#define PS_PROFILES_H
#include "physical_storage.h"
typedef struct ps_voice {
    const char *id;
    uint32_t kind;
    double rpm;
    double finish_mm, finish_gain; /* fine guide or pivot texture, projected to head travel */
    double hz[12], weight[12], decay_ms[12];
    double order[6], level[6];  /* multiples of shaft frequency and relative amplitudes */
    double motor, surface, step, slide;
    int soft_carriage, index_recal;
} ps_voice;
const ps_voice *ps_voice_get(uint32_t profile);
int ps_single_hall(const ps_voice *v);
#endif
