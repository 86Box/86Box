/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-085/086: private functional renderer interface.
 */
#ifndef RDV_SOFTWARE_INTERNAL_H
#define RDV_SOFTWARE_INTERNAL_H
#include "rdv2x/software_graphics.h"
#include "software_perspective.h"
#include <string.h>
#if defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>
#endif

/* Rev B Tables 4.1 and 4.5. Packed 4-bit textures are addressed separately. */
static inline unsigned rdv_software_format_bytes(unsigned format) {
    return format >= 1u && format <= 3u   ? 1u
           : format >= 4u && format <= 6u ? 2u
           : format == 12u                ? 4u
                                          : 0u;
}

/* The span kernels read whole texels directly. A wrapped address is safe
 * when every texel is naturally aligned (the source pitch is a multiple
 * of four). Otherwise prove the entire programmed texture fits, including
 * the adjacent bilinear taps. The scalar path handles partial texels. */
static inline bool rdv_span_texture_bounded(const rdv_software_graphics *e) {
    if (!e->src_func)
        return true;
    const rdv_memory *m = e->risc->memory;
    const uint32_t base = e->pixel[0];
    const unsigned bytes = rdv_software_format_bytes(e->src_fmt);
    if (m->wrap_local && (!bytes || !(base & (bytes - 1u))))
        return true;
    const uint32_t width = e->uv_mask[0] + 1u;
    const uint64_t end = (uint64_t)base + (uint64_t)e->uv_mask[1] * e->src_stride +
                         (bytes ? (uint64_t)width * bytes : (width + 1u) / 2u);
    return end <= m->local_bytes && end <= RDV_LOCAL_MAX;
}

/* Internal comparison mode outside the guest's three-bit ZBufMode field. */
enum { RDV_Z_LEQUAL_PLUS_ONE = 8 };

static inline bool rdv_has_custom_pixel_timing(const rdv_software_graphics *e) {
    if (!e->risc->custom_profile)
        return false;
    const rvux_pixel_operation *op = &e->risc->profile.pixel.opcode[e->packet.opcode];
    return e->profile_startup_wait || e->profile_beat_wait || op->startup_wait || op->beat_clocks;
}
rdv_result rdv_software_draw_submit(rdv_software_graphics *, const rdv_graphics_packet *,
                                    uint64_t *);
rdv_result rdv_software_draw_tick(rdv_software_graphics *);
rdv_result rdv_software_draw_burst(rdv_software_graphics *, unsigned max_pixels);
rdv_result rdv_software_pixel(rdv_software_graphics *, int32_t, int32_t, uint32_t);
/* The caller has validated native RGB565 mode and both unwrapped word ranges. */
void rdv_software_pixel_copy565(rdv_software_graphics *, uint32_t source, uint32_t destination);
void rdv_software_pixel_span_copy565(rdv_software_graphics *, uint32_t source_row,
                                      uint32_t destination, uint32_t destination_step,
                                      uint32_t u, uint32_t du, unsigned count);
rdv_result rdv_software_pixel_coverage(rdv_software_graphics *, int32_t, int32_t, uint32_t,
                                       uint8_t);
typedef struct rdv_span_args {
    int32_t x, y, x_step;
    unsigned count;
    uint32_t base_color;
    bool iter_d, iter_a, iter_f;
    uint32_t z, q, u, v;
    uint32_t dz, dq, du, dv;
    int64_t cr, ca, cg, cb, cf;
    int64_t dcr, dca, dcg, dcb, dcf;
    /* Only read for a specular triangle with IterS set. */
    int64_t specular[3], specular_step[3];
} rdv_span_args;
rdv_result rdv_software_pixel_span_fast(rdv_software_graphics *, rdv_span_args *);
bool rdv_software_pixel_flat_span(rdv_software_graphics *, unsigned x, unsigned y,
                                  unsigned count, uint32_t color);
uint32_t rdv_software_foreground(const rdv_software_graphics *, uint32_t);
rdv_result rdv_software_triangle_tick(rdv_software_graphics *);
rdv_result rdv_software_triangle_burst(rdv_software_graphics *, unsigned max_pixels);
rdv_result rdv_software_triangle_clock(rdv_software_graphics *, uint64_t cycle);
rdv_result rdv_software_fast_triangle_timed(rdv_software_graphics *, const rdv_graphics_packet *,
                                            unsigned *pixels, uint64_t start, uint64_t *elapsed);
struct rdv_pixel_worker;
#ifdef RDV2X_THREADED_PIXELS
rdv_result rdv_software_fast_draw_threaded(rdv_software_graphics *, const rdv_graphics_packet *,
                                         unsigned *pixels, struct rdv_pixel_worker *);
rdv_result rdv_software_fast_triangle_timed_threaded(rdv_software_graphics *,
                                                     const rdv_graphics_packet *, unsigned *pixels,
                                                     uint64_t start, uint64_t *elapsed,
                                                     struct rdv_pixel_worker *);
#endif
unsigned rdv_software_rdraw_bus_bytes(const rdv_software_graphics *);
unsigned rdv_software_rdraw_clocks(const rdv_software_graphics *, unsigned pixels, uint64_t start);
unsigned rdv_software_triangle_span_clocks(const rdv_software_graphics *, bool backwards,
                                           uint64_t start, unsigned *pixels);
uint64_t rdv_software_fill_memory_ready(const rdv_software_graphics *, const rdv_graphics_packet *,
                                        uint32_t address, unsigned pixels, uint64_t start);
void rdv_software_texture_timing_rows(const rdv_software_graphics *, uint32_t q, uint32_t u,
                                       uint32_t v, uint32_t addresses[2]);

/* RDV-EVID-219: four setup clocks, including the RISC issue clock. */
enum { RDV_TRIANGLE_SETUP_CLOCKS = 3u };

static inline bool rdv_is_area_triangle(const rdv_graphics_packet *packet) {
    return ((packet->triangle_registers[32] >> 1u) & 7u) == 0u;
}

static inline bool rdv_is_parameterized_span(const rdv_software_graphics *e) {
    return e->packet.kind == RDV_IC_DRAW && e->packet.repeated && !e->parallel;
}

/* Rev B §2.9: 2 + 2*ParamPairs startup clocks. One is the RISC issue
 * clock, and the remaining startup clocks precede pixel iteration. */
static inline unsigned rdv_rdraw_setup_clocks(const rdv_software_graphics *e) {
    return 1u + 2u * e->packet.parameter_pairs;
}

static inline uint64_t rdv_rdraw_scaled_pixel_bytes(const rdv_software_graphics *e,
                                                     unsigned bytes) {
    return (uint64_t)bytes * (e->memory_clock_divisor ? e->memory_clock_divisor : 1u);
}

/* Rev B §2.8: one 32-bit destination word per parallel span clock. */
static inline unsigned rdv_parallel_word_lanes(unsigned bpp) {
    return bpp == 1u ? 4u : bpp == 2u ? 2u : 1u;
}

static inline unsigned rdv_parallel_pixels_to_boundary(unsigned lanes, uint32_t x, bool reverse) {
    const unsigned lane = (x >> 16u) & (lanes - 1u);
    return reverse ? lane + 1u : lanes - lane;
}

/* Store a packed big-endian pixel across a contiguous, prevalidated range. */
static inline void rdv_software_solid_span(uint8_t *dst, unsigned bpp, unsigned count,
                                           uint32_t pixel) {
    if (bpp == 1u) {
        memset(dst, (uint8_t)pixel, count);
        return;
    }
    uint64_t pattern;
    if (bpp == 2u) {
        const uint8_t bytes[] = {(uint8_t)(pixel >> 8u), (uint8_t)pixel};
        if (bytes[0] == bytes[1]) {
            memset(dst, bytes[0], (size_t)count * 2u);
            return;
        }
        uint16_t native;
        memcpy(&native, bytes, sizeof(native));
        pattern = UINT64_C(0x0001000100010001) * native;
    } else {
        const uint8_t bytes[] = {(uint8_t)(pixel >> 24u), (uint8_t)(pixel >> 16u),
                                 (uint8_t)(pixel >> 8u), (uint8_t)pixel};
        uint32_t native;
        memcpy(&native, bytes, sizeof(native));
        pattern = UINT64_C(0x0000000100000001) * native;
    }
    size_t bytes_left = (size_t)count * bpp;
#if defined(__x86_64__) || defined(_M_X64)
    if (bytes_left >= 16u) {
        const __m128i lanes = _mm_set1_epi64x((int64_t)pattern);
        do {
            _mm_storeu_si128((__m128i *)(void *)dst, lanes);
            dst += 16u;
            bytes_left -= 16u;
        } while (bytes_left >= 16u);
    }
#endif
    while (bytes_left >= sizeof(pattern)) {
        memcpy(dst, &pattern, sizeof(pattern));
        dst += sizeof(pattern);
        bytes_left -= sizeof(pattern);
    }
    if (bytes_left)
        memcpy(dst, &pattern, bytes_left);
}
#endif
