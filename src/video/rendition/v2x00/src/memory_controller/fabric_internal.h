/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-044..051: internal inline cache-hit fast paths for rdv_fabric.
 * Strictly bit-identical to rdv_fabric_timing() and cached_read().
 */
#ifndef RDV_FABRIC_INTERNAL_H
#define RDV_FABRIC_INTERNAL_H
#include "rdv2x/memory_fabric.h"
#include "rdv2x/risc.h"
#include <string.h>

void rdv_fabric_sync_icache(rdv_fabric *f, bool enabled);

rdv_result rdv_fabric_cached_read(void *user, uint32_t address, unsigned bytes, bool instruction,
                                  uint32_t *out, bool *handled);

static inline uint32_t rdv_fabric_bswap32(const uint8_t *p) {
#if defined(__GNUC__) || defined(__clang__)
    uint32_t w;
    memcpy(&w, p, sizeof(w));
    return __builtin_bswap32(w);
#else
    return ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) | ((uint32_t)p[2] << 8u) | p[3];
#endif
}

static inline uint32_t rdv_fabric_bswap16(const uint8_t *p) {
#if defined(__GNUC__) || defined(__clang__)
    uint16_t w;
    memcpy(&w, p, sizeof(w));
    return (uint32_t)__builtin_bswap16(w);
#else
    return ((uint32_t)p[0] << 8u) | p[1];
#endif
}

static inline bool rdv_fabric_icache_timing_fast(rdv_fabric *f, uint32_t address, uint64_t cycle,
                                                 uint32_t *extra) {
    if (!f || !f->ready || (address & 3u) != 0u || address > 0x00fffffcu ||
        !f->icache_active_last || !f->bound_risc || (f->bound_risc->flag & 8u) ||
        cycle > UINT64_MAX / 64u)
        return false;
    if (f->memctl_configured &&
        ((f->memdiag & (1u << 6u)) || ((f->memctl & (1u << 14u)) && !f->video_blank)))
        return false;
    {
        const uint32_t line = address >> f->i_line_shift;
        rdv_fabric_line *entry = &f->i_line[line & (f->cfg.i_sets - 1u)];
        if (!entry->valid || entry->tag != line)
            return false;
        if (entry->ready_sclk > cycle) {
            const uint64_t wait = entry->ready_sclk - cycle;
            if (wait > 1000000u)
                return false;
            f->stats.requests[RDV_MASTER_RISC_I]++;
            f->stats.i_hits++;
            f->stats.merged_misses++;
            *extra = (uint32_t)wait;
            return true;
        }
        if (f->cfg.hit_cycles > 1000000u)
            return false;
        f->stats.requests[RDV_MASTER_RISC_I]++;
        f->stats.i_hits++;
        *extra = f->cfg.hit_cycles;
        return true;
    }
}

static inline bool rdv_fabric_icache_fetch_fast(rdv_fabric *f, uint32_t address, uint32_t *out) {
    if (!f || !f->attached || f->attached->read_observer != rdv_fabric_cached_read ||
        f->attached->read_observer_user != f || (address & 3u) != 0u || address > 0x00fffffcu ||
        !f->bound_risc || (f->bound_risc->flag & 8u))
        return false;
    {
        const uint32_t line = address >> f->i_line_shift;
        const uint32_t offset = address & f->i_line_mask;
        rdv_fabric_line *entry = &f->i_line[line & (f->cfg.i_sets - 1u)];
        if (!entry->valid || entry->tag != line || !entry->payload_valid ||
            entry->ready_sclk > f->bound_risc->cycles || offset + 4u > f->i_line_mask + 1u)
            return false;
        *out = rdv_fabric_bswap32(entry->payload + offset);
        return true;
    }
}

static inline bool rdv_fabric_dcache_timing_fast(rdv_fabric *f, uint32_t address, unsigned bytes,
                                                 uint64_t cycle, uint32_t *extra) {
    if (!f || !f->ready || !bytes || bytes > 4u || (address & (bytes - 1u)) != 0u ||
        address > 0x00fffffcu || cycle > UINT64_MAX / 64u)
        return false;
    if (f->memctl_configured &&
        ((f->memdiag & (1u << 3u)) || ((f->memctl & (1u << 14u)) && !f->video_blank)))
        return false;
    {
        const uint32_t line = address >> f->line_shift;
        rdv_fabric_line *entry = &f->d_line[line & (f->cfg.d_sets - 1u)];
        if (f->cfg.shared_line_bytes) {
            if (!f->shared_line.valid || f->shared_line.tag != line)
                return false;
            if (f->shared_line.ready_sclk > cycle) {
                const uint64_t ready = f->shared_line.ready_sclk;
                const uint64_t wait = ready - cycle;
                if (wait > 1000000u)
                    return false;
                f->stats.requests[RDV_MASTER_RISC_D]++;
                f->stats.shared_hits++;
                f->stats.merged_misses++;
                if (!entry->valid || entry->tag != line)
                    entry->payload_valid = false;
                entry->tag = line;
                entry->ready_sclk = ready;
                entry->valid = true;
                *extra = (uint32_t)wait;
                return true;
            }
            if (f->cfg.hit_cycles > 1000000u)
                return false;
            f->stats.requests[RDV_MASTER_RISC_D]++;
            f->stats.shared_hits++;
            if (!entry->valid || entry->tag != line)
                entry->payload_valid = false;
            entry->tag = line;
            entry->ready_sclk = cycle + f->cfg.hit_cycles;
            entry->valid = true;
            *extra = f->cfg.hit_cycles;
            return true;
        }
        if (!entry->valid || entry->tag != line)
            return false;
        if (entry->ready_sclk > cycle) {
            const uint64_t wait = entry->ready_sclk - cycle;
            if (wait > 1000000u)
                return false;
            f->stats.requests[RDV_MASTER_RISC_D]++;
            f->stats.d_hits++;
            f->stats.merged_misses++;
            *extra = (uint32_t)wait;
            return true;
        }
        if (f->cfg.hit_cycles > 1000000u)
            return false;
        f->stats.requests[RDV_MASTER_RISC_D]++;
        f->stats.d_hits++;
        *extra = f->cfg.hit_cycles;
        return true;
    }
}

static inline bool rdv_fabric_dcache_read_fast(rdv_fabric *f, uint32_t address, unsigned bytes,
                                               uint32_t *out) {
    if (!f || !f->attached || f->attached->read_observer != rdv_fabric_cached_read ||
        f->attached->read_observer_user != f || !bytes || bytes > 4u ||
        (address & (bytes - 1u)) != 0u || address > 0x00fffffcu || !f->bound_risc)
        return false;
    {
        const uint32_t line = address >> f->line_shift;
        const uint32_t offset = address & f->line_mask;
        rdv_fabric_line *entry = &f->d_line[line & (f->cfg.d_sets - 1u)];
        if (!entry->valid || entry->tag != line || !entry->payload_valid ||
            entry->ready_sclk > f->bound_risc->cycles || offset + bytes > f->cfg.line_bytes)
            return false;
        if (bytes == 4u)
            *out = rdv_fabric_bswap32(entry->payload + offset);
        else if (bytes == 2u)
            *out = rdv_fabric_bswap16(entry->payload + offset);
        else
            *out = entry->payload[offset];
        return true;
    }
}
#endif
