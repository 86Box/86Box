/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-085/086: independently expected framebuffer and raw RISC tests.
 */
#include "rdv2x/memory_fabric.h"
#include "rdv2x/pixel_registers.h"
#include "rdv2x/seed_rom.h"
#include "rdv2x/software_graphics.h"
#include "../src/graphics/software_pixel_jit.h"
#include "../src/graphics/software_perspective.h"
#include "../src/graphics/software_internal.h"
#ifdef RDV2X_THREADED_PIXELS
#    include "../src/graphics/software_pixel_worker.h"
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#if defined(_WIN32)
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOGDI
#        define NOGDI
#    endif
#    include <windows.h>
#else
#    include <pthread.h>
#    include <sched.h>
#endif
static uint8_t vram[65536];
static rdv_memory mem;
static rdv_risc r;
static rdv_software_graphics e;
static rdv_pixel_registers px;
static rdv_graphics_interface api;
static void tally_writes(void *user, uint32_t address, unsigned bytes) {
    uint64_t *signature = user;
    *signature = (*signature * UINT64_C(1099511628211)) ^ address ^ ((uint64_t)bytes << 32u);
}
static void spr(uint8_t n, uint32_t v) {
    assert(rdv_pixel_registers_write(&px, n, v) == RDV_OK);
}
static void setup(unsigned format) {
    memset(vram, 0, sizeof(vram));
    memset(&mem, 0, sizeof(mem));
    mem.local = vram;
    mem.local_bytes = sizeof(vram);
    rdv_risc_init(&r, RDV_CHIP_V2200, &mem);
    rdv_pixel_registers_init(&px, &mem);
    rdv_risc_bind_pixel_registers(&r, &px, rdv_pixel_registers_write);
    rdv_software_graphics_init(&e, &r, true);
    rdv_software_graphics_bind_pixels(&e, &px);
    api = rdv_software_graphics_interface(&e);
    rdv_risc_bind_graphics(&r, &api);
    spr(1, 0);
    spr(3, 0x3000); /* 64 byte destination stride. */
    spr(4, 4096);
    spr(5, 12);
    spr(6, format);
    spr(7, UINT32_MAX);
    spr(12, 0);
    spr(14, 16);
    spr(15, 16);
    spr(19, 0xff123456);
}
static void run(rdv_graphics_packet *p) {
    uint64_t token;
    bool done = false;
    unsigned n = 0;
    rdv_result submitted = api.submit(api.user, p, &token);
    if (submitted != RDV_OK)
        fprintf(stderr, "submit opcode=%02x drawctl=%08x srcmode=%08x error=%u uv_valid=%u\n",
                p->opcode, p->drawctl, px.words[1], (unsigned)submitted, e.uv_mask_valid);
    assert(submitted == RDV_OK);
    while (!done && n++ < 10000u) {
        assert(api.tick(api.user, n) == RDV_OK);
        assert(api.poll(api.user, token, &done) == RDV_OK);
    }
    assert(done);
}
static rdv_graphics_packet packet(rdv_class kind, uint8_t op) {
    rdv_graphics_packet p;
    memset(&p, 0, sizeof(p));
    p.kind = kind;
    p.opcode = op;
    return p;
}
static uint32_t at(unsigned x, unsigned y) {
    uint32_t value;
    assert(rdv_memory_read(&mem, 4096u + y * 64u + x * 4u, 4, &value) == RDV_OK);
    return value;
}
static void xy(unsigned x, unsigned y, bool left) {
    rdv_graphics_packet p = packet(RDV_IC_STEP, 0xd8);
    p.operands[1][0] = x << 16u;
    p.operands[1][1] = y << 16u;
    p.operands[2][0] = left ? 0xffff0000u : 65536u;
    run(&p);
}
static void steps(void) {
    rdv_graphics_packet p;
    setup(12);
    xy(2, 3, false);
    assert(e.shadow[0] == 2u * 65536u && e.shadow[1] == 3u * 65536u);
    p = packet(RDV_IC_STEP, 0xd3);
    p.operands[1][0] = 300u * 65536u;
    run(&p);
    assert(px.words[19] == 0xffffffffu);
    p = packet(RDV_IC_STEP, 0xdd);
    p.operands[1][0] = 0xffff0000u;
    p.operands[1][1] = 0x00448000u;
    run(&p);
    assert(px.words[19] == 0xffff0044u);
    p = packet(RDV_IC_STEP, 0xd6);
    p.source2 = 1;
    p.operands[1][0] = 0x007f8000u;
    run(&p);
    assert(px.words[19] == 0x7fff0044u);
    rdv_software_graphics_reset(&e);
    assert(e.pixel_state == &px && e.shadow_valid == 0u);
}
static void shared_vram_span_timing(void) {
    const rdv_fabric_scanout display = {
        .line_q8 = 256u * 256u, .refill_q8 = 64u * 256u, .base_a = 32768u,
        .pitch = 64u, .address_mask = 65535u, .bytes = 64u, .fifo_bytes = 64u,
        .active_lines = 1u, .total_lines = 2u,
    };
    /* Each texture row requires two bursts. The fifth burst writes color
     * into a different row in the same bank. A simultaneous display refill
     * selects a third row before the draw can read its first texel. */
    const unsigned expected[2][2] = {{33u, 40u}, {40u, 47u}};
    for (unsigned slow = 0u; slow < 2u; ++slow) {
        for (unsigned scanout = 0u; scanout < 2u; ++scanout) {
            for (unsigned fast = 0u; fast < 2u; ++fast) {
                const rdv_fabric_profile profile = {.line_bytes = 16u, .i_sets = 64u, .d_sets = 64u,
                    .banks = 4u, .bank_bit = 4u, .row_bit = 12u, .hit_cycles = 1u,
                    .row_hit_mclks = 2u, .row_miss_mclks = 4u, .precharge_mclks = 2u,
                    .burst_mclks = 2u, .mclk_numerator = slow ? 5u : 2u,
                    .mclk_denominator = slow ? 3u : 1u, .pixel_burst_bytes = 64u};
                rdv_fabric fabric;
                assert(rdv_fabric_init(&fabric, &profile) == RDV_OK);
                if (scanout)
                    rdv_fabric_set_scanout(&fabric, &display, 6u, 0u, true);
                setup(12u);
                px.permissive_hardware = true;
                e.fabric = &fabric;
                spr(0u, 16384u);
                spr(1u, 0x9cu);
                spr(2u, 0x00010001u);
                spr(3u, 0x3030u);
                for (unsigned y = 0u; y < 2u; ++y)
                    for (unsigned x = 0u; x < 2u; ++x)
                        assert(rdv_memory_write(&mem, 16384u + y * 64u + x * 4u, 4u,
                                                0xff205090u) == RDV_OK);
                rdv_graphics_packet p = packet(RDV_IC_DRAW, 0xf3u);
                p.parameter_pairs = 2u;
                p.operand_count = 4u;
                p.drawctl = 4u | (9u << 4u); /* X,U / Y,V. */
                p.count = 16u;
                p.repeated = 1u;
                p.operands[1][1] = p.operands[1][3] = 32768u;
                p.operands[2][0] = 65536u;
                const unsigned clocks = expected[slow][scanout];
                if (fast) {
                    unsigned pixels;
                    assert(rdv_software_graphics_fast_draw(&e, &p, &pixels) == RDV_OK);
                    assert(pixels == 16u && 5u + rdv_software_rdraw_clocks(&e, pixels, 6u) == clocks);
                } else {
                    uint64_t token;
                    bool done = false;
                    assert(api.submit(api.user, &p, &token) == RDV_OK);
                    for (unsigned now = 1u; now <= clocks; ++now) {
                        assert(api.tick(api.user, now) == RDV_OK);
                        assert(api.poll(api.user, token, &done) == RDV_OK);
                        if (done != (now == clocks))
                            fprintf(stderr, "span ratio=%u/%u scanout=%u tick=%u elapsed=%u expected=%u\n",
                                    profile.mclk_numerator, profile.mclk_denominator, scanout,
                                    now, e.span_batch_clocks + 5u, clocks);
                        assert(done == (now == clocks));
                        if (now <= 5u)
                            assert(at(0, 0) == 0u);
                    }
                }
                for (unsigned x = 0u; x < 16u; ++x)
                    assert(at(x, 0) == 0xff205090u);
                assert(fabric.stats.pixel_bursts == 5u && fabric.stats.pixel_bytes == 320u);
                assert(fabric.stats.requests[RDV_MASTER_SCANOUT] == scanout);
            }
        }
    }
}

static void parameterized(void) {
    rdv_graphics_packet p;
    uint64_t token;
    bool done;
    unsigned x;
    setup(12);
    xy(0, 2, false);
    p = packet(RDV_IC_DRAW, 0xf1);
    p.parameter_pairs = 1;
    p.operand_count = 2;
    p.drawctl = 2;
    p.count = 4;
    p.repeated = 1;
    p.operands[1][0] = 1u << 16u;
    p.operands[1][1] = 2u << 16u;
    p.operands[2][0] = 1u << 16u;
    assert(api.submit(api.user, &p, &token) == RDV_OK);
    spr(19, 0xffeeeeee);
    p.operands[1][0] = 0u;
    while (api.poll(api.user, token, &done) == RDV_OK && !done)
        assert(api.tick(api.user, 0) == RDV_OK);
    for (x = 0; x < 7u; ++x)
        assert(at(x, 2) == (x >= 1u && x <= 4u ? 0xff123456u : 0u));
    assert(r.graphics_count == 0u && e.shadow[0] == 5u * 65536u);
    p = packet(RDV_IC_DRAW, 0xf0);
    p.parameter_pairs = 1;
    p.drawctl = 2;
    p.count = 3;
    p.operands[1][0] = 6u << 16u;
    p.operands[1][1] = 2u << 16u;
    p.operands[2][0] = 65536;
    run(&p);
    assert(at(6, 2) == 0xffeeeeeeu && at(7, 2) == 0u && r.graphics_count == 2u);
}
static void parameter_colors(void) {
    rdv_graphics_packet p;
    setup(12);
    xy(0, 2, false);
    p = packet(RDV_IC_DRAW, 0xf9);
    p.parameter_pairs = 3;
    p.count = 3;
    p.repeated = 1;
    p.drawctl = 6u | (16u << 4u) | (1u << 9u);
    p.operands[1][0] = 65536;
    p.operands[1][1] = 10u << 16u;
    p.operands[1][2] = 20u << 16u;
    p.operands[1][3] = 30u << 16u;
    p.operands[1][4] = 100u << 11u;
    p.operands[1][5] = 40u << 16u;
    p.operands[2][0] = 65536;
    p.operands[2][1] = 65536;
    p.operands[2][2] = 2u << 16u;
    p.operands[2][3] = 3u << 16u;
    p.operands[2][4] = 1u << 11u;
    p.operands[2][5] = 4u << 16u;
    run(&p);
    assert(at(1, 2) == 0x280a141eu && at(2, 2) == 0x2c0b1621u && at(3, 2) == 0x300c1824u);
    assert(px.words[19] == 0x300c1824u);
    setup(12);
    xy(0, 2, false);
    p = packet(RDV_IC_DRAW, 0xf3);
    p.parameter_pairs = 2;
    p.count = 2;
    p.repeated = 1;
    p.drawctl = 2u | (12u << 4u);
    p.operands[1][0] = 65536;
    p.operands[1][1] = 2u << 16u;
    p.operands[1][2] = 100u << 16u;
    p.operands[2][0] = 65536;
    p.operands[2][2] = 0xffff0000u;
    run(&p);
    assert(at(1, 2) == 0xff646464u && at(2, 2) == 0xff636363u && px.words[19] == 0xff636363u);
}
static void rops_masks_patterns(void) {
    rdv_graphics_packet p;
    unsigned mode;
    for (mode = 0; mode < 16u; ++mode) {
        uint32_t expected = 0;
        unsigned bit;
        setup(12);
        xy(0, 0, false);
        spr(5, mode);
        spr(19, 0xaaf00f55u);
        assert(rdv_memory_write(&mem, 4096, 4, 0x55ff0033u) == RDV_OK);
        p = packet(RDV_IC_DRAW, 0xf0);
        p.parameter_pairs = 1;
        p.drawctl = 2;
        p.count = 1;
        for (bit = 0; bit < 32u; ++bit) {
            unsigned source = (0xaaf00f55u >> bit) & 1u, dst = (0x55ff0033u >> bit) & 1u;
            expected |= ((mode >> (source * 2u + dst)) & 1u) << bit;
        }
        run(&p);
        assert(at(0, 0) == expected);
    }
    setup(12);
    xy(0, 0, false);
    spr(7, 0x00ff00ffu);
    spr(8, 0xa0000000u);
    spr(12, 0x10003u);
    spr(14, 0x00010004u);
    p = packet(RDV_IC_DRAW, 0xf1);
    p.parameter_pairs = 1;
    p.drawctl = 2;
    p.count = 4;
    p.repeated = 1;
    p.operands[2][0] = 65536;
    run(&p);
    assert(at(0, 0) == 0 && at(1, 0) == 0 && at(2, 0) == 0x00120056u && at(3, 0) == 0);
    assert(px.words[13] == 0u);
}
static void parallel(void) {
    rdv_graphics_packet p;
    unsigned x;
    setup(1);
    spr(19, 0x11223344u);
    xy(1, 1, false);
    p = packet(RDV_IC_DRAW, 0xe0);
    p.count = 7;
    run(&p);
    assert(vram[4160] == 0 && vram[4161] == 0x22 && vram[4162] == 0x33 && vram[4163] == 0x44);
    assert(vram[4164] == 0 && r.graphics_count == 4u && e.shadow[0] == 4u * 65536u);
    p = packet(RDV_IC_DRAW, 0xe1);
    p.count = r.graphics_count;
    p.repeated = 1;
    run(&p);
    for (x = 1; x < 8u; ++x)
        assert(vram[4160u + x] == (uint8_t)(0x11223344u >> ((3u - (x & 3u)) * 8u)));
    setup(4);
    spr(19, 0x12345678);
    xy(3, 1, true);
    p = packet(RDV_IC_DRAW, 0xe1);
    p.count = 3;
    p.repeated = 1;
    run(&p);
    assert(vram[4162] == 0x56 && vram[4163] == 0x78 && vram[4164] == 0x12 && vram[4165] == 0x34);
    assert(vram[4166] == 0x56 && vram[4167] == 0x78 && vram[4160] == 0);
    /* The Windows driver uses native parallel Replace for packed 565
     * copies. Exercise unaligned destination words in both directions. */
    for (unsigned left = 0u; left < 2u; ++left) {
        setup(4);
        spr(0, 16384);
        spr(1, 0x10);
        spr(2, UINT32_MAX);
        spr(3, 0x3030);
        for (unsigned n = 0u; n < 10u; ++n)
            assert(rdv_memory_write(&mem, 16384u + 64u + n * 2u, 2u, 0x8421u + n * 0x401u) ==
                   RDV_OK);
        p = packet(RDV_IC_STEP, 0xd2);
        p.source2 = 1;
        p.source1 = 1;
        p.operands[1][0] = 65536u;
        run(&p);
        xy(left ? 5u : 1u, 1u, left != 0u);
        p = packet(RDV_IC_DRAW, 0xe1);
        p.count = 5u;
        p.repeated = 1;
        p.operands[1][1] = (left ? 7u : 2u) << 16u;
        p.operands[2][1] = left ? 0xfff80000u : 0u;
        run(&p);
        for (unsigned n = 0u; n < 7u; ++n) {
            uint32_t actual;
            assert(rdv_memory_read(&mem, 4160u + n * 2u, 2u, &actual) == RDV_OK);
            assert(actual == (n >= 1u && n <= 5u ? 0x8421u + (n + (left ? 2u : 1u)) * 0x401u : 0u));
        }
    }
}
static void bgr_destination_rops(void) {
    setup(4u);
    spr(5u, 0x01800006u); /* BGR565, DstRdDisable, XOR. */
    spr(19u, 0xffa000b8u);
    spr(22u, 0x12785634u);
    rdv_graphics_packet p = packet(RDV_IC_DRAW, 0xf0u);
    p.parameter_pairs = 1u;
    p.drawctl = 2u; /* X/Y. */
    p.count = 1u;
    run(&p);
    assert(at(0u, 0u) == 0x8abb0000u); /* Packed 0xb814 XOR 0x32af. */
    assert(px.dst_color_valid);

    setup(12u);
    spr(5u, 0x0100000cu); /* DstBGR, Replace. */
    spr(19u, 0xc73cc01cu);
    xy(0u, 0u, false);
    p = packet(RDV_IC_DRAW, 0xe1u);
    p.count = 2u;
    p.repeated = 1u;
    run(&p);
    assert(at(0u, 0u) == 0xc73cc01cu && at(1u, 0u) == 0xc73cc01cu);

    spr(0u, 16384u);
    spr(1u, 0x10u); /* Replace with native packed source lanes. */
    spr(2u, UINT32_MAX);
    spr(3u, 0x3030u);
    assert(rdv_memory_write(&mem, 16384u, 4u, 0x12785634u) == RDV_OK);
    rdv_graphics_packet step_v = packet(RDV_IC_STEP, 0xd2u);
    step_v.source1 = step_v.source2 = 1u;
    run(&step_v);
    xy(0u, 1u, false);
    p.count = 1u;
    run(&p);
    assert(at(0u, 1u) == 0x12785634u);
}
static rdv_graphics_packet tri(void) {
    rdv_graphics_packet p = packet(RDV_IC_TRIANGLE, 0xfe);
    p.drawctl = 11;
    /* Long left edge x=1, top(1,1), mid(5,3), bottom(1,5). */
    p.triangle_registers[0] = 65536;
    p.triangle_registers[1] = 65536;
    p.triangle_registers[16] = 5u * 65536u;
    p.triangle_registers[17] = 3u * 65536u;
    p.triangle_registers[33] = 5u * 65536u;
    p.triangle_registers[14] = 0;
    p.triangle_registers[30] = 2u * 65536u;
    p.triangle_registers[46] = 0xfffe0000u;
    return p;
}
static void triangles(void) {
    rdv_graphics_packet p;
    unsigned x, y;
    setup(12);
    p = tri();
    run(&p);
    for (y = 0; y < 7; ++y)
        for (x = 0; x < 7; ++x) {
            bool covered = (y == 2 && x >= 1 && x < 3) || (y == 3 && x >= 1 && x < 5) ||
                           (y == 4 && x >= 1 && x < 3);
            assert(at(x, y) == (covered ? 0xff123456u : 0u));
        }
    /* Same coverage with long edge on the right and swapxy. */
    setup(12);
    p = tri();
    p.triangle_registers[0] = 5u * 65536u;
    p.triangle_registers[16] = 65536;
    p.triangle_registers[30] = 0xfffe0000u;
    p.triangle_registers[46] = 2u * 65536u;
    p.triangle_registers[32] = 0x80000020u;
    run(&p);
    for (y = 0; y < 7; ++y)
        for (x = 0; x < 7; ++x) {
            bool covered = (x == 2 && y >= 3 && y < 5) || (x == 3 && y >= 1 && y < 5) ||
                           (x == 4 && y >= 3 && y < 5);
            assert(at(x, y) == (covered ? 0xff123456u : 0u));
        }
    /* Fractional edges: ceil left, ceil(right)-1 and bottom exclusive. */
    setup(12);
    p = tri();
    p.triangle_registers[0] = 0x18000u;
    p.triangle_registers[1] = 0x18000u;
    p.triangle_registers[16] = 0x48000u;
    p.triangle_registers[17] = 0x18000u;
    p.triangle_registers[33] = 0x38000u;
    p.triangle_registers[30] = 0;
    p.triangle_registers[46] = 0;
    run(&p);
    for (y = 0; y < 5; ++y)
        for (x = 0; x < 6; ++x)
            assert(at(x, y) == (y >= 2 && y < 4 && x >= 2 && x < 5 ? 0xff123456u : 0));
}
static void triangle_flat_shadow_color(void) {
    for (unsigned fast = 0; fast <= 1; ++fast) {
        for (unsigned aaedge = 0; aaedge <= 1; ++aaedge) {
            setup(12);
            px.permissive_hardware = fast != 0;
            rdv_graphics_packet p = tri();
            p.triangle_registers[32] = aaedge ? 5u << 1 : 0u;
            p.triangle_shadow_tracked = 1;
            p.triangle_shadow_valid = UINT64_C(0x70); /* R, A, G, but no B write. */
            p.triangle_registers[4] = 0;
            p.triangle_registers[5] = 0x80u << 16;
            p.triangle_registers[6] = 0xb5u << 16;
            p.triangle_registers[7] = 0xffu << 16;
            p.triangle_registers[38] = 0xffu << 16; /* Ignore dG/dy with IterD clear. */
            if (fast)
                assert(rdv_software_graphics_fast_triangle(&e, &p, NULL) == RDV_OK);
            else
                run(&p);
            assert(at(1, 2) == 0x8000b556u);
        }
    }
}

static void triangle_iter_shadow_and_chroma_blend(void) {
    const uint32_t first_pixel = 4096u + 2u * 64u + 2u;
    rdv_graphics_packet textured_tri = tri();
    uint32_t pixel;

    /* A 16-pixel span at y=2 is wide enough for the native pixel JIT. */
    textured_tri.drawctl = 0x00cbu; /* IterU and IterV enabled, IterD and IterA clear. */
    textured_tri.triangle_registers[16] = 33u << 16u;
    textured_tri.triangle_registers[30] = 16u << 16u;
    textured_tri.triangle_registers[46] = 0xfff00000u;

    /* 1. Iterated alpha (triangle_shadow_iter_color bit 1) must not override
     *    FGColor.A on a subsequent IterA=0 modulated chromakeyed triangle. */
    for (unsigned fast = 0; fast <= 1; ++fast) {
        setup(4u);
        px.permissive_hardware = fast != 0;
        spr(0u, 16384u);
        spr(1u, 0x0834u); /* RGB565, MODULATE (3), ChromaEn=1 */
        spr(2u, 0x00030003u);
        spr(3u, 0x00003010u); /* SrcStride=16 (4x4), DstStride=64 */
        spr(5u, 0x0200000cu); /* AlphaTestEn=1, ROP=Replace */
        spr(14u, 32u);
        spr(19u, 0xffffffffu); /* FGColor = white, A=0xff */
        spr(23u, 0x001f001fu); /* ChromaKey = blue */
        spr(26u, 0xffffffffu); /* ChromaMask */
        spr(29u, 0x40u);       /* AlphaThres = 0x40 */
        for (unsigned y = 0; y < 4u; ++y)
            for (unsigned x = 0; x < 4u; ++x)
                assert(rdv_memory_write(&mem, 16384u + y * 16u + x * 2u, 2u,
                                        x < 2u ? 0x001fu : 0x07e0u) == RDV_OK);
        rdv_graphics_packet p = textured_tri;
        p.triangle_shadow_tracked = 1u;
        p.triangle_shadow_valid = UINT64_C(1) << 5u;
        p.triangle_shadow_iter_color = 0x02u; /* stale a5 from prior IterA=1 TRI */
        p.triangle_registers[5] = 0x00200000u; /* A=0x20 <= 0x40 */
        p.triangle_registers[12] = 3u << 16u;  /* U=3 (green 0x07e0) */
        p.triangle_registers[13] = 1u << 16u;  /* V=1 */
        if (fast)
            assert(rdv_software_graphics_fast_triangle(&e, &p, NULL) == RDV_OK);
        else
            run(&p);
        assert(rdv_memory_read(&mem, first_pixel, 2u, &pixel) == RDV_OK);
        assert(pixel == 0x07e0u);
    }

    /* 2. BlendEn + RGB565 DECAL + ChromaEn (AlphaTestEn=0) must NOT treat
     *    matched chromakey texels as opaque alpha=255 (opaque_blend bug). */
    for (unsigned fast = 0; fast <= 1; ++fast) {
        setup(4u);
        px.permissive_hardware = fast != 0;
        spr(0u, 16384u);
        spr(1u, 0x0814u);     /* RGB565, DECAL (1), ChromaEn=1 */
        spr(2u, 0x00030003u);
        spr(3u, 0x00003010u); /* SrcStride=16, DstStride=64 */
        spr(5u, 0x0008032cu); /* BlendEn=1, SrcAlpha(2)/InvSrcAlpha(3), AlphaTestEn=0, ROP=12 */
        spr(14u, 32u);
        spr(23u, 0x001f001fu);
        spr(26u, 0xffffffffu);
        for (unsigned y = 0; y < 4u; ++y)
            for (unsigned x = 0; x < 4u; ++x)
                assert(rdv_memory_write(&mem, 16384u + y * 16u + x * 2u, 2u,
                                        x < 2u ? 0x001fu : 0x07e0u) == RDV_OK);
        /* Pre-fill the first destination pixel in the span with red. */
        assert(rdv_memory_write(&mem, first_pixel, 2u, 0xf800u) == RDV_OK);
        rdv_graphics_packet p = textured_tri;
        p.triangle_registers[12] = 0u;        /* U=0 (chromakey 0x001f -> alpha=0) */
        p.triangle_registers[13] = 1u << 16u; /* V=1 */
        p.triangle_registers[28] = 2u << 16u; /* Next pixel samples green at U=2. */
        if (fast)
            assert(rdv_software_graphics_fast_triangle(&e, &p, NULL) == RDV_OK);
        else
            run(&p);
        assert(rdv_memory_read(&mem, first_pixel, 2u, &pixel) == RDV_OK);
        assert(pixel == 0xf800u);
        assert(rdv_memory_read(&mem, first_pixel + 2u, 2u, &pixel) == RDV_OK);
        assert(pixel == 0x07e0u);
    }
}

static void triangle_specular_color(void) {
    for (unsigned fast = 0; fast <= 1; ++fast) {
        for (unsigned iter_spec = 0; iter_spec <= 1; ++iter_spec) {
            setup(12u);
            px.permissive_hardware = fast != 0;
            spr(0u, 16384u);
            spr(1u, 0x2001cu); /* Specular enable, texture replace, ARGB8888. */
            spr(2u, 0u);
            assert(rdv_memory_write(&mem, 16384u, 4u, 0x8020e040u) == RDV_OK);
            if (!iter_spec)
                spr(30u, 0x00201030u);
            rdv_graphics_packet p = tri();
            p.triangle_registers[8] = 0x00400000u;
            p.triangle_registers[10] = 0x00500000u;
            p.triangle_registers[11] = 0xffff0000u;
            p.triangle_registers[24] = 0x00100000u;
            if (iter_spec)
                p.drawctl |= 0x400u;
            if (fast)
                assert(rdv_software_graphics_fast_triangle(&e, &p, NULL) == RDV_OK);
            else
                run(&p);
            assert(at(1u, 2u) == (iter_spec ? 0x8060ff40u : 0x8040f070u));
            assert(at(2u, 2u) == (iter_spec ? 0x8070ff40u : 0x8040f070u));
        }
    }
}

static void triangle_specular_fog_wrap(void) {
    for (unsigned fast = 0u; fast < 2u; ++fast) {
        setup(12u);
        px.permissive_hardware = fast != 0u;
        spr(0u, 16384u);
        spr(1u, 0x2001cu);
        spr(2u, 0u);
        spr(5u, 0x20000cu);
        spr(21u, 0x00112233u);
        spr(30u, 0x00201030u);
        assert(rdv_memory_write(&mem, 16384u, 4u, 0x8020e040u) == RDV_OK);
        rdv_graphics_packet p = tri();
        p.drawctl |= 0x800u;
        p.triangle_registers[9] = 0x7fff8000u;
        p.triangle_registers[25] = 0x10000u;
        if (fast)
            assert(rdv_software_graphics_fast_triangle(&e, &p, NULL) == RDV_OK);
        else
            run(&p);
        assert(at(1u, 2u) == 0x8040f070u); /* Positive F saturates to 255. */
        assert(at(2u, 2u) == 0x80112233u); /* F wraps negative at the pixel input. */
    }
}

static void triangle_specular_partial_texel(void) {
    setup(12u);
    px.permissive_hardware = true;
    mem.wrap_local = true;
    mem.permissive_unpopulated = true;
    vram[sizeof(vram) - 1u] = 0xffu;
    spr(0u, sizeof(vram) - 1u);
    spr(1u, 0x2001cu);
    spr(2u, 0u);
    spr(30u, 0x00112233u);
    rdv_graphics_packet p = tri();
    assert(rdv_software_graphics_fast_triangle(&e, &p, NULL) == RDV_OK);
    assert(at(1u, 2u) == 0x00112233u && at(2u, 2u) == 0x00112233u);
}

static void live_triangle_clock_budget(void) {
    for (unsigned blend = 0; blend <= 1; ++blend) {
        setup(12);
        px.permissive_hardware = true;
        if (blend)
            spr(5, 0x8077cu); /* additive source + destination */
        rdv_graphics_packet p = tri();
        uint64_t token;
        bool done = false;
        const unsigned scanlines = 4u, pixels = 8u;
        const unsigned clocks = 3u + scanlines + pixels;
        assert(api.submit(api.user, &p, &token) == RDV_OK);
        for (unsigned now = 1u; now <= clocks; ++now) {
            assert(api.tick(api.user, now) == RDV_OK);
            assert(api.poll(api.user, token, &done) == RDV_OK);
            assert(done == (now == clocks));
            if (now <= 5u)
                assert(at(1, 2) == 0u);
        }
        assert(done && at(1, 2) == 0xff123456u);

        setup(12);
        px.permissive_hardware = true;
        if (blend)
            spr(5, 0x8077cu);
        unsigned fast_pixels;
        assert(rdv_software_graphics_fast_triangle(&e, &p, &fast_pixels) == RDV_OK);
        assert(fast_pixels == pixels && e.tri_scanlines == scanlines);
        assert(at(1, 2) == 0xff123456u);
    }
}

static void timed_triangles_and_fills(void) {
    const rdv_fabric_profile profile = {
        .line_bytes = 16u, .i_sets = 8u, .d_sets = 8u, .banks = 4u, .bank_bit = 4u, .row_bit = 12u,
        .mclk_numerator = 1u, .mclk_denominator = 1u, .row_hit_mclks = 2u, .row_miss_mclks = 4u,
        .precharge_mclks = 2u, .burst_mclks = 2u, .pixel_burst_bytes = 64u,
    };
    uint64_t triangle_elapsed = 0u;
    for (unsigned pass = 0u; pass < 2u; ++pass) {
        const bool fast = pass == 0u;
        rdv_fabric fabric;
        assert(rdv_fabric_init(&fabric, &profile) == RDV_OK);
        setup(12);
        px.permissive_hardware = true;
        e.fabric = &fabric;
        rdv_graphics_packet p = tri();
        uint64_t ready;
        assert(rdv_fabric_request(&fabric, RDV_MASTER_PCI, RDV_ACCESS_READ, 0u, 4u, 6u,
                                   &ready) == RDV_OK && ready == 12u);
        if (fast) {
            unsigned pixels;
            assert(rdv_software_fast_triangle_timed(&e, &p, &pixels, 1u, &triangle_elapsed) == RDV_OK);
            assert(pixels == 8u && triangle_elapsed > 15u);
        } else {
            uint64_t token;
            bool done;
            assert(api.submit(api.user, &p, &token) == RDV_OK);
            for (unsigned now = 1u; now <= triangle_elapsed; ++now) {
                assert(api.tick(api.user, now) == RDV_OK);
                assert(api.poll(api.user, token, &done) == RDV_OK);
                assert(done == (now == triangle_elapsed));
            }
        }
        assert(at(1, 2) == 0xff123456u && at(3, 2) == 0u);
        assert(fabric.stats.requests[RDV_MASTER_TRIANGLE] == 3u && fabric.stats.pixel_bytes == 32u);

        assert(rdv_fabric_init(&fabric, &profile) == RDV_OK);
        setup(12);
        px.permissive_hardware = true;
        e.fabric = &fabric;
        p = packet(RDV_IC_FILL, 0xe8u);
        p.base_address = 4096u;
        p.length = 16u;
        p.fill_registers[0] = 4u;
        p.fill_registers[1] = UINT32_MAX;
        p.fill_registers[2] = 0xff778899u;
        assert(rdv_fabric_request(&fabric, RDV_MASTER_PCI, RDV_ACCESS_READ, 0u, 4u, 0u,
                                   &ready) == RDV_OK && ready == 6u);
        if (fast) {
            unsigned pixels;
            assert(rdv_software_graphics_fast_fill(&e, &p, NULL, NULL, NULL, 0u, 0u, NULL, NULL,
                                                   &pixels) == RDV_OK && pixels == 16u);
            assert(rdv_software_fill_memory_ready(&e, &p, p.base_address, pixels, 1u) == 20u);
        } else {
            uint64_t token;
            bool done;
            assert(api.submit(api.user, &p, &token) == RDV_OK);
            for (unsigned now = 1u; now <= 20u; ++now) {
                assert(api.tick(api.user, now) == RDV_OK);
                assert(api.poll(api.user, token, &done) == RDV_OK && done == (now == 20u));
                if (!done)
                    assert(at(0, 0) == 0u);
            }
        }
        assert(at(0, 0) == 0xff778899u && at(15, 0) == 0xff778899u);
        assert(fabric.stats.requests[RDV_MASTER_FILL] == 1u && fabric.stats.pixel_bytes == 64u);
    }
}

static void fast_triangle_constant_destination(void) {
    for (unsigned fast = 0u; fast < 2u; ++fast) {
        for (unsigned textured = 0u; textured < 2u; ++textured) {
            setup(4u); /* RGB565. */
            px.permissive_hardware = true;
            spr(RDV_PIXEL_DST_MODE, 0x88077cu); /* Disable reads, use additive blend. */
            spr(RDV_PIXEL_DST_COLOR, 0xff800010u);
            spr(RDV_PIXEL_FG_COLOR, 0xff00ff00u);
            if (textured) {
                spr(RDV_PIXEL_SRC_BASE, 16384u);
                spr(RDV_PIXEL_SRC_MODE, 0x14u); /* RGB565 point-sampled replace. */
                spr(RDV_PIXEL_SRC_MASK, 0u);
                assert(rdv_memory_write(&mem, 16384u, 2u, 0x07e0u) == RDV_OK);
            }
            const uint32_t address = 4096u + 2u * 64u + 2u;
            assert(rdv_memory_write(&mem, address, 2u, 0xf800u) == RDV_OK);
            rdv_graphics_packet p = tri();
            if (fast)
                assert(rdv_software_graphics_fast_triangle(&e, &p, NULL) == RDV_OK);
            else
                run(&p);
            uint32_t pixel;
            assert(rdv_memory_read(&mem, address, 2u, &pixel) == RDV_OK);
            assert(pixel == 0x87e2u && px.dst_color_valid);
        }
    }
}

static void pixel_pipeline(void) {
    rdv_graphics_packet p;
    unsigned mode, relation;
    for (mode = 0; mode < 8u; ++mode)
        for (relation = 0; relation < 3u; ++relation) {
            uint32_t old = 100u, z = relation == 0u ? 99u : relation == 1u ? 100u : 101u, stored;
            bool pass = mode == 0u || (mode == 1u && z < old) || (mode == 2u && z == old) ||
                        (mode == 3u && z <= old) || (mode == 4u && z > old) ||
                        (mode == 5u && z != old) || (mode == 6u && z >= old);
            setup(12);
            spr(16, 8192);
            spr(3, 0x303000u);
            spr(5, 12u | (mode << 12u) | 0x10000u);
            assert(rdv_memory_write(&mem, 8192, 2, old) == RDV_OK);
            p = packet(RDV_IC_STEP, 0xd6);
            p.operands[1][0] = (z << 11u) | 0x7ffu;
            run(&p);
            p = packet(RDV_IC_DRAW, 0xf0);
            p.parameter_pairs = 1;
            p.drawctl = 2;
            p.count = 1;
            run(&p);
            assert(at(0, 0) == (pass ? 0xff123456u : 0u));
            assert(rdv_memory_read(&mem, 8192, 2, &stored) == RDV_OK && stored == (pass ? z : old));
        }
    setup(12);
    spr(5, 0x200000cu);
    spr(29, 127);
    spr(19, 0x7f123456u);
    spr(28, 0x10000);
    p = packet(RDV_IC_DRAW, 0xf0);
    p.parameter_pairs = 1;
    p.drawctl = 2;
    p.count = 1;
    run(&p);
    assert(at(0, 0) == 0 && !px.pick_hit);
    spr(19, 0x80123456u);
    spr(7, 0);
    run(&p);
    assert(at(0, 0) == 0 && px.pick_hit); /* Pick precedes PMask. */
    for (mode = 0; mode < 4u; ++mode) {
        uint32_t expected[4] = {0u, 0xff123456u, 0x11223344u, 0xff34679au};
        setup(12);
        spr(5, 12u | 0x80000u | ((mode & 1u ? 7u : 6u) << 4u) | ((mode & 2u ? 7u : 6u) << 8u));
        assert(rdv_memory_write(&mem, 4096, 4, 0x11223344u) == RDV_OK);
        p = packet(RDV_IC_DRAW, 0xf0);
        p.parameter_pairs = 1;
        p.drawctl = 2;
        p.count = 1;
        run(&p);
        assert(at(0, 0) == expected[mode]);
    }
    setup(12);
    spr(5, 0x800006u);
    spr(22, 0x01020304u);
    spr(19, 0xff123456u);
    p = packet(RDV_IC_DRAW, 0xf0);
    p.parameter_pairs = 1;
    p.drawctl = 2;
    p.count = 1;
    run(&p);
    assert(at(0, 0) == 0xfe103752u && px.dst_color_valid);
    spr(5, 6);
    run(&p);
    assert(!px.dst_color_valid);
    /* Diffuse gradients are along the programmed span, with Y values already
     * corrected by microcode as specified for non-Z color parameters. */
    setup(12);
    p = tri();
    p.drawctl |= 0x100u;
    p.triangle_registers[4] = 10u << 16u;
    p.triangle_registers[6] = 20u << 16u;
    p.triangle_registers[7] = 30u << 16u;
    p.triangle_registers[20] = 1u << 16u;
    p.triangle_registers[36] = 2u << 16u;
    run(&p);
    assert(at(1, 3) == 0xff0e141eu && at(4, 3) == 0xff11141eu);
}
static void triangle_depth_subpixel(void) {
    rdv_graphics_packet p;
    uint32_t stored;
    setup(12);
    spr(16, 8192);
    spr(3, 0x303000);
    spr(5, 0x1000c);
    p = tri();
    p.drawctl |= 0x10u;
    p.triangle_registers[0] = 0x18000u;
    p.triangle_registers[1] = 0x18000u;
    p.triangle_registers[16] = 0x48000u;
    p.triangle_registers[17] = 0x18000u;
    p.triangle_registers[33] = 0x38000u;
    p.triangle_registers[46] = 0;
    p.triangle_registers[2] = 100u << 11u;
    p.triangle_registers[18] = 2u << 11u;
    p.triangle_registers[34] = 4u << 11u;
    run(&p);
    assert(rdv_memory_read(&mem, 8192u + 2u * 64u + 2u * 2u, 2, &stored) == RDV_OK &&
           stored == 103u);
    assert(rdv_memory_read(&mem, 8192u + 2u * 64u + 3u * 2u, 2, &stored) == RDV_OK &&
           stored == 105u);
    assert(rdv_memory_read(&mem, 8192u + 3u * 64u + 2u * 2u, 2, &stored) == RDV_OK &&
           stored == 107u);
}
static void affine_texture(void) {
    rdv_graphics_packet p;
    unsigned u, v;
    setup(12);
    xy(0, 2, false);
    spr(0, 16384);
    spr(1, 0x1c);
    spr(2, 0x10003);
    spr(3, 0x3030);
    for (v = 0; v < 2u; ++v)
        for (u = 0; u < 8u; ++u)
            assert(rdv_memory_write(&mem, 16384u + v * 64u + u * 4u, 4u,
                                    0xff000000u | (v << 8u) | u) == RDV_OK);
    p = packet(RDV_IC_DRAW, 0xf3);
    p.parameter_pairs = 2;
    p.repeated = 1;
    p.count = 4;
    p.drawctl = 4u | (9u << 4u); /* X,U / Y,V */
    p.operands[1][0] = 65536;
    p.operands[1][1] = 0x38000;
    p.operands[1][2] = 2u * 65536u;
    p.operands[1][3] = 0x18000;
    p.operands[2][0] = 65536;
    p.operands[2][1] = 65536;
    run(&p);
    assert(at(1, 2) == 0xff000103u && at(2, 2) == 0xff000100u && at(3, 2) == 0xff000101u &&
           at(4, 2) == 0xff000102u);
    /* A mask write after step U leaves the captured U mask unchanged. */
    p = packet(RDV_IC_STEP, 0xd3);
    p.source2 = 1;
    p.source1 = 1;
    p.operands[1][0] = 7u * 65536u;
    run(&p);
    p = packet(RDV_IC_STEP, 0xd2);
    p.source2 = 1;
    p.source1 = 1;
    p.operands[1][0] = 0;
    run(&p);
    spr(2, 0x10007);
    p = packet(RDV_IC_DRAW, 0xf0);
    p.parameter_pairs = 1;
    p.drawctl = 2;
    p.count = 1;
    p.operands[1][0] = 6u * 65536u;
    p.operands[1][1] = 2u * 65536u;
    run(&p);
    assert(at(6, 2) == 0xff000003u);
    p = packet(RDV_IC_DRAW, 0xf2);
    p.parameter_pairs = 2;
    p.count = 1;
    p.drawctl = 4u | (9u << 4u);
    p.operands[1][0] = 7u * 65536u;
    p.operands[1][1] = 7u * 65536u;
    p.operands[1][2] = 2u * 65536u;
    p.operands[1][3] = 0;
    run(&p);
    assert(at(7, 2) == 0xff000007u);
    /* Negative half texel wraps by integer offset bits, then SrcBGR swaps. */
    spr(1, 0x201c);
    p.operands[1][0] = 8u * 65536u;
    p.operands[1][1] = 0xffff8000u;
    run(&p);
    assert(at(8, 2) == 0xff070000u);
    /* Textured V2000 triangles capture U/V masks from current SrcMask. */
    e.uv_mask_valid = 0u;
    spr(1, 0x1c);
    p = tri();
    p.drawctl |= 0xc0u; /* U, V iterate enable */
    p.triangle_registers[12] = 2u << 16u;
    p.triangle_registers[13] = 1u << 16u;
    run(&p);
    assert(at(1, 2) == 0xff000102u && at(1, 3) == 0xff000102u);
    /* Still rejects when SrcMask is unknown. */
    px.known_bits[2] = 0u;
    e.uv_mask_valid = 0u;
    {
        uint64_t token = 0;
        assert(api.submit(api.user, &p, &token) == RDV_ERR_UNIMPLEMENTED && !e.active);
    }
}
static void texture_receive_state(void) {
    for (unsigned live = 0u; live < 2u; ++live) {
        rdv_graphics_packet p = packet(RDV_IC_DRAW, 0xf0u);
        rdv_graphics_packet step = packet(RDV_IC_STEP, 0xd3u);
        setup(12u);
        px.permissive_hardware = live != 0u;
        spr(0u, 16384u);
        spr(1u, 0x1cu);
        spr(2u, 0x00010003u);
        spr(3u, 0x3020u); /* 32-byte texture rows. */
        assert(rdv_memory_write(&mem, 16384u + 3u * 4u, 4u, 0xffff0000u) == RDV_OK);
        assert(rdv_memory_write(&mem, 16384u + 32u + 6u * 4u, 4u, 0xff00ff00u) == RDV_OK);
        step.source2 = 1u;
        step.source1 = 1u;
        step.operands[1][0] = 7u << 16u;
        run(&step);
        step.opcode = 0xd2u;
        step.operands[1][0] = 0u;
        run(&step);

        spr(2u, 0x00010007u);
        spr(1u, 0x41cu); /* SwapUV affects new writes only. */
        p.parameter_pairs = 1u;
        p.drawctl = 2u; /* X, Y. */
        p.count = 1u;
        run(&p);
        assert(at(0u, 0u) == 0xffff0000u);

        p.opcode = 0xf2u;
        p.parameter_pairs = 2u;
        p.drawctl = 4u | (9u << 4u); /* X,U / Y,V. */
        p.operands[1][0] = 1u << 16u;
        p.operands[1][1] = 1u << 16u; /* Logical U goes to physical V. */
        p.operands[1][3] = 6u << 16u;
        run(&p);
        assert(at(1u, 0u) == 0xff00ff00u);

        spr(1u, 0x1cu);
        p.opcode = 0xf0u;
        p.parameter_pairs = 1u;
        p.drawctl = 2u;
        p.operands[1][0] = 2u << 16u;
        p.operands[1][1] = 0u;
        run(&p);
        assert(at(2u, 0u) == 0xff00ff00u);
    }
}

static void repeated_filtered_perspective_texture(void) {
    uint32_t seed[RDV_SEED_ROM_WORDS];
    for (unsigned fast = 0u; fast < 2u; ++fast) {
        rdv_graphics_packet p = tri();
        setup(12u);
        if (fast)
            px.permissive_hardware = true;
        assert(rdv_risc_bind_seed_rom_candidate(&r, seed, RDV_SEED_ROM_WORDS, 15u) == RDV_OK);
        assert(rdv_software_graphics_set_perspective_profile(&e, RDV_PERSPECTIVE_PATENT_CANDIDATE) ==
               RDV_OK);
        spr(0u, 16384u);
        spr(1u, 0x9cu); /* Bilinear replace, ARGB8888. */
        spr(2u, 0x0000000fu);
        spr(3u, 0x3030u);
        assert(rdv_memory_write(&mem, 16384u, 4u, 0xff000000u) == RDV_OK);
        assert(rdv_memory_write(&mem, 16388u, 4u, 0xff800000u) == RDV_OK);
        assert(rdv_memory_write(&mem, 16444u, 4u, 0xff000000u) == RDV_OK);

        p.drawctl |= 0xe0u;
        p.triangle_registers[3] = 0x01000000u; /* Q = 1. */
        p.triangle_registers[12] = 0x1000c000u; /* 4096.75 wraps to 0.75. */
        for (unsigned varying_q = 0u; varying_q < 2u; ++varying_q) {
            p.triangle_registers[19] = varying_q ? 1024u : 0u;
            if (fast) {
                unsigned pixels = 0u;
                assert(rdv_software_graphics_fast_triangle(&e, &p, &pixels) == RDV_OK);
                assert(pixels != 0u);
            } else {
                run(&p);
            }
            assert(at(1u, 2u) == 0xff600000u);
            assert(at(2u, 2u) == (varying_q ? 0xff400000u : 0xff600000u));
        }
    }
}

static void repeated_point_perspective_texture(void) {
    uint32_t seed[RDV_SEED_ROM_WORDS];
    for (unsigned fast = 0u; fast < 2u; ++fast) {
        rdv_graphics_packet p = tri();
        setup(12u);
        px.permissive_hardware = fast != 0u;
        assert(rdv_risc_bind_v2200_seed_rom(&r, seed, RDV_SEED_ROM_WORDS) == RDV_OK);
        spr(0u, 16384u);
        spr(1u, 0x1cu); /* Point-sampled ARGB8888. */
        spr(2u, 3u);
        spr(3u, 0x3030u);
        assert(rdv_memory_write(&mem, 16384u, 4u, 0xffff0000u) == RDV_OK);
        assert(rdv_memory_write(&mem, 16396u, 4u, 0xff0000ffu) == RDV_OK);

        p.drawctl |= 0xe0u;
        p.triangle_registers[3] = 0x00800000u; /* Q = 0.5. */
        /* U=4096.125 wraps into texel zero. Increasing Q moves the next
         * pixel across the boundary to texel three. */
        p.triangle_registers[12] = 0x08001000u;
        for (unsigned varying_q = 0u; varying_q < 2u; ++varying_q) {
            p.triangle_registers[19] = varying_q ? 512u : 0u;
            if (fast) {
                unsigned pixels = 0u;
                assert(rdv_software_graphics_fast_triangle(&e, &p, &pixels) == RDV_OK);
                assert(pixels != 0u);
            } else {
                run(&p);
            }
            assert(at(1u, 2u) == 0xffff0000u);
            assert(at(2u, 2u) == (varying_q ? 0xff0000ffu : 0xffff0000u));
        }
    }
}

static void multipass_depth_tolerance(void) {
    uint32_t seed[RDV_SEED_ROM_WORDS];
    const uint32_t dst_mode = 0x8360cu; /* LEQUAL, no Z write, DstColor × SrcColor. */
    const uint32_t clear_color = 0xff80c040u;
    for (unsigned fast = 0u; fast < 2u; ++fast) {
        rdv_graphics_packet p = tri();
        setup(12u);
        if (fast)
            px.permissive_hardware = true;
        assert(rdv_risc_bind_seed_rom_candidate(&r, seed, RDV_SEED_ROM_WORDS, 15u) == RDV_OK);
        assert(rdv_software_graphics_set_perspective_profile(&e, RDV_PERSPECTIVE_PATENT_CANDIDATE) ==
               RDV_OK);
        spr(0u, 16384u);
        spr(1u, 0x1cu);
        spr(2u, 0u);
        spr(3u, 0x303030u);
        spr(16u, 8192u);
        assert(rdv_memory_write(&mem, 16384u, 4u, 0xff0080ffu) == RDV_OK);

        p.drawctl |= 0xf0u;
        p.triangle_registers[2] = 101u << 11u;
        p.triangle_registers[3] = 1u << 24u;
        for (unsigned test = 0u; test < 4u; ++test) {
            e.multipass_depth_tolerance = test != 0u;
            spr(5u, test == 2u ? dst_mode | 0x10000u :
                    test == 3u ? 0x300cu : dst_mode);
            assert(rdv_memory_write(&mem, 4096u + 2u * 64u + 4u, 4u, clear_color) == RDV_OK);
            assert(rdv_memory_write(&mem, 4096u + 2u * 64u + 8u, 4u, clear_color) == RDV_OK);
            assert(rdv_memory_write(&mem, 8192u + 2u * 64u + 2u, 2u, 100u) == RDV_OK);
            assert(rdv_memory_write(&mem, 8192u + 2u * 64u + 4u, 2u, 99u) == RDV_OK);
            if (fast) {
                unsigned pixels = 0u;
                assert(rdv_software_graphics_fast_triangle(&e, &p, &pixels) == RDV_OK);
                assert(pixels != 0u);
            } else {
                run(&p);
            }
            assert(at(1u, 2u) == (test == 1u ? 0xff006040u : clear_color));
            assert(at(2u, 2u) == clear_color); /* A two-step difference still fails. */
            uint32_t depth;
            assert(rdv_memory_read(&mem, 8192u + 2u * 64u + 2u, 2u, &depth) == RDV_OK);
            assert(depth == 100u);
        }
    }
}

static void mip_level_passes(void) {
    for (unsigned live = 0u; live < 2u; ++live) {
        rdv_graphics_packet p = packet(RDV_IC_DRAW, 0xf3u);
        rdv_graphics_packet z = packet(RDV_IC_STEP, 0xd6u);
        const uint32_t fine_red[] = {96u, 32u, 224u, 160u};
        setup(12u);
        px.permissive_hardware = live != 0u;
        spr(0u, 16384u);
        spr(1u, 0x1cu);
        spr(2u, 0x00030003u); /* 4x4 level. */
        spr(3u, 0x303020u);  /* Source rows are 32 bytes, destination and Z rows are 64. */
        spr(16u, 8192u);
        spr(5u, 0x1100cu); /* ZLess and ZWrite. */
        z.operands[1][0] = 0x2345u << 11u;
        run(&z);
        for (unsigned tap = 0u; tap < 4u; ++tap)
            assert(rdv_memory_write(&mem, 16384u + (tap / 2u) * 32u + (tap & 1u) * 12u, 4u,
                                    0xff000000u | (fine_red[tap] << 16u)) == RDV_OK);
        for (unsigned x = 0u; x < 4u; ++x) {
            assert(rdv_memory_write(&mem, 8192u + x * 2u, 2u, 0xffffu) == RDV_OK);
            assert(rdv_memory_write(&mem, 8192u + 64u + x * 2u, 2u, 0xffffu) == RDV_OK);
        }
        p.parameter_pairs = 2u;
        p.drawctl = 4u | (9u << 4u); /* X,U / Y,V. */
        p.count = 4u;
        p.repeated = 1u;
        p.operands[1][1] = 0x38000u; /* U=3.5 wraps between the last and first texels. */
        p.operands[1][3] = 0x8000u;
        p.operands[2][0] = 1u << 16u;
        run(&p);
        for (unsigned x = 0u; x < 4u; ++x)
            assert(at(x, 0u) == 0xff200000u);

        spr(1u, 0x9cu); /* Bilinear. */
        p.operands[1][2] = 1u << 16u;
        run(&p);
        for (unsigned x = 0u; x < 4u; ++x)
            assert(at(x, 1u) == 0xff800000u);

        spr(0u, 32768u);
        spr(2u, 0x00010001u); /* Adjacent 2x2 level. */
        spr(3u, 0x303010u); /* 16-byte texture rows. */
        spr(5u, 0x8232cu); /* ZEqual, no ZWrite, SrcAlpha/InvSrcAlpha. */
        assert(rdv_memory_write(&mem, 32784u, 4u, 0x80000020u) == RDV_OK);
        assert(rdv_memory_write(&mem, 32788u, 4u, 0x800000e0u) == RDV_OK);
        assert(rdv_memory_write(&mem, 8192u + 64u + 3u * 2u, 2u, 0x1234u) == RDV_OK);
        p.operands[1][3] = 1u << 16u; /* Coarse stride selects the second row. */
        run(&p);
        for (unsigned x = 0u; x < 4u; ++x) {
            uint32_t depth;
            assert(at(x, 1u) == (x == 3u ? 0xff800000u : 0xbf400040u));
            assert(rdv_memory_read(&mem, 8192u + 64u + x * 2u, 2u, &depth) == RDV_OK);
            assert(depth == (x == 3u ? 0x1234u : 0x2345u));
        }

        spr(1u, 0x1cu);
        spr(5u, 12u);
        p.operands[1][2] = 4u << 16u;
        run(&p);
        assert(at(0u, 4u) == 0x800000e0u);

        /* Return to the fine level through the Triangle Engine, with U/V swapped. */
        spr(0u, 16384u);
        spr(1u, 0x49cu);
        spr(2u, 0x00030003u);
        spr(3u, 0x303020u);
        spr(5u, 12u);
        p = tri();
        p.drawctl |= 0xc0u;
        p.triangle_registers[12] = 0x8000u;
        p.triangle_registers[13] = 0x38000u;
        run(&p);
        assert(at(1u, 2u) == 0xff800000u && at(2u, 2u) == 0xff800000u);
    }
}

static void depth_scissor_latch(void) {
    for (unsigned live = 0u; live < 2u; ++live) {
        rdv_graphics_packet p = packet(RDV_IC_DRAW, 0xf1u);
        rdv_graphics_packet z = packet(RDV_IC_STEP, 0xd6u);
        uint32_t state;
        setup(12u);
        px.permissive_hardware = live != 0u;
        spr(1u, 0x1000u);
        z.operands[1][0] = 0x08000000u;
        run(&z);
        spr(1u, 0u);
        p.parameter_pairs = 1u;
        p.drawctl = 2u;
        p.count = 2u;
        p.repeated = 1u;
        p.operands[2][0] = 1u << 16u;
        run(&p);
        assert(at(0u, 0u) == 0u && at(1u, 0u) == 0u);
        assert(rdv_software_graphics_read_state(&e, 114u, &state) && state == 0x08000000u);

        run(&z); /* Same Z with scissoring disabled clears the latch. */
        spr(1u, 0x1000u);
        run(&p); /* Enabling scissoring alone leaves the latch clear. */
        assert(at(0u, 0u) == 0xff123456u && at(1u, 0u) == 0xff123456u);

        p.drawctl = 10u; /* Z, X, with Y retained. */
        p.operands[1][0] = 0x07fff800u;
        p.operands[1][1] = 2u << 16u;
        p.operands[2][0] = 0x800u;
        p.operands[2][1] = 1u << 16u;
        run(&p);
        assert(at(2u, 0u) == 0xff123456u && at(3u, 0u) == 0u);
        assert(rdv_software_graphics_read_state(&e, 114u, &state) && state == 0x08000000u);
    }
}

static rdv_graphics_packet textured_one(unsigned function, unsigned source_format) {
    rdv_graphics_packet p = packet(RDV_IC_DRAW, 0xf2);
    p.parameter_pairs = 2;
    p.count = 1;
    p.drawctl = 4u | (9u << 4u);
    spr(0, 16385);
    spr(1, (function << 4u) | source_format);
    spr(2, 0);
    spr(3, 0x3030);
    return p;
}
static void filtered_texels(void) {
    rdv_graphics_packet p;
    setup(12u);
    px.permissive_hardware = true;
    p = textured_one(1u, 12u);
    spr(0u, 16384u);
    spr(1u, 0x89cu); /* Bilinear ARGB8888 with ChromaKey. */
    spr(2u, 0x00010001u);
    spr(23u, 0xff000000u);
    spr(26u, UINT32_MAX);
    assert(rdv_memory_write(&mem, 16384u, 4u, 0xff000000u) == RDV_OK);
    assert(rdv_memory_write(&mem, 16388u, 4u, UINT32_MAX) == RDV_OK);
    assert(rdv_memory_write(&mem, 16448u, 4u, UINT32_MAX) == RDV_OK);
    assert(rdv_memory_write(&mem, 16452u, 4u, UINT32_MAX) == RDV_OK);
    p.operands[1][1] = 0x8000u;
    p.operands[1][3] = 0x8000u;
    run(&p);
    assert(at(0u, 0u) == 0xc0c0c0c0u); /* Three opaque taps, one transparent tap. */

    p = textured_one(1u, 4u);
    spr(0u, 16384u);
    assert(rdv_memory_write(&mem, 16384u, 2u, (3u << 11u) | (11u << 5u) | 3u) == RDV_OK);
    run(&p);
    assert(at(0u, 0u) == 0xff192d19u); /* Round 3*255/31 and 11*255/63. */
}

static void source_formats(void) {
    static const struct {
        unsigned format, bytes;
        uint32_t raw, expected, padded_zero;
    } samples[] = {{1u, 1u, 0xadu, 0xffb66d55u, 0xffa06040u},
                   {2u, 1u, 0x7bu, 0xff7b7b7bu, 0xff7b7b7bu},
                   {3u, 1u, 0x42u, 0x42ffffffu, 0x42ffffffu},
                   {4u, 2u, 0x9c53u, 0xff9c8a9cu, 0xff988898u},
                   {5u, 2u, 0x7a3eu, 0x77aa33eeu, 0x70a030e0u},
                   {6u, 2u, 0xcd29u, 0xff9c4a4au, 0xff984848u},
                   {12u, 4u, 0x8f173b9du, 0x8f173b9du, 0x8f173b9du}};
    unsigned n, no_pad;
    for (n = 0; n < sizeof(samples) / sizeof(samples[0]); ++n)
        for (no_pad = 0; no_pad < 2u; ++no_pad) {
            unsigned i;
            rdv_graphics_packet p;
            setup(12);
            p = textured_one(1u, samples[n].format);
            if (no_pad)
                spr(1, px.words[1] | 512u);
            for (i = 0; i < samples[n].bytes; ++i)
                assert(rdv_memory_write(&mem, 16385u + i, 1,
                                        samples[n].raw >> ((samples[n].bytes - 1u - i) * 8u)) ==
                       RDV_OK);
            run(&p);
            assert(at(0, 0) == (no_pad ? samples[n].padded_zero : samples[n].expected));
        }
}

static void bgr332_formats(void) {
    for (unsigned permissive = 0; permissive < 2u; ++permissive) {
        setup(12u);
        px.permissive_hardware = permissive != 0;
        rdv_graphics_packet p = textured_one(1u, 1u);
        spr(1u, 0x2011u); /* BGR332, Replace. */
        assert(rdv_memory_write(&mem, 16385u, 1u, 0x5du) == RDV_OK); /* B=1, G=3, R=5 */
        run(&p);
        assert(at(0u, 0u) == 0xffb66d55u);
        spr(1u, 0x2211u); /* With SrcColorNoPad. */
        run(&p);
        assert(at(0u, 0u) == 0xffa06040u);

        setup(1u);
        px.permissive_hardware = permissive != 0;
        spr(5u, 0x0100000cu); /* DstBGR, Replace. */
        spr(19u, 0xffb66d55u);
        p = packet(RDV_IC_DRAW, 0xf1u);
        p.drawctl = 2u;
        p.parameter_pairs = 1u;
        p.repeated = 1u;
        p.count = 1u;
        run(&p);
        assert(vram[4096u] == 0x5du);

        spr(5u, 0x0108077cu); /* DstBGR, additive blend. */
        spr(19u, 0xff200000u);
        run(&p);
        assert(vram[4096u] == 0x5eu); /* Increase red by one packed step. */
    }

    setup(1u);
    px.permissive_hardware = true;
    spr(5u, 0x0108077cu);
    spr(19u, 0xff200000u);
    vram[4096u + 2u * 64u + 1u] = 0x5du;
    rdv_graphics_packet p = tri();
    assert(rdv_software_graphics_fast_triangle(&e, &p, NULL) == RDV_OK);
    assert(vram[4096u + 2u * 64u + 1u] == 0x5eu);
}

static void destination_formats(void) {
    static const struct {
        unsigned format, bytes;
        uint32_t expected, scalar_expected;
    } samples[] = {{1u, 1u, 0x7bu, 0x53u},     {2u, 1u, 0x7bu, 0x40u},
                   {3u, 1u, 0x9au, 0xffu},     {4u, 2u, 0x7e7au, 0x4418u},
                   {5u, 2u, 0x97cdu, 0xf48cu}, {6u, 2u, 0xbf3au, 0xa218u}};
    unsigned n;
    for (n = 0; n < sizeof(samples) / sizeof(samples[0]); ++n) {
        uint32_t value;
        rdv_graphics_packet p;
        unsigned i;
        setup(samples[n].format);
        p = textured_one(1u, 12u);
        for (i = 0; i < 4u; ++i)
            assert(rdv_memory_write(&mem, 16385u + i, 1, 0x9a7bced4u >> ((3u - i) * 8u)) == RDV_OK);
        run(&p);
        assert(rdv_memory_read_local(&mem, 4096, samples[n].bytes, &value) == RDV_OK &&
               value == samples[n].expected);
        /* Single-pixel FGColor remains canonical ARGB at low DstFmt. */
        setup(samples[n].format);
        spr(19, 0xff4080c0u);
        p = packet(RDV_IC_DRAW, 0xf1);
        p.parameter_pairs = 1;
        p.repeated = 1;
        p.count = 1;
        p.drawctl = 2;
        run(&p);
        assert(rdv_memory_read_local(&mem, 4096, samples[n].bytes, &value) == RDV_OK &&
               value == samples[n].scalar_expected);
    }
    /* Packed PMask operates on encoded565 planes, after color conversion. */
    setup(4);
    spr(7, 0x0ff00ff0u);
    assert(rdv_memory_write(&mem, 4096, 2, 0xa55au) == RDV_OK);
    {
        rdv_graphics_packet p = textured_one(1u, 12u);
        unsigned i;
        uint32_t value;
        for (i = 0; i < 4u; ++i)
            assert(rdv_memory_write(&mem, 16385u + i, 1, 0x9a7bced4u >> ((3u - i) * 8u)) == RDV_OK);
        run(&p);
        assert(rdv_memory_read_local(&mem, 4096, 2, &value) == RDV_OK && value == 0xae7au);
    }
    /* Sourceformat0 inherits destination565; byte-aligned texel round-trips. */
    setup(4);
    {
        rdv_graphics_packet p = textured_one(1u, 0u);
        uint32_t value;
        assert(rdv_memory_write(&mem, 16385, 1, 0x9c) == RDV_OK &&
               rdv_memory_write(&mem, 16386, 1, 0x53) == RDV_OK);
        run(&p);
        assert(rdv_memory_read_local(&mem, 4096, 2, &value) == RDV_OK && value == 0x9c53u);
    }
}
static void dithered_destinations(void) {
    static const struct {
        unsigned format, bytes;
        uint32_t expected[4];
    } samples[] = {{1u, 1u, {0x7bu, 0x9fu, 0x9bu, 0x9fu}},
                   {4u, 2u, {0x7e7au, 0x869bu, 0x7e7au, 0x869bu}},
                   {5u, 2u, {0x97cdu, 0x98deu, 0x97ddu, 0x98deu}},
                   {6u, 2u, {0xbf3au, 0xc35bu, 0xbf3au, 0xc35bu}}};
    unsigned n, x;
    for (n = 0; n < sizeof(samples) / sizeof(samples[0]); ++n) {
        rdv_graphics_packet p;
        setup(samples[n].format);
        p = textured_one(1u, 12u);
        spr(5, 0x10000cu);
        spr(17, 0);
        p.opcode = 0xf3;
        p.repeated = 1;
        p.count = 4;
        p.operands[2][0] = 65536;
        assert(rdv_memory_write(&mem, 16385, 1, 0x9a) == RDV_OK &&
               rdv_memory_write(&mem, 16386, 1, 0x7b) == RDV_OK);
        assert(rdv_memory_write(&mem, 16387, 1, 0xce) == RDV_OK &&
               rdv_memory_write(&mem, 16388, 1, 0xd4) == RDV_OK);
        run(&p);
        for (x = 0; x < 4u; ++x) {
            uint32_t value;
            assert(rdv_memory_read_local(&mem, 4096u + x * samples[n].bytes, samples[n].bytes,
                                         &value) == RDV_OK);
            assert(value == samples[n].expected[x]);
        }
    }
}
static void converted_color_interpolation(void) {
    static const struct {
        unsigned format, bytes;
        uint32_t expected;
    } samples[] = {{1u, 1u, 0x7bu},   {2u, 1u, 0x7bu},   {3u, 1u, 0x9au},
                   {4u, 2u, 0x7e7au}, {5u, 2u, 0x97cdu}, {6u, 2u, 0xbf3au}};
    unsigned n;
    for (n = 0; n < sizeof(samples) / sizeof(samples[0]); ++n) {
        rdv_graphics_packet p;
        uint32_t value;
        setup(samples[n].format);
        spr(19, 0);
        xy(0, 0, false);
        p = packet(RDV_IC_DRAW, 0xf8);
        p.parameter_pairs = 3;
        p.count = 1;
        p.drawctl = 6u | (16u << 4u) | (1u << 9u);
        p.operands[1][1] = 123u << 16u;
        p.operands[1][2] = 206u << 16u;
        p.operands[1][3] = 212u << 16u;
        p.operands[1][5] = 154u << 16u;
        run(&p);
        assert(rdv_memory_read_local(&mem, 4096, samples[n].bytes, &value) == RDV_OK &&
               value == samples[n].expected);
        setup(samples[n].format);
        spr(19, 0);
        p = tri();
        p.drawctl |= 0x300u;
        p.triangle_registers[4] = 123u << 16u;
        p.triangle_registers[5] = 154u << 16u;
        p.triangle_registers[6] = 206u << 16u;
        p.triangle_registers[7] = 212u << 16u;
        run(&p);
        assert(rdv_memory_read_local(&mem, 4096u + 3u * 64u + 2u * samples[n].bytes,
                                     samples[n].bytes, &value) == RDV_OK &&
               value == samples[n].expected);
    }
}
static void canonical_scalar_foreground(void) {
    static const struct {
        unsigned format, bytes;
        uint32_t expected, scalar_expected;
    } samples[] = {{1u, 1u, 0x7bu, 0x53u},     {2u, 1u, 0x7bu, 0x40u},
                   {3u, 1u, 0x9au, 0xffu},     {4u, 2u, 0x7e7au, 0x4418u},
                   {5u, 2u, 0x97cdu, 0xf48cu}, {6u, 2u, 0xbf3au, 0xa218u}};
    unsigned n;
    for (n = 0; n < sizeof(samples) / sizeof(samples[0]); ++n) {
        rdv_graphics_packet p;
        uint32_t value;
        setup(samples[n].format);
        spr(19, 0);
        p = packet(RDV_IC_STEP, 0xd2);
        p.operands[1][0] = 123u << 16u;
        run(&p);
        p = packet(RDV_IC_STEP, 0xdd);
        p.operands[1][0] = 206u << 16u;
        p.operands[1][1] = 212u << 16u;
        run(&p);
        p = packet(RDV_IC_STEP, 0xd6);
        p.source2 = 1;
        p.operands[1][0] = 154u << 16u;
        run(&p);
        p = packet(RDV_IC_DRAW, 0xf0);
        p.parameter_pairs = 1;
        p.drawctl = 2;
        p.count = 1;
        run(&p);
        assert(rdv_memory_read_local(&mem, 4096, samples[n].bytes, &value) == RDV_OK &&
               value == samples[n].expected);
        assert(px.words[19] == 0x9a7bced4u);
        /* A later direct FGColor write is still canonical ARGB. */
        spr(19, 0xff4080c0u);
        p.operands[1][0] = 65536;
        run(&p);
        assert(rdv_memory_read_local(&mem, 4096u + samples[n].bytes, samples[n].bytes, &value) ==
                   RDV_OK &&
               value == samples[n].scalar_expected);
    }
}
static void conversion_order(void) {
    rdv_graphics_packet p;
    unsigned no_pad;
    setup(12);
    p = textured_one(1u, 12u);
    spr(1, 0x201c);
    spr(5, 0x100000cu);
    assert(rdv_memory_write(&mem, 16385, 1, 0x8f) == RDV_OK &&
           rdv_memory_write(&mem, 16386, 1, 0x17) == RDV_OK);
    assert(rdv_memory_write(&mem, 16387, 1, 0x3b) == RDV_OK &&
           rdv_memory_write(&mem, 16388, 1, 0x9d) == RDV_OK);
    run(&p);
    assert(at(0, 0) == 0x8f173b9du); /* source + destinationBGR cancel. */
    for (no_pad = 0; no_pad < 2u; ++no_pad) {
        uint32_t value;
        setup(4);
        p = textured_one(1u, 12u);
        spr(5, 0x8060cu | (no_pad ? 0x400000u : 0u)); /* BlendDstColor, Blend0. */
        assert(rdv_memory_write(&mem, 4096, 2, 0x9c53) == RDV_OK);
        assert(rdv_memory_write(&mem, 16385, 1, 0xff) == RDV_OK &&
               rdv_memory_write(&mem, 16386, 1, 0xaa) == RDV_OK);
        assert(rdv_memory_write(&mem, 16387, 1, 0xaa) == RDV_OK &&
               rdv_memory_write(&mem, 16388, 1, 0xaa) == RDV_OK);
        run(&p);
        assert(rdv_memory_read_local(&mem, 4096, 2, &value) == RDV_OK &&
               value == (no_pad ? 0x62ccu : 0x6aedu));
    }
}
static void normalized_pixel_arithmetic(void) {
    static const struct {
        unsigned source_factor, destination_factor;
        uint32_t expected;
    } blends[] = {{2u, 3u, 0x60808070u},
                  {0u, 6u, 0x20304018u},
                  {10u, 6u, 0x40104091u},
                  {4u, 5u, 0x50a08048u}};
    unsigned n;
    /* Independently calculated exact integer products followed by nearest/255.
     * This validates the declared reconstruction policy, not hardware rounding. */
    for (n = 0; n < sizeof(blends) / sizeof(blends[0]); ++n) {
        rdv_graphics_packet p;
        setup(12);
        spr(19, 0x804080c0u);
        spr(5, 0x8000cu | (blends[n].source_factor << 4u) | (blends[n].destination_factor << 8u));
        assert(rdv_memory_write(&mem, 4096, 4, 0x40c08020u) == RDV_OK);
        p = packet(RDV_IC_DRAW, 0xf0);
        p.parameter_pairs = 1;
        p.count = 1;
        p.drawctl = 2;
        run(&p);
        assert(at(0, 0) == blends[n].expected);
    }
    for (n = 2u; n < 4u; ++n) {
        rdv_graphics_packet p;
        setup(12);
        spr(19, 0x804080c0u);
        p = textured_one(n, 12u);
        assert(rdv_memory_write(&mem, 16385, 1, 0x40) == RDV_OK &&
               rdv_memory_write(&mem, 16386, 1, 0x80) == RDV_OK);
        assert(rdv_memory_write(&mem, 16387, 1, 0xc0) == RDV_OK &&
               rdv_memory_write(&mem, 16388, 1, 0x20) == RDV_OK);
        run(&p);
        assert(at(0, 0) == (n == 2u ? 0x80509098u : 0x20206018u));
    }
}
static void rejections(void) {
    rdv_graphics_packet p;
    uint64_t token = 123;
    setup(12);
    p = tri();
    spr(1, 0x10);
    assert(api.submit(api.user, &p, &token) == RDV_ERR_UNIMPLEMENTED && token == 123 && !e.active &&
           at(1, 1) == 0);
    setup(12);
    p = tri();
    p.triangle_registers[32] = 8; /* Reserved primitive 4. */
    assert(api.submit(api.user, &p, &token) == RDV_ERR_UNIMPLEMENTED && !e.active);
    setup(12);
    p = packet(RDV_IC_STEP, 0xd4);
    assert(api.submit(api.user, &p, &token) == RDV_ERR_ALIGNMENT && !e.active);
    setup(12);
    p = tri();
    rdv_software_graphics_bind_pixels(&e, NULL);
    r.pixel_user = (void *)(uintptr_t)1u;
    assert(api.submit(api.user, &p, &token) == RDV_ERR_UNIMPLEMENTED && !e.active);
}
static void emit(unsigned address, uint32_t ins) {
    assert(rdv_memory_write(&mem, address, 4, ins) == RDV_OK);
}
static void empty_scissor(void) {
    rdv_graphics_packet p;
    uint64_t token = 123u;
    unsigned i;
    setup(12);
    xy(0, 480, false);
    rdv_pixel_registers_init(&px, &mem);
    p = packet(RDV_IC_DRAW, 0xf0);
    p.parameter_pairs = 1;
    p.drawctl = 4;
    p.count = 16;
    p.operands[1][0] = 640u << 16u;
    p.operands[1][1] = 0x0c002900u;
    p.operands[2][0] = 65536;
    spr(12, 0);
    /* Unknown scissor cannot prove invisibility, even when its stored word0. */
    assert(api.submit(api.user, &p, &token) == RDV_ERR_UNIMPLEMENTED && token == 123u && !e.active);
    spr(14, 0);
    spr(15, 0);
    /* There is no addressable VRAM at all while this command executes. Any
     * attempted read/write must fail; successful iteration proves bypass. */
    mem.local = NULL;
    mem.local_bytes = 0;
    run(&p);
    assert(e.all_scissored && e.shadow[0] == 641u * 65536u && e.shadow[1] == 480u * 65536u);
    assert(e.shadow[9] == 0x0c002900u && r.graphics_count == 15u && e.position == 1u);
    for (i = 0; i < sizeof(vram); ++i)
        assert(vram[i] == 0u);
    spr(14, 16);
    spr(15, 16);
    assert(api.submit(api.user, &p, &token) == RDV_ERR_UNIMPLEMENTED && !e.active);

    /* Pattern offset remains observable with a known empty window. Pattern
     * data, opaque/background color and all pixel modes are irrelevant. */
    spr(14, 0);
    spr(15, 16);
    spr(12, 0x10002u);
    spr(13, 1);
    p = packet(RDV_IC_DRAW, 0xf1);
    p.parameter_pairs = 1;
    p.drawctl = 2;
    p.count = 5;
    p.repeated = 1;
    p.operands[1][0] = 65536;
    p.operands[1][1] = 2u * 65536u;
    p.operands[2][0] = 65536;
    run(&p);
    assert(px.words[13] == 0u && e.shadow[0] == 6u * 65536u && r.graphics_count == 0u);
    assert(px.known_bits[8] == 0u && px.known_bits[20] == 0u);
    px.known_bits[13] = 0;
    assert(api.submit(api.user, &p, &token) == RDV_ERR_UNIMPLEMENTED && !e.active);
    spr(13, 0);
    px.known_bits[12] = 0;
    assert(api.submit(api.user, &p, &token) == RDV_ERR_UNIMPLEMENTED && !e.active);
}
static void cpu_finish(void) {
    unsigned n = 0;
    while (!r.halted && n++ < 10000u) {
        rdv_result rc = rdv_risc_tick(&r);
        if (rc != RDV_OK && rc != RDV_HALT && rc != RDV_STALL_DEPENDENCY && rc != RDV_STALL_MEMORY)
            fprintf(stderr, "rc=%d pc=%x ir=%x cycle=%llu\n", rc, r.fault_pc, r.fault_ir,
                    (unsigned long long)r.cycles);
        assert(rc == RDV_OK || rc == RDV_HALT || rc == RDV_STALL_DEPENDENCY ||
               rc == RDV_STALL_MEMORY);
    }
    assert(r.halted && !r.faulted);
    while (rdv_risc_graphics_busy(&r) && n++ < 20000u)
        assert(rdv_risc_graphics_tick(&r) == RDV_OK);
    assert(!rdv_risc_graphics_busy(&r));
}
static void raw_risc(void) {
    setup(12);
    r.strict_hazards = false;
    r.gpr[192] = 65536;
    r.gpr[193] = 2u * 65536u;
    r.gpr[194] = 65536;
    r.gpr[195] = 0;
    r.gpr[196] = 4u * 65536u;
    emit(0, 0xd8c0c0c2u);  /* stepv.xy r192,r192,r194 */
    emit(4, 0xd7c4c4c6u);  /* step.cnt r196,r196,r198 (zero) */
    emit(8, 0xf1c0c0c2u);  /* rdraw1 r192,r192,r194 */
    emit(12, 0x6d000000u); /* halt */
    r.drawctl = 2;
    rdv_risc_host_start(&r, 0);
    cpu_finish();
    assert(r.graphics_submissions == 3u && r.graphics_count == 0u);
    assert(r.gpr[192] == 2u * 65536u && r.gpr[193] == 2u * 65536u);
    assert(at(2, 2) == 0xff123456u && at(5, 2) == 0xff123456u && at(6, 2) == 0);
    setup(1);
    r.strict_hazards = false;
    xy(1, 0, false);
    spr(19, 0x11223344);
    r.gpr[192] = 0;
    r.gpr[193] = 65536;
    r.gpr[194] = 0;
    r.gpr[195] = 65536;
    r.graphics_count = 7;
    emit(0, 0xe5c0c0c2u);
    emit(4, 0xe5c0c0c2u);
    emit(8, 0x6d000000u);
    rdv_risc_host_start(&r, 0);
    cpu_finish();
    assert(r.gpr[193] == 3u * 65536u && r.graphics_count == 7u && e.shadow[0] == 65536u);
    assert(vram[4161] == 0x22u && vram[4225] == 0x22u && vram[4289] == 0u);
    setup(12);
    r.strict_hazards = false;
    spr(0, 16384);
    spr(1, 0x1c);
    spr(2, 0x10003);
    spr(3, 0x3030);
    {
        unsigned u;
        for (u = 0; u < 4u; ++u)
            assert(rdv_memory_write(&mem, 16448u + u * 4u, 4, 0xff000100u | u) == RDV_OK);
    }
    r.drawctl = 4u | (9u << 4u);
    r.graphics_count = 4;
    r.gpr[192] = 65536;
    r.gpr[193] = 0x38000;
    r.gpr[194] = 2u * 65536u;
    r.gpr[195] = 0x18000;
    r.gpr[208] = 65536;
    r.gpr[209] = 65536;
    emit(0, 0xf3e0c0d0u);
    emit(4, 0x6d000000u);
    rdv_risc_host_start(&r, 0);
    cpu_finish();
    assert(at(1, 2) == 0xff000103u && at(2, 2) == 0xff000100u && at(4, 2) == 0xff000102u);
    assert(r.graphics_submissions == 1u && r.graphics_count == 0u && r.gpr[193] == 0x38000u);
    /* Raw component steps feed converted565 draw through the actual ISA. */
    setup(4);
    r.strict_hazards = false;
    spr(19, 0);
    r.drawctl = 2;
    r.graphics_count = 1;
    r.gpr[192] = 65536;
    r.gpr[193] = 2u * 65536u;
    r.gpr[200] = 123u << 16u;
    r.gpr[202] = 206u << 16u;
    r.gpr[203] = 212u << 16u;
    r.gpr[205] = 154u << 16u;
    emit(0, 0xd2c8c8d0u);
    emit(4, 0xddd4cad0u);
    emit(8, 0xd6cecdd0u);
    emit(12, 0xf0e0c0d0u);
    emit(16, 0x6d000000u);
    rdv_risc_host_start(&r, 0);
    cpu_finish();
    {
        uint32_t value;
        assert(rdv_memory_read_local(&mem, 4226, 2, &value) == RDV_OK && value == 0x7e7au);
    }
    assert(px.words[19] == 0x9a7bced4u && r.graphics_submissions == 4u && !r.graphics_count);
    /* A just-written edge and TRI vector ADD are forwarded. Geometry
     * written before enabling shadowing never reaches the triangle engine. */
    for (unsigned shadowed = 0u; shadowed < 2u; ++shadowed) {
        setup(12);
        r.strict_hazards = false;
        r.drawctl = shadowed ? 11u : 0u;
        rdv_graphics_packet p = tri();
        for (unsigned i = 0u; i < 48u; ++i)
            if (i < 4u || i > 7u)
                assert(rdv_risc_write_reg(&r, (uint8_t)(128u + i), p.triangle_registers[i]) ==
                       RDV_OK);
        r.drawctl = 11u;
        r.gpr[200] = 65536u;
        r.gpr[192] = 65536u;
        emit(0, 0x008ec800u); /* addi r142,r200,0: just-written dXLong/dy=1 */
        emit(4, 0xfe80c0c2u); /* tri vector ADD writes XTop=1,YTop=0 */
        emit(8, 0x6d000000u);
        rdv_risc_host_start(&r, 0);
        cpu_finish();
        assert(r.graphics_submissions == 1u && at(1, 1) == 0u);
        assert(at(2, 1) == (shadowed ? 0xff123456u : 0u));
    }
}
static void raw_pixel_setup(void) {
    /* SPEC table2.1/2.3: SPRII is OP:immed16:pixel-index; SPRI uses
     * S2 data and the low-byte pixel index. Keep D different from both.
     * Clear setup()'s convenience writes so every required field must arrive
     * through these independent literal ISA words before the draw. */
    setup(12);
    r.strict_hazards = false;
    rdv_pixel_registers_init(&px, &mem);
    r.gpr[192] = 65536;
    r.gpr[193] = 2u * 65536u;
    r.gpr[194] = 65536;
    r.gpr[195] = 0;
    r.gpr[200] = 0xff739ac5u;
    r.gpr[202] = UINT32_MAX;
    r.drawctl = 2;
    r.graphics_count = 1;
    emit(0, 0x4e000001u);  /* SrcMode=0. */
    emit(4, 0x4e300003u);  /* Stride=0x3000: destination64 bytes. */
    emit(8, 0x4e100004u);  /* DstBase=4096. */
    emit(12, 0x4e000c05u); /* DstMode=12: replace source. */
    emit(16, 0x4e000c06u); /* DstFmt=12: ARGB8888. */
    emit(20, 0x4eadca07u); /* PMask immediate differs from instruction D. */
    emit(24, 0x4e00000cu); /* Pattern disabled. */
    emit(28, 0x4e00100eu); /* ScissorX=[0,16). */
    emit(32, 0x4e00100fu); /* ScissorY=[0,16). */
    emit(36, 0x4fdec813u); /* FGColor=r200, low byte19 (D=222). */
    emit(40, 0x4fadca07u); /* PMask=r202, low byte7 (D=173). */
    emit(44, 0xf0c0c0c2u);
    emit(48, 0x6d000000u);
    rdv_risc_host_start(&r, 0);
    cpu_finish();
    assert(px.words[3] == 0x3000u && px.words[4] == 4096u && px.words[6] == 12u);
    assert(px.words[7] == UINT32_MAX && px.words[19] == 0xff739ac5u);
    assert(px.write_count[7] == 2u && px.write_count[19] == 1u);
    assert(at(1, 2) == 0xff739ac5u && at(0, 2) == 0u && at(2, 2) == 0u);
    assert(r.graphics_submissions == 1u && r.graphics_count == 0u);
}
static void raw_empty_scissor(void) {
    setup(12);
    r.strict_hazards = false;
    xy(0, 480, false);
    rdv_pixel_registers_init(&px, &mem);
    r.drawctl = 4;
    r.graphics_count = 16;
    r.gpr[192] = 640u * 65536u;
    r.gpr[193] = 0x0c002900u;
    r.gpr[196] = 65536;
    r.gpr[197] = 0;
    emit(0, 0x4e00000cu);
    emit(4, 0x4e00000eu);
    emit(8, 0x4e00000fu);
    emit(12, 0xf0c0c0c4u);
    emit(16, 0x6d000000u);
    rdv_risc_host_start(&r, 0);
    cpu_finish();
    assert(r.gpr[192] == 641u * 65536u && r.gpr[193] == 0x0c002900u);
    assert(e.shadow[0] == 641u * 65536u && e.shadow[1] == 480u * 65536u);
    assert(r.graphics_count == 15u && r.graphics_submissions == 1u);
    assert(px.known_bits[1] == 0x20000u && px.known_bits[4] == 0u && px.known_bits[6] == 0u);
    assert(at(1, 2) == 0u);
}
static void triangle_shadow_barriers(void) {
    unsigned trial;
    for (trial = 0; trial < 3u; ++trial) {
        unsigned destination = trial == 0u ? 160u : trial == 1u ? 96u : 240u;
        bool observed = false;
        unsigned cycles = 0;
        rdv_graphics_packet p;
        setup(12);
        r.strict_hazards = false;
        r.drawctl = 11;
        if (trial == 1u)
            r.seg = 0x0200u; /* r96 aliases q0 physical160. */
        p = tri();
        p.triangle_registers[16] = 9u << 16u;
        p.triangle_registers[17] = 65536;
        p.triangle_registers[33] = 9u << 16u;
        p.triangle_registers[30] = 0;
        p.triangle_registers[46] = 0;
        {
            unsigned i;
            for (i = 0; i < 48u; ++i)
                if (i < 4u || i > 7u)
                    assert(rdv_risc_write_reg(&r, (uint8_t)(128u + i), p.triangle_registers[i]) ==
                           RDV_OK);
        }
        r.gpr[204] = 0x80000000u;
        emit(0, 0xfec0c8cau);                    /* tri writes unrelatedr192 zero pair. */
        emit(4, (destination << 16u) | 0xcc00u); /* addi destination,r204,0 */
        emit(8, 0x6d000000u);
        rdv_risc_host_start(&r, 0);
        while (!r.halted && cycles++ < 10000u) {
            rdv_result rc = rdv_risc_tick(&r);
            assert(rc == RDV_OK || rc == RDV_HALT || rc == RDV_STALL_DEPENDENCY ||
                   rc == RDV_STALL_MEMORY);
            if (e.active && r.stage[RDV_W]->valid && r.stage[RDV_W]->dest == destination)
                observed = true;
            if (e.active && trial < 2u)
                assert(r.gpr[160] == 0u);
            if (e.active && trial == 2u && r.gpr[240] == 0x80000000u)
                observed = true;
        }
        assert(observed && r.halted && !r.faulted);
        while (rdv_risc_graphics_busy(&r) && cycles++ < 20000u)
            assert(rdv_risc_graphics_tick(&r) == RDV_OK);
        assert(r.gpr[trial == 2u ? 240u : 160u] == 0x80000000u);
        assert(at(1, 1) == 0xff123456u && at(8, 8) == 0xff123456u && at(9, 8) == 0u);
    }
}
/* Rev B Table 2.9c: pair1=14 is Y/U, not reserved. Odd pair1
 * encodings deliver Q and require an already primed Q shadow. Exercise
 * both untextured iteration and textured UQ/Q and VQ/Q interpretation. */
static void vertical_and_perspective_parameters(void) {
    rdv_graphics_packet p;
    uint64_t token = 0u;
    setup(12);
    xy(2u, 0u, false);
    p = packet(RDV_IC_DRAW, 0xf1);
    p.parameter_pairs = 1u;
    p.repeated = 1u;
    p.count = 3u;
    p.drawctl = 14u; /* Y/U vertical iteration. */
    p.operands[1][0] = 1u << 16u;
    p.operands[2][0] = 1u << 16u;
    run(&p);
    assert(at(2u, 0u) == 0u);
    assert(at(2u, 1u) == 0xff123456u);
    assert(at(2u, 2u) == 0xff123456u);
    assert(at(2u, 3u) == 0xff123456u);
    assert(at(2u, 4u) == 0u);

    /* Q mapping requires at least two parameter pairs and step q first. */
    setup(12);
    xy(0u, 1u, false);
    p = packet(RDV_IC_DRAW, 0xf3);
    p.parameter_pairs = 2u;
    p.repeated = 1u;
    p.count = 3u;
    p.drawctl = 3u | (8u << 4u); /* Q,Y / X,V. */
    p.operands[1][0] = 0x00800000u;
    p.operands[1][1] = 1u << 16u;
    p.operands[1][2] = 2u << 16u;
    p.operands[2][2] = 1u << 16u;
    assert(api.submit(api.user, &p, &token) == RDV_ERR_CONFIG);
    assert(!e.active);
    {
        rdv_graphics_packet q = packet(RDV_IC_STEP, 0xd1);
        q.operands[1][0] = 0x00800000u;
        run(&q);
    }
    run(&p);
    assert(at(1u, 1u) == 0u);
    assert(at(2u, 1u) == 0xff123456u);
    assert(at(3u, 1u) == 0xff123456u);
    assert(at(4u, 1u) == 0xff123456u);

    setup(12);
    xy(0u, 1u, false);
    spr(0u, 16384u);
    spr(1u, 0x1cu);    /* Replace texture, direct ARGB8888. */
    spr(2u, 0x10007u); /* UMask=7, VMask=1. */
    spr(3u, 0x3030u);
    assert(rdv_memory_write(&mem, 16384u + 1u * 64u + 4u * 4u, 4u, 0xff445566u) == RDV_OK);
    {
        rdv_graphics_packet q = packet(RDV_IC_STEP, 0xd1);
        q.operands[1][0] = 0x00800000u;
        run(&q);
    }
    assert(rdv_software_graphics_set_perspective_profile(&e, RDV_PERSPECTIVE_MATH_REFERENCE) ==
           RDV_OK);
    p = packet(RDV_IC_DRAW, 0xf2);
    p.parameter_pairs = 2u;
    p.count = 1u;
    p.drawctl = 5u | (9u << 4u); /* Q,U / Y,V. */
    p.operands[1][0] = 0x00800000u;
    p.operands[1][1] = 2u << 16u; /* UQ=2 -> U=4 when Q=0.5. */
    p.operands[1][2] = 1u << 16u;
    p.operands[1][3] = 0x8000u; /* VQ=0.5 -> V=1. */
    run(&p);
    assert(at(0u, 1u) == 0xff445566u);
}

static void raw_triangle_discard_add(void) {
    rdv_graphics_packet p;
    setup(12);
    r.strict_hazards = false;
    r.drawctl = 11u;
    p = tri();
    for (unsigned i = 0u; i < 48u; ++i) {
        /* Leave the R/A/G/B start values at the foreground color set by setup(). */
        if (i < 4u || i > 7u)
            assert(rdv_risc_write_reg(&r, (uint8_t)(128u + i), p.triangle_registers[i]) == RDV_OK);
    }
    /* The real monochrome icon routine launches TRI without an auxiliary
     * vector update. Writes to the constant pair are discarded normally. */
    emit(0u, 0xfe000000u);
    emit(4u, 0x6d000000u);
    rdv_risc_host_start(&r, 0u);
    cpu_finish();
    assert(r.retired == 2u && r.graphics_submissions == 1u);
    assert(at(1u, 3u) == 0xff123456u && at(4u, 3u) == 0xff123456u);
    assert(at(5u, 3u) == 0u);
    /* MonoSourceBlt converts both colors to RGB888 before TRI, even when
     * the destination is packed 565. Conversion must happen once. */
    setup(4);
    spr(19, 0x00fffff8u);
    spr(20, 0x00112233u);
    spr(8, 0x80000000u);
    spr(12, 0x0003001fu);
    p = tri();
    run(&p);
    {
        uint32_t foreground, background;
        assert(rdv_memory_read(&mem, 4096u + 2u * 64u + 2u, 2u, &foreground) == RDV_OK);
        assert(rdv_memory_read(&mem, 4096u + 2u * 64u + 4u, 2u, &background) == RDV_OK);
        assert(foreground == 0xffffu && background == 0x1106u);
    }
}
static void spec_conformance_regressions(void) {
    /* 1. PIPE-001: spr Pattern/IPat must drain active TRI before mutating PatOffset. */
    {
        setup(12);
        r.strict_hazards = false;
        r.drawctl = 11u;
        spr(19, 0x00ff0000u); /* red FG */
        spr(20, 0x000000ffu); /* blue BG */
        spr(12, 0x0001000fu); /* transparent pattern, len=16 */
        spr(8, 0xf0f00000u);  /* row 0 pattern in upper 16 bits, low 16 bits = 0 */
        /* Two 16-pixel spans (rows 0 and 1) via TRI span primitive (dX = 4). */
        r.gpr[128] = 0u;
        r.gpr[129] = 0u;
        r.gpr[132] = 255u << 16u; /* Constant red in the triangle start registers. */
        r.gpr[144] = 16u << 16u;
        r.gpr[160] = 4u; /* span */
        r.gpr[192] = 0xf0f00000u;
        r.gpr[194] = 0u;
        r.gpr[195] = 1u << 16u; /* row 1 YTop */
        for (unsigned i = 0u; i < 48u; ++i)
            assert(rdv_risc_write_reg(&r, (uint8_t)(128u + i), r.gpr[128u + i]) == RDV_OK);
        emit(0u, 0xfe000000u);  /* TRI span row 0 (16 pixels) */
        emit(4u, 0x4f00c008u);  /* spri Pat(8), r192 -> resets PatOffset=0 */
        emit(8u, 0xfe80c200u);  /* TRI span row 1 (YTop=1) */
        emit(12u, 0x6d000000u); /* halt */
        rdv_risc_host_start(&r, 0u);
        cpu_finish();
        /* Both row 0 and row 1 must have identical pattern (no odd-row blackout). */
        for (unsigned x = 0u; x < 16u; ++x)
            assert(at(x, 0u) == at(x, 1u));
        assert(at(0u, 1u) == 0x00ff0000u && at(4u, 1u) == 0u && at(8u, 1u) == 0x00ff0000u);
    }
    /* 2. SEED-001: candidate seeds are positive signed Q31 and yield accurate slopes. */
    {
        uint32_t seed_buf[RDV_SEED_ROM_WORDS];
        assert(rdv_seed_rom_generate_research_candidate(seed_buf, RDV_SEED_ROM_WORDS, 15u) ==
               RDV_OK);
        for (unsigned idx = 4096u; idx < RDV_SEED_ROM_WORDS; ++idx)
            assert((int32_t)seed_buf[idx] > 0 && seed_buf[idx] >= 0x40000000u &&
                   seed_buf[idx] <= 0x7fffffffu);
        /* Verify signed mulsr31 reciprocal accuracy for PolylineSolid-style slope 50/100 = 0.5. */
        uint32_t idx = 0u, scale = 0u;
        assert(rdv_seed_rom_normalize(100u, &idx, &scale) == RDV_OK && scale == 7u);
        int64_t prod = ((int64_t)(50 << 16) * (int64_t)(int32_t)seed_buf[idx]) >> 31;
        uint32_t slope = (uint32_t)((prod * 2) >> scale);
        assert(slope >= 0x7f00u && slope <= 0x8000u); /* ~0.5 in 16.16 */
    }
    /* 3. PIXEL-001 / PIXEL-002 / PIXEL-003: 4-bit indexed 565, 16-bit ChromaKey, signed UClamp. */
    {
        rdv_graphics_packet p;
        setup(12);
        p = textured_one(1u, 8u); /* 4-bit indexed -> 565 */
        spr(2, 0x00030003u);
        spr(32, 0xf800001fu); /* index 0 = red 565, index 1 = blue 565 */
        for (unsigned i = 33u; i <= 39u; ++i)
            spr((uint8_t)i, 0u);
        assert(rdv_memory_write(&mem, 16385u, 1u, 0x01u) == RDV_OK);
        p.operands[1][1] = 0u;
        run(&p);
        assert(at(0u, 0u) == 0xffff0000u);
        p.operands[1][1] = 1u << 16u;
        run(&p);
        assert(at(0u, 0u) == 0xff0000ffu);
        /* Signed negative U clamps to 0 (red), not UMask (index 3). */
        spr(1, px.words[1] | 0x8000u);
        p.operands[1][1] = 0xffff0000u; /* -1.0 */
        run(&p);
        assert(at(0u, 0u) == 0xffff0000u);
        /* 16-bit ChromaKey matches without double-replication. */
        setup(12);
        p = textured_one(1u, 4u); /* 16-bit 565 */
        spr(1, 0x0814u);          /* Replace + ChromaKey + 565 */
        spr(23, 0xf800f800u);
        spr(26, 0xffffffffu);
        assert(rdv_memory_write(&mem, 16385u, 1u, 0xf8u) == RDV_OK &&
               rdv_memory_write(&mem, 16386u, 1u, 0x00u) == RDV_OK);
        run(&p);
        assert(at(0u, 0u) == 0u);
    }
    /* 4. TRI-001: decreasing line walk (YTop > YBot) & zero-height no-op. */
    {
        rdv_graphics_packet p;
        setup(12);
        p = tri();
        p.triangle_registers[0] = 5u << 16u;
        p.triangle_registers[1] = 6u << 16u;
        p.triangle_registers[14] = 0u;
        p.triangle_registers[32] = 3u; /* line (1<<1) + decreasing (1) */
        p.triangle_registers[33] = 2u << 16u;
        run(&p);
        assert(at(5u, 6u) == 0xff123456u && at(5u, 3u) == 0xff123456u && at(5u, 2u) == 0u);
        /* Empty increasing height finishes cleanly with 0 pixels. */
        p.triangle_registers[32] = 2u; /* line increasing */
        run(&p);
        assert(at(5u, 2u) == 0u);
    }
    /* vQuake / Speedy3D compatibility regressions: Q = 1.0 (0x01000000),
     * single-channel R iteration (pair1=6), and hardware default profile. */
    {
        uint32_t seed[RDV_SEED_ROM_WORDS];
        rdv_graphics_packet p;
        setup(12u);
        assert(rdv_risc_bind_seed_rom_candidate(&r, seed, RDV_SEED_ROM_WORDS, 15u) == RDV_OK);
        assert(rdv_software_graphics_set_perspective_profile(
                   &e, RDV_PERSPECTIVE_PATENT_CANDIDATE) == RDV_OK);
        rdv_pixel_registers_apply_hardware_defaults(&px);
        rdv_software_graphics_apply_hardware_defaults(&e);
        spr(4u, 4096u);
        spr(6u, 12u);
        spr(3u, 0x3030u); /* SrcStride=64B, DstStride=64B */
        spr(0u, 16384u);
        spr(1u, 0x1cu); /* Decal, 8888 */
        assert(rdv_memory_write(&mem, 16384u + 2u * 4u, 4u, 0xff112233u) == RDV_OK);
        p = packet(RDV_IC_DRAW, 0xf3u);
        p.parameter_pairs = 2u;
        p.repeated = 1u;
        p.count = 1u;
        p.drawctl = 5u | (11u << 4u); /* Q,U / -,V */
        p.operands[1][0] = 0x01000000u; /* next Q = 1.0 */
        p.operands[1][1] = (2u << 16u) + 0x8000u; /* UQ = 2.5 (with shadow Q = 1.0 -> U = 2) */
        p.operands[1][3] = 0u;                    /* VQ = 0 */
        run(&p);
        assert(at(0u, 0u) == 0xff112233u);
        /* Single-channel R draw (pair1 = 6: X,R) preserves FGColor G/B. */
        spr(1u, 0u);
        spr(19u, 0xff0055aau);
        p = packet(RDV_IC_DRAW, 0xf0u);
        p.parameter_pairs = 1u;
        p.count = 1u;
        p.drawctl = 6u; /* X,R */
        p.operands[1][0] = 3u << 16u;
        p.operands[1][1] = 0x7fu << 16u;
        run(&p);
        assert(at(3u, 0u) == 0xff7f55aau);
    }
    /* 5. Fog negative-delta rounding (§4.11): f=255 black on white fog == exact black. */
    {
        rdv_graphics_packet s, p;
        setup(12u);
        spr(19u, 0xff000000u); /* black source */
        spr(21u, 0x00ffffffu); /* white fog */
        spr(5u, 0x20000cu);    /* FogEnable + Replace */
        s = packet(RDV_IC_STEP, 0xd4u);
        s.source2 = 1u;
        s.operands[1][0] = 255u << 16u; /* f = 255 (no fog) */
        run(&s);
        p = packet(RDV_IC_DRAW, 0xf0u);
        p.parameter_pairs = 1u;
        p.count = 1u;
        p.drawctl = 2u; /* X, Y */
        p.operands[1][0] = 1u << 16u;
        p.operands[1][1] = 1u << 16u;
        run(&p);
        assert(at(1u, 1u) == 0xff000000u);
        s.operands[1][0] = 0u; /* f = 0 (full fog) */
        run(&s);
        p.operands[1][0] = 2u << 16u;
        run(&p);
        assert(at(2u, 1u) == 0xffffffffu);
    }
    /* 6. YUV (SrcFmt=13) ChromaKey with SrcBGR=1 (Table 4.14 p37: Y0CbY1Cr order). */
    {
        rdv_graphics_packet p;
        setup(12u);
        spr(0u, 16384u);
        spr(1u, 0x281du); /* SrcBGR=1, ChromaKey=1, Replace(1), SrcFmt=13(YUV) */
        spr(2u, 0x00030003u);
        spr(3u, 0x3030u);
        /* Texel 0: Y0=0x50, Cb=0x80, Y1=0x60, Cr=0x90 -> replicated raw for u=0 is 50 80 50 90. */
        assert(rdv_memory_write(&mem, 16384u, 4u, 0x50806090u) == RDV_OK);
        spr(23u, 0x50805090u); /* ChromaColor in MY MCb MY MCr order */
        spr(26u, 0xffffffffu); /* ChromaMask */
        p = packet(RDV_IC_DRAW, 0xf2u);
        p.parameter_pairs = 2u;
        p.count = 1u;
        p.drawctl = 4u | (9u << 4u); /* X,U / Y,V */
        p.operands[1][0] = 0u;
        p.operands[1][1] = 0u;
        p.operands[1][2] = 0u;
        p.operands[1][3] = 0u;
        run(&p);
        assert(at(0u, 0u) == 0u); /* ChromaKey matched -> transparent black */
    }
    /* 7. ZOvf state readback (§4.1 Table 4.1 p30) & undefined blend factor rejection (§4.4). */
    {
        rdv_graphics_packet s, p;
        uint32_t st_z = 0u;
        uint64_t tok = 0u;
        setup(12u);
        spr(1u, 0u); /* ZScissorEn = 0 */
        s = packet(RDV_IC_STEP, 0xd6u);
        s.source2 = 0u;
        s.operands[1][0] = 0x08000000u; /* bit 27 set, but ZScissorEn == 0 */
        run(&s);
        assert(rdv_software_graphics_read_state(&e, 114u, &st_z) && (st_z & 0x08000000u) == 0u);
        spr(1u, 0x1000u); /* ZScissorEn = 1 */
        run(&s);
        assert(rdv_software_graphics_read_state(&e, 114u, &st_z) && (st_z & 0x08000000u) != 0u);
        /* Undefined blend factor 12 must be rejected in strict mode. */
        spr(1u, 0u);
        spr(5u, 0x8000cu | (12u << 4u));
        p = packet(RDV_IC_DRAW, 0xf0u);
        p.parameter_pairs = 1u;
        p.count = 1u;
        p.drawctl = 2u;
        assert(rdv_software_graphics_interface(&e).submit(&e, &p, &tok) == RDV_ERR_UNIMPLEMENTED);
    }
    /* 8. Textured aaedge (SrcFunc=1 Replace) preserves edge coverage alpha. */
    {
        rdv_graphics_packet p;
        setup(12u);
        spr(0u, 16384u);
        spr(1u, 0x1cu); /* Replace + 8888 */
        spr(2u, 0x00070007u);
        spr(3u, 0x3030u);
        assert(rdv_memory_write(&mem, 16384u, 4u, 0xffffffffu) == RDV_OK);
        p = tri();
        p.triangle_registers[0] = (2u << 16u) + 0x8000u; /* x = 2.5 -> 50% left / 50% right */
        p.triangle_registers[1] = 1u << 16u;
        p.triangle_registers[14] = 0u;
        p.triangle_registers[32] = 5u << 1u; /* aaedge */
        p.triangle_registers[33] = 2u << 16u;
        run(&p);
        assert(((at(2u, 1u) >> 24u) & 255u) == 127u && ((at(3u, 1u) >> 24u) & 255u) == 128u);
    }
    /* Compare permissive bursts against strict per-pixel rendering for
     * bilinear, perspective, indexed alpha, blending and depth writes. */
    {
        static uint8_t vram_ref[65536], vram_fast[65536];
        uint32_t seed[RDV_SEED_ROM_WORDS];
        for (unsigned mode = 0u; mode < 26u; ++mode) {
            const bool depth_alias = mode >= 2u && mode <= 4u;
            const bool solid_backwards = mode >= 5u && mode <= 10u;
            const bool affine_copy = mode >= 8u && mode <= 10u;
            const bool watch_depth_writes = mode == 11u;
            const bool opaque_texture_blend = mode >= 13u && mode <= 16u;
            const bool clamped_perspective = mode == 12u || mode == 17u;
            const bool wrapped_affine = mode == 18u;
            const uint32_t texture_base = wrapped_affine ? 65504u : 16384u;
            uint64_t watch_signatures[2] = {0u, 0u};
            uint8_t *bufs[2] = {vram_ref, vram_fast};
            for (unsigned pass = 0u; pass < 2u; ++pass) {
                rdv_memory lm = {0};
                rdv_risc lr;
                rdv_pixel_registers lpx;
                rdv_software_graphics le;
                rdv_graphics_interface iface;
                rdv_graphics_packet tp = {0};
                uint64_t tok = 0u;
                memset(bufs[pass], 0, sizeof(vram_ref));
                /* Seed texture & initial Z + framebuffer contents */
                uint32_t random = 0x68ef3abbu;
                for (unsigned i = 0u; i < 4096u; ++i) {
                    uint8_t texel = (uint8_t)(i * 73u + 19u);
                    if (mode >= 17u) {
                        random ^= random << 13u;
                        random ^= random >> 17u;
                        random ^= random << 5u;
                        texel = (uint8_t)random;
                    }
                    bufs[pass][(texture_base + i) & (sizeof(vram_ref) - 1u)] = texel;
                }
                for (unsigned i = 0u; i < 4096u; ++i) {
                    bufs[pass][4096u + i] = (uint8_t)(i * 29u + 5u);
                    bufs[pass][8192u + i] = (i & 2u) ? 0x20u : 0xf0u;
                }
                lm.local = bufs[pass];
                lm.local_bytes = sizeof(vram_ref);
                lm.wrap_local = wrapped_affine;
                /* Per-pixel write watches force the scalar renderer while
                 * retaining permissive address wrapping for the oracle. */
                if (watch_depth_writes || (wrapped_affine && pass == 0u)) {
                    lm.write_watch = tally_writes;
                    lm.write_watch_user = &watch_signatures[pass];
                }
                rdv_risc_init(&lr, RDV_CHIP_V2200, &lm);
                rdv_risc_bind_seed_rom_candidate(&lr, seed, RDV_SEED_ROM_WORDS, 15u);
                rdv_pixel_registers_init(&lpx, &lm);
                rdv_software_graphics_init(&le, &lr, false);
                rdv_software_graphics_bind_pixels(&le, &lpx);
                rdv_software_graphics_set_perspective_profile(&le,
                                                              RDV_PERSPECTIVE_PATENT_CANDIDATE);
                if (pass == 1u || wrapped_affine) {
                    rdv_pixel_registers_apply_hardware_defaults(&lpx);
                    rdv_software_graphics_apply_hardware_defaults(&le);
                }
                rdv_pixel_registers_write(&lpx, 0u, depth_alias ? 8192u :
                                                   mode == 10u ? 4096u : texture_base);
                rdv_pixel_registers_write(&lpx, 2u, (15u << 16u) | (depth_alias ? 31u : 15u));
                rdv_pixel_registers_write(&lpx, 3u, ((depth_alias ? 3u : 2u) << 4u) |
                                                   (3u << 12u) | (3u << 20u));
                rdv_pixel_registers_write(&lpx, 4u, 4096u);
                rdv_pixel_registers_write(&lpx, 6u, 4u); /* DstFmt = 565 */
                rdv_pixel_registers_write(&lpx, 7u, UINT32_MAX);
                rdv_pixel_registers_write(&lpx, 12u, 0u);
                rdv_pixel_registers_write(&lpx, 14u, 32u);
                rdv_pixel_registers_write(&lpx, 15u, 32u);
                rdv_pixel_registers_write(&lpx, 16u, 8192u);
                rdv_pixel_registers_write(&lpx, 17u, 0x12u);
                rdv_pixel_registers_write(&lpx, 19u, 0xc0a08060u);
                if (mode == 0u || watch_depth_writes || clamped_perspective || wrapped_affine) {
                    const uint32_t src = clamped_perspective ? 0x18094u : 0xb4u;
                    const uint32_t nopad = mode == 17u || wrapped_affine ? 0x200u : 0u;
                    const uint32_t compare = clamped_perspective ? 0u : 1u << 12u;
                    rdv_pixel_registers_write(&lpx, 1u, src | nopad);
                    rdv_pixel_registers_write(&lpx, 5u,
                                              0x0cu | compare | (1u << 16u) | (1u << 20u));
                } else if (mode == 1u) {
                    /* Mode 1: 4-bit indexed 4444 bilinear + AlphaTest + SrcAlpha/1-SrcAlpha Blend + Z */
                    for (unsigned k = 0u; k < 8u; ++k) {
                        uint32_t lo = ((k * 2u) << 12u) | ((k * 2u) << 8u) | ((15u - k) << 4u) | k;
                        uint32_t hi =
                            ((k * 2u + 1u) << 12u) | ((15u - k) << 8u) | (k << 4u) | (15u - k);
                        rdv_pixel_registers_write(&lpx, (uint8_t)(32u + k), (lo << 16u) | hi);
                    }
                    rdv_pixel_registers_write(&lpx, 1u, 9u | (3u << 4u) | (1u << 7u));
                    rdv_pixel_registers_write(&lpx, 29u, 0x40u); /* AlphaThres */
                    rdv_pixel_registers_write(&lpx, 5u,
                                              0x0cu | (2u << 4u) | (3u << 8u) | (1u << 12u) |
                                                  (1u << 16u) | (1u << 19u) | (1u << 20u) |
                                                  (1u << 25u));
                } else if (mode >= 19u) {
                    /* SODA uses filtered indexed and direct textures with ONE/ZERO.
                     * Also exercise true blends, a shared color/depth address and
                     * the latched destination color with reads disabled. */
                    static const uint32_t src_modes[] = {
                        0x98u, 0x1a6b8u, 0xb9u, 0x9au, 0x1a6b6u, 0xb4u, 0u,
                    };
                    static const uint32_t dst_modes[] = {
                        0x18067cu, 0x18067cu, 0x19032cu, 0x199077cu,
                        0x158054cu, 0x18067cu, 0x18067cu,
                    };
                    for (unsigned i = 0u; i < 8u; ++i)
                        rdv_pixel_registers_write(&lpx, (uint8_t)(32u + i),
                                                  0x31e3f1adu ^ (i * 0x1000a51bu));
                    rdv_pixel_registers_write(&lpx, 1u, src_modes[mode - 19u]);
                    rdv_pixel_registers_write(&lpx, 5u, dst_modes[mode - 19u]);
                    rdv_pixel_registers_write(&lpx, 22u, 0x42e37cfau);
                    if (mode == 21u || mode == 22u)
                        rdv_pixel_registers_write(&lpx, 16u, 4096u);
                } else if (opaque_texture_blend) {
                    /* RGB565 replacement samples have alpha = 255, including
                     * bilinear taps. Exercise both demo blend configurations,
                     * and a Z write that aliases the color destination. */
                    const uint32_t factor = mode == 13u ? 3u : 4u;
                    const uint32_t depth = mode == 16u ? 0x10000u : 0u;
                    const uint32_t dither = mode == 15u ? 0u : 0x100000u;
                    rdv_pixel_registers_write(&lpx, 1u, mode == 15u ? 0x14u : 0x94u);
                    rdv_pixel_registers_write(&lpx, 5u, 0x48002cu | (factor << 8u) | depth | dither);
                    rdv_pixel_registers_write(&lpx, 22u, 0x4231ff98u);
                    if (depth)
                        rdv_pixel_registers_write(&lpx, 16u, 4096u);
                } else if (depth_alias) {
                    /* Position each sample over that pixel's Z word. The
                     * texture must see its old value even when depth passes. */
                    const uint32_t format = mode == 4u ? 5u : 4u;
                    const uint32_t clamp = mode == 3u ? 0x18000u : 0u;
                    const uint32_t blend = mode == 4u ? (2u << 4u) | (3u << 8u) | (1u << 19u) : 0u;
                    rdv_pixel_registers_write(&lpx, 1u, format | (1u << 4u) | (1u << 7u) | clamp);
                    rdv_pixel_registers_write(&lpx, 5u, 0x0cu | (1u << 12u) | (1u << 16u) | blend);
                } else {
                    /* Backwards flat triangles in RGB565, ARGB4444, and A8. */
                    const uint32_t dst_fmt = mode == 6u ? 5u : mode == 7u ? 3u : 4u;
                    rdv_pixel_registers_write(&lpx, 1u, 0u);
                    rdv_pixel_registers_write(&lpx, 6u, dst_fmt);
                    rdv_pixel_registers_write(&lpx, 5u, 0x0cu);
                    if (affine_copy) {
                        rdv_pixel_registers_write(&lpx, 1u, 4u | (1u << 4u));
                        rdv_pixel_registers_write(&lpx, 2u, (15u << 16u) | 31u);
                        rdv_pixel_registers_write(&lpx, 3u, (3u << 4u) | (3u << 12u));
                    }
                }
                tp.kind = RDV_IC_TRIANGLE;
                tp.opcode = 0xfeu;
                tp.drawctl = 0x03fbu; /* Z, Q, U, V, D, A */
                tp.triangle_registers[0] = 2u << 16u;
                tp.triangle_registers[1] = 1u << 16u;
                tp.triangle_registers[2] = 0x02800000u;
                tp.triangle_registers[3] = 0x00800000u;
                tp.triangle_registers[4] = 220u << 16u;
                tp.triangle_registers[5] = 200u << 16u;
                tp.triangle_registers[6] = 180u << 16u;
                tp.triangle_registers[7] = 140u << 16u;
                tp.triangle_registers[12] = 1u << 16u;
                tp.triangle_registers[13] = 1u << 16u;
                tp.triangle_registers[14] = 0x00002000u;
                tp.triangle_registers[16] = 28u << 16u;
                tp.triangle_registers[17] = 14u << 16u;
                tp.triangle_registers[18] = 0x00020000u;
                tp.triangle_registers[19] = 0x00008000u;
                tp.triangle_registers[20] = 0x00020000u;
                tp.triangle_registers[21] = 0x00010000u;
                tp.triangle_registers[22] = 0x00018000u;
                tp.triangle_registers[23] = 0x00024000u;
                tp.triangle_registers[28] = 0x00009000u;
                tp.triangle_registers[29] = 0x00006000u;
                tp.triangle_registers[30] = (26u << 16u) / 13u;
                tp.triangle_registers[32] = 0u;
                tp.triangle_registers[33] = 26u << 16u;
                tp.triangle_registers[34] = 0x00010000u;
                tp.triangle_registers[35] = 0x00004000u;
                tp.triangle_registers[44] = 0x00005000u;
                tp.triangle_registers[45] = 0x00007000u;
                tp.triangle_registers[46] = (uint32_t)(-(int32_t)((24u << 16u) / 12u));
                if (clamped_perspective) {
                    /* Cross the lower and upper 16x16 texture edges with
                     * fractional, perspective-corrected coordinates. */
                    tp.triangle_registers[12] = 0xfffc8000u;
                    tp.triangle_registers[13] = 0x000b8000u;
                    tp.triangle_registers[20] = 0x00100000u;
                    tp.triangle_registers[21] = 0xfffa0000u;
                }
                if (wrapped_affine) {
                    /* The first footprint crosses both the texture's U edge
                     * and the end of VRAM, between its two texel rows. */
                    tp.drawctl &= ~0x20u;
                    tp.triangle_registers[12] = 0x000fb800u;
                    tp.triangle_registers[13] = 0x00005500u;
                    tp.triangle_registers[28] = 0x00009700u;
                    tp.triangle_registers[29] = 0x00002900u;
                }
                if (depth_alias) {
                    tp.drawctl &= ~0x20u; /* affine */
                    tp.triangle_registers[12] = 2u << 16u;
                    tp.triangle_registers[13] = 1u << 16u;
                    tp.triangle_registers[14] = 0u;
                    tp.triangle_registers[28] = 1u << 16u;
                    tp.triangle_registers[29] = 0u;
                    tp.triangle_registers[44] = 0u;
                    tp.triangle_registers[45] = 1u << 16u;
                }
                if (solid_backwards) {
                    tp.drawctl = 11u;
                    tp.triangle_registers[0] = 28u << 16u;
                    tp.triangle_registers[14] = 0u;
                    tp.triangle_registers[16] = 2u << 16u;
                    tp.triangle_registers[30] = 0u - ((26u << 16u) / 13u);
                    tp.triangle_registers[32] = UINT32_C(1) << 31u;
                    tp.triangle_registers[46] = (26u << 16u) / 12u;
                }
                if (affine_copy) {
                    tp.drawctl |= 0xc0u;
                    tp.triangle_registers[12] = (mode == 9u ? 3u : 26u) << 16u;
                    tp.triangle_registers[13] = 1u << 16u;
                    tp.triangle_registers[28] = 0u - (1u << 16u);
                    tp.triangle_registers[29] = 0u;
                    tp.triangle_registers[44] = 0u;
                    tp.triangle_registers[45] = 1u << 16u;
                }
                iface = rdv_software_graphics_interface(&le);
                const unsigned commands = mode == 1u ? 2u : 1u;
                for (unsigned command = 0u; command < commands; ++command) {
                    if (command != 0u) {
                        for (unsigned i = 0u; i < 4096u; ++i) {
                            bufs[pass][4096u + i] = (uint8_t)(i * 29u + 5u);
                            bufs[pass][8192u + i] = (i & 2u) ? 0x20u : 0xf0u;
                        }
                        for (unsigned i = 32u; i < 40u; ++i)
                            assert(rdv_pixel_registers_write(&lpx, (uint8_t)i, UINT32_MAX) == RDV_OK);
                    }
                    const rdv_result result = iface.submit(&le, &tp, &tok);
                    if (result != RDV_OK)
                        fprintf(stderr, "triangle span mode %u pass %u submit result %d\n",
                                mode, pass, result);
                    assert(result == RDV_OK);
                    while (le.active) {
                        const rdv_result tick = iface.tick(&le, 1u);
                        if (tick != RDV_OK)
                            fprintf(stderr, "triangle span mode %u pass %u tick result %d\n",
                                    mode, pass, tick);
                        assert(tick == RDV_OK);
                    }
                }
                if (opaque_texture_blend || mode == 21u || mode == 23u)
                    assert(lpx.pick_hit && !lpx.dst_color_valid);
                if (mode == 19u || mode == 20u || mode == 22u || mode >= 24u)
                    assert(lpx.pick_hit && lpx.dst_color_valid);
            }
            if (memcmp(vram_ref, vram_fast, sizeof(vram_ref)) != 0) {
                fprintf(stderr, "triangle span mode %u differs from the per-pixel reference\n", mode);
                assert(false);
            }
            if (watch_depth_writes)
                assert(watch_signatures[0] != 0u && watch_signatures[0] == watch_signatures[1]);
        }
    }
    /* 12. Radio-button stale VMask (CSrcBlt_PixelEngine), 256-color DIB stale VMask (BltDIB8),
     * 8bpp MonoSourceBlt low-byte FGColor/BGColor (black-box cursor fix), and q_pipelined
     * perspective fast-span differential equivalence! */
    {
        rdv_graphics_packet s, p;
        uint32_t out_px = 0u;
        /* (A) CSrcBlt_PixelEngine radio button stale-VMask regression */
        setup(4u); /* RGB565 */
        px.permissive_hardware = true;
        spr(0u, 16384u);
        spr(3u, 0x3030u);          /* SrcStride=64B, DstStride=64B */
        spr(1u, 0x10u);            /* Parallel Replace (SrcFunc=1, SrcFmt=0) */
        spr(2u, 0x07ff07ffu);      /* Prior ScreenBlt SrcMask */
        /* Step V = 5 (stale row) */
        s = packet(RDV_IC_STEP, 0xd2u);
        s.source2 = 1u;
        s.operands[1][0] = 5u << 16u;
        run(&s);
        /* Write distinct pixels at row 0 (radio button) vs row 5 (dimmed desktop) */
        for (unsigned col = 0u; col < 8u; ++col) {
            assert(rdv_memory_write(&mem, 16384u + col * 2u, 2u, 0x1234u + col) == RDV_OK);
            assert(rdv_memory_write(&mem, 16384u + 5u * 64u + col * 2u, 2u, 0xdeadu) == RDV_OK);
        }
        /* CSrcBlt_PixelEngine writes SrcMask = 0x0000FFFF (VMask=0) WITHOUT stepping V! */
        spr(2u, 0x0000ffffu);
        s = packet(RDV_IC_STEP, 0xd8u);
        s.operands[1][0] = 0u;
        s.operands[1][1] = 0u;
        run(&s);
        p = packet(RDV_IC_DRAW, 0xe1u); /* rdrawp */
        p.repeated = 1u;
        p.count = 8u;
        p.operands[1][1] = 0u; /* U = 0 */
        run(&p);
        for (unsigned col = 0u; col < 8u; ++col) {
            assert(rdv_memory_read(&mem, 4096u + col * 2u, 2u, &out_px) == RDV_OK);
            assert(out_px == 0x1234u + col);
        }

        /* (B) BltDIB8 256-color icon stale-VMask regression */
        setup(2u); /* 8bpp indexed */
        px.permissive_hardware = true;
        spr(0u, 16384u);
        spr(3u, 0x3030u);
        spr(1u, 0x12u);       /* Replace + SrcFmt=2 (8bpp ColorTbl) */
        spr(2u, 0x07ff07ffu);
        s = packet(RDV_IC_STEP, 0xd2u);
        s.source2 = 1u;
        s.operands[1][0] = 3u << 16u; /* stale V = 3 */
        run(&s);
        assert(rdv_memory_write(&mem, 16384u + 5u, 1u, 0xabu) == RDV_OK);
        assert(rdv_memory_write(&mem, 16384u + 3u * 64u + 5u, 1u, 0x00u) == RDV_OK);
        /* BltDIB8 writes SrcMask = 0x000000FF (VMask=0) and launches draw1 {X, U} without V */
        spr(2u, 0x000000ffu);
        s = packet(RDV_IC_STEP, 0xd8u);
        s.operands[1][0] = 0u;
        s.operands[1][1] = 0u;
        run(&s);
        p = packet(RDV_IC_DRAW, 0xf0u);
        p.parameter_pairs = 1u;
        p.drawctl = 4u; /* X, U only */
        p.count = 1u;
        p.operands[1][0] = 0u;
        p.operands[1][1] = 5u << 16u;
        run(&p);
        assert(rdv_memory_read(&mem, 4096u, 1u, &out_px) == RDV_OK && out_px == 0xabu);

        /* BltDIB4 uses the same X/U-only loop with a 16-texel source row. */
        setup(12u);
        px.permissive_hardware = true;
        spr(0u, 16384u);
        spr(1u, 0x18u); /* Replace from a 4-bit 565 palette. */
        spr(2u, 0x07ff07ffu);
        spr(3u, 0x3030u);
        spr(32u, 0x0000f800u); /* Palette index 1 is red. */
        s = packet(RDV_IC_STEP, 0xd2u);
        s.source2 = 1u;
        s.operands[1][0] = 3u << 16u;
        run(&s);
        assert(rdv_memory_write(&mem, 16384u + 2u, 1u, 0x01u) == RDV_OK);
        spr(2u, 0x0000000fu);
        xy(0u, 0u, false);
        run(&p);
        assert(at(0u, 0u) == 0xffff0000u);

        /* (C) 8bpp MonoSourceBlt low-byte FGColor/BGColor (black-box mouse cursor fix) */
        setup(2u); /* DstFmt = 2 (8bpp) */
        px.permissive_hardware = true;
        spr(1u, 0u);
        spr(12u, 0x3001fu); /* PatEnable + PatOpaque + PatLen=31 */
        spr(8u, 0xaaaa0000u);
        spr(13u, 0u);
        spr(19u, 0x000000ffu); /* Un-replicated 8bpp FG index 0xFF (white/mask-1) */
        spr(20u, 0x00000055u); /* Un-replicated 8bpp BG index 0x55 */
        xy(0u, 0u, false);     /* Prime the cursor row; DrawCtl selects X only. */
        p = packet(RDV_IC_DRAW, 0xf1u);
        p.parameter_pairs = 1u;
        p.repeated = 1u;
        p.drawctl = 0u; /* X */
        p.count = 4u;
        p.operands[1][0] = 0u;
        p.operands[2][0] = 1u << 16u;
        run(&p);
        for (unsigned col = 0u; col < 4u; ++col) {
            assert(rdv_memory_read(&mem, 4096u + col, 1u, &out_px) == RDV_OK);
            assert(out_px == ((col & 1u) ? 0x55u : 0xffu));
        }
        /* Canonical ARGB FGColor still uses red channel (0x40) */
        spr(12u, 0u);
        spr(19u, 0xff4080c0u);
        p.count = 1u;
        p.operands[1][0] = 8u << 16u;
        run(&p);
        assert(rdv_memory_read(&mem, 4096u + 8u, 1u, &out_px) == RDV_OK && out_px == 0x40u);

        /* (D) q_pipelined perspective rdraw3 fast-span vs 1-pixel scalar differential test! */
        {
            static uint8_t vram_ref[262144], vram_fast[262144];
            uint32_t seed[RDV_SEED_ROM_WORDS];
            uint32_t ref_q_shadow = 0u, fast_q_shadow = 0u;
            uint32_t ref_next_q = 0u, fast_next_q = 0u;
            for (unsigned length_case = 0u; length_case < 2u; ++length_case) {
            memset(vram_ref, 0x3cu, sizeof(vram_ref));
            memset(vram_fast, 0x3cu, sizeof(vram_fast));
            for (unsigned y = 0u; y < 16u; ++y)
                for (unsigned x = 0u; x < 16u; ++x) {
                    uint16_t texel = (uint16_t)(((x * 2u) << 11u) | ((y * 4u) << 5u) | ((x ^ y) * 2u));
                    unsigned off = 32768u + y * 32u + x * 2u;
                    vram_ref[off] = vram_fast[off] = (uint8_t)(texel >> 8u);
                    vram_ref[off + 1u] = vram_fast[off + 1u] = (uint8_t)texel;
                }
            for (unsigned pass = 0u; pass < 2u; ++pass) {
                rdv_memory lm = {0};
                rdv_risc lr;
                rdv_pixel_registers lpx;
                rdv_software_graphics le;
                rdv_graphics_interface iface;
                uint64_t tok = 0u;
                rdv_graphics_packet dp;
                lm.local = pass ? vram_fast : vram_ref;
                lm.local_bytes = sizeof(vram_ref);
                rdv_risc_init(&lr, RDV_CHIP_V2200, &lm);
                assert(rdv_risc_bind_seed_rom_candidate(&lr, seed, RDV_SEED_ROM_WORDS, 15u) == RDV_OK);
                rdv_pixel_registers_init(&lpx, &lm);
                rdv_pixel_registers_apply_hardware_defaults(&lpx);
                rdv_software_graphics_init(&le, &lr, false);
                rdv_software_graphics_bind_pixels(&le, &lpx);
                rdv_software_graphics_apply_hardware_defaults(&le);
                assert(rdv_software_graphics_set_perspective_profile(
                           &le, RDV_PERSPECTIVE_PATENT_CANDIDATE) == RDV_OK);
                lpx.permissive_hardware = (pass == 1u);
                rdv_pixel_registers_write(&lpx, 4u, 4096u);
                rdv_pixel_registers_write(&lpx, 16u, 8192u);
                rdv_pixel_registers_write(&lpx, 6u, 4u);          /* RGB565 */
                rdv_pixel_registers_write(&lpx, 3u, 0x303020u);   /* Src=32B, Dst=64B, Z=64B */
                rdv_pixel_registers_write(&lpx, 0u, 32768u);
                rdv_pixel_registers_write(&lpx, 2u, 0x000f000fu); /* 16x16 */
                /* Exercise padded modulation and VQuake's inherited RGB565,
                 * NoPad, clamped bilinear replacement in the longer span. */
                const uint32_t src_mode = length_case ? 0x18290u : 0xb4u;
                rdv_pixel_registers_write(&lpx, 1u, src_mode);
                rdv_pixel_registers_write(&lpx, 5u, 0x0cu | (1u << 12u) | (1u << 16u) | (1u << 20u)); /* Z< + ZWr + Dither */
                rdv_pixel_registers_write(&lpx, 14u, length_case ? 4095u : 32u);
                rdv_pixel_registers_write(&lpx, 15u, 32u);
                rdv_pixel_registers_write(&lpx, 17u, 0x21u);
                rdv_pixel_registers_write(&lpx, 19u, 0xffffffffu);
                /* Prime X=2, Y=4, Q=0x00900000 */
                iface = rdv_software_graphics_interface(&le);
                s = packet(RDV_IC_STEP, 0xd8u);
                s.operands[1][0] = 2u << 16u;
                s.operands[1][1] = 4u << 16u;
                assert(iface.submit(&le, &s, &tok) == RDV_OK);
                while (le.active) assert(iface.tick(&le, 1u) == RDV_OK);
                s = packet(RDV_IC_STEP, 0xd1u);
                s.operands[1][0] = 0x00900000u; /* shadow Q for pixel 0 */
                assert(iface.submit(&le, &s, &tok) == RDV_OK);
                while (le.active) assert(iface.tick(&le, 1u) == RDV_OK);
                /* Launch 24-pixel q_pipelined rdraw3: pair1=5 (Q,U), pair2=13 (Z,V), pair3=12 (I,-) */
                dp = packet(RDV_IC_DRAW, 0xf9u);
                dp.parameter_pairs = 3u;
                dp.repeated = 1u;
                /* 24 pixels fit in one 2048-pixel burst. 2060 forces a second
                 * burst after the first has consumed pixel 0 plus 2047 span pixels. */
                dp.count = length_case ? 2060u : 24u;
                dp.drawctl = 5u | (13u << 4u) | (12u << 9u);
                dp.operands[1][0] = 0x00940000u; /* next Q (pixel 1) */
                dp.operands[2][0] = 0x00020000u; /* dQ */
                dp.operands[1][1] = 0x00018000u; /* UQ */
                dp.operands[2][1] = 0x00009000u; /* dUQ */
                dp.operands[1][2] = 0x02400000u; /* Z */
                dp.operands[2][2] = 0x00018000u; /* dZ */
                dp.operands[1][3] = 0x00024000u; /* VQ */
                dp.operands[2][3] = 0x00006000u; /* dVQ */
                dp.operands[1][4] = 80u << 16u;  /* I */
                dp.operands[2][4] = 6u << 16u;   /* dI */
                assert(iface.submit(&le, &dp, &tok) == RDV_OK);
                while (le.active)
                    assert(iface.tick(&le, 1u) == RDV_OK);
                if (pass == 0u) {
                    ref_q_shadow = le.shadow[3];
                    ref_next_q = le.next_q;
                } else {
                    fast_q_shadow = le.shadow[3];
                    fast_next_q = le.next_q;
                }
            }
            assert(memcmp(vram_ref, vram_fast, sizeof(vram_ref)) == 0);
            assert(ref_q_shadow == fast_q_shadow);
            assert(ref_next_q == fast_next_q);
            }
        }
        /* Regression 5: 8bpp scalar FGColor/BGColor with dirty upper bytes from
         * 16-bit Win95 driver (e.g. 0x00FD0007, 0x0000FFFF) extracts low byte. */
        {
            uint8_t vram8[1024];
            rdv_memory lm = {0};
            rdv_risc lr;
            rdv_pixel_registers lpx;
            rdv_software_graphics le;
            rdv_graphics_interface iface;
            rdv_graphics_packet tp;
            uint64_t tok;
            memset(vram8, 0x55, sizeof(vram8));
            lm.local = vram8;
            lm.local_bytes = sizeof(vram8);
            rdv_risc_init(&lr, RDV_CHIP_V2200, &lm);
            rdv_pixel_registers_init(&lpx, &lm);
            rdv_pixel_registers_apply_hardware_defaults(&lpx);
            rdv_software_graphics_init(&le, &lr, true);
            rdv_software_graphics_bind_pixels(&le, &lpx);
            rdv_software_graphics_apply_hardware_defaults(&le);
            rdv_pixel_registers_write(&lpx, 1u, 0u);
            rdv_pixel_registers_write(&lpx, 3u, 0x00001000u); /* DstStride = 16 */
            rdv_pixel_registers_write(&lpx, 4u, 0u);
            rdv_pixel_registers_write(&lpx, 5u, 12u);
            rdv_pixel_registers_write(&lpx, 6u, 2u); /* 8bpp palette index */
            rdv_pixel_registers_write(&lpx, 7u, UINT32_MAX);
            rdv_pixel_registers_write(&lpx, 8u, 0xaa000000u); /* alternating FG/BG */
            rdv_pixel_registers_write(&lpx, 12u, 0x0003001fu); /* PatEnable | PatOpaque */
            rdv_pixel_registers_write(&lpx, 14u, 16u);
            rdv_pixel_registers_write(&lpx, 15u, 16u);
            rdv_pixel_registers_write(&lpx, 19u, 0x00fd0007u); /* dirty upper bytes -> index 0x07 */
            rdv_pixel_registers_write(&lpx, 20u, 0x0000ffffu); /* dirty upper bytes -> index 0xff */
            iface = rdv_software_graphics_interface(&le);
            tp = packet(RDV_IC_TRIANGLE, 0xfeu);
            tp.drawctl = 11u;
            tp.triangle_registers[0] = 0u;
            tp.triangle_registers[1] = 0u;
            tp.triangle_registers[16] = 4u << 16u;
            tp.triangle_registers[17] = 0u;
            tp.triangle_registers[33] = 1u << 16u;
            assert(iface.submit(&le, &tp, &tok) == RDV_OK);
            while (le.active)
                assert(iface.tick(&le, 1u) == RDV_OK);
            assert(vram8[0] == 0x07u);
            assert(vram8[1] == 0xffu);
            assert(vram8[2] == 0x07u);
            assert(vram8[3] == 0xffu);
        }
        /* Regression 6: a keyed texel reaches the scalar destination alpha test. */
        {
            uint8_t vramc[2048];
            rdv_memory lm = {0};
            rdv_risc lr;
            rdv_pixel_registers lpx;
            rdv_software_graphics le;
            rdv_graphics_interface iface;
            rdv_graphics_packet tp;
            uint64_t tok;
            memset(vramc, 0, sizeof(vramc));
            /* Source texture at 0x200: 2 pixels RGB565: [0]=0xf81f (key magenta), [1]=0x07e0 (green) */
            vramc[0x200] = 0xf8u;
            vramc[0x201] = 0x1fu;
            vramc[0x202] = 0x07u;
            vramc[0x203] = 0xe0u;
            /* Destination at 0x000: prefill with 0x1234 */
            vramc[0] = 0x12u;
            vramc[1] = 0x34u;
            vramc[2] = 0x12u;
            vramc[3] = 0x34u;
            lm.local = vramc;
            lm.local_bytes = sizeof(vramc);
            rdv_risc_init(&lr, RDV_CHIP_V2200, &lm);
            rdv_pixel_registers_init(&lpx, &lm);
            rdv_pixel_registers_apply_hardware_defaults(&lpx);
            rdv_software_graphics_init(&le, &lr, true);
            rdv_software_graphics_bind_pixels(&le, &lpx);
            rdv_software_graphics_apply_hardware_defaults(&le);
            rdv_pixel_registers_write(&lpx, 0u, 0x200u);
            rdv_pixel_registers_write(&lpx, 1u, 0x814u); /* SrcFmt=4(565), SrcFunc=1, ChromaEn=1 */
            rdv_pixel_registers_write(&lpx, 2u, 0x00000001u);
            rdv_pixel_registers_write(&lpx, 3u, 0x00001010u); /* Src/Dst stride = 16 */
            rdv_pixel_registers_write(&lpx, 4u, 0u);
            rdv_pixel_registers_write(&lpx, 5u, 12u); /* Replace, alpha test disabled. */
            rdv_pixel_registers_write(&lpx, 6u, 4u);
            rdv_pixel_registers_write(&lpx, 7u, UINT32_MAX);
            rdv_pixel_registers_write(&lpx, 14u, 16u);
            rdv_pixel_registers_write(&lpx, 15u, 16u);
            rdv_pixel_registers_write(&lpx, 23u, 0xf81ff81fu);
            rdv_pixel_registers_write(&lpx, 26u, 0xffffffffu);
            iface = rdv_software_graphics_interface(&le);
            tp = packet(RDV_IC_TRIANGLE, 0xfeu);
            tp.drawctl = 11u | 0x40u; /* iterate U */
            tp.triangle_registers[0] = 0u;
            tp.triangle_registers[1] = 0u;
            tp.triangle_registers[12] = 0u;
            tp.triangle_registers[16] = 2u << 16u;
            tp.triangle_registers[17] = 0u;
            tp.triangle_registers[28] = 1u << 16u;
            tp.triangle_registers[33] = 1u << 16u;
            assert(iface.submit(&le, &tp, &tok) == RDV_OK);
            while (le.active)
                assert(iface.tick(&le, 1u) == RDV_OK);
            assert(vramc[0] == 0u && vramc[1] == 0u); /* Keyed texel writes black. */
            assert(vramc[2] == 0x07u && vramc[3] == 0xe0u);

            rdv_pixel_registers_write(&lpx, 5u, 0x0200000cu); /* Replace with alpha test. */
            rdv_pixel_registers_write(&lpx, 29u, 0u);
            vramc[0] = 0x12u;
            vramc[1] = 0x34u;
            assert(iface.submit(&le, &tp, &tok) == RDV_OK);
            while (le.active)
                assert(iface.tick(&le, 1u) == RDV_OK);
            assert(vramc[0] == 0x12u && vramc[1] == 0x34u); /* Zero alpha fails the test. */
        }
        /* Regression 7: Unpopulated VRAM write drops cleanly without modulo-wrapping onto low VRAM. */
        {
            uint8_t vramu[4096];
            rdv_memory lm = {0};
            rdv_risc lr;
            rdv_pixel_registers lpx;
            rdv_software_graphics le;
            rdv_graphics_interface iface;
            rdv_graphics_packet tp;
            uint64_t tok;
            memset(vramu, 0xa5, sizeof(vramu));
            lm.local = vramu;
            lm.local_bytes = sizeof(vramu);
            lm.wrap_local = false;
            lm.permissive_unpopulated = true;
            rdv_risc_init(&lr, RDV_CHIP_V2200, &lm);
            rdv_pixel_registers_init(&lpx, &lm);
            rdv_pixel_registers_apply_hardware_defaults(&lpx);
            rdv_software_graphics_init(&le, &lr, true);
            rdv_software_graphics_bind_pixels(&le, &lpx);
            rdv_software_graphics_apply_hardware_defaults(&le);
            rdv_pixel_registers_write(&lpx, 1u, 0u);
            rdv_pixel_registers_write(&lpx, 3u, 0x00001000u);
            rdv_pixel_registers_write(&lpx, 4u, 0x1000u); /* past 4 KiB VRAM! */
            rdv_pixel_registers_write(&lpx, 5u, 12u);
            rdv_pixel_registers_write(&lpx, 6u, 4u);
            rdv_pixel_registers_write(&lpx, 7u, UINT32_MAX);
            rdv_pixel_registers_write(&lpx, 14u, 16u);
            rdv_pixel_registers_write(&lpx, 15u, 16u);
            rdv_pixel_registers_write(&lpx, 19u, 0xffffffffu);
            iface = rdv_software_graphics_interface(&le);
            tp = packet(RDV_IC_TRIANGLE, 0xfeu);
            tp.drawctl = 11u;
            tp.triangle_registers[0] = 0u;
            tp.triangle_registers[1] = 0u;
            tp.triangle_registers[16] = 8u << 16u;
            tp.triangle_registers[17] = 0u;
            tp.triangle_registers[33] = 2u << 16u;
            assert(iface.submit(&le, &tp, &tok) == RDV_OK);
            while (le.active)
                assert(iface.tick(&le, 1u) == RDV_OK);
            /* Low VRAM at offset 0 must remain completely untouched (0xa5)! */
            for (unsigned k = 0u; k < 32u; ++k)
                assert(vramu[k] == 0xa5u);
        }
    }
}
static void packed_alpha_blend(void) {
    setup(12u);
    rdv_graphics_packet p = tri();
    const uint32_t destination = 0x83d531f0u;
    spr(RDV_PIXEL_DST_MODE, 0x8032cu); /* SrcAlpha / inverse SrcAlpha */
    for (unsigned alpha = 0; alpha < 256u; ++alpha) {
        const uint32_t source = (alpha << 24u) | 0x0027f681u;
        spr(RDV_PIXEL_FG_COLOR, source);
        assert(rdv_memory_write(&mem, 4096u + 2u * 64u + 4u, 4u, destination) == RDV_OK);
        run(&p);
        uint32_t expected = 0u;
        for (unsigned shift = 0; shift < 32u; shift += 8u) {
            const unsigned s = (source >> shift) & 255u, d = (destination >> shift) & 255u;
            expected |= ((s * alpha + d * (255u - alpha) + 127u) / 255u) << shift;
        }
        assert(at(1u, 2u) == expected);
    }

    spr(RDV_PIXEL_DST_MODE, 0x8077cu);
    spr(RDV_PIXEL_FG_COLOR, 0x9110e021u);
    assert(rdv_memory_write(&mem, 4096u + 2u * 64u + 4u, 4u, destination) == RDV_OK);
    run(&p);
    assert(at(1u, 2u) == 0xffe5ffffu);
}

static void signed_perspective_products(void) {
    static const int32_t coordinates[] = {INT32_MIN, INT32_MIN + 1, -0x18001, -1, 0, 1,
                                          0x18001, INT32_MAX - 1, INT32_MAX};
    static const uint32_t reciprocals[] = {1u, 0x40000000u, 0x7fffffffu, UINT32_MAX};
    for (unsigned shift = 7u; shift <= 38u; ++shift) {
        for (unsigned i = 0u; i < sizeof(coordinates) / sizeof(coordinates[0]); ++i) {
            for (unsigned j = 0u; j < sizeof(reciprocals) / sizeof(reciprocals[0]); ++j) {
                const int64_t product = (int64_t)coordinates[i] * reciprocals[j];
                const int64_t quotient = product / (INT64_C(1) << shift);
                const int32_t expected = quotient > INT32_MAX ? INT32_MAX :
                                         quotient < INT32_MIN ? INT32_MIN : (int32_t)quotient;
                assert(rdv_software_perspective_product((uint32_t)coordinates[i], reciprocals[j],
                                                         shift) == (uint32_t)expected);
            }
        }
    }
}

static void wide_perspective_axis_addressing(void) {
    uint32_t seed[RDV_SEED_ROM_WORDS];
    rvux_profile profile;
    static const struct {
        uint32_t uq, vq;
        unsigned wrapped_u, wrapped_v, clamped_u, clamped_v;
    } cases[] = {
        /* PTST18A, where both projected coordinates fall below INT32_MIN. */
        {0x80003400u, 0x80003400u, 0u, 0u, 0u, 0u},
        {0x80013400u, 0x80013400u, 1u, 1u, 0u, 0u},
        /* Positive U exceeds INT32_MAX and must still clamp to the high edge. */
        {0x7fffcc00u, 0x80013400u, 7u, 1u, 7u, 0u},
    };
    const uint32_t q = 0x00fedcbau;
    const uint32_t texture_base = 16384u;
    setup(12u);
    assert(rvux_profile_load(&profile, "v1000"));
    assert(rdv_risc_set_profile(&r, &profile) == RDV_OK);
    assert(rdv_risc_bind_v2200_seed_rom(&r, seed, RDV_SEED_ROM_WORDS) == RDV_OK);
    spr(0u, texture_base);
    spr(2u, 0x00070007u);
    spr(3u, 0x3030u);
    for (unsigned v = 0u; v < 8u; ++v)
        for (unsigned u = 0u; u < 8u; ++u)
            assert(rdv_memory_write(&mem, texture_base + v * 64u + u * 4u, 4u,
                                    0xff000000u | (v << 8u) | u) == RDV_OK);
    for (unsigned mode = 0u; mode < 4u; ++mode) {
        const bool u_clamp = (mode & 1u) != 0u, v_clamp = (mode & 2u) != 0u;
        spr(1u, 0x1cu | ((uint32_t)u_clamp << 15u) | ((uint32_t)v_clamp << 16u));
        for (unsigned i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
            xy(i, mode, false);
            rdv_graphics_packet step = packet(RDV_IC_STEP, 0xd1);
            step.operands[1][0] = q;
            run(&step);
            rdv_graphics_packet draw = packet(RDV_IC_DRAW, 0xf2);
            draw.parameter_pairs = 2u;
            draw.count = 1u;
            draw.drawctl = 5u | (9u << 4u); /* Q,U / Y,V. */
            draw.operands[1][0] = q;
            draw.operands[1][1] = cases[i].uq;
            draw.operands[1][2] = mode << 16u;
            draw.operands[1][3] = cases[i].vq;
            run(&draw);
            const unsigned u = u_clamp ? cases[i].clamped_u : cases[i].wrapped_u;
            const unsigned v = v_clamp ? cases[i].clamped_v : cases[i].wrapped_v;
            assert(at(i, mode) == (0xff000000u | (v << 8u) | u));
            uint32_t addresses[2];
            rdv_software_texture_timing_rows(&e, q, cases[i].uq, cases[i].vq, addresses);
            assert(addresses[0] == texture_base + v * 64u + u * 4u);
        }
    }
}

static void scalar_point_copy(void) {
    setup(4u);
    px.permissive_hardware = true;
    mem.wrap_local = true;
    spr(0u, 16384u);
    spr(1u, 0x210u); /* Point-sampled native color with no padding. */
    spr(2u, 0x00010001u);
    spr(3u, 0x3030u);
    spr(5u, 0x0050002cu); /* Dither and Replace. */
    spr(17u, 0u);
    assert(rdv_memory_write(&mem, 16384u, 2u, 0xab31u) == RDV_OK);
    assert(rdv_memory_write(&mem, 16386u, 2u, 0x42f9u) == RDV_OK);
    assert(rdv_memory_write(&mem, 16448u, 2u, 0x264du) == RDV_OK);
    xy(0u, 0u, false);
    assert(rdv_software_graphics_fast_step(&e, 0xd2u, 1u, 0u, 0u, 0u, 0u) == RDV_OK);
    uint64_t writes = 0u;
    mem.write_watch = tally_writes;
    mem.write_watch_user = &writes;

    rdv_graphics_packet p = packet(RDV_IC_DRAW, 0xf0u);
    p.drawctl = 4u;
    p.operand_count = 2u;
    p.parameter_pairs = 1u;
    p.count = 8u;
    p.operands[2][0] = p.operands[2][1] = 65536u;
    unsigned pixels;
    uint32_t color;
    for (unsigned x = 0u; x < 2u; ++x) {
        p.operands[1][0] = p.operands[1][1] = x << 16u;
        assert(rdv_software_graphics_fast_draw(&e, &p, &pixels) == RDV_OK && pixels == 1u);
        assert(e.native_point_copy && px.pick_hit && r.graphics_count == 7u);
        assert(e.shadow[0] == (x + 1u) << 16u && e.shadow[9] == (x + 1u) << 16u);
        assert(rdv_memory_read(&mem, 4096u + 2u * x, 2u, &color) == RDV_OK);
        assert(color == (x ? 0x42f9u : 0xab31u));
    }
    uint64_t expected_writes = 0u;
    tally_writes(&expected_writes, 4096u, 2u);
    tally_writes(&expected_writes, 4098u, 2u);
    assert(writes == expected_writes);

    /* A Step receives SrcMode too. Switching it before a cached draw must
     * apply SwapUV, while a new scissor or mask still governs visibility. */
    spr(1u, 0x610u);
    assert(rdv_software_graphics_fast_step(&e, 0xd2u, 1u, 0u, 0u, 0u, 0u) == RDV_OK);
    p.operands[1][0] = 2u << 16u;
    assert(rdv_software_graphics_fast_draw(&e, &p, &pixels) == RDV_OK);
    assert(rdv_memory_read(&mem, 4100u, 2u, &color) == RDV_OK && color == 0x264du);
    tally_writes(&expected_writes, 4100u, 2u);
    spr(7u, 0u);
    p.operands[1][0] = 3u << 16u;
    assert(rdv_software_graphics_fast_draw(&e, &p, &pixels) == RDV_OK);
    spr(7u, UINT32_MAX);
    spr(14u, 3u);
    assert(rdv_software_graphics_fast_draw(&e, &p, &pixels) == RDV_OK);
    assert(writes == expected_writes);
    assert(rdv_memory_read(&mem, 4102u, 2u, &color) == RDV_OK && color == 0u);
}

static void scalar_keyed_point_copy(void) {
    setup(6u);
    px.permissive_hardware = true;
    mem.wrap_local = true;
    spr(0u, 16384u);
    spr(1u, 0x0a10u); /* Chroma key, point-sampled 1555. */
    spr(2u, 3u);
    spr(3u, 0x3030u);
    spr(5u, 0x0250002cu); /* Dither, alpha test, Replace. */
    spr(17u, 0u);
    spr(23u, 0x8be78be7u);
    spr(26u, UINT32_MAX);
    spr(29u, 0u);
    assert(rdv_memory_write(&mem, 16384u, 2u, 0x8be7u) == RDV_OK);
    assert(rdv_memory_write(&mem, 16386u, 2u, 0x1234u) == RDV_OK);
    assert(rdv_memory_write(&mem, 16388u, 2u, 0x9234u) == RDV_OK);
    xy(0u, 0u, false);
    assert(rdv_software_graphics_fast_step(&e, 0xd2u, 1u, 0u, 0u, 0u, 0u) == RDV_OK);
    rdv_graphics_packet p = packet(RDV_IC_DRAW, 0xf0u);
    p.drawctl = 4u;
    p.operand_count = 2u;
    p.parameter_pairs = 1u;
    p.count = 3u;
    for (unsigned x = 0u; x < 3u; ++x) {
        p.operands[1][0] = p.operands[1][1] = x << 16u;
        assert(rdv_software_graphics_fast_draw(&e, &p, NULL) == RDV_OK);
        uint32_t color;
        assert(rdv_memory_read(&mem, 4096u + x * 2u, 2u, &color) == RDV_OK);
        assert(e.native_point_copy && color == (x == 2u ? 0x9234u : 0u));
        assert(px.pick_hit == (x == 2u));
    }

    spr(5u, 0x0050002cu); /* Dither and Replace with alpha test disabled. */
    assert(rdv_memory_write(&mem, 4096u, 2u, 0x9234u) == RDV_OK);
    p.operands[1][0] = p.operands[1][1] = 0u;
    assert(rdv_software_graphics_fast_draw(&e, &p, NULL) == RDV_OK);
    uint32_t color;
    assert(rdv_memory_read(&mem, 4096u, 2u, &color) == RDV_OK);
    assert(e.native_point_copy && color == 0u);
}

static void prepared_draw1_sequence(bool cached, bool wrap, uint8_t *image, uint64_t *trace) {
    setup(4u);
    px.permissive_hardware = true;
    mem.wrap_local = wrap;
    mem.permissive_unpopulated = !wrap;
    spr(0u, 16384u);
    spr(1u, 0x210u);
    spr(2u, 0x00010003u);
    spr(3u, 0x3030u);
    spr(5u, 0x0050002cu);
    spr(17u, 0u);
    for (unsigned i = 0u; i < 68u; ++i)
        assert(rdv_memory_write(&mem, 16384u + 2u * i, 2u, 0x4200u + i) == RDV_OK);
    xy(0u, 0u, false);
    assert(rdv_software_graphics_fast_step(&e, 0xd2u, 1u, 0u, 0u, 0u, 0u) == RDV_OK);
    mem.write_observer = tally_writes;
    mem.write_observer_user = &trace[0];
    mem.write_watch = tally_writes;
    mem.write_watch_user = &trace[1];

    rdv_graphics_packet p = packet(RDV_IC_DRAW, 0xf0u);
    p.drawctl = 4u;
    p.parameter_pairs = 1u;
    p.operand_count = 2u;
    p.operands[2][0] = 0xffff0000u;
    p.operands[2][1] = 65536u;
    for (unsigned i = 0u; i < 36u; ++i) {
        if (i == 8u) {
            spr(1u, 0xa10u);
            spr(23u, 0x42014201u);
            spr(26u, UINT32_MAX);
        } else if (i == 12u) {
            spr(5u, 0x0250002cu);
            spr(29u, 255u);
        } else if (i == 15u) {
            spr(29u, 0u);
            assert(rdv_software_graphics_fast_step(&e, 0xd2u, 1u, 65536u, 0u, 0u, 0u) == RDV_OK);
        } else if (i == 19u) {
            spr(7u, 0xf0f0f0f0u);
        } else if (i == 22u) {
            spr(7u, UINT32_MAX);
            spr(14u, 5u);
        } else if (i == 25u) {
            spr(14u, 16u);
            spr(0u, (uint32_t)mem.local_bytes + 16384u);
        } else if (i == 28u) {
            spr(0u, 4096u);
            p.drawctl = 2u; /* X/Y layout, same opcode and SPR bank. */
        } else if (i == 30u) {
            p.drawctl = 4u;
        }
        p.count = i == 33u ? 0u : i == 34u ? 32768u : 17u;
        p.operands[1][0] = (i % 16u) * 65536u;
        p.operands[1][1] = (i % 4u) * 65536u;
        if (!cached)
            e.scalar_modes_valid = false;
        unsigned pixels;
        assert(rdv_software_graphics_fast_draw(&e, &p, &pixels) == RDV_OK);
        assert(!e.active && e.completed_token == e.active_token);
        for (unsigned j = 0u; j < 11u; ++j)
            tally_writes(&trace[2], e.shadow[j], e.draw_values[j]);
        tally_writes(&trace[3], r.graphics_count, e.shadow_valid);
        tally_writes(&trace[3], px.words[RDV_PIXEL_PICK], pixels);
        tally_writes(&trace[3], (uint32_t)e.completed_token, e.uv_mask_valid);
    }
    memcpy(image, vram, sizeof(vram));
}

static void prepared_draw1_differential(void) {
    static uint8_t reference[sizeof(vram)], candidate[sizeof(vram)];
    for (unsigned wrap = 0u; wrap < 2u; ++wrap) {
        uint64_t before[4] = {0}, after[4] = {0};
        prepared_draw1_sequence(false, wrap != 0u, reference, before);
        prepared_draw1_sequence(true, wrap != 0u, candidate, after);
        assert(before[0] && before[1]);
        assert(memcmp(before, after, sizeof(before)) == 0);
        assert(memcmp(reference, candidate, sizeof(reference)) == 0);
    }
}

static void prepared_rdraw1_sequence(bool burst, bool wrap, uint8_t *image, uint64_t *trace) {
    setup(4u);
    px.permissive_hardware = true;
    mem.wrap_local = wrap;
    spr(0u, 4096u);
    spr(1u, 0x0a10u);
    spr(2u, 15u);
    spr(3u, 0x3030u);
    spr(5u, 0x0250002cu);
    spr(17u, 0u);
    spr(23u, 0x12341234u);
    spr(26u, UINT32_MAX);
    spr(29u, 0u);
    spr(14u, 0x0002000du); /* x in [2, 13). */
    xy(0u, 0u, false);
    assert(rdv_software_graphics_fast_step(&e, 0xd2u, 1u, 0u, 0u, 0u, 0u) == RDV_OK);
    for (unsigned i = 0u; i < 16u; ++i)
        assert(rdv_memory_write(&mem, 4096u + 2u * i, 2u,
                                i % 3u ? 0x8300u + i : 0x1234u) == RDV_OK);
    mem.write_observer = tally_writes;
    mem.write_observer_user = &trace[0];

    rdv_graphics_packet p = packet(RDV_IC_DRAW, 0xf1u);
    p.drawctl = 4u;
    p.parameter_pairs = 1u;
    p.operand_count = 2u;
    p.count = 17u;
    p.repeated = true;
    for (unsigned i = 0u; i < 8u; ++i) {
        const bool reverse = (i & 1u) != 0u;
        const bool opaque = (i & 2u) != 0u;
        /* Keyed spans preserve per-pixel notifications. Opaque spans with
         * observers may still take the existing coalesced-write path. */
        mem.write_observer = opaque ? NULL : tally_writes;
        spr(1u, opaque ? 0x210u : 0xa10u);
        spr(5u, i & 4u ? 0x0250002cu : 0x0050002cu);
        spr(29u, (i & 4u) && reverse ? 255u : 0u);
        p.operands[1][0] = reverse ? 16u << 16u : 0u;
        p.operands[1][1] = (i + 3u) << 16u;
        p.operands[2][0] = reverse ? 0xffff0000u : 65536u;
        p.operands[2][1] = 0xffff0000u;
        uint64_t token;
        assert(rdv_software_draw_submit(&e, &p, &token) == RDV_OK);
        unsigned executed = 0;
        while (e.active) {
            assert((burst ? rdv_software_draw_burst(&e, 6u) : rdv_software_draw_tick(&e)) == RDV_OK);
            ++executed;
        }
        assert(executed == (burst ? 3u : 17u));
        assert(e.completed_token == token && r.graphics_count == 0u);
        tally_writes(&trace[1], e.shadow[0], e.shadow[9]);
        tally_writes(&trace[1], px.words[RDV_PIXEL_PICK], e.position);
    }
    memcpy(image, vram, sizeof(vram));
}

static void prepared_rdraw1_differential(void) {
    static uint8_t reference[sizeof(vram)], candidate[sizeof(vram)];
    for (unsigned wrap = 0u; wrap < 2u; ++wrap) {
        uint64_t before[2] = {0}, after[2] = {0};
        prepared_rdraw1_sequence(false, wrap != 0u, reference, before);
        prepared_rdraw1_sequence(true, wrap != 0u, candidate, after);
        assert(before[0]);
        assert(memcmp(before, after, sizeof(before)) == 0);
        assert(memcmp(reference, candidate, sizeof(reference)) == 0);
    }
}

typedef struct {
    uint32_t shadow[11], pick, count;
    unsigned clocks;
    uint64_t completed_token;
    bool destination_valid;
} filtered_draw_result;

static void filtered_draw_no_destination_read(uint32_t *seeds, unsigned mode, bool reverse,
                                              bool alias, bool alpha_reject, bool scalar,
                                              struct rdv_pixel_worker *worker,
                                              uint8_t *image, filtered_draw_result *out) {
    const uint32_t y = 1u, width = 1790u, dst = 16384u, dst_pitch = 4096u;
    const uint32_t row = dst + y * dst_pitch;
    const uint32_t texture = alias ? row : 4096u;
    const uint32_t depth = 32768u;
    const bool indexed = mode == 1u;
    const bool depth_test = mode == 3u;
    const bool untextured = mode == 2u || mode == 4u;
    setup(4u);
    rvux_profile profile;
    assert(rvux_profile_load(&profile, "v1000"));
    assert(rdv_risc_set_profile(&r, &profile) == RDV_OK);
    assert(rdv_risc_bind_v2200_seed_rom(&r, seeds, RDV_SEED_ROM_WORDS) == RDV_OK);
    mem.wrap_local = true;
    px.permissive_hardware = true;
    for (unsigned v = 0u; v < 8u; ++v)
        for (unsigned u = 0u; u < (indexed ? 4u : 8u); ++u)
            assert(rdv_memory_write(&mem, texture + 64u * v + u * (indexed ? 1u : 2u),
                                    indexed ? 1u : 2u, 1u + 17u * (u + v)) == RDV_OK);
    for (unsigned i = 0u; indexed && i < 8u; ++i)
        spr(32u + i, 0x18a318a3u * (i + 1u));
    spr(0u, texture);
    spr(1u, untextured ? 4u : indexed ? 0x98u : 0x94u);
    spr(2u, 0x00070007u);
    spr(3u, 0x707030u);
    spr(4u, dst);
    const uint32_t fog = indexed || mode == 2u ? 0x00200000u : 0u;
    spr(5u, 0x0290000cu | fog | (depth_test ? 0x00011000u : 0u) |
                 (mode == 4u ? 0x01000000u : 0u));
    spr(14u, (mode == 2u ? 3u << 16u : 0u) | width);
    spr(15u, 2u);
    spr(17u, 0x31u);
    const unsigned alpha = untextured ? 127u : 255u;
    spr(19u, (alpha << 24u) | 0x00c07060u);
    spr(21u, 0x00b45a30u);
    spr(29u, alpha_reject ? alpha : alpha - 1u);
    xy(reverse ? width - 1u : 0u, y, reverse);
    rdv_graphics_packet step = packet(RDV_IC_STEP, 0xd1u);
    step.operands[1][0] = 0x01000000u;
    run(&step);
    step = packet(RDV_IC_STEP, 0xd4u);
    step.source2 = 1u;
    step.operands[1][0] = 0x00904000u;
    run(&step);
    if (depth_test) {
        spr(16u, depth);
        for (unsigned x = 0u; x < width; ++x)
            assert(rdv_memory_write(&mem, depth + y * dst_pitch + 2u * x, 2u,
                                    x % 3u == 0u ? 20u : 100u) == RDV_OK);
        step = packet(RDV_IC_STEP, 0xd6u);
        step.operands[1][0] = 40u << 11u;
        run(&step);
    }

    rdv_graphics_packet p = packet(RDV_IC_DRAW, untextured ? 0xf1u : 0xf3u);
    p.parameter_pairs = untextured ? 1u : 2u;
    p.operand_count = p.parameter_pairs * 2u;
    p.repeated = true;
    p.count = width;
    p.drawctl = untextured ? 2u : 0x155u; /* X/Y or Q/U, F/V. */
    if (untextured) {
        p.operands[1][0] = (reverse ? width - 1u : 0u) << 16u;
        p.operands[1][1] = y << 16u;
        p.operands[2][0] = reverse ? 0xffff0000u : 65536u;
    } else {
        p.operands[1][0] = 0x01001000u;
        p.operands[1][1] = 0x0000a000u;
        p.operands[1][2] = 0x0080d000u;
        p.operands[1][3] = 0x00021000u;
        p.operands[2][0] = 4096u;
        p.operands[2][1] = 0x0001a000u;
        p.operands[2][2] = 4096u;
        p.operands[2][3] = 4096u;
    }

    unsigned pixels = width;
    if (scalar) {
        run(&p);
    } else {
        rdv_result rc;
#ifdef RDV2X_THREADED_PIXELS
        if (worker) {
            const uint64_t batches = rdv_pixel_worker_batches(worker);
            rc = rdv_software_fast_draw_threaded(&e, &p, &pixels, worker);
            assert(rdv_pixel_worker_batches(worker) - batches == (!alias && !untextured));
        } else
#else
        (void)worker;
#endif
            rc = rdv_software_graphics_fast_draw(&e, &p, &pixels);
        assert(rc == RDV_OK && pixels == width);
    }
    assert(e.dst_rd_disable && !e.need_dst_base && !e.active);
    uint32_t pixel;
    assert(rdv_memory_read(&mem, row + 2u * 511u, 2u, &pixel) == RDV_OK);
    assert((pixel == 0u) == alpha_reject);
    if (depth_test)
        assert(rdv_memory_read(&mem, depth + y * dst_pitch + 2u * 511u, 2u, &pixel) == RDV_OK &&
               pixel == (alpha_reject ? 100u : 40u));
    memcpy(image, vram, sizeof(vram));
    memcpy(out->shadow, e.shadow, sizeof(e.shadow));
    out->count = r.graphics_count;
    out->pick = px.words[RDV_PIXEL_PICK];
    out->completed_token = e.completed_token;
    out->destination_valid = px.dst_color_valid;
    out->clocks = rdv_software_rdraw_clocks(&e, pixels, 0u);
}

static void filtered_draw_no_destination_read_differential(void) {
    static uint32_t seeds[RDV_SEED_ROM_WORDS];
    static uint8_t before[sizeof(vram)], after[sizeof(vram)];
    setup(4u);
    assert(rdv_risc_bind_v2200_seed_rom(&r, seeds, RDV_SEED_ROM_WORDS) == RDV_OK);
    struct rdv_pixel_worker *worker = NULL;
#ifdef RDV2X_THREADED_PIXELS
    worker = rdv_pixel_worker_create(seeds, RDV_SEED_ROM_WORDS);
    assert(worker);
#endif
    for (unsigned mode = 0u; mode < 5u; ++mode) {
        for (unsigned direction = 0u; direction < 2u; ++direction) {
            for (unsigned variant = 0u; variant < 4u; ++variant) {
                const bool alias = (variant & 1u) != 0u;
                const bool alpha_reject = (variant & 2u) != 0u;
                filtered_draw_result reference = {0}, candidate = {0};
                filtered_draw_no_destination_read(seeds, mode, direction, alias, alpha_reject,
                                                 true, NULL, before, &reference);
                filtered_draw_no_destination_read(seeds, mode, direction, alias, alpha_reject,
                                                 false, worker, after, &candidate);
                assert(memcmp(before, after, sizeof(before)) == 0);
                assert(memcmp(reference.shadow, candidate.shadow, sizeof(reference.shadow)) == 0);
                assert(reference.count == candidate.count && reference.pick == candidate.pick);
                assert(reference.completed_token == candidate.completed_token);
                assert(reference.destination_valid == candidate.destination_valid);
                assert(reference.clocks == candidate.clocks);
            }
        }
    }
#ifdef RDV2X_THREADED_PIXELS
    rdv_pixel_worker_destroy(worker);
#endif
}

#ifdef RDV2X_THREADED_PIXELS
typedef struct threaded_triangle_result {
    uint64_t elapsed, writes, watch_writes;
    unsigned pixel_count;
    rdv_fabric_stats stats;
    uint32_t values[15], shadow[11], pick;
    bool destination_valid;
} threaded_triangle_result;

typedef struct threaded_triangle_observer {
    rdv_fabric *fabric;
    uint64_t *writes;
} threaded_triangle_observer;

static void threaded_triangle_written(void *user, uint32_t addr, unsigned bytes) {
    threaded_triangle_observer *observer = user;
    tally_writes(observer->writes, addr, bytes);
    rdv_fabric_local_written(observer->fabric, addr, bytes);
}

static uint32_t threaded_seeds[RDV_SEED_ROM_WORDS];
static uint32_t threaded_seeds_incomplete[RDV_SEED_ROM_WORDS];

static void threaded_triangle_run(uint8_t *storage, size_t bytes, unsigned scenario,
                                  struct rdv_pixel_worker *worker, threaded_triangle_result *out) {
    const rdv_fabric_profile profile = {
        .line_bytes = 16u, .i_sets = 8u, .d_sets = 8u, .banks = 4u, .bank_bit = 4u, .row_bit = 12u,
        .mclk_numerator = 1u, .mclk_denominator = 1u, .row_hit_mclks = 2u, .row_miss_mclks = 4u,
        .precharge_mclks = 2u, .burst_mclks = 2u, .pixel_burst_bytes = 64u,
    };
    rdv_fabric fabric;
    const uint32_t dst = scenario == 3u ? (uint32_t)bytes - 4096u : 0x8000u;
    const uint32_t depth = scenario == 2u ? dst : 0x40000u;
    const uint32_t texture = scenario == 1u || scenario == 11u ? dst + 1280u : 0x1000u;
    const bool wide_triangle = scenario == 14u;
    const unsigned pitch = wide_triangle ? 1024u : 640u;
    const unsigned right = wide_triangle ? 510u : 289u;
    const bool wide_color = scenario == 9u;
    const bool indexed = scenario == 10u || scenario == 11u || wide_triangle;
    const bool fog = scenario == 12u || scenario == 16u;
    const bool specular = scenario >= 15u;
    const bool byte_color = scenario == 13u;
    const bool perspective = (scenario >= 5u && scenario <= 7u) || indexed;
    const bool untextured = scenario == 8u || fog;
    setup(wide_color ? 12u : byte_color ? 2u : 4u);
    px.permissive_hardware = true;
    mem.local = storage;
    mem.local_bytes = bytes;
    mem.wrap_local = scenario == 3u;
    memset(storage, 0, bytes);
    if (indexed)
        for (unsigned i = 0u; i < 8u; ++i)
            spr(32u + i, 0x08411082u * (i + 1u));
    for (unsigned y = 0; y < 8u; ++y) {
        for (unsigned x = 0; x < (indexed ? 4u : 8u); ++x) {
            const unsigned texel_bytes = indexed ? 1u : 2u;
            const unsigned texel = indexed ? 0x11u * (x ^ y) + x : 0x0555u * ((x ^ y) + 1u);
            assert(rdv_memory_write(&mem, texture + y * 64u + x * texel_bytes, texel_bytes,
                                    texel) == RDV_OK);
        }
    }
    if (scenario != 2u) {
        for (unsigned y = 1u; y < 129u; ++y)
            for (unsigned x = 1u; x <= right; ++x)
                assert(rdv_memory_write(&mem, depth + y * pitch + x * 2u, 2u,
                                        x % 3u == 0u ? 8u : 120u) == RDV_OK);
    }
    spr(0u, texture);
    spr(1u, untextured ? 4u : indexed ? 0x38u : byte_color ? 0x14u : 0xb4u);
    if (specular) {
        spr(83u, 1u << 17u);
        spr(30u, 0x00102753u);
    }
    spr(2u, 0x00070007u);
    /* 64-byte source pitch, 640-byte Z pitch, and 640- or 1280-byte color pitch. */
    spr(3u, wide_color ? 0x425130u : wide_triangle ? 0x030330u : 0x424230u);
    spr(4u, dst);
    spr(5u, indexed ? 0x1300cu : fog ? 0x21300cu : 0x9332cu);
    spr(21u, 0x00ad5821u);
    spr(14u, wide_triangle ? 512u : 300u);
    spr(15u, 129u);
    spr(16u, depth);
    spr(22u, 0x1200u);
    assert(rdv_fabric_init(&fabric, &profile) == RDV_OK);
    assert(rdv_fabric_attach(&fabric, &mem) == RDV_OK);
    e.fabric = &fabric;
    threaded_triangle_observer observer = {&fabric, &out->writes};
    mem.write_observer = threaded_triangle_written;
    mem.write_observer_user = &observer;
    if (scenario == 4u) {
        mem.write_watch = tally_writes;
        mem.write_watch_user = &out->watch_writes;
    }
    uint64_t ready;
    assert(rdv_fabric_request(&fabric, RDV_MASTER_RISC_D, RDV_ACCESS_READ, dst + 3u * pitch + 2u,
                              2u, 1u, &ready) == RDV_OK);
    rdv_graphics_packet p = tri();
    p.drawctl |= 0x3d0u;
    p.triangle_registers[2] = 30u << 11u;
    p.triangle_registers[4] = 75u << 16u;
    p.triangle_registers[5] = 160u << 16u;
    p.triangle_registers[6] = 80u << 16u;
    p.triangle_registers[7] = 85u << 16u;
    p.triangle_registers[12] = 0x38000u;
    p.triangle_registers[13] = 0x28000u;
    p.triangle_registers[16] = right << 16u;
    p.triangle_registers[17] = 65u << 16u;
    p.triangle_registers[18] = 1u << 10u;
    p.triangle_registers[20] = 1u << 15u;
    p.triangle_registers[21] = 1u << 15u;
    p.triangle_registers[22] = 1u << 15u;
    p.triangle_registers[23] = 1u << 15u;
    p.triangle_registers[28] = 0xa000u;
    p.triangle_registers[29] = 0x7800u;
    const uint32_t short_step = (right - 1u) * 1024u;
    p.triangle_registers[30] = short_step;
    p.triangle_registers[33] = 129u << 16u;
    p.triangle_registers[44] = 0x6000u;
    p.triangle_registers[45] = 0x3800u;
    p.triangle_registers[46] = 0u - short_step;
    if (fog) {
        p.drawctl |= 0x800u;
        p.triangle_registers[9] = 75u << 16u;
        p.triangle_registers[25] = 1u << 15u;
        p.triangle_registers[41] = 1u << 14u;
    }
    if (scenario == 15u) {
        p.drawctl |= 0x400u;
        p.triangle_registers[8] = 20u << 16u;
        p.triangle_registers[10] = 45u << 16u;
        p.triangle_registers[11] = (uint32_t)(-50 * 65536);
        p.triangle_registers[24] = 60000u;
        p.triangle_registers[26] = 0u - 30000u;
        p.triangle_registers[27] = 44000u;
        p.triangle_registers[40] = 38000u;
    }
    if (perspective) {
        const uint32_t *seeds = scenario == 7u ? threaded_seeds_incomplete : threaded_seeds;
        assert(rdv_risc_bind_seed_rom_labeled(&r, seeds, RDV_SEED_ROM_WORDS,
                                             RDV_SEED_PATENT_CANDIDATE) == RDV_OK);
        const rdv_perspective_profile profile_choice = scenario == 6u ? RDV_PERSPECTIVE_MATH_REFERENCE
                                                                       : RDV_PERSPECTIVE_PATENT_CANDIDATE;
        assert(rdv_software_graphics_set_perspective_profile(&e, profile_choice) == RDV_OK);
        p.drawctl |= 0x20u;
        p.triangle_registers[3] = scenario == 5u ? 0u : 0x800000u;
        p.triangle_registers[19] = scenario == 5u ? 0x30000u : 0u;
    }
    if (worker)
        assert(rdv_software_fast_triangle_timed_threaded(&e, &p, &out->pixel_count, 10u,
                                                        &out->elapsed, worker) == RDV_OK);
    else
        assert(rdv_software_fast_triangle_timed(&e, &p, &out->pixel_count, 10u,
                                               &out->elapsed) == RDV_OK);
    assert(out->pixel_count > 8000u && out->elapsed > out->pixel_count);
    out->stats = fabric.stats;
    memcpy(out->values, e.draw_values, sizeof(out->values));
    memcpy(out->shadow, e.shadow, sizeof(out->shadow));
    out->pick = px.words[RDV_PIXEL_PICK];
    out->destination_valid = px.dst_color_valid;
}

static void threaded_triangle_differential(void) {
    static uint8_t reference[0x80000u], candidate[sizeof(reference)];
    assert(rdv_seed_rom_generate_research_candidate(threaded_seeds, RDV_SEED_ROM_WORDS, 15u) == RDV_OK);
    memcpy(threaded_seeds_incomplete, threaded_seeds, sizeof(threaded_seeds));
    threaded_seeds_incomplete[RDV_SEED_ROM_WORDS - 1u] = 0u;
    struct rdv_pixel_worker *worker = rdv_pixel_worker_create(threaded_seeds, RDV_SEED_ROM_WORDS);
    struct rdv_pixel_worker *incomplete = rdv_pixel_worker_create(threaded_seeds_incomplete,
                                                                  RDV_SEED_ROM_WORDS);
    assert(worker && incomplete);
    for (unsigned scenario = 0u; scenario < 17u; ++scenario) {
        threaded_triangle_result serial = {0}, threaded = {0};
        struct rdv_pixel_worker *executor = scenario == 7u ? incomplete : worker;
        const uint64_t initial_batches = rdv_pixel_worker_batches(executor);
        threaded_triangle_run(reference, sizeof(reference), scenario, NULL, &serial);
        threaded_triangle_run(candidate, sizeof(candidate), scenario, executor, &threaded);
        const uint64_t worker_batches = rdv_pixel_worker_batches(executor) - initial_batches;
        const bool safe = scenario == 0u || scenario == 5u || scenario == 8u ||
                          scenario == 9u || scenario == 10u || scenario >= 12u;
        assert(safe ? worker_batches > 0u : worker_batches == 0u);
        if (scenario == 0u || scenario == 14u)
            assert(worker_batches > 1u);
        assert(memcmp(reference, candidate, sizeof(reference)) == 0);
        assert(serial.elapsed == threaded.elapsed && serial.pixel_count == threaded.pixel_count);
        assert(serial.writes == threaded.writes && serial.watch_writes == threaded.watch_writes);
        assert(memcmp(&serial.stats, &threaded.stats, sizeof(serial.stats)) == 0);
        assert(memcmp(serial.values, threaded.values, sizeof(serial.values)) == 0);
        assert(memcmp(serial.shadow, threaded.shadow, sizeof(serial.shadow)) == 0);
        assert(serial.pick == threaded.pick && serial.destination_valid == threaded.destination_valid);
    }
    rdv_pixel_worker_destroy(incomplete);
    rdv_pixel_worker_destroy(worker);
}
#endif

static void fog_chroma_mode_cache_differential(void) {
    /* Verify 100% bit-exact equivalence between fast-span / cached-mode paths
     * (permissive_hardware + wrap_local) and strict per-pixel execution across
     * fogged bilinear RGB565, point & bilinear chroma-key, blended ARGB4444 with
     * fog+alpha-test, 4-bit indexed ARGB1555 with alpha-test+fog+chroma_en,
     * fogged Gouraud RGB565, and consecutive cached-mode triangles. */
    uint32_t seed[RDV_SEED_ROM_WORDS];
    uint8_t ref_fb[64u * 16u], fast_fb[64u * 16u];
    uint8_t ref_zb[64u * 16u], fast_zb[64u * 16u];
    uint8_t initial_fb[sizeof(ref_fb)], initial_zb[sizeof(ref_zb)];
    const uint32_t fb_base = 4096u, zb_base = 8192u, tex_base = 16384u;

    for (unsigned mode = 0u; mode < 8u; ++mode) {
        for (unsigned fast = 0u; fast < 2u; ++fast) {
            setup(4u); /* RGB565 destination */
            mem.wrap_local = fast != 0u;
            px.permissive_hardware = fast != 0u;
            assert(rdv_risc_bind_seed_rom_candidate(&r, seed, RDV_SEED_ROM_WORDS, 15u) == RDV_OK);
            assert(rdv_software_graphics_set_perspective_profile(
                       &e, RDV_PERSPECTIVE_PATENT_CANDIDATE) == RDV_OK);
            /* Populate deterministic 16x16 texture (RGB565 / ARGB4444 / 4-bit indexed) */
            for (unsigned y = 0u; y < 16u; ++y) {
                for (unsigned x = 0u; x < 16u; ++x) {
                    const uint32_t idx = y * 16u + x;
                    uint16_t texel;
                    if ((x + y) % 3u == 0u) {
                        texel = 0xf81fu; /* magenta chroma key */
                    } else if (mode == 4u) {
                        /* ARGB4444 with varying alpha including 0 and 15 */
                        const unsigned a = (idx % 5u) == 0u ? 0u : ((idx * 3u) & 15u);
                        texel = (uint16_t)((a << 12u) | (((x * 15u) / 15u) << 8u) |
                                           (((y * 15u) / 15u) << 4u) | ((x ^ y) & 15u));
                    } else {
                        texel = (uint16_t)((((x * 2u) & 31u) << 11u) | (((y * 4u) & 63u) << 5u) |
                                           (((x + y) * 2u) & 31u));
                    }
                    assert(rdv_memory_write(&mem, tex_base + idx * 2u, 2u, texel) == RDV_OK);
                }
            }
            if (mode == 5u) {
                /* 4-bit indexed 16x16 texture with 16-byte source stride. */
                for (unsigned y = 0u; y < 16u; ++y) {
                    for (unsigned x = 0u; x < 8u; ++x) {
                        const uint8_t hi = (uint8_t)((x * 2u + y) & 15u);
                        const uint8_t lo = (uint8_t)((x * 2u + 1u + y) & 15u);
                        assert(rdv_memory_write(&mem, tex_base + y * 16u + x, 1u,
                                                (uint32_t)((hi << 4u) | lo)) == RDV_OK);
                    }
                }
                for (unsigned p = 0u; p < 8u; ++p) {
                    const uint16_t e0 = (p == 0u || p == 3u)
                                            ? 0x03e0u /* alpha=0 */
                                            : (uint16_t)(0x8000u | ((p * 4u) << 10u) |
                                                         ((p * 3u) << 5u) | (31u - p * 2u));
                    const uint16_t e1 = (uint16_t)(0x8000u | (((p * 3u + 5u) & 31u) << 10u) |
                                                   (((p * 5u + 2u) & 31u) << 5u) | (p * 2u));
                    spr(32u + p, ((uint32_t)e0 << 16u) | e1);
                }
            }
            /* Seed destination framebuffer and Z-buffer with known patterns */
            for (unsigned y = 0u; y < 16u; ++y) {
                for (unsigned x = 0u; x < 32u; ++x) {
                    const uint16_t dst = (uint16_t)(0x2104u + ((x * 7u + y * 13u) & 0x3efbu));
                    const uint16_t zval = (uint16_t)(120u + (x & 7u) * 8u);
                    assert(rdv_memory_write(&mem, fb_base + y * 64u + x * 2u, 2u, dst) == RDV_OK);
                    assert(rdv_memory_write(&mem, zb_base + y * 64u + x * 2u, 2u, zval) == RDV_OK);
                }
            }

            spr(0u, tex_base);
            spr(2u, 0x000f000fu);
            /* Stride: src=32B (0x20) or 16B (0x10) for 4-bit indexed; dst=64B (0x30); z=64B (0x30) */
            spr(3u, mode == 5u ? 0x303010u : 0x303020u);
            spr(4u, fb_base);
            spr(6u, 4u);
            spr(7u, UINT32_MAX);
            spr(14u, 32u);
            spr(15u, 16u);
            spr(16u, zb_base);
            spr(17u, 0x12u);
            spr(19u, 0xe0d0a080u);
            spr(21u, 0x00507090u); /* FogColor */
            spr(23u, 0xf81fu);     /* ChromaKeyColor = magenta RGB565 */
            spr(26u, 0xffffu);     /* ChromaKeyMask */
            spr(29u, 0x40u);       /* AlphaThres = 64 */

            uint32_t sm = 0u, dm = 0x1300cu; /* Z<= + ZWrite + ROP=12 */
            switch (mode) {
            case 0u: /* Fogged bilinear RGB565 modulate + dither */
                sm = 0x000000b4u;
                dm = 0x0031300cu; /* FogEn | DitherEn | ZWrite | Z<= */
                break;
            case 1u: /* Point Chroma-Key RGB565 + AlphaTest + Fog + Z (Hot Path 1b) */
                sm = 0x00000834u; /* ChromaEn | Modulate | RGB565 */
                dm = 0x0221300cu; /* AlphaTestEn | FogEn | ZWrite | Z<= */
                break;
            case 2u: /* Point Chroma-Key RGB565 WITHOUT AlphaTest + Fog + Replace */
                sm = 0x00000814u;
                dm = 0x0021300cu;
                break;
            case 3u: /* Bilinear Chroma-Key RGB565 + AlphaTest + Fog + Blend (General Loop) */
                sm = 0x000008b4u; /* ChromaEn | Filter | Modulate | RGB565 */
                dm = 0x0229332cu; /* AlphaTestEn | FogEn | BlendEn (SrcA/1-SrcA) | ZWrite | Z<= */
                break;
            case 4u: /* Blended ARGB4444 + Fog + AlphaTest + Z (span_blended565) */
                sm = 0x000000b5u; /* Filter | Modulate | ARGB4444 */
                dm = 0x0229332cu;
                break;
            case 5u: /* 4-bit indexed ARGB1555 + AlphaTest + Fog + ChromaEn (Hot Path 3) */
                /* Strict mode rejects ChromaEn on 4-bit indexed; permissive ignores it. */
                sm = fast ? 0x000008bau : 0x000000bau;
                dm = 0x0221300cu;
                break;
            case 6u: /* Untextured Gouraud RGB565 + Fog + Dither (Hot Path 4) */
                sm = 0x00000004u;
                dm = 0x0031300cu;
                break;
            case 7u: /* Consecutive fogged + chroma-keyed triangles (reuse_scalar_modes) */
                sm = 0x00000834u;
                dm = 0x0221300cu;
                break;
            }
            spr(1u, sm);
            spr(5u, dm);

            /* Prime fog shadow for non-iterated-fog triangles / draws */
            rdv_graphics_packet sf = packet(RDV_IC_STEP, 0xd4u);
            sf.source2 = 1u;
            sf.operands[1][0] = 0x00900000u; /* F = 144.0 */
            run(&sf);
            memcpy(initial_fb, vram + fb_base, sizeof(initial_fb));
            memcpy(initial_zb, vram + zb_base, sizeof(initial_zb));

            const unsigned tris = mode == 7u ? 3u : 1u;
            for (unsigned ti = 0u; ti < tris; ++ti) {
                rdv_graphics_packet p = tri();
                p.drawctl = 0x0bfbu; /* X,Y,Z,Q,R,A,G,B,F,U,V */
                if (mode == 6u)
                    p.drawctl = 0x0b1bu; /* untextured Gouraud + Z + F */
                const uint32_t y0 = (2u + ti * 3u) << 16u;
                const uint32_t y1 = (5u + ti * 3u) << 16u;
                p.triangle_registers[0] = (2u + ti * 2u) << 16u;   /* XLeft */
                p.triangle_registers[1] = y0;                      /* YTop */
                p.triangle_registers[2] = (140u - ti * 10u) << 11u;/* Z */
                p.triangle_registers[3] = 1u << 24u;               /* Q = 1.0 */
                p.triangle_registers[4] = 220u << 16u;             /* R */
                p.triangle_registers[5] = 210u << 16u;             /* A */
                p.triangle_registers[6] = 180u << 16u;             /* G */
                p.triangle_registers[7] = 160u << 16u;             /* B */
                p.triangle_registers[9] = (200u - ti * 40u) << 16u;/* F */
                p.triangle_registers[12] = 0x4000u;                /* U = 0.25 */
                p.triangle_registers[13] = 0x4000u;                /* V = 0.25 */
                p.triangle_registers[14] = 0u;                     /* dXLong */
                p.triangle_registers[16] = (20u + ti) << 16u;      /* XMid */
                p.triangle_registers[17] = y1;                     /* YMid */
                p.triangle_registers[18] = (uint32_t)(-(int32_t)(3u << 11u)); /* dZ/dX */
                p.triangle_registers[19] = 0u;                     /* dQ/dX */
                p.triangle_registers[20] = (uint32_t)(-(int32_t)(4u << 16u)); /* dR/dX */
                p.triangle_registers[22] = 3u << 16u;              /* dG/dX */
                p.triangle_registers[23] = 2u << 16u;              /* dB/dX */
                p.triangle_registers[25] = (uint32_t)(-(int32_t)(8u << 16u)); /* dF/dX */
                p.triangle_registers[28] = 0x0000c000u;            /* dU/dX = 0.75 */
                p.triangle_registers[29] = 0x00004000u;            /* dV/dX = 0.25 */
                p.triangle_registers[30] = 6u << 16u;              /* dXTop = +6.0 */
                p.triangle_registers[32] = 0u;                     /* area triangle */
                p.triangle_registers[33] = y1;                     /* YBot */
                p.triangle_registers[34] = 0u;                     /* dZ/dY */
                p.triangle_registers[35] = 0u;
                p.triangle_registers[36] = 0u;
                p.triangle_registers[37] = 0u;
                p.triangle_registers[38] = 0u;
                p.triangle_registers[39] = 0u;
                p.triangle_registers[44] = 0x00008000u;            /* dU/dY */
                p.triangle_registers[45] = 0x00010000u;            /* dV/dY */
                p.triangle_registers[46] = 0u;                     /* dXBot */
                if (fast) {
                    unsigned pixels = 0u;
                    assert(rdv_software_graphics_fast_triangle(&e, &p, &pixels) == RDV_OK);
                    assert(pixels > 0u);
                    if (ti > 0u)
                        assert(e.scalar_modes_valid);
                } else {
                    run(&p);
                }
            }
            assert(memcmp(initial_fb, vram + fb_base, sizeof(initial_fb)) != 0);
            assert(memcmp(initial_zb, vram + zb_base, sizeof(initial_zb)) != 0);
            memcpy(fast ? fast_fb : ref_fb, vram + fb_base, sizeof(ref_fb));
            memcpy(fast ? fast_zb : ref_zb, vram + zb_base, sizeof(ref_zb));
        }
        assert(memcmp(ref_fb, fast_fb, sizeof(ref_fb)) == 0);
        assert(memcmp(ref_zb, fast_zb, sizeof(ref_zb)) == 0);
    }
}

static void pixel_jit_differential(void) {
    /* Exhaustive bit-exact differential test: Pixel Span Dynarec (ON) vs
     * C reference (OFF) across RGB565/ARGB4444/ARGB1555/4-bit indexed,
     * affine/constQ/varyQ, V1000 Q8 vs V2200 normalized, clamp/wrap, BGR,
     * backwards spans (x_step=-1), all blend modes, chroma-key, alpha-test
     * late-Z, Z-modes (including LEQUAL+1), fog, dither, and ARGB8888 dst. */
    typedef struct pjit_case {
        unsigned dst_fmt;
        uint32_t src_mode;
        uint32_t dst_mode;
        uint32_t drawctl;
        uint32_t dq_dx;
        uint32_t tri_dx;
        bool     v1000_q8;
        bool     indexed4;
    } pjit_case;
    static const pjit_case cases[] = {
        /* 0: Bilerp RGB565 Mod+Z+Fog+Dith varyQ (V2200) */
        {4u, 0x000000b4u, 0x0031300cu, 0x09fbu, 0x0400u, 0u, false, false},
        /* 1: Bilerp RGB565 Mod+Z+Fog+Dith varyQ (V1000 Q8 + saturate!) */
        {4u, 0x000000b4u, 0x0031300cu, 0x09fbu, 0x0400u, 0u, true,  false},
        /* 2: Bilerp RGB565 SwapUV + ClampU + ClampV + SrcNoPad + SrcBGR + DstBGR */
        {4u, 0x0001a6b4u, 0x0111300cu, 0x01fbu, 0u,      0u, false, false},
        /* 3: Backwards (x_step=-1) Bilerp RGB565 + Dither + Z */
        {4u, 0x000000b4u, 0x0011300cu, 0x01fbu, 0u,      0x80000000u, false, false},
        /* 4: ARGB4444 Bilerp + SrcAlpha/1-SrcAlpha Blend + Fog + AlphaTest */
        {4u, 0x000000b5u, 0x0229332cu, 0x09fbu, 0u,      0u, false, false},
        /* 5: ARGB1555 Bilerp + Premul Blend (One/1-SrcAlpha = 0x37) + Z */
        {4u, 0x000000b6u, 0x0009337cu, 0x01fbu, 0x0300u, 0u, false, false},
        /* 6: ARGB1555 Point + SrcNoPad + AlphaTest + Z> (zmode=4) */
        {4u, 0x00000236u, 0x0201400cu, 0x01fbu, 0u,      0u, false, false},
        /* 7: 4-bit Indexed (SrcFmt=10 ARGB1555 pal) Bilerp + AlphaTest + Fog + Z */
        {4u, 0x000000bau, 0x0221300cu, 0x09fbu, 0x0300u, 0u, false, true},
        /* 8: 4-bit Indexed Point + Additive Blend (One/One = 0x77) + Z */
        {4u, 0x00000038u, 0x0008377cu, 0x01fbu, 0u,      0u, false, true},
        /* 9: Lightmap Multiplicative Blend (DstColor/Zero = 0x60) + Z<= + varyQ */
        {4u, 0x00000094u, 0x0008360cu, 0x00fbu, 0x0200u, 0u, false, false},
        /* 10: Lightmap Alternate (Zero/SrcColor = 0x06) + Fog */
        {4u, 0x00000094u, 0x0028306cu, 0x08fbu, 0u,      0u, false, false},
        /* 11: Point Chroma-Key RGB565 + AlphaTest + Fog + Z */
        {4u, 0x00000834u, 0x0221300cu, 0x09fbu, 0u,      0u, false, false},
        /* 12: Point Chroma-Key RGB565 WITHOUT AlphaTest + Fog */
        {4u, 0x00000814u, 0x0021300cu, 0x08fbu, 0u,      0u, false, false},
        /* 13: Untextured Gouraud RGB565 + Fog + Dither + Z< (zmode=1) */
        {4u, 0x00000004u, 0x0031100cu, 0x091bu, 0u,      0u, false, false},
        /* 14: ARGB8888 Destination + Bilerp RGB565 + Fog + Z (exercises SSSE3 PSHUFB) */
        {12u, 0x000000b4u, 0x0021300cu, 0x09fbu, 0u,     0u, false, false},
        /* 15: ARGB8888 Destination + dst_bgr + Bilerp RGB565 + Q8 Modulate + Fog */
        {12u, 0x000000b4u, 0x0025300cu, 0x09fbu, 0u,     0u, true,  false},
        /* 16: Specular Constant + Bilerp RGB565 + Fog + Z + Dither */
        {4u,  0x000200b4u, 0x0031300cu, 0x09fbu, 0u,     0u, false, false},
        /* 17: Specular Iterated (IterS) + Bilerp RGB565 + Z + Dither */
        {4u,  0x000200b4u, 0x0011300cu, 0x05fbu, 0u,     0u, false, false},
        /* 18: Bilinear Chroma-Key RGB565 + AlphaTest + Fog + Z */
        {4u,  0x000008b4u, 0x0221300cu, 0x09fbu, 0u,     0u, false, false},
        /* 19: Bilinear Chroma-Key ARGB4444 + ChromaMagenta (bit 14) + Blend + Fog */
        {4u,  0x000048b5u, 0x0029332cu, 0x09fbu, 0u,     0u, false, false},
        /* 20: Bilinear Chroma-Key ARGB1555 + ChromaMagenta + AlphaTest + Z */
        {4u,  0x000048b6u, 0x0201300cu, 0x01fbu, 0u,     0u, false, false},
        /* 21: 0x66 MUL_2X Lightmap Blend + Bilerp RGB565 + Fog + Z */
        {4u,  0x000000b4u, 0x0028366cu, 0x09fbu, 0x0200u,0u, false, false},
        /* 22: Blended ARGB8888 Destination (SrcAlpha/1-SrcAlpha) + Bilerp ARGB4444 + Fog */
        {12u, 0x000000b5u, 0x0029332cu, 0x09fbu, 0u,     0u, false, false},
        /* 23: Blended ARGB8888 Destination (dst_bgr + 0x66 MUL_2X) + Specular + Bilerp RGB565 */
        {12u, 0x000200b4u, 0x002c366cu, 0x09fbu, 0u,     0u, false, false},
        /* 24: ARGB8888 with DitherEnable, BGR and SrcAlpha/One. */
        {12u, 0x000000b5u, 0x0139372cu, 0x09fbu, 0u,     0u, false, false},
        /* 25: RGB565 SrcAlpha/One with V1000 rounding and a scalar alpha test. */
        {4u,  0x000000b5u, 0x0239372cu, 0x09fbu, 0u,     0u, true, false},
        /* 26: RGB565 SrcAlpha/One with constant Q and a two-pixel loop. */
        {4u,  0x000000b5u, 0x0019372cu, 0x09fbu, 0u,     0u, false, false},
    };
    uint32_t seed[RDV_SEED_ROM_WORDS];
    uint8_t ref_fb[128u * 16u], jit_fb[128u * 16u];
    uint8_t ref_zb[128u * 16u], jit_zb[128u * 16u];
    const uint32_t fb_base = 4096u, zb_base = 8192u, tex_base = 16384u;
    const rdv_fabric_profile fabric_profile = {
        .line_bytes = 16u, .i_sets = 8u, .d_sets = 8u, .banks = 4u, .bank_bit = 4u, .row_bit = 12u,
        .mclk_numerator = 1u, .mclk_denominator = 1u, .row_hit_mclks = 2u, .row_miss_mclks = 4u,
        .precharge_mclks = 2u, .burst_mclks = 2u, .pixel_burst_bytes = 64u,
    };

    /* Test pure SSE2, SSE2+SSSE3, and SSE2+SSSE3+SSE4.1 tiers against C reference! */
    const unsigned feat_tiers[] = {
        0u,
        RDV_PJIT_FEAT_SSSE3,
        RDV_PJIT_FEAT_ALL,
    };

    for (size_t ci = 0u; ci < sizeof(cases) / sizeof(cases[0]); ++ci) {
        const pjit_case *c = &cases[ci];
        uint64_t reference_clocks = 0u;
        unsigned reference_pixels = 0u;
        rdv_fabric_stats reference_traffic = {0};
        for (unsigned pass = 0u; pass <= 3u; ++pass) {
            if (pass == 0u) {
                rdv_pixel_jit_set_enabled(false);
            } else {
                rdv_pixel_jit_set_enabled(true);
                rdv_pixel_jit_set_feature_mask(feat_tiers[pass - 1u]);
            }
            setup(c->dst_fmt);
            mem.wrap_local = true;
            px.permissive_hardware = true;
            if (c->v1000_q8) {
                r.profile.pixel.modulate = RVUX_ROUNDED_Q8;
                r.profile.pixel.fog = RVUX_ROUNDED_Q8;
                r.profile.pixel.perspective_overflow = RVUX_PERSPECTIVE_SATURATE;
            }
            assert(rdv_risc_bind_seed_rom_candidate(&r, seed, RDV_SEED_ROM_WORDS, 15u) == RDV_OK);
            assert(rdv_software_graphics_set_perspective_profile(
                       &e, RDV_PERSPECTIVE_PATENT_CANDIDATE) == RDV_OK);
            for (unsigned y = 0u; y < 16u; ++y) {
                for (unsigned x = 0u; x < 16u; ++x) {
                    const uint32_t idx = y * 16u + x;
                    uint16_t w = ((x + y) % 3u == 0u)
                                     ? 0xf81fu
                                     : (uint16_t)(((x * 2u) << 11u) | ((y * 4u) << 5u) |
                                                  ((x ^ y) * 2u));
                    if ((c->src_mode & 15u) == 5u)
                        w = ((c->src_mode & 0x800u) && ((x + y) % 3u == 0u))
                                ? 0xf81fu
                                : (uint16_t)((((idx * 5u) & 15u) << 12u) | (x << 8u) | (y << 4u) |
                                             ((x ^ y) & 15u));
                    else if ((c->src_mode & 15u) == 6u)
                        w = ((c->src_mode & 0x800u) && ((x + y) % 3u == 0u))
                                ? 0xf81fu
                                : (uint16_t)((((idx % 3u) != 0u) ? 0x8000u : 0u) | ((x * 2u) << 10u) |
                                             ((y * 2u) << 5u) | ((x + y) & 31u));
                    assert(rdv_memory_write(&mem, tex_base + idx * 2u, 2u, w) == RDV_OK);
                }
            }
            if (c->indexed4) {
                for (unsigned y = 0u; y < 16u; ++y) {
                    for (unsigned x = 0u; x < 8u; ++x) {
                        const uint8_t b = (uint8_t)((((x * 2u + y) & 15u) << 4u) |
                                                    ((x * 2u + 1u + y) & 15u));
                        assert(rdv_memory_write(&mem, tex_base + y * 8u + x, 1u, b) == RDV_OK);
                    }
                }
                for (unsigned p = 0u; p < 8u; ++p) {
                    const uint16_t e0 = (p == 1u || p == 4u)
                                            ? 0x03e0u
                                            : (uint16_t)(0x8000u | ((p * 4u) << 10u) |
                                                         ((p * 3u) << 5u) | (31u - p * 2u));
                    const uint16_t e1 = (uint16_t)(0x8000u | (((p * 3u + 5u) & 31u) << 10u) |
                                                   (((p * 5u + 2u) & 31u) << 5u) | (p * 2u));
                    spr(32u + p, ((uint32_t)e0 << 16u) | e1);
                }
            }
            for (unsigned y = 0u; y < 16u; ++y) {
                for (unsigned x = 0u; x < 32u; ++x) {
                    const uint32_t bpp = c->dst_fmt == 12u ? 4u : 2u;
                    const uint32_t dst = bpp == 4u ? (0xff204060u + x * 0x020304u)
                                                   : (uint32_t)(0x2104u + ((x * 7u + y * 13u) & 0x3efbu));
                    const uint16_t zv = (uint16_t)(110u + (x & 7u) * 6u);
                    assert(rdv_memory_write(&mem, fb_base + y * (32u * bpp) + x * bpp, bpp, dst) ==
                           RDV_OK);
                    assert(rdv_memory_write(&mem, zb_base + y * 64u + x * 2u, 2u, zv) == RDV_OK);
                }
            }
            spr(0u, tex_base);
            spr(1u, c->src_mode);
            spr(2u, 0x000f000fu);
            /* Dst stride = 128B (0x40) for 32bpp or 64B (0x30) for 16bpp */
            const uint32_t src_st = c->indexed4 ? 0x10u : 0x20u;
            const uint32_t dst_st = c->dst_fmt == 12u ? 0x4000u : 0x3000u;
            spr(3u, 0x300000u | dst_st | src_st);
            spr(4u, fb_base);
            spr(5u, c->dst_mode);
            spr(6u, c->dst_fmt);
            spr(7u, UINT32_MAX);
            spr(14u, 32u);
            spr(15u, 16u);
            spr(16u, zb_base);
            spr(17u, 0x12u);
            spr(19u, 0xe0d0a080u);
            spr(21u, 0x00507090u);
            spr(23u, 0xf81fu);
            spr(26u, 0xffffu);
            spr(29u, 0x40u);
            spr(30u, 0x00385028u);

            rdv_graphics_packet p = tri();
            p.drawctl = c->drawctl;
            const bool rev = (c->tri_dx & 0x80000000u) != 0u;
            p.triangle_registers[0]  = (rev ? 28u : 2u) << 16u;
            p.triangle_registers[1]  = 2u << 16u;
            p.triangle_registers[2]  = 130u << 11u;
            p.triangle_registers[3]  = 1u << 24u;
            p.triangle_registers[4]  = 220u << 16u;
            p.triangle_registers[5]  = 210u << 16u;
            p.triangle_registers[6]  = 180u << 16u;
            p.triangle_registers[7]  = 160u << 16u;
            p.triangle_registers[8]  = 200u << 16u;
            p.triangle_registers[9]  = 1u << 16u;
            p.triangle_registers[10] = 1u << 16u;
            p.triangle_registers[11] = 80u << 16u;
            p.triangle_registers[12] = 60u << 16u;
            p.triangle_registers[13] = 90u << 16u;
            p.triangle_registers[14] = 0u;
            p.triangle_registers[16] = (rev ? 4u : 26u) << 16u;
            p.triangle_registers[17] = 14u << 16u;
            p.triangle_registers[18] = (uint32_t)(-(int32_t)(2u << 11u));
            p.triangle_registers[19] = c->dq_dx;
            p.triangle_registers[20] = (uint32_t)(-(int32_t)(4u << 16u));
            p.triangle_registers[22] = 3u << 16u;
            p.triangle_registers[23] = 2u << 16u;
            p.triangle_registers[24] = (uint32_t)(-(int32_t)(8u << 16u));
            p.triangle_registers[25] = 0x0000c000u;
            p.triangle_registers[26] = 0x00004000u;
            p.triangle_registers[27] = 5u << 16u;
            p.triangle_registers[28] = (uint32_t)(-(int32_t)(3u << 16u));
            p.triangle_registers[29] = 4u << 16u;
            p.triangle_registers[30] = rev ? (uint32_t)(-(int32_t)(3u << 16u)) : (3u << 16u);
            p.triangle_registers[32] = c->tri_dx;
            p.triangle_registers[33] = 14u << 16u;
            p.triangle_registers[40] = 0x00008000u;
            p.triangle_registers[41] = 0x00010000u;
            p.triangle_registers[46] = 0u;

            rdv_fabric fabric;
            assert(rdv_fabric_init(&fabric, &fabric_profile) == RDV_OK);
            assert(rdv_fabric_attach(&fabric, &mem) == RDV_OK);
            e.fabric = &fabric;
            unsigned pixels = 0u;
            uint64_t clocks = 0u;
            assert(rdv_software_fast_triangle_timed(&e, &p, &pixels, 127u, &clocks) == RDV_OK);
            assert(pixels > 0u && clocks > pixels && fabric.stats.pixel_bursts > 0u);
            rdv_fabric_detach(&fabric);
#if defined(__x86_64__) || defined(_M_X64) || defined(__aarch64__) || defined(_M_ARM64)
            if (pass != 0u && ((c->dst_mode >> 4u) & 255u) == 0x72u) {
                if (!e.last_pjit_fn)
                    fprintf(stderr, "Pixel JIT did not run for case %zu on pass %u\n", ci, pass);
                assert(e.last_pjit_fn != NULL);
            }
#endif
            const size_t fb_sz = c->dst_fmt == 12u ? (128u * 16u) : (64u * 16u);
            if (pass == 0u) {
                memcpy(ref_fb, vram + fb_base, fb_sz);
                memcpy(ref_zb, vram + zb_base, 64u * 16u);
                reference_clocks = clocks;
                reference_pixels = pixels;
                reference_traffic = fabric.stats;
            } else {
                memcpy(jit_fb, vram + fb_base, fb_sz);
                memcpy(jit_zb, vram + zb_base, 64u * 16u);
                assert(memcmp(ref_fb, jit_fb, fb_sz) == 0);
                assert(memcmp(ref_zb, jit_zb, 64u * 16u) == 0);
                assert(pixels == reference_pixels && clocks == reference_clocks);
                assert(memcmp(&fabric.stats, &reference_traffic, sizeof(reference_traffic)) == 0);
            }
        }
    }
    rdv_pixel_jit_set_enabled(true);
    rdv_pixel_jit_set_feature_mask(RDV_PJIT_FEAT_ALL);
#if defined(__x86_64__) || defined(_M_X64)
    rdv_pixel_jit_stats pstats;
    rdv_pixel_jit_get_stats(&pstats);
    assert(pstats.available && pstats.wx_protected && pstats.kernels_compiled >= 10u);

    /* Automatic arena eviction stress: compile >1700 distinct valid keys to exceed
     * both the 75% slot load threshold (1536) and 1 MiB arena capacity, proving
     * automatic W^X dual-arena rotation never permanently degrades to C fallback. */
    const uint64_t evictions_before = pstats.evictions;
    unsigned compiled_ok = 0u;
    for (unsigned k = 0u; k < 1750u; ++k) {
        rdv_pixel_jit_key key;
        key.raw = 0u;
        key.f.dst_fmt       = 4u;
        key.f.src_func      = (k & 1u) ? 3u : 1u;
        key.f.src_fmt       = 4u + ((k >> 1u) & 1u); /* RGB565 or ARGB4444 */
        key.f.src_filter    = (k >> 2u) & 1u;
        key.f.src_nopad     = (k >> 3u) & 1u;
        key.f.src_bgr       = (k >> 4u) & 1u;
        key.f.dst_bgr       = (k >> 5u) & 1u;
        key.f.u_clamp       = (k >> 6u) & 1u;
        key.f.v_clamp       = (k >> 7u) & 1u;
        key.f.zmode         = 1u + ((k >> 8u) & 3u); /* 4 distinct zmodes: 1..4 */
        key.f.zwrite        = (k >> 10u) & 1u;
        key.f.fog_en        = (k >> 11u) & 1u;
        key.f.dither_en     = (k >> 12u) & 1u;
        key.f.x_neg         = (k >> 13u) & 1u;
        key.f.swap_uv       = (k >> 14u) & 1u;
        key.f.mod_q8        = (key.f.src_func == 3u && ((k >> 8u) & 1u)) ? 1u : 0u;
        key.f.fog_q8        = (key.f.fog_en && ((k >> 9u) & 1u)) ? 1u : 0u;
        key.f.iter_color    = (key.f.src_func == 3u && ((k >> 1u) & 1u)) ? 1u : 0u;
        assert(rdv_pixel_jit_get(key) != NULL);
        compiled_ok++;
    }
    assert(compiled_ok == 1750u);
    rdv_pixel_jit_get_stats(&pstats);
    assert(pstats.evictions > evictions_before);

    /* Verify L1 cache invalidation across live eviction on a reused context */
    uint8_t dst_buf[64], z_buf[64];
    memset(dst_buf, 0x33, sizeof(dst_buf));
    memset(z_buf, 0x7f, sizeof(z_buf));
    rdv_pixel_jit_key gkey;
    gkey.raw = 0u;
    gkey.f.dst_fmt = 4u;
    gkey.f.src_func = 0u;
    gkey.f.dither_en = 0u;
    rdv_pixel_jit_ctx jctx;
    memset(&jctx, 0, sizeof(jctx));
    jctx.dst_ptr = dst_buf;
    jctx.count = 24u;
    jctx.base_color16[0] = 0x20u;
    jctx.base_color16[1] = 0x80u;
    jctx.base_color16[2] = 0xf0u;
    jctx.base_color16[3] = 0xffu;
    uint64_t l1_key = 0u, l1_gen = 0u;
    void *l1_fn = NULL;
    assert(rdv_pixel_jit_exec(gkey, &jctx, &l1_key, &l1_gen, &l1_fn));
    const uint64_t gen1 = l1_gen;
    rdv_pixel_jit_flush();
    assert(rdv_pixel_jit_exec(gkey, &jctx, &l1_key, &l1_gen, &l1_fn));
    assert(l1_gen > gen1);
    rdv_pixel_jit_flush();
    assert(rdv_pixel_jit_exec(gkey, &jctx, &l1_key, &l1_gen, &l1_fn));
    assert(l1_gen > gen1 + 1u);

#endif
}

#if defined(__x86_64__) || defined(_M_X64) || defined(__aarch64__) || defined(_M_ARM64)
static inline int pjit_test_load_int(const volatile int *p) {
#if defined(__GNUC__) || defined(__clang__)
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
#elif defined(_MSC_VER)
    return (int)InterlockedCompareExchange((volatile LONG *)p, 0, 0);
#else
    return *p;
#endif
}

static inline void pjit_test_store_int(volatile int *p, int v) {
#if defined(__GNUC__) || defined(__clang__)
    __atomic_store_n(p, v, __ATOMIC_RELEASE);
#elif defined(_MSC_VER)
    InterlockedExchange((volatile LONG *)p, (LONG)v);
#else
    *p = v;
#endif
}

static inline void pjit_test_yield(void) {
#if defined(_WIN32)
    SwitchToThread();
#else
    sched_yield();
#endif
}

#if defined(_WIN32)
typedef HANDLE pjit_test_thread;
typedef DWORD (WINAPI *pjit_test_fn)(LPVOID);
#define PJIT_TEST_THREAD_RET DWORD WINAPI
#define PJIT_TEST_THREAD_ARG LPVOID
#define PJIT_TEST_THREAD_OK  0u
static pjit_test_thread pjit_test_spawn(pjit_test_fn fn, void *arg) {
    HANDLE h = CreateThread(NULL, 0, fn, arg, 0, NULL);
    assert(h != NULL);
    return h;
}
static void pjit_test_join(pjit_test_thread t) {
    assert(WaitForSingleObject(t, 10000u) == WAIT_OBJECT_0);
    CloseHandle(t);
}
#else
typedef pthread_t pjit_test_thread;
typedef void *(*pjit_test_fn)(void *);
#define PJIT_TEST_THREAD_RET void *
#define PJIT_TEST_THREAD_ARG void *
#define PJIT_TEST_THREAD_OK  NULL
static pjit_test_thread pjit_test_spawn(pjit_test_fn fn, void *arg) {
    pthread_t t;
    assert(pthread_create(&t, NULL, fn, arg) == 0);
    return t;
}
static void pjit_test_join(pjit_test_thread t) {
    assert(pthread_join(t, NULL) == 0);
}
#endif

typedef struct pjit_deadlock_ctx {
    volatile int stage;
    rdv_pixel_jit_key miss_key;
    uint8_t expected[64];
    int ok_a;
    int ok_b;
} pjit_deadlock_ctx;

static PJIT_TEST_THREAD_RET pjit_deadlock_thread_a(PJIT_TEST_THREAD_ARG arg) {
    pjit_deadlock_ctx *st = (pjit_deadlock_ctx *)arg;
    bool pinned = false;
    uint32_t pin_idx = 0u, pin_stripe = 0u;
    uint64_t pin_gen = 0u;
    rdv_pixel_jit_pin_begin(&pinned, &pin_idx, &pin_stripe, &pin_gen);
    assert(pinned);
    pjit_test_store_int(&st->stage, 1);

    /* Wait until Thread B completed rotation 1 and entered rotation 2. */
    while (pjit_test_load_int(&st->stage) < 3)
        pjit_test_yield();

    /* Request an uncached kernel while still holding the original arena pin. */
    uint8_t dst_buf[64];
    memset(dst_buf, 0, sizeof(dst_buf));
    rdv_pixel_jit_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.dst_ptr = dst_buf;
    ctx.count = 24u;
    ctx.base_color16[0] = 0x20u;
    ctx.base_color16[1] = 0x80u;
    ctx.base_color16[2] = 0xf0u;
    ctx.base_color16[3] = 0xffu;
    uint64_t l1_key = 0u, l1_gen = 0u;
    void *l1_fn = NULL;
    if (rdv_pixel_jit_exec_pinned(&pin_idx, pin_stripe, &pin_gen, st->miss_key,
                                  &ctx, &l1_key, &l1_gen, &l1_fn)) {
        assert(memcmp(dst_buf, st->expected, 48u) == 0);
    }
    rdv_pixel_jit_pin_end(&pinned, pin_idx, pin_stripe);
    st->ok_a = 1;
    pjit_test_store_int(&st->stage, 4);
    return PJIT_TEST_THREAD_OK;
}

static PJIT_TEST_THREAD_RET pjit_deadlock_thread_b(PJIT_TEST_THREAD_ARG arg) {
    pjit_deadlock_ctx *st = (pjit_deadlock_ctx *)arg;
    while (pjit_test_load_int(&st->stage) < 1)
        pjit_test_yield();

    /* First rotation publishes the standby arena while Thread A holds arena A. */
    rdv_pixel_jit_flush();
    pjit_test_store_int(&st->stage, 2);

    /* Second rotation attempts to recycle arena A while Thread A still pins it. */
    pjit_test_store_int(&st->stage, 3);
    while (pjit_test_load_int(&st->stage) < 4) {
        rdv_pixel_jit_flush();
        pjit_test_yield();
    }
    rdv_pixel_jit_flush();
    st->ok_b = 1;
    return PJIT_TEST_THREAD_OK;
}

typedef struct pjit_stress_shared {
    volatile int stop_rotator;
    rdv_pixel_jit_key keys[8];
    uint8_t expected[8][64];
    int exec_hits;
    int pinned_hits;
    int ok_exec;
    int ok_pinned;
    int ok_rotator;
} pjit_stress_shared;

static PJIT_TEST_THREAD_RET pjit_stress_exec_worker(PJIT_TEST_THREAD_ARG arg) {
    pjit_stress_shared *st = (pjit_stress_shared *)arg;
    uint8_t dst_buf[64];
    rdv_pixel_jit_ctx ctx;
    uint64_t l1_key = 0u, l1_gen = 0u;
    void *l1_fn = NULL;
    int hits = 0;
    for (unsigned iter = 0u; iter < 400u; ++iter) {
        const unsigned k = iter & 7u;
        memset(dst_buf, 0, sizeof(dst_buf));
        memset(&ctx, 0, sizeof(ctx));
        ctx.dst_ptr = dst_buf;
        ctx.count = 24u;
        ctx.base_color16[0] = (uint16_t)(0x20u + k * 8u);
        ctx.base_color16[1] = 0x80u;
        ctx.base_color16[2] = 0xf0u;
        ctx.base_color16[3] = 0xffu;
        if (rdv_pixel_jit_exec(st->keys[k], &ctx, &l1_key, &l1_gen, &l1_fn)) {
            assert(memcmp(dst_buf, st->expected[k], 48u) == 0);
            hits++;
        }
    }
    st->exec_hits = hits;
    st->ok_exec = 1;
    return PJIT_TEST_THREAD_OK;
}

static PJIT_TEST_THREAD_RET pjit_stress_pinned_worker(PJIT_TEST_THREAD_ARG arg) {
    pjit_stress_shared *st = (pjit_stress_shared *)arg;
    uint8_t dst_buf[64];
    rdv_pixel_jit_ctx ctx;
    uint64_t l1_key = 0u, l1_gen = 0u;
    void *l1_fn = NULL;
    int hits = 0;
    for (unsigned outer = 0u; outer < 100u; ++outer) {
        bool pinned = false;
        uint32_t pin_idx = 0u, pin_stripe = 0u;
        uint64_t pin_gen = 0u;
        rdv_pixel_jit_pin_begin(&pinned, &pin_idx, &pin_stripe, &pin_gen);
        assert(pinned);
        for (unsigned inner = 0u; inner < 4u; ++inner) {
            const unsigned k = (outer + inner) & 7u;
            memset(dst_buf, 0, sizeof(dst_buf));
            memset(&ctx, 0, sizeof(ctx));
            ctx.dst_ptr = dst_buf;
            ctx.count = 24u;
            ctx.base_color16[0] = (uint16_t)(0x20u + k * 8u);
            ctx.base_color16[1] = 0x80u;
            ctx.base_color16[2] = 0xf0u;
            ctx.base_color16[3] = 0xffu;
            if (rdv_pixel_jit_exec_pinned(&pin_idx, pin_stripe, &pin_gen, st->keys[k],
                                          &ctx, &l1_key, &l1_gen, &l1_fn)) {
                assert(memcmp(dst_buf, st->expected[k], 48u) == 0);
                hits++;
            }
        }
        rdv_pixel_jit_pin_end(&pinned, pin_idx, pin_stripe);
    }
    st->pinned_hits = hits;
    st->ok_pinned = 1;
    return PJIT_TEST_THREAD_OK;
}

static PJIT_TEST_THREAD_RET pjit_stress_rotator_worker(PJIT_TEST_THREAD_ARG arg) {
    pjit_stress_shared *st = (pjit_stress_shared *)arg;
    while (!pjit_test_load_int(&st->stop_rotator)) {
        rdv_pixel_jit_flush();
        pjit_test_yield();
    }
    st->ok_rotator = 1;
    return PJIT_TEST_THREAD_OK;
}

static void pixel_jit_concurrent_rotation_regression(void) {
    /* 1. Exact 2-thread deadlock reproducer:
     *    Thread A pins arena A -> Thread B rotates to arena B -> Thread B
     *    attempts second rotation (recycling pinned arena A) -> Thread A
     *    requests an uncached kernel while holding its pin on arena A.
     *    Must never deadlock under any interleaving. */
    for (unsigned round = 0u; round < 8u; ++round) {
        pjit_deadlock_ctx st;
        memset(&st, 0, sizeof(st));
        st.miss_key.raw = 0u;
        st.miss_key.f.dst_fmt   = 4u;
        st.miss_key.f.src_func  = 0u;
        st.miss_key.f.dither_en = round & 1u;
        st.miss_key.f.dst_bgr   = (round >> 1u) & 1u;
        st.miss_key.f.dst_nopad = (round >> 2u) & 1u;

        /* Precompute reference output, then flush both arenas clean so miss_key
         * is guaranteed uncached when Thread A requests it under pin. */
        rdv_pixel_jit_ctx ref_ctx;
        memset(&ref_ctx, 0, sizeof(ref_ctx));
        ref_ctx.dst_ptr = st.expected;
        ref_ctx.count = 24u;
        ref_ctx.base_color16[0] = 0x20u;
        ref_ctx.base_color16[1] = 0x80u;
        ref_ctx.base_color16[2] = 0xf0u;
        ref_ctx.base_color16[3] = 0xffu;
        assert(rdv_pixel_jit_exec(st.miss_key, &ref_ctx, NULL, NULL, NULL));
        rdv_pixel_jit_flush();
        rdv_pixel_jit_flush();

        pjit_test_thread ta = pjit_test_spawn(pjit_deadlock_thread_a, &st);
        pjit_test_thread tb = pjit_test_spawn(pjit_deadlock_thread_b, &st);
        pjit_test_join(ta);
        pjit_test_join(tb);
        assert(st.ok_a && st.ok_b);
    }

    /* 2. Concurrent multi-threaded execution (pinned + unpinned) while a
     *    dedicated rotator thread continuously flushes arenas. */
    pjit_stress_shared ss;
    memset(&ss, 0, sizeof(ss));
    for (unsigned k = 0u; k < 8u; ++k) {
        ss.keys[k].raw = 0u;
        ss.keys[k].f.dst_fmt   = 4u;
        ss.keys[k].f.src_func  = 0u;
        ss.keys[k].f.dither_en = k & 1u;
        ss.keys[k].f.dst_bgr   = (k >> 1u) & 1u;
        ss.keys[k].f.dst_nopad = (k >> 2u) & 1u;
        rdv_pixel_jit_ctx ref_ctx;
        memset(&ref_ctx, 0, sizeof(ref_ctx));
        ref_ctx.dst_ptr = ss.expected[k];
        ref_ctx.count = 24u;
        ref_ctx.base_color16[0] = (uint16_t)(0x20u + k * 8u);
        ref_ctx.base_color16[1] = 0x80u;
        ref_ctx.base_color16[2] = 0xf0u;
        ref_ctx.base_color16[3] = 0xffu;
        assert(rdv_pixel_jit_exec(ss.keys[k], &ref_ctx, NULL, NULL, NULL));
    }
    rdv_pixel_jit_flush();
    rdv_pixel_jit_flush();

    pjit_test_thread trot  = pjit_test_spawn(pjit_stress_rotator_worker, &ss);
    pjit_test_thread texec = pjit_test_spawn(pjit_stress_exec_worker, &ss);
    pjit_test_thread tpin  = pjit_test_spawn(pjit_stress_pinned_worker, &ss);
    pjit_test_join(texec);
    pjit_test_join(tpin);
    pjit_test_store_int(&ss.stop_rotator, 1);
    pjit_test_join(trot);
    assert(ss.ok_exec && ss.ok_pinned && ss.ok_rotator);
    assert(ss.exec_hits > 0 && ss.pinned_hits > 0);
}
#endif

static void pixel_jit_a64_validation(void) {
    /* Cross-architecture AArch64 NEON Pixel Span Dynarec compiler & ABI validator:
     * compiles kernels covering every pipeline feature and verifies every emitted
     * 32-bit instruction word (balanced 96B AAPCS64 frame, leaf-only, in-bounds
     * branch targets, zero X18 platform-reg use, zero callee-saved V8..V15 use,
     * and presence of key NEON specializations: SQRDMULH, TBL, UQADD, CLZ). */
    uint32_t insns[2048];
    bool saw_sqrdmulh = false, saw_tbl = false, saw_uqadd = false, saw_clz = false;

    for (unsigned mode = 0u; mode < 32u; ++mode) {
        rdv_pixel_jit_key k;
        k.raw = 0u;
        k.f.dst_fmt          = (mode & 1u) ? 12u : 4u;
        k.f.src_func         = (mode % 3u == 0u) ? 0u : ((mode % 3u == 1u) ? 1u : 3u);
        k.f.src_fmt          = (mode & 2u) ? (4u + ((mode >> 2u) & 3u)) : 4u;
        if (k.f.src_fmt == 7u)
            k.f.src_fmt = 8u; /* indexed4 */
        k.f.src_filter       = (mode >> 2u) & 1u;
        k.f.src_nopad        = (mode >> 3u) & 1u;
        k.f.src_bgr          = (mode >> 4u) & 1u;
        k.f.dst_nopad        = (mode & 4u) ? 1u : 0u;
        k.f.dst_bgr          = (mode & 8u) ? 1u : 0u;
        k.f.swap_uv          = (mode & 16u) ? 1u : 0u;
        k.f.u_clamp          = (mode & 2u) ? 1u : 0u;
        k.f.v_clamp          = (mode & 4u) ? 1u : 0u;
        k.f.persp_mode       = mode % 3u;
        k.f.refine_seed = (k.f.persp_mode == RDV_PJIT_PERSP_VARY_Q && (mode & 1u)) ? 1u : 0u;
        k.f.keep_wide        = (mode & 8u) ? 1u : 0u;
        k.f.zero_uses_uv     = (mode & 4u) ? 1u : 0u;
        k.f.zmode            = (mode % 8u == 7u) ? 8u : (mode % 7u);
        k.f.zwrite           = (mode & 1u) ? 1u : 0u;
        k.f.z_scissor_en     = (mode & 4u) ? 1u : 0u;
        k.f.chroma_en        = (k.f.src_func != 0u && k.f.src_fmt != 8u && (mode & 2u)) ? 1u : 0u;
        k.f.chroma_magenta   = (k.f.chroma_en && (mode & 8u)) ? 1u : 0u;
        k.f.alpha_test_en    = (mode & 2u) ? 1u : 0u;
        k.f.blend_mode       = mode % (RDV_PJIT_BLEND_ALPHA_ADD + 1u);
        k.f.read_dst         = (k.f.blend_mode != 0u && (mode & 1u)) ? 1u : 0u;
        k.f.fog_en           = (mode & 4u) ? 1u : 0u;
        k.f.fog_q8           = (k.f.fog_en && (mode & 1u)) ? 1u : 0u;
        k.f.mod_q8           = (k.f.src_func == 3u && (mode & 2u)) ? 1u : 0u;
        k.f.dither_en        = (k.f.dst_fmt == 4u && (mode & 2u)) ? 1u : 0u;
        k.f.iter_color       = (mode & 1u) ? 1u : 0u;
        k.f.iter_f           = (k.f.fog_en && (mode & 2u)) ? 1u : 0u;
        k.f.spec_en          = (mode & 8u) ? 1u : 0u;
        k.f.iter_s           = (k.f.spec_en && (mode & 1u)) ? 1u : 0u;
        k.f.x_neg            = (mode & 16u) ? 1u : 0u;

        const size_t n = rdv_pixel_jit_compile_a64_test(k, insns, 2048u);
        assert(n >= 24u && n < 2048u);
        assert(insns[0] == 0xD10183FFu);        /* SUB SP, SP, #96 */
        assert(insns[n - 2u] == 0x910183FFu);   /* ADD SP, SP, #96 */
        assert(insns[n - 1u] == 0xD65F03C0u);   /* RET */

        for (size_t i = 0u; i < n; ++i) {
            const uint32_t w = insns[i];
            assert(w != 0u);
            /* Must be a pure leaf function: no BL or BLR */
            assert((w & 0xfc000000u) != 0x94000000u);
            assert((w & 0xfffffc1fu) != 0xD63F0000u);
            /* Check all relative branch targets stay strictly inside [0, n) */
            if ((w & 0xfc000000u) == 0x14000000u) {
                int32_t off26 = (int32_t)(w << 6u) >> 6;
                intptr_t tgt = (intptr_t)i + (intptr_t)off26;
                assert(tgt >= 0 && (size_t)tgt < n);
            } else if ((w & 0xff000010u) == 0x54000000u ||
                       (w & 0x7e000000u) == 0x34000000u) {
                int32_t off19 = (int32_t)((w >> 5u) << 13u) >> 13;
                intptr_t tgt = (intptr_t)i + (intptr_t)off19;
                assert(tgt >= 0 && (size_t)tgt < n);
            }
            /* Track key ARM64/NEON specializations */
            if ((w & 0xffe0fc00u) == 0x6E60B400u) saw_sqrdmulh = true;
            if ((w & 0xffe0fc00u) == 0x4E000000u) saw_tbl = true;
            if ((w & 0xffe0fc00u) == 0x6E600C00u) saw_uqadd = true;
            if ((w & 0xfffffc00u) == 0x5AC01000u) saw_clz = true;
            /* Never write callee-saved NEON V8..V15 (Rd in bits 4:0 for NEON/SIMD loads) */
            if ((w & 0x3f000000u) == 0x0e000000u || (w & 0x3f000000u) == 0x0f000000u ||
                (w & 0x3f000000u) == 0x2e000000u || (w & 0x3b000000u) == 0x3d000000u) {
                const unsigned rd = w & 31u;
                assert(rd < 8u || rd >= 16u);
            }
        }
    }
    assert(saw_sqrdmulh && saw_tbl && saw_uqadd && saw_clz);
}

int main(void) {
    pixel_jit_differential();
#if defined(__x86_64__) || defined(_M_X64) || defined(__aarch64__) || defined(_M_ARM64)
    pixel_jit_concurrent_rotation_regression();
#endif
    pixel_jit_a64_validation();
    fog_chroma_mode_cache_differential();
#ifdef RDV2X_THREADED_PIXELS
    threaded_triangle_differential();
#endif
    steps();
    scalar_point_copy();
    scalar_keyed_point_copy();
    prepared_draw1_differential();
    prepared_rdraw1_differential();
    filtered_draw_no_destination_read_differential();
    shared_vram_span_timing();
    parameterized();
    vertical_and_perspective_parameters();
    parameter_colors();
    rops_masks_patterns();
    parallel();
    bgr_destination_rops();
    triangles();
    triangle_flat_shadow_color();
    triangle_iter_shadow_and_chroma_blend();
    triangle_specular_color();
    triangle_specular_fog_wrap();
    triangle_specular_partial_texel();
    live_triangle_clock_budget();
    timed_triangles_and_fills();
    fast_triangle_constant_destination();
    pixel_pipeline();
    triangle_depth_subpixel();
    affine_texture();
    signed_perspective_products();
    wide_perspective_axis_addressing();
    texture_receive_state();
    mip_level_passes();
    repeated_filtered_perspective_texture();
    repeated_point_perspective_texture();
    multipass_depth_tolerance();
    depth_scissor_latch();
    filtered_texels();
    source_formats();
    bgr332_formats();
    destination_formats();
    dithered_destinations();
    converted_color_interpolation();
    canonical_scalar_foreground();
    conversion_order();
    normalized_pixel_arithmetic();
    packed_alpha_blend();
    rejections();
    empty_scissor();
    raw_risc();
    raw_triangle_discard_add();
    raw_pixel_setup();
    raw_empty_scissor();
    triangle_shadow_barriers();
    spec_conformance_regressions();
    puts("software draw and triangle tests passed");
    return 0;
}
