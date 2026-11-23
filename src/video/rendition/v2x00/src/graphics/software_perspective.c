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

enum { RDV_Q_FRACTION_BITS = 24, RDV_SEED_Q31_SCALE_OFFSET = 6 };

static bool perspective_result_pow2(int64_t numerator, unsigned shift, uint32_t *result) {
    int64_t quotient;
    if (!result || shift >= 63u)
        return false;
    /* Exact trunc-toward-zero division by 2^shift without a 64-bit IDIV. */
    if (numerator >= 0)
        quotient = numerator >> shift;
    else
        quotient = -((-numerator) >> shift);
    if (quotient < INT32_MIN)
        quotient = INT32_MIN;
    else if (quotient > INT32_MAX)
        quotient = INT32_MAX;
    *result = (uint32_t)(int32_t)quotient;
    return true;
}

static bool perspective_result(int64_t numerator, uint64_t denominator, uint32_t *result) {
    int64_t quotient;
    if (!denominator || !result)
        return false;
    /* C signed division is defined to truncate toward zero. Hardware's exact
     * fractional product rounding is not published in the V2200 spec.
     * Saturate extreme grazing-edge quotients to int32_t rather than faulting. */
    quotient = numerator / (int64_t)denominator;
    if (quotient < INT32_MIN)
        quotient = INT32_MIN;
    else if (quotient > INT32_MAX)
        quotient = INT32_MAX;
    *result = (uint32_t)(int32_t)quotient;
    return true;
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

bool rdv_software_perspective_correct(rdv_software_graphics *e, uint32_t q, uint32_t uq,
                                      uint32_t vq, uint32_t *u, uint32_t *v) {
    const uint32_t *table;
    size_t count;
    rdv_seed_origin origin;
    rdv_perspective_profile profile;
    int64_t u_numerator, v_numerator;
    uint32_t index, scale;
    uint32_t corrected_u, corrected_v;

    if (!e || !e->risc || !u || !v)
        return false;
    if (q == 0u) {
        if (e->pixel_state && e->pixel_state->permissive_hardware) {
            *u = 0u;
            *v = 0u;
            return true;
        }
        return false;
    }
    active_seed_binding(e, &table, &count, &origin, &profile);
    if (profile == RDV_PERSPECTIVE_MATH_REFERENCE) {
        u_numerator = (int64_t)(int32_t)uq * (INT64_C(1) << RDV_Q_FRACTION_BITS);
        v_numerator = (int64_t)(int32_t)vq * (INT64_C(1) << RDV_Q_FRACTION_BITS);
        if (!perspective_result(u_numerator, q, &corrected_u) ||
            !perspective_result(v_numerator, q, &corrected_v))
            return false;
        *u = corrected_u;
        *v = corrected_v;
        return true;
    }
    if (profile != RDV_PERSPECTIVE_SEED_ROM && profile != RDV_PERSPECTIVE_PATENT_CANDIDATE)
        return false;
    if (!table || count != RDV_SEED_ROM_WORDS)
        return false;
    if (profile == RDV_PERSPECTIVE_SEED_ROM && origin == RDV_SEED_PATENT_CANDIDATE)
        return false;
    {
#if defined(__GNUC__) || defined(__clang__)
        scale = 32u - (uint32_t)__builtin_clz(q);
#else
        uint32_t tmp = q;
        scale = 0u;
        while (tmp) {
            ++scale;
            tmp >>= 1u;
        }
#endif
        index = (q << (32u - scale)) >> 19u;
    }
    if (scale == 0u || index < 4096u || index >= RDV_SEED_ROM_WORDS || table[index] == 0u)
        return false;

    /* Research interpretation: each word is a left-aligned Q31 reciprocal of
     * the normalized 32-bit mantissa. With q in 0.24 (including q = 1.0 =
     * 0x01000000 where scale = 25), dividing UQ*word by 2^(scale+6) returns
     * 16.16 U. */
    u_numerator = (int64_t)(int32_t)uq * (int64_t)table[index];
    v_numerator = (int64_t)(int32_t)vq * (int64_t)table[index];
    {
        const unsigned shift = scale + RDV_SEED_Q31_SCALE_OFFSET;
        if (!perspective_result_pow2(u_numerator, shift, &corrected_u) ||
            !perspective_result_pow2(v_numerator, shift, &corrected_v))
            return false;
        *u = corrected_u;
        *v = corrected_v;
        return true;
    }
}
