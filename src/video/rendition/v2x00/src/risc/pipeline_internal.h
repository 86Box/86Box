/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-001..014: internal steady-state 5-stage pipeline batch runner.
 * Bit-identical to repeated rdv_risc_tick() calls with zero latch copies.
 */
#ifndef RDV_PIPELINE_INTERNAL_H
#define RDV_PIPELINE_INTERNAL_H
#include "rdv2x/risc.h"

/* Run up to budget exact 5-stage pipeline clocks while all active stages hold
 * pure scalar instructions (no FIFO/special-reg/graphics/MMIO/HALT/fault).
 * Returns the exact number of clocks executed (0..budget). On return,
 * r->stage[0..4] are synchronized in canonical order and *last_rc holds the
 * status of the last executed tick. */
unsigned rdv_risc_run_steady(rdv_risc *r, unsigned budget, rdv_result *last_rc);
rdv_result rdv_risc_tick_single(rdv_risc *r);
#endif
