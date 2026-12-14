/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-031/032: deterministic, externally-configured latency contract.
 * A callback's wait count is NOT a guessed V2200 cache timing.
 */
#include "timing_internal.h"
#include <stdint.h>

void rdv_risc_bind_timing(rdv_risc *r, void *user, rdv_timing_callback callback) {
    if (!r)
        return;
    r->timing_user = user;
    r->timing_callback = callback;
}
rdv_result rdv_timing_schedule(rdv_risc *r, rdv_access_kind kind, uint32_t pc, uint32_t address,
                               unsigned bytes, uint64_t *ready_cycle) {
    rdv_timing_request request;
    rdv_result rc;
    uint32_t extra = 0;
    if (!r || !ready_cycle)
        return RDV_ERR_CONFIG;
    request.kind = kind;
    request.pc = pc;
    request.address = address;
    request.bytes = bytes;
    request.cycle = r->cycles;
    if (r->timing_callback) {
        rc = r->timing_callback(r->timing_user, &request, &extra);
        /* Scheduler contract: callbacks describe latency or fail; they may
         * not return a transient stall before a request is accepted. */
        if (rc != RDV_OK)
            return RDV_ERR_CONFIG;
    }
    /* Protect against nonsensical wait values and uint64 wraparound. */
    if (extra > 1000000u || r->cycles > UINT64_MAX - extra)
        return RDV_ERR_CONFIG;
    *ready_cycle = r->cycles + extra;
    return RDV_OK;
}
