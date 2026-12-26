# SPDX-License-Identifier: GPL-2.0-or-later
# RDV2X Stage 1: standalone evidence-driven CPU foundation.
cmake_minimum_required(VERSION 3.16)
project(rdv2x C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(RDV2X_SOURCES
    src/evidence/claims.c
    src/bus/fifo.c
    src/bus/address_space.c
    src/board/device.c
    src/board/board_bus.c
    src/board/vrd_board_jit.c
    src/board/vga_compat.c
    dynarec/src/frontend/decode.c
    dynarec/src/frontend/ir_build.c
    dynarec/src/frontend/ir_opt.c
    dynarec/src/core/cpu.c
    dynarec/src/core/smc.c
    dynarec/src/core/cache.c
    dynarec/src/core/jit.c
    dynarec/src/core/pipeline_codegen.c
    dynarec/src/core/vrd_no_emu.c
    dynarec/src/backend/x86_64/x64_codegen.c
    dynarec/src/backend/arm64/a64_codegen.c
    src/display/native_crtc.c
    src/display/native_cursor.c
    src/risc/decode.c
    src/risc/disassemble.c
    src/risc/register_file.c
    src/risc/hazard.c
    src/risc/seed_rom.c
    src/risc/boot_rom.c
    src/risc/pixel_registers.c
    src/risc/alu.c
    src/risc/special_alu.c
    src/risc/memory_ops.c
    src/risc/timing.c
    src/risc/profile.c
    src/risc/clock_profile.c
    src/risc/pipeline.c
    src/graphics/packet.c
    src/graphics/engine.c
    src/graphics/execute.c
    src/graphics/step.c
    src/graphics/draw.c
    src/graphics/fill.c
    src/graphics/triangle.c
    src/graphics/software.c
    src/graphics/software_triangle.c
    src/graphics/software_draw.c
    src/graphics/software_pixel.c
    src/graphics/software_pixel_jit.c
    src/graphics/software_perspective.c
    src/memory_controller/memctl.c
    src/memory_controller/fabric.c
    src/dma/engine.c
    src/pci/config.c
    ../../vid_vpx3225d.c
    src/debug/trace.c
)
add_library(rdv2x STATIC ${RDV2X_SOURCES})
option(RDV2X_THREADED_PIXELS "Run eligible Vérité rendering on host workers" ON)
if(RDV2X_THREADED_PIXELS OR UNIX)
    find_package(Threads REQUIRED)
    target_link_libraries(rdv2x PRIVATE Threads::Threads)
endif()
if(RDV2X_THREADED_PIXELS)
    enable_language(CXX)
    target_sources(rdv2x PRIVATE src/graphics/software_pixel_batch.c src/graphics/software_pixel_worker.cpp
                                src/display/native_scanout.c)
    target_compile_features(rdv2x PRIVATE cxx_std_11)
    target_compile_definitions(rdv2x PUBLIC RDV2X_THREADED_PIXELS)
endif()
target_include_directories(rdv2x PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../include
    ${CMAKE_CURRENT_SOURCE_DIR}/dynarec/include
    ${CMAKE_CURRENT_SOURCE_DIR}/dynarec/src
)
if(MSVC)
    target_compile_options(rdv2x PRIVATE /W4)
else()
    target_compile_options(rdv2x PRIVATE -Wall -Wextra -Wpedantic -Wshadow)
endif()
include(CTest)
get_filename_component(RDV2X_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)
set(RDV2X_TOOLS_DIR "${RDV2X_REPO_ROOT}/tools/rendition")
set(RDV2X_SCRIPTS_DIR "${RDV2X_REPO_ROOT}/scripts/rendition")
add_executable(rdv2x_uc_conformance "${RDV2X_TOOLS_DIR}/rdv2x_uc_conformance.c" "${RDV2X_TOOLS_DIR}/rdv2x_uc_elf.c")
target_link_libraries(rdv2x_uc_conformance PRIVATE rdv2x)
if(BUILD_TESTING)
    add_executable(rdv2x_vpx3225d_tests tests/test_vpx3225d.c)
    target_link_libraries(rdv2x_vpx3225d_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_vpx3225d COMMAND rdv2x_vpx3225d_tests)

    add_executable(rdv2x_host_fifo_backpressure_tests tests/test_host_fifo_backpressure.c)
    target_link_libraries(rdv2x_host_fifo_backpressure_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_host_fifo_backpressure COMMAND rdv2x_host_fifo_backpressure_tests)
    add_executable(rdv2x_uc_elf_tests tests/test_uc_elf.c "${RDV2X_TOOLS_DIR}/rdv2x_uc_elf.c")
    target_include_directories(rdv2x_uc_elf_tests PRIVATE "${RDV2X_TOOLS_DIR}")
    target_link_libraries(rdv2x_uc_elf_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_uc_elf COMMAND rdv2x_uc_elf_tests)
    add_executable(rdv2x_software_draw_tests tests/test_software_draw.c)
    target_link_libraries(rdv2x_software_draw_tests PRIVATE rdv2x)
    if(UNIX)
        target_link_libraries(rdv2x_software_draw_tests PRIVATE Threads::Threads)
    endif()
    add_test(NAME rdv2x_software_draw COMMAND rdv2x_software_draw_tests)
    add_executable(rdv2x_boot_rom_tests tests/test_boot_rom.c)
    target_link_libraries(rdv2x_boot_rom_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_boot_rom COMMAND rdv2x_boot_rom_tests)
    add_executable(rdv2x_creative_flash_tests tests/test_creative_flash.c)
    target_link_libraries(rdv2x_creative_flash_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_creative_flash COMMAND rdv2x_creative_flash_tests)
    add_executable(rdv2x_pixel_registers_tests tests/test_pixel_registers.c)
    target_link_libraries(rdv2x_pixel_registers_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_pixel_registers COMMAND rdv2x_pixel_registers_tests)
    add_executable(rdv2x_control_flow_tests tests/test_control_flow.c)
    target_link_libraries(rdv2x_control_flow_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_control_flow COMMAND rdv2x_control_flow_tests)
    add_executable(rdv2x_clock_profile_tests tests/test_clock_profile.c)
    target_link_libraries(rdv2x_clock_profile_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_clock_profile COMMAND rdv2x_clock_profile_tests)
    add_executable(rdv2x_software_graphics_tests tests/test_software_graphics.c)
    target_link_libraries(rdv2x_software_graphics_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_software_graphics COMMAND rdv2x_software_graphics_tests)
    add_executable(rdv2x_dynarec_board_tests tests/test_dynarec_board.c "${RDV2X_TOOLS_DIR}/rdv2x_uc_elf.c")
    target_include_directories(rdv2x_dynarec_board_tests PRIVATE "${RDV2X_TOOLS_DIR}")
    target_link_libraries(rdv2x_dynarec_board_tests PRIVATE rdv2x)
    set(RDV2X_BUNDLED_TEST_ROM "${RDV2X_REPO_ROOT}/roms/video/rendition/v2200.bin")
    if(EXISTS "${RDV2X_BUNDLED_TEST_ROM}")
        target_compile_definitions(rdv2x_dynarec_board_tests PRIVATE
            RDV2X_BUNDLED_TEST_ROM="${RDV2X_BUNDLED_TEST_ROM}")
    endif()
    add_test(NAME rdv2x_dynarec_board COMMAND rdv2x_dynarec_board_tests)
endif()
if(BUILD_TESTING)
    add_executable(rdv2x_bankselect_bios_tests tests/test_bankselect_bios.c)
    target_link_libraries(rdv2x_bankselect_bios_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_bankselect_bios COMMAND rdv2x_bankselect_bios_tests)
endif()
if(BUILD_TESTING)
    add_executable(rdv2x_vram_endian_tests tests/test_vram_endian.c)
    target_link_libraries(rdv2x_vram_endian_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_vram_endian COMMAND rdv2x_vram_endian_tests)
endif()
if(BUILD_TESTING)
    add_executable(rdv2x_native_video_extended_tests tests/test_native_video_extended.c)
    target_link_libraries(rdv2x_native_video_extended_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_native_video_extended COMMAND rdv2x_native_video_extended_tests)
endif()
if(BUILD_TESTING)
    add_executable(rdv2x_tests tests/test_risc.c)
    target_link_libraries(rdv2x_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_stage1 COMMAND rdv2x_tests)
    add_executable(rdv2x_stage1b1_tests tests/test_stage1b1.c)
    target_link_libraries(rdv2x_stage1b1_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_stage1b1 COMMAND rdv2x_stage1b1_tests)
    add_executable(rdv2x_stage1b2_tests tests/test_stage1b2.c)
    target_link_libraries(rdv2x_stage1b2_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_stage1b2 COMMAND rdv2x_stage1b2_tests)
    add_executable(rdv2x_stage1b3_tests tests/test_stage1b3.c)
    target_link_libraries(rdv2x_stage1b3_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_stage1b3 COMMAND rdv2x_stage1b3_tests)
    add_executable(rdv2x_stage1b4_tests tests/test_stage1b4.c)
    target_link_libraries(rdv2x_stage1b4_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_stage1b4 COMMAND rdv2x_stage1b4_tests)
    add_executable(rdv2x_native_crtc_tests tests/test_native_crtc.c)
    target_link_libraries(rdv2x_native_crtc_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_native_crtc COMMAND rdv2x_native_crtc_tests)
    add_executable(rdv2x_stage2c_vga_tests tests/test_stage2c_vga.c)
    target_link_libraries(rdv2x_stage2c_vga_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_stage2c_vga COMMAND rdv2x_stage2c_vga_tests)
    add_executable(rdv2x_stage2b_tests tests/test_stage2b.c)
    target_link_libraries(rdv2x_stage2b_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_stage2b COMMAND rdv2x_stage2b_tests)
    add_executable(rdv2x_memory_fabric_tests tests/test_memory_fabric.c)
    target_link_libraries(rdv2x_memory_fabric_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_memory_fabric COMMAND rdv2x_memory_fabric_tests)
    add_executable(rdv2x_rendition_reference_tests tests/test_rendition_reference.c)
    target_link_libraries(rdv2x_rendition_reference_tests PRIVATE rdv2x)
    add_test(NAME rdv2x_cache_and_debug_sequences COMMAND rdv2x_rendition_reference_tests)
    set(RDV2X_RENDITION_REFERENCE_ARCHIVE "" CACHE FILEPATH "Optional original CTRL3221.ZIP")
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        if(RDV2X_RENDITION_REFERENCE_ARCHIVE)
            add_test(NAME rdv2x_original_csrisc
                     COMMAND "${Python3_EXECUTABLE}"
                             "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_rendition_reference.py"
                             "${RDV2X_RENDITION_REFERENCE_ARCHIVE}"
                             "$<TARGET_FILE:rdv2x_rendition_reference_tests>"
                             "${CMAKE_CURRENT_SOURCE_DIR}/src/risc/decode.c")
        endif()
        add_test(NAME rdv2x_evidence
                 COMMAND "${Python3_EXECUTABLE}" "${RDV2X_SCRIPTS_DIR}/verify_evidence.py")
        add_test(NAME rdv2x_seed_generator
                 COMMAND "${Python3_EXECUTABLE}" "${RDV2X_SCRIPTS_DIR}/test_generate_seed_rom.py")
    endif()
endif()

# Optional source-oriented single-clock trace utility (not GPU integration).
option(RDV2X_BUILD_JIT_PROFILE "Build the native RISC and SMC benchmark" OFF)
if(RDV2X_BUILD_JIT_PROFILE)
    add_executable(rdv2x_jit_profile "${RDV2X_TOOLS_DIR}/rdv2x_jit_profile.c")
    target_link_libraries(rdv2x_jit_profile PRIVATE rdv2x)
endif()

option(RDV2X_BUILD_TRACE_TOOL "Build raw BE32 RISC timing CSV explorer" OFF)
if(RDV2X_BUILD_TRACE_TOOL)
    add_executable(rdv2x_trace "${RDV2X_TOOLS_DIR}/rdv2x_trace.c")
    target_include_directories(rdv2x_trace PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/risc")
    target_link_libraries(rdv2x_trace PRIVATE rdv2x)
    if(BUILD_TESTING)
        add_test(NAME rdv2x_raw_trace_smoke
          COMMAND rdv2x_trace --raw ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/add_halt_be32.bin
                              --cycles 100 --fetch-wait 2 --data-wait 3)
    endif()
endif()

# RDV-EVID-058: compile the real 86Box-facing VGA adapter when the library
# lives inside a checkout. This is an object-only integration check, NOT
# a linked or BIOS-boot-tested 86Box application.
option(RDV2X_HOST_BRIDGE_SYNTAX "Compile experimental adapter against 86Box headers" ON)
if(RDV2X_HOST_BRIDGE_SYNTAX AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../../include/86box/vid_svga.h")
    add_library(rdv2x_host_bridge_check OBJECT src/board/86box_bridge.c)
    if(RDV2X_THREADED_PIXELS)
        target_compile_definitions(rdv2x_host_bridge_check PRIVATE RDV2X_THREADED_PIXELS)
    endif()
    target_include_directories(rdv2x_host_bridge_check PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../..")
    # 86Box's own headers may have permissive conversion warnings; suppress
    # those headers only, without suppressing diagnostics for our C file.
    target_include_directories(rdv2x_host_bridge_check SYSTEM PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../include")
    if(MSVC)
        target_compile_options(rdv2x_host_bridge_check PRIVATE /W4)
    else()
        target_compile_options(rdv2x_host_bridge_check PRIVATE -Wall -Wextra -Wshadow -Wconversion -Werror)
    endif()
endif()

# RDV-EVID-059: test the actual 86Box VGA CRTC implementation on supported
# toolchains, rather than substituting an invented register-state emulator.
# --gc-sections discards the unused standalone-device and platform entry points
# from 86Box vid_vga.c, leaving its real VGA port front-end under test.
if(BUILD_TESTING AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT MSVC AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../vid_vga.c")
    add_executable(rdv2x_real_86box_vga_crtc_tests
        tests/test_86box_vga_crtc.c
        "${CMAKE_CURRENT_SOURCE_DIR}/../../vid_vga.c")
    target_include_directories(rdv2x_real_86box_vga_crtc_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../.."
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../cpu")
    target_compile_options(rdv2x_real_86box_vga_crtc_tests PRIVATE
        -ffunction-sections -fdata-sections)
    target_link_options(rdv2x_real_86box_vga_crtc_tests PRIVATE
        -Wl,--gc-sections)
    add_test(NAME rdv2x_real_86box_vga_crtc
        COMMAND rdv2x_real_86box_vga_crtc_tests)
endif()

if(BUILD_TESTING AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../vid_vga.c")
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME rdv2x_86box_vga_bridge_guard
            COMMAND "${Python3_EXECUTABLE}"
                "${RDV2X_SCRIPTS_DIR}/test_86box_vga_bridge.py")
        add_test(NAME rdv2x_vga_log_diagnostics
            COMMAND "${Python3_EXECUTABLE}"
                "${RDV2X_SCRIPTS_DIR}/test_diagnose_vga_log.py")
    endif()
endif()

option(RDV2X_TRACE_LEGACY_VGA "Trace research VGA BIOS port programming" OFF)
if(RDV2X_TRACE_LEGACY_VGA AND TARGET rdv2x_host_bridge_check)
    target_compile_definitions(rdv2x_host_bridge_check PRIVATE RDV86_TRACE_LEGACY_VGA)
endif()

if(BUILD_TESTING)
    # The standalone tests evaluate operations inside assert(). Keep them active in Release.
    get_property(rdv2x_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
    foreach(rdv2x_target IN LISTS rdv2x_targets)
        if(rdv2x_target STREQUAL "rdv2x_tests" OR rdv2x_target MATCHES "_tests$")
            if(MSVC)
                target_compile_options(${rdv2x_target} PRIVATE /UNDEBUG)
            else()
                target_compile_options(${rdv2x_target} PRIVATE -UNDEBUG)
            endif()
        endif()
    endforeach()
endif()
