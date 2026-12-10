/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-082: byte-exact functional tests, not hardware measurements.
 */
#include "rdv2x/pixel_registers.h"
#include "rdv2x/software_graphics.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t vram[8192];
static rdv_memory memory;
static rdv_risc risc;
static rdv_software_graphics engine;
static rdv_graphics_interface api;
static unsigned writes;
static void observe(void *user, uint32_t address, unsigned bytes) {
    (void)user;
    (void)address;
    (void)bytes;
    ++writes;
}
static void setup(bool sgram) {
    memset(vram, 0xa5, sizeof(vram));
    memset(&memory, 0, sizeof(memory));
    memory.local = vram;
    memory.local_bytes = sizeof(vram);
    memory.write_observer = observe;
    rdv_risc_init(&risc, RDV_CHIP_V2200, &memory);
    rdv_software_graphics_init(&engine, &risc, sgram);
    api = rdv_software_graphics_interface(&engine);
    rdv_risc_bind_graphics(&risc, &api);
    writes = 0u;
}
static rdv_graphics_packet packet(uint8_t op, unsigned bpp, uint32_t base, uint32_t length) {
    rdv_graphics_packet p;
    memset(&p, 0, sizeof(p));
    p.kind = RDV_IC_FILL;
    p.opcode = op;
    p.base_address = base;
    p.length = length;
    p.fill_registers[0] = bpp;
    p.fill_registers[1] = UINT32_MAX;
    p.fill_registers[2] = 0x12345678u;
    return p;
}
static uint64_t start(rdv_graphics_packet *p) {
    uint64_t token = 0u;
    assert(api.submit(api.user, p, &token) == RDV_OK);
    assert(token != 0u);
    return token;
}
static void finish(uint64_t token, unsigned ticks) {
    bool done = false;
    const unsigned expected_ticks = ticks;
    while (ticks--)
        assert(api.tick(api.user, ticks) == RDV_OK);
    assert(api.poll(api.user, token, &done) == RDV_OK);
    if (!done)
        fprintf(stderr,
                "fill incomplete: opcode=%02x bpp=%u len=%u pos=%u startup=%u expected_ticks=%u "
                "active=%u\n",
                engine.packet.opcode, engine.bytes_per_pixel, engine.packet.length, engine.position,
                engine.fill_startup_remaining, expected_ticks, (unsigned)engine.active);
    assert(done);
}
static void live_fill_clock_budget(void) {
    setup(true);
    rdv_pixel_registers px;
    rdv_pixel_registers_init(&px, &memory);
    rdv_pixel_registers_apply_hardware_defaults(&px);
    rdv_software_graphics_bind_pixels(&engine, &px);
    engine.memory_bytes_per_clock = 8;
    rdv_graphics_packet p = packet(0xe8u, 4u, 8u, 12u);
    const uint64_t token = start(&p);
    bool done = false;
    const unsigned startup = engine.fill_startup_remaining;
    for (unsigned n = 0; n < startup + 5; ++n)
        assert(api.tick(api.user, n) == RDV_OK);
    assert(engine.position == 10);
    assert(api.poll(api.user, token, &done) == RDV_OK && !done);
    assert(api.tick(api.user, startup + 5) == RDV_OK);
    assert(api.poll(api.user, token, &done) == RDV_OK && done);
}
static void profile_pixel_timing(void) {
    setup(true);
    rvux_profile profile;
    assert(rvux_profile_load(&profile, "v2200"));
    assert(rvux_profile_set(&profile, "pixel.e8.startup-wait", 2u));
    assert(rvux_profile_set(&profile, "pixel.e8.beat-clocks", 3u));
    assert(rvux_profile_set(&profile, "pixel.e9.legal", 0u));
    assert(rdv_risc_set_profile(&risc, &profile) == RDV_OK);
    rdv_graphics_packet p = packet(0xe9u, 4u, 8u, 2u);
    uint64_t token = 0u;
    assert(api.submit(api.user, &p, &token) == RDV_ERR_UNIMPLEMENTED && !token);
    p.opcode = 0xe8u;
    token = start(&p);
    for (unsigned cycle = 1u; cycle <= 6u; ++cycle) {
        assert(api.tick(api.user, cycle) == RDV_OK);
        assert(writes == (cycle < 3u ? 0u : cycle < 6u ? 1u : 2u));
    }
    bool complete = false;
    assert(api.poll(api.user, token, &complete) == RDV_OK && complete);
}
static void solid_formats(void) {
    unsigned bpp, i;
    for (bpp = 1u; bpp <= 4u; bpp *= 2u) {
        rdv_graphics_packet p;
        uint64_t t;
        setup(true);
        p = packet(0xe8u, bpp, 8u, 3u);
        p.fill_registers[2] = bpp == 1u ? 0x78787878u : bpp == 2u ? 0x56785678u : 0x12345678u;
        t = start(&p);
        assert(writes == 0u && vram[8] == 0xa5u);
        p.fill_registers[2] = 0u; /* Accepted packet must be immutable. */
        finish(t, 3u);
        for (i = 0u; i < 3u * bpp; ++i) {
            unsigned shift = 8u * (bpp - 1u - i % bpp);
            assert(vram[8u + i] == (uint8_t)(0x12345678u >> shift));
        }
        assert(vram[7] == 0xa5u && vram[8u + 3u * bpp] == 0xa5u && writes == 3u);
    }
}

static void fractional_fill_clock_budget(void) {
    setup(true);
    engine.memory_bytes_per_clock = 8u;
    engine.memory_clock_divisor = 20000u;
    rdv_graphics_packet p = packet(0xe8u, 2u, 8u, 2u);
    const uint64_t token = start(&p);
    bool done = false;
    const unsigned startup = engine.fill_startup_remaining;
    for (unsigned n = 0; n < startup + 4999u; ++n)
        assert(api.tick(api.user, n) == RDV_OK);
    assert(engine.position == 0u);
    assert(api.tick(api.user, startup + 4999u) == RDV_OK && engine.position == 1u);
    assert(api.poll(api.user, token, &done) == RDV_OK && !done);
    for (unsigned n = startup + 5000u; n < startup + 10000u; ++n)
        assert(api.tick(api.user, n) == RDV_OK);
    assert(api.poll(api.user, token, &done) == RDV_OK && done);
}
static void masks(void) {
    rdv_graphics_packet p;
    setup(true);
    p = packet(0xe8u, 4u, 0u, 1u);
    p.fill_registers[1] = 0xff00ff00u;
    finish(start(&p), 1u);
    assert(vram[0] == 0x12u && vram[1] == 0xa5u && vram[2] == 0x56u && vram[3] == 0xa5u);
    setup(false);
    p.fill_registers[1] = 0x010080ffu;
    finish(start(&p), 1u);
    assert(vram[0] == 0x12u && vram[1] == 0xa5u && vram[2] == 0xa5u && vram[3] == 0x78u);
    setup(false);
    p = packet(0xe8u, 1u, 1u, 3u);
    p.fill_registers[2] = 0x78787878u;
    p.fill_registers[1] = 0x00010001u;
    finish(start(&p), 3u);
    assert(vram[0] == 0xa5u && vram[1] == 0x78u && vram[2] == 0xa5u && vram[3] == 0x78u);
}
static void coalesced_solid_words(void) {
    rdv_graphics_packet p;
    bool done;

    setup(true);
    engine.memory_bytes_per_clock = 16u;
    p = packet(0xe8u, 1u, 1u, 8u);
    p.fill_registers[2] = 0x123456efu;
    assert(start(&p) != 0u);
    assert(api.tick(api.user, 0u) == RDV_OK);
    assert(api.poll(api.user, engine.active_token, &done) == RDV_OK && done);
    /* Three prefix pixels and one tail use byte writes; the aligned four-pixel
     * middle is one observed word write. */
    assert(writes == 5u && engine.position == 8u);
    assert(vram[0] == 0xa5u && vram[9] == 0xa5u);
    for (unsigned i = 1u; i <= 8u; ++i)
        assert(vram[i] == (uint8_t)(0x123456efu >> ((3u - (i & 3u)) * 8u)));

    setup(true);
    engine.memory_bytes_per_clock = 16u;
    p = packet(0xe8u, 2u, 2u, 3u);
    p.fill_registers[2] = 0x1234cdefu;
    assert(start(&p) != 0u);
    assert(api.tick(api.user, 0u) == RDV_OK);
    assert(api.poll(api.user, engine.active_token, &done) == RDV_OK && done);
    /* The first pixel is a prefix; the aligned pair is one word write. */
    assert(writes == 2u && engine.position == 3u);
    assert(vram[1] == 0xa5u && vram[2] == 0xcdu && vram[3] == 0xefu && vram[4] == 0x12u &&
           vram[5] == 0x34u && vram[6] == 0xcdu && vram[7] == 0xefu && vram[8] == 0xa5u);

    setup(true);
    engine.memory_bytes_per_clock = 16u;
    p = packet(0xe8u, 1u, 0u, 4u);
    p.fill_registers[2] = 0x123456efu;
    p.fill_registers[1] = 0xff00ffffu;
    assert(start(&p) != 0u);
    assert(api.tick(api.user, 0u) == RDV_OK);
    assert(api.poll(api.user, engine.active_token, &done) == RDV_OK && done);
    /* A partial word mask falls back to per-pixel stores. */
    assert(writes == 3u && engine.position == 4u);
    assert(vram[0] == 0x12u && vram[1] == 0xa5u && vram[2] == 0x56u && vram[3] == 0xefu);
}
/* RDV-EVID-213: the Win9x driver clears one 800-pixel RGB565 row in byte mode. */
static void packed_color_solid_fill(void) {
    for (unsigned fast = 0u; fast < 2u; ++fast) {
        setup(true);
        rdv_graphics_packet p = packet(0xe8u, 1u, 4u, 1600u);
        p.fill_registers[2] = 0x84108410u;
        if (fast) {
            assert(rdv_software_graphics_fast_fill(&engine, &p, NULL, NULL, NULL, 0u, 0u,
                                               NULL, NULL, NULL) == RDV_OK);
        } else {
            engine.memory_bytes_per_clock = 16u;
            finish(start(&p), 100u);
        }
        for (unsigned i = 4u; i < 1604u; i += 2u)
            assert(vram[i] == 0x84u && vram[i + 1u] == 0x10u);
        assert(vram[3] == 0xa5u && vram[1604] == 0xa5u);
    }

    setup(false);
    rdv_graphics_packet p = packet(0xe8u, 1u, 1u, 9u);
    p.fill_registers[2] = 0x12345678u;
    assert(rdv_software_graphics_fast_fill(&engine, &p, NULL, NULL, NULL, 0u, 0u,
                                               NULL, NULL, NULL) == RDV_OK);
    const uint8_t expected[] = {0xa5u, 0x34u, 0x56u, 0x78u, 0x12u, 0x34u, 0x56u,
                                0x78u, 0x12u, 0x34u, 0xa5u};
    assert(memcmp(vram, expected, sizeof(expected)) == 0);

    setup(false);
    p.fill_registers[1] = 0x01000101u;
    assert(rdv_software_graphics_fast_fill(&engine, &p, NULL, NULL, NULL, 0u, 0u,
                                               NULL, NULL, NULL) == RDV_OK);
    const uint8_t masked[] = {0xa5u, 0xa5u, 0x56u, 0x78u, 0x12u, 0xa5u, 0x56u,
                              0x78u, 0x12u, 0xa5u, 0xa5u};
    assert(memcmp(vram, masked, sizeof(masked)) == 0);
}

static void brushes(void) {
    rdv_graphics_packet p;
    unsigned i;
    setup(true);
    p = packet(0xe9u, 1u, 0u, 34u);
    p.fill_registers[2] = 0x78787878u;
    p.fill_registers[8] = 0x80000001u;
    finish(start(&p), 34u);
    for (i = 0u; i < 34u; ++i)
        assert(vram[i] == ((i == 0u || i == 31u || i == 32u) ? 0x78u : 0xa5u));
    setup(true);
    p = packet(0xecu, 2u, 0u, 10u);
    p.fill_registers[3] = 7u;
    p.fill_registers[8] = 0x01020304u;
    p.fill_registers[9] = 0x05060708u;
    p.fill_registers[10] = 0x090a0b0cu;
    p.fill_registers[11] = 0x0d0e0f10u;
    finish(start(&p), 13u); /* cbrush16 startup: 3 clocks. */
    assert(vram[0] == 0x0fu && vram[1] == 0x10u && vram[2] == 1u && vram[3] == 2u);
    assert(vram[18] == 1u && vram[19] == 2u);
    setup(true);
    p = packet(0xeau, 1u, 0u, 3u);
    p.fill_registers[3] = 31u;
    p.fill_registers[8] = 1u;
    p.fill_registers[9] = 0x40000000u;
    finish(start(&p), 5u); /* mblt: ceil((31+3)/32)=2 clocks. */
    assert(vram[0] == 0x78u && vram[1] == 0xa5u && vram[2] == 0x78u);
}
static void fifo_and_halt(void) {
    rdv_graphics_packet p;
    uint64_t t;
    bool done;
    setup(true);
    p = packet(0xefu, 1u, 0u, 5u);
    p.fill_registers[3] = 1u;
    p.fill_registers[0] |= 0x80u;
    p.fill_registers[2] = 0x22222222u;
    t = start(&p);
    risc.graphics_fill.valid = true;
    risc.graphics_fill.token = t;
    assert(risc.halted);
    assert(rdv_risc_graphics_tick(&risc) == RDV_OK && writes == 0u);
    assert(rdv_fifo_push(&risc.input, 0x11223344u));
    assert(rdv_fifo_push(&risc.input, 0x55667788u));
    for (unsigned i = 0u; i < 5u; ++i)
        assert(rdv_risc_graphics_tick(&risc) == RDV_OK);
    assert(!rdv_risc_graphics_busy(&risc));
    assert(vram[0] == 0xa5u && vram[1] == 0x33u && vram[2] == 0x44u && vram[3] == 0x55u &&
           vram[4] == 0x66u);
    assert(risc.input.size == 0u);
    assert(api.poll(api.user, t, &done) == RDV_OK && done);
    setup(true);
    p = packet(0xe7u, 2u, 0u, 3u);
    p.fill_registers[8] = 0x11111111u;
    assert(rdv_fifo_push(&risc.input, 0xa0000000u));
    finish(start(&p), 3u);
    assert(vram[0] == 0x56u && vram[1] == 0x78u && vram[2] == 0x11u && vram[3] == 0x11u &&
           vram[4] == 0x56u);
}
static void rejection(void) {
    rdv_graphics_packet p;
    uint64_t t = 123u;
    bool done;
    setup(true);
    p = packet(0xe8u, 4u, 8192u, 1u);
    assert(api.submit(api.user, &p, &t) == RDV_ERR_MEMORY && t == 123u && !engine.active &&
           writes == 0u);
    p.base_address = 1u;
    assert(api.submit(api.user, &p, &t) == RDV_ERR_ALIGNMENT);
    p.base_address = 0u;
    p.fill_registers[0] = 3u;
    assert(api.submit(api.user, &p, &t) == RDV_ERR_CONFIG);
    p = packet(0xedu, 4u, 0u, 1u);
    assert(api.submit(api.user, &p, &t) == RDV_ERR_CONFIG);
    p = packet(0xeau, 1u, 0u, 255u);
    p.fill_registers[3] = 63u;
    assert(api.submit(api.user, &p, &t) == RDV_ERR_CONFIG);
    p = packet(0xe8u, 1u, 8191u, 1u);
    t = start(&p);
    assert(api.submit(api.user, &p, &t) == RDV_STALL_DEPENDENCY && writes == 0u);
    finish(t, 1u);
    assert(vram[8191] == 0x78u);
    assert(api.poll(api.user, 999u, &done) == RDV_ERR_CONFIG);
    rdv_software_graphics_reset(&engine);
    assert(!engine.active && engine.risc == &risc);
}
static void brush_format_matrix(void) {
    unsigned op, bpp, i, j;
    for (op = 0xecu; op <= 0xeeu; ++op) {
        unsigned width = op == 0xecu ? 8u : op == 0xedu ? 16u : 32u;
        for (bpp = 1u; bpp <= 4u; bpp *= 2u) {
            rdv_graphics_packet p;
            if (width * bpp > 32u)
                continue;
            setup(true);
            p = packet((uint8_t)op, bpp, 4u, width + 2u);
            p.fill_registers[3] = width - 1u;
            for (i = 0u; i < 8u; ++i)
                p.fill_registers[8u + i] = (i * 4u + 1u) << 24u | (i * 4u + 2u) << 16u |
                                           (i * 4u + 3u) << 8u | (i * 4u + 4u);
            /* Table 2.11d: initial brush load takes a real setup period. */
            {
                const unsigned startup = op == 0xecu   ? (bpp == 1u   ? 1u
                                                          : bpp == 2u ? 3u
                                                                      : 7u)
                                         : op == 0xedu ? (bpp == 1u ? 3u : 7u)
                                                       : 7u;
                finish(start(&p), width + 2u + startup);
            }
            for (i = 0u; i < width + 2u; ++i)
                for (j = 0u; j < bpp; ++j)
                    assert(vram[4u + i * bpp + j] ==
                           (uint8_t)(((i + width - 1u) % width) * bpp + j + 1u));
            assert(vram[3] == 0xa5u && vram[4u + (width + 2u) * bpp] == 0xa5u);
        }
    }
}
static void fifo_format_matrix(void) {
    unsigned bpp, i;
    for (bpp = 1u; bpp <= 4u; bpp *= 2u) {
        rdv_graphics_packet p;
        uint64_t token;
        setup(true);
        p = packet(0xefu, bpp, 0u, 8u / bpp);
        token = start(&p);
        for (i = 0u; i < 10u; ++i)
            assert(api.tick(api.user, i) == RDV_OK);
        assert(engine.position == 0u && writes == 0u);
        assert(rdv_fifo_push(&risc.input, 0x01020304u));
        for (i = 0u; i < 4u / bpp; ++i)
            assert(api.tick(api.user, i) == RDV_OK);
        assert(engine.position == 4u / bpp);
        assert(api.tick(api.user, 0u) == RDV_OK && engine.position == 4u / bpp);
        assert(rdv_fifo_push(&risc.input, 0x05060708u));
        finish(token, 4u / bpp);
        for (i = 0u; i < 8u; ++i)
            assert(vram[i] == i + 1u);
    }
    setup(true);
    {
        rdv_graphics_packet p = packet(0xebu, 1u, 0u, 34u);
        p.fill_registers[3] = 31u;
        assert(rdv_fifo_push(&risc.input, 1u));
        assert(rdv_fifo_push(&risc.input, 0x80000001u));
        assert(rdv_fifo_push(&risc.input, 0u));
        finish(start(&p), 37u); /* mblt load: ceil((31+34)/32)=3. */
        for (i = 0u; i < 34u; ++i)
            assert(vram[i] == ((i == 0u || i == 1u || i == 32u) ? 0x78u : 0xa5u));
        assert(risc.input.size == 0u);
    }
}
static void risc_program(void) {
    unsigned i;
    uint64_t submissions;
    setup(true);
    /* Actual ISA decode/operand capture/retirement and asynchronous HALT.
     * Fill parameter registers are preloaded, not synthetic pixel commands. */
    risc.gpr[128] = 2u;
    risc.gpr[129] = UINT32_MAX;
    risc.gpr[130] = 0x56785678u;
    risc.gpr[160] = 0x100u;
    risc.gpr[161] = 64u;
    risc.gpr[176] = 128u;
    assert(rdv_memory_write(&memory, 0u, 4u, 0xe890a0b0u) == RDV_OK);
    assert(rdv_memory_write(&memory, 4u, 4u, 0x6d000000u) == RDV_OK);
    assert(rdv_memory_write(&memory, 8u, 4u, 0u) == RDV_OK);
    assert(rdv_memory_write(&memory, 12u, 4u, 0u) == RDV_OK);
    assert(rdv_memory_write(&memory, 16u, 4u, 0u) == RDV_OK);
    writes = 0u;
    rdv_risc_host_start(&risc, 0u);
    for (i = 0u; i < 100u && !risc.halted; ++i) {
        rdv_result rc = rdv_risc_tick(&risc);
        if (rc != RDV_OK && rc != RDV_HALT && rc != RDV_STALL_DEPENDENCY)
            fprintf(stderr, "raw fill rc=%u pc=%08x ir=%08x\n", (unsigned)rc, risc.fault_pc,
                    risc.fault_ir);
        assert(rc == RDV_OK || rc == RDV_HALT || rc == RDV_STALL_DEPENDENCY);
    }
    assert(risc.halted && !risc.faulted && risc.gpr[144] == 0x180u);
    assert(rdv_risc_graphics_busy(&risc));
    submissions = risc.graphics_submissions;
    for (i = 0u; i < 100u && rdv_risc_graphics_busy(&risc); ++i)
        assert(rdv_risc_graphics_tick(&risc) == RDV_OK);
    assert(!rdv_risc_graphics_busy(&risc) && risc.graphics_submissions == submissions &&
           submissions == 1u);
    for (i = 0u; i < 128u; ++i)
        assert(vram[0x100u + i] == ((i & 1u) ? 0x78u : 0x56u));
    assert(vram[0xff] == 0xa5u && vram[0x180] == 0xa5u && writes == 64u);
}
static rdv_result cpu_cache_wait(void *user, uint32_t address, unsigned bytes, bool instruction,
                                 uint32_t *value, bool *handled) {
    unsigned *calls = user;
    (void)address;
    (void)bytes;
    (void)instruction;
    (void)value;
    (void)handled;
    ++*calls;
    return RDV_STALL_MEMORY;
}
static void gpu_reads_bypass_cpu_cache(void) {
    rdv_graphics_packet p;
    unsigned calls = 0u;
    uint32_t value;
    setup(true);
    memory.read_observer = cpu_cache_wait;
    memory.read_observer_user = &calls;
    assert(rdv_memory_read(&memory, 0u, 4u, &value) == RDV_STALL_MEMORY && calls == 1u);
    p = packet(0xe8u, 4u, 0u, 1u);
    p.fill_registers[1] = 0xff00ff00u;
    finish(start(&p), 1u);
    assert(calls == 1u);
    assert(vram[0] == 0x12u && vram[1] == 0xa5u && vram[2] == 0x56u && vram[3] == 0xa5u);
}
static void parallel_span_clock_budget(void) {
    rdv_pixel_registers pixels;
    const unsigned indices[] = {1u, 3u, 4u, 5u, 6u, 7u, 12u, 14u, 15u, 19u};
    const uint32_t values[] = {0u, 0x3000u, 4096u, 12u, 2u, UINT32_MAX, 0u, 16u, 16u, 0x11223344u};
    rdv_graphics_packet xy, draw;
    uint64_t token;
    setup(true);
    rdv_pixel_registers_init(&pixels, &memory);
    rdv_software_graphics_bind_pixels(&engine, &pixels);
    for (unsigned i = 0u; i < sizeof(indices) / sizeof(indices[0]); ++i)
        assert(rdv_pixel_registers_write(&pixels, (uint8_t)indices[i], values[i]) == RDV_OK);
    memset(&xy, 0, sizeof(xy));
    xy.kind = RDV_IC_STEP;
    xy.opcode = 0xd8u;
    xy.operands[1][0] = 1u << 16u;
    xy.operands[2][0] = 1u << 16u;
    finish(start(&xy), 1u);
    memset(&draw, 0, sizeof(draw));
    draw.kind = RDV_IC_DRAW;
    draw.opcode = 0xe1u;
    draw.repeated = 1u;
    draw.count = 7u;
    token = start(&draw);
    assert(api.tick(api.user, 1u) == RDV_OK);
    /* The unaligned edge completes three pixels, then a full word. */
    assert(engine.position == 3u && engine.active);
    assert(vram[4096] == 0xa5u && vram[4097] == 0x22u && vram[4098] == 0x33u &&
           vram[4099] == 0x44u);
    assert(vram[4100] == 0xa5u);
    finish(token, 1u);
    assert(engine.position == 7u && !engine.active);
    assert(vram[4100] == 0x11u && vram[4103] == 0x44u && vram[4104] == 0xa5u);
}
int main(void) {
    profile_pixel_timing();
    parallel_span_clock_budget();
    gpu_reads_bypass_cpu_cache();
    solid_formats();
    live_fill_clock_budget();
    fractional_fill_clock_budget();
    masks();
    coalesced_solid_words();
    packed_color_solid_fill();
    brushes();
    fifo_and_halt();
    rejection();
    brush_format_matrix();
    fifo_format_matrix();
    risc_program();
    puts("software fill engine tests passed");
    return 0;
}
