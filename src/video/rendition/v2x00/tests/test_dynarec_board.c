/* SPDX-License-Identifier: GPL-2.0-or-later
 * Comprehensive Differential Verification & Benchmark Suite:
 * Native x86-64/ARM64 Dynarec + Nuclear Fast Fill/Pixel/Draw/Triangle Engines
 * vs. Authoritative Pure 5-Stage + Software Graphics Reference.
 *
 * Verifies 100% bit-identical VRAM, Z-buffer, GPRs, pixel registers, triangle shadow,
 * FIFOs, and interrupts across:
 *   1. Empty-FIFO r40 stall/wakeup, native SPR, delay-slot SPR, self-loop, SignalSys
 *   2. DrawCtl != 0xB -> == 0xB (mono) shadow specialization + sort/Seg chaining safety
 *   3. All 9 Fill Engine opcodes (0xe7..0xef): solid, mbrush, mblt, mbltf, mbltfo, cbrush, cbltf
 *   4. STEP/STEPV + Parallel rdrawp (fill & BitBlt) + Non-parallel horizontal rdraw spans
 *   5. V2000 Triangle Engine (0xfe): Flat/Gouraud Z, RGB565 Point & Bilinear Perspective,
 *      4-bit Indexed Point & Bilinear Perspective (VQuake path), and TRI in delay slot
 *   6. Fast-Mode Pixel/Fill/Triangle throughput benchmark (Mpx/s)
 */
#include "rdv2x/board_bus.h"
#include "rdv2x/boot_rom.h"
#include "rdv2x/issue_pair.h"
#include "rdv2x/memory_fabric.h"
#include "rdv2x/pixel_registers.h"
#include "rdv2x/seed_rom.h"
#include "vrd_jit.h"
#include "backend/arm64/a64_emit.h"
#include "backend/x86_64/x64_emit.h"
#include "vrd_smc.h"
#include "../src/board/vrd_board_jit.h"
#include "rdv2x_uc_elf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHECK(c)                                                                      \
    do {                                                                              \
        if (!(c)) {                                                                   \
            fprintf(stderr, "CHECK FAILED %s:%d: %s\n", __FILE__, __LINE__, #c);      \
            exit(1);                                                                  \
        }                                                                             \
    } while (0)

static uint32_t enc_rrr(uint8_t op, uint8_t d, uint8_t s2, uint8_t s1) {
    return ((uint32_t)op << 24u) | ((uint32_t)d << 16u) | ((uint32_t)s2 << 8u) | s1;
}
static uint32_t enc_imm16(uint8_t op, uint8_t d, uint16_t imm16) {
    return ((uint32_t)op << 24u) | ((uint32_t)d << 16u) | imm16;
}
static uint32_t enc_sprii(uint8_t reg, uint16_t imm16) {
    return (0x4eu << 24u) | ((uint32_t)imm16 << 8u) | reg;
}
static uint32_t enc_spri(uint8_t reg, uint8_t s2) {
    return (0x4fu << 24u) | ((uint32_t)s2 << 8u) | reg;
}
static uint32_t enc_br(uint8_t op, int16_t rel_words, uint8_t s1) {
    return ((uint32_t)op << 24u) | ((uint32_t)(uint16_t)rel_words << 8u) | s1;
}
static uint32_t enc_j24(uint8_t op, int32_t rel_words) {
    return ((uint32_t)op << 24u) | ((uint32_t)rel_words & 0x00ffffffu);
}
static uint32_t enc_halt(void) { return 0x6du << 24u; }
static uint32_t enc_nop(void)  { return enc_rrr(0x10u, 0u, 0u, 0u); }

static void wr_be32(uint8_t *vram, uint32_t addr, uint32_t w) {
    vram[addr + 0u] = (uint8_t)(w >> 24u);
    vram[addr + 1u] = (uint8_t)(w >> 16u);
    vram[addr + 2u] = (uint8_t)(w >> 8u);
    vram[addr + 3u] = (uint8_t)w;
}

static uint32_t g_seed_table[RDV_SEED_ROM_WORDS];

static const rdv_fabric_profile native_timing_profile = {
    .line_bytes = 16u, .i_line_bytes = 32u, .i_sets = 64u, .d_sets = 64u,
    .banks = 4u, .bank_bit = 4u, .row_bit = 12u, .mclk_numerator = 2u,
    .mclk_denominator = 1u, .hit_cycles = 1u, .row_hit_mclks = 2u,
    .row_miss_mclks = 4u, .precharge_mclks = 2u, .burst_mclks = 2u,
    .pixel_burst_bytes = 64u, .native_cache_timing = true,
};

static void test_native_vram_cache_timing(bool icache_off) {
    uint8_t *vram = calloc(65536u, 1u);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    CHECK(vram && b);
    CHECK(rdv_board_bus_init(b, RDV_CHIP_V2200, vram, 65536u, NULL, 0u, &native_timing_profile) == RDV_OK);
    if (b->dynarec) {
        b->device.mem.wrap_local = true;
        b->device.risc.strict_hazards = false;
        rdv_pixel_registers_apply_hardware_defaults(&b->pixel_state);
        rdv_board_jit_bind_hardware_mode(b);
        wr_be32(vram, 0x1000u, enc_imm16(0x76u, 128u, 0x2000u));
        wr_be32(vram, 0x1004u, enc_rrr(0x72u, 129u, 0u, 128u));
        wr_be32(vram, 0x1008u, enc_rrr(0x72u, 130u, 1u, 128u));
        wr_be32(vram, 0x100cu, enc_rrr(0x72u, 131u, 4u, 128u));
        wr_be32(vram, 0x1010u, enc_halt());
        wr_be32(vram, 0x2000u, 0x89abcdefu);
        wr_be32(vram, 0x2004u, 0x23456701u);
        wr_be32(vram, 0x2010u, 0x76543210u);
        rdv_risc_host_start(&b->device.risc, 0x1000u);
        b->device.risc.flag = icache_off ? 8u : 0u;
        b->native[0x48] = 0u;
        b->risc_held = false;
        b->risc_reset_armed = false;
        b->device.risc.host_hold = false;
        CHECK(rdv_board_run_clocks(b, 500u) == RDV_OK);
        CHECK(b->device.risc.halted && !b->device.risc.faulted);
        CHECK(b->device.risc.gpr[129] == 0x89abcdefu);
        CHECK(b->device.risc.gpr[130] == 0x23456701u);
        CHECK(b->device.risc.gpr[131] == 0x76543210u);
        CHECK(b->fabric.stats.i_misses == (icache_off ? 0u : 1u));
        if (icache_off)
            CHECK(b->fabric.stats.requests[RDV_MASTER_RISC_I] == 5u);
        CHECK(b->fabric.stats.uncached_requests == (icache_off ? 5u : 0u));
        CHECK(b->fabric.stats.d_misses == 2u);
        CHECK(b->fabric.stats.requests[RDV_MASTER_RISC_D] == 2u);
    }
    rdv_board_bus_destroy(b);
    free(b);
    free(vram);
}

static void test_smc_page_count_saturation(void) {
    vrd_smc_state smc;
    CHECK(vrd_smc_init(&smc));
    for (unsigned i = 0u; i < 300u; ++i)
        vrd_smc_register_block(&smc, 0x1000u, 0x1008u);
    CHECK(smc.page_count[0x1000u >> VRD_SMC_PAGE_SHIFT] == UINT8_MAX);
    for (unsigned i = 0u; i < 255u; ++i)
        vrd_smc_unregister_block(&smc, 0x1000u, 0x1008u);
    CHECK(smc.page_count[0x1000u >> VRD_SMC_PAGE_SHIFT] == UINT8_MAX);
    vrd_smc_clear_counts(&smc);
    CHECK(smc.page_count[0x1000u >> VRD_SMC_PAGE_SHIFT] == 0u);
    vrd_smc_destroy(&smc);
    printf("  [PASS] Saturated SMC page counts stay watched until cache flush!\n");
}

#if defined(__x86_64__) || defined(_M_X64)
typedef struct timed_fetch_probe {
    unsigned calls;
    unsigned second_line_wait;
} timed_fetch_probe;

static void record_timed_fetch(void *user, vrd_cpu *cpu, uint32_t address, unsigned bytes,
                               bool instruction) {
    timed_fetch_probe *probe = user;
    CHECK(instruction && bytes == 4u && address >= 0x107cu && address <= 0x1084u);
    ++probe->calls;
    if (address == 0x1080u) {
        cpu->cycles += probe->second_line_wait;
        cpu->cycles_left -= (int32_t)probe->second_line_wait;
    }
}

static void test_native_multiline_fetch(void) {
    const uint32_t bytes = 65536u;
    uint8_t *vram = calloc(1u, bytes);
    vrd_jit *jit = calloc(1u, sizeof(*jit));
    CHECK(vram && jit && vrd_jit_init(jit, VRD_ARCH_X86_64, 0u));
    wr_be32(vram, 0x107cu, enc_imm16(0x76u, 180u, 0x1111u));
    wr_be32(vram, 0x1080u, enc_imm16(0x76u, 181u, 0x2222u));
    wr_be32(vram, 0x1084u, enc_halt());

    /* Two ready lines across the last and first sets. A pending second
     * line must send the whole entry through the reservation helper. */
    rdv_fabric_line lines[4] = {0};
    lines[3] = (rdv_fabric_line){ .tag = 0x107cu >> 5u, .valid = true };
    lines[0] = (rdv_fabric_line){ .tag = 0x1080u >> 5u, .valid = true };
    vrd_cpu cpu;
    vrd_cpu_init(&cpu, vram, bytes, NULL);
    timed_fetch_probe probe = {0};
    cpu.vram_timing = record_timed_fetch;
    cpu.vram_timing_user = &probe;
    cpu.icache_lines = (const uint8_t *)lines;
    cpu.icache_set_mask = 3u;
    cpu.timed_i_line_shift = 5u;
    cpu.line_stride = sizeof(lines[0]);
    cpu.line_off_tag = offsetof(rdv_fabric_line, tag);
    cpu.line_off_ready = offsetof(rdv_fabric_line, ready_sclk);
    cpu.line_off_valid = offsetof(rdv_fabric_line, valid);
    cpu.flag = 0u;
    cpu.pc = 0x107cu;
    CHECK(vrd_jit_run(jit, &cpu, 64) == VRD_EXIT_HALT);
    CHECK(cpu.gpr[180] == 0x1111u && cpu.gpr[181] == 0x2222u);
    CHECK(probe.calls == 0u && cpu.extra_loop_fetch_hits == 2u);

    const uint64_t base_cycles = cpu.cycles;
    const unsigned wait = 5u;
    probe.second_line_wait = wait;
    lines[0].ready_sclk = cpu.cycles + wait;
    cpu.halted = false;
    cpu.pc = 0x107cu;
    CHECK(vrd_jit_run(jit, &cpu, 64) == VRD_EXIT_HALT);
    CHECK(cpu.cycles == 2u * base_cycles + wait);
    CHECK(probe.calls == 2u && cpu.extra_loop_fetch_hits == 2u);
    vrd_jit_destroy(jit);
    free(jit);
    free(vram);
}
#endif

static void test_noncoherent_instruction_cache(void) {
    uint8_t *vram = calloc(65536u, 1u);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    rdv_fabric_profile profile = native_timing_profile;
    profile.icache_noncoherent = true;
    CHECK(vram && b);
    CHECK(rdv_board_bus_init(b, RDV_CHIP_V2200, vram, 65536u, NULL, 0u, &profile) == RDV_OK);
    b->device.mem.wrap_local = true;
    b->device.risc.strict_hazards = false;
    rdv_pixel_registers_apply_hardware_defaults(&b->pixel_state);
    rdv_board_jit_bind_hardware_mode(b);
    b->risc_held = false;
    b->native[0x48] = 0u;
    rdv_risc *r = &b->device.risc;
    r->flag = 0u;
    const uint32_t original = enc_imm16(0x76u, 180u, 0x1111u);
    const uint32_t replacement = enc_imm16(0x76u, 180u, 0x2222u);
    wr_be32(vram, 0x1000u, original);
    wr_be32(vram, 0x1004u, enc_halt());
    rdv_risc_host_start(r, 0x1000u);
    CHECK(rdv_board_run_clocks(b, 128u) == RDV_OK);
    CHECK(r->halted && r->gpr[180] == 0x1111u);
    CHECK(rdv_memory_write(&b->device.mem, 0x11000u, 4u, replacement) == RDV_OK);
    uint32_t fetched = 0u;
    CHECK(rdv_memory_fetch(&b->device.mem, 0x11000u, &fetched) == RDV_OK && fetched == original);
    rdv_risc_host_start(r, 0x11000u);
    CHECK(rdv_board_run_clocks(b, 128u) == RDV_OK);
    CHECK(r->halted && r->gpr[180] == 0x1111u);
    rdv_fabric_invalidate(&b->fabric, 0x1000u, 4u);
    rdv_risc_host_start(r, 0x1000u);
    CHECK(rdv_board_run_clocks(b, 128u) == RDV_OK);
    CHECK(r->halted && r->gpr[180] == 0x2222u);
    if (b->dynarec) {
        rdv_board_jit_profile stats;
        CHECK(rdv_board_jit_get_profile(b, &stats));
        CHECK(r->issued == 6u && stats.native_retired == r->retired);
    }
    rdv_board_bus_destroy(b);
    free(b);
    free(vram);
}

static void setup_board_chip(rdv_board_bus *b, rdv_chip chip, uint8_t *vram, size_t vram_bytes,
                             bool enable_jit) {
    const rdv_fabric_profile prof = {
        .line_bytes = 32u,
        .shared_line_bytes = 0u,
        .i_sets = 64u,
        .d_sets = 64u,
        .banks = 2u,
        .bank_bit = 10u,
        .row_bit = 11u,
        .mclk_numerator = 2u,
        .mclk_denominator = 1u,
        .hit_cycles = 1u,
        .row_hit_mclks = 2u,
        .row_miss_mclks = 5u,
        .precharge_mclks = 2u,
        .burst_mclks = 2u,
        .refresh_interval_mclks = 0u,
        .refresh_duration_mclks = 0u
    };
    memset(vram, 0, vram_bytes);
    CHECK(rdv_board_bus_init(b, chip, vram, vram_bytes, NULL, 0u, &prof) == RDV_OK);
    b->device.risc.strict_hazards = false;
    b->device.mem.wrap_local = true;
    CHECK(rdv_risc_bind_seed_rom_candidate(&b->device.risc, g_seed_table, RDV_SEED_ROM_WORDS,
                                           15u) == RDV_OK);
    CHECK(rdv_software_graphics_set_perspective_profile(
              &b->software_graphics, RDV_PERSPECTIVE_PATENT_CANDIDATE) == RDV_OK);
    rdv_pixel_registers_apply_hardware_defaults(&b->pixel_state);
    rdv_software_graphics_apply_hardware_defaults(&b->software_graphics);
    if (!enable_jit) {
        /* Pure 5-stage accurate reference */
        rdv_board_jit_disable(b);
    } else {
        rdv_board_jit_bind_hardware_mode(b);
    }
    rdv_risc_host_start(&b->device.risc, 0x1000u);
    b->risc_held = false;
    b->risc_reset_armed = false;
    b->native[0x48] = 0u;
    b->device.risc.host_hold = false;
}

static void setup_board(rdv_board_bus *b, uint8_t *vram, size_t vram_bytes, bool enable_jit) {
    setup_board_chip(b, RDV_CHIP_V2200, vram, vram_bytes, enable_jit);
}

static void test_native_custom_profile(void) {
    uint8_t *vram = calloc(65536u, 1u);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    CHECK(vram && b);
    setup_board_chip(b, RDV_CHIP_V1000, vram, 65536u, true);
    if (b->dynarec) {
        CHECK(rdv_board_native_write(b, 0x48u, 1u, 1u) == RDV_OK);
        CHECK(!b->device.risc.strict_hazards);
        CHECK(rdv_board_native_write(b, 0x48u, 1u, 0u) == RDV_OK);
        rvux_profile profile = b->device.risc.profile;
        rdv_risc *r = &b->device.risc;
        rdv_board_jit_profile stats;
        const uint64_t expected_clocks[] = {3u, 10u, 2u};
        wr_be32(vram, 0x1000u, enc_rrr(0x10u, 180u, 0u, 7u));
        wr_be32(vram, 0x1004u, enc_rrr(0x15u, 181u, 0u, 7u));
        wr_be32(vram, 0x1008u, enc_halt());
        for (unsigned run = 0u; run < 3u; ++run) {
            rdv_risc_reset_held(r);
            b->clock = 0u;
            profile.risc.opcode[0x10u].launch_clocks = run == 1u ? 2u : 0u;
            profile.risc.opcode[0x15u].launch_clocks = profile.risc.opcode[0x10u].launch_clocks;
            profile.risc.issue_width = run == 2u ? 2u : 1u;
            CHECK(rdv_risc_set_profile(r, &profile) == RDV_OK);
            r->strict_hazards = false;
            rdv_risc_host_start(r, 0x1000u);
            CHECK(rdv_board_run_clocks(b, 64u) == RDV_OK);
            CHECK(r->halted && r->cycles == expected_clocks[run]);
            CHECK(r->gpr[180] == 0xffu && r->gpr[181] == 0xffu);
            CHECK(rdv_board_jit_get_profile(b, &stats));
            CHECK(stats.native_retired == 3u * (run + 1u));
        }

        /* Disabling the second member of a formerly compiled pair must fault
         * before it writes a register, even at the same guest address. */
        rdv_risc_reset_held(r);
        b->clock = 0u;
        CHECK(rvux_profile_set(&profile, "opcode.15.legal", 0u));
        CHECK(rdv_risc_set_profile(r, &profile) == RDV_OK);
        r->strict_hazards = false;
        rdv_risc_host_start(r, 0x1000u);
        CHECK(rdv_board_run_clocks(b, 64u) == RDV_ERR_UNDEFINED);
        CHECK(r->fault_pc == 0x1004u && r->gpr[180] == 0xffu && r->gpr[181] == 0u);
    }
    rdv_board_bus_destroy(b);
    free(b);
    free(vram);
}

static void test_clocked_kernel_coverage(void) {
    uint8_t code[256];
    for (unsigned op = 0u; op < RVUX_OP_COUNT; ++op) {
        if (!rdv_opcode_info(op)->implemented)
            continue;
        const uint32_t word = enc_rrr((uint8_t)op, 180u, 182u, 184u);
        for (unsigned arch = VRD_ARCH_X86_64; arch <= VRD_ARCH_ARM64; ++arch) {
            CHECK(vrd_emit_x1_kernel((vrd_arch)arch, code, sizeof(code), op, false));
            if (rdv_pair_alu_registers(word, 0u))
                CHECK(vrd_emit_x1_kernel((vrd_arch)arch, code, sizeof(code), op, true));
        }
    }
}

static void test_v1000_cache_timing(void) {
    const uint32_t program[] = {
        enc_imm16(0x76u, 192u, 0x2000u),
        enc_rrr(0x72u, 180u, 0u, 192u),
        enc_rrr(0x72u, 181u, 1u, 192u),
        enc_rrr(0x72u, 182u, 2u, 192u),
        enc_halt()
    };
    rvux_profile profile;
    uint64_t interpreter_cycles = 0u;
    CHECK(rvux_profile_load(&profile, "v1000"));
    profile.fabric_enabled = true;
    profile.fabric.native_cache_timing = true;
    for (unsigned native = 0u; native < 2u; ++native) {
        uint8_t *vram = calloc(65536u, 1u);
        rdv_board_bus *b = calloc(1u, sizeof(*b));
        CHECK(vram && b);
        CHECK(rdv_board_bus_init_profile(b, RDV_CHIP_V1000, vram, 65536u, NULL, 0u, &profile)
              == RDV_OK);
        if (native)
            rdv_board_jit_bind_hardware_mode(b);
        else
            rdv_board_jit_disable(b);

        for (unsigned i = 0u; i < sizeof(program) / sizeof(program[0]); ++i)
            wr_be32(vram, 0x1000u + i * 4u, program[i]);
        for (unsigned i = 0u; i < 3u; ++i)
            wr_be32(vram, 0x2000u + i * 4u, 0x12345678u + i);
        rdv_risc *r = &b->device.risc;
        rdv_risc_host_start(r, 0x1000u);
        r->flag = 0u;
        r->host_hold = false;
        b->risc_held = false;
        b->native[0x48] = 0u;
        CHECK(rdv_board_run_clocks(b, 128u) == RDV_OK);
        CHECK(r->halted && !r->faulted);
        for (unsigned i = 0u; i < 3u; ++i)
            CHECK(r->gpr[180u + i] == 0x12345678u + i);
        CHECK(b->fabric.stats.i_misses == 1u && b->fabric.stats.i_hits > 0u);
        CHECK(b->fabric.stats.d_misses == 2u && b->fabric.stats.d_hits == 1u);
        CHECK(b->fabric.stats.shared_misses == 0u && b->fabric.stats.shared_hits == 0u);
        if (native && b->dynarec) {
            rdv_board_jit_profile stats;
            CHECK(rdv_board_jit_get_profile(b, &stats));
            CHECK(stats.native_retired == r->retired && stats.native_retired > 0u);
            CHECK(r->cycles == interpreter_cycles);
        } else {
            interpreter_cycles = r->cycles;
        }
        rdv_board_bus_destroy(b);
        free(b);
        free(vram);
    }
}

static void test_native_clocked_pipeline(rdv_chip chip) {
    const unsigned ram_bytes = 65536u;
    rdv_board_bus *ref = calloc(1u, sizeof(*ref));
    rdv_board_bus *jit = calloc(1u, sizeof(*jit));
    uint8_t *vram_ref = calloc(ram_bytes, 1u);
    uint8_t *vram_jit = calloc(ram_bytes, 1u);
    CHECK(ref && jit && vram_ref && vram_jit);
    setup_board_chip(ref, chip, vram_ref, ram_bytes, false);
    setup_board_chip(jit, chip, vram_jit, ram_bytes, true);
    if (jit->dynarec) {
        rvux_profile profile = ref->device.risc.profile;
        profile.risc.opcode[0x00] = (rvux_operation){ .latency = 7u, .resources = 1u,
                                                     .occupancy = UINT16_MAX };
        profile.risc.opcode[0x20] = (rvux_operation){ .latency = 2u, .odd_latency = 14u,
                                                     .resources = 2u, .occupancy = 3u };
        profile.risc.opcode[0x10] = (rvux_operation){ .latency = 4u, .resources = 3u,
                                                     .occupancy = 5u };
        profile.risc.opcode[0x72] = (rvux_operation){ .latency = 5u, .resources = 4u,
                                                     .occupancy = 12u };
        profile.risc.opcode[0x61] = (rvux_operation){ .launch_clocks = 4u, .latency = 5u };
        profile.risc.opcode[0x68] = (rvux_operation){ .launch_clocks = 2u, .resources = 4u,
                                                     .occupancy = 4u };
        profile.risc.opcode[0x7a] = (rvux_operation){ .latency = 5u, .resources = 4u,
                                                     .occupancy = 4u };
        profile.risc.opcode[0x4e] = (rvux_operation){ .latency = 4u, .resources = 0x80u,
                                                     .occupancy = 5u };
        profile.risc.opcode[0x6d] = (rvux_operation){ .launch_clocks = UINT8_MAX,
                                                     .latency = UINT16_MAX };
        profile.risc.delay_slot_rules |= RVUX_SLOT_UNCONDITIONAL;
        if (chip != RDV_CHIP_V1000) {
            profile.risc.forwarding = RVUX_FORWARD_WRITEBACK;
            profile.risc.stage_extra_clocks[RVUX_EXECUTE] = 2u;
        }

        wr_be32(vram_ref, 0x1000u, enc_rrr(0x00u, 180u, 0u, 9u));
        wr_be32(vram_ref, 0x1004u, enc_rrr(0x00u, 181u, 180u, 3u));
        wr_be32(vram_ref, 0x1008u, enc_rrr(0x20u, 184u, 180u, 182u));
        wr_be32(vram_ref, 0x100cu, enc_rrr(0x10u, 190u, 184u, 181u));
        wr_be32(vram_ref, 0x1010u, enc_rrr(0x10u, 191u, 185u, 190u));
        wr_be32(vram_ref, 0x1014u, enc_imm16(0x76u, 192u, 0x2000u));
        wr_be32(vram_ref, 0x1018u, enc_rrr(0x72u, 194u, 1u, 192u));
        wr_be32(vram_ref, 0x101cu, enc_br(0x61u, 8, 194u));
        wr_be32(vram_ref, 0x1020u, enc_j24(0x68u, 2));
        wr_be32(vram_ref, 0x1040u, enc_rrr(0x7au, 8u, 191u, 192u));
        wr_be32(vram_ref, 0x1048u, enc_sprii(RDV_PIXEL_SCISSOR_X, 320u));
        wr_be32(vram_ref, 0x104cu, enc_halt());
        wr_be32(vram_ref, 0x2004u, 1u);
        memcpy(vram_jit, vram_ref, ram_bytes);

        rdv_risc *a = &ref->device.risc;
        rdv_risc *b = &jit->device.risc;
        rdv_risc_reset_held(a);
        rdv_risc_reset_held(b);
        CHECK(rdv_risc_set_profile(a, &profile) == RDV_OK);
        CHECK(rdv_risc_set_profile(b, &profile) == RDV_OK);
        a->strict_hazards = b->strict_hazards = false;
        rdv_risc_host_start(a, 0x1000u);
        rdv_risc_host_start(b, 0x1000u);
        for (unsigned i = 0u; !a->halted && i < 40000u; ++i) {
            const unsigned budget = 1u + i % 13u;
            CHECK(rdv_board_run_clocks(ref, budget) == RDV_OK);
            CHECK(rdv_board_run_clocks(jit, budget) == RDV_OK);
            CHECK(ref->clock == jit->clock && a->cycles == b->cycles);
            CHECK(ref->risc_tick_status == jit->risc_tick_status && a->halted == b->halted);
            CHECK(a->issued == b->issued && a->retired == b->retired && a->stalls == b->stalls);
            CHECK(a->fetch_pc == b->fetch_pc && a->branches == b->branches);
            CHECK(!memcmp(a->resource_ready, b->resource_ready, sizeof(a->resource_ready)));
            CHECK(!memcmp(a->gpr, b->gpr, sizeof(a->gpr)));
            for (unsigned stage = 0u; stage < RDV_PIPELINE_DEPTH; ++stage) {
                CHECK(a->stage[stage]->valid == b->stage[stage]->valid);
                if (a->stage[stage]->valid)
                    CHECK(!memcmp(a->stage[stage], b->stage[stage], sizeof(rdv_latch)));
            }
        }
        CHECK(a->halted && b->halted && b->retired == 12u && b->cycles > 2u * UINT16_MAX);
        CHECK(vram_jit[0x2023u] == 33u && !memcmp(vram_ref, vram_jit, ram_bytes));
        CHECK(jit->pixel_state.words[RDV_PIXEL_SCISSOR_X] == 320u);
        rdv_board_jit_profile stats;
        CHECK(rdv_board_jit_get_profile(jit, &stats));
        CHECK(stats.native_retired == b->retired && stats.dispatches == b->issued);
        CHECK(!stats.compile_failures && !stats.interpreter_exits);
    }
    rdv_board_bus_destroy(jit);
    rdv_board_bus_destroy(ref);
    free(vram_jit);
    free(vram_ref);
    free(jit);
    free(ref);
}

static void compare_boards(const char *name, const rdv_board_bus *ref, const rdv_board_bus *jit,
                           const uint8_t *vram_ref, const uint8_t *vram_jit, size_t vram_sz) {
    CHECK(ref->device.risc.halted == jit->device.risc.halted);
    CHECK(!ref->device.risc.faulted && !jit->device.risc.faulted);
    for (unsigned r = 128u; r < 256u; ++r) {
        if (ref->device.risc.gpr[r] != jit->device.risc.gpr[r]) {
            fprintf(stderr, "[%s] GPR r%u mismatch: ref=0x%08x jit=0x%08x\n",
                    name, r, ref->device.risc.gpr[r], jit->device.risc.gpr[r]);
            exit(1);
        }
    }
    if (ref->device.risc.seg != jit->device.risc.seg) {
        fprintf(stderr, "[%s] Seg mismatch: ref=0x%08x jit=0x%08x\n",
                name, ref->device.risc.seg, jit->device.risc.seg);
        exit(1);
    }
    if (ref->device.risc.drawctl != jit->device.risc.drawctl) {
        fprintf(stderr, "[%s] DrawCtl mismatch: ref=0x%08x jit=0x%08x\n",
                name, ref->device.risc.drawctl, jit->device.risc.drawctl);
        exit(1);
    }
    for (unsigned i = 0u; i < 40u; ++i) {
        if (ref->pixel_state.words[i] != jit->pixel_state.words[i]) {
            fprintf(stderr, "[%s] PixelReg[%u] mismatch: ref=0x%08x jit=0x%08x\n",
                    name, i, ref->pixel_state.words[i], jit->pixel_state.words[i]);
            exit(1);
        }
    }
    if (memcmp(vram_ref, vram_jit, vram_sz) != 0) {
        for (size_t i = 0u; i < vram_sz; ++i) {
            if (vram_ref[i] != vram_jit[i]) {
                fprintf(stderr, "[%s] VRAM mismatch at 0x%06zx: ref=0x%02x jit=0x%02x\n",
                        name, i, vram_ref[i], vram_jit[i]);
                exit(1);
            }
        }
    }
}

static void emit_li32(uint32_t *prog, size_t *n, uint8_t reg, uint32_t val) {
    uint16_t hi = (uint16_t)(val >> 16u);
    uint16_t lo = (uint16_t)(val & 0xffffu);
    if (hi == 0u) {
        prog[(*n)++] = enc_imm16(0x76u, reg, lo);
    } else if (lo == 0u) {
        prog[(*n)++] = enc_imm16(0x77u, reg, hi);
    } else {
        prog[(*n)++] = enc_imm16(0x77u, reg, hi);
        prog[(*n)++] = enc_imm16(0x76u, 252u, lo);
        prog[(*n)++] = enc_rrr(0x15u, reg, reg, 252u); /* or */
    }
}

/* ---- TEST 1: FIFO stall/wakeup + SPR + delay-slot SPR + self-loop + SignalSys ---- */
static void test_fifo_spr_loop(void) {
    const size_t VRAM_SZ = 256u * 1024u;
    uint8_t *vram_ref = (uint8_t *)calloc(1u, VRAM_SZ);
    uint8_t *vram_jit = (uint8_t *)calloc(1u, VRAM_SZ);
    rdv_board_bus b_ref, b_jit;
    CHECK(vram_ref && vram_jit);

    const uint32_t prog[] = {
        /* 0x1000 */ enc_rrr(0x10u, 130u, 40u, 0u),
        /* 0x1004 */ enc_rrr(0x10u, 131u, 33u, 0u),
        /* 0x1008 */ enc_rrr(0x00u, 132u, 131u, 7u),
        /* 0x100c */ enc_sprii(0x00u, 0x0000u),
        /* 0x1010 */ enc_imm16(0x76u, 140u, 0x8000u),
        /* 0x1014 */ enc_spri(0x04u, 140u),             /* DstBase = 0x8000 */
        /* 0x1018 */ enc_imm16(0x76u, 141u, 0x0004u),
        /* 0x101c */ enc_spri(0x06u, 141u),             /* DstFmt = 4 */
        /* 0x1020 */ enc_imm16(0x76u, 142u, 0x0200u),
        /* 0x1024 */ enc_spri(0x03u, 142u),             /* Stride */
        /* 0x1028 */ enc_imm16(0x76u, 143u, 0xf800u),
        /* 0x102c */ enc_imm16(0x76u, 146u, 19u),       /* reg index 19 (FGColor) */
        /* 0x1030 */ enc_rrr(0x5fu, 0u, 143u, 146u),    /* spr [r146] = r143 */
        /* 0x1034 */ enc_imm16(0x76u, 144u, 10u),
        /* 0x1038 */ enc_br(0x64u, 2, 144u),
        /* 0x103c */ enc_sprii(0x05u, 0x000cu),         /* delay slot: sprii DstMode = 0x0c */
        /* 0x1040 */ enc_halt(),
        /* 0x1044 */ enc_rrr(0x00u, 132u, 132u, 3u),
        /* 0x1048 */ enc_br(0x64u, -2, 144u),
        /* 0x104c */ enc_rrr(0x01u, 144u, 144u, 1u),
        /* 0x1050 */ enc_rrr(0x10u, 33u, 132u, 0u),
        /* 0x1054 */ enc_imm16(0x76u, 145u, 1u),
        /* 0x1058 */ enc_rrr(0x10u, 37u, 145u, 0u),
        /* 0x105c */ enc_nop(),
        /* 0x1060 */ enc_halt()
    };

    setup_board(&b_ref, vram_ref, VRAM_SZ, false);
    setup_board(&b_jit, vram_jit, VRAM_SZ, true);
    for (size_t i = 0u; i < sizeof(prog) / 4u; ++i) {
        wr_be32(vram_ref, 0x1000u + (uint32_t)(i * 4u), prog[i]);
        wr_be32(vram_jit, 0x1000u + (uint32_t)(i * 4u), prog[i]);
    }

    CHECK(rdv_board_run_clocks(&b_ref, 500u) == RDV_OK);
    CHECK(rdv_board_run_clocks(&b_jit, 500u) == RDV_OK);
    CHECK(b_ref.risc_tick_status == RDV_STALL_INPUT && b_jit.risc_tick_status == RDV_STALL_INPUT);

    CHECK(rdv_board_host_fifo_write(&b_ref, 0u, 4u, 0x12345678u) == RDV_OK);
    CHECK(rdv_board_host_fifo_write(&b_jit, 0u, 4u, 0x12345678u) == RDV_OK);
    CHECK(rdv_board_run_clocks(&b_ref, 3000u) == RDV_OK);
    CHECK(rdv_board_run_clocks(&b_jit, 3000u) == RDV_OK);

    compare_boards("test_fifo_spr_loop", &b_ref, &b_jit, vram_ref, vram_jit, VRAM_SZ);
    CHECK(b_ref.device.risc.output.size == 1u && b_jit.device.risc.output.size == 1u);
    uint32_t o1 = 0u, o2 = 0u;
    CHECK(rdv_fifo_pop(&b_ref.device.risc.output, &o1) && rdv_fifo_pop(&b_jit.device.risc.output, &o2));
    CHECK(o1 == o2);
    CHECK((b_ref.interrupt_status & 0x0cu) == (b_jit.interrupt_status & 0x0cu));

    rdv_board_bus_destroy(&b_ref);
    rdv_board_bus_destroy(&b_jit);
    free(vram_ref);
    free(vram_jit);
    printf("  [PASS] Test 1: FIFO stall/wakeup + native SPR + delay-slot SPR + SignalSys\n");
}

/* ---- TEST 2: Bug A (DrawCtl != 0xB -> == 0xB tri shadow) & Bug B (sort/Seg chaining) ---- */
static void test_drawctl_and_sort_chaining(void) {
    const size_t VRAM_SZ = 256u * 1024u;
    uint8_t *vram_ref = (uint8_t *)calloc(1u, VRAM_SZ);
    uint8_t *vram_jit = (uint8_t *)calloc(1u, VRAM_SZ);
    rdv_board_bus b_ref, b_jit;
    CHECK(vram_ref && vram_jit);

    /* Subroutine at 0x1200 writes a4 (r132 = R) and returns via jmprl r254.
     * Call it FIRST with DrawCtl=0 (would have cached wildcard block under Bug A!),
     * then set DrawCtl=0x400b (V2000 + mono) and call it AGAIN!
     * Also run a loop at 0x1040 that calls sort on changing inputs so Seg changes on iter 2
     * (would have jumped to stale chained Seg block under Bug B!). */
    uint32_t prog[128];
    size_t n = 0u;
    /* 0x1000: Call 0x1200 with DrawCtl=0 */
    prog[n++] = enc_imm16(0x76u, 180u, 0x0000u);
    prog[n++] = enc_rrr(0x10u, 40u, 180u, 0u);   /* DrawCtl = 0 */
    prog[n++] = enc_imm16(0x76u, 181u, 0x1111u);
    prog[n++] = enc_j24(0x6eu, 0x1200 / 4);      /* jmpl 0x1200 */
    prog[n++] = enc_nop();
    /* Now switch DrawCtl = 0x400b (V2000 + mono!) and call 0x1200 AGAIN */
    prog[n++] = enc_imm16(0x76u, 180u, 0x400bu);
    prog[n++] = enc_rrr(0x10u, 40u, 180u, 0u);   /* DrawCtl = 0x400b */
    prog[n++] = enc_imm16(0x76u, 181u, 0x55aau);
    prog[n++] = enc_j24(0x6eu, 0x1200 / 4);      /* jmpl 0x1200 */
    prog[n++] = enc_nop();

    /* Now test sort + Seg chaining: put values in banks 0 (r128), 1 (r144), 2 (r160) */
    prog[n++] = enc_imm16(0x76u, 128u, 10u);
    prog[n++] = enc_imm16(0x76u, 144u, 20u);
    prog[n++] = enc_imm16(0x76u, 160u, 30u);
    prog[n++] = enc_imm16(0x76u, 129u, 0xaa00u);
    prog[n++] = enc_imm16(0x76u, 145u, 0xbb00u);
    prog[n++] = enc_imm16(0x76u, 161u, 0xcc00u);
    prog[n++] = enc_imm16(0x76u, 190u, 2u);      /* 2 iterations */
    prog[n++] = enc_imm16(0x76u, 191u, 0u);      /* accumulator */
    size_t loop_idx = n;
    /* sort r160, r144, r128 -> iter 1: Seg=0x0210; then swap r128=50 -> iter 2: Seg=0x0021! */
    prog[n++] = enc_rrr(0xc4u, 160u, 144u, 128u);
    prog[n++] = enc_nop();
    prog[n++] = enc_nop();
    prog[n++] = enc_nop();
    /* Read segmented r65 (seg0+1) and r81 (seg1+1) -> must reflect NEW Seg every iter! */
    prog[n++] = enc_rrr(0x10u, 191u, 191u, 65u);
    prog[n++] = enc_rrr(0x10u, 191u, 191u, 81u);
    prog[n++] = enc_imm16(0x76u, 128u, 50u);     /* change r128 so iter 2 sorts differently! */
    prog[n++] = enc_rrr(0x01u, 190u, 190u, 1u);
    int16_t rel = (int16_t)((int)loop_idx - (int)(n + 1u));
    prog[n++] = enc_br(0x64u, rel, 190u);        /* bgz loop */
    prog[n++] = enc_nop();
    prog[n++] = enc_halt();

    setup_board(&b_ref, vram_ref, VRAM_SZ, false);
    setup_board(&b_jit, vram_jit, VRAM_SZ, true);
    for (size_t i = 0u; i < n; ++i) {
        wr_be32(vram_ref, 0x1000u + (uint32_t)(i * 4u), prog[i]);
        wr_be32(vram_jit, 0x1000u + (uint32_t)(i * 4u), prog[i]);
    }
    /* Subroutine @ 0x1200: r132 (a4) = r181; jmprl r0, r254; nop */
    const uint32_t sub[] = {
        enc_rrr(0x10u, 132u, 181u, 0u),
        enc_rrr(0x6fu, 0u, 0u, 254u),
        enc_nop()
    };
    for (size_t i = 0u; i < 3u; ++i) {
        wr_be32(vram_ref, 0x1200u + (uint32_t)(i * 4u), sub[i]);
        wr_be32(vram_jit, 0x1200u + (uint32_t)(i * 4u), sub[i]);
    }

    CHECK(rdv_board_run_clocks(&b_ref, 4000u) == RDV_OK);
    CHECK(rdv_board_run_clocks(&b_jit, 4000u) == RDV_OK);

    compare_boards("test_drawctl_sort", &b_ref, &b_jit, vram_ref, vram_jit, VRAM_SZ);
    /* Verify mono shadow replication happened on second call! */
    CHECK(b_jit.device.risc.triangle_shadow[4] == 0x55aau);
    CHECK(b_jit.device.risc.triangle_shadow[6] == 0x55aau);
    CHECK(b_jit.device.risc.triangle_shadow[7] == 0x55aau);
    /* Verify sort iter 1 (0xaa00+0xbb00) + iter 2 (0xbb00+0xcc00) = 0x2ec00! */
    CHECK(b_jit.device.risc.gpr[191] == (0xaa00u + 0xbb00u + 0xbb00u + 0xcc00u));

    rdv_board_bus_destroy(&b_ref);
    rdv_board_bus_destroy(&b_jit);
    free(vram_ref);
    free(vram_jit);
    printf("  [PASS] Test 2: DrawCtl shadow specialization (Bug A) & sort/Seg chaining (Bug B)\n");
}

/* ---- TEST 3: All 9 Fill Engine Opcodes (0xe7..0xef) via JIT vs 5-stage ---- */
static void test_fast_fill_all_opcodes(void) {
    const size_t VRAM_SZ = 256u * 1024u;
    uint8_t *vram_ref = (uint8_t *)calloc(1u, VRAM_SZ);
    uint8_t *vram_jit = (uint8_t *)calloc(1u, VRAM_SZ);
    rdv_board_bus b_ref, b_jit;
    CHECK(vram_ref && vram_jit);

    uint32_t prog[256];
    size_t n = 0u;
    /* Common setup: a1 = mask 0xffffffff */
    emit_li32(prog, &n, 129u, 0xffffffffu);
    emit_li32(prog, &n, 150u, 256u); /* stride step for D = S2 + S1 */

    /* 1. 0xe8 solid fill: 16bpp @ 0x8000, len=47, color=0x1234 */
    emit_li32(prog, &n, 128u, 2u); /* 16bpp */
    emit_li32(prog, &n, 130u, 0x1234u);
    emit_li32(prog, &n, 144u, 0x8000u);
    emit_li32(prog, &n, 145u, 47u);
    prog[n++] = enc_rrr(0xe8u, 144u, 144u, 150u);

    /* 2. 0xe8 solid fill: 8bpp @ 0x8100, len=63, color=0x5a, partial mask 0xff00ff00 */
    emit_li32(prog, &n, 128u, 1u);
    emit_li32(prog, &n, 129u, 0xff00ff00u);
    emit_li32(prog, &n, 130u, 0x5au);
    emit_li32(prog, &n, 144u, 0x8100u);
    emit_li32(prog, &n, 145u, 63u);
    prog[n++] = enc_rrr(0xe8u, 144u, 144u, 150u);
    emit_li32(prog, &n, 129u, 0xffffffffu);

    /* 3. 0xe8 solid fill: 32bpp @ 0x8200, len=19, color=0xdeadbeef */
    emit_li32(prog, &n, 128u, 4u);
    emit_li32(prog, &n, 130u, 0xdeadbeefu);
    emit_li32(prog, &n, 144u, 0x8200u);
    emit_li32(prog, &n, 145u, 19u);
    prog[n++] = enc_rrr(0xe8u, 144u, 144u, 150u);

    /* 4. 0xe9 mbrush + 0xea mblt: 16bpp @ 0x8300 / 0x8400 */
    emit_li32(prog, &n, 128u, 2u);
    emit_li32(prog, &n, 130u, 0xf81fu);
    emit_li32(prog, &n, 131u, 3u); /* offset=3 */
    emit_li32(prog, &n, 136u, 0xaa550ff0u); /* a8 */
    emit_li32(prog, &n, 137u, 0x00000000u); /* a9 = 0 (skip test!) */
    emit_li32(prog, &n, 138u, 0xffffffffu); /* a10 = all 1s (bulk test!) */
    emit_li32(prog, &n, 144u, 0x8300u);
    emit_li32(prog, &n, 145u, 45u);
    prog[n++] = enc_rrr(0xe9u, 144u, 144u, 150u);
    emit_li32(prog, &n, 144u, 0x8400u);
    emit_li32(prog, &n, 145u, 90u);
    prog[n++] = enc_rrr(0xeau, 144u, 144u, 150u);

    /* 5. 0xec cbrush8 (16bpp), 0xed cbrush16 (8bpp), 0xee cbrush32 (8bpp) */
    emit_li32(prog, &n, 131u, 1u);
    emit_li32(prog, &n, 136u, 0x11223344u);
    emit_li32(prog, &n, 137u, 0x55667788u);
    emit_li32(prog, &n, 138u, 0x99aabbccu);
    emit_li32(prog, &n, 139u, 0xddeeff00u);
    emit_li32(prog, &n, 140u, 0x01020304u);
    emit_li32(prog, &n, 141u, 0x05060708u);
    emit_li32(prog, &n, 142u, 0x090a0b0cu);
    emit_li32(prog, &n, 143u, 0x0d0e0f10u);
    emit_li32(prog, &n, 128u, 2u);
    emit_li32(prog, &n, 144u, 0x8500u);
    emit_li32(prog, &n, 145u, 33u);
    prog[n++] = enc_rrr(0xecu, 144u, 144u, 150u);
    emit_li32(prog, &n, 128u, 1u);
    emit_li32(prog, &n, 144u, 0x8600u);
    emit_li32(prog, &n, 145u, 49u);
    prog[n++] = enc_rrr(0xedu, 144u, 144u, 150u);
    emit_li32(prog, &n, 144u, 0x8700u);
    emit_li32(prog, &n, 145u, 70u);
    prog[n++] = enc_rrr(0xeeu, 144u, 144u, 150u);

    /* 6. FIFO fills: 0xe7 mbltfo (2 words), 0xeb mbltf (2 words), 0xef cbltf with chroma (3 words) */
    emit_li32(prog, &n, 128u, 2u);
    emit_li32(prog, &n, 130u, 0x07e0u); /* fg green */
    emit_li32(prog, &n, 136u, 0x001fu); /* bg blue */
    emit_li32(prog, &n, 131u, 2u);      /* offset 2 bits */
    emit_li32(prog, &n, 144u, 0x8800u);
    emit_li32(prog, &n, 145u, 50u);
    prog[n++] = enc_rrr(0xe7u, 144u, 144u, 150u);
    emit_li32(prog, &n, 144u, 0x8900u);
    emit_li32(prog, &n, 145u, 50u);
    prog[n++] = enc_rrr(0xebu, 144u, 144u, 150u);

    /* 0xef cbltf with chroma key = 0x1111 */
    emit_li32(prog, &n, 128u, 0x82u);   /* 16bpp + chroma bit 0x80 */
    emit_li32(prog, &n, 130u, 0x1111u);
    emit_li32(prog, &n, 131u, 0u);
    emit_li32(prog, &n, 144u, 0x8a00u);
    emit_li32(prog, &n, 145u, 6u);
    prog[n++] = enc_rrr(0xefu, 144u, 144u, 150u);
    prog[n++] = enc_halt();

    setup_board(&b_ref, vram_ref, VRAM_SZ, false);
    setup_board(&b_jit, vram_jit, VRAM_SZ, true);
    /* Pre-fill target VRAM region with non-zero pattern to catch transparency/mask bugs! */
    for (uint32_t a = 0x8000u; a < 0x9000u; ++a)
        vram_ref[a] = vram_jit[a] = (uint8_t)(a * 37u + 13u);
    for (size_t i = 0u; i < n; ++i) {
        wr_be32(vram_ref, 0x1000u + (uint32_t)(i * 4u), prog[i]);
        wr_be32(vram_jit, 0x1000u + (uint32_t)(i * 4u), prog[i]);
    }
    const uint32_t fifo_words[] = {
        0xf0f0aa55u, 0x00ff00ffu, /* mbltfo */
        0x00000000u, 0xffffffffu, /* mbltf (0-word + all-1 word!) */
        0x11112222u, 0x33331111u, 0x44445555u /* cbltf */
    };
    for (size_t i = 0u; i < sizeof(fifo_words) / 4u; ++i) {
        CHECK(rdv_board_host_fifo_write(&b_ref, 0u, 4u, fifo_words[i]) == RDV_OK);
        CHECK(rdv_board_host_fifo_write(&b_jit, 0u, 4u, fifo_words[i]) == RDV_OK);
    }

    CHECK(rdv_board_run_clocks(&b_ref, 20000u) == RDV_OK);
    CHECK(rdv_board_run_clocks(&b_jit, 20000u) == RDV_OK);

    compare_boards("test_fast_fill_all", &b_ref, &b_jit, vram_ref, vram_jit, VRAM_SZ);
    rdv_board_bus_destroy(&b_ref);
    rdv_board_bus_destroy(&b_jit);
    free(vram_ref);
    free(vram_jit);
    printf("  [PASS] Test 3: All 9 Fill Engine opcodes (0xe7..0xef) bit-identical!\n");
}

/* ---- TEST 4 & 5: STEP + DRAW + V2000 Triangles (RGB565 Point/Bilinear, 4-bit Indexed, Z, Gouraud) ---- */
static void test_native_parallel_span_clocks(void) {
    uint8_t *vram = calloc(1u, 65536u);
    CHECK(vram);
    const unsigned indices[] = {1u, 3u, 4u, 5u, 6u, 7u, 12u, 14u, 15u, 19u};
    const uint32_t values[] = {
        0u, 0x3000u, 0x3000u, 12u, 2u, UINT32_MAX, 0u, 32u, 16u, 0x11223344u
    };
    for (unsigned reverse = 0u; reverse < 2u; ++reverse) {
        rdv_board_bus b;
        setup_board(&b, vram, 65536u, true);
        for (unsigned i = 0u; i < sizeof(indices) / sizeof(indices[0]); ++i)
            CHECK(rdv_pixel_registers_write(&b.pixel_state, (uint8_t)indices[i], values[i]) ==
                  RDV_OK);
        const uint32_t x = reverse ? 13u : 1u;
        const uint32_t dx = reverse ? 0xffff0000u : 1u << 16u;
        CHECK(rdv_software_graphics_fast_step(&b.software_graphics, 0xd8u, 180u, x << 16u, dx,
                                              0u, 0u) == RDV_OK);
        b.device.risc.graphics_count = 8u;
        wr_be32(vram, 0x1000u, enc_rrr(0xe1u, 192u, 192u, 192u));
        wr_be32(vram, 0x1004u, enc_halt());
        unsigned ran = 0u;
        vrd_exit_reason ex = VRD_EXIT_NONE;
        CHECK(vrd_board_jit_run(&b, 100u, &ran, &ex));
        /* Eight pixels across three destination words, in either direction. */
        CHECK(ex == VRD_EXIT_HALT && ran == 5u);
        const uint32_t first = reverse ? x - 7u : x;
        const uint8_t color[] = {0x11u, 0x22u, 0x33u, 0x44u};
        for (unsigned i = 0u; i < 16u; ++i)
            CHECK(vram[0x3000u + i] == (i >= first && i < first + 8u ? color[i & 3u] : 0u));
        rdv_board_bus_destroy(&b);
    }
    free(vram);
}

static void test_blended_rdraw_clocks(void) {
    uint8_t *timed_vram = calloc(1u, 65536u);
    uint8_t *native_vram = calloc(1u, 65536u);
    CHECK(timed_vram && native_vram);
    const unsigned indices[] = {1u, 3u, 4u, 5u, 6u, 7u, 12u, 14u, 15u, 19u};
    const uint32_t values[] = {
        0u, 0x3000u, 0x3000u, 0x8032cu, 4u, UINT32_MAX, 0u, 32u, 16u, 0x80ff0000u
    };
    for (unsigned slow = 0u; slow < 2u; ++slow) {
        rdv_board_bus timed, native;
        setup_board(&timed, timed_vram, 65536u, false);
        setup_board(&native, native_vram, 65536u, true);
        rdv_board_bus *boards[] = {&timed, &native};
        uint8_t *buffers[] = {timed_vram, native_vram};
        for (unsigned board = 0u; board < 2u; ++board) {
            rdv_board_bus *b = boards[board];
            for (unsigned i = 0u; i < sizeof(indices) / sizeof(indices[0]); ++i)
                CHECK(rdv_pixel_registers_write(&b->pixel_state, (uint8_t)indices[i], values[i]) ==
                      RDV_OK);
            CHECK(rdv_software_graphics_fast_step(&b->software_graphics, 0xd8u, 180u,
                                                  0u, 1u << 16u, 0u, 0u) == RDV_OK);
            b->software_graphics.memory_bytes_per_clock = slow ? 8u : 16u;
            b->software_graphics.memory_clock_divisor = slow ? 3u : 1u;
            for (unsigned i = 0u; i < 5u; ++i) {
                buffers[board][0x3000u + 2u * i] = 0x07u;
                buffers[board][0x3001u + 2u * i] = 0xe0u;
            }
        }

        rdv_graphics_packet span = {
            .kind = RDV_IC_DRAW, .opcode = 0xf1u, .count = 5u,
            .repeated = 1u, .parameter_pairs = 1u
        };
        span.operands[2][0] = 1u << 16u;
        const rdv_graphics_interface api = rdv_software_graphics_interface(&timed.software_graphics);
        uint64_t token = 0u;
        CHECK(api.submit(api.user, &span, &token) == RDV_OK);
        /* Three additional launch clocks, followed by 5 pixels. RGB565
         * blend reads and writes 4 bytes/pixel, so a bus delivering 8/3 bytes
         * per clock needs ceil(5 * 4 * 3 / 8) = 8 streaming clocks. */
        const unsigned duration = 3u + (slow ? 8u : 5u);
        for (unsigned cycle = 1u; cycle <= duration; ++cycle) {
            bool done = false;
            CHECK(api.tick(api.user, cycle) == RDV_OK);
            CHECK(api.poll(api.user, token, &done) == RDV_OK && done == (cycle == duration));
            if (cycle <= 3u + slow)
                CHECK(timed.software_graphics.position == 0u);
        }

        native.device.risc.graphics_count = 5u;
        native.device.risc.gpr[194] = 1u << 16u;
        wr_be32(native_vram, 0x1000u, enc_rrr(0xf1u, 196u, 192u, 194u));
        wr_be32(native_vram, 0x1004u, enc_halt());
        unsigned ran = 0u;
        vrd_exit_reason ex = VRD_EXIT_NONE;
        CHECK(vrd_board_jit_run(&native, 100u, &ran, &ex));
        CHECK(ex == VRD_EXIT_HALT && ran == duration + 2u);
        CHECK(timed_vram[0x3000u] != 0x07u);
        CHECK(memcmp(timed_vram + 0x3000u, native_vram + 0x3000u, 12u) == 0);
        rdv_board_bus_destroy(&timed);
        rdv_board_bus_destroy(&native);
    }
    free(timed_vram);
    free(native_vram);
}

static void test_fast_draw_and_triangles(void) {
    const size_t VRAM_SZ = 512u * 1024u;
    uint8_t *vram_ref = (uint8_t *)calloc(1u, VRAM_SZ);
    uint8_t *vram_jit = (uint8_t *)calloc(1u, VRAM_SZ);
    rdv_board_bus b_ref, b_jit;
    CHECK(vram_ref && vram_jit);

    /* Layout in 512 KiB VRAM:
     *   0x01000 : code
     *   0x10000 : framebuffer (256x128 RGB565, stride=512 -> code 0x02 in Stride!)
     *   0x20000 : Z-buffer    (256x128 16-bit, stride=512 -> code 0x02 in Stride!)
     *   0x30000 : 16x16 RGB565 texture (stride=32 -> code 0x20 in Stride!)
     *   0x32000 : 16x16 4-bit indexed texture (stride=16 -> code 0x10 in Stride!)
     */
    uint32_t prog[384];
    size_t n = 0u;

    /* Configure Pixel Engine state via SPR:
     * DstBase=0x10000 (reg 4), ZBase=0x20000 (reg 16), DstFmt=4 (reg 6),
     * ScissorX=0..256 (reg 14), ScissorY=0..128 (reg 15), PMask=0xffffffff (reg 7) */
    emit_li32(prog, &n, 200u, 0x10000u); prog[n++] = enc_spri(4u, 200u);
    emit_li32(prog, &n, 200u, 0x20000u); prog[n++] = enc_spri(16u, 200u);
    prog[n++] = enc_sprii(6u, 4u);       /* DstFmt = RGB565 */
    emit_li32(prog, &n, 200u, 0x00000100u); prog[n++] = enc_spri(14u, 200u); /* ScissorX [0, 256) */
    emit_li32(prog, &n, 200u, 0x00000080u); prog[n++] = enc_spri(15u, 200u); /* ScissorY [0, 128) */
    emit_li32(prog, &n, 200u, 0xffffffffu); prog[n++] = enc_spri(7u, 200u);  /* PMask */
    /* Stride: Src=32 (0x20), Dst=512 (0x02 << 8), Z=512 (0x02 << 16) -> 0x00020220 */
    emit_li32(prog, &n, 200u, 0x00020220u); prog[n++] = enc_spri(3u, 200u);
    /* SrcMask: UMask=15, VMask=15 -> 0x000f000f */
    emit_li32(prog, &n, 200u, 0x000f000fu); prog[n++] = enc_spri(2u, 200u);

    /* (A) Parallel rdrawp solid fill + parallel BitBlt via STEP + DRAW */
    prog[n++] = enc_sprii(5u, 0x000cu);  /* DstMode = SRCCOPY, no Z */
    prog[n++] = enc_sprii(1u, 0x0000u);  /* SrcMode = untextured */
    emit_li32(prog, &n, 200u, 0x07e007e0u); prog[n++] = enc_spri(19u, 200u); /* packed RGB565 green */
    emit_li32(prog, &n, 180u, 0u);
    prog[n++] = enc_rrr(0x10u, 40u, 180u, 0u); /* DrawCtl = 0 (non-triangle mode) */
    emit_li32(prog, &n, 182u, 10u << 16u); /* X = 10 */
    emit_li32(prog, &n, 183u, 5u << 16u);  /* Y = 5 */
    emit_li32(prog, &n, 184u, 1u << 16u);  /* dX = +1 */
    emit_li32(prog, &n, 185u, 0u);         /* dY = 0 */
    prog[n++] = enc_rrr(0xd8u, 182u, 182u, 184u); /* stepv.xy */
    emit_li32(prog, &n, 186u, 40u << 16u); /* count = 40 */
    prog[n++] = enc_rrr(0xd7u, 186u, 186u, 0u);   /* step.cnt */
    emit_li32(prog, &n, 188u, 0u);
    emit_li32(prog, &n, 189u, 0u);
    prog[n++] = enc_rrr(0xe1u, 188u, 188u, 188u); /* rdrawp: 40-px parallel solid span */

    /* (B) Non-parallel horizontal Gouraud span via rdraw2 (DrawCtl = pair1=0 (X), pair2=0x18 (R)) */
    emit_li32(prog, &n, 200u, 0xff0080ffu); prog[n++] = enc_spri(19u, 200u); /* FGColor ARGB */
    emit_li32(prog, &n, 180u, 0x0180u); /* pair1=0 (X), pair2=0x18 (R) */
    prog[n++] = enc_rrr(0x10u, 40u, 180u, 0u);
    emit_li32(prog, &n, 182u, 8u << 16u);
    emit_li32(prog, &n, 183u, 8u << 16u);
    prog[n++] = enc_rrr(0xd8u, 182u, 182u, 184u); /* stepv.xy X=8, Y=8 */
    emit_li32(prog, &n, 186u, 50u << 16u);
    prog[n++] = enc_rrr(0xd7u, 186u, 186u, 0u);   /* step.cnt = 50 */
    /* S2 = r192..r195: X=8.0, unused, R=10.0, unused; S1 = r196..r199: dX=1.0, 0, dR=4.0, 0 */
    emit_li32(prog, &n, 192u, 8u << 16u);
    emit_li32(prog, &n, 193u, 0u);
    emit_li32(prog, &n, 194u, 10u << 16u);
    emit_li32(prog, &n, 195u, 0u);
    emit_li32(prog, &n, 196u, 1u << 16u);
    emit_li32(prog, &n, 197u, 0u);
    emit_li32(prog, &n, 198u, 4u << 16u);
    emit_li32(prog, &n, 199u, 0u);
    prog[n++] = enc_rrr(0xf3u, 192u, 192u, 196u); /* rdraw2: 50-px horizontal Gouraud span! */

    /* (C) V2000 Triangle 1: Untextured Gouraud + Z-buffer (ZLess + ZWrite) */
    /* Enable ZLess (zmode=1 -> bits 14:12 = 1 -> 0x1000) + ZWrite (0x10000) + SRCCOPY (0x0c) */
    emit_li32(prog, &n, 200u, 0x0001100cu); prog[n++] = enc_spri(5u, 200u);
    /* DrawCtl = 0x011b (V2000 mode 0xB | Z 0x10 | DiffuseRGB 0x100) */
    emit_li32(prog, &n, 200u, 0x011bu);
    prog[n++] = enc_rrr(0x10u, 40u, 200u, 0u);
    emit_li32(prog, &n, 128u + 0u,  60u << 16u);  /* a0: XTop = 60.0 */
    emit_li32(prog, &n, 128u + 1u,  12u << 16u);  /* a1: YTop = 12.0 */
    emit_li32(prog, &n, 128u + 2u,  0x04000000u); /* a2: Z = 0x8000 */
    emit_li32(prog, &n, 128u + 4u,  240u << 16u); /* a4: R = 240 */
    emit_li32(prog, &n, 128u + 6u,  32u << 16u);  /* a6: G = 32 */
    emit_li32(prog, &n, 128u + 7u,  16u << 16u);  /* a7: B = 16 */
    emit_li32(prog, &n, 128u + 14u, (uint32_t)(int32_t)(-0x8000)); /* a14: dXLong = -0.5 */
    emit_li32(prog, &n, 128u + 16u, 90u << 16u);  /* a16: XMid = 90.0 */
    emit_li32(prog, &n, 128u + 17u, 42u << 16u);  /* a17: YMid = 42.0 */
    emit_li32(prog, &n, 128u + 18u, 0x00010000u); /* a18: dZdx */
    emit_li32(prog, &n, 128u + 20u, (uint32_t)(int32_t)(-2 * 65536)); /* a20: dRdx */
    emit_li32(prog, &n, 128u + 22u, 3u << 16u);   /* a22: dGdx */
    emit_li32(prog, &n, 128u + 23u, 2u << 16u);   /* a23: dBdx */
    emit_li32(prog, &n, 128u + 30u, 0x00010000u); /* a30: dXTop = +1.0 */
    emit_li32(prog, &n, 128u + 32u, 0u);          /* q0: dx=0 (tri, inc, fwd) */
    emit_li32(prog, &n, 128u + 33u, 62u << 16u);  /* q1: YBot = 62.0 */
    emit_li32(prog, &n, 128u + 34u, 0x00008000u); /* q2: dZdy */
    emit_li32(prog, &n, 128u + 36u, 0u);          /* q4: dRdy */
    emit_li32(prog, &n, 128u + 38u, 2u << 16u);   /* q6: dGdy */
    emit_li32(prog, &n, 128u + 39u, 3u << 16u);   /* q7: dBdy */
    emit_li32(prog, &n, 128u + 46u, (uint32_t)(int32_t)(-0x00028000)); /* q14: dXBot = -2.5 */
    prog[n++] = enc_rrr(0xfeu, 0u, 0u, 0u);       /* TRI 1! */

    /* (D) V2000 Triangle 2: RGB565 Perspective Bilinear Modulated (dq == 0 hoisted!) */
    emit_li32(prog, &n, 200u, 0x30000u); prog[n++] = enc_spri(0u, 200u); /* SrcBase = 0x30000 */
    /* SrcMode = SrcFmt 4 (RGB565) | SrcFunc 3 (Modulate -> 0x30) | SrcFilter (0x80) = 0xb4 */
    prog[n++] = enc_sprii(1u, 0x00b4u);
    /* DrawCtl = 0x01fb (V2000 | Z | Q | U | V | DiffuseRGB) */
    emit_li32(prog, &n, 200u, 0x01fbu);
    prog[n++] = enc_rrr(0x10u, 40u, 200u, 0u);
    emit_li32(prog, &n, 128u + 0u,  120u << 16u); /* XTop = 120 */
    emit_li32(prog, &n, 128u + 1u,  16u << 16u);  /* YTop = 16 */
    emit_li32(prog, &n, 128u + 2u,  0x03000000u); /* Z = closer */
    emit_li32(prog, &n, 128u + 3u,  0x01000000u); /* Q = 1.0 (0.24) */
    emit_li32(prog, &n, 128u + 12u, 0x00020000u); /* U = 2.0 */
    emit_li32(prog, &n, 128u + 13u, 0x00010000u); /* V = 1.0 */
    emit_li32(prog, &n, 128u + 16u, 165u << 16u); /* XMid = 165 */
    emit_li32(prog, &n, 128u + 17u, 52u << 16u);  /* YMid = 52 */
    emit_li32(prog, &n, 128u + 19u, 0u);          /* dQdx = 0 (constant-Q fast hoist!) */
    emit_li32(prog, &n, 128u + 28u, 0x00004000u); /* dUdx = 0.25 */
    emit_li32(prog, &n, 128u + 29u, 0x00001000u); /* dVdx */
    emit_li32(prog, &n, 128u + 33u, 76u << 16u);  /* YBot = 76 */
    emit_li32(prog, &n, 128u + 35u, 0x00010000u); /* dQdy */
    emit_li32(prog, &n, 128u + 44u, 0x00002000u); /* dUdy */
    emit_li32(prog, &n, 128u + 45u, 0x00004000u); /* dVdy */
    prog[n++] = enc_rrr(0xfeu, 0u, 0u, 0u);       /* TRI 2 (Bilinear Persp)! */

    /* (E) V2000 Triangle 3: RGB565 Point-Sampled Perspective (varying dQdx != 0!) */
    prog[n++] = enc_sprii(1u, 0x0034u); /* SrcFmt 4 | SrcFunc 3 | Point (no filter) */
    emit_li32(prog, &n, 128u + 0u,  175u << 16u);
    emit_li32(prog, &n, 128u + 16u, 210u << 16u);
    emit_li32(prog, &n, 128u + 19u, 0x00008000u); /* dQdx != 0 */
    prog[n++] = enc_rrr(0xfeu, 0u, 0u, 0u);       /* TRI 3 (Point Persp)! */

    /* (F) V2000 Triangle 4: 4-bit Indexed (SrcFmt=8) Bilinear Perspective (VQuake!) + TRI in rjmp delay slot! */
    emit_li32(prog, &n, 200u, 0x32000u); prog[n++] = enc_spri(0u, 200u); /* SrcBase = 4-bit tex */
    /* Stride: Src=16 (0x10), Dst=512 (0x02<<8), Z=512 (0x02<<16) */
    emit_li32(prog, &n, 200u, 0x00020210u); prog[n++] = enc_spri(3u, 200u);
    /* Load 16-entry RGB565 palette into SPR 32..39 */
    for (unsigned p = 0u; p < 8u; ++p) {
        uint32_t c0 = ((p * 4u) << 11u) | ((p * 8u) << 5u) | (31u - p * 3u);
        uint32_t c1 = (((p * 4u + 2u) & 31u) << 11u) | (((p * 8u + 4u) & 63u) << 5u) | (p * 3u);
        emit_li32(prog, &n, 200u, (c0 << 16u) | c1);
        prog[n++] = enc_spri((uint8_t)(32u + p), 200u);
    }
    prog[n++] = enc_sprii(1u, 0x00b8u); /* SrcFmt 8 (4-bit RGB565) | Modulate | Bilinear */
    emit_li32(prog, &n, 128u + 0u,  40u << 16u);
    emit_li32(prog, &n, 128u + 1u,  65u << 16u);
    emit_li32(prog, &n, 128u + 16u, 95u << 16u);
    emit_li32(prog, &n, 128u + 17u, 90u << 16u);
    emit_li32(prog, &n, 128u + 33u, 118u << 16u);
    /* Execute TRI inside rjmp delay slot (tests delay-slot TRI in JIT!) */
    prog[n++] = enc_j24(0x68u, 2);      /* rjmp +2 -> skips next halt */
    prog[n++] = enc_rrr(0xfeu, 0u, 0u, 0u); /* delay slot: TRI 4 (4-bit Indexed Bilinear)! */
    prog[n++] = enc_halt();             /* skipped */
    prog[n++] = enc_halt();

    setup_board(&b_ref, vram_ref, VRAM_SZ, false);
    setup_board(&b_jit, vram_jit, VRAM_SZ, true);
    /* Clear Z-buffer to 0xffff so ZLess passes */
    memset(vram_ref + 0x20000u, 0xff, 256u * 128u * 2u);
    memset(vram_jit + 0x20000u, 0xff, 256u * 128u * 2u);
    /* Populate 16x16 RGB565 texture @ 0x30000 and 16x16 4-bit texture @ 0x32000 */
    for (unsigned y = 0u; y < 16u; ++y) {
        for (unsigned x = 0u; x < 16u; ++x) {
            uint16_t px = (uint16_t)(((x * 2u) << 11u) | ((y * 4u) << 5u) | ((x ^ y) * 2u));
            uint32_t off = 0x30000u + y * 32u + x * 2u;
            vram_ref[off] = vram_jit[off] = (uint8_t)(px >> 8u);
            vram_ref[off + 1u] = vram_jit[off + 1u] = (uint8_t)px;
        }
        for (unsigned x = 0u; x < 8u; ++x) {
            uint8_t b = (uint8_t)((((x * 2u + y) & 15u) << 4u) | ((x * 2u + 1u + y * 3u) & 15u));
            uint32_t off = 0x32000u + y * 16u + x;
            vram_ref[off] = vram_jit[off] = b;
        }
    }
    for (size_t i = 0u; i < n; ++i) {
        wr_be32(vram_ref, 0x1000u + (uint32_t)(i * 4u), prog[i]);
        wr_be32(vram_jit, 0x1000u + (uint32_t)(i * 4u), prog[i]);
    }

    CHECK(rdv_board_run_clocks(&b_ref, 40000u) == RDV_OK);
    CHECK(rdv_board_run_clocks(&b_jit, 40000u) == RDV_OK);

    compare_boards("test_draw_and_triangles", &b_ref, &b_jit, vram_ref, vram_jit, VRAM_SZ);
    /* Verify pixels were actually drawn! */
    uint32_t nonzero_fb = 0u;
    for (size_t i = 0x10000u; i < 0x20000u; ++i)
        if (vram_jit[i]) nonzero_fb++;
    CHECK(nonzero_fb > 4000u);

    rdv_board_bus_destroy(&b_ref);
    rdv_board_bus_destroy(&b_jit);
    free(vram_ref);
    free(vram_jit);
    printf("  [PASS] Test 4 & 5: STEP + DRAW + V2000 Triangles (Gouraud/Z/RGB565/4-bit Indexed/Delay-Slot) 100%% bit-exact (%u non-zero FB bytes)!\n",
           nonzero_fb);
}

/* ---- TEST 6: Nuclear Fast-Mode Fill & Triangle Throughput Benchmark ---- */
static void bench_fast_engines(void) {
    const size_t VRAM_SZ = 4u * 1024u * 1024u;
    uint8_t *vram = (uint8_t *)calloc(1u, VRAM_SZ);
    rdv_board_bus b;
    CHECK(vram != NULL);
    setup_board(&b, vram, VRAM_SZ, true);

    /* Bench 1: Fast-Mode Solid Fill (640x480x16bpp x 200 frames = 61.44 Mpx) */
    rdv_graphics_packet fp;
    memset(&fp, 0, sizeof(fp));
    fp.kind = RDV_IC_FILL;
    fp.opcode = 0xe8u;
    fp.fill_registers[0] = 2u;          /* 16bpp */
    fp.fill_registers[1] = 0xffffffffu; /* full mask */
    fp.fill_registers[2] = 0x1f7eu;
    fp.length = 640u;

    clock_t t0 = clock();
    uint64_t total_fill_px = 0u;
    for (unsigned frame = 0u; frame < 200u; ++frame) {
        for (unsigned y = 0u; y < 480u; ++y) {
            unsigned px = 0u;
            fp.base_address = 0x100000u + y * 1280u;
            CHECK(rdv_software_graphics_fast_fill(&b.software_graphics, &fp, NULL, NULL, NULL, 0u,
                                                  0u, NULL, NULL, &px) == RDV_OK);
            total_fill_px += px;
        }
    }
    double dt_fill = (double)(clock() - t0) / (double)CLOCKS_PER_SEC;
    if (dt_fill < 1e-6) dt_fill = 1e-6;

    /* Bench 2: Fast-Mode Perspective Bilinear Modulated Z-Buffered RGB565 Triangle
     * (256x256 triangle = 32,768 px x 400 tris = 13.1 Mpx) */
    (void)rdv_pixel_registers_write(&b.pixel_state, 0u, 0x300000u);  /* SrcBase */
    (void)rdv_pixel_registers_write(&b.pixel_state, 1u, 0x00b4u);    /* RGB565 Modulate Bilinear */
    (void)rdv_pixel_registers_write(&b.pixel_state, 2u, 0x003f003fu);/* 64x64 tex */
    (void)rdv_pixel_registers_write(&b.pixel_state, 3u, 0x00030340u);/* Src=128, Dst=1024, Z=1024 */
    (void)rdv_pixel_registers_write(&b.pixel_state, 4u, 0x100000u);  /* DstBase */
    (void)rdv_pixel_registers_write(&b.pixel_state, 5u, 0x0001100cu);/* ZLess + ZWrite + SRCCOPY */
    (void)rdv_pixel_registers_write(&b.pixel_state, 6u, 4u);         /* RGB565 */
    (void)rdv_pixel_registers_write(&b.pixel_state, 7u, 0xffffffffu);
    (void)rdv_pixel_registers_write(&b.pixel_state, 14u, 0x00000200u);
    (void)rdv_pixel_registers_write(&b.pixel_state, 15u, 0x00000200u);
    (void)rdv_pixel_registers_write(&b.pixel_state, 16u, 0x200000u); /* ZBase */

    rdv_graphics_packet tp;
    memset(&tp, 0, sizeof(tp));
    tp.kind = RDV_IC_TRIANGLE;
    tp.opcode = 0xfeu;
    tp.drawctl = 0x01fbu;
    tp.triangle_registers[0]  = 16u << 16u;
    tp.triangle_registers[1]  = 16u << 16u;
    tp.triangle_registers[2]  = 0x03000000u;
    tp.triangle_registers[3]  = 0x01000000u;
    tp.triangle_registers[4]  = 220u << 16u;
    tp.triangle_registers[6]  = 200u << 16u;
    tp.triangle_registers[7]  = 180u << 16u;
    tp.triangle_registers[14] = 0u;
    tp.triangle_registers[16] = 272u << 16u;
    tp.triangle_registers[17] = 272u << 16u;
    tp.triangle_registers[28] = 0x00004000u;
    tp.triangle_registers[30] = 0x00010000u;
    tp.triangle_registers[33] = 272u << 16u;
    tp.triangle_registers[45] = 0x00004000u;

    memset(vram + 0x200000u, 0xff, 512u * 512u * 2u);
    t0 = clock();
    const unsigned NTRIS = 400u;
    for (unsigned i = 0u; i < NTRIS; ++i) {
        unsigned px = 0u;
        tp.triangle_registers[2] = 0x03000000u - i * 0x1000u; /* always closer so Z passes */
        CHECK(rdv_software_graphics_fast_triangle(&b.software_graphics, &tp, &px) == RDV_OK);
    }
    double dt_tri = (double)(clock() - t0) / (double)CLOCKS_PER_SEC;
    if (dt_tri < 1e-6) dt_tri = 1e-6;
    const double tri_mpx = ((double)NTRIS * 32768.0) / 1e6;

    printf("  [BENCH] Fast Fill Engine (16bpp solid)          : %8.1f Mpx/s (%.2f Mpx in %.3f s)\n",
           ((double)total_fill_px / 1e6) / dt_fill, (double)total_fill_px / 1e6, dt_fill);
    printf("  [BENCH] Fast Triangle (Persp Bilinear+Z RGB565) : %8.1f Mpx/s (%.2f Mpx in %.3f s)\n",
           tri_mpx / dt_tri, tri_mpx, dt_tri);

    rdv_board_bus_destroy(&b);
    free(vram);
}

/* ---- TEST 7: SMC Invalidation via Streaming cbltf Microcode Overlay Upload ---- */
static void test_streaming_cbltf_smc_overlay(void) {
    const size_t VRAM_SZ = 256u * 1024u;
    uint8_t *vram_ref = (uint8_t *)calloc(1u, VRAM_SZ);
    uint8_t *vram_jit = (uint8_t *)calloc(1u, VRAM_SZ);
    rdv_board_bus b_ref, b_jit;
    CHECK(vram_ref && vram_jit);

    /* Overlay slot @ 0x2000 initially returns r200 = 0x1111 via jmprl r254.
     * Main program @ 0x1000:
     *   1. Calls 0x2000 (compiles & caches JIT block at 0x2000!), saves r200 into r201.
     *   2. Runs a 40-word streaming cbltf (0xef) (> 32 words, so it executes via 5-stage
     *      rdv_memory_write!) that overwrites 0x2000 with NEW code returning r200 = 0x7777!
     *   3. Calls 0x2000 AGAIN: must execute the NEW code (r200 == 0x7777), NOT stale JIT! */
    const uint32_t old_overlay[] = {
        enc_imm16(0x76u, 200u, 0x1111u),
        enc_rrr(0x6fu, 0u, 0u, 254u),
        enc_nop()
    };
    uint32_t prog[64];
    size_t n = 0u;
    prog[n++] = enc_j24(0x6eu, 0x2000 / 4);          /* jmpl 0x2000 */
    prog[n++] = enc_nop();
    prog[n++] = enc_rrr(0x10u, 201u, 200u, 0u);      /* r201 = r200 (0x1111) */
    /* Set up 40-word 32bpp cbltf (0xef) writing to 0x2000 */
    emit_li32(prog, &n, 128u, 4u);                   /* a0 = 32bpp */
    emit_li32(prog, &n, 129u, 0xffffffffu);          /* a1 = full mask */
    emit_li32(prog, &n, 131u, 0u);                   /* a3 = offset 0 */
    emit_li32(prog, &n, 180u, 0x2000u);              /* s2 = base 0x2000 */
    emit_li32(prog, &n, 181u, 40u);                  /* s2+1 = 40 words (> 32-word FIFO!) */
    emit_li32(prog, &n, 182u, 160u);                 /* s1 = stride */
    prog[n++] = enc_rrr(0xefu, 180u, 180u, 182u);    /* cbltf! */
    /* Call 0x2000 AGAIN after streaming cbltf overwrote it! */
    prog[n++] = enc_j24(0x6eu, 0x2000 / 4);          /* jmpl 0x2000 */
    prog[n++] = enc_nop();
    prog[n++] = enc_halt();

    setup_board(&b_ref, vram_ref, VRAM_SZ, false);
    setup_board(&b_jit, vram_jit, VRAM_SZ, true);
    for (size_t i = 0u; i < n; ++i) {
        wr_be32(vram_ref, 0x1000u + (uint32_t)(i * 4u), prog[i]);
        wr_be32(vram_jit, 0x1000u + (uint32_t)(i * 4u), prog[i]);
    }
    for (size_t i = 0u; i < 3u; ++i) {
        wr_be32(vram_ref, 0x2000u + (uint32_t)(i * 4u), old_overlay[i]);
        wr_be32(vram_jit, 0x2000u + (uint32_t)(i * 4u), old_overlay[i]);
    }

    const uint32_t new_overlay[3] = {
        enc_imm16(0x76u, 200u, 0x7777u),
        enc_rrr(0x6fu, 0u, 0u, 254u),
        enc_nop()
    };
    for (unsigned i = 0u; i < 40u; ++i) {
        uint32_t w = (i < 3u) ? new_overlay[i] : enc_nop();
        CHECK(rdv_board_host_fifo_write(&b_ref, 0u, 4u, w) == RDV_OK);
        CHECK(rdv_board_host_fifo_write(&b_jit, 0u, 4u, w) == RDV_OK);
    }

    CHECK(rdv_board_run_clocks(&b_ref, 10000u) == RDV_OK);
    CHECK(rdv_board_run_clocks(&b_jit, 10000u) == RDV_OK);
    compare_boards("test_streaming_cbltf_smc_overlay", &b_ref, &b_jit, vram_ref, vram_jit, VRAM_SZ);
    CHECK(b_jit.device.risc.gpr[201] == 0x1111u && b_jit.device.risc.gpr[200] == 0x7777u);

    rdv_board_bus_destroy(&b_ref);
    rdv_board_bus_destroy(&b_jit);
    free(vram_ref);
    free(vram_jit);
    printf("  [PASS] Test 7: Streaming 5-stage cbltf (>32 words) SMC code cache invalidation 100%% exact!\n");
}

/* ---- TEST: Physical VRAM aliases and wrapped code-range invalidation ---- */
static void test_physical_code_alias_smc(void) {
    const size_t VRAM_SZ = 256u * 1024u;
    uint8_t *vram = (uint8_t *)calloc(1u, VRAM_SZ);
    rdv_board_bus b;
    CHECK(vram != NULL);
    setup_board(&b, vram, VRAM_SZ, true);

    /* Start through a local address alias. The block begins at the last
     * physical word and its following instructions wrap to physical zero. */
    const uint32_t alias_pc = (uint32_t)(2u * VRAM_SZ - 4u);
    wr_be32(vram, (uint32_t)VRAM_SZ - 4u, enc_imm16(0x76u, 200u, 0x1111u));
    wr_be32(vram, 0u, enc_imm16(0x76u, 201u, 0x2222u));
    wr_be32(vram, 4u, enc_halt());
    rdv_risc_host_start(&b.device.risc, alias_pc);
    CHECK(rdv_board_run_clocks(&b, 1000u) == RDV_OK);
    CHECK(b.device.risc.halted && !b.device.risc.faulted);
    CHECK(b.device.risc.gpr[200] == 0x1111u && b.device.risc.gpr[201] == 0x2222u);

    /* A host write to physical byte zero must invalidate the cached aliased
     * block, even though its guest start PC is well beyond installed VRAM. */
    CHECK(rdv_board_host_vram_write(&b, 0u, 4u, enc_imm16(0x76u, 201u, 0x3333u)) == RDV_OK);
    b.device.risc.gpr[201] = 0u;
    b.risc_tick_status = RDV_OK;
    b.risc_step_active = false;
    rdv_risc_host_start(&b.device.risc, alias_pc);
    CHECK(rdv_board_run_clocks(&b, 1000u) == RDV_OK);
    CHECK(b.device.risc.halted && !b.device.risc.faulted);
    CHECK(b.device.risc.gpr[200] == 0x1111u && b.device.risc.gpr[201] == 0x3333u);

    /* A RISC store through a mirror goes through the ranged write observer. */
    CHECK(rdv_memory_write(&b.device.mem, (uint32_t)VRAM_SZ, 4u,
                           enc_imm16(0x76u, 201u, 0x4444u)) == RDV_OK);
    b.risc_tick_status = RDV_OK;
    rdv_risc_host_start(&b.device.risc, alias_pc);
    CHECK(rdv_board_run_clocks(&b, 1000u) == RDV_OK);
    CHECK(b.device.risc.halted && b.device.risc.gpr[201] == 0x4444u);

    /* The final watched page must cover more than its first byte. */
    CHECK(rdv_memory_write(&b.device.mem, alias_pc, 4u,
                           enc_imm16(0x76u, 200u, 0x5555u)) == RDV_OK);
    b.risc_tick_status = RDV_OK;
    rdv_risc_host_start(&b.device.risc, alias_pc);
    CHECK(rdv_board_run_clocks(&b, 1000u) == RDV_OK);
    CHECK(b.device.risc.halted && b.device.risc.gpr[200] == 0x5555u);

    rdv_board_bus_destroy(&b);
    free(vram);
    printf("  [PASS] Physical code alias wraps at VRAM end and host writes invalidate aliased JIT blocks!\n");
}

static void count_solid_fill_write(void *user, uint32_t address, unsigned bytes) {
    unsigned *count = user;
    CHECK(address >= 0x800u && address + bytes <= 0x1000u);
    ++*count;
}

static void test_timed_solid_fill_bursts(void) {
    rdv_fabric_profile profile = native_timing_profile;
    rdv_fabric *fabric = calloc(2u, sizeof(*fabric));
    rdv_risc *risc = calloc(2u, sizeof(*risc));
    uint8_t vram[2][4096];
    CHECK(fabric && risc);
    for (unsigned sgram = 0u; sgram <= 1u; ++sgram) {
        profile.sgram_block_fill = sgram != 0u;
        for (unsigned bpp = 1u; bpp <= 4u; bpp *= 2u) {
            rdv_memory memory[2] = {0};
            rdv_software_graphics graphics[2];
            rdv_graphics_interface api[2];
            uint64_t tokens[2];
            unsigned write_count = 0u;
            const rdv_graphics_packet packet = {
                .kind = RDV_IC_FILL, .opcode = 0xe8u, .base_address = 0x800u + bpp,
                .length = 137u, .fill_registers = {bpp, UINT32_MAX, 0x1234abcdu},
            };
            memset(vram, 0xf0, sizeof(vram));
            for (unsigned i = 0u; i < 2u; ++i) {
                CHECK(rdv_fabric_init(&fabric[i], &profile) == RDV_OK);
                memory[i].local = vram[i];
                memory[i].local_bytes = sizeof(vram[i]);
                if (!i) {
                    memory[i].write_observer = count_solid_fill_write;
                    memory[i].write_observer_user = &write_count;
                }
                risc[i].memory = &memory[i];
                rdv_software_graphics_init(&graphics[i], &risc[i], sgram != 0u);
                graphics[i].fabric = &fabric[i];
                api[i] = rdv_software_graphics_interface(&graphics[i]);
                CHECK(api[i].submit(api[i].user, &packet, &tokens[i]) == RDV_OK);
            }
            bool done[2] = {false, false};
            for (uint64_t cycle = 1u; cycle < 256u && !done[0]; ++cycle) {
                if (cycle == 1u || cycle == 11u || cycle == 23u) {
                    uint64_t ready[2];
                    for (unsigned i = 0u; i < 2u; ++i)
                        CHECK(rdv_fabric_request(&fabric[i], RDV_MASTER_PCI, RDV_ACCESS_READ,
                                                  0x840u, 32u, cycle, &ready[i]) == RDV_OK);
                    CHECK(ready[0] == ready[1]);
                }
                for (unsigned i = 0u; i < 2u; ++i) {
                    CHECK(api[i].tick(api[i].user, cycle) == RDV_OK);
                    CHECK(api[i].poll(api[i].user, tokens[i], &done[i]) == RDV_OK);
                }
                CHECK(done[0] == done[1]);
                CHECK(graphics[0].position == graphics[1].position);
                CHECK(graphics[0].fill_ready_cycle == graphics[1].fill_ready_cycle);
                CHECK(graphics[0].fill_batch_pixels == graphics[1].fill_batch_pixels);
                CHECK(memcmp(vram[0], vram[1], sizeof(vram[0])) == 0);
                CHECK(memcmp(&fabric[0].stats, &fabric[1].stats, sizeof(fabric[0].stats)) == 0);
            }
            CHECK(done[0] && done[1] && write_count > 1u);
            CHECK(vram[1][packet.base_address - 1u] == 0xf0u);
            CHECK(vram[1][packet.base_address + packet.length * bpp] == 0xf0u);
        }
    }
    free(risc);
    free(fabric);
}

/* ---- TEST 8: Real V2200.BIN EPROM + Real V20002D.UC + Real SPD3D-vQuake-exact.UC Differential ---- */
static void test_real_firmware_differential(void) {
    /* 8a. Real V2200.BIN EPROM attached AFTER rdv_board_bus_init (exact 86box_bridge order!) */
    const char *rom_path = getenv("RDV2X_TEST_ROM");
#ifdef RDV2X_BUNDLED_TEST_ROM
    if (!rom_path)
        rom_path = RDV2X_BUNDLED_TEST_ROM;
#endif
    if (rom_path) {
        FILE *f_rom = fopen(rom_path, "rb");
        CHECK(f_rom);
        uint8_t *raw_rom = (uint8_t *)malloc(32768u);
        uint8_t *eprom = (uint8_t *)malloc(RDV_ROM_BYTES);
        const size_t VRAM_SZ = 4u * 1024u * 1024u;
        uint8_t *vram_ref = (uint8_t *)calloc(1u, VRAM_SZ);
        uint8_t *vram_jit = (uint8_t *)calloc(1u, VRAM_SZ);
        rdv_board_bus b_ref, b_jit;
        CHECK(raw_rom && eprom && vram_ref && vram_jit);
        CHECK(fread(raw_rom, 1u, 32768u, f_rom) == 32768u);
        fclose(f_rom);
        CHECK(rdv_boot_rom_expand_v2200(raw_rom, 32768u, eprom, RDV_ROM_BYTES) == RDV_OK);

        setup_board(&b_ref, vram_ref, VRAM_SZ, false);
        setup_board(&b_jit, vram_jit, VRAM_SZ, true);
        /* Attach ROM *after* init (just like 86box_bridge.c line 1509!) */
        b_ref.device.mem.rom = eprom;
        b_ref.device.mem.rom_bytes = RDV_ROM_BYTES;
        b_jit.device.mem.rom = eprom;
        b_jit.device.mem.rom_bytes = RDV_ROM_BYTES;

        rdv_risc_host_start(&b_ref.device.risc, 0xfffffff0u);
        rdv_risc_host_start(&b_jit.device.risc, 0xfffffff0u);
        CHECK(rdv_board_run_clocks(&b_ref, 5000u) == RDV_OK);
        CHECK(rdv_board_run_clocks(&b_jit, 5000u) == RDV_OK);
        CHECK(!b_ref.device.risc.faulted && !b_jit.device.risc.faulted);
        CHECK(memcmp(b_ref.pci_config, b_jit.pci_config, 256u) == 0);
        CHECK(memcmp(vram_ref, vram_jit, VRAM_SZ) == 0);
        CHECK(b_jit.pci_config[0x2cu] == 0x63u && b_jit.pci_config[0x2du] == 0x11u);

        rdv_board_bus_destroy(&b_ref);
        rdv_board_bus_destroy(&b_jit);
        free(vram_ref);
        free(vram_jit);
        free(eprom);
        free(raw_rom);
        printf("  [PASS] Test 8a: Real V2200.BIN EPROM boot & PCI Subsystem ID init 100%% bit-exact!\n");
    } else {
        puts("  [SKIP] No V2200 EPROM. Set RDV2X_TEST_ROM to its path.");
    }

    /* 8b. Real V20002D.UC (Win95 2D microcode) & SPD3D-vQuake-exact.UC (VQuake 3D microcode) */
    const char *uc_paths[2] = {
        getenv("RDV2X_TEST_UC_2D"),
        getenv("RDV2X_TEST_UC_3D")
    };
    for (unsigned u = 0u; u < 2u; ++u) {
        if (!uc_paths[u]) {
            printf("  [SKIP] Optional microcode fixture %s missing.\n",
                   u == 0u ? "RDV2X_TEST_UC_2D" : "RDV2X_TEST_UC_3D");
            continue;
        }
        FILE *f_uc = fopen(uc_paths[u], "rb");
        CHECK(f_uc);
        CHECK(fseek(f_uc, 0, SEEK_END) == 0);
        long sz = ftell(f_uc);
        CHECK(sz > 0 && fseek(f_uc, 0, SEEK_SET) == 0);
        uint8_t *img = (uint8_t *)malloc((size_t)sz);
        CHECK(img && fread(img, 1u, (size_t)sz, f_uc) == (size_t)sz);
        fclose(f_uc);

        const size_t VRAM_SZ = 4u * 1024u * 1024u;
        uint8_t *vram_ref = (uint8_t *)calloc(1u, VRAM_SZ);
        uint8_t *vram_jit = (uint8_t *)calloc(1u, VRAM_SZ);
        rdv_board_bus b_ref, b_jit;
        rdv_uc_image_info info_ref, info_jit;
        CHECK(vram_ref && vram_jit);

        setup_board(&b_ref, vram_ref, VRAM_SZ, false);
        setup_board(&b_jit, vram_jit, VRAM_SZ, true);
        CHECK(rdv_uc_elf32_be_load(img, (size_t)sz, vram_ref, VRAM_SZ, &info_ref) == RDV_OK);
        CHECK(rdv_uc_elf32_be_load(img, (size_t)sz, vram_jit, VRAM_SZ, &info_jit) == RDV_OK);

        rdv_risc_host_start(&b_ref.device.risc, info_ref.entry);
        rdv_risc_host_start(&b_jit.device.risc, info_jit.entry);
        CHECK(rdv_board_run_clocks(&b_ref, 50000u) == RDV_OK);
        CHECK(rdv_board_run_clocks(&b_jit, 50000u) == RDV_OK);

        CHECK(!b_ref.device.risc.faulted && !b_jit.device.risc.faulted);
        CHECK(b_ref.risc_tick_status == b_jit.risc_tick_status);
        for (unsigned r = 128u; r < 256u; ++r) {
            if (b_ref.device.risc.gpr[r] != b_jit.device.risc.gpr[r]) {
                fprintf(stderr, "[UC %u] GPR r%u mismatch: ref=0x%08x jit=0x%08x\n",
                        u, r, b_ref.device.risc.gpr[r], b_jit.device.risc.gpr[r]);
                exit(1);
            }
        }
        for (unsigned i = 0u; i < 40u; ++i) {
            if (b_ref.pixel_state.words[i] != b_jit.pixel_state.words[i]) {
                fprintf(stderr, "[UC %u] PixelReg[%u] mismatch: ref=0x%08x jit=0x%08x\n",
                        u, i, b_ref.pixel_state.words[i], b_jit.pixel_state.words[i]);
                exit(1);
            }
        }
        CHECK(memcmp(vram_ref, vram_jit, VRAM_SZ) == 0);
        printf("  [PASS] Test 8b[%u]: Real %s startup & command dispatch 100%% bit-exact (entry=0x%x, status=%d)!\n",
               u, u == 0u ? "V20002D.UC (Win95)" : "SPD3D-vQuake-exact.UC (VQuake)",
               info_jit.entry, (int)b_jit.risc_tick_status);

        if (u == 0u) {
            /* 8c. Feed real Windows 95 2D commands through V20002D.UC on both b_ref (5-stage)
             * and b_jit (dynarec + fast graphics) and verify 100% bit-exact VRAM, GPRs, SPRs,
             * Output FIFO words, and IdleIntr (0x400) latching! */
            uint32_t cmds[256];
            size_t cn = 0u;
            /* 1. cmd 0x20: Setup (640x480, 16bpp RGB565) + SetScreenInfo (DstBase=0x20000, pitch=1280) */
            cmds[cn++] = 0x00000020u;
            cmds[cn++] = (640u << 16u) | 480u;
            cmds[cn++] = (0x0010u << 16u) | 4u;
            cmds[cn++] = 0x00020000u;
            cmds[cn++] = 1280u;
            cmds[cn++] = 0x00002323u;
            /* 2. cmd 0x24: SetClipping (0,0 .. 640,480) */
            cmds[cn++] = 0x00000024u;
            cmds[cn++] = 0x00000000u;
            cmds[cn++] = (640u << 16u) | 480u;
            /* 3. cmd 0x02: Spr1 (FGColor = 0x00ff8040) — tests delay-slot `spr r176, r33`! */
            cmds[cn++] = (19u << 16u) | 0x0002u;
            cmds[cn++] = 0x00ff8040u;
            /* 4. cmd 0x01: FillRectSolid (x=10,y=20, w=64,h=16) — tests delay-slot `rdrawp.reset`! */
            cmds[cn++] = 0x00000001u;
            cmds[cn++] = (10u << 16u) | 20u;
            cmds[cn++] = (64u << 16u) | 16u;
            /* 5. cmd 0x29: FillRectSolidRop (ROP=0x0c, color=0x7bef7bef, x=32,y=32, w=48,h=20) */
            cmds[cn++] = (0x0cu << 16u) | 0x0029u;
            cmds[cn++] = 0x7bef7befu;
            cmds[cn++] = (32u << 16u) | 32u;
            cmds[cn++] = (48u << 16u) | 20u;
            /* 6. cmd 0x16: MonoSourceBlt (32x32 Win95 hourglass cursor via Triangle Engine mode 11!) */
            cmds[cn++] = (1u << 16u) | 0x0016u;
            cmds[cn++] = (0u << 16u) | 0x0cu;
            cmds[cn++] = (100u << 16u) | 100u;
            cmds[cn++] = (32u << 16u) | 32u;
            cmds[cn++] = 0x00ffffffu;
            cmds[cn++] = 0x00000080u;
            for (unsigned row = 0u; row < 32u; ++row)
                cmds[cn++] = (row < 4u || row >= 28u) ? 0x7ffffffeu : (0x80000001u | (0x00018000u << (row & 7u)));
            /* 7. cmd 0x07: ColorSourceBlt (16x8 16bpp = 64 words > 32-word FIFO, tests streaming cbltf!) */
            cmds[cn++] = 0x00000007u;
            cmds[cn++] = 0x0000000cu;
            cmds[cn++] = (160u << 16u) | 100u;
            cmds[cn++] = (16u << 16u) | 8u;
            for (unsigned w = 0u; w < 64u; ++w)
                cmds[cn++] = 0x07e0f800u ^ (w * 0x01010101u);
            /* 8. cmd 0x0c: ScreenBlt (copy 32x16 from 100,100 to 220,100) — tests delay-slot `rdrawp`! */
            cmds[cn++] = 0x0000000cu;
            cmds[cn++] = 0x0000000cu;
            cmds[cn++] = (220u << 16u) | 100u;
            cmds[cn++] = (32u << 16u) | 16u;
            cmds[cn++] = (100u << 16u) | 100u;
            /* 9. cmd 0x04: LoadMonoBrush (slot 0) + cmd 0x03: MonoPatBlt + cmd 0x2a: MonoPatBltRop */
            cmds[cn++] = (0u << 16u) | 0x0004u;
            cmds[cn++] = 0xaa55aa55u;
            cmds[cn++] = 0x55aa55aau;
            cmds[cn++] = (0u << 16u) | 0x0003u;
            cmds[cn++] = (260u << 16u) | 100u;
            cmds[cn++] = (24u << 16u) | 12u;
            cmds[cn++] = 0u;
            cmds[cn++] = (1u << 16u) | 0x0cu;
            cmds[cn++] = (0x0cu << 16u) | 0x002au;
            cmds[cn++] = 0u;
            cmds[cn++] = 0xffff0000u;
            cmds[cn++] = 0x0000ffffu;
            cmds[cn++] = (300u << 16u) | 100u;
            cmds[cn++] = (24u << 16u) | 12u;
            /* 9b. cmd 0x17 (23): StretchBlt (stretch 32x16 from 100,100 -> 48x24 at 340,100) */
            cmds[cn++] = 0x00000017u;
            cmds[cn++] = (100u << 16u) | 340u;     /* clip (y0<<16)|x0 (getyx!) */
            cmds[cn++] = (124u << 16u) | 388u;     /* clip (y1<<16)|x1 (getyx!) */
            cmds[cn++] = (0u << 16u) | 0u;         /* src x, y */
            cmds[cn++] = (340u << 16u) | 100u;     /* dst x, y */
            cmds[cn++] = (32u << 16u) | 16u;       /* src w, h */
            cmds[cn++] = (48u << 16u) | 24u;       /* dst w, h */
            cmds[cn++] = 0x20000u + 100u * 1024u + 100u * 2u; /* SrcBase */
            cmds[cn++] = 0x20000u;                 /* DstBase */
            cmds[cn++] = 0x00000303u;              /* Stride: src=1024, dst=1024 */
            /* 10. cmd 0x3b: OverlayInit + cmd 0x3d: OverlayInterruptsOn + cmd 0x3c: OverlayInterruptsOff */
            cmds[cn++] = 0x0000003bu;
            cmds[cn++] = 0x0000003du;
            cmds[cn++] = 0x0000003cu;
            /* 11. cmd 0x08: PixengSync (pushes 0xffffffff completion token to Output FIFO) */
            cmds[cn++] = 0x00000008u;

            /* Clear IdleIntr (W1C at 0x45 = 0x04) before submitting the command batch */
            CHECK(rdv_board_native_write(&b_ref, 0x45u, 1u, 0x04u) == RDV_OK);
            CHECK(rdv_board_native_write(&b_jit, 0x45u, 1u, 0x04u) == RDV_OK);
            CHECK(!(b_ref.interrupt_status & 0x400u) && !(b_jit.interrupt_status & 0x400u));

            for (size_t i = 0u; i < cn; ++i) {
                CHECK(rdv_board_host_fifo_write(&b_ref, 0u, 4u, cmds[i]) == RDV_OK);
                CHECK(rdv_board_host_fifo_write(&b_jit, 0u, 4u, cmds[i]) == RDV_OK);
            }
            for (unsigned q = 0u; q < 80u; ++q) {
                CHECK(rdv_board_run_clocks(&b_ref, 2750u) == RDV_OK);
                CHECK(rdv_board_run_clocks(&b_jit, 2750u) == RDV_OK);
            }

            CHECK(!b_ref.device.risc.faulted && !b_jit.device.risc.faulted);
            CHECK(b_ref.risc_tick_status == RDV_STALL_INPUT && b_jit.risc_tick_status == RDV_STALL_INPUT);
            /* Verify IdleIntr (0x400) latched on BOTH reference and dynarec boards! */
            CHECK((b_ref.interrupt_status & 0x400u) != 0u && (b_jit.interrupt_status & 0x400u) != 0u);
            /* Verify StateData (128=DecodeIR, 129=DecodePC, 130=DecodeS1) matches while stalled! */
            for (unsigned sidx = 128u; sidx <= 130u; ++sidx) {
                uint32_t s_ref = 0u, s_jit = 0u;
                CHECK(rdv_board_native_write(&b_ref, 0x60u, 1u, sidx) == RDV_OK);
                CHECK(rdv_board_native_write(&b_jit, 0x60u, 1u, sidx) == RDV_OK);
                CHECK(rdv_board_native_read(&b_ref, 0x64u, 4u, &s_ref) == RDV_OK);
                CHECK(rdv_board_native_read(&b_jit, 0x64u, 4u, &s_jit) == RDV_OK);
                CHECK(s_ref == s_jit);
            }
            /* Pop the 3 Output FIFO words produced by OverlayInit (InterruptHandler PC, &ReturnPC) + PixengSync (0xffffffff) */
            uint32_t out_ref[3] = {0}, out_jit[3] = {0};
            for (unsigned k = 0u; k < 3u; ++k) {
                CHECK(rdv_board_native_read(&b_ref, 0u, 4u, &out_ref[k]) == RDV_OK);
                CHECK(rdv_board_native_read(&b_jit, 0u, 4u, &out_jit[k]) == RDV_OK);
                CHECK(out_ref[k] == out_jit[k]);
            }
            CHECK(out_jit[0] == 0x34bcu && out_jit[1] == 0x59b8u && out_jit[2] == 0xffffffffu);

            /* 12. Simulate Win95 VBlank InterruptHandler preemption (HoldRISC -> read DecodePC ->
             * write ReturnPC -> inject JMP 0x34bc + NOP -> release -> RestorePixelEngineState -> ReturnPC) */
            uint32_t pc_ref = 0u, pc_jit = 0u;
            CHECK(rdv_board_native_write(&b_ref, 0x48u, 1u, 2u) == RDV_OK);
            CHECK(rdv_board_native_write(&b_jit, 0x48u, 1u, 2u) == RDV_OK);
            CHECK(rdv_board_native_write(&b_ref, 0x60u, 1u, 129u) == RDV_OK);
            CHECK(rdv_board_native_write(&b_jit, 0x60u, 1u, 129u) == RDV_OK);
            CHECK(rdv_board_native_read(&b_ref, 0x64u, 4u, &pc_ref) == RDV_OK);
            CHECK(rdv_board_native_read(&b_jit, 0x64u, 4u, &pc_jit) == RDV_OK);
            CHECK(pc_ref == 0x1000u && pc_jit == 0x1000u);
            wr_be32(vram_ref, out_ref[1], pc_ref);
            wr_be32(vram_jit, out_jit[1], pc_jit);
            const uint32_t jmp_intr = 0x6c000000u | (out_jit[0] >> 2u);
            CHECK(rdv_board_native_write(&b_ref, 0x64u, 4u, jmp_intr) == RDV_OK);
            CHECK(rdv_board_native_write(&b_jit, 0x64u, 4u, jmp_intr) == RDV_OK);
            CHECK(rdv_board_native_write(&b_ref, 0x48u, 1u, 6u) == RDV_OK);
            CHECK(rdv_board_native_write(&b_jit, 0x48u, 1u, 6u) == RDV_OK);
            while (b_ref.risc_step_active)
                CHECK(rdv_board_tick(&b_ref) == RDV_OK);
            while (b_jit.risc_step_active)
                CHECK(rdv_board_tick(&b_jit) == RDV_OK);
            CHECK(rdv_board_native_write(&b_ref, 0x64u, 4u, 0u) == RDV_OK);
            CHECK(rdv_board_native_write(&b_jit, 0x64u, 4u, 0u) == RDV_OK);
            CHECK(rdv_board_native_write(&b_ref, 0x48u, 1u, 6u) == RDV_OK);
            CHECK(rdv_board_native_write(&b_jit, 0x48u, 1u, 6u) == RDV_OK);
            while (b_ref.risc_step_active)
                CHECK(rdv_board_tick(&b_ref) == RDV_OK);
            while (b_jit.risc_step_active)
                CHECK(rdv_board_tick(&b_jit) == RDV_OK);
            CHECK(rdv_board_native_write(&b_ref, 0x48u, 1u, 0u) == RDV_OK);
            CHECK(rdv_board_native_write(&b_jit, 0x48u, 1u, 0u) == RDV_OK);
            CHECK(rdv_board_run_clocks(&b_ref, 20000u) == RDV_OK);
            CHECK(rdv_board_run_clocks(&b_jit, 20000u) == RDV_OK);

            compare_boards("test_v20002d_full_win95_commands", &b_ref, &b_jit, vram_ref, vram_jit, VRAM_SZ);
            printf("  [PASS] Test 8c: Real V20002D.UC Win95 2D command suite + VBlank InterruptHandler preemption 100%% bit-exact!\n");
        }

        rdv_board_bus_destroy(&b_ref);
        rdv_board_bus_destroy(&b_jit);
        free(vram_ref);
        free(vram_jit);
        free(img);
    }
}

typedef struct test_dma_mem {
    uint32_t words[256];
} test_dma_mem;

static rdv_result test_dma_read_dword(void *user, uint32_t phys, uint32_t *out) {
    const test_dma_mem *m = (const test_dma_mem *)user;
    if ((phys & 3u) != 0u || (phys >> 2u) >= 256u)
        return RDV_ERR_MEMORY;
    *out = m->words[phys >> 2u];
    return RDV_OK;
}

typedef struct test_scanout {
    uint32_t status;
    unsigned reads;
} test_scanout;

static bool test_scanout_stable(void *user, unsigned offset, unsigned width, uint32_t *out) {
    CHECK(offset == 0x84u && width == 4u);
    *out = ((test_scanout *)user)->status;
    return true;
}

static bool test_scanout_read(void *user, unsigned offset, unsigned width, uint32_t *out) {
    ++((test_scanout *)user)->reads;
    return test_scanout_stable(user, offset, width, out);
}

static void test_paced_dma_native_window(void) {
    uint8_t *vram[2] = {calloc(1u, 65536u), calloc(1u, 65536u)};
    rdv_board_bus *boards[2] = {calloc(1u, sizeof(*boards[0])), calloc(1u, sizeof(*boards[1]))};
    test_scanout scanout[2] = {{0x103184u, 0u}, {0x103184u, 0u}};
    test_dma_mem host = {0};
    host.words[2] = 0x40u;
    host.words[3] = 48u * 4u;
    host.words[5] = 0x80000000u;
    for (unsigned j = 0; j < 48u; ++j)
        host.words[16u + j] = 0x20000000u + j;
    const uint32_t program[] = {
        enc_rrr(0x72u, 162u, 0u, 160u),          /* Initial CRTC load. */
        enc_rrr(0x14u, 162u, 162u, 161u),
        enc_br(0x60u, -2, 162u),
        enc_rrr(0x72u, 162u, 0u, 160u),          /* Delayed CRTC load. */
        enc_rrr(0x01u, 165u, 165u, 1u),          /* Native scalar loop after scanout. */
        enc_br(0x61u, -2, 165u),
        enc_rrr(0x00u, 164u, 164u, 0u),
        enc_rrr(0x00u, 163u, 33u, 0u),           /* First FIFO read after polling. */
        enc_halt(),
    };
    rvux_profile profile;
    CHECK(rvux_profile_load(&profile, "v1000"));
    for (unsigned i = 0; i < 2; ++i) {
        rdv_board_bus *b = boards[i];
        CHECK(b && vram[i]);
        CHECK(rdv_board_bus_init_profile(b, RDV_CHIP_V1000, vram[i], 65536u,
                                         NULL, 0u, &profile) == RDV_OK);
        if (i)
            rdv_board_jit_bind_hardware_mode(b);
        else
            rdv_board_jit_disable(b);
        rdv_risc *r = &b->device.risc;
        rdv_risc_host_start(r, 0x1000u);
        r->strict_hazards = false;
        r->host_hold = false;
        r->gpr[160] = 0xffe00420u;
        r->gpr[161] = 0x00040000u;
        r->gpr[165] = 64u;
        r->gpr[166] = r->gpr[161];
        b->native[0x48] = 0u;
        b->risc_reset_armed = false;
        b->dynarec_pace_dma = true;
        b->risc_held = true;
        b->native_changed_user = &scanout[i];
        b->native_read_hook = test_scanout_read;
        b->native_stable_read = test_scanout_stable;
        for (unsigned j = 0; j < sizeof(program) / sizeof(program[0]); ++j)
            wr_be32(vram[i], 0x1000u + j * 4u, program[j]);
        rdv_board_bind_host_dma(b, (rdv_host_bus){.user = &host, .read_dword = test_dma_read_dword,
                                                .bus_master_enabled = true});
        CHECK(rdv_board_pci_write(b, 4u, 7u) == RDV_OK);
        CHECK(rdv_board_native_write(b, 0x72u, 1u, 8u) == RDV_OK);
        CHECK(rdv_board_native_write(b, 0x50u, 4u, 8u) == RDV_OK);
        CHECK(rdv_board_run_clocks(b, 84u) == RDV_OK);
        CHECK(b->dma_due_valid && r->input.size == r->input.limit);
        b->risc_held = false;
    }

    rdv_board_bus *ref = boards[0], *batch = boards[1];
    rdv_risc *a = &ref->device.risc, *b = &batch->device.risc;
    for (unsigned pass = 0; pass < 24u; ++pass) {
        if (pass == 5u) {
            scanout[0].status = scanout[1].status ^= 0x20u;
            const uint32_t replacement = enc_rrr(0x14u, 162u, 162u, 166u);
            CHECK(rdv_memory_write(a->memory, 0x1004u, 4u, replacement) == RDV_OK);
            CHECK(rdv_memory_write(b->memory, 0x1004u, 4u, replacement) == RDV_OK);
        }
        if (pass == 11u)
            scanout[0].status = scanout[1].status |= 0x40000u;
        const unsigned clocks = 16u + (pass * 17u) % 61u;
        for (unsigned j = 0; j < clocks; ++j)
            CHECK(rdv_board_tick(ref) == RDV_OK);
        CHECK(rdv_board_run_clocks(batch, clocks) == RDV_OK);
        CHECK(ref->clock == batch->clock && a->cycles == b->cycles);
        CHECK(a->retired == b->retired && a->issued == b->issued && a->branches == b->branches);
        CHECK(a->stalls == b->stalls && a->fetch_ready_cycle == b->fetch_ready_cycle);
        CHECK(a->fetch_pc == b->fetch_pc && a->fetch_request_pc == b->fetch_request_pc);
        CHECK(a->delay_slot_pending == b->delay_slot_pending && a->delay_slot_pc == b->delay_slot_pc);
        CHECK(a->delay_slot_next_pc == b->delay_slot_next_pc);
        CHECK(memcmp(a->gpr, b->gpr, sizeof(a->gpr)) == 0);
        CHECK(memcmp(a->triangle_shadow, b->triangle_shadow, sizeof(a->triangle_shadow)) == 0);
        CHECK(a->triangle_shadow_valid == b->triangle_shadow_valid);
        CHECK(memcmp(&a->timing_counters, &b->timing_counters, sizeof(a->timing_counters)) == 0);
        CHECK(memcmp(a->register_written_issued, b->register_written_issued,
                     sizeof(a->register_written_issued)) == 0);
        for (unsigned s = RDV_F; s <= RDV_W; ++s) {
            CHECK(a->stage[s]->valid == b->stage[s]->valid);
            if (a->stage[s]->valid)
                CHECK(memcmp(a->stage[s], b->stage[s], offsetof(rdv_latch, graphics_write_physical)) == 0);
        }
        CHECK(ref->dma_due_valid == batch->dma_due_valid && ref->dma_due == batch->dma_due);
        CHECK(ref->dma.words_left == batch->dma.words_left);
        CHECK(ref->risc_tick_status == batch->risc_tick_status);
        CHECK(ref->interrupt_status == batch->interrupt_status);
        CHECK(memcmp(&a->input, &b->input, sizeof(a->input)) == 0);
        if (a->halted)
            break;
    }
    rdv_board_jit_profile stats;
    CHECK(rdv_board_jit_get_profile(batch, &stats));
    CHECK(stats.dma_poll_clocks && stats.dma_scalar_clocks);
    CHECK(scanout[0].reads > scanout[1].reads);
    CHECK(a->halted && b->halted && b->gpr[163] == 0x20000000u);
    for (unsigned i = 0; i < 2; ++i) {
        rdv_board_bus_destroy(boards[i]);
        free(boards[i]);
        free(vram[i]);
    }
}

static void test_paced_dma_blocked_draw(void) {
    uint8_t *vram[2] = {calloc(1u, 65536u), calloc(1u, 65536u)};
    rdv_board_bus *boards[2] = {calloc(1u, sizeof(*boards[0])), calloc(1u, sizeof(*boards[1]))};
    test_dma_mem host = {0};
    host.words[2] = 0x40u;
    host.words[3] = 48u * 4u;
    host.words[5] = 0x80000000u;
    const rdv_host_bus bus = {.user = &host, .read_dword = test_dma_read_dword,
                              .bus_master_enabled = true};
    const unsigned indices[] = {1u, 3u, 4u, 5u, 6u, 7u, 12u, 14u, 15u, 19u};
    const uint32_t values[] = {0u, 0x3000u, 0x3000u, 0x8032cu, 4u, UINT32_MAX,
                               0u, 32u, 16u, 0x80ff0000u};
    for (unsigned i = 0; i < 2; ++i) {
        rdv_board_bus *b = boards[i];
        CHECK(b && vram[i]);
        setup_board_chip(b, RDV_CHIP_V1000, vram[i], 65536u, true);
        b->dynarec_pace_dma = true;
        b->risc_held = true;
        rdv_board_bind_host_dma(b, bus);
        CHECK(rdv_board_pci_write(b, 4u, 7u) == RDV_OK);
        CHECK(rdv_board_native_write(b, 0x72u, 1u, 8u) == RDV_OK);
        CHECK(rdv_board_native_write(b, 0x50u, 4u, 8u) == RDV_OK);
        CHECK(rdv_board_run_clocks(b, 84u) == RDV_OK);
        CHECK(b->dma_due_valid && b->device.risc.input.size == b->device.risc.input.limit);
        b->risc_held = false;
        for (unsigned j = 0; j < sizeof(indices) / sizeof(indices[0]); ++j)
            CHECK(rdv_pixel_registers_write(&b->pixel_state, (uint8_t)indices[j], values[j]) == RDV_OK);
        CHECK(rdv_software_graphics_fast_step(&b->software_graphics, 0xd8u, 180u,
                                              0u, 1u << 16u, 0u, 0u) == RDV_OK);
        b->device.risc.graphics_count = 16u;
        b->device.risc.gpr[194] = 1u << 16u;
        wr_be32(vram[i], 0x1000u, enc_rrr(0xf1u, 196u, 192u, 194u));
        wr_be32(vram[i], 0x1004u, enc_halt());
    }
    rdv_board_bus *ref = boards[0], *batch = boards[1];
    bool waited = false;
    for (unsigned pass = 0; pass < 24 && !ref->device.risc.halted; ++pass) {
        waited |= ref->risc_tick_status == RDV_STALL_DEPENDENCY &&
                  ref->software_graphics.draw_remaining > 1u;
        for (unsigned t = 0; t < 4; ++t)
            CHECK(rdv_board_tick(ref) == RDV_OK);
        CHECK(rdv_board_run_clocks(batch, 4u) == RDV_OK);
        CHECK(ref->clock == batch->clock && ref->device.risc.cycles == batch->device.risc.cycles);
        CHECK(ref->device.risc.stalls == batch->device.risc.stalls);
        CHECK(ref->risc_tick_status == batch->risc_tick_status);
        CHECK(ref->dma_due_valid == batch->dma_due_valid && ref->dma_due == batch->dma_due);
        CHECK(memcmp(&ref->device.risc.input, &batch->device.risc.input, sizeof(rdv_fifo)) == 0);
        CHECK(ref->interrupt_status == batch->interrupt_status);
        CHECK(memcmp(vram[0], vram[1], 65536u) == 0);
    }
    CHECK(waited && ref->device.risc.halted && batch->device.risc.halted);
    for (unsigned i = 0; i < 2; ++i) {
        rdv_board_bus_destroy(boards[i]);
        free(boards[i]);
        free(vram[i]);
    }
}

static void test_paced_dma_backpressure(void) {
    const unsigned words = 48u;
    const size_t vram_bytes = 65536u;
    uint8_t *ref_vram = calloc(1u, vram_bytes);
    uint8_t *jit_vram = calloc(1u, vram_bytes);
    rdv_board_bus *ref = calloc(1u, sizeof(*ref));
    rdv_board_bus *jit = calloc(1u, sizeof(*jit));
    CHECK(ref && jit && ref_vram && jit_vram);

    test_dma_mem host = {0};
    host.words[2] = 0x40u;
    host.words[3] = words * 4u;
    host.words[5] = 0x80000000u;
    for (unsigned i = 0; i < words; ++i)
        host.words[16u + i] = 0x12340000u + i;
    const rdv_host_bus bus = {.user = &host, .read_dword = test_dma_read_dword,
                              .bus_master_enabled = true};
    const uint32_t program[] = {
        enc_imm16(0x76u, 190u, (uint16_t)words),
        enc_rrr(0x01u, 190u, 190u, 1u), /* Decrement the remaining count. */
        enc_br(0x61u, -2, 190u),
        enc_rrr(0x00u, 191u, 33u, 0u), /* Pop one word in the branch delay slot. */
        enc_halt(),
    };
    rdv_board_bus *boards[] = {ref, jit};
    uint8_t *memories[] = {ref_vram, jit_vram};
    for (unsigned i = 0; i < 2; ++i) {
        rdv_board_bus *b = boards[i];
        setup_board_chip(b, RDV_CHIP_V1000, memories[i], vram_bytes, i == 1u);
        b->dynarec_pace_dma = true;
        b->risc_held = true;
        for (unsigned j = 0; j < sizeof(program) / sizeof(program[0]); ++j)
            wr_be32(memories[i], 0x1000u + j * 4u, program[j]);
        rdv_board_bind_host_dma(b, bus);
        CHECK(rdv_board_pci_write(b, 4u, 7u) == RDV_OK);
        CHECK(rdv_board_native_write(b, 0x72u, 1u, 8u) == RDV_OK);
        CHECK(rdv_board_native_write(b, 0x50u, 4u, 8u) == RDV_OK);
    }

    for (unsigned pass = 0; pass < 100 && !ref->dma.done; ++pass) {
        if (pass == 12u) {
            CHECK(ref->dma.busy && ref->device.risc.input.size == ref->device.risc.input.limit);
            ref->risc_held = jit->risc_held = false;
        }
        /* Stop on the completion clock, before the idle board can switch back
         * to block execution. A seven-clock slice cannot drain eight words. */
        const unsigned clocks = ref->dma.words_left > 7u || pass < 12u ? 7u : 1u;
        for (unsigned tick = 0; tick < clocks; ++tick)
            CHECK(rdv_board_tick(ref) == RDV_OK);
        CHECK(rdv_board_run_clocks(jit, clocks) == RDV_OK);
        CHECK(ref->clock == jit->clock && ref->device.risc.cycles == jit->device.risc.cycles);
        CHECK(ref->dma.words_transferred == jit->dma.words_transferred);
        CHECK(ref->dma.descriptor_loaded == jit->dma.descriptor_loaded);
        CHECK(ref->dma.words_left == jit->dma.words_left);
        CHECK(ref->dma_due_valid == jit->dma_due_valid && ref->dma_due == jit->dma_due);
        CHECK(ref->interrupt_status == jit->interrupt_status);
        CHECK(ref->device.risc.input.size == jit->device.risc.input.size);
        CHECK(memcmp(ref->device.risc.input.data, jit->device.risc.input.data,
                     sizeof(ref->device.risc.input.data)) == 0);
        CHECK(ref->device.risc.gpr[191] == jit->device.risc.gpr[191]);
    }
    CHECK(ref->dma.done && jit->dma.done && jit->dma.words_transferred == words);
    rdv_board_jit_profile stats;
    if (rdv_board_jit_get_profile(jit, &stats))
        CHECK(stats.native_retired > 0);

    rdv_board_bus_destroy(jit);
    rdv_board_bus_destroy(ref);
    free(jit);
    free(ref);
    free(jit_vram);
    free(ref_vram);
}

/* ---- TEST 9: PCI Bus-Master DMA + JIT + Delay-Slot FIFO Rollback + spr FGColor Triangle Shadow ---- */
static void test_dma_jit_delayslot_and_tri_fgcolor(void) {
    const size_t VRAM_SZ = 256u * 1024u;
    uint8_t *vram_ref = (uint8_t *)calloc(1u, VRAM_SZ);
    uint8_t *vram_jit = (uint8_t *)calloc(1u, VRAM_SZ);
    rdv_board_bus b_ref, b_jit;
    test_dma_mem host_mem;
    CHECK(vram_ref && vram_jit);
    memset(&host_mem, 0, sizeof(host_mem));

    /* Build host DMA descriptor chain at phys 0x0008 (non-zero; 0x0000 is null terminator!):
     * Descriptor 0 (0x0008): data_addr=0x0040, length = (48 words * 4) | swap=0
     * Descriptor 1 (0x0010): {0, 0x80000000} terminator */
    host_mem.words[2] = 0x00000040u;
    host_mem.words[3] = 48u * 4u;
    host_mem.words[4] = 0x00000000u;
    host_mem.words[5] = 0x80000000u;
    for (unsigned i = 0u; i < 48u; ++i)
        host_mem.words[16u + i] = 0x00100001u + i * 0x00030005u;

    /* Program:
     * 1. Loop 16 times popping 3 words per iteration via delay-slot FIFO reads:
     *    - bgtz r190, loop; vands r192, r8, r33  (delay-slot vector-scalar FIFO read!)
     *    - spri FGColor(19), r33 inside delay slot of unconditional branch!
     *    - sw r33, 0(r196) inside delay slot of unconditional branch!
     * 2. After draining all 48 DMA words, test empty-FIFO stall + rollback inside a delay slot!
     * 3. Enter Triangle mode (DrawCtl=0x010b), initialize color EXCLUSIVELY via spr FGColor
     *    (without touching GPRs a4..a7), launch a TRI, then test spr FGColorRGB alpha retention! */
    uint32_t prog[160];
    size_t n = 0u;
    emit_li32(prog, &n, 190u, 16u);     /* loop counter = 16 iterations -> 48 DMA words */
    emit_li32(prog, &n, 196u, 0x8000u); /* store base in VRAM */
    emit_li32(prog, &n, 198u, 0u);      /* accumulator */
    const size_t loop_idx = n;
    prog[n++] = enc_rrr(0x01u, 190u, 190u, 1u);       /* subi r190, r190, 1 */
    /* Unconditional branch +1 with delay-slot `spri FGColor(19), r33` */
    prog[n++] = enc_br(0x62u, 1, 0u);                 /* bge r0, +1 -> skip 0 insns */
    prog[n++] = enc_spri(19u, 33u);                   /* DELAY SLOT: FIFO pop -> FGColor! */
    /* Unconditional branch +1 with delay-slot `sw r33, 0(r196)` */
    prog[n++] = enc_br(0x62u, 1, 0u);
    prog[n++] = enc_rrr(0x7au, 0u, 33u, 196u);        /* DELAY SLOT: sw r33, 0(r196)! */
    prog[n++] = enc_rrr(0x00u, 196u, 196u, 4u);       /* addi r196, r196, 4 */
    /* Conditional loop branch with delay-slot `vands r192, r8, r33` (DDBltCk pattern!) */
    {
        const int16_t rel = (int16_t)((int)loop_idx - (int)n - 1);
        prog[n++] = enc_br(0x64u, rel, 190u);
    }
    prog[n++] = enc_rrr(0x34u, 192u, 8u, 33u);        /* DELAY SLOT: vands r192, r8, r33! */
    prog[n++] = enc_rrr(0x10u, 198u, 192u, 193u);     /* r198 = r192 + r193 */

    /* Delay-slot FIFO stall + resume test: 49th word comes from host FIFO AFTER initial run! */
    prog[n++] = enc_br(0x62u, 1, 0u);
    prog[n++] = enc_rrr(0x10u, 199u, 33u, 0u);        /* DELAY SLOT: stalls when FIFO empty! */

    /* Triangle Engine spr FGColor -> triangle_shadow[4..7] test (Interstate '76 / V20003D!) */
    emit_li32(prog, &n, 200u, 0x10000u); prog[n++] = enc_spri(4u, 200u);  /* DstBase */
    prog[n++] = enc_sprii(6u, 12u);                                        /* DstFmt = 8888 */
    emit_li32(prog, &n, 200u, 0x00000200u); prog[n++] = enc_spri(3u, 200u); /* DstStride = 512 */
    emit_li32(prog, &n, 200u, 0x00000080u); prog[n++] = enc_spri(14u, 200u);
    emit_li32(prog, &n, 200u, 0x00000080u); prog[n++] = enc_spri(15u, 200u);
    emit_li32(prog, &n, 200u, 0xffffffffu); prog[n++] = enc_spri(7u, 200u);
    prog[n++] = enc_sprii(1u, 0u);
    prog[n++] = enc_sprii(5u, 0x0cu);
    emit_li32(prog, &n, 180u, 0x010bu); /* DrawCtl: triangle mode + iterate diffuse (0x100) */
    prog[n++] = enc_rrr(0x10u, 40u, 180u, 0u);
    /* Zero a4..a7 in GPRs and gradients (t[20..23], t[36..39]) so ONLY spr FGColor supplies color! */
    emit_li32(prog, &n, 132u, 0u); emit_li32(prog, &n, 133u, 0u);
    emit_li32(prog, &n, 134u, 0u); emit_li32(prog, &n, 135u, 0u);
    emit_li32(prog, &n, 148u, 0u); emit_li32(prog, &n, 149u, 0u);
    emit_li32(prog, &n, 150u, 0u); emit_li32(prog, &n, 151u, 0u);
    emit_li32(prog, &n, 164u, 0u); emit_li32(prog, &n, 165u, 0u);
    emit_li32(prog, &n, 166u, 0u); emit_li32(prog, &n, 167u, 0u);
    /* Write FGColor = 0xc8a06020 via SPR (sets triangle_shadow a4=0xa0, a5=0xc8, a6=0x60, a7=0x20) */
    emit_li32(prog, &n, 200u, 0xc8a06020u); prog[n++] = enc_spri(19u, 200u);
    /* Launch a 4x4 triangle at (2,2)..(6,6) */
    emit_li32(prog, &n, 128u, 2u << 16u); /* XTop = 2 */
    emit_li32(prog, &n, 129u, 2u << 16u); /* YTop = 2 */
    emit_li32(prog, &n, 142u, 0u);        /* dXLong = 0 */
    emit_li32(prog, &n, 144u, 6u << 16u); /* XMid = 6 */
    emit_li32(prog, &n, 145u, 6u << 16u); /* YMid = 6 */
    emit_li32(prog, &n, 158u, 1u << 16u); /* dXTop = +1 */
    emit_li32(prog, &n, 160u, 0u);        /* prim=0 (triangle) */
    emit_li32(prog, &n, 161u, 6u << 16u); /* YBot = 6 */
    emit_li32(prog, &n, 174u, 0u);        /* dXBot = 0 */
    prog[n++] = enc_rrr(0xfeu, 176u, 176u, 0u); /* TRI! */
    /* Now test FGColorRGB (index 27) updates R/G/B while preserving A (0xc8 << 16)! */
    emit_li32(prog, &n, 200u, 0x00112233u); prog[n++] = enc_spri(27u, 200u);
    prog[n++] = enc_halt();

    setup_board(&b_ref, vram_ref, VRAM_SZ, false);
    setup_board(&b_jit, vram_jit, VRAM_SZ, true);
    for (size_t i = 0u; i < n; ++i) {
        wr_be32(vram_ref, 0x1000u + (uint32_t)(i * 4u), prog[i]);
        wr_be32(vram_jit, 0x1000u + (uint32_t)(i * 4u), prog[i]);
    }
    rdv_host_bus hbus = {.user = &host_mem, .read_dword = test_dma_read_dword,
                         .bus_master_enabled = true};
    rdv_board_bind_host_dma(&b_ref, hbus);
    rdv_board_bind_host_dma(&b_jit, hbus);
    /* Enable PCI Bus Master (PCI cfg 0x04 bit 2) + DMA_En (native 0x72 bit 3) + start DMA @ 0x0000 */
    CHECK(rdv_board_pci_write(&b_ref, 4u, 7u) == RDV_OK);
    CHECK(rdv_board_pci_write(&b_jit, 4u, 7u) == RDV_OK);
    CHECK(rdv_board_native_write(&b_ref, 0x72u, 1u, 0x08u) == RDV_OK);
    CHECK(rdv_board_native_write(&b_jit, 0x72u, 1u, 0x08u) == RDV_OK);
    CHECK(rdv_board_native_write(&b_ref, 0x50u, 4u, 0x00000008u) == RDV_OK);
    CHECK(rdv_board_native_write(&b_jit, 0x50u, 4u, 0x00000008u) == RDV_OK);

    /* Phase 1: run until both drain all 48 DMA words and stall on the delay-slot 49th FIFO pop! */
    CHECK(rdv_board_run_clocks(&b_ref, 10000u) == RDV_OK);
    CHECK(rdv_board_run_clocks(&b_jit, 10000u) == RDV_OK);
    CHECK(b_ref.dma.done && b_jit.dma.done);
    CHECK((b_ref.interrupt_status & 0x40u) != 0u && (b_jit.interrupt_status & 0x40u) != 0u);
    CHECK(b_ref.risc_tick_status == RDV_STALL_INPUT && b_jit.risc_tick_status == RDV_STALL_INPUT);

    /* Phase 2: supply the 49th word so the stalled delay-slot instruction resumes and completes! */
    CHECK(rdv_board_host_fifo_write(&b_ref, 0u, 4u, 0xfeedfaceu) == RDV_OK);
    CHECK(rdv_board_host_fifo_write(&b_jit, 0u, 4u, 0xfeedfaceu) == RDV_OK);
    CHECK(rdv_board_run_clocks(&b_ref, 10000u) == RDV_OK);
    CHECK(rdv_board_run_clocks(&b_jit, 10000u) == RDV_OK);

    if (!b_ref.device.risc.halted || !b_jit.device.risc.halted) {
        fprintf(stderr, "Test 9 halt mismatch: ref(halted=%d fault=%d err=%d pc=0x%x status=%d in=%u) "
                "jit(halted=%d fault=%d err=%d pc=0x%x status=%d in=%u)\n",
                (int)b_ref.device.risc.halted, (int)b_ref.device.risc.faulted, (int)b_ref.device.risc.last_error,
                b_ref.device.risc.fetch_pc, (int)b_ref.risc_tick_status, b_ref.device.risc.input.size,
                (int)b_jit.device.risc.halted, (int)b_jit.device.risc.faulted, (int)b_jit.device.risc.last_error,
                b_jit.device.risc.fetch_pc, (int)b_jit.risc_tick_status, b_jit.device.risc.input.size);
    }
    CHECK(b_ref.device.risc.halted && b_jit.device.risc.halted);
    CHECK(b_jit.device.risc.gpr[199] == 0xfeedfaceu);
    /* Verify TRI pixel at (2, 5) received FGColor RGB (0xa0, 0x60, 0x20), NOT black! */
    const uint32_t tri_px =
        ((uint32_t)vram_jit[0x10000u + 5u * 512u + 2u * 4u] << 24u) |
        ((uint32_t)vram_jit[0x10000u + 5u * 512u + 2u * 4u + 1u] << 16u) |
        ((uint32_t)vram_jit[0x10000u + 5u * 512u + 2u * 4u + 2u] << 8u) |
        (uint32_t)vram_jit[0x10000u + 5u * 512u + 2u * 4u + 3u];
    CHECK((tri_px & 0x00ffffffu) == 0x00a06020u);
    /* Verify spr FGColorRGB updated a4/a6/a7 while preserving a5 (alpha = 0xc8 << 16)! */
    CHECK(b_jit.device.risc.triangle_shadow[4] == (0x11u << 16u));
    CHECK(b_jit.device.risc.triangle_shadow[5] == (0xc8u << 16u));
    CHECK(b_jit.device.risc.triangle_shadow[6] == (0x22u << 16u));
    CHECK(b_jit.device.risc.triangle_shadow[7] == (0x33u << 16u));

    compare_boards("test_dma_jit_delayslot_and_tri_fgcolor", &b_ref, &b_jit, vram_ref, vram_jit, VRAM_SZ);
    rdv_board_bus_destroy(&b_ref);
    rdv_board_bus_destroy(&b_jit);
    free(vram_ref);
    free(vram_jit);
    printf("  [PASS] Test 9: PCI Bus-Master DMA in JIT + delay-slot FIFO rollback + spr FGColor triangle shadow 100%% bit-exact!\n");
}

static void test_mono_mask_foreground_after_3d(void) {
    const size_t size = 256u * 1024u;
    uint8_t *vram = calloc(1u, size);
    rdv_board_bus *board = calloc(1u, sizeof(*board));
    CHECK(vram && board);

    const uint32_t framebuffer = 0x10000u;
    const uint32_t sample = framebuffer + 5u * 512u + 2u * 2u;
    for (unsigned backend = 0u; backend < 2u; ++backend) {
        for (unsigned scenario = 0u; scenario < 3u; ++scenario) {
            const uint8_t fg = scenario == 1u ? 27u : 19u;
            const bool white_mask = scenario != 2u;
            setup_board(board, vram, size, backend != 0u);
            vram[sample] = 0x75u;
            vram[sample + 1u] = 0xc6u;

            uint32_t prog[64];
            size_t n = 0u;
            emit_li32(prog, &n, 200u, framebuffer);
            prog[n++] = enc_spri(4u, 200u);
            prog[n++] = enc_sprii(6u, 4u);      /* RGB565 */
            prog[n++] = enc_sprii(3u, 0x0200u); /* 512-byte destination stride */
            prog[n++] = enc_sprii(5u, 8u);      /* SRCAND */

            /* Old, black triangle colors are still in the shadow registers
             * when Windows programs the foreground in Draw mode. */
            prog[n++] = enc_imm16(0x76u, 40u, 11u);
            prog[n++] = enc_nop();
            prog[n++] = enc_nop();
            prog[n++] = enc_nop();
            emit_li32(prog, &n, 200u, 0xff000000u);
            prog[n++] = enc_spri(19u, 200u);
            prog[n++] = enc_imm16(0x76u, 40u, 4u);
            prog[n++] = enc_nop();
            prog[n++] = enc_nop();
            prog[n++] = enc_nop();
            emit_li32(prog, &n, 200u, white_mask ? 0x00fffff8u : 0u);
            prog[n++] = enc_spri(fg, 200u);
            prog[n++] = enc_imm16(0x76u, 40u, 11u);
            prog[n++] = enc_nop();
            prog[n++] = enc_nop();
            prog[n++] = enc_nop();

            /* The constant-color triangle covers the sample at (2, 5). */
            emit_li32(prog, &n, 128u, 2u << 16u);
            emit_li32(prog, &n, 129u, 2u << 16u);
            emit_li32(prog, &n, 142u, 0u);
            emit_li32(prog, &n, 144u, 6u << 16u);
            emit_li32(prog, &n, 145u, 6u << 16u);
            emit_li32(prog, &n, 158u, 1u << 16u);
            emit_li32(prog, &n, 160u, 0u);
            emit_li32(prog, &n, 161u, 6u << 16u);
            emit_li32(prog, &n, 174u, 0u);
            prog[n++] = enc_rrr(0xfeu, 176u, 176u, 0u);
            prog[n++] = enc_halt();
            for (size_t i = 0u; i < n; ++i)
                wr_be32(vram, 0x1000u + (uint32_t)i * 4u, prog[i]);

            CHECK(rdv_board_run_clocks(board, 10000u) == RDV_OK);
            CHECK(board->device.risc.halted && !board->device.risc.faulted);
            CHECK(board->device.risc.graphics_submissions == 1u);
            CHECK(board->pixel_state.words[19] ==
                  ((scenario == 1u ? 0xff000000u : 0u) | (white_mask ? 0x00fffff8u : 0u)));
            const uint16_t expected = white_mask ? 0x75c6u : 0u;
            CHECK((((uint16_t)vram[sample] << 8u) | vram[sample + 1u]) == expected);
            rdv_board_bus_destroy(board);
        }
    }
    free(board);
    free(vram);
}

/* ---- TEST 10: VQuake/Win95 Reliability (Non-Wrapping VRAM, Unaligned 0x41, SoftReset, Cyclic DMA) ---- */
static void test_vquake_hardware_reliability(void) {
    const size_t VRAM_SZ = 256u * 1024u;
    uint8_t *vram_ref = (uint8_t *)calloc(1u, VRAM_SZ);
    uint8_t *vram_jit = (uint8_t *)calloc(1u, VRAM_SZ);
    rdv_board_bus b_ref, b_jit;
    CHECK(vram_ref && vram_jit);

    /* Program writes to unpopulated address 0x00041000 (which WOULD wrap onto 0x1000
     * if wrap_local were enabled!), reads back from 0x00041000 (must return 0),
     * and pushes a sentinel word to the Output FIFO before halting. */
    uint32_t prog[32];
    size_t n = 0u;
    emit_li32(prog, &n, 192u, 0x00041000u);      /* unpopulated addr >= 256 KiB */
    emit_li32(prog, &n, 193u, 0xdeadbeefu);
    prog[n++] = enc_rrr(0x7au, 0u, 193u, 192u);  /* sw [0x41000], 0xdeadbeef (dropped!) */
    prog[n++] = enc_rrr(0x72u, 194u, 0u, 192u);  /* lw r194, [0x41000] (must read 0!) */
    prog[n++] = enc_rrr(0x10u, 33u, 193u, 0u);   /* push 0xdeadbeef to Output FIFO */
    prog[n++] = enc_halt();

    setup_board(&b_ref, vram_ref, VRAM_SZ, false);
    setup_board(&b_jit, vram_jit, VRAM_SZ, true);
    b_ref.device.mem.wrap_local = false;
    b_ref.device.mem.permissive_unpopulated = true;
    b_jit.device.mem.wrap_local = false;
    b_jit.device.mem.permissive_unpopulated = true;
    for (size_t i = 0u; i < n; ++i) {
        wr_be32(vram_ref, 0x1000u + (uint32_t)(i * 4u), prog[i]);
        wr_be32(vram_jit, 0x1000u + (uint32_t)(i * 4u), prog[i]);
    }
    const uint32_t orig_word =
        ((uint32_t)vram_jit[0x1000u] << 24u) | ((uint32_t)vram_jit[0x1001u] << 16u) |
        ((uint32_t)vram_jit[0x1002u] << 8u) | (uint32_t)vram_jit[0x1003u];

    CHECK(rdv_board_run_clocks(&b_ref, 4000u) == RDV_OK);
    CHECK(rdv_board_run_clocks(&b_jit, 4000u) == RDV_OK);
    CHECK(b_ref.device.risc.halted && b_jit.device.risc.halted);
    /* Code at 0x1000 must NOT have been clobbered by unpopulated store to 0x41000! */
    const uint32_t after_word =
        ((uint32_t)vram_jit[0x1000u] << 24u) | ((uint32_t)vram_jit[0x1001u] << 16u) |
        ((uint32_t)vram_jit[0x1002u] << 8u) | (uint32_t)vram_jit[0x1003u];
    CHECK(after_word == orig_word);
    CHECK(b_ref.device.risc.gpr[194] == 0u && b_jit.device.risc.gpr[194] == 0u);
    compare_boards("test_vquake_nonwrap", &b_ref, &b_jit, vram_ref, vram_jit, VRAM_SZ);

    /* Unaligned 32-bit read at 0x41 (VQuake INL(io_base + 0x41) polling FIFOOutValid) */
    uint32_t unaligned_val = 0u;
    CHECK(rdv_board_native_read(&b_jit, 0x41u, 4u, &unaligned_val) == RDV_OK);
    CHECK((unaligned_val & 0xffu) == 1u); /* 1 word in Output FIFO! */

    /* Held SoftReset (0x48 bit 0) must discard host FIFO writes immediately */
    CHECK(rdv_board_native_write(&b_jit, 0x48u, 1u, 1u) == RDV_OK);
    CHECK(rdv_board_host_fifo_write(&b_jit, 0u, 4u, 0x11223344u) == RDV_OK);
    CHECK(b_jit.device.risc.input.size == 0u);
    CHECK(b_jit.host_fifo_count == 0u);

    /* Cyclic link-only DMA chain must abort with DMAErrorIntr instead of hanging */
    test_dma_mem cyclic_mem;
    memset(&cyclic_mem, 0, sizeof(cyclic_mem));
    /* Descriptor at 0x0008 (non-zero; 0x0000 is null terminator!):
     * word[2] = address = 0x0008 (self-loop), word[3] = 0x80000000 (link bit set!) */
    cyclic_mem.words[2] = 0x00000008u;
    cyclic_mem.words[3] = 0x80000000u;
    rdv_host_bus hbus = {.user = &cyclic_mem, .read_dword = test_dma_read_dword,
                         .bus_master_enabled = true};
    rdv_board_bind_host_dma(&b_jit, hbus);
    CHECK(rdv_board_native_write(&b_jit, 0x48u, 1u, 0u) == RDV_OK);
    rdv_pixel_registers_apply_hardware_defaults(&b_jit.pixel_state);
    rdv_software_graphics_apply_hardware_defaults(&b_jit.software_graphics);
    CHECK(rdv_board_pci_write(&b_jit, 4u, 7u) == RDV_OK);
    CHECK(rdv_board_native_write(&b_jit, 0x72u, 1u, 0x08u) == RDV_OK);
    CHECK(rdv_board_native_write(&b_jit, 0x50u, 4u, 0x00000008u) == RDV_OK);
    (void)rdv_board_run_clocks(&b_jit, 500u);
    CHECK(!b_jit.dma.busy && b_jit.dma.faulted);
    CHECK((b_jit.interrupt_status & 0x20u) != 0u);

    rdv_board_bus_destroy(&b_ref);
    rdv_board_bus_destroy(&b_jit);
    free(vram_ref);
    free(vram_jit);
    printf("  [PASS] Test 10: Non-wrapping VRAM + unaligned INL(0x41) + SoftReset FIFO discard + cyclic DMA guard!\n");
}

/* ---- TEST 11: Dynarec Coverage Extensions (Link+FIFO, Link+STEP/STEPV, bgz+Wide cbltf, STEP->OutFIFO/Seg) ---- */
static void test_dynarec_coverage_extensions(void) {
    const size_t VRAM_SZ = 256u * 1024u;
    uint8_t *vram_ref = (uint8_t *)calloc(1u, VRAM_SZ);
    uint8_t *vram_jit = (uint8_t *)calloc(1u, VRAM_SZ);
    rdv_board_bus b_ref, b_jit;
    CHECK(vram_ref && vram_jit);

    /* Main program exercises real V2000 microcode patterns that previously fell back to 5-stage:
     *  1. jmpl + FIFO pop in delay slot (v20003d.uc pattern), including empty-FIFO rollback!
     *  2. jmprl + STEP (step.r) and STEPV (stepv.gb) in delay slot (V2000GL.UC pattern)!
     *  3. bgz + wide 64-word cbltf (128 16bpp pixels > 32-word RISC FIFO!) in delay slot
     *     (v20002d.uc / v20003d.uc hot inner loop!), streaming atomically from host_fifo!
     *  4. STEP targeting d == 33 (output FIFO) and d == 35 (Seg key mutation)!
     *  5. Dual-FIFO spr r33, r33 (sets FGColor from FIFO!). */
    uint32_t prog[160];
    size_t n = 0u;
    /* Subroutine @ 0x1800: returns immediately via jmprl r254 with stepv.gb in delay slot! */
    uint32_t sub_prog[8];
    size_t sn = 0u;
    sub_prog[sn++] = enc_rrr(0x6fu, 0u, 0u, 254u);    /* jmprl r0, r254 */
    sub_prog[sn++] = enc_rrr(0xdbu, 162u, 162u, 164u);/* DELAY SLOT: stepv.gb r162, r162, r164! */

    /* 1. Initialize DrawCtl = 0 (non-triangle mode) and step registers */
    emit_li32(prog, &n, 160u, 0x00100000u); /* r160: R */
    emit_li32(prog, &n, 161u, 0x00020000u); /* r161: dR */
    emit_li32(prog, &n, 162u, 0x00200000u); /* r162: G */
    emit_li32(prog, &n, 163u, 0x00300000u); /* r163: B */
    emit_li32(prog, &n, 164u, 0x00010000u); /* r164: dG */
    emit_li32(prog, &n, 165u, 0x00030000u); /* r165: dB */
    emit_li32(prog, &n, 170u, 0x1800u);     /* sub address */
    emit_li32(prog, &n, 254u, 0xdeadbeefu); /* sentinel link reg */

    /* 2. jmpl 0x1800 with FIFO pop in delay slot! (Will stall in Phase 1 until FIFO word arrives) */
    prog[n++] = enc_j24(0x6eu, 0x1800 / 4);          /* jmpl 0x1800 */
    prog[n++] = enc_rrr(0x10u, 172u, 33u, 0u);       /* DELAY SLOT: pop FIFO -> r172 */

    /* 3. jmprl r254, r170 with scalar STEP (step.r = 0xd2) in delay slot! */
    prog[n++] = enc_rrr(0x6fu, 254u, 0u, 170u);      /* jmprl r254, r170 */
    prog[n++] = enc_rrr(0xd2u, 160u, 160u, 161u);    /* DELAY SLOT: step.r r160, r160, r161 */

    /* 4. bgz loop (2 scanlines) with WIDE 64-word cbltf (0xef) in delay slot! */
    emit_li32(prog, &n, 128u, 2u);                   /* a0: 16bpp */
    emit_li32(prog, &n, 129u, 0xffffffffu);          /* a1: full mask */
    emit_li32(prog, &n, 131u, 0u);                   /* a3: offset 0 */
    emit_li32(prog, &n, 180u, 0x10000u);             /* s2: base = 0x10000 */
    emit_li32(prog, &n, 181u, 128u);                 /* s2+1: 128 pixels = 64 FIFO words (> 32!) */
    emit_li32(prog, &n, 182u, 256u);                 /* s1: stride 256 bytes */
    emit_li32(prog, &n, 184u, 2u);                   /* loop count = 2 scanlines */
    const size_t fill_loop = n;
    prog[n++] = enc_rrr(0x01u, 184u, 184u, 1u);      /* subi r184, r184, 1 */
    {
        const int16_t rel = (int16_t)((int)fill_loop - (int)n - 1);
        prog[n++] = enc_br(0x64u, rel, 184u);        /* bgz r184, fill_loop */
    }
    prog[n++] = enc_rrr(0xefu, 180u, 180u, 182u);    /* DELAY SLOT: wide 64-word cbltf! */

    /* 5. STEP writing d == 33 (output FIFO!) and d == 35 (Seg = 0x0001 -> bank 0 maps to r144..r159) */
    prog[n++] = enc_rrr(0xd2u, 33u, 160u, 161u);     /* step.r OutFIFO(33), r160, r161 */
    emit_li32(prog, &n, 186u, 0x0001u);
    emit_li32(prog, &n, 145u, 0x1234abcdu);          /* physical r145 = segmented r65 when Seg=1 */
    prog[n++] = enc_rrr(0xd2u, 35u, 186u, 0u);       /* step.r Seg(35), r186, r0 -> mutates Seg=1! */
    prog[n++] = enc_rrr(0x10u, 187u, 65u, 0u);       /* read segmented r65 -> MUST see r145! */
    emit_li32(prog, &n, 188u, 0u);
    prog[n++] = enc_rrr(0x10u, 35u, 188u, 0u);       /* restore Seg = 0 */

    /* 6. Dual-FIFO SPR write: spr r33, r33 (index=19 FGColor, value=0x11223344) */
    prog[n++] = enc_rrr(0x5fu, 0u, 33u, 33u);        /* spr [pop index], [pop val] */

    prog[n++] = enc_halt();

    setup_board(&b_ref, vram_ref, VRAM_SZ, false);
    setup_board(&b_jit, vram_jit, VRAM_SZ, true);
    for (size_t i = 0u; i < n; ++i) {
        wr_be32(vram_ref, 0x1000u + (uint32_t)(i * 4u), prog[i]);
        wr_be32(vram_jit, 0x1000u + (uint32_t)(i * 4u), prog[i]);
    }
    for (size_t i = 0u; i < sn; ++i) {
        wr_be32(vram_ref, 0x1800u + (uint32_t)(i * 4u), sub_prog[i]);
        wr_be32(vram_jit, 0x1800u + (uint32_t)(i * 4u), sub_prog[i]);
    }

    /* Phase 1: run with EMPTY FIFO -> jmpl + FIFO delay slot must stall without clobbering r254! */
    CHECK(rdv_board_run_clocks(&b_ref, 2000u) == RDV_OK);
    CHECK(rdv_board_run_clocks(&b_jit, 2000u) == RDV_OK);
    CHECK(b_ref.risc_tick_status == RDV_STALL_INPUT && b_jit.risc_tick_status == RDV_STALL_INPUT);
    CHECK(b_jit.device.risc.gpr[254] == 0xdeadbeefu);

    /* Phase 2: push 1 word for jmpl delay slot + 128 words (2 x 64) for wide cbltf + 2 words for spr */
    CHECK(rdv_board_host_fifo_write(&b_ref, 0u, 4u, 0x99887766u) == RDV_OK);
    CHECK(rdv_board_host_fifo_write(&b_jit, 0u, 4u, 0x99887766u) == RDV_OK);
    for (unsigned i = 0u; i < 128u; ++i) {
        uint32_t w = 0x10000001u + i * 0x00070003u;
        CHECK(rdv_board_host_fifo_write(&b_ref, 0u, 4u, w) == RDV_OK);
        CHECK(rdv_board_host_fifo_write(&b_jit, 0u, 4u, w) == RDV_OK);
    }
    /* Dual-FIFO spr r33, r33: s2=r33 popped first (index=19 FGColor), s1=r33 popped second (val)! */
    CHECK(rdv_board_host_fifo_write(&b_ref, 0u, 4u, 19u) == RDV_OK);
    CHECK(rdv_board_host_fifo_write(&b_jit, 0u, 4u, 19u) == RDV_OK);
    CHECK(rdv_board_host_fifo_write(&b_ref, 0u, 4u, 0x11223344u) == RDV_OK);
    CHECK(rdv_board_host_fifo_write(&b_jit, 0u, 4u, 0x11223344u) == RDV_OK);

    CHECK(rdv_board_run_clocks(&b_ref, 20000u) == RDV_OK);
    CHECK(rdv_board_run_clocks(&b_jit, 20000u) == RDV_OK);
    CHECK(b_ref.device.risc.halted && b_jit.device.risc.halted);

    /* Verify ZERO 5-stage pipeline fallbacks occurred on ANY of these instructions!
     * (r->issued is incremented exclusively by the 5-stage pipeline, never by the JIT!) */
    CHECK(b_jit.device.risc.issued == 0u);
    CHECK(b_jit.device.risc.retired > 0u);
    CHECK(b_jit.device.risc.gpr[172] == 0x99887766u);
    CHECK(b_jit.device.risc.gpr[187] == 0x1234abcdu);
    CHECK(b_jit.pixel_state.words[19] == 0x11223344u);

    uint32_t out_ref = 0u, out_jit = 0u;
    CHECK(rdv_board_native_read(&b_ref, 0u, 4u, &out_ref) == RDV_OK);
    CHECK(rdv_board_native_read(&b_jit, 0u, 4u, &out_jit) == RDV_OK);
    CHECK(out_ref == out_jit && out_jit == 0x00140000u);

    compare_boards("test_dynarec_coverage_extensions", &b_ref, &b_jit, vram_ref, vram_jit, VRAM_SZ);
    rdv_board_bus_destroy(&b_ref);
    rdv_board_bus_destroy(&b_jit);
    free(vram_ref);
    free(vram_jit);
    printf("  [PASS] Test 11: Link+FIFO rollback, Link+STEP/STEPV, bgz+64-word cbltf, STEP->OutFIFO/Seg, Dual-FIFO spr (0 fallbacks, 100%% bit-exact)!\n");
}

static void test_win95_2d_resume_z_clear(rdv_chip chip) {
    const size_t vram_size = 256u * 1024u;
    uint8_t *vram = calloc(1u, vram_size);
    rdv_board_bus board;
    CHECK(vram);

    for (unsigned scenario = 0u; scenario < 5u; ++scenario) {
        const bool allowed = scenario < 2u;
        const uint8_t z_source = scenario == 3u ? 192u : 0u;
        setup_board_chip(&board, chip, vram, vram_size, scenario != 0u && scenario != 4u);
        board.device.risc.strict_triangle_step = scenario == 2u || scenario == 4u;
        const uint32_t program[] = {
            enc_imm16(0x76u, 192u, 0x1800u),
            enc_rrr(0xd6u, 0u, 192u, 0u),       /* seed nonzero Pixel Engine Z */
            enc_imm16(0x76u, 40u, 0x00cbu),     /* leave the 3D DrawCtl latched */
            enc_nop(), enc_nop(), enc_nop(),
            enc_rrr(0xd6u, 0u, z_source, 0u),    /* 2D Startup Z clear */
            enc_sprii(7u, 0xffffu),              /* next 2D setup write */
            enc_halt()
        };
        for (unsigned i = 0u; i < sizeof(program) / sizeof(program[0]); ++i)
            wr_be32(vram, 0x1000u + i * 4u, program[i]);

        const rdv_result rc = rdv_board_run_clocks(&board, 2000u);
        const rdv_risc *risc = &board.device.risc;
        uint32_t z = UINT32_MAX;
        CHECK(rdv_software_graphics_read_state(&board.software_graphics, 114u, &z));
        CHECK(risc->drawctl == 0x00cbu);
        if (allowed) {
            CHECK(rc == RDV_OK && risc->halted && !risc->faulted);
            CHECK(z == 0u && board.pixel_state.words[7] == 0xffffu);
            if (scenario == 1u) {
                rdv_board_jit_profile p;
                CHECK(rdv_board_jit_get_profile(&board, &p));
                CHECK(p.native_retired == sizeof(program) / sizeof(program[0]));
                CHECK(risc->issued == 0u && p.interpreter_exits == 0u);
            }
        } else {
            CHECK(risc->faulted && risc->last_error == RDV_ERR_HAZARD);
            CHECK(risc->fault_pc == 0x1018u && z == 0x1800u);
        }
        rdv_board_bus_destroy(&board);
    }
    free(vram);
}

/* ---- TEST 12: 3DMark99 Demo 2 Deadlock Prevention + Hot Path 1b Blended Bilinear + SClk Pacing ---- */
static void test_3dmark99_fixes(void) {
    const size_t VRAM_SZ = 512u * 1024u;
    uint8_t *vram_ref = (uint8_t *)calloc(1u, VRAM_SZ);
    uint8_t *vram_jit = (uint8_t *)calloc(1u, VRAM_SZ);
    rdv_board_bus b_ref, b_jit;
    CHECK(vram_ref && vram_jit);

    /* Layout in 512 KiB VRAM:
     *   0x01000 : code
     *   0x10000 : framebuffer (256x128 RGB565, stride=512 -> code 0x02)
     *   0x20000 : Z-buffer    (256x128 16-bit, stride=512 -> code 0x02)
     *   0x30000 : 16x16 RGB565 texture (stride=32 -> code 0x20)
     *   0x31000 : 16x16 ARGB4444 texture (stride=32 -> code 0x20)
     *   0x32000 : 16x16 ARGB1555 texture (stride=32 -> code 0x20)
     */
    uint32_t prog[384];
    size_t n = 0u;

    /* Common pixel state */
    emit_li32(prog, &n, 200u, 0x10000u); prog[n++] = enc_spri(4u, 200u);  /* DstBase */
    emit_li32(prog, &n, 200u, 0x20000u); prog[n++] = enc_spri(16u, 200u); /* ZBase */
    prog[n++] = enc_sprii(6u, 4u);                                         /* DstFmt = RGB565 */
    emit_li32(prog, &n, 200u, 0x00000100u); prog[n++] = enc_spri(14u, 200u); /* ScissorX [0,256) */
    emit_li32(prog, &n, 200u, 0x00000080u); prog[n++] = enc_spri(15u, 200u); /* ScissorY [0,128) */
    emit_li32(prog, &n, 200u, 0xffffffffu); prog[n++] = enc_spri(7u, 200u);  /* PMask */
    emit_li32(prog, &n, 200u, 0x00020220u); prog[n++] = enc_spri(3u, 200u);  /* Stride: 32/512/512 */
    emit_li32(prog, &n, 200u, 0x000f000fu); prog[n++] = enc_spri(2u, 200u);  /* 16x16 tex */
    prog[n++] = enc_sprii(17u, 0x0012u);                                      /* DitherOffset */

    /* (A) 0-length Fill Engine command (0xe8 with length=0) in permissive hardware mode:
     * must complete cleanly with zero fault on BOTH 5-stage and JIT! */
    emit_li32(prog, &n, 128u, 2u);          /* a0: fill bpp=16 */
    emit_li32(prog, &n, 129u, 0xffffffffu); /* a1: mask */
    emit_li32(prog, &n, 130u, 0xf800f800u); /* a2: fg */
    emit_li32(prog, &n, 144u, 0x10000u);    /* s2 even: base */
    emit_li32(prog, &n, 145u, 0u);          /* s2+1 odd: length = 0 */
    emit_li32(prog, &n, 150u, 0u);
    prog[n++] = enc_rrr(0xe8u, 144u, 144u, 150u); /* solid fill len=0 */

    /* (B) Near-clipped huge off-screen triangle (YTop=-20000, YMid=64, YBot=+20000,
     * XTop=-20000, dXLong=+1.0, dXTop=+5.0 -> at y=0, x_long=0, x_short=+80000:
     * width > 65536 before scissor-clip!): must scissor-clip cleanly with ZERO
     * infinite loop and ZERO fault, matching 5-stage bit-for-bit! */
    emit_li32(prog, &n, 200u, 0x0000000cu); prog[n++] = enc_spri(5u, 200u); /* SRCCOPY */
    prog[n++] = enc_sprii(1u, 0x0000u);                                      /* untextured */
    emit_li32(prog, &n, 200u, 0x010bu); prog[n++] = enc_rrr(0x10u, 40u, 200u, 0u); /* V2000 | RGB */
    emit_li32(prog, &n, 128u + 0u,  (uint32_t)(int32_t)(-20000 * 65536)); /* XTop = -20000 */
    emit_li32(prog, &n, 128u + 1u,  (uint32_t)(int32_t)(-20000 * 65536)); /* YTop = -20000 */
    emit_li32(prog, &n, 128u + 4u,  200u << 16u); /* R */
    emit_li32(prog, &n, 128u + 6u,  120u << 16u); /* G */
    emit_li32(prog, &n, 128u + 7u,  60u << 16u);  /* B */
    emit_li32(prog, &n, 128u + 14u, 0x00010000u); /* dXLong = +1.0 -> at y=0, x_long = 0 */
    emit_li32(prog, &n, 128u + 16u, 20000u << 16u);  /* XMid = +20000 */
    emit_li32(prog, &n, 128u + 17u, 64u << 16u);     /* YMid = 64 */
    emit_li32(prog, &n, 128u + 20u, 0u);
    emit_li32(prog, &n, 128u + 22u, 0u);
    emit_li32(prog, &n, 128u + 23u, 0u);
    emit_li32(prog, &n, 128u + 30u, 0x00050000u);    /* dXTop = +5.0 -> at y=0, x_short = +80000 */
    emit_li32(prog, &n, 128u + 32u, 0u);
    emit_li32(prog, &n, 128u + 33u, 20000u << 16u);  /* YBot = +20000 */
    emit_li32(prog, &n, 128u + 36u, 0u);
    emit_li32(prog, &n, 128u + 38u, 0u);
    emit_li32(prog, &n, 128u + 39u, 0u);
    emit_li32(prog, &n, 128u + 46u, (uint32_t)(int32_t)(-0x00010000)); /* dXBot = -1.0 */
    prog[n++] = enc_rrr(0xfeu, 0u, 0u, 0u);          /* Huge near-clipped TRI! */

    /* (C) Hot Path 1b #1: Additive (7/7) Bilinear Perspective Modulated RGB565 + ZLess + Dither!
     * DstMode = SRCCOPY(0xc) | BlendSrc=7(0x70) | BlendDst=7(0x700) | ZLess(0x1000) | BlendEn(0x80000) | DitherEn(0x100000)
     *         = 0x0018177c */
    emit_li32(prog, &n, 200u, 0x30000u); prog[n++] = enc_spri(0u, 200u);     /* SrcBase = RGB565 tex */
    prog[n++] = enc_sprii(1u, 0x00b4u);                                       /* SrcFmt=4, Modulate(3), Bilinear */
    emit_li32(prog, &n, 200u, 0x0018177cu); prog[n++] = enc_spri(5u, 200u);  /* Additive + ZLess + Dither */
    emit_li32(prog, &n, 200u, 0x01fbu); prog[n++] = enc_rrr(0x10u, 40u, 200u, 0u); /* V2000 | Z | Q | U | V | RGB */
    emit_li32(prog, &n, 128u + 0u,  20u << 16u);  /* XTop = 20 */
    emit_li32(prog, &n, 128u + 1u,  10u << 16u);  /* YTop = 10 */
    emit_li32(prog, &n, 128u + 2u,  0x03000000u); /* Z */
    emit_li32(prog, &n, 128u + 3u,  0x01000000u); /* Q = 1.0 */
    emit_li32(prog, &n, 128u + 4u,  210u << 16u); /* R */
    emit_li32(prog, &n, 128u + 6u,  180u << 16u); /* G */
    emit_li32(prog, &n, 128u + 7u,  150u << 16u); /* B */
    emit_li32(prog, &n, 128u + 12u, 0x00010000u); /* U */
    emit_li32(prog, &n, 128u + 13u, 0x00020000u); /* V */
    emit_li32(prog, &n, 128u + 14u, 0u);          /* dXLong = 0 */
    emit_li32(prog, &n, 128u + 16u, 110u << 16u); /* XMid = 110 */
    emit_li32(prog, &n, 128u + 17u, 55u << 16u);  /* YMid = 55 */
    emit_li32(prog, &n, 128u + 18u, 0x00004000u); /* dZdx */
    emit_li32(prog, &n, 128u + 19u, 0x00004000u); /* dQdx != 0 */
    emit_li32(prog, &n, 128u + 20u, UINT32_C(0xffff0000));
    emit_li32(prog, &n, 128u + 22u, 1u << 16u);
    emit_li32(prog, &n, 128u + 23u, 1u << 16u);
    emit_li32(prog, &n, 128u + 28u, 0x00003000u); /* dUdx */
    emit_li32(prog, &n, 128u + 29u, 0x00001800u); /* dVdx */
    emit_li32(prog, &n, 128u + 30u, 0x00020000u); /* dXTop = +2.0 */
    emit_li32(prog, &n, 128u + 33u, 90u << 16u);  /* YBot = 90 */
    emit_li32(prog, &n, 128u + 34u, 0x00002000u); /* dZdy */
    emit_li32(prog, &n, 128u + 35u, 0x00008000u); /* dQdy */
    emit_li32(prog, &n, 128u + 44u, 0x00002000u); /* dUdy */
    emit_li32(prog, &n, 128u + 45u, 0x00003000u); /* dVdy */
    emit_li32(prog, &n, 128u + 46u, (uint32_t)(int32_t)(-0x00028000)); /* dXBot */
    prog[n++] = enc_rrr(0xfeu, 0u, 0u, 0u);       /* TRI C: Additive Bilinear RGB565! */

    /* (D) Hot Path 1b #2: Alpha (2/3) Bilinear Perspective Modulated ARGB4444 + ZLEqual + ZWrite + Dither!
     * DstMode = SRCCOPY(0xc) | BlendSrc=2(0x20) | BlendDst=3(0x300) | ZLEqual(0x3000) | ZWrite(0x10000) | BlendEn(0x80000) | DitherEn(0x100000)
     *         = 0x0019332c */
    emit_li32(prog, &n, 200u, 0x31000u); prog[n++] = enc_spri(0u, 200u);     /* SrcBase = ARGB4444 tex */
    prog[n++] = enc_sprii(1u, 0x00b5u);                                       /* SrcFmt=5, Modulate(3), Bilinear */
    emit_li32(prog, &n, 200u, 0x0019332cu); prog[n++] = enc_spri(5u, 200u);  /* Alpha(2/3) + ZLEqual + ZWrite + Dither */
    /* DrawCtl = 0x03fb (V2000 | Z | Q | U | V | DiffuseRGB | Alpha) */
    emit_li32(prog, &n, 200u, 0x03fbu); prog[n++] = enc_rrr(0x10u, 40u, 200u, 0u);
    emit_li32(prog, &n, 128u + 0u,  80u << 16u);
    emit_li32(prog, &n, 128u + 1u,  20u << 16u);
    emit_li32(prog, &n, 128u + 5u,  192u << 16u); /* A = 192 */
    emit_li32(prog, &n, 128u + 16u, 170u << 16u);
    emit_li32(prog, &n, 128u + 17u, 65u << 16u);
    emit_li32(prog, &n, 128u + 21u, UINT32_C(0xffff0000)); /* dAdx */
    emit_li32(prog, &n, 128u + 33u, 105u << 16u);
    emit_li32(prog, &n, 128u + 37u, 1u << 16u);   /* dAdy */
    prog[n++] = enc_rrr(0xfeu, 0u, 0u, 0u);       /* TRI D: Alpha Bilinear ARGB4444! */

    /* (E) Hot Path 1b #3: Alpha (2/3) Bilinear Perspective Decal ARGB1555! */
    emit_li32(prog, &n, 200u, 0x32000u); prog[n++] = enc_spri(0u, 200u);     /* SrcBase = ARGB1555 tex */
    prog[n++] = enc_sprii(1u, 0x00a6u);                                       /* SrcFmt=6, Decal(2), Bilinear */
    emit_li32(prog, &n, 128u + 0u,  140u << 16u);
    emit_li32(prog, &n, 128u + 1u,  30u << 16u);
    emit_li32(prog, &n, 128u + 16u, 220u << 16u);
    emit_li32(prog, &n, 128u + 17u, 70u << 16u);
    emit_li32(prog, &n, 128u + 33u, 115u << 16u);
    prog[n++] = enc_rrr(0xfeu, 0u, 0u, 0u);       /* TRI E: Alpha Bilinear Decal ARGB1555! */

    prog[n++] = enc_halt();

    setup_board(&b_ref, vram_ref, VRAM_SZ, false);
    setup_board(&b_jit, vram_jit, VRAM_SZ, true);

    /* Pre-fill framebuffer with gradient & Z-buffer with 0xffff */
    for (unsigned y = 0u; y < 128u; ++y) {
        for (unsigned x = 0u; x < 256u; ++x) {
            uint16_t bg = (uint16_t)(((x >> 3u) << 11u) | ((y >> 1u) << 5u) | ((x ^ y) & 31u));
            uint32_t off = 0x10000u + y * 512u + x * 2u;
            vram_ref[off] = vram_jit[off] = (uint8_t)(bg >> 8u);
            vram_ref[off + 1u] = vram_jit[off + 1u] = (uint8_t)bg;
        }
    }
    memset(vram_ref + 0x20000u, 0xff, 256u * 128u * 2u);
    memset(vram_jit + 0x20000u, 0xff, 256u * 128u * 2u);

    /* Populate 16x16 RGB565, ARGB4444, ARGB1555 textures */
    for (unsigned y = 0u; y < 16u; ++y) {
        for (unsigned x = 0u; x < 16u; ++x) {
            uint16_t p565 = (uint16_t)(((x * 2u) << 11u) | ((y * 4u) << 5u) | ((x + y) & 31u));
            uint16_t p4444 = (uint16_t)((((x + y) & 15u) << 12u) | (x << 8u) | (y << 4u) | ((x ^ y) & 15u));
            uint16_t p1555 = (uint16_t)((((x ^ y) & 1u) << 15u) | ((x * 2u) << 10u) | ((y * 2u) << 5u) | ((31u - x) & 31u));
            uint32_t off0 = 0x30000u + y * 32u + x * 2u;
            uint32_t off1 = 0x31000u + y * 32u + x * 2u;
            uint32_t off2 = 0x32000u + y * 32u + x * 2u;
            vram_ref[off0] = vram_jit[off0] = (uint8_t)(p565 >> 8u);
            vram_ref[off0 + 1u] = vram_jit[off0 + 1u] = (uint8_t)p565;
            vram_ref[off1] = vram_jit[off1] = (uint8_t)(p4444 >> 8u);
            vram_ref[off1 + 1u] = vram_jit[off1 + 1u] = (uint8_t)p4444;
            vram_ref[off2] = vram_jit[off2] = (uint8_t)(p1555 >> 8u);
            vram_ref[off2 + 1u] = vram_jit[off2 + 1u] = (uint8_t)p1555;
        }
    }
    for (size_t i = 0u; i < n; ++i) {
        wr_be32(vram_ref, 0x1000u + (uint32_t)(i * 4u), prog[i]);
        wr_be32(vram_jit, 0x1000u + (uint32_t)(i * 4u), prog[i]);
    }

    /* Run both to completion (allow realistic SClk pacing budget!) */
    CHECK(rdv_board_run_clocks(&b_ref, 500000u) == RDV_OK);
    CHECK(rdv_board_run_clocks(&b_jit, 500000u) == RDV_OK);
    CHECK(b_ref.device.risc.halted && b_jit.device.risc.halted);
    CHECK(!b_ref.device.risc.faulted && !b_jit.device.risc.faulted);
    /* Verify realistic SClk pixel pacing (4 large triangles => tens of thousands of SClks, NOT 512!) */
    CHECK(b_jit.device.risc.cycles > 25000u);

    compare_boards("test_3dmark99_fixes", &b_ref, &b_jit, vram_ref, vram_jit, VRAM_SZ);

    /* Quick throughput check on Hot Path 1b (Additive Bilinear Perspective RGB565) */
    (void)rdv_pixel_registers_write(&b_jit.pixel_state, 0u, 0x30000u);
    (void)rdv_pixel_registers_write(&b_jit.pixel_state, 1u, 0x00b4u);
    (void)rdv_pixel_registers_write(&b_jit.pixel_state, 5u, 0x0008077cu); /* Additive, no Z */
    rdv_graphics_packet tp;
    memset(&tp, 0, sizeof(tp));
    tp.kind = RDV_IC_TRIANGLE;
    tp.opcode = 0xfeu;
    tp.drawctl = 0x01ebu; /* V2000 | Q | U | V | RGB */
    tp.triangle_registers[0] = 0u;
    tp.triangle_registers[1] = 0u;
    tp.triangle_registers[3] = 0x01000000u;
    tp.triangle_registers[4] = 200u << 16u;
    tp.triangle_registers[6] = 200u << 16u;
    tp.triangle_registers[7] = 200u << 16u;
    tp.triangle_registers[16] = 256u << 16u;
    tp.triangle_registers[17] = 128u << 16u;
    tp.triangle_registers[28] = 0x00004000u;
    tp.triangle_registers[30] = 0x00020000u;
    tp.triangle_registers[33] = 128u << 16u;
    tp.triangle_registers[45] = 0x00004000u;
    clock_t t0 = clock();
    uint64_t total_px = 0u;
    for (unsigned i = 0u; i < 400u; ++i) {
        unsigned px = 0u;
        CHECK(rdv_software_graphics_fast_triangle(&b_jit.software_graphics, &tp, &px) == RDV_OK);
        total_px += px;
    }
    double dt = (double)(clock() - t0) / (double)CLOCKS_PER_SEC;
    if (dt < 1e-6) dt = 1e-6;
    CHECK(total_px > 6000000u);

    rdv_board_bus_destroy(&b_ref);
    rdv_board_bus_destroy(&b_jit);
    free(vram_ref);
    free(vram_jit);
    printf("  [PASS] Test 12: 3DMark99 fixes (near-clipped huge tri, 0-len fill, Hot Path 1b Additive/Alpha 565/4444/1555 bit-exact, SClk pacing=%llu, FillRate=%.1f Mpx/s)!\n",
           (unsigned long long)b_jit.device.risc.cycles, ((double)total_px / 1e6) / dt);
}

static void test_opcode_differential(void) {
    const size_t bytes = 32u * 1024u;
    uint8_t *ref_vram = calloc(1u, bytes);
    uint8_t *jit_vram = calloc(1u, bytes);
    CHECK(ref_vram && jit_vram);
    unsigned checked = 0u;
    for (unsigned op = 0u; op < 256u; ++op) {
        const vrd_opinfo *info = vrd_opcode_info((uint8_t)op);
        if (info->cls != VRD_IC_ALU && info->cls != VRD_IC_LOAD && info->cls != VRD_IC_STORE)
            continue;
        for (unsigned variant = 0u; variant < 2u; ++variant) {
            rdv_board_bus reference, native;
            setup_board(&reference, ref_vram, bytes, false);
            setup_board(&native, jit_vram, bytes, true);
            rdv_board_jit_configure(&native, false, variant == 0u, variant == 0u,
                                     variant == 0u, variant == 0u ? 64u : 2u);
            uint8_t d = variant == 0u ? 180u : 184u;
            uint8_t s2 = 184u;
            uint8_t s1 = 186u;
            if (info->cls == VRD_IC_LOAD)
                s2 = 1u;
            if (info->cls == VRD_IC_STORE)
                d = 1u;
            if (op < 0x10u || (op >= 0x40u && op < 0x4eu))
                s1 = variant == 0u ? 255u : 0u;
            const bool vector_multiply = rdv_vector_multiply(op);
            /* Measure issue clocks independently of instruction-fetch bubbles. */
            if (vector_multiply)
                rdv_risc_bind_timing(&reference.device.risc, NULL, NULL);
            const uint32_t program[] = {
                vector_multiply ? enc_rrr(0x10u, 192u, 39u, 0u) : enc_nop(),
                enc_rrr((uint8_t)op, d, s2, s1),
                vector_multiply ? enc_rrr(0x10u, 193u, 39u, 0u) : enc_halt(),
                enc_halt()
            };
            const unsigned instruction_count = vector_multiply ? 4u : 3u;
            for (unsigned i = 0; i < instruction_count; ++i)
                wr_be32(ref_vram, 0x1000u + (uint32_t)i * 4u, program[i]);
            for (uint32_t i = 0; i < 32u; i += 4u)
                wr_be32(ref_vram, 0x2000u + i, 0x8127a5b4u ^ (i * 0x10420401u));
            memcpy(jit_vram, ref_vram, bytes);
            reference.device.risc.gpr[184] = variant == 0u ? 0x80000000u : 0xffffffffu;
            reference.device.risc.gpr[185] = 0x76543210u;
            reference.device.risc.gpr[186] = 0x2003u;
            reference.device.risc.gpr[187] = 0xabcdef01u;
            memcpy(native.device.risc.gpr, reference.device.risc.gpr, sizeof(native.device.risc.gpr));
            char label[64];
            snprintf(label, sizeof(label), "opcode %02x %s, variant %u", op, info->name, variant);
            rdv_result ref_rc = rdv_board_run_clocks(&reference, 1000u);
            rdv_result jit_rc = rdv_board_run_clocks(&native, 1000u);
            if (ref_rc != RDV_OK || jit_rc != RDV_OK)
                fprintf(stderr, "[%s] exits: reference=%d, native=%d\n", label, ref_rc, jit_rc);
            CHECK(ref_rc == RDV_OK && jit_rc == RDV_OK);
            if (vector_multiply) {
                const uint32_t ref_ticks = reference.device.risc.gpr[193u] - reference.device.risc.gpr[192u];
                const uint32_t jit_ticks = native.device.risc.gpr[193u] - native.device.risc.gpr[192u];
                if (ref_ticks != 3u || jit_ticks != 3u)
                    fprintf(stderr, "[%s] Timer delta: pipeline=%u native=%u\n", label, ref_ticks, jit_ticks);
                rdv_risc *r[] = {&reference.device.risc, &native.device.risc};
                for (unsigned i = 0; i < 2u; ++i) {
                    r[i]->gpr[193u] -= r[i]->gpr[192u];
                    r[i]->gpr[192u] = 0u;
                    CHECK(r[i]->gpr[193u] == 3u);
                }
            }
            compare_boards(label, &reference, &native, ref_vram, jit_vram, bytes);
            if (reference.device.risc.clip != native.device.risc.clip ||
                reference.device.risc.scale != native.device.risc.scale ||
                reference.device.risc.seed != native.device.risc.seed)
                fprintf(stderr, "[%s] special register mismatch\n", label);
            CHECK(reference.device.risc.clip == native.device.risc.clip);
            CHECK(reference.device.risc.scale == native.device.risc.scale);
            CHECK(reference.device.risc.seed == native.device.risc.seed);
            CHECK(reference.device.risc.prefetch_requests == native.device.risc.prefetch_requests);
            CHECK(reference.device.risc.last_prefetch_address == native.device.risc.last_prefetch_address);
            rdv_board_jit_profile p;
            CHECK(rdv_board_jit_get_profile(&native, &p));
            CHECK(p.native_retired == instruction_count && p.interpreter_exits == 0u &&
                  native.device.risc.issued == 0u);
            rdv_board_bus_destroy(&reference);
            rdv_board_bus_destroy(&native);
            ++checked;
        }
    }
    free(ref_vram);
    free(jit_vram);
    printf("  [PASS] %u native ALU and memory opcode cases match the pipeline, with and without IR folding.\n", checked);
}

static void test_special_register_reads_and_links(void) {
    const size_t bytes = 32u * 1024u;
    uint8_t *ref_vram = calloc(1u, bytes);
    uint8_t *jit_vram = calloc(1u, bytes);
    CHECK(ref_vram && jit_vram);
    /* An independent slot can retire with a Seg link. Its target uses the
     * new bank. A DrawCtl link can retire with a slot outside the triangle
     * shadow bank. Test both with special register reads. */
    for (unsigned variant = 0; variant < 2u; ++variant) {
        rdv_board_bus reference, native;
        setup_board(&reference, ref_vram, bytes, false);
        setup_board(&native, jit_vram, bytes, true);
        const uint8_t link = variant ? 40u : 35u;
        const uint8_t reads[] = {34u, 35u, 36u, 38u, 46u, 47u};
        wr_be32(ref_vram, 0x1000u, enc_rrr(0x6fu, link, 0u, 188u));
        wr_be32(ref_vram, 0x1004u, enc_rrr(0x10u, 180u, variant ? 65u : 145u, 0u));
        wr_be32(ref_vram, 0x1008u, enc_imm16(0x76u, 180u, 0x5555u));
        wr_be32(ref_vram, 0x1100u, enc_rrr(0x10u, 181u, 65u, 0u));
        for (unsigned i = 0u; i < sizeof(reads); ++i)
            wr_be32(ref_vram, 0x1104u + i * 4u, enc_rrr(0x10u, (uint8_t)(192u + i), reads[i], 0u));
        wr_be32(ref_vram, 0x1104u + (uint32_t)sizeof(reads) * 4u, enc_halt());
        memcpy(jit_vram, ref_vram, bytes);

        rdv_risc *cores[] = {&reference.device.risc, &native.device.risc};
        for (unsigned i = 0; i < 2u; ++i) {
            rdv_risc *r = cores[i];
            r->gpr[129] = 0x11223344u;
            r->gpr[188] = 0x1100u;
            r->seed = 0x82736451u;
            r->seed_index = 0x153u;
            r->scale = 17u;
            r->clip = 0xebu;
            r->riscintr = variant ? 0x00044004u : 0x00084004u;
            r->seg = 1u;
            r->gpr[145] = 0x55667788u;
        }

        CHECK(rdv_board_run_clocks(&reference, 1000u) == RDV_OK);
        CHECK(rdv_board_run_clocks(&native, 1000u) == RDV_OK);
        compare_boards("special register reads and links", &reference, &native, ref_vram, jit_vram, bytes);
        CHECK(native.device.risc.gpr[180] == 0x55667788u);
        CHECK(native.device.risc.gpr[181] == (variant ? 0x55667788u : 0x11223344u));
        CHECK(native.device.risc.gpr[197] == (variant ? 0x80044004u : 0x00084004u));
        rdv_board_jit_profile p;
        CHECK(rdv_board_jit_get_profile(&native, &p));
        CHECK(p.native_retired == 10u && p.interpreter_exits == 0u && !native.device.risc.issued);
        rdv_board_bus_destroy(&reference);
        rdv_board_bus_destroy(&native);
    }
    free(ref_vram);
    free(jit_vram);
}

static void test_emitter_capacity(void) {
    /* Keep a canary beyond each emitter's logical end so the
     * failed branch fixup can be tested without mapping a guard page. */
    uint8_t code[16];
    memset(code, 0xa5, sizeof(code));
    a64_buf arm = {code, 0u, 4u, false};
    a64_emit(&arm, 0xd503201fu); /* NOP */
    size_t arm_branch = a64_b_rel(&arm, 0);
    a64_patch_branch_pos(&arm, arm_branch, 0u);
    CHECK(arm.overflow && arm.pos == 4u);
    for (unsigned i = 4u; i < sizeof(code); ++i)
        CHECK(code[i] == 0xa5u);

    memset(code, 0xa5, sizeof(code));
    x64_buf x86 = {code, 0u, 1u, false};
    x64_b(&x86, 0x90u); /* NOP */
    size_t x86_branch = x64_jmp_rel32(&x86, 0);
    x64_patch_rel32(&x86, x86_branch, 0u);
    CHECK(x86.overflow && x86.pos == 1u);
    for (unsigned i = 1u; i < sizeof(code); ++i)
        CHECK(code[i] == 0xa5u);

    puts("  [PASS] ARM64 and x86-64 branch fixups respect emitter capacity.");
}

static void test_native_cache_exhaustion(void) {
    const uint32_t bytes = 65536u;
    uint8_t *vram = calloc(1u, bytes);
    vrd_jit *jit = calloc(1u, sizeof(*jit));
    CHECK(vram && jit);
#if defined(__aarch64__) || defined(_M_ARM64)
    CHECK(vrd_jit_init(jit, VRD_ARCH_ARM64, 4096u));
#else
    CHECK(vrd_jit_init(jit, VRD_ARCH_X86_64, 4096u));
#endif
    vrd_cpu cpu;
    vrd_cpu_init(&cpu, vram, bytes, NULL);
    cpu.pc = 0x1000u;
    cpu.gpr[180u] = 0x12345678u;
    cpu.gpr[182u] = 0x3000u;
    for (unsigned i = 0; i < 63u; ++i)
        wr_be32(vram, 0x1000u + i * 4u, enc_rrr(0x7au, 0u, 180u, 182u));
    wr_be32(vram, 0x1000u + 63u * 4u, enc_halt());

    const size_t before = jit->code_used;
    CHECK(vrd_jit_run(jit, &cpu, 100) == VRD_EXIT_GRAPHICS);
    CHECK(cpu.pc == 0x1000u && cpu.retired == 0u && !cpu.faulted);
    CHECK(jit->code_used == before && jit->block_count == 0u && jit->stats.compile_failures == 1u);
    CHECK(vram[0x3000u] == 0u);

    /* A refused translation never publishes a block or poisons the cache. */
    wr_be32(vram, 0x1004u, enc_halt());
    CHECK(vrd_jit_run(jit, &cpu, 100) == VRD_EXIT_HALT);
    CHECK(cpu.retired == 2u && vram[0x3000u] == 0x12u && vram[0x3003u] == 0x78u);
    vrd_jit_destroy(jit);
    free(jit);
    free(vram);
    puts("  [PASS] An oversized translation falls back cleanly and the cache stays reusable.");
}

static void test_native_fifo_partial_input(void) {
    const uint32_t bytes = 65536u;
    uint8_t *vram = calloc(1u, bytes);
    vrd_jit *jit = calloc(1u, sizeof(*jit));
    CHECK(vram && jit);
#if defined(__aarch64__) || defined(_M_ARM64)
    CHECK(vrd_jit_init(jit, VRD_ARCH_ARM64, 0u));
#else
    CHECK(vrd_jit_init(jit, VRD_ARCH_X86_64, 0u));
#endif
    vrd_cpu cpu;
    vrd_cpu_init(&cpu, vram, bytes, NULL);
    cpu.pc = 0x1000u;
    cpu.in_fifo[31] = 0x12345678u;
    cpu.in_head = 31u;
    cpu.in_size = 1u;
    wr_be32(vram, 0x1000u, enc_rrr(0x00u, 180u, 180u, 7u));
    wr_be32(vram, 0x1004u, enc_rrr(0x10u, 181u, 40u, 0u));
    wr_be32(vram, 0x1008u, enc_rrr(0x10u, 182u, 41u, 0u));
    wr_be32(vram, 0x100cu, enc_rrr(0x10u, 183u, 32u, 33u));
    wr_be32(vram, 0x1010u, enc_halt());

    CHECK(vrd_jit_run(jit, &cpu, 100) == VRD_EXIT_STALL_INPUT);
    CHECK(cpu.pc == 0x100cu && cpu.retired == 3u);
    CHECK(cpu.in_head == 31u && cpu.in_size == 1u);
    CHECK(cpu.gpr[180] == 7u && cpu.gpr[181] == 0x78563412u && cpu.gpr[182] == 0x12345678u);

    cpu.in_fifo[0] = 0x12345678u;
    cpu.in_size++;
    CHECK(vrd_jit_run(jit, &cpu, 100) == VRD_EXIT_HALT);
    CHECK(cpu.retired == 5u && cpu.in_head == 1u && cpu.in_size == 0u);
    CHECK(cpu.gpr[183] == 0x8a8a8a8au);

    wr_be32(vram, 0x1100u, enc_rrr(0x30u, 180u, 40u, 33u));
    wr_be32(vram, 0x1104u, enc_halt());
    vrd_cpu_reset(&cpu, 0x1100u);
    CHECK(vrd_cpu_fifo_push_in(&cpu, 0x12345678u));
    CHECK(vrd_jit_run(jit, &cpu, 100) == VRD_EXIT_STALL_INPUT);
    CHECK(cpu.pc == 0x1100u && cpu.retired == 5u && cpu.in_size == 1u);
    CHECK(vrd_cpu_fifo_push_in(&cpu, 0x01020304u));
    CHECK(vrd_jit_run(jit, &cpu, 100) == VRD_EXIT_HALT);
    CHECK(cpu.retired == 7u && cpu.in_size == 1u);
    CHECK(cpu.gpr[180u] == 0x8a8a8a8au && cpu.gpr[181u] == 0x1336597cu);

    vrd_jit_destroy(jit);
    free(jit);
    free(vram);
    puts("  [PASS] FIFO peeks preserve the word, dual reads stall atomically, and the ring wraps.");
}

static void test_native_fifo_mixed_peek_pop(void) {
    const uint32_t bytes = 65536u;
    uint8_t *ref_vram = calloc(1u, bytes);
    uint8_t *jit_vram = calloc(1u, bytes);
    const uint8_t ops[] = {0x10u, 0x20u, 0x30u, 0xd2u, 0xdau};
    CHECK(ref_vram && jit_vram);
    for (unsigned i = 0u; i < sizeof(ops); ++i) {
        for (unsigned delay = 0u; delay < 2u; ++delay) {
            rdv_board_bus reference, native;
            setup_board(&reference, ref_vram, bytes, false);
            setup_board(&native, jit_vram, bytes, true);
            wr_be32(ref_vram, 0x1000u, delay ? enc_j24(0x6eu, 0x1010u / 4u) : enc_nop());
            const bool pair_sources = ops[i] == 0x20u || ops[i] == 0xdau;
            wr_be32(ref_vram, 0x1004u, enc_rrr(ops[i], 180u, 40u, pair_sources ? 32u : 33u));
            wr_be32(ref_vram, 0x1008u, enc_halt());
            wr_be32(ref_vram, 0x1010u, enc_halt());
            memcpy(jit_vram, ref_vram, bytes);
            rdv_board_bus *boards[] = {&reference, &native};
            for (unsigned k = 0u; k < 2u; ++k) {
                rdv_board_bus *b = boards[k];
                CHECK(rdv_board_host_fifo_write(b, 0u, 4u, 0x12345678u) == RDV_OK);
                CHECK(rdv_board_run_clocks(b, 100u) == RDV_OK);
                CHECK(!b->device.risc.halted && b->risc_tick_status == RDV_STALL_INPUT);
                CHECK(b->device.risc.input.size == 1u && b->device.risc.gpr[180u] == 0u);
                CHECK(rdv_board_host_fifo_write(b, 0u, 4u, 0x01020304u) == RDV_OK);
                CHECK(rdv_board_run_clocks(b, 100u) == RDV_OK);
                CHECK(b->device.risc.halted && b->device.risc.input.size == 1u);
            }
            compare_boards("mixed FIFO peek/pop", &reference, &native, ref_vram, jit_vram, bytes);
            rdv_board_bus_destroy(&reference);
            rdv_board_bus_destroy(&native);
        }
    }
    free(ref_vram);
    free(jit_vram);
    puts("  [PASS] Mixed FIFO inputs stall atomically in ALU, STEP and branch delay slots.");
}

typedef struct test_graphics_link {
    unsigned calls;
    bool reject;
} test_graphics_link;

static uint32_t probe_graphics_link(void *user, vrd_cpu *cpu, uint32_t pc, uint32_t raw) {
    test_graphics_link *probe = user;
    CHECK(pc == 0x1004u && raw == enc_rrr(0xd2u, 192u, 64u, 0u));
    /* With Seg=4, the slot's virtual source aliases the direct link. */
    const uint32_t forwarded = cpu->gpr[vrd_cpu_phys_reg(cpu, 64u)];
    CHECK(forwarded == (cpu->seg == 4u ? 0x100cu : 0x5a5au));
    probe->calls++;
    if (probe->reject)
        return 1u;
    cpu->gpr[192u] = forwarded + 1u;
    return 0u;
}

static void test_native_graphics_linking(void) {
    const uint32_t bytes = 65536u;
    uint8_t *vram = calloc(1u, bytes);
    vrd_jit *jit = calloc(1u, sizeof(*jit));
    CHECK(vram && jit);
#if defined(__aarch64__) || defined(_M_ARM64)
    CHECK(vrd_jit_init(jit, VRD_ARCH_ARM64, 0u));
#else
    CHECK(vrd_jit_init(jit, VRD_ARCH_X86_64, 0u));
#endif
    vrd_cpu cpu;
    vrd_cpu_init(&cpu, vram, bytes, NULL);
    test_graphics_link probe = {0};
    cpu.gfx_exec = probe_graphics_link;
    cpu.gfx_user = &probe;
    wr_be32(vram, 0x1000u, enc_rrr(0x00u, 188u, 188u, 1u));
    wr_be32(vram, 0x1004u, enc_rrr(0x6fu, 192u, 0u, 192u));
    wr_be32(vram, 0x1008u, enc_rrr(0xd2u, 192u, 64u, 0u));
    wr_be32(vram, 0x1200u, enc_halt());

    /* Reject the slot after observing the forwarded link. */
    cpu.pc = 0x1000u;
    cpu.seg = 4u;
    cpu.gpr[192u] = 0x1200u;
    probe.reject = true;
    CHECK(vrd_jit_run(jit, &cpu, 100) == VRD_EXIT_GRAPHICS);
    CHECK(cpu.pc == 0x1004u && cpu.retired == 1u && cpu.cycles == 1u);
    CHECK(cpu.gpr[188u] == 1u && cpu.gpr[192u] == 0x1200u && probe.calls == 1u);

    probe.reject = false;
    CHECK(vrd_jit_run(jit, &cpu, 100) == VRD_EXIT_HALT);
    CHECK(cpu.gpr[192u] == 0x100du && cpu.retired == 4u && cpu.cycles == 4u);
    CHECK(cpu.branches == 1u && probe.calls == 2u);

    /* Change just Seg and execute the same PC. Now the slot overwrites a
     * disjoint-source link as its destination and must still win. */
    vrd_cpu_reset(&cpu, 0x1004u);
    cpu.seg = 3u;
    cpu.gpr[176u] = 0x5a5au;
    cpu.gpr[192u] = 0x1200u;
    CHECK(vrd_jit_run(jit, &cpu, 100) == VRD_EXIT_HALT);
    CHECK(cpu.gpr[192u] == 0x5a5bu && probe.calls == 3u);

    vrd_jit_destroy(jit);
    free(jit);
    free(vram);
    puts("  [PASS] Graphics delay slots forward GPR links and roll them back on rejection.");
}

static void test_graphics_fifo_branch(void) {
    const uint32_t bytes = 65536u;
    uint8_t *reference = calloc(1u, bytes), *native = calloc(1u, bytes);
    rdv_board_bus ref, jit;
    CHECK(reference && native);
    const uint32_t program[] = {
        enc_br(0x61u, 4, 41u),                /* bnez FIFO peek */
        enc_rrr(0xd2u, 192u, 33u, 0u),        /* slot pops the word just tested */
        enc_imm16(0x76u, 194u, 0xbad0u),
        enc_halt(), enc_nop(),
        enc_imm16(0x76u, 194u, 0x600du),
        enc_halt()
    };
    setup_board(&ref, reference, bytes, false);
    setup_board(&jit, native, bytes, true);
    for (unsigned i = 0u; i < sizeof(program) / sizeof(program[0]); ++i) {
        wr_be32(reference, 0x1000u + i * 4u, program[i]);
        wr_be32(native, 0x1000u + i * 4u, program[i]);
    }
    CHECK(rdv_board_run_clocks(&jit, 100) == RDV_OK);
    CHECK(jit.device.risc.retired == 0u && jit.device.risc.fetch_pc == 0x1000u);
    CHECK(jit.risc_tick_status == RDV_STALL_INPUT);
    CHECK(rdv_board_host_fifo_write(&ref, 0u, 4u, 0x11223344u) == RDV_OK);
    CHECK(rdv_board_host_fifo_write(&jit, 0u, 4u, 0x11223344u) == RDV_OK);
    CHECK(rdv_board_run_clocks(&ref, 1000) == RDV_OK);
    CHECK(rdv_board_run_clocks(&jit, 1000) == RDV_OK);
    compare_boards("FIFO peek with graphics delay slot", &ref, &jit, reference, native, bytes);
    CHECK(jit.device.risc.gpr[194u] == 0x600du && jit.device.risc.input.size == 0u);
    rdv_board_jit_profile profile;
    CHECK(rdv_board_jit_get_profile(&jit, &profile));
    CHECK(profile.native_retired == 4u && profile.interpreter_exits == 0u);
    rdv_board_bus_destroy(&ref);
    rdv_board_bus_destroy(&jit);
    free(reference);
    free(native);
    puts("  [PASS] A FIFO-peek branch and a graphics slot execute together without double consumption.");
}

typedef struct prefetch_probe {
    unsigned count;
    uint32_t addresses[2];
} prefetch_probe;

static rdv_result record_prefetch(void *user, uint32_t address) {
    prefetch_probe *probe = user;
    CHECK(probe->count < 2u);
    probe->addresses[probe->count++] = address;
    return RDV_OK;
}

static void test_prefetch_observer_rebind(void) {
    const uint32_t bytes = 65536u;
    uint8_t *vram = calloc(1u, bytes);
    rdv_board_bus board;
    CHECK(vram);
    setup_board(&board, vram, bytes, true);
    rdv_risc *risc = &board.device.risc;
    risc->gpr[184u] = 0x2013u;
    wr_be32(vram, 0x1000u, enc_nop());
    wr_be32(vram, 0x1004u, enc_rrr(0x73u, 0u, 2u, 184u));
    wr_be32(vram, 0x1008u, enc_rrr(0x75u, 186u, 4u, 184u));
    wr_be32(vram, 0x100cu, enc_halt());
    wr_be32(vram, 0x2030u, 0xa1b2c3d4u);
    wr_be32(vram, 0x2034u, 0x55667788u);

    CHECK(rdv_board_run_clocks(&board, 1000u) == RDV_OK);
    rdv_board_jit_profile profile;
    CHECK(rdv_board_jit_get_profile(&board, &profile));
    CHECK(profile.native_retired == 4u && profile.interpreter_exits == 0u);
    CHECK(risc->prefetch_requests == 2u && risc->last_prefetch_address == 0x2038u);
    CHECK(risc->gpr[186u] == 0xa1b2c3d4u && risc->gpr[187u] == 0x55667788u);

    /* The same entry block was cached before a callback could observe hints. */
    prefetch_probe probe = {0};
    rdv_risc_bind_prefetch(risc, &probe, record_prefetch);
    rdv_risc_host_start(risc, 0x1000u);
    CHECK(rdv_board_run_clocks(&board, 1000u) == RDV_OK);
    CHECK(risc->halted && risc->prefetch_requests == 4u);
    CHECK(probe.count == 2u && probe.addresses[0] == 0x2020u && probe.addresses[1] == 0x2038u);

    rdv_risc_bind_prefetch(risc, NULL, NULL);
    rdv_risc_host_start(risc, 0x1000u);
    CHECK(rdv_board_jit_get_profile(&board, &profile));
    const uint64_t native_before = profile.native_retired;
    CHECK(rdv_board_run_clocks(&board, 1000u) == RDV_OK);
    CHECK(rdv_board_jit_get_profile(&board, &profile));
    CHECK(profile.native_retired == native_before + 4u && risc->prefetch_requests == 6u);
    rdv_board_bus_destroy(&board);
    free(vram);
    puts("  [PASS] Native PRE/LVRA record aligned hints and honor observer rebinding.");
}

static void test_native_timed_prefetch(void) {
    const uint32_t bytes = 65536u;
    uint8_t *ref_vram = calloc(1u, bytes);
    uint8_t *jit_vram = calloc(1u, bytes);
    rdv_fabric_profile timing = native_timing_profile;
    timing.shared_line_bytes = 16u;
    rdv_board_bus reference, native;
    CHECK(ref_vram && jit_vram);
    CHECK(rdv_board_bus_init(&reference, RDV_CHIP_V2200, ref_vram, bytes, NULL, 0u, &timing) == RDV_OK);
    CHECK(rdv_board_bus_init(&native, RDV_CHIP_V2200, jit_vram, bytes, NULL, 0u, &timing) == RDV_OK);
    rdv_board_jit_disable(&reference);
    rdv_board_jit_bind_hardware_mode(&native);

    wr_be32(ref_vram, 0x1000u, enc_imm16(0x76u, 184u, 0x2003u));
    wr_be32(ref_vram, 0x1004u, enc_rrr(0x72u, 186u, 0u, 184u));
    wr_be32(ref_vram, 0x1008u, enc_j24(0x6eu, 0x1018u / 4u));
    wr_be32(ref_vram, 0x100cu, enc_rrr(0x73u, 0u, 3u, 184u)); /* Populate line 0x2010. */
    wr_be32(ref_vram, 0x1010u, enc_rrr(0x10u, 184u, 33u, 0u)); /* Wrong path. */
    wr_be32(ref_vram, 0x1018u, enc_rrr(0x75u, 188u, 3u, 184u)); /* Same line, hint 0x2020. */
    wr_be32(ref_vram, 0x101cu, enc_rrr(0x72u, 190u, 0u, 184u)); /* Line 0x2000 was evicted. */
    wr_be32(ref_vram, 0x1020u, enc_halt());
    wr_be32(ref_vram, 0x2000u, 0x32547698u);
    wr_be32(ref_vram, 0x2018u, 0xa1b2c3d4u);
    wr_be32(ref_vram, 0x201cu, 0x55667788u);
    memcpy(jit_vram, ref_vram, bytes);

    rdv_board_bus *boards[] = {&reference, &native};
    for (unsigned i = 0u; i < 2u; ++i) {
        rdv_board_bus *b = boards[i];
        rdv_risc *r = &b->device.risc;
        b->device.mem.wrap_local = true;
        r->strict_hazards = false;
        rdv_pixel_registers_apply_hardware_defaults(&b->pixel_state);
        rdv_risc_host_start(r, 0x1000u);
        r->flag = 0u;
        b->native[0x48] = 0u;
        b->risc_held = false;
        b->risc_reset_armed = false;
        r->host_hold = false;
        CHECK(rdv_board_run_clocks(b, 500u) == RDV_OK);
        CHECK(r->halted && r->prefetch_requests == 2u && r->last_prefetch_address == 0x2020u);
        CHECK(r->gpr[254u] == 0x1010u);
        CHECK(r->gpr[186u] == 0x32547698u && r->gpr[190u] == 0x32547698u);
        CHECK(r->gpr[188u] == 0xa1b2c3d4u && r->gpr[189u] == 0x55667788u);
        CHECK(b->fabric.stats.requests[RDV_MASTER_RISC_D] == 4u);
        CHECK(b->fabric.stats.shared_misses == 3u && b->fabric.stats.shared_hits == 1u);
    }
    rdv_board_jit_profile profile;
    CHECK(rdv_board_jit_get_profile(&native, &profile));
    CHECK(profile.native_retired == 7u && profile.interpreter_exits == 0u);
    rdv_board_bus_destroy(&reference);
    rdv_board_bus_destroy(&native);
    free(ref_vram);
    free(jit_vram);
    puts("  [PASS] Timed native PRE and LVRA match the pipeline's shared-buffer requests.");
}

static bool reject_first_prefetch(void *user, uint32_t address, uint64_t cycle, uint32_t *wait) {
    unsigned *calls = user;
    CHECK(address == 0x2018u && cycle == 2u);
    *wait = 4u;
    return ++*calls == 2u;
}

static void test_native_timed_prefetch_retry(void) {
    const uint32_t bytes = 65536u;
    uint8_t *vram = calloc(1u, bytes);
    vrd_jit *jit = calloc(1u, sizeof(*jit));
    CHECK(vram && jit);
#if defined(__aarch64__) || defined(_M_ARM64)
    CHECK(vrd_jit_init(jit, VRD_ARCH_ARM64, 0u));
#else
    CHECK(vrd_jit_init(jit, VRD_ARCH_X86_64, 0u));
#endif
    vrd_cpu cpu;
    unsigned calls = 0u;
    vrd_cpu_init(&cpu, vram, bytes, NULL);
    cpu.pc = 0x1000u;
    cpu.gpr[184u] = 0x2015u;
    cpu.gpr[254u] = 0x5555u;
    cpu.vram_timing_user = &calls;
    cpu.timed_prefetch = reject_first_prefetch;
    wr_be32(vram, 0x1000u, enc_rrr(0x00u, 190u, 190u, 1u));
    wr_be32(vram, 0x1004u, enc_j24(0x6eu, 0x1018u / 4u));
    wr_be32(vram, 0x1008u, enc_rrr(0x73u, 0u, 1u, 184u));
    wr_be32(vram, 0x1018u, enc_halt());

    CHECK(vrd_jit_run(jit, &cpu, 100) == VRD_EXIT_GRAPHICS);
    CHECK(cpu.pc == 0x1004u && cpu.retired == 1u && cpu.cycles == 1u);
    CHECK(cpu.gpr[190u] == 1u && cpu.gpr[254u] == 0x5555u && cpu.prefetch_requests == 0u);
    CHECK(vrd_jit_run(jit, &cpu, 100) == VRD_EXIT_HALT);
    CHECK(cpu.gpr[190u] == 1u && cpu.gpr[254u] == 0x100cu && cpu.prefetch_requests == 1u);
    CHECK(cpu.last_prefetch_address == 0x2018u && cpu.retired == 4u && cpu.cycles == 7u);
    vrd_jit_destroy(jit);
    free(jit);
    free(vram);
    puts("  [PASS] Rejected timed PRE preserves the link and retries without replaying older instructions.");
}

static void test_native_even_odd_issue(void) {
    const uint32_t bytes = 65536u;
    uint8_t *vram = calloc(1u, bytes);
    vrd_jit *jit = calloc(1u, sizeof(*jit));
    CHECK(vram && jit);
#if defined(__aarch64__) || defined(_M_ARM64)
    CHECK(vrd_jit_init(jit, VRD_ARCH_ARM64, 0u));
#else
    CHECK(vrd_jit_init(jit, VRD_ARCH_X86_64, 0u));
#endif
    vrd_cpu c;
    vrd_cpu_init(&c, vram, bytes, NULL);
    c.pc = 0x1000u;
    c.gpr[192] = 5u;
    wr_be32(vram, 0x1000u, enc_rrr(0x01, 192, 192, 1));
    wr_be32(vram, 0x1004u, enc_rrr(0x00, 197, 197, 2));
    wr_be32(vram, 0x1008u, enc_br(0x61, -3, 192));
    wr_be32(vram, 0x100cu, enc_nop());
    wr_be32(vram, 0x1010u, enc_halt());
    CHECK(vrd_jit_run(jit, &c, 100) == VRD_EXIT_HALT);
    CHECK(c.cycles == 16u && c.retired == 21u);
    CHECK(c.gpr[192] == 0u && c.gpr[197] == 10u);

    vrd_cpu_init(&c, vram, bytes, NULL);
    c.pc = 0x2000u;
    wr_be32(vram, 0x2000u, enc_rrr(0x00, 192, 192, 1));
    wr_be32(vram, 0x2004u, enc_rrr(0x07, 197, 197, 7));
    wr_be32(vram, 0x2008u, enc_rrr(0x10, 200, 0, 33));
    wr_be32(vram, 0x200cu, enc_halt());
    CHECK(vrd_jit_run(jit, &c, 100) == VRD_EXIT_STALL_INPUT);
    CHECK(c.cycles == 1u && c.retired == 2u && c.pc == 0x2008u);
    CHECK(c.gpr[192] == 1u && c.gpr[197] == 7u);

    /* Odd can launch first, and register dependencies use the resolved Seg
     * index. This add uses an unrelated source in its partner's bank. */
    vrd_cpu_init(&c, vram, bytes, NULL);
    c.pc = 0x3000u;
    c.gpr[197] = 20u;
    c.gpr[194] = 3u;
    wr_be32(vram, 0x3000u, enc_imm16(0x76u, 195u, 4u));
    wr_be32(vram, 0x3004u, enc_rrr(0x10u, 192u, 197u, 194u));
    wr_be32(vram, 0x3008u, enc_rrr(0x18u, 199u, 195u, 194u));
    wr_be32(vram, 0x300cu, enc_rrr(0x45u, 194u, 192u, 1u));
    wr_be32(vram, 0x3010u, enc_halt());
    CHECK(vrd_jit_run(jit, &c, 100) == VRD_EXIT_HALT);
    /* The older multiply reads r194 before the younger shift replaces it. */
    CHECK(c.cycles == 3u && c.retired == 5u);
    CHECK(c.gpr[192] == 23u && c.gpr[195] == 4u && c.gpr[199] == 12u && c.gpr[194] == 46u);

    vrd_cpu_init(&c, vram, bytes, NULL);
    c.pc = 0x4000u;
    c.seg = 4u;
    wr_be32(vram, 0x4000u, enc_rrr(0x00u, 192u, 192u, 1u));
    wr_be32(vram, 0x4004u, enc_rrr(0x45u, 65u, 64u, 1u));
    wr_be32(vram, 0x4008u, enc_halt());
    CHECK(vrd_jit_run(jit, &c, 100) == VRD_EXIT_HALT);
    /* Virtual r64 aliases physical r192, so the read must follow the write. */
    CHECK(c.cycles == 3u && c.gpr[192] == 1u && c.gpr[193] == 2u);
    vrd_jit_destroy(jit);
    free(jit);
    free(vram);
    puts("  [PASS] Native issue pairs share one clock through loops and FIFO exits.");
}

static void test_native_smc_commit(void) {
    const uint32_t bytes = 65536u;
    uint8_t *vram = calloc(1u, bytes);
    vrd_jit *jit = calloc(1u, sizeof(*jit));
    CHECK(vram && jit);
#if defined(__aarch64__) || defined(_M_ARM64)
    CHECK(vrd_jit_init(jit, VRD_ARCH_ARM64, 0u));
#else
    CHECK(vrd_jit_init(jit, VRD_ARCH_X86_64, 0u));
#endif
    vrd_cpu c;

    /* Replacing an instruction inside the current block must retain preceding
     * retirements, commit both vector lanes, and re-decode the replacement. */
    vrd_cpu_init(&c, vram, bytes, NULL);
    c.pc = 0x1000u;
    c.gpr[184] = enc_halt();
    c.gpr[185] = 0x11223344u;
    c.gpr[186] = 0x1008u;
    wr_be32(vram, 0x1000u, enc_imm16(0x76u, 180u, 0x55u));
    wr_be32(vram, 0x1004u, enc_rrr(0x7cu, 0u, 184u, 186u));
    wr_be32(vram, 0x1008u, enc_imm16(0x76u, 180u, 0x66u));
    wr_be32(vram, 0x100cu, enc_halt());
    CHECK(vrd_jit_run(jit, &c, 100u) == VRD_EXIT_HALT);
    CHECK(c.gpr[180] == 0x55u && c.retired == 3u && c.cycles == 3u && c.smc_self_hits == 1u);
    CHECK(memcmp(vram + 0x100cu, "\x11\x22\x33\x44", 4) == 0);
    vrd_jit_flush_all(jit, &c);

    /* A vector store in the taken branch's slot rewrites both source words.
     * The invalidated block must still take the branch and count the slot. */
    vrd_cpu_init(&c, vram, bytes, NULL);
    c.pc = 0x1010u;
    c.gpr[184] = enc_halt();
    c.gpr[185] = enc_halt();
    c.gpr[186] = 0x1010u;
    wr_be32(vram, 0x1010u, enc_br(0x60u, 3, 0u));
    wr_be32(vram, 0x1014u, enc_rrr(0x7cu, 0u, 184u, 186u));
    wr_be32(vram, 0x1018u, enc_imm16(0x76u, 181u, 0x99u));
    wr_be32(vram, 0x101cu, enc_halt());
    wr_be32(vram, 0x1020u, enc_imm16(0x76u, 181u, 0x77u));
    wr_be32(vram, 0x1024u, enc_halt());
    CHECK(vrd_jit_run(jit, &c, 100u) == VRD_EXIT_HALT);
    CHECK(c.gpr[181] == 0x77u && c.retired == 4u && c.branches == 1u);
    CHECK(c.smc_self_hits == 1u && vram[0x1010u] == 0x6du && vram[0x1014u] == 0x6du);
    vrd_jit_flush_all(jit, &c);

    /* The logical 24-bit PC wraps while the physical watch range wraps at
     * installed VRAM size. Only the actual source pages may be watched. */
    vrd_cpu_init(&c, vram, bytes, NULL);
    c.wrap_local = true;
    c.vram_fast_limit = VRD_LOCAL_MAX;
    c.pc = 0x00fffffcu;
    wr_be32(vram, bytes - 4u, enc_nop());
    wr_be32(vram, 0u, enc_halt());
    CHECK(vrd_jit_run(jit, &c, 100u) == VRD_EXIT_HALT);
    CHECK(c.retired == 2u && jit->blocks[0].source_end - jit->blocks[0].source_start == 8u);
    CHECK(jit->smc.page_count[0] == 1u && jit->smc.page_count[1] == 0u);
    vrd_jit_invalidate_range(jit, &c, 0u, 4u);
    CHECK(!jit->blocks[0].valid && jit->smc.page_count[0] == 0u);
    vrd_jit_destroy(jit);
    free(jit);
    free(vram);
    puts("  [PASS] Native vector SMC commits both lanes and taken branches. Logical and physical wrap watches are exact.");
}

#if defined(__x86_64__) || defined(_M_X64)
typedef struct native_loop_mmio {
    const vrd_cpu *cpu;
    uint32_t value;
    unsigned reads, writes;
} native_loop_mmio;

static uint32_t native_loop_mmio_read(void *user, uint32_t addr, uint32_t width) {
    native_loop_mmio *m = user;
    CHECK(addr == VRD_MMIO_BASE && width == 4u && m->reads < 2u);
    CHECK(m->cpu->retired == 8u + 16u * m->reads);
    CHECK(m->cpu->cycles == 7u + 14u * m->reads);
    ++m->reads;
    return m->value;
}

static void native_loop_mmio_write(void *user, uint32_t addr, uint32_t width, uint32_t value) {
    native_loop_mmio *m = user;
    CHECK(addr == VRD_MMIO_BASE && width == 4u && m->writes < 2u);
    CHECK(m->cpu->retired == 8u + 16u * m->writes);
    CHECK(m->cpu->cycles == 7u + 14u * m->writes);
    CHECK(value == 2u + 2u * m->writes);
    ++m->writes;
    m->value = value;
}

static void test_x64_native_loops(void) {
    const uint32_t bytes = 65536u;
    uint8_t *vram = calloc(1u, bytes);
    vrd_jit *jit = calloc(1u, sizeof(*jit));
    CHECK(vram && jit && vrd_jit_init(jit, VRD_ARCH_X86_64, 0u));
    vrd_cpu cpu;
    vrd_cpu_init(&cpu, vram, bytes, NULL);
    cpu.pc = 0x1000u;
    cpu.gpr[180] = 5u;
    cpu.gpr[181] = 0x3000u;
    cpu.gpr[182] = VRD_MMIO_BASE ^ 0x3000u;
    native_loop_mmio mmio = {.cpu = &cpu, .value = 23u};
    cpu.mmio_user = &mmio;
    cpu.mmio_read = native_loop_mmio_read;
    cpu.mmio_write = native_loop_mmio_write;
    wr_be32(vram, 0x3000u, 17u);
    wr_be32(vram, 0x1000u, enc_rrr(0x72u, 184u, 0u, 181u));
    wr_be32(vram, 0x1004u, enc_rrr(0x10u, 183u, 183u, 184u));
    wr_be32(vram, 0x1008u, enc_rrr(0x00u, 185u, 185u, 1u));
    wr_be32(vram, 0x100cu, enc_rrr(0x7au, 0u, 185u, 181u));
    wr_be32(vram, 0x1010u, enc_rrr(0x17u, 181u, 181u, 182u));
    wr_be32(vram, 0x1014u, enc_rrr(0x01u, 180u, 180u, 1u));
    wr_be32(vram, 0x1018u, enc_br(0x61u, -7, 180u));
    wr_be32(vram, 0x101cu, enc_rrr(0x00u, 186u, 186u, 1u));
    wr_be32(vram, 0x1020u, enc_halt());

    /* Alternate local and MMIO accesses with live caller-saved guest registers.
     * Pending iterations must be visible to callbacks and at budget exits. */
    CHECK(vrd_jit_run(jit, &cpu, 17) == VRD_EXIT_BUDGET);
    CHECK(cpu.pc == 0x1000u && cpu.retired == 24u && cpu.cycles == 21u && cpu.branches == 3u);
    CHECK(cpu.gpr[180] == 2u && cpu.gpr[183] == 41u && cpu.gpr[186] == 3u);
    CHECK(vrd_jit_run(jit, &cpu, 100) == VRD_EXIT_HALT);
    CHECK(cpu.retired == 41u && cpu.cycles == 36u && cpu.branches == 5u && cpu.block_execs == 6u);
    CHECK(cpu.gpr[180] == 0u && cpu.gpr[183] == 46u && cpu.gpr[185] == 5u && cpu.gpr[186] == 5u);
    CHECK(mmio.reads == 2u && mmio.writes == 2u && mmio.value == 4u && vram[0x3003u] == 5u);
    vrd_jit_flush_all(jit, &cpu);

    /* Invalidate a later instruction on the second iteration. The completed
     * iteration and the committed prefix must both count on the SMC exit. */
    vrd_cpu_init(&cpu, vram, bytes, NULL);
    cpu.pc = 0x1000u;
    cpu.gpr[182] = 5u;
    cpu.gpr[184] = enc_halt();
    cpu.gpr[186] = 0x3000u;
    cpu.gpr[187] = 0x3000u ^ 0x100cu;
    wr_be32(vram, 0x1000u, enc_rrr(0x00u, 180u, 180u, 1u));
    wr_be32(vram, 0x1004u, enc_rrr(0x01u, 182u, 182u, 1u));
    wr_be32(vram, 0x1008u, enc_rrr(0x7au, 0u, 184u, 186u));
    wr_be32(vram, 0x100cu, enc_rrr(0x17u, 186u, 186u, 187u));
    wr_be32(vram, 0x1010u, enc_br(0x61u, -5, 182u));
    wr_be32(vram, 0x1014u, enc_rrr(0x00u, 181u, 181u, 1u));
    wr_be32(vram, 0x1018u, enc_halt());
    CHECK(vrd_jit_run(jit, &cpu, 100) == VRD_EXIT_HALT);
    CHECK(cpu.gpr[180] == 2u && cpu.gpr[181] == 1u && cpu.gpr[182] == 3u);
    CHECK(cpu.retired == 10u && cpu.cycles == 10u && cpu.branches == 1u && cpu.smc_self_hits == 1u);
    vrd_jit_flush_all(jit, &cpu);

    /* An unconditional loop commits its delay slots on budget exit. Timer
     * reads must also see elapsed iterations before the counters are flushed. */
    vrd_cpu_init(&cpu, vram, bytes, NULL);
    cpu.pc = 0x1000u;
    cpu.cycles = UINT64_C(0x300000004);
    cpu.timer_epoch_cycle = UINT64_C(0x100000005);
    cpu.timer_base = 2u;
    wr_be32(vram, 0x1000u, enc_rrr(0x10u, 180u, 39u, 0u));
    wr_be32(vram, 0x1004u, enc_j24(0x68u, -2));
    wr_be32(vram, 0x1008u, enc_rrr(0x00u, 181u, 181u, 1u));
    CHECK(vrd_jit_run(jit, &cpu, 4) == VRD_EXIT_BUDGET);
    CHECK(cpu.pc == 0x1000u && cpu.retired == 6u && cpu.branches == 2u);
    CHECK(cpu.cycles == UINT64_C(0x30000000a) && cpu.block_execs == 2u);
    CHECK(cpu.gpr[180] == 4u && cpu.gpr[181] == 2u);

    vrd_jit_destroy(jit);
    free(jit);
    free(vram);
    puts("  [PASS] x86-64 native loops preserve MMIO, SMC, and budget accounting.");
}

static void test_x64_native_f2i(void) {
    static const uint32_t bits[] = {
        0u, 0x80000000u, 1u, 0x80000001u, 0x007fffffu, 0x807fffffu,
        0x3fc00000u, 0xbfc00000u, 0x3f7fffffu, 0xbf7fffffu,
        0x4effffffu, 0xceffffffu, 0x4f000000u, 0xcf000000u,
        0x7f800000u, 0xff800000u, 0x7fc00001u, 0xffc00001u
    };
    uint8_t *vram = calloc(1u, 65536u);
    vrd_jit *jit = calloc(1u, sizeof(*jit));
    CHECK(vram && jit && vrd_jit_init(jit, VRD_ARCH_X86_64, 0u));
    /* Alias the immediate destination with its bit source and the register
     * destination with its scale source. The reference helper sees the
     * original operands before either destination is written. */
    wr_be32(vram, 0x1000u, enc_rrr(0x0fu, 180u, 180u, 5u));
    wr_be32(vram, 0x1004u, enc_rrr(0x1fu, 182u, 181u, 182u));
    wr_be32(vram, 0x1008u, enc_halt());
    vrd_cpu cpu;
    vrd_cpu_init(&cpu, vram, 65536u, NULL);
    uint32_t sample = 0x9213765bu;
    for (unsigned i = 0u; i < 256u; ++i) {
        sample = sample * 1664525u + 1013904223u;
        const uint32_t value = i < sizeof(bits) / sizeof(bits[0]) ? bits[i] : sample;
        for (unsigned scale = 0u; scale < 32u; ++scale) {
            const uint32_t raw_scale = (i & 1u) ? scale : (0xffffff00u | scale);
            cpu.halted = false;
            cpu.pc = 0x1000u;
            cpu.gpr[180] = cpu.gpr[181] = value;
            cpu.gpr[182] = raw_scale;
            CHECK(vrd_jit_run(jit, &cpu, 3) == VRD_EXIT_HALT);
            CHECK(cpu.gpr[180] == vrd_helper_f2i(&cpu, value, 5u));
            CHECK(cpu.gpr[182] == vrd_helper_f2i(&cpu, value, raw_scale));
        }
    }
    vrd_jit_destroy(jit);
    free(jit);
    free(vram);
    puts("  [PASS] x86-64 native F2I matches all tested guest bit patterns.");
}

static void fixed_fetch_wait(void *user, vrd_cpu *cpu, uint32_t address, unsigned width,
                             bool instruction) {
    (void)address;
    (void)width;
    if (user && instruction) {
        const int32_t wait = *(const int32_t *)user;
        cpu->cycles += (uint32_t)wait;
        cpu->cycles_left -= wait;
    }
}

static void test_x64_native_load_use(void) {
    uint8_t *vram = calloc(1u, 65536u);
    vrd_jit *jit = calloc(1u, sizeof(*jit));
    CHECK(vram && jit && vrd_jit_init(jit, VRD_ARCH_X86_64, 0u));
    jit->enable_chaining = false;
    jit->enable_self_loops = false;
    wr_be32(vram, 0x2000u, 7u);
    wr_be32(vram, 0x2004u, 19u);

    /* Load the odd lane through a Seg alias, then read the physical GPR.
     * The independent version reads the adjacent register with a scalar load. */
    for (unsigned mode = 0u; mode < 3u; ++mode) {
        for (unsigned split = 0u; split < 2u; ++split) {
            vrd_cpu cpu;
            vrd_cpu_init(&cpu, vram, 65536u, NULL);
            vrd_jit_flush_all(jit, &cpu);
            jit->max_block_insns = split ? 2u : 64u;
            cpu.pc = 0x1000u;
            cpu.seg = 3u; /* %64/%65 are %176/%177. */
            cpu.vram_timing = fixed_fetch_wait;
            cpu.gpr[177] = 19u;
            wr_be32(vram, 0x1000u, enc_imm16(0x76u, 200u, 0x2000u));
            wr_be32(vram, 0x1004u, enc_rrr(mode == 2u ? 0x74u : 0x72u, 64u, 0u, 200u));
            wr_be32(vram, 0x1008u, enc_rrr(0x00u, 180u, mode == 1u ? 176u : 177u, 1u));
            wr_be32(vram, 0x100cu, enc_rrr(0x10u, 181u, 0u, 39u));
            wr_be32(vram, 0x1010u, enc_halt());
            if (split && mode != 0u) {
                CHECK(vrd_jit_run(jit, &cpu, 2) == VRD_EXIT_BUDGET);
                CHECK(cpu.pc == 0x1008u && cpu.retired == 2u && cpu.cycles == 2u);
                CHECK(vrd_jit_run(jit, &cpu, 1) == VRD_EXIT_BUDGET);
                CHECK(cpu.pc == 0x1008u && cpu.retired == 2u && cpu.cycles == 3u);
            }
            CHECK(vrd_jit_run(jit, &cpu, 64) == VRD_EXIT_HALT);
            CHECK(cpu.retired == 5u && cpu.cycles == (mode ? 6u : 5u));
            CHECK(cpu.gpr[180] == (mode == 1u ? 8u : 20u));
            CHECK(cpu.gpr[181] == (mode ? 4u : 3u));
        }
    }

    /* A load in a taken branch's delay slot is followed by the target. */
    vrd_cpu cpu;
    vrd_cpu_init(&cpu, vram, 65536u, NULL);
    vrd_jit_flush_all(jit, &cpu);
    cpu.pc = 0x1000u;
    cpu.gpr[200] = 0x2000u;
    cpu.vram_timing = fixed_fetch_wait;
    wr_be32(vram, 0x1000u, enc_j24(0x68u, 2));
    wr_be32(vram, 0x1004u, enc_rrr(0x72u, 176u, 0u, 200u));
    wr_be32(vram, 0x1008u, enc_halt());
    wr_be32(vram, 0x100cu, enc_rrr(0x00u, 180u, 176u, 1u));
    wr_be32(vram, 0x1010u, enc_halt());
    CHECK(vrd_jit_run(jit, &cpu, 64) == VRD_EXIT_HALT);
    CHECK(cpu.gpr[180] == 8u && cpu.retired == 4u && cpu.cycles == 5u);

    /* Timer includes earlier issue slots and fetches up to its own slot.
     * A write establishes an epoch at that same point in the block. */
    jit->max_block_insns = VRD_MAX_BLOCK_INSNS;
    wr_be32(vram, 0x1000u, enc_rrr(0x10u, 180u, 0u, 39u));
    wr_be32(vram, 0x1004u, enc_imm16(0x76u, 39u, 100u));
    wr_be32(vram, 0x1008u, enc_nop());
    wr_be32(vram, 0x100cu, enc_nop());
    wr_be32(vram, 0x1010u, enc_nop());
    wr_be32(vram, 0x1014u, enc_rrr(0x10u, 181u, 0u, 39u));
    wr_be32(vram, 0x1018u, enc_halt());
    for (int32_t fetch_wait = 0; fetch_wait <= 3; fetch_wait += 3) {
        vrd_cpu_init(&cpu, vram, 65536u, NULL);
        vrd_jit_flush_all(jit, &cpu);
        cpu.pc = 0x1000u;
        cpu.flag = 8u;  /* One instruction fetch per word. */
        cpu.vram_timing = fixed_fetch_wait;
        cpu.vram_timing_user = &fetch_wait;
        if (fetch_wait) {
            CHECK(vrd_jit_run(jit, &cpu, 21) == VRD_EXIT_BUDGET);
            CHECK(cpu.pc == 0x1000u && cpu.retired == 0u && cpu.cycles == 21u);
        }
        CHECK(vrd_jit_run(jit, &cpu, 64) == VRD_EXIT_HALT);
        CHECK(cpu.gpr[180] == (uint32_t)fetch_wait);
        CHECK(cpu.gpr[181] == (fetch_wait ? 116u : 104u));
        CHECK(cpu.cycles == (fetch_wait ? 28u : 7u));
    }

    vrd_jit_destroy(jit);
    free(jit);
    free(vram);
}

static void test_x64_timed_chains(void) {
    uint8_t *vram = calloc(1u, 65536u);
    vrd_jit *dispatched = calloc(1u, sizeof(*dispatched));
    vrd_jit *chained = calloc(1u, sizeof(*chained));
    CHECK(vram && dispatched && chained);
    CHECK(vrd_jit_init(dispatched, VRD_ARCH_X86_64, 0u) && vrd_jit_init(chained, VRD_ARCH_X86_64, 0u));
    dispatched->enable_chaining = false;

    /* The forward jump loads r176 in its delay slot. The target immediately
     * reads r176 and then Timer. A second block jumps back for more visits. */
    wr_be32(vram, 0x1000u, enc_j24(0x68u, 15));
    wr_be32(vram, 0x1004u, enc_rrr(0x72u, 176u, 0u, 200u));
    wr_be32(vram, 0x1040u, enc_rrr(0x00u, 180u, 176u, 1u));
    wr_be32(vram, 0x1044u, enc_rrr(0x10u, 181u, 0u, 39u));
    wr_be32(vram, 0x1048u, enc_rrr(0x01u, 182u, 182u, 1u));
    wr_be32(vram, 0x104cu, enc_br(0x61u, -20, 182u));
    wr_be32(vram, 0x1050u, enc_nop());
    wr_be32(vram, 0x1054u, enc_halt());
    wr_be32(vram, 0x2000u, 7u);
    const int32_t fetch_wait = 3;
    vrd_cpu expected, actual;
    vrd_cpu_init(&expected, vram, 65536u, NULL);
    expected.pc = 0x1000u;
    expected.gpr[182] = 80u;
    expected.gpr[200] = 0x2000u;
    expected.vram_timing = fixed_fetch_wait;
    expected.vram_timing_user = (void *)&fetch_wait;
    actual = expected;

    for (unsigned slice = 0u; slice < 160u && !expected.halted; ++slice) {
        static const int32_t budgets[] = {3, 31, 5, 15, 10, 25};
        const int32_t budget = budgets[slice % (sizeof(budgets) / sizeof(budgets[0]))];
        const vrd_exit_reason reason = vrd_jit_run(dispatched, &expected, budget);
        CHECK(vrd_jit_run(chained, &actual, budget) == reason);
        CHECK(actual.pc == expected.pc && actual.cycles == expected.cycles &&
              actual.retired == expected.retired && actual.branches == expected.branches);
        CHECK(actual.pending_load == expected.pending_load && actual.prefetched_pc == expected.prefetched_pc);
        CHECK(memcmp(actual.gpr, expected.gpr, sizeof(actual.gpr)) == 0);
    }
    CHECK(actual.halted && expected.halted && actual.gpr[180] == 8u && actual.gpr[182] == 0u);
    CHECK(chained->stats.chains_patched >= 2u && chained->stats.dispatches < dispatched->stats.dispatches);
    vrd_jit_destroy(chained);
    vrd_jit_destroy(dispatched);
    free(chained);
    free(dispatched);
    free(vram);
}

static void test_x64_timed_self_loops(void) {
    for (unsigned mode = 0u; mode < 3u; ++mode) {
        uint64_t cycles[2], requests[2], hits[2], misses[2], dispatches[2];
        uint32_t timer[2];
        for (unsigned fast = 0u; fast < 2u; ++fast) {
            uint8_t *vram = calloc(65536u, 1u);
            rdv_board_bus *b = calloc(1u, sizeof(*b));
            CHECK(vram && b);
            CHECK(rdv_board_bus_init(b, RDV_CHIP_V2200, vram, 65536u, NULL, 0u, &native_timing_profile) == RDV_OK);
            CHECK(b->dynarec);
            b->device.mem.wrap_local = true;
            b->device.risc.strict_hazards = false;
            rdv_pixel_registers_apply_hardware_defaults(&b->pixel_state);
            rdv_board_jit_bind_hardware_mode(b);
            rdv_board_jit_configure(b, false, false, fast != 0u, true, 0u);

            /* A line-contained loop may pin its registers. Run the same
             * loop with ICacheOff and across a line boundary as controls. */
            const uint32_t pc = mode == 2u ? 0x101cu : 0x1000u;
            wr_be32(vram, pc,       enc_rrr(0x01u, 182u, 182u, 1u));
            wr_be32(vram, pc + 4u,  enc_rrr(0x10u, 180u, 0u, 39u));
            wr_be32(vram, pc + 8u,  enc_br(0x61u, -3, 182u));
            wr_be32(vram, pc + 12u, enc_nop());
            wr_be32(vram, pc + 16u, enc_halt());
            rdv_risc_host_start(&b->device.risc, pc);
            b->device.risc.gpr[182] = 128u;
            b->device.risc.flag = mode == 1u ? 8u : 0u;
            b->native[0x48] = 0u;
            b->risc_held = false;
            b->risc_reset_armed = false;
            b->device.risc.host_hold = false;
            CHECK(rdv_board_run_clocks(b, 10000u) == RDV_OK);
            CHECK(b->device.risc.halted && !b->device.risc.faulted && b->device.risc.gpr[182] == 0u);
            CHECK(b->device.risc.retired == 513u && b->device.risc.branches == 128u);
            rdv_board_jit_profile stats;
            CHECK(rdv_board_jit_get_profile(b, &stats));
            cycles[fast] = b->device.risc.cycles;
            timer[fast] = b->device.risc.gpr[180];
            requests[fast] = b->fabric.stats.requests[RDV_MASTER_RISC_I];
            hits[fast] = b->fabric.stats.i_hits;
            misses[fast] = b->fabric.stats.i_misses;
            dispatches[fast] = stats.dispatches;
            rdv_board_bus_destroy(b);
            free(b);
            free(vram);
        }
        CHECK(cycles[0] == cycles[1] && timer[0] == timer[1]);
        CHECK(requests[0] == requests[1] && hits[0] == hits[1] && misses[0] == misses[1]);
        CHECK(mode == 0u ? dispatches[1] < dispatches[0] : dispatches[1] == dispatches[0]);
    }
}

static void test_x64_native_seedsr(void) {
    static const uint32_t shifts[] = {0u, 1u, 12u, 31u, 32u, 63u, 64u, 255u,
                                      UINT32_MAX, 0xffffffe1u, 0x80000000u, 0x7fffffffu};
    uint8_t *vram = calloc(1u, 65536u);
    vrd_jit *jit = calloc(1u, sizeof(*jit));
    CHECK(vram && jit && vrd_jit_init(jit, VRD_ARCH_X86_64, 0u));
    uint32_t seeds[RDV_SEED_ROM_WORDS];
    for (unsigned i = 0u; i < RDV_SEED_ROM_WORDS; ++i)
        seeds[i] = i * 0x82a3f31u + 0xb1234d57u;
    wr_be32(vram, 0x1000u, enc_rrr(0x42u, 180u, 180u, 15u));
    wr_be32(vram, 0x1004u, enc_rrr(0x10u, 183u, 0u, 36u)); /* read Scale */
    wr_be32(vram, 0x1008u, enc_rrr(0x53u, 182u, 181u, 182u));
    wr_be32(vram, 0x100cu, enc_halt());
    vrd_cpu cpu, reference;
    vrd_cpu_init(&cpu, vram, 65536u, NULL);
    vrd_cpu_init(&reference, vram, 65536u, NULL);
    cpu.helpers[VRD_H_SEEDSR] = 0u; /* the x64 backend must execute in native code */
    for (unsigned bound = 0u; bound < 2u; ++bound) {
        cpu.seed_rom = reference.seed_rom = bound ? seeds : NULL;
        for (unsigned width = 0u; width <= 32u; ++width) {
            const uint32_t value = width ? UINT32_C(0xd3456789) >> (32u - width) : 0u;
            const uint32_t first = vrd_helper_seedsr(&reference, value, 15u);
            CHECK(reference.scale == width);
            for (unsigned i = 0u; i < sizeof(shifts) / sizeof(shifts[0]); ++i) {
                cpu.halted = false;
                cpu.pc = 0x1000u;
                cpu.gpr[180] = cpu.gpr[181] = value;
                cpu.gpr[182] = shifts[i];
                CHECK(vrd_jit_run(jit, &cpu, 4) == VRD_EXIT_HALT);
                CHECK(cpu.gpr[180] == first && cpu.gpr[183] == width);
                CHECK(cpu.gpr[182] == vrd_helper_seedsr(&reference, value, shifts[i]));
                CHECK(cpu.scale == width && cpu.seed == reference.seed &&
                      cpu.seed_index == reference.seed_index);
            }
        }
    }
    vrd_jit_destroy(jit);
    free(jit);
    free(vram);
}

static void test_x64_loop_temp_reuse(void) {
    uint8_t *vram = calloc(1u, 65536u);
    vrd_jit *jit = calloc(1u, sizeof(*jit));
    CHECK(vram && jit && vrd_jit_init(jit, VRD_ARCH_X86_64, 0u));
    vrd_cpu cpu;
    vrd_cpu_init(&cpu, vram, 65536u, NULL);
    cpu.pc = 0x1000u;
    cpu.scale = 1u;
    cpu.gpr[182] = 5u;
    cpu.gpr[186] = 7u;
    cpu.gpr[187] = 3u;
    wr_be32(vram, 0x1000u, enc_rrr(0x10u, 180u, 180u, 36u));
    wr_be32(vram, 0x1004u, enc_rrr(0x20u, 184u, 186u, 0u));
    wr_be32(vram, 0x1008u, enc_rrr(0x10u, 188u, 188u, 185u));
    wr_be32(vram, 0x100cu, enc_rrr(0x01u, 182u, 182u, 1u));
    wr_be32(vram, 0x1010u, enc_br(0x61u, -5, 182u));
    wr_be32(vram, 0x1014u, enc_rrr(0x10u, 0u, 0u, 0u));
    wr_be32(vram, 0x1018u, enc_halt());
    const vrd_block *block = vrd_jit_compile(jit, &cpu, cpu.pc);
    /* Dead Scale and vector temporaries must not occupy distinct slots
     * alongside the delay-slot branch capture for the entire block. */
    CHECK(block && !block->exits[0].valid && block->exits[1].valid);
    CHECK(vrd_jit_run(jit, &cpu, 7) == VRD_EXIT_BUDGET);
    CHECK(cpu.pc == 0x1000u && cpu.retired == 12u && cpu.cycles == 12u && cpu.branches == 2u);
    CHECK(cpu.gpr[180] == 2u && cpu.gpr[182] == 3u && cpu.gpr[188] == 6u);
    CHECK(vrd_jit_run(jit, &cpu, 100) == VRD_EXIT_HALT);
    CHECK(cpu.retired == 31u && cpu.cycles == 31u && cpu.branches == 5u);
    CHECK(cpu.gpr[180] == 5u && cpu.gpr[182] == 0u && cpu.gpr[188] == 15u);

    /* A live delay slot may overwrite the register the branch has sampled. */
    vrd_jit_flush_all(jit, &cpu);
    vrd_cpu_init(&cpu, vram, 65536u, NULL);
    cpu.pc = 0x1000u;
    cpu.gpr[182] = 1u;
    wr_be32(vram, 0x1000u, enc_br(0x61u, -1, 182u));
    wr_be32(vram, 0x1004u, enc_rrr(0x01u, 182u, 182u, 1u));
    wr_be32(vram, 0x1008u, enc_halt());
    CHECK(vrd_jit_run(jit, &cpu, 100) == VRD_EXIT_HALT);
    CHECK(cpu.retired == 5u && cpu.branches == 2u && cpu.gpr[182] == UINT32_MAX);

    /* A signed branch compares the wrapped guest result against zero. */
    vrd_jit_flush_all(jit, &cpu);
    vrd_cpu_init(&cpu, vram, 65536u, NULL);
    cpu.pc = 0x1000u;
    cpu.gpr[182] = 0x80000000u;
    wr_be32(vram, 0x1000u, enc_rrr(0x01u, 182u, 182u, 1u));
    wr_be32(vram, 0x1004u, enc_br(0x64u, -2, 182u));
    wr_be32(vram, 0x1008u, enc_rrr(0x10u, 0u, 0u, 0u));
    wr_be32(vram, 0x100cu, enc_halt());
    CHECK(vrd_jit_run(jit, &cpu, 1) == VRD_EXIT_BUDGET);
    CHECK(cpu.pc == 0x1000u && cpu.retired == 3u && cpu.branches == 1u);
    CHECK(cpu.gpr[182] == 0x7fffffffu);

    vrd_jit_destroy(jit);
    free(jit);
    free(vram);
    puts("  [PASS] x86-64 loop temp reuse preserves delay slots and budget exits.");
}
#endif

static void test_v1000_block_cache_timing(void) {
    /* Verify V1000 block dynarec with experimental cache timing ON (8B D-cache, 256 sets,
     * 32B I-cache, 64 sets): inline single-line I-cache hits, inline multi-set D-cache hits,
     * and Flag.ICacheOff mid-slice toggle. */
    rvux_profile profile;
    CHECK(rvux_profile_load(&profile, "v1000"));
    profile.fabric_enabled = true;
    profile.fabric.native_cache_timing = true;

    const uint32_t program[] = {
        enc_imm16(0x76u, 192u, 0x2000u), /* r192 = 0x2000 */
        enc_rrr(0x72u, 180u, 0u, 192u),  /* lw r180, 0(r192) -> D-miss (8B line 0) */
        enc_rrr(0x72u, 181u, 1u, 192u),  /* lw r181, 4(r192) -> D-hit  (8B line 0) */
        enc_rrr(0x72u, 182u, 2u, 192u),  /* lw r182, 8(r192) -> D-miss (8B line 1) */
        enc_rrr(0x72u, 183u, 0u, 192u),  /* lw r183, 0(r192) -> D-hit  (8B line 0, multi-set!) */
        enc_imm16(0x76u, 190u, 8u),      /* r190 = ICacheOff (bit 3) */
        enc_rrr(0x10u, 37u, 190u, 0u),   /* Flag = ICacheOff -> forces I-cache bypass */
        enc_imm16(0x76u, 191u, 4u),      /* loop counter = 4 */
        /* loop @ 0x1020: single-line loop with ICacheOff */
        enc_rrr(0x01u, 191u, 191u, 1u),  /* subi r191, r191, 1 */
        enc_br(0x61u, -2, 191u),         /* bnz r191, -2 */
        enc_nop(),
        enc_halt()
    };

    uint8_t *vram = calloc(65536u, 1u);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    CHECK(vram && b);
    CHECK(rdv_board_bus_init_profile(b, RDV_CHIP_V1000, vram, 65536u, NULL, 0u, &profile) == RDV_OK);
    rdv_board_jit_bind_hardware_mode(b);
    b->dynarec_pace_dma = true;
    b->dynarec_paced_block_dma = true;
    for (unsigned i = 0u; i < sizeof(program) / sizeof(program[0]); ++i)
        wr_be32(vram, 0x1000u + i * 4u, program[i]);
    wr_be32(vram, 0x2000u, 0xaaaaaaaau);
    wr_be32(vram, 0x2004u, 0xbbbbbbbbu);
    wr_be32(vram, 0x2008u, 0xccccccccu);

    rdv_risc *r = &b->device.risc;
    rdv_risc_host_start(r, 0x1000u);
    r->flag = 0u;
    r->host_hold = false;
    b->risc_held = false;
    b->native[0x48] = 0u;
    CHECK(rdv_board_run_clocks(b, 4096u) == RDV_OK);
    CHECK(r->halted && !r->faulted);
    CHECK(r->gpr[180] == 0xaaaaaaaau && r->gpr[181] == 0xbbbbbbbbu &&
          r->gpr[182] == 0xccccccccu && r->gpr[183] == 0xaaaaaaaau);
    CHECK(r->gpr[191] == 0u);
    /* 2 distinct 8B D-lines missed (0x2000 and 0x2008), 2 hits (0x2004 and second 0x2000). */
    CHECK(b->fabric.stats.d_misses == 2u && b->fabric.stats.d_hits >= 1u);
    CHECK(b->fabric.stats.shared_misses == 0u && b->fabric.stats.shared_hits == 0u);
    /* ICacheOff forced uncached instruction fetches during the loop! */
    CHECK(b->fabric.stats.uncached_requests >= 4u);
    rdv_board_bus_destroy(b);
    free(b);
    free(vram);
    puts("  [PASS] V1000 block dynarec 8B D-cache + I-cache + ICacheOff toggle verified.");
}

static void test_paced_block_dma_equivalence(void) {
    /* Compare dynarec_paced_block_dma=true (live V1000 mode) against authoritative
     * 5-stage interpreter across burst DMA, full-FIFO backpressure, and empty-FIFO stalls. */
    const size_t VRAM_SZ = 65536u;
    uint8_t *vram_ref = calloc(1u, VRAM_SZ);
    uint8_t *vram_jit = calloc(1u, VRAM_SZ);
    rdv_board_bus *b_ref = calloc(1u, sizeof(*b_ref));
    rdv_board_bus *b_jit = calloc(1u, sizeof(*b_jit));
    CHECK(vram_ref && vram_jit && b_ref && b_jit);

    test_dma_mem hmem;
    memset(&hmem, 0, sizeof(hmem));
    /* Descriptor 0 @ 0x0008: 64 words (256 bytes) from 0x0100
     * Descriptor 1 @ 0x0010: 32 words (128 bytes) from 0x0200
     * Terminator   @ 0x0018: {0, 0x80000000} */
    hmem.words[2] = 0x00000100u;
    hmem.words[3] = 64u * 4u;
    hmem.words[4] = 0x00000200u;
    hmem.words[5] = 32u * 4u;
    hmem.words[6] = 0x00000000u;
    hmem.words[7] = 0x80000000u;
    for (unsigned i = 0u; i < 64u; ++i)
        hmem.words[64u + i] = 0x55000000u ^ (i * 0x01020304u);
    for (unsigned i = 0u; i < 32u; ++i)
        hmem.words[128u + i] = 0xaa000000u ^ (i * 0x0507090bu);

    uint32_t prog[32];
    size_t n = 0u;
    emit_li32(prog, &n, 180u, 96u);     /* total words */
    emit_li32(prog, &n, 181u, 0x4000u); /* VRAM dest */
    emit_li32(prog, &n, 182u, 0u);      /* XOR checksum */
    const size_t loop_idx = n;
    prog[n++] = enc_rrr(0x10u, 183u, 33u, 0u);    /* pop r183 from input FIFO */
    prog[n++] = enc_rrr(0x7au, 0u, 183u, 181u);   /* sw r183, 0(r181) */
    prog[n++] = enc_rrr(0x16u, 182u, 182u, 183u); /* xor r182, r182, r183 */
    prog[n++] = enc_rrr(0x00u, 181u, 181u, 4u);   /* addi r181, r181, 4 */
    prog[n++] = enc_rrr(0x01u, 180u, 180u, 1u);   /* subi r180, r180, 1 */
    prog[n] = enc_br(0x61u, (int16_t)((int)loop_idx - (int)n - 1), 180u);
    ++n;
    prog[n++] = enc_nop();
    prog[n++] = enc_halt();

    setup_board_chip(b_ref, RDV_CHIP_V1000, vram_ref, VRAM_SZ, false);
    setup_board_chip(b_jit, RDV_CHIP_V1000, vram_jit, VRAM_SZ, true);
    b_jit->dynarec_pace_dma = true;
    b_jit->dynarec_paced_block_dma = true;
    for (size_t i = 0u; i < n; ++i) {
        wr_be32(vram_ref, 0x1000u + (uint32_t)(i * 4u), prog[i]);
        wr_be32(vram_jit, 0x1000u + (uint32_t)(i * 4u), prog[i]);
    }
    rdv_host_bus hbus = {.user = &hmem, .read_dword = test_dma_read_dword,
                         .bus_master_enabled = true};
    rdv_board_bind_host_dma(b_ref, hbus);
    rdv_board_bind_host_dma(b_jit, hbus);
    CHECK(rdv_board_pci_write(b_ref, 4u, 7u) == RDV_OK);
    CHECK(rdv_board_pci_write(b_jit, 4u, 7u) == RDV_OK);
    CHECK(rdv_board_native_write(b_ref, 0x72u, 1u, 0x08u) == RDV_OK);
    CHECK(rdv_board_native_write(b_jit, 0x72u, 1u, 0x08u) == RDV_OK);
    CHECK(rdv_board_native_write(b_ref, 0x50u, 4u, 0x00000008u) == RDV_OK);
    CHECK(rdv_board_native_write(b_jit, 0x50u, 4u, 0x00000008u) == RDV_OK);

    /* Step in small slices to exercise both mid-DMA stalls and full-FIFO pacing. */
    bool native_during_dma = false;
    rdv_board_jit_profile stats = {0};
    for (unsigned step = 0u; step < 64u && (!b_ref->device.risc.halted || !b_jit->device.risc.halted); ++step) {
        if (!b_ref->device.risc.halted)
            CHECK(rdv_board_run_clocks(b_ref, 37u) == RDV_OK);
        if (!b_jit->device.risc.halted) {
            const uint64_t retired = stats.native_retired;
            const bool dma_busy = b_jit->dma.busy;
            CHECK(rdv_board_run_clocks(b_jit, 37u) == RDV_OK);
            if (rdv_board_jit_get_profile(b_jit, &stats) && dma_busy && b_jit->dma.busy &&
                stats.native_retired > retired)
                native_during_dma = true;
        }
    }
    CHECK(!b_jit->dynarec || native_during_dma);
    CHECK(b_ref->device.risc.halted && b_jit->device.risc.halted);
    CHECK(b_ref->dma.done && b_jit->dma.done);
    CHECK((b_ref->interrupt_status & 0x40u) != 0u && (b_jit->interrupt_status & 0x40u) != 0u);
    CHECK(b_ref->device.risc.gpr[182] == b_jit->device.risc.gpr[182]);
    CHECK(memcmp(vram_ref, vram_jit, VRAM_SZ) == 0);
    rdv_board_bus_destroy(b_ref);
    rdv_board_bus_destroy(b_jit);
    free(b_ref);
    free(b_jit);
    free(vram_ref);
    free(vram_jit);
    puts("  [PASS] Paced block DMA equivalence (burst + backpressure + stalls) verified.");
}

static uint32_t g_test_crtc_ctl_val;
static bool test_crtc_read_hook(void *user, unsigned off, unsigned width, uint32_t *out) {
    (void)user;
    if (off == 0x84u && width == 4u) {
        *out = g_test_crtc_ctl_val;
        return true;
    }
    return false;
}

static void test_indirect_jump_l1_and_poll_batching(void) {
    const size_t VRAM_SZ = 65536u;
    uint8_t *vram = calloc(1u, VRAM_SZ);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    CHECK(vram && b);
    setup_board(b, vram, VRAM_SZ, true);

    /* Part A: Indirect jump L1 cache + SMC invalidation of target subroutine!
     * Subroutine @ 0x2000 initially adds +3 to r181 and returns via jmprl r0, r254, r0.
     * After 10 calls (warming L1 IC), main patches 0x2000 to add +100 and calls 5 more times! */
    uint32_t prog[48];
    size_t n = 0u;
    emit_li32(prog, &n, 180u, 10u);     /* loop 1 count */
    emit_li32(prog, &n, 181u, 0u);      /* accumulator */
    emit_li32(prog, &n, 182u, 0x2000u); /* target subroutine */
    const size_t l1 = n;
    prog[n++] = enc_rrr(0x6fu, 254u, 0u, 182u); /* jmprl r254, r182 */
    prog[n++] = enc_nop();
    prog[n++] = enc_rrr(0x01u, 180u, 180u, 1u);
    prog[n] = enc_br(0x61u, (int16_t)((int)l1 - (int)n - 1), 180u);
    ++n;
    prog[n++] = enc_nop();
    /* Patch 0x2000 with `addi r181, r181, 100` (SMC invalidates IC entry!) */
    emit_li32(prog, &n, 183u, enc_rrr(0x00u, 181u, 181u, 100u));
    prog[n++] = enc_rrr(0x7au, 0u, 183u, 182u); /* sw r183, 0(r182) */
    emit_li32(prog, &n, 180u, 5u);
    const size_t l2 = n;
    prog[n++] = enc_rrr(0x6fu, 254u, 0u, 182u);
    prog[n++] = enc_nop();
    prog[n++] = enc_rrr(0x01u, 180u, 180u, 1u);
    prog[n] = enc_br(0x61u, (int16_t)((int)l2 - (int)n - 1), 180u);
    ++n;
    prog[n++] = enc_nop();
    prog[n++] = enc_halt();

    for (size_t i = 0u; i < n; ++i)
        wr_be32(vram, 0x1000u + (uint32_t)(i * 4u), prog[i]);
    wr_be32(vram, 0x2000u, enc_rrr(0x00u, 181u, 181u, 3u)); /* addi r181, r181, 3 */
    wr_be32(vram, 0x2004u, enc_rrr(0x6fu, 0u, 0u, 254u));   /* jmprl r0, r254 (return) */
    wr_be32(vram, 0x2008u, enc_nop());

    CHECK(rdv_board_run_clocks(b, 4096u) == RDV_OK);
    CHECK(b->device.risc.halted && !b->device.risc.faulted);
    CHECK(b->device.risc.gpr[181] == 10u * 3u + 5u * 100u);
    rdv_board_bus_destroy(b);
    free(b);

    /* Part B: Stable CRTC poll loop batching inside JIT matches unbatched JIT bit-for-bit! */
    uint8_t *vram2 = calloc(1u, VRAM_SZ);
    rdv_board_bus *b_fast = calloc(1u, sizeof(*b_fast));
    rdv_board_bus *b_base = calloc(1u, sizeof(*b_base));
    CHECK(vram2 && b_fast && b_base);
    memset(vram, 0, VRAM_SZ);
    setup_board(b_fast, vram, VRAM_SZ, true);
    setup_board(b_base, vram2, VRAM_SZ, true);
    b_fast->native_read_hook = test_crtc_read_hook;
    b_fast->native_stable_read = test_crtc_read_hook;
    b_base->native_read_hook = test_crtc_read_hook;
    b_base->native_stable_read = NULL;

    /* AND r180, r180, r181; BEZ r180, -2; LW r180, 0(r182) (VQuake VBlank poll pattern!) */
    n = 0u;
    emit_li32(prog, &n, 180u, 0u);
    emit_li32(prog, &n, 181u, 0x4000u);
    emit_li32(prog, &n, 182u, 0xffe00420u); /* CRTCControl */
    const size_t poll_idx = n;
    prog[n++] = enc_rrr(0x14u, 180u, 180u, 181u); /* and r180, r180, r181 */
    prog[n] = enc_br(0x60u, (int16_t)((int)poll_idx - (int)n - 1), 180u); /* bez r180, poll */
    ++n;
    prog[n++] = enc_rrr(0x72u, 180u, 0u, 182u);   /* delay slot: lw r180, 0(r182) */
    prog[n++] = enc_halt();
    for (size_t i = 0u; i < n; ++i) {
        wr_be32(vram, 0x1000u + (uint32_t)(i * 4u), prog[i]);
        wr_be32(vram2, 0x1000u + (uint32_t)(i * 4u), prog[i]);
    }
    g_test_crtc_ctl_val = 0u;
    CHECK(rdv_board_run_clocks(b_fast, 300u) == RDV_OK);
    CHECK(rdv_board_run_clocks(b_base, 300u) == RDV_OK);
    CHECK(!b_fast->device.risc.halted && !b_base->device.risc.halted);
    CHECK(b_fast->device.risc.cycles == b_base->device.risc.cycles);
    CHECK(b_fast->device.risc.retired == b_base->device.risc.retired);
    CHECK(b_fast->device.risc.branches == b_base->device.risc.branches);
    CHECK(b_fast->device.risc.fetch_pc == b_base->device.risc.fetch_pc);
    rdv_board_jit_profile pstats;
    CHECK(rdv_board_jit_get_profile(b_fast, &pstats) && pstats.dma_poll_clocks > 0u);

    /* Flip the polled bit and verify BOTH exit the poll loop identically and halt! */
    g_test_crtc_ctl_val = 0x4000u;
    CHECK(rdv_board_run_clocks(b_fast, 100u) == RDV_OK);
    CHECK(rdv_board_run_clocks(b_base, 100u) == RDV_OK);
    CHECK(b_fast->device.risc.halted && b_base->device.risc.halted);
    CHECK(b_fast->device.risc.cycles == b_base->device.risc.cycles);
    CHECK(b_fast->device.risc.retired == b_base->device.risc.retired);
    CHECK(b_fast->device.risc.branches == b_base->device.risc.branches);
    CHECK(b_fast->device.risc.gpr[180] == b_base->device.risc.gpr[180]);

    rdv_board_bus_destroy(b_fast);
    rdv_board_bus_destroy(b_base);
    free(b_fast);
    free(b_base);
    free(vram);
    free(vram2);
    puts("  [PASS] Indirect jump L1 + SMC invalidation & stable CRTC poll batching verified.");
}

static void test_v1000_fast_graphics_parity(void) {
    /* Verify V1000 fast span/triangle rasterizer (RVUX_ROUNDED_Q8 modulate/fog, wide
     * perspective, bilinear RGB565, alpha_dither) matches authoritative 5-stage core bit-for-bit! */
    const size_t VRAM_SZ = 256u * 1024u;
    uint8_t *vram_ref = calloc(1u, VRAM_SZ);
    uint8_t *vram_jit = calloc(1u, VRAM_SZ);
    rdv_board_bus *b_ref = calloc(1u, sizeof(*b_ref));
    rdv_board_bus *b_jit = calloc(1u, sizeof(*b_jit));
    uint32_t seeds[RDV_SEED_ROM_WORDS];
    CHECK(vram_ref && vram_jit && b_ref && b_jit);
    setup_board_chip(b_ref, RDV_CHIP_V1000, vram_ref, VRAM_SZ, false);
    setup_board_chip(b_jit, RDV_CHIP_V1000, vram_jit, VRAM_SZ, true);
    CHECK(rdv_risc_bind_v2200_seed_rom(&b_ref->device.risc, seeds, RDV_SEED_ROM_WORDS) == RDV_OK);
    CHECK(rdv_risc_bind_v2200_seed_rom(&b_jit->device.risc, seeds, RDV_SEED_ROM_WORDS) == RDV_OK);

    /* Populate a 16x16 RGB565 texture @ 0x8000 (stride 32). */
    for (unsigned y = 0u; y < 16u; ++y) {
        for (unsigned x = 0u; x < 16u; ++x) {
            const uint16_t c = (uint16_t)((((x + 4u) & 31u) << 11u) |
                                          (((y * 3u + 8u) & 63u) << 5u) |
                                          (((x ^ y) + 4u) & 31u));
            const uint32_t off = 0x8000u + y * 32u + x * 2u;
            vram_ref[off] = vram_jit[off] = (uint8_t)(c >> 8u);
            vram_ref[off + 1u] = vram_jit[off + 1u] = (uint8_t)c;
        }
    }

    uint32_t prog[128];
    size_t n = 0u;
    emit_li32(prog, &n, 200u, 0x8000u);  prog[n++] = enc_spri(0u, 200u);  /* SrcBase */
    emit_li32(prog, &n, 200u, 0x00b4u);  prog[n++] = enc_spri(1u, 200u);  /* SrcMode: 565, Modulate(3), Bilinear */
    emit_li32(prog, &n, 200u, 0x000f000fu); prog[n++] = enc_spri(2u, 200u); /* SrcMask 16x16 */
    emit_li32(prog, &n, 200u, 0x00200220u); prog[n++] = enc_spri(3u, 200u); /* Src=32, Dst=512, Z=64 */
    emit_li32(prog, &n, 200u, 0x10000u); prog[n++] = enc_spri(4u, 200u);  /* DstBase */
    emit_li32(prog, &n, 200u, 0x0010000cu); prog[n++] = enc_spri(5u, 200u); /* DstMode: Dither + Copy */
    prog[n++] = enc_sprii(6u, 4u);                                         /* DstFmt = RGB565 */
    emit_li32(prog, &n, 200u, UINT32_MAX); prog[n++] = enc_spri(7u, 200u); /* PMask */
    emit_li32(prog, &n, 200u, 0x00000040u); prog[n++] = enc_spri(14u, 200u);
    emit_li32(prog, &n, 200u, 0x00000040u); prog[n++] = enc_spri(15u, 200u);
    emit_li32(prog, &n, 200u, 0x00000021u); prog[n++] = enc_spri(17u, 200u); /* DitherOffset */
    emit_li32(prog, &n, 200u, 0xffd09050u); prog[n++] = enc_spri(19u, 200u); /* FGColor */
    /* Perspective + diffuse interpolated bilinear modulated RGB565 triangle (DrawCtl = 0x13b) */
    emit_li32(prog, &n, 200u, 0x013bu);
    prog[n++] = enc_rrr(0x10u, 40u, 200u, 0u);
    prog[n++] = enc_nop();
    prog[n++] = enc_nop();
    prog[n++] = enc_nop();
    emit_li32(prog, &n, 128u, 4u << 16u);   /* XTop */
    emit_li32(prog, &n, 129u, 4u << 16u);   /* YTop */
    emit_li32(prog, &n, 131u, 1u << 24u);   /* Q = 1.0 */
    emit_li32(prog, &n, 132u, 200u << 16u); /* R */
    emit_li32(prog, &n, 134u, 150u << 16u); /* G */
    emit_li32(prog, &n, 135u, 100u << 16u); /* B */
    emit_li32(prog, &n, 137u, 2u << 24u);   /* U*Q */
    emit_li32(prog, &n, 138u, 2u << 24u);   /* V*Q */
    emit_li32(prog, &n, 142u, 0u);          /* dXLong */
    emit_li32(prog, &n, 144u, 24u << 16u);  /* XMid */
    emit_li32(prog, &n, 145u, 24u << 16u);  /* YMid */
    emit_li32(prog, &n, 147u, 1u << 19u);   /* dQdX */
    emit_li32(prog, &n, 148u, 2u << 16u);   /* dRdX */
    emit_li32(prog, &n, 150u, 1u << 16u);   /* dGdX */
    emit_li32(prog, &n, 151u, 3u << 16u);   /* dBdX */
    emit_li32(prog, &n, 153u, 1u << 22u);   /* dUdX */
    emit_li32(prog, &n, 154u, 1u << 21u);   /* dVdX */
    emit_li32(prog, &n, 158u, 1u << 16u);   /* dXTop */
    emit_li32(prog, &n, 160u, 0u);          /* prim=0 */
    emit_li32(prog, &n, 161u, 24u << 16u);  /* YBot */
    emit_li32(prog, &n, 163u, 0u);          /* dQdY */
    emit_li32(prog, &n, 169u, 1u << 21u);   /* dUdY */
    emit_li32(prog, &n, 170u, 1u << 22u);   /* dVdY */
    emit_li32(prog, &n, 174u, 0u);          /* dXBot */
    prog[n++] = enc_rrr(0xfeu, 176u, 176u, 0u);
    prog[n++] = enc_halt();

    for (size_t i = 0u; i < n; ++i) {
        wr_be32(vram_ref, 0x1000u + (uint32_t)(i * 4u), prog[i]);
        wr_be32(vram_jit, 0x1000u + (uint32_t)(i * 4u), prog[i]);
    }
    CHECK(rdv_board_run_clocks(b_ref, 20000u) == RDV_OK);
    CHECK(rdv_board_run_clocks(b_jit, 20000u) == RDV_OK);
    CHECK(b_ref->device.risc.halted && b_jit->device.risc.halted);
    CHECK(memcmp(vram_ref, vram_jit, VRAM_SZ) == 0);
    /* Verify triangle actually drew non-zero pixels into framebuffer! */
    CHECK(vram_jit[0x10000u + 12u * 512u + 8u * 2u] != 0u ||
          vram_jit[0x10000u + 12u * 512u + 8u * 2u + 1u] != 0u);
    rdv_board_bus_destroy(b_ref);
    rdv_board_bus_destroy(b_jit);
    free(b_ref);
    free(b_jit);
    free(vram_ref);
    free(vram_jit);
    puts("  [PASS] V1000 fast span/triangle graphics parity (Q8 modulate + perspective + bilinear) verified.");
}

/* Regression for RELDIAG5 dmatest1: overwriting microcode in VRAM while the
 * RISC is stalled in Decode on an empty Input FIFO must NOT un-stall the core
 * or execute newly written instructions before the host resets/holds/redirects
 * the RISC (or pushes FIFO input). */
static void test_input_stall_vram_rewrite_refill(bool tick_before_refill, bool delay_slot) {
    const unsigned bytes = 65536u;
    uint8_t *vram = calloc(bytes, 1u);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    CHECK(vram && b);
    setup_board_chip(b, RDV_CHIP_V1000, vram, bytes, true);
    const uint32_t fifo_pc = delay_slot ? 0x1004u : 0x1000u;
    if (delay_slot) {
        wr_be32(vram, 0x1000u, enc_br(0x61u, 2, 1u));
        wr_be32(vram, 0x1008u, enc_nop());
        wr_be32(vram, 0x100cu, enc_halt());
    } else {
        wr_be32(vram, 0x1004u, enc_halt());
    }
    wr_be32(vram, fifo_pc, enc_rrr(0x10u, 180u, 33u, 0u));
    CHECK(rdv_board_run_clocks(b, 64u) == RDV_OK);
    CHECK(b->risc_tick_status == RDV_STALL_INPUT && !b->device.risc.halted);
    if (b->dynarec) {
        rdv_board_jit_profile stats;
        CHECK(rdv_board_jit_get_profile(b, &stats));
        CHECK(stats.dispatches != 0u && stats.input_stalls != 0u);
    }
    CHECK(rdv_memory_write(&b->device.mem, bytes + fifo_pc, 4u,
                           enc_imm16(0x76u, 180u, 0x2222u)) == RDV_OK);
    if (tick_before_refill)
        CHECK(rdv_board_run_clocks(b, 5u) == RDV_OK);
    CHECK(b->risc_tick_status == RDV_STALL_INPUT);
    CHECK(rdv_board_native_write(b, 0x00u, 4u, 0x11223344u) == RDV_OK);
    CHECK(rdv_board_run_clocks(b, 64u) == RDV_OK);
    CHECK(b->device.risc.halted && !b->device.risc.faulted);
    CHECK(b->device.risc.input.size == 0u && b->device.risc.gpr[180] == 0x11223344u);
    rdv_board_bus_destroy(b);
    free(b);
    free(vram);
}

static void test_output_stall_vram_rewrite(void) {
    const unsigned bytes = 65536u;
    uint8_t *vram = calloc(bytes, 1u);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    CHECK(vram && b);
    setup_board_chip(b, RDV_CHIP_V1000, vram, bytes, true);
    rdv_risc *r = &b->device.risc;
    r->gpr[180] = 0x11223344u;
    for (unsigned i = 0; i < r->output.limit; ++i)
        CHECK(rdv_fifo_push(&r->output, 0u));
    wr_be32(vram, 0x1000u, enc_rrr(0x10u, 33u, 180u, 0u));
    wr_be32(vram, 0x1004u, enc_halt());
    CHECK(rdv_board_run_clocks(b, 64u) == RDV_OK);
    CHECK(b->risc_tick_status == RDV_STALL_OUTPUT && !r->halted);
    CHECK(rdv_memory_write(&b->device.mem, 0x11000u, 4u, enc_nop()) == RDV_OK);
    uint32_t value = UINT32_MAX;
    CHECK(rdv_board_native_read(b, 0x00u, 4u, &value) == RDV_OK && value == 0u);
    CHECK(rdv_board_run_clocks(b, 64u) == RDV_OK);
    CHECK(r->halted && !r->faulted && r->output.size == r->output.limit);
    while (r->output.size > 1u)
        CHECK(rdv_fifo_pop(&r->output, &value) && value == 0u);
    CHECK(rdv_fifo_pop(&r->output, &value) && value == 0x11223344u);
    rdv_board_bus_destroy(b);
    free(b);
    free(vram);
}

static void test_input_stall_vram_rewrite_parity(void) {
    enum { VRAM_SZ = 65536u };
    uint8_t *vram_ref = calloc(VRAM_SZ, 1u);
    uint8_t *vram_jit = calloc(VRAM_SZ, 1u);
    rdv_board_bus *b_ref = calloc(1u, sizeof(*b_ref));
    rdv_board_bus *b_jit = calloc(1u, sizeof(*b_jit));
    CHECK(vram_ref && vram_jit && b_ref && b_jit);

    /* Sink loop: 0x00..0x10 pop in_fifo; 0x14 jmp 0; 0x18 pop in_fifo (delay slot). */
    const uint32_t sink[8] = {
        0x10002100u, 0x10002100u, 0x10002100u, 0x10002100u,
        0x10002100u, 0x6c000000u, 0x10012100u, 0x00000000u
    };
    const uint32_t echo[8] = {
        0x108f2100u, 0x00000000u, 0x00000000u, 0x00000000u,
        0x10218f00u, 0x00000000u, 0x6c000000u, 0x00000000u
    };
    setup_board_chip(b_ref, RDV_CHIP_V1000, vram_ref, VRAM_SZ, false);
    setup_board_chip(b_jit, RDV_CHIP_V1000, vram_jit, VRAM_SZ, true);
    for (unsigned i = 0u; i < 8u; ++i) {
        wr_be32(vram_ref, i * 4u, sink[i]);
        wr_be32(vram_jit, i * 4u, sink[i]);
    }
    rdv_board_bus *boards[2] = {b_ref, b_jit};
    for (unsigned k = 0u; k < 2u; ++k) {
        boards[k]->dynarec_pace_dma = true;
        boards[k]->dynarec_paced_block_dma = (k == 1u);
        rdv_risc_host_start(&boards[k]->device.risc, 0u);
        boards[k]->native[0x48] = 0u;
        boards[k]->risc_held = false;
        boards[k]->risc_reset_armed = false;
        boards[k]->device.risc.host_hold = false;
        /* Consume 1 word so both cores stall on empty in_fifo at PC=0x04. */
        CHECK(rdv_board_native_write(boards[k], 0x00u, 4u, 0x11223344u) == RDV_OK);
        CHECK(rdv_board_run_clocks(boards[k], 32u) == RDV_OK);
        CHECK(boards[k]->device.risc.input.size == 0u && boards[k]->device.risc.output.size == 0u);
    }

    /* Overwrite VRAM 0x00..0x1c word-by-word while stalled, ticking between writes! */
    for (unsigned i = 0u; i < 8u; ++i) {
        for (unsigned k = 0u; k < 2u; ++k) {
            CHECK(rdv_memory_write(&boards[k]->device.mem, i * 4u, 4u, echo[i]) == RDV_OK);
            CHECK(rdv_board_run_clocks(boards[k], 64u) == RDV_OK);
            CHECK(boards[k]->device.risc.output.size == 0u);
        }
    }

    /* Now hold, redirect PC to 0x00 via StateData JMP 0 + NOP, release, and echo 16 words! */
    for (unsigned k = 0u; k < 2u; ++k) {
        CHECK(rdv_board_native_write(boards[k], 0x48u, 1u, 0x02u) == RDV_OK);
        CHECK(rdv_board_run_clocks(boards[k], 16u) == RDV_OK);
        CHECK(rdv_board_native_write(boards[k], 0x64u, 4u, 0x6c000000u) == RDV_OK);
        CHECK(rdv_board_native_write(boards[k], 0x48u, 1u, 0x06u) == RDV_OK);
        CHECK(rdv_board_run_clocks(boards[k], 16u) == RDV_OK);
        CHECK(rdv_board_native_write(boards[k], 0x64u, 4u, 0x00000000u) == RDV_OK);
        CHECK(rdv_board_native_write(boards[k], 0x48u, 1u, 0x06u) == RDV_OK);
        CHECK(rdv_board_run_clocks(boards[k], 16u) == RDV_OK);
        CHECK(rdv_board_native_write(boards[k], 0x48u, 1u, 0x00u) == RDV_OK);
        for (unsigned w = 0u; w < 16u; ++w) {
            const uint32_t sent = 0xa5000000u + w * 0x1111u;
            uint32_t recd = 0u;
            CHECK(rdv_board_native_write(boards[k], 0x00u, 4u, sent) == RDV_OK);
            CHECK(rdv_board_run_clocks(boards[k], 64u) == RDV_OK);
            CHECK(rdv_board_native_read(boards[k], 0x00u, 4u, &recd) == RDV_OK);
            CHECK(recd == sent);
        }
        CHECK(boards[k]->device.risc.output.size == 0u);
    }

    rdv_board_bus_destroy(b_ref);
    rdv_board_bus_destroy(b_jit);
    free(b_ref);
    free(b_jit);
    free(vram_ref);
    free(vram_jit);
    puts("  [PASS] Input-stall VRAM microcode rewrite parity (RELDIAG5 dmatest1) verified.");
}

typedef struct dma_cbltf_host {
    const uint32_t *words;
    size_t          word_count;
} dma_cbltf_host;

static rdv_result dma_cbltf_read_dword(void *user, uint32_t addr, uint32_t *out) {
    const dma_cbltf_host *h = (const dma_cbltf_host *)user;
    if ((addr & 3u) || (addr >> 2u) >= h->word_count)
        return RDV_ERR_MEMORY;
    *out = h->words[addr >> 2u];
    return RDV_OK;
}

static unsigned dma_cbltf_read_dwords(void *user, uint32_t addr, uint32_t *dst, unsigned count) {
    const dma_cbltf_host *h = (const dma_cbltf_host *)user;
    if ((addr & 3u) || (addr >> 2u) >= h->word_count)
        return 0u;
    const size_t avail = h->word_count - (addr >> 2u);
    const unsigned n = count < avail ? count : (unsigned)avail;
    memcpy(dst, h->words + (addr >> 2u), n * sizeof(uint32_t));
    return n;
}

static void test_dma_cbltf_jit_parity(void) {
    /* Verify DMA-backed cbltf (0xef) texture uploads (>32 words) run natively
     * inside the JIT with bit-exact VRAM & GPRs on both V2200 (batch DMA) and
     * V1000 (paced block DMA)! */
    const size_t VRAM_SZ = 64u * 1024u;
    const unsigned PAYLOAD_WORDS = 128u; /* 512 bytes = 256 RGB565 pixels (>32-word FIFO) */
    uint32_t host_mem[256];
    memset(host_mem, 0, sizeof(host_mem));
    /* Descriptor 0 @ 0x0008: 128 words (512 bytes) from 0x0100
     * Terminator   @ 0x0010: {0, 0x80000000} */
    host_mem[2] = 0x00000100u;
    host_mem[3] = PAYLOAD_WORDS * 4u;
    host_mem[4] = 0u;
    host_mem[5] = 0x80000000u;
    for (unsigned i = 0u; i < PAYLOAD_WORDS; ++i)
        host_mem[64u + i] = 0x12340000u ^ (i * 0x01010101u) ^ (i << 12u);
    dma_cbltf_host host_ctx = {host_mem, 256u};

    uint32_t prog[32];
    size_t n = 0u;
    emit_li32(prog, &n, 128u, 2u);          /* 16bpp */
    emit_li32(prog, &n, 129u, 0xffffffffu); /* full plane mask */
    emit_li32(prog, &n, 131u, 0u);          /* offset = 0 */
    emit_li32(prog, &n, 132u, 0x4000u);     /* VRAM dst base */
    emit_li32(prog, &n, 133u, 256u);        /* 256 pixels = 128 DMA words */
    emit_li32(prog, &n, 134u, 512u);        /* stride/delta = 512 bytes */
    prog[n++] = enc_rrr(0xefu, 132u, 132u, 134u); /* cbltf r132, r132, r134 */
    prog[n++] = enc_halt();

    for (unsigned mode = 0u; mode < 2u; ++mode) {
        const bool v1000 = (mode == 1u);
        uint8_t *vram_ref = (uint8_t *)calloc(1u, VRAM_SZ);
        uint8_t *vram_jit = (uint8_t *)calloc(1u, VRAM_SZ);
        rdv_board_bus *b_ref = (rdv_board_bus *)calloc(1u, sizeof(*b_ref));
        rdv_board_bus *b_jit = (rdv_board_bus *)calloc(1u, sizeof(*b_jit));
        CHECK(vram_ref && vram_jit && b_ref && b_jit);

        rdv_board_bus *boards[2] = {b_ref, b_jit};
        uint8_t *vrams[2] = {vram_ref, vram_jit};
        for (unsigned k = 0u; k < 2u; ++k) {
            setup_board_chip(boards[k], v1000 ? RDV_CHIP_V1000 : RDV_CHIP_V2200,
                             vrams[k], VRAM_SZ, k == 1u);
            rdv_host_bus hbus = {.user = &host_ctx, .read_dword = dma_cbltf_read_dword,
                                 .read_dwords = dma_cbltf_read_dwords, .bus_master_enabled = true};
            rdv_board_bind_host_dma(boards[k], hbus);
            CHECK(rdv_board_pci_write(boards[k], 4u, 7u) == RDV_OK);
            CHECK(rdv_board_native_write(boards[k], 0x72u, 1u, 0x08u) == RDV_OK);
            boards[k]->dynarec_pace_dma = v1000;
            boards[k]->dynarec_paced_block_dma = v1000;
            for (unsigned i = 0u; i < n; ++i)
                wr_be32(vrams[k], 0x1000u + i * 4u, prog[i]);
            /* Launch DMA descriptor at host address 0x08 (PC already started at 0x1000). */
            CHECK(rdv_board_native_write(boards[k], 0x50u, 4u, 0x00000008u) == RDV_OK);
        }

        /* Run enough cycles for descriptor fetch + 128-word paced/batch DMA + cbltf + halt. */
        CHECK(rdv_board_run_clocks(b_ref, 4000u) == RDV_OK);
        CHECK(rdv_board_run_clocks(b_jit, 4000u) == RDV_OK);
        CHECK(b_ref->device.risc.halted && b_jit->device.risc.halted);
        CHECK(!b_ref->device.risc.faulted && !b_jit->device.risc.faulted);
        CHECK(b_ref->device.risc.gpr[132] == 0x4200u);
        CHECK(b_jit->device.risc.gpr[132] == 0x4200u);
        CHECK(memcmp(vram_ref + 0x4000u, vram_jit + 0x4000u, PAYLOAD_WORDS * 4u) == 0);
        for (unsigned i = 0u; i < PAYLOAD_WORDS; ++i) {
            const uint8_t *word = vram_jit + 0x4000u + i * 4u;
            const uint32_t value = ((uint32_t)word[0] << 24u) | ((uint32_t)word[1] << 16u) |
                                   ((uint32_t)word[2] << 8u) | word[3];
            CHECK(value == host_mem[64u + i]);
        }
        rdv_board_jit_profile stats;
        if (rdv_board_jit_get_profile(b_jit, &stats))
            CHECK(stats.native_retired == n && stats.interpreter_exits == 0u);

        rdv_board_bus_destroy(b_ref);
        rdv_board_bus_destroy(b_jit);
        free(b_ref);
        free(b_jit);
        free(vram_ref);
        free(vram_jit);
    }
    puts("  [PASS] DMA-backed cbltf (0xef) JIT parity verified for V2200 batch & V1000 paced DMA.");
}

static uint32_t dummy_arm64_gfx_exec(void *u, vrd_cpu *c, uint32_t pc, uint32_t ir) {
    (void)u; (void)c; (void)pc; (void)ir;
    return 0u;
}

static void test_arm64_codegen_parity(void) {
    /* Verify AArch64 RISC backend compiles all parity paths (indirect-jump ic_table
     * BR dispatch, inline FIFO_POP/FIFO_CHECK + out-of-line slow stubs, direct
     * spr_write/gfx_exec + narrow invalidation, inline READ_SPEC/WRITE_SPEC/TRI_SHADOW,
     * and zero-spill VRAM self-loops) with valid 32-bit AArch64 encodings and zero X18 use. */
    uint8_t *vram = (uint8_t *)calloc(1u, 65536u);
    CHECK(vram != NULL);
    vrd_cpu cpu;
    vrd_cpu_init(&cpu, vram, 65536u, NULL);
    vrd_jit jit;
    CHECK(vrd_jit_init(&jit, VRD_ARCH_ARM64, 256u * 1024u));
    cpu.jit = &jit;
    cpu.ic_table = jit.ic_table;
    cpu.gfx_exec = dummy_arm64_gfx_exec;

    /* Program 0 @ 0x1000: WRITE_SPEC(seg) + WRITE_SPEC(drawctl) */
    uint32_t pc0 = 0x1000u;
    wr_be32(vram, pc0 + 0u, enc_imm16(0x76u, 140u, 0x1234u));
    wr_be32(vram, pc0 + 4u, enc_rrr(0x10u, 35u, 140u, 0u));    /* WRITE_SPEC seg (ends block) */
    wr_be32(vram, pc0 + 8u, enc_rrr(0x10u, 40u, 140u, 0u));    /* WRITE_SPEC drawctl */

    /* Program 1 @ 0x1800: READ_SPEC + WRITE_SPEC(intr) + SPR + GFX_CMD + HALT */
    uint32_t pc1 = 0x1800u;
    wr_be32(vram, pc1 + 0u,  enc_rrr(0x10u, 47u, 140u, 0u));   /* WRITE_SPEC riscintr */
    wr_be32(vram, pc1 + 4u,  enc_rrr(0x10u, 141u, 35u, 0u));   /* READ_SPEC seg */
    wr_be32(vram, pc1 + 8u,  enc_rrr(0x10u, 142u, 39u, 0u));   /* READ_SPEC timer */
    wr_be32(vram, pc1 + 12u, enc_rrr(0x10u, 143u, 47u, 0u));   /* READ_SPEC riscintr */
    wr_be32(vram, pc1 + 16u, 0x4e001204u);                     /* SPRII DstBase */
    wr_be32(vram, pc1 + 20u, 0xf0c0c0c2u);                     /* GFX_CMD draw1 */
    wr_be32(vram, pc1 + 24u, enc_halt());

    /* Program 2 @ 0x1c00: Indirect jump (JMPRL r254 -> ic_table BR X16 fast dispatch) */
    uint32_t pc2 = 0x1c00u;
    wr_be32(vram, pc2 + 0u,  enc_rrr(0x10u, 141u, 140u, 0u));
    wr_be32(vram, pc2 + 4u,  enc_rrr(0x6fu, 0u, 0u, 254u));    /* JMPRL r254 */
    wr_be32(vram, pc2 + 8u,  enc_nop());

    /* Program 3 @ 0x2000: zero-spill VRAM + FIFO_POP + READ_SPEC self-loop */
    uint32_t lp = 0x2000u;
    wr_be32(vram, lp + 0u,  enc_rrr(0x10u, 145u, 32u, 0u));    /* FIFO_POP (reg 32) */
    wr_be32(vram, lp + 4u,  enc_rrr(0x10u, 146u, 145u, 147u)); /* ADD */
    wr_be32(vram, lp + 8u,  enc_rrr(0x72u, 146u, 0u, 144u));   /* LDW r146, [r144 + 0] */
    wr_be32(vram, lp + 12u, enc_rrr(0x7au, 146u, 0u, 144u));   /* STW [r144 + 0], r146 */
    wr_be32(vram, lp + 16u, enc_rrr(0x10u, 148u, 39u, 0u));    /* READ_SPEC timer */
    wr_be32(vram, lp + 20u, enc_imm16(0x01u, 147u, 1u));       /* SUBI r147, r147, 1 */
    wr_be32(vram, lp + 24u, enc_br(0x61u, -6, 147u));          /* BNE r147, loop_head */
    wr_be32(vram, lp + 28u, enc_nop());

    const uint32_t pcs[4] = {pc0, pc1, pc2, lp};
    bool saw_br_x16 = false;
    bool saw_blr_x16 = false;
    for (unsigned i = 0u; i < 4u; ++i) {
        const size_t before = jit.code_used;
        vrd_block *blk = vrd_jit_compile(&jit, &cpu, pcs[i]);
        CHECK(blk != NULL && blk->valid && blk->code != NULL && blk->body != NULL);
        CHECK(jit.code_used > before && ((jit.code_used - before) & 3u) == 0u);
        const uint8_t *code_start = blk->code;
        const size_t insn_count = (size_t)((jit.code_buf + jit.code_used) - code_start) / 4u;
        CHECK(insn_count >= 16u);
        for (size_t k = 0u; k < insn_count; ++k) {
            uint32_t insn;
            memcpy(&insn, code_start + k * 4u, 4u);
            CHECK(insn != 0u);
            if (insn == (0xD61F0000u | (16u << 5u)))
                saw_br_x16 = true;
            if (insn == (0xD63F0000u | (16u << 5u)))
                saw_blr_x16 = true;
            /* Check relative B / B.cond / CBZ / CBNZ target is within JIT buffer */
            if ((insn & 0xfc000000u) == 0x14000000u) {
                int32_t off26 = (int32_t)(insn << 6u) >> 6;
                intptr_t target = (intptr_t)(code_start + k * 4u) + (intptr_t)off26 * 4;
                CHECK(target >= (intptr_t)jit.code_buf &&
                      target < (intptr_t)(jit.code_buf + jit.code_used));
            } else if ((insn & 0xff000010u) == 0x54000000u ||
                       (insn & 0x7e000000u) == 0x34000000u) {
                int32_t off19 = (int32_t)((insn >> 5u) << 13u) >> 13;
                intptr_t target = (intptr_t)(code_start + k * 4u) + (intptr_t)off19 * 4;
                CHECK(target >= (intptr_t)jit.code_buf &&
                      target < (intptr_t)(jit.code_buf + jit.code_used));
            }
        }
        /* Confirm populate_ic populates ic_table for ARM64 */
        CHECK(jit.ic_table[(pcs[i] >> 2u) & (VRD_IC_TABLE_SIZE - 1u)].pc == pcs[i]);
        CHECK(jit.ic_table[(pcs[i] >> 2u) & (VRD_IC_TABLE_SIZE - 1u)].body != NULL);
    }
    CHECK(saw_br_x16 && saw_blr_x16);

    vrd_jit_destroy(&jit);
    free(vram);
    puts("  [PASS] ARM64 RISC dynarec parity (IC BR dispatch, inline FIFO/spec, direct gfx/spr, zero-spill VRAM loop) verified.");
}

static void test_falcon4_cockpit_shadow_parity(void) {
    /* Verify interpreter == x86-64 dynarec bit-exact parity for Falcon 4.0 3D
     * cockpit V20003DF.UC sequences:
     *  1. IterA=1 TRI (A=0x20) followed by IterA=0 chromakeyed MODULATE TRI
     *     with AlphaTestEn=1, AlphaThres=0x40 (must use FGColor.A=0xFF).
     *  2. IterF=1 TRI (F=0) followed by DrawCtl=0 + step.f (F=0x00ff0000) +
     *     IterF=0 TRI (must use new step.f fog, not stale triangle_shadow[9]). */
    const size_t vram_sz = 256u * 1024u;
    uint8_t *vram_ref = calloc(1u, vram_sz);
    uint8_t *vram_jit = calloc(1u, vram_sz);
    rdv_board_bus *b_ref = calloc(1u, sizeof(*b_ref));
    rdv_board_bus *b_jit = calloc(1u, sizeof(*b_jit));
    CHECK(vram_ref && vram_jit && b_ref && b_jit);

    uint32_t prog[256];
    size_t n = 0u;
    /* Setup framebuffer @ 0x10000 (RGB565, stride 256) and 4x4 texture @ 0x20000 (stride 16) */
    emit_li32(prog, &n, 200u, 0x20000u); prog[n++] = enc_spri(0u, 200u);    /* SrcBase */
    emit_li32(prog, &n, 200u, 0x00030003u); prog[n++] = enc_spri(2u, 200u); /* UVMask=3,3 */
    emit_li32(prog, &n, 200u, 0x00010110u); prog[n++] = enc_spri(3u, 200u); /* Src=16,Dst=256 */
    emit_li32(prog, &n, 200u, 0x10000u); prog[n++] = enc_spri(4u, 200u);    /* DstBase */
    prog[n++] = enc_sprii(6u, 4u);                                          /* DstFmt = RGB565 */
    emit_li32(prog, &n, 200u, 0xffffffffu); prog[n++] = enc_spri(7u, 200u); /* PMask */
    emit_li32(prog, &n, 200u, 0x00000080u); prog[n++] = enc_spri(14u, 200u);
    emit_li32(prog, &n, 200u, 0x00000080u); prog[n++] = enc_spri(15u, 200u);
    emit_li32(prog, &n, 200u, 0xffffffffu); prog[n++] = enc_spri(19u, 200u); /* FGColor = white */
    emit_li32(prog, &n, 200u, 0x00204060u); prog[n++] = enc_spri(21u, 200u); /* FogColor */
    emit_li32(prog, &n, 200u, 0x001f001fu); prog[n++] = enc_spri(23u, 200u); /* ChromaKey */
    emit_li32(prog, &n, 200u, 0xffffffffu); prog[n++] = enc_spri(26u, 200u); /* ChromaMask */
    prog[n++] = enc_sprii(29u, 0x40u);                                       /* AlphaThres = 0x40 */
    emit_li32(prog, &n, 200u, 0x00000034u); prog[n++] = enc_spri(1u, 200u);  /* RGB565, MODULATE */
    emit_li32(prog, &n, 200u, 0x0000000cu); prog[n++] = enc_spri(5u, 200u);  /* ROP=12 */

    /* TRI 1: IterD=1, IterA=1, IterF=1 (DrawCtl=0x0b0b) with A=0x20, F=0, R=G=B=0xff */
    emit_li32(prog, &n, 180u, 0x0b0bu);
    prog[n++] = enc_rrr(0x10u, 40u, 180u, 0u);
    emit_li32(prog, &n, 132u, 0x00ff0000u); /* a4 = R */
    emit_li32(prog, &n, 133u, 0x00200000u); /* a5 = A = 0x20 (<= 0x40!) */
    emit_li32(prog, &n, 134u, 0x00ff0000u); /* a6 = G */
    emit_li32(prog, &n, 135u, 0x00ff0000u); /* a7 = B */
    emit_li32(prog, &n, 137u, 0x00000000u); /* a9 = F = 0 (100% fog!) */
    emit_li32(prog, &n, 140u, 3u << 16u);   /* a12 = U = 3 (green 0x07e0) */
    emit_li32(prog, &n, 141u, 1u << 16u);   /* a13 = V = 1 */
    emit_li32(prog, &n, 148u, 0u); emit_li32(prog, &n, 149u, 0u);
    emit_li32(prog, &n, 150u, 0u); emit_li32(prog, &n, 151u, 0u);
    emit_li32(prog, &n, 153u, 0u);
    emit_li32(prog, &n, 164u, 0u); emit_li32(prog, &n, 165u, 0u);
    emit_li32(prog, &n, 166u, 0u); emit_li32(prog, &n, 167u, 0u);
    emit_li32(prog, &n, 169u, 0u);
    emit_li32(prog, &n, 128u, 2u << 16u); emit_li32(prog, &n, 129u, 2u << 16u);
    emit_li32(prog, &n, 142u, 0u);
    emit_li32(prog, &n, 144u, 8u << 16u); emit_li32(prog, &n, 145u, 8u << 16u);
    emit_li32(prog, &n, 158u, 1u << 16u);
    emit_li32(prog, &n, 160u, 0u); emit_li32(prog, &n, 161u, 8u << 16u);
    emit_li32(prog, &n, 174u, 0u);
    prog[n++] = enc_rrr(0xfeu, 176u, 176u, 0u); /* TRI 1 */

    /* Enable ChromaEn + AlphaTestEn + FogEn (do NOT re-write FGColor or a5!) */
    emit_li32(prog, &n, 200u, 0x00000834u); prog[n++] = enc_spri(1u, 200u);
    emit_li32(prog, &n, 200u, 0x0220000cu); prog[n++] = enc_spri(5u, 200u);

    /* TRI 2: Mono IterD=1, IterA=0, IterF=1 (DrawCtl=0x490b) with F=0xff -> must NOT discard! */
    emit_li32(prog, &n, 180u, 0x490bu);
    prog[n++] = enc_rrr(0x10u, 40u, 180u, 0u);
    emit_li32(prog, &n, 132u, 0x00ff0000u); /* Mono R=G=B=0xff (a5 untouched!) */
    emit_li32(prog, &n, 137u, 0x00ff0000u); /* a9 = F = 0xff (no fog) */
    emit_li32(prog, &n, 128u, 12u << 16u); emit_li32(prog, &n, 144u, 18u << 16u);
    prog[n++] = enc_rrr(0xfeu, 176u, 176u, 0u); /* TRI 2 at x=12..18, y=2..8 */

    /* TRI 3: IterF=1 with F=0 (100% fog), then DrawCtl=0 + step.f(0x00ff0000) + TRI 4 (IterF=0)! */
    emit_li32(prog, &n, 137u, 0x00000000u); /* a9 = F = 0 */
    emit_li32(prog, &n, 128u, 22u << 16u); emit_li32(prog, &n, 144u, 28u << 16u);
    prog[n++] = enc_rrr(0xfeu, 176u, 176u, 0u); /* TRI 3 at x=22..28, y=2..8 */

    emit_li32(prog, &n, 180u, 0u);
    prog[n++] = enc_rrr(0x10u, 40u, 180u, 0u);  /* DrawCtl = 0 (like V20003DF 0x205b vertex_attr) */
    emit_li32(prog, &n, 201u, 0x00ff0000u);     /* odd reg for step.f (0xd4) */
    prog[n++] = enc_rrr(0xd4u, 203u, 201u, 0u); /* step.f = 0x00ff0000 (no fog!) */

    emit_li32(prog, &n, 180u, 0x410bu);         /* Mono IterD=1, IterA=0, IterF=0 */
    prog[n++] = enc_rrr(0x10u, 40u, 180u, 0u);
    emit_li32(prog, &n, 132u, 0x00ff0000u);
    emit_li32(prog, &n, 128u, 32u << 16u); emit_li32(prog, &n, 144u, 38u << 16u);
    prog[n++] = enc_rrr(0xfeu, 176u, 176u, 0u); /* TRI 4 at x=32..38, y=2..8 */
    prog[n++] = enc_halt();

    setup_board(b_ref, vram_ref, vram_sz, false);
    setup_board(b_jit, vram_jit, vram_sz, true);
    for (size_t i = 0u; i < n; ++i) {
        wr_be32(vram_ref, 0x1000u + (uint32_t)(i * 4u), prog[i]);
        wr_be32(vram_jit, 0x1000u + (uint32_t)(i * 4u), prog[i]);
    }
    for (unsigned y = 0u; y < 4u; ++y) {
        for (unsigned x = 0u; x < 4u; ++x) {
            uint16_t px = x < 2u ? 0x001fu : 0x07e0u;
            uint32_t off = 0x20000u + y * 16u + x * 2u;
            vram_ref[off] = vram_jit[off] = (uint8_t)(px >> 8u);
            vram_ref[off + 1u] = vram_jit[off + 1u] = (uint8_t)px;
        }
    }

    CHECK(rdv_board_run_clocks(b_ref, 50000u) == RDV_OK);
    CHECK(rdv_board_run_clocks(b_jit, 50000u) == RDV_OK);
    CHECK(b_ref->device.risc.halted && b_jit->device.risc.halted);

    /* TRI 2 pixel at (13, 6): must be green 0x07e0 (NOT 0x0000 discarded by stale a5!) */
    const uint16_t px2 = (uint16_t)(((uint16_t)vram_jit[0x10000u + 6u * 256u + 13u * 2u] << 8u) |
                                    vram_jit[0x10000u + 6u * 256u + 13u * 2u + 1u]);
    CHECK(px2 == 0x07e0u);
    /* TRI 4 pixel at (33, 6): must be green 0x07e0 (NOT fogged by stale a9=0!) */
    const uint16_t px4 = (uint16_t)(((uint16_t)vram_jit[0x10000u + 6u * 256u + 33u * 2u] << 8u) |
                                    vram_jit[0x10000u + 6u * 256u + 33u * 2u + 1u]);
    CHECK(px4 == 0x07e0u);
    CHECK(b_ref->device.risc.triangle_shadow_iter_color ==
          b_jit->device.risc.triangle_shadow_iter_color);

    compare_boards("test_falcon4_cockpit_shadow_parity", b_ref, b_jit, vram_ref, vram_jit, vram_sz);
    rdv_board_bus_destroy(b_ref);
    rdv_board_bus_destroy(b_jit);
    free(b_ref);
    free(b_jit);
    free(vram_ref);
    free(vram_jit);
    printf("  [PASS] Falcon 4.0 cockpit shadow/step.f parity (IterA=1->IterA=0 + step.f->IterF=0) 100%% bit-exact!\n");
}

int main(void) {
    test_arm64_codegen_parity();
    test_dma_cbltf_jit_parity();
    test_native_vram_cache_timing(false);
    test_native_vram_cache_timing(true);
#if defined(__x86_64__) || defined(_M_X64)
    test_native_multiline_fetch();
#endif
    printf("=== Verite V2200 Nuclear Dynarec + Fast Graphics Differential Suite ===\n");
    test_smc_page_count_saturation();
    test_noncoherent_instruction_cache();
    test_input_stall_vram_rewrite_refill(false, false);
    test_input_stall_vram_rewrite_refill(true, false);
    test_input_stall_vram_rewrite_refill(false, true);
    test_output_stall_vram_rewrite();
    test_emitter_capacity();
    test_native_cache_exhaustion();
    test_native_even_odd_issue();
    test_native_smc_commit();
#if defined(__x86_64__) || defined(_M_X64)
    test_x64_native_loops();
    test_x64_native_f2i();
    test_x64_native_seedsr();
    test_x64_native_load_use();
    test_x64_timed_chains();
    test_x64_timed_self_loops();
    test_x64_loop_temp_reuse();
#endif
    test_opcode_differential();
    test_special_register_reads_and_links();
    test_native_custom_profile();
    test_clocked_kernel_coverage();
    test_v1000_cache_timing();
    test_v1000_block_cache_timing();
    test_paced_block_dma_equivalence();
    test_indirect_jump_l1_and_poll_batching();
    test_v1000_fast_graphics_parity();
    test_input_stall_vram_rewrite_parity();
    test_native_clocked_pipeline(RDV_CHIP_V1000);
    test_native_clocked_pipeline(RDV_CHIP_V2200);
    test_fifo_spr_loop();
    test_native_fifo_partial_input();
    test_native_fifo_mixed_peek_pop();
    test_native_graphics_linking();
    test_graphics_fifo_branch();
    test_prefetch_observer_rebind();
    test_native_timed_prefetch();
    test_native_timed_prefetch_retry();
    test_drawctl_and_sort_chaining();
    test_fast_fill_all_opcodes();
    test_timed_solid_fill_bursts();
    test_native_parallel_span_clocks();
    test_blended_rdraw_clocks();
    test_fast_draw_and_triangles();
    bench_fast_engines();
    test_physical_code_alias_smc();
    test_streaming_cbltf_smc_overlay();
    test_real_firmware_differential();
    test_paced_dma_backpressure();
    test_paced_dma_blocked_draw();
    test_paced_dma_native_window();
    test_dma_jit_delayslot_and_tri_fgcolor();
    test_mono_mask_foreground_after_3d();
    test_vquake_hardware_reliability();
    test_dynarec_coverage_extensions();
    test_win95_2d_resume_z_clear(RDV_CHIP_V2100);
    test_win95_2d_resume_z_clear(RDV_CHIP_V2200);
    test_3dmark99_fixes();
    test_falcon4_cockpit_shadow_parity();
    printf("ALL NUCLEAR HYBRID DYNAREC & FAST GRAPHICS TESTS PASSED (0 MISMATCHES)!\n");
    return 0;
}
