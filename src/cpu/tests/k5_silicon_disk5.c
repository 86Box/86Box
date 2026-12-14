/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          AMD-K5 timing model -- the group encoders for disk 5.
 *
 *          The fifth measurement disk exists for the rows the first four
 *          could not answer: forms no instrument anywhere has timed (packed
 *          BCD, FIDIV with a 16-bit divisor), the defects of the earlier
 *          disks' own harnesses, and the twelve rows where disk 1 and the
 *          InstLatx64 dump disagree. It brought a hundred and eighteen
 *          groups none of the earlier disks assemble, which is why they are
 *          here rather than in k5_silicon_test.c: that file already holds
 *          the replay engine and the encoders for disks 1, 3 and 4.
 *
 *          Every byte sequence below is what nasm assembles from the
 *          corresponding template in the disk's own source, in a
 *          16-bit real-mode code segment -- so a 32-bit operand carries 66h
 *          and a 32-bit address 67h, and both reach the model as prefixes.
 *          A group here that does not encode what that source assembles is
 *          scoring the model against a measurement of something else.
 *
 *          The disk itself ran on onethirdxcubed's AMD-K5 PR133; the figures
 *          these groups are scored against are their measurements.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
#include <stdarg.h>
#include <stdint.h>

#include "k5_silicon_groups.h"

/* The x87 escapes, named as the template names them. */
#define ESC_D8 0xd8
#define ESC_D9 0xd9
#define ESC_DA 0xda
#define ESC_DB 0xdb
#define ESC_DC 0xdc
#define ESC_DD 0xdd
#define ESC_DE 0xde
#define ESC_DF 0xdf

/* The register-form x87 ModR/M bytes the disk uses, by name. */
#define FLD_ST0     0xc0 /* d9 c0  fld st0            */
#define FLD_ST1     0xc1 /* d9 c1  fld st1            */
#define FXCH_ST1    0xc9 /* d9 c9  fxch st1           */
#define FSTP_ST0    0xd8 /* dd d8  fstp st0           */
#define FSTP_ST1    0xd9 /* dd d9  fstp st1           */
#define FNOP        0xd0 /* d9 d0  fnop               */
#define FDECSTP     0xf6 /* d9 f6  fdecstp            */
#define FINCSTP     0xf7 /* d9 f7  fincstp            */
#define FRNDINT     0xfc /* d9 fc  frndint            */
#define FSCALE      0xfd /* d9 fd  fscale             */
#define FTST        0xe4 /* d9 e4  ftst               */
#define FXAM        0xe5 /* d9 e5  fxam               */
#define FCOM_ST1    0xd1 /* d8 d1  fcom st1           */
#define FCOM_ST2    0xd2 /* d8 d2  fcom st2           */
#define FCOMP_ST1   0xd9 /* d8 d9  fcomp st1          */
#define FUCOM_ST1   0xe1 /* dd e1  fucom st1          */
#define FADD_ST0ST1 0xc1 /* d8 c1  fadd st0, st1      */
#define FADD_ST2    0xc2 /* dc c2  fadd st2, st0      */
#define FADDP_ST1   0xc1 /* de c1  faddp st1, st0     */
#define FDIV_ST0ST1 0xf1 /* d8 f1  fdiv st0, st1      */

/* Memory-form opcode extensions, by width. FLD is /0 for the two float
   widths and DB /5 for the 80-bit one; FSTP is /3 and DB /7. */
#define LD32_ESC ESC_D9
#define LD32_EXT 0
#define LD64_ESC ESC_DD
#define LD64_EXT 0
#define LD80_ESC ESC_DB
#define LD80_EXT 5
#define ST32_ESC ESC_D9
#define ST32_EXT 3
#define ST64_ESC ESC_DD
#define ST64_EXT 3
#define ST80_ESC ESC_DB
#define ST80_EXT 7

/* `fnstsw m16` is DD /7 -- the same escape as the 64-bit float store and a
   different extension, which is why the extension is spelled out here. */
#define FNSTSW_M_ESC ESC_DD
#define FNSTSW_M_EXT 7

/* `fnstsw ax` and `sahf` and `lahf`, which are opcodes rather than escapes. */
#define FNSTSW_AX(g) add_x87(g, 2, ESC_DF, 0xe0)
#define SAHF(g)      I1(g, 0x9e)
#define LAHF(g)      I1(g, 0x9f)
#define NOP(g)       I1(g, 0x90)

/* The ALU partners section 1 pairs against the stack-pointer ops. Each is
   exactly the instruction the template's PAIRS macro emits, and the unit each
   one can issue to is TRM table 2-1: Shift is ALU 1 only, packed and unpacked
   BCD are ALU 0 only, Addition is either. */
#define SHL_EBX_1(g)   add_insn(g, 1, 3, 0x66, 0xd1, 0xe3)
#define BT_EBX_ECX(g)  add_insn(g, 2, 4, 0x66, 0x0f, 0xa3, 0xcb)
#define AAA(g)         I1(g, 0x37)
#define DAA(g)         I1(g, 0x27)
#define ADD_EBX_ECX(g) add_insn(g, 1, 3, 0x66, 0x01, 0xcb)
#define ADD_EBX_ESI(g) add_insn(g, 1, 3, 0x66, 0x01, 0xf3)

/* `mov r32, imm32` in a 16-bit segment: 66h, B8 + register, four immediate
   bytes. The value does not reach the model, but the LENGTH does. */
static void
mov_r32_imm(k5_group_t *g, uint8_t reg, uint32_t imm)
{
    add_insn(g, 1, 6, 0x66, (uint8_t) (0xb8 + reg), (uint8_t) (imm & 0xff),
             (uint8_t) ((imm >> 8) & 0xff), (uint8_t) ((imm >> 16) & 0xff),
             (uint8_t) ((imm >> 24) & 0xff));
}

#define R_EAX 0
#define R_ECX 1
#define R_EDX 2
#define R_EBX 3
#define R_ESI 6
#define R_EDI 7

/* `mov r16, imm16`: B8 + register and two immediate bytes, no prefix. */
static void
mov_r16_imm(k5_group_t *g, uint8_t reg)
{
    add_insn(g, 0, 3, (uint8_t) (0xb8 + reg), DISP16_LO, DISP16_HI);
}

/* -- section 0, the anchors both earlier disks carry ---------------- */

/* `fmul st1, st0` then st2, st3 and st4: four disjoint destinations, so
   nothing in the group waits on anything. Disk 4 has the FADD twin of this
   and not the FMUL one. `t_fmul_thr`. */
static void
b5_fmul_thr(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        X2(g, ESC_DC, (uint8_t) (0xc9 + c));
}

/* -- section 1, the stack-pointer ops against the two ALUs ---------- */

/* Each partner alone, four copies, so the pair below can be read against it.
   `t_shl1_ind` walks four registers rather than one: the shift is what is
   being timed, not a dependency chain through EBX. */
static void
b5_p_shl(k5_group_t *g, int param)
{
    static const uint8_t modrm[4] = { 0xe3, 0xe1, 0xe2, 0xe6 };

    (void) param;
    for (int c = 0; c < 4; c++)
        add_insn(g, 1, 3, 0x66, 0xd1, modrm[c]);
}

/* `bt ebx,ecx` / `bt edx,esi` / `bt ebx,edx` / `bt ecx,esi`. `t_bt_ind`. */
static void
b5_p_bt(k5_group_t *g, int param)
{
    static const uint8_t modrm[4] = { 0xcb, 0xf2, 0xd3, 0xf1 };

    (void) param;
    for (int c = 0; c < 4; c++)
        add_insn(g, 2, 4, 0x66, 0x0f, 0xa3, modrm[c]);
}

static void
b5_p_aaa(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        AAA(g);
}

static void
b5_p_daa(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        DAA(g);
}

/* `add eax,esi` / `ebx,esi` / `ecx,esi` / `edx,esi`: four disjoint
   destinations, so nothing in the group waits on anything. This is disk 1's
   `t_add_thr`, byte for byte, which is why it reads the same figure as the
   `ADD r32,r32 indep` row beside it. */
static void
b5_p_add(k5_group_t *g, int param)
{
    static const uint8_t modrm[4] = { 0xf0, 0xf3, 0xf1, 0xf2 };

    (void) param;
    for (int c = 0; c < 4; c++)
        add_insn(g, 1, 3, 0x66, 0x01, modrm[c]);
}

static void
b5_p_fcom(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        X2(g, ESC_D8, FCOM_ST1);
}

/* Two NOPs reported as one group, which is the pair rows' floor. */
static void
b5_p_nop2(k5_group_t *g, int param)
{
    (void) param;
    NOP(g);
    NOP(g);
}

/* One x87 stack-pointer op and one partner, reported as the whole group. A
   group that costs the sum shares a unit with the x87 op; one that costs the
   larger of the two does not. */
static void
build_pair(k5_group_t *g, uint8_t x87_modrm, int partner)
{
    X2(g, ESC_D9, x87_modrm);
    switch (partner) {
        case 0:
            SHL_EBX_1(g);
            break;
        case 1:
            BT_EBX_ECX(g);
            break;
        case 2:
            AAA(g);
            break;
        case 3:
            DAA(g);
            break;
        case 4:
            ADD_EBX_ECX(g);
            break;
        case 5:
            X2(g, ESC_D8, FCOM_ST1);
            break;
        default:
            NOP(g);
            NOP(g);
            break;
    }
}

#define PAIR(fn, modrm, partner)                          \
    static void fn(k5_group_t *g, int param)              \
    {                                                     \
        (void) param;                                     \
        build_pair(g, modrm, partner);                    \
    }

PAIR(b5_fnop_shl, FNOP, 0)
PAIR(b5_fnop_bt, FNOP, 1)
PAIR(b5_fnop_aaa, FNOP, 2)
PAIR(b5_fnop_daa, FNOP, 3)
PAIR(b5_fnop_add, FNOP, 4)
PAIR(b5_fnop_fcom, FNOP, 5)
PAIR(b5_fnop_nop2, FNOP, 6)
PAIR(b5_fdec_shl, FDECSTP, 0)
PAIR(b5_fdec_bt, FDECSTP, 1)
PAIR(b5_fdec_aaa, FDECSTP, 2)
PAIR(b5_fdec_daa, FDECSTP, 3)
PAIR(b5_fdec_add, FDECSTP, 4)
PAIR(b5_fdec_fcom, FDECSTP, 5)
PAIR(b5_fdec_nop2, FDECSTP, 6)
PAIR(b5_finc_shl, FINCSTP, 0)
PAIR(b5_finc_bt, FINCSTP, 1)
PAIR(b5_finc_aaa, FINCSTP, 2)
PAIR(b5_finc_daa, FINCSTP, 3)
PAIR(b5_finc_add, FINCSTP, 4)
PAIR(b5_finc_fcom, FINCSTP, 5)
PAIR(b5_finc_nop2, FINCSTP, 6)

/* -- section 2, the shape of the load-and-pop chain ----------------- */

/* One load of the given width, then whichever consumer the variant names.
   `FLDVAR` in the template: pop into st1 rather than st0, an arithmetic
   consumer that pops, an independent ALU op between load and pop, two and
   four loads back to back before their pops, and an FXCH in between. */
static void
build_fldvar(k5_group_t *g, uint8_t ld_esc, int ld_ext, int variant)
{
    switch (variant) {
        case 0: /* _st1 */
            XM(g, ld_esc, ld_ext);
            X2(g, ESC_DD, FSTP_ST1);
            break;
        case 1: /* _addp */
            XM(g, ld_esc, ld_ext);
            X2(g, ESC_DE, FADDP_ST1);
            break;
        case 2: /* _alu */
            XM(g, ld_esc, ld_ext);
            ADD_EBX_ECX(g);
            X2(g, ESC_DD, FSTP_ST0);
            break;
        case 3: /* _x2 */
            XM(g, ld_esc, ld_ext);
            XM(g, ld_esc, ld_ext);
            X2(g, ESC_DD, FSTP_ST0);
            X2(g, ESC_DD, FSTP_ST0);
            break;
        case 4: /* _x4 */
            for (int c = 0; c < 4; c++)
                XM(g, ld_esc, ld_ext);
            for (int c = 0; c < 4; c++)
                X2(g, ESC_DD, FSTP_ST0);
            break;
        default: /* _xch */
            XM(g, ld_esc, ld_ext);
            X2(g, ESC_D9, FXCH_ST1);
            X2(g, ESC_DD, FSTP_ST0);
            break;
    }
}

#define FLDVAR(fn, esc, ext, variant)                     \
    static void fn(k5_group_t *g, int param)              \
    {                                                     \
        (void) param;                                     \
        build_fldvar(g, esc, ext, variant);               \
    }

FLDVAR(b5_ld32_st1, LD32_ESC, LD32_EXT, 0)
FLDVAR(b5_ld32_addp, LD32_ESC, LD32_EXT, 1)
FLDVAR(b5_ld32_alu, LD32_ESC, LD32_EXT, 2)
FLDVAR(b5_ld32_x2, LD32_ESC, LD32_EXT, 3)
FLDVAR(b5_ld32_x4, LD32_ESC, LD32_EXT, 4)
FLDVAR(b5_ld32_xch, LD32_ESC, LD32_EXT, 5)
FLDVAR(b5_ld64_st1, LD64_ESC, LD64_EXT, 0)
FLDVAR(b5_ld64_addp, LD64_ESC, LD64_EXT, 1)
FLDVAR(b5_ld64_alu, LD64_ESC, LD64_EXT, 2)
FLDVAR(b5_ld64_x2, LD64_ESC, LD64_EXT, 3)
FLDVAR(b5_ld64_x4, LD64_ESC, LD64_EXT, 4)
FLDVAR(b5_ld64_xch, LD64_ESC, LD64_EXT, 5)
FLDVAR(b5_ld80_st1, LD80_ESC, LD80_EXT, 0)
FLDVAR(b5_ld80_addp, LD80_ESC, LD80_EXT, 1)
FLDVAR(b5_ld80_alu, LD80_ESC, LD80_EXT, 2)
FLDVAR(b5_ld80_x2, LD80_ESC, LD80_EXT, 3)
FLDVAR(b5_ld80_x4, LD80_ESC, LD80_EXT, 4)
FLDVAR(b5_ld80_xch, LD80_ESC, LD80_EXT, 5)

/* -- section 3, where the FRNDINT and FSCALE group's cost sits ------ */

/* `fld st0` then `fstp qword [m]`: a register copy and a store, which is the
   control for the two rows that operate between them. The operand comes from
   the stack every copy, so it never goes trivial. `t_cpst64`. */
static void
b5_cpst64(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_D9, FLD_ST0);
    XM(g, ST64_ESC, ST64_EXT);
}

/* Load, operate, pop to the stack -- no store. */
static void
build_op_ld(k5_group_t *g, uint8_t modrm)
{
    XM(g, LD64_ESC, LD64_EXT);
    X2(g, ESC_D9, modrm);
    X2(g, ESC_DD, FSTP_ST0);
}

/* Copy, operate, store -- no load. */
static void
build_op_st(k5_group_t *g, uint8_t modrm)
{
    X2(g, ESC_D9, FLD_ST0);
    X2(g, ESC_D9, modrm);
    XM(g, ST64_ESC, ST64_EXT);
}

static void b5_frnd_ld(k5_group_t *g, int p) { (void) p; build_op_ld(g, FRNDINT); }
static void b5_frnd_st(k5_group_t *g, int p) { (void) p; build_op_st(g, FRNDINT); }
static void b5_fscl_ld(k5_group_t *g, int p) { (void) p; build_op_ld(g, FSCALE); }
static void b5_fscl_st(k5_group_t *g, int p) { (void) p; build_op_st(g, FSCALE); }

/* The instruction alone, chained on st0. FRNDINT rounds pi to 3.0 and then
   3.0 to itself, so every copy after the first has an integer operand; the
   result file's section header says so. */
static void
b5_frnd_alone(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        X2(g, ESC_D9, FRNDINT);
}

static void
b5_fscl_alone(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        X2(g, ESC_D9, FSCALE);
}

/* -- section 4, the status word after a writer ---------------------- */

/* A flag writer and then the status-word read, as one group. The pairs vary
   what wrote the flags, what reads them and how far apart the two are. */
static void
b5_sw_pair(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_D8, FCOM_ST1);
    FNSTSW_AX(g);
}

static void
b5_sw_nocmp(k5_group_t *g, int param)
{
    (void) param;
    FNSTSW_AX(g);
    SAHF(g);
}

/* An independent FADD between the compare and the read: st2 is not what the
   compare touched, so the only thing in the way is the FPU itself. */
static void
b5_sw_fadd(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_D8, FCOM_ST1);
    X2(g, ESC_DC, FADD_ST2);
    FNSTSW_AX(g);
}

/* The same with an integer op in the gap, which the FPU has nothing to do
   with: the pair of these two says whether the wait is on the unit or on the
   status word. */
static void
b5_sw_alu(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_D8, FCOM_ST1);
    ADD_EBX_ECX(g);
    FNSTSW_AX(g);
}

static void
b5_sw_mem(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_D8, FCOM_ST1);
    XM(g, FNSTSW_M_ESC, FNSTSW_M_EXT);
}

/* The idiom a compiler emits when it has no FNSTSW AX: store the word, load
   it back into AX, then SAHF. */
static void
b5_sw_memidiom(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_D8, FCOM_ST1);
    XM(g, FNSTSW_M_ESC, FNSTSW_M_EXT);
    I3(g, 0xa1, DISP16_LO, DISP16_HI);
    SAHF(g);
}

static void
b5_sw_2fcom(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_D8, FCOM_ST1);
    X2(g, ESC_D8, FCOM_ST2);
    FNSTSW_AX(g);
}

static void
b5_fucom(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        X2(g, ESC_DD, FUCOM_ST1);
}

static void
b5_swu_pair(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_DD, FUCOM_ST1);
    FNSTSW_AX(g);
}

static void
b5_swu_sahf(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_DD, FUCOM_ST1);
    FNSTSW_AX(g);
    SAHF(g);
}

static void
b5_sw_ftst(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_D9, FTST);
    FNSTSW_AX(g);
}

static void
b5_sw_fxam(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_D9, FXAM);
    FNSTSW_AX(g);
}

/* The popping compare, kept stack-neutral by a register copy in front of it.
   The copy alone is section 4's `FLD st1 + FSTP` anchor. */
static void
b5_sw_fcomp(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_D9, FLD_ST1);
    X2(g, ESC_D8, FCOMP_ST1);
    FNSTSW_AX(g);
}

static void
b5_sw_fcomp_sahf(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_D9, FLD_ST1);
    X2(g, ESC_D8, FCOMP_ST1);
    FNSTSW_AX(g);
    SAHF(g);
}

/* Arithmetic rather than a compare ahead of the read: FADD writes the status
   word too, and into st0 here, so the read waits on the add itself. */
static void
b5_sw_arith(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_D8, FADD_ST0ST1);
    FNSTSW_AX(g);
}

/* The same add aimed away from st0, so nothing the read wants is in flight. */
static void
b5_sw_arith_ind(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_DC, FADD_ST2);
    FNSTSW_AX(g);
}

/* -- section 5, packed BCD and the 16-bit FIDIV -------------------- */

/* `fbld tword [m]` is DF /4 and `fbstp tword [m]` DF /6. Neither AMD's tables
   nor any of the five InstLatx64 dumps carries a figure for either, and this
   disk is the only measurement of them anywhere. */
static void
b5_fbld(k5_group_t *g, int param)
{
    (void) param;
    XM(g, ESC_DF, 4);
    X2(g, ESC_DD, FSTP_ST0);
}

static void
b5_fbld_addp(k5_group_t *g, int param)
{
    (void) param;
    XM(g, ESC_DF, 4);
    X2(g, ESC_DE, FADDP_ST1);
}

/* The 80-bit float store, as the control the BCD store is read against. */
static void
b5_ld64_st80(k5_group_t *g, int param)
{
    (void) param;
    XMS(g, LD64_ESC, LD64_EXT, FQ_PI);
    XMS(g, ST80_ESC, ST80_EXT, FT_DST);
}

static void
b5_ld64_bstp(k5_group_t *g, int param)
{
    (void) param;
    XMS(g, LD64_ESC, LD64_EXT, FQ_PI);
    XMS(g, ESC_DF, 6, BCD_DST);
}

static void
b5_cp_bstp(k5_group_t *g, int param)
{
    (void) param;
    X2(g, ESC_D9, FLD_ST0);
    XM(g, ESC_DF, 6);
}

/* FIDIV and FIDIVR with a 16-bit divisor are DE /6 and DE /7; the 32-bit
   reverse form is DA /7. The load and the store are the 64-bit float pair the
   32-bit row already uses, so the four are directly comparable. */
static void
build_ifdiv(k5_group_t *g, uint8_t esc, int ext)
{
    XMS(g, LD64_ESC, LD64_EXT, FQ_BIG);
    XMS(g, esc, ext, (esc == ESC_DE) ? FW_B : FI_B);
    XMS(g, ST64_ESC, ST64_EXT, FQ_DST);
}

static void b5_idiv16(k5_group_t *g, int p)  { (void) p; build_ifdiv(g, ESC_DE, 6); }
static void b5_idivr16(k5_group_t *g, int p) { (void) p; build_ifdiv(g, ESC_DE, 7); }
static void b5_idivr32(k5_group_t *g, int p) { (void) p; build_ifdiv(g, ESC_DA, 7); }

/* -- section 6, the earlier disks' own harness defects, redone ------ */

/* Four `fdiv st0, st1`. Disk 1 measured this under a preamble that did not
   leave an all-ones stack and disk 4's row of the same name was given the
   divide preamble instead; this disk runs both, and they agree. */
static void
b5_fdiv_chain(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        X2(g, ESC_D8, FDIV_ST0ST1);
}

/* -- section 7, the rows disk 1 and the dump disagree on ------------ */

/* `shl eax, 3` four times: 66h, C1 /4, one immediate byte. */
static void
b5_shl_imm(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        add_insn(g, 1, 4, 0x66, 0xc1, 0xe0, 0x03);
}

/* `shl eax, cl` four times: 66h and D3 /4. The count is in CL and does not
   reach the model, which is why only the row whose count matches disk 1's is
   scored -- the sweep's other four rows are these same three bytes. */
static void
b5_shl_cl(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        add_insn(g, 1, 3, 0x66, 0xd3, 0xe0);
}

/* `rcl al, 1` and `rcl al, cl`: D0 /2 and D2 /2, byte forms, no prefix. */
static void
b5_rcl_1(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        I2(g, 0xd0, 0xd0);
}

static void
b5_rcl_cl(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        I2(g, 0xd2, 0xd0);
}

/* Three byte registers in three different dwords, CL being the count -- a
   fourth candidate would share a dword with one of these. ins = 3. */
static void
b5_rcl_cl_ind(k5_group_t *g, int param)
{
    static const uint8_t modrm[3] = { 0xd0, 0xd2, 0xd3 };

    (void) param;
    for (int c = 0; c < 3; c++)
        I2(g, 0xd2, modrm[c]);
}

/* AAM and AAD carry their base as an immediate byte: D4 0A and D5 0A. */
static void
b5_aam(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        I2(g, 0xd4, 0x0a);
}

static void
b5_aad(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        I2(g, 0xd5, 0x0a);
}

/* A full EAX write ahead of each, so the operand is chosen rather than
   inherited from the copy before. A full write and not MOV AL: a partial
   write would merge with the previous EAX and rebuild the chain. */
static void
b5_mov_aam(k5_group_t *g, int param)
{
    mov_r32_imm(g, R_EAX, (uint32_t) param);
    I2(g, 0xd4, 0x0a);
}

static void
b5_mov_aad(k5_group_t *g, int param)
{
    mov_r32_imm(g, R_EAX, (uint32_t) param);
    I2(g, 0xd5, 0x0a);
}

/* The four immediate loads alone, which is what the two rows above have to be
   read against. `t_mov_ri`. */
static void
b5_mov_ri(k5_group_t *g, int param)
{
    static const uint8_t reg[4] = { R_EAX, R_EBX, R_ECX, R_EDX };

    (void) param;
    for (int c = 0; c < 4; c++)
        mov_r32_imm(g, reg[c], 1);
}

static void
b5_lahf(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        LAHF(g);
}

static void
b5_sahf(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        SAHF(g);
}

/* Each with a real dependency put in: flags rewritten between the two, AH
   consumed by SAHF, SAHF's flags read by SETC, and a full EAX write ahead. */
static void
b5_lahf_add(k5_group_t *g, int param)
{
    (void) param;
    LAHF(g);
    ADD_EBX_ESI(g);
}

static void
b5_lahf_sahf(k5_group_t *g, int param)
{
    (void) param;
    LAHF(g);
    SAHF(g);
}

static void
b5_sahf_add(k5_group_t *g, int param)
{
    (void) param;
    SAHF(g);
    ADD_EBX_ESI(g);
}

/* `setc bl` is 0F 92 /0 with mod = 11. */
static void
b5_sahf_setc(k5_group_t *g, int param)
{
    (void) param;
    SAHF(g);
    add_insn(g, 1, 3, 0x0f, 0x92, 0xc3);
}

static void
b5_mov_sahf(k5_group_t *g, int param)
{
    (void) param;
    mov_r32_imm(g, R_EAX, 0xff00);
    SAHF(g);
}

static void
b5_mov_lahf(k5_group_t *g, int param)
{
    (void) param;
    mov_r32_imm(g, R_EAX, 0);
    LAHF(g);
}

/* `xor edx, edx` then `mov eax, imm32` then the divide: disk 1's reload form.
   The reload is measured on its own below, so the divide's own cost is the
   difference between the two rows. */
static void
build_div_reload(k5_group_t *g, int with_divide, uint8_t modrm)
{
    add_insn(g, 1, 3, 0x66, 0x31, 0xd2);
    mov_r32_imm(g, R_EAX, 0x3fffffff);
    if (with_divide)
        add_insn(g, 1, 3, 0x66, 0xf7, modrm);
}

static void b5_div32(k5_group_t *g, int p)   { (void) p; build_div_reload(g, 1, 0xf3); }
static void b5_div32b(k5_group_t *g, int p)  { (void) p; build_div_reload(g, 0, 0xf3); }
static void b5_idiv32r(k5_group_t *g, int p) { (void) p; build_div_reload(g, 1, 0xfb); }

/* Four divides with no reload at all. With an unsigned divisor of 127 the
   remainder is at most 126, so the quotient of the pair the previous divide
   left can never overflow and the chain cannot fault; the signed form has no
   such bound, which is why only DIV has this row. */
static void
b5_div_chain(k5_group_t *g, int param)
{
    (void) param;
    for (int c = 0; c < 4; c++)
        add_insn(g, 1, 3, 0x66, 0xf7, 0xf3);
}

/* The string stores aimed at ONE address every copy -- a MOV to the index
   register ahead of each -- which is the shape the InstLatx64 harness has,
   against disk 1's walking runs. */
static void
b5_di_stosb(k5_group_t *g, int param)
{
    (void) param;
    mov_r16_imm(g, R_EDI);
    I1(g, 0xaa);
}

static void
b5_sidi_movsb(k5_group_t *g, int param)
{
    (void) param;
    mov_r16_imm(g, R_ESI);
    mov_r16_imm(g, R_EDI);
    I1(g, 0xa4);
}

static void
b5_sidi_only(k5_group_t *g, int param)
{
    (void) param;
    mov_r16_imm(g, R_ESI);
    mov_r16_imm(g, R_EDI);
}

/* The taken branches, each falling into the instruction after it: a
   displacement of zero. Four copies, then the same four with three NOPs
   between each pair so the branch is not the only thing in the window. */
static void
build_branch(k5_group_t *g, uint8_t opcode, int spaced)
{
    for (int c = 0; c < 4; c++) {
        I2(g, opcode, 0x00);
        /* JCXZ with CX zero and LOOP with CX zero both take: the row
           says so, and a displacement of zero cannot. */
        if (opcode != 0xeb) {
            g->insn[g->nr_insns - 1].cond  = 1;
            g->insn[g->nr_insns - 1].taken = 1;
        }
        if (spaced) {
            NOP(g);
            NOP(g);
            NOP(g);
        }
    }
}

static void b5_loop(k5_group_t *g, int p)     { (void) p; build_branch(g, 0xe2, 0); }
static void b5_jcxz(k5_group_t *g, int p)     { (void) p; build_branch(g, 0xe3, 0); }
static void b5_jmp(k5_group_t *g, int p)      { (void) p; build_branch(g, 0xeb, 0); }
static void b5_loop_sp(k5_group_t *g, int p)  { (void) p; build_branch(g, 0xe2, 1); }
static void b5_jcxz_sp(k5_group_t *g, int p)  { (void) p; build_branch(g, 0xe3, 1); }
static void b5_jmp_sp(k5_group_t *g, int p)   { (void) p; build_branch(g, 0xeb, 1); }

/* -- section 8, the dot-product body without its branch ------------- */

/* The body of the loop SDG table 2-2 draws, straight-line. In a 16-bit code
   segment every one of these carries 67h for the scaled-index address and 66h
   for the operand, in that order -- which is what nasm emits -- and the two
   IMULs carry the 0F escape on top: three prefixes, which is the deepest
   anything in this test goes.

   `mov r32, [base + ecx*4 + disp]`, with the SIB byte's scale 2 (times four),
   index ECX and base ESI or EDI. */
static void
build_dot_body(k5_group_t *g, int with_cmp)
{
    add_insn(g, 2, 5, 0x67, 0x66, 0x8b, 0x04, 0x8e);              /* mov eax, [esi+ecx*4]      */
    add_insn(g, 2, 6, 0x67, 0x66, 0x8b, 0x5c, 0x8e, 0x04);        /* mov ebx, [esi+ecx*4+4]    */
    add_insn(g, 3, 6, 0x67, 0x66, 0x0f, 0xaf, 0x04, 0x8f);        /* imul eax, [edi+ecx*4]     */
    add_insn(g, 3, 7, 0x67, 0x66, 0x0f, 0xaf, 0x5c, 0x8f, 0x04);  /* imul ebx, [edi+ecx*4+4]   */
    add_insn(g, 1, 4, 0x66, 0x83, 0xc1, 0x02);                    /* add ecx, 2                */
    add_insn(g, 1, 3, 0x66, 0x01, 0xc2);                          /* add edx, eax              */
    add_insn(g, 1, 3, 0x66, 0x01, 0xdd);                          /* add ebp, ebx              */
    /* `cmp ecx, 200`. Two hundred does not fit a sign-extended immediate
       byte, so this is 81 /7 with a full 32-bit immediate and not 83 /7. */
    if (with_cmp)
        add_insn(g, 1, 7, 0x66, 0x81, 0xf9, 0xc8, 0x00, 0x00, 0x00);
}

static void b5_dotbody(k5_group_t *g, int p) { (void) p; build_dot_body(g, 0); }
static void b5_dotnobr(k5_group_t *g, int p) { (void) p; build_dot_body(g, 1); }

/* -- section 10, POP mem against a cold address --------------------- */

/* `push word [m]` is FF /6 and `pop word [m]` is 8F /0, both at a 16-bit
   absolute address. The variants change which side of each pair can forward:
   the addresses differ in the template and reach the model only as a
   displacement of the same length, so what varies here is the SHAPE. */
#define PUSH_MS(g, sym) I4(g, 0xff, MEM16(6), SYM_LO(sym), SYM_HI(sym))
#define POP_MS(g, sym)  I4(g, 0x8f, MEM16(0), SYM_LO(sym), SYM_HI(sym))
#define PUSH_M(g)       PUSH_MS(g, GEN + 20)
#define POP_M(g)        POP_MS(g, GEN + 20)

static void
b5_pp_same(k5_group_t *g, int param)
{
    (void) param;
    PUSH_M(g);
    POP_M(g);
}

static void
b5_pr_pm(k5_group_t *g, int param)
{
    (void) param;
    I1(g, 0x50); /* push ax */
    POP_M(g);
}

static void
b5_pm_pr(k5_group_t *g, int param)
{
    (void) param;
    PUSH_M(g);
    I1(g, 0x58); /* pop ax */
}

static void
b5_pop_push(k5_group_t *g, int param)
{
    (void) param;
    POP_M(g);
    PUSH_M(g);
}

static void
b5_pp_alt4(k5_group_t *g, int param)
{
    (void) param;
    /* `push [GEN + 20]`, `pop [GEN + 40]`, `push [GEN + 40]`, `pop [GEN + 20]`. */
    PUSH_MS(g, GEN + 20);
    POP_MS(g, GEN + 40);
    PUSH_MS(g, GEN + 40);
    POP_MS(g, GEN + 20);
}

/* ------------------------------------------------------------------ */
/* The join                                                            */
/* ------------------------------------------------------------------ */

const k5_builder_t k5_disk5_builders[] = {
    { "FMUL st(i),st0 ind",     MODE_REAL16, b5_fmul_thr      },

    { "p: SHL r32,1 x4",        MODE_REAL16, b5_p_shl         },
    { "p: BT r32,r32 x4",       MODE_REAL16, b5_p_bt          },
    { "p: AAA x4",              MODE_REAL16, b5_p_aaa         },
    { "p: DAA x4",              MODE_REAL16, b5_p_daa         },
    { "p: ADD r32,r32 x4",      MODE_REAL16, b5_p_add         },
    { "p: FCOM st1 x4",         MODE_REAL16, b5_p_fcom        },
    { "p: 2 NOP",               MODE_REAL16, b5_p_nop2        },

    { "FNOP + SHL r32,1",       MODE_REAL16, b5_fnop_shl      },
    { "FNOP + BT",              MODE_REAL16, b5_fnop_bt       },
    { "FNOP + AAA",             MODE_REAL16, b5_fnop_aaa      },
    { "FNOP + DAA",             MODE_REAL16, b5_fnop_daa      },
    { "FNOP + ADD",             MODE_REAL16, b5_fnop_add      },
    { "FNOP + FCOM st1",        MODE_REAL16, b5_fnop_fcom     },
    { "FNOP + 2 NOP",           MODE_REAL16, b5_fnop_nop2     },
    { "FDECSTP + SHL r32,1",    MODE_REAL16, b5_fdec_shl      },
    { "FDECSTP + BT",           MODE_REAL16, b5_fdec_bt       },
    { "FDECSTP + AAA",          MODE_REAL16, b5_fdec_aaa      },
    { "FDECSTP + DAA",          MODE_REAL16, b5_fdec_daa      },
    { "FDECSTP + ADD",          MODE_REAL16, b5_fdec_add      },
    { "FDECSTP + FCOM st1",     MODE_REAL16, b5_fdec_fcom     },
    { "FDECSTP + 2 NOP",        MODE_REAL16, b5_fdec_nop2     },
    { "FINCSTP + SHL r32,1",    MODE_REAL16, b5_finc_shl      },
    { "FINCSTP + BT",           MODE_REAL16, b5_finc_bt       },
    { "FINCSTP + AAA",          MODE_REAL16, b5_finc_aaa      },
    { "FINCSTP + DAA",          MODE_REAL16, b5_finc_daa      },
    { "FINCSTP + ADD",          MODE_REAL16, b5_finc_add      },
    { "FINCSTP + FCOM st1",     MODE_REAL16, b5_finc_fcom     },
    { "FINCSTP + 2 NOP",        MODE_REAL16, b5_finc_nop2     },

    { "FLD r32 + FSTP st1",     MODE_REAL16, b5_ld32_st1      },
    { "FLD r32 + FADDP",        MODE_REAL16, b5_ld32_addp     },
    { "FLD r32 +ADD+ FSTP",     MODE_REAL16, b5_ld32_alu      },
    { "2 FLD r32 + 2 FSTP",     MODE_REAL16, b5_ld32_x2       },
    { "4 FLD r32 + 4 FSTP",     MODE_REAL16, b5_ld32_x4       },
    { "FLD r32 + FXCH + FSTP",  MODE_REAL16, b5_ld32_xch      },
    { "FLD r64 + FSTP st1",     MODE_REAL16, b5_ld64_st1      },
    { "FLD r64 + FADDP",        MODE_REAL16, b5_ld64_addp     },
    { "FLD r64 +ADD+ FSTP",     MODE_REAL16, b5_ld64_alu      },
    { "2 FLD r64 + 2 FSTP",     MODE_REAL16, b5_ld64_x2       },
    { "4 FLD r64 + 4 FSTP",     MODE_REAL16, b5_ld64_x4       },
    { "FLD r64 + FXCH + FSTP",  MODE_REAL16, b5_ld64_xch      },
    { "FLD r80 + FSTP st1",     MODE_REAL16, b5_ld80_st1      },
    { "FLD r80 + FADDP",        MODE_REAL16, b5_ld80_addp     },
    { "FLD r80 +ADD+ FSTP",     MODE_REAL16, b5_ld80_alu      },
    { "2 FLD r80 + 2 FSTP",     MODE_REAL16, b5_ld80_x2       },
    { "4 FLD r80 + 4 FSTP",     MODE_REAL16, b5_ld80_x4       },
    { "FLD r80 + FXCH + FSTP",  MODE_REAL16, b5_ld80_xch      },

    { "FLD st0 + FSTP m64",     MODE_REAL16, b5_cpst64        },
    { "FLD r64+FRNDINT+pop",    MODE_REAL16, b5_frnd_ld       },
    { "FLD st0+FRNDINT+FSTPm",  MODE_REAL16, b5_frnd_st       },
    { "FRNDINT x4",             MODE_REAL16, b5_frnd_alone    },
    { "FLD r64+FSCALE+pop",     MODE_REAL16, b5_fscl_ld       },
    { "FLD st0+FSCALE+FSTPm",   MODE_REAL16, b5_fscl_st       },
    { "FSCALE x4",              MODE_REAL16, b5_fscl_alone    },

    { "FCOM + FNSTSW AX",       MODE_REAL16, b5_sw_pair       },
    { "FNSTSW AX + SAHF",       MODE_REAL16, b5_sw_nocmp      },
    { "FCOM + FADD + FNSTSW",   MODE_REAL16, b5_sw_fadd       },
    { "FCOM + ADD + FNSTSW",    MODE_REAL16, b5_sw_alu        },
    { "FCOM + FNSTSW m16",      MODE_REAL16, b5_sw_mem        },
    { "FCOM+FNSTSWm+MOV+SAHF",  MODE_REAL16, b5_sw_memidiom   },
    { "2 FCOM + FNSTSW",        MODE_REAL16, b5_sw_2fcom      },
    { "FUCOM st1",              MODE_REAL16, b5_fucom         },
    { "FUCOM + FNSTSW AX",      MODE_REAL16, b5_swu_pair      },
    { "FUCOM+FNSTSW+SAHF",      MODE_REAL16, b5_swu_sahf      },
    { "FTST + FNSTSW AX",       MODE_REAL16, b5_sw_ftst       },
    { "FXAM + FNSTSW AX",       MODE_REAL16, b5_sw_fxam       },
    { "FLD st1+FCOMP+FNSTSW",   MODE_REAL16, b5_sw_fcomp      },
    { "FLD st1+FCOMP+SW+SAHF",  MODE_REAL16, b5_sw_fcomp_sahf },
    { "FADD + FNSTSW AX",       MODE_REAL16, b5_sw_arith      },
    { "FADD st2 + FNSTSW AX",   MODE_REAL16, b5_sw_arith_ind  },

    { "FBLD m80 + FSTP",        MODE_REAL16, b5_fbld          },
    { "FBLD m80 + FADDP",       MODE_REAL16, b5_fbld_addp     },
    { "FLD m64 + FSTP m80",     MODE_REAL16, b5_ld64_st80     },
    { "FLD m64 + FBSTP m80",    MODE_REAL16, b5_ld64_bstp     },
    { "FLD st0 + FBSTP m80",    MODE_REAL16, b5_cp_bstp       },
    { "FIDIV int_16 +ld/st",    MODE_REAL16, b5_idiv16        },
    { "FIDIVR int_16 +ld/st",   MODE_REAL16, b5_idivr16       },
    { "FIDIVR int_32 +ld/st",   MODE_REAL16, b5_idivr32       },

    { "FDIV st0,st1 chain",     MODE_REAL16, b5_fdiv_chain    },
    { "FDIV 1/1 all-ones",      MODE_REAL16, b5_fdiv_chain    },

    { "SHL r32,imm",            MODE_REAL16, b5_shl_imm       },
    { "SHL r32,CL",             MODE_REAL16, b5_shl_cl        },
    { "RCL r8,1",               MODE_REAL16, b5_rcl_1         },
    { "RCL r8,CL",              MODE_REAL16, b5_rcl_cl        },
    { "RCL r8,CL indep",        MODE_REAL16, b5_rcl_cl_ind    },
    { "AAM",                    MODE_REAL16, b5_aam           },
    { "MOV EAX,i + AAM",        MODE_REAL16, b5_mov_aam       },
    { "MOV r32,imm",            MODE_REAL16, b5_mov_ri        },
    { "AAD",                    MODE_REAL16, b5_aad           },
    { "MOV EAX,i + AAD",        MODE_REAL16, b5_mov_aad       },
    { "LAHF",                   MODE_REAL16, b5_lahf          },
    { "SAHF",                   MODE_REAL16, b5_sahf          },
    { "LAHF + ADD r32",         MODE_REAL16, b5_lahf_add      },
    { "LAHF + SAHF",            MODE_REAL16, b5_lahf_sahf     },
    { "SAHF + ADD r32",         MODE_REAL16, b5_sahf_add      },
    { "SAHF + SETC r8",         MODE_REAL16, b5_sahf_setc     },
    { "MOV EAX,i + SAHF",       MODE_REAL16, b5_mov_sahf      },
    { "MOV EAX,i + LAHF",       MODE_REAL16, b5_mov_lahf      },
    { "DIV r32 +reload",        MODE_REAL16, b5_div32         },
    { "reload only (32)",       MODE_REAL16, b5_div32b        },
    { "IDIV r32 +reload",       MODE_REAL16, b5_idiv32r       },
    { "DIV r32 chain",          MODE_REAL16, b5_div_chain     },
    { "MOV DI + STOSB",         MODE_REAL16, b5_di_stosb      },
    { "MOV SI,DI + MOVSB",      MODE_REAL16, b5_sidi_movsb    },
    { "MOV SI,DI only",         MODE_REAL16, b5_sidi_only     },
    { "LOOP (taken)",           MODE_REAL16, b5_loop          },
    { "JCXZ taken",             MODE_REAL16, b5_jcxz          },
    { "JMP short",              MODE_REAL16, b5_jmp           },
    { "LOOP + 3 NOP",           MODE_REAL16, b5_loop_sp       },
    { "JCXZ taken + 3 NOP",     MODE_REAL16, b5_jcxz_sp       },
    { "JMP short + 3 NOP",      MODE_REAL16, b5_jmp_sp        },

    { "dot body, no CMP/Jcc",   MODE_REAL16, b5_dotbody       },
    { "dot body + CMP",         MODE_REAL16, b5_dotnobr       },

    { "PUSH m + POP m same",    MODE_REAL16, b5_pp_same       },
    { "PUSH r16 + POP mem",     MODE_REAL16, b5_pr_pm         },
    { "PUSH mem + POP r16",     MODE_REAL16, b5_pm_pr         },
    { "POP mem + PUSH mem",     MODE_REAL16, b5_pop_push      },
    { "4 PUSH/POP two addrs",   MODE_REAL16, b5_pp_alt4       },
    /* Disk 6's same-address pair at its second scratch address: the same
       bytes as the row above it but for the displacement value. */
    { "PUSH m+POP m same @20",  MODE_REAL16, b5_pp_same       },
};

const int k5_disk5_nr_builders =
    (int) (sizeof(k5_disk5_builders) / sizeof(k5_disk5_builders[0]));
