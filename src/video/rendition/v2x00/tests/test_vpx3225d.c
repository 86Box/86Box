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
    rdv_vpx3225d_field(&vpx, false, false, true);
    assert(read_fp(&vpx, 0x138u) == 0x803u);
    bool blanked = false;
    assert(rdv_vpx3225d_vbi_lines(&vpx, true, 23u, &blanked) == 0u);
    assert(read_fp(&vpx, 0x13u) & 4u);
    rdv_vpx3225d_field(&vpx, true, true, false);
    assert(read_fp(&vpx, 0x138u) == 3u);
    assert(rdv_vpx3225d_vbi_lines(&vpx, false, 23u, &blanked) == 16u && !blanked);
    assert(rdv_vpx3225d_vbi_lines(&vpx, true, 23u, &blanked) == 16u && !blanked);
    write_fp(&vpx, 0x138u, 0x807u);
    rdv_vpx3225d_field(&vpx, true, true, false);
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

    const uint8_t src[] = {100, 20, 150, 40, 200, 60, 250, 80};
    uint8_t dst[4];
    const rdv_vpx_window window = {.left = 2, .width = 2, .scaled_width = 4};
    rdv_vpx3225d_row(&vpx, &window, src, 4, dst);
    assert(memcmp(dst, src + 4, sizeof(dst)) == 0);
    write_fp(&vpx, 0x150u, 4u);
    rdv_vpx3225d_row(&vpx, &window, src, 4, dst);
    const uint8_t shuffled[] = {60, 200, 80, 250};
    assert(memcmp(dst, shuffled, sizeof(dst)) == 0);
    write_direct(&vpx, 0xaau, 4u);
    assert(!rdv_vpx3225d_output(&vpx));
    assert(read_direct(&vpx, 2) == 0x72u);
    return 0;
}
