/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-085: V2200 Rev B sections 4.1-4.14.
 * Functional one-pixel software pipeline. Arithmetic called out as
 * reconstruction policy is not claimed to match undocumented silicon precision.
 */
#include "rdv2x/pixel_registers.h"
#include "rdv2x/seed_rom.h"
#include "software_internal.h"
#include "software_pixel_jit.h"
#include "software_triangle.h"
#include <limits.h>
#include <string.h>

#if defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>
#elif defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#endif

enum { PX_X, PX_Y, PX_Z, PX_Q, PX_R, PX_A, PX_G, PX_B, PX_F, PX_U, PX_V, PX_I, PX_NONE = 255 };

static inline uint32_t swap_rb(uint32_t color) {
    return (color & 0xff00ff00u) | ((color & 255u) << 16u) | ((color >> 16u) & 255u);
}
static inline unsigned expand(unsigned value, unsigned bits, bool no_pad) {
    if (no_pad)
        return value << (8u - bits);
    /* Rev B Tables 4.1 and 4.4: scale to 255 with rounding. Callers pass constant widths. */
    /* These products equal rounded 255*v/31 and 255*v/63 for every input
     * in the respective 5-bit and 6-bit channel ranges. */
    if (bits == 5u)
        return (value * 527u + 23u) >> 6u;
    if (bits == 6u)
        return (value * 259u + 33u) >> 6u;
    const unsigned maximum = (1u << bits) - 1u;
    return (value * 255u + maximum / 2u) / maximum;
}
static inline uint32_t unpack(uint32_t value, unsigned format, bool no_pad) {
    unsigned a = 255u, r = 0u, g = 0u, b = 0u;
    switch (format) {
    case 1u:
        r = expand((value >> 5u) & 7u, 3u, no_pad);
        g = expand((value >> 2u) & 7u, 3u, no_pad);
        b = expand(value & 3u, 2u, no_pad);
        break;
    case 2u:
        r = g = b = value & 255u;
        break;
    case 3u:
        a = value & 255u;
        r = g = b = 255u;
        break;
    case 4u:
        r = expand((value >> 11u) & 31u, 5u, no_pad);
        g = expand((value >> 5u) & 63u, 6u, no_pad);
        b = expand(value & 31u, 5u, no_pad);
        break;
    case 5u:
        a = expand((value >> 12u) & 15u, 4u, no_pad);
        r = expand((value >> 8u) & 15u, 4u, no_pad);
        g = expand((value >> 4u) & 15u, 4u, no_pad);
        b = expand(value & 15u, 4u, no_pad);
        break;
    case 6u:
        a = (value & 0x8000u) ? 255u : 0u;
        r = expand((value >> 10u) & 31u, 5u, no_pad);
        g = expand((value >> 5u) & 31u, 5u, no_pad);
        b = expand(value & 31u, 5u, no_pad);
        break;
    case 12u:
        return value;
    default:
        return 0u;
    }
    return (a << 24u) | (r << 16u) | (g << 8u) | b;
}

static inline uint32_t unpack_ordered(uint32_t value, unsigned format, bool no_pad, bool bgr) {
    if (!bgr)
        return unpack(value, format, no_pad);
    /* Rev B §§4.1, 4.4: BGR moves red to the low bits. In the 8-bit
     * format, red keeps three bits and blue keeps two (BBGGGRRR). */
    if (format == 1u) {
        const uint32_t rgb = ((value & 7u) << 5u) | ((value & 0x38u) >> 1u) | ((value >> 6u) & 3u);
        return unpack(rgb, format, no_pad);
    }
    return swap_rb(unpack(value, format, no_pad));
}

static inline unsigned quantize(unsigned value, unsigned bits, unsigned dither) {
    unsigned shift = 8u - bits;
    unsigned add = shift >= 4u ? dither << (shift - 4u) : dither >> (4u - shift);
    value += add;
    return (value > 255u ? 255u : value) >> shift;
}
static inline uint32_t pack(uint32_t color, unsigned format, unsigned dither) {
    unsigned a = color >> 24u, r = (color >> 16u) & 255u;
    unsigned g = (color >> 8u) & 255u, b = color & 255u;
    switch (format) {
    case 1u:
        return (quantize(r, 3u, dither) << 5u) | (quantize(g, 3u, dither) << 2u) |
               quantize(b, 2u, dither);
    case 2u:
        return r;
    case 3u:
        return a;
    case 4u:
        return (quantize(r, 5u, dither) << 11u) | (quantize(g, 6u, dither) << 5u) |
               quantize(b, 5u, dither);
    case 5u:
        return ((a >> 4u) << 12u) | (quantize(r, 4u, dither) << 8u) |
               (quantize(g, 4u, dither) << 4u) | quantize(b, 4u, dither);
    case 6u:
        return ((a >> 7u) << 15u) | (quantize(r, 5u, dither) << 10u) |
               (quantize(g, 5u, dither) << 5u) | quantize(b, 5u, dither);
    case 12u:
        return color;
    default:
        return 0u;
    }
}

static inline uint32_t pack_ordered(uint32_t color, unsigned format, unsigned dither, bool bgr) {
    if (!bgr)
        return pack(color, format, dither);
    if (format == 1u) {
        const uint32_t rgb = pack(color, format, dither);
        return ((rgb & 3u) << 6u) | ((rgb & 0x1cu) << 1u) | (rgb >> 5u);
    }
    return pack(swap_rb(color), format, dither);
}

/* RDV-EVID-161: conversion to the destination format occurs after shading. */
static inline uint32_t resolve_scalar_8bpp_color(const rdv_software_graphics *e, uint32_t value,
                                                 bool is_fg) {
    /* In 8bpp (DstFmt == 2), V20002D.UC (MonoSourceBlt, BltDIB1, PL_GetColors)
     * writes the raw 8-bit palette index in bits 7:0 of FGColor/BGColor for
     * scalar TRI/LINE draws, often leaving dirty upper bytes from 16-bit GDI
     * drivers (e.g. 0x00FD0007 or 0x0000FFFF). Such values have a zero alpha
     * byte; expand their low byte so pack(..., 2, ...) emits the exact index.
     * Canonical ARGB values with nonzero alpha continue through normal packing. */
    if (e && !e->parallel && e->dst_fmt == 2u && e->pixel_state &&
        e->pixel_state->permissive_hardware && (!is_fg || !e->foreground_argb) &&
        (value >> 24u) == 0u)
        return 0xff000000u | ((value & 255u) * 0x010101u);
    return value;
}
uint32_t rdv_software_foreground(const rdv_software_graphics *e, uint32_t value) {
    /* Single-pixel FGColor is canonical 8888 ARGB regardless of DstFmt
     * (Rev B §4.9). Parallel draw keeps its native packed lanes for the
     * destination-address lane extraction in rdv_software_pixel_coverage. */
    return resolve_scalar_8bpp_color(e, value, true);
}
/* Explicit reconstruction policy where RevB specifies normalized equations
 * without product precision: sum exact integer products, then round once to
 * nearest /255 (ties are impossible for an odd denominator). Not silicon
 * validated. This policy also defines Decal/Modulate texture quantization. */
static inline unsigned normalized(unsigned numerator) {
    /* Bit-exact for all 0 <= numerator <= 65025 (255*255) with zero division. */
    if (numerator <= 65025u) {
        unsigned t = numerator + 128u;
        return (t + (t >> 8u)) >> 8u;
    }
    return (numerator + 127u) / 255u;
}
static int32_t blend_factor(unsigned factor, bool source_side, uint32_t source,
                            uint32_t destination, unsigned shift) {
    unsigned s = (source >> shift) & 255u, d = (destination >> shift) & 255u;
    switch (factor) {
    case 0u:
        return (int32_t)(source_side ? d : s);
    case 1u:
        return 255 - (int32_t)(source_side ? d : s);
    case 2u:
        return (int32_t)(source >> 24u);
    case 3u:
        return 255 - (int32_t)(source >> 24u);
    case 4u:
        return (int32_t)(destination >> 24u);
    case 5u:
        return 255 - (int32_t)(destination >> 24u);
    case 6u:
        return 0u;
    case 7u:
        return 255u;
    case 8u:
    case 9u: {
        unsigned sat = (source >> 24u) < 255u - (destination >> 24u) ? (source >> 24u)
                                                                     : 255u - (destination >> 24u);
        if (shift == 24u)
            sat = 255u;
        return factor == 8u ? (int32_t)sat : (int32_t)(255u - sat);
    }
    case 10u:
        return (int32_t)(source_side ? s : d);
    case 11u:
        return 255 - (int32_t)(source_side ? s : d);
    case 15u:
        return (int32_t)(source_side ? s : d) * 2 - 255;
    default:
        return 255;
    }
}

static inline uint32_t blend_pixel_fast(uint32_t color, uint32_t destination_color,
                                        unsigned src_f, unsigned dst_f);
#if defined(__x86_64__) || defined(_M_X64)
static inline uint32_t blend_alpha_sse2(uint32_t src, uint32_t dst, unsigned alpha);
#elif defined(__aarch64__) || defined(_M_ARM64)
static inline uint32_t blend_alpha_neon(uint32_t src, uint32_t dst, unsigned alpha);
#endif
static inline uint32_t rop(unsigned mode, uint32_t s, uint32_t d) {
    if (mode == 12u)
        return s;
    {
        uint32_t result = 0u;
        if (mode & 1u)
            result |= ~s & ~d;
        if (mode & 2u)
            result |= ~s & d;
        if (mode & 4u)
            result |= s & ~d;
        if (mode & 8u)
            result |= s & d;
        return result;
    }
}
static inline int32_t floor_div_s32(int32_t value, int32_t divisor) {
    return value >= 0 ? value / divisor : -((-value + divisor - 1) / divisor);
}
static inline bool wrap_local_address(const rdv_software_graphics *e, uint64_t address,
                                      unsigned bytes, uint32_t *out) {
    const rdv_memory *m = e->risc->memory;
    const size_t local_bytes = m->local_bytes;
    if (!local_bytes || bytes > local_bytes)
        return false;
    if (address + bytes <= local_bytes && address + bytes <= RDV_LOCAL_MAX) {
        *out = (uint32_t)address;
        return true;
    }
    if (m->wrap_local && e->pixel_state && e->pixel_state->permissive_hardware && e->local_pow2) {
        uint32_t wrapped = (uint32_t)address & e->local_mask;
        if ((size_t)wrapped + bytes <= local_bytes) {
            *out = wrapped;
            return true;
        }
    }
    return false;
}
static inline uint32_t vram_read_unchecked(const uint8_t *local, uint32_t address, unsigned bytes) {
    const uint8_t *p = local + address;
    if (bytes == 2u)
        return ((uint32_t)p[0] << 8u) | p[1];
    if (bytes == 4u)
        return ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) | ((uint32_t)p[2] << 8u) | p[3];
    return p[0];
}
static inline rdv_result vram_read_fast(const rdv_software_graphics *e, uint32_t address,
                                        unsigned bytes, uint32_t *out) {
    const rdv_memory *m = e->risc->memory;
    if (m->local && (size_t)address + bytes <= m->local_bytes) {
        *out = vram_read_unchecked(m->local, address, bytes);
        return RDV_OK;
    }
    return rdv_memory_read_local(e->risc->memory, address, bytes, out);
}
static inline rdv_result vram_write_fast(rdv_software_graphics *e, uint32_t address, unsigned bytes,
                                         uint32_t value) {
    rdv_memory *m = e->risc->memory;
    if (m->local && (size_t)address + bytes <= m->local_bytes) {
        uint8_t *p = m->local + address;
        if (bytes == 2u) {
            p[0] = (uint8_t)(value >> 8u);
            p[1] = (uint8_t)value;
        } else if (bytes == 4u) {
            p[0] = (uint8_t)(value >> 24u);
            p[1] = (uint8_t)(value >> 16u);
            p[2] = (uint8_t)(value >> 8u);
            p[3] = (uint8_t)value;
        } else {
            p[0] = (uint8_t)value;
        }
        if (rdv_memory_write_observed(m, address, bytes))
            m->write_observer(m->write_observer_user, address, bytes);
        if (m->write_watch)
            m->write_watch(m->write_watch_user, address, bytes);
        return RDV_OK;
    }
    return rdv_memory_write(m, address, bytes, value);
}
static inline rdv_result source_read(rdv_software_graphics *e, uint64_t address, unsigned bytes,
                                     uint32_t *value) {
    uint32_t resolved;
    if (!wrap_local_address(e, address, bytes, &resolved)) {
        if (e->pixel_state && e->pixel_state->permissive_hardware &&
            e->risc->memory->permissive_unpopulated) {
            *value = 0u;
            return RDV_OK;
        }
        return RDV_ERR_MEMORY;
    }
    return vram_read_fast(e, resolved, bytes, value);
}
/* Bit-exact 4-channel SWAR lerp: max per-lane sum is 255*256 + 128 = 0xFF80
 * so low and high 16-bit lanes never carry into each other. */
static inline uint32_t lerp_color(uint32_t a, uint32_t b, unsigned weight) {
    const unsigned inv = 256u - weight;
    const uint32_t rb =
        (((a & 0x00ff00ffu) * inv + (b & 0x00ff00ffu) * weight + 0x00800080u) >> 8u) & 0x00ff00ffu;
    const uint32_t ag =
        (((a >> 8u) & 0x00ff00ffu) * inv + ((b >> 8u) & 0x00ff00ffu) * weight + 0x00800080u) &
        0xff00ff00u;
    return rb | ag;
}

static inline unsigned color_product(unsigned value, rvux_arithmetic policy) {
    return policy == RVUX_ROUNDED_Q8 ? (value + 128u) >> 8u : normalized(value);
}

#if defined(__x86_64__) || defined(_M_X64)
static inline uint32_t span_bilinear_words(__m128i left, __m128i right,
                                           unsigned fu, unsigned fv) {
    const __m128i bias = _mm_set1_epi16(128);
    /* Each stage rounds independently. The unsigned weighted sums and bias
     * fit in 16 bits even when every channel is 255. */
    const __m128i horizontal = _mm_srli_epi16(
        _mm_add_epi16(bias, _mm_add_epi16(
            _mm_mullo_epi16(left, _mm_set1_epi16((short)(256u - fu))),
            _mm_mullo_epi16(right, _mm_set1_epi16((short)fu)))), 8);
    const __m128i result = _mm_srli_epi16(
        _mm_add_epi16(bias, _mm_add_epi16(
            _mm_mullo_epi16(horizontal, _mm_set1_epi16((short)(256u - fv))),
            _mm_mullo_epi16(_mm_srli_si128(horizontal, 8), _mm_set1_epi16((short)fv)))), 8);
    return (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(result, _mm_setzero_si128()));
}
#elif defined(__aarch64__) || defined(_M_ARM64)
static inline uint32_t span_bilinear_words_neon(uint16x8_t left, uint16x8_t right,
                                                unsigned fu, unsigned fv) {
    const uint16x8_t hsum = vmlaq_u16(
        vmlaq_u16(vdupq_n_u16(128u), left, vdupq_n_u16((uint16_t)(256u - fu))),
        right, vdupq_n_u16((uint16_t)fu));
    const uint16x8_t horizontal = vshrq_n_u16(hsum, 8);
    const uint16x4_t vsum = vmla_u16(
        vmla_u16(vdup_n_u16(128u), vget_low_u16(horizontal), vdup_n_u16((uint16_t)(256u - fv))),
        vget_high_u16(horizontal), vdup_n_u16((uint16_t)fv));
    const uint16x4_t result = vshr_n_u16(vsum, 8);
    const uint8x8_t packed = vqmovn_u16(vcombine_u16(result, vdup_n_u16(0u)));
    return vget_lane_u32(vreinterpret_u32_u8(packed), 0);
}
#endif

static inline uint32_t span_bilinear(uint32_t c00, uint32_t c10, uint32_t c01,
                                     uint32_t c11, unsigned fu, unsigned fv) {
#if defined(__x86_64__) || defined(_M_X64)
    const __m128i zero = _mm_setzero_si128();
    const __m128i left = _mm_unpacklo_epi8(
        _mm_unpacklo_epi32(_mm_cvtsi32_si128((int)c00), _mm_cvtsi32_si128((int)c01)), zero);
    const __m128i right = _mm_unpacklo_epi8(
        _mm_unpacklo_epi32(_mm_cvtsi32_si128((int)c10), _mm_cvtsi32_si128((int)c11)), zero);
    return span_bilinear_words(left, right, fu, fv);
#elif defined(__aarch64__) || defined(_M_ARM64)
    const uint32x2_t l32 = vset_lane_u32(c01, vdup_n_u32(c00), 1);
    const uint32x2_t r32 = vset_lane_u32(c11, vdup_n_u32(c10), 1);
    return span_bilinear_words_neon(vmovl_u8(vreinterpret_u8_u32(l32)),
                                    vmovl_u8(vreinterpret_u8_u32(r32)), fu, fv);
#else
    return lerp_color(lerp_color(c00, c10, fu), lerp_color(c01, c11, fu), fv);
#endif
}
static inline bool fast_perspective_wide(const rdv_software_graphics *e, uint32_t q, uint32_t uq,
                                         uint32_t vq, int64_t *u, int64_t *v) {
    const rvux_pixel_config *cfg = &e->risc->profile.pixel;
    const rdv_perspective_profile profile =
        e->active ? e->active_perspective_profile : e->perspective_profile;
    if (profile == RDV_PERSPECTIVE_PATENT_CANDIDATE || profile == RDV_PERSPECTIVE_SEED_ROM) {
        const uint32_t *table = e->active ? e->active_seed_rom : e->risc->seed_rom;
        const size_t count = e->active ? e->active_seed_rom_count : e->risc->seed_rom_count;
        const rdv_seed_origin origin = e->active ? e->active_seed_origin : e->risc->seed_origin;
        if (q == 0u) {
            if (cfg->perspective_zero_uses_uv) {
                *u = (int32_t)uq;
                *v = (int32_t)vq;
                return true;
            }
            if (e->pixel_state && e->pixel_state->permissive_hardware) {
                *u = 0;
                *v = 0;
                return true;
            }
            return false;
        }
        if (table && count == RDV_SEED_ROM_WORDS &&
            !(profile == RDV_PERSPECTIVE_SEED_ROM && origin == RDV_SEED_PATENT_CANDIDATE)) {
            unsigned shift;
            const uint32_t recip = rdv_software_perspective_reciprocal(
                q, table, rdv_software_perspective_refines_seed(cfg, origin), &shift);
            if (recip != 0u) {
                const int64_t pu = rdv_software_perspective_wide_product(uq, recip, shift);
                const int64_t pv = rdv_software_perspective_wide_product(vq, recip, shift);
                if (cfg->perspective_overflow == RVUX_PERSPECTIVE_KEEP_WIDE) {
                    *u = pu;
                    *v = pv;
                } else {
                    *u = rdv_software_perspective_saturate(pu);
                    *v = rdv_software_perspective_saturate(pv);
                }
                return true;
            }
        }
    }
    return rdv_software_perspective_project(e, q, uq, vq, u, v);
}

static bool texture_coordinates(const rdv_software_graphics *e, uint32_t q, uint32_t uq,
                                uint32_t vq, int64_t *u, int64_t *v) {
    *u = (int32_t)uq;
    *v = (int32_t)vq;
    if (!e->persp_en)
        return true;
    return fast_perspective_wide(e, q, uq, vq, u, v);
}

/* Clamp from the signed projection. Wrapping only needs the fractional bits
 * and the low integer bits selected by the texture mask. */
static inline uint32_t texture_axis_wide(int64_t fixed, uint32_t mask, bool clamp) {
    const uint32_t edge = mask << 8u;
    if (!clamp)
        return ((uint32_t)fixed >> 8u) & (edge | 255u);
    if (fixed < 0)
        return 0u;
    const uint64_t coordinate = (uint64_t)fixed >> 8u;
    return coordinate < edge ? (uint32_t)coordinate : edge;
}

void rdv_software_texture_timing_rows(const rdv_software_graphics *e, uint32_t q, uint32_t u,
                                       uint32_t v, uint32_t addresses[2]) {
    int64_t projected_u, projected_v;
    (void)texture_coordinates(e, q, u, v, &projected_u, &projected_v);
    const uint32_t col =
        texture_axis_wide(e->swap_uv ? projected_v : projected_u, e->uv_mask[0], e->u_clamp) >> 8u;
    const uint32_t row =
        texture_axis_wide(e->swap_uv ? projected_u : projected_v, e->uv_mask[1], e->v_clamp) >> 8u;
    const unsigned fmt = e->src_fmt;
    const uint32_t byte_col = (fmt >= 8u && fmt <= 10u) ? col >> 1u :
                              fmt == 13u ? (col >> 1u) * 4u : col * rdv_software_format_bytes(fmt);
    const uint32_t base = e->pixel[0] + byte_col;
    addresses[0] = base + row * e->src_stride;
    const uint32_t next = e->v_clamp ? row + (row < e->uv_mask[1]) : (row + 1u) & e->uv_mask[1];
    addresses[1] = base + next * e->src_stride;
}
static inline uint32_t direct_texel_fast(const uint8_t *local, uint32_t mask, uint32_t local_bytes,
                                         bool wrap, uint32_t row_base, uint32_t u, unsigned format,
                                         unsigned bytes, bool no_pad, bool bgr) {
    const uint32_t raw_addr = row_base + u * bytes;
    uint32_t val;
    if (wrap) {
        val = vram_read_unchecked(local, raw_addr & mask, bytes);
    } else if ((uint64_t)raw_addr + bytes <= local_bytes) {
        val = vram_read_unchecked(local, raw_addr, bytes);
    } else {
        val = 0u;
    }
    return unpack_ordered(val, format, no_pad, bgr);
}

static inline bool chroma_matches(const uint32_t *pixel, uint32_t value, unsigned bytes) {
    if (bytes == 1u)
        value *= 0x01010101u;
    else if (bytes == 2u)
        value *= 0x00010001u;
    return ((value ^ pixel[23]) & pixel[26]) == 0u;
}

static inline unsigned native_alpha(uint32_t value, unsigned format, bool nopad) {
    switch (format) {
    case 3u: return value; /* A8 */
    case 5u: return expand(value >> 12u, 4u, nopad); /* ARGB4444 */
    case 6u: return (value & 0x8000u) ? 255u : 0u; /* ARGB1555 */
    case 12u: return value >> 24u; /* ARGB8888 */
    default: return 255u;
    }
}

static inline rdv_result store_covered_native(rdv_software_graphics *e, uint32_t dst,
                                                unsigned bytes, uint32_t native) {
    if (!e->pixel_state->pick_hit)
        rdv_pixel_registers_set_pick_hit(e->pixel_state, true);
    return vram_write_fast(e, dst, bytes, native);
}

static inline rdv_result point_copy_native(rdv_software_graphics *e, uint32_t src,
                                            uint32_t dst, unsigned bytes, unsigned format) {
    const uint32_t *s = e->pixel;
    uint32_t native = vram_read_unchecked(e->risc->memory->local, src, bytes);
    if (e->chroma_en && chroma_matches(s, native, bytes)) {
        /* A matched texel supplies zero alpha even in an opaque packed format. */
        if (e->alpha_test_en)
            return RDV_OK;
        native = 0u;
    } else if (e->alpha_test_en && native_alpha(native, format, e->src_nopad) <= (s[29] & 255u)) {
        return RDV_OK;
    }
    return store_covered_native(e, dst, bytes, native);
}

/* Compiles the width and format branches away for checked RGB565 addresses. */
void rdv_software_pixel_copy565(rdv_software_graphics *e, uint32_t src, uint32_t dst) {
    (void)point_copy_native(e, src, dst, 2u, 4u);
}

/* The two call sites below compile separate loops. Texture contents stay
 * live: overlapping source and destination words are read in raster order. */
static inline __attribute__((always_inline)) void span_copy565_words(
    rdv_software_graphics *e, uint32_t source_row, uint32_t dst, uint32_t destination_step,
    uint32_t u, uint32_t du, unsigned count, bool keyed) {
    const uint8_t *local = e->risc->memory->local;
    const uint32_t mask = e->local_mask, umask = e->uv_mask[0];
    const uint32_t *s = e->pixel;
    for (unsigned i = 0u; i < count; ++i, dst += destination_step, u += du) {
        const uint32_t src = (source_row + (((u >> 16u) & umask) * 2u)) & mask;
        uint32_t texel = vram_read_unchecked(local, src, 2u);
        if (keyed && chroma_matches(s, texel, 2u)) {
            if (e->alpha_test_en)
                continue;
            texel = 0u;
        }
        (void)store_covered_native(e, dst & mask, 2u, texel);
    }
}

void rdv_software_pixel_span_copy565(rdv_software_graphics *e, uint32_t source_row,
                                      uint32_t destination, uint32_t destination_step,
                                      uint32_t u, uint32_t du, unsigned count) {
    if (e->alpha_test_en && (e->pixel[29] & 255u) == 255u)
        return; /* RGB565 is opaque before the alpha test. */
    if (e->chroma_en)
        span_copy565_words(e, source_row, destination, destination_step, u, du, count, true);
    else
        span_copy565_words(e, source_row, destination, destination_step, u, du, count, false);
}

static rdv_result texture_texel(rdv_software_graphics *e, unsigned format, uint32_t u, uint32_t v,
                                uint32_t *color) {
    uint32_t value = 0u, raw, row_bytes, bytes;
    uint64_t address;
    rdv_result rc;
    bool indexed = format >= 8u && format <= 10u;
    bool yuv = format == 13u;
    /* V2200 Rev B Table 4.1 p29: SrcFmt 8/9/10 map 4-bit palette entries
     * to 565 (4), 4444 (5), and 1555 (6) respectively. */
    unsigned palette_format = format - 4u;
    row_bytes = e->src_stride;
    if (indexed) {
        uint64_t offset = (uint64_t)v * row_bytes + (u >> 1u);
        rc = source_read(e, (uint64_t)e->pixel[0] + offset, 1u, &value);
        if (rc != RDV_OK)
            return rc;
        value = (u & 1u) ? value & 15u : value >> 4u;
        raw = e->pixel[32u + value / 2u];
        value = value & 1u ? raw & 0xffffu : raw >> 16u;
        *color = unpack_ordered(value, palette_format, e->src_nopad, e->src_bgr);
        return RDV_OK;
    }
    bytes = yuv ? 4u : rdv_software_format_bytes(format);
    if (yuv)
        address = (uint64_t)e->pixel[0] + (uint64_t)v * row_bytes + (u >> 1u) * 4u;
    else
        address = (uint64_t)e->pixel[0] + (uint64_t)v * row_bytes + (uint64_t)u * bytes;
    rc = source_read(e, address, bytes, &value);
    if (rc != RDV_OK)
        return rc;
    raw = value;
    if (yuv) {
        unsigned y = (u & 1u) ? (value >> 8u) & 255u : (value >> 24u) & 255u;
        unsigned cr = (value >> 16u) & 255u, cb = value & 255u;
        /* Table 4.14 p37: replicate the selected texel's Y into both Y lanes
         * while preserving raw byte order (Y0CrY1Cb for SrcBGR=0, Y0CbY1Cr for SrcBGR=1). */
        raw = (y << 24u) | (cr << 16u) | (y << 8u) | cb;
        if (e->src_bgr) {
            unsigned t = cr;
            cr = cb;
            cb = t;
        }
        *color = 0xff000000u | (cr << 16u) | (y << 8u) | cb;
    } else {
        *color = unpack_ordered(value, format, e->src_nopad, e->src_bgr);
    }
    /* Rev B §4.14: a match supplies a transparent texel to the texture unit. */
    if (e->chroma_en && chroma_matches(e->pixel, raw, bytes))
        *color = (e->pixel[1] & 0x4000u) ? 0x00801080u : 0u;
    return RDV_OK;
}
/* Parallel SrcFmt=0 consumes one native packed source lane per destination
 * pixel. Keep the raw value in destination format so the shared ROP/PMask
 * path can operate on the lane without a lossy unpack/repack round trip. */
static rdv_result parallel_texture(rdv_software_graphics *e, uint32_t *color, bool *chroma_match) {
    const bool permissive = e->pixel_state && e->pixel_state->permissive_hardware;
    uint64_t address;
    uint32_t u, v, row_bytes;
    unsigned bytes = e->bytes_per_pixel;
    int64_t source_x;
    rdv_result rc;
    *chroma_match = false;
    if (!e->src_func)
        return RDV_OK;
    if ((!permissive && (e->src_func != 1u || (e->pixel[1] & 15u) != 0u)) ||
        (bytes != 1u && bytes != 2u && bytes != 4u))
        return RDV_ERR_UNIMPLEMENTED;
    if (e->risc->profile.pixel.parallel_explicit_source_width) {
        bytes = rdv_software_format_bytes(e->src_fmt);
        if (!bytes)
            bytes = 1u;
    }
    /* §2.8 fixes dU to 0 for forward spans and 0xfff80000 for reverse
     * spans. The span engine advances source lanes internally by one native
     * pixel; dU is not accumulated once per emitted pixel. */
    if (!permissive && ((!e->x_negative && e->draw_delta[PX_U] != 0u) ||
                        (e->x_negative && e->draw_delta[PX_U] != 0xfff80000u)))
        return RDV_ERR_UNIMPLEMENTED;
    u = e->draw_values[PX_U] >> 16u;
    v = e->draw_values[PX_V] >> 16u;
    source_x = (int64_t)u + (e->x_negative ? -(int64_t)e->position : (int64_t)e->position);
    u = (uint32_t)source_x & (permissive ? e->uv_mask[0] : 2047u);
    v &= (permissive ? e->uv_mask[1] : 2047u);
    row_bytes = e->src_stride;
    address = (uint64_t)e->pixel[0] + (uint64_t)v * row_bytes + (uint64_t)u * bytes;
    rc = source_read(e, address, bytes, color);
    if (rc != RDV_OK)
        return rc;
    /* V2200 Rev B §4.14 p36-37: parallel ChromaKey clears byte enables on match. */
    if (e->chroma_en) {
        *chroma_match = chroma_matches(e->pixel, *color, bytes);
    }
    return RDV_OK;
}
/* Return the 11.8 texel position used by the sampler. A clamped coordinate
 * loses its fraction at both edges. A wrapped one retains it. */
static inline uint32_t texture_axis(uint32_t fixed, uint32_t mask, bool clamp) {
    return texture_axis_wide((int32_t)fixed, mask, clamp);
}

static inline uint32_t texture_neighbor(uint32_t integer, uint32_t mask, bool clamp) {
    return clamp ? (integer == mask ? integer : integer + 1u) : (integer + 1u) & mask;
}

static inline uint32_t span_bilinear565(uint32_t w00, uint32_t w10, uint32_t w01, uint32_t w11,
                                        unsigned fu, unsigned fv, bool nopad);
static inline uint32_t tex_load_be16_bounded(const uint8_t *local, uint32_t addr, uint32_t local_mask,
                                            uint32_t local_bytes, bool wrap);

static inline rdv_result texture(rdv_software_graphics *e, uint32_t *color, bool *parallel_discard) {
    uint32_t value = 0u;
    const uint32_t umask = e->uv_mask[0], vmask = e->uv_mask[1];
    const unsigned function = e->src_func, format = e->src_fmt;
    rdv_result rc;
    *parallel_discard = false;
    if (!function)
        return RDV_OK;
    if (e->parallel)
        return parallel_texture(e, color, parallel_discard);
    /* Rev B §2.9 also requires two Q divisions per pixel for odd pair1
     * parameterized draws. This reuses the explicit reciprocal profile and
     * its provenance restrictions, not an invented production seed ROM. */
    int64_t projected_u, projected_v;
    if (!texture_coordinates(e, e->draw_values[PX_Q], e->draw_values[PX_U],
                             e->draw_values[PX_V], &projected_u, &projected_v))
        return RDV_ERR_UNIMPLEMENTED;
    /* V2200 Rev B Table 4.1 p30: UClamp/VClamp clamp signed coordinates to [0, Mask]. */
    const rvux_pixel_config *cfg = &e->risc->profile.pixel;
    int64_t u_fixed = e->swap_uv ? projected_v : projected_u;
    const bool packed_yuv_clamp = format == 13u && e->u_clamp;
    if (packed_yuv_clamp && cfg->yuv_clamp_left_boundary && u_fixed > 0)
        --u_fixed;
    uint32_t uf = texture_axis_wide(u_fixed, umask, e->u_clamp);
    const bool use_pair = packed_yuv_clamp && cfg->yuv_clamp_pair &&
                          !(umask & 1u) && u_fixed >= ((int64_t)umask << 16u);
    if (use_pair)
        uf |= ((uint32_t)u_fixed >> 8u) & 255u;
    const uint32_t vf = texture_axis_wide(e->swap_uv ? projected_u : projected_v, vmask, e->v_clamp);
    const uint32_t u = uf >> 8u, v = vf >> 8u;
    const unsigned fu = uf & 255u, fv = vf & 255u;
    const uint32_t original = *color;
    /* Fast direct local-RAM texel fetch for direct-color formats without ChromaKey. */
    if (e->local_pow2 && e->pixel_state && e->pixel_state->permissive_hardware && !e->chroma_en &&
        (format <= 6u || format == 12u) && rdv_span_texture_bounded(e)) {
        const rdv_memory *mem = e->risc->memory;
        const uint8_t *local = mem->local;
        const uint32_t mask = e->local_mask;
        const uint32_t local_bytes = (uint32_t)mem->local_bytes;
        const bool wrap = mem->wrap_local;
        const unsigned bytes = rdv_software_format_bytes(format);
        const uint32_t row0 = e->pixel[0] + v * e->src_stride;
        const bool nopad = e->src_nopad, bgr = e->src_bgr;
        if (format == 4u && e->src_filter && !bgr) {
            const uint32_t u1 = texture_neighbor(u, umask, e->u_clamp);
            const uint32_t v1 = texture_neighbor(v, vmask, e->v_clamp);
            const uint32_t row1 = e->pixel[0] + v1 * e->src_stride;
            const uint32_t w00 = tex_load_be16_bounded(local, row0 + u * 2u, mask, local_bytes, wrap);
            const uint32_t w10 = tex_load_be16_bounded(local, row0 + u1 * 2u, mask, local_bytes, wrap);
            const uint32_t w01 = tex_load_be16_bounded(local, row1 + u * 2u, mask, local_bytes, wrap);
            const uint32_t w11 = tex_load_be16_bounded(local, row1 + u1 * 2u, mask, local_bytes, wrap);
            value = span_bilinear565(w00, w10, w01, w11, fu, fv, nopad);
        } else {
            value = direct_texel_fast(local, mask, local_bytes, wrap, row0, u, format, bytes, nopad,
                                      bgr);
            if (e->src_filter) {
                const uint32_t u1 = texture_neighbor(u, umask, e->u_clamp);
                const uint32_t v1 = texture_neighbor(v, vmask, e->v_clamp);
                const uint32_t row1 = e->pixel[0] + v1 * e->src_stride;
                const uint32_t c10 = direct_texel_fast(local, mask, local_bytes, wrap, row0, u1, format,
                                                       bytes, nopad, bgr);
                const uint32_t c01 = direct_texel_fast(local, mask, local_bytes, wrap, row1, u, format,
                                                       bytes, nopad, bgr);
                const uint32_t c11 = direct_texel_fast(local, mask, local_bytes, wrap, row1, u1, format,
                                                       bytes, nopad, bgr);
                value = lerp_color(lerp_color(value, c10, fu), lerp_color(c01, c11, fu), fv);
            }
        }
    } else {
        rc = texture_texel(e, format, u, v, &value);
        if (rc != RDV_OK)
            return rc;
        if (e->src_filter) {
            uint32_t c10, c01, c11;
            const uint32_t u1 = use_pair ? u + 1u : texture_neighbor(u, umask, e->u_clamp);
            const uint32_t v1 = texture_neighbor(v, vmask, e->v_clamp);
            rc = texture_texel(e, format, u1, v, &c10);
            if (rc != RDV_OK)
                return rc;
            rc = texture_texel(e, format, u, v1, &c01);
            if (rc != RDV_OK)
                return rc;
            rc = texture_texel(e, format, u1, v1, &c11);
            if (rc != RDV_OK)
                return rc;
            value = lerp_color(lerp_color(value, c10, fu), lerp_color(c01, c11, fu), fv);
        }
    }
    if (function == 1u) {
        *color = value;
    } else if (function == 3u) {
        const unsigned oa = original >> 24u, or_ = (original >> 16u) & 255u,
                       og = (original >> 8u) & 255u, ob = original & 255u;
        const unsigned ta = value >> 24u, tr = (value >> 16u) & 255u, tg = (value >> 8u) & 255u,
                       tb = value & 255u;
        *color = (color_product(oa * ta, cfg->modulate) << 24u) |
                 (color_product(or_ * tr, cfg->modulate) << 16u) |
                 (color_product(og * tg, cfg->modulate) << 8u) |
                 color_product(ob * tb, cfg->modulate);
    } else {
        const unsigned alpha = value >> 24u;
        const unsigned inv = 255u + (cfg->decal == RVUX_ROUNDED_Q8) - alpha;
        const unsigned or_ = (original >> 16u) & 255u, og = (original >> 8u) & 255u,
                       ob = original & 255u;
        const unsigned tr = (value >> 16u) & 255u, tg = (value >> 8u) & 255u, tb = value & 255u;
        *color = (original & 0xff000000u) |
                 (color_product(or_ * inv + tr * alpha, cfg->decal) << 16u) |
                 (color_product(og * inv + tg * alpha, cfg->decal) << 8u) |
                 color_product(ob * inv + tb * alpha, cfg->decal);
    }
    return RDV_OK;
}
static uint32_t convert_yuv(uint32_t color, uint32_t yuv_black, uint32_t contrast, unsigned bias) {
    int64_t y = (int64_t)((color >> 8u) & 255u) - (int64_t)((yuv_black >> 8u) & 255u);
    int64_t cr = (int64_t)((color >> 16u) & 255u) - 128;
    int64_t cb = (int64_t)(color & 255u) - 128;
    int64_t sy = ((int64_t)(contrast & 255u) + 256) * y + bias;
    int64_t r = floor_div_s32((int32_t)(sy + 407 * cr), 255);
    int64_t g = floor_div_s32((int32_t)(sy - 207 * cr - 100 * cb), 255);
    int64_t b = floor_div_s32((int32_t)(sy + 515 * cb), 255);
    if (r < 0)
        r = 0;
    if (r > 255)
        r = 255;
    if (g < 0)
        g = 0;
    if (g > 255)
        g = 255;
    if (b < 0)
        b = 0;
    if (b > 255)
        b = 255;
    return (color & 0xff000000u) | ((uint32_t)r << 16u) | ((uint32_t)g << 8u) | (uint32_t)b;
}
/* V2200 Rev B §4.11: NewColor = f * (SrcColor - FogColor) + FogColor
 * = (f * SrcColor + (255 - f) * FogColor) / 255. Non-negative numerator avoids
 * asymmetric negative-delta rounding bias and uses zero integer divisions. */
static inline unsigned clamp_fixed_color(uint32_t fixed) {
    const int32_t value = (int32_t)fixed;
    return value <= 0 ? 0u : value >= 255 * 65536 ? 255u : fixed >> 16u;
}

/* Rev B §4.1. Add saturated RGB after texturing, preserving source alpha. */
static inline uint32_t add_specular(uint32_t color, uint32_t specular) {
    specular &= 0x00ffffffu;
#if defined(__x86_64__) || defined(_M_X64)
    return (uint32_t)_mm_cvtsi128_si32(_mm_adds_epu8(_mm_cvtsi32_si128((int)color),
                                                   _mm_cvtsi32_si128((int)specular)));
#elif defined(__aarch64__) || defined(_M_ARM64)
    const uint8x8_t sum = vqadd_u8(vreinterpret_u8_u32(vdup_n_u32(color)),
                                   vreinterpret_u8_u32(vdup_n_u32(specular)));
    return vget_lane_u32(vreinterpret_u32_u8(sum), 0);
#else
    for (unsigned shift = 0u; shift < 24u; shift += 8u) {
        const unsigned sum = ((color >> shift) & 255u) + ((specular >> shift) & 255u);
        color = (color & ~(255u << shift)) | ((sum > 255u ? 255u : sum) << shift);
    }
    return color;
#endif
}

static inline uint32_t specular_rgb(uint32_t red, uint32_t green, uint32_t blue) {
    return (clamp_fixed_color(red) << 16u) | (clamp_fixed_color(green) << 8u) |
           clamp_fixed_color(blue);
}

static inline uint32_t span_specular(const rdv_span_args *a, unsigned pixel) {
    return specular_rgb((uint32_t)(a->specular[0] + a->specular_step[0] * pixel),
                        (uint32_t)(a->specular[1] + a->specular_step[1] * pixel),
                        (uint32_t)(a->specular[2] + a->specular_step[2] * pixel));
}

static inline uint32_t apply_fog(uint32_t color, uint32_t fog, unsigned factor) {
#if defined(__x86_64__) || defined(_M_X64)
    return (color & 0xff000000u) | (blend_alpha_sse2(color, fog, factor) & 0x00ffffffu);
#elif defined(__aarch64__) || defined(_M_ARM64)
    return (color & 0xff000000u) | (blend_alpha_neon(color, fog, factor) & 0x00ffffffu);
#else
    const unsigned inv = 255u - factor;
    const unsigned r = normalized(((color >> 16u) & 255u) * factor + ((fog >> 16u) & 255u) * inv);
    const unsigned g = normalized(((color >> 8u) & 255u) * factor + ((fog >> 8u) & 255u) * inv);
    const unsigned b = normalized((color & 255u) * factor + (fog & 255u) * inv);
    return (color & 0xff000000u) | (r << 16u) | (g << 8u) | b;
#endif
}
static inline bool z_compare(unsigned zmode, uint32_t new_z, uint32_t old_z) {
    switch (zmode) {
    case 1u:
        return new_z < old_z;
    case 2u:
        return new_z == old_z;
    case 3u:
        return new_z <= old_z;
    case RDV_Z_LEQUAL_PLUS_ONE:
        return new_z <= old_z + 1u;
    case 4u:
        return new_z > old_z;
    case 5u:
        return new_z != old_z;
    case 6u:
        return new_z >= old_z;
    default:
        return true;
    }
}
rdv_result rdv_software_pixel(rdv_software_graphics *e, int32_t x, int32_t y, uint32_t color) {
    return rdv_software_pixel_coverage(e, x, y, color, 255u);
}
/* RDV-EVID-095: fractional coverage scales source alpha with an explicit
 * nearest-/255 integer policy; the patent documents the unit, not precision. */
rdv_result rdv_software_pixel_coverage(rdv_software_graphics *e, int32_t x, int32_t y,
                                       uint32_t color, uint8_t coverage) {
    const rvux_pixel_config *cfg = &e->risc->profile.pixel;
    uint32_t *s = e->pixel;
    uint32_t address, old = 0u, mask, value, rop_destination = 0u;
    const uint32_t full_mask = e->full_mask;
    unsigned parallel_shift = 0u;
    bool read_dst, need_dst;
    uint32_t destination_color = 0u;
    const unsigned zmode = e->zmode;
    uint32_t zaddress = 0u, old_z = 0u, new_z = 0u;
    bool early_z_done = false;
    uint64_t wide;
    rdv_result rc;
    bool enabled = true;
    bool pattern_background = false;
    if (e->pat_en) {
        unsigned off = s[13] & 31u;
        if (!((s[8] >> (31u - off)) & 1u)) {
            enabled = (s[12] & 0x20000u) != 0u;
            pattern_background = true;
        }
        s[13] = off == (s[12] & 31u) ? 0u : off + 1u;
        ((rdv_pixel_registers *)e->pixel_state)->words[13] = s[13];
        ((rdv_pixel_registers *)e->pixel_state)->generation++;
    }
    if (!enabled || x < e->scissor_x0 || x >= e->scissor_x1 || y < e->scissor_y0 ||
        y >= e->scissor_y1)
        return RDV_OK;
    if (e->draw_writes_z ? (e->z_scissor_en && (e->draw_values[PX_Z] & 0xf8000000u))
                         : e->z_overflow)
        return RDV_OK;
    if (zmode == 7u)
        return RDV_OK;
    if (e->native_point_copy && coverage == 255u) {
        const rdv_memory *mem = e->risc->memory;
        const unsigned bytes = e->bytes_per_pixel;
        const uint32_t u = (e->draw_values[PX_U] >> 16u) & e->uv_mask[0];
        const uint32_t v = (e->draw_values[PX_V] >> 16u) & e->uv_mask[1];
        const uint32_t src = (s[0] + v * e->src_stride + u * bytes) & e->local_mask;
        if (mem->wrap_local && src <= e->local_mask - (bytes - 1u)) {
            const uint32_t dst =
                (s[4] + (uint32_t)y * e->dst_stride + (uint32_t)x * bytes) & e->local_mask;
            return point_copy_native(e, src, dst, bytes, e->src_fmt);
        }
    }
    /* Early-Z: when AlphaTest is off and no parallel ChromaKey discard exists,
     * Z rejection can run before perspective correction and bilinear texturing
     * with 100% identical visibility, Z-write, and PickHit behavior. */
    if (e->early_z_safe) {
        const rdv_memory *mem = e->risc->memory;
        const uint64_t zwide =
            (uint64_t)s[16] + (uint64_t)(uint32_t)y * e->z_stride + (uint64_t)(uint32_t)x * 2u;
        if (mem->wrap_local) {
            zaddress = (uint32_t)zwide & e->local_mask;
            old_z = vram_read_unchecked(mem->local, zaddress, 2u);
        } else if (zwide + 2u <= mem->local_bytes) {
            zaddress = (uint32_t)zwide;
            old_z = vram_read_unchecked(mem->local, zaddress, 2u);
        } else {
            zaddress = UINT32_MAX;
            old_z = 0u;
        }
        new_z = (e->draw_values[PX_Z] >> 11u) & 65535u;
        if (!z_compare(zmode, new_z, old_z))
            return RDV_OK;
        early_z_done = true;
    }
    if (e->local_pow2 && e->pixel_state && e->pixel_state->permissive_hardware &&
        e->risc->memory->wrap_local) {
        address = (s[4] + (uint32_t)y * e->dst_stride + (uint32_t)x * e->bytes_per_pixel) &
                  e->local_mask;
    } else {
        wide = (uint64_t)s[4] + (uint64_t)(uint32_t)y * e->dst_stride +
               (uint64_t)(uint32_t)x * e->bytes_per_pixel;
        if (!wrap_local_address(e, wide, e->bytes_per_pixel, &address)) {
            if (e->pixel_state && e->pixel_state->permissive_hardware &&
                e->risc->memory->permissive_unpopulated)
                return RDV_OK;
            return RDV_ERR_MEMORY;
        }
    }
    if (e->parallel) {
        parallel_shift = (4u - e->bytes_per_pixel - (address & 3u)) * 8u;
        color = pattern_background ? s[20] >> parallel_shift : color >> parallel_shift;
    } else if (pattern_background)
        /* BGColor shares FGColor's canonical 8888 format for scalar draws
         * (Rev B §4.10); parallel draws above select its native packed lane. */
        color = resolve_scalar_8bpp_color(e, s[20], false);
    mask = e->parallel && cfg->parallel_low_plane_mask ? s[7] :
               s[7] >> ((4u - e->bytes_per_pixel - (address & 3u)) * 8u);
    if (e->src_func && !(e->parallel && pattern_background && cfg->parallel_background_uses_color)) {
        bool parallel_discard = false;
        rc = texture(e, &color, &parallel_discard);
        if (rc != RDV_OK)
            return rc;
        if (parallel_discard)
            return RDV_OK;
    }
    if (coverage != 255u)
        color = (color & 0x00ffffffu) | (normalized(((color >> 24u) & 255u) * coverage) << 24u);
    if (e->alpha_test_en && (color >> 24u) <= (s[29] & 255u))
        return RDV_OK;
    if (e->yuv_en)
        color = convert_yuv(color, s[21], s[24], cfg->yuv_bias);
    if (e->spec_en) {
        /* V2200 Rev B §4.1 and RRedline's Specular Extensions example:
         * the S vertex attribute supplies RGB directly. The SpecColor SPR
         * is the default for primitives without the S iterator. */
        const uint32_t spec = (e->packet.drawctl & 0x400u)
            ? specular_rgb(e->draw_values[RDV_TRI_RS], e->draw_values[RDV_TRI_GS],
                           e->draw_values[RDV_TRI_BS])
            : s[30];
        color = add_specular(color, spec);
    }
    if (e->fog_en) {
        const unsigned fog = clamp_fixed_color(e->draw_values[PX_F]);
        color = cfg->fog == RVUX_ROUNDED_Q8 ?
            (color & 0xff000000u) | (lerp_color(s[21], color, fog) & 0x00ffffffu) :
            apply_fog(color, s[21], fog);
    }
    if (early_z_done) {
        if (e->zwrite && new_z != old_z && zaddress != UINT32_MAX) {
            rc = vram_write_fast(e, zaddress, 2u, new_z);
            if (rc != RDV_OK)
                return rc;
        }
    } else if (zmode || e->zwrite) {
        uint64_t zwide = (uint64_t)s[16] + (uint64_t)(uint32_t)y * e->z_stride + (uint32_t)x * 2u;
        bool pass = true;
        bool z_valid = true;
        if (!(e->shadow_valid & (1u << PX_Z)) && e->packet.kind != RDV_IC_TRIANGLE)
            return RDV_ERR_UNIMPLEMENTED;
        if (!wrap_local_address(e, zwide, 2u, &zaddress)) {
            if (e->pixel_state && e->pixel_state->permissive_hardware &&
                e->risc->memory->permissive_unpopulated) {
                z_valid = false;
            } else {
                return RDV_ERR_MEMORY;
            }
        }
        /* 21.11 input: bits31:27 are overflow, the remaining integer
         * bits26:11 are the unsigned sixteen-bit stored depth. */
        new_z = (e->draw_values[PX_Z] >> 11u) & 65535u;
        if (zmode) {
            if (z_valid) {
                rc = vram_read_fast(e, zaddress, 2u, &old_z);
                if (rc != RDV_OK)
                    return rc;
            } else {
                old_z = 0u;
            }
            pass = z_compare(zmode, new_z, old_z);
        }
        if (!pass)
            return RDV_OK;
        if (z_valid && e->zwrite && (!zmode || new_z != old_z)) {
            rc = vram_write_fast(e, zaddress, 2u, new_z);
            if (rc != RDV_OK)
                return rc;
        }
    }
    if (e->pixel_state && !e->pixel_state->pick_hit)
        rdv_pixel_registers_set_pick_hit(e->pixel_state, true);
    mask &= full_mask;
    if (!mask)
        return RDV_OK;
    need_dst = (mask != full_mask) || e->need_dst_base;
    read_dst = need_dst && (!e->dst_rd_disable || (cfg->dst_mask_reads_memory && mask != full_mask));
    if (need_dst && e->dst_rd_disable) {
        destination_color = s[22]; /* Keep the canonical ARGB value for blending. */
        /* A full-plane Replace only needs the canonical color for blending.
         * Scalar masks and ROPs need both operands in the destination bit order. */
        if (mask != full_mask || e->rop_mode != 12u)
            rop_destination = e->parallel && cfg->packed_parallel_dst_color ?
                (s[22] >> parallel_shift) & full_mask :
                pack_ordered(destination_color, e->dst_fmt, 0u, !e->parallel && e->dst_bgr);
        if (!read_dst)
            old = rop_destination;
    }
    if (read_dst) {
        rc = vram_read_fast(e, address, e->bytes_per_pixel, &old);
        if (rc != RDV_OK)
            return rc;
        rdv_pixel_registers_note_destination_read(e->pixel_state);
        if (!e->dst_rd_disable) {
            destination_color = unpack_ordered(old, e->dst_fmt, e->dst_nopad, e->dst_bgr);
            rop_destination = old;
        }
    }
    if (e->blend_en)
        color = blend_pixel_fast(color, destination_color, (s[5] >> 4u) & 15u, (s[5] >> 8u) & 15u);
    /* Parallel draws already supply packed destination lanes. */
    if (!e->parallel) {
        unsigned dither = 0u;
        if (e->dither_en) {
            static const uint8_t matrix[4][4] = {
                {0u, 12u, 3u, 15u}, {7u, 11u, 4u, 8u}, {13u, 1u, 14u, 2u}, {10u, 6u, 9u, 5u}};
            dither = matrix[((unsigned)y + (s[17] >> 4u)) & 3u][((unsigned)x + s[17]) & 3u];
        }
        if (dither && cfg->alpha_dither && (e->dst_fmt == 5u || e->dst_fmt == 6u)) {
            const unsigned bits = e->dst_fmt == 5u ? 4u : 1u;
            color = (color & 0x00ffffffu) | (quantize(color >> 24u, bits, dither) << (32u - bits));
        }
        color = pack_ordered(color, e->dst_fmt, dither, e->dst_bgr);
    }
    value = rop(e->rop_mode, color, rop_destination);
    value = ((value & mask) | (old & ~mask)) & full_mask;
    if (!read_dst || value != old)
        return vram_write_fast(e, address, e->bytes_per_pixel, value);
    return RDV_OK;
}

static inline uint32_t clamp_c8(int64_t value) {
    if (value <= 0)
        return 0u;
    if (value >= (int64_t)255 * 65536)
        return 255u;
    return (uint32_t)value >> 16u;
}

static inline uint32_t load_be16(const uint8_t *p) {
#if defined(__GNUC__) || defined(__clang__)
    uint16_t v;
    memcpy(&v, p, sizeof(v));
    return (uint32_t)__builtin_bswap16(v);
#else
    return ((uint32_t)p[0] << 8u) | p[1];
#endif
}

static inline void store_be16(uint8_t *p, uint32_t v) {
#if defined(__GNUC__) || defined(__clang__)
    uint16_t w = __builtin_bswap16((uint16_t)v);
    memcpy(p, &w, sizeof(w));
#else
    p[0] = (uint8_t)(v >> 8u);
    p[1] = (uint8_t)v;
#endif
}

static inline uint32_t unpack565_pad(uint32_t v) {
    const unsigned r5 = (v >> 11u) & 31u;
    const unsigned g6 = (v >> 5u) & 63u;
    const unsigned b5 = v & 31u;
    const unsigned r = expand(r5, 5u, false);
    const unsigned g = expand(g6, 6u, false);
    const unsigned b = expand(b5, 5u, false);
    return 0xff000000u | (r << 16u) | (g << 8u) | b;
}

static inline uint32_t unpack565_texture(uint32_t value, bool nopad) {
    if (!nopad)
        return unpack565_pad(value);
    return 0xff000000u | ((value & 0xf800u) << 8u) |
           ((value & 0x07e0u) << 5u) | ((value & 0x001fu) << 3u);
}

#if defined(__x86_64__) || defined(_M_X64)
static inline __m128i unpack565_pair(uint32_t top, uint32_t bottom, bool nopad) {
    __m128i texels = _mm_unpacklo_epi64(_mm_cvtsi32_si128((int)top),
                                      _mm_cvtsi32_si128((int)bottom));
    texels = _mm_shufflehi_epi16(_mm_shufflelo_epi16(texels, 0), 0);
    /* Align B and R at bit 11 and G at bit 10. Each channel has its own
     * 16-bit lane, in B, G, R, A order for each texel. */
    const __m128i shifts = _mm_setr_epi16(2048, 32, 1, 0, 2048, 32, 1, 0);
    const __m128i mask = _mm_setr_epi16(-2048, -1024, -2048, 0, -2048, -1024, -2048, 0);
    const __m128i rgb = _mm_and_si128(_mm_mullo_epi16(texels, shifts), mask);
    if (nopad)
        return _mm_srli_epi16(rgb, 8);
    /* Match expand() exactly. B and R carry twice their raw value after
     * this shift, so double the green multiplier and all three biases,
     * then divide by 128 instead of 64. */
    const __m128i scale = _mm_setr_epi16(527, 518, 527, 0, 527, 518, 527, 0);
    const __m128i bias = _mm_setr_epi16(46, 66, 46, 0, 46, 66, 46, 0);
    return _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_srli_epi16(rgb, 10), scale),
                                        bias), 7);
}
#elif defined(__aarch64__) || defined(_M_ARM64)
static inline uint16x8_t unpack565_pair_neon(uint32_t top, uint32_t bottom, bool nopad) {
    static const uint16_t shifts_arr[8] = {2048u, 32u, 1u, 0u, 2048u, 32u, 1u, 0u};
    static const uint16_t mask_arr[8] = {0xf800u, 0xfc00u, 0xf800u, 0u,
                                         0xf800u, 0xfc00u, 0xf800u, 0u};
    const uint16x8_t texels = vcombine_u16(vdup_n_u16((uint16_t)top), vdup_n_u16((uint16_t)bottom));
    const uint16x8_t rgb = vandq_u16(vmulq_u16(texels, vld1q_u16(shifts_arr)), vld1q_u16(mask_arr));
    if (nopad)
        return vshrq_n_u16(rgb, 8);
    static const uint16_t scale_arr[8] = {527u, 518u, 527u, 0u, 527u, 518u, 527u, 0u};
    static const uint16_t bias_arr[8] = {46u, 66u, 46u, 0u, 46u, 66u, 46u, 0u};
    return vshrq_n_u16(vmlaq_u16(vld1q_u16(bias_arr), vshrq_n_u16(rgb, 10), vld1q_u16(scale_arr)),
                       7);
}
#endif

static inline __attribute__((always_inline)) uint32_t span_bilinear565(
    uint32_t w00, uint32_t w10, uint32_t w01, uint32_t w11, unsigned fu, unsigned fv, bool nopad) {
#if defined(__x86_64__) || defined(_M_X64)
    const __m128i left = unpack565_pair(w00, w01, nopad);
    const __m128i right = unpack565_pair(w10, w11, nopad);
    return 0xff000000u | span_bilinear_words(left, right, fu, fv);
#elif defined(__aarch64__) || defined(_M_ARM64)
    const uint16x8_t left = unpack565_pair_neon(w00, w01, nopad);
    const uint16x8_t right = unpack565_pair_neon(w10, w11, nopad);
    return 0xff000000u | span_bilinear_words_neon(left, right, fu, fv);
#else
    return span_bilinear(unpack565_texture(w00, nopad), unpack565_texture(w10, nopad),
                         unpack565_texture(w01, nopad), unpack565_texture(w11, nopad), fu, fv);
#endif
}

static inline uint32_t unpack4444_pad(uint32_t v) {
    const unsigned a = ((v >> 12u) & 15u) * 17u;
    const unsigned r = ((v >> 8u) & 15u) * 17u;
    const unsigned g = ((v >> 4u) & 15u) * 17u;
    const unsigned b = (v & 15u) * 17u;
    return (a << 24u) | (r << 16u) | (g << 8u) | b;
}

static inline uint32_t unpack1555_pad(uint32_t v) {
    const unsigned a = (v & 0x8000u) ? 255u : 0u;
    const unsigned r5 = (v >> 10u) & 31u;
    const unsigned g5 = (v >> 5u) & 31u;
    const unsigned b5 = v & 31u;
    const unsigned r = expand(r5, 5u, false);
    const unsigned g = expand(g5, 5u, false);
    const unsigned b = expand(b5, 5u, false);
    return (a << 24u) | (r << 16u) | (g << 8u) | b;
}

static inline uint32_t unpack16_pad(uint32_t v, unsigned fmt) {
    return fmt == 4u ? unpack565_pad(v) : (fmt == 5u ? unpack4444_pad(v) : unpack1555_pad(v));
}

static void fill_dithered565(uint8_t *dst, unsigned count, uint32_t color,
                             const uint8_t *dither_row, unsigned phase, bool bgr) {
    uint8_t tile[8];
    for (unsigned i = 0u; i < 4u; ++i)
        store_be16(tile + 2u * i, pack_ordered(color, 4u, dither_row[(phase + i) & 3u], bgr));
    const unsigned blocks = count / 4u;
    for (unsigned i = 0u; i < blocks; ++i)
        memcpy(dst + 8u * i, tile, sizeof(tile));
    memcpy(dst + 8u * blocks, tile, (count & 3u) * 2u);
}

static inline void span_notify_range(rdv_memory *m, uint32_t lo, uint32_t hi, unsigned bpp) {
    const uint64_t span = (uint64_t)(hi - lo) + bpp;
    const unsigned len = span > 0x01000000u ? 0x01000000u : (unsigned)span;
    if (rdv_memory_write_observed(m, lo, len))
        m->write_observer(m->write_observer_user, lo, len);
    if (m->write_watch)
        m->write_watch(m->write_watch_user, lo, len);
}

static inline void span_notify_wrapped(rdv_memory *m, uint32_t row_base, int32_t x_lo, int32_t x_hi,
                                       unsigned bpp, uint32_t local_mask) {
    const uint32_t lo = (row_base + (uint32_t)x_lo * bpp) & local_mask;
    const uint64_t span = (uint64_t)(uint32_t)(x_hi - x_lo) * bpp;
    if ((uint64_t)lo + span <= local_mask) {
        span_notify_range(m, lo, (uint32_t)((uint64_t)lo + span), bpp);
    } else {
        const uint32_t hi = (row_base + (uint32_t)x_hi * bpp) & local_mask;
        span_notify_range(m, lo, local_mask + 1u - bpp, bpp);
        span_notify_range(m, 0u, hi, bpp);
    }
}

bool rdv_software_pixel_flat_span(rdv_software_graphics *e, unsigned x, unsigned y,
                                  unsigned count, uint32_t color) {
    rdv_memory *m = e->risc->memory;
    const unsigned bpp = e->bytes_per_pixel;
    const uint64_t size = (uint64_t)count * bpp;
    const uint64_t offset = (uint64_t)e->pixel[4] + (uint64_t)y * e->dst_stride + (uint64_t)x * bpp;
    const uint64_t begin = m->wrap_local ? offset & e->local_mask : offset;
    if (begin + size > m->local_bytes)
        return false;

    const uint32_t packed = pack_ordered(color, e->dst_fmt, 0u, e->dst_bgr);
    rdv_software_solid_span(m->local + begin, bpp, count, packed);
    if (!e->pixel_state->pick_hit)
        rdv_pixel_registers_set_pick_hit(e->pixel_state, true);
    if (rdv_memory_write_observed(m, (uint32_t)begin, (unsigned)size))
        m->write_observer(m->write_observer_user, (uint32_t)begin, (unsigned)size);
    return true;
}

#if defined(__x86_64__) || defined(_M_X64)
/* Each weighted sum is at most 255*255, so unsigned 16-bit lanes hold
 * both products and the round-to-nearest divide-by-255 correction. */
static inline uint32_t blend_alpha_sse2(uint32_t src, uint32_t dst, unsigned alpha) {
    const __m128i zero = _mm_setzero_si128();
    const __m128i s = _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)src), zero);
    const __m128i d = _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)dst), zero);
    const __m128i sum = _mm_add_epi16(_mm_mullo_epi16(s, _mm_set1_epi16((short)alpha)),
                                     _mm_mullo_epi16(d, _mm_set1_epi16((short)(255u - alpha))));
    const __m128i biased = _mm_add_epi16(sum, _mm_set1_epi16(128));
    const __m128i result = _mm_srli_epi16(_mm_add_epi16(biased, _mm_srli_epi16(biased, 8)), 8);
    return (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(result, zero));
}
#elif defined(__aarch64__) || defined(_M_ARM64)
static inline uint32_t blend_alpha_neon(uint32_t src, uint32_t dst, unsigned alpha) {
    const uint16x4_t s = vget_low_u16(vmovl_u8(vreinterpret_u8_u32(vdup_n_u32(src))));
    const uint16x4_t d = vget_low_u16(vmovl_u8(vreinterpret_u8_u32(vdup_n_u32(dst))));
    const uint16x4_t biased = vmla_u16(
        vmla_u16(vdup_n_u16(128u), s, vdup_n_u16((uint16_t)alpha)),
        d, vdup_n_u16((uint16_t)(255u - alpha)));
    const uint16x4_t result = vshr_n_u16(vadd_u16(biased, vshr_n_u16(biased, 8)), 8);
    const uint8x8_t packed = vqmovn_u16(vcombine_u16(result, vdup_n_u16(0u)));
    return vget_lane_u32(vreinterpret_u32_u8(packed), 0);
}
#endif

static inline uint32_t blend_pixel_fast(uint32_t color, uint32_t destination_color, unsigned src_f,
                                        unsigned dst_f) {
    if (src_f == 7u && dst_f == 6u)
        return color;
    if (src_f == 2u && dst_f == 3u) {
        /* SrcAlpha / 1-SrcAlpha (most common translucency/particle/UI blend). */
#if defined(__x86_64__) || defined(_M_X64)
        return blend_alpha_sse2(color, destination_color, color >> 24u);
#elif defined(__aarch64__) || defined(_M_ARM64)
        return blend_alpha_neon(color, destination_color, color >> 24u);
#else
        const unsigned sa = color >> 24u, inv = 255u - sa;
        const unsigned r =
            normalized(((color >> 16u) & 255u) * sa + ((destination_color >> 16u) & 255u) * inv);
        const unsigned g =
            normalized(((color >> 8u) & 255u) * sa + ((destination_color >> 8u) & 255u) * inv);
        const unsigned b = normalized((color & 255u) * sa + (destination_color & 255u) * inv);
        const unsigned a = normalized(sa * sa + (destination_color >> 24u) * inv);
        return (a << 24u) | (r << 16u) | (g << 8u) | b;
#endif
    }
    if (src_f == 2u && dst_f == 7u) {
        /* Divide only the source term. The destination contributes an
         * integer, so adding it after rounding preserves the exact result. */
        const unsigned alpha = color >> 24u;
#if defined(__x86_64__) || defined(_M_X64)
        const __m128i s = _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)color), _mm_setzero_si128());
        const __m128i biased = _mm_add_epi16(_mm_mullo_epi16(s, _mm_set1_epi16((short)alpha)),
                                            _mm_set1_epi16(128));
        const __m128i scaled = _mm_srli_epi16(_mm_add_epi16(biased, _mm_srli_epi16(biased, 8)), 8);
        return (uint32_t)_mm_cvtsi128_si32(_mm_adds_epu8(_mm_packus_epi16(scaled, scaled),
                                                        _mm_cvtsi32_si128((int)destination_color)));
#elif defined(__aarch64__) || defined(_M_ARM64)
        const uint8x8_t s = vreinterpret_u8_u32(vdup_n_u32(color));
        const uint16x8_t biased = vmlaq_u16(vdupq_n_u16(128u), vmovl_u8(s),
                                            vdupq_n_u16((uint16_t)alpha));
        const uint16x8_t sum = vaddq_u16(biased, vshrq_n_u16(biased, 8));
        const uint8x8_t d = vreinterpret_u8_u32(vdup_n_u32(destination_color));
        return vget_lane_u32(vreinterpret_u32_u8(vqadd_u8(vshrn_n_u16(sum, 8), d)), 0);
#else
        uint32_t result = 0u;
        for (unsigned shift = 0u; shift < 32u; shift += 8u) {
            const unsigned scaled = normalized(((color >> shift) & 255u) * alpha);
            const unsigned blended = scaled + ((destination_color >> shift) & 255u);
            result |= (blended > 255u ? 255u : blended) << shift;
        }
        return result;
#endif
    }
    if (src_f == 7u && dst_f == 7u) {
        /* Additive 1 / 1 (explosions/glows/lightmaps). */
#if defined(__x86_64__) || defined(_M_X64)
        return (uint32_t)_mm_cvtsi128_si32(
            _mm_adds_epu8(_mm_cvtsi32_si128((int)color), _mm_cvtsi32_si128((int)destination_color)));
#elif defined(__aarch64__) || defined(_M_ARM64)
        const uint8x8_t sum = vqadd_u8(vreinterpret_u8_u32(vdup_n_u32(color)),
                                       vreinterpret_u8_u32(vdup_n_u32(destination_color)));
        return vget_lane_u32(vreinterpret_u32_u8(sum), 0);
#else
        unsigned a = (color >> 24u) + (destination_color >> 24u);
        unsigned r = ((color >> 16u) & 255u) + ((destination_color >> 16u) & 255u);
        unsigned g = ((color >> 8u) & 255u) + ((destination_color >> 8u) & 255u);
        unsigned b = (color & 255u) + (destination_color & 255u);
        if (a > 255u)
            a = 255u;
        if (r > 255u)
            r = 255u;
        if (g > 255u)
            g = 255u;
        if (b > 255u)
            b = 255u;
        return (a << 24u) | (r << 16u) | (g << 8u) | b;
#endif
    }
    {
        uint32_t result = 0u;
        for (unsigned shift = 0u; shift < 32u; shift += 8u) {
            int64_t source = (color >> shift) & 255u,
                    destination = (destination_color >> shift) & 255u;
            int64_t sum = source * blend_factor(src_f, true, color, destination_color, shift) +
                          destination * blend_factor(dst_f, false, color, destination_color, shift);
            int64_t c;
            if (sum >= 0) {
                c = sum <= 65025 ? (int64_t)normalized((unsigned)sum) : (sum + 127) / 255;
            } else {
                uint64_t mag = (uint64_t)(-sum);
                c = mag <= 65025u ? -(int64_t)normalized((unsigned)mag) : -((-sum + 127) / 255);
            }
            if (c < 0)
                c = 0;
            if (c > 255)
                c = 255;
            result |= (uint32_t)c << shift;
        }
        return result;
    }
}

static inline void fast_persp_mul_wide(uint32_t u, uint32_t v, uint32_t recip, unsigned shift,
                                       bool keep_wide, int64_t *tu, int64_t *tv) {
    const int64_t pu = rdv_software_perspective_wide_product(u, recip, shift);
    const int64_t pv = rdv_software_perspective_wide_product(v, recip, shift);
    *tu = keep_wide ? pu : rdv_software_perspective_saturate(pu);
    *tv = keep_wide ? pv : rdv_software_perspective_saturate(pv);
}

static inline __attribute__((always_inline)) bool span_project_uv(
    const rdv_software_graphics *e, uint32_t q, uint32_t u,
    uint32_t v, bool const_q, uint32_t const_recip,
    unsigned const_shift, const uint32_t *seed_table,
    bool refine_seed, bool keep_wide, bool zero_uses_uv,
    int64_t *tu, int64_t *tv) {
    if (q == 0u) {
        *tu = zero_uses_uv ? (int32_t)u : 0;
        *tv = zero_uses_uv ? (int32_t)v : 0;
        return true;
    }
    if (const_q && const_recip != 0u) {
        fast_persp_mul_wide(u, v, const_recip, const_shift, keep_wide, tu, tv);
        return true;
    }
    unsigned shift;
    const uint32_t recip =
        rdv_software_perspective_reciprocal(q, seed_table, refine_seed, &shift);
    if (recip != 0u) {
        fast_persp_mul_wide(u, v, recip, shift, keep_wide, tu, tv);
        return true;
    }
    return rdv_software_perspective_project(e, q, u, v, tu, tv);
}

static inline uint32_t tex_load_be16_bounded(const uint8_t *local, uint32_t addr,
                                             uint32_t local_mask, uint32_t local_bytes, bool wrap) {
    if (wrap)
        return load_be16(local + (addr & local_mask));
    return (uint64_t)addr + 2u <= local_bytes ? load_be16(local + addr) : 0u;
}

static inline uint8_t tex_load_u8_bounded(const uint8_t *local, uint32_t addr, uint32_t local_mask,
                                          uint32_t local_bytes, bool wrap) {
    if (wrap)
        return local[addr & local_mask];
    return addr < local_bytes ? local[addr] : 0u;
}

static const uint32_t *span_palette(rdv_software_graphics *e) {
    if (!e->span_palette_valid) {
        for (unsigned i = 0u; i < 16u; ++i) {
            const uint32_t pair = e->pixel[32u + (i >> 1u)];
            const uint32_t entry = (i & 1u) ? pair & 0xffffu : pair >> 16u;
            const uint32_t c = unpack_ordered(entry, e->src_fmt - 4u, e->src_nopad, e->src_bgr);
            e->span_palette[i] = c;
            e->span_palette64[i] = (uint64_t)(c & 255u) |
                                   ((uint64_t)((c >> 8u) & 255u) << 16u) |
                                   ((uint64_t)((c >> 16u) & 255u) << 32u) |
                                   ((uint64_t)(c >> 24u) << 48u);
        }
        e->span_palette_valid = true;
    }
    return e->span_palette;
}

static inline uint32_t palette_nibble(const uint32_t *palette, uint8_t packed, uint32_t u) {
    return palette[(packed >> ((1u - (u & 1u)) * 4u)) & 15u];
}

static inline uint32_t unpack_span_direct16(uint32_t value, unsigned fmt, bool nopad) {
    return nopad ? unpack(value, fmt, true) : unpack16_pad(value, fmt);
}

static inline uint32_t direct_texel_fast_chroma(const uint8_t *local, uint32_t mask,
                                                uint32_t local_bytes, bool wrap, bool in_bounds,
                                                uint32_t row_base, uint32_t u, unsigned format,
                                                unsigned bytes, bool no_pad, bool bgr,
                                                bool chroma_en, const uint32_t *pixel,
                                                uint32_t chroma_color) {
    const uint32_t raw_addr = row_base + u * bytes;
    uint32_t val;
    if (in_bounds) {
        val = bytes == 2u ? load_be16(local + raw_addr) : vram_read_unchecked(local, raw_addr, bytes);
    } else if (wrap) {
        val = bytes == 2u ? load_be16(local + (raw_addr & mask))
                          : vram_read_unchecked(local, raw_addr & mask, bytes);
    } else if ((uint64_t)raw_addr + bytes <= local_bytes) {
        val = bytes == 2u ? load_be16(local + raw_addr) : vram_read_unchecked(local, raw_addr, bytes);
    } else {
        val = 0u;
    }
    if (chroma_en && chroma_matches(pixel, val, bytes))
        return chroma_color;
    if (!bgr && bytes == 2u)
        return unpack_span_direct16(val, format, no_pad);
    return unpack_ordered(val, format, no_pad, bgr);
}

static inline uint32_t sample_span_indexed(const uint8_t *local, uint32_t mask, uint32_t bytes,
                                           bool wrap, bool in_bounds, const uint32_t *palette,
                                           uint32_t src_base, uint32_t stride, uint32_t u,
                                           uint32_t v, uint32_t umask, uint32_t vmask,
                                           bool clamp_u, bool clamp_v, bool filter) {
    const uint32_t u0 = u >> 8u, v0 = v >> 8u;
    const uint32_t row0 = src_base + v0 * stride;
    const uint8_t top = in_bounds ? local[row0 + (u0 >> 1u)]
                                  : tex_load_u8_bounded(local, row0 + (u0 >> 1u), mask, bytes, wrap);
    const uint32_t c00 = palette_nibble(palette, top, u0);
    if (!filter)
        return c00;
    const uint32_t u1 = texture_neighbor(u0, umask, clamp_u);
    const uint32_t v1 = texture_neighbor(v0, vmask, clamp_v);
    const uint32_t row1 = src_base + v1 * stride;
    const uint8_t bottom = in_bounds ? local[row1 + (u0 >> 1u)]
                                     : tex_load_u8_bounded(local, row1 + (u0 >> 1u), mask, bytes, wrap);
    uint8_t right_top = top, right_bottom = bottom;
    if ((u0 >> 1u) != (u1 >> 1u)) {
        if (in_bounds) {
            right_top = local[row0 + (u1 >> 1u)];
            right_bottom = local[row1 + (u1 >> 1u)];
        } else {
            right_top = tex_load_u8_bounded(local, row0 + (u1 >> 1u), mask, bytes, wrap);
            right_bottom = tex_load_u8_bounded(local, row1 + (u1 >> 1u), mask, bytes, wrap);
        }
    }
    return span_bilinear(c00, palette_nibble(palette, right_top, u1),
                         palette_nibble(palette, bottom, u0),
                         palette_nibble(palette, right_bottom, u1), u & 255u, v & 255u);
}

static inline uint32_t sample_span_direct16(const uint8_t *local, uint32_t mask, uint32_t bytes,
                                            bool wrap, bool in_bounds, uint32_t src_base,
                                            uint32_t stride, uint32_t u, uint32_t v,
                                            uint32_t umask, uint32_t vmask, bool clamp_u,
                                            bool clamp_v, unsigned fmt, bool nopad, bool filter) {
    const uint32_t u0 = u >> 8u, v0 = v >> 8u;
    const uint32_t row0 = src_base + v0 * stride;
    const uint32_t w00 = in_bounds ? load_be16(local + row0 + u0 * 2u)
                                   : tex_load_be16_bounded(local, row0 + u0 * 2u, mask, bytes, wrap);
    if (!filter)
        return unpack_span_direct16(w00, fmt, nopad);
    const uint32_t u1 = texture_neighbor(u0, umask, clamp_u);
    const uint32_t v1 = texture_neighbor(v0, vmask, clamp_v);
    const uint32_t row1 = src_base + v1 * stride;
    const uint32_t w10 = in_bounds ? load_be16(local + row0 + u1 * 2u)
                                   : tex_load_be16_bounded(local, row0 + u1 * 2u, mask, bytes, wrap);
    const uint32_t w01 = in_bounds ? load_be16(local + row1 + u0 * 2u)
                                   : tex_load_be16_bounded(local, row1 + u0 * 2u, mask, bytes, wrap);
    const uint32_t w11 = in_bounds ? load_be16(local + row1 + u1 * 2u)
                                   : tex_load_be16_bounded(local, row1 + u1 * 2u, mask, bytes, wrap);
    if (fmt == 4u)
        return span_bilinear565(w00, w10, w01, w11, u & 255u, v & 255u, nopad);
    return span_bilinear(unpack_span_direct16(w00, fmt, nopad), unpack_span_direct16(w10, fmt, nopad),
                         unpack_span_direct16(w01, fmt, nopad), unpack_span_direct16(w11, fmt, nopad),
                         u & 255u, v & 255u);
}

static inline uint32_t modulate_argb_policy(uint32_t color, uint32_t texel, bool rounded_q8) {
#if defined(__x86_64__) || defined(_M_X64)
    const __m128i zero = _mm_setzero_si128();
    const __m128i color16 = _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)color), zero);
    const __m128i texel16 = _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)texel), zero);
    const __m128i biased = _mm_add_epi16(_mm_mullo_epi16(color16, texel16), _mm_set1_epi16(128));
    const __m128i scaled = rounded_q8
                               ? _mm_srli_epi16(biased, 8)
                               : _mm_srli_epi16(_mm_add_epi16(biased, _mm_srli_epi16(biased, 8)), 8);
    return (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(scaled, zero));
#elif defined(__aarch64__) || defined(_M_ARM64)
    const uint16x4_t c16 = vget_low_u16(vmovl_u8(vreinterpret_u8_u32(vdup_n_u32(color))));
    const uint16x4_t t16 = vget_low_u16(vmovl_u8(vreinterpret_u8_u32(vdup_n_u32(texel))));
    const uint16x4_t biased = vmla_u16(vdup_n_u16(128u), c16, t16);
    const uint16x4_t scaled = rounded_q8
                                  ? vshr_n_u16(biased, 8)
                                  : vshr_n_u16(vadd_u16(biased, vshr_n_u16(biased, 8)), 8);
    const uint8x8_t packed = vqmovn_u16(vcombine_u16(scaled, vdup_n_u16(0u)));
    return vget_lane_u32(vreinterpret_u32_u8(packed), 0);
#else
    const rvux_arithmetic policy = rounded_q8 ? RVUX_ROUNDED_Q8 : RVUX_NORMALIZED_255;
    uint32_t result = 0u;
    for (unsigned shift = 0u; shift < 32u; shift += 8u)
        result |= color_product(((color >> shift) & 255u) * ((texel >> shift) & 255u), policy)
                  << shift;
    return result;
#endif
}

/* Reject occluded pixels before sampling, but defer the store until after
 * sampling so a texture can alias the depth buffer in local memory. */
static inline bool span_depth_test(const uint8_t *local, uint32_t mask, uint32_t row,
                                   int32_t x, unsigned mode, bool write, uint32_t z,
                                   uint32_t *pending, uint32_t *depth) {
    *pending = UINT32_MAX;
    if (!mode && !write)
        return true;
    const uint32_t address = (row + (uint32_t)x * 2u) & mask;
    const uint32_t value = (z >> 11u) & 65535u;
    const uint32_t old = mode ? load_be16(local + address) : 0u;
    if (mode && !z_compare(mode, value, old))
        return false;
    if (write && (!mode || value != old)) {
        *pending = address;
        *depth = value;
    }
    return true;
}

/* Keep the variable-format blend path separate from the tighter RGB565
 * loops so adding modes does not increase register pressure in those loops. */
static __attribute__((noinline)) rdv_result
span_blended565(rdv_software_graphics *e, rdv_span_args *a, const uint8_t *dither_row,
                 uint32_t const_recip, unsigned const_shift,
                 bool *any_hit, bool *any_z_write, bool *any_dst_write) {
    rdv_memory *m = e->risc->memory;
    uint8_t *local = m->local;
    const uint32_t local_mask = e->local_mask, local_bytes = (uint32_t)m->local_bytes;
    const bool wrap = m->wrap_local;
    const uint32_t *s = e->pixel;
    const uint32_t z_row_base = s[16] + (uint32_t)a->y * e->z_stride;
    const uint32_t dst_row_base = s[4] + (uint32_t)a->y * e->dst_stride;
    const unsigned dither_xoff = s[17] & 3u;
    const unsigned zmode = e->zmode, src_fmt = e->src_fmt, src_func = e->src_func;
    const bool zwrite = e->zwrite, dither_en = e->dither_en, persp_en = e->persp_en;
    const bool iter_d = a->iter_d, iter_a = a->iter_a, iter_f = a->iter_f;
    const unsigned blend_factors = (s[5] >> 4u) & 255u;
    const uint32_t base_color = a->base_color;
    const int32_t x_step = a->x_step;
    int32_t x = a->x;
    uint32_t z = a->z, q = a->q, u = a->u, v = a->v;
    const uint32_t dz = a->dz, dq = a->dq, du = a->du, dv = a->dv;
    int64_t cr = a->cr, ca = a->ca, cg = a->cg, cb = a->cb, cf = a->cf;
    const int64_t dcr = a->dcr, dca = a->dca, dcg = a->dcg, dcb = a->dcb, dcf = a->dcf;
    /* Blended RGB565 with direct 16-bit or indexed textures. Texture reads
     * precede Z writes, and a real destination read follows the Z write. */
    const uint32_t src_base = s[0], src_stride = e->src_stride;
    const uint32_t umask = e->uv_mask[0], vmask = e->uv_mask[1];
    const bool modulate = src_func == 3u;
    const bool bilinear = e->src_filter;
    const bool clamp_u = e->u_clamp, clamp_v = e->v_clamp;
    const bool indexed = src_fmt >= 8u;
    const uint32_t *palette = indexed ? span_palette(e) : NULL;
    const unsigned src_factor = blend_factors & 15u, dst_factor = blend_factors >> 4u;
    const bool read_dst = e->read_dst_base;
    const uint32_t constant_dst = e->need_dst_base ? s[22] : 0u;
    const bool src_bgr = e->src_bgr, dst_bgr = e->dst_bgr;
    const bool src_nopad = e->src_nopad, dst_nopad = e->dst_nopad;
    const bool swap_uv = e->swap_uv;
    const bool fog_en = e->fog_en, alpha_test_en = e->alpha_test_en;
    const unsigned alpha_thres = s[29] & 255u;
    const uint32_t fog_color = s[21];
    const bool early_z = !alpha_test_en;
    const rvux_pixel_config *cfg = &e->risc->profile.pixel;
    const bool keep_wide = cfg->perspective_overflow == RVUX_PERSPECTIVE_KEEP_WIDE;
    const bool zero_uses_uv = cfg->perspective_zero_uses_uv;
    const bool mod_q8 = cfg->modulate == RVUX_ROUNDED_Q8;
    const bool fog_q8 = cfg->fog == RVUX_ROUNDED_Q8;
    const uint32_t *seed_table = e->active_seed_rom;
    const bool refine_seed =
        rdv_software_perspective_refines_seed(cfg, e->active_seed_origin);
    const bool const_q = persp_en && dq == 0u && seed_table != NULL;
    const bool tex_in_bounds =
        indexed ? ((uint64_t)src_base + (uint64_t)vmask * src_stride + ((uint64_t)umask >> 1u) +
                       1u <= local_bytes)
                : ((uint64_t)src_base + (uint64_t)vmask * src_stride + ((uint64_t)umask + 1u) * 2u <=
                   local_bytes);
    for (unsigned k = 0u; k < a->count; ++k) {
        uint32_t pending_z = UINT32_MAX, depth = 0u;
        if (early_z && !span_depth_test(local, local_mask, z_row_base, x, zmode, zwrite, z,
                                        &pending_z, &depth))
            goto next_blend565;
        {
            int64_t tu = (int32_t)u, tv = (int32_t)v;
            if (persp_en &&
                !span_project_uv(e, q, u, v, const_q, const_recip, const_shift, seed_table,
                                 refine_seed, keep_wide, zero_uses_uv, &tu, &tv))
                return RDV_ERR_UNIMPLEMENTED;
            const uint32_t uf = texture_axis_wide(swap_uv ? tv : tu, umask, clamp_u);
            const uint32_t vf = texture_axis_wide(swap_uv ? tu : tv, vmask, clamp_v);
            uint32_t color;
            if (indexed) {
                color = sample_span_indexed(local, local_mask, local_bytes, wrap, tex_in_bounds,
                                            palette, src_base, src_stride, uf, vf, umask, vmask,
                                            clamp_u, clamp_v, bilinear);
            } else {
                color = sample_span_direct16(local, local_mask, local_bytes, wrap, tex_in_bounds,
                                             src_base, src_stride, uf, vf, umask, vmask,
                                             clamp_u, clamp_v, src_fmt, src_nopad, bilinear);
                if (src_bgr)
                    color = swap_rb(color);
            }
            if (modulate) {
                uint32_t diffuse = base_color;
                if (iter_d)
                    diffuse = (diffuse & 0xff000000u) | (clamp_c8(cr) << 16u) |
                              (clamp_c8(cg) << 8u) | clamp_c8(cb);
                if (iter_a)
                    diffuse = (diffuse & 0x00ffffffu) | (clamp_c8(ca) << 24u);
                color = modulate_argb_policy(diffuse, color, mod_q8);
            }
            if (alpha_test_en && (color >> 24u) <= alpha_thres)
                goto next_blend565;
            if (fog_en) {
                const unsigned fog = clamp_fixed_color((uint32_t)cf);
                color = fog_q8 ? (color & 0xff000000u) |
                                     (lerp_color(fog_color, color, fog) & 0x00ffffffu)
                               : apply_fog(color, fog_color, fog);
            }
            if (!early_z && !span_depth_test(local, local_mask, z_row_base, x, zmode, zwrite, z,
                                             &pending_z, &depth))
                goto next_blend565;
            if (pending_z != UINT32_MAX) {
                store_be16(local + pending_z, depth);
                *any_z_write = true;
            }
            const uint32_t daddr = (dst_row_base + (uint32_t)x * 2u) & local_mask;
            const uint32_t old = read_dst ? load_be16(local + daddr) : 0u;
            uint32_t dst = constant_dst;
            if (read_dst) {
                dst = unpack565_texture(old, dst_nopad);
                if (dst_bgr)
                    dst = swap_rb(dst);
            }
            color = blend_pixel_fast(color, dst, src_factor, dst_factor);
            if (dst_bgr)
                color = swap_rb(color);
            const unsigned dither = dither_en ? dither_row[((unsigned)x + dither_xoff) & 3u] : 0u;
            const uint32_t packed = pack(color, 4u, dither);
            *any_hit = true;
            if (!read_dst || packed != old) {
                store_be16(local + daddr, packed);
                *any_dst_write = true;
            }
        }
    next_blend565:
        x += x_step;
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
    }
    if (*any_hit && read_dst)
        rdv_pixel_registers_note_destination_read(e->pixel_state);
    a->x = x;
    a->z = z;
    a->q = q;
    a->u = u;
    a->v = v;
    a->cr = cr;
    a->ca = ca;
    a->cg = cg;
    a->cb = cb;
    a->cf = cf;
    return RDV_OK;
}

/* Scanline-level fast path for non-parallel 3D spans (direct-color and 4-bit
 * indexed textures, opaque/alpha-tested/blended, Z-scissor, fog, dither).
 * Bit-identical to per-pixel rdv_software_pixel_coverage(), with hoisted state,
 * constant-Q reciprocal hoisting, specialized RGB565 / 4-bit indexed / 32bpp / 8bpp
 * inner loops, early-Z rejection, and coalesced cache invalidation once per scanline. */
rdv_result rdv_software_pixel_span_fast(rdv_software_graphics *e, rdv_span_args *a) {
    static const uint8_t dither_matrix[4][4] = {
        {0u, 12u, 3u, 15u}, {7u, 11u, 4u, 8u}, {13u, 1u, 14u, 2u}, {10u, 6u, 9u, 5u}};
    if (!a->count)
        return RDV_OK;
    rdv_memory *m = e->risc->memory;
    uint8_t *local = m->local;
    const uint32_t local_mask = e->local_mask;
    const uint32_t local_bytes = (uint32_t)m->local_bytes;
    const bool wrap = m->wrap_local;
    const uint32_t *s = e->pixel;
    const unsigned bpp = e->bytes_per_pixel;
    const uint32_t z_row_base = s[16] + (uint32_t)a->y * e->z_stride;
    const uint32_t dst_row_base = s[4] + (uint32_t)a->y * e->dst_stride;
    const uint8_t *dither_row = dither_matrix[((unsigned)a->y + (s[17] >> 4u)) & 3u];
    const unsigned dither_xoff = s[17] & 3u;
    const unsigned zmode = e->zmode;
    const bool zwrite = e->zwrite;
    const bool z_scissor_en = e->draw_writes_z && e->z_scissor_en;
    /* ARGB8888 stores the color without quantization. Leave the guest's
     * DitherEnable intact for the timing model, but omit it from the span. */
    const bool dither_en = e->dither_en && e->dst_fmt != 12u;
    const bool persp_en = e->persp_en;
    const bool fog_en = e->fog_en;
    const bool chroma_en = e->chroma_en;
    const unsigned blend_factors = (s[5] >> 4u) & 255u;
    /* ONE/ZERO is replacement. Keep the original BlendEnable for the
     * triangle and draw clocks, and honor any requested destination read. */
    const bool blend_en = e->blend_en && (blend_factors != 0x67u || e->read_dst_base);
    const unsigned alpha_thres = s[29] & 255u;
    const unsigned src_func = e->src_func;
    const unsigned src_fmt = e->src_fmt;
    const unsigned dst_fmt = e->dst_fmt;
    const bool iter_d = a->iter_d, iter_a = a->iter_a, iter_f = a->iter_f;
    const bool spec_en = e->spec_en;
    const bool iter_s = spec_en && (e->packet.drawctl & 0x400u);
    const uint32_t base_color = a->base_color;
    /* A 565 texel (direct or paletted) has alpha 255, including after
     * filtering. Constant diffuse alpha is also known for untextured spans.
     * Keep the original test when it controls depth/texture access order. */
    const bool alpha_always_passes = !zmode && !zwrite &&
        ((src_func == 0u && !iter_a && (base_color >> 24u) > alpha_thres) ||
         (src_func == 1u && (src_fmt == 4u || src_fmt == 8u) && !chroma_en &&
          alpha_thres < 255u));
    const bool alpha_test_en = e->alpha_test_en && !alpha_always_passes;
    const uint32_t fog_color = s[21];
    const rvux_pixel_config *cfg = &e->risc->profile.pixel;
    const bool keep_wide = cfg->perspective_overflow == RVUX_PERSPECTIVE_KEEP_WIDE;
    const bool zero_uses_uv = cfg->perspective_zero_uses_uv;
    const rvux_arithmetic mod_policy = cfg->modulate;
    const bool mod_q8 = mod_policy == RVUX_ROUNDED_Q8;
    const rvux_arithmetic decal_policy = cfg->decal;
    const bool fog_q8 = cfg->fog == RVUX_ROUNDED_Q8;
    const bool alpha_dither = cfg->alpha_dither;
    const uint32_t *seed_table = e->active_seed_rom;
    const bool refine_seed =
        rdv_software_perspective_refines_seed(cfg, e->active_seed_origin);
    const int32_t x_step = a->x_step;
    int32_t x = a->x;
    uint32_t z = a->z, q = a->q, u = a->u, v = a->v;
    const uint32_t dz = a->dz, dq = a->dq, du = a->du, dv = a->dv;
    int64_t cr = a->cr, ca = a->ca, cg = a->cg, cb = a->cb, cf = a->cf;
    const int64_t dcr = a->dcr, dca = a->dca, dcg = a->dcg, dcb = a->dcb, dcf = a->dcf;
    bool any_hit = false;
    bool any_z_write = false;
    bool any_dst_write = false;
    const int32_t x_start = a->x;
    const int32_t x_end = a->x + (int32_t)(a->count - 1u) * x_step;
    const int32_t x_lo = x_start < x_end ? x_start : x_end;
    const int32_t x_hi = x_start < x_end ? x_end : x_start;

    if (!wrap) {
        const uint64_t d_lo = (uint64_t)s[4] + (uint64_t)(uint32_t)a->y * e->dst_stride +
                              (uint64_t)(uint32_t)x_lo * bpp;
        const uint64_t d_hi = (uint64_t)s[4] + (uint64_t)(uint32_t)a->y * e->dst_stride +
                              (uint64_t)(uint32_t)x_hi * bpp + bpp;
        bool in_bounds = (a->y >= 0 && x_lo >= 0 && d_lo < local_bytes && d_hi <= local_bytes);
        if (in_bounds && (zmode || zwrite)) {
            const uint64_t z_lo = (uint64_t)s[16] + (uint64_t)(uint32_t)a->y * e->z_stride +
                                  (uint64_t)(uint32_t)x_lo * 2u;
            const uint64_t z_hi = (uint64_t)s[16] + (uint64_t)(uint32_t)a->y * e->z_stride +
                                  (uint64_t)(uint32_t)x_hi * 2u + 2u;
            in_bounds = (z_lo < local_bytes && z_hi <= local_bytes);
        }
        if (!in_bounds) {
            for (unsigned k = 0u; k < a->count; ++k) {
                uint32_t color = base_color;
                if (iter_d)
                    color = (color & 0xff000000u) | (clamp_c8(cr) << 16u) | (clamp_c8(cg) << 8u) |
                            clamp_c8(cb);
                if (iter_a)
                    color = (color & 0x00ffffffu) | (clamp_c8(ca) << 24u);
                e->draw_values[PX_Z] = z;
                e->draw_values[PX_Q] = q;
                e->draw_values[PX_U] = u;
                e->draw_values[PX_V] = v;
                e->draw_values[PX_F] = (uint32_t)cf;
                if (iter_s) {
                    for (unsigned i = 0u; i < 3u; ++i)
                        e->draw_values[RDV_TRI_RS + i] =
                            (uint32_t)(a->specular[i] + a->specular_step[i] * k);
                }
                rdv_result prc = rdv_software_pixel_coverage(e, x, a->y, color, 255u);
                if (prc != RDV_OK)
                    return prc;
                x += x_step;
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
            }
            a->x = x;
            a->z = z;
            a->q = q;
            a->u = u;
            a->v = v;
            a->cr = cr;
            a->ca = ca;
            a->cg = cg;
            a->cb = cb;
            a->cf = cf;
            return RDV_OK;
        }
    }

    const bool constant_565 = src_func == 0u && dst_fmt == 4u && !iter_d &&
                              (!fog_en || !iter_f) && a->count >= 8u;
    /* With no texture fetch or alpha iterator, a rejected span changes only
     * the interpolants. The address checks above still precede rejection. */
    const bool constant_alpha_reject = src_func == 0u && !iter_a && alpha_test_en &&
                                       (base_color >> 24u) <= alpha_thres;
    const bool plain_bulk = !dither_en && !fog_en &&
        (src_func == 0u || (src_func == 1u && !persp_en && !e->src_filter &&
                           du == (uint32_t)x_step * 65536u));
    if (constant_alpha_reject)
        goto span_advance;
    if (!spec_en && !zmode && !zwrite && !alpha_test_en && !blend_en && !z_scissor_en &&
        (constant_565 || plain_bulk)) {
        const uint32_t first = (dst_row_base + (uint32_t)x_lo * bpp) & local_mask;
        const unsigned count = a->count;
        const uint32_t size = count * bpp;
        if ((uint64_t)first + size <= local_bytes) {
            if (src_func == 0u && !iter_d && (!iter_a || dst_fmt == 4u)) {
                uint32_t color = base_color;
                if (fog_en) {
                    const unsigned fog = clamp_fixed_color((uint32_t)cf);
                    color = fog_q8 ? lerp_color(fog_color, color, fog)
                                   : apply_fog(color, fog_color, fog);
                }
                if (dither_en)
                    fill_dithered565(local + first, count, color, dither_row,
                                     (unsigned)x_lo + dither_xoff, e->dst_bgr);
                else
                    rdv_software_solid_span(local + first, bpp, count,
                                            pack_ordered(color, dst_fmt, 0u, e->dst_bgr));
                any_dst_write = true;
            } else if (dst_fmt == 4u && src_fmt == 4u && src_func == 1u && !persp_en &&
                       !chroma_en && !e->src_filter && !e->src_nopad && !e->src_bgr && !e->dst_bgr &&
                       !e->swap_uv && !e->u_clamp && !e->v_clamp &&
                       dv == 0u) {
                /* Straight 1:1 point samples retain their packed bits. Keep
                 * the per-pixel path across texture or VRAM wrap, and when
                 * writes could feed back into a subsequent texture sample. */
                const uint32_t u_first = x_step > 0 ? u : u + (count - 1u) * du;
                const uint32_t col = (u_first >> 16u) & e->uv_mask[0];
                const uint32_t row = (v >> 16u) & e->uv_mask[1];
                const uint32_t addr = s[0] + row * e->src_stride + col * 2u;
                const uint32_t texel = wrap ? addr & local_mask : addr;
                if (count <= e->uv_mask[0] + 1u - col &&
                    (uint64_t)texel + size <= local_bytes &&
                    (texel + size <= first || first + size <= texel)) {
                    memcpy(local + first, local + texel, size);
                    any_dst_write = true;
                }
            }
        }
        if (any_dst_write) {
            any_hit = true;
            goto span_advance;
        }
    }

    /* Hoist constant-Q perspective reciprocal ONCE for the entire horizontal span! */
    const bool const_q = src_func != 0u && persp_en && dq == 0u && seed_table != NULL;
    uint32_t const_recip = 0u;
    unsigned const_shift = 0u;
    if (const_q)
        const_recip = rdv_software_perspective_reciprocal(
            q, seed_table, refine_seed, &const_shift);

    /* A 565 replacement texture always produces opaque alpha. For a 565
     * destination, SrcAlpha and either 1-SrcAlpha or DstAlpha reduce to
     * replacement or saturated addition. Retain destination read side effects
     * and the existing packed-value comparison before committing any write. */
    const bool opaque_blend = blend_en && src_fmt == 4u && src_func == 1u && !chroma_en;
    const bool replace_blend = opaque_blend && blend_factors == 0x32u;
    const bool add_blend = opaque_blend && blend_factors == 0x42u && e->read_dst_base;

    /* Avoid native call overhead for short spans and raw RGB565 point copies. */
    const bool raw_point565_copy =
        dst_fmt == 4u && src_fmt == 4u && src_func == 1u && !e->src_filter && !chroma_en &&
        !fog_en && !spec_en && !dither_en && !blend_en && !alpha_test_en && !e->src_bgr &&
        !e->dst_bgr && !e->swap_uv && !z_scissor_en;
    const unsigned min_jit_count = e->pjit_pinned ? 8u : 16u;
    if (a->count >= min_jit_count && !raw_point565_copy &&
        (dst_fmt == 4u || dst_fmt == 12u) &&
        (src_func == 0u || src_func == 1u || src_func == 3u) &&
        (e->pjit_pinned || rdv_pixel_jit_is_enabled())) {
        const bool indexed4 = src_func != 0u && src_fmt >= 8u && src_fmt <= 10u;
        const bool src_fmt_ok =
            src_func == 0u || indexed4 || (src_fmt >= 4u && src_fmt <= 6u);
        const bool eff_chroma = src_func != 0u && !indexed4 && chroma_en;
        const bool chroma_ok = !eff_chroma || (src_fmt >= 4u && src_fmt <= 6u);
        unsigned jit_blend = RDV_PJIT_BLEND_NONE;
        bool blend_ok = true;
        if (blend_en) {
            if (replace_blend)
                jit_blend = RDV_PJIT_BLEND_REPLACE_RD;
            else if (add_blend)
                jit_blend = RDV_PJIT_BLEND_ADD_OPAQUE;
            else if (blend_factors == 0x32u)
                jit_blend = RDV_PJIT_BLEND_SRC_ALPHA;
            else if (blend_factors == 0x77u)
                jit_blend = RDV_PJIT_BLEND_ADDITIVE;
            else if (blend_factors == 0x60u || blend_factors == 0x06u)
                jit_blend = RDV_PJIT_BLEND_MUL_DST;
            else if (blend_factors == 0x37u)
                jit_blend = RDV_PJIT_BLEND_PREMUL;
            else if (blend_factors == 0x66u)
                jit_blend = RDV_PJIT_BLEND_MUL_2X;
            else if (blend_factors == 0x72u)
                jit_blend = RDV_PJIT_BLEND_ALPHA_ADD;
            else
                blend_ok = false;
        }
        const bool persp_ok =
            !persp_en || src_func == 0u ||
            rdv_pixel_jit_seed_valid(seed_table, e->active_seed_rom_count);
        const bool use_z = zmode != 0u || zwrite;
        const uint32_t dst_lo = (dst_row_base + (uint32_t)x_lo * bpp) & local_mask;
        const bool dst_contig = (uint64_t)dst_lo + (uint64_t)a->count * bpp <= local_bytes;
        bool z_contig = true, z_dst_disjoint = true;
        uint32_t z_lo_addr = 0u;
        if (use_z) {
            z_lo_addr = (z_row_base + (uint32_t)x_lo * 2u) & local_mask;
            const uint64_t z_end = (uint64_t)z_lo_addr + (uint64_t)a->count * 2u;
            const uint64_t dst_end = (uint64_t)dst_lo + (uint64_t)a->count * bpp;
            z_contig = z_end <= local_bytes;
            /* A native pair may read its second depth before writing the
             * first color, or write its second depth before reading dst. */
            z_dst_disjoint = z_end <= dst_lo || dst_end <= z_lo_addr;
        }
        bool tex_ok = true;
        if (src_func != 0u) {
            const uint64_t row_bytes =
                indexed4 ? (((uint64_t)e->uv_mask[0] >> 1u) + 1u)
                         : (((uint64_t)e->uv_mask[0] + 1u) * 2u);
            const uint64_t tex_end =
                (uint64_t)s[0] + (uint64_t)e->uv_mask[1] * e->src_stride + row_bytes;
            tex_ok = tex_end <= local_bytes;
            /* Ensure 2-pixel SIMD loop never violates intra-pair Z/dst-aliases-texture ordering */
            if (tex_ok && use_z && zwrite) {
                const uint64_t z_end = (uint64_t)z_lo_addr + (uint64_t)a->count * 2u;
                if ((uint64_t)z_lo_addr < tex_end && (uint64_t)s[0] < z_end)
                    tex_ok = false;
            }
            if (tex_ok) {
                const uint64_t dst_end = (uint64_t)dst_lo + (uint64_t)a->count * bpp;
                if ((uint64_t)dst_lo < tex_end && (uint64_t)s[0] < dst_end)
                    tex_ok = false;
            }
        }
        bool color_ok = true;
        const bool iter_color = iter_d || iter_a;
        if (iter_d) {
            const int64_t n1 = (int64_t)(a->count - 1u);
            color_ok = (cr >= INT32_MIN && cr <= INT32_MAX && dcr >= INT32_MIN &&
                        dcr <= INT32_MAX && cr + dcr * n1 >= INT32_MIN &&
                        cr + dcr * n1 <= INT32_MAX &&
                        cg >= INT32_MIN && cg <= INT32_MAX && dcg >= INT32_MIN &&
                        dcg <= INT32_MAX && cg + dcg * n1 >= INT32_MIN &&
                        cg + dcg * n1 <= INT32_MAX &&
                        cb >= INT32_MIN && cb <= INT32_MAX && dcb >= INT32_MIN &&
                        dcb <= INT32_MAX && cb + dcb * n1 >= INT32_MIN &&
                        cb + dcb * n1 <= INT32_MAX);
        }
        if (color_ok && iter_a) {
            const int64_t n1 = (int64_t)(a->count - 1u);
            color_ok = (ca >= INT32_MIN && ca <= INT32_MAX && dca >= INT32_MIN &&
                        dca <= INT32_MAX && ca + dca * n1 >= INT32_MIN &&
                        ca + dca * n1 <= INT32_MAX);
        }
        const bool jit_iter_s = spec_en && iter_s;
        if (color_ok && jit_iter_s) {
            const int64_t n1 = (int64_t)(a->count - 1u);
            for (unsigned si = 0u; si < 3u; ++si) {
                const int64_t sv = a->specular[si], sd = a->specular_step[si];
                if (sv < INT32_MIN || sv > INT32_MAX || sd < INT32_MIN || sd > INT32_MAX ||
                    sv + sd * n1 < INT32_MIN || sv + sd * n1 > INT32_MAX) {
                    color_ok = false;
                    break;
                }
            }
        }
        if (src_fmt_ok && chroma_ok && blend_ok && persp_ok && dst_contig && z_contig &&
            z_dst_disjoint && tex_ok && color_ok) {
            const bool jit_read_dst = blend_en && e->read_dst_base;
            unsigned jit_persp = RDV_PJIT_PERSP_AFFINE;
            bool force_zero_uv = false;
            if (persp_en && src_func != 0u) {
                if (dq == 0u) {
                    if (q == 0u) {
                        jit_persp = RDV_PJIT_PERSP_AFFINE;
                        force_zero_uv = !zero_uses_uv;
                    } else {
                        jit_persp = RDV_PJIT_PERSP_CONST_Q;
                    }
                } else {
                    jit_persp = RDV_PJIT_PERSP_VARY_Q;
                }
            }
            rdv_pixel_jit_key key;
            key.raw = 0u;
            key.f.dst_fmt          = dst_fmt;
            key.f.src_func         = src_func;
            key.f.src_fmt          = indexed4 ? 8u : (src_func ? src_fmt : 0u);
            key.f.src_filter       = (src_func != 0u && e->src_filter) ? 1u : 0u;
            key.f.src_nopad        = (src_func != 0u && !indexed4 && e->src_nopad) ? 1u : 0u;
            key.f.src_bgr          = (src_func != 0u && !indexed4 && e->src_bgr) ? 1u : 0u;
            key.f.dst_nopad        = (jit_read_dst && e->dst_nopad) ? 1u : 0u;
            key.f.dst_bgr          = e->dst_bgr ? 1u : 0u;
            key.f.swap_uv          = (src_func != 0u && e->swap_uv) ? 1u : 0u;
            key.f.u_clamp          = (src_func != 0u && e->u_clamp) ? 1u : 0u;
            key.f.v_clamp          = (src_func != 0u && e->v_clamp) ? 1u : 0u;
            key.f.persp_mode       = jit_persp;
            key.f.refine_seed      = (jit_persp == RDV_PJIT_PERSP_VARY_Q && refine_seed) ? 1u : 0u;
            key.f.keep_wide        = (jit_persp != RDV_PJIT_PERSP_AFFINE && keep_wide) ? 1u : 0u;
            key.f.zero_uses_uv     = (jit_persp == RDV_PJIT_PERSP_VARY_Q && zero_uses_uv) ? 1u : 0u;
            key.f.zmode            = zmode;
            key.f.zwrite           = zwrite ? 1u : 0u;
            key.f.z_scissor_en     = z_scissor_en ? 1u : 0u;
            key.f.chroma_en        = eff_chroma ? 1u : 0u;
            key.f.alpha_test_en    = alpha_test_en ? 1u : 0u;
            key.f.blend_mode       = jit_blend;
            key.f.read_dst         = jit_read_dst ? 1u : 0u;
            key.f.fog_en           = fog_en ? 1u : 0u;
            key.f.fog_q8           = (fog_en && fog_q8) ? 1u : 0u;
            key.f.mod_q8           = (src_func == 3u && mod_q8) ? 1u : 0u;
            key.f.dither_en        = dither_en ? 1u : 0u;
            key.f.iter_color       = (iter_color && (src_func == 0u || src_func == 3u)) ? 1u : 0u;
            key.f.iter_f           = (fog_en && iter_f) ? 1u : 0u;
            key.f.spec_en          = spec_en ? 1u : 0u;
            key.f.iter_s           = jit_iter_s ? 1u : 0u;
            key.f.chroma_magenta   = (eff_chroma && ((s[1] & 0x4000u) != 0u)) ? 1u : 0u;
            key.f.x_neg            = (x_step < 0) ? 1u : 0u;

            rdv_pixel_jit_ctx jctx;
            jctx.dst_ptr = local + ((dst_row_base + (uint32_t)x_start * bpp) & local_mask);
            jctx.count   = a->count;
            if (use_z)
                jctx.z_ptr = local + ((z_row_base + (uint32_t)x_start * 2u) & local_mask);
            if (use_z || z_scissor_en) {
                jctx.z  = z;
                jctx.dz = dz;
            }
            if (src_func != 0u) {
                jctx.tex_base   = local + s[0];
                jctx.src_stride = e->src_stride;
                jctx.umask      = e->uv_mask[0];
                jctx.vmask      = e->uv_mask[1];
                jctx.umask_f    = (e->uv_mask[0] << 8u) | 255u;
                jctx.vmask_f    = (e->uv_mask[1] << 8u) | 255u;
                jctx.u_edge     = e->uv_mask[0] << 8u;
                jctx.v_edge     = e->uv_mask[1] << 8u;
                jctx.u  = force_zero_uv ? 0u : u;
                jctx.du = force_zero_uv ? 0u : du;
                jctx.v  = force_zero_uv ? 0u : v;
                jctx.dv = force_zero_uv ? 0u : dv;
                if (jit_persp == RDV_PJIT_PERSP_CONST_Q) {
                    jctx.const_recip = const_recip;
                    jctx.const_shift = const_shift;
                    jctx.const_bias  = const_shift ? ((UINT64_C(1) << const_shift) - 1u) : 0u;
                } else if (jit_persp == RDV_PJIT_PERSP_VARY_Q) {
                    jctx.seed_table = seed_table;
                    jctx.q  = q;
                    jctx.dq = dq;
                }
                if (eff_chroma) {
                    jctx.chroma_val  = s[23];
                    jctx.chroma_mask = s[26];
                }
                if (indexed4) {
                    (void)span_palette(e);
                    jctx.pal64 = e->span_palette64;
                }
            }
            if (alpha_test_en)
                jctx.alpha_thres = alpha_thres;
            if (fog_en) {
                if (iter_f) {
                    jctx.cf  = (uint32_t)cf;
                    jctx.dcf = (uint32_t)dcf;
                } else {
                    jctx.const_fog = clamp_fixed_color((uint32_t)cf);
                }
                jctx.fog_color16[0] = (uint16_t)(fog_color & 255u);
                jctx.fog_color16[1] = (uint16_t)((fog_color >> 8u) & 255u);
                jctx.fog_color16[2] = (uint16_t)((fog_color >> 16u) & 255u);
                jctx.fog_color16[3] = 0u;
                jctx.fog_color16[4] = jctx.fog_color16[5] = jctx.fog_color16[6] = jctx.fog_color16[7] = 0u;
            }
            if (spec_en) {
                if (jit_iter_s) {
                    /* specular[0]=R, [1]=G, [2]=B -> XMM order [B, G, R, 0] */
                    jctx.s_init[0] = (int32_t)a->specular[2];
                    jctx.s_init[1] = (int32_t)a->specular[1];
                    jctx.s_init[2] = (int32_t)a->specular[0];
                    jctx.s_init[3] = 0;
                    jctx.s_step[0] = (int32_t)a->specular_step[2];
                    jctx.s_step[1] = (int32_t)a->specular_step[1];
                    jctx.s_step[2] = (int32_t)a->specular_step[0];
                    jctx.s_step[3] = 0;
                } else {
                    const uint32_t sc = s[30];
                    jctx.spec_color16[0] = jctx.spec_color16[4] = (uint16_t)(sc & 255u);
                    jctx.spec_color16[1] = jctx.spec_color16[5] = (uint16_t)((sc >> 8u) & 255u);
                    jctx.spec_color16[2] = jctx.spec_color16[6] = (uint16_t)((sc >> 16u) & 255u);
                    jctx.spec_color16[3] = jctx.spec_color16[7] = 0u;
                }
            }
            if (key.f.iter_color) {
                jctx.c_init[0] = iter_d ? (int32_t)cb : (int32_t)((base_color & 255u) << 16u);
                jctx.c_init[1] = iter_d ? (int32_t)cg : (int32_t)(((base_color >> 8u) & 255u) << 16u);
                jctx.c_init[2] = iter_d ? (int32_t)cr : (int32_t)(((base_color >> 16u) & 255u) << 16u);
                jctx.c_init[3] = iter_a ? (int32_t)ca : (int32_t)((base_color >> 24u) << 16u);
                jctx.c_step[0] = iter_d ? (int32_t)dcb : 0;
                jctx.c_step[1] = iter_d ? (int32_t)dcg : 0;
                jctx.c_step[2] = iter_d ? (int32_t)dcr : 0;
                jctx.c_step[3] = iter_a ? (int32_t)dca : 0;
            } else if (src_func == 0u || src_func == 3u) {
                jctx.base_color16[0] = (uint16_t)(base_color & 255u);
                jctx.base_color16[1] = (uint16_t)((base_color >> 8u) & 255u);
                jctx.base_color16[2] = (uint16_t)((base_color >> 16u) & 255u);
                jctx.base_color16[3] = (uint16_t)(base_color >> 24u);
            }
            if (blend_en && !jit_read_dst) {
                const uint32_t cd = e->need_dst_base ? s[22] : 0u;
                jctx.const_dst16[0] = (uint16_t)(cd & 255u);
                jctx.const_dst16[1] = (uint16_t)((cd >> 8u) & 255u);
                jctx.const_dst16[2] = (uint16_t)((cd >> 16u) & 255u);
                jctx.const_dst16[3] = (uint16_t)(cd >> 24u);
            }
            if (dither_en) {
                jctx.dith_init = ((unsigned)x_start + dither_xoff) & 3u;
                for (unsigned di = 0u; di < 4u; ++di) {
                    const uint64_t d5 = (uint64_t)(dither_row[di] >> 1u);
                    const uint64_t d6 = (uint64_t)(dither_row[di] >> 2u);
                    jctx.dither_vec[di] = d5 | (d6 << 16u) | (d5 << 32u);
                }
                jctx.dither_vec[4] = jctx.dither_vec[0];
            }

            const bool jit_ok =
                e->pjit_pinned
                    ? rdv_pixel_jit_exec_pinned(&e->pjit_pin_idx, e->pjit_pin_stripe,
                                                &e->pjit_pin_gen, key, &jctx, &e->last_pjit_key,
                                                &e->last_pjit_gen, &e->last_pjit_fn)
                    : rdv_pixel_jit_exec(key, &jctx, &e->last_pjit_key, &e->last_pjit_gen,
                                         &e->last_pjit_fn);
            if (jit_ok) {
                any_hit       = (jctx.dirty_flags & 1u) != 0u;
                any_z_write   = (jctx.dirty_flags & 2u) != 0u;
                any_dst_write = (jctx.dirty_flags & 4u) != 0u;
                if (any_hit && jit_read_dst)
                    rdv_pixel_registers_note_destination_read(e->pixel_state);

                const unsigned cnt = a->count;
                x += (int32_t)cnt * x_step;
                z += dz * cnt;
                q += dq * cnt;
                u += du * cnt;
                v += dv * cnt;
                if (iter_d) {
                    cr += dcr * (int64_t)cnt;
                    cg += dcg * (int64_t)cnt;
                    cb += dcb * (int64_t)cnt;
                }
                if (iter_a)
                    ca += dca * (int64_t)cnt;
                if (iter_f)
                    cf += dcf * (int64_t)cnt;
                goto span_finish;
            }
        }
    }
    /* Specialized hot path 1: RGB565 point or bilinear texturing with
     * perspective or affine coordinates, clamp or wrap, modulate or replace, and optional fog. */
    if (!spec_en && dst_fmt == 4u && src_fmt == 4u && (src_func == 3u || src_func == 1u) &&
        (!persp_en || seed_table) && !chroma_en && !e->src_bgr && !e->dst_bgr && !e->swap_uv &&
        !alpha_test_en && (!blend_en || replace_blend || add_blend) && !z_scissor_en) {
        const bool read_dst = (replace_blend || add_blend) && e->read_dst_base;
        const uint32_t src_base = s[0], src_stride = e->src_stride;
        const uint32_t umask = e->uv_mask[0], vmask = e->uv_mask[1];
        const bool u_clamp = e->u_clamp, v_clamp = e->v_clamp;
        const unsigned base_r = (base_color >> 16u) & 255u;
        const unsigned base_g = (base_color >> 8u) & 255u;
        const unsigned base_b = base_color & 255u;
        const bool modulate = src_func == 3u;
        const bool bilinear = e->src_filter, nopad = e->src_nopad;

        /* Point-sampled opaque spans have no destination read or depth
         * decision. Keep this loop independent of the filtered/depth path
         * so those modes do not add branches or live registers here. */
        if (!bilinear && !dither_en && !zmode && !zwrite && !u_clamp && !v_clamp && !read_dst &&
            !fog_en) {
            for (unsigned k = 0u; k < a->count; ++k) {
                int64_t tu = (int32_t)u, tv = (int32_t)v;
                if (persp_en &&
                    !span_project_uv(e, q, u, v, const_q, const_recip, const_shift, seed_table,
                                     refine_seed, keep_wide, zero_uses_uv, &tu, &tv))
                    return RDV_ERR_UNIMPLEMENTED;
                const uint32_t row = src_base + (((uint32_t)tv >> 16u) & vmask) * src_stride;
                uint32_t packed = tex_load_be16_bounded(
                    local, row + (((uint32_t)tu >> 16u) & umask) * 2u, local_mask, local_bytes,
                    wrap);
                if (modulate) {
                    const uint32_t texel = unpack565_texture(packed, nopad);
                    const unsigned r = color_product((iter_d ? clamp_c8(cr) : base_r) *
                                                     ((texel >> 16u) & 255u), mod_policy);
                    const unsigned g = color_product((iter_d ? clamp_c8(cg) : base_g) *
                                                     ((texel >> 8u) & 255u), mod_policy);
                    const unsigned b = color_product((iter_d ? clamp_c8(cb) : base_b) *
                                                     (texel & 255u), mod_policy);
                    packed = ((r >> 3u) << 11u) | ((g >> 2u) << 5u) | (b >> 3u);
                }
                store_be16(local + ((dst_row_base + (uint32_t)x * 2u) & local_mask), packed);
                x += x_step;
                q += dq;
                u += du;
                v += dv;
                if (iter_d) {
                    cr += dcr;
                    cg += dcg;
                    cb += dcb;
                }
            }
            z += dz * a->count;
            if (iter_a)
                ca += dca * (int64_t)a->count;
            if (iter_f)
                cf += dcf * (int64_t)a->count;
            any_hit = any_dst_write = a->count != 0u;
            goto span_finish;
        }

        /* When src_base + vmask*src_stride + (umask+1)*2 <= local_bytes (<= local_mask+1),
         * every texel address fits cleanly inside VRAM even when wrap_local is enabled. */
        const bool tex_in_bounds =
            (uint64_t)src_base + (uint64_t)vmask * src_stride + ((uint64_t)umask + 1u) * 2u <=
            local_bytes;
        /* Dedicated hot loop for unfogged bilinear RGB565 texturing (with optional Z, modulate,
         * dither) when the texture fits cleanly inside VRAM. */
        if (bilinear && tex_in_bounds && !add_blend && !read_dst && !fog_en) {
            for (unsigned k = 0u; k < a->count; ++k) {
                uint32_t pending_z, depth = 0u;
                if (!span_depth_test(local, local_mask, z_row_base, x, zmode, zwrite, z,
                                     &pending_z, &depth))
                    goto next_bilerp565;
                {
                    int64_t tu = (int32_t)u, tv = (int32_t)v;
                    if (persp_en &&
                        !span_project_uv(e, q, u, v, const_q, const_recip, const_shift, seed_table,
                                         refine_seed, keep_wide, zero_uses_uv, &tu, &tv))
                        return RDV_ERR_UNIMPLEMENTED;
                    const uint32_t uf = texture_axis_wide(tu, umask, u_clamp);
                    const uint32_t vf = texture_axis_wide(tv, vmask, v_clamp);
                    const uint32_t u0 = uf >> 8u;
                    const uint32_t v0 = vf >> 8u;
                    const uint32_t u1 = texture_neighbor(u0, umask, u_clamp);
                    const uint32_t v1 = texture_neighbor(v0, vmask, v_clamp);
                    const uint8_t *r0 = local + src_base + v0 * src_stride;
                    const uint8_t *r1 = local + src_base + v1 * src_stride;
                    uint32_t tex = span_bilinear565(
                        load_be16(r0 + u0 * 2u), load_be16(r0 + u1 * 2u),
                        load_be16(r1 + u0 * 2u), load_be16(r1 + u1 * 2u),
                        uf & 255u, vf & 255u, nopad);
                    unsigned r = (tex >> 16u) & 255u;
                    unsigned g = (tex >> 8u) & 255u;
                    unsigned b = tex & 255u;
                    if (modulate) {
                        const unsigned lr = iter_d ? clamp_c8(cr) : base_r;
                        const unsigned lg = iter_d ? clamp_c8(cg) : base_g;
                        const unsigned lb = iter_d ? clamp_c8(cb) : base_b;
                        r = color_product(lr * r, mod_policy);
                        g = color_product(lg * g, mod_policy);
                        b = color_product(lb * b, mod_policy);
                    }
                    if (dither_en) {
                        const unsigned dith = dither_row[((unsigned)x + dither_xoff) & 3u];
                        r += dith >> 1u;
                        g += dith >> 2u;
                        b += dith >> 1u;
                        if (r > 255u) r = 255u;
                        if (g > 255u) g = 255u;
                        if (b > 255u) b = 255u;
                    }
                    const uint32_t packed = ((r >> 3u) << 11u) | ((g >> 2u) << 5u) | (b >> 3u);
                    if (pending_z != UINT32_MAX) {
                        store_be16(local + pending_z, depth);
                        any_z_write = true;
                    }
                    store_be16(local + ((dst_row_base + (uint32_t)x * 2u) & local_mask), packed);
                    any_hit = any_dst_write = true;
                }
            next_bilerp565:
                x += x_step;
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
            }
            if (iter_f)
                cf += dcf * (int64_t)a->count;
            goto span_finish;
        }

        /* Dedicated hot loop for fogged bilinear RGB565 texturing (outdoor racing/terrain). */
        if (bilinear && tex_in_bounds && !add_blend && !read_dst && fog_en) {
            for (unsigned k = 0u; k < a->count; ++k) {
                uint32_t pending_z, depth = 0u;
                if (!span_depth_test(local, local_mask, z_row_base, x, zmode, zwrite, z,
                                     &pending_z, &depth))
                    goto next_bilerp565_fog;
                {
                    int64_t tu = (int32_t)u, tv = (int32_t)v;
                    if (persp_en &&
                        !span_project_uv(e, q, u, v, const_q, const_recip, const_shift, seed_table,
                                         refine_seed, keep_wide, zero_uses_uv, &tu, &tv))
                        return RDV_ERR_UNIMPLEMENTED;
                    const uint32_t uf = texture_axis_wide(tu, umask, u_clamp);
                    const uint32_t vf = texture_axis_wide(tv, vmask, v_clamp);
                    const uint32_t u0 = uf >> 8u;
                    const uint32_t v0 = vf >> 8u;
                    const uint32_t u1 = texture_neighbor(u0, umask, u_clamp);
                    const uint32_t v1 = texture_neighbor(v0, vmask, v_clamp);
                    const uint8_t *r0 = local + src_base + v0 * src_stride;
                    const uint8_t *r1 = local + src_base + v1 * src_stride;
                    uint32_t rgb = span_bilinear565(
                        load_be16(r0 + u0 * 2u), load_be16(r0 + u1 * 2u),
                        load_be16(r1 + u0 * 2u), load_be16(r1 + u1 * 2u),
                        uf & 255u, vf & 255u, nopad);
                    if (modulate) {
                        const uint32_t diffuse =
                            iter_d ? (0xff000000u | (clamp_c8(cr) << 16u) | (clamp_c8(cg) << 8u) |
                                      clamp_c8(cb))
                                   : base_color;
                        rgb = modulate_argb_policy(diffuse, rgb, mod_q8);
                    }
                    const unsigned fog = clamp_fixed_color((uint32_t)cf);
                    rgb = fog_q8 ? lerp_color(fog_color, rgb, fog) : apply_fog(rgb, fog_color, fog);
                    unsigned r = (rgb >> 16u) & 255u;
                    unsigned g = (rgb >> 8u) & 255u;
                    unsigned b = rgb & 255u;
                    if (dither_en) {
                        const unsigned dith = dither_row[((unsigned)x + dither_xoff) & 3u];
                        r += dith >> 1u;
                        g += dith >> 2u;
                        b += dith >> 1u;
                        if (r > 255u) r = 255u;
                        if (g > 255u) g = 255u;
                        if (b > 255u) b = 255u;
                    }
                    const uint32_t packed = ((r >> 3u) << 11u) | ((g >> 2u) << 5u) | (b >> 3u);
                    if (pending_z != UINT32_MAX) {
                        store_be16(local + pending_z, depth);
                        any_z_write = true;
                    }
                    store_be16(local + ((dst_row_base + (uint32_t)x * 2u) & local_mask), packed);
                    any_hit = any_dst_write = true;
                }
            next_bilerp565_fog:
                x += x_step;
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
            }
            goto span_finish;
        }

        for (unsigned k = 0u; k < a->count; ++k) {
            uint32_t pending_z, depth = 0u;
            if (!span_depth_test(local, local_mask, z_row_base, x, zmode, zwrite, z,
                                 &pending_z, &depth))
                goto next_fast565;
            {
                int64_t tu = (int32_t)u, tv = (int32_t)v;
                if (persp_en &&
                    !span_project_uv(e, q, u, v, const_q, const_recip, const_shift, seed_table,
                                     refine_seed, keep_wide, zero_uses_uv, &tu, &tv))
                    return RDV_ERR_UNIMPLEMENTED;
                const uint32_t uf = texture_axis_wide(tu, umask, u_clamp);
                const uint32_t vf = texture_axis_wide(tv, vmask, v_clamp);
                const uint32_t u0 = uf >> 8u;
                const uint32_t v0 = vf >> 8u;
                const uint32_t row0 = src_base + v0 * src_stride;
                uint32_t packed;
                uint32_t old = 0u;
                const uint32_t daddr = (dst_row_base + (uint32_t)x * 2u) & local_mask;
                if (!bilinear && !modulate && !fog_en && !dither_en && !add_blend) {
                    /* Direct 16-bit RGB565 copy (point replace, zero unpack/repack!) */
                    packed = tex_in_bounds
                                 ? load_be16(local + row0 + u0 * 2u)
                                 : tex_load_be16_bounded(local, row0 + u0 * 2u, local_mask,
                                                         local_bytes, wrap);
                } else {
                    uint32_t tex;
                    if (bilinear) {
                        const unsigned fu = uf & 255u;
                        const unsigned fv = vf & 255u;
                        const uint32_t u1 = texture_neighbor(u0, umask, u_clamp);
                        const uint32_t v1 = texture_neighbor(v0, vmask, v_clamp);
                        const uint32_t row1 = src_base + v1 * src_stride;
                        const uint32_t w00 = tex_load_be16_bounded(
                            local, row0 + u0 * 2u, local_mask, local_bytes, wrap);
                        const uint32_t w10 = tex_load_be16_bounded(
                            local, row0 + u1 * 2u, local_mask, local_bytes, wrap);
                        const uint32_t w01 = tex_load_be16_bounded(
                            local, row1 + u0 * 2u, local_mask, local_bytes, wrap);
                        const uint32_t w11 = tex_load_be16_bounded(
                            local, row1 + u1 * 2u, local_mask, local_bytes, wrap);
                        tex = span_bilinear565(w00, w10, w01, w11, fu, fv, nopad);
                    } else {
                        const uint32_t w00 = tex_in_bounds
                                                 ? load_be16(local + row0 + u0 * 2u)
                                                 : tex_load_be16_bounded(local, row0 + u0 * 2u,
                                                                         local_mask, local_bytes,
                                                                         wrap);
                        tex = unpack565_texture(w00, nopad);
                    }
                    unsigned r = (tex >> 16u) & 255u;
                    unsigned g = (tex >> 8u) & 255u;
                    unsigned b = tex & 255u;
                    if (modulate) {
                        const unsigned lr = iter_d ? clamp_c8(cr) : base_r;
                        const unsigned lg = iter_d ? clamp_c8(cg) : base_g;
                        const unsigned lb = iter_d ? clamp_c8(cb) : base_b;
                        r = color_product(lr * r, mod_policy);
                        g = color_product(lg * g, mod_policy);
                        b = color_product(lb * b, mod_policy);
                    }
                    if (fog_en) {
                        const uint32_t rgb = (r << 16u) | (g << 8u) | b;
                        const unsigned fog = clamp_fixed_color((uint32_t)cf);
                        const uint32_t fogged = fog_q8 ? lerp_color(fog_color, rgb, fog)
                                                       : apply_fog(rgb, fog_color, fog);
                        r = (fogged >> 16u) & 255u;
                        g = (fogged >> 8u) & 255u;
                        b = fogged & 255u;
                    }
                    if (add_blend) {
                        /* Sample before the Z write, then read color in guest
                         * order even if destination and Z alias. */
                        if (pending_z != UINT32_MAX) {
                            store_be16(local + pending_z, depth);
                            any_z_write = true;
                            pending_z = UINT32_MAX;
                        }
                        old = load_be16(local + daddr);
                        const uint32_t dst = unpack(old, 4u, e->dst_nopad);
                        r += (dst >> 16u) & 255u;
                        g += (dst >> 8u) & 255u;
                        b += dst & 255u;
                    }
                    if (dither_en || add_blend) {
                        const unsigned dith = dither_en ? dither_row[((unsigned)x + dither_xoff) & 3u] : 0u;
                        const unsigned d5 = dith >> 1u, d6 = dith >> 2u;
                        r += d5;
                        g += d6;
                        b += d5;
                        if (r > 255u)
                            r = 255u;
                        if (g > 255u)
                            g = 255u;
                        if (b > 255u)
                            b = 255u;
                    }
                    packed = ((r >> 3u) << 11u) | ((g >> 2u) << 5u) | (b >> 3u);
                }
                if (pending_z != UINT32_MAX) {
                    store_be16(local + pending_z, depth);
                    any_z_write = true;
                }
                if (read_dst && !add_blend)
                    old = load_be16(local + daddr);
                any_hit = true;
                if (!read_dst || packed != old) {
                    store_be16(local + daddr, packed);
                    any_dst_write = true;
                }
            }
        next_fast565:
            x += x_step;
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
        }
        if (any_hit && read_dst)
            rdv_pixel_registers_note_destination_read(e->pixel_state);
    } else if (!spec_en && dst_fmt == 4u && src_fmt == 4u && (src_func == 3u || src_func == 1u) &&
               (!persp_en || seed_table) && chroma_en && !e->src_filter && !e->src_bgr &&
               !e->dst_bgr && !e->swap_uv && !blend_en && !z_scissor_en && !(s[1] & 0x4000u)) {
        /* Hot path 1b: Point-sampled Chroma-Key RGB565 (sprites, cutouts, signs, fences, wheels). */
        const uint32_t src_base = s[0], src_stride = e->src_stride;
        const uint32_t umask = e->uv_mask[0], vmask = e->uv_mask[1];
        const bool u_clamp = e->u_clamp, v_clamp = e->v_clamp;
        const unsigned base_a = base_color >> 24u;
        const unsigned base_r = (base_color >> 16u) & 255u;
        const unsigned base_g = (base_color >> 8u) & 255u;
        const unsigned base_b = base_color & 255u;
        const bool modulate = src_func == 3u, nopad = e->src_nopad;
        const bool early_z = !alpha_test_en;
        const bool tex_in_bounds =
            (uint64_t)src_base + (uint64_t)vmask * src_stride + ((uint64_t)umask + 1u) * 2u <=
            local_bytes;
        for (unsigned k = 0u; k < a->count; ++k) {
            uint32_t pending_z = UINT32_MAX, depth = 0u;
            if (early_z && !span_depth_test(local, local_mask, z_row_base, x, zmode, zwrite, z,
                                            &pending_z, &depth))
                goto next_chroma565;
            {
                int64_t tu = (int32_t)u, tv = (int32_t)v;
                if (persp_en &&
                    !span_project_uv(e, q, u, v, const_q, const_recip, const_shift, seed_table,
                                     refine_seed, keep_wide, zero_uses_uv, &tu, &tv))
                    return RDV_ERR_UNIMPLEMENTED;
                const uint32_t u0 = texture_axis_wide(tu, umask, u_clamp) >> 8u;
                const uint32_t v0 = texture_axis_wide(tv, vmask, v_clamp) >> 8u;
                const uint32_t row0 = src_base + v0 * src_stride;
                const uint32_t w00 = tex_in_bounds
                                         ? load_be16(local + row0 + u0 * 2u)
                                         : tex_load_be16_bounded(local, row0 + u0 * 2u, local_mask,
                                                                 local_bytes, wrap);
                const bool matched = chroma_matches(s, w00, 2u);
                if (matched && alpha_test_en)
                    goto next_chroma565;
                if (alpha_test_en) {
                    const unsigned out_a =
                        modulate ? color_product((iter_a ? clamp_c8(ca) : base_a) * 255u, mod_policy)
                                 : 255u;
                    if (out_a <= alpha_thres)
                        goto next_chroma565;
                }
                if (!early_z && !span_depth_test(local, local_mask, z_row_base, x, zmode, zwrite, z,
                                                 &pending_z, &depth))
                    goto next_chroma565;
                uint32_t packed;
                if (!matched && !modulate && !fog_en && !dither_en) {
                    packed = w00;
                } else {
                    unsigned r = 0u, g = 0u, b = 0u;
                    if (!matched) {
                        const uint32_t tex = unpack565_texture(w00, nopad);
                        r = (tex >> 16u) & 255u;
                        g = (tex >> 8u) & 255u;
                        b = tex & 255u;
                        if (modulate) {
                            const unsigned lr = iter_d ? clamp_c8(cr) : base_r;
                            const unsigned lg = iter_d ? clamp_c8(cg) : base_g;
                            const unsigned lb = iter_d ? clamp_c8(cb) : base_b;
                            r = color_product(lr * r, mod_policy);
                            g = color_product(lg * g, mod_policy);
                            b = color_product(lb * b, mod_policy);
                        }
                    }
                    if (fog_en) {
                        const uint32_t rgb = (r << 16u) | (g << 8u) | b;
                        const unsigned fog = clamp_fixed_color((uint32_t)cf);
                        const uint32_t fogged = fog_q8 ? lerp_color(fog_color, rgb, fog)
                                                       : apply_fog(rgb, fog_color, fog);
                        r = (fogged >> 16u) & 255u;
                        g = (fogged >> 8u) & 255u;
                        b = fogged & 255u;
                    }
                    if (dither_en) {
                        const unsigned dith = dither_row[((unsigned)x + dither_xoff) & 3u];
                        r += dith >> 1u;
                        g += dith >> 2u;
                        b += dith >> 1u;
                        if (r > 255u) r = 255u;
                        if (g > 255u) g = 255u;
                        if (b > 255u) b = 255u;
                    }
                    packed = ((r >> 3u) << 11u) | ((g >> 2u) << 5u) | (b >> 3u);
                }
                if (pending_z != UINT32_MAX) {
                    store_be16(local + pending_z, depth);
                    any_z_write = true;
                }
                store_be16(local + ((dst_row_base + (uint32_t)x * 2u) & local_mask), packed);
                any_hit = any_dst_write = true;
            }
        next_chroma565:
            x += x_step;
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
        }
    } else if (!spec_en && dst_fmt == 4u && blend_en &&
               ((src_fmt >= 4u && src_fmt <= 6u) || (src_fmt >= 8u && src_fmt <= 10u)) &&
               (!chroma_en || src_fmt >= 8u) &&
               (src_func == 3u || src_func == 1u) && (!persp_en || seed_table) &&
               !z_scissor_en) {
        const rdv_result rc = span_blended565(e, a, dither_row, const_recip, const_shift,
                                               &any_hit, &any_z_write, &any_dst_write);
        if (rc != RDV_OK)
            return rc;
        goto span_notify;
    } else if (!spec_en && dst_fmt == 4u && (src_fmt >= 8u && src_fmt <= 10u) &&
               (src_func == 3u || src_func == 1u) && (!persp_en || seed_table) && !e->dst_bgr &&
               !blend_en && !z_scissor_en) {
        /* Opaque/alpha-tested/fogged RGB565 with point or bilinear 4-bit indexed textures.
         * (4-bit indexed textures ignore ChromaKey per Rev B §4.14.) */
        const bool clamp_u = e->u_clamp, clamp_v = e->v_clamp, swap_uv = e->swap_uv;
        const uint32_t src_base = s[0], src_stride = e->src_stride;
        const uint32_t umask = e->uv_mask[0], vmask = e->uv_mask[1];
        const unsigned base_a = base_color >> 24u;
        const unsigned base_r = (base_color >> 16u) & 255u;
        const unsigned base_g = (base_color >> 8u) & 255u;
        const unsigned base_b = base_color & 255u;
        const bool modulate = src_func == 3u;
        const bool bilinear = e->src_filter;
        const bool early_z = !alpha_test_en;
        const bool tex_in_bounds =
            (uint64_t)src_base + (uint64_t)vmask * src_stride + ((uint64_t)umask >> 1u) + 1u <=
            local_bytes;
        const uint32_t *pal4 = span_palette(e);
        for (unsigned k = 0u; k < a->count; ++k) {
            uint32_t pending_z = UINT32_MAX, depth = 0u;
            if (early_z && !span_depth_test(local, local_mask, z_row_base, x, zmode, zwrite, z,
                                            &pending_z, &depth))
                goto next_idx4;
            {
                int64_t tu = (int32_t)u, tv = (int32_t)v;
                if (persp_en &&
                    !span_project_uv(e, q, u, v, const_q, const_recip, const_shift, seed_table,
                                     refine_seed, keep_wide, zero_uses_uv, &tu, &tv))
                    return RDV_ERR_UNIMPLEMENTED;
                const uint32_t uf = texture_axis_wide(swap_uv ? tv : tu, umask, clamp_u);
                const uint32_t vf = texture_axis_wide(swap_uv ? tu : tv, vmask, clamp_v);
                const uint32_t tex = sample_span_indexed(
                    local, local_mask, local_bytes, wrap, tex_in_bounds, pal4, src_base, src_stride,
                    uf, vf, umask, vmask, clamp_u, clamp_v, bilinear);
                if (alpha_test_en) {
                    const unsigned ta = tex >> 24u;
                    const unsigned out_a =
                        modulate ? color_product((iter_a ? clamp_c8(ca) : base_a) * ta, mod_policy)
                                 : ta;
                    if (out_a <= alpha_thres)
                        goto next_idx4;
                }
                if (!early_z && !span_depth_test(local, local_mask, z_row_base, x, zmode, zwrite, z,
                                                 &pending_z, &depth))
                    goto next_idx4;
                unsigned r = (tex >> 16u) & 255u;
                unsigned g = (tex >> 8u) & 255u;
                unsigned b = tex & 255u;
                if (modulate) {
                    const unsigned lr = iter_d ? clamp_c8(cr) : base_r;
                    const unsigned lg = iter_d ? clamp_c8(cg) : base_g;
                    const unsigned lb = iter_d ? clamp_c8(cb) : base_b;
                    r = color_product(lr * r, mod_policy);
                    g = color_product(lg * g, mod_policy);
                    b = color_product(lb * b, mod_policy);
                }
                if (fog_en) {
                    const uint32_t rgb = (r << 16u) | (g << 8u) | b;
                    const unsigned fog = clamp_fixed_color((uint32_t)cf);
                    const uint32_t fogged = fog_q8 ? lerp_color(fog_color, rgb, fog)
                                                   : apply_fog(rgb, fog_color, fog);
                    r = (fogged >> 16u) & 255u;
                    g = (fogged >> 8u) & 255u;
                    b = fogged & 255u;
                }
                if (dither_en) {
                    const unsigned dith = dither_row[((unsigned)x + dither_xoff) & 3u];
                    const unsigned d5 = dith >> 1u, d6 = dith >> 2u;
                    r += d5;
                    g += d6;
                    b += d5;
                    if (r > 255u)
                        r = 255u;
                    if (g > 255u)
                        g = 255u;
                    if (b > 255u)
                        b = 255u;
                }
                const uint32_t packed = ((r >> 3u) << 11u) | ((g >> 2u) << 5u) | (b >> 3u);
                if (pending_z != UINT32_MAX) {
                    store_be16(local + pending_z, depth);
                    any_z_write = true;
                }
                store_be16(local + ((dst_row_base + (uint32_t)x * 2u) & local_mask), packed);
                any_hit = true;
                any_dst_write = true;
            }
        next_idx4:
            x += x_step;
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
        }
    } else if (!spec_en && dst_fmt == 4u && src_func == 0u && !alpha_test_en && !blend_en &&
               !z_scissor_en && !e->dst_bgr) {
        /* Specialized hot path 4: Untextured flat / Gouraud RGB565 with optional fog. */
        const unsigned base_r = (base_color >> 16u) & 255u;
        const unsigned base_g = (base_color >> 8u) & 255u;
        const unsigned base_b = base_color & 255u;
        for (unsigned k = 0u; k < a->count; ++k) {
            if (zmode || zwrite) {
                const uint32_t zaddr = (z_row_base + (uint32_t)x * 2u) & local_mask;
                const uint32_t new_z = (z >> 11u) & 65535u;
                uint32_t old_z = 0u;
                if (zmode) {
                    old_z = load_be16(local + zaddr);
                    if (!z_compare(zmode, new_z, old_z))
                        goto next_flat565;
                }
                if (zwrite && (!zmode || new_z != old_z)) {
                    store_be16(local + zaddr, new_z);
                    any_z_write = true;
                }
            }
            {
                unsigned r = iter_d ? clamp_c8(cr) : base_r;
                unsigned g = iter_d ? clamp_c8(cg) : base_g;
                unsigned b = iter_d ? clamp_c8(cb) : base_b;
                if (fog_en) {
                    const uint32_t rgb = (r << 16u) | (g << 8u) | b;
                    const unsigned fog = clamp_fixed_color((uint32_t)cf);
                    const uint32_t fogged = fog_q8 ? lerp_color(fog_color, rgb, fog)
                                                   : apply_fog(rgb, fog_color, fog);
                    r = (fogged >> 16u) & 255u;
                    g = (fogged >> 8u) & 255u;
                    b = fogged & 255u;
                }
                if (dither_en) {
                    const unsigned dith = dither_row[((unsigned)x + dither_xoff) & 3u];
                    const unsigned d5 = dith >> 1u, d6 = dith >> 2u;
                    r += d5;
                    g += d6;
                    b += d5;
                    if (r > 255u)
                        r = 255u;
                    if (g > 255u)
                        g = 255u;
                    if (b > 255u)
                        b = 255u;
                }
                const uint32_t packed = ((r >> 3u) << 11u) | ((g >> 2u) << 5u) | (b >> 3u);
                store_be16(local + ((dst_row_base + (uint32_t)x * 2u) & local_mask), packed);
                any_hit = true;
                any_dst_write = true;
            }
        next_flat565:
            x += x_step;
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
        }
    } else {
        /* General 3D span loop: all direct-color AND 4-bit indexed (8/9/10) src formats,
         * all dst formats, point/bilinear, clamp/wrap, SwapUV, BGR, ChromaKey, AlphaTest,
         * Blend, Specular, Fog, Z-scissor, and perspective/affine (with hoisted constant-Q). */
        const uint32_t src_base = s[0], src_stride = e->src_stride;
        const bool indexed4 = src_fmt >= 8u && src_fmt <= 10u;
        const unsigned src_bytes = indexed4 ? 0u : rdv_software_format_bytes(src_fmt);
        const bool src_filter = e->src_filter, src_nopad = e->src_nopad, src_bgr = e->src_bgr;
        const bool dst_bgr = e->dst_bgr, dst_nopad = e->dst_nopad, swap_uv = e->swap_uv;
        const bool u_clamp = e->u_clamp, v_clamp = e->v_clamp;
        const uint32_t umask = e->uv_mask[0], vmask = e->uv_mask[1];
        const uint32_t chroma_color = (s[1] & 0x4000u) ? 0x00801080u : 0u;
        const unsigned blend_src_f = (s[5] >> 4u) & 15u;
        const unsigned blend_dst_f = (s[5] >> 8u) & 15u;
        const bool read_dst = e->read_dst_base;
        const uint32_t constant_dst = e->need_dst_base ? s[22] : 0u;
        const bool early_z = !alpha_test_en;
        const bool fast_dst565 = dst_fmt == 4u && !dst_bgr;
        const bool fast_bilerp565 = !indexed4 && src_fmt == 4u && src_filter && !src_bgr && !chroma_en;
        const bool tex_in_bounds =
            indexed4 ? ((uint64_t)src_base + (uint64_t)vmask * src_stride + ((uint64_t)umask >> 1u) +
                            1u <= local_bytes)
                     : (src_bytes != 0u &&
                        (uint64_t)src_base + (uint64_t)vmask * src_stride +
                            ((uint64_t)umask + 1u) * src_bytes <= local_bytes);
        const uint32_t *pal4 = indexed4 ? span_palette(e) : NULL;

        for (unsigned k = 0u; k < a->count; ++k) {
            uint32_t pending_z = UINT32_MAX, depth = 0u;
            if (z_scissor_en && (z & 0xf8000000u))
                goto next_general;
            if (early_z && !span_depth_test(local, local_mask, z_row_base, x, zmode, zwrite, z,
                                            &pending_z, &depth))
                goto next_general;
            {
                uint32_t color = base_color;
                if (iter_d) {
                    color = (color & 0xff000000u) | (clamp_c8(cr) << 16u) | (clamp_c8(cg) << 8u) |
                            clamp_c8(cb);
                }
                if (iter_a)
                    color = (color & 0x00ffffffu) | (clamp_c8(ca) << 24u);
                if (src_func) {
                    int64_t tu = (int32_t)u, tv = (int32_t)v;
                    uint32_t tex;
                    if (persp_en &&
                        !span_project_uv(e, q, u, v, const_q, const_recip, const_shift, seed_table,
                                         refine_seed, keep_wide, zero_uses_uv, &tu, &tv))
                        return RDV_ERR_UNIMPLEMENTED;
                    const uint32_t uf = texture_axis_wide(swap_uv ? tv : tu, umask, u_clamp);
                    const uint32_t vf = texture_axis_wide(swap_uv ? tu : tv, vmask, v_clamp);
                    const uint32_t u0 = uf >> 8u, v0 = vf >> 8u;
                    const unsigned fu = uf & 255u, fv = vf & 255u;
                    if (indexed4) {
                        tex = sample_span_indexed(local, local_mask, local_bytes, wrap,
                                                  tex_in_bounds, pal4, src_base, src_stride, uf, vf,
                                                  umask, vmask, u_clamp, v_clamp, src_filter);
                    } else if (fast_bilerp565) {
                        const uint32_t u1 = texture_neighbor(u0, umask, u_clamp);
                        const uint32_t v1 = texture_neighbor(v0, vmask, v_clamp);
                        const uint32_t row0 = src_base + v0 * src_stride;
                        const uint32_t row1 = src_base + v1 * src_stride;
                        const uint32_t w00 = tex_in_bounds
                                                 ? load_be16(local + row0 + u0 * 2u)
                                                 : tex_load_be16_bounded(local, row0 + u0 * 2u,
                                                                         local_mask, local_bytes,
                                                                         wrap);
                        const uint32_t w10 = tex_in_bounds
                                                 ? load_be16(local + row0 + u1 * 2u)
                                                 : tex_load_be16_bounded(local, row0 + u1 * 2u,
                                                                         local_mask, local_bytes,
                                                                         wrap);
                        const uint32_t w01 = tex_in_bounds
                                                 ? load_be16(local + row1 + u0 * 2u)
                                                 : tex_load_be16_bounded(local, row1 + u0 * 2u,
                                                                         local_mask, local_bytes,
                                                                         wrap);
                        const uint32_t w11 = tex_in_bounds
                                                 ? load_be16(local + row1 + u1 * 2u)
                                                 : tex_load_be16_bounded(local, row1 + u1 * 2u,
                                                                         local_mask, local_bytes,
                                                                         wrap);
                        tex = span_bilinear565(w00, w10, w01, w11, fu, fv, src_nopad);
                    } else {
                        const uint32_t row0 = src_base + v0 * src_stride;
                        tex = direct_texel_fast_chroma(local, local_mask, local_bytes, wrap,
                                                       tex_in_bounds, row0, u0, src_fmt, src_bytes,
                                                       src_nopad, src_bgr, chroma_en, s,
                                                       chroma_color);
                        if (src_filter) {
                            const uint32_t u1 = texture_neighbor(u0, umask, u_clamp);
                            const uint32_t v1 = texture_neighbor(v0, vmask, v_clamp);
                            const uint32_t row1 = src_base + v1 * src_stride;
                            const uint32_t c10 = direct_texel_fast_chroma(
                                local, local_mask, local_bytes, wrap, tex_in_bounds, row0, u1,
                                src_fmt, src_bytes, src_nopad, src_bgr, chroma_en, s, chroma_color);
                            const uint32_t c01 = direct_texel_fast_chroma(
                                local, local_mask, local_bytes, wrap, tex_in_bounds, row1, u0,
                                src_fmt, src_bytes, src_nopad, src_bgr, chroma_en, s, chroma_color);
                            const uint32_t c11 = direct_texel_fast_chroma(
                                local, local_mask, local_bytes, wrap, tex_in_bounds, row1, u1,
                                src_fmt, src_bytes, src_nopad, src_bgr, chroma_en, s, chroma_color);
                            tex = span_bilinear(tex, c10, c01, c11, fu, fv);
                        }
                    }
                    if (src_func == 1u) {
                        color = tex;
                    } else if (src_func == 3u) {
                        color = modulate_argb_policy(color, tex, mod_q8);
                    } else {
                        const unsigned alpha = tex >> 24u;
                        const unsigned inv = 255u + (decal_policy == RVUX_ROUNDED_Q8) - alpha;
                        const unsigned or_ = (color >> 16u) & 255u, og = (color >> 8u) & 255u,
                                       ob = color & 255u;
                        const unsigned tr = (tex >> 16u) & 255u, tg = (tex >> 8u) & 255u,
                                       tb = tex & 255u;
                        color = (color & 0xff000000u) |
                                (color_product(or_ * inv + tr * alpha, decal_policy) << 16u) |
                                (color_product(og * inv + tg * alpha, decal_policy) << 8u) |
                                color_product(ob * inv + tb * alpha, decal_policy);
                    }
                }
                if (alpha_test_en && (color >> 24u) <= alpha_thres)
                    goto next_general;
                if (spec_en)
                    color = add_specular(color, iter_s ? span_specular(a, k) : s[30]);
                /* F reaches the pixel stage as a signed 32-bit word. */
                if (fog_en) {
                    const unsigned fog = clamp_fixed_color((uint32_t)cf);
                    color = fog_q8 ? (color & 0xff000000u) |
                                         (lerp_color(fog_color, color, fog) & 0x00ffffffu)
                                   : apply_fog(color, fog_color, fog);
                }
                if (!early_z && !span_depth_test(local, local_mask, z_row_base, x, zmode, zwrite, z,
                                                 &pending_z, &depth))
                    goto next_general;
                if (pending_z != UINT32_MAX) {
                    store_be16(local + pending_z, depth);
                    any_z_write = true;
                }
                any_hit = true;
                {
                    const uint32_t daddr = (dst_row_base + (uint32_t)x * bpp) & local_mask;
                    uint32_t old = 0u;
                    if (read_dst) {
                        old = bpp == 2u ? load_be16(local + daddr)
                                        : vram_read_unchecked(local, daddr, bpp);
                    }
                    if (blend_en) {
                        uint32_t dst_col = constant_dst;
                        if (read_dst) {
                            dst_col = fast_dst565 ? unpack565_texture(old, dst_nopad)
                                                  : unpack_ordered(old, dst_fmt, dst_nopad, dst_bgr);
                        }
                        color = blend_pixel_fast(color, dst_col, blend_src_f, blend_dst_f);
                    }
                    const unsigned dith =
                        dither_en ? dither_row[((unsigned)x + dither_xoff) & 3u] : 0u;
                    uint32_t packed;
                    if (fast_dst565) {
                        unsigned r = (color >> 16u) & 255u;
                        unsigned g = (color >> 8u) & 255u;
                        unsigned b = color & 255u;
                        if (dith) {
                            r += dith >> 1u;
                            g += dith >> 2u;
                            b += dith >> 1u;
                            if (r > 255u) r = 255u;
                            if (g > 255u) g = 255u;
                            if (b > 255u) b = 255u;
                        }
                        packed = ((r >> 3u) << 11u) | ((g >> 2u) << 5u) | (b >> 3u);
                    } else {
                        if (dith && alpha_dither && (dst_fmt == 5u || dst_fmt == 6u)) {
                            const unsigned bits = dst_fmt == 5u ? 4u : 1u;
                            color = (color & 0x00ffffffu) |
                                    (quantize(color >> 24u, bits, dith) << (32u - bits));
                        }
                        packed = pack_ordered(color, dst_fmt, dith, dst_bgr);
                    }
                    if (!read_dst || packed != old) {
                        if (bpp == 2u) {
                            store_be16(local + daddr, packed);
                        } else if (bpp == 4u) {
                            local[daddr] = (uint8_t)(packed >> 24u);
                            local[daddr + 1u] = (uint8_t)(packed >> 16u);
                            local[daddr + 2u] = (uint8_t)(packed >> 8u);
                            local[daddr + 3u] = (uint8_t)packed;
                        } else {
                            local[daddr] = (uint8_t)packed;
                        }
                        any_dst_write = true;
                    }
                }
            }
        next_general:
            x += x_step;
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
        }
        if (any_hit && read_dst)
            rdv_pixel_registers_note_destination_read(e->pixel_state);
    }
    goto span_finish;

span_advance:
    x += (int32_t)a->count * x_step;
    z += dz * a->count;
    q += dq * a->count;
    u += du * a->count;
    v += dv * a->count;
    if (iter_d) {
        cr += dcr * (int64_t)a->count;
        cg += dcg * (int64_t)a->count;
        cb += dcb * (int64_t)a->count;
    }
    if (iter_a)
        ca += dca * (int64_t)a->count;
    if (iter_f)
        cf += dcf * (int64_t)a->count;

span_finish:
    a->x = x;
    a->z = z;
    a->q = q;
    a->u = u;
    a->v = v;
    a->cr = cr;
    a->ca = ca;
    a->cg = cg;
    a->cb = cb;
    a->cf = cf;
span_notify:
    if (any_hit && !e->pixel_state->pick_hit)
        rdv_pixel_registers_set_pick_hit(e->pixel_state, true);
    if (m->write_observer || m->write_watch) {
        if (any_z_write)
            span_notify_wrapped(m, z_row_base, x_lo, x_hi, 2u, local_mask);
        if (any_dst_write)
            span_notify_wrapped(m, dst_row_base, x_lo, x_hi, bpp, local_mask);
    }
    return RDV_OK;
}
