/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-057, RDV-EVID-073, RDV-EVID-076, RDV-EVID-077:
 * Reproduce the V2200 option BIOS's observed OUTB to BankSelect + 2 and
 * verify the whole path into native linear 8-bit scanout. Software test;
 * this does not claim a physical-chip comparison.
 */
#include "rdv2x/board_bus.h"
#include "rdv2x/native_crtc.h"
#include "rdv2x/vga_compat.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VRAM_BYTES (4u * 1024u * 1024u)
#define FRAME_BYTES (640u * 480u)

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

static void set_page(rdv_board_bus *b, unsigned page) {
    uint32_t readback = UINT32_MAX;
    assert(rdv_board_native_write(b, 0x76u, 1u, page) == RDV_OK);
    assert(b->bank_select == (page << 16));
    assert(rdv_board_native_read(b, 0x76u, 1u, &readback) == RDV_OK);
    assert(readback == page);
}

static uint32_t window_address(rdv_board_bus *b, uint32_t local_offset) {
    const uint32_t guest_address = 0xa0000u + (local_offset & 0xffffu);
    uint32_t offset = UINT32_MAX;
    bool from_rom = true;
    assert(rdv_vga_vesa_address(b->bank_select, guest_address, b->device.mem.local_bytes, 0u,
                                &offset, &from_rom));
    assert(!from_rom && offset == local_offset);
    return offset;
}

static void test_option_bios_bank_sequence(rdv_board_bus *b, uint8_t *vram) {
    memset(vram, 0u, VRAM_BYTES);
    /* The observed BIOS writes 1f, 1e, ..., 00 into the third byte of
     * the 32-bit BankSelect register. Each value shifts the window by
     * exactly 64 KiB, while the documented register allows 8 KiB steps.
     */
    for (int page = 31; page >= 0; --page) {
        const uint32_t base = (uint32_t)page << 16;
        set_page(b, (unsigned)page);
        for (unsigned i = 0u; i < 3u; ++i) {
            const uint32_t a = base + (i == 0u ? 0u : i == 1u ? 0x3000u : 0xffffu);
            assert(rdv_board_host_vram_write(b, window_address(b, a), 1u, (uint32_t)page + 1u) ==
                   RDV_OK);
        }
    }
    for (unsigned page = 0u; page < 32u; ++page) {
        const uint32_t base = page << 16;
        assert(vram[base] == page + 1u);
        assert(vram[base + 0x3000u] == page + 1u);
        assert(vram[base + 0xffffu] == page + 1u);
    }
    /* An attempted page beyond installed VRAM must fail mapping, not
     * wrap or overwrite a previous page. This mirrors the BIOS's high
     * probe values without inventing a DRAM-address mirror rule.
     */
    set_page(b, 0xf0u);
    {
        uint32_t offset = 0u;
        bool rom = false;
        assert(!rdv_vga_vesa_address(b->bank_select, 0xa0000u, VRAM_BYTES, 0u, &offset, &rom));
    }
}

static void test_full_native_frame(rdv_board_bus *b, uint8_t *vram) {
    rdv_native_crtc crtc;
    uint32_t pixels[640u] = {0};
    uint32_t palette[256u] = {0};
    const uint32_t horizontal = 79u | (5u << 9) | (11u << 16) | (1u << 21);
    const uint32_t vertical = 479u | (32u << 11) | (1u << 17) | (9u << 20);

    memset(vram, 0u, VRAM_BYTES);
    for (unsigned i = 0u; i < 256u; ++i)
        palette[i] = i * UINT32_C(0x010101);
    rdv_native_crtc_init(&crtc);
    assert(rdv_native_crtc_write(&crtc, 0x88u, 4u, horizontal));
    assert(rdv_native_crtc_write(&crtc, 0x8cu, 4u, vertical));
    assert(rdv_native_crtc_write(&crtc, 0x98u, 4u, 64u));
    assert(rdv_native_crtc_write(&crtc, 0x94u, 4u, 0u));
    assert(rdv_native_crtc_write(&crtc, 0x84u, 4u, 0x1c02u));
    assert(crtc.timing_valid && crtc.pitch == 640u);

    for (uint32_t addr = 0u; addr < FRAME_BYTES; addr += 4u) {
        const uint32_t page = addr >> 16;
        uint32_t offset;
        uint32_t value = 0u;
        if ((addr & 0xffffu) == 0u)
            set_page(b, page);
        offset = window_address(b, addr);
        for (unsigned lane = 0u; lane < 4u; ++lane)
            value |= (((addr + lane) / 640u + (addr + lane) % 640u) & 0xffu) << (8u * lane);
        assert(rdv_board_host_vram_write(b, offset, 4u, value) == RDV_OK);
    }
    /* Check every byte, including the lines that were absent in the
     * original 64-KiB-only coverage log. */
    for (uint32_t addr = 0u; addr < FRAME_BYTES; ++addr)
        assert(vram[addr] == ((addr / 640u + addr % 640u) & 0xffu));

    for (unsigned line = 0u; line < 480u; line += 119u) {
        assert(rdv_native_crtc_render8(&crtc, vram, VRAM_BYTES, palette, 255u, line, pixels, 640u));
        for (unsigned x = 0u; x < 640u; ++x)
            assert(pixels[x] == palette[(line + x) & 0xffu]);
    }
    assert(rdv_native_crtc_render8(&crtc, vram, VRAM_BYTES, palette, 255u, 479u, pixels, 640u));
    for (unsigned x = 0u; x < 640u; ++x)
        assert(pixels[x] == palette[(479u + x) & 0xffu]);
}

int main(void) {
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    uint8_t *vram = calloc(1u, VRAM_BYTES);
    rdv_fabric_profile p = profile();
    assert(b && vram);
    assert(rdv_board_bus_init(b, RDV_CHIP_V2200, vram, VRAM_BYTES, NULL, 0u, &p) == RDV_OK);
    assert(rdv_board_native_write(b, 0x43u, 1u, 1u) == RDV_OK);
    assert(rdv_board_native_write(b, 0x72u, 1u, 1u) == RDV_OK);
    test_option_bios_bank_sequence(b, vram);
    test_full_native_frame(b, vram);
    rdv_board_bus_destroy(b);
    free(vram);
    free(b);
    puts("PASS: V2200 BIOS byte-lane bank switching and full native framebuffer");
    return 0;
}
