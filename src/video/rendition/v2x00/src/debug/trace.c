/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-000/007: five-stage pipeline trace (software model).
 */
#include "rdv2x/trace.h"
#include <stdio.h>
size_t rdv_pipeline_format(const rdv_risc *r, char *dst, size_t len) {
    static const char *names[RDV_PIPELINE_DEPTH] = {"F", "D", "X1", "X2", "W"};
    size_t at = 0;
    unsigned i;
    int n;
    if (!r || !dst || !len)
        return 0;
    n = snprintf(dst, len, "clk=%llu retired=%llu stalled=%llu", (unsigned long long)r->cycles,
                 (unsigned long long)r->retired, (unsigned long long)r->stalls);
    if (n < 0)
        return 0;
    at = (size_t)n;
    for (i = 0; i < RDV_PIPELINE_DEPTH && at < len; i++) {
        const rdv_latch *s = &r->stage[i];
        n = snprintf(dst + at, len - at, " | %s:%s%08X/%08X", names[i], s->valid ? "" : "-",
                     (unsigned)s->pc, s->valid ? (unsigned)s->ir.raw : 0u);
        if (n < 0)
            break;
        at += (size_t)n;
    }
    return at;
}

/* RDV-EVID-031/032/033/034: model-level clock report for differential tests.
 * These are not signals captured from the physical Vérité processor. */
size_t rdv_timing_format(const rdv_risc *r, char *dst, size_t len) {
    int n;
    const rdv_latch *x2;
    if (!r || !dst || !len)
        return 0u;
    x2 = &r->stage[RDV_X2];
    n = snprintf(
        dst, len,
        "cycle=%llu issued=%llu retired=%llu stalls=%llu "
        "fetch=%s/%08X@%llu x2=%s/%08X@%llu "
        "mul_hold=%llu data_wait=%llu fetch_wait=%llu fifo_wait=%llu "
        "delay_slot=%s/%08X redirect=%s/%08X",
        (unsigned long long)r->cycles, (unsigned long long)r->issued,
        (unsigned long long)r->retired, (unsigned long long)r->stalls,
        r->fetch_request_active ? "pending" : "idle", (unsigned)r->fetch_request_pc,
        (unsigned long long)r->fetch_ready_cycle, x2->memory_requested ? "pending" : "idle",
        (unsigned)x2->address, (unsigned long long)x2->memory_ready_cycle,
        (unsigned long long)r->timing_counters.vector_multiply_hold_cycles,
        (unsigned long long)r->timing_counters.data_wait_cycles,
        (unsigned long long)r->timing_counters.fetch_wait_cycles,
        (unsigned long long)r->timing_counters.output_backpressure_cycles,
        r->delay_slot_pending ? "pending" : "idle", (unsigned)r->delay_slot_pc,
        r->branch_redirect_pending ? "pending" : "idle", (unsigned)r->branch_redirect_target);
    if (n < 0)
        return 0u;
    return (size_t)n;
}
