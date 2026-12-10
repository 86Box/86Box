/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-056..058, RDV-EVID-061, RDV-EVID-063, RDV-EVID-076, RDV-EVID-077: software bus-decode
 * and mapping regression vectors. Does not claim that the V2100/V2200 hardware was physically
 * tested.
 */
#include "rdv2x/board_bus.h"
#include "rdv2x/vga_compat.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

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

static void test_decode_matrix(void) {
    for (unsigned mode = 0; mode < 16; ++mode) {
        for (unsigned cmd = 0; cmd < 8; ++cmd) {
            const rdv_vga_decode d = rdv_vga_decode_mode((uint8_t)mode, (uint8_t)cmd);
            const bool vga = (mode & RDV_VGA_MODE_VGA) != 0;
            const bool vesa = (mode & RDV_VGA_MODE_VESA) != 0;
            assert(d.port_decode == ((cmd & 1u) != 0u && (vga || vesa)));
            assert(d.drive_legacy_display == vga);
            if (!(cmd & 2u))
                assert(d.window == RDV_LEGACY_DISABLED);
            else if (vga)
                assert(d.window == RDV_LEGACY_PLANAR_VGA);
            else if (vesa)
                assert(d.window == RDV_LEGACY_LINEAR_VESA);
            else
                assert(d.window == RDV_LEGACY_DISABLED);
        }
    }
}

static void test_bank_translation(void) {
    uint32_t off = 0;
    bool rom = false;
    assert(!rdv_vga_vesa_address(0, 0x9ffff, 1u << 20, 0x20000, &off, &rom));
    assert(!rdv_vga_vesa_address(0, 0xb0000, 1u << 20, 0x20000, &off, &rom));
    assert(!rdv_vga_vesa_address(0, 0xa0000, 1u << 20, 0x20000, NULL, &rom));
    assert(!rdv_vga_vesa_address(0, 0xa0000, 1u << 20, 0x20000, &off, NULL));
    assert(rdv_vga_vesa_address(0, 0xa0000, 1u << 20, 0x20000, &off, &rom));
    assert(off == 0 && !rom);
    assert(rdv_vga_vesa_address(0x00006000u, 0xa0003, 1u << 20, 0x20000, &off, &rom));
    assert(off == 0x6003u && !rom);
    assert(rdv_vga_vesa_address(0x00006000u, 0xaffffu, 1u << 20, 0x20000, &off, &rom));
    assert(off == 0x15fffu);
    assert(!rdv_vga_vesa_address(0x000f8000u, 0xaffffu, 1u << 20, 0x20000, &off, &rom));
    assert(rdv_vga_vesa_address(0x80004000u, 0xa0004u, 1u << 20, 0x20000, &off, &rom));
    assert(off == 0x4004u && rom);
    assert(!rdv_vga_vesa_address(0x8001e000u, 0xa4000u, 1u << 20, 0x20000, &off, &rom));
}

static void test_x86_rom_mapping(void) {
    uint8_t rom[128u * 1024u] = {0};
    assert(rdv_vga_x86_rom_length(NULL, sizeof(rom)) == sizeof(rom));
    assert(rdv_vga_x86_rom_length(rom, sizeof(rom)) == sizeof(rom));
    rom[0] = 0x55u;
    rom[1] = 0xaau;
    rom[2] = 64u; /* 32 KiB conventional option ROM */
    assert(rdv_vga_x86_rom_length(rom, sizeof(rom)) == 32768u);
    rom[2] = 128u;
    assert(rdv_vga_x86_rom_length(rom, sizeof(rom)) == 65536u);
    rom[2] = 48u; /* non-power-of-two, don't guess a mask */
    assert(rdv_vga_x86_rom_length(rom, sizeof(rom)) == sizeof(rom));
    rom[2] = 0u;
    assert(rdv_vga_x86_rom_length(rom, sizeof(rom)) == sizeof(rom));
    rom[2] = 64u;
    assert(rdv_vga_x86_rom_length(rom, 16384u) == 16384u);
}

static void test_extended_ports(void) {
    uint8_t value = 0;
    assert(rdv_vga_extended_read(0x3de, 0xd0000000u, 0x0000e401u, &value));
    assert(value == 0xd0);
    assert(rdv_vga_extended_read(0x3df, 0xd0000000u, 0x0000e401u, &value));
    assert(value == 0xe4);
    assert(!rdv_vga_extended_read(0x3da, 0, 0, &value));
    assert(!rdv_vga_extended_read(0x3de, 0, 0, NULL));
}

static void test_board_state(void) {
    rdv_board_bus *b = calloc(1, sizeof(*b));
    uint8_t *ram = calloc(1, 4u << 20);
    rdv_fabric_profile p = profile();
    assert(b && ram);
    assert(rdv_board_bus_init(b, RDV_CHIP_V2200, ram, 4u << 20, NULL, 0, &p) == RDV_OK);
    assert(b->native[0x5c] == 4u);
    assert(b->native[0x72] == RDV_VGA_MODE_VGA);
    assert(rdv_board_native_write(b, 0x84u, 4u, 0x00001c05u) == RDV_OK);
    /* Writing CRTCCtl.VideoEnable must not clear the VGA_Mode strap. */
    assert(b->native[0x72] == RDV_VGA_MODE_VGA);
    assert(!rdv_vga_legacy_scanout(b->native[0x72], 0x1c05u));
    assert(rdv_vga_compat_scanout(b->native[0x72], 0x1c05u, true));
    /* The x86 option ROM starts in VGA while the RISC is held at reset. */
    assert(!rdv_board_work_pending(b));
    assert(rdv_board_native_write(b, 0x48u, 1u, 0u) == RDV_OK);
    assert(rdv_board_work_pending(b));
    assert(rdv_board_native_write(b, 0x48u, 1u, 2u) == RDV_OK);
    assert(!rdv_board_work_pending(b));
    b->dma.busy = true;
    assert(rdv_board_work_pending(b));
    b->dma.busy = false;
    assert(!rdv_board_work_pending(b));
    assert(rdv_vga_decode_mode(b->native[0x72], 3u).window == RDV_LEGACY_PLANAR_VGA);
    /* Scratch (0x70), Mode (0x72), Scratch1 (0x73) are one dword.
     * Dword writes must update the same board-state view as byte Mode writes.
     */
    assert(rdv_board_native_write(b, 0x70u, 4u, UINT32_C(0x00020460)) == RDV_OK);
    assert(b->native[0x72] == 2u && b->device.vga_mode);
    assert(rdv_board_native_write(b, 0x70u, 4u, UINT32_C(0x00010460)) == RDV_OK);
    assert(b->native[0x72] == 1u && !b->device.vga_mode);
    assert(rdv_board_native_write(b, 0x72u, 1u, RDV_VGA_MODE_VGA) == RDV_OK);
    assert(b->device.vga_mode);
    assert(rdv_board_native_write(b, 0x72u, 1u, RDV_VGA_MODE_VESA) == RDV_OK);
    assert(rdv_vga_decode_mode(b->native[0x72], 3u).window == RDV_LEGACY_LINEAR_VESA);
    assert(rdv_board_native_write(b, 0x74u, 4u, 0x00004000u) == RDV_OK);
    assert(b->bank_select == 0x4000u);
    /* RDV-EVID-076: The actual V2200 BIOS uses OUTB to 0x76 to switch
     * 64 KiB pages (1f, 1e, ..., 00). Rejecting this byte access was the
     * direct cause of the native framebuffer remaining stuck in bank zero.
     */
    uint32_t value = UINT32_MAX;
    assert(rdv_board_native_write(b, 0x76u, 1u, 0x1fu) == RDV_OK);
    assert(b->bank_select == 0x001f4000u);
    assert(rdv_board_native_read(b, 0x76u, 1u, &value) == RDV_OK);
    assert(value == 0x1fu);
    assert(rdv_board_native_read(b, 0x74u, 4u, &value) == RDV_OK);
    assert(value == 0x001f4000u);
    assert(rdv_board_native_write(b, 0x75u, 1u, 0xffu) == RDV_OK);
    assert(b->bank_select == 0x001fe000u); /* reserved b15:14 cleared */
    assert(rdv_board_native_read(b, 0x75u, 1u, &value) == RDV_OK);
    assert(value == 0xe0u);
    assert(rdv_board_native_write(b, 0x76u, 2u, 0x80abu) == RDV_OK);
    assert(b->bank_select == 0x80abe000u);
    assert(rdv_board_native_read(b, 0x76u, 2u, &value) == RDV_OK);
    assert(value == 0x80abu);
    assert(rdv_board_native_write(b, 0x74u, 1u, 0xffu) == RDV_OK);
    assert(b->bank_select == 0x80abe000u);
    assert(b->native[0x74u] == 0u && b->native[0x75u] == 0xe0u && b->native[0x76u] == 0xabu &&
           b->native[0x77u] == 0x80u);
    assert(rdv_board_native_write(b, 0x74u, 4u, 0u) == RDV_OK);
    assert(b->bank_select == 0u);
    assert(rdv_board_native_write(b, 0x72u, 2u, 0u) == RDV_ERR_ALIGNMENT);
    assert(b->native[0x72] == RDV_VGA_MODE_VESA);
    assert(rdv_board_native_write(b, 0x72u, 1u, 0u) == RDV_OK);
    assert(rdv_vga_decode_mode(b->native[0x72], 3u).window == RDV_LEGACY_DISABLED);
    rdv_board_bus_destroy(b);
    assert(!rdv_board_work_pending(b));
    free(b);
    free(ram);
}

int main(void) {
    test_decode_matrix();
    assert(rdv_vga_legacy_scanout(RDV_VGA_MODE_VGA, 0u));
    assert(!rdv_vga_legacy_scanout(RDV_VGA_MODE_VGA, 0x1000u));
    assert(!rdv_vga_legacy_scanout(RDV_VGA_MODE_VESA, 0u));
    /* V2200 Table 5.14a: physical mux goes native with VideoEnable in VGA
     * mode, even though Mode.VGA_Mode is still set. The Stage 2C emulator
     * has no native renderer and must not blank the guest's VGA POST. */
    assert(rdv_vga_compat_scanout(RDV_VGA_MODE_VGA, 0u, true));
    assert(rdv_vga_compat_scanout(RDV_VGA_MODE_VGA, 0x1000u, true));
    assert(!rdv_vga_compat_scanout(RDV_VGA_MODE_VGA, 0x1000u, false));
    assert(!rdv_vga_compat_scanout(RDV_VGA_MODE_VESA, 0x1000u, true));
    assert(!rdv_vga_compat_scanout(0u, 0x1000u, true));
    test_bank_translation();
    test_extended_ports();
    test_x86_rom_mapping();
    test_board_state();
    puts("PASS: RDV2X Stage 2C VGA decode / VESA banking");
    return 0;
}
