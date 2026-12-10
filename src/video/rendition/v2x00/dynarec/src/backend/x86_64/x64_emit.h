/* SPDX-License-Identifier: GPL-2.0-or-later
 * x86-64 Machine-Code Assembler / Emitter for Verite V2200 Dynarec.
 */
#ifndef VRD_X64_EMIT_H
#define VRD_X64_EMIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum {
    X64_RAX = 0,  X64_RCX = 1,  X64_RDX = 2,  X64_RBX = 3,
    X64_RSP = 4,  X64_RBP = 5,  X64_RSI = 6,  X64_RDI = 7,
    X64_R8  = 8,  X64_R9  = 9,  X64_R10 = 10, X64_R11 = 11,
    X64_R12 = 12, X64_R13 = 13, X64_R14 = 14, X64_R15 = 15
};

enum {
    X64_CC_O  = 0x0, X64_CC_NO = 0x1, X64_CC_B  = 0x2, X64_CC_AE = 0x3,
    X64_CC_E  = 0x4, X64_CC_NE = 0x5, X64_CC_BE = 0x6, X64_CC_A  = 0x7,
    X64_CC_S  = 0x8, X64_CC_NS = 0x9, X64_CC_L  = 0xC, X64_CC_GE = 0xD,
    X64_CC_LE = 0xE, X64_CC_G  = 0xF
};

typedef struct x64_buf {
    uint8_t *base;
    size_t   pos;
    size_t   cap;
    bool     overflow;
} x64_buf;

static inline uint8_t *x64_cur(const x64_buf *b) { return b->base + b->pos; }

static inline void x64_b(x64_buf *b, uint8_t v) {
    if (b->pos < b->cap)
        b->base[b->pos++] = v;
    else
        b->overflow = true;
}

static inline void x64_u16(x64_buf *b, uint16_t v) {
    x64_b(b, (uint8_t)v);
    x64_b(b, (uint8_t)(v >> 8u));
}

static inline void x64_u32(x64_buf *b, uint32_t v) {
    if (b->pos + 4u <= b->cap) {
        memcpy(b->base + b->pos, &v, 4u);
        b->pos += 4u;
    } else {
        b->overflow = true;
    }
}

static inline void x64_u64(x64_buf *b, uint64_t v) {
    if (b->pos + 8u <= b->cap) {
        memcpy(b->base + b->pos, &v, 8u);
        b->pos += 8u;
    } else {
        b->overflow = true;
    }
}

static inline void x64_rex(x64_buf *b, bool w, int reg, int idx, int rm) {
    uint8_t r = 0x40u | (w ? 8u : 0u) | ((reg & 8) ? 4u : 0u) |
                ((idx & 8) ? 2u : 0u) | ((rm & 8) ? 1u : 0u);
    if (r != 0x40u)
        x64_b(b, r);
}

static inline void x64_rex_force(x64_buf *b, bool w, int reg, int idx, int rm) {
    uint8_t r = 0x40u | (w ? 8u : 0u) | ((reg & 8) ? 4u : 0u) |
                ((idx & 8) ? 2u : 0u) | ((rm & 8) ? 1u : 0u);
    x64_b(b, r);
}

static inline void x64_modrm_rr(x64_buf *b, int reg, int rm) {
    x64_b(b, (uint8_t)(0xC0u | ((reg & 7) << 3u) | (rm & 7)));
}

static inline void x64_modrm_disp(x64_buf *b, int reg, int base, int32_t disp) {
    int b3 = base & 7;
    if (disp == 0 && b3 != 5) {
        x64_b(b, (uint8_t)(((reg & 7) << 3u) | b3));
        if (b3 == 4)
            x64_b(b, 0x24u);
    } else if (disp >= -128 && disp <= 127) {
        x64_b(b, (uint8_t)(0x40u | ((reg & 7) << 3u) | b3));
        if (b3 == 4)
            x64_b(b, 0x24u);
        x64_b(b, (uint8_t)(int8_t)disp);
    } else {
        x64_b(b, (uint8_t)(0x80u | ((reg & 7) << 3u) | b3));
        if (b3 == 4)
            x64_b(b, 0x24u);
        x64_u32(b, (uint32_t)disp);
    }
}

/* [base + index*1] (index != RSP) */
static inline void x64_modrm_sib(x64_buf *b, int reg, int base, int idx) {
    int b3 = base & 7;
    int i3 = idx & 7;
    if (b3 == 5) {
        x64_b(b, (uint8_t)(0x40u | ((reg & 7) << 3u) | 4u));
        x64_b(b, (uint8_t)((i3 << 3u) | b3));
        x64_b(b, 0u);
    } else {
        x64_b(b, (uint8_t)(((reg & 7) << 3u) | 4u));
        x64_b(b, (uint8_t)((i3 << 3u) | b3));
    }
}

/* Stack / control */
static inline void x64_push(x64_buf *b, int r) {
    if (r >= 8) x64_b(b, 0x41u);
    x64_b(b, (uint8_t)(0x50u + (r & 7)));
}

static inline void x64_pop(x64_buf *b, int r) {
    if (r >= 8) x64_b(b, 0x41u);
    x64_b(b, (uint8_t)(0x58u + (r & 7)));
}

static inline void x64_ret(x64_buf *b) { x64_b(b, 0xC3u); }
static inline void x64_nop(x64_buf *b) { x64_b(b, 0x90u); }

/* MOV r32/r64 */
static inline void x64_mov_rr32(x64_buf *b, int dst, int src) {
    if (dst == src) return;
    x64_rex(b, false, src, 0, dst);
    x64_b(b, 0x89u);
    x64_modrm_rr(b, src, dst);
}

static inline void x64_mov_rr64(x64_buf *b, int dst, int src) {
    if (dst == src) return;
    x64_rex(b, true, src, 0, dst);
    x64_b(b, 0x89u);
    x64_modrm_rr(b, src, dst);
}

static inline void x64_mov_ri32(x64_buf *b, int dst, uint32_t imm) {
    if (imm == 0u) {
        x64_rex(b, false, dst, 0, dst);
        x64_b(b, 0x31u);
        x64_modrm_rr(b, dst, dst);
        return;
    }
    x64_rex(b, false, 0, 0, dst);
    x64_b(b, (uint8_t)(0xB8u + (dst & 7)));
    x64_u32(b, imm);
}

static inline void x64_mov_ri64(x64_buf *b, int dst, uint64_t imm) {
    x64_rex(b, true, 0, 0, dst);
    x64_b(b, (uint8_t)(0xB8u + (dst & 7)));
    x64_u64(b, imm);
}

/* Memory loads/stores [base + disp] */
static inline void x64_load32(x64_buf *b, int dst, int base, int32_t disp) {
    x64_rex(b, false, dst, 0, base);
    x64_b(b, 0x8Bu);
    x64_modrm_disp(b, dst, base, disp);
}

static inline void x64_load64(x64_buf *b, int dst, int base, int32_t disp) {
    x64_rex(b, true, dst, 0, base);
    x64_b(b, 0x8Bu);
    x64_modrm_disp(b, dst, base, disp);
}

static inline void x64_store32(x64_buf *b, int base, int32_t disp, int src) {
    x64_rex(b, false, src, 0, base);
    x64_b(b, 0x89u);
    x64_modrm_disp(b, src, base, disp);
}

static inline void x64_store32_imm(x64_buf *b, int base, int32_t disp, uint32_t imm) {
    x64_rex(b, false, 0, 0, base);
    x64_b(b, 0xC7u);
    x64_modrm_disp(b, 0, base, disp);
    x64_u32(b, imm);
}

static inline void x64_or_mem32_imm(x64_buf *b, int base, int32_t disp, uint32_t imm) {
    x64_rex(b, false, 0, 0, base);
    x64_b(b, 0x81u);
    x64_modrm_disp(b, 1, base, disp);
    x64_u32(b, imm);
}

static inline void x64_and_mem32_imm(x64_buf *b, int base, int32_t disp, uint32_t imm) {
    x64_rex(b, false, 0, 0, base);
    x64_b(b, 0x81u);
    x64_modrm_disp(b, 4, base, disp);
    x64_u32(b, imm);
}

static inline void x64_store8_imm(x64_buf *b, int base, int32_t disp, uint8_t imm) {
    x64_rex(b, false, 0, 0, base);
    x64_b(b, 0xC6u);
    x64_modrm_disp(b, 0, base, disp);
    x64_b(b, imm);
}

static inline void x64_bsr32(x64_buf *b, int dst, int src) {
    x64_rex(b, false, dst, 0, src);
    x64_b(b, 0x0Fu);
    x64_b(b, 0xBDu);
    x64_modrm_rr(b, dst, src);
}

/* Indexed memory loads/stores [base + idx] */
static inline void x64_load32_idx(x64_buf *b, int dst, int base, int idx) {
    x64_rex(b, false, dst, idx, base);
    x64_b(b, 0x8Bu);
    x64_modrm_sib(b, dst, base, idx);
}

/* [base + index * 4 + disp32], index != RSP */
static inline void x64_load32_scaled_disp(x64_buf *b, int dst, int base, int idx, int32_t disp) {
    x64_rex(b, false, dst, idx, base);
    x64_b(b, 0x8Bu);
    x64_b(b, (uint8_t)(0x84u | ((dst & 7) << 3u)));
    x64_b(b, (uint8_t)(0x80u | ((idx & 7) << 3u) | (base & 7)));
    x64_u32(b, (uint32_t)disp);
}

static inline void x64_load16z_idx(x64_buf *b, int dst, int base, int idx) {
    x64_rex(b, false, dst, idx, base);
    x64_b(b, 0x0Fu);
    x64_b(b, 0xB7u);
    x64_modrm_sib(b, dst, base, idx);
}

static inline void x64_load8z_idx(x64_buf *b, int dst, int base, int idx) {
    x64_rex(b, false, dst, idx, base);
    x64_b(b, 0x0Fu);
    x64_b(b, 0xB6u);
    x64_modrm_sib(b, dst, base, idx);
}

static inline void x64_store32_idx(x64_buf *b, int base, int idx, int src) {
    x64_rex(b, false, src, idx, base);
    x64_b(b, 0x89u);
    x64_modrm_sib(b, src, base, idx);
}

static inline void x64_movbe32_idx(x64_buf *b, int value, int base, int idx, bool store) {
    x64_rex(b, false, value, idx, base);
    x64_b(b, 0x0Fu);
    x64_b(b, 0x38u);
    x64_b(b, store ? 0xF1u : 0xF0u);
    x64_modrm_sib(b, value, base, idx);
}

static inline void x64_store16_idx(x64_buf *b, int base, int idx, int src) {
    x64_b(b, 0x66u);
    x64_rex(b, false, src, idx, base);
    x64_b(b, 0x89u);
    x64_modrm_sib(b, src, base, idx);
}

static inline void x64_store8_idx(x64_buf *b, int base, int idx, int src) {
    if (src >= 4 || base >= 8 || idx >= 8)
        x64_rex_force(b, false, src, idx, base);
    x64_b(b, 0x88u);
    x64_modrm_sib(b, src, base, idx);
}

static inline void x64_cmp_mem8_imm0_idx(x64_buf *b, int base, int idx) {
    x64_rex(b, false, 0, idx, base);
    x64_b(b, 0x80u);
    x64_modrm_sib(b, 7, base, idx);
    x64_b(b, 0u);
}

/* ALU reg, reg (32-bit) */
static inline void x64_alu_rr32(x64_buf *b, uint8_t op, int dst, int src) {
    x64_rex(b, false, src, 0, dst);
    x64_b(b, op);
    x64_modrm_rr(b, src, dst);
}

static inline void x64_add_rr32(x64_buf *b, int dst, int src) { x64_alu_rr32(b, 0x01u, dst, src); }
static inline void x64_add_rr64(x64_buf *b, int dst, int src) {
    x64_rex(b, true, src, 0, dst);
    x64_b(b, 0x01u);
    x64_modrm_rr(b, src, dst);
}
static inline void x64_or_rr32(x64_buf *b, int dst, int src)  { x64_alu_rr32(b, 0x09u, dst, src); }
static inline void x64_and_rr32(x64_buf *b, int dst, int src) { x64_alu_rr32(b, 0x21u, dst, src); }
static inline void x64_sub_rr32(x64_buf *b, int dst, int src) { x64_alu_rr32(b, 0x29u, dst, src); }
static inline void x64_sub_mem64_reg(x64_buf *b, int base, int32_t disp, int src) {
    x64_rex(b, true, src, 0, base);
    x64_b(b, 0x29u);
    x64_modrm_disp(b, src, base, disp);
}
static inline void x64_xor_rr32(x64_buf *b, int dst, int src) { x64_alu_rr32(b, 0x31u, dst, src); }
static inline void x64_cmp_rr32(x64_buf *b, int a, int c)     { x64_alu_rr32(b, 0x39u, a, c); }
static inline void x64_test_rr32(x64_buf *b, int a, int c)    { x64_alu_rr32(b, 0x85u, a, c); }

/* ALU reg, imm32 (32-bit or 64-bit) */
static inline void x64_alu_ri(x64_buf *b, bool w, int subop, int dst, int32_t imm) {
    x64_rex(b, w, 0, 0, dst);
    if (imm >= -128 && imm <= 127) {
        x64_b(b, 0x83u);
        x64_modrm_rr(b, subop, dst);
        x64_b(b, (uint8_t)(int8_t)imm);
    } else {
        x64_b(b, 0x81u);
        x64_modrm_rr(b, subop, dst);
        x64_u32(b, (uint32_t)imm);
    }
}

static inline void x64_add_ri32(x64_buf *b, int d, uint32_t i) { x64_alu_ri(b, false, 0, d, (int32_t)i); }
static inline void x64_or_ri32(x64_buf *b, int d, uint32_t i)  { x64_alu_ri(b, false, 1, d, (int32_t)i); }
static inline void x64_and_ri32(x64_buf *b, int d, uint32_t i) { x64_alu_ri(b, false, 4, d, (int32_t)i); }
static inline void x64_sub_ri32(x64_buf *b, int d, uint32_t i) { x64_alu_ri(b, false, 5, d, (int32_t)i); }
static inline void x64_xor_ri32(x64_buf *b, int d, uint32_t i) { x64_alu_ri(b, false, 6, d, (int32_t)i); }
static inline void x64_cmp_ri32(x64_buf *b, int d, uint32_t i) { x64_alu_ri(b, false, 7, d, (int32_t)i); }
static inline void x64_add_ri64(x64_buf *b, int d, int32_t i)  { x64_alu_ri(b, true,  0, d, i); }
static inline void x64_sub_ri64(x64_buf *b, int d, int32_t i)  { x64_alu_ri(b, true,  5, d, i); }

/* Memory ALU [base + disp] */
static inline void x64_add_mem64_reg(x64_buf *b, int base, int32_t disp, int src) {
    x64_rex(b, true, src, 0, base);
    x64_b(b, 0x01u);
    x64_modrm_disp(b, src, base, disp);
}

static inline void x64_add_mem64_imm(x64_buf *b, int base, int32_t disp, int32_t imm) {
    x64_rex(b, true, 0, 0, base);
    if (imm >= -128 && imm <= 127) {
        x64_b(b, 0x83u);
        x64_modrm_disp(b, 0, base, disp);
        x64_b(b, (uint8_t)(int8_t)imm);
    } else {
        x64_b(b, 0x81u);
        x64_modrm_disp(b, 0, base, disp);
        x64_u32(b, (uint32_t)imm);
    }
}

static inline void x64_sub_mem32_imm(x64_buf *b, int base, int32_t disp, int32_t imm) {
    x64_rex(b, false, 0, 0, base);
    if (imm >= -128 && imm <= 127) {
        x64_b(b, 0x83u);
        x64_modrm_disp(b, 5, base, disp);
        x64_b(b, (uint8_t)(int8_t)imm);
    } else {
        x64_b(b, 0x81u);
        x64_modrm_disp(b, 5, base, disp);
        x64_u32(b, (uint32_t)imm);
    }
}

static inline void x64_cmp_mem32_imm(x64_buf *b, int base, int32_t disp, int32_t imm) {
    x64_rex(b, false, 0, 0, base);
    if (imm >= -128 && imm <= 127) {
        x64_b(b, 0x83u);
        x64_modrm_disp(b, 7, base, disp);
        x64_b(b, (uint8_t)(int8_t)imm);
    } else {
        x64_b(b, 0x81u);
        x64_modrm_disp(b, 7, base, disp);
        x64_u32(b, (uint32_t)imm);
    }
}

static inline void x64_cmp_mem32_imm0(x64_buf *b, int base, int32_t disp) {
    x64_cmp_mem32_imm(b, base, disp, 0);
}

static inline void x64_cmp_mem8_imm0(x64_buf *b, int base, int32_t disp) {
    x64_rex(b, false, 0, 0, base);
    x64_b(b, 0x80u);
    x64_modrm_disp(b, 7, base, disp);
    x64_b(b, 0u);
}

static inline void x64_test_mem32_imm(x64_buf *b, int base, int32_t disp, uint32_t imm) {
    x64_rex(b, false, 0, 0, base);
    x64_b(b, 0xF7u);
    x64_modrm_disp(b, 0, base, disp);
    x64_u32(b, imm);
}

static inline void x64_test_rr64(x64_buf *b, int a, int c) {
    x64_rex(b, true, c, 0, a);
    x64_b(b, 0x85u);
    x64_modrm_rr(b, c, a);
}

static inline void x64_add_rm64(x64_buf *b, int dst, int base, int32_t disp) {
    x64_rex(b, true, dst, 0, base);
    x64_b(b, 0x03u);
    x64_modrm_disp(b, dst, base, disp);
}

static inline void x64_cmp_rm64(x64_buf *b, int reg, int base, int32_t disp) {
    x64_rex(b, true, reg, 0, base);
    x64_b(b, 0x3Bu);
    x64_modrm_disp(b, reg, base, disp);
}

static inline void x64_jmp_r64(x64_buf *b, int reg) {
    x64_rex(b, false, 0, 0, reg);
    x64_b(b, 0xFFu);
    x64_modrm_rr(b, 4, reg);
}

static inline void x64_call_r64(x64_buf *b, int reg) {
    x64_rex(b, false, 0, 0, reg);
    x64_b(b, 0xFFu);
    x64_modrm_rr(b, 2, reg);
}

static inline void x64_and_rm32(x64_buf *b, int dst, int base, int32_t disp) {
    x64_rex(b, false, dst, 0, base);
    x64_b(b, 0x23u);
    x64_modrm_disp(b, dst, base, disp);
}

static inline void x64_cmp_rm32(x64_buf *b, int reg, int base, int32_t disp) {
    x64_rex(b, false, reg, 0, base);
    x64_b(b, 0x3Bu);
    x64_modrm_disp(b, reg, base, disp);
}

/* Unary / bit / multiply / shift */
static inline void x64_not32(x64_buf *b, int r) {
    x64_rex(b, false, 0, 0, r);
    x64_b(b, 0xF7u);
    x64_modrm_rr(b, 2, r);
}

static inline void x64_neg32(x64_buf *b, int r) {
    x64_rex(b, false, 0, 0, r);
    x64_b(b, 0xF7u);
    x64_modrm_rr(b, 3, r);
}

static inline void x64_bswap32(x64_buf *b, int r) {
    x64_rex(b, false, 0, 0, r);
    x64_b(b, 0x0Fu);
    x64_b(b, (uint8_t)(0xC8u + (r & 7)));
}

static inline void x64_rol16_8(x64_buf *b, int r) {
    x64_b(b, 0x66u);
    x64_rex(b, false, 0, 0, r);
    x64_b(b, 0xC1u);
    x64_modrm_rr(b, 0, r);
    x64_b(b, 8u);
}

static inline void x64_movsxd(x64_buf *b, int dst64, int src32) {
    x64_rex(b, true, dst64, 0, src32);
    x64_b(b, 0x63u);
    x64_modrm_rr(b, dst64, src32);
}

static inline void x64_imul_rr(x64_buf *b, bool wide, int dst, int src) {
    x64_rex(b, wide, dst, 0, src);
    x64_b(b, 0x0Fu);
    x64_b(b, 0xAFu);
    x64_modrm_rr(b, dst, src);
}

static inline void x64_imul_ri(x64_buf *b, bool wide, int dst, int src, int32_t imm) {
    const bool small = imm >= -128 && imm <= 127;
    x64_rex(b, wide, dst, 0, src);
    x64_b(b, small ? 0x6Bu : 0x69u);
    x64_modrm_rr(b, dst, src);
    if (small)
        x64_b(b, (uint8_t)imm);
    else
        x64_u32(b, (uint32_t)imm);
}

static inline void x64_shift_ri(x64_buf *b, bool w, int subop, int dst, uint8_t sh) {
    x64_rex(b, w, 0, 0, dst);
    x64_b(b, 0xC1u);
    x64_modrm_rr(b, subop, dst);
    x64_b(b, sh);
}

static inline void x64_shift_cl32(x64_buf *b, int subop, int dst) {
    x64_rex(b, false, 0, 0, dst);
    x64_b(b, 0xD3u);
    x64_modrm_rr(b, subop, dst);
}

static inline void x64_ror_ri32(x64_buf *b, int d, uint8_t s) { x64_shift_ri(b, false, 1, d, s); }
static inline void x64_shl_ri32(x64_buf *b, int d, uint8_t s) { x64_shift_ri(b, false, 4, d, s); }
static inline void x64_shr_ri32(x64_buf *b, int d, uint8_t s) { x64_shift_ri(b, false, 5, d, s); }
static inline void x64_sar_ri32(x64_buf *b, int d, uint8_t s) { x64_shift_ri(b, false, 7, d, s); }
static inline void x64_shr_ri64(x64_buf *b, int d, uint8_t s) { x64_shift_ri(b, true,  5, d, s); }
static inline void x64_ror_cl32(x64_buf *b, int d)            { x64_shift_cl32(b, 1, d); }
static inline void x64_shl_cl32(x64_buf *b, int d)            { x64_shift_cl32(b, 4, d); }
static inline void x64_shr_cl32(x64_buf *b, int d)            { x64_shift_cl32(b, 5, d); }
static inline void x64_sar_cl32(x64_buf *b, int d)            { x64_shift_cl32(b, 7, d); }

/* SETcc + zero extend / CMOVcc */
static inline void x64_setcc(x64_buf *b, int cc, int dst) {
    if (dst >= 4) x64_rex_force(b, false, 0, 0, dst);
    x64_b(b, 0x0Fu);
    x64_b(b, (uint8_t)(0x90u + (cc & 15)));
    x64_modrm_rr(b, 0, dst);
}

static inline void x64_movzx_r32_r8(x64_buf *b, int dst, int src) {
    if (dst >= 8 || src >= 4)
        x64_rex_force(b, false, dst, 0, src);
    x64_b(b, 0x0Fu);
    x64_b(b, 0xB6u);
    x64_modrm_rr(b, dst, src);
}

static inline void x64_cmovcc32(x64_buf *b, int cc, int dst, int src) {
    x64_rex(b, false, dst, 0, src);
    x64_b(b, 0x0Fu);
    x64_b(b, (uint8_t)(0x40u + (cc & 15)));
    x64_modrm_rr(b, dst, src);
}

/* Control flow: JMP/Jcc rel32, CALL r64 */
static inline size_t x64_jmp_rel32(x64_buf *b, int32_t rel) {
    size_t site = b->pos;
    x64_b(b, 0xE9u);
    x64_u32(b, (uint32_t)rel);
    return site;
}

static inline size_t x64_jcc_rel32(x64_buf *b, int cc, int32_t rel) {
    size_t site = b->pos;
    x64_b(b, 0x0Fu);
    x64_b(b, (uint8_t)(0x80u + (cc & 15)));
    x64_u32(b, (uint32_t)rel);
    return site;
}

static inline void x64_patch_rel32(x64_buf *b, size_t instr_pos, size_t target_pos) {
    if (b->overflow || instr_pos >= b->pos || target_pos > b->pos) {
        b->overflow = true;
        return;
    }
    const size_t opcode_bytes = b->base[instr_pos] == 0x0fu ? 2u : 1u;
    if (b->pos - instr_pos < opcode_bytes + sizeof(int32_t)) {
        b->overflow = true;
        return;
    }
    size_t disp_off = instr_pos + opcode_bytes;
    size_t next_rip = disp_off + 4u;
    int32_t rel = (int32_t)((intptr_t)target_pos - (intptr_t)next_rip);
    memcpy(b->base + disp_off, &rel, 4u);
}

static inline void x64_jmp_abs_ptr(x64_buf *b, const uint8_t *target) {
    intptr_t diff = (intptr_t)target - (intptr_t)(x64_cur(b) + 5);
    x64_jmp_rel32(b, (int32_t)diff);
}

static inline void x64_call_mem64(x64_buf *b, int base, int32_t disp) {
    x64_rex(b, false, 0, 0, base);
    x64_b(b, 0xFFu);
    x64_modrm_disp(b, 2, base, disp);
}

static inline void x64_lea_disp32(x64_buf *b, int dst, int base, int32_t disp) {
    x64_rex(b, false, dst, 0, base);
    x64_b(b, 0x8Du);
    x64_modrm_disp(b, dst, base, disp);
}

static inline void x64_lea_sum32(x64_buf *b, int dst, int base, int idx) {
    x64_rex(b, false, dst, idx, base);
    x64_b(b, 0x8Du);
    x64_modrm_sib(b, dst, base, idx);
}

#endif
