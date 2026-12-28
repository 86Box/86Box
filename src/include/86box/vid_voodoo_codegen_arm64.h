/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          3DFX Voodoo emulation - ARM64 JIT codegen.
 *
 *          Ported from vid_voodoo_codegen_x86-64.h
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/> (original Voodoo emulation)
 *          skiretic (ARM64 port, 2026)
 *
 *          Copyright 2008-2020 Sarah Walker.
 *          Copyright 2026 skiretic.
 */

/* See "ARM64 Register Assignments" comment block below (line ~77). */

#ifndef VIDEO_VOODOO_CODEGEN_ARM64_H
#define VIDEO_VOODOO_CODEGEN_ARM64_H

/*
 * ARM64 JIT code generator for the 3dfx Voodoo pixel pipeline.
 *
 * The Voodoo Graphics chipset (1996) renders 3D triangles by processing one
 * pixel at a time through a fixed-function pipeline. For each pixel, the
 * hardware performs: depth testing, texture sampling, color/alpha math,
 * fog blending, alpha testing, transparency blending, and framebuffer writes.
 *
 * The original 86Box emulator implements this pipeline as a C interpreter
 * (vid_voodoo_render.c). This file replaces the interpreter's inner loop
 * with JIT-compiled ARM64 machine code for a significant speed boost.
 *
 * How it works:
 *   - The Voodoo hardware state (register values) determines which pipeline
 *     features are active (e.g., is fog enabled? which blend mode?).
 *   - voodoo_generate() reads those registers at JIT time and emits a
 *     specialized ARM64 code sequence that handles exactly that combination.
 *   - voodoo_get_block() caches compiled blocks so the same register
 *     combination doesn't need to be recompiled every frame.
 *   - The compiled block is called once per scanline span, looping over
 *     each pixel from x_start to x_end.
 *
 * The pipeline stages below match the 3dfx Voodoo hardware datapath.
 * Each stage is conditionally emitted based on the current register state.
 */

#if defined(__APPLE__) && defined(__aarch64__)
#    include <pthread.h>
#endif
#ifdef _WIN32
#    include <windows.h>
#else
#    include <sys/mman.h>
#endif

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define BLOCK_NUM  32
#define BLOCK_MASK (BLOCK_NUM - 1)
#define BLOCK_SIZE 16384

#define LOD_MASK (LOD_TMIRROR_S | LOD_TMIRROR_T)

/* ========================================================================
 * ARM64 Register Assignments (in generated code)
 * ========================================================================
 *
 * GPR:
 *   x0  = voodoo_state_t *state   (arg0, pinned)
 *   x1  = voodoo_params_t *params (arg1, pinned)
 *   x2  = (1 << 48) / W in the texture fetch (arg2 on entry: x pixel position)
 *   x3  = TMU0's mip level there             (arg3 on entry: real_y)
 *   x4-x7   = scratch (caller-saved)
 *   x8      = fb_mem pointer       (pinned)
 *   x9      = aux_mem pointer      (pinned)
 *   x10-x15 = scratch (caller-saved)
 *   x16-x17 = intra-procedure scratch (IP0/IP1)
 *   (x19-x28 and x30 are callee-saved, a block saves and loads only those it uses)
 *   x19     = reciprocal_log2 ptr
 *   x20     = alookup pointer
 *   x21     = aminuslookup pointer
 *   x22     = 1 << 48
 *   x23     = state->tex_level
 *   x24     = -8, half a texel with 4 bits below the point
 *   x25     = bilinear_lookup ptr
 *   x26     = rgb565 table pointer
 *   x27     = pixels left after this one
 *   x28     = pixel x coord, in the tiled layout if both buffers are tiled
 *   x30     = tiled x if only one of them is
 *
 * NEON (in generated code):
 *   v0,v1,v3,v4 = scratch (caller-saved)
 *   v2      = fogColor (packed bytes; only when fog enabled)
 *   v6      = iterated BGRA cache during color combine   (scratch, computed per-pixel)
 *   v7      = color before fog for ACOLORBEFOREFOG
 *   v5,v8-v15,v29,v30 and the free ones of v2,v7,v18,v27,v28,v31 = values that
 *             stay during the loop, see vec_pool (v8-v15 callee-saved)
 *   v16-v17 = scratch (caller-saved)
 *   v18     = iterated {ib,ig,ir,ia}, not in memory during the loop
 *   v19-v22 = iterated {tmu0_s,tmu0_t}, {tmu1_s,tmu1_t}, {tmu0_w,tmu1_w},
 *             {w,pixel_count:texel_count}, not in memory during the loop
 *   v23-v26 = their steps, state->pixel_step_stw
 *   v27     = iterated z, not in memory during the loop
 *   v28     = its step
 *   v31     = RGBA steps, state->pixel_step_rgba
 * ======================================================================== */

/*
 * Important: x16/x17 (IP0/IP1) are used as intra-procedure scratch by the
 * linker for veneers. Generated code uses them freely as scratch registers
 * since there are no BL calls inside the emitted pixel loop. Do not use
 * x16/x17 to hold values that need to survive across addlong() sequences
 * that emit BL or BLR instructions.
 */

/*
 * voodoo_arm64_data_t -- cache slot for one compiled pixel pipeline block.
 *
 * Each slot holds:
 *   code_block  -- pointer into MAP_JIT executable memory (BLOCK_SIZE bytes)
 *   <key fields> -- the hardware register state that uniquely identifies
 *                   the compiled pipeline variant (mirrors voodoo_x86_data_t)
 *   last_used   -- LRU timestamp (monotonic per-partition generation counter).
 *                  On hit, set to ++voodoo->jit[partition].generation.
 *                  On reject, set to 0 so the slot is evicted first.
 *   valid       -- 1 if code_block holds valid compiled code
 *   rejected    -- 1 if this variant was rejected (emit overflow, W^X failure)
 *                  Rejected slots return NULL from voodoo_get_block() without
 *                  retrying JIT compilation.
 */
typedef struct voodoo_arm64_data_t {
    uint8_t *code_block;
    uint64_t last_used;
    int      xdir;
    uint32_t alphaMode;
    uint32_t fbzMode;
    uint32_t fogMode;
    uint32_t fbzColorPath;
    uint32_t textureMode[2];
    uint32_t tLOD[2];
    uint32_t trexInit1;
    int      is_tiled;
    uint32_t tDetail[2];
    int      valid;
    int      rejected;
} voodoo_arm64_data_t;

/* LRU generation counter per partition (4 partitions = odd_even).
 * Per-instance in voodoo_t so SLI cards don't share eviction state.
 * Thread-safe: each partition is touched by exactly one render thread. */

/* Linux ARM64 without PROT_MPROTECT: pages are born RWX, so mprotect
 * toggles in set_writable/set_executable are redundant syscalls that
 * only cost TLB shootdowns.  Skip them at compile time. */
#if !defined(__APPLE__) && !defined(_WIN32) && !defined(PROT_MPROTECT)
static int arm64_jit_rwx = 1;  /* Linux: born RWX, skip mprotect */
#else
static int arm64_jit_rwx = 0;
#endif

/* jit[].last_block is in voodoo_t for MRU-hint fast probe. */

/* ========================================================================
 * Emission primitive -- ARM64 instructions are always 4 bytes
 * ======================================================================== */
static inline void
arm64_codegen_begin_emit(void);

#if defined(_MSC_VER)
#    define ARM64_CODEGEN_TLS __declspec(thread)
#else
#    define ARM64_CODEGEN_TLS __thread
#endif

static ARM64_CODEGEN_TLS int arm64_codegen_emit_overflow = 0;

static inline void
arm64_codegen_begin_emit(void)
{
    arm64_codegen_emit_overflow = 0;
}

static inline int
arm64_codegen_emit_overflowed(void)
{
    return arm64_codegen_emit_overflow;
}

static inline int
arm64_codegen_check_emit_bounds(int block_pos, int emit_size)
{
    int64_t end_pos = (int64_t) block_pos + (int64_t) emit_size;

    if (block_pos < 0 || emit_size < 0 || end_pos > BLOCK_SIZE) {
        return 0;
    }

    return 1;
}

#define addlong(val)                                      \
    do {                                                  \
        if (!arm64_codegen_emit_overflow) {              \
            if (!arm64_codegen_check_emit_bounds(block_pos, 4)) { \
                arm64_codegen_emit_overflow = 1;         \
            } else {                                      \
                *(uint32_t *) &code_block[block_pos] = val; \
                block_pos += 4;                           \
            }                                             \
        }                                                 \
    } while (0)

/* ========================================================================
 * Section 1: Field Helper Macros
 * ======================================================================== */
#define Rt(x)  (x)
#define Rd(x)  (x)
#define Rn(x)  ((x) << 5)
#define Rt2(x) ((x) << 10)
#define Rm(x)  ((x) << 16)

/* ========================================================================
 * Section 2: Shift and Data Processing Field Helpers
 * ======================================================================== */
#define DATPROC_SHIFT(sh)     ((sh) << 10)
#define DATPROC_IMM_SHIFT(sh) ((sh) << 22)
#define MOV_WIDE_HW(hw)      ((hw) << 21)

#define shift_imm6(x) ((x) << 10)

/* ========================================================================
 * Section 3: Immediate Field Helpers
 * ======================================================================== */
/* IMM7_X: encode a signed byte offset for STP/LDP of 64-bit (X) register pairs.
 * The instruction stores offset/8 in bits [21:15] (7-bit scaled immediate). */
#define IMM7_X(imm_data) (((imm_data >> 3) & 0x7f) << 15)
#define IMM12(imm_data)  ((imm_data) << 10)
#define IMM16(imm_data)  ((imm_data) << 5)

#define IMMN(immn) ((immn) << 22)
#define IMMR(immr) ((immr) << 16)
#define IMMS(imms) ((imms) << 10)
#define IMM_LOGICAL(imm) ((imm) << 10)

/* ========================================================================
 * Section 4: Offset Encoding Helpers
 * ======================================================================== */
#define OFFSET14(offset)  (((offset >> 2) << 5) & 0x0007ffe0)
#define OFFSET19(offset)  (((offset >> 2) << 5) & 0x00ffffe0)
#define OFFSET20(offset)  (((offset & 3) << 29) | ((((offset) & 0x1fffff) >> 2) << 5))
#define OFFSET26(offset)  ((offset >> 2) & 0x03ffffff)

#define OFFSET12_B(offset) ((offset) << 10)
#define OFFSET12_H(offset) (((offset) >> 1) << 10)
#define OFFSET12_W(offset) (((offset) >> 2) << 10)
#define OFFSET12_X(offset) (((offset) >> 3) << 10)
#define OFFSET12_Q(offset) (((offset) >> 4) << 10)

/* ========================================================================
 * Section 5: NEON Shift Immediate Helpers
 * ======================================================================== */
#define SHIFT_IMM_V4H(shift)      (((shift) | 0x10) << 16)
#define SHIFT_IMM_V2S(shift)      (((shift) | 0x20) << 16)
#define SHIFT_IMM_V2D(shift)      (((shift) | 0x40) << 16)

#define SHRN_SHIFT_IMM_V4S(shift) (((shift) | 0x10) << 16)

#define DUP_ELEMENT(element) ((element) << 19)

/* ========================================================================
 * Section 6: TBZ/TBNZ Bit Field Helper
 * ======================================================================== */
#define BIT_TBxZ(bit) ((((bit) & 0x1f) << 19) | (((bit) & 0x20) ? (1 << 31) : 0))

/* ========================================================================
 * Section 7: Condition Codes
 * ======================================================================== */
#define COND_EQ (0x0)
#define COND_NE (0x1)
#define COND_CS (0x2) /* HS (unsigned >=) */
#define COND_CC (0x3) /* LO (unsigned <) */
#define COND_MI (0x4) /* negative */
#define COND_PL (0x5) /* positive or zero */
#define COND_VS (0x6) /* overflow */
#define COND_VC (0x7) /* no overflow */
#define COND_HI (0x8) /* unsigned > */
#define COND_LS (0x9) /* unsigned <= */
#define COND_GE (0xa) /* signed >= */
#define COND_LT (0xb) /* signed < */
#define COND_GT (0xc) /* signed > */
#define COND_LE (0xd) /* signed <= */
#define COND_AL (0xe) /* always */

#define CSEL_COND(cond) ((cond) << 12)

/* ========================================================================
 * Section 8: GPR Move / Immediate
 * ======================================================================== */

/* MOV Wd, Ws -- alias for ORR Wd, WZR, Ws (32-bit) */
#define ARM64_MOV_REG(d, s) (0x2A0003E0 | Rm(s) | Rd(d))

/* MOV Xd, Xs -- alias for ORR Xd, XZR, Xs (64-bit) */
#define ARM64_MOV_REG_X(d, s) (0xAA0003E0 | Rm(s) | Rd(d))

/* MOVZ Wd, #imm16 -- move 16-bit immediate, zero rest */
#define ARM64_MOVZ_W(d, imm16) (0x52800000 | IMM16(imm16) | Rd(d))

/* MOVZ Xd, #imm16 -- 64-bit, hw=0 */
#define ARM64_MOVZ_X(d, imm16) (0xD2800000 | IMM16(imm16) | Rd(d))

/* MOVZ Xd, #imm16, LSL #(hw*16) -- 64-bit, arbitrary halfword */
#define ARM64_MOVZ_X_HW(d, imm16, hw) (0xD2800000 | MOV_WIDE_HW(hw) | IMM16(imm16) | Rd(d))

/* MOVK Wd, #imm16, LSL #16 -- keep, insert at hw=1 */
#define ARM64_MOVK_W_16(d, imm16) (0x72A00000 | IMM16(imm16) | Rd(d))

/* MOVK Xd, #imm16, LSL #hw*16 -- keep, insert at specified halfword */
#define ARM64_MOVK_X(d, imm16, hw) (0xF2800000 | MOV_WIDE_HW(hw) | IMM16(imm16) | Rd(d))

/* MOV Wd, WZR -- zero a register (alias for MOVZ Wd, #0) */
#define ARM64_MOV_ZERO(d) (0x52800000 | Rd(d))

/* MVN Wd, Ws -- bitwise NOT (alias for ORN Wd, WZR, Ws) */
#define ARM64_MVN(d, s) (0x2A2003E0 | Rm(s) | Rd(d))
#define ARM64_MVN_X(d, s) (0xAA2003E0 | Rm(s) | Rd(d))

/* NEG Wd, Ws -- negate (alias for SUB Wd, WZR, Ws) */
#define ARM64_NEG(d, s) (0x4B0003E0 | Rm(s) | Rd(d))

/* ========================================================================
 * Section 9: GPR Arithmetic -- Register
 * ======================================================================== */

/* ADD Wd, Wn, Wm (32-bit register) */
#define ARM64_ADD_REG(d, n, m) (0x0B000000 | Rm(m) | Rn(n) | Rd(d))

/* ADD Wd, Wn, Wm, LSL #sh */
#define ARM64_ADD_REG_LSL(d, n, m, sh) (0x0B000000 | Rm(m) | shift_imm6(sh) | Rn(n) | Rd(d))

/* ADD Xd, Xn, Xm (64-bit register) */
#define ARM64_ADD_REG_X(d, n, m) (0x8B000000 | Rm(m) | Rn(n) | Rd(d))

/* ADD Xd, Xn, Xm, LSL #sh (64-bit with shift) */
#define ARM64_ADD_REG_X_LSL(d, n, m, sh) (0x8B000000 | Rm(m) | shift_imm6(sh) | Rn(n) | Rd(d))

/* ADD Xd, Xn, Wm, UXTW #shift */
#define ARM64_ADD_REG_X_UXTW(d, n, m, sh) (0x8B204000 | Rm(m) | ((sh) << 10) | Rn(n) | Rd(d))

/* SUB Wd, Wn, Wm, LSL #shift */
#define ARM64_SUB_REG_LSL(d, n, m, sh) (0x4B000000 | Rm(m) | shift_imm6(sh) | Rn(n) | Rd(d))

/* SUB Wd, Wn, Wm (32-bit register) */
#define ARM64_SUB_REG(d, n, m) (0x4B000000 | Rm(m) | Rn(n) | Rd(d))

/* SUB Xd, Xn, Xm (64-bit register) */
#define ARM64_SUB_REG_X(d, n, m) (0xCB000000 | Rm(m) | Rn(n) | Rd(d))

/* SUBS Wd, Wn, Wm -- sets flags (CMP alias when Rd=WZR) */
#define ARM64_SUBS_REG(d, n, m) (0x6B000000 | Rm(m) | Rn(n) | Rd(d))

/* CMP Wn, Wm -- alias for SUBS WZR, Wn, Wm */
#define ARM64_CMP_REG(n, m) (0x6B000000 | Rm(m) | Rn(n) | Rd(31))

/* CMP Xn, Xm (64-bit) */
#define ARM64_CMP_REG_X(n, m) (0xEB000000 | Rm(m) | Rn(n) | Rd(31))

/* CMP Wn, Wm, LSR #shift */
#define ARM64_CMP_REG_LSR(n, m, sh) (0x6B400000 | Rm(m) | shift_imm6(sh) | Rn(n) | Rd(31))

/* MUL Wd, Wn, Wm (32-bit) */
#define ARM64_MUL(d, n, m) (0x1B007C00 | Rm(m) | Rn(n) | Rd(d))

/* MADD Wd, Wn, Wm, Wa -- Wn * Wm + Wa */
#define ARM64_MADD(d, n, m, a) (0x1B000000 | Rm(m) | ((a) << 10) | Rn(n) | Rd(d))

/* MADD Xd, Xn, Xm, Xa */
#define ARM64_MADD_X(d, n, m, a) (0x9B000000 | Rm(m) | ((a) << 10) | Rn(n) | Rd(d))

/* SDIV Xd, Xn, Xm (64-bit signed divide) */
#define ARM64_SDIV_X(d, n, m) (0x9AC00C00 | Rm(m) | Rn(n) | Rd(d))

/* SDIV Wd, Wn, Wm (32-bit signed divide) */
#define ARM64_SDIV(d, n, m) (0x1AC00C00 | Rm(m) | Rn(n) | Rd(d))

/* ========================================================================
 * Section 10: GPR Arithmetic -- Immediate
 * ======================================================================== */

/* ADD Wd, Wn, #imm12 (32-bit immediate, no shift) */
#define ARM64_ADD_IMM(d, n, imm) (0x11000000 | IMM12(imm) | Rn(n) | Rd(d))

/* ADD Wd, Wn, #imm12, LSL #12 */
#define ARM64_ADD_IMM_SH12(d, n, imm) (0x11400000 | IMM12(imm) | Rn(n) | Rd(d))

/* ADD Xd, Xn, #imm12 (64-bit immediate) */
#define ARM64_ADD_IMM_X(d, n, imm) (0x91000000 | IMM12(imm) | Rn(n) | Rd(d))

/* SUB Wd, Wn, #imm12 (32-bit immediate) */
#define ARM64_SUB_IMM(d, n, imm) (0x51000000 | IMM12(imm) | Rn(n) | Rd(d))

/* SUB Xd, Xn, #imm12 (64-bit immediate) */
#define ARM64_SUB_IMM_X(d, n, imm) (0xD1000000 | IMM12(imm) | Rn(n) | Rd(d))

/* SUBS Wd, Wn, #imm12 -- sets flags */
#define ARM64_SUBS_IMM(d, n, imm) (0x71000000 | IMM12(imm) | Rn(n) | Rd(d))

/* CMP Wn, #imm12 -- alias for SUBS WZR, Wn, #imm12 */
#define ARM64_CMP_IMM(n, imm) (0x71000000 | IMM12(imm) | Rn(n) | Rd(31))

/* CMP Xn, #imm12 (64-bit) */
#define ARM64_CMP_IMM_X(n, imm) (0xF1000000 | IMM12(imm) | Rn(n) | Rd(31))

/* CMN Wn, #imm12 -- alias for ADDS WZR, Wn, #imm12 */
#define ARM64_CMN_IMM(n, imm) (0x31000000 | IMM12(imm) | Rn(n) | Rd(31))

/* ========================================================================
 * Section 11: GPR Bitwise -- Register
 * ======================================================================== */

/* AND Wd, Wn, Wm */
#define ARM64_AND_REG(d, n, m) (0x0A000000 | Rm(m) | Rn(n) | Rd(d))

/* AND Wd, Wn, Wm, LSR #shift */
#define ARM64_AND_REG_LSR(d, n, m, sh) (0x0A400000 | Rm(m) | shift_imm6(sh) | Rn(n) | Rd(d))

/* ORR Wd, Wn, Wm */
#define ARM64_ORR_REG(d, n, m) (0x2A000000 | Rm(m) | Rn(n) | Rd(d))

/* EOR Wd, Wn, Wm */
#define ARM64_EOR_REG(d, n, m) (0x4A000000 | Rm(m) | Rn(n) | Rd(d))

/* ANDS Wd, Wn, Wm -- AND setting flags */
#define ARM64_ANDS_REG(d, n, m) (0x6A000000 | Rm(m) | Rn(n) | Rd(d))

/* TST Wn, Wm -- alias for ANDS WZR, Wn, Wm */
#define ARM64_TST_REG(n, m) (0x6A000000 | Rm(m) | Rn(n) | Rd(31))

/* BIC Wd, Wn, Wm -- bit clear (AND NOT) */
#define ARM64_BIC_REG(d, n, m) (0x0A200000 | Rm(m) | Rn(n) | Rd(d))

/* BIC Wd, Wn, Wm, ASR #shift -- bit clear with arithmetic shift */
#define ARM64_BIC_REG_X_ASR(d, n, m, shift) (0x8A200000 | (2 << 22) | (((shift) & 0x3F) << 10) | Rm(m) | Rn(n) | Rd(d))
#define ARM64_BIC_REG_ASR(d, n, m, shift) (0x0A200000 | (2 << 22) | (((shift) & 0x3F) << 10) | Rm(m) | Rn(n) | Rd(d))

/* ========================================================================
 * Section 12a: GPR Bitwise -- Bitmask Immediate
 * ========================================================================
 *
 * ARM64 logical immediates use the N:immr:imms encoding.
 * For simple low-bit masks (2^width - 1): N=0, immr=0, imms=width-1
 * For single-bit masks and other patterns, compute N/immr/imms manually.
 * ======================================================================== */

/* AND Wd, Wn, #bitmask (32-bit, general N/immr/imms) */
#define ARM64_AND_BITMASK(d, n, N, immr, imms) \
    (0x12000000 | IMMN(N) | IMMR(immr) | IMMS(imms) | Rn(n) | Rd(d))

/* ANDS Wd, Wn, #bitmask (32-bit, sets flags) */
#define ARM64_ANDS_BITMASK(d, n, N, immr, imms) \
    (0x72000000 | IMMN(N) | IMMR(immr) | IMMS(imms) | Rn(n) | Rd(d))

/* ORR Wd, Wn, #bitmask (32-bit) */
#define ARM64_ORR_BITMASK(d, n, N, immr, imms) \
    (0x32000000 | IMMN(N) | IMMR(immr) | IMMS(imms) | Rn(n) | Rd(d))

/* TST Wn, #bitmask -- alias for ANDS WZR, Wn, #bitmask */
#define ARM64_TST_BITMASK(n, N, immr, imms) \
    (0x72000000 | IMMN(N) | IMMR(immr) | IMMS(imms) | Rn(n) | Rd(31))

/* Convenience: AND Wd, Wn, #(2^width - 1) -- mask low 'width' bits */
/* Valid for width = 1..31 */
#define ARM64_AND_MASK(d, n, width) ARM64_AND_BITMASK(d, n, 0, 0, (width) - 1)

/* Convenience: ANDS Wd, Wn, #(2^width - 1) -- mask + set flags */
#define ARM64_ANDS_MASK(d, n, width) ARM64_ANDS_BITMASK(d, n, 0, 0, (width) - 1)

/* Convenience: TST Wn, #(2^width - 1) */
#define ARM64_TST_MASK(n, width) ARM64_TST_BITMASK(n, 0, 0, (width) - 1)

/* EOR Wd, Wn, #bitmask (32-bit) */
#define ARM64_EOR_BITMASK(d, n, N, immr, imms) \
    (0x52000000 | IMMN(N) | IMMR(immr) | IMMS(imms) | Rn(n) | Rd(d))

/* Convenience: EOR Wd, Wn, #(2^width - 1) -- XOR low 'width' bits */
#define ARM64_EOR_MASK(d, n, width) ARM64_EOR_BITMASK(d, n, 0, 0, (width) - 1)

/* ========================================================================
 * Section 12b: GPR Shifts -- Register
 * ======================================================================== */

/* LSL Wd, Wn, Wm (variable left shift) */
#define ARM64_LSL_REG(d, n, m) (0x1AC02000 | Rm(m) | Rn(n) | Rd(d))

/* LSR Wd, Wn, Wm (variable logical right shift) */
#define ARM64_LSR_REG(d, n, m) (0x1AC02400 | Rm(m) | Rn(n) | Rd(d))

/* LSR Xd, Xn, Xm (variable logical right shift, 64-bit) */
#define ARM64_LSR_REG_X(d, n, m) (0x9AC02400 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_LSL_REG_X(d, n, m) (0x9AC02000 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_ASR_REG_X(d, n, m) (0x9AC02800 | Rm(m) | Rn(n) | Rd(d))

/* ASR Wd, Wn, Wm (variable arithmetic right shift) */
#define ARM64_ASR_REG(d, n, m) (0x1AC02800 | Rm(m) | Rn(n) | Rd(d))

/* ROR Wd, Wn, Wm (variable rotate right) */
#define ARM64_ROR_REG(d, n, m) (0x1AC02C00 | Rm(m) | Rn(n) | Rd(d))

/* ========================================================================
 * Section 13: GPR Shifts -- Immediate (via UBFM/SBFM aliases)
 * ======================================================================== */

/* LSL Wd, Wn, #imm */
#define ARM64_LSL_IMM(d, n, imm) (0x53000000 | IMMR((-imm) & 0x1F) | IMMS(31 - (imm)) | Rn(n) | Rd(d))

/* LSL Xd, Xn, #imm -- 64-bit */
#define ARM64_LSL_IMM_X(d, n, imm) (0xD3400000 | IMMR((-imm) & 0x3F) | IMMS(63 - (imm)) | Rn(n) | Rd(d))

/* LSR Wd, Wn, #imm */
#define ARM64_LSR_IMM(d, n, imm) (0x53000000 | IMMR(imm) | IMMS(31) | Rn(n) | Rd(d))

/* LSR Xd, Xn, #imm -- 64-bit */
#define ARM64_LSR_IMM_X(d, n, imm) (0xD3400000 | IMMR(imm) | IMMS(63) | Rn(n) | Rd(d))

/* ASR Wd, Wn, #imm */
#define ARM64_ASR_IMM(d, n, imm) (0x13007C00 | IMMR(imm) | Rn(n) | Rd(d))

/* ASR Xd, Xn, #imm -- 64-bit */
#define ARM64_ASR_IMM_X(d, n, imm) (0x9340FC00 | IMMR(imm) | Rn(n) | Rd(d))

/* ROR Wd, Ws, #imm -- alias for EXTR Wd, Ws, Ws, #imm */
#define ARM64_ROR_IMM(d, s, imm) (0x13800000 | Rm(s) | IMMS(imm) | Rn(s) | Rd(d))

/* ========================================================================
 * Section 14: GPR Bitfield Extract / Insert
 * ======================================================================== */

/* UBFX Wd, Wn, #lsb, #width */
#define ARM64_UBFX_X(d, n, lsb, width) (0xD3400000 | IMMR(lsb) | IMMS((lsb) + (width) - 1) | Rn(n) | Rd(d))
#define ARM64_UBFX(d, n, lsb, width) (0x53000000 | IMMR(lsb) | IMMS((lsb) + (width) - 1) | Rn(n) | Rd(d))

/* SBFX Wd, Wn, #lsb, #width */
#define ARM64_SBFX(d, n, lsb, width) (0x13000000 | IMMR(lsb) | IMMS((lsb) + (width) - 1) | Rn(n) | Rd(d))

/* UBFIZ Wd, Wn, #lsb, #width -- low bits to a higher position, rest zero */
#define ARM64_UBFIZ(d, n, lsb, width) (0x53000000 | IMMR((-(lsb)) & 0x1F) | IMMS((width) - 1) | Rn(n) | Rd(d))

/* BFI Wd, Wn, #lsb, #width -- Bit Field Insert
 * Alias for BFM Wd, Wn, #(-lsb mod 32), #(width-1) */
#define ARM64_BFI(d, n, lsb, width) (0x33000000 | IMMR((-(lsb)) & 0x1F) | IMMS((width) - 1) | Rn(n) | Rd(d))

/* UXTB Wd, Wn */
#define ARM64_UXTB(d, n) (0x53001C00 | Rn(n) | Rd(d))

/* UXTH Wd, Wn */
#define ARM64_UXTH(d, n) (0x53003C00 | Rn(n) | Rd(d))

/* SXTB Wd, Wn */
#define ARM64_SXTB(d, n) (0x13001C00 | Rn(n) | Rd(d))

/* SXTH Wd, Wn */
#define ARM64_SXTH(d, n) (0x13003C00 | Rn(n) | Rd(d))

/* SXTW Xd, Wn */
#define ARM64_SXTW(d, n) (0x93407C00 | Rn(n) | Rd(d))

/* CLZ Wd, Wn (32-bit) */
#define ARM64_CLZ(d, n) (0x5AC01000 | Rn(n) | Rd(d))

/* CLZ Xd, Xn (64-bit) */
#define ARM64_CLZ_X(d, n) (0xDAC01000 | Rn(n) | Rd(d))

/* REV16 Wd, Wn -- reverse bytes within each 16-bit halfword (32-bit) */
#define ARM64_REV16(d, n) (0x5AC00400 | Rn(n) | Rd(d))

/* ========================================================================
 * Section 15: Conditional Select
 * ======================================================================== */

/* CSEL Wd, Wn, Wm, cond */
#define ARM64_CSEL_X(d, n, m, cond) (0x9A800000 | CSEL_COND(cond) | Rm(m) | Rn(n) | Rd(d))
#define ARM64_CSEL(d, n, m, cond) (0x1A800000 | CSEL_COND(cond) | Rm(m) | Rn(n) | Rd(d))

/* CSINC Wd, Wn, Wm, cond */
#define ARM64_CSINC(d, n, m, cond) (0x1A800400 | CSEL_COND(cond) | Rm(m) | Rn(n) | Rd(d))

/* CSET Wd, cond */
#define ARM64_CSET(d, cond) (0x1A9F07E0 | CSEL_COND((cond) ^ 1) | Rd(d))

/* ========================================================================
 * Section 16: Load -- Unsigned Immediate (Scaled)
 * ======================================================================== */

/* LDRB Wt, [Xn, #off] */
#define ARM64_LDRB_IMM(t, n, off) (0x39400000 | OFFSET12_B(off) | Rn(n) | Rt(t))

/* LDRH Wt, [Xn, #off] */
#define ARM64_LDRH_IMM(t, n, off) (0x79400000 | OFFSET12_H(off) | Rn(n) | Rt(t))

/* LDR Wt, [Xn, #off] */
#define ARM64_LDR_W(t, n, off) (0xB9400000 | OFFSET12_W(off) | Rn(n) | Rt(t))

/* LDR Xt, [Xn, #off] */
#define ARM64_LDR_X(t, n, off) (0xF9400000 | OFFSET12_X(off) | Rn(n) | Rt(t))

/* LDRSB Wt, [Xn, #off] */
#define ARM64_LDRSB_W(t, n, off) (0x39C00000 | OFFSET12_B(off) | Rn(n) | Rt(t))

/* LDRSH Wt, [Xn, #off] */
#define ARM64_LDRSH_W(t, n, off) (0x79C00000 | OFFSET12_H(off) | Rn(n) | Rt(t))

/* LDRSW Xt, [Xn, #off] */
#define ARM64_LDRSW(t, n, off) (0xB9800000 | OFFSET12_W(off) | Rn(n) | Rt(t))

/* ========================================================================
 * Section 17: Store -- Unsigned Immediate (Scaled)
 * ======================================================================== */

/* STRB Wt, [Xn, #off] */
#define ARM64_STRB_IMM(t, n, off) (0x39000000 | OFFSET12_B(off) | Rn(n) | Rt(t))

/* STRH Wt, [Xn, #off] */
#define ARM64_STRH_IMM(t, n, off) (0x79000000 | OFFSET12_H(off) | Rn(n) | Rt(t))

/* STR Wt, [Xn, #off] */
#define ARM64_STR_W(t, n, off) (0xB9000000 | OFFSET12_W(off) | Rn(n) | Rt(t))

/* STR Xt, [Xn, #off] */
#define ARM64_STR_X(t, n, off) (0xF9000000 | OFFSET12_X(off) | Rn(n) | Rt(t))

/* ========================================================================
 * Section 18: Load/Store -- Register Offset
 * ======================================================================== */

/* LDR Wt, [Xn, Xm] */
#define ARM64_LDR_W_REG(t, n, m) (0xB8606800 | Rm(m) | Rn(n) | Rt(t))

/* LDR Wt, [Xn, Xm, LSL #2] */
#define ARM64_LDR_W_REG_LSL2(t, n, m) (0xB8607800 | Rm(m) | Rn(n) | Rt(t))

/* LDR Xt, [Xn, Xm] */
#define ARM64_LDR_X_REG(t, n, m) (0xF8606800 | Rm(m) | Rn(n) | Rt(t))

/* LDR Xt, [Xn, Xm, LSL #3] */
#define ARM64_LDR_X_REG_LSL3(t, n, m) (0xF8607800 | Rm(m) | Rn(n) | Rt(t))

/* LDRB Wt, [Xn, Xm] */
#define ARM64_LDRB_REG(t, n, m) (0x38606800 | Rm(m) | Rn(n) | Rt(t))

/* LDRH Wt, [Xn, Xm] */
#define ARM64_LDRH_REG(t, n, m) (0x78606800 | Rm(m) | Rn(n) | Rt(t))

/* LDRH Wt, [Xn, Xm, LSL #1] */
#define ARM64_LDRH_REG_LSL1(t, n, m) (0x78607800 | Rm(m) | Rn(n) | Rt(t))

/* STR Wt, [Xn, Xm] */
#define ARM64_STR_W_REG(t, n, m) (0xB8206800 | Rm(m) | Rn(n) | Rt(t))

/* STRB Wt, [Xn, Xm] */
#define ARM64_STRB_REG(t, n, m) (0x38206800 | Rm(m) | Rn(n) | Rt(t))

/* STRH Wt, [Xn, Xm] */
#define ARM64_STRH_REG(t, n, m) (0x78206800 | Rm(m) | Rn(n) | Rt(t))

/* STRH Wt, [Xn, Xm, LSL #1] */
#define ARM64_STRH_REG_LSL1(t, n, m) (0x78207800 | Rm(m) | Rn(n) | Rt(t))

/* LDR Wt, [Xn, Wm, UXTW #2] */
#define ARM64_LDR_W_UXTW2(t, n, m) (0xB8605800 | Rm(m) | Rn(n) | Rt(t))

/* LDR Wt, [Xn, Wm, SXTW #2] */
#define ARM64_LDR_W_SXTW2(t, n, m) (0xB860D800 | Rm(m) | Rn(n) | Rt(t))

/* ========================================================================
 * Section 19: Load/Store Pair (for prologue/epilogue)
 * ======================================================================== */

/* STP Xt1, Xt2, [Xn, #imm]! -- pre-index store pair (64-bit) */
#define ARM64_STP_PRE_X(t1, t2, n, imm) (0xA9800000 | IMM7_X(imm) | Rt2(t2) | Rn(n) | Rt(t1))

/* LDP Xt1, Xt2, [Xn], #imm -- post-index load pair (64-bit) */
#define ARM64_LDP_POST_X(t1, t2, n, imm) (0xA8C00000 | IMM7_X(imm) | Rt2(t2) | Rn(n) | Rt(t1))

/* STP Xt1, Xt2, [Xn, #imm] -- signed offset store pair (64-bit) */
#define ARM64_STP_OFF_X(t1, t2, n, imm) (0xA9000000 | IMM7_X(imm) | Rt2(t2) | Rn(n) | Rt(t1))

/* LDP Xt1, Xt2, [Xn, #imm] -- signed offset load pair (64-bit) */
#define ARM64_LDP_OFF_X(t1, t2, n, imm) (0xA9400000 | IMM7_X(imm) | Rt2(t2) | Rn(n) | Rt(t1))

/* STP Wt1, Wt2, [Xn, #imm] -- signed offset store pair (32-bit, imm multiple of 4) */
#define ARM64_STP_OFF_W(t1, t2, n, imm) (0x29000000 | ((((imm) >> 2) & 0x7F) << 15) | Rt2(t2) | Rn(n) | Rt(t1))

/* LDP Wt1, Wt2, [Xn, #imm] -- signed offset load pair (32-bit, imm multiple of 4) */
#define ARM64_LDP_OFF_W(t1, t2, n, imm) (0x29400000 | ((((imm) >> 2) & 0x7F) << 15) | Rt2(t2) | Rn(n) | Rt(t1))

/* STP Qt1, Qt2, [Xn, #imm] -- SIMD store pair (128-bit NEON) */
#define ARM64_STP_Q(t1, t2, n, imm) (0xAD000000 | ((((imm) >> 4) & 0x7F) << 15) | Rt2(t2) | Rn(n) | Rt(t1))

/* ADR Xd, label */
#define ARM64_ADR_PLACEHOLDER(d) (0x10000000 | Rd(d))

/* LDP Qt1, Qt2, [Xn, #imm] -- SIMD load pair (128-bit NEON) */
#define ARM64_LDP_Q(t1, t2, n, imm) (0xAD400000 | ((((imm) >> 4) & 0x7F) << 15) | Rt2(t2) | Rn(n) | Rt(t1))

/* STP Dt1, Dt2, [Xn, #imm] -- SIMD store pair (64-bit NEON) */
#define ARM64_STP_D(t1, t2, n, imm) (0x6D000000 | (((imm >> 3) & 0x7F) << 15) | Rt2(t2) | Rn(n) | Rt(t1))

/* LDP Dt1, Dt2, [Xn, #imm] -- SIMD load pair (64-bit NEON) */
#define ARM64_LDP_D(t1, t2, n, imm) (0x6D400000 | (((imm >> 3) & 0x7F) << 15) | Rt2(t2) | Rn(n) | Rt(t1))

/* ========================================================================
 * Section 20: Branch and Control Flow
 * ======================================================================== */

/* B label */
#define ARM64_B(off) (0x14000000 | OFFSET26(off))

/* BL label */
#define ARM64_BL(off) (0x94000000 | OFFSET26(off))

/* B.cond label */
#define ARM64_BCOND(off, cond) (0x54000000 | OFFSET19(off) | (cond))

/* CBZ Wt, label */
#define ARM64_CBZ_W(t, off) (0x34000000 | OFFSET19(off) | Rt(t))

/* CBNZ Wt, label */
#define ARM64_CBNZ_W(t, off) (0x35000000 | OFFSET19(off) | Rt(t))

/* CBZ Xt, label */
#define ARM64_CBZ_X(t, off) (0xB4000000 | OFFSET19(off) | Rt(t))

/* CBNZ Xt, label */
#define ARM64_CBNZ_X(t, off) (0xB5000000 | OFFSET19(off) | Rt(t))

/* TBZ Rt, #bit, label */
#define ARM64_TBZ(t, bit, off) (0x36000000 | BIT_TBxZ(bit) | OFFSET14(off) | Rt(t))

/* TBNZ Rt, #bit, label */
#define ARM64_TBNZ(t, bit, off) (0x37000000 | BIT_TBxZ(bit) | OFFSET14(off) | Rt(t))

/* BR Xn */
#define ARM64_BR(n) (0xD61F0000 | Rn(n))

/* BLR Xn */
#define ARM64_BLR(n) (0xD63F0000 | Rn(n))

/* RET */
#define ARM64_RET (0xD65F03C0)

/* NOP */
#define ARM64_NOP (0xD503201F)

/* Forward-branch patching helpers */
#define ARM64_BCOND_PLACEHOLDER(cond)   (0x54000000 | (cond))
#define ARM64_B_PLACEHOLDER             (0x14000000)
#define ARM64_TBZ_PLACEHOLDER(t, bit)   (0x36000000 | BIT_TBxZ(bit) | Rt(t))
#define ARM64_TBNZ_PLACEHOLDER(t, bit)  (0x37000000 | BIT_TBxZ(bit) | Rt(t))
#define ARM64_CBZ_W_PLACEHOLDER(t)      (0x34000000 | Rt(t))
#define ARM64_CBNZ_W_PLACEHOLDER(t)     (0x35000000 | Rt(t))
#define ARM64_CBZ_X_PLACEHOLDER(t)      (0xB4000000 | Rt(t))
#define ARM64_CBNZ_X_PLACEHOLDER(t)     (0xB5000000 | Rt(t))

static inline void
arm64_codegen_check_patch_pos(int pos)
{
    if (pos < 0 || (pos + 4) > BLOCK_SIZE || (pos & 3)) {
        fatal("ARM64 JIT: invalid patch position (pos=%d limit=%d)\n", pos, BLOCK_SIZE);
    }
}

static inline void
arm64_codegen_check_branch_offset(const char *kind, int32_t off, int imm_bits)
{
    int64_t min_off = -((int64_t) 1 << (imm_bits - 1)) * 4;
    int64_t max_off = (((int64_t) 1 << (imm_bits - 1)) - 1) * 4;

    if (off & 3) {
        fatal("ARM64 JIT: unaligned %s branch offset (%d)\n", kind, off);
    }
    if (((int64_t) off < min_off) || ((int64_t) off > max_off)) {
        fatal("ARM64 JIT: %s branch offset out of range (%d, valid=%lld..%lld)\n",
              kind, off, (long long) min_off, (long long) max_off);
    }
}

/*
 * PATCH_FORWARD_BCOND(pos) -- patch a B.cond placeholder at 'pos' to
 * branch to 'block_pos'. pos is the byte offset within code_block where
 * the placeholder was emitted.
 *
 * B.cond uses imm19 (bits [23:5]) with 4-byte alignment.
 */
#define PATCH_FORWARD_BCOND(pos)                                             \
    do {                                                                     \
        int32_t _off = block_pos - (pos);                                    \
        arm64_codegen_check_patch_pos(pos);                                  \
        arm64_codegen_check_branch_offset("B.cond", _off, 19);               \
        *(uint32_t *) &code_block[(pos)] |= OFFSET19(_off);                 \
    } while (0)

/*
 * PATCH_FORWARD_TBxZ(pos) -- patch a TBZ/TBNZ placeholder at 'pos'.
 * Uses imm14 (bits [18:5]) with 4-byte alignment.
 */
#define PATCH_FORWARD_TBxZ(pos)                                              \
    do {                                                                     \
        int32_t _off = block_pos - (pos);                                    \
        arm64_codegen_check_patch_pos(pos);                                  \
        arm64_codegen_check_branch_offset("TBxZ", _off, 14);                 \
        *(uint32_t *) &code_block[(pos)] |= OFFSET14(_off);                 \
    } while (0)

/*
 * PATCH_FORWARD_CBxZ(pos) -- patch a CBZ/CBNZ placeholder at 'pos'.
 * Uses imm19 (bits [23:5]) with 4-byte alignment.
 */
#define PATCH_FORWARD_CBxZ(pos)                                              \
    do {                                                                     \
        int32_t _off = block_pos - (pos);                                    \
        arm64_codegen_check_patch_pos(pos);                                  \
        arm64_codegen_check_branch_offset("CBxZ", _off, 19);                 \
        *(uint32_t *) &code_block[(pos)] |= OFFSET19(_off);                 \
    } while (0)

/* ========================================================================
 * Section 21: NEON Integer Arithmetic
 * ======================================================================== */

/* 16-bit */
#define ARM64_ADD_V4H(d, n, m)  (0x0E608400 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_ADD_V8H(d, n, m)  (0x4E608400 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_SUB_V4H(d, n, m)  (0x2E608400 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_SUB_V8H(d, n, m)  (0x6E608400 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_MUL_V4H(d, n, m)  (0x0E609C00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_MUL_V8H(d, n, m)  (0x4E609C00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_MLA_V8H(d, n, m)  (0x4E609400 | Rm(m) | Rn(n) | Rd(d))

/* ADDHN Vd.8B, Vn.8H, Vm.8H -- add, keep the high byte of each sum */
#define ARM64_ADDHN_8B_8H(d, n, m) (0x0E204000 | Rm(m) | Rn(n) | Rd(d))

/* Widening multiply */
#define ARM64_SMULL_4S_4H(d, n, m) (0x0E60C000 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_SMLAL_4S_4H(d, n, m) (0x0E608000 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_UMULL_8H_8B(d, n, m) (0x2E20C000 | Rm(m) | Rn(n) | Rd(d))

/* Widening add and subtract */
#define ARM64_SADDW_4S_4H(d, n, m) (0x0E601000 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_UADDW_8H_8B(d, n, m) (0x2E201000 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_USUBL_8H_8B(d, n, m) (0x2E202000 | Rm(m) | Rn(n) | Rd(d))

/* 32-bit */
#define ARM64_ADD_V2S(d, n, m)  (0x0EA08400 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_ADD_V4S(d, n, m)  (0x4EA08400 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_SUB_V2S(d, n, m)  (0x2EA08400 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_SUB_V4S(d, n, m)  (0x6EA08400 | Rm(m) | Rn(n) | Rd(d))

/* 64-bit */
#define ARM64_ADD_V2D(d, n, m)  (0x4EE08400 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_SUB_V2D(d, n, m)  (0x6EE08400 | Rm(m) | Rn(n) | Rd(d))

/* 8-bit */
#define ARM64_ADD_V8B(d, n, m)  (0x0E208400 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_SUB_V8B(d, n, m)  (0x2E208400 | Rm(m) | Rn(n) | Rd(d))

/* ADDV Hd, Vn.4H -- sum of the lanes */
#define ARM64_ADDV_H_4H(d, n) (0x0E71B800 | Rn(n) | Rd(d))

/* Pairwise */
#define ARM64_ADDP_V4H(d, n, m) (0x0E60BC00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_ADDP_V4S(d, n, m) (0x4EA0BC00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_ADDP_V8H(d, n, m) (0x4E60BC00 | Rm(m) | Rn(n) | Rd(d))

/* ========================================================================
 * Section 22: NEON Saturating Arithmetic
 * ======================================================================== */
#define ARM64_SQADD_V4H(d, n, m)  (0x0E600C00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_SQADD_V8B(d, n, m)  (0x0E200C00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_SQSUB_V4H(d, n, m)  (0x0E602C00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_SQSUB_V8B(d, n, m)  (0x0E202C00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_UQADD_V4H(d, n, m)  (0x2E600C00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_UQADD_V8B(d, n, m)  (0x2E200C00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_UQADD_V16B(d, n, m) (0x6E200C00 | Rm(m) | Rn(n) | Rd(d))
/* USQADD Hd, Hn -- add a signed value to an unsigned one, saturate to 0..0xFFFF */
#define ARM64_USQADD_H(d, n)      (0x7E603800 | Rn(n) | Rd(d))
#define ARM64_UQSUB_V4H(d, n, m)  (0x2E602C00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_UQSUB_V8B(d, n, m)  (0x2E202C00 | Rm(m) | Rn(n) | Rd(d))

/* ========================================================================
 * Section 23: NEON Shift -- Immediate
 * ======================================================================== */

/* Unsigned shift right */
#define ARM64_USHR_V4H(d, n, imm) (0x2F000400 | SHIFT_IMM_V4H(16 - (imm)) | Rn(n) | Rd(d))
#define ARM64_USHR_V8H(d, n, imm) (0x6F000400 | SHIFT_IMM_V4H(16 - (imm)) | Rn(n) | Rd(d))
#define ARM64_USHR_V2S(d, n, imm) (0x2F000400 | SHIFT_IMM_V2S(32 - (imm)) | Rn(n) | Rd(d))
#define ARM64_USHR_V4S(d, n, imm) (0x6F000400 | SHIFT_IMM_V2S(32 - (imm)) | Rn(n) | Rd(d))

/* Signed shift right */
#define ARM64_SSHR_V4H(d, n, imm) (0x0F000400 | SHIFT_IMM_V4H(16 - (imm)) | Rn(n) | Rd(d))
#define ARM64_SSHR_V8H(d, n, imm) (0x4F000400 | SHIFT_IMM_V4H(16 - (imm)) | Rn(n) | Rd(d))
#define ARM64_SSHR_V2S(d, n, imm) (0x0F000400 | SHIFT_IMM_V2S(32 - (imm)) | Rn(n) | Rd(d))
#define ARM64_SSHR_V4S(d, n, imm) (0x4F000400 | SHIFT_IMM_V2S(32 - (imm)) | Rn(n) | Rd(d))

/* Unsigned shift right and add to the destination */
#define ARM64_USRA_V8H(d, n, imm) (0x6F001400 | ((32 - (imm)) << 16) | Rn(n) | Rd(d))

/* Signed rounding shift right */
#define ARM64_SRSHR_V2D(d, n, imm) (0x4F002400 | ((128 - (imm)) << 16) | Rn(n) | Rd(d))

/* Shift left */
#define ARM64_SHL_V2D(d, n, imm)  (0x4F005400 | ((64 + (imm)) << 16) | Rn(n) | Rd(d))
#define ARM64_SHL_V4H(d, n, imm)  (0x0F005400 | SHIFT_IMM_V4H(imm) | Rn(n) | Rd(d))
#define ARM64_SHL_V8H(d, n, imm)  (0x4F005400 | SHIFT_IMM_V4H(imm) | Rn(n) | Rd(d))
#define ARM64_SHL_V2S(d, n, imm)  (0x0F005400 | SHIFT_IMM_V2S(imm) | Rn(n) | Rd(d))
#define ARM64_SHL_V4S(d, n, imm)  (0x4F005400 | SHIFT_IMM_V2S(imm) | Rn(n) | Rd(d))

/* Narrowing shift right */
#define ARM64_SHRN_8B(d, n, imm)     (0x0F008400 | ((16 - (imm)) << 16) | Rn(n) | Rd(d))
#define ARM64_SQSHRN_4H(d, n, imm)   (0x0F009400 | ((32 - (imm)) << 16) | Rn(n) | Rd(d))
#define ARM64_SQSHRUN_4H(d, n, imm)  (0x2F008400 | ((32 - (imm)) << 16) | Rn(n) | Rd(d))
#define ARM64_SHRN_4H(d, n, imm)  (0x0F008400 | SHRN_SHIFT_IMM_V4S(16 - (imm)) | Rn(n) | Rd(d))

/* Shift by a signed count per lane, negative is right */
#define ARM64_USHL_V4H(d, n, m) (0x2E604400 | Rm(m) | Rn(n) | Rd(d))

/* Shift right, signed to unsigned saturating narrow: low lane of 32 bits to one of 16 */
#define ARM64_SQSHRUN_H_S(d, n, imm) (0x7F008400 | ((32 - (imm)) << 16) | Rn(n) | Rd(d))

/* USHR Dd, Dn, #imm */
#define ARM64_USHR_D(d, n, imm) (0x7F000400 | ((128 - (imm)) << 16) | Rn(n) | Rd(d))

/* Rounding shift right */
#define ARM64_URSHR_V4H(d, n, imm) (0x2F002400 | SHIFT_IMM_V4H(16 - (imm)) | Rn(n) | Rd(d))
#define ARM64_URSHR_V8H(d, n, imm) (0x6F002400 | SHIFT_IMM_V4H(16 - (imm)) | Rn(n) | Rd(d))

/* ========================================================================
 * Section 24: NEON Narrow / Widen
 * ======================================================================== */
#define ARM64_SQXTN_4H_4S(d, n)    (0x0E614800 | Rn(n) | Rd(d))
#define ARM64_SQXTN_8B_8H(d, n)    (0x0E214800 | Rn(n) | Rd(d))
#define ARM64_SQXTUN_8B_8H(d, n)   (0x2E212800 | Rn(n) | Rd(d))
#define ARM64_SQXTUN_4H_4S(d, n)   (0x2E612800 | Rn(n) | Rd(d))
#define ARM64_SQXTUN_H_S(d, n)     (0x7E612800 | Rn(n) | Rd(d))
#define ARM64_UQXTN_4H_4S(d, n)    (0x2E614800 | Rn(n) | Rd(d))
#define ARM64_UQXTN_8B_8H(d, n)    (0x2E214800 | Rn(n) | Rd(d))
#define ARM64_UXTL_8H_8B(d, n)     (0x2F08A400 | Rn(n) | Rd(d))
#define ARM64_UXTL_4S_4H(d, n)     (0x2F10A400 | Rn(n) | Rd(d))
#define ARM64_SXTL_8H_8B(d, n)     (0x0F08A400 | Rn(n) | Rd(d))
#define ARM64_SXTL_4S_4H(d, n)     (0x0F10A400 | Rn(n) | Rd(d))

/* ========================================================================
 * Section 25: NEON Permute / Interleave
 * ======================================================================== */
#define ARM64_ZIP1_V16B(d, n, m) (0x4E003800 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_ZIP1_V8B(d, n, m)  (0x0E003800 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_ZIP1_V4H(d, n, m)  (0x0E403800 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_ZIP1_V2S(d, n, m)  (0x0E803800 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_ZIP1_V2D(d, n, m)  (0x4EC03800 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_ZIP2_V8B(d, n, m)  (0x0E007800 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_ZIP2_V4H(d, n, m)  (0x0E407800 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_ZIP2_V2S(d, n, m)  (0x0E807800 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_EXT_16B(d, n, m, imm4) (0x6E000000 | ((imm4) << 11) | Rm(m) | Rn(n) | Rd(d))
#define ARM64_EXT_8B(d, n, m, imm3)  (0x2E000000 | ((imm3) << 11) | Rm(m) | Rn(n) | Rd(d))

/* ========================================================================
 * Section 26: NEON Move / Duplicate / Insert
 * ======================================================================== */

/* MOV Vd.16B, Vs.16B */
#define ARM64_MOV_V(d, s) (0x4EA01C00 | Rm(s) | Rn(s) | Rd(d))

/* DUP Vd.4H, Vs.H[lane] */
#define ARM64_DUP_V4H_LANE(d, n, lane) (0x0E000400 | (((lane) * 4 + 2) << 16) | Rn(n) | Rd(d))

/* DUP Vd.8B, Vs.B[lane] / Wn */
#define ARM64_DUP_V8B_LANE(d, n, lane) (0x0E000400 | (((lane) * 2 + 1) << 16) | Rn(n) | Rd(d))
#define ARM64_DUP_V8B_GPR(d, n)        (0x0E010C00 | Rn(n) | Rd(d))

/* DUP Vd.2S, Vs.S[lane] */
#define ARM64_DUP_V2S_LANE(d, n, lane) (0x0E000400 | (((lane) * 8 + 4) << 16) | Rn(n) | Rd(d))

/* DUP Vd.4S, Vs.S[lane] */
#define ARM64_DUP_V4S_LANE(d, n, lane) (0x4E000400 | (((lane) * 8 + 4) << 16) | Rn(n) | Rd(d))

/* DUP Vd.2S, Wn */
#define ARM64_DUP_V2S_GPR(d, n) (0x0E040C00 | Rn(n) | Rd(d))

/* DUP Vd.4H, Wn */
#define ARM64_DUP_V4H_GPR(d, n) (0x0E020C00 | Rn(n) | Rd(d))

/* INS Vd.H[lane], Wn */
#define ARM64_INS_H(d, lane, n) (0x4E001C00 | (((lane) * 4 + 2) << 16) | Rn(n) | Rd(d))

/* INS Vd.S[lane], Wn */
#define ARM64_INS_S(d, lane, n) (0x4E001C00 | (((lane) * 8 + 4) << 16) | Rn(n) | Rd(d))

/* UMOV Wd, Vn.S[lane] */
#define ARM64_UMOV_W_S(d, n, lane) (0x0E003C00 | (((lane) * 8 + 4) << 16) | Rn(n) | Rd(d))

/* UMOV Wd, Vn.B[lane] */
#define ARM64_UMOV_W_B(d, n, lane) (0x0E003C00 | (((lane) * 2 + 1) << 16) | Rn(n) | Rd(d))

/* UMOV Wd, Vn.H[lane] */
#define ARM64_UMOV_W_H(d, n, lane) (0x0E003C00 | (((lane) * 4 + 2) << 16) | Rn(n) | Rd(d))

/* FMOV Sd, Wn */
#define ARM64_FMOV_S_W(d, n) (0x1E270000 | Rn(n) | Rd(d))

/* FMOV Wn, Sd */
#define ARM64_FMOV_W_S(d, n) (0x1E260000 | Rn(n) | Rd(d))

/* MOVI Vd.4H, #imm8 */
#define ARM64_MOVI_V4H(d, imm) (0x0F008400 | (((imm) & 0xE0) << 11) | (((imm) & 0x1F) << 5) | Rd(d))

/* MOVI Dd, #0x0000000000FFFFFF */
#define ARM64_MOVI_D_RGB_MASK(d) (0x2F00E4E0 | Rd(d))

/* MOVI Vd.4S, #0 */
#define ARM64_MOVI_V4S_ZERO(d) (0x4F000400 | Rd(d))

/* MOVI Vd.2D, #0 */
#define ARM64_MOVI_V2D_ZERO(d) (0x6F00E400 | Rd(d))

/* ========================================================================
 * Section 27: NEON Bitwise
 * ======================================================================== */
#define ARM64_AND_V(d, n, m) (0x4E201C00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_ORR_V(d, n, m) (0x4EA01C00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_EOR_V(d, n, m) (0x6E201C00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_BIC_V(d, n, m) (0x4E601C00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_BIT_V(d, n, m) (0x6EA01C00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_NOT_V(d, n)    (0x6E205800 | Rn(n) | Rd(d))

#define ARM64_NOT_V8B(d, n)  (0x2E205800 | Rn(n) | Rd(d))

/* BIC Vd.4H, #imm8 */
#define ARM64_BIC_V4H_IMM(d, imm) (0x2F009400 | (((imm) & 0xE0) << 11) | (((imm) & 0x1F) << 5) | Rd(d))

/* ========================================================================
 * Section 28: NEON Compare
 * ======================================================================== */
#define ARM64_CMEQ_V4H(d, n, m)    (0x2E608C00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_CMEQ_V2S(d, n, m)    (0x2EA08C00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_CMGT_V4H(d, n, m)    (0x0E603400 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_CMGT_V2S(d, n, m)    (0x0EA03400 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_CMHI_V4H(d, n, m)    (0x2E603400 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_CMGE_V4H(d, n, m)    (0x0E603C00 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_CMEQ_V4H_ZERO(d, n)  (0x0E609800 | Rn(n) | Rd(d))
#define ARM64_CMGT_V4H_ZERO(d, n)  (0x0E608800 | Rn(n) | Rd(d))

/* ========================================================================
 * Section 29: NEON Load / Store
 * ======================================================================== */

/* LDR St, [Xn, #off] */
#define ARM64_LDR_S(t, n, off) (0xBD400000 | OFFSET12_W(off) | Rn(n) | Rt(t))

/* STR St, [Xn, #off] */
#define ARM64_STR_S(t, n, off) (0xBD000000 | OFFSET12_W(off) | Rn(n) | Rt(t))

/* LDR Dt, [Xn, #off] -- 64-bit SIMD immediate offset */
#define ARM64_LDR_D(t, n, off) (0xFD400000 | OFFSET12_X(off) | Rn(n) | Rt(t))

/* TBL Vd.16B, {Vn.16B, Vn+1.16B}, Vm.16B / Vd.8B, {Vn.16B}, Vm.8B -- 0 for an index out of range */
#define ARM64_TBL2_16B(d, n, m) (0x4E002000 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_TBL1_8B(d, n, m)  (0x0E000000 | Rm(m) | Rn(n) | Rd(d))

/* UDOT Vd.4S, Vn.16B, Vm.4B[0] (FEAT_DotProd) */
#define ARM64_UDOT_4S_LANE0(d, n, m) (0x6F80E000 | Rm(m) | Rn(n) | Rd(d))

/* LDUR Dt, [Xn, #imm9] -- any offset up to 255 */
#define ARM64_LDUR_D(t, n, off) (0xFC400000 | (((off) & 0x1FF) << 12) | Rn(n) | Rt(t))

/* LDR St, [Xn, Wm, UXTW #2] */
#define ARM64_LDR_S_UXTW2(t, n, m) (0xBC605800 | Rm(m) | Rn(n) | Rt(t))

/* LDR Qt, [Xn, #off] -- 128-bit SIMD immediate offset */
#define ARM64_LDR_Q(t, n, off) (0x3DC00000 | OFFSET12_Q(off) | Rn(n) | Rt(t))

/* STR Dt, [Xn, #off] */
#define ARM64_STR_D(t, n, off) (0xFD000000 | OFFSET12_X(off) | Rn(n) | Rt(t))

/* STR Qt, [Xn, #off] */
#define ARM64_STR_Q(t, n, off) (0x3D800000 | OFFSET12_Q(off) | Rn(n) | Rt(t))

/* LDR St, [Xn, Xm, LSL #2] */
#define ARM64_LDR_S_REG_LSL2(t, n, m) (0xBC607800 | Rm(m) | Rn(n) | Rt(t))

/* LD1 {Vt.S}[1], [Xn] */
#define ARM64_LD1_S_LANE1(t, n) (0x0D409000 | Rn(n) | Rt(t))

/* LDR St, [Xn, Xm] */
#define ARM64_LDR_S_REG(t, n, m) (0xBC606800 | Rm(m) | Rn(n) | Rt(t))

/* LDR Dt, [Xn, Xm] */
#define ARM64_LDR_D_REG(t, n, m) (0xFC606800 | Rm(m) | Rn(n) | Rt(t))

/* LDR Dt, [Xn, Xm, LSL #3] */
#define ARM64_LDR_D_REG_LSL3(t, n, m) (0xFC607800 | Rm(m) | Rn(n) | Rt(t))

/* STR Ht, [Xn, Xm, LSL #1] */
#define ARM64_STR_H_REG_LSL1(t, n, m) (0x7C207800 | Rm(m) | Rn(n) | Rt(t))

/* LDR Qt, [Xn, Xm] */
#define ARM64_LDR_Q_REG(t, n, m) (0x3CE06800 | Rm(m) | Rn(n) | Rt(t))

/* LDR Qt, [Xn, Xm, LSL #4] */
#define ARM64_LDR_Q_REG_LSL4(t, n, m) (0x3CE07800 | Rm(m) | Rn(n) | Rt(t))

/* LD1 {Vt.H}[lane], [Xn] */
#define ARM64_LD1_H_LANE(t, lane, n) (0x0D404000 | (((lane) & 3) << 11) | ((((lane) & 4) >> 2) << 30) | Rn(n) | Rt(t))

/* LD1 {Vt.4S}, [Xn] */
#define ARM64_LD1_V4S(t, n) (0x4C407800 | Rn(n) | Rt(t))

/* ST1 {Vt.4S}, [Xn] */
#define ARM64_ST1_V4S(t, n) (0x4C007800 | Rn(n) | Rt(t))

/* ========================================================================
 * Section 30: Additional NEON Instructions
 * ======================================================================== */

/* UMOV Xd, Vn.D[1] */
#define ARM64_UMOV_X_D1(d, n) (0x4E183C00 | Rn(n) | Rd(d))

/* SMAX, SMIN Vd.2S, Vn.2S, Vm.2S */
#define ARM64_SMAX_V2S(d, n, m) (0x0EA06400 | Rm(m) | Rn(n) | Rd(d))
#define ARM64_SMIN_V2S(d, n, m) (0x0EA06C00 | Rm(m) | Rn(n) | Rd(d))

/* FMOV Xd, Dn */
#define ARM64_FMOV_X_D(d, n) (0x9E660000 | Rn(n) | Rd(d))

/* UCVTF Dd, Dn; SHL Dd, Dn, #imm; CMHI Dd, Dn, Dm */
#define ARM64_UCVTF_D(d, n)     (0x7E61D800 | Rn(n) | Rd(d))
#define ARM64_SHL_D(d, n, imm)  (0x5F005400 | ((64 + (imm)) << 16) | Rn(n) | Rd(d))
#define ARM64_CMHI_D(d, n, m)   (0x7EE03400 | Rm(m) | Rn(n) | Rd(d))

/* BIT Vd.8B, Vn.8B, Vm.8B -- take the bits of Vn that are set in Vm */
#define ARM64_BIT_V8B(d, n, m)  (0x2EA01C00 | Rm(m) | Rn(n) | Rd(d))

/* FMOV Dd, Xn */
#define ARM64_FMOV_D_X(d, n) (0x9E670000 | Rn(n) | Rd(d))

/* SADDLP Vd.2S, Vn.4H */
#define ARM64_SADDLP_2S_4H(d, n) (0x0E602800 | Rn(n) | Rd(d))

/* ========================================================================
 * Section 31: Struct Offset Constants
 * ======================================================================== */

/* voodoo_state_t offsets (base register: x0) */
#define STATE_OFFSET(field) ((int) offsetof(voodoo_state_t, field))

#define STATE_lod          STATE_OFFSET(lod)
#define STATE_fb_mem       STATE_OFFSET(fb_mem) /* aux_mem follows */
#define STATE_ib           STATE_OFFSET(ib) /* ig, ir and ia follow */
#define STATE_z            STATE_OFFSET(z)
#define STATE_tmu0_s       STATE_OFFSET(tmu0_s) /* tmu0_t follows */
#define STATE_tmu1_s       STATE_OFFSET(tmu1_s) /* tmu1_t follows */
#define STATE_tmu0_w       STATE_OFFSET(tmu0_w) /* tmu1_w, w and the counters follow */
#define STATE_x2           STATE_OFFSET(x2)
#define STATE_w_depth      STATE_OFFSET(w_depth)
#define STATE_real_y       STATE_OFFSET(real_y)
#define STATE_stipple      STATE_OFFSET(stipple)
#define STATE_tex_level    STATE_OFFSET(tex_level)
#define STATE_step_rgba    STATE_OFFSET(pixel_step_rgba)
#define STATE_step_stw     STATE_OFFSET(pixel_step_stw)
#define STATE_step_z       STATE_OFFSET(pixel_step_z)

/* voodoo_params_t offsets (base register: x1) */
#define PARAMS_dBdX         48  /* base of {dB,dG,dR,dA,dZ}dX block */
#define PARAMS_dZdX         64
#define PARAMS_dWdX         96
#define PARAMS_tmu0_dSdX   144
#define PARAMS_tmu0_dWdX   160
#define PARAMS_tmu1_dSdX   240
#define PARAMS_tmu1_dWdX   256
#define PARAMS_color0      304
#define PARAMS_color1      308
#define PARAMS_fogColor    324
#define PARAMS_fogTable    328  /* [64] array, stride 2 */
#define PARAMS_alphaMode   456
#define PARAMS_zaColor     460
#define PARAMS_chromaKey   476

/* TMU-indexed offset helpers */
#define STATE_tmu_lod(unit)      ((unit) ? STATE_OFFSET(tmu[1].lod) : STATE_OFFSET(tmu[0].lod))
#define STATE_lod_min_n(tmu)     (STATE_OFFSET(lod_min) + (tmu) * 4)
#define STATE_lod_max_n(tmu)     (STATE_OFFSET(lod_max) + (tmu) * 4)
#define STATE_lod_frac_n(tmu)    (STATE_OFFSET(lod_frac) + (tmu) * 4)

#define PARAMS_tmu_dSdX(tmu)     ((tmu) ? PARAMS_tmu1_dSdX : PARAMS_tmu0_dSdX)
#define PARAMS_tmu_dWdX(tmu)     ((tmu) ? PARAMS_tmu1_dWdX : PARAMS_tmu0_dWdX)

/* ========================================================================
 * Compile-time verification of struct offset constants
 * ======================================================================== */
#define VOODOO_ASSERT_OFFSET(type, field, expected)                            \
    _Static_assert(offsetof(type, field) == (expected),                        \
                   "offsetof(" #type ", " #field ") != " #expected)

VOODOO_ASSERT_OFFSET(voodoo_params_t, dBdX,            PARAMS_dBdX);
VOODOO_ASSERT_OFFSET(voodoo_params_t, dZdX,            PARAMS_dZdX);
VOODOO_ASSERT_OFFSET(voodoo_params_t, dWdX,            PARAMS_dWdX);
VOODOO_ASSERT_OFFSET(voodoo_params_t, tmu[0].dSdX,     PARAMS_tmu0_dSdX);
VOODOO_ASSERT_OFFSET(voodoo_params_t, tmu[0].dWdX,     PARAMS_tmu0_dWdX);
VOODOO_ASSERT_OFFSET(voodoo_params_t, tmu[1].dSdX,     PARAMS_tmu1_dSdX);
VOODOO_ASSERT_OFFSET(voodoo_params_t, tmu[1].dWdX,     PARAMS_tmu1_dWdX);
VOODOO_ASSERT_OFFSET(voodoo_params_t, color0,          PARAMS_color0);
VOODOO_ASSERT_OFFSET(voodoo_params_t, color1,          PARAMS_color1);
VOODOO_ASSERT_OFFSET(voodoo_params_t, fogColor,        PARAMS_fogColor);
VOODOO_ASSERT_OFFSET(voodoo_params_t, fogTable[0],     PARAMS_fogTable);
VOODOO_ASSERT_OFFSET(voodoo_params_t, alphaMode,       PARAMS_alphaMode);
VOODOO_ASSERT_OFFSET(voodoo_params_t, zaColor,         PARAMS_zaColor);
VOODOO_ASSERT_OFFSET(voodoo_params_t, chromaKey,       PARAMS_chromaKey);

/* The instruction macros cut off an offset that does not fit, without a message */
#define VOODOO_ASSERT_STATE(cond) _Static_assert(cond, "voodoo_state_t does not suit the generated code: " #cond)

/* Ranges of LDP: X registers, Q registers */
VOODOO_ASSERT_STATE(STATE_fb_mem <= 504);
VOODOO_ASSERT_STATE(STATE_tmu0_w <= 1008 && STATE_step_stw + 32 <= 1008);
/* Range of LDUR */
VOODOO_ASSERT_STATE(STATE_lod_min_n(1) <= 255 && STATE_lod_max_n(1) <= 255);
/* Alignment of the Q registers */
VOODOO_ASSERT_STATE(!(STATE_tmu0_s & 15) && !(STATE_step_rgba & 15) && !(STATE_step_stw & 15));
/* What is loaded together */
VOODOO_ASSERT_STATE(STATE_OFFSET(aux_mem) == STATE_fb_mem + 8);
VOODOO_ASSERT_STATE(STATE_OFFSET(ig) == STATE_ib + 4 && STATE_OFFSET(ir) == STATE_ib + 8 && STATE_OFFSET(ia) == STATE_ib + 12);
VOODOO_ASSERT_STATE(STATE_OFFSET(tmu0_t) == STATE_tmu0_s + 8 && STATE_OFFSET(tmu1_t) == STATE_tmu1_s + 8);
VOODOO_ASSERT_STATE(STATE_OFFSET(tmu1_w) == STATE_tmu0_w + 8 && STATE_OFFSET(w) == STATE_tmu0_w + 16);

/* ========================================================================
 * NEON Lookup Tables
 * ========================================================================
 *
 * On x86-64, these are __m128i vectors loaded with _mm_set_epi32().
 * On ARM64, we store them as arrays of uint16_t[8] (128 bits).
 * The JIT code loads them with LDR Q (128-bit) or LDR D (64-bit).
 * Only the low 64 bits (4 x uint16_t) are significant for most tables.
 *
 * alookup[c]        -- {c, c, c, c} as 4 x uint16 (low 64 bits).
 *                      Used to scale a 4-component BGRA vector by alpha value c.
 *                      alookup[c+1] is used as the rounding adjustment.
 *
 * aminuslookup[c]   -- {255-c, 255-c, 255-c, 255-c} as 4 x uint16.
 *                      Used for (1 - alpha) blend factors.
 *
 * bilinear_lookup[c*2], bilinear_lookup[c*2+1] -- the bilinear weights d0 to d3 for
 *                      index c = (frac_t << 4) | frac_s, 32 bytes together.
 *                      Without the dot product instruction: {d0 x4, d1 x4} for the
 *                      upper row and {d2 x4, d3 x4} for the lower one, as halfwords.
 *                      With it: 4 x uint32 the sums start from, and u32[0] = the four
 *                      weights as bytes. 256, the one weight of c = 0, does not fit:
 *                      (255 * texel + 255) >> 8 is the texel, too.
 *
 * ======================================================================== */

typedef union {
    uint16_t u16[8];
    uint32_t u32[4];
    uint64_t u64[2];
} voodoo_neon_reg_t;

/* The dither tables of the interpreter are (k * c - (c >> 4) + (c >> q) + d) >> 4 with
 * k = 2, q = 7 for red and blue and k = 4, q = 6 for green. This is d, for 2x2 and 4x4,
 * by y & 3 and x & 3, for the four colours, twice to load it from any x on. */
static uint8_t dither_add[2][4][8][4];

static voodoo_neon_reg_t alookup[257];
static voodoo_neon_reg_t aminuslookup[256];
static voodoo_neon_reg_t bilinear_lookup[256 * 2];

/* Whether the bilinear filter uses the dot product instruction */
#ifndef VOODOO_ARM64_DOTPROD
#    ifdef __ARM_FEATURE_DOTPROD
#        define VOODOO_ARM64_DOTPROD 1
#    else
#        define VOODOO_ARM64_DOTPROD 0
#    endif
#endif

/* The bytes of two rows with two texels each by colour, and bits 8-15 of the four sums */
static const uint8_t bilinear_dot_order[2][16] = {
    { 0, 4, 16, 20, 1, 5, 17, 21, 2, 6, 18, 22, 3, 7, 19, 23 },
    { 1, 5, 9, 13, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
};

/* By the 8 bits below the highest bit h of an x: log2(x) in 8.8 fixed point, less
 * W_RECIPROCAL_LOG2_OFFSET, plus 63 - h (the number of leading zeros) */
static uint16_t reciprocal_log2[256];

/*
 * ========================================================================
 * TEXTURE FETCH (one TMU -- Texture Mapping Unit)
 * ========================================================================
 * Texture mapping is the process of "painting" a 2D image onto a 3D
 * triangle. For each pixel of the triangle on screen, the GPU needs to
 * figure out which texel (texture pixel) corresponds to that screen pixel,
 * read the texel's color, and pass it to the color combine stage.
 *
 * The Voodoo performs this in several steps:
 *
 * 1. PERSPECTIVE CORRECTION
 *    The texture coordinates (S, T) are stored as S/W and T/W to allow
 *    perspective-correct interpolation. The GPU divides by W at each pixel
 *    to recover the true (S, T). Without this division, textures appear to
 *    "swim" and warp incorrectly on angled surfaces.
 *
 * 2. LOD (Level of Detail) CALCULATION
 *    Textures are stored as a mipmap pyramid -- the same image at multiple
 *    resolutions (256x256, 128x128, 64x64, ...). The GPU picks the mipmap
 *    level where one texel roughly equals one screen pixel. This prevents
 *    aliasing (shimmering) on distant surfaces and is faster because smaller
 *    textures have better cache behavior. LOD is computed from the W value.
 *
 * 3. TEXTURE ADDRESS GENERATION
 *    Convert the floating-point (S, T) into integer texel coordinates,
 *    apply mirror/clamp wrapping modes, and compute the memory address.
 *
 * 4. TEXEL LOOKUP
 *    Read the texel from the texture memory. Two modes:
 *    - Point sampling: read one texel (nearest to the computed coordinate).
 *      Fast but blocky when the texture is magnified.
 *    - Bilinear filtering: read 4 neighboring texels and blend them based
 *      on the fractional position between them. Smooth but 4x the memory
 *      reads. The blend weights are precomputed in bilinear_lookup[].
 *
 * 5. DUAL-TMU COMBINE (if two texture units are active)
 *    The Voodoo 2 has two TMUs that each fetch a texel independently.
 *    Their results are combined using a configurable equation (e.g.,
 *    multiply for lightmapping, add for glow effects). This combine
 *    happens after both TMUs have fetched their texels.
 * ======================================================================== */

/* W's depth is a 4-bit exponent, 15 minus the number of the highest set bit of W's
 * integer part, and 12 bits of the inverted mantissa, plus 1. A double has the same
 * bits: for 1 <= W >> 16 the depth is W_DEPTH_BASE - (bits of (double) (W << 16) >> 40),
 * which is not above 0 once W needs more than 32 bits. The shift drops the bits from 48 on. */
#define W_DEPTH_BASE        ((1023 + 32 + 16) << 12)
#define W_DEPTH_SMALL_LIMIT (1ULL << 32)       /* W << 16 of W = 0x10000 */
#define W_DEPTH_SMALL       (0x1ffffULL << 16) /* gives 0xF001, the depth of all below */

/* The code of rare cases goes behind the pixel loop:
 *  - The bilinear filter needs the texel right of the sampled one. At the edge
 *    of the texture that one is not next to it in memory.
 *  - A clamped T outside of the texture or in its last row.
 *  - W is zero or negative. */
typedef struct voodoo_arm64_edge_t {
    int branch_pos;
    int return_pos;
    int t_branch_pos;
    int t_return_pos;
    int w_branch_pos;
    int w_return_pos;
} voodoo_arm64_edge_t;

/* Both units have the same W on every pixel, as in most games */
static inline int
voodoo_arm64_same_w(const voodoo_params_t *params, const voodoo_state_t *state)
{
    return state->tmu[0].base_w == state->tmu[1].base_w && params->tmu[0].dWdX == params->tmu[1].dWdX && params->tmu[0].dWdY == params->tmu[1].dWdY;
}

/* S and T are 32-bit values with this many more bits below them. The products with
 * 1 / W have 30. When clamping, the sign counts and has to be the highest bit. */
static inline int
voodoo_arm64_coord_shift(const voodoo_params_t *params)
{
    return ((params->textureMode[0] | params->textureMode[1]) & (TEXTUREMODE_TCLAMPS | TEXTUREMODE_TCLAMPT)) ? 32 : 30;
}

/* ========================================================================
 * voodoo_codegen_texture_levels() -- fill state->tex_level[] for a triangle
 *
 * With high = voodoo_arm64_coord_shift(), the stored mip level
 * l = tex_lod[], which differs from the index for split (odd/even levels on
 * different TMUs) textures, gives:
 *   shift     = high + l, leaves the texel number and a 4-bit fraction
 *   row_shift = high + 4 + l less the shift of a row number to its offset in
 *               bytes, 8 - l + 2
 * The masks are offsets in bytes, too. layout has shift in bits 0-7, row_shift
 * in 8-15, w_mask in 16-31 and h_mask in 32-63.
 * ======================================================================== */
static inline void
voodoo_codegen_texture_levels(const voodoo_params_t *params, voodoo_state_t *state)
{
    const int high = voodoo_arm64_coord_shift(params);

    if (!(params->fbzColorPath & FBZCP_TEXTURE_ENABLED))
        return;

    for (int tmu = 0; tmu < 2; tmu++) {
        const int first = state->lod_min[tmu] >> 8;
        const int last  = state->lod_max[tmu] >> 8;

        for (int c = (first < last) ? first : last; c <= ((first < last) ? last : first); c++) {
            const int level = params->tex_lod[tmu][c];

            state->tex_level[c][tmu].texels = state->tex[tmu][c];
            state->tex_level[c][tmu].layout = (uint64_t) (high + level) | ((uint64_t) (high - 6 + 2 * level) << 8)
                | ((uint64_t) params->tex_w_mask[tmu][c] << (16 + 2)) | ((uint64_t) (uint32_t) (params->tex_h_mask[tmu][c] << (10 - level)) << 32);
        }
    }
}

_Static_assert(sizeof(((voodoo_state_t *) 0)->tex_level[0]) == 32, "The code scales the LOD by 32");
_Static_assert(offsetof(voodoo_state_t, tex_level) < 4096, "The offset has to fit into an ADD");

/* ========================================================================
 * codegen_texture_lod() -- perspective division and LOD
 *
 * From W in x7:
 *   x2      = (1 << 48) / W, or 1 << 48 if W is zero, << (high - 30)
 *   x10     = the clamped LODs in 8.8 fixed point, two 32-bit lanes
 * lane_tmu is the unit of the lower lane. Without the code for W <= 0, which
 * codegen_texture_rare() emits.
 * ======================================================================== */
static inline int
codegen_texture_lod(uint8_t *code_block, int block_pos, int high, int lane_tmu, const int vec_lod[3], voodoo_arm64_edge_t *edge)
{
    int vec_min = vec_lod[1];
    int vec_max = vec_lod[2];

    addlong(ARM64_CMP_IMM_X(7, 0));
    edge->w_branch_pos = block_pos;
    addlong(ARM64_BCOND_PLACEHOLDER(COND_LE));
    addlong(ARM64_SDIV_X(2, 22, 7));

    /* w11 = log2(x2), see reciprocal_log2[] */
    addlong(ARM64_CLZ_X(10, 2));
    addlong(ARM64_LSL_REG_X(11, 2, 10));
    addlong(ARM64_UBFX_X(11, 11, 55, 8));
    addlong(ARM64_LDRH_REG_LSL1(11, 19, 11));
    addlong(ARM64_SUB_REG_LSL(11, 11, 10, 8));
    if (high > 30)
        addlong(ARM64_LSL_IMM_X(2, 2, 2));
    edge->w_return_pos = block_pos;

    /* LOD base + log2, not below lod_min, then not above lod_max */
    addlong(ARM64_DUP_V2S_GPR(0, 11));
    addlong(ARM64_ADD_V2S(0, 0, vec_lod[0]));
    if (vec_min < 0) { /* no register was left; the upper lane counts for TMU 0 only */
        vec_min = 1;
        addlong(ARM64_LDUR_D(1, 0, STATE_lod_min_n(lane_tmu)));
    }
    addlong(ARM64_SMAX_V2S(0, 0, vec_min));
    if (vec_max < 0) {
        vec_max = 1;
        addlong(ARM64_LDUR_D(1, 0, STATE_lod_max_n(lane_tmu)));
    }
    addlong(ARM64_SMIN_V2S(0, 0, vec_max));
    addlong(ARM64_FMOV_X_D(10, 0));

    return block_pos;
}

/* ========================================================================
 * codegen_texture_fetch() -- emit the texel fetch of one TMU
 *
 * x86-64 ref: codegen_texture_fetch() in the x86-64 header
 *
 * other_unit is set when both TMUs are sampled; TMU1 comes first then and
 * leaves x2 and x3 to TMU0 if both have the same W.
 *
 * On exit: v<dest> = the texel (packed BGRA32); v0, v1, v16 and v17 are overwritten
 *
 * Register plan:
 *   x3 or x14 = the mip level, state->tex_level[LOD][tmu] for TMU 0
 *   x4 = S, x5 = T, x10 and x13 = what is added to them, x12 = texels
 *   x16 = shift, x7 = row_shift (in the lowest 6 bits), w15 = w_mask, w11 = h_mask
 *   w17 = offset into bilinear_lookup
 *   x5/x10 = offsets of the two rows, x4 = offset of S
 * ======================================================================== */
static inline int
codegen_texture_fetch(uint8_t *code_block, voodoo_t *voodoo, voodoo_params_t *params, voodoo_state_t *state, int block_pos, int tmu, int other_unit, int same_w, const int vec_lod[3], const int vec_dot[2], int dest, voodoo_arm64_edge_t *edge)
{
    const int perspective = params->textureMode[tmu] & 1;
    const int bilinear    = voodoo->bilinear_enabled && (params->textureMode[tmu] & 6);
    const int mirror_s    = params->tLOD[tmu] & LOD_TMIRROR_S;
    const int mirror_t    = params->tLOD[tmu] & LOD_TMIRROR_T;
    const int high        = voodoo_arm64_coord_shift(params);
    const int half        = 1 << (high - 1 - 16); /* in bits 16-31, where -half a texel is 0 */
    const int one_add     = perspective && bilinear && !mirror_s && !mirror_t;
    const int level       = tmu ? 14 : 3;
    const int level_tmu   = tmu * 16;
    const int lod_used    = (params->textureMode[tmu] & TEXTUREMODE_TRILINEAR)
        || (tmu ? (tc_mselect_1 == TC_MSELECT_DETAIL || tca_mselect_1 == TCA_MSELECT_DETAIL)
                : (tc_mselect == TC_MSELECT_DETAIL || tca_mselect == TCA_MSELECT_DETAIL));

    if (!perspective) {
        /* No perspective correction: LOD = lod_min */
        addlong(ARM64_LDR_W(10, 0, STATE_lod_min_n(tmu)));
        addlong(ARM64_UBFX(10, 10, 8, 4));
        addlong(ARM64_ADD_REG_X_LSL(level, 23, 10, 5));
    } else if (tmu || !same_w) {
        if (tmu)
            addlong(ARM64_UMOV_X_D1(7, 21));
        else
            addlong(ARM64_FMOV_X_D(7, 21));
        block_pos = codegen_texture_lod(code_block, block_pos, high, other_unit ? 0 : tmu, vec_lod, edge);

        for (int unit = 1; unit >= 0; unit--) {
            const int lane          = other_unit ? unit : 0;
            const int lod_frac_used = unit ? (tc_mselect_1 == TC_MSELECT_LOD_FRAC || tca_mselect_1 == TCA_MSELECT_LOD_FRAC)
                                           : (tc_mselect == TC_MSELECT_LOD_FRAC || tca_mselect == TCA_MSELECT_LOD_FRAC);

            if (unit != tmu && !same_w)
                continue;
            /* lod_frac[tmu] = lod & 0xff: the LOD_FRAC trilinear blend weight */
            if (lod_frac_used) {
                addlong(ARM64_UBFX_X(11, 10, lane * 32, 8));
                addlong(ARM64_STR_W(11, 0, STATE_lod_frac_n(unit)));
            }
            /* The integer LOD */
            addlong(ARM64_UBFX_X(11, 10, lane * 32 + 8, 4));
            addlong(ARM64_ADD_REG_X_LSL(unit ? 14 : 3, 23, 11, 5));
        }
    }

    /* For the TMU combine */
    if (lod_used) {
        addlong(ARM64_SUB_REG_X(10, level, 23));
        addlong(ARM64_LSR_IMM_X(10, 10, 5));
        addlong(ARM64_STR_W(10, 0, STATE_lod));
    }

    /* One load of 64 bits is cheaper than four of 32 */
    addlong(ARM64_LDP_OFF_X(12, 16, level, level_tmu));
    addlong(ARM64_LSR_IMM_X(7, 16, 8));
    addlong(ARM64_UBFX(15, 16, 16, 16));
    addlong(ARM64_LSR_IMM_X(11, 16, 32));
    /* x13 = -half a texel, x10 = 0.5. If possible both are in x13; a mirrored
     * coordinate is inverted between the two. */
    if (bilinear)
        addlong(ARM64_LSL_REG_X(13, 24, 16));
    if (one_add)
        addlong(ARM64_MOVK_X(13, half, 1));
    else if (perspective)
        addlong(ARM64_MOVZ_X_HW(10, half, 1));

    /* S and T in x4 and x5: ((S >> 14) * (x2 >> (high - 30))) >> 30, both shifts
     * rounding, or S >> 28 */
    addlong(perspective ? ARM64_SRSHR_V2D(0, 19 + tmu, 14) : ARM64_SHL_V2D(0, 19 + tmu, high - 28));
    addlong(ARM64_FMOV_X_D(4, 0));
    addlong(ARM64_UMOV_X_D1(5, 0));
    for (int coord = 0; coord < 2; coord++) {
        const int reg    = 4 + coord;
        const int mirror = coord ? mirror_t : mirror_s;

        if (perspective)
            addlong(ARM64_MADD_X(reg, reg, 2, one_add ? 13 : 10));
        /* Mirror: invert if bit 12 is set */
        if (mirror) {
            int mirror_skip = block_pos;
            addlong(ARM64_TBZ_PLACEHOLDER(reg, high + 12));
            addlong(ARM64_MVN_X(reg, reg));
            PATCH_FORWARD_TBxZ(mirror_skip);
        }
        if (bilinear && !one_add)
            addlong(ARM64_ADD_REG_X(reg, reg, 13));
    }

    if (bilinear) {
        /* Bilinear filtered texture lookup */
        addlong(ARM64_ASR_REG_X(4, 4, 16));
        addlong(ARM64_ASR_REG_X(10, 5, 16));
        addlong(ARM64_ASR_REG_X(5, 5, 7));

        /* w17 = (frac_t << 4 | frac_s) * 32, the offset into bilinear_lookup */
        addlong(ARM64_UBFIZ(17, 4, 5, 4));
        addlong(ARM64_BFI(17, 10, 9, 4));

        /* w5 = the row of T, w10 = the one of T + 1: -h_mask is one row more, modulo
         * the height */
        if (state->clamp_t[tmu]) {
            addlong(ARM64_CMP_REG_X(5, 11));
            edge->t_branch_pos = block_pos;
            addlong(ARM64_BCOND_PLACEHOLDER(COND_CS));
        }
        addlong(ARM64_AND_REG(5, 5, 11));
        addlong(ARM64_SUB_REG(10, 5, 11));
        addlong(ARM64_AND_REG(10, 10, 11));
        edge->t_return_pos = block_pos;

        if (state->clamp_s[tmu]) {
            addlong(ARM64_ASR_IMM(4, 4, 4));
            addlong(ARM64_CMP_REG_LSR(4, 15, 2));
            edge->branch_pos = block_pos;
            addlong(ARM64_BCOND_PLACEHOLDER(COND_CS));
            addlong(ARM64_ADD_REG_X_UXTW(12, 12, 4, 2));
        } else {
            addlong(ARM64_AND_REG_LSR(4, 15, 4, 2));
            addlong(ARM64_CMP_REG(4, 15));
            edge->branch_pos = block_pos;
            addlong(ARM64_BCOND_PLACEHOLDER(COND_EQ));
            addlong(ARM64_ADD_REG_X(12, 12, 4));
        }

        /* v0 = two texels of row T, v1 = two of row T1 */
        addlong(ARM64_LDR_D_REG(0, 12, 5));
        addlong(ARM64_LDR_D_REG(1, 12, 10));
        edge->return_pos = block_pos;

        addlong(ARM64_ADD_REG_X(11, 25, 17));
        if (vec_dot[0]) {
            /* See bilinear_lookup[] */
            addlong(ARM64_LDR_Q(17, 11, 0));
            addlong(ARM64_LDR_S(16, 11, 16));
            addlong(ARM64_TBL2_16B(0, 0, vec_dot[0]));
            addlong(ARM64_UDOT_4S_LANE0(17, 0, 16));
            addlong(ARM64_TBL1_8B(dest, 17, vec_dot[1]));
            return block_pos;
        }

        /* Unpack bytes to 16-bit, multiply by the weights and sum the rows.
         * bilinear_lookup (x25) has {d0 x4, d1 x4}, {d2 x4, d3 x4} per index. */
        addlong(ARM64_UXTL_8H_8B(0, 0));
        addlong(ARM64_UXTL_8H_8B(1, 1));
        addlong(ARM64_LDP_Q(16, 17, 11, 0));
        addlong(ARM64_MUL_V8H(0, 0, 16));
        addlong(ARM64_MLA_V8H(0, 1, 17));

        /* Add the two halves (left and right texel) and keep the high bytes:
         * the weights sum to 256 */
        addlong(ARM64_EXT_16B(1, 0, 0, 8));
        addlong(ARM64_ADDHN_8B_8H(dest, 0, 1));
    } else {
        /* Point-sampled texture lookup. The shifts are unsigned: when clamping,
         * a negative coordinate is a large one */
        addlong(ARM64_LSR_REG_X(4, 4, 16));
        addlong(ARM64_LSR_REG_X(5, 5, 7));

        if (state->clamp_s[tmu]) {
            addlong(ARM64_LSR_IMM(15, 15, 2));
            addlong(ARM64_LSR_IMM(4, 4, 4));
            addlong(ARM64_CMP_REG(4, 15));
            addlong(ARM64_CSEL(4, 15, 4, COND_CS));
            addlong(ARM64_LSL_IMM(4, 4, 2));
        } else
            addlong(ARM64_AND_REG_LSR(4, 15, 4, 2));
        if (state->clamp_t[tmu]) {
            addlong(ARM64_CMP_REG_X(5, 11));
            addlong(ARM64_CSEL_X(5, 11, 5, COND_CS));
        }
        addlong(ARM64_AND_REG(5, 5, 11));

        addlong(ARM64_ADD_REG_X(12, 12, 5));
        addlong(ARM64_LDR_S_REG(dest, 12, 4));
    }

    return block_pos;
}

/* The rare cases of a fetch, see voodoo_arm64_edge_t. */
static inline int
codegen_texture_rare(uint8_t *code_block, voodoo_state_t *state, int block_pos, int high, int tmu, const voodoo_arm64_edge_t *edge)
{
    int32_t return_offset;

    if (edge->w_branch_pos) {
        int div_skip_pos;

        PATCH_FORWARD_BCOND(edge->w_branch_pos);
        addlong(ARM64_MOV_REG_X(2, 22));
        div_skip_pos = block_pos;
        addlong(ARM64_CBZ_X_PLACEHOLDER(7));
        addlong(ARM64_SDIV_X(2, 22, 7));
        PATCH_FORWARD_CBxZ(div_skip_pos);

        /* w12 = 63 - CLZ(x2) = position of the highest bit, w11 = the 8 bits below it. Of a
         * negative x2 only the highest one counts. */
        addlong(ARM64_CLZ_X(10, 2));
        addlong(ARM64_MOVZ_W(11, 63));
        addlong(ARM64_SUB_REG(12, 11, 10));
        addlong(ARM64_LSL_IMM_X(11, 2, 8));
        addlong(ARM64_LSR_REG_X(11, 11, 12));
        addlong(ARM64_UXTB(11, 11));
        addlong(ARM64_LDRH_REG_LSL1(11, 19, 11));
        addlong(ARM64_SUB_REG_LSL(11, 11, 10, 8));
        if (high > 30)
            addlong(ARM64_LSL_IMM_X(2, 2, 2));
        return_offset = edge->w_return_pos - block_pos;
        addlong(ARM64_B(return_offset));
    }

    if (edge->t_branch_pos) {
        PATCH_FORWARD_BCOND(edge->t_branch_pos);
        /* x10 = T + 1: a row is 1 << (10 - l) = 1 << (42 - w16) bytes */
        addlong(ARM64_MOVZ_W(13, 42));
        addlong(ARM64_SUB_REG(13, 13, 16)); /* a shift takes the lowest 5 bits */
        addlong(ARM64_MOVZ_W(10, 1));
        addlong(ARM64_LSL_REG(10, 10, 13));
        addlong(ARM64_ADD_REG_X(10, 10, 5));
        for (int reg = 5; reg <= 10; reg += 5) {
            addlong(ARM64_BIC_REG_X_ASR(reg, reg, reg, 63)); /* zero if negative */
            addlong(ARM64_CMP_REG_X(reg, 11));
            addlong(ARM64_CSEL_X(reg, 11, reg, COND_HI));
            addlong(ARM64_AND_REG(reg, reg, 11));
        }
        return_offset = edge->t_return_pos - block_pos;
        addlong(ARM64_B(return_offset));
    }

    if (edge->branch_pos) {
        PATCH_FORWARD_BCOND(edge->branch_pos);
        if (state->clamp_s[tmu]) {
            /* Both S are the same texel, 0 or tex_w_mask */
            addlong(ARM64_LSR_IMM(15, 15, 2));
            addlong(ARM64_BIC_REG_ASR(4, 4, 4, 31));
            addlong(ARM64_CMP_REG(4, 15));
            addlong(ARM64_CSEL(4, 15, 4, COND_CS));
            addlong(ARM64_ADD_REG_X_UXTW(12, 12, 4, 2));
            addlong(ARM64_LDR_S_REG(0, 12, 5));
            addlong(ARM64_LDR_S_REG(1, 12, 10));
            addlong(ARM64_DUP_V2S_LANE(0, 0, 0));
            addlong(ARM64_DUP_V2S_LANE(1, 1, 0));
        } else {
            /* S + 1 wraps to 0 */
            addlong(ARM64_ADD_REG_X(13, 12, 4));
            addlong(ARM64_LDR_S_REG(0, 13, 5));
            addlong(ARM64_LDR_S_REG(1, 13, 10));
            addlong(ARM64_ADD_REG_X(13, 12, 5));
            addlong(ARM64_ADD_REG_X(10, 12, 10));
            addlong(ARM64_LD1_S_LANE1(0, 13));
            addlong(ARM64_LD1_S_LANE1(1, 10));
        }
        return_offset = edge->return_pos - block_pos;
        addlong(ARM64_B(return_offset));
    }

    return block_pos;
}

/* For trilinear blending w5 and w6 = 0xff or 0, what the factors of colour and alpha
 * are inverted with: odd levels need the opposite of the even ones. */
static inline int
codegen_trilinear_masks(uint8_t *code_block, int block_pos, int reverse, int alpha_reverse)
{
    addlong(ARM64_LDR_W(4, 0, STATE_lod));
    addlong(ARM64_AND_MASK(4, 4, 1));
    addlong(ARM64_LSL_IMM(5, 4, 8));
    addlong(ARM64_SUB_REG(5, 5, 4));
    if (!alpha_reverse)
        addlong(ARM64_EOR_MASK(6, 5, 8));
    else
        addlong(ARM64_MOV_REG(6, 5));
    if (!reverse)
        addlong(ARM64_EOR_MASK(5, 5, 8));

    return block_pos;
}

/* v<dest> = v<a> * (v<m> + 1) >> 8 for the bytes of packed colours; with an inverted
 * m the factor is 256 - m. The result is at most a, so nothing has to be clamped.
 * v16 is overwritten. */
static inline int
codegen_scale_bytes(uint8_t *code_block, int block_pos, int dest, int a, int m, int invert)
{
    if (invert) {
        addlong(ARM64_NOT_V8B(16, m));
        m = 16;
    }
    addlong(ARM64_UMULL_8H_8B(16, a, m));
    addlong(ARM64_UADDW_8H_8B(16, 16, a));
    addlong(ARM64_SHRN_8B(dest, 16, 8));

    return block_pos;
}

/* The multiplication of the alpha blending: (p + 1 + (p >> 8)) >> 8. The product p is
 * in v<p>, v<one> = {1,1,1,1} if there was a register left for it. */
static inline int
codegen_blend_round(uint8_t *code_block, int block_pos, int dest, int p, int one)
{
    if (one < 0) {
        one = 16;
        addlong(ARM64_MOVI_V4H(16, 1));
    }
    addlong(ARM64_USRA_V8H(p, p, 8));
    addlong(ARM64_ADDHN_8B_8H(dest, p, one));

    return block_pos;
}

/* ========================================================================
 * voodoo_generate() -- emit ARM64 JIT code for the pixel pipeline
 *
 * Emits ARM64 JIT code for the complete pixel pipeline (Phases 1-6).
 * The generated function signature:
 *   uint8_t (*voodoo_draw)(voodoo_state_t *state, voodoo_params_t *params,
 *                          int x, int real_y)
 *
 * On AArch64 (AAPCS64): x0=state, x1=params, x2=x, x3=real_y
 * ======================================================================== */
static inline int
voodoo_generate(uint8_t *code_block, voodoo_t *voodoo, voodoo_params_t *params, voodoo_state_t *state, int depthop)
{
    /*
     * Pipeline overview (matches GPU hardware stages):
     *
     *  PROLOGUE         -- save callee-saved regs, load pinned regs
     *  PHASE 2: STIPPLE -- optional 32-bit pattern or rotating stipple reject
     *  PHASE 2: TILED X -- compute the tiled x if only one buffer is tiled
     *  PHASE 2: W-DEPTH -- convert W to depth value (from the bits of a double)
     *  PHASE 2: Z-DEPTH -- compute depth from state->z (if not W-buffer)
     *  PHASE 2: DEPTH TEST  -- 8 comparison ops, skip on fail
     *  PHASE 3: TEXTURE FETCH -- LOD, perspective div, bilinear or point sample
     *  PHASE 3: TMU COMBINE -- dual-TMU tc/tca combine (if enabled)
     *  PHASE 4: COLOR COMBINE -- chroma key, cother/clocal, cc_mselect/multiply
     *  PHASE 4: ALPHA COMBINE -- a_other/a_local, cca_mselect/multiply
     *  PHASE 5: FOG        -- constant, W-table, Z, or alpha fog
     *  PHASE 5: ALPHA TEST -- 8 comparison ops, skip on fail
     *  PHASE 5: ALPHA BLEND -- src/dst AFUNC multiply, sum, pack
     *  PHASE 6: DEPTH WRITE (alpha path) -- write blended alpha to aux_mem
     *  PHASE 6: FB WRITE   -- dither or shift-pack RGB565, write to fb_mem
     *  PHASE 6: DEPTH WRITE (Z path)    -- write new_depth to aux_mem
     *  SKIP PATCH POINTS -- z_skip, a_skip, chroma_skip, stipple_skip targets
     *  PER-PIXEL INCREMENTS -- ib/ig/ir/ia, z, tmu s/t/w, pixel/texel counts
     *  X INCREMENT + LOOP BACK
     *  EPILOGUE -- restore callee-saved regs, RET
     *
     * NOTE ON VARIABLE SCOPE:
     * This header is #include'd inside voodoo_draw_triangle() in
     * vid_voodoo_render.c. Many variables used below are NOT declared in
     * this file -- they are locals or macros from the enclosing function:
     *   - tc_*, tca_*, cc_*, cca_*: texture/color combine mode bits
     *   - a_sel, alpha_func, src_afunc, dest_afunc: alpha pipeline config
     *   - _rgb_sel, dither, dither2x2: color select and dither config
     *   - depthop: depth comparison function
     *   - rgb565: external lookup tables (vid_voodoo_render.c)
     * This is the same pattern as the x86-64 codegen header.
     */

    int block_pos        = 0;
    int z_skip_pos       = 0;
    int a_skip_pos       = 0;
    int amask_skip_pos   = 0;
    int stipple_skip_pos = 0;
    int chroma_skip_pos  = 0;
    int loop_jump_pos    = 0;
    int alpha_used       = (params->alphaMode & ((1 << 0) | (1 << 4))) && voodoo_codegen_alpha_used(params);
    int tex_alpha_used   = voodoo_codegen_tex_alpha_used(params);
    /* TMU0 can take TMU1's alpha for its own or as the factor for the colour */
    int tex_alpha_used_1 = tex_alpha_used || tc_mselect == TC_MSELECT_AOTHER;

    voodoo_arm64_edge_t edge[2] = { 0 };

    arm64_codegen_begin_emit();

    /* Early-return checks: if DEPTHOP_NEVER or AFUNC_NEVER, every pixel
     * is unconditionally rejected, so we emit a bare RET and return from
     * voodoo_generate() before the prologue has saved any registers.
     * This avoids the ABI violation that would occur if we emitted RET
     * after the prologue (corrupted SP/LR/callee-saved registers). */
    if ((params->fbzMode & FBZ_DEPTH_ENABLE) && (depthop == DEPTHOP_NEVER)) {
        addlong(ARM64_RET);
        return block_pos;
    }
    if ((params->alphaMode & 1) && (alpha_func == AFUNC_NEVER)) {
        addlong(ARM64_RET);
        return block_pos;
    }

    /* The tables this block looks into, with their registers. A block is called for
     * every few pixels, so it saves and loads only what it needs. */
    int      saved_regs[12];
    int      saved_count = 0;
    int      const_regs[12];
    uint64_t const_values[12];
    int      const_count = 0;
    int      vec_const_regs[6];
    uint64_t vec_const_values[6];
    int      vec_const_count = 0;
    int      const_adr_pos;
    int      frame_size;

    /* Which depth values anything reads */
    const int depth_test       = (params->fbzMode & FBZ_DEPTH_ENABLE) && depthop != DEPTHOP_ALWAYS && depthop != DEPTHOP_NEVER;
    const int depth_written    = (params->fbzMode & (FBZ_DEPTH_WMASK | FBZ_DEPTH_ENABLE | FBZ_ALPHA_ENABLE)) == (FBZ_DEPTH_WMASK | FBZ_DEPTH_ENABLE);
    const int depth_used       = depth_test || depth_written;
    const int fog_w_depth      = (params->fogMode & (FOG_ENABLE | FOG_CONSTANT | FOG_Z | FOG_ALPHA)) == FOG_ENABLE;
    const int w_depth_used     = fog_w_depth || (depth_used && (params->fbzMode & FBZ_W_BUFFER));
    const int depth_bias       = depth_used && (params->fbzMode & FBZ_DEPTH_BIAS);
    const int z_used           = (depth_used && !(params->fbzMode & FBZ_W_BUFFER)) || (params->fogMode & (FOG_ENABLE | FOG_CONSTANT | FOG_Z | FOG_ALPHA)) == (FOG_ENABLE | FOG_Z) || cca_localselect == CCA_LOCALSELECT_ITER_Z;

    /* Vector registers for values that stay during the loop; v8-v15 have to be saved */
    int vec_pool[24];
    int vec_pool_count = 0;
    int vec_used       = 0;
    int vec_saved      = 0;
    int vec_dither_in  = 0;
    int vec_dither_out = 0;
    int vec_dither_add = 0;
    int vec_depth      = 0;
    int vec_bias       = 0;
    int vec_w_base     = 0;
    int vec_w_limit    = 0;
    int vec_w_small    = 0;

    /* What the colour and alpha combine read */
    const int cc_local_used  = cc_sub_clocal || cc_mselect == CC_MSELECT_CLOCAL || cc_add == 1;
    const int cc_other_used  = !cc_zero_other || (params->fbzMode & FBZ_CHROMAKEY);
    const int cca_multiply   = !(cca_mselect == CCA_MSELECT_ZERO && !cca_reverse_blend);
    const int a_other_used   = alpha_used && (!cca_zero_other || (cca_multiply && cca_mselect == CCA_MSELECT_AOTHER) || (params->fbzMode & FBZ_ALPHA_MASK));
    const int a_local_used   = (alpha_used && (cca_sub_clocal || cca_add || (cca_multiply && (cca_mselect == CCA_MSELECT_ALOCAL || cca_mselect == CCA_MSELECT_ALOCAL2)))) || cc_mselect == CC_MSELECT_ALOCAL;
    const int fog_alpha      = (params->fogMode & (FOG_ENABLE | FOG_CONSTANT | FOG_Z | FOG_ALPHA)) == (FOG_ENABLE | FOG_ALPHA);
    const int iter_rgba_used = (cc_other_used && _rgb_sel == CC_LOCALSELECT_ITER_RGB) || (cc_local_used && (!cc_localselect || cc_localselect_override))
        || (a_other_used && a_sel == A_SEL_ITER_A) || (a_local_used && cca_localselect == CCA_LOCALSELECT_ITER_A) || fog_alpha;
    const int blend_used     = voodoo_codegen_blend_used(params);
    const int alpha_plane    = blend_used && (params->fbzMode & FBZ_ALPHA_ENABLE);
    int       vec_color0     = 0;
    int       vec_color1     = 0;
    int       vec_one        = 0;

    /* Which units are sampled */
    const int textured       = params->fbzColorPath & FBZCP_TEXTURE_ENABLED;
    const int only_tmu0      = (params->textureMode[0] & TEXTUREMODE_LOCAL_MASK) == TEXTUREMODE_LOCAL || !voodoo->dual_tmus;
    const int only_tmu1      = !only_tmu0 && (params->textureMode[0] & TEXTUREMODE_MASK) == TEXTUREMODE_PASSTHROUGH;
    const int tmu0_used      = textured && !only_tmu1;
    const int tmu1_used      = textured && !only_tmu0;
    const int tmu0_w_used    = tmu0_used && (params->textureMode[0] & 1);
    const int tmu1_w_used    = tmu1_used && (params->textureMode[1] & 1);
    const int bilinear_used  = voodoo->bilinear_enabled && ((tmu0_used && (params->textureMode[0] & 6)) || (tmu1_used && (params->textureMode[1] & 6)));
    const int same_w         = tmu0_w_used && tmu1_w_used && voodoo_arm64_same_w(params, state);
    int       vec_dot[2]     = { 0, 0 };    /* bilinear_dot_order[], 0 to do without */
    int       vec_lod[3]     = { 0, 0, 0 }; /* LOD base, lod_min and lod_max, -1 if in memory */

    if (!(blend_used && dest_afunc == AFUNC_ACOLORBEFOREFOG))
        vec_pool[vec_pool_count++] = 7;
    if (!iter_rgba_used) {
        vec_pool[vec_pool_count++] = 18;
        vec_pool[vec_pool_count++] = 31;
    }
    vec_pool[vec_pool_count++] = 29;
    vec_pool[vec_pool_count++] = 30;
    if (!(params->fogMode & FOG_ENABLE))
        vec_pool[vec_pool_count++] = 2;
    if (!z_used) {
        vec_pool[vec_pool_count++] = 27;
        vec_pool[vec_pool_count++] = 28;
    }
    vec_pool[vec_pool_count++] = 5;
    for (int c = 8; c < 16; c++)
        vec_pool[vec_pool_count++] = c;
#define NEW_VEC()  vec_pool[vec_used++]
#define VEC_LEFT() (vec_pool_count - vec_used)

    /* w28 is x in the frame buffer's layout. When only one of the two buffers is tiled,
     * w28 is the plain x and w30 the tiled one. */
    const int tiled     = params->col_tiled && params->aux_tiled;
    const int one_tiled = !params->col_tiled != !params->aux_tiled;
    const int col_x     = (one_tiled && params->col_tiled) ? 30 : 28;
    const int aux_x     = (one_tiled && params->aux_tiled) ? 30 : 28;

#define USE_SAVED_REG(reg) saved_regs[saved_count++] = (reg)
/* The low 64 bits of a vector register, in pairs */
#define USE_VEC_CONST(reg, value)                         \
    do {                                                  \
        vec_const_regs[vec_const_count]     = (reg);      \
        vec_const_values[vec_const_count++] = (value);    \
    } while (0)
#define USE_CONST(reg, value)                                      \
    do {                                                           \
        if ((reg) >= 19)                                           \
            USE_SAVED_REG(reg);                                    \
        const_regs[const_count]     = (reg);                       \
        const_values[const_count++] = (uint64_t) (uintptr_t) (value); \
    } while (0)

    USE_SAVED_REG(27);
    USE_SAVED_REG(28);
    if (tmu0_w_used || tmu1_w_used)
        USE_CONST(19, reciprocal_log2);
    if (bilinear_used) {
        USE_CONST(24, -8LL);
        USE_CONST(25, bilinear_lookup);
        if (VOODOO_ARM64_DOTPROD)
            USE_CONST(5, bilinear_dot_order);
    }
    /* Factors from the alpha planes, and the table fog, which can pass 255 */
    if (fog_w_depth || (alpha_plane && (src_afunc == AFUNC_ADST_ALPHA || dest_afunc == AFUNC_ADST_ALPHA || src_afunc == AFUNC_ASATURATE)))
        USE_CONST(20, alookup);
    if (alpha_plane && (src_afunc == AFUNC_AOMDST_ALPHA || dest_afunc == AFUNC_AOMDST_ALPHA))
        USE_CONST(21, aminuslookup);
    if (blend_used)
        USE_CONST(26, rgb565);
    if ((params->fbzMode & FBZ_RGB_WMASK) && dither) {
        USE_CONST(17, dither_add[dither2x2 ? 1 : 0]);
        /* Shifts for the lanes blue, green, red, alpha: 257 * c to k * c + (c >> q), and
         * the results to their places in RGB565 */
        vec_dither_in  = NEW_VEC();
        vec_dither_out = NEW_VEC();
        vec_dither_add = NEW_VEC();
        USE_VEC_CONST(vec_dither_in, 0xfff0fff9fffafff9ULL);
        USE_VEC_CONST(vec_dither_out, 0xfff000070001fffcULL);
    }
    if (depth_used)
        vec_depth = NEW_VEC();
    if (depth_bias)
        vec_bias = NEW_VEC();
    if (cc_local_used && (cc_localselect || cc_localselect_override))
        vec_color0 = NEW_VEC();
    if (cc_other_used && _rgb_sel == CC_LOCALSELECT_COLOR1)
        vec_color1 = NEW_VEC();
    if (w_depth_used) {
        vec_w_base = NEW_VEC();
        USE_VEC_CONST(vec_w_base, W_DEPTH_BASE);
    }
    if (tmu0_w_used || tmu1_w_used) {
        USE_SAVED_REG(22);
        vec_lod[0] = NEW_VEC();
    }
    if (textured)
        USE_SAVED_REG(23);
    if (bilinear_used && VOODOO_ARM64_DOTPROD) {
        vec_dot[0] = NEW_VEC();
        vec_dot[1] = NEW_VEC();
    }
    /* Up to here a block needs 11 at most, and that many there are. The others can do
     * without a register. */
    if (w_depth_used) {
        vec_w_limit = VEC_LEFT() ? NEW_VEC() : -1;
        vec_w_small = VEC_LEFT() ? NEW_VEC() : -1;
        if (vec_w_limit > 0)
            USE_VEC_CONST(vec_w_limit, W_DEPTH_SMALL_LIMIT);
        if (vec_w_small > 0)
            USE_VEC_CONST(vec_w_small, W_DEPTH_SMALL);
    }
    if (blend_used)
        vec_one = VEC_LEFT() ? NEW_VEC() : -1;
    if (tmu0_w_used || tmu1_w_used) {
        vec_lod[1] = VEC_LEFT() ? NEW_VEC() : -1;
        vec_lod[2] = VEC_LEFT() ? NEW_VEC() : -1;
    }
    if (vec_used > vec_pool_count)
        fatal("Voodoo ARM64 recompiler: out of vector registers\n");
    for (int c = 0; c < vec_used; c++)
        vec_saved += vec_pool[c] >= 8 && vec_pool[c] < 16;
    vec_saved = (vec_saved + 1) & ~1;
    if (one_tiled)
        USE_SAVED_REG(30);
    /* An even number: any other register will do */
    if (saved_count & 1)
        USE_SAVED_REG(one_tiled ? 29 : 30);
    frame_size = (saved_count + vec_saved) * 8;

    /* ================================================================
     * Prologue: save callee-saved registers
     * ================================================================
     *
     * The block calls nothing, so x29 and x30 stay as they are.
     */
    addlong(ARM64_STP_PRE_X(saved_regs[0], saved_regs[1], 31, -frame_size));
    for (int c = 2; c < saved_count; c += 2)
        addlong(ARM64_STP_OFF_X(saved_regs[c], saved_regs[c + 1], 31, c * 8));
    for (int c = 0; c < vec_saved; c += 2)
        addlong(ARM64_STP_D(8 + c, 9 + c, 31, (saved_count + c) * 8));

    /* ================================================================
     * Load arguments into pinned registers
     * ================================================================
     *
     * AAPCS64: x0=state, x1=params already in place.
     * x2=x (pixel X), x3=real_y
     *
     * w28 = x, tiled: (x & 63) + ((x >> 6) << 11), a tile is 64 pixels wide
     * and has 32 lines. w27 = number of pixels after this one.
     */
    addlong(ARM64_LDR_W(27, 0, STATE_x2));
    if (state->xdir > 0)
        addlong(ARM64_SUB_REG(27, 27, 2));
    else
        addlong(ARM64_SUB_REG(27, 2, 27));
    if (tiled) {
        addlong(ARM64_LSR_IMM(4, 2, 6));
        addlong(ARM64_AND_MASK(28, 2, 6));
        addlong(ARM64_ADD_REG_LSL(28, 28, 4, 11));
    } else
        addlong(ARM64_MOV_REG(28, 2));
    if ((params->fbzMode & (FBZ_STIPPLE | FBZ_STIPPLE_PATT)) == (FBZ_STIPPLE | FBZ_STIPPLE_PATT))
        addlong(ARM64_STR_W(3, 0, STATE_real_y)); /* real_y */

    /* ================================================================
     * Load the table addresses
     * ================================================================
     *
     * They are static addresses known at codegen time and lie behind the code.
     */
    const_adr_pos = block_pos;
    if (const_count || vec_const_count) {
        addlong(ARM64_ADR_PLACEHOLDER(16));
        for (int c = 0; c + 1 < const_count; c += 2)
            addlong(ARM64_LDP_OFF_X(const_regs[c], const_regs[c + 1], 16, c * 8));
        if (const_count & 1)
            addlong(ARM64_LDR_X(const_regs[const_count - 1], 16, (const_count - 1) * 8));
        for (int c = 0; c + 1 < vec_const_count; c += 2)
            addlong(ARM64_LDP_D(vec_const_regs[c], vec_const_regs[c + 1], 16, (const_count + c) * 8));
        if (vec_const_count & 1)
            addlong(ARM64_LDR_D(vec_const_regs[vec_const_count - 1], 16, (const_count + vec_const_count - 1) * 8));
    }
    if ((params->fbzMode & FBZ_RGB_WMASK) && dither) {
        /* The four values of this line, first the one for x */
        addlong(ARM64_UBFIZ(4, 3, 5, 2));
        addlong(ARM64_BFI(4, 2, 2, 2));
        addlong(ARM64_LDR_Q_REG(vec_dither_add, 17, 4));
    }

    if (vec_dot[0])
        addlong(ARM64_LDP_Q(vec_dot[0], vec_dot[1], 5, 0));
    if (vec_one > 0)
        addlong(ARM64_MOVI_V4H(vec_one, 1));
    if (vec_color0)
        addlong(ARM64_LDR_S(vec_color0, 1, PARAMS_color0));
    if (vec_color1)
        addlong(ARM64_LDR_S(vec_color1, 1, PARAMS_color1));

    /* ================================================================
     * Load the iterators and their steps
     * ================================================================
     *
     * They stay in registers during the loop. Those a block does not use are
     * neither loaded nor stepped.
     */
    if (iter_rgba_used) {
        addlong(ARM64_ADD_IMM_X(16, 0, STATE_ib));
        addlong(ARM64_LD1_V4S(18, 16));
        addlong(ARM64_LDR_Q(31, 0, STATE_step_rgba));
    }
    if (z_used) {
        addlong(ARM64_LDR_S(27, 0, STATE_z));
        addlong(ARM64_LDR_S(28, 0, STATE_step_z));
    }
    if (depth_bias) /* the low 16 bits count */
        addlong(ARM64_LDR_S(vec_bias, 1, PARAMS_zaColor));
    if (tmu0_used) {
        addlong(ARM64_LDR_Q(19, 0, STATE_tmu0_s));
        addlong(ARM64_LDR_Q(23, 0, STATE_step_stw));
    }
    if (tmu1_used) {
        addlong(ARM64_LDR_Q(20, 0, STATE_tmu1_s));
        addlong(ARM64_LDR_Q(24, 0, STATE_step_stw + 16));
    }
    addlong(ARM64_LDP_Q(21, 22, 0, STATE_tmu0_w));
    addlong(ARM64_LDP_Q(25, 26, 0, STATE_step_stw + 32));

    /* x23 = the mip levels, x22 = 1 << 48, the LODs of both units or of the only one */
    if (textured)
        addlong(ARM64_ADD_IMM_X(23, 0, STATE_tex_level));
    if (tmu0_w_used || tmu1_w_used) {
        addlong(ARM64_MOVZ_X_HW(22, 1, 3));
        if (tmu0_used && tmu1_used) {
            addlong(ARM64_LDR_S(vec_lod[0], 0, STATE_tmu_lod(0)));
            addlong(ARM64_LDR_S(16, 0, STATE_tmu_lod(1)));
            addlong(ARM64_ZIP1_V2S(vec_lod[0], vec_lod[0], 16));
        } else
            addlong(ARM64_LDR_S(vec_lod[0], 0, STATE_tmu_lod(tmu1_used)));
        if (vec_lod[1] >= 0)
            addlong(ARM64_LDUR_D(vec_lod[1], 0, STATE_lod_min_n(tmu1_used && !tmu0_used)));
        if (vec_lod[2] >= 0)
            addlong(ARM64_LDUR_D(vec_lod[2], 0, STATE_lod_max_n(tmu1_used && !tmu0_used)));
    }

    /* v2 = fogColor (packed bytes, triangle-invariant) */
    if (params->fogMode & FOG_ENABLE) {
        addlong(ARM64_LDR_S(2, 1, PARAMS_fogColor));
    }

    /* ================================================================
     * Load fb_mem and aux_mem pointers
     * ================================================================ */
    /* LDP x8, x9, [x0, #STATE_fb_mem] -- load fb_mem and aux_mem */
    addlong(ARM64_LDP_OFF_X(8, 9, 0, STATE_fb_mem));

    /* ================================================================
     * Pixel loop entry point
     * ================================================================ */
    loop_jump_pos = block_pos;  /* Top of the pixel loop -- loopback branch targets here */

    /* ====================================================================
     * STIPPLE TEST
     * ====================================================================
     * Stipple is a primitive form of transparency that predates alpha
     * blending. Instead of making a pixel semi-transparent, the GPU simply
     * skips every other pixel in a checkerboard-like pattern, creating
     * the illusion of transparency when viewed from a distance.
     *
     * The Voodoo supports two stipple modes:
     *   - Pattern stipple: a 32-bit mask selects which pixels to draw.
     *     The bit index depends on both X and Y: it is an 8x4 pattern
     *     indexed by (real_y & 3) * 8 | (~x & 7). Used for screen-door effects.
     *   - Rotating stipple: the pattern rotates once per pixel (the
     *     ROR+STR+TBZ sequence is inside the per-pixel loop body), giving a
     *     more even distribution of drawn/skipped pixels across the screen.
     *
     * If the stipple test fails, the pixel is skipped entirely (jumps to
     * the skip patch point after all rendering stages).
     *
     * Pattern stipple: bit = (real_y & 3) * 8 | (~x & 7)
     *   test state->stipple with (1 << bit), skip pixel if zero
     *
     * Rotating stipple: ROR state->stipple by 1, test bit 31
     * ================================================================== */
    if (params->fbzMode & FBZ_STIPPLE) {
        if (params->fbzMode & FBZ_STIPPLE_PATT) {
            /* Pattern stipple.
             * w4 = (real_y & 3) << 3 (saved by the prologue)
             * w5 = ~state->x & 7
             * w4 = w4 | w5  (bit index 0..31)
             * w6 = 1 << w4
             * TST state->stipple, w6
             * BEQ -> skip pixel
             */
            addlong(ARM64_LDR_W(4, 0, STATE_real_y));
            addlong(ARM64_AND_MASK(4, 4, 2));
            /* LSL w4, w4, #3 */
            addlong(ARM64_LSL_IMM(4, 4, 3));
            /* MVN w5, w28 -- the low bits of x are the same when tiled */
            addlong(ARM64_MVN(5, 28));
            /* AND w5, w5, #7 */
            addlong(ARM64_AND_MASK(5, 5, 3));
            /* ORR w4, w4, w5 */
            addlong(ARM64_ORR_REG(4, 4, 5));
            /* MOV w6, #1 */
            addlong(ARM64_MOVZ_W(6, 1));
            /* LSL w6, w6, w4 */
            addlong(ARM64_LSL_REG(6, 6, 4));
            /* LDR w7, [x0, #STATE_stipple] */
            addlong(ARM64_LDR_W(7, 0, STATE_stipple));
            /* TST w7, w6 */
            addlong(ARM64_TST_REG(7, 6));
            /* BEQ stipple_skip (forward, patch later) */
            stipple_skip_pos = block_pos;
            addlong(ARM64_BCOND_PLACEHOLDER(COND_EQ));
        } else {
            /* Rotating stipple: ROR state->stipple by 1, test bit 31.
             * LDR w4, [x0, #STATE_stipple]
             * ROR w4, w4, #1
             * STR w4, [x0, #STATE_stipple]
             * TBZ w4, #31, skip
             */
            addlong(ARM64_LDR_W(4, 0, STATE_stipple));
            addlong(ARM64_ROR_IMM(4, 4, 1));
            addlong(ARM64_STR_W(4, 0, STATE_stipple));
            /* TBZ w4, #31, stipple_skip (forward, patch later) */
            stipple_skip_pos = block_pos;
            addlong(ARM64_TBZ_PLACEHOLDER(4, 31));
        }
    }

    /* ====================================================================
     * TILED FRAMEBUFFER ADDRESS
     * ====================================================================
     * The Voodoo 2 and later chips can store the framebuffer in a tiled
     * memory layout instead of linear row-major order. Tiling groups nearby
     * pixels into rectangular blocks in memory, which improves cache locality
     * for 3D rendering (where access patterns are triangular, not row-based).
     *
     * When tiling is enabled, the X coordinate must be remapped from linear
     * to tiled format before any framebuffer read/write. w28 is stepped in
     * the tiled format when both buffers are tiled. Only when one is, w30 is
     * computed here:
     *
     * x_tiled = (x & 63) + ((x >> 6) << 11)
     * ================================================================== */
    if (one_tiled) {
        addlong(ARM64_LSR_IMM(4, 28, 6));
        addlong(ARM64_AND_MASK(30, 28, 6));
        addlong(ARM64_ADD_REG_LSL(30, 30, 4, 11));
    }

    /* ====================================================================
     * DEPTH COMPUTATION (W-buffer or Z-buffer)
     * ====================================================================
     * Depth testing is how a 3D renderer determines which objects are in
     * front of others. Each pixel has a depth value stored in a depth buffer
     * (also called Z-buffer). Before writing a new pixel, its depth is
     * compared against the stored depth -- if it's behind what's already
     * drawn, it's discarded.
     *
     * The Voodoo supports two depth modes:
     *
     *   Z-buffer: Linear interpolation of the Z coordinate across the
     *     triangle. Simple but suffers from precision loss at large distances
     *     (distant objects get very similar Z values, causing "Z-fighting").
     *
     *   W-buffer: Uses the homogeneous W coordinate (the perspective divisor)
     *     instead of Z. W is distributed more evenly in screen space, giving
     *     better depth precision at all distances. The Voodoo converts the
     *     floating-point W value to a 16-bit integer using a log2-based
     *     encoding: the top bits store the exponent and the lower bits store
     *     the mantissa. This is computed here from the bits of a double.
     *
     * "Depth bias" (added after depth computation) prevents Z-fighting
     * when rendering coplanar geometry (e.g., a decal on a wall).
     *
     * W is a 48-bit fixed-point value stored in state->w (int64_t).
     * If bits 32-47 are not zero the depth is 0, if bits 16-47 are all zero it
     * is 0xF001. See W_DEPTH_BASE for the others.
     * ================================================================== */
    if (w_depth_used) {
        const int dest = (params->fbzMode & FBZ_W_BUFFER) && depth_used ? vec_depth : 3;

        if (vec_w_limit < 0) {
            vec_w_limit = 0;
            addlong(ARM64_MOVZ_X_HW(4, W_DEPTH_SMALL_LIMIT >> 32, 2));
            addlong(ARM64_FMOV_D_X(0, 4));
        }
        if (vec_w_small < 0) {
            vec_w_small = 1;
            addlong(ARM64_MOVZ_X_HW(4, W_DEPTH_SMALL >> 32, 2));
            addlong(ARM64_MOVK_X(4, (W_DEPTH_SMALL >> 16) & 0xffff, 1));
            addlong(ARM64_FMOV_D_X(1, 4));
        }
        addlong(ARM64_SHL_D(3, 22, 16));
        addlong(ARM64_CMHI_D(4, vec_w_limit, 3));
        addlong(ARM64_BIT_V8B(3, vec_w_small, 4));
        addlong(ARM64_UCVTF_D(3, 3));
        addlong(ARM64_USHR_D(3, 3, 40));
        addlong(ARM64_SUB_V2S(3, vec_w_base, 3));
        addlong(ARM64_SQXTUN_H_S(dest, 3));
        if (fog_w_depth)
            addlong(ARM64_STR_S(dest, 0, STATE_w_depth));
    }

    /* ================================================================
     * Z-buffer depth (when not using W-buffer)
     * ================================================================
     *
     * depth = state->z >> 12, clamped to [0, 0xFFFF]
     * ================================================================ */
    if (depth_used && !(params->fbzMode & FBZ_W_BUFFER))
        addlong(ARM64_SQSHRUN_H_S(vec_depth, 27, 12));

    /* ================================================================
     * Depth bias
     * ================================================================
     *
     * Interpreter: new_depth = CLAMP16(new_depth + (int16_t) params->zaColor)
     * ================================================================ */
    if (depth_bias)
        addlong(ARM64_USQADD_H(vec_depth, vec_bias));

    /* ====================================================================
     * DEPTH TEST
     * ====================================================================
     * Compare the new pixel's depth against the value already in the depth
     * buffer. The comparison function is configurable (never, less, equal,
     * less-or-equal, greater, not-equal, greater-or-equal, always).
     *
     * Games choose the function based on rendering needs:
     *   - "less" (most common): draw only if closer than what's already there
     *   - "always": disable depth testing (for HUD/UI elements)
     *   - "equal": used for multi-pass rendering (second pass draws only
     *     where the first pass already wrote)
     *
     * If the test fails, the pixel is skipped (no color, depth, or alpha
     * buffer writes). The skip is implemented as a forward branch that
     * jumps past all rendering stages to the per-pixel increment section.
     *
     * If depth enabled and depthop is not ALWAYS or NEVER:
     *   Load old depth from aux_mem[x or x_tiled]
     *   Compare new_depth vs old_depth
     *   Skip pixel on failure (forward branch to z_skip_pos)
     *
     * If DEPTHOP_NEVER: handled by early return before the prologue
     * If DEPTHOP_ALWAYS: no test needed
     *
     * For depth source override (FBZ_DEPTH_SOURCE), use zaColor instead.
     * ================================================================== */
    if (depth_test) {
        /* Load old depth: LDRH w5, [x9, x, LSL #1]
         * x9 = aux_mem, each entry is 2 bytes */
        addlong(ARM64_LDRH_REG_LSL1(5, 9, aux_x));

        /* If depth source override, use zaColor instead of computed depth */
        if (params->fbzMode & FBZ_DEPTH_SOURCE) {
            /* LDRH w10, [x1, #PARAMS_zaColor] -- load zaColor as 16-bit */
            addlong(ARM64_LDRH_IMM(10, 1, PARAMS_zaColor));
        } else
            addlong(ARM64_FMOV_W_S(10, vec_depth));

        /* CMP w10, w5 -- compare new_depth vs old_depth */
        addlong(ARM64_CMP_REG(10, 5));

        /* Conditional branch based on depth operation.
         *
         * The comparison is unsigned (depth values are 0..0xFFFF).
         *
         * DEPTHOP_LESSTHAN:         skip if new >= old  -> skip on CS (carry set = HS)
         * DEPTHOP_EQUAL:            skip if new != old  -> skip on NE
         * DEPTHOP_LESSTHANEQUAL:    skip if new > old   -> skip on HI
         * DEPTHOP_GREATERTHAN:      skip if new <= old  -> skip on LS
         * DEPTHOP_NOTEQUAL:         skip if new == old  -> skip on EQ
         * DEPTHOP_GREATERTHANEQUAL: skip if new < old   -> skip on CC (carry clear = LO)
         */
        if (depthop == DEPTHOP_LESSTHAN) {
            z_skip_pos = block_pos;
            addlong(ARM64_BCOND_PLACEHOLDER(COND_CS)); /* skip if >= (unsigned) */
        } else if (depthop == DEPTHOP_EQUAL) {
            z_skip_pos = block_pos;
            addlong(ARM64_BCOND_PLACEHOLDER(COND_NE));
        } else if (depthop == DEPTHOP_LESSTHANEQUAL) {
            z_skip_pos = block_pos;
            addlong(ARM64_BCOND_PLACEHOLDER(COND_HI)); /* skip if > (unsigned) */
        } else if (depthop == DEPTHOP_GREATERTHAN) {
            z_skip_pos = block_pos;
            addlong(ARM64_BCOND_PLACEHOLDER(COND_LS)); /* skip if <= (unsigned) */
        } else if (depthop == DEPTHOP_NOTEQUAL) {
            z_skip_pos = block_pos;
            addlong(ARM64_BCOND_PLACEHOLDER(COND_EQ));
        } else if (depthop == DEPTHOP_GREATERTHANEQUAL) {
            z_skip_pos = block_pos;
            addlong(ARM64_BCOND_PLACEHOLDER(COND_CC)); /* skip if < (unsigned) */
        } else {
            fatal("Bad depthop\n");
        }
    }
    /* DEPTHOP_NEVER is handled by early return before the prologue. */

    /* ================================================================
     * Phase 3: Texture Fetch + TMU Combine
     * ================================================================
     *
     * After this section:
     *   v0 = final texture color (packed BGRA in low 32 bits, or
     *        unpacked 4x16 in v0.4H depending on path)
     *   w17 = texture alpha value, if anything uses it
     *
     * codegen_texture_fetch() returns the texel in v0 (packed BGRA32).
     * ================================================================ */
    if (params->fbzColorPath & FBZCP_TEXTURE_ENABLED) {
        if ((params->textureMode[0] & TEXTUREMODE_LOCAL_MASK) == TEXTUREMODE_LOCAL || !voodoo->dual_tmus) {
            /* TMU0 only sampling local colour, or only one TMU */
            block_pos = codegen_texture_fetch(code_block, voodoo, params, state, block_pos, 0, 0, same_w, vec_lod, vec_dot, 0, &edge[0]);

            if (tex_alpha_used)
                addlong(ARM64_UMOV_W_B(17, 0, 3));
        } else if ((params->textureMode[0] & TEXTUREMODE_MASK) == TEXTUREMODE_PASSTHROUGH) {
            /* TMU0 in pass-through mode, only sample TMU1 */
            block_pos = codegen_texture_fetch(code_block, voodoo, params, state, block_pos, 1, 0, same_w, vec_lod, vec_dot, 0, &edge[1]);

            if (tex_alpha_used)
                addlong(ARM64_UMOV_W_B(17, 0, 3));
        } else {
            /* Dual-TMU texture combine path.
             * (See NOTE ON VARIABLE SCOPE at the top of voodoo_generate()
             * for where tc_*, tca_*, cc_*, etc. variables come from.) */

            /* ============================================================
             * Dual-TMU mode: fetch TMU1 first, then TMU0, combine
             * ============================================================
             *
             * TMU1 result -> v3 (packed; unpacked to 4x16 for its own combine)
             * TMU0 result -> v0 (packed; unpacked if the combine subtracts)
             *
             * Then apply tc_zero_other, tc_sub_clocal, tc_mselect,
             * tc_reverse_blend, tc_add, tc_invert for RGB channels.
             * And tca_* equivalents for alpha channel.
             * ============================================================ */
            block_pos = codegen_texture_fetch(code_block, voodoo, params, state, block_pos, 1, 1, same_w, vec_lod, vec_dot, 3, &edge[1]);

            const int tmu1_unpacked = tc_sub_clocal_1 || (tca_sub_clocal_1 && tex_alpha_used_1);

            /* ---- TMU1 texture combine (tc_*_1 / tca_*_1 vars) ---- */
            if ((params->textureMode[1] & TEXTUREMODE_TRILINEAR) && tc_sub_clocal_1) {
                /* Trilinear LOD blend for TMU1 */
                block_pos = codegen_trilinear_masks(code_block, block_pos, tc_reverse_blend_1, tca_reverse_blend_1);
            } else if ((params->textureMode[1] & TEXTUREMODE_TRILINEAR) && tca_sub_clocal_1) {
                /* The blend of the alpha alone does not look at tca_reverse_blend_1 */
                block_pos = codegen_trilinear_masks(code_block, block_pos, 1, 1);
            }

            /* Unpack TMU1 result: UXTL v3.8H, v3.8B */
            if (tmu1_unpacked)
                addlong(ARM64_UXTL_8H_8B(3, 3));

            if (tc_sub_clocal_1) {
                /* tc_mselect_1: compute blend factor into v0 */
                switch (tc_mselect_1) {
                    case TC_MSELECT_ZERO:
                        addlong(ARM64_MOVI_V2D_ZERO(0));
                        break;
                    case TC_MSELECT_CLOCAL:
                        addlong(ARM64_MOV_V(0, 3));
                        break;
                    case TC_MSELECT_AOTHER:
                        /* No other TMU in TMU1 combine, use zero */
                        addlong(ARM64_MOVI_V2D_ZERO(0));
                        break;
                    case TC_MSELECT_ALOCAL:
                        /* Broadcast alpha lane of v3 to all lanes */
                        addlong(ARM64_DUP_V4H_LANE(0, 3, 3));
                        break;
                    case TC_MSELECT_DETAIL:
                        addlong(ARM64_MOVZ_W(4, params->detail_bias[1] & 0xFFFF));
                        if (params->detail_bias[1] >> 16)
                            addlong(ARM64_MOVK_W_16(4, params->detail_bias[1] >> 16));
                        addlong(ARM64_LDR_W(10, 0, STATE_lod));
                        addlong(ARM64_SUB_REG(4, 4, 10));
                        addlong(ARM64_MOVZ_W(11, params->detail_max[1] & 0xFFFF));
                        if (params->detail_max[1] >> 16)
                            addlong(ARM64_MOVK_W_16(11, params->detail_max[1] >> 16));
                        if (params->detail_scale[1])
                            addlong(ARM64_LSL_IMM(4, 4, params->detail_scale[1]));
                        addlong(ARM64_CMP_REG(4, 11));
                        addlong(ARM64_CSEL(4, 11, 4, COND_GE));
                        addlong(ARM64_DUP_V4H_GPR(0, 4));
                        break;
                    case TC_MSELECT_LOD_FRAC:
                        addlong(ARM64_LDR_W(4, 0, STATE_lod_frac_n(1)));
                        addlong(ARM64_DUP_V4H_GPR(0, 4));
                        break;
                }

                /* Apply reverse blend: XOR with 0xFF mask, then add 1 */
                if (params->textureMode[1] & TEXTUREMODE_TRILINEAR) {
                    addlong(ARM64_DUP_V4H_GPR(16, 5));
                    addlong(ARM64_EOR_V(0, 0, 16));
                } else if (!tc_reverse_blend_1) {
                    /* XOR with 0xFF (invert) */
                    addlong(ARM64_MOVI_V4H(16, 0xff));
                    addlong(ARM64_EOR_V(0, 0, 16));
                }

                /* v1 = 0 (zero -- for subtraction base) */
                addlong(ARM64_MOVI_V2D_ZERO(1));

                /* The signed multiply sequence:
                 * Interpreter does: (-clocal * factor) >> 8
                 * i.e. negate clocal BEFORE the multiply+shift.
                 *
                 * This matters because (-a*b)>>8 != -(a*b>>8) when a*b
                 * is not a multiple of 256 (arithmetic right shift floors
                 * toward negative infinity). Negating after the shift
                 * loses the remainder and produces a +1 error.
                 *
                 * v1 = 0 (from MOVI above), v3 = clocal, v0 = factor
                 */
                addlong(ARM64_SUB_V4H(17, 1, 3));        /* v17.4H = 0 - clocal (negate first) */
                if (tc_mselect_1 == TC_MSELECT_DETAIL) { /* any 16 bits, 0x7fff + 1 has to wrap */
                    addlong(ARM64_MOVI_V4H(16, 1));
                    addlong(ARM64_ADD_V4H(0, 0, 16));
                }
                addlong(ARM64_SMULL_4S_4H(16, 17, 0));   /* v16.4S = (-clocal).4H * factor.4H */
                if (tc_mselect_1 != TC_MSELECT_DETAIL)
                    addlong(ARM64_SADDW_4S_4H(16, 16, 17)); /* the factor is 1 more */
                addlong(ARM64_SQSHRN_4H(1, 16, 8));      /* v1.4H = saturate_narrow(v16.4S >> 8) */

                /* tc_add_clocal_1: add clocal (TMU1) back */
                if (tc_add_clocal_1) {
                    addlong(ARM64_ADD_V4H(1, 1, 3));
                } else if (tc_add_alocal_1) {
                    /* Broadcast alpha of TMU1 and add */
                    addlong(ARM64_DUP_V4H_LANE(0, 3, 3));
                    addlong(ARM64_ADD_V4H(1, 1, 0));
                }

                /* Pack result back to bytes (v3), then unpack again for alpha combine */
                addlong(ARM64_SQXTUN_8B_8H(3, 1));

                /* If tca_sub_clocal_1, extract alpha from packed result */
                if (tca_sub_clocal_1 && tex_alpha_used_1) {
                    addlong(ARM64_FMOV_W_S(5, 3));  /* w5 = packed BGRA */
                }

                /* Unpack v3 back to 16-bit for further processing */
                addlong(ARM64_UXTL_8H_8B(3, 3));
            }

            /* ---- TCA (texture combine alpha) for TMU1 ---- */
            if (tca_sub_clocal_1 && tex_alpha_used_1) {
                /* w5 = packed result (from FMOV above), extract alpha */
                addlong(ARM64_LSR_IMM(5, 5, 24));

                switch (tca_mselect_1) {
                    case TCA_MSELECT_ZERO:
                        addlong(ARM64_MOV_ZERO(4));
                        break;
                    case TCA_MSELECT_CLOCAL:
                        addlong(ARM64_MOV_REG(4, 5));
                        break;
                    case TCA_MSELECT_AOTHER:
                        addlong(ARM64_MOV_ZERO(4));
                        break;
                    case TCA_MSELECT_ALOCAL:
                        addlong(ARM64_MOV_REG(4, 5));
                        break;
                    case TCA_MSELECT_DETAIL:
                        addlong(ARM64_MOVZ_W(4, params->detail_bias[1] & 0xFFFF));
                        if (params->detail_bias[1] >> 16)
                            addlong(ARM64_MOVK_W_16(4, params->detail_bias[1] >> 16));
                        addlong(ARM64_LDR_W(10, 0, STATE_lod));
                        addlong(ARM64_SUB_REG(4, 4, 10));
                        addlong(ARM64_MOVZ_W(11, params->detail_max[1] & 0xFFFF));
                        if (params->detail_max[1] >> 16)
                            addlong(ARM64_MOVK_W_16(11, params->detail_max[1] >> 16));
                        if (params->detail_scale[1])
                            addlong(ARM64_LSL_IMM(4, 4, params->detail_scale[1]));
                        addlong(ARM64_CMP_REG(4, 11));
                        addlong(ARM64_CSEL(4, 11, 4, COND_GE));
                        break;
                    case TCA_MSELECT_LOD_FRAC:
                        addlong(ARM64_LDR_W(4, 0, STATE_lod_frac_n(1)));
                        break;
                }

                /* Apply reverse blend for alpha */
                if (params->textureMode[1] & TEXTUREMODE_TRILINEAR) {
                    addlong(ARM64_EOR_REG(4, 4, 6));
                } else if (!tca_reverse_blend_1) {
                    addlong(ARM64_EOR_MASK(4, 4, 8)); /* XOR with 0xFF */
                }

                /* ADD w4, w4, #1 */
                addlong(ARM64_ADD_IMM(4, 4, 1));

                /* MUL w4, w4, w5 */
                addlong(ARM64_MUL(4, 4, 5));
                /* NEG w4, w4 */
                addlong(ARM64_NEG(4, 4));
                /* ASR w4, w4, #8 */
                addlong(ARM64_ASR_IMM(4, 4, 8));

                if (tca_add_clocal_1 || tca_add_alocal_1) {
                    addlong(ARM64_ADD_REG(4, 4, 5));
                }

                /* Clamp alpha to [0, 0xFF] */
                addlong(ARM64_MOVZ_W(10, 0xFF));
                addlong(ARM64_CMP_REG(10, 4));
                addlong(ARM64_CSEL(10, 4, 10, COND_HI));  /* min(0xFF, alpha) */

                /* Insert alpha into v3 lane 3 */
                addlong(ARM64_INS_H(3, 3, 10));
            }

            /* ---- Now fetch TMU0 ---- */
            block_pos = codegen_texture_fetch(code_block, voodoo, params, state, block_pos, 0, 1, same_w, vec_lod, vec_dot, 0, &edge[0]);

            /* w13 = TMU0's alpha */
            if (tex_alpha_used)
                addlong(ARM64_UMOV_W_B(13, 0, 3));

            /* ---- TMU0 trilinear setup ---- */
            if (params->textureMode[0] & TEXTUREMODE_TRILINEAR)
                block_pos = codegen_trilinear_masks(code_block, block_pos, tc_reverse_blend, tca_reverse_blend);

            if (!(params->textureMode[0] & TEXTUREMODE_TRILINEAR) && !tc_sub_clocal && !tc_invert_output && tc_mselect <= TC_MSELECT_ALOCAL) {
                /* Most common: nothing is subtracted, so the bytes need no more than
                 * 8 bits. A factor of 256 (zero, not reversed) changes nothing. */
                const int keep_other = tc_mselect == TC_MSELECT_ZERO && !tc_reverse_blend;
                const int no_other   = tc_zero_other || (tc_mselect == TC_MSELECT_ZERO && tc_reverse_blend);
                int       other      = 3;
                int       local      = -1;

                if (tmu1_unpacked)
                    addlong(ARM64_SQXTUN_8B_8H(3, 3));
                if (!no_other && !keep_other) {
                    int factor = 0;

                    other = (tc_add_clocal || tc_add_alocal) ? 1 : 0;
                    if (tc_mselect != TC_MSELECT_CLOCAL) {
                        factor = 4;
                        addlong(ARM64_DUP_V8B_LANE(4, (tc_mselect == TC_MSELECT_AOTHER) ? 3 : 0, 3));
                    }
                    block_pos = codegen_scale_bytes(code_block, block_pos, other, 3, factor, !tc_reverse_blend);
                }
                if (tc_add_clocal)
                    local = 0;
                else if (tc_add_alocal) {
                    local = 4;
                    addlong(ARM64_DUP_V8B_LANE(4, 0, 3));
                }
                if (no_other && local < 0)
                    addlong(ARM64_MOVI_V2D_ZERO(0));
                else if (no_other || local < 0) {
                    if ((no_other ? local : other) != 0)
                        addlong(ARM64_MOV_V(0, no_other ? local : other));
                } else
                    addlong(ARM64_UQADD_V8B(0, other, local));
            } else {
                /* Unpack the texels: UXTL v0.8H, v0.8B */
                addlong(ARM64_UXTL_8H_8B(0, 0));
                if (!tmu1_unpacked)
                    addlong(ARM64_UXTL_8H_8B(3, 3));

                /* tc_zero_other: zero the "other" TMU (TMU1 = v3) */
                if (tc_zero_other) {
                    addlong(ARM64_MOVI_V2D_ZERO(1));
                } else {
                    addlong(ARM64_MOV_V(1, 3));
                }

                /* tc_sub_clocal: subtract local (TMU0) from other */
                if (tc_sub_clocal) {
                    addlong(ARM64_SUB_V4H(1, 1, 0));
                }

                /* tc_mselect: compute blend factor for TMU0 combine */
                switch (tc_mselect) {
                    case TC_MSELECT_ZERO:
                        addlong(ARM64_MOVI_V2D_ZERO(4));
                        break;
                    case TC_MSELECT_CLOCAL:
                        addlong(ARM64_MOV_V(4, 0));
                        break;
                    case TC_MSELECT_AOTHER:
                        /* Broadcast alpha of TMU1 (v3.H[3]) to v4 */
                        addlong(ARM64_DUP_V4H_LANE(4, 3, 3));
                        break;
                    case TC_MSELECT_ALOCAL:
                        /* Broadcast alpha of TMU0 (v0.H[3]) to v4 */
                        addlong(ARM64_DUP_V4H_LANE(4, 0, 3));
                        break;
                    case TC_MSELECT_DETAIL:
                        addlong(ARM64_MOVZ_W(4, params->detail_bias[0] & 0xFFFF));
                        if (params->detail_bias[0] >> 16)
                            addlong(ARM64_MOVK_W_16(4, params->detail_bias[0] >> 16));
                        addlong(ARM64_LDR_W(10, 0, STATE_lod));
                        addlong(ARM64_SUB_REG(4, 4, 10));
                        addlong(ARM64_MOVZ_W(11, params->detail_max[0] & 0xFFFF));
                        if (params->detail_max[0] >> 16)
                            addlong(ARM64_MOVK_W_16(11, params->detail_max[0] >> 16));
                        if (params->detail_scale[0])
                            addlong(ARM64_LSL_IMM(4, 4, params->detail_scale[0]));
                        addlong(ARM64_CMP_REG(4, 11));
                        addlong(ARM64_CSEL(4, 11, 4, COND_GE));
                        addlong(ARM64_DUP_V4H_GPR(4, 4));
                        break;
                    case TC_MSELECT_LOD_FRAC:
                        addlong(ARM64_LDR_W(4, 0, STATE_lod_frac_n(0)));
                        addlong(ARM64_DUP_V4H_GPR(4, 4));
                        break;
                }

                /* Apply reverse blend */
                if (params->textureMode[0] & TEXTUREMODE_TRILINEAR) {
                    addlong(ARM64_DUP_V4H_GPR(16, 5));
                    addlong(ARM64_EOR_V(4, 4, 16));
                } else if (!tc_reverse_blend) {
                    addlong(ARM64_MOVI_V4H(16, 0xff));
                    addlong(ARM64_EOR_V(4, 4, 16));
                }

                /* Multiply: signed 16x16 -> 32 -> >>8 -> narrow. The factor is 1 more */
                if (tc_mselect == TC_MSELECT_DETAIL) { /* any 16 bits, 0x7fff + 1 has to wrap */
                    addlong(ARM64_MOVI_V4H(16, 1));
                    addlong(ARM64_ADD_V4H(4, 4, 16));
                }
                addlong(ARM64_SMULL_4S_4H(16, 1, 4));
                if (tc_mselect != TC_MSELECT_DETAIL)
                    addlong(ARM64_SADDW_4S_4H(16, 16, 1));
                addlong(ARM64_SQSHRN_4H(1, 16, 8));

                /* tc_add_clocal: add local (TMU0) back */
                if (tc_add_clocal) {
                    addlong(ARM64_ADD_V4H(1, 1, 0));
                } else if (tc_add_alocal) {
                    addlong(ARM64_DUP_V4H_LANE(4, 0, 3));
                    addlong(ARM64_ADD_V4H(1, 1, 4));
                }

                /* tc_invert_output */
                if (tc_invert_output) {
                    addlong(ARM64_MOVI_V4H(16, 0xff));
                    addlong(ARM64_EOR_V(1, 1, 16));  /* XOR with 0xFF */
                }

                addlong(ARM64_SQXTUN_8B_8H(0, 1));   /* v0 = packed combined RGB */
                if (tex_alpha_used)
                    addlong(ARM64_SQXTUN_8B_8H(3, 3)); /* v3 = packed TMU1 */
            }

            if (tex_alpha_used) {
                /* ---- TCA (alpha combine for TMU0) ----
                 * w13 holds TMU0's alpha. */

                if (tca_zero_other) {
                    addlong(ARM64_MOV_ZERO(4));
                } else {
                    /* Other alpha = TMU1 alpha */
                    addlong(ARM64_UMOV_W_B(4, 3, 3));
                }

                if (tca_sub_clocal) {
                    addlong(ARM64_SUB_REG(4, 4, 13));
                }

                switch (tca_mselect) {
                    case TCA_MSELECT_ZERO:
                        addlong(ARM64_MOV_ZERO(5));
                        break;
                    case TCA_MSELECT_CLOCAL:
                        /* w5 = TMU0 alpha (from w13) */
                        addlong(ARM64_MOV_REG(5, 13));
                        break;
                    case TCA_MSELECT_AOTHER:
                        addlong(ARM64_FMOV_W_S(5, 3));
                        addlong(ARM64_LSR_IMM(5, 5, 24));
                        break;
                    case TCA_MSELECT_ALOCAL:
                        /* w5 = TMU0 alpha (from w13) */
                        addlong(ARM64_MOV_REG(5, 13));
                        break;
                    case TCA_MSELECT_DETAIL:
                        addlong(ARM64_MOVZ_W(5, params->detail_bias[0] & 0xFFFF));
                        if (params->detail_bias[0] >> 16)
                            addlong(ARM64_MOVK_W_16(5, params->detail_bias[0] >> 16));
                        addlong(ARM64_LDR_W(10, 0, STATE_lod));
                        addlong(ARM64_SUB_REG(5, 5, 10));
                        addlong(ARM64_MOVZ_W(11, params->detail_max[0] & 0xFFFF));
                        if (params->detail_max[0] >> 16)
                            addlong(ARM64_MOVK_W_16(11, params->detail_max[0] >> 16));
                        if (params->detail_scale[0])
                            addlong(ARM64_LSL_IMM(5, 5, params->detail_scale[0]));
                        addlong(ARM64_CMP_REG(5, 11));
                        addlong(ARM64_CSEL(5, 11, 5, COND_GE));
                        break;
                    case TCA_MSELECT_LOD_FRAC:
                        addlong(ARM64_LDR_W(5, 0, STATE_lod_frac_n(0)));
                        break;
                }

                /* Apply tca reverse blend */
                if (params->textureMode[0] & TEXTUREMODE_TRILINEAR) {
                    addlong(ARM64_EOR_REG(5, 5, 6));
                } else if (!tca_reverse_blend) {
                    addlong(ARM64_EOR_MASK(5, 5, 8));  /* XOR with 0xFF */
                }

                /* ADD w5, w5, #1 */
                addlong(ARM64_ADD_IMM(5, 5, 1));
                /* MUL w4, w4, w5 */
                addlong(ARM64_MUL(4, 4, 5));
                /* ASR w4, w4, #8 */
                addlong(ARM64_ASR_IMM(4, 4, 8));

                if (tca_add_clocal || tca_add_alocal) {
                    /* ADD w4, w4, w13 -- TMU0 alpha from w13 */
                    addlong(ARM64_ADD_REG(4, 4, 13));
                }

                /* Clamp: if negative, 0; if > 0xFF, 0xFF */
                addlong(ARM64_MOVZ_W(10, 0xFF));
                addlong(ARM64_BIC_REG_ASR(4, 4, 4, 31));   /* zero if negative */
                addlong(ARM64_CMP_IMM(4, 0xFF));
                addlong(ARM64_CSEL(4, 10, 4, COND_HI));    /* cap at 0xFF */

                if (tca_invert_output) {
                    addlong(ARM64_EOR_MASK(4, 4, 8));  /* XOR with 0xFF */
                }

                /* tex_a */
                addlong(ARM64_MOV_REG(17, 4));
            }
        }

        /* ============================================================
         * trexInit1 override path
         * ============================================================
         *
         * If trexInit1 bit 18 is set, override texture output:
         *   tex_r = tex_g = 0, tex_b = tmuConfig
         *
         * The bit is tested here and not in the emitted code, trexInit1 is part
         * of the cache key.
         * ============================================================ */
        if (voodoo->trexInit1[0] & (1 << 18)) {
            /* Override: load tmuConfig as blue, zero red/green, keep alpha in w17 */
            addlong(ARM64_MOVZ_W(4, voodoo->tmuConfig & 0xFFFF));
            if (voodoo->tmuConfig >> 16)
                addlong(ARM64_MOVK_W_16(4, voodoo->tmuConfig >> 16));
            /* Mask to 24 bits (blue channel in BGRA) */
            addlong(ARM64_AND_BITMASK(4, 4, 0, 0, 23));  /* AND with 0x00FFFFFF */
            addlong(ARM64_FMOV_S_W(0, 4));
        }
    } else if (tex_alpha_used)
        addlong(ARM64_MOV_ZERO(17));

    /* ====================================================================
     * COLOR COMBINE
     * ====================================================================
     * Color combine is the Voodoo's per-pixel shading equation. It takes
     * the texel color (from texture fetch) and the iterated vertex color
     * (from Gouraud shading) and combines them into a final pixel color.
     *
     * The combine equation is:
     *   result = ((c_other - c_local) * c_factor + c_local + c_add)
     *
     * Where:
     *   c_other  = one of: iterated RGB, texture RGB, or iterated+texture
     *   c_local  = one of: iterated RGB, texture RGB, or iterated alpha
     *   c_factor = one of: local, other, local alpha, other alpha, texture
     *              alpha, or iterated alpha (the "mselect" multiplier)
     *
     * This flexible equation covers most 1990s shading needs:
     *   - Modulate (texture * vertex color): standard textured lighting
     *   - Decal (texture only): unlit textures like sky or UI
     *   - Blend (lerp between texture and vertex): glass, fade effects
     *
     * CHROMA KEY: Before color combine, the texel color can be tested
     * against a key color range. If it matches, the pixel is discarded.
     * This is how the Voodoo implements color-key transparency (e.g.,
     * "bright pink = transparent" in sprite-based games).
     *
     * At this point:
     *   v0  = texture color (packed BGRA in low 32 bits)
     *         -- already set by Phase 3 or left undefined if no texture
     *   w17 = texture alpha (from Phase 3)
     *
     * Register plan for this phase:
     *   All colours are packed. other_reg, local_reg = where cother and
     *   clocal are, v3 = blend factor
     *   v6 = iterated {b,g,r,a}, clamped to bytes
     *   a_other_reg, a_local_reg, alpha_reg = where the alphas are (w14 or
     *   w17, w15 or w14, w12 or a_other_reg)
     *   w4-w7, w10-w13 = scratch
     * ================================================================== */
    int other_reg   = 4;
    int local_reg   = 6;
    int a_other_reg = 14;
    int a_local_reg = 15;
    int alpha_reg   = 12;

    /* v6 = CLAMP(iterated {b,g,r,a} >> 12) */
    if (iter_rgba_used) {
        addlong(ARM64_SQSHRUN_4H(6, 18, 12));
        addlong(ARM64_UQXTN_8B_8H(6, 6));
    }

    /* ----------------------------------------------------------------
     * Chroma key test
     * ----------------------------------------------------------------
     *
     * Compare selected RGB source against params->chromaKey.
     * Skip pixel if match (low 24 bits equal).
     * ---------------------------------------------------------------- */
    if (params->fbzMode & FBZ_CHROMAKEY) {
        switch (_rgb_sel) {
            case CC_LOCALSELECT_ITER_RGB:
                /* use cached iterated BGRA from v6 */
                addlong(ARM64_FMOV_W_S(4, 6));             /* w4 = cached packed BGRA from v6 */
                break;
            case CC_LOCALSELECT_COLOR1:
                addlong(ARM64_FMOV_W_S(4, vec_color1));
                break;
            case CC_LOCALSELECT_TEX:
                addlong(ARM64_FMOV_W_S(4, 0));             /* w4 = packed texture BGRA */
                break;
            default:
                /* CC_LOCALSELECT_LFB: not supported in codegen, skip */
                addlong(ARM64_MOV_ZERO(4));
                break;
        }
        /* Load chromaKey, XOR with source, mask to 24 bits, branch if zero */
        addlong(ARM64_LDR_W(5, 1, PARAMS_chromaKey));
        addlong(ARM64_EOR_REG(5, 5, 4));
        addlong(ARM64_AND_BITMASK(5, 5, 0, 0, 23));   /* AND with 0x00FFFFFF */
        chroma_skip_pos = block_pos;
        addlong(ARM64_CBZ_W_PLACEHOLDER(5));
    }

    /* ----------------------------------------------------------------
     * trexInit1 override (duplicated from Phase 3 for the case where
     * texture was not enabled but we still need it for CC_MSELECT_TEXRGB)
     * ---------------------------------------------------------------- */
    if (voodoo->trexInit1[0] & (1 << 18)) {
        addlong(ARM64_MOVZ_W(4, voodoo->tmuConfig & 0xFFFF));
        if (voodoo->tmuConfig >> 16)
            addlong(ARM64_MOVK_W_16(4, voodoo->tmuConfig >> 16));
        addlong(ARM64_AND_BITMASK(4, 4, 0, 0, 23));
        addlong(ARM64_FMOV_S_W(0, 4));
    }

    /* ====================================================================
     * ALPHA COMBINE
     * ====================================================================
     * Alpha combine computes the pixel's alpha (opacity) value using the
     * same equation structure as color combine, but operating on a single
     * channel instead of RGB:
     *
     *   result = ((a_other - a_local) * a_factor + a_local + a_add)
     *
     * Where a_other and a_local are selected from iterated alpha, texture
     * alpha, or constant values. The result is used by later stages:
     *   - Alpha test: discard pixels below an alpha threshold
     *   - Alpha blend: control transparency when compositing with the
     *     existing framebuffer contents
     *   - Alpha buffer write: store the alpha for later multi-pass use
     * ================================================================== */

    /* ----------------------------------------------------------------
     * Alpha select (a_other) and alpha mask test
     * ----------------------------------------------------------------
     *
     * Only needed if alpha test or alpha blend is enabled.
     * alphaMode bit 0 = alpha test enable, bit 4 = alpha blend enable.
     * ---------------------------------------------------------------- */
    if (a_other_used) {
        switch (a_sel) {
            case A_SEL_ITER_A:
                addlong(ARM64_UMOV_W_B(14, 6, 3));
                break;
            case A_SEL_TEX:
                a_other_reg = 17;
                break;
            case A_SEL_COLOR1:
                /* MOVZX from color1+3 (alpha byte) */
                addlong(ARM64_LDRB_IMM(14, 1, PARAMS_color1 + 3));
                break;
            default:
                addlong(ARM64_MOV_ZERO(14));
                break;
        }

        /* Alpha mask test */
        if (params->fbzMode & FBZ_ALPHA_MASK) {
            /* Test bit 0 of a_other. If zero, skip pixel. */
            amask_skip_pos = block_pos;
            addlong(ARM64_TBZ_PLACEHOLDER(a_other_reg, 0));
        }
    }
    if (a_local_used) {
        switch (cca_localselect) {
            case CCA_LOCALSELECT_ITER_A:
                if (a_other_used && a_sel == A_SEL_ITER_A)
                    a_local_reg = 14;
                else
                    addlong(ARM64_UMOV_W_B(15, 6, 3));
                break;
            case CCA_LOCALSELECT_COLOR0:
                /* alpha byte of color0 */
                addlong(ARM64_LDRB_IMM(15, 1, PARAMS_color0 + 3));
                break;
            case CCA_LOCALSELECT_ITER_Z:
                /* CLAMP(z >> 20) */
                addlong(ARM64_SQSHRUN_H_S(16, 27, 16));
                addlong(ARM64_UMOV_W_H(15, 16, 0));
                addlong(ARM64_LSR_IMM(15, 15, 4));
                addlong(ARM64_MOVZ_W(10, 0xFF));
                addlong(ARM64_CMP_REG(15, 10));
                addlong(ARM64_CSEL(15, 10, 15, COND_HI));    /* cap at 0xFF */
                break;
            default:
                addlong(ARM64_MOVZ_W(15, 0xFF));
                break;
        }
    }

    /* ----------------------------------------------------------------
     * Alpha combine
     * ----------------------------------------------------------------
     *
     * ((zero_other ? 0 : a_other) - (sub_clocal ? a_local : 0)) * factor >> 8
     * All inputs are bytes and the factor is 1 to 256: only a difference
     * can get negative, and only without the local alpha added again.
     * ---------------------------------------------------------------- */
    if (alpha_used) {
        if (cca_sub_clocal) {
            addlong(ARM64_SUB_REG(12, cca_zero_other ? 31 : a_other_reg, a_local_reg));
        } else
            alpha_reg = cca_zero_other ? 31 : a_other_reg;

        if (cca_multiply) {
            int factor = 31; /* CCA_MSELECT_ZERO */

            switch (cca_mselect) {
                case CCA_MSELECT_ALOCAL:
                case CCA_MSELECT_ALOCAL2:
                    factor = a_local_reg;
                    break;
                case CCA_MSELECT_AOTHER:
                    factor = a_other_reg;
                    break;
                case CCA_MSELECT_TEX:
                    factor = 17;
                    break;
                default:
                    break;
            }
            if (!cca_reverse_blend) {
                addlong(ARM64_EOR_MASK(4, factor, 8));  /* XOR with 0xFF */
                factor = 4;
            }
            /* a * (factor + 1) >> 8 */
            addlong(ARM64_MADD(12, alpha_reg, factor, alpha_reg));
            addlong(ARM64_ASR_IMM(12, 12, 8));
            alpha_reg = 12;
        }
    }

    /* The factor of the colour combine is this alpha before a_local is added */
    const int cc_factor_signed = cc_mselect == CC_MSELECT_AOTHER && alpha_used && cca_sub_clocal;

    if (cc_mselect == CC_MSELECT_AOTHER && alpha_used) {
        if (!cc_factor_signed)
            addlong(ARM64_DUP_V8B_GPR(3, alpha_reg));
        else {
            if (!cc_reverse_blend)
                addlong(ARM64_EOR_MASK(4, alpha_reg, 8));
            addlong(ARM64_DUP_V4H_GPR(3, cc_reverse_blend ? alpha_reg : 4));
        }
    }

    if (alpha_used) {
        if (cca_add) {
            addlong(ARM64_ADD_REG(12, alpha_reg, a_local_reg));
            alpha_reg = 12;
            if (!cca_sub_clocal) {
                addlong(ARM64_MOVZ_W(10, 0xFF));
                addlong(ARM64_CMP_REG(12, 10));
                addlong(ARM64_CSEL(12, 10, 12, COND_HI));    /* cap at 0xFF */
            }
        } else if (cca_sub_clocal)
            addlong(ARM64_BIC_REG_ASR(12, 12, 12, 31));  /* zero if negative */
        if (cca_invert_output) {
            addlong(ARM64_EOR_MASK(12, alpha_reg, 8));      /* XOR with 0xFF */
            alpha_reg = 12;
        }
    }

    /* ----------------------------------------------------------------
     * Color local select
     * ----------------------------------------------------------------
     *
     * Only needed if cc_sub_clocal, cc_mselect==CLOCAL, or cc_add==1
     * ---------------------------------------------------------------- */
    if (cc_local_used) {
        if (cc_localselect_override) {
            /* tex_a bit 7 set: use color0, clear: the iterated colour */
            int override_skip;

            local_reg = 1;
            addlong(ARM64_MOV_V(1, 6));
            override_skip = block_pos;
            addlong(ARM64_TBZ_PLACEHOLDER(17, 7));
            addlong(ARM64_MOV_V(1, vec_color0));
            PATCH_FORWARD_TBxZ(override_skip);
        } else if (cc_localselect)
            local_reg = vec_color0;
    }

    /* ----------------------------------------------------------------
     * Color other select
     * ----------------------------------------------------------------
     * ---------------------------------------------------------------- */
    if (!cc_zero_other && _rgb_sel == CC_LOCALSELECT_ITER_RGB)
        other_reg = 6;
    else if (!cc_zero_other && _rgb_sel == CC_LOCALSELECT_TEX)
        other_reg = 0;
    else if (!cc_zero_other && _rgb_sel == CC_LOCALSELECT_COLOR1)
        other_reg = vec_color1;
    else /* zero_other; CC_LOCALSELECT_LFB: unsupported, use zero */
        addlong(ARM64_MOVI_V2D_ZERO(4));

    /* ----------------------------------------------------------------
     * Color combine: cc_mselect, reverse_blend, multiply
     * ----------------------------------------------------------------
     *
     * (cother - (sub_clocal ? clocal : 0)) * factor >> 8, plus clocal
     * ---------------------------------------------------------------- */
    {
        const int multiply   = !(cc_mselect == CC_MSELECT_ZERO && !cc_reverse_blend);
        int       factor_reg = 3;

        if (multiply) {
            switch (cc_mselect) {
                case CC_MSELECT_CLOCAL:
                    factor_reg = local_reg;
                    break;
                case CC_MSELECT_ALOCAL:
                    /* Broadcast a_local to all lanes */
                    addlong(ARM64_DUP_V8B_GPR(3, a_local_reg));
                    break;
                case CC_MSELECT_AOTHER:
                    /* In v3 from the alpha combine */
                    if (!alpha_used)
                        addlong(ARM64_MOVI_V2D_ZERO(3));
                    break;
                case CC_MSELECT_TEX:
                    /* Broadcast tex_a to all lanes */
                    addlong(ARM64_DUP_V8B_GPR(3, 17));
                    break;
                case CC_MSELECT_TEXRGB:
                    factor_reg = 0;
                    break;
                default:
                    addlong(ARM64_MOVI_V2D_ZERO(3));
                    break;
            }
        }

        if (!cc_sub_clocal && !cc_factor_signed) {
            /* Bytes with a factor of 1 to 256 stay bytes */
            const int dest = cc_add == 1 ? 3 : 0;

            if (multiply) {
                block_pos = codegen_scale_bytes(code_block, block_pos, dest, other_reg, factor_reg, !cc_reverse_blend);
                other_reg = dest;
            }
            if (cc_add == 1)
                addlong(ARM64_UQADD_V8B(0, other_reg, local_reg));
            else if (other_reg != 0)
                addlong(ARM64_MOV_V(0, other_reg));
        } else {
            /* Factor first, v0 can be the factor and the other colour */
            if (multiply && !cc_factor_signed) {
                if (!cc_reverse_blend) {
                    addlong(ARM64_NOT_V8B(3, factor_reg));
                    factor_reg = 3;
                }
                addlong(ARM64_UXTL_8H_8B(3, factor_reg));
            }
            if (cc_sub_clocal)
                addlong(ARM64_USUBL_8H_8B(0, other_reg, local_reg));
            else
                addlong(ARM64_UXTL_8H_8B(0, other_reg));
            if (multiply) {
                addlong(ARM64_SMULL_4S_4H(17, 0, 3));
                addlong(ARM64_SADDW_4S_4H(17, 17, 0)); /* the factor is 1 more */
                addlong(ARM64_SQSHRN_4H(0, 17, 8));
            }
            /* cc_add: add clocal back */
            if (cc_add == 1)
                addlong(ARM64_UADDW_8H_8B(0, 0, local_reg));
            /* Pack to unsigned bytes (with saturation) */
            addlong(ARM64_SQXTUN_8B_8H(0, 0));
        }
    }

    /* cc_invert_output: XOR with 0x00FFFFFF */
    if (cc_invert_output) {
        addlong(ARM64_MOVI_D_RGB_MASK(16));
        addlong(ARM64_EOR_V(0, 0, 16));
    }

    /* ================================================================
     * At this point:
     *   v0 = final combined color (packed BGRA in low 32 bits)
     *   alpha_reg = final combined alpha (if anything uses it)
     *
     * Save to v7 for fog stage.
     * ================================================================ */
    if (blend_used && dest_afunc == AFUNC_ACOLORBEFOREFOG)
        addlong(ARM64_MOV_V(7, 0));

    /* ====================================================================
     * FOG
     * ====================================================================
     * Fog simulates atmospheric haze by blending the pixel's color toward
     * a constant fog color based on distance. Objects far from the camera
     * fade into the fog; nearby objects are unaffected.
     *
     * The Voodoo supports four fog modes:
     *   - Constant fog: a fixed fog factor applied to all pixels
     *   - Z-based fog: fog factor derived from the Z depth (linear fade)
     *   - W-based fog: fog factor looked up from a 64-entry table indexed
     *     by the W value. This gives perspective-correct fog that looks
     *     more natural than Z-based fog.
     *   - Alpha-based fog: the iterated alpha value controls fog density,
     *     allowing per-vertex fog control from the application
     *
     * The blend uses fixed-point math with a denominator of 256:
     *   fog_weight = (fog_a + 1) / 256
     *   final_color = pixel_color + (fog_color - pixel_color) * fog_weight
     * This is done per-channel (R, G, B) using NEON vector math.
     *
     * At this point:
     *   v0  = final combined color (packed BGRA bytes in low 32 bits)
     *   v7  = color-before-fog copy (for ACOLORBEFOREFOG dest blend)
     *
     * Fog modifies v0. The copy in v7 preserves pre-fog color.
     *
     * After fog:
     *   v0 = fogged color (packed BGRA bytes)
     * ================================================================== */
    if (params->fogMode & FOG_ENABLE) {
        if (params->fogMode & FOG_CONSTANT) {
            /* FOG_CONSTANT: simply add fogColor to color (saturating)
             * v2 = fogColor (packed bytes from prologue) */
            addlong(ARM64_UQADD_V8B(0, 0, 2));
        } else {
            /* v3 = (FOG_ADD ? 0 : fogColor) - (FOG_MULT ? 0 : color), 16-bit lanes */
            if (params->fogMode & FOG_ADD)
                addlong(ARM64_MOVI_V2D_ZERO(3));
            if (!(params->fogMode & FOG_MULT))
                addlong(ARM64_USUBL_8H_8B(3, (params->fogMode & FOG_ADD) ? 3 : 2, 0));
            else if (!(params->fogMode & FOG_ADD))
                addlong(ARM64_UXTL_8H_8B(3, 2));

            /* Divide by 2 to prevent overflow on multiply */
            /* SSHR v3.4H, v3.4H, #1 */
            addlong(ARM64_SSHR_V4H(3, 3, 1));

            /* Compute fog_a based on fog source */
            switch (params->fogMode & (FOG_Z | FOG_ALPHA)) {
                case 0: {
                    /* w_depth table lookup */
                    /* w4 = state->w_depth */
                    addlong(ARM64_LDR_W(4, 0, STATE_w_depth));
                    /* w5 = (w_depth >> 2) & 0xff -- interpolation fraction */
                    addlong(ARM64_UBFX(5, 4, 2, 8));
                    /* w4 = (w_depth >> 10) & 0x3f -- fog table index, 2 bytes per entry */
                    addlong(ARM64_UBFX(4, 4, 10, 6));
                    addlong(ARM64_ADD_REG_X_LSL(6, 1, 4, 1));
                    /* w7 = dfog, w6 = fog */
                    addlong(ARM64_LDRB_IMM(7, 6, PARAMS_fogTable + 1));
                    addlong(ARM64_LDRB_IMM(6, 6, PARAMS_fogTable));

                    /* MUL w5, w5, w7 -- fraction * dfog */
                    addlong(ARM64_MUL(5, 5, 7));
                    /* LSR w5, w5, #10 */
                    addlong(ARM64_LSR_IMM(5, 5, 10));
                    /* ADD w4, w6, w5 -- fog_a = fog + (dfog * frac) >> 10 */
                    addlong(ARM64_ADD_REG(4, 6, 5));
                    break;
                }

                case FOG_Z:
                    /* fog_a = (z >> 20) & 0xff -- match interpreter */
                    addlong(ARM64_FMOV_W_S(4, 27));
                    addlong(ARM64_UBFX(4, 4, 20, 8));
                    break;

                case FOG_ALPHA:
                    /* fog_a = CLAMP(ia >> 12) */
                    addlong(ARM64_UMOV_W_B(4, 6, 3));
                    break;

                case FOG_W:
                    /* fog_a = (w >> 32) & 0xff -- match interpreter
                     * The interpreter masks BEFORE clamping, so values > 0xFF
                     * wrap to their low byte rather than saturating to 0xFF.
                     * The AND alone is sufficient (result always in [0,255]). */
                    addlong(ARM64_UMOV_W_B(4, 22, 4));
                    break;
            }

            /* v3 = v3 * (fog_a + 1) >> 7 (not 8 to compensate for the >>1 above).
             * The table fog can pass 255, the others not. */
            if (fog_w_depth) {
                addlong(ARM64_ADD_REG_X_LSL(5, 20, 4, 4));  /* x5 = x20 + fog_a * 16 */
                addlong(ARM64_LDR_D(16, 5, 16));            /* v16 = alookup[fog_a + 1].low64 */
            } else {
                addlong(ARM64_ADD_IMM(4, 4, 1));
                addlong(ARM64_DUP_V4H_GPR(16, 4));
            }
            addlong(ARM64_MUL_V4H(3, 3, 16));
            addlong(ARM64_SSHR_V4H(3, 3, 7));

            /* FOG_MULT: result = fog contribution only, else color + fog_diff */
            if (!(params->fogMode & FOG_MULT))
                addlong(ARM64_UADDW_8H_8B(3, 3, 0));
            /* Pack back to unsigned bytes: SQXTUN v0.8B, v3.8H */
            addlong(ARM64_SQXTUN_8B_8H(0, 3));
        }
    }

    /* ====================================================================
     * ALPHA TEST
     * ====================================================================
     * Alpha test is a binary accept/reject based on the pixel's alpha value.
     * Unlike alpha blending (which is gradual), alpha test is all-or-nothing:
     * the pixel is either fully drawn or fully discarded.
     *
     * The test compares the computed alpha against a reference value using
     * a configurable function (never, less, equal, lequal, greater, notequal,
     * gequal, always) -- same comparison ops as the depth test.
     *
     * Primary use cases:
     *   - Cutout transparency: trees, fences, chain-link textures where
     *     each texel is either fully opaque or fully transparent. The alpha
     *     channel acts as a 1-bit mask. Much cheaper than alpha blending.
     *   - Alpha-to-coverage approximation on hardware without MSAA.
     *
     * If the test fails, the pixel is skipped (no framebuffer or depth
     * buffer writes).
     *
     * Compare alpha against alphaMode byte 3 (alpha ref).
     * Skip pixel if test fails (branch to skip position).
     * ================================================================== */
    if ((params->alphaMode & 1) && (alpha_func != AFUNC_NEVER) && (alpha_func != AFUNC_ALWAYS)) {
        if (alpha_reg == 31) { /* zero, but a comparison with a constant takes 31 as SP */
            addlong(ARM64_MOV_ZERO(12));
            alpha_reg = 12;
        }
        addlong(ARM64_CMP_IMM(alpha_reg, params->alphaMode >> 24));

        /* Branch to skip if test fails. The condition is INVERTED:
         * we skip when the test is NOT met. */
        switch (alpha_func) {
            case AFUNC_LESSTHAN:
                /* Pass if alpha < ref. Skip if alpha >= ref. */
                a_skip_pos = block_pos;
                addlong(ARM64_BCOND_PLACEHOLDER(COND_CS));  /* Branch if carry set (unsigned >=) */
                break;
            case AFUNC_EQUAL:
                /* Pass if alpha == ref. Skip if alpha != ref. */
                a_skip_pos = block_pos;
                addlong(ARM64_BCOND_PLACEHOLDER(COND_NE));
                break;
            case AFUNC_LESSTHANEQUAL:
                /* Pass if alpha <= ref. Skip if alpha > ref. */
                a_skip_pos = block_pos;
                addlong(ARM64_BCOND_PLACEHOLDER(COND_HI));
                break;
            case AFUNC_GREATERTHAN:
                /* Pass if alpha > ref. Skip if alpha <= ref. */
                a_skip_pos = block_pos;
                addlong(ARM64_BCOND_PLACEHOLDER(COND_LS));
                break;
            case AFUNC_NOTEQUAL:
                /* Pass if alpha != ref. Skip if alpha == ref. */
                a_skip_pos = block_pos;
                addlong(ARM64_BCOND_PLACEHOLDER(COND_EQ));
                break;
            case AFUNC_GREATERTHANEQUAL:
                /* Pass if alpha >= ref. Skip if alpha < ref. */
                a_skip_pos = block_pos;
                addlong(ARM64_BCOND_PLACEHOLDER(COND_CC));  /* Branch if carry clear (unsigned <) */
                break;
        }
    }
    /* AFUNC_NEVER is handled by early return before the prologue. */

    /* ====================================================================
     * ALPHA BLEND
     * ====================================================================
     * Alpha blending composites the new pixel with the color already in
     * the framebuffer, creating smooth transparency effects (glass, water,
     * smoke, particle effects, etc.).
     *
     * The blend equation is:
     *   final = src_color * src_factor + dst_color * dst_factor
     *
     * Where src is the incoming pixel and dst is what's already in the
     * framebuffer. The factors are selected per-channel from:
     *   - Zero, one (trivial: discard or keep)
     *   - Source alpha, (1 - source alpha): classic transparency
     *   - Destination alpha, (1 - dest alpha): for pre-multiplied alpha
     *   - Source color, (1 - source color): for advanced effects
     *
     * To blend, the GPU must first READ the existing framebuffer pixel
     * (dst_color), which is an expensive memory access. The framebuffer
     * stores RGB565 (16-bit), so the read value must be unpacked to 8-bit
     * per channel before blending.
     *
     * The multiply-and-round sequence used here:
     *   result = (product + 1 + (product >> 8)) >> 8
     * matches the Voodoo hardware's fixed-point 8-bit multiply rounding.
     * This appears many times in the src_afunc/dest_afunc switch cases.
     *
     * Register plan:
     *   alpha_reg = src alpha, w5 = dst alpha
     *   v0  = src color, v4 = dst color (packed)
     *   x8 = fb_mem, x9 = aux_mem (pinned from prologue)
     * ================================================================== */
    if (blend_used) {
        const int dest_alpha_used = alpha_plane
            && (dest_afunc == AFUNC_ADST_ALPHA || dest_afunc == AFUNC_AOMDST_ALPHA || src_afunc == AFUNC_ADST_ALPHA || src_afunc == AFUNC_AOMDST_ALPHA || src_afunc == AFUNC_ASATURATE || (voodoo_codegen_alpha_written(params) && dest_aafunc == AFUNC_AONE));
        int       src_reg         = 0;
        int       dest_reg        = 4;

        if (dest_alpha_used)
            addlong(ARM64_LDRH_REG_LSL1(5, 9, aux_x));

        /* v4 = dest color: rgb565[] decodes the 16-bit pixel to packed BGRA */
        if (dest_afunc != AFUNC_AZERO || src_afunc == AFUNC_A_COLOR || src_afunc == AFUNC_AOM_COLOR) {
            addlong(ARM64_LDRH_REG_LSL1(6, 8, col_x));
            addlong(ARM64_LDR_S_UXTW2(4, 26, 6));
        }

        /* v3 = src * factor and v1 = dest * factor, the product rounded as
         * codegen_blend_round() has it. Factor 255 gives the colour back and
         * factor 0 gives 0: without alpha planes the dest alpha is 255.
         * alookup[] and aminuslookup[] are for the dest alpha of the plane. */
        for (int dest = 1; dest >= 0; dest--) {
            const int func        = dest ? dest_afunc : src_afunc;
            const int color_reg   = dest ? 4 : 0;
            const int other_color = dest ? 0 : 4;
            const int result_reg  = dest ? 1 : 3;
            int       factor_reg  = -1;
            int       factor_wide = 0;
            int       zero        = 0;

            switch (func) {
                case AFUNC_AZERO:
                    zero = 1;
                    break;
                case AFUNC_ASRC_ALPHA:
                    factor_reg = 16;
                    addlong(ARM64_DUP_V8B_GPR(16, alpha_reg));
                    break;
                case AFUNC_AOMSRC_ALPHA:
                    factor_reg = 16;
                    addlong(ARM64_DUP_V8B_GPR(16, alpha_reg));
                    addlong(ARM64_NOT_V8B(16, 16));
                    break;
                case AFUNC_A_COLOR:
                    factor_reg = other_color;
                    break;
                case AFUNC_AOM_COLOR:
                    factor_reg = 16;
                    addlong(ARM64_NOT_V8B(16, other_color));
                    break;
                case AFUNC_ADST_ALPHA:
                case AFUNC_AOMDST_ALPHA:
                    if (alpha_plane) {
                        factor_reg  = 16;
                        factor_wide = 1;
                        addlong(ARM64_ADD_REG_X_LSL(7, (func == AFUNC_ADST_ALPHA) ? 20 : 21, 5, 4));
                        addlong(ARM64_LDR_D(16, 7, 0));
                    } else
                        zero = func == AFUNC_AOMDST_ALPHA;
                    break;
                case AFUNC_ASATURATE: /* AFUNC_ACOLORBEFOREFOG for dest */
                    if (dest)
                        factor_reg = 7;
                    else if (alpha_plane) {
                        /* min(src_alpha, 0xFF - dst_alpha) */
                        factor_reg  = 16;
                        factor_wide = 1;
                        addlong(ARM64_EOR_MASK(6, 5, 8));
                        addlong(ARM64_CMP_REG(alpha_reg, 6));
                        addlong(ARM64_CSEL(6, 6, alpha_reg, COND_HI));
                        addlong(ARM64_ADD_REG_X_LSL(7, 20, 6, 4));
                        addlong(ARM64_LDR_D(16, 7, 0));
                    } else
                        zero = 1;
                    break;
                default: /* AFUNC_AONE */
                    break;
            }
            if (factor_reg >= 0) {
                if (factor_wide) {
                    addlong(ARM64_UXTL_8H_8B(17, color_reg));
                    addlong(ARM64_MUL_V4H(17, 17, 16));
                } else
                    addlong(ARM64_UMULL_8H_8B(17, color_reg, factor_reg));
                block_pos = codegen_blend_round(code_block, block_pos, result_reg, 17, vec_one);
            }
            if (dest)
                dest_reg = zero ? -1 : (factor_reg >= 0) ? result_reg : color_reg;
            else
                src_reg = zero ? -1 : (factor_reg >= 0) ? result_reg : color_reg;
        }

        /* v0 = src + dest with saturation */
        if (src_reg >= 0 && dest_reg >= 0)
            addlong(ARM64_UQADD_V8B(0, src_reg, dest_reg));
        else if (src_reg < 0 && dest_reg < 0)
            addlong(ARM64_MOVI_V2D_ZERO(0));
        else if (src_reg != 0)
            addlong(ARM64_MOV_V(0, (src_reg >= 0) ? src_reg : dest_reg));

        /* The alpha for the alpha plane: the factors are one or zero. */
        if (voodoo_codegen_alpha_written(params)) {
            if (dest_aafunc == AFUNC_AONE && src_aafunc == AFUNC_AONE) {
                /* AONE + AONE can pass 255; the alpha plane saturates. */
                addlong(ARM64_ADD_REG(12, alpha_reg, 5));
                addlong(ARM64_MOVZ_W(6, 0xff));
                addlong(ARM64_CMP_REG(12, 6));
                addlong(ARM64_CSEL(12, 6, 12, COND_HI));
                alpha_reg = 12;
            } else if (dest_aafunc == AFUNC_AONE)
                alpha_reg = 5;
            else if (src_aafunc != AFUNC_AONE)
                alpha_reg = 31;
        }
    }

    /* ================================================================
     * Phase 6: Depth write (alpha-buffer path)
     * ================================================================
     *
     * NOTE: Depth write is split into two separate sections:
     *   1. Here: when FBZ_ALPHA_ENABLE is set, the alpha buffer (aux_mem)
     *      stores the blended alpha value (alpha_reg = post-blend alpha).
     *      This must happen before the skip patch points because skipped
     *      pixels do NOT update the alpha buffer.
     *   2. After the FB write: when FBZ_ALPHA_ENABLE is NOT set, the aux
     *      buffer stores new_depth. This also happens before skip targets.
     * Both sections write to aux_mem; only the value written differs.
     *
     * Write depth to aux buffer when both depth write mask and
     * alpha-buffer are enabled.
     * ================================================================ */
    if ((params->fbzMode & (FBZ_DEPTH_WMASK | FBZ_ALPHA_ENABLE)) == (FBZ_DEPTH_WMASK | FBZ_ALPHA_ENABLE)) {
        /* STRH w, [x9, x, LSL #1] -- store alpha/depth to aux buffer */
        addlong(ARM64_STRH_REG_LSL1(alpha_reg, 9, aux_x));
    }

    /* ====================================================================
     * DITHERING + FRAMEBUFFER WRITE
     * ====================================================================
     * The Voodoo's framebuffer is 16-bit RGB565 (5 red, 6 green, 5 blue).
     * This gives only 65,536 possible colors, which causes visible banding
     * on smooth gradients (sky, fog, lighting ramps).
     *
     * Dithering reduces banding by adding a small position-dependent offset
     * to each color channel before truncating to 5/6 bits. Adjacent pixels
     * get different offsets, so the eye perceives an average that's closer
     * to the true color. The Voodoo uses either a 2x2 or 4x4 ordered
     * dither matrix (Bayer pattern), indexed by (x & mask, y & mask).
     *
     * The sums of dither_add[] give the same as the interpreter's tables
     * dither_rb[] and dither_g[], for the three colours at once.
     *
     * The final RGB565 pixel is packed as: (R5 << 11) | (G6 << 5) | B5
     * and written to fb_mem[x] (or fb_mem[x_tiled] if tiling is active).
     *
     * When dithering is disabled, the code simply shifts and masks:
     *   R5 = R8 >> 3, G6 = G8 >> 2, B5 = B8 >> 3
     * ================================================================== */

    if (params->fbzMode & FBZ_RGB_WMASK) {
        if (dither) {
            /* v0 = 257 * c, from which come k * c + (c >> q) and c >> 4 */
            addlong(ARM64_ZIP1_V8B(0, 0, 0));
            addlong(ARM64_USHL_V4H(1, 0, vec_dither_in));
            addlong(ARM64_USHR_V4H(0, 0, 12));
            addlong(ARM64_SUB_V4H(1, 1, 0));
            addlong(ARM64_UADDW_8H_8B(1, 1, vec_dither_add));
            /* Results from bit 4 on: clear the rest, move them to their places */
            addlong(ARM64_BIC_V4H_IMM(1, 0xf));
            addlong(ARM64_USHL_V4H(1, 1, vec_dither_out));
            addlong(ARM64_ADDV_H_4H(1, 1));
            addlong(ARM64_STR_H_REG_LSL1(1, 8, col_x));
        } else {
            /* ---- No-dither path ---- */
            addlong(ARM64_FMOV_W_S(4, 0));
            /* w4 = packed BGRA (B=byte0, G=byte1, R=byte2, A=byte3)
             * RGB565 = R[7:3] << 11 | G[7:2] << 5 | B[7:3]
             *
             * On x86-64:
             *   Blue  = (byte0 >> 3) & 0x001F
             *   Green = (byte1 << 3) & 0x07E0
             *   Red   = (byte2 << 8) & 0xF800 -- actually (byte_val << 8) then AND
             *
             * Pack RGB565 using bitfield extract/insert:
             */
            /* w5 = B = bits[7:3] -> 5-bit blue */
            addlong(ARM64_UBFX(5, 4, 3, 5));
            /* w6 = G = bits[15:10] -> 6-bit green */
            addlong(ARM64_UBFX(6, 4, 10, 6));
            /* w4 = R = bits[23:19] -> 5-bit red (safe to overwrite w4) */
            addlong(ARM64_UBFX(4, 4, 19, 5));
            /* w4 = R << 11 */
            addlong(ARM64_LSL_IMM(4, 4, 11));
            /* BFI w4, w6, #5, #6 -- insert G into bits [10:5] */
            addlong(ARM64_BFI(4, 6, 5, 6));
            /* w4 |= B (bits [4:0]) */
            addlong(ARM64_ORR_REG(4, 4, 5));
            addlong(ARM64_STRH_REG_LSL1(4, 8, col_x));
        }
    }

    /* ================================================================
     * Phase 6: Depth write (non-alpha-buffer path)
     * ================================================================
     *
     * Write new_depth to aux buffer when depth write mask and depth
     * test are enabled but alpha-buffer is NOT enabled.
     * ================================================================ */
    if (depth_written)
        addlong(ARM64_STR_H_REG_LSL1(vec_depth, 9, aux_x));

    /* ================================================================
     * Patch skip positions (z_skip, a_skip, chroma_skip, stipple_skip,
     * amask_skip): all skip to here (after framebuffer write, before
     * per-pixel increments).
     *
     * Skipped pixels (depth fail, alpha fail, chroma key, stipple) branch
     * here -- after all framebuffer and depth writes, so no pixel data is
     * committed, but the per-pixel interpolant increments below still run
     * to keep the rasterizer state consistent with the next X position.
     * ================================================================ */
    if (z_skip_pos)
        PATCH_FORWARD_BCOND(z_skip_pos);
    if (a_skip_pos)
        PATCH_FORWARD_BCOND(a_skip_pos);
    if (chroma_skip_pos)
        PATCH_FORWARD_CBxZ(chroma_skip_pos);
    if (amask_skip_pos)
        PATCH_FORWARD_TBxZ(amask_skip_pos);
    if (stipple_skip_pos) {
        if (params->fbzMode & FBZ_STIPPLE_PATT) {
            PATCH_FORWARD_BCOND(stipple_skip_pos);
        } else {
            PATCH_FORWARD_TBxZ(stipple_skip_pos);
        }
    }

    /* ====================================================================
     * PER-PIXEL INCREMENTS + LOOP
     * ====================================================================
     * The Voodoo rasterizes triangles by scanning horizontally across each
     * scanline (span). All the per-pixel state values (color, depth, texture
     * coordinates) are set up for the leftmost pixel of the span and then
     * incremented by fixed deltas (dR/dX, dZ/dX, dS/dX, dT/dX, dW/dX) for
     * each step to the right. This is called "edge walking" or "span
     * interpolation" and is far cheaper than recomputing everything per pixel.
     *
     * The increments updated here are:
     *   - ib, ig, ir, ia: iterated Blue, Green, Red, Alpha (Gouraud shading)
     *   - z: depth value (for Z-buffer mode)
     *   - tmu0 s, t, w: texture unit 0 coordinates and perspective divisor
     *   - tmu1 s, t, w: texture unit 1 coordinates (if dual-TMU)
     *   - w: global W (for W-buffer and fog)
     *   - pixel_count, texel_count: performance counters
     *
     * After incrementing, X is advanced by +1 (or -1 for right-to-left spans)
     * and the loop branches back to the top if pixels remain.
     * ================================================================== */

    /* All of them, and the counters, are vectors in the order of
     * pixel_step_rgba and pixel_step_stw, which hold the steps for the
     * drawing direction. */
    if (iter_rgba_used)
        addlong(ARM64_ADD_V4S(18, 18, 31));
    if (z_used)
        addlong(ARM64_ADD_V2S(27, 27, 28));
    if (tmu0_used)
        addlong(ARM64_ADD_V2D(19, 19, 23));
    if (tmu1_used)
        addlong(ARM64_ADD_V2D(20, 20, 24));
    if (tmu0_w_used || tmu1_w_used)
        addlong(ARM64_ADD_V2D(21, 21, 25));
    addlong(ARM64_ADD_V2D(22, 22, 26));

    /* ================================================================
     * X coordinate increment and loop back
     * ================================================================
     * ================================================================ */

    if (vec_dither_add) /* on to the next x */
        addlong(ARM64_EXT_16B(vec_dither_add, vec_dither_add, vec_dither_add, (state->xdir > 0) ? 4 : 12));
    addlong(ARM64_SUBS_IMM(27, 27, 1));
    if (state->xdir > 0) {
        /* Tiled: ones in the unused bits 6-10 carry into the tile number */
        addlong(ARM64_ADD_IMM(28, 28, tiled ? 0x7c1 : 1));
    } else {
        addlong(ARM64_SUB_IMM(28, 28, 1));
    }
    if (tiled)
        addlong(ARM64_AND_BITMASK(28, 28, 0, 21, 26)); /* ~0x7c0 */
    /* B.PL loop_jump_pos */
    {
        int32_t loop_offset = loop_jump_pos - block_pos;
        addlong(ARM64_BCOND(loop_offset, COND_PL));
    }

    /* The iterators for the next part of the span */
    if (iter_rgba_used) {
        addlong(ARM64_ADD_IMM_X(16, 0, STATE_ib));
        addlong(ARM64_ST1_V4S(18, 16));
    }
    if (tmu0_used)
        addlong(ARM64_STR_Q(19, 0, STATE_tmu0_s));
    if (tmu1_used)
        addlong(ARM64_STR_Q(20, 0, STATE_tmu1_s));
    addlong(ARM64_STP_Q(21, 22, 0, STATE_tmu0_w));
    if (z_used)
        addlong(ARM64_STR_S(27, 0, STATE_z));

    /* ================================================================
     * Epilogue: restore callee-saved registers and return
     * ================================================================ */

    for (int c = 0; c < vec_saved; c += 2)
        addlong(ARM64_LDP_D(8 + c, 9 + c, 31, (saved_count + c) * 8));
    for (int c = saved_count - 2; c > 0; c -= 2)
        addlong(ARM64_LDP_OFF_X(saved_regs[c], saved_regs[c + 1], 31, c * 8));
    addlong(ARM64_LDP_POST_X(saved_regs[0], saved_regs[1], 31, frame_size));

    /* RET */
    addlong(ARM64_RET);

    for (int tmu = 0; tmu < 2; tmu++)
        block_pos = codegen_texture_rare(code_block, state, block_pos, voodoo_arm64_coord_shift(params), tmu, &edge[tmu]);

    /* The values loaded at the start, aligned to 8 bytes */
    if (const_count || vec_const_count) {
        if (block_pos & 7)
            addlong(ARM64_NOP);
        arm64_codegen_check_patch_pos(const_adr_pos);
        *(uint32_t *) &code_block[const_adr_pos] |= OFFSET20((block_pos - const_adr_pos));
        for (int c = 0; c < const_count; c++) {
            addlong((uint32_t) const_values[c]);
            addlong((uint32_t) (const_values[c] >> 32));
        }
        for (int c = 0; c < vec_const_count; c++) {
            addlong((uint32_t) vec_const_values[c]);
            addlong((uint32_t) (vec_const_values[c] >> 32));
        }
    }
#undef USE_CONST
#undef USE_VEC_CONST
#undef NEW_VEC
#undef VEC_LEFT
#undef USE_SAVED_REG

    return block_pos;
}

/* Global kept only to satisfy 'extern int voodoo_recomp' in vid_voodoo_render.h. */
int voodoo_recomp = 0;

static inline int
arm64_codegen_set_writable(uint8_t *code_block)
{
    if (!code_block) {
        return 0;
    }
    if (arm64_jit_rwx) {
        return 1;  /* Pages are born RWX; no mprotect needed. */
    }
#if defined(__APPLE__) && defined(__aarch64__)
    if (__builtin_available(macOS 11.0, *)) {
        pthread_jit_write_protect_np(0);
    }
    return 1;
#elif defined(_WIN32)
    DWORD old_protect;
    return (VirtualProtect(code_block, BLOCK_SIZE, PAGE_READWRITE, &old_protect) != 0);
#else
    return (mprotect(code_block, BLOCK_SIZE, PROT_READ | PROT_WRITE) == 0);
#endif
}

static inline int
arm64_codegen_set_executable(uint8_t *code_block)
{
    if (!code_block) {
        return 0;
    }
    if (arm64_jit_rwx) {
        return 1;  /* Pages are born RWX; no mprotect needed. */
    }
#if defined(__APPLE__) && defined(__aarch64__)
    if (__builtin_available(macOS 11.0, *)) {
        pthread_jit_write_protect_np(1);
    }
    return 1;
#elif defined(_WIN32)
    DWORD old_protect;
    return (VirtualProtect(code_block, BLOCK_SIZE, PAGE_EXECUTE_READ, &old_protect) != 0);
#else
    return (mprotect(code_block, BLOCK_SIZE, PROT_READ | PROT_EXEC) == 0);
#endif
}

/* voodoo_codegen_tiled_key() and the property of the triangle the code depends on */
static inline int
voodoo_arm64_layout_key(const voodoo_params_t *params, const voodoo_state_t *state)
{
    return voodoo_codegen_tiled_key(params) | (voodoo_arm64_same_w(params, state) ? 4 : 0);
}

static inline void
arm64_codegen_store_cache_key(voodoo_arm64_data_t *data, voodoo_t *voodoo, voodoo_params_t *params, voodoo_state_t *state, int valid, int rejected)
{
    data->xdir           = state->xdir;
    data->alphaMode      = params->alphaMode;
    data->fbzMode        = params->fbzMode;
    data->fogMode        = params->fogMode;
    data->fbzColorPath   = params->fbzColorPath;
    data->trexInit1      = voodoo->trexInit1[0] & (1 << 18);
    data->textureMode[0] = params->textureMode[0];
    data->textureMode[1] = params->textureMode[1];
    data->tLOD[0]        = params->tLOD[0] & LOD_MASK;
    data->tLOD[1]        = params->tLOD[1] & LOD_MASK;
    data->is_tiled       = voodoo_arm64_layout_key(params, state);
    data->tDetail[0]     = voodoo_codegen_detail_key(params, 0);
    data->tDetail[1]     = voodoo_codegen_detail_key(params, 1);
    data->valid          = valid;
    data->rejected       = rejected;
}

/*
 * ========================================================================
 * JIT BLOCK CACHE + COMPILATION
 * ========================================================================
 * The Voodoo pixel pipeline has hundreds of configurable options (blend
 * modes, texture modes, fog modes, depth modes, etc.). Rather than checking
 * all these options per-pixel at runtime (slow), the JIT compiles a
 * specialized native code block for each unique combination of options.
 *
 * The compiled block contains only the instructions needed for that exact
 * configuration -- no branches, no option checks, just straight-line code
 * for the active pipeline stages. This is dramatically faster than the
 * C interpreter, which must check every option on every pixel.
 *
 * Blocks are cached in a 32-entry LRU cache per partition. When the game
 * changes rendering state (e.g., switches from opaque to transparent
 * objects), a new block is compiled for the new state. On miss, the
 * least-recently-used slot is evicted. Most games use only a handful of
 * distinct pipeline configurations per frame.
 *
 * Array layout: contiguous per-partition (partition * BLOCK_NUM + slot).
 * This keeps all 32 slots for one partition in adjacent memory, reducing
 * cache line footprint during the linear scan from ~125 lines (interleaved)
 * to ~36 lines (contiguous) on a 64-byte cache line architecture.
 *
 * On macOS ARM64, the JIT must handle W^X (write-xor-execute) memory
 * protection: code pages are made writable for compilation, then switched
 * to executable before the block can be called. The I-cache is flushed
 * after each compilation to ensure the CPU sees the new instructions.
 * The flush covers only the actual generated code size, not the full
 * BLOCK_SIZE, to minimize unnecessary cache line invalidations.
 * ======================================================================== */

/*
 * voodoo_get_block() -- find or JIT-compile a pixel pipeline block.
 *
 * Algorithm:
 *   1. Probe starting at jit[odd_even].last_block (MRU hint), scanning all
 *      32 slots for a cached block whose key matches the current state.
 *   2. On hit: update LRU timestamp, update MRU hint, return code_block.
 *   3. On miss: scan all 32 slots for the one with the smallest last_used
 *      (LRU eviction), then JIT-compile into that slot:
 *      a. Make code page writable (W^X toggle).
 *      b. Call voodoo_generate() to emit ARM64 into data->code_block.
 *      c. Check for emit overflow (block exceeded BLOCK_SIZE).
 *      d. Make code page executable and flush I-cache (narrow range).
 *   4. On reject (W^X fail or emit overflow): set last_used = 0 so the
 *      slot is evicted first on the next miss.
 *   5. Return the compiled code_block pointer, or NULL for interpreter fallback.
 *
 * odd_even selects the partition (0-3). Array layout is contiguous:
 * slot index = odd_even * BLOCK_NUM + probe.
 */
static inline void *
voodoo_get_block(voodoo_t *voodoo, voodoo_params_t *params, voodoo_state_t *state, int odd_even)
{
    int                  b                 = voodoo->jit[odd_even].last_block;
    int                  base              = odd_even * BLOCK_NUM;
    voodoo_arm64_data_t *voodoo_arm64_data = voodoo->codegen_data;
    voodoo_arm64_data_t *data;
    const int            layout_key        = voodoo_arm64_layout_key(params, state);

    /* --- Cache lookup: linear scan from MRU hint --- */
    for (uint8_t c = 0; c < BLOCK_NUM; c++) {
        int probe = (b + c) & BLOCK_MASK;
        data      = &voodoo_arm64_data[base + probe];

        if ((data->valid || data->rejected)
            && state->xdir == data->xdir
            && params->alphaMode == data->alphaMode
            && params->fbzMode == data->fbzMode
            && params->fogMode == data->fogMode
            && params->fbzColorPath == data->fbzColorPath
            && (voodoo->trexInit1[0] & (1 << 18)) == data->trexInit1
            && params->textureMode[0] == data->textureMode[0]
            && params->textureMode[1] == data->textureMode[1]
            && (params->tLOD[0] & LOD_MASK) == data->tLOD[0]
            && (params->tLOD[1] & LOD_MASK) == data->tLOD[1]
            && layout_key == data->is_tiled
            && voodoo_codegen_detail_key(params, 0) == data->tDetail[0]
            && voodoo_codegen_detail_key(params, 1) == data->tDetail[1]) {
            if (data->rejected)
                return NULL;

            /* LRU: stamp this slot as most-recently-used */
            data->last_used                  = ++voodoo->jit[odd_even].generation;
            voodoo->jit[odd_even].last_block = probe;
            return data->code_block;
        }
    }

    /* --- Cache miss: find LRU victim --- */
    {
        int      lru_slot = 0;
        uint64_t lru_min  = voodoo_arm64_data[base].last_used;
        for (int s = 1; s < BLOCK_NUM; s++) {
            if (voodoo_arm64_data[base + s].last_used < lru_min) {
                lru_min  = voodoo_arm64_data[base + s].last_used;
                lru_slot = s;
            }
        }
        data = &voodoo_arm64_data[base + lru_slot];
    }

    /* W^X: make code page writable before JIT emission. */
    if (!arm64_codegen_set_writable(data->code_block)) {
        arm64_codegen_store_cache_key(data, voodoo, params, state, 0, 1);
        data->last_used = 0;
        return NULL;
    }

    int code_size = voodoo_generate(data->code_block, voodoo, params, state, depth_op);

    if (arm64_codegen_emit_overflowed()) {
        arm64_codegen_store_cache_key(data, voodoo, params, state, 0, 1);
        data->last_used = 0;
        arm64_codegen_set_executable(data->code_block);
        return NULL;
    }

    arm64_codegen_store_cache_key(data, voodoo, params, state, 1, 0);
    data->last_used                  = ++voodoo->jit[odd_even].generation;
    voodoo->jit[odd_even].last_block = (int) (data - &voodoo_arm64_data[base]);

    /* W^X: make executable, flush I-cache (narrow range = actual code size) */
    if (!arm64_codegen_set_executable(data->code_block)) {
        arm64_codegen_store_cache_key(data, voodoo, params, state, 0, 1);
        data->last_used = 0;
        return NULL;
    }
#if defined(__aarch64__) || defined(_M_ARM64)
#    ifdef _WIN32
    FlushInstructionCache(GetCurrentProcess(), data->code_block, code_size);
#    else
    __clear_cache((char *) data->code_block, (char *) data->code_block + code_size);
#    endif
#endif

    return data->code_block;
}

/*
 * ========================================================================
 * CODEGEN INITIALIZATION
 * ========================================================================
 * One-time setup when the emulated Voodoo card is initialized:
 *
 * 1. Allocate executable memory (MAP_JIT on macOS) for compiled blocks.
 *    Each block gets BLOCK_SIZE bytes. Total allocation covers all cache
 *    slots across both render targets (odd/even double-buffering).
 *
 * 2. Build lookup tables used by the compiled code at runtime:
 *    - alookup[256]: alpha multiply factors {a, a, a, a} as NEON halfwords
 *    - aminuslookup[256]: inverse alpha {255-a, ...} for (1-alpha) blends
 *    - bilinear_lookup[512]: 4-corner bilinear filter weights, precomputed
 *      for all 256 possible sub-texel positions (16 x 16 fractional grid)
 *    - reciprocal_log2[256]: the LOD term of 1 / W
 *    - dither_add[]: what a pixel's position adds in the dithering
 *
 * These tables are stored in regular (non-executable) memory and accessed
 * by the JIT code via pointer registers loaded in the prologue.
 * ======================================================================== */

/* ========================================================================
 * voodoo_codegen_init() -- allocate executable memory + init lookup tables
 * ======================================================================== */
void
voodoo_codegen_init(voodoo_t *voodoo)
{
    voodoo_arm64_data_t *voodoo_arm64_data;
    uint32_t             slot;

    voodoo->codegen_data = plat_mmap(sizeof(voodoo_arm64_data_t) * BLOCK_NUM * 4, 0, NULL);
    if (!voodoo->codegen_data) {
        fatal("ARM64 JIT: failed to allocate codegen metadata buffer\n");
    }
    voodoo_arm64_data = voodoo->codegen_data;
    memset(voodoo_arm64_data, 0, sizeof(voodoo_arm64_data_t) * BLOCK_NUM * 4);

    for (slot = 0; slot < (uint32_t) (BLOCK_NUM * 4); slot++) {
        voodoo_arm64_data[slot].code_block = plat_mmap(BLOCK_SIZE, 1, NULL);
        if (!voodoo_arm64_data[slot].code_block) {
            while (slot > 0) {
                slot--;
                if (voodoo_arm64_data[slot].code_block) {
                    plat_munmap(voodoo_arm64_data[slot].code_block, BLOCK_SIZE);
                    voodoo_arm64_data[slot].code_block = NULL;
                }
            }
            plat_munmap(voodoo_arm64_data, sizeof(voodoo_arm64_data_t) * BLOCK_NUM * 4);
            voodoo->codegen_data = NULL;
            fatal("ARM64 JIT: failed to allocate executable code block\n");
        }
#if !defined(__APPLE__) || !defined(__aarch64__)
        if (!arm64_codegen_set_executable(voodoo_arm64_data[slot].code_block)) {
            plat_munmap(voodoo_arm64_data[slot].code_block, BLOCK_SIZE);
            voodoo_arm64_data[slot].code_block = NULL;
            while (slot > 0) {
                slot--;
                if (voodoo_arm64_data[slot].code_block) {
                    plat_munmap(voodoo_arm64_data[slot].code_block, BLOCK_SIZE);
                    voodoo_arm64_data[slot].code_block = NULL;
                }
            }
            plat_munmap(voodoo_arm64_data, sizeof(voodoo_arm64_data_t) * BLOCK_NUM * 4);
            voodoo->codegen_data = NULL;
            fatal("ARM64 JIT: failed to set code block executable\n");
        }
#endif
    }

    for (int y = 0; y < 4; y++) {
        for (int x = 0; x < 8; x++) {
            static const uint8_t add_2x2[2][2] = {
                { 2,  10 },
                { 14, 6  }
            };
            static const uint8_t add_4x4[4][4] = {
                { 0,  8,  2,  10 },
                { 12, 4,  14, 6  },
                { 3,  11, 1,  9  },
                { 15, 7,  13, 5  }
            };
            for (int c = 0; c < 4; c++) {
                dither_add[0][y][x][c] = add_4x4[y][x & 3];
                dither_add[1][y][x][c] = add_2x2[y & 1][x & 1];
            }
        }
    }

    /* Initialize per-instance JIT cache state */
    memset(voodoo->jit, 0, sizeof(voodoo->jit));

    for (uint16_t c = 0; c < 256; c++) {
        int d[4];
        int _ds = c & 0xf;
        int dt  = c >> 4;

        /* alookup: broadcast c to 4 halfword lanes (low 64 bits) */
        alookup[c].u16[0] = (uint16_t) c;
        alookup[c].u16[1] = (uint16_t) c;
        alookup[c].u16[2] = (uint16_t) c;
        alookup[c].u16[3] = (uint16_t) c;
        alookup[c].u16[4] = 0;
        alookup[c].u16[5] = 0;
        alookup[c].u16[6] = 0;
        alookup[c].u16[7] = 0;

        /* aminuslookup: broadcast (255-c) */
        aminuslookup[c].u16[0] = (uint16_t) (255 - c);
        aminuslookup[c].u16[1] = (uint16_t) (255 - c);
        aminuslookup[c].u16[2] = (uint16_t) (255 - c);
        aminuslookup[c].u16[3] = (uint16_t) (255 - c);
        aminuslookup[c].u16[4] = 0;
        aminuslookup[c].u16[5] = 0;
        aminuslookup[c].u16[6] = 0;
        aminuslookup[c].u16[7] = 0;

        /* Bilinear weights for sub-texel index c = (frac_t << 4) | frac_s.
         * frac_s = c & 0xF (0-15), frac_t = c >> 4 (0-15).
         *
         * The four bilinear sample weights (summing to 256) are:
         *   d[0] = (16 - frac_s) * (16 - frac_t)  -- top-left texel
         *   d[1] = frac_s        * (16 - frac_t)  -- top-right texel
         *   d[2] = (16 - frac_s) * frac_t          -- bottom-left texel
         *   d[3] = frac_s        * frac_t          -- bottom-right texel
         */
        d[0] = (16 - _ds) * (16 - dt);
        d[1] = _ds * (16 - dt);
        d[2] = (16 - _ds) * dt;
        d[3] = _ds * dt;

        for (int lane = 0; lane < 4; lane++) {
            if (VOODOO_ARM64_DOTPROD) {
                bilinear_lookup[c * 2].u32[lane] = c ? 0 : 255;
            } else {
                bilinear_lookup[c * 2].u16[lane]         = (uint16_t) d[0];
                bilinear_lookup[c * 2].u16[lane + 4]     = (uint16_t) d[1];
                bilinear_lookup[c * 2 + 1].u16[lane]     = (uint16_t) d[2];
                bilinear_lookup[c * 2 + 1].u16[lane + 4] = (uint16_t) d[3];
            }
        }
        if (VOODOO_ARM64_DOTPROD)
            bilinear_lookup[c * 2 + 1].u32[0] = (c ? d[0] : 255) | (d[1] << 8) | (d[2] << 16) | ((uint32_t) d[3] << 24);
    }

    /* alookup[256]: special entry for alpha=256 */
    alookup[256].u16[0] = 256;
    alookup[256].u16[1] = 256;
    alookup[256].u16[2] = 256;
    alookup[256].u16[3] = 256;
    alookup[256].u16[4] = 0;
    alookup[256].u16[5] = 0;
    alookup[256].u16[6] = 0;
    alookup[256].u16[7] = 0;

    for (int c = 0; c < 256; c++)
        reciprocal_log2[c] = ((63 - W_RECIPROCAL_LOG2_OFFSET) << 8) + logtable[c];
}

/* ========================================================================
 * voodoo_codegen_close() -- free executable memory
 * ======================================================================== */
void
voodoo_codegen_close(voodoo_t *voodoo)
{
    voodoo_arm64_data_t *voodoo_arm64_data = voodoo->codegen_data;
    uint32_t             slot;

    if (!voodoo_arm64_data) {
        return;
    }

    for (slot = 0; slot < (uint32_t) (BLOCK_NUM * 4); slot++) {
        if (voodoo_arm64_data[slot].code_block) {
            plat_munmap(voodoo_arm64_data[slot].code_block, BLOCK_SIZE);
            voodoo_arm64_data[slot].code_block = NULL;
        }
    }

    plat_munmap(voodoo_arm64_data, sizeof(voodoo_arm64_data_t) * BLOCK_NUM * 4);
    voodoo->codegen_data = NULL;
}

#endif /* VIDEO_VOODOO_CODEGEN_ARM64_H */
