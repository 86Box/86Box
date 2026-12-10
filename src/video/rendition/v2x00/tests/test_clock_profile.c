/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-083: independent numeric examples from V2200 Table 5.15b.
 */
#include "rdv2x/clock_profile.h"
#include "rdv2x/board_bus.h"
#include "rdv2x/memory_fabric.h"
#include "rdv2x/pixel_registers.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static void wr_be32(uint8_t *mem, unsigned address, uint32_t value) {
    mem[address] = (uint8_t)(value >> 24u);
    mem[address + 1u] = (uint8_t)(value >> 16u);
    mem[address + 2u] = (uint8_t)(value >> 8u);
    mem[address + 3u] = (uint8_t)value;
}

static uint64_t run_native_fill_case(unsigned mclk_num, bool do_fill, bool timed) {
    const size_t vram_size = 256u * 1024u;
    uint8_t *vram = (uint8_t *)calloc(1u, vram_size);
    rdv_board_bus board;
    const rdv_fabric_profile profile = {
        .line_bytes = 32u,
        .i_sets = 64u,
        .d_sets = 64u,
        .banks = 2u,
        .bank_bit = 10u,
        .row_bit = 11u,
        .mclk_numerator = mclk_num,
        .mclk_denominator = 1u,
        .hit_cycles = 1u,
        .row_hit_mclks = 2u,
        .row_miss_mclks = 5u,
        .precharge_mclks = 2u,
        .burst_mclks = 2u,
        .pixel_burst_bytes = timed ? 64u : 0u,
        .native_cache_timing = timed,
        .sgram_block_fill = timed
    };
    const uint32_t program[] = {
        (0x10u << 24u),
        (0x10u << 24u),
        (0x10u << 24u),
        (0x10u << 24u),
        0x10b40027u, /* mov r180, Timer */
        0u,          /* replaced below: fill or NOP */
        0x10b50027u, /* mov r181, Timer */
        0x10b60025u, /* mov r182, Flag */
        0x6du << 24u /* halt */
    };
    assert(vram);
    assert(rdv_board_bus_init(&board, RDV_CHIP_V2200, vram, vram_size, NULL, 0u, &profile) ==
           RDV_OK);
    board.device.risc.strict_hazards = false;
    board.device.mem.wrap_local = true;
    rdv_pixel_registers_apply_hardware_defaults(&board.pixel_state);
    rdv_software_graphics_apply_hardware_defaults(&board.software_graphics);
    board.software_graphics.sgram = timed;
    rdv_board_jit_bind_hardware_mode(&board);
    board.device.risc.gpr[128] = 2u;      /* 16 bpp */
    board.device.risc.gpr[129] = UINT32_MAX; /* enable every destination byte */
    board.device.risc.gpr[130] = 0x12341234u; /* packed fill color */
    board.device.risc.gpr[144] = 0x8000u; /* destination */
    board.device.risc.gpr[145] = 1984u;   /* maximum valid fast solid-fill length */
    board.device.risc.gpr[150] = 256u;    /* stride */
    rdv_risc_host_start(&board.device.risc, 0x1000u);
    board.risc_held = false;
    board.risc_reset_armed = false;
    board.native[0x48] = 0u;
    board.device.risc.host_hold = false;
    for (unsigned i = 0u; i < sizeof(program) / sizeof(program[0]); ++i)
        wr_be32(vram, 0x1000u + i * 4u, program[i]);
    wr_be32(vram, 0x1000u + 5u * 4u,
            do_fill ? ((0xe8u << 24u) | (144u << 16u) | (144u << 8u) | 150u)
                    : (0x10u << 24u)); /* same instruction count without fill */
    const rdv_result run_result = rdv_board_run_clocks(&board, 100000u);
    if (run_result != RDV_OK)
        fprintf(stderr, "native fill case failed: mclk=%u fill=%u result=%d pc=%08x error=%d halted=%u faulted=%u cycles=%llu\n",
                mclk_num, (unsigned)do_fill, run_result, board.device.risc.fetch_pc,
                board.device.risc.last_error, (unsigned)board.device.risc.halted,
                (unsigned)board.device.risc.faulted,
                (unsigned long long)board.device.risc.cycles);
    assert(run_result == RDV_OK);
    assert(board.device.risc.halted && !board.device.risc.faulted);
    if (timed && do_fill) {
        const uint32_t launch = board.device.risc.gpr[181] - board.device.risc.gpr[180];
        assert(launch > 0u && launch < 16u);
        assert(board.device.risc.gpr[182] & 2u);
        assert(vram[0x8000u] == 0x12u && vram[0x8001u] == 0x34u);
        assert(vram[0x8000u + 3966u] == 0x12u && vram[0x8000u + 3967u] == 0x34u);
    }
    const uint64_t cycles = board.device.risc.cycles;
    rdv_board_bus_destroy(&board);
    free(vram);
    return cycles;
}

static void clock_overrides(uint32_t raw) {
    rdv_clock_profile guest, forced;
    uint64_t phase = 0u;
    unsigned ticks;
    assert(rdv_clock_decode(raw, &guest) == RDV_OK);
    rdv_clock_override(&guest, 100000u, 0u, &forced);
    assert(rdv_clock_system_hz(&forced) == 100000u);
    assert(rdv_clock_memory_hz(&forced) == rdv_clock_memory_hz(&guest));
    rdv_clock_override(&guest, 0u, 2000000000u, &forced);
    assert(rdv_clock_system_hz(&forced) == rdv_clock_system_hz(&guest));
    assert(rdv_clock_memory_hz(&forced) == 2000000000u);
    rdv_clock_override(&guest, 100000u, 2000000000u, &forced);
    assert(forced.memory_ratio_num == 20000u && forced.memory_ratio_den == 1u);
    assert(rdv_clock_budget(&forced, 1u, &phase, &ticks) == RDV_OK && ticks == 0u);
    assert(rdv_clock_budget(&forced, 9u, &phase, &ticks) == RDV_OK && ticks == 1u && phase == 0u);
    rdv_clock_override(&guest, 2000000000u, 100000u, &forced);
    assert(forced.memory_ratio_num == 1u && forced.memory_ratio_den == 20000u);
    assert(rdv_clock_budget(&forced, 50u, &phase, &ticks) == RDV_OK && ticks == 100000u);
    assert(rdv_clock_memory_transfer_clocks(7936u, 8u, forced.memory_ratio_num,
                                           forced.memory_ratio_den, &ticks) == RDV_OK);
    assert(ticks == 19840000u);
    rdv_clock_override(&guest, 0u, 0u, &forced);
    assert(rdv_clock_system_hz(&forced) == rdv_clock_system_hz(&guest));
    assert(rdv_clock_memory_hz(&forced) == rdv_clock_memory_hz(&guest));
    assert(forced.memory_ratio_num == 4u && forced.memory_ratio_den == 3u);
}

int main(void) {
    rdv_fabric fabric;
    rdv_fabric_profile memory_profile = {0};
    rdv_clock_profile p;
    uint64_t phase = 0u, sum = 0u;
    unsigned ticks, i;
    const uint32_t normal = 70u | (4u << 9u) | (3u << 13u) | (5u << 17u);
    clock_overrides(normal);
    assert(rdv_clock_decode(normal, &p) == RDV_OK);
    assert(!p.assumed_reset);
    assert(rdv_clock_system_hz(&p) == 50113000u);
    assert(p.memory_ratio_num == 4u && p.memory_ratio_den == 3u);
    assert(!p.phase_out_of_range && !p.vco_out_of_range);
    for (i = 0; i < 1000000u; ++i) {
        assert(rdv_clock_budget(&p, 1u, &phase, &ticks) == RDV_OK);
        sum += ticks;
    }
    assert(sum == 50113000u && phase == 0u);
    assert(rdv_clock_decode(58u | (2u << 9u) | (2u << 13u) | (5u << 17u), &p) == RDV_OK);
    assert(rdv_clock_system_hz(&p) == 83044400u);
    assert(p.memory_ratio_num == 1u && p.memory_ratio_den == 1u);
    assert(rdv_clock_decode(0x6002480eu, &p) == RDV_OK);
    assert(!p.assumed_reset && p.phase_out_of_range);
    assert(rdv_clock_system_hz(&p) == 50113000u);
    assert(p.memory_ratio_num == 2u && p.memory_ratio_den == 1u);
    /* Captured from RendClk at 30/60 and 75/150 MHz respectively. */
    assert(rdv_clock_decode(0x00064819u, &p) == RDV_OK);
    assert(!p.assumed_reset && p.vco_out_of_range);
    assert(rdv_clock_system_hz(&p) == 29829166u);
    assert(p.numerator_hz / p.memory_divisor == 59658333u);
    assert(rdv_clock_decode(0x00024815u, &p) == RDV_OK);
    assert(!p.assumed_reset && p.vco_out_of_range);
    assert(rdv_clock_system_hz(&p) == 75169500u);
    assert(p.numerator_hz / p.memory_divisor == 150339000u);
    assert(rdv_clock_decode(normal | (1u << 25u), &p) == RDV_OK && !p.assumed_reset);
    assert(rdv_clock_decode(0x008a443au, &p) == RDV_OK && !p.assumed_reset);
    assert(rdv_clock_system_hz(&p) == 7159000u && rdv_clock_memory_hz(&p) == 7159000u);
    assert(p.memory_ratio_num == 1u && p.memory_ratio_den == 1u);
    assert(!p.phase_out_of_range && !p.vco_out_of_range);
    assert(rdv_clock_decode(normal | (1u << 23u) | (1u << 24u), &p) == RDV_OK);
    assert(rdv_clock_system_hz(&p) == 3579500u && p.memory_ratio_num == 4u &&
           p.memory_ratio_den == 3u);
    assert(rdv_clock_decode(0u, &p) == RDV_OK && p.assumed_reset);
    /* Reject inverted clock domains and outputs beyond the modeled range. */
    assert(rdv_clock_decode(70u | (2u << 9u) | (3u << 13u) | (5u << 17u), &p) == RDV_OK &&
           p.assumed_reset);
    assert(rdv_clock_decode(1u | (2u << 9u) | (2u << 13u) | (5u << 17u), &p) == RDV_OK &&
           p.assumed_reset);
    assert(rdv_clock_decode(63u | (2u << 9u) | (2u << 13u) | (1u << 17u), &p) == RDV_OK &&
           p.assumed_reset);
    phase = UINT64_MAX;
    assert(rdv_clock_budget(&p, 1u, &phase, &ticks) == RDV_ERR_CONFIG);
    phase = 0u;
    assert(rdv_clock_budget(&p, 1000001u, &phase, &ticks) == RDV_ERR_CONFIG);
    assert(rdv_clock_decode(normal, NULL) == RDV_ERR_CONFIG);
    /* A 64-bit transfer moves four 16-bit pixels per MClk. A 16-pixel fill
     * therefore needs two SClks at 2:1 and four SClks at 1:1. */
    assert(rdv_clock_memory_transfer_clocks(32u, 8u, 2u, 1u, &ticks) == RDV_OK && ticks == 2u);
    assert(rdv_clock_memory_transfer_clocks(32u, 8u, 1u, 1u, &ticks) == RDV_OK && ticks == 4u);
    assert(rdv_clock_memory_transfer_clocks(12u, 8u, 4u, 3u, &ticks) == RDV_OK && ticks == 2u);
    assert(rdv_clock_memory_transfer_clocks(0u, 8u, 4u, 3u, &ticks) == RDV_OK && ticks == 0u);
    assert(rdv_clock_memory_transfer_clocks(1u, 0u, 4u, 3u, &ticks) == RDV_ERR_CONFIG);
    /* End-to-end: same native JIT program and instruction fetch traffic at each
     * ratio; subtract the no-fill run to isolate the MClk-sensitive fill cost. */
    {
        const uint64_t base_1x = run_native_fill_case(1u, false, false);
        const uint64_t fill_1x = run_native_fill_case(1u, true, false);
        const uint64_t base_2x = run_native_fill_case(2u, false, false);
        const uint64_t fill_2x = run_native_fill_case(2u, true, false);
        assert(fill_1x > base_1x && fill_2x > base_2x);
        assert(fill_1x - base_1x > fill_2x - base_2x);
        printf("native fill incremental guest cycles: MClk/SClk 1:1=%llu, 2:1=%llu\n",
               (unsigned long long)(fill_1x - base_1x),
               (unsigned long long)(fill_2x - base_2x));
    }
    (void)run_native_fill_case(1u, true, true);
    memory_profile.line_bytes = 16u;
    memory_profile.i_sets = 4u;
    memory_profile.d_sets = 4u;
    memory_profile.banks = 2u;
    memory_profile.bank_bit = 4u;
    memory_profile.row_bit = 12u;
    memory_profile.mclk_numerator = 1u;
    memory_profile.mclk_denominator = 1u;
    memory_profile.row_hit_mclks = 2u;
    memory_profile.row_miss_mclks = 4u;
    memory_profile.burst_mclks = 2u;
    assert(rdv_fabric_init(&fabric, &memory_profile) == RDV_OK);
    fabric.bank[0].busy_until = 30u;
    fabric.bus_busy_until = 30u;
    fabric.next_refresh = 60u;
    /* 30 SClks becomes 40 MClks at 4:3, preserving queued deadlines. */
    assert(rdv_fabric_reclock(&fabric, 4u, 3u) == RDV_OK);
    assert(fabric.bank[0].busy_until == 40u && fabric.bus_busy_until == 40u);
    assert(fabric.next_refresh == 80u);
    assert(rdv_fabric_reclock(&fabric, 1u, 1u) == RDV_OK);
    assert(fabric.bank[0].busy_until == 30u && fabric.next_refresh == 60u);
    assert(rdv_fabric_reclock(&fabric, 0u, 1u) == RDV_ERR_CONFIG);
    assert(fabric.cfg.mclk_numerator == 1u && fabric.bus_busy_until == 30u);
    fabric.next_refresh = UINT64_MAX;
    assert(rdv_fabric_reclock(&fabric, 4u, 3u) == RDV_ERR_CONFIG);
    assert(fabric.cfg.mclk_numerator == 1u && fabric.bus_busy_until == 30u);
    assert(rdv_fabric_init(&fabric, &memory_profile) == RDV_OK);
    {
        const uint64_t now = UINT64_C(100000000000);
        uint64_t ready;
        fabric.bus_busy_until = now;
        assert(rdv_fabric_reclock(&fabric, 1999900001u, 2000000000u) == RDV_OK);
        assert(fabric.bus_busy_until == UINT64_C(99995000050));
        assert(rdv_fabric_request(&fabric, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0u, 4u, now,
                                  &ready) == RDV_OK);
        assert(ready > now && ready < now + 20u);
    }
    puts("clock profile: documented ratios and inferred scheduler checks passed");
    return 0;
}
