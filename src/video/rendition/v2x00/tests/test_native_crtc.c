/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-065, RDV-EVID-066, RDV-EVID-067: Stage 2D native CRTC test.
 */
#include "rdv2x/native_crtc.h"
#include "../src/display/native_scanout.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t test_horz(void) {
    return 79u | (5u << 9) | (11u << 16) | (1u << 21);
}

static uint32_t test_vert(void) {
    return 479u | (32u << 11) | (1u << 17) | (9u << 20);
}

static void test_register_latches(void) {
    rdv_native_crtc c;
    uint32_t got = 0u;
    rdv_native_crtc_init(&c);
    assert(!rdv_native_crtc_read(&c, 0x70, 1, &got));
    assert(rdv_native_crtc_write(&c, 0x88, 4, test_horz()));
    assert(rdv_native_crtc_read(&c, 0x88, 4, &got) && got == 0u);
    assert(rdv_native_crtc_write(&c, 0x90, 4, 0x5000u));
    assert(rdv_native_crtc_read(&c, 0x90, 4, &got) && got == 0u);
    assert(rdv_native_crtc_write(&c, 0x98, 4, 64u));
    assert(rdv_native_crtc_write(&c, 0x8c, 4, test_vert()));
    assert(rdv_native_crtc_read(&c, 0x88, 4, &got) && got == test_horz());
    assert(c.timing_valid); /* Valid 640x480 with 640-byte pitch. */
    assert(c.width == 640u && c.height == 480u && c.pitch == 640u);
    assert(c.total_lines == 525u);
    assert(rdv_native_crtc_write(&c, 0x94, 4, 0x1000u));
    assert(rdv_native_crtc_read(&c, 0x90, 4, &got) && got == 0x5000u);
    assert(rdv_native_crtc_read(&c, 0x94, 4, &got) && got == 0x1000u);
    assert(rdv_native_crtc_write(&c, 0x84, 1, 0x02u));
    assert(rdv_native_crtc_write(&c, 0x85, 1, 0x1cu));
    assert(c.ctl == 0x1c02u);
    assert(rdv_native_crtc_active(&c, 1u));
    assert(rdv_native_crtc_active(&c, 2u)); /* VGA+VideoEnable native mux. */
    assert(rdv_native_crtc_read(&c, 0x85, 1, &got) && got == 0x1cu);
    assert(c.line_us > 10.0 && c.line_us < 100.0);
}

static void test_vram_palette_and_bounds(void) {
    rdv_native_crtc c;
    uint32_t pal[256] = {0u};
    uint32_t rgb[640] = {0u};
    uint8_t *vram = calloc(1u, 1024u * 1024u);
    assert(vram != NULL);
    rdv_native_crtc_init(&c);
    assert(rdv_native_crtc_write(&c, 0x88, 4, test_horz()));
    assert(rdv_native_crtc_write(&c, 0x98, 4, 64u));
    assert(rdv_native_crtc_write(&c, 0x8c, 4, test_vert()));
    assert(rdv_native_crtc_write(&c, 0x94, 4, 0x4000u));
    assert(rdv_native_crtc_write(&c, 0x84, 4, 0x1c02u));
    pal[0] = 0x00abcdefu;
    pal[1] = 0x00010203u;
    pal[2] = 0x00aabbccu;
    vram[0x4000u] = 1u;
    vram[0x4001u] = 2u;
    vram[0x4000u + 640u] = 2u;
    assert(rdv_native_crtc_render8(&c, vram, 1024u * 1024u, pal, 255, 0u, rgb, 640u));
    assert(rgb[0] == pal[1] && rgb[1] == pal[2] && rgb[2] == pal[0]);
    assert(rdv_native_crtc_render8(&c, vram, 1024u * 1024u, pal, 255, 1u, rgb, 640u));
    assert(rgb[0] == pal[2] && rgb[1] == pal[0]);
    assert(!rdv_native_crtc_render8(&c, vram, 1024u * 1024u, pal, 255, 480u, rgb, 640u));
    assert(!rdv_native_crtc_render8(&c, vram, 1024u * 1024u, pal, 255, 0u, rgb, 639u));
    assert(!rdv_native_crtc_render8(&c, vram, 0x4000u + 639u, pal, 255, 0u, rgb, 640u));
    assert(rdv_native_crtc_write(&c, 0x84, 4, 0x1c04u));
    assert(!rdv_native_crtc_render8(&c, vram, 1024u * 1024u, pal, 255, 0u, rgb, 640u));
    free(vram);
}

static void test_retrace_and_framebits(void) {
    rdv_native_crtc c;
    uint32_t v;
    rdv_native_crtc_init(&c);
    assert(rdv_native_crtc_write(&c, 0x88, 4, test_horz()));
    assert(rdv_native_crtc_write(&c, 0x98, 4, 64u));
    assert(rdv_native_crtc_write(&c, 0x8c, 4, test_vert()));
    assert(rdv_native_crtc_write(&c, 0x94, 4, 0x1000u));
    assert(rdv_native_crtc_write(&c, 0x84, 4, 0x1c02u));
    for (unsigned y = 0; y < 480u; ++y) {
        assert(rdv_native_crtc_vga_status(&c) == 0u);
        if (y == 240u) {
            /* A page flip changes register readback immediately. Every line of
             * this frame must still be fetched from the old buffer. */
            assert(rdv_native_crtc_write(&c, 0x94, 4, 0x3000u));
            assert(rdv_native_crtc_read(&c, 0x94, 4, &v) && v == 0x3000u);
        }
        assert(rdv_native_crtc_active_frame_base(&c) == 0x1000u);
        rdv_native_crtc_advance_line(&c);
    }
    assert((rdv_native_crtc_vga_status(&c) & 1u) != 0u);
    assert(rdv_native_crtc_active_frame_base(&c) == 0x3000u);
    assert(rdv_native_crtc_read(&c, 0x80, 4, &v) && (v & (1u << 18)) != 0u);
    assert(rdv_native_crtc_write(&c, 0x94, 4, 0x4000u));
    assert(rdv_native_crtc_active_frame_base(&c) == 0x4000u);
    assert(rdv_native_crtc_read(&c, 0x80, 4, &v) && (v & (1u << 18)) != 0u);
    for (unsigned y = 480u; y < 490u; ++y)
        rdv_native_crtc_advance_line(&c);
    assert((rdv_native_crtc_vga_status(&c) & 8u) != 0u);
    for (unsigned y = 490u; y < 525u; ++y)
        rdv_native_crtc_advance_line(&c);
    assert(c.line == 0u && c.completed_frames == 1u);
    assert((rdv_native_crtc_vga_status(&c) & 9u) == 0u);
    assert(rdv_native_crtc_read(&c, 0x84, 4, &v) && (v & (1u << 14)) != 0u);
    assert(rdv_native_crtc_write(&c, 0x94, 4, 0x2000u));
    assert(rdv_native_crtc_read(&c, 0x84, 4, &v) && (v & (1u << 14)) == 0u);
}

static void test_invalid_layout_and_pll(void) {
    rdv_native_crtc c;
    rdv_native_crtc_init(&c);
    assert(rdv_native_crtc_write(&c, 0x88, 4, test_horz()));
    assert(rdv_native_crtc_write(&c, 0x8c, 4, test_vert()));
    assert(c.timing_valid && !c.framebuffer_valid);
    assert(rdv_native_crtc_write(&c, 0x98, 4, 64u));
    assert(c.timing_valid && c.framebuffer_valid);
    assert(rdv_native_crtc_write(&c, 0xc0, 4, 100u | (2u << 9) | (10u << 13)));
    assert(c.pixel_clock_hz > 70.0e6 && c.pixel_clock_hz < 72.0e6);
    rdv_native_crtc_override_pixel_clock(&c, 100000u);
    assert(c.timing_valid && c.pixel_clock_hz == 100000.0 && c.line_us > 1000.0);
    rdv_native_crtc_override_pixel_clock(&c, 2000000000u);
    assert(c.timing_valid && c.pixel_clock_hz == 2000000000.0 && c.line_us < 1.0);
    assert(rdv_native_crtc_write(&c, 0xc0, 4, 80u | (2u << 9) | (10u << 13)));
    assert(c.pixel_clock_hz == 2000000000.0);
    rdv_native_crtc_override_pixel_clock(&c, 0u);
    assert(c.timing_valid && c.pixel_clock_hz > 57.0e6 && c.pixel_clock_hz < 58.0e6);
    assert(rdv_native_crtc_write(&c, 0x98, 4, 0u));
    assert(c.timing_valid && !c.framebuffer_valid);
    assert(!rdv_native_crtc_write(&c, 0x86, 4, 1u));
}

static void test_retrace_before_stride(void) {
    rdv_native_crtc c;
    uint32_t status;
    uint8_t vram[3200] = {0};
    uint32_t rgb[800];
    rdv_native_crtc_init(&c);
    assert(rdv_native_crtc_write(&c, 0xc0, 4, 0x2a0eu));
    assert(rdv_native_crtc_write(&c, 0x88, 4, 0x8f1463u));
    assert(rdv_native_crtc_write(&c, 0x8c, 4, 0x6b257u));
    assert(rdv_native_crtc_write(&c, 0x84, 4, 0x5f9cu));
    assert(rdv_native_crtc_active(&c, 9u));
    assert(!rdv_native_crtc_render(&c, vram, sizeof(vram), NULL, 255, 0, rgb, 800));
    assert(rdv_native_crtc_read(&c, 0x9c, 4, &status) && !(status & 0xc00000u));
    for (unsigned line = 0; line < 600; ++line)
        rdv_native_crtc_advance_line(&c);
    assert(rdv_native_crtc_read(&c, 0x9c, 4, &status) && (status & 0xc00000u));
    assert(rdv_native_crtc_write(&c, 0x98, 4, 128u));
    assert(c.line == 600u && c.pitch == 3200u);
    assert(rdv_native_crtc_render(&c, vram, sizeof(vram), NULL, 255, 0, rgb, 800));
}

static void test_horizontal_phase_and_status(void) {
    rdv_native_crtc c;
    uint32_t status = 0u;
    rdv_native_crtc_init(&c);
    assert(rdv_native_crtc_write(&c, 0x88, 4, test_horz()));
    assert(rdv_native_crtc_write(&c, 0x98, 4, 64u));
    assert(rdv_native_crtc_write(&c, 0x8c, 4, test_vert()));
    assert(rdv_native_crtc_write(&c, 0x84, 4, 0x1c02u));
    assert(c.phase_pixels[0] == 640u && c.phase_pixels[1] == 16u);
    assert(c.phase_pixels[2] == 96u && c.phase_pixels[3] == 48u);
    assert(rdv_native_crtc_read(&c, 0x9c, 4, &status));
    assert(((status >> 9u) & 3u) == 0u);
    assert((rdv_native_crtc_vga_status(&c) & 1u) == 0u);
    rdv_native_crtc_advance_phase(&c);
    assert(rdv_native_crtc_read(&c, 0x9c, 4, &status));
    assert(((status >> 9u) & 3u) == 1u);
    assert((rdv_native_crtc_vga_status(&c) & 1u) != 0u);
    rdv_native_crtc_advance_phase(&c);
    assert(rdv_native_crtc_read(&c, 0x9c, 4, &status));
    assert(((status >> 9u) & 3u) == 3u);
    rdv_native_crtc_advance_phase(&c);
    assert(rdv_native_crtc_read(&c, 0x9c, 4, &status));
    assert(((status >> 9u) & 3u) == 2u);
    rdv_native_crtc_advance_phase(&c);
    assert(c.hphase == 0u && c.line == 1u);
    assert((rdv_native_crtc_vga_status(&c) & 1u) == 0u);
}

static void test_vsync_edges(void) {
    static const uint32_t modes[] = {0u, 1u << 13u, 1u << 17u, 1u << 19u};
    static const unsigned front_porches[] = {0u, 9u, 63u};
    for (unsigned mode = 0u; mode < sizeof(modes) / sizeof(modes[0]); ++mode) {
        for (unsigned i = 0u; i < sizeof(front_porches) / sizeof(front_porches[0]); ++i) {
            rdv_native_crtc c;
            rdv_native_crtc_init(&c);
            assert(rdv_native_crtc_write(&c, 0x88, 4, test_horz()));
            assert(rdv_native_crtc_write(&c, 0x8c, 4, 479u | (32u << 11u) |
                                         ((i ? 7u : 0u) << 17u) | (front_porches[i] << 20u)));
            assert(rdv_native_crtc_write(&c, 0x84, 4, 0x1c02u | modes[mode]));
            assert(c.timing_valid && c.total_lines != 0u);
            assert(rdv_native_crtc_vsync_start(&c) == 481u + front_porches[i]);
            unsigned edges = 0u;
            while (c.completed_frames < 2u) {
                const bool before = (rdv_native_crtc_vga_status(&c) & 8u) != 0u;
                const uint32_t previous_line = c.line;
                rdv_native_crtc_advance_line(&c);
                const bool rising = c.line != previous_line && c.line == rdv_native_crtc_vsync_start(&c);
                assert(rising == (!before && (rdv_native_crtc_vga_status(&c) & 8u) != 0u));
                edges += rising;
            }
            assert(edges == 2u);
        }
    }
}

static void test_user_observed_mode_sequence(void) {
    static const uint8_t modes[] = {2u, 1u, 2u, 0u, 1u};
    rdv_native_crtc c;
    rdv_native_crtc_init(&c);
    assert(rdv_native_crtc_write(&c, 0x88, 4, test_horz()));
    assert(rdv_native_crtc_write(&c, 0x98, 4, 64u));
    assert(rdv_native_crtc_write(&c, 0x8c, 4, test_vert()));
    assert(rdv_native_crtc_write(&c, 0x94, 4, 0x2000u));
    for (unsigned i = 0; i < sizeof(modes); ++i)
        assert(!rdv_native_crtc_active(&c, modes[i]));
    assert(rdv_native_crtc_write(&c, 0x84, 4, 0x00001c02u));
    assert(rdv_native_crtc_active(&c, modes[4]));
    assert(c.width == 640u && c.height == 480u);
    assert(c.pitch == 640u);
}

static void test_rgb565_scanline_conversion(void) {
    enum { WIDTH = 257, ROWS = 256 };
    static uint8_t vram[1u + WIDTH * ROWS * 2u];
    uint32_t rgb[WIDTH + 1u];
    rdv_native_crtc c = {
        .ctl = 4u, .timing_valid = true, .framebuffer_valid = true, .bytes_per_pixel = 2u,
        .width = WIDTH, .height = ROWS, .pitch = WIDTH * 2u, .scanout_base_a = 1u
    };

    for (unsigned i = 0; i < WIDTH * ROWS; ++i) {
        vram[1u + i * 2u] = (uint8_t)(i >> 8);
        vram[2u + i * 2u] = (uint8_t)i;
    }
    for (unsigned bgr = 0; bgr < 2u; ++bgr) {
        if (bgr)
            c.ctl |= 1u << 15u;
        for (unsigned y = 0; y < ROWS; ++y) {
            rgb[WIDTH] = UINT32_MAX;
            assert(rdv_native_crtc_render(&c, vram, sizeof(vram), NULL, 255u, y, rgb, WIDTH));
            assert(rgb[WIDTH] == UINT32_MAX);
            for (unsigned x = 0; x < WIDTH; ++x) {
                const unsigned v = y * WIDTH + x;
                const unsigned r5 = (v >> 11u) & 31u, g6 = (v >> 5u) & 63u, b5 = v & 31u;
                const unsigned red = r5 * 8u + r5 / 4u;
                const unsigned green = g6 * 4u + g6 / 16u;
                const unsigned blue = b5 * 8u + b5 / 4u;
                const uint32_t expected =
                    ((bgr ? blue : red) << 16u) | (green << 8u) | (bgr ? red : blue);
                assert(rgb[x] == expected);
            }
        }
    }

    uint32_t palette[256];
    for (unsigned i = 0; i < 256u; ++i)
        palette[i] = (i * 0x0054a137u) & 0x00ffffffu;
    c.cursor.command1 = 0x20u;
    for (unsigned bgr = 0u; bgr < 2u; ++bgr) {
        c.ctl = 4u | (bgr << 15u);
        for (unsigned contiguous = 0u; contiguous < 2u; ++contiguous) {
            const uint8_t mask = contiguous ? 0xbdu : 0xffu;
            const unsigned rb_shift = contiguous ? 0u : 3u;
            const unsigned green_shift = contiguous ? 0u : 2u;
            const uint32_t high_mask = bgr ? 0x0000ffu : 0xff0000u;
            const uint32_t low_mask = bgr ? 0xff0000u : 0x0000ffu;
            c.cursor.command2 = (uint8_t)(contiguous << 2u);
            rdv_native_dac_ramp ramp = {0};
            for (unsigned y = 0u; y < ROWS; ++y) {
                rgb[WIDTH] = UINT32_MAX;
                assert(rdv_native_crtc_render_dac(&c, &ramp, vram, sizeof(vram),
                                                  palette, mask, y, rgb, WIDTH));
                assert(rgb[WIDTH] == UINT32_MAX);
                for (unsigned x = 0u; x < WIDTH; ++x) {
                    const uint16_t pixel = (uint16_t)(y * WIDTH + x);
                    const uint32_t high = palette[((pixel >> 11u) << rb_shift) & mask] & high_mask;
                    const uint32_t green = palette[(((pixel >> 5u) & 63u) << green_shift) & mask] & 0xff00u;
                    const uint32_t low = palette[((pixel & 31u) << rb_shift) & mask] & low_mask;
                    assert(rgb[x] == (high | green | low));
                }
            }
        }
    }

    /* An aliased destination observes writes made to later source pixels. */
    uint32_t aliased[8] = {0};
    uint8_t *bytes = (uint8_t *)aliased;
    bytes[0] = 0xf8u;
    c.ctl = 4u;
    c.width = 8u;
    c.scanout_base_a = 0u;
    assert(rdv_native_crtc_render(&c, bytes, sizeof(aliased), NULL, 255u, 0u, aliased, 8u));
    assert(aliased[0] == 0x00ff0000u);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    assert(aliased[1] == 0x00ffe300u); /* prior red output is read as RGB565 0xff00 */
#endif
}

static void test_argb_scanline_conversion(void) {
    enum { WIDTH = 257, ROWS = 256 };
    static uint8_t vram[1u + WIDTH * ROWS * 4u];
    uint32_t rgb[WIDTH + 1u], palette[256];
    static const unsigned formats[] = {5u, 6u, 12u};

    for (unsigned i = 0; i < 256u; ++i)
        palette[i] = i * 0x010101u;
    for (unsigned f = 0; f < sizeof(formats) / sizeof(formats[0]); ++f) {
        const unsigned fmt = formats[f];
        const unsigned bpp = fmt == 12u ? 4u : 2u;
        rdv_native_crtc c = {
            .timing_valid = true, .framebuffer_valid = true, .bytes_per_pixel = bpp,
            .width = WIDTH, .height = ROWS, .pitch = WIDTH * bpp, .scanout_base_a = 1u,
        };
        for (unsigned i = 0; i < WIDTH * ROWS; ++i) {
            uint8_t *pixel = vram + 1u + i * bpp;
            pixel[0] = (uint8_t)(i >> 8u);
            pixel[1] = (uint8_t)i;
            if (bpp == 4u) {
                pixel[2] = (uint8_t)(i * 11u + 17u);
                pixel[3] = (uint8_t)(i * 47u + 9u);
            }
        }
        for (unsigned bgr = 0; bgr < 2u; ++bgr) {
            c.ctl = fmt | (bgr << 15u);
            rdv_native_dac_ramp ramp = {0};
            for (unsigned y = 0; y < ROWS; ++y) {
                rgb[WIDTH] = UINT32_MAX;
                assert(rdv_native_crtc_render(&c, vram, sizeof(vram), NULL, 255u, y, rgb, WIDTH));
                assert(rgb[WIDTH] == UINT32_MAX);
                for (unsigned x = 0; x < WIDTH; ++x) {
                    const unsigned i = y * WIDTH + x;
                    unsigned r, g, b;
                    if (fmt == 12u) {
                        r = (uint8_t)i;
                        g = (uint8_t)(i * 11u + 17u);
                        b = (uint8_t)(i * 47u + 9u);
                    } else if (fmt == 5u) {
                        r = ((i >> 8u) & 15u) * 17u;
                        g = ((i >> 4u) & 15u) * 17u;
                        b = (i & 15u) * 17u;
                    } else {
                        const unsigned r5 = (i >> 10u) & 31u, g5 = (i >> 5u) & 31u, b5 = i & 31u;
                        r = r5 * 8u + r5 / 4u;
                        g = g5 * 8u + g5 / 4u;
                        b = b5 * 8u + b5 / 4u;
                    }
                    assert(rgb[x] == ((bgr ? b : r) << 16u | g << 8u | (bgr ? r : b)));
                }
                if (bpp == 4u) {
                    uint32_t direct[WIDTH];
                    memcpy(direct, rgb, sizeof(direct));
                    assert(rdv_native_crtc_render_dac(&c, &ramp, vram, sizeof(vram),
                                                      palette, 255u, y, rgb, WIDTH));
                    assert(memcmp(direct, rgb, sizeof(direct)) == 0);
                }
            }
        }
    }

    /* A shifted destination changes a later pixel's source. Preserve the
     * scalar read/write order even on a row long enough to vectorize. */
    uint32_t aliased[17], expected[17];
    memset(aliased, 0x52, sizeof(aliased));
    ((uint8_t *)aliased)[1] = 0x10u;
    ((uint8_t *)aliased)[2] = 0x20u;
    memcpy(expected, aliased, sizeof(expected));
    uint8_t *bytes = (uint8_t *)expected;
    for (unsigned i = 0; i < 16u; ++i)
        expected[i + 1u] = (uint32_t)bytes[4u * i + 1u] << 16u |
                          (uint32_t)bytes[4u * i + 2u] << 8u | bytes[4u * i + 3u];
    rdv_native_crtc c = {.ctl = 12u, .timing_valid = true, .framebuffer_valid = true,
                         .width = 16u, .height = 1u, .pitch = 64u, .bytes_per_pixel = 4u};
    assert(rdv_native_crtc_render(&c, (const uint8_t *)aliased, sizeof(aliased), NULL, 255u,
                                  0u, aliased + 1u, 16u));
    assert(memcmp(expected, aliased, sizeof(expected)) == 0);
}

static void test_double_pixels(void) {
    uint32_t storage[4096u + 8u];
    for (unsigned offset = 0u; offset < 4u; ++offset) {
        uint32_t *rgb = storage + offset + 1u;
        for (unsigned width = 0u; width <= 2048u; ++width) {
            rgb[-1] = UINT32_MAX;
            for (unsigned x = 0u; x < width; ++x)
                rgb[x] = x * UINT32_C(0x9e3779b9);
            rgb[2u * width] = UINT32_MAX;
            rdv_native_double_pixels(rgb, width);
            assert(rgb[-1] == UINT32_MAX && rgb[2u * width] == UINT32_MAX);
            for (unsigned x = 0u; x < 2u * width; ++x)
                assert(rgb[x] == (x / 2u) * UINT32_C(0x9e3779b9));
        }
    }
}

#ifdef RDV2X_THREADED_PIXELS
static void test_threaded_scanout_snapshots(void) {
    enum { WIDTH = 817, ROWS = 96, LINE_BYTES = WIDTH * 4, CURSOR_BASE = LINE_BYTES * ROWS };
    static uint8_t vram[CURSOR_BASE + 1024];
    static uint32_t expected[ROWS * 2][WIDTH * 2], threaded[ROWS * 2][WIDTH * 2];
    static const unsigned formats[] = {2u, 12u, 4u, 5u, 6u, 1u};
    rdv_native_scanout *scanout = rdv_native_scanout_create();
    uint64_t palette_generation = 0u;
    assert(scanout);
    for (unsigned f = 0; f < sizeof(formats) / sizeof(formats[0]); ++f) {
        const bool double_x = f == 4u;
        const unsigned width = double_x ? WIDTH * 2u : WIDTH;
        const unsigned bpp = formats[f] == 12u ? 4u : formats[f] >= 4u ? 2u : 1u;
        rdv_native_crtc c = {
            .ctl = formats[f] | (double_x ? 1u << 17u : f == 2u ? 1u << 19u : 0u),
            .timing_valid = true, .framebuffer_valid = true, .bytes_per_pixel = bpp,
            .width = WIDTH, .height = ROWS, .pitch = LINE_BYTES, .even_frame = true,
        };
        c.cursor = (rdv_native_cursor){.base = CURSOR_BASE, .command0 = 2u,
                    .command1 = formats[f] == 12u ? 0u : 0x20u,
                    .command2 = 1u, .active_x = 59u, .active_y = 73u,
                    .color = {{0u, 0u, 0u}, {0x30u, 0x40u, 0x80u}, {0x60u, 0x80u, 0x20u},
                              {0x80u, 0x60u, 0xffu}}};
        rdv_native_dac_ramp serial_ramp = {0}, queue_ramp = {0};
        uint32_t palette[256];
        for (unsigned i = 0; i < 256u; ++i)
            palette[i] = (i * 0x0054a137u) & 0x00ffffffu;
        ++palette_generation;

        for (unsigned i = 0; i <= ROWS; ++i) {
            /* Revisiting a row with different color data must fence older writes. */
            c.line = i == ROWS ? ROWS - 1u : i;
            const unsigned y = rdv_native_crtc_output_y(&c, c.line);
            c.cursor.active_x = 30u + i;
            c.cursor.active_y = y + 12u;
            c.cursor.color[2][0] = (uint8_t)i;
            if (i == 29u)
                c.ctl ^= 1u << 15u;
            if (i == 10u || i == 54u || i == 82u) {
                palette[16] ^= 0x00ffffffu;
                ++palette_generation;
                serial_ramp.valid = queue_ramp.valid = false;
            }
            if (i == 61u)
                c.cursor.command2 = 2u;
            uint8_t mask = i >= 61u ? 0xfdu : 0xffu;
            uint8_t *line = vram + (double_x ? c.line / 2u : c.line) * LINE_BYTES;
            for (unsigned x = 0; x < LINE_BYTES; ++x)
                line[x] = (uint8_t)(x * 27u + i * 651u + f * 15u);
            memset(vram + CURSOR_BASE, 0x88u ^ i, 1024u);
            assert(rdv_native_crtc_render_dac(&c, &serial_ramp, vram, sizeof(vram),
                                              palette, mask, c.line, expected[y], width));
            if (double_x)
                rdv_native_double_pixels(expected[y], WIDTH);
            assert(rdv_native_cursor_compose(&c.cursor, vram, sizeof(vram), y, expected[y], width));
            assert(rdv_native_scanout_queue(scanout, &c, &queue_ramp, vram, sizeof(vram),
                                           palette, palette_generation, mask, y, double_x,
                                           threaded[y]));
            /* Subsequent guest writes cannot change captured pixels or cursor planes. */
            memset(line, 0xff, LINE_BYTES);
            memset(vram + CURSOR_BASE, 0x11, 1024u);
        }
        rdv_native_scanout_flush(scanout);
        for (unsigned i = 0; i < ROWS; ++i) {
            const unsigned y = rdv_native_crtc_output_y(&c, i);
            assert(memcmp(expected[y], threaded[y], width * sizeof(uint32_t)) == 0);
        }
    }
    rdv_native_scanout_destroy(scanout);
}
#endif

int main(void) {
#ifdef RDV2X_THREADED_PIXELS
    test_threaded_scanout_snapshots();
#endif
    test_register_latches();
    test_vram_palette_and_bounds();
    test_rgb565_scanline_conversion();
    test_argb_scanline_conversion();
    test_double_pixels();
    test_retrace_and_framebits();
    test_invalid_layout_and_pll();
    test_retrace_before_stride();
    test_horizontal_phase_and_status();
    test_vsync_edges();
    test_user_observed_mode_sequence();
    puts("Stage 2D native CRTC tests passed");
    return 0;
}
