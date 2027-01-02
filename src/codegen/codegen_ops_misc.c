#include <stdint.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include <86box/plat_unused.h>

#include "x86.h"
#include "x86_ops.h"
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
#include "codegen_ops_helpers.h"
#include "codegen_ops_jit_wrappers.h"
#include "codegen_ops_misc.h"

extern int x87_legacy_pending(void);

uint32_t
ropLEA_16(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int dest_reg = (fetchdat >> 3) & 7;

    if ((fetchdat & 0xc0) == 0xc0)
        return 0;

    codegen_mark_code_present(block, cs + op_pc, 1);
    codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
    uop_MOV(ir, IREG_16(dest_reg), IREG_eaaddr_W);

    return op_pc + 1;
}
uint32_t
ropLEA_32(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int dest_reg = (fetchdat >> 3) & 7;

    if ((fetchdat & 0xc0) == 0xc0)
        return 0;

    codegen_mark_code_present(block, cs + op_pc, 1);
    codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
    uop_MOV(ir, IREG_32(dest_reg), IREG_eaaddr);

    return op_pc + 1;
}

/*MUL and IMUL with one operand (F6/F7 /4 /5). As the interpreter does it:
  the flags are rebuilt, CF and OF say whether the high half is more than the
  low half extended, and the other flags keep what they were. src is the
  operand, already a register or loaded into temp0.*/
static void
mul_one_operand(ir_data_t *ir, int size, int is_signed, int src)
{
    if (!codegen_flags_rebuild_known(ir, 0))
        uop_CALL_FUNC(ir, jit_flags_rebuild);

    if (size == 32) {
        if (is_signed)
            uop_IMUL_HI(ir, IREG_temp1, IREG_EAX, src);
        else
            uop_MUL_HI(ir, IREG_temp1, IREG_EAX, src);
        uop_IMUL(ir, IREG_EAX, IREG_EAX, src);
        uop_MOV(ir, IREG_EDX, IREG_temp1);
        if (is_signed) {
            uop_SAR_IMM(ir, IREG_temp3, IREG_EAX, 31);
            uop_CMP_SET(ir, IREG_temp2, IREG_temp1, IREG_temp3, UOP_CC_NZ);
        } else
            uop_TEST_SET(ir, IREG_temp2, IREG_temp1, UOP_CC_NZ);
    } else {
        /*The whole product fits 32 bits*/
        int lo = (size == 16) ? IREG_AX : IREG_AL;

        if (is_signed) {
            uop_MOVSX(ir, IREG_temp1, lo);
            uop_MOVSX(ir, IREG_temp2, src);
        } else {
            uop_MOVZX(ir, IREG_temp1, lo);
            uop_MOVZX(ir, IREG_temp2, src);
        }
        uop_IMUL(ir, IREG_temp1, IREG_temp1, IREG_temp2);
        if (size == 16) {
            uop_MOV(ir, IREG_AX, IREG_temp1_W);
            uop_SHR_IMM(ir, IREG_temp2, IREG_temp1, 16);
            uop_MOV(ir, IREG_DX, IREG_temp2_W);
        } else
            uop_MOV(ir, IREG_AX, IREG_temp1_W);
        if (is_signed) {
            if (size == 16)
                uop_MOVSX(ir, IREG_temp3, IREG_temp1_W);
            else
                uop_MOVSX(ir, IREG_temp3, IREG_temp1_B);
            uop_CMP_SET(ir, IREG_temp2, IREG_temp1, IREG_temp3, UOP_CC_NZ);
        } else {
            uop_SHR_IMM(ir, IREG_temp2, IREG_temp1, size);
            uop_TEST_SET(ir, IREG_temp2, IREG_temp2, UOP_CC_NZ);
        }
    }

    /*CF and OF, bits 0 and 11, from the overflow bit in temp2*/
    uop_SHL_IMM(ir, IREG_temp3, IREG_temp2, 11);
    uop_OR(ir, IREG_temp3, IREG_temp3, IREG_temp2);
    uop_AND_IMM(ir, IREG_flags, IREG_flags, (uint16_t) ~(C_FLAG | V_FLAG));
    uop_OR(ir, IREG_flags, IREG_flags, IREG_temp3_W);
}

/*DIV and IDIV the block leaves to C: a divide error, and the one quotient in
  range UOP_SDIV_FITS leaves out. The whole instruction, as opF6 and opF7 do
  it, then the block ends. kind: the operand size, 1 added for IDIV*/
static void
div_slow(uint32_t den, uint32_t kind)
{
    const int sets_flags = !cpu_iscyrix && !is6117;

    if (kind & 0x20) {
        if ((kind & 1) ? idivl((int32_t) den) : divl(den))
            return;
        if (sets_flags)
            setznp32(EAX);
    } else {
        const int size = kind & 0x18;
        int64_t   num;
        int64_t   quo;
        int64_t   rem;

        if (size == 16)
            num = (kind & 1) ? (int64_t) (int32_t) (((uint32_t) DX << 16) | AX) : (int64_t) (((uint32_t) DX << 16) | AX);
        else
            num = (kind & 1) ? (int64_t) (int16_t) AX : (int64_t) AX;
        if (!den) {
            x86_int(0);
            return;
        }
        quo = num / ((kind & 1) ? (int64_t) (int32_t) den : (int64_t) den);
        rem = num % ((kind & 1) ? (int64_t) (int32_t) den : (int64_t) den);
        if ((kind & 1) ? ((quo < -(1 << (size - 1))) || (quo >= (1 << (size - 1)))) : (quo >> size)) {
            x86_int(0);
            return;
        }
        if (size == 16) {
            AX = (uint16_t) quo;
            DX = (uint16_t) rem;
            if (sets_flags)
                setznp16(AX);
        } else {
            AL = (uint8_t) quo;
            AH = (uint8_t) rem;
            if (sets_flags) {
                flags_rebuild();
                cpu_state.flags |= 0x8D5;
                cpu_state.flags &= ~1;
            }
        }
    }
    if (cpu_debug_regs_486)
        dynarec_rf_after_op();
}

/*DIV and IDIV of AX, DX:AX or EDX:EAX by src. The quotient is known to fit
  before the host divides: unsigned, when the dividend's high half is below
  the divisor, which a divisor of 0 fails too. The flags are the
  interpreter's: none on a Cyrix or the 6117, otherwise Z, N and P of a word
  or doubleword quotient, and a fixed set after a byte divide*/
static void
div_one_operand(ir_data_t *ir, int size, int is_signed, int src, uint32_t next_pc)
{
    const int sets_flags = !cpu_iscyrix && !is6117;
    int       den        = IREG_temp2;
    int       ok         = IREG_temp3;
    int       jump_uop;

    /*The dividend in temp1 and the divisor in temp2, 32 bits wide, for the
      byte and word forms*/
    if (size == 32) {
        den = src;
        /*With three guest registers to read, the result goes in the host
          register of a source: the x86-64 backend has only three with byte
          forms, which a register accessed by byte must be in*/
        if (is_signed) {
            uop_MOV(ir, ok, IREG_EDX);
            uop_SDIV_FITS(ir, ok, IREG_EAX, ok, den, 32);
        } else
            uop_CMP_SET(ir, ok, IREG_EDX, den, UOP_CC_B);
    } else if (is_signed) {
        uop_MOVSX(ir, den, src);
        if (size == 16) {
            uop_MOVZX(ir, IREG_temp1, IREG_AX);
            uop_MOVZX(ir, IREG_temp3, IREG_DX);
            uop_SHL_IMM(ir, IREG_temp3, IREG_temp3, 16);
            uop_OR(ir, IREG_temp1, IREG_temp1, IREG_temp3);
        } else
            uop_MOVSX(ir, IREG_temp1, IREG_AX);
        uop_SDIV_FITS(ir, ok, IREG_temp1, IREG_temp1, den, size);
    } else {
        uop_MOVZX(ir, den, src);
        uop_MOVZX(ir, IREG_temp1, IREG_AX);
        if (size == 16) {
            ok = IREG_temp0;
            uop_MOVZX(ir, IREG_temp3, IREG_DX);
            uop_CMP_SET(ir, ok, IREG_temp3, den, UOP_CC_B);
        } else {
            uop_SHR_IMM(ir, IREG_temp3, IREG_temp1, 8);
            uop_CMP_SET(ir, ok, IREG_temp3, den, UOP_CC_B);
        }
    }

    codegen_accumulate_flush(ir);
#ifdef CODEGEN_BACKEND_HAS_COLD_REGION
    jump_uop = uop_CMP_IMM_JZ_DEST_COLD(ir, ok, 1);
#else
    jump_uop = uop_CMP_IMM_JZ_DEST(ir, ok, 1);
#endif
    uop_MOV_IMM(ir, IREG_pc, next_pc);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    uop_LOAD_FUNC_ARG_REG(ir, 0, den);
    uop_LOAD_FUNC_ARG_IMM(ir, 1, size | is_signed);
    uop_CALL_FUNC(ir, div_slow);
    uop_JMP(ir, codegen_exit_rout);
    codegen_exit_stamp(ir, 1);
    uop_set_jump_dest(ir, jump_uop);

    if ((size == 16) && !is_signed) {
        uop_SHL_IMM(ir, IREG_temp3, IREG_temp3, 16);
        uop_OR(ir, IREG_temp1, IREG_temp1, IREG_temp3);
    }
    if (size == 32) {
        uop_MOV(ir, IREG_temp1, IREG_EAX);
        if (is_signed)
            uop_SDIV(ir, IREG_EAX, IREG_EAX, IREG_EDX, den, 32);
        else
            uop_UDIV(ir, IREG_EAX, IREG_EAX, IREG_EDX, den, 32);
        uop_IMUL(ir, IREG_temp2, IREG_EAX, (den == IREG_EAX) ? IREG_temp1 : den);
        uop_SUB(ir, IREG_EDX, IREG_temp1, IREG_temp2);
    } else {
        if (is_signed)
            uop_SDIV(ir, IREG_temp3, IREG_temp1, IREG_temp1, den, size);
        else
            uop_UDIV(ir, IREG_temp3, IREG_temp1, IREG_temp1, den, size);
        uop_IMUL(ir, IREG_temp2, IREG_temp3, den);
        uop_SUB(ir, IREG_temp1, IREG_temp1, IREG_temp2);
        if (size == 16) {
            uop_MOV(ir, IREG_AX, IREG_temp3_W);
            uop_MOV(ir, IREG_DX, IREG_temp1_W);
        } else {
            uop_AND_IMM(ir, IREG_temp3, IREG_temp3, 0xff);
            uop_SHL_IMM(ir, IREG_temp1, IREG_temp1, 8);
            uop_OR(ir, IREG_temp1, IREG_temp1, IREG_temp3);
            uop_MOV(ir, IREG_AX, IREG_temp1_W);
        }
    }

    if (!sets_flags)
        return;
    if (size == 8) {
        uop_AND_IMM(ir, IREG_flags, IREG_flags, (uint16_t) ~0x8d5);
        uop_OR_IMM(ir, IREG_flags, IREG_flags, 0x8d4);
        uop_MOV_IMM(ir, IREG_flags_op, FLAGS_UNKNOWN);
        codegen_flags_unknown_from(ir);
    } else {
        if (size == 16)
            uop_MOVZX(ir, IREG_flags_res, IREG_temp3_W);
        else
            uop_MOV(ir, IREG_flags_res, IREG_EAX);
        uop_MOV_IMM(ir, IREG_flags_op, (size == 16) ? FLAGS_ZN16 : FLAGS_ZN32);
        codegen_flags_changed = 1;
    }
}

uint32_t
ropF6(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg = NULL;
    uint8_t imm_data;
    int     reg;

#ifndef CODEGEN_BACKEND_HAS_INT_UOPS
    if ((fetchdat & 0x20) == 0x20) /*MUL/IMUL/DIV/IDIV*/
        return 0;
#endif

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0)
        reg = IREG_8(fetchdat & 7);
    else {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        if ((fetchdat & 0x30) == 0x10) /*NEG/NOT*/
            codegen_check_seg_write(block, ir, target_seg);
        else
            codegen_check_seg_read(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 0);
        uop_MEM_LOAD_REG(ir, IREG_temp0_B, ireg_seg_base(target_seg), IREG_eaaddr);
        reg = IREG_temp0_B;
    }

    switch (fetchdat & 0x38) {
        case 0x00:
        case 0x08: /*TEST*/
            if (block->flags & CODEBLOCK_NO_IMMEDIATES) {
                LOAD_IMMEDIATE_FROM_RAM_8(block, ir, IREG_temp1, cs + op_pc + 1);
                uop_AND(ir, IREG_flags_res_B, reg, IREG_temp1_B);
            } else {
                imm_data = fastreadb(cs + op_pc + 1);
                codegen_mark_code_present(block, cs + op_pc + 1, 1);
                uop_AND_IMM(ir, IREG_flags_res_B, reg, imm_data);
            }
            uop_MOVZX(ir, IREG_flags_res, IREG_flags_res_B);
            uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ZN8);

            codegen_flags_changed = 1;
            return op_pc + 2;

        case 0x10: /*NOT*/
            uop_XOR_IMM(ir, reg, reg, 0xff);
            if ((fetchdat & 0xc0) != 0xc0)
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, reg);

            /*NOT changes no flags: what the block knew of them still holds*/
            return op_pc + 1;

        case 0x18: /*NEG*/
            uop_MOV_IMM(ir, IREG_temp1_B, 0);

            if ((fetchdat & 0xc0) == 0xc0) {
                uop_MOVZX(ir, IREG_flags_op2, reg);
                uop_SUB(ir, IREG_temp1_B, IREG_temp1_B, reg);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp1_B);
                uop_MOV(ir, reg, IREG_temp1_B);
            } else {
                uop_SUB(ir, IREG_temp1_B, IREG_temp1_B, reg);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1_B);
                uop_MOVZX(ir, IREG_flags_op2, IREG_temp0_B);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp1_B);
            }
            uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SUB8);
            uop_MOV_IMM(ir, IREG_flags_op1, 0);

            codegen_flags_changed = 1;
            return op_pc + 1;

        case 0x20: /*MUL*/
        case 0x28: /*IMUL*/
            mul_one_operand(ir, 8, (fetchdat & 0x08) ? 1 : 0, reg);
            return op_pc + 1;

        default: /*DIV, IDIV*/
            div_one_operand(ir, 8, (fetchdat & 0x08) ? 1 : 0, reg, op_pc + 1);
            return op_pc + 1;
    }
    return 0;
}
uint32_t
ropF7_16(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg  *target_seg = NULL;
    uint16_t imm_data;
    int      reg;

#ifndef CODEGEN_BACKEND_HAS_INT_UOPS
    if ((fetchdat & 0x20) == 0x20) /*MUL/IMUL/DIV/IDIV*/
        return 0;
#endif

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0)
        reg = IREG_16(fetchdat & 7);
    else {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        if ((fetchdat & 0x30) == 0x10) /*NEG/NOT*/
            codegen_check_seg_write(block, ir, target_seg);
        else
            codegen_check_seg_read(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 1);
        uop_MEM_LOAD_REG(ir, IREG_temp0_W, ireg_seg_base(target_seg), IREG_eaaddr);
        reg = IREG_temp0_W;
    }

    switch (fetchdat & 0x38) {
        case 0x00:
        case 0x08: /*TEST*/
            if (block->flags & CODEBLOCK_NO_IMMEDIATES) {
                LOAD_IMMEDIATE_FROM_RAM_16(block, ir, IREG_temp1, cs + op_pc + 1);
                uop_AND(ir, IREG_flags_res_W, reg, IREG_temp1_W);
            } else {
                imm_data = fastreadw(cs + op_pc + 1);
                codegen_mark_code_present(block, cs + op_pc + 1, 2);
                uop_AND_IMM(ir, IREG_flags_res_W, reg, imm_data);
            }
            uop_MOVZX(ir, IREG_flags_res, IREG_flags_res_W);
            uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ZN16);

            codegen_flags_changed = 1;
            return op_pc + 3;

        case 0x10: /*NOT*/
            uop_XOR_IMM(ir, reg, reg, 0xffff);
            if ((fetchdat & 0xc0) != 0xc0)
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, reg);

            /*NOT changes no flags: what the block knew of them still holds*/
            return op_pc + 1;

        case 0x18: /*NEG*/
            uop_MOV_IMM(ir, IREG_temp1_W, 0);

            if ((fetchdat & 0xc0) == 0xc0) {
                uop_MOVZX(ir, IREG_flags_op2, reg);
                uop_SUB(ir, IREG_temp1_W, IREG_temp1_W, reg);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp1_W);
                uop_MOV(ir, reg, IREG_temp1_W);
            } else {
                uop_SUB(ir, IREG_temp1_W, IREG_temp1_W, reg);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1_W);
                uop_MOVZX(ir, IREG_flags_op2, IREG_temp0_W);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp1_W);
            }
            uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SUB16);
            uop_MOV_IMM(ir, IREG_flags_op1, 0);

            codegen_flags_changed = 1;
            return op_pc + 1;

        case 0x20: /*MUL*/
        case 0x28: /*IMUL*/
            mul_one_operand(ir, 16, (fetchdat & 0x08) ? 1 : 0, reg);
            return op_pc + 1;

        default: /*DIV, IDIV*/
            div_one_operand(ir, 16, (fetchdat & 0x08) ? 1 : 0, reg, op_pc + 1);
            return op_pc + 1;
    }
    return 0;
}
uint32_t
ropF7_32(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg  *target_seg = NULL;
    uint32_t imm_data;
    int      reg;

#ifndef CODEGEN_BACKEND_HAS_INT_UOPS
    if ((fetchdat & 0x20) == 0x20) /*MUL/IMUL/DIV/IDIV*/
        return 0;
#endif

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0)
        reg = IREG_32(fetchdat & 7);
    else {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        if ((fetchdat & 0x30) == 0x10) /*NEG/NOT*/
            codegen_check_seg_write(block, ir, target_seg);
        else
            codegen_check_seg_read(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 3);
        uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(target_seg), IREG_eaaddr);
        reg = IREG_temp0;
    }

    switch (fetchdat & 0x38) {
        case 0x00:
        case 0x08: /*TEST*/
            if (block->flags & CODEBLOCK_NO_IMMEDIATES) {
                LOAD_IMMEDIATE_FROM_RAM_32(block, ir, IREG_temp1, cs + op_pc + 1);
                uop_AND(ir, IREG_flags_res, reg, IREG_temp1);
            } else {
                imm_data = fastreadl(cs + op_pc + 1);
                codegen_mark_code_present(block, cs + op_pc + 1, 4);
                uop_AND_IMM(ir, IREG_flags_res, reg, imm_data);
            }
            uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ZN32);

            codegen_flags_changed = 1;
            return op_pc + 5;

        case 0x10: /*NOT*/
            uop_XOR_IMM(ir, reg, reg, 0xffffffff);
            if ((fetchdat & 0xc0) != 0xc0)
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, reg);

            /*NOT changes no flags: what the block knew of them still holds*/
            return op_pc + 1;

        case 0x18: /*NEG*/
            uop_MOV_IMM(ir, IREG_temp1, 0);

            if ((fetchdat & 0xc0) == 0xc0) {
                uop_MOV(ir, IREG_flags_op2, reg);
                uop_SUB(ir, IREG_temp1, IREG_temp1, reg);
                uop_MOV(ir, IREG_flags_res, IREG_temp1);
                uop_MOV(ir, reg, IREG_temp1);
            } else {
                uop_SUB(ir, IREG_temp1, IREG_temp1, reg);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1);
                uop_MOV(ir, IREG_flags_op2, IREG_temp0);
                uop_MOV(ir, IREG_flags_res, IREG_temp1);
            }
            uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SUB32);
            uop_MOV_IMM(ir, IREG_flags_op1, 0);

            codegen_flags_changed = 1;
            return op_pc + 1;

        case 0x20: /*MUL*/
        case 0x28: /*IMUL*/
            mul_one_operand(ir, 32, (fetchdat & 0x08) ? 1 : 0, reg);
            return op_pc + 1;

        default: /*DIV, IDIV*/
            div_one_operand(ir, 32, (fetchdat & 0x08) ? 1 : 0, reg, op_pc + 1);
            return op_pc + 1;
    }
    return 0;
}

static void
rebuild_c(ir_data_t *ir)
{
    int needs_rebuild = 1;

    if (codegen_flags_changed) {
        switch (cpu_state.flags_op) {
            case FLAGS_INC8:
            case FLAGS_INC16:
            case FLAGS_INC32:
            case FLAGS_DEC8:
            case FLAGS_DEC16:
            case FLAGS_DEC32:
                /*CF is already in the flags register: a copy of this
                  instruction after another flags op would read it stale*/
                codegen_flags_known_use(ir, 1);
                needs_rebuild = 0;
                break;

            default:
                break;
        }
    }

    if (needs_rebuild && !codegen_flags_rebuild_known(ir, 1)) {
#if defined __aarch64__ || defined _M_ARM64 || defined __amd64__ || defined _M_X64 || defined __loongarch_lp64
        /*flags_rebuild_c() writes only flags, so the cached registers are
          written back but left loaded, and flags is reloaded after it. The
          wrapper is the one for the op this pass runs after*/
        uop_CALL_FUNC_ORDERED(ir, jit_flags_rebuild_c_op[cpu_state.flags_op]);
        uop_MOVZX_REG_PTR_16(ir, IREG_flags, &cpu_state.flags);
#else
        uop_CALL_FUNC(ir, jit_flags_rebuild_c_op[cpu_state.flags_op]);
#endif
    }
}

uint32_t
ropFF_16(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg = NULL;
    int     src_reg;
    int     sp_reg;

    if ((fetchdat & 0x38) != 0x00 && (fetchdat & 0x38) != 0x08 && (fetchdat & 0x38) != 0x10 && (fetchdat & 0x38) != 0x18 && (fetchdat & 0x38) != 0x20 && (fetchdat & 0x38) != 0x28 && (fetchdat & 0x38) != 0x30)
        return 0;

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0) {
        if (((fetchdat & 0x38) == 0x18) || ((fetchdat & 0x38) == 0x28)) /*CALL and JMP far*/
            return codegen_ud(ir);
        src_reg = IREG_16(fetchdat & 7);
    } else {
        /*CALL far: the cycles so far are charged before anything can fault,
          as they are before an interpreter call*/
        if ((fetchdat & 0x38) == 0x18)
            codegen_accumulate_flush(ir);
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        if (!(fetchdat & 0x30)) /*INC/DEC*/
            codegen_check_seg_write(block, ir, target_seg);
        else
            codegen_check_seg_read(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (((fetchdat & 0x38) == 0x18) || ((fetchdat & 0x38) == 0x28)) ? 3 : 1); /*CALL and JMP far: the whole pointer*/
        uop_MEM_LOAD_REG(ir, IREG_temp0_W, ireg_seg_base(target_seg), IREG_eaaddr);
        src_reg = IREG_temp0_W;
    }

    switch (fetchdat & 0x38) {
        case 0x00: /*INC*/
            rebuild_c(ir);
            codegen_flags_changed = 1;

            if ((fetchdat & 0xc0) == 0xc0) {
                uop_MOVZX(ir, IREG_flags_op1, src_reg);
                uop_ADD_IMM(ir, src_reg, src_reg, 1);
                uop_MOVZX(ir, IREG_flags_res, src_reg);
                uop_MOV_IMM(ir, IREG_flags_op2, 1);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_INC16);
            } else {
                uop_ADD_IMM(ir, IREG_temp1_W, src_reg, 1);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1_W);
                uop_MOVZX(ir, IREG_flags_op1, src_reg);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp1_W);
                uop_MOV_IMM(ir, IREG_flags_op2, 1);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_INC16);
            }
            return op_pc + 1;

        case 0x08: /*DEC*/
            rebuild_c(ir);
            codegen_flags_changed = 1;

            if ((fetchdat & 0xc0) == 0xc0) {
                uop_MOVZX(ir, IREG_flags_op1, src_reg);
                uop_SUB_IMM(ir, src_reg, src_reg, 1);
                uop_MOVZX(ir, IREG_flags_res, src_reg);
                uop_MOV_IMM(ir, IREG_flags_op2, 1);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_DEC16);
            } else {
                uop_SUB_IMM(ir, IREG_temp1_W, src_reg, 1);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1_W);
                uop_MOVZX(ir, IREG_flags_op1, src_reg);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp1_W);
                uop_MOV_IMM(ir, IREG_flags_op2, 1);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_DEC16);
            }
            return op_pc + 1;

        case 0x10: /*CALL*/
            if ((fetchdat & 0xc0) == 0xc0) {
                uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
                /*The target before the push: CALL SP/ESP jumps to its old value*/
                uop_MOV(ir, IREG_temp2_W, src_reg);
                src_reg = IREG_temp2_W;
            }
            sp_reg = LOAD_SP_WITH_OFFSET(ir, -2);
            CHECK_STACK_LIMITS(block, ir, sp_reg, 2, IREG_temp3);
            uop_MEM_STORE_IMM_16(ir, IREG_SS_base, sp_reg, op_pc + 1);
            SUB_SP(ir, 2);
            uop_MOVZX(ir, IREG_pc, src_reg);
            return -1;

        case 0x18: /*CALL far*/
            uop_MOVZX(ir, IREG_pc, src_reg);
            uop_MEM_LOAD_REG_OFFSET(ir, IREG_temp1_W, ireg_seg_base(target_seg), IREG_eaaddr, 2);
            if (call_far_rm(block, ir, 0, IREG_temp1_W, 0, op_pc + 1))
                return -1;
            uop_LOAD_FUNC_ARG_REG(ir, 0, IREG_temp1_W);
            uop_LOAD_FUNC_ARG_IMM(ir, 1, op_pc + 1);
            uop_CALL_FUNC(ir, call_far_func(block, 0));
            return -1;

        case 0x20: /*JMP*/
            uop_MOVZX(ir, IREG_pc, src_reg);
            return -1;

        case 0x28: /*JMP far*/
            uop_MOVZX(ir, IREG_pc, src_reg);
            uop_MEM_LOAD_REG_OFFSET(ir, IREG_temp1_W, ireg_seg_base(target_seg), IREG_eaaddr, 2);
            jmp_far(ir, IREG_temp1_W, 0, op_pc + 1);
            return -1;

        case 0x30: /*PUSH*/
            if ((fetchdat & 0xc0) == 0xc0)
                uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
            sp_reg = LOAD_SP_WITH_OFFSET(ir, -2);
            CHECK_STACK_LIMITS(block, ir, sp_reg, 2, IREG_temp3);
            uop_MEM_STORE_REG(ir, IREG_SS_base, sp_reg, src_reg);
            SUB_SP(ir, 2);
            return op_pc + 1;

        default:
            break;
    }
    return 0;
}

uint32_t
ropFF_32(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg = NULL;
    int     src_reg;
    int     sp_reg;

    if ((fetchdat & 0x38) != 0x00 && (fetchdat & 0x38) != 0x08 && (fetchdat & 0x38) != 0x10 && (fetchdat & 0x38) != 0x18 && (fetchdat & 0x38) != 0x20 && (fetchdat & 0x38) != 0x28 && (fetchdat & 0x38) != 0x30)
        return 0;

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0) {
        if (((fetchdat & 0x38) == 0x18) || ((fetchdat & 0x38) == 0x28)) /*CALL and JMP far*/
            return codegen_ud(ir);
        src_reg = IREG_32(fetchdat & 7);
    } else {
        /*CALL far: the cycles so far are charged before anything can fault,
          as they are before an interpreter call*/
        if ((fetchdat & 0x38) == 0x18)
            codegen_accumulate_flush(ir);
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        if (!(fetchdat & 0x30)) /*INC/DEC*/
            codegen_check_seg_write(block, ir, target_seg);
        else
            codegen_check_seg_read(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (((fetchdat & 0x38) == 0x18) || ((fetchdat & 0x38) == 0x28)) ? 5 : 3); /*CALL and JMP far: the whole pointer*/
        uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(target_seg), IREG_eaaddr);
        src_reg = IREG_temp0;
    }

    switch (fetchdat & 0x38) {
        case 0x00: /*INC*/
            rebuild_c(ir);
            codegen_flags_changed = 1;

            if ((fetchdat & 0xc0) == 0xc0) {
                uop_MOV(ir, IREG_flags_op1, src_reg);
                uop_ADD_IMM(ir, src_reg, src_reg, 1);
                uop_MOV(ir, IREG_flags_res, src_reg);
                uop_MOV_IMM(ir, IREG_flags_op2, 1);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_INC32);
            } else {
                uop_ADD_IMM(ir, IREG_temp1, src_reg, 1);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1);
                uop_MOV(ir, IREG_flags_op1, src_reg);
                uop_MOV(ir, IREG_flags_res, IREG_temp1);
                uop_MOV_IMM(ir, IREG_flags_op2, 1);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_INC32);
            }
            return op_pc + 1;

        case 0x08: /*DEC*/
            rebuild_c(ir);
            codegen_flags_changed = 1;

            if ((fetchdat & 0xc0) == 0xc0) {
                uop_MOV(ir, IREG_flags_op1, src_reg);
                uop_SUB_IMM(ir, src_reg, src_reg, 1);
                uop_MOV(ir, IREG_flags_res, src_reg);
                uop_MOV_IMM(ir, IREG_flags_op2, 1);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_DEC32);
            } else {
                uop_SUB_IMM(ir, IREG_temp1, src_reg, 1);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1);
                uop_MOV(ir, IREG_flags_op1, src_reg);
                uop_MOV(ir, IREG_flags_res, IREG_temp1);
                uop_MOV_IMM(ir, IREG_flags_op2, 1);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_DEC32);
            }
            return op_pc + 1;

        case 0x10: /*CALL*/
            if ((fetchdat & 0xc0) == 0xc0) {
                uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
                /*The target before the push: CALL SP/ESP jumps to its old value*/
                uop_MOV(ir, IREG_temp2, src_reg);
                src_reg = IREG_temp2;
            }
            sp_reg = LOAD_SP_WITH_OFFSET(ir, -4);
            CHECK_STACK_LIMITS(block, ir, sp_reg, 4, IREG_temp3);
            uop_MEM_STORE_IMM_32(ir, IREG_SS_base, sp_reg, op_pc + 1);
            SUB_SP(ir, 4);
            uop_MOV(ir, IREG_pc, src_reg);
            return -1;

        case 0x18: /*CALL far*/
            uop_MOV(ir, IREG_pc, src_reg);
            uop_MEM_LOAD_REG_OFFSET(ir, IREG_temp1_W, ireg_seg_base(target_seg), IREG_eaaddr, 4);
            if (call_far_rm(block, ir, 1, IREG_temp1_W, 0, op_pc + 1))
                return -1;
            uop_LOAD_FUNC_ARG_REG(ir, 0, IREG_temp1_W);
            uop_LOAD_FUNC_ARG_IMM(ir, 1, op_pc + 1);
            uop_CALL_FUNC(ir, call_far_func(block, 1));
            return -1;

        case 0x20: /*JMP*/
            uop_MOV(ir, IREG_pc, src_reg);
            return -1;

        case 0x28: /*JMP far*/
            uop_MOV(ir, IREG_pc, src_reg);
            uop_MEM_LOAD_REG_OFFSET(ir, IREG_temp1_W, ireg_seg_base(target_seg), IREG_eaaddr, 4);
            jmp_far(ir, IREG_temp1_W, 0, op_pc + 1);
            return -1;

        case 0x30: /*PUSH*/
            if ((fetchdat & 0xc0) == 0xc0)
                uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
            sp_reg = LOAD_SP_WITH_OFFSET(ir, -4);
            CHECK_STACK_LIMITS(block, ir, sp_reg, 4, IREG_temp3);
            uop_MEM_STORE_REG(ir, IREG_SS_base, sp_reg, src_reg);
            SUB_SP(ir, 4);
            return op_pc + 1;

        default:
            break;
    }
    return 0;
}

uint32_t
ropNOP(UNUSED(codeblock_t *block), UNUSED(ir_data_t *ir), UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    return op_pc;
}

uint32_t
ropCBW(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uop_MOVSX(ir, IREG_AX, IREG_AL);

    return op_pc;
}
uint32_t
ropCDQ(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uop_SAR_IMM(ir, IREG_EDX, IREG_EAX, 31);

    return op_pc;
}
uint32_t
ropCWD(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uop_SAR_IMM(ir, IREG_DX, IREG_AX, 15);

    return op_pc;
}
uint32_t
ropCWDE(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uop_MOVSX(ir, IREG_EAX, IREG_AX);

    return op_pc;
}

#define ropLxS(name, seg, end_block)                                                           \
    uint32_t rop##name##_16(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode),         \
                            uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)                 \
    {                                                                                          \
        x86seg *target_seg = NULL;                                                             \
        int     dest_reg   = (fetchdat >> 3) & 7;                                              \
                                                                                               \
        if ((fetchdat & 0xc0) == 0xc0)                                                         \
            return 0;                                                                          \
                                                                                               \
        codegen_mark_code_present(block, cs + op_pc, 1);                                       \
        codegen_accumulate_flush(ir); /*the cycles so far, before a load can fault*/           \
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                          \
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0); \
        codegen_check_seg_read(block, ir, target_seg);                                         \
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 3); /*the whole pointer*/         \
        uop_MEM_LOAD_REG(ir, IREG_temp0_W, ireg_seg_base(target_seg), (op_32 & 0x200) ? IREG_eaaddr : IREG_eaa16); \
        uop_MEM_LOAD_REG_OFFSET(ir, IREG_temp1_W, ireg_seg_base(target_seg), (op_32 & 0x200) ? IREG_eaaddr : IREG_eaa16, 2); \
        uop_LOAD_SEG(ir, seg, IREG_temp1_W);                                                   \
        uop_MOV(ir, IREG_16(dest_reg), IREG_temp0_W);                                          \
                                                                                               \
        if (end_block)                                                                         \
            CPU_BLOCK_END();                                                                   \
                                                                                               \
        return op_pc + 1;                                                                      \
    }                                                                                          \
    uint32_t rop##name##_32(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode),         \
                            uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)                 \
    {                                                                                          \
        x86seg *target_seg = NULL;                                                             \
        int     dest_reg   = (fetchdat >> 3) & 7;                                              \
                                                                                               \
        if ((fetchdat & 0xc0) == 0xc0)                                                         \
            return 0;                                                                          \
                                                                                               \
        codegen_mark_code_present(block, cs + op_pc, 1);                                       \
        codegen_accumulate_flush(ir); /*the cycles so far, before a load can fault*/           \
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                          \
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0); \
        codegen_check_seg_read(block, ir, target_seg);                                         \
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 5); /*the whole pointer*/         \
        uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(target_seg), (op_32 & 0x200) ? IREG_eaaddr : IREG_eaa16);              \
        uop_MEM_LOAD_REG_OFFSET(ir, IREG_temp1_W, ireg_seg_base(target_seg), (op_32 & 0x200) ? IREG_eaaddr : IREG_eaa16, 4);  \
        uop_LOAD_SEG(ir, seg, IREG_temp1_W);                                                   \
        uop_MOV(ir, IREG_32(dest_reg), IREG_temp0);                                            \
                                                                                               \
        if (end_block)                                                                         \
            CPU_BLOCK_END();                                                                   \
                                                                                               \
        return op_pc + 1;                                                                      \
    }

// clang-format off
ropLxS(LDS, &cpu_state.seg_ds, 0)
ropLxS(LES, &cpu_state.seg_es, 0)
ropLxS(LFS, &cpu_state.seg_fs, 0)
ropLxS(LGS, &cpu_state.seg_gs, 0)
ropLxS(LSS, &cpu_state.seg_ss, 1)
// clang-format on

uint32_t
ropCLC(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    call_flags_rebuild(ir, jit_flags_rebuild);
    uop_AND_IMM(ir, IREG_flags, IREG_flags, ~C_FLAG);
    return op_pc;
}
uint32_t
ropCMC(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    call_flags_rebuild(ir, jit_flags_rebuild);
    uop_XOR_IMM(ir, IREG_flags, IREG_flags, C_FLAG);
    return op_pc;
}
uint32_t
ropSTC(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    call_flags_rebuild(ir, jit_flags_rebuild);
    uop_OR_IMM(ir, IREG_flags, IREG_flags, C_FLAG);
    return op_pc;
}

uint32_t
ropCLD(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uop_AND_IMM(ir, IREG_flags, IREG_flags, ~D_FLAG);
    return op_pc;
}
uint32_t
ropSTD(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uop_OR_IMM(ir, IREG_flags, IREG_flags, D_FLAG);
    return op_pc;
}

/*Whether LAR takes a descriptor whose type and DPL are in desc (opLAR): not an
  interrupt or trap gate, and visible from the CPL and RPL unless it is a
  conforming code segment. A 286 has no recompiler*/
static int
lar_valid(uint32_t sel, uint32_t desc)
{
    const int dpl = (desc >> 13) & 3;

    if (!(desc & 0x1000) && !((0x1a3e >> ((desc >> 8) & 0xf)) & 1))
        return 0;
    return ((desc & 0x1c00) == 0x1c00) || ((dpl >= CPL) && (dpl >= (int) (sel & 3)));
}

/*LAR of the selector sel into register reg, 32-bit if bit 3 of it is set, as
  opLAR does it. Returns 1 if reading the descriptor faulted*/
static uint32_t
lar_run(uint32_t sel, uint32_t reg)
{
    const uint32_t limit = (sel & 4) ? ldt.limit : gdt.limit;
    const uint32_t addr  = ((sel & 4) ? ldt.base : gdt.base) + (sel & ~7) + 4;
    uint32_t       desc  = 0;
    int            valid;

    flags_rebuild();
    if (!(sel & 0xfffc)) {
        cpu_state.flags &= ~Z_FLAG;
        return 0;
    }
    valid = (sel | 7) <= limit;
    if (valid) {
        cpl_override = 1;
        /*One read does for both of opLAR's when it is aligned*/
        if (addr & 3) {
            desc = readmemw(0, addr);
            if (!cpu_state.abrt && lar_valid(sel, desc) && (reg & 8))
                desc = readmeml(0, addr);
        } else
            desc = readmeml(0, addr);
        cpl_override = 0;
        if (cpu_state.abrt)
            return 1;
        valid = lar_valid(sel, desc);
    }
    if (valid) {
        if (reg & 8)
            cpu_state.regs[reg & 7].l = desc & 0xffff00;
        else
            cpu_state.regs[reg & 7].w = desc & 0xff00;
        cpu_state.flags |= Z_FLAG;
    } else
        cpu_state.flags &= ~Z_FLAG;
    return 0;
}

uint32_t
ropLAR(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    const int dest_reg = (fetchdat >> 3) & 7;
    int       sel_reg;

    /*#UD in real and V86 mode*/
    if (!(msw & 1) || (cpu_state.eflags & VM_FLAG))
        return 0;

    codegen_mark_code_present(block, cs + op_pc, 1);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    if ((fetchdat & 0xc0) == 0xc0)
        sel_reg = IREG_16(fetchdat & 7);
    else {
        x86seg *target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);

        codegen_check_seg_read(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 1);
        uop_MEM_LOAD_REG(ir, IREG_temp0_W, ireg_seg_base(target_seg), IREG_eaaddr);
        sel_reg = IREG_temp0_W;
    }
    uop_LOAD_FUNC_ARG_REG(ir, 0, sel_reg);
    uop_LOAD_FUNC_ARG_IMM(ir, 1, dest_reg | ((op_32 & 0x100) ? 8 : 0));
    /*The registers stay loaded, but for the ones it can have changed*/
    uop_CALL_FUNC_RESULT_ORDERED(ir, IREG_temp1, lar_run);
    codegen_exit_on_one(ir, IREG_temp1);
    uop_MOV_REG_PTR(ir, IREG_32(dest_reg), &cpu_state.regs[dest_reg].l);
    uop_MOV_REG_PTR(ir, IREG_cycles, &cpu_state._cycles);
    uop_MOVZX_REG_PTR_16(ir, IREG_flags, &cpu_state.flags);
    uop_MOV_IMM(ir, IREG_flags_op, FLAGS_UNKNOWN);
    codegen_flags_unknown_from(ir);

    return op_pc + 1;
}

uint32_t
ropPREFETCH(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    if ((fetchdat & 0xc0) == 0xc0)
        return 0;

    codegen_mark_code_present(block, cs + op_pc, 1);
    codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
    return op_pc + 1;
}

/*EMMS: the same checks and state change as FEMMS, in the same helper*/
uint32_t
ropEMMS(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    uop_CALL_FUNC_RESULT(ir, IREG_temp0, codegen_femms);
    uop_CMP_IMM_JZ(ir, IREG_temp0, 1, codegen_exit_rout);

    codegen_mmx_entered = 0;
    codegen_fpu_entered = 0;
    return op_pc;
}

uint32_t
ropFEMMS(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    uop_CALL_FUNC_RESULT(ir, IREG_temp0, codegen_femms);
    uop_CMP_IMM_JZ(ir, IREG_temp0, 1, codegen_exit_rout);

    codegen_mmx_entered = 0;
    codegen_fpu_entered = 0;
    return op_pc;
}

/* Blocks are keyed on protected mode but not on CPL or IOPL, so outside
   real mode the privilege check has to run with the block. CPL > IOPL takes
   the interpreter's CLI/STI, which raises #GP(0) or updates VIF under
   VME/PVI; Windows relies on that fault to virtualize IF. */
static uint32_t
ropCLI_STI(ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int set)
{
    if (cpu_cur_status & CPU_STATUS_PMODE) {
        int jump_uop;

        codegen_accumulate_flush(ir);
        uop_MOVZX_REG_PTR_8(ir, IREG_temp0, &cpu_state.seg_cs.access);
        uop_SHR_IMM(ir, IREG_temp0, IREG_temp0, 5);
        uop_AND_IMM(ir, IREG_temp0, IREG_temp0, 3);
        uop_MOVZX(ir, IREG_temp1, IREG_flags);
        uop_SHR_IMM(ir, IREG_temp1, IREG_temp1, 12);
        uop_AND_IMM(ir, IREG_temp1, IREG_temp1, 3);
        jump_uop = uop_CMP_JBE_DEST(ir, IREG_temp0, IREG_temp1);

        uop_MOV_IMM(ir, IREG_pc, op_pc);
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        uop_CALL_INSTRUCTION_FUNC(ir, x86_dynarec_opcodes[(opcode | op_32) & 0x3ff], fetchdat);
        if (cpu_debug_regs_486)
            uop_CALL_FUNC(ir, dynarec_rf_after_op);
        uop_JMP(ir, codegen_exit_rout);
        codegen_exit_stamp(ir, 1);
        uop_set_jump_dest(ir, jump_uop);
    }

    if (set)
        uop_OR_IMM(ir, IREG_flags, IREG_flags, I_FLAG);
    else
        uop_AND_IMM(ir, IREG_flags, IREG_flags, ~I_FLAG);

    return op_pc;
}

uint32_t
ropCLI(UNUSED(codeblock_t *block), ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return ropCLI_STI(ir, opcode, fetchdat, op_32, op_pc, 0);
}
uint32_t
ropSTI(UNUSED(codeblock_t *block), ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    /*Passing REG_VERSION_MAX would end the block right behind the STI, where
      no interrupt may come: the interpreter's writes none of these*/
    if ((reg_last_version[IREG_GET_REG(IREG_temp0)] + 3 > REG_VERSION_MAX) || (reg_last_version[IREG_GET_REG(IREG_temp1)] + 3 > REG_VERSION_MAX) ||
        (reg_last_version[IREG_GET_REG(IREG_flags)] + 1 > REG_VERSION_MAX))
        return 0;

    return ropCLI_STI(ir, opcode, fetchdat, op_32, op_pc, 1);
}

uint32_t
ropBSWAP(UNUSED(codeblock_t *block), ir_data_t *ir, uint8_t opcode, UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc)
{
#ifndef CODEGEN_BACKEND_HAS_INT_UOPS
    return 0;
#endif
    if (op_32 & 0x100)
        uop_BSWAP(ir, IREG_32(opcode & 7), IREG_32(opcode & 7));
    else if (cpu_s->cpu_type == CPU_Cx5x86) {
        uop_BSWAP(ir, IREG_temp0, IREG_32(opcode & 7));
        uop_MOV(ir, IREG_16(opcode & 7), IREG_temp0_W);
    } else
        uop_MOV_IMM(ir, IREG_16(opcode & 7), 0);
    return op_pc;
}

uint32_t
ropLAHF(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    if (!codegen_flags_rebuild_known(ir, 0))
        uop_CALL_FUNC(ir, jit_flags_rebuild);
    uop_MOVZX(ir, IREG_temp0, IREG_flags);
    uop_MOV(ir, IREG_AH, IREG_temp0_B);
    return op_pc;
}
uint32_t
ropSAHF(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    if (!codegen_flags_rebuild_known(ir, 0))
        uop_CALL_FUNC(ir, jit_flags_rebuild_v);
    uop_MOVZX(ir, IREG_temp0, IREG_AH);
    uop_AND_IMM(ir, IREG_temp0, IREG_temp0, 0xd5);
    uop_OR_IMM(ir, IREG_temp0, IREG_temp0, 0x02);
    uop_AND_IMM(ir, IREG_flags, IREG_flags, 0xff00);
    uop_OR(ir, IREG_flags, IREG_flags, IREG_temp0_W);
    codegen_flags_unknown_from(ir);
    return op_pc;
}

/*BSF and BSR. As the interpreter does it: the flags are rebuilt, ZF says
  whether the source was zero, the destination keeps its value if it was,
  and the other flags keep what they were.*/
static uint32_t
bs_common(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int size32, int reverse)
{
    int dest_reg = (fetchdat >> 3) & 7;
    int src;

#ifndef CODEGEN_BACKEND_HAS_INT_UOPS
    return 0;
#endif
    codegen_mark_code_present(block, cs + op_pc, 1);
    if (!codegen_flags_rebuild_known(ir, 0))
        uop_CALL_FUNC(ir, jit_flags_rebuild);

    if ((fetchdat & 0xc0) == 0xc0) {
        if (size32)
            src = IREG_32(fetchdat & 7);
        else {
            uop_MOVZX(ir, IREG_temp0, IREG_16(fetchdat & 7));
            src = IREG_temp0;
        }
    } else {
        x86seg *target_seg;

        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        codegen_check_seg_read(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, size32 ? 3 : 1);
        if (size32)
            uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(target_seg), IREG_eaaddr);
        else {
            uop_MEM_LOAD_REG(ir, IREG_temp0_W, ireg_seg_base(target_seg), IREG_eaaddr);
            uop_MOVZX(ir, IREG_temp0, IREG_temp0_W);
        }
        src = IREG_temp0;
    }

    /*ZF first: the source may be the destination*/
    uop_TEST_SET(ir, IREG_temp3, src, UOP_CC_Z);
    if (size32) {
        if (reverse)
            uop_BSR(ir, IREG_32(dest_reg), src, IREG_32(dest_reg));
        else
            uop_BSF(ir, IREG_32(dest_reg), src, IREG_32(dest_reg));
    } else {
        uop_MOVZX(ir, IREG_temp1, IREG_16(dest_reg));
        if (reverse)
            uop_BSR(ir, IREG_temp2, src, IREG_temp1);
        else
            uop_BSF(ir, IREG_temp2, src, IREG_temp1);
        uop_MOV(ir, IREG_16(dest_reg), IREG_temp2_W);
    }
    uop_SHL_IMM(ir, IREG_temp3, IREG_temp3, 6);
    uop_AND_IMM(ir, IREG_flags, IREG_flags, (uint16_t) ~Z_FLAG);
    uop_OR(ir, IREG_flags, IREG_flags, IREG_temp3_W);

    return op_pc + 1;
}

uint32_t
ropBSF_w(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return bs_common(block, ir, fetchdat, op_32, op_pc, 0, 0);
}
uint32_t
ropBSF_l(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return bs_common(block, ir, fetchdat, op_32, op_pc, 1, 0);
}
uint32_t
ropBSR_w(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return bs_common(block, ir, fetchdat, op_32, op_pc, 0, 1);
}
uint32_t
ropBSR_l(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return bs_common(block, ir, fetchdat, op_32, op_pc, 1, 1);
}

/*BT, BTS, BTR and BTC. As in the interpreter, the flags are rebuilt and
  only CF changes. A bit offset in a register is signed and, with a memory
  operand, moves the address by whole operands; an immediate one, or any
  offset with a register operand, is taken modulo the operand size.*/
enum {
    BIT_TEST,
    BIT_SET,
    BIT_RESET,
    BIT_COMPLEMENT
};

static uint32_t
bit_common(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int kind, int is32, int imm_form)
{
    x86seg *target_seg = NULL;
    int     bit_reg    = (fetchdat >> 3) & 7;
    int     mask       = is32 ? 31 : 15;
    int     is_reg     = (fetchdat & 0xc0) == 0xc0;
    uint8_t imm        = 0;

    codegen_mark_code_present(block, cs + op_pc, 1);
    if (!codegen_flags_rebuild_known(ir, 0))
        uop_CALL_FUNC(ir, jit_flags_rebuild);
    if (!is_reg) {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
    }

    if (is_reg) {
        if (is32)
            uop_MOV(ir, IREG_temp0, IREG_32(fetchdat & 7));
        else
            uop_MOVZX(ir, IREG_temp0, IREG_16(fetchdat & 7));
    } else {
        if (!imm_form) {
            if (is32) {
                uop_SAR_IMM(ir, IREG_temp1, IREG_32(bit_reg), 5);
                uop_SHL_IMM(ir, IREG_temp1, IREG_temp1, 2);
            } else {
                uop_MOVSX(ir, IREG_temp1, IREG_16(bit_reg));
                uop_SAR_IMM(ir, IREG_temp1, IREG_temp1, 4);
                uop_SHL_IMM(ir, IREG_temp1, IREG_temp1, 1);
            }
            uop_ADD(ir, IREG_eaaddr, IREG_eaaddr, IREG_temp1);
            if (!(op_32 & 0x200)) /*16-bit addressing wraps*/
                uop_AND_IMM(ir, IREG_eaaddr, IREG_eaaddr, 0xffff);
        }
        if (kind == BIT_TEST)
            codegen_check_seg_read(block, ir, target_seg);
        else
            codegen_check_seg_write(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, is32 ? 3 : 1);
        if (is32)
            uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(target_seg), IREG_eaaddr);
        else {
            uop_MEM_LOAD_REG(ir, IREG_temp3_W, ireg_seg_base(target_seg), IREG_eaaddr);
            uop_MOVZX(ir, IREG_temp0, IREG_temp3_W);
        }
    }
    /*The interpreter fetches the bit offset after it reads the operand*/
    if (imm_form) {
        imm = fastreadb(cs + op_pc + 1) & mask;
        codegen_mark_code_present(block, cs + op_pc + 1, 1);
    }

    /*CF = the bit*/
    if (imm_form) {
        if (imm)
            uop_SHR_IMM(ir, IREG_temp2, IREG_temp0, imm);
        else
            uop_MOV(ir, IREG_temp2, IREG_temp0);
    } else {
        uop_AND_IMM(ir, IREG_temp1, IREG_32(bit_reg), mask);
        uop_SHR(ir, IREG_temp2, IREG_temp0, IREG_temp1);
    }
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 1);
    uop_AND_IMM(ir, IREG_flags, IREG_flags, ~C_FLAG);
    uop_OR(ir, IREG_flags, IREG_flags, IREG_temp2_W);

    if (kind != BIT_TEST) {
        if (imm_form) {
            if (kind == BIT_SET)
                uop_OR_IMM(ir, IREG_temp0, IREG_temp0, 1u << imm);
            else if (kind == BIT_RESET)
                uop_AND_IMM(ir, IREG_temp0, IREG_temp0, ~(1u << imm));
            else
                uop_XOR_IMM(ir, IREG_temp0, IREG_temp0, 1u << imm);
        } else {
            uop_MOV_IMM(ir, IREG_temp2, 1);
            uop_SHL(ir, IREG_temp2, IREG_temp2, IREG_temp1);
            if (kind == BIT_SET)
                uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp2);
            else if (kind == BIT_RESET) {
                uop_XOR_IMM(ir, IREG_temp2, IREG_temp2, 0xffffffff);
                uop_AND(ir, IREG_temp0, IREG_temp0, IREG_temp2);
            } else
                uop_XOR(ir, IREG_temp0, IREG_temp0, IREG_temp2);
        }

        if (is_reg) {
            if (is32)
                uop_MOV(ir, IREG_32(fetchdat & 7), IREG_temp0);
            else
                uop_MOV(ir, IREG_16(fetchdat & 7), IREG_temp0_W);
        } else {
            if (is32)
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0);
            else
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0_W);
        }
    }

    return op_pc + (imm_form ? 2 : 1);
}

#define ROP_BIT(name, kind)                                                                                                         \
    uint32_t rop##name##_w_r(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc) \
    {                                                                                                                               \
        return bit_common(block, ir, fetchdat, op_32, op_pc, kind, 0, 0);                                                           \
    }                                                                                                                               \
    uint32_t rop##name##_l_r(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc) \
    {                                                                                                                               \
        return bit_common(block, ir, fetchdat, op_32, op_pc, kind, 1, 0);                                                           \
    }

// clang-format off
ROP_BIT(BT,  BIT_TEST)
ROP_BIT(BTS, BIT_SET)
ROP_BIT(BTR, BIT_RESET)
ROP_BIT(BTC, BIT_COMPLEMENT)
// clang-format on

/*0F BA: /4 BT, /5 BTS, /6 BTR, /7 BTC with an immediate; /0-/3 are #UD*/
uint32_t
ropBA_w(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    if (!(fetchdat & 0x20))
        return 0;
    return bit_common(block, ir, fetchdat, op_32, op_pc, (fetchdat >> 3) & 3, 0, 1);
}
uint32_t
ropBA_l(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    if (!(fetchdat & 0x20))
        return 0;
    return bit_common(block, ir, fetchdat, op_32, op_pc, (fetchdat >> 3) & 3, 1, 1);
}

/*XADD and CMPXCHG, for byte, word and dword operands. Every value is taken
  zero-extended into a 32-bit temporary, so the register and memory forms,
  and an r/m register that is also the other operand, all go the same way.*/
static int
ireg_sized(int reg, int size)
{
    return (size == 8) ? IREG_8(reg) : ((size == 16) ? IREG_16(reg) : IREG_32(reg));
}
static int
temp_sized(int n, int size)
{
    static const int temps[4][3] = {
        {IREG_temp0_B, IREG_temp0_W, IREG_temp0},
        { IREG_temp1_B, IREG_temp1_W, IREG_temp1},
        { IREG_temp2_B, IREG_temp2_W, IREG_temp2},
        { IREG_temp3_B, IREG_temp3_W, IREG_temp3}
    };
    return temps[n][(size == 8) ? 0 : ((size == 16) ? 1 : 2)];
}
static const int temp_l[4] = { IREG_temp0, IREG_temp1, IREG_temp2, IREG_temp3 };

/*temp n = the register, zero-extended*/
static void
load_zx(ir_data_t *ir, int n, int reg, int size)
{
    if (size == 32)
        uop_MOV(ir, temp_l[n], IREG_32(reg));
    else
        uop_MOVZX(ir, temp_l[n], ireg_sized(reg, size));
}
static void
set_flags_res(ir_data_t *ir, int n, int size)
{
    if (size == 32)
        uop_MOV(ir, IREG_flags_res, temp_l[n]);
    else
        uop_MOVZX(ir, IREG_flags_res, temp_sized(n, size));
}

/*The destination: r/m into temp0 (zero-extended); target_seg is set for a
  memory operand, NULL for a register*/
static x86seg *
xchg_dest_load(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t *op_pc, int size)
{
    x86seg *target_seg = NULL;

    if ((fetchdat & 0xc0) == 0xc0)
        load_zx(ir, 0, fetchdat & 7, size);
    else {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, op_pc, op_32, 0);
        codegen_check_seg_write(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size / 8) - 1);
        if (size == 32)
            uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(target_seg), IREG_eaaddr);
        else {
            uop_MEM_LOAD_REG(ir, temp_sized(3, size), ireg_seg_base(target_seg), IREG_eaaddr);
            uop_MOVZX(ir, IREG_temp0, temp_sized(3, size));
        }
    }
    return target_seg;
}
/*r/m = temp n*/
static void
xchg_dest_store(ir_data_t *ir, uint32_t fetchdat, x86seg *target_seg, int n, int size)
{
    if (!target_seg)
        uop_MOV(ir, ireg_sized(fetchdat & 7, size), temp_sized(n, size));
    else
        uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, temp_sized(n, size));
}

static uint32_t
xadd_common(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int size)
{
    int     src_reg = (fetchdat >> 3) & 7;
    x86seg *target_seg;

    codegen_mark_code_present(block, cs + op_pc, 1);
    target_seg = xchg_dest_load(block, ir, fetchdat, op_32, &op_pc, size);
    load_zx(ir, 1, src_reg, size);
    uop_ADD(ir, IREG_temp2, IREG_temp1, IREG_temp0);

    /*SRC <- DEST, then DEST <- TEMP: with one register as both, the sum
      stays. The memory form stores first, so a fault leaves the register*/
    if (!target_seg) {
        uop_MOV(ir, ireg_sized(src_reg, size), temp_sized(0, size));
        xchg_dest_store(ir, fetchdat, target_seg, 2, size);
    } else {
        xchg_dest_store(ir, fetchdat, target_seg, 2, size);
        uop_MOV(ir, ireg_sized(src_reg, size), temp_sized(0, size));
    }

    uop_MOV(ir, IREG_flags_op1, IREG_temp1);
    uop_MOV(ir, IREG_flags_op2, IREG_temp0);
    set_flags_res(ir, 2, size);
    uop_MOV_IMM(ir, IREG_flags_op, (size == 8) ? FLAGS_ADD8 : ((size == 16) ? FLAGS_ADD16 : FLAGS_ADD32));
    codegen_flags_changed = 1;

    return op_pc + 1;
}

/*Branchless: the destination is written either way (the source on a match,
  its own value back otherwise), and the accumulator ends up holding the old
  destination in both cases.*/
static uint32_t
cmpxchg_common(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int size)
{
    int     src_reg = (fetchdat >> 3) & 7;
    x86seg *target_seg;

#ifndef CODEGEN_BACKEND_HAS_INT_UOPS
    return 0;
#endif
    codegen_mark_code_present(block, cs + op_pc, 1);
    target_seg = xchg_dest_load(block, ir, fetchdat, op_32, &op_pc, size);
    load_zx(ir, 1, 0, size);       /*the accumulator*/
    load_zx(ir, 2, src_reg, size); /*the source*/

    /*temp3 = all ones on a match, else 0; temp2 = the value to write*/
    uop_CMP_SET(ir, IREG_temp3, IREG_temp1, IREG_temp0, UOP_CC_Z);
    uop_SHL_IMM(ir, IREG_temp3, IREG_temp3, 31);
    uop_SAR_IMM(ir, IREG_temp3, IREG_temp3, 31);
    uop_XOR(ir, IREG_temp2, IREG_temp2, IREG_temp0);
    uop_AND(ir, IREG_temp2, IREG_temp2, IREG_temp3);
    uop_XOR(ir, IREG_temp2, IREG_temp2, IREG_temp0);

    if (!target_seg) {
        /*The accumulator first: with r/m the accumulator itself, the source wins*/
        uop_MOV(ir, ireg_sized(0, size), temp_sized(0, size));
        xchg_dest_store(ir, fetchdat, target_seg, 2, size);
    } else {
        /*The store first: if it faults the accumulator keeps its value*/
        xchg_dest_store(ir, fetchdat, target_seg, 2, size);
        uop_MOV(ir, ireg_sized(0, size), temp_sized(0, size));
    }

    /*Flags as CMP accumulator, destination*/
    uop_MOV(ir, IREG_flags_op1, IREG_temp1);
    uop_MOV(ir, IREG_flags_op2, IREG_temp0);
    uop_SUB(ir, IREG_temp3, IREG_temp1, IREG_temp0);
    set_flags_res(ir, 3, size);
    uop_MOV_IMM(ir, IREG_flags_op, (size == 8) ? FLAGS_SUB8 : ((size == 16) ? FLAGS_SUB16 : FLAGS_SUB32));
    codegen_flags_changed = 1;

    return op_pc + 1;
}

uint32_t
ropXADD_b(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return xadd_common(block, ir, fetchdat, op_32, op_pc, 8);
}
uint32_t
ropXADD_w(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return xadd_common(block, ir, fetchdat, op_32, op_pc, 16);
}
uint32_t
ropXADD_l(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return xadd_common(block, ir, fetchdat, op_32, op_pc, 32);
}
uint32_t
ropCMPXCHG_b(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return cmpxchg_common(block, ir, fetchdat, op_32, op_pc, 8);
}
uint32_t
ropCMPXCHG_w(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return cmpxchg_common(block, ir, fetchdat, op_32, op_pc, 16);
}
uint32_t
ropCMPXCHG_l(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return cmpxchg_common(block, ir, fetchdat, op_32, op_pc, 32);
}

/*WAIT/FWAIT: #NM with CR0.MP and CR0.TS both set, else nothing, as the
  interpreter's opWAIT without softfloat (which also checks pending x87
  exceptions, and is left to the interpreter)*/
uint32_t
ropWAIT(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    int jump_uop;

    if (fpu_softfloat)
        return 0;

    codegen_mmx_to_x87(ir);
    /*As on the interpreter path, the cycles so far are charged before WAIT
      can fault*/
    codegen_accumulate_flush(ir);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    uop_MOV_REG_PTR(ir, IREG_temp0, &cr0);
    uop_AND_IMM(ir, IREG_temp0, IREG_temp0, 0xa);
    jump_uop = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp0, 0xa);
    uop_LOAD_FUNC_ARG_IMM(ir, 0, 7);
    uop_CALL_FUNC(ir, x86_int);
    uop_JMP(ir, codegen_exit_rout);
    codegen_exit_stamp(ir, EXIT_FAULT_HELD);
    uop_set_jump_dest(ir, jump_uop);
    /* WAIT is where a pending unmasked exception is reported, as the
       interpreter's WAIT does it: #MF, or FERR# and the wait for IRQ 13.
       With ES clear the helper only clears fpu_ignne, so it is called when
       either is set */
    uop_MOVZX(ir, IREG_temp0, IREG_NPXS);
    uop_AND_IMM(ir, IREG_temp0, IREG_temp0, FPU_SW_Summary);
    uop_MOV_REG_PTR(ir, IREG_temp1, &fpu_ignne);
    uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp1);
    jump_uop = uop_CMP_IMM_JZ_DEST(ir, IREG_temp0, 0);
    uop_CALL_FUNC_RESULT(ir, IREG_temp3, x87_legacy_pending);
    uop_CMP_IMM_JZ(ir, IREG_temp3, 1, codegen_exit_rout);
    uop_set_jump_dest(ir, jump_uop);

    return op_pc;
}

/*The 0F 01 group, as the interpreter's op0F01_common. SGDT and SIDT, and
  LGDT and LIDT (#GP(0) in V86 mode and outside CPL 0 in protected mode), go
  through dynarec_dtr, which makes the operand accesses and writes the
  register in the op's order; the descriptor-table registers are not in the
  block key, so the block goes on. SMSW and INVLPG are compiled. The register
  forms of SGDT, SIDT, LGDT, LIDT and INVLPG, reg 5, and INVLPG before the 486
  are #UD, raised before any operand access. LMSW, with the privilege test of
  LGDT, writes the MSW through dynarec_lmsw. In real mode it can set PE, which
  is in the block key, so the block ends after it; it can change EM and TS,
  which the compiled FPU entry state assumes, so the next x87 or MMX
  instruction checks them again.*/
static uint32_t
rop0F01_common(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    const uint32_t reg        = fetchdat & 0x38;
    x86seg        *target_seg = NULL;
    int            seg_nr;

    codegen_mark_code_present(block, cs + op_pc, 1);
    /*The op's fetch_ea comes first: its displacement's walk, then every test*/
    if ((fetchdat & 0xc0) != 0xc0)
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
    if ((reg == 0x28) || ((reg == 0x38) && !is486 && !isibm486) || (((fetchdat & 0xc0) == 0xc0) && (reg != 0x20) && (reg != 0x30)))
        return codegen_ud(ir);

    codegen_accumulate_flush(ir);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);

    if (reg == 0x20) {
        /*SMSW: the MSW with the bits that read as set on this CPU; the register
          form writes the low word whatever the operand size*/
        uop_MOVZX_REG_PTR_16(ir, IREG_temp0, &msw);
        uop_OR_IMM(ir, IREG_temp0, IREG_temp0, (is486 || isibm486) ? 0x10 : ((is386 && !cpu_16bitbus) ? 0xffe0 : 0xfff0));
        if ((fetchdat & 0xc0) == 0xc0)
            uop_MOV(ir, IREG_16(fetchdat & 7), IREG_temp0_W);
        else {
            codegen_check_seg_write(block, ir, target_seg);
            CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 1);
            uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0_W);
        }
        return op_pc + 1;
    }

    if (reg >= 0x10) {
        /*LGDT, LIDT, LMSW and INVLPG are #GP(0) in V86 mode, where no such
          block is kept (the compile pass faults too), and outside CPL 0 in
          protected mode, read as the block runs. In real mode none is, VM
          set or not*/
        if ((cr0 & 1) && (cpu_state.eflags & VM_FLAG)) {
            uop_JMP(ir, codegen_gpf_rout);
            codegen_exit_stamp(ir, EXIT_FAULT_HELD);
            return -1;
        }
        if (cr0 & 1) {
            uop_MOVZX_REG_PTR_8(ir, IREG_temp0, &cpu_state.seg_cs.access);
            uop_AND_IMM(ir, IREG_temp0, IREG_temp0, 0x60);
            uop_MOV_IMM(ir, IREG_temp1, 0);
            uop_CMP_JNBE(ir, IREG_temp0, IREG_temp1, codegen_gpf_rout);
        }
    }

    if (reg == 0x30) {
        if ((fetchdat & 0xc0) == 0xc0)
            uop_LOAD_FUNC_ARG_REG(ir, 0, IREG_16(fetchdat & 7));
        else {
            if (target_seg != &cpu_state.seg_cs) /*the op tests for the null selector only: an execute-only CS is read*/
                codegen_check_seg_read(block, ir, target_seg);
            CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 1);
            uop_MEM_LOAD_REG(ir, IREG_temp0_W, ireg_seg_base(target_seg), IREG_eaaddr);
            uop_LOAD_FUNC_ARG_REG(ir, 0, IREG_temp0_W);
        }
        uop_CALL_FUNC(ir, dynarec_lmsw);
        codegen_fpu_sf_reset();
        codegen_fpu_entered = 0;
        codegen_mmx_entered = 0;
        if (!(cr0 & 1))
            CPU_BLOCK_END();
        return op_pc + 1;
    }

    if (reg == 0x38) {
        /*INVLPG: the address is not used, as in the op. The flush can remap
          the page the block runs from: the next block is looked up through
          the tables*/
        uop_CALL_FUNC(ir, flushmmucache_pc);
        uop_CALL_FUNC(ir, flushmmucache_nopc);
        CPU_BLOCK_END();
        return op_pc + 1;
    }

    if (reg < 0x10)
        codegen_check_seg_write(block, ir, target_seg);
    else if (target_seg != &cpu_state.seg_cs) /*the op tests for the null selector only: an execute-only CS is read*/
        codegen_check_seg_read(block, ir, target_seg);
    if (target_seg == &cpu_state.seg_es)
        seg_nr = 0;
    else if (target_seg == &cpu_state.seg_cs)
        seg_nr = 1;
    else if (target_seg == &cpu_state.seg_ss)
        seg_nr = 2;
    else if (target_seg == &cpu_state.seg_ds)
        seg_nr = 3;
    else if (target_seg == &cpu_state.seg_fs)
        seg_nr = 4;
    else
        seg_nr = 5;
    uop_LOAD_FUNC_ARG_IMM(ir, 0, reg | (op_32 & 0x100) | (seg_nr << 9));
    uop_CALL_FUNC_RESULT(ir, IREG_temp0, dynarec_dtr);
    uop_CMP_IMM_JZ(ir, IREG_temp0, 1, codegen_exit_rout);

    return op_pc + 1;
}

uint32_t
rop0F01_16(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop0F01_common(block, ir, fetchdat, op_32, op_pc);
}
uint32_t
rop0F01_32(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop0F01_common(block, ir, fetchdat, op_32, op_pc);
}

/*MOV r32,CRx, MOV CRx,r32, MOV r32,DRx and MOV DRx,r32 (0F 20-23), as the
  interpreter's opMOV_r_CRx, opMOV_CRx_r, opMOV_r_DRx and opMOV_DRx_r, for
  either operand size. The register is the r/m field whatever the mod; with
  a mod other than 3 the ops' fetch_ea decodes a memory operand they never
  use, which takes its bytes into the length. All four are #GP(0) in
  protected mode outside CPL 0, read as the block runs, before anything
  else, and the control register forms with VM set too. VM is read as the
  block runs as well, with CPL, so the test does not lean on the block's
  key. In real mode none is #GP, VM set or not. The debug register forms
  (dr) then raise general detect's #DB with DR6.BD under the 486 debug
  registers option, before the EA.*/
static void
rop0F20_23_head(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t *op_pc, int dr)
{
    codegen_mark_code_present(block, cs + *op_pc, 1);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);

    if (cr0 & 1) {
        uop_MOVZX_REG_PTR_8(ir, IREG_temp0, &cpu_state.seg_cs.access);
        uop_AND_IMM(ir, IREG_temp0, IREG_temp0, 0x60);
        if (!dr) {
            uop_MOVZX(ir, IREG_temp1, IREG_eflags);
            uop_AND_IMM(ir, IREG_temp1, IREG_temp1, VM_FLAG);
            uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp1);
        }
        uop_MOV_IMM(ir, IREG_temp1, 0);
        uop_CMP_JNBE(ir, IREG_temp0, IREG_temp1, codegen_gpf_rout);
    }
    if (dr && cpu_debug_regs_486) {
        uop_CALL_FUNC_RESULT(ir, IREG_temp0, dynarec_mov_drx_gd);
        uop_CMP_IMM_JZ(ir, IREG_temp0, 1, codegen_exit_rout);
    }
    if ((fetchdat & 0xc0) != 0xc0)
        codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, op_pc, op_32, 0);
}

/*CR0 with ET, and on the 386 the bits that read as set. Compiled code never
  runs while a PG change is pending (cpu_flush_pending), whose PG the op's
  read inverts. CR1, CR5-CR7, and CR4 on a CPU without it, are #UD.*/
uint32_t
rop0F20(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    const int dest_reg = IREG_32(fetchdat & 7);

    rop0F20_23_head(block, ir, fetchdat, op_32, &op_pc, 0);

    switch (fetchdat & 0x38) {
        case 0x00:
            uop_MOV_REG_PTR(ir, dest_reg, &cr0);
            uop_OR_IMM(ir, dest_reg, dest_reg, (is486 || isibm486) ? 0x10 : (is386 ? 0x7fffffe0 : 0x7ffffff0));
            break;
        case 0x10:
            uop_MOV_REG_PTR(ir, dest_reg, &cr2);
            break;
        case 0x18:
            uop_MOV_REG_PTR(ir, dest_reg, &cr3);
            break;
        case 0x20:
            if (!cpu_has_feature(CPU_FEATURE_CR4))
                return codegen_ud(ir);
            uop_MOV_REG_PTR(ir, dest_reg, &cr4);
            break;
        default:
            return codegen_ud(ir);
    }

    return op_pc + 1;
}

/*The tests the op makes before a write in IR: cpu_cr0_invalid() (PG without
  PE; NW without CD on the CPUs that function rejects it for, a fixed answer
  per CPU) and the CR4 bits this CPU neither has nor ignores. The writes go
  through the dynarec_mov_cr routines, which answer 1 for the #GP of a
  failed PDPTE load. MOV CR0 can change PE, which the block is keyed on, the
  paging, CD, which the loop tests before it runs a block, and MP, EM and
  TS, which the compiled FPU entry assumes: the block ends after every one,
  as after the hand-over. MOV CR3, and MOV CR4 when it changes PSE, PAE or
  PGE, flush the translations and can remap the page the block runs from,
  which the lookup checks only at a block's start: the block ends after
  them too, after every MOV CR4 since the write is not known here.*/
uint32_t
rop0F22(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    const int src_reg = IREG_32(fetchdat & 7);

    rop0F20_23_head(block, ir, fetchdat, op_32, &op_pc, 0);

    switch (fetchdat & 0x38) {
        case 0x00:
            uop_AND_IMM(ir, IREG_temp0, src_reg, 0x80000001);
            uop_CMP_IMM_JZ(ir, IREG_temp0, 0x80000000, codegen_gpf_rout);
            if (cpu_cr0_invalid(0x20000000)) {
                uop_AND_IMM(ir, IREG_temp0, src_reg, 0x60000000);
                uop_CMP_IMM_JZ(ir, IREG_temp0, 0x20000000, codegen_gpf_rout);
            }
            uop_LOAD_FUNC_ARG_IMM(ir, 0, fetchdat & 7);
            uop_CALL_FUNC_RESULT(ir, IREG_temp0, dynarec_mov_cr0);
            uop_CMP_IMM_JZ(ir, IREG_temp0, 1, codegen_gpf_rout);
            codegen_fpu_entered = 0;
            codegen_mmx_entered = 0;
            CPU_BLOCK_END();
            break;
        case 0x10:
            uop_LOAD_FUNC_ARG_IMM(ir, 0, fetchdat & 7);
            uop_CALL_FUNC(ir, dynarec_mov_cr2);
            break;
        case 0x18:
            uop_LOAD_FUNC_ARG_IMM(ir, 0, fetchdat & 7);
            uop_CALL_FUNC_RESULT(ir, IREG_temp0, dynarec_mov_cr3);
            uop_CMP_IMM_JZ(ir, IREG_temp0, 1, codegen_gpf_rout);
            CPU_BLOCK_END();
            break;
        case 0x20:
            if (!cpu_has_feature(CPU_FEATURE_CR4))
                return codegen_ud(ir);
            if ((uint32_t) ~(cpu_CR4_mask | cpu_CR4_ignore)) {
                uop_AND_IMM(ir, IREG_temp0, src_reg, (uint32_t) ~(cpu_CR4_mask | cpu_CR4_ignore));
                uop_MOV_IMM(ir, IREG_temp1, 0);
                uop_CMP_JNBE(ir, IREG_temp0, IREG_temp1, codegen_gpf_rout);
            }
            uop_LOAD_FUNC_ARG_IMM(ir, 0, fetchdat & 7);
            uop_CALL_FUNC_RESULT(ir, IREG_temp0, dynarec_mov_cr4);
            uop_CMP_IMM_JZ(ir, IREG_temp0, 1, codegen_gpf_rout);
            CPU_BLOCK_END();
            break;
        default:
            return codegen_ud(ir);
    }

    return op_pc + 1;
}

/*The debug registers through dynarec_mov_drx, which raises the #UD of DR4
  and DR5 with CR4.DE itself and answers 1: the block is left then, as after
  general detect's #DB (the head's). With the 486 debug register option a
  write can arm or disarm a breakpoint, which the loop checks before each
  block: the block ends after it, as after the op.*/
static uint32_t
rop0F21_23(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int write)
{
    rop0F20_23_head(block, ir, fetchdat, op_32, &op_pc, 1);

    uop_LOAD_FUNC_ARG_IMM(ir, 0, ((fetchdat >> 3) & 7) | ((fetchdat & 7) << 3) | (write ? 0x40 : 0));
    uop_CALL_FUNC_RESULT(ir, IREG_temp0, dynarec_mov_drx);
    uop_CMP_IMM_JZ(ir, IREG_temp0, 1, codegen_exit_rout);
    if (write && cpu_debug_regs_486)
        CPU_BLOCK_END();

    return op_pc + 1;
}

uint32_t
rop0F21(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop0F21_23(block, ir, fetchdat, op_32, op_pc, 0);
}
uint32_t
rop0F23(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop0F21_23(block, ir, fetchdat, op_32, op_pc, 1);
}

/*ARPL, as the interpreter's opARPL: #UD in real and V86 mode, before the
  operand is touched. In protected mode the flags are rebuilt; when the
  destination's RPL is below the source's it takes the source's RPL and ZF
  is set, else ZF is clear and the destination is not written (a memory
  operand is stored only then, as the op stores it, and ZF changes only after
  the store). Always a 16-bit operand.*/
uint32_t
ropARPL(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg = NULL;
    int     jump_uop;

    if (!(msw & 1) || (cpu_state.eflags & VM_FLAG))
        return codegen_ud(ir);

#ifndef CODEGEN_BACKEND_HAS_INT_UOPS
    return 0;
#endif
    /*Room for the register versions below (at most 1 of temp0, 6 of temp1,
      4 of temp2, 2 of temp3, 2 of the flags) and for the flags rebuild
      call_flags_rebuild() may emit (at most 22 of temp1, 4 of temp3, 9 of
      the flags) without passing REG_VERSION_MAX, which only ends the block
      after the current instruction*/
    if ((reg_last_version[IREG_GET_REG(IREG_temp0)] + 4 > REG_VERSION_MAX) || (reg_last_version[IREG_GET_REG(IREG_temp1)] + 30 > REG_VERSION_MAX) ||
        (reg_last_version[IREG_GET_REG(IREG_temp2)] + 6 > REG_VERSION_MAX) || (reg_last_version[IREG_GET_REG(IREG_temp3)] + 8 > REG_VERSION_MAX) ||
        (reg_last_version[IREG_GET_REG(IREG_flags)] + 12 > REG_VERSION_MAX))
        return 0;

    codegen_mark_code_present(block, cs + op_pc, 1);
    codegen_accumulate_flush(ir);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    if ((fetchdat & 0xc0) == 0xc0)
        uop_MOV(ir, IREG_temp0_W, IREG_16(fetchdat & 7));
    else {
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        codegen_check_seg_write(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 1);
        uop_MEM_LOAD_REG(ir, IREG_temp0_W, ireg_seg_base(target_seg), IREG_eaaddr);
    }
    call_flags_rebuild(ir, jit_flags_rebuild);

    /*temp3 1 when the destination's RPL is below the source's, temp1 the
      destination with the source's RPL*/
    uop_MOVZX(ir, IREG_temp1, IREG_temp0_W);
    uop_AND_IMM(ir, IREG_temp1, IREG_temp1, 3);
    uop_MOVZX(ir, IREG_temp2, IREG_16((fetchdat >> 3) & 7));
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 3);
    uop_CMP_SET(ir, IREG_temp3, IREG_temp1, IREG_temp2, UOP_CC_B);
    uop_AND_IMM(ir, IREG_temp1_W, IREG_temp0_W, 0xfffc);
    uop_OR(ir, IREG_temp1_W, IREG_temp1_W, IREG_temp2_W);
    if ((fetchdat & 0xc0) == 0xc0) {
        /*The register either way: m all ones when it is raised*/
        uop_SHL_IMM(ir, IREG_temp2, IREG_temp3, 31);
        uop_SAR_IMM(ir, IREG_temp2, IREG_temp2, 31);
        uop_XOR(ir, IREG_temp1_W, IREG_temp1_W, IREG_temp0_W);
        uop_AND(ir, IREG_temp1_W, IREG_temp1_W, IREG_temp2_W);
        uop_XOR(ir, IREG_16(fetchdat & 7), IREG_16(fetchdat & 7), IREG_temp1_W);
    } else {
        jump_uop = uop_CMP_IMM_JZ_DEST(ir, IREG_temp3, 0);
        uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1_W);
        uop_NOP_BARRIER(ir);
        uop_set_jump_dest(ir, jump_uop);
    }
    uop_AND_IMM(ir, IREG_flags, IREG_flags, ~Z_FLAG);
    uop_SHL_IMM(ir, IREG_temp3, IREG_temp3, 6);
    uop_OR(ir, IREG_flags, IREG_flags, IREG_temp3_W);
    codegen_flags_changed = 0;

    return op_pc + 1;
}
