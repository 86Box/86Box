/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-043/085: audit corrections and resetting E5 vector writeback.
 * RDV-EVID-036/038: §2.8-2.9, pp13-15.
 * The RISC side updates D parameter pairs once on a single draw.
 * Repeated draw parameter iteration remains an engine responsibility.
 */
#include "hazards.h"
#include "internal.h"

bool rdv_graphics_draw_count_active(uint8_t opcode, uint32_t count) {
    uint32_t n = count & 0xffffu;
    if (n == 0u)
        return false;
    /* 0xF0..0xFD are parameterized draw/rdraw instructions. */
    if (opcode >= 0xf0u)
        return n < 0x8000u;
    return true;
}

rdv_result rdv_graphics_draw_x1(rdv_risc *r, rdv_latch *l) {
    const rdv_graphics_packet *packet = &l->graphics;
    unsigned index;

    l->graphics.count = r->graphics_count;
    const bool repeated_writeback = packet->repeated && packet->parameter_pairs &&
                                    r->profile.pixel.repeated_parameter_writeback;
    if ((packet->repeated && packet->opcode != 0xe5u && !repeated_writeback) ||
        !rdv_graphics_draw_count_active(l->ir.opcode, r->graphics_count))
        return RDV_OK;
    const uint32_t count = repeated_writeback ? r->graphics_count & 0xffffu : 1u;

    l->graphics_write_count = packet->operand_count;
    for (index = 0u; index < packet->operand_count; ++index) {
        l->graphics_write_physical[index] = packet->physical[0][index];
        l->graphics_write_value[index] =
            packet->operands[1][index] + count * packet->operands[2][index];
    }
    return RDV_OK;
}
