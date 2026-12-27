#include "codegen_backend_x86-64_defs.h"

/* Raised from 0x4000 - too small to hold both status variants (16/32-bit,
   flat/non-flat) of hot code at once, causing recompile thrash - and from
   0x10000, which Windows 2000's boot overran: it evicted and compiled again
   15-30 thousand blocks a second. Block indices are 32-bit. */
#define BLOCK_SIZE  0x20000
#define BLOCK_MASK  0x1ffff
#define BLOCK_START 0

#define HASH_SIZE   0x20000
#define HASH_MASK   0x1ffff

/* The block hash takes the physical address's bits above 128K too: with the
   low 17 alone, code at the same offset in different 128K regions (the
   kernel's and a driver's, two processes' copies) fought for one slot and
   went to the tree walk each time. */
#define HASH(l)     (((l) ^ ((l) >> 17)) & 0x1ffff)

#define BLOCK_MAX   0x7c0

#define CODEGEN_BACKEND_HAS_MOV_IMM
/* UOP_MEM_* handlers accept src_reg_a == IREG_INVALID when the segment base
   is known to be flat zero (DS/SS/ES), avoiding pinning a host GPR for a
   constant 0 base. */
#define CODEGEN_BACKEND_HAS_FLAT_SEG_MEM
/* The integer uops of the SETcc, BSWAP, BSF/BSR, CMPXCHG and multiply
   handlers: CMP_SET, TEST_SET, BSF, BSR, BSWAP, IMUL, IMUL_HI, IMUL_OV and
   MUL_HI. A backend without them leaves those instructions to the
   interpreter. */
#define CODEGEN_BACKEND_HAS_INT_UOPS
/* FCOM_SIGNED_ZERO, the FCOMPP compare that tells -0 from +0. A backend
   without it leaves FCOMPP to the interpreter on a 287XL or later. */
#define CODEGEN_BACKEND_HAS_FCOM_SIGNED_ZERO
/* FCOM_CHKCOP, the FCOM, FCOMP and FCOMPP compare with x87_compare()'s
   CHKCOP case. A backend without it compiles them with FCOM (FCOMPP with
   FCOM_SIGNED_ZERO), which leave that case out. */
#define CODEGEN_BACKEND_HAS_FCOM_CHKCOP
/* FADD_RC_S, FADD of memory with RC other than nearest at 24-bit precision.
   A backend without it leaves that to the interpreter. */
#define CODEGEN_BACKEND_HAS_FADD_RC_S
/* The exits of the uops that can leave the block charge what imm_data2 adds
   to cycles on their exit path (codegen_exit_cycles). A backend without it
   leaves those cycles uncharged there, but for codegen_exit_on_one's, which
   it charges in the IR. */
#define CODEGEN_BACKEND_HAS_EXIT_CYCLES
/* CMN_IMM_JC and CMP_JNWITHIN_TOP, the SS limit tests of a push or pop on a
   flat or wide 32-bit stack with the carry of its end. A backend without
   them makes those tests with an add and a compare (CHECK_STACK_LIMITS). */
#define CODEGEN_BACKEND_HAS_STACK_LIMIT_UOPS
/* codegen_retf_rout and codegen_call_far_rout, the protected-mode RETF and
   CALL far at the same level on cs_load_cache. A backend without them calls
   pmoderetf_pm_fast() and dynarec_call_far_w/l(). */
#define CODEGEN_BACKEND_HAS_FAR_ROUT
/* CALL far in real and virtual 8086 mode compiled in the IR (call_far_rm(),
   codegen_ops_jump.c). A backend without it calls dynarec_call_far_w/l. */
#define CODEGEN_BACKEND_HAS_CALL_FAR_RM
/* The accesses and checks whose only way out of the block is a fault
   (codegen_uop_is_lazy) leave the dirty integer registers and the pending
   immediates in place and store them on that way out only, in a stub after
   the block (codegen_lazy_stubs_emit). A backend without it writes them
   back before each of those uops. */
#define CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
/* Accesses can make the limit test of a segment with base 0 on their slow
   path (uop_t's late_limits). A backend without it makes every test before
   the access. */
#define CODEGEN_BACKEND_HAS_LATE_LIMITS
void codegen_lazy_stubs_emit(codeblock_t *block);
/* CMP_IMM_JZ_DEST_COLD, TEST_IMM_JZ_DEST_COLD and FCMP_JWITHIN_DEST_COLD, the
   branches over a cold region (UOP_TYPE_COLD). A backend without them writes
   back before those branches (CMP_IMM_JZ_DEST, FCMP_JWITHIN_DEST), and makes
   the no-wait FERR# call unconditionally. */
#define CODEGEN_BACKEND_HAS_COLD_REGION
/* Native host EFLAGS fusion uops (CMP/TEST/ALU + Jcc/SETcc) and parity
   flag UOP_CC_P/NP support. */
#define CODEGEN_BACKEND_HAS_HOST_EFLAGS
void codegen_direct_write_32_zext(codeblock_t *block, void *p, int host_reg, int copy_size);
/* 16-byte entry / loop-header alignment with multi-byte NOPs. */
#define CODEGEN_BACKEND_HAS_ALIGN
void codegen_backend_align(codeblock_t *block, int align);
/* LOAD_PTR_IDX, STORE_PTR_IDX and STORE_PTR_REG: what compiles softfloat x87
   instructions (codegen_ops_fpu_sf.c). */
#define CODEGEN_BACKEND_HAS_PTR_IDX
/* UOP_LEA: single-uop x86 32-bit addressing mode (base + index<<scale + disp32). */
#define CODEGEN_BACKEND_HAS_LEA
/* Cross-block persistent guest GPR pinning in callee-saved host registers
   common to SysV AMD64 and Win64 (RBX=EAX, R13=ESP, R14=ESI, R15=EDI). */
#define CODEGEN_BACKEND_HAS_PERSISTENT_GPRS

/* Blocks jump straight to their successor when nothing between them needs
   the C loop (codegen_link.h). The option below adds work to every loop
   iteration that the link routine does not repeat; so do the debug registers
   on 486 and later processors, which turn linking off at run time
   (codegen_init(), codegen_reset()). */
#if !defined(USE_GDBSTUB)
#    define CODEGEN_BACKEND_HAS_BLOCK_LINK
/* A slot whose target changes keeps the targets it held before in a set,
   tried after a key mismatch (codegen_link.h). */
#    define CODEGEN_BACKEND_HAS_LINK_SETS
/* Static direct exits emit a patchable JMP rel32 with inline cycles/limit
   check, and monomorphic indirect exits emit a 1-entry inline MRU check. */
#    define CODEGEN_BACKEND_HAS_DIRECT_LINK
/* A block whose bytes writes do not track (CODEBLOCK_CHECKED) starts with a
   compare of those bytes with memory, which every entry, the dispatcher's
   and a link's, goes through (codegen_entry_check). A backend without it
   leaves every block tracked by writes. */
#    define CODEGEN_BACKEND_HAS_ENTRY_CHECK
void codegen_link_exit(codeblock_t *block);
void codegen_link_direct_exit(codeblock_t *block, uint32_t target_pc);
void codegen_link_mru_exit(codeblock_t *block);
void codegen_direct_stubs_reset(void);
void codegen_direct_stubs_emit(codeblock_t *block);
/* 0: blocks end with the plain return and the loop never links them. */
extern int codegen_block_link;
/* Set to 0 during recompile if the block executes an op that may mutate
   CS, DS/ES/SS status, CR0, TF/IF, or arbitrary state via interpreter. */
extern int      codegen_block_direct_ok;
extern uint16_t codegen_block_entry_npxc;
extern int      codegen_ir_end_is_direct;
extern int      codegen_ir_end_is_true_loop;
extern int      codegen_exit_pc_is_const;
extern uint32_t codegen_exit_pc_const;
void           *codegen_backend_loop_header(codeblock_t *block, int loop_insns);
void            codegen_backend_loop_backedge(codeblock_t *block, void *header, int cycles_hreg);
extern void    *codegen_mem_call_save_xmm;
extern void    *codegen_cvtsd2si_rc12_32;
extern void    *codegen_cvtsd2si_rc12_64;
#endif
#define codegen_link_call(block, dest, is_local) ((void) 0)
#define codegen_link_store(block, p, size)       ((void) 0)
