#
# 86Box    A hypervisor and IBM PC system emulator that specializes in
#          running old operating systems and software designed for IBM
#          PC systems and compatibles from 1981 through fairly recent
#          system designs based on the PCI bus.
#
#          This file is part of the 86Box distribution.
#
#          ctest driver for the throughput control.
#
#          k5_throughput_test and throughput_test replay the same corpus
#          through the same model over the same emitter, so every figure
#          they compute must be the same figure. If they disagree, the
#          shared replay in throughput_emit.c is driving them differently
#          and neither instrument's numbers mean what they say.
#
#          Only the main table is compared, and only its first 57 columns,
#          which is the form name and the figures. Past that the two print
#          different verdict columns on purpose: the K5's own test reads
#          that model's coverage counters and withholds the row charged to
#          the undocumented placeholder, and this harness has no counter to
#          read, so it scores that row and exits non-zero on it. Neither
#          exit status is the check here; both are checked by their own
#          ctest entries.
#
#          Expects K5_EXE and ANY_EXE on the command line.
#
# Authors: skiretic.
#
#          Copyright 2026 skiretic.
#

if(NOT K5_EXE OR NOT ANY_EXE)
    message(FATAL_ERROR "check_throughput_control.cmake needs -D K5_EXE= and -D ANY_EXE=")
endif()

# The main table is what sits between the first and the second rule line.
# Each row is cut to the 57 columns both instruments print identically.
function(main_table out_var text)
    set(semi "@@86BOX_SEMICOLON@@")
    string(REPLACE ";" "${semi}" text "${text}")
    string(REPLACE "\n" ";" text "${text}")
    set(rules 0)
    set(rows "")
    foreach(line IN LISTS text)
        string(REPLACE "${semi}" ";" line "${line}")
        if(line MATCHES "^-+$")
            math(EXPR rules "${rules} + 1")
        elseif(rules EQUAL 1)
            string(LENGTH "${line}" len)
            if(len GREATER 57)
                string(SUBSTRING "${line}" 0 57 line)
            endif()
            list(APPEND rows "${line}")
        endif()
    endforeach()
    set(${out_var} "${rows}" PARENT_SCOPE)
endfunction()

execute_process(COMMAND "${K5_EXE}" OUTPUT_VARIABLE k5_out)
execute_process(COMMAND "${ANY_EXE}" k5 OUTPUT_VARIABLE any_out ERROR_VARIABLE any_err)

main_table(k5_rows "${k5_out}")
main_table(any_rows "${any_out}")

list(LENGTH k5_rows k5_len)
list(LENGTH any_rows any_len)

if(k5_len EQUAL 0)
    message(FATAL_ERROR "k5_throughput_test printed no main table")
endif()

set(disagree "")

if(NOT k5_len EQUAL any_len)
    string(APPEND disagree
        "  the K5's own test prints ${k5_len} forms and the model-agnostic one ${any_len}\n")
else()
    math(EXPR last "${k5_len} - 1")
    foreach(i RANGE 0 ${last})
        list(GET k5_rows ${i} a)
        list(GET any_rows ${i} b)
        if(NOT a STREQUAL b)
            string(APPEND disagree "  k5-throughput: ${a}\n  throughput:    ${b}\n")
        endif()
    endforeach()
endif()

if(disagree STREQUAL "")
    message(STATUS "the two instruments compute the same figure for all ${k5_len} forms")
else()
    message("${disagree}")
    message(FATAL_ERROR
        "the two instruments disagree about the K5, which means the shared "
        "replay in throughput_emit.c does not drive them the same way.")
endif()
