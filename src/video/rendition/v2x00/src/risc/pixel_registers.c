/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-080: V2200 Technical Spec Rev B, §4, pp.29-36.
 * This implements documented SPR state updates, not pixel rasterization.
 */
#include "rdv2x/pixel_registers.h"
#include <string.h>

typedef struct rdv_pixel_field {
    uint8_t target;
    uint32_t mask;
} rdv_pixel_field;

/* Spec tables 4.1-4.4 and 4.7. The operand already places each field at
 * its canonical bit position. Index by SPR so plain writes skip alias scans. */
static const rdv_pixel_field pixel_fields[RDV_PIXEL_REGISTER_COUNT] = {
    [48] = {1u, 0x0000000fu},
    [49] = {1u, 0x00000070u},
    [50] = {1u, 0x00000080u},
    [51] = {1u, 0x00000200u},
    [52] = {1u, 0x00000400u},
    [53] = {1u, 0x00000800u},
    [54] = {1u, 0x00001000u},
    [55] = {1u, 0x00002000u},
    [56] = {2u, 0x000007ffu},
    [57] = {2u, 0x07ff0000u},
    [61] = {1u, 0x00004000u},
    [62] = {1u, 0x00008000u},
    [63] = {1u, 0x00010000u},
    [64] = {5u, 0x0000000fu},
    [65] = {5u, 0x000000f0u},
    [66] = {5u, 0x00000f00u},
    [67] = {5u, 0x00007000u},
    [68] = {5u, 0x00010000u},
    [69] = {5u, 0x00040000u},
    [70] = {5u, 0x00080000u},
    [71] = {5u, 0x00100000u},
    [72] = {5u, 0x00200000u},
    [73] = {5u, 0x00400000u},
    [74] = {5u, 0x00800000u},
    [75] = {5u, 0x01000000u},
    [76] = {5u, 0x02000000u},
    [80] = {12u, 0x0000001fu},
    [81] = {12u, 0x00010000u},
    [82] = {12u, 0x00020000u},
    [83] = {1u, 0x00020000u},
};

static const rdv_pixel_field *find_field(uint8_t index) {
    return index < RDV_PIXEL_REGISTER_COUNT && pixel_fields[index].mask ? &pixel_fields[index]
                                                                       : NULL;
}

/* In table 4.3a the Stride SPR number spans the two rows for each pair (Src,
 * Dst, Z). §4's SPR note says field writes retain the original bit positions. */
static bool stride_alias_shift(uint8_t index, unsigned *shift) {
    if (!shift)
        return false;
    if (index == 58u) {
        *shift = 0u;
        return true;
    }
    if (index == 59u) {
        *shift = 8u;
        return true;
    }
    if (index == 60u) {
        *shift = 16u;
        return true;
    }
    return false;
}

static bool is_direct_register(uint8_t index) {
    return index <= 8u || index == 10u || (index >= 12u && index <= 17u) ||
           (index >= 19u && index <= 24u) || (index >= 26u && index <= 30u) ||
           (index >= 32u && index <= 39u);
}

static void mark_written(rdv_pixel_registers *state, uint8_t index, uint32_t mask) {
    state->known_bits[index] |= mask;
}

static rdv_result read_unaligned_be32(rdv_memory *memory, uint32_t address, uint32_t *value) {
    uint32_t b0, b1, b2, b3;
    rdv_result rc;
    if (!memory || !value || address > UINT32_MAX - 3u)
        return RDV_ERR_UNIMPLEMENTED;
    rc = rdv_memory_read(memory, address, 1u, &b0);
    if (rc != RDV_OK)
        return rc;
    rc = rdv_memory_read(memory, address + 1u, 1u, &b1);
    if (rc != RDV_OK)
        return rc;
    rc = rdv_memory_read(memory, address + 2u, 1u, &b2);
    if (rc != RDV_OK)
        return rc;
    rc = rdv_memory_read(memory, address + 3u, 1u, &b3);
    if (rc != RDV_OK)
        return rc;
    *value = ((b0 & 0xffu) << 24u) | ((b1 & 0xffu) << 16u) | ((b2 & 0xffu) << 8u) | (b3 & 0xffu);
    return RDV_OK;
}

void rdv_pixel_registers_init(rdv_pixel_registers *state, rdv_memory *memory) {
    if (!state)
        return;
    memset(state, 0, sizeof(*state));
    state->memory = memory;
    /* RDV-EVID-132: these defaults are explicit in Rev B, unlike the
     * remaining pixel-register reset image. */
    state->known_bits[RDV_PIXEL_SRC_MODE] = 1u << 17u; /* SpecularEn cleared. */
    state->words[RDV_PIXEL_YUV_CONTRAST] = 41u;
    state->known_bits[RDV_PIXEL_YUV_CONTRAST] = 255u;
    state->generation = 1u;
}

void rdv_pixel_registers_apply_hardware_defaults(rdv_pixel_registers *state) {
    unsigned i;
    if (!state)
        return;
    state->permissive_hardware = true;
    for (i = 0u; i <= RDV_PIXEL_TEX4_PALETTE_LAST; ++i) {
        if (is_direct_register((uint8_t)i))
            state->known_bits[i] = UINT32_MAX;
    }
    state->words[RDV_PIXEL_SRC_MASK] = 0x07ff07ffu;
    state->words[RDV_PIXEL_DST_MODE] = 0x0cu;
    state->words[RDV_PIXEL_DST_FMT] = 4u;
    state->words[RDV_PIXEL_PMASK] = UINT32_MAX;
    state->words[RDV_PIXEL_SCISSOR_X] = 0x0800u;
    state->words[RDV_PIXEL_SCISSOR_Y] = 0x0800u;
    state->words[RDV_PIXEL_FG_COLOR] = 0xff000000u;
    state->words[RDV_PIXEL_YUV_CONTRAST] = 41u;
    state->dst_color_valid = true;
    state->generation++;
}

void rdv_pixel_registers_bind_sync(rdv_pixel_registers *state, void *user,
                                   rdv_result (*wait)(void *, bool)) {
    if (!state)
        return;
    state->sync_user = user;
    state->sync_wait = wait;
}

static rdv_result write_direct(rdv_pixel_registers *state, uint8_t index, uint32_t value) {
    switch (index) {
    case RDV_PIXEL_SRC_BASE:
        /* A YUYV source is word-aligned. If SrcMode has not been established,
         * leave this source-format constraint for the consumer to diagnose. */
        if ((state->known_bits[RDV_PIXEL_SRC_MODE] & 0x0fu) == 0x0fu &&
            (state->words[RDV_PIXEL_SRC_MODE] & 0x0fu) == 0x0du && (value & 3u) != 0u) {
            if (!state->permissive_hardware)
                return RDV_ERR_ALIGNMENT;
            value &= ~3u;
        }
        break;
    case RDV_PIXEL_DST_BASE:
        if ((value & 3u) != 0u) {
            if (!state->permissive_hardware)
                return RDV_ERR_ALIGNMENT;
            value &= ~3u;
        }
        break;
    case RDV_PIXEL_Z_BASE:
        if ((value & 1u) != 0u) {
            if (!state->permissive_hardware)
                return RDV_ERR_ALIGNMENT;
            value &= ~1u;
        }
        break;
    case RDV_PIXEL_PAT_OFFSET:
        if (value > 31u) {
            if (!state->permissive_hardware)
                return RDV_ERR_CONFIG;
            value &= 31u;
        }
        break;
    default:
        break;
    }

    if (index == RDV_PIXEL_IPAT) {
        uint32_t pattern;
        rdv_result rc = read_unaligned_be32(state->memory, value, &pattern);
        if (rc != RDV_OK)
            return rc;
        state->words[RDV_PIXEL_PATTERN] = pattern;
        state->known_bits[RDV_PIXEL_PATTERN] = UINT32_MAX;
        state->words[RDV_PIXEL_PAT_OFFSET] = 0u;
        state->known_bits[RDV_PIXEL_PAT_OFFSET] = UINT32_MAX;
        return RDV_OK;
    }

    if (index == RDV_PIXEL_FG_COLOR_RGB) {
        state->words[RDV_PIXEL_FG_COLOR] =
            (state->words[RDV_PIXEL_FG_COLOR] & 0xff000000u) | (value & 0x00ffffffu);
        mark_written(state, RDV_PIXEL_FG_COLOR, 0x00ffffffu);
        return RDV_OK;
    }

    if (!is_direct_register(index))
        return state->permissive_hardware ? RDV_OK : RDV_ERR_UNIMPLEMENTED;
    state->words[index] = value;
    state->known_bits[index] = UINT32_MAX;
    /* RDV-EVID-093: guest programming supersedes the board's reset hypothesis. */
    if (index == RDV_PIXEL_SCISSOR_X)
        state->reset_assumptions &= (uint8_t)~RDV_PIXEL_ASSUMED_SCISSOR_X;
    if (index == RDV_PIXEL_SCISSOR_Y)
        state->reset_assumptions &= (uint8_t)~RDV_PIXEL_ASSUMED_SCISSOR_Y;
    if (index == RDV_PIXEL_PATTERN) {
        state->words[RDV_PIXEL_PAT_OFFSET] = 0u;
        state->known_bits[RDV_PIXEL_PAT_OFFSET] = UINT32_MAX;
    } else if (index == RDV_PIXEL_DST_COLOR) {
        state->dst_color_valid = true;
    } else if (index == RDV_PIXEL_PICK) {
        state->pick_valid = (value & (1u << 16u)) != 0u;
        state->pick_hit = (value & (1u << 17u)) != 0u;
    }
    return RDV_OK;
}

rdv_result rdv_pixel_registers_write(void *user, uint8_t index, uint32_t value) {
    rdv_pixel_registers *state = (rdv_pixel_registers *)user;
    const rdv_pixel_field *field;
    rdv_result rc;
    if (!state)
        return RDV_ERR_CONFIG;
    /* SPR encodes an 8-bit index, but only the lower half has state slots. */
    if (index >= RDV_PIXEL_REGISTER_COUNT)
        return state->permissive_hardware ? RDV_OK : RDV_ERR_UNIMPLEMENTED;

    if (index == RDV_PIXEL_SYNC) {
        bool conditional = (value & (1u << 16u)) != 0u;
        if (!state->sync_wait)
            return RDV_ERR_UNIMPLEMENTED;
        rc = state->sync_wait(state->sync_user, conditional);
        if (rc == RDV_OK)
            state->write_count[index]++;
        return rc;
    }

    field = find_field(index);
    {
        unsigned shift;
        if (stride_alias_shift(index, &shift)) {
            uint32_t mask = (UINT32_C(7) << shift) | (UINT32_C(7) << (shift + 4u));
            state->words[RDV_PIXEL_STRIDE] =
                (state->words[RDV_PIXEL_STRIDE] & ~mask) | (value & mask);
            mark_written(state, RDV_PIXEL_STRIDE, mask);
            state->write_count[index]++;
            state->generation++;
            return RDV_OK;
        }
    }
    if (field) {
        uint32_t mask = field->mask;
        state->words[field->target] = (state->words[field->target] & ~mask) | (value & mask);
        mark_written(state, field->target, mask);
        state->write_count[index]++;
        state->generation++;
        return RDV_OK;
    }

    rc = write_direct(state, index, value);
    if (rc == RDV_OK) {
        state->write_count[index]++;
        state->generation++;
    }
    return rc;
}

rdv_result rdv_pixel_registers_read(const rdv_pixel_registers *state, uint8_t index,
                                    uint32_t *value) {
    const rdv_pixel_field *field;
    uint8_t canonical = index;
    uint32_t mask;
    if (!state || !value)
        return RDV_ERR_CONFIG;
    if (index == RDV_PIXEL_SYNC)
        return RDV_ERR_UNIMPLEMENTED;
    if (index == RDV_PIXEL_IPAT)
        canonical = RDV_PIXEL_PATTERN;
    else if (index == RDV_PIXEL_FG_COLOR_RGB)
        canonical = RDV_PIXEL_FG_COLOR;

    field = find_field(index);
    {
        unsigned shift;
        if (stride_alias_shift(index, &shift)) {
            uint32_t stride_mask = (UINT32_C(7) << shift) | (UINT32_C(7) << (shift + 4u));
            if ((state->known_bits[RDV_PIXEL_STRIDE] & stride_mask) != stride_mask)
                return RDV_ERR_UNIMPLEMENTED;
            *value = state->words[RDV_PIXEL_STRIDE] & stride_mask;
            return RDV_OK;
        }
    }
    if (field) {
        mask = field->mask;
        if ((state->known_bits[field->target] & mask) != mask)
            return RDV_ERR_UNIMPLEMENTED;
        *value = state->words[field->target] & mask;
        return RDV_OK;
    }
    if (!is_direct_register(canonical)) {
        if (state->permissive_hardware) {
            *value = 0u;
            return RDV_OK;
        }
        return RDV_ERR_UNIMPLEMENTED;
    }
    if (state->known_bits[canonical] == 0u && !state->permissive_hardware)
        return RDV_ERR_UNIMPLEMENTED;
    *value = state->words[canonical];
    return RDV_OK;
}

void rdv_pixel_registers_note_destination_read(rdv_pixel_registers *state) {
    if (!state)
        return;
    state->dst_color_valid = false;
    if (!state->permissive_hardware)
        state->known_bits[RDV_PIXEL_DST_COLOR] = 0u;
}

void rdv_pixel_registers_set_pick(rdv_pixel_registers *state, bool valid, bool hit) {
    if (!state)
        return;
    state->pick_valid = valid;
    state->pick_hit = hit;
    const uint32_t next = (state->words[RDV_PIXEL_PICK] & ~0x00030000u) |
                          ((uint32_t)valid << 16u) | ((uint32_t)hit << 17u);
    if (next != state->words[RDV_PIXEL_PICK]) {
        state->words[RDV_PIXEL_PICK] = next;
        state->generation++;
    }
    state->known_bits[RDV_PIXEL_PICK] |= 0x00030000u;
}

void rdv_pixel_registers_set_pick_hit(rdv_pixel_registers *state, bool hit) {
    if (!state)
        return;
    state->pick_hit = hit;
    const uint32_t next = hit ? (state->words[RDV_PIXEL_PICK] | (1u << 17u))
                              : (state->words[RDV_PIXEL_PICK] & ~(1u << 17u));
    if (next != state->words[RDV_PIXEL_PICK]) {
        state->words[RDV_PIXEL_PICK] = next;
        state->generation++;
    }
    state->known_bits[RDV_PIXEL_PICK] |= 1u << 17u;
}
