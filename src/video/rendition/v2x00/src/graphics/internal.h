/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-035..039: internal engine instruction semantics.
 */
#ifndef RDV2X_GRAPHICS_INTERNAL_H
#define RDV2X_GRAPHICS_INTERNAL_H
#include "rdv2x/risc.h"

static inline bool rdv_graphics_step_mode_valid(const rdv_risc *r, const rdv_graphics_packet *p) {
    if ((p->drawctl & 15u) != 11u)
        return true;
    /* Rev B §2.6 forbids STEP in triangle mode. The Win95 V20002D.UC
     * Startup path issues STEP Z with all operands zero on reentry from
     * 3D, before the dispatcher sets DrawCtl. Allow only this Z clear
     * in the permissive V2200 model. */
    return r->chip == RDV_CHIP_V2200 && !r->strict_hazards && p->opcode == 0xd6u &&
           p->destination == 0u && p->source2 == 0u && p->source1 == 0u;
}

rdv_result rdv_graphics_step_x1(rdv_risc *r, rdv_latch *l);
rdv_result rdv_graphics_draw_x1(rdv_risc *r, rdv_latch *l);
rdv_result rdv_graphics_fill_x1(rdv_risc *r, rdv_latch *l);
rdv_result rdv_graphics_triangle_x1(rdv_risc *r, rdv_latch *l);
#endif
