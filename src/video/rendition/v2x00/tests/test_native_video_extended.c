/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-068, RDV-EVID-069, RDV-EVID-070, RDV-EVID-071, RDV-EVID-072:
 * Independent native scanout, stereo, interlace, DAC and PLL regressions.
 */
#include "rdv2x/native_crtc.h"
#include "rdv2x/native_cursor.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define VRAM_SIZE (1024u * 1024u)
static uint8_t vram[VRAM_SIZE];
static uint32_t palette[256];
static uint32_t pixels[640];

static void program(rdv_native_crtc *c, uint32_t fmt, uint32_t extra_ctl) {
    /* 640x480, standard 800x525 timing with 64-byte FIFO. */
    const uint32_t h = 79u | (5u << 9) | (11u << 16) | (1u << 21);
    const uint32_t v = 479u | (32u << 11) | (1u << 17) | (9u << 20);
    const unsigned bpp = (fmt == 4u || fmt == 5u || fmt == 6u) ? 2u : fmt == 12u ? 4u : 1u;
    rdv_native_crtc_init(c);
    assert(rdv_native_crtc_write(c, 0x88u, 4u, h));
    assert(rdv_native_crtc_write(c, 0x8cu, 4u, v));
    assert(rdv_native_crtc_write(c, 0x98u, 4u, 64u));
    assert(rdv_native_crtc_write(c, 0x94u, 4u, 0x2000u));
    assert(rdv_native_crtc_write(c, 0x84u, 4u, 0x1c00u | fmt | extra_ctl));
    assert(c->timing_valid);
    assert(c->bytes_per_pixel == bpp && c->pitch == 640u * bpp);
}

static void test_six_formats_and_byte_order(void) {
    rdv_native_crtc c;
    struct sample {
        uint32_t fmt, raw, expected;
    } const cases[] = {
        {1u, 0xe0u, 0xff0000u},       /* 3:3:2 red */
        {2u, 7u, 0x112233u},          /* DAC index */
        {4u, 0xf800u, 0xff0000u},     /* RGB565 */
        {5u, 0x0f00u, 0xff0000u},     /* ARGB4444 */
        {6u, 0x7c00u, 0xff0000u},     /* ARGB1555 */
        {12u, 0x00ff0000u, 0xff0000u} /* ARGB8888 */
    };
    memset(palette, 0, sizeof(palette));
    palette[7] = 0x112233u;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const unsigned n = (cases[i].fmt == 4u || cases[i].fmt == 5u || cases[i].fmt == 6u) ? 2u
                           : cases[i].fmt == 12u                                            ? 4u
                                                                                            : 1u;
        program(&c, cases[i].fmt, 0u);
        memset(vram, 0, sizeof(vram));
        for (unsigned b = 0; b < n; ++b)
            vram[0x2000u + b] = (uint8_t)(cases[i].raw >> ((n - 1u - b) * 8u));
        assert(rdv_native_crtc_render(&c, vram, sizeof(vram), palette, 255u, 0u, pixels, 640u));
        assert(pixels[0] == cases[i].expected);
        if (cases[i].fmt != 2u) {
            assert(rdv_native_crtc_write(&c, 0x84u, 4u, 0x1c00u | cases[i].fmt | (1u << 15)));
            assert(rdv_native_crtc_render(&c, vram, sizeof(vram), palette, 255u, 0u, pixels, 640u));
            assert(pixels[0] == 0x0000ffu);
        }
    }
    program(&c, 12u, 0u);
    assert(!rdv_native_crtc_render(&c, vram, 0x2000u + 2559u, palette, 255u, 0u, pixels, 640u));
    assert(!rdv_native_crtc_render(&c, vram, sizeof(vram), palette, 255u, 480u, pixels, 640u));
    assert(rdv_native_crtc_write(&c, 0x84u, 4u, 0x1c03u));
    assert(!rdv_native_crtc_active(&c, 1u));
}

/* RDV-EVID-214 and RDV-EVID-215: independent channel addresses, mask,
 * BGR ordering, DAC blanking, and bypass without rebuilding a map. */
static void test_truecolor_ramp(void) {
    rdv_native_crtc c;
    rdv_native_dac_ramp ramp = {0};
    memset(palette, 0, sizeof(palette));

    program(&c, 4u, 0u);
    assert(rdv_native_cursor_write(&c.cursor, 0xb8u, 0x28u));
    vram[0x2000] = 0x1au;
    vram[0x2001] = 0x27u; /* red 3, green 17, blue 7 */
    palette[24] = 0x12aabb;
    palette[68] = 0xcc34dd;
    palette[56] = 0xeeff56;
    palette[3] = 0x78aabb;
    palette[17] = 0xcc9add;
    palette[7] = 0xeeffbc;
    assert(rdv_native_crtc_render_dac(&c, &ramp, vram, sizeof(vram), palette,
                                       255u, 0u, pixels, 640u));
    assert(pixels[0] == 0x123456u);
    assert(!ramp.linear565);
    assert(rdv_native_cursor_write(&c.cursor, 0xb9u, 4u));
    assert(rdv_native_crtc_render_dac(&c, &ramp, vram, sizeof(vram), palette,
                                       255u, 0u, pixels, 640u));
    assert(pixels[0] == 0x789abcu);
    assert(rdv_native_crtc_write(&c, 0x84u, 4u, 0x1c04u | (1u << 15)));
    assert(rdv_native_crtc_render_dac(&c, &ramp, vram, sizeof(vram), palette,
                                       255u, 0u, pixels, 640u));
    assert(pixels[0] == 0xee9abbu);
    assert(rdv_native_cursor_write(&c.cursor, 0xb8u, 0x38u));
    assert(rdv_native_crtc_render_dac(&c, &ramp, vram, sizeof(vram), palette,
                                       255u, 0u, pixels, 640u));
    assert(pixels[0] == 0x394518u);
    assert(rdv_native_cursor_write(&c.cursor, 0xb6u, 1u));
    assert(rdv_native_crtc_render_dac(&c, &ramp, vram, sizeof(vram), palette,
                                       255u, 0u, pixels, 640u));
    assert(pixels[0] == 0u && pixels[639] == 0u);

    program(&c, 12u, 0u);
    vram[0x2000] = 0xf0u; /* alpha does not participate */
    vram[0x2001] = 0x83u;
    vram[0x2002] = 0x91u;
    vram[0x2003] = 0x87u;
    assert(rdv_native_crtc_render_dac(&c, &ramp, vram, sizeof(vram), palette,
                                       127u, 0u, pixels, 640u));
    assert(pixels[0] == 0x789abcu);
    palette[17] = 0xccdeddu;
    ramp.valid = false;
    assert(rdv_native_crtc_render_dac(&c, &ramp, vram, sizeof(vram), palette,
                                       127u, 0u, pixels, 640u));
    assert(pixels[0] == 0x78debcu);

    program(&c, 6u, 0u);
    assert(rdv_native_cursor_write(&c.cursor, 0xb8u, 0x20u));
    vram[0x2000] = 0x8eu;
    vram[0x2001] = 0x27u;
    palette[136] = 0xcc34ddu;
    assert(rdv_native_crtc_render_dac(&c, &ramp, vram, sizeof(vram), palette,
                                       255u, 0u, pixels, 640u));
    assert(pixels[0] == 0x123456u);

    program(&c, 5u, 0u);
    assert(rdv_native_cursor_write(&c.cursor, 0xb8u, 0x20u));
    vram[0x2000] = 0xf3u;
    vram[0x2001] = 0x17u;
    palette[48] = 0x12aabbu;
    palette[16] = 0xcc34ddu;
    palette[112] = 0xeeff56u;
    assert(rdv_native_crtc_render_dac(&c, &ramp, vram, sizeof(vram), palette,
                                       255u, 0u, pixels, 640u));
    assert(pixels[0] == 0x123456u);

    /* Check the linear ramp against every input RGB565 code, including
     * BGR, both vector lanes and a scalar tail. The raw bypass uses full
     * bit replication, whereas this ramp yields the significant bits. */
    for (unsigned i = 0; i < 256u; ++i)
        palette[i] = i * 0x010101u;
    for (unsigned bgr = 0; bgr < 2u; ++bgr) {
        program(&c, 4u, bgr << 15u);
        assert(rdv_native_cursor_write(&c.cursor, 0xb8u, 0x28u));
        c.width = 639u;
        for (unsigned y = 0; y < 103u; ++y) {
            uint8_t *row = vram + 0x2000u + 1280u * y;
            for (unsigned x = 0; x < c.width; ++x) {
                const unsigned input = y * c.width + x;
                row[2u * x] = (uint8_t)(input >> 8u);
                row[2u * x + 1u] = (uint8_t)input;
            }
            assert(rdv_native_crtc_render_dac(&c, &ramp, vram, sizeof(vram), palette,
                                               255u, y, pixels, 640u));
            assert(ramp.linear565);
            for (unsigned x = 0; x < c.width; ++x) {
                const unsigned input = y * c.width + x;
                const unsigned hi = (input >> 8u) & 0xf8u;
                const unsigned gr = (input >> 3u) & 0xfcu;
                const unsigned lo = (input << 3u) & 0xf8u;
                assert(pixels[x] == (bgr ? ((lo << 16u) | (gr << 8u) | hi)
                                         : ((hi << 16u) | (gr << 8u) | lo)));
            }
        }
    }
}

static void test_stereo_and_interlace(void) {
    rdv_native_crtc c;
    uint32_t status;
    program(&c, 2u, (1u << 13));
    assert(rdv_native_crtc_write(&c, 0x90u, 4u, 0x5000u));
    assert(rdv_native_crtc_write(&c, 0x94u, 4u, 0x2000u));
    assert(rdv_native_crtc_active_frame_base(&c) == 0x2000u);
    assert(rdv_native_crtc_output_height(&c) == 480u);
    memset(vram, 0, sizeof(vram));
    palette[1] = 0x123456u;
    palette[2] = 0x654321u;
    vram[0x2000u] = 1u;
    vram[0x5000u] = 2u;
    assert(rdv_native_crtc_render(&c, vram, sizeof(vram), palette, 255u, 0u, pixels, 640u));
    assert(pixels[0] == 0x123456u);
    for (uint32_t line = 0; line < 525u; ++line)
        rdv_native_crtc_advance_line(&c);
    assert(!c.even_frame && c.completed_frames == 1u);
    assert(rdv_native_crtc_active_frame_base(&c) == 0x5000u);
    assert(rdv_native_crtc_render(&c, vram, sizeof(vram), palette, 255u, 0u, pixels, 640u));
    assert(pixels[0] == 0x654321u);
    assert(rdv_native_crtc_read(&c, 0x84u, 4u, &status));
    assert((status & (1u << 16)) == 0u);

    program(&c, 2u, (1u << 19));
    assert(rdv_native_crtc_write(&c, 0x90u, 4u, 0x5000u));
    assert(rdv_native_crtc_write(&c, 0x94u, 4u, 0x2000u));
    assert(c.total_lines == 526u); /* spec even field is one scanline longer */
    assert(rdv_native_crtc_output_height(&c) == 960u);
    assert(rdv_native_crtc_output_y(&c, 0u) == 0u);
    assert(rdv_native_crtc_output_y(&c, 5u) == 10u);
    for (uint32_t line = 0; line < 526u; ++line)
        rdv_native_crtc_advance_line(&c);
    assert(!c.even_frame && c.total_lines == 525u);
    assert(rdv_native_crtc_output_y(&c, 0u) == 1u);
    assert(rdv_native_crtc_output_y(&c, 5u) == 11u);
    assert(rdv_native_crtc_active_frame_base(&c) == 0x5000u);
    for (uint32_t line = 0; line < 525u; ++line)
        rdv_native_crtc_advance_line(&c);
    assert(c.even_frame && c.completed_frames == 2u);

    program(&c, 2u, (1u << 17));
    assert(rdv_native_crtc_output_height(&c) == 480u);
    assert(rdv_native_crtc_output_y(&c, 5u) == 5u);
    memset(vram, 0, sizeof(vram));
    vram[0x2000u] = 1u;
    vram[0x2000u + 640u] = 2u;
    assert(rdv_native_crtc_render(&c, vram, sizeof(vram), palette, 255u, 0u, pixels, 640u) &&
           pixels[0] == 0x123456u);
    assert(rdv_native_crtc_render(&c, vram, sizeof(vram), palette, 255u, 1u, pixels, 640u) &&
           pixels[0] == 0x123456u);
    assert(rdv_native_crtc_render(&c, vram, sizeof(vram), palette, 255u, 2u, pixels, 640u) &&
           pixels[0] == 0x654321u);
}

static void cursor_program_color(rdv_native_cursor *cur) {
    assert(rdv_native_cursor_write(cur, 0xb6u, 2u)); /* 8-bit DAC components */
    assert(rdv_native_cursor_write(cur, 0xb9u, 1u)); /* 3-colour mode */
    assert(rdv_native_cursor_write(cur, 0xb4u, 1u));
    assert(rdv_native_cursor_write(cur, 0xb5u, 0x12u));
    assert(rdv_native_cursor_write(cur, 0xb5u, 0x34u));
    assert(rdv_native_cursor_write(cur, 0xb5u, 0x56u));
}

static void cursor_set_position(rdv_native_cursor *cur, unsigned x, unsigned y) {
    assert(rdv_native_cursor_write(cur, 0xbcu, (uint8_t)x));
    assert(rdv_native_cursor_write(cur, 0xbdu, (uint8_t)(x >> 8)));
    assert(rdv_native_cursor_write(cur, 0xbeu, (uint8_t)y));
    assert(rdv_native_cursor_write(cur, 0xbfu, (uint8_t)(y >> 8)));
}

static void test_cursor_layout_and_latches(void) {
    rdv_native_crtc c;
    uint8_t v = 0u;
    program(&c, 2u, 0u);
    assert(rdv_native_crtc_write(&c, 0xacu, 4u, 0x1007u));
    assert(c.cursor.base == 0x1000u);
    cursor_program_color(&c.cursor);
    assert(rdv_native_cursor_write(&c.cursor, 0xb7u, 1u));
    assert(rdv_native_cursor_read(&c.cursor, 0xb5u, &v) && v == 0x12u);
    assert(rdv_native_cursor_read(&c.cursor, 0xb5u, &v) && v == 0x34u);
    assert(rdv_native_cursor_read(&c.cursor, 0xb5u, &v) && v == 0x56u);
    assert(c.cursor.read_index == 2u);
    /* This is not a generic VGA cursor: image data lives in local VRAM. */
    memset(vram, 0, sizeof(vram));
    /* Top row is the final pair of doublewords in the 1024-byte block.
     * Bit 63 is the leftmost cursor pixel (byte zero, bit seven). */
    vram[0x1000u + 1008u] = 0x80u;
    cursor_set_position(&c.cursor, 64u, 64u);
    memset(pixels, 0, sizeof(pixels));
    assert(!rdv_native_cursor_compose(&c.cursor, vram, sizeof(vram), 0u, pixels,
                                      640u)); /* not yet latched */
    rdv_native_cursor_begin_frame(&c.cursor);
    assert(rdv_native_cursor_compose(&c.cursor, vram, sizeof(vram), 0u, pixels, 640u));
    assert(pixels[0] == 0x123456u && pixels[1] == 0u);
    cursor_set_position(&c.cursor, 1u, 1u);
    rdv_native_cursor_begin_frame(&c.cursor);
    memset(vram, 0, sizeof(vram));
    /* Bottom row / rightmost pixel => screen x=0, y=0 at position (1,1). */
    vram[0x1000u + 7u] = 1u;
    pixels[0] = 0u;
    assert(rdv_native_cursor_compose(&c.cursor, vram, sizeof(vram), 0u, pixels, 640u));
    assert(pixels[0] == 0x123456u);
    assert(!rdv_native_cursor_compose(&c.cursor, vram, 0x1000u + 1023u, 0u, pixels, 640u));
    /* Two-colour highlight/XOR is an explicitly unverified DAC hypothesis. */
    assert(rdv_native_cursor_write(&c.cursor, 0xb9u, 2u));
    vram[0x1000u + 8u + 7u] = 1u;
    pixels[0] = 0x123456u;
    assert(rdv_native_cursor_compose(&c.cursor, vram, sizeof(vram), 0u, pixels, 640u));
    assert(pixels[0] == 0xedcba9u);
    /* X-Windows cursor mode: encoded 10 selects colour 1. */
    vram[0x1000u + 7u] = 0u;
    assert(rdv_native_cursor_write(&c.cursor, 0xb9u, 3u));
    pixels[0] = 0u;
    assert(rdv_native_cursor_compose(&c.cursor, vram, sizeof(vram), 0u, pixels, 640u));
    assert(pixels[0] == 0x123456u);
}

static void test_pll_dividers(void) {
    rdv_native_crtc c;
    const uint32_t pll = 100u | (2u << 9) | (10u << 13);
    program(&c, 2u, 0u);
    assert(rdv_native_crtc_write(&c, 0xc0u, 4u, pll));
    assert(fabs(c.pixel_clock_hz - 71590000.0) < 1.0);
    assert(!c.pll_estimated);
    assert(rdv_native_crtc_write(&c, 0xc0u, 4u, pll | (1u << 21)));
    assert(fabs(c.pixel_clock_hz - 71590000.0) < 1.0);
    assert(rdv_native_crtc_write(&c, 0xc0u, 4u, pll | (1u << 19) | (1u << 21)));
    assert(fabs(c.pixel_clock_hz - 35795000.0) < 1.0);
    assert(rdv_native_crtc_write(&c, 0xc0u, 4u, pll | (1u << 23)));
    assert(c.pll_settle_us == 200.0);
    for (unsigned i = 0; i < 100; ++i)
        rdv_native_crtc_advance_phase(&c);
    assert(c.pll_settle_us == 0.0);
    rdv_native_crtc_set_direct_clock(&c, 40000000.0);
    assert(rdv_native_crtc_write(&c, 0xc0u, 4u, pll | (1u << 22)));
    assert(fabs(c.pixel_clock_hz - 20000000.0) < 1.0);
    /* Direct input needs P only: unused M/N may legally remain zero. */
    assert(rdv_native_crtc_write(&c, 0xc0u, 4u, (2u << 9) | (1u << 22)));
    assert(fabs(c.pixel_clock_hz - 20000000.0) < 1.0);
    assert(rdv_native_crtc_write(&c, 0xc0u, 4u, pll | (1u << 26)));
    assert(c.pll_doubleclock_inferred);
    assert(fabs(c.pixel_clock_hz - 143180000.0) < 1.0);
}

int main(void) {
    test_six_formats_and_byte_order();
    test_truecolor_ramp();
    test_stereo_and_interlace();
    test_cursor_layout_and_latches();
    test_pll_dividers();
    puts("Stage 2E native video extended tests passed");
    return 0;
}
