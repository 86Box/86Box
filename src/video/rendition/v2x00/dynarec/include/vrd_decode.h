/* SPDX-License-Identifier: GPL-2.0-or-later
 * Rendition Verite V2200 RISC ISA Decoder
 */
#ifndef VRD_DECODE_H
#define VRD_DECODE_H

#include <stdbool.h>
#include <stdint.h>

typedef enum vrd_insn_class {
    VRD_IC_UNDEF = 0,
    VRD_IC_ALU,
    VRD_IC_LOAD,
    VRD_IC_STORE,
    VRD_IC_BRANCH,
    VRD_IC_JUMP,
    VRD_IC_SYSTEM,
    VRD_IC_STEP,
    VRD_IC_DRAW,
    VRD_IC_FILL,
    VRD_IC_TRIANGLE
} vrd_insn_class;

typedef enum vrd_fmt {
    VRD_FMT_D_S2_S1 = 0,
    VRD_FMT_D_S2_IMM8,
    VRD_FMT_LOAD,
    VRD_FMT_STORE,
    VRD_FMT_IMM16,
    VRD_FMT_BRANCH16,
    VRD_FMT_JUMP24,
    VRD_FMT_SPECIAL
} vrd_fmt;

typedef struct vrd_opinfo {
    const char    *name;
    vrd_insn_class cls;
    vrd_fmt        fmt;
    uint8_t        is_vector;
    uint8_t        has_delay_slot;
} vrd_opinfo;

typedef struct vrd_insn {
    uint32_t          raw;
    uint32_t          pc;
    uint8_t           op, d, s2, s1;
    uint16_t          imm16;
    uint32_t          imm24;
    const vrd_opinfo *info;
} vrd_insn;

extern const uint32_t vrd_constants[32];

const vrd_opinfo *vrd_opcode_info(uint8_t op);
bool              vrd_decode(uint32_t pc, uint32_t raw, vrd_insn *out);

static inline int32_t vrd_sext16(uint16_t x) {
    return (int32_t)(int16_t)x;
}
static inline int32_t vrd_sext24(uint32_t x) {
    return (int32_t)(x & 0x7fffffu) - (int32_t)(x & 0x800000u);
}
static inline uint32_t vrd_pc_next(uint32_t pc) {
    return (pc & 0xff000000u) | ((pc + 4u) & 0x00ffffffu);
}
static inline uint32_t vrd_pc_rel(uint32_t base, int32_t words) {
    return (base & 0xff000000u) | ((base + (uint32_t)((int64_t)words * 4)) & 0x00ffffffu);
}

#endif
