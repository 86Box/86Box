/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-083: V2200 Rev B 5.15; inferred reset strap and host scheduling.
 */
#ifndef RDV2X_CLOCK_PROFILE_H
#define RDV2X_CLOCK_PROFILE_H
#include "types.h"

/* Frequencies are rational Hz, avoiding drift from fractional MHz clocks.
 * A fallback selects Table 5.15b's 66.7/50.0 row as a RESEARCH assumption;
 * it does not manufacture an observed board strap or guest register value.
 */
typedef struct rdv_clock_profile {
    uint64_t numerator_hz, memory_numerator_hz;
    unsigned system_divisor, memory_divisor;
    unsigned memory_ratio_num, memory_ratio_den;
    bool assumed_reset;
    bool phase_out_of_range;
    bool vco_out_of_range;
} rdv_clock_profile;

rdv_result rdv_clock_decode(uint32_t sclk_pll, rdv_clock_profile *out);
/* Zero keeps the corresponding guest clock. An overridden domain uses exact
 * integer Hz. For mixed PLL/override pairs the fabric ratio uses whole Hz. */
rdv_result rdv_clock_override(const rdv_clock_profile *guest, uint32_t system_hz,
                              uint32_t memory_hz, rdv_clock_profile *out);
/* Returns clocks for an elapsed integer number of us, retaining fractional
 * clocks in phase. Keep one phase per clock domain; reset it on profile change.
 */
rdv_result rdv_clock_budget(const rdv_clock_profile *profile, unsigned elapsed_us, uint64_t *phase,
                            unsigned *clocks);
uint64_t rdv_clock_system_hz(const rdv_clock_profile *profile);
uint64_t rdv_clock_memory_hz(const rdv_clock_profile *profile);
/* Estimate SClk service clocks for a byte transfer across a parallel memory
 * interface. This is a throughput budget, not a DRAM latency model. */
rdv_result rdv_clock_memory_transfer_clocks(uint64_t bytes, unsigned bus_bytes,
                                            unsigned mclk_per_sclk_num,
                                            unsigned mclk_per_sclk_den, unsigned *clocks);
#endif
