/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_PROFILES_H
#define PS_PROFILES_H
#include "physical_storage.h"

/* These are the one-based indices in ps_config.profile. Append new
 * profiles at the end so existing configurations retain their meaning. */
enum ps_profile_id {
    PS_PROFILE_GENERIC = 0,
    PS_PROFILE_EPSON_SD800,
    PS_PROFILE_ALPS_DF354,
    PS_PROFILE_EPSON_SD700,
    PS_PROFILE_SEAGATE_ST3120A,
    PS_PROFILE_MINISCRIBE_8425,
    PS_PROFILE_QUANTUM_BIGFOOT,
    PS_PROFILE_PANASONIC_JU475,
    PS_PROFILE_SEAGATE_ST314220A,
    PS_PROFILE_SEAGATE_ST225,
    PS_PROFILE_SEAGATE_ST506_EARLY,
    PS_PROFILE_SEAGATE_ST506,
    PS_PROFILE_MINISCRIBE_35_1988,
    PS_PROFILE_MINISCRIBE_8425SA,
    PS_PROFILE_SEAGATE_ST412,
    PS_PROFILE_SEAGATE_ST251,
    PS_PROFILE_MINISCRIBE_4020,
    PS_PROFILE_CD_QUICKTRAY,
    PS_PROFILE_DVD_QUICKTRAY,
    PS_PROFILE_CD_SLIM,
    PS_PROFILE_DVD_SLIM,
};

static inline int
ps_profile_is_slim(uint32_t profile)
{
    return profile == PS_PROFILE_CD_SLIM || profile == PS_PROFILE_DVD_SLIM;
}

static inline int
ps_profile_is_quicktray(uint32_t profile)
{
    return profile == PS_PROFILE_CD_QUICKTRAY || profile == PS_PROFILE_DVD_QUICKTRAY;
}

/* Signed transmission from the actuator pivot to the cover, followed
 * by the direct path to the bracket and the baseplate. */
typedef struct ps_pivot {
    double hz[3], ms[3], drive[3];
    double pivot_path, frame_path;
} ps_pivot;

typedef struct ps_voice {
    const char *id;
    ps_voice_spec spec;
    int compliant_guide, fitted_seat;
    double step_path, low_spindle;
    const ps_pivot *pivot;
} ps_voice;
const ps_voice *ps_voice_get(uint32_t profile);
int ps_single_hall(const ps_voice *v);
#endif
