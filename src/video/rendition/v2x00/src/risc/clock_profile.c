/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-083: documented PLL equation, inferred fallback and scheduling.
 */
#include "rdv2x/clock_profile.h"
#include <limits.h>
#include <string.h>

static unsigned gcd(unsigned a, unsigned b) {
    while (b) {
        unsigned rem = a % b;
        a = b;
        b = rem;
    }
    return a;
}

rdv_result rdv_clock_decode(uint32_t raw, rdv_clock_profile *out) {
    unsigned m = raw & 511u, sp = (raw >> 9u) & 15u;
    unsigned mp = (raw >> 13u) & 15u, n = (raw >> 17u) & 63u;
    const uint64_t vco_numerator = 14318000ull * m;
    const bool direct = (raw & (1u << 23u)) && mp && sp >= mp;
    unsigned common;
    bool assumed = false;
    if (!out)
        return RDV_ERR_CONFIG;
    /* The analog PLL lock ranges are diagnostic only. RendClk's underclock
     * and overclock settings can exceed those ranges with usable digital
     * outputs. Keep the original modeled output bounds (125MHz/15 to 250MHz).
     * SClkStart is a programming pulse, not a frequency-divider field.
     */
    /* RDV-EVID-227: RUN0020 implies a nominal 14.318 MHz direct input.
     * DirectMClk bypasses the PLL and feeds both output dividers. */
    if (direct) {
        m = n = 1u;
    } else if ((raw & ((1u << 23u) | (1u << 24u))) || !m || !n || !sp || !mp || sp < mp ||
        15u * vco_numerator < 125000000ull * n * sp ||
        vco_numerator > 250000000ull * n * mp) {
        m = 70u;
        n = 5u;
        sp = 4u;
        mp = 3u;
        assumed = true;
    }
    memset(out, 0, sizeof(*out));
    out->numerator_hz = 14318000ull * m;
    out->memory_numerator_hz = out->numerator_hz;
    out->system_divisor = n * sp;
    out->memory_divisor = n * mp;
    common = gcd(sp, mp);
    out->memory_ratio_num = sp / common;
    out->memory_ratio_den = mp / common;
    out->assumed_reset = assumed;
    /* The supplied BIOS programs N=1 (raw 6002480e), outside the analog
     * phase range in 5.15 but with a valid 200.452MHz VCO. Keep its exact
     * digital divider ratio and surface the discrepancy instead of replacing
     * its 2:1 memory/system clock ratio with a guessed reset profile. */
    out->phase_out_of_range =
        !direct && !assumed && (14318000ull < 1000000ull * n || 14318000ull > 3000000ull * n);
    out->vco_out_of_range =
        !direct && !assumed && (vco_numerator < 125000000ull * n || vco_numerator > 250000000ull * n);
    return RDV_OK;
}

rdv_result rdv_clock_override(const rdv_clock_profile *guest, uint32_t system_hz,
                              uint32_t memory_hz, rdv_clock_profile *out) {
    if (!guest || !out)
        return RDV_ERR_CONFIG;
    rdv_clock_profile effective = *guest;
    if (system_hz) {
        effective.numerator_hz = system_hz;
        effective.system_divisor = 1u;
    }
    if (memory_hz) {
        effective.memory_numerator_hz = memory_hz;
        effective.memory_divisor = 1u;
    }
    if (system_hz || memory_hz) {
        const uint64_t system = rdv_clock_system_hz(&effective);
        const uint64_t memory = rdv_clock_memory_hz(&effective);
        if (!system || system > UINT_MAX || !memory || memory > UINT_MAX)
            return RDV_ERR_CONFIG;
        const unsigned common = gcd((unsigned)system, (unsigned)memory);
        effective.memory_ratio_num = (unsigned)memory / common;
        effective.memory_ratio_den = (unsigned)system / common;
    }
    *out = effective;
    return RDV_OK;
}

rdv_result rdv_clock_budget(const rdv_clock_profile *p, unsigned us, uint64_t *phase,
                            unsigned *clocks) {
    uint64_t denominator, total, result;
    if (!p || !phase || !clocks || !p->system_divisor || !p->numerator_hz || us > 1000000u)
        return RDV_ERR_CONFIG;
    denominator = (uint64_t)p->system_divisor * 1000000ull;
    if (*phase >= denominator || p->numerator_hz > (UINT64_MAX - *phase) / (us ? us : 1u))
        return RDV_ERR_CONFIG;
    total = *phase + p->numerator_hz * us;
    result = total / denominator;
    if (result > UINT_MAX)
        return RDV_ERR_CONFIG;
    *phase = total % denominator;
    *clocks = (unsigned)result;
    return RDV_OK;
}

uint64_t rdv_clock_system_hz(const rdv_clock_profile *p) {
    return p && p->system_divisor ? p->numerator_hz / p->system_divisor : 0u;
}

uint64_t rdv_clock_memory_hz(const rdv_clock_profile *p) {
    return p && p->memory_divisor ? p->memory_numerator_hz / p->memory_divisor : 0u;
}

rdv_result rdv_clock_memory_transfer_clocks(uint64_t bytes, unsigned bus_bytes,
                                            unsigned mclk_num, unsigned mclk_den,
                                            unsigned *clocks) {
    uint64_t numerator, denominator, result;
    if (!clocks || !bus_bytes || !mclk_num || !mclk_den)
        return RDV_ERR_CONFIG;
    /* bytes * SClk / (bus_bytes * MClk), rounded up so a partial final
     * transfer consumes service time. */
    if (bytes > UINT64_MAX / mclk_den)
        return RDV_ERR_CONFIG;
    numerator = bytes * mclk_den;
    denominator = (uint64_t)bus_bytes * mclk_num;
    result = numerator / denominator + (numerator % denominator != 0u);
    if (result > UINT_MAX)
        return RDV_ERR_CONFIG;
    *clocks = (unsigned)result;
    return RDV_OK;
}
