/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-035..039: V2200 SPEC Rev B sections 2.6-2.11.
 * Packet representation is an emulator API, NOT a silicon descriptor layout.
 * No renderer is implied by successful instruction decoding.
 */
#ifndef RDV2X_GRAPHICS_H
#define RDV2X_GRAPHICS_H

#include "isa.h"

#define RDV_GRAPHICS_OPERANDS 16u
#define RDV_GRAPHICS_FILL_REGS 16u
#define RDV_GRAPHICS_TRI_REGS 48u

typedef struct rdv_graphics_packet {
    uint32_t pc;
    uint32_t instruction;
    uint32_t drawctl;
    rdv_class kind;
    uint8_t opcode;
    uint8_t destination;
    uint8_t source2;
    uint8_t source1;
    uint8_t operand_count;
    uint8_t parameter_pairs;
    uint8_t repeated;
    uint8_t triangle_shadow_tracked;
    /* Bitmask (bits 0..3 = a4/R, a5/A, a6/G, a7/B) of shadow color channels
     * last consumed by an iterated TRI launch; cleared by any subsequent flat
     * shadow write, FGColor/FGColorRGB write, or STEP. */
    uint8_t triangle_shadow_iter_color;
    /* Architectural register values, captured in source/delta pairs.
     * Columns: D, S2, S1. Segmented operands are resolved at issue. */
    uint32_t operands[3][RDV_GRAPHICS_OPERANDS];
    uint8_t physical[3][RDV_GRAPHICS_OPERANDS];
    /* Engine state preloads; these are not an invented host FIFO format. */
    uint32_t fill_registers[RDV_GRAPHICS_FILL_REGS];
    uint32_t triangle_registers[RDV_GRAPHICS_TRI_REGS];
    uint64_t triangle_shadow_valid;
    uint32_t count;
    uint32_t base_address;
    uint32_t length;
} rdv_graphics_packet;

typedef struct rdv_graphics_interface {
    void *user;
    /* Must accept the immutable command exactly once or return a stall.
     * On success, token uniquely identifies the asynchronous operation. */
    rdv_result (*submit)(void *user, const rdv_graphics_packet *packet, uint64_t *token);
    /* Returns RDV_OK and sets *complete, or a documented error. */
    rdv_result (*poll)(void *user, uint64_t token, bool *complete);
    /* Called on each CPU clock, even while the issue pipeline is stalled. */
    rdv_result (*tick)(void *user, uint64_t cycle);
} rdv_graphics_interface;

typedef struct rdv_graphics_pending {
    uint64_t token;
    uint8_t opcode; /* Recorded for shared FIFO/shifter arbitration. */
    bool valid;
} rdv_graphics_pending;

struct rdv_risc;
struct rdv_latch;
void rdv_risc_bind_graphics(struct rdv_risc *r, const rdv_graphics_interface *interface);
rdv_result rdv_graphics_prepare(struct rdv_risc *r, struct rdv_latch *l);
rdv_result rdv_graphics_execute_x1(struct rdv_risc *r, struct rdv_latch *l);
rdv_result rdv_graphics_execute_x2(struct rdv_risc *r, struct rdv_latch *l);
rdv_result rdv_graphics_poll(struct rdv_risc *r, rdv_graphics_pending *pending);
rdv_result rdv_graphics_clock(struct rdv_risc *r);
/* Host scheduler calls this while the RISC is halted; fills/triangles
 * continue executing independently. Advances the emulated device clock.
 * Does not unhalt the RISC or invent any graphics output. */
rdv_result rdv_risc_graphics_tick(struct rdv_risc *r);
/* Poll completion without advancing an additional engine/core clock. */
rdv_result rdv_risc_graphics_poll(struct rdv_risc *r);
bool rdv_risc_graphics_busy(const struct rdv_risc *r);
#endif
