/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-031/032: no hardcoded external/cache wait states.
 */
#ifndef RDV_TIMING_INTERNAL_H
#define RDV_TIMING_INTERNAL_H
#include "rdv2x/risc.h"
rdv_result rdv_timing_schedule(rdv_risc *r, rdv_access_kind kind, uint32_t pc, uint32_t address,
                               unsigned bytes, uint64_t *ready_cycle);
static inline rdv_result rdv_timing_schedule_fast(rdv_risc *r, rdv_access_kind kind, uint32_t pc,
                                                  uint32_t address, unsigned bytes,
                                                  uint64_t *ready_cycle) {
    if (!r->timing_callback) {
        *ready_cycle = r->cycles;
        return RDV_OK;
    }
    {
        rdv_timing_request request;
        uint32_t extra = 0u;
        rdv_result rc;
        request.kind = kind;
        request.pc = pc;
        request.address = address;
        request.bytes = bytes;
        request.cycle = r->cycles;
        rc = r->timing_callback(r->timing_user, &request, &extra);
        if (rc != RDV_OK)
            return RDV_ERR_CONFIG;
        if (extra > 1000000u || r->cycles > UINT64_MAX - extra)
            return RDV_ERR_CONFIG;
        *ready_cycle = r->cycles + extra;
        return RDV_OK;
    }
}
#endif
