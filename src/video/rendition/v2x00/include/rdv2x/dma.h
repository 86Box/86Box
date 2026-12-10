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
    /* Optional plain-memory read returning a contiguous prefix of whole
     * aligned words. Stop before any address that needs a bus handler. */
    unsigned (*read_dwords)(void *user, uint32_t phys, uint32_t *out, unsigned count);
    bool allow_unaligned_payload;
    bool allow_zero_terminator;
} rdv_host_bus;
typedef struct rdv_dma {
    bool busy, done, faulted, descriptor_loaded;
    uint32_t command_ptr, data_address, words_left;
    uint8_t swap;
    uint64_t words_transferred, descriptors_consumed;
    rdv_result error;
} rdv_dma;
static inline uint32_t rdv_dma_command_status(const rdv_dma *d) {
    return d->command_ptr | (d->busy ? 1u : 0u);
}
void rdv_dma_reset(rdv_dma *d);
rdv_result rdv_dma_start(rdv_dma *d, uint32_t phys);
rdv_result rdv_dma_step(rdv_dma *d, const rdv_host_bus *host, rdv_fifo *input);
/* For consumers that own their FIFO, a loaded descriptor plus RDV_OK means
 * one word was written to the reserved slot. A null slot signals a full FIFO. */
rdv_result rdv_dma_step_to_slot(rdv_dma *d, const rdv_host_bus *host, uint32_t *slot);
unsigned rdv_dma_read_burst(rdv_dma *d, const rdv_host_bus *host, uint32_t *slots, unsigned count);
uint32_t rdv_dma_swap_word(uint32_t v, unsigned mode);
#endif
