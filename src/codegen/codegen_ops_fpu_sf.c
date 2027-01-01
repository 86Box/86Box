/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          x87 instructions compiled for the softfloat FPU. Each does its
 *          handler's common case; anything else calls the handler.
 */
#include <stddef.h>
#include <stdint.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include <86box/plat_unused.h>
#include "x86.h"
#include "x86_flags.h"
#include "x86seg_common.h"
#include "x86seg.h"
#include "386_common.h"
#include "x87_sf.h"
#include "x87.h"
#include "softfloat3e/softfloat-specialize.h"
#include "x87_timings.h"
#include "codegen.h"
#include "codegen_accumulate.h"
#include "codegen_backend.h"
#include "codegen_ir.h"
#include "codegen_ops.h"
#include "codegen_ops_helpers.h"

#ifdef CODEGEN_BACKEND_HAS_PTR_IDX

/* The 80-bit registers, 16 bytes apart: the significand, then the sign and
   exponent */
_Static_assert(sizeof(fpu_state.st_space[0]) == 16, "softfloat register size");
_Static_assert(offsetof(floatx80, signif) == 0, "softfloat significand");
_Static_assert(offsetof(floatx80, signExp) == 8, "softfloat sign and exponent");

#    define SF_SIGNIF  ((void *) &fpu_state.st_space[0].signif)
#    define SF_SIGNEXP ((void *) &fpu_state.st_space[0].signExp)

/* Whether sf_jit_guard is known to hold at this point of the block: an
   instruction compiled here before this one left it right. It stops at any
   other interpreted instruction, which may change IGNNE# or CR0, and at LMSW
   (MOV CR0 ends the block); ES sets it itself */
static int sf_guard_known;

void
codegen_fpu_sf_reset(void)
{
    sf_guard_known = 0;
}

/* What keeps any instruction from its compiled form, into temp3: ES set
   (FPU_check_pending_exceptions), IGNNE# asserted, which the handler's check
   would drop, and EM or TS (#NM, FP_ENTER). Kept in sf_jit_guard for the
   instructions after it. Worked out in temp0, which the compiled forms write
   least (sf_versions_left) */
static void
sf_guard(ir_data_t *ir)
{
    if (sf_guard_known) {
        uop_MOV_REG_PTR(ir, IREG_temp3, &sf_jit_guard);
        return;
    }
    uop_MOVZX_REG_PTR_16(ir, IREG_temp0, &fpu_state.swd);
    uop_AND_IMM(ir, IREG_temp0, IREG_temp0, FPU_SW_Summary);
    uop_MOV_REG_PTR(ir, IREG_temp1, &fpu_ignne);
    uop_OR(ir, IREG_temp3, IREG_temp0, IREG_temp1);
    uop_MOV_REG_PTR(ir, IREG_temp0, &cr0);
    uop_AND_IMM(ir, IREG_temp0, IREG_temp0, 0xc);
    uop_OR(ir, IREG_temp3, IREG_temp3, IREG_temp0);
    uop_STORE_PTR_REG(ir, &sf_jit_guard, IREG_temp3, 4);
}

/* What the tag of ST(st) rules out, ORed into temp3: not valid (00b), empty
   (11b), or for a push not empty. In: temp0 = stack top, temp1 = tag word.
   Uses temp2 */
enum {
    SF_TAG_VALID,
    SF_TAG_NOT_EMPTY,
    SF_TAG_EMPTY
};

static void
sf_guard_tag(ir_data_t *ir, int st, int want)
{
    if (st) {
        uop_ADD_IMM(ir, IREG_temp2, IREG_temp0, st & 7);
        uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 7);
        uop_ADD(ir, IREG_temp2, IREG_temp2, IREG_temp2);
    } else
        uop_ADD(ir, IREG_temp2, IREG_temp0, IREG_temp0);
    uop_SHR(ir, IREG_temp2, IREG_temp1, IREG_temp2);
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 3);
    if (want == SF_TAG_EMPTY)
        uop_XOR_IMM(ir, IREG_temp2, IREG_temp2, 3);
    else if (want == SF_TAG_NOT_EMPTY) {
        /* 1 for 11b, 0 for the rest */
        uop_ADD_IMM(ir, IREG_temp2, IREG_temp2, 1);
        uop_SHR_IMM(ir, IREG_temp2, IREG_temp2, 2);
    }
    uop_OR(ir, IREG_temp3, IREG_temp3, IREG_temp2);
}

/* clear_C1() */
static void
sf_clear_c1(ir_data_t *ir)
{
    uop_MOVZX_REG_PTR_16(ir, IREG_temp1, &fpu_state.swd);
    uop_AND_IMM(ir, IREG_temp1, IREG_temp1, ~FPU_SW_C1 & 0xffff);
    uop_STORE_PTR_REG(ir, &fpu_state.swd, IREG_temp1, 2);
}

/* FXCH ST(i): sf_FXCH_sti */
static void
sf_fxch(ir_data_t *ir, int i)
{
    /* The handler's call leaves no temporary: the registers again */
    uop_MOVZX_REG_PTR_8(ir, IREG_temp0, &fpu_state.tos);
    uop_ADD_IMM(ir, IREG_temp2, IREG_temp0, i);
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 7);

    sf_clear_c1(ir);

    /* The swap, 16 bytes a register: each copied whole, as the handler's
       FPU_save_regi does */
    uop_SHL_IMM(ir, IREG_temp1, IREG_temp0, 4);
    uop_SHL_IMM(ir, IREG_temp3, IREG_temp2, 4);
#    ifdef CODEGEN_BACKEND_HAS_SWAP16
    uop_SWAP_PTR_IDX16(ir, (void *) &fpu_state.st_space[0], IREG_temp1, IREG_temp3);
#    else
    uop_LOAD_PTR_IDX(ir, IREG_temp0_Q, SF_SIGNIF, IREG_temp1, 8);
    uop_LOAD_PTR_IDX(ir, IREG_temp1_Q, SF_SIGNIF, IREG_temp3, 8);
    uop_STORE_PTR_IDX(ir, SF_SIGNIF, IREG_temp1, IREG_temp1_Q, 8);
    uop_STORE_PTR_IDX(ir, SF_SIGNIF, IREG_temp3, IREG_temp0_Q, 8);
    uop_LOAD_PTR_IDX(ir, IREG_temp0, SF_SIGNEXP, IREG_temp1, 2);
    uop_LOAD_PTR_IDX(ir, IREG_temp2, SF_SIGNEXP, IREG_temp3, 2);
    uop_STORE_PTR_IDX(ir, SF_SIGNEXP, IREG_temp1, IREG_temp2, 2);
    uop_STORE_PTR_IDX(ir, SF_SIGNEXP, IREG_temp3, IREG_temp0, 2);
#    endif
}

/* The register moves (FLD ST(i), FST(P) ST(i), FLDZ, FLD1, FCHS, FABS)
   without a call. The guard leaves a stack fault to the handler; the rest
   raises nothing */

/* The tag of the physical register in reg set to valid (00b), and with pop
   the one in temp0, the stack top, to empty (11b), in that order
   (FPU_save_regi, FPU_pop): the same register for FSTP ST(0). Uses temp1
   and temp2 */
static void
sf_tag_valid(ir_data_t *ir, int reg, int pop)
{
    uop_MOVZX_REG_PTR_16(ir, IREG_temp1, &fpu_state.tag);
    uop_MOV_IMM(ir, IREG_temp2, 3);
    uop_SHL(ir, IREG_temp2, IREG_temp2, reg);
    uop_SHL(ir, IREG_temp2, IREG_temp2, reg);
    uop_OR(ir, IREG_temp1, IREG_temp1, IREG_temp2);
    uop_XOR(ir, IREG_temp1, IREG_temp1, IREG_temp2);
    if (pop) {
        uop_MOV_IMM(ir, IREG_temp2, 3);
        uop_SHL(ir, IREG_temp2, IREG_temp2, IREG_temp0);
        uop_SHL(ir, IREG_temp2, IREG_temp2, IREG_temp0);
        uop_OR(ir, IREG_temp1, IREG_temp1, IREG_temp2);
    }
    uop_STORE_PTR_REG(ir, &fpu_state.tag, IREG_temp1, 2);
}

/* Register src_reg's 80 bits into register dst_reg (physical numbers),
   which are left as their offsets */
static void
sf_copy_reg(ir_data_t *ir, int src_reg, int dst_reg)
{
    uop_SHL_IMM(ir, src_reg, src_reg, 4);
    uop_SHL_IMM(ir, dst_reg, dst_reg, 4);
    uop_LOAD_PTR_IDX(ir, IREG_temp0_Q, SF_SIGNIF, src_reg, 8);
    uop_STORE_PTR_IDX(ir, SF_SIGNIF, dst_reg, IREG_temp0_Q, 8);
    uop_LOAD_PTR_IDX(ir, IREG_temp1, SF_SIGNEXP, src_reg, 2);
    uop_STORE_PTR_IDX(ir, SF_SIGNEXP, dst_reg, IREG_temp1, 2);
}

/* FLD ST(i): sf_FLD_sti */
static void
sf_fld_sti(ir_data_t *ir, int i)
{
    sf_clear_c1(ir);
    /* temp3 = the push destination, the new stack top; temp2 = ST(i),
       read before the push */
    uop_MOVZX_REG_PTR_8(ir, IREG_temp0, &fpu_state.tos);
    uop_ADD_IMM(ir, IREG_temp3, IREG_temp0, 7);
    uop_AND_IMM(ir, IREG_temp3, IREG_temp3, 7);
    uop_STORE_PTR_REG(ir, &fpu_state.tos, IREG_temp3, 1);
    sf_tag_valid(ir, IREG_temp3, 0);
    uop_ADD_IMM(ir, IREG_temp2, IREG_temp0, i);
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 7);
    sf_copy_reg(ir, IREG_temp2, IREG_temp3);
}

/* FST ST(i) and FSTP ST(i): sf_FST_sti, sf_FSTP_sti */
static void
sf_fst_sti(ir_data_t *ir, int i, int pop)
{
    sf_clear_c1(ir);
    /* temp0 = ST(0), temp3 = ST(i) */
    uop_MOVZX_REG_PTR_8(ir, IREG_temp0, &fpu_state.tos);
    uop_ADD_IMM(ir, IREG_temp3, IREG_temp0, i);
    uop_AND_IMM(ir, IREG_temp3, IREG_temp3, 7);
    sf_tag_valid(ir, IREG_temp3, pop);
    if (pop) {
        uop_ADD_IMM(ir, IREG_temp2, IREG_temp0, 1);
        uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 7);
        uop_STORE_PTR_REG(ir, &fpu_state.tos, IREG_temp2, 1);
    }
    sf_copy_reg(ir, IREG_temp0, IREG_temp3);
}

/* FLDZ and FLD1: sf_FLDZ, sf_FLD1 (Const_Z, Const_1) */
static void
sf_fld_const(ir_data_t *ir, const floatx80 *c)
{
    sf_clear_c1(ir);
    uop_MOVZX_REG_PTR_8(ir, IREG_temp0, &fpu_state.tos);
    uop_ADD_IMM(ir, IREG_temp3, IREG_temp0, 7);
    uop_AND_IMM(ir, IREG_temp3, IREG_temp3, 7);
    uop_STORE_PTR_REG(ir, &fpu_state.tos, IREG_temp3, 1);
    sf_tag_valid(ir, IREG_temp3, 0);
    uop_SHL_IMM(ir, IREG_temp3, IREG_temp3, 4);
    uop_MOV_REG_PTR(ir, IREG_temp0_Q, (void *) &c->signif);
    uop_STORE_PTR_IDX(ir, SF_SIGNIF, IREG_temp3, IREG_temp0_Q, 8);
    uop_MOV_IMM(ir, IREG_temp1, c->signExp);
    uop_STORE_PTR_IDX(ir, SF_SIGNEXP, IREG_temp3, IREG_temp1, 2);
}

/* FCHS and FABS: sf_FCHS, sf_FABS (floatx80_chs, floatx80_abs) */
static void
sf_sign(ir_data_t *ir, int chs)
{
    sf_clear_c1(ir);
    uop_MOVZX_REG_PTR_8(ir, IREG_temp0, &fpu_state.tos);
    sf_tag_valid(ir, IREG_temp0, 0);
    uop_SHL_IMM(ir, IREG_temp3, IREG_temp0, 4);
    uop_LOAD_PTR_IDX(ir, IREG_temp1, SF_SIGNEXP, IREG_temp3, 2);
    if (chs)
        uop_XOR_IMM(ir, IREG_temp1, IREG_temp1, 0x8000);
    else
        uop_AND_IMM(ir, IREG_temp1, IREG_temp1, 0x7fff);
    uop_STORE_PTR_IDX(ir, SF_SIGNEXP, IREG_temp3, IREG_temp1, 2);
}

/* FNSTSW AX: sf_FNSTSW_AX (i387_get_status_word). EAX is written whole: a
   host can't forward a store of 2 bytes to the load of 4 that reads it next */
static void
sf_fnstsw_ax(ir_data_t *ir)
{
    uop_MOVZX_REG_PTR_16(ir, IREG_temp1, &fpu_state.swd);
    uop_AND_IMM(ir, IREG_temp1, IREG_temp1, ~FPU_SW_Top & 0xffff);
    uop_MOVZX_REG_PTR_8(ir, IREG_temp0, &fpu_state.tos);
    uop_SHL_IMM(ir, IREG_temp0, IREG_temp0, 11);
    uop_OR(ir, IREG_temp1, IREG_temp1, IREG_temp0);
    uop_MOV_REG_PTR(ir, IREG_temp0, &EAX);
    uop_AND_IMM(ir, IREG_temp0, IREG_temp0, 0xffff0000);
    uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp1);
    uop_STORE_PTR_REG(ir, &EAX, IREG_temp0, 4);
}

/* A word or doubleword operand at an address off its alignment goes to the
   handler too, ORed into temp3: the handler reads one within a page through
   the page's pointer (fetch_ea's eal_r), which charges no misaligned access,
   where the block's read (readmemwl, readmemll) charges timing_misaligned */
static void
sf_guard_aligned(ir_data_t *ir, x86seg *target_seg, int size)
{
    uop_ADD(ir, IREG_temp2, ireg_seg_base(target_seg), IREG_eaaddr);
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, size - 1);
    uop_OR(ir, IREG_temp3, IREG_temp3, IREG_temp2);
}

/* The limit check of an operand of size bytes. The handler sums its end in 64
   bits (ea_outside_limit): past 4 GB it faults in a flat segment too, which
   CHECK_SEG_LIMITS leaves out, and which a 32-bit end misses */
static void
sf_check_limits(codeblock_t *block, ir_data_t *ir, x86seg *target_seg, int size)
{
    uop_CMN_IMM_JC(ir, IREG_eaaddr, size - 1, (target_seg == &cpu_state.seg_ss) ? codegen_ss_rout : codegen_gpf_rout);
    CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, size - 1);
}

/* A store's write, after its core answered in temp2 (sf_jit_op_t): the limit
   check and the write, which can fault with the status word as it was, then
   the status word, FERR# and the pop */
static void
sf_store_write(codeblock_t *block, ir_data_t *ir, const sf_jit_op_t *op, x86seg *target_seg)
{
    int jump_skip;
    int jump_ferr;

    jump_skip = uop_CMP_IMM_JZ_DEST(ir, IREG_temp2, (uint32_t) SF_JIT_STORE_SKIP);
    sf_check_limits(block, ir, target_seg, op->size);
    if (op->size == 8) {
        uop_MOV_REG_PTR(ir, IREG_temp0_Q, &sf_jit_operand);
        uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0_Q);
    } else {
        uop_MOV_REG_PTR(ir, IREG_temp0, &sf_jit_operand);
        uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, (op->size == 4) ? IREG_temp0 : IREG_temp0_W);
    }
    uop_STORE_PTR_REG(ir, &fpu_state.swd, IREG_temp2, 2);

    /* x87_ferr_store_done() only when it has an exception to raise; the
       call leaves no register loaded, as the branch over it finds them */
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, SF_JIT_STORE_FERR);
    jump_ferr = uop_CMP_IMM_JZ_DEST(ir, IREG_temp2, 0);
    uop_CALL_FUNC(ir, x87_ferr_store_done);
    uop_set_jump_dest(ir, jump_ferr);

    if (op->store == SF_JIT_STORE_POP) {
        /* FPU_pop(): ST(0) tagged empty (11b), then the stack top moves.
           A shift by 2r is made as two by r */
        uop_MOVZX_REG_PTR_8(ir, IREG_temp0, &fpu_state.tos);
        uop_MOVZX_REG_PTR_16(ir, IREG_temp1, &fpu_state.tag);
        uop_MOV_IMM(ir, IREG_temp3, 3);
        uop_SHL(ir, IREG_temp3, IREG_temp3, IREG_temp0);
        uop_SHL(ir, IREG_temp3, IREG_temp3, IREG_temp0);
        uop_OR(ir, IREG_temp1, IREG_temp1, IREG_temp3);
        uop_STORE_PTR_REG(ir, &fpu_state.tag, IREG_temp1, 2);
        uop_ADD_IMM(ir, IREG_temp0, IREG_temp0, 1);
        uop_AND_IMM(ir, IREG_temp0, IREG_temp0, 7);
        uop_STORE_PTR_REG(ir, &fpu_state.tos, IREG_temp0, 1);
        /* Nothing loaded either way at the join */
        uop_NOP_BARRIER(ir);
    }
    uop_set_jump_dest(ir, jump_skip);
}

/* The high halves of the operand and of the significand (little-endian
   hosts) */
#    define SF_JIT_OPERAND_HI ((void *) (((uint8_t *) &sf_jit_operand) + 4))
#    define SF_SIGNIF_HI      ((void *) (((uint8_t *) &fpu_state.st_space[0].signif) + 4))

/* The answer of a store's core or of its fast form, carried across the join
   of the two (sf_fst_fast), where no IR register may be live: each way writes
   it just before the join and the instruction reads it just after, on the
   CPU thread, so a static does, as sf_jit_operand does for the operand. It
   is not guest state: nothing else reads it */
/* sf_jit_store_sw lives in cpu_cur->_sf_jit_store_sw. */
#define sf_jit_store_sw (cpu_cur->_sf_jit_store_sw)

/* FLD m32 or m64 of a normal value (biased exponent 1 to FEh, or 7FEh) to
   an empty register: the block converts it itself, exactly as f32_to_extF80
   and f64_to_extF80 do (the exponent rebiased by 16383 - 127 or 16383 -
   1023, the integer bit set, the fraction shifted up by 40 or 11), which
   raises nothing: no flag, C1 cleared, the push. Anything else, a zero, a
   denormal (DE), an infinity, a NaN (IE for an SNaN) or a stack overflow,
   goes to the core. The value is in sf_jit_operand */
/* A value's two halves are stored as one on x86-64: a load of all 8 bytes
   that follows can't be forwarded from two stores of 4, and waits for them
   (sf_vertex 13% faster on Zen 5). On ARM64 the join costs more than it saves
   (4% slower on an M6) */
#    if defined __aarch64__ || defined _M_ARM64
#        define SF_JOIN_HALVES 0
#    else
#        define SF_JOIN_HALVES 1
#    endif

/* temp0_Q = hi:lo */
static void
sf_join(ir_data_t *ir, int lo, int hi)
{
    uop_MOVZX(ir, IREG_temp0_Q, lo);
    uop_MOVZX(ir, IREG_temp1_Q, hi);
    uop_PUNPCKLDQ(ir, IREG_temp0_Q, IREG_temp0_Q, IREG_temp1_Q);
}

static void
sf_fld_fast(ir_data_t *ir, uint32_t fetchdat, const sf_jit_op_t *op)
{
    const int is_double = (op->size == 8);
    const int exp_bits  = is_double ? 11 : 8;
    const int exp_shift = 31 - exp_bits;
    int       jump_fast;
    int       jump_end;

    /* temp3 gathers what rules the fast form out: the exponent not 1 to
       FEh, ((e - 1) & 1FFh) + 2 >= 100h (7FEh, FFFh and 800h for a double),
       and the push destination ST(-1) not empty (11b). temp1 = the single or
       the double's high half, temp0 = the new stack top. A shift by 2r is
       made as two by r */
    uop_MOV_REG_PTR(ir, IREG_temp1, is_double ? SF_JIT_OPERAND_HI : (void *) &sf_jit_operand);
    uop_SHR_IMM(ir, IREG_temp3, IREG_temp1, exp_shift);
    uop_AND_IMM(ir, IREG_temp3, IREG_temp3, (1 << exp_bits) - 1);
    uop_SUB_IMM(ir, IREG_temp3, IREG_temp3, 1);
    uop_AND_IMM(ir, IREG_temp3, IREG_temp3, (2 << exp_bits) - 1);
    uop_ADD_IMM(ir, IREG_temp3, IREG_temp3, 2);
    uop_SHR_IMM(ir, IREG_temp3, IREG_temp3, exp_bits);
    uop_MOVZX_REG_PTR_8(ir, IREG_temp0, &fpu_state.tos);
    uop_ADD_IMM(ir, IREG_temp0, IREG_temp0, 7);
    uop_AND_IMM(ir, IREG_temp0, IREG_temp0, 7);
    uop_MOVZX_REG_PTR_16(ir, IREG_temp2, &fpu_state.tag);
    uop_SHR(ir, IREG_temp2, IREG_temp2, IREG_temp0);
    uop_SHR(ir, IREG_temp2, IREG_temp2, IREG_temp0);
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 3);
    uop_XOR_IMM(ir, IREG_temp2, IREG_temp2, 3);
    uop_OR(ir, IREG_temp3, IREG_temp3, IREG_temp2);
    jump_fast = uop_CMP_IMM_JZ_DEST(ir, IREG_temp3, 0);

    /* The core; its call leaves no register loaded, as the fast form finds
       them */
    uop_LOAD_FUNC_ARG_IMM(ir, 0, fetchdat);
    uop_CALL_FUNC(ir, op->fn);
    jump_end = uop_JMP_DEST(ir);

    uop_set_jump_dest(ir, jump_fast);
    /* FPU_push(), the register tagged valid (FPU_save_regi) */
    uop_STORE_PTR_REG(ir, &fpu_state.tos, IREG_temp0, 1);
    uop_MOVZX_REG_PTR_16(ir, IREG_temp2, &fpu_state.tag);
    uop_MOV_IMM(ir, IREG_temp3, 3);
    uop_SHL(ir, IREG_temp3, IREG_temp3, IREG_temp0);
    uop_SHL(ir, IREG_temp3, IREG_temp3, IREG_temp0);
    uop_OR(ir, IREG_temp2, IREG_temp2, IREG_temp3);
    uop_XOR(ir, IREG_temp2, IREG_temp2, IREG_temp3);
    uop_STORE_PTR_REG(ir, &fpu_state.tag, IREG_temp2, 2);
    /* clear_C1() */
    uop_MOVZX_REG_PTR_16(ir, IREG_temp2, &fpu_state.swd);
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, ~FPU_SW_C1 & 0xffff);
    uop_STORE_PTR_REG(ir, &fpu_state.swd, IREG_temp2, 2);
    /* The sign and the exponent, rebiased */
    uop_SHL_IMM(ir, IREG_temp0, IREG_temp0, 4);
    uop_SHR_IMM(ir, IREG_temp2, IREG_temp1, exp_shift);
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, (1 << exp_bits) - 1);
    uop_ADD_IMM(ir, IREG_temp2, IREG_temp2, 16383 - ((1 << (exp_bits - 1)) - 1));
    uop_SHR_IMM(ir, IREG_temp3, IREG_temp1, 31);
    uop_SHL_IMM(ir, IREG_temp3, IREG_temp3, 15);
    uop_OR(ir, IREG_temp2, IREG_temp2, IREG_temp3);
    uop_STORE_PTR_IDX(ir, SF_SIGNEXP, IREG_temp0, IREG_temp2, 2);
    /* The significand: the integer bit, the fraction's 23 or 52 bits above
       zeros */
    uop_SHL_IMM(ir, IREG_temp1, IREG_temp1, exp_bits);
    if (is_double) {
        uop_MOV_REG_PTR(ir, IREG_temp2, &sf_jit_operand);
        uop_SHR_IMM(ir, IREG_temp3, IREG_temp2, 21);
        uop_OR(ir, IREG_temp1, IREG_temp1, IREG_temp3);
        uop_SHL_IMM(ir, IREG_temp2, IREG_temp2, 11);
    } else
        uop_MOV_IMM(ir, IREG_temp2, 0);
    uop_OR_IMM(ir, IREG_temp1, IREG_temp1, 0x80000000);
    if (SF_JOIN_HALVES) {
        sf_join(ir, IREG_temp2, IREG_temp1);
        uop_STORE_PTR_IDX(ir, SF_SIGNIF, IREG_temp0, IREG_temp0_Q, 8);
    } else {
        uop_STORE_PTR_IDX(ir, SF_SIGNIF, IREG_temp0, IREG_temp2, 4);
        uop_STORE_PTR_IDX(ir, SF_SIGNIF_HI, IREG_temp0, IREG_temp1, 4);
    }
    /* Nothing loaded either way at the join */
    uop_NOP_BARRIER(ir);
    uop_set_jump_dest(ir, jump_end);
}

/* FST(P) m32 or m64 of a value it holds exactly: ST(0) not empty, normal
   (the integer bit set), its exponent within the format's normal range
   (3F81h to 407Eh, or 3C01h to 43FEh) and the significand's low 40 or 11
   bits zero, which extF80_to_f32 and extF80_to_f64 convert with no rounding,
   whatever the rounding control, and no flag. The block converts it into
   sf_jit_operand, and answers the status word the store leaves, C1 cleared,
   in temp2, as the core does (sf_store_write). Anything else goes to the
   core. Results computed in single precision are such values for an m32 */
static void
sf_fst_fast(ir_data_t *ir, uint32_t fetchdat, const sf_jit_op_t *op)
{
    const int is_double = (op->size == 8);
    const int exp_bits  = is_double ? 11 : 8;
    const int rebias    = 16383 - ((1 << (exp_bits - 1)) - 1);
    int       jump_fast;
    int       jump_end;

    /* temp3 gathers what rules the fast form out; temp0 = ST(0)'s offset */
    uop_MOVZX_REG_PTR_8(ir, IREG_temp0, &fpu_state.tos);
    uop_MOVZX_REG_PTR_16(ir, IREG_temp1, &fpu_state.tag);
    uop_SHR(ir, IREG_temp1, IREG_temp1, IREG_temp0);
    uop_SHR(ir, IREG_temp1, IREG_temp1, IREG_temp0);
    uop_AND_IMM(ir, IREG_temp1, IREG_temp1, 3);
    /* 1 for empty (11b), 0 for the rest */
    uop_ADD_IMM(ir, IREG_temp1, IREG_temp1, 1);
    uop_SHR_IMM(ir, IREG_temp3, IREG_temp1, 2);
    uop_SHL_IMM(ir, IREG_temp0, IREG_temp0, 4);
    uop_LOAD_PTR_IDX(ir, IREG_temp1, SF_SIGNIF, IREG_temp0, 4);
    if (is_double)
        uop_AND_IMM(ir, IREG_temp1, IREG_temp1, 0x7ff);
    uop_OR(ir, IREG_temp3, IREG_temp3, IREG_temp1);
    uop_LOAD_PTR_IDX(ir, IREG_temp1, SF_SIGNIF_HI, IREG_temp0, 4);
    if (!is_double) {
        uop_AND_IMM(ir, IREG_temp2, IREG_temp1, 0xff);
        uop_OR(ir, IREG_temp3, IREG_temp3, IREG_temp2);
    }
    uop_XOR_IMM(ir, IREG_temp1, IREG_temp1, 0x80000000);
    uop_SHR_IMM(ir, IREG_temp1, IREG_temp1, 31);
    uop_OR(ir, IREG_temp3, IREG_temp3, IREG_temp1);
    /* ((e - 3F81h) & FFFFh) + 2 >= 100h for an exponent out of range (3C01h
       and 800h for a double) */
    uop_LOAD_PTR_IDX(ir, IREG_temp1, SF_SIGNEXP, IREG_temp0, 2);
    uop_AND_IMM(ir, IREG_temp1, IREG_temp1, 0x7fff);
    uop_SUB_IMM(ir, IREG_temp1, IREG_temp1, rebias + 1);
    uop_AND_IMM(ir, IREG_temp1, IREG_temp1, 0xffff);
    uop_ADD_IMM(ir, IREG_temp1, IREG_temp1, 2);
    uop_SHR_IMM(ir, IREG_temp1, IREG_temp1, exp_bits);
    uop_OR(ir, IREG_temp3, IREG_temp3, IREG_temp1);
    jump_fast = uop_CMP_IMM_JZ_DEST(ir, IREG_temp3, 0);

    /* The core. Each way leaves its answer in sf_jit_store_sw, and no
       register loaded at the join */
    uop_LOAD_FUNC_ARG_IMM(ir, 0, fetchdat);
    uop_CALL_FUNC_RESULT(ir, IREG_temp2, op->fn);
    uop_STORE_PTR_REG(ir, &sf_jit_store_sw, IREG_temp2, 4);
    uop_NOP_BARRIER(ir);
    jump_end = uop_JMP_DEST(ir);

    uop_set_jump_dest(ir, jump_fast);
    /* The single, or the double's high half: the sign, the exponent
       rebiased, the fraction's top 23 or 20 bits */
    uop_LOAD_PTR_IDX(ir, IREG_temp1, SF_SIGNEXP, IREG_temp0, 2);
    uop_AND_IMM(ir, IREG_temp3, IREG_temp1, 0x7fff);
    uop_SUB_IMM(ir, IREG_temp3, IREG_temp3, rebias);
    uop_SHL_IMM(ir, IREG_temp3, IREG_temp3, 31 - exp_bits);
    uop_AND_IMM(ir, IREG_temp1, IREG_temp1, 0x8000);
    uop_SHL_IMM(ir, IREG_temp1, IREG_temp1, 16);
    uop_OR(ir, IREG_temp1, IREG_temp1, IREG_temp3);
    uop_LOAD_PTR_IDX(ir, IREG_temp3, SF_SIGNIF_HI, IREG_temp0, 4);
    uop_SHL_IMM(ir, IREG_temp2, IREG_temp3, 1);
    uop_SHR_IMM(ir, IREG_temp2, IREG_temp2, exp_bits + 1);
    uop_OR(ir, IREG_temp1, IREG_temp1, IREG_temp2);
    if (is_double) {
        /* The low half: the fraction's next 32 bits */
        uop_SHL_IMM(ir, IREG_temp3, IREG_temp3, 21);
        uop_LOAD_PTR_IDX(ir, IREG_temp2, SF_SIGNIF, IREG_temp0, 4);
        uop_SHR_IMM(ir, IREG_temp2, IREG_temp2, 11);
        uop_OR(ir, IREG_temp2, IREG_temp2, IREG_temp3);
        if (SF_JOIN_HALVES) {
            sf_join(ir, IREG_temp2, IREG_temp1);
            uop_STORE_PTR_REG(ir, &sf_jit_operand, IREG_temp0_Q, 8);
        } else {
            uop_STORE_PTR_REG(ir, SF_JIT_OPERAND_HI, IREG_temp1, 4);
            uop_STORE_PTR_REG(ir, &sf_jit_operand, IREG_temp2, 4);
        }
    } else
        uop_STORE_PTR_REG(ir, &sf_jit_operand, IREG_temp1, 4);
    /* The status word the store leaves: C1 cleared, no flag */
    uop_MOVZX_REG_PTR_16(ir, IREG_temp2, &fpu_state.swd);
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, ~FPU_SW_C1 & 0xffff);
    uop_STORE_PTR_REG(ir, &sf_jit_store_sw, IREG_temp2, 4);
    uop_NOP_BARRIER(ir);
    uop_set_jump_dest(ir, jump_end);
    uop_MOV_REG_PTR(ir, IREG_temp2, &sf_jit_store_sw);
}

/* An arithmetic instruction, compare, load or store: its handler's core called
   from the block (sf_jit_lookup). A memory operand goes through
   sf_jit_operand; the block makes the segment checks, the fetch and a store's
   write, in the handler's order */
static void
sf_core_call(codeblock_t *block, ir_data_t *ir, const sf_jit_op_t *op, int fast, uint32_t fetchdat, x86seg *target_seg)
{
    if (op->store) {
        codegen_check_seg_write(block, ir, target_seg);
        if (fast)
            sf_fst_fast(ir, fetchdat, op);
        else {
            uop_LOAD_FUNC_ARG_IMM(ir, 0, fetchdat);
            uop_CALL_FUNC_RESULT(ir, IREG_temp2, op->fn);
        }
        sf_store_write(block, ir, op, target_seg);
        return;
    }
    if (op->size) {
        codegen_check_seg_read(block, ir, target_seg);
        sf_check_limits(block, ir, target_seg, op->size);
        if (op->size == 8) {
            uop_MEM_LOAD_DOUBLE(ir, IREG_temp0_D, ireg_seg_base(target_seg), IREG_eaaddr);
            uop_STORE_PTR_REG(ir, &sf_jit_operand, IREG_temp0_D, 8);
        } else if (op->size == 4) {
            uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(target_seg), IREG_eaaddr);
            uop_STORE_PTR_REG(ir, &sf_jit_operand, IREG_temp0, 4);
        } else {
            uop_MEM_LOAD_REG(ir, IREG_temp0_W, ireg_seg_base(target_seg), IREG_eaaddr);
            uop_MOVZX(ir, IREG_temp0, IREG_temp0_W);
            uop_STORE_PTR_REG(ir, &sf_jit_operand, IREG_temp0, 4);
        }
        if (fast) {
            sf_fld_fast(ir, fetchdat, op);
            return;
        }
    }
    uop_LOAD_FUNC_ARG_IMM(ir, 0, fetchdat);
    uop_CALL_FUNC(ir, op->fn);
}

/* The register move or FNSTSW AX the escape's low three bits and ModR/M
   (x87_op) name, by its first encoding, or 0 */
static int
sf_move_form(uint16_t escape)
{
    switch (escape & 0x7f8) {
        case 0x1c0: /* FLD ST(i) */
        case 0x1c8: /* FXCH */
        case 0x5d0: /* FST ST(i) */
        case 0x5d8: /* FSTP ST(i) */
            return escape & 0x7f8;
        default:
            break;
    }
    switch (escape) {
        case 0x1e0: /* FCHS */
        case 0x1e1: /* FABS */
        case 0x1e8: /* FLD1 */
        case 0x1ee: /* FLDZ */
        case 0x7e0: /* FNSTSW AX */
            return escape;
        default:
            return 0;
    }
}

/* Whether the block's temporaries in place have versions left for one more
   instruction (REG_VERSION_MAX): the most any writes each, of temp1 by far
   the most FST(P) made in the block (fast_store). They are written by
   nothing else, so this neither depends on nor changes what the rest of the
   block may write */
static int
sf_versions_left(int fast_store)
{
    return (reg_last_version[IREG_in_place(IREG_temp0)] + 12 <= REG_VERSION_MAX) &&
           (reg_last_version[IREG_in_place(IREG_temp1)] + (fast_store ? 32 : 14) <= REG_VERSION_MAX) &&
           (reg_last_version[IREG_in_place(IREG_temp2)] + 20 <= REG_VERSION_MAX) &&
           (reg_last_version[IREG_in_place(IREG_temp3)] + 22 <= REG_VERSION_MAX) &&
           (reg_last_version[IREG_in_place(IREG_temp0d)] + 6 <= REG_VERSION_MAX) &&
           (reg_last_version[IREG_in_place(IREG_temp1d)] + 6 <= REG_VERSION_MAX);
}

/* A softfloat instruction: a guard, the handler's call when it fails, else
   the compiled form. 0 when there is no form or no room: the caller generates
   the call. The operand's address is in IREG_eaaddr. The block ends at the
   same instruction as with the call (codegen_reg_in_place) */
int
codegen_fpu_sf(codeblock_t *block, ir_data_t *ir, int (*handler)(uint32_t fetchdat), uint32_t fetchdat, x86seg *target_seg, uint32_t pc)
{
    const int          move    = sf_move_form(x87_op);
    const int          i       = fetchdat & 7;
    const sf_jit_op_t *op      = move ? NULL : sf_jit_lookup(handler);
    /* An m32 store calls its core when the code runs in more than single
       precision, as few of its values are a single's; any store does when it
       is short of versions */
    const int          fast    = op && op->fast && (!op->store || (((op->size == 8) || !(fpu_state.cwd & 0x300)) && sf_versions_left(1)));
    const int          checked = target_seg->checked;
    int                jump_fast;
    int                jump_end;

    if (!fpu_softfloat || !hasfpu || (fpu_type < FPU_287XL) || (!move && !op) || !sf_versions_left(0))
        return 0;

    codegen_reg_in_place = 1;
    sf_guard(ir);
    if (move && (move != 0x7e0)) {
        uop_MOVZX_REG_PTR_8(ir, IREG_temp0, &fpu_state.tos);
        uop_MOVZX_REG_PTR_16(ir, IREG_temp1, &fpu_state.tag);
        if (move == 0x1c8) {
            sf_guard_tag(ir, 0, SF_TAG_VALID);
            sf_guard_tag(ir, i, SF_TAG_VALID);
        } else {
            if ((move != 0x1e8) && (move != 0x1ee))
                sf_guard_tag(ir, (move == 0x1c0) ? i : 0, SF_TAG_NOT_EMPTY);
            if ((move == 0x1c0) || (move == 0x1e8) || (move == 0x1ee))
                sf_guard_tag(ir, -1, SF_TAG_EMPTY);
        }
    } else if (op && ((op->size == 2) || (op->size == 4)))
        sf_guard_aligned(ir, target_seg, op->size);
    jump_fast = uop_CMP_IMM_JZ_DEST(ir, IREG_temp3, 0);
    uop_CALL_INSTRUCTION_FUNC(ir, handler, fetchdat);
    uop_CALL_FUNC(ir, sf_jit_guard_update);
    jump_end = uop_JMP_DEST(ir);
    uop_set_jump_dest(ir, jump_fast);

    /* No cycles: the recompiler's handlers take none (CLOCK_CYCLES_FPU
       is nothing in 386_dynarec_ops.c), the block's timing model prices
       the instruction */
    switch (move) {
        case 0:
            sf_core_call(block, ir, op, fast, fetchdat, target_seg);
            break;
        case 0x1c0:
            sf_fld_sti(ir, i);
            break;
        case 0x1c8:
            sf_fxch(ir, i);
            break;
        case 0x5d0:
        case 0x5d8:
            sf_fst_sti(ir, i, move == 0x5d8);
            break;
        case 0x7e0:
            sf_fnstsw_ax(ir);
            break;
        case 0x1e8:
        case 0x1ee:
            sf_fld_const(ir, (move == 0x1e8) ? &Const_1 : &Const_Z);
            break;
        default:
            sf_sign(ir, move == 0x1e0);
            break;
    }
    /* As the handler leaves it, in memory: the block's IREG_pc keeps the
       version it has with the call */
    uop_STORE_PTR_IMM(ir, &cpu_state.pc, pc + 1);
    /* Nothing loaded either way at the join */
    uop_NOP_BARRIER(ir);
    uop_set_jump_dest(ir, jump_end);
    codegen_reg_in_place = 0;
    sf_guard_known       = 1;

    target_seg->checked = checked;

    return 1;
}

#else

void
codegen_fpu_sf_reset(void)
{
}

int
codegen_fpu_sf(UNUSED(codeblock_t *block), UNUSED(ir_data_t *ir), UNUSED(int (*handler)(uint32_t fetchdat)), UNUSED(uint32_t fetchdat), UNUSED(x86seg *target_seg), UNUSED(uint32_t pc))
{
    return 0;
}

#endif
