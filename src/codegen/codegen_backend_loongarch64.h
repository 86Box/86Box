#ifndef _CODEGEN_BACKEND_LOONGARCH64_H_
#define _CODEGEN_BACKEND_LOONGARCH64_H_

#include "codegen_backend_loongarch64_defs.h"

/* Match arm64's 0x10000 block table (16-bit block_nr in codegen_link_slot_t)
   and mix high bits into the hash index. */
#define BLOCK_SIZE  0x10000
#define BLOCK_MASK  0xffff
#define BLOCK_START 0

#define HASH_SIZE   0x20000
#define HASH_MASK   0x1ffff

#define HASH(l)     (((l) ^ ((l) >> 17)) & 0x1ffff)

#define BLOCK_MAX   0x3c0

/* Let generic uop emitters use backend-specific immediate store helpers. */
#define CODEGEN_BACKEND_HAS_MOV_IMM
/* Integer UOPs: BSWAP, BSF/BSR, IMUL/IMUL_HI/MUL_HI/IMUL_OV, CMP_SET/TEST_SET,
   and MEM_LOAD_REG_EA. */
#define CODEGEN_BACKEND_HAS_INT_UOPS
/* Stack/segment carry limit uops: CMN_IMM_JC and CMP_JNWITHIN_TOP. */
#define CODEGEN_BACKEND_HAS_STACK_LIMIT_UOPS
/* FCOM_SIGNED_ZERO, FCOM_CHKCOP, and FADD_RC_S x87 accuracy uops. */
#define CODEGEN_BACKEND_HAS_FCOM_SIGNED_ZERO
#define CODEGEN_BACKEND_HAS_FCOM_CHKCOP
#define CODEGEN_BACKEND_HAS_FADD_RC_S
/* LOAD_PTR_IDX, STORE_PTR_IDX, STORE_PTR_REG, and SWAP_PTR_IDX16: softfloat
   x87 and MMX-on-softfloat uops. */
#define CODEGEN_BACKEND_HAS_PTR_IDX
#define CODEGEN_BACKEND_HAS_SWAP16
/* Cycle-charged exits (uop->imm_data2 via codegen_exit_dest). */
#define CODEGEN_BACKEND_HAS_EXIT_CYCLES
/* Protected-mode RETF and CALL far fast-path routines (cs_load_cache). */
#define CODEGEN_BACKEND_HAS_FAR_ROUT
/* Real/V86-mode compiled CALL far and RETF CS loads. */
#define CODEGEN_BACKEND_HAS_CALL_FAR_RM
/* Lazy writeback on faulting exits (codegen_uop_is_lazy,
   codegen_lazy_stubs_emit). */
#define CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
/* Late base-0 segment limit checks on memory slow paths (uop->late_limits). */
#define CODEGEN_BACKEND_HAS_LATE_LIMITS
void  codegen_lazy_stubs_emit(codeblock_t *block);
/* Cold slow paths for inline memory accesses, emitted after the block's last
   exit and before lazy stubs. */
void  codegen_mem_cold_reset(void);
void  codegen_mem_cold_emit(codeblock_t *block);
/* Memory routine entry past its table lookup, or (no_entry) where a store
   routine handles an aligned address with no writelookup2 entry. */
void *codegen_mem_routine_entry(void *routine, int no_entry);
/* Cold-region branches (CMP_IMM_JZ_DEST_COLD, TEST_IMM_JZ_DEST_COLD,
   FCMP_JWITHIN_DEST_COLD). */
#define CODEGEN_BACKEND_HAS_COLD_REGION
/* On-demand LBT x86 flag materialization (UOP_FLAGS_REBUILD_LBT,
   runtime-gated on loong64_has_lbt_x86) and inline parity TEST_SET
   conditions (UOP_CC_P / UOP_CC_NP, using LBT when available or a
   scalar parity fold otherwise). */
#define CODEGEN_BACKEND_HAS_LBT_FLAGS

/* Block linking, link sets, entry byte-checks, and short link checks
   (disabled under USE_GDBSTUB, which adds per-block work in the C loop). */
#if !defined(USE_GDBSTUB)
#    define CODEGEN_BACKEND_HAS_BLOCK_LINK
#    define CODEGEN_BACKEND_HAS_LINK_SETS
#    define CODEGEN_BACKEND_HAS_ENTRY_CHECK
#    define CODEGEN_BACKEND_HAS_LINK_SHORT
void codegen_link_exit(codeblock_t *block);
extern int codegen_block_link;
void codegen_link_call(codeblock_t *block, const void *dest, int is_local);
void codegen_link_store(codeblock_t *block, int offset, int size);
#else
#    define codegen_link_call(block, dest, is_local) ((void) 0)
#    define codegen_link_store(block, offset, size)  ((void) 0)
#endif

/* Host frame used by the block prologue/epilogue.
   16 bytes at the bottom hold $ra and REG_CPUSTATE, SP+16..SP+56 is left
   free for the generic IREG_temp/TOP-diff slots, the allocatable integer
   registers follow at SP+56..SP+128 and the FP set at SP+128..SP+192. */
#define LOONG64_PROLOGUE_FRAME   0xc0
#define LOONG64_STACKOFF_RA      0
#define LOONG64_STACKOFF_CPUSTATE 8
#define LOONG64_STACKOFF_INT(reg) (56 + ((reg) - REG_S0) * 8)
#define LOONG64_STACKOFF_FP(freg) (128 + ((freg) - REG_F24) * 8)

/*Runtime-detected LoongArch64 host extensions (defined and probed via
  AT_HWCAP in src/cpu/x87.c).*/
extern int  loong64_has_lasx;
extern int  loong64_has_lbt_x86;
extern void loong64_probe_hwcaps(void);

/*Branch/jump.*/

void host_loong64_B(codeblock_t *block, void *dest);
void host_loong64_BL(codeblock_t *block, void *dest);
void host_loong64_JR(codeblock_t *block, int reg);
void host_loong64_jump(codeblock_t *block, uintptr_t dst_addr);
void host_loong64_call(codeblock_t *block, void *dst_addr);

/*Conditional branch on two registers (beq/bne/blt/bge/bltu/bgeu), with the
  inverse-condition skip + B template used when the target is out of the
  +-128 KiB SK16 range.*/
void host_loong64_branch_reg_eq(codeblock_t *block, int src_a_reg, int src_b_reg, void *dest);
void host_loong64_branch_reg_ne(codeblock_t *block, int src_a_reg, int src_b_reg, void *dest);

/*Single-instruction patchable SK16 branches for intra-routine control flow
  (targets guaranteed within +-128 KiB).*/
uint32_t *host_loong64_BEQ_SHORT_(codeblock_t *block, int src_a_reg, int src_b_reg);
uint32_t *host_loong64_BNE_SHORT_(codeblock_t *block, int src_a_reg, int src_b_reg);
uint32_t *host_loong64_BLT_SHORT_(codeblock_t *block, int src_a_reg, int src_b_reg);
uint32_t *host_loong64_BGE_SHORT_(codeblock_t *block, int src_a_reg, int src_b_reg);
uint32_t *host_loong64_BLTU_SHORT_(codeblock_t *block, int src_a_reg, int src_b_reg);
uint32_t *host_loong64_BGEU_SHORT_(codeblock_t *block, int src_a_reg, int src_b_reg);
uint32_t *host_loong64_BCEQZ_SHORT_(codeblock_t *block, int cj);
uint32_t *host_loong64_BCNEZ_SHORT_(codeblock_t *block, int cj);
void      host_loong64_short_branch_set_offset(uint32_t *opcode, void *dest);

/*Emit 'if (cond) skip next; B <patched>' templates, return pointer to the
  B for later patching by host_loong64_branch_set_offset() (arm64 B??_
  pattern; needed by the *_DEST uops from M2 on).*/
uint32_t *host_loong64_BEQ_(codeblock_t *block, int src_a_reg, int src_b_reg);
uint32_t *host_loong64_BNE_(codeblock_t *block, int src_a_reg, int src_b_reg);
uint32_t *host_loong64_BLT_(codeblock_t *block, int src_a_reg, int src_b_reg);
uint32_t *host_loong64_BGE_(codeblock_t *block, int src_a_reg, int src_b_reg);
uint32_t *host_loong64_BLTU_(codeblock_t *block, int src_a_reg, int src_b_reg);
uint32_t *host_loong64_BGEU_(codeblock_t *block, int src_a_reg, int src_b_reg);
uint32_t *host_loong64_BCEQZ_(codeblock_t *block, int cj);
uint32_t *host_loong64_BCNEZ_(codeblock_t *block, int cj);

/*Patchable unconditional B (no inverse-cond template).*/
uint32_t *host_loong64_B_(codeblock_t *block);

void host_loong64_branch_set_offset(uint32_t *opcode, void *dest);

void host_loong64_NOP(codeblock_t *block);
void host_loong64_RET(codeblock_t *block);

/*Moves.*/

/*64-bit register copy (or rd, rj, r0).*/
void host_loong64_MOV_REG(codeblock_t *block, int dst_reg, int src_reg);
/*32-bit canonicalising copy (addi.w rd, rj, 0 - sign-extends to 64).*/
void host_loong64_MOV_W(codeblock_t *block, int dst_reg, int src_reg);
/*Insert a bit field of src into dst without touching the other bits
  (bstrins.w / bstrins.d).*/
void host_loong64_BFI_W(codeblock_t *block, int dst_reg, int src_reg, int lsb, int width);
void host_loong64_BFI_D(codeblock_t *block, int dst_reg, int src_reg, int lsb, int width);
/*Zero-extend field src[lsb+width-1:lsb] into the full register
  (bstrpick.d).*/
void host_loong64_UBFX_D(codeblock_t *block, int dst_reg, int src_reg, int lsb, int width);
/*Sign-extend the low byte / halfword to 64 bits (ext.w.b / ext.w.h).*/
void host_loong64_SEXT_B(codeblock_t *block, int dst_reg, int src_reg);
void host_loong64_SEXT_H(codeblock_t *block, int dst_reg, int src_reg);
/*2-register bit/byte ops (clz.w / ctz.w / revb.2w).*/
void host_loong64_CLZ_W(codeblock_t *block, int dst_reg, int src_reg);
void host_loong64_CTZ_W(codeblock_t *block, int dst_reg, int src_reg);
void host_loong64_REVB_2W(codeblock_t *block, int dst_reg, int src_reg);

/*Immediates.*/

void host_loong64_MOVX_IMM(codeblock_t *block, int reg, uint64_t imm_data);
void host_loong64_mov_imm(codeblock_t *block, int reg, uint64_t imm_data);
/*Materialise a canonical sign-extended 32-bit constant (lu12i.w [+ ori]).*/
void host_loong64_mov_imm_w(codeblock_t *block, int reg, uint32_t imm_data);
/*Returns the immediate if it can be used directly by andi/ori/xori
  (12-bit unsigned), 0 otherwise.*/
uint32_t host_loong64_find_imm(uint32_t data);

/*Raw immediate encoders (used by the mov_imm decomposition above and the
  block prologue/epilogue).*/
void host_loong64_ORI(codeblock_t *block, int dst_reg, int src_reg, uint32_t imm_data);
void host_loong64_ADDI_W(codeblock_t *block, int dst_reg, int src_reg, int32_t imm_data);
void host_loong64_ADDI_D(codeblock_t *block, int dst_reg, int src_reg, int32_t imm_data);
void host_loong64_LU12I_W(codeblock_t *block, int dst_reg, uint32_t imm_data);
void host_loong64_LU32I_D(codeblock_t *block, int dst_reg, uint32_t imm_data);
void host_loong64_LU52I_D(codeblock_t *block, int dst_reg, int src_reg, uint32_t imm_data);
void      host_loong64_PCALAU12I(codeblock_t *block, int dst_reg, int32_t imm_data);
uint32_t *host_loong64_PCADDI_(codeblock_t *block, int dst_reg);
void      host_loong64_pcaddi_set_offset(uint32_t *opcode, void *dest);

/*Integer ALU.*/

/*32-bit forms (add.w/sub.w/sll.w/... - results are sign-extended to 64).*/
void host_loong64_ADD_W_REG(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg);
void host_loong64_SUB_W_REG(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg);
void host_loong64_ADD_W_IMM(codeblock_t *block, int dst_reg, int src_reg, uint32_t imm_data);
void host_loong64_SUB_W_IMM(codeblock_t *block, int dst_reg, int src_reg, uint32_t imm_data);
/*64-bit forms (add.d/sub.d).*/
void host_loong64_ADDX_REG(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg);
void host_loong64_SUBX_REG(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg);
void host_loong64_ADDX_IMM(codeblock_t *block, int dst_reg, int src_reg, uint64_t imm_data);
void host_loong64_SUBX_IMM(codeblock_t *block, int dst_reg, int src_reg, uint64_t imm_data);
/*dst = (a << shift) + b, shift in 1..4 (alsl.d; shift 0 degenerates to add.d).*/
void host_loong64_ALSL_D(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg, int shift);
/*64-bit logic ops (and/or/xor have no 32-bit form on LA64).*/
void host_loong64_AND_REG(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg);
void host_loong64_OR_REG(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg);
void host_loong64_XOR_REG(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg);
/*Logic-immediate forms: raw andi (imm <= 0xfff) and mask forms that go
  through mov_imm when the immediate does not fit uimm12.*/
void host_loong64_ANDI(codeblock_t *block, int dst_reg, int src_reg, uint32_t imm_data);
void host_loong64_AND_IMM(codeblock_t *block, int dst_reg, int src_reg, uint64_t imm_data);
void host_loong64_OR_IMM(codeblock_t *block, int dst_reg, int src_reg, uint64_t imm_data);
void host_loong64_XOR_IMM(codeblock_t *block, int dst_reg, int src_reg, uint32_t imm_data);

/*Shifts (immediate and register forms; 32-bit forms sign-extend the result).*/
void host_loong64_SHL_W_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift);
void host_loong64_SHR_W_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift);
void host_loong64_SAR_W_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift);
void host_loong64_SHL_D_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift);
void host_loong64_SHR_D_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift);
void host_loong64_SAR_D_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift);
void host_loong64_SHL_W_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg);
void host_loong64_SHR_W_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg);
void host_loong64_SAR_W_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg);
void host_loong64_SHL_D_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg);
void host_loong64_SHR_D_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg);
void host_loong64_SAR_D_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg);
void host_loong64_ROTR_W_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg);
void host_loong64_ROTR_D_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg);
void host_loong64_ROTR_W_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift);
void host_loong64_ROTR_D_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift);

/*LBT x86 extension ops (emit only when loong64_has_lbt_x86 is set).*/
#define LOONG64_X86J_A   0
#define LOONG64_X86J_AE  1
#define LOONG64_X86J_B   2
#define LOONG64_X86J_BE  3
#define LOONG64_X86J_E   4
#define LOONG64_X86J_NE  5
#define LOONG64_X86J_G   6
#define LOONG64_X86J_GE  7
#define LOONG64_X86J_L   8
#define LOONG64_X86J_LE  9
#define LOONG64_X86J_S   10
#define LOONG64_X86J_NS  11
#define LOONG64_X86J_O   12
#define LOONG64_X86J_NO  13
#define LOONG64_X86J_PE  14
#define LOONG64_X86J_PO  15

void host_loong64_ROTR_B_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg);
void host_loong64_ROTR_H_REG(codeblock_t *block, int dst_reg, int src_reg, int shift_reg);
void host_loong64_ROTR_B_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift);
void host_loong64_ROTR_H_IMM(codeblock_t *block, int dst_reg, int src_reg, int shift);
void host_loong64_X86ADD_B(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86ADD_H(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86ADD_W(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86ADC_B(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86ADC_H(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86ADC_W(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86SUB_B(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86SUB_H(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86SUB_W(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86SBC_B(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86SBC_H(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86SBC_W(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86INC_B(codeblock_t *block, int src_reg);
void host_loong64_X86INC_H(codeblock_t *block, int src_reg);
void host_loong64_X86INC_W(codeblock_t *block, int src_reg);
void host_loong64_X86DEC_B(codeblock_t *block, int src_reg);
void host_loong64_X86DEC_H(codeblock_t *block, int src_reg);
void host_loong64_X86DEC_W(codeblock_t *block, int src_reg);
void host_loong64_X86AND_B(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86AND_H(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86AND_W(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86OR_B(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86OR_H(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86OR_W(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86XOR_B(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86XOR_H(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86XOR_W(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86SLL_B(codeblock_t *block, int src_reg, int shift_reg);
void host_loong64_X86SLL_H(codeblock_t *block, int src_reg, int shift_reg);
void host_loong64_X86SLL_W(codeblock_t *block, int src_reg, int shift_reg);
void host_loong64_X86SRL_B(codeblock_t *block, int src_reg, int shift_reg);
void host_loong64_X86SRL_H(codeblock_t *block, int src_reg, int shift_reg);
void host_loong64_X86SRL_W(codeblock_t *block, int src_reg, int shift_reg);
void host_loong64_X86SRA_B(codeblock_t *block, int src_reg, int shift_reg);
void host_loong64_X86SRA_H(codeblock_t *block, int src_reg, int shift_reg);
void host_loong64_X86SRA_W(codeblock_t *block, int src_reg, int shift_reg);
void host_loong64_X86ROTL_B(codeblock_t *block, int src_reg, int shift_reg);
void host_loong64_X86ROTL_H(codeblock_t *block, int src_reg, int shift_reg);
void host_loong64_X86ROTL_W(codeblock_t *block, int src_reg, int shift_reg);
void host_loong64_X86ROTR_B(codeblock_t *block, int src_reg, int shift_reg);
void host_loong64_X86ROTR_H(codeblock_t *block, int src_reg, int shift_reg);
void host_loong64_X86ROTR_W(codeblock_t *block, int src_reg, int shift_reg);
void host_loong64_X86ROTLI_B(codeblock_t *block, int src_reg, int shift);
void host_loong64_X86ROTLI_H(codeblock_t *block, int src_reg, int shift);
void host_loong64_X86ROTLI_W(codeblock_t *block, int src_reg, int shift);
void host_loong64_X86ROTRI_B(codeblock_t *block, int src_reg, int shift);
void host_loong64_X86ROTRI_H(codeblock_t *block, int src_reg, int shift);
void host_loong64_X86ROTRI_W(codeblock_t *block, int src_reg, int shift);
void host_loong64_X86MUL_B(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86MUL_H(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86MUL_W(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86MUL_BU(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86MUL_HU(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86MUL_WU(codeblock_t *block, int src_a_reg, int src_b_reg);
void host_loong64_X86MFFLAG(codeblock_t *block, int dst_reg, int mask);
void host_loong64_X86MTFLAG(codeblock_t *block, int src_reg, int mask);
void host_loong64_SETX86J(codeblock_t *block, int dst_reg, int cond);

/*slt/sltu/slti/sltui (no flags reg - compare results are materialised in a
  register for the conditional-jump uops).*/
void host_loong64_SLT(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg);
void host_loong64_SLTU(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg);
void host_loong64_SLTI(codeblock_t *block, int dst_reg, int src_reg, int32_t imm_data);
void host_loong64_SLTUI(codeblock_t *block, int dst_reg, int src_reg, int32_t imm_data);
/*Conditional zeroing (maskeqz: rk==0 ? 0 : rj; masknez: rk!=0 ? 0 : rj).*/
void host_loong64_MASKEQZ(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg);
void host_loong64_MASKNEZ(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg);
/*32-bit multiplies (low word, signed/unsigned high word, full signed 64-bit)
  and unsigned 32-bit divide.*/
void host_loong64_MUL_W(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg);
void host_loong64_MULH_W(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg);
void host_loong64_MULH_WU(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg);
void host_loong64_MULW_D_W(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg);
void host_loong64_DIV_WU(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg);
void host_loong64_DIV_D(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg);
void host_loong64_DIV_DU(codeblock_t *block, int dst_reg, int src_a_reg, int src_b_reg);

/*Loads / stores. GPR destinations. Offsets are byte displacements from the
  base register; si12, ldptr and mov_imm+ldx fallbacks are selected
  internally.*/

void host_loong64_LDRB_IMM(codeblock_t *block, int dst_reg, int base_reg, int offset);  /*zero-extend*/
void host_loong64_LDRSB_IMM(codeblock_t *block, int dst_reg, int base_reg, int offset); /*sign-extend*/
void host_loong64_LDRH_IMM(codeblock_t *block, int dst_reg, int base_reg, int offset);
void host_loong64_LDRSH_IMM(codeblock_t *block, int dst_reg, int base_reg, int offset);
void host_loong64_LDR_W_IMM(codeblock_t *block, int dst_reg, int base_reg, int offset); /*zero-extend*/
void host_loong64_LDRSW_IMM(codeblock_t *block, int dst_reg, int base_reg, int offset); /*sign-extend*/
void host_loong64_LDRX_IMM(codeblock_t *block, int dst_reg, int base_reg, int offset);

void host_loong64_LDRB_REG(codeblock_t *block, int dst_reg, int base_reg, int offset_reg);
void host_loong64_LDRH_REG(codeblock_t *block, int dst_reg, int base_reg, int offset_reg);
void host_loong64_LDR_REG(codeblock_t *block, int dst_reg, int base_reg, int offset_reg);
void host_loong64_LDRX_REG(codeblock_t *block, int dst_reg, int base_reg, int offset_reg);

void host_loong64_STRB_IMM(codeblock_t *block, int src_reg, int base_reg, int offset);
void host_loong64_STRH_IMM(codeblock_t *block, int src_reg, int base_reg, int offset);
void host_loong64_STR_W_IMM(codeblock_t *block, int src_reg, int base_reg, int offset);
void host_loong64_STRX_IMM(codeblock_t *block, int src_reg, int base_reg, int offset);

void host_loong64_STRB_REG(codeblock_t *block, int src_reg, int base_reg, int offset_reg);
void host_loong64_STRH_REG(codeblock_t *block, int src_reg, int base_reg, int offset_reg);
void host_loong64_STR_REG(codeblock_t *block, int src_reg, int base_reg, int offset_reg);
void host_loong64_STRX_REG(codeblock_t *block, int src_reg, int base_reg, int offset_reg);

/*FP / LSX 128-bit loads and stores (immediate si12 with fallback, plus
  indexed fldx/fstx/vldx/vstx forms).*/
void host_loong64_FLD_S_IMM(codeblock_t *block, int dst_freg, int base_reg, int offset);
void host_loong64_FLD_D_IMM(codeblock_t *block, int dst_freg, int base_reg, int offset);
void host_loong64_FST_S_IMM(codeblock_t *block, int src_freg, int base_reg, int offset);
void host_loong64_FST_D_IMM(codeblock_t *block, int src_freg, int base_reg, int offset);
void host_loong64_FLD_S_REG(codeblock_t *block, int dst_freg, int base_reg, int offset_reg);
void host_loong64_FLD_D_REG(codeblock_t *block, int dst_freg, int base_reg, int offset_reg);
void host_loong64_FST_S_REG(codeblock_t *block, int src_freg, int base_reg, int offset_reg);
void host_loong64_FST_D_REG(codeblock_t *block, int src_freg, int base_reg, int offset_reg);
void host_loong64_VLD_IMM(codeblock_t *block, int dst_vreg, int base_reg, int offset);
void host_loong64_VST_IMM(codeblock_t *block, int src_vreg, int base_reg, int offset);
void host_loong64_VLD_REG(codeblock_t *block, int dst_vreg, int base_reg, int offset_reg);
void host_loong64_VST_REG(codeblock_t *block, int src_vreg, int base_reg, int offset_reg);
/*LASX 256-bit loads/stores and vector helpers (emit only when loong64_has_lasx).*/
void host_loong64_XVLD_IMM(codeblock_t *block, int dst_xreg, int base_reg, int offset);
void host_loong64_XVST_IMM(codeblock_t *block, int src_xreg, int base_reg, int offset);
void host_loong64_XVLD_REG(codeblock_t *block, int dst_xreg, int base_reg, int offset_reg);
void host_loong64_XVST_REG(codeblock_t *block, int src_xreg, int base_reg, int offset_reg);
void host_loong64_XVREPLGR2VR_B(codeblock_t *block, int dst_xreg, int src_greg);
void host_loong64_XVREPLGR2VR_H(codeblock_t *block, int dst_xreg, int src_greg);
void host_loong64_XVREPLGR2VR_W(codeblock_t *block, int dst_xreg, int src_greg);
void host_loong64_XVREPLGR2VR_D(codeblock_t *block, int dst_xreg, int src_greg);
void host_loong64_XVAND_V(codeblock_t *block, int dst_xreg, int src_a_xreg, int src_b_xreg);
void host_loong64_XVOR_V(codeblock_t *block, int dst_xreg, int src_a_xreg, int src_b_xreg);
void host_loong64_XVXOR_V(codeblock_t *block, int dst_xreg, int src_a_xreg, int src_b_xreg);
void host_loong64_XVPICKEV_D(codeblock_t *block, int dst_xreg, int src_a_xreg, int src_b_xreg);
void host_loong64_XVPICKOD_D(codeblock_t *block, int dst_xreg, int src_a_xreg, int src_b_xreg);
void host_loong64_XVPERMI_D(codeblock_t *block, int dst_xreg, int src_xreg, int imm);
void host_loong64_XVSETEQZ_V(codeblock_t *block, int dst_fcc, int src_xreg);
void host_loong64_XVSETNEZ_V(codeblock_t *block, int dst_fcc, int src_xreg);
/*LSX 128-bit logical / deinterleave / zero-test helpers.*/
void host_loong64_VAND_V(codeblock_t *block, int dst_vreg, int src_a_vreg, int src_b_vreg);
void host_loong64_VOR_V(codeblock_t *block, int dst_vreg, int src_a_vreg, int src_b_vreg);
void host_loong64_VXOR_V(codeblock_t *block, int dst_vreg, int src_a_vreg, int src_b_vreg);
void host_loong64_VPICKEV_D(codeblock_t *block, int dst_vreg, int src_a_vreg, int src_b_vreg);
void host_loong64_VPICKOD_D(codeblock_t *block, int dst_vreg, int src_a_vreg, int src_b_vreg);
void host_loong64_VSETEQZ_V(codeblock_t *block, int dst_fcc, int src_vreg);
void host_loong64_VSETNEZ_V(codeblock_t *block, int dst_fcc, int src_vreg);

/*GPR <-> FPR bit copies, and the FP<->FP register copy.*/
void host_loong64_MOVGR2FR_W(codeblock_t *block, int dst_freg, int src_greg);
void host_loong64_MOVGR2FR_D(codeblock_t *block, int dst_freg, int src_greg);
void host_loong64_MOVFR2GR_S(codeblock_t *block, int dst_greg, int src_freg);
void host_loong64_MOVFR2GR_D(codeblock_t *block, int dst_greg, int src_freg);
void host_loong64_VMOV_F(codeblock_t *block, int dst_freg, int src_freg);

/* Raw LSX formats used by the packed-MMX selector.  opcode is the fixed
   portion from the architecture opcode table; register fields occupy the
   same vd/vj/vk positions as scalar fd/fj/fk. */
void host_loong64_LSX_3R(codeblock_t *block, uint32_t opcode, int vd, int vj, int vk);
void host_loong64_LSX_2RI(codeblock_t *block, uint32_t opcode, int vd, int vj, int imm);

/*Two-vector-operand forms (vftintrz.w.s, vffint.s.w); vpickve2gr.w /
  vinsgr2vr.w use LSX_2RI with the selector at [11:10].*/
void host_loong64_LSX_2R(codeblock_t *block, uint32_t opcode, int vd, int vj);
/*Four-vector-operand forms: selector register at [19:15] (vbitsel.v).*/
void host_loong64_LSX_4R(codeblock_t *block, uint32_t opcode, int vd, int vj, int vk, int va);

/*Scalar FP arithmetic (S/D-form, true 3-operand, and fused 4-operand).*/
void host_loong64_FADD_S(codeblock_t *block, int dst_freg, int src_a_freg, int src_b_freg);
void host_loong64_FADD_D(codeblock_t *block, int dst_freg, int src_a_freg, int src_b_freg);
void host_loong64_FSUB_D(codeblock_t *block, int dst_freg, int src_a_freg, int src_b_freg);
void host_loong64_FMUL_D(codeblock_t *block, int dst_freg, int src_a_freg, int src_b_freg);
void host_loong64_FDIV_D(codeblock_t *block, int dst_freg, int src_a_freg, int src_b_freg);
void host_loong64_FNMSUB_D(codeblock_t *block, int dst_freg, int src_a_freg, int src_b_freg, int src_c_freg);
void host_loong64_FSEL(codeblock_t *block, int dst_freg, int src_a_freg, int src_b_freg, int ca);

/*2R unary FP ops (fd, fj).*/
void host_loong64_FABS_D(codeblock_t *block, int dst_freg, int src_freg);
void host_loong64_FNEG_D(codeblock_t *block, int dst_freg, int src_freg);
void host_loong64_FCLASS_D(codeblock_t *block, int dst_freg, int src_freg);
void host_loong64_FSQRT_D(codeblock_t *block, int dst_freg, int src_freg);
void host_loong64_FMOV_D(codeblock_t *block, int dst_freg, int src_freg);
void host_loong64_FCVT_S_D(codeblock_t *block, int dst_freg, int src_freg);
void host_loong64_FCVT_D_S(codeblock_t *block, int dst_freg, int src_freg);

/*Fixed-rounding FPR -> FPR integer conversions (x87 rounding control is
  applied by choosing the variant; FCSR.RM is never touched). .w = 32-bit
  result, .l = 64-bit result, written into the destination FPR.*/
void host_loong64_FTINTRM_W_D(codeblock_t *block, int dst_freg, int src_freg);
void host_loong64_FTINTRP_W_D(codeblock_t *block, int dst_freg, int src_freg);
void host_loong64_FTINTRZ_W_D(codeblock_t *block, int dst_freg, int src_freg);
void host_loong64_FTINTRNE_W_D(codeblock_t *block, int dst_freg, int src_freg);
void host_loong64_FTINTRM_L_D(codeblock_t *block, int dst_freg, int src_freg);
void host_loong64_FTINTRP_L_D(codeblock_t *block, int dst_freg, int src_freg);
void host_loong64_FTINTRZ_L_D(codeblock_t *block, int dst_freg, int src_freg);
void host_loong64_FTINTRNE_L_D(codeblock_t *block, int dst_freg, int src_freg);

/*FPR -> FPR int-to-float (fj[31:0] sign-extended for the .w form).*/
void host_loong64_FFINT_D_W(codeblock_t *block, int dst_freg, int src_freg);
void host_loong64_FFINT_D_L(codeblock_t *block, int dst_freg, int src_freg);

/*Quiet compare cond(fj, fk) -> FCC dst_fcc (cond: 2=clt, 4=ceq, 8=cun),
  and FCC/FCSR <-> GPR moves.*/
void host_loong64_FCMP_D(codeblock_t *block, int dst_fcc, int src_a_freg, int src_b_freg, int cond);
void host_loong64_MOVCF2GR(codeblock_t *block, int dst_greg, int cj);
void host_loong64_MOVGR2FCSR(codeblock_t *block, int fcsr, int src_greg);
void host_loong64_MOVFCSR2GR(codeblock_t *block, int dst_greg, int fcsr);
/*Bit 0 of a GPR -> FCC.*/
void host_loong64_MOVGR2CF(codeblock_t *block, int dst_fcc, int src_greg);

/*Block allocation chaining (mirrors the arm64 backend).*/
void codegen_alloc(codeblock_t *block, int size);

#endif
