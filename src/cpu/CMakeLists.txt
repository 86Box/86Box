#
# 86Box    A hypervisor and IBM PC system emulator that specializes in
#          running old operating systems and software designed for IBM
#          PC systems and compatibles from 1981 through fairly recent
#          system designs based on the PCI bus.
#
#          This file is part of the 86Box distribution.
#
#          CMake build script.
#
# Authors: David Hrdlička, <hrdlickadavid@outlook.com>
#          Jasmine Iwanek, <jriwanek@gmail.com>
#
#          Copyright 2020-2021 David Hrdlička.
#          Copyright 2024      Jasmine Iwanek.
#

add_library(cpu OBJECT
    cpu.c
    cpu_lapic.c
    cpu_table.c
    fpu.c x86.c
    808x.c
    808x_common.c
    vx0.c
    vx0_biu.c
    i8080.c
    xtce_86box.c
    xtce_core.cpp
    xtce/intel/microcode_tables.cpp
    xtce/nec/microcode_tables.cpp
    xtce/nec/GeneratedCpu.cpp
    386.c
    pc98_wait.c
    386_common.c
    386_dynarec.c
    cache_as_ram.c
    x86_ops_mmx.c
    x86seg_common.c
    x86seg.c
    x86seg_2386.c
    x87.c
    x87_ferr.c
    x87_fdiv.c
    weitek3167.c
    x87_timings.c
)

# The XTCE-Blue cores (src/cpu/xtce) are C++20.
target_compile_features(cpu PRIVATE cxx_std_20)

# The x87 emulation computes in host doubles and relies on each operation being
# rounded on its own (and on fma() only where it asks for one): no contraction of
# a*b+c into fused multiply-adds. GCC contracts by default in the GNU C dialect
# CMake selects, Clang within an expression, and ARM64 and x86-64 with FMA have
# the instruction, so results could otherwise differ between hosts and compilers.
# MSVC (Visual Studio 2022 and later) contracts only with /fp:contract; clang-cl
# contracts as clang does.
if(NOT MSVC)
    target_compile_options(cpu PRIVATE -ffp-contract=off)
elseif(CMAKE_C_COMPILER_ID STREQUAL "Clang")
    target_compile_options(cpu PRIVATE /clang:-ffp-contract=off)
endif()
target_include_directories(cpu PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/xtce)

if(DYNAREC)
    target_sources(cpu PRIVATE 386_dynarec_ops.c)

    add_library(cgt OBJECT
        codegen_timing_486.c
        codegen_timing_686.c
        codegen_timing_common.c
        codegen_timing_k5.c
        codegen_timing_k6.c
        codegen_timing_pentium.c
        codegen_timing_p6.c
        codegen_timing_winchip.c
        codegen_timing_winchip2.c
        codegen_timing_xdeps.c
    )
endif()

if(TIMING_TESTS)
    add_subdirectory(tests)
endif()

add_subdirectory(softfloat3e)
target_link_libraries(86Box softfloat3e)
