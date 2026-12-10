/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-086: State-specialized AArch64 (ARM64) NEON Pixel Span Dynarec.
 *
 * Included unconditionally by software_pixel_jit.c so x86-64 builds also
 * compile-check and encoding-validate every emitted 32-bit AArch64 instruction.
 *
 * Strict AAPCS64 ABI compliance (Linux ARM64, Apple Silicon, Windows-on-ARM64):
 *   - Leaf function (zero BL/BLR calls).
 *   - Saves/restores X29/X30 and X19..X28 in a 16-byte-aligned 96-byte frame.
 *   - Uses ONLY caller-saved NEON registers V0..V7 and V16..V31 (never V8..V15).
 *   - NEVER reads or writes platform register X18.
 *
 * Register Map:
 *   X19 = ctx (rdv_pixel_jit_ctx *)      W9  = dirty_flags (flushed at epilogue)
 *   X20 = &g_consts (rdv_pjit_consts *)  W10 = cf (iterated fog 16.16)
 *   X21 = dst_ptr                        W11 = dith_idx (0..3)
 *   X22 = z_ptr                          W12 = dz
 *   X23 = tex_base                       W13 = du
 *   W24 = remaining count                W14 = dv
 *   W25 = z                              W15 = dq
 *   W26 = u                              X0..X8, X16, X17 = scratch
 *   W27 = v
 *   X28 = q (VARY_Q) / const_recip (CONST_Q, 64-bit sign-extended)
 *
 * NEON Vector Map (all caller-saved):
 *   V0       = current pixel [B, G, R, A] (4x u16 in low 64 bits)
 *   V1..V7   = scratch / bilinear taps / unpacked dst / blend temporaries
 *   V16      = c128   {128} x 8
 *   V17      = c255   {255} x 8
 *   V18      = c256   {256} x 8
 *   V19      = alpha255 {0, 0, 0, 255} x 2
 *   V20      = c_cur (4x i32 if iter_color, else base_color16)
 *   V21      = c_step (4x i32 if iter_color)
 *   V22      = fog_color16
 *   V23      = s_cur (4x i32 if iter_s, else spec_color16)
 *   V24      = s_step (4x i32 if iter_s)
 *   V25      = const_dst16 (when blend != NONE && !read_dst)
 *   V26..V31 = preloaded source-format unpack constants (zero in-loop loads!)
 */

#include "backend/arm64/a64_emit.h"

/* --------------------------------------------------------------------------
 * AArch64 Scalar & ARMv8.0-A Advanced SIMD (NEON) Instruction Emitters
 * -------------------------------------------------------------------------- */
static inline void a64n_mov_xi(a64_buf *b, int xd, uint64_t imm) {
    a64_emit(b, 0xD2800000u | ((uint32_t)(imm & 0xffffu) << 5u) | (uint32_t)(xd & 31));
    for (unsigned hw = 1u; hw < 4u; ++hw) {
        const uint16_t part = (uint16_t)((imm >> (hw * 16u)) & 0xffffu);
        if (part)
            a64_emit(b, 0xF2800000u | (hw << 21u) | ((uint32_t)part << 5u) | (uint32_t)(xd & 31));
    }
}

static inline void a64n_sxtw(a64_buf *b, int xd, int wn) {
    a64_emit(b, 0x93407C00u | ((uint32_t)(wn & 31) << 5u) | (uint32_t)(xd & 31));
}

static inline void a64n_clz32(a64_buf *b, int wd, int wn) {
    a64_emit(b, 0x5AC01000u | ((uint32_t)(wn & 31) << 5u) | (uint32_t)(wd & 31));
}

static inline void a64n_mul64(a64_buf *b, int xd, int xn, int xm) {
    a64_emit(b, 0x9B007C00u | ((uint32_t)(xm & 31) << 16u) |
                ((uint32_t)(xn & 31) << 5u) | (uint32_t)(xd & 31));
}

static inline void a64n_umull(a64_buf *b, int xd, int wn, int wm) {
    a64_emit(b, 0x9BA07C00u | ((uint32_t)(wm & 31) << 16u) |
                ((uint32_t)(wn & 31) << 5u) | (uint32_t)(xd & 31));
}

static inline void a64n_asr_rri64(a64_buf *b, int xd, int xn, uint8_t sh) {
    a64_emit(b, 0x9340FC00u | (((uint32_t)(sh & 63u)) << 16u) |
                ((uint32_t)(xn & 31) << 5u) | (uint32_t)(xd & 31));
}

static inline void a64n_asrv64(a64_buf *b, int xd, int xn, int xm) {
    a64_emit(b, 0x9AC02800u | ((uint32_t)(xm & 31) << 16u) |
                ((uint32_t)(xn & 31) << 5u) | (uint32_t)(xd & 31));
}

static inline void a64n_and_rrr64(a64_buf *b, int xd, int xn, int xm) {
    a64_emit(b, 0x8A000000u | ((uint32_t)(xm & 31) << 16u) |
                ((uint32_t)(xn & 31) << 5u) | (uint32_t)(xd & 31));
}

static inline void a64n_cmp_rr64(a64_buf *b, int xn, int xm) {
    a64_emit(b, 0xEB00001Fu | ((uint32_t)(xm & 31) << 16u) | ((uint32_t)(xn & 31) << 5u));
}

static inline void a64n_csel64(a64_buf *b, int xd, int xn, int xm, int cc) {
    a64_emit(b, 0x9A800000u | ((uint32_t)(xm & 31) << 16u) | ((uint32_t)(cc & 15) << 12u) |
                ((uint32_t)(xn & 31) << 5u) | (uint32_t)(xd & 31));
}

static inline void a64n_orr_rri32(a64_buf *b, int wd, int wn, uint32_t imm) {
    if (!a64_logic_rri32(b, 0x32000000u, wd, wn, imm)) {
        a64_mov_wi(b, A64_X16, imm);
        a64_orr_rrr32(b, wd, wn, A64_X16);
    }
}

static inline void a64n_tst_ri32(a64_buf *b, int wn, uint32_t imm) {
    if (!a64_logic_rri32(b, 0x72000000u, A64_ZR, wn, imm)) {
        a64_mov_wi(b, A64_X16, imm);
        a64_emit(b, 0x6A00001Fu | ((uint32_t)(A64_X16 & 31) << 16u) |
                    ((uint32_t)(wn & 31) << 5u));
    }
}

static inline void a64n_ldrh_u(a64_buf *b, int wt, int xn, uint32_t off) {
    a64_emit(b, 0x79400000u | (((off >> 1u) & 0xfffu) << 10u) |
                ((uint32_t)(xn & 31) << 5u) | (uint32_t)(wt & 31));
}

static inline void a64n_strh_u(a64_buf *b, int wt, int xn, uint32_t off) {
    a64_emit(b, 0x79000000u | (((off >> 1u) & 0xfffu) << 10u) |
                ((uint32_t)(xn & 31) << 5u) | (uint32_t)(wt & 31));
}

static inline void a64n_ldrh_x(a64_buf *b, int wt, int xn, int xm) {
    a64_emit(b, 0x78606800u | ((uint32_t)(xm & 31) << 16u) |
                ((uint32_t)(xn & 31) << 5u) | (uint32_t)(wt & 31));
}

static inline void a64n_ldrb_x(a64_buf *b, int wt, int xn, int xm) {
    a64_emit(b, 0x38606800u | ((uint32_t)(xm & 31) << 16u) |
                ((uint32_t)(xn & 31) << 5u) | (uint32_t)(wt & 31));
}

/* NEON loads/stores */
static inline void a64n_ldr_q(a64_buf *b, int vt, int xn, uint32_t off) {
    a64_emit(b, 0x3DC00000u | (((off >> 4u) & 0xfffu) << 10u) |
                ((uint32_t)(xn & 31) << 5u) | (uint32_t)(vt & 31));
}

static inline void a64n_ldr_d(a64_buf *b, int vt, int xn, uint32_t off) {
    a64_emit(b, 0xFD400000u | (((off >> 3u) & 0xfffu) << 10u) |
                ((uint32_t)(xn & 31) << 5u) | (uint32_t)(vt & 31));
}

static inline void a64n_ldr_d_idx3(a64_buf *b, int vt, int xn, int xm) {
    /* LDR Dt, [Xn, Xm, LSL #3] */
    a64_emit(b, 0xFC607800u | ((uint32_t)(xm & 31) << 16u) |
                ((uint32_t)(xn & 31) << 5u) | (uint32_t)(vt & 31));
}

static inline void a64n_ldr_s(a64_buf *b, int vt, int xn, uint32_t off) {
    a64_emit(b, 0xBD400000u | (((off >> 2u) & 0xfffu) << 10u) |
                ((uint32_t)(xn & 31) << 5u) | (uint32_t)(vt & 31));
}

static inline void a64n_str_s(a64_buf *b, int vt, int xn, uint32_t off) {
    a64_emit(b, 0xBD000000u | (((off >> 2u) & 0xfffu) << 10u) |
                ((uint32_t)(xn & 31) << 5u) | (uint32_t)(vt & 31));
}

/* NEON vector ops */
static inline void a64n_mov_v(a64_buf *b, int vd, int vn) {
    if (vd == vn)
        return;
    a64_emit(b, 0x4EA01C00u | ((uint32_t)(vn & 31) << 16u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_zero_v(a64_buf *b, int vd) {
    a64_emit(b, 0x6E201C00u | ((uint32_t)(vd & 31) << 16u) |
                ((uint32_t)(vd & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_and_v(a64_buf *b, int vd, int vn, int vm) {
    a64_emit(b, 0x4E201C00u | ((uint32_t)(vm & 31) << 16u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_orr_v(a64_buf *b, int vd, int vn, int vm) {
    a64_emit(b, 0x4EA01C00u | ((uint32_t)(vm & 31) << 16u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_dup_8h_w(a64_buf *b, int vd, int wn) {
    a64_emit(b, 0x4E020C00u | ((uint32_t)(wn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_dup_8h_lane(a64_buf *b, int vd, int vn, unsigned lane) {
    a64_emit(b, 0x4E020400u | ((lane & 7u) << 18u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_ins_h_w(a64_buf *b, int vd, unsigned lane, int wn) {
    a64_emit(b, 0x4E021C00u | ((lane & 7u) << 18u) |
                ((uint32_t)(wn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_ins_h_h(a64_buf *b, int vd, unsigned dst_l, int vn, unsigned src_l) {
    a64_emit(b, 0x6E020400u | ((dst_l & 7u) << 18u) | ((src_l & 7u) << 12u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_umov_w_h(a64_buf *b, int wd, int vn, unsigned lane) {
    a64_emit(b, 0x0E023C00u | ((lane & 7u) << 18u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(wd & 31));
}

static inline void a64n_fmov_w_s(a64_buf *b, int wd, int vn) {
    a64_emit(b, 0x1E260000u | ((uint32_t)(vn & 31) << 5u) | (uint32_t)(wd & 31));
}

static inline void a64n_add_8h(a64_buf *b, int vd, int vn, int vm) {
    a64_emit(b, 0x4E608400u | ((uint32_t)(vm & 31) << 16u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_sub_8h(a64_buf *b, int vd, int vn, int vm) {
    a64_emit(b, 0x6E608400u | ((uint32_t)(vm & 31) << 16u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_uqadd_8h(a64_buf *b, int vd, int vn, int vm) {
    a64_emit(b, 0x6E600C00u | ((uint32_t)(vm & 31) << 16u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_mul_8h(a64_buf *b, int vd, int vn, int vm) {
    a64_emit(b, 0x4E609C00u | ((uint32_t)(vm & 31) << 16u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_mla_8h(a64_buf *b, int vd, int vn, int vm) {
    a64_emit(b, 0x4E609400u | ((uint32_t)(vm & 31) << 16u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_sqrdmulh_8h(a64_buf *b, int vd, int vn, int vm) {
    a64_emit(b, 0x6E60B400u | ((uint32_t)(vm & 31) << 16u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_umin_8h(a64_buf *b, int vd, int vn, int vm) {
    a64_emit(b, 0x6E606C00u | ((uint32_t)(vm & 31) << 16u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_ushr_8h(a64_buf *b, int vd, int vn, unsigned sh) {
    a64_emit(b, 0x6F000400u | (((32u - sh) & 0x1fu) << 16u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_shl_8h(a64_buf *b, int vd, int vn, unsigned sh) {
    a64_emit(b, 0x4F005400u | (((16u + sh) & 0x1fu) << 16u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_add_4s(a64_buf *b, int vd, int vn, int vm) {
    a64_emit(b, 0x4EA08400u | ((uint32_t)(vm & 31) << 16u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_sshr_4s_16(a64_buf *b, int vd, int vn) {
    /* SSHR Vd.4S, Vn.4S, #16 (immh:immb = 64 - 16 = 48) */
    a64_emit(b, 0x4F000400u | (48u << 16u) | ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_sqxtun_4h(a64_buf *b, int vd, int vn) {
    /* SQXTUN Vd.4H, Vn.4S: clamp signed 32-bit -> [0..65535] u16 */
    a64_emit(b, 0x2E612800u | ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_uqxtn_8b(a64_buf *b, int vd, int vn) {
    a64_emit(b, 0x2E214800u | ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_tbl_16b(a64_buf *b, int vd, int vn, int vm) {
    a64_emit(b, 0x4E000000u | ((uint32_t)(vm & 31) << 16u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_zip1_2d(a64_buf *b, int vd, int vn, int vm) {
    a64_emit(b, 0x4EC03800u | ((uint32_t)(vm & 31) << 16u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_zip2_2d(a64_buf *b, int vd, int vn, int vm) {
    a64_emit(b, 0x4EC07800u | ((uint32_t)(vm & 31) << 16u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

static inline void a64n_ext_8(a64_buf *b, int vd, int vn, int vm) {
    a64_emit(b, 0x6E000000u | ((uint32_t)(vm & 31) << 16u) | (8u << 11u) |
                ((uint32_t)(vn & 31) << 5u) | (uint32_t)(vd & 31));
}

/* --------------------------------------------------------------------------
 * AArch64 NEON Pixel Pipeline Stage Helpers
 * -------------------------------------------------------------------------- */
#define A64_CTX_OFF(field)   ((uint32_t)offsetof(rdv_pixel_jit_ctx, field))
#define A64_CONST_OFF(field) ((uint32_t)offsetof(rdv_pjit_consts, field))

_Static_assert((offsetof(rdv_pixel_jit_ctx, c_init) & 15u) == 0u, "c_init 16B align");
_Static_assert((offsetof(rdv_pixel_jit_ctx, c_step) & 15u) == 0u, "c_step 16B align");
_Static_assert((offsetof(rdv_pixel_jit_ctx, s_init) & 15u) == 0u, "s_init 16B align");
_Static_assert((offsetof(rdv_pixel_jit_ctx, s_step) & 15u) == 0u, "s_step 16B align");
_Static_assert((offsetof(rdv_pixel_jit_ctx, base_color16) & 15u) == 0u, "base_color16 16B align");
_Static_assert((offsetof(rdv_pixel_jit_ctx, fog_color16) & 15u) == 0u, "fog_color16 16B align");
_Static_assert((offsetof(rdv_pixel_jit_ctx, spec_color16) & 15u) == 0u, "spec_color16 16B align");
_Static_assert((offsetof(rdv_pixel_jit_ctx, const_dst16) & 15u) == 0u, "const_dst16 16B align");
_Static_assert((offsetof(rdv_pixel_jit_ctx, dither_vec) & 7u) == 0u, "dither_vec 8B align");

/* Saturate signed 64-bit Xreg to [INT32_MIN, INT32_MAX] (uses X16, X17). */
static void a64_emit_sat_i32(a64_buf *b, int xr) {
    a64n_mov_xi(b, A64_X16, (uint64_t)0x000000007fffffffULL);
    a64n_cmp_rr64(b, xr, A64_X16);
    a64n_csel64(b, xr, A64_X16, xr, A64_CC_GT);
    a64n_mov_xi(b, A64_X16, (uint64_t)0xffffffff80000000ULL);
    a64n_cmp_rr64(b, xr, A64_X16);
    a64n_csel64(b, xr, A64_X16, xr, A64_CC_LT);
}

/* Project (W26=u, W27=v, X28=q/const_recip) -> uf in W0, vf in W1. */
static void a64_emit_project_uv(a64_buf *b, rdv_pixel_jit_key key) {
    const unsigned persp_mode   = (unsigned)key.f.persp_mode;
    const bool     refine       = key.f.refine_seed != 0u;
    const bool     keep_wide    = key.f.keep_wide != 0u;
    const bool     zero_uses_uv = key.f.zero_uses_uv != 0u;
    const bool     swap_uv      = key.f.swap_uv != 0u;
    const bool     u_clamp      = key.f.u_clamp != 0u;
    const bool     v_clamp      = key.f.v_clamp != 0u;

    if (persp_mode == RDV_PJIT_PERSP_AFFINE) {
        a64n_sxtw(b, A64_X0, A64_X26);
        a64n_sxtw(b, A64_X1, A64_X27);
    } else if (persp_mode == RDV_PJIT_PERSP_CONST_Q) {
        a64_ldr_w(b, A64_X2, A64_X19, A64_CTX_OFF(const_shift));
        a64_ldr_x(b, A64_X3, A64_X19, A64_CTX_OFF(const_bias));
        a64n_sxtw(b, A64_X0, A64_X26);
        a64n_mul64(b, A64_X0, A64_X0, A64_X28);
        a64n_asr_rri64(b, A64_X4, A64_X0, 63u);
        a64n_and_rrr64(b, A64_X4, A64_X4, A64_X3);
        a64_add_rrr64(b, A64_X0, A64_X0, A64_X4);
        a64n_asrv64(b, A64_X0, A64_X0, A64_X2);

        a64n_sxtw(b, A64_X1, A64_X27);
        a64n_mul64(b, A64_X1, A64_X1, A64_X28);
        a64n_asr_rri64(b, A64_X4, A64_X1, 63u);
        a64n_and_rrr64(b, A64_X4, A64_X4, A64_X3);
        a64_add_rrr64(b, A64_X1, A64_X1, A64_X4);
        a64n_asrv64(b, A64_X1, A64_X1, A64_X2);
        if (!keep_wide) {
            a64_emit_sat_i32(b, A64_X0);
            a64_emit_sat_i32(b, A64_X1);
        }
    } else {
        /* RDV_PJIT_PERSP_VARY_Q */
        const size_t qz = a64_cbz_w(b, A64_X28, 0);
        /* W2 = shift = 38 - clz(q), W6 = q_norm = q << clz(q) */
        a64n_clz32(b, A64_X3, A64_X28);
        a64_lslv32(b, A64_X6, A64_X28, A64_X3);
        a64_lsr_rri32(b, A64_X4, A64_X6, 19u);
        a64_ldr_x(b, A64_X5, A64_X19, A64_CTX_OFF(seed_table));
        a64_ldr_w_uxtw_lsl2(b, A64_X5, A64_X5, A64_X4); /* W5 = seed */
        a64_mov_wi(b, A64_X2, 38u);
        a64_sub_rrr32(b, A64_X2, A64_X2, A64_X3);
        if (refine) {
            /* Patent Newton-Raphson refinement (bit-exact with x86-64/C):
             * recip = (((seed * ((0x8000000000000000ULL - q_norm * seed) >> 31)) + 0x40000000) >> 31) */
            a64n_mul64(b, A64_X6, A64_X6, A64_X5);
            a64n_mov_xi(b, A64_X7, UINT64_C(0x8000000000000000));
            a64_sub_rrr64(b, A64_X7, A64_X7, A64_X6);
            a64_lsr_rri64(b, A64_X7, A64_X7, 31u);
            a64n_mul64(b, A64_X5, A64_X5, A64_X7);
            a64n_mov_xi(b, A64_X7, UINT64_C(0x40000000));
            a64_add_rrr64(b, A64_X5, A64_X5, A64_X7);
            a64_lsr_rri64(b, A64_X5, A64_X5, 31u);
            a64_mov_rr32(b, A64_X5, A64_X5); /* zero-extend low 32 bits */
        }
        /* bias = (1ULL << shift) - 1 */
        a64_mov_wi(b, A64_X3, 1u);
        a64_emit(b, 0x9AC02000u | ((uint32_t)(A64_X2 & 31) << 16u) |
                    ((uint32_t)(A64_X3 & 31) << 5u) | (uint32_t)(A64_X3 & 31)); /* LSLV X3, X3, X2 */
        a64_sub_rri64(b, A64_X3, A64_X3, 1u);

        a64n_sxtw(b, A64_X0, A64_X26);
        a64n_mul64(b, A64_X0, A64_X0, A64_X5);
        a64n_asr_rri64(b, A64_X4, A64_X0, 63u);
        a64n_and_rrr64(b, A64_X4, A64_X4, A64_X3);
        a64_add_rrr64(b, A64_X0, A64_X0, A64_X4);
        a64n_asrv64(b, A64_X0, A64_X0, A64_X2);

        a64n_sxtw(b, A64_X1, A64_X27);
        a64n_mul64(b, A64_X1, A64_X1, A64_X5);
        a64n_asr_rri64(b, A64_X4, A64_X1, 63u);
        a64n_and_rrr64(b, A64_X4, A64_X4, A64_X3);
        a64_add_rrr64(b, A64_X1, A64_X1, A64_X4);
        a64n_asrv64(b, A64_X1, A64_X1, A64_X2);
        if (!keep_wide) {
            a64_emit_sat_i32(b, A64_X0);
            a64_emit_sat_i32(b, A64_X1);
        }
        const size_t q_done = a64_b_rel(b, 0);
        a64_patch_branch_pos(b, qz, b->pos);
        if (zero_uses_uv) {
            a64n_sxtw(b, A64_X0, A64_X26);
            a64n_sxtw(b, A64_X1, A64_X27);
        } else {
            a64_mov_wi(b, A64_X0, 0u);
            a64_mov_wi(b, A64_X1, 0u);
        }
        a64_patch_branch_pos(b, q_done, b->pos);
    }

    if (swap_uv) {
        a64_mov_rr64(b, A64_X2, A64_X0);
        a64_mov_rr64(b, A64_X0, A64_X1);
        a64_mov_rr64(b, A64_X1, A64_X2);
    }

    /* U wrap/clamp (16.16 -> 8.8 fixed-point, matching emit_tex_axis) */
    if (u_clamp) {
        a64n_cmp_rr64(b, A64_X0, A64_ZR);
        a64n_csel64(b, A64_X0, A64_ZR, A64_X0, A64_CC_LT);
        a64_lsr_rri64(b, A64_X0, A64_X0, 8u);
        a64_ldr_w(b, A64_X2, A64_X19, A64_CTX_OFF(u_edge));
        a64n_cmp_rr64(b, A64_X0, A64_X2);
        a64n_csel64(b, A64_X0, A64_X2, A64_X0, A64_CC_HI);
    } else {
        a64_lsr_rri32(b, A64_X0, A64_X0, 8u);
        a64_ldr_w(b, A64_X2, A64_X19, A64_CTX_OFF(umask_f));
        a64_and_rrr32(b, A64_X0, A64_X0, A64_X2);
    }
    /* V wrap/clamp (16.16 -> 8.8 fixed-point) */
    if (v_clamp) {
        a64n_cmp_rr64(b, A64_X1, A64_ZR);
        a64n_csel64(b, A64_X1, A64_ZR, A64_X1, A64_CC_LT);
        a64_lsr_rri64(b, A64_X1, A64_X1, 8u);
        a64_ldr_w(b, A64_X2, A64_X19, A64_CTX_OFF(v_edge));
        a64n_cmp_rr64(b, A64_X1, A64_X2);
        a64n_csel64(b, A64_X1, A64_X2, A64_X1, A64_CC_HI);
    } else {
        a64_lsr_rri32(b, A64_X1, A64_X1, 8u);
        a64_ldr_w(b, A64_X2, A64_X19, A64_CTX_OFF(vmask_f));
        a64_and_rrr32(b, A64_X1, A64_X1, A64_X2);
    }
}

/* Unpack 1 or 2 16-bit packed texels in Vreg.8H -> [B,G,R,A] u16 using V26..V31.
 * Uses V6, V7 as scratch. */
static void a64_emit_unpack_tex(a64_buf *b, int vdst, unsigned src_fmt,
                                bool src_nopad, bool src_bgr, bool set_alpha255) {
    if (src_fmt == 4u) {
        /* RGB565: V26=shifts, V27=mask, V28=scale, V29=bias */
        a64n_mul_8h(b, vdst, vdst, 26);
        a64n_and_v(b, vdst, vdst, 27);
        if (src_nopad) {
            a64n_ushr_8h(b, vdst, vdst, 8u);
        } else {
            a64n_ushr_8h(b, 6, vdst, 10u);
            a64n_mul_8h(b, 6, 6, 28);
            a64n_add_8h(b, 6, 6, 29);
            a64n_ushr_8h(b, vdst, 6, 7u);
        }
        if (src_bgr) {
            /* Swap lane 0<->2 and lane 4<->6 */
            a64n_mov_v(b, 6, vdst);
            a64n_ins_h_h(b, vdst, 0u, 6, 2u);
            a64n_ins_h_h(b, vdst, 2u, 6, 0u);
            a64n_ins_h_h(b, vdst, 4u, 6, 6u);
            a64n_ins_h_h(b, vdst, 6u, 6, 4u);
        }
        if (set_alpha255)
            a64n_orr_v(b, vdst, vdst, 19);
    } else if (src_fmt == 5u) {
        /* ARGB4444: V26=shifts, V27=scale(17) */
        a64n_mul_8h(b, vdst, vdst, 26);
        a64n_ushr_8h(b, vdst, vdst, 12u);
        if (src_nopad) {
            a64n_shl_8h(b, vdst, vdst, 4u);
        } else {
            a64n_mul_8h(b, vdst, vdst, 27);
        }
        if (src_bgr) {
            a64n_mov_v(b, 6, vdst);
            a64n_ins_h_h(b, vdst, 0u, 6, 2u);
            a64n_ins_h_h(b, vdst, 2u, 6, 0u);
            a64n_ins_h_h(b, vdst, 4u, 6, 6u);
            a64n_ins_h_h(b, vdst, 6u, 6, 4u);
        }
    } else if (src_fmt == 6u) {
        /* ARGB1555: V26=shifts, V27=mask, V28=scale, V29=bias, V30=amask, V31=ascale */
        a64n_and_v(b, 7, vdst, 30);
        a64n_ushr_8h(b, 7, 7, 15u);
        a64n_mul_8h(b, 7, 7, 31);
        a64n_mul_8h(b, vdst, vdst, 26);
        a64n_and_v(b, vdst, vdst, 27);
        if (src_nopad) {
            a64n_ushr_8h(b, vdst, vdst, 8u);
        } else {
            a64n_ushr_8h(b, 6, vdst, 11u);
            a64n_mul_8h(b, 6, 6, 28);
            a64n_add_8h(b, 6, 6, 29);
            a64n_ushr_8h(b, vdst, 6, 6u);
        }
        a64n_orr_v(b, vdst, vdst, 7);
        if (src_bgr) {
            a64n_mov_v(b, 6, vdst);
            a64n_ins_h_h(b, vdst, 0u, 6, 2u);
            a64n_ins_h_h(b, vdst, 2u, 6, 0u);
            a64n_ins_h_h(b, vdst, 4u, 6, 6u);
            a64n_ins_h_h(b, vdst, 6u, 6, 4u);
        }
    }
}

/* Bilinear filter on V0={t00, t10} and V1={t01, t11}, weights fu in W4, fv in W5 -> V0. */
static void a64_emit_bilinear_regs(a64_buf *b) {
    /* V2 = fu, V3 = 256 - fu */
    a64n_dup_8h_w(b, 2, A64_X4);
    a64n_sub_8h(b, 3, 18, 2);
    /* Horizontal pair 0: t00*(256-fu) + t10*fu in V4; pair 1: t01*(256-fu) + t11*fu in V5 */
    a64n_ext_8(b, 6, 0, 0);   /* V6 lo = t10 */
    a64n_mul_8h(b, 4, 0, 3);  /* V4 lo = t00 * (256-fu) */
    a64n_mla_8h(b, 4, 6, 2);  /* V4 lo += t10 * fu */
    a64n_add_8h(b, 4, 4, 16); /* +128 */
    a64n_ushr_8h(b, 4, 4, 8u);

    a64n_ext_8(b, 6, 1, 1);   /* V6 lo = t11 */
    a64n_mul_8h(b, 5, 1, 3);  /* V5 lo = t01 * (256-fu) */
    a64n_mla_8h(b, 5, 6, 2);  /* V5 lo += t11 * fu */
    a64n_add_8h(b, 5, 5, 16); /* +128 */
    a64n_ushr_8h(b, 5, 5, 8u);

    /* Vertical: V4*(256-fv) + V5*fv -> V0 */
    a64n_dup_8h_w(b, 2, A64_X5);
    a64n_sub_8h(b, 3, 18, 2);
    a64n_mul_8h(b, 0, 4, 3);
    a64n_mla_8h(b, 0, 5, 2);
    a64n_add_8h(b, 0, 0, 16);
    a64n_ushr_8h(b, 0, 0, 8u);
}

/* Normalized (a * b + 128) / 255 -> Vd (exact for 0..255). Uses V6 as scratch. */
static void a64_emit_norm_mul_8h(a64_buf *b, int vd, int va, int vb) {
    a64n_mul_8h(b, vd, va, vb);
    a64n_add_8h(b, vd, vd, 16);
    a64n_ushr_8h(b, 6, vd, 8u);
    a64n_add_8h(b, vd, vd, 6);
    a64n_ushr_8h(b, vd, vd, 8u);
}

/* Load 16-bit BE texel at [X23 + Xaddr] -> Wout (host endian). */
static void a64_emit_load_be16_idx(a64_buf *b, int wout, int xaddr) {
    a64n_ldrh_x(b, wout, A64_X23, xaddr);
    a64_rev16_32(b, wout, wout);
}

/* Sample 1 texture pixel (uf in W0, vf in W1) -> V0 = [B,G,R,A]. */
static void a64_emit_sample_texture(a64_buf *b, rdv_pixel_jit_key key,
                                    bool need_alpha, size_t *out_chroma_skip) {
    const unsigned src_fmt    = (unsigned)key.f.src_fmt;
    const bool     src_filter = key.f.src_filter != 0u;
    const bool     src_nopad  = key.f.src_nopad != 0u;
    const bool     src_bgr    = key.f.src_bgr != 0u;
    const bool     u_clamp    = key.f.u_clamp != 0u;
    const bool     v_clamp    = key.f.v_clamp != 0u;
    const bool     chroma_en  = key.f.chroma_en != 0u;
    const bool     chroma_mag = key.f.chroma_magenta != 0u;
    const bool     indexed4   = (src_fmt == 8u);

    if (!src_filter) {
        /* Point sample (uf, vf are 8.8 fixed-point) */
        a64_lsr_rri32(b, A64_X0, A64_X0, 8u);
        a64_lsr_rri32(b, A64_X1, A64_X1, 8u);
        a64_ldr_w(b, A64_X2, A64_X19, A64_CTX_OFF(src_stride));
        a64_mul32(b, A64_X1, A64_X1, A64_X2);
        if (indexed4) {
            a64_lsr_rri32(b, A64_X2, A64_X0, 1u);
            a64_add_rrr32(b, A64_X1, A64_X1, A64_X2);
            a64n_ldrb_x(b, A64_X2, A64_X23, A64_X1);
            a64n_tst_ri32(b, A64_X0, 1u);
            a64_lsr_rri32(b, A64_X3, A64_X2, 4u);
            a64_and_rri32(b, A64_X2, A64_X2, 15u);
            a64_csel32(b, A64_X2, A64_X2, A64_X3, A64_CC_NE);
            a64_ldr_x(b, A64_X3, A64_X19, A64_CTX_OFF(pal64));
            a64n_ldr_d_idx3(b, 0, A64_X3, A64_X2);
        } else {
            a64_lsl_rri32(b, A64_X0, A64_X0, 1u);
            a64_add_rrr32(b, A64_X1, A64_X1, A64_X0);
            a64_emit_load_be16_idx(b, A64_X2, A64_X1);
            if (chroma_en) {
                a64_lsl_rri32(b, A64_X3, A64_X2, 16u);
                a64_orr_rrr32(b, A64_X3, A64_X3, A64_X2);
                a64_ldr_w(b, A64_X4, A64_X19, A64_CTX_OFF(chroma_val));
                a64_eor_rrr32(b, A64_X3, A64_X3, A64_X4);
                a64_ldr_w(b, A64_X4, A64_X19, A64_CTX_OFF(chroma_mask));
                a64_and_rrr32(b, A64_X3, A64_X3, A64_X4);
                if (out_chroma_skip && key.f.alpha_test_en && !chroma_mag) {
                    *out_chroma_skip = a64_cbz_w(b, A64_X3, 0);
                    a64n_dup_8h_w(b, 0, A64_X2);
                    a64_emit_unpack_tex(b, 0, src_fmt, src_nopad, src_bgr,
                                        src_fmt == 4u && need_alpha);
                } else {
                    const size_t no_match = a64_cbnz_w(b, A64_X3, 0);
                    if (chroma_mag)
                        a64n_ldr_q(b, 0, A64_X20, A64_CONST_OFF(chroma_magenta16));
                    else
                        a64n_zero_v(b, 0);
                    const size_t done_c = a64_b_rel(b, 0);
                    a64_patch_branch_pos(b, no_match, b->pos);
                    a64n_dup_8h_w(b, 0, A64_X2);
                    a64_emit_unpack_tex(b, 0, src_fmt, src_nopad, src_bgr,
                                        src_fmt == 4u && need_alpha);
                    a64_patch_branch_pos(b, done_c, b->pos);
                }
            } else {
                a64n_dup_8h_w(b, 0, A64_X2);
                a64_emit_unpack_tex(b, 0, src_fmt, src_nopad, src_bgr,
                                    src_fmt == 4u && need_alpha);
            }
        }
        return;
    }

    /* Bilinear sample (uf, vf are 8.8): fu (W4), fv (W5), u0/u1 (W0/W2), v0/v1 (W1/W3) */
    a64_and_rri32(b, A64_X4, A64_X0, 0xffu);
    a64_and_rri32(b, A64_X5, A64_X1, 0xffu);
    a64_lsr_rri32(b, A64_X0, A64_X0, 8u);
    a64_lsr_rri32(b, A64_X1, A64_X1, 8u);

    a64_ldr_w(b, A64_X6, A64_X19, A64_CTX_OFF(umask));
    a64_add_rri32(b, A64_X2, A64_X0, 1u);
    if (u_clamp) {
        a64_cmp_rr32(b, A64_X2, A64_X6);
        a64_csel32(b, A64_X2, A64_X6, A64_X2, A64_CC_HI);
    } else {
        a64_and_rrr32(b, A64_X2, A64_X2, A64_X6);
    }

    a64_ldr_w(b, A64_X6, A64_X19, A64_CTX_OFF(vmask));
    a64_add_rri32(b, A64_X3, A64_X1, 1u);
    if (v_clamp) {
        a64_cmp_rr32(b, A64_X3, A64_X6);
        a64_csel32(b, A64_X3, A64_X6, A64_X3, A64_CC_HI);
    } else {
        a64_and_rrr32(b, A64_X3, A64_X3, A64_X6);
    }

    a64_ldr_w(b, A64_X6, A64_X19, A64_CTX_OFF(src_stride));
    a64_mul32(b, A64_X1, A64_X1, A64_X6); /* row0_off */
    a64_mul32(b, A64_X3, A64_X3, A64_X6); /* row1_off */

    if (indexed4) {
        a64_ldr_x(b, A64_X8, A64_X19, A64_CTX_OFF(pal64));
        /* Load 4 palette entries into V0={t00,t10}, V1={t01,t11} */
        const int row_regs[2] = {A64_X1, A64_X3};
        const int col_regs[2] = {A64_X0, A64_X2};
        for (unsigned r = 0u; r < 2u; ++r) {
            for (unsigned c = 0u; c < 2u; ++c) {
                a64_lsr_rri32(b, A64_X6, col_regs[c], 1u);
                a64_add_rrr32(b, A64_X6, row_regs[r], A64_X6);
                a64n_ldrb_x(b, A64_X6, A64_X23, A64_X6);
                a64n_tst_ri32(b, col_regs[c], 1u);
                a64_lsr_rri32(b, A64_X7, A64_X6, 4u);
                a64_and_rri32(b, A64_X6, A64_X6, 15u);
                a64_csel32(b, A64_X6, A64_X6, A64_X7, A64_CC_NE);
                a64n_ldr_d_idx3(b, c == 0u ? (int)r : 6, A64_X8, A64_X6);
            }
            a64n_zip1_2d(b, (int)r, (int)r, 6);
        }
        a64_emit_bilinear_regs(b);
    } else {
        a64_lsl_rri32(b, A64_X0, A64_X0, 1u);
        a64_lsl_rri32(b, A64_X2, A64_X2, 1u);

        /* Row 0: t00 -> W6, t10 -> W7 */
        a64_add_rrr32(b, A64_X8, A64_X1, A64_X0);
        a64_emit_load_be16_idx(b, A64_X6, A64_X8);
        a64_add_rrr32(b, A64_X8, A64_X1, A64_X2);
        a64_emit_load_be16_idx(b, A64_X7, A64_X8);
        a64n_dup_8h_w(b, 0, A64_X6);
        a64n_dup_8h_w(b, 6, A64_X7);
        a64n_zip1_2d(b, 0, 0, 6);
        if (chroma_en) {
            a64_lsl_rri32(b, A64_X8, A64_X7, 16u);
            a64_orr_rrr32(b, A64_X8, A64_X8, A64_X6);
            a64_str_w(b, A64_X8, A64_X19, A64_CTX_OFF(tmp_u0));
        }

        /* Row 1: t01 -> W6, t11 -> W7 */
        a64_add_rrr32(b, A64_X8, A64_X3, A64_X0);
        a64_emit_load_be16_idx(b, A64_X6, A64_X8);
        a64_add_rrr32(b, A64_X8, A64_X3, A64_X2);
        a64_emit_load_be16_idx(b, A64_X7, A64_X8);
        a64n_dup_8h_w(b, 1, A64_X6);
        a64n_dup_8h_w(b, 6, A64_X7);
        a64n_zip1_2d(b, 1, 1, 6);
        if (chroma_en) {
            a64_lsl_rri32(b, A64_X8, A64_X7, 16u);
            a64_orr_rrr32(b, A64_X8, A64_X8, A64_X6);
            a64_str_w(b, A64_X8, A64_X19, A64_CTX_OFF(tmp_v0));
        }

        const bool unpack_a255 = (src_fmt == 4u) && (need_alpha || chroma_en);
        a64_emit_unpack_tex(b, 0, src_fmt, src_nopad, src_bgr, unpack_a255);
        a64_emit_unpack_tex(b, 1, src_fmt, src_nopad, src_bgr, unpack_a255);

        if (chroma_en) {
            if (chroma_mag)
                a64n_ldr_q(b, 7, A64_X20, A64_CONST_OFF(chroma_magenta16));
            else
                a64n_zero_v(b, 7);
            const uint32_t pair_offs[2] = {A64_CTX_OFF(tmp_u0), A64_CTX_OFF(tmp_v0)};
            for (unsigned p = 0u; p < 2u; ++p) {
                a64_ldr_w(b, A64_X8, A64_X19, pair_offs[p]);
                for (unsigned h = 0u; h < 2u; ++h) {
                    if (h == 1u)
                        a64_lsr_rri32(b, A64_X6, A64_X8, 16u);
                    else
                        a64_and_rri32(b, A64_X6, A64_X8, 0xffffu);
                    a64_lsl_rri32(b, A64_X7, A64_X6, 16u);
                    a64_orr_rrr32(b, A64_X6, A64_X6, A64_X7);
                    a64_ldr_w(b, A64_X7, A64_X19, A64_CTX_OFF(chroma_val));
                    a64_eor_rrr32(b, A64_X6, A64_X6, A64_X7);
                    a64_ldr_w(b, A64_X7, A64_X19, A64_CTX_OFF(chroma_mask));
                    a64_and_rrr32(b, A64_X6, A64_X6, A64_X7);
                    const size_t no_tap = a64_cbnz_w(b, A64_X6, 0);
                    if (h == 0u) {
                        a64n_zip2_2d(b, 6, (int)p, (int)p);
                        a64n_zip1_2d(b, (int)p, 7, 6);
                    } else {
                        a64n_zip1_2d(b, (int)p, (int)p, 7);
                    }
                    a64_patch_branch_pos(b, no_tap, b->pos);
                }
            }
        }
        a64_emit_bilinear_regs(b);
    }
}

/* Compile a complete AArch64 NEON span kernel for `key`. */
static bool compile_pixel_kernel_a64(a64_buf *b, rdv_pixel_jit_key key) {
    const unsigned dst_fmt       = (unsigned)key.f.dst_fmt;
    const unsigned src_func      = (unsigned)key.f.src_func;
    const unsigned src_fmt       = (unsigned)key.f.src_fmt;
    const unsigned persp_mode    = (unsigned)key.f.persp_mode;
    const unsigned zmode         = (unsigned)key.f.zmode;
    const bool     zwrite        = key.f.zwrite != 0u;
    const bool     z_scissor_en  = key.f.z_scissor_en != 0u;
    const bool     use_z         = (zmode != 0u) || zwrite;
    const bool     alpha_test_en = key.f.alpha_test_en != 0u;
    const unsigned blend_mode    = (unsigned)key.f.blend_mode;
    const bool     read_dst      = key.f.read_dst != 0u;
    const bool     fog_en        = key.f.fog_en != 0u;
    const bool     fog_q8        = key.f.fog_q8 != 0u;
    const bool     mod_q8        = key.f.mod_q8 != 0u;
    const bool     dither_en     = key.f.dither_en != 0u;
    const bool     iter_color    = key.f.iter_color != 0u;
    const bool     iter_f        = key.f.iter_f != 0u;
    const bool     spec_en       = key.f.spec_en != 0u;
    const bool     iter_s        = key.f.iter_s != 0u;
    const bool     dst_nopad     = key.f.dst_nopad != 0u;
    const bool     dst_bgr       = key.f.dst_bgr != 0u;
    const bool     x_neg         = key.f.x_neg != 0u;
    const bool     indexed4      = (src_fmt == 8u);
    const bool     defer_zwrite  = zwrite && alpha_test_en;
    const bool     need_alpha    = alpha_test_en ||
                                   blend_mode == RDV_PJIT_BLEND_SRC_ALPHA ||
                                   blend_mode == RDV_PJIT_BLEND_PREMUL ||
                                   blend_mode == RDV_PJIT_BLEND_ALPHA_ADD ||
                                   dst_fmt == 12u;
    const uint32_t bpp           = (dst_fmt == 12u) ? 4u : 2u;

    if (dst_fmt != 4u && dst_fmt != 12u)
        return false;

    /* ---- AAPCS64 Prologue (96-byte 16B-aligned frame, zero V8..V15 use, zero X18 use) ---- */
    a64_sub_rri64(b, A64_SP, A64_SP, 96u);
    a64_stp_x(b, A64_X29, A64_X30, A64_SP, 0);
    a64_stp_x(b, A64_X19, A64_X20, A64_SP, 16);
    a64_stp_x(b, A64_X21, A64_X22, A64_SP, 32);
    a64_stp_x(b, A64_X23, A64_X24, A64_SP, 48);
    a64_stp_x(b, A64_X25, A64_X26, A64_SP, 64);
    a64_stp_x(b, A64_X27, A64_X28, A64_SP, 80);

    a64_mov_rr64(b, A64_X19, A64_X0);
    a64n_mov_xi(b, A64_X20, (uintptr_t)&g_consts);
    a64_ldr_x(b, A64_X21, A64_X19, A64_CTX_OFF(dst_ptr));
    if (use_z)
        a64_ldr_x(b, A64_X22, A64_X19, A64_CTX_OFF(z_ptr));
    if (src_func != 0u)
        a64_ldr_x(b, A64_X23, A64_X19, A64_CTX_OFF(tex_base));
    a64_ldr_w(b, A64_X24, A64_X19, A64_CTX_OFF(count));
    a64_mov_wi(b, A64_X9, 0u); /* dirty_flags = 0 */

    const size_t zero_count_exit = a64_cbz_w(b, A64_X24, 0);

    if (use_z || z_scissor_en) {
        a64_ldr_w(b, A64_X25, A64_X19, A64_CTX_OFF(z));
        a64_ldr_w(b, A64_X12, A64_X19, A64_CTX_OFF(dz));
    }
    if (src_func != 0u) {
        a64_ldr_w(b, A64_X26, A64_X19, A64_CTX_OFF(u));
        a64_ldr_w(b, A64_X27, A64_X19, A64_CTX_OFF(v));
        a64_ldr_w(b, A64_X13, A64_X19, A64_CTX_OFF(du));
        a64_ldr_w(b, A64_X14, A64_X19, A64_CTX_OFF(dv));
        if (persp_mode == RDV_PJIT_PERSP_VARY_Q) {
            a64_ldr_w(b, A64_X28, A64_X19, A64_CTX_OFF(q));
            a64_ldr_w(b, A64_X15, A64_X19, A64_CTX_OFF(dq));
        } else if (persp_mode == RDV_PJIT_PERSP_CONST_Q) {
            a64_ldr_w(b, A64_X28, A64_X19, A64_CTX_OFF(const_recip));
            a64n_sxtw(b, A64_X28, A64_X28);
        }
    }
    if (fog_en && iter_f)
        a64_ldr_w(b, A64_X10, A64_X19, A64_CTX_OFF(cf));
    if (dither_en && dst_fmt == 4u)
        a64_ldr_w(b, A64_X11, A64_X19, A64_CTX_OFF(dith_init));

    /* Preload NEON constants (V16..V31) ONCE per span */
    a64n_ldr_q(b, 16, A64_X20, A64_CONST_OFF(c128));
    a64n_ldr_q(b, 17, A64_X20, A64_CONST_OFF(c255));
    a64n_ldr_q(b, 18, A64_X20, A64_CONST_OFF(c256));
    a64n_ldr_q(b, 19, A64_X20, A64_CONST_OFF(alpha255));
    if (iter_color && (src_func == 0u || src_func == 3u)) {
        a64n_ldr_q(b, 20, A64_X19, A64_CTX_OFF(c_init));
        a64n_ldr_q(b, 21, A64_X19, A64_CTX_OFF(c_step));
    } else if (src_func == 0u || src_func == 3u) {
        a64n_ldr_q(b, 20, A64_X19, A64_CTX_OFF(base_color16));
    }
    if (fog_en)
        a64n_ldr_q(b, 22, A64_X19, A64_CTX_OFF(fog_color16));
    if (spec_en) {
        if (iter_s) {
            a64n_ldr_q(b, 23, A64_X19, A64_CTX_OFF(s_init));
            a64n_ldr_q(b, 24, A64_X19, A64_CTX_OFF(s_step));
        } else {
            a64n_ldr_q(b, 23, A64_X19, A64_CTX_OFF(spec_color16));
        }
    }
    if (blend_mode != RDV_PJIT_BLEND_NONE && !read_dst)
        a64n_ldr_q(b, 25, A64_X19, A64_CTX_OFF(const_dst16));

    /* Preload format-specific unpack constants into V26..V31 */
    if (src_func != 0u && !indexed4) {
        if (src_fmt == 4u) {
            a64n_ldr_q(b, 26, A64_X20, A64_CONST_OFF(rgb565_shifts));
            a64n_ldr_q(b, 27, A64_X20, A64_CONST_OFF(rgb565_mask));
            a64n_ldr_q(b, 28, A64_X20, A64_CONST_OFF(rgb565_scale));
            a64n_ldr_q(b, 29, A64_X20, A64_CONST_OFF(rgb565_bias));
        } else if (src_fmt == 5u) {
            a64n_ldr_q(b, 26, A64_X20, A64_CONST_OFF(argb4444_shifts));
            a64n_ldr_q(b, 27, A64_X20, A64_CONST_OFF(argb4444_scale));
        } else if (src_fmt == 6u) {
            a64n_ldr_q(b, 26, A64_X20, A64_CONST_OFF(argb1555_shifts));
            a64n_ldr_q(b, 27, A64_X20, A64_CONST_OFF(argb1555_mask));
            a64n_ldr_q(b, 28, A64_X20, A64_CONST_OFF(argb1555_scale));
            a64n_ldr_q(b, 29, A64_X20, A64_CONST_OFF(argb1555_bias));
            a64n_ldr_q(b, 30, A64_X20, A64_CONST_OFF(argb1555_amask));
            a64n_ldr_q(b, 31, A64_X20, A64_CONST_OFF(argb1555_ascale));
        }
    }

    /* ---- Main Pixel Loop ---- */
    const size_t loop_top = b->pos;
    size_t skip_patches[6];
    unsigned skip_n = 0u;

    /* 1. Depth Scissor & Early Z-Test */
    if (z_scissor_en) {
        a64n_tst_ri32(b, A64_X25, 0xf8000000u);
        skip_patches[skip_n++] = a64_b_cond(b, A64_CC_NE, 0);
    }
    if (zmode != 0u) {
        a64_lsr_rri32(b, A64_X0, A64_X25, 11u);
        a64_and_rri32(b, A64_X0, A64_X0, 0xffffu); /* new_z in W0 */
        a64n_ldrh_u(b, A64_X1, A64_X22, 0u);
        a64_rev16_32(b, A64_X1, A64_X1);           /* old_z in W1 */
        if (zmode == 8u) {
            /* RDV_Z_LEQUAL_PLUS_ONE: pass if new_z <= old_z + 1 */
            a64_add_rri32(b, A64_X1, A64_X1, 1u);
            a64_cmp_rr32(b, A64_X0, A64_X1);
            skip_patches[skip_n++] = a64_b_cond(b, A64_CC_HI, 0);
        } else {
            static const int z_fail_cc[7] = {
                A64_CC_NE, A64_CC_CS, A64_CC_NE, A64_CC_HI,
                A64_CC_LS, A64_CC_EQ, A64_CC_CC
            };
            a64_cmp_rr32(b, A64_X0, A64_X1);
            skip_patches[skip_n++] = a64_b_cond(b, z_fail_cc[zmode], 0);
        }
        if (zwrite && !defer_zwrite) {
            a64_rev16_32(b, A64_X2, A64_X0);
            a64n_strh_u(b, A64_X2, A64_X22, 0u);
            a64n_orr_rri32(b, A64_X9, A64_X9, 2u);
        }
    } else if (zwrite && !defer_zwrite) {
        a64_lsr_rri32(b, A64_X0, A64_X25, 11u);
        a64_rev16_32(b, A64_X2, A64_X0);
        a64n_strh_u(b, A64_X2, A64_X22, 0u);
        a64n_orr_rri32(b, A64_X9, A64_X9, 2u);
    }

    /* 2. Texture Sample & Gouraud / Modulation -> V0 = [B,G,R,A] */
    if (src_func == 0u) {
        if (iter_color) {
            a64n_sshr_4s_16(b, 0, 20);
            a64n_sqxtun_4h(b, 0, 0);
            a64n_umin_8h(b, 0, 0, 17);
        } else {
            a64n_mov_v(b, 0, 20);
        }
    } else {
        a64_emit_project_uv(b, key);
        size_t chroma_skip = 0u;
        a64_emit_sample_texture(b, key, need_alpha, &chroma_skip);
        if (chroma_skip)
            skip_patches[skip_n++] = chroma_skip;

        if (src_func == 3u) {
            if (iter_color) {
                a64n_sshr_4s_16(b, 1, 20);
                a64n_sqxtun_4h(b, 1, 1);
                a64n_umin_8h(b, 1, 1, 17);
            } else {
                a64n_mov_v(b, 1, 20);
            }
            if (mod_q8) {
                /* V1000 Q8 rounded modulate via single-instruction SQRDMULH! */
                a64n_shl_8h(b, 0, 0, 7u);
                a64n_sqrdmulh_8h(b, 0, 0, 1);
            } else {
                a64_emit_norm_mul_8h(b, 0, 0, 1);
            }
        }
    }

    /* 3. Alpha Test */
    if (alpha_test_en) {
        a64n_umov_w_h(b, A64_X0, 0, 3u);
        a64_ldr_w(b, A64_X1, A64_X19, A64_CTX_OFF(alpha_thres));
        a64_cmp_rr32(b, A64_X0, A64_X1);
        skip_patches[skip_n++] = a64_b_cond(b, A64_CC_LS, 0);
    }

    /* Deferred Z-write (only after both Z-test and Alpha-test pass) */
    if (defer_zwrite) {
        a64_lsr_rri32(b, A64_X0, A64_X25, 11u);
        a64_rev16_32(b, A64_X2, A64_X0);
        a64n_strh_u(b, A64_X2, A64_X22, 0u);
        a64n_orr_rri32(b, A64_X9, A64_X9, 2u);
    }

    /* 4. Specular Add (Rev B §4.1: strictly after alpha test, before fog; preserves alpha) */
    if (spec_en) {
        if (iter_s) {
            a64n_sshr_4s_16(b, 1, 23);
            a64n_sqxtun_4h(b, 1, 1);
            a64n_umin_8h(b, 1, 1, 17);
        } else {
            a64n_mov_v(b, 1, 23);
        }
        a64n_ins_h_w(b, 1, 3u, A64_ZR); /* zero alpha lane so alpha is preserved */
        a64n_uqadd_8h(b, 0, 0, 1);
        a64n_umin_8h(b, 0, 0, 17);
    }

    /* 5. Distance Fog (preserves alpha lane 3!) */
    if (fog_en) {
        if (iter_f) {
            a64_asr_rri32(b, A64_X0, A64_X10, 16u);
            a64_cmp_ri32(b, A64_X0, 0u);
            a64_csel32(b, A64_X0, A64_ZR, A64_X0, A64_CC_LT);
            a64_cmp_ri32(b, A64_X0, 255u);
            a64_mov_wi(b, A64_X1, 255u);
            a64_csel32(b, A64_X0, A64_X1, A64_X0, A64_CC_GT);
        } else {
            a64_ldr_w(b, A64_X0, A64_X19, A64_CTX_OFF(const_fog));
        }
        a64n_dup_8h_w(b, 1, A64_X0); /* V1 = f */
        if (fog_q8) {
            a64n_sub_8h(b, 2, 18, 1); /* 256 - f */
            a64n_mul_8h(b, 3, 0, 1);
            a64n_mla_8h(b, 3, 22, 2);
            a64n_add_8h(b, 3, 3, 16);
            a64n_ushr_8h(b, 3, 3, 8u);
        } else {
            a64n_sub_8h(b, 2, 17, 1); /* 255 - f */
            a64n_mul_8h(b, 3, 0, 1);
            a64n_mla_8h(b, 3, 22, 2);
            a64n_add_8h(b, 3, 3, 16);
            a64n_ushr_8h(b, 6, 3, 8u);
            a64n_add_8h(b, 3, 3, 6);
            a64n_ushr_8h(b, 3, 3, 8u);
        }
        a64n_ins_h_h(b, 3, 3u, 0, 3u); /* preserve original alpha */
        a64n_mov_v(b, 0, 3);
    }

    /* 6. Destination Read & Alpha Blend */
    if (blend_mode != RDV_PJIT_BLEND_NONE) {
        if (read_dst) {
            if (dst_fmt == 12u) {
                a64n_ldr_s(b, 1, A64_X21, 0u);
                a64n_ldr_q(b, 6, A64_X20,
                           dst_bgr ? A64_CONST_OFF(abgr8888_be_unp)
                                   : A64_CONST_OFF(argb8888_be_unp));
                a64n_tbl_16b(b, 1, 1, 6);
            } else {
                a64n_ldrh_u(b, A64_X0, A64_X21, 0u);
                a64_rev16_32(b, A64_X0, A64_X0);
                a64n_dup_8h_w(b, 1, A64_X0);
                /* Unpack RGB565 destination into V1 (load RGB565 consts into V2..V5) */
                a64n_ldr_q(b, 2, A64_X20, A64_CONST_OFF(rgb565_shifts));
                a64n_ldr_q(b, 3, A64_X20, A64_CONST_OFF(rgb565_mask));
                a64n_mul_8h(b, 1, 1, 2);
                a64n_and_v(b, 1, 1, 3);
                if (dst_nopad) {
                    a64n_ushr_8h(b, 1, 1, 8u);
                } else {
                    a64n_ldr_q(b, 4, A64_X20, A64_CONST_OFF(rgb565_scale));
                    a64n_ldr_q(b, 5, A64_X20, A64_CONST_OFF(rgb565_bias));
                    a64n_ushr_8h(b, 6, 1, 10u);
                    a64n_mul_8h(b, 6, 6, 4);
                    a64n_add_8h(b, 6, 6, 5);
                    a64n_ushr_8h(b, 1, 6, 7u);
                }
                if (dst_bgr) {
                    a64n_mov_v(b, 6, 1);
                    a64n_ins_h_h(b, 1, 0u, 6, 2u);
                    a64n_ins_h_h(b, 1, 2u, 6, 0u);
                }
                a64n_orr_v(b, 1, 1, 19);
            }
        } else {
            a64n_mov_v(b, 1, 25);
        }

        if (blend_mode == RDV_PJIT_BLEND_SRC_ALPHA) {
            a64n_dup_8h_lane(b, 2, 0, 3u); /* V2 = src_a */
            a64n_sub_8h(b, 3, 17, 2);      /* V3 = 255 - src_a */
            a64n_mul_8h(b, 0, 0, 2);
            a64n_mla_8h(b, 0, 1, 3);
            a64n_add_8h(b, 0, 0, 16);
            a64n_ushr_8h(b, 6, 0, 8u);
            a64n_add_8h(b, 0, 0, 6);
            a64n_ushr_8h(b, 0, 0, 8u);
        } else if (blend_mode == RDV_PJIT_BLEND_ALPHA_ADD) {
            a64n_dup_8h_lane(b, 2, 0, 3u);
            a64_emit_norm_mul_8h(b, 0, 0, 2);
            a64n_add_8h(b, 0, 0, 1);
            a64n_umin_8h(b, 0, 0, 17);
        } else if (blend_mode == RDV_PJIT_BLEND_PREMUL) {
            a64n_dup_8h_lane(b, 2, 0, 3u);
            a64n_sub_8h(b, 3, 17, 2);
            a64_emit_norm_mul_8h(b, 1, 1, 3);
            a64n_uqadd_8h(b, 0, 0, 1);
            a64n_umin_8h(b, 0, 0, 17);
        } else if (blend_mode == RDV_PJIT_BLEND_ADDITIVE ||
                   blend_mode == RDV_PJIT_BLEND_ADD_OPAQUE) {
            a64n_uqadd_8h(b, 0, 0, 1);
            a64n_umin_8h(b, 0, 0, 17);
        } else if (blend_mode == RDV_PJIT_BLEND_MUL_DST) {
            a64_emit_norm_mul_8h(b, 0, 0, 1);
        } else if (blend_mode == RDV_PJIT_BLEND_MUL_2X) {
            /* 0x66: min(255, normalized(2 * src * dst)) via saturating uqadd */
            a64n_mul_8h(b, 0, 0, 1);
            a64n_uqadd_8h(b, 0, 0, 0);
            a64n_uqadd_8h(b, 0, 0, 16);
            a64n_ushr_8h(b, 6, 0, 8u);
            a64n_uqadd_8h(b, 0, 0, 6);
            a64n_ushr_8h(b, 0, 0, 8u);
        }
    }

    /* 7. Dither, Pack & Big-Endian Destination Store */
    if (dst_fmt == 4u) {
        if (dither_en) {
            a64_add_rri64(b, A64_X0, A64_X19, A64_CTX_OFF(dither_vec));
            a64n_ldr_d_idx3(b, 1, A64_X0, A64_X11);
            a64n_add_8h(b, 0, 0, 1);
            a64n_umin_8h(b, 0, 0, 17);
        }
        a64n_umov_w_h(b, A64_X0, 0, dst_bgr ? 2u : 0u); /* B */
        a64n_umov_w_h(b, A64_X1, 0, 1u);                /* G */
        a64n_umov_w_h(b, A64_X2, 0, dst_bgr ? 0u : 2u); /* R */
        a64_lsr_rri32(b, A64_X0, A64_X0, 3u);
        a64_lsr_rri32(b, A64_X1, A64_X1, 2u);
        a64_lsl_rri32(b, A64_X1, A64_X1, 5u);
        a64_orr_rrr32(b, A64_X0, A64_X0, A64_X1);
        a64_lsr_rri32(b, A64_X2, A64_X2, 3u);
        a64_lsl_rri32(b, A64_X2, A64_X2, 11u);
        a64_orr_rrr32(b, A64_X0, A64_X0, A64_X2);
        a64_rev16_32(b, A64_X0, A64_X0);
        a64n_strh_u(b, A64_X0, A64_X21, 0u);
    } else {
        /* ARGB8888 / ABGR8888 big-endian pack in 2 instructions via TBL! */
        a64n_ldr_q(b, 6, A64_X20,
                   dst_bgr ? A64_CONST_OFF(abgr8888_be_shuf)
                           : A64_CONST_OFF(argb8888_be_shuf));
        a64n_tbl_16b(b, 0, 0, 6);
        a64n_str_s(b, 0, A64_X21, 0u);
    }
    a64n_orr_rri32(b, A64_X9, A64_X9, 5u); /* any_hit | any_dst_write */

    /* ---- Skip Target & Parameter Stepping ---- */
    for (unsigned i = 0u; i < skip_n; ++i)
        a64_patch_branch_pos(b, skip_patches[i], b->pos);

    if (x_neg)
        a64_sub_rri64(b, A64_X21, A64_X21, bpp);
    else
        a64_add_rri64(b, A64_X21, A64_X21, bpp);

    if (use_z) {
        if (x_neg)
            a64_sub_rri64(b, A64_X22, A64_X22, 2u);
        else
            a64_add_rri64(b, A64_X22, A64_X22, 2u);
    }
    if (use_z || z_scissor_en)
        a64_add_rrr32(b, A64_X25, A64_X25, A64_X12);
    if (src_func != 0u) {
        a64_add_rrr32(b, A64_X26, A64_X26, A64_X13);
        a64_add_rrr32(b, A64_X27, A64_X27, A64_X14);
        if (persp_mode == RDV_PJIT_PERSP_VARY_Q)
            a64_add_rrr32(b, A64_X28, A64_X28, A64_X15);
    }
    if (iter_color && (src_func == 0u || src_func == 3u))
        a64n_add_4s(b, 20, 20, 21);
    if (spec_en && iter_s)
        a64n_add_4s(b, 23, 23, 24);
    if (fog_en && iter_f) {
        a64_ldr_w(b, A64_X0, A64_X19, A64_CTX_OFF(dcf));
        a64_add_rrr32(b, A64_X10, A64_X10, A64_X0);
    }
    if (dither_en && dst_fmt == 4u) {
        if (x_neg)
            a64_sub_rri32(b, A64_X11, A64_X11, 1u);
        else
            a64_add_rri32(b, A64_X11, A64_X11, 1u);
        a64_and_rri32(b, A64_X11, A64_X11, 3u);
    }

    a64_subs_rri32(b, A64_X24, A64_X24, 1u);
    const size_t b_loop = a64_b_cond(b, A64_CC_NE, 0);
    a64_patch_branch_pos(b, b_loop, loop_top);

    /* ---- Epilogue ---- */
    a64_patch_branch_pos(b, zero_count_exit, b->pos);
    a64_str_w(b, A64_X9, A64_X19, A64_CTX_OFF(dirty_flags));

    a64_ldp_x(b, A64_X27, A64_X28, A64_SP, 80);
    a64_ldp_x(b, A64_X25, A64_X26, A64_SP, 64);
    a64_ldp_x(b, A64_X23, A64_X24, A64_SP, 48);
    a64_ldp_x(b, A64_X21, A64_X22, A64_SP, 32);
    a64_ldp_x(b, A64_X19, A64_X20, A64_SP, 16);
    a64_ldp_x(b, A64_X29, A64_X30, A64_SP, 0);
    a64_add_rri64(b, A64_SP, A64_SP, 96u);
    a64_ret(b);

    return !b->overflow;
}
