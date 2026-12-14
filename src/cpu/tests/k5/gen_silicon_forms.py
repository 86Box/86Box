#!/usr/bin/env python3
"""Generate the expected values for the K5 silicon-replay test.

Input:  silicon/K5TIME.TXT   -- disk 1, 16-bit real mode
        silicon/K5PMODE.TXT  -- disk 3, 32-bit protected mode
        silicon/K5FP.TXT     -- disk 4, 16-bit real mode, the FPU
        Three of the four that ran on a physical AMD-K5 PR133 on
        2026-08-30, and

        silicon/K5GAP.TXT    -- disk 5, 16-bit real mode, the gaps the first
        four left. Ran on the same machine and came back 2026-09-01. Same
        engine, same anchors, and it reproduces fifty-three of the fifty-nine
        rows the earlier disks carry -- and disagreed with them on six, and

        silicon/K5CW.TXT     -- disk 6, 16-bit real mode, the six rows measured
        again in one boot. It found the two figures
        of the 64-bit store to be the two cache states of the store's target
        line, which is the CACHE artifact kind below, and the stack rows'
        split to be the operand's position in its line (HARNESS).
Output: src/cpu/tests/k5_silicon_forms.h

Every figure written here is RECOMPUTED from the row's own raw counts and
not read off its cycles column. Each row assembles its group into a code
buffer twice, at 8 copies and at 72, and prints both totals; the group's
cost is therefore

    (c2 - c1) / 64 / ins

where ins is the row's own divisor -- 4 where the template holds four copies
of one instruction and the row reports a per-instruction figure, 1 where the
template is a pair or a block and the row reports the whole group.

Rows are selected by an explicit list rather than by taking the file whole:
the test can only score a row whose group it can re-emit byte for byte, and a
row it cannot emit would otherwise become an expected value with no meaning.
A name in the list that the file does not carry is a hard error, so a row
renamed upstream fails here rather than silently vanishing from the test.

Usage: gen_silicon_forms.py [<corpus-dir> <output-header>]

<corpus-dir> holds silicon/. With no arguments the corpus is the directory
of this script and the header is ../k5_silicon_forms.h beside it.
"""

import os
import re
import sys

# (row label, param) pairs to emit, in file order. The label is the
# instruction column exactly as the harness printed it, stripped, so the join
# back to the result file is a string compare.
#
# Section 1 rows come first and are anchors, not targets: the model already
# lands them, and they are here so that a failure of the replay engine itself
# is distinguishable from a failure of a timing table. The disks used the same
# device -- every one of them re-measures forms that are already answered.
DISK1 = "K5TIME.TXT"
DISK3 = "K5PMODE.TXT"
DISK4 = "K5FP.TXT"
DISK5 = "K5GAP.TXT"
DISK6 = "K5CW.TXT"
DISK7 = "K5FIN.TXT"

# Mode the row's code segment runs in, which decides the op_32 the test hands
# the model: 16-bit real for disk 1, 32-bit protected for disk 3.
MODE_REAL16 = 0
MODE_PROT32 = 1

WANTED = [(DISK1, label, param) for label, param in [
    # -- anchors: already documented, already landing
    ("NOP",                    0),
    ("ADD r32,r32 chain",      0),
    ("ADD r32,r32 indep",      0),
    ("MOV r32,r32",            0),
    ("IMUL r32,r32 chain",     0),
    ("XCHG r32,r32",           0),

    # -- section 4, the string operations without REP
    ("MOVSB (no REP)",         0),
    ("STOSB (no REP)",         0),
    ("LODSB (no REP)",         0),
    ("SCASB (no REP)",         0),
    ("CMPSB (no REP)",         0),
    ("MOVSD (no REP)",         0),

    # -- section 5, ENTER, LEAVE and the stack block moves
] + [("ENTER 0,lvl + LEAVE", lvl) for lvl in range(32)] + [
    ("ENTER sz,0 + LEAVE",     0),
    ("ENTER sz,0 + LEAVE",    16),
    ("ENTER sz,0 + LEAVE",    64),
    ("ENTER sz,0 + LEAVE",   256),
    ("ENTER sz,0 + LEAVE",  1024),
    ("LEAVE (+2 setup)",       0),
    ("setup only",             0),
    ("PUSH r16 + POP r16",     0),
    ("PUSHA + POPA",           0),
    ("PUSHAD + POPAD",         0),
    ("PUSHA + ADD SP",         0),
    ("SUB SP + POPA",          0),
    ("PUSHF + POPF",           0),
    ("PUSHFD + POPFD",         0),
    ("PUSH mem + ADD SP",      0),
    ("SUB SP + POP mem",       0),

    # -- section 6, segment loads in real mode, and the two protected-mode
    #    instructions that fault nowhere else
    ("MOV ES,r16",             0),
    ("MOV DS,r16",             0),
    ("PUSH ES + POP ES",       0),
    ("LES r16,mem",            0),
    ("LDS r16,mem",            0),
    ("LFS r16,mem",            0),
    ("LSS r16,mem",            0),
    ("XLAT",                   0),
    ("BOUND r16,mem",          0),

    # -- section 7, the MROM entry penalty, which is what makes a microcoded
    #    row cost what it costs and is scored in its own right
    ("4 fastpath (NOP)",       0),
    ("4 microcoded PUSH/POP",  0),
    ("interleaved F,M,F,M",    0),
    ("interleaved M,F,M,F",    0),
]] + [(DISK3, label, param) for label, param in [
    # -- disk 3, 32-bit protected mode. Its section 2 anchors are the same
    #    device again, through a second engine: the disk transliterated the
    #    timing loop into 32-bit code and re-measured forms that already have
    #    an answer, so a failure there is the replay and not a table.
    ("NOP",                    0),
    ("ADD r32,r32 chain",      0),
    ("ADD r32,r32 indep",      0),
    ("MOV r32,r32",            0),
    ("IMUL r32,r32 chain",     0),
    ("SHLD r32,r32,imm",       0),

    # -- section 1, the forms that only exist in protected mode, and the
    #    segment loads that walk a real descriptor
    ("mov es,sel",             0),
    ("mov ds,sel",             0),
    ("mov fs,sel",             0),
    ("mov gs,sel",             0),
    ("push es + pop es",       0),
    ("les ebx,m48",            0),
    ("lds ebx,m48",            0),
    ("lfs ebx,m48",            0),
    ("lgs ebx,m48",            0),
    ("lss ebx,m48",            0),
    ("lar eax,sel",            0),
    ("lsl eax,sel",            0),
    ("verr sel",               0),
    ("verw sel",               0),
    ("arpl ax,cx",             0),
    ("mov eax,cr0",            0),

    # -- section 4, the two paging instructions. The chase rows of that
    #    section are NOT here: they measure a memory hierarchy no timing
    #    model in the tree has, which is a separate question and not a table entry. These two
    #    are ordinary instructions with measured costs.
    ("invlpg",                 0),
    ("mov cr3,eax (flush)",    0),
]] + [(DISK4, label, param) for label, param in [
    # -- disk 4, the floating-point harness. Real mode again, so it shares
    #    disk 1's mode. Its section 0 exists to be the anchor: every row in it
    #    is one SDG table 2-3 does document, and the rest of the disk is only
    #    as good as that section.
    ("NOP",                    0),
    ("ADD r32,r32 chain",      0),
    ("IMUL r32,r32 chain",     0),
    ("FADD st0,st1 chain",     0),
    ("FADD st(i),st0 ind",     0),
    ("FMUL st0,st1 chain",     0),
    ("FSUB st0,st1 chain",     0),
    ("FXCH st1",               0),
    ("FABS",                   0),
    ("FTST",                   0),
    ("FCOM st1",               0),
    ("FNOP",                   0),
    ("FWAIT",                  0),
    ("FADD real_32",           0),
    ("FADD real_64",           0),
    ("FMUL real_32",           0),
    ("FMUL real_64",           0),
    ("FLD st1 + FSTP",         0),
    ("FLD real_32 + FSTP",     0),
    ("FLD real_64 + FSTP",     0),
    ("FLD real_80 + FSTP",     0),

    # -- section 1, the divide. The precision-control parameter is the control
    #    word's PC field, which the model does not carry: the three rows of a
    #    group are the same instruction stream and only the 64-bit one is
    #    taken, since that is FINIT's own setting and what code runs at unless
    #    it says otherwise.
    ("FDIV/FDIVR periodic",   64),
    ("FLD + FDIVP",           64),
    ("FDIV real_64 +ld/st",   64),
    ("ld/st only (64)",       64),
    ("FDIV real_32 +ld/st",   64),
    ("ld/st only (32)",       64),
    ("FIDIV int_32 +ld/st",   64),
    ("FSQRT +ld/st",          64),

    # -- section 3, float to int and back
    ("FIST int_32",            0),
    ("FLD + FISTP int_32",     0),
    ("FLD + FISTP int_16",     0),
    ("FLD + FISTP int_64",     0),
    ("FILD int_16 + FSTP",     0),
    ("FILD int_32 + FSTP",     0),
    ("FILD int_64 + FSTP",     0),
    ("ftol: FLD/FISTP/MOV",    0),
    ("FST real_32",            0),
    ("FST real_64",            0),
    ("FLD + FSTP real_80",     0),

    # -- section 4, control word, status word and stack housekeeping
    ("FLDCW",                  0),
    ("FNSTCW m16",             0),
    ("FNSTSW AX",              0),
    ("FNSTSW m16",             0),
    ("FCOM+FNSTSW+SAHF",       0),
    ("FNCLEX",                 0),
    ("FNINIT",                 0),
    ("FFREE st7",              0),
    ("FINCSTP",                0),
    ("FDECSTP",                0),
    ("FINCSTP+FDECSTP",        0),

    # -- section 5, the transcendentals. Single-operand points on instructions
    #    the dumps show to be strongly operand-dependent, so a model
    #    that lands them has landed one argument and not the instruction.
    #    The control in front of them is the uncached 64-bit store.
    ("ld/st only (64)",        0),
    ("F2XM1 +ld/st",           0),
    ("FYL2X +ld/st",           0),
    ("FYL2XP1 +ld/st",         0),
    ("FPATAN +ld/st",          0),
    ("FPTAN +ld/st",           0),
    ("FSIN +ld/st",            0),
    ("FCOS +ld/st",            0),
    ("FSINCOS +ld/st",         0),
    ("FPREM +ld/st",           0),
    ("FPREM1 +ld/st",          0),
    ("FRNDINT +ld/st",         0),
    ("FSCALE +ld/st",          0),
    ("FXTRACT +ld/st",         0),
    ("FXAM",                   0),

    # -- section 6, the constant loads
    ("FLD1 + FSTP",            0),
    ("FLDZ + FSTP",            0),
    ("FLDPI + FSTP",           0),
    ("FLDL2E + FSTP",          0),
    ("FLDL2T + FSTP",          0),
    ("FLDLG2 + FSTP",          0),
    ("FLDLN2 + FSTP",          0),

    # -- section 7, whole-state save and restore
    ("FNSAVE + FRSTOR",        0),
    ("FNSTENV + FLDENV",       0),

    # -- section 8, what FXCH costs in an FPU-bound stream
    ("FADD chain, no FXCH",    0),
    ("FADD chain + FXCH",      0),
    ("FMUL chain + FXCH",      0),
]] + [(DISK5, label, param) for label, param in [
    # -- disk 5, the gap disk. Real mode, disk 1's and disk 4's engine. Every
    #    row here comes from a gap the first four left: a form no instrument
    #    has ever timed, a defect of an earlier disk's own harness, or a row
    #    where disk 1 and the InstLatx64 dump disagree. Its section 0 repeats
    #    the nine anchors both earlier disks carry and reproduces every one of
    #    them to 0.01, which is what makes the rest of the disk readable.
    ("NOP",                        0),
    ("ADD r32,r32 chain",          0),
    ("ADD r32,r32 indep",          0),
    ("IMUL r32,r32 chain",         0),
    ("FADD st0,st1 chain",         0),
    ("FADD st(i),st0 ind",         0),
    ("FMUL st0,st1 chain",         0),
    ("FMUL st(i),st0 ind",         0),
    ("FXCH st1",                   0),

    # -- section 1, FNOP/FDECSTP/FINCSTP against the two ALUs. Each partner
    #    alone, then the pair as one group: a pair that costs the sum shares
    #    a unit with the x87 op, one that costs the larger does not.
    ("FNOP",                       0),
    ("FDECSTP",                    0),
    ("FINCSTP",                    0),
    ("p: SHL r32,1 x4",            0),
    ("p: BT r32,r32 x4",           0),
    ("p: AAA x4",                  0),
    ("p: DAA x4",                  0),
    ("p: ADD r32,r32 x4",          0),
    ("p: FCOM st1 x4",             0),
    ("p: 2 NOP",                   0),
    ("FNOP + SHL r32,1",           0),
    ("FNOP + BT",                  0),
    ("FNOP + AAA",                 0),
    ("FNOP + DAA",                 0),
    ("FNOP + ADD",                 0),
    ("FNOP + FCOM st1",            0),
    ("FNOP + 2 NOP",               0),
    ("FDECSTP + SHL r32,1",        0),
    ("FDECSTP + BT",               0),
    ("FDECSTP + AAA",              0),
    ("FDECSTP + DAA",              0),
    ("FDECSTP + ADD",              0),
    ("FDECSTP + FCOM st1",         0),
    ("FDECSTP + 2 NOP",            0),
    ("FINCSTP + SHL r32,1",        0),
    ("FINCSTP + BT",               0),
    ("FINCSTP + AAA",              0),
    ("FINCSTP + DAA",              0),
    ("FINCSTP + ADD",              0),
    ("FINCSTP + FCOM st1",         0),
    ("FINCSTP + 2 NOP",            0),

    # -- section 2, what shape the load-and-pop chain is in
    ("FLD real_32 + FSTP",         0),
    ("FLD real_64 + FSTP",         0),
    ("FLD real_80 + FSTP",         0),
    ("FLD r32 + FSTP st1",         0),
    ("FLD r32 + FADDP",            0),
    ("FLD r32 +ADD+ FSTP",         0),
    ("2 FLD r32 + 2 FSTP",         0),
    ("4 FLD r32 + 4 FSTP",         0),
    ("FLD r32 + FXCH + FSTP",      0),
    ("FLD r64 + FSTP st1",         0),
    ("FLD r64 + FADDP",            0),
    ("FLD r64 +ADD+ FSTP",         0),
    ("2 FLD r64 + 2 FSTP",         0),
    ("4 FLD r64 + 4 FSTP",         0),
    ("FLD r64 + FXCH + FSTP",      0),
    ("FLD r80 + FSTP st1",         0),
    ("FLD r80 + FADDP",            0),
    ("FLD r80 +ADD+ FSTP",         0),
    ("2 FLD r80 + 2 FSTP",         0),
    ("4 FLD r80 + 4 FSTP",         0),
    ("FLD r80 + FXCH + FSTP",      0),

    # -- section 3, where the FRNDINT and FSCALE group's cost sits. The first
    #    two are the cached twins of disk 4's uncached rows.
    ("ld/st only (64)",            0),
    ("FRNDINT +ld/st",             0),
    ("FLD st0 + FSTP m64",         0),
    ("FLD r64+FRNDINT+pop",        0),
    ("FLD st0+FRNDINT+FSTPm",      0),
    ("FRNDINT x4",                 0),
    ("FSCALE +ld/st",              0),
    ("FLD r64+FSCALE+pop",         0),
    ("FLD st0+FSCALE+FSTPm",       0),
    ("FSCALE x4",                  0),

    # -- section 4, what a status-word read after a writer costs
    ("FNSTSW AX",                  0),
    ("FCOM st1",                   0),
    ("FCOM+FNSTSW+SAHF",           0),
    ("FLD st1 + FSTP",             0),
    ("FCOM + FNSTSW AX",           0),
    ("FNSTSW AX + SAHF",           0),
    ("FCOM + FADD + FNSTSW",       0),
    ("FCOM + ADD + FNSTSW",        0),
    ("FCOM + FNSTSW m16",          0),
    ("FCOM+FNSTSWm+MOV+SAHF",      0),
    ("2 FCOM + FNSTSW",            0),
    ("FUCOM st1",                  0),
    ("FUCOM + FNSTSW AX",          0),
    ("FUCOM+FNSTSW+SAHF",          0),
    ("FTST + FNSTSW AX",           0),
    ("FXAM + FNSTSW AX",           0),
    ("FLD st1+FCOMP+FNSTSW",       0),
    ("FLD st1+FCOMP+SW+SAHF",      0),
    ("FADD + FNSTSW AX",           0),
    ("FADD st2 + FNSTSW AX",       0),

    # -- section 5, the forms no instrument anywhere has timed: the packed-BCD
    #    load and store, and FIDIV with a 16-bit divisor. Neither AMD's tables
    #    nor any of the five dumps carries a figure for any of them.
    ("FLD + FSTP real_80",         0),
    ("FBLD m80 + FSTP",            0),
    ("FBLD m80 + FADDP",           0),
    ("FLD m64 + FSTP m80",         0),
    ("FLD m64 + FBSTP m80",        0),
    ("FLD st0 + FBSTP m80",        0),
    ("ld/st only (64)",           64),
    ("FIDIV int_32 +ld/st",       64),
    ("FIDIV int_16 +ld/st",       64),
    ("FIDIVR int_16 +ld/st",      64),
    ("FIDIVR int_32 +ld/st",      64),

    # -- section 6, the earlier disks' own harness defects, redone
    ("FSQRT +ld/st",              64),
    ("FDIV st0,st1 chain",         0),
    ("FDIV/FDIVR periodic",       64),
    ("FDIV 1/1 all-ones",         64),

    # -- section 7, the rows where disk 1 and the InstLatx64 dump disagree.
    #    Disk 1's p_regs set ECX = 1, so every by-CL row on that disk ran with
    #    a shift count of one; this section sweeps the count and finds the
    #    dump's figure at CL = 0 and disk 1's everywhere else.
    ("SHL r32,imm",                0),
    ("SHL r32,CL",                 0),
    ("RCL r8,1",                   0),
    ("RCL r8,CL",                  0),
    ("RCL r8,CL indep",            1),
    ("AAM",                        0),
    ("MOV EAX,i + AAM",            0),
    ("MOV r32,imm",                0),
    ("AAD",                        0),
    ("MOV EAX,i + AAD",            0),
    ("LAHF",                       0),
    ("SAHF",                       0),
    ("LAHF + ADD r32",             0),
    ("LAHF + SAHF",                0),
    ("SAHF + ADD r32",             0),
    ("SAHF + SETC r8",             0),
    ("MOV EAX,i + SAHF",           0),
    ("MOV EAX,i + LAHF",           0),
    ("DIV r32 +reload",            0),
    ("reload only (32)",           0),
    ("IDIV r32 +reload",           0),
    ("DIV r32 chain",              0),
    ("MOVSB (no REP)",             0),
    ("STOSB (no REP)",             0),
    ("MOV DI + STOSB",             0),
    ("MOV SI,DI + MOVSB",          0),
    ("MOV SI,DI only",             0),
    ("LOOP (taken)",               0),
    ("JCXZ taken",                 0),
    ("JMP short",                  0),
    ("LOOP + 3 NOP",               0),
    ("JCXZ taken + 3 NOP",         0),
    ("JMP short + 3 NOP",          0),

    # -- section 8, the straight-line halves of the table 2-2 dot-product loop
    ("dot body, no CMP/Jcc",       0),
    ("dot body + CMP",             0),

    # -- section 9, the rows carried for the emulated side to be read against
    ("MOV ES,r16",                 0),
    ("FXTRACT +ld/st",             0),

    # -- section 10, POP mem against an address nothing just stored to. The
    #    three anchors are at line offset 12 (disk 6 section D): the pop is
    #    scored, the two rows with a push are HARNESS.
    ("PUSH mem + ADD SP",          0),
    ("SUB SP + POP mem",           0),
    ("4 microcoded PUSH/POP",      0),
    ("PUSH m + POP m same",        0),
    ("PUSH r16 + POP mem",         0),
    ("PUSH mem + POP r16",         0),
    ("POP mem + PUSH mem",         0),
    ("4 PUSH/POP two addrs",       0),

    # -- section 11, the transcendentals. The base operand only; see below.
    ("F2XM1 +ld/st",               0),
    ("FYL2X +ld/st",               0),
    ("FPATAN +ld/st",              0),
    ("FPTAN +ld/st",               0),
    ("FSIN +ld/st",                0),
    ("FCOS +ld/st",                0),
]] + [(DISK6, label, param) for label, param in [
    # -- disk 6, the sixth disk: every template is disk 4's or
    #    disk 5's character for character, measured in an order that was
    #    meant to test the control word and instead separated the two
    #    figures of the 64-bit store by the state of the target line in the
    #    data cache. Every row is selected: the ones measured into an
    #    uncached line carry the CACHE kind and are printed beside the
    #    scored twin measured into a cached one.
    ("NOP",                        0),
    ("ADD r32,r32 chain",          0),
    ("ADD r32,r32 indep",          0),
    ("IMUL r32,r32 chain",         0),
    ("FADD st0,st1 chain",         0),
    ("FADD st(i),st0 ind",         0),
    ("FMUL st0,st1 chain",         0),
    ("FMUL st(i),st0 ind",         0),
    ("FXCH st1",                   0),

    # -- section A, before any FLDCW: nothing since the anchors had read the
    #    store's line, so every store row is uncached except the FIDIV row,
    #    whose divisor sits in that line.
    ("ld/st only (64)",            0),
    ("FLD st0 + FSTP m64",         0),
    ("FST real_64",                0),
    ("FLD + FISTP int_64",         0),
    ("FRNDINT +ld/st",             0),
    ("FLD st0+FSCALE+FSTPm",       0),
    ("FLD + FSTP real_80",         0),
    ("ld/st only, div nocw",      64),
    ("FIDIV int_32, nocw",        64),

    # -- section B, the trigger: cached, by the FIDIV row before it
    ("ld/st only, gen+FLDCW",      0),

    # -- section C, the same stores after the FLDCW: cached until the line
    #    was replaced (the p_div64 ld/st row and the FNSAVE row)
    ("ld/st only (64)",            1),
    ("FLD st0 + FSTP m64",         1),
    ("FST real_64",                1),
    ("FLD + FISTP int_64",         1),
    ("FRNDINT +ld/st",             1),
    ("ld/st only (64)",           64),
    ("FIDIV int_32 +ld/st",       64),
    ("ld/st only, FNSAVE",         1),

    # -- section D, the stack rows at disk 5's line offset (12) and disk 1's
    #    (20): the memory push costs a cycle more at 12, the pop does not
    ("PUSH mem + ADD SP",          0),
    ("SUB SP + POP mem",           0),
    ("4 microcoded PUSH/POP",      0),
    ("PUSH m + POP m same",        0),
    ("PUSH mem + ADD SP @20",      0),
    ("SUB SP + POP mem @20",       0),
    ("4 mcode PUSH/POP @20",       0),
    ("PUSH m+POP m same @20",      0),
]] + [(DISK7, label, param) for label, param in [
    # -- disk 7, the seventh and last disk: every open silicon
    #    question on one boot. Section A: param 0 is the plain preamble the
    #    earlier disks used, param 1 the same preamble with one integer read
    #    of every target line first. The read-first rows kept the lines
    #    cached for the rows after them, so only the first row of section A
    #    (`ld/st only (64)` at param 0, 22.50) is in the uncached state.
    ("NOP",                        0),
    ("ADD r32,r32 chain",          0),
    ("ADD r32,r32 indep",          0),
    ("IMUL r32,r32 chain",         0),
    ("FADD st0,st1 chain",         0),
    ("FADD st(i),st0 ind",         0),
    ("FMUL st0,st1 chain",         0),
    ("FMUL st(i),st0 ind",         0),
    ("FXCH st1",                   0),
    # -- section A, the stores in both line states
    ("ld/st only (64)",            0),
    ("ld/st only (64)",            1),
    ("FLD st0 + FSTP m64",         0),
    ("FLD st0 + FSTP m64",         1),
    ("FST real_64",                0),
    ("FST real_64",                1),
    ("FLD + FISTP int_32",         0),
    ("FLD + FISTP int_32",         1),
    ("FLD + FISTP int_64",         0),
    ("FLD + FISTP int_64",         1),
    ("FLD + FSTP real_80",         0),
    ("FLD + FSTP real_80",         1),
    ("FLD m64 + FSTP m80",         0),
    ("FLD m64 + FSTP m80",         1),
    ("FIDIV int_32 +ld/st",       64),
    ("FIDIV int_32, rd",          64),
    # -- section A2, the load-operate-store groups in both states
    ("F2XM1 +ld/st",               0),
    ("F2XM1 +ld/st",               1),
    ("FYL2X +ld/st",               0),
    ("FYL2X +ld/st",               1),
    ("FYL2XP1 +ld/st",             0),
    ("FYL2XP1 +ld/st",             1),
    ("FPATAN +ld/st",              0),
    ("FPATAN +ld/st",              1),
    ("FPTAN +ld/st",               0),
    ("FPTAN +ld/st",               1),
    ("FSIN +ld/st",                0),
    ("FSIN +ld/st",                1),
    ("FCOS +ld/st",                0),
    ("FCOS +ld/st",                1),
    ("FSINCOS +ld/st",             0),
    ("FSINCOS +ld/st",             1),
    ("FPREM +ld/st",               0),
    ("FPREM +ld/st",               1),
    ("FPREM1 +ld/st",              0),
    ("FPREM1 +ld/st",              1),
    ("FRNDINT +ld/st",             0),
    ("FRNDINT +ld/st",             1),
    ("FSCALE +ld/st",              0),
    ("FSCALE +ld/st",              1),
    ("FXTRACT +ld/st",             0),
    ("FXTRACT +ld/st",             1),
    ("FSQRT +ld/st",              64),
    ("FSQRT +ld/st, rd",          64),
    ("FSQRT +ld/st (2.0)",         0),
    ("FSQRT +ld/st (2.0)",         1),
    ("FSQRT +ld/st (pi)",          0),
    ("FSQRT +ld/st (pi)",          1),
    ("FSQRT +ld/st (1e8)",         0),
    ("FSQRT +ld/st (1e8)",         1),
    ("FLD m64 + FBSTP m80",        0),
    ("FLD m64 + FBSTP m80",        1),
    ("FLD big + FBSTP m80",        0),
    ("FLD big + FBSTP m80",        1),
    ("FLD st0 + FBSTP m80",        0),
    ("FLD st0 + FBSTP m80",        1),
    # -- section A3, disk 5 section 11's operands, target line read first
    ("F2XM1 +ld/st (0.01)",        1),
    ("F2XM1 +ld/st (.999)",        1),
    ("FYL2X +ld/st (0.01)",        1),
    ("FYL2X +ld/st (1e5)",         1),
    ("FPATAN +ld/st (0.01)",       1),
    ("FPATAN +ld/st (1e5)",        1),
    ("FPTAN +ld/st (0.01)",        1),
    ("FPTAN +ld/st (1e5)",         1),
    ("FSIN +ld/st (0.01)",         1),
    ("FSIN +ld/st (1e5)",          1),
    ("FCOS +ld/st (0.01)",         1),
    ("FCOS +ld/st (1e5)",          1),
    # -- section B, a fastpath instruction behind a microcoded one
    ("FNSTSW AX + SAHF",           0),
    ("FNSTSW AX",                  0),
    ("FNSTCW m16",                 0),
    ("FNSTSW AX + NOP",            0),
    ("FNSTSW AX + MOV r,r",        0),
    ("FNSTSW AX + ADD r,r",        0),
    ("FNSTSW AX + MOV r,EAX",      0),
    ("FNSTSW AX + 2 MOV r,r",      0),
    ("FNSTSW AX + FNSTCW m",       0),
    ("FNSTCW m + FNSTSW AX",       0),
    ("FNSTCW m + SAHF",            0),
    ("FNSTCW m + MOV r,r",         0),
    # -- section C, a load reading what was just stored
    ("FCOM + FNSTSW m16",          0),
    ("FCOM+FNSTSWm+MOV+SAHF",      0),
    ("ST m32 + LD m32 same",       0),
    ("ST/LD m32 same +use",        0),
    ("ST m32 + LD m32 other",      0),
    ("ST/LD m32 other +use",       0),
    ("ST/LD m32 line+4 +use",      0),
    ("ST +1ALU+ LD same+use",      0),
    ("ST +2ALU+ LD same+use",      0),
    ("ST/LD m16 same +use",        0),
    ("ST/LD m16 other +use",       0),
    ("ST m32/LD m16 same+u",       0),
    ("ST m16/LD m32 same+u",       0),
    ("ST/LD m8 same +use",         0),
    ("ftol: FLD/FISTP/MOV",        0),
    ("ftol: FLD/FISTP/MOV",        1),
    ("FLD/FISTP/MOV other",        0),
    ("FLD/FISTP/MOV other",        1),
    # -- section D, the divide behind a zeroing reload
    ("DIV r32 +reload",            0),
    ("reload only (32)",           0),
    ("IDIV r32 +reload",           0),
    ("DIV r32 chain",              0),
    ("DIV r32 +reload MOV",        0),
    ("DIV r32 +reload SUB",        0),
    ("IDIV r32 +reload MOV",       0),
    ("DIV r16 +reload",            0),
    ("DIV r16 +reload MOV",        0),
    ("DIV r8 +reload",             0),
    ("DIV r8 +reload MOV",         0),
    ("DIV r8 +MOV AX only",        0),
    ("IMUL r32 + XOR r,r",         0),
    ("IMUL r32 + MOV r,0",         0),
    ("IMUL r32 + SUB r,r",         0),
    # -- section E, taken branches by target, and an alternating branch
    #   . The skipped NOPs are not executed; the encoder carries
    #    them as a gap after the branch so the next branch sits at the
    #    disk's own byte offset.
    ("JMP short",                  0),
    ("JCXZ taken",                 0),
    ("LOOP (taken)",               0),
    ("JMP short, aligned",         0),
    ("JMP over 6, same half",      0),
    ("JMP over 14 next half",      0),
    ("JMP over 30 next line",      0),
    ("JCXZ over14 next half",      0),
    ("JCXZ over30 next line",      0),
    ("LOOP over30 next line",      0),
    ("OR + JZ taken",              0),
    ("OR + JNZ not taken",         0),
    ("INC/TEST/JZ alt T,NT",       0),
    ("INC/TEST/JZ always T",       0),
    ("INC/TEST/JNZ never T",       0),
    # -- section F, PUSH mem and POP mem at every 4-byte offset
    ("PUSH mem@off + ADD SP",      0),
    ("PUSH mem@off + ADD SP",      4),
    ("PUSH mem@off + ADD SP",      8),
    ("PUSH mem@off + ADD SP",     12),
    ("PUSH mem@off + ADD SP",     16),
    ("PUSH mem@off + ADD SP",     20),
    ("PUSH mem@off + ADD SP",     24),
    ("PUSH mem@off + ADD SP",     28),
    ("SUB SP + POP mem @off",      0),
    ("SUB SP + POP mem @off",      4),
    ("SUB SP + POP mem @off",      8),
    ("SUB SP + POP mem @off",     12),
    ("SUB SP + POP mem @off",     16),
    ("SUB SP + POP mem @off",     20),
    ("SUB SP + POP mem @off",     24),
    ("SUB SP + POP mem @off",     28),
    # -- section G, the dot body minus one element
    ("dot body, no CMP/Jcc",       0),
    ("dot body + CMP",             0),
    ("dot body, one IMUL",         0),
    ("dot body, no IMUL",          0),
    ("dot body, no loads",         0),
    ("dot body, no ADD ECX",       0),
    ("dot body, no acc ADDs",      0),
    # -- section H, the x87 rows left open. `FINCSTP + FCOM st1` is
    #    deliberately absent: disk 5 measured the same two bytes at 15.00
    #    and this disk at 15.37, a run that is not steady over 72 copies
    #    (the count is not a multiple of 64), and two prices for one byte
    #    sequence would score the model against both.
    ("FRNDINT x4",                 0),
    ("FLD r64+FRNDINT+pop",        0),
    ("FLD+FRNDINT+FADD+pop",       0),
    ("FLD+FRNDINT+FADD+st",        1),
    ("FLD+FRNDINT+FST m+pop",      1),
    ("FSCALE x4",                  0),
    ("FSCALE + FXCH",              0),
    ("FINCSTP + FXCH st1",         0),
    ("FINCSTP + FLD1 + pop",       0),
    ("FLD r80 + FSTP st1",         0),
    ("2 FLD r80 + 2 FSTP",         0),
    ("2 FLD r80,FXCH,2 pop",       0),
    ("FLD r64 + FADDP",            0),
    # -- section J, INS and OUTS through port 80h, is deliberately
    #    absent: the figure is the tester's ISA bus (about 140 cycles a
    #    byte out, 54 in), which the emulator's board models and no
    #    instruction timing model can. Section I prints faults, not
    #    rows.
]]

# Forty-three rows of disk 5 are deliberately absent (200 on the disk, 157
# selected), in five groups: 18 + 18 + 2 + 4 + 1.
#
# THE SIX ROWS THAT DISAGREED WITH AN EARLIER DISK ON IDENTICAL BYTES are all
# selected now, and the sixth disk is why. `ld/st only (64)`
# at param 0 (6.00 here, 22.50 on disk 4), `FRNDINT +ld/st` (9.50 against
# 28.00) and `FIDIV int_32 +ld/st` at param 64 (83.00 against 98.00) are one
# cache state each: disk 5's store went into a line its section 2 had read
# and disk 4's into one nothing had, and disk 4's `FI_B` is in another line
# than its `FQ_DST` where disk 5's is not. Disk 5's figures are scored and
# disk 4's carry the CACHE kind. Section 10's three anchors -- `PUSH mem +
# ADD SP` (3.00 against disk 1's 2.00), `SUB SP + POP mem` (3.00 against
# 6.00) and `4 microcoded PUSH/POP` (12.00 against 10.00) -- are the
# operand's position in its line: disk 6 measured both offsets in one boot,
# the push costs one more at this disk's, the pop does not, and disk 1's
# 6.00 is reproduced nowhere. The pop is scored, the two rows with a push
# carry the HARNESS kind, and disk 1's pop row does too.
#
# THE OPERAND-VALUE AND ADDRESS-VALUE ROWS. `FLD big + FBSTP m80` assembles to
# the same bytes as `FLD m64 + FBSTP m80` beside it and differs only in the
# value at the address loaded -- pi against 123456789.0 -- and costs 198.00
# against 161.00. Section 10's `PUSH m + POP m other` (9.00) and
# `4 PUSH/POP disjoint` (13.50) are byte for byte `PUSH m + POP m same` (6.00)
# and `4 PUSH/POP two addrs` (10.00) with a different displacement VALUE, and
# a displacement reaches the model as a length and never as an address. That
# those pairs separate by three and by three and a half cycles on silicon is
# the answer that was wanted, and it is an answer no per-form table can hold.
# Section 6's three extra FSQRT operands and section
# 11's twelve extra transcendental operands assemble to the same bytes as the
# row beside them and differ only in what is at the address they load. The
# model carries no operand values, so scoring them would score one instruction
# stream three times and count two of them as failures -- the same exclusion
# the throughput harness applies. That the silicon spread is real and large
# (FSQRT 92 to 125, FPTAN 445 to 582, FSIN 328 to 464) is the finding; it is
# not something a per-form table can be held to.
#
# THE BY-CL AND BY-AL ROWS. Section 7's ten `SHL r32,CL` rows, two
# `RCL r8,CL chain` rows and six `MOV EAX,i + AA?` rows are one instruction
# stream apiece under a preamble that changes a register value. Same bytes,
# same exclusion. The scored row of each set is the one whose count or operand
# matches what disk 1 ran, so the two disks' figures are comparable.
#
# THE PRECISION-CONTROL ROWS. `FDIV 1/1 all-ones` at 24 and 53 bits, on the
# same footing as disk 4's: the model carries no control word, and 64 is
# FINIT's own setting. All three read 64.00, so on the trivial operand the
# setting is worth nothing at all; the 64-bit row is selected and is
# an operand-value row, see VALUE below.
#
# THE LOOPS. `LOOP counted 16` and section 8's three dot-product loops execute
# a backward branch many times; this test replays a straight line of copies and
# cannot reproduce a loop's period. Section 8's two straight-line bodies are
# scored instead, which is the half of that measurement the replay can do.
#
# MOV SS,r16. Silicon reads 3.00, the same as MOV ES -- but the emulated twin
# of that row returns c1 == c2, sixty-four extra copies costing literally
# zero, so the emulated row cannot be quoted and there is still no
# emulated side to read the silicon figure against.

# Disk 4 rows deliberately absent.
#
# `FDIV one over one` is mislabelled: it was given the
# divide preamble rather than an all-ones stack, so it is a drifting chain and
# not the operand control its name claims. Disk 5 measured the row it was
# meant to be -- a genuine all-ones stack at each precision -- and read 64.00
# at all three where this row read 71.91, 72.52 and 72.65, which retires it:
# those were the chain's figures, and disks 1 and 5 carry the all-ones one.
#
# The whole of section 2, the divide-overlap sweep, measures how much
# independent work hides under a divide. That is a property of the reorder
# buffer and the scheduler rather than of a timing table, and it is worth its
# own test rather than being folded into a table of per-form costs.
#
# The 24- and 53-bit precision-control rows. The model carries no control
# word, so all three rows of a group are the same instruction stream to it and
# scoring all three would count one measurement three times and two of them as
# failures. The 64-bit row is taken because that is FINIT's own setting. The
# effect is small on this part anyway -- 73.50 against 76.00, a saving of 3.3%
# where a Pentium halves its divide.

# Four rows of disk 3 section 1 are deliberately absent.
#
# `mov ss,sel` measures 8.50 where the other four segment registers measure
# 2.00, and the emulated twin of the real-mode MOV SS row returns c1 == c2 --
# 64 extra copies costing literally zero, which is impossible. That row
# cannot be quoted; the protected-mode figure is sound but there is
# no emulated counterpart to read it against, and the model has no separate SS
# path to charge it to.
#
# `mov es,null` and `mov es, 2 sel alt` assemble to the same bytes as
# `mov es,sel` and differ only in the register VALUE, which the model does not
# carry. Scoring them would score the same instruction twice and count one of
# the two as a failure. Same exclusion the throughput harness applies to the
# operand-value rows.
#
# `far call + retf` and `int 60h + iretd` transfer control out of the timed
# buffer, so the half of each pair that returns is not in the instruction
# stream this test replays. A straight-line replay cannot reproduce either
# figure and would be scoring half a measurement.

# MOV SS,r16 is deliberately absent. Its emulated twin returns c1 == c2 --
# 64 extra copies of the group costing literally zero -- so the emulated side
# of that row is not a measurement and the row cannot be quoted. The silicon
# side is sound; nothing here needs it.

# Rows printed and not scored, and why. The test prints the kind.
#
# HARNESS: the result file measures the row faithfully but it is a property
# of the instrument rather than of the part. The ENTER ramp is exactly linear
# at every level but these four, deterministically across sixteen trials,
# an alignment effect of the harness's generated code. A model that
# reproduced them would be reproducing the harness.
#
# VALUE: the row measures an operand-value shortcut the model has no operand
# values to take. Disk 4's FSQRT operand is 4.0, an exact square, and its net
# matches the InstLatx64 dump's easy case of 73 rather than the dump's general
# figure of 116.1, which is what the model carries. The all-ones
# divide chains -- disk 1's `FDIV st0,st1 chain` and disk 5's `FDIV 1/1
# all-ones`, 64.00 both -- are the same shape: the model carries the general
# divide, 76.00 from the periodic chain, and the dump agrees at 80.1 general
# against 64.1 to 67.1 for trivial divisors. Scoring these would score
# the model against the wrong one of two figures the same part gives. Same
# exclusion the throughput harness applies to its own operand-value rows.
#
# CACHE: the row stores into a 32-byte line the disk's data cache
# did not hold at the time -- nothing in the row's preamble or template read
# it, and a write miss on this part is a single external write that leaves
# the line invalid (TRM table 2-2), two of them for an 8-byte store, three
# for ten bytes, in the retirement stream. The emulator has no data cache and
# every store it charges is a hit, so the figure the model carries is the one
# measured into a cached line, and the uncached twin is printed beside it.
# Which rows those are is decided from the listings (which operands share the
# target's line) and the file order (which row last read it), not from the
# figure; the sixth disk is the measurement that separated the two states on
# the same template in one boot.
#
# Keyed by disk as well as by row, because the same row is one state on one
# disk and the other on another.
HARNESS = 1
VALUE = 2
CACHE = 3
ARTIFACT = {(DISK1, "ENTER 0,lvl + LEAVE", lvl): HARNESS for lvl in (8, 9, 24, 25)}
ARTIFACT[(DISK4, "FSQRT +ld/st", 64)] = VALUE
ARTIFACT[(DISK5, "FSQRT +ld/st", 64)] = VALUE
ARTIFACT[(DISK5, "FDIV st0,st1 chain", 0)] = VALUE
ARTIFACT[(DISK5, "FDIV 1/1 all-ones", 64)] = VALUE

# Disk 4: FQ_DST shares its line with FW_A, FD_A, FD_DST and FD_C only, so the
# rows reading one of those (ld/st only (32), FDIV real_32, ftol) are cached
# and every other store row is not.
for label, param in [
    ("FDIV real_64 +ld/st", 64), ("ld/st only (64)", 64),
    ("FIDIV int_32 +ld/st", 64),
    ("FIST int_32", 0), ("FLD + FISTP int_32", 0), ("FLD + FISTP int_16", 0),
    ("FLD + FISTP int_64", 0), ("FST real_32", 0), ("FST real_64", 0),
    ("FLD + FSTP real_80", 0),
    ("ld/st only (64)", 0), ("F2XM1 +ld/st", 0), ("FYL2X +ld/st", 0),
    ("FYL2XP1 +ld/st", 0), ("FPATAN +ld/st", 0), ("FPTAN +ld/st", 0),
    ("FSIN +ld/st", 0), ("FCOS +ld/st", 0), ("FSINCOS +ld/st", 0),
    ("FPREM +ld/st", 0), ("FPREM1 +ld/st", 0), ("FRNDINT +ld/st", 0),
    ("FSCALE +ld/st", 0), ("FXTRACT +ld/st", 0),
]:
    ARTIFACT[(DISK4, label, param)] = CACHE

# Disk 5: section 2 read the line (FD_PI), section 3's first five rows are
# cached, the line was replaced before FSCALE +ld/st and nothing read it
# again except the four FIDIV rows of section 5.
for label, param in [
    ("FSCALE +ld/st", 0), ("FLD st0+FSCALE+FSTPm", 0),
    ("FLD + FSTP real_80", 0), ("FLD m64 + FSTP m80", 0),
    ("FLD m64 + FBSTP m80", 0), ("FLD st0 + FBSTP m80", 0),
    ("ld/st only (64)", 64), ("FXTRACT +ld/st", 0),
    ("F2XM1 +ld/st", 0), ("FYL2X +ld/st", 0), ("FPATAN +ld/st", 0),
    ("FPTAN +ld/st", 0), ("FSIN +ld/st", 0), ("FCOS +ld/st", 0),
]:
    ARTIFACT[(DISK5, label, param)] = CACHE

# Disk 6: section A uncached but for the FIDIV row, B and C's p_gen rows
# cached, C's p_div64 ld/st row and FNSAVE row uncached.
for label, param in [
    ("ld/st only (64)", 0), ("FLD st0 + FSTP m64", 0), ("FST real_64", 0),
    ("FLD + FISTP int_64", 0), ("FRNDINT +ld/st", 0),
    ("FLD st0+FSCALE+FSTPm", 0), ("FLD + FSTP real_80", 0),
    ("ld/st only, div nocw", 64), ("ld/st only (64)", 64),
    ("ld/st only, FNSAVE", 1),
]:
    ARTIFACT[(DISK6, label, param)] = CACHE

# Disk 7: only the first store row runs into an uncached line; every row
# after it follows a read-first row that brought the lines in. The FSQRT
# rows are the exact-square operand (VALUE, as on disks 4 and 5) and three
# more operands the model carries no value for; section A3's operand rows
# and `FLD big + FBSTP m80` (the same bytes as `FLD m64 + FBSTP m80`, a
# different value at the address) are VALUE for the same reason.
ARTIFACT[(DISK7, "ld/st only (64)", 0)] = CACHE
for label, param in [
    ("FSQRT +ld/st", 64), ("FSQRT +ld/st, rd", 64),
    ("FSQRT +ld/st (2.0)", 0), ("FSQRT +ld/st (2.0)", 1),
    ("FSQRT +ld/st (pi)", 0), ("FSQRT +ld/st (pi)", 1),
    ("FSQRT +ld/st (1e8)", 0), ("FSQRT +ld/st (1e8)", 1),
    ("FLD big + FBSTP m80", 0), ("FLD big + FBSTP m80", 1),
    ("F2XM1 +ld/st (0.01)", 1), ("F2XM1 +ld/st (.999)", 1),
    ("FYL2X +ld/st (0.01)", 1), ("FYL2X +ld/st (1e5)", 1),
    ("FPATAN +ld/st (0.01)", 1), ("FPATAN +ld/st (1e5)", 1),
    ("FPTAN +ld/st (0.01)", 1), ("FPTAN +ld/st (1e5)", 1),
    ("FSIN +ld/st (0.01)", 1), ("FSIN +ld/st (1e5)", 1),
    ("FCOS +ld/st (0.01)", 1), ("FCOS +ld/st (1e5)", 1),
]:
    ARTIFACT[(DISK7, label, param)] = VALUE

# `FSCALE + FXCH` (2.00 against `FSCALE x4`'s 7.00) is an operand-value row
# too. Both run under p_fpu, so st0 = st1 = 1.0, and FSCALE leaves st1 alone:
# without the exchange st1 stays 1.0 and st0 merely doubles, but the exchange
# makes each result the next copy's EXPONENT, so 2^trunc(1.71799e10) overflows
# on the fifth copy and every copy after it scales infinity by infinity. The
# harness differences 8 copies against 72, so 2.00 is what the part's FSCALE
# costs on infinities. The exchange breaks no dependency -- disk 4's
# `FADD chain + FXCH` reads the same 3.00 a FADD as the chain without it.
ARTIFACT[(DISK7, "FSCALE + FXCH", 0)] = VALUE

# The stack rows at line offset 12 (disk 5's, and disk 6's GEN + 20): the
# memory push costs one cycle more there than at offset 20, on one boot
# measuring both (disk 6 section D). The model reads no address, so the
# offset-20 figures are the ones scored and these are HARNESS, as ENTER's
# alignment rows are. Disk 1's SUB SP + POP mem (6.00) is not reproduced at
# its own offset by disk 6 (3.00) and reads 3.00 on disk 5 too: HARNESS.
# `PUSH mem + POP r16` holds one memory push whose operand is read out of the
# cache, the same one those rows hold, and carries the same cycle: disk 5
# reads 4.00 where the three offset-20 siblings say 3.00.
for disk in (DISK5, DISK6):
    for label in ("PUSH mem + ADD SP", "4 microcoded PUSH/POP",
                  "PUSH m + POP m same"):
        ARTIFACT[(disk, label, 0)] = HARNESS
ARTIFACT[(DISK5, "PUSH mem + POP r16", 0)] = HARNESS
ARTIFACT[(DISK1, "SUB SP + POP mem", 0)] = HARNESS

# Disk 7's section F sweeps the operand across all eight 4-byte offsets of a
# 32-aligned line and reads 4.50 at every one of them, where disks 1, 5 and 6
# read 2.00 and 3.00 on the same template bytes under the same preamble. The
# flat sweep rules out the operand's own position, and the POP rows beside
# them read the model's 3.00 at all eight, which rules out the line the
# operand sits in. What differs is the other end of the push: this disk's
# measurement stack top is 32-aligned (0x70C0, against 0x65F0, 0x7970 and
# 0x3490 on disks 1, 5 and 6), so the word a PUSH writes lands at line offset
# 30 rather than 14 -- in the line below the top, which nothing on that disk
# ever reads, where the earlier disks put it in the line every RET reads its
# return address from. The model reads no stack address, so 2.00 stays the
# scored figure and these are HARNESS, as the offset-12 rows are.
for off in range(0, 32, 4):
    ARTIFACT[(DISK7, "PUSH mem@off + ADD SP", off)] = HARNESS

# Rows whose expected value is the SLOPE of a sweep between two counts, and
# whose replay is ONE block holding ONE instruction rather than the 8-vs-72
# difference: REP CMPS ends the emulator's block after every iteration and
# re-enters it, so what the emulator charges an iteration is a
# one-instruction block, and what the part charges it is the sweep's
# steady state. (disk, row label, sweep label, low count, high count).
BLOCK = 1
SLOPES = [
    (DISK1, "REPE CMPSB per iteration", "REPE CMPSB +reload", 512, 1024),
]

# Disks 1 to 5 number their sections; disk 6 letters them, because its order
# is the experiment (0, A, B, C, D). The section is a label either way.
SECTION_RE = re.compile(r'^=== ([0-9A-Z]+)\.')
ROW_RE = re.compile(
    r'^(.*?)\s+(-?\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(-?\d+\.\d+)\s*$')

# The unroll counts the disk harnesses difference between.
UNROLL_LOW = 8
UNROLL_HIGH = 72
UNROLL_DELTA = UNROLL_HIGH - UNROLL_LOW


def parse(path):
    """Return {(label, param): (ins, c1, c2, printed)} for every row."""
    rows = {}
    section = None
    for line in open(path, encoding='ascii', errors='replace'):
        line = line.rstrip('\n')
        m = SECTION_RE.match(line)
        if m:
            section = m.group(1)
            continue
        if section is None:
            continue
        m = ROW_RE.match(line)
        if not m:
            continue
        label = m.group(1).strip()
        param, ins, c1, c2 = (int(m.group(i)) for i in (2, 3, 4, 5))
        printed = float(m.group(6))
        key = (label, param)
        if key in rows:
            # A disk may re-measure a row in a later section as that section's
            # own control -- disk 4 prints FLD real_64 + FSTP in section 0 as
            # an anchor and again in section 3 as the reload control. The two
            # have to be the same measurement, or the name means two things.
            if rows[key][:3] != (ins, c1, c2):
                raise SystemExit(
                    "row %r appears twice in %s with different counts: "
                    "%r and %r" % (key, path, rows[key][:3], (ins, c1, c2)))
            continue
        rows[key] = (ins, c1, c2, printed, section)
    return rows


MODE_OF_DISK = {DISK1: MODE_REAL16, DISK3: MODE_PROT32, DISK4: MODE_REAL16,
                DISK5: MODE_REAL16, DISK6: MODE_REAL16, DISK7: MODE_REAL16}


def main():
    if len(sys.argv) == 3:
        corpus, out_path = sys.argv[1], sys.argv[2]
    elif len(sys.argv) == 1:
        corpus   = os.path.dirname(os.path.abspath(__file__))
        out_path = os.path.join(corpus, "..", "k5_silicon_forms.h")
    else:
        raise SystemExit(__doc__)
    parsed = {}
    for disk in (DISK1, DISK3, DISK4, DISK5, DISK6, DISK7):
        parsed[disk] = parse(os.path.join(corpus, 'silicon', disk))

    emitted = []
    for disk, label, param in WANTED:
        src = os.path.join(corpus, 'silicon', disk)
        key = (label, param)
        if key not in parsed[disk]:
            raise SystemExit(
                "gen_silicon_forms: %s has no row %r -- the result file is "
                "the only copy of this measurement, so a missing row is a "
                "bad selector and not a reason to skip it" % (src, key))
        ins, c1, c2, printed, section = parsed[disk][key]
        if c2 <= c1:
            raise SystemExit("row %r has c2 <= c1 (%d, %d)" % (key, c1, c2))
        cycles = (c2 - c1) / UNROLL_DELTA / ins
        # The printed column is what the harness computed on the machine.
        # Recomputing it here is the check that the arithmetic on the disk
        # was right; a disagreement means one of the two is wrong and
        # neither may be used.
        if abs(cycles - printed) > 0.01:
            raise SystemExit(
                "row %r recomputes to %.4f against a printed %.2f" %
                (key, cycles, printed))
        emitted.append((label, param, ins, cycles, section,
                        ARTIFACT.get((disk,) + key, 0), MODE_OF_DISK[disk],
                        disk, 0))

    # Every artifact names a selected row, or the kind is attached to nothing.
    selected = {(disk, label, param) for disk, label, param in WANTED}
    unused = sorted(set(ARTIFACT) - selected)
    if unused:
        raise SystemExit("gen_silicon_forms: artifact kind on no selected row: %s"
                         % ", ".join("%s %r %d" % k for k in unused))

    for disk, label, sweep, lo, hi in SLOPES:
        src = os.path.join(corpus, 'silicon', disk)
        pts = {}
        for count in (lo, hi):
            key = (sweep, count)
            if key not in parsed[disk]:
                raise SystemExit("gen_silicon_forms: %s has no row %r for the "
                                 "slope %r" % (src, key, label))
            ins, c1, c2, printed, section = parsed[disk][key]
            cycles = (c2 - c1) / UNROLL_DELTA / ins
            if abs(cycles - printed) > 0.01:
                raise SystemExit(
                    "row %r recomputes to %.4f against a printed %.2f" %
                    (key, cycles, printed))
            pts[count] = (cycles, section)
        slope = (pts[hi][0] - pts[lo][0]) / (hi - lo)
        emitted.append((label, 0, 1, slope, pts[hi][1], 0,
                        MODE_OF_DISK[disk], disk, BLOCK))

    # The test joins a row to its encoder on (name, mode) and hands it the
    # row's param, so two rows agreeing on all three replay the SAME bytes. If
    # their figures differ, one of them is guaranteed to fail however good the
    # model is, and the failure would be read as a modelling error rather than
    # as two disks disagreeing. Refuse it here, where the disagreement is
    # visible, rather than in the test, where it is not.
    # The divisor is part of the comparison: the test scales the model's
    # figure by the row's own ins, so two disks agreeing per instruction but
    # printing different divisors would still score one byte sequence two
    # ways.
    # A row printed and not scored is exempt: it exists to record the state
    # the instrument was in (an uncached target line, an operand position)
    # beside the row that is scored, and the reason is its artifact kind.
    by_form = {}
    for label, param, ins, cycles, section, artifact, mode, disk, block in emitted:
        if artifact:
            continue
        by_form.setdefault((label, mode, param), []).append((cycles, ins, disk))
    for (label, mode, param), seen in sorted(by_form.items()):
        if (max(c for c, _, _ in seen) - min(c for c, _, _ in seen) > 0.01
                or len({i for _, i, _ in seen}) > 1):
            raise SystemExit(
                "gen_silicon_forms: %r param %d is selected from more than "
                "one disk in mode %d with different figures or divisors -- "
                "the test replays one byte sequence for a form and would "
                "score it against both:\n%s"
                % (label, param, mode, "\n".join(
                    "    %-14s %8.2f  ins %d" % (d, c, i) for c, i, d in seen)))

    with open(out_path, 'w', encoding='ascii', newline='\n') as f:
        f.write(HEADER)
        f.write("static const k5_silicon_form_t silicon_forms[] = {\n")
        width = max(len(name) for name, *_ in emitted) + 3
        last = None
        for name, param, ins, cycles, section, artifact, mode, disk, block in emitted:
            if (disk, section) != last:
                f.write("\n    /* %s, %s -- section %s%s */\n" %
                        (DISK_TITLE[disk], MODE_TITLE[mode], section,
                         SECTION_TITLE.get((disk, section), "")))
                last = (disk, section)
            f.write("    { %-*s %6d, %2d, %9.4f, %d, %d, %d },\n" %
                    (width, '"%s",' % name, param, ins, cycles, artifact, mode,
                     block))
        f.write("};\n")
    print("gen_silicon_forms: %d rows -> %s" % (len(emitted), out_path))


MODE_TITLE = {
    MODE_REAL16: "16-bit real mode",
    MODE_PROT32: "32-bit protected mode",
}

DISK_TITLE = {DISK1: "Disk 1", DISK3: "Disk 3", DISK4: "Disk 4",
              DISK5: "Disk 5", DISK6: "Disk 6", DISK7: "Disk 7"}

SECTION_TITLE = {
    (DISK1, "1"): ", documented forms, the attribution anchor",
    (DISK1, "4"): ", string operations without REP",
    (DISK1, "5"): ", ENTER, LEAVE and the stack block moves",
    (DISK1, "6"): ", segment loads in real mode",
    (DISK1, "7"): ", the MROM entry penalty",
    (DISK3, "1"): ", descriptor walks and the protected-mode-only forms",
    (DISK3, "2"): ", native 32-bit forms, the second engine's anchors",
    (DISK3, "4"): ", the two paging instructions",
    (DISK4, "0"): ", forms table 2-3 does document, the anchor",
    (DISK4, "1"): ", the divide",
    (DISK4, "3"): ", float to int and back",
    (DISK4, "4"): ", control word, status word and stack housekeeping",
    (DISK4, "5"): ", the transcendentals",
    (DISK4, "6"): ", the constant loads",
    (DISK4, "7"): ", whole-state save and restore",
    (DISK4, "8"): ", FXCH in an FPU-bound stream",
    (DISK5, "0"): ", the anchors both earlier disks carry",
    (DISK5, "1"): ", the stack-pointer ops against the two ALUs",
    (DISK5, "2"): ", the shape of the load-and-pop chain",
    (DISK5, "3"): ", where the FRNDINT and FSCALE group's cost sits",
    (DISK5, "4"): ", the status word after a writer",
    (DISK5, "5"): ", packed BCD and the 16-bit FIDIV, timed nowhere else",
    (DISK5, "6"): ", the earlier disks' own harness defects, redone",
    (DISK5, "7"): ", the rows disk 1 and the InstLatx64 dump disagree on",
    (DISK5, "8"): ", the dot-product body without its branch",
    (DISK5, "9"): ", the rows the emulated side is read against",
    (DISK5, "10"): ", POP mem against an address nothing just stored to",
    (DISK5, "11"): ", the transcendentals, base operand",
    (DISK6, "0"): ", the anchors every disk repeats",
    (DISK6, "A"): ", the 64-bit stores before any FLDCW, target line uncached",
    (DISK6, "B"): ", the FLDCW trigger row, target line cached by the row before",
    (DISK6, "C"): ", the same stores after it, cached until the line was replaced",
    (DISK6, "D"): ", the stack rows at two line offsets",
    (DISK7, "0"): ", the anchors every disk repeats",
    (DISK7, "A"): ", the stores, param 0 plain and param 1 with the target line read first",
    (DISK7, "A2"): ", the load-operate-store groups in both line states",
    (DISK7, "A3"): ", disk 5 section 11's operands with the target line read first",
    (DISK7, "B"): ", a fastpath instruction behind a microcoded one",
    (DISK7, "C"): ", a load reading what was just stored",
    (DISK7, "D"): ", the divide behind a zeroing reload",
    (DISK7, "E"): ", taken branches by target, and an alternating branch",
    (DISK7, "F"): ", PUSH mem and POP mem at every 4-byte offset of a line",
    (DISK7, "G"): ", the dot body minus one element",
    (DISK7, "H"): ", the x87 rows still left over",
}

HEADER = '''/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          AMD-K5 timing model -- measurements taken on a physical AMD-K5
 *          PR133, for k5_silicon_test.c.
 *
 *          GENERATED by src/cpu/tests/k5/gen_silicon_forms.py from the
 *          result files in src/cpu/tests/k5/silicon. Do not edit: every figure is
 *          recomputed from that file's raw two-point counts as
 *          (c2 - c1) / 64 / ins and checked against the column the harness
 *          printed on the machine, so a hand edit here is a number nobody
 *          derived. Add a row by adding its selector to the generator and
 *          its encoder to the test.
 *
 *          Provenance: every figure here was measured by onethirdxcubed on
 *          their AMD-K5 PR133 (CPUID.1 EAX 00000514, 99.65 MHz, ECS
 *          P5HX-B): four DOS harnesses on 2026-08-30, a fifth and a sixth
 *          on the same machine, both returned 2026-09-01 (their files
 *          record only the CPUID). The machine is the tester's, so these
 *          files are the only measurements made for this model.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */

'''

if __name__ == '__main__':
    main()
