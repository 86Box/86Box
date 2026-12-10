/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-082/085/086: V2200 SPEC Rev B fill and partial draw/triangle engines.
 * Scheduling outside the documented ideal parallel-word budget is inferred,
 * not measured memory throughput. Unsupported modes return explicit errors.
 */
#ifndef RDV2X_SOFTWARE_GRAPHICS_H
#define RDV2X_SOFTWARE_GRAPHICS_H
#include "risc.h"
struct rdv_pixel_registers;
struct rdv_fabric;

/* Perspective is opt-in when it depends on reconstructed arithmetic or a
 * research table. The library default uses an explicitly bound non-candidate
 * seed table and fails closed if none is available. */
typedef enum rdv_perspective_profile {
    RDV_PERSPECTIVE_SEED_ROM = 0,
    RDV_PERSPECTIVE_PATENT_CANDIDATE = 1,
    RDV_PERSPECTIVE_MATH_REFERENCE = 2,
    RDV_PERSPECTIVE_DISABLED = 3
} rdv_perspective_profile;

typedef struct rdv_software_graphics {
    rdv_risc *risc;
    struct rdv_pixel_registers *pixel_state;
    struct rdv_fabric *fabric;
    rdv_graphics_packet packet;
    uint64_t next_token, active_token, completed_token;
    uint32_t position, source_word, source_remaining, source_skip;
    /* Table 2.11d launch delay, before the first fill burst. */
    uint32_t fill_startup_remaining;
    /* RDV-EVID-135: optional ideal bus throughput, in bytes per SClk.
     * Zero leaves the memory bandwidth limit unconfigured. */
    uint64_t memory_bytes_per_clock;
    unsigned memory_clock_divisor; /* zero means 1 */
    uint64_t fill_clock_phase;
    uint64_t fill_ready_cycle;
    unsigned fill_batch_pixels;
    uint64_t span_bus_credit;
    unsigned span_startup_remaining, span_bytes_per_pixel;
    unsigned span_batch_clocks, span_batch_pixels;
    unsigned profile_startup_wait, profile_beat_wait;
    bool previous_fill_was_cbrush;
    uint32_t previous_cbrush_registers[10];
    uint64_t previous_cbrush_write_issued[10];
    unsigned bytes_per_pixel;
    bool sgram, active, pixel_clock_wait;
    /* Documented 16.16/21.11 shadow values, independent of the register file. */
    uint32_t shadow[11], shadow_valid;
    uint32_t uv_mask[2]; /* Masks for the physical U and V lanes. */
    uint8_t uv_mask_valid;
    /* Whether the accepted command's FG/BG words are canonical ARGB rather
     * than packed native pixels. Keep interpretation immutable in flight. */
    uint64_t foreground_write_count, foreground_rgb_write_count;
    bool foreground_argb, foreground_snapshot_argb;
    bool x_negative, u_negative, v_negative;
    uint32_t pixel[128];
    /* PX_I is a DrawCtl marker at 11; triangle Rs/Gs/Bs use 12..14. */
    uint32_t draw_values[15], draw_delta[15], draw_remaining;
    uint8_t draw_fields[10];
    uint32_t src_stride, dst_stride, z_stride;
    int32_t scissor_x0, scissor_x1, scissor_y0, scissor_y1;
    uint32_t full_mask, local_mask;
    uint8_t src_fmt, src_func, dst_fmt, zmode, rop_mode;
    bool draw_iterates_color;
    /* Optional compatibility setting for read-only multiplicative depth passes. */
    bool multipass_depth_tolerance;
    bool local_pow2, early_z_safe, need_dst_base, read_dst_base;
    bool pat_en, zwrite, blend_en, fog_en, alpha_test_en, dither_en, yuv_en, spec_en, persp_en;
    bool chroma_en, src_filter, u_clamp, v_clamp, swap_uv, src_bgr, dst_bgr, src_nopad, dst_nopad;
    bool z_scissor_en, draw_writes_z, dst_rd_disable, z_overflow;
    uint32_t tri_base_color;
    /* Incremental scanline accumulators for V2000 Triangle Engine (exact DDA). */
    uint32_t tri_val[4], tri_step[4];
    int64_t tri_cval[8], tri_cstep[8];
    uint32_t initial_x, initial_count;
    uint32_t initial_y, initial_q, initial_u, initial_v;
    int32_t tri_y, tri_end_y, tri_x, tri_end_x;
    unsigned tri_scanlines; /* Rows processed by the last synchronous triangle. */
    bool tri_span, parallel, resetting;
    bool all_scissored;
    bool scalar_modes_valid;
    bool scalar_modes_multipass;
    uint64_t scalar_modes_generation;
    bool native_point_copy;
    bool q_pipelined;
    uint32_t next_q;
    /* RDV-EVID-120: explicit perspective reciprocal source/profile. */
    rdv_perspective_profile perspective_profile;
    rdv_perspective_profile active_perspective_profile;
    const uint32_t *active_seed_rom;
    size_t active_seed_rom_count;
    rdv_seed_origin active_seed_origin;
    /* Expanded indexed texture palette for the active pixel snapshot. */
    uint32_t span_palette[16];
    uint64_t span_palette64[16];
    bool span_palette_valid;
    /* L1 cache & triangle-scoped arena pin for state-specialized pixel span JIT. */
    uint64_t last_pjit_key;
    uint64_t last_pjit_gen;
    void    *last_pjit_fn;
    uint64_t pjit_pin_gen;
    uint32_t pjit_pin_idx;
    uint32_t pjit_pin_stripe;
    bool     pjit_pinned;
} rdv_software_graphics;

void rdv_software_graphics_init(rdv_software_graphics *, rdv_risc *, bool sgram);
/* Rebinding while a command is active is ignored; reset first. */
void rdv_software_graphics_bind_pixels(rdv_software_graphics *, struct rdv_pixel_registers *);
/* Board reset must call this together with resetting the RISC pending state. */
void rdv_software_graphics_reset(rdv_software_graphics *);
/* Populate permissive hardware shadow defaults (Q=1.0, F=255.0, UV masks) for
 * live board emulation after reset. */
void rdv_software_graphics_apply_hardware_defaults(rdv_software_graphics *);
rdv_graphics_interface rdv_software_graphics_interface(rdv_software_graphics *);
/* Consume up to budget consecutive setup/interbeat wait clocks of a blocked
 * V1000 repeated span. The caller advances RISC and board clocks and accounts
 * for core stalls. The next pixel or fabric transaction still needs a tick. */
unsigned rdv_software_graphics_consume_draw_wait(rdv_software_graphics *, unsigned budget);
/* Profile changes while a packet is active return RDV_STALL_DEPENDENCY. */
rdv_result rdv_software_graphics_set_perspective_profile(rdv_software_graphics *,
                                                         rdv_perspective_profile);
/* Opt in to a research profile. PATENT_CANDIDATE generates and binds the
 * candidate only if no other seed table is bound; an existing or subsequently
 * bound external table takes precedence and selects SEED_ROM mode. Caller
 * storage must outlive the RISC. MATH_REFERENCE leaves the RISC binding alone. */
rdv_result rdv_software_graphics_enable_research_profile(rdv_software_graphics *,
                                                         rdv_perspective_profile,
                                                         uint32_t *seed_storage,
                                                         size_t seed_capacity);
/* V2200 Rev B §10 Table 10 p56: StateData readback for Pixel/Draw shadow
 * indices 112..125 and 131..133. Returns false for unsupported indices. */
bool rdv_software_graphics_read_state(const rdv_software_graphics *, uint8_t state_index,
                                      uint32_t *out);

/* Fast-mode synchronous execution helpers invoked directly from the RISC dynarec
 * in permissive_hardware mode. Bit-identical to the accurate engine, returning
 * RDV_STALL_INPUT / error cleanly if accurate 5-stage fallback is needed. */
rdv_result rdv_software_graphics_fast_step(rdv_software_graphics *e, uint8_t opcode, uint8_t s2,
                                           uint32_t a, uint32_t b, uint32_t a_odd, uint32_t b_odd);
/* Bitmask of triangle_shadow registers (a0..a15) superseded by a STEP opcode. */
uint64_t rdv_software_step_triangle_clear_mask(const rdv_software_graphics *e, uint8_t opcode,
                                               uint8_t s2);
typedef void (*rdv_fast_fill_refill_fn)(void *user);
rdv_result rdv_software_graphics_fast_fill(rdv_software_graphics *e, const rdv_graphics_packet *p,
                                           uint32_t *fifo_data, uint32_t *fifo_head,
                                           uint32_t *fifo_size, uint32_t fifo_mask,
                                           uint32_t total_fifo_avail,
                                           rdv_fast_fill_refill_fn refill, void *refill_user,
                                           unsigned *pixels_out);
rdv_result rdv_software_graphics_fast_draw(rdv_software_graphics *e, const rdv_graphics_packet *p,
                                           unsigned *pixels_out);
bool rdv_software_graphics_fast_draw1_copy565(rdv_software_graphics *e, uint32_t count_reg,
                                              uint32_t start_x, uint32_t start_u,
                                              uint32_t dx, uint32_t du);
rdv_result rdv_software_graphics_fast_triangle(rdv_software_graphics *e,
                                               const rdv_graphics_packet *p, unsigned *pixels_out);
#endif
