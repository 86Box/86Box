/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-051..054: independent cache, PCI, DMA and arbitration tests.
 * These validate software contracts, NOT actual silicon timing.
 */
#include "rdv2x/board_bus.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static rdv_fabric_profile profile(void) {
    rdv_fabric_profile p = {0};
    p.line_bytes = 16u;
    p.shared_line_bytes = 16u;
    p.i_sets = 16u;
    p.d_sets = 16u;
    p.banks = 4u;
    p.bank_bit = 4u;
    p.row_bit = 12u;
    p.mclk_numerator = 1u;
    p.mclk_denominator = 1u;
    p.hit_cycles = 1u;
    p.row_hit_mclks = 2u;
    p.row_miss_mclks = 4u;
    p.precharge_mclks = 2u;
    p.burst_mclks = 2u;
    return p;
}
static uint64_t request(rdv_fabric *f, rdv_fabric_master m, rdv_access_kind k, uint32_t a,
                        unsigned b, uint64_t clock) {
    uint64_t complete = 0;
    assert(rdv_fabric_request(f, m, k, a, b, clock, &complete) == RDV_OK);
    assert(complete >= clock);
    return complete;
}
static void test_payload_coherence(void) {
    uint8_t raw[256] = {0};
    uint32_t out = 0;
    uint64_t t;
    rdv_memory mem = {0};
    rdv_fabric f;
    rdv_fabric_profile p = profile();
    mem.local = raw;
    mem.local_bytes = sizeof(raw);
    assert(rdv_fabric_init(&f, &p) == RDV_OK);
    assert(rdv_fabric_attach(&f, &mem) == RDV_OK);
    rdv_fabric_set_icache_enabled(&f, true);
    raw[3] = 0x12u;
    t = request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0, 4, 1);
    assert(rdv_memory_fetch(&mem, 0, &out) == RDV_OK && out == 0x12u);
    assert(f.i_line[0].payload_valid);
    raw[3] = 0x34u; /* deliberate direct write bypasses observer */
    assert(rdv_memory_fetch(&mem, 0, &out) == RDV_OK && out == 0x12u);
    rdv_fabric_invalidate(&f, 0, 4);
    assert(rdv_memory_fetch(&mem, 0, &out) == RDV_OK && out == 0x34u);
    t = request(&f, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 16, 4, t);
    assert(rdv_memory_read(&mem, 16, 4, &out) == RDV_OK && out == 0u);
    assert(rdv_memory_write(&mem, 16, 4, 0x778899aau) == RDV_OK);
    assert(!f.d_line[1].valid);
    assert(rdv_memory_read(&mem, 16, 4, &out) == RDV_OK && out == 0x778899aau);
    rdv_fabric_detach(&f);
    assert(mem.read_observer == NULL && mem.write_observer == NULL);
}
static void test_bus_conflicts_and_memctl(void) {
    rdv_fabric f;
    rdv_fabric_profile p = profile();
    uint64_t t[5], host1, host2;
    assert(rdv_fabric_init(&f, &p) == RDV_OK);
    t[0] = request(&f, RDV_MASTER_PIXEL, RDV_ACCESS_READ, 0x40, 4, 1);
    t[1] = request(&f, RDV_MASTER_FILL, RDV_ACCESS_WRITE, 0x80, 4, 1);
    t[2] = request(&f, RDV_MASTER_TRIANGLE, RDV_ACCESS_READ, 0xc0, 4, 1);
    t[3] = request(&f, RDV_MASTER_SCANOUT, RDV_ACCESS_READ, 0x100, 4, 1);
    t[4] = request(&f, RDV_MASTER_PCI, RDV_ACCESS_READ, 0x140, 4, 1);
    for (unsigned i = 1; i < 5u; ++i)
        assert(t[i] > t[i - 1]);
    assert(f.stats.requests[RDV_MASTER_PIXEL] == 1u);
    assert(f.stats.requests[RDV_MASTER_FILL] == 1u);
    assert(f.stats.requests[RDV_MASTER_TRIANGLE] == 1u);
    assert(f.stats.requests[RDV_MASTER_SCANOUT] == 1u);
    assert(rdv_fabric_request_host(&f, 1, 2, &host1) == RDV_OK);
    assert(rdv_fabric_request_host(&f, 1, 2, &host2) == RDV_OK);
    assert(host2 > host1 && f.host_requests == 2u);
    assert(rdv_fabric_configure_memctl(&f, 1u << 14, 0u, 4) == RDV_OK);
    rdv_fabric_set_blank(&f, false);
    {
        uint64_t old = f.bus_busy_until, out = 0;
        assert(rdv_fabric_request(&f, RDV_MASTER_PIXEL, RDV_ACCESS_READ, 0, 4, 50, &out) ==
               RDV_STALL_MEMORY);
        assert(f.bus_busy_until == old);
        assert(rdv_fabric_request(&f, RDV_MASTER_SCANOUT, RDV_ACCESS_READ, 0, 4, 50, &out) ==
               RDV_OK);
    }
    rdv_fabric_set_blank(&f, true);
    (void)request(&f, RDV_MASTER_PIXEL, RDV_ACCESS_READ, 0, 4, 60);
    assert(rdv_fabric_configure_memctl(&f, 0u, 1u << 6, 4) == RDV_OK);
    {
        uint64_t out = 0;
        assert(rdv_fabric_request(&f, RDV_MASTER_RISC_I, RDV_ACCESS_INSTRUCTION, 0, 4, 90, &out) ==
               RDV_STALL_MEMORY);
    }
}
static uint32_t host_words[512];
static rdv_result host_read(void *user, uint32_t address, uint32_t *out) {
    (void)user;
    if (!out || (address & 3u) || address / 4u >= 512u)
        return RDV_ERR_MEMORY;
    *out = host_words[address / 4u];
    return RDV_OK;
}
static void test_memctl_decode_and_transaction(void) {
    rdv_memctl_decoded c;
    uint32_t ctl = (1u << 0) | (1u << 1) | (3u << 5) | (1u << 8) | (2u << 9) | (3u << 11) |
                   (1u << 13) | (1u << 14) | (5u << 16);
    assert(rdv_memctl_decode(ctl, (1u << 9) | (1u << 10) | (1u << 11), 8u, &c) == RDV_OK);
    assert(c.ram_type == RDV_RAM_SGRAM && c.latency_three);
    assert(c.memsize_cs1_code == 3u && c.bank_count_per_chip == 4u);
    assert(c.memory_speed_khz == 100000u && c.swizzle_mode == 3u);
    assert(c.refresh_hold_blank && c.nonvideo_hold_blank);
    assert(c.refresh_period_mclks == (5u * 32u + 31u));
    assert(c.slow_ras && c.fast_precharge && c.diag_stop_refresh);
    assert(rdv_memctl_decode(7u << 5, 0u, 4u, &c) == RDV_ERR_CONFIG);
    assert(rdv_memctl_decode(0, 0, 3u, &c) == RDV_ERR_CONFIG);
}
static void test_fitted_v2200_memory_straps(void) {
    const unsigned sizes[] = {2u, 4u, 8u, 16u};
    const unsigned cs0_codes[] = {0u, 2u, 3u, 4u};
    rdv_fabric_profile p = profile();
    p.refresh_interval_mclks = 1567u;
    p.refresh_duration_mclks = 7u;
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    uint8_t *ram = calloc(1u, 16u << 20u);
    assert(b && ram);
    for (unsigned i = 0u; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        const uint32_t strap = cs0_codes[i] << 2u;
        uint32_t v;
        assert(rdv_board_bus_init(b, RDV_CHIP_V2200, ram, sizes[i] << 20u, NULL, 0, &p) ==
               RDV_OK);
        b->v2200_fixed_vram_straps = true;
        /* The option ROM writes a timing word with no size fields. */
        assert(rdv_board_native_write(b, 0xa0u, 4u, 0x3800u) == RDV_OK);
        assert(rdv_board_native_read(b, 0xa0u, 4u, &v) == RDV_OK && v == (0x3800u | strap));
        assert(b->fabric.cfg.refresh_interval_mclks == 31u);
        /* A 4 MiB CS0 and populated CS1 request cannot change the topology. */
        assert(rdv_board_native_write(b, 0xa0u, 4u, 0x0005264bu) == RDV_OK);
        assert(b->fabric.cfg.refresh_interval_mclks == 191u && b->fabric.next_refresh == 191u);
        assert(rdv_board_native_read(b, 0xa0u, 4u, &v) == RDV_OK && v == (0x00052603u | strap));
        assert(b->native[0xa0u] == (0x03u | strap) && b->fabric.fitted_megabytes == sizes[i]);
        assert(rdv_board_native_write(b, 0x48u, 1u, 3u) == RDV_OK); /* SoftReset */
        assert(b->fabric.cfg.refresh_interval_mclks == 191u);
        assert(rdv_board_native_read(b, 0xa0u, 4u, &v) == RDV_OK && v == (0x00052603u | strap));
        rdv_board_bus_destroy(b);
    }
    free(ram);
    free(b);
}
static void test_pci_and_dma(void) {
    rdv_board_bus *b = (rdv_board_bus *)calloc(1, sizeof(*b));
    uint8_t *ram = (uint8_t *)calloc(1, 4u << 20);
    rdv_fabric_profile p = profile();
    uint32_t v = 0;
    rdv_host_bus h = {.read_dword = host_read, .bus_master_enabled = true};
    assert(b && ram);
    assert(rdv_board_bus_init(b, RDV_CHIP_V2100, ram, 4u << 20, NULL, 0, &p) == RDV_OK);
    assert(rdv_board_pci_read(b, 0) == 0x63u && rdv_board_pci_read(b, 1) == 0x11u);
    assert(rdv_board_pci_read(b, 2) == 0x00u && rdv_board_pci_read(b, 3) == 0x20u);
    assert(rdv_board_pci_write(b, 0x10, 0xffu) == RDV_OK);
    assert(rdv_board_pci_write(b, 0x11, 0xffu) == RDV_OK);
    assert(rdv_board_pci_write(b, 0x12, 0xffu) == RDV_OK);
    assert(rdv_board_pci_write(b, 0x13, 0xffu) == RDV_OK);
    assert(rdv_board_pci_read(b, 0x10) == 0u && rdv_board_pci_read(b, 0x13) == 0xffu);
    assert(rdv_board_native_read(b, 0x72, 1u, &v) == RDV_OK && (v & 2u));
    {
        uint32_t before = b->memctl;
        assert(rdv_board_native_write(b, 0xa0, 4u, 7u << 5) == RDV_ERR_CONFIG);
        assert(b->memctl == before && !b->fabric.memctl_configured);
        assert(rdv_board_native_write(b, 0xa0, 4u, 1u << 13) == RDV_OK);
        assert(b->memctl == (1u << 13) && b->fabric.memctl_configured);
    }
    /* The S220 keeps its fitted 4 MiB SGRAM organization on a MemCtl write. */
    b->v2200_fixed_vram_straps = true;
    b->fixed_sgram = true;
    assert(rdv_board_native_write(b, 0xa0u, 4u, 1u << 13u) == RDV_OK);
    assert(rdv_board_native_read(b, 0xa0u, 4u, &v) == RDV_OK && v == ((1u << 13u) | 9u));
    assert(b->software_graphics.sgram && b->fabric.fitted_megabytes == 4u);
    assert(rdv_board_native_write(b, 0x43, 1u, 1u) == RDV_OK);
    assert(rdv_board_host_vram_write(b, 0, 1u, 0x44u) == RDV_OK);
    assert(ram[0] == 0x44u); /* MemEndian=01 preserves RISC byte address */
    assert(rdv_board_host_vram_read(b, 0, 1u, &v) == RDV_OK && v == 0x44u);
    assert(rdv_board_native_write(b, 0x50, 4u, 0x100u) == RDV_ERR_CONFIG);
    assert(rdv_board_pci_write(b, 4, 7u) == RDV_OK);
    assert(rdv_board_native_write(b, 0x72, 1u, 0x0au) == RDV_OK);
    memset(host_words, 0, sizeof(host_words));
    host_words[0x100 / 4] = 0x200u;
    host_words[0x104 / 4] = 8u;
    host_words[0x200 / 4] = 0x11223344u;
    host_words[0x204 / 4] = 0x55667788u;
    host_words[0x108 / 4] = 0;
    host_words[0x10c / 4] = 0x80000000u;
    rdv_board_bind_host_dma(b, h);
    assert(rdv_board_native_write(b, 0x50, 4u, 0x100u) == RDV_OK);
    /* DMA_En pauses an accepted command without consuming host words. */
    assert(rdv_board_native_write(b, 0x72u, 1u, 2u) == RDV_OK);
    for (unsigned i = 0u; i < 16u; ++i)
        assert(rdv_board_tick(b) == RDV_OK);
    assert(b->dma.busy && b->fabric.host_requests == 0u && b->device.risc.input.size == 0u);
    assert(rdv_board_native_write(b, 0x72u, 1u, 0x0au) == RDV_OK);
    for (unsigned i = 0; i < 100u && !b->dma.done; ++i)
        assert(rdv_board_tick(b) == RDV_OK);
    assert(b->dma.done && b->dma.words_transferred == 2u);
    assert(b->device.risc.input.size == 2u);
    assert(rdv_fifo_pop(&b->device.risc.input, &v) && v == 0x11223344u);
    assert(rdv_fifo_pop(&b->device.risc.input, &v) && v == 0x55667788u);
    assert(b->interrupt_status & 0x40u);
    assert(rdv_board_native_write(b, 0x44, 2u, 0x40u) == RDV_OK);
    assert(!(b->interrupt_status & 0x40u) && !b->dma.done);
    assert(rdv_board_tick(b) == RDV_OK);
    assert(!(b->interrupt_status & 0x40u));
    assert(b->fabric.host_requests >= 3u);
    /* An unreadable DMA descriptor latches DMAErrorIntr even with its
     * interrupt-enable bit clear, and W1C acknowledgement remains stable. */
    assert(rdv_board_native_write(b, 0x50u, 4u, 0x1000u) == RDV_OK);
    {
        rdv_result rc = RDV_OK;
        for (unsigned i = 0u; i < 100u && rc == RDV_OK; ++i)
            rc = rdv_board_tick(b);
        assert(rc == RDV_ERR_MEMORY);
    }
    assert(b->dma.faulted && b->dma.error == RDV_ERR_MEMORY);
    assert((b->interrupt_status & 0x20u) != 0u);
    assert((b->interrupt_enable & 0x20u) == 0u);
    assert(rdv_board_native_write(b, 0x44u, 2u, 0x20u) == RDV_OK);
    assert((b->interrupt_status & 0x20u) == 0u);
    assert(rdv_board_tick(b) == RDV_OK);
    assert((b->interrupt_status & 0x20u) == 0u);
    rdv_board_bus_destroy(b);
    free(ram);
    free(b);
}
static void test_board_tick_preserves_risc_fault(void) {
    uint8_t *ram = calloc(1u, 2u * 1024u * 1024u);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    rdv_fabric_profile p = profile();
    rdv_result rc = RDV_OK;
    assert(ram && b);
    /* Undefined opcode at RISC address zero. The board must return the core
     * fault to its host instead of turning it into an apparently healthy tick. */
    ram[0] = 0x97u;
    assert(rdv_board_bus_init(b, RDV_CHIP_V2200, ram, 2u * 1024u * 1024u, NULL, 0u, &p) == RDV_OK);
    rdv_risc_host_start(&b->device.risc, 0u);
    assert(rdv_board_native_write(b, 0x48u, 1u, 0u) == RDV_OK);
    for (unsigned i = 0u; i < 16u && rc == RDV_OK; ++i)
        rc = rdv_board_tick(b);
    assert(rc == RDV_ERR_UNDEFINED);
    assert(b->device.risc.faulted);
    assert(b->device.risc.last_error == RDV_ERR_UNDEFINED);
    assert(b->device.risc.fault_pc == 0u);
    assert(b->device.risc.fault_ir == UINT32_C(0x97000000));
    assert(rdv_board_tick(b) == RDV_ERR_UNDEFINED);
    assert(b->device.risc.fault_pc == 0u);
    assert(b->device.risc.fault_ir == UINT32_C(0x97000000));
    {
        const uint64_t clock = b->clock;
        b->device.risc.last_error = RDV_STALL_MEMORY;
        assert(rdv_board_run_clocks(b, 1000u) == RDV_STALL_MEMORY);
        assert(b->clock == clock + 1u && b->device.risc.faulted);
    }
    b->interrupt_status = 0xffffu;
    b->dma.busy = true;
    rdv_board_bus_destroy(b);
    assert(rdv_board_bus_init(b, RDV_CHIP_V2200, ram, 2u * 1024u * 1024u, NULL, 0u, &p) == RDV_OK);
    assert(b->interrupt_status == 0u && b->interrupt_enable == 0u);
    assert(!b->dma.busy && !b->dma.done && !b->dma.faulted);
    assert(!b->device.risc.faulted && b->device.risc.last_error == RDV_OK);
    assert(b->device.risc.input.size == 0u && b->device.risc.output.size == 0u);
    assert((b->native[0x48] & 2u) != 0u);
    rdv_board_bus_destroy(b);
    free(ram);
    free(b);
}
/* RDV-EVID-089: independent board-facing lifecycle/context tests. */
/* Regression: the Win95 driver waits for completion after 2D graphics
 * commands. IdleIntr must latch when a pending engine drains, including
 * while RISC is held; the W1C latch must not immediately reassert. */
typedef struct idle_engine_mock {
    unsigned ticks;
    unsigned complete_after;
} idle_engine_mock;
static rdv_result idle_engine_tick(void *user, uint64_t cycle) {
    idle_engine_mock *m = (idle_engine_mock *)user;
    (void)cycle;
    ++m->ticks;
    return RDV_OK;
}
static rdv_result idle_engine_poll(void *user, uint64_t token, bool *complete) {
    idle_engine_mock *m = (idle_engine_mock *)user;
    assert(token == 0x5abcu);
    *complete = m->ticks >= m->complete_after;
    return RDV_OK;
}
static void test_idle_intr_engine_completion(void) {
    uint8_t *ram = calloc(1u, 2u << 20);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    rdv_fabric_profile p = profile();
    idle_engine_mock mock = {0u, 4u};
    rdv_graphics_interface iface = {0};
    uint32_t status;
    assert(ram && b);
    assert(rdv_board_bus_init(b, RDV_CHIP_V2200, ram, 2u << 20, NULL, 0u, &p) == RDV_OK);
    assert(b->chip_idle_previous);
    iface.user = &mock;
    iface.poll = idle_engine_poll;
    iface.tick = idle_engine_tick;
    rdv_risc_bind_graphics(&b->device.risc, &iface);
    b->device.risc.graphics_fill.valid = true;
    b->device.risc.graphics_fill.token = 0x5abcu;
    assert(rdv_risc_peek_reg(&b->device.risc, 37u) & 2u);
    assert(rdv_board_native_read(b, 0x4au, 1u, &status) == RDV_OK);
    assert(!(status & 0x80u));
    for (unsigned i = 0u; i < 3u; ++i) {
        assert(rdv_board_tick(b) == RDV_OK);
        assert(!(b->interrupt_status & 0x400u));
        assert(rdv_risc_peek_reg(&b->device.risc, 37u) & 2u);
    }
    assert(rdv_board_tick(b) == RDV_OK);
    assert(!rdv_risc_graphics_busy(&b->device.risc));
    assert(!(rdv_risc_peek_reg(&b->device.risc, 37u) & 2u));
    assert((b->interrupt_status & 0x400u) != 0u);
    assert(rdv_board_native_read(b, 0x4au, 1u, &status) == RDV_OK && (status & 0x80u));
    assert(rdv_board_native_write(b, 0x45u, 1u, 0x04u) == RDV_OK);
    for (unsigned i = 0; i < 8u; ++i) {
        assert(rdv_board_tick(b) == RDV_OK);
        assert(!(b->interrupt_status & 0x400u));
    }
    mock.complete_after = mock.ticks + 2u;
    b->device.risc.graphics_tri.valid = true;
    b->device.risc.graphics_tri.token = 0x5abcu;
    assert(rdv_board_tick(b) == RDV_OK);
    assert(!(b->interrupt_status & 0x400u));
    assert(rdv_board_tick(b) == RDV_OK);
    assert((b->interrupt_status & 0x400u) != 0u);
    /* Reset cancels the pending interrupt and restores the idle edge. */
    assert(rdv_board_native_write(b, 0x48u, 1u, 3u) == RDV_OK);
    assert(!(b->interrupt_status & 0x400u) && b->chip_idle_previous);
    rdv_board_bus_destroy(b);
    free(b);
    free(ram);
}

static void test_board_context_and_soft_reset(void) {
    uint8_t *ram = calloc(1u, 2u << 20);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    rdv_fabric_profile p = profile();
    uint32_t out = 0u;
    assert(ram && b);
    assert(rdv_board_bus_init(b, RDV_CHIP_V2200, ram, 2u << 20, NULL, 0u, &p) == RDV_OK);
    assert(!rdv_board_work_pending(b));
    assert(b->pixel_state.reset_assumptions == 0u);
    /* Reset scissor is undefined until the guest programs it; never invent
     * an empty clipping window that suppresses all icon blits. */
    assert(rdv_pixel_registers_read(&b->pixel_state, RDV_PIXEL_SCISSOR_X, &out) ==
           RDV_ERR_UNIMPLEMENTED);
    /* Rev B documents SpecularEn=0 at reset, but leaves the source
     * function and format bits unknown. Readback is partial-knowledge. */
    assert(rdv_pixel_registers_read(&b->pixel_state, RDV_PIXEL_SRC_MODE, &out) == RDV_OK &&
           out == 0u);
    assert(b->pixel_state.known_bits[RDV_PIXEL_SRC_MODE] == (1u << 17u));
    assert(rdv_pixel_registers_write(&b->pixel_state, RDV_PIXEL_SCISSOR_X, 640u) == RDV_OK);
    assert(b->pixel_state.reset_assumptions == 0u);
    assert(rdv_pixel_registers_write(&b->pixel_state, RDV_PIXEL_SCISSOR_Y, 480u) == RDV_OK);
    assert(b->pixel_state.reset_assumptions == 0u);
    /* Comm host writes cannot replace RISC-owned status; Flag is set-only. */
    assert(rdv_risc_write_reg(&b->device.risc, 37u, 0xa1u) == RDV_OK);
    assert(rdv_risc_write_reg(&b->device.risc, 37u, 0xa0u) == RDV_OK);
    assert((b->device.risc.flag & 1u) != 0u);
    assert(rdv_board_native_write(b, 0x42u, 1u, 0xf5u) == RDV_OK);
    assert((rdv_risc_peek_reg(&b->device.risc, 37u) & 0xf00u) == 0x500u);
    assert(rdv_board_work_pending(b));
    assert(rdv_board_native_read(b, 0x42u, 1u, &out) == RDV_OK && out == 5u);
    assert(rdv_board_tick(b) == RDV_OK);
    assert(rdv_board_tick(b) == RDV_OK);
    assert(rdv_board_native_read(b, 0x42u, 1u, &out) == RDV_OK && out == 5u);
    assert(rdv_board_tick(b) == RDV_OK);
    assert(rdv_board_native_read(b, 0x42u, 1u, &out) == RDV_OK && out == 0xa5u);
    assert((b->interrupt_status & 4u) != 0u);
    assert(!rdv_board_work_pending(b));
    assert(rdv_board_native_write(b, 0x44u, 2u, 4u) == RDV_OK);
    assert(rdv_board_tick(b) == RDV_OK && !(b->interrupt_status & 4u));
    assert(!(rdv_risc_peek_reg(&b->device.risc, 37u) & 1u));
    b->pixel_state.pick_valid = true;
    b->pixel_state.pick_hit = true;
    assert((rdv_risc_peek_reg(&b->device.risc, 37u) & 0x30000u) == 0x30000u);
    /* Pixel reads use StateIndex*8 on RISC, distinct from host I/O. */
    assert(rdv_pixel_registers_write(&b->pixel_state, RDV_PIXEL_FG_COLOR, 0x12345678u) == RDV_OK);
    assert(rdv_board_native_write(b, 0x60u, 1u, 19u) == RDV_OK);
    assert(rdv_board_native_read(b, 0x64u, 4u, &out) == RDV_OK && out == 0x12345678u);
    assert(rdv_memory_read(&b->device.mem, 0xffe00898u, 4u, &out) == RDV_OK && out == 0x12345678u);
    assert(rdv_memory_write(&b->device.mem, 0xffe00440u, 4u, 0x11223344u) == RDV_OK);
    assert(rdv_board_native_read(b, 0x88u, 4u, &out) == RDV_OK && out == 0x11223344u);
    assert(rdv_memory_read(&b->device.mem, 0xffe00440u, 4u, &out) == RDV_OK && out == 0x11223344u);
    assert(rdv_memory_read(&b->device.mem, 0xffe00098u, 4u, &out) == RDV_ERR_UNIMPLEMENTED);
    /* Inject li a0,0x1234 while held, step once, then hold without fetching
     * an instruction from the absent EPROM. Exactly one instruction retires. */
    assert(rdv_board_native_write(b, 0x64u, 4u, 0x76801234u) == RDV_OK);
    assert(rdv_board_native_write(b, 0x60u, 1u, 128u) == RDV_OK);
    assert(rdv_board_native_read(b, 0x64u, 4u, &out) == RDV_OK && out == 0x76801234u);
    assert(rdv_board_native_write(b, 0x48u, 1u, 6u) == RDV_OK);
    for (unsigned i = 0u; i < 20u && b->risc_step_active; ++i)
        assert(rdv_board_tick(b) == RDV_OK);
    assert(!b->risc_step_active && b->risc_held);
    assert(b->device.risc.retired == 1u && b->device.risc.gpr[128] == 0x1234u);
    assert((b->native[0x48] & 4u) == 0u);
    assert(!rdv_board_work_pending(b));
    /* SoftReset retains PCI, clocks, MemCtl and selected VGA/native mode;
     * in-flight host DMA and rendering are synchronously canceled. */
    assert(rdv_board_pci_write(b, 4u, 7u) == RDV_OK);
    assert(rdv_board_pci_write(b, 0x13u, 0xabu) == RDV_OK);
    assert(rdv_board_native_write(b, 0x68u, 4u, 0xdeadbeefu) == RDV_OK);
    assert(rdv_board_native_write(b, 0xc0u, 4u, 0x13579bdfu) == RDV_OK);
    assert(rdv_board_native_write(b, 0xa0u, 4u, 1u << 13) == RDV_OK);
    assert(rdv_board_native_write(b, 0x72u, 1u, 9u) == RDV_OK);
    assert(rdv_fifo_push(&b->device.risc.input, 0x123u));
    assert(rdv_fifo_push(&b->device.risc.output, 0x456u));
    ram[37] = 0x5au;
    b->dma.busy = true;
    b->dma_due_valid = true;
    b->software_graphics.active = true;
    b->device.risc.graphics_fill.valid = true;
    b->interrupt_status = b->interrupt_enable = 0xffffu;
    assert(rdv_board_native_write(b, 0x48u, 1u, 3u) == RDV_OK);
    assert(b->device.risc.fetch_pc == 0xfffffff0u);
    assert(!b->dma.busy && !b->dma_due_valid && !b->software_graphics.active);
    assert(!rdv_risc_graphics_busy(&b->device.risc));
    assert(!b->device.risc.input.size && !b->device.risc.output.size);
    assert(!b->interrupt_status && !b->interrupt_enable);
    assert(rdv_board_pci_read(b, 4u) == 7u && rdv_board_pci_read(b, 0x13u) == 0xabu);
    assert(rdv_board_native_read(b, 0x68u, 4u, &out) == RDV_OK && out == 0xdeadbeefu);
    assert(rdv_board_native_read(b, 0xc0u, 4u, &out) == RDV_OK && out == 0x13579bdfu);
    assert(b->memctl == 1u << 13 && !b->device.vga_mode && b->native[0x72] == 0u);
    assert(rdv_board_native_write(b, 0x50u, 4u, 0x100u) == RDV_ERR_CONFIG);
    assert(ram[37] == 0x5au);
    assert((rdv_risc_peek_reg(&b->device.risc, 37u) & 0x30000u) == 0u);
    assert(rdv_board_tick(b) == RDV_OK && !rdv_board_work_pending(b));
    assert(rdv_board_native_write(b, 0x48u, 1u, 2u) == RDV_OK);
    b->preserve_dma_enable_on_soft_reset = true;
    b->device.risc.strict_triangle_step = true;
    assert(rdv_board_native_write(b, 0x72u, 1u, 9u) == RDV_OK);
    assert(rdv_board_native_write(b, 0x50u, 4u, 0x100u) == RDV_OK && b->dma.busy);
    assert(rdv_board_native_write(b, 0x48u, 1u, 3u) == RDV_OK);
    assert(b->native[0x72] == 8u && !b->dma.busy && !b->dma_due_valid);
    assert(b->device.risc.strict_triangle_step);
    assert(rdv_board_native_write(b, 0x48u, 1u, 2u) == RDV_OK);
    assert(rdv_board_native_write(b, 0x50u, 4u, 0x100u) == RDV_OK && b->dma.busy);
    assert(rdv_board_native_write(b, 0x72u, 1u, 0u) == RDV_OK);
    assert(rdv_board_native_write(b, 0x50u, 4u, 0x100u) == RDV_ERR_CONFIG);
    rdv_board_bus_destroy(b);
    free(b);
    free(ram);
}
static void test_board_hold_drains_older_stages(void) {
    uint8_t *ram = calloc(1u, 2u << 20);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    rdv_fabric_profile p = profile();
    uint32_t status;
    assert(ram && b);
    assert(rdv_board_bus_init(b, RDV_CHIP_V2200, ram, 2u << 20, NULL, 0u, &p) == RDV_OK);
    /* Start held with an injected instruction, then put an older independent
     * result directly in W. Hold must retire W and preserve the decode IR. */
    assert(rdv_board_native_write(b, 0x64u, 4u, 0x76811234u) == RDV_OK);
    b->device.risc.stage[RDV_W]->valid = true;
    b->device.risc.stage[RDV_W]->writes_result = true;
    b->device.risc.stage[RDV_W]->dest = 128u;
    b->device.risc.stage[RDV_W]->dest_physical = 128u;
    b->device.risc.stage[RDV_W]->result = 0xcafebabeu;
    b->device.risc.halted = false;
    b->risc_held = false;
    assert(rdv_board_native_write(b, 0x48u, 1u, 2u) == RDV_OK);
    assert(rdv_board_native_read(b, 0x4au, 1u, &status) == RDV_OK && !(status & 2u));
    assert(rdv_board_work_pending(b));
    assert(rdv_board_tick(b) == RDV_OK);
    assert(b->risc_held && b->device.risc.gpr[128] == 0xcafebabeu);
    assert(b->device.risc.stage[RDV_D]->valid && b->device.risc.issued == 0u);
    assert(b->interrupt_status & 0x400u);
    assert(rdv_board_native_read(b, 0x4au, 1u, &status) == RDV_OK && (status & 0x8eu) == 0x8eu);
    assert(!rdv_board_work_pending(b));
    b->risc_held = false;
    b->native[0x48] = 0u;
    b->device.risc.halted = true;
    assert(!rdv_board_work_pending(b));
    b->device.risc.halted = false;
    b->device.risc.faulted = true;
    assert(!rdv_board_work_pending(b));
    b->dma.busy = true;
    assert(rdv_board_work_pending(b));
    b->dma.busy = false;
    b->device.risc.graphics_fill.valid = true;
    assert(rdv_board_work_pending(b));
    rdv_board_bus_destroy(b);
    free(b);
    free(ram);
}
static void test_repeated_decode_injection_preserves_pc_order(void) {
    uint8_t *ram = calloc(1u, 2u << 20);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    rdv_fabric_profile p = profile();
    const uint32_t words[] = {0x76800011u, 0x76810022u, 0u, 0x6c000020u, 0u, 0x76823344u};
    /* Held DecodePC remains the explicit injection slot, then resumes the
     * branch target after the host supplies its NOP. */
    const uint32_t expected_pc[] = {0xfffffff0u, 0xfffffff4u, 0xfffffff8u,
                                    0xfffffffcu, 0xff000000u, 0x80u};
    uint32_t pc;
    assert(ram && b);
    assert(rdv_board_bus_init(b, RDV_CHIP_V2200, ram, 2u << 20, NULL, 0u, &p) == RDV_OK);
    assert(rdv_board_native_write(b, 0x60u, 1u, 129u) == RDV_OK);
    for (unsigned i = 0u; i < sizeof(words) / sizeof(words[0]); ++i) {
        /* Before injection, an empty D must expose the pending fetch or
         * branch slot at the same PC the write will use. */
        assert(rdv_board_native_read(b, 0x64u, 4u, &pc) == RDV_OK);
        assert(pc == expected_pc[i]);
        assert(rdv_board_native_write(b, 0x64u, 4u, words[i]) == RDV_OK);
        assert(rdv_board_native_read(b, 0x64u, 4u, &pc) == RDV_OK);
        assert(pc == expected_pc[i]);
        assert(rdv_board_native_write(b, 0x48u, 1u, 6u) == RDV_OK);
        for (unsigned tick = 0u; tick < 100u && b->risc_step_active; ++tick)
            assert(rdv_board_tick(b) == RDV_OK);
        assert(!b->risc_step_active && b->risc_held && !b->device.risc.faulted);
        assert(b->device.risc.retired == i + 1u);
    }
    assert(b->device.risc.gpr[128] == 0x11u && b->device.risc.gpr[129] == 0x22u);
    assert(b->device.risc.gpr[130] == 0x3344u);
    rdv_board_bus_destroy(b);
    free(b);
    free(ram);
}
static void test_step_fill_drains_and_ignores_cpu_cache_wait(void) {
    uint8_t *ram = calloc(1u, 2u << 20);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    rdv_fabric_profile p = profile();
    uint64_t deadline;
    assert(ram && b);
    assert(rdv_board_bus_init(b, RDV_CHIP_V2200, ram, 2u << 20, NULL, 0u, &p) == RDV_OK);
    /* A CPU data-cache miss has not completed. It must neither supply nor
     * block the Fill Engine's independent canonical VRAM reads. */
    assert(rdv_fabric_request(&b->fabric, RDV_MASTER_RISC_D, RDV_ACCESS_READ, 0u, 2u, 5000u,
                              &deadline) == RDV_OK);
    assert(deadline > 5000u);
    b->device.risc.gpr[128] = 2u;
    b->device.risc.gpr[129] = UINT32_MAX;
    b->device.risc.gpr[130] = 0x001f001fu;
    b->device.risc.gpr[160] = 0u;
    b->device.risc.gpr[161] = 64u;
    b->device.risc.gpr[176] = 128u;
    assert(rdv_board_native_write(b, 0x64u, 4u, 0xe890a0b0u) == RDV_OK);
    assert(rdv_board_native_write(b, 0x48u, 1u, 6u) == RDV_OK);
    for (unsigned tick = 0u; tick < 200u && b->risc_step_active; ++tick)
        assert(rdv_board_tick(b) == RDV_OK);
    assert(!b->risc_step_active && b->risc_held && !b->device.risc.faulted);
    assert(!rdv_risc_graphics_busy(&b->device.risc) && !b->software_graphics.active);
    assert(b->device.risc.retired == 1u);
    for (unsigned i = 0u; i < 128u; i += 2u)
        assert(ram[i] == 0u && ram[i + 1u] == 0x1fu);
    rdv_board_bus_destroy(b);
    free(b);
    free(ram);
}
static void test_cpu_cache_deadlines_share_board_time(void) {
    uint8_t *ram = calloc(1u, 2u << 20);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    rdv_fabric_profile p = profile();
    uint64_t ready;
    assert(ram && b);
    assert(rdv_board_bus_init(b, RDV_CHIP_V2200, ram, 2u << 20, NULL, 0u, &p) == RDV_OK);
    assert(rdv_memory_write(&b->device.mem, 0u, 4u, 0x76800100u) == RDV_OK);
    assert(rdv_memory_write(&b->device.mem, 4u, 4u, 0x72810080u) == RDV_OK);
    assert(rdv_memory_write(&b->device.mem, 8u, 4u, 0x6d000000u) == RDV_OK);
    assert(rdv_memory_write(&b->device.mem, 0x100u, 4u, 0x12345678u) == RDV_OK);
    /* A completed synchronous host access advances the board, while its
     * held RISC has not issued any clock. Resume must not treat that elapsed
     * interval as a multi-million-clock CPU cache miss. */
    assert(rdv_fabric_request(&b->fabric, RDV_MASTER_PCI, RDV_ACCESS_READ, 0x100u, 4u, 2000000u,
                              &ready) == RDV_OK);
    b->clock = ready;
    rdv_risc_host_start(&b->device.risc, 0u);
    assert(rdv_board_native_write(b, 0x48u, 1u, 0u) == RDV_OK);
    for (unsigned tick = 0u; tick < 500u && !b->device.risc.halted; ++tick)
        assert(rdv_board_tick(b) == RDV_OK);
    assert(b->device.risc.halted && !b->device.risc.faulted);
    assert(b->device.risc.gpr[129] == 0x12345678u);
    assert(rdv_risc_peek_reg(&b->device.risc, 39u) < 500u);
    rdv_board_bus_destroy(b);
    free(b);
    free(ram);
}
/* Installed Win95 driver trace: consecutive injected JMPs after a HALT.
 * A held drain inserts NOP bubbles; it must not leave a phantom pending
 * branch slot which rejects the driver's next StateData instruction. */
static void test_driver_step_jumps_after_halt(void) {
    uint8_t *ram = calloc(1u, 4u << 20);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    rdv_fabric_profile p = profile();
    /* bnez r0 is not taken, but its held delay bubble must be consumed too. */
    const uint32_t instructions[] = {0x6c000000u, 0x6c000008u, 0x61000100u, 0x6c000008u,
                                     0x76801234u};
    assert(ram && b);
    assert(rdv_board_bus_init(b, RDV_CHIP_V2200, ram, 4u << 20, NULL, 0u, &p) == RDV_OK);
    /* Reach a real HALT first, so the test includes its stopping state. */
    assert(rdv_memory_write(&b->device.mem, 0x3f8084u, 4u, 0x6d000000u) == RDV_OK);
    rdv_risc_host_start(&b->device.risc, 0x3f8084u);
    assert(rdv_board_native_write(b, 0x48u, 1u, 0u) == RDV_OK);
    for (unsigned n = 0u; n < 100u && !b->device.risc.halted; ++n)
        assert(rdv_board_tick(b) == RDV_OK);
    assert(b->device.risc.halted && b->device.risc.stopping && !b->device.risc.faulted);
    assert(rdv_board_native_write(b, 0x48u, 1u, 2u) == RDV_OK);
    for (unsigned i = 0u; i < sizeof(instructions) / sizeof(instructions[0]); ++i) {
        assert(rdv_board_native_write(b, 0x64u, 4u, instructions[i]) == RDV_OK);
        assert(rdv_board_native_write(b, 0x48u, 1u, 6u) == RDV_OK);
        for (unsigned n = 0u; n < 100u && b->risc_step_active; ++n)
            assert(rdv_board_tick(b) == RDV_OK);
        assert(!b->risc_step_active && b->risc_held && !b->device.risc.faulted);
        assert(b->device.risc.retired == i + 2u);
        assert(!b->device.risc.stopping && !b->device.risc.halted);
        assert(!b->device.risc.delay_slot_pending);
    }
    assert(b->device.risc.gpr[128] == 0x1234u);
    rdv_board_bus_destroy(b);
    free(b);
    free(ram);
}
static void test_packed_control_reads_share_live_lanes(void) {
    uint8_t *ram = calloc(1u, 2u << 20);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    rdv_fabric_profile p = profile();
    uint32_t value;
    assert(ram && b);
    assert(rdv_board_bus_init(b, RDV_CHIP_V2200, ram, 2u << 20, NULL, 0u, &p) == RDV_OK);
    assert(rdv_board_native_read(b, 0x40u, 1u, &value) == RDV_OK && value == 31u);
    assert(rdv_fifo_push(&b->device.risc.input, 0x1234u));
    assert(rdv_fifo_push(&b->device.risc.input, 0x5678u));
    for (unsigned i = 0u; i < 8u; ++i)
        assert(rdv_fifo_push(&b->device.risc.output, i));
    assert(rdv_board_native_write(b, 0x42u, 1u, 5u) == RDV_OK);
    assert(rdv_risc_write_reg(&b->device.risc, 37u, 0xa0u) == RDV_OK);
    for (unsigned i = 0u; i < 3u; ++i)
        assert(rdv_board_tick(b) == RDV_OK);
    assert(rdv_board_native_write(b, 0x43u, 1u, 3u) == RDV_OK);
    b->dma.busy = true;
    b->interrupt_status = 0x1255u;
    b->interrupt_enable = 0x18aau;
    b->native[0x49] = 0x17u;
    b->native[0x4b] = 0x61u;
    b->risc_tick_status = RDV_STALL_INPUT;
    /* Concrete independent expected packed words; Comm and DMA status are
     * generated from live fields, rather than diagnostic shadow bytes. */
    assert(rdv_board_native_read(b, 0x40u, 4u, &value) == RDV_OK && value == 0x83a5071eu);
    assert(rdv_board_native_read(b, 0x40u, 2u, &value) == RDV_OK && value == 0x071eu);
    assert(rdv_board_native_read(b, 0x42u, 2u, &value) == RDV_OK && value == 0x83a5u);
    assert(rdv_board_native_read(b, 0x44u, 4u, &value) == RDV_OK && value == 0x18aa1255u);
    assert(rdv_board_native_read(b, 0x45u, 1u, &value) == RDV_OK && value == 0x12u);
    assert(rdv_board_native_read(b, 0x47u, 1u, &value) == RDV_OK && value == 0x18u);
    assert(rdv_board_native_read(b, 0x48u, 4u, &value) == RDV_OK && value == 0x619f1702u);
    assert(rdv_board_native_read(b, 0x4au, 2u, &value) == RDV_OK && value == 0x619fu);
    for (unsigned base = 0x40u; base < 0x4cu; base += 4u) {
        uint32_t combined = 0u;
        for (unsigned lane = 0u; lane < 4u; ++lane) {
            assert(rdv_board_native_read(b, base + lane, 1u, &value) == RDV_OK);
            combined |= value << (lane * 8u);
        }
        assert(rdv_board_native_read(b, base, 4u, &value) == RDV_OK && value == combined);
    }
    for (unsigned i = 2u; i < 32u; ++i)
        assert(rdv_fifo_push(&b->device.risc.input, i));
    assert(rdv_board_native_read(b, 0x40u, 1u, &value) == RDV_OK && value == 0u);
    rdv_board_bus_destroy(b);
    free(b);
    free(ram);
}
/* RDV-EVID-090: actual driver holds a FIFO-idle RISC, samples DecodePC, releases Hold,
 * and samples it again. Read-only context inspection must remain stable. */
static void test_idle_state_reads_without_explicit_hold(void) {
    for (unsigned output = 0u; output < 2u; ++output) {
        uint8_t *ram = calloc(1u, 2u << 20);
        rdv_board_bus *b = calloc(1u, sizeof(*b));
        rdv_fabric_profile p = profile();
        uint32_t value;
        const rdv_result stall = output ? RDV_STALL_OUTPUT : RDV_STALL_INPUT;
        assert(ram && b);
        assert(rdv_board_bus_init(b, RDV_CHIP_V2200, ram, 2u << 20, NULL, 0u, &p) == RDV_OK);
        assert(rdv_memory_write(&b->device.mem, 0x83cu, 4u, output ? 0x10210000u : 0x10812100u) ==
               RDV_OK);
        assert(rdv_memory_write(&b->device.mem, 0x840u, 4u, 0x6d000000u) == RDV_OK);
        if (output)
            for (unsigned n = 0u; n < 6u; ++n)
                assert(rdv_fifo_push(&b->device.risc.output, n));
        rdv_risc_host_start(&b->device.risc, 0x83cu);
        assert(rdv_board_native_write(b, 0x60u, 1u, 129u) == RDV_OK);
        assert(rdv_board_native_write(b, 0x48u, 1u, 0u) == RDV_OK);
        /* A running core has no stable decode observation boundary. */
        assert(rdv_board_native_read(b, 0x64u, 4u, &value) == RDV_ERR_CONFIG);
        for (unsigned n = 0u; n < 100u && b->risc_tick_status != stall; ++n)
            assert(rdv_board_tick(b) == RDV_OK);
        assert(b->risc_tick_status == stall && !b->risc_held);
        assert(rdv_board_native_read(b, 0x4au, 1u, &value) == RDV_OK && (value & 0x80u));
        assert(rdv_board_native_read(b, 0x64u, 4u, &value) == RDV_OK && value == 0x83cu);
        assert(rdv_board_native_write(b, 0x48u, 1u, 2u) == RDV_OK);
        assert(rdv_board_native_read(b, 0x64u, 4u, &value) == RDV_OK && value == 0x83cu);
        assert(rdv_board_native_write(b, 0x48u, 1u, 0u) == RDV_OK);
        assert(rdv_board_native_read(b, 0x64u, 4u, &value) == RDV_OK && value == 0x83cu);
        assert(rdv_board_native_write(b, 0x64u, 4u, 0u) == RDV_ERR_CONFIG);
        assert(b->device.risc.issued == 0u && b->device.risc.retired == 0u);
        /* An older unretired result makes decode inspection unsafe even if
         * the previous tick returned a FIFO stall. */
        b->device.risc.stage[RDV_W]->valid = true;
        assert(rdv_board_native_read(b, 0x64u, 4u, &value) == RDV_ERR_CONFIG);
        b->device.risc.stage[RDV_W]->valid = false;
        if (output)
            assert(rdv_fifo_pop(&b->device.risc.output, &value));
        else
            assert(rdv_fifo_push(&b->device.risc.input, 0x89abcdefu));
        /* Host FIFO changes invalidate the stale stall observation. */
        assert(rdv_board_native_read(b, 0x64u, 4u, &value) == RDV_ERR_CONFIG);
        for (unsigned n = 0u; n < 100u && !b->device.risc.halted; ++n)
            assert(rdv_board_tick(b) == RDV_OK);
        assert(b->device.risc.halted && !b->device.risc.faulted);
        if (!output)
            assert(b->device.risc.gpr[129] == 0x89abcdefu);
        assert(rdv_board_native_read(b, 0x64u, 4u, &value) == RDV_OK);
        rdv_board_bus_destroy(b);
        free(b);
        free(ram);
    }
}
/* RDV-EVID-091: installed driver sets PC with JMP; Step; NOP; Step;
 * release. The injected NOP belongs to the paused slot, not to the target. */
static void test_injected_jump_nop_preserves_first_target_instruction(void) {
    for (unsigned explicit_nop = 0u; explicit_nop < 2u; ++explicit_nop) {
        uint8_t *ram = calloc(1u, 2u << 20);
        rdv_board_bus *b = calloc(1u, sizeof(*b));
        rdv_fabric_profile p = profile();
        uint32_t value;
        assert(ram && b);
        assert(rdv_board_bus_init(b, RDV_CHIP_V2200, ram, 2u << 20, NULL, 0u, &p) == RDV_OK);
        assert(rdv_memory_write(&b->device.mem, 0x800u, 4u, 0x10812100u) == RDV_OK);
        assert(rdv_memory_write(&b->device.mem, 0x804u, 4u, 0x6d000000u) == RDV_OK);
        assert(rdv_board_native_write(b, 0x64u, 4u, 0x6c000200u) == RDV_OK);
        assert(rdv_board_native_write(b, 0x48u, 1u, 6u) == RDV_OK);
        for (unsigned n = 0u; n < 100u && b->risc_step_active; ++n)
            assert(rdv_board_tick(b) == RDV_OK);
        assert(b->risc_held && !b->risc_step_active && b->device.risc.retired == 1u);
        assert(!b->device.risc.delay_slot_pending && b->device.risc.host_delay_slot_valid);
        assert(rdv_board_native_write(b, 0x60u, 1u, 129u) == RDV_OK);
        assert(rdv_board_native_read(b, 0x64u, 4u, &value) == RDV_OK && value == 0xfffffff4u);
        if (explicit_nop) {
            assert(rdv_board_native_write(b, 0x64u, 4u, 0u) == RDV_OK);
            assert(rdv_board_native_read(b, 0x64u, 4u, &value) == RDV_OK && value == 0xfffffff4u);
            assert(rdv_board_native_write(b, 0x48u, 1u, 6u) == RDV_OK);
            for (unsigned n = 0u; n < 100u && b->risc_step_active; ++n)
                assert(rdv_board_tick(b) == RDV_OK);
            assert(b->risc_held && !b->risc_step_active && b->device.risc.retired == 2u);
        }
        assert(rdv_board_native_write(b, 0x48u, 1u, 0u) == RDV_OK);
        assert(!b->device.risc.host_delay_slot_valid);
        for (unsigned n = 0u; n < 100u && b->risc_tick_status != RDV_STALL_INPUT; ++n)
            assert(rdv_board_tick(b) == RDV_OK);
        assert(b->risc_tick_status == RDV_STALL_INPUT && !b->device.risc.faulted);
        assert(rdv_board_native_read(b, 0x64u, 4u, &value) == RDV_OK && value == 0x800u);
        assert(b->device.risc.retired == 1u + explicit_nop && b->device.risc.gpr[129] == 0u);
        assert(rdv_board_native_write(b, 0u, 4u, 0x12345678u) == RDV_OK);
        for (unsigned n = 0u; n < 100u && !b->device.risc.halted; ++n)
            assert(rdv_board_tick(b) == RDV_OK);
        assert(b->device.risc.halted && !b->device.risc.faulted);
        assert(b->device.risc.gpr[129] == 0x12345678u &&
               b->device.risc.retired == 3u + explicit_nop);
        assert(rdv_board_native_write(b, 0x48u, 1u, 3u) == RDV_OK);
        assert(!b->device.risc.host_delay_slot_valid);
        b->device.risc.host_delay_slot_valid = true;
        rdv_risc_host_start(&b->device.risc, 0u);
        assert(!b->device.risc.host_delay_slot_valid);
        rdv_board_bus_destroy(b);
        free(b);
        free(ram);
    }
}
/* RDV-EVID-094: compare complete board state by logical stage, normalizing
 * per-instance addresses and unused instruction storage. */
static void normalize_board_addresses(rdv_board_bus *b) {
    rdv_risc *r = &b->device.risc;
    memset(r->stage_storage, 0, sizeof(r->stage_storage));
    for (unsigned i = 0; i < RDV_PIPELINE_DEPTH; ++i) {
        const rdv_latch *latch = r->stage[i];
        if (latch->valid)
            memcpy(&r->stage_storage[i], latch,
                   latch->has_graphics ? sizeof(*latch)
                                       : offsetof(rdv_latch, graphics_write_physical));
        r->stage[i] = NULL;
    }
    b->dynarec = NULL;
    b->device.mem.local = NULL;
    b->device.mem.rom = NULL;
    b->device.mem.read_observer_user = NULL;
    b->device.mem.write_observer_user = NULL;
    b->device.mem.mmio_user = NULL;
    r->memory = NULL;
    r->pixel_user = NULL;
    r->pixel_status_user = NULL;
    r->timing_user = NULL;
    r->prefetch_user = NULL;
    r->graphics.user = NULL;
    r->log_user = NULL;
    b->fabric.attached = NULL;
    b->fabric.bound_risc = NULL;
    b->software_graphics.risc = NULL;
    b->software_graphics.pixel_state = NULL;
    b->software_graphics.fabric = NULL;
    b->pixel_state.memory = NULL;
    b->pixel_state.sync_user = NULL;
    b->host.user = NULL;
    b->native_changed_user = NULL;
    b->device.mem.write_watch_user = NULL;
}
static void assert_same_board_state(const rdv_board_bus *a, const rdv_board_bus *b) {
    rdv_board_bus *ac = malloc(sizeof(*ac)), *bc = malloc(sizeof(*bc));
    assert(ac && bc);
    *ac = *a;
    *bc = *b;
    normalize_board_addresses(ac);
    normalize_board_addresses(bc);
    assert(memcmp(ac, bc, sizeof(*ac)) == 0);
    assert(a->device.mem.local_bytes == b->device.mem.local_bytes);
    assert(memcmp(a->device.mem.local, b->device.mem.local, a->device.mem.local_bytes) == 0);
    assert(rdv_risc_peek_reg(&a->device.risc, 39u) == rdv_risc_peek_reg(&b->device.risc, 39u));
    free(ac);
    free(bc);
}
static rdv_result counter_graphics_tick(void *opaque, uint64_t cycle) {
    rdv_risc *r = opaque;
    (void)cycle;
    ++r->gpr[200];
    return RDV_OK;
}
static void prepare_batch_stall(rdv_board_bus *b, uint8_t *ram) {
    rdv_fabric_profile p = profile();
    assert(rdv_board_bus_init(b, RDV_CHIP_V2200, ram, 2u << 20, NULL, 0u, &p) == RDV_OK);
    assert(rdv_memory_write(&b->device.mem, 0x800u, 4u, 0x10812100u) == RDV_OK);
    assert(rdv_memory_write(&b->device.mem, 0x804u, 4u, 0x6d000000u) == RDV_OK);
    rdv_risc_host_start(&b->device.risc, 0x800u);
    assert(rdv_board_native_write(b, 0x48u, 1u, 0u) == RDV_OK);
    for (unsigned n = 0u; n < 100u && b->risc_tick_status != RDV_STALL_INPUT; ++n)
        assert(rdv_board_tick(b) == RDV_OK);
    assert(b->risc_input_stall_valid && b->device.risc.stage[RDV_D]->pc == 0x800u);
    assert(rdv_risc_write_reg(&b->device.risc, 39u, 0x12345678u) == RDV_OK);
}
/* Input FIFO stalls are legitimate idle transitions even with an unheld
 * RISC. Exercise the real decode/fetch pipeline and interrupt W1C behavior. */
static void test_idle_intr_input_fifo_wait(void) {
    uint8_t *ram = calloc(1u, 2u << 20);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    assert(ram && b);
    prepare_batch_stall(b, ram);
    for (unsigned n = 0u; n < 20u && !(b->interrupt_status & 0x400u); ++n)
        assert(rdv_board_tick(b) == RDV_OK);
    assert(b->chip_idle_previous && (b->interrupt_status & 0x400u));
    assert(rdv_board_native_write(b, 0x45u, 1u, 4u) == RDV_OK);
    for (unsigned n = 0u; n < 12u; ++n) {
        assert(rdv_board_tick(b) == RDV_OK);
        assert(!(b->interrupt_status & 0x400u));
    }
    assert(rdv_board_native_write(b, 0u, 4u, 0x12345678u) == RDV_OK);
    for (unsigned n = 0u; n < 100u && !b->device.risc.halted; ++n)
        assert(rdv_board_tick(b) == RDV_OK);
    assert(b->device.risc.halted && !b->device.risc.faulted);
    assert(b->device.risc.gpr[129] == 0x12345678u);
    assert(b->interrupt_status & 0x400u);
    rdv_board_bus_destroy(b);
    free(b);
    free(ram);
}

static void configure_batch_case(rdv_board_bus *b, unsigned scenario) {
    rdv_risc *r = &b->device.risc;
    switch (scenario) {
    case 0u:
        break; /* stable long wait */
    case 1u:   /* Pending host-visible Flag samples and SignalSys interrupt. */
        assert(rdv_risc_write_reg(r, 37u, 0xb1u) == RDV_OK);
        break;
    case 2u: /* A host FIFO write must resume the first instruction. */
        assert(rdv_board_native_write(b, 0u, 4u, 0x89abcdefu) == RDV_OK);
        break;
    case 3u: { /* Accepted real DMA must run and feed the stalled ALU. */
        rdv_host_bus h = {.read_dword = host_read, .bus_master_enabled = true};
        rdv_board_bind_host_dma(b, h);
        assert(rdv_board_pci_write(b, 4u, 7u) == RDV_OK);
        assert(rdv_board_native_write(b, 0x72u, 1u, 0x0au) == RDV_OK);
        assert(rdv_board_native_write(b, 0x50u, 4u, 0x100u) == RDV_OK);
        break;
    }
    case 4u: { /* An external idle graphics callback may have side effects. */
        rdv_graphics_interface api = {r, NULL, NULL, counter_graphics_tick};
        rdv_risc_bind_graphics(r, &api);
        break;
    }
    case 5u: { /* Real pending Fill Engine work must complete normally. */
        rdv_graphics_packet packet = {0};
        uint64_t token;
        packet.kind = RDV_IC_FILL;
        packet.opcode = 0xe8u;
        packet.fill_registers[0] = 1u;
        packet.fill_registers[1] = UINT32_MAX;
        packet.fill_registers[2] = 0xaabbccddu;
        packet.base_address = 0x100u;
        packet.length = 16u;
        assert(r->graphics.submit(r->graphics.user, &packet, &token) == RDV_OK);
        r->graphics_fill.valid = true;
        r->graphics_fill.token = token;
        r->graphics_fill.opcode = 0xe8u;
        break;
    }
    case 6u: { /* An older W result must retire before batching begins. */
        rdv_latch *w = r->stage[RDV_W];
        memset(w, 0, sizeof(*w));
        assert(rdv_decode(0x76823344u, &w->ir) == RDV_OK);
        w->valid = true;
        w->writes_result = true;
        w->dest = 130u;
        w->dest_physical = 130u;
        w->result = 0x3344u;
        break;
    }
    case 7u: /* Replacing stalled decode must invalidate its old snapshot. */
        assert(rdv_board_native_write(b, 0x48u, 1u, 2u) == RDV_OK);
        assert(rdv_board_native_write(b, 0x64u, 4u, 0x768255aau) == RDV_OK);
        assert(!b->risc_input_stall_valid);
        assert(rdv_board_native_write(b, 0x48u, 1u, 0u) == RDV_OK);
        break;
    case 8u: /* A Step waiting for FIFO is not an ordinary unheld wait. */
        assert(rdv_board_native_write(b, 0x48u, 1u, 6u) == RDV_OK);
        assert(!b->risc_input_stall_valid);
        break;
    case 9u: /* Soft reset consumes only board clocks while asserted. */
        assert(rdv_board_native_write(b, 0x48u, 1u, 3u) == RDV_OK);
        assert(!b->risc_input_stall_valid);
        break;
    case 10u: /* An immutable-PC guard must also verify the actual IR. */
        assert(rdv_decode(0x768255aau, &r->stage[RDV_D]->ir) == RDV_OK);
        break;
    case 11u: /* A not-yet-reflected DMA completion interrupt must latch. */
        b->dma.done = true;
        b->interrupt_status &= (uint16_t)~0x40u;
        break;
    default:
        assert(false);
    }
}
static void test_exact_input_stall_batching(void) {
    assert(rdv_board_run_clocks(NULL, 1u) == RDV_ERR_CONFIG);
    for (unsigned scenario = 0u; scenario < 12u; ++scenario) {
        uint8_t *aram = calloc(1u, 2u << 20), *bram = calloc(1u, 2u << 20);
        rdv_board_bus *a = calloc(1u, sizeof(*a)), *b = calloc(1u, sizeof(*b));
        unsigned budget = scenario < 2u ? 100000u : 1000u;
        assert(aram && bram && a && b);
        prepare_batch_stall(a, aram);
        prepare_batch_stall(b, bram);
        memset(host_words, 0, sizeof(host_words));
        host_words[0x100u / 4u] = 0x200u;
        host_words[0x104u / 4u] = 4u;
        host_words[0x108u / 4u] = 0u;
        host_words[0x10cu / 4u] = 0x80000000u;
        host_words[0x200u / 4u] = 0x89abcdefu;
        configure_batch_case(a, scenario);
        configure_batch_case(b, scenario);
        assert_same_board_state(a, b);
        assert(rdv_board_run_clocks(b, 0u) == RDV_OK);
        assert_same_board_state(a, b);
        for (unsigned n = 0u; n < budget; ++n)
            assert(rdv_board_tick(a) == RDV_OK);
        assert(rdv_board_run_clocks(b, budget) == RDV_OK);
        assert_same_board_state(a, b);
        if (scenario < 2u) {
            assert(a->device.risc.issued == 0u && a->device.risc.retired == 0u);
            assert(rdv_board_native_write(a, 0u, 4u, 0x12345678u) == RDV_OK);
            assert(rdv_board_native_write(b, 0u, 4u, 0x12345678u) == RDV_OK);
            for (unsigned n = 0u; n < 100u; ++n)
                assert(rdv_board_tick(a) == RDV_OK);
            assert(rdv_board_run_clocks(b, 100u) == RDV_OK);
            assert_same_board_state(a, b);
            assert(a->device.risc.halted && a->device.risc.gpr[129] == 0x12345678u);
        }
        if (scenario == 4u)
            assert(a->device.risc.gpr[200] == budget);
        if (scenario == 5u)
            assert(!a->software_graphics.active && !rdv_risc_graphics_busy(&a->device.risc));
        if (scenario == 6u)
            assert(a->device.risc.gpr[130] == 0x3344u);
        if (scenario == 7u || scenario == 10u)
            assert(a->device.risc.gpr[130] == 0x55aau);
        if (scenario == 8u)
            assert(a->risc_step_active && a->device.risc.retired == 0u);
        rdv_board_bus_destroy(a);
        rdv_board_bus_destroy(b);
        free(a);
        free(b);
        free(aram);
        free(bram);
    }
}
static void test_spec_mmio_context_and_interrupts(void) {
    uint8_t *ram = calloc(1u, 2u << 20);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    rdv_fabric_profile cfg = profile();
    uint32_t v = 0u;
    assert(ram && b);
    assert(rdv_board_bus_init(b, RDV_CHIP_V2200, ram, 2u << 20, NULL, 0u, &cfg) == RDV_OK);
    /* RISC-001: msk12 (%56), msk11 (%57), RO writes ignored, riscintr bit 31. */
    assert(rdv_risc_peek_reg(&b->device.risc, 56u) == 0xfffff000u);
    assert(rdv_risc_peek_reg(&b->device.risc, 57u) == 0xfffff800u);
    assert(rdv_risc_write_reg(&b->device.risc, 56u, 123u) == RDV_OK);
    assert(rdv_risc_write_reg(&b->device.risc, 34u, 123u) == RDV_OK);
    /* BOARD-001: PCI config 0x50 R/W & WriteIntr0/WriteIntr1 watchpoints. */
    assert(rdv_board_pci_write(b, 0x50u, 0xa5u) == RDV_OK);
    assert(rdv_board_pci_read(b, 0x50u) == 0xa5u);
    assert(rdv_memory_write(&b->device.mem, 0xffe006c0u, 4u, 0x00001000u) == RDV_OK);
    assert(rdv_memory_write(&b->device.mem, 0xffe006e0u, 4u, 0x00002000u) == RDV_OK);
    assert(rdv_risc_write_reg(&b->device.risc, 47u, (1u << 20) | (1u << 21)) == RDV_OK);
    assert(rdv_board_host_vram_write(b, 0x1004u, 4u, 0xdeadbeefu) == RDV_OK);
    assert((b->interrupt_status & (1u << 11)) != 0u);
    assert((rdv_risc_peek_reg(&b->device.risc, 47u) & 0x80000010u) == 0x80000010u);
    assert(rdv_memory_write(&b->device.mem, 0x2000u, 4u, 0x11223344u) == RDV_OK);
    assert((b->interrupt_status & (1u << 12)) != 0u);
    assert((rdv_risc_peek_reg(&b->device.risc, 47u) & 0x80008020u) == 0x80008020u);
    /* CTX-001: StateIndex 112..133 via Host StateData and RISC MMIO, plus PLL/Palette MMIO. */
    b->device.risc.drawctl = 0x1234u;
    b->device.risc.graphics_count = 0x0042u;
    b->software_graphics.shadow[0] = 0x00070000u;
    b->software_graphics.shadow[1] = 0x00090000u;
    b->software_graphics.shadow[9] = 0x000a5580u;
    b->software_graphics.shadow[10] = 0x000b2280u;
    b->software_graphics.x_negative = true;
    rdv_pixel_registers_apply_hardware_defaults(&b->pixel_state);
    const unsigned indices[] = {112u, 113u, 119u, 121u};
    const uint32_t expected[] = {0x00070000u, 0x00090000u, 0x000a5500u, 0x000b2200u};
    for (unsigned i = 0u; i < sizeof(indices) / sizeof(indices[0]); ++i) {
        assert(rdv_board_native_write(b, 0x60u, 1u, indices[i]) == RDV_OK);
        assert(rdv_board_native_read(b, 0x64u, 4u, &v) == RDV_OK && v == expected[i]);
        assert(rdv_memory_read(&b->device.mem, 0xffe00800u + indices[i] * 8u, 4u, &v) == RDV_OK &&
               v == expected[i]);
    }
    const struct { uint8_t index; uint32_t mask; } pixel_fields[] = {
        {RDV_PIXEL_SRC_MODE, 0x0003feffu}, {RDV_PIXEL_SRC_MASK, 0x07ff07ffu},
        {RDV_PIXEL_STRIDE, 0x00777777u}, {RDV_PIXEL_DST_MODE, 0x03fd7fffu},
        {RDV_PIXEL_PAT_MODE, 0x0003001fu}, {RDV_PIXEL_DITHER_OFFSET, 0x00000033u},
        {RDV_PIXEL_PICK, 0x00030000u}, {RDV_PIXEL_SPEC_COLOR, 0x00ffffffu},
        {RDV_PIXEL_SCISSOR_X, 0x0fff0fffu}, {RDV_PIXEL_TEX4_PALETTE_FIRST, UINT32_MAX},
    };
    for (unsigned i = 0u; i < sizeof(pixel_fields) / sizeof(pixel_fields[0]); ++i) {
        const uint8_t index = pixel_fields[i].index;
        assert(rdv_pixel_registers_write(&b->pixel_state, index, UINT32_MAX) == RDV_OK);
        assert(rdv_board_native_write(b, 0x60u, 1u, index) == RDV_OK);
        assert(rdv_board_native_read(b, 0x64u, 4u, &v) == RDV_OK && v == pixel_fields[i].mask);
        assert(rdv_memory_read(&b->device.mem, 0xffe00800u + index * 8u, 4u, &v) == RDV_OK &&
               v == pixel_fields[i].mask);
    }
    assert(rdv_board_native_write(b, 0x60u, 1u, 131u) == RDV_OK);
    assert(rdv_board_native_read(b, 0x64u, 4u, &v) == RDV_OK && v == 0x1234u);
    assert(rdv_memory_read(&b->device.mem, 0xffe00800u + 132u * 8u, 4u, &v) == RDV_OK &&
           v == 0x00070001u);
    assert(rdv_memory_read(&b->device.mem, 0xffe00800u + 133u * 8u, 4u, &v) == RDV_OK &&
           v == 0x00420000u);
    assert(rdv_memory_write(&b->device.mem, 0xffe00600u, 4u, 0x00381234u) == RDV_OK);
    assert(rdv_memory_read(&b->device.mem, 0xffe00600u, 4u, &v) == RDV_OK && v == 0x00381234u);
    assert(rdv_board_native_write(b, 0x68u, 4u, 0x00054321u) == RDV_OK);
    assert(rdv_memory_write(&b->device.mem, 0xffe00620u, 4u, 0u) == RDV_OK); /* RO for RISC */
    assert(rdv_memory_read(&b->device.mem, 0xffe00620u, 4u, &v) == RDV_OK && v == 0x00054321u);
    /* BOARD-001: DMA_En = 0 pauses DMA timing without losing busy state for context switch. */
    b->dma.busy = true;
    b->dma_due_valid = true;
    assert(rdv_board_native_write(b, 0x72u, 1u, 0x02u) == RDV_OK);
    assert(b->dma.busy && !b->dma_due_valid);
    assert(rdv_board_native_write(b, 0x50u, 4u, 0u) == RDV_OK);
    assert(!b->dma.busy && !b->dma.done);
    /* vQuake / Speedy3D hardware defaults allow unwritten SPR StateData readback
     * and RISC 32-bit sw to PaletteData (0xffe00588) writes R, G, B bytes. */
    rdv_pixel_registers_apply_hardware_defaults(&b->pixel_state);
    assert(rdv_board_native_read(b, 0x41u, 4u, &v) == RDV_OK);
    assert(rdv_board_native_write(b, 0x43u, 2u, 0u) == RDV_OK);
    b->strict_native_io_alignment = true;
    assert(rdv_board_native_read(b, 0x41u, 4u, &v) == RDV_ERR_CONFIG);
    assert(rdv_board_native_write(b, 0x43u, 2u, 0u) == RDV_ERR_CONFIG);
    assert(rdv_board_native_read(b, 0x41u, 1u, &v) == RDV_OK);
    assert(rdv_board_native_write(b, 0x60u, 1u, RDV_PIXEL_Z_BASE) == RDV_OK);
    assert(rdv_board_native_read(b, 0x64u, 4u, &v) == RDV_OK && v == 0u);
    assert(rdv_memory_write(&b->device.mem, 0xffe00588u, 4u, 0x00123456u) == RDV_OK);
    assert(b->native[0xb1] == 0x56u);
    rdv_board_bus_destroy(b);
    free(b);
    free(ram);
}
static void test_fast_risc_executor(void) {
    /* Compare fast single-cycle live-board executor against exact 5-stage
     * rdv_board_tick on ALU, loop + delay slot, load/store, FIFO stall/resume,
     * output FIFO push, SPR, and Fill Engine. */
    uint8_t *aram = calloc(1u, 2u << 20), *bram = calloc(1u, 2u << 20);
    rdv_board_bus *a = calloc(1u, sizeof(*a)), *b = calloc(1u, sizeof(*b));
    rdv_fabric_profile cfg = profile();
    uint32_t out_a = 0u, out_b = 0u, mem_a = 0u, mem_b = 0u;
    const uint32_t prog[] = {
        /* 0x00: li r128, 10        (counter) */
        0x7680000au,
        /* 0x04: li r129, 0         (sum) */
        0x76810000u,
        /* 0x08: loop: add r129, r129, r128 */
        0x10818180u,
        /* 0x0c: bnez r128, -2      (target = 0x10 + (-2)*4 = 0x08) */
        0x61fffe80u,
        /* 0x10: subi r128, r128, 1 (delay slot!) -> executes while r128 tested BEFORE dec?
         * Wait: bnez tested r128==10..1, delay slot decs r128 -> sums 10+9+...+1+0? No:
         * on r128==1, bnez taken, delay slot makes r128=0, next iter adds 0, bnez not taken,
         * delay slot makes r128=-1 -> sum is still 55! */
        0x01808001u,
        /* 0x14: li r130, 0x2000    (VRAM scratch address) */
        0x76822000u,
        /* 0x18: sw r129, 0(r130) */
        0x7a008182u,
        /* 0x1c: lw r131, 0(r130) */
        0x72830082u,
        /* 0x20: addi r132, fifo(33), 0 (stalls until host pushes a word!) */
        0x00842100u,
        /* 0x24: add r133, r131, r132 */
        0x10858384u,
        /* 0x28: addi outfifo(33), r133, 0 */
        0x00218500u,
        /* 0x2c: sprii FGColor(19), 0x1234 */
        0x4e123413u,
        /* 0x30: halt */
        0x6d000000u,
    };
    assert(aram && bram && a && b);
    assert(rdv_board_bus_init(a, RDV_CHIP_V2200, aram, 2u << 20, NULL, 0u, &cfg) == RDV_OK);
    assert(rdv_board_bus_init(b, RDV_CHIP_V2200, bram, 2u << 20, NULL, 0u, &cfg) == RDV_OK);
    /* Put board b into live-board fast mode; keep board a in exact 5-stage mode. */
    rdv_pixel_registers_apply_hardware_defaults(&b->pixel_state);
    rdv_software_graphics_apply_hardware_defaults(&b->software_graphics);
    b->device.risc.strict_hazards = false;
    b->device.mem.wrap_local = true;
    b->device.mem.read_observer = NULL;
    b->device.mem.write_observer = NULL;
    b->device.mem.write_watch = NULL;
    rdv_risc_bind_timing(&b->device.risc, NULL, NULL);
    for (unsigned i = 0u; i < sizeof(prog) / sizeof(prog[0]); ++i) {
        assert(rdv_memory_write(&a->device.mem, i * 4u, 4u, prog[i]) == RDV_OK);
        assert(rdv_memory_write(&b->device.mem, i * 4u, 4u, prog[i]) == RDV_OK);
    }
    rdv_risc_host_start(&a->device.risc, 0u);
    rdv_risc_host_start(&b->device.risc, 0u);
    assert(rdv_board_native_write(a, 0x48u, 1u, 0u) == RDV_OK);
    assert(rdv_board_native_write(b, 0x48u, 1u, 0u) == RDV_OK);
    /* Run both until stalled on empty input FIFO at PC=0x20. */
    for (unsigned n = 0u; n < 400u; ++n)
        assert(rdv_board_tick(a) == RDV_OK);
    assert(rdv_board_run_clocks(b, 400u) == RDV_OK);
    assert(a->risc_tick_status == RDV_STALL_INPUT && b->risc_tick_status == RDV_STALL_INPUT);
    assert(a->device.risc.stage[RDV_D]->valid && a->device.risc.stage[RDV_D]->pc == 0x20u);
    /* Native dispatch can stall before filling the interpreter's decode latch. */
    const rdv_risc *fast_risc = &b->device.risc;
    assert((fast_risc->stage[RDV_D]->valid ? fast_risc->stage[RDV_D]->pc : fast_risc->fetch_pc) == 0x20u);
    assert(a->device.risc.gpr[129] == 55u && b->device.risc.gpr[129] == 55u);
    assert(a->device.risc.gpr[131] == 55u && b->device.risc.gpr[131] == 55u);
    /* Push input word and resume both to HALT. */
    assert(rdv_board_native_write(a, 0u, 4u, 100u) == RDV_OK);
    assert(rdv_board_native_write(b, 0u, 4u, 100u) == RDV_OK);
    for (unsigned n = 0u; n < 100u; ++n)
        assert(rdv_board_tick(a) == RDV_OK);
    assert(rdv_board_run_clocks(b, 100u) == RDV_OK);
    assert(a->device.risc.halted && b->device.risc.halted);
    assert(a->device.risc.gpr[133] == 155u && b->device.risc.gpr[133] == 155u);
    assert(rdv_board_native_read(a, 0u, 4u, &out_a) == RDV_OK && out_a == 155u);
    assert(rdv_board_native_read(b, 0u, 4u, &out_b) == RDV_OK && out_b == 155u);
    assert(rdv_memory_read(&a->device.mem, 0x2000u, 4u, &mem_a) == RDV_OK && mem_a == 55u);
    assert(rdv_memory_read(&b->device.mem, 0x2000u, 4u, &mem_b) == RDV_OK && mem_b == 55u);
    assert(a->pixel_state.words[19] == 0x1234u && b->pixel_state.words[19] == 0x1234u);
    rdv_board_bus_destroy(a);
    rdv_board_bus_destroy(b);
    free(a);
    free(b);
    free(aram);
    free(bram);
}
/* Verify pointer-rotating rdv_risc_run_steady + board_batchable_memory_wait
 * inside rdv_board_run_clocks() WITH FULL rdv_fabric attached is 100% bit-identical
 * to single-tick rdv_board_tick() across cycles, retired, stalls, cache stats, GPRs & VRAM. */
static void test_steady_5stage_fabric_exact(void) {
    uint8_t *aram = calloc(1u, 2u << 20);
    uint8_t *bram = calloc(1u, 2u << 20);
    rdv_board_bus *a = calloc(1u, sizeof(*a));
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    rdv_fabric_profile cfg = profile();
    const uint32_t prog[] = {
        0x76800000u, /* 0x00: li r128, 0 */
        0x00258000u, /* 0x04: addi flag(37), r128, 0 (enable I-cache) */
        0x76810010u, /* 0x08: li r129, 16 (loop count) */
        0x76822000u, /* 0x0c: li r130, 0x2000 (data addr) */
        0x76830007u, /* 0x10: li r131, 7 (accum) */
        /* loop @ 0x14: */
        0x18848381u, /* 0x14: mul r132, r131, r129 (1-cycle mul dep) */
        0x10838384u, /* 0x18: add r131, r131, r132 */
        0x7a008382u, /* 0x1c: sw 0(r130), r131 (cache write + invalidation) */
        0x72850082u, /* 0x20: lw r133, 0(r130) (D-cache/shared miss -> hit) */
        0x10838385u, /* 0x24: add r131, r131, r133 (load-use interlock) */
        0x00828204u, /* 0x28: addi r130, r130, 4 */
        0x61fffa81u, /* 0x2c: bnez r129, -6 -> 0x14 */
        0x01818101u, /* 0x30: subi r129, r129, 1 (delay slot) */
        0x6d000000u, /* 0x34: halt */
    };
    assert(aram && bram && a && b);
    assert(rdv_board_bus_init(a, RDV_CHIP_V2200, aram, 2u << 20, NULL, 0u, &cfg) == RDV_OK);
    assert(rdv_board_bus_init(b, RDV_CHIP_V2200, bram, 2u << 20, NULL, 0u, &cfg) == RDV_OK);
    a->device.risc.strict_hazards = false;
    b->device.risc.strict_hazards = false;
    for (unsigned i = 0u; i < sizeof(prog) / sizeof(prog[0]); ++i) {
        assert(rdv_memory_write(&a->device.mem, i * 4u, 4u, prog[i]) == RDV_OK);
        assert(rdv_memory_write(&b->device.mem, i * 4u, 4u, prog[i]) == RDV_OK);
    }
    rdv_risc_host_start(&a->device.risc, 0u);
    rdv_risc_host_start(&b->device.risc, 0u);
    assert(rdv_board_native_write(a, 0x48u, 1u, 0u) == RDV_OK);
    assert(rdv_board_native_write(b, 0x48u, 1u, 0u) == RDV_OK);
    for (unsigned n = 0u; n < 2000u; ++n)
        assert(rdv_board_tick(a) == RDV_OK);
    assert(rdv_board_run_clocks(b, 2000u) == RDV_OK);
    assert(a->device.risc.halted && b->device.risc.halted);
    assert(a->clock == b->clock);
    assert(a->device.risc.cycles == b->device.risc.cycles);
    assert(a->device.risc.retired == b->device.risc.retired);
    assert(a->device.risc.issued == b->device.risc.issued);
    assert(a->device.risc.stalls == b->device.risc.stalls);
    assert(a->device.risc.branches == b->device.risc.branches);
    assert(a->device.risc.timing_counters.fetch_requests ==
           b->device.risc.timing_counters.fetch_requests);
    assert(a->device.risc.timing_counters.fetch_wait_cycles ==
           b->device.risc.timing_counters.fetch_wait_cycles);
    assert(a->device.risc.timing_counters.data_requests ==
           b->device.risc.timing_counters.data_requests);
    assert(a->device.risc.timing_counters.data_wait_cycles ==
           b->device.risc.timing_counters.data_wait_cycles);
    assert(a->device.risc.timing_counters.multiply_dependency_cycles ==
           b->device.risc.timing_counters.multiply_dependency_cycles);
    assert(a->fabric.stats.i_hits == b->fabric.stats.i_hits);
    assert(a->fabric.stats.i_misses == b->fabric.stats.i_misses);
    assert(a->fabric.stats.d_hits == b->fabric.stats.d_hits);
    assert(a->fabric.stats.d_misses == b->fabric.stats.d_misses);
    assert(a->fabric.stats.shared_hits == b->fabric.stats.shared_hits);
    assert(a->fabric.stats.shared_misses == b->fabric.stats.shared_misses);
    assert(a->fabric.stats.row_hits == b->fabric.stats.row_hits);
    assert(a->fabric.stats.row_misses == b->fabric.stats.row_misses);
    assert(a->fabric.stats.invalidations == b->fabric.stats.invalidations);
    assert(memcmp(a->device.risc.gpr, b->device.risc.gpr, sizeof(a->device.risc.gpr)) == 0);
    assert(memcmp(aram + 0x2000u, bram + 0x2000u, 128u) == 0);

    /* STEP + parallel DRAW must tick software_graphics even when
     * graphics_tick_only_when_busy is enabled. STEP only sets
     * stage[X2].graphics_submitted, not graphics_fill/tri/draw.valid.
     * Hardware defaults also enable the JIT path when it is available, so
     * run the same draw on one board with the JIT explicitly disabled. */
    {
        rdv_board_bus *const boards[] = {a, b};
        const uint32_t draw_prog[] = {
            0x4e000001u, /* 0x100: sprii SrcMode(1), 0 */
            0x4e300003u, /* 0x104: sprii Stride(3), 0x3000 (DstStride=64B) */
            0x4e400004u, /* 0x108: sprii DstBase(4), 0x4000 */
            0x4e000c05u, /* 0x10c: sprii DstMode(5), 0x0c (Replace) */
            0x4e000406u, /* 0x110: sprii DstFmt(6), 4 (RGB565) */
            0x7680ffffu, /* 0x114: li r128, 0xffff */
            0x7781ffffu, /* 0x118: lui r129, 0xffff */
            0x15808081u, /* 0x11c: or r128, r128, r129 -> 0xffffffff */
            0x4f008007u, /* 0x120: spri PMask(7), r128 */
            0x4e00000cu, /* 0x124: sprii PatMode(12), 0 */
            0x4e00200eu, /* 0x128: sprii ScissorX(14), 32 */
            0x4e00200fu, /* 0x12c: sprii ScissorY(15), 32 */
            0x4f008013u, /* 0x130: spri FGColor(19), r128 (0xffffffff) */
            0x76820000u, /* 0x134: li r130, 0 (X=0) */
            0x76830000u, /* 0x138: li r131, 0 (Y=0) */
            0x77840001u, /* 0x13c: lui r132, 1 (dX=+1.0) */
            0x76850000u, /* 0x140: li r133, 0 (dY=0) */
            0xd8868284u, /* 0x144: stepv.xy r134, r130, r132 */
            0x77880004u, /* 0x148: lui r136, 4 (count=4 in high16) */
            0xd78a8800u, /* 0x14c: step.cnt r138, r136, r0 */
            0xe1808284u, /* 0x150: rdrawp r128, r130, r132 */
            0x6d000000u, /* 0x154: halt */
        };
        rdv_board_jit_disable(a);
        for (unsigned n = 0u; n < sizeof(boards) / sizeof(boards[0]); ++n) {
            rdv_board_bus *const board = boards[n];
            uint32_t px0 = 0u, px1 = 0u;
            rdv_pixel_registers_apply_hardware_defaults(&board->pixel_state);
            rdv_software_graphics_apply_hardware_defaults(&board->software_graphics);
            for (unsigned i = 0u; i < sizeof(draw_prog) / sizeof(draw_prog[0]); ++i)
                assert(rdv_memory_write(&board->device.mem, 0x100u + i * 4u, 4u, draw_prog[i]) == RDV_OK);
            rdv_risc_host_start(&board->device.risc, 0x100u);
            assert(rdv_board_run_clocks(board, 500u) == RDV_OK);
            assert(board->device.risc.halted && !board->device.risc.faulted);
            assert(rdv_memory_read(&board->device.mem, 0x4000u, 4u, &px0) == RDV_OK && px0 == 0xffffffffu);
            assert(rdv_memory_read(&board->device.mem, 0x4004u, 4u, &px1) == RDV_OK && px1 == 0xffffffffu);
        }
    }
    rdv_board_bus_destroy(a);
    rdv_board_bus_destroy(b);
    free(a);
    free(b);
    free(aram);
    free(bram);
}
int main(void) {
    test_steady_5stage_fabric_exact();
    test_fast_risc_executor();
    test_spec_mmio_context_and_interrupts();
    test_idle_intr_input_fifo_wait();
    test_exact_input_stall_batching();
    test_injected_jump_nop_preserves_first_target_instruction();
    test_idle_state_reads_without_explicit_hold();
    test_packed_control_reads_share_live_lanes();
    test_driver_step_jumps_after_halt();
    test_cpu_cache_deadlines_share_board_time();
    test_step_fill_drains_and_ignores_cpu_cache_wait();
    test_repeated_decode_injection_preserves_pc_order();
    test_idle_intr_engine_completion();
    test_board_context_and_soft_reset();
    test_board_hold_drains_older_stages();
    test_payload_coherence();
    test_bus_conflicts_and_memctl();
    test_memctl_decode_and_transaction();
    test_fitted_v2200_memory_straps();
    test_pci_and_dma();
    test_board_tick_preserves_risc_fault();
    puts("Stage2B: cache payload, coherency, contention, PCI config, DMA: PASS");
    return 0;
}
