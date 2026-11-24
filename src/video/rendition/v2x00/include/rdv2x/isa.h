/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-001..006: V2200 spec §2.1-2.11, pp5-23.
 */
#ifndef RDV2X_ISA_H
#define RDV2X_ISA_H
#include "evidence.h"
typedef enum rdv_class {
    RDV_IC_UNDEFINED = 0,
    RDV_IC_ALU,
    RDV_IC_LOAD,
    RDV_IC_STORE,
    RDV_IC_BRANCH,
    RDV_IC_JUMP,
    RDV_IC_SYSTEM,
    RDV_IC_STEP,
    RDV_IC_DRAW,
    RDV_IC_FILL,
    RDV_IC_TRIANGLE
} rdv_class;
typedef enum rdv_encoding {
    RDV_FMT_D_S2_S1,
    RDV_FMT_D_S2_IMM8,
    RDV_FMT_LOAD,
    RDV_FMT_STORE,
    RDV_FMT_IMM16,
    RDV_FMT_BRANCH16,
    RDV_FMT_JUMP24,
    RDV_FMT_SPECIAL
} rdv_encoding;
typedef struct rdv_opcode {
    const char *name;
    rdv_class cls;
    rdv_encoding format;
    uint8_t implemented; /* CPU dispatch exists; graphics still needs engine */
    rdv_confidence confidence;
    const char *evidence_id;
} rdv_opcode;
typedef struct rdv_instruction {
    uint32_t raw;
    uint8_t opcode, d, s2, s1;
    uint16_t imm16;
    uint32_t imm24;
    const rdv_opcode *desc;
} rdv_instruction;

/* RDV-EVID-027: each indirect group selects a 16-word GPR window. */
static inline unsigned rdv_resolve_register(uint32_t seg, unsigned reg) {
    if (reg < 64u || reg >= 128u)
        return reg;
    const unsigned group = (reg >> 4u) & 3u;
    return 128u + (((seg >> (group * 4u)) & 7u) << 4u) + (reg & 15u);
}

const rdv_opcode *rdv_opcode_info(unsigned opcode);
rdv_result rdv_decode(uint32_t word, rdv_instruction *out);
int32_t rdv_sign_extend16(uint16_t x);
size_t rdv_disassemble(uint32_t word, char *dst, size_t len);
#endif
