# SPDX-License-Identifier: GPL-2.0-or-later
# RDV-EVID-000: opt-in to 86Box video object library.
# Opt-in research cards are registered only when RDV2X_REGISTER_RESEARCH_CARDS=ON.
# Not a verified accelerated graphics card or guest-tested native 3D renderer.
set(_rdv2x_root "${CMAKE_CURRENT_LIST_DIR}")
option(RDV2X_ALLOW_UNALIGNED_DMA "Allow unaligned Vérité DMA data transfers for compatibility" OFF)
if(RDV2X_ALLOW_UNALIGNED_DMA)
    set_property(SOURCE "${_rdv2x_root}/src/dma/engine.c"
        APPEND PROPERTY COMPILE_DEFINITIONS RDV2X_ALLOW_UNALIGNED_DMA)
endif()
option(RDV2X_THREADED_PIXELS "Run eligible Vérité rendering on host workers" OFF)
if(RDV2X_THREADED_PIXELS)
    find_package(Threads REQUIRED)
    target_sources(vid PRIVATE
        "${_rdv2x_root}/src/graphics/software_pixel_batch.c"
        "${_rdv2x_root}/src/graphics/software_pixel_worker.cpp"
        "${_rdv2x_root}/src/display/native_scanout.c")
    target_compile_definitions(vid PRIVATE RDV2X_THREADED_PIXELS)
    target_link_libraries(vid PRIVATE Threads::Threads)
endif()
if(APPLE)
    target_compile_definitions(vid PRIVATE RDV2X_86BOX_HOST)
endif()
target_sources(vid PRIVATE
    "${_rdv2x_root}/src/evidence/claims.c"
    "${_rdv2x_root}/src/bus/fifo.c"
    "${_rdv2x_root}/src/bus/address_space.c"
    "${_rdv2x_root}/src/board/device.c"
    "${_rdv2x_root}/src/board/board_bus.c"
    "${_rdv2x_root}/src/board/vrd_board_jit.c"
    "${_rdv2x_root}/src/board/vga_compat.c"
    "${_rdv2x_root}/dynarec/src/frontend/decode.c"
    "${_rdv2x_root}/dynarec/src/frontend/ir_build.c"
    "${_rdv2x_root}/dynarec/src/frontend/ir_opt.c"
    "${_rdv2x_root}/dynarec/src/core/cpu.c"
    "${_rdv2x_root}/dynarec/src/core/smc.c"
    "${_rdv2x_root}/dynarec/src/core/cache.c"
    "${_rdv2x_root}/dynarec/src/core/jit.c"
    "${_rdv2x_root}/dynarec/src/core/vrd_no_emu.c"
    "${_rdv2x_root}/dynarec/src/backend/x86_64/x64_codegen.c"
    "${_rdv2x_root}/dynarec/src/backend/arm64/a64_codegen.c"
    "${_rdv2x_root}/src/display/native_crtc.c"
    "${_rdv2x_root}/src/display/native_cursor.c"
    "${_rdv2x_root}/src/board/86box_bridge.c"
    "${_rdv2x_root}/src/risc/decode.c"
    "${_rdv2x_root}/src/risc/disassemble.c"
    "${_rdv2x_root}/src/risc/register_file.c"
    "${_rdv2x_root}/src/risc/hazard.c"
    "${_rdv2x_root}/src/risc/seed_rom.c"
    "${_rdv2x_root}/src/risc/boot_rom.c"
    "${_rdv2x_root}/src/risc/pixel_registers.c"
    "${_rdv2x_root}/src/risc/alu.c"
    "${_rdv2x_root}/src/risc/special_alu.c"
    "${_rdv2x_root}/src/risc/memory_ops.c"
    "${_rdv2x_root}/src/risc/timing.c"
    "${_rdv2x_root}/src/risc/clock_profile.c"
    "${_rdv2x_root}/src/risc/pipeline.c"
    "${_rdv2x_root}/src/graphics/packet.c"
    "${_rdv2x_root}/src/graphics/engine.c"
    "${_rdv2x_root}/src/graphics/execute.c"
    "${_rdv2x_root}/src/graphics/step.c"
    "${_rdv2x_root}/src/graphics/draw.c"
    "${_rdv2x_root}/src/graphics/fill.c"
    "${_rdv2x_root}/src/graphics/triangle.c"
    "${_rdv2x_root}/src/graphics/software.c"
    "${_rdv2x_root}/src/graphics/software_triangle.c"
    "${_rdv2x_root}/src/graphics/software_draw.c"
    "${_rdv2x_root}/src/graphics/software_pixel.c"
    "${_rdv2x_root}/src/graphics/software_perspective.c"
    "${_rdv2x_root}/src/memory_controller/memctl.c"
    "${_rdv2x_root}/src/memory_controller/fabric.c"
    "${_rdv2x_root}/src/dma/engine.c"
    "${_rdv2x_root}/src/pci/config.c"
    "${_rdv2x_root}/src/video_input/vpx3225d.c"
    "${_rdv2x_root}/src/debug/trace.c"
)
target_include_directories(vid PRIVATE
    "${_rdv2x_root}/include"
    "${_rdv2x_root}/dynarec/include"
    "${_rdv2x_root}/dynarec/src"
)
