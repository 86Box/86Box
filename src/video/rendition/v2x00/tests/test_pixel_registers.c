/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-080: regress documented V2200 Pixel Engine SPR state updates.
 */
#include "rdv2x/pixel_registers.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

typedef struct sync_probe {
    unsigned calls;
    bool conditional;
} sync_probe;

static rdv_result sync_wait(void *user, bool conditional) {
    sync_probe *probe = (sync_probe *)user;
    ++probe->calls;
    probe->conditional = conditional;
    return probe->calls == 1u ? RDV_STALL_DEPENDENCY : RDV_OK;
}

static void test_src_mode_and_packed_stride_fields(void) {
    rdv_pixel_registers p;
    uint32_t value;
    rdv_pixel_registers_init(&p, NULL);

    assert(p.reset_assumptions == 0u);
    assert(rdv_pixel_registers_read(&p, RDV_PIXEL_SCISSOR_X, &value) == RDV_ERR_UNIMPLEMENTED);
    assert(rdv_pixel_registers_write(&p, RDV_PIXEL_SRC_MODE, 0xa5a5a5a5u) == RDV_OK);
    assert(rdv_pixel_registers_write(&p, 48u, 5u) == RDV_OK);
    assert(rdv_pixel_registers_write(&p, 49u, 0x30u) == RDV_OK);
    assert(rdv_pixel_registers_read(&p, RDV_PIXEL_SRC_MODE, &value) == RDV_OK);
    assert(value == ((0xa5a5a5a5u & ~0x7fu) | 0x35u));
    assert(rdv_pixel_registers_read(&p, 48u, &value) == RDV_OK && value == 5u);
    assert(rdv_pixel_registers_read(&p, 49u, &value) == RDV_OK && value == 0x30u);

    assert(rdv_pixel_registers_write(&p, RDV_PIXEL_STRIDE, UINT32_MAX) == RDV_OK);
    assert(rdv_pixel_registers_write(&p, 58u, 0x65u) == RDV_OK);
    assert(rdv_pixel_registers_write(&p, 59u, 0x3200u) == RDV_OK);
    assert(rdv_pixel_registers_write(&p, 60u, 0x170000u) == RDV_OK);
    assert((p.words[RDV_PIXEL_STRIDE] & 0x00777777u) == 0x00173265u);
    assert(rdv_pixel_registers_read(&p, 58u, &value) == RDV_OK && value == 0x65u);
    assert(rdv_pixel_registers_read(&p, 59u, &value) == RDV_OK && value == 0x3200u);
    assert(rdv_pixel_registers_read(&p, 60u, &value) == RDV_OK && value == 0x170000u);
}

static void test_pattern_color_and_pick_side_effects(void) {
    rdv_pixel_registers p;
    uint32_t value;
    uint8_t local[64] = {0};
    rdv_memory memory = {0};

    memory.local = local;
    memory.local_bytes = sizeof(local);
    local[0x21] = 0x12u;
    local[0x22] = 0x34u;
    local[0x23] = 0x56u;
    local[0x24] = 0x78u;
    rdv_pixel_registers_init(&p, &memory);

    assert(rdv_pixel_registers_write(&p, RDV_PIXEL_PAT_OFFSET, 7u) == RDV_OK);
    assert(rdv_pixel_registers_write(&p, RDV_PIXEL_PATTERN, 0xdeadbeefu) == RDV_OK);
    assert(p.words[RDV_PIXEL_PAT_OFFSET] == 0u);
    assert(rdv_pixel_registers_write(&p, RDV_PIXEL_PAT_OFFSET, 31u) == RDV_OK);
    assert(rdv_pixel_registers_write(&p, RDV_PIXEL_IPAT, 0x21u) == RDV_OK);
    assert(p.words[RDV_PIXEL_PATTERN] == 0x12345678u);
    assert(p.words[RDV_PIXEL_PAT_OFFSET] == 0u);
    assert(rdv_pixel_registers_read(&p, RDV_PIXEL_IPAT, &value) == RDV_OK && value == 0x12345678u);
    assert(rdv_pixel_registers_write(&p, RDV_PIXEL_IPAT, 0x3fu) == RDV_ERR_MEMORY);

    assert(rdv_pixel_registers_write(&p, RDV_PIXEL_FG_COLOR, 0xaa112233u) == RDV_OK);
    assert(rdv_pixel_registers_write(&p, RDV_PIXEL_FG_COLOR_RGB, 0x55445566u) == RDV_OK);
    assert(p.words[RDV_PIXEL_FG_COLOR] == 0xaa445566u);
    assert(rdv_pixel_registers_write(&p, RDV_PIXEL_DST_COLOR, 0x12345678u) == RDV_OK);
    assert(p.dst_color_valid);
    rdv_pixel_registers_note_destination_read(&p);
    assert(!p.dst_color_valid && p.known_bits[RDV_PIXEL_DST_COLOR] == 0u);

    assert(rdv_pixel_registers_write(&p, RDV_PIXEL_PICK, (1u << 16u) | (1u << 17u)) == RDV_OK);
    assert(p.pick_valid && p.pick_hit);
    rdv_pixel_registers_set_pick(&p, false, true);
    assert(!p.pick_valid && p.pick_hit);
}

static void test_validation_and_sync(void) {
    rdv_pixel_registers p;
    sync_probe probe = {0};
    uint32_t value;
    rdv_pixel_registers_init(&p, NULL);

    assert(rdv_pixel_registers_read(&p, RDV_PIXEL_SRC_BASE, &value) == RDV_ERR_UNIMPLEMENTED);
    assert(rdv_pixel_registers_write(&p, 9u, 0u) == RDV_ERR_UNIMPLEMENTED);
    assert(rdv_pixel_registers_write(&p, RDV_PIXEL_DST_BASE, 2u) == RDV_ERR_ALIGNMENT);
    assert(rdv_pixel_registers_write(&p, RDV_PIXEL_Z_BASE, 1u) == RDV_ERR_ALIGNMENT);
    assert(rdv_pixel_registers_write(&p, RDV_PIXEL_PAT_OFFSET, 32u) == RDV_ERR_CONFIG);

    rdv_pixel_registers_bind_sync(&p, &probe, sync_wait);
    assert(rdv_pixel_registers_write(&p, RDV_PIXEL_SYNC, 1u << 16u) == RDV_STALL_DEPENDENCY);
    assert(rdv_pixel_registers_write(&p, RDV_PIXEL_SYNC, 1u << 16u) == RDV_OK);
    assert(probe.calls == 2u && probe.conditional);
    assert(p.write_count[RDV_PIXEL_SYNC] == 1u);
}

static void test_out_of_range_spr_write(void) {
    struct {
        rdv_pixel_registers pixel;
        uint64_t guard[128];
    } state = {0};
    rdv_pixel_registers_init(&state.pixel, NULL);
    assert(rdv_pixel_registers_write(&state.pixel, 128u, 0u) == RDV_ERR_UNIMPLEMENTED);
    rdv_pixel_registers_apply_hardware_defaults(&state.pixel);

    const uint64_t generation = state.pixel.generation;
    for (unsigned index = RDV_PIXEL_REGISTER_COUNT; index <= UINT8_MAX; ++index)
        assert(rdv_pixel_registers_write(&state.pixel, (uint8_t)index, UINT32_MAX) == RDV_OK);
    for (unsigned i = 0; i < sizeof(state.guard) / sizeof(state.guard[0]); ++i)
        assert(state.guard[i] == 0u);
    assert(state.pixel.generation == generation);
}

int main(void) {
    test_src_mode_and_packed_stride_fields();
    test_pattern_color_and_pick_side_effects();
    test_validation_and_sync();
    test_out_of_range_spr_write();
    puts("V2200 pixel register state tests passed");
    return 0;
}
