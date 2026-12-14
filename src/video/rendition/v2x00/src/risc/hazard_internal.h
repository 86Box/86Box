/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-027/028: explicit special-register read hazards.
 * Timing decisions are conservative model policy, not silicon-certified.
 */
#ifndef RDV2X_HAZARD_INTERNAL_H
#define RDV2X_HAZARD_INTERNAL_H
#include "rdv2x/risc.h"
rdv_result rdv_check_read_hazard(rdv_risc *r, unsigned reg);
void rdv_mark_special_issued(rdv_risc *r, const rdv_latch *s);
static inline void rdv_mark_special_issued_fast(rdv_risc *r, const rdv_latch *s) {
    if (!s->writes_seed && !s->writes_seg && !s->writes_clip &&
        (!s->writes_result || s->dest >= 64u))
        return;
    rdv_mark_special_issued(r, s);
}
rdv_result rdv_special_read_pending(const rdv_risc *r, unsigned reg, uint32_t *out, bool *provided);
#endif
