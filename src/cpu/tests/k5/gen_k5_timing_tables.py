#!/usr/bin/env python3
"""Generate the 86Box AMD-K5 timing tables from the extracted SDG tables.

Input:  extracted/table-2-1-integer.tsv, extracted/table-2-3-fp.tsv
        (AMD pub 20007D/0, Sep 1996, tables 2-1 and 2-3)
Output: codegen_timing_k5_ins.h     -- one template per distinct ROP
                                       decomposition
        codegen_timing_k5_tables.h  -- the opcode tables 86Box indexes

Every number in the output comes from a row of the source tables. The only
hand-written data in this script are:

  - UNIT_MAP, which maps the SDG's ROP-type spellings onto the enum in
    codegen_timing_k5_defs.h. fchs and fcmpst appear once each in table 2-3
    as the unit of FCHS and FCOM ST(i); the SDG's own list of ROP types
    (p.44) has only fadd, fmul, fpmv and fpfill, so both are the move and
    compare pipe named after the operation rather than the pipe.

  - D9_MOD3_INDEX, which resolves the register forms of the D9 escape whose
    opcode format in table 2-3 leaves ModR/M[2:0] as "xxx" even though the
    byte is fixed (FCHS is D9 E0, FABS is D9 E1, and so on). The ModR/M
    values are from the x86 opcode map, not from a timing source.

  - OPCODE_FORMAT_FIXES, for a printed opcode-format cell that does not
    encode the instruction its own row names. Same provenance as the entry
    above: the x86 opcode map, not a timing source. Every row of both tables
    was checked against a disassembler; only a cell that changes where a
    row lands is corrected here.

  - OCCUPANCY_DEPARTURES, the one thing here that contradicts the source
    tables rather than transcribing them. Every value is a measurement from
    the InstLatx64 dumps, quoted on the entry. Chapter 2 has no
    throughput column at all, so an
    occupancy is not an overwrite of a printed figure; it is a figure the
    tables cannot express and silicon supplies.

  - RESULT_DEPARTURES and UNIT_DEPARTURES, the two places a printed column
    IS overwritten: a result column the part contradicts (PUSH reg), and an
    "either ALU" unit the part binds to one ALU (FNOP, FDECSTP). Each is
    measured on several groups, keyed by the row's own opcode-format string
    (the unit one by mnemonic as well, since FXTRACT shares FDECSTP's), and
    the measured groups are quoted on the entry.

  - MEASURED_ROWS, for an instruction chapter 2 does not contain at all.
    Same provenance rule: measured, dump line quoted on the entry. Every
    mnemonic there carries a "[silicon]"
    suffix, so the template it generates is named for it and every table
    entry pointing at one says in its own comment that it did not come from
    AMD's tables.

  - GENERATION_SPLITS, for the eight rows where the two K5 generations do not
    measure the same and the model expresses the difference. Everything else
    this script emits serves both; a form here emits the model 0 template and
    the models 1/2/3 template beside it, and the generated header points the
    first at the second.

Usage: gen_k5_timing_tables.py [<extracted-dir> <86box-src-cpu-dir>]

With no arguments it reads extracted/ beside this script and writes the two
headers into src/cpu, two directories up.
"""

import itertools
import os
import re
import sys

UNIT_MAP = {
    "ld": "ROP_LD",
    "st": "ROP_ST",
    "alu": "ROP_ALU",
    "alu0": "ROP_ALU0",
    "alu1": "ROP_ALU1",
    "brn": "ROP_BRN",
    "fpfill": "ROP_FPFILL",
    "fadd": "ROP_FADD",
    "fmul": "ROP_FMUL",
    "fmv": "ROP_FMV",
    "fpmv": "ROP_FMV",
    "fchs": "ROP_FMV",
    "fcmpst": "ROP_FMV",
    "nop": "ROP_NONE",
}

# Register forms of the D9 escape whose ModR/M byte the SDG's opcode format
# does not pin down. Values are the low six bits of the ModR/M byte, which is
# how 86Box indexes opcode_timings_k5_d9_mod3[64].
D9_MOD3_INDEX = {
    "FNOP": [0x10],
    "FCHS": [0x20],
    "FABS": [0x21],
    "FTST": [0x24],
    "FXAM": [0x25],
    "FXTRACT": [0x34],
    "FDECSTP": [0x36],
    "FRNDINT": [0x3C],
    "FSCALE": [0x3D],
}

# Opcode-format cells that do not encode the instruction the row names, keyed
# by (mnemonic, the format as printed) so that an edit to the extracted table
# retires the correction instead of silently redirecting it.
#
# FADD ST(i), ST is DC C0+i. Table 2-3 prints 11011000 -- D8 -- which is the
# format of the row above it, FADD ST, ST(i). Both rows therefore land in the
# D8 register slot and DC's is left empty, so the instruction is charged the
# undocumented-form placeholder. Every sibling in the same table is printed correctly
# (FSUB ST(i), ST is 11011100, FMUL ST(i), ST is 11011100), which is what
# makes this a typo rather than a convention.
#
# A disassembler check of every row flags ten further cells whose printed
# text disagrees with the encoding. None of them is here, because none of
# them moves a row: four swap the FSUB/FSUBR and FSUBP/FSUBRP labels on DC
# and DE (the reg field for those two escapes is the reverse of D8's, and
# all four rows carry the same decomposition), one duplicates FMULP under
# two names in one slot, and five are operand wording -- "SHL reg, mem" for
# the C1 immediate form and similar. Correcting all ten changes nothing but
# comment text in the two generated headers.
OPCODE_FORMAT_FIXES = {
    ("FADD ST(i), ST", "0_0x_11011000_000_xxx"): "0_0x_11011100_000_xxx",
}

# Cycles a ROP holds its execution unit, where the SDG's tables give a figure
# silicon contradicts. Keyed by the opcode-bits field of the row's own format,
# so this names an encoding rather than a mnemonic and cannot drift onto a
# neighbouring row; the value is applied to the row's first alu1 ROP.
#
# EMPTY since the fifth disk. The one entry it held was
# the shift and rotate group taking its count from CL, at seven cycles: the
# dumps measure SEVEN for every one of them, unanimously across all five
# InstLatx64 parts and all three widths, where table 2-1 gives one fastpath
# alu1 ROP at 1/1. Verbatim from InstLatx64's 0000511 dump, the PR133:
#
#     219 X86   :SHL r32, 1                  L:   9.98ns=  1.0c  T:   9.98ns=  1.00c
#     223 X86   :SHL r32, imm8               L:   9.98ns=  1.0c  T:   9.98ns=  1.00c
#     227 X86   :SHL r32, cl                 L:  69.85ns=  7.0c  T:  69.85ns=  7.00c
#     254 X86   :SHLD r32, r32, imm8         L:  19.96ns=  2.0c  T:  19.96ns=  2.00c
#     257 X86   :SHLD r32, r32, cl           L:  79.83ns=  8.0c  T:  79.83ns=  8.00c
#
# That seven is the count-of-ZERO case and nothing else. Disk 5 sweeps the
# count (silicon/K5GAP.TXT section 7, four copies, chained and independent):
#
#     SHL r32,CL chain           0   4        267      2059     7.00
#     SHL r32,CL chain           1   4         75       331     1.00
#     SHL r32,CL chain           3   4         75       331     1.00
#     SHL r32,CL chain           7   4         75       331     1.00
#     SHL r32,CL chain          31   4         75       331     1.00
#     SHL r32,CL indep           0   4        267      2059     7.00
#     SHL r32,CL indep          31   4         75       331     1.00
#
# At every count a program executes the part reads what table 2-1 prints, so
# the printed row stands and the departure is gone. The count is a register
# value at run time and this model is built at compile time, so the CL = 0
# cost is unreachable from it and is recorded rather than charged. SHR, SAR,
# ROL and ROR were not swept; the dumps give all five the same figure at the
# same encoding class (D2/D3), so the zero-count path is shared and the
# non-zero one is inferred shared. SHLD and SHRD by CL, whose 8.0 fell out of
# 7 + 1, return to their two printed alu1 ROPs the same way.

# Cycles an x87 store to memory holds the move pipe, where the SDG's table
# gives a decomposition silicon contradicts on throughput. Keyed by (opcode
# bits, reg field) of a MEMORY form, so it names an encoding, and applied to
# that row's last FP ROP -- the one that converts the internal format to the
# memory one.
#
# Table 2-3 has no throughput column, so as with OCCUPANCY_DEPARTURES this is
# a figure the table cannot express rather than an overwrite of a printed one.
#
# The figures are the CACHED ones, and the sixth disk is what says which those
# are. Disk 4 read the 64-bit store at 22.50 whatever fed it and
# disk 5 read the same template at 6.00; the sixth disk measured the same
# stores in one boot, in an order that was meant to test the control word,
# and every row is explained by one thing instead: whether the store's
# 32-byte target line was in the data cache. A write that misses is a single
# external write leaving the line invalid (TRM table 2-2, no write-allocate)
# through a 4-byte-wide store buffer at retirement, so the uncached ladder --
# 12.00 for a 4-byte store, 22.50 for 8, 42.00 for 10 -- is the number of bus
# writes, not a format conversion. The emulator has no
# data cache and every store it charges is a hit, so the cached figures are
# the ones a table can hold. From silicon/K5CW.TXT section C and K5GAP.TXT
# section 3, all six disks' arithmetic:
#
#     FST real_64                1   4        200      1224     4.00   K5CW
#     FLD st0 + FSTP m64         1   1        106       362     4.00   K5CW
#     ld/st only (64)            1   1        122       506     6.00   K5CW
#     FLD + FISTP int_64         1   1        123       507     6.00   K5CW
#     ld/st only (32)           64   1        114       370     4.00   K5FP (its target line read in-row)
#
# FST real_64's own figure is on its MEASURED_ROWS entry. The popping 64-bit
# store is 3 beside the load's 2 (the pair reads 6.00 and the register copy
# beside it 4.00, with the load's result a cycle later than printed, below);
# the non-popping one is 4 on four independent copies. The seventh disk
# (silicon/K5FIN.TXT section A) measured the 80-bit store and the
# 32-bit integer store into a cached line, the same in both line states:
#
#     FLD + FSTP real_80         1   1        141       653     8.00   K5FIN
#     FLD m64 + FSTP m80         1   1        156       796    10.00   K5FIN
#     FLD + FISTP int_32         1   1        117       437     5.00   K5FIN
#
# FSTP real_80 is 8 on the load row (the copy row reads one under it: the
# part's load-to-store gap is two where the model's is one, recorded); FISTP int_32 is 3 behind the load's 2. The 32-bit non-popping
# store, the non-popping integer stores and FISTP int_16 still have no
# cached measurement and take their nearest measured neighbour as a
# modelled inference: the uncached ladder scaled with the bytes written and
# the cached figure does not. Every uncached row is printed by the
# k5-silicon test as CACHE and not scored.
FP_STORE_OCCUPANCY = {
    ("11011001", "010"): 3,   # D9 /2  FST real_32
    ("11011001", "011"): 3,   # D9 /3  FSTP real_32
    ("11011101", "011"): 3,   # DD /3  FSTP real_64
    ("11011011", "111"): 8,   # DB /7  FSTP real_80
    ("11011011", "010"): 4,   # DB /2  FIST int_32
    ("11011011", "011"): 3,   # DB /3  FISTP int_32
    ("11011111", "010"): 4,   # DF /2  FIST int_16
    ("11011111", "011"): 3,   # DF /3  FISTP int_16
    ("11011111", "111"): 4,   # DF /7  FISTP int_64
}

# Cycles an x87 LOAD's conversion holds the move pipe, applied the same way
# (the last FP ROP of the memory form). Disk 5 section 2: every
# 64- and 80-bit load-and-pop costs 4 and 6 for a single pair whatever
# consumes the value, and the multi-copy rows cost 3 and 5 for each pair
# behind the first -- a conversion that is not pipelined, with a result one
# column later than table 2-3 prints (RESULT_DEPARTURES). The 32-bit load
# lands on its printed row. Real_80 at 4 lands the two multi-copy rows and
# misses the five single-pair rows by one; at 5 the five land and the two
# multi-copy rows read 1.50 and 1.25 over -- recorded, not fitted.
FP_LOAD_OCCUPANCY = {
    ("11011101", "000"): 2,   # DD /0  FLD real_64
    ("11011011", "101"): 5,   # DB /5  FLD real_80
}

OCCUPANCY_DEPARTURES = {}

# Templates whose microcode synchronises with the FPU before it runs: the
# whole sequence starts once the FPU's last writer has completed. FNSTSW,
# both forms -- measured on disk 5 section 4 behind every kind of writer and
# with none -- and FINCSTP, which waits on the FPU in the
# same way and holds it while it runs (FPU_HOLD below): a repeating FINCSTP +
# FCOM ST(1) costs 15.00 on both disks, which is the thirteen plus the
# compare, and neither half of the wait alone produces it. The flag is part of
# the template key, so a row that happens to share a decomposition does not
# inherit the wait.
FPU_SYNC = {"FNSTSW AX [silicon]", "FNSTSW m16 [silicon]", "FINCSTP [silicon]"}

# Templates whose last dispatch clock is open to the fastpath instructions
# that follow: the sequence's own last-clock ROP comes from the MROM
# sequencer, so all four converters are free and only the stations it holds
# (TRM 2.2.3) limit what joins. Disk 7 section B: one fastpath instruction
# behind FNSTSW AX or FNSTCW m16 is free, dependent or not, two ALU ones
# cost a clock, and a second microcoded instruction never joins. Not a
# general property of microcode exit: disk 1's PUSHA + POPA is
# the sum of its parts with no clock between them. Part of the template key,
# like FPU_SYNC.
EXIT_SLOT = {"FNSTSW AX [silicon]", "FNSTSW m16 [silicon]", "FNSTCW [silicon]"}

# Templates whose occupancy holds the FPU as well as the unit its ROP names.
# FINCSTP only: its thirteen cycles are ALU 0's -- AAA adds one and DAA three,
# and the shifts, the bit test, the ADD and two NOPs all hide -- but an
# FPU instruction behind it does not hide. Disk 5 reads FINCSTP + FCOM st1 at
# 15.00 and disk 7 at 15.37, and disk 7 reads FINCSTP + FLD1 + FSTP st0 at
# 18.00 where that pair alone costs 4.00. FXCH ST(i) is the control and stays
# at 13.00: table 2-3 decomposes it as brn:1:1, so it never reaches the FPU.
# Part of the template key, like FPU_SYNC and EXIT_SLOT.
FPU_HOLD = {"FINCSTP [silicon]"}

# The ONE place this model contradicts a result column AMD printed, and the
# only one -- everything else that departs from chapter 2 is an occupancy or a
# throughput, which the tables have no column for and so are not overwriting.
# A result column IS printed, so a departure here has to be measured, isolated,
# and small. Keyed by the extracted table's own opcode-format string, so it
# names one row rather than a byte that several rows share, and every key has
# to match a row or the run fails.
#
# PUSH reg. Table 2-1 gives it `st:1:1, alu:1:1:2` -- the stack-pointer update
# available in cycle 2, one cycle of latency. Three groups on the part say two,
# and they are not the same group twice: from silicon/K5TIME.TXT section 5,
#
#     LEAVE (+2 setup)           0   1         72       328     4.00
#       setup only               0   1         60       252     3.00
#     PUSH r16 + POP r16         0   1         62       254     3.00
#
# `setup only` is `push bp` then `mov bp, sp`. It contains a STORE AND NO LOAD,
# it is a chain through SP and nothing else, and the model reads 2.00 where the
# part reads 3.00. `push ax` / `pop ax` is a different second instruction and
# is short by the same one cycle. With SP available in cycle 3 instead of 2
# both land, and so do the three groups that inherit PUSH reg's row -- PUSHF,
# PUSH Sreg, and the LEAVE group whose push half is the same instruction.
#
# What that measurement kills is the standing hypothesis. Store-to-load forwarding
# was the standing explanation for these rows, and `setup only` has no load in
# it at all, so no forwarding of any kind can be what it is short by.
#
# It is PUSH REG specifically, not the stack pointer generally. Table 2-1
# prints PUSH mem as `ld:1:1, st:1:1:2, alu:1:1` and PUSH imm as
# `alu:1:1, st:1:1:2, alu:1:1` -- SP in cycle 1 on both, one cycle EARLIER
# than PUSH reg -- and `PUSH mem + ADD SP` measures 2.00 against the model's
# 2.00. Moving the whole stack pointer would break that row. So the three
# printed rows disagree with each other about which of their ROPs carries the
# extra cycle, and the part is only measured to disagree with one of them.
#
# Keyed by mnemonic AND format, like UNIT_DEPARTURES and for the same reason:
# FSCALE shares FRNDINT's printed format cell, so a key on the format alone
# would move both rows.
RESULT_DEPARTURES = {
    # PUSH reg, both encodings: the alu ROP's result column, 2 -> 3.
    ("PUSH reg", "0_xx_01010xxx_xxx_xxx"):     {1: 3},
    ("PUSH reg", "0_0x_11111111_110_xxx"):     {1: 3},
    # FLD real_64 and FLD real_80: the move pipe's result column, 6 -> 7 and
    # 8 -> 9. Disk 5 section 2 reads every 64- and 80-bit load-and-pop a
    # cycle over the printed column whatever consumes the value (FSTP st0,
    # FSTP st1, FADDP, an ALU op or an FXCH in between), fifteen rows, with
    # the 32-bit twin landing on its printed row.
    ("FLD real_64", "0_1x_11011101_000_xxx"): {3: 7},
    ("FLD real_80", "0_1x_11011011_101_xxx"): {3: 9},
    # FSCALE: the add pipe's result column, 8 -> 9, which is FRNDINT's. The
    # two share one printed format row and differ only in that column, and
    # the part gives them the same latency: `FSCALE x4` and `FRNDINT x4`, two
    # dependent chains, both read 7.00 on disk 5 (K5GAP 298/2090) and again on
    # disk 7 (K5FIN 302/2094), and `FLD r64+FSCALE+pop` and its FRNDINT twin
    # both read 9.00. Printed, FSCALE would be six.
    ("FSCALE", "0_0x_11011001_111_xxx"):      {0: 9, 1: 9},
}

# The second place a printed column is overwritten: the UNIT column, where
# table 2-3 prints "alu" -- either ALU -- and the part binds the ROP to one.
# Same bar as RESULT_DEPARTURES: measured on several groups, keyed by the
# row's mnemonic AND its own opcode-format string (FXTRACT shares FDECSTP's
# printed format, as OPCODE_FORMAT_FIXES already keys), every key checked
# for having matched a row.
#
# FNOP (D9 D0) and FDECSTP (D9 F6). Table 2-3 prints both as
# `alu:1:1:2, alu:1:1:2`, two one-cycle ROPs on either ALU, which two ALUs
# would finish in one cycle; both measure 2.00, on disk 4 and again on disk 5.
# Disk 5 section 1 pairs each with a partner measured alone: the ALU-1
# partners (SHL r32,1 and BT, TRM table 2-1's shift and bit classes) and the
# either-ALU ADD hide inside the pair, and the ALU-0 partners add their whole
# cost. Verbatim from silicon/K5GAP.TXT section 1:
#
#     FNOP                       0   4        139       651     2.00
#     FDECSTP                    0   4        139       651     2.00
#     FNOP + SHL r32,1           0   1         95       223     2.00
#     FNOP + BT                  0   1         95       223     2.00
#     FNOP + AAA                 0   1        106       298     3.00
#     FNOP + DAA                 0   1        123       443     5.00
#     FNOP + ADD                 0   1         95       223     2.00
#     FNOP + FCOM st1            0   1         98       226     2.00
#     FNOP + 2 NOP               0   1         97       225     2.00
#     FDECSTP + AAA              0   1        106       298     3.00
#     FDECSTP + DAA              0   1        123       443     5.00
#
# The FDECSTP pairs are the FNOP pairs to the count. So both ROPs sit on ALU 0,
# one behind the other: 2.00 alone, and a partner adds only if it needs ALU 0.
# That is the evidence the books do not give -- TRM table 2-1's nine unit
# classes (page 2-9) do not cover an x87 stack operation -- supplied by
# asking the part.
# The dispatch, execute and result columns stand as printed.
#
# FINCSTP, the twin table 2-3 does not print, is the MEASURED_ROWS entry
# beside the transcendentals; the same section reshapes it.
UNIT_DEPARTURES = {
    ("FNOP",    "0_0x_11011001_010_xxx"):  {0: "alu0", 1: "alu0"},
    ("FDECSTP", "0_0x_11011001_110_xxx"):  {0: "alu0", 1: "alu0"},
}

# The two K5 generations, and which one chapter 2 describes.
#
# `extracted/instlatx64-x86.tsv` carries five parts: two model 0 SSA/5 parts
# (signatures 0000500 and 0000501) and three model 1/2 5k86 parts (0000511,
# 0000514, 0000524). 77 of its figures are unanimous inside each of those two
# groups and different between them. cpu_table.c has eight K5 rows, three of
# them model 0 and five model 1/2/3, and until now they all read one table.
#
# ONE of those 77 figures is a form either SDG table prints, and it decides
# which generation chapter 2 is a document about:
#
#     FMUL st(i), st       lat  m0=6     m12=3
#
# Table 2-3 (page 61) prints `FMUL ST, ST(i)` as `fpfill:1:2:8,
# fmul:1:2:8` -- result cycle 8 against an execute cycle of 2, six cycles of
# latency. That is the
# model 0 figure exactly, and twice the model 1/2 one. **Chapter 2 is the
# model 0 document**, and nothing in the corpus contradicts it: no other
# printed row splits at all.
#
# So the tables this script emits are the model 0 part, and the models 1/2/3
# part is the override set below. Model 3 is not measured anywhere and is
# assumed to follow models 1 and 2; that assumption is stated rather
# than hidden, and it is the same one cpu_table.c's own "K5 (Model 1/2/3)"
# entry already makes.
#
# Each entry is:
#     mnemonic: (model 0 {ROP index: occupancy} or None,
#                models 1/2/3 ROP string,
#                models 1/2/3 {ROP index: (occupancy, latency)} or None)
#
# The model 0 map carries an occupancy only, since a printed result column is
# a latency AMD did print and is transcribed rather than overwritten; the
# models 1/2/3 ROP string is written out in full, because there the latency is
# what changes and a result column has to move with it.
#
# Chained latency in this model is a ROP's result column minus its execute
# column -- IMUL is fmul:1:1:4 and measures 3.0, FADD is fpfill:1:2:5 and
# measures 3.0 -- so a models-1/2/3 latency of 3 on a form executing in cycle
# 2 is result column 5, which is FADD's printed row. The part agrees: disk 4
# measures `fmul st0, st1` chained at 3.00, the same figure it measures for
# FADD, whose printed row this model reproduces exactly.
GENERATION_SPLITS = {
    # FMUL, register forms. Both columns split and both are used: latency 6
    # against 3, throughput 4 against 1. Verbatim from the dumps, model 0
    # first (the 0000500 dump) then models 1/2 (the 0000511 dump):
    #
    #     FMUL st(i), st            L:  6.0c  T:  4.00c
    #     FMUL st(i), st            L:  3.0c  T:  1.00c
    #
    # The model 0 throughput is an occupancy on the multiply pipe and not a
    # latency: 4 is what one copy costs when nothing depends on it, which is
    # the definition of the field. Table 2-3 has no throughput column, so this
    # is the same standing as OCCUPANCY_DEPARTURES -- a figure the table
    # cannot express -- while the 6 beside it is the printed row untouched.
    "FMUL ST, ST(i)":   ({1: 4}, "fpfill:1:2:5,fmul:1:2:5", None),
    "FMUL ST(i), ST":   ({1: 4}, "fpfill:1:2:5,fmul:1:2:5", None),
    "FMULP ST, ST(i)":  ({1: 4}, "fpfill:1:2:5,fmul:1:2:5", None),
    "FMULP ST(i), ST":  ({1: 4}, "fpfill:1:2:5,fmul:1:2:5", None),

    # The memory forms. The dumps measure register forms only, so their model
    # 1/2 figure is disk 4's -- a PR133, CPUID.1 EAX 00000514, a model 1 part
    # -- and it is 3.00 for both widths, the same as the register form.
    # Verbatim from silicon/K5FP.TXT section 1:
    #
    #     FMUL real_32 chained       0   1        123       315     3.00
    #     FMUL real_64 chained       0   1        123       315     3.00
    #
    # The model 0 side keeps what table 2-3 prints, which is result 7 against
    # execute 3 for real_32 and result 10 against execute 4 for real_64 --
    # four cycles and six. Those two are not consistent with each other and
    # the register form is not consistent with either; nothing in the corpus
    # measures a model 0 memory multiply, so the printed columns stand as
    # printed and the inconsistency is recorded here rather than fitted.
    "FMUL real_32":     (None, "ld:1:1,fpfill:1:3:6,fmul:1:3:6", None),
    "FMUL real_64":     (None, "ld:1:1,ld:1:2,fpfill:1:4:7,fmul:1:4:7", None),

    # FSQRT, which is a MEASURED_ROWS entry rather than a printed one and so
    # splits the other way round: the figure that was in the tree was the
    # models 1/2 one, charged there because disk 4 is a model 1 part. From
    # the dumps, and this is the general operand and not the disk's own exact
    # square:
    #
    #     FSQRT80 st                m0=128.2   m12=116.1
    #
    # The model 0 template is the base and carries 128; 116 moves here.
    "FSQRT [silicon]":  (None, "fpfill:1:2:8,fmul:1:2:8", {1: (116, 116)}),

    # POPF, likewise measured rather than printed, and likewise charged at the
    # models 1/2 figure because the disk that measured it was a model 1 part.
    # Two instruments agree on that figure to the cycle, which is the strongest
    # corroboration in this corpus -- silicon/K5TIME.TXT section 6 and the
    # 5k86 dumps:
    #
    #     PUSHF + POPF               0   1        106       618     8.00
    #     PUSHF + POPF              lat  m0=17    m12=8
    #
    # The pair costs nine cycles more on model 0 and neither half is measured
    # alone on either generation, so the nine goes where the eight went: on
    # POPF's dispatch span, PUSHF keeping PUSH reg's printed row on both
    # generations. Base span 6 + 9 = 15.
    #
    # This is the one entry whose base is not itself a measurement of a model 0
    # part in isolation -- it is a model 1 measurement plus a difference the
    # dumps state.
    "POPF [silicon]":   (None,
                         "ld:1:1,alu:1:1,alu:2:2,alu:3:3,alu:4:4,alu:5:5,"
                         "alu:6:6", None),

    # IDIV, all three widths, and it splits the OPPOSITE way from everything
    # above: the later part is the SLOWER one. Verbatim from the dumps, model 0
    # (the 0000500 dump) then models 1/2 (the 0000511 dump), and unanimous
    # inside each generation across all eleven operand classes:
    #
    #     IDIV r8  14/ 7b (full)     L: 17.0c  T: 17.00c   ->  19 / 19
    #     IDIV r16 30/15b (full)     L: 25.0c  T: 25.00c   ->  27 / 27
    #     IDIV r32 62/31b (full)     L: 41.0c  T: 41.00c   ->  43 / 43
    #
    # DIV does not split at any width -- 13, 21 and 37 on all five parts -- so
    # whatever the 5k86 changed, it changed in the signed path alone. The
    # 32-bit figures are in OPERAND_SIZE_SPLITS above; these are the 16-bit
    # and 8-bit ones.
    "IDIV AL, AX, reg [silicon]":  (None, "alu0:1:1", {0: (19, 17)}),
    "IDIV AL, AX, mem [silicon]":  (None, "ld:1:1,alu0:1:2", {1: (19, 17)}),
    "IDIV AX, DX:AX, reg [silicon]": (None, "alu0:1:1", {0: (27, 25)}),
    "IDIV AX, DX:AX, mem [silicon]": (None, "ld:1:1,alu0:1:2", {1: (27, 25)}),
}

# The one place in this model where an instruction's cost depends on its
# OPERAND SIZE, and the reason it is a table of its own rather than a field of
# the format string: neither SDG table has an operand-size axis at all. Table
# 2-1 splits F6 from F7 -- "MUL AX, AL, reg" and "MUL EDX:EAX, EAX, reg" are
# two printed rows -- and then says nothing about 16 against 32 inside F7,
# because nothing AMD printed distinguishes them. Nothing measured did either,
# until this: MUL and IMUL read the same at both widths on all five parts,
# and DIVIDE does not.
#
#     DIV r16   21    IDIV r16  25 (m0)  27 (m1/2)
#     DIV r32   37    IDIV r32  41 (m0)  43 (m1/2)
#
# A sixteen-cycle spread is not something one entry can hold, so the 32-bit
# form is emitted as an alternate and reached through .op32, exactly as the
# generation split is reached through .gen12. Keyed by mnemonic, and a row
# here may split BOTH ways: IDIV does, and its 32-bit alternate carries its own
# .gen12.
#
# (mnemonic -> (32-bit ROPs, 32-bit measured map, 32-bit models 1/2 map))
OPERAND_SIZE_SPLITS = {
    "DIV AX, DX:AX, reg [silicon]":    ("alu0:1:1", {0: (37, 35)}, None),
    "DIV AX, DX:AX, mem [silicon]":    ("ld:1:1,alu0:1:2", {1: (37, 35)}, None),
    "IDIV AX, DX:AX, reg [silicon]":   ("alu0:1:1", {0: (41, 39)}, {0: (43, 41)}),
    "IDIV AX, DX:AX, mem [silicon]":   ("ld:1:1,alu0:1:2", {1: (41, 39)},
                                        {1: (43, 41)}),
}

# Forms that cost different cycles in real and in protected mode, where the
# tables have one slot per opcode. Disk 1 measured the segment loads in 16-bit
# real mode and disk 3 measured them again in 32-bit protected mode through a
# real GDT with a descriptor the harness checks it can walk, and most forms
# agree. These do not:
#
#     mov es/ds/fs/gs, sel     3.00 real     2.00 protected
#     push es + pop es         5.00 real     4.00 protected
#     lss ebx, m48             5.00 real     8.00 protected
#     mov ss, sel              3.00 real     8.50 protected
#
# LES, LDS, LFS and LGS read 5.00 in BOTH modes and are the control: four
# forms measured by the same two instruments that agree, so the rows above are
# a property of the part and not two harnesses disagreeing. The direction is
# the opposite of the obvious guess -- the mode that walks a descriptor is the
# CHEAPER one for ES, DS, FS and GS -- and SS goes the other way and by more.
#
# Real mode stays in the base template. Not because it is the better answer
# but because it is the mode nothing else has to opt out of: a form with no
# entry here is charged its real-mode cost in both modes, which is what every
# form in this model did before this table existed.
#
# The MOV SS row is why 8E needs a ModR/M[5:3] group table where the opcode
# had one slot: SS is the one segment register whose protected-mode load is
# DEARER, and one protected-mode row covering the whole opcode would charge it
# 2.00 against a measured 8.50 -- further from the part than the real-mode
# figure it reads with no entry here at all.
#
# (mnemonic -> protected-mode ROPs)
MODE_SPLITS = {
    "MOV Sreg, reg [silicon]":    "alu:1:1,alu:2:2",
    "MOV Sreg, mem [silicon]":    "ld:1:1,alu:1:1,alu:2:2",
    "MOV SS, reg [silicon]":      "alu:1:1,alu:2:2,alu:3:3,alu:4:4,alu:5:5,"
                                  "alu:6:6,alu:7:7,alu:8:8",
    "MOV SS, mem [silicon]":      "ld:1:1,alu:1:1,alu:2:2,alu:3:3,alu:4:4,"
                                  "alu:5:5,alu:6:6,alu:7:7,alu:8:8",
    "POP Sreg [silicon]":         "ld:1:1,alu:1:1,alu:2:2",
    "POP Sreg 0F [silicon]":      "ld:1:1,alu:1:1,alu:2:2",
    "LSS [silicon]":              "ld:1:1,alu:1:2,alu:2:2,alu:3:3,alu:4:4,"
                                  "alu:5:5,alu:6:6,alu:7:7,alu:8:8",
}

# Instruction forms neither table 2-1 nor table 2-3 contains, supplied from
# measured silicon. Written in the extracted TSV's own five fields, plus a
# {ROP index: occupancy} map, so they go through the same placement, dedup and
# conflict checks as a row AMD printed. This is the undocumented-form inventory, and the gate
# on it is that a form here must never be readable as documented: the
# "[silicon]" suffix names the generated template and reappears in the comment
# beside every table slot it fills.
#
# ADC and SBB. Absent from both tables and from the SDG's text -- zero matches
# for either mnemonic. TRM table 2-1 p.2-9 restricts "Special (ADDC, SUBB)" to
# ALU 0, which is where ROP_ALU0 comes from; the restriction alone predicts one
# per clock, and silicon says one per three. Verbatim from InstLatx64's
# 0000511 dump, unanimous across all five parts and both generations:
#
#     116 X86   :ADC r8, r8                  L:  29.94ns=  3.0c  T:  29.94ns=  3.00c
#     117 X86   :ADC r16, r16                L:  29.94ns=  3.0c  T:  29.94ns=  3.00c
#     118 X86   :ADC r32, r32                L:  29.94ns=  3.0c  T:  29.94ns=  3.00c
#     120 X86   :SBB r8, r8                  L:  29.94ns=  3.0c  T:  29.94ns=  3.00c
#     121 X86   :SBB r16, r16                L:  29.94ns=  3.0c  T:  29.94ns=  3.00c
#     122 X86   :SBB r32, r32                L:  29.94ns=  3.0c  T:  29.94ns=  3.00c
#
# Three of occupancy and one of latency. The dumps give one number, the
# template has two fields, and wherever occupancy is at least latency the
# chained run is limited by the occupancy so the two cannot be separated by
# measurement. Nothing is printed for these instructions to preserve, so the
# tie-break is the ordinary ALU: ADD, SUB, AND, OR and XOR are all alu 1/1 and
# all measure 1.0, and what ADC adds to ADD is a carry input rather than a
# slower adder. Fastpath rather than microcode because the TRM gives these two
# a unit restriction of their own, which a microcode sequence would not need.
# The latency is a modelled inference.
#
# The addressing splits mirror ADD's and SUB's own rows exactly, so the memory
# and immediate forms carry the same decomposition shape AMD gives their
# uncarried counterparts, with alu becoming alu0 and the occupancy on it. No
# dump covers a memory form, so those are the same inference again.
MEASURED_ROWS = [
    # (mnemonic, opcode format, class, ROPs[, {ROP index: (occupancy,
    #  latency)}]) -- both figures in the cycles the dumps measure. The map is
    # omitted where a printed row's own timing is what silicon measures.
    ("ADC reg, reg [silicon]",       "0_0x_000100xx_xxx_xxx", "F",
     "alu0:1:1", {0: (3, 1)}),
    ("ADC reg, mem [silicon]",       "0_1x_0001001x_xxx_xxx", "F",
     "ld:1:1,alu0:1:2", {1: (3, 1)}),
    ("ADC mem, reg [silicon]",       "0_1x_0001000x_xxx_xxx", "F",
     "ld:1:1,alu0:1:2,st:1:1:3", {1: (3, 1)}),
    ("ADC AL/AX/EAX, imm [silicon]", "0_xx_0001010x_xxx_xxx", "F",
     "alu0:1:1", {0: (3, 1)}),
    ("ADC reg, imm [silicon]",       "0_0x_100000xx_010_xxx", "F",
     "alu0:1:1", {0: (3, 1)}),
    ("ADC mem, imm [silicon]",       "0_1x_100000xx_010_xxx", "F",
     "ld:1:1,alu0:1:2,st:1:1:3", {1: (3, 1)}),
    ("SBB reg, reg [silicon]",       "0_0x_000110xx_xxx_xxx", "F",
     "alu0:1:1", {0: (3, 1)}),
    ("SBB reg, mem [silicon]",       "0_1x_0001101x_xxx_xxx", "F",
     "ld:1:1,alu0:1:2", {1: (3, 1)}),
    ("SBB mem, reg [silicon]",       "0_1x_0001100x_xxx_xxx", "F",
     "ld:1:1,alu0:1:2,st:1:1:3", {1: (3, 1)}),
    ("SBB AL/AX/EAX, imm [silicon]", "0_xx_0001110x_xxx_xxx", "F",
     "alu0:1:1", {0: (3, 1)}),
    ("SBB reg, imm [silicon]",       "0_0x_100000xx_011_xxx", "F",
     "alu0:1:1", {0: (3, 1)}),
    ("SBB mem, imm [silicon]",       "0_1x_100000xx_011_xxx", "F",
     "ld:1:1,alu0:1:2,st:1:1:3", {1: (3, 1)}),

    # RCL and RCR. Table 2-1 prints ROL, ROR, SHL, SHR and SAR for every one
    # of the three count sources and leaves reg fields 010 and 011 empty, so
    # rotate through carry is the one member of the group AMD never costed.
    # TRM table 2-1 p.2-9 puts the whole Shift class on ALU 1 and nowhere
    # else, which is where alu1 comes from; the decomposition is ROL's own row
    # for the matching addressing mode. Verbatim from InstLatx64's 0000511 dump,
    # the PR133, unanimous across all five parts and all three widths:
    #
    #     289 X86   :RCL r8, 1                   L:  29.94ns=  3.0c  T:  29.94ns=  3.00c
    #     293 X86   :RCL r8, imm8                L: 109.77ns= 11.0c  T: 109.77ns= 11.00c
    #     297 X86   :RCL r8, cl                  L:  59.87ns=  6.0c  T:  59.87ns=  6.00c
    #     301 X86   :RCR r8, 1                   L:  29.94ns=  3.0c  T:  29.94ns=  3.00c
    #     305 X86   :RCR r8, imm8                L: 109.77ns= 11.0c  T: 109.77ns= 11.00c
    #     309 X86   :RCR r8, cl                  L:  59.87ns=  6.0c  T:  59.87ns=  6.00c
    #
    # Three figures for three count sources, and the count value is not what
    # separates them: ROL, ROR, SHL, SHR and SAR by an immediate measure 1.0
    # in the same harness on the same encodings, so the eleven is rotate
    # through carry's own path and not the immediate the harness chose.
    #
    # The by-CL form DOES vary with the count, and the dump's six is not any
    # count the disks measured. Disk 5 (silicon/K5GAP.TXT section 7; the
    # first row is disk 1's, reproduced to the count):
    #
    #     RCL r8,CL                  0   4        330      2634     9.00
    #     RCL r8,CL indep            1   3        258      1986     9.00
    #     RCL r8,CL chain            3   4        394      3210    11.00
    #     RCL r8,CL chain            7   4        522      4362    15.00
    #
    # Eight plus the count, which one slot cannot hold; the model carries no
    # count. Charged at 9, the count of ONE -- the smallest a program executes
    # and the only figure tied to a stated count -- and the line is recorded.
    # RCR and the wider widths take RCL's figure as they took the
    # dump's: the dumps give the two the same number at every width.
    #
    # Occupancy and not latency: the dumps give the same number for both
    # columns, and a chain of these is a real carry chain -- every RCL reads
    # the flag the one before it wrote, which opcode_xdeps_shift already
    # models as RCROT_FLAGS -- so the two runs measure the same thing and do
    # not separate. Held on one named ALU the occupancy produces both figures;
    # a latency would produce the chain and not the independent run. Disk 5's
    # independent row reading the chained figure (9.00 at ins 3) confirms it.
    ("RCL reg, 1 [silicon]",    "0_0x_1101000x_010_xxx", "F",
     "alu1:1:1", {0: (3, 1)}),
    ("RCL mem, 1 [silicon]",    "0_1x_1101000x_010_xxx", "F",
     "ld:1:1,alu1:1:2,st:1:1:3", {1: (3, 1)}),
    ("RCL reg, imm [silicon]",  "0_0x_1100000x_010_xxx", "F",
     "alu1:1:1", {0: (11, 1)}),
    ("RCL mem, imm [silicon]",  "0_1x_1100000x_010_xxx", "F",
     "ld:1:1,alu1:1:2,st:1:1:3", {1: (11, 1)}),
    ("RCL reg, CL [silicon]",   "0_0x_1101001x_010_xxx", "F",
     "alu1:1:1", {0: (9, 1)}),
    ("RCL mem, CL [silicon]",   "0_1x_1101001x_010_xxx", "F",
     "ld:1:1,alu1:1:2,st:1:1:3", {1: (9, 1)}),
    ("RCR reg, 1 [silicon]",    "0_0x_1101000x_011_xxx", "F",
     "alu1:1:1", {0: (3, 1)}),
    ("RCR mem, 1 [silicon]",    "0_1x_1101000x_011_xxx", "F",
     "ld:1:1,alu1:1:2,st:1:1:3", {1: (3, 1)}),
    ("RCR reg, imm [silicon]",  "0_0x_1100000x_011_xxx", "F",
     "alu1:1:1", {0: (11, 1)}),
    ("RCR mem, imm [silicon]",  "0_1x_1100000x_011_xxx", "F",
     "ld:1:1,alu1:1:2,st:1:1:3", {1: (11, 1)}),
    ("RCR reg, CL [silicon]",   "0_0x_1101001x_011_xxx", "F",
     "alu1:1:1", {0: (9, 1)}),
    ("RCR mem, CL [silicon]",   "0_1x_1101001x_011_xxx", "F",
     "ld:1:1,alu1:1:2,st:1:1:3", {1: (9, 1)}),

    # The BCD adjusts. Neither table prints one, and TRM table 2-1 p.2-9 gives
    # them two classes of their own: "Packed BCD" (DAA and DAS) and "Unpacked
    # BCD" (AAA, AAS, AAM and AAD), both ALU 0 and not ALU 1. So the unit is
    # documented for all six and only the cycles come out of the dumps.
    # Verbatim from InstLatx64's 0000511 dump, unanimous across all five parts:
    #
    #     469 X86   :AAA                         L:  19.96ns=  2.0c  T:  19.96ns=  2.00c
    #     470 X86   :AAD                         L:  11.64ns=  1.2c  T:  11.64ns=  1.17c
    #     471 X86   :AAM                         L:  69.85ns=  7.0c  T:  69.85ns=  7.00c
    #     472 X86   :AAS                         L:  19.96ns=  2.0c  T:  19.96ns=  2.00c
    #     473 X86   :DAA                         L:  39.92ns=  4.0c  T:  39.92ns=  4.00c
    #     474 X86   :DAS                         L:  39.92ns=  4.0c  T:  39.92ns=  4.00c
    #
    # One ALU 0 ROP each, held for the measured cycles. All six read and write
    # AL and the flags, so their two runs are the same dependency chain and
    # the dumps report one number twice; occupancy on the single unit the TRM
    # names produces it for both. AAM's cost is the divider, which the same
    # TRM table also restricts to ALU 0.
    #
    # AAM and AAD take the DISKS' figures, not the dumps': two disks measure
    # each at exactly twice the dump, and disk 5 varies the operand ahead of
    # each and finds no dependence (silicon/K5GAP.TXT section 7; the first
    # row of each pair is disk 1's, reproduced to the count):
    #
    #     AAM                        0   4        488      4072    14.00
    #     MOV EAX,i + AAM          255   1        155      1051    14.00
    #     AAD                        0   4        117       714     2.33
    #     MOV EAX,i + AAD        65535   1         72       296     3.50
    #
    # The dump's operand and base are unstated (its base could be a power of
    # two, which a divider may shortcut); the disks' are the encodings
    # compilers emit, D4 0A and D5 0A. AAD's 2.33 is not an integer
    # occupancy; two lands it and the residual is recorded, as is the 3.50 a
    # full EAX write ahead of it costs, which no template with one completion
    # can reach.
    #
    # AAA/AAS and DAA/DAS have their occupancy separated from their latency
    # by disk 5 section 1, which is the first instrument to price them
    # beside something that holds ALU 0 without depending on them. The dump
    # figure is a chain through AL and the flags, so it is the latency; the
    # occupancy is what FNOP (two cycles on ALU 0, UNIT_DEPARTURES) and
    # FINCSTP (thirteen) grow by when the adjust sits beside them. Verbatim
    # from silicon/K5GAP.TXT section 1:
    #
    #     p: AAA x4                  0   4        147       659     2.00
    #     p: DAA x4                  0   4        211      1235     4.00
    #     FNOP + AAA                 0   1        106       298     3.00
    #     FNOP + DAA                 0   1        123       443     5.00
    #     FINCSTP + AAA              0   1        194      1090    14.00
    #     FINCSTP + DAA              0   1        211      1235    16.00
    #
    # AAA occupies ALU 0 for one cycle (3 = 2 + 1, 14 = 13 + 1) with a
    # latency of two; DAA for three (5 = 2 + 3, 16 = 13 + 3) with a latency
    # of four. A (2, 1) and (4, 1) would be the chain figure standing in for
    # both; the chain rows above read the same under either. AAS and DAS take
    # their twins' shape by inference -- the dumps give each pair one figure
    # and no disk prices them apart.
    ("DAA [silicon]", "0_xx_00100111_xxx_xxx", "F", "alu0:1:1", {0: (3, 4)}),
    ("DAS [silicon]", "0_xx_00101111_xxx_xxx", "F", "alu0:1:1", {0: (3, 4)}),
    ("AAA [silicon]", "0_xx_00110111_xxx_xxx", "F", "alu0:1:1", {0: (1, 2)}),
    ("AAS [silicon]", "0_xx_00111111_xxx_xxx", "F", "alu0:1:1", {0: (1, 2)}),
    ("AAM [silicon]", "0_xx_11010100_xxx_xxx", "F", "alu0:1:1", {0: (14, 1)}),
    ("AAD [silicon]", "0_xx_11010101_xxx_xxx", "F", "alu0:1:1", {0: (2, 1)}),

    # XADD, which is an exchange the dumps price at exactly an exchange.
    # Neither table prints it. Verbatim from InstLatx64's 0000511 dump, and the
    # XCHG rows AMD does print are given beside them:
    #
    #      54 X86   :XCHG r8, r8                 L:  19.96ns=  2.0c  T:  14.97ns=  1.50c
    #      56 X86   :XCHG r32, r32               L:  19.96ns=  2.0c  T:  14.97ns=  1.50c
    #     545 X86   :XADD r8, r8                 L:  19.96ns=  2.0c  T:  14.97ns=  1.50c
    #     547 X86   :XADD r32, r32               L:  19.96ns=  2.0c  T:  14.97ns=  1.50c
    #
    # Both figures, both widths, all five parts: XADD costs what XCHG costs.
    # So it takes XCHG's printed row unaltered, with no departure of any kind
    # -- the add rides in the ROP that already moves the value. This is the
    # only row here whose cycles are not a number this table had to supply.
    ("XADD reg, reg [silicon]", "1_0x_1100000x_xxx_xxx", "F",
     "alu:1:1,alu:1:1,alu:2:2"),
    ("XADD mem, reg [silicon]", "1_1x_1100000x_xxx_xxx", "F",
     "ld:1:1,st:1:1:2,alu:1:2"),

    # CMPXCHG, which is that exchange with a compare in front of it. Neither
    # table prints it, and the byte form is not the other two:
    #
    #     549 X86   :CMPXCHG r8, r8              L:  59.87ns=  6.0c  T:  59.87ns=  6.00c
    #     550 X86   :CMPXCHG r16, r16            L:  29.94ns=  3.0c  T:  19.96ns=  2.00c
    #     551 X86   :CMPXCHG r32, r32            L:  29.94ns=  3.0c  T:  19.96ns=  2.00c
    #
    # 0F B0 and 0F B1 are separate opcodes, so the split needs no departure
    # keyed on anything: each takes its own row. The decomposition is XCHG's
    # again, since that is what the instruction does when the compare
    # succeeds, and the measured latency goes on the ROP that completes it.
    #
    # The byte form and the other two are charged differently because the
    # dumps say different things about them.
    #
    # 0F B0's two columns agree at six, which is a serialization the whole
    # instruction pays whether or not anything waits on it, so it goes in as
    # a latency and reproduces both figures.
    #
    # 0F B1's do not agree: three against two, straddling XCHG's own 2.0 and
    # 1.5 by about a cycle each way, and the corpus is good to about a cycle.
    # Charging the three would put the throughput column outside the harness's
    # tolerance, because the model resolves dependencies per x86 instruction
    # and not per ROP: every CMPXCHG reads and writes EAX whatever its
    # explicit operands are, so the model can only make its two runs the same
    # chain and cannot hold a latency above its own throughput. That is a
    # limit of the model, not a figure to fit, so 0F B1 takes the printed row
    # unaltered and lands within a cycle of both columns.
    ("CMPXCHG reg, reg [silicon]",    "1_0x_10110001_xxx_xxx", "F",
     "alu:1:1,alu:1:1,alu:2:2"),
    ("CMPXCHG mem, reg [silicon]",    "1_1x_10110001_xxx_xxx", "F",
     "ld:1:1,st:1:1:2,alu:1:2"),
    ("CMPXCHG reg8, reg8 [silicon]",  "1_0x_10110000_xxx_xxx", "F",
     "alu:1:1,alu:1:1,alu:2:2", {2: (1, 6)}),
    ("CMPXCHG mem8, reg8 [silicon]",  "1_1x_10110000_xxx_xxx", "F",
     "ld:1:1,st:1:1:2,alu:1:2", {2: (1, 6)}),

    # The flag-register instructions. Neither table prints one. Verbatim from
    # InstLatx64's 0000511 dump, unanimous across all five parts:
    #
    #     464 X86   :CLC                         L:   9.98ns=  1.0c  T:   9.98ns=  1.00c
    #     465 X86   :STC                         L:   9.98ns=  1.0c  T:   9.98ns=  1.00c
    #     466 X86   :CMC                         L:  42.41ns=  4.3c  T:  42.41ns=  4.25c
    #     467 X86   :CLD                         L:  59.87ns=  6.0c  T:  59.87ns=  6.00c
    #     468 X86   :STD                         L:  59.87ns=  6.0c  T:  59.87ns=  6.00c
    #     475 X86   :LAHF                        L:  39.92ns=  4.0c  T:  39.92ns=  4.00c
    #     476 X86   :SAHF                        L:  39.92ns=  4.0c  T:  39.92ns=  4.00c
    #
    # Occupancy, because nothing else can carry it. Copies of CLD and STD are
    # only write-after-write on each other -- DF -- which renaming removes, so
    # no dependency the model tracks binds them and a latency measured 0.59
    # against these six. These are per-instruction costs the machine pays
    # whether or not anything waits on the result, which is what occupancy is.
    #
    # ALU 0, which is a reading of TRM table 2-1 p.2-9 and not a citation of
    # it: the four classes that table refuses ALU 1 are Packed BCD, Unpacked
    # BCD, Special (ADDC, SUBB) and Divide, and three of the four are the
    # classes that read a flag bit as data rather than writing one as a status
    # side effect. Every instruction here reads or writes flag bits as data.
    # ALU 1's one exclusive class is Shift, which none of these is. An
    # occupancy has to sit on a named unit to serialize at all -- on "either
    # ALU" it is halved -- so the choice is between the two, and this is the
    # defensible half. A modelled inference.
    #
    # LAHF and SAHF do NOT take the dump's four. Two disks read each at 1.00
    # and disk 5 pairs them with partners whose cost is known
    # (silicon/K5GAP.TXT section 7, the pairs at ins 1):
    #
    #     LAHF                       0   4         75       331     1.00
    #     SAHF                       0   4         75       331     1.00
    #     LAHF + ADD r32             0   1         56       152     1.50
    #     LAHF + SAHF                0   1         65       257     3.00
    #     SAHF + ADD r32             0   1         52       116     1.00
    #     SAHF + SETC r8             0   1         51       115     1.00
    #     MOV EAX,i + SAHF           0   1         51       115     1.00
    #     MOV EAX,i + LAHF           0   1         55       151     1.50
    #
    # LAHF beside an ADD that shares no register costs a cycle and a half,
    # and so does one behind a MOV: three ROPs over two ALUs. LAHF then SAHF,
    # each reading what the other wrote, costs three: LAHF's result is two
    # cycles with SAHF's one behind it. So LAHF is two ALU ROPs with a
    # two-cycle result and SAHF is one, each held a single cycle, and the
    # flag-reading ROP keeps the ALU 0 placement above. The result column
    # sits on the flag-reading ROP because the model offsets a template's
    # later ROPs from the DISPATCH cycle, not from an earlier ROP's actual
    # execute: a latency written as a serial second ROP does not move when a
    # dependency stalls the first, and the LAHF + SAHF chain read 2.00 that
    # way. Which ROP does what inside LAHF is not observable and is a
    # modelled inference.
    # The string operations without REP. Neither table prints one -- table
    # 2-1 stops at the forms the four converters handle, and every string
    # operation is an MROM sequence. Measured on the part on 2026-08-30
    #, four back-to-back copies of each, differenced between 8 and 72
    # unrolls, verbatim from silicon/K5TIME.TXT:
    #
    #     MOVSB (no REP)             0   4        188      1340     4.50
    #     STOSB (no REP)             0   4        187      1339     4.50
    #     LODSB (no REP)             0   4         79       335     1.00
    #     SCASB (no REP)             0   4         88       404     1.23
    #     CMPSB (no REP)             0   4        144       912     3.00
    #     MOVSD (no REP)             0   4        111      1150     4.05
    #
    # The six divide on one thing and it is not the number of bytes moved or
    # the number of memory accesses: MOVSB, MOVSD and STOSB all cost about
    # four and a half, and all three store. LODSB, SCASB and CMPSB cost one
    # to three and none of them does -- CMPSB makes two memory accesses to
    # STOSB's one and costs less. So the cost sits on the store path, which
    # TRM 2.2.3 gives a single-ported store buffer behind two interchangeable
    # load/store units. MOVSB and MOVSD reading the same figure to within the
    # instrument's own half cycle is the same statement from the other side:
    # what a string store costs does not depend on how wide it is.
    #
    # The decompositions are what the instruction does -- a load, a store and
    # the pointer updates the direction flag steers -- and the measured figure
    # goes on the resource that the split above names. Where the ROPs are not
    # separately observable the occupancy carries the whole cost, which is the
    # same standing this table's other entries have; the split across ROPs is
    # a modelled inference and the figure is not.
    ("MOVS [silicon]", "0_xx_1010010x_xxx_xxx", "M",
     "ld:1:1,st:1:2:2,alu:1:1,alu:1:1", {1: (4, 1)}),
    ("STOS [silicon]", "0_xx_1010101x_xxx_xxx", "M",
     "st:1:1:1,alu:1:1", {0: (4, 1)}),
    ("LODS [silicon]", "0_xx_1010110x_xxx_xxx", "M",
     "ld:1:1,alu:1:1", {0: (1, 1)}),
    ("SCAS [silicon]", "0_xx_1010111x_xxx_xxx", "M",
     "ld:1:1,alu:1:2,alu:1:1", {0: (1, 1)}),
    ("CMPS [silicon]", "0_xx_1010011x_xxx_xxx", "M",
     "ld:1:1,ld:1:1,alu:1:2,alu:1:1,alu:1:1", {0: (3, 1), 1: (3, 1)}),

    # The segment and stack microcode. Neither table prints any of it: table
    # 2-1 stops where the four converters do and every form below is an MROM
    # sequence. Measured on the part on 2026-08-30, verbatim from
    # silicon/K5TIME.TXT sections 5 and 6:
    #
    #     MOV ES,r16                 0   4        138       906     3.00
    #     PUSH ES + POP ES           0   1         82       402     5.00
    #     LES r16,mem                0   4        202      1482     5.00
    #     PUSHA + POPA               0   1        155      1051    14.00
    #     PUSHA + ADD SP             0   1        115       691     9.00
    #     SUB SP + POPA              0   1         99       547     7.00
    #     PUSHF + POPF               0   1        106       618     8.00
    #     XLAT                       0   4        105       617     2.00
    #     BOUND r16,mem              0   4        392      3208    11.00
    #
    # PUSHA and POPA are separable and the separation checks itself: the two
    # rows that pair each with a stack-pointer adjustment give 9.00 and 7.00,
    # and if that adjustment costs k then the pair costs 16 - 2k, which the
    # measured 14.00 solves at k = 1. So PUSHA is 8.00 and POPA is 6.00, and
    # the three rows agree on it rather than one row being split by
    # assumption.
    #
    # HOW MICROCODE LENGTH IS EXPRESSED HERE. Not by occupancy. AMD's own
    # microcoded rows spread their ROPs across dispatch cycles -- BT mem, reg
    # is alu1:1:1, alu:1:2, alu:2:3, ld:2:4, alu1:3:5, dispatching over three
    # clocks -- and the model already holds the converters for the span of a
    # group (decode_timestamp = dispatch_base + span). That is the documented
    # mechanism for a sequence longer than one clock, so it is the one used.
    # The ROPs are what the instruction does; the LAST ROP's dispatch cycle
    # carries the measured length of the sequence, which is the only part of
    # it silicon reports. The split of the cycles across the ROPs before it is
    # a modelled inference, as it is for every entry in this table.

    # MOV Sreg, r/m16. Three cycles, and the register form is a clean
    # measurement -- four independent copies of `mov es, di`, no memory and no
    # stack. In real mode the sequence computes a base from the selector and
    # writes the descriptor cache; in protected mode it walks a descriptor,
    # which disk 3 measures at 2.00 rather than 3.00, so the real-mode path is
    # the dearer of the two and this is it.
    ("MOV Sreg, reg [silicon]", "0_0x_10001110_xxx_xxx", "M",
     "alu:1:1,alu:2:2,alu:3:3"),
    ("MOV Sreg, mem [silicon]", "0_1x_10001110_xxx_xxx", "M",
     "ld:1:1,alu:1:1,alu:2:2,alu:3:3"),

    # MOV SS, r/m16, which is the same instruction as the four above it in
    # real mode and is not in protected mode. Disk 1 measures MOV SS,r16 at
    # 3.00, exactly what MOV ES and MOV DS read, so the rows here are the ones
    # above repeated -- what makes SS its own row is the protected-mode
    # alternate in MODE_SPLITS, where the part reads 8.50 against the other
    # four registers' 2.00. Loading SS is the one segment load that changes
    # the stack the machine is executing on, and it is also the only one the
    # architecture arms an interrupt shadow for.
    #
    # Neither figure is SCORED. The emulated side of the MOV SS row cannot be
    # quoted -- 64 extra copies of the group cost c2 == c1, which is
    # impossible -- so gen_silicon_forms.py leaves both rows out of
    # k5-silicon and nothing here holds the model to them. The silicon side is
    # sound, and charging SS its own measurement is nearer the part than
    # charging it a figure measured on ES. Same standing as LGS, which takes
    # the row its four measured siblings share.
    ("MOV SS, reg [silicon]", "0_0x_10001110_010_xxx", "M",
     "alu:1:1,alu:2:2,alu:3:3"),
    ("MOV SS, mem [silicon]", "0_1x_10001110_010_xxx", "M",
     "ld:1:1,alu:1:1,alu:2:2,alu:3:3"),

    # PUSH and POP of a segment register. The pair costs 5.00 against 3.00
    # for the same pair of general-register forms, so the segment half of it
    # is worth 2.00 and the other half is a plain stack push. PUSH takes
    # PUSH reg's printed row unaltered: pushing a selector writes two or four
    # bytes to the stack and nothing else. POP takes POP reg's row and then
    # the segment write, which is where the 2.00 goes -- the same write MOV
    # Sreg pays 2.50 more for than MOV reg, reg does. A modelled split of a
    # measured pair.
    ("PUSH Sreg [silicon]", "0_xx_000xx110_xxx_xxx", "F",
     "st:1:1,alu:1:1:3"),
    ("PUSH Sreg 0F [silicon]", "1_xx_10x00000_xxx_xxx", "F",
     "st:1:1,alu:1:1:3"),
    ("POP Sreg [silicon]", "0_xx_000xx111_xxx_xxx", "M",
     "ld:1:1,alu:1:1,alu:2:2,alu:3:3"),
    ("POP Sreg 0F [silicon]", "1_xx_10x00001_xxx_xxx", "M",
     "ld:1:1,alu:1:1,alu:2:2,alu:3:3"),

    # LES, LDS, LFS, LGS and LSS. All four that were measured read 5.00 to
    # the printed hundredth, which is the segment load above plus the far
    # pointer's own load and the register write. LGS was not measured and
    # takes the same row as its four siblings, which measured identically.
    ("LES/LDS [silicon]", "0_1x_1100010x_xxx_xxx", "M",
     "ld:1:1,alu:1:2,alu:2:2,alu:3:3,alu:4:4,alu:5:5"),
    ("LSS [silicon]", "1_1x_10110010_xxx_xxx", "M",
     "ld:1:1,alu:1:2,alu:2:2,alu:3:3,alu:4:4,alu:5:5"),
    ("LFS/LGS [silicon]", "1_1x_1011010x_xxx_xxx", "M",
     "ld:1:1,alu:1:2,alu:2:2,alu:3:3,alu:4:4,alu:5:5"),

    # PUSHA and POPA. Eight registers each way, and PUSHA's eight cycles fall
    # out of the machine rather than being placed: TRM 2.2.3 puts a
    # single-ported store buffer behind the two load/store units, so eight
    # stores cannot retire in fewer than eight clocks whatever else is free.
    # POPA's eight loads have two units to run on and its six cycles do not
    # fall out the same way, so its sequence length is placed.
    ("PUSHA [silicon]", "0_xx_01100000_xxx_xxx", "M",
     "st:1:1,st:2:2,st:3:3,st:4:4,st:5:5,st:6:6,st:7:7,st:8:8,alu:8:8"),
    ("POPA [silicon]", "0_xx_01100001_xxx_xxx", "M",
     "ld:1:1,ld:1:1,ld:2:2,ld:2:2,ld:3:3,ld:3:3,ld:4:4,ld:4:4,alu:6:6"),

    # PUSHF and POPF. The pair costs 8.00 and neither half was measured on
    # its own, so the split is modelled: PUSHF takes PUSH reg's printed row,
    # since storing the flag word is storing a word, and the rest goes on
    # POPF, which is the half that can change IF, DF and TF and has to be
    # ordered against everything after it.
    #
    # The pair costs 17.00 on a model 0 part and 8.00 on a model 1 or 2 one,
    # so what is written here is the model 0 span and the models 1/2/3 one is
    # in GENERATION_SPLITS beside it. PUSHF does not split.
    ("PUSHF [silicon]", "0_xx_10011100_xxx_xxx", "F",
     "st:1:1,alu:1:1:3"),
    ("POPF [silicon]", "0_xx_10011101_xxx_xxx", "M",
     "ld:1:1,alu:1:1,alu:2:2,alu:3:3,alu:4:4,alu:5:5,alu:15:15"),

    # LEAVE. Isolated by a control that differs from it in one instruction:
    # `push bp / mov bp,sp / leave` costs 4.00 and `push bp / mov bp,sp /
    # pop bp` costs 3.00, so LEAVE costs one cycle more than the POP it ends
    # with. It is MOV SP,BP followed by that POP, and the extra clock is the
    # copy in front of the load.
    ("LEAVE [silicon]", "0_xx_11001001_xxx_xxx", "M",
     "alu:1:1,ld:2:2,alu:2:2"),

    # ------------------------------------------------------------------
    # The INTEGER divide, which is the other half of the hole below and was
    # left open when that half was closed. table-2-1-integer.tsv contains the
    # string DIV zero times: AMD costed no divide anywhere in chapter 2, in
    # either table, so F6 and F7 are filled at /0 through /5 and empty at /6
    # and /7 and every DIV and IDIV in the tree reached the placeholder at
    # 1.14 cycles against a measured 13 to 43.
    #
    # The figures, and there is only one per width to choose because there is
    # no choice to make. The dumps carry ELEVEN operand classes for each width
    # -- full-width dividend down to 1/1, quotients of every magnitude -- and
    # every one of them reads the same, on every part, within the 0.08 this
    # instrument resolves. The K5's integer divider is not operand-dependent,
    # which is the opposite of its FPU divider (76.00 general against 64.00
    # for 1.0/1.0) and of the Pentium. Verbatim, model 0 first:
    #
    #     DIV r8 16/ 8b (full)      L: 13.0c  T: 13.00c  (both generations)
    #     DIV r16 32/16b (full)     L: 21.0c  T: 21.00c  (both generations)
    #     DIV r32 64/32b (full)     L: 37.0c  T: 37.00c  (both generations)
    #     IDIV r8 14/ 7b (full)     L: 17.0c  T: 17.00c  -> 19 on models 1/2
    #
    # WHY THIS IS ONE FASTPATH ROP and not a dispatch span, which is how the
    # long integer microcode above is expressed: TRM table 2-1 p.2-9 lists
    # "Divide" as an ALU instruction CLASS restricted to ALU 0, in the same
    # column as Addition, Shift and "Special (ADDC, SUBB)". ADC took that
    # same sentence as the reason to be a fastpath ROP with an occupancy
    # rather than microcode -- a microcoded sequence would not need a
    # unit restriction of its own -- and the divide is in that list on the
    # same footing. So the whole cost goes on one alu0 ROP, the dump's
    # figure as the OCCUPANCY (every measured divide row is a chain, which a
    # non-pipelined divider bounds by its occupancy) and the result TWO
    # cycles before the unit frees. Disk 7 section D measured
    # the compiler's reload -- `xor edx, edx` / `mov eax, imm` / `div ebx`
    # -- at the chain's own 37.00 for DIV r32, 43.00 IDIV r32, 21.00 DIV
    # r16 and 13.00 DIV r8, the same through `sub` and through `mov edx, 0`,
    # and `imul edx, esi` + `xor edx, edx` at 2.50 an instruction against
    # 0.60 with `mov edx, 0`, so the XOR is a true read of the remainder and
    # not a zeroing idiom. With one result per divide and TRM 2.2.3's FIFO
    # reservation stations, the reload can only hide if the XOR issues at
    # least two cycles before the divider frees: one for the XOR, one for
    # the MOV queued behind it on the other ALU. Two is the smallest
    # departure that lands every reload row and is what is charged; the
    # rows bound the result at no later than that, not at exactly that.
    # The model still reads the reload rows half a cycle over (37.50):
    # alternate copies dispatch the XOR and the MOV in one clock and the
    # binder's untaken-station rule sends the MOV into the
    # divider's own station.
    #
    # The two readings are worth about one cycle to each other -- microcode
    # would add the MROM entry penalty and forbid fastpath pairing -- on an
    # instruction costing 13 to 43, and nothing in this corpus can separate
    # them. Recorded as the modelled inference it is.
    #
    # No dump measures a memory divide. The mem rows carry a load in front of
    # the same ROP, which is the same inference ADC's memory forms carry.
    ("DIV AL, AX, reg [silicon]",     "0_0x_11110110_110_xxx", "F",
     "alu0:1:1", {0: (13, 11)}),
    ("DIV AL, AX, mem [silicon]",     "0_1x_11110110_110_xxx", "F",
     "ld:1:1,alu0:1:2", {1: (13, 11)}),
    ("DIV AX, DX:AX, reg [silicon]",  "0_0x_11110111_110_xxx", "F",
     "alu0:1:1", {0: (21, 19)}),
    ("DIV AX, DX:AX, mem [silicon]",  "0_1x_11110111_110_xxx", "F",
     "ld:1:1,alu0:1:2", {1: (21, 19)}),
    ("IDIV AL, AX, reg [silicon]",    "0_0x_11110110_111_xxx", "F",
     "alu0:1:1", {0: (17, 15)}),
    ("IDIV AL, AX, mem [silicon]",    "0_1x_11110110_111_xxx", "F",
     "ld:1:1,alu0:1:2", {1: (17, 15)}),
    ("IDIV AX, DX:AX, reg [silicon]", "0_0x_11110111_111_xxx", "F",
     "alu0:1:1", {0: (25, 23)}),
    ("IDIV AX, DX:AX, mem [silicon]", "0_1x_11110111_111_xxx", "F",
     "ld:1:1,alu0:1:2", {1: (25, 23)}),

    # ------------------------------------------------------------------
    # The floating-point hole. SDG table 2-3 contains NO DIVIDE OF ANY KIND,
    # so every FPU group in the generated tables was missing entries /6 and
    # /7 -- FDIV and FDIVR, in D8, DA, DC, DE and their register forms.
    # FSQRT, every control- and status-word instruction, the state save and
    # restore group and most of the transcendentals are absent from it for
    # the same reason. The tables were built faithfully from the table and
    # inherited its hole.
    #
    # HOW THESE ARE EXPRESSED, and it is NOT the way the integer microcode
    # above is expressed. A long integer sequence holds the four converters
    # for its whole length, so it goes in as dispatch span. A long FPU
    # operation does not, and the part says so: one FDIV followed by up to
    # EIGHT independent integer instructions costs a flat 77.00 cycles, and
    # only past eight does the cost start climbing at one a instruction
    # (silicon/K5FP.TXT section 2). Work hides under a divide, so a divide
    # must not stop decode. It goes in as latency on the FPU ROP, with an
    # occupancy of the same size because the divider is not pipelined --
    # which the disks cannot separate, since every divide row they carry is a
    # dependency chain, and which is recorded as a modelled inference.
    #
    # The divide, verbatim from silicon/K5FP.TXT. The register row is a
    # periodic chain of FDIV and FDIVR built so the stack returns to its
    # starting value every four instructions and no operand along the way is
    # trivial; the memory rows are net of the load/store control printed
    # beside them:
    #
    #     FDIV/FDIVR periodic       64   4       2515     21971    76.00
    #     FDIV real_32 +ld/st       64   1        693      5557    76.00
    #       ld/st only (32)         64   1        114       370     4.00
    #     FDIV real_64 +ld/st       64   1        842      6922    95.00
    #       ld/st only (64)         64   1        258      1698    22.50
    #     FIDIV int_32 +ld/st       64   1        866      7138    98.00
    #
    # Precision control does almost nothing on this part -- 73.50, 75.75 and
    # 76.00 at PC = 24, 53 and 64, where a Pentium goes 39 to 19 -- and the
    # model carries no control word, so the 64-bit figure is charged: that is
    # FINIT's own setting and what code runs at unless it says otherwise.
    # Disk 5 closes the question on the trivial operand: a genuine all-ones
    # stack reads 64.00 at all three settings (silicon/K5GAP.TXT section 6),
    # so the 2.5 cycles the periodic chain spreads across PC is the whole of
    # what a control-word axis could express, and it is recorded, not
    # charged.
    #
    # The divide is operand-dependent by about 19%: 76.00 for the periodic
    # chain against 64.00 for 1.0/1.0 on disks 1 and 5, and the InstLatx64
    # dump agrees in shape at 80.1 general against 67 for x/1.0. 76.00 is the
    # cleanest full-latency register form and is what a model with no operand
    # values should carry; the all-ones rows are operand-value rows in the
    # silicon test, printed and not scored, as the exact-square FSQRT is.
    ("FDIV/FDIVR ST,ST(i) [silicon]",  "0_0x_11011000_11x_xxx", "F",
     "fpfill:1:2:8,fmul:1:2:8", {1: (76, 76)}),
    ("FDIV/FDIVR ST(i),ST [silicon]",  "0_0x_11011100_11x_xxx", "F",
     "fpfill:1:2:8,fmul:1:2:8", {1: (76, 76)}),
    # FDIVP is its own opcode and carries its own measurement: paired with
    # the push it needs to stay stack-neutral it costs 74.31, where the
    # periodic register chain costs 76.00. 72 behind the 64-bit load's later
    # result (RESULT_DEPARTURES), 73 before it.
    ("FDIVP/FDIVRP [silicon]",         "0_0x_11011110_11x_xxx", "F",
     "fpfill:1:2:8,fmul:1:2:8", {1: (72, 72)}),
    ("FDIV/FDIVR real_32 [silicon]",   "0_1x_11011000_11x_xxx", "F",
     "ld:1:1,fpfill:1:3:7,fmul:1:3:7", {2: (72, 72)}),
    ("FDIV/FDIVR real_64 [silicon]",   "0_1x_11011100_11x_xxx", "M",
     "ld:1:1,ld:1:2,fpfill:1:4:10,fmul:1:4:10", {3: (73, 73)}),
    # FIDIV int_32 nets to 75.50 on disk 4. The 16-bit forms and the 32-bit
    # reverse form were measured by disk 5, in the same load-operate-store
    # shape under the same preamble (silicon/K5GAP.TXT section 5):
    #
    #     FIDIV int_32 +ld/st       64   1        748      6060    83.00
    #     FIDIV int_16 +ld/st       64   1        748      6060    83.00
    #     FIDIVR int_16 +ld/st      64   1        756      6132    84.00
    #     FIDIVR int_32 +ld/st      64   1        756      6132    84.00
    #
    # FIDIV and FIDIVR differ by a cycle, so /6 and /7 are separate rows.
    # All four groups were measured into a cached target line (the divisor
    # shares the store's line on disks 5 and 6), and each is the
    # figure that lands its group behind the cached shell: 83 and 84 less
    # the load-and-store pair's 6, plus the load's later result. Disk 4's
    # 98.00 for FIDIV int_32 was the same group into an uncached line, and
    # the fourteen-cycle asymmetry it showed between /6 and /7 went with
    # it.
    ("FIDIV int_32 [silicon]",   "0_1x_11011010_110_xxx", "M",
     "ld:1:1,ld:1:2,fpfill:1:4:10,fmul:1:4:10", {3: (78, 78)}),
    ("FIDIVR int_32 [silicon]",  "0_1x_11011010_111_xxx", "M",
     "ld:1:1,ld:1:2,fpfill:1:4:10,fmul:1:4:10", {3: (79, 79)}),
    ("FIDIV int_16 [silicon]",   "0_1x_11011110_110_xxx", "M",
     "ld:1:1,ld:1:2,fpfill:1:4:10,fmul:1:4:10", {3: (78, 78)}),
    ("FIDIVR int_16 [silicon]",  "0_1x_11011110_111_xxx", "M",
     "ld:1:1,ld:1:2,fpfill:1:4:10,fmul:1:4:10", {3: (79, 79)}),

    # The packed-BCD load and store, DF /4 and DF /6. Table 2-3 has neither,
    # no dump prices them, and disk 5 is the only measurement of them
    # anywhere (silicon/K5GAP.TXT section 5, under p_gen, with the controls
    # printed beside them):
    #
    #     FLD + FSTP real_80         0   1        401      3089    42.00
    #     FBLD m80 + FSTP            0   1        564      4468    61.00
    #     FBLD m80 + FADDP           0   1        567      4472    61.01
    #     FLD m64 + FSTP m80         0   1        371      2867    39.00
    #     FLD m64 + FBSTP m80        0   1       1361     11665   161.00
    #     FLD big + FBSTP m80        0   1       1654     14326   198.00
    #     FLD st0 + FBSTP m80        0   1       1483     12812   177.01
    #
    # FBLD takes FLD real_80's decomposition with a latency and a matching
    # occupancy on the FP ROP, the divide's shape: a pop and an add behind it
    # cost the same, so the pair is occupancy-bound and the latency is the
    # unobservable half, recorded as a modelled inference. 60 is the pair
    # less the pop's one FPU cycle. FBSTP takes FSTP real_80's decomposition
    # with the cost on the last FP ROP, at 159: the seventh disk measured
    # the same group into a cached line, 161.00 in both line states
    # (silicon/K5FIN.TXT section A2), and the model's shell around
    # the figure is two. The 122 that stood here was the uncached group
    # less an estimated excess (42 - 4); the cached row says disk 5's line
    # was in fact cached and the excess was nil. FBSTP is operand-dependent
    # (183.00 cached from a nine-digit operand) and the register-copy row
    # reads three under the load row (158.00) where the model's is one
    # under, which one figure cannot express; both are recorded.
    ("FBLD real_80 [silicon]",   "0_1x_11011111_100_xxx", "M",
     "ld:1:1,ld:1:2,fpfill:1:6:8,fmv:1:6:8", {3: (60, 60)}),
    ("FBSTP real_80 [silicon]",  "0_1x_11011111_110_xxx", "M",
     "ld:1:1,ld:1:2,fpfill:1:2:4,fmv:1:2:4,st:2:3:5,st:2:4:6", {3: (159, 1)}),

    # FSQRT. The disk's own figure is NOT charged, and this is why:
    # disk 4's operand is 4.0, an exact square, and its 69.50 net
    # matches the InstLatx64 dump's easy case of 73 rather than the dump's
    # general figure of 116.1. A model with no operand values must carry the
    # general case, so 116 comes from the dump and the disk's own row is
    # excluded from the silicon test for the same reason the operand-value
    # rows are excluded from the throughput test.
    #
    # And it splits by generation: 128.2 on model 0 against 116.1 on models 1
    # and 2. The figure here is the model 0 one; models 1/2/3 are in
    # GENERATION_SPLITS beside it.
    ("FSQRT [silicon]", "0_0x_11011001_111_010", "F",
     "fpfill:1:2:8,fmul:1:2:8", {1: (128, 128)}),

    # The transcendentals, from the seventh disk's cached groups
    # (silicon/K5FIN.TXT section A2): each template of disk 4
    # section 5 measured with its store's target line in the data cache,
    # the same figure in both line states, against the 6.00 load-store
    # control beside it. Each of these is ONE POINT on an operand-dependent
    # instruction -- the dump's FSIN for this stepping spans 289.3 to 431.6
    # depending on argument, and disk 7 section A3 reads FSIN 316 at 0.01
    # and 452 at 1e5 -- so the model is charging one argument and not the
    # instruction. Recorded, and charged anyway: a model with no operand
    # values has to carry a figure, and a measured point from this part
    # beats the placeholder's 1.14 by two orders of magnitude.
    #
    # The three rows whose group carries two loads or two stores net against
    # a control with one of each, so their figures carry that extra memory
    # operation. It is a cycle or two against three hundred.
    #
    # The figure on each of these is the one that makes the model reproduce
    # the measured GROUP -- what the disk timed is FLD, the operation, FSTP,
    # against the load-store control beside it, and the group is what a model
    # with no operand values can be held to. The figures fitted against disks
    # 4 and 5 were four to five low on every one: those groups were measured
    # into an uncached line, and the two bus writes the 8-byte store
    # then costs overlap the operation by 4.5, so the uncached group sits a
    # flat 12 (13 for the FPREMs) over the cached one on all ten -- the
    # earlier fit had taken the whole 16.50 out. Eight of them had also
    # been two cycles high when `k5_rop_t.busy` was a uint8_t
    # and every occupancy above 255 reached the model modulo 256.
    ("F2XM1 [silicon]",   "0_0x_11011001_110_000", "M", "fmul:1:2", {0: (328, 328)}),
    ("FYL2X [silicon]",   "0_0x_11011001_110_001", "M", "fmul:1:2", {0: (351, 351)}),
    ("FPTAN [silicon]",   "0_0x_11011001_110_010", "M", "fmul:1:2", {0: (407, 407)}),
    ("FPATAN [silicon]",  "0_0x_11011001_110_011", "M", "fmul:1:2", {0: (357, 357)}),
    ("FPREM1 [silicon]",  "0_0x_11011001_110_101", "M", "fmul:1:2", {0: (96, 96)}),
    ("FINCSTP [silicon]", "0_0x_11011001_110_111", "F", "alu0:1:1", {0: (13, 1)}),
    ("FPREM [silicon]",   "0_0x_11011001_111_000", "M", "fmul:1:2", {0: (96, 96)}),
    ("FYL2XP1 [silicon]", "0_0x_11011001_111_001", "M", "fmul:1:2", {0: (397, 397)}),
    ("FSINCOS [silicon]", "0_0x_11011001_111_011", "M", "fmul:1:2", {0: (364, 364)}),
    ("FSIN [silicon]",    "0_0x_11011001_111_110", "M", "fmul:1:2", {0: (311, 311)}),
    ("FCOS [silicon]",    "0_0x_11011001_111_111", "M", "fmul:1:2", {0: (316, 316)}),

    # The control and status words, and the stack housekeeping. None of these
    # is in table 2-3 except FNOP and FDECSTP. Every one is a short MROM
    # sequence that orders itself against what follows -- FNINIT resets the
    # whole unit, FNCLEX the exception state, FLDCW the rounding and
    # precision the next operation uses -- so these DO hold the converters and
    # go in as dispatch span, unlike the FPU operations above. Verbatim from
    # silicon/K5FP.TXT section 4, four copies each:
    #
    #     FLDCW                      0   4        235      1515     5.00
    #     FNSTCW m16                 0   4        205      1229     4.00
    #     FNSTSW AX                  0   4        236      1516     5.00
    #     FNSTSW m16                 0   4        237      1517     5.00
    #     FNCLEX                     0   4        428      3244    11.00
    #     FNINIT                     0   4        875      7275    25.00
    #     FFREE st7                  0   4        395      2955    10.00
    #     FINCSTP                    0   4        494      3822    13.00
    #
    # FINCSTP is charged above, beside its own opcode, and NOT as a span.
    # Table 2-3 documents FDECSTP at two ALU ROPs and measures 2.00; FINCSTP
    # is not in the table at all and measures 13.00, and both disks that
    # measured it agree. The InstLatx64 dump for this stepping already
    # carries 13 and 2, so this confirms a published pair rather than
    # revealing one. Which resource the thirteen cycles hold is disk 5
    # section 1's: seven partners of very different cost leave the pair at
    # 13.00, so nothing dispatched behind FINCSTP waits for it -- a span
    # would hold all of them -- and only the two ALU-0 partners add:
    #
    #     FINCSTP + SHL r32,1        0   1        186      1018    13.00
    #     FINCSTP + BT               0   1        186      1018    13.00
    #     FINCSTP + AAA              0   1        194      1090    14.00
    #     FINCSTP + DAA              0   1        211      1235    16.00
    #     FINCSTP + ADD              0   1        186      1018    13.00
    #     FINCSTP + FCOM st1         0   1        202      1162    15.00
    #     FINCSTP + 2 NOP            0   1        188      1020    13.00
    #
    # So it is one fastpath ROP holding ALU 0 for thirteen cycles, the same
    # unit FNOP and FDECSTP bind to (UNIT_DEPARTURES). FINCSTP + FCOM st1 at
    # 15.00 is the row that reading does not reach on its own -- a compare on
    # the FPU should hide under an ALU-0 occupancy and reads two over.
    # The seventh disk added the rest of the shape: FINCSTP + FXCH ST(1) at
    # 13.00 (brn:1:1, and it hides) and FINCSTP + FLD1 + FSTP ST(0) at 18.00
    # where that pair costs 4.00 alone. So the thirteen cycles hold the FPU as
    # well as ALU 0 and the form waits on the FPU before it runs -- FPU_HOLD
    # and FPU_SYNC together, which is 13 + the compare exactly.
    #
    # FNSTSW, both forms, carries .fpu_sync (FPU_SYNC below): disk 5's
    # section 4 reads a status-word read behind any FPU writer at the
    # writer's completion plus the read's own five -- FCOM + FNSTSW 8.00,
    # FADD + FNSTSW 9.00, FCOM + FADD + FNSTSW 10.00, 2 FCOM + FNSTSW 9.00 --
    # and a read with nothing in front of it at 5.00. The wait is on the unit,
    # not on the word as a register, and the whole sequence waits.
    ("FLDCW [silicon]",     "0_1x_11011001_101_xxx", "M", "ld:1:1,alu:5:5"),
    ("FNSTCW [silicon]",    "0_1x_11011001_111_xxx", "M", "alu:1:1,st:4:4"),
    ("FNSTSW AX [silicon]", "0_0x_11011111_100_000", "M", "alu:1:1,alu:5:5"),
    ("FNSTSW m16 [silicon]", "0_1x_11011101_111_xxx", "M", "alu:1:1,st:5:5"),
    ("FNCLEX [silicon]",    "0_0x_11011011_100_010", "M", "alu:1:1,alu:11:11"),
    ("FNINIT [silicon]",    "0_0x_11011011_100_011", "M", "alu:1:1,alu:25:25"),
    ("FFREE [silicon]",     "0_0x_11011101_000_xxx", "M", "alu:1:1,alu:10:10"),

    # The seven constant loads, D9 E8 through D9 EE. Each pushes a constant
    # the microcode holds; paired with a pop the group costs 4.00.
    ("FLD constant [silicon]",   "0_0x_11011001_101_0xx", "M",
     "fpfill:1:2:4,fmv:1:2:4,alu:3:3"),
    ("FLD constant 2 [silicon]", "0_0x_11011001_101_10x", "M",
     "fpfill:1:2:4,fmv:1:2:4,alu:3:3"),
    ("FLD constant 3 [silicon]", "0_0x_11011001_101_110", "M",
     "fpfill:1:2:4,fmv:1:2:4,alu:3:3"),

    # FST real_64. Table 2-3 prints FST real_32 and both FSTP widths and
    # leaves the non-popping 64-bit store out, so it is here rather than in
    # FP_STORE_OCCUPANCY. Four independent copies measure 4.00 each into a
    # cached line (silicon/K5CW.TXT section C); disk 4's 22.50 was the
    # same store into a line the cache did not hold.
    ("FST real_64 [silicon]", "0_1x_11011101_010_xxx", "M",
     "ld:1:1,ld:1:2,fpfill:1:2:4,fmv:1:2:4,st:2:3:5,st:2:4:6", {3: (4, 1)}),

    # Whole-state save and restore. Neither is in table 2-3. FNSAVE writes the
    # environment and all eight stack registers and FRSTOR reads them back,
    # 94 bytes each way in this operand size; the environment-only pair moves
    # 14. Only the pairs were measured, at 224.00 and 122.00, so each half is
    # charged an equal share -- a modelled split of a measured pair, and the
    # two halves do the same amount of work in opposite directions.
    #
    #     FNSAVE + FRSTOR            0   1       1864     16200   224.00
    #     FNSTENV + FLDENV           0   1       1048      8856   122.00
    ("FNSAVE [silicon]",  "0_1x_11011101_110_xxx", "M", "alu:1:1,st:112:112"),
    ("FRSTOR [silicon]",  "0_1x_11011101_100_xxx", "M", "alu:1:1,ld:112:112"),
    ("FNSTENV [silicon]", "0_1x_11011001_110_xxx", "M", "alu:1:1,st:61:61"),
    ("FLDENV [silicon]",  "0_1x_11011001_100_xxx", "M", "alu:1:1,ld:61:61"),

    # The protected-mode-only forms, from disk 3. None is in either table and
    # none can be measured in real mode at all -- three of them fault there.
    # Verbatim from silicon/K5PMODE.TXT section 1, four copies each through a
    # real GDT with a descriptor the harness checks it can walk:
    #
    #     lar eax,sel                0   4        554      4650    16.00
    #     lsl eax,sel                0   4        426      3498    12.00
    #     verr sel                   0   4        394      3210    11.00
    #     verw sel                   0   4        394      3210    11.00
    #     arpl ax,cx                 0   4        298      2346     8.00
    #     mov eax,cr0                0   4        171      1195     4.00
    #
    # LAR, LSL, VERR and VERW all read a descriptor out of the table the
    # selector names and then test its access byte, so each is a load and a
    # sequence of checks; what separates 16 from 11 is how much of the
    # descriptor each of them has to decode, which nothing here measures. ARPL
    # touches no table -- it compares two RPL fields and may write one back --
    # and its eight cycles are microcode length and not a memory access.
    #
    # MOV EAX,CR0 reads a control register through the microcode path rather
    # than the register file. Only the read direction was measured; the write
    # direction is serializing and much dearer and is not charged here.
    #
    # VERR and VERW need a group table where 0F 00 had a single slot, because
    # SLDT, STR, LLDT and LTR share the opcode and none of them was measured.
    # Giving the whole slot VERR's figure would charge four instructions from a
    # measurement of a fifth.
    ("LAR [silicon]", "1_xx_00000010_xxx_xxx", "M",
     "ld:1:1,alu:2:2,alu:16:16"),
    ("LSL [silicon]", "1_xx_00000011_xxx_xxx", "M",
     "ld:1:1,alu:2:2,alu:12:12"),
    ("VERR/VERW [silicon]", "1_xx_00000000_10x_xxx", "M",
     "ld:1:1,alu:2:2,alu:11:11"),
    ("ARPL [silicon]", "0_xx_01100011_xxx_xxx", "M",
     "alu:1:1,alu:8:8"),
    ("MOV reg, CR [silicon]", "1_0x_00100000_xxx_xxx", "M",
     "alu:1:1,alu:4:4"),

    # The two paging instructions, from disk 3 section 4. Neither is in either
    # table. Verbatim from silicon/K5PMODE.TXT:
    #
    #     invlpg                     0   4        898      7602    26.18
    #     mov cr3,eax (flush)        0   1        571      4417    60.09
    #
    # INVLPG throws one page out of the TLB. The CR3 row is a pair -- a read
    # of CR3 and then a write of the same value back, which flushes the whole
    # TLB -- and the read is charged 4.00 beside MOV EAX,CR0 above, so the
    # write is the remaining 56.
    #
    # 0F 01 needs a group table where it had a single slot. SGDT, SIDT, LGDT,
    # LIDT, SMSW and LMSW share the opcode with INVLPG and none of them was
    # measured; one slot would charge six instructions from a measurement of
    # a seventh.
    #
    # These are instructions with measured costs and they go in here. What
    # does NOT go in here is the rest of that section: a TLB miss costing 8.11
    # cycles and a hierarchy of 1.00, 10.50 and 27.26 are properties of a
    # memory model that no timing model in this tree has.
    ("INVLPG [silicon]", "1_1x_00000001_111_xxx", "M",
     "alu:1:1,alu:26:26"),
    ("MOV CR, reg [silicon]", "1_0x_00100010_xxx_xxx", "M",
     "alu:1:1,alu:56:56"),

    # XLAT: add AL to the table base and load the byte it points at. Two
    # cycles, which is the load behind the address it depends on.
    ("XLAT [silicon]", "0_xx_11010111_xxx_xxx", "M",
     "alu:1:1,ld:2:2"),

    # BOUND. Two loads for the pair of bounds, two compares against the index
    # and a fault check, and eleven cycles of sequence around them. The
    # length is measured; where the work sits inside it is not.
    ("BOUND [silicon]", "0_1x_01100010_xxx_xxx", "M",
     "ld:1:1,ld:1:1,alu:2:2,alu:2:2,brn:11:11"),

    ("CLC [silicon]",  "0_xx_11111000_xxx_xxx", "F", "alu0:1:1", {0: (1, 1)}),
    ("STC [silicon]",  "0_xx_11111001_xxx_xxx", "F", "alu0:1:1", {0: (1, 1)}),
    ("CMC [silicon]",  "0_xx_11110101_xxx_xxx", "F", "alu0:1:1", {0: (4, 1)}),
    ("CLD [silicon]",  "0_xx_11111100_xxx_xxx", "F", "alu0:1:1", {0: (6, 1)}),
    ("STD [silicon]",  "0_xx_11111101_xxx_xxx", "F", "alu0:1:1", {0: (6, 1)}),
    ("LAHF [silicon]", "0_xx_10011111_xxx_xxx", "F", "alu0:1:1:3,alu:1:1"),
    ("SAHF [silicon]", "0_xx_10011110_xxx_xxx", "F", "alu0:1:1", {0: (1, 1)}),
]

# Two-byte opcodes routed to a group table indexed by ModR/M[5:3]. 0F BA is
# BT/BTS/BTR/BTC by reg field, and table 2-1 gives them different
# decompositions, so one slot can not hold all four.
GROUP_TABLES_0F = {0xBA: "0f_ba", 0x00: "0f_00", 0x01: "0f_01"}

# Opcodes 86Box routes to a group table indexed by ModR/M[5:3].
GROUP_TABLES = {
    0x80: "80", 0x82: "80",
    0x81: "8x", 0x83: "8x",
    # Three count sources, three tables. D2 and D3 take the count from CL,
    # D0 and D1 from the encoding and C0 and C1 from an immediate byte, which
    # is the same cycle count for every row AMD prints but not for RCL and
    # RCR, whose three count sources measure three, eleven and nine. A slot
    # cannot hold two figures. (The split was made when the by-CL rows were
    # seven cycles across the board; that figure was the count-of-zero case,
    # and the split now serves RCL/RCR and the CL dependency alone.)
    0xC0: "shift_b", 0xD0: "shift_b_1", 0xD2: "shift_b_cl",
    0xC1: "shift", 0xD1: "shift_1", 0xD3: "shift_cl",
    0xF6: "f6", 0xF7: "f7", 0xFF: "ff",
    # 8E is MOV Sreg, r/m16 for all six segment registers, and in PROTECTED
    # mode SS is not the same instruction as the other five: disk 3 measures
    # mov ss,sel at 8.50 where mov es/ds/fs/gs,sel read 2.00. In real mode all
    # of them read 3.00 and share one row, so the split costs nothing there
    # and the slot exists for the protected-mode alternate alone.
    0x8E: "8e",
}

X87_ESCAPES = {0xD8: "d8", 0xD9: "d9", 0xDA: "da", 0xDB: "db",
               0xDC: "dc", 0xDD: "dd", 0xDE: "de", 0xDF: "df"}

# name -> number of entries. Populated so the emitter knows every table's size.
TABLE_SIZES = {"k5": 256, "k5_mod3": 256, "k5_0f": 256, "k5_0f_mod3": 256}
for _n in ("80", "8x", "shift", "shift_b", "shift_1", "shift_b_1",
           "shift_cl", "shift_b_cl", "f6", "f7", "ff", "0f_ba", "0f_00",
           "0f_01", "8e"):
    TABLE_SIZES["k5_" + _n] = 8
    TABLE_SIZES["k5_%s_mod3" % _n] = 8
for _e in X87_ESCAPES.values():
    TABLE_SIZES["k5_" + _e] = 8
    TABLE_SIZES["k5_%s_mod3" % _e] = 64 if _e in ("d9", "db") else 8


def expand(pattern):
    """Expand a bit pattern containing 'x' wildcards into integers."""
    slots = [("0", "1") if c == "x" else (c,) for c in pattern]
    return sorted({int("".join(bits), 2) for bits in itertools.product(*slots)})


def parse_rops(field):
    rops = []
    for spec in field.split(","):
        parts = spec.split(":")
        unit = parts[0]
        if unit not in UNIT_MAP:
            raise SystemExit("unknown ROP unit %r" % unit)
        dispatch = int(parts[1])
        execute = int(parts[2])
        result = int(parts[3]) if len(parts) > 3 else execute
        rops.append((UNIT_MAP[unit], dispatch, execute, result, 1))
    return tuple(rops)


# Filled by apply_occupancy; main() checks every departure still had a row.
occupancy_applied = set()
fp_store_applied = set()
fp_load_applied = set()


# Filled by apply_result_departure; main() checks every departure had a row.
result_departures_applied = set()


def apply_result_departure(ropset, mnemonic, fmt):
    """Move a ROP's result column off what the SDG prints, where the part has
    been measured to disagree with it. See RESULT_DEPARTURES."""
    departure = RESULT_DEPARTURES.get((mnemonic, fmt))
    if departure is None:
        return ropset
    result_departures_applied.add((mnemonic, fmt))
    for index, result in departure.items():
        unit, dispatch, execute, printed, busy = ropset[index]
        if result == printed:
            raise SystemExit("result departure on %s changes nothing" % fmt)
        ropset = (ropset[:index] + ((unit, dispatch, execute, result, busy),)
                  + ropset[index + 1:])
    return ropset


# Filled by apply_unit_departure; main() checks every departure had a row.
unit_departures_applied = set()


def apply_unit_departure(ropset, mnemonic, fmt):
    """Bind a ROP to a named unit where the SDG prints "either", and the part
    has been measured to use one. See UNIT_DEPARTURES."""
    departure = UNIT_DEPARTURES.get((mnemonic, fmt))
    if departure is None:
        return ropset
    unit_departures_applied.add((mnemonic, fmt))
    for index, unit in departure.items():
        printed, dispatch, execute, result, busy = ropset[index]
        if printed != "ROP_ALU":
            raise SystemExit("unit departure on %s rebinds a %s ROP, not an "
                             "either-ALU one" % (mnemonic, printed))
        ropset = (ropset[:index]
                  + ((UNIT_MAP[unit], dispatch, execute, result, busy),)
                  + ropset[index + 1:])
    return ropset


def apply_occupancy(ropset, fmt):
    """Charge this row's first alu1 ROP, or its last st ROP, the occupancy its
    encoding carries."""
    _p0f, addr, opcode_bits, reg_bits, _rm = fmt.split("_")

    if addr[0] == "1":
        busy = FP_STORE_OCCUPANCY.get((opcode_bits, reg_bits))
        applied = fp_store_applied
        if busy is None:
            busy = FP_LOAD_OCCUPANCY.get((opcode_bits, reg_bits))
            applied = fp_load_applied
        if busy is not None:
            for i in range(len(ropset) - 1, -1, -1):
                if ropset[i][0] in ("ROP_FMV", "ROP_FADD", "ROP_FMUL"):
                    applied.add((opcode_bits, reg_bits))
                    return (ropset[:i] + (ropset[i][:4] + (busy,),)
                            + ropset[i + 1:])
            raise SystemExit("x87 memory occupancy %s /%s matched a row with "
                             "no FP ROP" % (opcode_bits, reg_bits))

    busy = OCCUPANCY_DEPARTURES.get(opcode_bits)
    if busy is None:
        return ropset

    for i, rop in enumerate(ropset):
        if rop[0] == "ROP_ALU1":
            occupancy_applied.add(opcode_bits)
            return ropset[:i] + (rop[:4] + (busy,),) + ropset[i + 1:]

    raise SystemExit("occupancy departure %s matched a row with no alu1 ROP"
                     % opcode_bits)


# Filled by read_rows; main() checks that every correction above still had a
# row to apply to, so a correction the extracted table has outgrown fails the
# run instead of sitting there unused.
applied = set()


def read_rows(path):
    """Read one extracted table. A blank mnemonic is a continuation row: the
    SDG leaves the cell empty where it gives a second addressing mode for the
    instruction named on the line above (MOV mem, reg and MOV mem, imm each
    have a "memory without index" and a "memory with index" row)."""
    rows = []
    last_mnemonic = ""
    with open(path, encoding="ascii") as f:
        for line in f:
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            mnemonic, fmt, cls, nr_rops, rops = line.split("\t")
            if mnemonic:
                last_mnemonic = mnemonic
            else:
                mnemonic = last_mnemonic
            parsed = parse_rops(rops)
            if len(parsed) != int(nr_rops):
                raise SystemExit("ROP count mismatch on %r" % mnemonic)
            if (mnemonic, fmt) in OPCODE_FORMAT_FIXES:
                fmt = OPCODE_FORMAT_FIXES[(mnemonic, fmt)]
                applied.add((mnemonic, fmt))
            rows.append((mnemonic, fmt, cls == "M",
                         apply_unit_departure(
                             apply_result_departure(
                                 apply_occupancy(parsed, fmt), mnemonic, fmt),
                             mnemonic, fmt)))
    return rows


# How specific a row's opcode format is. 86Box indexes one entry per opcode
# (plus a ModR/M[5:3] group table where it has one), so where two rows cover
# the same slot the narrower pattern has to win: NOP is 90 exactly and must
# not be displaced by XCHG EAX, reg, which the table writes as 10010xxx.
# Addressing mode ranks the same way: 86Box has one memory-form slot, so the
# SDG's "memory without index" row takes it and the "memory with index" row,
# which costs an extra ld ROP for the index, has nowhere to go.
ADDR_RANK = {"xx": 0, "1x": 1, "11": 2, "10": 3, "0x": 3}


def specificity(fmt):
    _prefix_0f, addr, opcode_bits, reg_bits, rm_bits = fmt.split("_")
    wild = (opcode_bits + reg_bits + rm_bits).count("x")
    return (-wild, ADDR_RANK[addr])


def sanitize(mnemonic):
    name = re.sub(r"[^A-Za-z0-9]+", "_", mnemonic.lower()).strip("_")
    return "k5_ins_" + name


def placements(mnemonic, fmt):
    """Yield (table_name, index) for every slot this row covers."""
    prefix_0f, addr, opcode_bits, reg_bits, rm_bits = fmt.split("_")

    variants = []
    if addr == "0x":
        variants = ["mod3"]
    elif addr[0] == "1":
        variants = ["mem"]
    elif addr == "xx":
        variants = ["mem", "mod3"]
    else:
        raise SystemExit("unknown addressing mode field %r" % addr)

    opcodes = expand(opcode_bits)
    regs = expand(reg_bits)
    rms = expand(rm_bits)

    for opcode in opcodes:
        for variant in variants:
            suffix = "_mod3" if variant == "mod3" else ""

            if prefix_0f == "1":
                if opcode in GROUP_TABLES_0F:
                    for reg in regs:
                        yield "k5_%s%s" % (GROUP_TABLES_0F[opcode], suffix), reg
                else:
                    yield "k5_0f" + suffix, opcode
                continue

            if opcode in X87_ESCAPES:
                esc = X87_ESCAPES[opcode]
                if variant == "mem":
                    for reg in regs:
                        yield "k5_" + esc, reg
                elif esc in ("d9", "db"):
                    if mnemonic in D9_MOD3_INDEX:
                        for idx in D9_MOD3_INDEX[mnemonic]:
                            yield "k5_%s_mod3" % esc, idx
                    else:
                        for reg in regs:
                            for rm in rms:
                                yield "k5_%s_mod3" % esc, (reg << 3) | rm
                else:
                    for reg in regs:
                        yield "k5_%s_mod3" % esc, reg
                continue

            if opcode in GROUP_TABLES:
                for reg in regs:
                    yield "k5_%s%s" % (GROUP_TABLES[opcode], suffix), reg
                continue

            yield "k5" + suffix, opcode


# ENTER, whose cost is a shape and not a constant, and whose nesting level
# the model can see: the byte is the third of C8 iw ib, so it reaches the
# timing entry point inside fetchdat.
#
# The series is read out of the result file rather than written here. Levels
# 8, 9, 24 and 25 are excluded from the fit: they sit off a line every other
# level is exactly on, a deterministic alignment effect of the harness's
# generated code rather than a property of ENTER.
#
# The one constant that is not measured is ENTER_BASE_SPAN, the dispatch span
# the level-0 template needs for the level-0 pair to land. Everything above it
# is the measured increment over level 0, which is a difference of two rows of
# the same instrument and carries none of the modelling in the base.
ENTER_ARTIFACT_LEVELS = (8, 9, 24, 25)
ENTER_BASE_SPAN = 7

ENTER_ROW_RE = re.compile(
    r'^ENTER 0,lvl \+ LEAVE\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+\.\d+)\s*$')

# REP CMPS. The emulator runs a REP CMPS iteration as its own
# one-instruction block -- opREP_CMPSB ends the block after each iteration
# and re-enters it -- so the model's charge for the prefixed form is what one
# iteration costs from its own dispatch to its own retire, which for a
# one-instruction block is its last result column plus one. The part's
# per-iteration cost is the steady-state slope of disk 1's REPE CMPSB sweep,
# and the template below is emitted only if its retire equals that slope: the
# figure is derived from the result file, never typed here. Two loads and two
# ALU ROPs, all at column 1, and NOT microcoded: the loop overlaps its
# iterations -- iteration n+1's loads issue while iteration n's compare
# completes -- and it never leaves the MROM sequencer between them, so the
# entry cycle the model charges a microcoded instruction at the head of a
# fresh block would be paid on every iteration where the part pays it once,
# at the loop's entry (disk 1's intercept, which no per-block charge can
# carry and which is recorded, not fitted). The bare CMPS template -- five
# ROPs, microcoded, the compare at column 2 -- is the span of one isolated
# instruction (3.00, a landing row) and costs 5 as a one-instruction block,
# which is the wrong figure for the loop.
REP_ROW_RE = re.compile(
    r'^REPE CMPSB \+reload\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+\.\d+)\s*$')
REP_SLOPE_COUNTS = (512, 1024)
REP_CMPS_ROPS = "ld:1:1,ld:1:1,alu:1:1,alu:1:1"
REP_CMPS_OPCODES = (0xa6, 0xa7)


def rep_cmps_slope(corpus):
    """The part's REP CMPS cost per iteration: the slope of disk 1's sweep
    between REP_SLOPE_COUNTS, each row recomputed from its raw counts."""
    path = os.path.join(corpus, "silicon", "K5TIME.TXT")
    series = {}
    for line in open(path, encoding="ascii", errors="replace"):
        m = REP_ROW_RE.match(line.strip())
        if not m:
            continue
        count, ins, c1, c2 = (int(m.group(i)) for i in (1, 2, 3, 4))
        printed = float(m.group(5))
        cycles = (c2 - c1) / 64.0 / ins
        if abs(cycles - printed) > 0.01:
            raise SystemExit("REPE CMPSB count %d recomputes to %.4f against "
                             "a printed %.2f" % (count, cycles, printed))
        series[count] = cycles
    lo, hi = REP_SLOPE_COUNTS
    for count in (lo, hi):
        if count not in series:
            raise SystemExit("%s has no REPE CMPSB +reload row at %d" % (path, count))
    return (series[hi] - series[lo]) / float(hi - lo)


def rep_templates(corpus):
    """The one REP template, checked against the sweep it is charged from."""
    slope = rep_cmps_slope(corpus)
    ropset = parse_rops(REP_CMPS_ROPS)
    retire = max(rop[3] for rop in ropset) + 1
    if abs(retire - slope) > 0.01:
        raise SystemExit("REP CMPS template retires at %d where the part's "
                         "iteration costs %.2f" % (retire, slope))
    return [("REP CMPS", REP_CMPS_OPCODES, ropset, slope)]


def enter_series(corpus):
    """The measured ENTER + LEAVE cost at every nesting level, recomputed from
    the raw two-point counts in the result file."""
    path = os.path.join(corpus, "silicon", "K5TIME.TXT")
    series = {}
    for line in open(path, encoding="ascii", errors="replace"):
        m = ENTER_ROW_RE.match(line.strip())
        if not m:
            continue
        level, ins, c1, c2 = (int(m.group(i)) for i in (1, 2, 3, 4))
        printed = float(m.group(5))
        cycles = (c2 - c1) / 64.0 / ins
        if abs(cycles - printed) > 0.01:
            raise SystemExit("ENTER level %d recomputes to %.4f against a "
                             "printed %.2f" % (level, cycles, printed))
        series[level] = cycles
    if sorted(series) != list(range(32)):
        raise SystemExit("%s does not carry all 32 ENTER levels" % path)

    # Two points fix the line; every clean level then has to be on it, which
    # is the check that the law is the file's and not this script's.
    slope = (series[31] - series[1]) / 30.0
    for level in range(1, 32):
        if level in ENTER_ARTIFACT_LEVELS:
            continue
        expected = series[1] + slope * (level - 1)
        if abs(series[level] - expected) > 0.01:
            raise SystemExit("ENTER level %d is %.2f, off the line through "
                             "levels 1 and 31 by %.2f" %
                             (level, series[level], series[level] - expected))
    return series, slope


def enter_templates(corpus):
    """One template per nesting level. The ROPs are what ENTER does -- push the
    frame pointer, copy the stack pointer, and for a nested frame copy the
    display down -- and the last ROP's dispatch cycle carries the measured
    length of the sequence, which is this table's convention throughout."""
    series, slope = enter_series(corpus)
    out = []
    for level in range(32):
        if level in ENTER_ARTIFACT_LEVELS:
            cost = series[1] + slope * (level - 1)
        else:
            cost = series[level]
        span = ENTER_BASE_SPAN + int(round(cost - series[0]))
        if level == 0:
            rops = "st:1:1,alu:1:1,alu:%d:%d" % (span, span)
        else:
            rops = "st:1:1,alu:1:1,ld:2:2,st:2:2,alu:%d:%d" % (span, span)
        out.append((level, parse_rops(rops), series[level], span))
    return out


def measured_rows():
    """MEASURED_ROWS in the shape read_rows returns, with the measured figures
    applied. A row here must not collide with one AMD printed: the whole point
    is that these are forms the tables leave empty."""
    rows = []
    for row in MEASURED_ROWS:
        mnemonic, fmt, cls, ropspec = row[:4]
        measured = row[4] if len(row) > 4 else {}
        ropset = parse_rops(ropspec)
        for index, (busy, latency) in measured.items():
            unit, dispatch, execute, result, _busy = ropset[index]
            # The two dump columns go in as they are measured, and the
            # template field each one lands in is arithmetic, so it is
            # computed here rather than written into the table above.
            #
            # Occupancy is the throughput column outright: the unit is held
            # that many cycles.
            #
            # The result column is the cycle a dependent may execute in,
            # counted from the cycle the instruction's first ROP dispatches,
            # which the SDG numbers 1 -- NOT from this ROP's own execute
            # cycle. So a measured latency of L cycles is column L + 1
            # wherever in the row the ROP sits. Table 2-1's own rows check
            # that: IMUL reg, reg is fmul 1/1/4 and measures 3.0, and SETcc
            # mem's st is 1/2/3 and measures 2.0. A one-cycle latency leaves
            # the column where the SDG's rows put it, since the model floors
            # a ROP's latency at one.
            if latency > 1:
                result = max(latency + 1, execute)
            ropset = (ropset[:index]
                      + ((unit, dispatch, execute, result, busy),)
                      + ropset[index + 1:])
        rows.append((mnemonic, fmt, cls == "M", ropset))
    return rows


# Filled by split_rows; main() checks every split still had a row.
splits_applied = set()


def apply_latency_map(ropset, measured):
    """Put a measured (occupancy, latency) pair into a ROP, by the same
    arithmetic measured_rows() uses on MEASURED_ROWS."""
    for index, (busy, latency) in measured.items():
        unit, dispatch, execute, result, _busy = ropset[index]
        if latency > 1:
            result = max(latency + 1, execute)
        ropset = (ropset[:index] + ((unit, dispatch, execute, result, busy),)
                  + ropset[index + 1:])
    return ropset


def split_rows(rows):
    """Attach the models 1/2/3 decomposition to every row GENERATION_SPLITS
    names, and charge the model 0 occupancy to the row it is emitted from.
    Every other row comes back with no alternate, which is what says the two
    generations are the same instruction there."""
    out = []
    for mnemonic, fmt, microcoded, ropset in rows:
        split = GENERATION_SPLITS.get(mnemonic)
        if split is None:
            out.append((mnemonic, fmt, microcoded, ropset, None))
            continue
        splits_applied.add(mnemonic)
        m0_busy, alt_spec, alt_measured = split
        if m0_busy:
            for index, busy in m0_busy.items():
                unit, dispatch, execute, result, _busy = ropset[index]
                ropset = (ropset[:index]
                          + ((unit, dispatch, execute, result, busy),)
                          + ropset[index + 1:])
        alt = parse_rops(alt_spec)
        if alt_measured:
            alt = apply_latency_map(alt, alt_measured)
        if alt == ropset:
            raise SystemExit("generation split on %r produces the model 0 "
                             "decomposition again" % mnemonic)
        out.append((mnemonic, fmt, microcoded, ropset, alt))
    return out


# Filled by op32_rows; main() checks every split still had a row.
op32_applied = set()


def op32_rows(rows):
    """Attach the 32-bit-operand decomposition to every row
    OPERAND_SIZE_SPLITS names. The alternate is a pair, because a form that
    splits by operand size may split by generation inside each size: IDIV
    does, so its 32-bit form carries a .gen12 of its own."""
    out = []
    for mnemonic, fmt, microcoded, ropset, alt in rows:
        split = OPERAND_SIZE_SPLITS.get(mnemonic)
        if split is None:
            out.append((mnemonic, fmt, microcoded, ropset, alt, None))
            continue
        op32_applied.add(mnemonic)
        spec, measured, gen12_measured = split
        wide = apply_latency_map(parse_rops(spec), measured)
        if wide == ropset:
            raise SystemExit("operand-size split on %r produces the 16-bit "
                             "decomposition again" % mnemonic)
        wide_gen12 = None
        if gen12_measured:
            wide_gen12 = apply_latency_map(parse_rops(spec), gen12_measured)
            if wide_gen12 == wide:
                raise SystemExit("32-bit generation split on %r produces the "
                                 "model 0 decomposition again" % mnemonic)
        if (alt is None) != (wide_gen12 is None):
            raise SystemExit("%r splits by generation at one operand size and "
                             "not the other" % mnemonic)
        out.append((mnemonic, fmt, microcoded, ropset, alt, (wide, wide_gen12)))
    return out


# Filled by mode_rows; main() checks every split still had a row.
mode_applied = set()


def mode_rows(rows):
    """Attach the protected-mode decomposition to every row MODE_SPLITS names.

    A form that split by mode AND by operand size or generation would need a
    protected-mode template carrying alternates of its own. The selection
    order in codegen_timing_k5.c takes mode first so that it could, but no
    form needs it and none is emitted, so this refuses the combination rather
    than emitting a template that silently drops one of the two axes."""
    out = []
    for mnemonic, fmt, microcoded, ropset, alt, wide in rows:
        spec = MODE_SPLITS.get(mnemonic)
        if spec is None:
            out.append((mnemonic, fmt, microcoded, ropset, alt, wide, None))
            continue
        mode_applied.add(mnemonic)
        if (alt is not None) or (wide is not None):
            raise SystemExit("%r splits by mode and by generation or operand "
                             "size at once, which no emitted template carries"
                             % mnemonic)
        pm = parse_rops(spec)
        if pm == ropset:
            raise SystemExit("mode split on %r produces the real-mode "
                             "decomposition again" % mnemonic)
        out.append((mnemonic, fmt, microcoded, ropset, alt, wide, pm))
    return out


def main():
    if len(sys.argv) == 3:
        extracted, outdir = sys.argv[1], sys.argv[2]
    elif len(sys.argv) == 1:
        here      = os.path.dirname(os.path.abspath(__file__))
        extracted = os.path.join(here, "extracted")
        outdir    = os.path.normpath(os.path.join(here, "..", ".."))
    else:
        raise SystemExit(__doc__)

    rows = (read_rows(os.path.join(extracted, "table-2-1-integer.tsv"))
            + read_rows(os.path.join(extracted, "table-2-3-fp.tsv")))
    print("read %d instruction forms" % len(rows))

    documented = {(m, f) for m, f, _mc, _r in rows}
    for mnemonic, fmt, _mc, _r in measured_rows():
        if (mnemonic, fmt) in documented:
            raise SystemExit("measured row %r is in the extracted tables"
                             % mnemonic)
    rows += measured_rows()
    print("%d measured-only forms added" % len(MEASURED_ROWS))

    unused = set(OPCODE_FORMAT_FIXES.values()) - {f for _m, f in applied}
    if unused:
        raise SystemExit("opcode-format correction matched no row: %s"
                         % ", ".join(sorted(unused)))

    unused = set(OCCUPANCY_DEPARTURES) - occupancy_applied
    if unused:
        raise SystemExit("occupancy departure matched no row: %s"
                         % ", ".join(sorted(unused)))
    print("%d occupancy departure(s) applied" % len(occupancy_applied))

    unused = set(RESULT_DEPARTURES) - result_departures_applied
    if unused:
        raise SystemExit("result departure matched no row: %s"
                         % ", ".join("%s %s" % key for key in sorted(unused)))
    print("%d result departure(s) applied" % len(result_departures_applied))

    unused = set(UNIT_DEPARTURES) - unit_departures_applied
    if unused:
        raise SystemExit("unit departure matched no row: %s"
                         % ", ".join("%s %s" % key for key in sorted(unused)))
    print("%d unit departure(s) applied" % len(unit_departures_applied))

    unused = set(FP_STORE_OCCUPANCY) - fp_store_applied
    if unused:
        raise SystemExit("FP store occupancy matched no row: %s"
                         % ", ".join("%s /%s" % k for k in sorted(unused)))
    print("%d x87 store conversion figure(s) applied" % len(fp_store_applied))

    unused = set(FP_LOAD_OCCUPANCY) - fp_load_applied
    if unused:
        raise SystemExit("FP load occupancy matched no row: %s"
                         % ", ".join("%s /%s" % k for k in sorted(unused)))
    print("%d x87 load conversion figure(s) applied" % len(fp_load_applied))

    rows = split_rows(rows)
    unused = set(GENERATION_SPLITS) - splits_applied
    if unused:
        raise SystemExit("generation split matched no row: %s"
                         % ", ".join(sorted(unused)))
    print("%d generation split(s) applied" % len(splits_applied))

    rows = op32_rows(rows)
    unused = set(OPERAND_SIZE_SPLITS) - op32_applied
    if unused:
        raise SystemExit("operand-size split matched no row: %s"
                         % ", ".join(sorted(unused)))
    print("%d operand-size split(s) applied" % len(op32_applied))

    rows = mode_rows(rows)
    unused = set(MODE_SPLITS) - mode_applied
    if unused:
        raise SystemExit("mode split matched no row: %s"
                         % ", ".join(sorted(unused)))
    print("%d mode split(s) applied" % len(mode_applied))

    # One template per distinct (class, decomposition), named after the first
    # mnemonic that uses it. A form whose two generations differ is one
    # template with an alternate hanging off it, so the pair is named once and
    # deduplicated together.
    templates = {}
    order = []
    sync_seen = set()
    exit_seen = set()
    hold_seen = set()
    for mnemonic, _fmt, microcoded, ropset, alt, wide, pm in rows:
        sync = mnemonic in FPU_SYNC
        if sync:
            sync_seen.add(mnemonic)
        exit_slot = mnemonic in EXIT_SLOT
        if exit_slot:
            exit_seen.add(mnemonic)
        fpu_hold = mnemonic in FPU_HOLD
        if fpu_hold:
            hold_seen.add(mnemonic)
        key = (microcoded, ropset, mnemonic.endswith("[silicon]"), alt, wide,
               pm, sync, exit_slot, fpu_hold)
        if key not in templates:
            name = sanitize(mnemonic)
            n = 2
            while any(t["name"] == name for t in templates.values()):
                name = "%s_%d" % (sanitize(mnemonic), n)
                n += 1
            templates[key] = {"name": name, "users": []}
            order.append(key)
        templates[key]["users"].append(mnemonic)
    if sync_seen != FPU_SYNC:
        raise SystemExit("fpu_sync matched no row: %s"
                         % ", ".join(sorted(FPU_SYNC - sync_seen)))
    if exit_seen != EXIT_SLOT:
        raise SystemExit("exit_slot matched no row: %s"
                         % ", ".join(sorted(EXIT_SLOT - exit_seen)))
    if hold_seen != FPU_HOLD:
        raise SystemExit("fpu_hold matched no row: %s"
                         % ", ".join(sorted(FPU_HOLD - hold_seen)))
    print("%d distinct ROP decompositions" % len(templates))

    # Broadest patterns first, so a narrower row placed later takes the slot.
    tables = {name: [None] * size for name, size in TABLE_SIZES.items()}
    conflicts = []
    shadowed = []
    for mnemonic, fmt, microcoded, ropset, alt, wide, pm in sorted(rows, key=lambda r: specificity(r[1])):
        name = templates[(microcoded, ropset, mnemonic.endswith("[silicon]"),
                          alt, wide, pm, mnemonic in FPU_SYNC,
                          mnemonic in EXIT_SLOT,
                          mnemonic in FPU_HOLD)]["name"]
        rank = specificity(fmt)
        for table, index in placements(mnemonic, fmt):
            if index >= TABLE_SIZES[table]:
                raise SystemExit("index %#x out of range for %s" % (index, table))
            existing = tables[table][index]
            if existing is not None and existing[0] != name:
                if existing[2] == rank:
                    conflicts.append((table, index, existing[1], mnemonic))
                    continue
                shadowed.append((table, index, existing[1], existing[3], mnemonic, fmt))
            tables[table][index] = (name, mnemonic, rank, fmt)

    if conflicts:
        print("CONFLICTS (%d):" % len(conflicts))
        for table, index, first, second in conflicts:
            print("  %s[%#04x]: %s already there, %s also claims it"
                  % (table, index, first, second))

    if shadowed:
        print("displaced by a narrower row (%d):" % len(shadowed))
        for table, index, mn, fm, new_mn, new_fm in shadowed:
            print("  %s[%#04x]: %s %s -> %s %s" % (table, index, mn, fm, new_mn, new_fm))

    filled = sum(1 for t in tables.values() for e in t if e is not None)
    print("%d table slots filled" % filled)

    corpus = os.path.dirname(os.path.abspath(extracted))
    write_ins_header(os.path.join(outdir, "codegen_timing_k5_ins.h"), order, templates,
                     enter_templates(corpus), rep_templates(corpus))
    write_tables_header(os.path.join(outdir, "codegen_timing_k5_tables.h"), tables)
    return 1 if conflicts else 0


BANNER = """/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          %s
 *
 *          GENERATED by src/cpu/tests/k5/gen_k5_timing_tables.py from AMD
 *          publication 20007D/0 (AMD-K5 Processor Software Development
 *          Guide, September 1996) tables 2-1 and 2-3. Do not edit; change
 *          the generator or the extracted tables and re-run it.
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
"""


def write_ins_header(path, order, templates, enter, rep):
    out = [BANNER % "AMD-K5 timing model -- instruction templates."]
    out.append("\n#ifndef CODEGEN_TIMING_K5_INS_H\n#define CODEGEN_TIMING_K5_INS_H\n")
    out.append("""
/* Placeholder for the opcodes AMD did not document. Every slot still
   reaching this is a gap in the tables, not a K5 behaviour.
   One microcoded ALU ROP is the least-wrong single default: it forbids
   fastpath pairing and pays the MROM entry penalty, which every one of the
   undocumented forms does. */
static const k5_instruction_t k5_ins_undocumented = {
    .nr_rops    = 1,
    .microcoded = 1,
    .rop        = { { ROP_ALU, 1, 1, 1, 1 } }
};

/* A form AMD's tables do not cover, whose decomposition comes from measured
   silicon instead, is marked .silicon = 1 below. The throughput test counts
   those separately: a figure the corpus supplied is not evidence that the
   documents did. */
""")

    out.append("""
/* Eight rows -- FMUL in five forms, FSQRT and POPF -- measure differently on
   the two K5 generations. Where they do, what is written below is the model 0
   SSA/5, because table 2-3 prints FMUL ST, ST(i) at the model 0 latency and no
   other printed row splits at all. The models 1/2/3 5k86 form is emitted immediately above its model 0
   twin, named with a _gen12 suffix, and reached through .gen12.

   DIV and IDIV split a second way, by OPERAND SIZE, which is the only place
   in this model where an instruction's cost depends on it: F7 /6 costs 21
   cycles at 16 bits and 37 at 32, and no printed row anywhere in chapter 2
   has an operand-size axis to hold that. The wider form is emitted with an
   _op32 suffix and reached through .op32. IDIV splits both ways at once, so
   its _op32 template carries a .gen12 of its own.

   Five segment and stack forms split a THIRD way, by processor MODE, which
   is not an operand at all: real mode shifts a selector left by four and
   protected mode walks a descriptor, and the part is measured a cycle
   CHEAPER walking one. The protected-mode form is emitted with a _pmode
   suffix and reached through .pmode, which is selected before both of the
   above. LES, LDS, LFS and LGS read 5.00 in both modes and have no alternate,
   which is the control that makes this a property of the part. */
""")

    for key in order:
        t = templates[key]
        microcoded, ropset, silicon, alt, wide, pm, sync, exit_slot, fpu_hold = key
        users = t["users"]
        shown = ", ".join(users[:6]) + (", ..." if len(users) > 6 else "")

        def emit(name, rops, note, gen12=None, op32=None, pmode=None):
            out.append("\n/* %s%s */\n" % (shown, note))
            out.append("static const k5_instruction_t %s = {\n" % name)
            out.append("    .nr_rops    = %d,\n" % len(rops))
            out.append("    .microcoded = %d,\n" % (1 if microcoded else 0))
            if silicon:
                out.append("    .silicon    = 1,\n")
            if sync:
                out.append("    .fpu_sync   = 1,\n")
            if exit_slot:
                out.append("    .exit_slot  = 1,\n")
            if fpu_hold:
                out.append("    .fpu_hold   = 1,\n")
            if gen12:
                out.append("    .gen12      = &%s,\n" % gen12)
            if op32:
                out.append("    .op32       = &%s,\n" % op32)
            if pmode:
                out.append("    .pmode      = &%s,\n" % pmode)
            body = ",\n                    ".join(
                "{ %-11s %d, %d, %d, %d }" % (rop[0] + ",", rop[1], rop[2], rop[3], rop[4])
                for rop in rops)
            out.append("    .rop        = { %s }\n" % body)
            out.append("};\n")

        # An alternate has to be defined before the template that points at
        # it, so the widest form comes out first and the base form last.
        base = t["name"]
        size_note = " -- 16-bit operand" if wide is not None else ""
        gen_note = " -- model 0" if alt is not None else ""
        mode_note = " -- real mode and virtual 8086" if pm is not None else ""

        if pm is not None:
            emit(base + "_pmode", pm, " -- protected mode")

        if wide is not None:
            wide_rops, wide_gen12 = wide
            if wide_gen12 is not None:
                emit(base + "_op32_gen12", wide_gen12,
                     " -- 32-bit operand, models 1, 2 and 3")
            emit(base + "_op32", wide_rops,
                 " -- 32-bit operand" + gen_note.replace(" -- ", ", "),
                 gen12=(base + "_op32_gen12") if wide_gen12 is not None else None)
        if alt is not None:
            emit(base + "_gen12", alt, size_note + " -- models 1, 2 and 3")
        emit(base, ropset, size_note + gen_note + mode_note,
             gen12=(base + "_gen12") if alt is not None else None,
             op32=(base + "_op32") if wide is not None else None,
             pmode=(base + "_pmode") if pm is not None else None)

    out.append("""

/* ENTER, one template per nesting level, indexed by the level byte of
   C8 iw ib. Neither SDG table prints ENTER at all; the whole series is
   measured, on onethirdxcubed's AMD-K5 PR133 on 2026-08-30. Paired with
   LEAVE the part costs 9.00 cycles at level 0, 13.00 at level 1 and two
   more a level to 73.00 at 31, and the frame size costs nothing at all --
   five sizes from 0 to 1024 all read 9.00.

   A flat cost across all 32 levels, which is what the model charged before
   this, is not a K5 behaviour: it is the absence of one.

   The ROPs are what ENTER does -- push the frame pointer, copy the stack
   pointer, and for a nested frame copy the display down -- and the last
   ROP's dispatch cycle carries the length of the sequence, which is the
   convention every microcoded row here uses and the one AMD's own printed
   microcoded rows are drawn in. */
""")

    for level, ropset, measured, span in enter:
        note = " (interpolated: see ENTER_ARTIFACT_LEVELS)" \
            if level in ENTER_ARTIFACT_LEVELS else ""
        out.append("\n/* ENTER level %d [silicon] -- with LEAVE the part costs "
                   "%.2f%s */\n" % (level, measured, note))
        out.append("static const k5_instruction_t k5_ins_enter_%d = {\n" % level)
        out.append("    .nr_rops    = %d,\n" % len(ropset))
        out.append("    .microcoded = 1,\n")
        out.append("    .silicon    = 1,\n")
        body = ",\n                    ".join(
            "{ %-11s %d, %d, %d, %d }" % (rop[0] + ",", rop[1], rop[2], rop[3], rop[4])
            for rop in ropset)
        out.append("    .rop        = { %s }\n" % body)
        out.append("};\n")

    out.append("\nstatic const k5_instruction_t *const opcode_timings_k5_enter[32] = {\n")
    for level, _ropset, _measured, _span in enter:
        out.append("    [%2d] = &k5_ins_enter_%d,\n" % (level, level))
    out.append("};\n")

    out.append("""
/* REP CMPS, reached through the F2/F3 prefix for A6 and A7 only. The
   emulator runs each iteration of a REP CMPS as its own one-instruction
   block, so this template's cost from dispatch to retire IS the
   per-iteration charge, and it is the steady-state slope of disk 1's REPE
   CMPSB sweep rather than the bare instruction's span: the loop overlaps
   its iterations, so every ROP sits at column 1, and it never leaves the
   sequencer between them, so the template is not microcoded and pays no
   entry cycle per iteration. The generator refuses to emit it unless its
   retire equals the slope. */
""")
    for name, opcodes, ropset, slope in rep:
        out.append("\n/* %s [silicon] -- the part costs %.2f an iteration */\n"
                   % (name, slope))
        out.append("static const k5_instruction_t k5_ins_rep_cmps_silicon = {\n")
        out.append("    .nr_rops    = %d,\n" % len(ropset))
        out.append("    .microcoded = 0,\n")
        out.append("    .silicon    = 1,\n")
        body = ",\n                    ".join(
            "{ %-11s %d, %d, %d, %d }" % (rop[0] + ",", rop[1], rop[2], rop[3], rop[4])
            for rop in ropset)
        out.append("    .rop        = { %s }\n" % body)
        out.append("};\n")
        out.append("\nstatic const k5_instruction_t *const opcode_timings_k5_rep[256] = {\n")
        for opcode in opcodes:
            out.append("    [%#04x] = &k5_ins_rep_cmps_silicon,\n" % opcode)
        out.append("};\n")

    out.append("\n#endif /* CODEGEN_TIMING_K5_INS_H */\n")
    with open(path, "w", encoding="ascii", newline="\n") as f:
        f.write("".join(out))
    print("wrote %s" % path)


def write_tables_header(path, tables):
    out = [BANNER % "AMD-K5 timing model -- opcode tables."]
    out.append("\n#ifndef CODEGEN_TIMING_K5_TABLES_H\n#define CODEGEN_TIMING_K5_TABLES_H\n")

    for name in sorted(tables, key=lambda n: (TABLE_SIZES[n], n)):
        entries = tables[name]
        out.append("\nstatic const k5_instruction_t *opcode_timings_%s[%d] = {\n"
                   % (name, len(entries)))
        if not any(entries):
            # Nothing in tables 2-1 or 2-3 covers this escape's register
            # forms. An empty initializer list is not C, so name one slot.
            out.append("    [0] = NULL\n};\n")
            continue
        for index, entry in enumerate(entries):
            if entry is None:
                continue
            template, mnemonic = entry[0], entry[1]
            out.append("    [%#04x] = &%-28s /* %s */\n"
                       % (index, template + ",", mnemonic))
        out.append("};\n")

    out.append("\n#endif /* CODEGEN_TIMING_K5_TABLES_H */\n")
    with open(path, "w", encoding="ascii", newline="\n") as f:
        f.write("".join(out))
    print("wrote %s" % path)


if __name__ == "__main__":
    sys.exit(main())
