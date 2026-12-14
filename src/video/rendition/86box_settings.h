/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef RDV_86BOX_SETTINGS_H
#define RDV_86BOX_SETTINGS_H

#include <86box/device.h>

#include "86box_fault.h"

#define RDV86_GRAPHICS_CONFIG \
    {.name = "", .description = "Graphics card and timing", .type = CONFIG_GROUP},

#define RDV86_DYNAREC_CONFIG \
    {.name = "risc_dynarec", .description = "Enable RISC dynamic recompiler", .type = CONFIG_BINARY, \
     .default_int = 1},

#define RDV86_RENDERING_CONFIG \
    {.name = "", .description = "Experimental rendering", .type = CONFIG_GROUP}, \
    {.name = "experimental_math_perspective", .description = "Mathematical perspective correction", \
     .type = CONFIG_BINARY, .default_int = 0},

#define RDV86_ADVANCED_CONFIG \
    {.name = "", .type = CONFIG_DRIVER_COMPAT},

#define RDV86_UNALIGNED_DMA_CONFIG \
    {.name = "compat_unaligned_dma", .description = "Allow unaligned DMA data addresses", \
     .type = CONFIG_BINARY, .default_int = 1},

#define RDV86_ZERO_DMA_TERMINATOR_CONFIG \
    {.name = "compat_zero_dma_terminator", .description = "Accept legacy zero DMA list terminator", \
     .type = CONFIG_BINARY, .default_int = 1},

#define RDV86_RISC_COMPATIBILITY_CONFIG \
    {.name = "compat_triangle_z_clear", .description = "Allow STEP Z clear in triangle mode", \
     .type = CONFIG_BINARY, .default_int = 1}, \
    {.name = "compat_unaligned_io", .description = "Allow unaligned native control register access", \
     .type = CONFIG_BINARY, .default_int = 1},

#define RDV86_MULTIPASS_Z_CONFIG \
    {.name = "experimental_multipass_z_tolerance", \
     .description = "Allow one depth step in read-only multiplicative passes", \
     .type = CONFIG_BINARY, .default_int = 1},

static inline void
rdv86_apply_shared_settings(rdv_board_bus *board)
{
    board->device.risc.fault_user = board;
    board->device.risc.fault_callback = rdv86_log_risc_fault;
    if (!device_get_config_int("risc_dynarec"))
        rdv_board_jit_disable(board);
    board->strict_native_io_alignment = device_get_config_int("compat_unaligned_io") <= 0;
    board->device.risc.strict_triangle_step = device_get_config_int("compat_triangle_z_clear") <= 0;
    board->software_graphics.multipass_depth_tolerance =
        device_get_config_int("experimental_multipass_z_tolerance") > 0;
}

static inline rdv_result
rdv86_apply_perspective_setting(rdv_board_bus *board)
{
    const rdv_perspective_profile profile = device_get_config_int("experimental_math_perspective")
        ? RDV_PERSPECTIVE_MATH_REFERENCE : RDV_PERSPECTIVE_SEED_ROM;
    return rdv_software_graphics_set_perspective_profile(&board->software_graphics, profile);
}

#endif
