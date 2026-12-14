/* SPDX-License-Identifier: GPL-2.0-or-later
 * Regression: 86Box PCI/MMIO FIFOs must not silently lose a full-FIFO write.
 * The executable merely verifies transport semantics and bounds. It does
 * not claim to model a measured PCI wait-state duration.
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
    p.mclk_numerator = p.mclk_denominator = 1u;
    p.hit_cycles = 1u;
    p.row_hit_mclks = 2u;
    p.row_miss_mclks = 4u;
    p.precharge_mclks = p.burst_mclks = 2u;
    return p;
}

int main(void) {
    uint8_t *vram = calloc(1u, 4u * 1024u * 1024u);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    rdv_fabric_profile p = profile();
    unsigned i, waited = UINT32_MAX;
    uint32_t word;
    assert(b && vram);
    assert(rdv_board_bus_init(b, RDV_CHIP_V2200, vram, 4u * 1024u * 1024u, NULL, 0u, &p) == RDV_OK);
    assert(b->device.risc.input.limit == 32u);

    /* No running firmware: the full FIFO must reject backpressure without
     * corrupting existing words, changing ordering, or claiming success. */
    for (i = 0u; i < 32u; ++i)
        assert(rdv_board_native_write(b, 0u, 4u, 0x10000000u | i) == RDV_OK);
    assert(rdv_board_native_write_wait(b, 0u, 4u, 0xfeed1234u, 64u, &waited) == RDV_STALL_INPUT);
    assert(b->device.risc.input.size == 32u);
    assert(waited == 0u);
    for (i = 0u; i < 32u; ++i) {
        assert(rdv_fifo_pop(&b->device.risc.input, &word));
        assert(word == (0x10000000u | i));
    }
    assert(!rdv_fifo_pop(&b->device.risc.input, &word));

    /* The same transaction must be accepted exactly once once capacity
     * actually exists; normal register writes don't run any device clocks. */
    assert(rdv_board_native_write_wait(b, 0u, 4u, 0xfeed1234u, 64u, &waited) == RDV_OK);
    assert(waited == 0u);
    assert(b->device.risc.input.size == 1u);
    assert(rdv_fifo_pop(&b->device.risc.input, &word) && word == 0xfeed1234u);

    /* A direct admission must preserve an earlier pop's FIFO-low IRQ edge,
     * even if its new word returns the occupancy to the prior threshold. */
    assert(rdv_board_native_write(b, 0x49u, 1u, 31u) == RDV_OK);
    const uint64_t before_clock = b->clock;
    assert(rdv_board_host_fifo_write(b, 0u, 4u, 0x11223344u) == RDV_OK);
    assert(!b->fifo_low_above && b->device.risc.input.size == 1u);
    assert(rdv_board_native_write(b, 0x44u, 1u, 2u) == RDV_OK);
    assert(!(b->interrupt_status & 2u));
    assert(rdv_fifo_pop(&b->device.risc.input, &word) && word == 0x11223344u);
    assert(rdv_board_host_fifo_write(b, 12u, 4u, 0x55667788u) == RDV_OK);
    assert(!b->fifo_low_above && b->device.risc.input.size == 1u);
    assert(b->interrupt_status & 2u);
    assert(b->clock == before_clock && !rdv_board_host_fifo_pending(b));
    assert(rdv_fifo_pop(&b->device.risc.input, &word) && word == rdv_dma_swap_word(0x55667788u, 3u));
    assert(rdv_board_native_write(b, 0x49u, 1u, 0u) == RDV_OK);

    /* When a real guest RISC instruction consumes a FIFO entry, a blocked
     * PCI dword resumes. Check both the consumed first word and every
     * remaining word, rather than inferring progress from a FIFO counter. */
    for (i = 0u; i < 32u; ++i)
        assert(rdv_board_native_write(b, 0u, 4u, 0x20000000u | i) == RDV_OK);
    assert(rdv_memory_write(&b->device.mem, 0u, 4u, 0x10b42100u) == RDV_OK);
    assert(rdv_memory_write(&b->device.mem, 4u, 4u, 0x6d000000u) == RDV_OK);
    rdv_risc_host_start(&b->device.risc, 0u);
    assert(rdv_board_native_write(b, 0x48u, 1u, 0u) == RDV_OK);
    assert(rdv_board_native_write_wait(b, 0u, 4u, 0xfeed1234u, 4096u, &waited) == RDV_OK);
    assert(waited > 0u);
    for (i = 0u; i < 1000u && !b->device.risc.halted; ++i)
        assert(rdv_board_tick(b) == RDV_OK);
    assert(b->device.risc.halted && !b->device.risc.faulted);
    assert(b->device.risc.gpr[180] == 0x20000000u);
    assert(b->device.risc.input.size == 32u);
    for (i = 1u; i < 32u; ++i) {
        assert(rdv_fifo_pop(&b->device.risc.input, &word));
        assert(word == (0x20000000u | i));
    }
    assert(rdv_fifo_pop(&b->device.risc.input, &word) && word == 0xfeed1234u);
    assert(!rdv_fifo_pop(&b->device.risc.input, &word));

    /* 86Box cannot retry host I/O. Verify a 100-word burst beyond the real
     * 32-slot device FIFO is retained in a separate ordered host queue.
     * Exercise all four native input aperture byte-swap variants, plus
     * growth and wraparound of the staging ring. */
    assert(rdv_board_native_write(b, 0x48u, 1u, 1u) == RDV_OK);
    assert(rdv_board_native_write(b, 0x48u, 1u, 2u) == RDV_OK);
    assert(b->device.risc.input.size == 0u);
    for (i = 0u; i < 132u; ++i) {
        const unsigned lane = (i & 3u) * 4u;
        const uint32_t submitted = 0x55000000u | i;
        assert(rdv_board_host_fifo_write(b, lane, 4u, submitted) == RDV_OK);
    }
    assert(b->device.risc.input.size == 32u);
    assert(rdv_board_host_fifo_pending(b) == 100u);
    assert(!rdv_board_work_pending(b)); /* A full held core cannot drain. */
    assert(b->host_fifo_staged >= 100u);
    assert(rdv_board_native_read(b, 0x40u, 1u, &word) == RDV_OK && word == 0u);
    assert(!b->fifo_low_above);
    for (i = 0u; i < 132u; ++i) {
        const uint32_t expected = rdv_dma_swap_word(0x55000000u | i, i & 3u);
        /* Free one slot and let the staging queue admit the next oldest word. */
        assert(rdv_fifo_pop(&b->device.risc.input, &word));
        assert(word == expected);
        if (i < 100u)
            assert(rdv_board_work_pending(b)); /* Staging can now admit one word. */
        assert(rdv_board_tick(b) == RDV_OK);
        assert(rdv_board_host_fifo_pending(b) == (i < 100u ? 99u - i : 0u));
    }
    assert(b->device.risc.input.size == 0u);
    assert(rdv_board_native_read(b, 0x40u, 1u, &word) == RDV_OK && word == 31u);
    assert(b->fifo_low_above);
    /* A reset cancels the entire undelivered suffix, not just the hardware
     * FIFO, so no stale commands may execute after a Win95 mode change. */
    for (i = 0u; i < 40u; ++i)
        assert(rdv_board_host_fifo_write(b, 0u, 4u, 0xc0000000u | i) == RDV_OK);
    assert(rdv_board_host_fifo_pending(b) == 8u);
    assert(rdv_board_native_write(b, 0x48u, 1u, 1u) == RDV_OK);
    assert(rdv_board_host_fifo_pending(b) == 0u);
    assert(b->device.risc.input.size == 0u);

    /* A pending IdleIntr edge must receive a real board tick even when the
     * RISC is held and no engine work remains. */
    assert(rdv_board_native_write(b, 0x48u, 1u, 2u) == RDV_OK);
    b->chip_idle_previous = false;
    assert(rdv_board_work_pending(b));
    assert(rdv_board_tick(b) == RDV_OK);
    assert(b->chip_idle_previous);
    assert(b->interrupt_status & 0x400u);

    rdv_board_bus_destroy(b);
    free(b);
    free(vram);
    puts("host FIFO backpressure: PASS");
    return 0;
}
