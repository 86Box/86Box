/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-044 RDV-EVID-045 RDV-EVID-046 RDV-EVID-047 RDV-EVID-048 RDV-EVID-049: software-contract
 * checks, not silicon timing vectors.
 */
#include "rdv2x/device.h"
#include "rdv2x/memory_fabric.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define INS(op, d, s2, s1)                                                                         \
    (((uint32_t)(op) << 24) | ((uint32_t)(d) << 16) | ((uint32_t)(s2) << 8) | (uint32_t)(s1))
#define LI(d, imm) INS(0x76u, d, ((imm) >> 8) & 255u, (imm) & 255u)
#define HALT 0x6d000000u

static rdv_fabric_profile profile(void) {
    rdv_fabric_profile p;
    memset(&p, 0, sizeof(p));
    p.line_bytes = 16;
    p.i_sets = 8;
    p.d_sets = 8;
    p.banks = 2;
    p.bank_bit = 4;
    p.row_bit = 9;
    p.mclk_numerator = 2;
    p.mclk_denominator = 1;
    p.hit_cycles = 0;
    p.row_hit_mclks = 2;
    p.row_miss_mclks = 7;
    p.precharge_mclks = 3;
    p.burst_mclks = 2;
    return p;
}
static uint64_t request(rdv_fabric *f, rdv_fabric_master master, rdv_access_kind kind,
                        uint32_t address, unsigned bytes, uint64_t cycle) {
    uint64_t ready = 0;
    assert(rdv_fabric_request(f, master, kind, address, bytes, cycle, &ready) == RDV_OK);
    assert(ready >= cycle);
    return ready;
}
static void test_scanout_and_graphics_share_service(void) {
    rdv_fabric f;
    rdv_fabric_profile p = profile();
    const rdv_fabric_scanout mode = {
        .line_q8 = 128u * 256u, .refill_q8 = 32u * 256u,
        .base_a = 0x400u, .base_b = 0x800u, .pitch = 128u, .address_mask = 0xffffu,
        .bytes = 128u, .fifo_bytes = 64u, .active_lines = 2u, .total_lines = 4u,
        .alternate = true,
    };
    uint64_t ready;
    p.pixel_burst_bytes = 64u;
    assert(rdv_fabric_init(&f, &p) == RDV_OK);
    rdv_fabric_set_scanout(&f, &mode, 0u, 0u, true);
    assert(rdv_fabric_reserve_graphics(&f, RDV_MASTER_PIXEL, 0x200u, 0u, 64u, 5u, &ready) == RDV_OK);
    assert(ready == 17u && f.stats.pixel_bursts == 1u && f.stats.pixel_bytes == 64u);
    assert(f.stats.requests[RDV_MASTER_SCANOUT] == 1u && f.stats.row_misses == 2u);
    assert(request(&f, RDV_MASTER_PCI, RDV_ACCESS_READ, 0x1000u, 4u, 5u) > ready);
    assert(f.stats.requests[RDV_MASTER_SCANOUT] == 2u);
    (void)request(&f, RDV_MASTER_DMA, RDV_ACCESS_READ, 0x1000u, 4u, 90u);
    assert(f.stats.requests[RDV_MASTER_SCANOUT] == 4u);
    (void)request(&f, RDV_MASTER_DMA, RDV_ACCESS_READ, 0x1000u, 4u, 180u);
    assert(f.stats.requests[RDV_MASTER_SCANOUT] == 4u); /* Vertical blank. */
    (void)request(&f, RDV_MASTER_DMA, RDV_ACCESS_READ, 0x10u, 4u, 256u);
    assert(f.stats.requests[RDV_MASTER_SCANOUT] == 5u && f.bank[0].open_row == 4u);

    assert(rdv_fabric_init(&f, &p) == RDV_OK);
    rdv_fabric_set_scanout(&f, &mode, 0u, 0u, true);
    assert(rdv_fabric_configure_memctl(&f, 0u, 1u << 1u, 4u) == RDV_OK);
    assert(rdv_fabric_reserve_graphics(&f, RDV_MASTER_FILL, 0x200u, 0u, 64u, 5u, &ready) == RDV_OK);
    assert(ready == 13u && f.stats.requests[RDV_MASTER_SCANOUT] == 0u);
    assert(rdv_fabric_reserve_graphics(&f, RDV_MASTER_TRIANGLE, 0x200u, 0u, 64u, ready, &ready) == RDV_OK);
    assert(ready == 18u && f.stats.row_hits == 1u);
    assert(rdv_fabric_reserve_graphics(&f, RDV_MASTER_TRIANGLE, 0x3f8u, 0x3ffu, 16u, ready,
                                        &ready) == RDV_OK);
    assert(f.stats.pixel_bursts == 4u && f.bank[0].open_row == 0u && f.bank[1].open_row == 1u);
}

static void test_misses_hits_merging_and_collisions(void) {
    rdv_fabric f;
    rdv_fabric_profile p = profile();
    uint64_t a, b, c, d, e;
    p.hit_cycles = 1u;
    assert(rdv_fabric_init(&f, &p) == RDV_OK);
    rdv_fabric_set_icache_enabled(&f, true);
    a = request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0x00u, 4, 1);
    b = request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0x04u, 4, 2);
    assert(a > 1 && b == a); /* same outstanding cache-line fill merges */
    c = request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0x08u, 4, a);
    assert(c == a); /* a ready cache-line hit */
    d = request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0x10u, 4, 2);
    e = request(&f, RDV_MASTER_PIXEL, RDV_ACCESS_READ, 0x20u, 4, 2);
    assert(d > a && e > d);
    assert(f.stats.i_misses == 1u && f.stats.i_hits == 2u);
    assert(f.stats.d_misses == 1u && f.stats.merged_misses == 1u);
    assert(f.stats.bus_conflicts >= 2u && f.stats.row_misses >= 1u);
    assert(request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0x14u, 4, d) == d + 1u);
    assert(f.stats.requests[RDV_MASTER_PIXEL] == 1u);
}
static void test_instruction_completion_delay(void) {
    rdv_fabric f;
    rdv_fabric_profile p = profile();
    p.mclk_numerator = 1u;
    p.i_line_bytes = 32u;
    p.row_miss_mclks = 4u;
    p.i_refill_mclks = 16u;
    p.i_bypass_mclks = 20u;
    assert(rdv_fabric_init(&f, &p) == RDV_OK);
    rdv_fabric_set_icache_enabled(&f, true);
    /* Open the rows for the two memory beats and leave the instruction cache cold. */
    (void)request(&f, RDV_MASTER_PCI, RDV_ACCESS_READ, 0x20u, 32u, 0u);
    const uint64_t start = 32u;
    const uint64_t ready = request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0x20u, 4u, start);
    assert(ready == start + 24u && f.bus_busy_until == start + 8u);
    assert(request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0x24u, 4u, start + 10u) == ready);
    assert(request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0x28u, 4u, ready) == ready);
    assert(request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0x20u, 4u, ready) == ready + 4u);

    rdv_fabric_set_icache_enabled(&f, false);
    const uint64_t first = request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0x20u, 4u, 64u);
    assert(first == 88u && f.bus_busy_until == 68u);
    assert(request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0x24u, 4u, first) == 112u);
    assert(f.stats.i_misses == 1u && f.stats.i_hits == 2u);
}

static void test_data_read_completion_delay(void) {
    rdv_fabric f;
    rdv_fabric_profile p = profile();
    p.hit_cycles = 1u;
    p.shared_line_bytes = 16u;
    p.row_miss_mclks = 4u;
    p.d_read_miss_mclks = 14u;
    p.d_read_bypass_mclks = 10u;

    for (unsigned ratio = 1u; ratio <= 2u; ++ratio) {
        p.mclk_numerator = ratio;
        assert(rdv_fabric_init(&f, &p) == RDV_OK);
        rdv_fabric_set_icache_enabled(&f, true);
        /* The PCI read opens the row. RISC and PCI share the data buffer. */
        assert(request(&f, RDV_MASTER_PCI, RDV_ACCESS_READ, 0u, 4u, 0u) == 6u / ratio);
        const uint64_t start = 32u;
        const uint64_t ready = request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0x20u, 4u, start);
        const uint64_t buffer_ready = start + 4u / ratio;
        assert(ready == start + 18u / ratio && f.bus_busy_until == start * ratio + 4u);
        assert(request(&f, RDV_MASTER_PCI, RDV_ACCESS_READ, 0x24u, 4u, start) == buffer_ready);
        assert(request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0x28u, 4u, ready) == ready + 1u);
        const uint64_t prefetched =
            request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_PREFETCH, 0x40u, 4u, ready);
        assert(prefetched == ready + 4u / ratio);
        assert(request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0x40u, 4u, prefetched) ==
               prefetched + 1u);
        rdv_fabric_set_icache_enabled(&f, false);
        assert(request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0x40u, 4u, 64u) == 65u);
        assert(request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0x60u, 4u, 64u) ==
               64u + 28u / ratio);
        assert(f.bus_busy_until == 64u * ratio + 4u);
    }
}

static void test_observed_row_and_sgram_block_costs(void) {
    rdv_fabric f;
    rdv_fabric_profile p = profile();
    uint64_t ready;
    p.mclk_numerator = 1u;
    p.row_bit = 11u;
    p.row_miss_mclks = 5u;
    p.pixel_burst_bytes = 64u;
    assert(rdv_fabric_init(&f, &p) == RDV_OK);
    assert(request(&f, RDV_MASTER_PCI, RDV_ACCESS_WRITE, 0x410u, 4u, 0u) == 7u);
    assert(request(&f, RDV_MASTER_PCI, RDV_ACCESS_WRITE, 0x610u, 4u, 10u) == 14u);
    assert(request(&f, RDV_MASTER_PCI, RDV_ACCESS_WRITE, 0x810u, 4u, 20u) == 30u);
    assert(request(&f, RDV_MASTER_PCI, RDV_ACCESS_WRITE, 0x840u, 4u, 32u) == 39u);
    assert(rdv_fabric_reserve_sgram_fill(&f, 0x810u, 64u, 40u, &ready) == RDV_OK);
    assert(ready == 48u && f.stats.pixel_bursts == 2u);
    assert(rdv_fabric_configure_memctl(&f, 1u, 1u << 8u, 4u) == RDV_OK);
    assert(rdv_fabric_reserve_sgram_fill(&f, 0x810u, 64u, 48u, &ready) == RDV_OK);
    assert(ready == 54u && f.stats.pixel_bursts == 4u);
}

static void test_external_write_and_direct_write_contract(void) {
    uint8_t ram[256] = {0};
    rdv_memory mem = {0};
    rdv_fabric f;
    rdv_fabric_profile p = profile();
    uint64_t time;
    mem.local = ram;
    mem.local_bytes = sizeof(ram);
    assert(rdv_fabric_init(&f, &p) == RDV_OK);
    assert(rdv_fabric_attach(&f, &mem) == RDV_OK);
    rdv_fabric_set_icache_enabled(&f, true);
    assert(rdv_fabric_attach(&f, &mem) == RDV_ERR_CONFIG);
    time = request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0, 4, 1);
    (void)request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0, 4, time);
    assert(f.stats.i_hits == 1);
    assert(rdv_memory_write(&mem, 0, 4, 0x76300001u) == RDV_OK);
    assert(f.stats.invalidations >= 2);
    (void)request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0, 4, time + 10u);
    assert(f.stats.i_misses == 2u);
    ram[1] = 0x55u; /* this bypasses the observer */
    rdv_fabric_invalidate(&f, 1, 1);
    assert(!f.i_line[0].valid);
    rdv_fabric_detach(&f);
    assert(mem.write_observer == NULL);
}
static void test_line_crossing_bank_rows_and_refresh(void) {
    rdv_fabric f;
    rdv_fabric_profile p = profile();
    uint64_t one, two;
    p.refresh_interval_mclks = 12;
    p.refresh_duration_mclks = 3;
    assert(rdv_fabric_init(&f, &p) == RDV_OK);
    one = request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0x08, 16, 1);
    assert(f.stats.d_misses == 2u);
    assert(f.stats.row_misses == 2u);
    assert(one > 1u);
    two = request(&f, RDV_MASTER_DMA, RDV_ACCESS_WRITE, 0x400, 16, one + 30);
    assert(two > one && f.stats.refresh_events > 0);
    assert(f.stats.uncached_requests == 1u);
}
static void test_programmed_refresh_and_pending_queue(void) {
    rdv_fabric f;
    rdv_fabric_profile p = profile();
    p.mclk_numerator = p.mclk_denominator = 1u;
    p.refresh_interval_mclks = 1567u;
    p.refresh_duration_mclks = 3u;
    p.pixel_burst_bytes = 64u;
    assert(rdv_fabric_init(&f, &p) == RDV_OK);
    const uint32_t ctl = (2u << 16u) | (1u << 13u);
    assert(rdv_fabric_configure_memctl(&f, ctl, 0u, 4u) == RDV_OK);
    rdv_fabric_program_refresh(&f, 0u);
    assert(f.cfg.refresh_interval_mclks == 95u && f.next_refresh == 95u);
    rdv_fabric_set_blank(&f, false);
    uint64_t ready;
    assert(rdv_fabric_reserve_graphics(&f, RDV_MASTER_FILL, 0u, 0u, 64u, 200u, &ready) == RDV_OK);
    assert(ready == 215u && f.refresh_pending == 2u && f.stats.refresh_events == 0u);
    rdv_fabric_set_blank(&f, true);
    assert(rdv_fabric_reserve_graphics(&f, RDV_MASTER_FILL, 0u, 0u, 64u, ready, &ready) == RDV_OK);
    assert(ready == 236u && f.refresh_pending == 0u && f.stats.refresh_events == 2u);

    assert(rdv_fabric_configure_memctl(&f, 0u, 1u << 11u, 4u) == RDV_OK);
    rdv_fabric_program_refresh(&f, ready);
    assert(f.cfg.refresh_interval_mclks == 31u && f.next_refresh == ready + 31u);
    (void)request(&f, RDV_MASTER_PCI, RDV_ACCESS_READ, 0u, 4u, 2000u);
    assert(f.refresh_pending == 32u && f.stats.refresh_events == 2u);
    assert(rdv_fabric_configure_memctl(&f, 1u << 15u, 0u, 4u) == RDV_OK);
    (void)request(&f, RDV_MASTER_PCI, RDV_ACCESS_READ, 0u, 4u, 2010u);
    assert(f.refresh_pending == 0u && f.stats.refresh_events == 2u);
}
static void test_invalid_configuration_and_wrap(void) {
    rdv_fabric f;
    rdv_fabric_profile p = profile();
    uint64_t end;
    p.line_bytes = 24;
    assert(rdv_fabric_init(&f, &p) == RDV_ERR_CONFIG);
    p = profile();
    assert(rdv_fabric_init(&f, &p) == RDV_OK);
    assert(rdv_fabric_request(&f, RDV_MASTER_COUNT, RDV_ACCESS_READ, 0, 4, 0, &end) ==
           RDV_ERR_CONFIG);
    assert(rdv_fabric_request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, UINT32_MAX, 4, 0, &end) ==
           RDV_ERR_CONFIG);
    assert(rdv_fabric_request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0, 4, UINT64_MAX, &end) ==
           RDV_ERR_CONFIG);
    {
        uint64_t rows = f.stats.row_misses;
        end = request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0xfffe0000u, 4, 2);
        assert(end == 2u && f.stats.row_misses == rows);
    }
}
static void emit(rdv_device *dev, unsigned off, uint32_t value) {
    assert(rdv_memory_write(&dev->mem, off, 4, value) == RDV_OK);
}
static uint64_t run_program(bool use_fabric, uint32_t *result) {
    uint8_t ram[512] = {0};
    rdv_device dev;
    rdv_fabric f;
    rdv_fabric_profile p = profile();
    rdv_device_init(&dev, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    emit(&dev, 0, LI(128, 0x100));
    emit(&dev, 4, INS(0x72, 129, 0, 128));
    emit(&dev, 8, INS(0x10, 130, 129, 129));
    emit(&dev, 12, HALT);
    assert(rdv_memory_write(&dev.mem, 0x100, 4, 0x1234) == RDV_OK);
    if (use_fabric) {
        assert(rdv_fabric_init(&f, &p) == RDV_OK);
        assert(rdv_fabric_attach(&f, &dev.mem) == RDV_OK);
        assert(rdv_fabric_bind_risc(&f, &dev.risc) == RDV_OK);
    }
    rdv_risc_host_start(&dev.risc, 0);
    (void)rdv_risc_run(&dev.risc, 500);
    if (dev.risc.faulted)
        fprintf(stderr, "fabric run fault %d at %08x\n", dev.risc.last_error, dev.risc.fault_pc);
    assert(!dev.risc.faulted && dev.risc.halted);
    assert(dev.risc.retired == 4);
    *result = dev.risc.gpr[130];
    if (use_fabric) {
        assert(f.stats.uncached_requests >= 1 && f.stats.d_misses >= 1);
        rdv_risc_bind_timing(&dev.risc, NULL, NULL);
        rdv_fabric_detach(&f);
    }
    return dev.risc.cycles;
}
static void test_icache_flag_and_flush(void) {
    uint8_t ram[256] = {0};
    rdv_device dev;
    rdv_fabric f;
    rdv_fabric_profile p = profile();
    uint64_t start;
    rdv_device_init(&dev, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    assert(rdv_fabric_init(&f, &p) == RDV_OK);
    assert(rdv_fabric_bind_risc(&f, &dev.risc) == RDV_OK);
    (void)request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0, 4, 1);
    (void)request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0, 4, 10);
    assert(f.stats.i_hits == 0 && f.stats.i_misses == 0);
    assert(rdv_risc_write_reg(&dev.risc, 37u, 0) == RDV_OK);
    start = request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0, 4, 20);
    (void)request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0, 4, start);
    assert(f.stats.i_misses == 1 && f.stats.i_hits == 1);
    rdv_fabric_detach(&f);
}
static void test_risc_integration(void) {
    uint32_t a = 0, b = 0;
    uint64_t cycles_a = run_program(false, &a);
    uint64_t cycles_b = run_program(true, &b);
    assert(a == 0x2468u && b == a && cycles_b > cycles_a);
}

enum warm_program { WARM_SCALAR, WARM_VECTOR, WARM_EVEN_ODD };

static bool test_warm_instruction_fetch_throughput(bool steady, enum warm_program program) {
    uint8_t ram[512] = {0};
    rdv_device dev;
    rdv_fabric f;
    rdv_fabric_profile p = profile();
    const bool vector = program == WARM_VECTOR;
    const bool pair = program == WARM_EVEN_ODD;
    const unsigned words = pair ? 96u : 56u;
    const unsigned lines = words / 8u + 1u;
    const unsigned odd_reg = pair ? 133u : 129u;
    p.i_sets = 16u;
    p.i_line_bytes = 32u;
    p.hit_cycles = 1u;
    rdv_device_init(&dev, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    dev.risc.strict_hazards = !steady;
    assert(rdv_risc_write_reg(&dev.risc, 130u, 1u) == RDV_OK);
    const uint32_t add = vector ? INS(0x30u, 128u, 128u, 130u)
                                : pair ? INS(0x10u, 128u, 128u, 130u)
                                       : INS(0x00u, 128u, 128u, 1u);
    for (unsigned i = 0; i < words; ++i)
        emit(&dev, i * 4u, pair && (i & 1u) ? INS(0x00u, 133u, 133u, 2u) : add);
    emit(&dev, words * 4u, HALT);
    assert(rdv_fabric_init(&f, &p) == RDV_OK);
    assert(rdv_fabric_attach(&f, &dev.mem) == RDV_OK);
    assert(rdv_fabric_bind_risc(&f, &dev.risc) == RDV_OK);
    assert(rdv_risc_write_reg(&dev.risc, 37u, 0) == RDV_OK);
    rdv_risc_host_start(&dev.risc, 0);
    (void)rdv_risc_run(&dev.risc, 500u);
    assert(dev.risc.halted && !dev.risc.faulted && dev.risc.gpr[128] == (pair ? words / 2u : words));
    assert(dev.risc.gpr[odd_reg] == (pair || vector ? words : 0u));
    assert(f.stats.i_misses == lines && dev.risc.timing_counters.fetch_wait_cycles > 0u);

    rdv_risc_host_start(&dev.risc, 0);
    (void)rdv_risc_run(&dev.risc, 10u); /* fill the pipeline before sampling */
    const uint64_t retired = dev.risc.retired;
    const uint64_t fetch_wait = dev.risc.timing_counters.fetch_wait_cycles;
    const uint64_t cycles = dev.risc.cycles;
    const uint32_t even = dev.risc.gpr[128], odd = dev.risc.gpr[odd_reg];
    (void)rdv_risc_run(&dev.risc, 32u);
    printf("Warm fetch (%s, %s): %u instructions in %u clocks\n",
           steady ? "steady" : "tick", pair ? "even/odd pairs" : vector ? "vector" : "scalar",
           (unsigned)(dev.risc.retired - retired),
           (unsigned)(dev.risc.cycles - cycles));
    const bool full_rate = dev.risc.cycles - cycles == 32u &&
                           dev.risc.retired - retired == (pair ? 64u : 32u) &&
                           dev.risc.gpr[128] - even == 32u &&
                           dev.risc.gpr[odd_reg] - odd == (pair ? 64u : vector ? 32u : 0u) &&
                           dev.risc.timing_counters.fetch_wait_cycles == fetch_wait &&
                           f.stats.i_misses == lines;
    rdv_fabric_detach(&f);
    return full_rate;
}
static uint32_t prng(uint32_t *state) {
    uint32_t v = *state;
    v ^= v << 13;
    v ^= v >> 17;
    v ^= v << 5;
    return *state = v;
}

static void test_shared_risc_pci_line_buffer(void) {
    rdv_fabric f;
    rdv_fabric_profile p = profile();
    uint64_t ready;
    p.shared_line_bytes = 16u;
    assert(rdv_fabric_init(&f, &p) == RDV_OK);
    ready = request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0x20, 4, 1);
    assert(f.stats.shared_misses == 1u);
    (void)request(&f, RDV_MASTER_PCI, RDV_ACCESS_READ, 0x24, 4, ready);
    assert(f.stats.shared_hits == 1u);
    ready = request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0x30, 4, ready + 1u);
    ready = request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0x20, 4, ready);
    assert(f.stats.shared_misses == 3u && f.stats.d_hits == 0u);
    rdv_fabric_invalidate(&f, 0x24, 4);
    (void)request(&f, RDV_MASTER_PCI, RDV_ACCESS_READ, 0x20, 4, ready + 10);
    assert(f.stats.shared_misses == 4u);
    p.shared_line_bytes = 8u; /* must agree with line-byte granularity */
    assert(rdv_fabric_init(&f, &p) == RDV_ERR_CONFIG);
}

static void test_atomic_rejection(void) {
    rdv_fabric f, before;
    rdv_fabric_profile p = profile();
    uint64_t result = 0x123456789abcdef0ull;
    p.mclk_numerator = p.mclk_denominator = 1;
    assert(rdv_fabric_init(&f, &p) == RDV_OK);
    before = f;
    assert(rdv_fabric_request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0, 4, UINT64_MAX - 3u,
                              &result) == RDV_ERR_CONFIG);
    assert(result == 0x123456789abcdef0ull);
    assert(memcmp(&before, &f, sizeof(f)) == 0);
}

static void test_icache_off_transition(void) {
    rdv_fabric f;
    rdv_fabric_profile p = profile();
    rdv_device dev;
    uint8_t ram[256] = {0};
    uint64_t ready;
    rdv_device_init(&dev, RDV_CHIP_V2200, ram, sizeof(ram), NULL, 0);
    assert(rdv_fabric_init(&f, &p) == RDV_OK);
    assert(rdv_fabric_bind_risc(&f, &dev.risc) == RDV_OK);
    assert(rdv_risc_write_reg(&dev.risc, 37u, 0u) == RDV_OK);
    ready = request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0, 4, 5);
    (void)request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 4, 4, ready);
    assert(f.stats.i_hits == 1u && f.stats.i_misses == 1u);
    assert(rdv_risc_write_reg(&dev.risc, 37u, 8u) == RDV_OK);
    (void)request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0, 4, ready + 2u);
    assert(f.stats.i_hits == 1u);
    assert(rdv_risc_write_reg(&dev.risc, 37u, 0u) == RDV_OK);
    ready = request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0, 4, ready + 10u);
    assert(f.stats.i_misses == 2u); /* old lines invalidated on transition */
    rdv_fabric_detach(&f);
    assert(dev.risc.timing_callback == NULL);
}

static void test_randomized_coherence_and_arbitration(void) {
    rdv_fabric a, b;
    rdv_fabric_profile p = profile();
    rdv_memory mem = {0};
    uint8_t ram[1024] = {0}, shadow[1024] = {0};
    uint64_t cycle = 1, end1, end2;
    uint32_t rnd = 0xa30984e1u;
    unsigned i;
    mem.local = ram;
    mem.local_bytes = sizeof(ram);
    p.refresh_interval_mclks = 97u;
    p.refresh_duration_mclks = 4u;
    assert(rdv_fabric_init(&a, &p) == RDV_OK);
    assert(rdv_fabric_init(&b, &p) == RDV_OK);
    assert(rdv_fabric_attach(&a, &mem) == RDV_OK);
    rdv_fabric_invalidate_all(&b);
    for (i = 0; i < 8000u; ++i) {
        uint32_t r = prng(&rnd);
        uint32_t addr = (r >> 4) & 0x3fcu;
        rdv_fabric_master master = (rdv_fabric_master)((r >> 18) % RDV_MASTER_COUNT);
        rdv_access_kind kind = (r & 1u) ? RDV_ACCESS_READ : RDV_ACCESS_WRITE;
        if ((r & 7u) == 0u) {
            /* Publish a host-visible write; invalidates both timing caches. */
            uint32_t value = prng(&rnd);
            assert(rdv_memory_write(&mem, addr, 4u, value) == RDV_OK);
            shadow[addr] = (uint8_t)(value >> 24);
            shadow[addr + 1u] = (uint8_t)(value >> 16);
            shadow[addr + 2u] = (uint8_t)(value >> 8);
            shadow[addr + 3u] = (uint8_t)value;
            rdv_fabric_invalidate(&b, addr, 4u);
        } else {
            uint32_t value = 0u;
            assert(rdv_memory_read(&mem, addr, 4u, &value) == RDV_OK);
            assert(value == ((uint32_t)shadow[addr] << 24 | (uint32_t)shadow[addr + 1u] << 16 |
                             (uint32_t)shadow[addr + 2u] << 8 | shadow[addr + 3u]));
        }
        assert(rdv_fabric_request(&a, master, kind, addr, 4u, cycle, &end1) == RDV_OK);
        assert(rdv_fabric_request(&b, master, kind, addr, 4u, cycle, &end2) == RDV_OK);
        assert(end1 == end2);
        cycle += 1u + ((r >> 29) & 7u);
    }
    assert(memcmp(ram, shadow, sizeof(ram)) == 0);
    assert(memcmp(&a.stats, &b.stats, sizeof(a.stats)) == 0);
    rdv_fabric_detach(&a);
}

static void test_optional_caches(void) {
    rdv_fabric f;
    rdv_fabric_profile p = profile();
    uint8_t ram[128] = {0};
    rdv_memory mem = {.local = ram, .local_bytes = sizeof(ram)};
    p.i_sets = p.d_sets = p.shared_line_bytes = 0u;
    assert(rdv_fabric_init(&f, &p) == RDV_OK);
    assert(rdv_fabric_attach(&f, &mem) == RDV_OK);
    rdv_fabric_set_icache_enabled(&f, true);
    uint64_t cycle = 0u;
    for (unsigned i = 0u; i < 2u; ++i) {
        cycle = request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0u, 4u, cycle);
        cycle = request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0u, 4u, cycle);
    }
    assert(f.stats.uncached_requests == 4u && !f.stats.i_hits && !f.stats.d_hits);
    assert(rdv_memory_write(&mem, 0u, 4u, 0x12345678u) == RDV_OK);
    uint32_t value = 0u;
    assert(rdv_memory_read(&mem, 0u, 4u, &value) == RDV_OK && value == 0x12345678u);
    rdv_fabric_detach(&f);
}

static void test_generation_cache_geometry(void) {
    rvux_profile v1000, v2200;
    rdv_fabric f;
    uint8_t ram[4096] = {0};
    rdv_memory mem = { .local = ram, .local_bytes = sizeof(ram) };
    uint32_t value;
    assert(rvux_profile_load(&v1000, "v1000") && rvux_profile_load(&v2200, "v2200"));
    assert(v1000.fabric.i_line_bytes == 32u && v2200.fabric.i_line_bytes == 32u);
    assert(v1000.fabric.i_sets == 64u && v2200.fabric.i_sets == 64u);
    assert(v1000.fabric.d_sets == 256u && v1000.fabric.d_line_bytes == 8u);
    assert(v2200.fabric.d_sets == 0u && v2200.fabric.shared_line_bytes == 16u);

    assert(rdv_fabric_init(&f, &v1000.fabric) == RDV_OK);
    assert(rdv_fabric_attach(&f, &mem) == RDV_OK);
    uint64_t cycle = request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0u, 4u, 0u);
    cycle = request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 4u, 4u, cycle);
    assert(f.stats.d_misses == 1u && f.stats.d_hits == 1u);
    cycle = request(&f, RDV_MASTER_PCI, RDV_ACCESS_READ, 8u, 4u, cycle);
    cycle = request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 8u, 4u, cycle);
    assert(f.stats.d_misses == 2u && f.stats.shared_hits == 0u);
    assert(rdv_memory_read(&mem, 8u, 4u, &value) == RDV_OK && value == 0u);
    assert(f.d_line[1].payload_valid);
    assert(rdv_memory_write(&mem, 8u, 4u, 0x12345678u) == RDV_OK);
    assert(f.d_line[0].valid && !f.d_line[1].valid);
    cycle = request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 8u, 4u, cycle);
    assert(rdv_memory_read(&mem, 8u, 4u, &value) == RDV_OK && value == 0x12345678u);
    cycle = request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 2040u, 4u, cycle);
    assert(f.d_line[255].valid && f.d_line[0].tag == 0u);
    (void)request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 2048u, 4u, cycle);
    assert(f.d_line[0].valid && f.d_line[0].tag == 256u);
    rdv_fabric_detach(&f);

    assert(rdv_fabric_init(&f, &v2200.fabric) == RDV_OK);
    cycle = request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0u, 4u, 0u);
    cycle = request(&f, RDV_MASTER_PCI, RDV_ACCESS_READ, 8u, 4u, cycle);
    assert(f.stats.shared_misses == 1u && f.stats.shared_hits == 1u);
    cycle = request(&f, RDV_MASTER_PCI, RDV_ACCESS_READ, 16u, 4u, cycle);
    (void)request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0u, 4u, cycle);
    assert(f.stats.shared_misses == 3u && f.stats.d_misses == 0u);
}

static void test_reserve_graphics_fast_path_exactness(void) {
    rvux_profile v2200;
    assert(rvux_profile_load(&v2200, "v2200"));
    /* Use 1:1 SClk:MClk so stepping the reference one burst at a time does not
     * introduce extra SClk-to-MClk quantization boundaries between bursts. */
    v2200.fabric.mclk_numerator = 1u;
    v2200.fabric.mclk_denominator = 1u;
    /* Step through aligned, unaligned, multi-row, wrapped, scanout-crossing,
     * refresh-crossing, and SGRAM block-fill reservations and verify the O(1)
     * same-row/same-bank fast path matches single-burst stepping bit-for-bit. */
    const rdv_fabric_scanout scan = {
        .line_q8 = 320u << 8u, .refill_q8 = 40u << 8u,
        .base_a = 0x100000u, .pitch = 1280u, .address_mask = 0x3fffffu,
        .bytes = 1280u, .fifo_bytes = 128u, .active_lines = 480u, .total_lines = 525u
    };
    const struct { uint32_t addr, wrap; uint64_t bytes, start; bool fill; } cases[] = {
        { 0x000000u, 0u,         1024u,  100u, false },
        { 0x000040u, 0u,         2048u,  150u, false },
        { 0x000010u, 0u,          900u,  200u, false },
        { 0x0007c0u, 0u,         1536u,  300u, false }, /* crosses row & bank */
        { 0x003f80u, 0x3fffu,     512u,  400u, false }, /* wraps VRAM mask */
        { 0x010000u, 0u,         4096u,  500u, true  }, /* SGRAM block fill */
        { 0x020000u, 0u,         8192u, 1000u, false }, /* crosses scanout & refresh */
    };
    for (unsigned sgram_mode = 0u; sgram_mode < 2u; ++sgram_mode) {
        rdv_fabric fast, ref;
        assert(rdv_fabric_init(&fast, &v2200.fabric) == RDV_OK);
        assert(rdv_fabric_init(&ref, &v2200.fabric) == RDV_OK);
        if (sgram_mode) {
            fast.memdiag |= 1u << 8u;
            ref.memdiag |= 1u << 8u;
        }
        rdv_fabric_set_scanout(&fast, &scan, 0u, 0u, false);
        rdv_fabric_set_scanout(&ref, &scan, 0u, 0u, false);
        for (unsigned c = 0u; c < sizeof(cases) / sizeof(cases[0]); ++c) {
            uint64_t ready_fast = 0u, ready_ref = cases[c].start;
            if (cases[c].fill) {
                assert(rdv_fabric_reserve_sgram_fill(&fast, cases[c].addr, cases[c].bytes,
                                                     cases[c].start, &ready_fast) == RDV_OK);
            } else {
                assert(rdv_fabric_reserve_graphics(&fast, RDV_MASTER_PIXEL, cases[c].addr,
                                                   cases[c].wrap, cases[c].bytes,
                                                   cases[c].start, &ready_fast) == RDV_OK);
            }
            /* Reference: feed one burst (or smaller) at a time so the k>=2 fast path never fires. */
            const unsigned burst = ref.cfg.pixel_burst_bytes;
            uint32_t addr = cases[c].wrap ? (cases[c].addr & cases[c].wrap) : cases[c].addr;
            uint64_t rem = cases[c].bytes;
            while (rem) {
                const unsigned step = rem < burst ? (unsigned)rem : burst;
                const unsigned to_burst = burst - (addr & (burst - 1u));
                const unsigned n = step < to_burst ? step : to_burst;
                if (cases[c].fill) {
                    assert(rdv_fabric_reserve_sgram_fill(&ref, addr, n, ready_ref, &ready_ref) == RDV_OK);
                } else {
                    assert(rdv_fabric_reserve_graphics(&ref, RDV_MASTER_PIXEL, addr, cases[c].wrap,
                                                       n, ready_ref, &ready_ref) == RDV_OK);
                }
                addr += n;
                if (cases[c].wrap)
                    addr &= cases[c].wrap;
                rem -= n;
            }
            assert(ready_fast == ready_ref);
            assert(fast.bus_busy_until == ref.bus_busy_until);
            assert(fast.stats.row_hits == ref.stats.row_hits);
            assert(fast.stats.row_misses == ref.stats.row_misses);
            assert(fast.stats.pixel_bursts == ref.stats.pixel_bursts);
            assert(fast.stats.pixel_bytes == ref.stats.pixel_bytes);
            assert(fast.stats.refresh_events == ref.stats.refresh_events);
            assert(fast.stats.bus_conflicts == ref.stats.bus_conflicts);
            assert(fast.stats.bank_conflicts == ref.stats.bank_conflicts);
            for (unsigned bk = 0u; bk < fast.cfg.banks; ++bk) {
                assert(fast.bank[bk].row_valid == ref.bank[bk].row_valid);
                assert(fast.bank[bk].open_row == ref.bank[bk].open_row);
                assert(fast.bank[bk].busy_until == ref.bank[bk].busy_until);
            }
        }
    }
}

int main(void) {
    test_scanout_and_graphics_share_service();
    const bool tick_full_rate = test_warm_instruction_fetch_throughput(false, WARM_SCALAR);
    const bool steady_full_rate = test_warm_instruction_fetch_throughput(true, WARM_SCALAR);
    const bool vector_full_rate = test_warm_instruction_fetch_throughput(false, WARM_VECTOR);
    const bool tick_pairs = test_warm_instruction_fetch_throughput(false, WARM_EVEN_ODD);
    const bool steady_pairs = test_warm_instruction_fetch_throughput(true, WARM_EVEN_ODD);
    if (!tick_full_rate || !steady_full_rate || !vector_full_rate || !tick_pairs || !steady_pairs)
        return 1;
    test_misses_hits_merging_and_collisions();
    test_instruction_completion_delay();
    test_data_read_completion_delay();
    test_observed_row_and_sgram_block_costs();
    test_external_write_and_direct_write_contract();
    test_line_crossing_bank_rows_and_refresh();
    test_programmed_refresh_and_pending_queue();
    test_invalid_configuration_and_wrap();
    test_risc_integration();
    test_icache_flag_and_flush();
    test_shared_risc_pci_line_buffer();
    test_atomic_rejection();
    test_icache_off_transition();
    test_randomized_coherence_and_arbitration();
    test_optional_caches();
    test_generation_cache_geometry();
    test_reserve_graphics_fast_path_exactness();
    puts("Stage 2 memory-fabric tests passed");
    return 0;
}
