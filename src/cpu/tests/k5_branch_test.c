/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          AMD-K5 timing model -- branch cost against the two figures AMD
 *          states in prose.
 *
 *          Not one of the five InstLatx64 dumps measures a branch, on
 *          either K5 generation, so the silicon harness has nothing to say
 *          about branches and never will. The whole of the measured-cost
 *          evidence for them is two sentences of AMD publication 20007D/0
 *          on page 41:
 *
 *            "JCXZ requires 1 cycle (correctly predicted) and therefore is
 *             faster than a TEST/JZ, in contrast to the Pentium processor
 *             in which JCXZ requires 5 or 6 cycles. All forms of LOOP take
 *             2 cycles (correctly predicted), which is also faster than the
 *             Pentium processor's 7 or 8 cycles."
 *
 *          Those are instruction costs and not throughputs: the Pentium
 *          figures they are set against are instruction costs, and a chain
 *          of either instruction runs faster than the number quoted because
 *          its ROPs go to different units. So the quantity here is the span
 *          from the cycle an instruction's first ROP is dispatched to the
 *          cycle its last result is available.
 *
 *          Two things make this worth its own test. It is the only check on
 *          any branch figure anywhere in the suite. And it is what pins what
 *          SDG chapter 2 means: table 2-1 gives JCXZ brn 1/1 and LOOP
 *          alu 1/1 + brn 1/2, which come to 1 and 2, so the tables the model
 *          is generated from are already the CORRECTLY PREDICTED costs. The
 *          misprediction penalty, three clocks (SDG p.40, TRM p.2-6), is an
 *          addition on top of these and not a correction to them. The
 *          derivation is SDG p.41's prose, which quotes both costs as
 *          "correctly predicted".
 *
 *          Runs headless. No VM, no hardware.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include <86box/86box.h>
#include "cpu.h"
#include <86box/mem.h>
#include "codegen.h"
#include "codegen_ops.h"
#include "codegen_timing_common.h"
#include "codegen_timing_k5_defs.h"

int codegen_block_cycles = 0;

/* The mode the model selects its protected-mode templates on. cpu.c is not
   linked into these tests, so the emulator's own definition is not there to
   read and this stands in for it. Real mode unless a row sets it. */
uint16_t cpu_cur_status = 0;

void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(2);
}

extern void codegen_timing_k5_block_start(void);
extern void codegen_timing_k5_block_end(void);
extern void codegen_timing_k5_start(void);
extern void codegen_timing_k5_prefix(uint8_t prefix, uint32_t fetchdat);
extern void codegen_timing_k5_opcode(uint8_t opcode, uint32_t fetchdat, int op_32, uint32_t op_pc);

/* Zero times an SSA/5 (CPUID model 0), one a 5k86 (models 1, 2 and 3). The
   two generations are not one part -- the dumps split FMUL two to one -- so
   every instrument here says which one it is measuring. */
extern int k5_model_1_2;

/* ------------------------------------------------------------------ */
/* Reading the span out of the model                                   */
/* ------------------------------------------------------------------ */

/* The model traces a ROP's result as the cycle on which a dependent may
   execute. That is what the SDG's result column means where it prints one --
   table 2-2 puts CMP's result in cycle 10 and executes JL in cycle 10 -- and
   exec + 1 where it does not, because k5_rop_latency() floors the latency of a
   ROP with no printed result at one clock.

   So an instruction's cost is the last traced result minus the first traced
   dispatch, with no adjustment. The control below is what keeps that from
   being an assertion. */
static int first_dispatch;
static int last_result;
static int nr_rops;
static int nr_retired;

void
k5_trace_rop(int rop_index, int rop_type, int dispatch, int exec, int result)
{
    (void) rop_type;
    (void) exec;

    if (!nr_rops) {
        first_dispatch = dispatch;
        last_result    = result;
    }
    if (dispatch < first_dispatch)
        first_dispatch = dispatch;
    if (result > last_result)
        last_result = result;
    (void) rop_index;
    nr_rops++;
}

void
k5_trace_retire(int rops, int cycle)
{
    (void) rops;
    (void) cycle;
    nr_retired++;
}

int
k5_trace_exec_departure(int rop_index, int rop_type)
{
    (void) rop_index;
    (void) rop_type;
    return 0;
}

int
k5_trace_result_departure(int rop_index, int rop_type)
{
    (void) rop_index;
    (void) rop_type;
    return 0;
}

/* ------------------------------------------------------------------ */

#define OP_32      0x300
#define BLOCK_BASE 0x1000
#define MAX_BYTES  16

static uint8_t image[BLOCK_BASE + MAX_BYTES + 8];

/* The casts are load-bearing: image is uint8_t, each byte promotes to int, and
   a top byte over 0x7f shifted 24 places overflows a signed int. Undefined,
   and the optimizer does act on it at -O3. */
static uint32_t
read32(uint32_t addr)
{
    return image[addr] | ((uint32_t) image[addr + 1] << 8) | ((uint32_t) image[addr + 2] << 16)
        | ((uint32_t) image[addr + 3] << 24);
}

/* The K5 model reads an operand byte past fetchdat's bytes from the code, as
   it does in the emulator: here from the image (cs, in cpu_state, is 0). */
cpu_state_t cpu_state;

uint8_t
codegen_peekb(uint32_t addr)
{
    return (addr < sizeof(image)) ? image[addr] : 0;
}

/* One instruction, alone in a block, so nothing else is competing for a unit
   and the span is the instruction's own. */
static int
span_of(const uint8_t *bytes, int nr_bytes, int prefix_0f)
{
    uint32_t addr = BLOCK_BASE;
    uint8_t  opcode;
    uint32_t op_pc;

    memset(image, 0x90, sizeof(image));
    memcpy(&image[BLOCK_BASE], bytes, nr_bytes);

    first_dispatch = last_result = nr_rops = nr_retired = 0;
    codegen_block_cycles                                = 0;

    codegen_timing_k5_block_start();
    codegen_timing_k5_start();
    if (prefix_0f) {
        codegen_timing_k5_prefix(image[addr], read32(addr + 1));
        addr++;
    }
    opcode = image[addr];
    op_pc  = addr + 1;
    codegen_timing_k5_opcode(opcode, read32(op_pc), OP_32, op_pc);
    codegen_timing_k5_block_end();

    if (nr_retired != 1)
        fatal("span_of: %i instructions retired, expected 1\n", nr_retired);
    if (!nr_rops)
        fatal("span_of: no ROPs traced\n");

    return last_result - first_dispatch;
}

typedef struct {
    const char *text;
    int         nr_bytes;
    int         prefix_0f;
    uint8_t     bytes[MAX_BYTES];
    /* Cycles AMD states, or 0 where AMD states none and the row is printed
       for context only. */
    int         amd;
    const char *cite;
} form_t;

static const form_t forms[] = {
    /* E3 cb. SDG p.41: "JCXZ requires 1 cycle (correctly predicted)".
       SDG table 2-1: brn 1/1. */
    { "JCXZ short displacement", 2, 0, { 0xe3, 0x00 }, 1, "SDG p.41" },
    /* E2 cb. SDG p.41: "All forms of LOOP take 2 cycles (correctly
       predicted)". SDG table 2-1: alu 1/1, brn 1/2. */
    { "LOOP short displacement", 2, 0, { 0xe2, 0x00 }, 2, "SDG p.41" },
    /* AMD states no figure for these two in prose. Printed so that a change
       to the branch template shows up here rather than nowhere; table 2-1
       gives both brn 1/1. */
    { "JMP short displacement", 2, 0, { 0xeb, 0x00 }, 0, "table 2-1 brn 1/1" },
    { "Jcc short displacement", 2, 0, { 0x7c, 0x00 }, 0, "table 2-1 brn 1/1" }
};

#define NR_FORMS ((int) (sizeof(forms) / sizeof(forms[0])))

/* The control on the span rule itself.

   "Last traced result minus first traced dispatch" is arithmetic between the
   model's conventions and the SDG's, and arithmetic that is asserted rather
   than checked is how a rig comes to measure the wrong quantity and report it
   confidently. The first attempt at this test had a +1 in it and made all four
   branch forms look a cycle too slow.

   IMUL r32, r32 is the check. SDG table 2-1 gives it fpfill 1/1/4 and
   fmul 1/1/4, a printed result column rather than an omitted one, and all five
   InstLatx64 parts measure it. Verbatim from InstLatx64's 0000511 dump:

     328 X86   :IMUL r32, r32               L:  29.94ns=  3.0c  T:   9.98ns=  1.00c

   Three cycles of latency. If the span rule gives three there, it is reading
   the quantity AMD writes down; if it does not, every figure below is
   suspect and the run stops. */
#define IMUL_CONTROL_LATENCY 3

static void
check_span_rule(void)
{
    static const uint8_t imul_r32_r32[3] = { 0x0f, 0xaf, 0xc3 };
    int                  span            = span_of(imul_r32_r32, 3, 1);

    printf("control: IMUL r32, r32 spans %i cycle(s); silicon measures %i "
           "(InstLatx64 0000511 dump, line 328)\n\n",
           span, IMUL_CONTROL_LATENCY);

    if (span != IMUL_CONTROL_LATENCY)
        fatal("the span rule reads %i cycles for IMUL r32, r32 where the dumps measure\n"
              "%i. \"last result minus first dispatch\" is not the quantity AMD states,\n"
              "so nothing below can be scored against AMD's figures. Re-derive it from\n"
              "k5_rop_latency() before trusting this test again.\n",
              span, IMUL_CONTROL_LATENCY);
}

int
main(void)
{
    int failed = 0;
    int scored = 0;

    /* SDG p.41 is chapter 2's own prose and chapter 2 is the model 0 document.
       Neither figure it states splits by generation. */
    k5_model_1_2 = 0;

    printf("AMD-K5 branch cost, AMD pub 20007D/0 p.41\n");
    printf("Correctly predicted, which is what SDG chapter 2's tables give: a\n");
    printf("misprediction penalty, three clocks (SDG p.40, TRM p.2-6), is an addition\n");
    printf("on top of these figures and is not what this test scores. No InstLatx64\n");
    printf("dump measures a branch on any of the five parts, so this prose is the whole\n");
    printf("of the evidence and there is nothing for the silicon harness to add.\n\n");

    check_span_rule();

    printf("%-28s %6s %6s  %s\n", "form", "model", "AMD", "source");
    printf("--------------------------------------------------------------------\n");

    for (int i = 0; i < NR_FORMS; i++) {
        const form_t *f    = &forms[i];
        int           span = span_of(f->bytes, f->nr_bytes, f->prefix_0f);

        if (!f->amd) {
            printf("%-28s %6i %6s  %s\n", f->text, span, "--", f->cite);
            continue;
        }

        scored++;
        printf("%-28s %6i %6i  %s", f->text, span, f->amd, f->cite);
        if (span != f->amd) {
            printf("   MISMATCH %+i", span - f->amd);
            failed++;
        }
        printf("\n");
    }

    printf("--------------------------------------------------------------------\n");
    printf("%i of %i forms AMD states a cycle figure for match it; %i do not.\n",
           scored - failed, scored, failed);

    if (!failed)
        printf("PASS -- the model's branch costs are the ones AMD prints, so chapter 2's\n"
               "tables are the correctly-predicted case and nothing here double-counts.\n");

    return failed ? 1 : 0;
}
