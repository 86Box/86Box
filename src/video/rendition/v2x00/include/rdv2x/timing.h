/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-031/032: cycle request interface. Timing callback supplies
 * EXTERNAL LATENCIES, NOT CLAIMS ABOUT V2200 CACHE/MEMORY SILICON.
 */
#ifndef RDV2X_TIMING_H
#define RDV2X_TIMING_H
#include "types.h"

typedef enum rdv_access_kind {
    RDV_ACCESS_INSTRUCTION = 0,
    RDV_ACCESS_READ,
    RDV_ACCESS_WRITE,
    RDV_ACCESS_PREFETCH
} rdv_access_kind;

typedef struct rdv_timing_request {
    rdv_access_kind kind;
    uint32_t pc, address;
    unsigned bytes;
    uint64_t cycle;
} rdv_timing_request;

/* *additional_cycles = number of subsequent clocks before completion.
 * A zero-latency operation may complete on its request clock.
 * Deterministic callback; invoked ONCE per request even when stalled.
 * Requests failing with non-RDV_OK fault explicitly.
 */
typedef rdv_result (*rdv_timing_callback)(void *user, const rdv_timing_request *request,
                                          uint32_t *additional_cycles);

typedef struct rdv_timing_counters {
    uint64_t fetch_requests, data_requests;
    uint64_t fetch_wait_cycles, data_wait_cycles;
    uint64_t vector_multiply_hold_cycles, multiply_dependency_cycles;
    uint64_t output_backpressure_cycles;
    uint64_t retired_once_checks;
} rdv_timing_counters;

#endif
