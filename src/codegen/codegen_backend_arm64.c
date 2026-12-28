#if defined __aarch64__ || defined _M_ARM64

#    include <inttypes.h>
#    include <stddef.h>
#    include <stdlib.h>
#    include <stdint.h>
#    include <86box/86box.h>
#    include "cpu.h"
#    include <86box/mem.h>
#    include <86box/plat.h>

#    include "codegen.h"
#    include "codegen_allocator.h"
#    include "codegen_backend.h"
#    include "codegen_backend_arm64_defs.h"
#    include "codegen_backend_arm64_ops.h"
#    include "codegen_ir_defs.h"
#    include "codegen_link.h"
#    include <86box/dynarec_stats.h>
#    include "codegen_ops_rep.h"
#    include "codegen_reg.h"
#    include "x86.h"
#    include "x86seg_common.h"
#    include "x86seg.h"
#    include "x87_sf.h"
#    include "x87.h"
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
#        include <stddef.h>
#        include <86box/nmi.h>
#        include <86box/timer.h>
#        if defined(__APPLE__)
#            include <pthread.h>
#        endif
#    endif

#    if defined(__linux__) || defined(__APPLE__)
#        include <sys/mman.h>
#        include <unistd.h>
#    endif
#    if defined WIN32 || defined _WIN32 || defined _WIN32
#        include <windows.h>
#    endif
#    include <stdio.h>
#    include <string.h>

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
  branch and changes only its target (codegen_exit_dest). Nearly every
  exit's charge is the instruction's own cycles and those of the few before
  it; a larger one gets an arm in the block. Each is a veneer target too.*/
#    define EXIT_CHARGED_EXIT 128
#    define EXIT_CHARGED_GPF  64
#    define EXIT_CHARGED_SS   32
/*Just past the last shared routine, for the JIT map*/
static void *codegen_stubs_end;
static void *codegen_exit_charged[EXIT_CHARGED_EXIT];
static void *codegen_gpf_charged[EXIT_CHARGED_GPF];
static void *codegen_ss_charged[EXIT_CHARGED_SS];

#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
codegen_link_slot_t codegen_link_slots[CODEGEN_LINK_ROWS][CODEGEN_LINK_SLOTS];
#    endif
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
static void *codegen_link_rout;
/*The set lookup's entry, for the JIT map*/
static void *codegen_link_set_rout;
/*The block epilogue that returns X0 as it is*/
static void *codegen_link_miss_rout;
/*Exits emitted so far for the block being compiled; each gets its own slot*/
static int link_site;
/*Own and spill sites of the block being compiled*/
static int link_sites_own;
/*Most own and spill sites one block gets*/
#        define LINK_SITES_MAX 8
/*Spill slots: owner block, next slot of that block, first slot of each block, and the free list.*/
static uint32_t link_spill_owner[CODEGEN_LINK_SPILL];
static uint32_t link_spill_next[CODEGEN_LINK_SPILL];
static uint32_t link_spill_head[BLOCK_SIZE];
static uint32_t link_spill_free[CODEGEN_LINK_SPILL];
static int      link_spill_free_nr = -1;

/*Direct exits: a linked exit branches to a link area at the end of its block.*/
#        define LINK_AREA_BYTES 352
static void *codegen_link_tail;
/*Each slot's exit branch and link area, NULL for none.*/
static uint32_t *link_site_jmp[CODEGEN_LINK_SITES];
static uint8_t  *link_site_area[CODEGEN_LINK_SITES];
/*The record each area was written for, its rewrites in this time window, and the window.*/
static uint32_t link_site_rec[CODEGEN_LINK_SITES];
#        ifdef USE_DYNAREC_STATS
/*LINK_RF_* hashes of that record, for the counters.*/
static uint16_t link_site_recf[CODEGEN_LINK_SITES][LINK_RF_COUNT];
#        endif
static uint8_t  link_site_relinks[CODEGEN_LINK_SITES];
static uint8_t  link_site_relink_win[CODEGEN_LINK_SITES];
#        define LINK_RELINK_MAX       32
#        define LINK_RELINK_WIN_SHIFT 30 /*a window is 2^30 guest TSC ticks*/
/*mem_map_gen when the last block was entered by the loop*/
uint32_t codegen_link_map_seen;
/*List of the sites linked to each target block, as site + 1.*/
static uint32_t link_direct_head[BLOCK_SIZE];
static uint32_t link_site_next[CODEGEN_LINK_SITES];
static uint32_t link_site_prev[CODEGEN_LINK_SITES];
static uint32_t link_site_target[CODEGEN_LINK_SITES]; /*target block + 1, 0 = not linked*/
/*Sites of the block being compiled that need a link area.*/
static int link_areas_pending[LINK_SITES_MAX];
/*Sites waiting for their target's run count to end.*/
#        define LINK_DIRECT_WAIT 4096
static uint32_t link_direct_wait[LINK_DIRECT_WAIT];
static uint32_t link_direct_wait_rd;
static uint32_t link_direct_wait_wr;
/*1 while the site is in link_direct_wait.*/
static uint8_t link_site_queued[CODEGEN_LINK_SITES];
int            codegen_link_direct_waiting;
/*Nonzero while the CPU thread holds JIT write access for a compile*/
int codegen_jit_writing;
/*Tail for return sites, which also stores oldcs and oldcpl.*/
static void *codegen_link_tail_ret;
/*Return sites: exits a guest return may enter from any block.*/
static uint8_t link_site_ret[CODEGEN_LINK_SITES];
static int     link_exit_ret;
/*Shadow frames on the host stack below the C loop's block frame*/
uint32_t codegen_ss_depth;
/*Shadow return frame: guest return pc, host return address and block temporaries. A multiple of 16.*/
#        define SS_FRAME_BYTES 64
#        define SS_DEPTH_MAX   32
#        define SS_EMIT_BYTES  192 /*room for ss_call_emit or ss_ret_emit with counters*/
static void ss_unwind_emit(codeblock_t *block);
/*The routine's branch to the set lookup, and where that comes back to*/
static uint32_t *link_set_branch;
static uint8_t  *link_set_return;
#    endif

host_reg_def_t codegen_host_reg_list[CODEGEN_HOST_REGS] = {
    { REG_X19, 0},
    { REG_X20, 0},
    { REG_X21, 0},
    { REG_X22, 0},
    { REG_X23, 0},
    { REG_X24, 0},
    { REG_X25, 0},
    { REG_X26, 0},
    { REG_X27, 0},
    { REG_X28, 0}
};

host_reg_def_t codegen_host_fp_reg_list[CODEGEN_HOST_FP_REGS] = {
    { REG_V8,  0},
    { REG_V9,  0},
    { REG_V10, 0},
    { REG_V11, 0},
    { REG_V12, 0},
    { REG_V13, 0},
    { REG_V14, 0},
    { REG_V15, 0}
};

/*A misaligned load that stays inside its page and has a read lookup: what
  readmemwl(), readmemll() and readmemql() do on their in-page branch, the
  timing_misaligned charge under the same Cyrix alignment rule and the load
  through the lookup. A page crossing or a missing lookup branches to the C
  path through to_c[0] and to_c[1].
  In - W0 = address, X1 = readlookup2[] entry*/
static void
build_load_misaligned(codeblock_t *block, int size, int is_float, uint32_t **to_c)
{
    uint32_t *skip   = NULL;
    uint32_t *charge = NULL;

    /*The last byte is in the next page when bit 12 differs*/
    host_arm64_ADD_IMM(block, REG_W2, REG_W0, size - 1);
    host_arm64_EOR_REG(block, REG_W2, REG_W2, REG_W0, 0);
    to_c[0] = host_arm64_TBNZ_SHORT_(block, REG_W2, 12);
    host_arm64_CMPX_IMM(block, REG_X1, -1);
    to_c[1] = host_arm64_BEQ_SHORT_(block);

    /*readmem*l() clears high_page on every call; checkio()'s I/O map read
      through readmemw_n() does not and would see a stale one*/
    host_arm64_MOVX_IMM(block, REG_X2, (uint64_t) &high_page);
    host_arm64_STRB_IMM(block, REG_WZR, REG_X2, 0);

    if (size != 8) {
        host_arm64_MOVX_IMM(block, REG_X2, (uint64_t) &cpu_cyrix_alignment);
        host_arm64_LDR_IMM_W(block, REG_W2, REG_X2, 0);
        charge = host_arm64_CBZ_SHORT_(block, REG_W2);
        host_arm64_AND_IMM(block, REG_W2, REG_W0, 7);
        if (size == 2) {
            host_arm64_CMP_IMM(block, REG_W2, 7);
            skip = host_arm64_BNE_SHORT_(block);
        } else {
            host_arm64_CMP_IMM(block, REG_W2, 4);
            skip = host_arm64_BLE_SHORT_(block);
        }
        host_arm64_short_branch_set_offset(charge, &block_write_data[block_pos]);
    }
    host_arm64_MOVX_IMM(block, REG_X2, (uint64_t) &timing_misaligned);
    host_arm64_LDR_IMM_W(block, REG_W2, REG_X2, 0);
    codegen_direct_read_32(block, REG_W3, &cpu_state._cycles);
    host_arm64_SUB_REG(block, REG_W3, REG_W3, REG_W2, 0);
    codegen_direct_write_32(block, &cpu_state._cycles, REG_W3);
    if (skip)
        host_arm64_short_branch_set_offset(skip, &block_write_data[block_pos]);

    if (size == 2)
        host_arm64_LDRH_REG(block, REG_W0, REG_W1, REG_W0);
    else if (size == 4 && !is_float)
        host_arm64_LDR_REG(block, REG_W0, REG_W1, REG_W0);
    else if (size == 4 && is_float)
        host_arm64_LDR_REG_F32(block, REG_V_TEMP, REG_W1, REG_W0);
    else
        host_arm64_LDR_REG_F64(block, REG_V_TEMP, REG_W1, REG_W0);
    host_arm64_MOVZ_IMM(block, REG_W1, 0);
    host_arm64_RET(block, REG_X30);
}

/*ea_rule: take the direct load whenever the address is aligned or at most
  0xffc into its page, as the interpreter's geteaw()/geteal() do (eal_r up
  to 0xffc, then the memory macro's test); readmemwl and readmemll charge
  timing_misaligned only on the slow path.*/
static void
build_load_routine(codeblock_t *block, int size, int is_float, int ea_rule)
{
    uint32_t *branch_offset;
    uint32_t *misaligned_offset = NULL;
    uint32_t *aligned_offset;
    uint32_t *to_c[2];
    int       has_misaligned = !ea_rule && (size != 1);

    /*In - W0 = address
      Out - W0 = data, W1 = abrt*/
    /*MOV W1, W0, LSR #12
      MOV X2, #readlookup2
      LDR X1, [X2, X1, LSL #3]
      CMP X1, #-1
      BEQ +
      LDRB W0, [X1, X0]
      MOV W1, #0
      RET
    * STP X29, X30, [SP, #-16]
      BL readmembl
      LDRB R1, cpu_state.abrt
      LDP X29, X30, [SP, #-16]
      RET
    */
    /*With every MOVX_IMM at four and the C call through MOVX_IMM + BLR, at
      most 55 instructions with the misaligned path, 28 with ea_rule and 21
      for a byte: one chunk, so the short branches reach*/
    codegen_alloc(block, has_misaligned ? 220 : (ea_rule ? 112 : 84));
    host_arm64_MOV_REG_LSR(block, REG_W1, REG_W0, 12);
    host_arm64_MOVX_IMM(block, REG_X2, (uint64_t) readlookup2);
    host_arm64_LDRX_REG_LSL3(block, REG_X1, REG_X2, REG_X1);
    if (ea_rule) {
        host_arm64_TST_IMM(block, REG_W0, size - 1);
        aligned_offset = host_arm64_BEQ_(block);
        host_arm64_AND_IMM(block, REG_W2, REG_W0, 0xfff);
        host_arm64_CMP_IMM(block, REG_W2, 0xffc);
        misaligned_offset = host_arm64_BHI_(block);
        host_arm64_branch_set_offset(aligned_offset, &block_write_data[block_pos]);
    } else if (size != 1) {
        host_arm64_TST_IMM(block, REG_W0, size - 1);
        misaligned_offset = host_arm64_BNE_(block);
    }
    host_arm64_CMPX_IMM(block, REG_X1, -1);
    branch_offset = host_arm64_BEQ_(block);
    if (size == 1 && !is_float)
        host_arm64_LDRB_REG(block, REG_W0, REG_W1, REG_W0);
    else if (size == 2 && !is_float)
        host_arm64_LDRH_REG(block, REG_W0, REG_W1, REG_W0);
    else if (size == 4 && !is_float)
        host_arm64_LDR_REG(block, REG_W0, REG_W1, REG_W0);
    else if (size == 4 && is_float)
        host_arm64_LDR_REG_F32(block, REG_V_TEMP, REG_W1, REG_W0);
    else if (size == 8)
        host_arm64_LDR_REG_F64(block, REG_V_TEMP, REG_W1, REG_W0);
    host_arm64_MOVZ_IMM(block, REG_W1, 0);
    host_arm64_RET(block, REG_X30);

    if (has_misaligned) {
        host_arm64_branch_set_offset(misaligned_offset, &block_write_data[block_pos]);
        build_load_misaligned(block, size, is_float, to_c);
        host_arm64_short_branch_set_offset(to_c[0], &block_write_data[block_pos]);
        host_arm64_short_branch_set_offset(to_c[1], &block_write_data[block_pos]);
    }
    host_arm64_branch_set_offset(branch_offset, &block_write_data[block_pos]);
    if (ea_rule)
        host_arm64_branch_set_offset(misaligned_offset, &block_write_data[block_pos]);
    host_arm64_STP_PREIDX_X(block, REG_X29, REG_X30, REG_XSP, -16);
    if (size == 1)
        host_arm64_call(block, (void *) readmembl);
    else if (size == 2)
        host_arm64_call(block, ea_rule ? (void *) readmemwl_eam : (void *) readmemwl);
    else if (size == 4)
        host_arm64_call(block, ea_rule ? (void *) readmemll_eam : (void *) readmemll);
    else if (size == 8)
        host_arm64_call(block, (void *) readmemql);
    else
        fatal("build_load_routine - unknown size %i\n", size);
    codegen_direct_read_8(block, REG_W1, &cpu_state.abrt);
    if (size == 4 && is_float)
        host_arm64_FMOV_S_W(block, REG_V_TEMP, REG_W0);
    else if (size == 8)
        host_arm64_FMOV_D_Q(block, REG_V_TEMP, REG_X0);
    host_arm64_LDP_POSTIDX_X(block, REG_X29, REG_X30, REG_XSP, 16);
    host_arm64_RET(block, REG_X30);
}

#    if !defined(USE_GDBSTUB)
static void
build_store_logical_addr(codeblock_t *block)
{
    host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) &mem_logical_addr);
    host_arm64_STR_IMM_W(block, REG_W0, REG_X6, 0);
    host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) &high_page);
    host_arm64_STRB_IMM(block, REG_WZR, REG_X6, 0);
}

/*The store when it changes no mask: X5 = page->mem. readmem*l() and
  writemem*l() clear high_page on every call, and some of its readers do not
  set it first.*/
static void
build_store_fast_data(codeblock_t *block, int size)
{
    host_arm64_MOVX_IMM(block, REG_X7, (uint64_t) &high_page);
    host_arm64_STRB_IMM(block, REG_WZR, REG_X7, 0);
    host_arm64_AND_IMM(block, REG_W6, REG_W0, 0xfff);
    if (size == 1)
        host_arm64_STRB_REG(block, REG_W1, REG_X5, REG_X6);
    else if (size == 2)
        host_arm64_STRH_REG(block, REG_W1, REG_X5, REG_X6);
    else
        host_arm64_STR_REG(block, REG_W1, REG_X5, REG_X6);
    host_arm64_MOVZ_IMM(block, REG_X1, 0);
    host_arm64_RET(block, REG_X30);
}

_Static_assert(offsetof(page_t, store_full_mask) == offsetof(page_t, mem) + 8,
               "page_t mem and store_full_mask are loaded as a pair");

/*An aligned byte, word or dword store to a RAM page whose writes are tracked
  (page_lookup): what writemem*l() and mem_write_ram*_page() do, without the
  two calls. The store never reaches the next 64-byte chunk, so only one dirty
  bit and one byte-mask word change. writemem*l()'s addr64 and addr64a[] are
  left alone: every user fills them before reading them. Anything else returns
  through to_c[] to the C path.
  In - W0 = address, W1 = data. Returns the number of to_c[] branches.*/
static int
build_store_tracked(codeblock_t *block, int size, uint32_t **to_c)
{
    uint32_t *done[3];
    uint32_t *not_full;
    uint32_t *marked[2];
    uint32_t *fast_skip[4];
    uint32_t *full_skip;
    uint32_t *add_evict;
    int       nr_to_c   = 0;
    int       byte_mask = (1 << size) - 1;
    void     *write_fn;
    int       write_offset;

    if (size == 1) {
        write_fn     = (void *) mem_write_ramb_page;
        write_offset = offsetof(page_t, write_b);
    } else if (size == 2) {
        write_fn     = (void *) mem_write_ramw_page;
        write_offset = offsetof(page_t, write_w);
    } else {
        write_fn     = (void *) mem_write_raml_page;
        write_offset = offsetof(page_t, write_l);
    }

    /*X4 = page, from W2 = page number (build_store_routine()). No test of
      cpu_dr_armed: arming a breakpoint flushes page_lookup
      (cpu_dr7_update()), and no entry is added while one is armed, so a page
      found here means none is.*/
    host_arm64_MOVX_IMM(block, REG_X3, (uint64_t) page_lookup);
    host_arm64_LDRX_REG_LSL3(block, REG_X4, REG_X3, REG_X2);
    to_c[nr_to_c++] = host_arm64_CBZ_(block, REG_X4);

    /*A chunk in store_full_mask holds no code and all its bytes are dirty, so
      the marking below would change nothing: only the data is stored. One in
      store_fast_mask only holds no code and is dirty: the same when the
      store's own bytes are dirty. A bit is only set on a RAM page with the
      RAM write handlers, and cleared before either changes
      (mem_set_page_byte_masks()), so neither needs testing here. Compiled
      code never runs while codegen_in_recompile is set. mem_logical_addr is
      only read by the RAM handlers' lookup adds, whose callers set it first.
      X5 = page->mem, W6 = 64-byte chunk*/
    host_arm64_LDP_IMM_X(block, REG_X5, REG_X8, REG_X4, offsetof(page_t, mem));
    host_arm64_UBFX(block, REG_W6, REG_W0, 6, 6);
    host_arm64_LSRX(block, REG_X12, REG_X8, REG_X6);
    not_full = host_arm64_TBZ(block, REG_X12, 0);
    build_store_fast_data(block, size);

    host_arm64_branch_set_offset(not_full, &block_write_data[block_pos]);
    host_arm64_LDR_IMM_X(block, REG_X8, REG_X4, offsetof(page_t, store_fast_mask));
    host_arm64_LSRX(block, REG_X12, REG_X8, REG_X6);
    marked[0] = host_arm64_TBZ(block, REG_X12, 0);
    host_arm64_LDR_IMM_X(block, REG_X11, REG_X4, offsetof(page_t, byte_dirty_mask));
    host_arm64_LDRX_REG_LSL3(block, REG_X12, REG_X11, REG_X6);
    host_arm64_MOVZ_IMM(block, REG_X10, byte_mask);
    host_arm64_LSLX(block, REG_X10, REG_X10, REG_X0);
    host_arm64_ORRX_REG(block, REG_X8, REG_X12, REG_X10, 0);
    host_arm64_CMPX_REG(block, REG_X8, REG_X12);
    marked[1] = host_arm64_BNE_(block);
    build_store_fast_data(block, size);

    for (int c = 0; c < 2; c++)
        host_arm64_branch_set_offset(marked[c], &block_write_data[block_pos]);
    host_arm64_LDR_IMM_X(block, REG_X5, REG_X4, write_offset);
    host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) write_fn);
    host_arm64_CMPX_REG(block, REG_X5, REG_X6);
    to_c[nr_to_c++] = host_arm64_BNE_(block);

    /*X5 = page->mem*/
    host_arm64_LDR_IMM_X(block, REG_X5, REG_X4, offsetof(page_t, mem));
    host_arm64_CMPX_IMM(block, REG_X5, 0);
    to_c[nr_to_c++] = host_arm64_BEQ_(block);
    host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) page_ff);
    host_arm64_CMPX_REG(block, REG_X5, REG_X6);
    to_c[nr_to_c++] = host_arm64_BEQ_(block);
    host_arm64_MOVX_IMM(block, REG_X3, (uint64_t) &codegen_in_recompile);
    host_arm64_LDR_IMM_W(block, REG_W3, REG_X3, 0);
    host_arm64_CMP_IMM(block, REG_W3, 0);
    to_c[nr_to_c++] = host_arm64_BNE_(block);
    build_store_logical_addr(block);

    /*Unchanged data: no store and no dirty bits. The C functions take the
      data as uint8_t or uint16_t, so only its low bits count.*/
    host_arm64_AND_IMM(block, REG_W6, REG_W0, 0xfff);
    if (size == 1) {
        host_arm64_AND_IMM(block, REG_W1, REG_W1, 0xff);
        host_arm64_LDRB_REG(block, REG_W7, REG_X5, REG_X6);
    } else if (size == 2) {
        host_arm64_AND_IMM(block, REG_W1, REG_W1, 0xffff);
        host_arm64_LDRH_REG(block, REG_W7, REG_X5, REG_X6);
    } else
        host_arm64_LDR_REG(block, REG_W7, REG_X5, REG_X6);
    host_arm64_CMP_REG(block, REG_W7, REG_W1);
    done[0] = host_arm64_BEQ_(block);
    if (size == 1)
        host_arm64_STRB_REG(block, REG_W1, REG_X5, REG_X6);
    else if (size == 2)
        host_arm64_STRH_REG(block, REG_W1, REG_X5, REG_X6);
    else
        host_arm64_STR_REG(block, REG_W1, REG_X5, REG_X6);

    /*W6 = 64-byte chunk, X7 = its dirty_mask bit*/
    host_arm64_UBFX(block, REG_W6, REG_W0, 6, 6);
    host_arm64_MOVZ_IMM(block, REG_X7, 1);
    host_arm64_LSLX(block, REG_X7, REG_X7, REG_X6);
    host_arm64_LDR_IMM_X(block, REG_X8, REG_X4, offsetof(page_t, dirty_mask));
    host_arm64_ORRX_REG(block, REG_X8, REG_X8, REG_X7, 0);
    host_arm64_STR_IMM_Q(block, REG_X8, REG_X4, offsetof(page_t, dirty_mask));

    /*W9 = byte in chunk, X10 = byte_mask, W13 = chunk word offset*/
    host_arm64_AND_IMM(block, REG_W9, REG_W0, 63);
    host_arm64_MOVZ_IMM(block, REG_X10, byte_mask);
    host_arm64_LSLX(block, REG_X10, REG_X10, REG_X9);
    host_arm64_MOV_REG(block, REG_W13, REG_W6, 3);
    host_arm64_LDR_IMM_X(block, REG_X11, REG_X4, offsetof(page_t, byte_dirty_mask));
    host_arm64_ADDX_REG_UXTW(block, REG_X11, REG_X11, REG_W13);
    host_arm64_LDR_IMM_X(block, REG_X12, REG_X11, 0);
    host_arm64_ORRX_REG(block, REG_X12, REG_X12, REG_X10, 0);
    host_arm64_STR_IMM_Q(block, REG_X12, REG_X11, 0);

    /*The chunk's dirty bit is set now: one with no code of either kind, of a
      page with its own byte masks, goes into store_fast_mask*/
    host_arm64_LDR_IMM_X(block, REG_X8, REG_X4, offsetof(page_t, store_fast_mask));
    host_arm64_LSRX(block, REG_X3, REG_X8, REG_X6);
    host_arm64_TST_IMM(block, REG_W3, 1);
    fast_skip[0] = host_arm64_BNE_(block);
    host_arm64_LDRB_IMM_W(block, REG_W3, REG_X4, offsetof(page_t, byte_masks_own));
    host_arm64_CMP_IMM(block, REG_W3, 0);
    fast_skip[1] = host_arm64_BEQ_(block);
    host_arm64_LDR_IMM_X(block, REG_X3, REG_X4, offsetof(page_t, code_present_mask));
    host_arm64_LSRX(block, REG_X3, REG_X3, REG_X6);
    host_arm64_TST_IMM(block, REG_W3, 1);
    fast_skip[2] = host_arm64_BNE_(block);
    host_arm64_LDR_IMM_X(block, REG_X3, REG_X4, offsetof(page_t, byte_code_present_mask));
    host_arm64_LDR_REG_X(block, REG_X3, REG_X3, REG_X13);
    host_arm64_CMPX_IMM(block, REG_X3, 0);
    fast_skip[3] = host_arm64_BNE_(block);
    host_arm64_ORRX_REG(block, REG_X8, REG_X8, REG_X7, 0);
    host_arm64_STR_IMM_Q(block, REG_X8, REG_X4, offsetof(page_t, store_fast_mask));

    /*A chunk in store_fast_mask whose bytes are now all dirty (X12) goes into
      store_full_mask*/
    host_arm64_branch_set_offset(fast_skip[0], &block_write_data[block_pos]);
    host_arm64_CMNX_IMM(block, REG_X12, 1);
    full_skip = host_arm64_BNE_(block);
    host_arm64_LDR_IMM_X(block, REG_X8, REG_X4, offsetof(page_t, store_full_mask));
    host_arm64_ORRX_REG(block, REG_X8, REG_X8, REG_X7, 0);
    host_arm64_STR_IMM_Q(block, REG_X8, REG_X4, offsetof(page_t, store_full_mask));
    host_arm64_branch_set_offset(full_skip, &block_write_data[block_pos]);
    for (int c = 1; c < 4; c++)
        host_arm64_branch_set_offset(fast_skip[c], &block_write_data[block_pos]);

    /*A page not yet on the evict list goes on it when the store hits code*/
    host_arm64_LDR_IMM_W(block, REG_W12, REG_X4, offsetof(page_t, evict_prev));
    host_arm64_CMN_IMM(block, REG_W12, 1);
    done[1] = host_arm64_BNE_(block);
    host_arm64_LDR_IMM_X(block, REG_X12, REG_X4, offsetof(page_t, code_present_mask));
    host_arm64_LSRX(block, REG_X12, REG_X12, REG_X6);
    host_arm64_TST_IMM(block, REG_W12, 1);
    add_evict = host_arm64_BNE_(block);
    host_arm64_LDR_IMM_X(block, REG_X12, REG_X4, offsetof(page_t, byte_code_present_mask));
    host_arm64_LDR_REG_X(block, REG_X12, REG_X12, REG_X13);
    host_arm64_LSRX(block, REG_X12, REG_X12, REG_X9);
    host_arm64_TST_IMM(block, REG_W12, byte_mask);
    done[2] = host_arm64_BEQ_(block);
    host_arm64_branch_set_offset(add_evict, &block_write_data[block_pos]);
    host_arm64_STP_PREIDX_X(block, REG_X29, REG_X30, REG_XSP, -16);
    host_arm64_MOVX_REG(block, REG_X0, REG_X4, 0);
    host_arm64_call(block, (void *) page_add_to_evict_list);
    host_arm64_LDP_POSTIDX_X(block, REG_X29, REG_X30, REG_XSP, 16);

    for (int c = 0; c < 3; c++)
        host_arm64_branch_set_offset(done[c], &block_write_data[block_pos]);
    host_arm64_MOVZ_IMM(block, REG_X1, 0);
    host_arm64_RET(block, REG_X30);

    return nr_to_c;
}
#    endif

/*A misaligned store that stays inside its page and has a write lookup: what
  writememwl(), writememll() and writememql() do on their in-page branch,
  high_page cleared, the timing_misaligned charge under the same Cyrix
  alignment rule and the store through the lookup. The C functions store
  through a valid write lookup on this branch before any page_lookup test
  (a ring-3 held carry can have both), so nothing is marked dirty. A page
  crossing or a missing lookup branches back to the C path at c_path.
  In - W0 = address, X1 or V_TEMP = data, X3 = writelookup2[] entry*/
static void
build_store_misaligned(codeblock_t *block, int size, int is_float, uint32_t *misaligned_offset, void *c_path)
{
    uint32_t *skip   = NULL;
    uint32_t *charge = NULL;

    /*At most 32 instructions with every MOVX_IMM at four: one chunk, so the
      short branches reach*/
    codegen_alloc(block, 136);
    host_arm64_branch_set_offset(misaligned_offset, &block_write_data[block_pos]);

    /*The last byte is in the next page when bit 12 differs*/
    host_arm64_ADD_IMM(block, REG_W2, REG_W0, size - 1);
    host_arm64_EOR_REG(block, REG_W2, REG_W2, REG_W0, 0);
    host_arm64_branch_set_offset(host_arm64_TBNZ(block, REG_W2, 12), c_path);
    host_arm64_CMPX_IMM(block, REG_X3, -1);
    host_arm64_branch_set_offset(host_arm64_BEQ_(block), c_path);

    host_arm64_MOVX_IMM(block, REG_X2, (uint64_t) &high_page);
    host_arm64_STRB_IMM(block, REG_WZR, REG_X2, 0);

    if (size != 8) {
        host_arm64_MOVX_IMM(block, REG_X2, (uint64_t) &cpu_cyrix_alignment);
        host_arm64_LDR_IMM_W(block, REG_W2, REG_X2, 0);
        charge = host_arm64_CBZ_SHORT_(block, REG_W2);
        host_arm64_AND_IMM(block, REG_W2, REG_W0, 7);
        if (size == 2) {
            host_arm64_CMP_IMM(block, REG_W2, 7);
            skip = host_arm64_BNE_SHORT_(block);
        } else {
            host_arm64_CMP_IMM(block, REG_W2, 4);
            skip = host_arm64_BLE_SHORT_(block);
        }
        host_arm64_short_branch_set_offset(charge, &block_write_data[block_pos]);
    }
    host_arm64_MOVX_IMM(block, REG_X2, (uint64_t) &timing_misaligned);
    host_arm64_LDR_IMM_W(block, REG_W2, REG_X2, 0);
    codegen_direct_read_32(block, REG_W4, &cpu_state._cycles);
    host_arm64_SUB_REG(block, REG_W4, REG_W4, REG_W2, 0);
    codegen_direct_write_32(block, &cpu_state._cycles, REG_W4);
    if (skip)
        host_arm64_short_branch_set_offset(skip, &block_write_data[block_pos]);

    if (size == 2)
        host_arm64_STRH_REG(block, REG_X1, REG_X3, REG_X0);
    else if (size == 4 && !is_float)
        host_arm64_STR_REG(block, REG_X1, REG_X3, REG_X0);
    else if (size == 4 && is_float)
        host_arm64_STR_REG_F32(block, REG_V_TEMP, REG_X3, REG_X0);
    else
        host_arm64_STR_REG_F64(block, REG_V_TEMP, REG_X3, REG_X0);
    host_arm64_MOVZ_IMM(block, REG_X1, 0);
    host_arm64_RET(block, REG_X30);
}

static void
build_store_routine(codeblock_t *block, int size, int is_float)
{
    uint32_t *branch_offset;
    uint32_t *misaligned_offset = NULL;
    void     *c_path;

    /*In - R0 = address, R1 = data
      Out - R1 = abrt*/
    /*MOV W2, W0, LSR #12
      MOV X3, #writelookup2
      LDR X3, [X3, X2, LSL #3]
      CMP X3, #-1
      BEQ +
      STRB W1, [X3, X0]
      MOV W1, #0
      RET
    * STP X29, X30, [SP, #-16]
      BL writemembl
      LDRB R1, cpu_state.abrt
      LDP X29, X30, [SP, #-16]
      RET
    */
    codegen_alloc(block, 80);
    host_arm64_MOV_REG_LSR(block, REG_W2, REG_W0, 12);
    host_arm64_MOVX_IMM(block, REG_X3, (uint64_t) writelookup2);
    host_arm64_LDRX_REG_LSL3(block, REG_X3, REG_X3, REG_X2);
    if (size != 1) {
        host_arm64_TST_IMM(block, REG_W0, size - 1);
        misaligned_offset = host_arm64_BNE_(block);
    }
    host_arm64_CMPX_IMM(block, REG_X3, -1);
    branch_offset = host_arm64_BEQ_(block);
    if (size == 1 && !is_float)
        host_arm64_STRB_REG(block, REG_X1, REG_X3, REG_X0);
    else if (size == 2 && !is_float)
        host_arm64_STRH_REG(block, REG_X1, REG_X3, REG_X0);
    else if (size == 4 && !is_float)
        host_arm64_STR_REG(block, REG_X1, REG_X3, REG_X0);
    else if (size == 4 && is_float)
        host_arm64_STR_REG_F32(block, REG_V_TEMP, REG_X3, REG_X0);
    else if (size == 8)
        host_arm64_STR_REG_F64(block, REG_V_TEMP, REG_X3, REG_X0);
    host_arm64_MOVZ_IMM(block, REG_X1, 0);
    host_arm64_RET(block, REG_X30);

    host_arm64_branch_set_offset(branch_offset, &block_write_data[block_pos]);
#    if !defined(USE_GDBSTUB)
    if (size <= 4 && !is_float) {
        uint32_t *to_c[6];
        int       nr_to_c = build_store_tracked(block, size, to_c);

        for (int c = 0; c < nr_to_c; c++)
            host_arm64_branch_set_offset(to_c[c], &block_write_data[block_pos]);
    }
#    endif
    c_path = &block_write_data[block_pos];
    host_arm64_STP_PREIDX_X(block, REG_X29, REG_X30, REG_XSP, -16);
    if (size == 4 && is_float)
        host_arm64_FMOV_W_S(block, REG_W1, REG_V_TEMP);
    else if (size == 8)
        host_arm64_FMOV_Q_D(block, REG_X1, REG_V_TEMP);
    if (size == 1)
        host_arm64_call(block, (void *) writemembl);
    else if (size == 2)
        host_arm64_call(block, (void *) writememwl);
    else if (size == 4)
        host_arm64_call(block, (void *) writememll);
    else if (size == 8)
        host_arm64_call(block, (void *) writememql);
    else
        fatal("build_store_routine - unknown size %i\n", size);
    codegen_direct_read_8(block, REG_W1, &cpu_state.abrt);
    host_arm64_LDP_POSTIDX_X(block, REG_X29, REG_X30, REG_XSP, 16);
    host_arm64_RET(block, REG_X30);

    if (size != 1)
        build_store_misaligned(block, size, is_float, misaligned_offset, c_path);
}

static void
build_loadstore_routines(codeblock_t *block)
{
    codegen_mem_load_byte = &block_write_data[block_pos];
    build_load_routine(block, 1, 0, 0);
    codegen_mem_load_word = &block_write_data[block_pos];
    build_load_routine(block, 2, 0, 0);
    codegen_mem_load_long = &block_write_data[block_pos];
    build_load_routine(block, 4, 0, 0);
    codegen_mem_load_quad = &block_write_data[block_pos];
    build_load_routine(block, 8, 0, 0);
    codegen_mem_load_single = &block_write_data[block_pos];
    build_load_routine(block, 4, 1, 0);
    codegen_mem_load_double = &block_write_data[block_pos];
    build_load_routine(block, 8, 1, 0);
    codegen_mem_load_word_ea = &block_write_data[block_pos];
    build_load_routine(block, 2, 0, 1);
    codegen_mem_load_long_ea = &block_write_data[block_pos];
    build_load_routine(block, 4, 0, 1);

    codegen_mem_store_byte = &block_write_data[block_pos];
    build_store_routine(block, 1, 0);
    codegen_mem_store_word = &block_write_data[block_pos];
    build_store_routine(block, 2, 0);
    codegen_mem_store_long = &block_write_data[block_pos];
    build_store_routine(block, 4, 0);
    codegen_mem_store_quad = &block_write_data[block_pos];
    build_store_routine(block, 8, 0);
    codegen_mem_store_single = &block_write_data[block_pos];
    build_store_routine(block, 4, 1);
    codegen_mem_store_double = &block_write_data[block_pos];
    build_store_routine(block, 8, 1);
}

static void
build_fp_round_routine(codeblock_t *block, int is_quad)
{
    uint64_t *jump_table;

    codegen_alloc(block, 80);
    host_arm64_LDR_IMM_W(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.new_fp_control - (uintptr_t) &cpu_state);
    host_arm64_ADR(block, REG_TEMP2, 12);
    host_arm64_LDR_REG_X(block, REG_TEMP2, REG_TEMP2, REG_TEMP);
    host_arm64_BR(block, REG_TEMP2);

    jump_table = (uint64_t *) &block_write_data[block_pos];
    block_pos += 4 * 8;

    jump_table[X87_ROUNDING_NEAREST] = (uint64_t) (uintptr_t) &block_write_data[block_pos]; // tie even
    if (is_quad)
        host_arm64_FCVTNS_X_D(block, REG_TEMP, REG_V_TEMP);
    else
        host_arm64_FCVTNS_W_D(block, REG_TEMP, REG_V_TEMP);
    host_arm64_RET(block, REG_X30);

    jump_table[X87_ROUNDING_UP] = (uint64_t) (uintptr_t) &block_write_data[block_pos]; // pos inf
    if (is_quad)
        host_arm64_FCVTPS_X_D(block, REG_TEMP, REG_V_TEMP);
    else
        host_arm64_FCVTPS_W_D(block, REG_TEMP, REG_V_TEMP);
    host_arm64_RET(block, REG_X30);

    jump_table[X87_ROUNDING_DOWN] = (uint64_t) (uintptr_t) &block_write_data[block_pos]; // neg inf
    if (is_quad)
        host_arm64_FCVTMS_X_D(block, REG_TEMP, REG_V_TEMP);
    else
        host_arm64_FCVTMS_W_D(block, REG_TEMP, REG_V_TEMP);
    host_arm64_RET(block, REG_X30);

    jump_table[X87_ROUNDING_CHOP] = (uint64_t) (uintptr_t) &block_write_data[block_pos]; // zero
    if (is_quad)
        host_arm64_FCVTZS_X_D(block, REG_TEMP, REG_V_TEMP);
    else
        host_arm64_FCVTZS_W_D(block, REG_TEMP, REG_V_TEMP);
    host_arm64_RET(block, REG_X30);
}

#    define REP_SEG     REG_X9
#    define REP_CNT     REG_W10
#    define REP_SRC     REG_W11
#    define REP_VAL     REG_X11
#    define REP_DST     REG_W12
#    define REP_CYCLES  REG_W13
#    define REP_END     REG_W14
#    define REP_STEP    REG_W15
#    define REP_ELEMCYC REG_W17
#    define REP_SLOW    REG_W8
#    define REP_RL      REG_X3
#    define REP_WL      REG_X4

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
        host_arm64_branch_set_offset(list[c], dest);
}

static void
rep_load_regs(codeblock_t *block, int is_stos, int a32)
{
    if (a32) {
        host_arm64_LDR_IMM_W(block, REP_CNT, REG_CPUSTATE, rep_state_offset(&ECX));
        if (!is_stos)
            host_arm64_LDR_IMM_W(block, REP_SRC, REG_CPUSTATE, rep_state_offset(&ESI));
        host_arm64_LDR_IMM_W(block, REP_DST, REG_CPUSTATE, rep_state_offset(&EDI));
    } else {
        host_arm64_LDRH_IMM(block, REP_CNT, REG_CPUSTATE, rep_state_offset(&CX));
        if (!is_stos)
            host_arm64_LDRH_IMM(block, REP_SRC, REG_CPUSTATE, rep_state_offset(&SI));
        host_arm64_LDRH_IMM(block, REP_DST, REG_CPUSTATE, rep_state_offset(&DI));
    }
    host_arm64_LDR_IMM_W(block, REP_CYCLES, REG_CPUSTATE, rep_state_offset(&cpu_state._cycles));
}

static void
rep_writeback(codeblock_t *block, int is_stos, int a32)
{
    if (a32) {
        host_arm64_STR_IMM_W(block, REP_CNT, REG_CPUSTATE, rep_state_offset(&ECX));
        if (!is_stos)
            host_arm64_STR_IMM_W(block, REP_SRC, REG_CPUSTATE, rep_state_offset(&ESI));
        host_arm64_STR_IMM_W(block, REP_DST, REG_CPUSTATE, rep_state_offset(&EDI));
    } else {
        host_arm64_STRH_IMM(block, REP_CNT, REG_CPUSTATE, rep_state_offset(&CX));
        if (!is_stos)
            host_arm64_STRH_IMM(block, REP_SRC, REG_CPUSTATE, rep_state_offset(&SI));
        host_arm64_STRH_IMM(block, REP_DST, REG_CPUSTATE, rep_state_offset(&DI));
    }
    host_arm64_STR_IMM_W(block, REP_CYCLES, REG_CPUSTATE, rep_state_offset(&cpu_state._cycles));
}

/*Sets the slow flag if the segment at base_reg + offset would fail the
  interpreter's null selector or not-present check, and for the segment written
  its writability check (SEG_NOT_WRITABLE: writable bit clear, or a code segment
  in protected mode), using W2 = (msw & 1) && !(eflags & VM)*/
static void
rep_seg_check(codeblock_t *block, int base_reg, int offset, int write)
{
    host_arm64_LDR_IMM_W(block, REG_W5, base_reg, offset + offsetof(x86seg, base));
    host_arm64_CMN_IMM(block, REG_W5, 1);
    host_arm64_CSET_NE(block, REG_W6);
    host_arm64_EOR_IMM(block, REG_W6, REG_W6, 1);
    host_arm64_ORR_REG(block, REP_SLOW, REP_SLOW, REG_W6, 0);
    host_arm64_LDRB_IMM_W(block, REG_W5, base_reg, offset + offsetof(x86seg, access));
    host_arm64_TST_IMM(block, REG_W5, 0x80);
    host_arm64_CSEL_EQ(block, REG_W6, REG_W2, REG_WZR);
    host_arm64_ORR_REG(block, REP_SLOW, REP_SLOW, REG_W6, 0);
    if (write) {
        host_arm64_TST_IMM(block, REG_W5, 0x02);
        host_arm64_CSET_NE(block, REG_W6);
        host_arm64_EOR_IMM(block, REG_W6, REG_W6, 1);
        host_arm64_ORR_REG(block, REP_SLOW, REP_SLOW, REG_W6, 0);
        host_arm64_TST_IMM(block, REG_W5, 0x08);
        host_arm64_CSEL_EQ(block, REG_W6, REG_WZR, REG_W2);
        host_arm64_ORR_REG(block, REP_SLOW, REP_SLOW, REG_W6, 0);
    }
}

/*Clamps W0 to W1 (unsigned)*/
static void
rep_min(codeblock_t *block)
{
    host_arm64_CMP_REG(block, REG_W0, REG_W1);
    host_arm64_CSEL_CC(block, REG_W0, REG_W0, REG_W1);
}

/*Forward run: W1 = elements left in the page at lin_reg*/
static void
rep_page_room_fwd(codeblock_t *block, int lin_reg, int shift)
{
    host_arm64_EOR_IMM(block, REG_W1, lin_reg, 0xfff);
    host_arm64_AND_IMM(block, REG_W1, REG_W1, 0xfff);
    host_arm64_ADD_IMM(block, REG_W1, REG_W1, 1);
    if (shift)
        host_arm64_MOV_REG_LSR(block, REG_W1, REG_W1, shift);
    rep_min(block);
}

/*Backward run: W1 = elements down to the start of the page at lin_reg*/
static void
rep_page_room_bwd(codeblock_t *block, int lin_reg, int shift)
{
    host_arm64_AND_IMM(block, REG_W1, lin_reg, 0xfff);
    if (shift)
        host_arm64_MOV_REG_LSR(block, REG_W1, REG_W1, shift);
    host_arm64_ADD_IMM(block, REG_W1, REG_W1, 1);
    rep_min(block);
}

/*Forward run: elements before the offset in off_reg wraps. Zero if the
  first element already straddles the wrap.*/
static void
rep_offset_room_fwd(codeblock_t *block, int off_reg, int shift, int a32)
{
    if (a32) {
        host_arm64_SUB_REG(block, REG_W1, REG_WZR, off_reg, 0);
        if (shift)
            host_arm64_MOV_REG_LSR(block, REG_W1, REG_W1, shift);
        /*Offset 0 has the whole 4 GB ahead of it*/
        host_arm64_CMP_IMM(block, off_reg, 0);
        host_arm64_CSEL_EQ(block, REG_W1, REP_CNT, REG_W1);
    } else {
        host_arm64_mov_imm(block, REG_W1, 0x10000);
        host_arm64_SUB_REG(block, REG_W1, REG_W1, off_reg, 0);
        if (shift)
            host_arm64_MOV_REG_LSR(block, REG_W1, REG_W1, shift);
    }
    rep_min(block);
}

/*Backward run: elements down to offset 0, and a branch to the slow path if
  the first element straddles the top of the offset range*/
static void
rep_offset_room_bwd(codeblock_t *block, int off_reg, int shift, int a32, uint32_t **slow, int *nr_slow)
{
    int size = 1 << shift;

    if (shift)
        host_arm64_MOV_REG_LSR(block, REG_W1, off_reg, shift);
    else
        host_arm64_MOV_REG(block, REG_W1, off_reg, 0);
    host_arm64_ADD_IMM(block, REG_W1, REG_W1, 1);
    rep_min(block);
    if (size > 1) {
        if (a32) {
            host_arm64_CMN_IMM(block, off_reg, size - 1);
            slow[(*nr_slow)++] = host_arm64_BCS_(block);
        } else {
            host_arm64_ADD_IMM(block, REG_W1, off_reg, size - 1);
            host_arm64_MOV_REG_LSR(block, REG_W1, REG_W1, 16);
            host_arm64_CMP_IMM(block, REG_W1, 0);
            slow[(*nr_slow)++] = host_arm64_BNE_(block);
        }
    }
}

/*Branches to the slow path unless every element of the run lies inside the
  segment's limits. W1 = run length in bytes, W15 = step.*/
static void
rep_limit_check(codeblock_t *block, int off_reg, int base_reg, int seg_offset, int size, uint32_t **slow, int *nr_slow)
{
    uint32_t *bwd;
    uint32_t *done;

    bwd = host_arm64_TBNZ(block, REP_STEP, 31);
    host_arm64_LDR_IMM_W(block, REG_W7, base_reg, seg_offset + offsetof(x86seg, limit_low));
    host_arm64_CMP_REG(block, off_reg, REG_W7);
    slow[(*nr_slow)++] = host_arm64_BCC_(block);
    host_arm64_ADD_REG(block, REG_W2, off_reg, REG_W1, 0);
    host_arm64_SUB_IMM(block, REG_W2, REG_W2, 1);
    host_arm64_LDR_IMM_W(block, REG_W7, base_reg, seg_offset + offsetof(x86seg, limit_high));
    host_arm64_CMP_REG(block, REG_W2, REG_W7);
    slow[(*nr_slow)++] = host_arm64_BHI_(block);
    done = host_arm64_B_(block);

    host_arm64_branch_set_offset(bwd, &block_write_data[block_pos]);
    host_arm64_SUB_REG(block, REG_W2, off_reg, REG_W1, 0);
    host_arm64_ADD_IMM(block, REG_W2, REG_W2, size);
    host_arm64_LDR_IMM_W(block, REG_W7, base_reg, seg_offset + offsetof(x86seg, limit_low));
    host_arm64_CMP_REG(block, REG_W2, REG_W7);
    slow[(*nr_slow)++] = host_arm64_BCC_(block);
    host_arm64_ADD_IMM(block, REG_W2, off_reg, size - 1);
    host_arm64_LDR_IMM_W(block, REG_W7, base_reg, seg_offset + offsetof(x86seg, limit_high));
    host_arm64_CMP_REG(block, REG_W2, REG_W7);
    slow[(*nr_slow)++] = host_arm64_BHI_(block);

    host_arm64_branch_set_offset(done, &block_write_data[block_pos]);
}

static void
rep_step_offset(codeblock_t *block, int off_reg, int delta_reg, int a32)
{
    host_arm64_ADD_REG(block, off_reg, off_reg, delta_reg, 0);
    if (!a32)
        host_arm64_AND_IMM(block, off_reg, off_reg, 0xffff);
}

/*REP MOVS and REP STOS.
  In  - W0 = source segment offset in cpu_state (bits 0-11), cycle limit
             (bits 12-23), cycles per element (bits 24-31)
  Out - W0 = 0 to carry on with the block, non-zero to leave it with
             cpu_state.pc set back to the instruction, or left at the next
             one, which the caller sets, after an SMI on the last element

  Does what the interpreter's REP handlers in x86_ops_rep_dyn.h do: the same
  cycles per element, and the block ends at the same element when the string
  outlasts the cycle limit or the trap flag is set. Elements are copied in
  runs that stay inside one source page and one destination page, both with
  direct lookups, inside both segment limits and inside the cycle budget, so a
  run does exactly what the interpreter's fast path does for each element.
  Any other element goes through run_func, which runs the interpreter's loop
  for it and the elements after it up to the next one a run can copy, the end
  of the count or the cycle limit, and leaves the registers and the cycle
  count in cpu_state.*/
static void
build_rep_routine(codeblock_t *block, int is_stos, int shift, int a32, int (*run_func)(x86seg *seg, int32_t cycles_end))
{
    int       size = 1 << shift;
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

    /*Unpack the parameters*/
    host_arm64_UBFX(block, REG_W1, REG_W0, 12, 12);
    host_arm64_UBFX(block, REP_ELEMCYC, REG_W0, 24, 8);
    if (!is_stos) {
        host_arm64_AND_IMM(block, REG_W0, REG_W0, 0xfff);
        host_arm64_ADDX_REG_UXTW(block, REP_SEG, REG_CPUSTATE, REG_W0);
    }

    /*Guest registers*/
    rep_load_regs(block, is_stos, a32);

    /*Cycle count at which the loop stops: one element only with the trap flag set*/
    host_arm64_SUB_REG(block, REP_END, REP_CYCLES, REG_W1, 0);
    host_arm64_ADD_IMM(block, REG_W5, REP_CYCLES, 1);
    host_arm64_MOVX_IMM(block, REG_X2, (uint64_t) &trap);
    host_arm64_LDR_IMM_W(block, REG_W2, REG_X2, 0);
    host_arm64_CMP_IMM(block, REG_W2, 0);
    host_arm64_CSEL_EQ(block, REP_END, REP_END, REG_W5);

    /*Direction*/
    host_arm64_LDRH_IMM(block, REG_W2, REG_CPUSTATE, rep_state_offset(&cpu_state.flags));
    host_arm64_mov_imm(block, REP_STEP, size);
    host_arm64_mov_imm(block, REG_W5, -size);
    host_arm64_TST_IMM(block, REG_W2, D_FLAG);
    host_arm64_CSEL_EQ(block, REP_STEP, REP_STEP, REG_W5);

    /*Conditions that send every element down the slow path: an armed debug
      breakpoint, which the interpreter's translate check looks at, and a
      segment that would fault*/
    host_arm64_MOVX_IMM(block, REG_X2, (uint64_t) &cpu_dr_armed);
    host_arm64_LDR_IMM_W(block, REP_SLOW, REG_X2, 0);
    host_arm64_AND_IMM(block, REP_SLOW, REP_SLOW, 0xff);
    host_arm64_LDRH_IMM(block, REG_W2, REG_CPUSTATE, rep_state_offset(&cpu_state.CR0.w));
    host_arm64_AND_IMM(block, REG_W2, REG_W2, 1);
    host_arm64_LDRH_IMM(block, REG_W5, REG_CPUSTATE, rep_state_offset(&cpu_state.eflags));
    host_arm64_TST_IMM(block, REG_W5, VM_FLAG);
    host_arm64_CSEL_EQ(block, REG_W2, REG_W2, REG_WZR);
    rep_seg_check(block, REG_CPUSTATE, es_offset, 1);
    if (!is_stos)
        rep_seg_check(block, REP_SEG, 0, 0);

    /*Lookup tables, and the value to store*/
    if (!is_stos)
        host_arm64_MOVX_IMM(block, REP_RL, (uint64_t) readlookup2);
    host_arm64_MOVX_IMM(block, REP_WL, (uint64_t) writelookup2);
    if (is_stos) {
        if (size == 1) {
            host_arm64_LDRB_IMM_W(block, REG_W11, REG_CPUSTATE, rep_state_offset(&AL));
            host_arm64_ORR_REG(block, REG_W11, REG_W11, REG_W11, 8);
            host_arm64_ORR_REG(block, REG_W11, REG_W11, REG_W11, 16);
        } else if (size == 2) {
            host_arm64_LDRH_IMM(block, REG_W11, REG_CPUSTATE, rep_state_offset(&AX));
            host_arm64_ORR_REG(block, REG_W11, REG_W11, REG_W11, 16);
        } else
            host_arm64_LDR_IMM_W(block, REG_W11, REG_CPUSTATE, rep_state_offset(&EAX));
        host_arm64_ORRX_REG(block, REP_VAL, REP_VAL, REP_VAL, 32);
    }

    /*Top of the loop*/
    loop = &block_write_data[block_pos];
    host_arm64_CMP_IMM(block, REP_CNT, 0);
    to_done = host_arm64_BEQ_(block);
    host_arm64_CMP_IMM(block, REP_SLOW, 0);
    slow[nr_slow++] = host_arm64_BNE_(block);

    /*Linear addresses, W2 = source, W7 = destination*/
    if (!is_stos) {
        host_arm64_LDR_IMM_W(block, REG_W5, REP_SEG, offsetof(x86seg, base));
        host_arm64_ADD_REG(block, REG_W2, REG_W5, REP_SRC, 0);
    }
    host_arm64_LDR_IMM_W(block, REG_W6, REG_CPUSTATE, es_offset + offsetof(x86seg, base));
    host_arm64_ADD_REG(block, REG_W7, REG_W6, REP_DST, 0);
    if (size > 1) {
        /*Misaligned elements take the interpreter's slow path*/
        if (!is_stos) {
            host_arm64_ORR_REG(block, REG_W5, REG_W2, REG_W7, 0);
            host_arm64_TST_IMM(block, REG_W5, size - 1);
        } else
            host_arm64_TST_IMM(block, REG_W7, size - 1);
        slow[nr_slow++] = host_arm64_BNE_(block);
    }

    /*W0 = run length, limited to what is left of each page*/
    host_arm64_MOV_REG(block, REG_W0, REP_CNT, 0);
    branch = host_arm64_TBNZ(block, REP_STEP, 31);
    rep_page_room_fwd(block, REG_W7, shift);
    if (!is_stos)
        rep_page_room_fwd(block, REG_W2, shift);
    branch2 = host_arm64_B_(block);
    host_arm64_branch_set_offset(branch, &block_write_data[block_pos]);
    rep_page_room_bwd(block, REG_W7, shift);
    if (!is_stos)
        rep_page_room_bwd(block, REG_W2, shift);
    host_arm64_branch_set_offset(branch2, &block_write_data[block_pos]);

    /*Direct lookups for both pages, X5 = source and X6 = destination host pointers*/
    if (!is_stos) {
        host_arm64_MOV_REG_LSR(block, REG_W5, REG_W2, 12);
        host_arm64_LDRX_REG_LSL3(block, REG_X5, REP_RL, REG_X5);
        host_arm64_CMPX_IMM(block, REG_X5, -1);
        slow[nr_slow++] = host_arm64_BEQ_(block);
        host_arm64_ADDX_REG_UXTW(block, REG_X5, REG_X5, REG_W2);
    }
    host_arm64_MOV_REG_LSR(block, REG_W6, REG_W7, 12);
    host_arm64_LDRX_REG_LSL3(block, REG_X6, REP_WL, REG_X6);
    host_arm64_CMPX_IMM(block, REG_X6, -1);
    slow[nr_slow++] = host_arm64_BEQ_(block);
    host_arm64_ADDX_REG_UXTW(block, REG_X6, REG_X6, REG_W7);

    /*Limit the run to offsets that do not wrap*/
    branch = host_arm64_TBNZ(block, REP_STEP, 31);
    rep_offset_room_fwd(block, REP_DST, shift, a32);
    if (!is_stos)
        rep_offset_room_fwd(block, REP_SRC, shift, a32);
    branch2 = host_arm64_B_(block);
    host_arm64_branch_set_offset(branch, &block_write_data[block_pos]);
    rep_offset_room_bwd(block, REP_DST, shift, a32, slow, &nr_slow);
    if (!is_stos)
        rep_offset_room_bwd(block, REP_SRC, shift, a32, slow, &nr_slow);
    host_arm64_branch_set_offset(branch2, &block_write_data[block_pos]);

    /*Limit the run to the cycle budget: the element that takes the count
      below the end is the last one*/
    host_arm64_SUB_REG(block, REG_W1, REP_CYCLES, REP_END, 0);
    branch = host_arm64_TBNZ(block, REG_W1, 31);
    host_arm64_UDIV(block, REG_W1, REG_W1, REP_ELEMCYC);
    host_arm64_ADD_IMM(block, REG_W1, REG_W1, 1);
    branch2 = host_arm64_B_(block);
    host_arm64_branch_set_offset(branch, &block_write_data[block_pos]);
    host_arm64_mov_imm(block, REG_W1, 1);
    host_arm64_branch_set_offset(branch2, &block_write_data[block_pos]);
    rep_min(block);
    host_arm64_CMP_IMM(block, REG_W0, 0);
    slow[nr_slow++] = host_arm64_BEQ_(block);

    /*Segment limits for the whole run, W1 = run length in bytes*/
    host_arm64_MOV_REG(block, REG_W1, REG_W0, shift);
    rep_limit_check(block, REP_DST, REG_CPUSTATE, es_offset, size, slow, &nr_slow);
    if (!is_stos)
        rep_limit_check(block, REP_SRC, REP_SEG, 0, size, slow, &nr_slow);

    /*Nothing in the run can fault now, so step the registers past it*/
    host_arm64_SUB_REG(block, REP_CNT, REP_CNT, REG_W0, 0);
    host_arm64_MUL_W(block, REG_W2, REP_STEP, REG_W0);
    rep_step_offset(block, REP_DST, REG_W2, a32);
    if (!is_stos)
        rep_step_offset(block, REP_SRC, REG_W2, a32);
    host_arm64_MUL_W(block, REG_W2, REP_ELEMCYC, REG_W0);
    host_arm64_SUB_REG(block, REP_CYCLES, REP_CYCLES, REG_W2, 0);

    /*Copy. Forward runs move 16 bytes at a time unless the destination
      starts less than 16 bytes after the source, where a later element
      reads what an earlier one wrote*/
    branch = host_arm64_TBNZ(block, REP_STEP, 31);
    if (!is_stos) {
        uint32_t *wide;

        host_arm64_SUBX_REG(block, REG_X2, REG_X6, REG_X5);
        host_arm64_CMPX_IMM(block, REG_X2, 16);
        wide = host_arm64_BCS_(block);
        host_arm64_CMPX_IMM(block, REG_X2, 0);
        branch2 = host_arm64_BNE_(block);
        host_arm64_branch_set_offset(wide, &block_write_data[block_pos]);
    } else
        branch2 = NULL;
    host_arm64_CMP_IMM(block, REG_W1, 16);
    {
        uint32_t *narrow = host_arm64_BCC_(block);
        uint32_t *back;

        target = &block_write_data[block_pos];
        if (!is_stos) {
            host_arm64_LDP_POSTIDX_X(block, REG_X2, REG_X7, REG_X5, 16);
            host_arm64_STP_POSTIDX_X(block, REG_X2, REG_X7, REG_X6, 16);
        } else
            host_arm64_STP_POSTIDX_X(block, REP_VAL, REP_VAL, REG_X6, 16);
        host_arm64_SUB_IMM(block, REG_W1, REG_W1, 16);
        host_arm64_CMP_IMM(block, REG_W1, 16);
        back = host_arm64_BCS_(block);
        host_arm64_branch_set_offset(back, target);

        host_arm64_branch_set_offset(narrow, &block_write_data[block_pos]);
        if (branch2)
            host_arm64_branch_set_offset(branch2, &block_write_data[block_pos]);
    }
    {
        uint32_t *empty;
        uint32_t *back;
        uint32_t *copied;

        host_arm64_CMP_IMM(block, REG_W1, 0);
        empty = host_arm64_BEQ_(block);
        target = &block_write_data[block_pos];
        if (size == 1) {
            if (!is_stos)
                host_arm64_LDRB_POSTIDX(block, REG_W2, REG_X5, 1);
            host_arm64_STRB_POSTIDX(block, is_stos ? REG_W11 : REG_W2, REG_X6, 1);
        } else if (size == 2) {
            if (!is_stos)
                host_arm64_LDRH_POSTIDX(block, REG_W2, REG_X5, 2);
            host_arm64_STRH_POSTIDX(block, is_stos ? REG_W11 : REG_W2, REG_X6, 2);
        } else {
            if (!is_stos)
                host_arm64_LDR_POSTIDX_W(block, REG_W2, REG_X5, 4);
            host_arm64_STR_POSTIDX_W(block, is_stos ? REG_W11 : REG_W2, REG_X6, 4);
        }
        host_arm64_SUB_IMM(block, REG_W1, REG_W1, size);
        host_arm64_CMP_IMM(block, REG_W1, 0);
        back = host_arm64_BNE_(block);
        host_arm64_branch_set_offset(back, target);
        host_arm64_branch_set_offset(empty, &block_write_data[block_pos]);
        copied = host_arm64_B_(block);

        /*Backward runs go one element at a time*/
        host_arm64_branch_set_offset(branch, &block_write_data[block_pos]);
        target = &block_write_data[block_pos];
        if (size == 1) {
            if (!is_stos)
                host_arm64_LDRB_POSTIDX(block, REG_W2, REG_X5, -1);
            host_arm64_STRB_POSTIDX(block, is_stos ? REG_W11 : REG_W2, REG_X6, -1);
        } else if (size == 2) {
            if (!is_stos)
                host_arm64_LDRH_POSTIDX(block, REG_W2, REG_X5, -2);
            host_arm64_STRH_POSTIDX(block, is_stos ? REG_W11 : REG_W2, REG_X6, -2);
        } else {
            if (!is_stos)
                host_arm64_LDR_POSTIDX_W(block, REG_W2, REG_X5, -4);
            host_arm64_STR_POSTIDX_W(block, is_stos ? REG_W11 : REG_W2, REG_X6, -4);
        }
        host_arm64_SUB_IMM(block, REG_W1, REG_W1, size);
        host_arm64_CMP_IMM(block, REG_W1, 0);
        back = host_arm64_BNE_(block);
        host_arm64_branch_set_offset(back, target);
        host_arm64_branch_set_offset(copied, &block_write_data[block_pos]);
    }
    host_arm64_CMP_REG(block, REP_CYCLES, REP_END);
    to_break[0] = host_arm64_BLT_(block);
    host_arm64_B(block, loop);

    /*Elements through the interpreter's loop*/
    rep_patch_list(slow, nr_slow, &block_write_data[block_pos]);
    rep_writeback(block, is_stos, a32);
    host_arm64_STP_PREIDX_X(block, REG_X29, REG_X30, REG_XSP, -16);
    host_arm64_STP_PREIDX_X(block, REG_X3, REG_X4, REG_XSP, -16);
    host_arm64_STP_PREIDX_X(block, REG_X8, REG_X9, REG_XSP, -16);
    host_arm64_STP_PREIDX_X(block, REG_X10, REG_X11, REG_XSP, -16);
    host_arm64_STP_PREIDX_X(block, REG_X12, REG_X13, REG_XSP, -16);
    host_arm64_STP_PREIDX_X(block, REG_X14, REG_X15, REG_XSP, -16);
    host_arm64_STP_PREIDX_X(block, REG_X17, REG_X1, REG_XSP, -16);
    host_arm64_MOVX_REG(block, REG_X0, REP_SEG, 0);
    host_arm64_MOV_REG(block, REG_W1, REP_END, 0);
    host_arm64_call(block, (void *) run_func);
    host_arm64_LDP_POSTIDX_X(block, REG_X17, REG_X1, REG_XSP, 16);
    host_arm64_LDP_POSTIDX_X(block, REG_X14, REG_X15, REG_XSP, 16);
    host_arm64_LDP_POSTIDX_X(block, REG_X12, REG_X13, REG_XSP, 16);
    host_arm64_LDP_POSTIDX_X(block, REG_X10, REG_X11, REG_XSP, 16);
    host_arm64_LDP_POSTIDX_X(block, REG_X8, REG_X9, REG_XSP, 16);
    host_arm64_LDP_POSTIDX_X(block, REG_X3, REG_X4, REG_XSP, 16);
    host_arm64_LDP_POSTIDX_X(block, REG_X29, REG_X30, REG_XSP, 16);
    /*The call has stepped the guest registers and the cycle count*/
    rep_load_regs(block, is_stos, a32);
    host_arm64_CMP_IMM(block, REG_W0, 0);
    to_abort = host_arm64_BNE_(block);
    /*An element that raised an SMI (a trapped write) ends the instruction,
      as the interpreter's loop does. Only these elements can: the runs copy
      RAM through direct lookups, which nothing traps.*/
    host_arm64_LDRB_IMM_W(block, REG_W0, REG_CPUSTATE, rep_state_offset(&cpu_state._smi_line));
    host_arm64_CMP_IMM(block, REG_W0, 0);
    to_smi = host_arm64_BNE_(block);
    host_arm64_CMP_REG(block, REP_CYCLES, REP_END);
    to_break[1] = host_arm64_BLT_(block);
    host_arm64_B(block, loop);

    /*Count ran out*/
    host_arm64_branch_set_offset(to_done, &block_write_data[block_pos]);
    rep_writeback(block, is_stos, a32);
    done_ret = &block_write_data[block_pos];
    host_arm64_mov_imm(block, REG_W0, 0);
    host_arm64_RET(block, REG_X30);

    /*Out of cycles: carry on if the count ran out on the same element,
      otherwise leave the block to restart the instruction*/
    rep_patch_list(to_break, 2, &block_write_data[block_pos]);
    rep_writeback(block, is_stos, a32);
    host_arm64_CMP_IMM(block, REP_CNT, 0);
    branch = host_arm64_BEQ_(block);
    host_arm64_branch_set_offset(branch, done_ret);
    branch = host_arm64_B_(block);

    /*Faulting element*/
    host_arm64_branch_set_offset(to_abort, &block_write_data[block_pos]);
    rep_writeback(block, is_stos, a32);

    host_arm64_branch_set_offset(branch, &block_write_data[block_pos]);
    set_pc = &block_write_data[block_pos];
    host_arm64_LDR_IMM_W(block, REG_W1, REG_CPUSTATE, rep_state_offset(&cpu_state.oldpc));
    host_arm64_STR_IMM_W(block, REG_W1, REG_CPUSTATE, rep_state_offset(&cpu_state.pc));
    host_arm64_mov_imm(block, REG_W0, 1);
    host_arm64_RET(block, REG_X30);

    /*SMI: leave the block for it, restarting the instruction if elements are
      left, otherwise after it, where the caller has set cpu_state.pc*/
    host_arm64_branch_set_offset(to_smi, &block_write_data[block_pos]);
    rep_writeback(block, is_stos, a32);
    host_arm64_CMP_IMM(block, REP_CNT, 0);
    branch = host_arm64_BNE_(block);
    host_arm64_branch_set_offset(branch, set_pc);
    host_arm64_mov_imm(block, REG_W0, 1);
    host_arm64_RET(block, REG_X30);

    if (nr_slow > REP_MAX_PATCH)
        fatal("build_rep_routine - too many slow path branches\n");
}

#    define LOAD_SEG_ENTRY(field) ((int) offsetof(seg_load_cache_t, field))
#    define LOAD_SEG_MAX_MISS     10

_Static_assert((offsetof(x86seg, ar_high) == (offsetof(x86seg, access) + 1)) && (offsetof(x86seg, seg) == (offsetof(x86seg, access) + 2)),
               "a null selector's access, ar_high and selector are stored as one word");

/*loadseg_pm_fast() for one of DS, ES, FS, GS and SS, selector in W0, result
  in W0: the load its seg_load_cache entry recorded is repeated when every
  input of it is the same (abort, PE, VM, the selector and CPL in the tag,
  the table's base and limit, a read lookup for the descriptor's page and
  the eight bytes read through it), which leaves what that call would; a
  null selector in DS, ES, FS or GS is loaded as loadseg() loads it; any
  other load goes to loadseg_pm_fast(). Uses X1-X8 and X16, keeps W0 to the
  end*/
static void
build_load_seg_routine(codeblock_t *block, x86seg *seg)
{
    int       seg_offset = rep_state_offset(seg);
    uint32_t *miss[LOAD_SEG_MAX_MISS];
    int       nr_miss  = 0;
    uint32_t *null_sel = NULL;

    host_arm64_LDRB_IMM_W(block, REG_W2, REG_CPUSTATE, rep_state_offset(&cpu_state.abrt));
    host_arm64_LDRH_IMM(block, REG_W3, REG_CPUSTATE, rep_state_offset(&cpu_state.CR0.w));
    host_arm64_LDRH_IMM(block, REG_W4, REG_CPUSTATE, rep_state_offset(&cpu_state.eflags));
    miss[nr_miss++] = host_arm64_CBNZ_SHORT_(block, REG_W2);
    miss[nr_miss++] = host_arm64_TBZ_SHORT_(block, REG_W3, 0);
    miss[nr_miss++] = host_arm64_TBNZ_SHORT_(block, REG_W4, 1); /*VM_FLAG*/
    if (seg != &cpu_state.seg_ss) {
        host_arm64_AND_IMM(block, REG_W2, REG_W0, 0xfffc);
        null_sel = host_arm64_CBZ_SHORT_(block, REG_W2);
    }

    /*The tag: selector, CPL, valid*/
    host_arm64_LDRB_IMM_W(block, REG_W2, REG_CPUSTATE, rep_state_offset(&cpu_state.seg_cs.access));
    host_arm64_UBFX(block, REG_W2, REG_W2, 5, 2);
    host_arm64_ORR_REG(block, REG_W2, REG_W0, REG_W2, 16);
    host_arm64_ORR_IMM(block, REG_W2, REG_W2, SEG_LOAD_CACHE_VALID);

    /*X1 = &seg_load_cache[(selector >> 2) & 255]*/
    host_arm64_MOVX_IMM(block, REG_X1, (uint64_t) seg_load_cache);
    host_arm64_AND_IMM(block, REG_W3, REG_W0, (SEG_LOAD_CACHE_SIZE - 1) << 2);
    host_arm64_ORR_REG(block, REG_W3, REG_WZR, REG_W3, 4);
    host_arm64_ADDX_REG_UXTW(block, REG_X1, REG_X1, REG_W3);

    host_arm64_LDR_IMM_W(block, REG_W3, REG_X1, LOAD_SEG_ENTRY(tag));
    host_arm64_CMP_REG(block, REG_W3, REG_W2);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);

    if (seg == &cpu_state.seg_ss) {
        /*An entry any load filled: loadseg_pm_fast()'s SS test on the
          recorded bytes, which are compared with memory below. RPL == CPL;
          P, DPL == CPL, S, data, W and A set, expand-down free*/
        host_arm64_UBFX(block, REG_W3, REG_W2, 16, 2);
        host_arm64_EOR_REG(block, REG_W4, REG_W0, REG_W3, 0);
        host_arm64_AND_IMM(block, REG_W4, REG_W4, 3);
        miss[nr_miss++] = host_arm64_CBNZ_SHORT_(block, REG_W4);
        host_arm64_LDR_IMM_W(block, REG_W4, REG_X1, LOAD_SEG_ENTRY(desc) + 4);
        host_arm64_AND_IMM(block, REG_W4, REG_W4, 0xfb00);
        host_arm64_MOVZ_IMM(block, REG_W5, 0x9300);
        host_arm64_ORR_REG(block, REG_W5, REG_W5, REG_W3, 13);
        host_arm64_CMP_REG(block, REG_W4, REG_W5);
        miss[nr_miss++] = host_arm64_BNE_SHORT_(block);
    }

    /*The table's base and limit*/
    host_arm64_LDP_IMM_X(block, REG_X2, REG_X3, REG_X1, LOAD_SEG_ENTRY(dt));
    host_arm64_LDR_IMM_X(block, REG_X2, REG_X2, 0);
    host_arm64_CMPX_REG(block, REG_X2, REG_X3);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);

    /*The descriptor, read as read_descriptor()'s readmeml() hit reads it*/
    host_arm64_LDP_IMM_X(block, REG_X2, REG_X3, REG_X1, LOAD_SEG_ENTRY(lookup));
    host_arm64_LDR_IMM_X(block, REG_X2, REG_X2, 0);
    host_arm64_CMNX_IMM(block, REG_X2, 1); /*LOOKUP_INV*/
    miss[nr_miss++] = host_arm64_BEQ_SHORT_(block);
    host_arm64_LDR_IMM_W(block, REG_W4, REG_X1, LOAD_SEG_ENTRY(addr));
    host_arm64_LDR_REG_X(block, REG_X2, REG_X2, REG_X4);
    host_arm64_CMPX_REG(block, REG_X2, REG_X3);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);

    /*The segment register, checked = 0*/
    host_arm64_LDP_IMM_X(block, REG_X2, REG_X3, REG_X1, LOAD_SEG_ENTRY(image));
    host_arm64_LDR_IMM_W(block, REG_W4, REG_X1, LOAD_SEG_ENTRY(image) + 16);
    host_arm64_ADDX_IMM(block, REG_X5, REG_CPUSTATE, seg_offset);
    host_arm64_STP_IMM_X(block, REG_X2, REG_X3, REG_X5, 0);
    host_arm64_STR_IMM_W(block, REG_W4, REG_X5, 16);
    host_arm64_STR_IMM_W(block, REG_WZR, REG_X5, (int) offsetof(x86seg, checked));

    /*cpu_cur_status as seg_load_status() leaves it*/
    host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) &cpu_cur_status);
    host_arm64_LDRH_IMM(block, REG_W7, REG_X6, 0);
    if (seg == &cpu_state.seg_ss) {
        /*NOTFLATSS from the entry's NOTFLATES, NOT64K, NOTWIDESS from
          limit_high, then set_stack32() from the B bit*/
        host_arm64_LDRH_IMM(block, REG_W8, REG_X1, LOAD_SEG_ENTRY(status_es));
        host_arm64_AND_IMM(block, REG_W7, REG_W7, 0xffff & ~(CPU_STATUS_NOTFLATSS | CPU_STATUS_NOTWIDESS | CPU_STATUS_STACK32));
        host_arm64_UBFX(block, REG_W5, REG_W8, 10, 1);
        host_arm64_ORR_REG(block, REG_W7, REG_W7, REG_W5, 9);
        host_arm64_LDR_IMM_W(block, REG_W5, REG_X1, LOAD_SEG_ENTRY(image) + (int) offsetof(x86seg, limit_high));
        host_arm64_CMN_IMM(block, REG_W5, 1);
        host_arm64_CSET_NE(block, REG_W5);
        host_arm64_ORR_REG(block, REG_W7, REG_W7, REG_W5, 12);
        host_arm64_LDR_IMM_W(block, REG_W5, REG_X1, LOAD_SEG_ENTRY(desc) + 4);
        host_arm64_UBFX(block, REG_W5, REG_W5, 22, 1);
        host_arm64_MOVX_IMM(block, REG_X4, (uint64_t) &stack32);
        host_arm64_STR_IMM_W(block, REG_W5, REG_X4, 0);
        host_arm64_ORR_REG(block, REG_W7, REG_W7, REG_W5, 1);
        host_arm64_AND_IMM(block, REG_W8, REG_W8, CPU_STATUS_NOT64K);
    } else if (seg == &cpu_state.seg_ds) {
        host_arm64_LDRH_IMM(block, REG_W8, REG_X1, LOAD_SEG_ENTRY(status_ds));
        host_arm64_AND_IMM(block, REG_W7, REG_W7, 0xffff & ~(CPU_STATUS_NOTFLATDS | CPU_STATUS_NOTWIDEDS));
    } else {
        host_arm64_LDRH_IMM(block, REG_W8, REG_X1, LOAD_SEG_ENTRY(status_es));
        if (seg == &cpu_state.seg_es)
            host_arm64_AND_IMM(block, REG_W7, REG_W7, 0xffff & ~CPU_STATUS_NOTFLATES);
        else
            host_arm64_AND_IMM(block, REG_W8, REG_W8, CPU_STATUS_NOT64K);
    }
    host_arm64_ORR_REG(block, REG_W7, REG_W7, REG_W8, 0);
    host_arm64_STRH_IMM(block, REG_W7, REG_X6, 0);

    host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) &cpl_override);
    host_arm64_STR_IMM_W(block, REG_WZR, REG_X6, 0);
    if (seg == &cpu_state.seg_ds) {
        host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) &codegen_flat_ds);
        host_arm64_STR_IMM_W(block, REG_WZR, REG_X6, 0);
        host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) &codegen_wide_ds);
        host_arm64_STR_IMM_W(block, REG_WZR, REG_X6, 0);
    } else if (seg == &cpu_state.seg_es) {
        host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) &codegen_flat_es);
        host_arm64_STR_IMM_W(block, REG_WZR, REG_X6, 0);
    } else if (seg == &cpu_state.seg_ss) {
        host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) &codegen_flat_ss);
        host_arm64_STR_IMM_W(block, REG_WZR, REG_X6, 0);
        host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) &codegen_wide_ss);
        host_arm64_STR_IMM_W(block, REG_WZR, REG_X6, 0);
    }
    host_arm64_MOVZ_IMM(block, REG_W0, 0);
    host_arm64_RET(block, REG_X30);

    if (null_sel) {
        /*loadseg()'s null selector branch: the selector, access 80h, ar_high
          10h and base FFFFFFFFh (the mark every access through it faults
          on), checked = 0, the limits kept; DS and ES lose their flat and
          wide bits. A null SS is #GP(0), from loadseg()*/
        host_arm64_short_branch_set_offset(null_sel, &block_write_data[block_pos]);
        host_arm64_ADDX_IMM(block, REG_X5, REG_CPUSTATE, seg_offset);
        host_arm64_MOVZ_IMM(block, REG_W2, 0x1080);
        host_arm64_ORR_REG(block, REG_W2, REG_W2, REG_W0, 16);
        host_arm64_STR_IMM_W(block, REG_W2, REG_X5, (int) offsetof(x86seg, access));
        host_arm64_mov_imm(block, REG_W3, 0xffffffff);
        host_arm64_STR_IMM_W(block, REG_W3, REG_X5, (int) offsetof(x86seg, base));
        host_arm64_STR_IMM_W(block, REG_WZR, REG_X5, (int) offsetof(x86seg, checked));
        if ((seg == &cpu_state.seg_ds) || (seg == &cpu_state.seg_es)) {
            host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) &cpu_cur_status);
            host_arm64_LDRH_IMM(block, REG_W7, REG_X6, 0);
            host_arm64_ORR_IMM(block, REG_W7, REG_W7,
                               (seg == &cpu_state.seg_ds) ? (CPU_STATUS_NOTFLATDS | CPU_STATUS_NOTWIDEDS) : CPU_STATUS_NOTFLATES);
            host_arm64_STRH_IMM(block, REG_W7, REG_X6, 0);
        }
        host_arm64_MOVZ_IMM(block, REG_W0, 0);
        host_arm64_RET(block, REG_X30);
    }

    for (int c = 0; c < nr_miss; c++)
        host_arm64_short_branch_set_offset(miss[c], &block_write_data[block_pos]);
    host_arm64_MOVX_IMM(block, REG_X1, (uint64_t) seg);
    host_arm64_jump(block, (uintptr_t) loadseg_pm_fast);
}

#    define FAR_ENTRY(field) ((int) offsetof(cs_load_cache_t, field))
#    define FAR_MAX_MISS     24

/*far_pm_fast_desc() and far_pm_fast_code() for the selector in sel_reg at
  the CPL in cpl_reg, by the selector's cs_load_cache entry, left in X2: the
  tag, the table's base and limit, a read lookup for the descriptor's page
  and the eight bytes read through it as seg_load_cache's are tested, then
  the terms of far_pm_fast_code() that are not functions of those (an entry
  held below CPL 3, the first transfer at CPL 3 since a change). Uses X3-X5*/
static void
build_far_cs_test(codeblock_t *block, int sel_reg, int cpl_reg, uint32_t **miss, int *nr_miss)
{
    host_arm64_ORR_REG(block, REG_W3, sel_reg, cpl_reg, 16);
    host_arm64_ORR_IMM(block, REG_W3, REG_W3, SEG_LOAD_CACHE_VALID);
    host_arm64_MOVX_IMM(block, REG_X2, (uint64_t) cs_load_cache);
    host_arm64_AND_IMM(block, REG_W4, sel_reg, (CS_LOAD_CACHE_SIZE - 1) << 2);
    host_arm64_ORR_REG(block, REG_W4, REG_WZR, REG_W4, 4);
    host_arm64_ADDX_REG_UXTW(block, REG_X2, REG_X2, REG_W4);

    host_arm64_LDR_IMM_W(block, REG_W4, REG_X2, FAR_ENTRY(tag));
    host_arm64_CMP_REG(block, REG_W4, REG_W3);
    miss[(*nr_miss)++] = host_arm64_BNE_SHORT_(block);

    host_arm64_LDP_IMM_X(block, REG_X3, REG_X4, REG_X2, FAR_ENTRY(dt));
    host_arm64_LDR_IMM_X(block, REG_X3, REG_X3, 0);
    host_arm64_CMPX_REG(block, REG_X3, REG_X4);
    miss[(*nr_miss)++] = host_arm64_BNE_SHORT_(block);

    host_arm64_LDP_IMM_X(block, REG_X3, REG_X4, REG_X2, FAR_ENTRY(lookup));
    host_arm64_LDR_IMM_X(block, REG_X3, REG_X3, 0);
    host_arm64_CMNX_IMM(block, REG_X3, 1); /*LOOKUP_INV*/
    miss[(*nr_miss)++] = host_arm64_BEQ_SHORT_(block);
    host_arm64_LDR_IMM_W(block, REG_W5, REG_X2, FAR_ENTRY(addr));
    host_arm64_LDR_REG_X(block, REG_X3, REG_X3, REG_X5);
    host_arm64_CMPX_REG(block, REG_X3, REG_X4);
    miss[(*nr_miss)++] = host_arm64_BNE_SHORT_(block);

    /*CPL 3 ? oldcpl != 3 : mem_held_num != 0*/
    host_arm64_MOVX_IMM(block, REG_X3, (uint64_t) &mem_held_num);
    host_arm64_LDR_IMM_W(block, REG_W3, REG_X3, 0);
    host_arm64_MOVX_IMM(block, REG_X4, (uint64_t) &oldcpl);
    host_arm64_LDR_IMM_W(block, REG_W4, REG_X4, 0);
    host_arm64_EOR_IMM(block, REG_W4, REG_W4, 3);
    host_arm64_CMP_IMM(block, cpl_reg, 3);
    host_arm64_CSEL_EQ(block, REG_W3, REG_W4, REG_W3);
    miss[(*nr_miss)++] = host_arm64_CBNZ_SHORT_(block, REG_W3);
}

/*far_pm_fast_load_cs() from the entry at X2, the CPL in cpl_reg. Uses
  X3-X8*/
static void
build_far_cs_load(codeblock_t *block, int cpl_reg)
{
    host_arm64_LDP_IMM_X(block, REG_X3, REG_X4, REG_X2, FAR_ENTRY(image));
    host_arm64_LDR_IMM_W(block, REG_W5, REG_X2, FAR_ENTRY(image) + 16);
    host_arm64_ADDX_IMM(block, REG_X6, REG_CPUSTATE, rep_state_offset(&cpu_state.seg_cs));
    host_arm64_STP_IMM_X(block, REG_X3, REG_X4, REG_X6, 0);
    host_arm64_STR_IMM_W(block, REG_W5, REG_X6, 16);
    host_arm64_STR_IMM_W(block, REG_WZR, REG_X6, (int) offsetof(x86seg, checked));

    /*NOT64K is only ever set by a load, USE32 follows the D bit*/
    host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) &cpu_cur_status);
    host_arm64_LDRH_IMM(block, REG_W7, REG_X6, 0);
    host_arm64_LDRH_IMM(block, REG_W8, REG_X2, FAR_ENTRY(status));
    host_arm64_AND_IMM(block, REG_W7, REG_W7, 0xffff & ~CPU_STATUS_USE32);
    host_arm64_ORR_REG(block, REG_W7, REG_W7, REG_W8, 0);
    host_arm64_STRH_IMM(block, REG_W7, REG_X6, 0);

    host_arm64_LDRH_IMM(block, REG_W8, REG_X2, FAR_ENTRY(use32));
    host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) &use32);
    host_arm64_STR_IMM_W(block, REG_W8, REG_X6, 0);
    host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) &oldcpl);
    host_arm64_STR_IMM_W(block, cpl_reg, REG_X6, 0);
    host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) &cpl_override);
    host_arm64_STR_IMM_W(block, REG_WZR, REG_X6, 0);
}

/*Branches to the miss path unless the stack item width bytes wide at the
  offset in off_reg (zero-extended) lies within the SS limits in W11
  (limit_low) and W12 (limit_high). Uses X3*/
static void
build_far_item_in_limits(codeblock_t *block, int off_reg, int width, uint32_t **miss, int *nr_miss)
{
    host_arm64_SUBX_REG(block, REG_X3, off_reg, REG_X11);
    miss[(*nr_miss)++] = host_arm64_TBNZ_SHORT_(block, REG_X3, 63);
    host_arm64_ADDX_IMM(block, REG_X3, off_reg, width - 1);
    host_arm64_SUBX_REG(block, REG_X3, REG_X12, REG_X3);
    miss[(*nr_miss)++] = host_arm64_TBNZ_SHORT_(block, REG_X3, 63);
}

/*pmoderetf_pm_fast() for one operand size and stack width, is32 in W0 and
  the immediate in W1: the return pmoderetf_pm_fast() would make at the
  same level is repeated when both items lie within the SS limits and are
  read through their read lookups, the selector's RPL is the CPL and its
  cs_load_cache entry holds (build_far_cs_test), and the offset is within
  the entry's limit; it leaves what that call would. Anything else goes to
  pmoderetf_pm_fast() with W0 and W1 as they came. Uses X2-X15*/
static void
build_retf_routine(codeblock_t *block, int is32, int stack_32)
{
    const int width = is32 ? 4 : 2;
    uint32_t *miss[FAR_MAX_MISS];
    int       nr_miss = 0;

    host_arm64_LDRB_IMM_W(block, REG_W2, REG_CPUSTATE, rep_state_offset(&cpu_state.abrt));
    host_arm64_LDRH_IMM(block, REG_W3, REG_CPUSTATE, rep_state_offset(&cpu_state.CR0.w));
    host_arm64_LDRH_IMM(block, REG_W4, REG_CPUSTATE, rep_state_offset(&cpu_state.eflags));
    miss[nr_miss++] = host_arm64_CBNZ_SHORT_(block, REG_W2);
    miss[nr_miss++] = host_arm64_TBZ_SHORT_(block, REG_W3, 0);
    miss[nr_miss++] = host_arm64_TBNZ_SHORT_(block, REG_W4, 1); /*VM_FLAG*/
    host_arm64_MOVX_IMM(block, REG_X2, (uint64_t) &stack32);
    host_arm64_LDR_IMM_W(block, REG_W2, REG_X2, 0);
    if (stack_32)
        miss[nr_miss++] = host_arm64_CBZ_SHORT_(block, REG_W2);
    else
        miss[nr_miss++] = host_arm64_CBNZ_SHORT_(block, REG_W2);

    /*W10 = SS base, not the null selector's mark; W6, W7 = the offsets of
      the two items*/
    host_arm64_ADDX_IMM(block, REG_X9, REG_CPUSTATE, rep_state_offset(&cpu_state.seg_ss));
    host_arm64_LDR_IMM_W(block, REG_W10, REG_X9, (int) offsetof(x86seg, base));
    host_arm64_CMN_IMM(block, REG_W10, 1);
    miss[nr_miss++] = host_arm64_BEQ_SHORT_(block);
    host_arm64_LDR_IMM_W(block, REG_W11, REG_X9, (int) offsetof(x86seg, limit_low));
    host_arm64_LDR_IMM_W(block, REG_W12, REG_X9, (int) offsetof(x86seg, limit_high));
    if (stack_32) {
        host_arm64_LDR_IMM_W(block, REG_W6, REG_CPUSTATE, rep_state_offset(&ESP));
        host_arm64_ADD_IMM(block, REG_W7, REG_W6, width);
    } else {
        host_arm64_LDRH_IMM(block, REG_W6, REG_CPUSTATE, rep_state_offset(&SP));
        host_arm64_ADD_IMM(block, REG_W7, REG_W6, width);
        host_arm64_AND_IMM(block, REG_W7, REG_W7, 0xffff);
    }
    build_far_item_in_limits(block, REG_X6, width, miss, &nr_miss);
    build_far_item_in_limits(block, REG_X7, width, miss, &nr_miss);

    /*W13 = the offset and W14 = the selector, by the readmemw()/readmeml()
      hits*/
    host_arm64_ADD_REG(block, REG_W6, REG_W10, REG_W6, 0);
    host_arm64_ADD_REG(block, REG_W7, REG_W10, REG_W7, 0);
    host_arm64_ORR_REG(block, REG_W3, REG_W6, REG_W7, 0);
    host_arm64_TST_IMM(block, REG_W3, width - 1);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);
    host_arm64_MOVX_IMM(block, REG_X8, (uint64_t) readlookup2);
    host_arm64_MOV_REG_LSR(block, REG_W3, REG_W6, 12);
    host_arm64_LDRX_REG_LSL3(block, REG_X3, REG_X8, REG_X3);
    host_arm64_CMNX_IMM(block, REG_X3, 1); /*LOOKUP_INV*/
    miss[nr_miss++] = host_arm64_BEQ_SHORT_(block);
    host_arm64_MOV_REG_LSR(block, REG_W4, REG_W7, 12);
    host_arm64_LDRX_REG_LSL3(block, REG_X4, REG_X8, REG_X4);
    host_arm64_CMNX_IMM(block, REG_X4, 1); /*LOOKUP_INV*/
    miss[nr_miss++] = host_arm64_BEQ_SHORT_(block);
    if (is32)
        host_arm64_LDR_REG(block, REG_W13, REG_X3, REG_X6);
    else
        host_arm64_LDRH_REG(block, REG_W13, REG_X3, REG_X6);
    host_arm64_LDRH_REG(block, REG_W14, REG_X4, REG_X7);

    /*W15 = CPL, the selector's RPL*/
    host_arm64_LDRB_IMM_W(block, REG_W15, REG_CPUSTATE, rep_state_offset(&cpu_state.seg_cs.access));
    host_arm64_UBFX(block, REG_W15, REG_W15, 5, 2);
    host_arm64_AND_IMM(block, REG_W3, REG_W14, 3);
    host_arm64_CMP_REG(block, REG_W3, REG_W15);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);

    build_far_cs_test(block, REG_W14, REG_W15, miss, &nr_miss);

    /*The offset within the new CS limit*/
    host_arm64_LDR_IMM_W(block, REG_W3, REG_X2, FAR_ENTRY(image) + (int) offsetof(x86seg, limit));
    host_arm64_SUBX_REG(block, REG_X3, REG_X3, REG_X13);
    miss[nr_miss++] = host_arm64_TBNZ_SHORT_(block, REG_X3, 63);

    if (stack_32) {
        host_arm64_LDR_IMM_W(block, REG_W3, REG_CPUSTATE, rep_state_offset(&ESP));
        host_arm64_ADD_IMM(block, REG_W3, REG_W3, 2 * width);
        host_arm64_ADD_REG(block, REG_W3, REG_W3, REG_W1, 0);
        host_arm64_STR_IMM_W(block, REG_W3, REG_CPUSTATE, rep_state_offset(&ESP));
    } else {
        host_arm64_LDRH_IMM(block, REG_W3, REG_CPUSTATE, rep_state_offset(&SP));
        host_arm64_ADD_IMM(block, REG_W3, REG_W3, 2 * width);
        host_arm64_ADD_REG(block, REG_W3, REG_W3, REG_W1, 0);
        host_arm64_STRH_IMM(block, REG_W3, REG_CPUSTATE, rep_state_offset(&SP));
    }
    host_arm64_STR_IMM_W(block, REG_W13, REG_CPUSTATE, rep_state_offset(&cpu_state.pc));
    build_far_cs_load(block, REG_W15);
    host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) &timing_retf_pm);
    host_arm64_LDR_IMM_W(block, REG_W7, REG_X6, 0);
    host_arm64_LDR_IMM_W(block, REG_W8, REG_CPUSTATE, rep_state_offset(&cpu_state._cycles));
    host_arm64_SUB_REG(block, REG_W8, REG_W8, REG_W7, 0);
    host_arm64_STR_IMM_W(block, REG_W8, REG_CPUSTATE, rep_state_offset(&cpu_state._cycles));
    host_arm64_RET(block, REG_X30);

    if (nr_miss > FAR_MAX_MISS)
        fatal("build_retf_routine - too many miss branches\n");
    for (int c = 0; c < nr_miss; c++)
        host_arm64_short_branch_set_offset(miss[c], &block_write_data[block_pos]);
    host_arm64_jump(block, (uintptr_t) pmoderetf_pm_fast);
}

/*dynarec_call_far_w/l() for one operand size and stack width, the selector
  in W0, the return address in W1 and the target offset in cpu_state.pc:
  the call call_far_pm_fast() would make at the same level is repeated when
  no debug register is in use, both pushes lie within the SS limits and hit
  their write lookups, the selector's cs_load_cache entry holds
  (build_far_cs_test), and the offset is within the entry's limit; it
  leaves what that call would. Anything else goes to dynarec_call_far_w/l()
  with W0 and W1 as they came. Uses X2-X15 and X17*/
static void
build_call_far_routine(codeblock_t *block, int is32, int stack_32)
{
    const int width = is32 ? 4 : 2;
    uint32_t *miss[FAR_MAX_MISS];
    int       nr_miss = 0;

    host_arm64_LDRB_IMM_W(block, REG_W2, REG_CPUSTATE, rep_state_offset(&cpu_state.abrt));
    host_arm64_LDRH_IMM(block, REG_W3, REG_CPUSTATE, rep_state_offset(&cpu_state.CR0.w));
    host_arm64_LDRH_IMM(block, REG_W4, REG_CPUSTATE, rep_state_offset(&cpu_state.eflags));
    miss[nr_miss++] = host_arm64_CBNZ_SHORT_(block, REG_W2);
    miss[nr_miss++] = host_arm64_TBZ_SHORT_(block, REG_W3, 0);
    miss[nr_miss++] = host_arm64_TBNZ_SHORT_(block, REG_W4, 1); /*VM_FLAG*/
    host_arm64_MOVX_IMM(block, REG_X2, (uint64_t) &cpu_debug_regs_486);
    host_arm64_LDR_IMM_W(block, REG_W2, REG_X2, 0);
    miss[nr_miss++] = host_arm64_CBNZ_SHORT_(block, REG_W2);
    host_arm64_MOVX_IMM(block, REG_X2, (uint64_t) &stack32);
    host_arm64_LDR_IMM_W(block, REG_W2, REG_X2, 0);
    if (stack_32)
        miss[nr_miss++] = host_arm64_CBZ_SHORT_(block, REG_W2);
    else
        miss[nr_miss++] = host_arm64_CBNZ_SHORT_(block, REG_W2);

    /*W10 = SS base, not the null selector's mark; W6, W7 = the offsets of
      the two pushes*/
    host_arm64_ADDX_IMM(block, REG_X9, REG_CPUSTATE, rep_state_offset(&cpu_state.seg_ss));
    host_arm64_LDR_IMM_W(block, REG_W10, REG_X9, (int) offsetof(x86seg, base));
    host_arm64_CMN_IMM(block, REG_W10, 1);
    miss[nr_miss++] = host_arm64_BEQ_SHORT_(block);
    host_arm64_LDR_IMM_W(block, REG_W11, REG_X9, (int) offsetof(x86seg, limit_low));
    host_arm64_LDR_IMM_W(block, REG_W12, REG_X9, (int) offsetof(x86seg, limit_high));
    if (stack_32) {
        host_arm64_LDR_IMM_W(block, REG_W5, REG_CPUSTATE, rep_state_offset(&ESP));
        host_arm64_SUB_IMM(block, REG_W6, REG_W5, width);
        host_arm64_SUB_IMM(block, REG_W7, REG_W5, 2 * width);
    } else {
        host_arm64_LDRH_IMM(block, REG_W5, REG_CPUSTATE, rep_state_offset(&SP));
        host_arm64_SUB_IMM(block, REG_W6, REG_W5, width);
        host_arm64_AND_IMM(block, REG_W6, REG_W6, 0xffff);
        host_arm64_SUB_IMM(block, REG_W7, REG_W5, 2 * width);
        host_arm64_AND_IMM(block, REG_W7, REG_W7, 0xffff);
    }
    build_far_item_in_limits(block, REG_X6, width, miss, &nr_miss);
    build_far_item_in_limits(block, REG_X7, width, miss, &nr_miss);

    /*X14 and X17 = where the writememw()/writememl() hits store the old CS
      and the return address*/
    host_arm64_ADD_REG(block, REG_W6, REG_W10, REG_W6, 0);
    host_arm64_ADD_REG(block, REG_W7, REG_W10, REG_W7, 0);
    host_arm64_ORR_REG(block, REG_W3, REG_W6, REG_W7, 0);
    host_arm64_TST_IMM(block, REG_W3, width - 1);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);
    host_arm64_MOVX_IMM(block, REG_X8, (uint64_t) writelookup2);
    host_arm64_MOV_REG_LSR(block, REG_W3, REG_W6, 12);
    host_arm64_LDRX_REG_LSL3(block, REG_X14, REG_X8, REG_X3);
    host_arm64_CMNX_IMM(block, REG_X14, 1); /*LOOKUP_INV*/
    miss[nr_miss++] = host_arm64_BEQ_SHORT_(block);
    host_arm64_ADDX_REG_UXTW(block, REG_X14, REG_X14, REG_W6);
    host_arm64_MOV_REG_LSR(block, REG_W3, REG_W7, 12);
    host_arm64_LDRX_REG_LSL3(block, REG_X17, REG_X8, REG_X3);
    host_arm64_CMNX_IMM(block, REG_X17, 1); /*LOOKUP_INV*/
    miss[nr_miss++] = host_arm64_BEQ_SHORT_(block);
    host_arm64_ADDX_REG_UXTW(block, REG_X17, REG_X17, REG_W7);

    /*W13 = the target offset, in the operand size; W15 = CPL*/
    host_arm64_LDR_IMM_W(block, REG_W13, REG_CPUSTATE, rep_state_offset(&cpu_state.pc));
    if (!is32)
        host_arm64_AND_IMM(block, REG_W13, REG_W13, 0xffff);
    host_arm64_LDRB_IMM_W(block, REG_W15, REG_CPUSTATE, rep_state_offset(&cpu_state.seg_cs.access));
    host_arm64_UBFX(block, REG_W15, REG_W15, 5, 2);

    build_far_cs_test(block, REG_W0, REG_W15, miss, &nr_miss);

    /*The offset within the new CS limit*/
    host_arm64_LDR_IMM_W(block, REG_W3, REG_X2, FAR_ENTRY(image) + (int) offsetof(x86seg, limit));
    host_arm64_SUBX_REG(block, REG_X3, REG_X3, REG_X13);
    miss[nr_miss++] = host_arm64_TBNZ_SHORT_(block, REG_X3, 63);

    /*The pushes, the old CS zero-extended*/
    host_arm64_LDRH_IMM(block, REG_W3, REG_CPUSTATE, rep_state_offset(&CS));
    if (is32) {
        host_arm64_STR_IMM_W(block, REG_W3, REG_X14, 0);
        host_arm64_STR_IMM_W(block, REG_W1, REG_X17, 0);
    } else {
        host_arm64_STRH_IMM(block, REG_W3, REG_X14, 0);
        host_arm64_STRH_IMM(block, REG_W1, REG_X17, 0);
    }

    host_arm64_STR_IMM_W(block, REG_W13, REG_CPUSTATE, rep_state_offset(&cpu_state.pc));
    host_arm64_MOVX_IMM(block, REG_X3, (uint64_t) &optype);
    host_arm64_STR_IMM_W(block, REG_WZR, REG_X3, 0);
    host_arm64_MOVX_IMM(block, REG_X3, (uint64_t) &cgate16);
    host_arm64_STR_IMM_W(block, REG_WZR, REG_X3, 0);
    host_arm64_MOVX_IMM(block, REG_X3, (uint64_t) &cgate32);
    host_arm64_STR_IMM_W(block, REG_WZR, REG_X3, 0);
    host_arm64_MOVX_IMM(block, REG_X3, (uint64_t) &cgate_task);
    host_arm64_STR_IMM_W(block, REG_WZR, REG_X3, 0);
    host_arm64_MOVX_IMM(block, REG_X3, (uint64_t) &call_gate_undo.active);
    host_arm64_STR_IMM_W(block, REG_WZR, REG_X3, 0);
    host_arm64_LDR_IMM_W(block, REG_W4, REG_X2, FAR_ENTRY(addr));
    host_arm64_MOVX_IMM(block, REG_X3, (uint64_t) &call_far_a_addr);
    host_arm64_STR_IMM_W(block, REG_W4, REG_X3, 0);
    host_arm64_LDRH_IMM(block, REG_W4, REG_X2, FAR_ENTRY(desc) + 4);
    host_arm64_MOVX_IMM(block, REG_X3, (uint64_t) &call_far_a_word);
    host_arm64_STRH_IMM(block, REG_W4, REG_X3, 0);
    host_arm64_MOVX_IMM(block, REG_X3, (uint64_t) &call_far_a_pending);
    host_arm64_STR_IMM_W(block, REG_WZR, REG_X3, 0);
    build_far_cs_load(block, REG_W15);
    host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) &timing_call_pm);
    host_arm64_LDR_IMM_W(block, REG_W7, REG_X6, 0);
    host_arm64_LDR_IMM_W(block, REG_W8, REG_CPUSTATE, rep_state_offset(&cpu_state._cycles));
    host_arm64_SUB_REG(block, REG_W8, REG_W8, REG_W7, 0);
    host_arm64_STR_IMM_W(block, REG_W8, REG_CPUSTATE, rep_state_offset(&cpu_state._cycles));
    host_arm64_MOVX_IMM(block, REG_X6, (uint64_t) &oldss);
    host_arm64_STR_IMM_W(block, REG_W10, REG_X6, 0);
    if (stack_32) {
        host_arm64_LDR_IMM_W(block, REG_W3, REG_CPUSTATE, rep_state_offset(&ESP));
        host_arm64_SUB_IMM(block, REG_W3, REG_W3, 2 * width);
        host_arm64_STR_IMM_W(block, REG_W3, REG_CPUSTATE, rep_state_offset(&ESP));
    } else {
        host_arm64_LDRH_IMM(block, REG_W3, REG_CPUSTATE, rep_state_offset(&SP));
        host_arm64_SUB_IMM(block, REG_W3, REG_W3, 2 * width);
        host_arm64_STRH_IMM(block, REG_W3, REG_CPUSTATE, rep_state_offset(&SP));
    }
    host_arm64_RET(block, REG_X30);

    if (nr_miss > FAR_MAX_MISS)
        fatal("build_call_far_routine - too many miss branches\n");
    for (int c = 0; c < nr_miss; c++)
        host_arm64_short_branch_set_offset(miss[c], &block_write_data[block_pos]);
    host_arm64_jump(block, (uintptr_t) (is32 ? dynarec_call_far_l : dynarec_call_far_w));
}

#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
#        define LINK_SLOT(field) ((int) offsetof(codegen_link_slot_t, field))
#        define LINK_MAX_MISS    32

/*The globals the link routine reads and writes, addressed from the PC when
  they are within ADRP's reach of the routine (every global in one page
  window, decided once when the routine is built), else loaded from a pool
  of addresses after the routine's code: one instruction each, whatever the
  address, so the routine fits its allocator block either way.*/
static const void *const link_globals[] = {
    &cpu_events, &nmi_enable, &nmi_mask, &cpu_cur_status, &tsc, &tsc_old, &cycles_old, &timer_target,
    &get_phys_virt, &get_phys_phys, &oldcs, &oldcpl, &cpu_fetch_device, &rammask, readlookup2, &ram,
    &codegen_link_epoch, &mem_exec_epoch
};
static int link_adrp;

/*The globals of the hit path, whose pages (or, from the pool, addresses)
  are loaded once into registers no block keeps anything in across its
  exit: everything is written back before the branch here, the next block
  starts with no register allocated, and a miss restores them from the
  frame*/
static const void *const link_hit_globals[] = {
    &cpu_events, &cpu_cur_status, &tsc, &tsc_old, &cycles_old, &timer_target,
    &get_phys_virt, &get_phys_phys, &oldcs, &oldcpl, &cpu_fetch_device, &codegen_link_epoch, &mem_exec_epoch
};
static const int link_base_regs[] = { REG_X19, REG_X20, REG_X21, REG_X22, REG_X23, REG_X24, REG_X25, REG_X26, REG_X27, REG_X28 };
#        define LINK_MAX_BASES ((int) (sizeof(link_base_regs) / sizeof(link_base_regs[0])))
static uintptr_t link_base_key[LINK_MAX_BASES];
static int       link_base_nr;

#        define LINK_MAX_POOL 32
static uint32_t   *link_pool_ref[LINK_MAX_POOL];
static const void *link_pool_ptr[LINK_MAX_POOL];
static int         link_pool_nr;

/*X<reg> = the page of ptr (ADRP) or ptr itself; returns the offset the load
  or store adds to it*/
static int
link_addr(codeblock_t *block, int reg, const void *ptr)
{
    if (link_adrp) {
        host_arm64_ADRP(block, reg, (uintptr_t) ptr);
        return (int) ((uintptr_t) ptr & 0xfff);
    }
    if (link_pool_nr >= LINK_MAX_POOL)
        fatal("build_link_routine - too many pooled addresses\n");
    host_arm64_LDR_LITERAL_X(block, reg, 0);
    link_pool_ref[link_pool_nr] = (uint32_t *) &block_write_data[block_pos - 4];
    link_pool_ptr[link_pool_nr++] = ptr;
    return 0;
}

/*The pool, after the routine's code and in its allocator block: one 8-byte
  entry per address, and every load pointed at its entry*/
static void
link_pool_emit(void)
{
    uint8_t *entry[LINK_MAX_POOL];

    block_pos = (block_pos + 7) & ~7;
    for (int c = 0; c < link_pool_nr; c++) {
        const uint64_t addr = (uintptr_t) link_pool_ptr[c];
        int            d;

        for (d = 0; d < c; d++) {
            if (link_pool_ptr[d] == link_pool_ptr[c])
                break;
        }
        if (d < c) {
            entry[c] = entry[d];
            continue;
        }
        if (block_pos + 8 > BLOCK_MAX)
            fatal("build_link_routine - address pool does not fit in the allocator block\n");
        entry[c] = &block_write_data[block_pos];
        memcpy(entry[c], &addr, 8);
        block_pos += 8;
    }
    for (int c = 0; c < link_pool_nr; c++)
        host_arm64_short_branch_set_offset(link_pool_ref[c], entry[c]);
}

/*X<reg> = ptr itself*/
static void
link_addr_exact(codeblock_t *block, int reg, const void *ptr)
{
    int offset = link_addr(block, reg, ptr);

    if (offset)
        host_arm64_ADDX_IMM(block, reg, reg, offset);
}

static uintptr_t
link_base_of(const void *ptr)
{
    return link_adrp ? ((uintptr_t) ptr & ~(uintptr_t) 0xfff) : (uintptr_t) ptr;
}

/*One base register per page (or pooled address) of link_hit_globals, while
  registers last*/
static void
link_bases_load(codeblock_t *block)
{
    link_base_nr = 0;
    for (size_t c = 0; c < sizeof(link_hit_globals) / sizeof(link_hit_globals[0]); c++) {
        const uintptr_t key = link_base_of(link_hit_globals[c]);
        int             d;

        for (d = 0; d < link_base_nr; d++) {
            if (link_base_key[d] == key)
                break;
        }
        if ((d < link_base_nr) || (link_base_nr == LINK_MAX_BASES))
            continue;
        link_base_key[link_base_nr] = key;
        (void) link_addr(block, link_base_regs[link_base_nr], link_hit_globals[c]);
        link_base_nr++;
    }
}

/*The register to address ptr from, and in *offset what to add: a base
  register if ptr's page has one, else X<reg> loaded as link_addr() does*/
static int
link_base(codeblock_t *block, int reg, const void *ptr, int *offset)
{
    const uintptr_t key = link_base_of(ptr);

    for (int d = 0; d < link_base_nr; d++) {
        if (link_base_key[d] == key) {
            *offset = link_adrp ? (int) ((uintptr_t) ptr & 0xfff) : 0;
            return link_base_regs[d];
        }
    }
    *offset = link_addr(block, reg, ptr);
    return reg;
}

/*The event flags are read as two 64-bit words and OR-ed into one test;
  halted is the top half of the last word and is shifted out of it*/
_Static_assert(offsetof(cpu_events_t, flush_pending) == 4 && offsetof(cpu_events_t, init) == 8
                   && offsetof(cpu_events_t, ne) == 12 && offsetof(cpu_events_t, force_interpreter) == 16
                   && offsetof(cpu_events_t, override_dynarec) == 20 && offsetof(cpu_events_t, dr_armed) == 24
                   && offsetof(cpu_events_t, halted) == 28 && offsetof(cpu_events_t, stpclk) == 48
                   && offsetof(cpu_events_t, throttle_run) == 52 && sizeof(cpu_events_t) == 56,
               "cpu_events is loaded as two pairs of 64-bit words");

/*Fields the routine loads together, with LDP or one wider load*/
_Static_assert(offsetof(codegen_link_slot_t, exit_cs) == offsetof(codegen_link_slot_t, exit_pc) + 4
                   && offsetof(codegen_link_slot_t, entry) == offsetof(codegen_link_slot_t, exit_pc) + 8,
               "exit_pc/exit_cs and entry are loaded as one pair");
_Static_assert(offsetof(codegen_link_slot_t, status) == offsetof(codegen_link_slot_t, gen) + 4
                   && offsetof(codegen_link_slot_t, npxc) == offsetof(codegen_link_slot_t, gen) + 6,
               "gen and status/npxc are loaded as one pair");
_Static_assert(offsetof(codegen_link_slot_t, phys_page) == offsetof(codegen_link_slot_t, cr0_bits) + 8
                   && !(offsetof(codegen_link_slot_t, cr0_bits) & 7),
               "cr0_bits and phys_page are the low halves of one pair");
_Static_assert(offsetof(codegen_link_slot_t, xlat_val) == offsetof(codegen_link_slot_t, xlat) + 8
                   && offsetof(codegen_link_slot_t, dirty_mask) == offsetof(codegen_link_slot_t, page_mask) + 8,
               "pointer fields loaded as pairs");
_Static_assert(offsetof(codegen_link_slot_t, top_mask) == offsetof(codegen_link_slot_t, block_nr) + 2
                   && offsetof(codegen_link_slot_t, top) == offsetof(codegen_link_slot_t, block_nr) + 3
                   && offsetof(codegen_link_slot_t, two_page) == offsetof(codegen_link_slot_t, block_nr) + 4
                   && !(offsetof(codegen_link_slot_t, block_nr) & 7),
               "block_nr, top_mask, top and two_page are loaded as one 64-bit word");
_Static_assert(offsetof(cpu_state_t, _smi_line) == offsetof(cpu_state_t, abrt) + 1
                   && offsetof(cpu_state_t, _cycles) == offsetof(cpu_state_t, abrt) + 2
                   && !((offsetof(cpu_state_t, abrt) - 2) & 3),
               "abrt and smi_line are the top half of the word loaded with _cycles");
_Static_assert(offsetof(cpu_state_t, flags) == offsetof(cpu_state_t, CR0) + 4 && !(offsetof(cpu_state_t, CR0) & 7),
               "CR0 and flags are loaded as one 64-bit word");
_Static_assert(offsetof(x86seg, seg) == offsetof(x86seg, access) + 2 && !(offsetof(cpu_state_t, seg_cs.access) & 3),
               "CS access and selector are loaded as one word");
_Static_assert(T_FLAG == (1 << 8) && I_FLAG == (1 << 9) && CODEBLOCK_BYTE_MASK == (1 << 5), "flag bits tested by number");
_Static_assert(BLOCK_SIZE <= 0x10000, "block numbers and codeblock_hash entries are compared as 16 bits");

/*Entered by a branch from the end of a block, with X0 = the block's slot
  pair and X29 = &cpu_state. Repeats what exec386_dynarec() and
  exec386_dynarec_dyn() do between that block and the next one, assuming
  nothing in that stretch has anything to do: if any check fails it returns
  to C exactly as the block's own epilogue did, before any store. On a hit
  it does the stores the C loop would have done and jumps to the next
  block's link entry, which runs on the frame this block's prologue built.

  Globals are addressed from the PC (link_addr), the hit path's from base
  registers loaded once (link_bases_load()), so no load is spent on an
  address. On a hit the routine is limited by how many instructions and
  stores it issues; its loads are nearly free, and are paired wherever the
  layout allows.*/
static void
build_link_routine(codeblock_t *block)
{
    uint8_t  *start_data;
    uint32_t *miss[LINK_MAX_MISS];
    int       nr_miss = 0;
    uint32_t *key_miss;
    uint32_t *nmi_set;
    uint32_t *nmi_ok;
    uint32_t *irq_ok;
    uint32_t *used_set;
    uint32_t *gen_check;
    uint32_t *run_left;
    uint32_t *uncached;
    uint32_t *no_paging;
    uint32_t *cached;
    uint32_t *two_page;
    uint32_t *one_page;
    uint32_t *byte_mask;
    uint32_t *no_paging_2;
    uint32_t *chk_none;
    uint8_t  *nmi_done;
    uint8_t  *irq_done;
    uint8_t  *gen_done;
    uint8_t  *xlat_done;
    uint8_t  *two_page_done;
    uint8_t  *xlat_2_done;
    uint8_t  *miss_dest;
    int       off_tsc;
    int       off_tsc_old;
    int       off_cycles_old;
    int       off_virt;
    int       off_phys;
    int       off_events;
    int       offset;
    int       base;
    int       base_tsc;
    int       base_tsc_old;
    int       base_cycles_old;
    int       base_virt;
    int       base_phys;

    /*Start a fresh allocator block, so nothing below is split across two*/
    codegen_alloc(block, BLOCK_MAX - 4);
    start_data = block_write_data;

    link_adrp = 1;
    for (size_t c = 0; c < sizeof(link_globals) / sizeof(link_globals[0]); c++) {
        if (!host_arm64_ADRP_in_range((uintptr_t) link_globals[c] - 0x1000)
            || !host_arm64_ADRP_in_range((uintptr_t) link_globals[c] + 0x1000))
            link_adrp = 0;
    }
    link_pool_nr = 0;

    codegen_link_rout = &block_write_data[block_pos];

    /*X1 = the exit's slot, whose exit_pc and exit_cs must match cpu_state.pc
      and the CS base and whose entry must be set; X15 = its entry;
      W2 = cs + pc*/
    host_arm64_LDR_IMM_W(block, REG_W2, REG_CPUSTATE, rep_state_offset(&cpu_state.pc));
    host_arm64_LDR_IMM_W(block, REG_W3, REG_CPUSTATE, rep_state_offset(&cpu_state.seg_cs.base));
    host_arm64_LDP_IMM_X(block, REG_X5, REG_X15, REG_X0, LINK_SLOT(exit_pc));
    host_arm64_ORRX_REG(block, REG_X4, REG_X2, REG_X3, 32);
    host_arm64_ADD_REG(block, REG_W2, REG_W2, REG_W3, 0);
    host_arm64_MOVX_REG(block, REG_X1, REG_X0, 0);
    host_arm64_CMPX_REG(block, REG_X5, REG_X4);
    key_miss        = host_arm64_BNE_SHORT_(block);
    link_set_return = &block_write_data[block_pos];
    link_bases_load(block);
    miss[nr_miss++] = host_arm64_CBZ_SHORT_(block, REG_X15);

    /*Check that the target is unchanged. X16 = the target block, W5 = the slot's gen, W6 = its status | npxc << 16*/
    host_arm64_LDR_IMM_X(block, REG_X16, REG_X1, LINK_SLOT(block));
    host_arm64_LDP_IMM_W(block, REG_W5, REG_W6, REG_X1, LINK_SLOT(gen));
    base = link_base(block, REG_X3, &codegen_link_epoch, &offset);
    host_arm64_LDR_IMM_W(block, REG_W3, base, offset);
    host_arm64_LDR_IMM_W(block, REG_W4, REG_X1, LINK_SLOT(epoch));
    host_arm64_CMP_REG(block, REG_W3, REG_W4);
    gen_check = host_arm64_BNE_SHORT_(block);
    gen_done  = &block_write_data[block_pos];

    /*Nothing pending for the loop, and the loop would pick the recompiler.
      An armed debug breakpoint is a miss, so the loop makes its per-block
      check (dr_blocks_cache()). The seven event flags are the two pairs
      loaded from cpu_events, with halted shifted out of the last word;
      W7 = abrt and smi_line in its top half, W14 = cycles, W12 = nmi,
      W17 = irq. Clock control (stpclk and throttle_run, X10) is a miss too:
      the loop stops the processor or stalls it after each block while it
      is on, and a P_LVL2/P_LVL3 read by INS does not end its block*/
    host_arm64_LDP_IMM_W(block, REG_W7, REG_W14, REG_CPUSTATE, rep_state_offset(&cpu_state.abrt) - 2);
    base = link_base(block, REG_X9, &cpu_events, &off_events);
    /*ADDX_IMM emits nothing for an offset of 0*/
    if (off_events)
        host_arm64_ADDX_IMM(block, REG_X9, base, off_events);
    else if (base != REG_X9)
        host_arm64_MOVX_REG(block, REG_X9, base, 0);
    host_arm64_LDP_IMM_X(block, REG_X3, REG_X4, REG_X9, 0);
    host_arm64_LDP_IMM_X(block, REG_X5, REG_X8, REG_X9, 16);
    host_arm64_LDR_IMM_W(block, REG_W12, REG_X9, offsetof(cpu_events_t, nmi_req));
    host_arm64_LDRB_IMM_W(block, REG_W17, REG_X9, offsetof(cpu_events_t, irq));
    host_arm64_LDR_IMM_X(block, REG_X10, REG_X9, offsetof(cpu_events_t, stpclk));
    host_arm64_AND_IMM(block, REG_W7, REG_W7, 0xffff0000);
    host_arm64_ORRX_REG(block, REG_X3, REG_X3, REG_X10, 0);
    host_arm64_ORRX_REG(block, REG_X3, REG_X3, REG_X4, 0);
    host_arm64_ORRX_REG(block, REG_X5, REG_X5, REG_X7, 0);
    host_arm64_ORRX_REG(block, REG_X3, REG_X3, REG_X8, 32);
    host_arm64_ORRX_REG(block, REG_X3, REG_X3, REG_X5, 0);
    miss[nr_miss++] = host_arm64_CBNZ_SHORT_(block, REG_X3);

    /*NMI_TAKEABLE(): nmi here, the rest out of line*/
    nmi_set  = host_arm64_CBNZ_SHORT_(block, REG_W12);
    nmi_done = &block_write_data[block_pos];

    /*Trap flag, and an interrupt the loop would take. The loop looks for
      one only while irq (0 or 1) is set, so with IF set that is a miss;
      with IF clear it takes none. X13 = CR0 | flags << 32*/
    host_arm64_LDR_IMM_X(block, REG_X13, REG_CPUSTATE, rep_state_offset(&cpu_state.CR0.l));
    miss[nr_miss++] = host_arm64_TBNZ_SHORT_(block, REG_X13, 32 + 8);
    irq_ok          = host_arm64_TBZ_SHORT_(block, REG_X13, 32 + 9);
    miss[nr_miss++] = host_arm64_CBNZ_SHORT_(block, REG_W17);
    irq_done        = &block_write_data[block_pos];
    host_arm64_short_branch_set_offset(irq_ok, irq_done);

    /*Check the status bits and FPU classes against W6.*/
    base = link_base(block, REG_X4, &cpu_cur_status, &offset);
    host_arm64_LDRH_IMM(block, REG_W4, base, offset);
    host_arm64_LDRH_IMM(block, REG_W5, REG_CPUSTATE, rep_state_offset(&cpu_state.npxc));
    host_arm64_AND_IMM(block, REG_W7, REG_W5, 0x300);
    host_arm64_ADD_IMM(block, REG_W7, REG_W7, 0x300); /*bit 10 set for any precision but 24-bit*/
    host_arm64_AND_IMM(block, REG_W7, REG_W7, 0x400);
    host_arm64_AND_IMM(block, REG_W5, REG_W5, 0xc00);
    host_arm64_ADD_IMM(block, REG_W5, REG_W5, 0xc00); /*bit 12 set for any rounding but nearest*/
    host_arm64_AND_IMM(block, REG_W5, REG_W5, 0x1000);
    host_arm64_ORR_REG(block, REG_W5, REG_W5, REG_W7, 0);
    host_arm64_ORR_REG(block, REG_W4, REG_W4, REG_W5, 16);
    host_arm64_EOR_REG(block, REG_W4, REG_W4, REG_W6, 0);
    host_arm64_TST_IMM(block, REG_W4, ~(uint32_t) (CPU_STATUS_FPU_PC24 | CPU_STATUS_FPU_RC_NZ));
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);

    /*The TSC. If it moved, update_tsc() ran inside the block and the C loop
      does the rest of that arithmetic. X11 = new tsc; the registers that
      address tsc, tsc_old and cycles_old are kept for the stores*/
    base_tsc        = link_base(block, REG_X3, &tsc, &off_tsc);
    base_tsc_old    = link_base(block, REG_X4, &tsc_old, &off_tsc_old);
    base_cycles_old = link_base(block, REG_X5, &cycles_old, &off_cycles_old);
    host_arm64_LDR_IMM_X(block, REG_X11, base_tsc, off_tsc);
    host_arm64_LDR_IMM_X(block, REG_X7, base_tsc_old, off_tsc_old);
    host_arm64_CMPX_REG(block, REG_X11, REG_X7);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);
    host_arm64_LDR_IMM_W(block, REG_W7, base_cycles_old, off_cycles_old);
    host_arm64_SUB_REG(block, REG_W7, REG_W7, REG_W14, 0);
    host_arm64_CMP_IMM(block, REG_W7, 0);
    miss[nr_miss++] = host_arm64_BLE_SHORT_(block);
    host_arm64_ADDX_REG_UXTW(block, REG_X11, REG_X11, REG_W7);
    /*No timer due at the new TSC*/
    base = link_base(block, REG_X6, &timer_target, &offset);
    host_arm64_LDR_IMM_X(block, REG_X7, base, offset);
    host_arm64_SUBX_REG(block, REG_X7, REG_X7, REG_X11);
    host_arm64_CMPX_IMM(block, REG_X7, 0);
    miss[nr_miss++] = host_arm64_BLE_SHORT_(block);
    /*Slice not used up*/
    host_arm64_CMP_IMM(block, REG_W14, 0);
    miss[nr_miss++] = host_arm64_BLE_SHORT_(block);

    /*Paging and cache-disable bits as when the slot was filled. W9 = them,
      W12 = phys_page (the upper halves hold virt and rammask)*/
    host_arm64_LDP_IMM_X(block, REG_X9, REG_X12, REG_X1, LINK_SLOT(cr0_bits));
    host_arm64_AND_IMM(block, REG_W10, REG_W13, 0xc0000000);
    host_arm64_CMP_REG(block, REG_W10, REG_W9);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);

    /*get_phys(cs + pc) gives phys_page. The registers that address
      get_phys_virt and get_phys_phys are kept for the stores; W8 = nonzero
      if get_phys() would miss its cache*/
    base_virt = link_base(block, REG_X6, &get_phys_virt, &off_virt);
    base_phys = link_base(block, REG_X7, &get_phys_phys, &off_phys);
    host_arm64_LDR_IMM_W(block, REG_W8, base_virt, off_virt);
    host_arm64_EOR_REG(block, REG_W8, REG_W8, REG_W2, 0);
    host_arm64_ANDS_IMM(block, REG_W8, REG_W8, 0xfffff000);
    uncached = host_arm64_BNE_SHORT_(block);
    host_arm64_LDR_IMM_W(block, REG_W10, base_phys, off_phys);
    host_arm64_CMP_REG(block, REG_W10, REG_W12);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);
    xlat_done = &block_write_data[block_pos];
    /*Check that the page still has code memory.*/
    host_arm64_LDR_IMM_W(block, REG_W10, REG_X1, LINK_SLOT(exec_epoch));
    base = link_base(block, REG_X13, &mem_exec_epoch, &offset);
    host_arm64_LDR_IMM_W(block, REG_W13, base, offset);
    host_arm64_CMP_REG(block, REG_W10, REG_W13);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);

    /*Check the target's dirty and page masks. X9 = block_nr | top_mask << 16 | top << 24 | two_page << 32, X10 =
      the slot's page_mask*/
    host_arm64_LDR_IMM_X(block, REG_X9, REG_X1, LINK_SLOT(block_nr));
    host_arm64_LDP_IMM_X(block, REG_X10, REG_X13, REG_X1, LINK_SLOT(page_mask));
    host_arm64_LDR_IMM_X(block, REG_X13, REG_X13, 0);
    host_arm64_TSTX_REG(block, REG_X13, REG_X10);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);
    /*Check the chunks' dirty words of a target with an entry check.*/
    host_arm64_LDR_IMM_X(block, REG_X13, REG_X1, LINK_SLOT(chk_dirty));
    chk_none = host_arm64_CBZ_SHORT_(block, REG_X13);
    host_arm64_LDR_IMM_X(block, REG_X17, REG_X13, 0);
    host_arm64_TSTX_REG(block, REG_X17, REG_X10);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);
    host_arm64_LDR_IMM_X(block, REG_X10, REG_X16, offsetof(codeblock_t, page_mask2));
    host_arm64_LDR_IMM_X(block, REG_X17, REG_X13, 8);
    host_arm64_TSTX_REG(block, REG_X17, REG_X10);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);
    host_arm64_short_branch_set_offset(chk_none, &block_write_data[block_pos]);
    host_arm64_LDR_IMM_W(block, REG_W10, REG_CPUSTATE, rep_state_offset(&cpu_state.TOP));
    host_arm64_UBFX(block, REG_W13, REG_W9, 16, 8);
    host_arm64_AND_REG(block, REG_W10, REG_W10, REG_W13, 0);
    host_arm64_UBFX(block, REG_W13, REG_W9, 24, 8);
    host_arm64_CMP_REG(block, REG_W10, REG_W13);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);
    two_page      = host_arm64_TBNZ_SHORT_(block, REG_X9, 32);
    two_page_done = &block_write_data[block_pos];

    /*Every check passed: the C loop's stores, then the next block. W10 =
      CS access | selector << 16*/
    host_arm64_STR_IMM_Q(block, REG_X11, base_tsc, off_tsc);
    host_arm64_STR_IMM_Q(block, REG_X11, base_tsc_old, off_tsc_old);
    host_arm64_STR_IMM_W(block, REG_W14, base_cycles_old, off_cycles_old);
    host_arm64_LDR_IMM_W(block, REG_W10, REG_CPUSTATE, rep_state_offset(&cpu_state.seg_cs.access));
    base = link_base(block, REG_X3, &oldcs, &offset);
    host_arm64_UBFX(block, REG_W13, REG_W10, 16, 16);
    host_arm64_STRH_IMM(block, REG_W13, base, offset);
    base = link_base(block, REG_X4, &oldcpl, &offset);
    host_arm64_UBFX(block, REG_W10, REG_W10, 5, 2);
    host_arm64_STR_IMM_W(block, REG_W10, base, offset);
    /*get_phys() only writes its cache when it misses*/
    cached = host_arm64_CBZ_SHORT_(block, REG_W8);
    host_arm64_STR_IMM_W(block, REG_W2, base_virt, off_virt);
    host_arm64_STR_IMM_W(block, REG_W12, base_phys, off_phys);
    host_arm64_short_branch_set_offset(cached, &block_write_data[block_pos]);
    /*cpu_fetch_device and cpu_halted, cleared as the C loop does*/
    base = link_base(block, REG_X3, &cpu_fetch_device, &offset);
    host_arm64_STR_IMM_W(block, REG_WZR, base, offset);
    base = link_base(block, REG_X4, &cpu_events, &offset);
    host_arm64_STR_IMM_W(block, REG_WZR, base, offset + offsetof(cpu_events_t, halted));
    /*Mark the target used. W3 = codegen_link_epoch*/
    base = link_base(block, REG_X3, &codegen_link_epoch, &offset);
    host_arm64_LDR_IMM_W(block, REG_W3, base, offset);
    host_arm64_LDR_IMM_W(block, REG_W4, REG_X1, LINK_SLOT(epoch));
    host_arm64_CMP_REG(block, REG_W3, REG_W4);
    host_arm64_MOVZ_IMM(block, REG_W4, 1);
    host_arm64_STRB_IMM(block, REG_W4, REG_X16, offsetof(codeblock_t, used));
    used_set = host_arm64_BNE_SHORT_(block);
    host_arm64_BR(block, REG_X15);

    /*Miss: the block's own epilogue, X0 still the slots. codegen_exit_rout
      past its X0 = 0 is that epilogue.*/
    miss_dest = &block_write_data[block_pos];
    host_arm64_B(block, codegen_link_miss_rout);

    /*Key mismatch: the slot's set (build_link_set_routine), in another
      allocator block*/
    host_arm64_short_branch_set_offset(key_miss, &block_write_data[block_pos]);
    link_set_branch = host_arm64_B_(block);

    /*nmi set: miss if nmi_mask, or bit 1 (an NMI from the local APIC, not
      gated by port 70h), and nmi_enable too. W12 = nmi*/
    host_arm64_short_branch_set_offset(nmi_set, &block_write_data[block_pos]);
    host_arm64_AND_IMM(block, REG_W3, REG_W12, 2);
    offset = link_addr(block, REG_X5, &nmi_mask);
    host_arm64_LDR_IMM_W(block, REG_W5, REG_X5, offset);
    host_arm64_ORR_REG(block, REG_W3, REG_W3, REG_W5, 0);
    nmi_ok = host_arm64_CBZ_SHORT_(block, REG_W3);
    host_arm64_short_branch_set_offset(nmi_ok, nmi_done);
    offset = link_addr(block, REG_X3, &nmi_enable);
    host_arm64_LDR_IMM_W(block, REG_W3, REG_X3, offset);
    miss[nr_miss++] = host_arm64_CBNZ_SHORT_(block, REG_W3);
    host_arm64_B(block, nmi_done);

    /*Epoch stale: check the target's link_gen. X16 = the target block, W5 = the slot's gen*/
    host_arm64_short_branch_set_offset(gen_check, &block_write_data[block_pos]);
    host_arm64_LDR_IMM_W(block, REG_W4, REG_X16, offsetof(codeblock_t, link_gen));
    host_arm64_CMP_REG(block, REG_W4, REG_W5);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);
    host_arm64_B(block, gen_done);

    /*Epoch stale: update runs_left and the slot's epoch. X16 = the target block, W3 = codegen_link_epoch*/
    host_arm64_short_branch_set_offset(used_set, &block_write_data[block_pos]);
    host_arm64_LDRB_IMM_W(block, REG_W4, REG_X16, offsetof(codeblock_t, runs_left));
    host_arm64_MOV_REG_LSR(block, REG_W4, REG_W4, 1);
    host_arm64_STRB_IMM(block, REG_W4, REG_X16, offsetof(codeblock_t, runs_left));
    run_left = host_arm64_CBNZ_SHORT_(block, REG_W4);
    host_arm64_STR_IMM_W(block, REG_W3, REG_X1, LINK_SLOT(epoch));
    host_arm64_short_branch_set_offset(run_left, &block_write_data[block_pos]);
    host_arm64_BR(block, REG_X15);

    /*get_phys() cache miss: it would store the full address in
      get_phys_virt, and translate through readlookup2[] with paging on or
      through rammask with paging off*/
    host_arm64_short_branch_set_offset(uncached, &block_write_data[block_pos]);
    no_paging = host_arm64_TBZ_SHORT_(block, REG_W9, 31);
    host_arm64_LDP_IMM_X(block, REG_X10, REG_X13, REG_X1, LINK_SLOT(xlat));
    host_arm64_LDR_IMM_X(block, REG_X10, REG_X10, 0);
    host_arm64_CMPX_REG(block, REG_X10, REG_X13);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);
    host_arm64_B(block, xlat_done);
    host_arm64_short_branch_set_offset(no_paging, &block_write_data[block_pos]);
    offset = link_addr(block, REG_X10, &rammask);
    host_arm64_LDR_IMM_W(block, REG_W10, REG_X10, offset);
    host_arm64_LDR_IMM_W(block, REG_W13, REG_X1, LINK_SLOT(rammask));
    host_arm64_CMP_REG(block, REG_W10, REG_W13);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);
    host_arm64_B(block, xlat_done);

    /*Target spans two pages: the second page's dirty mask, and its page from
      get_phys_noabrt() at the address the C loop takes from the block's pc,
      against phys_2. The block's own fields are read as the C loop reads
      them. A readlookup2[] miss would make get_phys_noabrt() walk the page
      tables, so it is a miss here. X9 = the block, W10 = the address,
      W13 = its physical address*/
    host_arm64_short_branch_set_offset(two_page, &block_write_data[block_pos]);
    host_arm64_LDR_IMM_X(block, REG_X9, REG_X1, LINK_SLOT(block));
    host_arm64_LDR_IMM_X(block, REG_X10, REG_X9, offsetof(codeblock_t, page_mask2));
    one_page = host_arm64_CBZ_SHORT_(block, REG_X10);
    host_arm64_short_branch_set_offset(one_page, two_page_done);
    host_arm64_LDR_IMM_X(block, REG_X13, REG_X9, offsetof(codeblock_t, dirty_mask2));
    host_arm64_LDR_IMM_X(block, REG_X13, REG_X13, 0);
    host_arm64_TSTX_REG(block, REG_X13, REG_X10);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);
    host_arm64_LDR_IMM_W(block, REG_W10, REG_X9, offsetof(codeblock_t, pc));
    host_arm64_LDRH_IMM(block, REG_W13, REG_X9, offsetof(codeblock_t, flags));
    host_arm64_ADD_IMM(block, REG_W10, REG_W10, 0x400);
    byte_mask = host_arm64_TBZ_SHORT_(block, REG_W13, 5);
    host_arm64_SUB_IMM(block, REG_W10, REG_W10, 0x400 - 0x40);
    host_arm64_short_branch_set_offset(byte_mask, &block_write_data[block_pos]);
    host_arm64_LDR_IMM_W(block, REG_W13, REG_X1, LINK_SLOT(cr0_bits));
    no_paging_2 = host_arm64_TBZ_SHORT_(block, REG_W13, 31);
    link_addr_exact(block, REG_X13, readlookup2);
    host_arm64_UBFX(block, REG_W17, REG_W10, 12, 20);
    host_arm64_LDRX_REG_LSL3(block, REG_X13, REG_X13, REG_X17);
    host_arm64_CMN_IMM(block, REG_W13, 1);
    miss[nr_miss++] = host_arm64_BEQ_SHORT_(block);
    offset = link_addr(block, REG_X17, &ram);
    host_arm64_LDR_IMM_X(block, REG_X17, REG_X17, offset);
    host_arm64_ADDX_REG_UXTW(block, REG_X13, REG_X13, REG_W10);
    host_arm64_SUBX_REG(block, REG_X13, REG_X13, REG_X17);
    xlat_2_done = &block_write_data[block_pos];
    host_arm64_LDR_IMM_W(block, REG_W17, REG_X9, offsetof(codeblock_t, phys_2));
    host_arm64_EOR_REG(block, REG_W17, REG_W17, REG_W13, 0);
    host_arm64_TST_IMM(block, REG_W17, 0xfffff000);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);
    host_arm64_B(block, two_page_done);
    host_arm64_short_branch_set_offset(no_paging_2, &block_write_data[block_pos]);
    offset = link_addr(block, REG_X17, &rammask);
    host_arm64_LDR_IMM_W(block, REG_W17, REG_X17, offset);
    host_arm64_AND_REG(block, REG_W13, REG_W10, REG_W17, 0);
    host_arm64_B(block, xlat_2_done);

    if (link_pool_nr)
        link_pool_emit();

    if (nr_miss > LINK_MAX_MISS)
        fatal("build_link_routine - too many miss branches\n");
    if (block_write_data != start_data)
        fatal("build_link_routine - routine does not fit in one allocator block\n");
    for (int c = 0; c < nr_miss; c++)
        host_arm64_short_branch_set_offset(miss[c], miss_dest);
}

/*Emits the checks and stores shared by all direct exits. X0 = the slot, X15 = the target's link entry, X16 = the
  target block.*/
static void
link_tail_emit(codeblock_t *block, int ret)
{
    uint32_t *miss[8];
    int       nr_miss = 0;
    uint32_t *irq_ok;
    int       offset;

    /*Check that the slot still holds the area's record.*/
    host_arm64_LDP_IMM_X(block, REG_X5, REG_X6, REG_X0, LINK_SLOT(exit_pc));
    host_arm64_CMPX_REG(block, REG_X6, REG_X15);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);
    host_arm64_LDR_IMM_X(block, REG_X6, REG_X0, LINK_SLOT(block));
    host_arm64_CMPX_REG(block, REG_X6, REG_X16);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);
    host_arm64_LDR_IMM_W(block, REG_W1, REG_CPUSTATE, rep_state_offset(&cpu_state.pc));
    host_arm64_LDR_IMM_W(block, REG_W2, REG_CPUSTATE, rep_state_offset(&cpu_state.seg_cs.base));
    host_arm64_ORRX_REG(block, REG_X4, REG_X1, REG_X2, 32);
    host_arm64_CMPX_REG(block, REG_X5, REG_X4);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);
    /*Check for an abort, SMI, event or spent slice. W7 = abrt and smi_line, W14 = cycles*/
    host_arm64_LDP_IMM_W(block, REG_W7, REG_W14, REG_CPUSTATE, rep_state_offset(&cpu_state.abrt) - 2);
    link_addr_exact(block, REG_X9, &cpu_events);
    host_arm64_LDP_IMM_X(block, REG_X3, REG_X4, REG_X9, 0);
    host_arm64_LDP_IMM_X(block, REG_X5, REG_X8, REG_X9, 16);
    host_arm64_LDR_IMM_X(block, REG_X10, REG_X9, offsetof(cpu_events_t, stpclk));
    host_arm64_LDR_IMM_W(block, REG_W12, REG_X9, offsetof(cpu_events_t, nmi_req));
    host_arm64_LDRB_IMM_W(block, REG_W17, REG_X9, offsetof(cpu_events_t, irq));
    host_arm64_AND_IMM(block, REG_W7, REG_W7, 0xffff0000);
    host_arm64_ORRX_REG(block, REG_X3, REG_X3, REG_X10, 0);
    host_arm64_ORRX_REG(block, REG_X3, REG_X3, REG_X4, 0);
    host_arm64_ORRX_REG(block, REG_X5, REG_X5, REG_X7, 0);
    host_arm64_ORRX_REG(block, REG_X3, REG_X3, REG_X8, 32);
    host_arm64_ORRX_REG(block, REG_X3, REG_X3, REG_X5, 0);
    host_arm64_ORRX_REG(block, REG_X3, REG_X3, REG_X12, 0);
    miss[nr_miss++] = host_arm64_CBNZ_SHORT_(block, REG_X3);
    /*Trap flag, and irq with IF set. X13 = CR0 | flags << 32*/
    host_arm64_LDR_IMM_X(block, REG_X13, REG_CPUSTATE, rep_state_offset(&cpu_state.CR0.l));
    miss[nr_miss++] = host_arm64_TBNZ_SHORT_(block, REG_X13, 32 + 8);
    irq_ok          = host_arm64_TBZ_SHORT_(block, REG_X13, 32 + 9);
    miss[nr_miss++] = host_arm64_CBNZ_SHORT_(block, REG_W17);
    host_arm64_short_branch_set_offset(irq_ok, &block_write_data[block_pos]);
    /*cycles above the floor, and no mapping change since the loop top*/
    offset = link_addr(block, REG_X3, &codegen_link_floor);
    host_arm64_LDR_IMM_W(block, REG_W3, REG_X3, offset);
    host_arm64_CMP_REG(block, REG_W14, REG_W3);
    miss[nr_miss++] = host_arm64_BLE_SHORT_(block);
    offset = link_addr(block, REG_X3, &mem_map_gen);
    host_arm64_LDR_IMM_W(block, REG_W3, REG_X3, offset);
    offset = link_addr(block, REG_X4, &codegen_link_map_seen);
    host_arm64_LDR_IMM_W(block, REG_W4, REG_X4, offset);
    host_arm64_CMP_REG(block, REG_W3, REG_W4);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(block);
    /*Store oldcs and oldcpl for a return site. W10 = CS access | selector << 16*/
    if (ret) {
        host_arm64_LDR_IMM_W(block, REG_W10, REG_CPUSTATE, rep_state_offset(&cpu_state.seg_cs.access));
        offset = link_addr(block, REG_X3, &oldcs);
        host_arm64_UBFX(block, REG_W13, REG_W10, 16, 16);
        host_arm64_STRH_IMM(block, REG_W13, REG_X3, offset);
        offset = link_addr(block, REG_X4, &oldcpl);
        host_arm64_UBFX(block, REG_W10, REG_W10, 5, 2);
        host_arm64_STR_IMM_W(block, REG_W10, REG_X4, offset);
    }
    /*The loop's other stores, then the target*/
    offset = link_addr(block, REG_X3, &cpu_fetch_device);
    host_arm64_STR_IMM_W(block, REG_WZR, REG_X3, offset);
    host_arm64_STR_IMM_W(block, REG_WZR, REG_X9, offsetof(cpu_events_t, halted));
    host_arm64_MOVZ_IMM(block, REG_W4, 1);
    host_arm64_STRB_IMM(block, REG_W4, REG_X16, offsetof(codeblock_t, used));
#        ifdef USE_DYNAREC_STATS
    /*Count the direct exit under DYNAREC_STATS.*/
    if (dyn_stats_runtime) {
        offset = link_addr(block, REG_X3, &dyn_stats[DYN_ST_LX_DIRECT]);
        host_arm64_LDR_IMM_X(block, REG_X4, REG_X3, offset);
        host_arm64_ADDX_IMM(block, REG_X4, REG_X4, 1);
        host_arm64_STR_IMM_Q(block, REG_X4, REG_X3, offset);
    }
#        endif
    host_arm64_BR(block, REG_X15);

    for (int c = 0; c < nr_miss; c++)
        host_arm64_short_branch_set_offset(miss[c], &block_write_data[block_pos]);
    host_arm64_B(block, codegen_link_rout);
}

/*Both tails in their own allocator block, like the set lookup*/
static void
build_link_tail(codeblock_t *block)
{
    static const void *const tail_globals[] = { &cpu_events, &codegen_link_floor, &mem_map_gen, &codegen_link_map_seen,
                                                &cpu_fetch_device, &oldcs, &oldcpl,
#        ifdef USE_DYNAREC_STATS
                                                &dyn_stats[DYN_ST_LX_DIRECT]
#        endif
    };
    uint8_t                 *start_data;

    codegen_alloc(block, BLOCK_MAX - 4);
    start_data = block_write_data;

    link_adrp = 1;
    for (size_t c = 0; c < sizeof(tail_globals) / sizeof(tail_globals[0]); c++) {
        if (!host_arm64_ADRP_in_range((uintptr_t) tail_globals[c] - 0x1000)
            || !host_arm64_ADRP_in_range((uintptr_t) tail_globals[c] + 0x1000))
            link_adrp = 0;
    }
    link_pool_nr = 0;

    codegen_link_tail = &block_write_data[block_pos];
    link_tail_emit(block, 0);
    codegen_link_tail_ret = &block_write_data[block_pos];
    link_tail_emit(block, 1);

    if (link_pool_nr)
        link_pool_emit();
    if (block_write_data != start_data)
        fatal("build_link_tail - tails do not fit in one allocator block\n");
}

_Static_assert(offsetof(codegen_link_slot_t, set) == 86 && offsetof(codegen_link_slot_t, page_mask) == 88
                   && sizeof(codegen_link_slot_t) == 104 && sizeof(codegen_link_set_t) == 320,
               "the set lookup copies a slot as the words below, and finds a set as 320 * its number");
#        define LINK_SET_E(n) ((int) offsetof(codegen_link_set_t, e[n]))

/*Entered from the link routine when the slot's key does not match, with X0 =
  X1 = the slot, W2 = cs + pc and X4 = pc | cs << 32. If an entry of the
  slot's set holds that key, it becomes the set's most recently used, its
  record and the slot's trade places, and the routine goes on with its
  checks on the slot as if the slot had matched. Otherwise, the block's own
  epilogue, as for any miss.

  The new slot record is stored in pairs where the routine loads pairs, so
  each of the routine's loads reads from one store.*/
static void
build_link_set_routine(codeblock_t *block)
{
    static const void *const set_globals[] = { codegen_link_sets, codegen_link_set_mtf };
    uint8_t                 *start_data;
    uint32_t                *no_set;
    uint32_t                *no_entry;
    uint8_t                 *miss_dest;
    uint8_t                 *rout;

    codegen_alloc(block, BLOCK_MAX - 4);
    start_data = block_write_data;

    link_adrp = 1;
    for (size_t c = 0; c < sizeof(set_globals) / sizeof(set_globals[0]); c++) {
        if (!host_arm64_ADRP_in_range((uintptr_t) set_globals[c] - 0x1000)
            || !host_arm64_ADRP_in_range((uintptr_t) set_globals[c] + 0x1000))
            link_adrp = 0;
    }
    link_pool_nr = 0;

    rout                  = &block_write_data[block_pos];
    codegen_link_set_rout = rout;

    /*X5 = the set*/
    host_arm64_LDRH_IMM(block, REG_W3, REG_X0, LINK_SLOT(set));
    no_set = host_arm64_CBZ_SHORT_(block, REG_W3);
    link_addr_exact(block, REG_X5, codegen_link_sets);
    host_arm64_ADD_REG(block, REG_W3, REG_W3, REG_W3, 2);
    host_arm64_MOV_REG(block, REG_W3, REG_W3, 6);
    host_arm64_ADDX_REG_UXTW(block, REG_X5, REG_X5, REG_W3);

    /*X10 = the entry with the key, or 0; W11 = its number*/
    host_arm64_LDR_IMM_X(block, REG_X6, REG_X5, LINK_SET_E(0) + LINK_SLOT(exit_pc));
    host_arm64_LDR_IMM_X(block, REG_X7, REG_X5, LINK_SET_E(1) + LINK_SLOT(exit_pc));
    host_arm64_LDR_IMM_X(block, REG_X8, REG_X5, LINK_SET_E(2) + LINK_SLOT(exit_pc));
    host_arm64_ADDX_IMM(block, REG_X12, REG_X5, LINK_SET_E(0));
    host_arm64_ADDX_IMM(block, REG_X13, REG_X5, LINK_SET_E(1));
    host_arm64_ADDX_IMM(block, REG_X14, REG_X5, LINK_SET_E(2));
    host_arm64_MOVZ_IMM(block, REG_W16, 1);
    host_arm64_MOVZ_IMM(block, REG_W17, 2);
    host_arm64_CMPX_REG(block, REG_X6, REG_X4);
    host_arm64_CSELX_EQ(block, REG_X10, REG_X12, REG_XZR);
    host_arm64_CMPX_REG(block, REG_X7, REG_X4);
    host_arm64_CSELX_EQ(block, REG_X10, REG_X13, REG_X10);
    host_arm64_CSEL_EQ(block, REG_W11, REG_W16, REG_WZR);
    host_arm64_CMPX_REG(block, REG_X8, REG_X4);
    host_arm64_CSELX_EQ(block, REG_X10, REG_X14, REG_X10);
    host_arm64_CSEL_EQ(block, REG_W11, REG_W17, REG_W11);
    no_entry = host_arm64_CBZ_SHORT_(block, REG_X10);

    /*order = codegen_link_set_mtf[order][W11]*/
    host_arm64_LDRB_IMM_W(block, REG_W3, REG_X5, offsetof(codegen_link_set_t, order));
    link_addr_exact(block, REG_X6, codegen_link_set_mtf);
    host_arm64_ADD_REG(block, REG_W3, REG_W11, REG_W3, 2);
    host_arm64_LDRB_REG(block, REG_W3, REG_X6, REG_X3);
    host_arm64_STRB_IMM(block, REG_W3, REG_X5, offsetof(codegen_link_set_t, order));

    /*The two records trade places, bytes 0-47 first. X15 = the slot's new
      entry*/
    host_arm64_LDP_IMM_X(block, REG_X3, REG_X5, REG_X10, 0);
    host_arm64_LDP_IMM_X(block, REG_X6, REG_X7, REG_X10, 16);
    host_arm64_LDP_IMM_X(block, REG_X8, REG_X9, REG_X10, 32);
    host_arm64_LDP_IMM_X(block, REG_X11, REG_X12, REG_X0, 0);
    host_arm64_LDP_IMM_X(block, REG_X13, REG_X14, REG_X0, 16);
    host_arm64_LDP_IMM_X(block, REG_X16, REG_X17, REG_X0, 32);
    host_arm64_STP_IMM_X(block, REG_X3, REG_X5, REG_X0, 0);
    host_arm64_STP_IMM_X(block, REG_X6, REG_X7, REG_X0, 16);
    host_arm64_STP_IMM_X(block, REG_X8, REG_X9, REG_X0, 32);
    host_arm64_STP_IMM_X(block, REG_X11, REG_X12, REG_X10, 0);
    host_arm64_STP_IMM_X(block, REG_X13, REG_X14, REG_X10, 16);
    host_arm64_STP_IMM_X(block, REG_X16, REG_X17, REG_X10, 32);
    host_arm64_MOVX_REG(block, REG_X15, REG_X5, 0);
    host_arm64_LDP_IMM_X(block, REG_X3, REG_X5, REG_X10, 48);
    host_arm64_LDP_IMM_X(block, REG_X6, REG_X7, REG_X10, 64);
    host_arm64_LDR_IMM_X(block, REG_X8, REG_X10, 80);
    host_arm64_LDP_IMM_X(block, REG_X9, REG_X11, REG_X10, 88);
    host_arm64_LDP_IMM_X(block, REG_X12, REG_X13, REG_X0, 48);
    host_arm64_LDP_IMM_X(block, REG_X14, REG_X16, REG_X0, 64);
    host_arm64_LDR_IMM_X(block, REG_X17, REG_X0, 80);
    host_arm64_LDP_IMM_X(block, REG_X1, REG_X4, REG_X0, 88);
    host_arm64_STP_IMM_X(block, REG_X3, REG_X5, REG_X0, 48);
    host_arm64_STP_IMM_X(block, REG_X6, REG_X7, REG_X0, 64);
    host_arm64_STR_IMM_Q(block, REG_X8, REG_X0, 80);
    host_arm64_STP_IMM_X(block, REG_X9, REG_X11, REG_X0, 88);
    host_arm64_STP_IMM_X(block, REG_X12, REG_X13, REG_X10, 48);
    host_arm64_STP_IMM_X(block, REG_X14, REG_X16, REG_X10, 64);
    host_arm64_STR_IMM_Q(block, REG_X17, REG_X10, 80);
    host_arm64_STP_IMM_X(block, REG_X1, REG_X4, REG_X10, 88);
    host_arm64_MOVX_REG(block, REG_X1, REG_X0, 0);
    host_arm64_B(block, link_set_return);

    miss_dest = &block_write_data[block_pos];
    host_arm64_B(block, codegen_link_miss_rout);

    if (link_pool_nr)
        link_pool_emit();

    if (block_write_data != start_data)
        fatal("build_link_set_routine - routine does not fit in one allocator block\n");
    host_arm64_short_branch_set_offset(no_set, miss_dest);
    host_arm64_short_branch_set_offset(no_entry, miss_dest);
    host_arm64_branch_set_offset(link_set_branch, rout);
}
#    endif

static void
build_exit_charged(codeblock_t *block, void **entries, int nr, void *route)
{
    const int offset = (uintptr_t) &cpu_state._cycles - (uintptr_t) &cpu_state;

    for (int c = 1; c <= nr; c++) {
        codegen_alloc(block, 16);
        entries[c - 1] = &block_write_data[block_pos];
        host_arm64_LDR_IMM_W(block, REG_TEMP, REG_CPUSTATE, offset);
        host_arm64_SUB_IMM(block, REG_TEMP, REG_TEMP, c);
        host_arm64_STR_IMM_W(block, REG_TEMP, REG_CPUSTATE, offset);
        host_arm64_B(block, route);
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

void
codegen_backend_init(void)
{
    codeblock_t *block;
    uint8_t      large_block = 0;
    uint8_t      large_hash = 0;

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

    codegen_fp_round = &block_write_data[block_pos];
    build_fp_round_routine(block, 0);
    codegen_fp_round_quad = &block_write_data[block_pos];
    build_fp_round_routine(block, 1);

    codegen_alloc(block, 128);
    codegen_gpf_rout = &block_write_data[block_pos];
    host_arm64_mov_imm(block, REG_ARG0, 0);
    host_arm64_mov_imm(block, REG_ARG1, 0);
    host_arm64_call(block, (void *) x86gpf);

    codegen_exit_rout = &block_write_data[block_pos];
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    /*No slots: a block leaving from here is never linked*/
    host_arm64_MOVZ_IMM(block, REG_W0, 0);
    codegen_link_miss_rout = &block_write_data[block_pos];
    ss_unwind_emit(block);
#    endif
    host_arm64_LDP_POSTIDX_X(block, REG_X19, REG_X20, REG_XSP, 64);
    host_arm64_LDP_POSTIDX_X(block, REG_X21, REG_X22, REG_XSP, 16);
    host_arm64_LDP_POSTIDX_X(block, REG_X23, REG_X24, REG_XSP, 16);
    host_arm64_LDP_POSTIDX_X(block, REG_X25, REG_X26, REG_XSP, 16);
    host_arm64_LDP_POSTIDX_X(block, REG_X27, REG_X28, REG_XSP, 16);
    host_arm64_LDP_POSTIDX_X(block, REG_X29, REG_X30, REG_XSP, 16);
    host_arm64_RET(block, REG_X30);

    /*#SS(0): an operand through SS outside its limit (CHECK_SEG_LIMITS)*/
    codegen_alloc(block, 40);
    codegen_ss_rout = &block_write_data[block_pos];
    host_arm64_mov_imm(block, REG_ARG0, 0);
    host_arm64_mov_imm(block, REG_ARG1, 0);
    host_arm64_call(block, (void *) x86ss);
    host_arm64_B(block, codegen_exit_rout);

    build_exit_charged(block, codegen_exit_charged, EXIT_CHARGED_EXIT, codegen_exit_rout);
    build_exit_charged(block, codegen_gpf_charged, EXIT_CHARGED_GPF, codegen_gpf_rout);
    build_exit_charged(block, codegen_ss_charged, EXIT_CHARGED_SS, codegen_ss_rout);

    for (int is_stos = 0; is_stos < 2; is_stos++) {
        for (int shift = 0; shift < 3; shift++) {
            for (int a32 = 0; a32 < 2; a32++) {
                codegen_rep_rout[is_stos][shift][a32] = &block_write_data[block_pos];
                build_rep_routine(block, is_stos, shift, a32, codegen_rep_run[is_stos][shift][a32]);
            }
        }
    }

    {
        x86seg *load_seg[5] = { &cpu_state.seg_ds, &cpu_state.seg_es, &cpu_state.seg_fs, &cpu_state.seg_gs, &cpu_state.seg_ss };

        for (int c = 0; c < 5; c++) {
            codegen_alloc(block, (load_seg[c] == &cpu_state.seg_ss) ? 512 : 400);
            codegen_load_seg_rout[c] = &block_write_data[block_pos];
            build_load_seg_routine(block, load_seg[c]);
        }
    }

    for (int is32 = 0; is32 < 2; is32++) {
        for (int stack_32 = 0; stack_32 < 2; stack_32++) {
            codegen_alloc(block, 1024);
            codegen_retf_rout[is32][stack_32] = &block_write_data[block_pos];
            build_retf_routine(block, is32, stack_32);
            codegen_alloc(block, 1024);
            codegen_call_far_rout[is32][stack_32] = &block_write_data[block_pos];
            build_call_far_routine(block, is32, stack_32);
        }
    }

#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    build_link_routine(block);
    build_link_set_routine(block);
    build_link_tail(block);
#    endif
    codegen_stubs_end = &block_write_data[block_pos];

    codegen_allocator_written(block_write_data, block_pos);
    block_write_data = NULL;

    codegen_allocator_clean_blocks(block->head_mem_block);

    {
        const void *veneer_targets[3 + EXIT_CHARGED_EXIT + EXIT_CHARGED_GPF + EXIT_CHARGED_SS];
        int         nr = 0;

        _Static_assert((sizeof(veneer_targets) / sizeof(veneer_targets[0])) <= (MEM_BLOCK_SIZE / 4),
                       "more veneer targets than a veneer block holds");
        veneer_targets[nr++] = codegen_exit_rout;
        veneer_targets[nr++] = codegen_gpf_rout;
        veneer_targets[nr++] = codegen_ss_rout;
        for (int c = 0; c < EXIT_CHARGED_EXIT; c++)
            veneer_targets[nr++] = codegen_exit_charged[c];
        for (int c = 0; c < EXIT_CHARGED_GPF; c++)
            veneer_targets[nr++] = codegen_gpf_charged[c];
        for (int c = 0; c < EXIT_CHARGED_SS; c++)
            veneer_targets[nr++] = codegen_ss_charged[c];
        codegen_allocator_set_veneers(veneer_targets, nr);
    }

    asm("mrs %0, fpcr\n"
        : "=r"(cpu_state.old_fp_control));
}

void
codegen_set_rounding_mode(int mode)
{
    if (mode < 0 || mode > 3)
        fatal("codegen_set_rounding_mode - invalid mode\n");
    cpu_state.new_fp_control = mode << 3;
}

#    ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
/*The checked block's bytes against memory, through the mapping in _mem_exec[]
  now, which must still be the one it was compiled under: the immediates are
  read from that. Its dirty bits first: written since, it goes to the C loop
  as the link routine sends a block marked by writes and dirty. A difference
  leaves before the first instruction, through the plain exit, with nothing
  done: the C loop then handles it (codegen_block_check()). Ahead of anything
  with state, so it is the same from the link entry. X1 = the bytes, X2 = the
  words to compare with*/
static void
entry_check_emit(codeblock_t *block)
{
    const codegen_entry_check_t *c = &codegen_entry_check;
    uint32_t                    *fail[3 + 16];
    uint32_t                    *pass;
    uint8_t                     *fail_dest;
    int                          nr_fail = 0;

    /*In one allocator block, for the short branches*/
    codegen_alloc(block, (44 + 5 * c->nr) * 4);
    host_arm64_MOVX_IMM(block, REG_X1, (uint64_t) (uintptr_t) c->dirty);
    host_arm64_LDP_IMM_X(block, REG_X3, REG_X4, REG_X1, 0);
    host_arm64_MOVX_IMM(block, REG_X5, c->dirty_bits[0]);
    host_arm64_TSTX_REG(block, REG_X3, REG_X5);
    fail[nr_fail++] = host_arm64_BNE_SHORT_(block);
    if (c->dirty_bits[1]) {
        host_arm64_MOVX_IMM(block, REG_X5, c->dirty_bits[1]);
        host_arm64_TSTX_REG(block, REG_X4, REG_X5);
        fail[nr_fail++] = host_arm64_BNE_SHORT_(block);
    }
    host_arm64_MOVX_IMM(block, REG_X1, (uint64_t) (uintptr_t) c->exec_slot);
    host_arm64_LDR_IMM_X(block, REG_X1, REG_X1, 0);
    host_arm64_MOVX_IMM(block, REG_X2, (uint64_t) (uintptr_t) c->exec);
    host_arm64_CMPX_REG(block, REG_X1, REG_X2);
    fail[nr_fail++] = host_arm64_BNE_SHORT_(block);
    host_arm64_ADDX_IMM(block, REG_X1, REG_X1, c->offset);
    host_arm64_MOVX_IMM(block, REG_X2, (uint64_t) (uintptr_t) c->chk);
    for (int n = 0; n < c->nr; n++) {
        host_arm64_LDR_IMM_X(block, REG_X3, REG_X1, c->word[n] * 8);
        host_arm64_LDP_IMM_X(block, REG_X4, REG_X5, REG_X2, n * 16);
        host_arm64_EORX_REG(block, REG_X3, REG_X3, REG_X4, 0);
        host_arm64_TSTX_REG(block, REG_X3, REG_X5);
        fail[nr_fail++] = host_arm64_BNE_SHORT_(block);
    }
    pass      = host_arm64_B_(block);
    fail_dest = &block_write_data[block_pos];
    host_arm64_B(block, codegen_exit_rout);
    /*Before the short branches are set: the one ahead of it would look like
      the skip of a conditional branch template*/
    host_arm64_branch_set_offset(pass, &block_write_data[block_pos]);
    for (int n = 0; n < nr_fail; n++)
        host_arm64_short_branch_set_offset(fail[n], fail_dest);
}
#    endif


/*R10 - cpu_state*/
void
codegen_backend_prologue(codeblock_t *block)
{
    block_pos = BLOCK_START;

    /*Entry code*/

    host_arm64_STP_PREIDX_X(block, REG_X29, REG_X30, REG_XSP, -16);
    host_arm64_STP_PREIDX_X(block, REG_X27, REG_X28, REG_XSP, -16);
    host_arm64_STP_PREIDX_X(block, REG_X25, REG_X26, REG_XSP, -16);
    host_arm64_STP_PREIDX_X(block, REG_X23, REG_X24, REG_XSP, -16);
    host_arm64_STP_PREIDX_X(block, REG_X21, REG_X22, REG_XSP, -16);
    host_arm64_STP_PREIDX_X(block, REG_X19, REG_X20, REG_XSP, -64);

    host_arm64_MOVX_IMM(block, REG_CPUSTATE, (uint64_t) &cpu_state);

#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
#        ifdef USE_DYNAREC_STATS
    /*DYNAREC_STATS=1: inline block run counters.*/
    if (dyn_stats_runtime) {
        const int counters[3] = { DYN_ST_BLOCK_RUNS, DYN_ST_BLOCK_INS, DYN_ST_END_JMP + block->end_kind };
        const uint32_t adds[3] = { 1, block->ins, 1 };

        host_arm64_MOVX_IMM(block, REG_TEMP2, (uint64_t) (uintptr_t) dyn_stats);
        for (int c = 0; c < 3; c++) {
            host_arm64_LDR_IMM_X(block, REG_TEMP, REG_TEMP2, counters[c] * 8);
            host_arm64_ADDX_IMM(block, REG_TEMP, REG_TEMP, adds[c]);
            host_arm64_STR_IMM_Q(block, REG_TEMP, REG_TEMP2, counters[c] * 8);
        }
    }
#        endif
    link_site      = 0;
    link_sites_own = 0;
#    endif
#    ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
    if (codegen_entry_check.nr)
        entry_check_emit(block);
#    endif

    if (block->flags & CODEBLOCK_HAS_FPU) {
        host_arm64_LDR_IMM_W(block, REG_TEMP, REG_CPUSTATE, (uintptr_t) &cpu_state.TOP - (uintptr_t) &cpu_state);
        host_arm64_SUB_IMM(block, REG_TEMP, REG_TEMP, block->TOP);
        host_arm64_STR_IMM_W(block, REG_TEMP, REG_XSP, IREG_TOP_diff_stack_offset);
    }
}

#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
#        define LINK_B_OPCODE 0x14000000u
#        define LINK_B_MASK   0xfc000000u

/*A B to dest, written at p*/
static uint32_t
link_b(const void *p, const void *dest)
{
    return LINK_B_OPCODE | (((uint32_t) (((intptr_t) dest - (intptr_t) p) >> 2)) & 0x03ffffff);
}

/*Where the B at p goes*/
static const uint8_t *
link_b_dest(const uint32_t *p)
{
    const int32_t imm = (int32_t) ((*p & 0x03ffffff) << 6) >> 6;

    return (const uint8_t *) p + (intptr_t) imm * 4;
}

/*Takes JIT write access for a patch. Returns 1 when it was taken here.*/
static int
link_code_open(void)
{
#        if defined(__APPLE__)
    if (!codegen_jit_writing) {
        if (__builtin_available(macOS 11.0, *)) {
            pthread_jit_write_protect_np(0);
            return 1;
        }
    }
#        endif
    return 0;
}

/*Flushes the patched bytes and gives back the access link_code_open took.*/
static void
link_code_close(int opened, void *p, size_t len)
{
    __builtin___clear_cache((char *) p, (char *) p + len);
#        if defined(__APPLE__)
    if (opened) {
        if (__builtin_available(macOS 11.0, *)) {
            pthread_jit_write_protect_np(1);
        }
    }
#        else
    (void) opened;
#        endif
}

/*Take a linked site off its target's list*/
static void
link_site_unlist(uint32_t site)
{
    const uint32_t t = link_site_target[site];

    if (!t)
        return;
    if (link_site_prev[site])
        link_site_next[link_site_prev[site] - 1] = link_site_next[site];
    else
        link_direct_head[t - 1] = link_site_next[site];
    if (link_site_next[site])
        link_site_prev[link_site_next[site] - 1] = link_site_prev[site];
    link_site_next[site] = link_site_prev[site] = link_site_target[site] = 0;
}

/*Unlinks one exit and takes it off its target's list.*/
static void
link_direct_undo(uint32_t site, int why)
{
    uint32_t *jmp  = link_site_jmp[site];
    uint8_t  *area = link_site_area[site];

    if (jmp && area && ((*jmp & LINK_B_MASK) == LINK_B_OPCODE) && (link_b_dest(jmp) == area)) {
        const int opened = link_code_open();

        *jmp = link_b(jmp, codegen_link_rout);
        link_code_close(opened, jmp, 4);
        DYN_ST(DYN_ST_DIRECT_UNDO);
        if (why)
            DYN_ST(why);
    }
    link_site_unlist(site);
}

void
codegen_link_direct_reset(void)
{
    DYN_ST(DYN_ST_DIRECT_RESET);
    for (uint32_t t = 0; t < BLOCK_SIZE; t++) {
        while (link_direct_head[t])
            link_direct_undo(link_direct_head[t] - 1, 0);
    }
}

void
codegen_link_direct_drop(codeblock_t *target)
{
    const int nr = get_block_nr(target);

    while (link_direct_head[nr])
        link_direct_undo(link_direct_head[nr] - 1, DYN_ST_UNDO_CHANGED);
}

static void
link_site_forget(uint32_t site)
{
    link_direct_undo(site, DYN_ST_UNDO_FORGET);
    link_site_jmp[site]        = NULL;
    link_site_area[site]       = NULL;
    link_site_relinks[site]    = 0;
    link_site_relink_win[site] = (uint8_t) (tsc >> LINK_RELINK_WIN_SHIFT);
}

void
codegen_link_sites_forget(int block_nr)
{
    if ((block_nr < 0) || (block_nr >= BLOCK_SIZE))
        return;
    for (int n = 0; n < CODEGEN_LINK_SLOTS; n++)
        link_site_forget(block_nr * CODEGEN_LINK_SLOTS + n);
    /*Spill slots go back to the pool empty*/
    while (link_spill_head[block_nr]) {
        const uint32_t spill = link_spill_head[block_nr] - 1;
        const uint32_t site  = CODEGEN_LINK_SPILL_SITE + spill;

        link_spill_head[block_nr] = link_spill_next[spill];
        link_site_forget(site);
        memset(&codegen_link_slots[0][0] + site, 0, sizeof(codegen_link_slot_t));
        link_spill_free[link_spill_free_nr++] = spill;
    }
}

/*A spill slot for the block's next exit, -1 if none is free*/
static int
link_spill_take(int block_nr)
{
    uint32_t spill;

    if (link_spill_free_nr < 0) {
        link_spill_free_nr = 0;
        for (int c = CODEGEN_LINK_SPILL - 1; c >= 0; c--)
            link_spill_free[link_spill_free_nr++] = c;
    }
    if (!link_spill_free_nr)
        return -1;
    spill                     = link_spill_free[--link_spill_free_nr];
    link_spill_owner[spill]   = block_nr;
    link_spill_next[spill]    = link_spill_head[block_nr];
    link_spill_head[block_nr] = spill + 1;
    return (int) spill;
}

/*X<reg> = &codegen_ss_depth*/
static void
ss_depth_addr(codeblock_t *block, int reg)
{
    host_arm64_MOVX_IMM(block, reg, (uint64_t) (uintptr_t) &codegen_ss_depth);
}

#        ifdef USE_DYNAREC_STATS
/*INC dyn_stats[counter] while DYNAREC_STATS=1, through X5 and X6*/
static void
ss_count(codeblock_t *block, int counter)
{
    if (!dyn_stats_runtime)
        return;
    host_arm64_MOVX_IMM(block, REG_X5, (uint64_t) (uintptr_t) &dyn_stats[counter]);
    host_arm64_LDR_IMM_X(block, REG_X6, REG_X5, 0);
    host_arm64_ADDX_IMM(block, REG_X6, REG_X6, 1);
    host_arm64_STR_IMM_Q(block, REG_X6, REG_X5, 0);
}
#        else
#            define ss_count(block, counter) ((void) 0)
#        endif

/*Drops the shadow frames on a return to C. Keeps X0.*/
static void
ss_unwind_emit(codeblock_t *block)
{
    ss_depth_addr(block, REG_X9);
    host_arm64_LDR_IMM_W(block, REG_W10, REG_X9, 0);
    host_arm64_ADD_REG(block, REG_W10, REG_WZR, REG_W10, 6); /*depth * SS_FRAME_BYTES*/
    host_arm64_ADDX_REG_UXTW(block, REG_XSP, REG_XSP, REG_W10);
    host_arm64_STR_IMM_W(block, REG_WZR, REG_X9, 0);
}
_Static_assert(SS_FRAME_BYTES == 64, "ss_unwind_emit multiplies by a shift of 6");

/*Pushes the shadow frame of a block ending on a near CALL, then leaves through its exit.*/
static void
ss_call_emit(codeblock_t *block, uint32_t ret_pc)
{
    uint32_t *full;
    uint32_t *bl;

    /*One chunk, so the branches stay in reach*/
    codegen_alloc(block, SS_EMIT_BYTES);
    ss_depth_addr(block, REG_X3);
    host_arm64_LDR_IMM_W(block, REG_W1, REG_X3, 0);
    host_arm64_CMP_IMM(block, REG_W1, SS_DEPTH_MAX);
    full = host_arm64_BCS_(block);
    host_arm64_ADD_IMM(block, REG_W1, REG_W1, 1);
    host_arm64_STR_IMM_W(block, REG_W1, REG_X3, 0);
    ss_count(block, DYN_ST_SS_PUSH);
    host_arm64_mov_imm(block, REG_W2, ret_pc);
    bl = host_arm64_B_(block);
    /*The matching guest return lands here*/
    link_exit_ret = 1;
    codegen_link_exit(block);
    link_exit_ret = 0;
    *bl = 0x94000000u | (((uint32_t) (((intptr_t) &block_write_data[block_pos] - (intptr_t) bl) >> 2)) & 0x03ffffff); /*BL*/
    host_arm64_STP_PREIDX_X(block, REG_X2, REG_X30, REG_XSP, -SS_FRAME_BYTES);
    host_arm64_branch_set_offset(full, &block_write_data[block_pos]);
}

/*Leaves a block ending on a near RET: host RET on a shadow frame match, else the table exit.*/
static void
ss_ret_emit(codeblock_t *block)
{
    uint32_t *empty;
    uint32_t *miss;

    codegen_alloc(block, SS_EMIT_BYTES);
    ss_depth_addr(block, REG_X3);
    host_arm64_LDR_IMM_W(block, REG_W1, REG_X3, 0);
    empty = host_arm64_CBZ_SHORT_(block, REG_W1);
    host_arm64_LDR_IMM_W(block, REG_W2, REG_CPUSTATE, rep_state_offset(&cpu_state.pc));
    host_arm64_LDP_IMM_X(block, REG_X4, REG_X30, REG_XSP, 0);
    host_arm64_CMP_REG(block, REG_W2, REG_W4);
    miss = host_arm64_BNE_SHORT_(block);
    host_arm64_SUB_IMM(block, REG_W1, REG_W1, 1);
    host_arm64_STR_IMM_W(block, REG_W1, REG_X3, 0);
    ss_count(block, DYN_ST_SS_HIT);
    host_arm64_ADDX_IMM(block, REG_XSP, REG_XSP, SS_FRAME_BYTES);
    host_arm64_RET(block, REG_X30);
    if (dyn_stats_runtime) {
        uint32_t *done;

        host_arm64_short_branch_set_offset(empty, &block_write_data[block_pos]);
        ss_count(block, DYN_ST_SS_EMPTY);
        done = host_arm64_B_(block);
        host_arm64_short_branch_set_offset(miss, &block_write_data[block_pos]);
        ss_count(block, DYN_ST_SS_MISS);
        host_arm64_branch_set_offset(done, &block_write_data[block_pos]);
    } else {
        host_arm64_short_branch_set_offset(empty, &block_write_data[block_pos]);
        host_arm64_short_branch_set_offset(miss, &block_write_data[block_pos]);
    }
}

/*The block whose exit uses a site, own or spill*/
static codeblock_t *
link_site_block(int site)
{
    if (site >= CODEGEN_LINK_SPILL_SITE)
        return &codeblock[link_spill_owner[site - CODEGEN_LINK_SPILL_SITE]];
    return &codeblock[site / CODEGEN_LINK_SLOTS];
}

#        ifdef USE_DYNAREC_STATS
/*Counter index of a site's exit kind, from DYN_ST_LDK_JMP on.*/
static int
link_site_kind(int site)
{
    if (site >= CODEGEN_LINK_SPILL_SITE)
        return DYN_END_FALL + 3;
    if (site >= BLOCK_SIZE * CODEGEN_LINK_SLOTS)
        return DYN_END_FALL + 2;
    if (site % CODEGEN_LINK_SLOTS)
        return DYN_END_FALL + 1;
    return link_site_block(site)->end_kind;
}
#        endif

/*Hash of the slot fields a link area holds as immediates.*/
static uint32_t
link_rec_hash(const codegen_link_slot_t *slot)
{
    uint64_t h = 0xcbf29ce484222325ull;
    uint64_t v[11];

    v[0]  = slot->exit_pc | ((uint64_t) slot->exit_cs << 32);
    v[1]  = slot->status | ((uint64_t) slot->npxc << 16) | ((uint64_t) slot->cr0_bits << 32);
    v[2]  = (uintptr_t) slot->entry;
    v[3]  = (uintptr_t) slot->block;
    v[4]  = slot->virt | ((uint64_t) slot->phys_page << 32);
    v[5]  = slot->rammask;
    v[6]  = (uintptr_t) slot->xlat;
    v[7]  = slot->xlat_val;
    v[8]  = slot->page_mask;
    v[9]  = (uintptr_t) slot->dirty_mask;
    v[10] = slot->top_mask | ((uint64_t) slot->top << 8);
    for (int c = 0; c < 11; c++) {
        h ^= v[c];
        h *= 0x100000001b3ull;
        h ^= h >> 29;
    }
    return (uint32_t) (h ^ (h >> 32));
}

/*Writes the checks for a filled slot into the exit's link area.*/
static void
link_direct_emit(uint8_t *area, const codegen_link_slot_t *slot, const codeblock_t *target, codeblock_t *from, int ret)
{
    const int same_page    = !ret && !((from->pc ^ slot->virt) & ~0xfff);
    const int same_granule = !ret && ((slot->phys_page >> MEM_GRANULARITY_BITS) == (from->phys >> MEM_GRANULARITY_BITS));
    uint8_t  *save_data    = block_write_data;
    const int save_pos     = block_pos;
    uint32_t *miss[12];
    int       nr_miss = 0;

    block_write_data = area;
    block_pos        = 0;
    /*Check the exit's pc*/
    host_arm64_LDR_IMM_W(from, REG_W1, REG_CPUSTATE, rep_state_offset(&cpu_state.pc));
    host_arm64_mov_imm(from, REG_W2, slot->exit_pc);
    host_arm64_CMP_REG(from, REG_W1, REG_W2);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(from);
    if (ret) {
        host_arm64_LDR_IMM_W(from, REG_W1, REG_CPUSTATE, rep_state_offset(&cpu_state.seg_cs.base));
        host_arm64_mov_imm(from, REG_W2, slot->exit_cs);
        host_arm64_CMP_REG(from, REG_W1, REG_W2);
        miss[nr_miss++] = host_arm64_BNE_SHORT_(from);
        host_arm64_LDR_IMM_W(from, REG_W1, REG_CPUSTATE, rep_state_offset(&cpu_state.CR0.l));
        host_arm64_AND_IMM(from, REG_W1, REG_W1, 0xc0000000);
        host_arm64_mov_imm(from, REG_W2, slot->cr0_bits);
        host_arm64_CMP_REG(from, REG_W1, REG_W2);
        miss[nr_miss++] = host_arm64_BNE_SHORT_(from);
    }
    /*Check the status bits and FPU classes*/
    host_arm64_MOVX_IMM(from, REG_X3, (uint64_t) (uintptr_t) &cpu_cur_status);
    host_arm64_LDRH_IMM(from, REG_W4, REG_X3, 0);
    host_arm64_mov_imm(from, REG_W6, slot->status);
    host_arm64_EOR_REG(from, REG_W4, REG_W4, REG_W6, 0);
    host_arm64_TST_IMM(from, REG_W4, ~(uint32_t) (CPU_STATUS_FPU_PC24 | CPU_STATUS_FPU_RC_NZ));
    miss[nr_miss++] = host_arm64_BNE_SHORT_(from);
    host_arm64_LDRH_IMM(from, REG_W5, REG_CPUSTATE, rep_state_offset(&cpu_state.npxc));
    host_arm64_TST_IMM(from, REG_W5, 0x300);
    miss[nr_miss++] = (slot->npxc & 0x400) ? host_arm64_BEQ_SHORT_(from) : host_arm64_BNE_SHORT_(from);
    host_arm64_TST_IMM(from, REG_W5, 0xc00);
    miss[nr_miss++] = (slot->npxc & 0x1000) ? host_arm64_BEQ_SHORT_(from) : host_arm64_BNE_SHORT_(from);
    /*Another page: its translation as when the slot was filled*/
    if (!same_page) {
        if (slot->xlat) {
            host_arm64_MOVX_IMM(from, REG_X3, (uint64_t) (uintptr_t) slot->xlat);
            host_arm64_LDR_IMM_X(from, REG_X3, REG_X3, 0);
            host_arm64_MOVX_IMM(from, REG_X4, (uint64_t) slot->xlat_val);
            host_arm64_CMPX_REG(from, REG_X3, REG_X4);
        } else {
            host_arm64_MOVX_IMM(from, REG_X3, (uint64_t) (uintptr_t) &rammask);
            host_arm64_LDR_IMM_W(from, REG_W3, REG_X3, 0);
            host_arm64_mov_imm(from, REG_W4, slot->rammask);
            host_arm64_CMP_REG(from, REG_W3, REG_W4);
        }
        miss[nr_miss++] = host_arm64_BNE_SHORT_(from);
    }
    /*Another granule: it still has code memory*/
    if (!same_granule) {
        host_arm64_MOVX_IMM(from, REG_X3, (uint64_t) (uintptr_t) &_mem_exec[slot->phys_page >> MEM_GRANULARITY_BITS]);
        host_arm64_LDR_IMM_X(from, REG_X3, REG_X3, 0);
        miss[nr_miss++] = host_arm64_CBZ_SHORT_(from, REG_X3);
    }
    /*The target's code not written since*/
    host_arm64_MOVX_IMM(from, REG_X3, (uint64_t) (uintptr_t) slot->dirty_mask);
    host_arm64_LDR_IMM_X(from, REG_X3, REG_X3, 0);
    host_arm64_MOVX_IMM(from, REG_X4, slot->page_mask);
    host_arm64_TSTX_REG(from, REG_X3, REG_X4);
    miss[nr_miss++] = host_arm64_BNE_SHORT_(from);
    if (slot->top_mask) {
        host_arm64_LDR_IMM_W(from, REG_W3, REG_CPUSTATE, rep_state_offset(&cpu_state.TOP));
        host_arm64_AND_IMM(from, REG_W3, REG_W3, 7);
        host_arm64_CMP_IMM(from, REG_W3, slot->top);
        miss[nr_miss++] = host_arm64_BNE_SHORT_(from);
    }
    host_arm64_MOVX_IMM(from, REG_X15, (uint64_t) (uintptr_t) slot->entry);
    host_arm64_MOVX_IMM(from, REG_X16, (uint64_t) (uintptr_t) target);
    host_arm64_B(from, ret ? codegen_link_tail_ret : codegen_link_tail);
    for (int c = 0; c < nr_miss; c++)
        host_arm64_short_branch_set_offset(miss[c], &block_write_data[block_pos]);
    host_arm64_B(from, codegen_link_rout);
    if (block_pos > LINK_AREA_BYTES)
        fatal("link_direct_emit - area of %i bytes\n", block_pos);
    block_write_data = save_data;
    block_pos        = save_pos;
    DYN_ST(DYN_ST_DIRECT_EMIT);
}

/*Links waiting sites whose target has no runs left, a few per call.*/
void
codegen_link_direct_poll(void)
{
    for (int n = 0; (n < 4) && (link_direct_wait_rd != link_direct_wait_wr); n++) {
        const uint32_t       site = link_direct_wait[link_direct_wait_rd++ % LINK_DIRECT_WAIT];
        codegen_link_slot_t *slot = &codegen_link_slots[0][0] + site;
        codeblock_t         *t    = slot->block;

        link_site_queued[site] = 0;
        if (!slot->entry || !t || !t->valid || (slot->gen != t->link_gen))
            continue;
        codegen_link_direct(slot, t);
    }
    codegen_link_direct_waiting = (link_direct_wait_rd != link_direct_wait_wr);
}

void
codegen_link_direct(codegen_link_slot_t *slot, codeblock_t *target)
{
    const int site = slot - &codegen_link_slots[0][0];
    uint32_t *jmp;
    uint8_t  *area;
    uint32_t  rec;
    uint8_t   win;
    int       nr;
    int       opened;

    if ((site < 0) || ((site >= BLOCK_SIZE * CODEGEN_LINK_SLOTS) && (site < CODEGEN_LINK_SPILL_SITE))
        || (site >= CODEGEN_LINK_SITES))
        return;
    jmp  = link_site_jmp[site];
    area = link_site_area[site];
    if (!jmp || !area || ((*jmp & LINK_B_MASK) != LINK_B_OPCODE)) {
        DYN_ST(DYN_ST_LD_SHARED);
        return;
    }
    if (slot->entry == NULL)
        return;
    if (target->chk_dirty) {
        DYN_ST(DYN_ST_LD_CHK);
        return;
    }
    if (target->page_mask2) {
        DYN_ST(DYN_ST_LD_2PAGE);
        return;
    }
    /*Rewrite the area for a new record, at most LINK_RELINK_MAX times per time window.*/
    rec = link_rec_hash(slot);
    if (link_b_dest(jmp) != (const uint8_t *) codegen_link_rout) {
        if (link_site_rec[site] == rec) {
            DYN_ST(DYN_ST_LD_LINKED);
            return;
        }
        win = (uint8_t) (tsc >> LINK_RELINK_WIN_SHIFT);
        if (link_site_relink_win[site] != win) {
            link_site_relink_win[site] = win;
            link_site_relinks[site]    = 0;
        }
        if (link_site_relinks[site] >= LINK_RELINK_MAX) {
            DYN_ST(DYN_ST_LD_SET);
#        ifdef USE_DYNAREC_STATS
            if (dyn_stats_runtime) {
                DYN_ST(DYN_ST_LDS_PC + codegen_link_rec_diff(link_site_recf[site], slot));
                DYN_ST(DYN_ST_LDK_JMP + link_site_kind(site));
            }
#        endif
            return;
        }
        link_site_relinks[site]++;
#        ifdef USE_DYNAREC_STATS
        if (dyn_stats_runtime)
            DYN_ST(DYN_ST_US_PC + codegen_link_rec_diff(link_site_recf[site], slot));
#        endif
        link_direct_undo(site, DYN_ST_UNDO_SET);
    }
    /*The area does not count runs: wait until there are none left*/
    if (target->runs_left) {
        if (link_site_queued[site])
            DYN_ST(DYN_ST_LD_QUEUED);
        else if ((link_direct_wait_wr - link_direct_wait_rd) < LINK_DIRECT_WAIT) {
            link_site_queued[site] = 1;
            link_direct_wait[link_direct_wait_wr++ % LINK_DIRECT_WAIT] = site;
            codegen_link_direct_waiting = 1;
            DYN_ST(DYN_ST_DIRECT_WAIT);
        }
        return;
    }
    link_site_unlist(site);
    opened = link_code_open();
    link_direct_emit(area, slot, target, link_site_block(site), link_site_ret[site]);
    link_code_close(opened, area, LINK_AREA_BYTES);
    link_site_rec[site]    = rec;
#        ifdef USE_DYNAREC_STATS
    if (dyn_stats_runtime)
        codegen_link_rec_fields(slot, link_site_recf[site]);
#        endif
    nr                     = get_block_nr(target);
    link_site_target[site] = nr + 1;
    link_site_prev[site]   = 0;
    link_site_next[site]   = link_direct_head[nr];
    if (link_direct_head[nr])
        link_site_prev[link_direct_head[nr] - 1] = site + 1;
    link_direct_head[nr] = site + 1;
    opened               = link_code_open();
    *jmp                 = link_b(jmp, area);
    link_code_close(opened, jmp, 4);
}

/*Emits a link area for each site of the block being compiled.*/
static void
link_areas_emit(codeblock_t *block)
{
    for (int i = 0; i < link_sites_own; i++) {
        const int site = link_areas_pending[i];

        codegen_alloc(block, LINK_AREA_BYTES);
        link_site_area[site] = &block_write_data[block_pos];
        host_arm64_B(block, codegen_link_rout);
        for (int c = 4; c < LINK_AREA_BYTES; c += 4) {
            const uint32_t brk = 0xd4200000; /*BRK #0*/

            memcpy(&block_write_data[block_pos], &brk, 4);
            block_pos += 4;
        }
    }
    link_sites_own = 0;
}

/*Picks the site of the block's next exit: own slot, spill slot, else a shared slot.*/
static int
link_exit_site(codeblock_t *block, int *own)
{
    const int n     = link_site++;
    int       site  = get_block_nr(block) * CODEGEN_LINK_SLOTS + n % CODEGEN_LINK_SLOTS;
    int       spill = -1;

    if ((n >= CODEGEN_LINK_SLOTS) && (link_sites_own < LINK_SITES_MAX))
        spill = link_spill_take(get_block_nr(block));
    if (spill >= 0)
        site = CODEGEN_LINK_SPILL_SITE + spill;
    *own = (n < CODEGEN_LINK_SLOTS) || (spill >= 0);
    return site;
}

/*X0 = the slot, then the B a direct link patches*/
static void
link_exit_emit(codeblock_t *block, int site, int own)
{
    codegen_alloc(block, 20);
    host_arm64_MOVX_IMM(block, REG_X0, (uint64_t) (uintptr_t) (&codegen_link_slots[0][0] + site));
    host_arm64_B(block, codegen_link_rout);
    /*A shared slot has no one B to send to a link area*/
    if (own) {
        link_site_jmp[site]                  = (uint32_t *) &block_write_data[block_pos - 4];
        link_site_ret[site]                  = link_exit_ret;
        link_areas_pending[link_sites_own++] = site;
    } else
        link_site_jmp[site] = NULL;
}

/*Leaves the block through the exit's slot, with cpu_state.pc set and all registers written back.*/
void
codegen_link_exit(codeblock_t *block)
{
    int       own;
    const int site = link_exit_site(block, &own);

    link_exit_emit(block, site, own);
}

/*Leaves a block ending on a return or indirect transfer through the table slot of its pc.*/
static void
codegen_link_exit_table(codeblock_t *block)
{
    codegen_alloc(block, 64);
    host_arm64_LDR_IMM_W(block, REG_W1, REG_CPUSTATE, rep_state_offset(&cpu_state.pc));
    host_arm64_UBFX(block, REG_W2, REG_W1, 14, 18);
    host_arm64_EOR_REG(block, REG_W1, REG_W1, REG_W2, 0);
    host_arm64_AND_IMM(block, REG_W1, REG_W1, CODEGEN_LINK_TABLE - 1);
    host_arm64_mov_imm(block, REG_W2, sizeof(codegen_link_slot_t));
    host_arm64_MUL(block, REG_W1, REG_W1, REG_W2);
    host_arm64_MOVX_IMM(block, REG_X0, (uint64_t) (uintptr_t) &codegen_link_slots[BLOCK_SIZE][0]);
    host_arm64_ADDX_REG_UXTW(block, REG_X0, REG_X0, REG_W1);
    host_arm64_B(block, codegen_link_rout);
}

/*Leaves a block ending on an indirect transfer: own slot while its pc matches, else the table exit.*/
static void
codegen_link_exit_ind(codeblock_t *block)
{
    int       own;
    const int site = link_exit_site(block, &own);

    if (own) {
        codegen_link_slot_t *slot = &codegen_link_slots[0][0] + site;
        uint32_t            *hit;
        uint32_t            *miss;

        codegen_alloc(block, 128);
        host_arm64_LDR_IMM_W(block, REG_W1, REG_CPUSTATE, rep_state_offset(&cpu_state.pc));
        host_arm64_MOVX_IMM(block, REG_X0, (uint64_t) (uintptr_t) slot);
        host_arm64_LDR_IMM_W(block, REG_W2, REG_X0, (int) offsetof(codegen_link_slot_t, exit_pc));
        host_arm64_CMP_REG(block, REG_W1, REG_W2);
        hit = host_arm64_BEQ_SHORT_(block);
        host_arm64_LDR_IMM_X(block, REG_X2, REG_X0, (int) offsetof(codegen_link_slot_t, entry));
        miss = host_arm64_CBNZ_SHORT_(block, REG_X2);
        host_arm64_short_branch_set_offset(hit, &block_write_data[block_pos]);
        link_exit_emit(block, site, own);
        host_arm64_short_branch_set_offset(miss, &block_write_data[block_pos]);
    }
    codegen_link_exit_table(block);
}
#    endif

void
codegen_backend_epilogue(codeblock_t *block)
{
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    if (codegen_block_link) {
        /*Push frames for the inlined CALLs not yet returned from, outermost first*/
        for (int c = 0; c < codegen_inline_nr; c++)
            ss_call_emit(block, codegen_inline_ret[c]);
        if (codegen_end_kind == DYN_END_RET)
            ss_ret_emit(block);
        else if (codegen_call_ret_ok && ((codegen_end_kind == DYN_END_CALL) || (codegen_end_kind == DYN_END_IND)))
            ss_call_emit(block, codegen_call_ret_pc);
        if (codegen_end_kind == DYN_END_RET)
            codegen_link_exit_table(block);
        else if (codegen_end_kind == DYN_END_IND)
            codegen_link_exit_ind(block);
        else {
            /*A far transfer's exit checks CS as a return site does*/
            link_exit_ret = (codegen_end_kind == DYN_END_FAR);
            codegen_link_exit(block);
            link_exit_ret = 0;
        }
        codegen_lazy_stubs_emit(block);
        link_areas_emit(block);
        codegen_allocator_written(block_write_data, block_pos);
        codegen_allocator_clean_blocks(block->head_mem_block);
        return;
    }
#    endif
    host_arm64_LDP_POSTIDX_X(block, REG_X19, REG_X20, REG_XSP, 64);
    host_arm64_LDP_POSTIDX_X(block, REG_X21, REG_X22, REG_XSP, 16);
    host_arm64_LDP_POSTIDX_X(block, REG_X23, REG_X24, REG_XSP, 16);
    host_arm64_LDP_POSTIDX_X(block, REG_X25, REG_X26, REG_XSP, 16);
    host_arm64_LDP_POSTIDX_X(block, REG_X27, REG_X28, REG_XSP, 16);
    host_arm64_LDP_POSTIDX_X(block, REG_X29, REG_X30, REG_XSP, 16);
    host_arm64_RET(block, REG_X30);

    codegen_lazy_stubs_emit(block);
    codegen_allocator_written(block_write_data, block_pos);
    codegen_allocator_clean_blocks(block->head_mem_block);
}

#    ifdef USE_DYNAREC_STATS
/*Lists the shared routines for the JIT map.*/
int
codegen_backend_stubs(const void **addr, const char **name, int max, const void **end)
{
    static char        names[64][24];
    static const char *const fixed[] = { "mem_load_byte", "mem_load_word", "mem_load_long", "mem_load_word_ea",
                                         "mem_load_long_ea", "mem_load_quad", "mem_load_single", "mem_load_double",
                                         "mem_store_byte", "mem_store_word", "mem_store_long", "mem_store_quad",
                                         "mem_store_single", "mem_store_double", "fp_round", "fp_round_quad",
                                         "gpf", "ss", "exit", "link", "link_set", "link_tail", "link_tail_ret" };
    const void        *ptr[23];
    int                n = 0;
    int                i;
    int                a;
    int                b;
    int                c;

    ptr[0]  = codegen_mem_load_byte;
    ptr[1]  = codegen_mem_load_word;
    ptr[2]  = codegen_mem_load_long;
    ptr[3]  = codegen_mem_load_word_ea;
    ptr[4]  = codegen_mem_load_long_ea;
    ptr[5]  = codegen_mem_load_quad;
    ptr[6]  = codegen_mem_load_single;
    ptr[7]  = codegen_mem_load_double;
    ptr[8]  = codegen_mem_store_byte;
    ptr[9]  = codegen_mem_store_word;
    ptr[10] = codegen_mem_store_long;
    ptr[11] = codegen_mem_store_quad;
    ptr[12] = codegen_mem_store_single;
    ptr[13] = codegen_mem_store_double;
    ptr[14] = codegen_fp_round;
    ptr[15] = codegen_fp_round_quad;
    ptr[16] = codegen_gpf_rout;
    ptr[17] = codegen_ss_rout;
    ptr[18] = codegen_exit_rout;
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    ptr[19] = codegen_link_rout;
    ptr[20] = codegen_link_set_rout;
    ptr[21] = codegen_link_tail;
    ptr[22] = codegen_link_tail_ret;
#    else
    ptr[19] = NULL;
    ptr[20] = NULL;
    ptr[21] = NULL;
    ptr[22] = NULL;
#    endif
    for (i = 0; i < 23 && n < max; i++) {
        if (ptr[i]) {
            addr[n]   = ptr[i];
            name[n++] = fixed[i];
        }
    }
    for (a = 0; a < 2; a++)
        for (b = 0; b < 3; b++)
            for (c = 0; c < 2; c++)
                if (n < max && n < 64 && codegen_rep_rout[a][b][c]) {
                    snprintf(names[n], sizeof(names[n]), "rep_%s%d%s", a ? "stos" : "movs", 8 << b, c ? "_a32" : "");
                    addr[n] = codegen_rep_rout[a][b][c];
                    name[n] = names[n];
                    n++;
                }
    for (a = 0; a < 5; a++)
        if (n < max && n < 64 && codegen_load_seg_rout[a]) {
            snprintf(names[n], sizeof(names[n]), "load_seg_%d", a);
            addr[n]   = codegen_load_seg_rout[a];
            name[n] = names[n];
            n++;
        }
    for (a = 0; a < 2; a++)
        for (b = 0; b < 2; b++) {
            if (n < max && n < 64 && codegen_retf_rout[a][b]) {
                snprintf(names[n], sizeof(names[n]), "retf_%d_%d", a, b);
                addr[n] = codegen_retf_rout[a][b];
                name[n] = names[n];
                n++;
            }
            if (n < max && n < 64 && codegen_call_far_rout[a][b]) {
                snprintf(names[n], sizeof(names[n]), "call_far_%d_%d", a, b);
                addr[n] = codegen_call_far_rout[a][b];
                name[n] = names[n];
                n++;
            }
        }
    *end = codegen_stubs_end;
    return n;
}
#    endif

#endif
