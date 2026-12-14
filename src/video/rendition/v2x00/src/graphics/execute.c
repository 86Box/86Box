/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-035..039: explicit dispatch with no fake rendering fallback.
 */
#include "internal.h"

rdv_result rdv_graphics_execute_x1(rdv_risc *r, rdv_latch *l) {
    switch (l->ir.desc->cls) {
    case RDV_IC_STEP:
        return rdv_graphics_step_x1(r, l);
    case RDV_IC_DRAW:
        return rdv_graphics_draw_x1(r, l);
    case RDV_IC_FILL:
        return rdv_graphics_fill_x1(r, l);
    case RDV_IC_TRIANGLE:
        return rdv_graphics_triangle_x1(r, l);
    default:
        return RDV_ERR_UNIMPLEMENTED;
    }
}
