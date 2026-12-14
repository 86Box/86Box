/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-120: functional perspective-correction reconstruction.
 * V2200 Rev B §2.10 p20 establishes a reciprocal + multiplier for U/V, but
 * does not specify the seed encoding, product bits, or overflow behavior.
 * This module keeps those assumptions explicit and selectable.
 */
#include "software_perspective.h"
#include "rdv2x/pixel_registers.h"
#include "rdv2x/seed_rom.h"
#include <limits.h>

enum { RDV_Q_FRACTION_BITS = 24 };

static int64_t apply_overflow_policy(int64_t value, rvux_perspective_overflow policy) {
    if (policy == RVUX_PERSPECTIVE_SATURATE)
        return rdv_software_perspective_saturate(value);
    if (policy == RVUX_PERSPECTIVE_WRAP) {
        const uint32_t bits = (uint32_t)value;
        return (int64_t)bits - ((bits & 0x80000000u) ? INT64_C(0x100000000) : 0);
    }
    return value;
}

static void active_seed_binding(const rdv_software_graphics *e, const uint32_t **table,
                                size_t *count, rdv_seed_origin *origin,
                                rdv_perspective_profile *profile) {
    if (e->active) {
        *table = e->active_seed_rom;
        *count = e->active_seed_rom_count;
        *origin = e->active_seed_origin;
        *profile = e->active_perspective_profile;
    } else {
        *table = e->risc ? e->risc->seed_rom : NULL;
        *count = e->risc ? e->risc->seed_rom_count : 0u;
        *origin = e->risc ? e->risc->seed_origin : RDV_SEED_UNKNOWN;
        *profile = e->perspective_profile;
    }
}

bool rdv_software_perspective_project(const rdv_software_graphics *e, uint32_t q, uint32_t uq,
                                      uint32_t vq, int64_t *u, int64_t *v) {
    const uint32_t *table;
    size_t count;
    rdv_seed_origin origin;
    rdv_perspective_profile profile;
    int64_t corrected_u, corrected_v;

    if (!e || !e->risc || !u || !v)
        return false;
    const rvux_pixel_config *config = &e->risc->profile.pixel;
    if (q == 0u) {
        if (config->perspective_zero_uses_uv) {
            *u = (int32_t)uq;
            *v = (int32_t)vq;
            return true;
        }
        if (e->pixel_state && e->pixel_state->permissive_hardware) {
            *u = 0u;
            *v = 0u;
            return true;
        }
        return false;
    }
    active_seed_binding(e, &table, &count, &origin, &profile);
    if (profile == RDV_PERSPECTIVE_MATH_REFERENCE) {
        const int64_t scale = INT64_C(1) << RDV_Q_FRACTION_BITS;
        corrected_u = (int64_t)(int32_t)uq * scale / q;
        corrected_v = (int64_t)(int32_t)vq * scale / q;
    } else {
        if (profile != RDV_PERSPECTIVE_SEED_ROM && profile != RDV_PERSPECTIVE_PATENT_CANDIDATE)
            return false;
        if (!table || count != RDV_SEED_ROM_WORDS)
            return false;
        if (profile == RDV_PERSPECTIVE_SEED_ROM && origin == RDV_SEED_PATENT_CANDIDATE)
            return false;
        unsigned shift;
        const uint32_t reciprocal = rdv_software_perspective_reciprocal(
            q, table, rdv_software_perspective_refines_seed(config, origin), &shift);
        if (reciprocal == 0u)
            return false;
        corrected_u = rdv_software_perspective_wide_product(uq, reciprocal, shift);
        corrected_v = rdv_software_perspective_wide_product(vq, reciprocal, shift);
    }
    *u = apply_overflow_policy(corrected_u, config->perspective_overflow);
    *v = apply_overflow_policy(corrected_v, config->perspective_overflow);
    return true;
}

bool rdv_software_perspective_correct(const rdv_software_graphics *e, uint32_t q, uint32_t uq,
                                      uint32_t vq, uint32_t *u, uint32_t *v) {
    int64_t projected_u, projected_v;
    if (!e || !e->risc || e->risc->profile.pixel.perspective_overflow == RVUX_PERSPECTIVE_KEEP_WIDE ||
        !u || !v || !rdv_software_perspective_project(e, q, uq, vq, &projected_u, &projected_v))
        return false;
    *u = (uint32_t)projected_u;
    *v = (uint32_t)projected_v;
    return true;
}
