/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          AMD-K5 instruction timing model.
 *
 *          Sources, and nothing else:
 *
 *            SDG   AMD publication 20007D/0, AMD-K5 Processor Software
 *                  Development Guide, September 1996. Chapter 2 gives the
 *                  per-instruction ROP decomposition and the dispatch,
 *                  execute and result cycle of every ROP (tables 2-1 and
 *                  2-3), which the generated tables carry verbatim.
 *            TRM   AMD publication 18524C/0, AMD-K5 Processor Technical
 *                  Reference Manual, November 1996. Sections 2.2.2 to
 *                  2.2.5 give the machine this file models: the byte
 *                  queue, the four converters, the execution units and
 *                  their reservation stations, and the reorder buffer.
 *
 *          The K5 and the K6 do not share a microarchitecture, so no
 *          structure or number here derives from codegen_timing_k6.c.
 *          Anything not read straight out of one of the two documents is
 *          either measured on an AMD-K5 PR133 (the disk results in
 *          src/cpu/tests/k5/silicon) or in the InstLatx64 dumps of five K5
 *          parts (src/cpu/tests/k5/extracted), or is a modelled inference,
 *          and the comment where it is used says which.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
#include <stddef.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include <86box/mem.h>
#include "cpu.h"
#include <86box/machine.h>
#include <86box/plat_unused.h>

#include "x86.h"
#include "x86_ops.h"
#include "x86seg_common.h"
#include "x87_sf.h"
#include "x87.h"
#include "386_common.h"
#include "codegen.h"
#include "codegen_ops.h"
#include "codegen_timing_common.h"
#include "codegen_timing_k5_defs.h"
#include "codegen_timing_k5_ins.h"
#include "codegen_timing_k5_tables.h"

/* Observation hook for the SDG table 2-2 test. The scheduler surfaces only a
   per-instruction cycle count to codegen_block_cycles, which is too coarse to
   check against a chart that marks every ROP's execute, result and retire
   cycle separately. Defined by the test, compiled out everywhere else. */
#ifdef K5_TIMING_TRACE
extern void k5_trace_rop(int rop_index, int rop_type, int dispatch, int exec, int result);
extern void k5_trace_retire(int nr_rops, int cycle);
/* Second half of the same hook. Where table 2-2 draws one of the machine's
   rules differently from the rest of chapter 2, the test hands that drawing
   back to the scheduler through these, so that every cell downstream of the
   difference moves the way the chart's own rules would move it. A chart cell
   is then scored against a schedule built under the chart's premises rather
   than against the shipping model's, which is the only way to tell a wrong
   model from a chart that is wrong upstream. Both return cycles to add. */
extern int k5_trace_exec_departure(int rop_index, int rop_type);
extern int k5_trace_result_departure(int rop_index, int rop_type);
#    define K5_EXEC_DEPARTURE(rop_index, rop_type)   k5_trace_exec_departure(rop_index, rop_type)
#    define K5_RESULT_DEPARTURE(rop_index, rop_type) k5_trace_result_departure(rop_index, rop_type)
#else
#    define k5_trace_rop(rop_index, rop_type, dispatch, exec, result) ((void) 0)
#    define k5_trace_retire(nr_rops, cycle)                           ((void) 0)
#    define K5_EXEC_DEPARTURE(rop_index, rop_type)                    0
#    define K5_RESULT_DEPARTURE(rop_index, rop_type)                  0
#endif

/* Second observation hook, for the throughput test. An opcode AMD's tables do
   not cover falls through to k5_ins_undocumented, and a form charged that way
   that happens to match silicon has confirmed nothing -- the placeholder's
   figure is a default, not a decomposition. The test needs to tell the two
   apart, and cannot: the tables are static here.

   The second counter is the same argument one step on. A form the tables do
   not cover can also be given a decomposition taken from the dumps, and it
   then stops reaching the placeholder -- so without this it would silently
   join the count of forms AMD's tables document, which is the one number the
   coverage hook exists to keep honest. Matching silicon is not evidence when
   silicon is where the figure came from.

   Both are defined by the test and compiled out everywhere else, so the
   shipping object is unchanged. */
/* Which K5 generation is being timed. Zero is the SSA/5 (CPUID model 0), one
   is the 5k86 (models 1, 2 and 3), and the difference is real: the dumps split
   FMUL two to one between them. cpu.c sets it from cpu_s->cpu_type when the
   model is selected, so the default only decides what a caller that never sets
   it gets, and the tests all set it. It is the 5k86 because five of the eight
   K5 rows in cpu_table.c are 5k86 rows, and because model 3 -- which nothing
   in the corpus measures at all -- is assumed to behave like models 1 and 2
   rather than like the part they replaced. */
int k5_model_1_2 = 1;

#ifdef K5_TIMING_COVERAGE
int k5_undocumented_charges = 0;
int k5_silicon_charges      = 0;
#    define K5_COUNT_UNDOCUMENTED() (k5_undocumented_charges++)
#    define K5_COUNT_SILICON(ins)   ((ins)->silicon ? k5_silicon_charges++ : 0)
/* Third counter on the same hook. The reservation-station depths (TRM 2.2.3)
   are the one structural limit in this file that no cycle figure reports: a
   station fills only with ROPs already queued behind their own unit, so the
   dispatch stall it causes never pushes a ROP past the cycle that unit would
   have made it wait anyway. It is real hardware and it is worth enforcing, but
   a rule nothing can fail is a rule that rots. This counts every time a ROP is
   put into a station that is already full, which is what the model did on
   thousands of dispatches before the limit existed, and the test fails on a
   non-zero count. */
int k5_station_overflows = 0;
#    define K5_COUNT_STATION_OVERFLOW() (k5_station_overflows++)
#else
#    define K5_COUNT_UNDOCUMENTED()     ((void) 0)
#    define K5_COUNT_SILICON(ins)       ((void) 0)
#    define K5_COUNT_STATION_OVERFLOW() ((void) 0)
#endif

/* TRM 2.2.3: two ALUs, two load/store units, one branch unit, one FPU, all
   working in parallel. The FPU issues one ROP per clock from its two-entry
   reservation station into whichever of its pipes the ROP names, so it is one
   schedulable resource and not three. */
enum {
    K5_UNIT_ALU0 = 0,
    K5_UNIT_ALU1,
    K5_UNIT_LS0,
    K5_UNIT_LS1,
    K5_UNIT_BRN,
    K5_UNIT_FPU,
    K5_NR_UNITS
};

static const uint32_t k5_unit_rop_mask[K5_NR_UNITS] = {
    [K5_UNIT_ALU0] = (1 << ROP_ALU) | (1 << ROP_ALU0),
    [K5_UNIT_ALU1] = (1 << ROP_ALU) | (1 << ROP_ALU1),
    [K5_UNIT_LS0]  = (1 << ROP_LD) | (1 << ROP_ST),
    [K5_UNIT_LS1]  = (1 << ROP_LD) | (1 << ROP_ST),
    [K5_UNIT_BRN]  = (1 << ROP_BRN),
    [K5_UNIT_FPU]  = (1 << ROP_FADD) | (1 << ROP_FMUL) | (1 << ROP_FMV)
};

#define ROP_IS_FP(t) ((t) == ROP_FADD || (t) == ROP_FMUL || (t) == ROP_FMV)

/* The reservation stations, which are not the same set as the units: the two
   load/store units share one station (TRM 2.2.3), and the FPU's pipes share
   one because the FPU issues one ROP per clock. */
enum {
    K5_ST_LS = 0,
    K5_ST_BRN,
    K5_ST_FPU,
    K5_ST_ALU0,
    K5_ST_ALU1,
    K5_NR_STATIONS
};

/* TRM 2.2.3 gives every unit "its own FIFO reservation station with two or
   four entries" and the unit paragraphs give the numbers: "Both ALUs have
   two-entry reservation stations", the FPU issues "from its 2-entry
   reservation station", "The branch unit has a 2-entry reservation station",
   and the load/store pair share "a 4-entry reservation station". */
static const int k5_station_depth[K5_NR_STATIONS] = {
    [K5_ST_LS] = 4, [K5_ST_BRN] = 2, [K5_ST_FPU] = 2, [K5_ST_ALU0] = 2, [K5_ST_ALU1] = 2
};

/* Enough to hold a full station plus a whole group's worth arriving on top of
   it, which is the most that can be resident between two purges. */
#define K5_STATION_SLOTS 8

/* TRM 2.2.2: the four converters dispatch up to four ROPs per clock. */
#define K5_DISPATCH_WIDTH 4
/* The longest dispatch cycle a template may carry. Every row AMD prints sits
   inside three; the microcoded forms it never costed run far longer, and
   the x87 transcendentals are the longest of them -- FPTAN costs 423 cycles
   net on the part -- with ENTER at nesting level 31 at seventy-odd.
   A template expresses a sequence longer than its ROP list by putting its
   last ROP on the clock the sequence ends, which is how AMD's own microcoded
   rows are drawn and what decode_timestamp already charges. */
#define K5_MAX_DISPATCH   512
/* TRM 2.2.5: the retirement unit retires up to four instructions per clock. */
#define K5_RETIRE_WIDTH   4
/* TRM 2.2.4: 16-entry reorder buffer, one entry allocated per dispatched ROP. */
#define K5_ROB_ENTRIES    16
/* TRM 2.2.2: decode shifts instruction bytes into a 16-byte byte queue. */
#define K5_BYTE_QUEUE     16

#define NR_REGS           8
/* CF, PF, AF, ZF, SF, OF and DF, in the order of the SRCDEP_CF..SRCDEP_DF bits
   in codegen_timing_common.h. */
#define NR_FLAGS          7

static int last_prefix;
static int prefixes;

static int decode_timestamp;
static int last_complete_timestamp;

static int unit_free_cycle[K5_NR_UNITS];
/* TRM 2.2.3: the load/store reservation station is dual-ported but the store
   buffer is single-ported, so the pair of units can retire two loads, or one
   load and one store, per clock. */
static int store_port_free_cycle;
/* What the model knows of a memory operand's address: an absolute
   displacement, a register-relative form with the registers' write versions
   and the whole displacement, a stack slot at a known offset from the block's
   entry stack pointer, or nothing. Two operands relate only where
   both are known the same way. */
enum { K5_ADDR_UNKNOWN, K5_ADDR_ABS, K5_ADDR_REG, K5_ADDR_STACK };

typedef struct k5_addr_t {
    int      kind;
    int      base;
    int      index;
    int      scale;
    uint32_t base_ver;
    uint32_t index_ver;
    int32_t  disp;
} k5_addr_t;

typedef struct k5_store_t {
    k5_addr_t addr;
    int       issue;
    /* When the data can be forwarded: the store ROP's own result, or the
       instruction's completion where the data comes later (an FP store). */
    int       result;
    int       late;
} k5_store_t;

/* TRM 2.2.3: a 4-entry store buffer. A load checks the entries still in it. */
#define K5_STORE_BUFFER 4
/* A load of an integer store's own address reads the buffer the clock after
   the store's result; the part reads every store-then-load pair at the
   same-bank figure whatever the address. */
#define K5_FORWARD_COST 1
/* An FP store's data is not forwarded: a load of its address reads the cache
   this many clocks after the store retires into it. Disk 7's ftol idiom,
   FISTP then MOV of the same dword, reads 8.00 against 4.50 for a MOV of
   another dword; three is the one figure that lands it. */
#define K5_FP_FORWARD_COST 3

/* Memory ROPs issue in program order. A load and a store share a clock only
   when they are not known to share a cache bank or line, and a younger load
   never shares one with an older store. */
static int        ls_last_issue;
static int        ls_last_type;
static int        ls_issued_in_cycle;
static k5_addr_t  ls_last_addr;
static k5_store_t recent_store[K5_STORE_BUFFER];
static int        nr_recent_store;
static uint32_t   reg_version[NR_REGS];
static int        sp_known;
static uint32_t   sp_delta;

/* Where fetchdat's first byte is, and how many of its bytes the recompiler
   filled: three, two after 0F (it reads four bytes at the opcode, or at the
   0F, and drops what it has used). An escape's fetchdat starts at the ModR/M,
   the byte before op_pc. */
static uint32_t k5_fetch_pc;
static int      k5_fetch_len;

/* Operand bytes start to start + len - 1, counted from fetchdat's first byte.
   The part compares whole addresses (TRM 2.2.3, 2.4.2), so a displacement,
   moffs or immediate reaching past fetchdat is read from the code, with
   nothing a guest can see; the recompiler marks every byte priced this way as
   code (codegen_timing_priced). */
static uint32_t
k5_operand(uint32_t fetchdat, int start, int len)
{
    uint32_t val = 0;

    for (int n = 0; n < len; n++) {
        int     b    = start + n;
        uint8_t byte = (b < k5_fetch_len) ? (uint8_t) (fetchdat >> (b * 8)) : codegen_peekb(cs + k5_fetch_pc + b);

        val |= (uint32_t) byte << (n * 8);
    }
    return val;
}

static int
k5_addr_related(const k5_addr_t *a, const k5_addr_t *b, int32_t *delta)
{
    if ((a->kind == K5_ADDR_UNKNOWN) || (b->kind == K5_ADDR_UNKNOWN) || (a->kind != b->kind))
        return 0;
    if (a->kind == K5_ADDR_REG) {
        if ((a->base != b->base) || (a->index != b->index) || (a->scale != b->scale)
            || (a->base_ver != b->base_ver) || (a->index_ver != b->index_ver))
            return 0;
    }
    /* Addresses wrap at 4 GB, as the part's adders do */
    *delta = (int32_t) ((uint32_t) a->disp - (uint32_t) b->disp);
    return 1;
}

/* Same 4-byte cache bank: address bits 3:2 (TRM 2.3.2, four banks interleaved
   on four-byte boundaries). Exact for absolute addresses; for the same base
   the difference of the displacements decides it whatever the base holds,
   when the accesses are aligned. */
static int
k5_addr_bank_same(const k5_addr_t *a, const k5_addr_t *b)
{
    int32_t d;

    if (!k5_addr_related(a, b, &d))
        return 0;
    if (a->kind == K5_ADDR_ABS)
        return ((a->disp ^ b->disp) & 0xc) == 0;
    return (d & 15) == 0;
}

/* Same 32-byte cache line. Exact for absolute addresses; the same base
   within a line's width of displacement is taken as the same line. */
static int
k5_addr_line_same(const k5_addr_t *a, const k5_addr_t *b)
{
    int32_t d;

    if (!k5_addr_related(a, b, &d))
        return 0;
    if (a->kind == K5_ADDR_ABS)
        return (a->disp >> 5) == (b->disp >> 5);
    return (d > -32) && (d < 32);
}

static int
k5_addr_same(const k5_addr_t *a, const k5_addr_t *b)
{
    int32_t d;

    return k5_addr_related(a, b, &d) && (d == 0);
}

/* Issue cycles of the ROPs still sitting in each reservation station. A ROP
   occupies an entry from the clock it is dispatched until the clock it issues,
   and a station with no free entry stalls dispatch of the whole group, because
   ROPs reach the stations in program order (TRM 2.2.3). Only the count and the
   issue cycles matter, not which entry. */
static int station_resident[K5_NR_STATIONS][K5_STATION_SLOTS];
static int station_nr_resident[K5_NR_STATIONS];

static int rob_free_cycle[K5_ROB_ENTRIES];
static int rob_head;
static int retire_timestamp;
static int retire_slots;
static int retire_stores;

/* Timestamp at which the last write to each register or stack slot is
   forwarded off the result bus. For a stack slot, fpu_st_pipe also records
   which FPU pipe produced the value, as a ROP type, or ROP_NONE where it did
   not come off the FPU at all.

   The pipe and not merely "the FPU" because SDG p.57 puts the fast-forward
   that skips the one-cycle format conversion "from the back end of a pipe to
   the front of any other pipe". Same pipe, or off the register file, a load
   or an ALU, and the conversion is paid. */
static int reg_available_timestamp[NR_REGS];
static int fpu_st_timestamp[8];
static int fpu_st_pipe[8];
/* Completion of the latest instruction that had an FP ROP, whatever it
   wrote. FNSTSW waits on this and not on a stack slot: measured behind a
   compare, a test, an add into st2 and an add issued a cycle behind a
   compare, and the read costs that writer's completion plus its own. */
static int fpu_last_completion;

/* The same, per flag. The ROB renames flags as it renames registers -- TRM
   2.2.4 calls it "speculative-state register renaming" without distinguishing
   the two -- so a flag consumer waits on the producer's result cycle exactly
   as a register consumer does, and the table 2-2 loop confirms it: the chart
   puts CMP's result in cycle 10 and executes JL in cycle 10.

   Tracked per flag rather than as one flags word because the instruction set
   does not write them as a unit. INC and DEC leave the carry alone, a rotate
   writes only the carry and the overflow, and the direction flag is a mode bit
   that only CLD, STD, POPF and IRET touch. Folding those together would charge
   stalls the hardware does not take. */
static int flag_available_timestamp[NR_FLAGS];

/* The 16-byte window of the instruction stream currently in the byte queue,
   and the decode cycle on which it arrived. The SDG charges the MROM entry
   penalty only to a microcoded instruction that was not already in the queue
   on the previous cycle, so the arrival cycle is what decides it. */
static uint32_t bq_window;
static int      bq_window_arrival;
static int      bq_valid;

/* TRM 2.2.1, SDG p.42: one prediction tag per 16-byte half of an
   instruction-cache line, 1024 of them -- the last byte executed in the
   half, whether the branch there was taken, and its successor index. Two
   taken branches in one half overwrite each other's tag, so each is
   predicted as the other was and both mispredict on every pass; one taken
   branch per half keeps its tag. The model keeps, per half, the last taken
   branch it saw there and whether that branch's penalty has been charged:
   the first of a pair pays when the second shows the pair up, so the block
   total is the part's. Kept across blocks, like the cache it lives in. */
#define K5_NR_HALVES  CODEGEN_TIMING_K5_HALVES
/* TRM 2.2.1: the instruction after a mispredicted branch dispatches no
   earlier than the branch ROP's result plus this. */
#define K5_MISPREDICT 3

/* A predicted taken branch, and what its misprediction would have cost:
   the clocks its successor dispatched ahead of the branch's result plus
   the penalty. That is what the second branch of a pair owes for it. */
typedef codegen_timing_k5_pred_t k5_pred_t;

/* A half's tag. Its layout is codegen.h's, so that the unroll replay's save
   and load hooks can carry the tags across a replayed pass. */
typedef codegen_timing_k5_tag_t k5_half_tag_t;

static k5_half_tag_t k5_half_tag[K5_NR_HALVES];
/* The uncharged branch the latest pair's second displaced from its tag,
   until that second is settled. */
static k5_pred_t     k5_first;
static int           k5_first_valid;
/* The predicted branch whose successor has yet to dispatch. */
static k5_pred_t    *k5_await;

enum { K5_OUTCOME_UNKNOWN, K5_OUTCOME_TAKEN, K5_OUTCOME_NOT_TAKEN };

/* The branch most recently decoded, until the instruction after it, or the
   block's end, settles what it costs. */
typedef struct k5_branch_t {
    int      active;
    int      conditional;
    uint32_t start;   /* first byte, prefixes included */
    uint32_t last;    /* last byte, the one the half's tag records */
    int      outcome;
    int      penalty; /* clocks the next fetch waits past the branch ROP's result */
    int      owes;    /* the tag held an uncharged branch: k5_first's deficit is due too */
    int      result;  /* the branch ROP's result, -1 until its group is flushed */
} k5_branch_t;

static k5_branch_t k5_branch;

typedef struct k5_decode_slot_t {
    const k5_instruction_t *ins;
    uint64_t                deps;
    uint32_t                fetchdat;
    int                     bit8;
    int                     op_32;
    /* The ModR/M or moffs operand's address and the stack slot, and which
       of the load and store ROPs take the stack one. */
    k5_addr_t               mem;
    k5_addr_t               stack;
    int                     stack_ld;
    int                     stack_st;
    /* A branch, by its first and last byte. */
    int                     branch;
    uint32_t                branch_start;
    uint32_t                branch_last;
} k5_decode_slot_t;

static const k5_addr_t *
k5_rop_addr(const k5_decode_slot_t *slot, int type)
{
    if (type == ROP_LD) {
        const k5_instruction_t *ins    = slot->ins;
        int                     fp     = 0;
        int                     stores = 0;

        /* The load ROP an x87 store template opens with is not a read of
           the target's data: FST and FSTP repeat at the part's four cycles
           whatever the store before them left in the buffer. */
        for (int c = 0; c < ins->nr_rops; c++) {
            fp     |= ROP_IS_FP(ins->rop[c].type);
            stores |= (ins->rop[c].type == ROP_ST);
        }
        if (fp && stores)
            return NULL;
        return slot->stack_ld ? &slot->stack : &slot->mem;
    }
    if (type == ROP_ST)
        return slot->stack_st ? &slot->stack : &slot->mem;
    return NULL;
}

/* The address form of a ModR/M memory operand, the displacement read whole. */
static void
k5_decode_modrm_addr(uint32_t fetchdat, int op_32, k5_addr_t *a)
{
    uint8_t modrm = fetchdat & 0xff;
    int     mod   = modrm >> 6;
    int     rm    = modrm & 7;

    a->kind  = K5_ADDR_REG;
    a->base  = -1;
    a->index = -1;
    a->scale = 0;
    a->disp  = 0;

    if (op_32 & 0x200) {
        int shift = 8;

        if (rm == 4) {
            uint8_t sib = (fetchdat >> 8) & 0xff;

            a->scale = sib >> 6;
            a->index = (((sib >> 3) & 7) == 4) ? -1 : ((sib >> 3) & 7);
            a->base  = (((sib & 7) == 5) && (mod == 0)) ? -1 : (sib & 7);
            shift    = 16;
        } else if (!((rm == 5) && (mod == 0)))
            a->base = rm;

        if (mod == 1)
            a->disp = (int8_t) k5_operand(fetchdat, shift / 8, 1);
        else if ((mod == 2) || ((mod == 0) && (a->base == -1)))
            a->disp = (int32_t) k5_operand(fetchdat, shift / 8, 4);
    } else {
        static const int8_t base16[8]  = { 3, 3, 5, 5, 6, 7, 5, 3 };
        static const int8_t index16[8] = { 6, 7, 6, 7, -1, -1, -1, -1 };

        if ((mod == 0) && (rm == 6))
            a->disp = (int16_t) k5_operand(fetchdat, 1, 2);
        else {
            a->base  = base16[rm];
            a->index = index16[rm];
            if (mod == 1)
                a->disp = (int8_t) k5_operand(fetchdat, 1, 1);
            else if (mod == 2)
                a->disp = (int16_t) k5_operand(fetchdat, 1, 2);
        }
    }

    if ((a->base == -1) && (a->index == -1)) {
        a->kind = K5_ADDR_ABS;
        return;
    }
    a->base_ver  = (a->base != -1) ? reg_version[a->base] : 0;
    a->index_ver = (a->index != -1) ? reg_version[a->index] : 0;
}

/* The fetchdat bytes holding a ModR/M operand's displacement, as a mask with
   bit n for byte n: the address relations above are priced on its value. */
static uint8_t
k5_disp_priced(uint32_t fetchdat, int addr32)
{
    int mod   = (fetchdat >> 6) & 3;
    int rm    = fetchdat & 7;
    int start = 1;
    int len   = 0;

    if (mod == 3)
        return 0;
    if (addr32) {
        if (rm == 4) {
            start = 2;
            if ((mod == 0) && (((fetchdat >> 8) & 7) == 5))
                len = 4;
        } else if ((mod == 0) && (rm == 5))
            len = 4;
        if (mod == 1)
            len = 1;
        else if (mod == 2)
            len = 4;
    } else {
        if ((mod == 0) && (rm == 6))
            len = 2;
        else if (mod == 1)
            len = 1;
        else if (mod == 2)
            len = 2;
    }
    return (uint8_t) (((1 << len) - 1) << start);
}

/* Work out what this instruction's memory ROPs address, and move the
   block's view of the stack pointer and the register versions past it. Only
   single-slot pushes and pops and an immediate ADD or SUB to SP keep the
   stack offset known; anything else that writes SP loses it. */
static void
k5_classify_addr(uint8_t opcode, uint8_t prefix, uint32_t fetchdat, int op_32, int bit8,
                 uint64_t deps, k5_decode_slot_t *slot)
{
    int      mod3       = ((fetchdat & 0xc0) == 0xc0);
    int      size       = (op_32 & 0x100) ? 4 : 2;
    int      push       = 0;
    int      pop        = 0;
    int      extra      = 0;
    int      sp_tracked = 0;
    int      modrm_mem  = 0;
    uint32_t modified   = get_dstdep_mask(deps, fetchdat, bit8);

    slot->mem.kind   = K5_ADDR_UNKNOWN;
    slot->stack.kind = K5_ADDR_UNKNOWN;
    slot->stack_ld   = 0;
    slot->stack_st   = 0;

    if (prefix == 0x0f) {
        if ((opcode == 0xa0) || (opcode == 0xa8))
            push = 1;
        else if ((opcode == 0xa1) || (opcode == 0xa9))
            pop = 1;
        else
            modrm_mem = (deps & MODRM) && !mod3;
    } else if ((prefix >= 0xd8) && (prefix <= 0xdf)) {
        modrm_mem = !mod3;
    } else {
        switch (opcode) {
            case 0x50: case 0x51: case 0x52: case 0x53:
            case 0x54: case 0x55: case 0x56: case 0x57:
            case 0x68: case 0x6a: case 0x9c:
            case 0x06: case 0x0e: case 0x16: case 0x1e:
            case 0xe8:
                push = 1;
                break;
            case 0x58: case 0x59: case 0x5a: case 0x5b:
            case 0x5c: case 0x5d: case 0x5e: case 0x5f:
            case 0x9d: case 0x07: case 0x17: case 0x1f:
            case 0xc3:
                pop = 1;
                break;
            case 0xc2:
                pop   = 1;
                extra = fetchdat & 0xffff;
                codegen_timing_priced |= 0x3;
                break;
            case 0xff:
                switch ((fetchdat >> 3) & 7) {
                    case 2:
                    case 6:
                        push      = 1;
                        modrm_mem = !mod3;
                        break;
                    case 3:
                        sp_known = 0;
                        modrm_mem = !mod3;
                        break;
                    default:
                        modrm_mem = !mod3;
                        break;
                }
                break;
            case 0x8f:
                pop       = 1;
                modrm_mem = !mod3;
                break;
            case 0x60:
                sp_delta  -= 8 * size;
                sp_tracked = 1;
                break;
            case 0x61:
                sp_delta  += 8 * size;
                sp_tracked = 1;
                break;
            case 0xc8: case 0xc9: case 0x9a: case 0xca: case 0xcb:
            case 0xcc: case 0xcd: case 0xce: case 0xcf:
                sp_known = 0;
                break;
            case 0x81:
            case 0x83:
                if (mod3 && ((fetchdat & 7) == 4) && ((((fetchdat >> 3) & 7) == 0) || (((fetchdat >> 3) & 7) == 5))) {
                    uint32_t imm;

                    if (opcode == 0x83)
                        imm = (uint32_t) (int8_t) k5_operand(fetchdat, 1, 1);
                    else if (op_32 & 0x100)
                        imm = k5_operand(fetchdat, 1, 4);
                    else
                        imm = (uint32_t) (int16_t) k5_operand(fetchdat, 1, 2);
                    sp_delta  += (((fetchdat >> 3) & 7) == 0) ? imm : -imm;
                    sp_tracked = 1;
                    codegen_timing_priced |= (opcode == 0x83) ? 0x2 : ((op_32 & 0x100) ? 0x1e : 0x6);
                } else
                    modrm_mem = (deps & MODRM) && !mod3;
                break;
            case 0xa0: case 0xa1: case 0xa2: case 0xa3:
                slot->mem.kind = K5_ADDR_ABS;
                slot->mem.disp = (int32_t) k5_operand(fetchdat, 0, (op_32 & 0x200) ? 4 : 2);
                codegen_timing_priced |= (op_32 & 0x200) ? 0xf : 0x3;
                break;
            default:
                modrm_mem = (deps & MODRM) && !mod3;
                break;
        }
    }

    if (modrm_mem) {
        k5_decode_modrm_addr(fetchdat, op_32, &slot->mem);
        codegen_timing_priced |= k5_disp_priced(fetchdat, op_32 & 0x200);
    }

    if (push) {
        slot->stack.kind = sp_known ? K5_ADDR_STACK : K5_ADDR_UNKNOWN;
        slot->stack.disp = (int32_t) (sp_delta - size);
        slot->stack_st   = 1;
        sp_delta        -= size;
        sp_tracked       = 1;
    }
    if (pop) {
        slot->stack.kind = sp_known ? K5_ADDR_STACK : K5_ADDR_UNKNOWN;
        slot->stack.disp = (int32_t) sp_delta;
        slot->stack_ld   = 1;
        sp_delta        += size + extra;
        sp_tracked       = 1;
    }
    if ((modified & (1 << 4)) && !sp_tracked)
        sp_known = 0;
    for (int c = 0; c < NR_REGS; c++)
        if (modified & (1 << c))
            reg_version[c]++;
}

/* ROPs a forming dispatch group has already directed at each reservation
   station. TRM 2.2.3 caps the group twice: four ROPs in total, and one ROP
   into any one station per clock. The load/store station is the exception the
   same section names -- it is shared between the two units and dual-ported, so
   it takes two, which is what lets table 2-2 dispatch two loads in its first
   cycle. An FP pair is one station entry (SDG p.57). */
typedef struct k5_stations_t {
    int ls;
    int brn;
    int fpu;
    int alu0;    /* ALU 0 only. */
    int alu1;    /* ALU 1 only. */
    int alu_any; /* Either ALU. */
} k5_stations_t;

/* One decode stage. Fastpath and MROM ROPs can not both be present in it
   (SDG p.44), so a microcoded instruction always occupies a stage alone.

   Named rather than anonymous so that it can be saved and put back by value:
   the jump hook has to find out what flushing this stage would cost without
   actually flushing it. */
typedef struct k5_decode_stage_t {
    int              nr_instr;
    int              nr_rops;
    int              microcoded;
    k5_stations_t    stations;
    k5_decode_slot_t slot[K5_DISPATCH_WIDTH];
    /* The last dispatch clock of the exit_slot sequence just flushed and
       the stations its last-clock ROPs took, or -1. The fastpath
       instructions that follow dispatch in that clock while they fit the
       four converters and those stations; a microcoded instruction, or one
       that does not fit, starts on the clock after the sequence. */
    int              tail_cycle;
    k5_stations_t    tail_stations;
    /* Set on the stage dispatching in tail_cycle. */
    int              in_tail;
} k5_decode_stage_t;

static k5_decode_stage_t decode_stage;

/* Everything decode_stage_flush_k5() writes to.

   codegen.c charges a block-ending jump through codegen_timing_jump_cycles(),
   and it has to, because the accumulator flush that carries whatever the model
   works out at block end is emitted after the jump's own code -- ropJO_common
   and its neighbours in codegen_ops_branch.c end the taken path with
   "MOV pc, dest; JMP codegen_exit_rout" and put the fall-through label after
   it, so a taken branch leaves the block before reaching that flush. Whatever
   is still sitting in the decode stage is therefore charged by this hook or
   not at all.

   Finding out what the stage would cost means flushing it, and the recompiler
   goes on decoding past a branch it saw fall through, so the flush has to be
   undone. Saved and restored by value. k5_probe_jump_cycles_inert() in the
   table 2-2 test proves this list is complete, by running a block with the
   speculative flush taken after every instruction and requiring the schedule
   to come out identical to one where it never ran. A field left out of here
   shows up there as a changed cycle, not as a silent drift. */
typedef struct k5_flush_state_t {
    int               decode_timestamp;
    int               last_complete_timestamp;
    int               unit_free_cycle[K5_NR_UNITS];
    int               store_port_free_cycle;
    int               ls_last_issue;
    int               ls_last_type;
    int               ls_issued_in_cycle;
    k5_addr_t         ls_last_addr;
    k5_store_t        recent_store[K5_STORE_BUFFER];
    int               nr_recent_store;
    uint32_t          reg_version[NR_REGS];
    int               sp_known;
    uint32_t          sp_delta;
    int               station_resident[K5_NR_STATIONS][K5_STATION_SLOTS];
    int               station_nr_resident[K5_NR_STATIONS];
    int               rob_free_cycle[K5_ROB_ENTRIES];
    int               rob_head;
    int               retire_timestamp;
    int               retire_slots;
    int               retire_stores;
    int               reg_available_timestamp[NR_REGS];
    int               fpu_st_timestamp[8];
    int               fpu_st_pipe[8];
    int               fpu_last_completion;
    int               flag_available_timestamp[NR_FLAGS];
    k5_decode_stage_t decode_stage;
    k5_branch_t       branch;
} k5_flush_state_t;

/* Set while a flush is being run only to price it. The trace hooks are
   suppressed for the duration: a speculative flush that reported ROPs would
   put ROPs into the table 2-2 trace that the model never dispatched. */
static int k5_pricing;

/* A branch known to be taken meets its half's tag. Holding nothing or this
   branch: predicted. Holding another branch: mispredicted, and if that one
   was never charged its own penalty comes due here too. With write clear
   the tag is only read, which is how jump_cycles prices a taken exit. */
static int
k5_branch_taken(uint32_t start, uint32_t last, int write, int *owes)
{
    uint32_t       half    = last >> 4;
    k5_half_tag_t *tag     = &k5_half_tag[half % K5_NR_HALVES];
    int            held    = tag->valid && (tag->half == half);
    int            other   = held && (tag->pred.start != start);
    int            penalty = 0;

    *owes = 0;
    if (other) {
        penalty = K5_MISPREDICT;
        if (!tag->charged) {
            if (write) {
                *owes          = 1;
                k5_first       = tag->pred;
                k5_first_valid = 1;
                if (k5_await == &tag->pred)
                    k5_await = &k5_first;
            } else if (tag->pred.deficit > 0)
                penalty += tag->pred.deficit;
        }
    }
    if (write && (!held || other)) {
        if (k5_await == &tag->pred)
            k5_await = NULL;
        tag->valid        = 1;
        tag->half         = half;
        tag->charged      = (penalty > 0);
        tag->pred.start   = start;
        tag->pred.result  = -1;
        tag->pred.deficit = -1;
    }
    return penalty;
}

/* The record a predicted branch's result and deficit go to: the tag that
   holds it uncharged, or k5_first once a pair's second displaced it. */
static k5_pred_t *
k5_pred_of(uint32_t start, uint32_t last)
{
    uint32_t       half = last >> 4;
    k5_half_tag_t *tag  = &k5_half_tag[half % K5_NR_HALVES];

    if (k5_first_valid && (k5_first.start == start))
        return &k5_first;
    if (tag->valid && (tag->half == half) && (tag->pred.start == start) && !tag->charged)
        return &tag->pred;
    return NULL;
}

/* The successor of the awaited branch dispatches: what the branch's
   misprediction would have held it to, less what it got. */
static void
k5_pred_successor(int dispatch)
{
    if (k5_await && (k5_await->result >= 0)) {
        int d = k5_await->result + K5_MISPREDICT - dispatch;

        k5_await->deficit = (d > 0) ? d : 0;
    }
    k5_await = NULL;
}

/* The penalty a settled taken branch holds the fetch for. */
static int
k5_branch_penalty(void)
{
    int penalty = k5_branch.penalty;

    if (k5_branch.owes && k5_first_valid && (k5_first.deficit > 0))
        penalty += k5_first.deficit;
    if (k5_branch.owes)
        k5_first_valid = 0;
    return penalty;
}

/* Bytes of a ModR/M operand, SIB and displacement included. */
static int
k5_modrm_len(uint32_t fetchdat, int addr32)
{
    int mod = (fetchdat >> 6) & 3;
    int rm  = fetchdat & 7;
    int len = 1;

    if (mod == 3)
        return 1;
    if (addr32) {
        if (rm == 4) {
            len++;
            if ((mod == 0) && (((fetchdat >> 8) & 7) == 5))
                len += 4;
        }
        if ((mod == 0) && (rm == 5))
            len += 4;
        else if (mod == 1)
            len += 1;
        else if (mod == 2)
            len += 4;
    } else {
        if ((mod == 0) && (rm == 6))
            len += 2;
        else if (mod == 1)
            len += 1;
        else if (mod == 2)
            len += 2;
    }
    return len;
}

/* Which instructions are branches, where they end, and which the model
   knows taken as it decodes them. A conditional's outcome is settled later:
   by the harness stating it, or by where the block ends. */
static void
k5_classify_branch(uint8_t opcode, uint8_t prefix, uint32_t fetchdat, int op_32,
                   uint32_t op_pc, k5_decode_slot_t *slot)
{
    int cond   = 0;
    int uncond = 0;
    int bytes  = 0; /* operand bytes after the opcode */
    int imm    = (op_32 & 0x100) ? 4 : 2;

    slot->branch = 0;

    if (prefix == 0x0f) {
        if ((opcode & 0xf0) == 0x80) {
            cond  = 1;
            bytes = imm;
        }
    } else if ((prefix < 0xd8) || (prefix > 0xdf)) {
        switch (opcode) {
            case 0x70: case 0x71: case 0x72: case 0x73:
            case 0x74: case 0x75: case 0x76: case 0x77:
            case 0x78: case 0x79: case 0x7a: case 0x7b:
            case 0x7c: case 0x7d: case 0x7e: case 0x7f:
            case 0xe0: case 0xe1: case 0xe2: case 0xe3:
                cond  = 1;
                bytes = 1;
                break;
            case 0xeb:
                uncond = 1;
                bytes  = 1;
                break;
            case 0xe8:
            case 0xe9:
                uncond = 1;
                bytes  = imm;
                break;
            case 0x9a:
            case 0xea:
                uncond = 1;
                bytes  = imm + 2;
                break;
            case 0xc3:
            case 0xcb:
                uncond = 1;
                break;
            case 0xc2:
            case 0xca:
                uncond = 1;
                bytes  = 2;
                break;
            case 0xff:
                if ((((fetchdat >> 3) & 7) >= 2) && (((fetchdat >> 3) & 7) <= 5)) {
                    uncond = 1;
                    bytes  = k5_modrm_len(fetchdat, op_32 & 0x200);
                }
                break;
            default:
                break;
        }
    }
    if (!cond && !uncond)
        return;

    slot->branch          = 1;
    slot->branch_start    = op_pc - prefixes - 1;
    slot->branch_last     = op_pc + bytes - 1;
    k5_branch.active      = 1;
    k5_branch.conditional = cond;
    k5_branch.start       = slot->branch_start;
    k5_branch.last        = slot->branch_last;
    k5_branch.outcome     = uncond ? K5_OUTCOME_TAKEN : K5_OUTCOME_UNKNOWN;
    k5_branch.penalty     = 0;
    k5_branch.owes        = 0;
    k5_branch.result      = -1;
    if (uncond)
        k5_branch.penalty = k5_branch_taken(k5_branch.start, k5_branch.last, 1, &k5_branch.owes);
}

/* Add the ROPs this instruction dispatches in the group's own clock. ROPs
   carrying a later relative dispatch cycle belong to a later clock, and
   decode_timestamp already advances by the span that covers them. */
static void
k5_count_stations_at(const k5_instruction_t *ins, int clock, k5_stations_t *s)
{
    for (int c = 0; c < ins->nr_rops; c++) {
        const k5_rop_t *rop = &ins->rop[c];

        if (rop->dispatch != clock)
            continue;

        switch (rop->type) {
            case ROP_LD:
            case ROP_ST:
                s->ls++;
                break;
            case ROP_BRN:
                s->brn++;
                break;
            case ROP_FADD:
            case ROP_FMUL:
            case ROP_FMV:
                s->fpu++;
                break;
            case ROP_ALU0:
                s->alu0++;
                break;
            case ROP_ALU1:
                s->alu1++;
                break;
            case ROP_ALU:
                s->alu_any++;
                break;
            /* fpfill merges into the following FP ROP's station entry, and a
               nop ROP takes no station at all. */
            default:
                break;
        }
    }
}

/* Whether a group holding these counts can be dispatched in one clock.

   The either-ALU ROPs are counted rather than assigned as they arrive. A
   greedy assignment can reject a group that would fit: hand ALU 0 to a
   flexible ROP and a later ALU-0-only ROP has nowhere to go, when putting the
   flexible one on ALU 1 would have worked. Counting is exact for two
   stations. */
static void
k5_count_stations(const k5_instruction_t *ins, k5_stations_t *s)
{
    k5_count_stations_at(ins, 1, s);
}

static int
k5_stations_fit(const k5_stations_t *s)
{
    return (s->ls <= 2) && (s->brn <= 1) && (s->fpu <= 1)
        && (s->alu0 <= 1) && (s->alu1 <= 1)
        && ((s->alu0 + s->alu1 + s->alu_any) <= 2);
}

/* The station a unit takes its ROPs from. The two load/store units share one,
   which is why this is a map and not the identity. */
static const int k5_unit_station[K5_NR_UNITS] = {
    [K5_UNIT_ALU0] = K5_ST_ALU0, [K5_UNIT_ALU1] = K5_ST_ALU1, [K5_UNIT_LS0] = K5_ST_LS,
    [K5_UNIT_LS1] = K5_ST_LS,    [K5_UNIT_BRN] = K5_ST_BRN,   [K5_UNIT_FPU] = K5_ST_FPU
};

/* The station a ROP's entry sits in, knowable before the unit is: the two
   load/store units share a station, and an either-ALU ROP was bound to its
   ALU at the dispatch gate. -1 for a ROP that takes no entry (nop, fpfill)
   and for an either-ALU ROP past the gate's binding bound. */
static int
k5_rop_station(int type, int forced_unit)
{
    switch (type) {
        case ROP_LD:
        case ROP_ST:
            return K5_ST_LS;
        case ROP_BRN:
            return K5_ST_BRN;
        case ROP_FADD:
        case ROP_FMUL:
        case ROP_FMV:
            return K5_ST_FPU;
        case ROP_ALU0:
            return K5_ST_ALU0;
        case ROP_ALU1:
            return K5_ST_ALU1;
        case ROP_ALU:
            return (forced_unit == -1) ? -1 : k5_unit_station[forced_unit];
        default:
            return -1;
    }
}

/* Drop the entries that have issued by this cycle. An entry issued in the
   same clock a ROP is dispatched is free to take it: TRM 2.2.3 has issue and
   dispatch occur in one clock when the operands are ready and the unit is
   free. */
static void
k5_station_purge(int station, int cycle)
{
    int out = 0;

    for (int c = 0; c < station_nr_resident[station]; c++) {
        if (station_resident[station][c] > cycle)
            station_resident[station][out++] = station_resident[station][c];
    }
    station_nr_resident[station] = out;
}

/* Earliest cycle at which this station has room for n more ROPs. Entries
   issue in FIFO order, so waiting for the n-th oldest to go is what frees the
   n-th slot. */
static int
k5_station_earliest(int station, int n)
{
    int sorted[K5_STATION_SLOTS];
    int m    = station_nr_resident[station];
    int need = m + n - k5_station_depth[station];

    if (need <= 0)
        return 0;
    /* Only a resident entry can be waited for. A group asking for more room
       than the station has entries to give is one whose own ROPs arrive over
       several clocks and drain as they go -- the residents are all gone by
       then, and what is left is between the group and itself, which the
       dispatch cycles already order. */
    if (need > m)
        need = m;
    if (!need)
        return 0;

    memcpy(sorted, station_resident[station], m * sizeof(int));
    for (int i = 1; i < m; i++) {
        int key = sorted[i];
        int j   = i - 1;

        while ((j >= 0) && (sorted[j] > key)) {
            sorted[j + 1] = sorted[j];
            j--;
        }
        sorted[j + 1] = key;
    }

    return sorted[need - 1];
}

/* Take an entry at the cycle this ROP is dispatched, which is not always the
   cycle the group started on: a template whose ROPs carry dispatch cycles of
   their own arrives over several clocks, and entries freed in between are
   free for it. */
static void
k5_station_push(int station, int dispatch, int issue)
{
    k5_station_purge(station, dispatch);

    if (station_nr_resident[station] >= k5_station_depth[station])
        K5_COUNT_STATION_OVERFLOW();

    if (station_nr_resident[station] == K5_STATION_SLOTS) {
        /* Only reachable if an instruction's own later-cycle ROPs have piled
           past a full station, which the group gate does not cover. Evict the
           entry closest to issuing rather than lose the newest. */
        int oldest = 0;

        for (int c = 1; c < K5_STATION_SLOTS; c++)
            if (station_resident[station][c] < station_resident[station][oldest])
                oldest = c;
        station_resident[station][oldest] = issue;
        return;
    }

    station_resident[station][station_nr_resident[station]++] = issue;
}

/* Cycles from a ROP's execute cycle to the cycle a dependent may execute.

   SDG chapter 2's result column is the cycle the result reaches the result
   bus, and a dependent executes in that cycle rather than the one after it:
   table 2-2 puts CMP's result in cycle 10 and executes JL in cycle 10. So
   result - exec is the latency outright. Where the tables omit the result
   column the generated table repeats exec, and those ROPs still take a
   cycle. */
static int
k5_rop_latency(const k5_rop_t *rop)
{
    int latency = rop->result - rop->exec;

    return (latency < 1) ? 1 : latency;
}

/* Issue one ROP to its execution unit and return the cycle on which a
   dependent ROP may execute. The unit it went to comes back in *out_unit, or
   -1 for a ROP that reaches no unit.

   forced_unit is the ALU the dispatch gate already bound an either-ALU ROP
   to. TRM 2.2.3 has ROPs reach the reservation stations at dispatch, in
   program order, so the station is settled before the operands are: leaving
   the choice to issue time would let a ROP occupy an entry in one station and
   then execute out of the other. */
static int
k5_rop_issue(const k5_rop_t *rop, int earliest, int forced_unit, int *out_unit,
             const k5_addr_t *addr)
{
    static const k5_addr_t no_addr = { K5_ADDR_UNKNOWN, -1, -1, 0, 0, 0, 0 };
    uint32_t mask      = 1U << rop->type;
    int      best_unit = -1;
    int      issue;

    *out_unit = -1;

    /* A "nop" ROP takes a decode slot and a reorder-buffer entry but no
       execution unit, and an fpfill ROP is merged with the FP ROP that
       follows it into a single FPU reservation-station entry (SDG p.57), so
       neither of them consumes an issue slot of its own. */
    if ((rop->type == ROP_NONE) || (rop->type == ROP_FPFILL))
        return earliest + k5_rop_latency(rop);

    if ((forced_unit != -1) && (k5_unit_rop_mask[forced_unit] & mask))
        best_unit = forced_unit;
    else
        for (int c = 0; c < K5_NR_UNITS; c++) {
            if (!(k5_unit_rop_mask[c] & mask))
                continue;
            if ((best_unit == -1) || (unit_free_cycle[c] < unit_free_cycle[best_unit]))
                best_unit = c;
        }
    if (best_unit == -1)
        fatal("k5_rop_issue: no execution unit for ROP type %i\n", rop->type);
    *out_unit = best_unit;

    issue = earliest;
    if (unit_free_cycle[best_unit] > issue)
        issue = unit_free_cycle[best_unit];
    if ((rop->type == ROP_ST) && (store_port_free_cycle > issue))
        issue = store_port_free_cycle;

    if ((rop->type == ROP_LD) || (rop->type == ROP_ST)) {
        int floor = ls_last_issue + 1;

        if (!addr)
            addr = &no_addr;
        /* Two loads share a clock; a store shares one with an older load
           not known to be in its bank or line; a load never shares one
           with an older store. */
        if ((ls_last_issue >= 0) && (ls_issued_in_cycle < 2) && (ls_last_type == ROP_LD)
            && ((rop->type == ROP_LD)
                || (!k5_addr_bank_same(addr, &ls_last_addr) && !k5_addr_line_same(addr, &ls_last_addr))))
            floor = ls_last_issue;
        if (issue < floor)
            issue = floor;

        if (rop->type == ROP_LD) {
            for (int c = 0; c < K5_STORE_BUFFER; c++) {
                const k5_store_t *s = &recent_store[c];

                if (s->issue < 0)
                    continue;
                /* A load in the clock after a store to its bank waits one
                   more; a load of a store's own address waits for the data
                   to be forwardable. */
                if (k5_addr_bank_same(addr, &s->addr) && (issue == s->issue + 1))
                    issue = s->issue + 2;
                if (k5_addr_same(addr, &s->addr)) {
                    int fwd = s->result + (s->late ? K5_FP_FORWARD_COST : K5_FORWARD_COST);

                    if (issue < fwd)
                        issue = fwd;
                }
            }
        }

        if (issue == ls_last_issue)
            ls_issued_in_cycle++;
        else
            ls_issued_in_cycle = 1;
        ls_last_issue = issue;
        ls_last_type  = rop->type;
        ls_last_addr  = *addr;

        if (rop->type == ROP_ST) {
            k5_store_t *s = &recent_store[nr_recent_store++ % K5_STORE_BUFFER];

            s->addr   = *addr;
            s->issue  = issue;
            s->result = issue + k5_rop_latency(rop);
            s->late   = 0;
        }
    }

    /* The SDG's tables have a result column and no throughput column, so a
       ROP that does not pipeline cannot be written there. Occupancy is the
       template's own field, one for every ROP the tables reach and more only
       where silicon measures it.

       The store buffer's port takes the same occupancy. It is the only
       single-ported resource here, so it is the only place a store's cost can
       serialize: the two load/store units are interchangeable and a figure put
       on one of them is halved. That matters because the store port is what
       the measured string operations divide on -- MOVSB, MOVSD and STOSB all
       cost about four and a half cycles on the part and all of them store,
       while LODSB, SCASB and CMPSB cost one to three and none of them does.
       Every ROP the SDG's tables reach carries an occupancy of one, so this
       is the same clock it charged before for all of them. */
    unit_free_cycle[best_unit] = issue + rop->busy;
    if (rop->type == ROP_ST)
        store_port_free_cycle = issue + rop->busy;

    /* A move-pipe ROP held past its data-ready cycle by a busy unit has
       already been through the conversion its two-cycle latency mostly is,
       so its result anchors at data-ready rather than at issue -- one cycle
       in the unit is all that is left. The add and multiply pipes do real
       execution that cannot run early like this: charging them the same way
       collapses FILD's 5.00, measured on a K5 PR133, to 3.00. */
    if (rop->type == ROP_FMV) {
        int result = earliest + k5_rop_latency(rop);

        return (result > issue) ? result : issue + 1;
    }

    return issue + k5_rop_latency(rop);
}

/* In-order retirement, up to four instructions per clock. Frees this
   instruction's reorder-buffer entries.

   TRM 2.2.5: an instruction retires when the ROB writes the operands of all
   of its ROPs, so retirement is per x86 instruction and not per ROP. Only one
   store may be among the up to four instructions retiring together; a second
   store starts the next cycle.

   The one clock charged here is a floor, not a measurement. The TRM states
   the retire depth is variable and never pins it (page 2-4, and note 2 of
   figure 2-2 on page 2-5), and the first retire group of SDG table 2-2
   (page 56) contradicts every fixed depth, so one clock -- the least "one or
   more clocks after completion" allows -- is what the evidence supports. */
static void
k5_retire(const k5_instruction_t *ins, int completion)
{
    int t     = completion + 1;
    int store = 0;

    for (int c = 0; c < ins->nr_rops; c++)
        if (ins->rop[c].type == ROP_ST)
            store = 1;

    if (t < retire_timestamp)
        t = retire_timestamp;
    if (t == retire_timestamp) {
        if ((++retire_slots > K5_RETIRE_WIDTH) || (store && retire_stores)) {
            t++;
            retire_slots  = 1;
            retire_stores = 0;
        }
    } else {
        retire_slots  = 1;
        retire_stores = 0;
    }
    retire_stores += store;
    retire_timestamp = t;

    for (int c = 0; c < ins->nr_rops; c++) {
        rob_free_cycle[rob_head] = t;
        rob_head                 = (rob_head + 1) & (K5_ROB_ENTRIES - 1);
    }

    last_complete_timestamp = t;
}

/* Record where this instruction's results land, so that a later instruction
   reading them stalls until the result bus carries them.

   fp_pipe is every FP writer, which is what fpu_last_completion counts;
   fwd_pipe is the narrower question of whether a consumer can take the value
   off a pipe's back end. The two differ on an FP load and must stay separate:
   folding them costs the whole status-word family, which waits on the first. */
static void
k5_writeback(const k5_decode_slot_t *slot, int completion, int fp_pipe, int fwd_pipe)
{
    uint32_t regmask_modified  = get_dstdep_mask(slot->deps, slot->fetchdat, slot->bit8);
    uint64_t deps              = slot->deps;
    uint32_t flagmask_modified = get_dstflag_mask(deps);
    int      copy_src_ts       = -1;
    int      copy_src_pipe     = ROP_NONE;

    /* A pure FP register copy (FLD ST(i)) makes no new value, so a dependent
       forwards from the ORIGINAL: the copy propagates its source's
       availability instead of stamping its own completion. Measured on the
       part: FLD ST(1) + FSTP ST(0) chains at 2.00, pure FPU throughput,
       where stamping the copy's completion reads 3.00. */
    if (((deps & (FPU_PUSH | FPU_READ_STREG | FPU_WRITE_ST0)) == (FPU_PUSH | FPU_READ_STREG | FPU_WRITE_ST0))
        && !(deps & (FPU_POP | FPU_POP2 | FPU_WRITE_ST1 | FPU_WRITE_STREG | FPU_READ_ST0 | FPU_READ_ST1))) {
        int reg = slot->fetchdat & 7;

        copy_src_ts   = fpu_st_timestamp[reg];
        copy_src_pipe = fpu_st_pipe[reg];
    }

    for (int c = 0; c < NR_REGS; c++) {
        if (regmask_modified & (1 << c))
            reg_available_timestamp[c] = completion;
    }

    for (int c = 0; c < NR_FLAGS; c++) {
        if (flagmask_modified & (1 << c))
            flag_available_timestamp[c] = completion;
    }

    if ((fp_pipe != ROP_NONE) && (completion > fpu_last_completion))
        fpu_last_completion = completion;

    if (deps & FPU_POP) {
        for (int c = 0; c < 7; c++) {
            fpu_st_timestamp[c] = fpu_st_timestamp[c + 1];
            fpu_st_pipe[c]      = fpu_st_pipe[c + 1];
        }
        fpu_st_timestamp[7] = fpu_st_pipe[7] = 0;
    }
    if (deps & FPU_POP2) {
        for (int c = 0; c < 6; c++) {
            fpu_st_timestamp[c] = fpu_st_timestamp[c + 2];
            fpu_st_pipe[c]      = fpu_st_pipe[c + 2];
        }
        fpu_st_timestamp[6] = fpu_st_timestamp[7] = 0;
        fpu_st_pipe[6] = fpu_st_pipe[7] = 0;
    }
    if (deps & FPU_PUSH) {
        for (int c = 6; c >= 0; c--) {
            fpu_st_timestamp[c + 1] = fpu_st_timestamp[c];
            fpu_st_pipe[c + 1]      = fpu_st_pipe[c];
        }
        fpu_st_timestamp[0] = fpu_st_pipe[0] = 0;
    }

    if (deps & FPU_WRITE_ST0) {
        fpu_st_timestamp[0] = completion;
        fpu_st_pipe[0]      = fwd_pipe;
        if (copy_src_ts >= 0) {
            fpu_st_timestamp[0] = copy_src_ts;
            fpu_st_pipe[0]      = copy_src_pipe;
        }
    }
    if (deps & FPU_WRITE_ST1) {
        fpu_st_timestamp[1] = completion;
        fpu_st_pipe[1]      = fwd_pipe;
    }
    if (deps & FPU_WRITE_STREG) {
        int reg = slot->fetchdat & 7;

        if (deps & FPU_POP)
            reg--;
        if ((reg >= 0) && !((reg == 0) && (deps & FPU_WRITE_ST0)) && !((reg == 1) && (deps & FPU_WRITE_ST1))) {
            fpu_st_timestamp[reg] = completion;
            fpu_st_pipe[reg]      = fwd_pipe;
        }
    }
}

/* Earliest cycle any ROP of this instruction may execute, from its input
   dependencies, and which FPU pipe the operand it waits on was produced by.

   Read at dispatch rather than at decode. The four instructions of a dispatch
   group leave the decoder in the same cycle but issue out of their reservation
   stations independently (TRM 2.2.3), so one may depend on another beside it
   -- and a compare with the branch that reads its flags is the case that
   matters most. Sampling availability when the instruction was decoded made
   every such pair look independent. */
static int
k5_resolve_deps(const k5_decode_slot_t *slot, int *fp_src_pipe)
{
    uint64_t deps              = slot->deps;
    uint32_t regmask_required  = get_srcdep_mask(deps, slot->fetchdat, slot->bit8, slot->op_32);
    uint32_t flagmask_required = get_srcflag_mask(deps);
    int      earliest_exec     = 0;

    /* An instruction that pushes or pops reads the stack pointer as well as
       writing it, and the shared tables say so in a bit the register loop
       below cannot see: get_dstdep_mask turns IMPL_ESP into both
       REGMASK_IMPL_ESP and ESP itself, but on the source side it arrives
       only as REGMASK_IMPL_ESP, which is bit 8 and sits above the eight
       architectural registers. So the model was reading every stack chain as
       independent.

       The part says otherwise. PUSH r16 then POP r16 costs 3.00 cycles on
       silicon and the model charged 1.00; PUSH BP, MOV BP,SP, POP BP costs
       3.00 against 2.00; the four alternating memory pushes and pops of the
       MROM section cost 10.00 against 7.00. All three are chains through SP
       and nothing else.

       The Pentium model reads the same bit and deliberately breaks the
       dependency (codegen_timing_pentium.c), which is a statement about the
       Pentium's address generation and not about this part. */
    if (regmask_required & REGMASK_IMPL_ESP)
        regmask_required |= 1 << REG_ESP;

    *fp_src_pipe = ROP_NONE;

    for (int c = 0; c < NR_REGS; c++) {
        if ((regmask_required & (1 << c)) && (reg_available_timestamp[c] > earliest_exec))
            earliest_exec = reg_available_timestamp[c];
    }

    for (int c = 0; c < NR_FLAGS; c++) {
        if ((flagmask_required & (1 << c)) && (flag_available_timestamp[c] > earliest_exec))
            earliest_exec = flag_available_timestamp[c];
    }

    if (deps & FPU_READ_ST0) {
        if (fpu_st_timestamp[0] >= earliest_exec) {
            earliest_exec = fpu_st_timestamp[0];
            *fp_src_pipe  = fpu_st_pipe[0];
        }
    }
    if (deps & FPU_READ_ST1) {
        if (fpu_st_timestamp[1] >= earliest_exec) {
            earliest_exec = fpu_st_timestamp[1];
            *fp_src_pipe  = fpu_st_pipe[1];
        }
    }
    if (deps & FPU_READ_STREG) {
        int reg = slot->fetchdat & 7;

        if (fpu_st_timestamp[reg] >= earliest_exec) {
            earliest_exec = fpu_st_timestamp[reg];
            *fp_src_pipe  = fpu_st_pipe[reg];
        }
    }

    return earliest_exec;
}

/* Dispatch the accumulated decode stage. */
static void
decode_stage_flush_k5(void)
{
    int dispatch_base;
    int span = 1;
    /* Cycles of in-order dispatch stall accumulated inside this group. TRM
       2.2.3 dispatches ROPs to stations in program order, so a ROP held out
       of a full station holds every ROP behind it too. */
    int disp_stall = 0;
    /* Which ALU the gate bound each of the group's either-ALU ROPs to, in the
       order they appear in the group. A group is at most four ROPs unless it
       is one microcoded instruction, which is at most six. */
    int alu_any_unit[K5_MAX_ROPS];
    int alu_any_seen = 0;

    if (!decode_stage.nr_instr)
        return;

    dispatch_base = decode_stage.in_tail ? decode_timestamp - 1 : decode_timestamp;

    /* An entry tag is allocated at the top of the reorder buffer for every
       ROP dispatched (TRM 2.2.4), so the stage waits for the entries it needs
       to have retired.

       Each entry is needed in the clock its ROP dispatches, not in the clock
       the group starts. That is the same distinction the reservation stations
       make below, and it is what lets a microcoded sequence longer than the
       buffer is deep run at all: PUSHA and POPA back to back dispatch
       eighteen ROPs into sixteen entries, and on the part they cost 14.00
       cycles, which is exactly what each of them costs beside a stack
       adjustment. Entries retired during the first sequence are free for the
       second. */
    {
        int rop_index = 0;

        for (int i = 0; i < decode_stage.nr_instr; i++) {
            const k5_instruction_t *ins = decode_stage.slot[i].ins;

            for (int r = 0; r < ins->nr_rops; r++) {
                int idx = (rob_head + rop_index) & (K5_ROB_ENTRIES - 1);
                int d   = ins->rop[r].dispatch;
                int at;

                if (d < 1)
                    d = 1;
                at = rob_free_cycle[idx] - (d - 1);
                if (at > dispatch_base)
                    dispatch_base = at;
                rop_index++;
            }
        }
    }

    /* And for a free entry in every reservation station the group is about to
       put a ROP into. The whole group waits on the fullest of them: ROPs are
       dispatched in program order, so one that cannot go stops the ones
       behind it (TRM 2.2.3).

       Counted per relative dispatch cycle, not per group. Most groups put
       everything into one clock, but a template whose ROPs carry dispatch
       cycles of their own spreads across several, and a ROP arriving in the
       group's second clock needs an entry then rather than at the start.

       The either-ALU ROPs are placed here rather than left to issue time, so
       that the entry a ROP occupies and the unit it executes on are the same
       station. A unit idle at the dispatch clock is taken over a busy one,
       even into a station that has already received a ROP this clock; the
       per-station cap that formed the group does not bind this choice.
       Behind an ALU-0 hold, disk 5 shows two NOPs of one clock both hiding
       on ALU 1 (FNOP + 2 NOP 2.00 on the part), where the cap would have put
       the second on ALU 0 and cost a cycle. With both units idle or both
       busy, the untaken station, else the unit free soonest. */
    {
        /* Every (station, dispatch cycle) the group asks for, and how many
           ROPs it asks for there. A group is at most four instructions of at
           most K5_MAX_ROPS ROPs, so the list is short and bounded; it is a
           list rather than an array indexed by cycle because a microcoded
           sequence's last ROP can dispatch hundreds of clocks in -- FPTAN's
           does -- and an array that size would be memset on every flush. */
        int slot_station[K5_MAX_ROPS * K5_DISPATCH_WIDTH];
        int slot_cycle[K5_MAX_ROPS * K5_DISPATCH_WIDTH];
        int slot_count[K5_MAX_ROPS * K5_DISPATCH_WIDTH];
        int nr_slots  = 0;
        int nr_alu_any = 0;

        for (int c = 0; c < K5_NR_STATIONS; c++)
            k5_station_purge(c, dispatch_base);

        for (int i = 0; i < decode_stage.nr_instr; i++) {
            const k5_instruction_t *ins = decode_stage.slot[i].ins;

            for (int r = 0; r < ins->nr_rops; r++) {
                const k5_rop_t *rop = &ins->rop[r];
                int             station;
                int             d = rop->dispatch;
                int             found = -1;

                if (d < 1)
                    d = 1;
                if (d > K5_MAX_DISPATCH)
                    d = K5_MAX_DISPATCH;

                switch (rop->type) {
                    case ROP_LD:
                    case ROP_ST:
                        station = K5_ST_LS;
                        break;
                    case ROP_BRN:
                        station = K5_ST_BRN;
                        break;
                    case ROP_FADD:
                    case ROP_FMUL:
                    case ROP_FMV:
                        station = K5_ST_FPU;
                        break;
                    case ROP_ALU0:
                        station = K5_ST_ALU0;
                        break;
                    case ROP_ALU1:
                        station = K5_ST_ALU1;
                        break;
                    case ROP_ALU: {
                        int abs_d = dispatch_base + d - 1;
                        int idle0 = (unit_free_cycle[K5_UNIT_ALU0] <= abs_d);
                        int idle1 = (unit_free_cycle[K5_UNIT_ALU1] <= abs_d);
                        int n0    = 0;
                        int n1    = 0;
                        int unit;

                        /* ROPs of this group already bound to each ALU
                           station in this clock. */
                        for (int k = 0; k < nr_slots; k++) {
                            if (slot_cycle[k] != d)
                                continue;
                            if (slot_station[k] == K5_ST_ALU0)
                                n0 = slot_count[k];
                            if (slot_station[k] == K5_ST_ALU1)
                                n1 = slot_count[k];
                        }

                        /* An idle unit over a busy one, into a station that
                           has already taken a ROP this clock if that is
                           where the idle unit is, as long as the station has
                           an entry left. */
                        if (idle0 && !idle1
                            && ((station_nr_resident[K5_ST_ALU0] + n0) < k5_station_depth[K5_ST_ALU0]))
                            unit = K5_UNIT_ALU0;
                        else if (idle1 && !idle0
                            && ((station_nr_resident[K5_ST_ALU1] + n1) < k5_station_depth[K5_ST_ALU1]))
                            unit = K5_UNIT_ALU1;
                        else if (n0 && !n1)
                            unit = K5_UNIT_ALU1;
                        else if (n1 && !n0)
                            unit = K5_UNIT_ALU0;
                        else
                            unit = (unit_free_cycle[K5_UNIT_ALU0] <= unit_free_cycle[K5_UNIT_ALU1])
                                ? K5_UNIT_ALU0
                                : K5_UNIT_ALU1;

                        if (nr_alu_any < K5_MAX_ROPS)
                            alu_any_unit[nr_alu_any++] = unit;
                        station = k5_unit_station[unit];
                        break;
                    }
                    /* fpfill merges into the following FP ROP's entry (SDG
                       p.57) and a nop ROP reaches no unit, so neither takes
                       an entry of its own. */
                    default:
                        continue;
                }

                for (int k = 0; k < nr_slots; k++) {
                    if ((slot_station[k] == station) && (slot_cycle[k] == d)) {
                        found = k;
                        break;
                    }
                }
                if (found == -1) {
                    if (nr_slots == (int) (sizeof(slot_cycle) / sizeof(slot_cycle[0])))
                        fatal("decode_stage_flush_k5: more dispatch slots than a group can hold\n");
                    found                = nr_slots++;
                    slot_station[found]  = station;
                    slot_cycle[found]    = d;
                    slot_count[found]    = 0;
                }
                slot_count[found]++;
            }
        }

        /* Room for everything a station has taken from the group up to and
           including clock d, by the clock d falls on. A station holds its
           depth at any one instant and not over the whole span of a group, so
           anything past the depth is the group's own earlier ROPs draining
           and not a stall. */
        for (int k = 0; k < nr_slots; k++) {
            int cumulative = 0;
            int earliest;

            for (int m = 0; m < nr_slots; m++) {
                if ((slot_station[m] == slot_station[k])
                    && (slot_cycle[m] <= slot_cycle[k]))
                    cumulative += slot_count[m];
            }
            if (cumulative > k5_station_depth[slot_station[k]])
                cumulative = k5_station_depth[slot_station[k]];

            earliest = k5_station_earliest(slot_station[k], cumulative)
                     - (slot_cycle[k] - 1);
            if (earliest > dispatch_base)
                dispatch_base = earliest;
        }

        for (int c = 0; c < K5_NR_STATIONS; c++)
            k5_station_purge(c, dispatch_base);
    }

    for (int c = 0; c < decode_stage.nr_instr; c++) {
        const k5_decode_slot_t *slot        = &decode_stage.slot[c];
        const k5_instruction_t *ins         = slot->ins;
        int                     completion  = dispatch_base;
        int                     fp_dst_pipe = ROP_NONE;
        int                     fp_src_pipe;
        int                     earliest_exec = k5_resolve_deps(slot, &fp_src_pipe);
        int                     first_store   = nr_recent_store;
        int                     fp_result     = -1;
        int                     fpu_held      = -1;

        for (int r = 0; r < ins->nr_rops; r++) {
            const k5_rop_t *rop      = &ins->rop[r];
            int             dispatch = dispatch_base + rop->dispatch - 1 + disp_stall;
            int             exec     = dispatch_base + rop->exec - 1;
            int             forced   = -1;
            int             result;
            int             result_departure;

            if ((rop->type == ROP_ALU) && (alu_any_seen < K5_MAX_ROPS))
                forced = alu_any_unit[alu_any_seen++];

            /* A full station stalls dispatch until its head entry issues.
               The group gate above waits on residents from earlier groups;
               this is the group's own pileup, which that gate cannot see: a
               template's later ROPs arrive on their own cycles, and when a
               dependency keeps the earlier ones from issuing there is no
               entry to arrive into. */
            {
                int station = k5_rop_station(rop->type, forced);

                if (station != -1) {
                    k5_station_purge(station, dispatch);
                    if (station_nr_resident[station] >= k5_station_depth[station]) {
                        int room = k5_station_earliest(station, 1);

                        if (room > dispatch) {
                            disp_stall += room - dispatch;
                            dispatch = room;
                        }
                    }
                }
            }

            /* FNSTSW starts its sequence on the clock after the FPU's last
               writer has completed. Stalled at dispatch, not at execute: a
               template's later ROPs keep their dispatch columns through an
               execute stall, and the part moves the whole sequence. */
            if ((r == 0) && ins->fpu_sync && (fpu_last_completion + 1 > dispatch)) {
                disp_stall += fpu_last_completion + 1 - dispatch;
                dispatch = fpu_last_completion + 1;
            }

            /* The instruction after a predicted branch dispatches here. */
            if ((r == 0) && !k5_pricing && k5_await
                && !(slot->branch && (slot->branch_start == k5_await->start)))
                k5_pred_successor(dispatch);

            if (exec < dispatch)
                exec = dispatch;
            /* Dependencies are known per x86 instruction, not per ROP, so
               every ROP of the instruction waits on all of them. */
            if (earliest_exec > exec)
                exec = earliest_exec;
            /* SDG p.57: an operand fast-forwarded "from the back end of a
               pipe to the front of any other pipe" skips the one-cycle
               conversion to the internal format that the execute cycle
               otherwise includes. Into every pipe, the move/detect one
               included -- a store consumes through it. A value the same pipe
               produced pays it either way, as does one the writeback below
               marked unforwardable. */
            if (ROP_IS_FP(rop->type) && (rop->type != ROP_FPFILL)
                && (fp_src_pipe != ROP_NONE)
                && (fp_src_pipe != rop->type) && (exec > dispatch))
                exec--;

            /* The last FP ROP is the one whose result reaches the stack, so
               its pipe is the one a later operand would forward out of. */
            if (ROP_IS_FP(rop->type))
                fp_dst_pipe = rop->type;

            exec += K5_EXEC_DEPARTURE(r, rop->type);
            result_departure = K5_RESULT_DEPARTURE(r, rop->type);

            {
                int unit;

                result = k5_rop_issue(rop, exec, forced, &unit, k5_rop_addr(slot, rop->type));
                /* k5_rop_issue may push the ROP past the cycle asked for when
                   its unit is busy, and returns only the cycle a dependent may
                   run. The issue cycle is that minus the ROP's own latency. */
                if (unit != -1)
                    k5_station_push(k5_unit_station[unit], dispatch,
                                    result - k5_rop_latency(rop));
            }
            /* Not while the flush is only being priced -- those ROPs are
               about to be un-dispatched again. The departures above are
               applied either way, because the price has to be what the real
               flush will charge. */
            if (!k5_pricing)
                k5_trace_rop(r, rop->type, dispatch, result - k5_rop_latency(rop),
                             result + result_departure);
            result += result_departure;
            if (slot->branch && (rop->type == ROP_BRN)) {
                if (k5_branch.active && (k5_branch.start == slot->branch_start))
                    k5_branch.result = result;
                if (!k5_pricing) {
                    k5_pred_t *pred = k5_pred_of(slot->branch_start, slot->branch_last);

                    if (pred) {
                        pred->result = result;
                        k5_await     = pred;
                    }
                }
            }
            if (result > completion)
                completion = result;
            if (ROP_IS_FP(rop->type) && (result > fp_result))
                fp_result = result;
            /* An fpu_hold form's occupancy holds the FPU as well as the unit
               its ROP names, so what follows it into the FPU waits for the
               end of that occupancy and not for its result. */
            if (ins->fpu_hold) {
                int held = (result - k5_rop_latency(rop)) + rop->busy;

                if (held > fpu_held)
                    fpu_held = held;
            }

            /* A stalled dispatch holds the converters with it, so the span
               is the cycle the ROP actually went, not the template's. */
            if ((dispatch - dispatch_base + 1) > span)
                span = dispatch - dispatch_base + 1;
        }

        if (fpu_held > unit_free_cycle[K5_UNIT_FPU])
            unit_free_cycle[K5_UNIT_FPU] = fpu_held;

        /* TRM 4.2.4 keys the fast-forward on where the DATA came from, not on
           the pipe: the conversion is paid "whenever the source of the data is
           the register file or one of the other functional units". An FP LOAD
           converts a memory operand into the stack, so a consumer of that slot
           is reading the register file and pays -- which is what FILD + FSTP
           measures at 5.00 while FRNDINT + FSTP measures a cycle less. Not
           transitive: an FP operation on a loaded value forwards normally. */
        {
            int has_ld = 0;

            for (int r = 0; r < ins->nr_rops; r++)
                if (ins->rop[r].type == ROP_LD)
                    has_ld = 1;
            k5_writeback(slot, completion, fp_dst_pipe,
                         (has_ld && (fp_src_pipe == ROP_NONE)) ? ROP_NONE
                                                               : fp_dst_pipe);
        }
        k5_retire(ins, completion);

        /* An FP store's data is not forwarded to an integer load: the load
           reads the cache once the store has retired into it. */
        if (fp_result >= 0) {
            for (int c = first_store; c < nr_recent_store; c++) {
                k5_store_t *s = &recent_store[c % K5_STORE_BUFFER];

                if (c >= nr_recent_store - K5_STORE_BUFFER) {
                    s->result = retire_timestamp;
                    s->late   = 1;
                }
            }
        }
        if (!k5_pricing)
            k5_trace_retire(ins->nr_rops, last_complete_timestamp);
    }

    /* A microcoded instruction whose ROPs carry dispatch cycles beyond the
       first holds the converters for that many cycles. */
    decode_timestamp = dispatch_base + span;

    /* An exit_slot sequence leaves its last clock open to what follows,
       less the stations its own last-clock ROPs hold. */
    decode_stage.tail_cycle = -1;
    if (decode_stage.microcoded && decode_stage.slot[0].ins->exit_slot) {
        const k5_instruction_t *ins  = decode_stage.slot[0].ins;
        int                     last = 1;

        for (int r = 0; r < ins->nr_rops; r++)
            if (ins->rop[r].dispatch > last)
                last = ins->rop[r].dispatch;
        decode_stage.tail_cycle = decode_timestamp - 1;
        memset(&decode_stage.tail_stations, 0, sizeof(decode_stage.tail_stations));
        k5_count_stations_at(ins, last, &decode_stage.tail_stations);
    }

    decode_stage.nr_instr   = 0;
    decode_stage.nr_rops    = 0;
    decode_stage.microcoded = 0;
    decode_stage.in_tail    = 0;
    memset(&decode_stage.stations, 0, sizeof(decode_stage.stations));
}

/* The instruction after a branch settles it. A taken branch that
   mispredicted holds the fetch of everything behind it until its ROP's
   result plus the penalty, and its own group ends at it: the part
   refetched what follows. A conditional with no stated outcome fell
   through -- the recompiler never continues a block past a taken branch
   (x86_ops_jump.h ends the block on the taken path). */
static void
k5_settle_branch(void)
{
    if (!k5_branch.active)
        return;
    if ((k5_branch.outcome == K5_OUTCOME_TAKEN) && (k5_branch.penalty || k5_branch.owes)) {
        int penalty;

        if (k5_branch.result < 0)
            decode_stage_flush_k5();
        penalty = k5_branch_penalty();
        if (k5_branch.result + penalty > decode_timestamp)
            decode_timestamp = k5_branch.result + penalty;
    }
    k5_branch.active = 0;
}

static void
decode_instruction(const k5_instruction_t *ins, uint64_t deps, uint32_t fetchdat,
                   int op_32, int bit8, uint32_t op_pc, uint8_t raw_opcode, uint8_t prefix)
{
    k5_decode_slot_t *slot;
    uint32_t          window;

    k5_settle_branch();

    /* Track the 16-byte byte-queue window this instruction sits in. op_pc
       addresses the ModR/M byte, so the opcode and any prefixes precede it. */
    window = (op_pc - prefixes - 1) / K5_BYTE_QUEUE;
    if (!bq_valid || (window != bq_window)) {
        bq_window         = window;
        bq_window_arrival = decode_timestamp;
        bq_valid          = 1;
    }

    /* The fastpath instructions behind an exit_slot sequence dispatch in its
       last clock while they fit beside the stations its own last-clock ROPs
       took: the stage starts out holding those counts and no converters. */
    if (!decode_stage.nr_instr && !ins->microcoded && (decode_stage.tail_cycle >= 0)
        && (decode_stage.tail_cycle == decode_timestamp - 1)) {
        k5_stations_t stations = decode_stage.tail_stations;

        k5_count_stations(ins, &stations);
        if (k5_stations_fit(&stations)) {
            decode_stage.in_tail  = 1;
            decode_stage.stations = decode_stage.tail_stations;
        }
    }
    decode_stage.tail_cycle = -1;

    /* Fastpath and MROM ROPs can not share a decode stage, and the stage
       carries at most four ROPs from at most four converters. TRM 2.2.3 adds
       the per-station cap: a group that would put a second ROP into a station
       that has already taken one this clock ends here instead. */
    if (decode_stage.nr_instr) {
        k5_stations_t stations = decode_stage.stations;

        k5_count_stations(ins, &stations);

        if (ins->microcoded || decode_stage.microcoded
            || (decode_stage.nr_instr == K5_DISPATCH_WIDTH)
            || ((decode_stage.nr_rops + ins->nr_rops) > K5_DISPATCH_WIDTH)
            || !k5_stations_fit(&stations))
            decode_stage_flush_k5();
    }

    /* SDG p.44: a microcoded instruction that reaches the head of the byte
       queue without having been in the queue on the previous cycle costs one
       cycle for MROM entry-point generation. */
    if (ins->microcoded && (bq_window_arrival == decode_timestamp))
        decode_timestamp++;

    slot           = &decode_stage.slot[decode_stage.nr_instr];
    slot->ins      = ins;
    slot->deps     = deps;
    slot->fetchdat = fetchdat;
    slot->bit8     = bit8;
    slot->op_32    = op_32;
    k5_classify_addr(raw_opcode, prefix, fetchdat, op_32, bit8, deps, slot);
    k5_classify_branch(raw_opcode, prefix, fetchdat, op_32, op_pc, slot);

    decode_stage.nr_instr++;
    decode_stage.nr_rops += ins->nr_rops;
    decode_stage.microcoded |= ins->microcoded;
    k5_count_stations(ins, &decode_stage.stations);

    if (ins->microcoded || (decode_stage.nr_rops >= K5_DISPATCH_WIDTH) || (decode_stage.nr_instr == K5_DISPATCH_WIDTH))
        decode_stage_flush_k5();
}

void
codegen_timing_k5_block_start(void)
{
    for (int c = 0; c < K5_NR_UNITS; c++)
        unit_free_cycle[c] = 0;
    store_port_free_cycle = 0;
    ls_last_issue         = -1;
    ls_last_type          = ROP_NONE;
    ls_issued_in_cycle    = 0;
    ls_last_addr.kind     = K5_ADDR_UNKNOWN;
    for (int c = 0; c < K5_STORE_BUFFER; c++)
        recent_store[c].issue = -1;
    nr_recent_store = 0;
    for (int c = 0; c < NR_REGS; c++)
        reg_version[c] = 0;
    sp_known = 1;
    sp_delta = 0;

    memset(station_resident, 0, sizeof(station_resident));
    memset(station_nr_resident, 0, sizeof(station_nr_resident));

    for (int c = 0; c < K5_ROB_ENTRIES; c++)
        rob_free_cycle[c] = 0;
    rob_head         = 0;
    retire_timestamp = 0;
    retire_slots     = 0;
    retire_stores    = 0;

    decode_timestamp        = 0;
    last_complete_timestamp = 0;

    for (int c = 0; c < NR_REGS; c++)
        reg_available_timestamp[c] = 0;
    for (int c = 0; c < NR_FLAGS; c++)
        flag_available_timestamp[c] = 0;
    for (int c = 0; c < 8; c++)
        fpu_st_timestamp[c] = fpu_st_pipe[c] = 0;
    fpu_last_completion = 0;

    bq_valid                = 0;
    k5_branch.active        = 0;
    decode_stage.nr_instr   = 0;
    decode_stage.nr_rops    = 0;
    decode_stage.microcoded = 0;
    decode_stage.tail_cycle = -1;
    decode_stage.in_tail    = 0;
    memset(&decode_stage.stations, 0, sizeof(decode_stage.stations));
}

/* The half tags outlive blocks, as the cache lines they belong to do. The
   silicon harness lays every row at the same addresses, so it clears them
   between rows; the recompiler never does. */
void
codegen_timing_k5_predictor_reset(void)
{
    memset(k5_half_tag, 0, sizeof(k5_half_tag));
    k5_first_valid = 0;
    k5_await       = NULL;
}

/* The outcome of the conditional branch just decoded, stated by a harness
   that knows it from the disk row. The recompiler cannot call this; it
   settles a conditional by where the block ends. */
void
codegen_timing_k5_branch_outcome(int taken)
{
    if (!k5_branch.active || !k5_branch.conditional || (k5_branch.outcome != K5_OUTCOME_UNKNOWN))
        return;
    if (taken) {
        k5_branch.outcome = K5_OUTCOME_TAKEN;
        k5_branch.penalty = k5_branch_taken(k5_branch.start, k5_branch.last, 1, &k5_branch.owes);
    } else
        k5_branch.outcome = K5_OUTCOME_NOT_TAKEN;
}

void
codegen_timing_k5_start(void)
{
    last_prefix = 0;
    prefixes    = 0;
}

void
codegen_timing_k5_prefix(uint8_t prefix, UNUSED(uint32_t fetchdat))
{
    /* SDG p.41: there is no penalty for instruction prefixes on the K5,
       including combinations such as segment-size with operand-size. */
    last_prefix = prefix;
    prefixes++;
}

void
codegen_timing_k5_opcode(uint8_t opcode, uint32_t fetchdat, int op_32, uint32_t op_pc)
{
    const k5_instruction_t *const *ins_table;
    const k5_instruction_t  *ins;
    const uint64_t          *deps;
    int                      mod3                        = ((fetchdat & 0xc0) == 0xc0);
    int                      old_last_complete_timestamp = last_complete_timestamp;
    int                      bit8                        = !(opcode & 1);
    uint8_t                  raw_opcode                  = opcode;
    uint8_t                  prefix                      = last_prefix;
    /* Only set where the timing table is indexed differently from the opcode,
       and the same for the dependency table, which 0F 00 and 0F 01 index by
       ModR/M[5:3] where the timing table does not. */
    int ins_index  = -1;
    int deps_index = -1;

    codegen_timing_priced = 0;
    k5_fetch_pc           = ((last_prefix >= 0xd8) && (last_prefix <= 0xdf)) ? (op_pc - 1) : op_pc;
    k5_fetch_len          = (last_prefix == 0x0f) ? 2 : 3;
    switch (last_prefix) {
        case 0x0f:
            {
                const uint64_t *group = get_xdeps_0f_group(opcode, fetchdat, mod3, &deps_index);

                deps = group ? group : (mod3 ? opcode_xdeps_0f_mod3 : opcode_xdeps_0f);
            }
            /* 0F BA is BT, BTS, BTR or BTC by ModR/M[5:3], and SDG table 2-1
               gives each of the four a different decomposition, so it needs a
               group table of its own. */
            if (opcode == 0xba) {
                ins_table = mod3 ? opcode_timings_k5_0f_ba_mod3 : opcode_timings_k5_0f_ba;
                ins_index = (fetchdat >> 3) & 7;
            } else if (opcode == 0x01) {
                /* Grp7 -- SGDT, SIDT, LGDT, LIDT, SMSW, LMSW and INVLPG by
                   ModR/M[5:3]. Only INVLPG was measured. */
                ins_table = mod3 ? opcode_timings_k5_0f_01_mod3 : opcode_timings_k5_0f_01;
                ins_index = (fetchdat >> 3) & 7;
            } else if (opcode == 0x00) {
                /* Grp6 -- SLDT, STR, LLDT, LTR, VERR and VERW by
                   ModR/M[5:3]. Only VERR and VERW were measured, and giving
                   the whole slot their figure would charge four instructions
                   from a measurement of a fifth. */
                ins_table = mod3 ? opcode_timings_k5_0f_00_mod3 : opcode_timings_k5_0f_00;
                ins_index = (fetchdat >> 3) & 7;
            } else
                ins_table = mod3 ? opcode_timings_k5_0f_mod3 : opcode_timings_k5_0f;
            break;

        case 0xd8:
            ins_table = mod3 ? opcode_timings_k5_d8_mod3 : opcode_timings_k5_d8;
            deps      = mod3 ? opcode_xdeps_d8_mod3 : opcode_xdeps_d8;
            opcode    = (opcode >> 3) & 7;
            break;
        case 0xd9:
            ins_table = mod3 ? opcode_timings_k5_d9_mod3 : opcode_timings_k5_d9;
            deps      = mod3 ? opcode_xdeps_d9_mod3 : opcode_xdeps_d9;
            opcode    = mod3 ? opcode & 0x3f : (opcode >> 3) & 7;
            break;
        case 0xda:
            ins_table = mod3 ? opcode_timings_k5_da_mod3 : opcode_timings_k5_da;
            deps      = mod3 ? opcode_xdeps_da_mod3 : opcode_xdeps_da;
            opcode    = (opcode >> 3) & 7;
            break;
        case 0xdb:
            ins_table = mod3 ? opcode_timings_k5_db_mod3 : opcode_timings_k5_db;
            deps      = mod3 ? opcode_xdeps_db_mod3 : opcode_xdeps_db;
            opcode    = mod3 ? opcode & 0x3f : (opcode >> 3) & 7;
            break;
        case 0xdc:
            ins_table = mod3 ? opcode_timings_k5_dc_mod3 : opcode_timings_k5_dc;
            deps      = mod3 ? opcode_xdeps_dc_mod3 : opcode_xdeps_dc;
            opcode    = (opcode >> 3) & 7;
            break;
        case 0xdd:
            ins_table = mod3 ? opcode_timings_k5_dd_mod3 : opcode_timings_k5_dd;
            deps      = mod3 ? opcode_xdeps_dd_mod3 : opcode_xdeps_dd;
            opcode    = (opcode >> 3) & 7;
            break;
        case 0xde:
            ins_table = mod3 ? opcode_timings_k5_de_mod3 : opcode_timings_k5_de;
            deps      = mod3 ? opcode_xdeps_de_mod3 : opcode_xdeps_de;
            opcode    = (opcode >> 3) & 7;
            break;
        case 0xdf:
            ins_table = mod3 ? opcode_timings_k5_df_mod3 : opcode_timings_k5_df;
            deps      = mod3 ? opcode_xdeps_df_mod3 : opcode_xdeps_df;
            opcode    = (opcode >> 3) & 7;
            break;

        /* A repeat prefix on CMPS selects the loop's own template: the
           emulator ends the block after every iteration of a REP CMPS and
           re-enters it, so the charge for the prefixed opcode lands once an
           iteration and has to be the loop's steady state, not the bare
           instruction's span. Every other opcode behind F2/F3 takes the
           one-byte tables as it always did; the looping string forms are
           charged per entry and their iterations by x86_ops_rep_timing.h. */
        case 0xf2:
        case 0xf3:
            if ((opcode == 0xa6) || (opcode == 0xa7)) {
                ins_table = opcode_timings_k5_rep;
                deps      = mod3 ? opcode_xdeps_mod3 : opcode_xdeps;
                break;
            }
            /* fall through */
        default:
            switch (opcode) {
                case 0x80:
                case 0x82:
                    ins_table = mod3 ? opcode_timings_k5_80_mod3 : opcode_timings_k5_80;
                    deps      = mod3 ? opcode_xdeps_8x_mod3 : opcode_xdeps_8x;
                    opcode    = (fetchdat >> 3) & 7;
                    break;
                case 0x81:
                case 0x83:
                    ins_table = mod3 ? opcode_timings_k5_8x_mod3 : opcode_timings_k5_8x;
                    deps      = mod3 ? opcode_xdeps_8x_mod3 : opcode_xdeps_8x;
                    opcode    = (fetchdat >> 3) & 7;
                    break;

                /* 8E is MOV Sreg, r/m16 for all six segment registers,
                   and in protected mode SS is not the same instruction as
                   the other five: the part loads it at 8.50 cycles where the
                   rest read 2.00. Real mode measures all of them at 3.00 and
                   the slots hold one row there. The deps are the opcode's,
                   not the reg field's, so only the template index moves. */
                case 0x8e:
                    ins_table  = mod3 ? opcode_timings_k5_8e_mod3 : opcode_timings_k5_8e;
                    deps       = mod3 ? opcode_xdeps_mod3 : opcode_xdeps;
                    deps_index = 0x8e;
                    ins_index  = (fetchdat >> 3) & 7;
                    break;

                /* ENTER's nesting level is an operand the model can see:
                   the byte is the third of C8 iw ib, so it arrives in
                   fetchdat. Silicon costs level 0 at 9.00 cycles paired with
                   LEAVE, level 1 at 13.00 and two more a level to 73.00 at
                   31, which is a shape and not a constant, so the level
                   selects the template. The architecture takes the level
                   modulo 32 and so does this. */
                case 0xc8:
                    ins_table = opcode_timings_k5_enter;
                    deps      = opcode_xdeps;
                    ins_index = (fetchdat >> 16) & 0x1f;
                    break;

                case 0xc0:
                    ins_table = mod3 ? opcode_timings_k5_shift_b_mod3 : opcode_timings_k5_shift_b;
                    deps      = mod3 ? opcode_xdeps_shift_mod3 : opcode_xdeps_shift;
                    opcode    = (fetchdat >> 3) & 7;
                    break;
                case 0xc1:
                    ins_table = mod3 ? opcode_timings_k5_shift_mod3 : opcode_timings_k5_shift;
                    deps      = mod3 ? opcode_xdeps_shift_mod3 : opcode_xdeps_shift;
                    opcode    = (fetchdat >> 3) & 7;
                    break;
                /* Where the count comes from is a different instruction to the
                   machine, not a different operand, so each source needs its
                   own table. Every row AMD prints costs one cycle whichever it
                   is; RCL and RCR cost three by one, eleven by an immediate
                   and six by CL, and the CL forms of the printed rows cost
                   seven and read ECX where the others do not. */
                case 0xd0:
                    ins_table = mod3 ? opcode_timings_k5_shift_b_1_mod3 : opcode_timings_k5_shift_b_1;
                    deps      = mod3 ? opcode_xdeps_shift_mod3 : opcode_xdeps_shift;
                    opcode    = (fetchdat >> 3) & 7;
                    break;
                case 0xd1:
                    ins_table = mod3 ? opcode_timings_k5_shift_1_mod3 : opcode_timings_k5_shift_1;
                    deps      = mod3 ? opcode_xdeps_shift_mod3 : opcode_xdeps_shift;
                    opcode    = (fetchdat >> 3) & 7;
                    break;
                case 0xd2:
                    ins_table = mod3 ? opcode_timings_k5_shift_b_cl_mod3 : opcode_timings_k5_shift_b_cl;
                    deps      = mod3 ? opcode_xdeps_shift_cl_mod3 : opcode_xdeps_shift_cl;
                    opcode    = (fetchdat >> 3) & 7;
                    break;
                case 0xd3:
                    ins_table = mod3 ? opcode_timings_k5_shift_cl_mod3 : opcode_timings_k5_shift_cl;
                    deps      = mod3 ? opcode_xdeps_shift_cl_mod3 : opcode_xdeps_shift_cl;
                    opcode    = (fetchdat >> 3) & 7;
                    break;

                case 0xf6:
                    ins_table = mod3 ? opcode_timings_k5_f6_mod3 : opcode_timings_k5_f6;
                    deps      = mod3 ? opcode_xdeps_f6_mod3 : opcode_xdeps_f6;
                    opcode    = (fetchdat >> 3) & 7;
                    break;
                case 0xf7:
                    ins_table = mod3 ? opcode_timings_k5_f7_mod3 : opcode_timings_k5_f7;
                    deps      = mod3 ? opcode_xdeps_f7_mod3 : opcode_xdeps_f7;
                    opcode    = (fetchdat >> 3) & 7;
                    break;
                case 0xff:
                    ins_table = mod3 ? opcode_timings_k5_ff_mod3 : opcode_timings_k5_ff;
                    deps      = mod3 ? opcode_xdeps_ff_mod3 : opcode_xdeps_ff;
                    opcode    = (fetchdat >> 3) & 7;
                    break;

                default:
                    ins_table = mod3 ? opcode_timings_k5_mod3 : opcode_timings_k5;
                    deps      = mod3 ? opcode_xdeps_mod3 : opcode_xdeps;
                    break;
            }
    }

    if (ins_index == -1)
        ins_index = opcode;
    if (deps_index == -1)
        deps_index = opcode;

    ins = ins_table[ins_index];
    /* Mode first, so a protected-mode template could carry the two alternates
       below it. PMODE and V86 are both inside CPU_STATUS_FLAGS, which a
       recompiled block has to match exactly for the block to be reused, so
       the mode a block is charged in is the mode it runs in. V86 takes the
       real-mode template: it shifts a selector and walks no descriptor. */
    if (ins && ins->pmode && (cpu_cur_status & CPU_STATUS_PMODE)
        && !(cpu_cur_status & CPU_STATUS_V86))
        ins = ins->pmode;
    /* Operand size next: a form that splits both ways carries its own
       generation alternate on the wide template. 0x100 is the operand-size
       bit of use32, so a 66 prefix has already been folded in here. */
    if (ins && (op_32 & 0x100) && ins->op32)
        ins = ins->op32;
    if (ins && k5_model_1_2 && ins->gen12)
        ins = ins->gen12;
    if (!ins)
        K5_COUNT_UNDOCUMENTED();
    else
        K5_COUNT_SILICON(ins);
    decode_instruction(ins ? ins : &k5_ins_undocumented, deps[deps_index], fetchdat, op_32, bit8, op_pc,
                       raw_opcode, prefix);

    codegen_block_cycles += (last_complete_timestamp - old_last_complete_timestamp);
}

void
codegen_timing_k5_block_end(void)
{
    int old_last_complete_timestamp = last_complete_timestamp;

    if (decode_stage.nr_instr)
        decode_stage_flush_k5();

    /* A block ending on a branch. A conditional with no stated outcome was
       taken when the block was compiled, since the recompiler ends a block
       on a taken branch and continues past a fallen-through one: its half
       tag is written here, its taken exit was priced by jump_cycles, and
       what this figure pays for is the fall-through -- the trailing code,
       the outcome the block was not compiled for, which a one-bit
       predictor trained on the compiled outcome mispredicts. A branch
       already known taken owes the fetch its penalty holds back. */
    if (k5_await)
        k5_pred_successor(last_complete_timestamp);
    if (k5_branch.active) {
        int extra = 0;

        if (k5_branch.conditional && (k5_branch.outcome == K5_OUTCOME_UNKNOWN)) {
            k5_branch.outcome = K5_OUTCOME_TAKEN;
            k5_branch.penalty = k5_branch_taken(k5_branch.start, k5_branch.last, 1, &k5_branch.owes);
            (void) k5_branch_penalty();
            extra = k5_branch.result + K5_MISPREDICT - last_complete_timestamp;
        } else if ((k5_branch.outcome == K5_OUTCOME_TAKEN) && (k5_branch.penalty || k5_branch.owes))
            extra = k5_branch.result + k5_branch_penalty() - last_complete_timestamp;
        if (extra > 0)
            last_complete_timestamp += extra;
        k5_branch.active = 0;
    }

    codegen_block_cycles += (last_complete_timestamp - old_last_complete_timestamp);
}

static void
k5_flush_state_save(k5_flush_state_t *s)
{
    s->decode_timestamp        = decode_timestamp;
    s->last_complete_timestamp = last_complete_timestamp;
    memcpy(s->unit_free_cycle, unit_free_cycle, sizeof(unit_free_cycle));
    s->store_port_free_cycle = store_port_free_cycle;
    s->ls_last_issue         = ls_last_issue;
    s->ls_last_type          = ls_last_type;
    s->ls_issued_in_cycle    = ls_issued_in_cycle;
    s->ls_last_addr          = ls_last_addr;
    memcpy(s->recent_store, recent_store, sizeof(recent_store));
    s->nr_recent_store       = nr_recent_store;
    memcpy(s->reg_version, reg_version, sizeof(reg_version));
    s->sp_known              = sp_known;
    s->sp_delta              = sp_delta;
    memcpy(s->station_resident, station_resident, sizeof(station_resident));
    memcpy(s->station_nr_resident, station_nr_resident, sizeof(station_nr_resident));
    memcpy(s->rob_free_cycle, rob_free_cycle, sizeof(rob_free_cycle));
    s->rob_head         = rob_head;
    s->retire_timestamp = retire_timestamp;
    s->retire_slots     = retire_slots;
    s->retire_stores    = retire_stores;
    memcpy(s->reg_available_timestamp, reg_available_timestamp, sizeof(reg_available_timestamp));
    memcpy(s->fpu_st_timestamp, fpu_st_timestamp, sizeof(fpu_st_timestamp));
    memcpy(s->fpu_st_pipe, fpu_st_pipe, sizeof(fpu_st_pipe));
    s->fpu_last_completion = fpu_last_completion;
    memcpy(s->flag_available_timestamp, flag_available_timestamp, sizeof(flag_available_timestamp));
    s->decode_stage = decode_stage;
    s->branch       = k5_branch;
}

static void
k5_flush_state_restore(const k5_flush_state_t *s)
{
    decode_timestamp        = s->decode_timestamp;
    last_complete_timestamp = s->last_complete_timestamp;
    memcpy(unit_free_cycle, s->unit_free_cycle, sizeof(unit_free_cycle));
    store_port_free_cycle = s->store_port_free_cycle;
    ls_last_issue         = s->ls_last_issue;
    ls_last_type          = s->ls_last_type;
    ls_issued_in_cycle    = s->ls_issued_in_cycle;
    ls_last_addr          = s->ls_last_addr;
    memcpy(recent_store, s->recent_store, sizeof(recent_store));
    nr_recent_store       = s->nr_recent_store;
    memcpy(reg_version, s->reg_version, sizeof(reg_version));
    sp_known              = s->sp_known;
    sp_delta              = s->sp_delta;
    memcpy(station_resident, s->station_resident, sizeof(station_resident));
    memcpy(station_nr_resident, s->station_nr_resident, sizeof(station_nr_resident));
    memcpy(rob_free_cycle, s->rob_free_cycle, sizeof(rob_free_cycle));
    rob_head         = s->rob_head;
    retire_timestamp = s->retire_timestamp;
    retire_slots     = s->retire_slots;
    retire_stores    = s->retire_stores;
    memcpy(reg_available_timestamp, s->reg_available_timestamp, sizeof(reg_available_timestamp));
    memcpy(fpu_st_timestamp, s->fpu_st_timestamp, sizeof(fpu_st_timestamp));
    memcpy(fpu_st_pipe, s->fpu_st_pipe, sizeof(fpu_st_pipe));
    fpu_last_completion = s->fpu_last_completion;
    memcpy(flag_available_timestamp, s->flag_available_timestamp, sizeof(flag_available_timestamp));
    decode_stage = s->decode_stage;
    k5_branch    = s->branch;
}

/* What a block ending at this jump still owes.

   codegen.c charges this at a jump and cancels it again for the path that
   falls through, so it is the only cycles a taken branch collects for whatever
   is still in the decode stage -- the flush that carries the model's own
   block-end figure is emitted past the jump, where the taken path has already
   gone. A flat one cycle here is right only when the stage happens to cost
   one: measured over six block tails it was short on four, charging 1 where
   the model said 4 for the CMP/JL pair every counted loop ends with.

   So price the stage by flushing it, then put the state back. Both paths then
   collect the same figure the model works out, because this is that figure.

   The floor of one cycle is the hook's original purpose and is kept: up to
   four instructions retire in a clock, so a stage can cost nothing, and a
   block that charges nothing at all never advances the emulated clock -- a
   jump to itself would hang. */
int
codegen_timing_k5_jump_cycles(void)
{
    k5_flush_state_t saved;
    int              before;
    int              cost;
    int              extra = 0;

    if (!decode_stage.nr_instr && !k5_branch.active)
        return 0;

    k5_flush_state_save(&saved);
    before = last_complete_timestamp;

    k5_pricing = 1;
    if (decode_stage.nr_instr)
        decode_stage_flush_k5();
    k5_pricing = 0;

    /* The taken exit of the branch this hook is taken at. A conditional's
       is read against its half's tag without writing it: the block may yet
       continue past the branch. */
    if (k5_branch.active && (k5_branch.result >= 0)) {
        int penalty = 0;
        int owes;

        if (k5_branch.conditional && (k5_branch.outcome == K5_OUTCOME_UNKNOWN))
            penalty = k5_branch_taken(k5_branch.start, k5_branch.last, 0, &owes);
        else if (k5_branch.outcome == K5_OUTCOME_TAKEN) {
            penalty = k5_branch.penalty;
            if (k5_branch.owes && k5_first_valid && (k5_first.deficit > 0))
                penalty += k5_first.deficit;
        }
        if (penalty)
            extra = k5_branch.result + penalty - last_complete_timestamp;
    }

    cost = last_complete_timestamp - before + ((extra > 0) ? extra : 0);
    k5_flush_state_restore(&saved);

    if (!saved.decode_stage.nr_instr && (extra <= 0))
        return 0;
    return (cost < 1) ? 1 : cost;
}

/* Block start leaves the branch prediction tags as the block before left
   them; a replayed pass of an unrolled loop starts from, and gives back,
   the tags the codegen layer hands it. Loading NULL is the cleared
   predictor. */
static void
codegen_timing_k5_save(codegen_timing_state_t *state)
{
    memcpy(state->k5_half_tag, k5_half_tag, sizeof(k5_half_tag));
    state->k5_first       = k5_first;
    state->k5_first_valid = k5_first_valid;
    if (!k5_await)
        state->k5_await = -1;
    else if (k5_await == &k5_first)
        state->k5_await = K5_NR_HALVES;
    else {
        const k5_half_tag_t *tag = (const k5_half_tag_t *) ((const char *) k5_await - offsetof(k5_half_tag_t, pred));

        state->k5_await = (int) (tag - k5_half_tag);
    }
}

static void
codegen_timing_k5_load(const codegen_timing_state_t *state)
{
    if (!state) {
        codegen_timing_k5_predictor_reset();
        return;
    }
    memcpy(k5_half_tag, state->k5_half_tag, sizeof(k5_half_tag));
    k5_first       = state->k5_first;
    k5_first_valid = state->k5_first_valid;
    if (state->k5_await < 0)
        k5_await = NULL;
    else if (state->k5_await == K5_NR_HALVES)
        k5_await = &k5_first;
    else
        k5_await = &k5_half_tag[state->k5_await].pred;
}

static void
codegen_timing_k5_snapshot(codegen_timing_snapshot_t *snap, int load)
{
    k5_flush_state_t       transient;
    codegen_timing_state_t kept;
    size_t                 pos = 0;

    if (!load) {
        k5_flush_state_save(&transient);
        codegen_timing_k5_save(&kept);
    }

    CODEGEN_TIMING_SNAPSHOT_VAR(snap, pos, load, last_prefix);
    CODEGEN_TIMING_SNAPSHOT_VAR(snap, pos, load, prefixes);
    CODEGEN_TIMING_SNAPSHOT_VAR(snap, pos, load, k5_fetch_pc);
    CODEGEN_TIMING_SNAPSHOT_VAR(snap, pos, load, k5_fetch_len);
    CODEGEN_TIMING_SNAPSHOT_VAR(snap, pos, load, bq_window);
    CODEGEN_TIMING_SNAPSHOT_VAR(snap, pos, load, bq_window_arrival);
    CODEGEN_TIMING_SNAPSHOT_VAR(snap, pos, load, bq_valid);
    CODEGEN_TIMING_SNAPSHOT_VAR(snap, pos, load, transient);
    CODEGEN_TIMING_SNAPSHOT_VAR(snap, pos, load, kept);

    if (load) {
        k5_flush_state_restore(&transient);
        codegen_timing_k5_load(&kept);
    }
}

codegen_timing_t codegen_timing_k5 = {
    codegen_timing_k5_start,
    codegen_timing_k5_prefix,
    codegen_timing_k5_opcode,
    codegen_timing_k5_block_start,
    codegen_timing_k5_block_end,
    codegen_timing_k5_jump_cycles,
    codegen_timing_k5_save,
    codegen_timing_k5_load,
    codegen_timing_k5_snapshot
};
