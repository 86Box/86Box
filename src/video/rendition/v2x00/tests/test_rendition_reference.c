/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-044/051/089/091: compare against the April 1997 CTRL3221 host
 * register sequences and central-services monitor supplied at test time.
 */
#include "rdv2x/board_bus.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    DEBUG = 0x48, STATE_INDEX = 0x60, STATE_DATA = 0x64,
    HOLD = 2, STEP = 4, STATE_IR = 128, STATE_PC = 129, STATE_S1 = 130,
    FLAG = 37, FIFO = 33, SP = 252, IRA = 253, RA = 254, FP = 255,
    ICACHE_OFF = 8, MONITOR_WORDS = 30
};

static rdv_fabric_profile reference_profile(bool noncoherent) {
    return (rdv_fabric_profile){
        .line_bytes = 16, .shared_line_bytes = 16,
        .i_line_bytes = RDV_V2K_ICACHE_LINE_BYTES,
        .i_sets = RDV_V2K_ICACHE_BYTES / RDV_V2K_ICACHE_LINE_BYTES,
        .d_sets = 64, .banks = 4, .bank_bit = 4, .row_bit = 12,
        .mclk_numerator = 1, .mclk_denominator = 1, .hit_cycles = 1,
        .row_hit_mclks = 2, .row_miss_mclks = 4, .precharge_mclks = 2, .burst_mclks = 2,
        .icache_noncoherent = noncoherent
    };
}

static uint32_t rrr(unsigned op, unsigned d, unsigned s2, unsigned s1) {
    return (op << 24) | (d << 16) | (s2 << 8) | s1;
}

static uint32_t read_native(rdv_board_bus *b, unsigned reg, unsigned width) {
    uint32_t value;
    assert(rdv_board_native_read(b, reg, width, &value) == RDV_OK);
    return value;
}

static void write_native(rdv_board_bus *b, unsigned reg, unsigned width, uint32_t value) {
    assert(rdv_board_native_write(b, reg, width, value) == RDV_OK);
}

static void clock_board(rdv_board_bus *b, unsigned cycles) {
    assert(rdv_board_run_clocks(b, cycles) == RDV_OK);
    assert(!b->device.risc.faulted);
}

static void step(rdv_board_bus *b, unsigned control) {
    const uint64_t issued = b->device.risc.issued;
    write_native(b, DEBUG, 1, control | STEP);
    unsigned polls = 0;
    while (read_native(b, DEBUG, 1) & STEP) {
        assert(++polls <= 100);
        clock_board(b, 1);
    }
    assert((read_native(b, DEBUG, 1) & HOLD) == (control & HOLD));
    assert(b->device.risc.issued == issued + 1);
}

static void force_step(rdv_board_bus *b, uint32_t word) {
    const uint32_t index = read_native(b, STATE_INDEX, 1);
    write_native(b, STATE_INDEX, 1, STATE_IR);
    write_native(b, STATE_DATA, 4, word);
    assert(read_native(b, STATE_DATA, 4) == word);
    step(b, HOLD);
    write_native(b, STATE_INDEX, 1, index);
}

static uint32_t read_rf(rdv_board_bus *b, unsigned reg) {
    const uint32_t index = read_native(b, STATE_INDEX, 1);
    const uint64_t issued = b->device.risc.issued;
    const uint32_t word = rrr(0x10, 0, 0, reg);
    write_native(b, STATE_DATA, 4, word);
    write_native(b, STATE_INDEX, 1, STATE_IR);
    assert(read_native(b, STATE_DATA, 4) == word);
    write_native(b, STATE_INDEX, 1, STATE_S1);
    const uint32_t value = read_native(b, STATE_DATA, 4);
    assert(b->device.risc.issued == issued);
    write_native(b, STATE_INDEX, 1, index);
    return value;
}

static void force_load_immediate(rdv_board_bus *b, unsigned reg, uint32_t value) {
    force_step(b, rrr(0x77, reg, value >> 24, (value >> 16) & 255u));
    force_step(b, rrr(0x4b, reg, reg, (value >> 8) & 255u));
    force_step(b, rrr(0x00, reg, reg, value & 255u));
}

static uint32_t force_read_word(rdv_board_bus *b, uint32_t address) {
    force_load_immediate(b, RA, address);
    force_step(b, rrr(0x72, SP, 0, RA));
    force_step(b, 0);
    force_step(b, 0);
    return read_rf(b, SP);
}

static void force_write_word(rdv_board_bus *b, uint32_t address, uint32_t value) {
    force_load_immediate(b, RA, address);
    force_load_immediate(b, FP, value);
    force_step(b, rrr(0x7a, 0, FP, RA));
}

static void force_flush(rdv_board_bus *b) {
    /* Keep the full saved words, correcting the original host helper's
     * uint8_t truncation while replaying its store-queue drain sequence. */
    const uint32_t first = force_read_word(b, 0);
    const uint32_t second = force_read_word(b, 8);
    force_write_word(b, 0, first);
    force_write_word(b, 8, second);
    assert(force_read_word(b, 0) == first);
    assert(force_read_word(b, 8) == second);
    /* The historical V1000/V2K helper also used Flag[17]. V2200 Rev B
     * defines that bit as read-only PickHit. Only bit 3 gates the cache. */
    force_step(b, rrr(0x4f, 0, 0, 31));
    for (unsigned n = 0; n < 3; ++n)
        force_step(b, 0);
    force_load_immediate(b, RA, (1u << 17) | ICACHE_OFF);
    force_step(b, rrr(0x15, FLAG, FLAG, RA));
    assert(b->device.risc.flag & ICACHE_OFF);
    for (unsigned n = 0; n < 3; ++n)
        force_step(b, 0);
    for (unsigned off = 0; off < 2 * RDV_V2K_ICACHE_BYTES; off += RDV_V2K_ICACHE_LINE_BYTES)
        force_step(b, 0x6c000000u | (off >> 2));
    force_step(b, rrr(0x12, FLAG, FLAG, RA));
    force_step(b, 0);
    force_step(b, 0x6c000000u);
    force_step(b, 0);
    assert(!(b->device.risc.flag & ICACHE_OFF));
}

static uint32_t fetch(rdv_board_bus *b, uint32_t address) {
    uint64_t ready;
    uint32_t value;
    assert(rdv_fabric_request(&b->fabric, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION,
                              address, 4, b->device.risc.cycles, &ready) == RDV_OK);
    /* This fixture issues a fabric fetch while the core is held. */
    b->device.risc.cycles = b->clock = ready;
    assert(rdv_memory_fetch(&b->device.mem, address, &value) == RDV_OK);
    return value;
}

static void test_debug_steps_one_word_of_pair(void) {
    uint8_t vram[8192] = {0};
    rdv_board_bus b;
    const rdv_fabric_profile profile = reference_profile(false);
    assert(rdv_board_bus_init(&b, RDV_CHIP_V2200, vram, sizeof(vram), NULL, 0, &profile) == RDV_OK);
    rdv_board_jit_disable(&b);
    rdv_risc *r = &b.device.risc;
    rdv_risc_bind_timing(r, NULL, NULL);
    assert(rdv_memory_write(&b.device.mem, 0u, 4, rrr(0x00, 192, 192, 1)) == RDV_OK);
    assert(rdv_memory_write(&b.device.mem, 4u, 4, rrr(0x00, 197, 197, 2)) == RDV_OK);
    rdv_risc_host_start(r, 0u);
    write_native(&b, DEBUG, 1, 0);
    clock_board(&b, 2);
    assert(r->stage[RDV_D].valid && r->stage[RDV_F].valid && r->issued == 0);
    step(&b, HOLD);
    assert(r->gpr[192] == 1u && r->gpr[197] == 0u && r->retired == 1u);
    step(&b, HOLD);
    assert(r->gpr[192] == 1u && r->gpr[197] == 2u && r->retired == 2u);
    rdv_board_bus_destroy(&b);
}

static void test_cache_geometry(void) {
    uint8_t vram[8192] = {0};
    rdv_board_bus b;
    const rdv_fabric_profile profile = reference_profile(false);
    assert(rdv_board_bus_init(&b, RDV_CHIP_V2200, vram, sizeof(vram), NULL, 0, &profile) == RDV_OK);
    rdv_board_jit_disable(&b);
    rdv_fabric *const f = &b.fabric;
    assert(f->i_line_mask == 31 && f->cfg.i_sets * (f->i_line_mask + 1u) == 2048);
    assert(f->line_mask == 15 && f->cfg.shared_line_bytes == 16);
    assert(rdv_risc_write_reg(&b.device.risc, FLAG, 0) == RDV_OK);
    assert(rdv_memory_write(&b.device.mem, 0x101c, 4, 0x76801111) == RDV_OK);
    assert(fetch(&b, 0x1000) == 0);
    assert(f->stats.row_misses == 2); /* two 16-byte transfers for one cold I-line */
    assert(fetch(&b, 0x101c) == 0x76801111);
    assert(f->stats.i_misses == 1 && f->stats.i_hits == 1);
    assert(fetch(&b, 0x1020) == 0);
    assert(f->stats.i_misses == 2);
    write_native(&b, 0x43, 1, 0);
    assert(rdv_board_host_vram_write(&b, 0x101c, 4, 0x76802222) == RDV_OK);
    assert(fetch(&b, 0x101c) == 0x76802222);
    assert(fetch(&b, 0x1020) == 0);
    assert(f->stats.i_misses == 3);
    /* A suitably aligned range that crosses an I-line boundary evicts both
     * I tags, even though the data transfer still uses 16-byte lines. */
    rdv_fabric_invalidate(f, 0x101f, 2);
    assert(!f->i_line[0].valid && !f->i_line[1].valid);
    for (unsigned i = 0; i < 64; ++i)
        fetch(&b, 0x1000 + i * 32);
    for (unsigned i = 0; i < 64; ++i)
        assert(f->i_line[i].valid && f->i_line[i].tag == (0x1000u >> 5u) + i);
    fetch(&b, 0x1800);
    assert(f->i_line[0].tag == (0x1800u >> 5u));
    assert(f->i_line[63].tag == (0x17e0u >> 5u));
    assert(rdv_risc_write_reg(&b.device.risc, FLAG, ICACHE_OFF) == RDV_OK);
    fetch(&b, 0x1000);
    assert(!f->i_line[0].valid && f->stats.uncached_requests != 0);
    rdv_board_bus_destroy(&b);
    puts("32-byte I-lines, 64 sets, split 16-byte D/PCI geometry, write snooping and bypass passed");
}

static void test_debug_and_flush(void) {
    uint8_t vram[0x5000] = {0};
    rdv_board_bus b;
    const rdv_fabric_profile profile = reference_profile(true);
    const uint32_t code = 0x4000;
    assert(rdv_board_bus_init(&b, RDV_CHIP_V2200, vram, sizeof(vram), NULL, 0, &profile) == RDV_OK);
    rdv_board_jit_disable(&b);
    write_native(&b, DEBUG, 1, HOLD);
    write_native(&b, STATE_INDEX, 1, STATE_PC);
    /* The original helper takes this exact three-instruction path for full
     * 32-bit values. Verify StateData.S1 has no 8-bit truncation. */
    const unsigned registers[] = {128, SP, IRA, RA, FP};
    for (unsigned i = 0; i < sizeof(registers) / sizeof(registers[0]); ++i) {
        force_load_immediate(&b, registers[i], 0x8123abcdu + i);
        assert(read_rf(&b, registers[i]) == 0x8123abcdu + i);
        assert(read_native(&b, STATE_INDEX, 1) == STATE_PC);
    }
    force_load_immediate(&b, SP, 0x750);
    force_step(&b, rrr(0x10, FLAG, 0, SP));
    for (unsigned n = 0; n < 3; ++n)
        force_step(&b, 0);
    assert((read_rf(&b, FLAG) & 0xf8u) == 0x50);
    assert(rdv_memory_write(&b.device.mem, code, 4, 0x76801234) == RDV_OK);
    assert(fetch(&b, code) == 0x76801234);
    assert(rdv_board_host_vram_write(&b, code, 4, 0x76804321) == RDV_OK);
    uint32_t backing;
    assert(rdv_memory_read_local(&b.device.mem, code, 4, &backing) == RDV_OK);
    assert(backing == 0x76804321);
    assert(fetch(&b, code) == 0x76801234);
    /* No ordinary fetch occurs between the forced Flag writes. */
    assert(rdv_memory_write(&b.device.mem, 0, 4, 0x82b0a876) == RDV_OK);
    assert(rdv_memory_write(&b.device.mem, 8, 4, 0x41982728) == RDV_OK);
    force_flush(&b);
    assert(fetch(&b, code) == 0x76804321);
    assert(force_read_word(&b, 0) == 0x82b0a876);
    assert(force_read_word(&b, 8) == 0x41982728);

    /* Exercise the real Debug/StateData path for a 32-bit forced LW and a
     * genuine fetched instruction plus its single-step delay slot. */
    assert(rdv_memory_write(&b.device.mem, 0x2000, 4, 0x1234abcd) == RDV_OK);
    assert(force_read_word(&b, 0x2000) == 0x1234abcd);

    assert(rdv_memory_write(&b.device.mem, code + 4, 4, 0x6c000000u | ((code + 16) >> 2)) == RDV_OK);
    assert(rdv_memory_write(&b.device.mem, code + 8, 4, 0x76812222) == RDV_OK);
    assert(rdv_memory_write(&b.device.mem, code + 16, 4, 0x76823333) == RDV_OK);
    /* Explicit replacement for the pending readRF probe, then a forced delay slot. */
    force_step(&b, 0x6c000000u | (code >> 2));
    force_step(&b, 0);
    step(&b, HOLD);
    step(&b, HOLD);
    step(&b, HOLD);
    step(&b, HOLD);
    assert(read_rf(&b, 128) == 0x4321 && read_rf(&b, 129) == 0x2222 &&
           read_rf(&b, 130) == 0x3333);
    /* The unused STEP-only V1K helper writes zero to V2200's R/W Hold bit. */
    step(&b, 0);
    assert(!b.risc_held);
    rdv_board_bus_destroy(&b);
    puts("Host-only register read, forced writes and LW, legacy cache sweep and delay-slot stepping passed");
}

static bool engine_complete;
static rdv_result poll_engine(void *user, uint64_t token, bool *done) {
    (void)user;
    assert(token == 1);
    *done = engine_complete;
    return RDV_OK;
}

static void input(rdv_board_bus *b, uint32_t word) {
    assert(rdv_board_host_fifo_write(b, 0, 4, word) == RDV_OK);
}

static void run_monitor(const uint8_t *monitor, uint32_t base, bool jit) {
    uint8_t vram[0x8000] = {0};
    rdv_board_bus b;
    const rdv_fabric_profile profile = reference_profile(false);
    const uint32_t sub = base + 0x400;
    assert(rdv_board_bus_init(&b, RDV_CHIP_V2200, vram, sizeof(vram), NULL, 0, &profile) == RDV_OK);
    if (jit) {
        rdv_board_jit_bind_hardware_mode(&b);
        rdv_pixel_registers_apply_hardware_defaults(&b.pixel_state);
        rdv_software_graphics_apply_hardware_defaults(&b.software_graphics);
    } else {
        rdv_board_jit_disable(&b);
    }
    b.device.risc.strict_hazards = !jit;
    memcpy(vram + base, monitor, MONITOR_WORDS * 4);
    assert(rdv_memory_write(&b.device.mem, sub, 4, rrr(0x10, FIFO, 129, 0)) == RDV_OK);
    assert(rdv_memory_write(&b.device.mem, sub + 4, 4, rrr(0x10, FIFO, 130, 0)) == RDV_OK);
    assert(rdv_memory_write(&b.device.mem, sub + 8, 4, rrr(0x6f, 0, 0, RA)) == RDV_OK);
    assert(rdv_memory_write(&b.device.mem, sub + 12, 4, 0) == RDV_OK);
    force_step(&b, rrr(0x10, FLAG, 0, 0));
    for (unsigned n = 0; n < 3; ++n)
        force_step(&b, 0);
    force_step(&b, 0x6c000000u | (base >> 2));
    force_step(&b, 0);
    write_native(&b, DEBUG, 1, 0);
    const uint32_t commands[] = {0, 1, UINT32_MAX};
    for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i) {
        clock_board(&b, 500);
        assert(b.device.risc.input.size == 0 && b.device.risc.output.size == 0);
        input(&b, commands[i]);
        clock_board(&b, 500);
        assert(b.device.risc.input.size == 0 && b.device.risc.output.size == 0);
        input(&b, 0x12345678 + i);
        input(&b, 0x89abcdef - i);
        input(&b, sub);
        clock_board(&b, 500);
        assert(read_native(&b, 0, 4) == 0x12345678 + i);
        assert(read_native(&b, 0, 4) == 0x89abcdef - i);
        assert(b.device.risc.gpr[RA] == base + 20 * 4);
        assert(b.device.risc.gpr[128] == (i == 2 ? 0 : i));
    }
    /* Overlay the already executed subroutine through the host VRAM path. */
    assert(rdv_board_host_vram_write(&b, sub, 4, rrr(0x00, FIFO, 129, 1)) == RDV_OK);
    input(&b, 1);
    input(&b, 0x76543210);
    input(&b, 0xa5a5a5a5);
    input(&b, sub);
    clock_board(&b, 500);
    assert(read_native(&b, 0, 4) == 0x76543211);
    assert(read_native(&b, 0, 4) == 0xa5a5a5a5);
    if (jit) {
        rdv_board_jit_profile before, after;
        assert(rdv_board_jit_get_profile(&b, &before) && before.native_retired > 0 &&
               before.invalidated > 0);
        rdv_board_jit_configure(&b, true, true, true, true, 0);
        assert(b.device.risc.timing_callback == rdv_fabric_timing);
        const uint64_t misses = b.fabric.stats.i_misses;
        input(&b, 2);
        clock_board(&b, 500);
        assert(read_native(&b, 0, 4) == 2);
        assert(b.fabric.stats.i_misses > misses);
        assert(rdv_board_jit_get_profile(&b, &after) && before.native_retired == after.native_retired);
        rdv_board_jit_configure(&b, false, true, true, true, 0);
        assert(b.device.risc.timing_callback == NULL);
        input(&b, 2);
        clock_board(&b, 500);
        assert(read_native(&b, 0, 4) == 2);
        assert(rdv_board_jit_get_profile(&b, &after) && after.native_retired > before.native_retired);
    }
    const rdv_graphics_interface engine = {.poll = poll_engine};
    rdv_risc_bind_graphics(&b.device.risc, &engine);
    engine_complete = false;
    b.device.risc.graphics_fill = (rdv_graphics_pending){.token = 1, .valid = true};
    input(&b, 2);
    clock_board(&b, 256);
    assert(b.device.risc.input.size == 0);
    assert(b.device.risc.output.size == 0 && rdv_risc_graphics_busy(&b.device.risc));
    engine_complete = true;
    clock_board(&b, 500);
    assert(!rdv_risc_graphics_busy(&b.device.risc));
    assert(read_native(&b, 0, 4) == 2);
    input(&b, 3);
    clock_board(&b, 500);
    assert(read_native(&b, 0, 4) == 2);
    assert(b.device.risc.input.size == 0 && b.device.risc.output.size == 0);
    printf("CSRISC at %04x (%s) passed dispatch, range clamp, call/return, VRAM overlay and PixelBusy\n",
           base, jit ? "dynarec board" : "timed interpreter");
    rdv_board_bus_destroy(&b);
}

int main(int argc, char **argv) {
    if (argc == 1) {
        test_cache_geometry();
        test_debug_and_flush();
        test_debug_steps_one_word_of_pair();
        return 0;
    }
    assert(argc == 2);
    uint8_t monitor[MONITOR_WORDS * 4];
    FILE *file = fopen(argv[1], "rb");
    assert(file && fread(monitor, 1, sizeof(monitor), file) == sizeof(monitor));
    assert(fgetc(file) == EOF);
    fclose(file);
    for (unsigned i = 0; i < MONITOR_WORDS; ++i) {
        const uint8_t *p = monitor + i * 4;
        const uint32_t raw = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                             ((uint32_t)p[2] << 8) | p[3];
        rdv_instruction instruction;
        assert(rdv_decode(raw, &instruction) == RDV_OK && instruction.desc->implemented);
    }
    puts("All 30 original CSRISC words decode");
    run_monitor(monitor, 0x800, false);
    run_monitor(monitor, 0x1820, false);
#if defined(__x86_64__) || defined(_M_X64) || defined(__aarch64__) || defined(_M_ARM64)
    run_monitor(monitor, 0x800, true);
    run_monitor(monitor, 0x1820, true);
#endif
    return 0;
}
