/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-086: State-specialized x86-64 SSE2/SSSE3/SSE4.1 Pixel Span Dynarec.
 *
 * Emits one branch-free native x86-64 span kernel per 64-bit pixel-pipeline
 * state key into W^X dual-mapped executable arenas with lock-free thread-safe
 * generational eviction. Keeps texture unpack, bilinear filtering, Gouraud
 * modulation, distance fog, alpha blending, and dithering in XMM registers
 * with runtime CPUID dispatch:
 *   - SSE2 baseline (always available on x86-64)
 *   - SSSE3 specialization: PMULHRSW for Q8 modulation, PSHUFB for ARGB8888 BE pack/BGR swap
 *   - SSE4.1 specialization: PBLENDW for fog alpha preserve & opaque RGB565 alpha=255 insert
 */
#include "software_pixel_jit.h"
#include "rdv2x/seed_rom.h"
#include "software_internal.h"
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(__x86_64__) || defined(_M_X64)
#define RDV_PJIT_X64 1
#define RDV_PJIT_A64 0
#include "backend/x86_64/x64_emit.h"
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#elif defined(__aarch64__) || defined(_M_ARM64)
#define RDV_PJIT_X64 0
#define RDV_PJIT_A64 1
#else
#define RDV_PJIT_X64 0
#define RDV_PJIT_A64 0
#endif
#define RDV_PJIT_NATIVE (RDV_PJIT_X64 || RDV_PJIT_A64)

#if RDV_PJIT_NATIVE
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
#if defined(__APPLE__) && defined(__aarch64__)
#include <libkern/OSCacheControl.h>
#if defined(RDV2X_86BOX_HOST) && defined(USE_DYNAREC)
extern int codegen_in_recompile;
static _Thread_local bool pjit_inside_exec;
#endif
#endif
#endif
#endif

static volatile int g_pjit_enabled = 1;

void rdv_pixel_jit_set_enabled(bool enabled) {
#if defined(__GNUC__) || defined(__clang__)
    __atomic_store_n(&g_pjit_enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
#else
    g_pjit_enabled = enabled ? 1 : 0;
#endif
}

bool rdv_pixel_jit_is_enabled(void) {
#if !RDV_PJIT_NATIVE
    return false;
#elif defined(__GNUC__) || defined(__clang__)
    return __atomic_load_n(&g_pjit_enabled, __ATOMIC_ACQUIRE) != 0;
#else
    return g_pjit_enabled != 0;
#endif
}

/* Lock-free single-slot cache for validated seed ROM tables. */
static const uint32_t *g_valid_seed_ptr = NULL;

bool rdv_pixel_jit_seed_valid(const uint32_t *seed_table, size_t count) {
    if (!seed_table || count != RDV_SEED_ROM_WORDS)
        return false;
#if defined(__GNUC__) || defined(__clang__)
    if (__atomic_load_n(&g_valid_seed_ptr, __ATOMIC_ACQUIRE) == seed_table)
        return true;
#else
    if (g_valid_seed_ptr == seed_table)
        return true;
#endif
    for (size_t i = RDV_SEED_ROM_WORDS / 2u; i < RDV_SEED_ROM_WORDS; ++i) {
        if (seed_table[i] < 0x40000000u || seed_table[i] >= 0x80000000u)
            return false;
    }
#if defined(__GNUC__) || defined(__clang__)
    __atomic_store_n(&g_valid_seed_ptr, seed_table, __ATOMIC_RELEASE);
#else
    g_valid_seed_ptr = seed_table;
#endif
    return true;
}

/* --------------------------------------------------------------------------
 * 16-byte aligned SIMD constant table (shared by x86-64 SSE & AArch64 NEON)
 * -------------------------------------------------------------------------- */
typedef struct rdv_pjit_consts {
    uint16_t c128[8];
    uint16_t c255[8];
    uint16_t c256[8];
    uint16_t alpha255[8];
    uint16_t rgb565_shifts[8];
    uint16_t rgb565_mask[8];
    uint16_t rgb565_scale[8];
    uint16_t rgb565_bias[8];
    uint16_t argb4444_shifts[8];
    uint16_t argb4444_scale[8];
    uint16_t argb1555_shifts[8];
    uint16_t argb1555_mask[8];
    uint16_t argb1555_scale[8];
    uint16_t argb1555_bias[8];
    uint16_t argb1555_amask[8];
    uint16_t argb1555_ascale[8];
    uint16_t chroma_magenta16[8];  /* {0x80, 0x10, 0x80, 0} x 2 (Rev B §4.14 SrcMode bit 14) */
    uint8_t  argb8888_be_shuf[16]; /* SSSE3 PSHUFB / NEON TBL: [B,0,G,0,R,0,A,0] -> [A,R,G,B] BE */
    uint8_t  abgr8888_be_shuf[16]; /* SSSE3 PSHUFB / NEON TBL: [B,0,G,0,R,0,A,0] -> [A,B,G,R] BE */
    uint8_t  argb8888_be_unp[16];  /* SSSE3 PSHUFB / NEON TBL: [A,R,G,B] BE -> [B,0,G,0,R,0,A,0] */
    uint8_t  abgr8888_be_unp[16];  /* SSSE3 PSHUFB / NEON TBL: [A,B,G,R] BE -> [B,0,G,0,R,0,A,0] */
    uint16_t rgb565_pack_quant[8];
    uint16_t rgb565_pack_place[8];
    uint8_t  rgb565_pair_be[16];
    uint8_t  argb8888_pair_be[16];
    uint8_t  abgr8888_pair_be[16];
    uint8_t  argb8888_pair_unp[16];
    uint8_t  abgr8888_pair_unp[16];
} rdv_pjit_consts;

#if defined(_MSC_VER)
__declspec(align(16))
#else
__attribute__((aligned(16)))
#endif
static const rdv_pjit_consts g_consts = {
    .c128            = {128, 128, 128, 128, 128, 128, 128, 128},
    .c255            = {255, 255, 255, 255, 255, 255, 255, 255},
    .c256            = {256, 256, 256, 256, 256, 256, 256, 256},
    .alpha255        = {0, 0, 0, 255, 0, 0, 0, 255},
    .rgb565_shifts   = {2048, 32, 1, 0, 2048, 32, 1, 0},
    .rgb565_mask     = {0xf800u, 0xfc00u, 0xf800u, 0, 0xf800u, 0xfc00u, 0xf800u, 0},
    .rgb565_scale    = {527, 518, 527, 0, 527, 518, 527, 0},
    .rgb565_bias     = {46, 66, 46, 0, 46, 66, 46, 0},
    .argb4444_shifts = {4096, 256, 16, 1, 4096, 256, 16, 1},
    .argb4444_scale  = {17, 17, 17, 17, 17, 17, 17, 17},
    .argb1555_shifts = {2048, 64, 2, 0, 2048, 64, 2, 0},
    .argb1555_mask   = {0xf800u, 0xf800u, 0xf800u, 0, 0xf800u, 0xf800u, 0xf800u, 0},
    .argb1555_scale  = {527, 527, 527, 0, 527, 527, 527, 0},
    .argb1555_bias   = {23, 23, 23, 0, 23, 23, 23, 0},
    .argb1555_amask  = {0, 0, 0, 0x8000u, 0, 0, 0, 0x8000u},
    .argb1555_ascale = {0, 0, 0, 255, 0, 0, 0, 255},
    .chroma_magenta16 = {0x80u, 0x10u, 0x80u, 0u, 0x80u, 0x10u, 0x80u, 0u},
    .argb8888_be_shuf = {6, 4, 2, 0, 0x80u, 0x80u, 0x80u, 0x80u,
                         0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u},
    .abgr8888_be_shuf = {6, 0, 2, 4, 0x80u, 0x80u, 0x80u, 0x80u,
                         0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u},
    .argb8888_be_unp  = {3, 0x80u, 2, 0x80u, 1, 0x80u, 0, 0x80u,
                         0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u},
    .abgr8888_be_unp  = {1, 0x80u, 2, 0x80u, 3, 0x80u, 0, 0x80u,
                         0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u},
    .rgb565_pack_quant = {8192, 16384, 8192, 0, 8192, 16384, 8192, 0},
    .rgb565_pack_place = {1, 32, 2048, 0, 1, 32, 2048, 0},
    .rgb565_pair_be    = {1, 0, 9, 8, 0x80u, 0x80u, 0x80u, 0x80u,
                          0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u},
    .argb8888_pair_be  = {3, 2, 1, 0, 7, 6, 5, 4,
                          0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u},
    .abgr8888_pair_be  = {3, 0, 1, 2, 7, 4, 5, 6,
                          0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u},
    .argb8888_pair_unp = {3, 0x80u, 2, 0x80u, 1, 0x80u, 0, 0x80u,
                          7, 0x80u, 6, 0x80u, 5, 0x80u, 4, 0x80u},
    .abgr8888_pair_unp = {1, 0x80u, 2, 0x80u, 3, 0x80u, 0, 0x80u,
                          5, 0x80u, 6, 0x80u, 7, 0x80u, 4, 0x80u},
};

/* Unconditionally compiled AArch64 NEON pixel span compiler */
#include "software_pixel_jit_a64.inc"

size_t rdv_pixel_jit_compile_a64_test(rdv_pixel_jit_key key, uint32_t *out_insns,
                                      size_t max_insns) {
    if (!out_insns || max_insns == 0u)
        return 0u;
    a64_buf b;
    b.base     = (uint8_t *)out_insns;
    b.pos      = 0u;
    b.cap      = max_insns * sizeof(uint32_t);
    b.overflow = false;
    if (!compile_pixel_kernel_a64(&b, key) || (b.pos & 3u) != 0u)
        return 0u;
    return b.pos / sizeof(uint32_t);
}

#if !RDV_PJIT_NATIVE

rdv_pixel_span_jit_fn rdv_pixel_jit_get(rdv_pixel_jit_key key) {
    (void)key;
    return NULL;
}

bool rdv_pixel_jit_exec(rdv_pixel_jit_key key, rdv_pixel_jit_ctx *ctx,
                        uint64_t *l1_key, uint64_t *l1_gen, void **l1_fn) {
    (void)key;
    (void)ctx;
    (void)l1_key;
    (void)l1_gen;
    (void)l1_fn;
    return false;
}

void rdv_pixel_jit_pin_begin(bool *pinned, uint32_t *idx, uint32_t *stripe, uint64_t *gen) {
    if (pinned)
        *pinned = false;
    (void)idx;
    (void)stripe;
    (void)gen;
}

void rdv_pixel_jit_pin_end(bool *pinned, uint32_t idx, uint32_t stripe) {
    if (pinned)
        *pinned = false;
    (void)idx;
    (void)stripe;
}

bool rdv_pixel_jit_exec_pinned(uint32_t *pin_idx, uint32_t pin_stripe, uint64_t *pin_gen,
                               rdv_pixel_jit_key key, rdv_pixel_jit_ctx *ctx,
                               uint64_t *l1_key, uint64_t *l1_gen, void **l1_fn) {
    (void)pin_idx;
    (void)pin_stripe;
    (void)pin_gen;
    (void)key;
    (void)ctx;
    (void)l1_key;
    (void)l1_gen;
    (void)l1_fn;
    return false;
}

void rdv_pixel_jit_flush(void) {}

void rdv_pixel_jit_set_feature_mask(unsigned mask) { (void)mask; }

void rdv_pixel_jit_get_stats(rdv_pixel_jit_stats *out) {
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
}

#else /* RDV_PJIT_NATIVE */

#if RDV_PJIT_X64

/* --------------------------------------------------------------------------
 * Additional x86-64 GPR & SSE2 / SSSE3 / SSE4.1 emitter helpers
 * -------------------------------------------------------------------------- */
enum {
    XMM0 = 0,  XMM1 = 1,  XMM2 = 2,  XMM3 = 3,
    XMM4 = 4,  XMM5 = 5,  XMM6 = 6,  XMM7 = 7,
    XMM8 = 8,  XMM9 = 9,  XMM10 = 10, XMM11 = 11,
    XMM12 = 12, XMM13 = 13, XMM14 = 14, XMM15 = 15
};

/* [base + idx * (1 << scale) + disp], idx != RSP */
static inline void emit_modrm_sib_scale_disp(x64_buf *b, int reg, int base, int idx,
                                             unsigned scale, int32_t disp) {
    const int b3 = base & 7;
    const int i3 = idx & 7;
    const uint8_t sib = (uint8_t)(((scale & 3u) << 6u) | ((i3 & 7) << 3u) | b3);
    if (disp == 0 && b3 != 5) {
        x64_b(b, (uint8_t)(((reg & 7) << 3u) | 4u));
        x64_b(b, sib);
    } else if (disp >= -128 && disp <= 127) {
        x64_b(b, (uint8_t)(0x44u | ((reg & 7) << 3u)));
        x64_b(b, sib);
        x64_b(b, (uint8_t)(int8_t)disp);
    } else {
        x64_b(b, (uint8_t)(0x84u | ((reg & 7) << 3u)));
        x64_b(b, sib);
        x64_u32(b, (uint32_t)disp);
    }
}

static inline void emit_load16z(x64_buf *b, int dst, int base, int32_t disp) {
    x64_rex(b, false, dst, 0, base);
    x64_b(b, 0x0Fu);
    x64_b(b, 0xB7u);
    x64_modrm_disp(b, dst, base, disp);
}

static inline void emit_load16z_sib2(x64_buf *b, int dst, int base, int idx) {
    x64_rex(b, false, dst, idx, base);
    x64_b(b, 0x0Fu);
    x64_b(b, 0xB7u);
    emit_modrm_sib_scale_disp(b, dst, base, idx, 1u, 0);
}

static inline void emit_load32_sib4(x64_buf *b, int dst, int base, int idx) {
    x64_rex(b, false, dst, idx, base);
    x64_b(b, 0x8Bu);
    emit_modrm_sib_scale_disp(b, dst, base, idx, 2u, 0);
}

static inline void emit_store16(x64_buf *b, int base, int32_t disp, int src) {
    x64_b(b, 0x66u);
    x64_rex(b, false, src, 0, base);
    x64_b(b, 0x89u);
    x64_modrm_disp(b, src, base, disp);
}

static inline void emit_add_rm32(x64_buf *b, int dst, int base, int32_t disp) {
    x64_rex(b, false, dst, 0, base);
    x64_b(b, 0x03u);
    x64_modrm_disp(b, dst, base, disp);
}

static inline void emit_imul_rm32(x64_buf *b, int dst, int base, int32_t disp) {
    x64_rex(b, false, dst, 0, base);
    x64_b(b, 0x0Fu);
    x64_b(b, 0xAFu);
    x64_modrm_disp(b, dst, base, disp);
}

static inline void emit_sub_rr64(x64_buf *b, int dst, int src) {
    x64_rex(b, true, src, 0, dst);
    x64_b(b, 0x29u);
    x64_modrm_rr(b, src, dst);
}

static inline void emit_and_rr64(x64_buf *b, int dst, int src) {
    x64_rex(b, true, src, 0, dst);
    x64_b(b, 0x21u);
    x64_modrm_rr(b, src, dst);
}

static inline void emit_cmp_rr64(x64_buf *b, int a, int c) {
    x64_rex(b, true, c, 0, a);
    x64_b(b, 0x39u);
    x64_modrm_rr(b, c, a);
}

static inline void emit_cmovcc64(x64_buf *b, int cc, int dst, int src) {
    x64_rex(b, true, dst, 0, src);
    x64_b(b, 0x0Fu);
    x64_b(b, (uint8_t)(0x40u + (cc & 15)));
    x64_modrm_rr(b, dst, src);
}

static inline void emit_sar_ri64(x64_buf *b, int dst, uint8_t sh) {
    x64_shift_ri(b, true, 7, dst, sh);
}

static inline void emit_shl_cl64(x64_buf *b, int dst) {
    x64_rex(b, true, 0, 0, dst);
    x64_b(b, 0xD3u);
    x64_modrm_rr(b, 4, dst);
}

static inline void emit_sar_cl64(x64_buf *b, int dst) {
    x64_rex(b, true, 0, 0, dst);
    x64_b(b, 0xD3u);
    x64_modrm_rr(b, 7, dst);
}

static inline void emit_test_ri32(x64_buf *b, int reg, uint32_t imm) {
    x64_rex(b, false, 0, 0, reg);
    x64_b(b, 0xF7u);
    x64_modrm_rr(b, 0, reg);
    x64_u32(b, imm);
}

static inline void emit_dec32(x64_buf *b, int reg) {
    x64_rex(b, false, 0, 0, reg);
    x64_b(b, 0xFFu);
    x64_modrm_rr(b, 1, reg);
}

static inline void emit_rol32_imm(x64_buf *b, int reg, uint8_t sh) {
    x64_rex(b, false, 0, 0, reg);
    x64_b(b, 0xC1u);
    x64_modrm_rr(b, 0, reg);
    x64_b(b, sh);
}

/* SSE2 / SSSE3 / SSE4.1 encodings */
static inline void emit_sse_rr(x64_buf *b, uint8_t pfx, uint8_t op, int dst, int src) {
    if (pfx)
        x64_b(b, pfx);
    x64_rex(b, false, dst, 0, src);
    x64_b(b, 0x0Fu);
    x64_b(b, op);
    x64_modrm_rr(b, dst, src);
}

static inline void emit_sse_rri(x64_buf *b, uint8_t pfx, uint8_t op, int dst, int src, uint8_t imm) {
    emit_sse_rr(b, pfx, op, dst, src);
    x64_b(b, imm);
}

static inline void emit_sse_load_disp(x64_buf *b, uint8_t pfx, uint8_t op, int dst, int base,
                                      int32_t disp) {
    if (pfx)
        x64_b(b, pfx);
    x64_rex(b, false, dst, 0, base);
    x64_b(b, 0x0Fu);
    x64_b(b, op);
    x64_modrm_disp(b, dst, base, disp);
}

static inline void emit_sse_store_disp(x64_buf *b, uint8_t pfx, uint8_t op, int base, int32_t disp,
                                       int src) {
    if (pfx)
        x64_b(b, pfx);
    x64_rex(b, false, src, 0, base);
    x64_b(b, 0x0Fu);
    x64_b(b, op);
    x64_modrm_disp(b, src, base, disp);
}

static inline void emit_movdqu_load(x64_buf *b, int dst, int base, int32_t disp) {
    emit_sse_load_disp(b, 0xF3u, 0x6Fu, dst, base, disp);
}

static inline void emit_movdqu_store(x64_buf *b, int base, int32_t disp, int src) {
    emit_sse_store_disp(b, 0xF3u, 0x7Fu, base, disp, src);
}

static inline void emit_movdqa_load(x64_buf *b, int dst, int base, int32_t disp) {
    emit_sse_load_disp(b, 0x66u, 0x6Fu, dst, base, disp);
}

static inline void emit_movq_load(x64_buf *b, int dst, int base, int32_t disp) {
    emit_sse_load_disp(b, 0xF3u, 0x7Eu, dst, base, disp);
}

static inline void emit_movq_store(x64_buf *b, int base, int32_t disp, int src) {
    emit_sse_store_disp(b, 0x66u, 0xD6u, base, disp, src);
}

static inline void emit_movdqu_load_sib8_disp(x64_buf *b, int dst, int base, int idx, int32_t disp) {
    x64_b(b, 0xF3u);
    x64_rex(b, false, dst, idx, base);
    x64_b(b, 0x0Fu);
    x64_b(b, 0x6Fu);
    emit_modrm_sib_scale_disp(b, dst, base, idx, 3u, disp);
}

static inline void emit_movq_load_sib8_disp(x64_buf *b, int dst, int base, int idx, int32_t disp) {
    x64_b(b, 0xF3u);
    x64_rex(b, false, dst, idx, base);
    x64_b(b, 0x0Fu);
    x64_b(b, 0x7Eu);
    emit_modrm_sib_scale_disp(b, dst, base, idx, 3u, disp);
}

static inline void emit_movhps_load_sib8_disp(x64_buf *b, int dst, int base, int idx, int32_t disp) {
    x64_rex(b, false, dst, idx, base);
    x64_b(b, 0x0Fu);
    x64_b(b, 0x16u);
    emit_modrm_sib_scale_disp(b, dst, base, idx, 3u, disp);
}

static inline void emit_movdqa(x64_buf *b, int d, int s) {
    if (d != s)
        emit_sse_rr(b, 0x66u, 0x6Fu, d, s);
}
static inline void emit_movd_to_xmm(x64_buf *b, int xmm, int gpr) {
    emit_sse_rr(b, 0x66u, 0x6Eu, xmm, gpr);
}
static inline void emit_movd_from_xmm(x64_buf *b, int gpr, int xmm) {
    emit_sse_rr(b, 0x66u, 0x7Eu, xmm, gpr);
}
static inline void emit_movq_from_xmm(x64_buf *b, int gpr, int xmm) {
    x64_b(b, 0x66u);
    x64_rex(b, true, xmm, 0, gpr);
    x64_b(b, 0x0Fu);
    x64_b(b, 0x7Eu);
    x64_modrm_rr(b, xmm, gpr);
}
static inline void emit_movq_to_xmm(x64_buf *b, int xmm, int gpr) {
    x64_b(b, 0x66u);
    x64_rex(b, true, xmm, 0, gpr);
    x64_b(b, 0x0Fu);
    x64_b(b, 0x6Eu);
    x64_modrm_rr(b, xmm, gpr);
}
static inline void emit_pxor(x64_buf *b, int d, int s)   { emit_sse_rr(b, 0x66u, 0xEFu, d, s); }
static inline void emit_pand(x64_buf *b, int d, int s)   { emit_sse_rr(b, 0x66u, 0xDBu, d, s); }
static inline void emit_por(x64_buf *b, int d, int s)    { emit_sse_rr(b, 0x66u, 0xEBu, d, s); }
static inline void emit_paddw(x64_buf *b, int d, int s)   { emit_sse_rr(b, 0x66u, 0xFDu, d, s); }
static inline void emit_paddusw(x64_buf *b, int d, int s) { emit_sse_rr(b, 0x66u, 0xDDu, d, s); }
static inline void emit_paddd(x64_buf *b, int d, int s)   { emit_sse_rr(b, 0x66u, 0xFEu, d, s); }
static inline void emit_psubw(x64_buf *b, int d, int s)   { emit_sse_rr(b, 0x66u, 0xF9u, d, s); }
static inline void emit_pmullw(x64_buf *b, int d, int s)  { emit_sse_rr(b, 0x66u, 0xD5u, d, s); }
static inline void emit_pminsw(x64_buf *b, int d, int s)  { emit_sse_rr(b, 0x66u, 0xEAu, d, s); }
static inline void emit_pmaxsw(x64_buf *b, int d, int s)  { emit_sse_rr(b, 0x66u, 0xEEu, d, s); }
static inline void emit_packssdw(x64_buf *b, int d, int s)   { emit_sse_rr(b, 0x66u, 0x6Bu, d, s); }
static inline void emit_packuswb(x64_buf *b, int d, int s)   { emit_sse_rr(b, 0x66u, 0x67u, d, s); }
static inline void emit_punpcklbw(x64_buf *b, int d, int s)  { emit_sse_rr(b, 0x66u, 0x60u, d, s); }
static inline void emit_punpcklqdq(x64_buf *b, int d, int s) { emit_sse_rr(b, 0x66u, 0x6Cu, d, s); }
static inline void emit_punpckhqdq(x64_buf *b, int d, int s) { emit_sse_rr(b, 0x66u, 0x6Du, d, s); }
static inline void emit_pshuflw(x64_buf *b, int d, int s, uint8_t i) { emit_sse_rri(b, 0xF2u, 0x70u, d, s, i); }
static inline void emit_pshufhw(x64_buf *b, int d, int s, uint8_t i) { emit_sse_rri(b, 0xF3u, 0x70u, d, s, i); }
static inline void emit_pshufd(x64_buf *b, int d, int s, uint8_t i)  { emit_sse_rri(b, 0x66u, 0x70u, d, s, i); }

static inline void emit_pshift_imm(x64_buf *b, uint8_t op, int subop, int dst, uint8_t sh) {
    x64_b(b, 0x66u);
    x64_rex(b, false, 0, 0, dst);
    x64_b(b, 0x0Fu);
    x64_b(b, op);
    x64_modrm_rr(b, subop, dst);
    x64_b(b, sh);
}

static inline void emit_psrlw_imm(x64_buf *b, int d, uint8_t s) { emit_pshift_imm(b, 0x71u, 2, d, s); }
static inline void emit_psllw_imm(x64_buf *b, int d, uint8_t s) { emit_pshift_imm(b, 0x71u, 6, d, s); }
static inline void emit_psrad_imm(x64_buf *b, int d, uint8_t s) { emit_pshift_imm(b, 0x72u, 4, d, s); }

static inline void emit_pextrw(x64_buf *b, int gpr, int xmm, uint8_t lane) {
    x64_b(b, 0x66u);
    x64_rex(b, false, gpr, 0, xmm);
    x64_b(b, 0x0Fu);
    x64_b(b, 0xC5u);
    x64_modrm_rr(b, gpr, xmm);
    x64_b(b, lane);
}

static inline void emit_pinsrw(x64_buf *b, int xmm, int gpr, uint8_t lane) {
    x64_b(b, 0x66u);
    x64_rex(b, false, xmm, 0, gpr);
    x64_b(b, 0x0Fu);
    x64_b(b, 0xC4u);
    x64_modrm_rr(b, xmm, gpr);
    x64_b(b, lane);
}

/* SSSE3 PSHUFB xmm1, [base + disp] (66 0F 38 00) */
static inline void emit_pshufb_mem(x64_buf *b, int dst, int base, int32_t disp) {
    x64_b(b, 0x66u);
    x64_rex(b, false, dst, 0, base);
    x64_b(b, 0x0Fu);
    x64_b(b, 0x38u);
    x64_b(b, 0x00u);
    x64_modrm_disp(b, dst, base, disp);
}

/* SSSE3 PMULHRSW xmm1, xmm2 (66 0F 38 0B): ((a * b + 0x4000) >> 15) */
static inline void emit_pmulhrsw(x64_buf *b, int dst, int src) {
    x64_b(b, 0x66u);
    x64_rex(b, false, dst, 0, src);
    x64_b(b, 0x0Fu);
    x64_b(b, 0x38u);
    x64_b(b, 0x0Bu);
    x64_modrm_rr(b, dst, src);
}

/* SSE2 MOVD [base + disp], xmm (66 0F 7E) */
static inline void emit_movd_store(x64_buf *b, int base, int32_t disp, int src) {
    emit_sse_store_disp(b, 0x66u, 0x7Eu, base, disp, src);
}

/* SSE2 MOVD xmm, [base + disp] (66 0F 6E) */
static inline void emit_movd_load(x64_buf *b, int dst, int base, int32_t disp) {
    emit_sse_load_disp(b, 0x66u, 0x6Eu, dst, base, disp);
}

/* MOVBE r16, [base + disp] with zero-extended upper 16 bits via xor + 66 0F 38 F0 */
static inline void emit_load_be16(x64_buf *b, int dst, int base, int32_t disp, bool has_movbe) {
    if (has_movbe) {
        x64_mov_ri32(b, dst, 0u);
        x64_b(b, 0x66u);
        x64_rex(b, false, dst, 0, base);
        x64_b(b, 0x0Fu);
        x64_b(b, 0x38u);
        x64_b(b, 0xF0u);
        x64_modrm_disp(b, dst, base, disp);
    } else {
        emit_load16z(b, dst, base, disp);
        x64_rol16_8(b, dst);
    }
}

/* MOVBE [base + disp], r16 (66 0F 38 F1) or rol16 + mov [base + disp], r16 */
static inline void emit_store_be16(x64_buf *b, int base, int32_t disp, int src, bool has_movbe) {
    if (has_movbe) {
        x64_b(b, 0x66u);
        x64_rex(b, false, src, 0, base);
        x64_b(b, 0x0Fu);
        x64_b(b, 0x38u);
        x64_b(b, 0xF1u);
        x64_modrm_disp(b, src, base, disp);
    } else {
        x64_rol16_8(b, src);
        emit_store16(b, base, disp, src);
    }
}

/* SSE4.1 PBLENDW xmm1, xmm2, imm8 (66 0F 3A 0E) */
static inline void emit_pblendw(x64_buf *b, int dst, int src, uint8_t mask) {
    x64_b(b, 0x66u);
    x64_rex(b, false, dst, 0, src);
    x64_b(b, 0x0Fu);
    x64_b(b, 0x3Au);
    x64_b(b, 0x0Eu);
    x64_modrm_rr(b, dst, src);
    x64_b(b, mask);
}
#endif /* RDV_PJIT_X64 */

/* --------------------------------------------------------------------------
 * W^X Dual-Mapped Executable Arenas, Generational Eviction & Feature Detection
 * -------------------------------------------------------------------------- */
#if RDV_PJIT_A64
static inline void pjit_set_writable(bool writable) {
#if defined(__APPLE__) && defined(__aarch64__)
#if defined(RDV2X_86BOX_HOST) && defined(USE_DYNAREC)
    writable = writable || (codegen_in_recompile && !pjit_inside_exec);
#endif
    if (__builtin_available(macOS 11.0, *))
        pthread_jit_write_protect_np(writable ? 0 : 1);
#else
    (void)writable;
#endif
}
#endif

static inline void pjit_call_kernel(rdv_pixel_span_jit_fn fn, rdv_pixel_jit_ctx *ctx) {
#if defined(__APPLE__) && defined(__aarch64__) && defined(RDV2X_86BOX_HOST) && defined(USE_DYNAREC)
    const bool restore_host_write = codegen_in_recompile != 0;
    if (restore_host_write) {
        pjit_inside_exec = true;
        pjit_set_writable(false);
    }
    fn(ctx);
    if (restore_host_write) {
        pjit_inside_exec = false;
        pjit_set_writable(true);
    }
#else
    fn(ctx);
#endif
}
enum {
    PJIT_CACHE_SLOTS = 2048u, /* power of two */
    PJIT_MAX_LOAD    = 1536u, /* 75% load triggers arena rotation/eviction */
    PJIT_MAX_PROBE   = 32u,
    PJIT_CODE_BYTES  = 2u * 1024u * 1024u,
    PJIT_MAX_KERNEL  = 8192u,
    PJIT_NUM_STRIPES = 16u
};

#if defined(_MSC_VER)
#define PJIT_THREAD_LOCAL __declspec(thread)
#else
#define PJIT_THREAD_LOCAL _Thread_local
#endif

typedef struct pjit_slot {
    uint64_t  key;
    uintptr_t fn; /* RX entry pointer, published with release semantics */
} pjit_slot;

typedef struct pjit_arena {
    uint8_t  *code_rw; /* writable-only mapping (never executed) */
    uint8_t  *code_rx; /* executable-only mapping (never written) */
    size_t    code_pos;
    size_t    code_cap;
    uint32_t  used_slots;
    uint64_t  gen;
    bool      wx_protected;
    pjit_slot slots[PJIT_CACHE_SLOTS];
} pjit_arena;

/* 64-byte cache-line padded reader-refcount stripes for lock-free arena pinning */
typedef struct pjit_stripe {
    volatile int32_t refs[2];
    uint8_t          pad[56];
} pjit_stripe;

#if defined(_MSC_VER)
__declspec(align(64))
#else
__attribute__((aligned(64)))
#endif
static pjit_stripe g_stripes[PJIT_NUM_STRIPES];
static volatile uint32_t g_stripe_rr = 0u;
static PJIT_THREAD_LOCAL int t_stripe_idx = -1;

typedef struct pjit_state {
    pjit_arena arenas[2];
    volatile uint32_t active_idx;
    uint64_t   next_gen;
    uint64_t   kernels_compiled;
    uint64_t   evictions;
    volatile uint32_t feature_mask;
    bool       initialized;
    bool       has_ssse3;
    bool       has_sse41;
    bool       has_movbe;
    bool       has_neon;
#ifdef _WIN32
    CRITICAL_SECTION lock;
#else
    pthread_mutex_t lock;
#endif
} pjit_state;

static pjit_state g_pjit;
#ifdef _WIN32
static INIT_ONCE g_pjit_once = INIT_ONCE_STATIC_INIT;
#else
static pthread_once_t g_pjit_once = PTHREAD_ONCE_INIT;
#endif

static inline uint32_t pjit_atomic_load_u32_acq(const volatile uint32_t *p) {
#if defined(__GNUC__) || defined(__clang__)
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
#elif defined(_MSC_VER)
    uint32_t v = *p;
    _ReadBarrier();
    return v;
#else
    return *p;
#endif
}

static inline uint32_t pjit_atomic_load_u32_seq(const volatile uint32_t *p) {
#if defined(__GNUC__) || defined(__clang__)
    return __atomic_load_n(p, __ATOMIC_SEQ_CST);
#elif defined(_MSC_VER)
    return (uint32_t)InterlockedCompareExchange((volatile LONG *)p, 0, 0);
#else
    return *p;
#endif
}

static inline void pjit_atomic_store_u32_seq(volatile uint32_t *p, uint32_t v) {
#if defined(__GNUC__) || defined(__clang__)
    __atomic_store_n(p, v, __ATOMIC_SEQ_CST);
#elif defined(_MSC_VER)
    InterlockedExchange((volatile LONG *)p, (LONG)v);
#else
    *p = v;
#endif
}

static inline uint64_t pjit_atomic_load_u64_acq(const volatile uint64_t *p) {
#if defined(__GNUC__) || defined(__clang__)
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
#elif defined(_MSC_VER)
    return (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)p, 0, 0);
#else
    return *p;
#endif
}

static inline void pjit_atomic_store_u64_rel(volatile uint64_t *p, uint64_t v) {
#if defined(__GNUC__) || defined(__clang__)
    __atomic_store_n(p, v, __ATOMIC_RELEASE);
#elif defined(_MSC_VER)
    InterlockedExchange64((volatile LONG64 *)p, (LONG64)v);
#else
    *p = v;
#endif
}

static inline void pjit_atomic_add_i32_seq(volatile int32_t *p, int32_t d) {
#if defined(__GNUC__) || defined(__clang__)
    (void)__atomic_add_fetch(p, d, __ATOMIC_SEQ_CST);
#elif defined(_MSC_VER)
    InterlockedExchangeAdd((volatile LONG *)p, (LONG)d);
#else
    *p += d;
#endif
}

static inline void pjit_atomic_sub_i32_rel(volatile int32_t *p, int32_t d) {
#if defined(__GNUC__) || defined(__clang__)
    (void)__atomic_sub_fetch(p, d, __ATOMIC_RELEASE);
#elif defined(_MSC_VER)
    InterlockedExchangeAdd((volatile LONG *)p, -(LONG)d);
#else
    *p -= d;
#endif
}

static inline int32_t pjit_atomic_load_i32_seq(const volatile int32_t *p) {
#if defined(__GNUC__) || defined(__clang__)
    return __atomic_load_n(p, __ATOMIC_SEQ_CST);
#elif defined(_MSC_VER)
    return (int32_t)InterlockedCompareExchange((volatile LONG *)p, 0, 0);
#else
    return *p;
#endif
}

static inline unsigned pjit_thread_stripe(void) {
    int s = t_stripe_idx;
    if (s < 0) {
#if defined(__GNUC__) || defined(__clang__)
        s = (int)(__atomic_fetch_add(&g_stripe_rr, 1u, __ATOMIC_RELAXED) & (PJIT_NUM_STRIPES - 1u));
#elif defined(_MSC_VER)
        s = (int)((uint32_t)InterlockedIncrement((volatile LONG *)&g_stripe_rr) &
                  (PJIT_NUM_STRIPES - 1u));
#else
        s = (int)((g_stripe_rr++) & (PJIT_NUM_STRIPES - 1u));
#endif
        t_stripe_idx = s;
    }
    return (unsigned)s;
}

static bool pjit_alloc_arena(pjit_arena *a, size_t cap) {
    if (a->code_rw && a->code_rx)
        return true;
    a->code_rw = NULL;
    a->code_rx = NULL;
    a->code_cap = 0u;
    a->code_pos = 0u;
    a->used_slots = 0u;
    a->wx_protected = false;

#if defined(_WIN32)
    /* Strict W^X via dual-mapped section: RW-only write view + RX-only exec view. */
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_EXECUTE_READWRITE,
                                        0u, (DWORD)cap, NULL);
    if (!mapping)
        return false;
    uint8_t *rw = (uint8_t *)MapViewOfFile(mapping, FILE_MAP_WRITE, 0u, 0u, cap);
    uint8_t *rx = (uint8_t *)MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_EXECUTE, 0u, 0u, cap);
    CloseHandle(mapping);
    if (!rw || !rx) {
        if (rw)
            UnmapViewOfFile(rw);
        if (rx)
            UnmapViewOfFile(rx);
        return false;
    }
    a->code_rw = rw;
    a->code_rx = rx;
    a->code_cap = cap;
    a->wx_protected = true;
    return true;
#elif defined(__APPLE__) && defined(__aarch64__) && defined(MAP_JIT)
    /* Strict W^X via Apple Silicon MAP_JIT + per-thread pthread_jit_write_protect_np. */
    void *mem = mmap(NULL, cap, PROT_READ | PROT_WRITE | PROT_EXEC,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_JIT, -1, 0);
    if (mem == MAP_FAILED)
        return false;
    a->code_rw = (uint8_t *)mem;
    a->code_rx = (uint8_t *)mem;
    a->code_cap = cap;
    a->wx_protected = true;
    return true;
#else
    /* Strict W^X via dual-mapped anonymous backing fd (memfd_create / shm_open). */
    int fd = -1;
#if defined(__linux__) && defined(SYS_memfd_create)
    fd = (int)syscall(SYS_memfd_create, "rdv_pjit", 1u /* MFD_CLOEXEC */);
#endif
#ifndef __ANDROID__
    /* Android's libc does not provide POSIX shared memory. */
    if (fd < 0) {
        static volatile uint32_t shm_seq = 0u;
        char name[64];
        const uint32_t seq =
#if defined(__GNUC__) || defined(__clang__)
            __atomic_fetch_add(&shm_seq, 1u, __ATOMIC_RELAXED);
#else
            shm_seq++;
#endif
        snprintf(name, sizeof(name), "/rdv_pjit_%ld_%u", (long)getpid(), seq);
        fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0)
            (void)shm_unlink(name);
    }
#endif
    if (fd < 0)
        return false;
    if (ftruncate(fd, (off_t)cap) != 0) {
        close(fd);
        return false;
    }
    void *rw = mmap(NULL, cap, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    void *rx = mmap(NULL, cap, PROT_READ | PROT_EXEC, MAP_SHARED, fd, 0);
    close(fd);
    if (rw == MAP_FAILED || rx == MAP_FAILED) {
        if (rw != MAP_FAILED)
            munmap(rw, cap);
        if (rx != MAP_FAILED)
            munmap(rx, cap);
        return false;
    }
    a->code_rw = (uint8_t *)rw;
    a->code_rx = (uint8_t *)rx;
    a->code_cap = cap;
    a->wx_protected = true;
    return true;
#endif
}

#if RDV_PJIT_X64
static void detect_x64_features(bool *out_ssse3, bool *out_sse41, bool *out_movbe) {
    unsigned int eax = 0u, ebx = 0u, ecx = 0u, edx = 0u;
#if defined(_MSC_VER)
    int info[4] = {0, 0, 0, 0};
    __cpuid(info, 1);
    ecx = (unsigned int)info[2];
    (void)eax; (void)ebx; (void)edx;
#else
    if (__get_cpuid(1u, &eax, &ebx, &ecx, &edx)) {
        (void)eax; (void)ebx; (void)edx;
    }
#endif
    *out_ssse3 = (ecx & (1u << 9u)) != 0u;
    *out_sse41 = (ecx & (1u << 19u)) != 0u;
    *out_movbe = (ecx & (1u << 22u)) != 0u;
}
#endif

static void pjit_init_impl(void) {
#ifdef _WIN32
    InitializeCriticalSection(&g_pjit.lock);
#else
    pthread_mutex_init(&g_pjit.lock, NULL);
#endif
    g_pjit.feature_mask = RDV_PJIT_FEAT_ALL;
    g_pjit.active_idx = 0u;
    g_pjit.next_gen = 1u;
#if RDV_PJIT_X64
    detect_x64_features(&g_pjit.has_ssse3, &g_pjit.has_sse41, &g_pjit.has_movbe);
    g_pjit.has_neon = false;
#else
    g_pjit.has_ssse3 = false;
    g_pjit.has_sse41 = false;
    g_pjit.has_movbe = false;
    g_pjit.has_neon = true;
#endif
    const char *disable_env = getenv("RDV2X_NO_PIXEL_JIT");
    if (disable_env && disable_env[0] != '\0' && disable_env[0] != '0') {
        rdv_pixel_jit_set_enabled(false);
        g_pjit.initialized = true;
        return;
    }
    if (pjit_alloc_arena(&g_pjit.arenas[0], PJIT_CODE_BYTES))
        pjit_atomic_store_u64_rel(&g_pjit.arenas[0].gen, g_pjit.next_gen);
    g_pjit.initialized = true;
}

#ifdef _WIN32
static BOOL CALLBACK pjit_init_win32(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    pjit_init_impl();
    return TRUE;
}
#endif

static void pjit_ensure_init(void) {
#ifdef _WIN32
    InitOnceExecuteOnce(&g_pjit_once, pjit_init_win32, NULL, NULL);
#else
    pthread_once(&g_pjit_once, pjit_init_impl);
#endif
}

static inline uint32_t pjit_hash(uint64_t k) {
    k ^= k >> 33u;
    k *= UINT64_C(0xff51afd7ed558ccd);
    k ^= k >> 33u;
    k *= UINT64_C(0xc4ceb9fe1a85ec53);
    k ^= k >> 33u;
    return (uint32_t)k & (PJIT_CACHE_SLOTS - 1u);
}

#if RDV_PJIT_X64
/* --------------------------------------------------------------------------
 * Code generation helpers for individual pixel pipeline stages
 *
 * Register contract inside compiled loop:
 *   RBP = rdv_pixel_jit_ctx *ctx
 *   R8  = uint8_t *dst_ptr
 *   R9  = uint8_t *z_ptr (when zmode || zwrite)
 *   R10 = uint32_t count (remaining pixels)
 *   R11 = const uint8_t *tex_base (local + src_base)
 *   R12 = uint32_t u
 *   R13 = uint32_t v
 *   R14 = uint32_t z (when zmode || zwrite || z_scissor_en)
 *   R15 = uint32_t q (persp_mode==2) or uint64_t const_recip (persp_mode==1)
 *   RBX = bits 0..2: dirty_flags (hit=1, zw=2, dw=4); bits 8..9: dith_idx (0..3)
 *   RAX, RCX, RDX, RSI, RDI = free scratch per pixel
 *
 *   XMM0 = active pixel [B, G, R, A] (4x uint16 in 0..255)
 *   XMM1..XMM5 = scratch
 *   XMM6 = live [cb, cg, cr, ca] (4x int32, 16.16) when iter_color
 *   XMM7 = live [dcb, dcg, dcr, dca] (4x int32) when iter_color
 *   XMM8 = c128 ([128 x 8])
 *   XMM9 = c255 ([255 x 8])
 *   XMM10 = zero ([0 x 8])
 *   XMM11 = fog_color16 (when fog_en)
 *   XMM12 = rgb565_shifts (when src_fmt==4 or dst_read565)
 *   XMM13 = rgb565_mask
 *   XMM14 = rgb565_scale
 *   XMM15 = rgb565_bias
 * -------------------------------------------------------------------------- */
#define CTX_OFF(field) ((int32_t)offsetof(rdv_pixel_jit_ctx, field))
#define CONST_OFF(field) ((int32_t)offsetof(rdv_pjit_consts, field))

/* Emit normalized divide-by-255 on 4x16-bit product sum in xmm_dst:
 * biased = sum + 128; res = (biased + (biased >> 8)) >> 8. Clobbers xmm_tmp. */
static void emit_div255_w(x64_buf *b, int xmm_dst, int xmm_tmp) {
    emit_paddw(b, xmm_dst, XMM8); /* + 128 */
    emit_movdqa(b, xmm_tmp, xmm_dst);
    emit_psrlw_imm(b, xmm_tmp, 8u);
    emit_paddw(b, xmm_dst, xmm_tmp);
    emit_psrlw_imm(b, xmm_dst, 8u);
}

/* Interleaved dual-pair RGB565 unpack for maximum Out-of-Order ILP on x86-64. */
static void emit_unpack565_dual_xmm(x64_buf *b, int xmm_a, int xmm_b, bool nopad) {
    emit_pmullw(b, xmm_a, XMM12);
    emit_pmullw(b, xmm_b, XMM12);
    emit_pand(b, xmm_a, XMM13);
    emit_pand(b, xmm_b, XMM13);
    if (nopad) {
        emit_psrlw_imm(b, xmm_a, 8u);
        emit_psrlw_imm(b, xmm_b, 8u);
    } else {
        emit_psrlw_imm(b, xmm_a, 10u);
        emit_psrlw_imm(b, xmm_b, 10u);
        emit_pmullw(b, xmm_a, XMM14);
        emit_pmullw(b, xmm_b, XMM14);
        emit_paddw(b, xmm_a, XMM15);
        emit_paddw(b, xmm_b, XMM15);
        emit_psrlw_imm(b, xmm_a, 7u);
        emit_psrlw_imm(b, xmm_b, 7u);
    }
}

/* Unpack 1 or 2 RGB565 words already broadcast in xmm_dst (low 64 = w0, high 64 = w1). */
static void emit_unpack565_xmm(x64_buf *b, int xmm_dst, bool nopad) {
    emit_pmullw(b, xmm_dst, XMM12);
    emit_pand(b, xmm_dst, XMM13);
    if (nopad) {
        emit_psrlw_imm(b, xmm_dst, 8u);
    } else {
        emit_psrlw_imm(b, xmm_dst, 10u);
        emit_pmullw(b, xmm_dst, XMM14);
        emit_paddw(b, xmm_dst, XMM15);
        emit_psrlw_imm(b, xmm_dst, 7u);
    }
}

/* Unpack 1 or 2 ARGB4444 words already broadcast in xmm_dst (low 64 = w0, high 64 = w1).
 * Uses r_consts (pointing to g_consts) and XMM5 as scratch. */
static void emit_unpack4444_xmm(x64_buf *b, int xmm_dst, bool nopad, int r_consts) {
    emit_movdqa_load(b, XMM5, r_consts, CONST_OFF(argb4444_shifts));
    emit_pmullw(b, xmm_dst, XMM5);
    emit_psrlw_imm(b, xmm_dst, 12u);
    if (nopad) {
        emit_psllw_imm(b, xmm_dst, 4u);
    } else {
        emit_movdqa_load(b, XMM5, r_consts, CONST_OFF(argb4444_scale));
        emit_pmullw(b, xmm_dst, XMM5);
    }
}

/* Unpack 1 or 2 ARGB1555 words already broadcast in xmm_dst (low 64 = w0, high 64 = w1).
 * Uses r_consts (pointing to g_consts), XMM4, XMM5 as scratch. */
static void emit_unpack1555_xmm(x64_buf *b, int xmm_dst, bool nopad, int r_consts) {
    emit_movdqa(b, XMM4, xmm_dst);
    emit_movdqa_load(b, XMM5, r_consts, CONST_OFF(argb1555_amask));
    emit_pand(b, XMM4, XMM5);
    emit_psrlw_imm(b, XMM4, 15u);
    emit_movdqa_load(b, XMM5, r_consts, CONST_OFF(argb1555_ascale));
    emit_pmullw(b, XMM4, XMM5);
    emit_movdqa_load(b, XMM5, r_consts, CONST_OFF(argb1555_shifts));
    emit_pmullw(b, xmm_dst, XMM5);
    emit_movdqa_load(b, XMM5, r_consts, CONST_OFF(argb1555_mask));
    emit_pand(b, xmm_dst, XMM5);
    if (nopad) {
        emit_psrlw_imm(b, xmm_dst, 8u);
    } else {
        emit_psrlw_imm(b, xmm_dst, 11u);
        emit_movdqa_load(b, XMM5, r_consts, CONST_OFF(argb1555_scale));
        emit_pmullw(b, xmm_dst, XMM5);
        emit_movdqa_load(b, XMM5, r_consts, CONST_OFF(argb1555_bias));
        emit_paddw(b, xmm_dst, XMM5);
        emit_psrlw_imm(b, xmm_dst, 6u);
    }
    emit_por(b, xmm_dst, XMM4);
}

/* Broadcast a single 16-bit value in gpr to low 4 lanes of xmm_dst. */
static void emit_splat16_lo(x64_buf *b, int xmm_dst, int gpr) {
    emit_movd_to_xmm(b, xmm_dst, gpr);
    emit_pshuflw(b, xmm_dst, xmm_dst, 0x00u);
}

/* Broadcast a single 16-bit value in gpr to all 8 lanes of xmm_dst. */
static void emit_splat16_all(x64_buf *b, int xmm_dst, int gpr) {
    emit_movd_to_xmm(b, xmm_dst, gpr);
    emit_pshuflw(b, xmm_dst, xmm_dst, 0x00u);
    emit_pshufd(b, xmm_dst, xmm_dst, 0x00u);
}

/* Pack two 16-bit words (gpr_lo, gpr_hi) so low 64 bits = [gpr_lo x 4],
 * high 64 bits = [gpr_hi x 4]. Zero temp XMM register needed! */
static void emit_splat16_pair(x64_buf *b, int xmm_dst, int gpr_lo, int gpr_hi) {
    emit_movd_to_xmm(b, xmm_dst, gpr_lo);
    emit_pinsrw(b, xmm_dst, gpr_hi, 4u);
    emit_pshuflw(b, xmm_dst, xmm_dst, 0x00u);
    emit_pshufhw(b, xmm_dst, xmm_dst, 0x00u);
}

/* Emit texture_axis_wide on 64-bit reg (tu or tv) -> 32-bit result in same reg.
 * Clobbers r_tmp. */
static void emit_tex_axis(x64_buf *b, int reg, int r_tmp, bool clamp,
                          int32_t mask_f_off, int32_t edge_off) {
    if (!clamp) {
        x64_shr_ri32(b, reg, 8u);
        x64_and_rm32(b, reg, X64_RBP, mask_f_off);
    } else {
        /* if (reg < 0) reg = 0; else { c = (uint64)reg >> 8; reg = min(c, edge); } */
        x64_mov_ri32(b, r_tmp, 0u);
        x64_test_rr64(b, reg, reg);
        emit_cmovcc64(b, X64_CC_S, reg, r_tmp);
        x64_shr_ri64(b, reg, 8u);
        x64_load32(b, r_tmp, X64_RBP, edge_off); /* zero-extended to 64-bit! */
        emit_cmp_rr64(b, reg, r_tmp);
        emit_cmovcc64(b, X64_CC_A, reg, r_tmp);
    }
}

/* Emit Z comparison jump-if-fail for zmode (1..6 or RDV_Z_LEQUAL_PLUS_ONE=8).
 * new_z in r_new, old_z in r_old. Returns patch site for jump to skip_pixel. */
static size_t emit_z_compare_fail(x64_buf *b, unsigned zmode, int r_new, int r_old, int r_tmp) {
    int fail_cc = X64_CC_AE;
    if (zmode == RDV_Z_LEQUAL_PLUS_ONE) {
        x64_lea_disp32(b, r_tmp, r_old, 1);
        x64_cmp_rr32(b, r_new, r_tmp);
        return x64_jcc_rel32(b, X64_CC_A, 0);
    }
    x64_cmp_rr32(b, r_new, r_old);
    switch (zmode) {
    case 1u: fail_cc = X64_CC_AE; break; /* <  fails on >= */
    case 2u: fail_cc = X64_CC_NE; break; /* == fails on != */
    case 3u: fail_cc = X64_CC_A;  break; /* <= fails on >  */
    case 4u: fail_cc = X64_CC_BE; break; /* >  fails on <= */
    case 5u: fail_cc = X64_CC_E;  break; /* != fails on == */
    case 6u: fail_cc = X64_CC_B;  break; /* >= fails on <  */
    default: fail_cc = X64_CC_NE; break;
    }
    return x64_jcc_rel32(b, fail_cc, 0);
}

/* Emit saturate int64 reg to [INT32_MIN, INT32_MAX]. Clobbers r_tmp. */
static void emit_sat_i32(x64_buf *b, int reg, int r_tmp) {
    x64_mov_ri64(b, r_tmp, (uint64_t)(int64_t)INT32_MIN);
    emit_cmp_rr64(b, reg, r_tmp);
    emit_cmovcc64(b, X64_CC_L, reg, r_tmp);
    x64_mov_ri64(b, r_tmp, (uint64_t)(int64_t)INT32_MAX);
    emit_cmp_rr64(b, reg, r_tmp);
    emit_cmovcc64(b, X64_CC_G, reg, r_tmp);
}

/* Emit horizontal+vertical bilinear on XMM0 (left pair: [c00, c01]) and
 * XMM1 (right pair: [c10, c11]) with splatted fu in XMM2 (all 8 lanes) and
 * splatted fv in XMM3 (low 4 lanes). Zero memory traffic!
 * Result [B, G, R, A] left in low 64 bits of XMM0. */
static void emit_bilinear_xmm_regs(x64_buf *b) {
    /* Horizontal: XMM4 = 256 - fu (via 255 - fu + 1? Even faster: sub from c256?
     * Wait: XMM2 = fu (0..255), XMM9 = 255 -> XMM4 = 255 - fu, then we want 256 - fu = (255-fu)+1!
     * Or: (left * (256 - fu) + right * fu + 128) >> 8 = (left * 256 + (right - left) * fu + 128) >> 8
     * WAIT: right - left is signed [-255, +255], (right - left)*fu fits in signed int16?
     * Check: -255 * 255 = -65025 (overflows int16!). So use unsigned:
     * left * (255 - fu) + left + right * fu + 128!
     * CHECK: left * (256 - fu) + right * fu + 128 = left*(255-fu) + right*fu + left + 128!
     * Zero extra constant needed: XMM9 is ALREADY 255 in all 8 lanes!! */
    emit_movdqa(b, XMM4, XMM9);
    emit_psubw(b, XMM4, XMM2);   /* 255 - fu */
    emit_pmullw(b, XMM4, XMM0);  /* left * (255 - fu) */
    emit_paddw(b, XMM4, XMM0);   /* left * (256 - fu) */
    emit_pmullw(b, XMM1, XMM2);  /* right * fu */
    emit_paddw(b, XMM4, XMM1);
    emit_paddw(b, XMM4, XMM8);   /* + 128 */
    emit_psrlw_imm(b, XMM4, 8u); /* horizontal: low64 = top, high64 = bottom */
    /* Vertical: XMM0 = top, XMM1 = bottom, XMM3 = fv */
    emit_pshufd(b, XMM1, XMM4, 0xEEu);
    emit_movdqa(b, XMM0, XMM9);
    emit_psubw(b, XMM0, XMM3);   /* 255 - fv */
    emit_pmullw(b, XMM0, XMM4);  /* top * (255 - fv) */
    emit_paddw(b, XMM0, XMM4);   /* top * (256 - fv) */
    emit_pmullw(b, XMM1, XMM3);  /* bottom * fv */
    emit_paddw(b, XMM0, XMM1);
    emit_paddw(b, XMM0, XMM8);   /* + 128 */
    emit_psrlw_imm(b, XMM0, 8u);
}

/* Emit Z comparison pass flag: r_out = z_compare(zmode, r_new, r_old) ? 1 : 0.
 * Clobbers r_tmp (for RDV_Z_LEQUAL_PLUS_ONE). r_out must not alias r_new/r_old/r_tmp. */
static void emit_z_pass_setcc(x64_buf *b, unsigned zmode, int r_new, int r_old,
                              int r_tmp, int r_out) {
    int pass_cc;
    if (zmode == RDV_Z_LEQUAL_PLUS_ONE) {
        x64_lea_disp32(b, r_tmp, r_old, 1);
        x64_cmp_rr32(b, r_new, r_tmp);
        pass_cc = X64_CC_BE;
    } else {
        x64_cmp_rr32(b, r_new, r_old);
        switch (zmode) {
        case 1u: pass_cc = X64_CC_B;  break; /* <  */
        case 2u: pass_cc = X64_CC_E;  break; /* == */
        case 3u: pass_cc = X64_CC_BE; break; /* <= */
        case 4u: pass_cc = X64_CC_A;  break; /* >  */
        case 5u: pass_cc = X64_CC_NE; break; /* != */
        case 6u: pass_cc = X64_CC_AE; break; /* >= */
        default: pass_cc = X64_CC_E;  break;
        }
    }
    x64_setcc(b, pass_cc, r_out);
    x64_movzx_r32_r8(b, r_out, r_out);
}

/* Clamp 16.16 signed fixed-point fog factor in r_val to [0..255] in-place. Clobbers r_tmp. */
static void emit_clamp_fog_gpr(x64_buf *b, int r_val, int r_tmp) {
    x64_sar_ri32(b, r_val, 16u);
    x64_mov_ri32(b, r_tmp, 0u);
    x64_test_rr32(b, r_val, r_val);
    x64_cmovcc32(b, X64_CC_S, r_val, r_tmp);
    x64_mov_ri32(b, r_tmp, 255u);
    x64_cmp_ri32(b, r_val, 255u);
    x64_cmovcc32(b, X64_CC_G, r_val, r_tmp);
}

/* Pack 0xAARRGGBB in EAX into 16-bit native RGB565 in r_out (clobbers EAX, EDX, ECX). */
static void emit_pack_rgb565_from_eax(x64_buf *b, int r_out) {
    x64_mov_rr32(b, X64_RDX, X64_RAX);
    x64_shr_ri32(b, X64_RDX, 8u);
    x64_and_ri32(b, X64_RDX, 0xf800u);
    x64_mov_rr32(b, X64_RCX, X64_RAX);
    x64_shr_ri32(b, X64_RCX, 5u);
    x64_and_ri32(b, X64_RCX, 0x07e0u);
    x64_or_rr32(b, X64_RDX, X64_RCX);
    x64_shr_ri32(b, X64_RAX, 3u);
    x64_and_ri32(b, X64_RAX, 0x001fu);
    x64_or_rr32(b, X64_RDX, X64_RAX);
    if (r_out != X64_RDX)
        x64_mov_rr32(b, r_out, X64_RDX);
}

/* XMM0 contains two [B,G,R,A] groups with 0..255 lanes. Scale down to
 * [5,6,5,0] bits, position their fields, then swap to big-endian VRAM order. */
static void emit_pack_rgb565_pair(x64_buf *b) {
    x64_mov_ri64(b, X64_RAX, (uintptr_t)&g_consts);
    emit_sse_load_disp(b, 0x66u, 0xe4u, XMM0, X64_RAX, CONST_OFF(rgb565_pack_quant));
    emit_sse_load_disp(b, 0x66u, 0xf5u, XMM0, X64_RAX, CONST_OFF(rgb565_pack_place));
    emit_pshufd(b, XMM1, XMM0, 0xb1u); /* swap B|G and R dwords within each pixel */
    emit_por(b, XMM0, XMM1);
    emit_pshufb_mem(b, XMM0, X64_RAX, CONST_OFF(rgb565_pair_be));
}

static void emit_step_uvq(x64_buf *b, unsigned persp_mode) {
    emit_add_rm32(b, X64_R12, X64_RBP, CTX_OFF(du));
    emit_add_rm32(b, X64_R13, X64_RBP, CTX_OFF(dv));
    if (persp_mode == RDV_PJIT_PERSP_VARY_Q)
        emit_add_rm32(b, X64_R15, X64_RBP, CTX_OFF(dq));
}

/* Project (R12=u, R13=v, R15=q/const_recip) + swap_uv + wrap/clamp -> uf in EAX, vf in EDX. */
static void emit_project_uv(x64_buf *b, rdv_pixel_jit_key key) {
    const unsigned persp_mode   = (unsigned)key.f.persp_mode;
    const bool     refine       = key.f.refine_seed != 0u;
    const bool     keep_wide    = key.f.keep_wide != 0u;
    const bool     zero_uses_uv = key.f.zero_uses_uv != 0u;
    const bool     swap_uv      = key.f.swap_uv != 0u;
    const bool     u_clamp      = key.f.u_clamp != 0u;
    const bool     v_clamp      = key.f.v_clamp != 0u;

    if (persp_mode == RDV_PJIT_PERSP_AFFINE) {
        x64_movsxd(b, X64_RAX, X64_R12);
        x64_movsxd(b, X64_RDX, X64_R13);
    } else if (persp_mode == RDV_PJIT_PERSP_CONST_Q) {
        x64_load32(b, X64_RCX, X64_RBP, CTX_OFF(const_shift));
        x64_load64(b, X64_RSI, X64_RBP, CTX_OFF(const_bias));
        x64_movsxd(b, X64_RAX, X64_R12);
        x64_imul_rr(b, true, X64_RAX, X64_R15);
        x64_mov_rr64(b, X64_RDX, X64_RAX);
        emit_sar_ri64(b, X64_RDX, 63u);
        emit_and_rr64(b, X64_RDX, X64_RSI);
        x64_add_rr64(b, X64_RAX, X64_RDX);
        emit_sar_cl64(b, X64_RAX);
        x64_movsxd(b, X64_RDX, X64_R13);
        x64_imul_rr(b, true, X64_RDX, X64_R15);
        x64_mov_rr64(b, X64_RDI, X64_RDX);
        emit_sar_ri64(b, X64_RDI, 63u);
        emit_and_rr64(b, X64_RDI, X64_RSI);
        x64_add_rr64(b, X64_RDX, X64_RDI);
        emit_sar_cl64(b, X64_RDX);
        if (!keep_wide) {
            emit_sat_i32(b, X64_RAX, X64_RDI);
            emit_sat_i32(b, X64_RDX, X64_RDI);
        }
    } else {
        /* RDV_PJIT_PERSP_VARY_Q */
        x64_test_rr32(b, X64_R15, X64_R15);
        const size_t qz_patch = x64_jcc_rel32(b, X64_CC_E, 0);
        x64_bsr32(b, X64_RCX, X64_R15);
        x64_xor_ri32(b, X64_RCX, 31u);
        x64_mov_rr32(b, X64_RSI, X64_R15);
        x64_shl_cl32(b, X64_RSI);
        x64_mov_rr32(b, X64_RDX, X64_RSI);
        x64_shr_ri32(b, X64_RDX, 19u);
        x64_load64(b, X64_RDI, X64_RBP, CTX_OFF(seed_table));
        emit_load32_sib4(b, X64_RDI, X64_RDI, X64_RDX);
        x64_mov_ri32(b, X64_RAX, 38u);
        x64_sub_rr32(b, X64_RAX, X64_RCX);
        x64_mov_rr32(b, X64_RCX, X64_RAX);
        if (refine) {
            x64_imul_rr(b, true, X64_RSI, X64_RDI);
            x64_mov_ri64(b, X64_RAX, UINT64_C(0x8000000000000000));
            emit_sub_rr64(b, X64_RAX, X64_RSI);
            x64_shr_ri64(b, X64_RAX, 31u);
            x64_imul_rr(b, true, X64_RDI, X64_RAX);
            x64_add_ri64(b, X64_RDI, 0x40000000);
            x64_shr_ri64(b, X64_RDI, 31u);
            x64_mov_rr32(b, X64_RDI, X64_RDI);
        }
        x64_mov_ri32(b, X64_RSI, 1u);
        emit_shl_cl64(b, X64_RSI);
        x64_sub_ri64(b, X64_RSI, 1);
        x64_movsxd(b, X64_RAX, X64_R12);
        x64_imul_rr(b, true, X64_RAX, X64_RDI);
        x64_mov_rr64(b, X64_RDX, X64_RAX);
        emit_sar_ri64(b, X64_RDX, 63u);
        emit_and_rr64(b, X64_RDX, X64_RSI);
        x64_add_rr64(b, X64_RAX, X64_RDX);
        emit_sar_cl64(b, X64_RAX);
        x64_movsxd(b, X64_RDX, X64_R13);
        x64_imul_rr(b, true, X64_RDX, X64_RDI);
        x64_mov_rr64(b, X64_RDI, X64_RDX);
        emit_sar_ri64(b, X64_RDI, 63u);
        emit_and_rr64(b, X64_RDI, X64_RSI);
        x64_add_rr64(b, X64_RDX, X64_RDI);
        emit_sar_cl64(b, X64_RDX);
        if (!keep_wide) {
            emit_sat_i32(b, X64_RAX, X64_RDI);
            emit_sat_i32(b, X64_RDX, X64_RDI);
        }
        const size_t q_done_patch = x64_jmp_rel32(b, 0);
        x64_patch_rel32(b, qz_patch, b->pos);
        if (zero_uses_uv) {
            x64_movsxd(b, X64_RAX, X64_R12);
            x64_movsxd(b, X64_RDX, X64_R13);
        } else {
            x64_mov_ri32(b, X64_RAX, 0u);
            x64_mov_ri32(b, X64_RDX, 0u);
        }
        x64_patch_rel32(b, q_done_patch, b->pos);
    }

    if (swap_uv) {
        x64_mov_rr64(b, X64_RSI, X64_RAX);
        x64_mov_rr64(b, X64_RAX, X64_RDX);
        x64_mov_rr64(b, X64_RDX, X64_RSI);
    }
    emit_tex_axis(b, X64_RAX, X64_RCX, u_clamp, CTX_OFF(umask_f), CTX_OFF(u_edge));
    emit_tex_axis(b, X64_RDX, X64_RCX, v_clamp, CTX_OFF(vmask_f), CTX_OFF(v_edge));
}

/* Bilinear sample from uf in EAX, vf in EDX -> unpacked [B,G,R,A] in XMM0 lo64.
 * Preserves XMM5 for src_fmt==4 (RGB565) and src_fmt==8 (4-bit indexed)! */
static void emit_sample_bilinear_1px(x64_buf *b, rdv_pixel_jit_key key,
                                     bool has_sse41, bool need_alpha) {
    const unsigned src_fmt   = (unsigned)key.f.src_fmt;
    const bool     src_nopad = key.f.src_nopad != 0u;
    const bool     src_bgr   = key.f.src_bgr != 0u;
    const bool     u_clamp   = key.f.u_clamp != 0u;
    const bool     v_clamp   = key.f.v_clamp != 0u;

    x64_mov_rr32(b, X64_RCX, X64_RAX);
    x64_and_ri32(b, X64_RCX, 255u);
    emit_splat16_all(b, XMM2, X64_RCX);
    x64_mov_rr32(b, X64_RCX, X64_RDX);
    x64_and_ri32(b, X64_RCX, 255u);
    emit_splat16_lo(b, XMM3, X64_RCX);

    x64_shr_ri32(b, X64_RAX, 8u);
    x64_shr_ri32(b, X64_RDX, 8u);
    x64_lea_disp32(b, X64_RSI, X64_RAX, 1);
    if (!u_clamp) {
        x64_and_rm32(b, X64_RSI, X64_RBP, CTX_OFF(umask));
    } else {
        x64_cmp_rm32(b, X64_RAX, X64_RBP, CTX_OFF(umask));
        x64_cmovcc32(b, X64_CC_E, X64_RSI, X64_RAX);
    }
    x64_lea_disp32(b, X64_RDI, X64_RDX, 1);
    if (!v_clamp) {
        x64_and_rm32(b, X64_RDI, X64_RBP, CTX_OFF(vmask));
    } else {
        x64_cmp_rm32(b, X64_RDX, X64_RBP, CTX_OFF(vmask));
        x64_cmovcc32(b, X64_CC_E, X64_RDI, X64_RDX);
    }
    emit_imul_rm32(b, X64_RDX, X64_RBP, CTX_OFF(src_stride));
    emit_imul_rm32(b, X64_RDI, X64_RBP, CTX_OFF(src_stride));
    x64_add_rr64(b, X64_RDX, X64_R11);
    x64_add_rr64(b, X64_RDI, X64_R11);

    if (src_fmt == 8u) {
        x64_store32(b, X64_RBP, CTX_OFF(tmp_v0), X64_RSI);
        x64_mov_rr32(b, X64_RCX, X64_RAX);
        x64_shr_ri32(b, X64_RCX, 1u);
        x64_load8z_idx(b, X64_RSI, X64_RDX, X64_RCX);
        x64_load8z_idx(b, X64_RCX, X64_RDI, X64_RCX);
        x64_shl_ri32(b, X64_RCX, 8u);
        x64_or_rr32(b, X64_RSI, X64_RCX);
        x64_mov_rr32(b, X64_RCX, X64_RSI);
        x64_shr_ri32(b, X64_RCX, 4u);
        emit_test_ri32(b, X64_RAX, 1u);
        x64_cmovcc32(b, X64_CC_E, X64_RSI, X64_RCX);
        x64_load64(b, X64_RAX, X64_RBP, CTX_OFF(pal64));
        x64_mov_rr32(b, X64_RCX, X64_RSI);
        x64_and_ri32(b, X64_RCX, 15u);
        emit_movq_load_sib8_disp(b, XMM0, X64_RAX, X64_RCX, 0);
        x64_shr_ri32(b, X64_RSI, 8u);
        x64_and_ri32(b, X64_RSI, 15u);
        emit_movhps_load_sib8_disp(b, XMM0, X64_RAX, X64_RSI, 0);
        x64_load32(b, X64_RAX, X64_RBP, CTX_OFF(tmp_v0));
        x64_mov_rr32(b, X64_RCX, X64_RAX);
        x64_shr_ri32(b, X64_RCX, 1u);
        x64_load8z_idx(b, X64_RSI, X64_RDX, X64_RCX);
        x64_load8z_idx(b, X64_RCX, X64_RDI, X64_RCX);
        x64_shl_ri32(b, X64_RCX, 8u);
        x64_or_rr32(b, X64_RSI, X64_RCX);
        x64_mov_rr32(b, X64_RCX, X64_RSI);
        x64_shr_ri32(b, X64_RCX, 4u);
        emit_test_ri32(b, X64_RAX, 1u);
        x64_cmovcc32(b, X64_CC_E, X64_RSI, X64_RCX);
        x64_load64(b, X64_RAX, X64_RBP, CTX_OFF(pal64));
        x64_mov_rr32(b, X64_RCX, X64_RSI);
        x64_and_ri32(b, X64_RCX, 15u);
        emit_movq_load_sib8_disp(b, XMM1, X64_RAX, X64_RCX, 0);
        x64_shr_ri32(b, X64_RSI, 8u);
        x64_and_ri32(b, X64_RSI, 15u);
        emit_movhps_load_sib8_disp(b, XMM1, X64_RAX, X64_RSI, 0);
        emit_bilinear_xmm_regs(b);
    } else {
        const bool chroma_en      = key.f.chroma_en != 0u;
        const bool chroma_magenta = key.f.chroma_magenta != 0u;
        emit_load16z_sib2(b, X64_RCX, X64_RDX, X64_RAX);
        x64_rol16_8(b, X64_RCX); /* w00 */
        emit_load16z_sib2(b, X64_RAX, X64_RDI, X64_RAX);
        x64_rol16_8(b, X64_RAX); /* w01 */
        emit_splat16_pair(b, XMM0, X64_RCX, X64_RAX);
        if (chroma_en) {
            x64_shl_ri32(b, X64_RAX, 16u);
            x64_or_rr32(b, X64_RAX, X64_RCX);
            x64_store32(b, X64_RBP, CTX_OFF(tmp_u0), X64_RAX); /* w00 | (w01 << 16) */
        }
        emit_load16z_sib2(b, X64_RCX, X64_RDX, X64_RSI);
        x64_rol16_8(b, X64_RCX); /* w10 */
        emit_load16z_sib2(b, X64_RAX, X64_RDI, X64_RSI);
        x64_rol16_8(b, X64_RAX); /* w11 */
        emit_splat16_pair(b, XMM1, X64_RCX, X64_RAX);
        if (chroma_en) {
            x64_shl_ri32(b, X64_RAX, 16u);
            x64_or_rr32(b, X64_RAX, X64_RCX);
            x64_store32(b, X64_RBP, CTX_OFF(tmp_v0), X64_RAX); /* w10 | (w11 << 16) */
        }
        if (src_fmt == 4u) {
            emit_unpack565_dual_xmm(b, XMM0, XMM1, src_nopad);
            if (chroma_en) {
                /* Unmatched RGB565 taps supply alpha=255 before bilinear blending with alpha=0 matches */
                if (has_sse41) {
                    emit_pblendw(b, XMM0, XMM9, 0x88u);
                    emit_pblendw(b, XMM1, XMM9, 0x88u);
                } else {
                    x64_mov_ri64(b, X64_RAX, (uintptr_t)&g_consts);
                    emit_movdqa_load(b, XMM4, X64_RAX, CONST_OFF(alpha255));
                    emit_por(b, XMM0, XMM4);
                    emit_por(b, XMM1, XMM4);
                }
            }
        } else {
            x64_mov_ri64(b, X64_RAX, (uintptr_t)&g_consts);
            if (src_fmt == 5u) {
                emit_unpack4444_xmm(b, XMM0, src_nopad, X64_RAX);
                emit_unpack4444_xmm(b, XMM1, src_nopad, X64_RAX);
            } else {
                emit_unpack1555_xmm(b, XMM0, src_nopad, X64_RAX);
                emit_unpack1555_xmm(b, XMM1, src_nopad, X64_RAX);
            }
        }
        if (src_bgr) {
            emit_pshuflw(b, XMM0, XMM0, 0xC6u);
            emit_pshufhw(b, XMM0, XMM0, 0xC6u);
            emit_pshuflw(b, XMM1, XMM1, 0xC6u);
            emit_pshufhw(b, XMM1, XMM1, 0xC6u);
        }
        if (chroma_en) {
            /* Replace each matched tap with chroma_color (0 or magenta 0x00801080) */
            if (chroma_magenta) {
                x64_mov_ri64(b, X64_RAX, (uintptr_t)&g_consts);
                emit_movdqa_load(b, XMM4, X64_RAX, CONST_OFF(chroma_magenta16));
            } else {
                emit_pxor(b, XMM4, XMM4);
            }
            const int32_t pair_offs[2] = {CTX_OFF(tmp_u0), CTX_OFF(tmp_v0)};
            const int pair_xmms[2] = {XMM0, XMM1};
            for (unsigned p = 0u; p < 2u; ++p) {
                x64_load32(b, X64_RSI, X64_RBP, pair_offs[p]);
                for (unsigned h = 0u; h < 2u; ++h) {
                    x64_mov_rr32(b, X64_RAX, X64_RSI);
                    if (h == 1u)
                        x64_shr_ri32(b, X64_RAX, 16u);
                    else
                        x64_and_ri32(b, X64_RAX, 0xffffu);
                    x64_mov_rr32(b, X64_RDX, X64_RAX);
                    x64_shl_ri32(b, X64_RDX, 16u);
                    x64_or_rr32(b, X64_RAX, X64_RDX);
                    x64_load32(b, X64_RDX, X64_RBP, CTX_OFF(chroma_val));
                    x64_xor_rr32(b, X64_RAX, X64_RDX);
                    x64_load32(b, X64_RDX, X64_RBP, CTX_OFF(chroma_mask));
                    x64_and_rr32(b, X64_RAX, X64_RDX);
                    const size_t no_tap_match = x64_jcc_rel32(b, X64_CC_NE, 0);
                    if (has_sse41) {
                        emit_pblendw(b, pair_xmms[p], XMM4, h == 0u ? 0x0Fu : 0xF0u);
                    } else if (h == 0u) {
                        /* Replace low 64 bits while keeping high 64 bits */
                        emit_movdqa(b, XMM5, XMM4);
                        emit_punpckhqdq(b, XMM5, pair_xmms[p]);
                        emit_movdqa(b, pair_xmms[p], XMM5);
                    } else {
                        /* Replace high 64 bits while keeping low 64 bits */
                        emit_punpcklqdq(b, pair_xmms[p], XMM4);
                    }
                    x64_patch_rel32(b, no_tap_match, b->pos);
                }
            }
        }
        emit_bilinear_xmm_regs(b);
        if (src_fmt == 4u && need_alpha && !chroma_en) {
            if (has_sse41) {
                emit_pblendw(b, XMM0, XMM9, 0x08u);
            } else {
                x64_mov_ri32(b, X64_RAX, 255u);
                emit_pinsrw(b, XMM0, X64_RAX, 3u);
            }
        }
    }
}

/* --------------------------------------------------------------------------
 * Main state-specialized span kernel compiler (2-pixel SIMD + 1-pixel tail)
 * -------------------------------------------------------------------------- */
static bool compile_pixel_kernel(x64_buf *b, rdv_pixel_jit_key key,
                                 bool has_ssse3, bool has_sse41, bool has_movbe) {
    const unsigned dst_fmt        = (unsigned)key.f.dst_fmt;
    const unsigned src_func       = (unsigned)key.f.src_func;
    const unsigned src_fmt        = (unsigned)key.f.src_fmt;
    const bool     bilinear       = key.f.src_filter != 0u;
    const bool     src_nopad      = key.f.src_nopad != 0u;
    const bool     src_bgr        = key.f.src_bgr != 0u;
    const bool     dst_nopad      = key.f.dst_nopad != 0u;
    const bool     dst_bgr        = key.f.dst_bgr != 0u;
    const unsigned persp_mode     = (unsigned)key.f.persp_mode;
    const unsigned zmode          = (unsigned)key.f.zmode;
    const bool     zwrite         = key.f.zwrite != 0u;
    const bool     z_scissor_en   = key.f.z_scissor_en != 0u;
    const bool     chroma_en      = key.f.chroma_en != 0u;
    const bool     chroma_magenta = key.f.chroma_magenta != 0u;
    const bool     alpha_test_en  = key.f.alpha_test_en != 0u;
    const unsigned blend_mode     = (unsigned)key.f.blend_mode;
    const bool     read_dst       = key.f.read_dst != 0u;
    const bool     fog_en         = key.f.fog_en != 0u;
    const bool     fog_q8         = key.f.fog_q8 != 0u;
    const bool     mod_q8         = key.f.mod_q8 != 0u;
    const bool     dither_en      = dst_fmt == 4u && key.f.dither_en != 0u;
    const bool     iter_color     = key.f.iter_color != 0u;
    const bool     iter_f         = key.f.iter_f != 0u;
    const bool     spec_en        = key.f.spec_en != 0u;
    const bool     iter_s         = key.f.iter_s != 0u;
    const bool     x_neg          = key.f.x_neg != 0u;

    /* Validate supported combinations */
    if (dst_fmt != 4u && dst_fmt != 12u)
        return false;
    if (src_func != 0u && src_func != 1u && src_func != 3u)
        return false;
    if (src_func != 0u && src_fmt != 4u && src_fmt != 5u && src_fmt != 6u && src_fmt != 8u)
        return false;
    if (chroma_en && (src_fmt < 4u || src_fmt > 6u))
        return false;
    if (zmode == 7u || (zmode > 6u && zmode != RDV_Z_LEQUAL_PLUS_ONE))
        return false;
    if (blend_mode > RDV_PJIT_BLEND_ALPHA_ADD)
        return false;
    const bool use_z       = zmode != 0u || zwrite;
    const bool early_z     = use_z && !alpha_test_en;
    const bool late_z      = use_z && alpha_test_en;
    const bool need_alpha  = alpha_test_en || blend_mode == RDV_PJIT_BLEND_SRC_ALPHA ||
                             blend_mode == RDV_PJIT_BLEND_PREMUL ||
                             blend_mode == RDV_PJIT_BLEND_ALPHA_ADD || dst_fmt == 12u;
    const bool need_zero   = iter_color || (spec_en && iter_s) ||
                             (dst_fmt == 12u && read_dst && !has_ssse3);
    const bool load_565_c  = (src_func != 0u && src_fmt == 4u) ||
                             (read_dst && dst_fmt == 4u &&
                              blend_mode != RDV_PJIT_BLEND_REPLACE_RD);
    /* ARGB8888 bilinear spans with a depth test are faster in the single-pixel kernel. */
    const bool can_dual    = (dst_fmt == 4u || (has_ssse3 && !(bilinear && zmode))) &&
                             !x_neg && !z_scissor_en &&
                             !alpha_test_en && !chroma_en;
    const int32_t dst_step = (dst_fmt == 4u ? 2 : 4) * (x_neg ? -1 : 1);
    const int32_t z_step   = 2 * (x_neg ? -1 : 1);

    /* Track jump patches to next_pixel */
    size_t skip_patches[16];
    unsigned num_skips = 0u;

    /* ---- PROLOGUE ---- */
    x64_push(b, X64_RBX);
    x64_push(b, X64_RBP);
    x64_push(b, X64_RSI);
    x64_push(b, X64_RDI);
    x64_push(b, X64_R12);
    x64_push(b, X64_R13);
    x64_push(b, X64_R14);
    x64_push(b, X64_R15);
#ifdef _WIN32
    int save_xmms[10];
    int n_save_xmms = 0;
    if (iter_color) {
        save_xmms[n_save_xmms++] = XMM6;
        save_xmms[n_save_xmms++] = XMM7;
    }
    save_xmms[n_save_xmms++] = XMM8;
    save_xmms[n_save_xmms++] = XMM9;
    if (need_zero)
        save_xmms[n_save_xmms++] = XMM10;
    if (fog_en)
        save_xmms[n_save_xmms++] = XMM11;
    if (load_565_c) {
        save_xmms[n_save_xmms++] = XMM12;
        save_xmms[n_save_xmms++] = XMM13;
        if (!src_nopad || !dst_nopad) {
            save_xmms[n_save_xmms++] = XMM14;
            save_xmms[n_save_xmms++] = XMM15;
        }
    }
    const int32_t xmm_frame = n_save_xmms * 16 + 8;
    x64_sub_ri64(b, X64_RSP, xmm_frame);
    for (int i = 0; i < n_save_xmms; ++i)
        emit_movdqu_store(b, X64_RSP, i * 16, save_xmms[i]);
    x64_mov_rr64(b, X64_RBP, X64_RCX); /* Win64 arg0 = RCX */
#else
    x64_mov_rr64(b, X64_RBP, X64_RDI); /* SysV arg0 = RDI */
#endif

    /* Load loop-invariant GPRs */
    x64_load64(b, X64_R8, X64_RBP, CTX_OFF(dst_ptr));
    if (use_z)
        x64_load64(b, X64_R9, X64_RBP, CTX_OFF(z_ptr));
    x64_load32(b, X64_R10, X64_RBP, CTX_OFF(count));
    if (src_func != 0u) {
        x64_load64(b, X64_R11, X64_RBP, CTX_OFF(tex_base));
        x64_load32(b, X64_R12, X64_RBP, CTX_OFF(u));
        x64_load32(b, X64_R13, X64_RBP, CTX_OFF(v));
        if (persp_mode == RDV_PJIT_PERSP_CONST_Q)
            x64_load32(b, X64_R15, X64_RBP, CTX_OFF(const_recip));
        else if (persp_mode == RDV_PJIT_PERSP_VARY_Q)
            x64_load32(b, X64_R15, X64_RBP, CTX_OFF(q));
    }
    if (use_z || z_scissor_en)
        x64_load32(b, X64_R14, X64_RBP, CTX_OFF(z));

    if (dither_en) {
        x64_load32(b, X64_RBX, X64_RBP, CTX_OFF(dith_init));
        x64_shl_ri32(b, X64_RBX, 8u);
    } else {
        x64_mov_ri32(b, X64_RBX, 0u);
    }

    /* Load loop-invariant XMM constants */
    x64_mov_ri64(b, X64_RAX, (uintptr_t)&g_consts);
    emit_movdqa_load(b, XMM8, X64_RAX, CONST_OFF(c128));
    emit_movdqa_load(b, XMM9, X64_RAX, CONST_OFF(c255));
    if (need_zero)
        emit_pxor(b, XMM10, XMM10);
    if (fog_en) {
        emit_movq_load(b, XMM11, X64_RBP, CTX_OFF(fog_color16));
        emit_punpcklqdq(b, XMM11, XMM11); /* duplicate fog color into both 64-bit halves */
    }
    if (load_565_c) {
        emit_movdqa_load(b, XMM12, X64_RAX, CONST_OFF(rgb565_shifts));
        emit_movdqa_load(b, XMM13, X64_RAX, CONST_OFF(rgb565_mask));
        if (!src_nopad || !dst_nopad) {
            emit_movdqa_load(b, XMM14, X64_RAX, CONST_OFF(rgb565_scale));
            emit_movdqa_load(b, XMM15, X64_RAX, CONST_OFF(rgb565_bias));
        }
    }
    if (iter_color) {
        emit_movdqu_load(b, XMM6, X64_RBP, CTX_OFF(c_init));
        emit_movdqu_load(b, XMM7, X64_RBP, CTX_OFF(c_step));
    }

    /* ====================================================================
     * 2-PIXELS-PER-ITERATION FULL-128-BIT SIMD LOOP (when can_dual)
     * ==================================================================== */
    size_t dual_top = 0u;
    size_t dual_mixed_patch = 0u;
    size_t dual_done_patch = 0u;
    size_t dual_skip_done_patch = 0u;
    size_t entry_to_tail = 0u;

    if (can_dual) {
        x64_cmp_ri32(b, X64_R10, 2u);
        entry_to_tail = x64_jcc_rel32(b, X64_CC_B, 0);

        dual_top = b->pos;
        size_t dual_skip_patch = 0u;

        /* ---- DUAL STAGE 0: 2-PIXEL EARLY-Z TEST ---- */
        if (use_z) {
            x64_mov_rr32(b, X64_RDX, X64_R14);
            x64_shr_ri32(b, X64_RDX, 11u);
            x64_and_ri32(b, X64_RDX, 0xffffu); /* z0 */
            x64_mov_rr32(b, X64_RSI, X64_R14);
            emit_add_rm32(b, X64_RSI, X64_RBP, CTX_OFF(dz));
            x64_shr_ri32(b, X64_RSI, 11u);
            x64_and_ri32(b, X64_RSI, 0xffffu); /* z1 */
            if (zmode != 0u) {
                x64_load32(b, X64_RAX, X64_R9, 0);
                x64_bswap32(b, X64_RAX);
                emit_rol32_imm(b, X64_RAX, 16u); /* EAX = old_z0 | (old_z1 << 16) */
                if (zwrite)
                    x64_store32(b, X64_RBP, CTX_OFF(tmp_oldz), X64_RAX);
                x64_mov_rr32(b, X64_RCX, X64_RAX);
                x64_shr_ri32(b, X64_RCX, 16u);   /* ECX = old_z1 */
                x64_and_ri32(b, X64_RAX, 0xffffu); /* EAX = old_z0 */
                /* pass0 -> EDI (use stack/tmp? Wait: RAX=old_z0, RDX=z0, RSI=z1, RCX=old_z1.
                 * Need a free tmp for LEQUAL_PLUS_ONE: save z1 in tmp_zpair first!) */
                if (zwrite || zmode == RDV_Z_LEQUAL_PLUS_ONE) {
                    x64_mov_rr32(b, X64_RDI, X64_RSI);
                    x64_shl_ri32(b, X64_RDI, 16u);
                    x64_or_rr32(b, X64_RDI, X64_RDX);
                    x64_store32(b, X64_RBP, CTX_OFF(tmp_zpair), X64_RDI);
                }
                emit_z_pass_setcc(b, zmode, X64_RDX, X64_RAX, X64_RAX, X64_RDI); /* EDI = pass0 */
                emit_z_pass_setcc(b, zmode, X64_RSI, X64_RCX, X64_RDX, X64_RAX); /* EAX = pass1 */
                x64_add_rr32(b, X64_RAX, X64_RAX);
                x64_add_rr32(b, X64_RDI, X64_RAX); /* EDI = pass0 + 2*pass1 */
                x64_test_rr32(b, X64_RDI, X64_RDI);
                dual_skip_patch = x64_jcc_rel32(b, X64_CC_E, 0);
                x64_cmp_ri32(b, X64_RDI, 3u);
                dual_mixed_patch = x64_jcc_rel32(b, X64_CC_NE, 0);
            } else if (zwrite) {
                x64_shl_ri32(b, X64_RSI, 16u);
                x64_or_rr32(b, X64_RDX, X64_RSI);
                x64_store32(b, X64_RBP, CTX_OFF(tmp_zpair), X64_RDX);
            }
        }

        /* ---- DUAL STAGE 1 & 2: 2-PIXEL COLOR / TEXTURE -> XMM0 [px0, px1] ---- */
        if (src_func == 0u) {
            if (iter_color) {
                emit_movdqa(b, XMM0, XMM6);
                emit_movdqa(b, XMM1, XMM6);
                emit_paddd(b, XMM1, XMM7);
                emit_movdqa(b, XMM6, XMM1);
                emit_paddd(b, XMM6, XMM7); /* XMM6 += 2 * XMM7 */
                emit_psrad_imm(b, XMM0, 16u);
                emit_psrad_imm(b, XMM1, 16u);
                emit_packssdw(b, XMM0, XMM1);
                emit_pmaxsw(b, XMM0, XMM10);
                emit_pminsw(b, XMM0, XMM9);
            } else {
                emit_movq_load(b, XMM0, X64_RBP, CTX_OFF(base_color16));
                emit_punpcklqdq(b, XMM0, XMM0);
            }
        } else if (!bilinear) {
            /* Point-sampled 2 pixels simultaneously */
            if (src_fmt == 8u) {
                for (unsigned lane = 0u; lane < 2u; ++lane) {
                    emit_project_uv(b, key);
                    x64_shr_ri32(b, X64_RAX, 8u);
                    x64_shr_ri32(b, X64_RDX, 8u);
                    emit_imul_rm32(b, X64_RDX, X64_RBP, CTX_OFF(src_stride));
                    x64_mov_rr32(b, X64_RCX, X64_RAX);
                    x64_shr_ri32(b, X64_RCX, 1u);
                    x64_add_rr32(b, X64_RDX, X64_RCX);
                    x64_load8z_idx(b, X64_RSI, X64_R11, X64_RDX);
                    x64_mov_rr32(b, X64_RCX, X64_RSI);
                    x64_shr_ri32(b, X64_RCX, 4u);
                    x64_and_ri32(b, X64_RSI, 15u);
                    emit_test_ri32(b, X64_RAX, 1u);
                    x64_cmovcc32(b, X64_CC_E, X64_RSI, X64_RCX);
                    x64_load64(b, X64_RAX, X64_RBP, CTX_OFF(pal64));
                    if (lane == 0u)
                        emit_movq_load_sib8_disp(b, XMM0, X64_RAX, X64_RSI, 0);
                    else
                        emit_movhps_load_sib8_disp(b, XMM0, X64_RAX, X64_RSI, 0);
                    emit_step_uvq(b, persp_mode);
                }
            } else {
                /* Direct 16-bit point: load raw0 + raw1 and unpack BOTH in 1 vector pass! */
                emit_project_uv(b, key);
                x64_shr_ri32(b, X64_RAX, 8u);
                x64_shr_ri32(b, X64_RDX, 8u);
                emit_imul_rm32(b, X64_RDX, X64_RBP, CTX_OFF(src_stride));
                x64_lea_sum32(b, X64_RDX, X64_RDX, X64_RAX);
                x64_add_rr32(b, X64_RDX, X64_RAX);
                x64_load16z_idx(b, X64_RSI, X64_R11, X64_RDX);
                x64_rol16_8(b, X64_RSI);
                x64_store32(b, X64_RBP, CTX_OFF(tmp_u0), X64_RSI);
                emit_step_uvq(b, persp_mode);

                emit_project_uv(b, key);
                x64_shr_ri32(b, X64_RAX, 8u);
                x64_shr_ri32(b, X64_RDX, 8u);
                emit_imul_rm32(b, X64_RDX, X64_RBP, CTX_OFF(src_stride));
                x64_lea_sum32(b, X64_RDX, X64_RDX, X64_RAX);
                x64_add_rr32(b, X64_RDX, X64_RAX);
                x64_load16z_idx(b, X64_RSI, X64_R11, X64_RDX);
                x64_rol16_8(b, X64_RSI);
                emit_step_uvq(b, persp_mode);

                x64_load32(b, X64_RAX, X64_RBP, CTX_OFF(tmp_u0));
                emit_splat16_pair(b, XMM0, X64_RAX, X64_RSI);
                if (src_fmt == 4u) {
                    emit_unpack565_xmm(b, XMM0, src_nopad);
                    if (need_alpha) {
                        if (has_sse41) {
                            emit_pblendw(b, XMM0, XMM9, 0x88u);
                        } else {
                            x64_mov_ri64(b, X64_RAX, (uintptr_t)&g_consts);
                            emit_movdqa_load(b, XMM1, X64_RAX, CONST_OFF(alpha255));
                            emit_por(b, XMM0, XMM1);
                        }
                    }
                } else {
                    x64_mov_ri64(b, X64_RAX, (uintptr_t)&g_consts);
                    if (src_fmt == 5u)
                        emit_unpack4444_xmm(b, XMM0, src_nopad, X64_RAX);
                    else
                        emit_unpack1555_xmm(b, XMM0, src_nopad, X64_RAX);
                }
                if (src_bgr) {
                    emit_pshuflw(b, XMM0, XMM0, 0xC6u);
                    emit_pshufhw(b, XMM0, XMM0, 0xC6u);
                }
            }
        } else {
            /* Bilinear: sample pixel 0 -> hold in XMM5 (RGB565/Idx4) or tmp_px0 (4444/1555),
             * sample pixel 1 -> combine [px0, px1] in XMM0 for 2x SIMD downstream stages! */
            const bool hold_xmm5 = (src_fmt == 4u || src_fmt == 8u);
            emit_project_uv(b, key);
            emit_sample_bilinear_1px(b, key, has_sse41, need_alpha);
            if (hold_xmm5)
                emit_movdqa(b, XMM5, XMM0);
            else
                emit_movq_store(b, X64_RBP, CTX_OFF(tmp_px0), XMM0);
            emit_step_uvq(b, persp_mode);

            emit_project_uv(b, key);
            emit_sample_bilinear_1px(b, key, has_sse41, need_alpha);
            emit_step_uvq(b, persp_mode);

            if (hold_xmm5) {
                emit_punpcklqdq(b, XMM5, XMM0);
                emit_movdqa(b, XMM0, XMM5);
            } else {
                emit_movq_load(b, XMM1, X64_RBP, CTX_OFF(tmp_px0));
                emit_punpcklqdq(b, XMM1, XMM0);
                emit_movdqa(b, XMM0, XMM1);
            }
        }

        /* ---- DUAL STAGE 3: 2-PIXEL MODULATE ---- */
        if (src_func == 3u) {
            if (iter_color) {
                emit_movdqa(b, XMM1, XMM6);
                emit_movdqa(b, XMM2, XMM6);
                emit_paddd(b, XMM2, XMM7);
                emit_movdqa(b, XMM6, XMM2);
                emit_paddd(b, XMM6, XMM7);
                emit_psrad_imm(b, XMM1, 16u);
                emit_psrad_imm(b, XMM2, 16u);
                emit_packssdw(b, XMM1, XMM2);
                emit_pmaxsw(b, XMM1, XMM10);
                emit_pminsw(b, XMM1, XMM9);
            } else {
                emit_movq_load(b, XMM1, X64_RBP, CTX_OFF(base_color16));
                emit_punpcklqdq(b, XMM1, XMM1);
            }
            if (mod_q8) {
                if (has_ssse3) {
                    emit_psllw_imm(b, XMM0, 7u);
                    emit_pmulhrsw(b, XMM0, XMM1);
                } else {
                    emit_pmullw(b, XMM0, XMM1);
                    emit_paddw(b, XMM0, XMM8);
                    emit_psrlw_imm(b, XMM0, 8u);
                }
            } else {
                emit_pmullw(b, XMM0, XMM1);
                emit_div255_w(b, XMM0, XMM1);
            }
        }

        /* ---- DUAL STAGE 4.5: 2-PIXEL SPECULAR ADD (Rev B §4.1) ---- */
        if (spec_en) {
            if (iter_s) {
                emit_movdqu_load(b, XMM1, X64_RBP, CTX_OFF(s_init));
                emit_movdqu_load(b, XMM3, X64_RBP, CTX_OFF(s_step));
                emit_movdqa(b, XMM2, XMM1);
                emit_paddd(b, XMM2, XMM3);
                emit_movdqa(b, XMM4, XMM2);
                emit_paddd(b, XMM4, XMM3);
                emit_movdqu_store(b, X64_RBP, CTX_OFF(s_init), XMM4);
                emit_psrad_imm(b, XMM1, 16u);
                emit_psrad_imm(b, XMM2, 16u);
                emit_packssdw(b, XMM1, XMM2);
                emit_pmaxsw(b, XMM1, XMM10);
                emit_pminsw(b, XMM1, XMM9);
            } else {
                emit_movdqu_load(b, XMM1, X64_RBP, CTX_OFF(spec_color16));
            }
            emit_paddw(b, XMM0, XMM1);
            emit_pminsw(b, XMM0, XMM9);
        }

        /* ---- DUAL STAGE 5: 2-PIXEL DISTANCE FOG ---- */
        if (fog_en) {
            if (need_alpha)
                emit_movdqa(b, XMM4, XMM0);
            if (iter_f) {
                x64_load32(b, X64_RAX, X64_RBP, CTX_OFF(cf));
                x64_mov_rr32(b, X64_RDX, X64_RAX);
                emit_add_rm32(b, X64_RDX, X64_RBP, CTX_OFF(dcf));
                x64_mov_rr32(b, X64_RCX, X64_RDX);
                emit_add_rm32(b, X64_RCX, X64_RBP, CTX_OFF(dcf));
                x64_store32(b, X64_RBP, CTX_OFF(cf), X64_RCX);
                emit_clamp_fog_gpr(b, X64_RAX, X64_RSI);
                emit_clamp_fog_gpr(b, X64_RDX, X64_RSI);
                emit_splat16_pair(b, XMM2, X64_RAX, X64_RDX);
            } else {
                x64_load32(b, X64_RAX, X64_RBP, CTX_OFF(const_fog));
                emit_splat16_all(b, XMM2, X64_RAX);
            }
            emit_movdqa(b, XMM3, XMM9);
            emit_psubw(b, XMM3, XMM2); /* 255 - f */
            emit_pmullw(b, XMM0, XMM2);
            emit_movdqa(b, XMM1, XMM11);
            emit_pmullw(b, XMM1, XMM3);
            if (fog_q8) {
                /* fog * (256 - f) == fog * (255 - f) + fog */
                emit_paddw(b, XMM1, XMM11);
                emit_paddw(b, XMM0, XMM1);
                emit_paddw(b, XMM0, XMM8);
                emit_psrlw_imm(b, XMM0, 8u);
            } else {
                emit_paddw(b, XMM0, XMM1);
                emit_div255_w(b, XMM0, XMM1);
            }
            if (need_alpha) {
                if (has_sse41) {
                    emit_pblendw(b, XMM0, XMM4, 0x88u);
                } else {
                    emit_pextrw(b, X64_RAX, XMM4, 3u);
                    emit_pinsrw(b, XMM0, X64_RAX, 3u);
                    emit_pextrw(b, X64_RAX, XMM4, 7u);
                    emit_pinsrw(b, XMM0, X64_RAX, 7u);
                }
            }
        }

        /* ---- DUAL STAGE 6: 2-PIXEL DEFERRED Z WRITE ---- */
        if (use_z && zwrite) {
            x64_load32(b, X64_RDX, X64_RBP, CTX_OFF(tmp_zpair));
            size_t same_z_pair = 0u;
            if (zmode != 0u) {
                x64_cmp_rm32(b, X64_RDX, X64_RBP, CTX_OFF(tmp_oldz));
                same_z_pair = x64_jcc_rel32(b, X64_CC_E, 0);
            }
            x64_bswap32(b, X64_RDX);
            emit_rol32_imm(b, X64_RDX, 16u);
            x64_store32(b, X64_R9, 0, X64_RDX);
            x64_or_ri32(b, X64_RBX, 2u);
            if (zmode != 0u)
                x64_patch_rel32(b, same_z_pair, b->pos);
        }

        /* ---- DUAL STAGE 7: 2-PIXEL DESTINATION READ & BLENDING ---- */
        if (read_dst) {
            if (dst_fmt == 12u) {
                x64_load64(b, X64_RDI, X64_R8, 0);
            } else {
                x64_load32(b, X64_RAX, X64_R8, 0);
                if (has_ssse3)
                    x64_mov_rr32(b, X64_RDI, X64_RAX); /* preserve the big-endian bytes */
                x64_bswap32(b, X64_RAX);
                emit_rol32_imm(b, X64_RAX, 16u); /* old0 | (old1 << 16) */
                if (!has_ssse3)
                    x64_store32(b, X64_RBP, CTX_OFF(tmp_olddst), X64_RAX);
            }
        }
        if (blend_mode != RDV_PJIT_BLEND_NONE && blend_mode != RDV_PJIT_BLEND_REPLACE_RD) {
            if (read_dst) {
                if (dst_fmt == 12u) {
                    emit_movq_to_xmm(b, XMM1, X64_RDI);
                    x64_mov_ri64(b, X64_RAX, (uintptr_t)&g_consts);
                    emit_pshufb_mem(b, XMM1, X64_RAX, dst_bgr ? CONST_OFF(abgr8888_pair_unp)
                                                             : CONST_OFF(argb8888_pair_unp));
                } else {
                    x64_mov_rr32(b, X64_RDX, X64_RAX);
                    x64_shr_ri32(b, X64_RDX, 16u);
                    x64_and_ri32(b, X64_RAX, 0xffffu);
                    emit_splat16_pair(b, XMM1, X64_RAX, X64_RDX);
                    emit_unpack565_xmm(b, XMM1, dst_nopad);
                    if (dst_bgr) {
                        emit_pshuflw(b, XMM1, XMM1, 0xC6u);
                        emit_pshufhw(b, XMM1, XMM1, 0xC6u);
                    }
                }
            } else {
                emit_movq_load(b, XMM1, X64_RBP, CTX_OFF(const_dst16));
                emit_punpcklqdq(b, XMM1, XMM1);
            }
            if (blend_mode == RDV_PJIT_BLEND_SRC_ALPHA) {
                emit_pshuflw(b, XMM2, XMM0, 0xFFu);
                emit_pshufhw(b, XMM2, XMM2, 0xFFu);
                emit_movdqa(b, XMM3, XMM9);
                emit_psubw(b, XMM3, XMM2);
                emit_pmullw(b, XMM0, XMM2);
                emit_pmullw(b, XMM1, XMM3);
                emit_paddw(b, XMM0, XMM1);
                emit_div255_w(b, XMM0, XMM1);
            } else if (blend_mode == RDV_PJIT_BLEND_ALPHA_ADD) {
                emit_pshuflw(b, XMM2, XMM0, 0xffu);
                emit_pshufhw(b, XMM2, XMM2, 0xffu);
                emit_pmullw(b, XMM0, XMM2);
                emit_div255_w(b, XMM0, XMM3);
                emit_paddw(b, XMM0, XMM1);
                emit_pminsw(b, XMM0, XMM9);
            } else if (blend_mode == RDV_PJIT_BLEND_ADDITIVE ||
                       blend_mode == RDV_PJIT_BLEND_ADD_OPAQUE) {
                emit_paddw(b, XMM0, XMM1);
                emit_pminsw(b, XMM0, XMM9);
            } else if (blend_mode == RDV_PJIT_BLEND_MUL_DST) {
                emit_pmullw(b, XMM0, XMM1);
                emit_div255_w(b, XMM0, XMM1);
            } else if (blend_mode == RDV_PJIT_BLEND_MUL_2X) {
                /* Exact min(255, normalized(2 * src * dst)) via saturating uint16 adds */
                emit_pmullw(b, XMM0, XMM1);
                emit_paddusw(b, XMM0, XMM0);
                emit_paddusw(b, XMM0, XMM8);
                emit_movdqa(b, XMM1, XMM0);
                emit_psrlw_imm(b, XMM1, 8u);
                emit_paddusw(b, XMM0, XMM1);
                emit_psrlw_imm(b, XMM0, 8u);
            } else if (blend_mode == RDV_PJIT_BLEND_PREMUL) {
                emit_pshuflw(b, XMM2, XMM0, 0xFFu);
                emit_pshufhw(b, XMM2, XMM2, 0xFFu);
                emit_movdqa(b, XMM3, XMM9);
                emit_psubw(b, XMM3, XMM2);
                emit_pmullw(b, XMM1, XMM3);
                emit_div255_w(b, XMM1, XMM2);
                emit_paddw(b, XMM0, XMM1);
                emit_pminsw(b, XMM0, XMM9);
            }
        }

        /* ---- DUAL STAGE 8: 2-PIXEL DST BGR, DITHER, PACK & STORE ---- */
        if (dst_fmt == 4u && dst_bgr) {
            emit_pshuflw(b, XMM0, XMM0, 0xC6u);
            emit_pshufhw(b, XMM0, XMM0, 0xC6u);
        }
        if (dither_en) {
            x64_mov_rr32(b, X64_RAX, X64_RBX);
            x64_shr_ri32(b, X64_RAX, 8u);
            x64_and_ri32(b, X64_RAX, 3u);
            emit_movdqu_load_sib8_disp(b, XMM1, X64_RBP, X64_RAX, CTX_OFF(dither_vec));
            emit_paddw(b, XMM0, XMM1);
            emit_pminsw(b, XMM0, XMM9);
        }
        if (has_ssse3) {
            if (dst_fmt == 4u) {
                emit_pack_rgb565_pair(b);
            } else {
                emit_packuswb(b, XMM0, XMM0);
                x64_mov_ri64(b, X64_RAX, (uintptr_t)&g_consts);
                emit_pshufb_mem(b, XMM0, X64_RAX, dst_bgr ? CONST_OFF(abgr8888_pair_be)
                                                         : CONST_OFF(argb8888_pair_be));
            }
            size_t same_dst_pair = 0u;
            if (read_dst) {
                x64_or_ri32(b, X64_RBX, 1u);
                if (dst_fmt == 4u) {
                    emit_movd_from_xmm(b, X64_RAX, XMM0);
                    x64_cmp_rr32(b, X64_RAX, X64_RDI);
                } else {
                    emit_movq_from_xmm(b, X64_RAX, XMM0);
                    x64_rex(b, true, X64_RDI, 0, X64_RAX);
                    x64_b(b, 0x39u); /* CMP RAX, RDI */
                    x64_modrm_rr(b, X64_RDI, X64_RAX);
                }
                same_dst_pair = x64_jcc_rel32(b, X64_CC_E, 0);
            }
            if (dst_fmt == 4u)
                emit_movd_store(b, X64_R8, 0, XMM0);
            else
                emit_movq_store(b, X64_R8, 0, XMM0);
            x64_or_ri32(b, X64_RBX, 5u);
            if (read_dst)
                x64_patch_rel32(b, same_dst_pair, b->pos);
        } else {
            emit_packuswb(b, XMM0, XMM0);
            emit_movq_from_xmm(b, X64_RAX, XMM0); /* lo32=px0, hi32=px1 */
            x64_mov_rr64(b, X64_RSI, X64_RAX);
            x64_shr_ri64(b, X64_RSI, 32u);
            emit_pack_rgb565_from_eax(b, X64_RDI);
            x64_mov_rr32(b, X64_RAX, X64_RSI);
            emit_pack_rgb565_from_eax(b, X64_RAX);
            x64_shl_ri32(b, X64_RAX, 16u);
            x64_or_rr32(b, X64_RAX, X64_RDI);
            size_t same_dst_pair = 0u;
            if (read_dst) {
                x64_or_ri32(b, X64_RBX, 1u);
                x64_cmp_rm32(b, X64_RAX, X64_RBP, CTX_OFF(tmp_olddst));
                same_dst_pair = x64_jcc_rel32(b, X64_CC_E, 0);
            }
            x64_bswap32(b, X64_RAX);
            emit_rol32_imm(b, X64_RAX, 16u);
            x64_store32(b, X64_R8, 0, X64_RAX);
            x64_or_ri32(b, X64_RBX, 5u);
            if (read_dst)
                x64_patch_rel32(b, same_dst_pair, b->pos);
        }

        /* ---- DUAL NEXT (u/v/q/iter_color/iter_f already stepped by 2!) ---- */
        x64_add_ri64(b, X64_R8, dst_step * 2);
        if (use_z) {
            x64_add_ri64(b, X64_R9, 4);
            emit_add_rm32(b, X64_R14, X64_RBP, CTX_OFF(dz));
            emit_add_rm32(b, X64_R14, X64_RBP, CTX_OFF(dz));
        }
        if (dither_en)
            x64_add_ri32(b, X64_RBX, 0x200u);
        x64_sub_ri32(b, X64_R10, 2u);
        x64_cmp_ri32(b, X64_R10, 2u);
        const size_t dual_back = x64_jcc_rel32(b, X64_CC_AE, 0);
        x64_patch_rel32(b, dual_back, dual_top);
        dual_done_patch = x64_jmp_rel32(b, 0);

        /* ---- DUAL SKIP BOTH (both failed Z -> 2x fast occlusion skip!) ---- */
        if (use_z && zmode != 0u) {
            x64_patch_rel32(b, dual_skip_patch, b->pos);
            x64_add_ri64(b, X64_R8, dst_step * 2);
            x64_add_ri64(b, X64_R9, 4);
            emit_add_rm32(b, X64_R14, X64_RBP, CTX_OFF(dz));
            emit_add_rm32(b, X64_R14, X64_RBP, CTX_OFF(dz));
            if (src_func != 0u) {
                emit_step_uvq(b, persp_mode);
                emit_step_uvq(b, persp_mode);
            }
            if (iter_color) {
                emit_paddd(b, XMM6, XMM7);
                emit_paddd(b, XMM6, XMM7);
            }
            if (fog_en && iter_f) {
                x64_load32(b, X64_RAX, X64_RBP, CTX_OFF(cf));
                emit_add_rm32(b, X64_RAX, X64_RBP, CTX_OFF(dcf));
                emit_add_rm32(b, X64_RAX, X64_RBP, CTX_OFF(dcf));
                x64_store32(b, X64_RBP, CTX_OFF(cf), X64_RAX);
            }
            if (spec_en && iter_s) {
                emit_movdqu_load(b, XMM1, X64_RBP, CTX_OFF(s_init));
                emit_movdqu_load(b, XMM2, X64_RBP, CTX_OFF(s_step));
                emit_paddd(b, XMM1, XMM2);
                emit_paddd(b, XMM1, XMM2);
                emit_movdqu_store(b, X64_RBP, CTX_OFF(s_init), XMM1);
            }
            if (dither_en)
                x64_add_ri32(b, X64_RBX, 0x200u);
            x64_sub_ri32(b, X64_R10, 2u);
            x64_cmp_ri32(b, X64_R10, 2u);
            const size_t skip_back = x64_jcc_rel32(b, X64_CC_AE, 0);
            x64_patch_rel32(b, skip_back, dual_top);
            dual_skip_done_patch = x64_jmp_rel32(b, 0);
        }
    }

    size_t tail_zero_exit = 0u;
    if (can_dual) {
        const size_t tail_check = b->pos;
        x64_patch_rel32(b, entry_to_tail, tail_check);
        x64_patch_rel32(b, dual_done_patch, tail_check);
        if (dual_skip_done_patch)
            x64_patch_rel32(b, dual_skip_done_patch, tail_check);
        x64_test_rr32(b, X64_R10, X64_R10);
        tail_zero_exit = x64_jcc_rel32(b, X64_CC_E, 0);
    }

    /* ====================================================================
     * 1-PIXEL LOOP / TAIL / MIXED-Z FALLBACK
     * ==================================================================== */
    const size_t loop_top = b->pos;
    if (can_dual && dual_mixed_patch)
        x64_patch_rel32(b, dual_mixed_patch, loop_top);

    /* ---- STAGE 1: Z-SCISSOR & EARLY-Z TEST ---- */
    if (z_scissor_en) {
        emit_test_ri32(b, X64_R14, 0xf8000000u);
        skip_patches[num_skips++] = x64_jcc_rel32(b, X64_CC_NE, 0);
    }
    if (early_z) {
        if (zmode != 0u) {
            emit_load_be16(b, X64_RAX, X64_R9, 0, has_movbe);
            x64_mov_rr32(b, X64_RDX, X64_R14);
            x64_shr_ri32(b, X64_RDX, 11u);
            x64_and_ri32(b, X64_RDX, 0xffffu);
            skip_patches[num_skips++] = emit_z_compare_fail(b, zmode, X64_RDX, X64_RAX, X64_RCX);
            if (zwrite)
                x64_store32(b, X64_RBP, CTX_OFF(tmp_oldz), X64_RAX);
        }
    }

    /* ---- STAGE 2: TEXTURE SAMPLING / UNTEXTURED BASE COLOR -> XMM0 ---- */
    if (src_func == 0u) {
        if (iter_color) {
            emit_movdqa(b, XMM0, XMM6);
            emit_psrad_imm(b, XMM0, 16u);
            emit_packssdw(b, XMM0, XMM0);
            emit_pmaxsw(b, XMM0, XMM10);
            emit_pminsw(b, XMM0, XMM9);
        } else {
            emit_movq_load(b, XMM0, X64_RBP, CTX_OFF(base_color16));
        }
    } else {
        emit_project_uv(b, key);
        if (!bilinear) {
            x64_shr_ri32(b, X64_RAX, 8u);
            x64_shr_ri32(b, X64_RDX, 8u);
            emit_imul_rm32(b, X64_RDX, X64_RBP, CTX_OFF(src_stride));
            if (src_fmt == 8u) {
                x64_mov_rr32(b, X64_RCX, X64_RAX);
                x64_shr_ri32(b, X64_RCX, 1u);
                x64_add_rr32(b, X64_RDX, X64_RCX);
                x64_load8z_idx(b, X64_RSI, X64_R11, X64_RDX);
                x64_mov_rr32(b, X64_RCX, X64_RSI);
                x64_shr_ri32(b, X64_RCX, 4u);
                x64_and_ri32(b, X64_RSI, 15u);
                emit_test_ri32(b, X64_RAX, 1u);
                x64_cmovcc32(b, X64_CC_E, X64_RSI, X64_RCX);
                x64_load64(b, X64_RAX, X64_RBP, CTX_OFF(pal64));
                emit_movq_load_sib8_disp(b, XMM0, X64_RAX, X64_RSI, 0);
            } else {
                x64_lea_sum32(b, X64_RDX, X64_RDX, X64_RAX);
                x64_add_rr32(b, X64_RDX, X64_RAX);
                x64_load16z_idx(b, X64_RSI, X64_R11, X64_RDX);
                x64_rol16_8(b, X64_RSI);

                if (chroma_en) {
                    x64_mov_rr32(b, X64_RAX, X64_RSI);
                    x64_shl_ri32(b, X64_RAX, 16u);
                    x64_or_rr32(b, X64_RAX, X64_RSI);
                    x64_load32(b, X64_RCX, X64_RBP, CTX_OFF(chroma_val));
                    x64_xor_rr32(b, X64_RAX, X64_RCX);
                    x64_and_rm32(b, X64_RAX, X64_RBP, CTX_OFF(chroma_mask));
                    if (alpha_test_en) {
                        skip_patches[num_skips++] = x64_jcc_rel32(b, X64_CC_E, 0);
                        emit_splat16_lo(b, XMM0, X64_RSI);
                        if (src_fmt == 4u) {
                            emit_unpack565_xmm(b, XMM0, src_nopad);
                            if (need_alpha) {
                                if (has_sse41) {
                                    emit_pblendw(b, XMM0, XMM9, 0x08u);
                                } else {
                                    x64_mov_ri32(b, X64_RAX, 255u);
                                    emit_pinsrw(b, XMM0, X64_RAX, 3u);
                                }
                            }
                        } else {
                            x64_mov_ri64(b, X64_RAX, (uintptr_t)&g_consts);
                            if (src_fmt == 5u)
                                emit_unpack4444_xmm(b, XMM0, src_nopad, X64_RAX);
                            else
                                emit_unpack1555_xmm(b, XMM0, src_nopad, X64_RAX);
                        }
                        if (src_bgr)
                            emit_pshuflw(b, XMM0, XMM0, 0xC6u);
                    } else {
                        const size_t no_match = x64_jcc_rel32(b, X64_CC_NE, 0);
                        if (chroma_magenta) {
                            x64_mov_ri64(b, X64_RAX, (uintptr_t)&g_consts);
                            emit_movdqa_load(b, XMM0, X64_RAX, CONST_OFF(chroma_magenta16));
                        } else {
                            emit_pxor(b, XMM0, XMM0);
                        }
                        const size_t chroma_done = x64_jmp_rel32(b, 0);
                        x64_patch_rel32(b, no_match, b->pos);
                        emit_splat16_lo(b, XMM0, X64_RSI);
                        if (src_fmt == 4u) {
                            emit_unpack565_xmm(b, XMM0, src_nopad);
                            if (need_alpha) {
                                if (has_sse41) {
                                    emit_pblendw(b, XMM0, XMM9, 0x08u);
                                } else {
                                    x64_mov_ri32(b, X64_RAX, 255u);
                                    emit_pinsrw(b, XMM0, X64_RAX, 3u);
                                }
                            }
                        } else {
                            x64_mov_ri64(b, X64_RAX, (uintptr_t)&g_consts);
                            if (src_fmt == 5u)
                                emit_unpack4444_xmm(b, XMM0, src_nopad, X64_RAX);
                            else
                                emit_unpack1555_xmm(b, XMM0, src_nopad, X64_RAX);
                        }
                        if (src_bgr)
                            emit_pshuflw(b, XMM0, XMM0, 0xC6u);
                        x64_patch_rel32(b, chroma_done, b->pos);
                    }
                } else {
                    emit_splat16_lo(b, XMM0, X64_RSI);
                    if (src_fmt == 4u) {
                        emit_unpack565_xmm(b, XMM0, src_nopad);
                        if (need_alpha) {
                            if (has_sse41) {
                                emit_pblendw(b, XMM0, XMM9, 0x08u);
                            } else {
                                x64_mov_ri32(b, X64_RAX, 255u);
                                emit_pinsrw(b, XMM0, X64_RAX, 3u);
                            }
                        }
                    } else {
                        x64_mov_ri64(b, X64_RAX, (uintptr_t)&g_consts);
                        if (src_fmt == 5u)
                            emit_unpack4444_xmm(b, XMM0, src_nopad, X64_RAX);
                        else
                            emit_unpack1555_xmm(b, XMM0, src_nopad, X64_RAX);
                    }
                    if (src_bgr)
                        emit_pshuflw(b, XMM0, XMM0, 0xC6u);
                }
            }
        } else {
            emit_sample_bilinear_1px(b, key, has_sse41, need_alpha);
        }

        /* ---- STAGE 3: MODULATE (src_func == 3) ---- */
        if (src_func == 3u) {
            if (iter_color) {
                emit_movdqa(b, XMM1, XMM6);
                emit_psrad_imm(b, XMM1, 16u);
                emit_packssdw(b, XMM1, XMM1);
                emit_pmaxsw(b, XMM1, XMM10);
                emit_pminsw(b, XMM1, XMM9);
            } else {
                emit_movq_load(b, XMM1, X64_RBP, CTX_OFF(base_color16));
            }
            if (mod_q8) {
                if (has_ssse3) {
                    emit_psllw_imm(b, XMM0, 7u);
                    emit_pmulhrsw(b, XMM0, XMM1);
                } else {
                    emit_pmullw(b, XMM0, XMM1);
                    emit_paddw(b, XMM0, XMM8);
                    emit_psrlw_imm(b, XMM0, 8u);
                }
            } else {
                emit_pmullw(b, XMM0, XMM1);
                emit_div255_w(b, XMM0, XMM1);
            }
        }
    }

    /* ---- STAGE 4: ALPHA TEST ---- */
    if (alpha_test_en) {
        emit_pextrw(b, X64_RAX, XMM0, 3u);
        x64_cmp_rm32(b, X64_RAX, X64_RBP, CTX_OFF(alpha_thres));
        skip_patches[num_skips++] = x64_jcc_rel32(b, X64_CC_LE, 0);
    }

    /* ---- STAGE 4.5: SPECULAR ADD (Rev B §4.1: after alpha test, before fog) ---- */
    if (spec_en) {
        if (iter_s) {
            emit_movdqu_load(b, XMM1, X64_RBP, CTX_OFF(s_init));
            emit_psrad_imm(b, XMM1, 16u);
            emit_packssdw(b, XMM1, XMM1);
            emit_pmaxsw(b, XMM1, XMM10);
            emit_pminsw(b, XMM1, XMM9);
        } else {
            emit_movq_load(b, XMM1, X64_RBP, CTX_OFF(spec_color16));
        }
        emit_paddw(b, XMM0, XMM1);
        emit_pminsw(b, XMM0, XMM9);
    }

    /* ---- STAGE 5: DISTANCE FOG ---- */
    if (fog_en) {
        if (need_alpha)
            emit_movdqa(b, XMM4, XMM0); /* preserve alpha lane 3 */
        if (iter_f) {
            /* clamp_fixed_color(cf): v <= 0 ? 0 : v >= 255<<16 ? 255 : v >> 16 */
            x64_load32(b, X64_RAX, X64_RBP, CTX_OFF(cf));
            x64_sar_ri32(b, X64_RAX, 16u);
            x64_mov_ri32(b, X64_RCX, 0u);
            x64_test_rr32(b, X64_RAX, X64_RAX);
            x64_cmovcc32(b, X64_CC_S, X64_RAX, X64_RCX);
            x64_mov_ri32(b, X64_RCX, 255u);
            x64_cmp_ri32(b, X64_RAX, 255u);
            x64_cmovcc32(b, X64_CC_G, X64_RAX, X64_RCX);
        } else {
            x64_load32(b, X64_RAX, X64_RBP, CTX_OFF(const_fog));
        }
        emit_splat16_lo(b, XMM2, X64_RAX);
        if (fog_q8) {
            x64_mov_ri32(b, X64_RDX, 256u);
            x64_sub_rr32(b, X64_RDX, X64_RAX);
            emit_splat16_lo(b, XMM3, X64_RDX);
            emit_pmullw(b, XMM0, XMM2);
            emit_movdqa(b, XMM1, XMM11);
            emit_pmullw(b, XMM1, XMM3);
            emit_paddw(b, XMM0, XMM1);
            emit_paddw(b, XMM0, XMM8);
            emit_psrlw_imm(b, XMM0, 8u);
        } else {
            emit_movdqa(b, XMM3, XMM9);
            emit_psubw(b, XMM3, XMM2); /* 255 - fog */
            emit_pmullw(b, XMM0, XMM2);
            emit_movdqa(b, XMM1, XMM11);
            emit_pmullw(b, XMM1, XMM3);
            emit_paddw(b, XMM0, XMM1);
            emit_div255_w(b, XMM0, XMM1);
        }
        if (need_alpha) {
            if (has_sse41) {
                emit_pblendw(b, XMM0, XMM4, 0x08u);
            } else {
                emit_pextrw(b, X64_RAX, XMM4, 3u);
                emit_pinsrw(b, XMM0, X64_RAX, 3u);
            }
        }
    }

    /* ---- STAGE 6: LATE-Z TEST OR DEFERRED EARLY-Z WRITE ---- */
    /* Placed strictly AFTER texture sampling and BEFORE destination color read
     * so texture-aliases-Z and color-aliases-Z match hardware order identically. */
    if (late_z) {
        x64_mov_rr32(b, X64_RDX, X64_R14);
        x64_shr_ri32(b, X64_RDX, 11u);
        x64_and_ri32(b, X64_RDX, 0xffffu); /* new_z in EDX */
        if (zmode != 0u) {
            emit_load_be16(b, X64_RAX, X64_R9, 0, has_movbe); /* old_z in EAX */
            skip_patches[num_skips++] = emit_z_compare_fail(b, zmode, X64_RDX, X64_RAX, X64_RCX);
            if (zwrite) {
                x64_cmp_rr32(b, X64_RDX, X64_RAX);
                const size_t same_z = x64_jcc_rel32(b, X64_CC_E, 0);
                emit_store_be16(b, X64_R9, 0, X64_RDX, has_movbe);
                x64_or_ri32(b, X64_RBX, 2u); /* any_z_write = true */
                x64_patch_rel32(b, same_z, b->pos);
            }
        } else if (zwrite) {
            emit_store_be16(b, X64_R9, 0, X64_RDX, has_movbe);
            x64_or_ri32(b, X64_RBX, 2u);
        }
    } else if (early_z && zwrite) {
        x64_mov_rr32(b, X64_RDX, X64_R14);
        x64_shr_ri32(b, X64_RDX, 11u);
        x64_and_ri32(b, X64_RDX, 0xffffu);
        if (zmode != 0u) {
            x64_cmp_rm32(b, X64_RDX, X64_RBP, CTX_OFF(tmp_oldz));
            const size_t same_z = x64_jcc_rel32(b, X64_CC_E, 0);
            emit_store_be16(b, X64_R9, 0, X64_RDX, has_movbe);
            x64_or_ri32(b, X64_RBX, 2u);
            x64_patch_rel32(b, same_z, b->pos);
        } else {
            emit_store_be16(b, X64_R9, 0, X64_RDX, has_movbe);
            x64_or_ri32(b, X64_RBX, 2u);
        }
    }

    /* ---- STAGE 7: DESTINATION READ & BLENDING (RGB565 & ARGB8888) ---- */
    if (read_dst) {
        if (dst_fmt == 4u) {
            emit_load_be16(b, X64_RSI, X64_R8, 0, has_movbe); /* old in ESI */
        } else {
            x64_load32(b, X64_RSI, X64_R8, 0);
            x64_bswap32(b, X64_RSI); /* native 0xAARRGGBB in ESI */
        }
        x64_store32(b, X64_RBP, CTX_OFF(tmp_olddst), X64_RSI);
    }
    if (blend_mode != RDV_PJIT_BLEND_NONE && blend_mode != RDV_PJIT_BLEND_REPLACE_RD) {
        if (read_dst) {
            if (dst_fmt == 4u) {
                emit_splat16_lo(b, XMM1, X64_RSI);
                emit_unpack565_xmm(b, XMM1, dst_nopad);
                if (dst_bgr)
                    emit_pshuflw(b, XMM1, XMM1, 0xC6u);
            } else if (has_ssse3) {
                emit_movd_load(b, XMM1, X64_R8, 0);
                x64_mov_ri64(b, X64_RAX, (uintptr_t)&g_consts);
                const int32_t unp_off = dst_bgr ? CONST_OFF(abgr8888_be_unp)
                                                : CONST_OFF(argb8888_be_unp);
                emit_pshufb_mem(b, XMM1, X64_RAX, unp_off);
            } else {
                emit_movd_to_xmm(b, XMM1, X64_RSI);
                emit_punpcklbw(b, XMM1, XMM10);
                if (dst_bgr)
                    emit_pshuflw(b, XMM1, XMM1, 0xC6u);
            }
        } else {
            emit_movq_load(b, XMM1, X64_RBP, CTX_OFF(const_dst16));
        }

        if (blend_mode == RDV_PJIT_BLEND_SRC_ALPHA) {
            emit_pshuflw(b, XMM2, XMM0, 0xFFu); /* SrcAlpha broadcast */
            emit_movdqa(b, XMM3, XMM9);
            emit_psubw(b, XMM3, XMM2);          /* 255 - SrcAlpha */
            emit_pmullw(b, XMM0, XMM2);
            emit_pmullw(b, XMM1, XMM3);
            emit_paddw(b, XMM0, XMM1);
            emit_div255_w(b, XMM0, XMM1);
        } else if (blend_mode == RDV_PJIT_BLEND_ALPHA_ADD) {
            emit_pshuflw(b, XMM2, XMM0, 0xffu);
            emit_pmullw(b, XMM0, XMM2);
            emit_div255_w(b, XMM0, XMM3);
            emit_paddw(b, XMM0, XMM1);
            emit_pminsw(b, XMM0, XMM9);
        } else if (blend_mode == RDV_PJIT_BLEND_ADDITIVE ||
                   blend_mode == RDV_PJIT_BLEND_ADD_OPAQUE) {
            emit_paddw(b, XMM0, XMM1);
            emit_pminsw(b, XMM0, XMM9);
        } else if (blend_mode == RDV_PJIT_BLEND_MUL_DST) {
            emit_pmullw(b, XMM0, XMM1);
            emit_div255_w(b, XMM0, XMM1);
        } else if (blend_mode == RDV_PJIT_BLEND_MUL_2X) {
            emit_pmullw(b, XMM0, XMM1);
            emit_paddusw(b, XMM0, XMM0);
            emit_paddusw(b, XMM0, XMM8);
            emit_movdqa(b, XMM1, XMM0);
            emit_psrlw_imm(b, XMM1, 8u);
            emit_paddusw(b, XMM0, XMM1);
            emit_psrlw_imm(b, XMM0, 8u);
        } else if (blend_mode == RDV_PJIT_BLEND_PREMUL) {
            emit_pshuflw(b, XMM2, XMM0, 0xFFu);
            emit_movdqa(b, XMM3, XMM9);
            emit_psubw(b, XMM3, XMM2);
            emit_pmullw(b, XMM1, XMM3);
            emit_div255_w(b, XMM1, XMM2);
            emit_paddw(b, XMM0, XMM1);
            emit_pminsw(b, XMM0, XMM9);
        }
    }

    /* ---- STAGE 8: DST BGR SWAP, DITHER, PACK & STORE ---- */
    if (dst_fmt == 4u) {
        if (dst_bgr)
            emit_pshuflw(b, XMM0, XMM0, 0xC6u);
        if (dither_en) {
            x64_mov_rr32(b, X64_RAX, X64_RBX);
            x64_shr_ri32(b, X64_RAX, 8u);
            x64_and_ri32(b, X64_RAX, 3u);
            emit_movq_load_sib8_disp(b, XMM1, X64_RBP, X64_RAX, CTX_OFF(dither_vec));
            emit_paddw(b, XMM0, XMM1);
            emit_pminsw(b, XMM0, XMM9);
        }
        emit_packuswb(b, XMM0, XMM0);
        emit_movd_from_xmm(b, X64_RAX, XMM0);
        emit_pack_rgb565_from_eax(b, X64_RAX);

        if (read_dst) {
            x64_or_ri32(b, X64_RBX, 1u);
            x64_cmp_rm32(b, X64_RAX, X64_RBP, CTX_OFF(tmp_olddst));
            const size_t same_dst = x64_jcc_rel32(b, X64_CC_E, 0);
            emit_store_be16(b, X64_R8, 0, X64_RAX, has_movbe);
            x64_or_ri32(b, X64_RBX, 4u);
            x64_patch_rel32(b, same_dst, b->pos);
        } else {
            emit_store_be16(b, X64_R8, 0, X64_RAX, has_movbe);
            x64_or_ri32(b, X64_RBX, 5u);
        }
    } else {
        /* dst_fmt == 12 (ARGB8888 big-endian) */
        if (read_dst) {
            if (dst_bgr)
                emit_pshuflw(b, XMM0, XMM0, 0xC6u);
            emit_packuswb(b, XMM0, XMM0);
            emit_movd_from_xmm(b, X64_RAX, XMM0);
            x64_or_ri32(b, X64_RBX, 1u);
            x64_cmp_rm32(b, X64_RAX, X64_RBP, CTX_OFF(tmp_olddst));
            const size_t same_dst32 = x64_jcc_rel32(b, X64_CC_E, 0);
            x64_bswap32(b, X64_RAX);
            x64_store32(b, X64_R8, 0, X64_RAX);
            x64_or_ri32(b, X64_RBX, 4u);
            x64_patch_rel32(b, same_dst32, b->pos);
        } else if (has_ssse3) {
            x64_mov_ri64(b, X64_RAX, (uintptr_t)&g_consts);
            const int32_t shuf_off = dst_bgr ? CONST_OFF(abgr8888_be_shuf)
                                             : CONST_OFF(argb8888_be_shuf);
            emit_pshufb_mem(b, XMM0, X64_RAX, shuf_off);
            emit_movd_store(b, X64_R8, 0, XMM0);
            x64_or_ri32(b, X64_RBX, 5u);
        } else {
            if (dst_bgr)
                emit_pshuflw(b, XMM0, XMM0, 0xC6u);
            emit_packuswb(b, XMM0, XMM0);
            emit_movd_from_xmm(b, X64_RAX, XMM0);
            x64_bswap32(b, X64_RAX);
            x64_store32(b, X64_R8, 0, X64_RAX);
            x64_or_ri32(b, X64_RBX, 5u);
        }
    }

    /* ====================================================================
     * NEXT PIXEL & LOOP BACK-EDGE
     * ==================================================================== */
    const size_t next_pixel = b->pos;
    for (unsigned i = 0u; i < num_skips; ++i)
        x64_patch_rel32(b, skip_patches[i], next_pixel);

    x64_add_ri64(b, X64_R8, dst_step);
    if (use_z)
        x64_add_ri64(b, X64_R9, z_step);
    if (use_z || z_scissor_en)
        emit_add_rm32(b, X64_R14, X64_RBP, CTX_OFF(dz));
    if (src_func != 0u) {
        emit_add_rm32(b, X64_R12, X64_RBP, CTX_OFF(du));
        emit_add_rm32(b, X64_R13, X64_RBP, CTX_OFF(dv));
        if (persp_mode == RDV_PJIT_PERSP_VARY_Q)
            emit_add_rm32(b, X64_R15, X64_RBP, CTX_OFF(dq));
    }
    if (iter_color)
        emit_paddd(b, XMM6, XMM7);
    if (fog_en && iter_f) {
        x64_load32(b, X64_RAX, X64_RBP, CTX_OFF(cf));
        emit_add_rm32(b, X64_RAX, X64_RBP, CTX_OFF(dcf));
        x64_store32(b, X64_RBP, CTX_OFF(cf), X64_RAX);
    }
    if (spec_en && iter_s) {
        emit_movdqu_load(b, XMM1, X64_RBP, CTX_OFF(s_init));
        emit_movdqu_load(b, XMM2, X64_RBP, CTX_OFF(s_step));
        emit_paddd(b, XMM1, XMM2);
        emit_movdqu_store(b, X64_RBP, CTX_OFF(s_init), XMM1);
    }
    if (dither_en) {
        if (x_neg)
            x64_sub_ri32(b, X64_RBX, 0x100u);
        else
            x64_add_ri32(b, X64_RBX, 0x100u);
    }

    emit_dec32(b, X64_R10);
    if (can_dual) {
        x64_cmp_ri32(b, X64_R10, 2u);
        const size_t back_to_dual = x64_jcc_rel32(b, X64_CC_AE, 0);
        x64_patch_rel32(b, back_to_dual, dual_top);
        x64_test_rr32(b, X64_R10, X64_R10);
        const size_t loop_back = x64_jcc_rel32(b, X64_CC_NE, 0);
        x64_patch_rel32(b, loop_back, loop_top);
    } else {
        const size_t loop_back = x64_jcc_rel32(b, X64_CC_NE, 0);
        x64_patch_rel32(b, loop_back, loop_top);
    }

    /* ---- EPILOGUE ---- */
    if (can_dual && tail_zero_exit)
        x64_patch_rel32(b, tail_zero_exit, b->pos);
    x64_and_ri32(b, X64_RBX, 7u);
    x64_store32(b, X64_RBP, CTX_OFF(dirty_flags), X64_RBX);
#ifdef _WIN32
    for (int i = 0; i < n_save_xmms; ++i)
        emit_movdqu_load(b, save_xmms[i], X64_RSP, i * 16);
    x64_add_ri64(b, X64_RSP, xmm_frame);
#endif
    x64_pop(b, X64_R15);
    x64_pop(b, X64_R14);
    x64_pop(b, X64_R13);
    x64_pop(b, X64_R12);
    x64_pop(b, X64_RDI);
    x64_pop(b, X64_RSI);
    x64_pop(b, X64_RBP);
    x64_pop(b, X64_RBX);
    x64_ret(b);

    return !b->overflow;
}
#endif /* RDV_PJIT_X64 */

static inline rdv_pixel_span_jit_fn pjit_lookup_arena(const pjit_arena *arena, uint64_t key_raw) {
    if (!arena->code_rx)
        return NULL;
    const uint32_t start = pjit_hash(key_raw);
    for (uint32_t probe = 0u; probe < PJIT_MAX_PROBE; ++probe) {
        const pjit_slot *slot = &arena->slots[(start + probe) & (PJIT_CACHE_SLOTS - 1u)];
#if defined(__GNUC__) || defined(__clang__)
        const uintptr_t fn = __atomic_load_n(&slot->fn, __ATOMIC_ACQUIRE);
#else
        const uintptr_t fn = slot->fn;
#endif
        if (!fn)
            break;
        if (slot->key == key_raw)
            return (rdv_pixel_span_jit_fn)fn;
    }
    return NULL;
}

/* Return true iff zero worker threads hold an active execution pin on arena `idx`.
 * Non-blocking: callers must never spin for pins while holding g_pjit.lock,
 * because a pinned thread may need g_pjit.lock on a cache miss. */
static bool pjit_arena_is_quiescent(uint32_t idx) {
    for (unsigned i = 0u; i < PJIT_NUM_STRIPES; ++i) {
        if (pjit_atomic_load_i32_seq(&g_stripes[i].refs[idx]) > 0)
            return false;
    }
    return true;
}

/* Must be called with g_pjit.lock held. Non-blocking: if the standby arena
 * still has active pins, returns false so the caller can fall back cleanly to
 * the reference renderer instead of deadlocking under g_pjit.lock. Otherwise
 * allocates/resets the standby W^X arena and bumps its generation. Caller must
 * publish active_idx = next_idx after any initial kernel compile. */
static bool pjit_prepare_standby_locked(uint32_t next_idx) {
    pjit_arena *standby = &g_pjit.arenas[next_idx];
    if (!pjit_arena_is_quiescent(next_idx))
        return false;
    if (!pjit_alloc_arena(standby, PJIT_CODE_BYTES))
        return false;
    memset(standby->slots, 0, sizeof(standby->slots));
    standby->code_pos = 0u;
    standby->used_slots = 0u;
    g_pjit.next_gen++;
    pjit_atomic_store_u64_rel(&standby->gen, g_pjit.next_gen);
    return true;
}

static rdv_pixel_span_jit_fn pjit_compile_into_arena_locked(pjit_arena *arena,
                                                            rdv_pixel_jit_key key,
                                                            bool *out_need_evict) {
    if (out_need_evict)
        *out_need_evict = false;
    if (!arena->code_rw || !arena->code_rx)
        return NULL;
    const uint32_t start = pjit_hash(key.raw);
    pjit_slot *empty_slot = NULL;
    for (uint32_t probe = 0u; probe < PJIT_MAX_PROBE; ++probe) {
        pjit_slot *slot = &arena->slots[(start + probe) & (PJIT_CACHE_SLOTS - 1u)];
        if (slot->fn == 0u) {
            empty_slot = slot;
            break;
        }
        if (slot->key == key.raw)
            return (rdv_pixel_span_jit_fn)slot->fn;
    }
    const size_t aligned = (arena->code_pos + 15u) & ~(size_t)15u;
    if (!empty_slot || arena->used_slots >= PJIT_MAX_LOAD ||
        aligned + PJIT_MAX_KERNEL > arena->code_cap) {
        if (out_need_evict)
            *out_need_evict = true;
        return NULL;
    }

    size_t code_bytes = 0u;
#if RDV_PJIT_X64
    x64_buf buf;
    buf.base = arena->code_rw + aligned;
    buf.pos = 0u;
    buf.cap = PJIT_MAX_KERNEL;
    buf.overflow = false;
    const uint32_t fmask = pjit_atomic_load_u32_acq(&g_pjit.feature_mask);
    const bool use_ssse3 = g_pjit.has_ssse3 && ((fmask & RDV_PJIT_FEAT_SSSE3) != 0u);
    const bool use_sse41 = g_pjit.has_sse41 && ((fmask & RDV_PJIT_FEAT_SSE41) != 0u);
    const bool use_movbe = g_pjit.has_movbe && ((fmask & RDV_PJIT_FEAT_MOVBE) != 0u);
    if (!compile_pixel_kernel(&buf, key, use_ssse3, use_sse41, use_movbe) || buf.pos == 0u)
        return NULL;
    code_bytes = buf.pos;
#elif RDV_PJIT_A64
    a64_buf buf;
    buf.base = arena->code_rw + aligned;
    buf.pos = 0u;
    buf.cap = PJIT_MAX_KERNEL;
    buf.overflow = false;
    pjit_set_writable(true);
    const bool ok = compile_pixel_kernel_a64(&buf, key) && buf.pos > 0u;
    pjit_set_writable(false);
    if (!ok)
        return NULL;
    code_bytes = buf.pos;
#endif

    uint8_t *rx_entry = arena->code_rx + aligned;
#if defined(_WIN32)
    FlushInstructionCache(GetCurrentProcess(), rx_entry, code_bytes);
#elif defined(__APPLE__) && defined(__aarch64__)
    sys_icache_invalidate(rx_entry, code_bytes);
#else
    __builtin___clear_cache((char *)rx_entry, (char *)rx_entry + code_bytes);
#endif
    arena->code_pos = aligned + code_bytes;
    arena->used_slots++;
    g_pjit.kernels_compiled++;
    empty_slot->key = key.raw;
    const uintptr_t fn_ptr = (uintptr_t)rx_entry;
#if defined(__GNUC__) || defined(__clang__)
    __atomic_store_n(&empty_slot->fn, fn_ptr, __ATOMIC_RELEASE);
#else
    empty_slot->fn = fn_ptr;
#endif
    return (rdv_pixel_span_jit_fn)fn_ptr;
}

static rdv_pixel_span_jit_fn pjit_compile_slow(rdv_pixel_jit_key key, uint32_t *pinned_idx,
                                               uint64_t *out_gen, unsigned stripe) {
    /* Drop any execution pin BEFORE acquiring g_pjit.lock so a thread waiting
     * for compilation can never block an arena rotation (lock-order invariant:
     * never hold an arena pin while acquiring g_pjit.lock). A fresh pin on the
     * target arena is always re-acquired before unlocking g_pjit.lock. */
    if (pinned_idx)
        pjit_atomic_sub_i32_rel(&g_stripes[stripe].refs[*pinned_idx], 1);

#ifdef _WIN32
    EnterCriticalSection(&g_pjit.lock);
#else
    pthread_mutex_lock(&g_pjit.lock);
#endif

    uint32_t cur = pjit_atomic_load_u32_acq(&g_pjit.active_idx);
    pjit_arena *arena = &g_pjit.arenas[cur];
    bool need_evict = false;
    rdv_pixel_span_jit_fn result = pjit_compile_into_arena_locked(arena, key, &need_evict);
    if (!result && need_evict) {
        /* Capacity, load factor, or probe chain exhausted: try rotating to the
         * standby W^X arena without blocking. If the standby is still pinned,
         * return NULL so the caller falls back to the reference renderer. */
        const uint32_t next = cur ^ 1u;
        if (pjit_prepare_standby_locked(next)) {
            pjit_arena *standby = &g_pjit.arenas[next];
            result = pjit_compile_into_arena_locked(standby, key, NULL);
            cur = next;
            arena = standby;
            if (pinned_idx) {
                pjit_atomic_add_i32_seq(&g_stripes[stripe].refs[cur], 1);
                *pinned_idx = cur;
            }
            pjit_atomic_store_u32_seq(&g_pjit.active_idx, next);
            g_pjit.evictions++;
        } else if (pinned_idx) {
            pjit_atomic_add_i32_seq(&g_stripes[stripe].refs[cur], 1);
            *pinned_idx = cur;
        }
    } else if (pinned_idx) {
        pjit_atomic_add_i32_seq(&g_stripes[stripe].refs[cur], 1);
        *pinned_idx = cur;
    }
    if (out_gen)
        *out_gen = pjit_atomic_load_u64_acq(&arena->gen);

#ifdef _WIN32
    LeaveCriticalSection(&g_pjit.lock);
#else
    pthread_mutex_unlock(&g_pjit.lock);
#endif
    return result;
}

rdv_pixel_span_jit_fn rdv_pixel_jit_get(rdv_pixel_jit_key key) {
    if (!rdv_pixel_jit_is_enabled() || key.raw == 0u)
        return NULL;
    pjit_ensure_init();
    const uint32_t idx = pjit_atomic_load_u32_acq(&g_pjit.active_idx);
    rdv_pixel_span_jit_fn fn = pjit_lookup_arena(&g_pjit.arenas[idx], key.raw);
    if (fn)
        return fn;
    return pjit_compile_slow(key, NULL, NULL, 0u);
}

bool rdv_pixel_jit_exec(rdv_pixel_jit_key key, rdv_pixel_jit_ctx *ctx,
                        uint64_t *l1_key, uint64_t *l1_gen, void **l1_fn) {
    if (!rdv_pixel_jit_is_enabled() || key.raw == 0u)
        return false;
    pjit_ensure_init();

    const unsigned stripe = pjit_thread_stripe();
    uint32_t idx;
    for (;;) {
        idx = pjit_atomic_load_u32_acq(&g_pjit.active_idx);
        pjit_atomic_add_i32_seq(&g_stripes[stripe].refs[idx], 1);
        if (pjit_atomic_load_u32_seq(&g_pjit.active_idx) == idx)
            break;
        pjit_atomic_sub_i32_rel(&g_stripes[stripe].refs[idx], 1);
    }

    pjit_arena *arena = &g_pjit.arenas[idx];
    uint64_t gen = pjit_atomic_load_u64_acq(&arena->gen);
    rdv_pixel_span_jit_fn fn = NULL;
    if (l1_key && l1_gen && l1_fn && *l1_gen == gen && *l1_key == key.raw && *l1_fn) {
        fn = (rdv_pixel_span_jit_fn)(uintptr_t)(*l1_fn);
    } else {
        fn = pjit_lookup_arena(arena, key.raw);
        if (!fn)
            fn = pjit_compile_slow(key, &idx, &gen, stripe);
        if (fn && l1_key && l1_gen && l1_fn) {
            *l1_key = key.raw;
            *l1_gen = gen;
            *l1_fn = (void *)(uintptr_t)fn;
        }
    }

    if (fn)
        pjit_call_kernel(fn, ctx);

    pjit_atomic_sub_i32_rel(&g_stripes[stripe].refs[idx], 1);
    return fn != NULL;
}

void rdv_pixel_jit_pin_begin(bool *pinned, uint32_t *idx_out, uint32_t *stripe_out,
                             uint64_t *gen_out) {
    if (!rdv_pixel_jit_is_enabled()) {
        if (pinned)
            *pinned = false;
        return;
    }
    pjit_ensure_init();
    const unsigned stripe = pjit_thread_stripe();
    uint32_t idx;
    for (;;) {
        idx = pjit_atomic_load_u32_acq(&g_pjit.active_idx);
        pjit_atomic_add_i32_seq(&g_stripes[stripe].refs[idx], 1);
        if (pjit_atomic_load_u32_seq(&g_pjit.active_idx) == idx)
            break;
        pjit_atomic_sub_i32_rel(&g_stripes[stripe].refs[idx], 1);
    }
    *idx_out = idx;
    *stripe_out = stripe;
    *gen_out = pjit_atomic_load_u64_acq(&g_pjit.arenas[idx].gen);
    *pinned = true;
}

void rdv_pixel_jit_pin_end(bool *pinned, uint32_t idx, uint32_t stripe) {
    if (!pinned || !*pinned)
        return;
    *pinned = false;
    pjit_atomic_sub_i32_rel(&g_stripes[stripe].refs[idx], 1);
}

bool rdv_pixel_jit_exec_pinned(uint32_t *pin_idx, uint32_t pin_stripe, uint64_t *pin_gen,
                               rdv_pixel_jit_key key, rdv_pixel_jit_ctx *ctx,
                               uint64_t *l1_key, uint64_t *l1_gen, void **l1_fn) {
    if (key.raw == 0u)
        return false;
    uint32_t idx = *pin_idx;
    uint64_t gen = *pin_gen;
    rdv_pixel_span_jit_fn fn = NULL;
    if (l1_key && l1_gen && l1_fn && *l1_gen == gen && *l1_key == key.raw && *l1_fn) {
        fn = (rdv_pixel_span_jit_fn)(uintptr_t)(*l1_fn);
    } else {
        fn = pjit_lookup_arena(&g_pjit.arenas[idx], key.raw);
        if (!fn) {
            fn = pjit_compile_slow(key, &idx, &gen, pin_stripe);
            *pin_idx = idx;
            *pin_gen = gen;
        }
        if (fn && l1_key && l1_gen && l1_fn) {
            *l1_key = key.raw;
            *l1_gen = gen;
            *l1_fn = (void *)(uintptr_t)fn;
        }
    }
    if (!fn)
        return false;
    pjit_call_kernel(fn, ctx);
    return true;
}

void rdv_pixel_jit_flush(void) {
    pjit_ensure_init();
#ifdef _WIN32
    EnterCriticalSection(&g_pjit.lock);
#else
    pthread_mutex_lock(&g_pjit.lock);
#endif
    const uint32_t cur = pjit_atomic_load_u32_acq(&g_pjit.active_idx);
    const uint32_t next = cur ^ 1u;
    if (pjit_prepare_standby_locked(next)) {
        pjit_atomic_store_u32_seq(&g_pjit.active_idx, next);
        g_pjit.evictions++;
    }
#ifdef _WIN32
    LeaveCriticalSection(&g_pjit.lock);
#else
    pthread_mutex_unlock(&g_pjit.lock);
#endif
}

void rdv_pixel_jit_set_feature_mask(unsigned mask) {
    pjit_ensure_init();
    pjit_atomic_store_u32_seq(&g_pjit.feature_mask, (uint32_t)(mask & RDV_PJIT_FEAT_ALL));
    rdv_pixel_jit_flush();
}

void rdv_pixel_jit_get_stats(rdv_pixel_jit_stats *out) {
    if (!out)
        return;
    pjit_ensure_init();
    const uint32_t idx = pjit_atomic_load_u32_acq(&g_pjit.active_idx);
    const pjit_arena *arena = &g_pjit.arenas[idx];
    out->kernels_compiled = g_pjit.kernels_compiled;
    out->cache_bytes_used = arena->code_pos;
    out->evictions = g_pjit.evictions;
    out->available = arena->code_rx != NULL;
    out->wx_protected = arena->wx_protected;
    out->has_ssse3 = g_pjit.has_ssse3;
    out->has_sse41 = g_pjit.has_sse41;
    out->has_movbe = g_pjit.has_movbe;
    out->has_neon  = g_pjit.has_neon;
}

#endif /* RDV_PJIT_NATIVE */
