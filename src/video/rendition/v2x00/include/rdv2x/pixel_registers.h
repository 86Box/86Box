/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-080: V2200 Technical Spec Rev B, §4, pp.29-36.
 * Pixel Engine SPR state container and documented write semantics.
 */
#ifndef RDV2X_PIXEL_REGISTERS_H
#define RDV2X_PIXEL_REGISTERS_H

#include "memory.h"

#define RDV_PIXEL_REGISTER_COUNT 128u
#define RDV_PIXEL_ASSUMED_SCISSOR_X 1u
#define RDV_PIXEL_ASSUMED_SCISSOR_Y 2u

/* Canonical Pixel Engine state registers. The numerical values are the SPR
 * indices specified by the V2200 manual, not a host-side command ABI. */
typedef enum rdv_pixel_register {
    RDV_PIXEL_SRC_BASE = 0,
    RDV_PIXEL_SRC_MODE = 1,
    RDV_PIXEL_SRC_MASK = 2,
    RDV_PIXEL_STRIDE = 3,
    RDV_PIXEL_DST_BASE = 4,
    RDV_PIXEL_DST_MODE = 5,
    RDV_PIXEL_DST_FMT = 6,
    RDV_PIXEL_PMASK = 7,
    RDV_PIXEL_PATTERN = 8,
    RDV_PIXEL_IPAT = 10,
    RDV_PIXEL_PAT_MODE = 12,
    RDV_PIXEL_PAT_OFFSET = 13,
    RDV_PIXEL_SCISSOR_X = 14,
    RDV_PIXEL_SCISSOR_Y = 15,
    RDV_PIXEL_Z_BASE = 16,
    RDV_PIXEL_DITHER_OFFSET = 17,
    RDV_PIXEL_FG_COLOR = 19,
    RDV_PIXEL_BG_COLOR = 20,
    RDV_PIXEL_FOG_COLOR = 21,
    RDV_PIXEL_DST_COLOR = 22,
    RDV_PIXEL_CHROMA_COLOR = 23,
    RDV_PIXEL_YUV_CONTRAST = 24,
    RDV_PIXEL_CHROMA_MASK = 26,
    RDV_PIXEL_FG_COLOR_RGB = 27,
    RDV_PIXEL_PICK = 28,
    RDV_PIXEL_ALPHA_THRESHOLD = 29,
    RDV_PIXEL_SPEC_COLOR = 30,
    RDV_PIXEL_SYNC = 31,
    RDV_PIXEL_TEX4_PALETTE_FIRST = 32,
    RDV_PIXEL_TEX4_PALETTE_LAST = 39
} rdv_pixel_register;

typedef struct rdv_pixel_registers {
    /* words[] contains the last value for each canonical SPR state word.
     * Unwritten bits have a zero placeholder; known_bits[] says which bits
     * have been established by software or an explicitly selected research
     * reset profile. reset_assumptions distinguishes the latter; this is not
     * a verified silicon reset image. */
    uint32_t words[RDV_PIXEL_REGISTER_COUNT];
    uint32_t known_bits[RDV_PIXEL_REGISTER_COUNT];
    rdv_memory *memory; /* Used by IPat, whose S2 address may be unaligned. */
    void *sync_user;
    rdv_result (*sync_wait)(void *user, bool conditional);
    uint64_t write_count[RDV_PIXEL_REGISTER_COUNT];
    uint64_t generation;
    /* RDV-EVID-093: active inferred empty-scissor reset fields, cleared by
     * an explicit guest write. Generic initialization selects no assumptions. */
    uint8_t reset_assumptions;
    bool permissive_hardware;
    bool dst_color_valid;
    bool pick_valid;
    bool pick_hit;
} rdv_pixel_registers;

/* Initialize the explicitly documented reset fields only. Other contents
 * remain unspecified until written or selected by a named research profile. */
void rdv_pixel_registers_init(rdv_pixel_registers *state, rdv_memory *memory);
/* Populate permissive hardware defaults for live board emulation so partial
 * SPR writes and host context saves never fault on uninitialized reset state. */
void rdv_pixel_registers_apply_hardware_defaults(rdv_pixel_registers *state);
void rdv_pixel_registers_bind_sync(rdv_pixel_registers *state, void *user,
                                   rdv_result (*wait)(void *, bool));

/* Matches rdv_risc_bind_pixel_registers' callback signature. Index 31 is an
 * operation: its callback may return RDV_STALL_DEPENDENCY while prior engine
 * work drains. */
rdv_result rdv_pixel_registers_write(void *user, uint8_t index, uint32_t value);

/* Host/debug access. Canonical reads return the stored value if any bits are
 * known; field SPR reads return the field bits at their silicon bit positions
 * (they are not right-justified). Inspect known_bits[] before using raw words
 * as engine inputs. */
rdv_result rdv_pixel_registers_read(const rdv_pixel_registers *state, uint8_t index,
                                    uint32_t *value);

/* Pixel Engine side effects exposed for a future renderer. A destination
 * read invalidates DstColor as described in §4.12. */
void rdv_pixel_registers_note_destination_read(rdv_pixel_registers *state);
void rdv_pixel_registers_set_pick(rdv_pixel_registers *state, bool valid, bool hit);
void rdv_pixel_registers_set_pick_hit(rdv_pixel_registers *state, bool hit);

#endif
