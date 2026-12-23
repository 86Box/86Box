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
#include "codegen.h"
#include "codegen_accumulate.h"
#include "codegen_ir.h"
#include "codegen_ops.h"
#include "codegen_ops_mmx_shift.h"
#include "codegen_ops_helpers.h"

uint32_t
ropPSxxW_imm(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    int reg   = fetchdat & 7;
    int op    = fetchdat & 0x38;
    if ((fetchdat & 0xc0) != 0xc0 || (op != 0x10 && op != 0x20 && op != 0x30))
        return 0;

    int shift = fastreadb(cs + op_pc + 1);
    if (cpu_state.abrt)
        return 0;

    if ((fetchdat & 0xc0) != 0xc0) /*a memory form is #UD*/
        return 0;

    uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    switch (op) {
        case 0x10: /*PSRLW*/
            uop_PSRLW_IMM(ir, IREG_MM(reg), IREG_MM(reg), shift);
            break;
        case 0x20: /*PSRAW*/
            uop_PSRAW_IMM(ir, IREG_MM(reg), IREG_MM(reg), shift);
            break;
        case 0x30: /*PSLLW*/
            uop_PSLLW_IMM(ir, IREG_MM(reg), IREG_MM(reg), shift);
            break;
        default:
            return 0;
    }

    codegen_mark_code_present(block, cs + op_pc + 1, 1);
    codegen_mmx_written(ir, reg);

    return op_pc + 2;
}
uint32_t
ropPSxxD_imm(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    int reg   = fetchdat & 7;
    int op    = fetchdat & 0x38;
    if ((fetchdat & 0xc0) != 0xc0 || (op != 0x10 && op != 0x20 && op != 0x30))
        return 0;

    int shift = fastreadb(cs + op_pc + 1);
    if (cpu_state.abrt)
        return 0;

    if ((fetchdat & 0xc0) != 0xc0) /*a memory form is #UD*/
        return 0;

    uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    switch (op) {
        case 0x10: /*PSRLD*/
            uop_PSRLD_IMM(ir, IREG_MM(reg), IREG_MM(reg), shift);
            break;
        case 0x20: /*PSRAD*/
            uop_PSRAD_IMM(ir, IREG_MM(reg), IREG_MM(reg), shift);
            break;
        case 0x30: /*PSLLD*/
            uop_PSLLD_IMM(ir, IREG_MM(reg), IREG_MM(reg), shift);
            break;
        default:
            return 0;
    }

    codegen_mark_code_present(block, cs + op_pc + 1, 1);
    codegen_mmx_written(ir, reg);

    return op_pc + 2;
}
uint32_t
ropPSxxQ_imm(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    int reg   = fetchdat & 7;
    int op    = fetchdat & 0x38;
    if ((fetchdat & 0xc0) != 0xc0 || (op != 0x10 && op != 0x30))
        return 0;

    int shift = fastreadb(cs + op_pc + 1);
    if (cpu_state.abrt)
        return 0;

    if ((fetchdat & 0xc0) != 0xc0) /*a memory form is #UD*/
        return 0;

    uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    switch (op) {
        case 0x10: /*PSRLQ*/
            uop_PSRLQ_IMM(ir, IREG_MM(reg), IREG_MM(reg), shift);
            break;
        case 0x30: /*PSLLQ*/
            uop_PSLLQ_IMM(ir, IREG_MM(reg), IREG_MM(reg), shift);
            break;
        default:
            return 0;
    }

    codegen_mark_code_present(block, cs + op_pc + 1, 1);
    codegen_mmx_written(ir, reg);

    return op_pc + 2;
}
