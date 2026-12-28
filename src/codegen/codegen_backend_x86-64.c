#if defined __amd64__ || defined _M_X64

#    include <stddef.h>
#    include <stdlib.h>
#    include <stdint.h>
#    include <stdio.h>
#    include <stdarg.h>
#    include <86box/86box.h>
#    include "cpu.h"
#    include <86box/mem.h>
#    include <86box/plat.h>

#    include "codegen.h"
#    include "codegen_allocator.h"
#    include "codegen_backend.h"
#    include "codegen_backend_x86-64_defs.h"
#    include "codegen_backend_x86-64_ops.h"
#    include "codegen_backend_x86-64_ops_helpers.h"
#    include "codegen_backend_x86-64_ops_sse.h"
#    include "codegen_ir_defs.h"
#    include "codegen_link.h"
#    include <86box/dynarec_stats.h>
#    include "codegen_ops_rep.h"
#    include "codegen_reg.h"
#    include "x86.h"
#    include "x86seg_common.h"
#    include "x86seg.h"
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
#        include <86box/nmi.h>
#        include <86box/timer.h>
#    endif

#    if defined(__linux__) || defined(__APPLE__)
#        include <sys/mman.h>
#        include <unistd.h>
#    endif
#    if defined WIN32 || defined _WIN32 || defined _WIN32
#        include <windows.h>
#    endif
#    include <string.h>
#    ifdef _MSC_VER
#        include <intrin.h>
#    endif

void *codegen_mem_load_byte;
void *codegen_mem_load_word;
void *codegen_mem_load_long;
void *codegen_mem_load_quad;
void *codegen_mem_load_single;
void *codegen_mem_load_double;

void *codegen_mem_store_byte;
void *codegen_mem_store_word;
void *codegen_mem_store_long;
void *codegen_mem_store_byte_tracked;
void *codegen_mem_store_word_tracked;
void *codegen_mem_store_long_tracked;
void *codegen_mem_load_word_ea;
void *codegen_mem_load_long_ea;

void *codegen_mem_store_quad;
void *codegen_mem_store_single;
void *codegen_mem_store_double;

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
  it; a larger one gets an arm in the block.*/
#    define EXIT_CHARGED_EXIT 128
#    define EXIT_CHARGED_GPF  64
#    define EXIT_CHARGED_SS   32
static void *codegen_exit_charged[EXIT_CHARGED_EXIT];
static void *codegen_gpf_charged[EXIT_CHARGED_GPF];
static void *codegen_ss_charged[EXIT_CHARGED_SS];

#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
codegen_link_slot_t codegen_link_slots[CODEGEN_LINK_ROWS][CODEGEN_LINK_SLOTS];

static void *codegen_link_rout;
static void *codegen_stubs_end;
/*Exits emitted so far for the block being compiled; each gets its own slot*/
static int link_site;

/*Direct exits: a linked exit jumps to a link area at the end of its block.*/
#        define LINK_AREA_BYTES 400

/*Each slot's exit JMP and link area, NULL for none.*/
uint8_t *codegen_link_site_jmp[CODEGEN_LINK_SITES];
static uint8_t *link_site_area[CODEGEN_LINK_SITES];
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
/*Spill slots: owner block, next slot of that block, first slot of each block, and the free list.*/
static uint32_t link_spill_owner[CODEGEN_LINK_SPILL];
static uint32_t link_spill_next[CODEGEN_LINK_SPILL];
static uint32_t link_spill_head[BLOCK_SIZE];
static uint32_t link_spill_free[CODEGEN_LINK_SPILL];
static int      link_spill_free_nr = -1;
/*Most areas one block gets: its own three sites and spill sites*/
#        define LINK_AREAS_MAX 8
/*mem_map_gen when the last block was entered.*/
uint32_t codegen_link_map_seen;

static void *codegen_link_tail;
/*Tail for a target that spans two pages.*/
static void *codegen_link_tail2;
/*List of the sites linked to each target block, as site + 1.*/
static uint32_t link_direct_head[BLOCK_SIZE];
static uint32_t link_site_next[CODEGEN_LINK_SITES];
static uint32_t link_site_prev[CODEGEN_LINK_SITES];
static uint32_t link_site_target[CODEGEN_LINK_SITES]; /*target block + 1, 0 = not linked*/
/*Sites of the block being compiled that need a link area.*/
static int link_areas_pending[LINK_AREAS_MAX];
static int link_areas_nr;
/*Return sites: exits a guest return may enter from any block.*/
#        define LINK_RET_AREA_BYTES 448
static uint8_t link_site_ret[CODEGEN_LINK_SITES];
static int     link_exit_ret;
/*Table slots: jump targets of the table exits, and their link areas.*/
static void *link_table_jmp[CODEGEN_LINK_TABLE];
static void *link_table_areas;
/*Shadow frames on the host stack below the C loop's block frame*/
uint32_t codegen_ss_depth;
/*Sites waiting for their target's run count to end.*/
#        define LINK_DIRECT_WAIT 4096
static uint32_t link_direct_wait[LINK_DIRECT_WAIT];
static uint32_t link_direct_wait_rd;
static uint32_t link_direct_wait_wr;
/*1 while the site is in link_direct_wait.*/
static uint8_t link_site_queued[CODEGEN_LINK_SITES];
int             codegen_link_direct_waiting;
#    endif

host_reg_def_t codegen_host_reg_list[CODEGEN_HOST_REGS] = {
  /*R13-R15 are callee-saved and already saved by the block prologue. They
  come first so that registers never accessed by byte settle there, leaving
  the three with byte forms to the rest*/
    {REG_R13,  HOST_REG_FLAG_NO_BYTE},
    { REG_R14, HOST_REG_FLAG_NO_BYTE},
    { REG_R15, HOST_REG_FLAG_NO_BYTE},
  /*Note: while EAX and EDX are normally volatile registers under x86
  calling conventions, the recompiler will explicitly save and restore
  them across funcion calls*/
    { REG_EAX, 0},
    { REG_EBX, 0},
    { REG_EDX, 0}
};

/* The Windows x64 frame: the 32 bytes of home space a called function may
   store its arguments in, the block temporaries above them (codegen_reg.c,
   ending at 0x50), then XMM6 and XMM7 as the caller left them. 0x78 keeps
   RSP 16-byte aligned after the eight pushes and the return address. */
#define CODEGEN_WIN64_FRAME 0x78
#define CODEGEN_XMM6_SAVE   0x50
#define CODEGEN_XMM7_SAVE   0x60

/*Shadow return frame: guest return pc, host return address and a block frame. A multiple of 16.*/
#define SS_FRAME_BYTES 0x50
#define SS_ENTRY_BYTES (SS_FRAME_BYTES + 16)
#define SS_DEPTH_MAX   32
#define SS_EMIT_BYTES  160 /*room for ss_call_emit or ss_ret_emit with counters*/
#if defined(_WIN64) && (CODEGEN_XMM6_SAVE > SS_FRAME_BYTES)
#    error "shadow frame smaller than the block temporaries"
#endif

host_reg_def_t codegen_host_fp_reg_list[CODEGEN_HOST_FP_REGS] = {
#    if _WIN64
  /*Windows x86-64 calling convention preserves XMM6-XMM15*/
    {REG_XMM6,  0                     },
    { REG_XMM7, 0                     },
#    else
    /*System V AMD64 calling convention does not preserve any XMM registers*/
    { REG_XMM6, HOST_REG_FLAG_VOLATILE },
    { REG_XMM7, HOST_REG_FLAG_VOLATILE },
#    endif
    { REG_XMM1, HOST_REG_FLAG_VOLATILE},
    { REG_XMM2, HOST_REG_FLAG_VOLATILE},
    { REG_XMM3, HOST_REG_FLAG_VOLATILE},
    { REG_XMM4, HOST_REG_FLAG_VOLATILE},
    { REG_XMM5, HOST_REG_FLAG_VOLATILE}
};

/*A misaligned load that stays inside its page and has a read lookup: what
  readmemwl(), readmemll() and readmemql() do on their in-page branch, the
  high_page clear they do on entry, the timing_misaligned charge under the
  same Cyrix alignment rule and the load through the lookup. A page crossing
  or a missing lookup jumps back to the C path at c_path.
  In - ECX = address, RSI = readlookup2[] entry
  Out - ECX or XMM_TEMP = data, ESI = 0
  Corrupts EDI*/
static void
build_load_misaligned(codeblock_t *block, int size, int is_float, uint8_t *c_path)
{
    uint8_t *to_c[2];
    uint8_t *charge = NULL;
    uint8_t *skip   = NULL;

    host_x86_MOV32_REG_REG(block, REG_EDI, REG_ECX);
    host_x86_AND32_REG_IMM(block, REG_EDI, 0xfff);
    host_x86_CMP32_REG_IMM(block, REG_EDI, 0x1000 - size);
    to_c[0] = host_x86_JNBE_short(block);
    host_x86_CMP64_REG_IMM(block, REG_RSI, (uint32_t) -1);
    to_c[1] = host_x86_JZ_short(block);

    /*readmem*l() clears high_page on every call; checkio()'s I/O map read
      through readmemw_n() does not and would see a stale one*/
    host_x86_MOV8_ABS_IMM(block, &high_page, 0);

    /*The two globals are read through RDI: MOV32_REG_ABS may use R9*/
    if (size != 8) {
        host_x86_MOV64_REG_IMM(block, REG_RDI, (uint64_t) (uintptr_t) &cpu_cyrix_alignment);
        host_x86_MOV32_REG_BASE_OFFSET(block, REG_EDI, REG_RDI, 0);
        host_x86_TEST32_REG(block, REG_EDI, REG_EDI);
        charge = host_x86_JZ_short(block);
        host_x86_MOV32_REG_REG(block, REG_EDI, REG_ECX);
        host_x86_AND32_REG_IMM(block, REG_EDI, 7);
        if (size == 2) {
            host_x86_CMP32_REG_IMM(block, REG_EDI, 7);
            skip = host_x86_JNZ_short(block);
        } else {
            host_x86_CMP32_REG_IMM(block, REG_EDI, 4);
            skip = host_x86_JBE_short(block);
        }
        *charge = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) charge) - 1;
    }
    host_x86_MOV64_REG_IMM(block, REG_RDI, (uint64_t) (uintptr_t) &timing_misaligned);
    host_x86_MOV32_REG_BASE_OFFSET(block, REG_EDI, REG_RDI, 0);
    host_x86_SUB32_ABS_REG(block, &cpu_state._cycles, REG_EDI);
    if (skip)
        *skip = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) skip) - 1;

    if (size == 2 && !is_float)
        host_x86_MOVZX_BASE_INDEX_32_16(block, REG_ECX, REG_RSI, REG_RCX);
    else if (size == 4 && !is_float)
        host_x86_MOV32_REG_BASE_INDEX(block, REG_ECX, REG_RSI, REG_RCX);
    else if (size == 4 && is_float)
        host_x86_CVTSS2SD_XREG_BASE_INDEX(block, REG_XMM_TEMP, REG_RSI, REG_RCX);
    else
        host_x86_MOVQ_XREG_BASE_INDEX(block, REG_XMM_TEMP, REG_RSI, REG_RCX);
    host_x86_XOR32_REG_REG(block, REG_ESI, REG_ESI);
    host_x86_RET(block);

    for (int c = 0; c < 2; c++)
        *to_c[c] = (uint8_t) ((uintptr_t) c_path - (uintptr_t) to_c[c]) - 1;
}

/*ea_rule: take the direct load whenever the address is aligned or at most
  0xffc into its page, as the interpreter's geteaw()/geteal() do (eal_r up
  to 0xffc, then the memory macro's test); readmemwl and readmemll charge
  timing_misaligned only on the slow path.*/
static void
build_load_routine(codeblock_t *block, int size, int is_float, int ea_rule)
{
    uint8_t *branch_offset;
    uint8_t *misaligned_offset = NULL;
    uint8_t *aligned_offset;
    uint8_t *c_path;

    /*In - ESI = address
      Out - ECX = data, ESI = abrt*/
    /*MOV ECX, ESI
      SHR ESI, 12
      MOV RSI, [readlookup2+ESI*4]
      CMP ESI, -1
      JNZ +
      MOVZX ECX, B[RSI+RCX]
      XOR ESI,ESI
      RET
    * PUSH EAX
      PUSH EDX
      PUSH ECX
      CALL readmembl
      POP ECX
      POP EDX
      POP EAX
      MOVZX ECX, AL
      RET
    */
    host_x86_MOV32_REG_REG(block, REG_ECX, REG_ESI);
    host_x86_SHR32_IMM(block, REG_ESI, 12);
    host_x86_MOV64_REG_IMM(block, REG_RDI, (uint64_t) (uintptr_t) readlookup2);
    host_x86_MOV64_REG_BASE_INDEX_SHIFT(block, REG_RSI, REG_RDI, REG_RSI, 3);
    if (ea_rule) {
        host_x86_TEST32_REG_IMM(block, REG_ECX, size - 1);
        aligned_offset = host_x86_JZ_short(block);
        host_x86_MOV32_REG_REG(block, REG_EDI, REG_ECX);
        host_x86_AND32_REG_IMM(block, REG_EDI, 0xfff);
        host_x86_CMP32_REG_IMM(block, REG_EDI, 0xffc);
        misaligned_offset = host_x86_JNBE_short(block);
        *aligned_offset   = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) aligned_offset) - 1;
    } else if (size != 1) {
        host_x86_TEST32_REG_IMM(block, REG_ECX, size - 1);
        misaligned_offset = host_x86_JNZ_short(block);
    }
    host_x86_CMP64_REG_IMM(block, REG_RSI, (uint32_t) -1);
    branch_offset = host_x86_JZ_short(block);
    if (size == 1 && !is_float)
        host_x86_MOVZX_BASE_INDEX_32_8(block, REG_ECX, REG_RSI, REG_RCX);
    else if (size == 2 && !is_float)
        host_x86_MOVZX_BASE_INDEX_32_16(block, REG_ECX, REG_RSI, REG_RCX);
    else if (size == 4 && !is_float)
        host_x86_MOV32_REG_BASE_INDEX(block, REG_ECX, REG_RSI, REG_RCX);
    else if (size == 4 && is_float)
        host_x86_CVTSS2SD_XREG_BASE_INDEX(block, REG_XMM_TEMP, REG_RSI, REG_RCX);
    else if (size == 8)
        host_x86_MOVQ_XREG_BASE_INDEX(block, REG_XMM_TEMP, REG_RSI, REG_RCX);
    else
        fatal("build_load_routine: size=%i\n", size);
    host_x86_XOR32_REG_REG(block, REG_ESI, REG_ESI);
    host_x86_RET(block);

    *branch_offset = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) branch_offset) - 1;
    if (ea_rule)
        *misaligned_offset = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) misaligned_offset) - 1;
    c_path = &block_write_data[block_pos];
    host_x86_PUSH(block, REG_RAX);
    host_x86_PUSH(block, REG_RDX);
#    if _WIN64
    host_x86_SUB64_REG_IMM(block, REG_RSP, 0x28);
    // host_x86_MOV32_REG_REG(block, REG_ECX, uop->imm_data);
#    else
    /* Align RSP to 16: entry RSP%16=8 (after CALL from JIT block), two PUSHes
       leave it at 8; subtract 8 more to satisfy the SysV ABI before calling C. */
    host_x86_SUB64_REG_IMM(block, REG_RSP, 0x8);
    host_x86_MOV32_REG_REG(block, REG_EDI, REG_ECX);
#    endif
    if (size == 1 && !is_float) {
        host_x86_CALL(block, (void *) readmembl);
        host_x86_MOVZX_REG_32_8(block, REG_ECX, REG_EAX);
    } else if (size == 2 && !is_float) {
        host_x86_CALL(block, ea_rule ? (void *) readmemwl_eam : (void *) readmemwl);
        host_x86_MOVZX_REG_32_16(block, REG_ECX, REG_EAX);
    } else if (size == 4 && !is_float) {
        host_x86_CALL(block, ea_rule ? (void *) readmemll_eam : (void *) readmemll);
        host_x86_MOV32_REG_REG(block, REG_ECX, REG_EAX);
    } else if (size == 4 && is_float) {
        host_x86_CALL(block, (void *) readmemll);
        host_x86_MOVD_XREG_REG(block, REG_XMM_TEMP, REG_EAX);
        host_x86_CVTSS2SD_XREG_XREG(block, REG_XMM_TEMP, REG_XMM_TEMP);
    } else if (size == 8) {
        host_x86_CALL(block, (void *) readmemql);
        host_x86_MOVQ_XREG_REG(block, REG_XMM_TEMP, REG_RAX);
    }
#    if _WIN64
    host_x86_ADD64_REG_IMM(block, REG_RSP, 0x28);
#    else
    host_x86_ADD64_REG_IMM(block, REG_RSP, 0x8);
#    endif
    host_x86_POP(block, REG_RDX);
    host_x86_POP(block, REG_RAX);
    host_x86_MOVZX_REG_ABS_32_8(block, REG_ESI, &cpu_state.abrt);
    host_x86_RET(block);

    if (!ea_rule && size != 1) {
        *misaligned_offset = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) misaligned_offset) - 1;
        build_load_misaligned(block, size, is_float, c_path);
    }
}

#    if !defined(USE_GDBSTUB)
static void
jump_long_here(uint32_t *jump_p)
{
    *jump_p = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) jump_p + 4);
}

/*R9 = page->mem: high_page = 0 as writemem*l() leaves it, the data stored at
  R9 + (EDI & 0xfff), ESI = 0 (no abort), return*/
static void
build_store_data(codeblock_t *block, int size)
{
    host_x86_MOV8_ABS_IMM(block, &high_page, 0);
    host_x86_MOV32_REG_REG(block, REG_R8, REG_EDI);
    host_x86_AND32_REG_IMM(block, REG_R8, 0xfff);
    if (size == 1)
        host_x86_MOV8_BASE_INDEX_REG(block, REG_R9, REG_R8, REG_ECX);
    else if (size == 2)
        host_x86_MOV16_BASE_INDEX_REG(block, REG_R9, REG_R8, REG_ECX);
    else
        host_x86_MOV32_BASE_INDEX_REG(block, REG_R9, REG_R8, REG_ECX);
    host_x86_XOR32_REG_REG(block, REG_ESI, REG_ESI);
    host_x86_RET(block);
}

/*An aligned byte, word or dword store to a RAM page whose writes are tracked
  (page_lookup): what writemem*l() and mem_write_ram*_page() do, without the
  two calls. The store never reaches the next 64-byte chunk, so only one dirty
  bit and one byte-mask word change. writemem*l()'s addr64 and addr64a[] are
  left alone: every user fills them before reading them. Anything else jumps
  through to_c[] to the C path with EDI and ECX unchanged. All jumps are
  rel32, as this code may run across code chunks.
  In - EDI = address, ECX = data
  Corrupts RSI, R8-R11, and RCX and RDI once the data is stored.
  Returns the number of to_c[] jumps.*/
static int
build_store_tracked(codeblock_t *block, int size, uint32_t **to_c)
{
    uint32_t *done[3];
    uint32_t *marked[2];
    uint32_t *fast_skip[4];
    uint32_t *tier2;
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

    /*No armed debug breakpoint is tested for: arming one empties page_lookup
      (cpu_dr7_update() -> flushmmucache_nopc()), and addwritelookup_remapped()
      makes no entry while one is armed, so a page found here has none.
      RSI = page*/
    host_x86_MOV32_REG_REG(block, REG_ESI, REG_EDI);
    host_x86_SHR32_IMM(block, REG_ESI, 12);
    host_x86_MOV64_REG_TABLE_INDEX(block, REG_RSI, REG_R8, page_lookup, REG_RSI);
    host_x86_TEST64_REG(block, REG_RSI, REG_RSI);
    to_c[nr_to_c++] = host_x86_JZ_long(block);

    /*A chunk in store_full_mask holds no code and all its bytes are dirty:
      the marking below would change nothing, so only the data is stored. A
      bit is only set on a RAM page with the RAM write handlers, and cleared
      before either changes (mem_set_page_byte_masks()), so neither needs
      testing here. Compiled code never runs while codegen_in_recompile is
      set. mem_logical_addr is not written: every reader of it is reached
      through a caller that writes it first.
      R9 = page->mem, R10 = chunk; BT takes its bit number modulo 64*/
    host_x86_MOV64_REG_BASE_OFFSET(block, REG_R9, REG_RSI, offsetof(page_t, mem));
    host_x86_MOV64_REG_BASE_OFFSET(block, REG_R8, REG_RSI, offsetof(page_t, store_full_mask));
    host_x86_MOV32_REG_REG(block, REG_R10, REG_EDI);
    host_x86_SHR32_IMM(block, REG_R10, 6);
    host_x86_BT64_REG_REG(block, REG_R8, REG_R10);
    tier2 = host_x86_JNB_long(block);
    build_store_data(block, size);

    /*A chunk in store_fast_mask holds no code and is dirty: when the store's
      bytes are dirty too, the same holds. R8 = the store's bits in the
      byte_dirty_mask dword holding them (SHL takes its count modulo 32; an
      aligned store never crosses a dword of the mask). ECX is kept in R11
      meanwhile.*/
    jump_long_here(tier2);
    host_x86_MOV64_REG_BASE_OFFSET(block, REG_R8, REG_RSI, offsetof(page_t, store_fast_mask));
    host_x86_BT64_REG_REG(block, REG_R8, REG_R10);
    marked[0] = host_x86_JNB_long(block);
    host_x86_MOV32_REG_REG(block, REG_R11, REG_ECX);
    host_x86_MOV32_REG_REG(block, REG_ECX, REG_EDI);
    host_x86_MOV32_REG_IMM(block, REG_R8, byte_mask);
    host_x86_SHL32_CL(block, REG_R8);
    host_x86_MOV32_REG_REG(block, REG_ECX, REG_R11);
    /*R10 = (chunk * 8) + (bit 5 of the address) * 4*/
    host_x86_MOV32_REG_REG(block, REG_R10, REG_EDI);
    host_x86_SHR32_IMM(block, REG_R10, 3);
    host_x86_AND32_REG_IMM(block, REG_R10, 0x1fc);
    host_x86_MOV64_REG_BASE_OFFSET(block, REG_R9, REG_RSI, offsetof(page_t, byte_dirty_mask));
    host_x86_MOV32_REG_BASE_INDEX(block, REG_R9, REG_R9, REG_R10);
    host_x86_OR32_REG_REG(block, REG_R8, REG_R9);
    host_x86_CMP32_REG_REG(block, REG_R8, REG_R9);
    marked[1] = host_x86_JNZ_long(block);
    host_x86_MOV64_REG_BASE_OFFSET(block, REG_R9, REG_RSI, offsetof(page_t, mem));
    build_store_data(block, size);

    for (int c = 0; c < 2; c++)
        jump_long_here(marked[c]);
    host_x86_MOV32_REG_ABS(block, REG_R8, &codegen_in_recompile);
    host_x86_TEST32_REG(block, REG_R8, REG_R8);
    to_c[nr_to_c++] = host_x86_JNZ_long(block);
    host_x86_MOV64_REG_BASE_OFFSET(block, REG_R9, REG_RSI, write_offset);
    host_x86_MOV64_REG_IMM(block, REG_R8, (uint64_t) (uintptr_t) write_fn);
    host_x86_CMP64_REG_REG(block, REG_R9, REG_R8);
    to_c[nr_to_c++] = host_x86_JNZ_long(block);

    /*R9 = page->mem*/
    host_x86_MOV64_REG_BASE_OFFSET(block, REG_R9, REG_RSI, offsetof(page_t, mem));
    host_x86_CMP64_REG_IMM(block, REG_R9, 0);
    to_c[nr_to_c++] = host_x86_JZ_long(block);
    host_x86_MOV64_REG_IMM(block, REG_R8, (uint64_t) (uintptr_t) page_ff);
    host_x86_CMP64_REG_REG(block, REG_R9, REG_R8);
    to_c[nr_to_c++] = host_x86_JZ_long(block);

    host_x86_MOV32_ABS_REG(block, &mem_logical_addr, REG_EDI);
    host_x86_MOV8_ABS_IMM(block, &high_page, 0);

    /*Unchanged data: no store and no dirty bits. The callers leave the bits of
      ECX above a byte or word undefined, and the C functions take the data as
      uint8_t or uint16_t.*/
    host_x86_MOV32_REG_REG(block, REG_R8, REG_EDI);
    host_x86_AND32_REG_IMM(block, REG_R8, 0xfff);
    if (size == 1) {
        host_x86_MOVZX_REG_32_8(block, REG_ECX, REG_ECX);
        host_x86_MOVZX_BASE_INDEX_32_8(block, REG_R10, REG_R9, REG_R8);
    } else if (size == 2) {
        host_x86_MOVZX_REG_32_16(block, REG_ECX, REG_ECX);
        host_x86_MOVZX_BASE_INDEX_32_16(block, REG_R10, REG_R9, REG_R8);
    } else
        host_x86_MOV32_REG_BASE_INDEX(block, REG_R10, REG_R9, REG_R8);
    host_x86_CMP32_REG_REG(block, REG_R10, REG_ECX);
    done[0] = host_x86_JZ_long(block);
    if (size == 1)
        host_x86_MOV8_BASE_INDEX_REG(block, REG_R9, REG_R8, REG_ECX);
    else if (size == 2)
        host_x86_MOV16_BASE_INDEX_REG(block, REG_R9, REG_R8, REG_ECX);
    else
        host_x86_MOV32_BASE_INDEX_REG(block, REG_R9, REG_R8, REG_ECX);

    /*R8 = 64-byte chunk, R10 = its dirty_mask bit*/
    host_x86_MOV32_REG_REG(block, REG_ECX, REG_EDI);
    host_x86_SHR32_IMM(block, REG_ECX, 6);
    host_x86_AND32_REG_IMM(block, REG_ECX, 63);
    host_x86_MOV32_REG_REG(block, REG_R8, REG_ECX);
    host_x86_MOV32_REG_IMM(block, REG_R10, 1);
    host_x86_SHL64_CL(block, REG_R10);
    host_x86_OR64_BASE_OFFSET_REG(block, REG_RSI, offsetof(page_t, dirty_mask), REG_R10);

    /*R11 = byte_mask*/
    host_x86_MOV32_REG_REG(block, REG_ECX, REG_EDI);
    host_x86_AND32_REG_IMM(block, REG_ECX, 63);
    host_x86_MOV32_REG_IMM(block, REG_R11, byte_mask);
    host_x86_SHL64_CL(block, REG_R11);
    host_x86_MOV64_REG_BASE_OFFSET(block, REG_R9, REG_RSI, offsetof(page_t, byte_dirty_mask));
    host_x86_OR64_BASE_INDEX_SHIFT_REG(block, REG_R9, REG_R8, 3, REG_R11);

    /*The chunk's dirty bit is set now: one with no code of either kind, of a
      page with its own byte masks, goes into store_fast_mask*/
    host_x86_MOV64_REG_BASE_OFFSET(block, REG_R9, REG_RSI, offsetof(page_t, store_fast_mask));
    host_x86_TEST64_REG(block, REG_R9, REG_R10);
    fast_skip[0] = host_x86_JNZ_long(block);
    host_x86_MOV32_REG_BASE_OFFSET(block, REG_ECX, REG_RSI, offsetof(page_t, byte_masks_own));
    host_x86_TEST8_REG_IMM(block, REG_ECX, 0xff);
    fast_skip[1] = host_x86_JZ_long(block);
    host_x86_MOV64_REG_BASE_OFFSET(block, REG_RDI, REG_RSI, offsetof(page_t, code_present_mask));
    host_x86_TEST64_REG(block, REG_RDI, REG_R10);
    fast_skip[2] = host_x86_JNZ_long(block);
    host_x86_MOV64_REG_BASE_OFFSET(block, REG_RDI, REG_RSI, offsetof(page_t, byte_code_present_mask));
    host_x86_MOV64_REG_BASE_INDEX_SHIFT(block, REG_RDI, REG_RDI, REG_R8, 3);
    host_x86_TEST64_REG(block, REG_RDI, REG_RDI);
    fast_skip[3] = host_x86_JNZ_long(block);
    host_x86_OR64_BASE_OFFSET_REG(block, REG_RSI, offsetof(page_t, store_fast_mask), REG_R10);

    /*A chunk in store_fast_mask whose bytes are now all dirty goes into
      store_full_mask*/
    jump_long_here(fast_skip[0]);
    host_x86_MOV64_REG_BASE_OFFSET(block, REG_R9, REG_RSI, offsetof(page_t, byte_dirty_mask));
    host_x86_MOV64_REG_BASE_INDEX_SHIFT(block, REG_R9, REG_R9, REG_R8, 3);
    host_x86_CMP64_REG_IMM(block, REG_R9, (uint32_t) -1);
    full_skip = host_x86_JNZ_long(block);
    host_x86_OR64_BASE_OFFSET_REG(block, REG_RSI, offsetof(page_t, store_full_mask), REG_R10);
    jump_long_here(full_skip);
    for (int c = 1; c < 4; c++)
        jump_long_here(fast_skip[c]);

    /*A page not yet on the evict list goes on it when the store hits code*/
    host_x86_MOV32_REG_BASE_OFFSET(block, REG_EDI, REG_RSI, offsetof(page_t, evict_prev));
    host_x86_CMP32_REG_IMM(block, REG_EDI, EVICT_NOT_IN_LIST);
    done[1] = host_x86_JNZ_long(block);
    host_x86_MOV64_REG_BASE_OFFSET(block, REG_RDI, REG_RSI, offsetof(page_t, code_present_mask));
    host_x86_TEST64_REG(block, REG_RDI, REG_R10);
    add_evict = host_x86_JNZ_long(block);
    host_x86_MOV64_REG_BASE_OFFSET(block, REG_RDI, REG_RSI, offsetof(page_t, byte_code_present_mask));
    host_x86_MOV64_REG_BASE_INDEX_SHIFT(block, REG_RDI, REG_RDI, REG_R8, 3);
    host_x86_TEST64_REG(block, REG_RDI, REG_R11);
    done[2] = host_x86_JZ_long(block);
    jump_long_here(add_evict);
    host_x86_PUSH(block, REG_RAX);
    host_x86_PUSH(block, REG_RDX);
#        if _WIN64
    host_x86_SUB64_REG_IMM(block, REG_RSP, 0x28);
    host_x86_MOV64_REG_REG(block, REG_RCX, REG_RSI);
#        else
    host_x86_SUB64_REG_IMM(block, REG_RSP, 0x8);
    host_x86_MOV64_REG_REG(block, REG_RDI, REG_RSI);
#        endif
    host_x86_CALL(block, (void *) page_add_to_evict_list);
#        if _WIN64
    host_x86_ADD64_REG_IMM(block, REG_RSP, 0x28);
#        else
    host_x86_ADD64_REG_IMM(block, REG_RSP, 0x8);
#        endif
    host_x86_POP(block, REG_RDX);
    host_x86_POP(block, REG_RAX);

    for (int c = 0; c < 3; c++)
        jump_long_here(done[c]);
    host_x86_XOR32_REG_REG(block, REG_ESI, REG_ESI);
    host_x86_RET(block);

    return nr_to_c;
}
#    endif

/*A misaligned store that stays inside its page and has a write lookup: what
  writememwl(), writememll() and writememql() do on their in-page branch,
  high_page cleared, the timing_misaligned charge under the same Cyrix
  alignment rule and the store through the lookup. The C functions store
  through a valid write lookup on this branch before any page_lookup test
  (a ring-3 held carry can have both), so nothing is marked dirty. A page
  crossing or a missing lookup jumps back to the C path at c_path with EDI and
  ECX unchanged; the lookup entry is loaded again, as the tracked entry is
  called without it.
  In - EDI = address, ECX or XMM_TEMP = data
  Out - ESI = 0
  Corrupts RSI, R8*/
static void
build_store_misaligned(codeblock_t *block, int size, int is_float, uint8_t *c_path)
{
    uint32_t *to_c[2];
    uint8_t  *charge = NULL;
    uint8_t  *skip   = NULL;

    host_x86_MOV32_REG_REG(block, REG_R8, REG_EDI);
    host_x86_AND32_REG_IMM(block, REG_R8, 0xfff);
    host_x86_CMP32_REG_IMM(block, REG_R8, 0x1000 - size);
    to_c[0] = host_x86_JNBE_long(block);
    host_x86_MOV32_REG_REG(block, REG_ESI, REG_EDI);
    host_x86_SHR32_IMM(block, REG_ESI, 12);
    host_x86_MOV64_REG_IMM(block, REG_R8, (uint64_t) (uintptr_t) writelookup2);
    host_x86_MOV64_REG_BASE_INDEX_SHIFT(block, REG_RSI, REG_R8, REG_RSI, 3);
    host_x86_CMP64_REG_IMM(block, REG_RSI, (uint32_t) -1);
    to_c[1] = host_x86_JZ_long(block);

    host_x86_MOV8_ABS_IMM(block, &high_page, 0);

    if (size != 8) {
        host_x86_MOV64_REG_IMM(block, REG_R8, (uint64_t) (uintptr_t) &cpu_cyrix_alignment);
        host_x86_MOV32_REG_BASE_OFFSET(block, REG_R8, REG_R8, 0);
        host_x86_TEST32_REG(block, REG_R8, REG_R8);
        charge = host_x86_JZ_short(block);
        host_x86_MOV32_REG_REG(block, REG_R8, REG_EDI);
        host_x86_AND32_REG_IMM(block, REG_R8, 7);
        if (size == 2) {
            host_x86_CMP32_REG_IMM(block, REG_R8, 7);
            skip = host_x86_JNZ_short(block);
        } else {
            host_x86_CMP32_REG_IMM(block, REG_R8, 4);
            skip = host_x86_JBE_short(block);
        }
        *charge = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) charge) - 1;
    }
    host_x86_MOV64_REG_IMM(block, REG_R8, (uint64_t) (uintptr_t) &timing_misaligned);
    host_x86_MOV32_REG_BASE_OFFSET(block, REG_R8, REG_R8, 0);
    host_x86_SUB32_ABS_REG(block, &cpu_state._cycles, REG_R8);
    if (skip)
        *skip = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) skip) - 1;

    if (size == 2)
        host_x86_MOV16_BASE_INDEX_REG(block, REG_RSI, REG_RDI, REG_ECX);
    else if (size == 4 && !is_float)
        host_x86_MOV32_BASE_INDEX_REG(block, REG_RSI, REG_RDI, REG_ECX);
    else if (size == 4 && is_float)
        host_x86_MOVD_BASE_INDEX_XREG(block, REG_RSI, REG_RDI, REG_XMM_TEMP);
    else
        host_x86_MOVQ_BASE_INDEX_XREG(block, REG_RSI, REG_RDI, REG_XMM_TEMP);
    host_x86_XOR32_REG_REG(block, REG_ESI, REG_ESI);
    host_x86_RET(block);

    for (int c = 0; c < 2; c++)
        *to_c[c] = (uintptr_t) c_path - ((uintptr_t) to_c[c] + 4);
}

static void
build_store_routine(codeblock_t *block, int size, int is_float)
{
    uint8_t  *branch_offset;
    uint8_t  *misaligned_offset = NULL;
    uint8_t  *c_path;
#    if !defined(USE_GDBSTUB)
    uint32_t *misaligned_long  = NULL;
    uint32_t *misaligned_entry = NULL;
#    endif

    /*In - ECX = data, ESI = address
      Out - ESI = abrt
      Corrupts EDI*/
    /*MOV EDI, ESI
      SHR ESI, 12
      MOV ESI, [writelookup2+ESI*4]
      CMP ESI, -1
      JNZ +
      MOV [RSI+RDI], ECX
      XOR ESI,ESI
      RET
    * PUSH EAX
      PUSH EDX
      PUSH ECX
      CALL writemembl
      POP ECX
      POP EDX
      POP EAX
      MOVZX ECX, AL
      RET
    */
    host_x86_MOV32_REG_REG(block, REG_EDI, REG_ESI);
    host_x86_SHR32_IMM(block, REG_ESI, 12);
    host_x86_MOV64_REG_IMM(block, REG_R8, (uint64_t) (uintptr_t) writelookup2);
    host_x86_MOV64_REG_BASE_INDEX_SHIFT(block, REG_RSI, REG_R8, REG_RSI, 3);
    if (size != 1) {
        host_x86_TEST32_REG_IMM(block, REG_EDI, size - 1);
#    if !defined(USE_GDBSTUB)
        /*The tracked path lies between this jump and the C path*/
        if (size <= 4 && !is_float)
            misaligned_long = host_x86_JNZ_long(block);
        else
#    endif
            misaligned_offset = host_x86_JNZ_short(block);
    }
    host_x86_CMP64_REG_IMM(block, REG_RSI, (uint32_t) -1);
    branch_offset = host_x86_JZ_short(block);
    if (size == 1 && !is_float)
        host_x86_MOV8_BASE_INDEX_REG(block, REG_RSI, REG_RDI, REG_ECX);
    else if (size == 2 && !is_float)
        host_x86_MOV16_BASE_INDEX_REG(block, REG_RSI, REG_RDI, REG_ECX);
    else if (size == 4 && !is_float)
        host_x86_MOV32_BASE_INDEX_REG(block, REG_RSI, REG_RDI, REG_ECX);
    else if (size == 4 && is_float)
        host_x86_MOVD_BASE_INDEX_XREG(block, REG_RSI, REG_RDI, REG_XMM_TEMP);
    else if (size == 8)
        host_x86_MOVQ_BASE_INDEX_XREG(block, REG_RSI, REG_RDI, REG_XMM_TEMP);
    else
        fatal("build_store_routine: size=%i\n", size);
    host_x86_XOR32_REG_REG(block, REG_ESI, REG_ESI);
    host_x86_RET(block);

#    if !defined(USE_GDBSTUB)
    if (size <= 4 && !is_float) {
        uint32_t *to_c[6];
        int       nr_to_c;

        /*The entry a block's store calls once its own writelookup2 test has
          failed, or its address is misaligned: In - EDI = address, ECX = data*/
        if (size == 1)
            codegen_mem_store_byte_tracked = &block_write_data[block_pos];
        else {
            if (size == 2)
                codegen_mem_store_word_tracked = &block_write_data[block_pos];
            else
                codegen_mem_store_long_tracked = &block_write_data[block_pos];
            host_x86_TEST32_REG_IMM(block, REG_EDI, size - 1);
            misaligned_entry = host_x86_JNZ_long(block);
        }
        *branch_offset = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) branch_offset) - 1;
        nr_to_c = build_store_tracked(block, size, to_c);

        for (int c = 0; c < nr_to_c; c++)
            jump_long_here(to_c[c]);
    } else
#    endif
        *branch_offset = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) branch_offset) - 1;
    c_path = &block_write_data[block_pos];
    host_x86_PUSH(block, REG_RAX);
    host_x86_PUSH(block, REG_RDX);
#    if _WIN64
    host_x86_SUB64_REG_IMM(block, REG_RSP, 0x28);
    if (size == 4 && is_float)
        host_x86_MOVD_REG_XREG(block, REG_EDX, REG_XMM_TEMP); // data
    else if (size == 8)
        host_x86_MOVQ_REG_XREG(block, REG_RDX, REG_XMM_TEMP); // data
    else
        host_x86_MOV32_REG_REG(block, REG_EDX, REG_ECX); // data
    host_x86_MOV32_REG_REG(block, REG_ECX, REG_EDI);     // address
#    else
    host_x86_SUB64_REG_IMM(block, REG_RSP, 0x8);
    // host_x86_MOV32_REG_REG(block, REG_EDI, REG_ECX);  //address
    if (size == 4 && is_float)
        host_x86_MOVD_REG_XREG(block, REG_ESI, REG_XMM_TEMP); // data
    else if (size == 8)
        host_x86_MOVQ_REG_XREG(block, REG_RSI, REG_XMM_TEMP); // data
    else
        host_x86_MOV32_REG_REG(block, REG_ESI, REG_ECX); // data
#    endif
    if (size == 1)
        host_x86_CALL(block, (void *) writemembl);
    else if (size == 2)
        host_x86_CALL(block, (void *) writememwl);
    else if (size == 4)
        host_x86_CALL(block, (void *) writememll);
    else if (size == 8)
        host_x86_CALL(block, (void *) writememql);
#    if _WIN64
    host_x86_ADD64_REG_IMM(block, REG_RSP, 0x28);
#    else
    host_x86_ADD64_REG_IMM(block, REG_RSP, 0x8);
#    endif
    host_x86_POP(block, REG_RDX);
    host_x86_POP(block, REG_RAX);
    host_x86_MOVZX_REG_ABS_32_8(block, REG_ESI, &cpu_state.abrt);
    host_x86_RET(block);

    if (size != 1) {
#    if !defined(USE_GDBSTUB)
        if (misaligned_long) {
            /*At most 117 bytes, in one chunk for the short jumps*/
            codegen_alloc(block, 0x90);
            jump_long_here(misaligned_long);
            jump_long_here(misaligned_entry);
        } else
#    endif
            *misaligned_offset = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) misaligned_offset) - 1;
        build_store_misaligned(block, size, is_float, c_path);
    }
}

/*The routines span more than one code chunk. Each routine starts in a chunk
  with room for its first size bytes, which hold all of its short branches,
  since those cannot cross the jump that links two chunks, and its address
  is taken from the chunk being written, not from the first one. A load
  routine with the misaligned path jumps back to its C path from its end,
  so all of it, at most 167 bytes, has to fit. So does a store routine whose
  misaligned path is reached by a short jump, at most 192 bytes.*/
static void *
routine_start(codeblock_t *block, int size)
{
    codegen_alloc(block, size);
    return &block_write_data[block_pos];
}

static void
build_loadstore_routines(codeblock_t *block)
{
    codegen_mem_load_byte = routine_start(block, 0x80);
    build_load_routine(block, 1, 0, 0);
    codegen_mem_load_word = routine_start(block, 0xc0);
    build_load_routine(block, 2, 0, 0);
    codegen_mem_load_long = routine_start(block, 0xc0);
    build_load_routine(block, 4, 0, 0);
    codegen_mem_load_quad = routine_start(block, 0xc0);
    build_load_routine(block, 8, 0, 0);
    codegen_mem_load_single = routine_start(block, 0xc0);
    build_load_routine(block, 4, 1, 0);
    codegen_mem_load_double = routine_start(block, 0xc0);
    build_load_routine(block, 8, 1, 0);
    codegen_mem_load_word_ea = routine_start(block, 0x80);
    build_load_routine(block, 2, 0, 1);
    codegen_mem_load_long_ea = routine_start(block, 0x80);
    build_load_routine(block, 4, 0, 1);

    codegen_mem_store_byte = routine_start(block, 0x80);
    build_store_routine(block, 1, 0);
    codegen_mem_store_word = routine_start(block, 0xe0);
    build_store_routine(block, 2, 0);
    codegen_mem_store_long = routine_start(block, 0xe0);
    build_store_routine(block, 4, 0);
    codegen_mem_store_quad = routine_start(block, 0xe0);
    build_store_routine(block, 8, 0);
    codegen_mem_store_single = routine_start(block, 0xe0);
    build_store_routine(block, 4, 1);
    codegen_mem_store_double = routine_start(block, 0xe0);
    build_store_routine(block, 8, 1);
}

/*The REP routines need most of the host registers, R8-R15 included, which
  the general emitters do not take, so they use these encoders. Every memory
  operand is [base + disp32], and every branch has a 32-bit displacement, so
  a routine may run across code chunks.*/
static void
rx_bytes(codeblock_t *block, const uint8_t *b, int n)
{
    codegen_alloc_bytes(block, n);
    for (int c = 0; c < n; c++)
        codegen_addbyte(block, b[c]);
}

/*Operand-size prefix, REX and opcode for an instruction with ModRM reg field
  reg and rm register or base rm. op is one byte, or 0x0fxx for two.*/
static int
rx_head(uint8_t *b, int p66, int w, int reg, int rm, uint16_t op)
{
    int     n   = 0;
    uint8_t rex = 0x40 | (w ? 8 : 0) | ((reg & 8) ? 4 : 0) | ((rm & 8) ? 1 : 0);

    if (p66)
        b[n++] = 0x66;
    if (rex != 0x40)
        b[n++] = rex;
    if (op > 0xff)
        b[n++] = op >> 8;
    b[n++] = op & 0xff;
    return n;
}

/*op reg, rm with a register rm*/
static void
rx_rr(codeblock_t *block, int p66, int w, uint16_t op, int reg, int rm)
{
    uint8_t b[8];
    int     n = rx_head(b, p66, w, reg, rm, op);

    b[n++] = 0xc0 | ((reg & 7) << 3) | (rm & 7);
    rx_bytes(block, b, n);
}

/*op reg, [base + disp]*/
static void
rx_rm(codeblock_t *block, int p66, int w, uint16_t op, int reg, int base, int32_t disp)
{
    uint8_t b[16];
    int     n = rx_head(b, p66, w, reg, base, op);

    b[n++] = 0x80 | ((reg & 7) << 3) | (base & 7);
    if ((base & 7) == 4)
        b[n++] = 0x24; /*SIB with no index, for RSP and R12*/
    memcpy(&b[n], &disp, 4);
    rx_bytes(block, b, n + 4);
}

/*Group-1 ALU op on a register with a 32-bit immediate: ext 0 ADD, 1 OR,
  4 AND, 5 SUB, 7 CMP*/
static void
rx_alu_ri(codeblock_t *block, int w, int ext, int rm, uint32_t imm)
{
    uint8_t b[12];
    int     n = rx_head(b, 0, w, 0, rm, 0x81);

    b[n++] = 0xc0 | (ext << 3) | (rm & 7);
    memcpy(&b[n], &imm, 4);
    rx_bytes(block, b, n + 4);
}

/*Group-1 ALU op on a 32-bit memory operand with a 32-bit immediate*/
static void
rx_alu_mi(codeblock_t *block, int ext, int base, int32_t disp, uint32_t imm)
{
    uint8_t b[16];
    int     n = rx_head(b, 0, 0, 0, base, 0x81);

    b[n++] = 0x80 | (ext << 3) | (base & 7);
    if ((base & 7) == 4)
        b[n++] = 0x24;
    memcpy(&b[n], &disp, 4);
    memcpy(&b[n + 4], &imm, 4);
    rx_bytes(block, b, n + 8);
}

/*TEST byte [base + disp], imm*/
static void
rx_testb_mi(codeblock_t *block, int base, int32_t disp, uint8_t imm)
{
    uint8_t b[16];
    int     n = rx_head(b, 0, 0, 0, base, 0xf6);

    b[n++] = 0x80 | (base & 7);
    if ((base & 7) == 4)
        b[n++] = 0x24;
    memcpy(&b[n], &disp, 4);
    b[n + 4] = imm;
    rx_bytes(block, b, n + 5);
}

/*TEST reg32, imm32*/
static void
rx_test_ri(codeblock_t *block, int rm, uint32_t imm)
{
    uint8_t b[12];
    int     n = rx_head(b, 0, 0, 0, rm, 0xf7);

    b[n++] = 0xc0 | (rm & 7);
    memcpy(&b[n], &imm, 4);
    rx_bytes(block, b, n + 4);
}

/*Shift reg32 by an immediate: ext 4 SHL, 5 SHR*/
static void
rx_shift_ri(codeblock_t *block, int ext, int rm, uint8_t imm)
{
    uint8_t b[8];
    int     n = rx_head(b, 0, 0, 0, rm, 0xc1);

    b[n++] = 0xc0 | (ext << 3) | (rm & 7);
    b[n++] = imm;
    rx_bytes(block, b, n);
}

/*MOV reg32, imm32*/
static void
rx_mov_ri(codeblock_t *block, int rm, uint32_t imm)
{
    uint8_t b[8];
    int     n = 0;

    if (rm & 8)
        b[n++] = 0x41;
    b[n++] = 0xb8 | (rm & 7);
    memcpy(&b[n], &imm, 4);
    rx_bytes(block, b, n + 4);
}

/*MOV reg64, imm64*/
static void
rx_mov_ri64(codeblock_t *block, int rm, uint64_t imm)
{
    uint8_t b[12];

    b[0] = 0x48 | ((rm & 8) ? 1 : 0);
    b[1] = 0xb8 | (rm & 7);
    memcpy(&b[2], &imm, 8);
    rx_bytes(block, b, 10);
}

static void
rx_push(codeblock_t *block, int reg)
{
    uint8_t b[2] = { 0x41, 0x50 | (reg & 7) };

    if (reg & 8)
        rx_bytes(block, b, 2);
    else
        rx_bytes(block, &b[1], 1);
}
static void
rx_pop(codeblock_t *block, int reg)
{
    uint8_t b[2] = { 0x41, 0x58 | (reg & 7) };

    if (reg & 8)
        rx_bytes(block, b, 2);
    else
        rx_bytes(block, &b[1], 1);
}

#    define RX_CC_B  0x2
#    define RX_CC_Z  0x4
#    define RX_CC_NZ 0x5
#    define RX_CC_A  0x7
#    define RX_CC_S  0x8
#    define RX_CC_NS 0x9
#    define RX_CC_L  0xc

/*Jcc rel32 to a target set later with rx_patch*/
static int32_t *
rx_jcc(codeblock_t *block, int cc)
{
    uint8_t b[6] = { 0x0f, 0x80 | cc, 0, 0, 0, 0 };

    rx_bytes(block, b, 6);
    return (int32_t *) &block_write_data[block_pos - 4];
}
/*JMP rel32 to a target set later with rx_patch*/
static int32_t *
rx_jmp(codeblock_t *block)
{
    uint8_t b[5] = { 0xe9, 0, 0, 0, 0 };

    rx_bytes(block, b, 5);
    return (int32_t *) &block_write_data[block_pos - 4];
}
static void
rx_patch(int32_t *p, void *dest)
{
    *p = (int32_t) ((intptr_t) dest - ((intptr_t) p + 4));
}
static void *
rx_here(void)
{
    return &block_write_data[block_pos];
}

#    define RX_CNT     REG_R8
#    define RX_SRC     REG_R9
#    define RX_DST     REG_R10
#    define RX_CYCLES  REG_R11
#    define RX_END     REG_R12
#    define RX_STEP    REG_R13
#    define RX_ELEMCYC REG_R14
#    define RX_SEG     REG_R15
#    define RX_SLOW    REG_RBX

#    define RX_MAX_PATCH 24

/*Displacement of a cpu_state field from RBP, which points 128 bytes in*/
static int32_t
rx_state(void *p)
{
    return (int32_t) ((uintptr_t) p - (uintptr_t) &cpu_state) - 128;
}

static void
rx_load_regs(codeblock_t *block, int is_stos, int a32)
{
    uint16_t op = a32 ? 0x8b : 0x0fb7; /*MOV or MOVZX from a word*/

    rx_rm(block, 0, 0, op, RX_CNT, REG_RBP, rx_state(a32 ? (void *) &ECX : (void *) &CX));
    if (!is_stos)
        rx_rm(block, 0, 0, op, RX_SRC, REG_RBP, rx_state(a32 ? (void *) &ESI : (void *) &SI));
    rx_rm(block, 0, 0, op, RX_DST, REG_RBP, rx_state(a32 ? (void *) &EDI : (void *) &DI));
    rx_rm(block, 0, 0, 0x8b, RX_CYCLES, REG_RBP, rx_state(&cpu_state._cycles));
}

static void
rx_writeback(codeblock_t *block, int is_stos, int a32)
{
    int p66 = !a32;

    rx_rm(block, p66, 0, 0x89, RX_CNT, REG_RBP, rx_state(a32 ? (void *) &ECX : (void *) &CX));
    if (!is_stos)
        rx_rm(block, p66, 0, 0x89, RX_SRC, REG_RBP, rx_state(a32 ? (void *) &ESI : (void *) &SI));
    rx_rm(block, p66, 0, 0x89, RX_DST, REG_RBP, rx_state(a32 ? (void *) &EDI : (void *) &DI));
    rx_rm(block, 0, 0, 0x89, RX_CYCLES, REG_RBP, rx_state(&cpu_state._cycles));
}

/*EAX = min(EAX, ECX), unsigned*/
static void
rx_min(codeblock_t *block)
{
    rx_rr(block, 0, 0, 0x39, REG_RCX, REG_RAX);   /*CMP EAX, ECX*/
    rx_rr(block, 0, 0, 0x0f47, REG_RAX, REG_RCX); /*CMOVA EAX, ECX*/
}

/*Sets RX_SLOW if the segment at [base + disp] would fail the interpreter's
  null selector or not-present check, and for the segment written its
  writability check (SEG_NOT_WRITABLE: writable bit clear, or a code segment
  in protected mode), using EDX = (msw & 1) && !(eflags & VM)*/
static void
rx_seg_check(codeblock_t *block, int base, int32_t disp, int write)
{
    int32_t *skip;

    rx_alu_mi(block, 7, base, disp + (int32_t) offsetof(x86seg, base), 0xffffffff);
    skip = rx_jcc(block, RX_CC_NZ);
    rx_alu_ri(block, 0, 1, RX_SLOW, 1);
    rx_patch(skip, rx_here());
    rx_testb_mi(block, base, disp + (int32_t) offsetof(x86seg, access), 0x80);
    skip = rx_jcc(block, RX_CC_NZ);
    rx_rr(block, 0, 0, 0x09, REG_RDX, RX_SLOW); /*OR EBX, EDX*/
    rx_patch(skip, rx_here());
    if (write) {
        rx_testb_mi(block, base, disp + (int32_t) offsetof(x86seg, access), 0x02);
        skip = rx_jcc(block, RX_CC_NZ);
        rx_alu_ri(block, 0, 1, RX_SLOW, 1);
        rx_patch(skip, rx_here());
        rx_testb_mi(block, base, disp + (int32_t) offsetof(x86seg, access), 0x08);
        skip = rx_jcc(block, RX_CC_Z);
        rx_rr(block, 0, 0, 0x09, REG_RDX, RX_SLOW); /*OR EBX, EDX*/
        rx_patch(skip, rx_here());
    }
}

/*Forward run: clamp EAX to the elements left in the page at lin_reg*/
static void
rx_page_room_fwd(codeblock_t *block, int lin_reg, int shift)
{
    rx_rr(block, 0, 0, 0x89, lin_reg, REG_RCX);
    rx_rr(block, 0, 0, 0xf7, 2, REG_RCX); /*NOT ECX*/
    rx_alu_ri(block, 0, 4, REG_RCX, 0xfff);
    rx_alu_ri(block, 0, 0, REG_RCX, 1);
    if (shift)
        rx_shift_ri(block, 5, REG_RCX, shift);
    rx_min(block);
}

/*Backward run: clamp EAX to the elements down to the start of the page at
  lin_reg*/
static void
rx_page_room_bwd(codeblock_t *block, int lin_reg, int shift)
{
    rx_rr(block, 0, 0, 0x89, lin_reg, REG_RCX);
    rx_alu_ri(block, 0, 4, REG_RCX, 0xfff);
    if (shift)
        rx_shift_ri(block, 5, REG_RCX, shift);
    rx_alu_ri(block, 0, 0, REG_RCX, 1);
    rx_min(block);
}

/*Forward run: clamp EAX to the elements before the offset in off_reg wraps.
  Zero if the first element already straddles the wrap.*/
static void
rx_offset_room_fwd(codeblock_t *block, int off_reg, int shift, int a32)
{
    if (a32) {
        int32_t *nonzero;

        rx_rr(block, 0, 0, 0x89, off_reg, REG_RCX);
        rx_rr(block, 0, 0, 0xf7, 3, REG_RCX); /*NEG ECX*/
        if (shift)
            rx_shift_ri(block, 5, REG_RCX, shift);
        /*Offset 0 has the whole 4 GB ahead of it*/
        rx_rr(block, 0, 0, 0x85, off_reg, off_reg);
        nonzero = rx_jcc(block, RX_CC_NZ);
        rx_rr(block, 0, 0, 0x89, RX_CNT, REG_RCX);
        rx_patch(nonzero, rx_here());
    } else {
        rx_mov_ri(block, REG_RCX, 0x10000);
        rx_rr(block, 0, 0, 0x29, off_reg, REG_RCX); /*SUB ECX, off_reg*/
        if (shift)
            rx_shift_ri(block, 5, REG_RCX, shift);
    }
    rx_min(block);
}

/*Backward run: clamp EAX to the elements down to offset 0, and branch to the
  slow path if the first element straddles the top of the offset range*/
static void
rx_offset_room_bwd(codeblock_t *block, int off_reg, int shift, int a32, int32_t **slow, int *nr_slow)
{
    int size = 1 << shift;

    rx_rr(block, 0, 0, 0x89, off_reg, REG_RCX);
    if (shift)
        rx_shift_ri(block, 5, REG_RCX, shift);
    rx_alu_ri(block, 0, 0, REG_RCX, 1);
    rx_min(block);
    if (size > 1) {
        rx_rr(block, 0, 0, 0x89, off_reg, REG_RCX);
        rx_alu_ri(block, 0, 0, REG_RCX, size - 1);
        if (a32)
            slow[(*nr_slow)++] = rx_jcc(block, RX_CC_B); /*carry out of bit 31*/
        else {
            rx_shift_ri(block, 5, REG_RCX, 16);
            slow[(*nr_slow)++] = rx_jcc(block, RX_CC_NZ);
        }
    }
}

/*Branches to the slow path unless every element of the run lies inside the
  segment's limits. EDX = run length in bytes.*/
static void
rx_limit_check(codeblock_t *block, int off_reg, int base, int32_t disp, int size, int32_t **slow, int *nr_slow)
{
    int32_t  limit_low  = disp + (int32_t) offsetof(x86seg, limit_low);
    int32_t  limit_high = disp + (int32_t) offsetof(x86seg, limit_high);
    int32_t *bwd;
    int32_t *done;

    rx_rr(block, 0, 0, 0x85, RX_STEP, RX_STEP);
    bwd = rx_jcc(block, RX_CC_S);
    rx_rm(block, 0, 0, 0x3b, off_reg, base, limit_low); /*CMP off_reg, limit_low*/
    slow[(*nr_slow)++] = rx_jcc(block, RX_CC_B);
    rx_rr(block, 0, 0, 0x89, off_reg, REG_RCX);
    rx_rr(block, 0, 0, 0x01, REG_RDX, REG_RCX);
    rx_alu_ri(block, 0, 5, REG_RCX, 1);
    rx_rm(block, 0, 0, 0x3b, REG_RCX, base, limit_high);
    slow[(*nr_slow)++] = rx_jcc(block, RX_CC_A);
    done = rx_jmp(block);

    rx_patch(bwd, rx_here());
    rx_rr(block, 0, 0, 0x89, off_reg, REG_RCX);
    rx_rr(block, 0, 0, 0x29, REG_RDX, REG_RCX);
    rx_alu_ri(block, 0, 0, REG_RCX, size);
    rx_rm(block, 0, 0, 0x3b, REG_RCX, base, limit_low);
    slow[(*nr_slow)++] = rx_jcc(block, RX_CC_B);
    rx_rr(block, 0, 0, 0x89, off_reg, REG_RCX);
    rx_alu_ri(block, 0, 0, REG_RCX, size - 1);
    rx_rm(block, 0, 0, 0x3b, REG_RCX, base, limit_high);
    slow[(*nr_slow)++] = rx_jcc(block, RX_CC_A);

    rx_patch(done, rx_here());
}

/*off_reg += delta_reg, kept to 16 bits with 16-bit addressing*/
static void
rx_step_offset(codeblock_t *block, int off_reg, int delta_reg, int a32)
{
    rx_rr(block, 0, 0, 0x01, delta_reg, off_reg);
    if (!a32)
        rx_rr(block, 0, 0, 0x0fb7, off_reg, off_reg); /*MOVZX off_reg, off_reg16*/
}

/*host = lookup[lin >> 12] + lin for the linear address in lin_reg (RSI or
  RDI), branching to the slow path when the entry is -1. Uses ECX and RDX.*/
static void
rx_lookup(codeblock_t *block, int lin_reg, uintptr_t *lookup, int32_t **slow, int *nr_slow)
{
    static const uint8_t load[4] = { 0x48, 0x8b, 0x14, 0xca }; /*MOV RDX, [RDX + RCX*8]*/

    rx_rr(block, 0, 0, 0x89, lin_reg, REG_RCX);
    rx_shift_ri(block, 5, REG_RCX, 12);
    rx_mov_ri64(block, REG_RDX, (uint64_t) (uintptr_t) lookup);
    rx_bytes(block, load, 4);
    rx_alu_ri(block, 1, 7, REG_RDX, 0xffffffff);
    slow[(*nr_slow)++] = rx_jcc(block, RX_CC_Z);
    rx_rr(block, 0, 1, 0x01, REG_RDX, lin_reg); /*ADD lin_reg, RDX*/
}

static void
rx_epilogue(codeblock_t *block)
{
    static const uint8_t ret = 0xc3;

    rx_alu_ri(block, 1, 0, REG_RSP, 0x20);
    rx_pop(block, REG_R15);
    rx_pop(block, REG_R14);
    rx_pop(block, REG_R13);
    rx_pop(block, REG_R12);
    rx_pop(block, REG_RBX);
    rx_bytes(block, &ret, 1);
}

/*REP MOVS and REP STOS.
  In  - ECX (Windows) or EDI (System V) = source segment offset in cpu_state
        (bits 0-11), cycle limit (bits 12-23), cycles per element (bits 24-31)
  Out - EAX = 0 to carry on with the block, non-zero to leave it with
        cpu_state.pc set back to the instruction, or left at the next one,
        which the caller sets, after an SMI on the last element
  Preserves RBX, RBP and R12-R15; the caller saves RAX and RDX.

  Does what the interpreter's REP handlers in x86_ops_rep_dyn.h do: the same
  cycles per element, and the block ends at the same element when the string
  outlasts the cycle limit or the trap flag is set. Elements are copied in
  runs that stay inside one source page and one destination page, both with
  direct lookups, inside both segment limits and inside the cycle budget, so a
  run does exactly what the interpreter's fast path does for each element. A
  run is copied with the host's REP MOVS or REP STOS, whose result is that of
  copying one element at a time, overlaps included. Any other element goes
  through run_func, which runs the interpreter's loop for it and the elements
  after it up to the next one a run can copy, the end of the count or the
  cycle limit, and leaves the registers and the cycle count in cpu_state.*/
static void
build_rep_routine(codeblock_t *block, int is_stos, int shift, int a32, int (*run_func)(x86seg *seg, int32_t cycles_end))
{
    int      size      = 1 << shift;
    int32_t  es_disp   = rx_state(&cpu_state.seg_es);
    int32_t *slow[RX_MAX_PATCH];
    int      nr_slow   = 0;
    int32_t *to_done;
    int32_t *to_break[2];
    int32_t *to_abort;
    int32_t *to_set_pc;
    int32_t *to_smi;
    int32_t *branch;
    int32_t *branch2;
    void    *loop;
    void    *done_ret;
    void    *set_pc;

    /*RSP is 8 off 16-byte alignment on entry; five pushes and the 32-byte
      home area align it for the call to elem_func*/
    rx_push(block, REG_RBX);
    rx_push(block, REG_R12);
    rx_push(block, REG_R13);
    rx_push(block, REG_R14);
    rx_push(block, REG_R15);
    rx_alu_ri(block, 1, 5, REG_RSP, 0x20);

    /*Unpack the parameters, ECX = cycle limit*/
#    if _WIN64
    rx_rr(block, 0, 0, 0x89, REG_RCX, REG_RAX);
#    else
    rx_rr(block, 0, 0, 0x89, REG_RDI, REG_RAX);
#    endif
    rx_rr(block, 0, 0, 0x89, REG_RAX, REG_RCX);
    rx_shift_ri(block, 5, REG_RCX, 12);
    rx_alu_ri(block, 0, 4, REG_RCX, 0xfff);
    rx_rr(block, 0, 0, 0x89, REG_RAX, RX_ELEMCYC);
    rx_shift_ri(block, 5, RX_ELEMCYC, 24);
    if (!is_stos) {
        rx_alu_ri(block, 0, 4, REG_RAX, 0xfff);
        rx_rr(block, 0, 1, 0x89, REG_RBP, RX_SEG);
        rx_rr(block, 0, 1, 0x01, REG_RAX, RX_SEG);
        rx_alu_ri(block, 1, 5, RX_SEG, 128);
    }

    /*Guest registers*/
    rx_load_regs(block, is_stos, a32);

    /*Cycle count at which the loop stops: one element only with the trap flag set*/
    rx_rr(block, 0, 0, 0x89, RX_CYCLES, RX_END);
    rx_rr(block, 0, 0, 0x29, REG_RCX, RX_END);
    rx_mov_ri64(block, REG_RAX, (uint64_t) (uintptr_t) &trap);
    rx_rm(block, 0, 0, 0x8b, REG_RAX, REG_RAX, 0);
    rx_rr(block, 0, 0, 0x85, REG_RAX, REG_RAX);
    branch = rx_jcc(block, RX_CC_Z);
    rx_rr(block, 0, 0, 0x89, RX_CYCLES, RX_END);
    rx_alu_ri(block, 0, 0, RX_END, 1);
    rx_patch(branch, rx_here());

    /*Direction*/
    rx_mov_ri(block, RX_STEP, size);
    rx_rm(block, 0, 0, 0x0fb7, REG_RAX, REG_RBP, rx_state(&cpu_state.flags));
    rx_test_ri(block, REG_RAX, D_FLAG);
    branch = rx_jcc(block, RX_CC_Z);
    rx_mov_ri(block, RX_STEP, -size);
    rx_patch(branch, rx_here());

    /*Conditions that send every element down the slow path: an armed debug
      breakpoint, which the interpreter's translate check looks at, and a
      segment that would fault*/
    rx_mov_ri64(block, REG_RAX, (uint64_t) (uintptr_t) &cpu_dr_armed);
    rx_rm(block, 0, 0, 0x8b, RX_SLOW, REG_RAX, 0);
    rx_alu_ri(block, 0, 4, RX_SLOW, 0xff);
    rx_rm(block, 0, 0, 0x0fb7, REG_RDX, REG_RBP, rx_state(&cpu_state.CR0.w));
    rx_alu_ri(block, 0, 4, REG_RDX, 1);
    rx_rm(block, 0, 0, 0x0fb7, REG_RAX, REG_RBP, rx_state(&cpu_state.eflags));
    rx_test_ri(block, REG_RAX, VM_FLAG);
    branch = rx_jcc(block, RX_CC_Z);
    rx_rr(block, 0, 0, 0x31, REG_RDX, REG_RDX);
    rx_patch(branch, rx_here());
    rx_seg_check(block, REG_RBP, es_disp, 1);
    if (!is_stos)
        rx_seg_check(block, RX_SEG, 0, 0);

    /*Top of the loop*/
    loop = rx_here();
    rx_rr(block, 0, 0, 0x85, RX_CNT, RX_CNT);
    to_done = rx_jcc(block, RX_CC_Z);
    rx_rr(block, 0, 0, 0x85, RX_SLOW, RX_SLOW);
    slow[nr_slow++] = rx_jcc(block, RX_CC_NZ);

    /*EAX = run length, first limited to the cycle budget: the element that
      takes the count below the end is the last one*/
    rx_rr(block, 0, 0, 0x89, RX_CYCLES, REG_RAX);
    rx_rr(block, 0, 0, 0x29, RX_END, REG_RAX);
    branch = rx_jcc(block, RX_CC_S);
    rx_rr(block, 0, 0, 0x31, REG_RDX, REG_RDX);
    rx_rr(block, 0, 0, 0xf7, 6, RX_ELEMCYC); /*DIV ELEMCYC*/
    rx_alu_ri(block, 0, 0, REG_RAX, 1);
    branch2 = rx_jmp(block);
    rx_patch(branch, rx_here());
    rx_mov_ri(block, REG_RAX, 1);
    rx_patch(branch2, rx_here());
    rx_rr(block, 0, 0, 0x89, RX_CNT, REG_RCX);
    rx_min(block);

    /*Linear addresses, ESI = source, EDI = destination*/
    if (!is_stos) {
        rx_rm(block, 0, 0, 0x8b, REG_RSI, RX_SEG, offsetof(x86seg, base));
        rx_rr(block, 0, 0, 0x01, RX_SRC, REG_RSI);
    }
    rx_rm(block, 0, 0, 0x8b, REG_RDI, REG_RBP, es_disp + (int32_t) offsetof(x86seg, base));
    rx_rr(block, 0, 0, 0x01, RX_DST, REG_RDI);
    if (size > 1) {
        /*Misaligned elements take the interpreter's slow path*/
        rx_rr(block, 0, 0, 0x89, REG_RDI, REG_RCX);
        if (!is_stos)
            rx_rr(block, 0, 0, 0x09, REG_RSI, REG_RCX);
        rx_test_ri(block, REG_RCX, size - 1);
        slow[nr_slow++] = rx_jcc(block, RX_CC_NZ);
    }

    /*Limit the run to what is left of each page*/
    rx_rr(block, 0, 0, 0x85, RX_STEP, RX_STEP);
    branch = rx_jcc(block, RX_CC_S);
    rx_page_room_fwd(block, REG_RDI, shift);
    if (!is_stos)
        rx_page_room_fwd(block, REG_RSI, shift);
    branch2 = rx_jmp(block);
    rx_patch(branch, rx_here());
    rx_page_room_bwd(block, REG_RDI, shift);
    if (!is_stos)
        rx_page_room_bwd(block, REG_RSI, shift);
    rx_patch(branch2, rx_here());

    /*Direct lookups for both pages, RSI and RDI become host pointers*/
    if (!is_stos)
        rx_lookup(block, REG_RSI, readlookup2, slow, &nr_slow);
    rx_lookup(block, REG_RDI, writelookup2, slow, &nr_slow);

    /*Limit the run to offsets that do not wrap*/
    rx_rr(block, 0, 0, 0x85, RX_STEP, RX_STEP);
    branch = rx_jcc(block, RX_CC_S);
    rx_offset_room_fwd(block, RX_DST, shift, a32);
    if (!is_stos)
        rx_offset_room_fwd(block, RX_SRC, shift, a32);
    branch2 = rx_jmp(block);
    rx_patch(branch, rx_here());
    rx_offset_room_bwd(block, RX_DST, shift, a32, slow, &nr_slow);
    if (!is_stos)
        rx_offset_room_bwd(block, RX_SRC, shift, a32, slow, &nr_slow);
    rx_patch(branch2, rx_here());
    rx_rr(block, 0, 0, 0x85, REG_RAX, REG_RAX);
    slow[nr_slow++] = rx_jcc(block, RX_CC_Z);

    /*Segment limits for the whole run, EDX = run length in bytes*/
    rx_rr(block, 0, 0, 0x89, REG_RAX, REG_RDX);
    if (shift)
        rx_shift_ri(block, 4, REG_RDX, shift);
    rx_limit_check(block, RX_DST, REG_RBP, es_disp, size, slow, &nr_slow);
    if (!is_stos)
        rx_limit_check(block, RX_SRC, RX_SEG, 0, size, slow, &nr_slow);

    /*Nothing in the run can fault now, so step the registers past it*/
    rx_rr(block, 0, 0, 0x29, REG_RAX, RX_CNT);
    rx_rr(block, 0, 0, 0x89, REG_RAX, REG_RCX);
    rx_rr(block, 0, 0, 0x0faf, REG_RCX, RX_STEP); /*IMUL ECX, STEP*/
    rx_step_offset(block, RX_DST, REG_RCX, a32);
    if (!is_stos)
        rx_step_offset(block, RX_SRC, REG_RCX, a32);
    rx_rr(block, 0, 0, 0x89, REG_RAX, REG_RCX);
    rx_rr(block, 0, 0, 0x0faf, REG_RCX, RX_ELEMCYC);
    rx_rr(block, 0, 0, 0x29, REG_RCX, RX_CYCLES);

    /*Copy ECX elements, downwards with the direction flag set*/
    rx_rr(block, 0, 0, 0x89, REG_RAX, REG_RCX);
    if (is_stos) {
        if (size == 1)
            rx_rm(block, 0, 0, 0x0fb6, REG_RAX, REG_RBP, rx_state(&AL));
        else if (size == 2)
            rx_rm(block, 0, 0, 0x0fb7, REG_RAX, REG_RBP, rx_state(&AX));
        else
            rx_rm(block, 0, 0, 0x8b, REG_RAX, REG_RBP, rx_state(&EAX));
    }
    rx_rr(block, 0, 0, 0x85, RX_STEP, RX_STEP);
    branch = rx_jcc(block, RX_CC_NS);
    {
        static const uint8_t std = 0xfd;

        rx_bytes(block, &std, 1);
    }
    rx_patch(branch, rx_here());
    {
        static const uint8_t movs[3][3] = { { 0xf3, 0xa4 }, { 0x66, 0xf3, 0xa5 }, { 0xf3, 0xa5 } };
        static const uint8_t stos[3][3] = { { 0xf3, 0xaa }, { 0x66, 0xf3, 0xab }, { 0xf3, 0xab } };
        static const uint8_t cld        = 0xfc;

        rx_bytes(block, is_stos ? stos[shift] : movs[shift], (shift == 1) ? 3 : 2);
        rx_bytes(block, &cld, 1);
    }
    rx_rr(block, 0, 0, 0x39, RX_END, RX_CYCLES); /*CMP CYCLES, END*/
    to_break[0] = rx_jcc(block, RX_CC_L);
    rx_patch(rx_jmp(block), loop);

    /*Elements through the interpreter's loop*/
    for (int c = 0; c < nr_slow; c++)
        rx_patch(slow[c], rx_here());
    rx_writeback(block, is_stos, a32);
#    if _WIN64
    rx_rr(block, 0, 1, 0x89, RX_SEG, REG_RCX);
    rx_rr(block, 0, 0, 0x89, RX_END, REG_RDX);
#    else
    rx_rr(block, 0, 1, 0x89, RX_SEG, REG_RDI);
    rx_rr(block, 0, 0, 0x89, RX_END, REG_RSI);
#    endif
    rx_mov_ri64(block, REG_RAX, (uint64_t) (uintptr_t) run_func);
    rx_rr(block, 0, 0, 0xff, 2, REG_RAX); /*CALL RAX*/
    /*The call does not keep R8-R11 and has stepped the guest registers and
      the cycle count, so they are read back*/
    rx_load_regs(block, is_stos, a32);
    rx_rr(block, 0, 0, 0x85, REG_RAX, REG_RAX);
    to_abort = rx_jcc(block, RX_CC_NZ);
    /*An element that raised an SMI (a trapped write) ends the instruction,
      as the interpreter's loop does. Only these elements can: the runs copy
      RAM through direct lookups, which nothing traps.*/
    rx_testb_mi(block, REG_RBP, rx_state(&cpu_state._smi_line), 0xff);
    to_smi = rx_jcc(block, RX_CC_NZ);
    rx_rr(block, 0, 0, 0x39, RX_END, RX_CYCLES);
    to_break[1] = rx_jcc(block, RX_CC_L);
    rx_patch(rx_jmp(block), loop);

    /*Count ran out*/
    rx_patch(to_done, rx_here());
    rx_writeback(block, is_stos, a32);
    done_ret = rx_here();
    rx_rr(block, 0, 0, 0x31, REG_RAX, REG_RAX);
    rx_epilogue(block);

    /*Out of cycles: carry on if the count ran out on the same element,
      otherwise leave the block to restart the instruction*/
    rx_patch(to_break[0], rx_here());
    rx_patch(to_break[1], rx_here());
    rx_writeback(block, is_stos, a32);
    rx_rr(block, 0, 0, 0x85, RX_CNT, RX_CNT);
    rx_patch(rx_jcc(block, RX_CC_Z), done_ret);
    to_set_pc = rx_jmp(block);

    /*Faulting element*/
    rx_patch(to_abort, rx_here());
    rx_writeback(block, is_stos, a32);

    rx_patch(to_set_pc, rx_here());
    set_pc = rx_here();
    rx_rm(block, 0, 0, 0x8b, REG_RCX, REG_RBP, rx_state(&cpu_state.oldpc));
    rx_rm(block, 0, 0, 0x89, REG_RCX, REG_RBP, rx_state(&cpu_state.pc));
    rx_mov_ri(block, REG_RAX, 1);
    rx_epilogue(block);

    /*SMI: leave the block for it, restarting the instruction if elements are
      left, otherwise after it, where the caller has set cpu_state.pc*/
    rx_patch(to_smi, rx_here());
    rx_writeback(block, is_stos, a32);
    rx_rr(block, 0, 0, 0x85, RX_CNT, RX_CNT);
    rx_patch(rx_jcc(block, RX_CC_NZ), set_pc);
    rx_mov_ri(block, REG_RAX, 1);
    rx_epilogue(block);

    if (nr_slow > RX_MAX_PATCH)
        fatal("build_rep_routine - too many slow path branches\n");
}

#    define LOAD_SEG_ENTRY(field) ((int32_t) offsetof(seg_load_cache_t, field))
#    define LOAD_SEG_MAX_MISS     10

_Static_assert((offsetof(x86seg, ar_high) == (offsetof(x86seg, access) + 1)) && (offsetof(x86seg, seg) == (offsetof(x86seg, access) + 2)),
               "a null selector's access, ar_high and selector are stored as one dword");
#    if _WIN64
#        define LOAD_SEG_ARG0 REG_RCX
#        define LOAD_SEG_ARG1 REG_RDX
#    else
#        define LOAD_SEG_ARG0 REG_RDI
#        define LOAD_SEG_ARG1 REG_RSI
#    endif

/*loadseg_pm_fast() for one of DS, ES, FS, GS and SS, selector (zero-extended)
  in the first argument register, result in EAX: the load its
  seg_load_cache entry recorded is repeated when every input of it is the
  same (abort, PE, VM, the selector and CPL in the tag, the table's base and
  limit, a read lookup for the descriptor's page and the eight bytes read
  through it), which leaves what that call would; a null selector in DS, ES,
  FS or GS is loaded as loadseg() loads it; any other load goes to
  loadseg_pm_fast() with the caller's frame. Uses RAX, R8-R11 and the
  second argument register, keeps the first to the end*/
static void
build_load_seg_routine(codeblock_t *block, x86seg *seg)
{
    static const uint8_t ret = 0xc3;
    const int32_t        seg_disp = rx_state(seg);
    int32_t             *miss[LOAD_SEG_MAX_MISS];
    int                  nr_miss  = 0;
    int32_t             *null_sel = NULL;

    rx_rm(block, 0, 0, 0x0fb6, REG_RAX, REG_RBP, rx_state(&cpu_state.abrt));
    rx_rr(block, 0, 0, 0x85, REG_RAX, REG_RAX);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_rm(block, 0, 0, 0x0fb7, REG_RAX, REG_RBP, rx_state(&cpu_state.CR0.w));
    rx_test_ri(block, REG_RAX, 1);
    miss[nr_miss++] = rx_jcc(block, RX_CC_Z);
    rx_rm(block, 0, 0, 0x0fb7, REG_RAX, REG_RBP, rx_state(&cpu_state.eflags));
    rx_test_ri(block, REG_RAX, VM_FLAG);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    if (seg != &cpu_state.seg_ss) {
        rx_test_ri(block, LOAD_SEG_ARG0, 0xfffc);
        null_sel = rx_jcc(block, RX_CC_Z);
    }

    /*The tag: selector, CPL, valid*/
    rx_rm(block, 0, 0, 0x0fb6, REG_RAX, REG_RBP, rx_state(&cpu_state.seg_cs.access));
    rx_shift_ri(block, 5, REG_RAX, 5);
    rx_alu_ri(block, 0, 4, REG_RAX, 3);
    rx_shift_ri(block, 4, REG_RAX, 16);
    rx_rr(block, 0, 0, 0x09, LOAD_SEG_ARG0, REG_RAX); /*OR EAX, selector*/
    rx_alu_ri(block, 0, 1, REG_RAX, SEG_LOAD_CACHE_VALID);

    /*R8 = &seg_load_cache[(selector >> 2) & 255]*/
    rx_rr(block, 0, 0, 0x89, LOAD_SEG_ARG0, REG_R8);
    rx_alu_ri(block, 0, 4, REG_R8, (SEG_LOAD_CACHE_SIZE - 1) << 2);
    rx_shift_ri(block, 4, REG_R8, 4);
    rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) seg_load_cache);
    rx_rr(block, 0, 1, 0x01, REG_R9, REG_R8); /*ADD R8, R9*/

    rx_rm(block, 0, 0, 0x3b, REG_RAX, REG_R8, LOAD_SEG_ENTRY(tag));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);

    if (seg == &cpu_state.seg_ss) {
        /*An entry any load filled: loadseg_pm_fast()'s SS test on the
          recorded bytes, which are compared with memory below. RPL == CPL;
          P, DPL == CPL, S, data, W and A set, expand-down free*/
        rx_rr(block, 0, 0, 0x89, REG_RAX, REG_R10);
        rx_shift_ri(block, 5, REG_R10, 16);
        rx_alu_ri(block, 0, 4, REG_R10, 3);
        rx_rr(block, 0, 0, 0x89, LOAD_SEG_ARG0, REG_R11);
        rx_rr(block, 0, 0, 0x31, REG_R10, REG_R11); /*XOR R11D, R10D*/
        rx_test_ri(block, REG_R11, 3);
        miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
        rx_rm(block, 0, 0, 0x8b, REG_R11, REG_R8, LOAD_SEG_ENTRY(desc) + 4);
        rx_alu_ri(block, 0, 4, REG_R11, 0xfb00);
        rx_shift_ri(block, 4, REG_R10, 13);
        rx_alu_ri(block, 0, 1, REG_R10, 0x9300);
        rx_rr(block, 0, 0, 0x39, REG_R10, REG_R11); /*CMP R11D, R10D*/
        miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    }

    /*The table's base and limit*/
    rx_rm(block, 0, 1, 0x8b, REG_R9, REG_R8, LOAD_SEG_ENTRY(dt));
    rx_rm(block, 0, 1, 0x8b, REG_R9, REG_R9, 0);
    rx_rm(block, 0, 1, 0x3b, REG_R9, REG_R8, LOAD_SEG_ENTRY(dt_base));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);

    /*The descriptor, read as read_descriptor()'s readmeml() hit reads it*/
    rx_rm(block, 0, 1, 0x8b, REG_R9, REG_R8, LOAD_SEG_ENTRY(lookup));
    rx_rm(block, 0, 1, 0x8b, REG_R9, REG_R9, 0);
    rx_alu_ri(block, 1, 7, REG_R9, 0xffffffff); /*LOOKUP_INV*/
    miss[nr_miss++] = rx_jcc(block, RX_CC_Z);
    rx_rm(block, 0, 0, 0x8b, REG_R10, REG_R8, LOAD_SEG_ENTRY(addr));
    rx_rr(block, 0, 1, 0x01, REG_R10, REG_R9); /*ADD R9, R10*/
    rx_rm(block, 0, 1, 0x8b, REG_R9, REG_R9, 0);
    rx_rm(block, 0, 1, 0x3b, REG_R9, REG_R8, LOAD_SEG_ENTRY(desc));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);

    /*The segment register, checked = 0*/
    rx_rm(block, 0, 1, 0x8b, REG_R9, REG_R8, LOAD_SEG_ENTRY(image));
    rx_rm(block, 0, 1, 0x8b, REG_R10, REG_R8, LOAD_SEG_ENTRY(image) + 8);
    rx_rm(block, 0, 0, 0x8b, REG_R11, REG_R8, LOAD_SEG_ENTRY(image) + 16);
    rx_rm(block, 0, 1, 0x89, REG_R9, REG_RBP, seg_disp);
    rx_rm(block, 0, 1, 0x89, REG_R10, REG_RBP, seg_disp + 8);
    rx_rm(block, 0, 0, 0x89, REG_R11, REG_RBP, seg_disp + 16);
    rx_rr(block, 0, 0, 0x31, REG_R11, REG_R11);
    rx_rm(block, 0, 0, 0x89, REG_R11, REG_RBP, seg_disp + (int32_t) offsetof(x86seg, checked));

    /*cpu_cur_status as seg_load_status() leaves it*/
    rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &cpu_cur_status);
    rx_rm(block, 0, 0, 0x0fb7, REG_R10, REG_R9, 0);
    if (seg == &cpu_state.seg_ss) {
        int32_t *wide;

        /*NOTFLATSS from the entry's NOTFLATES, NOTWIDESS from limit_high,
          then set_stack32() from the B bit; NOT64K below*/
        rx_alu_ri(block, 0, 4, REG_R10, 0xffff & ~(CPU_STATUS_NOTFLATSS | CPU_STATUS_NOTWIDESS | CPU_STATUS_STACK32));
        rx_rm(block, 0, 0, 0x0fb7, REG_R11, REG_R8, LOAD_SEG_ENTRY(status_es));
        rx_rr(block, 0, 0, 0x89, REG_R11, REG_RAX);
        rx_alu_ri(block, 0, 4, REG_RAX, CPU_STATUS_NOTFLATES);
        rx_shift_ri(block, 5, REG_RAX, 1);
        rx_rr(block, 0, 0, 0x09, REG_RAX, REG_R10); /*OR R10D, EAX*/
        rx_alu_ri(block, 0, 4, REG_R11, CPU_STATUS_NOT64K);
        rx_rm(block, 0, 0, 0x8b, REG_RAX, REG_R8, LOAD_SEG_ENTRY(image) + (int32_t) offsetof(x86seg, limit_high));
        rx_alu_ri(block, 0, 7, REG_RAX, 0xffffffff);
        wide = rx_jcc(block, RX_CC_Z);
        rx_alu_ri(block, 0, 1, REG_R10, CPU_STATUS_NOTWIDESS);
        rx_patch(wide, rx_here());
        rx_rm(block, 0, 0, 0x8b, REG_RAX, REG_R8, LOAD_SEG_ENTRY(desc) + 4);
        rx_shift_ri(block, 5, REG_RAX, 22);
        rx_alu_ri(block, 0, 4, REG_RAX, 1);
        rx_mov_ri64(block, LOAD_SEG_ARG1, (uint64_t) (uintptr_t) &stack32);
        rx_rm(block, 0, 0, 0x89, REG_RAX, LOAD_SEG_ARG1, 0);
        rx_shift_ri(block, 4, REG_RAX, 1);
        rx_rr(block, 0, 0, 0x09, REG_RAX, REG_R10); /*OR R10D, EAX*/
    } else if (seg == &cpu_state.seg_ds) {
        rx_rm(block, 0, 0, 0x0fb7, REG_R11, REG_R8, LOAD_SEG_ENTRY(status_ds));
        rx_alu_ri(block, 0, 4, REG_R10, 0xffff & ~(CPU_STATUS_NOTFLATDS | CPU_STATUS_NOTWIDEDS));
    } else {
        rx_rm(block, 0, 0, 0x0fb7, REG_R11, REG_R8, LOAD_SEG_ENTRY(status_es));
        if (seg == &cpu_state.seg_es)
            rx_alu_ri(block, 0, 4, REG_R10, 0xffff & ~CPU_STATUS_NOTFLATES);
        else
            rx_alu_ri(block, 0, 4, REG_R11, CPU_STATUS_NOT64K);
    }
    rx_rr(block, 0, 0, 0x09, REG_R11, REG_R10); /*OR R10D, R11D*/
    rx_rm(block, 1, 0, 0x89, REG_R10, REG_R9, 0);

    rx_rr(block, 0, 0, 0x31, REG_R11, REG_R11);
    rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &cpl_override);
    rx_rm(block, 0, 0, 0x89, REG_R11, REG_R9, 0);
    if (seg == &cpu_state.seg_ds) {
        rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &codegen_flat_ds);
        rx_rm(block, 0, 0, 0x89, REG_R11, REG_R9, 0);
        rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &codegen_wide_ds);
        rx_rm(block, 0, 0, 0x89, REG_R11, REG_R9, 0);
    } else if (seg == &cpu_state.seg_es) {
        rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &codegen_flat_es);
        rx_rm(block, 0, 0, 0x89, REG_R11, REG_R9, 0);
    } else if (seg == &cpu_state.seg_ss) {
        rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &codegen_flat_ss);
        rx_rm(block, 0, 0, 0x89, REG_R11, REG_R9, 0);
        rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &codegen_wide_ss);
        rx_rm(block, 0, 0, 0x89, REG_R11, REG_R9, 0);
    }
    rx_rr(block, 0, 0, 0x31, REG_RAX, REG_RAX);
    rx_bytes(block, &ret, 1);

    if (null_sel) {
        /*loadseg()'s null selector branch: the selector, access 80h, ar_high
          10h and base FFFFFFFFh (the mark every access through it faults
          on), checked = 0, the limits kept; DS and ES lose their flat and
          wide bits. A null SS is #GP(0), from loadseg()*/
        rx_patch(null_sel, rx_here());
        rx_rr(block, 0, 0, 0x89, LOAD_SEG_ARG0, REG_RAX);
        rx_shift_ri(block, 4, REG_RAX, 16);
        rx_alu_ri(block, 0, 1, REG_RAX, 0x1080);
        rx_rm(block, 0, 0, 0x89, REG_RAX, REG_RBP, seg_disp + (int32_t) offsetof(x86seg, access));
        rx_mov_ri(block, REG_RAX, 0xffffffff);
        rx_rm(block, 0, 0, 0x89, REG_RAX, REG_RBP, seg_disp + (int32_t) offsetof(x86seg, base));
        rx_rr(block, 0, 0, 0x31, REG_RAX, REG_RAX);
        rx_rm(block, 0, 0, 0x89, REG_RAX, REG_RBP, seg_disp + (int32_t) offsetof(x86seg, checked));
        if ((seg == &cpu_state.seg_ds) || (seg == &cpu_state.seg_es)) {
            rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &cpu_cur_status);
            rx_rm(block, 0, 0, 0x0fb7, REG_R10, REG_R9, 0);
            rx_alu_ri(block, 0, 1, REG_R10, (seg == &cpu_state.seg_ds) ? (CPU_STATUS_NOTFLATDS | CPU_STATUS_NOTWIDEDS) : CPU_STATUS_NOTFLATES);
            rx_rm(block, 1, 0, 0x89, REG_R10, REG_R9, 0);
        }
        rx_bytes(block, &ret, 1);
    }

    for (int c = 0; c < nr_miss; c++)
        rx_patch(miss[c], rx_here());
    rx_mov_ri64(block, LOAD_SEG_ARG1, (uint64_t) (uintptr_t) seg);
    host_x86_JMP(block, (void *) loadseg_pm_fast);
}

#    define FAR_ENTRY(field) ((int32_t) offsetof(cs_load_cache_t, field))
#    define FAR_MAX_MISS     24

/*op reg, [base + (index << scale)]*/
static void
rx_rm_index(codeblock_t *block, int p66, int w, uint16_t op, int reg, int base, int index, int scale)
{
    uint8_t b[12];
    int     n   = 0;
    uint8_t rex = 0x40 | (w ? 8 : 0) | ((reg & 8) ? 4 : 0) | ((index & 8) ? 2 : 0) | ((base & 8) ? 1 : 0);

    if (p66)
        b[n++] = 0x66;
    if (rex != 0x40)
        b[n++] = rex;
    if (op > 0xff)
        b[n++] = op >> 8;
    b[n++] = op & 0xff;
    b[n++] = 0x44 | ((reg & 7) << 3); /*SIB and an 8-bit displacement of 0*/
    b[n++] = (scale << 6) | ((index & 7) << 3) | (base & 7);
    b[n++] = 0;
    rx_bytes(block, b, n);
}

/*far_pm_fast_desc() and far_pm_fast_code() for the selector in R10D at the
  CPL in EAX, by the selector's cs_load_cache entry, left in R11: the tag,
  the table's base and limit, a read lookup for the descriptor's page and
  the eight bytes read through it as seg_load_cache's are tested, then the
  terms of far_pm_fast_code() that are not functions of those (an entry
  held below CPL 3, the first transfer at CPL 3 since a change). Uses R8 and
  the first argument register*/
static void
build_far_cs_test(codeblock_t *block, int32_t **miss, int *nr_miss)
{
    int32_t *not_cpl3;
    int32_t *done;

    rx_rr(block, 0, 0, 0x89, REG_RAX, REG_R8);
    rx_shift_ri(block, 4, REG_R8, 16);
    rx_rr(block, 0, 0, 0x09, REG_R10, REG_R8); /*OR R8D, R10D*/
    rx_alu_ri(block, 0, 1, REG_R8, SEG_LOAD_CACHE_VALID);
    rx_rr(block, 0, 0, 0x89, REG_R10, REG_R11);
    rx_alu_ri(block, 0, 4, REG_R11, (CS_LOAD_CACHE_SIZE - 1) << 2);
    rx_shift_ri(block, 4, REG_R11, 4);
    rx_mov_ri64(block, LOAD_SEG_ARG0, (uint64_t) (uintptr_t) cs_load_cache);
    rx_rr(block, 0, 1, 0x01, LOAD_SEG_ARG0, REG_R11); /*ADD R11, cs_load_cache*/

    rx_rm(block, 0, 0, 0x3b, REG_R8, REG_R11, FAR_ENTRY(tag));
    miss[(*nr_miss)++] = rx_jcc(block, RX_CC_NZ);

    rx_rm(block, 0, 1, 0x8b, REG_R8, REG_R11, FAR_ENTRY(dt));
    rx_rm(block, 0, 1, 0x8b, REG_R8, REG_R8, 0);
    rx_rm(block, 0, 1, 0x3b, REG_R8, REG_R11, FAR_ENTRY(dt_base));
    miss[(*nr_miss)++] = rx_jcc(block, RX_CC_NZ);

    rx_rm(block, 0, 1, 0x8b, REG_R8, REG_R11, FAR_ENTRY(lookup));
    rx_rm(block, 0, 1, 0x8b, REG_R8, REG_R8, 0);
    rx_alu_ri(block, 1, 7, REG_R8, 0xffffffff); /*LOOKUP_INV*/
    miss[(*nr_miss)++] = rx_jcc(block, RX_CC_Z);
    rx_rm(block, 0, 0, 0x8b, LOAD_SEG_ARG0, REG_R11, FAR_ENTRY(addr));
    rx_rr(block, 0, 1, 0x01, LOAD_SEG_ARG0, REG_R8); /*ADD R8, addr*/
    rx_rm(block, 0, 1, 0x8b, REG_R8, REG_R8, 0);
    rx_rm(block, 0, 1, 0x3b, REG_R8, REG_R11, FAR_ENTRY(desc));
    miss[(*nr_miss)++] = rx_jcc(block, RX_CC_NZ);

    /*CPL 3 ? oldcpl != 3 : mem_held_num != 0*/
    rx_alu_ri(block, 0, 7, REG_RAX, 3);
    not_cpl3 = rx_jcc(block, RX_CC_NZ);
    rx_mov_ri64(block, REG_R8, (uint64_t) (uintptr_t) &oldcpl);
    rx_alu_mi(block, 7, REG_R8, 0, 3);
    miss[(*nr_miss)++] = rx_jcc(block, RX_CC_NZ);
    done = rx_jmp(block);
    rx_patch(not_cpl3, rx_here());
    rx_mov_ri64(block, REG_R8, (uint64_t) (uintptr_t) &mem_held_num);
    rx_alu_mi(block, 7, REG_R8, 0, 0);
    miss[(*nr_miss)++] = rx_jcc(block, RX_CC_NZ);
    rx_patch(done, rx_here());
}

/*far_pm_fast_load_cs() from the entry at R11, the CPL in EAX. Uses R8-R10*/
static void
build_far_cs_load(codeblock_t *block)
{
    const int32_t cs_disp = rx_state(&cpu_state.seg_cs);

    rx_rm(block, 0, 1, 0x8b, REG_R8, REG_R11, FAR_ENTRY(image));
    rx_rm(block, 0, 1, 0x8b, REG_R9, REG_R11, FAR_ENTRY(image) + 8);
    rx_rm(block, 0, 0, 0x8b, REG_R10, REG_R11, FAR_ENTRY(image) + 16);
    rx_rm(block, 0, 1, 0x89, REG_R8, REG_RBP, cs_disp);
    rx_rm(block, 0, 1, 0x89, REG_R9, REG_RBP, cs_disp + 8);
    rx_rm(block, 0, 0, 0x89, REG_R10, REG_RBP, cs_disp + 16);
    rx_rr(block, 0, 0, 0x31, REG_R10, REG_R10);
    rx_rm(block, 0, 0, 0x89, REG_R10, REG_RBP, cs_disp + (int32_t) offsetof(x86seg, checked));

    /*NOT64K is only ever set by a load, USE32 follows the D bit*/
    rx_mov_ri64(block, REG_R8, (uint64_t) (uintptr_t) &cpu_cur_status);
    rx_rm(block, 0, 0, 0x0fb7, REG_R9, REG_R8, 0);
    rx_alu_ri(block, 0, 4, REG_R9, 0xffff & ~CPU_STATUS_USE32);
    rx_rm(block, 0, 0, 0x0fb7, REG_R10, REG_R11, FAR_ENTRY(status));
    rx_rr(block, 0, 0, 0x09, REG_R10, REG_R9); /*OR R9D, R10D*/
    rx_rm(block, 1, 0, 0x89, REG_R9, REG_R8, 0);

    rx_rm(block, 0, 0, 0x0fb7, REG_R10, REG_R11, FAR_ENTRY(use32));
    rx_mov_ri64(block, REG_R8, (uint64_t) (uintptr_t) &use32);
    rx_rm(block, 0, 0, 0x89, REG_R10, REG_R8, 0);
    rx_mov_ri64(block, REG_R8, (uint64_t) (uintptr_t) &oldcpl);
    rx_rm(block, 0, 0, 0x89, REG_RAX, REG_R8, 0);
    rx_rr(block, 0, 0, 0x31, REG_R10, REG_R10);
    rx_mov_ri64(block, REG_R8, (uint64_t) (uintptr_t) &cpl_override);
    rx_rm(block, 0, 0, 0x89, REG_R10, REG_R8, 0);
}

/*Branches to the miss path unless the stack item width bytes wide at the
  offset in off_reg lies within the SS limits. Uses RAX and R11*/
static void
build_far_item_in_limits(codeblock_t *block, int off_reg, int width, int32_t **miss, int *nr_miss)
{
    rx_rm(block, 0, 0, 0x3b, off_reg, REG_RBP, rx_state(&cpu_state.seg_ss.limit_low));
    miss[(*nr_miss)++] = rx_jcc(block, RX_CC_B);
    rx_rr(block, 0, 0, 0x89, off_reg, REG_RAX);
    rx_alu_ri(block, 1, 0, REG_RAX, width - 1);
    rx_rm(block, 0, 0, 0x8b, REG_R11, REG_RBP, rx_state(&cpu_state.seg_ss.limit_high));
    rx_rr(block, 0, 1, 0x3b, REG_RAX, REG_R11); /*CMP RAX, R11*/
    miss[(*nr_miss)++] = rx_jcc(block, RX_CC_A);
}

/*pmoderetf_pm_fast() for one operand size and stack width, is32 and the
  immediate in the argument registers: the return pmoderetf_pm_fast() would
  make at the same level is repeated when both items lie within the SS
  limits and are read through their read lookups, the selector's RPL is the
  CPL and its cs_load_cache entry holds (build_far_cs_test), and the offset
  is within the entry's limit; it leaves what that call would. Anything
  else goes to pmoderetf_pm_fast() with the caller's frame and arguments.
  Uses RAX, R8-R11 and the first argument register, keeps the second*/
static void
build_retf_routine(codeblock_t *block, int is32, int stack_32)
{
    static const uint8_t ret   = 0xc3;
    const int            width = is32 ? 4 : 2;
    int32_t             *miss[FAR_MAX_MISS];
    int                  nr_miss = 0;

    rx_rm(block, 0, 0, 0x0fb6, REG_RAX, REG_RBP, rx_state(&cpu_state.abrt));
    rx_rr(block, 0, 0, 0x85, REG_RAX, REG_RAX);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_rm(block, 0, 0, 0x0fb7, REG_RAX, REG_RBP, rx_state(&cpu_state.CR0.w));
    rx_test_ri(block, REG_RAX, 1);
    miss[nr_miss++] = rx_jcc(block, RX_CC_Z);
    rx_rm(block, 0, 0, 0x0fb7, REG_RAX, REG_RBP, rx_state(&cpu_state.eflags));
    rx_test_ri(block, REG_RAX, VM_FLAG);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_mov_ri64(block, REG_R8, (uint64_t) (uintptr_t) &stack32);
    rx_alu_mi(block, 7, REG_R8, 0, 0);
    miss[nr_miss++] = rx_jcc(block, stack_32 ? RX_CC_Z : RX_CC_NZ);

    /*R8D = SS base, not the null selector's mark; R9D, R10D = the offsets of
      the two items*/
    rx_rm(block, 0, 0, 0x8b, REG_R8, REG_RBP, rx_state(&cpu_state.seg_ss.base));
    rx_alu_ri(block, 0, 7, REG_R8, 0xffffffff);
    miss[nr_miss++] = rx_jcc(block, RX_CC_Z);
    if (stack_32)
        rx_rm(block, 0, 0, 0x8b, REG_R9, REG_RBP, rx_state(&ESP));
    else
        rx_rm(block, 0, 0, 0x0fb7, REG_R9, REG_RBP, rx_state(&SP));
    rx_rr(block, 0, 0, 0x89, REG_R9, REG_R10);
    rx_alu_ri(block, 0, 0, REG_R10, width);
    if (!stack_32)
        rx_rr(block, 0, 0, 0x0fb7, REG_R10, REG_R10); /*MOVZX R10D, R10W*/
    build_far_item_in_limits(block, REG_R9, width, miss, &nr_miss);
    build_far_item_in_limits(block, REG_R10, width, miss, &nr_miss);

    /*R9D = the offset and R10D = the selector, by the readmemw()/readmeml()
      hits*/
    rx_rr(block, 0, 0, 0x01, REG_R8, REG_R9);  /*ADD R9D, R8D*/
    rx_rr(block, 0, 0, 0x01, REG_R8, REG_R10); /*ADD R10D, R8D*/
    rx_rr(block, 0, 0, 0x89, REG_R9, REG_RAX);
    rx_rr(block, 0, 0, 0x09, REG_R10, REG_RAX); /*OR EAX, R10D*/
    rx_test_ri(block, REG_RAX, width - 1);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_mov_ri64(block, REG_R11, (uint64_t) (uintptr_t) readlookup2);
    rx_rr(block, 0, 0, 0x89, REG_R9, REG_RAX);
    rx_shift_ri(block, 5, REG_RAX, 12);
    rx_rm_index(block, 0, 1, 0x8b, REG_RAX, REG_R11, REG_RAX, 3);
    rx_alu_ri(block, 1, 7, REG_RAX, 0xffffffff); /*LOOKUP_INV*/
    miss[nr_miss++] = rx_jcc(block, RX_CC_Z);
    rx_rm_index(block, 0, 0, is32 ? 0x8b : 0x0fb7, REG_R9, REG_RAX, REG_R9, 0);
    rx_rr(block, 0, 0, 0x89, REG_R10, REG_RAX);
    rx_shift_ri(block, 5, REG_RAX, 12);
    rx_rm_index(block, 0, 1, 0x8b, REG_RAX, REG_R11, REG_RAX, 3);
    rx_alu_ri(block, 1, 7, REG_RAX, 0xffffffff); /*LOOKUP_INV*/
    miss[nr_miss++] = rx_jcc(block, RX_CC_Z);
    rx_rm_index(block, 0, 0, 0x0fb7, REG_R10, REG_RAX, REG_R10, 0);

    /*EAX = CPL, the selector's RPL*/
    rx_rm(block, 0, 0, 0x0fb6, REG_RAX, REG_RBP, rx_state(&cpu_state.seg_cs.access));
    rx_shift_ri(block, 5, REG_RAX, 5);
    rx_alu_ri(block, 0, 4, REG_RAX, 3);
    rx_rr(block, 0, 0, 0x89, REG_R10, REG_R8);
    rx_alu_ri(block, 0, 4, REG_R8, 3);
    rx_rr(block, 0, 0, 0x3b, REG_R8, REG_RAX); /*CMP R8D, EAX*/
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);

    build_far_cs_test(block, miss, &nr_miss);

    /*The offset within the new CS limit*/
    rx_rm(block, 0, 0, 0x3b, REG_R9, REG_R11, FAR_ENTRY(image) + (int32_t) offsetof(x86seg, limit));
    miss[nr_miss++] = rx_jcc(block, RX_CC_A);

    if (stack_32) {
        rx_rm(block, 0, 0, 0x8b, REG_R8, REG_RBP, rx_state(&ESP));
        rx_alu_ri(block, 0, 0, REG_R8, 2 * width);
        rx_rr(block, 0, 0, 0x01, LOAD_SEG_ARG1, REG_R8); /*ADD R8D, the immediate*/
        rx_rm(block, 0, 0, 0x89, REG_R8, REG_RBP, rx_state(&ESP));
    } else {
        rx_rm(block, 0, 0, 0x0fb7, REG_R8, REG_RBP, rx_state(&SP));
        rx_alu_ri(block, 0, 0, REG_R8, 2 * width);
        rx_rr(block, 0, 0, 0x01, LOAD_SEG_ARG1, REG_R8); /*ADD R8D, the immediate*/
        rx_rm(block, 1, 0, 0x89, REG_R8, REG_RBP, rx_state(&SP));
    }
    rx_rm(block, 0, 0, 0x89, REG_R9, REG_RBP, rx_state(&cpu_state.pc));
    build_far_cs_load(block);
    rx_mov_ri64(block, REG_R8, (uint64_t) (uintptr_t) &timing_retf_pm);
    rx_rm(block, 0, 0, 0x8b, REG_R8, REG_R8, 0);
    rx_rm(block, 0, 0, 0x29, REG_R8, REG_RBP, rx_state(&cpu_state._cycles)); /*SUB cycles, R8D*/
    rx_bytes(block, &ret, 1);

    if (nr_miss > FAR_MAX_MISS)
        fatal("build_retf_routine - too many miss branches\n");
    for (int c = 0; c < nr_miss; c++)
        rx_patch(miss[c], rx_here());
    rx_mov_ri(block, LOAD_SEG_ARG0, is32);
    host_x86_JMP(block, (void *) pmoderetf_pm_fast);
}

/*dynarec_call_far_w/l() for one operand size and stack width, the selector
  (zero-extended) and the return address in the argument registers and the
  target offset in cpu_state.pc: the call call_far_pm_fast() would make at
  the same level is repeated when no debug register is in use, both pushes
  lie within the SS limits and hit their write lookups, the selector's
  cs_load_cache entry holds (build_far_cs_test), and the offset is within
  the entry's limit; it leaves what that call would. Anything else goes to
  dynarec_call_far_w/l() with the caller's frame and arguments. Uses RAX,
  R8-R11 and the first argument register, and RBX, R12 and R13, which it
  saves*/
static void
build_call_far_routine(codeblock_t *block, int is32, int stack_32)
{
    static const uint8_t ret   = 0xc3;
    const int            width = is32 ? 4 : 2;
    int32_t             *miss[FAR_MAX_MISS];
    int                  nr_miss = 0;

    rx_push(block, REG_RBX);
    rx_push(block, REG_R12);
    rx_push(block, REG_R13);
    rx_rr(block, 0, 0, 0x89, LOAD_SEG_ARG0, REG_R12);

    rx_rm(block, 0, 0, 0x0fb6, REG_RAX, REG_RBP, rx_state(&cpu_state.abrt));
    rx_rr(block, 0, 0, 0x85, REG_RAX, REG_RAX);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_rm(block, 0, 0, 0x0fb7, REG_RAX, REG_RBP, rx_state(&cpu_state.CR0.w));
    rx_test_ri(block, REG_RAX, 1);
    miss[nr_miss++] = rx_jcc(block, RX_CC_Z);
    rx_rm(block, 0, 0, 0x0fb7, REG_RAX, REG_RBP, rx_state(&cpu_state.eflags));
    rx_test_ri(block, REG_RAX, VM_FLAG);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_mov_ri64(block, REG_R8, (uint64_t) (uintptr_t) &cpu_debug_regs_486);
    rx_alu_mi(block, 7, REG_R8, 0, 0);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_mov_ri64(block, REG_R8, (uint64_t) (uintptr_t) &stack32);
    rx_alu_mi(block, 7, REG_R8, 0, 0);
    miss[nr_miss++] = rx_jcc(block, stack_32 ? RX_CC_Z : RX_CC_NZ);

    /*R8D = SS base, not the null selector's mark; R10D, R9D = the offsets of
      the two pushes*/
    rx_rm(block, 0, 0, 0x8b, REG_R8, REG_RBP, rx_state(&cpu_state.seg_ss.base));
    rx_alu_ri(block, 0, 7, REG_R8, 0xffffffff);
    miss[nr_miss++] = rx_jcc(block, RX_CC_Z);
    if (stack_32)
        rx_rm(block, 0, 0, 0x8b, REG_R9, REG_RBP, rx_state(&ESP));
    else
        rx_rm(block, 0, 0, 0x0fb7, REG_R9, REG_RBP, rx_state(&SP));
    rx_rr(block, 0, 0, 0x89, REG_R9, REG_R10);
    rx_alu_ri(block, 0, 5, REG_R10, width);
    rx_alu_ri(block, 0, 5, REG_R9, 2 * width);
    if (!stack_32) {
        rx_rr(block, 0, 0, 0x0fb7, REG_R10, REG_R10); /*MOVZX R10D, R10W*/
        rx_rr(block, 0, 0, 0x0fb7, REG_R9, REG_R9);   /*MOVZX R9D, R9W*/
    }
    build_far_item_in_limits(block, REG_R10, width, miss, &nr_miss);
    build_far_item_in_limits(block, REG_R9, width, miss, &nr_miss);

    /*RBX and R13 = where the writememw()/writememl() hits store the old CS
      and the return address*/
    rx_rr(block, 0, 0, 0x01, REG_R8, REG_R10); /*ADD R10D, R8D*/
    rx_rr(block, 0, 0, 0x01, REG_R8, REG_R9);  /*ADD R9D, R8D*/
    rx_rr(block, 0, 0, 0x89, REG_R10, REG_RAX);
    rx_rr(block, 0, 0, 0x09, REG_R9, REG_RAX); /*OR EAX, R9D*/
    rx_test_ri(block, REG_RAX, width - 1);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_mov_ri64(block, REG_R11, (uint64_t) (uintptr_t) writelookup2);
    rx_rr(block, 0, 0, 0x89, REG_R10, REG_RAX);
    rx_shift_ri(block, 5, REG_RAX, 12);
    rx_rm_index(block, 0, 1, 0x8b, REG_RBX, REG_R11, REG_RAX, 3);
    rx_alu_ri(block, 1, 7, REG_RBX, 0xffffffff); /*LOOKUP_INV*/
    miss[nr_miss++] = rx_jcc(block, RX_CC_Z);
    rx_rr(block, 0, 1, 0x01, REG_R10, REG_RBX); /*ADD RBX, R10*/
    rx_rr(block, 0, 0, 0x89, REG_R9, REG_RAX);
    rx_shift_ri(block, 5, REG_RAX, 12);
    rx_rm_index(block, 0, 1, 0x8b, REG_R13, REG_R11, REG_RAX, 3);
    rx_alu_ri(block, 1, 7, REG_R13, 0xffffffff); /*LOOKUP_INV*/
    miss[nr_miss++] = rx_jcc(block, RX_CC_Z);
    rx_rr(block, 0, 1, 0x01, REG_R9, REG_R13); /*ADD R13, R9*/

    /*R9D = the target offset, in the operand size; EAX = CPL; R10D = the
      selector*/
    if (is32)
        rx_rm(block, 0, 0, 0x8b, REG_R9, REG_RBP, rx_state(&cpu_state.pc));
    else
        rx_rm(block, 0, 0, 0x0fb7, REG_R9, REG_RBP, rx_state(&cpu_state.pc));
    rx_rm(block, 0, 0, 0x0fb6, REG_RAX, REG_RBP, rx_state(&cpu_state.seg_cs.access));
    rx_shift_ri(block, 5, REG_RAX, 5);
    rx_alu_ri(block, 0, 4, REG_RAX, 3);
    rx_rr(block, 0, 0, 0x89, REG_R12, REG_R10);

    build_far_cs_test(block, miss, &nr_miss);

    /*The offset within the new CS limit*/
    rx_rm(block, 0, 0, 0x3b, REG_R9, REG_R11, FAR_ENTRY(image) + (int32_t) offsetof(x86seg, limit));
    miss[nr_miss++] = rx_jcc(block, RX_CC_A);

    /*The pushes, the old CS zero-extended*/
    rx_rm(block, 0, 0, 0x0fb7, REG_R10, REG_RBP, rx_state(&CS));
    rx_rm(block, !is32, 0, 0x89, REG_R10, REG_RBX, 0);
    rx_rm(block, !is32, 0, 0x89, LOAD_SEG_ARG1, REG_R13, 0);

    rx_rm(block, 0, 0, 0x89, REG_R9, REG_RBP, rx_state(&cpu_state.pc));
    rx_rr(block, 0, 0, 0x31, REG_R8, REG_R8);
    rx_mov_ri64(block, REG_R10, (uint64_t) (uintptr_t) &optype);
    rx_rm(block, 0, 0, 0x89, REG_R8, REG_R10, 0);
    rx_mov_ri64(block, REG_R10, (uint64_t) (uintptr_t) &cgate16);
    rx_rm(block, 0, 0, 0x89, REG_R8, REG_R10, 0);
    rx_mov_ri64(block, REG_R10, (uint64_t) (uintptr_t) &cgate32);
    rx_rm(block, 0, 0, 0x89, REG_R8, REG_R10, 0);
    rx_mov_ri64(block, REG_R10, (uint64_t) (uintptr_t) &cgate_task);
    rx_rm(block, 0, 0, 0x89, REG_R8, REG_R10, 0);
    rx_mov_ri64(block, REG_R10, (uint64_t) (uintptr_t) &call_gate_undo.active);
    rx_rm(block, 0, 0, 0x89, REG_R8, REG_R10, 0);
    rx_mov_ri64(block, REG_R10, (uint64_t) (uintptr_t) &call_far_a_pending);
    rx_rm(block, 0, 0, 0x89, REG_R8, REG_R10, 0);
    rx_rm(block, 0, 0, 0x8b, REG_R8, REG_R11, FAR_ENTRY(addr));
    rx_mov_ri64(block, REG_R10, (uint64_t) (uintptr_t) &call_far_a_addr);
    rx_rm(block, 0, 0, 0x89, REG_R8, REG_R10, 0);
    rx_rm(block, 0, 0, 0x0fb7, REG_R8, REG_R11, FAR_ENTRY(desc) + 4);
    rx_mov_ri64(block, REG_R10, (uint64_t) (uintptr_t) &call_far_a_word);
    rx_rm(block, 1, 0, 0x89, REG_R8, REG_R10, 0);
    build_far_cs_load(block);
    rx_mov_ri64(block, REG_R8, (uint64_t) (uintptr_t) &timing_call_pm);
    rx_rm(block, 0, 0, 0x8b, REG_R8, REG_R8, 0);
    rx_rm(block, 0, 0, 0x29, REG_R8, REG_RBP, rx_state(&cpu_state._cycles)); /*SUB cycles, R8D*/
    rx_rm(block, 0, 0, 0x8b, REG_R8, REG_RBP, rx_state(&cpu_state.seg_ss.base));
    rx_mov_ri64(block, REG_R10, (uint64_t) (uintptr_t) &oldss);
    rx_rm(block, 0, 0, 0x89, REG_R8, REG_R10, 0);
    if (stack_32) {
        rx_rm(block, 0, 0, 0x8b, REG_R8, REG_RBP, rx_state(&ESP));
        rx_alu_ri(block, 0, 5, REG_R8, 2 * width);
        rx_rm(block, 0, 0, 0x89, REG_R8, REG_RBP, rx_state(&ESP));
    } else {
        rx_rm(block, 0, 0, 0x0fb7, REG_R8, REG_RBP, rx_state(&SP));
        rx_alu_ri(block, 0, 5, REG_R8, 2 * width);
        rx_rm(block, 1, 0, 0x89, REG_R8, REG_RBP, rx_state(&SP));
    }
    rx_pop(block, REG_R13);
    rx_pop(block, REG_R12);
    rx_pop(block, REG_RBX);
    rx_bytes(block, &ret, 1);

    if (nr_miss > FAR_MAX_MISS)
        fatal("build_call_far_routine - too many miss branches\n");
    for (int c = 0; c < nr_miss; c++)
        rx_patch(miss[c], rx_here());
    rx_rr(block, 0, 0, 0x89, REG_R12, LOAD_SEG_ARG0);
    rx_pop(block, REG_R13);
    rx_pop(block, REG_R12);
    rx_pop(block, REG_RBX);
    host_x86_JMP(block, (void *) (is32 ? dynarec_call_far_l : dynarec_call_far_w));
}

#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
#        define LINK_SLOT(field) ((int32_t) offsetof(codegen_link_slot_t, field))
#        define LINK_BLOCK(field) ((int32_t) offsetof(codeblock_t, field))
#        define LINK_MAX_MISS    32
#        define LX_CC_LE         0xe

_Static_assert(LINK_WHY_COUNT <= LINK_WHY_LIVE, "why keeps its live bit apart from the reasons");
_Static_assert(offsetof(codegen_link_slot_t, npxc) == offsetof(codegen_link_slot_t, status) + 2,
               "status and npxc are compared as one word");
_Static_assert(offsetof(cpu_events_t, throttle_run) == offsetof(cpu_events_t, stpclk) + 4,
               "stpclk and throttle_run are tested as one quadword");
_Static_assert(offsetof(cpu_state_t, _smi_line) == offsetof(cpu_state_t, abrt) + 1,
               "abrt and smi_line are loaded as one word");
_Static_assert(offsetof(codegen_link_slot_t, exit_pc) == 0 && offsetof(codegen_link_slot_t, exit_cs) == 4
                   && sizeof(codegen_link_slot_t) == 104 && !(offsetof(codegen_link_slot_t, page_mask) & 7)
                   && offsetof(codegen_link_set_t, e) == 8 && sizeof(codegen_link_set_t) == 320,
               "the set lookup compares a key as one word, copies a slot as 13 words, and finds a set as 320 * its number");
_Static_assert((uint32_t) (13u * 0xc4ec4ec5u) == 1 && (uint64_t) sizeof(codegen_link_slots) < 0x100000000ull,
               "the set lookup finds a slot's site from its 32-bit offset with the inverse of 13");
_Static_assert(CODEGEN_LINK_SET_ONE >= CODEGEN_LINK_SETS, "the set lookup takes CODEGEN_LINK_SET_ONE for no set");
_Static_assert(offsetof(codegen_link_slot_t, epoch) == 84, "epoch fills the padding before page_mask");
_Static_assert(offsetof(cpu_events_t, flush_pending) == offsetof(cpu_events_t, was_reset) + 4
                   && offsetof(cpu_events_t, ne) == offsetof(cpu_events_t, init) + 4
                   && offsetof(cpu_events_t, override_dynarec) == offsetof(cpu_events_t, force_interpreter) + 4
                   && offsetof(cpu_events_t, throttle_run) == offsetof(cpu_events_t, stpclk) + 4,
               "the event flags are read as quadwords of two adjacent fields");
#        define LINK_SET_E(n) ((int32_t) offsetof(codegen_link_set_t, e[n]))

/*op reg, [p] for a global p: RBP-relative when in reach, as globals in the
  image next to cpu_state are, otherwise through R11*/
static void
lx_abs(codeblock_t *block, int p66, int w, uint16_t op, int reg, void *p)
{
    intptr_t disp = (intptr_t) p - ((intptr_t) &cpu_state + 128);

    if (disp == (int32_t) disp)
        rx_rm(block, p66, w, op, reg, REG_RBP, (int32_t) disp);
    else {
        rx_mov_ri64(block, REG_R11, (uint64_t) (uintptr_t) p);
        rx_rm(block, p66, w, op, reg, REG_R11, 0);
    }
}

#        ifdef USE_DYNAREC_STATS
/*INC qword [counter] while DYNAREC_STATS=1*/
static void
lx_count(codeblock_t *block, int counter)
{
    if (dyn_stats_runtime)
        lx_abs(block, 0, 1, 0xff, 0, &dyn_stats[counter]);
}

/*Counts the slot's why under DYNAREC_STATS. RBX = the slot, uses R9 and R10.*/
static void
lx_count_why(codeblock_t *block)
{
    if (!dyn_stats_runtime)
        return;
    const intptr_t disp = (intptr_t) &dyn_stats[DYN_ST_LW_NONE] - ((intptr_t) &cpu_state + 128);

    rx_rm(block, 0, 0, 0x0fb6, REG_R10, REG_RBX, LINK_SLOT(why)); /*MOVZX R10D, byte why*/
    rx_alu_ri(block, 0, 4, REG_R10, LINK_WHY_LIVE - 1);             /*AND R10D, the reason bits*/
    if (disp == (int32_t) disp) {
        static const uint8_t inc_rbp[4] = { 0x4a, 0xff, 0x84, 0xd5 }; /*INC qword [RBP + R10*8 + disp32]*/
        const int32_t        d32        = (int32_t) disp;

        rx_bytes(block, inc_rbp, 4);
        rx_bytes(block, (const uint8_t *) &d32, 4);
    } else {
        static const uint8_t inc_r9[4] = { 0x4b, 0xff, 0x04, 0xd1 }; /*INC qword [R9 + R10*8]*/

        rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &dyn_stats[DYN_ST_LW_NONE]);
        rx_bytes(block, inc_r9, 4);
    }
}

/*INC qword [counter] while DYNAREC_STATS=1*/
static void
ss_count(codeblock_t *block, int counter)
{
    if (dyn_stats_runtime)
        lx_abs(block, 0, 1, 0xff, 0, &dyn_stats[counter]);
}
#        else
#            define lx_count(block, counter) ((void) 0)
#            define lx_count_why(block)      ((void) 0)
#            define ss_count(block, counter) ((void) 0)
#        endif

/*Drops the shadow frames on a return to C. Keeps RAX.*/
static void
ss_unwind_emit(codeblock_t *block)
{
    static const uint8_t imul_add[6] = { 0x6b, 0xc9, SS_ENTRY_BYTES, 0x48, 0x01, 0xcc }; /*IMUL ECX, ECX, imm8; ADD RSP, RCX*/

    lx_abs(block, 0, 0, 0x8b, REG_RCX, &codegen_ss_depth);
    rx_bytes(block, imul_add, 6);
    rx_rr(block, 0, 0, 0x31, REG_RCX, REG_RCX);
    lx_abs(block, 0, 0, 0x89, REG_RCX, &codegen_ss_depth);
}

/*Pushes the shadow frame of a block ending on a near CALL, then leaves through its exit.*/
static void
ss_call_emit(codeblock_t *block, uint32_t ret_pc)
{
    static const uint8_t add_rsp8[4] = { 0x48, 0x83, 0xc4, 0x08 };                  /*ADD RSP, 8*/
    static const uint8_t sub_frame[4] = { 0x48, 0x83, 0xec, SS_FRAME_BYTES };        /*SUB RSP, imm8*/
    const uint8_t        depth_max    = SS_DEPTH_MAX;
    uint8_t              push[5]      = { 0x68 };                                     /*PUSH imm32*/
    uint8_t              call[5]      = { 0xe8 };                                     /*CALL rel32*/
    int32_t             *full;
    int32_t             *frame;

    /*One chunk, so the CMP is not split from its imm8*/
    codegen_alloc(block, SS_EMIT_BYTES);
    lx_abs(block, 0, 0, 0x83, 7, &codegen_ss_depth); /*CMP dword [depth], imm8*/
    rx_bytes(block, &depth_max, 1);
    full = rx_jcc(block, 0x3);                       /*JAE*/
    lx_abs(block, 0, 0, 0xff, 0, &codegen_ss_depth); /*INC dword [depth]*/
    ss_count(block, DYN_ST_SS_PUSH);
    memcpy(&push[1], &ret_pc, 4);
    rx_bytes(block, push, 5);
    rx_bytes(block, call, 5);
    frame = (int32_t *) &block_write_data[block_pos - 4];
    /*The matching guest return lands here*/
    rx_bytes(block, add_rsp8, 4);
    link_exit_ret = 1;
    codegen_link_exit(block);
    link_exit_ret = 0;
    rx_patch(frame, rx_here());
    rx_bytes(block, sub_frame, 4);
    rx_patch(full, rx_here());
}

/*Leaves a block ending on a near RET: host RET on a shadow frame match, else the table exit.*/
static void
ss_ret_emit(codeblock_t *block)
{
    static const uint8_t add_frame[5] = { 0x48, 0x83, 0xc4, SS_FRAME_BYTES, 0xc3 }; /*ADD RSP, imm8; RET*/
    const uint8_t        zero         = 0;
    int32_t             *empty;
    int32_t             *miss;

    codegen_alloc(block, SS_EMIT_BYTES);
    lx_abs(block, 0, 0, 0x83, 7, &codegen_ss_depth); /*CMP dword [depth], 0*/
    rx_bytes(block, &zero, 1);
    empty = rx_jcc(block, RX_CC_Z);
    rx_rm(block, 0, 0, 0x8b, REG_RAX, REG_RBP, rx_state(&cpu_state.pc));
    rx_rm(block, 0, 0, 0x3b, REG_RAX, REG_RSP, SS_FRAME_BYTES + 8); /*CMP EAX, the frame's return pc*/
    miss = rx_jcc(block, RX_CC_NZ);
    lx_abs(block, 0, 0, 0xff, 1, &codegen_ss_depth);                /*DEC dword [depth]*/
    ss_count(block, DYN_ST_SS_HIT);
    rx_bytes(block, add_frame, 5);
    if (dyn_stats_runtime) {
        int32_t *done;

        rx_patch(empty, rx_here());
        ss_count(block, DYN_ST_SS_EMPTY);
        done = rx_jmp(block);
        rx_patch(miss, rx_here());
        ss_count(block, DYN_ST_SS_MISS);
        rx_patch(done, rx_here());
    } else {
        rx_patch(empty, rx_here());
        rx_patch(miss, rx_here());
    }
}

/*Emits the checks and stores shared by direct exits. RAX = the slot, R15 = the target's link entry, RDI = the
  target block.*/
static void
build_link_tail(codeblock_t *block)
{
    static const uint8_t jmp_r15[3] = { 0x41, 0xff, 0xe7 }; /*JMP R15*/
    int32_t *miss[4];

    codegen_link_tail = rx_here();
    rx_rm(block, 0, 0, 0x0fb7, REG_R9, REG_RBP, rx_state(&cpu_state.abrt)); /*abrt and smi_line*/
    lx_abs(block, 0, 0, 0x0b, REG_R9, &cpu_dr_armed);
    lx_abs(block, 0, 1, 0x0b, REG_R9, &x86_was_reset);         /*and cpu_flush_pending*/
    lx_abs(block, 0, 1, 0x0b, REG_R9, &cpu_init);              /*and new_ne*/
    lx_abs(block, 0, 1, 0x0b, REG_R9, &cpu_force_interpreter); /*and cpu_override_dynarec*/
    lx_abs(block, 0, 1, 0x0b, REG_R9, &cpu_stpclk);            /*and throttle_run*/
    miss[0] = rx_jcc(block, RX_CC_NZ);
    rx_rm(block, 0, 0, 0x0fb7, REG_R9, REG_RBP, rx_state(&cpu_state.flags));
    rx_test_ri(block, REG_R9, T_FLAG);
    miss[1] = rx_jcc(block, RX_CC_NZ);
    rx_rm(block, 0, 0, 0x8b, REG_R9, REG_RBP, rx_state(&cpu_state._cycles));
    lx_abs(block, 0, 0, 0x3b, REG_R9, &codegen_link_floor);
    miss[2] = rx_jcc(block, LX_CC_LE);
    lx_abs(block, 0, 0, 0x8b, REG_R9, &mem_map_gen);
    lx_abs(block, 0, 0, 0x3b, REG_R9, &codegen_link_map_seen);
    miss[3] = rx_jcc(block, RX_CC_NZ);
    /*oldcs and oldcpl need no store, since the CS is unchanged*/
    rx_rr(block, 0, 0, 0x31, REG_RCX, REG_RCX);
    lx_abs(block, 0, 0, 0x89, REG_RCX, &cpu_halted);
    lx_abs(block, 0, 0, 0x89, REG_RCX, &cpu_fetch_device);
    rx_rr(block, 0, 0, 0xff, 0, REG_RCX);                         /*INC ECX*/
    rx_rm(block, 0, 0, 0x88, REG_RCX, REG_RDI, LINK_BLOCK(used)); /*MOV block->used, CL*/
    lx_count(block, DYN_ST_LX_DIRECT);
    rx_bytes(block, jmp_r15, 3);
    for (int c = 0; c < 4; c++)
        rx_patch(miss[c], rx_here());
    host_x86_JMP(block, codegen_link_rout);
}

/*Emits the second-page checks for a two-page target, then continues in codegen_link_tail.*/
static void
build_link_tail2(codeblock_t *block)
{
    static const uint8_t load_xlat[4] = { 0x49, 0x8b, 0x14, 0xd3 };       /*MOV RDX, [R11 + RDX*8]*/
    static const uint8_t exec_chk[5]  = { 0x49, 0x83, 0x3c, 0xd3, 0x00 }; /*CMP qword [R11 + RDX*8], 0*/
    int32_t *miss[5];
    int      nr_miss = 0;
    int32_t *byte_mask;
    int32_t *no_paging;
    void    *xlat_done;

    codegen_link_tail2 = rx_here();
    /*The second page's code not written since*/
    rx_rm(block, 0, 1, 0x8b, REG_RCX, REG_RDI, LINK_BLOCK(page_mask2));
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RDI, LINK_BLOCK(dirty_mask2));
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RDX, 0);
    rx_rr(block, 0, 1, 0x85, REG_RCX, REG_RDX);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    /*ECX = the linear address, EDX = its physical address*/
    rx_rm(block, 0, 0, 0x8b, REG_RCX, REG_RDI, LINK_BLOCK(pc_2));
    rx_rm(block, 0, 0, 0x0fb7, REG_RDX, REG_RDI, LINK_BLOCK(flags));
    rx_test_ri(block, REG_RDX, CODEBLOCK_BYTE_MASK);
    byte_mask = rx_jcc(block, RX_CC_Z);
    rx_rm(block, 0, 0, 0x8b, REG_RCX, REG_RDI, LINK_BLOCK(pc));
    rx_alu_ri(block, 0, 0, REG_RCX, 0x40);
    rx_patch(byte_mask, rx_here());
    rx_rm(block, 0, 0, 0x8b, REG_R9, REG_RBP, rx_state(&cpu_state.CR0.l));
    rx_rr(block, 0, 0, 0x85, REG_R9, REG_R9);
    no_paging = rx_jcc(block, RX_CC_NS);
    rx_rr(block, 0, 0, 0x89, REG_RCX, REG_RDX); /*MOV EDX, ECX*/
    rx_shift_ri(block, 5, REG_RDX, 12);
    rx_mov_ri64(block, REG_R11, (uint64_t) (uintptr_t) readlookup2);
    rx_bytes(block, load_xlat, 4);
    rx_alu_ri(block, 0, 7, REG_RDX, 0xffffffff);
    miss[nr_miss++] = rx_jcc(block, RX_CC_Z);
    rx_rr(block, 0, 1, 0x01, REG_RCX, REG_RDX); /*ADD RDX, RCX*/
    lx_abs(block, 0, 1, 0x2b, REG_RDX, &ram);   /*SUB RDX, ram*/
    xlat_done = rx_here();
    rx_rm(block, 0, 0, 0x8b, REG_R8, REG_RDI, LINK_BLOCK(phys_2));
    rx_rr(block, 0, 0, 0x31, REG_RDX, REG_R8); /*XOR R8D, EDX*/
    rx_test_ri(block, REG_R8, 0xfffff000);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_rm(block, 0, 0, 0x8b, REG_RDX, REG_RDI, LINK_BLOCK(phys_2));
    rx_shift_ri(block, 5, REG_RDX, MEM_GRANULARITY_BITS);
    rx_mov_ri64(block, REG_R11, (uint64_t) (uintptr_t) _mem_exec);
    rx_bytes(block, exec_chk, 5);
    miss[nr_miss++] = rx_jcc(block, RX_CC_Z);
    host_x86_JMP(block, codegen_link_tail);
    rx_patch(no_paging, rx_here());
    lx_abs(block, 0, 0, 0x8b, REG_RDX, &rammask);
    rx_rr(block, 0, 0, 0x21, REG_RCX, REG_RDX); /*AND EDX, ECX*/
    rx_patch(rx_jmp(block), xlat_done);
    for (int c = 0; c < nr_miss; c++)
        rx_patch(miss[c], rx_here());
    host_x86_JMP(block, codegen_link_rout);
}

/*Emits a link area for every table slot.*/
static void
build_link_table_areas(codeblock_t *block)
{
    for (int t = 0; t < CODEGEN_LINK_TABLE; t++) {
        const int site = BLOCK_SIZE * CODEGEN_LINK_SLOTS + t;

        codegen_alloc(block, LINK_RET_AREA_BYTES);
        link_site_area[site] = &block_write_data[block_pos];
        if (!t)
            link_table_areas = link_site_area[site];
        link_site_ret[site]  = 1;
        link_table_jmp[t]    = codegen_link_rout;
        host_x86_JMP(block, codegen_link_rout);
        memset(&block_write_data[block_pos], 0xcc, LINK_RET_AREA_BYTES - 5);
        block_pos += LINK_RET_AREA_BYTES - 5;
    }
}

static int32_t
link_rel(const void *dst, const uint8_t *after)
{
    return (int32_t) ((intptr_t) dst - (intptr_t) after);
}

/*The table slot number of a site, -1 for an own or spill site*/
static int
link_site_table(uint32_t site)
{
    const int t = (int) site - BLOCK_SIZE * CODEGEN_LINK_SLOTS;

    return ((t >= 0) && (t < CODEGEN_LINK_TABLE)) ? t : -1;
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
    uint8_t  *jmp   = codegen_link_site_jmp[site];
    uint8_t  *area  = link_site_area[site];
    const int table = link_site_table(site);
    int32_t   rel;

    LINK_WHY_UNLIVE(&codegen_link_slots[0][0] + site);
    if ((table >= 0) && area && (link_table_jmp[table] == area)) {
        link_table_jmp[table] = codegen_link_rout;
        DYN_ST(DYN_ST_DIRECT_UNDO);
        if (why)
            DYN_ST(why);
    } else if (jmp && area && (jmp[0] == 0xe9)) {
        memcpy(&rel, jmp + 1, 4);
        if (rel == link_rel(area, jmp + 5)) {
            rel = link_rel(codegen_link_rout, jmp + 5);
            memcpy(jmp + 1, &rel, 4);
            DYN_ST(DYN_ST_DIRECT_UNDO);
            if (why)
                DYN_ST(why);
        }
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
    codegen_link_site_jmp[site] = NULL;
    link_site_area[site]        = NULL;
    link_site_relinks[site]     = 0;
    link_site_relink_win[site]  = (uint8_t) (tsc >> LINK_RELINK_WIN_SHIFT);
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

/*The block whose exit uses a site, own or spill*/
static codeblock_t *
link_site_block(int site)
{
    if (site >= CODEGEN_LINK_SPILL_SITE)
        return &codeblock[link_spill_owner[site - CODEGEN_LINK_SPILL_SITE]];
    return &codeblock[site / CODEGEN_LINK_SLOTS];
}

#        ifdef USE_DYNAREC_STATS
/*Where a site is, in the order of DYN_ST_LWP_END on*/
enum {
    LINK_SITE_END,
    LINK_SITE_MID,
    LINK_SITE_TABLE,
    LINK_SITE_SPILL
};

static int
link_site_where(int site)
{
    if (site >= CODEGEN_LINK_SPILL_SITE)
        return LINK_SITE_SPILL;
    if (site >= BLOCK_SIZE * CODEGEN_LINK_SLOTS)
        return LINK_SITE_TABLE;
    return (site % CODEGEN_LINK_SLOTS) ? LINK_SITE_MID : LINK_SITE_END;
}

/*Counter index of a site's exit kind, from DYN_ST_LDK_JMP on.*/
static int
link_site_kind(int site)
{
    const int w = link_site_where(site);

    if (w == LINK_SITE_END)
        return link_site_block(site)->end_kind;
    return DYN_END_FALL + w;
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

/*Bytes of a link area*/
static uint8_t *ld_p;
static void
ld_b(int n, ...)
{
    va_list ap;

    va_start(ap, n);
    while (n--)
        *ld_p++ = (uint8_t) va_arg(ap, int);
    va_end(ap);
}
static void
ld_d(uint32_t d)
{
    memcpy(ld_p, &d, 4);
    ld_p += 4;
}
static void
ld_q(uint64_t q)
{
    memcpy(ld_p, &q, 8);
    ld_p += 8;
}
/*op reg, [p] for a one-byte op, RBP-relative or through R11.*/
static void
ld_abs(int w, uint8_t op, int reg, const void *p)
{
    const intptr_t disp = (intptr_t) p - ((intptr_t) &cpu_state + 128);
    const uint8_t  rex  = 0x40 | (w ? 8 : 0) | ((reg & 8) ? 4 : 0);

    if (disp == (int32_t) disp) {
        if (rex != 0x40)
            ld_b(1, rex);
        ld_b(2, op, 0x85 | ((reg & 7) << 3)); ld_d((uint32_t) (int32_t) disp);
    } else {
        ld_b(2, 0x49, 0xbb); ld_q((uintptr_t) p);                                    /*MOV R11, imm64*/
        ld_b(3, rex | 1, op, 0x03 | ((reg & 7) << 3));
    }
}
/*JNZ or JZ to the area's miss, displacement patched later.*/
static uint8_t *
ld_jnz(void)
{
    ld_b(2, 0x0f, 0x85);
    ld_d(0);
    return ld_p - 4;
}
static uint8_t *
ld_jz(void)
{
    ld_b(2, 0x0f, 0x84);
    ld_d(0);
    return ld_p - 4;
}

/*Writes the checks for a filled slot into the exit's link area.*/
static void
link_direct_emit(uint8_t *area, int bytes, const codegen_link_slot_t *slot, const codeblock_t *target, const codeblock_t *from, int ret)
{
    const int same_page    = !ret && !((from->pc ^ slot->virt) & ~0xfff);
    const int same_granule = !ret && ((slot->phys_page >> MEM_GRANULARITY_BITS) == (from->phys >> MEM_GRANULARITY_BITS));
    uint8_t  *miss[16];
    int       nr_miss = 0;

    ld_p = area;
    /*Check the exit's pc*/
    ld_b(2, 0x81, 0xbd); ld_d(rx_state(&cpu_state.pc)); ld_d(slot->exit_pc);         /*CMP [pc], imm*/
    miss[nr_miss++] = ld_jnz();
    if (ret) {
        ld_b(2, 0x81, 0xbd); ld_d(rx_state(&cpu_state.seg_cs.base)); ld_d(slot->exit_cs); /*CMP [CS base], imm*/
        miss[nr_miss++] = ld_jnz();
        ld_b(3, 0x44, 0x8b, 0x8d); ld_d(rx_state(&cpu_state.CR0.l));                  /*MOV R9D, [CR0]*/
        ld_b(3, 0x41, 0x81, 0xe1); ld_d(0xc0000000);                                  /*AND R9D, imm*/
        ld_b(3, 0x41, 0x81, 0xf9); ld_d(slot->cr0_bits);                              /*CMP R9D, imm*/
        miss[nr_miss++] = ld_jnz();
    }
    /*Check the status bits and FPU classes*/
    ld_b(2, 0x49, 0xbb); ld_q((uintptr_t) &cpu_cur_status);                           /*MOV R11, imm64*/
    ld_b(4, 0x45, 0x0f, 0xb7, 0x0b);                                                  /*MOVZX R9D, word [R11]*/
    ld_b(3, 0x41, 0x81, 0xf1); ld_d(slot->status);                                    /*XOR R9D, imm*/
    ld_b(3, 0x41, 0xf7, 0xc1); ld_d(~(uint32_t) (CPU_STATUS_FPU_PC24 | CPU_STATUS_FPU_RC_NZ)); /*TEST R9D, imm*/
    miss[nr_miss++] = ld_jnz();
    ld_b(2, 0xf6, 0x85); ld_d(rx_state(&cpu_state.npxc) + 1); ld_b(1, 0x03);         /*TEST byte [npxc + 1], PC*/
    miss[nr_miss++] = (slot->npxc & 0x400) ? ld_jz() : ld_jnz();
    ld_b(2, 0xf6, 0x85); ld_d(rx_state(&cpu_state.npxc) + 1); ld_b(1, 0x0c);         /*TEST byte [npxc + 1], RC*/
    miss[nr_miss++] = (slot->npxc & 0x1000) ? ld_jz() : ld_jnz();
    /*Another page: its translation as when the slot was filled*/
    if (!same_page) {
        if (slot->xlat) {
            ld_b(2, 0x49, 0xbb); ld_q((uintptr_t) slot->xlat);                        /*MOV R11, imm64*/
            ld_b(3, 0x4d, 0x8b, 0x0b);                                                /*MOV R9, [R11]*/
            ld_b(2, 0x49, 0xbc); ld_q((uint64_t) slot->xlat_val);                     /*MOV R12, imm64*/
            ld_b(3, 0x4d, 0x39, 0xe1);                                                /*CMP R9, R12*/
        } else {
            ld_b(2, 0x49, 0xbb); ld_q((uintptr_t) &rammask);
            ld_b(3, 0x41, 0x81, 0x3b); ld_d(slot->rammask);                           /*CMP [R11], imm*/
        }
        miss[nr_miss++] = ld_jnz();
    }
    /*Another granule: it still has code memory*/
    if (!same_granule) {
        ld_b(2, 0x49, 0xbb); ld_q((uintptr_t) &_mem_exec[slot->phys_page >> MEM_GRANULARITY_BITS]);
        ld_b(4, 0x49, 0x83, 0x3b, 0x00);                                              /*CMP qword [R11], 0*/
        miss[nr_miss++] = ld_jz();
    }
    /*The target's code not written since*/
    ld_b(2, 0x49, 0xbb); ld_q((uintptr_t) slot->dirty_mask);
    ld_b(3, 0x4d, 0x8b, 0x0b);                                                        /*MOV R9, [R11]*/
    ld_b(2, 0x49, 0xbc); ld_q(slot->page_mask);
    ld_b(3, 0x4d, 0x85, 0xe1);                                                        /*TEST R9, R12*/
    miss[nr_miss++] = ld_jnz();
    if (slot->top_mask) {
        ld_b(3, 0x44, 0x8b, 0x8d); ld_d(rx_state(&cpu_state.TOP));                    /*MOV R9D, [TOP]*/
        ld_b(4, 0x41, 0x83, 0xe1, 7);                                                 /*AND R9D, 7*/
        ld_b(4, 0x41, 0x83, 0xf9, slot->top);                                         /*CMP R9D, imm8*/
        miss[nr_miss++] = ld_jnz();
    }
    if (!ret && target->page_mask2) {
        ld_b(2, 0x49, 0xbf); ld_q((uintptr_t) slot->entry);                           /*MOV R15, imm64*/
        ld_b(2, 0x48, 0xbf); ld_q((uintptr_t) target);                                /*MOV RDI, imm64*/
        ld_b(1, 0xe9); ld_d(link_rel(codegen_link_tail2, ld_p + 4));
    } else {
        /*Checks and stores of build_link_tail, then the jump to the target's link entry*/
        ld_b(4, 0x44, 0x0f, 0xb7, 0x8d); ld_d(rx_state(&cpu_state.abrt));            /*MOVZX R9D, abrt and smi_line*/
        ld_abs(0, 0x0b, REG_R9, &cpu_dr_armed);
        ld_abs(1, 0x0b, REG_R9, &x86_was_reset);
        ld_abs(1, 0x0b, REG_R9, &cpu_init);
        ld_abs(1, 0x0b, REG_R9, &cpu_force_interpreter);
        ld_abs(1, 0x0b, REG_R9, &cpu_stpclk);
        miss[nr_miss++] = ld_jnz();
        ld_b(4, 0x44, 0x0f, 0xb7, 0x8d); ld_d(rx_state(&cpu_state.flags));          /*MOVZX R9D, flags*/
        ld_b(3, 0x41, 0xf7, 0xc1); ld_d(T_FLAG);                                      /*TEST R9D, imm*/
        miss[nr_miss++] = ld_jnz();
        ld_b(3, 0x44, 0x8b, 0x8d); ld_d(rx_state(&cpu_state._cycles));               /*MOV R9D, cycles*/
        ld_abs(0, 0x3b, REG_R9, &codegen_link_floor);
        ld_b(2, 0x0f, 0x8e); ld_d(0);                                                 /*JLE miss*/
        miss[nr_miss++] = ld_p - 4;
        ld_abs(0, 0x8b, REG_R9, &mem_map_gen);
        ld_abs(0, 0x3b, REG_R9, &codegen_link_map_seen);
        miss[nr_miss++] = ld_jnz();
        if (ret) {
            ld_b(3, 0x0f, 0xb7, 0x8d); ld_d(rx_state(&cpu_state.seg_cs.seg));        /*MOVZX ECX, CS*/
            ld_b(1, 0x66); ld_abs(0, 0x89, REG_RCX, &oldcs);
            ld_b(3, 0x0f, 0xb6, 0x8d); ld_d(rx_state(&cpu_state.seg_cs.access));     /*MOVZX ECX, CS access*/
            ld_b(3, 0xc1, 0xe9, 5);                                                   /*SHR ECX, 5*/
            ld_b(3, 0x83, 0xe1, 3);                                                   /*AND ECX, 3*/
            ld_abs(0, 0x89, REG_RCX, &oldcpl);
        }
        ld_b(2, 0x31, 0xc9);                                                          /*XOR ECX, ECX*/
        ld_abs(0, 0x89, REG_RCX, &cpu_halted);
        ld_abs(0, 0x89, REG_RCX, &cpu_fetch_device);
#        ifdef USE_DYNAREC_STATS
        if (dyn_stats_runtime)
            ld_abs(1, 0xff, 0, &dyn_stats[DYN_ST_LX_DIRECT]);                         /*INC qword*/
#        endif
        ld_b(2, 0xff, 0xc1);                                                          /*INC ECX*/
        ld_b(2, 0x49, 0xbb); ld_q((uintptr_t) target);                                /*MOV R11, imm64*/
        ld_b(3, 0x41, 0x88, 0x8b); ld_d((uint32_t) offsetof(codeblock_t, used));     /*MOV [R11 + used], CL*/
        ld_b(1, 0xe9); ld_d(link_rel(slot->entry, ld_p + 4));
    }
    for (int c = 0; c < nr_miss; c++) {
        const int32_t rel = link_rel(ld_p, miss[c] + 4);
        memcpy(miss[c], &rel, 4);
    }
    ld_b(1, 0xe9); ld_d(link_rel(codegen_link_rout, ld_p + 4));
    if ((ld_p - area) > bytes)
        fatal("link_direct_emit - area of %i bytes\n", (int) (ld_p - area));
    DYN_ST(DYN_ST_DIRECT_EMIT);
}

void codegen_link_direct(codegen_link_slot_t *slot, codeblock_t *target);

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
    const int site  = slot - &codegen_link_slots[0][0];
    const int table = (site >= 0) ? link_site_table(site) : -1;
    uint8_t  *jmp;
    uint8_t  *area;
    int32_t   rel;
    int       nr;

    uint32_t  rec;
    uint8_t   win;

    if ((site < 0) || ((table < 0) && (site >= BLOCK_SIZE * CODEGEN_LINK_SLOTS) && (site < CODEGEN_LINK_SPILL_SITE))
        || (site >= CODEGEN_LINK_SITES)) {
        LINK_WHY(slot, LINK_WHY_TABLE);
        return;
    }
    jmp  = codegen_link_site_jmp[site];
    area = link_site_area[site];
    if (!area || ((table < 0) && (!jmp || (jmp[0] != 0xe9)))) {
        DYN_ST(DYN_ST_LD_SHARED);
        LINK_WHY(slot, LINK_WHY_SHARED);
        return;
    }
    if (slot->entry == NULL)
        return;
    if (target->chk_dirty) {
        DYN_ST(DYN_ST_LD_CHK);
        LINK_WHY(slot, LINK_WHY_CHK);
        return;
    }
    /*A return site's target must be in one page*/
    if (target->page_mask2 && link_site_ret[site]) {
        DYN_ST(DYN_ST_LD_2PAGE);
        LINK_WHY(slot, LINK_WHY_2PAGE);
        return;
    }
    /*Rewrite the area for a new record, at most LINK_RELINK_MAX times per time window.*/
    rec = link_rec_hash(slot);
    if (table >= 0)
        rel = (link_table_jmp[table] == codegen_link_rout) ? 0 : 1;
    else {
        memcpy(&rel, jmp + 1, 4);
        rel = (rel == link_rel(codegen_link_rout, jmp + 5)) ? 0 : 1;
    }
    if (rel) {
        if (link_site_rec[site] == rec) {
            DYN_ST(DYN_ST_LD_LINKED);
            LINK_WHY(slot, LINK_WHY_AREA | LINK_WHY_LIVE);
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
                const int g = codegen_link_rec_diff(link_site_recf[site], slot);

                DYN_ST(DYN_ST_LDS_PC + g);
                DYN_ST(DYN_ST_LDK_JMP + link_site_kind(site));
                LINK_WHY(slot, g ? (LINK_WHY_SET_PC + g) : (LINK_WHY_SETP_END + link_site_where(site)));
            } else
#        endif
                LINK_WHY(slot, LINK_WHY_SET);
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
        LINK_WHY(slot, LINK_WHY_WAIT);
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
    LINK_WHY(slot, LINK_WHY_AREA | LINK_WHY_LIVE);
    link_site_unlist(site);
    link_direct_emit(area, link_site_ret[site] ? LINK_RET_AREA_BYTES : LINK_AREA_BYTES, slot, target,
                     (table >= 0) ? NULL : link_site_block(site), link_site_ret[site]);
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
    if (table >= 0)
        link_table_jmp[table] = area;
    else {
        rel = link_rel(area, jmp + 5);
        memcpy(jmp + 1, &rel, 4);
    }
}

/*Emits a link area for each site of the block being compiled.*/
static void
link_areas_emit(codeblock_t *block)
{
    for (int i = 0; i < link_areas_nr; i++) {
        const int site  = link_areas_pending[i];
        const int bytes = link_site_ret[site] ? LINK_RET_AREA_BYTES : LINK_AREA_BYTES;

        codegen_alloc(block, bytes);
        link_site_area[site] = &block_write_data[block_pos];
        host_x86_JMP(block, codegen_link_rout);
        memset(&block_write_data[block_pos], 0xcc, bytes - 5);
        block_pos += bytes - 5;
    }
    link_areas_nr = 0;
}

/*Entered by a jump from the end of a block, with RAX = the exit's slot and
  RBP = &cpu_state + 128. Repeats what exec386_dynarec() and
  exec386_dynarec_dyn() do between that block and the next one, assuming
  nothing in that stretch has anything to do: if any check fails it returns
  to C exactly as the block's own epilogue did, before any store. On a hit
  it does the stores the C loop would have done and jumps to the next
  block's link entry, which runs on the frame this block's prologue built.

  Every other register is free: the block has written every guest register
  back, and a miss restores the saved ones from the frame. All branches are
  rel32, so the routine may run across code chunks.*/
static void
build_link_routine(codeblock_t *block)
{
    static const uint8_t jmp_r15[3]   = { 0x41, 0xff, 0xe7 };       /*JMP R15*/
    static const uint8_t load_xlat[4] = { 0x49, 0x8b, 0x14, 0xd3 }; /*MOV RDX, [R11 + RDX*8]*/
    int32_t *miss[LINK_MAX_MISS];
    int      nr_miss = 0;
    int32_t *nmi_set;
    int32_t *nmi_ok;
    int32_t *irq_ok;
    int32_t *used_set;
    int32_t *gen_check;
    int32_t *run_left;
    int32_t *uncached;
    int32_t *no_paging;
    int32_t *cached;
    int32_t *two_page;
    int32_t *one_page;
    int32_t *byte_mask;
    int32_t *no_paging_2;
    int32_t *chk_none;
    void    *nmi_done;
    void    *gen_done;
    void    *irq_done;
    void    *xlat_done;
    void    *two_page_done;
    void    *xlat_2_done;
    void    *miss_dest;
    int32_t *key_miss[2];
    void    *key_done;

    /*Start in a fresh chunk, so the hit path has no chunk-linking jumps*/
    codegen_alloc(block, BLOCK_MAX - JMP_LEN_BYTES);
    codegen_link_rout = rx_here();
    lx_count(block, DYN_ST_LX_ROUT);

    /*RBX = the exit's slot, whose exit_pc and exit_cs must match cpu_state.pc
      and the CS base and whose entry must be set; R15 = its entry;
      ESI = cs + pc*/
    rx_rm(block, 0, 0, 0x8b, REG_RCX, REG_RBP, rx_state(&cpu_state.pc));
    rx_rm(block, 0, 0, 0x8b, REG_RDX, REG_RBP, rx_state(&cpu_state.seg_cs.base));
    rx_rr(block, 0, 0, 0x89, REG_RCX, REG_RSI); /*MOV ESI, ECX*/
    rx_rr(block, 0, 0, 0x01, REG_RDX, REG_RSI); /*ADD ESI, EDX*/
    rx_rr(block, 0, 1, 0x89, REG_RAX, REG_RBX); /*MOV RBX, RAX*/
    rx_rm(block, 0, 0, 0x3b, REG_RCX, REG_RBX, LINK_SLOT(exit_pc));
    key_miss[0] = rx_jcc(block, RX_CC_NZ);
    rx_rm(block, 0, 0, 0x3b, REG_RDX, REG_RBX, LINK_SLOT(exit_cs));
    key_miss[1] = rx_jcc(block, RX_CC_NZ);
    key_done    = rx_here();
    rx_rm(block, 0, 1, 0x8b, REG_R15, REG_RBX, LINK_SLOT(entry));
    rx_rr(block, 0, 1, 0x85, REG_R15, REG_R15);
    miss[nr_miss++] = rx_jcc(block, RX_CC_Z);

    /*Check that the target is unchanged. RDI = the target*/
    rx_rm(block, 0, 1, 0x8b, REG_RDI, REG_RBX, LINK_SLOT(block));
    lx_abs(block, 0, 0, 0x8b, REG_R9, &codegen_link_epoch);
    rx_rm(block, 0, 0, 0x3b, REG_R9, REG_RBX, LINK_SLOT(epoch));
    gen_check = rx_jcc(block, RX_CC_NZ);
    gen_done  = rx_here();

    /*Nothing pending for the loop, and the loop would pick the recompiler.
      An armed debug breakpoint is a miss, so the loop makes its per-block
      check (dr_blocks_cache()). Clock control (stpclk and throttle_run, one
      quadword) is a miss too: the loop stops the processor or stalls it
      after each block while it is on, and a P_LVL2/P_LVL3 read by INS does
      not end its block. The seven event flags are read as three quadwords
      and dr_armed alone, so halted, next to it, is not read; dr_armed goes
      first, as a 32-bit OR clears R9's top half*/
    rx_rm(block, 0, 0, 0x0fb7, REG_R9, REG_RBP, rx_state(&cpu_state.abrt)); /*abrt and smi_line*/
    lx_abs(block, 0, 0, 0x0b, REG_R9, &cpu_dr_armed);
    lx_abs(block, 0, 1, 0x0b, REG_R9, &x86_was_reset);         /*and cpu_flush_pending*/
    lx_abs(block, 0, 1, 0x0b, REG_R9, &cpu_init);              /*and new_ne*/
    lx_abs(block, 0, 1, 0x0b, REG_R9, &cpu_force_interpreter); /*and cpu_override_dynarec*/
    lx_abs(block, 0, 1, 0x0b, REG_R9, &cpu_stpclk);            /*and throttle_run*/
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);

    /*NMI_TAKEABLE(): nmi here, the rest out of line*/
    lx_abs(block, 0, 0, 0x8b, REG_R9, &nmi);
    rx_rr(block, 0, 0, 0x85, REG_R9, REG_R9);
    nmi_set  = rx_jcc(block, RX_CC_NZ);
    nmi_done = rx_here();

    /*Trap flag, and an interrupt the loop would take. The loop looks for
      one only while irq (0 or 1) is set, so with IF set that is a miss;
      with IF clear it takes none*/
    rx_rm(block, 0, 0, 0x0fb7, REG_R9, REG_RBP, rx_state(&cpu_state.flags));
    rx_test_ri(block, REG_R9, T_FLAG);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_test_ri(block, REG_R9, I_FLAG);
    irq_ok = rx_jcc(block, RX_CC_Z);
    lx_abs(block, 0, 0, 0x0fb6, REG_R9, &cpu_events.irq);
    rx_rr(block, 0, 0, 0x85, REG_R9, REG_R9);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    irq_done = rx_here();
    rx_patch(irq_ok, irq_done);

    /*Check the status bits and FPU classes.*/
    lx_abs(block, 0, 0, 0x0fb7, REG_R9, &cpu_cur_status);
    rx_rm(block, 0, 0, 0x0fb7, REG_R12, REG_RBP, rx_state(&cpu_state.npxc));
    rx_rr(block, 0, 0, 0x89, REG_R12, REG_R13); /*MOV R13D, R12D*/
    rx_alu_ri(block, 0, 4, REG_R12, 0x300);
    rx_alu_ri(block, 0, 0, REG_R12, 0x300);     /*bit 10 set for any precision but 24-bit*/
    rx_alu_ri(block, 0, 4, REG_R12, 0x400);
    rx_alu_ri(block, 0, 4, REG_R13, 0xc00);
    rx_alu_ri(block, 0, 0, REG_R13, 0xc00);     /*bit 12 set for any rounding but nearest*/
    rx_alu_ri(block, 0, 4, REG_R13, 0x1000);
    rx_rr(block, 0, 0, 0x09, REG_R13, REG_R12); /*OR R12D, R13D*/
    rx_shift_ri(block, 4, REG_R12, 16);
    rx_rr(block, 0, 0, 0x09, REG_R12, REG_R9);                         /*OR R9D, R12D*/
    rx_rm(block, 0, 0, 0x33, REG_R9, REG_RBX, LINK_SLOT(status)); /*XOR R9D, status | npxc << 16*/
    rx_test_ri(block, REG_R9, ~(uint32_t) (CPU_STATUS_FPU_PC24 | CPU_STATUS_FPU_RC_NZ));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);

    /*The TSC. If it moved, update_tsc() ran inside the block and the C loop
      does the rest of that arithmetic. R10 = new tsc, R14D = cycles*/
    lx_abs(block, 0, 1, 0x8b, REG_R10, &tsc);
    lx_abs(block, 0, 1, 0x3b, REG_R10, &tsc_old);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_rm(block, 0, 0, 0x8b, REG_R14, REG_RBP, rx_state(&cpu_state._cycles));
    lx_abs(block, 0, 0, 0x8b, REG_R9, &cycles_old);
    rx_rr(block, 0, 0, 0x29, REG_R14, REG_R9); /*SUB R9D, R14D*/
    rx_rr(block, 0, 0, 0x85, REG_R9, REG_R9);
    miss[nr_miss++] = rx_jcc(block, LX_CC_LE);
    rx_rr(block, 0, 1, 0x01, REG_R9, REG_R10); /*ADD R10, R9: R9 is positive and zero-extended*/
    /*No timer due at the new TSC*/
    lx_abs(block, 0, 1, 0x8b, REG_R9, &timer_target);
    rx_rr(block, 0, 1, 0x29, REG_R10, REG_R9); /*SUB R9, R10*/
    rx_rr(block, 0, 1, 0x85, REG_R9, REG_R9);
    miss[nr_miss++] = rx_jcc(block, LX_CC_LE);
    /*Slice not used up*/
    rx_rr(block, 0, 0, 0x85, REG_R14, REG_R14);
    miss[nr_miss++] = rx_jcc(block, LX_CC_LE);

    /*Paging and cache-disable bits as when the slot was filled. R9D = them
      from here on, R12D = phys_page*/
    rx_rm(block, 0, 0, 0x8b, REG_R9, REG_RBP, rx_state(&cpu_state.CR0.l));
    rx_alu_ri(block, 0, 4, REG_R9, 0xc0000000);
    rx_rm(block, 0, 0, 0x3b, REG_R9, REG_RBX, LINK_SLOT(cr0_bits));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_rm(block, 0, 0, 0x8b, REG_R12, REG_RBX, LINK_SLOT(phys_page));

    /*get_phys(cs + pc) gives phys_page. R13D = nonzero if get_phys() would
      miss its cache*/
    lx_abs(block, 0, 0, 0x8b, REG_R13, &get_phys_virt);
    rx_rr(block, 0, 0, 0x31, REG_RSI, REG_R13); /*XOR R13D, ESI*/
    rx_alu_ri(block, 0, 4, REG_R13, 0xfffff000);
    uncached = rx_jcc(block, RX_CC_NZ);
    lx_abs(block, 0, 0, 0x3b, REG_R12, &get_phys_phys);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    xlat_done = rx_here();
    /*Check that the page still has code memory*/
    lx_abs(block, 0, 0, 0x8b, REG_RDX, &mem_exec_epoch);
    rx_rm(block, 0, 0, 0x3b, REG_RDX, REG_RBX, LINK_SLOT(exec_epoch));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);

    /*Check the target's dirty and page masks*/
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RBX, LINK_SLOT(dirty_mask));
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RDX, 0);
    rx_rm(block, 0, 1, 0x85, REG_RDX, REG_RBX, LINK_SLOT(page_mask));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    /*Check the chunks' dirty words of a target with an entry check*/
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RBX, LINK_SLOT(chk_dirty));
    rx_rr(block, 0, 1, 0x85, REG_RDX, REG_RDX);
    chk_none = rx_jcc(block, RX_CC_Z);
    rx_rm(block, 0, 1, 0x8b, REG_RCX, REG_RBX, LINK_SLOT(page_mask));
    rx_rm(block, 0, 1, 0x23, REG_RCX, REG_RDX, 0); /*AND RCX, word 0*/
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_rm(block, 0, 1, 0x8b, REG_RCX, REG_RDI, LINK_BLOCK(page_mask2));
    rx_rm(block, 0, 1, 0x23, REG_RCX, REG_RDX, 8); /*AND RCX, word 1*/
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_patch(chk_none, rx_here());
    rx_rm(block, 0, 0, 0x0fb6, REG_RCX, REG_RBX, LINK_SLOT(top_mask));
    rx_rm(block, 0, 0, 0x23, REG_RCX, REG_RBP, rx_state(&cpu_state.TOP));
    rx_rm(block, 0, 0, 0x0fb6, REG_RDX, REG_RBX, LINK_SLOT(top));
    rx_rr(block, 0, 0, 0x39, REG_RDX, REG_RCX); /*CMP ECX, EDX*/
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_rm(block, 0, 0, 0x0fb6, REG_RCX, REG_RBX, LINK_SLOT(two_page));
    rx_rr(block, 0, 0, 0x85, REG_RCX, REG_RCX);
    two_page      = rx_jcc(block, RX_CC_NZ);
    two_page_done = rx_here();

    /*Every check passed: the C loop's stores, then the next block*/
    lx_abs(block, 0, 1, 0x89, REG_R10, &tsc);
    lx_abs(block, 0, 1, 0x89, REG_R10, &tsc_old);
    lx_abs(block, 0, 0, 0x89, REG_R14, &cycles_old);
    rx_rm(block, 0, 0, 0x0fb7, REG_RCX, REG_RBP, rx_state(&cpu_state.seg_cs.seg));
    lx_abs(block, 1, 0, 0x89, REG_RCX, &oldcs);
    rx_rm(block, 0, 0, 0x0fb6, REG_RCX, REG_RBP, rx_state(&cpu_state.seg_cs.access));
    rx_shift_ri(block, 5, REG_RCX, 5);
    rx_alu_ri(block, 0, 4, REG_RCX, 3);
    lx_abs(block, 0, 0, 0x89, REG_RCX, &oldcpl);
    /*get_phys() only writes its cache when it misses*/
    rx_rr(block, 0, 0, 0x85, REG_R13, REG_R13);
    cached = rx_jcc(block, RX_CC_Z);
    lx_abs(block, 0, 0, 0x89, REG_RSI, &get_phys_virt);
    lx_abs(block, 0, 0, 0x89, REG_R12, &get_phys_phys);
    rx_patch(cached, rx_here());
    rx_rr(block, 0, 0, 0x31, REG_RCX, REG_RCX);
    lx_abs(block, 0, 0, 0x89, REG_RCX, &cpu_halted);
    lx_abs(block, 0, 0, 0x89, REG_RCX, &cpu_fetch_device);
    /*Record that the target's page is checked*/
    lx_abs(block, 0, 0, 0x8b, REG_R9, &mem_map_gen);
    lx_abs(block, 0, 0, 0x89, REG_R9, &codegen_link_map_seen);
    lx_abs(block, 0, 0, 0x8b, REG_RDX, &codegen_link_epoch);
    /*Mark the target used*/
    rx_rm(block, 0, 0, 0x3b, REG_RDX, REG_RBX, LINK_SLOT(epoch));
    used_set = rx_jcc(block, RX_CC_NZ);
    rx_rr(block, 0, 0, 0xff, 0, REG_RCX);                         /*INC ECX: ECX was 0*/
    rx_rm(block, 0, 0, 0x88, REG_RCX, REG_RDI, LINK_BLOCK(used)); /*MOV block->used, CL*/
    lx_count(block, DYN_ST_LX_HIT);
    lx_count_why(block);
    rx_bytes(block, jmp_r15, 3);

    /*Miss: the block's own epilogue, RAX still the slots*/
    miss_dest = rx_here();
    ss_unwind_emit(block);
#        ifdef _WIN64
    host_x86_MOVDQU_XREG_BASE_OFFSET(block, REG_XMM6, REG_RSP, CODEGEN_XMM6_SAVE);
    host_x86_MOVDQU_XREG_BASE_OFFSET(block, REG_XMM7, REG_RSP, CODEGEN_XMM7_SAVE);
    host_x86_ADD64_REG_IMM(block, REG_RSP, CODEGEN_WIN64_FRAME);
#        else
    host_x86_ADD64_REG_IMM(block, REG_RSP, 0x48);
#        endif
    host_x86_POP(block, REG_R15);
    host_x86_POP(block, REG_R14);
    host_x86_POP(block, REG_R13);
    host_x86_POP(block, REG_R12);
#        ifdef _WIN64
    host_x86_POP(block, REG_RDI);
    host_x86_POP(block, REG_RSI);
#        endif
    host_x86_POP(block, REG_RBP);
    host_x86_POP(block, REG_RBX);
    host_x86_RET(block);

    /*nmi set: miss if nmi_mask, or bit 1 (an NMI from the local APIC, not
      gated by port 70h), and nmi_enable too. R9 = nmi*/
    rx_patch(nmi_set, rx_here());
    rx_alu_ri(block, 0, 4, REG_R9, 2);
    lx_abs(block, 0, 0, 0x0b, REG_R9, &nmi_mask);
    nmi_ok = rx_jcc(block, RX_CC_Z);
    rx_patch(nmi_ok, nmi_done);
    lx_abs(block, 0, 0, 0x8b, REG_R9, &nmi_enable);
    rx_rr(block, 0, 0, 0x85, REG_R9, REG_R9);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_patch(rx_jmp(block), nmi_done);

    /*Epoch stale: the target's link_gen. RDI = the target block*/
    rx_patch(gen_check, rx_here());
    rx_rm(block, 0, 0, 0x8b, REG_R9, REG_RDI, LINK_BLOCK(link_gen));
    rx_rm(block, 0, 0, 0x3b, REG_R9, REG_RBX, LINK_SLOT(gen));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_patch(rx_jmp(block), gen_done);

    /*Epoch stale: update used, runs_left and the slot's epoch. RDI = the target block, EDX = codegen_link_epoch,
      ECX = 0*/
    rx_patch(used_set, rx_here());
    rx_rr(block, 0, 0, 0xff, 0, REG_RCX);                       /*INC ECX*/
    rx_rm(block, 0, 0, 0x88, REG_RCX, REG_RDI, LINK_BLOCK(used)); /*MOV block->used, CL*/
    rx_rm(block, 0, 0, 0xd0, 5, REG_RDI, LINK_BLOCK(runs_left)); /*SHR byte, 1*/
    run_left = rx_jcc(block, RX_CC_NZ);                         /*ZF from the shift: runs_left now 0*/
    rx_rm(block, 0, 0, 0x89, REG_RDX, REG_RBX, LINK_SLOT(epoch));
    rx_patch(run_left, rx_here());
    lx_count(block, DYN_ST_LX_HIT);
    lx_count_why(block);
    rx_bytes(block, jmp_r15, 3);

    /*get_phys() cache miss: it would store the full address in
      get_phys_virt, and translate through readlookup2[] with paging on or
      through rammask with paging off*/
    rx_patch(uncached, rx_here());
    rx_rr(block, 0, 0, 0x85, REG_R9, REG_R9);
    no_paging = rx_jcc(block, RX_CC_NS);
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RBX, LINK_SLOT(xlat));
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RDX, 0);
    rx_rm(block, 0, 1, 0x3b, REG_RDX, REG_RBX, LINK_SLOT(xlat_val));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_patch(rx_jmp(block), xlat_done);
    rx_patch(no_paging, rx_here());
    lx_abs(block, 0, 0, 0x8b, REG_RDX, &rammask);
    rx_rm(block, 0, 0, 0x3b, REG_RDX, REG_RBX, LINK_SLOT(rammask));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_patch(rx_jmp(block), xlat_done);

    /*Check the second page of a two-page target. ECX = the linear address, EDX = its physical address*/
    rx_patch(two_page, rx_here());
    rx_rm(block, 0, 1, 0x8b, REG_RCX, REG_RDI, LINK_BLOCK(page_mask2));
    rx_rr(block, 0, 1, 0x85, REG_RCX, REG_RCX);
    one_page = rx_jcc(block, RX_CC_Z);
    rx_patch(one_page, two_page_done);
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RDI, LINK_BLOCK(dirty_mask2));
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RDX, 0);
    rx_rr(block, 0, 1, 0x85, REG_RCX, REG_RDX);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_rm(block, 0, 0, 0x8b, REG_RCX, REG_RDI, LINK_BLOCK(pc_2));
    rx_rm(block, 0, 0, 0x0fb7, REG_RDX, REG_RDI, LINK_BLOCK(flags));
    rx_test_ri(block, REG_RDX, CODEBLOCK_BYTE_MASK);
    byte_mask = rx_jcc(block, RX_CC_Z);
    rx_rm(block, 0, 0, 0x8b, REG_RCX, REG_RDI, LINK_BLOCK(pc));
    rx_alu_ri(block, 0, 0, REG_RCX, 0x40);
    rx_patch(byte_mask, rx_here());
    rx_rr(block, 0, 0, 0x85, REG_R9, REG_R9);
    no_paging_2 = rx_jcc(block, RX_CC_NS);
    rx_rr(block, 0, 0, 0x89, REG_RCX, REG_RDX); /*MOV EDX, ECX*/
    rx_shift_ri(block, 5, REG_RDX, 12);
    rx_mov_ri64(block, REG_R11, (uint64_t) (uintptr_t) readlookup2);
    rx_bytes(block, load_xlat, 4);
    rx_alu_ri(block, 0, 7, REG_RDX, 0xffffffff);
    miss[nr_miss++] = rx_jcc(block, RX_CC_Z);
    rx_rr(block, 0, 1, 0x01, REG_RCX, REG_RDX); /*ADD RDX, RCX*/
    lx_abs(block, 0, 1, 0x2b, REG_RDX, &ram);   /*SUB RDX, ram*/
    xlat_2_done = rx_here();
    rx_rm(block, 0, 0, 0x8b, REG_R8, REG_RDI, LINK_BLOCK(phys_2));
    rx_rr(block, 0, 0, 0x31, REG_RDX, REG_R8); /*XOR R8D, EDX*/
    rx_test_ri(block, REG_R8, 0xfffff000);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_patch(rx_jmp(block), two_page_done);
    rx_patch(no_paging_2, rx_here());
    lx_abs(block, 0, 0, 0x8b, REG_RDX, &rammask);
    rx_rr(block, 0, 0, 0x21, REG_RCX, REG_RDX); /*AND EDX, ECX*/
    rx_patch(rx_jmp(block), xlat_2_done);

    /*Key mismatch, with ECX = pc and EDX = the CS base: if an entry of the
      slot's set holds the key, it becomes the set's most recently used, its
      record and the slot's trade places, and the checks go on with the slot
      as if its key had matched. Otherwise a miss, before any store.

      The slot's site is its offset / 104, which is exact, so (offset / 4)
      times the inverse of 13 is 2 * site. The records are copied as words at
      multiples of 8, so each of the routine's later loads of the slot reads
      from one store.*/
    rx_patch(key_miss[0], rx_here());
    rx_patch(key_miss[1], rx_here());
    /*R8 = pc | cs << 32, as a record holds them*/
    rx_rr(block, 0, 1, 0x89, REG_RDX, REG_R8); /*MOV R8, RDX*/
    host_x86_SHL64_IMM(block, REG_R8, 32);
    rx_rr(block, 0, 1, 0x09, REG_RCX, REG_R8); /*OR R8, RCX*/
    /*R9D = the number of the slot's set, which is not a set number unless
      it is 1 to CODEGEN_LINK_SETS - 1*/
    rx_rr(block, 0, 0, 0x89, REG_RBX, REG_R9); /*MOV R9D, EBX*/
    rx_alu_ri(block, 0, 5, REG_R9, (uint32_t) (uintptr_t) codegen_link_slots);
    rx_shift_ri(block, 5, REG_R9, 2);
    rx_mov_ri(block, REG_R10, 0xc4ec4ec5);
    rx_rr(block, 0, 0, 0x0faf, REG_R9, REG_R10); /*IMUL R9D, R10D*/
    rx_mov_ri64(block, REG_R11, (uint64_t) (uintptr_t) codegen_link_site_set);
    host_x86_MOVZX_BASE_INDEX_32_16(block, REG_R9, REG_R11, REG_R9);
    rx_rr(block, 0, 0, 0x89, REG_R9, REG_R10); /*MOV R10D, R9D*/
    rx_alu_ri(block, 0, 5, REG_R10, 1);
    rx_alu_ri(block, 0, 7, REG_R10, CODEGEN_LINK_SETS - 2);
    miss[nr_miss++] = rx_jcc(block, RX_CC_A);
    /*RDI = the set*/
    rx_mov_ri(block, REG_R10, sizeof(codegen_link_set_t));
    rx_rr(block, 0, 0, 0x0faf, REG_R9, REG_R10); /*IMUL R9D, R10D*/
    rx_mov_ri64(block, REG_RDI, (uint64_t) (uintptr_t) codegen_link_sets);
    rx_rr(block, 0, 1, 0x01, REG_R9, REG_RDI); /*ADD RDI, R9*/
    /*ECX = the entry with the key, 3 if none*/
    rx_mov_ri(block, REG_RCX, 3);
    rx_rr(block, 0, 0, 0x31, REG_R12, REG_R12); /*XOR R12D, R12D*/
    rx_mov_ri(block, REG_R13, 1);
    rx_mov_ri(block, REG_R14, 2);
    rx_rm(block, 0, 1, 0x3b, REG_R8, REG_RDI, LINK_SET_E(0) + LINK_SLOT(exit_pc));
    rx_rr(block, 0, 0, 0x0f44, REG_RCX, REG_R12); /*CMOVE ECX, R12D*/
    rx_rm(block, 0, 1, 0x3b, REG_R8, REG_RDI, LINK_SET_E(1) + LINK_SLOT(exit_pc));
    rx_rr(block, 0, 0, 0x0f44, REG_RCX, REG_R13); /*CMOVE ECX, R13D*/
    rx_rm(block, 0, 1, 0x3b, REG_R8, REG_RDI, LINK_SET_E(2) + LINK_SLOT(exit_pc));
    rx_rr(block, 0, 0, 0x0f44, REG_RCX, REG_R14); /*CMOVE ECX, R14D*/
    rx_alu_ri(block, 0, 7, REG_RCX, 3);
    miss[nr_miss++] = rx_jcc(block, RX_CC_Z);
    /*order = codegen_link_set_mtf[order][ECX]*/
    rx_rm(block, 0, 0, 0x0fb6, REG_RDX, REG_RDI, offsetof(codegen_link_set_t, order));
    rx_shift_ri(block, 4, REG_RDX, 2);
    rx_rr(block, 0, 0, 0x01, REG_RCX, REG_RDX); /*ADD EDX, ECX*/
    rx_mov_ri64(block, REG_R13, (uint64_t) (uintptr_t) codegen_link_set_mtf);
    host_x86_MOVZX_BASE_INDEX_32_8(block, REG_RDX, REG_R13, REG_RDX);
    rx_rm(block, 0, 0, 0x88, REG_RDX, REG_RDI, offsetof(codegen_link_set_t, order)); /*MOV order, DL*/
    /*R12 = the entry's record less LINK_SET_E(0)*/
    rx_mov_ri(block, REG_R12, sizeof(codegen_link_slot_t));
    rx_rr(block, 0, 0, 0x0faf, REG_R12, REG_RCX); /*IMUL R12D, ECX*/
    rx_rr(block, 0, 1, 0x01, REG_RDI, REG_R12);   /*ADD R12, RDI*/
    /*The two records trade places, five words at a time*/
    for (int k = 0; k < (int) sizeof(codegen_link_slot_t); k += 40) {
        static const int slot_regs[5]  = { REG_RAX, REG_RCX, REG_RDX, REG_RDI, REG_R8 };
        static const int entry_regs[5] = { REG_R9, REG_R10, REG_R11, REG_R13, REG_R14 };
        const int        nr            = ((int) sizeof(codegen_link_slot_t) - k) < 40 ? ((int) sizeof(codegen_link_slot_t) - k) / 8 : 5;

        for (int c = 0; c < nr; c++)
            rx_rm(block, 0, 1, 0x8b, slot_regs[c], REG_RBX, k + c * 8);
        for (int c = 0; c < nr; c++)
            rx_rm(block, 0, 1, 0x8b, entry_regs[c], REG_R12, LINK_SET_E(0) + k + c * 8);
        for (int c = 0; c < nr; c++)
            rx_rm(block, 0, 1, 0x89, entry_regs[c], REG_RBX, k + c * 8);
        for (int c = 0; c < nr; c++) {
            const int off = (int) offsetof(codegen_link_slot_t, why) - (k + c * 8);

            if ((off >= 0) && (off < 8)) {
                const uint8_t btr[5] = { (uint8_t) (0x48 | (slot_regs[c] >> 3)), 0x0f, 0xba,
                                         (uint8_t) (0xf0 | (slot_regs[c] & 7)), (uint8_t) (off * 8 + 7) };

                rx_bytes(block, btr, 5); /*BTR reg, the live bit of why*/
            }
            rx_rm(block, 0, 1, 0x89, slot_regs[c], REG_R12, LINK_SET_E(0) + k + c * 8);
        }
    }
    lx_count(block, DYN_ST_LS_SWAP);
    rx_rr(block, 0, 1, 0x89, REG_RBX, REG_RAX); /*MOV RAX, RBX*/
    rx_patch(rx_jmp(block), key_done);

    if (nr_miss > LINK_MAX_MISS)
        fatal("build_link_routine - too many miss branches\n");
    for (int c = 0; c < nr_miss; c++)
        rx_patch(miss[c], miss_dest);
}
#    endif

static void
build_exit_charged(codeblock_t *block, void **entries, int nr, void *route)
{
    for (int c = 1; c <= nr; c++) {
        codegen_alloc(block, 16);
        entries[c - 1] = &block_write_data[block_pos];
        host_x86_ADD32_ABS_IMM(block, &cpu_state._cycles, -c);
        host_x86_JMP(block, route);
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

/*Nonzero when the host has SSE4.1.*/
int codegen_backend_sse41;

static int
host_has_sse41(void)
{
#    ifdef _MSC_VER
    int r[4];

    __cpuid(r, 1);
    return (r[2] >> 19) & 1;
#    else
    return __builtin_cpu_supports("sse4.1");
#    endif
}

void
codegen_backend_init(void)
{
    codeblock_t *block;
    int          c;
    uint8_t      large_block = 0;
    uint8_t      large_hash = 0;

    codeblock      = plat_mmap(BLOCK_SIZE * sizeof(codeblock_t), 0, &large_block);
    codeblock_hash = plat_mmap(HASH_SIZE * sizeof(codeblock_t *), 0, &large_hash);

    if (large_block)
        pclog("Allocated %llu bytes of large pages for codeblock pointers\n", (unsigned long long) (BLOCK_SIZE * sizeof(codeblock_t)));
    if (large_hash)
        pclog("Allocated %llu bytes of large pages for codeblock hashes\n", (unsigned long long) (HASH_SIZE * sizeof(codeblock_t *)));

    for (c = 0; c < BLOCK_SIZE; c++)
        codeblock[c].valid = 0;

    block_current                           = 0;
    block_pos                               = 0;
    block                                   = &codeblock[block_current];
    codeblock[block_current].head_mem_block = codegen_allocator_allocate(NULL, block_current);
    codeblock[block_current].data           = codeblock_allocator_get_ptr(codeblock[block_current].head_mem_block);
    block_write_data                        = codeblock[block_current].data;
    build_loadstore_routines(&codeblock[block_current]);

    codegen_gpf_rout = routine_start(block, 0x80);
#    if _WIN64
    host_x86_XOR32_REG_REG(block, REG_ECX, REG_ECX);
    host_x86_XOR32_REG_REG(block, REG_EDX, REG_EDX);
#    else
    host_x86_XOR32_REG_REG(block, REG_EDI, REG_EDI);
    host_x86_XOR32_REG_REG(block, REG_ESI, REG_ESI);
#    endif
    host_x86_CALL(block, (void *) x86gpf);
    codegen_exit_rout = &block_write_data[block_pos];
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    /*No slots: a block leaving from here is never linked*/
    host_x86_XOR32_REG_REG(block, REG_EAX, REG_EAX);
    ss_unwind_emit(block);
#    endif
#ifdef _WIN64
    /* XMM6 and XMM7 hold guest FPU/MMX values in blocks, and the Windows
       x64 ABI makes them the caller's: put back what the caller had. */
    host_x86_MOVDQU_XREG_BASE_OFFSET(block, REG_XMM6, REG_RSP, CODEGEN_XMM6_SAVE);
    host_x86_MOVDQU_XREG_BASE_OFFSET(block, REG_XMM7, REG_RSP, CODEGEN_XMM7_SAVE);
    host_x86_ADD64_REG_IMM(block, REG_RSP, CODEGEN_WIN64_FRAME);
#else
    host_x86_ADD64_REG_IMM(block, REG_RSP, 0x48);
#endif
    host_x86_POP(block, REG_R15);
    host_x86_POP(block, REG_R14);
    host_x86_POP(block, REG_R13);
    host_x86_POP(block, REG_R12);
#ifdef _WIN64
    host_x86_POP(block, REG_RDI);
    host_x86_POP(block, REG_RSI);
#endif
    host_x86_POP(block, REG_RBP);
    host_x86_POP(block, REG_RBX);
    host_x86_RET(block);

    /*#SS(0): an operand through SS outside its limit (CHECK_SEG_LIMITS)*/
    codegen_ss_rout = routine_start(block, 0x80);
#    if _WIN64
    host_x86_XOR32_REG_REG(block, REG_ECX, REG_ECX);
    host_x86_XOR32_REG_REG(block, REG_EDX, REG_EDX);
#    else
    host_x86_XOR32_REG_REG(block, REG_EDI, REG_EDI);
    host_x86_XOR32_REG_REG(block, REG_ESI, REG_ESI);
#    endif
    host_x86_CALL(block, (void *) x86ss);
    host_x86_JMP(block, codegen_exit_rout);

    build_exit_charged(block, codegen_exit_charged, EXIT_CHARGED_EXIT, codegen_exit_rout);
    build_exit_charged(block, codegen_gpf_charged, EXIT_CHARGED_GPF, codegen_gpf_rout);
    build_exit_charged(block, codegen_ss_charged, EXIT_CHARGED_SS, codegen_ss_rout);

    for (int is_stos = 0; is_stos < 2; is_stos++) {
        for (int shift = 0; shift < 3; shift++) {
            for (int a32 = 0; a32 < 2; a32++) {
                codegen_rep_rout[is_stos][shift][a32] = routine_start(block, 0x80);
                build_rep_routine(block, is_stos, shift, a32, codegen_rep_run[is_stos][shift][a32]);
            }
        }
    }

    {
        x86seg *load_seg[5] = { &cpu_state.seg_ds, &cpu_state.seg_es, &cpu_state.seg_fs, &cpu_state.seg_gs, &cpu_state.seg_ss };

        for (int c = 0; c < 5; c++) {
            codegen_load_seg_rout[c] = routine_start(block, 0x200);
            build_load_seg_routine(block, load_seg[c]);
        }
    }

    for (int is32 = 0; is32 < 2; is32++) {
        for (int stack_32 = 0; stack_32 < 2; stack_32++) {
            codegen_retf_rout[is32][stack_32] = routine_start(block, 0x400);
            build_retf_routine(block, is32, stack_32);
            codegen_call_far_rout[is32][stack_32] = routine_start(block, 0x400);
            build_call_far_routine(block, is32, stack_32);
        }
    }

#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    build_link_routine(block);
    build_link_tail(block);
    build_link_tail2(block);
    build_link_table_areas(block);
#    endif
    codegen_stubs_end = &block_write_data[block_pos];

    block_write_data = NULL;

    asm(
        "stmxcsr %0\n"
        : "=m"(cpu_state.old_fp_control));
    cpu_state.trunc_fp_control = cpu_state.old_fp_control | 0x6000;
    codegen_backend_sse41      = host_has_sse41();
}

#    ifdef USE_DYNAREC_STATS
/* Lists the shared routines for the JIT map. */
int
codegen_backend_stubs(const void **addr, const char **name, int max, const void **end)
{
    static char names[64][24];
    static const char *const fixed[] = { "mem_load_byte", "mem_load_word", "mem_load_long", "mem_load_word_ea",
                                         "mem_load_long_ea", "mem_load_quad", "mem_load_single", "mem_load_double",
                                         "mem_store_byte", "mem_store_word", "mem_store_long", "mem_store_byte_tracked",
                                         "mem_store_word_tracked", "mem_store_long_tracked", "mem_store_quad",
                                         "mem_store_single", "mem_store_double", "gpf", "ss", "exit", "link" };
    const void *ptr[21];
    int         n = 0;
    int         i;
    int         a;
    int         b;
    int         c;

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
    ptr[11] = codegen_mem_store_byte_tracked;
    ptr[12] = codegen_mem_store_word_tracked;
    ptr[13] = codegen_mem_store_long_tracked;
    ptr[14] = codegen_mem_store_quad;
    ptr[15] = codegen_mem_store_single;
    ptr[16] = codegen_mem_store_double;
    ptr[17] = codegen_gpf_rout;
    ptr[18] = codegen_ss_rout;
    ptr[19] = codegen_exit_rout;
    ptr[20] = codegen_link_rout;
    for (i = 0; i < 21 && n < max; i++) {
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
                    addr[n]   = codegen_rep_rout[a][b][c];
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
                addr[n]   = codegen_retf_rout[a][b];
                name[n] = names[n];
                n++;
            }
            if (n < max && n < 64 && codegen_call_far_rout[a][b]) {
                snprintf(names[n], sizeof(names[n]), "call_far_%d_%d", a, b);
                addr[n]   = codegen_call_far_rout[a][b];
                name[n] = names[n];
                n++;
            }
        }
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    if (n < max && codegen_link_tail) {
        addr[n]   = codegen_link_tail;
        name[n++] = "link_tail";
    }
    if (n < max && codegen_link_tail2) {
        addr[n]   = codegen_link_tail2;
        name[n++] = "link_tail2";
    }
    if (n < max && link_table_areas) {
        addr[n]   = link_table_areas;
        name[n++] = "link_table_areas";
    }
#    endif
    *end = codegen_stubs_end;
    return n;
}
#    endif

void
codegen_set_rounding_mode(int mode)
{
    cpu_state.new_fp_control = (cpu_state.old_fp_control & ~0x6000) | (mode << 13);
}

#    ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
/*The checked block's bytes against memory, through the mapping in _mem_exec[]
  now, which must still be the one it was compiled under: the immediates are
  read from that. Its dirty bits first: written since, it goes to the C loop
  as the link routine sends a block marked by writes and dirty. A difference
  leaves before the first instruction, through the plain exit, with nothing
  done: the C loop then handles it (codegen_block_check()). Ahead of anything
  with state, so it is the same from the link entry, where every register but
  RBP is free as it is on the dispatcher's. R8 = the bytes, R9 = the words to
  compare with*/
static void
entry_check_emit(codeblock_t *block)
{
    const codegen_entry_check_t *c = &codegen_entry_check;

    rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) c->dirty);
    rx_mov_ri64(block, REG_RAX, c->dirty_bits[0]);
    rx_rm(block, 0, 1, 0x23, REG_RAX, REG_R9, 0); /*AND RAX, dirty[0]*/
    if (c->dirty_bits[1]) {
        rx_mov_ri64(block, REG_R8, c->dirty_bits[1]);
        rx_rm(block, 0, 1, 0x23, REG_R8, REG_R9, 8); /*AND R8, dirty[1]*/
        rx_rr(block, 0, 1, 0x09, REG_R8, REG_RAX);   /*OR RAX, R8*/
    }
    rx_patch(rx_jcc(block, RX_CC_NZ), codegen_exit_rout);
    lx_abs(block, 0, 1, 0x8b, REG_R8, c->exec_slot);
    rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) c->exec);
    rx_rr(block, 0, 1, 0x39, REG_R9, REG_R8); /*CMP R8, R9*/
    rx_patch(rx_jcc(block, RX_CC_NZ), codegen_exit_rout);
    rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) c->chk);
    for (int n = 0; n < c->nr; n++) {
        rx_rm(block, 0, 1, 0x8b, REG_RAX, REG_R8, (int32_t) (c->offset + c->word[n] * 8));
        rx_rm(block, 0, 1, 0x33, REG_RAX, REG_R9, n * 16);     /*XOR RAX, the bytes*/
        rx_rm(block, 0, 1, 0x85, REG_RAX, REG_R9, n * 16 + 8); /*TEST RAX, the mask*/
        rx_patch(rx_jcc(block, RX_CC_NZ), codegen_exit_rout);
    }
}
#    endif


void
codegen_backend_prologue(codeblock_t *block)
{
    block_pos = BLOCK_START; /*Entry code*/
    codegen_mem_slow_reset();
    host_x86_PUSH(block, REG_RBX);
    host_x86_PUSH(block, REG_RBP);
#ifdef _WIN64
    host_x86_PUSH(block, REG_RSI);
    host_x86_PUSH(block, REG_RDI);
#endif
    host_x86_PUSH(block, REG_R12);
    host_x86_PUSH(block, REG_R13);
    host_x86_PUSH(block, REG_R14);
    host_x86_PUSH(block, REG_R15);
#ifdef _WIN64
    host_x86_SUB64_REG_IMM(block, REG_RSP, CODEGEN_WIN64_FRAME);
    host_x86_MOVDQU_BASE_OFFSET_XREG(block, REG_RSP, CODEGEN_XMM6_SAVE, REG_XMM6);
    host_x86_MOVDQU_BASE_OFFSET_XREG(block, REG_RSP, CODEGEN_XMM7_SAVE, REG_XMM7);
#else
    host_x86_SUB64_REG_IMM(block, REG_RSP, 0x48);
#endif
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    if (block_pos != BLOCK_START + CODEGEN_LINK_ENTRY_OFFSET)
        fatal("codegen_backend_prologue - link entry at %i\n", block_pos);
    link_site     = 0;
    link_areas_nr = 0;
    codegen_link_sites_forget(get_block_nr(block));
#    endif
    host_x86_MOV64_REG_IMM(block, REG_RBP, ((uintptr_t) &cpu_state) + 128);
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
#        ifdef USE_DYNAREC_STATS
    /*DYNAREC_STATS=1: inline block run counters.*/
    if (dyn_stats_runtime) {
        const int32_t ins = (int32_t) block->ins;

        codegen_alloc(block, 64);
        lx_abs(block, 0, 1, 0xff, 0, &dyn_stats[DYN_ST_BLOCK_RUNS]); /*INC qword*/
        lx_abs(block, 0, 1, 0x81, 0, &dyn_stats[DYN_ST_BLOCK_INS]);  /*ADD qword, imm32*/
        rx_bytes(block, (const uint8_t *) &ins, 4);
        lx_abs(block, 0, 1, 0xff, 0, &dyn_stats[DYN_ST_END_JMP + block->end_kind]); /*INC qword*/
    }
#        endif
    /*The slot of the block's end, which the link routine reads first when
      the block is done: start loading each of its lines now, as the slots
      are seldom in cache*/
    if (codegen_block_link) {
        uintptr_t slot = (uintptr_t) &codegen_link_slots[get_block_nr(block)][0];

        for (uintptr_t line = slot & ~(uintptr_t) 63; line < slot + sizeof(codegen_link_slot_t); line += 64)
            lx_abs(block, 0, 0, 0x0f18, 1, (void *) line); /*PREFETCHT0*/
    }
#    endif
#    ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
    if (codegen_entry_check.nr)
        entry_check_emit(block);
#    endif
    if (block->flags & CODEBLOCK_HAS_FPU) {
        host_x86_MOV32_REG_ABS(block, REG_EAX, &cpu_state.TOP);
        host_x86_SUB32_REG_IMM(block, REG_EAX, block->TOP);
        host_x86_MOV32_BASE_OFFSET_REG(block, REG_RSP, IREG_TOP_diff_stack_offset, REG_EAX);
    }
    if (block->flags & CODEBLOCK_NO_IMMEDIATES)
        host_x86_MOV64_REG_IMM(block, REG_R12, ((uintptr_t) ram) + 2147483648ULL);
}

#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
/*Picks the site of the block's next exit: own slot, spill slot, else a shared slot.*/
static int
link_exit_site(codeblock_t *block, int *own)
{
    const int n     = link_site++;
    int       site  = get_block_nr(block) * CODEGEN_LINK_SLOTS + n % CODEGEN_LINK_SLOTS;
    int       spill = -1;

    if ((n >= CODEGEN_LINK_SLOTS) && (link_areas_nr < LINK_AREAS_MAX))
        spill = link_spill_take(get_block_nr(block));
    if (spill >= 0)
        site = CODEGEN_LINK_SPILL_SITE + spill;
    *own = (n < CODEGEN_LINK_SLOTS) || (spill >= 0);
    return site;
}

static void
link_exit_emit(codeblock_t *block, int site, int own)
{
    codegen_link_slot_t *slot = &codegen_link_slots[0][0] + site;

    host_x86_MOV64_REG_ADDR(block, REG_RAX, slot);
    host_x86_JMP(block, codegen_link_rout);
    /*A shared slot has no one JMP to send to a link area*/
    if (own) {
        codegen_link_site_jmp[site]          = &block_write_data[block_pos - 5];
        link_site_ret[site]                  = link_exit_ret;
        link_areas_pending[link_areas_nr++] = site;
    } else
        codegen_link_site_jmp[site] = NULL;
}

void
codegen_link_exit(codeblock_t *block)
{
    int       own;
    const int site = link_exit_site(block, &own);

    link_exit_emit(block, site, own);
}
#    endif

#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
/*Leaves a block ending on a return or indirect transfer through the table slot of its pc.*/
static void
codegen_link_exit_table(codeblock_t *block)
{
    host_x86_MOV32_REG_ABS(block, REG_EAX, &cpu_state.pc);
    rx_rr(block, 0, 0, 0x89, REG_RAX, REG_RCX); /*MOV ECX, EAX*/
    rx_shift_ri(block, 5, REG_RCX, 14);
    rx_rr(block, 0, 0, 0x31, REG_RCX, REG_RAX); /*XOR EAX, ECX*/
    static const uint8_t load_jmp[4] = { 0x48, 0x8b, 0x14, 0xc1 }; /*MOV RDX, [RCX + RAX*8]*/
    static const uint8_t jmp_rdx[2]  = { 0xff, 0xe2 };             /*JMP RDX*/

    rx_alu_ri(block, 0, 4, REG_RAX, CODEGEN_LINK_TABLE - 1);
    rx_mov_ri64(block, REG_RCX, (uint64_t) (uintptr_t) link_table_jmp);
    rx_bytes(block, load_jmp, 4);
    rx_mov_ri(block, REG_RCX, sizeof(codegen_link_slot_t));
    rx_rr(block, 0, 0, 0x0faf, REG_RAX, REG_RCX); /*IMUL EAX, ECX*/
    rx_mov_ri64(block, REG_RCX, (uint64_t) (uintptr_t) &codegen_link_slots[BLOCK_SIZE][0]);
    rx_rr(block, 0, 1, 0x01, REG_RCX, REG_RAX); /*ADD RAX, RCX*/
    rx_bytes(block, jmp_rdx, 2);
}

/*Leaves a block ending on an indirect transfer: own slot while its pc matches, else the table exit.*/
static void
codegen_link_exit_ind(codeblock_t *block)
{
    int       own;
    const int site = link_exit_site(block, &own);

    if (own) {
        codegen_link_slot_t *slot = &codegen_link_slots[0][0] + site;
        int32_t             *hit;
        int32_t             *miss;

        host_x86_MOV32_REG_ABS(block, REG_EAX, &cpu_state.pc);
        rx_mov_ri64(block, REG_RCX, (uint64_t) (uintptr_t) slot);
        rx_rm(block, 0, 0, 0x3b, REG_RAX, REG_RCX, (int32_t) offsetof(codegen_link_slot_t, exit_pc)); /*CMP EAX, exit_pc*/
        hit = rx_jcc(block, RX_CC_Z);
        rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RCX, (int32_t) offsetof(codegen_link_slot_t, entry));  /*MOV RDX, entry*/
        rx_rr(block, 0, 1, 0x85, REG_RDX, REG_RDX);                                                   /*TEST RDX, RDX*/
        miss = rx_jcc(block, RX_CC_NZ);
        rx_patch(hit, rx_here());
        link_exit_emit(block, site, own);
        rx_patch(miss, rx_here());
    }
    codegen_link_exit_table(block);
}
#    endif

void
codegen_backend_epilogue(codeblock_t *block)
{
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    if (codegen_block_link) {
        int c;

        /*Push frames for the inlined CALLs not yet returned from, outermost first*/
        for (c = 0; c < codegen_inline_nr; c++)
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
        codegen_mem_slow_emit(block);
        codegen_lazy_stubs_emit(block);
        link_areas_emit(block);
        return;
    }
#    endif
#ifdef _WIN64
    /* XMM6 and XMM7 hold guest FPU/MMX values in blocks, and the Windows
       x64 ABI makes them the caller's: put back what the caller had. */
    host_x86_MOVDQU_XREG_BASE_OFFSET(block, REG_XMM6, REG_RSP, CODEGEN_XMM6_SAVE);
    host_x86_MOVDQU_XREG_BASE_OFFSET(block, REG_XMM7, REG_RSP, CODEGEN_XMM7_SAVE);
    host_x86_ADD64_REG_IMM(block, REG_RSP, CODEGEN_WIN64_FRAME);
#else
    host_x86_ADD64_REG_IMM(block, REG_RSP, 0x48);
#endif
    host_x86_POP(block, REG_R15);
    host_x86_POP(block, REG_R14);
    host_x86_POP(block, REG_R13);
    host_x86_POP(block, REG_R12);
#ifdef _WIN64
    host_x86_POP(block, REG_RDI);
    host_x86_POP(block, REG_RSI);
#endif
    host_x86_POP(block, REG_RBP);
    host_x86_POP(block, REG_RBX);
    host_x86_RET(block);
    codegen_mem_slow_emit(block);
    codegen_lazy_stubs_emit(block);
}
#endif
