/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-065, RDV-EVID-068, RDV-EVID-069, RDV-EVID-070, RDV-EVID-072:
 * V2200 §4.5, §5.14-5.15, §7. CRTC bitfields and pixel layouts are
 * documented; clock/field host scheduling is provisional (E1/F2).
 */
#include "native_scanout.h"
#include <string.h>

#if defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>
#endif

#define RDV_NATIVE_MAX_WIDTH 2048u
#define RDV_NATIVE_MAX_HEIGHT 2048u
#define RDV_NATIVE_DEFAULT_PCLK 25165000.0
#define RDV_NATIVE_REFERENCE_HZ 14318000.0

static uint32_t lane_mask(unsigned width) {
    return width == 4u ? UINT32_MAX : ((1u << (width * 8u)) - 1u);
}

static uint32_t replace_lanes(uint32_t previous, unsigned lane, unsigned width, uint32_t value) {
    const unsigned shift = lane * 8u;
    const uint32_t mask = lane_mask(width) << shift;
    return (previous & ~mask) | ((value << shift) & mask);
}

static unsigned format_bytes(uint32_t format) {
    switch (format & 15u) {
    case 1u:
    case 2u:
        return 1u;
    case 4u:
    case 5u:
    case 6u:
        return 2u;
    case 12u:
        return 4u;
    default:
        return 0u;
    }
}

static double decode_pclk(const rdv_native_crtc *c, bool *estimated) {
    const uint32_t pll = c->pclk;
    const unsigned m = pll & 0x1ffu;
    const unsigned p = (pll >> 9) & 15u;
    const unsigned n = (pll >> 13) & 63u;
    double hz;
    *estimated = false;
    if (c->pixel_clock_override_hz)
        return c->pixel_clock_override_hz;
    if (!p || (!(pll & (1u << 22)) && (!m || !n))) {
        /* Raw-zero register mirror lacks a valid physical reset image.
         * The specification explicitly gives the 25.165 MHz reset output. */
        *estimated = true;
        return RDV_NATIVE_DEFAULT_PCLK;
    }
    if (pll & (1u << 22)) {
        if (c->direct_pclk_hz <= 0.0) {
            /* Board strap's external DirectPClk isn't known. */
            *estimated = true;
            return RDV_NATIVE_DEFAULT_PCLK;
        }
        hz = c->direct_pclk_hz / (double)p;
    } else {
        hz = (RDV_NATIVE_REFERENCE_HZ / (double)n) * (double)m / (double)p;
    }
    /* §5.15: ExtraDiv2 is inserted only when VOut is enabled. */
    if ((pll & (1u << 19)) && (pll & (1u << 21)))
        hz *= 0.5;
    /* DoubleClock is named in the spec; its exact phase behavior needs
     * hardware or driver-trace validation. A 2x output is provisional. */
    if (pll & (1u << 26))
        hz *= 2.0;
    if (hz < 1.0e6 || hz > 350.0e6) {
        *estimated = true;
        return RDV_NATIVE_DEFAULT_PCLK;
    }
    return hz;
}

static void recalculate(rdv_native_crtc *c) {
    const uint32_t h = c->horz;
    const uint32_t v = c->vert;
    uint32_t htotal, vtotal, fifo, screen_bytes, rem, subtract;
    uint64_t pitch;
    const uint32_t width = ((h & 255u) + 1u) * 8u;
    const uint32_t height = (v & 0x7ffu) + 1u;
    const unsigned bpp = format_bytes(c->ctl);

    htotal = width + (((h >> 9) & 63u) + 1u) * 8u + (((h >> 16) & 31u) + 1u) * 8u +
             (((h >> 21) & 7u) + 1u) * 8u + ((c->ctl >> 20) & 7u);
    vtotal = height + (((v >> 11) & 63u) + 1u) + (((v >> 17) & 7u) + 1u) + (((v >> 20) & 63u) + 1u);
    fifo = (c->ctl & (1u << 23)) ? 256u : ((c->ctl & 16u) ? 128u : 64u);
    screen_bytes = width * (bpp ? bpp : 1u);
    rem = screen_bytes % fifo;
    subtract = rem + (((c->scanout_base_a & 7u) != 0u || rem != 0u) ? 0u : fifo);
    pitch = (uint64_t)(c->offset & 0xffffu) + screen_bytes;

    c->width = width;
    c->height = height;
    c->bytes_per_pixel = bpp ? bpp : 1u;
    c->pitch = pitch >= subtract ? (uint32_t)(pitch - subtract) : 0u;
    c->total_lines = vtotal + (((c->ctl & (1u << 19)) && c->even_frame) ? 1u : 0u);
    c->pixel_clock_hz = decode_pclk(c, &c->pll_estimated);
    c->pll_doubleclock_inferred = (c->pclk & (1u << 26)) != 0u;
    c->phase_pixels[0] = width;
    c->phase_pixels[1] = (((h >> 21) & 7u) + 1u) * 8u + ((c->ctl >> 20) & 7u);
    c->phase_pixels[2] = (((h >> 16) & 31u) + 1u) * 8u;
    c->phase_pixels[3] = (((h >> 9) & 63u) + 1u) * 8u;
    for (unsigned phase = 0; phase < 4u; ++phase)
        c->phase_us[phase] = 1.0e6 * (double)c->phase_pixels[phase] / c->pixel_clock_hz;
    c->line_us = 1.0e6 * (double)htotal / c->pixel_clock_hz;
    c->timing_valid = (bpp != 0u || (c->ctl & 15u) == 0u) && width >= 64u &&
                      width <= RDV_NATIVE_MAX_WIDTH && height >= 1u &&
                      height <= RDV_NATIVE_MAX_HEIGHT && vtotal > height && vtotal <= 4096u &&
                      (c->pixel_clock_override_hz ||
                       (c->line_us >= 1.0 && c->line_us <= 10000.0));
    /* The Win9x beta5 driver waits for vertical blank before writing stride.
     * Keep scan timing live and guard framebuffer reads separately. */
    c->framebuffer_valid = pitch >= subtract && c->pitch >= screen_bytes && c->pitch <= 65536u;
    if (c->line >= c->total_lines)
        c->line = 0u;
}

static void latch_scanout_base(rdv_native_crtc *c) {
    const bool alignment_changed = ((c->scanout_base_a ^ c->frame_a) & 7u) != 0u;
    c->scanout_base_a = c->frame_a;
    c->scanout_base_b = c->frame_b;
    c->frame_pending = false;
    if (alignment_changed)
        recalculate(c);
}

void rdv_native_crtc_init(rdv_native_crtc *c) {
    if (!c)
        return;
    memset(c, 0, sizeof(*c));
    c->even_frame = true;
    /* §5.14: sync polarity bits set on hardware reset; native video off. */
    c->ctl = (1u << 8) | (1u << 9);
    /* §5.15: VOutEn, VGAStdClk and ExtraDiv2 are asserted by reset.
     * M/N/P reset field values depend on hardware clock initialization. */
    c->pclk = (1u << 19) | (1u << 20) | (1u << 21);
    c->pixel_clock_hz = RDV_NATIVE_DEFAULT_PCLK;
    c->pll_estimated = true;
    rdv_native_cursor_init(&c->cursor);
}

void rdv_native_crtc_set_direct_clock(rdv_native_crtc *c, double hz) {
    if (!c)
        return;
    c->direct_pclk_hz = hz > 0.0 && hz <= 350.0e6 ? hz : 0.0;
    recalculate(c);
}

void rdv_native_crtc_override_pixel_clock(rdv_native_crtc *c, uint32_t hz) {
    if (!c || c->pixel_clock_override_hz == hz)
        return;
    c->pixel_clock_override_hz = hz;
    recalculate(c);
}

static uint32_t *register_address(rdv_native_crtc *c, unsigned reg) {
    switch (reg) {
    case 0x80u:
        return &c->test;
    case 0x84u:
        return &c->ctl;
    case 0x88u:
        return &c->horz_pending;
    case 0x8cu:
        return &c->vert;
    case 0x90u:
        return &c->frame_b_pending;
    case 0x94u:
        return &c->frame_a;
    case 0x98u:
        return &c->offset;
    case 0xacu:
        return &c->cursor.base;
    case 0xc0u:
        return &c->pclk;
    default:
        return NULL;
    }
}

bool rdv_native_crtc_write(rdv_native_crtc *c, unsigned off, unsigned width, uint32_t value) {
    uint32_t *target;
    unsigned reg;
    uint32_t previous;
    if (!c || (width != 1u && width != 2u && width != 4u) || (off & (width - 1u)) != 0u ||
        (off & 3u) + width > 4u)
        return false;
    reg = off & ~3u;
    target = register_address(c, reg);
    if (!target)
        return false;
    previous = *target;
    *target = replace_lanes(previous, off & 3u, width, value);
    if (reg == 0x84u) {
        const uint32_t read_only = (1u << 14) | (1u << 16) | (1u << 18);
        *target = (*target & ~read_only) | (previous & read_only);
        if ((*target & ((1u << 13) | (1u << 19))) && c->even_frame)
            *target |= (1u << 16);
    } else if (reg == 0xacu) {
        *target &= 0x00fffc00u; /* CursorBase[23:10], 1024-byte alignment. */
    }
    if (reg == 0x8cu) {
        c->horz = c->horz_pending;
        recalculate(c);
    } else if (reg == 0x94u) {
        /* §5.14 p46: FrameDisplayed clears on FrameBaseA write; FrameSwitched
         * clears on FrameBaseA write EXCEPT during vertical blank. */
        const bool in_vblank = c->timing_valid && c->line >= c->height;
        c->frame_b = c->frame_b_pending;
        c->ctl &= ~(1u << 14);
        if (!in_vblank)
            c->ctl &= ~(1u << 18);
        c->frame_pending = true;
        if (in_vblank || !rdv_native_crtc_active(c, 0u))
            latch_scanout_base(c);
    } else if (reg == 0x84u || reg == 0x98u || reg == 0xc0u) {
        if (reg == 0x84u && ((*target ^ previous) & ~0x000000e0u) == 0u)
            return true; /* DDC GPIO bit toggling does not alter CRTC timings. */
        if (reg == 0xc0u && (c->pclk & (1u << 23)) && !(previous & (1u << 23)))
            c->pll_settle_us = 200.0; /* documented software settle interval */
        recalculate(c);
        if (c->frame_pending && !rdv_native_crtc_active(c, 0u))
            latch_scanout_base(c);
    }
    return true;
}

static uint32_t register_value(const rdv_native_crtc *c, unsigned reg) {
    uint32_t hsection, vsection, left;
    if (reg == 0x84u)
        return c->ctl;
    if (reg == 0x88u)
        return c->horz;
    if (reg == 0x8cu)
        return c->vert;
    if (reg == 0x90u)
        return c->frame_b;
    if (reg == 0x94u)
        return c->frame_a;
    if (reg == 0x98u)
        return c->offset;
    if (reg == 0xacu)
        return c->cursor.base;
    if (reg == 0xc0u)
        return c->pclk;
    if (reg == 0x80u) {
        const bool blank = c->line >= c->height || c->hphase != 0u;
        const bool vblank = c->line >= c->height;
        return (c->test & ~((1u << 16) | (1u << 18))) | (blank ? (1u << 16) : 0u) |
               (vblank ? (1u << 18) : 0u);
    }
    if (reg != 0x9cu || !c->timing_valid)
        return 0u;
    hsection = c->hphase == 2u ? 3u : (c->hphase == 3u ? 2u : c->hphase);
    vsection = 0u;
    left = c->height > c->line ? (c->height - c->line) : 0u;
    if (c->line >= c->height) {
        const uint32_t front_end = c->height + (((c->vert >> 20) & 63u) + 1u);
        const uint32_t sync_end = front_end + (((c->vert >> 17) & 7u) + 1u);
        vsection = c->line < front_end ? 1u : c->line < sync_end ? 3u : 2u;
        left = c->total_lines > c->line ? c->total_lines - c->line : 0u;
    }
    return ((c->phase_pixels[c->hphase] / 8u) & 0xffu) | (hsection << 9) | ((left & 0x7ffu) << 11) |
           (vsection << 22);
}

bool rdv_native_crtc_read(const rdv_native_crtc *c, unsigned off, unsigned width, uint32_t *value) {
    unsigned reg;
    uint32_t raw;
    if (!c || !value || (width != 1u && width != 2u && width != 4u) || (off & (width - 1u)) != 0u ||
        (off & 3u) + width > 4u)
        return false;
    reg = off & ~3u;
    if (!register_address((rdv_native_crtc *)c, reg) && reg != 0x9cu)
        return false;
    raw = register_value(c, reg);
    *value = (raw >> ((off & 3u) * 8u)) & lane_mask(width);
    return true;
}

bool rdv_native_crtc_active(const rdv_native_crtc *c, uint8_t mode) {
    (void)mode;
    return c && (c->ctl & (1u << 12)) != 0u && format_bytes(c->ctl) != 0u && c->timing_valid;
}

void rdv_native_crtc_advance_phase(rdv_native_crtc *c) {
    if (!c || !c->timing_valid)
        return;
    if (c->pll_settle_us > 0.0) {
        c->pll_settle_us -= c->phase_us[c->hphase];
        if (c->pll_settle_us < 0.0)
            c->pll_settle_us = 0.0;
    }
    c->hphase = (c->hphase + 1u) & 3u;
    if (c->hphase == 0u)
        rdv_native_crtc_advance_line(c);
}

void rdv_native_crtc_advance_line(rdv_native_crtc *c) {
    if (!c || !c->timing_valid || c->total_lines == 0u)
        return;
    ++c->line;
    if (c->line == c->height) {
        /* §5.14: the display switches buffers during vertical blank.
         * Keep the selected base constant through all visible scanlines. */
        if (c->frame_pending)
            latch_scanout_base(c);
        c->ctl |= (1u << 18);
    }
    if (c->line >= c->total_lines) {
        c->line = 0u;
        ++c->completed_frames;
        c->ctl |= (1u << 14);
        if (c->ctl & ((1u << 13) | (1u << 19))) {
            c->even_frame = !c->even_frame;
            if (c->even_frame)
                c->ctl |= (1u << 16);
            else
                c->ctl &= ~(1u << 16);
        }
        c->total_lines = (c->vert & 0x7ffu) + 1u + (((c->vert >> 11) & 63u) + 1u) +
                         (((c->vert >> 17) & 7u) + 1u) + (((c->vert >> 20) & 63u) + 1u) +
                         (((c->ctl & (1u << 19)) && c->even_frame) ? 1u : 0u);
        rdv_native_cursor_begin_frame(&c->cursor);
    }
}

uint8_t rdv_native_crtc_vga_status(const rdv_native_crtc *c) {
    uint32_t front_end, sync_end;
    bool blank, vsync;
    if (!c || !c->timing_valid)
        return 0u;
    front_end = rdv_native_crtc_vsync_start(c);
    sync_end = front_end + (((c->vert >> 17) & 7u) + 1u);
    blank = c->line >= c->height || c->hphase != 0u;
    vsync = c->line >= front_end && c->line < sync_end;
    return (uint8_t)((blank ? 1u : 0u) | (vsync ? 8u : 0u));
}

uint32_t rdv_native_crtc_output_height(const rdv_native_crtc *c) {
    if (!c)
        return 0u;
    /* §5.14 p46: Interlace weaves two fields into 2x height; LineDouble repeats
     * each VRAM row twice across the already-programmed CRTCVert.Active lines. */
    return c->height * ((c->ctl & (1u << 19)) ? 2u : 1u);
}

uint32_t rdv_native_crtc_output_y(const rdv_native_crtc *c, uint32_t field_y) {
    if (!c)
        return 0u;
    if (c->ctl & (1u << 19))
        return field_y * 2u + (c->even_frame ? 0u : 1u);
    return field_y;
}

uint32_t rdv_native_crtc_active_frame_base(const rdv_native_crtc *c) {
    if (!c)
        return 0u;
    return ((c->ctl & ((1u << 13) | (1u << 19))) && !c->even_frame) ?
               c->scanout_base_b : c->scanout_base_a;
}

static uint8_t expand5(unsigned x) {
    return (uint8_t)((x << 3) | (x >> 2));
}
static uint8_t expand6(unsigned x) {
    return (uint8_t)((x << 2) | (x >> 4));
}
static uint8_t expand4(unsigned x) {
    return (uint8_t)(x * 17u);
}
static uint8_t expand3(unsigned x) {
    return (uint8_t)((x * 255u + 3u) / 7u);
}
static uint8_t expand2(unsigned x) {
    return (uint8_t)(x * 85u);
}

#if defined(__x86_64__) || defined(_M_X64)
static bool row_overlaps_output(const uint8_t *row, const uint32_t *rgb, uint32_t width,
                                unsigned source_bytes) {
    const uintptr_t src = (uintptr_t)row, dst = (uintptr_t)rgb;
    return dst >= src ? dst - src < (size_t)width * source_bytes
                      : src - dst < (size_t)width * sizeof(*rgb);
}

static uint32_t render565_sse2(const uint8_t *row, uint32_t *rgb, uint32_t width, bool bgr,
                               bool replicate) {
    /* Keep the scalar read/write order when the caller aliases scanout with VRAM. */
    if (row_overlaps_output(row, rgb, width, 2u))
        return 0u;

    const __m128i mask5 = _mm_set1_epi16(31);
    const __m128i mask6 = _mm_set1_epi16(63);
    uint32_t x = 0u;
    for (; width - x >= 8u; x += 8u) {
        const __m128i bytes = _mm_loadu_si128((const __m128i *)(row + 2u * x));
        const __m128i pixels = _mm_or_si128(_mm_srli_epi16(bytes, 8), _mm_slli_epi16(bytes, 8));
        const __m128i hi = _mm_srli_epi16(pixels, 11);
        const __m128i lo = _mm_and_si128(pixels, mask5);
        const __m128i red = bgr ? lo : hi;
        const __m128i blue = bgr ? hi : lo;
        const __m128i green = _mm_and_si128(_mm_srli_epi16(pixels, 5), mask6);
        __m128i r = _mm_slli_epi16(red, 3);
        __m128i gb = _mm_or_si128(_mm_slli_epi16(green, 10), _mm_slli_epi16(blue, 3));
        if (replicate) {
            r = _mm_or_si128(r, _mm_srli_epi16(red, 2));
            gb = _mm_or_si128(gb, _mm_or_si128(_mm_slli_epi16(_mm_srli_epi16(green, 4), 8),
                                               _mm_srli_epi16(blue, 2)));
        }
        _mm_storeu_si128((__m128i *)(rgb + x), _mm_unpacklo_epi16(gb, r));
        _mm_storeu_si128((__m128i *)(rgb + x + 4u), _mm_unpackhi_epi16(gb, r));
    }
    return x;
}

static inline uint32_t render_444_555_sse2(const uint8_t *row, uint32_t *rgb, uint32_t width, bool bgr,
                                           bool argb4444) {
    if (row_overlaps_output(row, rgb, width, 2u))
        return 0u;
    const __m128i mask = _mm_set1_epi16(argb4444 ? 15 : 31);
    uint32_t x = 0u;
    for (; width - x >= 8u; x += 8u) {
        const __m128i bytes = _mm_loadu_si128((const __m128i *)(row + 2u * x));
        const __m128i pixels = _mm_or_si128(_mm_srli_epi16(bytes, 8), _mm_slli_epi16(bytes, 8));
        const __m128i hi = _mm_and_si128(argb4444 ? _mm_srli_epi16(pixels, 8)
                                                  : _mm_srli_epi16(pixels, 10), mask);
        const __m128i lo = _mm_and_si128(pixels, mask);
        const __m128i red = bgr ? lo : hi;
        const __m128i blue = bgr ? hi : lo;
        const __m128i green = _mm_and_si128(argb4444 ? _mm_srli_epi16(pixels, 4)
                                                     : _mm_srli_epi16(pixels, 5), mask);
        const __m128i r = argb4444 ? _mm_or_si128(_mm_slli_epi16(red, 4), red)
                                    : _mm_or_si128(_mm_slli_epi16(red, 3), _mm_srli_epi16(red, 2));
        const __m128i g = argb4444 ? _mm_or_si128(_mm_slli_epi16(green, 4), green)
                                    : _mm_or_si128(_mm_slli_epi16(green, 3), _mm_srli_epi16(green, 2));
        const __m128i b = argb4444 ? _mm_or_si128(_mm_slli_epi16(blue, 4), blue)
                                    : _mm_or_si128(_mm_slli_epi16(blue, 3), _mm_srli_epi16(blue, 2));
        const __m128i gb = _mm_or_si128(_mm_slli_epi16(g, 8), b);
        _mm_storeu_si128((__m128i *)(rgb + x), _mm_unpacklo_epi16(gb, r));
        _mm_storeu_si128((__m128i *)(rgb + x + 4u), _mm_unpackhi_epi16(gb, r));
    }
    return x;
}

static uint32_t render8888_sse2(const uint8_t *row, uint32_t *rgb, uint32_t width, bool bgr) {
    if (row_overlaps_output(row, rgb, width, 4u))
        return 0u;
    const __m128i mask_red = _mm_set1_epi32(0x00ff0000);
    const __m128i mask_green = _mm_set1_epi32(0x0000ff00);
    uint32_t x = 0u;
    for (; width - x >= 4u; x += 4u) {
        /* Each input dword in VRAM is A, R, G, B in address order. */
        const __m128i pixels = _mm_loadu_si128((const __m128i *)(row + 4u * x));
        __m128i out = _mm_srli_epi32(pixels, 8);
        if (!bgr) {
            const __m128i red = _mm_and_si128(_mm_slli_epi32(pixels, 8), mask_red);
            const __m128i green = _mm_and_si128(out, mask_green);
            const __m128i blue = _mm_srli_epi32(pixels, 24);
            out = _mm_or_si128(_mm_or_si128(red, green), blue);
        }
        _mm_storeu_si128((__m128i *)(rgb + x), out);
    }
    return x;
}
#endif

/* RDV-EVID-214, RDV-EVID-215: the CRTC places each component in the low bits.
 * Bt485-family sparse addressing shifts it to the high palette address bits. */
static void prepare_ramp(rdv_native_dac_ramp *ramp, const uint32_t *palette, unsigned fmt,
                         bool bgr, bool contiguous, uint8_t mask) {
    const uint32_t key = fmt | ((uint32_t)bgr << 4u) | ((uint32_t)contiguous << 5u) |
                         ((uint32_t)mask << 8u);
    if (ramp->valid && ramp->key == key)
        return;
    const unsigned width = fmt == 12u ? 8u : fmt == 5u ? 4u : 5u;
    const unsigned gw = fmt == 4u ? 6u : width;
    const unsigned shift = contiguous ? 0u : 8u - width;
    const unsigned gshift = contiguous ? 0u : 8u - gw;
    const uint32_t high_mask = bgr ? 0x0000ffu : 0xff0000u;
    const uint32_t low_mask = bgr ? 0xff0000u : 0x0000ffu;
    for (unsigned i = 0; i < (1u << width); ++i) {
        const uint32_t value = palette[(i << shift) & mask];
        ramp->high[i] = value & high_mask;
        ramp->low[i] = value & low_mask;
    }
    for (unsigned i = 0; i < (1u << gw); ++i)
        ramp->green[i] = palette[(i << gshift) & mask] & 0x00ff00u;
    /* A driver often loads R=G=B=index. Sparse RGB565 then produces
     * left-aligned components, which the SSE2 path can assemble directly. */
    ramp->linear565 = fmt == 4u && !contiguous;
    if (ramp->linear565) {
        for (unsigned i = 0; i < 32u; ++i) {
            const uint32_t expected = i << 3u;
            if (ramp->high[i] != (bgr ? expected : expected << 16u) ||
                ramp->low[i] != (bgr ? expected << 16u : expected)) {
                ramp->linear565 = false;
                break;
            }
        }
        for (unsigned i = 0; ramp->linear565 && i < 64u; ++i)
            ramp->linear565 = ramp->green[i] == i << 10u;
    }
#if defined(__x86_64__) || defined(_M_X64)
    ramp->linear8888 = fmt == 12u;
    for (unsigned i = 0; ramp->linear8888 && i < 256u; ++i)
        ramp->linear8888 = ramp->high[i] == (bgr ? i : i << 16u) &&
                          ramp->green[i] == i << 8u &&
                          ramp->low[i] == (bgr ? i << 16u : i);
#endif
    ramp->key = key;
    ramp->valid = true;
}

static bool render_ramp(rdv_native_dac_ramp *ramp, const uint32_t *palette, unsigned fmt,
                        bool bgr, uint8_t command1, uint8_t command2, uint8_t mask,
                        const uint8_t *row, uint32_t *rgb, uint32_t width) {
    switch (fmt) {
    case 4u:
    case 5u:
    case 6u: {
        if ((command1 & 0x70u) != 0x20u)
            return false;
        prepare_ramp(ramp, palette, fmt, bgr, (command2 & 4u) != 0u, mask);
        if (fmt == 4u) {
            uint32_t first = 0u;
#if defined(__x86_64__) || defined(_M_X64)
            if (ramp->linear565)
                first = render565_sse2(row, rgb, width, bgr, false);
#endif
            for (uint32_t x = first; x < width; ++x) {
                const unsigned pixel = ((unsigned)row[2u * x] << 8u) | row[2u * x + 1u];
                rgb[x] = ramp->high[pixel >> 11u] |
                         ramp->green[(pixel >> 5u) & 63u] | ramp->low[pixel & 31u];
            }
            return true;
        }
        const unsigned green_shift = fmt == 5u ? 4u : 5u;
        const unsigned color_mask = (1u << green_shift) - 1u;
        for (uint32_t x = 0u; x < width; ++x) {
            const unsigned pixel = ((unsigned)row[2u * x] << 8u) | row[2u * x + 1u];
            rgb[x] = ramp->high[(pixel >> (2u * green_shift)) & color_mask] |
                     ramp->green[(pixel >> green_shift) & color_mask] |
                     ramp->low[pixel & color_mask];
        }
        return true;
    }
    case 12u: {
        if ((command1 & 0x70u) != 0u)
            return false;
        prepare_ramp(ramp, palette, fmt, bgr, true, mask);
        uint32_t first = 0u;
#if defined(__x86_64__) || defined(_M_X64)
        if (ramp->linear8888)
            first = render8888_sse2(row, rgb, width, bgr);
#endif
        for (uint32_t x = first; x < width; ++x) {
            const uint8_t *p = row + 4u * x;
            rgb[x] = ramp->high[p[1]] | ramp->green[p[2]] | ramp->low[p[3]];
        }
        return true;
    }
    default:
        return false;
    }
}

const uint8_t *rdv_native_crtc_source_row(const rdv_native_crtc *c, const uint8_t *vram,
                                          size_t vram_bytes, uint32_t y) {
    if (!c || !vram || !c->timing_valid || !c->framebuffer_valid || y >= c->height ||
        !c->bytes_per_pixel || !format_bytes(c->ctl))
        return NULL;
    const uint32_t vram_y =
        (!(c->ctl & (1u << 19)) && (c->ctl & (1u << 17))) ? (y >> 1u) : y;
    const uint64_t start =
        (uint64_t)rdv_native_crtc_active_frame_base(c) + (uint64_t)c->pitch * vram_y;
    if (start > vram_bytes || (size_t)c->width * c->bytes_per_pixel > vram_bytes - (size_t)start)
        return NULL;
    return vram + (size_t)start;
}

bool rdv_native_crtc_render_row(const rdv_native_crtc *c, rdv_native_dac_ramp *ramp,
                                 const uint32_t *palette, uint8_t dac_mask, const uint8_t *row,
                                 uint32_t *rgb) {
    uint8_t r, g, b;
    const unsigned fmt = c->ctl & 15u;
    if (fmt == 2u && !palette)
        return false;
    const bool bgr = (c->ctl & (1u << 15)) != 0u;
    const uint32_t width = c->width;
    if (ramp && (c->cursor.command0 & 1u)) {
        memset(rgb, 0, width * sizeof(*rgb));
        return true;
    }
    if (ramp && palette && !(c->cursor.command1 & 0x10u) &&
        render_ramp(ramp, palette, fmt, bgr, c->cursor.command1, c->cursor.command2,
                    dac_mask, row, rgb, width))
        return true;
    switch (fmt) {
    case 1u: /* 332 RGB */
        for (uint32_t x = 0; x < width; ++x) {
            const unsigned pixel = row[x];
            r = expand3((pixel >> 5) & 7u);
            g = expand3((pixel >> 2) & 7u);
            b = expand2(pixel & 3u);
            rgb[x] = bgr ? (((uint32_t)b << 16) | ((uint32_t)g << 8) | r)
                         : (((uint32_t)r << 16) | ((uint32_t)g << 8) | b);
        }
        return true;
    case 2u: /* 8-bit intensity/indexed mode via shared DAC */
        if (dac_mask == UINT8_MAX) {
            for (uint32_t x = 0; x < width; ++x)
                rgb[x] = palette[row[x]] & 0x00ffffffu;
        } else {
            for (uint32_t x = 0; x < width; ++x)
                rgb[x] = palette[row[x] & dac_mask] & 0x00ffffffu;
        }
        return true;
    case 4u: { /* 565 */
        uint32_t first = 0u;
#if defined(__x86_64__) || defined(_M_X64)
        if (c->bytes_per_pixel == 2u)
            first = render565_sse2(row, rgb, width, bgr, true);
#endif
        if (!bgr) {
            for (uint32_t x = first; x < width; ++x) {
                const unsigned pixel = ((unsigned)row[2u * x] << 8u) | row[2u * x + 1u];
                r = expand5((pixel >> 11) & 31u);
                g = expand6((pixel >> 5) & 63u);
                b = expand5(pixel & 31u);
                rgb[x] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
            }
        } else {
            for (uint32_t x = first; x < width; ++x) {
                const unsigned pixel = ((unsigned)row[2u * x] << 8u) | row[2u * x + 1u];
                r = expand5((pixel >> 11) & 31u);
                g = expand6((pixel >> 5) & 63u);
                b = expand5(pixel & 31u);
                rgb[x] = ((uint32_t)b << 16) | ((uint32_t)g << 8) | r;
            }
        }
        return true;
    }
    case 5u: { /* 4444 ARGB, discard alpha for scanout */
        uint32_t first = 0u;
#if defined(__x86_64__) || defined(_M_X64)
        first = render_444_555_sse2(row, rgb, width, bgr, true);
#endif
        for (uint32_t x = first; x < width; ++x) {
            const unsigned pixel = ((unsigned)row[2u * x] << 8u) | row[2u * x + 1u];
            r = expand4((pixel >> 8) & 15u);
            g = expand4((pixel >> 4) & 15u);
            b = expand4(pixel & 15u);
            rgb[x] = bgr ? (((uint32_t)b << 16) | ((uint32_t)g << 8) | r)
                         : (((uint32_t)r << 16) | ((uint32_t)g << 8) | b);
        }
        return true;
    }
    case 6u: { /* 1555 ARGB */
        uint32_t first = 0u;
#if defined(__x86_64__) || defined(_M_X64)
        first = render_444_555_sse2(row, rgb, width, bgr, false);
#endif
        for (uint32_t x = first; x < width; ++x) {
            const unsigned pixel = ((unsigned)row[2u * x] << 8u) | row[2u * x + 1u];
            r = expand5((pixel >> 10) & 31u);
            g = expand5((pixel >> 5) & 31u);
            b = expand5(pixel & 31u);
            rgb[x] = bgr ? (((uint32_t)b << 16) | ((uint32_t)g << 8) | r)
                         : (((uint32_t)r << 16) | ((uint32_t)g << 8) | b);
        }
        return true;
    }
    case 12u: { /* 8888 ARGB */
        uint32_t first = 0u;
#if defined(__x86_64__) || defined(_M_X64)
        first = render8888_sse2(row, rgb, width, bgr);
#endif
        if (!bgr) {
            for (uint32_t x = first; x < width; ++x) {
                const uint8_t *p = row + 4u * x;
                rgb[x] = ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
            }
        } else {
            for (uint32_t x = first; x < width; ++x) {
                const uint8_t *p = row + 4u * x;
                rgb[x] = ((uint32_t)p[3] << 16) | ((uint32_t)p[2] << 8) | p[1];
            }
        }
        return true;
    }
    default:
        return false;
    }
}

void rdv_native_double_pixels(uint32_t *rgb, uint32_t width) {
    uint32_t x = width;
#if defined(__x86_64__) || defined(_M_X64)
    /* Load each group before expanding it in place from right to left. */
    for (; x >= 4u;) {
        x -= 4u;
        const __m128i pixels = _mm_loadu_si128((const __m128i *)(rgb + x));
        _mm_storeu_si128((__m128i *)(rgb + 2u * x), _mm_unpacklo_epi32(pixels, pixels));
        _mm_storeu_si128((__m128i *)(rgb + 2u * x + 4u), _mm_unpackhi_epi32(pixels, pixels));
    }
#endif
    while (x != 0u) {
        --x;
        const uint32_t pixel = rgb[x];
        rgb[2u * x] = pixel;
        rgb[2u * x + 1u] = pixel;
    }
}

bool rdv_native_crtc_render_dac(const rdv_native_crtc *c, rdv_native_dac_ramp *ramp,
                                const uint8_t *vram, size_t vram_bytes, const uint32_t *palette,
                                uint8_t dac_mask, uint32_t y, uint32_t *rgb, size_t capacity) {
    const uint8_t *row = rdv_native_crtc_source_row(c, vram, vram_bytes, y);
    return row && rgb && capacity >= c->width &&
           rdv_native_crtc_render_row(c, ramp, palette, dac_mask, row, rgb);
}

#ifdef RDV2X_THREADED_PIXELS
bool rdv_native_crtc_scanout_costly(const rdv_native_crtc *c, rdv_native_dac_ramp *ramp,
                                    const uint32_t *palette, uint8_t dac_mask) {
    if (c->cursor.command0 & 1u)
        return false;
    const unsigned fmt = c->ctl & 15u;
#if defined(__x86_64__) || defined(_M_X64)
    if (fmt == 12u) {
        if (c->cursor.command1 & 0x70u)
            return false;
        prepare_ramp(ramp, palette, 12u, (c->ctl & (1u << 15u)) != 0u, true, dac_mask);
        return !ramp->linear8888;
    }
    if (fmt == 5u || fmt == 6u)
        return (c->cursor.command1 & 0x70u) == 0x20u;
#endif
    if (fmt != 4u)
        return true;
    /* Leave the already vectorized identity RGB565 conversion on the owner.
     * A programmed non-linear ramp needs three table lookups per pixel. */
    if ((c->cursor.command1 & 0x70u) != 0x20u)
        return false;
    prepare_ramp(ramp, palette, 4u, (c->ctl & (1u << 15u)) != 0u,
                 (c->cursor.command2 & 4u) != 0u, dac_mask);
    return !ramp->linear565;
}
#endif

bool rdv_native_crtc_render(const rdv_native_crtc *c, const uint8_t *vram, size_t vram_bytes,
                            const uint32_t *palette, uint8_t dac_mask, uint32_t y, uint32_t *rgb,
                            size_t capacity) {
    return rdv_native_crtc_render_dac(c, NULL, vram, vram_bytes, palette, dac_mask, y, rgb, capacity);
}

bool rdv_native_crtc_render8(const rdv_native_crtc *c, const uint8_t *vram, size_t vram_bytes,
                             const uint32_t *palette, uint8_t dac_mask, uint32_t y, uint32_t *rgb,
                             size_t capacity) {
    return c && (c->ctl & 15u) == 2u &&
           rdv_native_crtc_render(c, vram, vram_bytes, palette, dac_mask, y, rgb, capacity);
}
