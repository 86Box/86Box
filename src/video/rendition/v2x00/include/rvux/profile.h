/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-000: configuration and evidence metadata for the shared core.
 */
#ifndef RVUX_PROFILE_H
#define RVUX_PROFILE_H

#include <stdbool.h>
#include <stdint.h>
#include "rdv2x/memory_fabric.h"

#define RVUX_OP_COUNT 256u
#define RVUX_RESOURCE_COUNT 8u

enum rvux_delay_slot_rule {
    RVUX_SLOT_CONDITIONAL = 1u << 0,
    RVUX_SLOT_UNCONDITIONAL = 1u << 1,
    RVUX_SLOT_HALT = 1u << 2,
    RVUX_SLOT_GETPC = 1u << 3,
};

enum rvux_resource {
    RVUX_RESOURCE_ALU = 1u << 0,
    RVUX_RESOURCE_MULTIPLY = 1u << 1,
    RVUX_RESOURCE_LOAD_STORE = 1u << 2,
    RVUX_RESOURCE_BRANCH = 1u << 3,
    RVUX_RESOURCE_SHIFTER = 1u << 4,
    RVUX_RESOURCE_PIXEL = 1u << 5,
    RVUX_RESOURCE_FILL = 1u << 6,
    RVUX_RESOURCE_TRIANGLE = 1u << 7,
};

typedef enum rvux_pipeline_stage {
    RVUX_FETCH, RVUX_DECODE, RVUX_EXECUTE, RVUX_MEMORY, RVUX_WRITEBACK, RVUX_STAGE_COUNT
} rvux_pipeline_stage;

typedef enum rvux_arithmetic {
    RVUX_NORMALIZED_255,
    RVUX_ROUNDED_Q8,
} rvux_arithmetic;

enum rvux_parallel_operation {
    RVUX_PARALLEL_BLEND = 1u << 0,
    RVUX_PARALLEL_FOG = 1u << 1,
    RVUX_PARALLEL_YUV = 1u << 2,
    RVUX_PARALLEL_DEPTH = 1u << 3,
    RVUX_PARALLEL_ALPHA_TEST = 1u << 4,
};

typedef enum rvux_perspective_overflow {
    RVUX_PERSPECTIVE_SATURATE,
    RVUX_PERSPECTIVE_WRAP,
    RVUX_PERSPECTIVE_KEEP_WIDE,
} rvux_perspective_overflow;

typedef enum rvux_perspective_reciprocal {
    RVUX_PERSPECTIVE_RAW_SEED,
    RVUX_PERSPECTIVE_REFINED_SEED,
} rvux_perspective_reciprocal;

typedef enum rvux_forwarding {
    RVUX_FORWARD_PIPELINE,
    RVUX_FORWARD_WRITEBACK,
} rvux_forwarding;

enum rvux_hazard_rule {
    RVUX_HAZARD_REGISTER_TIMING = 1u << 0,
    RVUX_HAZARD_GRAPHICS_ISSUE = 1u << 1,
    RVUX_HAZARD_MEMORY_ALIGNMENT = 1u << 2,
    RVUX_HAZARD_STEP_OPERANDS = 1u << 3,
    RVUX_HAZARD_SPR_INDEX = 1u << 4,
};

typedef enum rvux_integer_policy {
    RVUX_INTEGER_INHERIT,
    RVUX_INTEGER_STRICT,
    RVUX_INTEGER_MASK_AND_SATURATE,
} rvux_integer_policy;

typedef enum rvux_sort_comparison {
    RVUX_SORT_ROUND_COORDINATES,
    RVUX_SORT_RAW_COORDINATES,
} rvux_sort_comparison;

typedef enum rvux_seed_shift {
    RVUX_SEED_SHIFT_SIGNED,
    RVUX_SEED_SHIFT_UNSIGNED,
} rvux_seed_shift;

typedef enum rvux_local_addressing {
    RVUX_LOCAL_INHERIT,
    RVUX_LOCAL_BOUNDED,
    RVUX_LOCAL_WRAP,
} rvux_local_addressing;

typedef struct rvux_operation {
    /* Zero timing entries retain the core's existing timing for the operation. */
    uint16_t latency;     /* Clocks from execution to primary result visibility. */
    uint16_t odd_latency; /* Optional separate latency for the second result. */
    uint16_t occupancy;   /* Clocks reserved on each selected resource from issue. */
    uint32_t resources;
    uint8_t launch_clocks; /* X1 clocks, independently of resource occupancy. */
    bool disabled;        /* Disables a decoded opcode. Does not define new opcodes. */
} rvux_operation;

typedef struct rvux_risc_config {
    unsigned issue_width;
    unsigned pipeline_depth;
    uint16_t stage_extra_clocks[RVUX_STAGE_COUNT];
    uint32_t delay_slot_rules;
    uint32_t hazard_rules, hazard_overrides;
    rvux_forwarding forwarding, special_forwarding;
    unsigned input_fifo_words, output_fifo_words;
    unsigned output_decode_limit, output_flag_limit; /* 0 uses full depth */
    bool reserve_fifo_writes;
    /* The zero operand reads the first normalized ROM entry on both profiles.
     * The index exposed in Seg can be configured independently. */
    unsigned zero_seed_index;
    rvux_integer_policy float_to_int;
    rvux_sort_comparison sort_comparison;
    rvux_seed_shift seed_shift;
    rvux_operation opcode[RVUX_OP_COUNT];
} rvux_risc_config;

typedef struct rvux_pixel_operation {
    uint16_t startup_wait, beat_clocks; /* Additional startup and minimum beat interval. */
    bool disabled;
} rvux_pixel_operation;

typedef struct rvux_pixel_config {
    unsigned scissor_min_bits, scissor_max_bits;
    bool scissor_min_signed;
    uint8_t x_direction_state_index;
    bool z_readback_sign_sets_overflow;
    unsigned coordinate_limit; /* Zero means only the programmed bounds apply. */
    bool repeated_parameter_writeback;
    bool packed_parallel_dst_color;
    bool parallel_low_plane_mask;
    bool parallel_explicit_source_width;
    bool parallel_background_uses_color;
    uint32_t parallel_operations;
    bool dst_mask_reads_memory;
    bool yuv_clamp_left_boundary, yuv_clamp_pair;
    bool alpha_dither;
    unsigned yuv_bias;
    rvux_arithmetic fog, decal, modulate;
    rvux_perspective_overflow perspective_overflow;
    rvux_perspective_reciprocal perspective_reciprocal;
    bool perspective_zero_uses_uv;
    rvux_pixel_operation opcode[RVUX_OP_COUNT];
} rvux_pixel_config;

typedef struct rvux_profile {
    rvux_risc_config risc;
    rvux_pixel_config pixel;
    rdv_fabric_profile fabric;
    bool fabric_enabled;
    rvux_local_addressing local_addressing;
} rvux_profile;

/* A preset is just a set of initial values. It has no identity at runtime. */
bool rvux_profile_load(rvux_profile *profile, const char *name);
bool rvux_profile_set(rvux_profile *profile, const char *name, uint32_t value);
bool rvux_profile_valid(const rvux_profile *profile);
bool rvux_profile_is_default(const rvux_profile *profile);

typedef struct rvux_profile_option {
    const char *name;
    uint32_t v2200, v1000;
    const char *evidence;
} rvux_profile_option;

const rvux_profile_option *rvux_profile_options(unsigned *count);

#endif
