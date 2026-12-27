/*RBP = cpu_state + 128
  R12 = ram + 2147483648 (if block->flags & CODEBLOCK_NO_IMMEDIATES)*/
#define REG_AX               0
#define REG_CX               1
#define REG_DX               2
#define REG_BX               3
#define REG_SP               4
#define REG_BP               5
#define REG_SI               6
#define REG_DI               7

#define REG_EAX              0
#define REG_ECX              1
#define REG_EDX              2
#define REG_EBX              3
#define REG_ESP              4
#define REG_EBP              5
#define REG_ESI              6
#define REG_EDI              7

#define REG_RAX              0
#define REG_RCX              1
#define REG_RDX              2
#define REG_RBX              3
#define REG_RSP              4
#define REG_RBP              5
#define REG_RSI              6
#define REG_RDI              7
#define REG_R8               8
#define REG_R9               9
#define REG_R10              10
#define REG_R11              11
#define REG_R12              12
#define REG_R13              13
#define REG_R14              14
#define REG_R15              15

#define REG_XMM0             0
#define REG_XMM1             1
#define REG_XMM2             2
#define REG_XMM3             3
#define REG_XMM4             4
#define REG_XMM5             5
#define REG_XMM6             6
#define REG_XMM7             7
#define REG_XMM8             8
#define REG_XMM9             9
#define REG_XMM10            10
#define REG_XMM11            11
#define REG_XMM12            12
#define REG_XMM13            13
#define REG_XMM14            14
#define REG_XMM15            15

#define REG_XMM_TEMP         REG_XMM0

#define CODEGEN_HOST_REGS    6
#define CODEGEN_HOST_FP_REGS 15

extern void *codegen_mem_load_byte;
extern void *codegen_mem_load_word;
extern void *codegen_mem_load_long;
extern void *codegen_mem_load_word_ea;
extern void *codegen_mem_load_long_ea;
extern void *codegen_mem_load_quad;
extern void *codegen_mem_load_single;
extern void *codegen_mem_load_double;
/*Entries of load routines behind their readlookup2 test (In: ECX = address),
  avoiding a redundant readlookup2 probe on inline slow-path misses.*/
extern void *codegen_mem_load_byte_c_path;
extern void *codegen_mem_load_word_c_path;
extern void *codegen_mem_load_long_c_path;
extern void *codegen_mem_load_quad_c_path;
extern void *codegen_mem_load_single_c_path;
extern void *codegen_mem_load_double_c_path;
extern void *codegen_mem_load_word_slow;
extern void *codegen_mem_load_long_slow;
extern void *codegen_mem_load_quad_slow;
extern void *codegen_mem_load_single_slow;
extern void *codegen_mem_load_double_slow;

extern void *codegen_mem_store_byte;
extern void *codegen_mem_store_word;
extern void *codegen_mem_store_long;
/*Entries of the byte / word / long store routines behind their writelookup2
  test, for a block's store that missed it or is misaligned (NULL under
  USE_GDBSTUB)*/
extern void *codegen_mem_store_byte_tracked;
extern void *codegen_mem_store_word_tracked;
extern void *codegen_mem_store_long_tracked;
extern void *codegen_mem_store_quad_tracked;
extern void *codegen_mem_store_double_tracked;
extern void *codegen_mem_store_quad;
extern void *codegen_mem_store_single;
extern void *codegen_mem_store_double;

extern void *codegen_gpf_rout;
extern void *codegen_ss_rout;
extern void *codegen_exit_rout;
extern void *codegen_exit_rout_no_sync;
extern void *codegen_exit_rout_already_stored;
/*Where an exit to one of the three routines above goes when it first adds
  add (uop->imm_data2, negative for a charge) to cycles: the routine itself
  for 0, an entry that charges it on the way, or NULL when there is none*/
void *codegen_exit_dest(void *route, int add);
/*The slow paths of the block's inline loads and stores: forgotten when a
  block starts, emitted after its last exit*/
void codegen_mem_slow_reset(void);
void codegen_mem_slow_emit(codeblock_t *block);
/*REP MOVS/STOS routines, indexed by [STOS][log2 element size][32-bit addressing]*/
extern void *codegen_rep_rout[2][3][2];
/*Protected-mode loads of DS, ES, FS, GS and SS (seg_load_cache), in that order*/
extern void *codegen_load_seg_rout[5];
/*Protected-mode RETF at the same level (cs_load_cache), indexed by
  [32-bit operand][32-bit stack]*/
extern void *codegen_retf_rout[2][2];
extern int codegen_x86_64_has_sse3;
extern int codegen_x86_64_has_ssse3;
extern int codegen_x86_64_has_sse41;
extern int codegen_x86_64_has_avx;
extern int codegen_x86_64_has_fma;
extern int codegen_x86_64_has_bmi2;
extern uint32_t codegen_x86_64_div_rem;

/*Protected-mode CALL far at the same level (cs_load_cache), indexed by
  [32-bit operand][32-bit stack]*/
extern void *codegen_call_far_rout[2][2];

/*Sync persistent cross-block guest GPRs (RBX=EAX, R13=ESP, R14=ESI, R15=EDI)
  with cpu_state.regs[] across C-ABI and runtime routine boundaries.*/
void codegen_emit_load_persistent_gprs(codeblock_t *block);
void codegen_emit_store_persistent_gprs(codeblock_t *block);
