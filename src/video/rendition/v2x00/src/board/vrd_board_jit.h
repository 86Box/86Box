/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-000: software interface between the board scheduler and native dynarec.
 */
#ifndef RDV2X_VRD_BOARD_JIT_H
#define RDV2X_VRD_BOARD_JIT_H

#include "rdv2x/board_bus.h"
#include "vrd_types.h"

bool vrd_board_jit_init(rdv_board_bus *b);
void vrd_board_jit_destroy(rdv_board_bus *b);
void vrd_board_jit_flush(rdv_board_bus *b);
void vrd_board_jit_invalidate(rdv_board_bus *b, uint32_t addr, uint32_t size);
void vrd_board_jit_bind_observers(rdv_board_bus *b);
rdv_result vrd_board_jit_tick(rdv_board_bus *b);
bool vrd_board_jit_can_exec_pc(const rdv_board_bus *b, uint32_t pc);
unsigned vrd_board_jit_min_fallback_insns(const rdv_board_bus *b, uint32_t pc);
bool vrd_board_jit_run(rdv_board_bus *b, unsigned budget, unsigned *ran_out,
                       vrd_exit_reason *reason_out);

#endif
