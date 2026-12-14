/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          AMD-K5 timing model -- SDG table 2-2 conformance test.
 *
 *          AMD publication 20007D/0, page 56, prints a cycle-by-cycle
 *          dispatch-to-retire trace of an integer dot-product loop: nine
 *          instructions, nearly two iterations, fourteen cycles, with every
 *          ROP's reservation-station entry, execute, result and retire cycle
 *          marked individually. It is a worked example produced by AMD from
 *          the same model the chapter-2 tables describe, so the scheduler
 *          those tables feed must reproduce it.
 *
 *          Three of its cells cannot be reproduced by any scheduler applying
 *          one uniform set of rules, because the chart disagrees with table
 *          2-1, with measured silicon and with itself; the departure kinds
 *          below name each one and its evidence. Naming the cell each one
 *          is drawn in is not enough on its own: a cell downstream of a
 *          departure inherits its offset, and scoring that inheritance as a
 *          mismatch cannot tell a wrong model from a chart that is wrong
 *          upstream. So the scheduler is run twice.
 *
 *            model run   the shipping model, exactly as the recompiler
 *                        drives it.
 *            chart run   the same scheduler with the chart's own departures
 *                        forced back in through the K5_TIMING_TRACE hook.
 *
 *          The chart run is what every cell is scored against, and the
 *          scheduler propagates each departure to everything downstream of
 *          it. The model run is printed beside it, so the cycles the
 *          shipping model gains by not sharing the chart's errors are
 *          visible rather than inferred.
 *
 *          This drives the shipping scheduler through its real
 *          codegen_timing_t entry points -- the same calls the recompiler
 *          makes, with a hand-built instruction stream -- rather than
 *          reimplementing any part of it. The only additions to the model
 *          are the K5_TIMING_TRACE hooks, which are compiled out of every
 *          build the emulator makes. Comparing block totals alone would
 *          pass on a wrong model.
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

/* Symbols the timing model reads that the rest of 86Box would provide. */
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
extern int  codegen_timing_k5_jump_cycles(void);

/* ------------------------------------------------------------------ */
/* What the chart says                                                 */
/* ------------------------------------------------------------------ */

/* The chart's own legend: L load execute, M multiply execute, A ALU execute,
   B branch execute, > result, ! retire, - waiting in the reservation station.
   A row's first mark of any kind is the cycle its ROP entered the station,
   which is the cycle it was dispatched: TRM 2.2.3 has issue and dispatch fall
   in the same clock when the operands are ready and the unit is free, and
   every row that executes straight away is drawn with no leading '-'.

   RETIRE_NOT_SHOWN marks an instruction whose retire falls past the right-hand
   edge of the fourteen-cycle chart. */
#define RETIRE_NOT_SHOWN 0

/* A departure is a cell the chart draws in a way no single set of rules
   reaches. There are two kinds and the difference is what this test is built
   around.

   An INJECTABLE departure is the chart drawing one of the machine's rules
   differently. The rule can be handed back to the scheduler, and then every
   cell downstream moves the way the chart's own rules would move it. Those
   cells are not annotated here and must not be: the chart run reproduces them
   or the model is wrong.

   A departure that is NOT injectable is the chart contradicting itself, so no
   scheduler reaches the cell under any rules. Those stay as per-cell
   annotations, and they are required to actually differ -- an exemption never
   exercised is an exemption that has rotted.

   Each kind below states the evidence it rests on: the chart, SDG table 2-1,
   TRM 2.2.5 and figure 2-2, and the InstLatx64 dumps. */
typedef enum {
    DEPART_NONE = 0,
    /* INJECTABLE. The multiply is drawn four cycles from execute to result.
       Table 2-1 gives IMUL reg, mem as fmul 1/2/4, which is fewer, and all
       five InstLatx64 dumps measure IMUL r32, r32 at 3.0 cycles against the
       fmul 1/1/4 the table gives that form. The tables are what the model is
       generated from and the silicon agrees with them, so the chart is the
       outlier. Injected as a rule: every fmul ROP's result column is later by
       the gap between the two, which derive_multiply_departure() works out
       rather than states. How many cycles a result column stands for is the
       model's to decide, and a constant here is one convention's arithmetic
       frozen into the instrument -- it misprices the whole chart run the next
       time that changes, and the cells it then breaks look like the model. */
    DEPART_MULTIPLY_LATENCY,
    /* INJECTABLE. ADD EDX,EAX executes one cycle after its producer's result
       column, where the chart's other four dependencies forward in the same
       cycle and both ALUs are idle in the cycle it skips. No rule separates it
       from ADD EBP,EBX beside it, which does forward in the same cycle, so it
       is injected as the one cell it is drawn in and nowhere else. */
    DEPART_FORWARDING,
    /* NOT INJECTABLE. ADD ECX retires in cycle 8, ahead of the IMUL EBX
       multiply that precedes it in program order and retires in cycle 9. TRM
       2.2.5 retires in program order, so no in-order model reaches both cells.
       This exists only against the chart's own long multiply: the model run,
       which does not have one, reaches cycle 8 exactly. */
    DEPART_RETIRE_ORDER,
    /* NOT INJECTABLE. Nothing retires before cycle 6, and the chart's first
       retire group contradicts every fixed retire depth. With a depth of D
       clocks after the result, MOV EAX (result 2) needs 2 + D >= 6 to be held
       back to cycle 6, and IMUL EAX's load ROP (result 3) needs 3 + D <= 6 to
       reach it, so D >= 4 and D <= 3 at once. Every other retire cell in the
       chart is consistent with a depth of one clock plus in-order retirement,
       which is what the model uses and what TRM figure 2-2 note 2 permits --
       "one or more clocks after completion". */
    DEPART_RETIRE_DEPTH
} departure_t;

static const char *const departure_text[] = {
    [DEPART_NONE]             = "",
    [DEPART_MULTIPLY_LATENCY] = "chart's multiply is one cycle long",
    [DEPART_FORWARDING]       = "chart's own forwarding delay",
    [DEPART_RETIRE_ORDER]     = "chart retires out of program order",
    [DEPART_RETIRE_DEPTH]     = "no fixed retire depth reaches the chart's first group"
};

/* An injectable departure is one the scheduler can be told about. Everything
   downstream of it then follows without being annotated. */
static int
departure_is_injectable(departure_t d)
{
    return (d == DEPART_MULTIPLY_LATENCY) || (d == DEPART_FORWARDING);
}

typedef struct {
    char mark;
    int  dispatch;
    int  exec;
    int  result;
    /* The chart marks a retire per ROP, because the ROB writes each ROP's
       operands separately. TRM 2.2.5 defines an x86 instruction as retired
       when the ROB has written all of its ROPs, and that is the one figure
       the model tracks, so only an instruction's last ROP row carries a
       retire to compare. RETIRE_NOT_COMPARED prints the chart's figure and
       holds the model to nothing. */
    int         retire;
    departure_t depart_dispatch;
    departure_t depart_exec;
    departure_t depart_result;
    departure_t depart_retire;
} chart_rop_t;

#define RETIRE_NOT_COMPARED (-1)

typedef struct {
    const char *text;
    int         nr_rops;
    chart_rop_t rop[2];
} chart_ins_t;

/* Transcribed from AMD pub 20007D/0 p.56 by column position, not by eye. The
   fpfill ROP of each IMUL has no row of its own: SDG p.57 has the pair merge
   into one FPU reservation-station entry, and the chart draws the pair as the
   single multiply row. The last row's mnemonic reads "IMUL EAX" in the
   document where the code listing above it says EBX; that is a typo in the
   source, and the operands make it the EBX form.

   The multiply rows carry no annotation even though the chart draws them
   longer than table 2-1 allows: that departure is injectable, so the chart run
   reaches them. */
static const chart_ins_t chart[] = {
  /* text                          n   mark disp exec res ret   departures */
    { "MOV EAX,[ESI][ECX*4]",      1, { { 'L',  1,  1,  2,  6,
                                          DEPART_NONE, DEPART_NONE, DEPART_NONE, DEPART_RETIRE_DEPTH } } },
    { "MOV EBX,[ESI][ECX*4]+4",    1, { { 'L',  1,  1,  2,  6,
                                          DEPART_NONE, DEPART_NONE, DEPART_NONE, DEPART_RETIRE_DEPTH } } },
    { "IMUL EAX,[EDI][ECX*4]",     2, { { 'L',  2,  2,  3,  RETIRE_NOT_COMPARED },
                                        { 'M',  2,  3,  7,  8 } } },
    { "IMUL EBX,[EDI][ECX*4]+4",   2, { { 'L',  3,  3,  4,  RETIRE_NOT_COMPARED },
                                        { 'M',  3,  4,  8,  9 } } },
    { "ADD ECX,2",                 1, { { 'A',  3,  3,  4,  8,
                                          DEPART_NONE, DEPART_NONE, DEPART_NONE, DEPART_RETIRE_ORDER } } },
    { "ADD EDX,EAX",               1, { { 'A',  5,  8,  9, 10 } } },
    { "ADD EBP,EBX",               1, { { 'A',  5,  8,  9, 10 } } },
    { "CMP ECX,20",                1, { { 'A',  6,  9, 10, 11 } } },
    { "JL LOOP",                   1, { { 'B',  6, 10, 11, 12 } } },
    /* The same first-retire-group contradiction the first iteration's two
       loads carry, one loop period on: this pair's result is in cycle 8 and
       the chart retires them in 12, needing a depth of 4, while the multiply's
       load beside them (result 9, retire 12) needs 3. */
    { "MOV EAX,[ESI][ECX*4]",      1, { { 'L',  7,  7,  8, 12,
                                          DEPART_NONE, DEPART_NONE, DEPART_NONE, DEPART_RETIRE_DEPTH } } },
    { "MOV EBX,[ESI][ECX*4]+4",    1, { { 'L',  7,  7,  8, 12,
                                          DEPART_NONE, DEPART_NONE, DEPART_NONE, DEPART_RETIRE_DEPTH } } },
    { "IMUL EAX,[EDI][ECX*4]",     2, { { 'L',  8,  8,  9, RETIRE_NOT_COMPARED },
                                        { 'M',  8,  9, 13, 14 } } },
    { "IMUL EBX,[EDI][ECX*4]+4",   2, { { 'L',  9,  9, 10, RETIRE_NOT_COMPARED },
                                        { 'M',  9, 10, 14, RETIRE_NOT_SHOWN } } }
};

#define CHART_ROWS ((int) (sizeof(chart) / sizeof(chart[0])))

/* ------------------------------------------------------------------ */
/* Handing the chart's departures back to the scheduler                */
/* ------------------------------------------------------------------ */

/* Index of ADD EDX,EAX in the instruction stream, which is the one cell
   DEPART_FORWARDING is drawn in. The second iteration's ADD EDX,EAX falls past
   the right-hand edge of the chart, so there is nothing there to reproduce and
   nothing is injected into it. */
#define FORWARDING_DEPARTURE_INS 5

static int chart_run;
static int cur_ins;
/* Set the first time each injectable departure actually changes a cycle. A
   departure that never fires has gone stale against a changed model. */
static int departure_fired[DEPART_RETIRE_DEPTH + 1];

int
k5_trace_exec_departure(int rop_index, int rop_type)
{
    (void) rop_index;
    (void) rop_type;

    if (!chart_run || (cur_ins != FORWARDING_DEPARTURE_INS))
        return 0;

    departure_fired[DEPART_FORWARDING] = 1;
    return 1;
}

/* Cycles the chart's multiply runs longer than the model's. Derived by
   derive_multiply_departure() from the model run, before the chart run. */
static int multiply_departure_cycles;

int
k5_trace_result_departure(int rop_index, int rop_type)
{
    (void) rop_index;

    if (!chart_run || (rop_type != ROP_FMUL))
        return 0;

    /* Not marked as fired at zero: an injection of nothing is an injection
       that has gone stale, and main() reports it as one. */
    if (multiply_departure_cycles)
        departure_fired[DEPART_MULTIPLY_LATENCY] = 1;

    return multiply_departure_cycles;
}

/* ------------------------------------------------------------------ */
/* What the model did                                                  */
/* ------------------------------------------------------------------ */

#define MAX_TRACE_INS 64

typedef struct {
    int rop_index;
    int type;
    int dispatch;
    int exec;
    int result;
} trace_rop_t;

typedef struct {
    int         nr_rops;
    int         retire;
    /* Which recompiler block this instruction was fed in. Every block restarts
       the model's clock at zero, so a cell is only comparable to the chart
       once its block's own origin is added back. */
    int         block;
    trace_rop_t rop[K5_MAX_ROPS];
} trace_ins_t;

typedef struct {
    trace_ins_t ins[MAX_TRACE_INS];
    int         nr_ins;
    /* The chart numbers its cycles from the first execute, not from any
       internal zero, so each run carries the shift that lines it up. */
    int base;
} trace_t;

static trace_t     model_trace;
static trace_t     chart_trace;
/* A third run of the model, identical except that the jump hook's speculative
   flush is taken after every instruction. */
static trace_t     priced_trace;
static int         price_after_every_instruction;
static trace_t    *trace;
static trace_rop_t pending[K5_MAX_ROPS];
static int         nr_pending;
static int         cur_block;

void
k5_trace_rop(int rop_index, int rop_type, int dispatch, int exec, int result)
{
    if (nr_pending >= K5_MAX_ROPS)
        fatal("k5_trace_rop: more ROPs than K5_MAX_ROPS\n");

    pending[nr_pending].rop_index = rop_index;
    pending[nr_pending].type      = rop_type;
    pending[nr_pending].dispatch  = dispatch;
    pending[nr_pending].exec      = exec;
    pending[nr_pending].result    = result;
    nr_pending++;
}

void
k5_trace_retire(int nr_rops, int cycle)
{
    trace_ins_t *ins;

    if (trace->nr_ins >= MAX_TRACE_INS)
        fatal("k5_trace_retire: more instructions than MAX_TRACE_INS\n");
    if (nr_pending != nr_rops)
        fatal("k5_trace_retire: %i ROPs traced, instruction has %i\n", nr_pending, nr_rops);

    ins          = &trace->ins[trace->nr_ins++];
    ins->nr_rops = nr_rops;
    ins->retire  = cycle;
    ins->block   = cur_block;
    memcpy(ins->rop, pending, sizeof(trace_rop_t) * nr_rops);
    nr_pending = 0;
    cur_ins++;
}

/* ------------------------------------------------------------------ */
/* The instruction stream                                              */
/* ------------------------------------------------------------------ */

/* The loop body from the same page, assembled for a 32-bit code segment.
   EVEN_ARRAY_SIZE is 20, as the text states.

     mac_loop:
       MOV  EAX, [ESI][ECX*4]      8B 04 8E
       MOV  EBX, [ESI][ECX*4]+4    8B 5C 8E 04
       IMUL EAX, [EDI][ECX*4]      0F AF 04 8F
       IMUL EBX, [EDI][ECX*4]+4    0F AF 5C 8F 04
       ADD  ECX, 2                 83 C1 02
       ADD  EDX, EAX               03 D0
       ADD  EBP, EBX               03 EB
       CMP  ECX, 20                83 F9 14
       JL   mac_loop               7C E4                */
static const uint8_t loop_bytes[] = {
    0x8b, 0x04, 0x8e,
    0x8b, 0x5c, 0x8e, 0x04,
    0x0f, 0xaf, 0x04, 0x8f,
    0x0f, 0xaf, 0x5c, 0x8f, 0x04,
    0x83, 0xc1, 0x02,
    0x03, 0xd0,
    0x03, 0xeb,
    0x83, 0xf9, 0x14,
    0x7c, 0xe4
};

#define LOOP_BYTES ((int) sizeof(loop_bytes))

/* Offset of each instruction in the block above, and whether it is 0F-escaped.
   The recompiler feeds an escape byte through the prefix entry point, which is
   what the model counts to find the opcode's own address. */
static const struct {
    int offset;
    int prefix_0f;
} loop_ins[] = {
    {  0, 0 },
    {  3, 0 },
    {  7, 1 },
    { 11, 1 },
    { 16, 0 },
    { 19, 0 },
    { 21, 0 },
    { 23, 0 },
    { 26, 0 }
};

#define LOOP_INSTRUCTIONS ((int) (sizeof(loop_ins) / sizeof(loop_ins[0])))

/* Two iterations, which is what the chart covers, fed as two blocks.

   One block per iteration because that is what the recompiler does: a taken
   branch reaches CPU_BLOCK_END() in opJcc (x86_ops_jump.h), which sets
   cpu_block_end, the recompile loop in 386_dynarec.c stops adding
   instructions, and codegen_block_end_recompile() calls
   codegen_timing_block_end(). So the branch and its target are never presented
   to the model in one block, and a run that presents them that way is testing
   a configuration the emulator cannot reach.

   This test used to feed both iterations as one run of straight-line code, and
   that manufactured four of its mismatches: with the branch and the following
   iteration's two loads in one dispatch group, the second iteration's rows came
   out two cycles early on dispatch, execute and result alike. None of it was
   the scheduler. */
#define ITERATIONS 2

/* 32-bit code, 32-bit addressing: the two bits get_addr_regmask and
   get_srcdep_mask read out of op_32. */
#define OP_32 0x300

/* Somewhere 16-byte aligned, so the byte-queue window the model derives from
   op_pc starts at the top of a queue load, as it would after a taken branch. */
#define BLOCK_BASE 0x1000

static uint8_t image[BLOCK_BASE + (LOOP_BYTES * ITERATIONS) + 8];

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

static void
run_block(trace_t *into, int with_departures)
{
    trace     = into;
    chart_run = with_departures;
    cur_ins   = 0;

    into->nr_ins = 0;
    nr_pending   = 0;

    for (int iter = 0; iter < ITERATIONS; iter++) {
        cur_block = iter;
        codegen_timing_k5_block_start();

        for (int i = 0; i < LOOP_INSTRUCTIONS; i++) {
            uint32_t addr = BLOCK_BASE + (iter * LOOP_BYTES) + loop_ins[i].offset;
            uint32_t op_pc;
            uint8_t  opcode;

            codegen_timing_k5_start();

            if (loop_ins[i].prefix_0f) {
                codegen_timing_k5_prefix(image[addr], read32(addr + 1));
                addr++;
            }

            opcode = image[addr];
            /* op_pc addresses the byte after the opcode -- the ModR/M byte
               where there is one -- and fetchdat is the four bytes there. */
            op_pc = addr + 1;
            codegen_timing_k5_opcode(opcode, read32(op_pc), OP_32, op_pc);

            /* codegen_timing_k5_jump_cycles() prices the decode stage by
               flushing it and putting the state back, and it is called on
               every jump the recompiler meets. Taking it after every
               instruction here, not only the branch, is the strongest form of
               the same question: if the state it saves is missing a field, the
               schedule that follows moves. */
            if (price_after_every_instruction)
                (void) codegen_timing_k5_jump_cycles();
        }

        codegen_timing_k5_block_end();
    }

    /* Every block restarts the model's clock at zero, so one origin serves
       them all. Taken from the first block's earliest execute. */
    into->base = into->ins[0].rop[0].exec;
    for (int i = 0; i < into->nr_ins; i++) {
        if (into->ins[i].block)
            continue;
        for (int r = 0; r < into->ins[i].nr_rops; r++)
            if (into->ins[i].rop[r].exec < into->base)
                into->base = into->ins[i].rop[r].exec;
    }
    into->base--;
}

/* The chart's multiply latency against the model's own, in cycles. Both sides
   are read out rather than stated: the chart's from the transcribed cell, the
   model's from the model run's own fmul ROP, whose traced execute cycle is its
   result minus its latency.

   Derived because the two are in different terms. The chart draws cycles; a
   table 2-1 result column is a convention, and how many cycles it stands for
   is the model's to decide. */
static int
derive_multiply_departure(void)
{
    int chart_latency = -1;
    int model_latency = -1;

    for (int i = 0; (i < CHART_ROWS) && (chart_latency < 0); i++)
        for (int r = 0; r < chart[i].nr_rops; r++)
            if (chart[i].rop[r].mark == 'M') {
                chart_latency = chart[i].rop[r].result - chart[i].rop[r].exec;
                break;
            }

    for (int i = 0; (i < model_trace.nr_ins) && (model_latency < 0); i++)
        for (int r = 0; r < model_trace.ins[i].nr_rops; r++)
            if (model_trace.ins[i].rop[r].type == ROP_FMUL) {
                model_latency = model_trace.ins[i].rop[r].result - model_trace.ins[i].rop[r].exec;
                break;
            }

    if (chart_latency < 0)
        fatal("derive_multiply_departure: no multiply row in the chart\n");
    if (model_latency < 0)
        fatal("derive_multiply_departure: the model run scheduled no fmul ROP\n");
    if (chart_latency < model_latency)
        fatal("derive_multiply_departure: the chart's multiply is %i cycle(s) shorter than\n"
              "the model's, where this departure has only ever run the other way. Re-derive\n"
              "the departure before injecting a negative one.\n",
              model_latency - chart_latency);

    return chart_latency - model_latency;
}

/* The chart's own loop period, in cycles, and the check that it is one.

   The model's clock restarts at zero in every block, so a cell from the second
   block needs its block's origin added back before it can be set beside a
   chart cycle. That origin is arithmetic between the chart and the model, so
   it is computed here rather than written down: it is the gap between the
   cycle the chart dispatches the first instruction of one iteration and the
   cycle it dispatches the first instruction of the next.

   Anchoring the second block on the chart makes its first dispatch cell match
   by construction, which would be worth nothing on its own. What makes the
   rest of that block a real check is the property verified here: the chart
   draws its second iteration as its first, shifted whole. Every figure it
   carries must be its counterpart one period earlier, or the shift is not a
   shift and there is no origin to derive. The model is then held to
   reproducing a block it has already been held to once, from a clock that
   started again -- which is exactly what the recompiler asks of it. */
static int
derive_chart_period(void)
{
    int period = chart[LOOP_INSTRUCTIONS].rop[0].dispatch - chart[0].rop[0].dispatch;

    if (period < 1)
        fatal("derive_chart_period: the chart dispatches its second iteration at or\n"
              "before its first. Re-read the transcription.\n");

    for (int i = LOOP_INSTRUCTIONS; i < CHART_ROWS; i++) {
        const chart_ins_t *late  = &chart[i];
        const chart_ins_t *early = &chart[i - LOOP_INSTRUCTIONS];

        if (late->nr_rops != early->nr_rops)
            fatal("derive_chart_period: row %i has %i ROPs, its counterpart %i\n",
                  i, late->nr_rops, early->nr_rops);

        for (int r = 0; r < late->nr_rops; r++) {
            const chart_rop_t *l = &late->rop[r];
            const chart_rop_t *e = &early->rop[r];

            if ((l->mark != e->mark) || (l->dispatch != e->dispatch + period)
                || (l->exec != e->exec + period) || (l->result != e->result + period))
                fatal("derive_chart_period: row %i ROP %i is not row %i ROP %i shifted\n"
                      "by %i. The chart's second iteration is not its first repeated, so\n"
                      "the second block has no origin that can be derived from it.\n",
                      i, r, i - LOOP_INSTRUCTIONS, r, period);

            /* A retire past the right-hand edge of the chart, or one the chart
               carries on only one of the two rows, is not a figure to shift. */
            if ((l->retire > 0) && (e->retire > 0) && (l->retire != e->retire + period))
                fatal("derive_chart_period: row %i ROP %i retires in %i, not the %i its\n"
                      "counterpart one period earlier implies.\n",
                      i, r, l->retire, e->retire + period);
        }
    }

    return period;
}

/* ------------------------------------------------------------------ */
/* Comparison                                                          */
/* ------------------------------------------------------------------ */

static char
rop_mark(int type)
{
    switch (type) {
        case ROP_LD:
            return 'L';
        case ROP_ST:
            return 'S';
        case ROP_ALU:
        case ROP_ALU0:
        case ROP_ALU1:
            return 'A';
        case ROP_BRN:
            return 'B';
        case ROP_FMUL:
            return 'M';
        case ROP_FADD:
            return '+';
        case ROP_FMV:
            return 'V';
        case ROP_FPFILL:
            return 'f';
        case ROP_NONE:
            return '.';
        default:
            return '?';
    }
}

/* dispatch/exec/result/retire as one column, with retire printed as "--" where
   the chart does not carry one to compare. */
/* Four ints of up to eleven characters, three slashes and the terminator. */
#define FIGURES_LEN 48

static const char *
figures(char *buf, int dispatch, int exec, int result, int retire)
{
    if (retire < 0)
        sprintf(buf, "%2i/%2i/%2i/--", dispatch, exec, result);
    else
        sprintf(buf, "%2i/%2i/%2i/%2i", dispatch, exec, result, retire);
    return buf;
}

/* Derived by derive_chart_period() before any cell is compared. */
static int chart_period;

static int failed;
static int checks;
static int departures;
static int stale;
static int inherited;

/* Which column each mismatch landed in. A residual concentrated in one column
   names what is missing far better than a total does. */
enum {
    FIGURE_DISPATCH = 0,
    FIGURE_EXEC,
    FIGURE_RESULT,
    FIGURE_RETIRE,
    NR_FIGURES
};
static const char *const figure_name[NR_FIGURES] = { "dispatch", "exec", "result", "retire" };
static int               figure_failed[NR_FIGURES];

/* Compare one figure of one cell against the chart run -- the scheduler with
   the chart's own injectable departures forced back in. A figure annotated
   with a departure that cannot be injected is not held against the model, but
   it is still required to actually differ: silently passing would mean the
   annotation had gone stale against a changed model.

   Returns non-zero if the model is at fault. */
static int
compare_figure(char **detail, int figure, int got, int want, departure_t depart)
{
    const char *what = figure_name[figure];

    if (departure_is_injectable(depart))
        fatal("compare_figure: %s carries an injectable departure as an annotation.\n"
              "The chart run reproduces those; annotating one hides a real mismatch.\n", what);

    if (depart == DEPART_NONE) {
        if (got == want)
            return 0;
        *detail += sprintf(*detail, " %s%+i", what, got - want);
        figure_failed[figure]++;
        return 1;
    }

    if (got == want) {
        *detail += sprintf(*detail, " %s matches a cell recorded as unreachable"
                                    " -- re-check its departure", what);
        stale++;
        return 1;
    }

    *detail += sprintf(*detail, " %s%+i (%s)", what, got - want, departure_text[depart]);
    departures++;
    return 0;
}

/* One figure of the model run beside the chart run. The difference is what the
   shipping model gains by not carrying the chart's departures, propagated
   through the scheduler rather than annotated by hand. */
static void
note_inherited(char **detail, const char *what, int model, int chart_figure)
{
    if (model == chart_figure)
        return;

    *detail += sprintf(*detail, " %s%+i", what, model - chart_figure);
    inherited++;
}

static void
compare_runs(void)
{
    for (int i = 0; i < CHART_ROWS; i++) {
        const chart_ins_t *want   = &chart[i];
        const trace_ins_t *got    = &chart_trace.ins[i];
        const trace_ins_t *mdl    = &model_trace.ins[i];
        int                cr     = 0;

        for (int r = 0; r < got->nr_rops; r++) {
            const trace_rop_t *rop  = &got->rop[r];
            const trace_rop_t *mrop = &mdl->rop[r];
            char               mark = rop_mark(rop->type);
            int                dispatch;
            int                exec;
            int                result;
            int                retire;

            /* The model's clock restarts at zero in every block, so the
               block's own origin on the chart's timeline goes back on. */
            int shift = chart_trace.base - (got->block * chart_period);

            dispatch = rop->dispatch - shift;
            exec     = rop->exec - shift;
            result   = rop->result - shift;
            retire   = got->retire - shift;

            /* The fpfill ROP has no row in the chart: it is merged with the FP
               ROP it precedes. Print it so the trace stays readable, but there
               is nothing to compare it against. */
            if (rop->type == ROP_FPFILL) {
                char buf[FIGURES_LEN];

                printf("%-26s %c   %-12s %-12s  (merged, no chart row)\n",
                       r ? "" : want->text, mark, "--",
                       figures(buf, dispatch, exec, result, retire));
                continue;
            }

            if (cr >= want->nr_rops) {
                char buf[FIGURES_LEN];

                printf("%-26s %c   %-12s %-12s  EXTRA ROP\n",
                       r ? "" : want->text, mark, "--",
                       figures(buf, dispatch, exec, result, retire));
                failed++;
                continue;
            }

            {
                const chart_rop_t *wr  = &want->rop[cr++];
                char               detail[256];
                char              *p   = detail;
                char               inh[128];
                char              *ip  = inh;
                const char        *why;
                int                bad = 0;
                int                before;

                checks++;
                *p = *ip = '\0';

                if (mark != wr->mark) {
                    p += sprintf(p, " unit %c for %c", mark, wr->mark);
                    bad = 1;
                }

                before = departures;
                bad |= compare_figure(&p, FIGURE_DISPATCH, dispatch, wr->dispatch, wr->depart_dispatch);
                bad |= compare_figure(&p, FIGURE_EXEC, exec, wr->exec, wr->depart_exec);
                bad |= compare_figure(&p, FIGURE_RESULT, result, wr->result, wr->depart_result);
                if ((wr->retire != RETIRE_NOT_SHOWN) && (wr->retire != RETIRE_NOT_COMPARED))
                    bad |= compare_figure(&p, FIGURE_RETIRE, retire, wr->retire, wr->depart_retire);

                {
                    int mshift = model_trace.base - (mdl->block * chart_period);

                    note_inherited(&ip, "dispatch", mrop->dispatch - mshift, dispatch);
                    note_inherited(&ip, "exec", mrop->exec - mshift, exec);
                    note_inherited(&ip, "result", mrop->result - mshift, result);
                    if (wr->retire != RETIRE_NOT_COMPARED)
                        note_inherited(&ip, "retire", mdl->retire - mshift, retire);
                }

                if (bad) {
                    why = "MISMATCH";
                    failed++;
                } else if (departures != before)
                    why = "departure";
                else
                    why = "ok";

                {
                    char cbuf[FIGURES_LEN];
                    char rbuf[FIGURES_LEN];
                    int  want_retire = wr->retire;

                    /* Both RETIRE_NOT_SHOWN and RETIRE_NOT_COMPARED print as
                       "--": nothing in that column is compared, for different
                       reasons the comments above give. */
                    if (want_retire == RETIRE_NOT_SHOWN)
                        want_retire = -1;

                    printf("%-26s %c   %-12s %-12s %-9s%s\n",
                           r ? "" : want->text, wr->mark,
                           figures(cbuf, wr->dispatch, wr->exec, wr->result, want_retire),
                           figures(rbuf, dispatch, exec, result,
                                   (want_retire < 0) ? -1 : retire),
                           why, detail);
                }

                if (*inh)
                    printf("%-26s %-3s %-12s %-12s %-9s%s\n", "", "", "", "", "model run:", inh);
            }
        }

        if (cr < want->nr_rops) {
            printf("%-26s        %-14s   %s\n", "", "", "MISSING ROP rows");
            failed += want->nr_rops - cr;
        }
    }
}

/* Prove that pricing the decode stage leaves nothing behind.

   codegen_timing_k5_jump_cycles() has to know what flushing the decode stage
   would cost without flushing it for good, because the recompiler keeps
   decoding past a branch it saw fall through. It does that by saving the
   scheduler's state, flushing, reading the cost and putting the state back --
   and the save is a written-out list of fields, which is exactly the kind of
   list that goes stale when the model grows one.

   So it is not trusted. The same block is run again with that speculative
   flush taken after every single instruction, and every cycle of the result
   has to match the run where it never happened. A field left out of the save
   moves a cycle here. */
static void
check_pricing_is_inert(void)
{
    if (priced_trace.nr_ins != model_trace.nr_ins)
        fatal("pricing the decode stage changed the schedule: %i instructions with it,\n"
              "%i without. codegen_timing_k5_jump_cycles() is not restoring the state it\n"
              "saves -- k5_flush_state_t is missing a field.\n",
              priced_trace.nr_ins, model_trace.nr_ins);

    if (priced_trace.base != model_trace.base)
        fatal("pricing the decode stage moved the first execute cycle, %i against %i.\n"
              "k5_flush_state_t is missing a field.\n", priced_trace.base, model_trace.base);

    for (int i = 0; i < model_trace.nr_ins; i++) {
        const trace_ins_t *a = &model_trace.ins[i];
        const trace_ins_t *b = &priced_trace.ins[i];

        if ((a->nr_rops != b->nr_rops) || (a->retire != b->retire) || (a->block != b->block))
            fatal("pricing the decode stage changed instruction %i: %i ROPs retiring in %i,\n"
                  "against %i ROPs retiring in %i. k5_flush_state_t is missing a field.\n",
                  i, b->nr_rops, b->retire, a->nr_rops, a->retire);

        for (int r = 0; r < a->nr_rops; r++)
            if ((a->rop[r].type != b->rop[r].type) || (a->rop[r].dispatch != b->rop[r].dispatch)
                || (a->rop[r].exec != b->rop[r].exec) || (a->rop[r].result != b->rop[r].result))
                fatal("pricing the decode stage changed instruction %i ROP %i:\n"
                      "  without pricing  type %i  %i/%i/%i\n"
                      "  with pricing     type %i  %i/%i/%i\n"
                      "k5_flush_state_t is missing a field.\n",
                      i, r, a->rop[r].type, a->rop[r].dispatch, a->rop[r].exec, a->rop[r].result,
                      b->rop[r].type, b->rop[r].dispatch, b->rop[r].exec, b->rop[r].result);
    }
}

int
main(void)
{
    /* The chart is a model 0 document: table 2-3 prints FMUL at the model 0
       latency. It contains no form that splits, so this decides nothing
       here -- it is set so that the generation is never left to a default. */
    k5_model_1_2 = 0;

    for (int i = 0; i < ITERATIONS; i++)
        memcpy(&image[BLOCK_BASE + (i * LOOP_BYTES)], loop_bytes, LOOP_BYTES);

    chart_period = derive_chart_period();

    run_block(&model_trace, 0);

    price_after_every_instruction = 1;
    run_block(&priced_trace, 0);
    price_after_every_instruction = 0;
    check_pricing_is_inert();

    multiply_departure_cycles = derive_multiply_departure();
    run_block(&chart_trace, 1);

    if (chart_trace.nr_ins < CHART_ROWS)
        fatal("only %i instructions traced, chart has %i rows\n", chart_trace.nr_ins, CHART_ROWS);
    if (model_trace.nr_ins != chart_trace.nr_ins)
        fatal("the two runs scheduled different numbers of instructions\n");

    printf("SDG table 2-2, AMD pub 20007D/0 p.56\n");
    printf("Scored against the chart run: the same scheduler with the chart's own\n");
    printf("injectable departures forced back in, so a cell downstream of one is held\n");
    printf("to what the chart's rules produce. Figures are dispatch/exec/result/retire.\n");
    printf("The chart's multiply runs %i cycle(s) longer than the model's, derived from the\n"
           "two runs and injected on every fmul ROP.\n\n",
           multiply_departure_cycles);
    printf("%-26s %-3s %-13s %-13s %s\n", "instruction", "rop", "chart", "chart run", "");
    printf("--------------------------------------------------------------------------------\n");

    compare_runs();

    printf("--------------------------------------------------------------------------------\n");
    printf("%i of %i chart ROPs reproduced, %i carrying a departure the chart run cannot\n"
           "reach; %i mismatched. %i figure(s) differ between the model run and the chart\n"
           "run, which is the chart's departures propagating.\n",
           checks - failed, checks, departures, failed, inherited);

    if (failed) {
        printf("mismatched figures by column:");
        for (int f = 0; f < NR_FIGURES; f++)
            printf("  %s %i", figure_name[f], figure_failed[f]);
        printf("\n");
    }

    for (int d = DEPART_NONE + 1; d <= DEPART_RETIRE_DEPTH; d++)
        if (departure_is_injectable(d) && !departure_fired[d]) {
            printf("departure \"%s\" changed nothing in the chart run. An injection that\n"
                   "fires on no cell has gone stale against a changed model -- re-derive it.\n",
                   departure_text[d]);
            failed++;
        }

    if (stale)
        printf("%i figure(s) recorded as unreachable now match. Re-derive those departures\n"
               "before removing the annotation -- the chart has not changed, so the model has.\n", stale);
    if (!failed)
        printf("PASS -- every cell the chart can express is reproduced.\n");

    if (chart_trace.nr_ins > CHART_ROWS) {
        printf("\n%i further instructions were scheduled past the right edge of the chart:\n",
               chart_trace.nr_ins - CHART_ROWS);
        for (int i = CHART_ROWS; i < chart_trace.nr_ins; i++) {
            const trace_ins_t *ins = &model_trace.ins[i];

            printf("  instruction %-2i retire %2i  ", i, ins->retire - model_trace.base);
            for (int r = 0; r < ins->nr_rops; r++)
                printf("%c %i/%i/%i  ", rop_mark(ins->rop[r].type),
                       ins->rop[r].dispatch - model_trace.base,
                       ins->rop[r].exec - model_trace.base,
                       ins->rop[r].result - model_trace.base);
            printf("\n");
        }
    }

    return failed ? 1 : 0;
}
