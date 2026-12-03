/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          AMD-K5 timing model -- RISC86 operation types and the
 *          instruction template format.
 *
 *          The ROP types and the dispatch/execute/result cycle triple are
 *          AMD publication 20007D/0 (AMD-K5 Processor Software Development
 *          Guide, September 1996), chapter 2, pages 44-45. The execution
 *          units they map onto are the AMD-K5 Technical Reference Manual,
 *          publication 18524C/0 (November 1996), section 2.2.3.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */

#ifndef CODEGEN_TIMING_K5_DEFS_H
#define CODEGEN_TIMING_K5_DEFS_H

typedef enum k5_rop_type_t {
    /* The SDG's "nop" ROP. Consumes a decode slot and a reorder buffer entry
       but no execution unit. */
    ROP_NONE = 0,
    ROP_LD,     /* Load/store unit. */
    ROP_ST,     /* Load/store unit, through the single-ported store buffer. */
    ROP_ALU,    /* Either ALU. */
    ROP_ALU0,   /* ALU 0 only: BCD, ADC/SBB and divide, per TRM table 2-1. */
    ROP_ALU1,   /* ALU 1 only: shifts and bit operations. */
    ROP_BRN,    /* Branch unit. */
    ROP_FPFILL, /* Lower operand halves; merges with the following FP ROP. */
    ROP_FADD,   /* FPU add pipe. */
    ROP_FMUL,   /* FPU multiply pipe. */
    ROP_FMV     /* FPU move/compare (detect) pipe. */
} k5_rop_type_t;

/* Longest decomposition in SDG tables 2-1 and 2-3 is six ROPs: BTC/BTR/BTS
   mem, reg and FSTP real_64/real_80. Twelve, because the microcoded forms
   AMD never costed run longer than anything it printed -- PUSHA and POPA
   move eight registers and take nine ROPs to do it. Nothing documented
   reaches past six, so the extra room is inert for every row from the
   tables. */
#define K5_MAX_ROPS 12

typedef struct k5_rop_t {
    uint8_t type;
    /* Cycles relative to the cycle in which the instruction's first ROP is
       dispatched, which the SDG numbers 1. result equals exec wherever the
       SDG omits the third figure, which it does when the latency is one
       cycle.

       Sixteen bits rather than eight because the x87 transcendentals do not
       fit in a byte: F2XM1 costs 322 cycles net on the part and FPTAN 423,
       and a microcoded sequence states its length by the cycle its last ROP
       dispatches on. Everything either SDG table prints sits inside six. */
    uint16_t dispatch;
    uint16_t exec;
    uint16_t result;
    /* Cycles this ROP holds its execution unit, which is not the same thing
       as its latency: the SDG's tables have a result column and no throughput
       column, and IMUL is fmul 1/1/4 measuring three cycles of latency
       against one of throughput, so a multi-cycle ROP pipelines. One
       everywhere the tables reach; a value above one is a measured departure,
       quoted with its measurement where the generator sets it.

       Sixteen bits for the same reason the cycle columns are. The
       transcendentals hold the multiply pipe for 308 to 404 cycles, which does
       not fit in a byte: this was once a byte, and those eight
       occupancies were reaching the model truncated modulo 256. */
    uint16_t busy;
} k5_rop_t;

typedef struct k5_instruction_t {
    uint8_t nr_rops;
    /* SDG column three. Fastpath and MROM ROPs can not share a decode stage,
       and a microcoded instruction arriving at the head of the byte queue
       costs a cycle for entry-point generation. */
    uint8_t microcoded;
    /* Set where no row of either SDG table covers this form and the
       decomposition comes from measured silicon instead. Provenance, not
       behaviour: nothing in the scheduler reads it. It is what keeps a form
       AMD never documented from being counted as one AMD documented. */
    uint8_t  silicon;
    /* Set on FNSTSW, both forms, and on FINCSTP. The part starts the read's
       microcode only once the FPU's last writer has completed, whatever that
       writer wrote -- a compare, a test, an add into another slot -- and pays
       that wait on top of the read's own cycles. The model stalls the dispatch
       of the first ROP to that completion, so the later ROPs and the span move
       with it; a dependency at execute would leave them on their columns. */
    uint8_t  fpu_sync;
    /* Set on FNSTSW, both forms, and FNSTCW. The sequence's last dispatch
       clock is open to the fastpath instructions behind it: its own
       last-clock ROP comes from the MROM sequencer, not a converter, so the
       four converters are free and only the stations it holds limit what
       joins. Measured on those three; not a property of microcode exit in
       general (PUSHA + POPA is the sum of its parts). */
    uint8_t  exit_slot;
    /* Set on FINCSTP alone. Its occupancy holds the FPU as well as the ALU
       its ROP names: the integer partners hide inside the thirteen cycles and
       the two ALU-0 ones add, but an FPU instruction behind it waits (FCOM
       adds two, FLD1 + FSTP ST(0) adds five where the pair costs four alone).
       FXCH is the control and hides -- table 2-3 decomposes it as brn:1:1, so
       it never reaches the FPU. */
    uint8_t  fpu_hold;
    /* The models 1, 2 and 3 form of this instruction, where the corpus
       measures the two K5 generations differently and the model expresses the
       difference. NULL everywhere else, which is all but six forms: the two
       generations agree on everything either SDG table reaches except the
       multiply, and on all but two of the undocumented forms measured.

       This template is the model 0 one throughout, because chapter 2 is the
       model 0 document -- FMUL ST, ST(i) is printed at six cycles of latency
       (SDG table 2-3, page 61), which is what the SSA/5 dumps measure and
       twice what the 5k86 dumps do. */
    const struct k5_instruction_t *gen12;
    /* The 32-bit-operand form, where the two operand sizes of one opcode do
       not cost the same. NULL everywhere else, which is everything but the
       divide: neither SDG table has an operand-size axis, and nothing
       measured needs one until F7 /6 reads 21 cycles at 16 bits and 37 at 32.
       Selected before .gen12, since a form may split both ways at once. */
    const struct k5_instruction_t *op32;
    /* The protected-mode form, where the two modes do not cost the same.
       NULL everywhere else. The mode is not an operand and no SDG table has
       an axis for it either: real mode shifts a selector left by four and
       reads nothing, protected mode walks a descriptor, and the part is
       measured a cycle CHEAPER walking one for ES, DS, FS and GS and dearer
       for SS.

       Selected FIRST, before .op32 and .gen12, so a protected-mode template
       can carry alternates of its own if a form ever splits two ways at
       once. Nothing does today; the generator refuses to emit a form that
       would need it rather than dropping one of the two silently. */
    const struct k5_instruction_t *pmode;
    k5_rop_t rop[K5_MAX_ROPS];
} k5_instruction_t;

#endif /* CODEGEN_TIMING_K5_DEFS_H */
