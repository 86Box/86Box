#
# 86Box    A hypervisor and IBM PC system emulator that specializes in
#          running old operating systems and software designed for IBM
#          PC systems and compatibles from 1981 through fairly recent
#          system designs based on the PCI bus.
#
#          This file is part of the 86Box distribution.
#
#          CMake build script for the headless CPU timing instruments.
#
#          These link no emulator object and open no window. Each one
#          compiles the timing models directly and drives their
#          codegen_timing_t entry points -- the same calls the recompiler
#          makes -- so the evidence behind a timing change can be run with
#          ctest rather than read out of a shell script.
#
#          Off by default. Build with -D TIMING_TESTS=ON and run `ctest`
#          from the build directory.
#
#          The K5's generated headers (its instruction tables and the two
#          expected-value tables) come from the generators and the raw
#          inputs in k5/; k5-generated regenerates them when Python 3 is
#          found and fails unless they are the committed bytes.
#
#          The include directories and the USE_DYNAREC
#          definitions are inherited from src/CMakeLists.txt, so these
#          targets see exactly what the cpu target sees.
#
# Authors: skiretic.
#
#          Copyright 2026 skiretic.
#

# The shared dependency tables plus every model that reads them. Three
# instruments cover all of them at once, so they are built once here.
set(TIMING_MODEL_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/../codegen_timing_common.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../codegen_timing_486.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../codegen_timing_686.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../codegen_timing_k6.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../codegen_timing_p6.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../codegen_timing_pentium.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../codegen_timing_winchip.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../codegen_timing_winchip2.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../codegen_timing_xdeps.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../x87_timings.c
)

set(K5_MODEL_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/../codegen_timing_k5.c)
set(TIMING_COMMON_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/../codegen_timing_common.c
                         ${CMAKE_CURRENT_SOURCE_DIR}/../codegen_timing_xdeps.c)

# --------------------------------------------------------------------------
# Characterization: every model in the tree over a fixed corpus, diffed
# against the committed baseline. No right answer, so a diff is reported and
# has to be read; what it DOES assert is that a model's jump_cycles() hook
# restores everything it flushed.
# --------------------------------------------------------------------------
add_executable(timing_regression timing_regression.c ${TIMING_MODEL_SOURCES})

add_test(NAME timing-regression
         COMMAND ${CMAKE_COMMAND}
                 -D EXE=$<TARGET_FILE:timing_regression>
                 -D BASELINE=${CMAKE_CURRENT_SOURCE_DIR}/timing-baseline.csv
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/check_timing_baseline.cmake)

# --------------------------------------------------------------------------
# The model-agnostic InstLatx64 harness. Its expected-value headers are
# generated per family and none is committed, so what runs here is the K5
# control: the same corpus through this harness and through the K5's own,
# which must produce the same figure for every form.
# --------------------------------------------------------------------------
add_executable(throughput_test throughput_test.c throughput_emit.c
               ${TIMING_MODEL_SOURCES} ${K5_MODEL_SOURCE})

# --------------------------------------------------------------------------
# Register dependencies between two instructions, per model, held to the
# figure of a pair known to be right. Pass or fail.
# --------------------------------------------------------------------------
add_executable(timing_pairs_test timing_pairs_test.c
               ${TIMING_MODEL_SOURCES} ${K5_MODEL_SOURCE})
add_test(NAME timing-pairs COMMAND timing_pairs_test)

# --------------------------------------------------------------------------
# The Pentium's divides, whose clocks depend on the x87 precision control,
# held to the manual's figures, and FBLD and FRNDINT to measured ones. Pass
# or fail.
# --------------------------------------------------------------------------
add_executable(pentium_fdiv_test pentium_fdiv_test.c ${TIMING_COMMON_SOURCE}
               ${CMAKE_CURRENT_SOURCE_DIR}/../codegen_timing_pentium.c)
add_test(NAME pentium-fdiv COMMAND pentium_fdiv_test)

# The same for the processors of the other models.
add_executable(fdiv_precision_test fdiv_precision_test.c
               ${TIMING_MODEL_SOURCES} ${K5_MODEL_SOURCE})
add_test(NAME fdiv-precision COMMAND fdiv_precision_test)

# --------------------------------------------------------------------------
# What the interpreter's MOV to CR0 and CR3 charge on top of the MOV's own
# clocks. Pass or fail.
# --------------------------------------------------------------------------
add_executable(mov_cr_clocks_test mov_cr_clocks_test.c)
add_test(NAME mov-cr-clocks COMMAND mov_cr_clocks_test)

# --------------------------------------------------------------------------
# MMX on the Pentium MMX: pairs, waits, EMMS and the change between x87 and
# MMX instructions, held to clocks measured on the chip. Pass or fail.
# --------------------------------------------------------------------------
add_executable(pentium_mmx_test pentium_mmx_test.c ${TIMING_COMMON_SOURCE}
               ${CMAKE_CURRENT_SOURCE_DIR}/../codegen_timing_pentium.c)
add_test(NAME pentium-mmx COMMAND pentium_mmx_test)

# --------------------------------------------------------------------------
# AMD-K5 scheduler instruments. Each compiles its own copy of the model
# because it needs the trace or the coverage counters built in, and the
# emulator's cgt object must not carry either.
# --------------------------------------------------------------------------

# Two of these, k5-table-2-2 and k5-silicon, are scored rather than
# passed: the model reproduces part of their corpus and the rows it does
# not are open defects, so a raw exit status is red on a clean tree and
# says nothing about whether the change under review moved anything.
# They are held to the committed figure in timing-scores.txt instead, in
# either direction.
set(SCORES ${CMAKE_CURRENT_SOURCE_DIR}/timing-scores.txt)
set(CHECK_SCORE ${CMAKE_CURRENT_SOURCE_DIR}/check_score.cmake)

# Publication 20007D/0 table 2-2, cell by cell.
add_executable(k5_table_2_2_test k5_table_2_2_test.c
               ${K5_MODEL_SOURCE} ${TIMING_COMMON_SOURCE})
target_compile_definitions(k5_table_2_2_test PRIVATE K5_TIMING_TRACE)
add_test(NAME k5-table-2-2
         COMMAND ${CMAKE_COMMAND}
                 -D EXE=$<TARGET_FILE:k5_table_2_2_test>
                 -D NAME=k5-table-2-2 -D SCORES=${SCORES} -P ${CHECK_SCORE})

# InstLatx64's measurements on physical K5 silicon, form by form.
add_executable(k5_throughput_test k5_throughput_test.c throughput_emit.c
               ${K5_MODEL_SOURCE} ${TIMING_COMMON_SOURCE})
target_compile_definitions(k5_throughput_test PRIVATE K5_TIMING_COVERAGE)
add_test(NAME k5-throughput COMMAND k5_throughput_test)

# The disks that ran on a physical PR133, replayed as the disk harness
# replayed them.
add_executable(k5_silicon_test k5_silicon_test.c
               k5_silicon_disk5.c k5_silicon_disk7.c
               ${K5_MODEL_SOURCE} ${TIMING_COMMON_SOURCE})
target_compile_definitions(k5_silicon_test PRIVATE K5_TIMING_COVERAGE)
add_test(NAME k5-silicon
         COMMAND ${CMAKE_COMMAND}
                 -D EXE=$<TARGET_FILE:k5_silicon_test>
                 -D NAME=k5-silicon -D SCORES=${SCORES} -P ${CHECK_SCORE})

# The only two branch cycle figures AMD states anywhere.
add_executable(k5_branch_test k5_branch_test.c
               ${K5_MODEL_SOURCE} ${TIMING_COMMON_SOURCE})
target_compile_definitions(k5_branch_test PRIVATE K5_TIMING_TRACE)
add_test(NAME k5-branch COMMAND k5_branch_test)

# The branch prediction tags across an unrolled loop's replayed pass,
# through the model's save and load hooks as the recompiler drives them.
add_executable(k5_unroll_test k5_unroll_test.c
               ${K5_MODEL_SOURCE} ${TIMING_COMMON_SOURCE})
add_test(NAME k5-unroll-replay COMMAND k5_unroll_test)

# The recompiler's REP MOVS / REP STOS handlers, per processor. It
# compiles codegen_ops_rep.c in and defines what that file reaches
# outside it in a Release or Debug build, so those link with no
# dead-code stripping on any linker.
add_executable(k5_rep_compile_test k5_rep_compile_test.c)
add_test(NAME k5-rep-compile COMMAND k5_rep_compile_test)
set_tests_properties(k5-rep-compile PROPERTIES SKIP_RETURN_CODE 77)

# The operand bytes the K5 prices by value stay code in a block that reads
# its immediates from RAM, so their rewrite compiles the block again; no
# other model's do. Built like k5-rep-compile, around codegen_ops_mov.c.
add_executable(k5_priced_operands_test k5_priced_operands_test.c
               ${K5_MODEL_SOURCE} ${TIMING_COMMON_SOURCE}
               ${CMAKE_CURRENT_SOURCE_DIR}/../codegen_timing_486.c
               ${CMAKE_CURRENT_SOURCE_DIR}/../codegen_timing_pentium.c
               ${CMAKE_CURRENT_SOURCE_DIR}/../x87_timings.c)
add_test(NAME k5-priced-operands COMMAND k5_priced_operands_test)

# The K5's misaligned-access charge in cpu.c, against the book.
add_test(NAME k5-misaligned
         COMMAND ${CMAKE_COMMAND}
                 -D CPU_C=${CMAKE_CURRENT_SOURCE_DIR}/../cpu.c
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/check_misaligned.cmake)

# The misaligned-access charge inside FNSAVE, FRSTOR, FNSTENV and FLDENV,
# per processor: none on the K5, every other class's own as before. It
# includes x87_ops.h, whose opcode tables reach every x87 op, so it links
# the SoftFloat library and defines the rest of what those reach.
add_executable(k5_x87_state_test k5_x87_state_test.c)
target_link_libraries(k5_x87_state_test softfloat3e)
add_test(NAME k5-x87-state COMMAND k5_x87_state_test)

# The control tying the two throughput instruments together. Their exit
# statuses differ on purpose -- the K5's own test reads that model's
# coverage counters and withholds the row charged to the undocumented
# placeholder, and the model-agnostic one has no counter to read -- so
# the figures are the check, not the status.
add_test(NAME throughput-control
         COMMAND ${CMAKE_COMMAND}
                 -D K5_EXE=$<TARGET_FILE:k5_throughput_test>
                 -D ANY_EXE=$<TARGET_FILE:throughput_test>
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/check_throughput_control.cmake)

# The generated K5 headers against their generators and inputs.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME k5-generated
             COMMAND ${CMAKE_COMMAND}
                     -D PYTHON=${Python3_EXECUTABLE}
                     -D GEN_DIR=${CMAKE_CURRENT_SOURCE_DIR}/k5
                     -D CPU_DIR=${CMAKE_CURRENT_SOURCE_DIR}/..
                     -D OUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/k5-generated
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/check_generated.cmake)
endif()

# These are console programs. CMAKE_MACOSX_BUNDLE is set for the emulator and
# would otherwise bury each one in its own .app.
get_property(timing_test_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
set_target_properties(${timing_test_targets} PROPERTIES MACOSX_BUNDLE FALSE)
