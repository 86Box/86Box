/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-024/025/026: raw file encoding, independent of generated tables.
 * US6240338B1 is not evidence of the physical ROM's precise contents.
 */
#include "rdv2x/seed_rom.h"
#include <limits.h>

static const uint16_t v2200_seed_halfwords[] = {
#include "seed_rom_v2200.inc"
};
_Static_assert(sizeof(v2200_seed_halfwords) / sizeof(*v2200_seed_halfwords) ==
                   RDV_SEED_ROM_WORDS / 2u, "Incomplete V2200 seed table");

rdv_result rdv_risc_bind_v2200_seed_rom(rdv_risc *r, uint32_t *storage, size_t capacity) {
    if (!r || !storage || capacity < RDV_SEED_ROM_WORDS)
        return RDV_ERR_CONFIG;
    for (size_t i = 0; i < RDV_SEED_ROM_WORDS / 2u; ++i) {
        storage[i] = 0u;
        storage[RDV_SEED_ROM_WORDS / 2u + i] = (uint32_t)v2200_seed_halfwords[i] << 16u;
    }
    return rdv_risc_bind_seed_rom_labeled(r, storage, RDV_SEED_ROM_WORDS, RDV_SEED_HARDWARE_DUMP);
}

rdv_result rdv_seed_rom_decode_be(const uint8_t *bytes, size_t size, uint32_t *words,
                                  size_t count) {
    size_t i;
    if (!bytes || !words || size != RDV_SEED_ROM_IMAGE_BYTES || count < RDV_SEED_ROM_WORDS)
        return RDV_ERR_CONFIG;
    for (i = 0; i < RDV_SEED_ROM_WORDS; i++) {
        const uint8_t *b = bytes + i * 4u;
        words[i] = ((uint32_t)b[0] << 24u) | ((uint32_t)b[1] << 16u) | ((uint32_t)b[2] << 8u) |
                   (uint32_t)b[3];
    }
    return RDV_OK;
}

rdv_result rdv_seed_rom_generate_research_candidate(uint32_t *words, size_t count,
                                                    unsigned precision_bits) {
    size_t i;
    unsigned discard;
    uint32_t keep_mask;
    if (!words || count < RDV_SEED_ROM_WORDS || precision_bits == 0u || precision_bits > 32u)
        return RDV_ERR_CONFIG;
    /* V2200 multiplies are signed (§2.3 Table 2.3a fn *). Positive signed Q31
     * reciprocals (2^62 / x_norm) lie in [0x40000000, 0x7fffffff] with bit 31
     * clear and bit 30 set, so precision_bits significant bits occupy bits
     * 30..(31 - precision_bits). */
    discard = precision_bits >= 31u ? 0u : (31u - precision_bits);
    keep_mask = discard == 0u ? UINT32_MAX : (UINT32_MAX << discard);
    for (i = 0; i < RDV_SEED_ROM_WORDS; i++) {
        uint64_t highest_input, numerator, estimate;
        if (i < 4096u) {
            words[i] = 0u;
            continue;
        }
        highest_input = ((uint64_t)(i + 1u) << 19u) - 1u;
        /* Positive signed Q31 reciprocal of the normalized high end of this
         * index bucket. Experimental candidate, not a silicon ROM dump. */
        numerator = UINT64_C(1) << 62u;
        estimate = numerator / highest_input;
        if (estimate > (uint64_t)INT32_MAX)
            estimate = (uint64_t)INT32_MAX;
        words[i] = ((uint32_t)estimate) & keep_mask;
    }
    return RDV_OK;
}

rdv_result rdv_risc_bind_seed_rom_candidate(rdv_risc *r, uint32_t *storage, size_t word_capacity,
                                            unsigned precision_bits) {
    rdv_result rc;
    if (!r || !storage || word_capacity < RDV_SEED_ROM_WORDS)
        return RDV_ERR_CONFIG;
    if (r->seed_rom && r->seed_rom_count && r->seed_origin != RDV_SEED_PATENT_CANDIDATE)
        return RDV_ERR_CONFIG;
    rc = rdv_seed_rom_generate_research_candidate(storage, word_capacity, precision_bits);
    if (rc != RDV_OK)
        return rc;
    return rdv_risc_bind_seed_rom_labeled(r, storage, RDV_SEED_ROM_WORDS,
                                          RDV_SEED_PATENT_CANDIDATE);
}

static inline uint32_t bit_width(uint32_t value) {
    if (!value)
        return 0u;
#if defined(__GNUC__) || defined(__clang__)
    return 32u - (uint32_t)__builtin_clz(value);
#else
    uint32_t width = 0u;
    while (value) {
        ++width;
        value >>= 1u;
    }
    return width;
#endif
}

rdv_result rdv_seed_rom_normalize(uint32_t input, uint32_t *index, uint32_t *scale) {
    uint32_t width, normalized;
    if (!index || !scale)
        return RDV_ERR_CONFIG;
    width = bit_width(input);
    /* RDV-EVID-223: zero selects the first normalized entry with Scale=0. */
    normalized = width ? ((input << (32u - width)) >> 19u) : RDV_SEED_ROM_WORDS / 2u;
    if (normalized >= RDV_SEED_ROM_WORDS)
        return RDV_ERR_CONFIG;
    *index = normalized;
    *scale = width;
    return RDV_OK;
}
rdv_result rdv_seed_rom_lookup(const rdv_risc *r, uint32_t input, uint32_t *word, uint32_t *index,
                               uint32_t *scale) {
    rdv_result rc;
    if (!r || !word || !index || !scale)
        return RDV_ERR_CONFIG;
    if (!r->seed_rom || r->seed_rom_count != RDV_SEED_ROM_WORDS)
        return RDV_ERR_UNIMPLEMENTED;
    rc = rdv_seed_rom_normalize(input, index, scale);
    if (rc != RDV_OK)
        return rc;
    *word = r->seed_rom[*index];
    if (!input)
        *index = r->profile.risc.zero_seed_index;
    return RDV_OK;
}
rdv_result rdv_seed_rom_encode_be(const uint32_t *words, size_t count, uint8_t *bytes,
                                  size_t capacity) {
    size_t i;
    if (!bytes || !words || count != RDV_SEED_ROM_WORDS || capacity < RDV_SEED_ROM_IMAGE_BYTES)
        return RDV_ERR_CONFIG;
    for (i = 0; i < RDV_SEED_ROM_WORDS; i++) {
        bytes[4u * i] = (uint8_t)(words[i] >> 24u);
        bytes[4u * i + 1u] = (uint8_t)(words[i] >> 16u);
        bytes[4u * i + 2u] = (uint8_t)(words[i] >> 8u);
        bytes[4u * i + 3u] = (uint8_t)words[i];
    }
    return RDV_OK;
}
