/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-031: provisional even/odd issue policy based on Rendition
 * WO1997034224A1 Figure 8. RDV-EVID-224: the measured V2200 issued
 * ADDI followed by ADDI or SUBI in separate clocks.
 */
#ifndef RDV2X_ISSUE_PAIR_H
#define RDV2X_ISSUE_PAIR_H

#include <stdbool.h>
#include <stdint.h>
#include "isa.h"

static inline bool rdv_scalar_multiply(unsigned op) {
    op &= ~0x10u;
    return op >= 0x08u && op <= 0x0du;
}

static inline bool rdv_vector_multiply(unsigned op) {
    return (op >= 0x28u && op <= 0x2du) || (op >= 0x38u && op <= 0x3du);
}

/* Dest, source A, source B packed as resolved register indices. Zero means
 * the word cannot pair; unused sources are the immutable zero register. */
static inline uint32_t rdv_pair_alu_registers(uint32_t word, uint32_t seg) {
    const unsigned op = word >> 24u;
    const unsigned dest = (word >> 16u) & 255u;
    unsigned a = (word >> 8u) & 255u;
    unsigned b = word & 255u;
    if (dest < 64u)
        return 0u;
    if (op <= 0x0du || op == 0x40u || op == 0x41u || (op >= 0x43u && op <= 0x4du)) {
        b = 0u;
    } else if (op == 0x76u || op == 0x77u) {
        a = b = 0u;
    } else if (op == 0x52u) {
        a = b;
        b = 0u;
    } else if (!((op >= 0x10u && op <= 0x1du) || (op >= 0x54u && op <= 0x5au) ||
                 (op >= 0x5cu && op <= 0x5eu))) {
        return 0u;
    }
    if ((a >= 32u && a < 64u) || (b >= 32u && b < 64u))
        return 0u;
    return (rdv_resolve_register(seg, dest) << 16u) |
           (rdv_resolve_register(seg, a) << 8u) | rdv_resolve_register(seg, b);
}

static inline bool rdv_independent_alu_pair(uint32_t first, uint32_t second,
                                            uint32_t first_regs, uint32_t second_regs) {
    const unsigned a = first_regs >> 16u;
    const unsigned b = second_regs >> 16u;
    const unsigned first_op = first >> 24u;
    const unsigned second_op = second >> 24u;
    /* Both operand reads precede writeback. Only the younger operation
     * reading the older operation's destination requires another cycle. */
    return first_regs && second_regs && ((a ^ b) & 1u) &&
           a != ((second_regs >> 8u) & 255u) && a != (second_regs & 255u) &&
           !(first_op == 0u && second_op <= 0x01u) &&
           !(rdv_scalar_multiply(first_op) && rdv_scalar_multiply(second_op));
}

#endif
