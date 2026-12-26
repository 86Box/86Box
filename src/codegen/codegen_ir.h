#include "codegen_ir_defs.h"

ir_data_t *codegen_ir_init(void);

void codegen_ir_set_unroll(int count, int start, int first_instruction);
int  codegen_ir_unrolling(void);

#ifdef CODEGEN_BACKEND_HAS_LATE_LIMITS
/*The load and store routines with a limit test in front, for the accesses that
  make theirs on the slow path (codegen_late_limits_pass): the low limit of DS
  or SS, or that of SS and the end past 4 GB of a push or pop*/
enum {
    LATE_DS,
    LATE_SS,
    LATE_SS_TOP,
    LATE_NR
};
#define LATE_ROUTINES 12
/*Byte, word, dword, qword, single and double loads, then stores*/
void codegen_late_routines_init(codeblock_t *block, void *const routines[LATE_ROUTINES]);
/*The backend's: routine behind the test of kind, size the bytes of a push or
  pop. A fault is raised as codegen_gpf_rout and codegen_ss_rout raise it,
  before anything is read or written, and leaves through the access's abort
  exit*/
void *codegen_build_late_routine(codeblock_t *block, void *routine, int kind, int size);
/*The one for uop, whose routine is given; NULL when it makes no test*/
void *codegen_mem_late_rout(void *routine, const uop_t *uop);
int   codegen_is_late_routine(const void *p);
#endif

void codegen_ir_compile(ir_data_t *ir, codeblock_t *block);
#ifdef CODEGEN_BACKEND_HAS_COLD_REGION
/*Uop c is the FERR# test's, left out of the unrolling's counts*/
void codegen_ir_set_uncounted(int c);
/*How many of the uops from start on are*/
int codegen_ir_uncounted_since(ir_data_t *ir, int start);
/*Set while compiling a UOP_TYPE_COLD uop that fell back to cold_plain*/
extern int codegen_ir_cold_plain;
#endif
