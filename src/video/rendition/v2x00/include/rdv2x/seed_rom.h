/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-024/025/026: pure byte conversion and evidence declaration.
 * RDV-EVID-223: V2200 values captured via the SEED instruction.
 */
#ifndef RDV2X_SEED_ROM_H
#define RDV2X_SEED_ROM_H
#include "risc.h"
#define RDV_SEED_ROM_WORDS 8192u
#define RDV_SEED_ROM_IMAGE_BYTES (RDV_SEED_ROM_WORDS * 4u)
/* Decode a 32768-byte raw BE32 dump or CANDIDATE into host-endian words.
 * The function intentionally does not bind the result to a RISC. */
rdv_result rdv_seed_rom_decode_be(const uint8_t *bytes, size_t size, uint32_t *words,
                                  size_t word_capacity);
/* Encode to canonical raw BE32 for checksums/archival comparison. */
rdv_result rdv_seed_rom_encode_be(const uint32_t *words, size_t count, uint8_t *bytes,
                                  size_t capacity);
/* Build the explicitly experimental 13-bit-indexed reciprocal candidate.
 * The result is a project-derived Q31 lower-bound model, never a hardware
 * dump. precision_bits is 1..32; 15 matches the current Python study. This
 * table supplies both STEPQ/seedsr state and candidate perspective math; it
 * is not restricted to perspective-enabled draws. */
rdv_result rdv_seed_rom_generate_research_candidate(uint32_t *words, size_t count,
                                                    unsigned precision_bits);
/* Generate and label a candidate in caller-owned storage. Existing non-
 * candidate bindings are preserved and cause RDV_ERR_CONFIG. The caller owns
 * storage for the lifetime of the RISC binding. */
rdv_result rdv_risc_bind_seed_rom_candidate(rdv_risc *r, uint32_t *storage, size_t word_capacity,
                                            unsigned precision_bits);
/* Install the measured V2200 lookup in caller-owned storage. The lower
 * 4096 indexes are unreachable and are initialized to zero. */
rdv_result rdv_risc_bind_v2200_seed_rom(rdv_risc *r, uint32_t *storage, size_t word_capacity);
/* Shared V2200 normalization/index/lookup used by seedsr and step q. */
rdv_result rdv_seed_rom_normalize(uint32_t input, uint32_t *index, uint32_t *scale);
rdv_result rdv_seed_rom_lookup(const rdv_risc *r, uint32_t input, uint32_t *word, uint32_t *index,
                               uint32_t *scale);
#endif
