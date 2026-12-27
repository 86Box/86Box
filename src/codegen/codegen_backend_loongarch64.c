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
#    include <stddef.h>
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
#    include "codegen_ir.h"
#    include "codegen_ops_rep.h"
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
void *codegen_rep_rout[2][3][2];
void *codegen_load_seg_rout[5];
void *codegen_retf_rout[2][2];
void *codegen_call_far_rout[2][2];

/*Entries to the exit routines that take 1..n cycles off cycles first, one
  per routine and count, so an exit that charges them keeps its single
  branch and changes only its target (codegen_exit_dest).*/
#    define EXIT_CHARGED_EXIT 128
#    define EXIT_CHARGED_GPF  64
#    define EXIT_CHARGED_SS   32
static void *codegen_exit_charged[EXIT_CHARGED_EXIT];
static void *codegen_gpf_charged[EXIT_CHARGED_GPF];
static void *codegen_ss_charged[EXIT_CHARGED_SS];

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

/*A misaligned load that stays inside its page and has a read lookup: what
  readmemwl(), readmemll() and readmemql() do on their in-page branch, the
  timing_misaligned charge under the same Cyrix alignment rule and the load
  through the lookup. A page crossing or a missing lookup branches to the C
  path through to_c[0] and to_c[1].
  In - A0 = zero-extended 32-bit address, A1 = readlookup2[] entry*/
static void
build_load_misaligned(codeblock_t *block, int size, int is_float, uint32_t **to_c)
{
    uint32_t *skip   = NULL;
    uint32_t *charge = NULL;

    /*The last byte is in the next page when bit 12 differs.*/
    host_loong64_ADDI_W(block, REG_A2, REG_A0, size - 1);
    host_loong64_XOR_REG(block, REG_A2, REG_A2, REG_A0);
    host_loong64_UBFX_D(block, REG_A2, REG_A2, 12, 1);
    to_c[0] = host_loong64_BNE_(block, REG_A2, REG_ZERO);
    host_loong64_ADDI_D(block, REG_A2, REG_A1, 1);
    to_c[1] = host_loong64_BEQ_(block, REG_A2, REG_ZERO);

    /*readmem*l() clears high_page on every call; checkio()'s I/O map read
      through readmemw_n() does not and would see a stale one.*/
    host_loong64_MOVX_IMM(block, REG_A2, (uint64_t) (uintptr_t) &high_page);
    host_loong64_STRB_IMM(block, REG_ZERO, REG_A2, 0);

    if (size != 8) {
        host_loong64_MOVX_IMM(block, REG_A2, (uint64_t) (uintptr_t) &cpu_cyrix_alignment);
        host_loong64_LDR_W_IMM(block, REG_A2, REG_A2, 0);
        charge = host_loong64_BEQ_(block, REG_A2, REG_ZERO);
        host_loong64_ANDI(block, REG_A2, REG_A0, 7);
        if (size == 2) {
            host_loong64_ORI(block, REG_A3, REG_ZERO, 7);
            skip = host_loong64_BNE_(block, REG_A2, REG_A3);
        } else {
            host_loong64_ORI(block, REG_A3, REG_ZERO, 4);
            skip = host_loong64_BGEU_(block, REG_A3, REG_A2);
        }
        host_loong64_branch_set_offset(charge, &block_write_data[block_pos]);
    }
    host_loong64_MOVX_IMM(block, REG_A2, (uint64_t) (uintptr_t) &timing_misaligned);
    host_loong64_LDR_W_IMM(block, REG_A2, REG_A2, 0);
    codegen_direct_read_32(block, REG_A3, &cpu_state._cycles);
    host_loong64_SUB_W_REG(block, REG_A3, REG_A3, REG_A2);
    codegen_direct_write_32(block, &cpu_state._cycles, REG_A3);
    if (skip)
        host_loong64_branch_set_offset(skip, &block_write_data[block_pos]);

    if (size == 2)
        host_loong64_LDRH_REG(block, REG_A0, REG_A1, REG_A0);
    else if (size == 4 && !is_float)
        host_loong64_LDR_REG(block, REG_A0, REG_A1, REG_A0);
    else if (size == 4 && is_float)
        host_loong64_FLD_S_REG(block, REG_V_TEMP, REG_A1, REG_A0);
    else
        host_loong64_FLD_D_REG(block, REG_V_TEMP, REG_A1, REG_A0);
    host_loong64_MOV_REG(block, REG_A1, REG_ZERO);
    host_loong64_RET(block);
}

/*Where each routine goes on past its table lookup, and where a store
  routine takes an aligned address with no entry, for blocks that make the
  lookup themselves and enter there (codegen_mem_routine_entry()): loads
  with A0 = address and A1 = entry, stores with A0 = address, A1 = data
  (or V_TEMP), A2 = page number and A3 = entry.*/
static struct {
    void *routine;
    void *looked_up;
    void *no_entry;
} mem_routine_entries[16];
static int nr_mem_routine_entries;

static void
mem_routine_looked_up(void *routine)
{
    if (nr_mem_routine_entries == 16)
        fatal("mem_routine_looked_up - table full\n");
    mem_routine_entries[nr_mem_routine_entries].routine     = routine;
    mem_routine_entries[nr_mem_routine_entries++].looked_up = &block_write_data[block_pos];
}

static void
mem_routine_no_entry(void)
{
    mem_routine_entries[nr_mem_routine_entries - 1].no_entry = &block_write_data[block_pos];
}

void *
codegen_mem_routine_entry(void *routine, int no_entry)
{
    for (int c = 0; c < nr_mem_routine_entries; c++) {
        if (mem_routine_entries[c].routine == routine)
            return no_entry ? mem_routine_entries[c].no_entry : mem_routine_entries[c].looked_up;
    }
    fatal("codegen_mem_routine_entry - unknown routine %p\n", routine);
    return NULL;
}

/*In, out - as routine, whose lookup it leaves to it.
  Preserves A0, A1, and REG_V_TEMP across the check before tail-jumping.*/
void *
codegen_build_late_routine(codeblock_t *block, void *routine, int kind, int size)
{
    const x86seg *seg = (kind == LATE_DS) ? &cpu_state.seg_ds : &cpu_state.seg_ss;
    uint32_t     *fault[2];
    void         *entry;

    codegen_alloc(block, 128);
    entry = &block_write_data[block_pos];
    host_loong64_LDR_W_IMM(block, REG_A2, REG_CPUSTATE, (int) ((uintptr_t) &seg->limit_low - (uintptr_t) &cpu_state));
    fault[0] = host_loong64_BLTU_(block, REG_A0, REG_A2);
    if (kind == LATE_SS_TOP) {
        host_loong64_ADDI_D(block, REG_A2, REG_A0, size - 1);
        host_loong64_SHR_D_IMM(block, REG_A2, REG_A2, 32);
        fault[1] = host_loong64_BNE_(block, REG_A2, REG_ZERO);
    }
    host_loong64_jump(block, (uintptr_t) routine);
    for (int c = 0; c < ((kind == LATE_SS_TOP) ? 2 : 1); c++)
        host_loong64_branch_set_offset(fault[c], &block_write_data[block_pos]);
    host_loong64_ADDI_D(block, REG_R3, REG_R3, -16);
    host_loong64_STRX_IMM(block, REG_RA, REG_R3, 0);
    host_loong64_mov_imm(block, REG_ARG0, 0);
    host_loong64_mov_imm(block, REG_ARG1, 0);
    host_loong64_call(block, (kind == LATE_DS) ? (void *) x86gpf : (void *) x86ss);
    codegen_direct_read_8(block, REG_A1, &cpu_state.abrt);
    host_loong64_LDRX_IMM(block, REG_RA, REG_R3, 0);
    host_loong64_ADDI_D(block, REG_R3, REG_R3, 16);
    host_loong64_RET(block);
    return entry;
}

/*In - A0 = zero-extended 32-bit address
  Out - A0 = data (or V_TEMP for float/double/quad), A1 = abrt
  ea_rule: take the direct load whenever aligned or at most 0xffc into its
  page, matching geteaw()/geteal().*/
static void *
build_load_routine(codeblock_t *block, int size, int is_float, int ea_rule)
{
    uint32_t *branch_offset;
    uint32_t *misaligned_offset = NULL;
    uint32_t *aligned_offset;
    uint32_t *to_c[2];
    void     *entry;
    int       has_misaligned = !ea_rule && (size != 1);

    codegen_alloc(block, 128);
    entry = &block_write_data[block_pos];
    host_loong64_SHR_D_IMM(block, REG_A1, REG_A0, 12);
    host_loong64_MOVX_IMM(block, REG_A2, (uint64_t) (uintptr_t) readlookup2);
    host_loong64_ALSL_D(block, REG_A2, REG_A1, REG_A2, 3);
    host_loong64_LDRX_IMM(block, REG_A1, REG_A2, 0);
    codegen_alloc(block, 4);
    mem_routine_looked_up(entry);
    if (ea_rule) {
        host_loong64_ANDI(block, REG_A2, REG_A0, size - 1);
        aligned_offset = host_loong64_BEQ_(block, REG_A2, REG_ZERO);
        host_loong64_ANDI(block, REG_A2, REG_A0, 0xfff);
        host_loong64_ORI(block, REG_A3, REG_ZERO, 0xffc);
        misaligned_offset = host_loong64_BLTU_(block, REG_A3, REG_A2);
        host_loong64_branch_set_offset(aligned_offset, &block_write_data[block_pos]);
    } else if (size != 1) {
        host_loong64_ANDI(block, REG_A2, REG_A0, size - 1);
        misaligned_offset = host_loong64_BNE_(block, REG_A2, REG_ZERO);
    }
    host_loong64_ADDI_D(block, REG_A2, REG_A1, 1);
    branch_offset = host_loong64_BEQ_(block, REG_A2, REG_ZERO);
    if (size == 1 && !is_float)
        host_loong64_LDRB_REG(block, REG_A0, REG_A1, REG_A0);
    else if (size == 2 && !is_float)
        host_loong64_LDRH_REG(block, REG_A0, REG_A1, REG_A0);
    else if (size == 4 && !is_float)
        host_loong64_LDR_REG(block, REG_A0, REG_A1, REG_A0);
    else if (size == 4 && is_float)
        host_loong64_FLD_S_REG(block, REG_V_TEMP, REG_A1, REG_A0);
    else if (size == 8)
        host_loong64_FLD_D_REG(block, REG_V_TEMP, REG_A1, REG_A0);
    else
        fatal("build_load_routine - unknown size %i\n", size);
    host_loong64_MOV_REG(block, REG_A1, REG_ZERO);
    host_loong64_RET(block);

    if (has_misaligned) {
        codegen_alloc(block, 4);
        host_loong64_branch_set_offset(misaligned_offset, &block_write_data[block_pos]);
        build_load_misaligned(block, size, is_float, to_c);
        codegen_alloc(block, 4);
        host_loong64_branch_set_offset(to_c[0], &block_write_data[block_pos]);
        host_loong64_branch_set_offset(to_c[1], &block_write_data[block_pos]);
    }
    codegen_alloc(block, 4);
    host_loong64_branch_set_offset(branch_offset, &block_write_data[block_pos]);
    if (ea_rule)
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

#    if !defined(USE_GDBSTUB)
static void
build_store_logical_addr(codeblock_t *block)
{
    host_loong64_MOVX_IMM(block, REG_T3, (uint64_t) (uintptr_t) &mem_logical_addr);
    host_loong64_STR_W_IMM(block, REG_A0, REG_T3, 0);
    host_loong64_MOVX_IMM(block, REG_T3, (uint64_t) (uintptr_t) &high_page);
    host_loong64_STRB_IMM(block, REG_ZERO, REG_T3, 0);
}

/*The store when it changes no mask: A5 = page->mem.*/
static void
build_store_fast_data(codeblock_t *block, int size)
{
    host_loong64_MOVX_IMM(block, REG_T5, (uint64_t) (uintptr_t) &high_page);
    host_loong64_STRB_IMM(block, REG_ZERO, REG_T5, 0);
    host_loong64_ANDI(block, REG_T6, REG_A0, 0xfff);
    if (size == 1)
        host_loong64_STRB_REG(block, REG_A1, REG_A5, REG_T6);
    else if (size == 2)
        host_loong64_STRH_REG(block, REG_A1, REG_A5, REG_T6);
    else
        host_loong64_STR_REG(block, REG_A1, REG_A5, REG_T6);
    host_loong64_MOV_REG(block, REG_A1, REG_ZERO);
    host_loong64_RET(block);
}

/*An aligned byte, word or dword store to a RAM page whose writes are tracked
  (page_lookup): what writemem*l() and mem_write_ram*_page() do, without the
  two calls. The store never reaches the next 64-byte chunk, so only one dirty
  bit and one byte-mask word change. Anything else returns through to_c[] to
  the C path.
  In - A0 = zero-extended 32-bit address, A1 = data, A2 = page number.
  Returns the number of to_c[] branches.*/
static int
build_store_tracked(codeblock_t *block, int size, uint32_t **to_c)
{
    uint32_t *done[3];
    uint32_t *not_full;
    uint32_t *marked[2];
    uint32_t *fast_skip[4];
    uint32_t *full_skip;
    uint32_t *add_evict;
#        ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    uint32_t *same_epoch;
#        endif
    int       nr_to_c   = 0;
    int       byte_mask = (1 << size) - 1;
    void     *write_fn;
    int       write_offset;

    if (size == 1) {
        write_fn     = (void *) mem_write_ramb_page;
        write_offset = (int) offsetof(page_t, write_b);
    } else if (size == 2) {
        write_fn     = (void *) mem_write_ramw_page;
        write_offset = (int) offsetof(page_t, write_w);
    } else {
        write_fn     = (void *) mem_write_raml_page;
        write_offset = (int) offsetof(page_t, write_l);
    }

    /*A4 = page_lookup[A2].*/
    host_loong64_MOVX_IMM(block, REG_A3, (uint64_t) (uintptr_t) page_lookup);
    host_loong64_ALSL_D(block, REG_A3, REG_A2, REG_A3, 3);
    host_loong64_LDRX_IMM(block, REG_A4, REG_A3, 0);
    to_c[nr_to_c++] = host_loong64_BEQ_(block, REG_A4, REG_ZERO);

    /*A5 = page->mem, A6 = 64-byte chunk (0..63).*/
    host_loong64_LDRX_IMM(block, REG_A5, REG_A4, (int) offsetof(page_t, mem));
    host_loong64_LDRX_IMM(block, REG_T3, REG_A4, (int) offsetof(page_t, store_full_mask));
    host_loong64_UBFX_D(block, REG_A6, REG_A0, 6, 6);
    host_loong64_SHR_D_REG(block, REG_T4, REG_T3, REG_A6);
    host_loong64_ANDI(block, REG_T4, REG_T4, 1);
    not_full = host_loong64_BEQ_(block, REG_T4, REG_ZERO);
    build_store_fast_data(block, size);

    host_loong64_branch_set_offset(not_full, &block_write_data[block_pos]);
    host_loong64_LDRX_IMM(block, REG_T3, REG_A4, (int) offsetof(page_t, store_fast_mask));
    host_loong64_SHR_D_REG(block, REG_T4, REG_T3, REG_A6);
    host_loong64_ANDI(block, REG_T4, REG_T4, 1);
    marked[0] = host_loong64_BEQ_(block, REG_T4, REG_ZERO);
    host_loong64_LDRX_IMM(block, REG_T5, REG_A4, (int) offsetof(page_t, byte_dirty_mask));
    host_loong64_ALSL_D(block, REG_T5, REG_A6, REG_T5, 3);
    host_loong64_LDRX_IMM(block, REG_T4, REG_T5, 0);
    host_loong64_ORI(block, REG_T6, REG_ZERO, byte_mask);
    host_loong64_SHL_D_REG(block, REG_T6, REG_T6, REG_A0);
    host_loong64_OR_REG(block, REG_T3, REG_T4, REG_T6);
    marked[1] = host_loong64_BNE_(block, REG_T3, REG_T4);
    build_store_fast_data(block, size);

    for (int c = 0; c < 2; c++)
        host_loong64_branch_set_offset(marked[c], &block_write_data[block_pos]);
    host_loong64_LDRX_IMM(block, REG_T3, REG_A4, write_offset);
    host_loong64_MOVX_IMM(block, REG_T4, (uint64_t) (uintptr_t) write_fn);
    to_c[nr_to_c++] = host_loong64_BNE_(block, REG_T3, REG_T4);

    /*A5 still holds page->mem.*/
    to_c[nr_to_c++] = host_loong64_BEQ_(block, REG_A5, REG_ZERO);
    host_loong64_MOVX_IMM(block, REG_T4, (uint64_t) (uintptr_t) page_ff);
    to_c[nr_to_c++] = host_loong64_BEQ_(block, REG_A5, REG_T4);
    host_loong64_MOVX_IMM(block, REG_T3, (uint64_t) (uintptr_t) &codegen_in_recompile);
    host_loong64_LDR_W_IMM(block, REG_T3, REG_T3, 0);
    to_c[nr_to_c++] = host_loong64_BNE_(block, REG_T3, REG_ZERO);
    build_store_logical_addr(block);

    /*Unchanged data: no store and no dirty bits. Canonicalise A1 to the
      zero-extended operand width so 64-bit beq compares only those bits.*/
    host_loong64_ANDI(block, REG_T6, REG_A0, 0xfff);
    if (size == 1) {
        host_loong64_ANDI(block, REG_A1, REG_A1, 0xff);
        host_loong64_LDRB_REG(block, REG_T7, REG_A5, REG_T6);
    } else if (size == 2) {
        host_loong64_UBFX_D(block, REG_A1, REG_A1, 0, 16);
        host_loong64_LDRH_REG(block, REG_T7, REG_A5, REG_T6);
    } else {
        host_loong64_UBFX_D(block, REG_A1, REG_A1, 0, 32);
        host_loong64_LDR_REG(block, REG_T7, REG_A5, REG_T6);
    }
    done[0] = host_loong64_BEQ_(block, REG_T7, REG_A1);
#        ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    /*T2 = next link_epoch; its wrap is left to C.*/
    host_loong64_LDR_W_IMM(block, REG_T2, REG_CPUSTATE, (int) ((uintptr_t) &cpu_state.link_epoch - (uintptr_t) &cpu_state));
    host_loong64_ADDI_W(block, REG_T2, REG_T2, 1);
    to_c[nr_to_c++] = host_loong64_BEQ_(block, REG_T2, REG_ZERO);
#        endif
    if (size == 1)
        host_loong64_STRB_REG(block, REG_A1, REG_A5, REG_T6);
    else if (size == 2)
        host_loong64_STRH_REG(block, REG_A1, REG_A5, REG_T6);
    else
        host_loong64_STR_REG(block, REG_A1, REG_A5, REG_T6);

    /*A6 = 64-byte chunk, A7 = its dirty_mask bit.*/
    host_loong64_ORI(block, REG_A7, REG_ZERO, 1);
    host_loong64_SHL_D_REG(block, REG_A7, REG_A7, REG_A6);
    host_loong64_LDRX_IMM(block, REG_T3, REG_A4, (int) offsetof(page_t, dirty_mask));
    host_loong64_OR_REG(block, REG_T4, REG_T3, REG_A7);
#        ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    host_loong64_XOR_REG(block, REG_A5, REG_T4, REG_T3);
#        endif
    host_loong64_STRX_IMM(block, REG_T4, REG_A4, (int) offsetof(page_t, dirty_mask));

    /*T6 = chunk * 8, T4 = updated byte_dirty_mask[chunk].*/
    host_loong64_SHL_D_IMM(block, REG_T6, REG_A6, 3);
    host_loong64_ORI(block, REG_T7, REG_ZERO, byte_mask);
    host_loong64_SHL_D_REG(block, REG_T7, REG_T7, REG_A0);
    host_loong64_LDRX_IMM(block, REG_T5, REG_A4, (int) offsetof(page_t, byte_dirty_mask));
    host_loong64_ADDX_REG(block, REG_T5, REG_T5, REG_T6);
    host_loong64_LDRX_IMM(block, REG_T3, REG_T5, 0);
    host_loong64_OR_REG(block, REG_T4, REG_T3, REG_T7);
#        ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    host_loong64_XOR_REG(block, REG_T3, REG_T4, REG_T3);
    host_loong64_OR_REG(block, REG_A5, REG_A5, REG_T3);
#        endif
    host_loong64_STRX_IMM(block, REG_T4, REG_T5, 0);
#        ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    same_epoch = host_loong64_BEQ_(block, REG_A5, REG_ZERO);
    host_loong64_STR_W_IMM(block, REG_T2, REG_CPUSTATE, (int) ((uintptr_t) &cpu_state.link_epoch - (uintptr_t) &cpu_state));
    host_loong64_branch_set_offset(same_epoch, &block_write_data[block_pos]);
#        endif

    /*Promote a clean-of-code chunk on a page with its own byte masks into
      store_fast_mask.*/
    host_loong64_LDRX_IMM(block, REG_T3, REG_A4, (int) offsetof(page_t, store_fast_mask));
    host_loong64_SHR_D_REG(block, REG_T5, REG_T3, REG_A6);
    host_loong64_ANDI(block, REG_T5, REG_T5, 1);
    fast_skip[0] = host_loong64_BNE_(block, REG_T5, REG_ZERO);
    host_loong64_LDRB_IMM(block, REG_T5, REG_A4, (int) offsetof(page_t, byte_masks_own));
    fast_skip[1] = host_loong64_BEQ_(block, REG_T5, REG_ZERO);
    host_loong64_LDRX_IMM(block, REG_T5, REG_A4, (int) offsetof(page_t, code_present_mask));
    host_loong64_SHR_D_REG(block, REG_T5, REG_T5, REG_A6);
    host_loong64_ANDI(block, REG_T5, REG_T5, 1);
    fast_skip[2] = host_loong64_BNE_(block, REG_T5, REG_ZERO);
    host_loong64_LDRX_IMM(block, REG_T5, REG_A4, (int) offsetof(page_t, byte_code_present_mask));
    host_loong64_LDRX_REG(block, REG_T5, REG_T5, REG_T6);
    fast_skip[3] = host_loong64_BNE_(block, REG_T5, REG_ZERO);
    host_loong64_OR_REG(block, REG_T3, REG_T3, REG_A7);
    host_loong64_STRX_IMM(block, REG_T3, REG_A4, (int) offsetof(page_t, store_fast_mask));

    /*A chunk in store_fast_mask whose bytes are all dirty (T4 == ~0ULL)
      goes into store_full_mask.*/
    host_loong64_branch_set_offset(fast_skip[0], &block_write_data[block_pos]);
    host_loong64_ADDI_D(block, REG_T5, REG_T4, 1);
    full_skip = host_loong64_BNE_(block, REG_T5, REG_ZERO);
    host_loong64_LDRX_IMM(block, REG_T3, REG_A4, (int) offsetof(page_t, store_full_mask));
    host_loong64_OR_REG(block, REG_T3, REG_T3, REG_A7);
    host_loong64_STRX_IMM(block, REG_T3, REG_A4, (int) offsetof(page_t, store_full_mask));
    host_loong64_branch_set_offset(full_skip, &block_write_data[block_pos]);
    for (int c = 1; c < 4; c++)
        host_loong64_branch_set_offset(fast_skip[c], &block_write_data[block_pos]);

    /*A page not yet on the evict list goes on it when the store hits code.*/
    host_loong64_LDRSW_IMM(block, REG_T4, REG_A4, (int) offsetof(page_t, evict_prev));
    host_loong64_ADDI_W(block, REG_T4, REG_T4, 1);
    done[1] = host_loong64_BNE_(block, REG_T4, REG_ZERO);
    host_loong64_LDRX_IMM(block, REG_T4, REG_A4, (int) offsetof(page_t, code_present_mask));
    host_loong64_SHR_D_REG(block, REG_T4, REG_T4, REG_A6);
    host_loong64_ANDI(block, REG_T4, REG_T4, 1);
    add_evict = host_loong64_BNE_(block, REG_T4, REG_ZERO);
    host_loong64_LDRX_IMM(block, REG_T4, REG_A4, (int) offsetof(page_t, byte_code_present_mask));
    host_loong64_LDRX_REG(block, REG_T4, REG_T4, REG_T6);
    host_loong64_SHR_D_REG(block, REG_T4, REG_T4, REG_A0);
    host_loong64_ANDI(block, REG_T4, REG_T4, byte_mask);
    done[2] = host_loong64_BEQ_(block, REG_T4, REG_ZERO);
    host_loong64_branch_set_offset(add_evict, &block_write_data[block_pos]);
    host_loong64_ADDI_D(block, REG_R3, REG_R3, -16);
    host_loong64_STRX_IMM(block, REG_RA, REG_R3, 0);
    host_loong64_MOV_REG(block, REG_A0, REG_A4);
    host_loong64_call(block, (void *) page_add_to_evict_list);
    host_loong64_LDRX_IMM(block, REG_RA, REG_R3, 0);
    host_loong64_ADDI_D(block, REG_R3, REG_R3, 16);

    for (int c = 0; c < 3; c++)
        host_loong64_branch_set_offset(done[c], &block_write_data[block_pos]);
    host_loong64_MOV_REG(block, REG_A1, REG_ZERO);
    host_loong64_RET(block);

    return nr_to_c;
}
#    endif

/*A misaligned store that stays inside its page and has a write lookup:
  high_page cleared, timing_misaligned charged under the Cyrix alignment
  rule, and the store through writelookup2. A page crossing or missing
  lookup branches back to c_path.
  In - A0 = zero-extended 32-bit address, A1 or V_TEMP = data,
       A3 = writelookup2[] entry.*/
static void
build_store_misaligned(codeblock_t *block, int size, int is_float, uint32_t *misaligned_offset, void *c_path)
{
    uint32_t *skip   = NULL;
    uint32_t *charge = NULL;

    codegen_alloc(block, 16);
    host_loong64_branch_set_offset(misaligned_offset, &block_write_data[block_pos]);

    /*The last byte is in the next page when bit 12 differs.*/
    host_loong64_ADDI_W(block, REG_A2, REG_A0, size - 1);
    host_loong64_XOR_REG(block, REG_A2, REG_A2, REG_A0);
    host_loong64_UBFX_D(block, REG_A2, REG_A2, 12, 1);
    host_loong64_branch_reg_ne(block, REG_A2, REG_ZERO, c_path);
    host_loong64_ADDI_D(block, REG_A2, REG_A3, 1);
    host_loong64_branch_reg_eq(block, REG_A2, REG_ZERO, c_path);

    host_loong64_MOVX_IMM(block, REG_A2, (uint64_t) (uintptr_t) &high_page);
    host_loong64_STRB_IMM(block, REG_ZERO, REG_A2, 0);

    if (size != 8) {
        host_loong64_MOVX_IMM(block, REG_A2, (uint64_t) (uintptr_t) &cpu_cyrix_alignment);
        host_loong64_LDR_W_IMM(block, REG_A2, REG_A2, 0);
        charge = host_loong64_BEQ_(block, REG_A2, REG_ZERO);
        host_loong64_ANDI(block, REG_A2, REG_A0, 7);
        if (size == 2) {
            host_loong64_ORI(block, REG_A4, REG_ZERO, 7);
            skip = host_loong64_BNE_(block, REG_A2, REG_A4);
        } else {
            host_loong64_ORI(block, REG_A4, REG_ZERO, 4);
            skip = host_loong64_BGEU_(block, REG_A4, REG_A2);
        }
        host_loong64_branch_set_offset(charge, &block_write_data[block_pos]);
    }
    host_loong64_MOVX_IMM(block, REG_A2, (uint64_t) (uintptr_t) &timing_misaligned);
    host_loong64_LDR_W_IMM(block, REG_A2, REG_A2, 0);
    codegen_direct_read_32(block, REG_A4, &cpu_state._cycles);
    host_loong64_SUB_W_REG(block, REG_A4, REG_A4, REG_A2);
    codegen_direct_write_32(block, &cpu_state._cycles, REG_A4);
    if (skip)
        host_loong64_branch_set_offset(skip, &block_write_data[block_pos]);

    if (size == 2)
        host_loong64_STRH_REG(block, REG_A1, REG_A3, REG_A0);
    else if (size == 4 && !is_float)
        host_loong64_STR_REG(block, REG_A1, REG_A3, REG_A0);
    else if (size == 4 && is_float)
        host_loong64_FST_S_REG(block, REG_V_TEMP, REG_A3, REG_A0);
    else
        host_loong64_FST_D_REG(block, REG_V_TEMP, REG_A3, REG_A0);
    host_loong64_MOV_REG(block, REG_A1, REG_ZERO);
    host_loong64_RET(block);
}

static void *
build_store_routine(codeblock_t *block, int size, int is_float)
{
    uint32_t *branch_offset;
    uint32_t *misaligned_offset = NULL;
    void     *c_path;
    void     *entry;
#    if !defined(USE_GDBSTUB)
    int       has_tracked = (size <= 4 && !is_float);
#    endif

    /*In - A0 = zero-extended 32-bit address, A1 = data (or V_TEMP for float/double/quad)
      Out - A1 = abrt*/
    codegen_alloc(block, 128);
    entry = &block_write_data[block_pos];
    host_loong64_SHR_D_IMM(block, REG_A2, REG_A0, 12);
    host_loong64_MOVX_IMM(block, REG_A3, (uint64_t) (uintptr_t) writelookup2);
    host_loong64_ALSL_D(block, REG_A3, REG_A2, REG_A3, 3);
    host_loong64_LDRX_IMM(block, REG_A3, REG_A3, 0);
    codegen_alloc(block, 4);
    mem_routine_looked_up(entry);
    if (size != 1) {
        host_loong64_ANDI(block, REG_A4, REG_A0, size - 1);
        misaligned_offset = host_loong64_BNE_(block, REG_A4, REG_ZERO);
    }
    host_loong64_ADDI_D(block, REG_A4, REG_A3, 1);
    branch_offset = host_loong64_BEQ_(block, REG_A4, REG_ZERO);
    if (size == 1 && !is_float)
        host_loong64_STRB_REG(block, REG_A1, REG_A3, REG_A0);
    else if (size == 2 && !is_float)
        host_loong64_STRH_REG(block, REG_A1, REG_A3, REG_A0);
    else if (size == 4 && !is_float)
        host_loong64_STR_REG(block, REG_A1, REG_A3, REG_A0);
    else if (size == 4 && is_float)
        host_loong64_FST_S_REG(block, REG_V_TEMP, REG_A3, REG_A0);
    else if (size == 8)
        host_loong64_FST_D_REG(block, REG_V_TEMP, REG_A3, REG_A0);
    else
        fatal("build_store_routine - unknown size %i\n", size);
    host_loong64_MOV_REG(block, REG_A1, REG_ZERO);
    host_loong64_RET(block);

    codegen_alloc(block, 4);
    host_loong64_branch_set_offset(branch_offset, &block_write_data[block_pos]);
    mem_routine_no_entry();
#    if !defined(USE_GDBSTUB)
    if (has_tracked) {
        uint32_t *to_c[6];
        int       nr_to_c = build_store_tracked(block, size, to_c);

        codegen_alloc(block, 4);
        for (int c = 0; c < nr_to_c; c++)
            host_loong64_branch_set_offset(to_c[c], &block_write_data[block_pos]);
    }
#    endif
    codegen_alloc(block, 4);
    c_path = &block_write_data[block_pos];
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

    if (size != 1)
        build_store_misaligned(block, size, is_float, misaligned_offset, c_path);
    return entry;
}

static void
build_loadstore_routines(codeblock_t *block)
{
    nr_mem_routine_entries   = 0;
    codegen_mem_load_byte    = build_load_routine(block, 1, 0, 0);
    codegen_mem_load_word    = build_load_routine(block, 2, 0, 0);
    codegen_mem_load_long    = build_load_routine(block, 4, 0, 0);
    codegen_mem_load_quad    = build_load_routine(block, 8, 0, 0);
    codegen_mem_load_single  = build_load_routine(block, 4, 1, 0);
    codegen_mem_load_double  = build_load_routine(block, 8, 1, 0);
    codegen_mem_load_word_ea = build_load_routine(block, 2, 0, 1);
    codegen_mem_load_long_ea = build_load_routine(block, 4, 0, 1);

    codegen_mem_store_byte   = build_store_routine(block, 1, 0);
    codegen_mem_store_word   = build_store_routine(block, 2, 0);
    codegen_mem_store_long   = build_store_routine(block, 4, 0);
    codegen_mem_store_quad   = build_store_routine(block, 8, 0);
    codegen_mem_store_single = build_store_routine(block, 4, 1);
    codegen_mem_store_double = build_store_routine(block, 8, 1);

    void *const late[LATE_ROUTINES] = {
        codegen_mem_load_byte, codegen_mem_load_word, codegen_mem_load_long, codegen_mem_load_quad,
        codegen_mem_load_single, codegen_mem_load_double, codegen_mem_store_byte, codegen_mem_store_word,
        codegen_mem_store_long, codegen_mem_store_quad, codegen_mem_store_single, codegen_mem_store_double
    };

    codegen_late_routines_init(block, late);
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

/*REP MOVS and REP STOS routines (block 0).
  Caller-saved register map (all callee-saved $s0-$s8 and REG_CPUSTATE are
  untouched; REG_TEMP2 (t1) is free for *_IMM helpers):
    REP_SEG     (a4)  source segment pointer (&cpu_state.seg_*), !is_stos only
    REP_CNT     (a5)  ECX / CX (zero-extended 32-bit unsigned)
    REP_SRC     (a6)  ESI / SI (zero-extended) or REP_VAL (64-bit fill pattern)
    REP_DST     (a7)  EDI / DI (zero-extended 32-bit unsigned)
    REP_CYCLES  (t2)  cpu_state._cycles (sign-extended 32-bit signed)
    REP_END     (t3)  cycle limit stop threshold (sign-extended 32-bit signed)
    REP_STEP    (t4)  +size or -size (sign-extended 32-bit signed)
    REP_ELEMCYC (t5)  cycles per element (3, 4, or 5)
    REP_SLOW    (t6)  non-zero when every element must run in C
    REP_WL      (t7)  writelookup2 base
    REP_RL      (t8)  readlookup2 base (!is_stos only; saved around C calls)
  Scratch inside fast loop: a0 (run_len), a1 (temp / byte_len), a2 (lin_src ->
  src_ptr), a3 (lin_dst -> dst_ptr), t0 (REG_TEMP), t1 (REG_TEMP2).*/
#    define REP_SEG     REG_A4
#    define REP_CNT     REG_A5
#    define REP_SRC     REG_A6
#    define REP_VAL     REG_A6
#    define REP_DST     REG_A7
#    define REP_CYCLES  REG_T2
#    define REP_END     REG_T3
#    define REP_STEP    REG_T4
#    define REP_ELEMCYC REG_T5
#    define REP_SLOW    REG_T6
#    define REP_WL      REG_T7
#    define REP_RL      REG_T8

#    define REP_MAX_PATCH 24

static int
rep_state_offset(void *p)
{
    return (int) ((uintptr_t) p - (uintptr_t) &cpu_state);
}

static void
rep_patch_list(uint32_t **list, int nr, void *dest)
{
    for (int c = 0; c < nr; c++)
        host_loong64_branch_set_offset(list[c], dest);
}

static void
rep_load_regs(codeblock_t *block, int is_stos, int a32)
{
    if (a32) {
        host_loong64_LDR_W_IMM(block, REP_CNT, REG_CPUSTATE, rep_state_offset(&ECX));
        if (!is_stos)
            host_loong64_LDR_W_IMM(block, REP_SRC, REG_CPUSTATE, rep_state_offset(&ESI));
        host_loong64_LDR_W_IMM(block, REP_DST, REG_CPUSTATE, rep_state_offset(&EDI));
    } else {
        host_loong64_LDRH_IMM(block, REP_CNT, REG_CPUSTATE, rep_state_offset(&CX));
        if (!is_stos)
            host_loong64_LDRH_IMM(block, REP_SRC, REG_CPUSTATE, rep_state_offset(&SI));
        host_loong64_LDRH_IMM(block, REP_DST, REG_CPUSTATE, rep_state_offset(&DI));
    }
    host_loong64_LDRSW_IMM(block, REP_CYCLES, REG_CPUSTATE, rep_state_offset(&cpu_state._cycles));
}

static void
rep_writeback(codeblock_t *block, int is_stos, int a32)
{
    if (a32) {
        host_loong64_STR_W_IMM(block, REP_CNT, REG_CPUSTATE, rep_state_offset(&ECX));
        if (!is_stos)
            host_loong64_STR_W_IMM(block, REP_SRC, REG_CPUSTATE, rep_state_offset(&ESI));
        host_loong64_STR_W_IMM(block, REP_DST, REG_CPUSTATE, rep_state_offset(&EDI));
    } else {
        host_loong64_STRH_IMM(block, REP_CNT, REG_CPUSTATE, rep_state_offset(&CX));
        if (!is_stos)
            host_loong64_STRH_IMM(block, REP_SRC, REG_CPUSTATE, rep_state_offset(&SI));
        host_loong64_STRH_IMM(block, REP_DST, REG_CPUSTATE, rep_state_offset(&DI));
    }
    host_loong64_STR_W_IMM(block, REP_CYCLES, REG_CPUSTATE, rep_state_offset(&cpu_state._cycles));
}

/*Sets REP_SLOW if the segment at base_reg + offset has a null-selector base
  (0xffffffff) or fails presence / writability checks; pm_reg holds
  (CR0.w & 1) && !(eflags & VM_FLAG).*/
static void
rep_seg_check(codeblock_t *block, int base_reg, int offset, int write, int pm_reg)
{
    host_loong64_LDR_W_IMM(block, REG_TEMP, base_reg, offset + (int) offsetof(x86seg, base));
    host_loong64_ADDI_W(block, REG_TEMP, REG_TEMP, 1);
    host_loong64_SLTUI(block, REG_TEMP, REG_TEMP, 1);
    host_loong64_OR_REG(block, REP_SLOW, REP_SLOW, REG_TEMP);

    host_loong64_LDRB_IMM(block, REG_TEMP, base_reg, offset + (int) offsetof(x86seg, access));
    host_loong64_ANDI(block, REG_A1, REG_TEMP, 0x80);
    host_loong64_MASKNEZ(block, REG_A1, pm_reg, REG_A1);
    host_loong64_OR_REG(block, REP_SLOW, REP_SLOW, REG_A1);
    if (write) {
        host_loong64_ANDI(block, REG_A1, REG_TEMP, 0x02);
        host_loong64_SLTUI(block, REG_A1, REG_A1, 1);
        host_loong64_OR_REG(block, REP_SLOW, REP_SLOW, REG_A1);
        host_loong64_ANDI(block, REG_A1, REG_TEMP, 0x08);
        host_loong64_MASKEQZ(block, REG_A1, pm_reg, REG_A1);
        host_loong64_OR_REG(block, REP_SLOW, REP_SLOW, REG_A1);
    }
}

/*Clamps REG_A0 to REG_A1 (unsigned 64-bit; inputs are non-negative).*/
static void
rep_min(codeblock_t *block)
{
    host_loong64_SLTU(block, REG_TEMP, REG_A0, REG_A1);
    host_loong64_MASKEQZ(block, REG_A0, REG_A0, REG_TEMP);
    host_loong64_MASKNEZ(block, REG_A1, REG_A1, REG_TEMP);
    host_loong64_OR_REG(block, REG_A0, REG_A0, REG_A1);
}

static void
rep_page_room_fwd(codeblock_t *block, int lin_reg, int shift)
{
    host_loong64_XOR_IMM(block, REG_A1, lin_reg, 0xfff);
    host_loong64_ANDI(block, REG_A1, REG_A1, 0xfff);
    host_loong64_ADDI_D(block, REG_A1, REG_A1, 1);
    if (shift)
        host_loong64_SHR_D_IMM(block, REG_A1, REG_A1, shift);
    rep_min(block);
}

static void
rep_page_room_bwd(codeblock_t *block, int lin_reg, int shift)
{
    host_loong64_ANDI(block, REG_A1, lin_reg, 0xfff);
    if (shift)
        host_loong64_SHR_D_IMM(block, REG_A1, REG_A1, shift);
    host_loong64_ADDI_D(block, REG_A1, REG_A1, 1);
    rep_min(block);
}

static void
rep_offset_room_fwd(codeblock_t *block, int off_reg, int shift, int a32)
{
    if (a32) {
        host_loong64_SUB_W_REG(block, REG_A1, REG_ZERO, off_reg);
        host_loong64_UBFX_D(block, REG_A1, REG_A1, 0, 32);
        if (shift)
            host_loong64_SHR_D_IMM(block, REG_A1, REG_A1, shift);
        /*Offset 0 has the full 4 GiB ahead of it.*/
        host_loong64_MASKEQZ(block, REG_A1, REG_A1, off_reg);
        host_loong64_MASKNEZ(block, REG_TEMP, REP_CNT, off_reg);
        host_loong64_OR_REG(block, REG_A1, REG_A1, REG_TEMP);
    } else {
        host_loong64_mov_imm(block, REG_A1, 0x10000);
        host_loong64_SUBX_REG(block, REG_A1, REG_A1, off_reg);
        if (shift)
            host_loong64_SHR_D_IMM(block, REG_A1, REG_A1, shift);
    }
    rep_min(block);
}

static void
rep_offset_room_bwd(codeblock_t *block, int off_reg, int shift, int a32, uint32_t **slow, int *nr_slow)
{
    int size = 1 << shift;

    if (shift)
        host_loong64_SHR_D_IMM(block, REG_A1, off_reg, shift);
    else
        host_loong64_MOV_REG(block, REG_A1, off_reg);
    host_loong64_ADDI_D(block, REG_A1, REG_A1, 1);
    rep_min(block);
    if (size > 1) {
        host_loong64_ADDI_D(block, REG_A1, off_reg, size - 1);
        host_loong64_SHR_D_IMM(block, REG_A1, REG_A1, a32 ? 32 : 16);
        slow[(*nr_slow)++] = host_loong64_BNE_(block, REG_A1, REG_ZERO);
    }
}

/*Branches to the slow path unless every element of the run lies inside the
  segment's limits. REG_A1 = run length in bytes (1..4096), off_reg is
  zero-extended 32-bit, and seg_offset + offsetof(x86seg, limit_*) fits in si12.*/
static void
rep_limit_check(codeblock_t *block, int off_reg, int base_reg, int seg_offset, int size, uint32_t **slow, int *nr_slow)
{
    uint32_t *bwd;
    uint32_t *done;

    bwd = host_loong64_BLT_(block, REP_STEP, REG_ZERO);
    host_loong64_LDR_W_IMM(block, REG_TEMP, base_reg, seg_offset + (int) offsetof(x86seg, limit_low));
    slow[(*nr_slow)++] = host_loong64_BLTU_(block, off_reg, REG_TEMP);
    host_loong64_ADDX_REG(block, REG_TEMP, off_reg, REG_A1);
    host_loong64_ADDI_D(block, REG_TEMP, REG_TEMP, -1);
    host_loong64_LDR_W_IMM(block, REG_TEMP2, base_reg, seg_offset + (int) offsetof(x86seg, limit_high));
    slow[(*nr_slow)++] = host_loong64_BLTU_(block, REG_TEMP2, REG_TEMP);
    done = host_loong64_B_(block);

    host_loong64_branch_set_offset(bwd, &block_write_data[block_pos]);
    host_loong64_SUBX_REG(block, REG_TEMP, off_reg, REG_A1);
    host_loong64_ADDI_D(block, REG_TEMP, REG_TEMP, size);
    host_loong64_LDR_W_IMM(block, REG_TEMP2, base_reg, seg_offset + (int) offsetof(x86seg, limit_low));
    slow[(*nr_slow)++] = host_loong64_BLTU_(block, REG_TEMP, REG_TEMP2);
    host_loong64_ADDI_D(block, REG_TEMP, off_reg, size - 1);
    host_loong64_LDR_W_IMM(block, REG_TEMP2, base_reg, seg_offset + (int) offsetof(x86seg, limit_high));
    slow[(*nr_slow)++] = host_loong64_BLTU_(block, REG_TEMP2, REG_TEMP);

    host_loong64_branch_set_offset(done, &block_write_data[block_pos]);
}

static void
rep_step_offset(codeblock_t *block, int off_reg, int delta_reg, int a32)
{
    host_loong64_ADD_W_REG(block, off_reg, off_reg, delta_reg);
    host_loong64_UBFX_D(block, off_reg, off_reg, 0, a32 ? 32 : 16);
}

static void *
build_rep_routine(codeblock_t *block, int is_stos, int shift, int a32, int (*run_func)(x86seg *seg, int32_t cycles_end))
{
    int       size      = 1 << shift;
    int       es_offset = rep_state_offset(&cpu_state.seg_es);
    uint32_t *slow[REP_MAX_PATCH];
    int       nr_slow = 0;
    uint32_t *to_done;
    uint32_t *to_break[2];
    uint32_t *to_abort;
    uint32_t *to_smi;
    uint32_t *branch;
    uint32_t *branch2;
    uint8_t  *loop;
    uint8_t  *target;
    uint8_t  *done_ret;
    uint8_t  *set_pc;
    void     *entry;

    codegen_alloc(block, 128);
    entry = &block_write_data[block_pos];

    /*Unpack parameters from REG_A0.*/
    host_loong64_UBFX_D(block, REG_A1, REG_A0, 12, 12);
    host_loong64_UBFX_D(block, REP_ELEMCYC, REG_A0, 24, 8);
    if (!is_stos) {
        host_loong64_ANDI(block, REG_TEMP, REG_A0, 0xfff);
        host_loong64_ADDX_REG(block, REP_SEG, REG_CPUSTATE, REG_TEMP);
    }

    rep_load_regs(block, is_stos, a32);

    /*Cycle threshold: one element only when trap is set.*/
    host_loong64_SUB_W_REG(block, REP_END, REP_CYCLES, REG_A1);
    host_loong64_ADDI_W(block, REG_A2, REP_CYCLES, 1);
    host_loong64_MOVX_IMM(block, REG_TEMP, (uint64_t) (uintptr_t) &trap);
    host_loong64_LDR_W_IMM(block, REG_TEMP, REG_TEMP, 0);
    host_loong64_MASKNEZ(block, REP_END, REP_END, REG_TEMP);
    host_loong64_MASKEQZ(block, REG_A2, REG_A2, REG_TEMP);
    host_loong64_OR_REG(block, REP_END, REP_END, REG_A2);

    /*Direction: +size or -size.*/
    host_loong64_LDRH_IMM(block, REG_TEMP, REG_CPUSTATE, rep_state_offset(&cpu_state.flags));
    host_loong64_ANDI(block, REG_TEMP, REG_TEMP, D_FLAG);
    host_loong64_ADDI_W(block, REP_STEP, REG_ZERO, size);
    host_loong64_ADDI_W(block, REG_A2, REG_ZERO, -size);
    host_loong64_MASKNEZ(block, REP_STEP, REP_STEP, REG_TEMP);
    host_loong64_MASKEQZ(block, REG_A2, REG_A2, REG_TEMP);
    host_loong64_OR_REG(block, REP_STEP, REP_STEP, REG_A2);

    /*Conditions forcing the interpreter slow path.*/
    host_loong64_MOVX_IMM(block, REG_TEMP, (uint64_t) (uintptr_t) &cpu_dr_armed);
    host_loong64_LDR_W_IMM(block, REP_SLOW, REG_TEMP, 0);
    host_loong64_ANDI(block, REP_SLOW, REP_SLOW, 0xff);
    host_loong64_LDRH_IMM(block, REG_A2, REG_CPUSTATE, rep_state_offset(&cpu_state.CR0.w));
    host_loong64_ANDI(block, REG_A2, REG_A2, 1);
    host_loong64_LDRH_IMM(block, REG_TEMP, REG_CPUSTATE, rep_state_offset(&cpu_state.eflags));
    host_loong64_ANDI(block, REG_TEMP, REG_TEMP, VM_FLAG);
    host_loong64_MASKNEZ(block, REG_A2, REG_A2, REG_TEMP);
    rep_seg_check(block, REG_CPUSTATE, es_offset, 1, REG_A2);
    if (!is_stos)
        rep_seg_check(block, REP_SEG, 0, 0, REG_A2);

    /*Lookup tables, and replicated fill value for STOS.*/
    if (!is_stos)
        host_loong64_MOVX_IMM(block, REP_RL, (uint64_t) (uintptr_t) readlookup2);
    host_loong64_MOVX_IMM(block, REP_WL, (uint64_t) (uintptr_t) writelookup2);
    if (is_stos) {
        if (size == 1) {
            host_loong64_LDRB_IMM(block, REP_VAL, REG_CPUSTATE, rep_state_offset(&AL));
            host_loong64_SHL_D_IMM(block, REG_TEMP, REP_VAL, 8);
            host_loong64_OR_REG(block, REP_VAL, REP_VAL, REG_TEMP);
            host_loong64_SHL_D_IMM(block, REG_TEMP, REP_VAL, 16);
            host_loong64_OR_REG(block, REP_VAL, REP_VAL, REG_TEMP);
        } else if (size == 2) {
            host_loong64_LDRH_IMM(block, REP_VAL, REG_CPUSTATE, rep_state_offset(&AX));
            host_loong64_SHL_D_IMM(block, REG_TEMP, REP_VAL, 16);
            host_loong64_OR_REG(block, REP_VAL, REP_VAL, REG_TEMP);
        } else {
            host_loong64_LDR_W_IMM(block, REP_VAL, REG_CPUSTATE, rep_state_offset(&EAX));
        }
        host_loong64_SHL_D_IMM(block, REG_TEMP, REP_VAL, 32);
        host_loong64_OR_REG(block, REP_VAL, REP_VAL, REG_TEMP);
    }

    /*Top of the loop.*/
    codegen_alloc(block, 16);
    loop = &block_write_data[block_pos];
    to_done         = host_loong64_BEQ_(block, REP_CNT, REG_ZERO);
    slow[nr_slow++] = host_loong64_BNE_(block, REP_SLOW, REG_ZERO);

    /*Linear addresses: A2 = source (if !is_stos), A3 = destination.*/
    if (!is_stos) {
        host_loong64_LDR_W_IMM(block, REG_TEMP, REP_SEG, (int) offsetof(x86seg, base));
        host_loong64_ADD_W_REG(block, REG_A2, REG_TEMP, REP_SRC);
        host_loong64_UBFX_D(block, REG_A2, REG_A2, 0, 32);
    }
    host_loong64_LDR_W_IMM(block, REG_TEMP, REG_CPUSTATE, es_offset + (int) offsetof(x86seg, base));
    host_loong64_ADD_W_REG(block, REG_A3, REG_TEMP, REP_DST);
    host_loong64_UBFX_D(block, REG_A3, REG_A3, 0, 32);
    if (size > 1) {
        if (!is_stos) {
            host_loong64_OR_REG(block, REG_TEMP, REG_A2, REG_A3);
            host_loong64_ANDI(block, REG_TEMP, REG_TEMP, size - 1);
        } else {
            host_loong64_ANDI(block, REG_TEMP, REG_A3, size - 1);
        }
        slow[nr_slow++] = host_loong64_BNE_(block, REG_TEMP, REG_ZERO);
    }

    /*REG_A0 = run length, clamped to remaining room in each page.*/
    host_loong64_MOV_REG(block, REG_A0, REP_CNT);
    branch = host_loong64_BLT_(block, REP_STEP, REG_ZERO);
    rep_page_room_fwd(block, REG_A3, shift);
    if (!is_stos)
        rep_page_room_fwd(block, REG_A2, shift);
    branch2 = host_loong64_B_(block);
    host_loong64_branch_set_offset(branch, &block_write_data[block_pos]);
    rep_page_room_bwd(block, REG_A3, shift);
    if (!is_stos)
        rep_page_room_bwd(block, REG_A2, shift);
    host_loong64_branch_set_offset(branch2, &block_write_data[block_pos]);

    /*Direct page lookups: convert A2 -> src_ptr and A3 -> dst_ptr in place.*/
    if (!is_stos) {
        host_loong64_SHR_D_IMM(block, REG_TEMP, REG_A2, 12);
        host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 3);
        host_loong64_LDRX_REG(block, REG_TEMP, REP_RL, REG_TEMP);
        host_loong64_ADDI_D(block, REG_A1, REG_TEMP, 1);
        slow[nr_slow++] = host_loong64_BEQ_(block, REG_A1, REG_ZERO);
        host_loong64_ADDX_REG(block, REG_A2, REG_TEMP, REG_A2);
    }
    host_loong64_SHR_D_IMM(block, REG_TEMP, REG_A3, 12);
    host_loong64_SHL_D_IMM(block, REG_TEMP, REG_TEMP, 3);
    host_loong64_LDRX_REG(block, REG_TEMP, REP_WL, REG_TEMP);
    host_loong64_ADDI_D(block, REG_A1, REG_TEMP, 1);
    slow[nr_slow++] = host_loong64_BEQ_(block, REG_A1, REG_ZERO);
    host_loong64_ADDX_REG(block, REG_A3, REG_TEMP, REG_A3);

    /*Limit run so offsets do not wrap.*/
    branch = host_loong64_BLT_(block, REP_STEP, REG_ZERO);
    rep_offset_room_fwd(block, REP_DST, shift, a32);
    if (!is_stos)
        rep_offset_room_fwd(block, REP_SRC, shift, a32);
    branch2 = host_loong64_B_(block);
    host_loong64_branch_set_offset(branch, &block_write_data[block_pos]);
    rep_offset_room_bwd(block, REP_DST, shift, a32, slow, &nr_slow);
    if (!is_stos)
        rep_offset_room_bwd(block, REP_SRC, shift, a32, slow, &nr_slow);
    host_loong64_branch_set_offset(branch2, &block_write_data[block_pos]);

    /*Limit run to cycle budget.*/
    host_loong64_SUB_W_REG(block, REG_A1, REP_CYCLES, REP_END);
    branch = host_loong64_BLT_(block, REG_A1, REG_ZERO);
    host_loong64_DIV_WU(block, REG_A1, REG_A1, REP_ELEMCYC);
    host_loong64_ADDI_D(block, REG_A1, REG_A1, 1);
    branch2 = host_loong64_B_(block);
    host_loong64_branch_set_offset(branch, &block_write_data[block_pos]);
    host_loong64_ORI(block, REG_A1, REG_ZERO, 1);
    host_loong64_branch_set_offset(branch2, &block_write_data[block_pos]);
    rep_min(block);
    slow[nr_slow++] = host_loong64_BEQ_(block, REG_A0, REG_ZERO);

    /*Segment limits for the whole run (A1 = byte length).*/
    if (shift)
        host_loong64_SHL_D_IMM(block, REG_A1, REG_A0, shift);
    else
        host_loong64_MOV_REG(block, REG_A1, REG_A0);
    rep_limit_check(block, REP_DST, REG_CPUSTATE, es_offset, size, slow, &nr_slow);
    if (!is_stos)
        rep_limit_check(block, REP_SRC, REP_SEG, 0, size, slow, &nr_slow);

    /*Nothing in the run can fault; advance guest state past it.*/
    host_loong64_SUB_W_REG(block, REP_CNT, REP_CNT, REG_A0);
    host_loong64_UBFX_D(block, REP_CNT, REP_CNT, 0, 32);
    host_loong64_MUL_W(block, REG_TEMP, REP_STEP, REG_A0);
    rep_step_offset(block, REP_DST, REG_TEMP, a32);
    if (!is_stos)
        rep_step_offset(block, REP_SRC, REG_TEMP, a32);
    host_loong64_MUL_W(block, REG_TEMP, REP_ELEMCYC, REG_A0);
    host_loong64_SUB_W_REG(block, REP_CYCLES, REP_CYCLES, REG_TEMP);

    /*Copy loop. Forward runs copy 16 bytes at a time via LSX vld/vst (MOVS)
      or paired st.d (STOS) unless 0 < dst - src < 16.*/
    branch = host_loong64_BLT_(block, REP_STEP, REG_ZERO);
    host_loong64_ORI(block, REG_A0, REG_ZERO, 16);
    if (!is_stos) {
        uint32_t *wide;

        host_loong64_SUBX_REG(block, REG_TEMP, REG_A3, REG_A2);
        wide    = host_loong64_BGEU_(block, REG_TEMP, REG_A0);
        branch2 = host_loong64_BNE_(block, REG_TEMP, REG_ZERO);
        host_loong64_branch_set_offset(wide, &block_write_data[block_pos]);
    } else {
        branch2 = NULL;
    }
    {
        uint32_t *narrow = host_loong64_BLTU_(block, REG_A1, REG_A0);
        uint32_t *back;

        codegen_alloc(block, 32);
        target = &block_write_data[block_pos];
        if (!is_stos) {
            host_loong64_VLD_IMM(block, REG_V_TEMP, REG_A2, 0);
            host_loong64_VST_IMM(block, REG_V_TEMP, REG_A3, 0);
            host_loong64_ADDI_D(block, REG_A2, REG_A2, 16);
            host_loong64_ADDI_D(block, REG_A3, REG_A3, 16);
        } else {
            host_loong64_STRX_IMM(block, REP_VAL, REG_A3, 0);
            host_loong64_STRX_IMM(block, REP_VAL, REG_A3, 8);
            host_loong64_ADDI_D(block, REG_A3, REG_A3, 16);
        }
        host_loong64_ADDI_D(block, REG_A1, REG_A1, -16);
        back = host_loong64_BGEU_(block, REG_A1, REG_A0);
        host_loong64_branch_set_offset(back, target);

        host_loong64_branch_set_offset(narrow, &block_write_data[block_pos]);
        if (branch2)
            host_loong64_branch_set_offset(branch2, &block_write_data[block_pos]);
    }
    {
        uint32_t *empty;
        uint32_t *back;
        uint32_t *copied;

        empty = host_loong64_BEQ_(block, REG_A1, REG_ZERO);
        codegen_alloc(block, 32);
        target = &block_write_data[block_pos];
        if (size == 1) {
            if (!is_stos) {
                host_loong64_LDRB_IMM(block, REG_TEMP, REG_A2, 0);
                host_loong64_ADDI_D(block, REG_A2, REG_A2, 1);
            }
            host_loong64_STRB_IMM(block, is_stos ? REP_VAL : REG_TEMP, REG_A3, 0);
            host_loong64_ADDI_D(block, REG_A3, REG_A3, 1);
        } else if (size == 2) {
            if (!is_stos) {
                host_loong64_LDRH_IMM(block, REG_TEMP, REG_A2, 0);
                host_loong64_ADDI_D(block, REG_A2, REG_A2, 2);
            }
            host_loong64_STRH_IMM(block, is_stos ? REP_VAL : REG_TEMP, REG_A3, 0);
            host_loong64_ADDI_D(block, REG_A3, REG_A3, 2);
        } else {
            if (!is_stos) {
                host_loong64_LDR_W_IMM(block, REG_TEMP, REG_A2, 0);
                host_loong64_ADDI_D(block, REG_A2, REG_A2, 4);
            }
            host_loong64_STR_W_IMM(block, is_stos ? REP_VAL : REG_TEMP, REG_A3, 0);
            host_loong64_ADDI_D(block, REG_A3, REG_A3, 4);
        }
        host_loong64_ADDI_D(block, REG_A1, REG_A1, -size);
        back = host_loong64_BNE_(block, REG_A1, REG_ZERO);
        host_loong64_branch_set_offset(back, target);
        host_loong64_branch_set_offset(empty, &block_write_data[block_pos]);
        copied = host_loong64_B_(block);

        /*Backward runs go one element at a time.*/
        host_loong64_branch_set_offset(branch, &block_write_data[block_pos]);
        codegen_alloc(block, 32);
        target = &block_write_data[block_pos];
        if (size == 1) {
            if (!is_stos) {
                host_loong64_LDRB_IMM(block, REG_TEMP, REG_A2, 0);
                host_loong64_ADDI_D(block, REG_A2, REG_A2, -1);
            }
            host_loong64_STRB_IMM(block, is_stos ? REP_VAL : REG_TEMP, REG_A3, 0);
            host_loong64_ADDI_D(block, REG_A3, REG_A3, -1);
        } else if (size == 2) {
            if (!is_stos) {
                host_loong64_LDRH_IMM(block, REG_TEMP, REG_A2, 0);
                host_loong64_ADDI_D(block, REG_A2, REG_A2, -2);
            }
            host_loong64_STRH_IMM(block, is_stos ? REP_VAL : REG_TEMP, REG_A3, 0);
            host_loong64_ADDI_D(block, REG_A3, REG_A3, -2);
        } else {
            if (!is_stos) {
                host_loong64_LDR_W_IMM(block, REG_TEMP, REG_A2, 0);
                host_loong64_ADDI_D(block, REG_A2, REG_A2, -4);
            }
            host_loong64_STR_W_IMM(block, is_stos ? REP_VAL : REG_TEMP, REG_A3, 0);
            host_loong64_ADDI_D(block, REG_A3, REG_A3, -4);
        }
        host_loong64_ADDI_D(block, REG_A1, REG_A1, -size);
        back = host_loong64_BNE_(block, REG_A1, REG_ZERO);
        host_loong64_branch_set_offset(back, target);
        host_loong64_branch_set_offset(copied, &block_write_data[block_pos]);
    }
    to_break[0] = host_loong64_BLT_(block, REP_CYCLES, REP_END);
    host_loong64_B(block, loop);

    /*Slow path: run elements through the interpreter helper.*/
    rep_patch_list(slow, nr_slow, &block_write_data[block_pos]);
    rep_writeback(block, is_stos, a32);
    host_loong64_ADDI_D(block, REG_R3, REG_R3, -64);
    host_loong64_STRX_IMM(block, REG_RA, REG_R3, 0);
    host_loong64_STRX_IMM(block, REP_END, REG_R3, 8);
    host_loong64_STRX_IMM(block, REP_STEP, REG_R3, 16);
    host_loong64_STRX_IMM(block, REP_ELEMCYC, REG_R3, 24);
    host_loong64_STRX_IMM(block, REP_SLOW, REG_R3, 32);
    host_loong64_STRX_IMM(block, REP_WL, REG_R3, 40);
    if (!is_stos) {
        host_loong64_STRX_IMM(block, REP_SEG, REG_R3, 48);
        host_loong64_STRX_IMM(block, REP_RL, REG_R3, 56);
        host_loong64_MOV_REG(block, REG_A0, REP_SEG);
    } else {
        host_loong64_STRX_IMM(block, REP_VAL, REG_R3, 48);
        host_loong64_MOV_REG(block, REG_A0, REG_ZERO);
    }
    host_loong64_MOV_REG(block, REG_A1, REP_END);
    host_loong64_call(block, (void *) run_func);
    host_loong64_LDRX_IMM(block, REG_RA, REG_R3, 0);
    host_loong64_LDRX_IMM(block, REP_END, REG_R3, 8);
    host_loong64_LDRX_IMM(block, REP_STEP, REG_R3, 16);
    host_loong64_LDRX_IMM(block, REP_ELEMCYC, REG_R3, 24);
    host_loong64_LDRX_IMM(block, REP_SLOW, REG_R3, 32);
    host_loong64_LDRX_IMM(block, REP_WL, REG_R3, 40);
    if (!is_stos) {
        host_loong64_LDRX_IMM(block, REP_SEG, REG_R3, 48);
        host_loong64_LDRX_IMM(block, REP_RL, REG_R3, 56);
    } else {
        host_loong64_LDRX_IMM(block, REP_VAL, REG_R3, 48);
    }
    host_loong64_ADDI_D(block, REG_R3, REG_R3, 64);
    rep_load_regs(block, is_stos, a32);
    host_loong64_MOV_W(block, REG_A0, REG_A0);
    to_abort = host_loong64_BNE_(block, REG_A0, REG_ZERO);
    host_loong64_LDRB_IMM(block, REG_A0, REG_CPUSTATE, rep_state_offset(&cpu_state._smi_line));
    to_smi      = host_loong64_BNE_(block, REG_A0, REG_ZERO);
    to_break[1] = host_loong64_BLT_(block, REP_CYCLES, REP_END);
    host_loong64_B(block, loop);

    /*Count exhausted.*/
    host_loong64_branch_set_offset(to_done, &block_write_data[block_pos]);
    rep_writeback(block, is_stos, a32);
    codegen_alloc(block, 8);
    done_ret = &block_write_data[block_pos];
    host_loong64_MOV_REG(block, REG_A0, REG_ZERO);
    host_loong64_RET(block);

    /*Out of cycles: carry on if count hit zero on the same element.*/
    rep_patch_list(to_break, 2, &block_write_data[block_pos]);
    rep_writeback(block, is_stos, a32);
    branch = host_loong64_BEQ_(block, REP_CNT, REG_ZERO);
    host_loong64_branch_set_offset(branch, done_ret);
    branch = host_loong64_B_(block);

    /*Faulting element.*/
    host_loong64_branch_set_offset(to_abort, &block_write_data[block_pos]);
    rep_writeback(block, is_stos, a32);

    host_loong64_branch_set_offset(branch, &block_write_data[block_pos]);
    codegen_alloc(block, 16);
    set_pc = &block_write_data[block_pos];
    host_loong64_LDR_W_IMM(block, REG_A1, REG_CPUSTATE, rep_state_offset(&cpu_state.oldpc));
    host_loong64_STR_W_IMM(block, REG_A1, REG_CPUSTATE, rep_state_offset(&cpu_state.pc));
    host_loong64_ORI(block, REG_A0, REG_ZERO, 1);
    host_loong64_RET(block);

    /*SMI: restart instruction if elements remain, else exit with pc after it.*/
    host_loong64_branch_set_offset(to_smi, &block_write_data[block_pos]);
    rep_writeback(block, is_stos, a32);
    branch = host_loong64_BNE_(block, REP_CNT, REG_ZERO);
    host_loong64_branch_set_offset(branch, set_pc);
    host_loong64_ORI(block, REG_A0, REG_ZERO, 1);
    host_loong64_RET(block);

    if (nr_slow > REP_MAX_PATCH)
        fatal("build_rep_routine - too many slow path branches\n");

    return entry;
}

#    define LOAD_SEG_ENTRY(field) ((int) offsetof(seg_load_cache_t, field))
#    define LOAD_SEG_MAX_MISS     10

_Static_assert(sizeof(seg_load_cache_t) == 64, "seg_load_cache_t size");
_Static_assert(sizeof(cs_load_cache_t) == 64, "cs_load_cache_t size");
_Static_assert((offsetof(x86seg, base) == 0) && (offsetof(x86seg, limit) == 4),
               "x86seg base and limit are compared as one 64-bit word");
_Static_assert(offsetof(seg_load_cache_t, dt_limit) == (offsetof(seg_load_cache_t, dt_base) + 4),
               "seg_load_cache_t dt_base and dt_limit are adjacent");
_Static_assert(offsetof(cs_load_cache_t, dt_limit) == (offsetof(cs_load_cache_t, dt_base) + 4),
               "cs_load_cache_t dt_base and dt_limit are adjacent");
_Static_assert((offsetof(x86seg, ar_high) == (offsetof(x86seg, access) + 1)) && (offsetof(x86seg, seg) == (offsetof(x86seg, access) + 2)),
               "a null selector's access, ar_high and selector are stored as one word");

/*Protected-mode segment load cache fast path for DS/ES/FS/GS/SS.
  In: REG_A0 = 16-bit zero-extended selector.
  Out: REG_A0 = 0 on fast hit/null, else tail-jumps to loadseg_pm_fast(A0, seg).*/
static void *
build_load_seg_routine(codeblock_t *block, x86seg *seg)
{
    int       seg_offset = rep_state_offset(seg);
    uint32_t *miss[LOAD_SEG_MAX_MISS];
    int       nr_miss  = 0;
    uint32_t *null_sel = NULL;
    void     *entry;

    codegen_alloc(block, 128);
    entry = &block_write_data[block_pos];

    host_loong64_LDRB_IMM(block, REG_A3, REG_CPUSTATE, rep_state_offset(&cpu_state.abrt));
    host_loong64_LDRH_IMM(block, REG_A4, REG_CPUSTATE, rep_state_offset(&cpu_state.CR0.w));
    host_loong64_LDRH_IMM(block, REG_A5, REG_CPUSTATE, rep_state_offset(&cpu_state.eflags));
    miss[nr_miss++] = host_loong64_BNE_(block, REG_A3, REG_ZERO);
    host_loong64_ANDI(block, REG_A4, REG_A4, 1);
    miss[nr_miss++] = host_loong64_BEQ_(block, REG_A4, REG_ZERO);
    host_loong64_ANDI(block, REG_A5, REG_A5, VM_FLAG);
    miss[nr_miss++] = host_loong64_BNE_(block, REG_A5, REG_ZERO);
    if (seg != &cpu_state.seg_ss) {
        host_loong64_SHR_D_IMM(block, REG_A3, REG_A0, 2);
        null_sel = host_loong64_BEQ_(block, REG_A3, REG_ZERO);
    }

    /*Tag in A2: selector | (CPL << 16) | SEG_LOAD_CACHE_VALID; CPL kept in A3.*/
    host_loong64_LDRB_IMM(block, REG_A3, REG_CPUSTATE, rep_state_offset(&cpu_state.seg_cs.access));
    host_loong64_UBFX_D(block, REG_A3, REG_A3, 5, 2);
    host_loong64_SHL_D_IMM(block, REG_A2, REG_A3, 16);
    host_loong64_OR_REG(block, REG_A2, REG_A2, REG_A0);
    host_loong64_OR_IMM(block, REG_A2, REG_A2, (uint32_t) SEG_LOAD_CACHE_VALID);

    /*A1 = &seg_load_cache[(selector >> 2) & 255].*/
    host_loong64_MOVX_IMM(block, REG_A1, (uint64_t) (uintptr_t) seg_load_cache);
    host_loong64_ANDI(block, REG_A4, REG_A0, (SEG_LOAD_CACHE_SIZE - 1) << 2);
    host_loong64_ALSL_D(block, REG_A1, REG_A4, REG_A1, 4);

    host_loong64_LDR_W_IMM(block, REG_A4, REG_A1, LOAD_SEG_ENTRY(tag));
    miss[nr_miss++] = host_loong64_BNE_(block, REG_A4, REG_A2);

    if (seg == &cpu_state.seg_ss) {
        /*RPL == CPL; P, DPL == CPL, S, data, W and A set, expand-down clear.*/
        host_loong64_XOR_REG(block, REG_A4, REG_A0, REG_A3);
        host_loong64_ANDI(block, REG_A4, REG_A4, 3);
        miss[nr_miss++] = host_loong64_BNE_(block, REG_A4, REG_ZERO);
        host_loong64_LDR_W_IMM(block, REG_A4, REG_A1, LOAD_SEG_ENTRY(desc) + 4);
        host_loong64_AND_IMM(block, REG_A4, REG_A4, 0xfb00);
        host_loong64_mov_imm(block, REG_A5, 0x9300);
        host_loong64_SHL_D_IMM(block, REG_A6, REG_A3, 13);
        host_loong64_OR_REG(block, REG_A5, REG_A5, REG_A6);
        miss[nr_miss++] = host_loong64_BNE_(block, REG_A4, REG_A5);
    }

    /*Table base and limit.*/
    host_loong64_LDRX_IMM(block, REG_A3, REG_A1, LOAD_SEG_ENTRY(dt));
    host_loong64_LDRX_IMM(block, REG_A4, REG_A1, LOAD_SEG_ENTRY(dt_base));
    host_loong64_LDRX_IMM(block, REG_A3, REG_A3, 0);
    miss[nr_miss++] = host_loong64_BNE_(block, REG_A3, REG_A4);

    /*Descriptor lookup and 8-byte compare.*/
    host_loong64_LDRX_IMM(block, REG_A3, REG_A1, LOAD_SEG_ENTRY(lookup));
    host_loong64_LDRX_IMM(block, REG_A4, REG_A1, LOAD_SEG_ENTRY(desc));
    host_loong64_LDRX_IMM(block, REG_A3, REG_A3, 0);
    host_loong64_ADDI_D(block, REG_A5, REG_A3, 1);
    miss[nr_miss++] = host_loong64_BEQ_(block, REG_A5, REG_ZERO);
    host_loong64_LDR_W_IMM(block, REG_A5, REG_A1, LOAD_SEG_ENTRY(addr));
    host_loong64_LDRX_REG(block, REG_A3, REG_A3, REG_A5);
    miss[nr_miss++] = host_loong64_BNE_(block, REG_A3, REG_A4);

    /*Copy 20-byte x86seg image, clear checked and null_sel.*/
    host_loong64_LDRX_IMM(block, REG_A3, REG_A1, LOAD_SEG_ENTRY(image));
    host_loong64_LDRX_IMM(block, REG_A4, REG_A1, LOAD_SEG_ENTRY(image) + 8);
    host_loong64_LDR_W_IMM(block, REG_A5, REG_A1, LOAD_SEG_ENTRY(image) + 16);
    host_loong64_ADDX_IMM(block, REG_T3, REG_CPUSTATE, seg_offset);
    host_loong64_STRX_IMM(block, REG_A3, REG_T3, 0);
    host_loong64_STRX_IMM(block, REG_A4, REG_T3, 8);
    host_loong64_STR_W_IMM(block, REG_A5, REG_T3, 16);
    host_loong64_STR_W_IMM(block, REG_ZERO, REG_T3, (int) offsetof(x86seg, checked));
    host_loong64_STR_W_IMM(block, REG_ZERO, REG_T3, (int) offsetof(x86seg, null_sel));

    /*Update cpu_cur_status as seg_load_status() leaves it.*/
    host_loong64_MOVX_IMM(block, REG_T4, (uint64_t) (uintptr_t) &cpu_cur_status);
    host_loong64_LDRH_IMM(block, REG_A6, REG_T4, 0);
    if (seg == &cpu_state.seg_ss) {
        host_loong64_LDRH_IMM(block, REG_A7, REG_A1, LOAD_SEG_ENTRY(status_es));
        host_loong64_AND_IMM(block, REG_A6, REG_A6, 0xffff & ~(CPU_STATUS_NOTFLATSS | CPU_STATUS_NOTWIDESS | CPU_STATUS_NOTWIDE0SS | CPU_STATUS_STACK32));
        host_loong64_UBFX_D(block, REG_A5, REG_A7, 10, 1);
        host_loong64_SHL_D_IMM(block, REG_A5, REG_A5, 9);
        host_loong64_OR_REG(block, REG_A6, REG_A6, REG_A5);
        host_loong64_LDR_W_IMM(block, REG_A5, REG_A1, LOAD_SEG_ENTRY(image) + (int) offsetof(x86seg, limit_high));
        host_loong64_ADDI_W(block, REG_A5, REG_A5, 1);
        host_loong64_SLTU(block, REG_A5, REG_ZERO, REG_A5);
        host_loong64_SHL_D_IMM(block, REG_A5, REG_A5, 12);
        host_loong64_OR_REG(block, REG_A6, REG_A6, REG_A5);
        host_loong64_LDRH_IMM(block, REG_A5, REG_A1, LOAD_SEG_ENTRY(status_ds));
        host_loong64_UBFX_D(block, REG_A5, REG_A5, 14, 1);
        host_loong64_SHL_D_IMM(block, REG_A5, REG_A5, 15);
        host_loong64_OR_REG(block, REG_A6, REG_A6, REG_A5);
        host_loong64_LDR_W_IMM(block, REG_A5, REG_A1, LOAD_SEG_ENTRY(desc) + 4);
        host_loong64_UBFX_D(block, REG_A5, REG_A5, 22, 1);
        host_loong64_MOVX_IMM(block, REG_A4, (uint64_t) (uintptr_t) &stack32);
        host_loong64_STR_W_IMM(block, REG_A5, REG_A4, 0);
        host_loong64_SHL_D_IMM(block, REG_A5, REG_A5, 1);
        host_loong64_OR_REG(block, REG_A6, REG_A6, REG_A5);
        host_loong64_AND_IMM(block, REG_A7, REG_A7, CPU_STATUS_NOT64K);
    } else if (seg == &cpu_state.seg_ds) {
        host_loong64_LDRH_IMM(block, REG_A7, REG_A1, LOAD_SEG_ENTRY(status_ds));
        host_loong64_AND_IMM(block, REG_A6, REG_A6, 0xffff & ~(CPU_STATUS_NOTFLATDS | CPU_STATUS_NOTWIDEDS | CPU_STATUS_NOTWIDE0DS));
    } else {
        host_loong64_LDRH_IMM(block, REG_A7, REG_A1, LOAD_SEG_ENTRY(status_es));
        if (seg == &cpu_state.seg_es)
            host_loong64_AND_IMM(block, REG_A6, REG_A6, 0xffff & ~CPU_STATUS_NOTFLATES);
        else
            host_loong64_AND_IMM(block, REG_A7, REG_A7, CPU_STATUS_NOT64K);
    }
    host_loong64_OR_REG(block, REG_A6, REG_A6, REG_A7);
    host_loong64_STRH_IMM(block, REG_A6, REG_T4, 0);

    host_loong64_MOVX_IMM(block, REG_T4, (uint64_t) (uintptr_t) &cpl_override);
    host_loong64_STR_W_IMM(block, REG_ZERO, REG_T4, 0);
    if (seg == &cpu_state.seg_ds) {
        host_loong64_MOVX_IMM(block, REG_T4, (uint64_t) (uintptr_t) &codegen_flat_ds);
        host_loong64_STR_W_IMM(block, REG_ZERO, REG_T4, 0);
        host_loong64_MOVX_IMM(block, REG_T4, (uint64_t) (uintptr_t) &codegen_wide_ds);
        host_loong64_STR_W_IMM(block, REG_ZERO, REG_T4, 0);
    } else if (seg == &cpu_state.seg_es) {
        host_loong64_MOVX_IMM(block, REG_T4, (uint64_t) (uintptr_t) &codegen_flat_es);
        host_loong64_STR_W_IMM(block, REG_ZERO, REG_T4, 0);
    } else if (seg == &cpu_state.seg_ss) {
        host_loong64_MOVX_IMM(block, REG_T4, (uint64_t) (uintptr_t) &codegen_flat_ss);
        host_loong64_STR_W_IMM(block, REG_ZERO, REG_T4, 0);
        host_loong64_MOVX_IMM(block, REG_T4, (uint64_t) (uintptr_t) &codegen_wide_ss);
        host_loong64_STR_W_IMM(block, REG_ZERO, REG_T4, 0);
    }
    host_loong64_MOV_REG(block, REG_A0, REG_ZERO);
    host_loong64_RET(block);

    if (null_sel) {
        host_loong64_branch_set_offset(null_sel, &block_write_data[block_pos]);
        host_loong64_ADDX_IMM(block, REG_T3, REG_CPUSTATE, seg_offset);
        host_loong64_mov_imm(block, REG_A3, 0x1080);
        host_loong64_SHL_D_IMM(block, REG_A4, REG_A0, 16);
        host_loong64_OR_REG(block, REG_A3, REG_A3, REG_A4);
        host_loong64_STR_W_IMM(block, REG_A3, REG_T3, (int) offsetof(x86seg, access));
        host_loong64_ADDI_W(block, REG_A4, REG_ZERO, -1);
        host_loong64_STR_W_IMM(block, REG_A4, REG_T3, (int) offsetof(x86seg, base));
        host_loong64_STR_W_IMM(block, REG_ZERO, REG_T3, (int) offsetof(x86seg, checked));
        host_loong64_ORI(block, REG_A4, REG_ZERO, 1);
        host_loong64_STR_W_IMM(block, REG_A4, REG_T3, (int) offsetof(x86seg, null_sel));
        if ((seg == &cpu_state.seg_ds) || (seg == &cpu_state.seg_es)) {
            host_loong64_MOVX_IMM(block, REG_T4, (uint64_t) (uintptr_t) &cpu_cur_status);
            host_loong64_LDRH_IMM(block, REG_A6, REG_T4, 0);
            host_loong64_OR_IMM(block, REG_A6, REG_A6,
                                (seg == &cpu_state.seg_ds) ? (CPU_STATUS_NOTFLATDS | CPU_STATUS_NOTWIDEDS | CPU_STATUS_NOTWIDE0DS) : CPU_STATUS_NOTFLATES);
            host_loong64_STRH_IMM(block, REG_A6, REG_T4, 0);
        }
        host_loong64_MOV_REG(block, REG_A0, REG_ZERO);
        host_loong64_RET(block);
    }

    if (nr_miss > LOAD_SEG_MAX_MISS)
        fatal("build_load_seg_routine - too many miss branches\n");
    for (int c = 0; c < nr_miss; c++)
        host_loong64_branch_set_offset(miss[c], &block_write_data[block_pos]);
    host_loong64_MOVX_IMM(block, REG_A1, (uint64_t) (uintptr_t) seg);
    host_loong64_jump(block, (uintptr_t) loadseg_pm_fast);
    return entry;
}

#    define FAR_ENTRY(field) ((int) offsetof(cs_load_cache_t, field))
#    define FAR_MAX_MISS     24

/*Validate cs_load_cache entry for sel_reg at cpl_reg; leaves &cs_load_cache[idx]
  in REG_A2. Uses A3-A5.*/
static void
build_far_cs_test(codeblock_t *block, int sel_reg, int cpl_reg, uint32_t **miss, int *nr_miss)
{
    host_loong64_SHL_D_IMM(block, REG_A3, cpl_reg, 16);
    host_loong64_OR_REG(block, REG_A3, REG_A3, sel_reg);
    host_loong64_OR_IMM(block, REG_A3, REG_A3, (uint32_t) SEG_LOAD_CACHE_VALID);

    host_loong64_MOVX_IMM(block, REG_A2, (uint64_t) (uintptr_t) cs_load_cache);
    host_loong64_ANDI(block, REG_A4, sel_reg, (CS_LOAD_CACHE_SIZE - 1) << 2);
    host_loong64_ALSL_D(block, REG_A2, REG_A4, REG_A2, 4);

    host_loong64_LDR_W_IMM(block, REG_A4, REG_A2, FAR_ENTRY(tag));
    miss[(*nr_miss)++] = host_loong64_BNE_(block, REG_A4, REG_A3);

    host_loong64_LDRX_IMM(block, REG_A3, REG_A2, FAR_ENTRY(dt));
    host_loong64_LDRX_IMM(block, REG_A4, REG_A2, FAR_ENTRY(dt_base));
    host_loong64_LDRX_IMM(block, REG_A3, REG_A3, 0);
    miss[(*nr_miss)++] = host_loong64_BNE_(block, REG_A3, REG_A4);

    host_loong64_LDRX_IMM(block, REG_A3, REG_A2, FAR_ENTRY(lookup));
    host_loong64_LDRX_IMM(block, REG_A4, REG_A2, FAR_ENTRY(desc));
    host_loong64_LDRX_IMM(block, REG_A3, REG_A3, 0);
    host_loong64_ADDI_D(block, REG_A5, REG_A3, 1);
    miss[(*nr_miss)++] = host_loong64_BEQ_(block, REG_A5, REG_ZERO);
    host_loong64_LDR_W_IMM(block, REG_A5, REG_A2, FAR_ENTRY(addr));
    host_loong64_LDRX_REG(block, REG_A3, REG_A3, REG_A5);
    miss[(*nr_miss)++] = host_loong64_BNE_(block, REG_A3, REG_A4);

    /*CPL 3 ? (oldcpl != 3) : (mem_held_num != 0).*/
    host_loong64_MOVX_IMM(block, REG_A3, (uint64_t) (uintptr_t) &mem_held_num);
    host_loong64_LDR_W_IMM(block, REG_A3, REG_A3, 0);
    host_loong64_MOVX_IMM(block, REG_A4, (uint64_t) (uintptr_t) &oldcpl);
    host_loong64_LDR_W_IMM(block, REG_A4, REG_A4, 0);
    host_loong64_XOR_IMM(block, REG_A4, REG_A4, 3);
    host_loong64_XOR_IMM(block, REG_A5, cpl_reg, 3);
    host_loong64_MASKEQZ(block, REG_A3, REG_A3, REG_A5);
    host_loong64_MASKNEZ(block, REG_A4, REG_A4, REG_A5);
    host_loong64_OR_REG(block, REG_A3, REG_A3, REG_A4);
    miss[(*nr_miss)++] = host_loong64_BNE_(block, REG_A3, REG_ZERO);
}

/*Apply cs_load_cache entry at REG_A2 to cpu_state.seg_cs, cpu_cur_status,
  use32, oldcpl, and cpl_override. Uses A3-A7.*/
static void
build_far_cs_load(codeblock_t *block, int cpl_reg)
{
    host_loong64_LDRX_IMM(block, REG_A3, REG_A2, FAR_ENTRY(image));
    host_loong64_LDRX_IMM(block, REG_A4, REG_A2, FAR_ENTRY(image) + 8);
    host_loong64_LDR_W_IMM(block, REG_A5, REG_A2, FAR_ENTRY(image) + 16);
    host_loong64_ADDX_IMM(block, REG_A6, REG_CPUSTATE, rep_state_offset(&cpu_state.seg_cs));
    host_loong64_STRX_IMM(block, REG_A3, REG_A6, 0);
    host_loong64_STRX_IMM(block, REG_A4, REG_A6, 8);
    host_loong64_STR_W_IMM(block, REG_A5, REG_A6, 16);
    host_loong64_STR_W_IMM(block, REG_ZERO, REG_A6, (int) offsetof(x86seg, checked));

    host_loong64_MOVX_IMM(block, REG_A6, (uint64_t) (uintptr_t) &cpu_cur_status);
    host_loong64_LDRH_IMM(block, REG_A7, REG_A6, 0);
    host_loong64_LDRH_IMM(block, REG_A5, REG_A2, FAR_ENTRY(status));
    host_loong64_AND_IMM(block, REG_A7, REG_A7, 0xffff & ~CPU_STATUS_USE32);
    host_loong64_OR_REG(block, REG_A7, REG_A7, REG_A5);
    host_loong64_STRH_IMM(block, REG_A7, REG_A6, 0);

    host_loong64_LDRH_IMM(block, REG_A5, REG_A2, FAR_ENTRY(use32));
    host_loong64_MOVX_IMM(block, REG_A6, (uint64_t) (uintptr_t) &use32);
    host_loong64_STR_W_IMM(block, REG_A5, REG_A6, 0);
    host_loong64_MOVX_IMM(block, REG_A6, (uint64_t) (uintptr_t) &oldcpl);
    host_loong64_STR_W_IMM(block, cpl_reg, REG_A6, 0);
    host_loong64_MOVX_IMM(block, REG_A6, (uint64_t) (uintptr_t) &cpl_override);
    host_loong64_STR_W_IMM(block, REG_ZERO, REG_A6, 0);
}

/*Branches to miss unless [off_reg, off_reg + width - 1] lies within
  [lim_lo_reg, lim_hi_reg]; all three inputs are zero-extended 32-bit.*/
static void
build_far_item_in_limits(codeblock_t *block, int off_reg, int width, int lim_lo_reg, int lim_hi_reg, uint32_t **miss, int *nr_miss)
{
    miss[(*nr_miss)++] = host_loong64_BLTU_(block, off_reg, lim_lo_reg);
    host_loong64_ADDI_D(block, REG_A3, off_reg, width - 1);
    miss[(*nr_miss)++] = host_loong64_BLTU_(block, lim_hi_reg, REG_A3);
}

/*Protected-mode same-privilege RETF fast path (pmoderetf_pm_fast).
  In: REG_A0 = is32, REG_A1 = immediate pop count.*/
static void *
build_retf_routine(codeblock_t *block, int is32, int stack_32)
{
    const int width = is32 ? 4 : 2;
    uint32_t *miss[FAR_MAX_MISS];
    int       nr_miss = 0;
    void     *entry;

    codegen_alloc(block, 128);
    entry = &block_write_data[block_pos];

    host_loong64_LDRB_IMM(block, REG_A3, REG_CPUSTATE, rep_state_offset(&cpu_state.abrt));
    host_loong64_LDRH_IMM(block, REG_A4, REG_CPUSTATE, rep_state_offset(&cpu_state.CR0.w));
    host_loong64_LDRH_IMM(block, REG_A5, REG_CPUSTATE, rep_state_offset(&cpu_state.eflags));
    miss[nr_miss++] = host_loong64_BNE_(block, REG_A3, REG_ZERO);
    host_loong64_ANDI(block, REG_A4, REG_A4, 1);
    miss[nr_miss++] = host_loong64_BEQ_(block, REG_A4, REG_ZERO);
    host_loong64_ANDI(block, REG_A5, REG_A5, VM_FLAG);
    miss[nr_miss++] = host_loong64_BNE_(block, REG_A5, REG_ZERO);
    host_loong64_MOVX_IMM(block, REG_A3, (uint64_t) (uintptr_t) &stack32);
    host_loong64_LDR_W_IMM(block, REG_A3, REG_A3, 0);
    if (stack_32)
        miss[nr_miss++] = host_loong64_BEQ_(block, REG_A3, REG_ZERO);
    else
        miss[nr_miss++] = host_loong64_BNE_(block, REG_A3, REG_ZERO);

    /*T0 = SS.base, T2 = SS.limit_low, T3 = SS.limit_high; A6, A7 = item offsets.*/
    host_loong64_ADDX_IMM(block, REG_T7, REG_CPUSTATE, rep_state_offset(&cpu_state.seg_ss));
    host_loong64_LDR_W_IMM(block, REG_T0, REG_T7, (int) offsetof(x86seg, base));
    host_loong64_ADDI_W(block, REG_A3, REG_T0, 1);
    miss[nr_miss++] = host_loong64_BEQ_(block, REG_A3, REG_ZERO);
    host_loong64_LDR_W_IMM(block, REG_T2, REG_T7, (int) offsetof(x86seg, limit_low));
    host_loong64_LDR_W_IMM(block, REG_T3, REG_T7, (int) offsetof(x86seg, limit_high));
    if (stack_32) {
        host_loong64_LDR_W_IMM(block, REG_A6, REG_CPUSTATE, rep_state_offset(&ESP));
        host_loong64_ADDI_W(block, REG_A7, REG_A6, width);
        host_loong64_UBFX_D(block, REG_A7, REG_A7, 0, 32);
    } else {
        host_loong64_LDRH_IMM(block, REG_A6, REG_CPUSTATE, rep_state_offset(&SP));
        host_loong64_ADDI_W(block, REG_A7, REG_A6, width);
        host_loong64_UBFX_D(block, REG_A7, REG_A7, 0, 16);
    }
    build_far_item_in_limits(block, REG_A6, width, REG_T2, REG_T3, miss, &nr_miss);
    build_far_item_in_limits(block, REG_A7, width, REG_T2, REG_T3, miss, &nr_miss);

    /*Read T4 = target offset and T5 = selector via readlookup2.*/
    host_loong64_ADD_W_REG(block, REG_A6, REG_T0, REG_A6);
    host_loong64_UBFX_D(block, REG_A6, REG_A6, 0, 32);
    host_loong64_ADD_W_REG(block, REG_A7, REG_T0, REG_A7);
    host_loong64_UBFX_D(block, REG_A7, REG_A7, 0, 32);
    host_loong64_OR_REG(block, REG_A3, REG_A6, REG_A7);
    host_loong64_ANDI(block, REG_A3, REG_A3, width - 1);
    miss[nr_miss++] = host_loong64_BNE_(block, REG_A3, REG_ZERO);
    host_loong64_MOVX_IMM(block, REG_T7, (uint64_t) (uintptr_t) readlookup2);
    host_loong64_SHR_D_IMM(block, REG_A3, REG_A6, 12);
    host_loong64_SHL_D_IMM(block, REG_A3, REG_A3, 3);
    host_loong64_LDRX_REG(block, REG_A3, REG_T7, REG_A3);
    host_loong64_ADDI_D(block, REG_A5, REG_A3, 1);
    miss[nr_miss++] = host_loong64_BEQ_(block, REG_A5, REG_ZERO);
    host_loong64_SHR_D_IMM(block, REG_A4, REG_A7, 12);
    host_loong64_SHL_D_IMM(block, REG_A4, REG_A4, 3);
    host_loong64_LDRX_REG(block, REG_A4, REG_T7, REG_A4);
    host_loong64_ADDI_D(block, REG_A5, REG_A4, 1);
    miss[nr_miss++] = host_loong64_BEQ_(block, REG_A5, REG_ZERO);
    if (is32)
        host_loong64_LDR_REG(block, REG_T4, REG_A3, REG_A6);
    else
        host_loong64_LDRH_REG(block, REG_T4, REG_A3, REG_A6);
    host_loong64_LDRH_REG(block, REG_T5, REG_A4, REG_A7);

    /*T6 = CPL; require RPL == CPL.*/
    host_loong64_LDRB_IMM(block, REG_T6, REG_CPUSTATE, rep_state_offset(&cpu_state.seg_cs.access));
    host_loong64_UBFX_D(block, REG_T6, REG_T6, 5, 2);
    host_loong64_ANDI(block, REG_A3, REG_T5, 3);
    miss[nr_miss++] = host_loong64_BNE_(block, REG_A3, REG_T6);

    build_far_cs_test(block, REG_T5, REG_T6, miss, &nr_miss);

    /*Target offset within new CS limit.*/
    host_loong64_LDR_W_IMM(block, REG_A3, REG_A2, FAR_ENTRY(image) + (int) offsetof(x86seg, limit));
    miss[nr_miss++] = host_loong64_BLTU_(block, REG_A3, REG_T4);

    if (stack_32) {
        host_loong64_LDR_W_IMM(block, REG_A3, REG_CPUSTATE, rep_state_offset(&ESP));
        host_loong64_ADDI_W(block, REG_A3, REG_A3, 2 * width);
        host_loong64_ADD_W_REG(block, REG_A3, REG_A3, REG_A1);
        host_loong64_STR_W_IMM(block, REG_A3, REG_CPUSTATE, rep_state_offset(&ESP));
    } else {
        host_loong64_LDRH_IMM(block, REG_A3, REG_CPUSTATE, rep_state_offset(&SP));
        host_loong64_ADDI_W(block, REG_A3, REG_A3, 2 * width);
        host_loong64_ADD_W_REG(block, REG_A3, REG_A3, REG_A1);
        host_loong64_STRH_IMM(block, REG_A3, REG_CPUSTATE, rep_state_offset(&SP));
    }
    host_loong64_STR_W_IMM(block, REG_T4, REG_CPUSTATE, rep_state_offset(&cpu_state.pc));
    build_far_cs_load(block, REG_T6);
    host_loong64_MOVX_IMM(block, REG_A6, (uint64_t) (uintptr_t) &timing_retf_pm);
    host_loong64_LDR_W_IMM(block, REG_A7, REG_A6, 0);
    host_loong64_LDR_W_IMM(block, REG_A5, REG_CPUSTATE, rep_state_offset(&cpu_state._cycles));
    host_loong64_SUB_W_REG(block, REG_A5, REG_A5, REG_A7);
    host_loong64_STR_W_IMM(block, REG_A5, REG_CPUSTATE, rep_state_offset(&cpu_state._cycles));
    host_loong64_RET(block);

    if (nr_miss > FAR_MAX_MISS)
        fatal("build_retf_routine - too many miss branches\n");
    for (int c = 0; c < nr_miss; c++)
        host_loong64_branch_set_offset(miss[c], &block_write_data[block_pos]);
    host_loong64_jump(block, (uintptr_t) pmoderetf_pm_fast);
    return entry;
}

/*Protected-mode same-privilege CALL far fast path (dynarec_call_far_w/l).
  In: REG_A0 = selector (16-bit zero-extended), REG_A1 = return address,
  cpu_state.pc = target offset.*/
static void *
build_call_far_routine(codeblock_t *block, int is32, int stack_32)
{
    const int width = is32 ? 4 : 2;
    uint32_t *miss[FAR_MAX_MISS];
    int       nr_miss = 0;
    void     *entry;

    codegen_alloc(block, 128);
    entry = &block_write_data[block_pos];

    host_loong64_LDRB_IMM(block, REG_A3, REG_CPUSTATE, rep_state_offset(&cpu_state.abrt));
    host_loong64_LDRH_IMM(block, REG_A4, REG_CPUSTATE, rep_state_offset(&cpu_state.CR0.w));
    host_loong64_LDRH_IMM(block, REG_A5, REG_CPUSTATE, rep_state_offset(&cpu_state.eflags));
    miss[nr_miss++] = host_loong64_BNE_(block, REG_A3, REG_ZERO);
    host_loong64_ANDI(block, REG_A4, REG_A4, 1);
    miss[nr_miss++] = host_loong64_BEQ_(block, REG_A4, REG_ZERO);
    host_loong64_ANDI(block, REG_A5, REG_A5, VM_FLAG);
    miss[nr_miss++] = host_loong64_BNE_(block, REG_A5, REG_ZERO);
    host_loong64_MOVX_IMM(block, REG_A3, (uint64_t) (uintptr_t) &cpu_debug_regs_486);
    host_loong64_LDR_W_IMM(block, REG_A3, REG_A3, 0);
    miss[nr_miss++] = host_loong64_BNE_(block, REG_A3, REG_ZERO);
    host_loong64_MOVX_IMM(block, REG_A3, (uint64_t) (uintptr_t) &stack32);
    host_loong64_LDR_W_IMM(block, REG_A3, REG_A3, 0);
    if (stack_32)
        miss[nr_miss++] = host_loong64_BEQ_(block, REG_A3, REG_ZERO);
    else
        miss[nr_miss++] = host_loong64_BNE_(block, REG_A3, REG_ZERO);

    /*T0 = SS.base, T2 = SS.limit_low, T3 = SS.limit_high; A6, A7 = push offsets.*/
    host_loong64_ADDX_IMM(block, REG_T7, REG_CPUSTATE, rep_state_offset(&cpu_state.seg_ss));
    host_loong64_LDR_W_IMM(block, REG_T0, REG_T7, (int) offsetof(x86seg, base));
    host_loong64_ADDI_W(block, REG_A3, REG_T0, 1);
    miss[nr_miss++] = host_loong64_BEQ_(block, REG_A3, REG_ZERO);
    host_loong64_LDR_W_IMM(block, REG_T2, REG_T7, (int) offsetof(x86seg, limit_low));
    host_loong64_LDR_W_IMM(block, REG_T3, REG_T7, (int) offsetof(x86seg, limit_high));
    if (stack_32) {
        host_loong64_LDR_W_IMM(block, REG_A5, REG_CPUSTATE, rep_state_offset(&ESP));
        host_loong64_ADDI_W(block, REG_A6, REG_A5, -width);
        host_loong64_UBFX_D(block, REG_A6, REG_A6, 0, 32);
        host_loong64_ADDI_W(block, REG_A7, REG_A5, -2 * width);
        host_loong64_UBFX_D(block, REG_A7, REG_A7, 0, 32);
    } else {
        host_loong64_LDRH_IMM(block, REG_A5, REG_CPUSTATE, rep_state_offset(&SP));
        host_loong64_ADDI_W(block, REG_A6, REG_A5, -width);
        host_loong64_UBFX_D(block, REG_A6, REG_A6, 0, 16);
        host_loong64_ADDI_W(block, REG_A7, REG_A5, -2 * width);
        host_loong64_UBFX_D(block, REG_A7, REG_A7, 0, 16);
    }
    build_far_item_in_limits(block, REG_A6, width, REG_T2, REG_T3, miss, &nr_miss);
    build_far_item_in_limits(block, REG_A7, width, REG_T2, REG_T3, miss, &nr_miss);

    /*T2, T3 = host destination pointers for old CS and return address.*/
    host_loong64_ADD_W_REG(block, REG_A6, REG_T0, REG_A6);
    host_loong64_UBFX_D(block, REG_A6, REG_A6, 0, 32);
    host_loong64_ADD_W_REG(block, REG_A7, REG_T0, REG_A7);
    host_loong64_UBFX_D(block, REG_A7, REG_A7, 0, 32);
    host_loong64_OR_REG(block, REG_A3, REG_A6, REG_A7);
    host_loong64_ANDI(block, REG_A3, REG_A3, width - 1);
    miss[nr_miss++] = host_loong64_BNE_(block, REG_A3, REG_ZERO);
    host_loong64_MOVX_IMM(block, REG_T7, (uint64_t) (uintptr_t) writelookup2);
    host_loong64_SHR_D_IMM(block, REG_A3, REG_A6, 12);
    host_loong64_SHL_D_IMM(block, REG_A3, REG_A3, 3);
    host_loong64_LDRX_REG(block, REG_T2, REG_T7, REG_A3);
    host_loong64_ADDI_D(block, REG_A5, REG_T2, 1);
    miss[nr_miss++] = host_loong64_BEQ_(block, REG_A5, REG_ZERO);
    host_loong64_ADDX_REG(block, REG_T2, REG_T2, REG_A6);
    host_loong64_SHR_D_IMM(block, REG_A3, REG_A7, 12);
    host_loong64_SHL_D_IMM(block, REG_A3, REG_A3, 3);
    host_loong64_LDRX_REG(block, REG_T3, REG_T7, REG_A3);
    host_loong64_ADDI_D(block, REG_A5, REG_T3, 1);
    miss[nr_miss++] = host_loong64_BEQ_(block, REG_A5, REG_ZERO);
    host_loong64_ADDX_REG(block, REG_T3, REG_T3, REG_A7);

    /*T4 = target offset (in operand size); T6 = CPL.*/
    host_loong64_LDR_W_IMM(block, REG_T4, REG_CPUSTATE, rep_state_offset(&cpu_state.pc));
    if (!is32)
        host_loong64_UBFX_D(block, REG_T4, REG_T4, 0, 16);
    host_loong64_LDRB_IMM(block, REG_T6, REG_CPUSTATE, rep_state_offset(&cpu_state.seg_cs.access));
    host_loong64_UBFX_D(block, REG_T6, REG_T6, 5, 2);

    build_far_cs_test(block, REG_A0, REG_T6, miss, &nr_miss);

    /*Target offset within new CS limit.*/
    host_loong64_LDR_W_IMM(block, REG_A3, REG_A2, FAR_ENTRY(image) + (int) offsetof(x86seg, limit));
    miss[nr_miss++] = host_loong64_BLTU_(block, REG_A3, REG_T4);

    /*Push old CS (zero-extended) and return address.*/
    host_loong64_LDRH_IMM(block, REG_A3, REG_CPUSTATE, rep_state_offset(&CS));
    if (is32) {
        host_loong64_STR_W_IMM(block, REG_A3, REG_T2, 0);
        host_loong64_STR_W_IMM(block, REG_A1, REG_T3, 0);
    } else {
        host_loong64_STRH_IMM(block, REG_A3, REG_T2, 0);
        host_loong64_STRH_IMM(block, REG_A1, REG_T3, 0);
    }

    host_loong64_STR_W_IMM(block, REG_T4, REG_CPUSTATE, rep_state_offset(&cpu_state.pc));
    host_loong64_MOVX_IMM(block, REG_A3, (uint64_t) (uintptr_t) &optype);
    host_loong64_STR_W_IMM(block, REG_ZERO, REG_A3, 0);
    host_loong64_MOVX_IMM(block, REG_A3, (uint64_t) (uintptr_t) &cgate16);
    host_loong64_STR_W_IMM(block, REG_ZERO, REG_A3, 0);
    host_loong64_MOVX_IMM(block, REG_A3, (uint64_t) (uintptr_t) &cgate32);
    host_loong64_STR_W_IMM(block, REG_ZERO, REG_A3, 0);
    host_loong64_MOVX_IMM(block, REG_A3, (uint64_t) (uintptr_t) &cgate_task);
    host_loong64_STR_W_IMM(block, REG_ZERO, REG_A3, 0);
    host_loong64_MOVX_IMM(block, REG_A3, (uint64_t) (uintptr_t) &call_gate_undo.active);
    host_loong64_STR_W_IMM(block, REG_ZERO, REG_A3, 0);
    host_loong64_LDR_W_IMM(block, REG_A4, REG_A2, FAR_ENTRY(addr));
    host_loong64_MOVX_IMM(block, REG_A3, (uint64_t) (uintptr_t) &call_far_a_addr);
    host_loong64_STR_W_IMM(block, REG_A4, REG_A3, 0);
    host_loong64_LDRH_IMM(block, REG_A4, REG_A2, FAR_ENTRY(desc) + 4);
    host_loong64_MOVX_IMM(block, REG_A3, (uint64_t) (uintptr_t) &call_far_a_word);
    host_loong64_STRH_IMM(block, REG_A4, REG_A3, 0);
    host_loong64_MOVX_IMM(block, REG_A3, (uint64_t) (uintptr_t) &call_far_a_pending);
    host_loong64_STR_W_IMM(block, REG_ZERO, REG_A3, 0);
    build_far_cs_load(block, REG_T6);
    host_loong64_MOVX_IMM(block, REG_A6, (uint64_t) (uintptr_t) &timing_call_pm);
    host_loong64_LDR_W_IMM(block, REG_A7, REG_A6, 0);
    host_loong64_LDR_W_IMM(block, REG_A5, REG_CPUSTATE, rep_state_offset(&cpu_state._cycles));
    host_loong64_SUB_W_REG(block, REG_A5, REG_A5, REG_A7);
    host_loong64_STR_W_IMM(block, REG_A5, REG_CPUSTATE, rep_state_offset(&cpu_state._cycles));
    host_loong64_MOVX_IMM(block, REG_A6, (uint64_t) (uintptr_t) &oldss);
    host_loong64_STR_W_IMM(block, REG_T0, REG_A6, 0);
    if (stack_32) {
        host_loong64_LDR_W_IMM(block, REG_A3, REG_CPUSTATE, rep_state_offset(&ESP));
        host_loong64_ADDI_W(block, REG_A3, REG_A3, -2 * width);
        host_loong64_STR_W_IMM(block, REG_A3, REG_CPUSTATE, rep_state_offset(&ESP));
    } else {
        host_loong64_LDRH_IMM(block, REG_A3, REG_CPUSTATE, rep_state_offset(&SP));
        host_loong64_ADDI_W(block, REG_A3, REG_A3, -2 * width);
        host_loong64_STRH_IMM(block, REG_A3, REG_CPUSTATE, rep_state_offset(&SP));
    }
    host_loong64_RET(block);

    if (nr_miss > FAR_MAX_MISS)
        fatal("build_call_far_routine - too many miss branches\n");
    for (int c = 0; c < nr_miss; c++)
        host_loong64_branch_set_offset(miss[c], &block_write_data[block_pos]);
    host_loong64_jump(block, (uintptr_t) (is32 ? dynarec_call_far_l : dynarec_call_far_w));
    return entry;
}

static void
build_exit_charged(codeblock_t *block, void **entries, int nr, void *route)
{
    const int offset = rep_state_offset(&cpu_state._cycles);

    for (int c = 1; c <= nr; c++) {
        codegen_alloc(block, 32);
        entries[c - 1] = &block_write_data[block_pos];
        host_loong64_LDR_W_IMM(block, REG_TEMP, REG_CPUSTATE, offset);
        host_loong64_ADD_W_IMM(block, REG_TEMP, REG_TEMP, (uint32_t) (-c));
        host_loong64_STR_W_IMM(block, REG_TEMP, REG_CPUSTATE, offset);
        host_loong64_B(block, route);
    }
}

void *
codegen_exit_dest(void *route, int add)
{
    const int charge = -add;

    if (!add)
        return route;
    if (charge < 1)
        return NULL;
    if ((route == codegen_exit_rout) && (charge <= EXIT_CHARGED_EXIT))
        return codegen_exit_charged[charge - 1];
    if ((route == codegen_gpf_rout) && (charge <= EXIT_CHARGED_GPF))
        return codegen_gpf_charged[charge - 1];
    if ((route == codegen_ss_rout) && (charge <= EXIT_CHARGED_SS))
        return codegen_ss_charged[charge - 1];
    return NULL;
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

    build_exit_charged(block, codegen_exit_charged, EXIT_CHARGED_EXIT, codegen_exit_rout);
    build_exit_charged(block, codegen_gpf_charged, EXIT_CHARGED_GPF, codegen_gpf_rout);
    build_exit_charged(block, codegen_ss_charged, EXIT_CHARGED_SS, codegen_ss_rout);

    for (int is_stos = 0; is_stos < 2; is_stos++) {
        for (int shift = 0; shift < 3; shift++) {
            for (int a32 = 0; a32 < 2; a32++) {
                codegen_rep_rout[is_stos][shift][a32] =
                    build_rep_routine(block, is_stos, shift, a32, codegen_rep_run[is_stos][shift][a32]);
            }
        }
    }

    {
        x86seg *load_seg[5] = { &cpu_state.seg_ds, &cpu_state.seg_es, &cpu_state.seg_fs, &cpu_state.seg_gs, &cpu_state.seg_ss };

        for (int c = 0; c < 5; c++)
            codegen_load_seg_rout[c] = build_load_seg_routine(block, load_seg[c]);
    }

    for (int is32 = 0; is32 < 2; is32++) {
        for (int stack_32 = 0; stack_32 < 2; stack_32++) {
            codegen_retf_rout[is32][stack_32]     = build_retf_routine(block, is32, stack_32);
            codegen_call_far_rout[is32][stack_32] = build_call_far_routine(block, is32, stack_32);
        }
    }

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
    codegen_mem_cold_reset();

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

    codegen_mem_cold_emit(block);
    codegen_lazy_stubs_emit(block);
    codegen_allocator_clean_blocks(block->head_mem_block);
}

#endif
