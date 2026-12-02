/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef RDV_86BOX_FAULT_H
#define RDV_86BOX_FAULT_H

#include "rdv2x/board_bus.h"

void rdv86_log_risc_fault(void *user, const rdv_risc *risc, const rdv_latch *latch);
void rdv86_log_board_fault(const rdv_board_bus *board, rdv_result error);

#endif
