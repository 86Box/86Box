/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-086: State-specialized x86-64 SSE2/SSSE3/SSE4.1 Pixel Span Dynarec.
 *
 * Compiles one branch-free native host kernel per 3D pixel-pipeline state key.
 * Every compiled kernel is bit-identical to rdv_software_pixel_coverage() and
 * safe to invoke concurrently from multiple pixel worker threads (lock-free
 * lookup table + immutable published code cache).
 */
#ifndef RDV_SOFTWARE_PIXEL_JIT_H
#define RDV_SOFTWARE_PIXEL_JIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Blend modes compiled directly into native SSE2/SSE4.1 kernels. */
enum {
    RDV_PJIT_BLEND_NONE       = 0u, /* opaque / no blend */
    RDV_PJIT_BLEND_SRC_ALPHA  = 1u, /* SrcAlpha / 1-SrcAlpha (0x32) */
    RDV_PJIT_BLEND_ADDITIVE   = 2u, /* One / One (0x77) */
    RDV_PJIT_BLEND_MUL_DST    = 3u, /* DstColor / Zero (0x60) or Zero / SrcColor (0x06) */
    RDV_PJIT_BLEND_PREMUL     = 4u, /* One / 1-SrcAlpha (0x37) */
    RDV_PJIT_BLEND_REPLACE_RD = 5u, /* opaque RGB565 with DstRead side effect (0x32, src_fmt=4, replace) */
    RDV_PJIT_BLEND_ADD_OPAQUE = 6u  /* opaque RGB565 + Dst (0x42, src_fmt=4, replace) */
};

/* Perspective projection modes compiled into native kernels. */
enum {
    RDV_PJIT_PERSP_AFFINE  = 0u,
    RDV_PJIT_PERSP_CONST_Q = 1u,
    RDV_PJIT_PERSP_VARY_Q  = 2u
};

/* Compact 64-bit state key: every mode bit baked into compiled machine code. */
typedef union rdv_pixel_jit_key {
    uint64_t raw;
    struct {
        uint64_t dst_fmt          : 4; /* 4=RGB565, 12=ARGB8888 */
        uint64_t src_func         : 2; /* 0=none, 1=replace, 3=modulate */
        uint64_t src_fmt          : 4; /* 4=565, 5=4444, 6=1555, 8=indexed4 */
        uint64_t src_filter       : 1; /* 0=point, 1=bilinear */
        uint64_t src_nopad        : 1;
        uint64_t src_bgr          : 1;
        uint64_t dst_nopad        : 1;
        uint64_t dst_bgr          : 1;
        uint64_t swap_uv          : 1;
        uint64_t u_clamp          : 1;
        uint64_t v_clamp          : 1;
        uint64_t persp_mode       : 2; /* RDV_PJIT_PERSP_* */
        uint64_t refine_seed : 1;
        uint64_t keep_wide        : 1;
        uint64_t zero_uses_uv     : 1;
        uint64_t zmode            : 4; /* 0..6 or 8 (RDV_Z_LEQUAL_PLUS_ONE) */
        uint64_t zwrite           : 1;
        uint64_t z_scissor_en     : 1;
        uint64_t chroma_en        : 1;
        uint64_t alpha_test_en    : 1;
        uint64_t blend_mode       : 3; /* RDV_PJIT_BLEND_* */
        uint64_t read_dst         : 1;
        uint64_t fog_en           : 1;
        uint64_t fog_q8           : 1;
        uint64_t mod_q8           : 1;
        uint64_t dither_en        : 1;
        uint64_t iter_color       : 1; /* iter_d || iter_a */
        uint64_t iter_f           : 1;
        uint64_t x_neg            : 1;
        uint64_t reserved         : 22;
    } f;
} rdv_pixel_jit_key;

typedef struct rdv_pixel_jit_ctx {
    uint8_t        *dst_ptr;
    uint8_t        *z_ptr;
    const uint8_t  *tex_base;
    const uint32_t *seed_table;
    uint32_t        count;
    uint32_t        src_stride;
    uint32_t        umask;
    uint32_t        vmask;
    uint32_t        umask_f;
    uint32_t        vmask_f;
    uint32_t        u_edge;
    uint32_t        v_edge;
    uint32_t        z;
    uint32_t        dz;
    uint32_t        q;
    uint32_t        dq;
    uint32_t        u;
    uint32_t        du;
    uint32_t        v;
    uint32_t        dv;
    uint32_t        cf;
    uint32_t        dcf;
    uint32_t        const_recip;
    uint32_t        const_shift;
    uint64_t        const_bias;
    uint32_t        alpha_thres;
    uint32_t        const_fog;
    uint32_t        chroma_val;
    uint32_t        chroma_mask;
    uint32_t        dith_init;
    uint32_t        dirty_flags; /* OUT: bit0=any_hit, bit1=any_z_write, bit2=any_dst_write */
    uint32_t        tmp_oldz;
    uint32_t        tmp_olddst;
    uint32_t        tmp_u0;
    uint32_t        tmp_v0;
    uint32_t        tmp_fu;
    uint32_t        tmp_fv;
    uint32_t        tmp_pad[2];
    int32_t         c_init[4];       /* [cb, cg, cr, ca] 16.16 signed */
    int32_t         c_step[4];       /* [dcb, dcg, dcr, dca] 16.16 signed */
    uint16_t        base_color16[8]; /* [B, G, R, A, 0, 0, 0, 0] */
    uint16_t        fog_color16[8];  /* [B, G, R, 0, 0, 0, 0, 0] */
    uint16_t        const_dst16[8];  /* [B, G, R, A, 0, 0, 0, 0] */
    uint64_t        dither_vec[4];   /* 4x [d5, d6, d5, 0] */
    const uint64_t *pal64;           /* pointer to 16x [B16, G16, R16, A16] (zero memcpy!) */
} rdv_pixel_jit_ctx;

typedef void (*rdv_pixel_span_jit_fn)(rdv_pixel_jit_ctx *ctx);

typedef struct rdv_pixel_jit_stats {
    uint64_t kernels_compiled;
    uint64_t cache_bytes_used;
    bool     available;
    bool     has_ssse3;
    bool     has_sse41;
} rdv_pixel_jit_stats;

/* Look up or compile a native span kernel for key. Returns NULL if unsupported,
 * disabled, or if the host architecture has no pixel JIT backend. */
rdv_pixel_span_jit_fn rdv_pixel_jit_get(rdv_pixel_jit_key key);

/* Verify (with O(1) cached pointer check) that every upper-half seed ROM entry
 * lies in [0x40000000, 0x80000000), proving nonzero perspective reciprocals. */
bool rdv_pixel_jit_seed_valid(const uint32_t *seed_table, size_t count);

/* Enable/disable pixel JIT at runtime (used by differential tests/benchmarks). */
void rdv_pixel_jit_set_enabled(bool enabled);
bool rdv_pixel_jit_is_enabled(void);
void rdv_pixel_jit_get_stats(rdv_pixel_jit_stats *out);

#endif
