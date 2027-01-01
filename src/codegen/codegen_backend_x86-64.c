#if defined __amd64__ || defined _M_X64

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
#    include "codegen_backend_x86-64_defs.h"
#    include "codegen_backend_x86-64_ops.h"
#    include "codegen_backend_x86-64_ops_helpers.h"
#    include "codegen_backend_x86-64_ops_sse.h"
#    include "codegen_ir.h"
#    include "codegen_link.h"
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
void *codegen_round_rc_rout;
/*cpu_state.round_rc_mask for each RC: only toward zero cuts a double's bits
  below a single's 24*/
const uint64_t codegen_round_rc_masks[4] = { ~UINT64_C(0), ~UINT64_C(0), ~UINT64_C(0), ~UINT64_C(0x1fffffff) };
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
codegen_link_slot_t codegen_link_slots[BLOCK_SIZE][CODEGEN_LINK_SLOTS];

/*[1] is the short way (build_link_routine())*/
static void *codegen_link_rout[2];
/*What an exit calls (build_link_direct_routine())*/
static void *codegen_link_direct_rout[CODEGEN_LINK_KINDS];
/*Exits emitted so far for the block being compiled; each gets its own slot*/
static int link_site;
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

/*An aligned byte, word or dword store to the VGA window while vga_window
  holds it: what the card's handler does, without a call. Anything else takes
  the jump returned, to the C path, with EDI and ECX unchanged.
  In - EDI = address, ECX = data
  Corrupts RSI, R8-R11, and RCX and RDI once the data is stored*/
static uint32_t *
build_store_vga(codeblock_t *block, int size)
{
    uint32_t *to_c;
    uint32_t *apart = NULL;

    /*RSI = place in vram, R10 = spread*/
    host_x86_MOV64_REG_IMM(block, REG_R9, (uint64_t) (uintptr_t) &vga_window);
    host_x86_MOV32_REG_REG(block, REG_ESI, REG_EDI);
    host_x86_SUB32_REG_IMM(block, REG_ESI, 0xa0000);
    host_x86_MOV32_REG_BASE_OFFSET(block, REG_R8, REG_R9, offsetof(vga_window_t, len));
    host_x86_CMP32_REG_REG(block, REG_ESI, REG_R8);
    to_c = host_x86_JNB_long(block);
    host_x86_MOV32_REG_BASE_OFFSET(block, REG_R10, REG_R9, offsetof(vga_window_t, spread));
    host_x86_MOV32_REG_REG(block, REG_R8, REG_ESI);
    host_x86_AND32_REG_REG(block, REG_R8, REG_R10);
    host_x86_ADD32_REG_REG(block, REG_ESI, REG_R8);
    host_x86_ADD32_REG_REG(block, REG_R8, REG_R8);
    host_x86_ADD32_REG_REG(block, REG_ESI, REG_R8);

    host_x86_MOV32_REG_BASE_OFFSET(block, REG_R8, REG_R9, offsetof(vga_window_t, charge) + ((size >> 1) * sizeof(int32_t)));
    host_x86_SUB32_ABS_REG(block, &cpu_state._cycles, REG_R8);
    host_x86_MOV8_ABS_IMM(block, &high_page, 0);

    host_x86_MOV64_REG_BASE_OFFSET(block, REG_R11, REG_R9, offsetof(vga_window_t, changed));
    host_x86_MOV32_REG_BASE_OFFSET(block, REG_R8, REG_R9, offsetof(vga_window_t, frames));
    host_x86_MOV32_REG_REG(block, REG_EDI, REG_ESI);
    host_x86_SHR32_IMM(block, REG_EDI, 12);
    host_x86_MOV8_BASE_INDEX_REG(block, REG_R11, REG_RDI, REG_R8);

    host_x86_MOV64_REG_BASE_OFFSET(block, REG_R9, REG_R9, offsetof(vga_window_t, vram));
    if (size != 1) {
        host_x86_TEST32_REG_IMM(block, REG_R10, 1);
        apart = host_x86_JNZ_long(block);
    }
    if (size == 1)
        host_x86_MOV8_BASE_INDEX_REG(block, REG_R9, REG_RSI, REG_ECX);
    else if (size == 2)
        host_x86_MOV16_BASE_INDEX_REG(block, REG_R9, REG_RSI, REG_ECX);
    else
        host_x86_MOV32_BASE_INDEX_REG(block, REG_R9, REG_RSI, REG_ECX);
    host_x86_XOR32_REG_REG(block, REG_ESI, REG_ESI);
    host_x86_RET(block);

    if (apart) {
        jump_long_here(apart);
        for (int c = 0; c < size; c++) {
            host_x86_MOV8_BASE_INDEX_REG(block, REG_R9, REG_RSI, REG_ECX);
            host_x86_SHR32_IMM(block, REG_ECX, 8);
            host_x86_ADD32_REG_IMM(block, REG_ESI, 4);
        }
        host_x86_XOR32_REG_REG(block, REG_ESI, REG_ESI);
        host_x86_RET(block);
    }

    return to_c;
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
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    uint32_t *new_dirty;
    uint32_t *same_epoch;
#    endif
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
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    /*A wrap of the link epoch is left to C*/
    host_x86_MOV32_REG_ABS(block, REG_R11, &cpu_state.link_epoch);
    host_x86_CMP32_REG_IMM(block, REG_R11, 0xffffffff);
    to_c[nr_to_c++] = host_x86_JZ_long(block);
#    endif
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

    /*R11 = byte_mask*/
    host_x86_MOV32_REG_REG(block, REG_ECX, REG_EDI);
    host_x86_AND32_REG_IMM(block, REG_ECX, 63);
    host_x86_MOV32_REG_IMM(block, REG_R11, byte_mask);
    host_x86_SHL64_CL(block, REG_R11);
    host_x86_MOV64_REG_BASE_OFFSET(block, REG_R9, REG_RSI, offsetof(page_t, byte_dirty_mask));
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    /*The link epoch moves if either sets a bit that was clear*/
    host_x86_MOV64_REG_BASE_OFFSET(block, REG_RCX, REG_RSI, offsetof(page_t, dirty_mask));
    host_x86_AND64_REG_REG(block, REG_RCX, REG_R10);
    host_x86_CMP64_REG_REG(block, REG_RCX, REG_R10);
    new_dirty = host_x86_JNZ_long(block);
    host_x86_MOV64_REG_BASE_INDEX_SHIFT(block, REG_RCX, REG_R9, REG_R8, 3);
    host_x86_AND64_REG_REG(block, REG_RCX, REG_R11);
    host_x86_CMP64_REG_REG(block, REG_RCX, REG_R11);
    same_epoch = host_x86_JZ_long(block);
    jump_long_here(new_dirty);
    host_x86_ADD32_ABS_IMM(block, &cpu_state.link_epoch, 1);
    jump_long_here(same_epoch);
#    endif
    host_x86_OR64_BASE_OFFSET_REG(block, REG_RSI, offsetof(page_t, dirty_mask), REG_R10);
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
  (a page written over can have both), so nothing is marked dirty. A page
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
        uint32_t *to_c[7];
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

        /*No page_lookup entry*/
        jump_long_here(to_c[0]);
        to_c[0] = build_store_vga(block, size);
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
    codegen_mem_load_byte = routine_start(block, 0x90);
    build_load_routine(block, 1, 0, 0);
    codegen_mem_load_word = routine_start(block, 0xd0);
    build_load_routine(block, 2, 0, 0);
    codegen_mem_load_long = routine_start(block, 0xd0);
    build_load_routine(block, 4, 0, 0);
    codegen_mem_load_quad = routine_start(block, 0xd0);
    build_load_routine(block, 8, 0, 0);
    codegen_mem_load_single = routine_start(block, 0xd0);
    build_load_routine(block, 4, 1, 0);
    codegen_mem_load_double = routine_start(block, 0xd0);
    build_load_routine(block, 8, 1, 0);
    codegen_mem_load_word_ea = routine_start(block, 0x90);
    build_load_routine(block, 2, 0, 1);
    codegen_mem_load_long_ea = routine_start(block, 0x90);
    build_load_routine(block, 4, 0, 1);

    codegen_mem_store_byte = routine_start(block, 0x90);
    build_store_routine(block, 1, 0);
    codegen_mem_store_word = routine_start(block, 0xf0);
    build_store_routine(block, 2, 0);
    codegen_mem_store_long = routine_start(block, 0xf0);
    build_store_routine(block, 4, 0);
    codegen_mem_store_quad = routine_start(block, 0xf0);
    build_store_routine(block, 8, 0);
    codegen_mem_store_single = routine_start(block, 0xf0);
    build_store_routine(block, 4, 1);
    codegen_mem_store_double = routine_start(block, 0xf0);
    build_store_routine(block, 8, 1);
    void *const late[LATE_ROUTINES] = {
        codegen_mem_load_byte, codegen_mem_load_word, codegen_mem_load_long, codegen_mem_load_quad,
        codegen_mem_load_single, codegen_mem_load_double, codegen_mem_store_byte, codegen_mem_store_word,
        codegen_mem_store_long, codegen_mem_store_quad, codegen_mem_store_single, codegen_mem_store_double
    };

    codegen_late_routines_init(block, late);
}

/*The rest of codegen_round_rc_s(): XMM_TEMP rounded to single in the directed
  RC of the control word. Changes RCX, RSI and RDI.
  RC up and down in a single's range by integers, as loading the MXCSR twice
  costs far more: the 29 low bits cut off, after 0x1fffffff was added to a
  value that goes away from zero. Outside the range by the host in that
  mode.*/
static void
build_round_rc_routine(codeblock_t *block)
{
    uint8_t *slow[2];

    host_x86_MOV32_REG_ABS(block, REG_ESI, &cpu_state.new_fp_control);
    host_x86_CMP32_REG_IMM(block, REG_ESI, cpu_state.trunc_fp_control);
    slow[0] = host_x86_JZ_short(block);
    host_x86_MOVQ_REG_XREG(block, REG_RCX, REG_XMM_TEMP);
    host_x86_MOV64_REG_REG(block, REG_RDI, REG_RCX);
    host_x86_SHR64_IMM(block, REG_RDI, 63);
    host_x86_SHR32_IMM(block, REG_ESI, 14); /*1 for RC up, 0 for down*/
    host_x86_XOR32_REG_REG(block, REG_EDI, REG_ESI);
    host_x86_XOR32_REG_IMM(block, REG_EDI, 1); /*0 if away from zero*/
    host_x86_SUB64_REG_IMM(block, REG_RDI, 1);
    host_x86_AND32_REG_IMM(block, REG_EDI, 0x1fffffff);
    host_x86_ADD64_REG_REG(block, REG_RDI, REG_RCX);
    host_x86_ADD64_REG_REG(block, REG_RCX, REG_RCX);
    host_x86_SHR64_IMM(block, REG_RCX, 53);
    host_x86_SUB32_REG_IMM(block, REG_ECX, 897); /*the exponents 897 to 1149*/
    host_x86_CMP32_REG_IMM(block, REG_ECX, 1149 - 897);
    slow[1] = host_x86_JNBE_short(block);
    host_x86_SHR64_IMM(block, REG_RDI, 29);
    host_x86_SHL64_IMM(block, REG_RDI, 29);
    host_x86_MOVQ_XREG_REG(block, REG_XMM_TEMP, REG_RDI);
    host_x86_RET(block);

    for (int c = 0; c < 2; c++)
        *slow[c] = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) slow[c]) - 1;
    host_x86_LDMXCSR(block, &cpu_state.new_fp_control);
    host_x86_CVTSD2SS_XREG_XREG(block, REG_XMM_TEMP, REG_XMM_TEMP);
    host_x86_LDMXCSR(block, &cpu_state.old_fp_control);
    host_x86_CVTSS2SD_XREG_XREG(block, REG_XMM_TEMP, REG_XMM_TEMP);
    host_x86_RET(block);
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
#    define RX_CC_NB 0x3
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

/*In - the address in ECX (loads) or EDI (stores), where a block has it by
       now, a store's data as for routine
  Out - as routine*/
void *
codegen_build_late_routine(codeblock_t *block, void *routine, int kind, int size)
{
    const x86seg *seg      = (kind == LATE_DS) ? &cpu_state.seg_ds : &cpu_state.seg_ss;
    int           addr_reg = REG_EDI;
    void         *tracked  = NULL;
    int32_t      *fault[2];
    void         *entry;

    if (routine == codegen_mem_store_byte)
        tracked = codegen_mem_store_byte_tracked;
    else if (routine == codegen_mem_store_word)
        tracked = codegen_mem_store_word_tracked;
    else if (routine == codegen_mem_store_long)
        tracked = codegen_mem_store_long_tracked;
    else if ((routine != codegen_mem_store_quad) && (routine != codegen_mem_store_single) && (routine != codegen_mem_store_double))
        addr_reg = REG_ECX;

    entry = routine_start(block, 0xa0);
    rx_rm(block, 0, 0, 0x3b, addr_reg, REG_RBP, rx_state((void *) &seg->limit_low));
    fault[0] = rx_jcc(block, RX_CC_B);
    if (kind == LATE_SS_TOP) {
        rx_alu_ri(block, 0, 7, addr_reg, ~(size - 1));
        fault[1] = rx_jcc(block, RX_CC_A);
    }
    if (tracked) {
        /*Above the pages the _hi table never holds the block's lookup was
          the routine's own*/
        rx_alu_ri(block, 0, 7, addr_reg, LOOKUP_HI_FIRST << 12);
        rx_patch(rx_jcc(block, RX_CC_NB), tracked);
    }
    host_x86_MOV32_REG_REG(block, REG_ESI, addr_reg);
    host_x86_JMP(block, routine);

    for (int c = 0; c < ((kind == LATE_SS_TOP) ? 2 : 1); c++)
        rx_patch(fault[c], rx_here());
    host_x86_PUSH(block, REG_RAX);
    host_x86_PUSH(block, REG_RDX);
#    if _WIN64
    host_x86_SUB64_REG_IMM(block, REG_RSP, 0x28);
    host_x86_XOR32_REG_REG(block, REG_ECX, REG_ECX);
    host_x86_XOR32_REG_REG(block, REG_EDX, REG_EDX);
#    else
    host_x86_SUB64_REG_IMM(block, REG_RSP, 0x8);
    host_x86_XOR32_REG_REG(block, REG_EDI, REG_EDI);
    host_x86_XOR32_REG_REG(block, REG_ESI, REG_ESI);
#    endif
    host_x86_CALL(block, (kind == LATE_DS) ? (void *) x86gpf : (void *) x86ss);
#    if _WIN64
    host_x86_ADD64_REG_IMM(block, REG_RSP, 0x28);
#    else
    host_x86_ADD64_REG_IMM(block, REG_RSP, 0x8);
#    endif
    host_x86_POP(block, REG_RDX);
    host_x86_POP(block, REG_RAX);
    host_x86_MOVZX_REG_ABS_32_8(block, REG_ESI, &cpu_state.abrt);
    host_x86_RET(block);
    return entry;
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

/*Sets RX_SLOW if the segment at [base + disp] has the base of a null
  selector (FFFFFFFFh: the interpreter's null_sel check decides) or would
  fail its not-present check, and for the segment written its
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
    codegen_link_call(block, (void *) run_func, 0);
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

/*cpu_cur_status, at [R9], = R10W; the short way of the links holds only
  while it stays the same. Uses R11*/
static void
load_seg_set_status(codeblock_t *block)
{
    int32_t *same;

    rx_rm(block, 1, 0, 0x3b, REG_R10, REG_R9, 0);
    same = rx_jcc(block, RX_CC_Z);
    rx_rm(block, 1, 0, 0x89, REG_R10, REG_R9, 0);
    rx_rr(block, 0, 0, 0x31, REG_R11, REG_R11);
    rx_rm(block, 0, 0, 0x89, REG_R11, REG_RBP, rx_state(&cpu_state.link_short));
    rx_patch(same, rx_here());
}

/*loadseg_pm_fast() for one of DS, ES, FS, GS and SS, selector (zero-extended)
  in the first argument register, result in EAX: the load its
  seg_load_cache entry recorded is repeated when every input of it is the
  same (abort, PE, VM, the selector and CPL in the tag, the table's base and
  limit, a read lookup for the descriptor's page and the eight bytes read
  through it), which leaves what that call would; a null selector in DS, ES,
  FS or GS, and any selector in them in real and V86 mode, is loaded as
  loadseg() loads it; any other load goes to loadseg_pm_fast() with the
  caller's frame. Uses RAX, R8-R11 and the second argument register, keeps
  the first to the end*/
static void
build_load_seg_routine(codeblock_t *block, x86seg *seg)
{
    static const uint8_t ret = 0xc3;
    const int32_t        seg_disp = rx_state(seg);
    int32_t             *miss[LOAD_SEG_MAX_MISS];
    int                  nr_miss  = 0;
    int32_t             *null_sel = NULL;
    int32_t             *v86;
    int32_t             *real;

    rx_rm(block, 0, 0, 0x0fb6, REG_RAX, REG_RBP, rx_state(&cpu_state.abrt));
    rx_rr(block, 0, 0, 0x85, REG_RAX, REG_RAX);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_rm(block, 0, 0, 0x0fb7, REG_RAX, REG_RBP, rx_state(&cpu_state.eflags));
    rx_test_ri(block, REG_RAX, VM_FLAG);
    v86 = rx_jcc(block, RX_CC_NZ);
    rx_rm(block, 0, 0, 0x0fb7, REG_RAX, REG_RBP, rx_state(&cpu_state.CR0.w));
    rx_test_ri(block, REG_RAX, 1);
    real = rx_jcc(block, RX_CC_Z);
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

    /*The segment register, checked = 0, null_sel = 0*/
    rx_rm(block, 0, 1, 0x8b, REG_R9, REG_R8, LOAD_SEG_ENTRY(image));
    rx_rm(block, 0, 1, 0x8b, REG_R10, REG_R8, LOAD_SEG_ENTRY(image) + 8);
    rx_rm(block, 0, 0, 0x8b, REG_R11, REG_R8, LOAD_SEG_ENTRY(image) + 16);
    rx_rm(block, 0, 1, 0x89, REG_R9, REG_RBP, seg_disp);
    rx_rm(block, 0, 1, 0x89, REG_R10, REG_RBP, seg_disp + 8);
    rx_rm(block, 0, 0, 0x89, REG_R11, REG_RBP, seg_disp + 16);
    rx_rr(block, 0, 0, 0x31, REG_R11, REG_R11);
    rx_rm(block, 0, 0, 0x89, REG_R11, REG_RBP, seg_disp + (int32_t) offsetof(x86seg, checked));
    rx_rm(block, 0, 0, 0x89, REG_R11, REG_RBP, seg_disp + (int32_t) offsetof(x86seg, null_sel));

    /*cpu_cur_status as seg_load_status() leaves it*/
    rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &cpu_cur_status);
    rx_rm(block, 0, 0, 0x0fb7, REG_R10, REG_R9, 0);
    if (seg == &cpu_state.seg_ss) {
        int32_t *wide;

        /*NOTFLATSS from the entry's NOTFLATES, NOTWIDESS from limit_high,
          NOTWIDE0SS from NOTWIDE0DS (an SS is writable data), then
          set_stack32() from the B bit; NOT64K below*/
        rx_alu_ri(block, 0, 4, REG_R10, 0xffff & ~(CPU_STATUS_NOTFLATSS | CPU_STATUS_NOTWIDESS | CPU_STATUS_NOTWIDE0SS | CPU_STATUS_STACK32));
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
        rx_rm(block, 0, 0, 0x0fb7, REG_RAX, REG_R8, LOAD_SEG_ENTRY(status_ds));
        rx_alu_ri(block, 0, 4, REG_RAX, CPU_STATUS_NOTWIDE0DS);
        rx_shift_ri(block, 4, REG_RAX, 1);
        rx_rr(block, 0, 0, 0x09, REG_RAX, REG_R10); /*OR R10D, EAX*/
        rx_rm(block, 0, 0, 0x8b, REG_RAX, REG_R8, LOAD_SEG_ENTRY(desc) + 4);
        rx_shift_ri(block, 5, REG_RAX, 22);
        rx_alu_ri(block, 0, 4, REG_RAX, 1);
        rx_mov_ri64(block, LOAD_SEG_ARG1, (uint64_t) (uintptr_t) &stack32);
        rx_rm(block, 0, 0, 0x89, REG_RAX, LOAD_SEG_ARG1, 0);
        rx_shift_ri(block, 4, REG_RAX, 1);
        rx_rr(block, 0, 0, 0x09, REG_RAX, REG_R10); /*OR R10D, EAX*/
    } else if (seg == &cpu_state.seg_ds) {
        rx_rm(block, 0, 0, 0x0fb7, REG_R11, REG_R8, LOAD_SEG_ENTRY(status_ds));
        rx_alu_ri(block, 0, 4, REG_R10, 0xffff & ~(CPU_STATUS_NOTFLATDS | CPU_STATUS_NOTWIDEDS | CPU_STATUS_NOTWIDE0DS));
    } else {
        rx_rm(block, 0, 0, 0x0fb7, REG_R11, REG_R8, LOAD_SEG_ENTRY(status_es));
        if (seg == &cpu_state.seg_es)
            rx_alu_ri(block, 0, 4, REG_R10, 0xffff & ~CPU_STATUS_NOTFLATES);
        else
            rx_alu_ri(block, 0, 4, REG_R11, CPU_STATUS_NOT64K);
    }
    rx_rr(block, 0, 0, 0x09, REG_R11, REG_R10); /*OR R10D, R11D*/
    load_seg_set_status(block);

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
          10h, base FFFFFFFFh, checked = 0 and null_sel = 1 (every access
          through it faults), the limits kept; DS and ES lose their flat and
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
        rx_mov_ri(block, REG_R11, 1); /*EAX stays 0, the routine's result*/
        rx_rm(block, 0, 0, 0x89, REG_R11, REG_RBP, seg_disp + (int32_t) offsetof(x86seg, null_sel));
        if ((seg == &cpu_state.seg_ds) || (seg == &cpu_state.seg_es)) {
            rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &cpu_cur_status);
            rx_rm(block, 0, 0, 0x0fb7, REG_R10, REG_R9, 0);
            rx_alu_ri(block, 0, 1, REG_R10, (seg == &cpu_state.seg_ds) ? (CPU_STATUS_NOTFLATDS | CPU_STATUS_NOTWIDEDS | CPU_STATUS_NOTWIDE0DS) : CPU_STATUS_NOTFLATES);
            load_seg_set_status(block);
        }
        rx_bytes(block, &ret, 1);
    }

    if (seg == &cpu_state.seg_ss) {
        miss[nr_miss++] = v86;
        miss[nr_miss++] = real;
    } else {
        /*loadseg() in real and V86 mode. V86 mode sets the limits to
          0-0FFFFh, which they nearly always are already, and real mode
          keeps them: 0-0FFFFh or 0-FFFFFFFFh here, any other goes to C*/
        const int32_t  high = seg_disp + (int32_t) offsetof(x86seg, limit_high);
        const uint32_t bits = (seg == &cpu_state.seg_ds) ? (CPU_STATUS_NOTFLATDS | CPU_STATUS_NOTWIDEDS | CPU_STATUS_NOTWIDE0DS) : CPU_STATUS_NOTFLATES; /*of cpu_cur_status*/
        int32_t       *limit_64k;
        int32_t       *base_not_0;

        rx_patch(v86, rx_here());
        rx_mov_ri(block, REG_RAX, 0xffff);
        rx_rm(block, 0, 0, 0x3b, REG_RAX, REG_RBP, high);
        miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
        rx_rm(block, 0, 0, 0x3b, REG_RAX, REG_RBP, seg_disp + (int32_t) offsetof(x86seg, limit));
        miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);

        rx_patch(real, rx_here());
        rx_rm(block, 0, 0, 0x8b, REG_RAX, REG_RBP, seg_disp + (int32_t) offsetof(x86seg, limit_low));
        rx_rr(block, 0, 0, 0x85, REG_RAX, REG_RAX);
        miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
        rx_mov_ri(block, REG_R10, bits);
        rx_rm(block, 0, 0, 0x8b, REG_RAX, REG_RBP, high);
        rx_alu_ri(block, 0, 7, REG_RAX, 0xffff);
        limit_64k = rx_jcc(block, RX_CC_Z);
        rx_alu_ri(block, 0, 7, REG_RAX, 0xffffffff);
        miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
        rx_mov_ri(block, REG_R10, bits & ~CPU_STATUS_NOTWIDEDS);
        rx_rr(block, 0, 0, 0x85, LOAD_SEG_ARG0, LOAD_SEG_ARG0);
        base_not_0 = rx_jcc(block, RX_CC_NZ);
        rx_rr(block, 0, 0, 0x31, REG_R10, REG_R10);
        rx_patch(limit_64k, rx_here());
        rx_patch(base_not_0, rx_here());

        rx_rr(block, 0, 0, 0x89, LOAD_SEG_ARG0, REG_RAX);
        rx_shift_ri(block, 4, REG_RAX, 4);
        rx_rm(block, 0, 0, 0x89, REG_RAX, REG_RBP, seg_disp + (int32_t) offsetof(x86seg, base));
        rx_shift_ri(block, 4, REG_RAX, 12);
        rx_alu_ri(block, 0, 1, REG_RAX, 0x10e2);
        rx_rm(block, 0, 0, 0x89, REG_RAX, REG_RBP, seg_disp + (int32_t) offsetof(x86seg, access)); /*ar_high and seg*/
        rx_rr(block, 0, 0, 0x31, REG_RAX, REG_RAX);
        rx_mov_ri(block, REG_R11, 1);
        rx_rm(block, 0, 0, 0x89, REG_R11, REG_RBP, seg_disp + (int32_t) offsetof(x86seg, checked));
        rx_rm(block, 0, 0, 0x89, REG_RAX, REG_RBP, seg_disp + (int32_t) offsetof(x86seg, null_sel));
        if (seg == &cpu_state.seg_ds) {
            rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &codegen_flat_ds);
            rx_rm(block, 0, 0, 0x89, REG_RAX, REG_R9, 0);
            rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &codegen_wide_ds);
            rx_rm(block, 0, 0, 0x89, REG_RAX, REG_R9, 0);
        } else if (seg == &cpu_state.seg_es) {
            rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &codegen_flat_es);
            rx_rm(block, 0, 0, 0x89, REG_RAX, REG_R9, 0);
        }
        if ((seg == &cpu_state.seg_ds) || (seg == &cpu_state.seg_es)) {
            rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &cpu_cur_status);
            rx_rm(block, 0, 0, 0x0fb7, REG_R11, REG_R9, 0);
            rx_alu_ri(block, 0, 4, REG_R11, 0xffff & ~bits);
            rx_rr(block, 0, 0, 0x09, REG_R11, REG_R10);
            load_seg_set_status(block);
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

    /*R8D = SS base, not FFFFFFFFh (the base of a null selector, left to
      the slow path); R9D, R10D = the offsets of the two items*/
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

    /*R8D = SS base, not FFFFFFFFh (the base of a null selector, left to
      the slow path); R10D, R9D = the offsets of the two pushes*/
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

_Static_assert(offsetof(codegen_link_slot_t, epoch) == offsetof(codegen_link_slot_t, state) + 4
                   && offsetof(cpu_state_t, link_epoch) == offsetof(cpu_state_t, link_short) + 4,
               "state and epoch are compared as one quadword");
_Static_assert(offsetof(cpu_events_t, link_stop) == offsetof(cpu_events_t, irq) + 1 && !(offsetof(cpu_events_t, irq) & 3),
               "irq and link_stop are loaded as one word");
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
_Static_assert(offsetof(codeblock_t, runs_left) == offsetof(codeblock_t, used) + 1,
               "used and runs_left are loaded as one word");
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

/*Key mismatch, with ECX = pc and EDX = the CS base: if an entry of the
  slot's set holds the key, it becomes the set's most recently used, its
  record and the slot's trade places, and the checks go on with the slot
  as if its key had matched. Otherwise they go on with the record of
  codegen_link_targets, RBX, if that has the key; else a miss, before any
  store.

  The slot's site is its offset / 104, which is exact, so (offset / 4)
  times the inverse of 13 is 2 * site. The records are copied as words at
  multiples of 8, so each of the routine's later loads of the slot reads
  from one store.*/
static void
build_link_set_lookup(codeblock_t *block, int32_t *key_miss[2], void *key_done, void *miss_dest)
{
    int32_t *no_set;
    int32_t *no_entry;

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
    no_set = rx_jcc(block, RX_CC_A);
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
    no_entry = rx_jcc(block, RX_CC_Z);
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
        for (int c = 0; c < nr; c++)
            rx_rm(block, 0, 1, 0x89, slot_regs[c], REG_R12, LINK_SET_E(0) + k + c * 8);
    }
    rx_rr(block, 0, 1, 0x89, REG_RBX, REG_RAX); /*MOV RAX, RBX*/
    rx_patch(rx_jmp(block), key_done);

    /*R9 = the target's record in codegen_link_targets*/
    rx_patch(no_set, rx_here());
    rx_patch(no_entry, rx_here());
    rx_rr(block, 0, 0, 0x89, REG_RSI, REG_R9); /*MOV R9D, ESI*/
    rx_shift_ri(block, 5, REG_R9, 12);
    rx_rr(block, 0, 0, 0x31, REG_RSI, REG_R9); /*XOR R9D, ESI*/
    rx_alu_ri(block, 0, 4, REG_R9, CODEGEN_LINK_TARGETS - 1);
    rx_mov_ri(block, REG_R10, sizeof(codegen_link_slot_t));
    rx_rr(block, 0, 0, 0x0faf, REG_R9, REG_R10); /*IMUL R9D, R10D*/
    rx_mov_ri64(block, REG_R11, (uint64_t) (uintptr_t) codegen_link_targets);
    rx_rr(block, 0, 1, 0x01, REG_R11, REG_R9); /*ADD R9, R11*/
    rx_rm(block, 0, 1, 0x3b, REG_R8, REG_R9, LINK_SLOT(exit_pc));
    rx_patch(rx_jcc(block, RX_CC_NZ), miss_dest);
    rx_rr(block, 0, 1, 0x89, REG_R9, REG_RBX); /*MOV RBX, R9*/
    rx_patch(rx_jmp(block), key_done);
}

/*Where the link routines go on once the slot's key matches, RBX = the slot,
  ESI = cs + pc, and where they leave to C*/
static void *link_key_done[2];
static void *link_miss_dest;

/*Called from the end of a block, with RAX = the exit's slot and
  RBP = &cpu_state + 128. Repeats what exec386_dynarec() and
  exec386_dynarec_dyn() do between that block and the next one, assuming
  nothing in that stretch has anything to do: if any check fails it leaves
  to C exactly as the block's own epilogue did, before any store. On a hit
  it does the stores the C loop would have done and leaves for the next
  block's link entry, which runs on the frame this block's prologue built.

  It returns where to go in R15, and the exit makes the jump: the host
  predicts one jump per exit better than one all exits share.

  is_short leaves out what only C changes: events, NMI, the TSC base, the
  status and CS. A direct routine that fails (build_link_direct_routine())
  enters there, and it goes on to the routine with
  every check unless cpu_state.link_short is the slot's state: the code
  clears it before C runs, and a link with every check sets it.

  Every other register is free: the block has written every guest register
  back, and a miss restores the saved ones from the frame. All branches are
  rel32, so the routine may run across code chunks.*/
static void
build_link_routine(codeblock_t *block, int is_short)
{
    static const uint8_t ret[1]       = { 0xc3 };
    static const uint8_t lea_r15[7]   = { 0x4c, 0x8d, 0x3d };       /*LEA R15, [RIP + disp32]*/
    static const uint8_t load_xlat[4] = { 0x49, 0x8b, 0x14, 0xd3 }; /*MOV RDX, [R11 + RDX*8]*/
    int32_t *miss[LINK_MAX_MISS];
    int      nr_miss = 0;
    int32_t *epilogue;
    int32_t *every_check = NULL;
    int32_t *nmi_set     = NULL;
    int32_t *nmi_ok;
    int32_t *irq_ok;
    int32_t *used_set;
    int32_t *uncached;
    int32_t *no_paging;
    int32_t *xlat_ok[2];
    int32_t *cached;
    int32_t *two_page;
    int32_t *one_page;
    int32_t *byte_mask;
    int32_t *no_paging_2;
    int32_t *chk_none;
    void    *nmi_done = NULL;
    void    *irq_done;
    void    *two_page_done;
    void    *xlat_2_done;
    void    *miss_dest;
    void    *xlat_bad;
    int32_t *key_miss[2];
    void    *key_done;

    /*Start in a fresh chunk, so the hit path has no chunk-linking jumps*/
    codegen_alloc(block, BLOCK_MAX - JMP_LEN_BYTES);
    codegen_link_rout[is_short] = rx_here();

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
    key_done                = rx_here();
    link_key_done[is_short] = key_done;
    if (is_short) {
        rx_rm(block, 0, 0, 0x8b, REG_R9, REG_RBP, rx_state(&cpu_state.link_short));
        rx_rm(block, 0, 0, 0x3b, REG_R9, REG_RBX, LINK_SLOT(state));
        every_check = rx_jcc(block, RX_CC_NZ);
    }
    rx_rm(block, 0, 1, 0x8b, REG_R15, REG_RBX, LINK_SLOT(entry));
    rx_rr(block, 0, 1, 0x85, REG_R15, REG_R15);
    miss[nr_miss++] = rx_jcc(block, RX_CC_Z);

    /*Target not freed or changed since the slot was filled. RDI = it*/
    rx_rm(block, 0, 1, 0x8b, REG_RDI, REG_RBX, LINK_SLOT(block));
    rx_rm(block, 0, 0, 0x8b, REG_R9, REG_RDI, LINK_BLOCK(link_gen));
    rx_rm(block, 0, 0, 0x3b, REG_R9, REG_RBX, LINK_SLOT(gen));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);

    if (!is_short) {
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
    }

    /*Trap flag, and an interrupt the loop would take. The loop looks for
      one only while irq (0 or 1) is set, so with IF set that is a miss;
      with IF clear it takes none. link_stop, in the byte after irq, is a
      miss*/
    rx_rm(block, 0, 0, 0x0fb7, REG_R9, REG_RBP, rx_state(&cpu_state.flags));
    rx_test_ri(block, REG_R9, T_FLAG);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    lx_abs(block, 0, 0, 0x8b, REG_RDX, &cpu_events.irq);
    rx_test_ri(block, REG_RDX, 0xff00);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_test_ri(block, REG_R9, I_FLAG);
    irq_ok = rx_jcc(block, RX_CC_Z);
    rx_rr(block, 0, 0, 0x85, REG_RDX, REG_RDX);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    irq_done = rx_here();
    rx_patch(irq_ok, irq_done);

    if (!is_short) {
        /*Status, FPU rounding, paging and cache-disable bits as when the slot
          was filled, compared as one word (CODEGEN_LINK_STATE()). Only the C
          loop refreshes the PC24 and RC_NZ status bits from npxc, so they can
          be stale after an FLDCW in a linked block; the npxc compare decides
          them instead. Everything else that reads those two bits runs after
          that refresh. NOTFLATES is compared as stored, since every write to
          the ES base or limits brings it in line before the next lookup.*/
        lx_abs(block, 0, 0, 0x0fb7, REG_R9, &cpu_cur_status);
        rx_rm(block, 0, 0, 0x0fb7, REG_R12, REG_RBP, rx_state(&cpu_state.npxc));
        rx_alu_ri(block, 0, 4, REG_R12, 0x0f00);
        rx_shift_ri(block, 4, REG_R12, 16);
        rx_rr(block, 0, 0, 0x09, REG_R12, REG_R9); /*OR R9D, R12D*/
        rx_rm(block, 0, 0, 0x8b, REG_R12, REG_RBP, rx_state(&cpu_state.CR0.l));
        rx_alu_ri(block, 0, 4, REG_R12, 0xc0000000);
        rx_rr(block, 0, 0, 0x09, REG_R12, REG_R9); /*OR R9D, R12D*/
        rx_rm(block, 0, 0, 0x33, REG_R9, REG_RBX, LINK_SLOT(state));
        rx_test_ri(block, REG_R9, ~(uint32_t) (CPU_STATUS_FPU_PC24 | CPU_STATUS_FPU_RC_NZ));
        miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
        /*A check below that fails goes to the C loop, which clears it*/
        rx_rm(block, 0, 0, 0x8b, REG_R9, REG_RBX, LINK_SLOT(state));
        rx_rm(block, 0, 0, 0x89, REG_R9, REG_RBP, rx_state(&cpu_state.link_short));
    }

    /*Slice not used up. R14D = cycles*/
    rx_rm(block, 0, 0, 0x8b, REG_R14, REG_RBP, rx_state(&cpu_state._cycles));
    rx_rr(block, 0, 0, 0x85, REG_R14, REG_R14);
    miss[nr_miss++] = rx_jcc(block, LX_CC_LE);
    /*The TSC. Where it moved, update_tsc() ran inside the block and counted
      a part of these cycles: the new value is still the one at the block's
      start plus all of them, and as in the C loop there must be some left to
      count. R10 = new tsc*/
    rx_rm(block, 0, 1, 0x8b, REG_R10, REG_RBP, rx_state(&cpu_state.tsc_end));
    rx_rr(block, 0, 1, 0x29, REG_R14, REG_R10); /*SUB R10, R14: R14 is positive and zero-extended*/
    lx_abs(block, 0, 1, 0x3b, REG_R10, &tsc);
    miss[nr_miss++] = rx_jcc(block, LX_CC_LE);
    /*No timer due at the new TSC*/
    lx_abs(block, 0, 1, 0x8b, REG_R9, &timer_target);
    rx_rr(block, 0, 1, 0x29, REG_R10, REG_R9); /*SUB R9, R10*/
    rx_rr(block, 0, 1, 0x85, REG_R9, REG_R9);
    miss[nr_miss++] = rx_jcc(block, LX_CC_LE);
    if (!is_short) {
        /*The cycles left when it is, or 0: more must be left*/
        rx_rr(block, 0, 0, 0x31, REG_RDX, REG_RDX);
        rx_rr(block, 0, 1, 0x89, REG_R14, REG_RCX);   /*MOV RCX, R14*/
        rx_rr(block, 0, 1, 0x29, REG_R9, REG_RCX);    /*SUB RCX, R9*/
        rx_rr(block, 0, 1, 0x0f48, REG_RCX, REG_RDX); /*CMOVS RCX, RDX*/
        rx_rm(block, 0, 0, 0x89, REG_RCX, REG_RBP, rx_state(&cpu_state.link_floor));
    }

    /*R9D = CR0 from here on, R12D = phys_page*/
    rx_rm(block, 0, 0, 0x8b, REG_R9, REG_RBP, rx_state(&cpu_state.CR0.l));
    rx_rm(block, 0, 0, 0x8b, REG_R12, REG_RBX, LINK_SLOT(phys_page));

    /*get_phys(cs + pc) gives phys_page. R13D = nonzero if get_phys() would
      miss its cache: it would store the full address in get_phys_virt, and
      translate through readlookup2[] with paging on or through rammask with
      paging off. Where it hits, its cache may be older than those: the link
      is good, but not the epoch. R8D = the epoch to store, 0 for none*/
    rx_rm(block, 0, 0, 0x8b, REG_R8, REG_RBP, rx_state(&cpu_state.link_epoch));
    lx_abs(block, 0, 0, 0x8b, REG_R13, &get_phys_virt);
    rx_rr(block, 0, 0, 0x31, REG_RSI, REG_R13); /*XOR R13D, ESI*/
    rx_alu_ri(block, 0, 4, REG_R13, 0xfffff000);
    uncached = rx_jcc(block, RX_CC_NZ);
    lx_abs(block, 0, 0, 0x3b, REG_R12, &get_phys_phys);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_patch(uncached, rx_here());
    rx_rr(block, 0, 0, 0x85, REG_R9, REG_R9);
    no_paging = rx_jcc(block, RX_CC_NS);
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RBX, LINK_SLOT(xlat));
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RDX, 0);
    rx_rm(block, 0, 1, 0x3b, REG_RDX, REG_RBX, LINK_SLOT(xlat_val));
    xlat_ok[0] = rx_jcc(block, RX_CC_Z);
    xlat_bad   = rx_here();
    rx_rr(block, 0, 0, 0x85, REG_R13, REG_R13);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_rr(block, 0, 0, 0x31, REG_R8, REG_R8);
    xlat_ok[1] = rx_jmp(block);
    rx_patch(no_paging, rx_here());
    lx_abs(block, 0, 0, 0x8b, REG_RDX, &rammask);
    rx_rm(block, 0, 0, 0x3b, REG_RDX, REG_RBX, LINK_SLOT(rammask));
    rx_patch(rx_jcc(block, RX_CC_NZ), xlat_bad);
    rx_patch(xlat_ok[0], rx_here());
    rx_patch(xlat_ok[1], rx_here());
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RBX, LINK_SLOT(mem_exec));
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RDX, 0);
    rx_rr(block, 0, 1, 0x85, REG_RDX, REG_RDX);
    miss[nr_miss++] = rx_jcc(block, RX_CC_Z);

    /*The block lookup: codeblock_hash[] must still name the target. A block
      that takes the hash slot does not change the target's link_gen, and
      the C loop would run that block, or the first one the tree walk
      finds, which may differ in status and code, or compile one*/
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RBX, LINK_SLOT(hash));
    rx_rm(block, 0, 0, 0x8b, REG_RDX, REG_RDX, 0);
    rx_rm(block, 0, 0, 0x3b, REG_RDX, REG_RBX, LINK_SLOT(block_nr));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);

    /*The checks made before running the block*/
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RBX, LINK_SLOT(dirty_mask));
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RDX, 0);
    rx_rm(block, 0, 1, 0x85, REG_RDX, REG_RBX, LINK_SLOT(page_mask));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    /*A target whose code has the entry check is not marked by writes: its
      chunks' dirty words are, and written it is a miss here, before the
      stores below, as a dirty block marked by writes is. RDI = the target
      block*/
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RDI, LINK_BLOCK(chk_dirty));
    rx_rr(block, 0, 1, 0x85, REG_RDX, REG_RDX);
    chk_none = rx_jcc(block, RX_CC_Z);
    rx_rm(block, 0, 1, 0x8b, REG_RCX, REG_RDI, LINK_BLOCK(page_mask));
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
    rx_rm(block, 0, 0, 0x89, REG_R14, REG_RBP, rx_state(&cpu_state.block_cycles));
    if (!is_short) {
        rx_rm(block, 0, 0, 0x0fb7, REG_RCX, REG_RBP, rx_state(&cpu_state.seg_cs.seg));
        lx_abs(block, 1, 0, 0x89, REG_RCX, &oldcs);
        rx_rm(block, 0, 0, 0x0fb6, REG_RCX, REG_RBP, rx_state(&cpu_state.seg_cs.access));
        rx_shift_ri(block, 5, REG_RCX, 5);
        rx_alu_ri(block, 0, 4, REG_RCX, 3);
        lx_abs(block, 0, 0, 0x89, REG_RCX, &oldcpl);
    }
    /*get_phys() only writes its cache when it misses*/
    rx_rr(block, 0, 0, 0x85, REG_R13, REG_R13);
    cached = rx_jcc(block, RX_CC_Z);
    lx_abs(block, 0, 0, 0x89, REG_RSI, &get_phys_virt);
    lx_abs(block, 0, 0, 0x89, REG_R12, &get_phys_phys);
    rx_patch(cached, rx_here());
    if (!is_short) {
        rx_rr(block, 0, 0, 0x31, REG_RCX, REG_RCX);
        lx_abs(block, 0, 0, 0x89, REG_RCX, &cpu_halted);
        lx_abs(block, 0, 0, 0x89, REG_RCX, &cpu_fetch_device);
    }
    /*The block is about to run: the eviction sweep passes it over once,
      and a linked entry counts down runs_left as the dispatcher's does.
      Both are stored only when that changes them: used 1 and runs_left 0
      stay as they are, and only then may the direct routines take over*/
    rx_rm(block, 0, 0, 0x0fb7, REG_RDX, REG_RDI, LINK_BLOCK(used)); /*MOVZX EDX, used and runs_left*/
    rx_alu_ri(block, 0, 7, REG_RDX, 1);
    used_set = rx_jcc(block, RX_CC_NZ);
    rx_rm(block, 0, 0, 0x89, REG_R8, REG_RBX, LINK_SLOT(epoch));
    rx_bytes(block, ret, 1);

    /*Miss: the block's own epilogue, RAX still the slots*/
    miss_dest      = rx_here();
    link_miss_dest = miss_dest;
    rx_bytes(block, lea_r15, 7);
    epilogue = (int32_t *) &block_write_data[block_pos - 4];
    rx_bytes(block, ret, 1);
    rx_patch(epilogue, rx_here());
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

    if (is_short)
        rx_patch(every_check, link_key_done[0]);
    else {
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
    }

    /*used or runs_left to change: RDI = the target block*/
    rx_patch(used_set, rx_here());
    rx_mov_ri(block, REG_RCX, 1);
    rx_rm(block, 0, 0, 0x88, REG_RCX, REG_RDI, LINK_BLOCK(used)); /*MOV block->used, CL*/
    rx_rm(block, 0, 0, 0xd0, 5, REG_RDI, LINK_BLOCK(runs_left)); /*SHR byte, 1*/
    rx_bytes(block, ret, 1);

    /*Target spans two pages: the second page's dirty mask, and its page from
      get_phys_noabrt() at the address the C loop takes from the block's pc,
      against phys_2. The block's own fields are read as the C loop reads
      them. A readlookup2[] miss would make get_phys_noabrt() walk the page
      tables, so it is a miss here. ECX = the address, EDX = its physical
      address*/
    rx_patch(two_page, rx_here());
    rx_rm(block, 0, 1, 0x8b, REG_RCX, REG_RDI, LINK_BLOCK(page_mask2));
    rx_rr(block, 0, 1, 0x85, REG_RCX, REG_RCX);
    one_page = rx_jcc(block, RX_CC_Z);
    rx_patch(one_page, two_page_done);
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RDI, LINK_BLOCK(dirty_mask2));
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RDX, 0);
    rx_rr(block, 0, 1, 0x85, REG_RCX, REG_RDX);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_rm(block, 0, 0, 0x8b, REG_RCX, REG_RDI, LINK_BLOCK(pc));
    rx_rm(block, 0, 0, 0x0fb7, REG_RDX, REG_RDI, LINK_BLOCK(flags));
    rx_alu_ri(block, 0, 0, REG_RCX, 0x400);
    rx_test_ri(block, REG_RDX, CODEBLOCK_BYTE_MASK);
    byte_mask = rx_jcc(block, RX_CC_Z);
    rx_alu_ri(block, 0, 5, REG_RCX, 0x400 - 0x40);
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
    rx_rm(block, 0, 0, 0x8b, REG_RCX, REG_RDI, LINK_BLOCK(phys_2));
    rx_rr(block, 0, 0, 0x31, REG_RDX, REG_RCX); /*XOR ECX, EDX*/
    rx_test_ri(block, REG_RCX, 0xfffff000);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_patch(rx_jmp(block), two_page_done);
    rx_patch(no_paging_2, rx_here());
    lx_abs(block, 0, 0, 0x8b, REG_RDX, &rammask);
    rx_rr(block, 0, 0, 0x21, REG_RCX, REG_RDX); /*AND EDX, ECX*/
    rx_patch(rx_jmp(block), xlat_2_done);

    build_link_set_lookup(block, key_miss, key_done, miss_dest);

    if (nr_miss > LINK_MAX_MISS)
        fatal("build_link_routine - too many miss branches\n");
    for (int c = 0; c < nr_miss; c++)
        rx_patch(miss[c], miss_dest);
}

/*The routine an exit calls, with RAX = its slot and RBP = &cpu_state + 128:
  the link routine's checks with as few tests as they take while nothing
  they stand for has changed (codegen_link.h). Any test that fails goes on
  to the link routine, before any store. The trap flag is not tested, as
  only C sets it, nor the interrupt flag: a request goes to the link routine
  either way. TOP is tested by the target.*/
static void
build_link_direct_routine(codeblock_t *block, codegen_link_kind_t kind)
{
    static const uint8_t ret[1] = { 0xc3 };
    const int            slot   = (kind == CODEGEN_LINK_ANY) ? REG_RBX : REG_RAX;
    int32_t             *key_miss[2];
    int32_t             *slow[3];
    int32_t             *cached;
    void                *key_done = NULL;

    codegen_alloc(block, (kind == CODEGEN_LINK_ANY) ? (BLOCK_MAX - JMP_LEN_BYTES) : 256);
    codegen_link_direct_rout[kind] = rx_here();

    if (kind == CODEGEN_LINK_ANY) {
        /*As in build_link_routine()*/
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
    }

    /*No timer due and the slice not used up; no interrupt request; the state
      and the epoch of the slot. R14D = cycles*/
    rx_rm(block, 0, 0, 0x8b, REG_R14, REG_RBP, rx_state(&cpu_state._cycles));
    rx_rm(block, 0, 0, 0x3b, REG_R14, REG_RBP, rx_state(&cpu_state.link_floor));
    slow[0] = rx_jcc(block, LX_CC_LE);
    lx_abs(block, 0, 0, 0x8b, REG_R9, &cpu_events.irq);
    rx_rr(block, 0, 0, 0x85, REG_R9, REG_R9);
    slow[1] = rx_jcc(block, RX_CC_NZ);
    rx_rm(block, 0, 1, 0x8b, REG_R9, REG_RBP, rx_state(&cpu_state.link_short));
    rx_rm(block, 0, 1, 0x3b, REG_R9, slot, LINK_SLOT(state));
    slow[2] = rx_jcc(block, RX_CC_NZ);

    /*The C loop's stores. R14 is positive*/
    rx_rm(block, 0, 1, 0x8b, REG_R10, REG_RBP, rx_state(&cpu_state.tsc_end));
    rx_rr(block, 0, 1, 0x29, REG_R14, REG_R10); /*SUB R10, R14*/
    lx_abs(block, 0, 1, 0x89, REG_R10, &tsc);
    rx_rm(block, 0, 0, 0x89, REG_R14, REG_RBP, rx_state(&cpu_state.block_cycles));
    rx_rm(block, 0, 1, 0x8b, REG_R15, slot, LINK_SLOT(entry));
    if (kind != CODEGEN_LINK_SAME_PAGE) {
        /*get_phys()'s cache, where it does not hold the page*/
        if (kind == CODEGEN_LINK_ANY) {
            lx_abs(block, 0, 0, 0x8b, REG_R13, &get_phys_virt);
            rx_rr(block, 0, 0, 0x31, REG_RSI, REG_R13); /*XOR R13D, ESI*/
            rx_test_ri(block, REG_R13, 0xfffff000);
            cached = rx_jcc(block, RX_CC_Z);
        } else {
            rx_rm(block, 0, 0, 0x8b, REG_RSI, slot, LINK_SLOT(exit_pc));
            rx_rm(block, 0, 0, 0x03, REG_RSI, slot, LINK_SLOT(exit_cs));
        }
        rx_rm(block, 0, 0, 0x8b, REG_R12, slot, LINK_SLOT(phys_page));
        lx_abs(block, 0, 0, 0x89, REG_RSI, &get_phys_virt);
        lx_abs(block, 0, 0, 0x89, REG_R12, &get_phys_phys);
        if (kind == CODEGEN_LINK_ANY)
            rx_patch(cached, rx_here());
    }
    rx_bytes(block, ret, 1);

    for (int c = 0; c < 3; c++)
        rx_patch(slow[c], (kind == CODEGEN_LINK_ANY) ? link_key_done[1] : codegen_link_rout[1]);
    if (kind == CODEGEN_LINK_ANY)
        build_link_set_lookup(block, key_miss, key_done, link_miss_dest);
}

static void
link_short_clear(codeblock_t *block)
{
    host_x86_MOV32_ABS_IMM(block, &cpu_state.link_short, 0);
}

/*The shared routines that change nothing the short way leaves out, but
  through C, which they clear cpu_state.link_short before, or, like the
  segment loads, clear it themselves when they change cpu_cur_status*/
static int
link_short_routine(const void *dest)
{
    void *const routines[] = {
        codegen_mem_load_byte, codegen_mem_load_word, codegen_mem_load_long, codegen_mem_load_word_ea,
        codegen_mem_load_long_ea, codegen_mem_load_quad, codegen_mem_load_single, codegen_mem_load_double,
        codegen_mem_store_byte, codegen_mem_store_word, codegen_mem_store_long, codegen_mem_store_quad,
        codegen_mem_store_single, codegen_mem_store_double, codegen_mem_store_byte_tracked,
        codegen_mem_store_word_tracked, codegen_mem_store_long_tracked,
        codegen_link_direct_rout[CODEGEN_LINK_SAME_PAGE], codegen_link_direct_rout[CODEGEN_LINK_OTHER_PAGE],
        codegen_link_direct_rout[CODEGEN_LINK_ANY]
    };

    for (size_t c = 0; c < sizeof(routines) / sizeof(routines[0]); c++) {
        if (dest == routines[c])
            return 1;
    }
    if (codegen_is_late_routine(dest))
        return 1;
    for (int c = 0; c < 12; c++) {
        if (dest == codegen_rep_rout[c / 6][(c / 2) % 3][c & 1])
            return 1;
    }
    for (int c = 0; c < 5; c++) {
        if (dest == codegen_load_seg_rout[c])
            return 1;
    }
    return 0;
}

/*A call to dest, or a jump to C, is about to be emitted. The clear changes
  no register and no flag*/
void
codegen_link_call(codeblock_t *block, const void *dest, int is_local)
{
    if (is_local ? !link_short_routine(dest) : !codegen_flags_is_helper(dest))
        link_short_clear(block);
}

/*A store of size bytes to p, in cpu_state or not, is about to be emitted. CS's
  fields are stored by load_cs_rm(), which does what is left to do for them*/
void
codegen_link_store(codeblock_t *block, const void *p, int size)
{
#        define LINK_IN(first, last) (((uintptr_t) p + size > (uintptr_t) &cpu_state.first) && ((uintptr_t) p < (uintptr_t) (&cpu_state.last + 1)))
    if (LINK_IN(seg_ds, seg_gs) || LINK_IN(npxc, npxc) || LINK_IN(eflags, eflags) || LINK_IN(CR0, CR0) || LINK_IN(abrt, _smi_line))
        link_short_clear(block);
#        undef LINK_IN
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

    asm(
        "stmxcsr %0\n"
        : "=m"(cpu_state.old_fp_control));
    cpu_state.trunc_fp_control = cpu_state.old_fp_control | 0x6000;
    codegen_round_rc_rout = routine_start(block, 0x100);
    build_round_rc_routine(block);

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
            codegen_load_seg_rout[c] = routine_start(block, 0x320);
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
    for (int is_short = 0; is_short < 2; is_short++)
        build_link_routine(block, is_short);
    for (int kind = 0; kind < CODEGEN_LINK_KINDS; kind++)
        build_link_direct_routine(block, kind);
#    endif

    block_write_data = NULL;
}

void
codegen_set_rounding_mode(int mode)
{
    cpu_state.new_fp_control = (cpu_state.old_fp_control & ~0x6000) | (mode << 13);
    cpu_state.round_rc_mask  = codegen_round_rc_masks[mode];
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
    link_site = 0;
#    endif
    host_x86_MOV64_REG_IMM(block, REG_RBP, ((uintptr_t) &cpu_state) + 128);
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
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
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
        /*The direct link routines leave TOP to the target: compiled for
          another one, the C loop handles it*/
        if (block->flags & CODEBLOCK_STATIC_TOP) {
            rx_test_ri(block, REG_EAX, 7);
            rx_patch(rx_jcc(block, RX_CC_NZ), codegen_exit_rout);
        }
#    endif
        host_x86_MOV32_BASE_OFFSET_REG(block, REG_RSP, IREG_TOP_diff_stack_offset, REG_EAX);
    }
    if (block->flags & CODEBLOCK_NO_IMMEDIATES)
        host_x86_MOV64_REG_IMM(block, REG_R12, ((uintptr_t) ram) + 2147483648ULL);
}

#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
/*Leave the block with every register written back and cpu_state.pc set, as
  at its end. The link routine returns through the same register restores on
  a miss. Each exit has a slot of its own, so the block's end and its taken
  branches do not take turns filling the same one; a block with more exits
  than slots shares them from the first again. The routine leaves the next
  block's link entry, or the register restores, in R15.*/
void
codegen_link_exit(codeblock_t *block)
{
    static const uint8_t jmp_r15[3] = { 0x41, 0xff, 0xe7 }; /*JMP R15*/
    codegen_link_kind_t  kind;
    codegen_link_slot_t *slot       = codegen_link_exit_slot(block, link_site++, &kind);

    host_x86_MOV64_REG_ADDR(block, REG_RAX, slot);
    host_x86_CALL(block, codegen_link_direct_rout[kind]);
    rx_bytes(block, jmp_r15, 3);
}
#    endif

void
codegen_backend_epilogue(codeblock_t *block)
{
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    if (codegen_block_link) {
        codegen_link_exit(block);
        codegen_mem_slow_emit(block);
        codegen_lazy_stubs_emit(block);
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
