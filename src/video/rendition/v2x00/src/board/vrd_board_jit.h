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
unsigned vrd_board_jit_run_scalar(rdv_board_bus *b, unsigned budget, rdv_result *status);
bool vrd_board_jit_run_poll(rdv_board_bus *b, uint32_t pc, uint32_t address,
                            unsigned dest, uint32_t value, unsigned periods);
bool vrd_board_jit_observes_writes(const rdv_board_bus *b);
void vrd_board_jit_restore_fifo_latch(rdv_board_bus *b);
bool vrd_board_jit_can_exec_pc(const rdv_board_bus *b, uint32_t pc);
unsigned vrd_board_jit_min_fallback_insns(const rdv_board_bus *b, uint32_t pc);
bool vrd_board_jit_run(rdv_board_bus *b, unsigned budget, unsigned *ran_out,
                       vrd_exit_reason *reason_out);

static inline bool vrd_board_jit_has_cache_timing(const rdv_board_bus *b) {
    return b->device.risc.profile.fabric_enabled && b->fabric.cfg.native_cache_timing;
}

static inline bool vrd_board_jit_uses_scheduler(const rdv_board_bus *b) {
    const unsigned data_shift = b->fabric.cfg.shared_line_bytes ? b->fabric.line_shift
                                                               : b->fabric.d_line_shift;
    /* Block fetch and load coalescing support arbitrary power-of-two cache
     * geometries when paced block execution is active; keep the legacy
     * scheduler path for non-block custom-geometry tests. */
    return b->device.risc.custom_instruction_timing ||
           (b->device.risc.profile.fabric_enabled && b->fabric.cfg.i_sets &&
            b->fabric.cfg.icache_noncoherent) ||
           (vrd_board_jit_has_cache_timing(b) &&
            (b->fabric.i_line_shift < 2u || b->fabric.i_line_shift > 6u ||
             data_shift < 2u || data_shift > 6u ||
             (!b->dynarec_paced_block_dma &&
              (b->fabric.i_line_shift != 5u || data_shift != 4u))));
}

#endif
