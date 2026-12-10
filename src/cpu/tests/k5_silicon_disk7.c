/*
 * AMD-K5 timing model -- encoders for the seventh disk's own rows, for
 * k5_silicon_test.c. Every byte sequence is read off the disk's nasm listing.
 * Rows that repeat an earlier disk's template by name are joined to that
 * disk's encoder and are not here.
 */
#include <stdarg.h>
#include <stdint.h>

#include "k5_silicon_groups.h"

#define ESC_D8 0xd8
#define ESC_D9 0xd9
#define ESC_DB 0xdb
#define ESC_DD 0xdd
#define ESC_DE 0xde
#define ESC_DF 0xdf

/* The NOPs a taken branch jumps over: bytes in the template, never executed. */
static void
gap(k5_group_t *g, int n)
{
    g->insn[g->nr_insns - 1].gap = (uint8_t) n;
}

/* -- section B, a fastpath instruction behind a microcoded one ------ */

#define FNSTSW_AX(g)   X2(g, ESC_DF, 0xe0)                   /* df e0        */
#define FNSTCW_M(g)    XM(g, ESC_D9, 7)                      /* d9 3e disp   */
#define SAHF(g)        I1(g, 0x9e)
#define NOP(g)         I1(g, 0x90)
#define MOV_EBX_ECX(g) I66_2(g, 0x89, 0xcb)                  /* 66 89 cb     */
#define ADD_EBX_ECX(g) I66_2(g, 0x01, 0xcb)                  /* 66 01 cb     */
#define MOV_EBX_EAX(g) I66_2(g, 0x89, 0xc3)                  /* 66 89 c3     */
#define MOV_EDX_ECX(g) I66_2(g, 0x89, 0xca)                  /* 66 89 ca     */

static void b7_sw_nop(k5_group_t *g, int p)  { (void) p; FNSTSW_AX(g); NOP(g); }
static void b7_sw_movi(k5_group_t *g, int p) { (void) p; FNSTSW_AX(g); MOV_EBX_ECX(g); }
static void b7_sw_addi(k5_group_t *g, int p) { (void) p; FNSTSW_AX(g); ADD_EBX_ECX(g); }
static void b7_sw_movd(k5_group_t *g, int p) { (void) p; FNSTSW_AX(g); MOV_EBX_EAX(g); }
static void b7_sw_2ind(k5_group_t *g, int p) { (void) p; FNSTSW_AX(g); MOV_EBX_ECX(g); MOV_EDX_ECX(g); }
static void b7_sw_cw(k5_group_t *g, int p)   { (void) p; FNSTSW_AX(g); FNSTCW_M(g); }
static void b7_cw_sw(k5_group_t *g, int p)   { (void) p; FNSTCW_M(g); FNSTSW_AX(g); }
static void b7_cw_sahf(k5_group_t *g, int p) { (void) p; FNSTCW_M(g); SAHF(g); }
static void b7_cw_movi(k5_group_t *g, int p) { (void) p; FNSTCW_M(g); MOV_EBX_ECX(g); }

/* -- section C, a load reading what was just stored ----------------- */

/* `mov [m], eax` in a 16-bit segment is 66h then A3 and the displacement;
   `mov ebx, [m]` is 66h 8B 1E disp. The store is always to SL; the load
   reads SL, SL + 64 (`other`, the same bank two lines away) or SL + 4 (the
   next bank in the same line), as the disk did. */
#define ST32(g)        add_insn(g, 1, 4, 0x66, 0xa3, SYM_LO(SL), SYM_HI(SL))
#define LD32(g, sym)   add_insn(g, 1, 5, 0x66, 0x8b, 0x1e, SYM_LO(sym), SYM_HI(sym))
#define ADD_ECX_EBX(g) I66_2(g, 0x01, 0xd9)
#define ADD_EDX_ESI(g) I66_2(g, 0x01, 0xf2)
#define ST16(g)        I3(g, 0xa3, SYM_LO(SL), SYM_HI(SL))
#define LD16(g, sym)   I4(g, 0x8b, 0x1e, SYM_LO(sym), SYM_HI(sym))
#define ADD_CX_BX(g)   I2(g, 0x01, 0xd9)
#define ST8(g)         I3(g, 0xa2, SYM_LO(SL), SYM_HI(SL))
#define LD8(g)         I4(g, 0x8a, 0x1e, SYM_LO(SL), SYM_HI(SL))
#define ADD_CL_BL(g)   I2(g, 0x00, 0xd9)

static void b7_sl(k5_group_t *g, int p)       { (void) p; ST32(g); LD32(g, SL); }
static void b7_sl_o(k5_group_t *g, int p)     { (void) p; ST32(g); LD32(g, SL + 64); }
static void b7_sl_u(k5_group_t *g, int p)     { (void) p; ST32(g); LD32(g, SL); ADD_ECX_EBX(g); }
static void b7_sl_u_o(k5_group_t *g, int p)   { (void) p; ST32(g); LD32(g, SL + 64); ADD_ECX_EBX(g); }
static void b7_sl_u_l4(k5_group_t *g, int p)  { (void) p; ST32(g); LD32(g, SL + 4); ADD_ECX_EBX(g); }
static void b7_sl_gap1(k5_group_t *g, int p)  { (void) p; ST32(g); ADD_EDX_ESI(g); LD32(g, SL); ADD_ECX_EBX(g); }
static void b7_sl_gap2(k5_group_t *g, int p)  { (void) p; ST32(g); ADD_EDX_ESI(g); ADD_EDX_ESI(g); LD32(g, SL); ADD_ECX_EBX(g); }
static void b7_sl16_u(k5_group_t *g, int p)   { (void) p; ST16(g); LD16(g, SL); ADD_CX_BX(g); }
static void b7_sl16_u_o(k5_group_t *g, int p) { (void) p; ST16(g); LD16(g, SL + 64); ADD_CX_BX(g); }
static void b7_sl32_16(k5_group_t *g, int p)  { (void) p; ST32(g); LD16(g, SL); ADD_CX_BX(g); }
static void b7_sl16_32(k5_group_t *g, int p)  { (void) p; ST16(g); LD32(g, SL); ADD_ECX_EBX(g); }
static void b7_sl8_u(k5_group_t *g, int p)    { (void) p; ST8(g); LD8(g); ADD_CL_BL(g); }

/* -- section D, the divide behind a zeroing reload ------------------ */

#define XOR_EDX(g)     I66_2(g, 0x31, 0xd2)
#define SUB_EDX(g)     I66_2(g, 0x29, 0xd2)
#define MOV_EDX_0(g)   add_insn(g, 1, 6, 0x66, 0xba, 0x00, 0x00, 0x00, 0x00)
#define MOV_EAX_IMM(g) add_insn(g, 1, 6, 0x66, 0xb8, 0xff, 0xff, 0xff, 0x3f)
#define DIV_EBX(g)     I66_2(g, 0xf7, 0xf3)
#define IDIV_EBX(g)    I66_2(g, 0xf7, 0xfb)
#define XOR_DX(g)      I2(g, 0x31, 0xd2)
#define MOV_DX_0(g)    I3(g, 0xba, 0x00, 0x00)
#define MOV_AX_IMM(g)  I3(g, 0xb8, 0xff, 0x3f)
#define DIV_BX(g)      I2(g, 0xf7, 0xf3)
#define XOR_AH(g)      I2(g, 0x30, 0xe4)
#define MOV_AH_0(g)    I2(g, 0xb4, 0x00)
#define MOV_AL_IMM(g)  I2(g, 0xb0, 0xff)
#define DIV_BL(g)      I2(g, 0xf6, 0xf3)
#define MOV_AX_1FFF(g) I3(g, 0xb8, 0xff, 0x1f)
#define IMUL_EDX_ESI(g) I66_0F_2(g, 0xaf, 0xd6)

static void b7_div32_mov(k5_group_t *g, int p)  { (void) p; MOV_EDX_0(g); MOV_EAX_IMM(g); DIV_EBX(g); }
static void b7_div32_sub(k5_group_t *g, int p)  { (void) p; SUB_EDX(g); MOV_EAX_IMM(g); DIV_EBX(g); }
static void b7_idiv32_mov(k5_group_t *g, int p) { (void) p; MOV_EDX_0(g); MOV_EAX_IMM(g); IDIV_EBX(g); }
static void b7_div16(k5_group_t *g, int p)      { (void) p; XOR_DX(g); MOV_AX_IMM(g); DIV_BX(g); }
static void b7_div16_mov(k5_group_t *g, int p)  { (void) p; MOV_DX_0(g); MOV_AX_IMM(g); DIV_BX(g); }
static void b7_div8(k5_group_t *g, int p)       { (void) p; XOR_AH(g); MOV_AL_IMM(g); DIV_BL(g); }
static void b7_div8_mov(k5_group_t *g, int p)   { (void) p; MOV_AH_0(g); MOV_AL_IMM(g); DIV_BL(g); }
static void b7_div8_ax(k5_group_t *g, int p)    { (void) p; MOV_AX_1FFF(g); DIV_BL(g); }
static void b7_imul_xor(k5_group_t *g, int p)   { (void) p; IMUL_EDX_ESI(g); XOR_EDX(g); }
static void b7_imul_mov(k5_group_t *g, int p)   { (void) p; IMUL_EDX_ESI(g); MOV_EDX_0(g); }
static void b7_imul_sub(k5_group_t *g, int p)   { (void) p; IMUL_EDX_ESI(g); SUB_EDX(g); }

/* -- section E, taken branches by target ---------------------------- */

/* The outcome the row fixes for the conditional branch just added. */
static void
outcome(k5_group_t *g, int taken)
{
    g->insn[g->nr_insns - 1].cond  = 1;
    g->insn[g->nr_insns - 1].taken = (uint8_t) taken;
}

/* `jmp short $+N` is EB (N-2); the bytes jumped over are the gap. JCXZ and
   LOOP run under the CX-zero preamble, so both take. */
static void
build_over(k5_group_t *g, uint8_t opcode, int over, int copies)
{
    for (int c = 0; c < copies; c++) {
        I2(g, opcode, (uint8_t) over);
        if (opcode != 0xeb)
            outcome(g, 1);
        gap(g, over);
    }
}

static void b7_jmp_al(k5_group_t *g, int p)  { (void) p; build_over(g, 0xeb, 0, 4); }
static void b7_jmp6(k5_group_t *g, int p)    { (void) p; build_over(g, 0xeb, 6, 4); }
static void b7_jmp14(k5_group_t *g, int p)   { (void) p; build_over(g, 0xeb, 14, 2); }
static void b7_jmp30(k5_group_t *g, int p)   { (void) p; build_over(g, 0xeb, 30, 1); }
static void b7_jcxz14(k5_group_t *g, int p)  { (void) p; build_over(g, 0xe3, 14, 2); }
static void b7_jcxz30(k5_group_t *g, int p)  { (void) p; build_over(g, 0xe3, 30, 1); }
static void b7_loop30(k5_group_t *g, int p)  { (void) p; build_over(g, 0xe2, 30, 1); }

#define OR_EAX(g)      I66_2(g, 0x09, 0xc0)
#define INC_BX(g)      I1(g, 0x43)
#define TEST_BL(g, i)  I3(g, 0xf6, 0xc3, i)

static void
build_jcc8(k5_group_t *g, uint8_t jcc)
{
    /* EAX is zero from the preamble: JZ takes, JNZ does not. */
    for (int c = 0; c < 8; c++) {
        OR_EAX(g);
        I2(g, jcc, 0x00);
        outcome(g, jcc == 0x74);
    }
}

/* BX counts from zero: with the mask 1, `test bl, 1` clears ZF on the odd
   values the first and third copies see and sets it on the even ones, so
   JZ takes on the second and fourth copies of every four; with the mask 0,
   ZF is always set. */
static void
build_alt4(k5_group_t *g, uint8_t imm, uint8_t jcc)
{
    for (int c = 0; c < 4; c++) {
        INC_BX(g);
        TEST_BL(g, imm);
        I2(g, jcc, 0x00);
        outcome(g, imm ? (c & 1) : (jcc == 0x74));
    }
}

static void b7_jz_taken(k5_group_t *g, int p)  { (void) p; build_jcc8(g, 0x74); }
static void b7_jnz_nt(k5_group_t *g, int p)    { (void) p; build_jcc8(g, 0x75); }
static void b7_jz_alt(k5_group_t *g, int p)    { (void) p; build_alt4(g, 1, 0x74); }
static void b7_jz_always(k5_group_t *g, int p) { (void) p; build_alt4(g, 0, 0x74); }
static void b7_jnz_never(k5_group_t *g, int p) { (void) p; build_alt4(g, 0, 0x75); }

/* -- section G, the dot body minus one element ---------------------- */

#define DOT_LOADS 1
#define DOT_IMUL1 2
#define DOT_IMUL2 4
#define DOT_ECX   8
#define DOT_ACC   16

static void
build_dot(k5_group_t *g, int have)
{
    if (have & DOT_LOADS) {
        add_insn(g, 2, 5, 0x67, 0x66, 0x8b, 0x04, 0x8e);              /* mov eax, [esi+ecx*4]    */
        add_insn(g, 2, 6, 0x67, 0x66, 0x8b, 0x5c, 0x8e, 0x04);        /* mov ebx, [esi+ecx*4+4]  */
    }
    if (have & DOT_IMUL1)
        add_insn(g, 3, 6, 0x67, 0x66, 0x0f, 0xaf, 0x04, 0x8f);        /* imul eax, [edi+ecx*4]   */
    if (have & DOT_IMUL2)
        add_insn(g, 3, 7, 0x67, 0x66, 0x0f, 0xaf, 0x5c, 0x8f, 0x04);  /* imul ebx, [edi+ecx*4+4] */
    if (have & DOT_ECX)
        add_insn(g, 1, 4, 0x66, 0x83, 0xc1, 0x02);                    /* add ecx, 2              */
    if (have & DOT_ACC) {
        add_insn(g, 1, 3, 0x66, 0x01, 0xc2);                          /* add edx, eax            */
        add_insn(g, 1, 3, 0x66, 0x01, 0xdd);                          /* add ebp, ebx            */
    }
}

#define DOT_ALL (DOT_LOADS | DOT_IMUL1 | DOT_IMUL2 | DOT_ECX | DOT_ACC)

static void b7_dot_1imul(k5_group_t *g, int p)  { (void) p; build_dot(g, DOT_ALL & ~DOT_IMUL2); }
static void b7_dot_0imul(k5_group_t *g, int p)  { (void) p; build_dot(g, DOT_ALL & ~(DOT_IMUL1 | DOT_IMUL2)); }
static void b7_dot_noload(k5_group_t *g, int p) { (void) p; build_dot(g, DOT_ALL & ~DOT_LOADS); }
static void b7_dot_noidx(k5_group_t *g, int p)  { (void) p; build_dot(g, DOT_ALL & ~DOT_ECX); }
static void b7_dot_noacc(k5_group_t *g, int p)  { (void) p; build_dot(g, DOT_ALL & ~DOT_ACC); }

/* -- section H, the x87 rows still left over ----------------------- */

#define FLD_M64(g)     XMS(g, ESC_DD, 0, FQ_PI)              /* dd 06 disp   */
#define FLD_M64_BIG(g) XMS(g, ESC_DD, 0, FQ_BIG)
#define FLD_M80(g)     XMS(g, ESC_DB, 5, FT_SRC)             /* db 2e disp   */
#define FSTP_M64(g)    XMS(g, ESC_DD, 3, FQ_DST)             /* dd 1e disp   */
#define FST_M64(g)     XMS(g, ESC_DD, 2, FQ_DST)             /* dd 16 disp   */
#define FBSTP_M80(g)   XMS(g, ESC_DF, 6, BCD_DST)            /* df 36 disp   */
#define FRNDINT(g)     X2(g, ESC_D9, 0xfc)
#define FSCALE(g)      X2(g, ESC_D9, 0xfd)
#define FXCH_ST1(g)    X2(g, ESC_D9, 0xc9)
#define FINCSTP(g)     X2(g, ESC_D9, 0xf7)
#define FLD1(g)        X2(g, ESC_D9, 0xe8)
#define FADD_ST0ST1(g) X2(g, ESC_D8, 0xc1)
#define FSTP_ST0(g)    X2(g, ESC_DD, 0xd8)

static void b7_frnd_fadd_pop(k5_group_t *g, int p) { (void) p; FLD_M64(g); FRNDINT(g); FADD_ST0ST1(g); FSTP_ST0(g); }
static void b7_frnd_fadd_st(k5_group_t *g, int p)  { (void) p; FLD_M64(g); FRNDINT(g); FADD_ST0ST1(g); FSTP_M64(g); }
static void b7_frnd_fst_pop(k5_group_t *g, int p)  { (void) p; FLD_M64(g); FRNDINT(g); FST_M64(g); FSTP_ST0(g); }
static void b7_fscl_xch(k5_group_t *g, int p)
{
    (void) p;
    for (int c = 0; c < 4; c++) {
        FSCALE(g);
        FXCH_ST1(g);
    }
}
static void b7_finc_fxch(k5_group_t *g, int p)  { (void) p; FINCSTP(g); FXCH_ST1(g); }
static void b7_finc_fld1(k5_group_t *g, int p)  { (void) p; FINCSTP(g); FLD1(g); FSTP_ST0(g); }
static void b7_ld80_x2_xch(k5_group_t *g, int p) { (void) p; FLD_M80(g); FLD_M80(g); FXCH_ST1(g); FSTP_ST0(g); FSTP_ST0(g); }
/* `FLD big + FBSTP m80`: the same bytes as disk 5's `FLD m64 + FBSTP m80`. */
static void b7_ldbig_bstp(k5_group_t *g, int p) { (void) p; FLD_M64_BIG(g); FBSTP_M80(g); }

const k5_builder_t k5_disk7_builders[] = {
    { "FNSTSW AX + NOP",        MODE_REAL16, b7_sw_nop        },
    { "FNSTSW AX + MOV r,r",    MODE_REAL16, b7_sw_movi       },
    { "FNSTSW AX + ADD r,r",    MODE_REAL16, b7_sw_addi       },
    { "FNSTSW AX + MOV r,EAX",  MODE_REAL16, b7_sw_movd       },
    { "FNSTSW AX + 2 MOV r,r",  MODE_REAL16, b7_sw_2ind       },
    { "FNSTSW AX + FNSTCW m",   MODE_REAL16, b7_sw_cw         },
    { "FNSTCW m + FNSTSW AX",   MODE_REAL16, b7_cw_sw         },
    { "FNSTCW m + SAHF",        MODE_REAL16, b7_cw_sahf       },
    { "FNSTCW m + MOV r,r",     MODE_REAL16, b7_cw_movi       },

    { "ST m32 + LD m32 same",   MODE_REAL16, b7_sl            },
    { "ST/LD m32 same +use",    MODE_REAL16, b7_sl_u          },
    { "ST m32 + LD m32 other",  MODE_REAL16, b7_sl_o          },
    { "ST/LD m32 other +use",   MODE_REAL16, b7_sl_u_o        },
    { "ST/LD m32 line+4 +use",  MODE_REAL16, b7_sl_u_l4       },
    { "ST +1ALU+ LD same+use",  MODE_REAL16, b7_sl_gap1       },
    { "ST +2ALU+ LD same+use",  MODE_REAL16, b7_sl_gap2       },
    { "ST/LD m16 same +use",    MODE_REAL16, b7_sl16_u        },
    { "ST/LD m16 other +use",   MODE_REAL16, b7_sl16_u_o      },
    { "ST m32/LD m16 same+u",   MODE_REAL16, b7_sl32_16       },
    { "ST m16/LD m32 same+u",   MODE_REAL16, b7_sl16_32       },
    { "ST/LD m8 same +use",     MODE_REAL16, b7_sl8_u         },

    { "DIV r32 +reload MOV",    MODE_REAL16, b7_div32_mov     },
    { "DIV r32 +reload SUB",    MODE_REAL16, b7_div32_sub     },
    { "IDIV r32 +reload MOV",   MODE_REAL16, b7_idiv32_mov    },
    { "DIV r16 +reload",        MODE_REAL16, b7_div16         },
    { "DIV r16 +reload MOV",    MODE_REAL16, b7_div16_mov     },
    { "DIV r8 +reload",         MODE_REAL16, b7_div8          },
    { "DIV r8 +reload MOV",     MODE_REAL16, b7_div8_mov      },
    { "DIV r8 +MOV AX only",    MODE_REAL16, b7_div8_ax       },
    { "IMUL r32 + XOR r,r",     MODE_REAL16, b7_imul_xor      },
    { "IMUL r32 + MOV r,0",     MODE_REAL16, b7_imul_mov      },
    { "IMUL r32 + SUB r,r",     MODE_REAL16, b7_imul_sub      },

    { "JMP short, aligned",     MODE_REAL16, b7_jmp_al        },
    { "JMP over 6, same half",  MODE_REAL16, b7_jmp6          },
    { "JMP over 14 next half",  MODE_REAL16, b7_jmp14         },
    { "JMP over 30 next line",  MODE_REAL16, b7_jmp30         },
    { "JCXZ over14 next half",  MODE_REAL16, b7_jcxz14        },
    { "JCXZ over30 next line",  MODE_REAL16, b7_jcxz30        },
    { "LOOP over30 next line",  MODE_REAL16, b7_loop30        },
    { "OR + JZ taken",          MODE_REAL16, b7_jz_taken      },
    { "OR + JNZ not taken",     MODE_REAL16, b7_jnz_nt        },
    { "INC/TEST/JZ alt T,NT",   MODE_REAL16, b7_jz_alt        },
    { "INC/TEST/JZ always T",   MODE_REAL16, b7_jz_always     },
    { "INC/TEST/JNZ never T",   MODE_REAL16, b7_jnz_never     },

    { "dot body, one IMUL",     MODE_REAL16, b7_dot_1imul     },
    { "dot body, no IMUL",      MODE_REAL16, b7_dot_0imul     },
    { "dot body, no loads",     MODE_REAL16, b7_dot_noload    },
    { "dot body, no ADD ECX",   MODE_REAL16, b7_dot_noidx     },
    { "dot body, no acc ADDs",  MODE_REAL16, b7_dot_noacc     },

    { "FLD+FRNDINT+FADD+pop",   MODE_REAL16, b7_frnd_fadd_pop },
    { "FLD+FRNDINT+FADD+st",    MODE_REAL16, b7_frnd_fadd_st  },
    { "FLD+FRNDINT+FST m+pop",  MODE_REAL16, b7_frnd_fst_pop  },
    { "FSCALE + FXCH",          MODE_REAL16, b7_fscl_xch      },
    { "FINCSTP + FXCH st1",     MODE_REAL16, b7_finc_fxch     },
    { "FINCSTP + FLD1 + pop",   MODE_REAL16, b7_finc_fld1     },
    { "2 FLD r80,FXCH,2 pop",   MODE_REAL16, b7_ld80_x2_xch   },
    { "FLD big + FBSTP m80",    MODE_REAL16, b7_ldbig_bstp    },
};

const int k5_disk7_nr_builders =
    (int) (sizeof(k5_disk7_builders) / sizeof(k5_disk7_builders[0]));
