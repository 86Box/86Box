/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-001..006: inline decode fast path using canonical ISA table.
 */
#ifndef RDV_DECODE_INTERNAL_H
#define RDV_DECODE_INTERNAL_H
#include "rdv2x/isa.h"

extern const rdv_opcode rdv_opcode_table[256];
extern const rdv_opcode rdv_opcode_invalid;

static inline rdv_result rdv_decode_fast(uint32_t word, rdv_instruction *out) {
    const uint8_t op = (uint8_t)(word >> 24u);
    const rdv_opcode *desc = &rdv_opcode_table[op];
    out->raw = word;
    out->opcode = op;
    out->d = (uint8_t)(word >> 16u);
    out->s2 = (uint8_t)(word >> 8u);
    out->s1 = (uint8_t)word;
    out->imm16 = op == 0x4eu ? (uint16_t)(word >> 8u) : (uint16_t)word;
    out->imm24 = word & 0xffffffu;
    if (!desc->name)
        desc = &rdv_opcode_invalid;
    out->desc = desc;
    return desc->cls == RDV_IC_UNDEFINED ? RDV_ERR_UNDEFINED : RDV_OK;
}
#endif
