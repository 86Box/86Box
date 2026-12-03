/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-022: SPEC §2.4 p10; Stage 1B functional memory transactions.
 */
#ifndef RDV2X_MEMORY_INTERNAL_H
#define RDV2X_MEMORY_INTERNAL_H
#include "rdv2x/risc.h"
rdv_result rdv_memory_instruction(rdv_risc *r, rdv_latch *s);
#endif
