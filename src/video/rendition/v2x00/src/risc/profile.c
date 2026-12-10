/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-000: configuration defaults; the table identifies their provenance.
 */
#include "rvux/profile.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define PROFILE_OPTIONS(X) \
    X(risc.issue_width, "issue-width", 2, 1, 2, "V2200 pair model / V1000 single issue") \
    X(risc.pipeline_depth, "pipeline-depth", 5, 5, 5, "implemented scheduler depth; V1000 topology unmeasured") \
    X(risc.stage_extra_clocks[RVUX_FETCH], "stage.fetch-extra", 0, 0, UINT16_MAX, "additional fetch-stage wait") \
    X(risc.stage_extra_clocks[RVUX_DECODE], "stage.decode-extra", 0, 0, UINT16_MAX, "additional decode-stage wait") \
    X(risc.stage_extra_clocks[RVUX_EXECUTE], "stage.execute-extra", 0, 0, UINT16_MAX, "additional execute-stage wait") \
    X(risc.stage_extra_clocks[RVUX_MEMORY], "stage.memory-extra", 0, 0, UINT16_MAX, "additional memory-stage wait") \
    X(risc.stage_extra_clocks[RVUX_WRITEBACK], "stage.writeback-extra", 0, 0, UINT16_MAX, "additional writeback-stage wait") \
    X(risc.delay_slot_rules, "delay-slot-mask", 12, 15, 15, "V2200 Rev B section 2.5 / V1000 TRALU jumps and Caco PC/NPC model") \
    X(risc.hazard_rules, "hazard-mask", 0, 0, 31, "individually selectable diagnostics") \
    X(risc.hazard_overrides, "hazard-override-mask", 0, 0, 31, "unselected diagnostics inherit the caller's strict setting") \
    X(risc.forwarding, "forwarding", 0, 0, RVUX_FORWARD_WRITEBACK, "pipeline forwarding; writeback-only research control") \
    X(risc.special_forwarding, "special-forwarding", 0, 0, RVUX_FORWARD_WRITEBACK, "SEED, SCALE, SEG seed bits and CLIP forwarding") \
    X(risc.input_fifo_words, "input-fifo-words", 32, 32, 32, "V2200 Rev B / V1000 board model") \
    X(risc.output_fifo_words, "output-fifo-words", 8, 8, 32, "V2200 Rev B / V1000 board model; guest handoff unresolved") \
    X(risc.output_decode_limit, "output-decode-limit", 6, 8, 32, "V2200 Rev B section 3.1 / V1000 reconstructed backpressure") \
    X(risc.output_flag_limit, "output-flag-limit", 6, 8, 32, "V2200 Rev B section 3.2 / V1000 reconstructed output-space signal") \
    X(risc.reserve_fifo_writes, "reserve-fifo-writes", 1, 1, 1, "account for in-flight writes before retirement") \
    X(risc.zero_seed_index, "zero-seed-index", 4096, 0, 8191, "V2200 RUN0017 / V1000 emulator Seg behavior") \
    X(risc.float_to_int, "float-to-int", 0, 2, RVUX_INTEGER_MASK_AND_SATURATE, "V1000 implementation masks the scale and saturates NaN") \
    X(risc.sort_comparison, "sort-comparison", 0, 1, RVUX_SORT_RAW_COORDINATES, "V1000 implementation compares raw SORT coordinates") \
    X(risc.seed_shift, "seed-shift", 0, 1, RVUX_SEED_SHIFT_UNSIGNED, "V1000 implementation interprets the shift as unsigned") \
    X(pixel.scissor_min_bits, "scissor-min-bits", 12, 16, 16, "V2200 Rev B / RELDIAG5 scissor probes") \
    X(pixel.scissor_max_bits, "scissor-max-bits", 12, 16, 16, "V2200 Rev B / RELDIAG5 scissor probes") \
    X(pixel.scissor_min_signed, "scissor-min-signed", 0, 1, 1, "V2200 Rev B / RELDIAG5 scissor probes") \
    X(pixel.x_direction_state_index, "x-direction-state-index", 0, 115, 115, "RELDIAG5 PERDSTAT X direction at state 0x73") \
    X(pixel.z_readback_sign_sets_overflow, "z-readback-sign-sets-overflow", 0, 1, 1, "RELDIAG5 PERDSTAT Z overflow readback") \
    X(pixel.coordinate_limit, "coordinate-limit", 2048, 0, 65535, "V2200 Rev B / RELDIAG5 scissor probes") \
    X(pixel.repeated_parameter_writeback, "repeated-parameter-writeback", 0, 1, 1, "V2200 Rev B section 2.9 / RELDIAG5 PETEST13") \
    X(pixel.packed_parallel_dst_color, "packed-parallel-dst-color", 0, 1, 1, "V2200 canonical DstColor / RELDIAG5 PET105A") \
    X(pixel.parallel_low_plane_mask, "parallel-low-plane-mask", 0, 1, 1, "V1000 implementation selects the low PMask lane for every parallel pixel") \
    X(pixel.parallel_explicit_source_width, "parallel-source-format-width", 0, 1, 1, "V1000 parallel copies address texels using the source format") \
    X(pixel.parallel_background_uses_color, "parallel-background-color", 0, 1, 1, "V1000 parallel opaque pattern background uses packed BGColor") \
    X(pixel.parallel_operations, "parallel-operation-mask", 31, 0, 31, "V1000 raw parallel ROP / PET107B ignores the blend enable") \
    X(pixel.dst_mask_reads_memory, "dst-mask-reads-memory", 0, 1, 1, "V1000 emulator plane-mask merge") \
    X(pixel.yuv_clamp_left_boundary, "yuv-clamp-left-boundary", 0, 1, 1, "V1000 CR_YUV10 replay") \
    X(pixel.yuv_clamp_pair, "yuv-clamp-pair", 0, 1, 1, "V1000 CR_YUV10 replay") \
    X(pixel.alpha_dither, "alpha-dither", 0, 1, 1, "V1000 implementation and RELDIAG5 PET112") \
    X(pixel.yuv_bias, "yuv-bias", 128, 127, 255, "V2200 Rev B section 4.15 / V1000 BIK422 and PET123") \
    X(pixel.fog, "fog-arithmetic", 0, 1, RVUX_ROUNDED_Q8, "V2200 Rev B endpoint / V1000 PET106 and PETEST9") \
    X(pixel.decal, "decal-arithmetic", 0, 1, RVUX_ROUNDED_Q8, "V1000 current pixel implementation") \
    X(pixel.modulate, "modulate-arithmetic", 0, 1, RVUX_ROUNDED_Q8, "V1000 RELDIAG5 reconstruction; PLANET2 residuals") \
    X(pixel.perspective_overflow, "perspective-overflow", RVUX_PERSPECTIVE_SATURATE, RVUX_PERSPECTIVE_KEEP_WIDE, RVUX_PERSPECTIVE_KEEP_WIDE, "V1000 RELDIAG5 PTST18A clamps or wraps the wide coordinate per axis") \
    X(pixel.perspective_reciprocal, "perspective-reciprocal", RVUX_PERSPECTIVE_REFINED_SEED, RVUX_PERSPECTIVE_RAW_SEED, RVUX_PERSPECTIVE_REFINED_SEED, "V2200 texture precision reconstruction / V1000 RELDIAG5 PTST18A") \
    X(pixel.perspective_zero_uses_uv, "perspective-zero-uses-uv", 0, 0, 1, "Caco uses unprojected UV at zero Q; silicon behavior unresolved") \
    X(fabric_enabled, "fabric.enabled", 1, 0, 1, "V2200 board fabric / V1000 timing is experimental") \
    X(local_addressing, "local-addressing", 0, 2, RVUX_LOCAL_WRAP, "V2200 board policy / V1000 VRAM address mask and RELDIAG5 scissor") \
    X(fabric.line_bytes, "fabric.line-bytes", 16, 16, 64, "modeled DRAM transfer beat") \
    X(fabric.shared_line_bytes, "fabric.shared-line-bytes", 16, 0, 16, "V2200 Rev B section 2.4") \
    X(fabric.i_line_bytes, "fabric.i-line-bytes", RDV_ICACHE_LINE_BYTES, RDV_ICACHE_LINE_BYTES, 64, "Rendition CTRL3221 V1KREGS.H / V2KREGS.H") \
    X(fabric.i_sets, "fabric.i-sets", RDV_ICACHE_BYTES / RDV_ICACHE_LINE_BYTES, RDV_ICACHE_BYTES / RDV_ICACHE_LINE_BYTES, RDV_FABRIC_MAX_SETS, "2 KiB per CTRL3221; direct mapping is an emulator assumption") \
    X(fabric.d_line_bytes, "fabric.d-line-bytes", 0, 8, 64, "private data line per V1000 W95S0920 MYVPCI.H; 0 inherits transfer beat") \
    X(fabric.d_sets, "fabric.d-sets", 0, 256, RDV_FABRIC_MAX_SETS, "V2200 shared buffer / V1000 2 KiB in W95S0920; modeled direct mapping") \
    X(fabric.banks, "fabric.banks", 4, 1, RDV_FABRIC_MAX_BANKS, "model geometry; V1000 values for experiments only") \
    X(fabric.bank_bit, "fabric.bank-bit", 4, 0, 28, "model address mapping") \
    X(fabric.row_bit, "fabric.row-bit", 11, 12, 31, "V2200 RUN0020 / V1000 minimal DMA model") \
    X(fabric.mclk_numerator, "fabric.mclk-numerator", 4, 1, UINT32_MAX, "initial memory-to-core clock ratio") \
    X(fabric.mclk_denominator, "fabric.mclk-denominator", 3, 1, UINT32_MAX, "initial memory-to-core clock ratio") \
    X(fabric.hit_cycles, "fabric.hit-cycles", 1, 0, 100000, "data-hit and external-access wait") \
    X(fabric.row_hit_mclks, "fabric.row-hit-mclks", 2, 1, 100000, "DRAM scheduler timing") \
    X(fabric.row_miss_mclks, "fabric.row-miss-mclks", 5, 1, 100000, "DRAM scheduler timing") \
    X(fabric.precharge_mclks, "fabric.precharge-mclks", 3, 0, 100000, "DRAM scheduler timing") \
    X(fabric.burst_mclks, "fabric.burst-mclks", 2, 1, 100000, "DRAM scheduler timing") \
    X(fabric.refresh_interval_mclks, "fabric.refresh-interval-mclks", 1567, 0, UINT32_MAX, "V2200 board reset refresh field") \
    X(fabric.refresh_duration_mclks, "fabric.refresh-duration-mclks", 7, 0, 100000, "V2200 board timing estimate") \
    X(fabric.i_refill_mclks, "fabric.i-refill-mclks", 16, 0, 100000, "V2200 RUN0018 completion delay") \
    X(fabric.i_bypass_mclks, "fabric.i-bypass-mclks", 20, 0, 100000, "V2200 RUN0018 completion delay") \
    X(fabric.d_read_miss_mclks, "fabric.d-read-miss-mclks", 14, 0, 100000, "V2200 RUN0017 completion delay") \
    X(fabric.d_read_bypass_mclks, "fabric.d-read-bypass-mclks", 10, 0, 100000, "V2200 RUN0020 completion delay") \
    X(fabric.icache_noncoherent, "fabric.icache-noncoherent", 0, 0, 1, "instruction-cache write snoop policy") \
    X(fabric.pixel_burst_bytes, "fabric.pixel-burst-bytes", 64, 0, 256, "pixel stream reservation granularity") \
    X(fabric.sgram_block_fill, "fabric.sgram-block-fill", 1, 0, 1, "V2200 SGRAM block-write scheduling") \
    X(fabric.native_cache_timing, "fabric.native-cache-timing", 0, 0, 1, "native-code opt-in timing")

#define OPTION(field, name, v2k, v1k, max, evidence) { name, v2k, v1k, evidence },
static const rvux_profile_option options[] = { PROFILE_OPTIONS(OPTION) };
#undef OPTION

const rvux_profile_option *rvux_profile_options(unsigned *count) {
    if (count)
        *count = (unsigned)(sizeof(options) / sizeof(*options));
    return options;
}

bool rvux_profile_load(rvux_profile *profile, const char *name) {
    if (!profile || !name || (strcmp(name, "v2200") && strcmp(name, "v1000")))
        return false;
    const bool v1000 = !strcmp(name, "v1000");
    memset(profile, 0, sizeof(*profile));
#define LOAD(field, name, v2k, v1k, max, evidence) profile->field = v1000 ? v1k : v2k;
    PROFILE_OPTIONS(LOAD)
#undef LOAD
    return true;
}

bool rvux_profile_set(rvux_profile *profile, const char *name, uint32_t value) {
    if (!profile || !name)
        return false;
#define SET(field, label, v2k, v1k, max, evidence) \
    if (!strcmp(name, label)) { \
        if (value > (max)) \
            return false; \
        profile->field = value; \
        return true; \
    }
    PROFILE_OPTIONS(SET)
#undef SET
    const bool pixel = !strncmp(name, "pixel.", 6u);
    if (!pixel && strncmp(name, "opcode.", 7u))
        return false;
    const char *key = name + (pixel ? 6 : 7);
    char *end;
    errno = 0;
    const unsigned long opcode = strtoul(key, &end, 16);
    if (errno || end == key || *end != '.' || opcode >= RVUX_OP_COUNT)
        return false;
    ++end;
    if (pixel) {
        rvux_pixel_operation *op = &profile->pixel.opcode[opcode];
        if (!strcmp(end, "legal") && value <= 1u)
            op->disabled = value == 0u;
        else if (!strcmp(end, "startup-wait") && value <= UINT16_MAX)
            op->startup_wait = (uint16_t)value;
        else if (!strcmp(end, "beat-clocks") && value <= UINT16_MAX)
            op->beat_clocks = (uint16_t)value;
        else
            return false;
        return true;
    }
    rvux_operation *op = &profile->risc.opcode[opcode];
    if (!strcmp(end, "legal") && value <= 1u)
        op->disabled = value == 0u;
    else if (!strcmp(end, "latency") && value <= UINT16_MAX)
        op->latency = (uint16_t)value;
    else if (!strcmp(end, "odd-latency") && value <= UINT16_MAX)
        op->odd_latency = (uint16_t)value;
    else if (!strcmp(end, "occupancy") && value <= UINT16_MAX)
        op->occupancy = (uint16_t)value;
    else if (!strcmp(end, "resources") && value < (1u << RVUX_RESOURCE_COUNT))
        op->resources = value;
    else if (!strcmp(end, "launch-clocks") && value <= UINT8_MAX)
        op->launch_clocks = (uint8_t)value;
    else
        return false;
    return true;
}

bool rvux_profile_valid(const rvux_profile *profile) {
    if (!profile || !profile->risc.issue_width || profile->risc.pipeline_depth != 5u ||
        !profile->risc.input_fifo_words || !profile->risc.output_fifo_words ||
        !profile->pixel.scissor_min_bits || !profile->pixel.scissor_max_bits)
        return false;
#define CHECK(field, name, v2k, v1k, max, evidence) \
    if ((uint32_t)profile->field > (max)) \
        return false;
    PROFILE_OPTIONS(CHECK)
#undef CHECK
    for (unsigned i = 0; i < RVUX_OP_COUNT; ++i) {
        const rvux_operation *op = &profile->risc.opcode[i];
        if (op->resources >= (1u << RVUX_RESOURCE_COUNT) || (op->occupancy && !op->resources))
            return false;
    }
    return true;
}

bool rvux_profile_is_default(const rvux_profile *profile) {
    if (!profile)
        return false;
#define CHECK(field, name, v2k, v1k, max, evidence) \
    if (profile->field != (v2k)) \
        return false;
    PROFILE_OPTIONS(CHECK)
#undef CHECK
    for (unsigned i = 0; i < RVUX_OP_COUNT; ++i) {
        const rvux_operation *op = &profile->risc.opcode[i];
        const rvux_pixel_operation *pixel = &profile->pixel.opcode[i];
        if (op->latency || op->odd_latency || op->occupancy || op->resources ||
            op->launch_clocks || op->disabled)
            return false;
        if (pixel->disabled || pixel->startup_wait || pixel->beat_clocks)
            return false;
    }
    return true;
}
