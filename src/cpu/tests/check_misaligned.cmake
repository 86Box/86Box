#
# 86Box    A hypervisor and IBM PC system emulator that specializes in
#          running old operating systems and software designed for IBM
#          PC systems and compatibles from 1981 through fairly recent
#          system designs based on the PCI bus.
#
#          This file is part of the 86Box distribution.
#
#          The AMD-K5's misaligned-access charge, read from cpu.c.
#
#          cpu_set() gives every processor class its timing_misaligned,
#          which mem.c and both recompiler backends subtract once per
#          misaligned access. The K5 Technical Reference (18524C, p.1-2)
#          lists a "Single-cycle misalignment penalty", and the K5's case
#          must charge 1. No instrument links cpu.c, so this reads the
#          source: the K5 case sets it exactly once, to 1. It checks the
#          figure, not a run.
#
#          Inside FNSAVE, FRSTOR, FNSTENV and FLDENV the charge is
#          timing_misaligned_x87_state instead: cpu_set() copies it from
#          timing_misaligned for every processor, then sets it to 0 for the
#          two K5 types only, and nowhere else in cpu.c. The copy follows
#          the last assignment of timing_misaligned in cpu_set(), after the
#          per-CPU switch, and the K5 override follows the copy.
#
#          Expects CPU_C on the command line.
#
# Authors: skiretic.
#
#          Copyright 2026 skiretic.
#

if(NOT CPU_C)
    message(FATAL_ERROR "check_misaligned.cmake needs -D CPU_C=")
endif()

file(READ "${CPU_C}" src)

# The K5 case in cpu_set(): of the switches with a K5 label, the one whose
# K5 case, from its label to the first break, sets timing_misaligned.
set(k5_set "")
set(rest "${src}")
string(FIND "${rest}" "case CPU_K5:" k5_start)
if(k5_start EQUAL -1)
    message(FATAL_ERROR "no K5 case in ${CPU_C}")
endif()
while(NOT k5_start EQUAL -1)
    string(SUBSTRING "${rest}" ${k5_start} -1 rest)
    string(FIND "${rest}" "break;" k5_end)
    string(SUBSTRING "${rest}" 0 ${k5_end} k5_case)
    string(REGEX MATCHALL "timing_misaligned[ \t]*=[ \t]*[0-9]+" found "${k5_case}")
    list(APPEND k5_set ${found})
    string(SUBSTRING "${rest}" 1 -1 rest)
    string(FIND "${rest}" "case CPU_K5:" k5_start)
endwhile()
list(LENGTH k5_set k5_count)
if(NOT k5_count EQUAL 1)
    message(FATAL_ERROR "the K5 cases set timing_misaligned ${k5_count} times, want once")
endif()
string(REGEX REPLACE ".*=[ \t]*" "" k5_value "${k5_set}")
message(STATUS "AMD-K5: timing_misaligned = ${k5_value} (want 1, TRM 18524C p.1-2)")

if(NOT k5_value EQUAL 1)
    message(FATAL_ERROR "FAIL")
endif()

# A semicolon would split a match into two list items: none in what is matched.
string(REPLACE ";" "," body "${src}")
string(REGEX MATCHALL "[^A-Za-z0-9_]timing_misaligned_x87_state[ \t]*=[ \t]*[A-Za-z0-9_]+" x87_state_set "${body}")
list(LENGTH x87_state_set x87_state_count)
string(REGEX MATCHALL "[^A-Za-z0-9_]timing_misaligned_x87_state[ \t]*=[ \t]*timing_misaligned[^A-Za-z0-9_]" x87_state_copy "${body}")
list(LENGTH x87_state_copy x87_state_copy_count)
string(REGEX MATCHALL "\\(cpu_s->cpu_type == CPU_K5\\) \\|\\| \\(cpu_s->cpu_type == CPU_5K86\\)\\)[ \t\r\n]*timing_misaligned_x87_state[ \t]*=[ \t]*0[^A-Za-z0-9_x]" x87_state_k5 "${body}")
list(LENGTH x87_state_k5 x87_state_k5_count)
message(STATUS "timing_misaligned_x87_state: ${x87_state_count} assignment(s), ${x87_state_copy_count} copy of timing_misaligned, ${x87_state_k5_count} K5-only 0 (want 2, 1, 1)")
if(NOT x87_state_count EQUAL 2 OR NOT x87_state_copy_count EQUAL 1 OR NOT x87_state_k5_count EQUAL 1)
    message(FATAL_ERROR "FAIL")
endif()

# Where they are. cpu_set() runs from its definition to the first closing
# brace in column 0; the switch ends with its unknown-type fatal().
string(REGEX REPLACE "timing_misaligned[ \t]+=" "timing_misaligned =" norm "${body}")
string(REGEX REPLACE "timing_misaligned_x87_state[ \t]+=[ \t]+" "timing_misaligned_x87_state = " norm "${norm}")
string(FIND "${norm}" "\ncpu_set(void)" set_start)
string(SUBSTRING "${norm}" ${set_start} -1 set_body)
string(FIND "${set_body}" "\n}\n" set_len)
string(SUBSTRING "${set_body}" 0 ${set_len} set_body)
string(FIND "${set_body}" "timing_misaligned =" last_set REVERSE)
string(FIND "${set_body}" "cpu_set : unknown CPU type" switch_end)
string(FIND "${set_body}" "timing_misaligned_x87_state = timing_misaligned," copy_at)
string(FIND "${set_body}" "timing_misaligned_x87_state = 0," k5_at)
message(STATUS "in cpu_set(): last timing_misaligned = at ${last_set}, switch default at ${switch_end}, copy at ${copy_at}, K5 0 at ${k5_at}")
if(set_start EQUAL -1 OR last_set EQUAL -1 OR switch_end EQUAL -1 OR copy_at EQUAL -1 OR k5_at EQUAL -1
   OR NOT copy_at GREATER last_set OR NOT copy_at GREATER switch_end OR NOT k5_at GREATER copy_at)
    message(FATAL_ERROR "FAIL: the copy must follow the switch and every timing_misaligned assignment, the K5 0 the copy")
endif()
message(STATUS "PASS")
