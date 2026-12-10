/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-001..014: internal steady-state 5-stage pipeline batch runner.
 * Bit-identical to repeated rdv_risc_tick() calls with zero latch copies.
 */
#ifndef RDV_PIPELINE_INTERNAL_H
#define RDV_PIPELINE_INTERNAL_H
#include "rdv2x/risc.h"

rdv_result rdv_risc_fail(rdv_risc *r, rdv_result error, const rdv_latch *latch);

/* Run up to budget exact 5-stage pipeline clocks while all active stages hold
 * pure scalar instructions (no FIFO/special-reg/graphics/MMIO/HALT/fault).
 * Returns the exact number of clocks executed (0..budget). On return,
 * r->stage[0..4] are synchronized in canonical order and *last_rc holds the
 * status of the last executed tick. */
unsigned rdv_risc_run_steady(rdv_risc *r, unsigned budget, rdv_result *last_rc);
rdv_result rdv_risc_tick_single(rdv_risc *r);

/* The clock scheduler owns the latches, timing, forwarding and retirement.
 * The native backend only supplies the instruction's X1 operation. */
typedef rdv_result (*rdv_x1_execute)(void *user, rdv_risc *r, rdv_latch *l, bool paired);
rdv_result rdv_risc_tick_native(rdv_risc *r, bool single_step, rdv_x1_execute execute, void *user);

/* Run native X1 operations in the regular single-issue scheduler while its
 * active stages remain scalar and local memory or ROM can satisfy fetches.
 * The caller bounds budget to clocks with no board-side transitions and
 * supplies the synchronized board clock. Updates it before each core tick
 * so existing memory callbacks observe the correct timestamp. Returns the
 * clocks actually consumed and sets last_rc after a nonempty run. */
unsigned rdv_risc_run_steady_native(rdv_risc *r, unsigned budget, rdv_result *last_rc,
                                    rdv_x1_execute execute, void *user, uint64_t *board_clock);

static inline unsigned rdv_x1_memory_scale(unsigned op) {
    if (op == 0x73u || op == 0x74u || op == 0x75u || (op >= 0x7cu && op <= 0x7fu))
        return 8u;
    if (op == 0x70u || op == 0x78u)
        return 1u;
    return op == 0x71u || op == 0x79u ? 2u : 4u;
}

rdv_result rdv_x1_finish_address(rdv_risc *r, rdv_latch *l);
#endif
