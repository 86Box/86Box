/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-086: V2200 SPEC Rev B §2.10, Tables 2.10a-f, pp. 16-20.
 * Register DDA triangle rasterization. Fractional product precision and
 * silicon overflow behavior are not specified; this module uses bounded
 * 64-bit intermediates and reports coordinates outside its explicit range.
 */
#include "rdv2x/pixel_registers.h"
#include "rdv2x/memory_fabric.h"
#include "rdv2x/seed_rom.h"
#include "software_triangle.h"
#include "software_pixel_jit.h"
#ifdef RDV2X_THREADED_PIXELS
#    include "software_pixel_batch.h"
#endif

/* Pixel conversion, visibility, texture, ROP and coherent VRAM writes are
 * owned by the shared pixel stage. */

static inline int64_t floor_div65536(int64_t n) {
#if (-1 >> 1) == -1
    return n >> 16;
#else
    return n / 65536 - (n < 0 && n % 65536 != 0);
#endif
}

static inline int64_t ceil_fixed(int32_t value) {
    return -floor_div65536(-(int64_t)value);
}

static inline int64_t edge_x(uint32_t x, uint32_t dxdy, int64_t distance) {
    return (int32_t)x + floor_div65536((int64_t)(int32_t)dxdy * distance);
}

#ifdef RDV2X_THREADED_PIXELS
uint64_t rdv_triangle_batch_width(const uint32_t *t, bool decreasing, uint32_t y0, uint32_t y1) {
    uint64_t bound = 0u;
    const int64_t direction = decreasing ? -1 : 1;
    const uint32_t end_rows[] = {y0, y1};
    for (unsigned i = 0u; i < 2u; ++i) {
        const int64_t y = (int64_t)end_rows[i] * 65536;
        const int64_t top = direction * (y - (int32_t)t[1]);
        const int64_t middle = direction * (y - (int32_t)t[17]);
        const int64_t long_x = edge_x(t[0], t[14], top);
        const int64_t short_top = edge_x(t[0], t[30], top) - long_x;
        const int64_t short_bottom = edge_x(t[16], t[46], middle) - long_x;
        const uint64_t a = (uint64_t)(short_top < 0 ? -short_top : short_top);
        const uint64_t b = (uint64_t)(short_bottom < 0 ? -short_bottom : short_bottom);
        const uint64_t width = a > b ? a : b;
        if (width > bound)
            bound = width;
    }
    /* The unrounded edge differences are affine in Y. Bounding both
     * short edges at both endpoints covers either triangle half. Allow
     * two fixed-point units for edge rounding before rounding to pixels. */
    return (bound + 65537u) >> 16u;
}
#endif

static inline uint32_t clamp_component(int64_t value) {
    if (value <= 0)
        return 0u;
    if (value >= (int64_t)255 * 65536)
        return 255u;
    return (uint32_t)value >> 16u;
}

static inline uint32_t non_iterated_param(const rdv_software_graphics *e, const uint32_t *t,
                                          unsigned reg, unsigned field) {
    if (e->swap_uv && (field == RDV_TRI_U || field == RDV_TRI_V))
        field = field == RDV_TRI_U ? RDV_TRI_V : RDV_TRI_U;
    if (e->packet.triangle_shadow_tracked &&
        !(e->packet.triangle_shadow_valid & (UINT64_C(1) << reg)) &&
        (e->shadow_valid & (1u << field)))
        return e->shadow[field];
    return t[reg];
}

static inline uint32_t non_iterated_fog(const rdv_software_graphics *e, const uint32_t *t) {
    if (e->packet.triangle_shadow_tracked && (e->packet.triangle_shadow_valid & (UINT64_C(1) << 9u)))
        return t[9];
    return (e->shadow_valid & (1u << RDV_TRI_F)) ? e->shadow[RDV_TRI_F] : t[9];
}

static uint32_t assemble_color(rdv_software_graphics *e, const uint32_t *t, int64_t rows,
                               int64_t pixels, bool use_edge_grad, bool use_span_grad) {
    static const unsigned channel[3] = {0u, 2u, 3u};
    static const unsigned shift[3] = {16u, 8u, 0u};
    const uint32_t drawctl = e->packet.drawctl;
    const int64_t erows = use_edge_grad ? rows : 0;
    const int64_t epixels = use_span_grad ? pixels : 0;
    uint32_t color = e->tri_base_color;
    int64_t value[4];
    unsigned i;

    if (drawctl & 0x100u) {
        value[0] = (int32_t)t[4] + erows * (int32_t)t[36] + epixels * (int32_t)t[20];
        value[2] = (int32_t)t[6] + erows * (int32_t)t[38] + epixels * (int32_t)t[22];
        value[3] = (int32_t)t[7] + erows * (int32_t)t[39] + epixels * (int32_t)t[23];
        for (i = 0u; i < 3u; ++i) {
            color =
                (color & ~(255u << shift[i])) | (clamp_component(value[channel[i]]) << shift[i]);
        }
    } else {
        value[0] = (int32_t)t[4];
        value[2] = (int32_t)t[6];
        value[3] = (int32_t)t[7];
    }
    if (drawctl & 0x200u) {
        value[1] = (int32_t)t[5] + erows * (int32_t)t[37] + epixels * (int32_t)t[21];
        color = (color & 0x00ffffffu) | (clamp_component(value[1]) << 24u);
    } else {
        value[1] = (int32_t)t[5];
    }
    e->draw_values[RDV_TRI_R] = (uint32_t)value[0];
    e->draw_values[RDV_TRI_A] = (uint32_t)value[1];
    e->draw_values[RDV_TRI_G] = (uint32_t)value[2];
    e->draw_values[RDV_TRI_B] = (uint32_t)value[3];
    /* V2200 Rev B Table 2.10c p17 & p19: parameters with iterate enable = 0
     * retain their constant values instead of accumulating stale gradients. */
    if (drawctl & 0x800u) {
        e->draw_values[RDV_TRI_F] =
            (uint32_t)((int32_t)t[9] + erows * (int32_t)t[41] + epixels * (int32_t)t[25]);
    } else {
        e->draw_values[RDV_TRI_F] = non_iterated_fog(e, t);
    }
    if (drawctl & 0x400u) {
        e->draw_values[RDV_TRI_RS] =
            (uint32_t)((int32_t)t[8] + erows * (int32_t)t[40] + epixels * (int32_t)t[24]);
        e->draw_values[RDV_TRI_GS] =
            (uint32_t)((int32_t)t[10] + erows * (int32_t)t[42] + epixels * (int32_t)t[26]);
        e->draw_values[RDV_TRI_BS] =
            (uint32_t)((int32_t)t[11] + erows * (int32_t)t[43] + epixels * (int32_t)t[27]);
    } else {
        e->draw_values[RDV_TRI_RS] = t[8];
        e->draw_values[RDV_TRI_GS] = t[10];
        e->draw_values[RDV_TRI_BS] = t[11];
    }
    return color;
}

static void sync_triangle_shadow(rdv_software_graphics *e) {
    /* Keep Pixel Engine shadow state coherent for context-switch readback. */
    e->shadow[RDV_TRI_X] = e->draw_values[RDV_TRI_X];
    e->shadow[RDV_TRI_Y] = e->draw_values[RDV_TRI_Y];
    e->shadow[RDV_TRI_Z] = e->draw_values[RDV_TRI_Z];
    e->shadow[RDV_TRI_Q] = e->draw_values[RDV_TRI_Q];
    e->shadow[RDV_TRI_F] = e->draw_values[RDV_TRI_F];
    e->shadow[RDV_TRI_U] = e->draw_values[e->swap_uv ? RDV_TRI_V : RDV_TRI_U];
    e->shadow[RDV_TRI_V] = e->draw_values[e->swap_uv ? RDV_TRI_U : RDV_TRI_V];
    e->z_overflow = ((e->draw_values[RDV_TRI_Z] & 0xf8000000u) != 0u) && e->z_scissor_en;
    e->shadow_valid |= (1u << RDV_TRI_X) | (1u << RDV_TRI_Y) | (1u << RDV_TRI_Z) |
                       (1u << RDV_TRI_F) | (1u << RDV_TRI_U) | (1u << RDV_TRI_V);
}

static void eval_subpixel_params(rdv_software_graphics *e, const uint32_t *t, int64_t edge_distance,
                                 int64_t xspc, int64_t horizontal, bool use_edge_grad,
                                 bool use_span_grad) {
    static const unsigned field[4] = {RDV_TRI_Z, RDV_TRI_Q, RDV_TRI_U, RDV_TRI_V};
    static const unsigned reg[4] = {2u, 3u, 12u, 13u};
    static const unsigned en_bit[4] = {0x10u, 0x20u, 0x40u, 0x80u};
    const uint32_t drawctl = e->packet.drawctl;
    unsigned i;

    for (i = 0u; i < 4u; ++i) {
        unsigned r = reg[i];
        int64_t value;
        if (drawctl & en_bit[i]) {
            value = (int32_t)t[r];
            if (use_edge_grad)
                value += floor_div65536((int64_t)(int32_t)t[32u + r] * edge_distance);
            if (use_span_grad) {
                value += floor_div65536((int64_t)(int32_t)t[16u + r] * xspc) +
                         horizontal * (int32_t)t[16u + r];
            }
            e->draw_values[field[i]] = (uint32_t)value;
        } else {
            e->draw_values[field[i]] = non_iterated_param(e, t, r, field[i]);
        }
    }
    sync_triangle_shadow(e);
}

static void finish_triangle_command(rdv_software_graphics *e) {
    e->active = false;
    e->completed_token = e->active_token;
}

static rdv_result triangle_setup_span(rdv_software_graphics *e, const uint32_t *t, bool backwards,
                                      bool swap, bool decreasing, bool clip_scissor) {
    static const unsigned field[4] = {RDV_TRI_Z, RDV_TRI_Q, RDV_TRI_U, RDV_TRI_V};
    static const unsigned reg[4] = {2u, 3u, 12u, 13u};
    static const unsigned en_bit[4] = {0x10u, 0x20u, 0x40u, 0x80u};
    const uint32_t drawctl = e->packet.drawctl;
    const bool permissive = e->pixel_state && e->pixel_state->permissive_hardware;
    const bool do_scissor = (clip_scissor || permissive) && !e->pat_en && (permissive || !swap);
    const int32_t cy0 = swap ? e->scissor_x0 : e->scissor_y0;
    const int32_t cy1 = swap ? e->scissor_x1 : e->scissor_y1;
    const int32_t cx0 = swap ? e->scissor_y0 : e->scissor_x0;
    const int32_t cx1 = swap ? e->scissor_y1 : e->scissor_x1;
    int64_t yfixed, long_x, short_x, middle, start_x, end_x, sx, ex, edge_distance, short_distance;
    int64_t rows, xspc, pixel_offset;
    bool use_top;

    if (do_scissor) {
        if (!decreasing) {
            if (e->tri_y < cy0)
                e->tri_y = cy0;
            if (e->tri_y >= cy1) {
                finish_triangle_command(e);
                return RDV_OK;
            }
        } else {
            if (e->tri_y >= cy1)
                e->tri_y = cy1 - 1;
            if (e->tri_y < cy0) {
                finish_triangle_command(e);
                return RDV_OK;
            }
        }
    }

    if ((!decreasing && e->tri_y >= e->tri_end_y) || (decreasing && e->tri_y <= e->tri_end_y)) {
        finish_triangle_command(e);
        return RDV_OK;
    }

    yfixed = (int64_t)e->tri_y * 65536;
    edge_distance = decreasing ? (int32_t)t[1] - yfixed : yfixed - (int32_t)t[1];
    middle = decreasing ? floor_div65536((int32_t)t[17]) : ceil_fixed((int32_t)t[17]);
    use_top = decreasing ? (e->tri_y > middle) : (e->tri_y < middle);
    short_distance =
        use_top ? edge_distance : (decreasing ? (int32_t)t[17] - yfixed : yfixed - (int32_t)t[17]);
    long_x = edge_x(t[0], t[14], edge_distance);
    short_x =
        use_top ? edge_x(t[0], t[30], short_distance) : edge_x(t[16], t[46], short_distance);
    start_x = backwards ? -floor_div65536(-long_x) - 1 : -floor_div65536(-long_x);
    end_x = backwards ? -floor_div65536(-short_x) - 1 : -floor_div65536(-short_x);
    if (!permissive) {
        if (start_x < INT32_MIN || start_x > INT32_MAX || end_x < INT32_MIN || end_x > INT32_MAX)
            return RDV_ERR_CONFIG;
    }
    if ((!backwards && start_x >= end_x) || (backwards && start_x <= end_x)) {
        e->tri_y += decreasing ? -1 : 1;
        return RDV_OK;
    }
    if (!permissive && (start_x - end_x > 65536 || end_x - start_x > 65536))
        return RDV_ERR_CONFIG;

    sx = start_x;
    ex = end_x;
    if (do_scissor) {
        if (!backwards) {
            if (sx < cx0)
                sx = cx0;
            if (ex > cx1)
                ex = cx1;
            if (sx >= ex) {
                e->tri_y += decreasing ? -1 : 1;
                return RDV_OK;
            }
        } else {
            if (sx >= cx1)
                sx = cx1 - 1;
            if (ex < cx0 - 1)
                ex = cx0 - 1;
            if (sx <= ex) {
                e->tri_y += decreasing ? -1 : 1;
                return RDV_OK;
            }
        }
    } else if (permissive) {
        if (sx < -65536)
            sx = -65536;
        else if (sx > 65536)
            sx = 65536;
        if (ex < -65536)
            ex = -65536;
        else if (ex > 65536)
            ex = 65536;
        if ((!backwards && sx >= ex) || (backwards && sx <= ex)) {
            e->tri_y += decreasing ? -1 : 1;
            return RDV_OK;
        }
    }

    e->tri_x = (int32_t)sx;
    e->tri_end_x = (int32_t)ex;

    rows = decreasing ? floor_div65536((int32_t)t[1]) - (int64_t)e->tri_y
                      : (int64_t)e->tri_y - ceil_fixed((int32_t)t[1]);
    pixel_offset = backwards ? start_x - (int64_t)e->tri_x : (int64_t)e->tri_x - start_x;
    xspc = backwards ? long_x - start_x * 65536 : start_x * 65536 - long_x;

    /* Compute initial Z, Q, U, V with exact subpixel correction once for the span. */
    for (unsigned i = 0u; i < 4u; ++i) {
        unsigned r = reg[i];
        if (drawctl & en_bit[i]) {
            uint64_t v =
                (uint64_t)(int64_t)(int32_t)t[r] +
                (uint64_t)floor_div65536((int64_t)(int32_t)t[32u + r] * edge_distance) +
                (uint64_t)floor_div65536((int64_t)(int32_t)t[16u + r] * xspc) +
                (uint64_t)pixel_offset * (uint64_t)(int64_t)(int32_t)t[16u + r];
            e->tri_val[i] = (uint32_t)v;
            e->tri_step[i] = t[16u + r];
        } else {
            e->tri_val[i] = non_iterated_param(e, t, r, field[i]);
            e->tri_step[i] = 0u;
        }
    }

    /* Compute initial R, A, G, B, F, Rs, Gs, Bs once for the span. */
    if (drawctl & 0x100u) {
        e->tri_cval[0] = (int32_t)t[4] + rows * (int32_t)t[36] + pixel_offset * (int32_t)t[20];
        e->tri_cval[2] = (int32_t)t[6] + rows * (int32_t)t[38] + pixel_offset * (int32_t)t[22];
        e->tri_cval[3] = (int32_t)t[7] + rows * (int32_t)t[39] + pixel_offset * (int32_t)t[23];
        e->tri_cstep[0] = (int32_t)t[20];
        e->tri_cstep[2] = (int32_t)t[22];
        e->tri_cstep[3] = (int32_t)t[23];
    } else {
        e->tri_cval[0] = (int32_t)t[4];
        e->tri_cval[2] = (int32_t)t[6];
        e->tri_cval[3] = (int32_t)t[7];
        e->tri_cstep[0] = e->tri_cstep[2] = e->tri_cstep[3] = 0;
    }
    if (drawctl & 0x200u) {
        e->tri_cval[1] = (int32_t)t[5] + rows * (int32_t)t[37] + pixel_offset * (int32_t)t[21];
        e->tri_cstep[1] = (int32_t)t[21];
    } else {
        e->tri_cval[1] = (int32_t)t[5];
        e->tri_cstep[1] = 0;
    }
    if (drawctl & 0x800u) {
        e->tri_cval[4] = (int32_t)t[9] + rows * (int32_t)t[41] + pixel_offset * (int32_t)t[25];
        e->tri_cstep[4] = (int32_t)t[25];
    } else {
        e->tri_cval[4] = (int32_t)non_iterated_fog(e, t);
        e->tri_cstep[4] = 0;
    }
    if (drawctl & 0x400u) {
        e->tri_cval[5] = (int32_t)t[8] + rows * (int32_t)t[40] + pixel_offset * (int32_t)t[24];
        e->tri_cval[6] = (int32_t)t[10] + rows * (int32_t)t[42] + pixel_offset * (int32_t)t[26];
        e->tri_cval[7] = (int32_t)t[11] + rows * (int32_t)t[43] + pixel_offset * (int32_t)t[27];
        e->tri_cstep[5] = (int32_t)t[24];
        e->tri_cstep[6] = (int32_t)t[26];
        e->tri_cstep[7] = (int32_t)t[27];
    } else {
        e->tri_cval[5] = (int32_t)t[8];
        e->tri_cval[6] = (int32_t)t[10];
        e->tri_cval[7] = (int32_t)t[11];
        e->tri_cstep[5] = e->tri_cstep[6] = e->tri_cstep[7] = 0;
    }

    e->tri_span = true;
    return RDV_OK;
}

struct rdv_pixel_batch;

static rdv_result triangle_burst(rdv_software_graphics *e, const uint32_t *t, bool backwards,
                                 bool swap, bool decreasing, unsigned max_pixels,
                                 unsigned *emitted_out, uint64_t *timing_cycle,
                                 struct rdv_pixel_batch *batch) {
    const uint32_t drawctl = e->packet.drawctl;
    const bool iter_d = (drawctl & 0x100u) != 0u;
    const bool iter_a = (drawctl & 0x200u) != 0u;
    const bool iter_s = (drawctl & 0x400u) != 0u;
    const bool iter_f = (drawctl & 0x800u) != 0u;
    const uint32_t base_color = e->tri_base_color;
    const int32_t x_step = backwards ? -1 : 1;
    const bool clip_scissor = max_pixels > 1u;
    const bool persp_table_ok =
        !e->persp_en ||
        ((e->active_perspective_profile == RDV_PERSPECTIVE_PATENT_CANDIDATE ||
          (e->active_perspective_profile == RDV_PERSPECTIVE_SEED_ROM &&
           e->active_seed_origin != RDV_SEED_PATENT_CANDIDATE)) &&
         e->active_seed_rom && e->active_seed_rom_count == RDV_SEED_ROM_WORDS);
    /* Coalesced notifications can't report which individual pixels passed Z. */
    const bool use_span_fast = !rdv_has_custom_pixel_timing(e) &&
        clip_scissor && !swap && !e->parallel && !e->pat_en && !e->yuv_en &&
        e->rop_mode == 12u && e->pixel[7] == UINT32_MAX &&
        e->local_pow2 && e->pixel_state && e->pixel_state->permissive_hardware && e->zmode != 7u &&
        !e->risc->memory->write_watch &&
        (e->src_func == 0u || e->src_fmt <= 6u || (e->src_fmt >= 8u && e->src_fmt <= 10u) ||
         e->src_fmt == 12u) &&
        persp_table_ok && rdv_span_texture_bounded(e);
    const bool flat_constant = use_span_fast && !(drawctl & 0xff0u) && !e->src_func && !e->spec_en &&
                               !e->dither_en && !e->zmode && !e->zwrite && !e->fog_en &&
                               !e->alpha_test_en && !e->blend_en && !e->z_scissor_en;
    unsigned emitted = 0u;
    bool wrote_any = false;
    rdv_result rc;
#ifdef RDV2X_THREADED_PIXELS
    const bool batch_pixels = batch && batch->worker && use_span_fast && (!iter_f || e->fog_en) &&
                              rdv_pixel_batch_prepare(e, batch, decreasing, max_pixels);
#else
    (void)batch;
#endif

    if (emitted_out)
        *emitted_out = 0u;

    const bool pin_owner = use_span_fast && !flat_constant && !e->pjit_pinned;
    if (pin_owner)
        rdv_pixel_jit_pin_begin(&e->pjit_pinned, &e->pjit_pin_idx, &e->pjit_pin_stripe,
                                &e->pjit_pin_gen);

    while (emitted < max_pixels && e->active) {
        if (!e->tri_span) {
            rc = triangle_setup_span(e, t, backwards, swap, decreasing, clip_scissor);
            if (rc != RDV_OK) {
#ifdef RDV2X_THREADED_PIXELS
                if (batch_pixels)
                    rdv_pixel_batch_flush(e, batch);
#endif
                if (pin_owner)
                    rdv_pixel_jit_pin_end(&e->pjit_pinned, e->pjit_pin_idx, e->pjit_pin_stripe);
                if (emitted_out)
                    *emitted_out = emitted;
                return rc;
            }
            if (!e->active)
                break;
            if (timing_cycle) {
                ++*timing_cycle;
                if (e->tri_span) {
                    unsigned span_pixels;
                    *timing_cycle += rdv_software_triangle_span_clocks(
                        e, backwards, *timing_cycle, &span_pixels);
                }
            }
            if (!e->tri_span) {
                /* Empty span advanced tri_y. In 1-pixel strict mode, yield one tick. */
                if (max_pixels == 1u)
                    break;
                continue;
            }
        }

        if (use_span_fast) {
            const uint32_t span_rem =
                (uint32_t)(backwards ? (e->tri_x - e->tri_end_x) : (e->tri_end_x - e->tri_x));
            const unsigned chunk = span_rem < (max_pixels - emitted) ? span_rem : (max_pixels - emitted);
            const int32_t left = backwards ? e->tri_x - (int32_t)chunk + 1 : e->tri_x;
            if (flat_constant && rdv_software_pixel_flat_span(
                                     e, (unsigned)left, (unsigned)e->tri_y, chunk, base_color)) {
                e->tri_x += x_step * (int32_t)chunk;
                e->draw_values[RDV_TRI_X] = (uint32_t)((int64_t)(e->tri_x - x_step) * 65536);
                e->draw_values[RDV_TRI_Y] = (uint32_t)((int64_t)e->tri_y * 65536);
                e->draw_values[RDV_TRI_Z] = e->tri_val[0];
                e->draw_values[RDV_TRI_Q] = e->tri_val[1];
                e->draw_values[RDV_TRI_U] = e->tri_val[2];
                e->draw_values[RDV_TRI_V] = e->tri_val[3];
                e->draw_values[RDV_TRI_R] = (uint32_t)e->tri_cval[0];
                e->draw_values[RDV_TRI_A] = (uint32_t)e->tri_cval[1];
                e->draw_values[RDV_TRI_G] = (uint32_t)e->tri_cval[2];
                e->draw_values[RDV_TRI_B] = (uint32_t)e->tri_cval[3];
                e->draw_values[RDV_TRI_F] = (uint32_t)e->tri_cval[4];
                for (unsigned i = 0u; i < 3u; ++i)
                    e->draw_values[RDV_TRI_RS + i] = (uint32_t)e->tri_cval[5u + i];
                sync_triangle_shadow(e);
                emitted += chunk;
                if (e->tri_x == e->tri_end_x) {
                    e->tri_span = false;
                    e->tri_y += decreasing ? -1 : 1;
                }
                continue;
            }
            rdv_span_args sa;
            sa.x = e->tri_x;
            sa.y = e->tri_y;
            sa.x_step = x_step;
            sa.count = chunk;
            sa.base_color = base_color;
            sa.iter_d = iter_d;
            sa.iter_a = iter_a;
            sa.iter_f = iter_f;
            sa.z = e->tri_val[0];
            sa.q = e->tri_val[1];
            sa.u = e->tri_val[2];
            sa.v = e->tri_val[3];
            sa.dz = e->tri_step[0];
            sa.dq = e->tri_step[1];
            sa.du = e->tri_step[2];
            sa.dv = e->tri_step[3];
            sa.cr = e->tri_cval[0];
            sa.ca = e->tri_cval[1];
            sa.cg = e->tri_cval[2];
            sa.cb = e->tri_cval[3];
            sa.cf = e->tri_cval[4];
            sa.dcr = e->tri_cstep[0];
            sa.dca = e->tri_cstep[1];
            sa.dcg = e->tri_cstep[2];
            sa.dcb = e->tri_cstep[3];
            sa.dcf = e->tri_cstep[4];
            if (e->spec_en && iter_s) {
                memcpy(sa.specular, e->tri_cval + 5u, sizeof(sa.specular));
                memcpy(sa.specular_step, e->tri_cstep + 5u, sizeof(sa.specular_step));
            }
#ifdef RDV2X_THREADED_PIXELS
            if (batch_pixels) {
                rdv_pixel_batch_add(e, batch, &sa);
            } else
#endif
            {
                rc = rdv_software_pixel_span_fast(e, &sa);
                if (rc != RDV_OK) {
                    if (pin_owner)
                        rdv_pixel_jit_pin_end(&e->pjit_pinned, e->pjit_pin_idx, e->pjit_pin_stripe);
                    return rc;
                }
            }
            e->tri_x = sa.x;
            e->tri_val[0] = sa.z;
            e->tri_val[1] = sa.q;
            e->tri_val[2] = sa.u;
            e->tri_val[3] = sa.v;
            e->tri_cval[0] = sa.cr;
            e->tri_cval[1] = sa.ca;
            e->tri_cval[2] = sa.cg;
            e->tri_cval[3] = sa.cb;
            e->tri_cval[4] = sa.cf;
            emitted += chunk;
            if (chunk) {
                const int32_t last_x = sa.x - x_step;
                e->draw_values[RDV_TRI_X] = (uint32_t)((int64_t)last_x * 65536);
                e->draw_values[RDV_TRI_Y] = (uint32_t)((int64_t)e->tri_y * 65536);
                e->draw_values[RDV_TRI_Z] = sa.z - sa.dz;
                e->draw_values[RDV_TRI_Q] = sa.q - sa.dq;
                e->draw_values[RDV_TRI_U] = sa.u - sa.du;
                e->draw_values[RDV_TRI_V] = sa.v - sa.dv;
                e->draw_values[RDV_TRI_R] = (uint32_t)(iter_d ? sa.cr - sa.dcr : sa.cr);
                e->draw_values[RDV_TRI_A] = (uint32_t)(iter_a ? sa.ca - sa.dca : sa.ca);
                e->draw_values[RDV_TRI_G] = (uint32_t)(iter_d ? sa.cg - sa.dcg : sa.cg);
                e->draw_values[RDV_TRI_B] = (uint32_t)(iter_d ? sa.cb - sa.dcb : sa.cb);
                e->draw_values[RDV_TRI_F] = (uint32_t)(iter_f ? sa.cf - sa.dcf : sa.cf);
                for (unsigned i = 0u; i < 3u; ++i) {
                    const int64_t step = iter_s ? e->tri_cstep[5u + i] : 0;
                    e->tri_cval[5u + i] += step * (int64_t)chunk;
                    e->draw_values[RDV_TRI_RS + i] = (uint32_t)(e->tri_cval[5u + i] - step);
                }
                sync_triangle_shadow(e);
            }
            if (e->tri_x == e->tri_end_x) {
                e->tri_span = false;
                e->tri_y += decreasing ? -1 : 1;
            }
            continue;
        }

        uint32_t z = e->tri_val[0], q = e->tri_val[1], u = e->tri_val[2], v = e->tri_val[3];
        const uint32_t dz = e->tri_step[0], dq = e->tri_step[1], du = e->tri_step[2],
                       dv = e->tri_step[3];
        int64_t cr = e->tri_cval[0], ca = e->tri_cval[1], cg = e->tri_cval[2], cb = e->tri_cval[3];
        int64_t cf = e->tri_cval[4], crs = e->tri_cval[5], cgs = e->tri_cval[6],
                cbs = e->tri_cval[7];
        const int64_t dcr = e->tri_cstep[0], dca = e->tri_cstep[1], dcg = e->tri_cstep[2],
                      dcb = e->tri_cstep[3];
        const int64_t dcf = e->tri_cstep[4], dcrs = e->tri_cstep[5], dcgs = e->tri_cstep[6],
                      dcbs = e->tri_cstep[7];
        int32_t tx = e->tri_x;
        const int32_t end_x = e->tri_end_x;
        const int32_t ty = e->tri_y;

        if (!iter_f)
            e->draw_values[RDV_TRI_F] = (uint32_t)cf;
        if (!iter_s) {
            e->draw_values[RDV_TRI_RS] = (uint32_t)crs;
            e->draw_values[RDV_TRI_GS] = (uint32_t)cgs;
            e->draw_values[RDV_TRI_BS] = (uint32_t)cbs;
        }

        while (emitted < max_pixels && tx != end_x) {
            uint32_t color = base_color;
            if (iter_d) {
                color = (color & 0xff000000u) | (clamp_component(cr) << 16u) |
                        (clamp_component(cg) << 8u) | clamp_component(cb);
            }
            if (iter_a)
                color = (color & 0x00ffffffu) | (clamp_component(ca) << 24u);

            e->draw_values[RDV_TRI_Z] = z;
            e->draw_values[RDV_TRI_Q] = q;
            e->draw_values[RDV_TRI_U] = u;
            e->draw_values[RDV_TRI_V] = v;
            if (iter_f)
                e->draw_values[RDV_TRI_F] = (uint32_t)cf;
            if (iter_s) {
                e->draw_values[RDV_TRI_RS] = (uint32_t)crs;
                e->draw_values[RDV_TRI_GS] = (uint32_t)cgs;
                e->draw_values[RDV_TRI_BS] = (uint32_t)cbs;
            }

            rc = rdv_software_pixel(e, swap ? ty : tx, swap ? tx : ty, color);
            if (rc != RDV_OK) {
                e->tri_x = tx;
                e->tri_val[0] = z;
                e->tri_val[1] = q;
                e->tri_val[2] = u;
                e->tri_val[3] = v;
                e->tri_cval[0] = cr;
                e->tri_cval[1] = ca;
                e->tri_cval[2] = cg;
                e->tri_cval[3] = cb;
                e->tri_cval[4] = cf;
                e->tri_cval[5] = crs;
                e->tri_cval[6] = cgs;
                e->tri_cval[7] = cbs;
                e->draw_values[RDV_TRI_X] = (uint32_t)((int64_t)(swap ? ty : tx) * 65536);
                e->draw_values[RDV_TRI_Y] = (uint32_t)((int64_t)(swap ? tx : ty) * 65536);
                sync_triangle_shadow(e);
                return rc;
            }

            wrote_any = true;
            ++emitted;
            tx += x_step;
            z += dz;
            q += dq;
            u += du;
            v += dv;
            if (iter_d) {
                cr += dcr;
                cg += dcg;
                cb += dcb;
            }
            if (iter_a)
                ca += dca;
            if (iter_f)
                cf += dcf;
            if (iter_s) {
                crs += dcrs;
                cgs += dcgs;
                cbs += dcbs;
            }
        }

        e->tri_x = tx;
        e->tri_val[0] = z;
        e->tri_val[1] = q;
        e->tri_val[2] = u;
        e->tri_val[3] = v;
        e->tri_cval[0] = cr;
        e->tri_cval[1] = ca;
        e->tri_cval[2] = cg;
        e->tri_cval[3] = cb;
        e->tri_cval[4] = cf;
        e->tri_cval[5] = crs;
        e->tri_cval[6] = cgs;
        e->tri_cval[7] = cbs;
        if (wrote_any) {
            const int32_t last_x = tx - x_step;
            e->draw_values[RDV_TRI_X] = (uint32_t)((int64_t)(swap ? ty : last_x) * 65536);
            e->draw_values[RDV_TRI_Y] = (uint32_t)((int64_t)(swap ? last_x : ty) * 65536);
            e->draw_values[RDV_TRI_R] = (uint32_t)(iter_d ? cr - dcr : cr);
            e->draw_values[RDV_TRI_A] = (uint32_t)(iter_a ? ca - dca : ca);
            e->draw_values[RDV_TRI_G] = (uint32_t)(iter_d ? cg - dcg : cg);
            e->draw_values[RDV_TRI_B] = (uint32_t)(iter_d ? cb - dcb : cb);
            sync_triangle_shadow(e);
        }
        if (tx == end_x) {
            e->tri_span = false;
            e->tri_y += decreasing ? -1 : 1;
        }
    }
#ifdef RDV2X_THREADED_PIXELS
    if (batch_pixels)
        rdv_pixel_batch_flush(e, batch);
#endif
    if (pin_owner)
        rdv_pixel_jit_pin_end(&e->pjit_pinned, e->pjit_pin_idx, e->pjit_pin_stripe);
    if (emitted_out)
        *emitted_out = emitted;
    return RDV_OK;
}

static rdv_result emit_edge_pixel(rdv_software_graphics *e, const uint32_t *t, int32_t x, int32_t y,
                                  int64_t row_distance, int64_t horizontal, int64_t xspc,
                                  bool use_edge_grad, bool use_span_grad, bool swap,
                                  uint8_t coverage) {
    int64_t rows = floor_div65536(row_distance);
    uint32_t color = assemble_color(e, t, rows, horizontal, use_edge_grad, use_span_grad);

    e->draw_values[RDV_TRI_X] = (uint32_t)((int64_t)(swap ? y : x) * 65536);
    e->draw_values[RDV_TRI_Y] = (uint32_t)((int64_t)(swap ? x : y) * 65536);
    eval_subpixel_params(e, t, row_distance, xspc, horizontal, use_edge_grad, use_span_grad);
    return rdv_software_pixel_coverage(e, swap ? y : x, swap ? x : y, color, coverage);
}

static rdv_result dot_tick(rdv_software_graphics *e, const uint32_t *t, bool swap) {
    const bool permissive = e->pixel_state && e->pixel_state->permissive_hardware;
    int64_t x = ceil_fixed((int32_t)t[0]);
    int64_t y = ceil_fixed((int32_t)t[1]);
    rdv_result rc;
    if (e->tri_span) {
        finish_triangle_command(e);
        return RDV_OK;
    }
    if (x < INT32_MIN || x > INT32_MAX || y < INT32_MIN || y > INT32_MAX) {
        if (permissive) {
            e->tri_span = true;
            return RDV_OK;
        }
        return RDV_ERR_CONFIG;
    }
    /* Table 2.10f: dot uses neither edge nor span gradients or subpixel correction. */
    rc = emit_edge_pixel(e, t, (int32_t)x, (int32_t)y, 0, 0, 0, false, false, swap, 255u);
    if (rc == RDV_OK)
        e->tri_span = true;
    return rc;
}

static rdv_result span_tick(rdv_software_graphics *e, const uint32_t *t, bool backwards,
                            bool swap) {
    const bool permissive = e->pixel_state && e->pixel_state->permissive_hardware;
    int64_t left, right, offset, xspc;
    rdv_result rc;
    if (!e->tri_span) {
        left = ceil_fixed((int32_t)t[0]);
        right = ceil_fixed((int32_t)t[16]);
        if (permissive && !e->pat_en) {
            const int32_t cx0 = swap ? e->scissor_y0 : e->scissor_x0;
            const int32_t cx1 = swap ? e->scissor_y1 : e->scissor_x1;
            int64_t sx = backwards ? left - 1 : left;
            int64_t ex = backwards ? right - 1 : right;
            if ((!backwards && sx >= ex) || (backwards && sx <= ex)) {
                finish_triangle_command(e);
                return RDV_OK;
            }
            if (!backwards) {
                if (sx < cx0)
                    sx = cx0;
                if (ex > cx1)
                    ex = cx1;
                if (sx >= ex) {
                    finish_triangle_command(e);
                    return RDV_OK;
                }
            } else {
                if (sx >= cx1)
                    sx = cx1 - 1;
                if (ex < cx0 - 1)
                    ex = cx0 - 1;
                if (sx <= ex) {
                    finish_triangle_command(e);
                    return RDV_OK;
                }
            }
            e->tri_x = (int32_t)sx;
            e->tri_end_x = (int32_t)ex;
            e->initial_x = (uint32_t)(int32_t)(backwards ? left - 1 : left);
            e->tri_span = true;
        } else {
            if (left < INT32_MIN || left > INT32_MAX || right < INT32_MIN || right > INT32_MAX) {
                if (permissive) {
                    finish_triangle_command(e);
                    return RDV_OK;
                }
                return RDV_ERR_CONFIG;
            }
            e->tri_x = (int32_t)(backwards ? left - 1 : left);
            e->tri_end_x = (int32_t)(backwards ? right - 1 : right);
            e->initial_x = (uint32_t)e->tri_x;
            if ((!backwards && e->tri_x >= e->tri_end_x) ||
                (backwards && e->tri_x <= e->tri_end_x)) {
                finish_triangle_command(e);
                return RDV_OK;
            }
            if ((int64_t)e->tri_x - e->tri_end_x > 65536 ||
                (int64_t)e->tri_end_x - e->tri_x > 65536) {
                if (permissive) {
                    finish_triangle_command(e);
                    return RDV_OK;
                }
                return RDV_ERR_CONFIG;
            }
            e->tri_span = true;
        }
    }
    offset = backwards ? (int64_t)(int32_t)e->initial_x - e->tri_x
                       : (int64_t)e->tri_x - (int32_t)e->initial_x;
    /* Table 2.10f: span uses span gradient and X subpixel correction, not edge gradient. */
    xspc = backwards ? (int64_t)(int32_t)t[0] - (int64_t)(int32_t)e->initial_x * 65536
                     : (int64_t)(int32_t)e->initial_x * 65536 - (int64_t)(int32_t)t[0];
    rc = emit_edge_pixel(e, t, e->tri_x, e->tri_y, 0, offset, xspc, false, true, swap, 255u);
    if (rc != RDV_OK)
        return rc;
    e->tri_x += backwards ? -1 : 1;
    if (e->tri_x == e->tri_end_x)
        finish_triangle_command(e);
    return RDV_OK;
}

static rdv_result line_tick(rdv_software_graphics *e, const uint32_t *t, bool decreasing,
                            bool swap) {
    const bool permissive = e->pixel_state && e->pixel_state->permissive_hardware;
    int64_t yfixed, row_distance, xedge;
    int64_t x;
    rdv_result rc;
    if ((!decreasing && e->tri_y >= e->tri_end_y) || (decreasing && e->tri_y <= e->tri_end_y)) {
        finish_triangle_command(e);
        return RDV_OK;
    }
    yfixed = (int64_t)e->tri_y * 65536;
    row_distance = decreasing ? (int32_t)t[1] - yfixed : yfixed - (int32_t)t[1];
    xedge = edge_x(t[0], t[14], row_distance);
    x = decreasing ? floor_div65536(xedge) : -floor_div65536(-xedge);
    if (x < INT32_MIN || x > INT32_MAX) {
        if (permissive) {
            e->tri_y += decreasing ? -1 : 1;
            return RDV_OK;
        }
        return RDV_ERR_CONFIG;
    }
    /* Table 2.10f: line uses edge gradient and Y subpixel correction only. */
    rc = emit_edge_pixel(e, t, (int32_t)x, e->tri_y, row_distance, 0, 0, true, false, swap, 255u);
    if (rc == RDV_OK)
        e->tri_y += decreasing ? -1 : 1;
    return rc;
}

static rdv_result aaedge_tick(rdv_software_graphics *e, const uint32_t *t, bool swap,
                              bool decreasing) {
    const bool permissive = e->pixel_state && e->pixel_state->permissive_hardware;
    int64_t yfixed, row_distance, xedge, left, fraction;
    uint8_t left_coverage, right_coverage;
    rdv_result rc;

    if ((!decreasing && e->tri_y >= e->tri_end_y) || (decreasing && e->tri_y <= e->tri_end_y)) {
        finish_triangle_command(e);
        return RDV_OK;
    }
    yfixed = (int64_t)e->tri_y * 65536;
    row_distance = decreasing ? (int32_t)t[1] - yfixed : yfixed - (int32_t)t[1];
    xedge = edge_x(t[0], t[14], row_distance);
    left = floor_div65536(xedge);
    if (left < INT32_MIN || left >= INT32_MAX) {
        if (permissive) {
            e->tri_y += decreasing ? -1 : 1;
            return RDV_OK;
        }
        return RDV_ERR_CONFIG;
    }
    fraction = xedge - left * 65536;
    /* RDV-EVID-095 E1 profile: linear Wu-style coverage across the two
     * columns straddling the subpixel edge. Rev B gives no coverage equation. */
    right_coverage = (uint8_t)((fraction * 255 + 32768) >> 16);
    left_coverage = (uint8_t)(255u - right_coverage);
    /* Table 2.10f: aaedge uses edge gradient and Y subpixel correction only. */
    if (left_coverage != 0u) {
        rc = emit_edge_pixel(e, t, (int32_t)left, e->tri_y, row_distance, 0, 0, true, false, swap,
                             left_coverage);
        if (rc != RDV_OK)
            return rc;
    }
    if (right_coverage != 0u) {
        rc = emit_edge_pixel(e, t, (int32_t)(left + 1), e->tri_y, row_distance, 0, 0, true, false,
                             swap, right_coverage);
        if (rc != RDV_OK)
            return rc;
    }
    e->tri_y += decreasing ? -1 : 1;
    return RDV_OK;
}

static rdv_result triangle_burst_counted(rdv_software_graphics *e, unsigned max_pixels,
                                         unsigned *emitted_out, uint64_t *timing_cycle,
                                         struct rdv_pixel_batch *batch) {
    const uint32_t *t = e->packet.triangle_registers;
    const bool permissive = e->pixel_state && e->pixel_state->permissive_hardware;
    uint32_t dx = t[32];
    unsigned primitive = (dx >> 1u) & 7u;
    bool decreasing = (dx & 1u) != 0u;
    bool backwards = (dx >> 31u) != 0u;
    bool swap = (dx & 32u) != 0u || (e->packet.drawctl & 0x1000u) != 0u;

    if (emitted_out)
        *emitted_out = 0u;

    if (primitive == 0u)
        return triangle_burst(e, t, backwards, swap, decreasing, max_pixels, emitted_out,
                              timing_cycle, batch);

    unsigned step = 0u;
    for (; step < max_pixels && e->active; ++step) {
        rdv_result rc;
        switch (primitive) {
        case 1u:
            rc = line_tick(e, t, decreasing, swap);
            break;
        case 2u:
            rc = span_tick(e, t, backwards, swap);
            break;
        case 3u:
            rc = dot_tick(e, t, swap);
            break;
        case 5u:
            rc = aaedge_tick(e, t, swap, decreasing);
            break;
        default:
            if (permissive) {
                finish_triangle_command(e);
                rc = RDV_OK;
                break;
            }
            return RDV_ERR_CONFIG;
        }
        if (rc != RDV_OK) {
            if (emitted_out)
                *emitted_out = step;
            return rc;
        }
    }
    if (emitted_out)
        *emitted_out = step;
    return RDV_OK;
}

rdv_result rdv_software_triangle_burst(rdv_software_graphics *e, unsigned max_pixels) {
    return triangle_burst_counted(e, max_pixels, NULL, NULL, NULL);
}

rdv_result rdv_software_triangle_tick(rdv_software_graphics *e) {
    return rdv_software_triangle_burst(e, 1u);
}

rdv_result rdv_software_triangle_clock(rdv_software_graphics *e, uint64_t cycle) {
    const uint32_t *t = e->packet.triangle_registers;
    const bool decreasing = (t[32] & 1u) != 0u;
    rdv_result rc = RDV_OK;

    if (e->span_startup_remaining) {
        if (--e->span_startup_remaining)
            return RDV_OK;
    } else if (e->tri_span) {
        if (e->fabric && e->fabric->cfg.pixel_burst_bytes) {
            if (!e->span_batch_pixels)
                e->span_batch_clocks = rdv_software_triangle_span_clocks(
                    e, (t[32] >> 31u) != 0u, cycle, &e->span_batch_pixels);
            e->span_bus_credit += e->span_batch_pixels;
            if (e->span_bus_credit < e->span_batch_clocks)
                return RDV_OK;
            e->span_bus_credit -= e->span_batch_clocks;
        }
        rc = rdv_software_triangle_tick(e);
        if (!e->tri_span) {
            e->span_bus_credit = 0u;
            e->span_batch_clocks = e->span_batch_pixels = 0u;
        }
    } else {
        const bool backwards = (t[32] >> 31u) != 0u;
        const bool swap = (t[32] & 32u) != 0u || (e->packet.drawctl & 0x1000u) != 0u;
        rc = triangle_setup_span(e, t, backwards, swap, decreasing, false);
    }
    if (rc == RDV_OK && e->active && !e->tri_span &&
        (decreasing ? e->tri_y <= e->tri_end_y : e->tri_y >= e->tri_end_y))
        finish_triangle_command(e);
    return rc;
}

static rdv_result fast_triangle_timed(rdv_software_graphics *e, const rdv_graphics_packet *p,
                                      unsigned *pixels_out, uint64_t start, uint64_t *elapsed,
                                      struct rdv_pixel_batch *batch) {
    uint64_t tok = 0u;
    if (pixels_out)
        *pixels_out = 0u;
    if (!e || !e->risc || !p || e->active)
        return RDV_ERR_CONFIG;
    rdv_result rc = rdv_software_draw_submit(e, p, &tok);
    if (rc != RDV_OK)
        return rc;
    if (e->perspective_profile == RDV_PERSPECTIVE_PATENT_CANDIDATE && e->risc->seed_rom &&
        e->risc->seed_rom_count == RDV_SEED_ROM_WORDS &&
        e->risc->seed_origin != RDV_SEED_PATENT_CANDIDATE)
        e->perspective_profile = RDV_PERSPECTIVE_SEED_ROM;
    e->active_perspective_profile = e->perspective_profile;
    e->active_seed_rom = e->risc->seed_rom;
    e->active_seed_rom_count = e->risc->seed_rom_count;
    e->active_seed_origin = e->risc->seed_origin;

    const int32_t first_line = e->tri_y;
    const bool area = rdv_is_area_triangle(p);
    uint64_t timing_cycle = start + RDV_TRIANGLE_SETUP_CLOCKS;
    const bool timed = elapsed && area && e->fabric && e->fabric->cfg.pixel_burst_bytes;
    e->tri_scanlines = 0u;
    uint64_t total_pixels = 0u;
    while (e->active) {
        unsigned chunk_px = 0u;
        rc = triangle_burst_counted(e, 65536u, &chunk_px, timed ? &timing_cycle : NULL, batch);
        total_pixels += chunk_px;
        if (rc != RDV_OK) {
            e->active = false;
            return rc;
        }
    }
    if (pixels_out)
        *pixels_out = total_pixels > UINT32_MAX ? UINT32_MAX : (unsigned)total_pixels;
    if (area) {
        const int64_t delta = (int64_t)e->tri_y - first_line;
        e->tri_scanlines = (unsigned)(delta < 0 ? -delta : delta);
    }
    if (elapsed) {
        if (timed)
            *elapsed = timing_cycle - start;
        else if (area)
            *elapsed = RDV_TRIANGLE_SETUP_CLOCKS + e->tri_scanlines + total_pixels;
        else
            *elapsed = total_pixels * ((e->blend_en || (e->zmode && e->zwrite)) ? 2u : 1u);
    }
    return RDV_OK;
}

rdv_result rdv_software_fast_triangle_timed(rdv_software_graphics *e, const rdv_graphics_packet *p,
                                            unsigned *pixels_out, uint64_t start,
                                            uint64_t *elapsed) {
    return fast_triangle_timed(e, p, pixels_out, start, elapsed, NULL);
}

#ifdef RDV2X_THREADED_PIXELS
rdv_result rdv_software_fast_triangle_timed_threaded(rdv_software_graphics *e,
                                                     const rdv_graphics_packet *p,
                                                     unsigned *pixels_out, uint64_t start,
                                                     uint64_t *elapsed,
                                                     struct rdv_pixel_worker *worker) {
    rdv_pixel_batch batch;
    batch.worker = worker;
    batch.rows = batch.pixels = batch.staging = batch.job.rows = 0u;
    return fast_triangle_timed(e, p, pixels_out, start, elapsed, &batch);
}
#endif

rdv_result rdv_software_graphics_fast_triangle(rdv_software_graphics *e,
                                               const rdv_graphics_packet *p,
                                               unsigned *pixels_out) {
    return rdv_software_fast_triangle_timed(e, p, pixels_out, 0u, NULL);
}
