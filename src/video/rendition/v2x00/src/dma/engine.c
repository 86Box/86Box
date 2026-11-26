/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-018: V2200 spec §6 p50. Hardware behavior documented;
 * cycle scheduling only F1 until hardware measurements (RDV-EVID-019).
 */
#include "rdv2x/dma.h"
#include <string.h>
void rdv_dma_reset(rdv_dma *d) {
    memset(d, 0, sizeof(*d));
}
rdv_result rdv_dma_start(rdv_dma *d, uint32_t ptr) {
    if (!d)
        return RDV_ERR_CONFIG;
    rdv_dma_reset(d);
    if (ptr == 0) {
        d->done = true;
        return RDV_OK;
    }
    if ((ptr & 7u) != 0) {
        d->faulted = true;
        d->error = RDV_ERR_ALIGNMENT;
        return d->error;
    }
    d->busy = true;
    d->command_ptr = ptr;
    return RDV_OK;
}
uint32_t rdv_dma_swap_word(uint32_t v, unsigned mode) {
    switch (mode & 3u) {
    case 1:
        return ((v & 0xff000000u) >> 24) | ((v & 0x00ff0000u) >> 8) | ((v & 0x0000ff00u) << 8) |
               ((v & 0x000000ffu) << 24);
    case 2:
        return ((v & 0xff00ff00u) >> 8) | ((v & 0x00ff00ffu) << 8);
    case 3:
        return (v >> 16) | (v << 16);
    default:
        return v;
    }
}
static rdv_result dma_error(rdv_dma *d, rdv_result error) {
    d->error = error;
    d->busy = false;
    d->faulted = true;
    d->done = false;
    return error;
}
static inline rdv_result read_payload(const rdv_host_bus *host, uint32_t address, uint32_t *out) {
#ifdef RDV2X_ALLOW_UNALIGNED_DMA
    const unsigned shift = (address & 3u) * 8u;
    if (shift) {
        uint32_t low, high;
        if (address > UINT32_MAX - 3u)
            return RDV_ERR_MEMORY;
        const uint32_t aligned = address & ~3u;
        rdv_result rc = host->read_dword(host->user, aligned, &low);
        if (rc != RDV_OK)
            return rc;
        rc = host->read_dword(host->user, aligned + 4u, &high);
        if (rc != RDV_OK)
            return rc;
        /* Assemble the requested bytes before applying DMALength's swap. */
        *out = (low >> shift) | (high << (32u - shift));
        return RDV_OK;
    }
#endif
    return host->read_dword(host->user, address, out);
}

static void retire_payload(rdv_dma *d, unsigned count) {
    d->words_transferred += count;
    d->data_address += 4u * count;
    d->words_left -= count;
    if (!d->words_left) {
        d->descriptor_loaded = false;
        d->command_ptr += 8u;
    }
}

#ifdef RDV2X_ALLOW_UNALIGNED_DMA
static unsigned read_unaligned_burst(const rdv_host_bus *host, uint32_t address,
                                     uint32_t *slots, unsigned count) {
    /* A contiguous RAM prefix can serve every overlapping pair once.
     * Leave a word that straddles the end of the prefix to read_payload(),
     * which performs the two bus accesses in order. */
    uint32_t aligned[RDV_INPUT_FIFO_DEPTH + 1u];
    if (count > RDV_INPUT_FIFO_DEPTH)
        count = RDV_INPUT_FIFO_DEPTH;
    if (!count)
        return 0u;
    const unsigned copied = host->read_dwords(host->user, address & ~3u, aligned, count + 1u);
    if (copied < 2u)
        return 0u;
    const unsigned shift = (address & 3u) * 8u;
    const unsigned words = copied - 1u;
    for (unsigned i = 0u; i < words; ++i)
        slots[i] = (aligned[i] >> shift) | (aligned[i + 1u] << (32u - shift));
    return words;
}
#endif

unsigned rdv_dma_read_burst(rdv_dma *d, const rdv_host_bus *host, uint32_t *slots, unsigned count) {
    if (!d->busy || d->faulted || !d->descriptor_loaded ||
        !host->read_dwords || !host->bus_master_enabled || !count)
        return 0u;
    const bool aligned = (d->data_address & 3u) == 0u;
#ifndef RDV2X_ALLOW_UNALIGNED_DMA
    if (!aligned)
        return 0u;
#endif
    /* Unaligned words also need the next aligned word to exist. */
    const unsigned to_wrap = ((UINT32_MAX - d->data_address) >> 2u) + aligned;
    if (count > to_wrap)
        count = to_wrap;
    if (count > d->words_left)
        count = d->words_left;
    const unsigned copied =
#ifdef RDV2X_ALLOW_UNALIGNED_DMA
        !aligned ? read_unaligned_burst(host, d->data_address, slots, count) :
#endif
        host->read_dwords(host->user, d->data_address, slots, count);
    if (!copied)
        return 0u;
    if (d->swap)
        for (unsigned i = 0u; i < copied; ++i)
            slots[i] = rdv_dma_swap_word(slots[i], d->swap);
    retire_payload(d, copied);
    return copied;
}

static inline rdv_result dma_step(rdv_dma *d, const rdv_host_bus *host, rdv_fifo *input,
                                  uint32_t *slot) {
    uint32_t address, length, value;
    rdv_result rc;
    if (!d || !host)
        return RDV_ERR_CONFIG;
    if (d->faulted)
        return d->error;
    if (!d->busy)
        return d->done ? RDV_HALT : RDV_ERR_CONFIG;
    if (!host->read_dword || !host->bus_master_enabled)
        return dma_error(d, RDV_ERR_CONFIG);
    if (!d->descriptor_loaded) {
        if ((d->command_ptr & 7u) != 0 || (d->command_ptr & 0x3fffu) > 0x3ff8u)
            return dma_error(d, RDV_ERR_ALIGNMENT);
        rc = host->read_dword(host->user, d->command_ptr, &address);
        if (rc != RDV_OK)
            return dma_error(d, rc);
        rc = host->read_dword(host->user, d->command_ptr + 4u, &length);
        if (rc != RDV_OK)
            return dma_error(d, rc);
        d->descriptors_consumed++;
        if (address == 0u) {
            /* Terminate cleanly on both {0, 0x80000000} (V2200 §6) and
             * {0, 0} (Speedy3D/V1000 DMA list terminator). */
            d->busy = false;
            d->done = true;
            return RDV_HALT;
        }
        if (length & 0x80000000u) {
            if (address & 7u)
                return dma_error(d, RDV_ERR_ALIGNMENT);
            d->command_ptr = address;
            return RDV_OK;
        }
        d->data_address = address;
        d->words_left = (length >> 2) & 0x003fffffu;
        d->swap = (uint8_t)(length & 3u);
#ifndef RDV2X_ALLOW_UNALIGNED_DMA
        if (d->data_address & 3u)
            return dma_error(d, RDV_ERR_ALIGNMENT);
#endif
        d->descriptor_loaded = true;
        if (!d->words_left) {
            d->descriptor_loaded = false;
            d->command_ptr += 8u;
        }
        return RDV_OK;
    }
    if (input ? input->size >= input->limit : slot == NULL)
        return RDV_STALL_INPUT;
    rc = read_payload(host, d->data_address, &value);
    if (rc != RDV_OK)
        return dma_error(d, rc);
    value = rdv_dma_swap_word(value, d->swap);
    if (input) {
        if (!rdv_fifo_push(input, value))
            return RDV_STALL_INPUT;
    } else {
        *slot = value;
    }
    retire_payload(d, 1u);
    return RDV_OK;
}

rdv_result rdv_dma_step(rdv_dma *d, const rdv_host_bus *host, rdv_fifo *input) {
    return input ? dma_step(d, host, input, NULL) : RDV_ERR_CONFIG;
}

rdv_result rdv_dma_step_to_slot(rdv_dma *d, const rdv_host_bus *host, uint32_t *slot) {
    return dma_step(d, host, NULL, slot);
}
