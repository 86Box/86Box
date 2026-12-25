#include "codegen_ir_defs.h"

ir_data_t *codegen_ir_init(void);

void codegen_ir_set_unroll(int count, int start, int first_instruction);
int  codegen_ir_unrolling(void);

#ifdef CODEGEN_BACKEND_HAS_LATE_LIMITS
/*The load and store routines for a push or pop that makes the 4 GB half of its
  limit test on the slow path (codegen_late_limits_pass), with that in front*/
#define LATE_ROUTINES 4
/*Word and dword loads, then stores*/
void codegen_late_routines_init(codeblock_t *block, void *const routines[LATE_ROUTINES]);
/*The backend's: routine behind the test, size the bytes pushed or popped. The
  fault is raised as codegen_ss_rout raises it, before anything is read or
  written, and leaves through the access's abort exit*/
void *codegen_build_late_routine(codeblock_t *block, void *routine, int size);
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
#endif
