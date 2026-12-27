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
#include "codegen_ops_branch.h"
#include "codegen_ops_fpu_misc.h"
#include "codegen_ops_helpers.h"
#if defined __amd64__ || defined _M_X64
#    include "codegen_backend_x86-64_defs.h"
#endif

static void __attribute__((noinline))
jit_x87_ferr_clear(void)
{
    x87_ferr_clear();
}

uint32_t
ropFFREE(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    int dest_reg = fetchdat & 7;

    uop_FP_ENTER(ir);
    /*Tagged empty, the content unaffected (80387 PRM 1987, 4.8.13): an
      extended denormal keeps TAG_DENORMAL (x87.h). A push into it later
      fails its guard once and goes to the interpreter.*/
    uop_MOV(ir, IREG_temp0_B, IREG_tag(dest_reg));
    uop_AND_IMM(ir, IREG_temp0_B, IREG_temp0_B, TAG_DENORMAL);
    uop_MOV(ir, IREG_tag(dest_reg), IREG_temp0_B);

    return op_pc;
}

uint32_t
ropFLD(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int src_reg  = fetchdat & 7;
    int src_slot = (cpu_state.TOP + src_reg) & 7;

    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(src_reg) | FPU_GUARD_PUSH);
    uop_MOV(ir, IREG_ST(-1), IREG_ST(src_reg));
    if (codegen_fpu_tag_no_i64 & (1u << src_slot)) {
        uop_MOV_IMM(ir, IREG_tag(-1), TAG_VALID);
    } else {
        uop_MOV(ir, IREG_ST_i64(-1), IREG_ST_i64(src_reg));
        uop_MOV(ir, IREG_tag(-1), IREG_tag(src_reg));
    }
    fpu_PUSH(block, ir);

    return op_pc;
}

uint32_t
ropFST(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    int dest_reg = fetchdat & 7;
    int st0_slot = cpu_state.TOP & 7;

    uop_FP_ENTER(ir);
    codegen_fpu_guard_empty(ir, fetchdat, op_32, op_pc - 1, NULL); /* an empty ST(0) */
    uop_MOV(ir, IREG_ST(dest_reg), IREG_ST(0));
    uop_AND_IMM(ir, IREG_NPXS, IREG_NPXS, ~FPU_SW_C1); /*no rounding to report*/
    if (codegen_fpu_tag_no_i64 & (1u << st0_slot)) {
        uop_MOV_IMM(ir, IREG_tag(dest_reg), TAG_VALID);
    } else {
        uop_MOV(ir, IREG_ST_i64(dest_reg), IREG_ST_i64(0));
        uop_MOV(ir, IREG_tag(dest_reg), IREG_tag(0));
    }

    return op_pc;
}
uint32_t
ropFSTP(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    int dest_reg = fetchdat & 7;
    int st0_slot = cpu_state.TOP & 7;

    uop_FP_ENTER(ir);
    codegen_fpu_guard_empty(ir, fetchdat, op_32, op_pc - 1, NULL); /* an empty ST(0) */
    uop_MOV(ir, IREG_ST(dest_reg), IREG_ST(0));
    uop_AND_IMM(ir, IREG_NPXS, IREG_NPXS, ~FPU_SW_C1); /*no rounding to report*/
    if (codegen_fpu_tag_no_i64 & (1u << st0_slot)) {
        uop_MOV_IMM(ir, IREG_tag(dest_reg), TAG_VALID);
    } else {
        uop_MOV(ir, IREG_ST_i64(dest_reg), IREG_ST_i64(0));
        uop_MOV(ir, IREG_tag(dest_reg), IREG_tag(0));
    }
    fpu_POP(block, ir);

    return op_pc;
}

uint32_t
ropFSTCW(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg;

    uop_FP_ENTER_NOWAIT(ir); /* FNSTCW/FNSTSW: no wait, no pending exception taken */
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    op_pc--;
    target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
    codegen_check_seg_write(block, ir, target_seg);
    CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 1);
    uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_NPXC);

    return op_pc + 1;
}
/* FLDCW. The loaded word is the control word as it is; a flag it leaves
   unmasked that is set "will result in a floating-point error condition"
   (486 PRM, FLDCW): raised as the interpreter raises it, and the block
   ends. Otherwise ES and B go clear and FERR# is lowered, the host rounding
   follows the new RC, and the next compiled instruction built for the
   control word's classes checks them (codegen_fpu_class_dirty). */
uint32_t
ropFLDCW(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg;

#if !(defined __aarch64__ || defined _M_ARM64 || defined __amd64__ || defined _M_X64)
    /*Only the arm64 and x86-64 backends implement UOP_FP_CONTROL_SET*/
    return 0;
#endif
    uop_FP_ENTER(ir);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    op_pc--;
    target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
    codegen_check_seg_read(block, ir, target_seg);
    CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 1);
    uop_MEM_LOAD_REG(ir, IREG_temp0_W, ireg_seg_base(target_seg), IREG_eaaddr);
    codegen_fpu_guard_cw_unmasks(ir, op_pc + 1, IREG_temp0_W);
    uop_MOV(ir, IREG_NPXC, IREG_temp0_W);
    uop_AND_IMM(ir, IREG_NPXS, IREG_NPXS, ~0x8080); /*ES and B*/
    uop_FP_CONTROL_SET(ir, IREG_NPXC);
    codegen_fpu_class_dirty = 1;
    codegen_fpu_rc_modified = 1;

    return op_pc + 1;
}
/* The status word as FSTSW gives it: TOP (bits 13-11) is the stack's own,
   which npxs does not keep up to date. */
static void
fpu_status_word(codeblock_t *block, ir_data_t *ir, int dest_reg)
{
    uop_AND_IMM(ir, dest_reg, IREG_NPXS, 0xc7ff);
    if (block->flags & CODEBLOCK_STATIC_TOP) {
        const uint32_t top_bits = (uint32_t) (cpu_state.TOP & 7) << 11;
        if (top_bits)
            uop_OR_IMM(ir, dest_reg, dest_reg, top_bits);
    } else {
        uop_AND_IMM(ir, IREG_temp1, IREG_FPU_TOP, 7);
        uop_SHL_IMM(ir, IREG_temp1, IREG_temp1, 11);
        uop_OR(ir, dest_reg, dest_reg, IREG_temp1_W);
    }
}

uint32_t
ropFSTSW(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg;

    uop_FP_ENTER_NOWAIT(ir); /* FNSTCW/FNSTSW: no wait, no pending exception taken */
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    op_pc--;
    target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
    codegen_check_seg_write(block, ir, target_seg);
    CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 1);
    fpu_status_word(block, ir, IREG_temp0_W);
    uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0_W);

    return op_pc + 1;
}
uint32_t
ropFSTSW_AX(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uop_FP_ENTER_NOWAIT(ir); /* FNSTCW/FNSTSW: no wait, no pending exception taken */
    fpu_status_word(block, ir, IREG_AX);

    return op_pc;
}

uint32_t
ropFXCH(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int     dest_reg = fetchdat & 7;
    int     st0_slot = (cpu_state.TOP + 0) & 7;
    int     dst_slot = (cpu_state.TOP + dest_reg) & 7;
    uint8_t pair_m   = (uint8_t) ((1u << st0_slot) | (1u << dst_slot));

    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(dest_reg));
    if ((codegen_fpu_tag_no_i64 & pair_m) == pair_m) {
        uop_MOV(ir, IREG_temp0_D, IREG_ST(0));
        uop_MOV(ir, IREG_ST(0), IREG_ST(dest_reg));
        uop_MOV(ir, IREG_ST(dest_reg), IREG_temp0_D);
    } else {
        uint8_t n0 = (codegen_fpu_tag_no_i64 >> st0_slot) & 1;
        uint8_t nd = (codegen_fpu_tag_no_i64 >> dst_slot) & 1;

        uop_MOV(ir, IREG_temp0_D, IREG_ST(0));
        uop_MOV(ir, IREG_temp1_Q, IREG_ST_i64(0));
        uop_MOV(ir, IREG_temp2_B, IREG_tag(0));
        uop_MOV(ir, IREG_ST(0), IREG_ST(dest_reg));
        uop_MOV(ir, IREG_ST_i64(0), IREG_ST_i64(dest_reg));
        uop_MOV(ir, IREG_tag(0), IREG_tag(dest_reg));
        uop_MOV(ir, IREG_ST(dest_reg), IREG_temp0_D);
        uop_MOV(ir, IREG_ST_i64(dest_reg), IREG_temp1_Q);
        uop_MOV(ir, IREG_tag(dest_reg), IREG_temp2_B);
        codegen_fpu_tag_no_i64 = (uint8_t) ((codegen_fpu_tag_no_i64 & ~pair_m) | (nd << st0_slot) | (n0 << dst_slot));
    }
    /*Both were valid past the guard, so both still are: the copy through
      temp2 hides that from the tag tracking*/
    codegen_fpu_tag_valid |= pair_m;

    return op_pc;
}

static uint32_t
fcmovcc_common(ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int is_db)
{
#if defined __amd64__ || defined _M_X64
    static const uint8_t cc_map[2][4] = {
        { UOP_CC_B,  UOP_CC_Z,  UOP_CC_BE,  UOP_CC_P  }, /* DA C0/C8/D0/D8: B, E, BE, U */
        { UOP_CC_NB, UOP_CC_NZ, UOP_CC_NBE, UOP_CC_NP }, /* DB C0/C8/D0/D8: NB, NE, NBE, NU */
    };
    const int src_reg  = fetchdat & 7;
    const int sub      = (fetchdat >> 3) & 3;
    const int st0_slot = (cpu_state.TOP + 0) & 7;
    const int src_slot = (cpu_state.TOP + src_reg) & 7;

    if (fpu_softfloat)
        return 0;

    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0) | FPU_GUARD_ST(src_reg));
    codegen_setcc_value(ir, cc_map[is_db ? 1 : 0][sub]);
    if (src_reg != 0) {
        uop_CMOVNZ(ir, IREG_ST(0), IREG_ST(0), IREG_ST(src_reg), IREG_temp0);
        if (!((codegen_fpu_tag_no_i64 & (1u << st0_slot)) && (codegen_fpu_tag_no_i64 & (1u << src_slot)))) {
            uop_CMOVNZ(ir, IREG_ST_i64(0), IREG_ST_i64(0), IREG_ST_i64(src_reg), IREG_temp0);
            uop_CMOVNZ(ir, IREG_tag(0), IREG_tag(0), IREG_tag(src_reg), IREG_temp0);
            if (!(codegen_fpu_tag_no_i64 & (1u << src_slot)))
                codegen_fpu_tag_no_i64 &= (uint8_t) ~(1u << st0_slot);
        }
    }
    codegen_fpu_tag_valid |= (uint8_t) ((1u << st0_slot) | (1u << src_slot));
    return op_pc;
#else
    return 0;
#endif
}

uint32_t
ropFCMOVcc_DA(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return fcmovcc_common(ir, fetchdat, op_32, op_pc, 0);
}

uint32_t
ropFCMOVcc_DB(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return fcmovcc_common(ir, fetchdat, op_32, op_pc, 1);
}

uint32_t
ropFNOP(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uop_FP_ENTER(ir);
    return op_pc;
}

uint32_t
ropFNCLEX(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    if (fpu_softfloat || (fpu_type < FPU_287))
        return 0;
    uop_FP_ENTER_NOWAIT(ir);
    uop_AND_IMM(ir, IREG_NPXS, IREG_NPXS, 0xff00);
    uop_CALL_FUNC_ORDERED(ir, jit_x87_ferr_clear);
    return op_pc;
}

uint32_t
ropFFREEP(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    int dest_reg = fetchdat & 7;

    uop_FP_ENTER(ir);
    uop_MOV(ir, IREG_temp0_B, IREG_tag(dest_reg));
    uop_AND_IMM(ir, IREG_temp0_B, IREG_temp0_B, TAG_DENORMAL);
    uop_MOV(ir, IREG_tag(dest_reg), IREG_temp0_B);
    fpu_POP(block, ir);

    return op_pc;
}

uint32_t
ropFRNDINT(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
#if defined __amd64__ || defined _M_X64
    if (!codegen_x86_64_has_sse41 || fpu_softfloat)
        return 0;

    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_ST(0));
    uop_FRNDINT(ir, IREG_ST(0), IREG_ST(0), (!(block->status & CPU_STATUS_FPU_RC_NZ) && !codegen_fpu_rc_modified) ? 1 : 0);
    uop_MOV_IMM(ir, IREG_tag(0), TAG_VALID);
    codegen_fpu_tag_valid  |= (uint8_t) (1u << (cpu_state.TOP & 7));
    codegen_fpu_tag_no_i64 |= (uint8_t) (1u << (cpu_state.TOP & 7));
    return op_pc;
#else
    return 0;
#endif
}
