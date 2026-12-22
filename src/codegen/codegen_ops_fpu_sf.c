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

/* What keeps any instruction from its compiled form, into temp3: ES set
   (FPU_check_pending_exceptions), IGNNE# asserted, which the handler's check
   would drop, and EM or TS (#NM, FP_ENTER). Worked out in temp0, which the
   compiled forms write least (sf_versions_left) */
static void
sf_guard(ir_data_t *ir)
{
    uop_MOVZX_REG_PTR_16(ir, IREG_temp0, &fpu_state.swd);
    uop_AND_IMM(ir, IREG_temp0, IREG_temp0, FPU_SW_Summary);
    uop_MOV_REG_PTR(ir, IREG_temp1, &fpu_ignne);
    uop_OR(ir, IREG_temp3, IREG_temp0, IREG_temp1);
    uop_MOV_REG_PTR(ir, IREG_temp0, &cr0);
    uop_AND_IMM(ir, IREG_temp0, IREG_temp0, 0xc);
    uop_OR(ir, IREG_temp3, IREG_temp3, IREG_temp0);
}

/* To the handler too unless ST(st) is tagged valid (00b), ORed into temp3.
   In: temp0 = stack top, temp1 = tag word. Uses temp2 */
static void
sf_guard_valid(ir_data_t *ir, int st)
{
    if (st) {
        uop_ADD_IMM(ir, IREG_temp2, IREG_temp0, st);
        uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 7);
        uop_ADD(ir, IREG_temp2, IREG_temp2, IREG_temp2);
    } else
        uop_ADD(ir, IREG_temp2, IREG_temp0, IREG_temp0);
    uop_SHR(ir, IREG_temp2, IREG_temp1, IREG_temp2);
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 3);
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

/* An arithmetic instruction, load or store: its handler's core called from the
   block (sf_jit_lookup). A memory operand goes through sf_jit_operand; the
   block makes the segment checks, the fetch and a store's write, in the
   handler's order */
static void
sf_core_call(codeblock_t *block, ir_data_t *ir, const sf_jit_op_t *op, uint32_t fetchdat, x86seg *target_seg)
{
    if (op->store) {
        codegen_check_seg_write(block, ir, target_seg);
        uop_LOAD_FUNC_ARG_IMM(ir, 0, fetchdat);
        uop_CALL_FUNC_RESULT(ir, IREG_temp2, op->fn);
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
    }
    uop_LOAD_FUNC_ARG_IMM(ir, 0, fetchdat);
    uop_CALL_FUNC(ir, op->fn);
}

/* Whether the block's temporaries in place have versions left for one more
   instruction (REG_VERSION_MAX): the most any writes each. They are written
   by nothing else, so this neither depends on nor changes what the rest of
   the block may write */
static int
sf_versions_left(void)
{
    return (reg_last_version[IREG_in_place(IREG_temp0)] + 12 <= REG_VERSION_MAX) &&
           (reg_last_version[IREG_in_place(IREG_temp1)] + 8 <= REG_VERSION_MAX) &&
           (reg_last_version[IREG_in_place(IREG_temp2)] + 16 <= REG_VERSION_MAX) &&
           (reg_last_version[IREG_in_place(IREG_temp3)] + 10 <= REG_VERSION_MAX);
}

/* A softfloat instruction: a guard, the handler's call when it fails, else
   the compiled form. 0 when there is no form or no room: the caller generates
   the call. The operand's address is in IREG_eaaddr. The block ends at the
   same instruction as with the call (codegen_reg_in_place) */
int
codegen_fpu_sf(codeblock_t *block, ir_data_t *ir, int (*handler)(uint32_t fetchdat), uint32_t fetchdat, x86seg *target_seg, uint32_t pc)
{
    const int          fxch    = (x87_op & 0x7f8) == 0x1c8;
    const int          i       = fetchdat & 7;
    const sf_jit_op_t *op      = fxch ? NULL : sf_jit_lookup(handler);
    const int          checked = target_seg->checked;
    int                jump_fast;
    int                jump_end;

    if (!fpu_softfloat || !hasfpu || (fpu_type < FPU_287XL) || (!fxch && !op) || !sf_versions_left())
        return 0;

    codegen_reg_in_place = 1;
    sf_guard(ir);
    if (fxch) {
        uop_MOVZX_REG_PTR_8(ir, IREG_temp0, &fpu_state.tos);
        uop_MOVZX_REG_PTR_16(ir, IREG_temp1, &fpu_state.tag);
        sf_guard_valid(ir, 0);
        sf_guard_valid(ir, i);
    } else if ((op->size == 2) || (op->size == 4))
        sf_guard_aligned(ir, target_seg, op->size);
    jump_fast = uop_CMP_IMM_JZ_DEST(ir, IREG_temp3, 0);
    uop_CALL_INSTRUCTION_FUNC(ir, handler, fetchdat);
    jump_end = uop_JMP_DEST(ir);
    uop_set_jump_dest(ir, jump_fast);

    /* No cycles: the recompiler's handlers take none (CLOCK_CYCLES_FPU
       is nothing in 386_dynarec_ops.c), the block's timing model prices
       the instruction */
    if (fxch)
        sf_fxch(ir, i);
    else
        sf_core_call(block, ir, op, fetchdat, target_seg);
    /* As the handler leaves it, in memory: the block's IREG_pc keeps the
       version it has with the call */
    uop_STORE_PTR_IMM(ir, &cpu_state.pc, pc + 1);
    /* Nothing loaded either way at the join */
    uop_NOP_BARRIER(ir);
    uop_set_jump_dest(ir, jump_end);
    codegen_reg_in_place = 0;

    target_seg->checked = checked;

    return 1;
}

#else

int
codegen_fpu_sf(UNUSED(codeblock_t *block), UNUSED(ir_data_t *ir), UNUSED(int (*handler)(uint32_t fetchdat)), UNUSED(uint32_t fetchdat), UNUSED(x86seg *target_seg), UNUSED(uint32_t pc))
{
    return 0;
}

#endif
