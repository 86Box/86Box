/* SPDX-License-Identifier: GPL-2.0-or-later
 * AArch64 (ARM64) Machine-Code Assembler / Emitter for Verite V2200 Dynarec.
 */
#ifndef VRD_A64_EMIT_H
#define VRD_A64_EMIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum {
    A64_X0 = 0,   A64_X1 = 1,   A64_X2 = 2,   A64_X3 = 3,
    A64_X4 = 4,   A64_X5 = 5,   A64_X6 = 6,   A64_X7 = 7,
    A64_X8 = 8,   A64_X9 = 9,   A64_X10 = 10, A64_X11 = 11,
    A64_X12 = 12, A64_X13 = 13, A64_X14 = 14, A64_X15 = 15,
    A64_X16 = 16, A64_X17 = 17, A64_X18 = 18, A64_X19 = 19,
    A64_X20 = 20, A64_X21 = 21, A64_X22 = 22, A64_X23 = 23,
    A64_X24 = 24, A64_X25 = 25, A64_X26 = 26, A64_X27 = 27,
    A64_X28 = 28, A64_X29 = 29, A64_X30 = 30, A64_SP = 31, A64_ZR = 31
};

enum {
    A64_CC_EQ = 0,  A64_CC_NE = 1,  A64_CC_CS = 2,  A64_CC_CC = 3,
    A64_CC_MI = 4,  A64_CC_PL = 5,  A64_CC_VS = 6,  A64_CC_VC = 7,
    A64_CC_HI = 8,  A64_CC_LS = 9,  A64_CC_GE = 10, A64_CC_LT = 11,
    A64_CC_GT = 12, A64_CC_LE = 13
};

typedef struct a64_buf {
    uint8_t *base;
    size_t   pos;
    size_t   cap;
    bool     overflow;
} a64_buf;

static inline uint8_t *a64_cur(const a64_buf *b) { return b->base + b->pos; }

static inline void a64_emit(a64_buf *b, uint32_t insn) {
    if (b->pos + 4u <= b->cap) {
        memcpy(b->base + b->pos, &insn, 4u);
        b->pos += 4u;
    } else {
        b->overflow = true;
    }
}

/* Move / Immediate materialization */
static inline void a64_movz32(a64_buf *b, int rd, uint16_t imm16, unsigned hw) {
    a64_emit(b, 0x52800000u | ((hw & 1u) << 21u) | ((uint32_t)imm16 << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_movk32(a64_buf *b, int rd, uint16_t imm16, unsigned hw) {
    a64_emit(b, 0x72800000u | ((hw & 1u) << 21u) | ((uint32_t)imm16 << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_mov_wi(a64_buf *b, int rd, uint32_t imm) {
    uint16_t lo = (uint16_t)(imm & 0xffffu);
    uint16_t hi = (uint16_t)(imm >> 16u);
    if (!lo && hi) {
        a64_movz32(b, rd, hi, 1u);
    } else if (hi == UINT16_MAX || lo == UINT16_MAX) {
        const unsigned high_half = lo == UINT16_MAX ? 1u : 0u;
        const uint16_t complement = (uint16_t)~(high_half ? hi : lo);
        a64_emit(b, 0x12800000u | (high_half << 21u) |
                    ((uint32_t)complement << 5u) | (uint32_t)(rd & 31));
    } else {
        a64_movz32(b, rd, lo, 0u);
        if (hi)
            a64_movk32(b, rd, hi, 1u);
    }
}

static inline void a64_mov_rr32(a64_buf *b, int rd, int rm) {
    if (rd == rm) return;
    a64_emit(b, 0x2A0003E0u | ((uint32_t)(rm & 31) << 16u) | (uint32_t)(rd & 31));
}

static inline void a64_mov_rr64(a64_buf *b, int rd, int rm) {
    if (rd == rm) return;
    a64_emit(b, 0xAA0003E0u | ((uint32_t)(rm & 31) << 16u) | (uint32_t)(rd & 31));
}

/* Arithmetic & Logic (32-bit & 64-bit) */
static inline void a64_add_rrr32(a64_buf *b, int rd, int rn, int rm) {
    a64_emit(b, 0x0B000000u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_add_rrr64(a64_buf *b, int rd, int rn, int rm) {
    a64_emit(b, 0x8B000000u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_sub_rrr32(a64_buf *b, int rd, int rn, int rm) {
    a64_emit(b, 0x4B000000u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_sub_rrr64(a64_buf *b, int rd, int rn, int rm) {
    a64_emit(b, 0xCB000000u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_add_rri32(a64_buf *b, int rd, int rn, uint32_t imm12) {
    a64_emit(b, 0x11000000u | ((imm12 & 0xfffu) << 10u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_sub_rri32(a64_buf *b, int rd, int rn, uint32_t imm12) {
    a64_emit(b, 0x51000000u | ((imm12 & 0xfffu) << 10u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_subs_rri32(a64_buf *b, int rd, int rn, uint32_t imm12) {
    a64_emit(b, 0x71000000u | ((imm12 & 0xfffu) << 10u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_add_rri64(a64_buf *b, int rd, int rn, uint32_t imm12) {
    a64_emit(b, 0x91000000u | ((imm12 & 0xfffu) << 10u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_sub_rri64(a64_buf *b, int rd, int rn, uint32_t imm12) {
    a64_emit(b, 0xD1000000u | ((imm12 & 0xfffu) << 10u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_and_rrr32(a64_buf *b, int rd, int rn, int rm) {
    a64_emit(b, 0x0A000000u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_bic_rrr32(a64_buf *b, int rd, int rn, int rm) {
    a64_emit(b, 0x0A200000u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_orr_rrr32(a64_buf *b, int rd, int rn, int rm) {
    a64_emit(b, 0x2A000000u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_mvn_rr32(a64_buf *b, int rd, int rm) {
    a64_emit(b, 0x2A2003E0u | ((uint32_t)(rm & 31) << 16u) | (uint32_t)(rd & 31));
}

static inline void a64_eor_rrr32(a64_buf *b, int rd, int rn, int rm) {
    a64_emit(b, 0x4A000000u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

/* A logical immediate is a rotated run of ones, replicated at a power-of-two width. */
static inline bool a64_logic_rri32(a64_buf *b, uint32_t opcode, int rd, int rn, uint32_t value) {
    if (value == 0u || value == UINT32_MAX)
        return false;
    unsigned width = 32u;
    uint32_t mask = UINT32_MAX;
    while (width > 2u) {
        const uint32_t half = mask >> (width / 2u);
        if ((value & half) != (value >> (width / 2u)))
            break;
        width /= 2u;
        mask = half;
        value &= mask;
    }
    uint32_t start = value & ~((value << 1u) | (value >> (width - 1u)));
    if (!start || (start & (start - 1u)))
        return false;
    unsigned first = 0u;
    for (; start > 1u; start >>= 1u)
        ++first;
    unsigned ones = 0u;
    for (; value; value &= value - 1u)
        ++ones;
    const unsigned immr = (width - first) & (width - 1u);
    const unsigned imms = (64u - 2u * width) | (ones - 1u);
    a64_emit(b, opcode | (immr << 16u) | (imms << 10u) |
                ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
    return true;
}

static inline void a64_and_rri32(a64_buf *b, int rd, int rn, uint32_t value) {
    if (!a64_logic_rri32(b, 0x12000000u, rd, rn, value)) {
        a64_mov_wi(b, A64_X16, value);
        a64_and_rrr32(b, rd, rn, A64_X16);
    }
}

static inline void a64_neg_rr32(a64_buf *b, int rd, int rm) {
    a64_sub_rrr32(b, rd, A64_ZR, rm);
}

/* Signed 32x32->64 multiply & 64-bit LSR */
static inline void a64_smull(a64_buf *b, int xd, int wn, int wm) {
    a64_emit(b, 0x9B207C00u | ((uint32_t)(wm & 31) << 16u) | ((uint32_t)(wn & 31) << 5u) | (uint32_t)(xd & 31));
}

static inline void a64_mul32(a64_buf *b, int rd, int rn, int rm) {
    a64_emit(b, 0x1B007C00u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_udiv32(a64_buf *b, int rd, int rn, int rm) {
    a64_emit(b, 0x1AC00800u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_lsr_rri64(a64_buf *b, int xd, int xn, uint8_t sh) {
    if (!sh) { a64_mov_rr64(b, xd, xn); return; }
    a64_emit(b, 0xD340FC00u | (((uint32_t)(sh & 63u)) << 16u) | ((uint32_t)(xn & 31) << 5u) | (uint32_t)(xd & 31));
}

/* Shifts & Rotates (32-bit) */
static inline void a64_lslv32(a64_buf *b, int rd, int rn, int rm) {
    a64_emit(b, 0x1AC02000u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_lsrv32(a64_buf *b, int rd, int rn, int rm) {
    a64_emit(b, 0x1AC02400u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_asrv32(a64_buf *b, int rd, int rn, int rm) {
    a64_emit(b, 0x1AC02800u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_rorv32(a64_buf *b, int rd, int rn, int rm) {
    a64_emit(b, 0x1AC02C00u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_lsl_rri32(a64_buf *b, int rd, int rn, uint8_t sh) {
    sh &= 31u;
    if (!sh) { a64_mov_rr32(b, rd, rn); return; }
    uint32_t immr = (32u - sh) & 31u;
    uint32_t imms = 31u - sh;
    a64_emit(b, 0x53000000u | (immr << 16u) | (imms << 10u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_lsr_rri32(a64_buf *b, int rd, int rn, uint8_t sh) {
    sh &= 31u;
    if (!sh) { a64_mov_rr32(b, rd, rn); return; }
    a64_emit(b, 0x53007C00u | ((uint32_t)sh << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_asr_rri32(a64_buf *b, int rd, int rn, uint8_t sh) {
    sh &= 31u;
    if (!sh) { a64_mov_rr32(b, rd, rn); return; }
    a64_emit(b, 0x13007C00u | ((uint32_t)sh << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_ror_rri32(a64_buf *b, int rd, int rn, uint8_t sh) {
    sh &= 31u;
    if (!sh) { a64_mov_rr32(b, rd, rn); return; }
    a64_emit(b, 0x13800000u | ((uint32_t)(rn & 31) << 16u) | ((uint32_t)sh << 10u) |
                ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

/* Byte swaps */
static inline void a64_rev32(a64_buf *b, int rd, int rn) {
    a64_emit(b, 0x5AC00800u | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_rev16_32(a64_buf *b, int rd, int rn) {
    a64_emit(b, 0x5AC00400u | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

/* Compare / Conditional select / Set */
static inline void a64_cmp_rr32(a64_buf *b, int rn, int rm) {
    a64_emit(b, 0x6B00001Fu | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u));
}

static inline void a64_cmp_ri32(a64_buf *b, int rn, uint32_t imm12) {
    a64_emit(b, 0x7100001Fu | ((imm12 & 0xfffu) << 10u) | ((uint32_t)(rn & 31) << 5u));
}

static inline void a64_csel32(a64_buf *b, int rd, int rn, int rm, int cc) {
    a64_emit(b, 0x1A800000u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(cc & 15) << 12u) |
                ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

static inline void a64_cset32(a64_buf *b, int rd, int cc) {
    a64_emit(b, 0x1A9F07E0u | ((uint32_t)((cc ^ 1) & 15) << 12u) | (uint32_t)(rd & 31));
}

static inline void a64_cneg32(a64_buf *b, int rd, int rn, int cc) {
    a64_emit(b, 0x5A800400u | ((uint32_t)(rn & 31) << 16u) | ((uint32_t)((cc ^ 1) & 15) << 12u) |
                ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rd & 31));
}

/* Loads / Stores (unsigned scaled immediate) */
static inline void a64_ldr_w(a64_buf *b, int rt, int rn, uint32_t byte_off) {
    a64_emit(b, 0xB9400000u | (((byte_off >> 2u) & 0xfffu) << 10u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rt & 31));
}

static inline void a64_str_w(a64_buf *b, int rt, int rn, uint32_t byte_off) {
    a64_emit(b, 0xB9000000u | (((byte_off >> 2u) & 0xfffu) << 10u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rt & 31));
}

static inline void a64_ldr_x(a64_buf *b, int rt, int rn, uint32_t byte_off) {
    a64_emit(b, 0xF9400000u | (((byte_off >> 3u) & 0xfffu) << 10u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rt & 31));
}

static inline void a64_str_x(a64_buf *b, int rt, int rn, uint32_t byte_off) {
    a64_emit(b, 0xF9000000u | (((byte_off >> 3u) & 0xfffu) << 10u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rt & 31));
}

static inline void a64_str_b(a64_buf *b, int rt, int rn, uint32_t byte_off) {
    a64_emit(b, 0x39000000u | ((byte_off & 0xfffu) << 10u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rt & 31));
}

/* Loads / Stores (indexed [Xn, Wm, UXTW]) */
static inline void a64_ldr_w_uxtw(a64_buf *b, int rt, int rn, int rm) {
    a64_emit(b, 0xB8604800u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rt & 31));
}

static inline void a64_ldr_w_uxtw_lsl2(a64_buf *b, int rt, int rn, int rm) {
    a64_emit(b, 0xB8605800u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rt & 31));
}

static inline void a64_ldrh_w_uxtw(a64_buf *b, int rt, int rn, int rm) {
    a64_emit(b, 0x78604800u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rt & 31));
}

static inline void a64_ldrb_w_uxtw(a64_buf *b, int rt, int rn, int rm) {
    a64_emit(b, 0x38604800u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rt & 31));
}

static inline void a64_str_w_uxtw(a64_buf *b, int rt, int rn, int rm) {
    a64_emit(b, 0xB8204800u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rt & 31));
}

static inline void a64_strh_w_uxtw(a64_buf *b, int rt, int rn, int rm) {
    a64_emit(b, 0x78204800u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rt & 31));
}

static inline void a64_strb_w_uxtw(a64_buf *b, int rt, int rn, int rm) {
    a64_emit(b, 0x38204800u | ((uint32_t)(rm & 31) << 16u) | ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rt & 31));
}

/* Pair Load / Store (64-bit signed offset) */
static inline void a64_stp_x(a64_buf *b, int rt1, int rt2, int rn, int32_t byte_off) {
    uint32_t imm7 = (uint32_t)((byte_off >> 3) & 0x7f);
    a64_emit(b, 0xA9000000u | (imm7 << 15u) | ((uint32_t)(rt2 & 31) << 10u) |
                ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rt1 & 31));
}

static inline void a64_ldp_x(a64_buf *b, int rt1, int rt2, int rn, int32_t byte_off) {
    uint32_t imm7 = (uint32_t)((byte_off >> 3) & 0x7f);
    a64_emit(b, 0xA9400000u | (imm7 << 15u) | ((uint32_t)(rt2 & 31) << 10u) |
                ((uint32_t)(rn & 31) << 5u) | (uint32_t)(rt1 & 31));
}

/* Control flow */
static inline size_t a64_b_rel(a64_buf *b, int32_t insn_off) {
    size_t site = b->pos;
    a64_emit(b, 0x14000000u | ((uint32_t)insn_off & 0x03ffffffu));
    return site;
}

static inline size_t a64_b_cond(a64_buf *b, int cc, int32_t insn_off) {
    size_t site = b->pos;
    a64_emit(b, 0x54000000u | (((uint32_t)insn_off & 0x7ffffu) << 5u) | (uint32_t)(cc & 15));
    return site;
}

static inline size_t a64_cbz_w(a64_buf *b, int rt, int32_t insn_off) {
    size_t site = b->pos;
    a64_emit(b, 0x34000000u | (((uint32_t)insn_off & 0x7ffffu) << 5u) | (uint32_t)(rt & 31));
    return site;
}

static inline size_t a64_cbnz_w(a64_buf *b, int rt, int32_t insn_off) {
    size_t site = b->pos;
    a64_emit(b, 0x35000000u | (((uint32_t)insn_off & 0x7ffffu) << 5u) | (uint32_t)(rt & 31));
    return site;
}

static inline size_t a64_cbz_x(a64_buf *b, int rt, int32_t insn_off) {
    size_t site = b->pos;
    a64_emit(b, 0xB4000000u | (((uint32_t)insn_off & 0x7ffffu) << 5u) | (uint32_t)(rt & 31));
    return site;
}

static inline size_t a64_cbnz_x(a64_buf *b, int rt, int32_t insn_off) {
    size_t site = b->pos;
    a64_emit(b, 0xB5000000u | (((uint32_t)insn_off & 0x7ffffu) << 5u) | (uint32_t)(rt & 31));
    return site;
}

static inline void a64_br(a64_buf *b, int rn) {
    a64_emit(b, 0xD61F0000u | ((uint32_t)(rn & 31) << 5u));
}

static inline void a64_blr(a64_buf *b, int rn) {
    a64_emit(b, 0xD63F0000u | ((uint32_t)(rn & 31) << 5u));
}

static inline void a64_ret(a64_buf *b) { a64_emit(b, 0xD65F03C0u); }

static inline void a64_patch_branch_pos(a64_buf *b, size_t site, size_t target_pos) {
    if (b->overflow || site > b->pos || b->pos - site < sizeof(uint32_t) ||
        target_pos > b->pos || ((site | target_pos) & 3u)) {
        b->overflow = true;
        return;
    }

    uint32_t insn;
    memcpy(&insn, b->base + site, sizeof(insn));
    const bool unconditional = (insn & 0xfc000000u) == 0x14000000u;
    const intptr_t delta = ((intptr_t)target_pos - (intptr_t)site) / 4;
    const intptr_t limit = unconditional ? (1 << 25) : (1 << 18);
    if (delta < -limit || delta >= limit) {
        b->overflow = true;
        return;
    }
    if (unconditional)
        insn = 0x14000000u | ((uint32_t)delta & 0x03ffffffu);
    else
        insn = (insn & 0xff00001fu) | (((uint32_t)delta & 0x7ffffu) << 5u);
    memcpy(b->base + site, &insn, 4u);
}

static inline void a64_b_abs_ptr(a64_buf *b, const uint8_t *target) {
    intptr_t delta = ((intptr_t)target - (intptr_t)a64_cur(b)) >> 2;
    a64_b_rel(b, (int32_t)delta);
}

#endif
