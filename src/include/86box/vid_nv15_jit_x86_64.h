/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NVIDIA NV15 GeForce2: x86-64 span JIT emitter, included by vid_nv15.c only.
 *
 * Authors: xp5-org
 *
 *          Copyright 2026 xp5-org
 */
#ifndef VIDEO_NV15_JIT_X86_64_H
#define VIDEO_NV15_JIT_X86_64_H

#define NV_JIT_BLOCK_SIZE 16384

#if defined(_WIN32)
#    define NV_JIT_ABI_WIN 1
#else
#    define NV_JIT_ABI_WIN 0
#endif

/* Byte buffer the emitter writes into; a write past cap sets over, and the block is refused. */
typedef struct {
    uint8_t *p;
    int      len, cap, over;
} nv_x64_buf_t;

static void
nv_x64_b(nv_x64_buf_t *b, uint8_t v)
{
    if (b->len >= b->cap) {
        b->over = 1;
        return;
    }
    b->p[b->len++] = v;
}

/* ---- encoders ----

   Registers are numbered as the hardware numbers them, rax 0 to r15 15. w selects a 64-bit operation, else 32. A
   memory operand is base + disp32; rsp and r12 as base need a SIB byte, rbp and r13 always take the disp32 form. */
enum { X_AX, X_CX, X_DX, X_BX, X_SP, X_BP, X_SI, X_DI, X_R8, X_R9, X_R10, X_R11, X_R12, X_R13, X_R14, X_R15 };

static void
nv_x64_rex(nv_x64_buf_t *b, int w, int reg, int base, int force)
{
    uint8_t rex = 0x40 | (w ? 8 : 0) | ((reg & 8) ? 4 : 0) | ((base & 8) ? 1 : 0);

    if (rex != 0x40 || force)
        nv_x64_b(b, rex);
}

static void
nv_x64_u32(nv_x64_buf_t *b, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        nv_x64_b(b, (uint8_t) (v >> (8 * i)));
}

/* ModRM for register reg against register rm */
static void
nv_x64_rr(nv_x64_buf_t *b, int reg, int rm)
{
    nv_x64_b(b, (uint8_t) (0xc0 | ((reg & 7) << 3) | (rm & 7)));
}

/* ModRM, SIB and disp32 for register reg against [base + disp] */
static void
nv_x64_rm(nv_x64_buf_t *b, int reg, int base, int32_t disp)
{
    nv_x64_b(b, (uint8_t) (0x80 | ((reg & 7) << 3) | (base & 7)));
    if ((base & 7) == X_SP)
        nv_x64_b(b, 0x24);
    nv_x64_u32(b, (uint32_t) disp);
}

/* op reg, rm and op rm, reg for the two-operand ALU and move opcodes */
static void
nv_x64_op_rr(nv_x64_buf_t *b, uint8_t op, int w, int dst, int src)
{
    nv_x64_rex(b, w, src, dst, 0);
    nv_x64_b(b, op);
    nv_x64_rr(b, src, dst);
}

static void
nv_x64_op_load(nv_x64_buf_t *b, uint8_t op, int w, int reg, int base, int32_t disp)
{
    nv_x64_rex(b, w, reg, base, 0);
    nv_x64_b(b, op);
    nv_x64_rm(b, reg, base, disp);
}

#define nv_x64_mov_rr(b, w, d, s)        nv_x64_op_rr((b), 0x89, (w), (d), (s))
#define nv_x64_add_rr(b, w, d, s)        nv_x64_op_rr((b), 0x01, (w), (d), (s))
#define nv_x64_sub_rr(b, w, d, s)        nv_x64_op_rr((b), 0x29, (w), (d), (s))
#define nv_x64_cmp_rr(b, w, d, s)        nv_x64_op_rr((b), 0x39, (w), (d), (s))
#define nv_x64_and_rr(b, w, d, s)        nv_x64_op_rr((b), 0x21, (w), (d), (s))
#define nv_x64_or_rr(b, w, d, s)         nv_x64_op_rr((b), 0x09, (w), (d), (s))
#define nv_x64_xor_rr(b, w, d, s)        nv_x64_op_rr((b), 0x31, (w), (d), (s))
#define nv_x64_load(b, w, r, base, disp) nv_x64_op_load((b), 0x8b, (w), (r), (base), (disp))
#define nv_x64_store(b, w, r, base, disp) nv_x64_op_load((b), 0x89, (w), (r), (base), (disp))
#define nv_x64_add_load(b, w, r, base, disp) nv_x64_op_load((b), 0x03, (w), (r), (base), (disp))
#define nv_x64_lea(b, r, base, disp)     nv_x64_op_load((b), 0x8d, 1, (r), (base), (disp))

/* movzx r32, byte [base + disp] and word [base + disp]; byte and word stores */
static void
nv_x64_movzx8_load(nv_x64_buf_t *b, int r, int base, int32_t disp)
{
    nv_x64_rex(b, 0, r, base, 0);
    nv_x64_b(b, 0x0f);
    nv_x64_b(b, 0xb6);
    nv_x64_rm(b, r, base, disp);
}

static void
nv_x64_movzx16_load(nv_x64_buf_t *b, int r, int base, int32_t disp)
{
    nv_x64_rex(b, 0, r, base, 0);
    nv_x64_b(b, 0x0f);
    nv_x64_b(b, 0xb7);
    nv_x64_rm(b, r, base, disp);
}

static void
nv_x64_store8(nv_x64_buf_t *b, int r, int base, int32_t disp)
{
    nv_x64_rex(b, 0, r, base, r >= 4);
    nv_x64_b(b, 0x88);
    nv_x64_rm(b, r, base, disp);
}

static void
nv_x64_store16(nv_x64_buf_t *b, int r, int base, int32_t disp)
{
    nv_x64_b(b, 0x66);
    nv_x64_op_load(b, 0x89, 0, r, base, disp);
}

static void
nv_x64_mov_imm64(nv_x64_buf_t *b, int r, uint64_t v)
{
    nv_x64_rex(b, 1, 0, r, 0);
    nv_x64_b(b, (uint8_t) (0xb8 | (r & 7)));
    nv_x64_u32(b, (uint32_t) v);
    nv_x64_u32(b, (uint32_t) (v >> 32));
}

static void
nv_x64_mov_imm32(nv_x64_buf_t *b, int r, uint32_t v)
{
    nv_x64_rex(b, 0, 0, r, 0);
    nv_x64_b(b, (uint8_t) (0xb8 | (r & 7)));
    nv_x64_u32(b, v);
}

/* ALU op with a sign-extended imm32: ext is the ModRM reg field, 0 add, 4 and, 5 sub, 7 cmp */
static void
nv_x64_alu_imm(nv_x64_buf_t *b, int ext, int w, int r, int32_t v)
{
    nv_x64_rex(b, w, 0, r, 0);
    nv_x64_b(b, 0x81);
    nv_x64_rr(b, ext, r);
    nv_x64_u32(b, (uint32_t) v);
}

#define nv_x64_add_imm(b, w, r, v) nv_x64_alu_imm((b), 0, (w), (r), (v))
#define nv_x64_and_imm(b, w, r, v) nv_x64_alu_imm((b), 4, (w), (r), (v))
#define nv_x64_sub_imm(b, w, r, v) nv_x64_alu_imm((b), 5, (w), (r), (v))
#define nv_x64_cmp_imm(b, w, r, v) nv_x64_alu_imm((b), 7, (w), (r), (v))
#define nv_x64_xor_imm(b, w, r, v) nv_x64_alu_imm((b), 6, (w), (r), (v))

/* imul dst, src; imul dst, src, imm32 */
static void
nv_x64_imul_rr(nv_x64_buf_t *b, int w, int dst, int src)
{
    nv_x64_rex(b, w, dst, src, 0);
    nv_x64_b(b, 0x0f);
    nv_x64_b(b, 0xaf);
    nv_x64_rr(b, dst, src);
}

static void
nv_x64_imul_imm(nv_x64_buf_t *b, int w, int dst, int src, int32_t v)
{
    nv_x64_rex(b, w, dst, src, 0);
    nv_x64_b(b, 0x69);
    nv_x64_rr(b, dst, src);
    nv_x64_u32(b, (uint32_t) v);
}

/* shifts by an immediate: ext 4 shl, 5 shr, 7 sar */
static void
nv_x64_shift(nv_x64_buf_t *b, int ext, int w, int r, int n)
{
    nv_x64_rex(b, w, 0, r, 0);
    nv_x64_b(b, 0xc1);
    nv_x64_rr(b, ext, r);
    nv_x64_b(b, (uint8_t) n);
}

#define nv_x64_shl(b, w, r, n) nv_x64_shift((b), 4, (w), (r), (n))
#define nv_x64_shr(b, w, r, n) nv_x64_shift((b), 5, (w), (r), (n))
#define nv_x64_sar(b, w, r, n) nv_x64_shift((b), 7, (w), (r), (n))

/* cmovcc dst, src, with cc the low nibble of the Jcc opcode: 2 b, 3 ae, 4 e, 5 ne, 6 be, 7 a, c l, d ge, e le, f g */
static void
nv_x64_cmov(nv_x64_buf_t *b, int cc, int w, int dst, int src)
{
    nv_x64_rex(b, w, dst, src, 0);
    nv_x64_b(b, 0x0f);
    nv_x64_b(b, (uint8_t) (0x40 | cc));
    nv_x64_rr(b, dst, src);
}

static void
nv_x64_push(nv_x64_buf_t *b, int r)
{
    if (r & 8)
        nv_x64_b(b, 0x41);
    nv_x64_b(b, (uint8_t) (0x50 | (r & 7)));
}

static void
nv_x64_pop(nv_x64_buf_t *b, int r)
{
    if (r & 8)
        nv_x64_b(b, 0x41);
    nv_x64_b(b, (uint8_t) (0x58 | (r & 7)));
}

/* jcc rel32 with a placeholder; returns the offset of the rel32 to patch */
static int
nv_x64_jcc(nv_x64_buf_t *b, int cc)
{
    nv_x64_b(b, 0x0f);
    nv_x64_b(b, (uint8_t) (0x80 | cc));
    nv_x64_u32(b, 0);
    return b->len - 4;
}

static int
nv_x64_jmp(nv_x64_buf_t *b)
{
    nv_x64_b(b, 0xe9);
    nv_x64_u32(b, 0);
    return b->len - 4;
}

/* points the rel32 at at the current position, or at target */
static void
nv_x64_patch(nv_x64_buf_t *b, int at, int target)
{
    int32_t rel = target - (at + 4);

    if (at + 4 > b->cap || b->over)
        return;
    for (int i = 0; i < 4; i++)
        b->p[at + i] = (uint8_t) ((uint32_t) rel >> (8 * i));
}

#define nv_x64_here(b, at) nv_x64_patch((b), (at), (b)->len)

/* call a C function through rax; the caller keeps rsp 16-byte aligned and, under Win64, 32 bytes of shadow space */
static void
nv_x64_call(nv_x64_buf_t *b, const void *fn)
{
    nv_x64_mov_imm64(b, X_AX, (uint64_t) (uintptr_t) fn);
    nv_x64_b(b, 0xff);
    nv_x64_rr(b, 2, X_AX);
}

/* The callee-saved registers a block uses, pushed in this order; with the return address that is 7 pushes plus
   the frame below, which keeps rsp 16-byte aligned at every call. */
static const int nv_x64_saved[6] = { X_BX, X_BP, X_R12, X_R13, X_R14, X_R15 };
#define NV_X64_FRAME 0x48 /* locals plus the Win64 shadow space; 6 pushes + 8 + 0x48 = 0x80 */

static void
nv_x64_prologue(nv_x64_buf_t *b)
{
    for (int i = 0; i < 6; i++)
        nv_x64_push(b, nv_x64_saved[i]);
    nv_x64_sub_imm(b, 1, X_SP, NV_X64_FRAME);
    nv_x64_mov_rr(b, 1, X_BX, NV_JIT_ABI_WIN ? X_CX : X_DI);
}

static void
nv_x64_epilogue(nv_x64_buf_t *b)
{
    nv_x64_add_imm(b, 1, X_SP, NV_X64_FRAME);
    for (int i = 5; i >= 0; i--)
        nv_x64_pop(b, nv_x64_saved[i]);
    nv_x64_b(b, 0xc3);
}

/* The span emitter: builds one row routine for a draw state, or refuses a state it cannot draw. */

static void nv15_jit_fog(nv_jit_row_t *r);

/* What a combiner program reads, from nv15_jit_x64_plan: registers 4 primary, 5 secondary, 8 and 9 the texels and
   3 alpha the fog factor, each a bit of reads; ef says the final combiner reads E times F. */
typedef struct {
    int reads, fog, ef;
} nv_rcplan_t;

static int
nv15_jit_x64_sel_ok(uint8_t sel, nv_rcplan_t *p)
{
    int in = sel & 15, c = (sel & 0x10) ? 3 : 0;

    if ((sel >> 5) > 1)
        return 0;
    p->reads |= 1 << in;
    if (in == 14)
        p->reads |= 1 << 5; /* spare0 plus secondary reads the secondary colour */
    if (in == 3 && c == 3)
        p->fog = 1;
    return 1;
}

/* Whether stage words in and out are of the handled form; the selectors of a stage that writes nothing are not
   read. */
static int
nv15_jit_x64_stage_ok(uint32_t in, uint32_t out, nv_rcplan_t *p)
{
    if (out & ~0x38003fffu)
        return 0;
    for (int n = 0; n < 3; n++) {
        int o = (out >> (4 * n)) & 15;

        if (o && (o < 10 || o > 13))
            return 0;
    }
    if (!(out & 0xfff))
        return 1;
    for (int v = 0; v < 4; v++) {
        uint8_t sel = (uint8_t) (in >> (24 - 8 * v));

        if (!nv15_jit_x64_sel_ok(sel, p))
            return 0;
    }
    return 1;
}

/* Fills p for key k and returns 1, or returns 0 when the combiners are not of the handled form. */
static int
nv15_jit_x64_plan(const nv_dkey_t *k, nv_rcplan_t *p)
{
    uint32_t f0 = k->rc_final[0], f1 = k->rc_final[1];

    memset(p, 0, sizeof(*p));
    for (int s = 0; s < 2; s++)
        if (!nv15_jit_x64_stage_ok(k->rc_in[2 + s], k->rc_out[2 + s], p)
            || !nv15_jit_x64_stage_ok(k->rc_in[s], k->rc_out[s], p))
            return 0;
    for (int v = 0; v < 4; v++)
        if (!nv15_jit_x64_sel_ok((uint8_t) (f0 >> (24 - 8 * v)), p))
            return 0;
    if (!nv15_jit_x64_sel_ok((uint8_t) (f1 >> 8), p))
        return 0;
    if (p->reads & (1 << 15)) {
        p->ef = 1;
        if (!nv15_jit_x64_sel_ok((uint8_t) (f1 >> 24), p) || !nv15_jit_x64_sel_ok((uint8_t) (f1 >> 16), p))
            return 0;
    }
    p->fog = p->fog && k->fog;
    return 1;
}

/* Blend factors the block computes: ZERO, ONE and the source and destination colour and alpha factors. */
static int
nv15_jit_x64_factor_ok(uint32_t fn)
{
    return fn == NV_GL_ZERO || fn == NV_GL_ONE || (fn >= NV_GL_SRC_COLOR && fn <= NV_GL_ONE_MINUS_DST_COLOR);
}

static int
nv15_jit_x64_blend(const nv_dkey_t *k)
{
    if (!k->blend)
        return 1;
    if (k->beq != NV_GL_FUNC_ADD)
        return 0;
    return nv15_jit_x64_factor_ok(k->bsrc) && nv15_jit_x64_factor_ok(k->bdst);
}

/* Colour mask the block writes as if every channel were on: all four, or R G B on a target with no alpha byte,
   whose packed pixel the alpha never reaches. */
static int
nv15_jit_x64_mask_ok(const nv_dkey_t *k)
{
    return k->mask == 0x01010101 || (k->mask == 0x00010101 && k->cfmt != NV_RT_FMT_A8R8G8B8);
}

static int
nv15_jit_x64_can(const nv_dkey_t *k)
{
    nv_rcplan_t p;

    return nv15_jit_x64_plan(k, &p) && nv15_jit_x64_blend(k) && nv15_jit_x64_mask_ok(k)
        && (k->cfmt == NV_RT_FMT_R5G6B5 || k->cfmt == NV_RT_FMT_X8R8G8B8_D3D || k->cfmt == NV_RT_FMT_A8R8G8B8)
        && (!k->ztest || k->zbpp == 2 || k->zbpp == 4);
}

/* The first check of nv15_jit_x64_can that key k fails, as a short word for the refusal log; "emit" when all
   pass and the emitter ran out of room. */
static const char *
nv15_jit_x64_why(const nv_dkey_t *k)
{
    nv_rcplan_t p;

    if (!nv15_jit_x64_plan(k, &p))
        return "combiner";
    if (k->blend && k->beq != NV_GL_FUNC_ADD)
        return "blend_eq";
    if (!nv15_jit_x64_blend(k))
        return "blend_factor";
    if (!nv15_jit_x64_mask_ok(k))
        return "mask";
    if (k->cfmt != NV_RT_FMT_R5G6B5 && k->cfmt != NV_RT_FMT_X8R8G8B8_D3D && k->cfmt != NV_RT_FMT_A8R8G8B8)
        return "cfmt";
    if (k->ztest && k->zbpp != 2 && k->zbpp != 4)
        return "zbpp";
    return "emit";
}

#define NV_ROW(f) ((int32_t) offsetof(nv_jit_row_t, f))
#define NV_RC(reg, c) (NV_ROW(rc[0][0]) + 16 * (reg) + 4 * (c))
#define NV_ST(j, c) (NV_ROW(st[0][0]) + 16 * (j) + 4 * (c))

/* dst = (dst * src + 127) / 255, both 0..255; clobbers nothing else */
static void
nv_x64_mul255(nv_x64_buf_t *b, int dst, int src)
{
    nv_x64_imul_rr(b, 0, dst, src);
    nv_x64_add_imm(b, 0, dst, 127);
    nv_x64_imul_imm(b, 0, dst, dst, 0x8081);
    nv_x64_shr(b, 0, dst, 23);
}

/* r = min(r, 255) through tmp */
static void
nv_x64_min255(nv_x64_buf_t *b, int r, int tmp)
{
    nv_x64_mov_imm32(b, tmp, 255);
    nv_x64_cmp_imm(b, 0, r, 255);
    nv_x64_cmov(b, 0xf, 0, r, tmp); /* cmovg */
}

/* rdx = (rax >> shift) & 255 */
static void
nv_x64_chan(nv_x64_buf_t *b, int dst, int src, int shift)
{
    nv_x64_mov_rr(b, 0, dst, src);
    if (shift)
        nv_x64_shr(b, 0, dst, shift);
    nv_x64_and_imm(b, 0, dst, 255);
}

/* mov dword [base + disp], imm32 */
static void
nv_x64_store_imm(nv_x64_buf_t *b, int base, int32_t disp, uint32_t v)
{
    nv_x64_rex(b, 0, 0, base, 0);
    nv_x64_b(b, 0xc7);
    nv_x64_rm(b, 0, base, disp);
    nv_x64_u32(b, v);
}

/* changed[addr >> 12] = cf, addr in eax, which is consumed */
static void
nv_x64_mark(nv_x64_buf_t *b)
{
    nv_x64_shr(b, 0, X_AX, 12);
    nv_x64_add_rr(b, 1, X_AX, X_R15);
    nv_x64_load(b, 0, X_DX, X_BX, NV_ROW(cf));
    nv_x64_store8(b, X_DX, X_AX, 0);
}

/* one interpolant: r += dr, q += dq, and a carry when r reaches area */
static void
nv_x64_dda(nv_x64_buf_t *b, int j)
{
    int skip;

    nv_x64_load(b, 1, X_AX, X_BX, NV_ROW(r[0]) + 8 * j);
    nv_x64_add_load(b, 1, X_AX, X_BX, NV_ROW(dr[0]) + 8 * j);
    nv_x64_load(b, 1, X_CX, X_BX, NV_ROW(q[0]) + 8 * j);
    nv_x64_add_load(b, 1, X_CX, X_BX, NV_ROW(dq[0]) + 8 * j);
    nv_x64_op_load(b, 0x3b, 1, X_AX, X_BX, NV_ROW(area)); /* cmp rax, area */
    skip = nv_x64_jcc(b, 0xc);                            /* jl */
    nv_x64_op_load(b, 0x2b, 1, X_AX, X_BX, NV_ROW(area)); /* sub rax, area */
    nv_x64_add_imm(b, 1, X_CX, 1);
    nv_x64_here(b, skip);
    nv_x64_store(b, 1, X_AX, X_BX, NV_ROW(r[0]) + 8 * j);
    nv_x64_store(b, 1, X_CX, X_BX, NV_ROW(q[0]) + 8 * j);
}

/* A combiner value while emitting: the constant c when c >= 0, else held in register r. */
typedef struct {
    int c, r;
} nv_val_t;

static nv_val_t
nv_val_const(int c)
{
    nv_val_t v = { c, -1 };

    return v;
}

static nv_val_t
nv_val_reg(int r)
{
    nv_val_t v = { -1, r };

    return v;
}

/* v into register r */
static void
nv_val_to(nv_x64_buf_t *b, nv_val_t v, int r)
{
    if (v.c >= 0)
        nv_x64_mov_imm32(b, r, (uint32_t) v.c);
    else if (v.r != r)
        nv_x64_mov_rr(b, 0, r, v.r);
}

static void
nv_val_store(nv_x64_buf_t *b, nv_val_t v, int32_t disp)
{
    if (v.c >= 0)
        nv_x64_store_imm(b, X_BX, disp, (uint32_t) v.c);
    else
        nv_x64_store(b, 0, v.r, X_BX, disp);
}

/* Variable sel of a portion for channel ch: rgb selects the RGB portion's view. wr has bit c of entry reg set once
   this fragment has written that register's channel c; a spare register not yet written reads 0. */
static nv_val_t
nv15_jit_x64_var(nv_x64_buf_t *b, const uint8_t *wr, uint8_t sel, int rgb, int ch, int dst)
{
    int in = sel & 15, inv = sel >> 5, c = (sel & 0x10) ? 3 : rgb ? ch : 2;
    int spare = in == 6 || in == 7 || in >= 10;

    if (in == 14) {
        nv_x64_load(b, 0, dst, X_BX, NV_RC(5, c));
        if (wr[12] & (1 << c)) {
            int skip;

            nv_x64_add_load(b, 0, dst, X_BX, NV_RC(12, c));
            nv_x64_cmp_imm(b, 0, dst, 255);
            skip = nv_x64_jcc(b, 0x6); /* jbe */
            nv_x64_mov_imm32(b, dst, 255);
            nv_x64_here(b, skip);
        }
        if (inv)
            nv_x64_alu_imm(b, 6, 0, dst, 255);
        return nv_val_reg(dst);
    }
    if (in == 0 || (spare && !(wr[in] & (1 << c))))
        return nv_val_const(inv ? 255 : 0);
    nv_x64_load(b, 0, dst, X_BX, NV_RC(in, c));
    if (inv)
        nv_x64_alu_imm(b, 6, 0, dst, 255); /* xor: 255 - v for v in 0..255 */
    return nv_val_reg(dst);
}

/* x * y rounded over 255, into dst unless constant; dst may be x's or y's register */
static nv_val_t
nv15_jit_x64_mul(nv_x64_buf_t *b, nv_val_t x, nv_val_t y, int dst)
{
    if (x.c >= 0 && y.c >= 0)
        return nv_val_const((x.c * y.c + 127) / 255);
    if (x.c == 0 || y.c == 0)
        return nv_val_const(0);
    if (x.c == 255 || y.c == 255) {
        nv_val_to(b, (x.c == 255) ? y : x, dst);
        return nv_val_reg(dst);
    }
    if (x.c >= 0 || y.c >= 0) {
        nv_val_t v = (x.c >= 0) ? y : x;
        int      k = (x.c >= 0) ? x.c : y.c;

        nv_x64_imul_imm(b, 0, dst, v.r, k);
        nv_x64_add_imm(b, 0, dst, 127);
        nv_x64_imul_imm(b, 0, dst, dst, 0x8081);
        nv_x64_shr(b, 0, dst, 23);
        return nv_val_reg(dst);
    }
    if (y.r == dst)
        nv_x64_mul255(b, dst, x.r);
    else {
        nv_val_to(b, x, dst);
        nv_x64_mul255(b, dst, y.r);
    }
    return nv_val_reg(dst);
}

/* min(x + y, 255) into dst unless constant, through tmp; dst may be x's or y's register */
static nv_val_t
nv15_jit_x64_addsat(nv_x64_buf_t *b, nv_val_t x, nv_val_t y, int dst, int tmp)
{
    if (x.c >= 0 && y.c >= 0)
        return nv_val_const((x.c + y.c > 255) ? 255 : x.c + y.c);
    if (x.c == 0 || y.c == 0) {
        nv_val_to(b, (x.c == 0) ? y : x, dst);
        return nv_val_reg(dst);
    }
    if (y.c < 0 && y.r == dst) {
        nv_val_t t = x;
        x          = y;
        y          = t;
    }
    nv_val_to(b, x, dst);
    if (y.c >= 0)
        nv_x64_add_imm(b, 0, dst, y.c);
    else
        nv_x64_add_rr(b, 0, dst, y.r);
    nv_x64_min255(b, dst, tmp);
    return nv_val_reg(dst);
}

/* RGB dot product of selectors sa, sb into st slot j for all three channels: the products' sum saturated at 255. */
static void
nv15_jit_x64_dot(nv_x64_buf_t *b, const uint8_t *wr, uint8_t sa, uint8_t sb, int j)
{
    for (int ch = 0; ch < 3; ch++)
        nv_val_store(b,
                     nv15_jit_x64_mul(b, nv15_jit_x64_var(b, wr, sa, 1, ch, X_AX), nv15_jit_x64_var(b, wr, sb, 1, ch, X_CX),
                                      X_AX),
                     NV_ST(j, ch));
    nv_x64_load(b, 0, X_DX, X_BX, NV_ST(j, 0));
    nv_x64_add_load(b, 0, X_DX, X_BX, NV_ST(j, 1));
    nv_x64_add_load(b, 0, X_DX, X_BX, NV_ST(j, 2));
    nv_x64_min255(b, X_DX, X_CX);
    for (int ch = 0; ch < 3; ch++)
        nv_x64_store(b, 0, X_DX, X_BX, NV_ST(j, ch));
}

/* One general stage: both portions into st, then their outputs into rc. */
static void
nv15_jit_x64_stage(nv_x64_buf_t *b, uint8_t *wr, uint32_t ic, uint32_t oc, uint32_t ia, uint32_t oa)
{
    uint8_t got[3] = { 0 };

    if ((oc & 0x2000) && (oc & 0xff0))
        nv15_jit_x64_dot(b, wr, (uint8_t) (ic >> 24), (uint8_t) (ic >> 16), 0);
    if ((oc & 0x1000) && (oc & 0xf0f))
        nv15_jit_x64_dot(b, wr, (uint8_t) (ic >> 8), (uint8_t) ic, 1);
    for (int ch = 0; ch < 4; ch++) {
        int      rgb = ch < 3;
        uint32_t in = rgb ? ic : ia, out = rgb ? oc : oa;
        int      abo = (out >> 4) & 15, cdo = out & 15, sumo = (out >> 8) & 15;
        nv_val_t ab = nv_val_const(0), cd = nv_val_const(0);

        if (!(out & 0xfff))
            continue;
        if ((abo || sumo) && rgb && (out & 0x2000)) {
            nv_x64_load(b, 0, X_AX, X_BX, NV_ST(0, ch));
            ab = nv_val_reg(X_AX);
        } else if (abo || sumo)
            ab = nv15_jit_x64_mul(b, nv15_jit_x64_var(b, wr, (uint8_t) (in >> 24), rgb, ch, X_AX),
                                  nv15_jit_x64_var(b, wr, (uint8_t) (in >> 16), rgb, ch, X_CX), X_AX);
        if ((cdo || sumo) && rgb && (out & 0x1000)) {
            nv_x64_load(b, 0, X_DX, X_BX, NV_ST(1, ch));
            cd = nv_val_reg(X_DX);
        } else if (cdo || sumo)
            cd = nv15_jit_x64_mul(b, nv15_jit_x64_var(b, wr, (uint8_t) (in >> 8), rgb, ch, X_DX),
                                  nv15_jit_x64_var(b, wr, (uint8_t) in, rgb, ch, X_BP), X_DX);
        if (abo)
            nv_val_store(b, ab, NV_ST(0, ch));
        if (cdo)
            nv_val_store(b, cd, NV_ST(1, ch));
        if (sumo)
            nv_val_store(b, nv15_jit_x64_addsat(b, ab, cd, X_CX, X_BP), NV_ST(2, ch));
        got[0] |= (abo != 0) << ch, got[1] |= (cdo != 0) << ch, got[2] |= (sumo != 0) << ch;
    }
    for (int ch = 0; ch < 4; ch++) {
        uint32_t out = (ch < 3) ? oc : oa;
        int      o[3] = { (int) ((out >> 4) & 15), (int) (out & 15), (int) ((out >> 8) & 15) };

        for (int j = 0; j < 3; j++)
            if (o[j] && (got[j] & (1 << ch))) {
                nv_x64_load(b, 0, X_AX, X_BX, NV_ST(j, ch));
                nv_x64_store(b, 0, X_AX, X_BX, NV_RC(o[j], ch));
                wr[o[j]] |= (uint8_t) (1 << ch);
            }
    }
}

/* The fragment colour into s[0..3]: the inputs into rc, the two general stages, the final combiner. */
static void
nv15_jit_x64_combine(nv_x64_buf_t *b, const nv_dkey_t *k, const nv_rcplan_t *p, const int *s)
{
    uint8_t  wr[16] = { 0 };
    uint32_t f0 = k->rc_final[0], f1 = k->rc_final[1];

    /* each unit a combiner reads, through the sampler its key word picks */
    for (int u = 0; u < 2; u++)
        if (p->reads & (1 << (8 + u))) {
            nv_x64_mov_rr(b, 1, NV_JIT_ABI_WIN ? X_CX : X_DI, X_BX);
            nv_x64_mov_imm32(b, NV_JIT_ABI_WIN ? X_DX : X_SI, (uint32_t) u);
            nv_x64_call(b, (const void *) nv15_jit_tex_pick(k->tex[u]));
        }
    if (p->fog) {
        nv_x64_mov_rr(b, 1, NV_JIT_ABI_WIN ? X_CX : X_DI, X_BX);
        nv_x64_call(b, (const void *) nv15_jit_fog);
    }
    for (int reg = 4; reg <= 5; reg++)
        if (p->reads & (1 << reg))
            for (int c = 0; c < 4; c++) {
                nv_x64_movzx8_load(b, X_AX, X_BX, NV_ROW(q[0]) + 8 * (4 * (reg - 4) + c));
                nv_x64_store(b, 0, X_AX, X_BX, NV_RC(reg, c));
            }
    for (int st = 0; st < 2; st++)
        nv15_jit_x64_stage(b, wr, k->rc_in[2 + st], k->rc_out[2 + st], k->rc_in[st], k->rc_out[st]);
    if (p->ef) {
        for (int ch = 0; ch < 3; ch++)
            nv_val_store(b,
                         nv15_jit_x64_mul(b, nv15_jit_x64_var(b, wr, (uint8_t) (f1 >> 24), 1, ch, X_AX),
                                          nv15_jit_x64_var(b, wr, (uint8_t) (f1 >> 16), 1, ch, X_CX), X_AX),
                         NV_RC(15, ch));
        wr[15] = 7;
    }
    for (int ch = 0; ch < 3; ch++) {
        nv_val_t a  = nv15_jit_x64_var(b, wr, (uint8_t) (f0 >> 24), 1, ch, X_AX);
        nv_val_t bv = nv15_jit_x64_var(b, wr, (uint8_t) (f0 >> 16), 1, ch, X_CX);
        nv_val_t ia, ab, c, t;

        if (a.c >= 0)
            ia = nv_val_const(255 - a.c);
        else {
            nv_x64_mov_rr(b, 0, s[ch], a.r);
            nv_x64_alu_imm(b, 6, 0, s[ch], 255);
            ia = nv_val_reg(s[ch]);
        }
        ab = nv15_jit_x64_mul(b, a, bv, X_AX);
        c  = nv15_jit_x64_var(b, wr, (uint8_t) (f0 >> 8), 1, ch, X_CX);
        t  = nv15_jit_x64_mul(b, ia, c, (ia.c >= 0) ? X_CX : s[ch]);
        ab = nv15_jit_x64_addsat(b, ab, t, X_AX, X_DX);
        ab = nv15_jit_x64_addsat(b, ab, nv15_jit_x64_var(b, wr, (uint8_t) f0, 1, ch, X_CX), X_AX, X_DX);
        nv_val_to(b, ab, s[ch]);
    }
    nv_val_to(b, nv15_jit_x64_var(b, wr, (uint8_t) (f1 >> 8), 0, 0, X_AX), s[3]);
}

/* Fail jump cc after cmp a, b for a test that passes when a func b, unsigned; -1 for ALWAYS, 0x10 for NEVER. */
static int
nv15_jit_x64_failcc(int func)
{
    static const int cc[8] = { 0x10, 0x3, 0x5, 0x7, 0x6, 0x4, 0x2, -1 };

    return cc[func & 7];
}

static int
nv15_jit_x64_failjmp(nv_x64_buf_t *b, int func)
{
    int cc = nv15_jit_x64_failcc(func);

    if (cc < 0)
        return -1;
    return (cc == 0x10) ? nv_x64_jmp(b) : nv_x64_jcc(b, cc);
}

/* edx = channel i of the stored pixel in ebp, unpacked as nv15_3d_unpack does; clobbers ecx */
static void
nv15_jit_x64_dchan(nv_x64_buf_t *b, const nv_dkey_t *k, int i)
{
    static const int sh[3][5] = { { 11, 0, 3, 13, 7 }, { 5, 63, 2, 9, 3 }, { 0, 31, 3, 2, 7 } };

    if (k->cfmt != NV_RT_FMT_R5G6B5) {
        nv_x64_chan(b, X_DX, X_BP, (i < 3) ? 16 - 8 * i : 24);
        return;
    }
    nv_x64_mov_rr(b, 0, X_DX, X_BP);
    if (sh[i][0])
        nv_x64_shr(b, 0, X_DX, sh[i][0]);
    if (sh[i][1])
        nv_x64_and_imm(b, 0, X_DX, sh[i][1]);
    nv_x64_shl(b, 0, X_DX, sh[i][2]);
    nv_x64_mov_rr(b, 0, X_CX, X_BP);
    nv_x64_shr(b, 0, X_CX, sh[i][3]);
    nv_x64_and_imm(b, 0, X_CX, sh[i][4]);
    nv_x64_or_rr(b, 0, X_DX, X_CX);
}

/* r = blend factor fn for channel i. sreg = source channel, [rsp] = source alpha, edx = destination channel, ebp =
   stored pixel. */
static void
nv15_jit_x64_factor(nv_x64_buf_t *b, const nv_dkey_t *k, uint32_t fn, int sreg, int r)
{
    uint32_t base = (fn >= NV_GL_SRC_COLOR) ? (fn & ~1u) : fn;

    if (base == NV_GL_SRC_COLOR)
        nv_x64_mov_rr(b, 0, r, sreg);
    else if (base == NV_GL_SRC_COLOR + 2)
        nv_x64_load(b, 0, r, X_SP, 0);
    else if (base == NV_GL_DST_ALPHA) {
        if (k->cfmt == NV_RT_FMT_A8R8G8B8)
            nv_x64_chan(b, r, X_BP, 24);
        else
            nv_x64_mov_imm32(b, r, 255);
    } else if (base == NV_GL_DST_COLOR)
        nv_x64_mov_rr(b, 0, r, X_DX);
    if (fn >= NV_GL_SRC_COLOR && (fn & 1))
        nv_x64_xor_imm(b, 0, r, 255);
}

/* Stack slots past the Win64 shadow space: the depth surface word as the fragment found it. */
#define NV_X64_ZW 0x20

/* Whether stencil op op changes the stencil byte under write mask wm: KEEP, an unknown op or mask 0 do not. */
static int
nv15_jit_x64_sop_writes(uint32_t op, uint32_t wm)
{
    return wm && (op == NV_GL_ZERO || op == NV_GL_REPLACE || op == NV_GL_INCR || op == NV_GL_DECR
                  || op == NV_GL_INVERT || op == NV_GL_INCR_WRAP || op == NV_GL_DECR_WRAP);
}

/* ebp = the Z24S8 word in ebp with its stencil byte after op under the write mask, as nv15_stencil_upd; clobbers
   ecx. */
static void
nv15_jit_x64_sop(nv_x64_buf_t *b, const nv_dkey_t *k, uint32_t op)
{
    int skip = -1;

    if (!nv15_jit_x64_sop_writes(op, k->swmask))
        return;
    if (op == NV_GL_ZERO)
        nv_x64_xor_rr(b, 0, X_CX, X_CX);
    else if (op == NV_GL_REPLACE)
        nv_x64_mov_imm32(b, X_CX, k->sref);
    else {
        nv_x64_mov_rr(b, 0, X_CX, X_BP);
        nv_x64_and_imm(b, 0, X_CX, 255);
        if (op == NV_GL_INCR) {
            nv_x64_cmp_imm(b, 0, X_CX, 255);
            skip = nv_x64_jcc(b, 0x4); /* je: saturated */
            nv_x64_add_imm(b, 0, X_CX, 1);
        } else if (op == NV_GL_DECR) {
            nv_x64_cmp_imm(b, 0, X_CX, 0);
            skip = nv_x64_jcc(b, 0x4); /* je: already 0 */
            nv_x64_sub_imm(b, 0, X_CX, 1);
        } else if (op == NV_GL_INVERT)
            nv_x64_xor_imm(b, 0, X_CX, 255);
        else if (op == NV_GL_INCR_WRAP) {
            nv_x64_add_imm(b, 0, X_CX, 1);
            nv_x64_and_imm(b, 0, X_CX, 255);
        } else {
            nv_x64_sub_imm(b, 0, X_CX, 1);
            nv_x64_and_imm(b, 0, X_CX, 255);
        }
        if (skip >= 0)
            nv_x64_here(b, skip);
    }
    nv_x64_and_imm(b, 0, X_CX, (int32_t) k->swmask);
    nv_x64_and_imm(b, 0, X_BP, (int32_t) ~k->swmask);
    nv_x64_or_rr(b, 0, X_BP, X_CX);
}

/* Stores ebp at [rdx] and marks the page when the word changed. Returns the skip jump for the caller to patch. */
static int
nv15_jit_x64_zstore(nv_x64_buf_t *b)
{
    int same;

    nv_x64_op_load(b, 0x3b, 0, X_BP, X_SP, NV_X64_ZW); /* cmp ebp, [rsp + zw] */
    same = nv_x64_jcc(b, 0x4);                          /* je */
    nv_x64_store(b, 0, X_BP, X_DX, 0);
    nv_x64_mark(b);
    return same;
}

/* eax = the depth offset, rdx its host address */
static void
nv15_jit_x64_zaddr(nv_x64_buf_t *b)
{
    nv_x64_load(b, 0, X_AX, X_BX, NV_ROW(za));
    nv_x64_and_rr(b, 0, X_AX, X_R13);
    nv_x64_mov_rr(b, 1, X_DX, X_AX);
    nv_x64_add_rr(b, 1, X_DX, X_R12);
}

/* Writes the block for key k into code, at most cap bytes. Returns its length, or 0 when refused, and the
   key's rows then run on the interpreter. The block draws one covered run of a row and must write exactly the
   bytes nv15_3d_span writes for that run. Its one argument is a pointer to an nv_jit_row_t, in rdi under the
   System V ABI and in rcx under Win64; the prologue moves it to rbx, which the block keeps for its whole run. */
static int
nv15_jit_x64_emit(uint8_t *code, int cap, const nv_dkey_t *k)
{
    nv_x64_buf_t b  = { code, 0, cap, 0 };
    nv_rcplan_t  p;
    int          zf = k->zfunc & 7, top, fail[2] = { -1, -1 };
    int          usez = !k->sten && k->ztest && !(zf == 7 && !k->zwrite);
    int          s[4] = { X_R8, X_R9, X_R10, X_R11 };
    int          needw, sfail = -1, zfail = -1, nj = 0, next[8], over;

    if (!nv15_jit_x64_can(k))
        return 0;
    nv15_jit_x64_plan(k, &p);
    /* edge weights: textures, fog, and colour, which nv15_jit_pcol reads on a perspective triangle */
    needw = (p.reads & 0x300) || p.fog || (!k->flat && (p.reads & 0x30));
    nv_x64_prologue(&b);
    nv_x64_load(&b, 1, X_R12, X_BX, NV_ROW(vram));
    nv_x64_load(&b, 0, X_R13, X_BX, NV_ROW(vmask));
    nv_x64_load(&b, 0, X_R14, X_BX, NV_ROW(n));
    nv_x64_load(&b, 1, X_R15, X_BX, NV_ROW(changed));
    top = b.len;

    /* the alpha test, which kills the fragment before depth */
    if (k->atest) {
        nv15_jit_x64_combine(&b, k, &p, s);
        nv_x64_load(&b, 0, X_CX, X_BX, NV_ROW(aref));
        nv_x64_cmp_rr(&b, 0, X_R11, X_CX);
        fail[0] = nv15_jit_x64_failjmp(&b, (int) k->afunc);
    }

    /* depth test and write; eax keeps the depth address for the changed mark */
    if (usez) {
        nv_x64_load(&b, 0, X_AX, X_BX, NV_ROW(za));
        nv_x64_and_rr(&b, 0, X_AX, X_R13);
        nv_x64_mov_rr(&b, 1, X_DX, X_AX);
        nv_x64_add_rr(&b, 1, X_DX, X_R12);
        if (k->zbpp == 2)
            nv_x64_movzx16_load(&b, X_CX, X_DX, 0);
        else {
            nv_x64_load(&b, 0, X_CX, X_DX, 0);
            nv_x64_shr(&b, 0, X_CX, 8);
        }
        nv_x64_load(&b, 0, X_BP, X_BX, NV_ROW(q[8]));
        if (k->zbpp == 2) {
            nv_x64_add_imm(&b, 0, X_BP, NV_Z16_SUB_HALF);
            nv_x64_shr(&b, 0, X_BP, NV_Z16_SUB_SHIFT);
        }
        nv_x64_cmp_rr(&b, 0, X_BP, X_CX); /* z against the stored zs, unsigned */
        fail[1] = nv15_jit_x64_failjmp(&b, zf);
        if (k->zwrite) {
            if (k->zbpp == 2)
                nv_x64_store16(&b, X_BP, X_DX, 0);
            else {
                nv_x64_load(&b, 0, X_CX, X_DX, 0);
                nv_x64_and_imm(&b, 0, X_CX, 255);
                nv_x64_shl(&b, 0, X_BP, 8);
                nv_x64_or_rr(&b, 0, X_BP, X_CX);
                nv_x64_store(&b, 0, X_BP, X_DX, 0);
            }
            nv_x64_mark(&b);
        }
    }

    /* stencil and depth tests, then one store of the Z24S8 word; the word as found stays at [rsp + zw] */
    if (k->sten) {
        nv15_jit_x64_zaddr(&b);
        nv_x64_load(&b, 0, X_CX, X_DX, 0);
        nv_x64_store(&b, 0, X_CX, X_SP, NV_X64_ZW);
        if ((k->sfunc & 7) != 7) {
            nv_x64_mov_rr(&b, 0, X_BP, X_CX);
            nv_x64_and_imm(&b, 0, X_BP, (int32_t) k->smask);
            nv_x64_mov_imm32(&b, X_CX, k->sref & k->smask);
            nv_x64_cmp_rr(&b, 0, X_CX, X_BP); /* ref & mask against stored & mask, unsigned */
            sfail = nv15_jit_x64_failjmp(&b, (int) k->sfunc);
        }
        if (k->ztest && zf != 7) {
            nv_x64_load(&b, 0, X_CX, X_SP, NV_X64_ZW);
            nv_x64_shr(&b, 0, X_CX, 8);
            nv_x64_load(&b, 0, X_BP, X_BX, NV_ROW(q[8]));
            nv_x64_cmp_rr(&b, 0, X_BP, X_CX);
            zfail = nv15_jit_x64_failjmp(&b, zf);
        }
        if (k->ztest && k->zwrite) {
            nv_x64_load(&b, 0, X_BP, X_BX, NV_ROW(q[8]));
            nv_x64_shl(&b, 0, X_BP, 8);
            nv_x64_load(&b, 0, X_CX, X_SP, NV_X64_ZW);
            nv_x64_and_imm(&b, 0, X_CX, 255);
            nv_x64_or_rr(&b, 0, X_BP, X_CX);
        } else
            nv_x64_load(&b, 0, X_BP, X_SP, NV_X64_ZW);
        nv15_jit_x64_sop(&b, k, k->szpass);
        if ((k->ztest && k->zwrite) || nv15_jit_x64_sop_writes(k->szpass, k->swmask)) {
            /* nv_x64_here reads b.len: the store must be emitted before the patch is called */
            int same = nv15_jit_x64_zstore(&b);

            nv_x64_here(&b, same);
        }
    }

    if (!k->atest)
        nv15_jit_x64_combine(&b, k, &p, s);

    /* blend against the stored colour */
    nv_x64_load(&b, 0, X_AX, X_BX, NV_ROW(ca));
    nv_x64_and_rr(&b, 0, X_AX, X_R13);
    if (k->blend) {
        uint32_t fs = k->bsrc, fd = k->bdst;

        nv_x64_mov_rr(&b, 1, X_DX, X_AX);
        nv_x64_add_rr(&b, 1, X_DX, X_R12);
        if (k->cfmt == NV_RT_FMT_R5G6B5)
            nv_x64_movzx16_load(&b, X_BP, X_DX, 0); /* old */
        else
            nv_x64_load(&b, 0, X_BP, X_DX, 0);
        nv_x64_mov_rr(&b, 0, X_CX, X_R11); /* source alpha, kept while channel 3 changes r11 */
        nv_x64_store(&b, 0, X_CX, X_SP, 0);
        /* only A8R8G8B8 stores alpha, so the other formats skip channel 3 */
        for (int i = 0; i < ((k->cfmt == NV_RT_FMT_A8R8G8B8) ? 4 : 3); i++) {
            nv15_jit_x64_dchan(&b, k, i);
            if (fd > NV_GL_ONE)
                nv15_jit_x64_factor(&b, k, fd, s[i], X_AX);
            if (fs > NV_GL_ONE)
                nv15_jit_x64_factor(&b, k, fs, s[i], X_CX);
            if (fd == NV_GL_ZERO)
                nv_x64_xor_rr(&b, 0, X_DX, X_DX);
            else if (fd > NV_GL_ONE)
                nv_x64_mul255(&b, X_DX, X_AX);
            if (fs == NV_GL_ZERO)
                nv_x64_xor_rr(&b, 0, s[i], s[i]);
            else if (fs > NV_GL_ONE)
                nv_x64_mul255(&b, s[i], X_CX);
            if (fd != NV_GL_ZERO) {
                nv_x64_add_rr(&b, 0, s[i], X_DX);
                if (fs != NV_GL_ZERO)
                    nv_x64_min255(&b, s[i], X_CX);
            }
        }
        nv_x64_load(&b, 0, X_AX, X_BX, NV_ROW(ca));
        nv_x64_and_rr(&b, 0, X_AX, X_R13);
    }

    /* pack, store, mark, count */
    if (k->cfmt == NV_RT_FMT_R5G6B5 && k->dither) {
        /* nv15_dither565 on each channel: ebp = dth[(ca / 2) mod 4], R and B (32 c + 2 ebp) >> 8 up to 31,
           G (32 c + ebp) >> 7 up to 63 */
        nv_x64_mov_rr(&b, 0, X_BP, X_AX);
        nv_x64_shr(&b, 0, X_BP, 1);
        nv_x64_and_imm(&b, 0, X_BP, 3);
        nv_x64_shl(&b, 0, X_BP, 2);
        nv_x64_add_rr(&b, 1, X_BP, X_BX);
        nv_x64_load(&b, 0, X_BP, X_BP, NV_ROW(dth[0]));
        for (int i = 0; i < 3; i++) {
            int r = (i == 0) ? X_CX : X_DX, top = (i == 1) ? 63 : 31;

            nv_x64_mov_rr(&b, 0, r, s[i]);
            nv_x64_shl(&b, 0, r, 5);
            nv_x64_add_rr(&b, 0, r, X_BP);
            if (i != 1)
                nv_x64_add_rr(&b, 0, r, X_BP);
            nv_x64_shr(&b, 0, r, (i == 1) ? 7 : 8);
            nv_x64_mov_imm32(&b, s[i], (uint32_t) top);
            nv_x64_cmp_imm(&b, 0, r, top);
            nv_x64_cmov(&b, 0xf, 0, r, s[i]); /* cmovg */
            if (i == 0)
                nv_x64_shl(&b, 0, X_CX, NV_PX565_R_SHIFT);
            else {
                if (i == 1)
                    nv_x64_shl(&b, 0, X_DX, NV_PX565_G_SHIFT);
                nv_x64_or_rr(&b, 0, X_CX, X_DX);
            }
        }
        nv_x64_mov_rr(&b, 1, X_DX, X_AX);
        nv_x64_add_rr(&b, 1, X_DX, X_R12);
        nv_x64_store16(&b, X_CX, X_DX, 0);
    } else if (k->cfmt == NV_RT_FMT_R5G6B5) {
        nv_x64_mov_rr(&b, 0, X_CX, s[0]);
        nv_x64_shr(&b, 0, X_CX, 3);
        nv_x64_shl(&b, 0, X_CX, NV_PX565_R_SHIFT);
        nv_x64_mov_rr(&b, 0, X_DX, s[1]);
        nv_x64_shr(&b, 0, X_DX, 2);
        nv_x64_shl(&b, 0, X_DX, NV_PX565_G_SHIFT);
        nv_x64_or_rr(&b, 0, X_CX, X_DX);
        nv_x64_mov_rr(&b, 0, X_DX, s[2]);
        nv_x64_shr(&b, 0, X_DX, 3);
        nv_x64_or_rr(&b, 0, X_CX, X_DX);
        nv_x64_mov_rr(&b, 1, X_DX, X_AX);
        nv_x64_add_rr(&b, 1, X_DX, X_R12);
        nv_x64_store16(&b, X_CX, X_DX, 0);
    } else {
        nv_x64_mov_rr(&b, 0, X_CX, s[0]);
        nv_x64_shl(&b, 0, X_CX, 16);
        nv_x64_mov_rr(&b, 0, X_DX, s[1]);
        nv_x64_shl(&b, 0, X_DX, 8);
        nv_x64_or_rr(&b, 0, X_CX, X_DX);
        nv_x64_or_rr(&b, 0, X_CX, s[2]);
        if (k->cfmt == NV_RT_FMT_A8R8G8B8) {
            nv_x64_mov_rr(&b, 0, X_DX, s[3]);
            nv_x64_shl(&b, 0, X_DX, 24);
            nv_x64_or_rr(&b, 0, X_CX, X_DX);
        }
        nv_x64_mov_rr(&b, 1, X_DX, X_AX);
        nv_x64_add_rr(&b, 1, X_DX, X_R12);
        nv_x64_store(&b, 0, X_CX, X_DX, 0);
    }
    nv_x64_mark(&b);
    nv_x64_load(&b, 0, X_AX, X_BX, NV_ROW(pixels));
    nv_x64_add_imm(&b, 0, X_AX, 1);
    nv_x64_store(&b, 0, X_AX, X_BX, NV_ROW(pixels));

    /* stencil and depth fail paths: their stencil op, then the next pixel */
    for (int i = 0; i < 2; i++)
        if (fail[i] >= 0)
            next[nj++] = fail[i];
    over = (sfail >= 0 || zfail >= 0) ? nv_x64_jmp(&b) : -1;
    for (int i = 0; i < 2; i++) {
        int      j  = i ? zfail : sfail;
        uint32_t op = i ? k->szfail : k->sfail;

        if (j < 0)
            continue;
        if (!nv15_jit_x64_sop_writes(op, k->swmask)) {
            next[nj++] = j;
            continue;
        }
        nv_x64_here(&b, j);
        nv15_jit_x64_zaddr(&b);
        nv_x64_load(&b, 0, X_BP, X_SP, NV_X64_ZW);
        nv15_jit_x64_sop(&b, k, op);
        next[nj++] = nv15_jit_x64_zstore(&b);
        next[nj++] = nv_x64_jmp(&b);
    }
    if (over >= 0)
        nv_x64_here(&b, over);

    /* the next pixel */
    for (int i = 0; i < nj; i++)
        nv_x64_here(&b, next[i]);
    nv_x64_load(&b, 0, X_AX, X_BX, NV_ROW(ca));
    nv_x64_add_imm(&b, 0, X_AX, (k->cfmt == NV_RT_FMT_R5G6B5) ? 2 : 4);
    nv_x64_store(&b, 0, X_AX, X_BX, NV_ROW(ca));
    if (usez || k->sten) {
        nv_x64_load(&b, 0, X_AX, X_BX, NV_ROW(za));
        nv_x64_add_imm(&b, 0, X_AX, k->sten ? 4 : (int32_t) k->zbpp);
        nv_x64_store(&b, 0, X_AX, X_BX, NV_ROW(za));
        if (usez || k->ztest)
            nv_x64_dda(&b, 8);
    }
    if (needw) {
        nv_x64_load(&b, 1, X_DX, X_BX, NV_ROW(t));
        for (int i = 0; i < 3; i++) {
            nv_x64_load(&b, 1, X_AX, X_DX, (int32_t) (offsetof(nv_tri_t, dx) + 8 * i));
            nv_x64_op_load(&b, 0x01, 1, X_AX, X_BX, NV_ROW(w[0]) + 8 * i); /* add [w + 8i], rax */
        }
    }
    /* colour for the next pixel: nv15_jit_pcol on a perspective triangle, else the integer steps */
    if (!k->flat && (p.reads & 0x30)) {
        int lin, done;

        nv_x64_load(&b, 0, X_AX, X_BX, NV_ROW(pcol));
        nv_x64_cmp_imm(&b, 0, X_AX, 0);
        lin = nv_x64_jcc(&b, 0x4); /* je */
        nv_x64_mov_rr(&b, 1, NV_JIT_ABI_WIN ? X_CX : X_DI, X_BX);
        nv_x64_call(&b, (const void *) nv15_jit_pcol);
        done = nv_x64_jmp(&b);
        nv_x64_here(&b, lin);
        for (int reg = 4; reg <= 5; reg++)
            if (p.reads & (1 << reg))
                for (int c = 0; c < 4; c++)
                    nv_x64_dda(&b, 4 * (reg - 4) + c);
        nv_x64_here(&b, done);
    }
    nv_x64_sub_imm(&b, 1, X_R14, 1);
    nv_x64_patch(&b, nv_x64_jcc(&b, 0x5), top); /* jnz */
    nv_x64_epilogue(&b);
    return b.over ? 0 : b.len;
}

#endif
