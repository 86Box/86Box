/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-040: audit corrections.
 * RDV-EVID-027: independently audited register and graphics dependency rules.
 * Internal RISC issue-stage forwarding for graphics parameter snapshots.
 * The API may consume FIFO sources; callers must honor transactional issue.
 * E1: no silicon-validated graphics operand bypass timing.
 */
#ifndef RDV2X_FORWARD_INTERNAL_H
#define RDV2X_FORWARD_INTERNAL_H
#include "rdv2x/risc.h"
rdv_result rdv_risc_read_forwarded(rdv_risc *r, uint8_t index, uint32_t *value);
#endif
