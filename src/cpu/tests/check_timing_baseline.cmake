#
# 86Box    A hypervisor and IBM PC system emulator that specializes in
#          running old operating systems and software designed for IBM
#          PC systems and compatibles from 1981 through fairly recent
#          system designs based on the PCI bus.
#
#          This file is part of the 86Box distribution.
#
#          ctest driver for the timing characterization harness.
#
#          Runs timing_regression and compares its output against the
#          committed baseline, skipping the first line, which carries the
#          run label and differs by design.
#
#          This is a characterization test, so a difference is NOT
#          automatically a defect -- the point of a dependency fix is that
#          cycle counts move. It fails on a difference anyway, because an
#          UNEXPLAINED difference is a defect, and a test that stays green
#          through one is worth nothing. When the change is understood and
#          wanted, refresh the baseline with
#          scripts/run-timing-tests.sh --accept and commit it alongside.
#
#          Expects EXE and BASELINE on the command line.
#
# Authors: skiretic.
#
#          Copyright 2026 skiretic.
#

if(NOT EXE OR NOT BASELINE)
    message(FATAL_ERROR "check_timing_baseline.cmake needs -D EXE= and -D BASELINE=")
endif()

# Split a blob into a list of lines without letting a semicolon in the text
# be read as a list separator.
function(split_lines out_var text)
    set(semi "@@86BOX_SEMICOLON@@")
    string(REPLACE ";" "${semi}" text "${text}")
    string(REPLACE "\n" ";" text "${text}")
    set(lines "")
    foreach(line IN LISTS text)
        string(REPLACE "${semi}" ";" line "${line}")
        list(APPEND lines "${line}")
    endforeach()
    set(${out_var} "${lines}" PARENT_SCOPE)
endfunction()

execute_process(COMMAND "${EXE}" current
                OUTPUT_VARIABLE current
                RESULT_VARIABLE rc)

if(NOT rc EQUAL 0)
    message(FATAL_ERROR
        "timing_regression exited ${rc}. A model's jump_cycles() hook did not "
        "restore everything it flushed, or the run did not finish; its own "
        "output above names the model and the block.")
endif()

file(READ "${BASELINE}" baseline)

split_lines(current_lines "${current}")
split_lines(baseline_lines "${baseline}")

list(POP_FRONT current_lines)
list(POP_FRONT baseline_lines)

list(LENGTH current_lines current_len)
list(LENGTH baseline_lines baseline_len)

set(changed "")

if(current_len GREATER baseline_len)
    set(len ${baseline_len})
else()
    set(len ${current_len})
endif()

math(EXPR last "${len} - 1")
foreach(i RANGE 0 ${last})
    list(GET current_lines ${i} c)
    list(GET baseline_lines ${i} b)
    if(NOT c STREQUAL b)
        string(APPEND changed "  baseline: ${b}\n  current:  ${c}\n")
    endif()
endforeach()

if(NOT current_len EQUAL baseline_len)
    string(APPEND changed
        "  the run has ${current_len} lines and the baseline has ${baseline_len}\n")
endif()

if(changed STREQUAL "")
    message(STATUS "no change against ${BASELINE}")
else()
    message("${changed}")
    message(FATAL_ERROR
        "the characterization output moved against ${BASELINE}.\n"
        "Read every line above. A difference is not automatically a failure, "
        "but an unexplained one is. When it is understood and wanted, re-run "
        "scripts/run-timing-tests.sh --accept and commit the new baseline in "
        "the same change as whatever moved the numbers.")
endif()
