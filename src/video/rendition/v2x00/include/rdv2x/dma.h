/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-018: V2200 spec §6 p50, DMA descriptor layout and swaps.
 * One bounded action per clock; no fake completion on host-bus failure.
 */
#ifndef RDV2X_DMA_H
#define RDV2X_DMA_H
#include "fifo.h"
typedef struct rdv_host_bus {
    void *user;
    rdv_result (*read_dword)(void *user, uint32_t phys, uint32_t *out);
    bool bus_master_enabled;
} rdv_host_bus;
typedef struct rdv_dma {
    bool busy, done, faulted, descriptor_loaded;
    uint32_t command_ptr, data_address, words_left;
    uint8_t swap;
    uint64_t words_transferred, descriptors_consumed;
    rdv_result error;
} rdv_dma;
void rdv_dma_reset(rdv_dma *d);
rdv_result rdv_dma_start(rdv_dma *d, uint32_t phys);
rdv_result rdv_dma_step(rdv_dma *d, const rdv_host_bus *host, rdv_fifo *input);
uint32_t rdv_dma_swap_word(uint32_t v, unsigned mode);
#endif
