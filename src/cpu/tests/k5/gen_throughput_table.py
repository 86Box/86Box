#!/usr/bin/env python3
"""Generate a throughput test's form table from the InstLatx64 corpus.

A forms header pairs each InstLatx64 form with the encoding the harness emits
for it and the figure the parts measured. The encoding half is written here,
by hand, because only a person can say which byte sequence a dump row names,
and it is one table for every family because one harness measured every part.
The measured half is never written by hand: the first version of the K5's was
hand-copied and carried five figures no dump contains, which made the harness
report two model faults that do not exist. Every figure below comes out of a
TSV at generation time.

    python3 src/cpu/tests/k5/gen_throughput_table.py

with no arguments reads extracted/instlatx64-x86.tsv beside this script and
writes ../k5_throughput_forms.h. Another family takes the TSV, the header and
--model / --parts, e.g. --model k6 --parts 0000562,0000570.

Eligibility, and how a figure's weight is recorded:

  * Every part that measured a form must report the same figure. A form the
    parts disagree about is not eligible, and for the K5 -- the one family
    whose model carries a template per generation -- the disagreements that
    split cleanly by generation go to a second table at the foot of the file
    instead.
  * A form only ONE part measured is eligible too, and marked uncorroborated.
    Most families have a single dump, where "the parts agree" is a statement
    about nothing; refusing those rows would mean measuring those families
    not at all. The mark travels into the header so the test can count them
    apart, and a single reading is never presented as agreement.

A form named in the spec that the corpus lacks, or that the parts disagree
about, is a hard error: the spec is wrong and the table must not be written.

Provenance that does not travel. A row can be withheld from scoring because
of what the harness fed the instruction -- a square root of zero, a shift
whose count was zero. That is a property of the instrument and holds on every
part it ran on, so it is emitted for every model. A row withheld because the
K5 disks in silicon/ contradict the K5 dump at that encoding is a statement
about the K5 corpus, and says nothing about a Pentium or a K6; it is emitted
for the K5 alone and those rows score normally everywhere else.
"""

import argparse
import csv
import os
import sys

# The K5's five, which are what this ran on before it took a parts list, and
# so are what it still does when none is given.
K5_PARTS = ["0000500", "0000501", "0000511", "0000514", "0000524"]

# (form, encoding, opcode, ext, width, nr66, chain_reg)
#
# form      the row's string exactly as the dump writes it, leading spaces and
#           all, so the join back to the corpus is a string compare.
# opcode    the opcode byte; for the 0F map, the byte after the escape; for the
#           x87 encodings, the escape byte itself.
# ext       ModR/M[5:3] for the group encodings; the whole ModR/M byte, less the
#           stack index where the form carries one, for the x87 encodings.
# width     8, 16 or 32. 16 emits an operand-size prefix.
# nr66      operand-size prefixes to emit on their own, for the NOP rows that
#           measure decode bandwidth rather than an operation.
# chain_reg the register the chained run uses as the explicit operand, where
#           the dump names one; -1 to take the harness's default. For the x87
#           encodings this is the stack index ST(i) instead.
#
# A row may carry an eighth field, early_out, which names a reason the dump's
# figure is not the one to hold the model to. Those rows print with what the
# dump measured and are scored neither way. Rows that omit the field are
# scored.
#
#   EARLY_OUT   the figure is a shortcut the hardware takes because of the
#               operand values the row names -- FSQRT of zero, a divide with a
#               zero numerator. The model carries no operand values, so it
#               cannot reach such a path.
#   COUNT_ZERO  the figure is the count-of-zero case of a shift or rotate by
#               CL. Disk 5 sweeps the count and the part reads the printed
#               one cycle at every non-zero count; the
#               model cannot see the count, charges the common case, and is
#               scored on it by k5-silicon.
#   DISK        two of the K5 disks measure a different figure at the
#               same encoding, with the operand varied where it could
#               matter. The model is charged from the disks and scored on
#               them by k5-silicon; the dump's figure is kept beside it.
EARLY_OUT = 1
COUNT_ZERO = 2
DISK = 3
SPEC = [
    # -- moves ------------------------------------------------------------
    ("MOV r8, imm8",       "ENC_SHORT_REG_IMM", 0xb0, 0,  8, 0, -1),
    ("MOV r16, imm16",     "ENC_SHORT_REG_IMM", 0xb8, 0, 16, 0, -1),
    ("MOV r32, imm32",     "ENC_SHORT_REG_IMM", 0xb8, 0, 32, 0, -1),
    ("MOV r8, r8",         "ENC_RM_REG",        0x88, 0,  8, 0, -1),
    ("MOV r16, r16",       "ENC_RM_REG",        0x89, 0, 16, 0, -1),
    ("MOV r32, r32",       "ENC_RM_REG",        0x89, 0, 32, 0, -1),
    ("MOVSX r16, r8",      "ENC_0F_REG_RM",     0xbe, 0, 16, 0, -1),
    ("MOVSX r32, r8",      "ENC_0F_REG_RM",     0xbe, 0, 32, 0, -1),
    ("MOVSX r32, r16",     "ENC_0F_REG_RM",     0xbf, 0, 32, 0, -1),
    ("MOVZX r16, r8",      "ENC_0F_REG_RM",     0xb6, 0, 16, 0, -1),
    ("MOVZX r32, r8",      "ENC_0F_REG_RM",     0xb6, 0, 32, 0, -1),
    ("MOVZX r32, r16",     "ENC_0F_REG_RM",     0xb7, 0, 32, 0, -1),
    ("XCHG r8, r8",        "ENC_RM_REG",        0x86, 0,  8, 0, -1),
    ("XCHG r16, r16",      "ENC_RM_REG",        0x87, 0, 16, 0, -1),
    ("XCHG r32, r32",      "ENC_RM_REG",        0x87, 0, 32, 0, -1),
    ("LEA r32, [r32+r32]",     "ENC_LEA_BI",     0x8d, 0, 32, 0, -1),
    ("LEA r32, [r+r+disp8]",   "ENC_LEA_BI_D8",  0x8d, 0, 32, 0, -1),
    ("LEA r32, [r+r*8]",       "ENC_LEA_BI8",    0x8d, 0, 32, 0, -1),
    ("LEA r32, [r+r*8+disp8]", "ENC_LEA_BI8_D8", 0x8d, 0, 32, 0, -1),
]

# The ALU group: same shape, one opcode pair each, all three widths.
for mnem, op8 in (("ADD", 0x00), ("OR", 0x08), ("ADC", 0x10), ("SBB", 0x18),
                  ("AND", 0x20), ("SUB", 0x28), ("XOR", 0x30), ("CMP", 0x38),
                  ("TEST", 0x84)):
    SPEC.append(("%s r8, r8" % mnem,   "ENC_RM_REG", op8,     0,  8, 0, -1))
    SPEC.append(("%s r16, r16" % mnem, "ENC_RM_REG", op8 + 1, 0, 16, 0, -1))
    SPEC.append(("%s r32, r32" % mnem, "ENC_RM_REG", op8 + 1, 0, 32, 0, -1))

SPEC += [
    # ADD is the one ALU mnemonic the dumps take through every immediate form,
    # so the immediate encodings are exercised there and nowhere else.
    ("ADD r8, imm8",       "ENC_RM_IMM8",  0x80, 0,  8, 0, -1),
    ("ADD r16, imm8",      "ENC_RM_IMM8",  0x83, 0, 16, 0, -1),
    ("ADD r32, imm8",      "ENC_RM_IMM8",  0x83, 0, 32, 0, -1),
    ("ADD r16, imm16",     "ENC_RM_IMMZ",  0x81, 0, 16, 0, -1),
    ("ADD r32, imm32",     "ENC_RM_IMMZ",  0x81, 0, 32, 0, -1),
    ("ADD al, imm8",       "ENC_ACC_IMM",  0x04, 0,  8, 0, -1),
    ("ADD ax, imm16",      "ENC_ACC_IMM",  0x05, 0, 16, 0, -1),
    ("ADD eax, imm32",     "ENC_ACC_IMM",  0x05, 0, 32, 0, -1),

    # -- unary ------------------------------------------------------------
    ("NOT r8",             "ENC_RM_EXT",   0xf6, 2,  8, 0, -1),
    ("NOT r16",            "ENC_RM_EXT",   0xf7, 2, 16, 0, -1),
    ("NOT r32",            "ENC_RM_EXT",   0xf7, 2, 32, 0, -1),
    ("NEG r8",             "ENC_RM_EXT",   0xf6, 3,  8, 0, -1),
    ("NEG r16",            "ENC_RM_EXT",   0xf7, 3, 16, 0, -1),
    ("NEG r32",            "ENC_RM_EXT",   0xf7, 3, 32, 0, -1),
    ("INC r8",             "ENC_RM_EXT",   0xfe, 0,  8, 0, -1),
    ("INC r16",            "ENC_SHORT_REG", 0x40, 0, 16, 0, -1),
    ("INC r32",            "ENC_SHORT_REG", 0x40, 0, 32, 0, -1),
    ("SETC r8",            "ENC_0F_RM_EXT", 0x92, 0,  8, 0, -1),
    ("BSWAP r32",          "ENC_0F_SHORT_REG", 0xc8, 0, 32, 0, -1),
]

# -- bit test and bit scan ------------------------------------------------
for mnem, op_rr, ext in (("BT", 0xa3, 4), ("BTS", 0xab, 5),
                         ("BTR", 0xb3, 6), ("BTC", 0xbb, 7)):
    for width in (16, 32):
        SPEC.append(("%s r%i, r%i" % (mnem, width, width),
                     "ENC_0F_RM_REG", op_rr, 0, width, 0, -1))
        SPEC.append(("%s r%i, imm8" % (mnem, width),
                     "ENC_0F_RM_IMM8", 0xba, ext, width, 0, -1))

for mnem, op in (("BSF", 0xbc), ("BSR", 0xbd)):
    for width in (16, 32):
        SPEC.append(("%s r%i, r%i" % (mnem, width, width),
                     "ENC_0F_REG_RM", op, 0, width, 0, -1))

# -- shifts and rotates ---------------------------------------------------
# Three count forms, seven operations, three widths. ModR/M[5:3] selects the
# operation; the opcode selects the count form and the width.
#
# The by-CL rows are not scored here. The dumps' 7.0 for the five shifts and
# rotates (and 8.0 for SHLD/SHRD, which is 7 + 1) is the count-of-zero case:
# disk 5 reads 1.00 at CL 1, 3, 7 and 31. RCL and RCR by CL are eight plus
# the count on the disks and the dump's 6.0 matches no measured count. Both
# are charged from the disks and scored by k5-silicon.
for mnem, ext in (("ROL", 0), ("ROR", 1), ("RCL", 2), ("RCR", 3),
                  ("SHL", 4), ("SHR", 5), ("SAR", 7)):
    for width in (8, 16, 32):
        byte = (width == 8)
        SPEC.append(("%s r%i, 1" % (mnem, width),
                     "ENC_RM_EXT", 0xd0 if byte else 0xd1, ext, width, 0, -1))
        SPEC.append(("%s r%i, imm8" % (mnem, width),
                     "ENC_RM_IMM8", 0xc0 if byte else 0xc1, ext, width, 0, -1))
        SPEC.append(("%s r%i, cl" % (mnem, width),
                     "ENC_RM_EXT", 0xd2 if byte else 0xd3, ext, width, 0, -1,
                     DISK if mnem in ("RCL", "RCR") else COUNT_ZERO))

for mnem, op_imm, op_cl in (("SHLD", 0xa4, 0xa5), ("SHRD", 0xac, 0xad)):
    for width in (16, 32):
        SPEC.append(("%s r%i, r%i, imm8" % (mnem, width, width),
                     "ENC_0F_REG_RM_IMM8", op_imm, 0, width, 0, -1))
        SPEC.append(("%s r%i, r%i, cl" % (mnem, width, width),
                     "ENC_0F_REG_RM", op_cl, 0, width, 0, -1, COUNT_ZERO))

# -- multiply -------------------------------------------------------------
# The dumps split the one-operand forms by which result register the chain
# runs through: "(eax)" is the implicit EAX->EAX chain with the multiplicand
# somewhere else, "(edx)" puts the multiplicand in EDX so the chain runs
# through the high half. The model gives an instruction one completion
# timestamp for every destination, so it cannot tell the two apart; both rows
# are here so that shows up rather than being asserted.
REG_EAX = 0
REG_EDX = 2
SPEC += [
    ("IMUL r16, r16",         "ENC_0F_REG_RM",    0xaf, 0, 16, 0, -1),
    ("IMUL r32, r32",         "ENC_0F_REG_RM",    0xaf, 0, 32, 0, -1),
    ("IMUL r16, r16, imm8",   "ENC_REG_RM_IMM8",  0x6b, 0, 16, 0, -1),
    ("IMUL r32, r32, imm8",   "ENC_REG_RM_IMM8",  0x6b, 0, 32, 0, -1),
    ("IMUL r16, r16, imm16",  "ENC_REG_RM_IMMZ",  0x69, 0, 16, 0, -1),
    ("IMUL r32, r32, imm32",  "ENC_REG_RM_IMMZ",  0x69, 0, 32, 0, -1),

    ("MUL r8   (al)",   "ENC_RM_EXT", 0xf6, 4,  8, 0, REG_EAX),
    ("MUL r8   (ah)",   "ENC_RM_EXT", 0xf6, 4,  8, 0, REG_EAX),
    ("MUL r16  (ax)",   "ENC_RM_EXT", 0xf7, 4, 16, 0, REG_EAX),
    ("MUL r16  (dx)",   "ENC_RM_EXT", 0xf7, 4, 16, 0, REG_EDX),
    ("MUL r32  (eax)",  "ENC_RM_EXT", 0xf7, 4, 32, 0, REG_EAX),
    ("MUL r32  (edx)",  "ENC_RM_EXT", 0xf7, 4, 32, 0, REG_EDX),
    ("IMUL r8  (al)",   "ENC_RM_EXT", 0xf6, 5,  8, 0, REG_EAX),
    ("IMUL r8  (ah)",   "ENC_RM_EXT", 0xf6, 5,  8, 0, REG_EAX),
    ("IMUL r16 (ax)",   "ENC_RM_EXT", 0xf7, 5, 16, 0, REG_EAX),
    ("IMUL r16 (dx)",   "ENC_RM_EXT", 0xf7, 5, 16, 0, REG_EDX),
    ("IMUL r32 (eax)",  "ENC_RM_EXT", 0xf7, 5, 32, 0, REG_EAX),
    ("IMUL r32 (edx)",  "ENC_RM_EXT", 0xf7, 5, 32, 0, REG_EDX),

    # DIV, one row per width. The dumps carry eleven operand classes per width
    # and every one of them measures the same figure on every part -- 13, 21
    # and 37, flat from 1/1 to a full-width dividend, with no spread beyond
    # the 0.08 and 0.17 this instrument reads everywhere. So there is no
    # operand-magnitude choice to make here and no reason to exclude the
    # family, which is what these rows were excluded for. The "(full)"
    # row is taken because it is the general case, not because it differs.
    ("DIV r8 16/ 8b (full)",   "ENC_RM_EXT", 0xf6, 6,  8, 0, -1),
    ("DIV r16 32/16b (full)",  "ENC_RM_EXT", 0xf7, 6, 16, 0, -1),
    ("DIV r32 64/32b (full)",  "ENC_RM_EXT", 0xf7, 6, 32, 0, -1),

    # -- no-operand forms --------------------------------------------------
    ("CBW",  "ENC_NONE", 0x98, 0, 16, 0, -1),
    ("CWDE", "ENC_NONE", 0x98, 0, 32, 0, -1),
    ("CWD",  "ENC_NONE", 0x99, 0, 16, 0, -1),
    ("CDQ",  "ENC_NONE", 0x99, 0, 32, 0, -1),
    ("CLC",  "ENC_NONE", 0xf8, 0, 32, 0, -1),
    ("STC",  "ENC_NONE", 0xf9, 0, 32, 0, -1),
    ("CMC",  "ENC_NONE", 0xf5, 0, 32, 0, -1),
    ("CLD",  "ENC_NONE", 0xfc, 0, 32, 0, -1),
    ("STD",  "ENC_NONE", 0xfd, 0, 32, 0, -1),
    ("AAA",  "ENC_NONE", 0x37, 0, 32, 0, -1),
    ("AAS",  "ENC_NONE", 0x3f, 0, 32, 0, -1),
    ("DAA",  "ENC_NONE", 0x27, 0, 32, 0, -1),
    ("DAS",  "ENC_NONE", 0x2f, 0, 32, 0, -1),
    # Two disks contradict the dump on these four -- LAHF and SAHF at 1.00
    # against 4.0, AAM and AAD at exactly twice the dump's figure with the
    # operand varied -- so they are charged from the disks and scored by
    # k5-silicon.
    ("LAHF", "ENC_NONE", 0x9f, 0, 32, 0, -1, DISK),
    ("SAHF", "ENC_NONE", 0x9e, 0, 32, 0, -1, DISK),
    ("AAM",  "ENC_NONE_IMM8", 0xd4, 0, 32, 0, -1, DISK),
    ("AAD",  "ENC_NONE_IMM8", 0xd5, 0, 32, 0, -1, DISK),

    # -- read-modify-write on registers ------------------------------------
    ("XADD r8, r8",       "ENC_0F_RM_REG", 0xc0, 0,  8, 0, -1),
    ("XADD r16, r16",     "ENC_0F_RM_REG", 0xc1, 0, 16, 0, -1),
    ("XADD r32, r32",     "ENC_0F_RM_REG", 0xc1, 0, 32, 0, -1),
    ("CMPXCHG r8, r8",    "ENC_0F_RM_REG", 0xb0, 0,  8, 0, -1),
    ("CMPXCHG r16, r16",  "ENC_0F_RM_REG", 0xb1, 0, 16, 0, -1),
    ("CMPXCHG r32, r32",  "ENC_0F_RM_REG", 0xb1, 0, 32, 0, -1),
    ("CPUID (EAX = 0)",   "ENC_0F_NONE",   0xa2, 0, 32, 0, -1),
]

# -- decode bandwidth -----------------------------------------------------
# A one-byte NOP behind a growing run of operand-size prefixes. Nothing here
# is an operation; the figure is the decoder's, and it is the only thing in
# the table that reaches the byte-queue model.
SPEC.append(("NOP", "ENC_NONE", 0x90, 0, 32, 0, -1))
SPEC.append(("0x66 NOP", "ENC_NONE", 0x90, 0, 32, 1, -1))
for n in (2, 3, 4, 5, 7, 8):
    SPEC.append(("%2ix 0x66 NOP" % n, "ENC_NONE", 0x90, 0, 32, n, -1))

# -- x87 ------------------------------------------------------------------
# Register forms only, for the same reason the integer table carries register
# forms only. All fifteen of the corpus's x87 rows that the five parts agree
# on are here; the other thirty-six disagree, and that disagreement splits
# along the generation line rather than being noise, so it is the generation
# split's business and not this table's.
#
# The escape byte goes in the opcode column and the ModR/M byte in ext,
# because that is how the model is driven: 86Box routes D8..DF through the
# prefix entry point (codegen.c, the x87 arms of the prefix switch set
# pc_off = -1), so what reaches codegen_timing_*_opcode as its "opcode" is the
# ModR/M byte, with fetchdat starting at that byte rather than one past it.
#
# ENC_X87_STI adds the stack index to ext; ENC_X87_NONE does not, because the
# whole ModR/M byte is fixed by the opcode map.
#
# On the operand order of the DC escape: DC F0+i is FDIVR ST(i), ST and
# DC F8+i is FDIV ST(i), ST -- the DC forms reverse against the D8 forms.
# 86Box's own opcode_deps_dc_mod3 labels its last two slots opFDIVRr and
# opFDIVr in that order, which agrees.
SPEC += [
    ("FNOP",                      "ENC_X87_NONE", 0xd9, 0xd0, 32, 0, -1),
    ("FXCH st(i)",                "ENC_X87_STI",  0xd9, 0xc8, 32, 0, -1),
    ("FCHS",                      "ENC_X87_NONE", 0xd9, 0xe0, 32, 0, -1),
    ("FABS",                      "ENC_X87_NONE", 0xd9, 0xe1, 32, 0, -1),
    ("FTST",                      "ENC_X87_NONE", 0xd9, 0xe4, 32, 0, -1),
    ("FXAM",                      "ENC_X87_NONE", 0xd9, 0xe5, 32, 0, -1),
    ("FDECSTP",                   "ENC_X87_NONE", 0xd9, 0xf6, 32, 0, -1),
    ("FINCSTP",                   "ENC_X87_NONE", 0xd9, 0xf7, 32, 0, -1),
    ("FCOM st(i)",                "ENC_X87_STI",  0xd8, 0xd0, 32, 0, -1),
    ("FADD st(i), st",            "ENC_X87_STI",  0xdc, 0xc0, 32, 0, -1),
    ("FADD st(i), st (st = 0.0)", "ENC_X87_STI",  0xdc, 0xc0, 32, 0, -1, EARLY_OUT),
    ("FMUL st(i), st (st = 0.0)", "ENC_X87_STI",  0xdc, 0xc8, 32, 0, -1, EARLY_OUT),
    ("FDIV80 (0.0l/x)",           "ENC_X87_STI",  0xdc, 0xf8, 32, 0, -1, EARLY_OUT),
    ("FSQRT80 (0.0l)",            "ENC_X87_NONE", 0xd9, 0xfa, 32, 0, -1, EARLY_OUT),
    ("FSIN80 (0.0)",              "ENC_X87_NONE", 0xd9, 0xfe, 32, 0, -1, EARLY_OUT),
]

# The forms the two K5 generations do NOT agree on, which the table above is
# eligible to carry none of -- its whole rule is that all five parts said the
# same thing. That rule is what let a two-times error in FMUL sit in the model
# while this harness reported 171 of 171: the only FMUL row it carries is an
# operand-value row scored neither way, so the one instrument spanning both
# generations was structurally blind to exactly the forms the generation split is about.
#
# These rows are scored twice, once per generation, against that generation's
# own column. A column the parts of one generation do not agree on among
# themselves is emitted as NO_MEASUREMENT and not compared -- the same rule the
# main table uses, applied inside each group instead of across all five.
#
# Only forms this harness can already encode are here. PUSHF + POPF is the
# third split form the model now expresses and it is absent for the reason
# every stack row is absent (see the header text): it is a memory operation
# wearing a register operand, and the dumps measure the pair rather than
# either half.
#
# IDIV splits the other way round from everything else here: the LATER part is
# the SLOWER one, 19/27/43 against the SSA/5's 17/25/41, at every width. DIV
# does not split at all and is in SPEC above.
SPLIT_SPEC = [
    ("FMUL st(i), st",            "ENC_X87_STI",  0xdc, 0xc8, 32, 0, -1),
    ("FSQRT80 st",                "ENC_X87_NONE", 0xd9, 0xfa, 32, 0, -1),
    ("IDIV r8 14/ 7b (full)",     "ENC_RM_EXT",   0xf6, 7,  8, 0, -1),
    ("IDIV r16 30/15b (full)",    "ENC_RM_EXT",   0xf7, 7, 16, 0, -1),
    ("IDIV r32 62/31b (full)",    "ENC_RM_EXT",   0xf7, 7, 32, 0, -1),
]

MODEL_0_PARTS = ["0000500", "0000501"]
MODEL_12_PARTS = ["0000511", "0000514", "0000524"]

HEADER = """/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Timing model '%(model)s' -- measured silicon, one row per form.
 *
 *          Measured on InstLatx64 part(s) %(parts)s.
 *
 *          GENERATED by src/cpu/tests/k5/gen_throughput_table.py from the
 *          TSV of those dumps in src/cpu/tests/k5/extracted. Do not edit;
 *          change the generator and re-run it.
 *
 *          Every part that measured a row agrees with the others about it;
 *          a row the parts disagree about is not here. A figure two parts
 *          independently produced is the strongest evidence this corpus
 *          holds. Where only one part measured a form the row carries an
 *          uncorroborated mark, and the test counts those apart rather than
 *          reading one reading as agreement.
 *
 *          What is deliberately absent, so that a gap is not read as an
 *          oversight:
 *
 *            memory operands   they fold the load unit's timing and an
 *                              addressing mode into the same figure, which
 *                              makes a disagreement unattributable. The
 *                              vendors' own tables split by addressing mode
 *                              for the same reason.
 *            stack operations  PUSH, POP, PUSHA and POPA are memory
 *                              operations wearing a register operand.
 *            (DIV and IDIV     were excluded here for eleven rows per width
 *                              that no operand-less model could choose
 *                              between. All eleven measure the SAME figure,
 *                              on every part, so there was nothing to choose:
 *                              they are scored now.)
 *            r1, r2 forms      the dumps carry both "OP r32, r32" and
 *                              "OP r1_32, r2_32" and measure them
 *                              differently for XCHG. What their harness
 *                              varies between the two is not documented, so
 *                              mapping both onto one encoding here would
 *                              make the pair unfalsifiable.
 *            LEA r16           ambiguous between an operand-size and an
 *                              address-size prefix, which are different
 *                              instructions.
 *            x87 memory forms  the same reason as every other memory operand,
 *                              and worse: an x87 load is two ld ROPs and a
 *                              format conversion.
 *            disagreed rows    forms the parts of this family do not agree
 *                              on. For the K5 that is 36 x87 rows, and the
 *                              disagreement is not noise -- it splits along
 *                              the generation line, model 0 against models 1
 *                              and 2, 33 on latency and 3 on throughput
 *                              only. Two of them, the ones this harness can
 *                              already encode, are in split_forms[] at the
 *                              foot of the K5's file and are scored once per
 *                              generation. Only the K5's model carries
 *                              a template per generation, so no other
 *                              family's header has that table.
 *
 *          What an independent run means on an eight-slot stack, since it is
 *          not the shape the integer forms use:
 *
 *            A form with an explicit ST(i) operand whose implicit ST(0)
 *            operand is only read -- the FADD, FMUL, FDIV and FCOM register
 *            forms of the DC and D8 escapes -- gets its independent run by
 *            rotating i across ST(1)..ST(7). Seven disjoint destinations, one
 *            shared source that nothing writes, which is exactly the shape of
 *            the integer forms' disjoint register pairs.
 *
 *            Every other x87 form here writes ST(0), or the whole stack, or
 *            nothing at all: FXCH exchanges with ST(0) by definition, FCHS
 *            FABS FSQRT and FSIN operate on ST(0) implicitly, FDECSTP and
 *            FINCSTP rotate the stack, and FNOP FTST and FXAM have no
 *            destination. No choice of operand makes two copies of any of
 *            them independent. Their run is N copies back to back, which is
 *            what the InstLatx64 harness itself has to measure for them, and
 *            it is the same shape this table's ENC_NONE integer forms (CLC,
 *            CBW, AAM) already use. It is not dressed up as an independent
 *            run: for those forms the chained and independent streams are the
 *            same bytes, and any difference between the two figures is the
 *            machine's, not a dependency's.
 *
 *          The model carries no FPU stack values, only a per-slot result
 *          timestamp and whether that result came out of the FPU, so there is
 *          no architectural state to seed. The first copies of a run seed the
 *          timestamps themselves; over 64 copies the edge effect is under
 *          a sixtieth of a cycle.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */

#ifndef %(guard)s
#define %(guard)s

/* The model this table was generated for and the parts its figures were
   measured on, so a run says on its own face what it is claiming. */
#define THROUGHPUT_MODEL        "%(model)s"
#define THROUGHPUT_CORPUS_PARTS "%(parts)s"

/* The dumps report "[no true dep.]" instead of a latency for a form whose
   result is only in the flags, because their chain is built through a
   register and there is none to chain. Those rows carry a throughput and
   nothing else, and the latency comparison is skipped rather than invented. */
#define NO_MEASUREMENT (-1.0)

/* Reasons a dump row's figure is not the one to hold the model to. Such rows
   print what the dump measured and are scored neither way, as the
   undocumented ones are.

   EARLY_OUT   the figure is a shortcut the hardware takes because of the
               operand values the dump row names -- a square root of zero, a
               divide with a zero numerator, a multiply by zero. The model
               carries no operand values and so cannot reach such a path;
               comparing against one would score the model on a question it
               was never asked.
   COUNT_ZERO  the figure is the count-of-zero case of a shift or rotate by
               CL; the part reads the printed cycle at every non-zero count.
               The model cannot see the count
               and charges the common case, which k5-silicon scores.
   DISK        two of the K5 disks measure a different figure at
               the same encoding, with the operand varied where it could
               matter. The K5 model is charged from the disks, and
               k5-silicon scores it against them. This reason is about the K5
               corpus and nothing else: it appears in no other model's header,
               and those rows are scored normally everywhere else.

   The first two are properties of what the harness fed the instruction, so
   they hold on every part it ran on. The third is a property of one family's
   evidence. A row is only withheld for a reason that applies to the model
   being measured. */
#define EARLY_OUT  1
#define COUNT_ZERO 2
#define DISK       3

/* How many rows of the corpus this table is eligible to carry at all: every
   row whose throughput every part that measured it agrees on, and whose
   latency they either agree on or never measured. Counted from the TSV at
   generation time, because it is the denominator the test's own coverage
   line quotes and a stale one overstates coverage. */
#define CORPUS_ELIGIBLE_FORMS %(eligible)i

static const throughput_form_t forms[] = {
"""

FOOTER = """};

"""

SPLIT_HEADER = """
/* The generation-split forms. Every figure above is one all five parts agree
   on; every figure here is one they do not, and the disagreement is not noise
   -- the two model 0 SSA/5 parts say one thing and the three model 1/2 5k86
   parts say another. The model expresses that split, so each row below
   is run twice, once per generation, against that generation's own column.

   A column of NO_MEASUREMENT is one the parts of that generation do not agree
   on among themselves, and it is not compared. FSQRT's throughput is such a
   column on both sides.

   GENERATED like the table above. */
static const throughput_form_t split_forms[] = {
"""

SPLIT_MIDDLE = """};

/* The models 1, 2 and 3 figures for the rows above, which carry the model 0
   ones. Parallel to split_forms[] by index. */
static const struct {
    double latency;
    double throughput;
} split_forms_gen12[] = {
"""

SPLIT_FOOTER = """};

"""

FOOTER_GUARD = """#endif /* %(guard)s */
"""


def format_rows(rows_out):
    """One throughput_form_t initializer per row, columns aligned."""
    ncols = len(rows_out[0])
    widths = [max(len(r[c]) for r in rows_out) for c in range(ncols)]
    lines = []
    for r in rows_out:
        cells = ['"%s",' % r[0]]
        cells[0] = cells[0].ljust(widths[0] + 3)
        for c in range(1, ncols):
            cell = r[c] + ("," if c < ncols - 1 else "")
            pad = widths[c] + (1 if c < ncols - 1 else 0)
            cells.append(cell.ljust(pad) if c == 3 else cell.rjust(pad))
        lines.append("    { %s },\n" % " ".join(cells))
    return lines


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    here = os.path.dirname(os.path.abspath(__file__))
    ap.add_argument("tsv", nargs="?", default=os.path.join(here, "extracted", "instlatx64-x86.tsv"),
                    help="the InstLatx64 TSV (default: extracted/instlatx64-x86.tsv)")
    ap.add_argument("out", nargs="?", default=os.path.join(here, "..", "k5_throughput_forms.h"),
                    help="forms header to write (default: ../k5_throughput_forms.h)")
    ap.add_argument("--model", default="k5",
                    help="the timing model these figures are for (default: k5)")
    ap.add_argument("--parts", default=",".join(K5_PARTS),
                    help="comma-separated CPUID signatures the TSV holds")
    args = ap.parse_args()

    tsvpath, outpath = args.tsv, args.out
    model = args.model
    PARTS = [p.strip() for p in args.parts.split(",") if p.strip()]
    if not PARTS:
        raise SystemExit("--parts named no signatures")

    # Two things belong to the K5 alone: the generation split, because it is
    # the only model in the tree carrying a template per generation, and the
    # DISK provenance, because it names a contradiction between the K5
    # disks and the K5 dump.
    is_k5 = (model == "k5")

    guard = "%s_THROUGHPUT_FORMS_H" % model.upper().replace("-", "_")
    subst = {"guard": guard, "model": model, "parts": ", ".join(PARTS)}

    corpus = {}
    with open(tsvpath, encoding="ascii") as handle:
        for row in csv.DictReader(handle, delimiter="\t"):
            corpus.setdefault(row["form"], []).append(row)

    seen = set()
    rows_out = []
    bad = 0

    for entry in SPEC:
        if len(entry) == 7:
            form, enc, opcode, ext, width, nr66, chain = entry
            early = 0
        elif len(entry) == 8:
            form, enc, opcode, ext, width, nr66, chain, early = entry
            # DISK names a contradiction between the K5 disks and the
            # K5 dump. It says nothing about another part, so it does not
            # travel: on any other model the row is scored against its own
            # part like any other.
            if early == DISK and not is_k5:
                early = 0
        else:
            sys.stderr.write("spec entry %r has %i fields, not 7 or 8\n"
                             % (entry, len(entry)))
            bad += 1
            continue

        key = (form, enc, opcode, ext, width, nr66, chain)
        if key in seen:
            sys.stderr.write("duplicate spec entry %r\n" % (key,))
            bad += 1
            continue
        seen.add(key)

        rows = corpus.get(form)
        if not rows:
            sys.stderr.write("form %r is not in the corpus\n" % form)
            bad += 1
            continue
        if len(rows) > 1:
            sys.stderr.write("form %r appears %i times in the corpus\n"
                             % (form, len(rows)))
            bad += 1
            continue

        row = rows[0]
        figures = []
        single = 0
        for agree_key, part_key in (("lat_agree", "_lat"), ("thr_agree", "_thr")):
            if row[agree_key] == "none":
                figures.append(None)
                continue
            if row[agree_key] not in ("yes", "single"):
                sys.stderr.write("form %r %s is %r across the parts, not unanimous\n"
                                 % (form, part_key, row[agree_key]))
                bad += 1
                figures.append(None)
                continue
            # "single" is one part's reading with nothing to corroborate it.
            # Admitted, and marked, so the header carries the difference.
            if row[agree_key] == "single":
                single = 1
            measured = {float(row[p + part_key]) for p in PARTS if row[p + part_key]}
            figures.append(measured.pop())

        lat, thr = figures
        if thr is None:
            sys.stderr.write("form %r has no throughput figure\n" % form)
            bad += 1
            continue

        lat_text = "NO_MEASUREMENT" if lat is None else "%g" % lat
        rows_out.append((form, lat_text, "%g" % thr, enc,
                         "0x%02x" % opcode, "0x%02x" % ext, str(width),
                         str(nr66), str(chain), str(early), str(single)))

    if bad:
        sys.stderr.write("\n%i spec entry/entries did not resolve; not writing %s\n"
                         % (bad, outpath))
        return 1

    # The uncorroborated column is written only where the corpus has one, so a
    # family whose parts all corroborate each other carries no field that is
    # zero on every row.
    uncorroborated = sum(int(r[10]) for r in rows_out)
    if not uncorroborated:
        rows_out = [r[:10] for r in rows_out]

    lines = format_rows(rows_out)

    eligible = sum(1 for rows in corpus.values() for row in rows
                   if row["thr_agree"] in ("yes", "single")
                   and row["lat_agree"] in ("yes", "single", "none"))

    split_m0 = []
    split_m12 = []
    for form, enc, opcode, ext, width, nr66, chain in (SPLIT_SPEC if is_k5 else []):
        rows = corpus.get(form)
        if not rows or len(rows) != 1:
            sys.stderr.write("split form %r is not in the corpus exactly once\n"
                             % form)
            bad += 1
            continue
        row = rows[0]
        if row["lat_agree"] == "yes" and row["thr_agree"] == "yes":
            sys.stderr.write("split form %r does not split; it belongs in "
                             "SPEC\n" % form)
            bad += 1
            continue
        figures = {}
        for group, parts in (("m0", MODEL_0_PARTS), ("m12", MODEL_12_PARTS)):
            for column in ("lat", "thr"):
                measured = {row[p + "_" + column] for p in parts
                            if row[p + "_" + column]}
                # Unanimous inside this generation or nothing. A figure the
                # parts of one generation disagree about says nothing about
                # that generation, whatever the other one measured.
                figures[(group, column)] = ("NO_MEASUREMENT"
                                            if len(measured) != 1
                                            else "%g" % float(measured.pop()))
        split_m0.append((form, figures[("m0", "lat")], figures[("m0", "thr")],
                         enc, "0x%02x" % opcode, "0x%02x" % ext, str(width),
                         str(nr66), str(chain), "0"))
        split_m12.append((figures[("m12", "lat")], figures[("m12", "thr")]))

    if bad:
        sys.stderr.write("\n%i spec entry/entries did not resolve; not writing %s\n"
                         % (bad, outpath))
        return 1

    subst["eligible"] = eligible

    with open(outpath, "w", encoding="ascii", newline="\n") as handle:
        handle.write(HEADER % subst)
        handle.writelines(lines)
        handle.write(FOOTER)
        if is_k5:
            handle.write(SPLIT_HEADER)
            handle.writelines(format_rows(split_m0))
            handle.write(SPLIT_MIDDLE)
            for lat, thr in split_m12:
                handle.write("    { %s, %s },\n" % (lat, thr))
            handle.write(SPLIT_FOOTER)
        handle.write(FOOTER_GUARD % subst)

    print("wrote %s, %i forms and %i generation-split forms"
          % (outpath, len(rows_out), len(split_m0)))
    if uncorroborated:
        print("%i of the %i forms rest on one part alone and are marked "
              "uncorroborated" % (uncorroborated, len(rows_out)))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
