/*
 * 86Box     A hypervisor and IBM PC system emulator that specializes in
 *           running old operating systems and software designed for IBM
 *           PC systems and compatibles from 1981 through fairly recent
 *           system designs based on the PCI bus.
 *
 *           This file is part of the 86Box distribution.
 *
 *           Per-iteration cost of a REP string operation.
 *
 *           No timing model in the tree prices these -- the subtraction
 *           inside the loop is the whole model, for every processor, and
 *           the recompiler and the interpreter carry their own copies of
 *           it. Each macro keeps the constant that has always been charged
 *           and lets one processor override it, so every other one still
 *           evaluates the expression it evaluated before.
 *
 *           The AMD-K5 figures are steady-state slopes measured on
 *           onethirdxcubed's PR133
 *           over counts of 1 to 1024: MOVS and STOS cost 4.5 an iteration,
 *           LODS 1, SCAS 2. The half cycle is charged on alternate
 *           iterations off the count's low bit, which is exact over an even
 *           count and half a cycle high over an odd one; the count has
 *           already been decremented everywhere these are used.
 *
 *           CMPS is the odd one: it does not loop inside one execution but
 *           ends the block after every iteration and re-enters it, so on
 *           the recompiler the timing model already charges each iteration
 *           as a one-instruction block. (Compiled, other than for the K5, it
 *           does loop, and charges that block itself: codegen_ops_rep.c.)
 *           RCMP is used by the recompiler's
 *           copy only, and there the K5 pays only the loop's entry, once
 *           per execution; the interpreter consults no timing model, so
 *           its copy keeps the constant, and that is the one place the two
 *           copies are meant to differ. INS and OUTS are not here because
 *           no measurement covers them.
 *
 * Authors:  skiretic.
 *
 *           Copyright 2026 skiretic.
 */
#ifndef X86_OPS_REP_TIMING_H
#define X86_OPS_REP_TIMING_H

#define RMOV(cnt) (is_k5 ? (4 + ((cnt) & 1)) : (is486 ? 3 : 4))
#define RSTS(cnt) (is_k5 ? (4 + ((cnt) & 1)) : (is486 ? 4 : 5))
#define RLDS(cnt) (is_k5 ? 1 : (is486 ? 4 : 5))
/* The DRAM burst of a line fill, charged on the read that starts a 32-byte
   line (cpu_dram_line_fill is 0 unless the chipset sets it). */
#define RDRAM(addr) ((cpu_dram_line_fill && !((addr) & 31)) ? cpu_dram_line_fill : 0)
#define RSCS(cnt) (is_k5 ? 2 : (is486 ? 5 : 8))
/* The K5 pays the loop's entry once per execution, not per iteration: the
   part reads 7.00 + 2n at every count of disk 1's sweep and the emulator
   2n + 1.98 from count 4 up, so the first iteration is charged the 5 the
   emulator does not otherwise pay. x86_ops_rep_dyn.h holds the credit that
   tells a re-entered iteration from the first. */
#define RCMP_K5_ENTRY 5
#define RCMP(cnt)     (is_k5 ? k5_rep_cmps_cost() : (is486 ? 7 : 9))

#endif /* X86_OPS_REP_TIMING_H */
