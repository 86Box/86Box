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
#include "codegen.h"
#include "codegen_accumulate.h"
#include "codegen_ir.h"
#include "codegen_ops.h"
#include "codegen_ops_fpu_arith.h"
#include "codegen_ops_helpers.h"
#include "codegen_ops_jit_wrappers.h"

/* Precision control 24-bit: the chip rounds every ADD/SUB/MUL/DIV/SQRT
   result to single. This resolves at compile time: the block key
   (CPU_STATUS_FPU_PC24) or codegen_fpu_rc_nearest's (codegen_fpu_rc_any's)
   check holds npxc's precision to what it is now.
   Rounding control: only FADD and FIADD of memory (fadd_mem) and the FDIV
   family honour it, as interpreted; both take a directed RC as it is when
   they run. The rest round to nearest whatever RC says. */
#define uop_FROUND_PC(ir, reg)                \
    do {                                      \
        if (!(cpu_state.npxc & 0x300))        \
            uop_FROUND_S(ir, reg, reg);       \
    } while (0)

/* The compare of FCOM, FCOMP and FCOMPP, x87_compare() in the interpreter.
   A double from an m32 operand can't be CHKCOP's second image (its low 29
   mantissa bits are zero), so the m32 forms keep FCOM. */
#ifdef CODEGEN_BACKEND_HAS_FCOM_CHKCOP
#    define uop_FCOM_X87(ir, dst_reg, src_reg_a, src_reg_b) uop_FCOM_CHKCOP(ir, dst_reg, src_reg_a, src_reg_b, 0)
#else
#    define uop_FCOM_X87(ir, dst_reg, src_reg_a, src_reg_b) uop_FCOM(ir, dst_reg, src_reg_a, src_reg_b)
#endif

extern int x87_dyn_fdiv(uint32_t imm);
extern int x87_dyn_fdiv_rc(uint32_t imm);
extern int x87_dyn_ftst_nan(uint32_t imm);

/* The FDIV family of the legacy FPU: the quotient comes from the
   interpreter's divide (x87_dyn_fdiv, 386_dynarec.c), so a compiled
   division raises the x87 exceptions and rounds exactly as an interpreted
   one. An unmasked exception that suppresses the result ends the block past
   the instruction, with the destination and the stack left alone and the
   FPU pointers recorded (codegen_fpu_record_pointers, ahead of it); an
   unmasked precision exception alone stores the rounded result and the
   block goes on with ES set. A memory operand goes in the permanent
   IREG_x87_operand. */
#define FDIV_REGS(d, n, q) ((d) | ((n) << 3) | ((q) << 6))
#define FDIV_MEM_NUM       0x200
#define FDIV_MEM_DEN       0x400
#define FDIV_KIND(k)       ((k) << 11)
#define FDIV_PC24          0x2000
#define FDIV_POP           0x20000
#define FDIV_PC64          0x40000
#define FDIV_COLD_POP      0x80000

/* The kind of a memory operand: a single (with its segment register, ES CS
   SS DS FS GS from bit 14, for x87_dyn_fdiv_denormal, which reads a single
   that loaded as a NaN again for its own bits) or a double */
static uint32_t
fdiv_kind(char size, const x86seg *seg)
{
    if (size != 's')
        return FDIV_KIND(2);
    if (seg == &cpu_state.seg_es)
        return FDIV_KIND(1) | (0 << 14);
    if (seg == &cpu_state.seg_cs)
        return FDIV_KIND(1) | (1 << 14);
    if (seg == &cpu_state.seg_ss)
        return FDIV_KIND(1) | (2 << 14);
    if (seg == &cpu_state.seg_fs)
        return FDIV_KIND(1) | (4 << 14);
    if (seg == &cpu_state.seg_gs)
        return FDIV_KIND(1) | (5 << 14);
    return FDIV_KIND(1) | (3 << 14);
}

static void
fdiv_call(ir_data_t *ir, uint32_t next_pc, uint32_t imm)
{
    codegen_accumulate_flush(ir);
    uop_MOV_IMM(ir, IREG_pc, next_pc);
    /* The instruction's pointers whatever the divide does: the call can
       end the block */
    codegen_fpu_record_pointers(ir);
    if (cpu_state.npxc & 0xc00) {
        uop_CALL_INSTRUCTION_FUNC(ir, x87_dyn_fdiv_rc, imm);
        codegen_fpu_es_check   = 1;
        codegen_fpu_tag_valid  = 0;
        codegen_fpu_tag_empty  = 0;
        codegen_fpu_tag_no_i64 = 0;
        return;
    }
    uop_CALL_INSTRUCTION_FUNC(ir, x87_dyn_fdiv, imm);
    /* ES may be set now with the block going on: the next waiting
       instruction checks for it before it runs */
    codegen_fpu_es_check = 1;
    /* The divide tags its destination valid with the run-time TOP, which a
       block compiled on a visit that took a stack fault can disagree with:
       the slot it writes may be any, so no tag is known empty after it, and
       the destination's is not known valid, on either arm of the join (this
       call comes after the fast arm's tag write) */
    codegen_fpu_tag_valid  &= ~(1 << ((cpu_state.TOP + (imm & 7)) & 7));
    codegen_fpu_tag_empty   = 0;
    codegen_fpu_tag_no_i64 &= ~(1 << ((cpu_state.TOP + (imm & 7)) & 7));
}

/* The fast path of fdiv_divide rounds to nearest: a block compiled under
   that holds to it. Under a directed RC the divide is a call, which reads
   the control word when it runs, pops and never ends the block
   (x87_dyn_fdiv_rc). */
static void
fdiv_rc(ir_data_t *ir)
{
    if (!(cpu_state.npxc & 0xc00))
        codegen_fpu_rc_nearest(ir);
}

#if defined __amd64__ || defined _M_X64
/* Cold non-rejoining fallback for FDIV: invokes x87_dyn_fdiv (which also pops
   when FDIV_COLD_POP is set) and leaves the block at next_pc, preserving the
   hot path's compile-time tag & ES tracking. */
static void
fdiv_cold_call(ir_data_t *ir, uint32_t next_pc, uint32_t imm)
{
    const uint8_t  saved_valid  = codegen_fpu_tag_valid;
    const uint8_t  saved_empty  = codegen_fpu_tag_empty;
    const uint8_t  saved_no_i64 = codegen_fpu_tag_no_i64;
    const int      saved_es     = codegen_fpu_es_check;
    const uint32_t call_imm     = (imm & ~FDIV_POP) | ((imm & FDIV_POP) ? FDIV_COLD_POP : 0);

    uop_MOV_IMM(ir, IREG_pc, next_pc);
    codegen_fpu_record_pointers(ir);
    uop_CALL_INSTRUCTION_FUNC(ir, x87_dyn_fdiv, call_imm);
    if (cpu_debug_regs_486)
        uop_CALL_FUNC(ir, dynarec_rf_after_op);
    uop_JMP(ir, codegen_exit_rout);
    codegen_exit_stamp(ir, 1);

    codegen_fpu_tag_valid  = saved_valid;
    codegen_fpu_tag_empty  = saved_empty;
    codegen_fpu_tag_no_i64 = saved_no_i64;
    codegen_fpu_es_check   = saved_es;
}
#endif

/* The pop after a divide, whose ST(0) operand no guard kept from being an
   extended denormal (the call takes one): tagged empty, it keeps
   TAG_DENORMAL with its value (80387 PRM 1987, 4.3.3; x87.h) */
static void
fdiv_pop(codeblock_t *block, ir_data_t *ir)
{
    if (cpu_state.npxc & 0xc00)
        return; /* x87_dyn_fdiv_rc has */
    uop_MOV(ir, IREG_temp0_B, IREG_tag(0));
    uop_AND_IMM(ir, IREG_temp0_B, IREG_temp0_B, TAG_DENORMAL);
    uop_MOV(ir, IREG_tag(0), IREG_temp0_B);
    if (block->flags & CODEBLOCK_STATIC_TOP)
        uop_MOV_IMM(ir, IREG_FPU_TOP, cpu_state.TOP + 1);
    else
        uop_ADD_IMM(ir, IREG_FPU_TOP, IREG_FPU_TOP, 1);
}

/* The divide itself. On x86-64 and arm64 the common case runs in the block, as
   x87_divide_fast finishes it: both operands loaded, the precision 24 bits
   (the block's class), 53 bits, or (on x86-64 with SSE4.1) 64 bits, the host
   quotient inside the window and not a power of two, its PE and C1 formed from
   the exact remainder and PE masked; the status word and the tag are set as
   x87_dyn_fdiv sets them, and each path records the FPU pointers itself. */
static void
fdiv_divide(codeblock_t *block, ir_data_t *ir, uint32_t next_pc, uint32_t imm)
{
#if defined __amd64__ || defined _M_X64
    const uint32_t pc_bits  = cpu_state.npxc & 0x300;
    uint32_t       pc_flag;

    if (cpu_state.npxc & 0xc00) {
        fdiv_call(ir, next_pc, imm);
        return;
    }

    if (pc_bits == 0x000)
        pc_flag = FDIV_PC24;
    else if (pc_bits == 0x200)
        pc_flag = 0;
    else if ((pc_bits == 0x300) && codegen_x86_64_has_sse41)
        pc_flag = FDIV_PC64;
    else {
        fdiv_call(ir, next_pc, imm & ~FDIV_POP);
        if (imm & FDIV_POP)
            fdiv_pop(block, ir);
        return;
    }

    const int dest     = imm & 7;
    const int num_idx  = (imm >> 3) & 7;
    const int den_idx  = (imm >> 6) & 7;
    const int num_slot = (cpu_state.TOP + num_idx) & 7;
    const int den_slot = (cpu_state.TOP + den_idx) & 7;
    const int num      = (imm & FDIV_MEM_NUM) ? IREG_x87_operand : IREG_ST(num_idx);
    const int den      = (imm & FDIV_MEM_DEN) ? IREG_x87_operand : IREG_ST(den_idx);
    const int chk_num  = !(imm & FDIV_MEM_NUM) && !(codegen_fpu_tag_valid & (1 << num_slot));
    const int chk_den  = !(imm & FDIV_MEM_DEN) && !(codegen_fpu_tag_valid & (1 << den_slot)) && (!chk_num || (num_idx != den_idx));

    codegen_accumulate_flush(ir);
    if (chk_num || chk_den) {
        int have = 0;
        if (chk_num) {
            uop_MOVZX(ir, IREG_temp2, IREG_tag_B(num_idx));
            uop_XOR_IMM(ir, IREG_temp2, IREG_temp2, TAG_VALID);
            have = 1;
        }
        if (chk_den) {
            uop_MOVZX(ir, have ? IREG_temp1 : IREG_temp2, IREG_tag_B(den_idx));
            uop_XOR_IMM(ir, have ? IREG_temp1 : IREG_temp2, have ? IREG_temp1 : IREG_temp2, TAG_VALID);
            if (have)
                uop_OR(ir, IREG_temp2, IREG_temp2, IREG_temp1);
        }
        uop_AND_IMM(ir, IREG_temp2, IREG_temp2, TAG_VALID | TAG_DENORMAL);
        const int jump_tags = uop_CMP_IMM_JZ_DEST_COLD(ir, IREG_temp2, 0);
        fdiv_cold_call(ir, next_pc, imm);
        uop_set_jump_dest(ir, jump_tags);
    }
    if (!(imm & FDIV_MEM_NUM)) {
        codegen_fpu_tag_valid |= 1 << num_slot;
        codegen_fpu_tag_empty &= ~(1 << num_slot);
    }
    if (!(imm & FDIV_MEM_DEN)) {
        codegen_fpu_tag_valid |= 1 << den_slot;
        codegen_fpu_tag_empty &= ~(1 << den_slot);
    }

    uop_FDIV(ir, IREG_temp0_D, num, den);
    const int jump_ok = uop_FDIV_FLAGS_JOK_DEST_COLD(ir, IREG_temp1, IREG_temp0_D, num, den, (imm & ~FDIV_POP) | pc_flag);
    fdiv_cold_call(ir, next_pc, imm);
    uop_set_jump_dest(ir, jump_ok);

    uop_FROUND_PC(ir, IREG_temp0_D);
    uop_MOV(ir, IREG_ST(dest), IREG_temp0_D);
    uop_AND_IMM(ir, IREG_NPXS, IREG_NPXS, ~FPU_SW_C1);
    uop_OR(ir, IREG_NPXS, IREG_NPXS, IREG_temp1_W);
    uop_MOV_IMM(ir, IREG_tag(dest), TAG_VALID);
    codegen_fpu_tag_valid |= 1 << ((cpu_state.TOP + dest) & 7);
    codegen_fpu_tag_empty &= ~(1 << ((cpu_state.TOP + dest) & 7));
    codegen_fpu_record_pointers(ir);
    if (imm & FDIV_POP)
        fpu_POP(block, ir);
#elif defined __aarch64__ || defined _M_ARM64
    const int dest       = imm & 7;
    const int num        = (imm & FDIV_MEM_NUM) ? IREG_x87_operand : IREG_ST((imm >> 3) & 7);
    const int den        = (imm & FDIV_MEM_DEN) ? IREG_x87_operand : IREG_ST((imm >> 6) & 7);
    int       jump_pc    = -1;
    int       jump_num   = -1;
    int       jump_den   = -1;
    int       jump_slow;
    int       jump_flags;
    int       jump_end;

    if (cpu_state.npxc & 0xc00) {
        fdiv_call(ir, next_pc, imm);
        return;
    }
    codegen_accumulate_flush(ir);
    if (cpu_state.npxc & 0x300) {
        uop_MOVZX(ir, IREG_temp2, IREG_NPXC);
        uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 0x300);
        jump_pc = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, 0x200);
    }
    /* An empty register or an extended denormal (TAG_DENORMAL, DE) goes to
       the call */
    if (!(imm & FDIV_MEM_NUM)) {
        uop_MOVZX(ir, IREG_temp2, IREG_tag_B((imm >> 3) & 7));
        uop_AND_IMM(ir, IREG_temp2, IREG_temp2, TAG_VALID | TAG_DENORMAL);
        jump_num = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, TAG_VALID);
    }
    if (!(imm & FDIV_MEM_DEN)) {
        uop_MOVZX(ir, IREG_temp2, IREG_tag_B((imm >> 6) & 7));
        uop_AND_IMM(ir, IREG_temp2, IREG_temp2, TAG_VALID | TAG_DENORMAL);
        jump_den = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, TAG_VALID);
    }
    uop_FDIV(ir, IREG_temp0_D, num, den);
    jump_slow  = uop_FDIV_JSLOW_DEST(ir, num, den, IREG_temp0_D, imm & ~FDIV_POP);
    jump_flags = uop_FDIV_FLAGS_JSLOW_DEST(ir, IREG_temp1, IREG_temp0_D, num, den, (imm & ~FDIV_POP) | ((cpu_state.npxc & 0x300) ? 0 : FDIV_PC24));
    uop_FROUND_PC(ir, IREG_temp0_D);
    uop_MOV(ir, IREG_ST(dest), IREG_temp0_D);
    uop_AND_IMM(ir, IREG_NPXS, IREG_NPXS, ~FPU_SW_C1);
    uop_OR(ir, IREG_NPXS, IREG_NPXS, IREG_temp1_W);
    uop_MOV_IMM(ir, IREG_tag(dest), TAG_VALID);
    codegen_fpu_record_pointers(ir);
    jump_end = uop_JMP_DEST(ir);

    if (jump_pc != -1)
        uop_set_jump_dest(ir, jump_pc);
    if (jump_num != -1)
        uop_set_jump_dest(ir, jump_num);
    if (jump_den != -1)
        uop_set_jump_dest(ir, jump_den);
    uop_set_jump_dest(ir, jump_slow);
    uop_set_jump_dest(ir, jump_flags);
    fdiv_call(ir, next_pc, imm & ~FDIV_POP);
    uop_set_jump_dest(ir, jump_end);
    if (imm & FDIV_POP)
        fdiv_pop(block, ir);
#else
    fdiv_call(ir, next_pc, imm & ~FDIV_POP);
    if (imm & FDIV_POP)
        fdiv_pop(block, ir);
#endif
}

uint32_t
ropFADD(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int src_reg = fetchdat & 7;

    if (!codegen_fpu_rc_any(ir))
        return 0;
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(src_reg));
    uop_FADD(ir, IREG_ST(0), IREG_ST(0), IREG_ST(src_reg));
    uop_FROUND_PC(ir, IREG_ST(0));
    uop_MOV_IMM(ir, IREG_tag(0), TAG_VALID);

    return op_pc;
}
uint32_t
ropFADDr(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int dest_reg = fetchdat & 7;

    if (!codegen_fpu_rc_any(ir))
        return 0;
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(dest_reg));
    uop_FADD(ir, IREG_ST(dest_reg), IREG_ST(dest_reg), IREG_ST(0));
    uop_FROUND_PC(ir, IREG_ST(dest_reg));
    uop_MOV_IMM(ir, IREG_tag(dest_reg), TAG_VALID);

    return op_pc;
}
uint32_t
ropFADDP(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int dest_reg = fetchdat & 7;

    if (!codegen_fpu_rc_any(ir))
        return 0;
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(dest_reg));
    uop_FADD(ir, IREG_ST(dest_reg), IREG_ST(dest_reg), IREG_ST(0));
    uop_FROUND_PC(ir, IREG_ST(dest_reg));
    uop_MOV_IMM(ir, IREG_tag(dest_reg), TAG_VALID);
    fpu_POP(block, ir);

    return op_pc;
}

uint32_t
ropFCOM(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int src_reg = fetchdat & 7;

    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(src_reg));
    uop_FCOM_X87(ir, IREG_temp0_W, IREG_ST(0), IREG_ST(src_reg));
    uop_AND_IMM(ir, IREG_NPXS, IREG_NPXS, ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3));
    uop_OR(ir, IREG_NPXS, IREG_NPXS, IREG_temp0_W);

    return op_pc;
}
uint32_t
ropFCOMP(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int src_reg = fetchdat & 7;

    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(src_reg));
    uop_FCOM_X87(ir, IREG_temp0_W, IREG_ST(0), IREG_ST(src_reg));
    uop_AND_IMM(ir, IREG_NPXS, IREG_NPXS, ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3));
    uop_OR(ir, IREG_NPXS, IREG_NPXS, IREG_temp0_W);
    fpu_POP(block, ir);

    return op_pc;
}
uint32_t
ropFCOMPP(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    /* The interpreter's FCOMPP reports -0 less than +0 on a 287XL or later
       (its 80387 detection case); the fpu type is fixed for the machine. */
#ifndef CODEGEN_BACKEND_HAS_FCOM_SIGNED_ZERO
    if (fpu_type >= FPU_287XL)
        return 0;
#endif
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(1));
#if defined(CODEGEN_BACKEND_HAS_FCOM_CHKCOP)
    uop_FCOM_CHKCOP(ir, IREG_temp0_W, IREG_ST(0), IREG_ST(1), fpu_type >= FPU_287XL);
#else
#ifdef CODEGEN_BACKEND_HAS_FCOM_SIGNED_ZERO
    if (fpu_type >= FPU_287XL)
        uop_FCOM_SIGNED_ZERO(ir, IREG_temp0_W, IREG_ST(0), IREG_ST(1));
    else
#endif
        uop_FCOM(ir, IREG_temp0_W, IREG_ST(0), IREG_ST(1));
#endif
    uop_AND_IMM(ir, IREG_NPXS, IREG_NPXS, ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3));
    uop_OR(ir, IREG_NPXS, IREG_NPXS, IREG_temp0_W);
    fpu_POP2(block, ir);

    return op_pc;
}

uint32_t
ropFDIV(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    int src_reg = fetchdat & 7;

    fdiv_rc(ir);
    uop_FP_ENTER(ir);
    fdiv_divide(block, ir, op_pc, FDIV_REGS(0, 0, src_reg));

    return op_pc;
}
uint32_t
ropFDIVR(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    int src_reg = fetchdat & 7;

    fdiv_rc(ir);
    uop_FP_ENTER(ir);
    fdiv_divide(block, ir, op_pc, FDIV_REGS(0, src_reg, 0));

    return op_pc;
}
uint32_t
ropFDIVr(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    int dest_reg = fetchdat & 7;

    fdiv_rc(ir);
    uop_FP_ENTER(ir);
    fdiv_divide(block, ir, op_pc, FDIV_REGS(dest_reg, dest_reg, 0));

    return op_pc;
}
uint32_t
ropFDIVRr(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    int dest_reg = fetchdat & 7;

    fdiv_rc(ir);
    uop_FP_ENTER(ir);
    fdiv_divide(block, ir, op_pc, FDIV_REGS(dest_reg, 0, dest_reg));

    return op_pc;
}
uint32_t
ropFDIVP(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    int dest_reg = fetchdat & 7;

    fdiv_rc(ir);
    uop_FP_ENTER(ir);
    fdiv_divide(block, ir, op_pc, FDIV_POP | FDIV_REGS(dest_reg, dest_reg, 0));

    return op_pc;
}
uint32_t
ropFDIVRP(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    int dest_reg = fetchdat & 7;

    fdiv_rc(ir);
    uop_FP_ENTER(ir);
    fdiv_divide(block, ir, op_pc, FDIV_POP | FDIV_REGS(dest_reg, 0, dest_reg));

    return op_pc;
}

uint32_t
ropFMUL(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int src_reg = fetchdat & 7;

    if (!codegen_fpu_rc_any(ir))
        return 0;
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(src_reg));
    uop_FMUL(ir, IREG_ST(0), IREG_ST(0), IREG_ST(src_reg));
    uop_FROUND_PC(ir, IREG_ST(0));
    uop_MOV_IMM(ir, IREG_tag(0), TAG_VALID);

    return op_pc;
}
uint32_t
ropFMULr(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int dest_reg = fetchdat & 7;

    if (!codegen_fpu_rc_any(ir))
        return 0;
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(dest_reg));
    uop_FMUL(ir, IREG_ST(dest_reg), IREG_ST(0), IREG_ST(dest_reg));
    uop_FROUND_PC(ir, IREG_ST(dest_reg));
    uop_MOV_IMM(ir, IREG_tag(dest_reg), TAG_VALID);

    return op_pc;
}
uint32_t
ropFMULP(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int dest_reg = fetchdat & 7;

    if (!codegen_fpu_rc_any(ir))
        return 0;
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(dest_reg));
    uop_FMUL(ir, IREG_ST(dest_reg), IREG_ST(0), IREG_ST(dest_reg));
    uop_FROUND_PC(ir, IREG_ST(dest_reg));
    uop_MOV_IMM(ir, IREG_tag(dest_reg), TAG_VALID);
    fpu_POP(block, ir);

    return op_pc;
}

uint32_t
ropFSUB(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int src_reg = fetchdat & 7;

    if (!codegen_fpu_rc_any(ir))
        return 0;
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(src_reg));
    uop_FSUB(ir, IREG_ST(0), IREG_ST(0), IREG_ST(src_reg));
    uop_FROUND_PC(ir, IREG_ST(0));
    uop_MOV_IMM(ir, IREG_tag(0), TAG_VALID);

    return op_pc;
}
uint32_t
ropFSUBR(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int src_reg = fetchdat & 7;

    if (!codegen_fpu_rc_any(ir))
        return 0;
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(src_reg));
    uop_FSUB(ir, IREG_ST(0), IREG_ST(src_reg), IREG_ST(0));
    uop_FROUND_PC(ir, IREG_ST(0));
    uop_MOV_IMM(ir, IREG_tag(0), TAG_VALID);

    return op_pc;
}
uint32_t
ropFSUBr(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int dest_reg = fetchdat & 7;

    if (!codegen_fpu_rc_any(ir))
        return 0;
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(dest_reg));
    uop_FSUB(ir, IREG_ST(dest_reg), IREG_ST(dest_reg), IREG_ST(0));
    uop_FROUND_PC(ir, IREG_ST(dest_reg));
    uop_MOV_IMM(ir, IREG_tag(dest_reg), TAG_VALID);

    return op_pc;
}
uint32_t
ropFSUBRr(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int dest_reg = fetchdat & 7;

    if (!codegen_fpu_rc_any(ir))
        return 0;
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(dest_reg));
    uop_FSUB(ir, IREG_ST(dest_reg), IREG_ST(0), IREG_ST(dest_reg));
    uop_FROUND_PC(ir, IREG_ST(dest_reg));
    uop_MOV_IMM(ir, IREG_tag(dest_reg), TAG_VALID);

    return op_pc;
}
uint32_t
ropFSUBP(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int dest_reg = fetchdat & 7;

    if (!codegen_fpu_rc_any(ir))
        return 0;
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(dest_reg));
    uop_FSUB(ir, IREG_ST(dest_reg), IREG_ST(dest_reg), IREG_ST(0));
    uop_FROUND_PC(ir, IREG_ST(dest_reg));
    uop_MOV_IMM(ir, IREG_tag(dest_reg), TAG_VALID);
    fpu_POP(block, ir);

    return op_pc;
}
uint32_t
ropFSUBRP(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int dest_reg = fetchdat & 7;

    if (!codegen_fpu_rc_any(ir))
        return 0;
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(dest_reg));
    uop_FSUB(ir, IREG_ST(dest_reg), IREG_ST(0), IREG_ST(dest_reg));
    uop_FROUND_PC(ir, IREG_ST(dest_reg));
    uop_MOV_IMM(ir, IREG_tag(dest_reg), TAG_VALID);
    fpu_POP(block, ir);

    return op_pc;
}

uint32_t
ropFUCOM(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int src_reg = fetchdat & 7;

    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(src_reg));
    uop_FCOM(ir, IREG_temp0_W, IREG_ST(0), IREG_ST(src_reg));
    uop_AND_IMM(ir, IREG_NPXS, IREG_NPXS, ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3));
    uop_OR(ir, IREG_NPXS, IREG_NPXS, IREG_temp0_W);

    return op_pc;
}
uint32_t
ropFUCOMP(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int src_reg = fetchdat & 7;

    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(src_reg));
    uop_FCOM(ir, IREG_temp0_W, IREG_ST(0), IREG_ST(src_reg));
    uop_AND_IMM(ir, IREG_NPXS, IREG_NPXS, ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3));
    uop_OR(ir, IREG_NPXS, IREG_NPXS, IREG_temp0_W);
    fpu_POP(block, ir);

    return op_pc;
}
uint32_t
ropFUCOMPP(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(1));
    uop_FCOM(ir, IREG_temp0_W, IREG_ST(0), IREG_ST(1));
    uop_AND_IMM(ir, IREG_NPXS, IREG_NPXS, ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3));
    uop_OR(ir, IREG_NPXS, IREG_NPXS, IREG_temp0_W);
    fpu_POP2(block, ir);

    return op_pc;
}

static uint32_t
fcomi_common(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int ordered, int pop)
{
    int src_reg = fetchdat & 7;

    if (fpu_softfloat)
        return 0;

    uop_FP_ENTER(ir);
    call_flags_rebuild(ir, jit_flags_rebuild);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(src_reg));
    if (ordered)
        uop_FCOM_X87(ir, IREG_temp0_W, IREG_ST(0), IREG_ST(src_reg));
    else
        uop_FCOM(ir, IREG_temp0_W, IREG_ST(0), IREG_ST(src_reg));
    /*C3 (bit 14), C2 (bit 10), C0 (bit 8) shift right by 8 directly into
      EFLAGS ZF (bit 6), PF (bit 2), CF (bit 0); OF/SF/AF are cleared.*/
    uop_SHR_IMM(ir, IREG_temp0_W, IREG_temp0_W, 8);
    uop_AND_IMM(ir, IREG_flags, IREG_flags, (uint16_t) ~(V_FLAG | N_FLAG | A_FLAG | Z_FLAG | P_FLAG | C_FLAG));
    uop_OR(ir, IREG_flags, IREG_flags, IREG_temp0_W);
    codegen_flags_changed = 0;
    if (pop)
        fpu_POP(block, ir);

    return op_pc;
}

uint32_t
ropFCOMI(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return fcomi_common(block, ir, fetchdat, op_32, op_pc, 1, 0);
}
uint32_t
ropFUCOMI(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return fcomi_common(block, ir, fetchdat, op_32, op_pc, 0, 0);
}
uint32_t
ropFCOMIP(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return fcomi_common(block, ir, fetchdat, op_32, op_pc, 1, 1);
}
uint32_t
ropFUCOMIP(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return fcomi_common(block, ir, fetchdat, op_32, op_pc, 0, 1);
}

/* FADD and FIADD of memory: ST(0) = ST(0) + IREG_temp0_D in the control
   word's RC and precision. UOP_FADD_RC_S takes the directed RC as it is when
   it runs. A directed RC at the other precisions, or after a control word
   loaded in the block, is left to the interpreter. */
static int
fadd_mem_compiles(ir_data_t *ir)
{
#ifdef CODEGEN_BACKEND_HAS_FADD_RC_S
    if ((cpu_state.npxc & 0xc00) && !(cpu_state.npxc & 0x300))
        return !codegen_fpu_class_dirty;
#endif
    return codegen_fpu_rc_nearest(ir);
}
static void
fadd_mem(ir_data_t *ir)
{
#ifdef CODEGEN_BACKEND_HAS_FADD_RC_S
    if (cpu_state.npxc & 0xc00) {
        uop_FADD_RC_S(ir, IREG_ST(0), IREG_ST(0), IREG_temp0_D);
        return;
    }
#endif
    uop_FADD(ir, IREG_ST(0), IREG_ST(0), IREG_temp0_D);
    uop_FROUND_PC(ir, IREG_ST(0));
}

#define ropF_arith_mem(name, load_uop, size)                                                   \
    uint32_t ropFADD##name(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode),          \
                           uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)                  \
    {                                                                                          \
        x86seg *target_seg;                                                                    \
                                                                                               \
        if (!fadd_mem_compiles(ir))                                                            \
            return 0;                                                                          \
        uop_FP_ENTER(ir);                                                                      \
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                          \
        op_pc--;                                                                               \
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0); \
        codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc, target_seg, FPU_GUARD_ST(0));      \
        codegen_check_seg_read(block, ir, target_seg);                                         \
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size) - 1);                      \
        load_uop(ir, IREG_temp0_D, ireg_seg_base(target_seg), IREG_eaaddr);                    \
        fadd_mem(ir);                                                                          \
        uop_MOV_IMM(ir, IREG_tag(0), TAG_VALID);                                               \
                                                                                               \
        return op_pc + 1;                                                                      \
    }                                                                                          \
    uint32_t ropFCOM##name(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode),          \
                           uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)                  \
    {                                                                                          \
        x86seg *target_seg;                                                                    \
                                                                                               \
        uop_FP_ENTER(ir);                                                                      \
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                          \
        op_pc--;                                                                               \
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0); \
        codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc, target_seg, FPU_GUARD_ST(0));      \
        codegen_check_seg_read(block, ir, target_seg);                                         \
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size) - 1);                      \
        load_uop(ir, IREG_temp0_D, ireg_seg_base(target_seg), IREG_eaaddr);                    \
        if ((size) == 8)                                                                       \
            uop_FCOM_X87(ir, IREG_temp1_W, IREG_ST(0), IREG_temp0_D);                          \
        else                                                                                   \
            uop_FCOM(ir, IREG_temp1_W, IREG_ST(0), IREG_temp0_D);                              \
        uop_AND_IMM(ir, IREG_NPXS, IREG_NPXS, ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3));           \
        uop_OR(ir, IREG_NPXS, IREG_NPXS, IREG_temp1_W);                                        \
                                                                                               \
        return op_pc + 1;                                                                      \
    }                                                                                          \
    uint32_t ropFCOMP##name(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode),         \
                            uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)                 \
    {                                                                                          \
        x86seg *target_seg;                                                                    \
                                                                                               \
        uop_FP_ENTER(ir);                                                                      \
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                          \
        op_pc--;                                                                               \
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0); \
        codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc, target_seg, FPU_GUARD_ST(0));      \
        codegen_check_seg_read(block, ir, target_seg);                                         \
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size) - 1);                      \
        load_uop(ir, IREG_temp0_D, ireg_seg_base(target_seg), IREG_eaaddr);                    \
        if ((size) == 8)                                                                       \
            uop_FCOM_X87(ir, IREG_temp1_W, IREG_ST(0), IREG_temp0_D);                          \
        else                                                                                   \
            uop_FCOM(ir, IREG_temp1_W, IREG_ST(0), IREG_temp0_D);                              \
        uop_AND_IMM(ir, IREG_NPXS, IREG_NPXS, ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3));           \
        uop_OR(ir, IREG_NPXS, IREG_NPXS, IREG_temp1_W);                                        \
        fpu_POP(block, ir);                                                                    \
                                                                                               \
        return op_pc + 1;                                                                      \
    }                                                                                          \
    uint32_t ropFDIV##name(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode),          \
                           uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)                  \
    {                                                                                          \
        x86seg *target_seg;                                                                    \
                                                                                               \
        fdiv_rc(ir);                                                                           \
        uop_FP_ENTER(ir);                                                                      \
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                          \
        op_pc--;                                                                               \
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0); \
        codegen_check_seg_read(block, ir, target_seg);                                         \
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size) - 1);                      \
        load_uop(ir, IREG_temp0_D, ireg_seg_base(target_seg), IREG_eaaddr);                    \
        uop_MOV(ir, IREG_x87_operand, IREG_temp0_D);                                           \
        fdiv_divide(block, ir, op_pc + 1, FDIV_MEM_DEN | fdiv_kind(#name[0], target_seg));     \
                                                                                               \
        return op_pc + 1;                                                                      \
    }                                                                                          \
    uint32_t ropFDIVR##name(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode),         \
                            uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)                 \
    {                                                                                          \
        x86seg *target_seg;                                                                    \
                                                                                               \
        fdiv_rc(ir);                                                                           \
        uop_FP_ENTER(ir);                                                                      \
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                          \
        op_pc--;                                                                               \
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0); \
        codegen_check_seg_read(block, ir, target_seg);                                         \
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size) - 1);                      \
        load_uop(ir, IREG_temp0_D, ireg_seg_base(target_seg), IREG_eaaddr);                    \
        uop_MOV(ir, IREG_x87_operand, IREG_temp0_D);                                           \
        fdiv_divide(block, ir, op_pc + 1, FDIV_MEM_NUM | fdiv_kind(#name[0], target_seg));     \
                                                                                               \
        return op_pc + 1;                                                                      \
    }                                                                                          \
    uint32_t ropFMUL##name(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode),          \
                           uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)                  \
    {                                                                                          \
        x86seg *target_seg;                                                                    \
                                                                                               \
        if (!codegen_fpu_rc_any(ir))                                                           \
            return 0;                                                                          \
        uop_FP_ENTER(ir);                                                                      \
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                          \
        op_pc--;                                                                               \
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0); \
        codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc, target_seg, FPU_GUARD_ST(0));      \
        codegen_check_seg_read(block, ir, target_seg);                                         \
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size) - 1);                      \
        load_uop(ir, IREG_temp0_D, ireg_seg_base(target_seg), IREG_eaaddr);                    \
        uop_FMUL(ir, IREG_ST(0), IREG_ST(0), IREG_temp0_D);                                    \
        uop_FROUND_PC(ir, IREG_ST(0));                                                         \
        uop_MOV_IMM(ir, IREG_tag(0), TAG_VALID);                                               \
                                                                                               \
        return op_pc + 1;                                                                      \
    }                                                                                          \
    uint32_t ropFSUB##name(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode),          \
                           uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)                  \
    {                                                                                          \
        x86seg *target_seg;                                                                    \
                                                                                               \
        if (!codegen_fpu_rc_any(ir))                                                           \
            return 0;                                                                          \
        uop_FP_ENTER(ir);                                                                      \
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                          \
        op_pc--;                                                                               \
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0); \
        codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc, target_seg, FPU_GUARD_ST(0));      \
        codegen_check_seg_read(block, ir, target_seg);                                         \
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size) - 1);                      \
        load_uop(ir, IREG_temp0_D, ireg_seg_base(target_seg), IREG_eaaddr);                    \
        uop_FSUB(ir, IREG_ST(0), IREG_ST(0), IREG_temp0_D);                                    \
        uop_FROUND_PC(ir, IREG_ST(0));                                                         \
        uop_MOV_IMM(ir, IREG_tag(0), TAG_VALID);                                               \
                                                                                               \
        return op_pc + 1;                                                                      \
    }                                                                                          \
    uint32_t ropFSUBR##name(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode),         \
                            uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)                 \
    {                                                                                          \
        x86seg *target_seg;                                                                    \
                                                                                               \
        if (!codegen_fpu_rc_any(ir))                                                           \
            return 0;                                                                          \
        uop_FP_ENTER(ir);                                                                      \
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                          \
        op_pc--;                                                                               \
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0); \
        codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc, target_seg, FPU_GUARD_ST(0));      \
        codegen_check_seg_read(block, ir, target_seg);                                         \
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size) - 1);                      \
        load_uop(ir, IREG_temp0_D, ireg_seg_base(target_seg), IREG_eaaddr);                    \
        uop_FSUB(ir, IREG_ST(0), IREG_temp0_D, IREG_ST(0));                                    \
        uop_FROUND_PC(ir, IREG_ST(0));                                                         \
        uop_MOV_IMM(ir, IREG_tag(0), TAG_VALID);                                               \
                                                                                               \
        return op_pc + 1;                                                                      \
    }

// clang-format off
ropF_arith_mem(s, uop_MEM_LOAD_SINGLE, 4)
ropF_arith_mem(d, uop_MEM_LOAD_DOUBLE, 8)
// clang-format on

#define ropFI_arith_mem(name, temp_reg, size)                                                  \
    uint32_t ropFIADD##name(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode),         \
                            uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)                 \
    {                                                                                          \
        x86seg *target_seg;                                                                    \
                                                                                               \
        if (!fadd_mem_compiles(ir))                                                            \
            return 0;                                                                          \
        uop_FP_ENTER(ir);                                                                      \
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                          \
        op_pc--;                                                                               \
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0); \
        codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc, target_seg, FPU_GUARD_ST(0));      \
        codegen_check_seg_read(block, ir, target_seg);                                         \
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size) - 1);                      \
        uop_MEM_LOAD_REG(ir, temp_reg, ireg_seg_base(target_seg), IREG_eaaddr);                \
        uop_MOV_DOUBLE_INT(ir, IREG_temp0_D, temp_reg);                                        \
        fadd_mem(ir);                                                                          \
        uop_MOV_IMM(ir, IREG_tag(0), TAG_VALID);                                               \
                                                                                               \
        return op_pc + 1;                                                                      \
    }                                                                                          \
    uint32_t ropFICOM##name(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode),         \
                            uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)                 \
    {                                                                                          \
        x86seg *target_seg;                                                                    \
                                                                                               \
        uop_FP_ENTER(ir);                                                                      \
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                          \
        op_pc--;                                                                               \
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0); \
        codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc, target_seg, FPU_GUARD_ST(0));      \
        codegen_check_seg_read(block, ir, target_seg);                                         \
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size) - 1);                      \
        uop_MEM_LOAD_REG(ir, temp_reg, ireg_seg_base(target_seg), IREG_eaaddr);                \
        uop_MOV_DOUBLE_INT(ir, IREG_temp0_D, temp_reg);                                        \
        uop_FCOM(ir, IREG_temp1_W, IREG_ST(0), IREG_temp0_D);                                  \
        uop_AND_IMM(ir, IREG_NPXS, IREG_NPXS, ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3));           \
        uop_OR(ir, IREG_NPXS, IREG_NPXS, IREG_temp1_W);                                        \
                                                                                               \
        return op_pc + 1;                                                                      \
    }                                                                                          \
    uint32_t ropFICOMP##name(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode),        \
                             uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)                \
    {                                                                                          \
        x86seg *target_seg;                                                                    \
                                                                                               \
        uop_FP_ENTER(ir);                                                                      \
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                          \
        op_pc--;                                                                               \
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0); \
        codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc, target_seg, FPU_GUARD_ST(0));      \
        codegen_check_seg_read(block, ir, target_seg);                                         \
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size) - 1);                      \
        uop_MEM_LOAD_REG(ir, temp_reg, ireg_seg_base(target_seg), IREG_eaaddr);                \
        uop_MOV_DOUBLE_INT(ir, IREG_temp0_D, temp_reg);                                        \
        uop_FCOM(ir, IREG_temp1_W, IREG_ST(0), IREG_temp0_D);                                  \
        uop_AND_IMM(ir, IREG_NPXS, IREG_NPXS, ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3));           \
        uop_OR(ir, IREG_NPXS, IREG_NPXS, IREG_temp1_W);                                        \
        fpu_POP(block, ir);                                                                    \
                                                                                               \
        return op_pc + 1;                                                                      \
    }                                                                                          \
    uint32_t ropFIDIV##name(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode),         \
                            uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)                 \
    {                                                                                          \
        x86seg *target_seg;                                                                    \
                                                                                               \
        fdiv_rc(ir);                                                                           \
        uop_FP_ENTER(ir);                                                                      \
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                          \
        op_pc--;                                                                               \
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0); \
        codegen_check_seg_read(block, ir, target_seg);                                         \
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size) - 1);                      \
        uop_MEM_LOAD_REG(ir, temp_reg, ireg_seg_base(target_seg), IREG_eaaddr);                \
        uop_MOV_DOUBLE_INT(ir, IREG_temp0_D, temp_reg);                                        \
        uop_MOV(ir, IREG_x87_operand, IREG_temp0_D);                                           \
        fdiv_call(ir, op_pc + 1, FDIV_MEM_DEN);                                                \
                                                                                               \
        return op_pc + 1;                                                                      \
    }                                                                                          \
    uint32_t ropFIDIVR##name(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode),        \
                             uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)                \
    {                                                                                          \
        x86seg *target_seg;                                                                    \
                                                                                               \
        fdiv_rc(ir);                                                                           \
        uop_FP_ENTER(ir);                                                                      \
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                          \
        op_pc--;                                                                               \
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0); \
        codegen_check_seg_read(block, ir, target_seg);                                         \
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size) - 1);                      \
        uop_MEM_LOAD_REG(ir, temp_reg, ireg_seg_base(target_seg), IREG_eaaddr);                \
        uop_MOV_DOUBLE_INT(ir, IREG_temp0_D, temp_reg);                                        \
        uop_MOV(ir, IREG_x87_operand, IREG_temp0_D);                                           \
        fdiv_call(ir, op_pc + 1, FDIV_MEM_NUM);                                                \
                                                                                               \
        return op_pc + 1;                                                                      \
    }                                                                                          \
    uint32_t ropFIMUL##name(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode),         \
                            uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)                 \
    {                                                                                          \
        x86seg *target_seg;                                                                    \
                                                                                               \
        if (!codegen_fpu_rc_any(ir))                                                           \
            return 0;                                                                          \
        uop_FP_ENTER(ir);                                                                      \
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                          \
        op_pc--;                                                                               \
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0); \
        codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc, target_seg, FPU_GUARD_ST(0));      \
        codegen_check_seg_read(block, ir, target_seg);                                         \
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size) - 1);                      \
        uop_MEM_LOAD_REG(ir, temp_reg, ireg_seg_base(target_seg), IREG_eaaddr);                \
        uop_MOV_DOUBLE_INT(ir, IREG_temp0_D, temp_reg);                                        \
        uop_FMUL(ir, IREG_ST(0), IREG_ST(0), IREG_temp0_D);                                    \
        uop_FROUND_PC(ir, IREG_ST(0));                                                         \
        uop_MOV_IMM(ir, IREG_tag(0), TAG_VALID);                                               \
                                                                                               \
        return op_pc + 1;                                                                      \
    }                                                                                          \
    uint32_t ropFISUB##name(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode),         \
                            uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)                 \
    {                                                                                          \
        x86seg *target_seg;                                                                    \
                                                                                               \
        if (!codegen_fpu_rc_any(ir))                                                           \
            return 0;                                                                          \
        uop_FP_ENTER(ir);                                                                      \
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                          \
        op_pc--;                                                                               \
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0); \
        codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc, target_seg, FPU_GUARD_ST(0));      \
        codegen_check_seg_read(block, ir, target_seg);                                         \
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size) - 1);                      \
        uop_MEM_LOAD_REG(ir, temp_reg, ireg_seg_base(target_seg), IREG_eaaddr);                \
        uop_MOV_DOUBLE_INT(ir, IREG_temp0_D, temp_reg);                                        \
        uop_FSUB(ir, IREG_ST(0), IREG_ST(0), IREG_temp0_D);                                    \
        uop_FROUND_PC(ir, IREG_ST(0));                                                         \
        uop_MOV_IMM(ir, IREG_tag(0), TAG_VALID);                                               \
                                                                                               \
        return op_pc + 1;                                                                      \
    }                                                                                          \
    uint32_t ropFISUBR##name(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode),        \
                             uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)                \
    {                                                                                          \
        x86seg *target_seg;                                                                    \
                                                                                               \
        if (!codegen_fpu_rc_any(ir))                                                           \
            return 0;                                                                          \
        uop_FP_ENTER(ir);                                                                      \
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                          \
        op_pc--;                                                                               \
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0); \
        codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc, target_seg, FPU_GUARD_ST(0));      \
        codegen_check_seg_read(block, ir, target_seg);                                         \
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size) - 1);                      \
        uop_MEM_LOAD_REG(ir, temp_reg, ireg_seg_base(target_seg), IREG_eaaddr);                \
        uop_MOV_DOUBLE_INT(ir, IREG_temp0_D, temp_reg);                                        \
        uop_FSUB(ir, IREG_ST(0), IREG_temp0_D, IREG_ST(0));                                    \
        uop_FROUND_PC(ir, IREG_ST(0));                                                         \
        uop_MOV_IMM(ir, IREG_tag(0), TAG_VALID);                                               \
                                                                                               \
        return op_pc + 1;                                                                      \
    }

// clang-format off
ropFI_arith_mem(l, IREG_temp0, 4)
ropFI_arith_mem(w, IREG_temp0_W, 2)
// clang-format on

uint32_t
ropFABS(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0));
    uop_FABS(ir, IREG_ST(0), IREG_ST(0));
    uop_MOV_IMM(ir, IREG_tag(0), TAG_VALID);

    return op_pc;
}

uint32_t
ropFCHS(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0));
    uop_FCHS(ir, IREG_ST(0), IREG_ST(0));
    uop_MOV_IMM(ir, IREG_tag(0), TAG_VALID);

    return op_pc;
}
uint32_t
ropFSQRT(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    if (!codegen_fpu_rc_any(ir))
        return 0;
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0));
    uop_FSQRT(ir, IREG_ST(0), IREG_ST(0));
    uop_FROUND_PC(ir, IREG_ST(0));
    uop_MOV_IMM(ir, IREG_tag(0), TAG_VALID);

    return op_pc;
}
uint32_t
ropFTST(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int jump_uop;

    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0));
    uop_FTST(ir, IREG_temp0_W, IREG_ST(0));
    /* Unordered, a NaN: the invalid operation the interpreter raises with it
       (x87_dyn_ftst_nan) */
    uop_MOVZX(ir, IREG_temp1, IREG_temp0_W);
    jump_uop = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp1, FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3);
    uop_CALL_INSTRUCTION_FUNC(ir, x87_dyn_ftst_nan, 0);
    uop_set_jump_dest(ir, jump_uop);
    /* ES may be set now: the block's next waiting FPU instruction checks for
       it, as at an entry */
    codegen_fpu_entered = 0;
    uop_AND_IMM(ir, IREG_NPXS, IREG_NPXS, ~(FPU_SW_C0 | FPU_SW_C2 | FPU_SW_C3));
    uop_OR(ir, IREG_NPXS, IREG_NPXS, IREG_temp0_W);

    return op_pc;
}
