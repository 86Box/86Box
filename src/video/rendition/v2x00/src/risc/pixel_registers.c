/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-080: V2200 Technical Spec Rev B, §4, pp.29-36.
 * This implements documented SPR state updates, not pixel rasterization.
 */
#include "rdv2x/pixel_registers.h"
#include <string.h>

typedef struct rdv_pixel_field {
    uint8_t index;
    uint8_t target;
    uint8_t shift;
    uint8_t width;
} rdv_pixel_field;

/* Spec tables 4.1-4.4 and 4.7. Alias SPR indices update fields of the
 * corresponding canonical register, preserving every other bit. */
static const rdv_pixel_field pixel_fields[] = {
    {48u, 1u, 0u, 4u},   {49u, 1u, 4u, 3u},   {50u, 1u, 7u, 1u},  {51u, 1u, 9u, 1u},
    {52u, 1u, 10u, 1u},  {53u, 1u, 11u, 1u},  {54u, 1u, 12u, 1u}, {55u, 1u, 13u, 1u},
    {61u, 1u, 14u, 1u},  {62u, 1u, 15u, 1u},  {63u, 1u, 16u, 1u}, {83u, 1u, 17u, 1u},
    {56u, 2u, 0u, 11u},  {57u, 2u, 16u, 11u}, {64u, 5u, 0u, 4u},  {65u, 5u, 4u, 4u},
    {66u, 5u, 8u, 4u},   {67u, 5u, 12u, 3u},  {68u, 5u, 16u, 1u}, {69u, 5u, 18u, 1u},
    {70u, 5u, 19u, 1u},  {71u, 5u, 20u, 1u},  {72u, 5u, 21u, 1u}, {73u, 5u, 22u, 1u},
    {74u, 5u, 23u, 1u},  {75u, 5u, 24u, 1u},  {76u, 5u, 25u, 1u}, {80u, 12u, 0u, 5u},
    {81u, 12u, 16u, 1u}, {82u, 12u, 17u, 1u}};

static uint32_t width_mask(unsigned width) {
    return width == 32u ? UINT32_MAX : (UINT32_C(1) << width) - 1u;
}

static const rdv_pixel_field *find_field(uint8_t index) {
    size_t i;
    for (i = 0u; i < sizeof(pixel_fields) / sizeof(pixel_fields[0]); ++i)
        if (pixel_fields[i].index == index)
            return &pixel_fields[i];
    return NULL;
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
            return RDV_OK;
        }
    }
    if (field) {
        uint32_t mask = width_mask(field->width) << field->shift;
        state->words[field->target] = (state->words[field->target] & ~mask) | (value & mask);
        mark_written(state, field->target, mask);
        state->write_count[index]++;
        return RDV_OK;
    }

    rc = write_direct(state, index, value);
    if (rc == RDV_OK)
        state->write_count[index]++;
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
        mask = width_mask(field->width) << field->shift;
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
    state->words[RDV_PIXEL_PICK] = (state->words[RDV_PIXEL_PICK] & ~0x00030000u) |
                                   ((uint32_t)valid << 16u) | ((uint32_t)hit << 17u);
    state->known_bits[RDV_PIXEL_PICK] |= 0x00030000u;
}

void rdv_pixel_registers_set_pick_hit(rdv_pixel_registers *state, bool hit) {
    if (!state)
        return;
    state->pick_hit = hit;
    if (hit)
        state->words[RDV_PIXEL_PICK] |= 1u << 17u;
    else
        state->words[RDV_PIXEL_PICK] &= ~(1u << 17u);
    state->known_bits[RDV_PIXEL_PICK] |= 1u << 17u;
}
