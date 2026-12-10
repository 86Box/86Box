#
# 86Box    A hypervisor and IBM PC system emulator that specializes in
#          running old operating systems and software designed for IBM
#          PC systems and compatibles from 1981 through fairly recent
#          system designs based on the PCI bus.
#
#          This file is part of the 86Box distribution.
#
#          ctest driver for the two scored AMD-K5 instruments.
#
#          k5_silicon_test and k5_table_2_2_test report how many rows of
#          their corpus the model reproduces. Neither reproduces all of it,
#          and the rows it does not are known open defects, so
#          their exit status is red on a clean tree and carries no
#          information about whether anything moved.
#
#          What carries that information is the score, and this compares it
#          against the committed figure in timing-scores.txt. A drop is a
#          regression. A rise is a result, and it fails too, because it has
#          to be committed alongside whatever produced it.
#
#          Expects EXE, NAME and SCORES on the command line.
#
# Authors: skiretic.
#
#          Copyright 2026 skiretic.
#

if(NOT EXE OR NOT NAME OR NOT SCORES)
    message(FATAL_ERROR "check_score.cmake needs -D EXE=, -D NAME= and -D SCORES=")
endif()

if(NAME STREQUAL "k5-silicon")
    set(pattern "([0-9]+) of ([0-9]+) rows land within")
elseif(NAME STREQUAL "k5-table-2-2")
    set(pattern "([0-9]+) of ([0-9]+) chart ROPs reproduced")
else()
    message(FATAL_ERROR "check_score.cmake does not know how to read ${NAME}")
endif()

execute_process(COMMAND "${EXE}" OUTPUT_VARIABLE output ERROR_VARIABLE errors)

if(NOT output MATCHES "${pattern}")
    message("${output}")
    message(FATAL_ERROR
        "${NAME} printed no score line. The instrument did not finish, or its "
        "summary wording changed and this driver's pattern went stale.")
endif()

set(landed ${CMAKE_MATCH_1})
set(total ${CMAKE_MATCH_2})

file(STRINGS "${SCORES}" lines REGEX "^${NAME}[ \t]")
list(LENGTH lines n)
if(NOT n EQUAL 1)
    message(FATAL_ERROR "${SCORES} does not carry exactly one line for ${NAME}")
endif()

list(GET lines 0 line)
if(NOT line MATCHES "^${NAME}[ \t]+([0-9]+)[ \t]+([0-9]+)")
    message(FATAL_ERROR "cannot read a score out of: ${line}")
endif()

set(want_landed ${CMAKE_MATCH_1})
set(want_total ${CMAKE_MATCH_2})

if(landed EQUAL want_landed AND total EQUAL want_total)
    message(STATUS "${NAME}: ${landed} of ${total}, as committed")
    return()
endif()

if(NOT total EQUAL want_total)
    message(FATAL_ERROR
        "${NAME} scored a corpus of ${total} rows and ${SCORES} says ${want_total}. "
        "The corpus itself changed; commit the new figure with it.")
endif()

if(landed LESS want_landed)
    message("${output}")
    math(EXPR lost "${want_landed} - ${landed}")
    message(FATAL_ERROR
        "${NAME} REGRESSED: ${landed} of ${total}, ${lost} fewer than the "
        "committed ${want_landed}. Every row it lost is named above.")
endif()

message("${output}")
math(EXPR gained "${landed} - ${want_landed}")
message(FATAL_ERROR
    "${NAME} improved to ${landed} of ${total}, ${gained} more than the "
    "committed ${want_landed}. That is a result, not a pass: update ${SCORES} "
    "in the same change as whatever produced it.")
