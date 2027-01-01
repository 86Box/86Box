/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The recompiler's REP MOVS and REP STOS handlers, per processor.
 *
 *          The compiled routines charge every element one fixed figure,
 *          handed to them in bits 24-31 of the call's immediate. The AMD-K5
 *          pays 4 or 5 cycles an element by the count's low bit
 *          (x86_ops_rep_timing.h), which no fixed figure gives, so on the
 *          K5 the handlers must not compile the instruction and the block
 *          calls the interpreter's REP op instead. Every other processor
 *          keeps the compiled routine and the figure it always had: 3 for
 *          MOVS and 4 for STOS on the 486 path, 4 and 5 otherwise.
 *
 *          REP CMPS is a call to a C loop instead, and is likewise compiled
 *          for every processor but the K5, which pays the loop's entry only
 *          once.
 *
 *          The handlers are compiled in from codegen_ops_rep.c itself, with
 *          what that file reaches in a Release or Debug build defined here,
 *          and driven the way the recompiler drives them. On a host whose
 *          backend has no REP routine the handlers never compile, and the
 *          test reports itself skipped.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
#include "codegen_ops_rep.c"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "codegen_reg.h"

/* What the handlers and the IR helpers reach outside codegen_ops_rep.c. */
cpu_state_t    cpu_state;
int            cpu_use_dynarec;
int            is386;
int            is486;
int            is_k5;
int            cpu_block_end;
int            max_version_refcount;
int            codegen_reg_in_place;
int            codegen_flags_changed;
int            cpu_cyrix_alignment;
int            timing_misaligned;
int            trap;
x86seg        *op_ea_seg;
void          *codegen_rep_rout[2][3][2];
uint64_t       dirty_ir_regs[2];
uint64_t       ireg_permanent_mask[2];
uint64_t       reg_touched[(IREG_COUNT + 63) / 64];
uint8_t        reg_last_version[IREG_COUNT];
reg_version_t  reg_version[IREG_COUNT][256];
uint16_t       reg_dead_list;
ir_reg_t       invalid_ir_reg;
uint8_t        codegen_fpu_tag_valid;
uint8_t        codegen_fpu_tag_empty;

int
reg_is_native_size(ir_reg_t ir_reg)
{
    (void) ir_reg;
    return 1;
}

void
codegen_accumulate_flush(ir_data_t *ir)
{
    (void) ir;
}

int
codegen_accumulate_again_room(void)
{
    return 1;
}

void
codegen_accumulate_again(ir_data_t *ir, int shift)
{
    (void) ir;
    (void) shift;
}

int
codegen_exit_cycles(int held)
{
    (void) held;
    return 0;
}

void
codegen_record_exit(int pos, int held)
{
    (void) pos;
    (void) held;
}

void
fatal(const char *fmt, ...)
{
    fprintf(stderr, "fatal: %s\n", fmt);
    abort();
}

/* What the element loops behind the compiled call reach: the memory and
   segment code of a running guest. The test emits the call and never runs
   it, so none of this is touched; it is defined so that the link does not
   depend on the linker dropping those loops. */
uint32_t       addr64;
uint32_t       addr64_2;
uint32_t       addr64a[8];
uint32_t       addr64a_2[8];
cpu_events_t   cpu_events;
uint8_t        high_page;
int            is_compare;
int            mem_held_num;
uint32_t       mem_logical_addr;
uintptr_t      mmut_hit_r;
uintptr_t      mmut_hit_r2;
uintptr_t      mmut_hit_w;
uint32_t       mmut_hit_r_page;
uint32_t       mmut_hit_r2_page;
uint32_t       mmut_hit_w_page;
uint32_t       rammask;
page_t        *page_lookup[1048576];
uintptr_t      readlookup2[2097152];
uintptr_t      writelookup2[1048576];
mem_mapping_t *write_mapping[MEM_MAPPINGS_NO];

void
do_mmutranslate(uint32_t addr, uint32_t *a64, int num, int write)
{
    (void) addr;
    (void) a64;
    (void) num;
    (void) write;
    abort();
}

void
do_mmutranslate_nh(uint32_t addr, uint32_t *a64, int num, int write)
{
    (void) addr;
    (void) a64;
    (void) num;
    (void) write;
    abort();
}

void
do_mmutranslate_set2(uint32_t addr, uint32_t *a64, int num, int write)
{
    (void) addr;
    (void) a64;
    (void) num;
    (void) write;
    abort();
}

page_t *
mem_held_write_page(uint32_t page)
{
    (void) page;
    abort();
}

int
mem_walk_keep(mem_walk_t *w, uint32_t addr, int write)
{
    (void) w;
    (void) addr;
    (void) write;
    abort();
}

int
mem_walk_holds(const mem_walk_t *w)
{
    (void) w;
    abort();
}

void
mem_walk_again(const mem_walk_t *w, uint32_t addr, uint32_t *a64)
{
    (void) w;
    (void) addr;
    (void) a64;
    abort();
}

uint8_t
readmembl_no_mmut(uint32_t addr, uint32_t a64)
{
    (void) addr;
    (void) a64;
    abort();
}

uint16_t
readmemwl_no_mmut(uint32_t addr, uint32_t *a64)
{
    (void) addr;
    (void) a64;
    abort();
}

uint32_t
readmemll_no_mmut(uint32_t addr, uint32_t *a64)
{
    (void) addr;
    (void) a64;
    abort();
}

uint8_t
readmembl_no_mmut_nh(uint32_t addr, uint32_t a64)
{
    (void) addr;
    (void) a64;
    abort();
}

uint16_t
readmemwl_no_mmut_nh(uint32_t addr, uint32_t *a64)
{
    (void) addr;
    (void) a64;
    abort();
}

uint32_t
readmemll_no_mmut_nh(uint32_t addr, uint32_t *a64)
{
    (void) addr;
    (void) a64;
    abort();
}

void
writemembl(uint32_t addr, uint8_t val)
{
    (void) addr;
    (void) val;
    abort();
}

void
writememwl(uint32_t addr, uint16_t val)
{
    (void) addr;
    (void) val;
    abort();
}

void
writememll(uint32_t addr, uint32_t val)
{
    (void) addr;
    (void) val;
    abort();
}

void
writemembl_nh(uint32_t addr, uint8_t val)
{
    (void) addr;
    (void) val;
    abort();
}

void
writememwl_nh(uint32_t addr, uint16_t val)
{
    (void) addr;
    (void) val;
    abort();
}

void
writememll_nh(uint32_t addr, uint32_t val)
{
    (void) addr;
    (void) val;
    abort();
}

void
writemembl_no_mmut(uint32_t addr, uint32_t a64, uint8_t val)
{
    (void) addr;
    (void) a64;
    (void) val;
    abort();
}

void
writememwl_no_mmut(uint32_t addr, uint32_t *a64, uint16_t val)
{
    (void) addr;
    (void) a64;
    (void) val;
    abort();
}

void
writememll_no_mmut(uint32_t addr, uint32_t *a64, uint32_t val)
{
    (void) addr;
    (void) a64;
    (void) val;
    abort();
}

void
writemembl_no_mmut_nh(uint32_t addr, uint32_t a64, uint8_t val)
{
    (void) addr;
    (void) a64;
    (void) val;
    abort();
}

void
writememwl_no_mmut_nh(uint32_t addr, uint32_t *a64, uint16_t val)
{
    (void) addr;
    (void) a64;
    (void) val;
    abort();
}

void
writememll_no_mmut_nh(uint32_t addr, uint32_t *a64, uint32_t val)
{
    (void) addr;
    (void) a64;
    (void) val;
    abort();
}

void
x86gpf(char *s, uint16_t error)
{
    (void) s;
    (void) error;
    abort();
}

void
x86np(char *s, uint16_t error)
{
    (void) s;
    (void) error;
    abort();
}

void
x86ss(char *s, uint16_t error)
{
    (void) s;
    (void) error;
    abort();
}

#define SKIP 77

typedef uint32_t (*rop_t)(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);

static const struct {
    const char *name;
    rop_t       rop;
    uint8_t     opcode;
    int         is_stos;
} handlers[] = {
    { "REP MOVSB", ropREP_MOVSB, 0xa4, 0 },
    { "REP MOVSW", ropREP_MOVSW, 0xa5, 0 },
    { "REP MOVSD", ropREP_MOVSL, 0xa5, 0 },
    { "REP STOSB", ropREP_STOSB, 0xaa, 1 },
    { "REP STOSW", ropREP_STOSW, 0xab, 1 },
    { "REP STOSD", ropREP_STOSL, 0xab, 1 },
};

static const struct {
    const char *name;
    int         is486;
    int         is_k5;
    int         movs; /* figure handed to the routine, 0 = not compiled */
    int         stos;
} cpus[] = {
    { "386 path",         0, 0, 4, 5 },
    { "486 path",         1, 0, 3, 4 },
    { "AMD-K5",           1, 1, 0, 0 },
};

static const struct {
    const char *name;
    rop_t       rop;
    uint8_t     opcode;
} compares[] = {
    { "REPNE CMPSB", ropREPNE_CMPS, 0xa6 },
    { "REPNE CMPSW", ropREPNE_CMPS, 0xa7 },
    { "REPE CMPSB",  ropREPE_CMPS,  0xa6 },
    { "REPE CMPSW",  ropREPE_CMPS,  0xa7 },
};

static ir_data_t ir;

/* The figure in the call the handler emitted, 0 when it compiled nothing. */
static int
run(rop_t rop, uint8_t opcode, uint32_t op_32, uint32_t *ret)
{
    memset(&ir, 0, sizeof(ir));
    *ret = rop(NULL, &ir, opcode, 0, op_32, 0x1000);
    for (int i = 0; i < ir.wr_pos; i++) {
        if ((ir.uops[i].type & UOP_MASK) == (UOP_CALL_REP_STRING & UOP_MASK))
            return (int) (ir.uops[i].imm_data >> 24);
    }
    return 0;
}

/* Whether the handler compiled REP CMPS: one call, with the offset of the
   source's segment in cpu_state as its immediate. */
static int
run_cmps(rop_t rop, uint8_t opcode, uint32_t op_32, uint32_t *ret)
{
    int calls = 0;

    memset(&ir, 0, sizeof(ir));
    *ret = rop(NULL, &ir, opcode, 0, op_32, 0x1000);
    for (int i = 0; i < ir.wr_pos; i++) {
        if ((ir.uops[i].type & UOP_MASK) == (UOP_CALL_INSTRUCTION_FUNC & UOP_MASK))
            calls += (ir.uops[i].imm_data == offsetof(cpu_state_t, seg_ds)) ? 1 : 2;
    }
    return calls;
}

int
main(void)
{
    int      failed = 0;
    int      compiled = 0;
    uint32_t ret;

    op_ea_seg       = &cpu_state.seg_ds;
    is386           = 1;
    cpu_use_dynarec = 1;

    printf("%-18s %-10s %5s %5s %5s\n", "processor", "handler", "a16", "a32", "want");
    for (size_t c = 0; c < sizeof(cpus) / sizeof(cpus[0]); c++) {
        is486 = cpus[c].is486;
        is_k5 = cpus[c].is_k5;
        for (size_t h = 0; h < sizeof(handlers) / sizeof(handlers[0]); h++) {
            const int want = handlers[h].is_stos ? cpus[c].stos : cpus[c].movs;
            int       got[2];

            for (int a32 = 0; a32 < 2; a32++) {
                got[a32] = run(handlers[h].rop, handlers[h].opcode, a32 ? 0x300 : 0, &ret);
                if (got[a32])
                    compiled = 1;
                /* Compiled exactly when the figure was emitted. */
                if ((ret != 0) != (got[a32] != 0))
                    failed++;
            }
            printf("%-18s %-10s %5i %5i %5i%s\n", cpus[c].name, handlers[h].name, got[0], got[1], want,
                   ((got[0] != want) || (got[1] != want)) ? "   MISMATCH" : "");
            if ((got[0] != want) || (got[1] != want))
                failed++;
        }
        for (size_t h = 0; h < sizeof(compares) / sizeof(compares[0]); h++) {
            const int want = !is_k5;
            int       got[2];

            for (int a32 = 0; a32 < 2; a32++) {
                got[a32] = run_cmps(compares[h].rop, compares[h].opcode, a32 ? 0x300 : 0, &ret);
                if ((ret != 0) != want)
                    failed++;
            }
            printf("%-18s %-11s %4i %5i %5i%s\n", cpus[c].name, compares[h].name, got[0], got[1], want,
                   ((got[0] != want) || (got[1] != want)) ? "   MISMATCH" : "");
            if ((got[0] != want) || (got[1] != want))
                failed++;
        }
    }

    if (!compiled && !failed) {
        printf("SKIP -- this host's backend compiles no REP string routine.\n");
        return SKIP;
    }
    printf("%s\n", failed ? "FAIL" : "PASS -- the K5 takes the interpreter's REP op, every other processor its old figure; REP CMPS likewise.");
    return failed ? 1 : 0;
}
