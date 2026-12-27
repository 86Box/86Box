#if defined __loongarch_lp64

/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          LoongArch64 backend for the "new" dynamic recompiler -
 *          initialization (block-0 load/store stubs, gpf/exit), the block
 *          prologue/epilogue and rounding-mode control.
 */

#    include <inttypes.h>
#    include <stdint.h>
#    include <stdlib.h>
#    include <86box/86box.h>
#    include "cpu.h"
#    include <86box/mem.h>
#    include <86box/plat.h>
#    include <86box/plat_unused.h>

#    include "codegen.h"
#    include "codegen_allocator.h"
#    include "codegen_backend.h"
#    include "codegen_backend_loongarch64_defs.h"
#    include "codegen_backend_loongarch64.h"
#    include "codegen_reg.h"
#    include "codegen_ir_defs.h"
#    include "x86.h"
#    include "x86seg_common.h"
#    include "x86seg.h"
#    include "x87_sf.h"
#    include "x87.h"

void *codegen_mem_load_byte;
void *codegen_mem_load_word;
void *codegen_mem_load_long;
void *codegen_mem_load_word_ea;
void *codegen_mem_load_long_ea;
void *codegen_mem_load_quad;
void *codegen_mem_load_single;
void *codegen_mem_load_double;

void *codegen_mem_store_byte;
void *codegen_mem_store_word;
void *codegen_mem_store_long;
void *codegen_mem_store_quad;
void *codegen_mem_store_single;
void *codegen_mem_store_double;

void *codegen_fp_round;
void *codegen_fp_round_quad;

void *codegen_gpf_rout;
void *codegen_ss_rout;
void *codegen_exit_rout;

host_reg_def_t codegen_host_reg_list[CODEGEN_HOST_REGS] = {
    { REG_S0, 0},
    { REG_S1, 0},
    { REG_S2, 0},
    { REG_S3, 0},
    { REG_S4, 0},
    { REG_S5, 0},
    { REG_S6, 0},
    { REG_S7, 0},
    { REG_S8, 0}
};

/* $fs0-$fs7 = f24-f31, callee-saved; saved/restored by the block
   prologue/epilogue rather than leaving the FP set unsaved. */
host_reg_def_t codegen_host_fp_reg_list[CODEGEN_HOST_FP_REGS] = {
    { REG_F24, 0},
    { REG_F25, 0},
    { REG_F26, 0},
    { REG_F27, 0},
    { REG_F28, 0},
    { REG_F29, 0},
    { REG_F30, 0},
    { REG_F31, 0}
};

/*In - A0 = address
  Out - A0 = data, A1 = abrt

  SRLI.D  T0, A0, 12          ;page
  SLLI.D  T0, T0, 3
  MOV     T1, readlookup2
  LDX.D   T1, T1, T0          ;entry
  * (size > 1) ANDI T2, A0, size-1 ;BNE -> misaligned/slow
  ADDI.D  T2, T1, 1           ;entry == -1 ?
  BEQ     T2, zero, -> slow
  LDX.[BU/HU/WU] A0, T1, A0   ;or ADD.D + FLD for the float forms
  MOV     A1, 0
  RET
  slow:
  ADDI.D  sp, sp, -16
  ST.D    ra, sp, 0
  BL      readmembl / readmemwl / readmemll / readmemql (float forms reuse
          readmemll/writememll - the value travels as raw bits in A0/A1)
  [float: MOVGR2FR V_TEMP, A0]
  LDRBU   A1, cpu_state.abrt
  LD.D    ra, sp, 0
  ADDI.D  sp, sp, 16
  JIRL    zero, ra, 0
*/
static void *
build_load_routine(codeblock_t *block, int size, int is_float, int ea_rule)
{
    uint32_t *branch_offset;
    uint32_t *misaligned_offset = NULL;
    uint32_t *aligned_offset;
    void     *entry;

    codegen_alloc(block, ea_rule ? 160 : 140);
    entry = &block_write_data[block_pos];
    host_loong64_SHR_D_IMM(block, REG_TEMP, REG_A0, 12);
    host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 3);
    host_loong64_mov_imm(block, REG_TEMP2, (uint64_t) (uintptr_t) readlookup2);
    host_loong64_LDRX_REG(block, REG_TEMP2, REG_TEMP2, REG_TEMP);
    if (ea_rule) {
        host_loong64_ANDI(block, REG_TEMP3, REG_A0, size - 1);
        aligned_offset = host_loong64_BEQ_(block, REG_TEMP3, REG_ZERO);
        host_loong64_ANDI(block, REG_TEMP3, REG_A0, 0xfff);
        host_loong64_ORI(block, REG_TEMP, REG_ZERO, 0xffc);
        misaligned_offset = host_loong64_BLTU_(block, REG_TEMP, REG_TEMP3);
        host_loong64_branch_set_offset(aligned_offset, &block_write_data[block_pos]);
    } else if (size != 1) {
        host_loong64_ANDI(block, REG_TEMP3, REG_A0, size - 1);
        misaligned_offset = host_loong64_BNE_(block, REG_TEMP3, REG_ZERO);
    }
    host_loong64_ADDI_D(block, REG_TEMP3, REG_TEMP2, 1);
    branch_offset = host_loong64_BEQ_(block, REG_TEMP3, REG_ZERO);
    if (size == 1 && !is_float)
        host_loong64_LDRB_REG(block, REG_A0, REG_TEMP2, REG_A0);
    else if (size == 2 && !is_float)
        host_loong64_LDRH_REG(block, REG_A0, REG_TEMP2, REG_A0);
    else if (size == 4 && !is_float)
        host_loong64_LDR_REG(block, REG_A0, REG_TEMP2, REG_A0);
    else if ((size == 4 && is_float) || size == 8) {
        host_loong64_ADDX_REG(block, REG_TEMP3, REG_TEMP2, REG_A0);
        if (size == 4)
            host_loong64_FLD_S_IMM(block, REG_V_TEMP, REG_TEMP3, 0);
        else
            host_loong64_FLD_D_IMM(block, REG_V_TEMP, REG_TEMP3, 0);
    } else
        fatal("build_load_routine - unknown size %i\n", size);
    host_loong64_MOV_W(block, REG_A1, REG_ZERO);
    /*Fast-path exit: return here. Falling through re-runs the C mem op and
      overwrites A1 with cpu_state.abrt, so the block's abort check would
      test garbage instead of the stub's success flag. */
    host_loong64_RET(block);

    host_loong64_branch_set_offset(branch_offset, &block_write_data[block_pos]);
    if (size != 1)
        host_loong64_branch_set_offset(misaligned_offset, &block_write_data[block_pos]);

    host_loong64_ADDI_D(block, REG_R3, REG_R3, -16);
    host_loong64_STRX_IMM(block, REG_RA, REG_R3, 0);
    if (size == 1)
        host_loong64_call(block, (void *) readmembl);
    else if (size == 2)
        host_loong64_call(block, ea_rule ? (void *) readmemwl_eam : (void *) readmemwl);
    else if (size == 4)
        host_loong64_call(block, ea_rule ? (void *) readmemll_eam : (void *) readmemll);
    else if (size == 8)
        host_loong64_call(block, (void *) readmemql);
    else
        fatal("build_load_routine - unknown size %i\n", size);
    if (size == 4 && is_float)
        host_loong64_MOVGR2FR_W(block, REG_V_TEMP, REG_A0);
    else if (size == 8)
        host_loong64_MOVGR2FR_D(block, REG_V_TEMP, REG_A0);
    codegen_direct_read_8(block, REG_A1, &cpu_state.abrt);
    host_loong64_LDRX_IMM(block, REG_RA, REG_R3, 0);
    host_loong64_ADDI_D(block, REG_R3, REG_R3, 16);
    host_loong64_RET(block);
    return entry;
}

static void *
build_store_routine(codeblock_t *block, int size, int is_float)
{
    uint32_t *branch_offset;
    uint32_t *misaligned_offset = NULL;
    void     *entry;

    /*In - A0 = address, A1 = data (or V_TEMP for the float forms)
      Out - A1 = abrt*/
    codegen_alloc(block, 140);
    entry = &block_write_data[block_pos];
    host_loong64_SHR_D_IMM(block, REG_TEMP, REG_A0, 12);
    host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 3);
    host_loong64_mov_imm(block, REG_TEMP2, (uint64_t) (uintptr_t) writelookup2);
    host_loong64_LDRX_REG(block, REG_TEMP2, REG_TEMP2, REG_TEMP);
    if (size != 1) {
        host_loong64_ANDI(block, REG_TEMP3, REG_A0, size - 1);
        misaligned_offset = host_loong64_BNE_(block, REG_TEMP3, REG_ZERO);
    }
    host_loong64_ADDI_D(block, REG_TEMP3, REG_TEMP2, 1);
    branch_offset = host_loong64_BEQ_(block, REG_TEMP3, REG_ZERO);
    if (size == 1 && !is_float)
        host_loong64_STRB_REG(block, REG_A1, REG_TEMP2, REG_A0);
    else if (size == 2 && !is_float)
        host_loong64_STRH_REG(block, REG_A1, REG_TEMP2, REG_A0);
    else if (size == 4 && !is_float)
        host_loong64_STR_REG(block, REG_A1, REG_TEMP2, REG_A0);
    else if ((size == 4 && is_float) || size == 8) {
        host_loong64_ADDX_REG(block, REG_TEMP3, REG_TEMP2, REG_A0);
        if (size == 4)
            host_loong64_FST_S_IMM(block, REG_V_TEMP, REG_TEMP3, 0);
        else
            host_loong64_FST_D_IMM(block, REG_V_TEMP, REG_TEMP3, 0);
    } else
        fatal("build_store_routine - unknown size %i\n", size);
    host_loong64_MOV_W(block, REG_A1, REG_ZERO);
    /*Fast-path exit: return here. Falling through re-runs the C mem op and
      overwrites A1 with cpu_state.abrt, so the block's abort check would
      test garbage instead of the stub's success flag. */
    host_loong64_RET(block);

    host_loong64_branch_set_offset(branch_offset, &block_write_data[block_pos]);
    if (size != 1)
        host_loong64_branch_set_offset(misaligned_offset, &block_write_data[block_pos]);

    host_loong64_ADDI_D(block, REG_R3, REG_R3, -16);
    host_loong64_STRX_IMM(block, REG_RA, REG_R3, 0);
    if (size == 4 && is_float)
        host_loong64_MOVFR2GR_S(block, REG_A1, REG_V_TEMP);
    else if (size == 8)
        host_loong64_MOVFR2GR_D(block, REG_A1, REG_V_TEMP);
    if (size == 1)
        host_loong64_call(block, (void *) writemembl);
    else if (size == 2)
        host_loong64_call(block, (void *) writememwl);
    else if (size == 4)
        host_loong64_call(block, (void *) writememll);
    else if (size == 8)
        host_loong64_call(block, (void *) writememql);
    else
        fatal("build_store_routine - unknown size %i\n", size);
    codegen_direct_read_8(block, REG_A1, &cpu_state.abrt);
    host_loong64_LDRX_IMM(block, REG_RA, REG_R3, 0);
    host_loong64_ADDI_D(block, REG_R3, REG_R3, 16);
    host_loong64_RET(block);
    return entry;
}

static void
build_loadstore_routines(codeblock_t *block)
{
    codegen_mem_load_byte    = build_load_routine(block, 1, 0, 0);
    codegen_mem_load_word    = build_load_routine(block, 2, 0, 0);
    codegen_mem_load_long    = build_load_routine(block, 4, 0, 0);
    codegen_mem_load_word_ea = build_load_routine(block, 2, 0, 1);
    codegen_mem_load_long_ea = build_load_routine(block, 4, 0, 1);
    codegen_mem_load_quad    = build_load_routine(block, 8, 0, 0);
    codegen_mem_load_single  = build_load_routine(block, 4, 1, 0);
    codegen_mem_load_double  = build_load_routine(block, 8, 1, 0);

    codegen_mem_store_byte   = build_store_routine(block, 1, 0);
    codegen_mem_store_word   = build_store_routine(block, 2, 0);
    codegen_mem_store_long   = build_store_routine(block, 4, 0);
    codegen_mem_store_quad   = build_store_routine(block, 8, 0);
    codegen_mem_store_single = build_store_routine(block, 4, 1);
    codegen_mem_store_double = build_store_routine(block, 8, 1);
}

/*JIT-built x87 rounding tables: decode cpu_state.new_fp_control (the raw
  x87 RC, 0=RN 1=RD 2=RU 3=RZ) and apply the matching fixed-rounding
  ftintr* form. Static rounding variants mean FCSR.RM is never touched,
  so no save/restore and no host rounding side effects. Convention:
  value in REG_V_TEMP (F0) as a double; the integer result is left in
  REG_V_TEMP (F0[31:0] for the W table, F0[63:0] for the quad table);
  callers bridge to GPRs via movfr2gr as needed. RA is not clobbered -
  there are no calls inside, so no frame is needed. Stub layout:
    ld.w mode; andi 3; beq 1->down; beq 2->up; beq 3->chop;
    ftintrne; b -> ret; down: ftintrm; b -> ret; up: ftintrp; b -> ret;
    chop: ftintrz (falls through); ret: RET.
  All branch offsets are computed from the fixed layout below.*/
static void
build_fp_round_routine(codeblock_t *block, int is_quad)
{
    uint32_t *branch_down, *branch_up, *branch_chop;
    uint32_t *branch_ret, *branch_ret2, *branch_ret3;

    codegen_alloc(block, 144);
    host_loong64_LDR_W_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.new_fp_control - (uintptr_t) &cpu_state);
    host_loong64_ANDI(block, REG_TEMP, REG_TEMP, 3);

    host_loong64_ORI(block, REG_TEMP2, REG_ZERO, 1);
    branch_down = host_loong64_BEQ_(block, REG_TEMP, REG_TEMP2); /*x87 1 = RD (-inf)*/
    host_loong64_ORI(block, REG_TEMP2, REG_ZERO, 2);
    branch_up = host_loong64_BEQ_(block, REG_TEMP, REG_TEMP2);   /*x87 2 = RU (+inf)*/
    host_loong64_ORI(block, REG_TEMP2, REG_ZERO, 3);
    branch_chop = host_loong64_BEQ_(block, REG_TEMP, REG_TEMP2); /*x87 3 = RZ (chop)*/

    if (is_quad)
        host_loong64_FTINTRNE_L_D(block, REG_V_TEMP, REG_V_TEMP);
    else
        host_loong64_FTINTRNE_W_D(block, REG_V_TEMP, REG_V_TEMP);
    branch_ret = host_loong64_B_(block);

    /*down: ftintrm (x87 1 = RD, round toward -inf).*/
    host_loong64_branch_set_offset(branch_down, &block_write_data[block_pos]);
    if (is_quad)
        host_loong64_FTINTRM_L_D(block, REG_V_TEMP, REG_V_TEMP);
    else
        host_loong64_FTINTRM_W_D(block, REG_V_TEMP, REG_V_TEMP);
    branch_ret2 = host_loong64_B_(block);

    /*up: ftintrp (x87 2 = RU, round toward +inf).*/
    host_loong64_branch_set_offset(branch_up, &block_write_data[block_pos]);
    if (is_quad)
        host_loong64_FTINTRP_L_D(block, REG_V_TEMP, REG_V_TEMP);
    else
        host_loong64_FTINTRP_W_D(block, REG_V_TEMP, REG_V_TEMP);
    branch_ret3 = host_loong64_B_(block);

    /*chop: ftintrz (x87 3 = RZ, round toward zero) - falls through to ret.*/
    host_loong64_branch_set_offset(branch_chop, &block_write_data[block_pos]);
    if (is_quad)
        host_loong64_FTINTRZ_L_D(block, REG_V_TEMP, REG_V_TEMP);
    else
        host_loong64_FTINTRZ_W_D(block, REG_V_TEMP, REG_V_TEMP);

    /*Common ret (RA is live at entry; nothing here clobbers it).*/
    host_loong64_branch_set_offset(branch_ret, &block_write_data[block_pos]);
    host_loong64_branch_set_offset(branch_ret2, &block_write_data[block_pos]);
    host_loong64_branch_set_offset(branch_ret3, &block_write_data[block_pos]);
    host_loong64_RET(block);
}

/*Emits the register restores shared by codegen_exit_rout and the block
  epilogue.*/
static void
codegen_backend_restore_saves(codeblock_t *block)
{
    host_loong64_LDRX_IMM(block, REG_RA, REG_R3, LOONG64_STACKOFF_RA);
    host_loong64_LDRX_IMM(block, REG_CPUSTATE, REG_R3, LOONG64_STACKOFF_CPUSTATE);
    for (int reg = REG_S0; reg <= REG_S8; reg++)
        host_loong64_LDRX_IMM(block, reg, REG_R3, LOONG64_STACKOFF_INT(reg));
    for (int freg = REG_F24; freg <= REG_F31; freg++)
        host_loong64_FLD_D_IMM(block, freg, REG_R3, LOONG64_STACKOFF_FP(freg));
}

void
codegen_backend_init(void)
{
    codeblock_t *block;
    uint8_t      large_block = 0;
    uint8_t      large_hash  = 0;
    uint64_t     fcsr0;

    codeblock      = plat_mmap(BLOCK_SIZE * sizeof(codeblock_t), 0, &large_block);
    codeblock_hash = plat_mmap(HASH_SIZE * sizeof(codeblock_t *), 0, &large_hash);

    if (large_block)
        pclog("Allocated %" PRIu64 " bytes of large pages for codeblock pointers\n", (uint64_t) (BLOCK_SIZE * sizeof(codeblock_t)));
    if (large_hash)
        pclog("Allocated %" PRIu64 " bytes of large pages for codeblock hashes\n", (uint64_t) (HASH_SIZE * sizeof(codeblock_t *)));

    for (int c = 0; c < BLOCK_SIZE; c++) {
        codeblock[c].valid = 0;
    }

    block_current         = 0;
    block_pos             = 0;
    block                 = &codeblock[block_current];
    block->head_mem_block = codegen_allocator_allocate(NULL, block_current);
    block->data           = codeblock_allocator_get_ptr(block->head_mem_block);
    block_write_data      = block->data;

    build_loadstore_routines(block);

    /*JIT-built x87 rounding tables (decoded from the raw x87 mode in
      cpu_state.new_fp_control; no FCSR switching involved).*/
    codegen_fp_round      = &block_write_data[block_pos];
    build_fp_round_routine(block, 0);
    codegen_fp_round_quad = &block_write_data[block_pos];
    build_fp_round_routine(block, 1);

    codegen_alloc(block, 128);
    codegen_gpf_rout = &block_write_data[block_pos];
    host_loong64_mov_imm(block, REG_ARG0, 0);
    host_loong64_mov_imm(block, REG_ARG1, 0);
    host_loong64_call(block, (void *) x86gpf);

    codegen_exit_rout = &block_write_data[block_pos];
    codegen_backend_restore_saves(block);
    host_loong64_ADDI_D(block, REG_R3, REG_R3, LOONG64_PROLOGUE_FRAME);
    host_loong64_RET(block);

    /*#SS(0): an operand through SS outside its limit (CHECK_SEG_LIMITS)*/
    codegen_alloc(block, 40);
    codegen_ss_rout = &block_write_data[block_pos];
    host_loong64_mov_imm(block, REG_ARG0, 0);
    host_loong64_mov_imm(block, REG_ARG1, 0);
    host_loong64_call(block, (void *) x86ss);
    host_loong64_B(block, codegen_exit_rout);

    block_write_data = NULL;

    codegen_allocator_clean_blocks(block->head_mem_block);

    /*Read FCSR0 into cpu_state.old_fp_control. The
      x87 mode is stored raw in new_fp_control by codegen_set_rounding_mode
      and decoded by the (M3) fp_round tables - no FCSR switching needed.*/
    asm volatile("movfcsr2gr %0, $fcsr0"
                 : "=r"(fcsr0));
    if (fcsr0 & 0x1f)
        fatal("codegen_backend_loongarch64_init: FCSR0 enables are not clear (%08" PRIx64 ") - FP exceptions would trap\n", fcsr0);
    cpu_state.old_fp_control = fcsr0;
}

void
codegen_set_rounding_mode(int mode)
{
    /*Store the raw x87 rounding mode (0=RN, 1=RD, 2=RU, 3=RZ); the
      JIT-built codegen_fp_round(_quad) tables decode it directly (they
      use the static ftintr* forms, so no FCSR switching is involved). */
    if (mode < 0 || mode > 3)
        fatal("codegen_set_rounding_mode - invalid mode\n");
    cpu_state.new_fp_control = mode;
}

/*Save set: $ra, REG_CPUSTATE ($r22), $s0-$s8 and $fs0-$fs7. SP+16..56 is
  left free for the generic IREG_temp / TOP-diff stack slots; see
  LOONG64_PROLOGUE_FRAME in the backend header.*/
void
codegen_backend_prologue(codeblock_t *block)
{
    block_pos = BLOCK_START;

    host_loong64_ADDI_D(block, REG_R3, REG_R3, -LOONG64_PROLOGUE_FRAME);
    host_loong64_STRX_IMM(block, REG_RA, REG_R3, LOONG64_STACKOFF_RA);
    host_loong64_STRX_IMM(block, REG_CPUSTATE, REG_R3, LOONG64_STACKOFF_CPUSTATE);
    for (int reg = REG_S0; reg <= REG_S8; reg++)
        host_loong64_STRX_IMM(block, reg, REG_R3, LOONG64_STACKOFF_INT(reg));
    for (int freg = REG_F24; freg <= REG_F31; freg++)
        host_loong64_FST_D_IMM(block, freg, REG_R3, LOONG64_STACKOFF_FP(freg));

    host_loong64_mov_imm(block, REG_CPUSTATE, (uint64_t) (uintptr_t) &cpu_state);

    if (block->flags & CODEBLOCK_HAS_FPU) {
        host_loong64_LDR_W_IMM(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.TOP - (uintptr_t) &cpu_state);
        host_loong64_ADD_W_IMM(block, REG_TEMP, REG_TEMP, -(block->TOP));
        host_loong64_STR_W_IMM(block, REG_TEMP, REG_R3, IREG_TOP_diff_stack_offset);
    }
}

void
codegen_backend_epilogue(codeblock_t *block)
{
    codegen_backend_restore_saves(block);
    host_loong64_ADDI_D(block, REG_R3, REG_R3, LOONG64_PROLOGUE_FRAME);
    host_loong64_RET(block);

    codegen_allocator_clean_blocks(block->head_mem_block);
}

#endif
