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
#          The include directories and the USE_DYNAREC
#          definitions are inherited from src/CMakeLists.txt, so these
#          targets see exactly what the cpu target sees.
#
# Authors: skiretic.
#
#          Copyright 2026 skiretic.
#

# The shared dependency tables plus every model that reads them. Both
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
)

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
# Register dependencies between two instructions, per model, held to the
# figure of a pair known to be right. Pass or fail.
# --------------------------------------------------------------------------
add_executable(timing_pairs_test timing_pairs_test.c
               ${TIMING_MODEL_SOURCES})
add_test(NAME timing-pairs COMMAND timing_pairs_test)

# These are console programs. CMAKE_MACOSX_BUNDLE is set for the emulator and
# would otherwise bury each one in its own .app.
get_property(timing_test_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
set_target_properties(${timing_test_targets} PROPERTIES MACOSX_BUNDLE FALSE)
