/* SPDX-License-Identifier: GPL-2.0-or-later
 * Fine-grained 256-byte page SMC tracker, exact range invalidator,
 * and adaptive SMC heat tuning.
 */
#ifndef VRD_SMC_H
#define VRD_SMC_H

#include "vrd_types.h"

#define VRD_SMC_HOT_THRESHOLD 4u /* writes to code page before switching to hot-SMC mode */

struct vrd_block;

typedef struct vrd_smc_state {
    uint8_t *page_count;                    /* 4 KiB-aligned 65536B table (1B per 256B page) */
    uint16_t page_heat[VRD_SMC_NUM_PAGES];  /* SMC write frequency per page for adaptive tuning */
    uint8_t  page_hot[VRD_SMC_NUM_PAGES];   /* 1 = hot SMC page (skip chaining, small blocks) */
    uint32_t min_addr;                      /* inclusive lower bound of compiled VRAM code */
    uint32_t max_addr;                      /* exclusive upper bound of compiled VRAM code */
    uint64_t total_writes_checked;
    uint64_t exact_invalidations;
    uint64_t false_sharing_skips;           /* same 256B page hit, but outside block's byte range */
    uint64_t hot_pages_promoted;
} vrd_smc_state;

bool vrd_smc_init(vrd_smc_state *smc);
void vrd_smc_destroy(vrd_smc_state *smc);
void vrd_smc_clear_counts(vrd_smc_state *smc);
void vrd_smc_register_block(vrd_smc_state *smc, uint32_t start_pc, uint32_t end_pc);
void vrd_smc_unregister_block(vrd_smc_state *smc, uint32_t start_pc, uint32_t end_pc);
bool vrd_smc_page_is_hot(const vrd_smc_state *smc, uint32_t pc);

#endif
