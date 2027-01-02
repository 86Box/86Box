#include <stdint.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/automation.h>
#include <86box/mem.h>
#include <86box/plat_unused.h>

#include "x86.h"
#include "x86seg_common.h"
#include "x86seg.h"
#include "x86_flags.h"
#include "386_common.h"
#include "codegen.h"
#include "codegen_accumulate.h"
#include "codegen_ir.h"
#include "codegen_ops.h"
#include "codegen_ops_helpers.h"
#include "codegen_ops_jit_wrappers.h"
#include "codegen_ops_mov.h"

uint32_t
ropJMP_r8(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc)
{
    uint32_t offset    = (int32_t) (int8_t) fastreadb(cs + op_pc);
    uint32_t dest_addr = op_pc + 1 + offset;

    if (!(op_32 & 0x100))
        dest_addr &= 0xffff;

    if (offset < 0)
        codegen_can_unroll(block, ir, op_pc + 1, dest_addr);
    codegen_mark_code_present(block, cs + op_pc, 1);
    return dest_addr;
}
uint32_t
ropJMP_r16(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uint32_t offset    = (int32_t) (int16_t) fastreadw(cs + op_pc);
    uint32_t dest_addr = op_pc + 2 + offset;

    dest_addr &= 0xffff;

    if (offset < 0)
        codegen_can_unroll(block, ir, op_pc + 1, dest_addr);
    codegen_mark_code_present(block, cs + op_pc, 2);
    return dest_addr;
}
uint32_t
ropJMP_r32(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uint32_t offset    = fastreadl(cs + op_pc);
    uint32_t dest_addr = op_pc + 4 + offset;

    if (offset < 0)
        codegen_can_unroll(block, ir, op_pc + 1, dest_addr);
    codegen_mark_code_present(block, cs + op_pc, 4);
    return dest_addr;
}

#ifdef CODEGEN_BACKEND_HAS_CALL_FAR_RM
/*The real and V86 mode load of CS, compiled, where the block ends. The
  selector is in sel_reg or, with sel_reg -1, in sel. The links' short way
  leaves oldcs and oldcpl as they are: oldcs is stored here, and
  load_cs_rm_tests() sees to oldcpl*/
static void
load_cs_rm(ir_data_t *ir, int sel_reg, uint16_t sel, int v86)
{
    if (sel_reg == -1) {
        uop_MOV_IMM(ir, IREG_CS_seg_W, sel);
        uop_MOV_IMM(ir, IREG_CS_base, sel);
    } else {
        uop_MOV(ir, IREG_CS_seg_W, sel_reg);
        uop_MOVZX(ir, IREG_CS_base, sel_reg);
    }
    uop_STORE_PTR_REG(ir, &oldcs, IREG_CS_base, 2);
    uop_SHL_IMM(ir, IREG_CS_base, IREG_CS_base, 4);
    uop_MOV_IMM(ir, IREG_CS_limit_low, 0);
    uop_MOV_IMM(ir, IREG_CS_limit_high, 0xffff);
    uop_STORE_PTR_IMM(ir, &cpu_state.seg_cs.limit, 0xffff);
    uop_STORE_PTR_IMM_8(ir, &cpu_state.seg_cs.access, v86 ? 0xe2 : 0x82);
    uop_STORE_PTR_IMM_8(ir, &cpu_state.seg_cs.ar_high, 0x10);
    uop_STORE_PTR_IMM(ir, &cpu_state.seg_cs.checked, 1);
}

/*Whether load_cs_rm() can be used here: not in protected mode, nor in real
  mode with VM set, which loads CS as V86 mode does, and only with room for
  the register versions of it and of load_cs_rm_tests()*/
static int
load_cs_rm_ok(void)
{
    static const int regs[] = { IREG_CS_seg, IREG_CS_base, IREG_CS_limit_low, IREG_CS_limit_high, IREG_cycles };

    if ((msw & 1) != !!(cpu_state.eflags & VM_FLAG))
        return 0;
    for (size_t c = 0; c < sizeof(regs) / sizeof(regs[0]); c++) {
        if (reg_last_version[IREG_GET_REG(regs[c])] + 4 > REG_VERSION_MAX)
            return 0;
    }
    return reg_last_version[IREG_GET_REG(IREG_temp2)] + 24 <= REG_VERSION_MAX;
}

/*What load_cs_rm() stands on: as the block runs, PE and VM are those seen
  here, oldcpl is the CPL the load leaves, so no ring 3 flush is due and
  oldcpl is kept, and the held lookup entries are left alone (V86: CPL 3
  after the load; real mode: none held). Returns the number of jumps, taken
  when one of them is not so, in jump_slow (4 at most)*/
static int
load_cs_rm_tests(ir_data_t *ir, int v86, int *jump_slow)
{
    int nr_jump_slow = 0;

    uop_MOV_REG_PTR(ir, IREG_temp2, &cr0);
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 1);
    jump_slow[nr_jump_slow++] = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, v86);
    uop_MOVZX(ir, IREG_temp2, IREG_eflags);
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, VM_FLAG);
    jump_slow[nr_jump_slow++] = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, v86 ? VM_FLAG : 0);
    uop_MOV_REG_PTR(ir, IREG_temp2, &oldcpl);
    jump_slow[nr_jump_slow++] = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, v86 ? 3 : 0);
    if (!v86) {
        uop_MOV_REG_PTR(ir, IREG_temp2, &mem_held_num);
        jump_slow[nr_jump_slow++] = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, 0);
    }

    return nr_jump_slow;
}
#endif

/*A load of CS where the block ends, the selector as for load_cs_rm(): that
  and the cycles func charges in real and V86 mode, or func(selector, arg)
  where load_cs_rm_tests() or an IRET's own tests fail. The links' short way
  does not look at TF nor for an NMI, so an IRET that sets TF or lets NMIs in
  again is func's*/
static void
load_cs(ir_data_t *ir, int sel_reg, uint16_t sel, void *func, uint32_t arg, UNUSED(int cyc), UNUSED(int is_iret))
{
#ifdef CODEGEN_BACKEND_HAS_CALL_FAR_RM
    const int v86          = !!(cpu_state.eflags & VM_FLAG);
    const int compiled     = load_cs_rm_ok();
    int       jump_slow[6];
    int       nr_jump_slow = 0;
    int       jump_end     = 0;

    if (compiled) {
        nr_jump_slow = load_cs_rm_tests(ir, v86, jump_slow);
        if (is_iret) {
            uop_MOVZX(ir, IREG_temp2, IREG_flags);
            uop_AND_IMM(ir, IREG_temp2, IREG_temp2, T_FLAG);
            jump_slow[nr_jump_slow++] = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, 0);
            uop_MOV_REG_PTR(ir, IREG_temp2, &nmi_enable);
            jump_slow[nr_jump_slow++] = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, 1);
        }
        load_cs_rm(ir, sel_reg, sel, v86);
        if (cyc)
            uop_SUB_IMM(ir, IREG_cycles, IREG_cycles, cyc);
        /*Both ways end in a full barrier: the join below reloads nothing*/
        uop_NOP_BARRIER(ir);
        jump_end = uop_JMP_DEST(ir);
        for (int c = 0; c < nr_jump_slow; c++)
            uop_set_jump_dest(ir, jump_slow[c]);
    }
#endif
    if (sel_reg == -1)
        uop_LOAD_FUNC_ARG_IMM(ir, 0, sel);
    else
        uop_LOAD_FUNC_ARG_REG(ir, 0, sel_reg);
    uop_LOAD_FUNC_ARG_IMM(ir, 1, arg);
    uop_CALL_FUNC(ir, func);
#ifdef CODEGEN_BACKEND_HAS_CALL_FAR_RM
    if (compiled)
        uop_set_jump_dest(ir, jump_end);
#endif
}

/*JMP far, the target offset in the PC, the selector in sel_reg or sel as for
  load_cs(). The instruction ends the block*/
void
jmp_far(ir_data_t *ir, int sel_reg, uint16_t sel, uint32_t old_pc)
{
    load_cs(ir, sel_reg, sel, loadcsjmp_pm_fast, old_pc, timing_jmp_rm, 0);
    /*A task switch can keep the RF it loads*/
    if (cpu_debug_regs_486)
        uop_CALL_FUNC(ir, dynarec_rf_after_op);
}

uint32_t
ropJMP_far_16(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uint16_t new_pc = fastreadw(cs + op_pc);
    uint16_t new_cs = fastreadw(cs + op_pc + 2);

    /*The interpreter fetches the pointer before it loads anything*/
    codegen_mark_code_present(block, cs + op_pc, 4);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    uop_MOV_IMM(ir, IREG_pc, new_pc);
    jmp_far(ir, -1, new_cs, op_pc + 4);

    return -1;
}
uint32_t
ropJMP_far_32(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uint32_t new_pc = fastreadl(cs + op_pc);
    uint16_t new_cs = fastreadw(cs + op_pc + 4);

    codegen_mark_code_present(block, cs + op_pc, 6);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    uop_MOV_IMM(ir, IREG_pc, new_pc);
    jmp_far(ir, -1, new_cs, op_pc + 6);

    return -1;
}

/*CALL far in real and virtual 8086 mode, IREG_pc holding the target offset
  and the selector in sel_reg (a 16-bit register) or, with sel_reg -1, in
  sel: CALL_FAR_w/l with loadcs's (real mode) or loadcscall's (V86) load of
  CS, compiled. The compiled form is taken when, as the block runs, PE and VM
  are those seen here, oldcpl is the CPL the load leaves (no ring 3 flush,
  oldcpl kept), the macro's two mem_held_release() leave the held lookup
  entries alone (V86: CPL 3 before and after the load; real mode: none held),
  the CPU's far CALL tests and real-mode charge are the ones compiled, the
  globals the macro writes already hold what it writes, and the SS base is
  not FFFFFFFFh; any other case calls dynarec_call_far_w/l. The pushes come before the CS fields: the macro loads
  CS first, but in these modes that load raises nothing and changes nothing
  a push reads, and a faulting push puts CS back, so each fault leaves what
  the macro leaves. Returns 0 when the caller is to call the routine
  instead. The instruction ends the block*/
int
call_far_rm(codeblock_t *block, ir_data_t *ir, int is32, int sel_reg, uint16_t sel, uint32_t ret_pc)
{
#ifdef CODEGEN_BACKEND_HAS_CALL_FAR_RM
    const int v86        = !!(cpu_state.eflags & VM_FLAG);
    const int width      = is32 ? 4 : 2;
    const int stack_test = call_far_stack_test;
    const int eip_test   = call_far_checks_eip_limit;
    int       jump_slow[11];
    int       nr_jump_slow = 0;
    int       jump_end;
    int       sp_reg;

    /*Protected mode, and real mode with VM set, call the routine*/
    if ((msw & 1) != v86)
        return 0;
    if ((reg_last_version[IREG_GET_REG(IREG_temp2)] + 24 > REG_VERSION_MAX) || (reg_last_version[IREG_GET_REG(IREG_eaaddr)] + 16 > REG_VERSION_MAX) ||
        (reg_last_version[IREG_GET_REG(IREG_temp0)] + 4 > REG_VERSION_MAX) || (reg_last_version[IREG_GET_REG(IREG_pc)] + 4 > REG_VERSION_MAX) ||
        (reg_last_version[IREG_GET_REG(IREG_temp3)] + 8 > REG_VERSION_MAX) ||
        (reg_last_version[IREG_GET_REG(IREG_ESP)] + 4 > REG_VERSION_MAX) || (reg_last_version[IREG_GET_REG(IREG_CS_seg)] + 4 > REG_VERSION_MAX) ||
        (reg_last_version[IREG_GET_REG(IREG_CS_base)] + 4 > REG_VERSION_MAX) || (reg_last_version[IREG_GET_REG(IREG_CS_limit_low)] + 4 > REG_VERSION_MAX) ||
        (reg_last_version[IREG_GET_REG(IREG_CS_limit_high)] + 4 > REG_VERSION_MAX) || (reg_last_version[IREG_GET_REG(IREG_cycles)] + 4 > REG_VERSION_MAX))
        return 0;

    uop_MOV_REG_PTR(ir, IREG_temp2, &cr0);
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 1);
    jump_slow[nr_jump_slow++] = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, v86);
    uop_MOVZX(ir, IREG_temp2, IREG_eflags);
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, VM_FLAG);
    jump_slow[nr_jump_slow++] = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, v86 ? VM_FLAG : 0);
    uop_MOV_REG_PTR(ir, IREG_temp2, &oldcpl);
    jump_slow[nr_jump_slow++] = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, v86 ? 3 : 0);
    if (v86) {
        uop_MOVZX_REG_PTR_8(ir, IREG_temp2, &cpu_state.seg_cs.access);
        uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 0x60);
        jump_slow[nr_jump_slow++] = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, 0x60);
    } else {
        uop_MOV_REG_PTR(ir, IREG_temp2, &mem_held_num);
        jump_slow[nr_jump_slow++] = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, 0);
    }
    /*The tests are the CPU's, which a switch of CPU can change with the
      block kept*/
    uop_MOV_REG_PTR(ir, IREG_temp2, &call_far_stack_test);
    jump_slow[nr_jump_slow++] = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, stack_test);
    uop_MOV_REG_PTR(ir, IREG_temp2, &call_far_checks_eip_limit);
    jump_slow[nr_jump_slow++] = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, eip_test);
    /*The real-mode charge is the CPU's too*/
    if (!v86) {
        uop_MOV_REG_PTR(ir, IREG_temp2, &timing_call_rm);
        jump_slow[nr_jump_slow++] = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, timing_call_rm);
    }
    /*The macro sets oldss to the SS base before its pushes and leaves
      optype, cgate16, cgate32, cgate_task and call_far_a_pending at 0: with
      them already so, it changes none of them*/
    uop_MOV_REG_PTR(ir, IREG_temp2, &oldss);
    jump_slow[nr_jump_slow++] = uop_CMP_JNZ_DEST(ir, IREG_temp2, IREG_SS_base);
    /*With an SS base of FFFFFFFFh the macro's pushes take the memory call
      whatever the lookup tables hold*/
    uop_ADD_IMM(ir, IREG_temp2, IREG_SS_base, 1);
    jump_slow[nr_jump_slow++] = uop_CMP_IMM_JZ_DEST(ir, IREG_temp2, 0);
    uop_MOV_REG_PTR(ir, IREG_temp2, &optype);
    uop_MOV_REG_PTR(ir, IREG_temp3, &cgate16);
    uop_OR(ir, IREG_temp2, IREG_temp2, IREG_temp3);
    uop_MOV_REG_PTR(ir, IREG_temp3, &cgate32);
    uop_OR(ir, IREG_temp2, IREG_temp2, IREG_temp3);
    uop_MOV_REG_PTR(ir, IREG_temp3, &cgate_task);
    uop_OR(ir, IREG_temp2, IREG_temp2, IREG_temp3);
    uop_MOV_REG_PTR(ir, IREG_temp3, &call_far_a_pending);
    uop_OR(ir, IREG_temp2, IREG_temp2, IREG_temp3);
    jump_slow[nr_jump_slow++] = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, 0);

    /*The routine runs its first tests with the PC past the instruction, and
      the pushes with the target in it*/
    uop_MOV(ir, IREG_temp0, IREG_pc);
    uop_MOV_IMM(ir, IREG_pc, ret_pc);

    /*Each fault below leaves where dynarec_call_far_w/l would raise it and
      the block's end would charge the timing model's drain*/
    codegen_exit_end_charge_begin(ir);
    /*call_far_rm_fault(): the whole return address within the SS limits,
      then the target within the CS limit as held, before anything is
      written or charged*/
    if (stack_test == CALL_FAR_TEST_ALL_MODES) {
        sp_reg = LOAD_SP_WITH_OFFSET(ir, -width);
        CHECK_STACK_LIMITS(block, ir, sp_reg, width, IREG_temp3);
        sp_reg = LOAD_SP_WITH_OFFSET(ir, -2 * width);
        CHECK_STACK_LIMITS(block, ir, sp_reg, width, IREG_temp3);
    }
    if (eip_test == CALL_FAR_TEST_ALL_MODES)
        uop_CMP_JNBE(ir, IREG_temp0, IREG_CS_limit_high, codegen_gpf_rout);

    /*Charged after the load, kept when a push faults*/
    if (!v86)
        codegen_accumulate(ir, ACCREG_cycles, -timing_call_rm);
    uop_MOV(ir, IREG_pc, IREG_temp0);

    sp_reg = LOAD_SP_WITH_OFFSET(ir, -width);
    if (stack_test != CALL_FAR_TEST_ALL_MODES)
        CHECK_STACK_LIMITS(block, ir, sp_reg, width, IREG_temp3);
    if (is32) {
        uop_MOVZX(ir, IREG_temp2, IREG_CS_seg_W);
        uop_MEM_STORE_REG(ir, IREG_SS_base, sp_reg, IREG_temp2);
    } else
        uop_MEM_STORE_REG(ir, IREG_SS_base, sp_reg, IREG_CS_seg_W);
    sp_reg = LOAD_SP_WITH_OFFSET(ir, -2 * width);
    if (stack_test != CALL_FAR_TEST_ALL_MODES)
        CHECK_STACK_LIMITS(block, ir, sp_reg, width, IREG_temp3);
    if (is32)
        uop_MEM_STORE_IMM_32(ir, IREG_SS_base, sp_reg, ret_pc);
    else
        uop_MEM_STORE_IMM_16(ir, IREG_SS_base, sp_reg, ret_pc & 0xffff);
    codegen_exit_end_charge_end(ir);
    SUB_SP(ir, 2 * width);

    /*loadcs()'s and loadcscall()'s real and V86 mode load*/
    load_cs_rm(ir, sel_reg, sel, v86);
    codegen_accumulate_flush(ir);
    /*Both ways end in a full barrier: the join below reloads nothing*/
    if (cpu_debug_regs_486)
        uop_CALL_FUNC(ir, dynarec_rf_after_op);
    else
        uop_NOP_BARRIER(ir);
    jump_end = uop_JMP_DEST(ir);

    for (int c = 0; c < nr_jump_slow; c++)
        uop_set_jump_dest(ir, jump_slow[c]);
    if (sel_reg == -1)
        uop_LOAD_FUNC_ARG_IMM(ir, 0, sel);
    else
        uop_LOAD_FUNC_ARG_REG(ir, 0, sel_reg);
    uop_LOAD_FUNC_ARG_IMM(ir, 1, ret_pc);
    uop_CALL_FUNC(ir, is32 ? dynarec_call_far_l : dynarec_call_far_w);
    uop_set_jump_dest(ir, jump_end);

    return 1;
#else
    (void) block;
    (void) ir;
    (void) is32;
    (void) sel_reg;
    (void) sel;
    (void) ret_pc;
    return 0;
#endif
}

/*What a CALL far that call_far_rm() leaves calls, with the selector and the
  return address as its arguments and the target offset in the PC:
  dynarec_call_far_w/l, or in protected mode outside V86 on the processors
  whose far transfers fill cs_load_cache the routine that repeats a
  call_far_pm_fast() call from it, which tests the mode again*/
void *
call_far_func(codeblock_t *block, int is32)
{
#ifdef CODEGEN_BACKEND_HAS_FAR_ROUT
    if ((far_load_order == FAR_LOAD_ORDER_IA) && ((block->status & (CPU_STATUS_PMODE | CPU_STATUS_V86)) == CPU_STATUS_PMODE))
        return codegen_call_far_rout[is32][stack32 ? 1 : 0];
#else
    (void) block;
#endif
    return is32 ? (void *) dynarec_call_far_l : (void *) dynarec_call_far_w;
}

/*CALL far ptr16:16 and ptr16:32 in every mode: dynarec_call_far_w/l run the
  interpreter's CALL_FAR (loadcscall or loadcs, the call and task gates, the
  pushes), with the target offset in the PC, unless call_far_rm() compiles
  it or call_far_func()'s routine makes the call. The instruction ends the
  block, after the routine*/
uint32_t
ropCALL_far_16(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uint16_t new_pc = fastreadw(cs + op_pc);
    uint16_t new_cs = fastreadw(cs + op_pc + 2);

    /*The interpreter fetches the pointer before it pushes or loads anything*/
    codegen_mark_code_present(block, cs + op_pc, 4);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    codegen_accumulate_flush(ir);
    uop_MOV_IMM(ir, IREG_pc, new_pc);
    if (call_far_rm(block, ir, 0, -1, new_cs, op_pc + 4))
        return -1;
    uop_LOAD_FUNC_ARG_IMM(ir, 0, new_cs);
    uop_LOAD_FUNC_ARG_IMM(ir, 1, op_pc + 4);
    uop_CALL_FUNC(ir, call_far_func(block, 0));

    return -1;
}
uint32_t
ropCALL_far_32(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uint32_t new_pc = fastreadl(cs + op_pc);
    uint16_t new_cs = fastreadw(cs + op_pc + 4);

    codegen_mark_code_present(block, cs + op_pc, 6);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    codegen_accumulate_flush(ir);
    uop_MOV_IMM(ir, IREG_pc, new_pc);
    if (call_far_rm(block, ir, 1, -1, new_cs, op_pc + 6))
        return -1;
    uop_LOAD_FUNC_ARG_IMM(ir, 0, new_cs);
    uop_LOAD_FUNC_ARG_IMM(ir, 1, op_pc + 6);
    uop_CALL_FUNC(ir, call_far_func(block, 1));

    return -1;
}

uint32_t
ropCALL_r16(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uint32_t offset    = (int32_t) (int16_t) fastreadw(cs + op_pc);
    uint16_t ret_addr  = op_pc + 2;
    uint16_t dest_addr = ret_addr + offset;
    int      sp_reg;

    dest_addr &= 0xffff;

    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    sp_reg = LOAD_SP_WITH_OFFSET(ir, -2);
    CHECK_STACK_LIMITS(block, ir, sp_reg, 2, IREG_temp3);
    uop_MEM_STORE_IMM_16(ir, IREG_SS_base, sp_reg, ret_addr);
    SUB_SP(ir, 2);
    uop_MOV_IMM(ir, IREG_pc, dest_addr);

    codegen_mark_code_present(block, cs + op_pc, 2);
    return -1;
}
uint32_t
ropCALL_r32(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uint32_t offset    = fastreadl(cs + op_pc);
    uint32_t ret_addr  = op_pc + 4;
    uint32_t dest_addr = ret_addr + offset;
    int      sp_reg;

    codegen_mark_code_present(block, cs + op_pc, 4);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    sp_reg = LOAD_SP_WITH_OFFSET(ir, -4);
    CHECK_STACK_LIMITS(block, ir, sp_reg, 4, IREG_temp3);
    uop_MEM_STORE_IMM_32(ir, IREG_SS_base, sp_reg, ret_addr);
    SUB_SP(ir, 4);
    uop_MOV_IMM(ir, IREG_pc, dest_addr);

    return -1;
}

uint32_t
ropRET_16(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), UNUSED(uint32_t op_pc))
{
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);

    if (stack32) {
        CHECK_STACK_LIMITS(block, ir, IREG_ESP, 2, IREG_temp3);
        uop_MEM_LOAD_REG(ir, IREG_temp0_W, IREG_SS_base, IREG_ESP);
    } else {
        uop_MOVZX(ir, IREG_eaaddr, IREG_SP);
        CHECK_STACK_LIMITS(block, ir, IREG_eaaddr, 2, IREG_temp3);
        uop_MEM_LOAD_REG(ir, IREG_temp0_W, IREG_SS_base, IREG_eaaddr);
    }
    ADD_SP(ir, 2);
    uop_MOVZX(ir, IREG_pc, IREG_temp0_W);

    return -1;
}
uint32_t
ropRET_32(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), UNUSED(uint32_t op_pc))
{
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);

    if (stack32) {
        CHECK_STACK_LIMITS(block, ir, IREG_ESP, 4, IREG_temp3);
        uop_MEM_LOAD_REG(ir, IREG_pc, IREG_SS_base, IREG_ESP);
    } else {
        uop_MOVZX(ir, IREG_eaaddr, IREG_SP);
        CHECK_STACK_LIMITS(block, ir, IREG_eaaddr, 4, IREG_temp3);
        uop_MEM_LOAD_REG(ir, IREG_pc, IREG_SS_base, IREG_eaaddr);
    }
    ADD_SP(ir, 4);

    return -1;
}

uint32_t
ropRET_imm_16(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uint16_t offset = fastreadw(cs + op_pc);

    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);

    if (stack32) {
        CHECK_STACK_LIMITS(block, ir, IREG_ESP, 2, IREG_temp3);
        uop_MEM_LOAD_REG(ir, IREG_temp0_W, IREG_SS_base, IREG_ESP);
    } else {
        uop_MOVZX(ir, IREG_eaaddr, IREG_SP);
        CHECK_STACK_LIMITS(block, ir, IREG_eaaddr, 2, IREG_temp3);
        uop_MEM_LOAD_REG(ir, IREG_temp0_W, IREG_SS_base, IREG_eaaddr);
    }
    ADD_SP(ir, 2 + offset);
    uop_MOVZX(ir, IREG_pc, IREG_temp0_W);

    codegen_mark_code_present(block, cs + op_pc, 2);
    return -1;
}
uint32_t
ropRET_imm_32(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uint16_t offset = fastreadw(cs + op_pc);

    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);

    if (stack32) {
        CHECK_STACK_LIMITS(block, ir, IREG_ESP, 4, IREG_temp3);
        uop_MEM_LOAD_REG(ir, IREG_pc, IREG_SS_base, IREG_ESP);
    } else {
        uop_MOVZX(ir, IREG_eaaddr, IREG_SP);
        CHECK_STACK_LIMITS(block, ir, IREG_eaaddr, 4, IREG_temp3);
        uop_MEM_LOAD_REG(ir, IREG_pc, IREG_SS_base, IREG_eaaddr);
    }
    ADD_SP(ir, 4 + offset);

    codegen_mark_code_present(block, cs + op_pc, 2);
    return -1;
}

/*Protected mode outside V86: pmoderetf (or its same-level short path,
  pmoderetf_pm_fast) pops CS:EIP and, on a privilege change, SS:ESP itself,
  and puts ESP back on every fault it raises, so nothing is popped here and
  nothing follows the call but the block's end*/
static uint32_t
retf_pm(codeblock_t *block, ir_data_t *ir, uint32_t op_pc, int is32, int has_imm)
{
    uint16_t offset = 0;

    if (has_imm) {
        offset = fastreadw(cs + op_pc);
        codegen_mark_code_present(block, cs + op_pc, 2);
    }

    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    codegen_accumulate_flush(ir);
    uop_LOAD_FUNC_ARG_IMM(ir, 0, is32);
    uop_LOAD_FUNC_ARG_IMM(ir, 1, offset);
#ifdef CODEGEN_BACKEND_HAS_FAR_ROUT
    /*cs_load_cache is filled only on the processors far_load_order marks as
      following the Intel Architecture manuals; the routine tests the stack
      width again*/
    if (far_load_order == FAR_LOAD_ORDER_IA)
        uop_CALL_FUNC(ir, codegen_retf_rout[is32][stack32 ? 1 : 0]);
    else
#endif
        uop_CALL_FUNC(ir, pmoderetf_pm_fast);

    return -1;
}

/*The 16-bit form in real and V86 mode, where the CPU's manual has the test:
  the popped IP, in temp0_W, against the CS limit as held, before CS is
  popped. Returns 1 when it was made, with the IP in pc*/
static int
retf_rm_ip_test(ir_data_t *ir)
{
    if (retf_checks_eip_limit != RETF_EIP_TEST_ALL_MODES)
        return 0;

    uop_MOVZX(ir, IREG_pc, IREG_temp0_W);
    uop_CMP_JNBE(ir, IREG_pc, IREG_CS_limit_high, codegen_gpf_rout);
    return 1;
}

uint32_t
ropRETF_16(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), UNUSED(uint32_t op_pc))
{
    int ip_set;

    if ((msw & 1) && !(cpu_state.eflags & VM_FLAG))
        return retf_pm(block, ir, op_pc, 0, 0);

    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);

    if (stack32) {
        uop_MEM_LOAD_REG(ir, IREG_temp0_W, IREG_SS_base, IREG_ESP);
        ip_set = retf_rm_ip_test(ir);
        uop_MEM_LOAD_REG_OFFSET(ir, IREG_temp1_W, IREG_SS_base, IREG_ESP, 2);
    } else {
        uop_MOVZX(ir, IREG_eaaddr, IREG_SP);
        uop_MEM_LOAD_REG(ir, IREG_temp0_W, IREG_SS_base, IREG_eaaddr);
        ip_set = retf_rm_ip_test(ir);
        /*CS at SP + 2 wrapping at 64 KB, as the op reads it*/
        uop_ADD_IMM(ir, IREG_eaaddr_W, IREG_SP, 2);
        uop_MOVZX(ir, IREG_eaaddr, IREG_eaaddr_W);
        uop_MEM_LOAD_REG(ir, IREG_temp1_W, IREG_SS_base, IREG_eaaddr);
    }
    if (!ip_set)
        uop_MOVZX(ir, IREG_pc, IREG_temp0_W);
    load_cs(ir, IREG_temp1_W, 0, loadcs, 0, 0, 0);
    ADD_SP(ir, 4);
    /*The op's own charge, on top of the timing model's, once nothing can
      fault; the block's end flushes it*/
    codegen_accumulate(ir, ACCREG_cycles, -timing_retf_rm);

    return -1;
}
uint32_t
ropRETF_32(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), UNUSED(uint32_t op_pc))
{
    if ((msw & 1) && !(cpu_state.eflags & VM_FLAG))
        return retf_pm(block, ir, op_pc, 1, 0);

    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);

    /*CS is read as the dword the op reads, its low word kept: a fault on
      the upper half is taken*/
    if (stack32) {
        uop_MEM_LOAD_REG(ir, IREG_temp0, IREG_SS_base, IREG_ESP);
        uop_MEM_LOAD_REG_OFFSET(ir, IREG_temp1, IREG_SS_base, IREG_ESP, 4);
    } else {
        uop_MOVZX(ir, IREG_eaaddr, IREG_SP);
        uop_MEM_LOAD_REG(ir, IREG_temp0, IREG_SS_base, IREG_eaaddr);
        uop_MEM_LOAD_REG_OFFSET(ir, IREG_temp1, IREG_SS_base, IREG_eaaddr, 4);
    }
    uop_MOV(ir, IREG_pc, IREG_temp0);
    load_cs(ir, IREG_temp1_W, 0, loadcs, 0, 0, 0);
    ADD_SP(ir, 8);
    codegen_accumulate(ir, ACCREG_cycles, -timing_retf_rm);

    return -1;
}

uint32_t
ropRETF_imm_16(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uint16_t offset;
    int      ip_set;

    if ((msw & 1) && !(cpu_state.eflags & VM_FLAG))
        return retf_pm(block, ir, op_pc, 0, 1);

    offset = fastreadw(cs + op_pc);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);

    if (stack32) {
        uop_MEM_LOAD_REG(ir, IREG_temp0_W, IREG_SS_base, IREG_ESP);
        ip_set = retf_rm_ip_test(ir);
        uop_MEM_LOAD_REG_OFFSET(ir, IREG_temp1_W, IREG_SS_base, IREG_ESP, 2);
    } else {
        uop_MOVZX(ir, IREG_eaaddr, IREG_SP);
        uop_MEM_LOAD_REG(ir, IREG_temp0_W, IREG_SS_base, IREG_eaaddr);
        ip_set = retf_rm_ip_test(ir);
        /*CS at SP + 2 wrapping at 64 KB, as the op reads it*/
        uop_ADD_IMM(ir, IREG_eaaddr_W, IREG_SP, 2);
        uop_MOVZX(ir, IREG_eaaddr, IREG_eaaddr_W);
        uop_MEM_LOAD_REG(ir, IREG_temp1_W, IREG_SS_base, IREG_eaaddr);
    }
    if (!ip_set)
        uop_MOVZX(ir, IREG_pc, IREG_temp0_W);
    load_cs(ir, IREG_temp1_W, 0, loadcs, 0, 0, 0);
    ADD_SP(ir, 4 + offset);
    codegen_accumulate(ir, ACCREG_cycles, -timing_retf_rm);

    codegen_mark_code_present(block, cs + op_pc, 2);
    return -1;
}
uint32_t
ropRETF_imm_32(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    uint16_t offset;

    if ((msw & 1) && !(cpu_state.eflags & VM_FLAG))
        return retf_pm(block, ir, op_pc, 1, 1);

    offset = fastreadw(cs + op_pc);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);

    /*CS is read as the dword the op reads, its low word kept: a fault on
      the upper half is taken*/
    if (stack32) {
        uop_MEM_LOAD_REG(ir, IREG_temp0, IREG_SS_base, IREG_ESP);
        uop_MEM_LOAD_REG_OFFSET(ir, IREG_temp1, IREG_SS_base, IREG_ESP, 4);
    } else {
        uop_MOVZX(ir, IREG_eaaddr, IREG_SP);
        uop_MEM_LOAD_REG(ir, IREG_temp0, IREG_SS_base, IREG_eaaddr);
        uop_MEM_LOAD_REG_OFFSET(ir, IREG_temp1, IREG_SS_base, IREG_eaaddr, 4);
    }
    uop_MOV(ir, IREG_pc, IREG_temp0);
    load_cs(ir, IREG_temp1_W, 0, loadcs, 0, 0, 0);
    ADD_SP(ir, 8 + offset);
    codegen_accumulate(ir, ACCREG_cycles, -timing_retf_rm);

    codegen_mark_code_present(block, cs + op_pc, 2);
    return -1;
}

/*IRET and IRETD, as the interpreter's opIRET and opIRETD. In protected
  mode, and in V86 mode at IOPL 3, pmodeiret does the work (dynarec_iret_pm):
  the descriptor checks, the stack and task switches and every fault are its
  own. Below IOPL 3 in V86 mode IRETD is #GP(0), and so is IRET without
  CR4.VME; with VME IRET pops IP, CS and FLAGS itself, is #GP(0) with SP as
  it was when the popped word has TF set or IF while VIP is set, keeps IOPL,
  IF and TF and takes VIF from the popped IF. Blocks are keyed on V86 but not
  on IOPL or CR4, so both are read as the block runs. In real mode the pops
  and the flags are compiled, and so is IRET's CS load (load_cs()); IRETD's
  is dynarec_iret_cs's. The instruction ends the block, after the routine.*/
static void
iret_pm(ir_data_t *ir, int is32)
{
    uop_LOAD_FUNC_ARG_IMM(ir, 0, is32);
    uop_CALL_FUNC(ir, dynarec_iret_pm);
}

static void
iret_v86(ir_data_t *ir, int is32)
{
    int jump_vme;
    int jump_end;

    uop_MOVZX(ir, IREG_temp0, IREG_flags);
    uop_AND_IMM(ir, IREG_temp0, IREG_temp0, 0x3000);
    if (is32) {
        uop_MOV_IMM(ir, IREG_temp1, 0x3000);
        uop_CMP_JB(ir, IREG_temp0, IREG_temp1, codegen_gpf_rout);
        iret_pm(ir, 1);
        return;
    }

    jump_vme = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp0, 0x3000);
    iret_pm(ir, 0);
    /*Both ways end in a C call, which leaves no register cached: the join
      below is safe*/
    jump_end = uop_JMP_DEST(ir);

    uop_set_jump_dest(ir, jump_vme);
    uop_MOV_REG_PTR(ir, IREG_temp1, &cr4);
    uop_AND_IMM(ir, IREG_temp1, IREG_temp1, CR4_VME);
    uop_CMP_IMM_JZ(ir, IREG_temp1, 0, codegen_gpf_rout);
    /*IP, CS and FLAGS at SP, SP + 2 and SP + 4, each wrapping at 64 KB*/
    uop_MOVZX(ir, IREG_eaaddr, IREG_SP);
    uop_MEM_LOAD_REG(ir, IREG_temp0_W, IREG_SS_base, IREG_eaaddr);
    uop_ADD_IMM(ir, IREG_eaaddr_W, IREG_SP, 2);
    uop_MOVZX(ir, IREG_eaaddr, IREG_eaaddr_W);
    uop_MEM_LOAD_REG(ir, IREG_temp1_W, IREG_SS_base, IREG_eaaddr);
    uop_ADD_IMM(ir, IREG_eaaddr_W, IREG_SP, 4);
    uop_MOVZX(ir, IREG_eaaddr, IREG_eaaddr_W);
    uop_MEM_LOAD_REG(ir, IREG_temp2_W, IREG_SS_base, IREG_eaaddr);
    uop_MOVZX(ir, IREG_temp2, IREG_temp2_W);
    uop_MOVZX(ir, IREG_temp3, IREG_eflags);
    uop_AND_IMM(ir, IREG_temp3, IREG_temp3, VIP_FLAG);
    uop_SHL_IMM(ir, IREG_temp3, IREG_temp3, 5);
    uop_OR_IMM(ir, IREG_temp3, IREG_temp3, T_FLAG);
    uop_AND(ir, IREG_temp3, IREG_temp3, IREG_temp2);
    uop_TEST_SET(ir, IREG_temp3, IREG_temp3, UOP_CC_NZ);
    uop_CMP_IMM_JZ(ir, IREG_temp3, 1, codegen_gpf_rout);
    uop_ADD_IMM(ir, IREG_SP, IREG_SP, 6);
    uop_AND_IMM(ir, IREG_temp3, IREG_temp2, I_FLAG);
    uop_SHR_IMM(ir, IREG_temp3, IREG_temp3, 6);
    uop_AND_IMM(ir, IREG_eflags, IREG_eflags, (uint16_t) ~VIF_FLAG);
    uop_OR(ir, IREG_eflags, IREG_eflags, IREG_temp3_W);
    uop_MOVZX(ir, IREG_temp3, IREG_flags);
    uop_AND_IMM(ir, IREG_temp3, IREG_temp3, 0x3300);
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 0x4cd5);
    uop_OR(ir, IREG_temp2, IREG_temp2, IREG_temp3);
    uop_OR_IMM(ir, IREG_temp2, IREG_temp2, 2);
    uop_MOV(ir, IREG_flags, IREG_temp2_W);
    uop_MOV_IMM(ir, IREG_flags_op, FLAGS_UNKNOWN);
    uop_MOVZX(ir, IREG_pc, IREG_temp0_W);
    uop_LOAD_FUNC_ARG_REG(ir, 0, IREG_temp1_W);
    uop_CALL_FUNC(ir, dynarec_iret_cs);
    uop_NOP_BARRIER(ir);
    uop_set_jump_dest(ir, jump_end);
}

/*Real mode: the pops cannot fault (no paging, no limit check in the op)*/
static void
iret_real(ir_data_t *ir, int is32)
{
    int sp_reg;

    sp_reg = LOAD_SP(ir);
    if (is32) {
        uop_MEM_LOAD_REG(ir, IREG_temp0, IREG_SS_base, sp_reg);
        sp_reg = LOAD_SP_WITH_OFFSET(ir, 4);
        uop_MEM_LOAD_REG(ir, IREG_temp1_W, IREG_SS_base, sp_reg);
        sp_reg = LOAD_SP_WITH_OFFSET(ir, 8);
        uop_MEM_LOAD_REG(ir, IREG_temp2_W, IREG_SS_base, sp_reg);
        sp_reg = LOAD_SP_WITH_OFFSET(ir, 10);
        uop_MEM_LOAD_REG(ir, IREG_temp3_W, IREG_SS_base, sp_reg);
    } else {
        uop_MEM_LOAD_REG(ir, IREG_temp0_W, IREG_SS_base, sp_reg);
        sp_reg = LOAD_SP_WITH_OFFSET(ir, 2);
        uop_MEM_LOAD_REG(ir, IREG_temp1_W, IREG_SS_base, sp_reg);
        sp_reg = LOAD_SP_WITH_OFFSET(ir, 4);
        uop_MEM_LOAD_REG(ir, IREG_temp2_W, IREG_SS_base, sp_reg);
    }
    uop_AND_IMM(ir, IREG_temp2_W, IREG_temp2_W, 0x7fd5);
    uop_OR_IMM(ir, IREG_temp2_W, IREG_temp2_W, 2);
    uop_MOV(ir, IREG_flags, IREG_temp2_W);
    uop_MOV_IMM(ir, IREG_flags_op, FLAGS_UNKNOWN);
    if (is32) {
        /*RF, and AC where the CPU has it; ID when CPUID is on, which a Cyrix
          CCR4 write can change under a compiled block, so it is read here.
          VM, VIF and VIP keep their values in real mode*/
        uop_MOV_REG_PTR(ir, IREG_temp2, &CPUID);
        uop_TEST_SET(ir, IREG_temp2, IREG_temp2, UOP_CC_NZ);
        uop_SHL_IMM(ir, IREG_temp2, IREG_temp2, 5);
        uop_OR_IMM(ir, IREG_temp2, IREG_temp2, (RF_FLAG | AC_FLAG) & cpu_eflags_implemented());
        uop_AND(ir, IREG_temp3_W, IREG_temp3_W, IREG_temp2_W);
        uop_AND_IMM(ir, IREG_eflags, IREG_eflags, VM_FLAG | VIF_FLAG | VIP_FLAG);
        uop_OR(ir, IREG_eflags, IREG_eflags, IREG_temp3_W);
        ADD_SP(ir, 12);
        uop_MOV(ir, IREG_pc, IREG_temp0);
    } else {
        ADD_SP(ir, 6);
        uop_MOVZX(ir, IREG_pc, IREG_temp0_W);
    }
    /*The routine also has the RF handling*/
    if (is32 || cpu_debug_regs_486) {
        uop_LOAD_FUNC_ARG_REG(ir, 0, IREG_temp1_W);
        uop_CALL_FUNC(ir, dynarec_iret_cs);
    } else
        load_cs(ir, IREG_temp1_W, 0, dynarec_iret_cs, 0, timing_iret_rm, 1);
}

static uint32_t
iret_common(ir_data_t *ir, int is32, uint32_t op_pc)
{
    const int pmode = !!(msw & 1);
    /*V86 mode needs PE as well: with PE clear the interpreter takes the
      real-mode form whatever VM is*/
    const int v86   = pmode && (cpu_state.eflags & VM_FLAG);

    if (v86 || !pmode) {
#ifndef CODEGEN_BACKEND_HAS_INT_UOPS
        return 0;
#endif
        /*Room for the register versions below (at most 3 of temp0 and of
          temp1, 7 of temp2, 10 of temp3, 7 of eaaddr) without passing
          REG_VERSION_MAX, which only ends the block after the current
          instruction*/
        if ((reg_last_version[IREG_GET_REG(IREG_temp0)] + 4 > REG_VERSION_MAX) || (reg_last_version[IREG_GET_REG(IREG_temp1)] + 4 > REG_VERSION_MAX) ||
            (reg_last_version[IREG_GET_REG(IREG_temp2)] + 8 > REG_VERSION_MAX) || (reg_last_version[IREG_GET_REG(IREG_temp3)] + 12 > REG_VERSION_MAX) ||
            (reg_last_version[IREG_GET_REG(IREG_eaaddr)] + 8 > REG_VERSION_MAX))
            return 0;
    }

    /*The cycles so far are charged before anything can fault, as they are
      before an interpreter call*/
    codegen_accumulate_flush(ir);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);

    if (v86)
        iret_v86(ir, is32);
    else if (pmode) {
        /*A return to a nested task saves the PC as the outgoing task's EIP,
          which is past the instruction, as in the interpreter*/
        uop_MOV_IMM(ir, IREG_pc, op_pc);
        iret_pm(ir, is32);
    } else
        iret_real(ir, is32);

    codegen_flags_changed = 0;
    return -1;
}

uint32_t
ropIRET_16(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    return iret_common(ir, 0, op_pc);
}
uint32_t
ropIRET_32(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), UNUSED(uint32_t op_32), uint32_t op_pc)
{
    return iret_common(ir, 1, op_pc);
}

/*INT n in real mode: x86_int_sw(), compiled, where the vector is within the
  IDT limit and no trap is pending, else the interpreter's op. The vector is
  read after the pushes, which can write it. Both ways leave the block here
  and not at its end, which may charge more than the cycle a branch does*/
uint32_t
ropINT(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
#ifdef CODEGEN_BACKEND_HAS_CALL_FAR_RM
    const uint32_t vec          = (fetchdat & 0xff) << 2;
    int            jump_slow[6];
    int            nr_jump_slow = 0;
    int            sp_reg;

    if ((msw & 1) || cpu_debug_regs_486 || !load_cs_rm_ok() || (reg_last_version[IREG_GET_REG(IREG_temp0)] + 4 > REG_VERSION_MAX) ||
        (reg_last_version[IREG_GET_REG(IREG_temp1)] + 40 > REG_VERSION_MAX) || (reg_last_version[IREG_GET_REG(IREG_temp3)] + 16 > REG_VERSION_MAX) ||
        (reg_last_version[IREG_GET_REG(IREG_eaaddr)] + 8 > REG_VERSION_MAX) || (reg_last_version[IREG_GET_REG(IREG_flags)] + 12 > REG_VERSION_MAX))
        return 0;

    codegen_mark_code_present(block, cs + op_pc, 1);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    uop_MOV_IMM(ir, IREG_pc, op_pc);
    call_flags_rebuild(ir, jit_flags_rebuild);

    nr_jump_slow = load_cs_rm_tests(ir, 0, jump_slow);
    uop_MOV_REG_PTR(ir, IREG_temp2, &trap);
#    ifdef USE_AUTOMATION
    uop_MOV_REG_PTR(ir, IREG_temp3, &automation_int_on);
    uop_OR(ir, IREG_temp2, IREG_temp2, IREG_temp3);
#    endif
    jump_slow[nr_jump_slow++] = uop_CMP_IMM_JNZ_DEST(ir, IREG_temp2, 0);
    uop_MOV_REG_PTR(ir, IREG_temp2, &idt.limit);
    uop_MOV_IMM(ir, IREG_temp3, vec + 3);
    jump_slow[nr_jump_slow++] = uop_CMP_JB_DEST(ir, IREG_temp2, IREG_temp3);

    /*Charged here and not with the accumulator: a device behind the stack can
      read the clock*/
    uop_SUB_IMM(ir, IREG_cycles, IREG_cycles, timing_int);
    sp_reg = LOAD_SP_WITH_OFFSET(ir, -2);
    uop_MEM_STORE_REG(ir, IREG_SS_base, sp_reg, IREG_flags);
    sp_reg = LOAD_SP_WITH_OFFSET(ir, -4);
    uop_MEM_STORE_REG(ir, IREG_SS_base, sp_reg, IREG_CS_seg_W);
    sp_reg = LOAD_SP_WITH_OFFSET(ir, -6);
    uop_MEM_STORE_IMM_16(ir, IREG_SS_base, sp_reg, (op_pc + 1) & 0xffff);
    SUB_SP(ir, 6);
    uop_AND_IMM(ir, IREG_flags, IREG_flags, (uint16_t) ~(I_FLAG | T_FLAG));
    uop_MOV_REG_PTR(ir, IREG_temp3, &idt.base);
    uop_MEM_LOAD_ABS(ir, IREG_temp0_W, IREG_temp3, vec);
    uop_MEM_LOAD_ABS(ir, IREG_temp1_W, IREG_temp3, vec + 2);
    uop_MOVZX(ir, IREG_pc, IREG_temp0_W);
    load_cs_rm(ir, IREG_temp1_W, 0, 0);
    uop_SUB_IMM(ir, IREG_cycles, IREG_cycles, timing_int_rm);
    uop_JMP(ir, codegen_exit_rout);
    codegen_exit_stamp(ir, 1);

    for (int c = 0; c < nr_jump_slow; c++)
        uop_set_jump_dest(ir, jump_slow[c]);
    /*Answers 1, which leaves the block*/
    uop_CALL_INSTRUCTION_FUNC(ir, x86_dynarec_opcodes[(opcode | op_32) & 0x3ff], fetchdat);

    codegen_flags_changed = 0;
    return -1;
#else
    (void) block;
    (void) ir;
    (void) opcode;
    (void) fetchdat;
    (void) op_32;
    (void) op_pc;
    return 0;
#endif
}
