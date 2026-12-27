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
void *codegen_mem_load_byte_c_path;
void *codegen_mem_load_word_c_path;
void *codegen_mem_load_long_c_path;
void *codegen_mem_load_quad_c_path;
void *codegen_mem_load_single_c_path;
void *codegen_mem_load_double_c_path;
void *codegen_mem_load_word_slow;
void *codegen_mem_load_long_slow;
void *codegen_mem_load_quad_slow;
void *codegen_mem_load_single_slow;
void *codegen_mem_load_double_slow;

void *codegen_mem_store_byte;
void *codegen_mem_store_word;
void *codegen_mem_store_long;
void *codegen_mem_store_byte_tracked;
void *codegen_mem_store_word_tracked;
void *codegen_mem_store_long_tracked;
void *codegen_mem_store_quad_tracked;
void *codegen_mem_store_double_tracked;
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
void *codegen_mem_call_save_xmm;
void *codegen_cvtsd2si_rc12_32;
void *codegen_cvtsd2si_rc12_64;
int   codegen_x86_64_has_sse3  = 0;
int   codegen_x86_64_has_ssse3 = 0;
int   codegen_x86_64_has_sse41 = 0;
int   codegen_x86_64_has_avx   = 0;
int   codegen_x86_64_has_fma   = 0;
int   codegen_x86_64_has_bmi2  = 0;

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
codegen_link_slot_t codegen_link_slots[BLOCK_SIZE][CODEGEN_LINK_SLOTS] __attribute__((aligned(64)));

static void *codegen_link_rout;
static void *codegen_exit_rout_keep_rax;
void        *codegen_exit_rout_no_sync;
void        *codegen_exit_rout_already_stored;
/*Exits emitted so far for the block being compiled; each gets its own slot*/
static int link_site;
#        ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
int      codegen_exit_pc_is_const   = 0;
uint32_t codegen_exit_pc_const      = 0;
int      codegen_ir_end_is_true_loop = 0;

#            define DIRECT_STUBS_MAX 64
typedef struct direct_stub_rec_t {
    int32_t            *patch_jmp;
    int32_t            *patch_jmp_slow;
    int32_t            *exit_jle;
    uint8_t            *inline_flush;
    uint8_t            *patch_imm;
    int32_t            *npxc_miss;
    int32_t            *mru_miss;
    int32_t            *ibtb_miss;
    uint8_t            *ibtb_probe;
    uint32_t            target_pc;
    uint16_t            expected_npxc;
    uint8_t             slot_idx;
    uint8_t             is_mru;
    uint8_t             check_npxc;
    codegen_lazy_list_t sunk_flags;
} direct_stub_rec_t;

static direct_stub_rec_t direct_stubs[DIRECT_STUBS_MAX];
static int               direct_stubs_nr;
#        endif
#    endif

host_reg_def_t codegen_host_reg_list[CODEGEN_HOST_REGS] = {
  /*RBX=EAX, R13=ESP, R14=ESI, R15=EDI are persistently pinned across blocks.
    Remaining 6 dynamic GPRs: R12 (disabled under CODEBLOCK_NO_IMMEDIATES),
    caller-saved R8-R10, and high-byte-capable EAX/EDX (saved/restored across
    ordered calls).*/
    { REG_R12, HOST_REG_FLAG_NO_HIGH_BYTE },
    { REG_R8,  HOST_REG_FLAG_NO_HIGH_BYTE },
    { REG_R9,  HOST_REG_FLAG_NO_HIGH_BYTE },
    { REG_R10, HOST_REG_FLAG_NO_HIGH_BYTE },
    { REG_EAX, 0                          },
    { REG_EDX, 0                          }
};

void
codegen_emit_load_persistent_gprs(codeblock_t *block)
{
    host_x86_MOV32_REG_ABS(block, REG_EBX, &EAX);
    host_x86_MOV32_REG_ABS(block, REG_R13, &ESP);
    host_x86_MOV32_REG_ABS(block, REG_R14, &ESI);
    host_x86_MOV32_REG_ABS(block, REG_R15, &EDI);
}

void
codegen_emit_store_persistent_gprs(codeblock_t *block)
{
    host_x86_MOV32_ABS_REG(block, &EAX, REG_EBX);
    host_x86_MOV32_ABS_REG(block, &ESP, REG_R13);
    host_x86_MOV32_ABS_REG(block, &ESI, REG_R14);
    host_x86_MOV32_ABS_REG(block, &EDI, REG_R15);
}

/* The Windows x64 frame: the 32 bytes of home space a called function may
   store its arguments in, the block temporaries above them (codegen_reg.c,
   ending at 0x50), then XMM6-XMM15 (10 * 16 = 0xa0 bytes) as the caller left
   them. 0xf8 keeps RSP 16-byte aligned after the eight pushes and the return
   address. */
#define CODEGEN_WIN64_FRAME   0xf8
#define CODEGEN_XMM_SAVE_BASE 0x50

host_reg_def_t codegen_host_fp_reg_list[CODEGEN_HOST_FP_REGS] = {
#    if _WIN64
  /*Windows x86-64 calling convention preserves XMM6-XMM15 (prefer XMM6/XMM7
    first since they need no REX byte), while XMM1-XMM5 are caller-saved across
    direct ordered C calls (cold memory/REP stubs preserve them).*/
    { REG_XMM6,  0                           },
    { REG_XMM7,  0                           },
    { REG_XMM8,  0                           },
    { REG_XMM9,  0                           },
    { REG_XMM10, 0                           },
    { REG_XMM11, 0                           },
    { REG_XMM12, 0                           },
    { REG_XMM13, 0                           },
    { REG_XMM14, 0                           },
    { REG_XMM15, 0                           },
    { REG_XMM1,  HOST_REG_FLAG_CALL_VOLATILE },
    { REG_XMM2,  HOST_REG_FLAG_CALL_VOLATILE },
    { REG_XMM3,  HOST_REG_FLAG_CALL_VOLATILE },
    { REG_XMM4,  HOST_REG_FLAG_CALL_VOLATILE },
    { REG_XMM5,  HOST_REG_FLAG_CALL_VOLATILE }
#    else
  /*System V AMD64 calling convention does not preserve XMM registers across C
    calls, so cold memory/REP stubs save/restore XMM1-XMM15 and direct ordered
    C calls invalidate them. Prefer XMM1-XMM7 first (no REX prefix overhead).*/
    { REG_XMM1,  HOST_REG_FLAG_CALL_VOLATILE },
    { REG_XMM2,  HOST_REG_FLAG_CALL_VOLATILE },
    { REG_XMM3,  HOST_REG_FLAG_CALL_VOLATILE },
    { REG_XMM4,  HOST_REG_FLAG_CALL_VOLATILE },
    { REG_XMM5,  HOST_REG_FLAG_CALL_VOLATILE },
    { REG_XMM6,  HOST_REG_FLAG_CALL_VOLATILE },
    { REG_XMM7,  HOST_REG_FLAG_CALL_VOLATILE },
    { REG_XMM8,  HOST_REG_FLAG_CALL_VOLATILE },
    { REG_XMM9,  HOST_REG_FLAG_CALL_VOLATILE },
    { REG_XMM10, HOST_REG_FLAG_CALL_VOLATILE },
    { REG_XMM11, HOST_REG_FLAG_CALL_VOLATILE },
    { REG_XMM12, HOST_REG_FLAG_CALL_VOLATILE },
    { REG_XMM13, HOST_REG_FLAG_CALL_VOLATILE },
    { REG_XMM14, HOST_REG_FLAG_CALL_VOLATILE },
    { REG_XMM15, HOST_REG_FLAG_CALL_VOLATILE }
#    endif
};

static void
jump_long_here(uint32_t *jump_p)
{
    *jump_p = (uintptr_t) &block_write_data[block_pos] - ((uintptr_t) jump_p + 4);
}

/*Save/restore low 64 bits of C-ABI caller-saved allocatable XMM registers
  around cold C calls in memory/REP slow paths. Caller must have RSP 16-byte
  aligned before emit_save_volatile_xmm(); on Win64 the frame also provides
  the 32-byte home space at [RSP+0..0x1f].*/
static void
emit_save_volatile_xmm(codeblock_t *block)
{
#    if _WIN64
    host_x86_SUB64_REG_IMM(block, REG_RSP, 0x50);
    for (int r = REG_XMM1; r <= REG_XMM5; r++)
        host_x86_MOVQ_BASE_OFFSET_XREG(block, REG_RSP, 0x20 + (r - REG_XMM1) * 8, r);
#    else
    host_x86_SUB64_REG_IMM(block, REG_RSP, 0x80);
    for (int r = REG_XMM1; r <= REG_XMM15; r++)
        host_x86_MOVQ_BASE_OFFSET_XREG(block, REG_RSP, (r - REG_XMM1) * 8, r);
#    endif
}

static void
emit_restore_volatile_xmm(codeblock_t *block)
{
#    if _WIN64
    for (int r = REG_XMM1; r <= REG_XMM5; r++)
        host_x86_MOVQ_XREG_BASE_OFFSET(block, r, REG_RSP, 0x20 + (r - REG_XMM1) * 8);
    host_x86_ADD64_REG_IMM(block, REG_RSP, 0x50);
#    else
    for (int r = REG_XMM1; r <= REG_XMM15; r++)
        host_x86_MOVQ_XREG_BASE_OFFSET(block, r, REG_RSP, (r - REG_XMM1) * 8);
    host_x86_ADD64_REG_IMM(block, REG_RSP, 0x80);
#    endif
}

#    ifdef _WIN64
static void
emit_win64_save_xmm(codeblock_t *block)
{
    for (int r = REG_XMM6; r <= REG_XMM15; r++)
        host_x86_MOVDQU_BASE_OFFSET_XREG(block, REG_RSP, CODEGEN_XMM_SAVE_BASE + (r - REG_XMM6) * 16, r);
}

static void
emit_win64_restore_xmm(codeblock_t *block)
{
    for (int r = REG_XMM6; r <= REG_XMM15; r++)
        host_x86_MOVDQU_XREG_BASE_OFFSET(block, r, REG_RSP, CODEGEN_XMM_SAVE_BASE + (r - REG_XMM6) * 16);
}
#    endif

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
    uint32_t *to_c[2];
    uint8_t  *charge = NULL;
    uint8_t  *skip   = NULL;

    host_x86_MOV32_REG_REG(block, REG_EDI, REG_ECX);
    host_x86_AND32_REG_IMM(block, REG_EDI, 0xfff);
    host_x86_CMP32_REG_IMM(block, REG_EDI, 0x1000 - size);
    to_c[0] = host_x86_JNBE_long(block);
    host_x86_CMP64_REG_IMM(block, REG_RSI, (uint32_t) -1);
    to_c[1] = host_x86_JZ_long(block);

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
        *to_c[c] = (uint32_t) ((uintptr_t) c_path - ((uintptr_t) to_c[c] + 4));
}

/*ea_rule: take the direct load whenever the address is aligned or at most
  0xffc into its page, as the interpreter's geteaw()/geteal() do (eal_r up
  to 0xffc, then the memory macro's test); readmemwl and readmemll charge
  timing_misaligned only on the slow path.*/
static void
build_load_routine(codeblock_t *block, int size, int is_float, int ea_rule, void **slow_out, void **c_path_out)
{
    uint8_t  *branch_offset;
    uint32_t *misaligned_offset = NULL;
    uint32_t *misaligned_slow   = NULL;
    uint8_t  *aligned_offset;
    uint8_t  *c_path;

    /*In - ESI = address
      Out - ECX = data, ESI = abrt*/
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
        misaligned_offset = host_x86_JNBE_long(block);
        *aligned_offset   = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) aligned_offset) - 1;
    } else if (size != 1) {
        host_x86_TEST32_REG_IMM(block, REG_ECX, size - 1);
        misaligned_offset = host_x86_JNZ_long(block);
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

    if (!ea_rule && size != 1 && slow_out) {
        /*Entry for inline slow paths where readlookup2 was already tested:
          In - ECX = address. Dispatches misaligned accesses to the in-page
          fast handler and falls straight through to c_path on TLB misses.*/
        *slow_out = &block_write_data[block_pos];
        host_x86_TEST8_REG_IMM(block, REG_ECX, size - 1);
        misaligned_slow = host_x86_JNZ_long(block);
    }

    *branch_offset = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) branch_offset) - 1;
    if (ea_rule)
        jump_long_here(misaligned_offset);
    c_path = &block_write_data[block_pos];
    if (c_path_out)
        *c_path_out = c_path;
    /*Sync persistent GPRs before C readmem* so MMIO/SMM/debug handlers see
      exact guest EAX/ESP/ESI/EDI. C ABI preserves RBX/R13/R14/R15.*/
    codegen_emit_store_persistent_gprs(block);
    /*Entry RSP%16==8 (after CALL from JIT block); 5 pushes align RSP to 16.
      Live call-volatile XMMs (if any) are saved by the caller's out-of-line
      codegen_mem_slow stub, keeping integer-only page misses zero-overhead.*/
    host_x86_PUSH(block, REG_RAX);
    host_x86_PUSH(block, REG_RDX);
    host_x86_PUSH(block, REG_R8);
    host_x86_PUSH(block, REG_R9);
    host_x86_PUSH(block, REG_R10);
#    if _WIN64
    host_x86_SUB64_REG_IMM(block, REG_RSP, 0x20);
#    else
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
    host_x86_ADD64_REG_IMM(block, REG_RSP, 0x20);
#    endif
    host_x86_POP(block, REG_R10);
    host_x86_POP(block, REG_R9);
    host_x86_POP(block, REG_R8);
    host_x86_POP(block, REG_RDX);
    host_x86_POP(block, REG_RAX);
    host_x86_MOVZX_REG_ABS_32_8(block, REG_ESI, &cpu_state.abrt);
    host_x86_RET(block);

    if (!ea_rule && size != 1) {
        codegen_alloc(block, 0x90);
        jump_long_here(misaligned_offset);
        if (misaligned_slow)
            jump_long_here(misaligned_slow);
        build_load_misaligned(block, size, is_float, c_path);
    }
}

#    if !defined(USE_GDBSTUB)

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
    else if (size == 4)
        host_x86_MOV32_BASE_INDEX_REG(block, REG_R9, REG_R8, REG_ECX);
    else
        host_x86_MOVQ_BASE_INDEX_XREG(block, REG_R9, REG_R8, REG_XMM_TEMP);
    host_x86_XOR32_REG_REG(block, REG_ESI, REG_ESI);
    host_x86_POP(block, REG_R10);
    host_x86_POP(block, REG_R9);
    host_x86_POP(block, REG_R8);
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
build_store_tracked(codeblock_t *block, int size, uint32_t **to_c, uint32_t **to_c_nopop)
{
    uint32_t *done[4];
    uint32_t *marked[2];
    uint32_t *fast_skip[4];
    uint32_t *tier2;
    uint32_t *full_skip;
    uint32_t *add_evict;
#    ifdef CODEGEN_BACKEND_HAS_LINK_SHORT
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
      RSI = page. Tier 1 uses only RSI and R11 (zero pushes/pops).*/
    host_x86_MOV32_REG_REG(block, REG_ESI, REG_EDI);
    host_x86_SHR32_IMM(block, REG_ESI, 12);
    host_x86_MOV64_REG_TABLE_INDEX(block, REG_RSI, REG_R11, page_lookup, REG_RSI);
    host_x86_TEST64_REG(block, REG_RSI, REG_RSI);
    *to_c_nopop = host_x86_JZ_long(block);

    /*A chunk in store_full_mask holds no code and all its bytes are dirty:
      the marking below would change nothing, so only the data is stored.
      R11 = chunk & 63 (0..63 so BT m64, r64 stays inside the qword).*/
    host_x86_MOV32_REG_REG(block, REG_R11, REG_EDI);
    host_x86_SHR32_IMM(block, REG_R11, 6);
    host_x86_AND32_REG_IMM(block, REG_R11, 63);
    host_x86_BT64_BASE_OFFSET_REG(block, REG_RSI, offsetof(page_t, store_full_mask), REG_R11);
    tier2 = host_x86_JNB_long(block);
    host_x86_MOV64_REG_BASE_OFFSET(block, REG_RSI, REG_RSI, offsetof(page_t, mem));
    host_x86_MOV8_ABS_IMM(block, &high_page, 0);
    host_x86_MOV32_REG_REG(block, REG_R11, REG_EDI);
    host_x86_AND32_REG_IMM(block, REG_R11, 0xfff);
    if (size == 1)
        host_x86_MOV8_BASE_INDEX_REG(block, REG_RSI, REG_R11, REG_ECX);
    else if (size == 2)
        host_x86_MOV16_BASE_INDEX_REG(block, REG_RSI, REG_R11, REG_ECX);
    else if (size == 4)
        host_x86_MOV32_BASE_INDEX_REG(block, REG_RSI, REG_R11, REG_ECX);
    else
        host_x86_MOVQ_BASE_INDEX_XREG(block, REG_RSI, REG_R11, REG_XMM_TEMP);
    host_x86_XOR32_REG_REG(block, REG_ESI, REG_ESI);
    host_x86_RET(block);

    /*Tier 2 and dirty-marking path: preserve allocatable R8-R10.*/
    jump_long_here(tier2);
    host_x86_PUSH(block, REG_R8);
    host_x86_PUSH(block, REG_R9);
    host_x86_PUSH(block, REG_R10);
    host_x86_MOV32_REG_REG(block, REG_R10, REG_R11);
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
        host_x86_CMP32_REG_REG(block, REG_R10, REG_ECX);
    } else if (size == 2) {
        host_x86_MOVZX_REG_32_16(block, REG_ECX, REG_ECX);
        host_x86_MOVZX_BASE_INDEX_32_16(block, REG_R10, REG_R9, REG_R8);
        host_x86_CMP32_REG_REG(block, REG_R10, REG_ECX);
    } else if (size == 4) {
        host_x86_MOV32_REG_BASE_INDEX(block, REG_R10, REG_R9, REG_R8);
        host_x86_CMP32_REG_REG(block, REG_R10, REG_ECX);
    } else {
        host_x86_MOV64_REG_BASE_INDEX(block, REG_R10, REG_R9, REG_R8);
        host_x86_MOVQ_REG_XREG(block, REG_RCX, REG_XMM_TEMP);
        host_x86_CMP64_REG_REG(block, REG_R10, REG_RCX);
    }
    done[0] = host_x86_JZ_long(block);
#    ifdef CODEGEN_BACKEND_HAS_LINK_SHORT
    /*A wrap of the link epoch is left to C*/
    host_x86_MOV32_REG_ABS(block, REG_R11, &cpu_state.link_epoch);
    host_x86_CMP32_REG_IMM(block, REG_R11, 0xffffffff);
    to_c[nr_to_c++] = host_x86_JZ_long(block);
#    endif
    if (size == 1)
        host_x86_MOV8_BASE_INDEX_REG(block, REG_R9, REG_R8, REG_ECX);
    else if (size == 2)
        host_x86_MOV16_BASE_INDEX_REG(block, REG_R9, REG_R8, REG_ECX);
    else if (size == 4)
        host_x86_MOV32_BASE_INDEX_REG(block, REG_R9, REG_R8, REG_ECX);
    else
        host_x86_MOVQ_BASE_INDEX_XREG(block, REG_R9, REG_R8, REG_XMM_TEMP);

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

    /*Fast skip for pure immediate/data patches inside a byte-mask code chunk
      (e.g. CODEBLOCK_NO_IMMEDIATES): when this page owns its byte masks, has
      no coarse block in chunk R8, has byte-mask code in chunk R8, and NONE of
      the written bytes R11 overlap byte_code_present_mask[R8], skip setting
      dirty_mask / byte_dirty_mask and evict_list completely.*/
    {
        uint32_t *need_dirty[3];

        host_x86_MOV32_REG_BASE_OFFSET(block, REG_ECX, REG_RSI, offsetof(page_t, byte_masks_own));
        host_x86_TEST8_REG_IMM(block, REG_ECX, 0xff);
        need_dirty[0] = host_x86_JZ_long(block);
        host_x86_MOV64_REG_BASE_OFFSET(block, REG_R9, REG_RSI, offsetof(page_t, code_present_mask));
        host_x86_TEST64_REG(block, REG_R9, REG_R10);
        need_dirty[1] = host_x86_JNZ_long(block);
        host_x86_MOV64_REG_BASE_OFFSET(block, REG_R9, REG_RSI, offsetof(page_t, byte_code_present_mask));
        host_x86_MOV64_REG_BASE_INDEX_SHIFT(block, REG_R9, REG_R9, REG_R8, 3);
        host_x86_TEST64_REG(block, REG_R9, REG_R9);
        need_dirty[2] = host_x86_JZ_long(block); /* pure data chunk: fall through to populate store_fast_mask */
        host_x86_TEST64_REG(block, REG_R9, REG_R11);
        done[3] = host_x86_JZ_long(block);
        for (int c = 0; c < 3; c++)
            jump_long_here(need_dirty[c]);
    }

    host_x86_MOV64_REG_BASE_OFFSET(block, REG_R9, REG_RSI, offsetof(page_t, byte_dirty_mask));
#    ifdef CODEGEN_BACKEND_HAS_LINK_SHORT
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
    /*Entry RSP%16==8; R8-R10 (3 pushes) + RAX/RDX (2 pushes) = 5 pushes -> 16-byte aligned.*/
    host_x86_PUSH(block, REG_RAX);
    host_x86_PUSH(block, REG_RDX);
#        if _WIN64
    host_x86_SUB64_REG_IMM(block, REG_RSP, 0x20);
    host_x86_MOV64_REG_REG(block, REG_RCX, REG_RSI);
#        else
    host_x86_MOV64_REG_REG(block, REG_RDI, REG_RSI);
#        endif
    host_x86_CALL(block, (void *) page_add_to_evict_list);
#        if _WIN64
    host_x86_ADD64_REG_IMM(block, REG_RSP, 0x20);
#        endif
    host_x86_POP(block, REG_RDX);
    host_x86_POP(block, REG_RAX);

    for (int c = 0; c < 4; c++)
        jump_long_here(done[c]);
    host_x86_XOR32_REG_REG(block, REG_ESI, REG_ESI);
    host_x86_POP(block, REG_R10);
    host_x86_POP(block, REG_R9);
    host_x86_POP(block, REG_R8);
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
  Corrupts RSI, R11*/
static void
build_store_misaligned(codeblock_t *block, int size, int is_float, uint8_t *c_path)
{
    uint32_t *to_c[2];
    uint8_t  *charge = NULL;
    uint8_t  *skip   = NULL;

    host_x86_MOV32_REG_REG(block, REG_R11, REG_EDI);
    host_x86_AND32_REG_IMM(block, REG_R11, 0xfff);
    host_x86_CMP32_REG_IMM(block, REG_R11, 0x1000 - size);
    to_c[0] = host_x86_JNBE_long(block);
    host_x86_MOV32_REG_REG(block, REG_ESI, REG_EDI);
    host_x86_SHR32_IMM(block, REG_ESI, 12);
    host_x86_MOV64_REG_IMM(block, REG_R11, (uint64_t) (uintptr_t) writelookup2);
    host_x86_MOV64_REG_BASE_INDEX_SHIFT(block, REG_RSI, REG_R11, REG_RSI, 3);
    host_x86_CMP64_REG_IMM(block, REG_RSI, (uint32_t) -1);
    to_c[1] = host_x86_JZ_long(block);

    host_x86_MOV8_ABS_IMM(block, &high_page, 0);

    if (size != 8) {
        host_x86_MOV64_REG_IMM(block, REG_R11, (uint64_t) (uintptr_t) &cpu_cyrix_alignment);
        host_x86_MOV32_REG_BASE_OFFSET(block, REG_R11, REG_R11, 0);
        host_x86_TEST32_REG(block, REG_R11, REG_R11);
        charge = host_x86_JZ_short(block);
        host_x86_MOV32_REG_REG(block, REG_R11, REG_EDI);
        host_x86_AND32_REG_IMM(block, REG_R11, 7);
        if (size == 2) {
            host_x86_CMP32_REG_IMM(block, REG_R11, 7);
            skip = host_x86_JNZ_short(block);
        } else {
            host_x86_CMP32_REG_IMM(block, REG_R11, 4);
            skip = host_x86_JBE_short(block);
        }
        *charge = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) charge) - 1;
    }
    host_x86_MOV64_REG_IMM(block, REG_R11, (uint64_t) (uintptr_t) &timing_misaligned);
    host_x86_MOV32_REG_BASE_OFFSET(block, REG_R11, REG_R11, 0);
    host_x86_SUB32_ABS_REG(block, &cpu_state._cycles, REG_R11);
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
    uint32_t *misaligned_long = NULL;
    uint8_t  *c_path;
#    if !defined(USE_GDBSTUB)
    uint32_t *misaligned_entry = NULL;
#    endif

    /*In - ECX = data, ESI = address
      Out - ESI = abrt
      Corrupts EDI*/
    host_x86_MOV32_REG_REG(block, REG_EDI, REG_ESI);
    host_x86_SHR32_IMM(block, REG_ESI, 12);
    host_x86_MOV64_REG_IMM(block, REG_R11, (uint64_t) (uintptr_t) writelookup2);
    host_x86_MOV64_REG_BASE_INDEX_SHIFT(block, REG_RSI, REG_R11, REG_RSI, 3);
    if (size != 1) {
        host_x86_TEST32_REG_IMM(block, REG_EDI, size - 1);
        misaligned_long = host_x86_JNZ_long(block);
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
    if ((size <= 4 && !is_float) || (size == 8)) {
        uint32_t *to_c[6];
        uint32_t *to_c_nopop = NULL;
        int       nr_to_c;

        /*The entry a block's store calls once its own writelookup2 test has
          failed, or its address is misaligned: In - EDI = address, ECX or XMM_TEMP = data*/
        if (size == 1)
            codegen_mem_store_byte_tracked = &block_write_data[block_pos];
        else {
            if (size == 2)
                codegen_mem_store_word_tracked = &block_write_data[block_pos];
            else if (size == 4)
                codegen_mem_store_long_tracked = &block_write_data[block_pos];
            else if (!is_float)
                codegen_mem_store_quad_tracked = &block_write_data[block_pos];
            else
                codegen_mem_store_double_tracked = &block_write_data[block_pos];
            host_x86_TEST32_REG_IMM(block, REG_EDI, size - 1);
            misaligned_entry = host_x86_JNZ_long(block);
        }
        *branch_offset = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) branch_offset) - 1;
        nr_to_c = build_store_tracked(block, size, to_c, &to_c_nopop);

        for (int c = 0; c < nr_to_c; c++)
            jump_long_here(to_c[c]);
        host_x86_POP(block, REG_R10);
        host_x86_POP(block, REG_R9);
        host_x86_POP(block, REG_R8);
        jump_long_here(to_c_nopop);
    } else
#    endif
        *branch_offset = (uint8_t) ((uintptr_t) &block_write_data[block_pos] - (uintptr_t) branch_offset) - 1;
    c_path = &block_write_data[block_pos];
    /*Sync persistent GPRs before C writemem* so MMIO/SMM handlers see exact
      guest EAX/ESP/ESI/EDI. C ABI preserves RBX/R13/R14/R15.*/
    codegen_emit_store_persistent_gprs(block);
    /*Entry RSP%16==8 (after CALL from JIT block); 5 pushes align RSP to 16.*/
    host_x86_PUSH(block, REG_RAX);
    host_x86_PUSH(block, REG_RDX);
    host_x86_PUSH(block, REG_R8);
    host_x86_PUSH(block, REG_R9);
    host_x86_PUSH(block, REG_R10);
#    if _WIN64
    host_x86_SUB64_REG_IMM(block, REG_RSP, 0x20);
    if (size == 4 && is_float)
        host_x86_MOVD_REG_XREG(block, REG_EDX, REG_XMM_TEMP); // data
    else if (size == 8)
        host_x86_MOVQ_REG_XREG(block, REG_RDX, REG_XMM_TEMP); // data
    else
        host_x86_MOV32_REG_REG(block, REG_EDX, REG_ECX); // data
    host_x86_MOV32_REG_REG(block, REG_ECX, REG_EDI);     // address
#    else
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
    host_x86_ADD64_REG_IMM(block, REG_RSP, 0x20);
#    endif
    host_x86_POP(block, REG_R10);
    host_x86_POP(block, REG_R9);
    host_x86_POP(block, REG_R8);
    host_x86_POP(block, REG_RDX);
    host_x86_POP(block, REG_RAX);
    host_x86_MOVZX_REG_ABS_32_8(block, REG_ESI, &cpu_state.abrt);
    host_x86_RET(block);

    if (size != 1) {
        /*At most 117 bytes, in one chunk for the short jumps*/
        codegen_alloc(block, 0x90);
        jump_long_here(misaligned_long);
#    if !defined(USE_GDBSTUB)
        if (misaligned_entry)
            jump_long_here(misaligned_entry);
#    endif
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
    int reserve = size + 15;
    if (reserve > (BLOCK_MAX - JMP_LEN_BYTES))
        reserve = BLOCK_MAX - JMP_LEN_BYTES;
    codegen_alloc(block, reserve);
    host_x86_align(block, 16);
    return &block_write_data[block_pos];
}

void
codegen_backend_align(codeblock_t *block, int align)
{
    host_x86_align(block, align);
}

static void
build_loadstore_routines(codeblock_t *block)
{
    codegen_mem_load_byte = routine_start(block, 0xd0);
    build_load_routine(block, 1, 0, 0, NULL, &codegen_mem_load_byte_c_path);
    codegen_mem_load_word = routine_start(block, 0x130);
    build_load_routine(block, 2, 0, 0, &codegen_mem_load_word_slow, &codegen_mem_load_word_c_path);
    codegen_mem_load_long = routine_start(block, 0x130);
    build_load_routine(block, 4, 0, 0, &codegen_mem_load_long_slow, &codegen_mem_load_long_c_path);
    codegen_mem_load_quad = routine_start(block, 0x130);
    build_load_routine(block, 8, 0, 0, &codegen_mem_load_quad_slow, &codegen_mem_load_quad_c_path);
    codegen_mem_load_single = routine_start(block, 0x130);
    build_load_routine(block, 4, 1, 0, &codegen_mem_load_single_slow, &codegen_mem_load_single_c_path);
    codegen_mem_load_double = routine_start(block, 0x130);
    build_load_routine(block, 8, 1, 0, &codegen_mem_load_double_slow, &codegen_mem_load_double_c_path);
    codegen_mem_load_word_ea = routine_start(block, 0xd0);
    build_load_routine(block, 2, 0, 1, NULL, NULL);
    codegen_mem_load_long_ea = routine_start(block, 0xd0);
    build_load_routine(block, 4, 0, 1, NULL, NULL);

    codegen_mem_store_byte = routine_start(block, 0xd0);
    build_store_routine(block, 1, 0);
    codegen_mem_store_word = routine_start(block, 0x140);
    build_store_routine(block, 2, 0);
    codegen_mem_store_long = routine_start(block, 0x140);
    build_store_routine(block, 4, 0);
    codegen_mem_store_quad = routine_start(block, 0x140);
    build_store_routine(block, 8, 0);
    codegen_mem_store_single = routine_start(block, 0x140);
    build_store_routine(block, 4, 1);
    codegen_mem_store_double = routine_start(block, 0x140);
    build_store_routine(block, 8, 1);
    void *const late[LATE_ROUTINES] = {
        codegen_mem_load_byte, codegen_mem_load_word, codegen_mem_load_long, codegen_mem_load_quad,
        codegen_mem_load_single, codegen_mem_load_double, codegen_mem_store_byte, codegen_mem_store_word,
        codegen_mem_store_long, codegen_mem_store_quad, codegen_mem_store_single, codegen_mem_store_double
    };

    codegen_late_routines_init(block, late);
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

    entry = routine_start(block, 0xe0);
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
    codegen_emit_store_persistent_gprs(block);
    /*Entry RSP%16==8; 5 pushes (RAX, RDX, R8-R10) align RSP to 16 and preserve
      all allocatable caller-saved GPRs for the lazy-writeback fault stub.*/
    host_x86_PUSH(block, REG_RAX);
    host_x86_PUSH(block, REG_RDX);
    host_x86_PUSH(block, REG_R8);
    host_x86_PUSH(block, REG_R9);
    host_x86_PUSH(block, REG_R10);
#    if _WIN64
    host_x86_SUB64_REG_IMM(block, REG_RSP, 0x20);
    host_x86_XOR32_REG_REG(block, REG_ECX, REG_ECX);
    host_x86_XOR32_REG_REG(block, REG_EDX, REG_EDX);
#    else
    host_x86_XOR32_REG_REG(block, REG_EDI, REG_EDI);
    host_x86_XOR32_REG_REG(block, REG_ESI, REG_ESI);
#    endif
    host_x86_CALL(block, (kind == LATE_DS) ? (void *) x86gpf : (void *) x86ss);
#    if _WIN64
    host_x86_ADD64_REG_IMM(block, REG_RSP, 0x20);
#    endif
    host_x86_POP(block, REG_R10);
    host_x86_POP(block, REG_R9);
    host_x86_POP(block, REG_R8);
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

/*Compute max_elems = (CYCLES - END < 0) ? 1 : ((CYCLES - END) / ELEMCYC) + 1
  and store at [RSP + 0x18]. Clobbers RAX and RDX.*/
static void
rx_calc_max_elems(codeblock_t *block)
{
    int32_t *neg;
    int32_t *done;

    rx_rr(block, 0, 0, 0x89, RX_CYCLES, REG_RAX);
    rx_rr(block, 0, 0, 0x29, RX_END, REG_RAX);
    neg = rx_jcc(block, RX_CC_S);
    rx_rr(block, 0, 0, 0x31, REG_RDX, REG_RDX);
    rx_rr(block, 0, 0, 0xf7, 6, RX_ELEMCYC); /*DIV ELEMCYC*/
    rx_alu_ri(block, 0, 0, REG_RAX, 1);
    done = rx_jmp(block);
    rx_patch(neg, rx_here());
    rx_mov_ri(block, REG_RAX, 1);
    rx_patch(done, rx_here());
    host_x86_MOV32_BASE_OFFSET_REG(block, REG_RSP, 0x18, REG_EAX);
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

    /*Precompute remaining element budget for the cycle limit once before the
      page loop (avoiding a 25-cycle hardware DIV on every 4 KB page).*/
    rx_calc_max_elems(block);

    /*Top of the loop*/
    loop = rx_here();
    rx_rr(block, 0, 0, 0x85, RX_CNT, RX_CNT);
    to_done = rx_jcc(block, RX_CC_Z);
    rx_rr(block, 0, 0, 0x85, RX_SLOW, RX_SLOW);
    slow[nr_slow++] = rx_jcc(block, RX_CC_NZ);

    /*EAX = run length, first limited to the precomputed cycle budget*/
    host_x86_MOV32_REG_BASE_OFFSET(block, REG_EAX, REG_RSP, 0x18);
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
    host_x86_MOV32_REG_BASE_OFFSET(block, REG_ECX, REG_RSP, 0x18);
    host_x86_SUB32_REG_REG(block, REG_ECX, REG_EAX);
    host_x86_MOV32_BASE_OFFSET_REG(block, REG_RSP, 0x18, REG_ECX);
    rx_rr(block, 0, 0, 0x89, REG_RAX, REG_RCX);
    rx_rr(block, 0, 0, 0x0faf, REG_RCX, RX_STEP); /*IMUL ECX, STEP*/
    rx_step_offset(block, RX_DST, REG_RCX, a32);
    if (!is_stos)
        rx_step_offset(block, RX_SRC, REG_RCX, a32);
    rx_rr(block, 0, 0, 0x89, REG_RAX, REG_RCX);
    rx_rr(block, 0, 0, 0x0faf, REG_RCX, RX_ELEMCYC);
    rx_rr(block, 0, 0, 0x29, REG_RCX, RX_CYCLES);

    /*Copy ECX elements; skip STD/CLD completely on the common forward path (DF == 0)*/
    rx_rr(block, 0, 0, 0x89, REG_RAX, REG_RCX);
    if (is_stos) {
        if (size == 1)
            rx_rm(block, 0, 0, 0x0fb6, REG_RAX, REG_RBP, rx_state(&AL));
        else if (size == 2)
            rx_rm(block, 0, 0, 0x0fb7, REG_RAX, REG_RBP, rx_state(&AX));
        else
            rx_rm(block, 0, 0, 0x8b, REG_RAX, REG_RBP, rx_state(&EAX));
    }
    {
        static const uint8_t movs[3][3] = { { 0xf3, 0xa4 }, { 0x66, 0xf3, 0xa5 }, { 0xf3, 0xa5 } };
        static const uint8_t stos[3][3] = { { 0xf3, 0xaa }, { 0x66, 0xf3, 0xab }, { 0xf3, 0xab } };
        static const uint8_t std        = 0xfd;
        static const uint8_t cld        = 0xfc;
        const uint8_t       *ins_bytes  = is_stos ? stos[shift] : movs[shift];
        const int            ins_len    = (shift == 1) ? 3 : 2;

        rx_rr(block, 0, 0, 0x85, RX_STEP, RX_STEP);
        branch = rx_jcc(block, RX_CC_S);
        rx_bytes(block, ins_bytes, ins_len);
        branch2 = rx_jmp(block);
        rx_patch(branch, rx_here());
        rx_bytes(block, &std, 1);
        rx_bytes(block, ins_bytes, ins_len);
        rx_bytes(block, &cld, 1);
        rx_patch(branch2, rx_here());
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
    emit_save_volatile_xmm(block);
    rx_rr(block, 0, 0, 0xff, 2, REG_RAX); /*CALL RAX*/
    emit_restore_volatile_xmm(block);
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
    rx_calc_max_elems(block);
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

_Static_assert(offsetof(cpu_events_t, link_stop) == offsetof(cpu_events_t, irq) + 1 && !(offsetof(cpu_events_t, irq) & 3),
               "irq and link_stop are loaded as one word");
_Static_assert(offsetof(cpu_events_t, throttle_run) == offsetof(cpu_events_t, stpclk) + 4,
               "stpclk and throttle_run are tested as one quadword");
_Static_assert(offsetof(cpu_state_t, _smi_line) == offsetof(cpu_state_t, abrt) + 1
                   && offsetof(cpu_state_t, _cycles) == offsetof(cpu_state_t, abrt) + 2
                   && !((offsetof(cpu_state_t, abrt) - 2) & 3),
               "abrt and smi_line are loaded as one word immediately before _cycles");
_Static_assert(offsetof(cpu_state_t, flags) == offsetof(cpu_state_t, CR0) + 4
                   && !(offsetof(cpu_state_t, CR0) & 7),
               "CR0 and flags stay 8-byte aligned for cross-arch layout invariants");
_Static_assert(offsetof(cpu_state_t, ST) + sizeof(((cpu_state_t *) 0)->ST) <= 256,
               "Hot scalar fields, CS/DS/SS, and ST[0..7] must stay within RBP + [-128, +127]");
_Static_assert(offsetof(codegen_link_slot_t, exit_pc) == 0 && offsetof(codegen_link_slot_t, exit_cs) == 4
                   && sizeof(codegen_link_slot_t) == 64
                   && offsetof(codegen_link_set_t, keys) == 8
                   && offsetof(codegen_link_set_t, e) == 64
                   && sizeof(codegen_link_set_t) == 512,
               "slim 64-byte link slots and 512-byte 7-way packed-key link sets");
_Static_assert(offsetof(cpu_state_t, pc) < 256,
               "cpu_state.pc must stay within RBP + disp8 for inline MRU compare");
_Static_assert(CODEGEN_LINK_SET_ONE >= CODEGEN_LINK_SETS, "the set lookup takes CODEGEN_LINK_SET_ONE for no set");
_Static_assert(offsetof(codeblock_t, runs_left) == offsetof(codeblock_t, used) + 1,
               "used and runs_left are loaded as one word");
_Static_assert(offsetof(cpu_events_t, flush_pending) == offsetof(cpu_events_t, was_reset) + 4
                   && offsetof(cpu_events_t, ne) == offsetof(cpu_events_t, init) + 4
                   && offsetof(cpu_events_t, override_dynarec) == offsetof(cpu_events_t, force_interpreter) + 4
                   && offsetof(cpu_events_t, throttle_run) == offsetof(cpu_events_t, stpclk) + 4,
               "the event flags are read as quadwords of two adjacent fields");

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

/*Jumped to from the end of a block, with RAX = the exit's slot and
  RBP = &cpu_state + 128. Repeats what exec386_dynarec() and
  exec386_dynarec_dyn() do between that block and the next one, assuming
  nothing in that stretch has anything to do: if any check fails it leaves
  to C exactly as the block's own epilogue did, before any store. On a hit
  it does the stores the C loop would have done and jumps straight to the
  next block's link entry, which runs on the frame this block's prologue built.

  Every other register is free: the block has written every guest register
  back, and a miss restores the saved ones from the frame. All branches are
  rel32, so the routine may run across code chunks.*/
static void
build_link_routine(codeblock_t *block)
{
    static const uint8_t jmp_r11[3]     = { 0x41, 0xff, 0xe3 };       /*JMP R11*/
    static const uint8_t load_xlat[4]   = { 0x49, 0x8b, 0x14, 0xd3 }; /*MOV RDX, [R11 + RDX*8]*/
    static const uint8_t load_hash32[4] = { 0x41, 0x8b, 0x14, 0x93 }; /*MOV EDX, [R11 + RDX*4]*/
    int32_t *miss[LINK_MAX_MISS];
    int      nr_miss = 0;
    int32_t *nmi_set;
    int32_t *nmi_ok;
    int32_t *irq_ok;
    int32_t *used_set;
    int32_t *uncached;
    int32_t *no_paging;
    int32_t *cached;
    int32_t *two_page;
    int32_t *one_page;
    int32_t *byte_mask;
    int32_t *no_paging_2;
    int32_t *chk_none;
    int32_t *no_set;
    int32_t *no_entry;
    void    *nmi_done;
    void    *irq_done;
    void    *xlat_done;
    void    *two_page_done;
    void    *xlat_2_done;
    void    *miss_dest;
    void    *hit_jump;
    int32_t *key_miss[2];
    void    *key_done;

    /*Start in a fresh chunk, so the hit path has no chunk-linking jumps*/
    codegen_alloc(block, BLOCK_MAX - JMP_LEN_BYTES);
    codegen_link_rout = rx_here();
    /*Store persistent GPRs before clobbering RBX/R13/R14/R15; RAX holds slot.*/
    codegen_emit_store_persistent_gprs(block);
#        ifdef CODEGEN_PROFILE
    rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &codegen_profile.link_entries);
    rx_rm(block, 0, 1, 0xff, 0, REG_R9, 0); /*INC qword [R9]*/
#        endif

    /*RAX = the exit's primary slot (kept unchanged for miss return).
      RBX = the matched record (primary slot, set->e[n], or codegen_link_targets[idx]).
      R15 = its entry; ESI = cs + pc*/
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

    /*Target not freed or changed since the slot was filled. RDI = it*/
    rx_rm(block, 0, 1, 0x8b, REG_RDI, REG_RBX, LINK_SLOT(block));
    rx_rm(block, 0, 0, 0x8b, REG_R9, REG_RDI, LINK_BLOCK(link_gen));
    rx_rm(block, 0, 0, 0x3b, REG_R9, REG_RBX, LINK_SLOT(gen));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);

    /*Nothing pending for the loop, and the loop would pick the recompiler.*/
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

    /*Trap flag, link_stop, and an interrupt the loop would take.*/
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

    /*Status and FPU rounding as when the slot was filled, compared as one word.*/
    lx_abs(block, 0, 0, 0x0fb7, REG_R9, &cpu_cur_status);
    rx_rm(block, 0, 0, 0x0fb7, REG_R12, REG_RBP, rx_state(&cpu_state.npxc));
    rx_alu_ri(block, 0, 4, REG_R12, 0x0f00);
    rx_shift_ri(block, 4, REG_R12, 16);
    rx_rr(block, 0, 0, 0x09, REG_R12, REG_R9);                    /*OR R9D, R12D*/
    rx_rm(block, 0, 0, 0x33, REG_R9, REG_RBX, LINK_SLOT(status)); /*XOR R9D, status | npxc << 16*/
    rx_test_ri(block, REG_R9, ~(uint32_t) (CPU_STATUS_FPU_PC24 | CPU_STATUS_FPU_RC_NZ));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);

    /*Consolidated slice, timer_target, and update_tsc() guard: direct_limit is
      computed before entering compiled code and set to INT32_MAX by update_tsc(),
      timer_target changes, or any async event. Slot already matched, so return
      NULL via codegen_exit_rout instead of invoking codegen_link_patch().*/
    rx_rm(block, 0, 0, 0x8b, REG_R14, REG_RBP, rx_state(&cpu_state._cycles));
    lx_abs(block, 0, 0, 0x3b, REG_R14, (void *) &cpu_events.direct_limit);
    rx_patch(rx_jcc(block, LX_CC_LE), codegen_exit_rout_no_sync);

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

    /*_mem_exec[phys_page >> MEM_GRANULARITY_BITS] != NULL*/
    rx_rr(block, 0, 0, 0x89, REG_R12, REG_RDX); /*MOV EDX, R12D*/
    rx_shift_ri(block, 5, REG_RDX, MEM_GRANULARITY_BITS);
    rx_mov_ri64(block, REG_R11, (uint64_t) (uintptr_t) _mem_exec);
    rx_bytes(block, load_xlat, 4); /*MOV RDX, [R11 + RDX*8]*/
    rx_rr(block, 0, 1, 0x85, REG_RDX, REG_RDX);
    miss[nr_miss++] = rx_jcc(block, RX_CC_Z);

    /*codeblock_hash[slot->hash_idx] == slot->block_nr*/
    rx_rm(block, 0, 0, 0x8b, REG_RDX, REG_RBX, LINK_SLOT(hash_idx));
    rx_mov_ri64(block, REG_R11, (uint64_t) (uintptr_t) codeblock_hash);
    rx_bytes(block, load_hash32, 4); /*MOV EDX, [R11 + RDX*4]*/
    rx_rm(block, 0, 0, 0x3b, REG_RDX, REG_RBX, LINK_SLOT(block_nr));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);

    /*Dirty mask and page_mask read directly from RDI (target block, already in L1)*/
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RDI, LINK_BLOCK(dirty_mask));
    rx_rm(block, 0, 1, 0x8b, REG_RDX, REG_RDX, 0);
    rx_rm(block, 0, 1, 0x85, REG_RDX, REG_RDI, LINK_BLOCK(page_mask));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    /*Checked target dirty words*/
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

    /*Every check passed: minimal state updates, then jump to next block*/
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
#        ifdef CODEGEN_PROFILE
    rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &codegen_profile.blocks_executed);
    rx_rm(block, 0, 1, 0xff, 0, REG_R9, 0); /*INC qword [R9]*/
    rx_rm(block, 0, 0, 0x0fb6, REG_R10, REG_RDI, offsetof(codeblock_t, ins));
    rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &codegen_profile.guest_insns_executed);
    rx_rm(block, 0, 1, 0x01, REG_R10, REG_R9, 0); /*ADD qword [R9], R10*/
#        endif
    rx_rm(block, 0, 0, 0x0fb7, REG_RDX, REG_RDI, LINK_BLOCK(used)); /*MOVZX EDX, used and runs_left*/
    rx_alu_ri(block, 0, 7, REG_RDX, 1);
    used_set = rx_jcc(block, RX_CC_NZ);
    hit_jump = rx_here();
    rx_rr(block, 0, 1, 0x89, REG_R15, REG_R11); /*MOV R11, R15*/
    codegen_emit_load_persistent_gprs(block);
    rx_bytes(block, jmp_r11, 3);

    /*Miss: the block's own epilogue, RAX still the primary slot*/
    miss_dest = rx_here();
#        ifdef CODEGEN_PROFILE
    rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &codegen_profile.link_misses);
    rx_rm(block, 0, 1, 0xff, 0, REG_R9, 0); /*INC qword [R9]*/
#        endif
#        ifdef _WIN64
    emit_win64_restore_xmm(block);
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

    /*nmi set: miss if nmi_mask, or bit 1, and nmi_enable too. R9 = nmi*/
    rx_patch(nmi_set, rx_here());
    rx_alu_ri(block, 0, 4, REG_R9, 2);
    lx_abs(block, 0, 0, 0x0b, REG_R9, &nmi_mask);
    nmi_ok = rx_jcc(block, RX_CC_Z);
    rx_patch(nmi_ok, nmi_done);
    lx_abs(block, 0, 0, 0x8b, REG_R9, &nmi_enable);
    rx_rr(block, 0, 0, 0x85, REG_R9, REG_R9);
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_patch(rx_jmp(block), nmi_done);

    /*used or runs_left to change: RDI = the target block*/
    rx_patch(used_set, rx_here());
    rx_mov_ri(block, REG_RCX, 1);
    rx_rm(block, 0, 0, 0x88, REG_RCX, REG_RDI, LINK_BLOCK(used)); /*MOV block->used, CL*/
    rx_rm(block, 0, 0, 0xd0, 5, REG_RDI, LINK_BLOCK(runs_left)); /*SHR byte, 1*/
    rx_patch(rx_jmp(block), hit_jump);

    /*get_phys() cache miss: translate through readlookup2[ESI >> 12] or rammask*/
    rx_patch(uncached, rx_here());
    rx_rr(block, 0, 0, 0x85, REG_R9, REG_R9);
    no_paging = rx_jcc(block, RX_CC_NS);
    rx_rr(block, 0, 0, 0x89, REG_RSI, REG_RDX); /*MOV EDX, ESI*/
    rx_shift_ri(block, 5, REG_RDX, 12);         /*SHR EDX, 12*/
    rx_mov_ri64(block, REG_R11, (uint64_t) (uintptr_t) readlookup2);
    rx_bytes(block, load_xlat, 4);              /*MOV RDX, [R11 + RDX*8]*/
    rx_rm(block, 0, 1, 0x3b, REG_RDX, REG_RBX, LINK_SLOT(xlat_val));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_patch(rx_jmp(block), xlat_done);
    rx_patch(no_paging, rx_here());
    lx_abs(block, 0, 0, 0x8b, REG_RDX, &rammask);
    rx_rm(block, 0, 0, 0x3b, REG_RDX, REG_RBX, LINK_SLOT(rammask));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_patch(rx_jmp(block), xlat_done);

    /*Target spans two pages: check dirty_mask2 and second-page translation*/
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

    /*Zero-copy 7-way packed-key set lookup, falling back to the global
      codegen_link_targets[] table on set miss:
      ECX = pc, EDX = CS base, RBX = RAX = primary slot, ESI = cs + pc.
      Searches set->keys[0..6] (all in one 64-byte cache line) and points
      RBX directly at &set->e[n] without copying any bytes. RAX remains
      the primary slot so a later miss returns it unchanged.*/
    rx_patch(key_miss[0], rx_here());
    rx_patch(key_miss[1], rx_here());
    /*R8 = pc | (cs << 32)*/
    rx_rr(block, 0, 1, 0x89, REG_RDX, REG_R8); /*MOV R8, RDX*/
    host_x86_SHL64_IMM(block, REG_R8, 32);
    rx_rr(block, 0, 1, 0x09, REG_RCX, REG_R8); /*OR R8, RCX*/
    /*R9 = site * 2 = ((RBX - codegen_link_slots) >> 6) << 1*/
    rx_rr(block, 0, 1, 0x89, REG_RBX, REG_R9);
    rx_mov_ri64(block, REG_R10, (uint64_t) (uintptr_t) codegen_link_slots);
    rx_rr(block, 0, 1, 0x29, REG_R10, REG_R9); /*SUB R9, R10*/
    host_x86_SHR64_IMM(block, REG_R9, 6);
    rx_shift_ri(block, 4, REG_R9, 1); /*SHL R9D, 1 (uint16_t byte offset)*/
    rx_mov_ri64(block, REG_R11, (uint64_t) (uintptr_t) codegen_link_site_set);
    host_x86_MOVZX_BASE_INDEX_32_16(block, REG_R9, REG_R11, REG_R9);
    rx_rr(block, 0, 0, 0x89, REG_R9, REG_R10); /*MOV R10D, R9D*/
    rx_alu_ri(block, 0, 5, REG_R10, 1);
    rx_alu_ri(block, 0, 7, REG_R10, CODEGEN_LINK_SETS - 2);
    no_set = rx_jcc(block, RX_CC_A);
    /*RDI = &codegen_link_sets[set_id] = base + (set_id << 9)*/
    rx_shift_ri(block, 4, REG_R9, 9);
    rx_mov_ri64(block, REG_RDI, (uint64_t) (uintptr_t) codegen_link_sets);
    rx_rr(block, 0, 1, 0x01, REG_R9, REG_RDI); /*ADD RDI, R9*/
    /*Branchless 7-way key compare in one cache line -> ECX = matched way (0..6) or 7*/
    rx_mov_ri(block, REG_RCX, CODEGEN_LINK_SET_WAYS);
    for (int n = 0; n < CODEGEN_LINK_SET_WAYS; n++) {
        rx_mov_ri(block, REG_R10, (uint32_t) n);
        rx_rm(block, 0, 1, 0x3b, REG_R8, REG_RDI, (int32_t) offsetof(codegen_link_set_t, keys[n]));
        rx_rr(block, 0, 0, 0x0f44, REG_RCX, REG_R10); /*CMOVE ECX, R10D*/
    }
    rx_alu_ri(block, 0, 7, REG_RCX, CODEGEN_LINK_SET_WAYS);
    no_entry = rx_jcc(block, RX_CC_Z);
    /*RBX = &set->e[ECX] = RDI + 64 + (ECX << 6)*/
    rx_shift_ri(block, 4, REG_RCX, 6);
    rx_alu_ri(block, 0, 0, REG_RCX, (uint32_t) offsetof(codegen_link_set_t, e[0]));
    rx_rr(block, 0, 1, 0x89, REG_RDI, REG_RBX); /*MOV RBX, RDI*/
    rx_rr(block, 0, 1, 0x01, REG_RCX, REG_RBX); /*ADD RBX, RCX*/
    rx_patch(rx_jmp(block), key_done);

    /*Shared target table fallback: &codegen_link_targets[CODEGEN_LINK_TARGET(ESI)]
      sizeof(codegen_link_slot_t) == 64, so index << 6.*/
    rx_patch(no_set, rx_here());
    rx_patch(no_entry, rx_here());
    rx_rr(block, 0, 0, 0x89, REG_RSI, REG_R9); /*MOV R9D, ESI*/
    rx_shift_ri(block, 5, REG_R9, 12);
    rx_rr(block, 0, 0, 0x31, REG_RSI, REG_R9); /*XOR R9D, ESI*/
    rx_alu_ri(block, 0, 4, REG_R9, CODEGEN_LINK_TARGETS - 1);
    rx_shift_ri(block, 4, REG_R9, 6);
    rx_mov_ri64(block, REG_R11, (uint64_t) (uintptr_t) codegen_link_targets);
    rx_rr(block, 0, 1, 0x01, REG_R11, REG_R9); /*ADD R9, R11*/
    rx_rm(block, 0, 1, 0x3b, REG_R8, REG_R9, LINK_SLOT(exit_pc));
    miss[nr_miss++] = rx_jcc(block, RX_CC_NZ);
    rx_rr(block, 0, 1, 0x89, REG_R9, REG_RBX); /*MOV RBX, R9*/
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

    codegen_gpf_rout = routine_start(block, 0x100);
    codegen_emit_store_persistent_gprs(block);
#    if _WIN64
    host_x86_XOR32_REG_REG(block, REG_ECX, REG_ECX);
    host_x86_XOR32_REG_REG(block, REG_EDX, REG_EDX);
#    else
    host_x86_XOR32_REG_REG(block, REG_EDI, REG_EDI);
    host_x86_XOR32_REG_REG(block, REG_ESI, REG_ESI);
#    endif
    host_x86_CALL(block, (void *) x86gpf);
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_exit_rout_no_sync = &block_write_data[block_pos];
    host_x86_XOR32_REG_REG(block, REG_EAX, REG_EAX);
    uint32_t *gpf_to_ret = host_x86_JMP_long(block);
#    else
    uint32_t *gpf_to_ret = host_x86_JMP_long(block);
#    endif
    codegen_exit_rout = &block_write_data[block_pos];
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    /*No slots: a block leaving from here is never linked*/
    host_x86_XOR32_REG_REG(block, REG_EAX, REG_EAX);
    codegen_exit_rout_keep_rax = &block_write_data[block_pos];
#    endif
    codegen_emit_store_persistent_gprs(block);
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    codegen_exit_rout_already_stored = &block_write_data[block_pos];
#    endif
    *gpf_to_ret = (uint32_t) ((uintptr_t) &block_write_data[block_pos] - ((uintptr_t) gpf_to_ret + 4));
#ifdef _WIN64
    /* XMM6-XMM15 hold guest FPU/MMX values in blocks, and the Windows
       x64 ABI makes them the caller's: put back what the caller had. */
    emit_win64_restore_xmm(block);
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
    codegen_emit_store_persistent_gprs(block);
#    if _WIN64
    host_x86_XOR32_REG_REG(block, REG_ECX, REG_ECX);
    host_x86_XOR32_REG_REG(block, REG_EDX, REG_EDX);
#    else
    host_x86_XOR32_REG_REG(block, REG_EDI, REG_EDI);
    host_x86_XOR32_REG_REG(block, REG_ESI, REG_ESI);
#    endif
    host_x86_CALL(block, (void *) x86ss);
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    host_x86_JMP(block, codegen_exit_rout_no_sync);
#    else
    host_x86_JMP(block, codegen_exit_rout_already_stored);
#    endif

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
#    endif

    {
        uint32_t max_leaf = 0, eax = 0, ebx = 0, ecx = 0, edx = 0;
#    ifdef _MSC_VER
        int regs[4];
        __cpuid(regs, 0);
        max_leaf = (uint32_t) regs[0];
        __cpuid(regs, 1);
        ecx = (uint32_t) regs[2];
#    else
        __asm__ volatile("cpuid"
                         : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx));
        max_leaf = eax;
        eax = 1;
        __asm__ volatile("cpuid"
                         : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx));
#    endif
        codegen_x86_64_has_sse3  = (ecx & (1u << 0)) ? 1 : 0;
        codegen_x86_64_has_ssse3 = (ecx & (1u << 9)) ? 1 : 0;
        codegen_x86_64_has_sse41 = (ecx & (1u << 19)) ? 1 : 0;
        codegen_x86_64_has_avx   = 0;
        codegen_x86_64_has_fma   = 0;
        codegen_x86_64_has_bmi2  = 0;
        if ((ecx & ((1u << 27) | (1u << 28))) == ((1u << 27) | (1u << 28))) {
            uint32_t xcr0_lo = 0, xcr0_hi = 0;
#    ifdef _MSC_VER
            xcr0_lo = (uint32_t) _xgetbv(0);
            (void) xcr0_hi;
#    else
            __asm__ volatile("xgetbv"
                             : "=a"(xcr0_lo), "=d"(xcr0_hi)
                             : "c"(0));
#    endif
            if ((xcr0_lo & 0x6u) == 0x6u) {
                codegen_x86_64_has_avx = 1;
                if (ecx & (1u << 12))
                    codegen_x86_64_has_fma = 1;
            }
        }
        if (max_leaf >= 7) {
            uint32_t eax7 = 7, ebx7 = 0, ecx7 = 0, edx7 = 0;
#    ifdef _MSC_VER
            int regs7[4];
            __cpuidex(regs7, 7, 0);
            ebx7 = (uint32_t) regs7[1];
#    else
            __asm__ volatile("cpuid"
                             : "+a"(eax7), "=b"(ebx7), "+c"(ecx7), "=d"(edx7));
#    endif
            codegen_x86_64_has_bmi2 = (ebx7 & (1u << 8)) ? 1 : 0;
        }
    }

    /* Shared cold trampoline saving call-volatile XMMs around a memory slow-path
       routine call (target in R11). Stack enters 8 mod 16 from caller CALL;
       SUB RSP, frame (120 on SysV = 15*8, 40 on Win64 = 5*8) leaves RSP 0 mod 16
       so CALL R11 enters the memory routine with RSP 8 mod 16, matching a direct
       CALL from the block body. */
    codegen_mem_call_save_xmm = routine_start(block, 0x140);
    {
#    ifdef _WIN64
        const int max_xmm = REG_XMM5;
        const int frame   = 5 * 8;
#    else
        const int max_xmm = REG_XMM15;
        const int frame   = 15 * 8;
#    endif
        static const uint8_t call_r11[3] = { 0x41, 0xff, 0xd3 }; /* CALL R11 */

        host_x86_SUB64_REG_IMM(block, REG_RSP, frame);
        for (int r = REG_XMM1; r <= max_xmm; r++)
            host_x86_MOVQ_BASE_OFFSET_XREG(block, REG_RSP, (r - REG_XMM1) * 8, r);
        rx_bytes(block, call_r11, 3);
        for (int r = REG_XMM1; r <= max_xmm; r++)
            host_x86_MOVQ_XREG_BASE_OFFSET(block, r, REG_RSP, (r - REG_XMM1) * 8);
        host_x86_ADD64_REG_IMM(block, REG_RSP, frame);
        host_x86_RET(block);
    }

    /* Out-of-line floor (RC=1) / ceil (RC=2) double-to-int conversion helpers:
       input XMM0 = value, ESI = new_fp_control & 0x6000; output ESI/RSI. */
    for (int is_64 = 0; is_64 < 2; is_64++) {
        void *entry = routine_start(block, 0x60);
        if (is_64)
            codegen_cvtsd2si_rc12_64 = entry;
        else
            codegen_cvtsd2si_rc12_32 = entry;

        if (codegen_x86_64_has_sse41) {
            uint32_t *not_floor;

            host_x86_CMP32_REG_IMM(block, REG_ESI, 0x2000);
            not_floor = host_x86_JNZ_long(block);
            host_x86_ROUNDSD_XREG_XREG_IMM(block, REG_XMM_TEMP, REG_XMM_TEMP, 0x09);
            if (is_64)
                host_x86_CVTSD2SI_REG64_XREG(block, REG_RSI, REG_XMM_TEMP);
            else
                host_x86_CVTSD2SI_REG_XREG(block, REG_ESI, REG_XMM_TEMP);
            host_x86_RET(block);

            *not_floor = (uint32_t) ((uintptr_t) &block_write_data[block_pos] - ((uintptr_t) not_floor + 4));
            host_x86_ROUNDSD_XREG_XREG_IMM(block, REG_XMM_TEMP, REG_XMM_TEMP, 0x0a);
            if (is_64)
                host_x86_CVTSD2SI_REG64_XREG(block, REG_RSI, REG_XMM_TEMP);
            else
                host_x86_CVTSD2SI_REG_XREG(block, REG_ESI, REG_XMM_TEMP);
            host_x86_RET(block);
        } else {
            host_x86_LDMXCSR(block, &cpu_state.new_fp_control);
            if (is_64)
                host_x86_CVTSD2SI_REG64_XREG(block, REG_RSI, REG_XMM_TEMP);
            else
                host_x86_CVTSD2SI_REG_XREG(block, REG_ESI, REG_XMM_TEMP);
            host_x86_LDMXCSR(block, &cpu_state.old_fp_control);
            host_x86_RET(block);
        }
    }

    block_write_data = NULL;

    asm(
        "stmxcsr %0\n"
        : "=m"(cpu_state.old_fp_control));
    cpu_state.trunc_fp_control = cpu_state.old_fp_control | 0x6000;
}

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

    /*Keep the entire entry check in one allocator chunk so all patchable
      version-miss branches stay contiguous.*/
    codegen_alloc(block, 48 + c->nr * 32);
    lx_abs(block, 0, 1, 0x8b, REG_R8, c->exec_slot);
    rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) c->exec);
    rx_rr(block, 0, 1, 0x39, REG_R9, REG_R8); /*CMP R8, R9*/
    rx_patch(rx_jcc(block, RX_CC_NZ), codegen_exit_rout);
    /*Chained sibling entry: caller already verified R8 == c->exec.*/
    if (c->chain_entry_out)
        *c->chain_entry_out = rx_here();
    rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) c->chk);
    for (int n = 0; n < c->nr; n++) {
        int32_t *jm;

        rx_rm(block, 0, 1, 0x8b, REG_RAX, REG_R8, (int32_t) (c->offset + c->word[n] * 8));
        rx_rm(block, 0, 1, 0x33, REG_RAX, REG_R9, n * 16);     /*XOR RAX, the bytes*/
        rx_rm(block, 0, 1, 0x85, REG_RAX, REG_R9, n * 16 + 8); /*TEST RAX, the mask*/
        jm = rx_jcc(block, RX_CC_NZ);
        rx_patch(jm, codegen_exit_rout);
        if (c->miss_jmps)
            c->miss_jmps[n] = jm;
    }
}
#    endif

void
codegen_backend_prologue(codeblock_t *block)
{
    block_pos = BLOCK_START; /*Entry code*/
    codegen_mem_slow_reset();
#    ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
    codegen_direct_stubs_reset();
#    endif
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
    emit_win64_save_xmm(block);
#else
    host_x86_SUB64_REG_IMM(block, REG_RSP, 0x48);
#endif
    /* RBP is preserved across linked block transitions (codegen_link_rout uses
       it as &cpu_state + 128), and RBX/R13/R14/R15 hold persistent guest
       EAX/ESP/ESI/EDI across direct/IBTB links. Initialize them once before
       the link entry and pad with multi-byte NOPs to CODEGEN_LINK_ENTRY_OFFSET. */
    host_x86_MOV64_REG_IMM(block, REG_RBP, ((uintptr_t) &cpu_state) + 128);
    codegen_emit_load_persistent_gprs(block);
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    if (block_pos > BLOCK_START + CODEGEN_LINK_ENTRY_OFFSET)
        fatal("codegen_backend_prologue - link entry overflow at %i\n", block_pos);
    host_x86_NOP_pad(block, (BLOCK_START + CODEGEN_LINK_ENTRY_OFFSET) - block_pos);
    if (block_pos != BLOCK_START + CODEGEN_LINK_ENTRY_OFFSET)
        fatal("codegen_backend_prologue - link entry at %i\n", block_pos);
    link_site = 0;
#    endif
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    /*Only prefetch slot 0 (now a single 64-byte aligned cache line) when the
      block's end exit is indirect; direct-exit blocks never read slot 0.*/
    if (codegen_block_link
#        ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
        && !codegen_ir_end_is_direct
#        endif
    ) {
        uintptr_t slot = (uintptr_t) &codegen_link_slots[get_block_nr(block)][0];
        lx_abs(block, 0, 0, 0x0f18, 1, (void *) slot); /*PREFETCHT0*/
    }
#    endif
#    ifdef CODEGEN_BACKEND_HAS_ENTRY_CHECK
    if (codegen_entry_check.nr)
        entry_check_emit(block);
#    endif
    if (block->flags & CODEBLOCK_HAS_FPU) {
        host_x86_MOV32_REG_ABS(block, REG_EAX, &cpu_state.TOP);
        host_x86_SUB32_REG_IMM(block, REG_EAX, block->TOP);
#    ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
        /*Direct-linked entries bypass codegen_link_rout's TOP check: verify
          (cpu_state.TOP & 7) == block->TOP before running any FPU op.*/
        if (codegen_block_link && (block->flags & CODEBLOCK_STATIC_TOP)) {
            host_x86_TEST32_REG_IMM(block, REG_EAX, 7);
            rx_patch(rx_jcc(block, RX_CC_NZ), codegen_exit_rout);
        }
#    endif
        host_x86_MOV32_BASE_OFFSET_REG(block, REG_RSP, IREG_TOP_diff_stack_offset, REG_EAX);
    }
    if (block->flags & CODEBLOCK_NO_IMMEDIATES) {
        codegen_reg_disable_host_reg(REG_R12);
        host_x86_MOV64_REG_IMM(block, REG_R12, ((uintptr_t) ram) + 2147483648ULL);
    }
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
    codegen_link_slot_t *slot = &codegen_link_slots[get_block_nr(block)][link_site++ % CODEGEN_LINK_SLOTS];

    host_x86_MOV64_REG_ADDR(block, REG_RAX, slot);
    host_x86_JMP(block, codegen_link_rout);
}
#        ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
void
codegen_direct_stubs_reset(void)
{
    direct_stubs_nr = 0;
}

void
codegen_link_direct_exit(codeblock_t *block, uint32_t target_pc)
{
    if (direct_stubs_nr >= DIRECT_STUBS_MAX) {
        if (codegen_exit_sunk_flags.nr) {
            codegen_reg_lazy_stores(block, &codegen_exit_sunk_flags);
            codegen_exit_sunk_flags.nr = 0;
        }
        codegen_link_exit(block);
        return;
    }

    const uint8_t slot_idx   = (uint8_t) (link_site++ % CODEGEN_LINK_SLOTS);
    const int     check_npxc = codegen_fpu_rc_modified ? 1 : 0;
    const int     has_sunk   = codegen_exit_sunk_flags.nr != 0;
    uint8_t      *patch_imm  = NULL;
    int32_t      *npxc_miss  = NULL;
    int32_t      *exit_jle   = NULL;
    int32_t      *patch_jmp_slow = NULL;
    uint8_t      *inline_flush   = NULL;

    /* Keep all exit instructions in one chunk so patch_jmp never splits. */
    codegen_alloc(block, (check_npxc ? 64 : 44) + (has_sunk ? codegen_exit_sunk_flags.nr * 24 : 0));

    const int cyc_reg = codegen_cycles_host_reg;
    codegen_cycles_host_reg = -1;
    codegen_pc_host_reg     = -1;
    if (cyc_reg >= 0) {
        lx_abs(block, 0, 0, 0x3b, cyc_reg, (void *) &cpu_events.direct_limit);
    } else {
        host_x86_MOV32_REG_ABS(block, REG_EAX, &cpu_state._cycles);
        lx_abs(block, 0, 0, 0x3b, REG_RAX, (void *) &cpu_events.direct_limit);
    }
    exit_jle = rx_jcc(block, LX_CC_LE);
    if (!has_sunk)
        rx_patch(exit_jle, codegen_exit_rout);

    if (check_npxc) {
        /* MOVZX EAX, word [RBP + npxc]; AND EAX, 0x0f00; CMP EAX, imm32(patchable); JNE resolve */
        rx_rm(block, 0, 0, 0x0fb7, REG_RAX, REG_RBP, rx_state(&cpu_state.npxc));
        rx_alu_ri(block, 0, 4, REG_RAX, 0x0f00);
        rx_alu_ri(block, 0, 7, REG_RAX, 0xffffffffu);
        patch_imm = &block_write_data[block_pos - 4];
        npxc_miss = rx_jcc(block, RX_CC_NZ);
    }

    int32_t *patch_jmp = rx_jmp(block);
    if (has_sunk) {
        /* Inline sunk flag stores: when the linked target does NOT kill all
           flags, patch_jmp is overwritten with a 5-byte NOP so execution falls
           straight through into these stores and patch_jmp_slow (zero extra
           taken branches). When the target kills all flags, patch_jmp jumps
           directly over them to target_entry. */
        inline_flush = rx_here();
        codegen_reg_lazy_stores(block, &codegen_exit_sunk_flags);
        patch_jmp_slow = rx_jmp(block);
    }

    direct_stub_rec_t *s = &direct_stubs[direct_stubs_nr++];
    s->patch_jmp         = patch_jmp;
    s->patch_jmp_slow    = patch_jmp_slow;
    s->exit_jle          = exit_jle;
    s->inline_flush      = inline_flush;
    s->patch_imm         = patch_imm;
    s->npxc_miss         = npxc_miss;
    s->mru_miss          = NULL;
    s->ibtb_miss         = NULL;
    s->ibtb_probe        = NULL;
    s->target_pc         = target_pc;
    s->expected_npxc     = 0xffffu;
    s->slot_idx          = slot_idx;
    s->is_mru            = 0;
    s->check_npxc        = (uint8_t) check_npxc;
    s->sunk_flags        = codegen_exit_sunk_flags;
    codegen_exit_sunk_flags.nr = 0;
}

void
codegen_link_mru_exit(codeblock_t *block)
{
    if ((direct_stubs_nr >= DIRECT_STUBS_MAX) || codegen_fpu_rc_modified) {
        codegen_link_exit(block);
        return;
    }

    const uint8_t slot_idx = (uint8_t) (link_site++ % CODEGEN_LINK_SLOTS);
    const int32_t pc_disp  = rx_state(&cpu_state.pc);

    codegen_alloc(block, 128);
    const int cyc_reg = codegen_cycles_host_reg;
    int       pc_reg  = codegen_pc_host_reg;
    codegen_cycles_host_reg = -1;
    codegen_pc_host_reg     = -1;
    if (cyc_reg >= 0) {
        lx_abs(block, 0, 0, 0x3b, cyc_reg, (void *) &cpu_events.direct_limit);
    } else {
        host_x86_MOV32_REG_ABS(block, REG_EAX, &cpu_state._cycles);
        lx_abs(block, 0, 0, 0x3b, REG_RAX, (void *) &cpu_events.direct_limit);
        if (pc_reg == REG_RAX)
            pc_reg = -1;
    }
    rx_patch(rx_jcc(block, LX_CC_LE), codegen_exit_rout);

    /* Monomorphic MRU fast path: CMP dword [RBP + pc], imm32; JNE +5; JMP rel32(target) */
    uint8_t cmp_pc[7] = { 0x81, 0x7d, (uint8_t) (int8_t) pc_disp, 0xff, 0xff, 0xff, 0xff };
    rx_bytes(block, cmp_pc, 7);
    uint8_t *patch_imm = &block_write_data[block_pos - 4];
    uint8_t  jne_short[2] = { 0x75, 0x05 }; /* JNE short +5 -> falls into ibtb_probe */
    rx_bytes(block, jne_short, 2);
    int32_t *patch_jmp  = rx_jmp(block);
    uint8_t *ibtb_probe = rx_here();

    /* Inline polymorphic fast path: 2048-entry L1 Direct IBTB */
    if (pc_reg >= 0) {
        if (pc_reg != REG_RAX)
            rx_rr(block, 0, 0, 0x89, pc_reg, REG_RAX); /* MOV EAX, pc_reg (zero-ext to RAX, avoids STLF!) */
        else
            rx_rr(block, 0, 0, 0x89, REG_RAX, REG_RAX); /* zero-extend EAX -> RAX */
    } else {
        rx_rm(block, 0, 0, 0x8b, REG_RAX, REG_RBP, pc_disp); /* EAX = pc (zero-ext to RAX) */
    }
    rx_mov_ri64(block, REG_R11, (uint64_t) (uintptr_t) &codegen_direct_ibtb.entries[0]);
    rx_rm(block, 0, 0, 0x8b, REG_RDX, REG_R11, -8); /* EDX = direct_gen */
    host_x86_SHL64_IMM(block, REG_RDX, 32);
    rx_rr(block, 0, 1, 0x09, REG_RDX, REG_RAX); /* RAX = pc | (gen << 32) */

    /* Direct IBTB lookup: idx = ((EAX ^ (EAX >> 6)) & MASK) << 4 */
    rx_rr(block, 0, 0, 0x89, REG_RAX, REG_RCX);
    rx_shift_ri(block, 5, REG_RCX, 6);
    rx_rr(block, 0, 0, 0x31, REG_RAX, REG_RCX);
    rx_alu_ri(block, 0, 4, REG_RCX, CODEGEN_DIRECT_IBTB_MASK);
    rx_shift_ri(block, 4, REG_RCX, 4);
    {
        static const uint8_t cmp_ibtb[4] = { 0x49, 0x3b, 0x04, 0x0b };       /* CMP RAX, [R11+RCX] */
        static const uint8_t jmp_ibtb[5] = { 0x41, 0xff, 0x64, 0x0b, 0x08 }; /* JMP [R11+RCX+8] */

        rx_bytes(block, cmp_ibtb, 4);
        int32_t *ibtb_miss = rx_jcc(block, RX_CC_NZ);
        rx_bytes(block, jmp_ibtb, 5);

        direct_stub_rec_t *s = &direct_stubs[direct_stubs_nr++];
        s->patch_jmp         = patch_jmp;
        s->patch_jmp_slow    = NULL;
        s->exit_jle          = NULL;
        s->inline_flush      = NULL;
        s->patch_imm         = patch_imm;
        s->npxc_miss         = NULL;
        s->mru_miss          = NULL;
        s->ibtb_miss         = ibtb_miss;
        s->ibtb_probe        = ibtb_probe;
        s->target_pc         = 0xffffffffu;
        s->expected_npxc     = 0;
        s->slot_idx          = slot_idx;
        s->is_mru            = 1;
        s->check_npxc        = 0;
        s->sunk_flags.nr     = 0;
    }
}

void
codegen_direct_stubs_emit(codeblock_t *block)
{
    const uint32_t block_nr = get_block_nr(block);

    for (int i = 0; i < direct_stubs_nr; i++) {
        direct_stub_rec_t   *s    = &direct_stubs[i];
        codegen_link_slot_t *slot = &codegen_link_slots[block_nr][s->slot_idx];

        if (s->is_mru) {
            codegen_alloc(block, 24);
            uint8_t *slow_stub = rx_here();
            host_x86_MOV64_REG_ADDR(block, REG_RAX, slot);
            host_x86_JMP(block, codegen_link_rout);
            if (s->mru_miss)
                rx_patch(s->mru_miss, slow_stub);
            if (s->ibtb_miss)
                rx_patch(s->ibtb_miss, slow_stub);
            rx_patch(s->patch_jmp, s->ibtb_probe ? s->ibtb_probe : slow_stub);
            codegen_direct_edge_register(block, (uint8_t *) s->patch_jmp, NULL, NULL, s->patch_imm,
                                         s->ibtb_probe ? s->ibtb_probe : slow_stub, slow_stub,
                                         0xffffffffu, 0, s->slot_idx, DIRECT_EDGE_INDIRECT_MRU);
        } else if (s->sunk_flags.nr) {
            static const uint8_t nop5[5] = { 0x0f, 0x1f, 0x44, 0x00, 0x00 };

            codegen_alloc(block, 56 + s->sunk_flags.nr * 24);
            uint8_t *exit_flags_stub = rx_here();
            codegen_reg_lazy_stores(block, &s->sunk_flags);
            host_x86_JMP(block, codegen_exit_rout);
            rx_patch(s->exit_jle, exit_flags_stub);

            uint8_t *resolve_stub = rx_here();
            rx_mov_ri64(block, REG_RAX, (uint64_t) ((uintptr_t) slot | 1u));
            host_x86_JMP(block, codegen_exit_rout_keep_rax);
            uint8_t *fallback_stub = rx_here();
            host_x86_MOV64_REG_ADDR(block, REG_RAX, slot);
            host_x86_JMP(block, codegen_link_rout);

            memcpy(((uint8_t *) s->patch_jmp) - 1, nop5, 5);
            rx_patch(s->patch_jmp_slow, resolve_stub);
            const uint8_t flags = s->check_npxc ? DIRECT_EDGE_CHECK_NPXC : 0;
            if (!codegen_direct_edge_register(block, (uint8_t *) s->patch_jmp, (uint8_t *) s->patch_jmp_slow,
                                              s->inline_flush, s->patch_imm, resolve_stub, fallback_stub,
                                              s->target_pc, s->expected_npxc, s->slot_idx, flags)) {
                rx_patch(s->patch_jmp_slow, fallback_stub);
            }
        } else {
            codegen_alloc(block, 40);
            uint8_t *resolve_stub = rx_here();
            rx_mov_ri64(block, REG_RAX, (uint64_t) ((uintptr_t) slot | 1u));
            host_x86_JMP(block, codegen_exit_rout_keep_rax);
            uint8_t *fallback_stub = rx_here();
            host_x86_MOV64_REG_ADDR(block, REG_RAX, slot);
            host_x86_JMP(block, codegen_link_rout);
            if (s->npxc_miss)
                rx_patch(s->npxc_miss, resolve_stub);
            rx_patch(s->patch_jmp, resolve_stub);
            const uint8_t flags = s->check_npxc ? DIRECT_EDGE_CHECK_NPXC : 0;
            if (!codegen_direct_edge_register(block, (uint8_t *) s->patch_jmp, NULL, NULL,
                                              s->patch_imm, resolve_stub, fallback_stub, s->target_pc,
                                              s->expected_npxc, s->slot_idx, flags)) {
                if (s->npxc_miss)
                    rx_patch(s->npxc_miss, fallback_stub);
                rx_patch(s->patch_jmp, fallback_stub);
            }
        }
    }
    direct_stubs_nr = 0;
}
#        endif
#    endif

void *
codegen_backend_loop_header(codeblock_t *block, int loop_insns)
{
    host_x86_align(block, 16);
    void *hdr = &block_write_data[block_pos];
#        ifdef CODEGEN_PROFILE
    codegen_alloc(block, 32);
    rx_mov_ri64(block, REG_RSI, (uint64_t) (uintptr_t) &codegen_profile.guest_insns_executed);
    rx_mov_ri(block, REG_RDI, (uint32_t) loop_insns);
    rx_rm(block, 0, 1, 0x01, REG_RDI, REG_RSI, 0); /* ADD qword [RSI], RDI */
#        else
    (void) loop_insns;
#        endif
    return hdr;
}

void
codegen_backend_loop_backedge(codeblock_t *block, void *header, int cycles_hreg)
{
    codegen_alloc(block, 32);
    if (cycles_hreg >= 0) {
        lx_abs(block, 0, 0, 0x3b, cycles_hreg, (void *) &cpu_events.direct_limit);
    } else {
        rx_rm(block, 0, 0, 0x8b, REG_RSI, REG_RBP, rx_state(&cpu_state._cycles));
        lx_abs(block, 0, 0, 0x3b, REG_RSI, (void *) &cpu_events.direct_limit);
    }
    rx_patch(rx_jcc(block, 0xf /* JG */), header);
}

void
codegen_backend_epilogue(codeblock_t *block)
{
#    ifdef CODEGEN_BACKEND_HAS_BLOCK_LINK
    if (codegen_block_link) {
#        ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
        if (codegen_ir_end_is_true_loop) {
            codegen_ir_end_is_true_loop = 0;
            host_x86_JMP(block, codegen_exit_rout);
        } else if (codegen_block_direct_ok && codegen_exit_pc_is_const)
            codegen_link_direct_exit(block, codegen_exit_pc_const);
        else if (codegen_block_direct_ok)
            codegen_link_mru_exit(block);
        else
#        endif
            codegen_link_exit(block);
        codegen_mem_slow_emit(block);
        codegen_lazy_stubs_emit(block);
#        ifdef CODEGEN_BACKEND_HAS_DIRECT_LINK
        codegen_direct_stubs_emit(block);
#            ifdef CODEGEN_PROFILE
        codegen_alloc(block, 64);
        host_x86_align(block, 16);
        block->direct_entry = rx_here();
        rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &codegen_profile.blocks_executed);
        rx_rm(block, 0, 1, 0xff, 0, REG_R9, 0); /*INC qword [R9]*/
        rx_mov_ri(block, REG_R10, (uint32_t) block->ins);
        rx_mov_ri64(block, REG_R9, (uint64_t) (uintptr_t) &codegen_profile.guest_insns_executed);
        rx_rm(block, 0, 1, 0x01, REG_R10, REG_R9, 0); /*ADD qword [R9], R10*/
        host_x86_JMP(block, &block->data[BLOCK_START + CODEGEN_LINK_ENTRY_OFFSET]);
#            endif
#        endif
        return;
    }
#    endif
    codegen_emit_store_persistent_gprs(block);
#ifdef _WIN64
    /* XMM6-XMM15 hold guest FPU/MMX values in blocks, and the Windows
       x64 ABI makes them the caller's: put back what the caller had. */
    emit_win64_restore_xmm(block);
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
