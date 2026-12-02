/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-073: V2200 MemEndian §5.4 interpreted in canonical RISC memory.
 * Independent direct PCI and native VESA scanout byte-lane regression.
 */
#include "rdv2x/board_bus.h"
#include "rdv2x/native_crtc.h"
#include "rdv2x/vga_compat.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CAPACITY (1024u * 1024u)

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

static void set_mode(rdv_board_bus *b, uint8_t mode) {
    assert(rdv_board_native_write(b, 0x43u, 1u, mode) == RDV_OK);
}

static void check_lane_modes(rdv_board_bus *b, uint8_t *ram) {
    uint32_t x = 0u;
    const uint8_t expected[4][4] = {{0x11u, 0x22u, 0x33u, 0x44u},
                                    {0x44u, 0x33u, 0x22u, 0x11u},
                                    {0x22u, 0x11u, 0x44u, 0x33u},
                                    {0x33u, 0x44u, 0x11u, 0x22u}};
    for (uint8_t mode = 0u; mode < 4u; ++mode) {
        memset(ram, 0u, 16u);
        set_mode(b, mode);
        assert(rdv_board_host_vram_write(b, 0u, 4u, UINT32_C(0x11223344)) == RDV_OK);
        assert(memcmp(ram, expected[mode], 4u) == 0);
        assert(rdv_board_host_vram_read(b, 0u, 4u, &x) == RDV_OK);
        assert(x == UINT32_C(0x11223344));
    }
    memset(ram, 0u, 8u);
    set_mode(b, 0u);
    assert(rdv_board_host_vram_write(b, 0u, 4u, UINT32_C(0x11223344)) == RDV_OK);
    assert(rdv_memory_read(&b->device.mem, 0u, 4u, &x) == RDV_OK);
    assert(x == UINT32_C(0x11223344));

    /* Table 5.4 expressly calls out byte-address identity in mode 01. */
    memset(ram, 0u, 8u);
    set_mode(b, 1u);
    for (uint32_t i = 0u; i < 8u; ++i)
        assert(rdv_board_host_vram_write(b, i, 1u, 0x10u + i) == RDV_OK);
    for (uint32_t i = 0u; i < 8u; ++i) {
        assert(ram[i] == 0x10u + i);
        assert(rdv_memory_read(&b->device.mem, i, 1u, &x) == RDV_OK);
        assert(x == 0x10u + i);
    }
    /* Mode 11 preserves halfword addresses and values. */
    memset(ram, 0u, 8u);
    set_mode(b, 3u);
    assert(rdv_board_host_vram_write(b, 0u, 2u, UINT32_C(0x1234)) == RDV_OK);
    assert(rdv_board_host_vram_write(b, 2u, 2u, UINT32_C(0x5678)) == RDV_OK);
    assert(rdv_memory_read(&b->device.mem, 0u, 2u, &x) == RDV_OK && x == 0x1234u);
    assert(rdv_memory_read(&b->device.mem, 2u, 2u, &x) == RDV_OK && x == 0x5678u);

    /* Unaligned x86 PCI LFB accesses (including 4-byte and 256-byte boundary
     * crossings) must succeed via per-byte lane mapping instead of being
     * dropped or returning 0xffffffff (Interstate '76 8bpp DirectDraw Lock +
     * Win95 16bpp GDI LFB reads/writes). */
    for (uint8_t mode = 0u; mode < 4u; ++mode) {
        static const uint32_t offs[] = {1u, 2u, 3u, 0xfeu, 0xffu};
        set_mode(b, mode);
        for (size_t idx = 0u; idx < sizeof(offs) / sizeof(offs[0]); ++idx) {
            const uint32_t off = offs[idx];
            memset(ram, 0u, 512u);
            assert(rdv_board_host_vram_write(b, off, 2u, 0xa55au) == RDV_OK);
            assert(rdv_board_host_vram_read(b, off, 2u, &x) == RDV_OK && x == 0xa55au);
            memset(ram, 0u, 512u);
            assert(rdv_board_host_vram_write(b, off, 4u, 0x12345678u) == RDV_OK);
            assert(rdv_board_host_vram_read(b, off, 4u, &x) == RDV_OK && x == 0x12345678u);
            if (mode == 1u) {
                assert(ram[off + 0u] == 0x78u && ram[off + 1u] == 0x56u &&
                       ram[off + 2u] == 0x34u && ram[off + 3u] == 0x12u);
            }
        }
    }
}

static void check_vesa_scanout(rdv_board_bus *b, uint8_t *ram) {
    rdv_native_crtc c;
    uint32_t rgb[640] = {0u};
    uint32_t pal[256] = {0u};
    uint32_t offset = 0u;
    bool rom_selected = true;
    const uint32_t h = 79u | (5u << 9) | (11u << 16) | (1u << 21);
    const uint32_t v = 479u | (32u << 11) | (1u << 17) | (9u << 20);
    memset(ram, 0, CAPACITY);
    set_mode(b, 1u);
    rdv_native_crtc_init(&c);
    assert(rdv_native_crtc_write(&c, 0x88u, 4u, h));
    assert(rdv_native_crtc_write(&c, 0x8cu, 4u, v));
    assert(rdv_native_crtc_write(&c, 0x98u, 4u, 64u));
    assert(rdv_native_crtc_write(&c, 0x94u, 4u, 0u));
    assert(rdv_native_crtc_write(&c, 0x84u, 4u, 0x1c02u));
    assert(c.timing_valid && c.pitch == 640u);
    for (unsigned i = 0u; i < 8u; ++i)
        pal[i] = i * 0x10101u;
    for (uint32_t i = 0u; i < 8u; ++i) {
        assert(rdv_vga_vesa_address(0u, 0xa0000u + i, CAPACITY, 0u, &offset, &rom_selected));
        assert(!rom_selected && offset == i);
        assert(rdv_board_host_vram_write(b, offset, 1u, i) == RDV_OK);
    }
    assert(rdv_native_crtc_render8(&c, ram, CAPACITY, pal, 255u, 0u, rgb, 640u));
    for (unsigned i = 0u; i < 8u; ++i)
        assert(rgb[i] == pal[i]);
    /* Bank 1 addresses 8 KiB ahead; the VRAM contents must remain linear. */
    assert(rdv_vga_vesa_address(0x2000u, 0xa0000u, CAPACITY, 0u, &offset, &rom_selected));
    assert(offset == 0x2000u && !rom_selected);
    assert(rdv_board_host_vram_write(b, offset, 1u, 7u) == RDV_OK);
    assert(ram[0x2000u] == 7u);
}

/* RDV-EVID-087: independent PCI/RISC/fill-to-native display regression.
 * A numeric red pixel must remain red across all producer paths. */
static void check_truecolor_sources(rdv_board_bus *b, uint8_t *ram) {
    const uint32_t formats[] = {4u, 5u, 6u, 12u};
    const uint32_t red[] = {0xf800u, 0x0f00u, 0x7c00u, 0x00ff0000u};
    rdv_native_crtc c;
    uint32_t rgb[640];
    for (unsigned fmt = 0u; fmt < 4u; ++fmt) {
        const unsigned width = fmt == 3u ? 4u : 2u;
        memset(ram, 0u, CAPACITY);
        rdv_fabric_invalidate_all(&b->fabric);
        rdv_native_crtc_init(&c);
        assert(rdv_native_crtc_write(&c, 0x88u, 4u, 79u | (5u << 9u) | (11u << 16u) | (1u << 21u)));
        assert(
            rdv_native_crtc_write(&c, 0x8cu, 4u, 479u | (32u << 11u) | (1u << 17u) | (9u << 20u)));
        assert(rdv_native_crtc_write(&c, 0x98u, 4u, 64u));
        assert(rdv_native_crtc_write(&c, 0x94u, 4u, 0x2000u));
        assert(rdv_native_crtc_write(&c, 0x84u, 4u, 0x1c00u | formats[fmt]));
        set_mode(b, width == 4u ? 0u : 3u);
        assert(rdv_board_host_vram_write(b, 0x2000u, width, red[fmt]) == RDV_OK);
        assert(rdv_native_crtc_render(&c, ram, CAPACITY, NULL, 255u, 0u, rgb, 640u));
        assert(rgb[0] == 0xff0000u && rgb[1] == 0u);

        rdv_risc_reset_held(&b->device.risc);
        rdv_software_graphics_reset(&b->software_graphics);
        b->device.risc.gpr[128] = width;
        b->device.risc.gpr[129] = UINT32_MAX;
        b->device.risc.gpr[130] = width == 4u ? red[fmt] : red[fmt] | (red[fmt] << 16u);
        b->device.risc.gpr[160] = 0x2000u;
        b->device.risc.gpr[161] = 8u;
        b->device.risc.gpr[176] = 8u * width;
        assert(rdv_memory_write(&b->device.mem, 0u, 4u, 0xe890a0b0u) == RDV_OK);
        assert(rdv_memory_write(&b->device.mem, 4u, 4u, 0x6d000000u) == RDV_OK);
        rdv_risc_host_start(&b->device.risc, 0u);
        assert(rdv_board_native_write(b, 0x48u, 1u, 0u) == RDV_OK);
        for (unsigned i = 0u;
             i < 300u && (!b->device.risc.halted || rdv_risc_graphics_busy(&b->device.risc)); ++i)
            assert(rdv_board_tick(b) == RDV_OK);
        assert(b->device.risc.halted && !b->device.risc.faulted);
        assert(!rdv_risc_graphics_busy(&b->device.risc));
        assert(rdv_native_crtc_render(&c, ram, CAPACITY, NULL, 255u, 0u, rgb, 640u));
        for (unsigned i = 0u; i < 8u; ++i)
            assert(rgb[i] == 0xff0000u);
        assert(rgb[8] == 0u);
    }
}

/* Regression for Windows NT5/XP (VERITEM.SYS + VERITED.DLL) and Win9x VRAM
 * sizing probes over the fixed 16 MiB PCI BAR0 linear framebuffer aperture. */
static void check_lfb_vram_sizing_probes(void) {
    static const unsigned sizes_mb[4] = {2u, 4u, 8u, 16u};
    const rdv_fabric_profile p = profile();
    for (size_t s = 0u; s < 4u; ++s) {
        const uint32_t vram_bytes = sizes_mb[s] << 20u;
        uint8_t *ram = calloc(vram_bytes, 1u);
        rdv_board_bus *b = calloc(1u, sizeof(*b));
        uint32_t val = 0u;
        assert(ram != NULL && b != NULL);
        assert(rdv_board_bus_init(b, RDV_CHIP_V2200, ram, vram_bytes, NULL, 0u, &p) == RDV_OK);
        b->device.mem.wrap_local = false;
        b->device.mem.permissive_unpopulated = true;
        set_mode(b, 0u);

        /* 1. Exact VERITEM.SYS (_VteFindAdapter) aliasing probe at +4MB and +8MB. */
        assert(rdv_board_host_lfb_read(b, 0u, 4u, &val) == RDV_OK);
        const uint32_t pat = ~val;
        assert(rdv_board_host_lfb_write(b, 0u, 4u, pat) == RDV_OK);
        assert(rdv_board_host_lfb_write(b, 4u << 20u, 4u, pat - 1u) == RDV_OK);
        assert(rdv_board_host_lfb_read(b, 0u, 4u, &val) == RDV_OK);
        uint32_t detected_miniport = 0u;
        if (val == pat - 1u) {
            detected_miniport = 4u << 20u;
        } else {
            assert(rdv_board_host_lfb_write(b, 8u << 20u, 4u, pat - 2u) == RDV_OK);
            assert(rdv_board_host_lfb_read(b, 0u, 4u, &val) == RDV_OK);
            detected_miniport = (val == pat - 2u) ? (8u << 20u) : (16u << 20u);
        }
        const uint32_t expected_miniport = (sizes_mb[s] <= 4u) ? (4u << 20u) : vram_bytes;
        assert(detected_miniport == expected_miniport);

        /* 2. Exact VERITED.DLL (_v_get_board_memorysize) 8x2MB descending probe. */
        for (unsigned i = 0u; i < 8u; ++i) {
            const unsigned bank = 7u - i;
            assert(rdv_board_host_lfb_write(b, bank << 21u, 4u, 1u << bank) == RDV_OK);
        }
        uint32_t banks[8] = {0u};
        for (unsigned i = 0u; i < 8u; ++i) {
            assert(rdv_board_host_lfb_write(b, 8u, 4u, UINT32_C(0xffffff00)) == RDV_OK);
            assert(rdv_board_host_lfb_read(b, i << 21u, 4u, &banks[i]) == RDV_OK);
        }
        const unsigned period = sizes_mb[s] / 2u;
        for (unsigned i = 0u; i < 8u; ++i)
            assert(banks[i] == (1u << (i % period)));

        /* 3. Unaligned 32-bit LFB access straddling end of installed VRAM wraps cleanly. */
        set_mode(b, 1u);
        assert(rdv_board_host_lfb_write(b, vram_bytes - 2u, 4u, UINT32_C(0x11223344)) == RDV_OK);
        assert(rdv_board_host_lfb_read(b, vram_bytes - 2u, 4u, &val) == RDV_OK);
        assert(val == UINT32_C(0x11223344));
        assert(ram[vram_bytes - 2u] == 0x44u && ram[vram_bytes - 1u] == 0x33u &&
               ram[0u] == 0x22u && ram[1u] == 0x11u);

        /* 4. RISC local memory remains non-wrapping when wrap_local=false so
         * out-of-bounds microcode/renderer writes never clobber low VRAM. */
        if (vram_bytes < (16u << 20u)) {
            assert(rdv_memory_write(&b->device.mem, 0u, 4u, UINT32_C(0xdeadbeef)) == RDV_OK);
            assert(rdv_memory_write(&b->device.mem, vram_bytes, 4u, UINT32_C(0x12345678)) == RDV_OK);
            assert(rdv_memory_read(&b->device.mem, 0u, 4u, &val) == RDV_OK);
            assert(val == UINT32_C(0xdeadbeef));
        }

        rdv_board_bus_destroy(b);
        free(b);
        free(ram);
    }
}

/* RDV-EVID-216: decoded field injection and raw local-memory layout. */
static void check_video_input(rdv_board_bus *b, uint8_t *ram) {
    static const uint8_t samples[] = {0x11, 0x22, 0x33, 0x44, 0x55};
    static const uint8_t expected[4][4] = {
        {0x22, 0x33, 0x44, 0x11}, {0x22, 0x11, 0x44, 0x33},
        {0x11, 0x22, 0x33, 0x44}, {0x11, 0x44, 0x33, 0x22}
    };
    const rdv_video_input_line lines[] = {
        {samples, sizeof(samples), true},
        {NULL, 0u, false},
        {samples, sizeof(samples), false}
    };
    uint32_t value;
    memset(ram, 0, CAPACITY);
    set_mode(b, 1u); /* Capture is unaffected by the PCI byte-swap setting. */
    assert(rdv_board_native_write(b, 0xd4u, 4u, 0u) == RDV_OK);
    assert(rdv_board_video_input_field(b, false, lines, 3u) == 0u);
    assert(!(b->interrupt_status & 0x300u));

    assert(rdv_memory_write(&b->device.mem, 0xffe00680u, 4u, 0x200u) == RDV_OK);
    assert(rdv_board_native_read(b, 0xd0u, 4u, &value) == RDV_OK && value == 0x200u);
    for (unsigned order = 0; order < 4; ++order) {
        assert(rdv_board_native_write(b, 0xd4u, 4u, 0x40000400u | (order << 24u)) == RDV_OK);
        assert(rdv_memory_read(&b->device.mem, 0xffe006a0u, 4u, &value) == RDV_OK);
        assert(value == (0x40000400u | (order << 24u)));
        assert(rdv_board_video_input_field(b, false, lines, 3u) == 4u);
        assert(memcmp(ram + 0x1000u + 1280u, expected[order], 4u) == 0);
        assert(ram[0x1000u] == 0u && ram[0x1000u + 1284u] == 0u);
    }
    assert(b->interrupt_status & (1u << 8u));
    assert(!(b->interrupt_enable & (1u << 8u)));
    value = rdv_risc_peek_reg(&b->device.risc, 47u);
    assert((value & 0x8000400cu) == 4u);
    assert(rdv_risc_write_reg(&b->device.risc, 47u, (1u << 19u) | 4u) == RDV_OK);
    assert(rdv_board_native_write(b, 0x45u, 1u, 1u) == RDV_OK);
    assert(!(b->interrupt_status & 0x300u));

    assert(rdv_board_native_write(b, 0xd4u, 4u, 0xc2000400u) == RDV_OK);
    assert(rdv_board_video_input_field(b, true, lines, 3u) == 8u);
    assert(memcmp(ram + 0x2000u, samples, 4u) == 0);
    assert(ram[0x2000u + 2560u] == 0u);
    assert(memcmp(ram + 0x2000u + 3840u, samples, 4u) == 0);
    assert((b->interrupt_status & 0x300u) == 0x200u);
    value = rdv_risc_peek_reg(&b->device.risc, 47u);
    assert((value & 0x8000400cu) == 0x80004008u);
    assert(rdv_board_native_write(b, 0xd4u, 4u, 0xe2000600u) == RDV_OK);
    assert(rdv_board_video_input_field(b, true, lines, 3u) == 0u);
    assert(ram[0x3000u] == 0u);

    /* Clip to both stride and field height, regardless of source length. */
    uint8_t long_line[1290];
    rdv_video_input_line long_field[241] = {0};
    memset(long_line, 0x7c, sizeof(long_line));
    long_field[239] = (rdv_video_input_line){long_line, sizeof(long_line), false};
    long_field[240] = long_field[239];
    assert(rdv_board_native_write(b, 0xd4u, 4u, 0x42000400u) == RDV_OK);
    assert(rdv_board_video_input_field(b, false, long_field, 241u) == 1280u);
    assert(ram[0x1000u + 240u * 1280u - 1u] == 0x7cu);
    assert(ram[0x1000u + 240u * 1280u] == 0u);
    assert(rdv_board_native_write(b, 0xd0u, 4u, (CAPACITY - 8u) / 8u) == RDV_OK);
    assert(rdv_board_video_input_field(b, false, long_field + 240u, 1u) == 8u);
    assert(ram[CAPACITY - 1u] == 0x7cu && ram[0] == 0u);

    assert(rdv_board_native_write(b, 0x48u, 1u, 1u) == RDV_OK);
    assert(rdv_board_native_read(b, 0xd4u, 4u, &value) == RDV_OK && (value >> 30u) == 0u);
    assert(rdv_board_video_input_field(b, false, lines, 3u) == 0u);
    assert(!(b->interrupt_status & 0x300u));
}

int main(void) {
    uint8_t *ram = calloc(CAPACITY, 1u);
    rdv_board_bus *b = calloc(1u, sizeof(*b));
    rdv_fabric_profile p = profile();
    assert(ram != NULL && b != NULL);
    assert(rdv_board_bus_init(b, RDV_CHIP_V2200, ram, CAPACITY, NULL, 0u, &p) == RDV_OK);
    check_lane_modes(b, ram);
    check_vesa_scanout(b, ram);
    check_truecolor_sources(b, ram);
    check_video_input(b, ram);
    rdv_board_bus_destroy(b);
    free(b);
    free(ram);
    check_lfb_vram_sizing_probes();
    puts("RDV2X VRAM host lane and VESA scanout tests passed");
    return 0;
}
