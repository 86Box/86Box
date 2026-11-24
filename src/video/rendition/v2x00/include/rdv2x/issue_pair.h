/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-031: provisional even/odd issue policy based on Rendition
 * WO1997034224A1 Figure 8. Pair eligibility is a model choice.
 */
#ifndef RDV2X_ISSUE_PAIR_H
#define RDV2X_ISSUE_PAIR_H

#include <stdbool.h>
#include <stdint.h>

static inline bool rdv_issue_lane_source(unsigned reg, unsigned lane) {
    return reg < 32u || (reg >= 128u && (reg & 1u) == lane);
}

static inline bool rdv_alu_fits_issue_lane(uint32_t word, unsigned lane) {
    const unsigned op = word >> 24u;
    const unsigned dest = (word >> 16u) & 255u;
    const unsigned src2 = (word >> 8u) & 255u;
    const unsigned src1 = word & 255u;
    /* Add, subtract and logical forms. Segment aliases, special registers
     * and cross-bank reads are left to single issue. Constants are immutable. */
    const bool immediate = op <= 0x07u;
    const bool registers = op >= 0x10u && op <= 0x17u;
    return (immediate || registers) && dest >= 128u && (dest & 1u) == lane &&
           rdv_issue_lane_source(src2, lane) && (immediate || rdv_issue_lane_source(src1, lane));
}

static inline bool rdv_alu_issue_pair(uint32_t even, uint32_t odd) {
    return rdv_alu_fits_issue_lane(even, 0u) && rdv_alu_fits_issue_lane(odd, 1u);
}

#endif
