/* SPDX-License-Identifier: GPL-2.0-or-later
 * 256-byte page SMC tracker and adaptive heat promotion.
 * page_count is allocated 4 KiB page-aligned for zero-copy Unicorn ARM64 mapping.
 */
#include "vrd_smc.h"
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

bool vrd_smc_init(vrd_smc_state *smc) {
    memset(smc, 0, sizeof(*smc));
#ifdef _WIN32
    smc->page_count = (uint8_t *)VirtualAlloc(NULL, VRD_SMC_NUM_PAGES,
                                              MEM_COMMIT | MEM_RESERVE,
                                              PAGE_READWRITE);
#else
    if (posix_memalign((void **)&smc->page_count, 4096u, VRD_SMC_NUM_PAGES) != 0)
        smc->page_count = NULL;
    else
        memset(smc->page_count, 0, VRD_SMC_NUM_PAGES);
#endif
    return smc->page_count != NULL;
}

void vrd_smc_destroy(vrd_smc_state *smc) {
    if (smc->page_count) {
#ifdef _WIN32
        VirtualFree(smc->page_count, 0, MEM_RELEASE);
#else
        free(smc->page_count);
#endif
        smc->page_count = NULL;
    }
}

void vrd_smc_clear_counts(vrd_smc_state *smc) {
    if (smc->page_count)
        memset(smc->page_count, 0, VRD_SMC_NUM_PAGES);
    smc->min_addr = 0u;
    smc->max_addr = 0u;
}

void vrd_smc_register_block(vrd_smc_state *smc, uint32_t start_pc, uint32_t end_pc) {
    if (!smc->page_count || start_pc >= VRD_LOCAL_MAX || end_pc <= start_pc)
        return;
    uint32_t clamped_end = (end_pc > VRD_LOCAL_MAX) ? VRD_LOCAL_MAX : end_pc;
    if (smc->min_addr >= smc->max_addr) {
        smc->min_addr = start_pc;
        smc->max_addr = clamped_end;
    } else {
        if (start_pc < smc->min_addr)
            smc->min_addr = start_pc;
        if (clamped_end > smc->max_addr)
            smc->max_addr = clamped_end;
    }
    uint32_t first_page  = start_pc >> VRD_SMC_PAGE_SHIFT;
    uint32_t last_page   = (clamped_end - 1u) >> VRD_SMC_PAGE_SHIFT;
    for (uint32_t p = first_page; p <= last_page && p < VRD_SMC_NUM_PAGES; ++p) {
        /* UINT8_MAX is the sticky saturated state: once more than 255 live
         * blocks share a page, exact ownership is unknowable in this byte. */
        if (smc->page_count[p] < UINT8_MAX)
            smc->page_count[p]++;
    }
}

void vrd_smc_unregister_block(vrd_smc_state *smc, uint32_t start_pc, uint32_t end_pc) {
    if (!smc->page_count || start_pc >= VRD_LOCAL_MAX || end_pc <= start_pc)
        return;
    uint32_t clamped_end = (end_pc > VRD_LOCAL_MAX) ? VRD_LOCAL_MAX : end_pc;
    uint32_t first_page  = start_pc >> VRD_SMC_PAGE_SHIFT;
    uint32_t last_page   = (clamped_end - 1u) >> VRD_SMC_PAGE_SHIFT;
    for (uint32_t p = first_page; p <= last_page && p < VRD_SMC_NUM_PAGES; ++p) {
        /* Saturation may represent more than 255 registrations. Keep the
         * page watched until the next cache flush rather than dropping it
         * while live blocks can still depend on it. */
        if (smc->page_count[p] > 0u && smc->page_count[p] < UINT8_MAX)
            smc->page_count[p]--;
    }
}

bool vrd_smc_page_is_hot(const vrd_smc_state *smc, uint32_t pc) {
    if (pc >= VRD_LOCAL_MAX)
        return false;
    return smc->page_hot[pc >> VRD_SMC_PAGE_SHIFT] != 0u;
}
