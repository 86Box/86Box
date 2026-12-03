/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "rdv2x/vpx3225d.h"

#undef NDEBUG
#include <assert.h>
#include <string.h>

static void select_register(rdv_vpx3225d *vpx, uint8_t reg) {
    rdv_vpx3225d_start(vpx, false);
    assert(rdv_vpx3225d_write(vpx, reg));
}

static void write_direct(rdv_vpx3225d *vpx, uint8_t reg, uint8_t value) {
    select_register(vpx, reg);
    assert(rdv_vpx3225d_write(vpx, value));
    rdv_vpx3225d_stop(vpx);
}

static uint8_t read_direct(rdv_vpx3225d *vpx, uint8_t reg) {
    select_register(vpx, reg);
    rdv_vpx3225d_start(vpx, true);
    const uint8_t value = rdv_vpx3225d_read(vpx);
    rdv_vpx3225d_stop(vpx);
    return value;
}

static void write_word(rdv_vpx3225d *vpx, uint8_t reg, uint16_t word) {
    select_register(vpx, reg);
    assert(rdv_vpx3225d_write(vpx, (uint8_t)(word >> 8u)));
    assert(rdv_vpx3225d_write(vpx, (uint8_t)word));
    rdv_vpx3225d_stop(vpx);
}

static void write_fp(rdv_vpx3225d *vpx, uint16_t reg, uint16_t value) {
    write_word(vpx, 0x37u, reg);
    write_word(vpx, 0x38u, value);
}

static uint16_t read_fp_data(rdv_vpx3225d *vpx) {
    select_register(vpx, 0x38u);
    rdv_vpx3225d_start(vpx, true);
    const uint8_t hi = rdv_vpx3225d_read(vpx);
    const uint8_t lo = rdv_vpx3225d_read(vpx);
    rdv_vpx3225d_stop(vpx);
    return (uint16_t)((uint16_t)hi << 8u) | lo;
}

static uint16_t read_fp(rdv_vpx3225d *vpx, uint16_t reg) {
    write_word(vpx, 0x36u, reg);
    return read_fp_data(vpx);
}

static void start_frame(rdv_vpx3225d *vpx, uint16_t latch) {
    write_fp(vpx, 0x140u, latch);
    rdv_vpx3225d_field(vpx, true, VIDEO_INPUT_PAL_B, false);
}

static void test_row(void) {
    rdv_vpx3225d vpx;
    rdv_vpx3225d_reset(&vpx);
    write_fp(&vpx, 0x123u, 30u);
    write_fp(&vpx, 0x124u, 2u);
    write_fp(&vpx, 0x125u, 32u);
    start_frame(&vpx, 0x20u);

    uint8_t src[128] = {[60] = 200, [61] = 60, [62] = 250, [63] = 80};
    uint8_t dst[4];
    rdv_vpx3225d_row(&vpx, 0, src, 32, dst);
    assert(memcmp(dst, src + 60, sizeof(dst)) == 0);

    write_fp(&vpx, 0x127u, 0x014u); // Signed offset +20.
    write_fp(&vpx, 0x128u, 0x130u); // Gain 1.5 around pedestal 16.
    rdv_vpx3225d_row(&vpx, 0, src, 32, dst);
    assert(memcmp(dst, src + 60, sizeof(dst)) == 0);
    start_frame(&vpx, 0x20u);
    rdv_vpx3225d_row(&vpx, 0, src, 32, dst);
    assert(memcmp(dst, (uint8_t[]){200, 102, 250, 132}, sizeof(dst)) == 0);

    write_fp(&vpx, 0x127u, 0xffe4u); // Signed offset -28, as sent by the 3500 TV driver.
    start_frame(&vpx, 0x20u);
    rdv_vpx3225d_row(&vpx, 0, src, 32, dst);
    assert(memcmp(dst, (uint8_t[]){200, 54, 250, 84}, sizeof(dst)) == 0);

    write_fp(&vpx, 0x126u, 0x100u);
    write_fp(&vpx, 0x128u, 0x700u); // Bypass both luma operations.
    start_frame(&vpx, 0x20u);
    write_fp(&vpx, 0x150u, 4u); // Luma first on the multiplexed port.
    rdv_vpx3225d_row(&vpx, 0, src, 32, dst);
    assert(memcmp(dst, (uint8_t[]){60, 250, 80, 200}, sizeof(dst)) == 0);

    write_fp(&vpx, 0x126u, 0u);
    start_frame(&vpx, 0x20u);
    src[60] = src[61] = 0u;
    src[62] = src[63] = 255u;
    write_fp(&vpx, 0x150u, 2u);
    rdv_vpx3225d_row(&vpx, 0, src, 32, dst);
    assert(memcmp(dst, (uint8_t[]){2, 2, 253, 253}, sizeof(dst)) == 0);
    write_fp(&vpx, 0x150u, 0x102u);
    rdv_vpx3225d_row(&vpx, 0, src, 32, dst);
    assert(memcmp(dst, (uint8_t[]){2, 0, 253, 255}, sizeof(dst)) == 0);
    write_fp(&vpx, 0x150u, 1u);
    rdv_vpx3225d_row(&vpx, 0, src, 32, dst);
    assert(memcmp(dst, (uint8_t[]){1, 1, 254, 254}, sizeof(dst)) == 0);
    write_fp(&vpx, 0x150u, 3u);
    write_fp(&vpx, 0x154u, 0x200u);
    write_direct(&vpx, 0xf2u, 0x0du);
    assert(!rdv_vpx3225d_output(&vpx)); // Reserved format.

    write_fp(&vpx, 0x150u, 0u);
    write_fp(&vpx, 0x123u, 0u);
    start_frame(&vpx, 0x20u);
    memcpy(src, (uint8_t[]){16, 10, 160, 30, 48, 50, 224, 70}, 8u);
    rdv_vpx3225d_row(&vpx, 0, src, 64, dst);
    assert(memcmp(dst, (uint8_t[]){32, 20, 192, 60}, sizeof(dst)) == 0);

    write_fp(&vpx, 0x128u, 0x390u); // Half gain and one-bit error accumulation.
    start_frame(&vpx, 0x20u);
    src[1] = src[3] = 17u;
    rdv_vpx3225d_row(&vpx, 0, src, 32, dst);
    assert(dst[1] == 16u && dst[3] == 17u);
}

static void test_timing(void) {
    rdv_vpx3225d vpx;
    rdv_vpx3225d_reset(&vpx);
    assert(read_fp(&vpx, 0x157u) == 3000u);
    write_fp(&vpx, 0x180u, 0xfffu);
    assert(read_fp(&vpx, 0x180u) == 0u);
    write_fp(&vpx, 0x20u, 0x801u); // The completion bit is read-only.
    assert(read_fp(&vpx, 0x20u) == 1u);
    start_frame(&vpx, 0x802u); // Latch scan mode.
    assert(read_fp(&vpx, 0x20u) == 0x801u);
    assert(rdv_vpx3225d_scanning(&vpx) && !rdv_vpx3225d_50hz(&vpx));
    assert(read_fp(&vpx, 0xcbu) == 312u); // Detected input is PAL while scan runs at 60 fields/s.
    assert(read_direct(&vpx, 0xb5u) == 156u);
    rdv_vpx3225d_field(&vpx, false, VIDEO_INPUT_PAL_B, true);
    assert(read_fp(&vpx, 0x15u) == 2u); // Scan sync continues after input loss.
    assert(read_direct(&vpx, 0xb5u) == 0u);

    write_fp(&vpx, 0x121u, 0x200u | 240u);
    write_fp(&vpx, 0x122u, 240u);
    write_fp(&vpx, 0x157u, 1500u);
    start_frame(&vpx, 0xc60u); // Latch open mode, both windows and the frame rate.
    assert(!rdv_vpx3225d_scanning(&vpx) && rdv_vpx3225d_50hz(&vpx));
    assert(rdv_vpx3225d_window_active(&vpx, 0, false));
    rdv_vpx3225d_field(&vpx, true, VIDEO_INPUT_PAL_B, true);
    assert(rdv_vpx3225d_window_active(&vpx, 0, true));
    rdv_vpx3225d_field(&vpx, true, VIDEO_INPUT_PAL_B, false);
    assert(!rdv_vpx3225d_window_active(&vpx, 0, false));
    assert(rdv_vpx3225d_window_active(&vpx, 1, false));

    write_fp(&vpx, 0x21u, 3u); // Reserved input selection.
    assert(!(read_fp(&vpx, 0x21u) & 0x800u));
    rdv_vpx3225d_field(&vpx, true, VIDEO_INPUT_PAL_B, true);
    assert(read_fp(&vpx, 0x21u) & 0x800u);
    assert(read_fp(&vpx, 0x13u) & 4u);
}

int main(void) {
    rdv_vpx3225d vpx;
    rdv_vpx3225d_reset(&vpx);
    assert(read_direct(&vpx, 0) == 0xecu);
    assert(read_direct(&vpx, 1) == 0x30u);
    assert(read_direct(&vpx, 2) == 0x72u);
    assert(read_direct(&vpx, 0x35u) == 0);

    write_word(&vpx, 0x37u, 0x120u);
    write_word(&vpx, 0x38u, 0xa017u);
    write_word(&vpx, 0x38u, 0x120u);
    assert(read_fp(&vpx, 0x120u) == 0x017u);
    assert(read_fp_data(&vpx) == 0x120u);
    select_register(&vpx, 0x38u);
    assert(rdv_vpx3225d_write(&vpx, 0xacu)); /* A high byte alone commits nothing. */
    rdv_vpx3225d_stop(&vpx);
    assert(read_fp(&vpx, 0x122u) == 0);

    write_fp(&vpx, 0x138u, 0x803u);
    write_fp(&vpx, 0x134u, 320u);
    write_fp(&vpx, 0x135u, 335u);
    write_fp(&vpx, 0x136u, 7u);
    write_fp(&vpx, 0x137u, 22u);
    write_fp(&vpx, 0x122u, 144u);
    write_fp(&vpx, 0x123u, 8u);
    write_fp(&vpx, 0x124u, 200u);
    write_fp(&vpx, 0x125u, 160u);
    write_fp(&vpx, 0x140u, 0x020u);
    rdv_vpx3225d_field(&vpx, false, VIDEO_INPUT_NTSC_M, true);
    assert(read_fp(&vpx, 0x138u) == 0x803u);
    bool blanked = false;
    assert(rdv_vpx3225d_vbi_lines(&vpx, true, 23u, &blanked) == 0u);
    assert(read_fp(&vpx, 0x13u) & 4u);
    rdv_vpx3225d_field(&vpx, true, VIDEO_INPUT_PAL_B, false);
    assert(read_fp(&vpx, 0x138u) == 3u);
    assert(rdv_vpx3225d_vbi_lines(&vpx, false, 23u, &blanked) == 16u && !blanked);
    assert(rdv_vpx3225d_vbi_lines(&vpx, true, 23u, &blanked) == 16u && !blanked);
    write_fp(&vpx, 0x138u, 0x807u);
    rdv_vpx3225d_field(&vpx, true, VIDEO_INPUT_PAL_B, false);
    assert(rdv_vpx3225d_vbi_lines(&vpx, true, 23u, &blanked) == 16u && blanked);
    assert(read_fp(&vpx, 0x140u) == 0);
    assert((read_fp(&vpx, 0x13u) & 7u) == 3u);
    assert(read_fp(&vpx, 0xcbu) == 312u);
    assert(read_fp(&vpx, 0x15u) == 2u);
    assert(vpx.window[0].first_line == 23u);
    assert(vpx.window[0].lines_in == 288u && vpx.window[0].lines_out == 144u);
    assert(vpx.window[0].width == 152u && vpx.window[0].left == 8u);

    write_fp(&vpx, 0x154u, 0x200u);
    write_direct(&vpx, 0xf2u, 0x0du);
    assert(rdv_vpx3225d_output(&vpx));
    write_direct(&vpx, 0xaau, 1u);
    assert(!rdv_vpx3225d_output(&vpx));
    write_direct(&vpx, 0xaau, 0u);
    assert(rdv_vpx3225d_output(&vpx));

    write_direct(&vpx, 0xaau, 4u);
    assert(!rdv_vpx3225d_output(&vpx));
    assert(read_direct(&vpx, 2) == 0x72u);
    test_row();
    test_timing();
    return 0;
}
