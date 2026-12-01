/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-027/028: V2200 §2.2, §3.2..3.5, §2.12.
 * Track NON-INTERLOCKED register hazards. Violations fault in strict mode;
 * this represents a diagnostic policy, not any invented silicon exception.
 * Issue-distance counting is used for documented instruction-distance hazards.
 * This deliberately does not assert precise stalled-cycle silicon behavior.
 */
#include "hazard_internal.h"

static unsigned hazard_cycles(unsigned reg) {
    switch (reg) {
    case 34u:
        return 2u; /* seed: 2 instruction hazard */
    case 35u:
        return 3u; /* seg address base: 3 */
    case 36u:
        return 1u; /* scale: 1 */
    case 37u:
        return 3u; /* flag: 3 */
    case 38u:
    case 46u:
        return 1u; /* clip / winclip */
    case 39u:
        return 3u; /* timer: 3 */
    default:
        return 0u;
    }
}
static bool pending(const rdv_risc *r, unsigned reg, unsigned limit) {
    return r->special_written_valid[reg] && (r->issued - r->special_written_issued[reg]) < limit;
}
rdv_result rdv_check_read_hazard(rdv_risc *r, unsigned reg) {
    unsigned n = hazard_cycles(reg);
    if (!rdv_risc_hazard_enabled(r, RVUX_HAZARD_REGISTER_TIMING))
        return RDV_OK;
    if ((reg >= 64u && reg <= 127u && pending(r, 35u, 3u)) || (n && pending(r, reg, n)) ||
        (reg == 35u && r->seed_index_written_valid &&
         r->issued - r->seed_index_written_issued < 1u)) {
        r->hazards_rejected++;
        return RDV_ERR_HAZARD;
    }
    return RDV_OK;
}
static void mark(rdv_risc *r, unsigned reg) {
    r->special_written_valid[reg] = 1;
    r->special_written_issued[reg] = r->issued;
}
void rdv_mark_special_issued(rdv_risc *r, const rdv_latch *s) {
    if (s->writes_result && (s->dest == 35u || s->dest == 37u || s->dest == 39u))
        mark(r, s->dest);
    if (s->writes_seed) {
        mark(r, 34u);
        mark(r, 36u);
        r->seed_index_written_issued = r->issued;
        r->seed_index_written_valid = true;
    }
    if (s->writes_seg)
        mark(r, 35u);
    if (s->writes_clip) {
        mark(r, 38u);
        mark(r, 46u);
    }
}
static uint32_t clip_append(uint32_t old, const rdv_latch *s) {
    unsigned bit;
    if (!s->valid || !s->writes_clip)
        return old;
    for (bit = 0; bit < s->clip_count; bit++)
        old = ((old << 1u) & 0xfcu) | ((((uint32_t)s->clip_bits >> bit) & 1u) << 2u);
    return old;
}
rdv_result rdv_special_read_pending(const rdv_risc *r, unsigned reg, uint32_t *out,
                                    bool *provided) {
    unsigned k;
    uint32_t clip = r->clip;
    *provided = false;
    if (r->custom_profile) {
        for (k = RDV_X1; k <= RDV_X2; ++k) {
            const rdv_latch *s = &r->stage[k];
            if (s->valid && ((s->writes_seed && (reg == 34u || reg == 35u || reg == 36u)) ||
                             (s->writes_clip && (reg == 38u || reg == 46u))) &&
                (r->profile.risc.special_forwarding == RVUX_FORWARD_WRITEBACK ||
                 r->cycles < s->result_ready_cycle))
                return RDV_STALL_DEPENDENCY;
        }
        if (r->profile.risc.special_forwarding == RVUX_FORWARD_WRITEBACK)
            return RDV_OK;
    }
    if (reg == 34u || reg == 36u) {
        for (k = RDV_X2; k >= RDV_X1; k--) {
            const rdv_latch *s = &r->stage[k];
            if (s->valid && s->writes_seed) {
                *out = reg == 34u ? s->seed_value : s->scale_value;
                *provided = true;
            }
            if (k == RDV_X1)
                break;
        }
    } else if (reg == 35u) {
        for (k = RDV_X2; k >= RDV_X1; k--) {
            const rdv_latch *s = &r->stage[k];
            if (s->valid && s->writes_seed) {
                *out = (r->seg | 0x8888u) | (s->seed_index << 19u);
                *provided = true;
            }
            if (k == RDV_X1)
                break;
        }
    } else if (reg == 38u || reg == 46u) {
        clip = clip_append(clip, &r->stage[RDV_X2]);
        clip = clip_append(clip, &r->stage[RDV_X1]);
        *out = reg == 46u ? clip & 0x3cu : clip;
        *provided = true;
    }
    return RDV_OK;
}
