/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-041: audit corrections.
 * RDV-EVID-037: SPEC §2.11 pp21-23.
 * Fill engine executes asynchronously; the RISC updates D to next address.
 */
#include "hazards.h"
#include "internal.h"

rdv_result rdv_graphics_fill_x1(rdv_risc *r, rdv_latch *l) {
    const rdv_graphics_packet *packet = &l->graphics;
    uint32_t max_length = l->ir.opcode == 0xeau ? 255u : 1984u;
    if ((packet->length == 0u && r->strict_hazards) || packet->length > max_length)
        return RDV_ERR_CONFIG;
    l->result = packet->operands[1][0] + packet->operands[2][0];
    return RDV_OK;
}

/* RDV-EVID-038: Tables 2.11b/c specify which of a0..a15 are
 * read by each fill opcode. A write to an unused parameter does NOT
 * create a Fill Engine launch hazard. This is an opcode-specific
 * interpretation of the documented hazards, not a generic barrier.
 */
unsigned rdv_graphics_fill_hazard_cycles(uint8_t opcode, unsigned reg_index,
                                         uint32_t pixel_format) {
    unsigned local;
    if (reg_index < 128u || reg_index > 143u)
        return 0u;
    local = reg_index - 128u;
    if (local == 0u)
        return 3u; /* format */
    if (local == 1u)
        return 1u; /* write mask */
    if (local == 2u) {
        /* Color is only used by solid/monochrome fills; cbltf uses
         * a2 solely when chroma-keying is enabled. */
        if (opcode == 0xe7u || opcode == 0xe8u || opcode == 0xe9u || opcode == 0xeau ||
            opcode == 0xebu || (opcode == 0xefu && (pixel_format & 0x80u)))
            return 2u;
        return 0u;
    }
    if (local == 3u)
        return opcode == 0xe8u ? 0u : 3u;
    if (local < 8u)
        return 0u; /* a4..a7 are not fill parameters */
    switch (opcode) {
    case 0xe7u: /* mbltfo: a8 background color */
    case 0xe9u: /* mbrush: a8 monochrome brush */
        return local == 8u ? 3u : 0u;
    case 0xeau: /* mblt: a8..a15 source words */
    case 0xeeu: /* cbrush32: a8..a15 */
        return 3u;
    case 0xecu: /* cbrush8: 2/4/8 32-bit words for 8/16/32 bpp */
        return local < ((pixel_format & 7u) == 4u   ? 16u
                        : (pixel_format & 7u) == 2u ? 12u
                                                    : 10u)
                   ? 3u
                   : 0u;
    case 0xedu: /* cbrush16: 4/8 words for 8/16 bpp */
        return local < ((pixel_format & 7u) == 2u ? 16u : 12u) ? 3u : 0u;
    default:
        return 0u;
    }
}
