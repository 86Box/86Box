/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-042 / RDV-EVID-043: audit corrections.
 * RDV-EVID-036/037/039: stateful, exactly-once asynchronous engine handoff.
 * Queue exclusions and completion semantics are F2 / not hardware timed.
 */
#include "hazards.h"
#include "rdv2x/graphics.h"
#include "rdv2x/risc.h"
#include <string.h>

rdv_result rdv_graphics_poll(rdv_risc *r, rdv_graphics_pending *pending) {
    rdv_result result;
    bool complete = false;
    if (!pending->valid)
        return RDV_OK;
    if (!r->graphics.poll)
        return RDV_ERR_CONFIG;
    result = r->graphics.poll(r->graphics.user, pending->token, &complete);
    if (result != RDV_OK)
        return result;
    if (!complete)
        return RDV_STALL_DEPENDENCY;
    pending->valid = false;
    return RDV_OK;
}

rdv_result rdv_graphics_clock(rdv_risc *r) {
    if (!r->graphics.tick)
        return RDV_OK;
    return r->graphics.tick(r->graphics.user, r->cycles);
}

static rdv_result wait_pending(rdv_risc *r, rdv_graphics_pending *pending) {
    return rdv_graphics_poll(r, pending);
}

rdv_result rdv_graphics_execute_x2(rdv_risc *r, rdv_latch *l) {
    rdv_result rc;
    uint64_t token = 0u;
    rdv_graphics_pending *pending;
    rdv_class kind = l->ir.desc->cls;

    if (l->mem_done)
        return RDV_OK;
    /* SPEC §2.8-2.9: no draw occurs for zero parallel count or
     * non-positive signed parameterized count. Do not fabricate an engine
     * transaction for an instruction whose draw condition is false. */
    if (kind == RDV_IC_DRAW && !rdv_graphics_draw_count_active(l->ir.opcode, r->graphics_count)) {
        l->mem_done = true;
        return RDV_OK;
    }
    if (!r->graphics.submit || !r->graphics.poll)
        return RDV_ERR_UNIMPLEMENTED;

    if (!l->graphics_submitted) {
        /* Conservative cross-engine exclusion, E1, pending hardware trace.
         * Fill and tri are asynchronous; repeated draw waits for completion. */
        if (kind == RDV_IC_FILL) {
            rc = wait_pending(r, &r->graphics_fill);
            if (rc != RDV_OK)
                return rc;
            rc = wait_pending(r, &r->graphics_tri);
            if (rc != RDV_OK)
                return rc;
            rc = wait_pending(r, &r->graphics_draw);
            if (rc != RDV_OK)
                return rc;
        } else if (kind == RDV_IC_DRAW || kind == RDV_IC_TRIANGLE) {
            rc = wait_pending(r, &r->graphics_fill);
            if (rc != RDV_OK)
                return rc;
            if (kind == RDV_IC_TRIANGLE) {
                rc = wait_pending(r, &r->graphics_tri);
                if (rc != RDV_OK)
                    return rc;
            } else {
                rc = wait_pending(r, &r->graphics_draw);
                if (rc != RDV_OK)
                    return rc;
            }
        }
        /* The packet is immutable by contract once submitted; the count
         * is architectural shadow state from the preceding step cnt. */
        if (kind == RDV_IC_DRAW)
            l->graphics.count = r->graphics_count;
        rc = r->graphics.submit(r->graphics.user, &l->graphics, &token);
        if (rc != RDV_OK)
            return rc;
        l->graphics_submitted = true;
        l->graphics_token = token;
        r->graphics_submissions++;
        pending = kind == RDV_IC_FILL       ? &r->graphics_fill
                  : kind == RDV_IC_TRIANGLE ? &r->graphics_tri
                  : kind == RDV_IC_DRAW     ? &r->graphics_draw
                                            : NULL;
        if (pending) {
            pending->valid = true;
            pending->token = token;
            pending->opcode = l->ir.opcode;
        }
    }

    /* Step and repeated draw must complete before younger instructions
     * can consume the state. Single draw, fill and tri are allowed to
     * proceed once launched. */
    if (kind == RDV_IC_STEP || (kind == RDV_IC_DRAW && l->graphics.repeated)) {
        rdv_graphics_pending temporary = {l->graphics_token, l->ir.opcode, true};
        rc = rdv_graphics_poll(r, &temporary);
        if (rc != RDV_OK)
            return rc;
        if (kind == RDV_IC_DRAW)
            r->graphics_draw.valid = false;
    }
    l->mem_done = true;
    return RDV_OK;
}

void rdv_risc_bind_graphics(rdv_risc *r, const rdv_graphics_interface *interface) {
    if (!r)
        return;
    if (interface)
        r->graphics = *interface;
    else
        memset(&r->graphics, 0, sizeof(r->graphics));
    r->graphics_fill.valid = false;
    r->graphics_tri.valid = false;
    r->graphics_draw.valid = false;
    r->graphics_tick_only_when_busy = false;
}

/* RDV-EVID-037/039: engine operation persists after CPU HALT.
 * A complete device scheduler will clock CPU and engines independently. */
bool rdv_risc_graphics_busy(const rdv_risc *r) {
    return r && (r->graphics_fill.valid || r->graphics_tri.valid || r->graphics_draw.valid);
}

rdv_result rdv_risc_graphics_poll(rdv_risc *r) {
    rdv_result rc;
    if (!r)
        return RDV_ERR_CONFIG;
    rc = rdv_graphics_poll(r, &r->graphics_fill);
    if (rc != RDV_OK && rc != RDV_STALL_DEPENDENCY)
        return rc;
    rc = rdv_graphics_poll(r, &r->graphics_tri);
    if (rc != RDV_OK && rc != RDV_STALL_DEPENDENCY)
        return rc;
    rc = rdv_graphics_poll(r, &r->graphics_draw);
    if (rc != RDV_OK && rc != RDV_STALL_DEPENDENCY)
        return rc;
    return RDV_OK;
}
rdv_result rdv_risc_graphics_tick(rdv_risc *r) {
    rdv_result rc;
    if (!r)
        return RDV_ERR_CONFIG;
    ++r->cycles;
    rc = rdv_graphics_clock(r);
    return rc == RDV_OK ? rdv_risc_graphics_poll(r) : rc;
}
