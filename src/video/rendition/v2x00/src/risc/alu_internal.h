/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-002: internal ALU execution interface.
 */
#ifndef RDV2X_ALU_INTERNAL_H
#define RDV2X_ALU_INTERNAL_H
#include <stdint.h>
uint32_t rdv_alu_eval(uint8_t op, uint32_t a, uint32_t b);
static inline uint32_t rdv_alu_eval_fast(uint8_t op, uint32_t a, uint32_t b) {
    unsigned base = op <= 0x0eu ? (unsigned)op + 0x10u : (unsigned)op;
    switch (base) {
    case 0x10:
        return a + b;
    case 0x11:
        return a - b;
    case 0x12:
        return a & ~b;
    case 0x13:
        return b - a;
    case 0x14:
        return a & b;
    case 0x15:
        return a | b;
    case 0x16:
        return ~(a | b);
    case 0x17:
        return a ^ b;
    case 0x45:
    case 0x55:
        return a << (b & 31u);
    case 0x47:
    case 0x57:
        return a >> (b & 31u);
    default:
        return rdv_alu_eval(op, a, b);
    }
}
#endif
