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
    test_stereo_and_interlace();
    test_cursor_layout_and_latches();
    test_pll_dividers();
    puts("Stage 2E native video extended tests passed");
    return 0;
}
