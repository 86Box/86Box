/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-044 RDV-EVID-045 RDV-EVID-046 RDV-EVID-047 RDV-EVID-048 RDV-EVID-049: deterministic,
 * calibrated-by-caller memory scheduler. RDV-EVID-051: cache-byte snapshots and write
 * invalidation. I-cache geometry is independently selectable from data/PCI geometry.
 */
#include "fabric_internal.h"
#include "rdv2x/memory_fabric.h"
#include "rdv2x/risc.h"
#include <limits.h>
#include <string.h>

static bool power2(unsigned n) {
    return n && !(n & (n - 1u));
}
static uint64_t max64(uint64_t a, uint64_t b) {
    return a > b ? a : b;
}
static bool plus(uint64_t a, uint64_t b, uint64_t *out) {
    if (UINT64_MAX - a < b)
        return false;
    *out = a + b;
    return true;
}
/* Split the product when the clocks are large coprime Hz values. Each
 * remainder product fits in 64 bits for 32-bit clock components. */
static bool scale_clock_wide(uint64_t value, unsigned num, unsigned den, bool ceil,
                             uint64_t *out) {
    const uint64_t whole = value / den;
    const uint64_t partial = (value % den) * num;
    if (whole > UINT64_MAX / num)
        return false;
    return plus(whole * num, partial / den + (ceil && partial % den), out);
}
static inline bool sclk_to_mclk(const rdv_fabric_profile *p, uint64_t cycle, uint64_t *out) {
    const unsigned num = p->mclk_numerator, den = p->mclk_denominator;
    if (num == den) {
        *out = cycle;
        return true;
    }
    if (cycle > UINT64_MAX / num)
        return scale_clock_wide(cycle, num, den, false, out);
    if (den == 1u)
        *out = cycle * num;
    else if (den == 2u)
        *out = (cycle * num) >> 1u;
    else if (den == 3u)
        *out = (cycle * num) / 3u;
    else if (den == 4u)
        *out = (cycle * num) >> 2u;
    else
        *out = (cycle * num) / den;
    return true;
}
static inline bool mclk_to_sclk(const rdv_fabric_profile *p, uint64_t clock, uint64_t *out) {
    const unsigned num = p->mclk_numerator, den = p->mclk_denominator;
    uint64_t n;
    if (num == den) {
        *out = clock;
        return true;
    }
    if (clock > (UINT64_MAX - num + 1u) / den)
        return scale_clock_wide(clock, den, num, true, out);
    n = clock * den + (num - 1u);
    if (num == 1u)
        *out = n;
    else if (num == 2u)
        *out = n >> 1u;
    else if (num == 3u)
        *out = n / 3u;
    else if (num == 4u)
        *out = n >> 2u;
    else
        *out = n / num;
    return true;
}

static void invalidate_lines(rdv_fabric_line *lines, unsigned sets) {
    for (unsigned k = 0u; k < sets; ++k) {
        lines[k].valid = false;
        lines[k].payload_valid = false;
    }
}

static unsigned line_shift(unsigned bytes) {
    return bytes == 8u ? 3u : bytes == 16u ? 4u : bytes == 32u ? 5u : 6u;
}

rdv_result rdv_fabric_init(rdv_fabric *f, const rdv_fabric_profile *p) {
    if (!f || !p)
        return RDV_ERR_CONFIG;
    const unsigned i_bytes = p->i_line_bytes ? p->i_line_bytes : p->line_bytes;
    const unsigned d_bytes = p->d_line_bytes ? p->d_line_bytes : p->line_bytes;
    if (!power2(i_bytes) || i_bytes < 8u || i_bytes > 64u ||
        !power2(d_bytes) || d_bytes < 8u || d_bytes > 64u ||
        !power2(p->line_bytes) || p->line_bytes < 8 || p->line_bytes > 64 ||
        (p->shared_line_bytes && (p->shared_line_bytes != p->line_bytes ||
                                  (p->shared_line_bytes != 8 && p->shared_line_bytes != 16))) ||
        (p->i_sets && !power2(p->i_sets)) || p->i_sets > RDV_FABRIC_MAX_SETS ||
        (p->d_sets && !power2(p->d_sets)) ||
        p->d_sets > RDV_FABRIC_MAX_SETS || !power2(p->banks) || p->banks > RDV_FABRIC_MAX_BANKS ||
        p->bank_bit >= 29u || p->row_bit >= 32u || !p->mclk_numerator ||
        !p->mclk_denominator || !p->row_hit_mclks ||
        !p->row_miss_mclks || !p->burst_mclks || p->row_hit_mclks > 100000u ||
        p->row_miss_mclks > 100000u || p->precharge_mclks > 100000u || p->burst_mclks > 100000u ||
        p->refresh_duration_mclks > 100000u || p->i_refill_mclks > 100000u ||
        p->i_bypass_mclks > 100000u || p->d_read_miss_mclks > 100000u ||
        p->d_read_bypass_mclks > 100000u ||
        (p->refresh_duration_mclks && !p->refresh_interval_mclks) ||
        (p->pixel_burst_bytes && (p->pixel_burst_bytes < 8u || p->pixel_burst_bytes > 256u ||
                                !power2(p->pixel_burst_bytes))))
        return RDV_ERR_CONFIG;
    memset(f, 0, sizeof(*f));
    f->cfg = *p;
    f->line_shift = line_shift(p->line_bytes);
    f->line_mask = p->line_bytes - 1u;
    f->i_line_shift = line_shift(i_bytes);
    f->i_line_mask = i_bytes - 1u;
    f->d_line_shift = line_shift(d_bytes);
    /* Spec §3.2: ICacheOff is set at reset. Without a bound CPU,
     * the caller must explicitly enable I-cache to model it. */
    f->icache_enabled = false;
    f->icache_active_last = false;
    f->next_refresh = p->refresh_interval_mclks;
    f->ready = true;
    f->video_blank = true;
    f->host_word_cycles = 1u;
    return RDV_OK;
}

void rdv_fabric_invalidate_all(rdv_fabric *f) {
    if (!f || !f->ready)
        return;
    invalidate_lines(f->i_line, f->cfg.i_sets);
    invalidate_lines(f->d_line, f->cfg.d_sets);
    f->shared_line.valid = false;
    f->shared_line.payload_valid = false;
    f->stats.invalidations++;
}

static inline void invalidate_range(rdv_fabric_line *lines, unsigned sets, unsigned shift,
                                    uint32_t address, unsigned bytes) {
    if (!sets)
        return;
    const uint64_t first = (uint64_t)address >> shift;
    const uint64_t last = ((uint64_t)address + bytes - 1u) >> shift;
    if (first == last) {
        rdv_fabric_line *entry = &lines[first & (sets - 1u)];
        if (entry->valid && entry->tag == first) {
            entry->valid = false;
            entry->payload_valid = false;
        }
        return;
    }
    if (last - first >= sets) {
        for (unsigned i = 0u; i < sets; ++i) {
            rdv_fabric_line *entry = &lines[i];
            if (entry->valid && entry->tag >= first && entry->tag <= last) {
                entry->valid = false;
                entry->payload_valid = false;
            }
        }
        return;
    }
    for (uint64_t tag = first; tag <= last; ++tag) {
        rdv_fabric_line *entry = &lines[tag & (sets - 1u)];
        if (entry->valid && entry->tag == tag) {
            entry->valid = false;
            entry->payload_valid = false;
        }
    }
}

static inline void invalidate_local(rdv_fabric *f, uint32_t address, unsigned bytes,
                                    bool invalidate_instruction) {
    if (!f || !f->ready || !bytes)
        return;
    if (invalidate_instruction)
        invalidate_range(f->i_line, f->cfg.i_sets, f->i_line_shift, address, bytes);
    invalidate_range(f->d_line, f->cfg.d_sets, f->d_line_shift, address, bytes);
    if (f->cfg.shared_line_bytes && f->shared_line.valid)
        invalidate_range(&f->shared_line, 1u, f->line_shift, address, bytes);
    f->stats.invalidations++;
}

void rdv_fabric_invalidate(rdv_fabric *f, uint32_t address, unsigned bytes) {
    invalidate_local(f, address, bytes, true);
}

void rdv_fabric_local_written(rdv_fabric *f, uint32_t address, unsigned bytes) {
    if (f)
        invalidate_local(f, address, bytes, !f->cfg.icache_noncoherent);
}

/* Data-backed direct-mapped cache. Tags are issued by the existing clock
 * scheduler, but payloads are acquired at actual memory consumption, after
 * pending transactions have completed. The profile controls instruction write snooping. */
rdv_result rdv_fabric_cached_read(void *user, uint32_t address, unsigned bytes, bool instruction,
                                  uint32_t *out, bool *handled) {
    rdv_fabric *f = (rdv_fabric *)user;
    rdv_fabric_line *entry;
    unsigned sets;
    uint32_t tag;
    uint32_t offset;
    uint64_t base;
    if (!f || !handled || !out || !f->attached || bytes == 0u || bytes > 4u)
        return RDV_ERR_CONFIG;
    *handled = false;
    if (instruction) {
        bool enabled = f->bound_risc ? !(f->bound_risc->flag & 8u) : f->icache_enabled;
        if (!enabled)
            return RDV_OK;
        entry = f->i_line;
        sets = f->cfg.i_sets;
    } else if (f->cfg.shared_line_bytes) {
        entry = &f->shared_line;
        sets = 1u;
    } else {
        entry = f->d_line;
        sets = f->cfg.d_sets;
    }
    if (!sets)
        return RDV_OK;
    const unsigned shift = instruction ? f->i_line_shift : rdv_fabric_data_shift(f);
    const unsigned line_bytes = 1u << shift;
    const uint32_t mask = line_bytes - 1u;
    tag = address >> shift;
    offset = address & mask;
    if (offset + bytes > line_bytes)
        return RDV_OK;
    entry += tag & (sets - 1u);
    if (!entry->valid || entry->tag != tag)
        return RDV_OK;
    if (f->bound_risc && entry->ready_sclk > f->bound_risc->cycles)
        return RDV_STALL_MEMORY;
    base = (uint64_t)tag << shift;
    if (base + line_bytes > f->attached->local_bytes)
        return RDV_OK;
    if (!entry->payload_valid) {
        memcpy(entry->payload, f->attached->local + base, line_bytes);
        entry->payload_valid = true;
    }
    {
        const uint8_t *p = entry->payload + offset;
        if (bytes == 4u) {
#if defined(__GNUC__) || defined(__clang__)
            uint32_t w;
            memcpy(&w, p, sizeof(w));
            *out = __builtin_bswap32(w);
#else
            *out = ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) | ((uint32_t)p[2] << 8u) |
                   p[3];
#endif
        } else if (bytes == 2u) {
#if defined(__GNUC__) || defined(__clang__)
            uint16_t w;
            memcpy(&w, p, sizeof(w));
            *out = (uint32_t)__builtin_bswap16(w);
#else
            *out = ((uint32_t)p[0] << 8u) | p[1];
#endif
        } else
            *out = p[0];
    }
    *handled = true;
    return RDV_OK;
}

static void on_write(void *user, uint32_t address, unsigned bytes) {
    rdv_fabric_local_written((rdv_fabric *)user, address, bytes);
}

rdv_result rdv_fabric_attach(rdv_fabric *f, rdv_memory *m) {
    if (!f || !f->ready || !m || f->attached || m->write_observer)
        return RDV_ERR_CONFIG;
    if (m->read_observer)
        return RDV_ERR_CONFIG;
    f->attached = m;
    m->read_observer = rdv_fabric_cached_read;
    m->read_observer_user = f;
    m->write_observer = on_write;
    m->write_observer_user = f;
    rdv_fabric_invalidate_all(f);
    return RDV_OK;
}

rdv_result rdv_fabric_bind_risc(rdv_fabric *f, rdv_risc *r) {
    if (!f || !f->ready || !r)
        return RDV_ERR_CONFIG;
    f->bound_risc = r;
    rdv_risc_bind_timing(r, f, rdv_fabric_timing);
    return RDV_OK;
}

void rdv_fabric_sync_icache(rdv_fabric *f, bool enabled) {
    if (f->icache_active_last != enabled) {
        invalidate_lines(f->i_line, f->cfg.i_sets);
        f->icache_active_last = enabled;
    }
}

void rdv_fabric_set_icache_enabled(rdv_fabric *f, bool enabled) {
    if (!f || !f->ready)
        return;
    f->icache_enabled = enabled;
    if (!f->bound_risc)
        rdv_fabric_sync_icache(f, enabled);
}

void rdv_fabric_detach(rdv_fabric *f) {
    if (!f)
        return;
    if (f->attached && f->attached->write_observer == on_write &&
        f->attached->write_observer_user == f) {
        f->attached->write_observer = NULL;
        f->attached->write_observer_user = NULL;
    }
    if (f->attached && f->attached->read_observer == rdv_fabric_cached_read &&
        f->attached->read_observer_user == f) {
        f->attached->read_observer = NULL;
        f->attached->read_observer_user = NULL;
    }
    f->attached = NULL;
    if (f->bound_risc && f->bound_risc->timing_user == f &&
        f->bound_risc->timing_callback == rdv_fabric_timing)
        rdv_risc_bind_timing((rdv_risc *)f->bound_risc, NULL, NULL);
    f->bound_risc = NULL;
}

static bool local_cacheable(uint32_t address, unsigned bytes) {
    return bytes && address <= 0x00ffffffu && (uint64_t)address + bytes <= (uint64_t)RDV_LOCAL_MAX;
}

static bool in_blank(const rdv_fabric *f, uint64_t now) {
    const rdv_fabric_scanout *s = &f->scanout;
    if (!s->line_q8)
        return f->video_blank;
    const uint64_t elapsed = now - f->scanout_origin;
    const uint64_t field_q8 = (uint64_t)s->line_q8 *
                              (s->total_lines + (s->interlace && f->scanout_even));
    if (elapsed > INT64_MAX)
        return true; /* Cursor already points to the next field during vertical blank. */
    if (elapsed >= (field_q8 >> 8u))
        return f->video_blank;
    const uint64_t line_q8 = (elapsed << 8u) % s->line_q8;
    const uint64_t active_q8 = ((uint64_t)s->refill_q8 * s->bytes) / s->fifo_bytes;
    return elapsed >= (((uint64_t)s->active_lines * s->line_q8) >> 8u) ||
           line_q8 >= active_q8;
}

/* RDV-EVID-222: accumulate the documented pending requests while refresh
 * is held. Service time and row closure are board-profile assumptions. */
static rdv_result refresh(rdv_fabric *f, uint64_t now) {
    const unsigned interval = f->cfg.refresh_interval_mclks;
    if (!interval)
        return RDV_OK;
    now = max64(now, f->bus_busy_until);
    uint64_t count = 0u, last = now;
    if (now >= f->next_refresh) {
        count = 1u + (now - f->next_refresh) / interval;
        last = now - (now - f->next_refresh) % interval;
        if (!plus(last, interval, &f->next_refresh))
            return RDV_ERR_CONFIG;
    }
    if (f->memctl & (1u << 15u)) {
        f->refresh_pending = 0u;
        return RDV_OK;
    }
    if (!count && !f->refresh_pending)
        return RDV_OK;
    if ((f->memdiag & (1u << 11u)) || ((f->memctl & (1u << 13u)) && !in_blank(f, now))) {
        const unsigned room = 32u - f->refresh_pending;
        f->refresh_pending += count < room ? (unsigned)count : room;
        return RDV_OK;
    }
    unsigned queued = f->refresh_pending;
    uint64_t begin = max64(f->bus_busy_until, last);
    if (queued) {
        begin = now;
        queued += count < 32u - queued ? (unsigned)count : 32u - queued;
    } else {
        /* Older idle refreshes have already completed. Only refreshes
         * due during a busy period need to run back-to-back. */
        queued = last > f->bus_busy_until ? 1u : count < 32u ? (unsigned)count : 32u;
    }
    if (!plus(begin, (uint64_t)queued * f->cfg.refresh_duration_mclks, &f->bus_busy_until))
        return RDV_ERR_CONFIG;
    f->stats.refresh_events += count + f->refresh_pending;
    f->refresh_pending = 0u;
    for (unsigned k = 0; k < f->cfg.banks; ++k)
        f->bank[k].row_valid = false;
    return RDV_OK;
}

static rdv_result dram_transfer(rdv_fabric *f, uint32_t address, uint64_t now,
                                unsigned transfer_mclks, uint64_t *done) {
    unsigned bank_id = (address >> f->cfg.bank_bit) & (f->cfg.banks - 1u);
    uint32_t row = address >> f->cfg.row_bit;
    rdv_fabric_bank *bank = &f->bank[bank_id];
    rdv_result rc = refresh(f, now);
    if (rc != RDV_OK)
        return rc;
    bool hit = bank->row_valid && bank->open_row == row;
    uint64_t begin = max64(now, max64(f->bus_busy_until, bank->busy_until)), finish;
    if (begin > now)
        f->stats.bus_conflicts++;
    if (bank->busy_until > now)
        f->stats.bank_conflicts++;
    f->stats.total_queued_mclks += begin - now;
    if (hit)
        f->stats.row_hits++;
    else
        f->stats.row_misses++;
    uint64_t duration =
        (uint64_t)(hit ? f->cfg.row_hit_mclks : f->cfg.row_miss_mclks) + transfer_mclks;
    if (bank->row_valid && !hit)
        duration += f->cfg.precharge_mclks;
    if (!plus(begin, duration, &finish))
        return RDV_ERR_CONFIG;
    bank->open_row = row;
    bank->row_valid = true;
    bank->busy_until = finish;
    f->bus_busy_until = finish;
    *done = finish;
    return RDV_OK;
}

static void next_refill(rdv_fabric *f) {
    const rdv_fabric_scanout *s = &f->scanout;
    if (f->scanout_line >= s->active_lines) {
        const unsigned lines = s->total_lines + (s->interlace && f->scanout_even);
        f->scanout_origin += ((uint64_t)lines * s->line_q8) >> 8u;
        f->scanout_line = 0u;
        if (s->alternate)
            f->scanout_even = !f->scanout_even;
    }
    uint64_t offset_q8 = (uint64_t)f->scanout_line * s->line_q8;
    if (f->scanout_offset)
        offset_q8 += (uint64_t)(f->scanout_offset / s->fifo_bytes) * s->refill_q8 - s->refill_q8 / 2u;
    f->scanout_next = f->scanout_origin + (offset_q8 >> 8u);
}

/* RDV-EVID-220: start each row with one refill and request subsequent
 * refills half a FIFO before consumption. An already-issued DRAM burst
 * finishes first. Expired scanout work is discarded after an idle gap. */
static rdv_result service_scanout(rdv_fabric *f, uint64_t now) {
    const rdv_fabric_scanout *s = &f->scanout;
    if (!s->line_q8 || f->scanout_next > max64(now, f->bus_busy_until))
        return RDV_OK;
    const uint64_t horizon = max64(now, f->bus_busy_until);
    const uint64_t line_clocks = (s->line_q8 + 255u) >> 8u;
    if (horizon - f->scanout_next > 2u * line_clocks) {
        const unsigned fields = s->alternate ? 2u : 1u;
        const uint64_t frame_clocks = ((uint64_t)s->line_q8 * s->total_lines >> 8u) * fields +
                                     (s->interlace ? ((uint64_t)s->line_q8 *
                                                      (s->total_lines + 1u) >> 8u) -
                                                      ((uint64_t)s->line_q8 * s->total_lines >> 8u)
                                                   : 0u);
        const uint64_t recent = horizon - line_clocks;
        const uint64_t frames = (recent - f->scanout_origin) / frame_clocks;
        f->scanout_origin += frames * frame_clocks;
        const uint64_t line = ((recent - f->scanout_origin) << 8u) / s->line_q8;
        const unsigned lines = s->total_lines + (s->interlace && f->scanout_even);
        f->scanout_line = line < lines ? (unsigned)line : lines;
        if (s->line_double)
            f->scanout_line = (f->scanout_line + 1u) & ~1u;
        f->scanout_offset = 0u;
        next_refill(f);
    }
    while (f->scanout_next <= horizon) {
        const uint64_t request = f->scanout_next;
        const unsigned remaining = s->bytes - f->scanout_offset;
        const unsigned bytes = remaining < s->fifo_bytes ? remaining : s->fifo_bytes;
        const unsigned row = s->line_double ? f->scanout_line / 2u : f->scanout_line;
        const uint32_t base = f->scanout_even || !s->alternate ? s->base_a : s->base_b;
        const uint32_t address = (base + row * s->pitch + f->scanout_offset) & s->address_mask;
        f->scanout_offset += bytes;
        if (f->scanout_offset == s->bytes) {
            f->scanout_offset = 0u;
            f->scanout_line += s->line_double ? 2u : 1u;
        }
        /* A missed refill deadline cannot create an unbounded queue. */
        const uint64_t refill_clocks = (s->refill_q8 + 255u) >> 8u;
        if (!(f->memdiag & (1u << 1u)) &&
            max64(f->bus_busy_until, request) - request <= refill_clocks) {
            uint64_t done;
            rdv_result rc = dram_transfer(f, address, request, ((address & 7u) + bytes + 7u) / 8u,
                                          &done);
            if (rc != RDV_OK)
                return rc;
            f->stats.requests[RDV_MASTER_SCANOUT]++;
        }
        next_refill(f);
    }
    return RDV_OK;
}

static rdv_result service(rdv_fabric *f, rdv_fabric_master master, uint32_t address,
                          uint64_t now, uint64_t *done) {
    if (master != RDV_MASTER_SCANOUT) {
        const rdv_result rc = service_scanout(f, now);
        if (rc != RDV_OK)
            return rc;
    }
    return dram_transfer(f, address, now, f->cfg.burst_mclks, done);
}

static rdv_result request_impl(rdv_fabric *f, rdv_fabric_master master, rdv_access_kind kind,
                               uint32_t address, unsigned bytes, uint64_t cycle,
                               uint64_t *complete_cycle) {
    uint64_t line, last, mclk = 0u, completion = cycle, end, ready;
    bool have_mclk = false;
    rdv_fabric_line *tags = NULL, *entry = NULL;
    unsigned sets = 0, shift;
    bool cacheable, use_shared;
    if (!f || !f->ready || !complete_cycle || master >= RDV_MASTER_COUNT ||
        kind > RDV_ACCESS_PREFETCH || !bytes || bytes > 256u ||
        (uint64_t)address + bytes > (uint64_t)UINT32_MAX + 1u)
        return RDV_ERR_CONFIG;
    if (f->memctl_configured) {
        unsigned block = master == RDV_MASTER_SCANOUT  ? 1u
                         : master == RDV_MASTER_RISC_I ? 6u
                         : master == RDV_MASTER_RISC_D ? 3u
                                                       : 7u;
        if ((f->memdiag & (1u << block)) ||
            ((f->memctl & (1u << 14)) && !f->video_blank && master != RDV_MASTER_SCANOUT))
            return RDV_STALL_MEMORY;
    }
    f->stats.requests[master]++;
    cacheable = local_cacheable(address, bytes);
    /* EPROM and device registers are not local DRAM. Their access costs
     * require a separate external ROM or register-bus timing model. */
    if (!cacheable) {
        f->stats.uncached_requests++;
        if (!plus(cycle, f->cfg.hit_cycles, complete_cycle))
            return RDV_ERR_CONFIG;
        return RDV_OK;
    }
    use_shared = f->cfg.shared_line_bytes &&
                 (kind == RDV_ACCESS_READ || kind == RDV_ACCESS_PREFETCH) &&
                 (master == RDV_MASTER_RISC_D || master == RDV_MASTER_PCI);
    if (use_shared) {
        /* Rev B §2.4 defines a single shared block, without a second
         * RISC-only cache to fall back to on a shared-buffer miss. */
        tags = &f->shared_line;
        sets = 1u;
    } else if (kind != RDV_ACCESS_WRITE) {
        if (kind == RDV_ACCESS_INSTRUCTION) {
            bool enabled = f->cfg.i_sets &&
                (f->bound_risc ? !(f->bound_risc->flag & (1u << 3)) : f->icache_enabled);
            rdv_fabric_sync_icache(f, enabled);
            if (enabled) {
                tags = f->i_line;
                sets = f->cfg.i_sets;
            }
        } else if (master == RDV_MASTER_RISC_D && f->cfg.d_sets) {
            tags = f->d_line;
            sets = f->cfg.d_sets;
        }
    }
    if (!tags)
        f->stats.uncached_requests++;
    shift = tags ? (kind == RDV_ACCESS_INSTRUCTION ? f->i_line_shift : rdv_fabric_data_shift(f))
                 : f->line_shift;
    last = ((uint64_t)address + bytes - 1u) >> shift;
    for (line = (uint64_t)address >> shift; line <= last; ++line) {
        const uint64_t beat = line << shift;
        entry = tags ? &tags[line & (sets - 1u)] : NULL;
        if (entry && entry->valid && entry->tag == line) {
            if (use_shared)
                f->stats.shared_hits++;
            else if (kind == RDV_ACCESS_INSTRUCTION)
                f->stats.i_hits++;
            else
                f->stats.d_hits++;
            if (entry->ready_sclk > cycle) {
                f->stats.merged_misses++;
                ready = entry->ready_sclk;
            } else if (kind == RDV_ACCESS_INSTRUCTION) {
                /* The pipeline already budgets one clock for F. */
                ready = cycle;
            } else if (!plus(cycle, f->cfg.hit_cycles, &ready)) {
                return RDV_ERR_CONFIG;
            }
            completion = max64(completion, ready);
        } else {
            if (entry) {
                if (use_shared)
                    f->stats.shared_misses++;
                else if (kind == RDV_ACCESS_INSTRUCTION)
                    f->stats.i_misses++;
                else
                    f->stats.d_misses++;
            }
            if (!have_mclk) {
                if (!sclk_to_mclk(&f->cfg, cycle, &mclk))
                    return RDV_ERR_CONFIG;
                have_mclk = true;
            }
            /* Charge each modeled memory beat needed for the cache fill. */
            uint64_t finished_mclk = mclk;
            for (uint64_t fill = beat; fill < beat + (UINT64_C(1) << shift);
                 fill += f->cfg.line_bytes) {
                if (service(f, master, (uint32_t)fill, mclk, &finished_mclk) != RDV_OK)
                    return RDV_ERR_CONFIG;
            }
            /* RUN0018 calibrates effective instruction completion cost
             * separately from DRAM service. Keep the bus available once
             * the data burst completes. */
            if (master == RDV_MASTER_RISC_I && kind == RDV_ACCESS_INSTRUCTION &&
                !plus(finished_mclk, tags ? f->cfg.i_refill_mclks : f->cfg.i_bypass_mclks,
                      &finished_mclk))
                return RDV_ERR_CONFIG;
            if (!mclk_to_sclk(&f->cfg, finished_mclk, &end))
                return RDV_ERR_CONFIG;
            const uint64_t line_ready = end;
            /* RDV-EVID-226: model the measured demand-miss penalty as a
             * RISC completion delay after the shared buffer is ready. */
            if (master == RDV_MASTER_RISC_D && kind == RDV_ACCESS_READ) {
                unsigned delay = f->cfg.d_read_miss_mclks;
                /* RDV-EVID-228: RUN0020 isolates a further demand-miss
                 * penalty when the instruction stream also bypasses cache. */
                if (f->cfg.d_read_bypass_mclks &&
                    (!f->cfg.i_sets ||
                     (f->bound_risc ? (f->bound_risc->flag & 8u) != 0u : !f->icache_enabled)))
                    delay += f->cfg.d_read_bypass_mclks;
                if (delay && (!plus(finished_mclk, delay, &finished_mclk) ||
                              !mclk_to_sclk(&f->cfg, finished_mclk, &end)))
                    return RDV_ERR_CONFIG;
            }
            completion = max64(completion, end);
            if (entry) {
                entry->valid = true;
                entry->payload_valid = false;
                entry->tag = (uint32_t)line;
                entry->ready_sclk = line_ready;
            }
        }
    }
    *complete_cycle = completion;
    return RDV_OK;
}

/* Keep the full cache snapshot off the common request's stack. */
static __attribute__((noinline)) rdv_result request_transactional(
    rdv_fabric *f, rdv_fabric_master master, rdv_access_kind kind, uint32_t address,
    unsigned bytes, uint64_t cycle, uint64_t *complete_cycle) {
    rdv_fabric candidate = *f;
    uint64_t ready;
    const rdv_result rc = request_impl(&candidate, master, kind, address, bytes, cycle, &ready);
    if (rc != RDV_OK)
        return rc;
    if (ready < cycle || ready - cycle > 1000000u)
        return RDV_ERR_CONFIG;
    *f = candidate;
    *complete_cycle = ready;
    return RDV_OK;
}

/* Requests are transactional: even a late overflow or invalid scheduler
 * response cannot reserve a bus slot, evict a line, or modify counters.
 * When overflow and the 1,000,000-cycle ceiling are provably unreachable,
 * mutate in place to avoid copying the entire cache payload array per request. */
rdv_result rdv_fabric_request(rdv_fabric *f, rdv_fabric_master master, rdv_access_kind kind,
                              uint32_t address, unsigned bytes, uint64_t cycle,
                              uint64_t *complete_cycle) {
    if (!f || !complete_cycle)
        return RDV_ERR_CONFIG;
    if (f->ready && f->cfg.mclk_numerator <= 32u && f->cfg.mclk_denominator <= 32u &&
        bytes && bytes <= f->cfg.line_bytes && cycle <= UINT64_MAX / 64u &&
        (uint64_t)address + bytes <= (uint64_t)UINT32_MAX + 1u &&
        f->bus_busy_until <= (cycle << 5u) + 5000u &&
        (!f->cfg.refresh_interval_mclks || f->next_refresh <= UINT64_MAX / 64u) &&
        (uint64_t)f->cfg.hit_cycles + f->cfg.row_hit_mclks + f->cfg.row_miss_mclks +
                f->cfg.precharge_mclks + f->cfg.burst_mclks + f->cfg.refresh_duration_mclks +
                f->cfg.i_refill_mclks + f->cfg.i_bypass_mclks + f->cfg.d_read_miss_mclks +
                f->cfg.d_read_bypass_mclks <=
            1000u)
        return request_impl(f, master, kind, address, bytes, cycle, complete_cycle);
    return request_transactional(f, master, kind, address, bytes, cycle, complete_cycle);
}

rdv_result rdv_fabric_timing(void *user, const rdv_timing_request *request,
                             uint32_t *additional_cycles) {
    rdv_fabric *f = (rdv_fabric *)user;
    rdv_fabric_master master;
    uint64_t end;
    rdv_result rc;
    if (!request || !additional_cycles)
        return RDV_ERR_CONFIG;
    /* Local cache tags and VRAM payloads both use physical offsets. */
    uint32_t address = request->address;
    const rdv_memory *mem = f ? f->attached : NULL;
    if (mem && mem->wrap_local && address >= mem->local_bytes && address < RDV_LOCAL_MAX &&
        mem->local_bytes && !(mem->local_bytes & (mem->local_bytes - 1u)))
        address &= (uint32_t)(mem->local_bytes - 1u);
    if (request->kind == RDV_ACCESS_INSTRUCTION && request->bytes == 4u &&
        rdv_fabric_icache_timing_fast(f, address, request->cycle, additional_cycles))
        return RDV_OK;
    if (request->kind == RDV_ACCESS_READ &&
        rdv_fabric_dcache_timing_fast(f, address, request->bytes, request->cycle,
                                     additional_cycles))
        return RDV_OK;
    master = request->kind == RDV_ACCESS_INSTRUCTION ? RDV_MASTER_RISC_I : RDV_MASTER_RISC_D;
    rc = rdv_fabric_request(f, master, request->kind, address, request->bytes,
                            request->cycle, &end);
    if (rc != RDV_OK)
        return rc;
    if (end < request->cycle || end - request->cycle > 1000000u)
        return RDV_ERR_CONFIG;
    *additional_cycles = (uint32_t)(end - request->cycle);
    return RDV_OK;
}

/* RDV-EVID-052: exact control-bit positions from V2200 §5.13, p44;
 * the supplied geometry and timing profile remain E1 hypotheses. */
rdv_result rdv_fabric_configure_memctl(rdv_fabric *f, uint32_t memctl, uint32_t memdiag,
                                       unsigned fitted_mb) {
    rdv_memctl_decoded decoded;
    if (!f || !f->ready || rdv_memctl_decode(memctl, memdiag, fitted_mb, &decoded) != RDV_OK)
        return RDV_ERR_CONFIG;
    f->memctl = memctl;
    f->memdiag = memdiag;
    if (memctl & (1u << 15u))
        f->refresh_pending = 0u;
    f->fitted_megabytes = fitted_mb;
    f->memctl_configured = true;
    rdv_fabric_invalidate_all(f);
    return RDV_OK;
}
void rdv_fabric_set_blank(rdv_fabric *f, bool blank) {
    if (f && f->ready)
        f->video_blank = blank;
}

void rdv_fabric_program_refresh(rdv_fabric *f, uint64_t cycle) {
    uint64_t now, first;
    if (!f || !f->ready || !f->cfg.refresh_duration_mclks)
        return;
    const unsigned period = ((f->memctl >> 16u) & 255u) * 32u + 31u;
    if (f->cfg.refresh_interval_mclks == period ||
        !sclk_to_mclk(&f->cfg, cycle, &now) || !plus(now, period, &first))
        return;
    f->cfg.refresh_interval_mclks = period;
    f->next_refresh = first;
}

void rdv_fabric_set_scanout(rdv_fabric *f, const rdv_fabric_scanout *s, uint64_t cycle,
                            unsigned line, bool even) {
    if (!f || !f->ready)
        return;
    uint64_t now;
    if (!s || s->line_q8 < 256u || s->line_q8 > UINT32_MAX - 255u ||
        !s->refill_q8 || s->refill_q8 > UINT32_MAX - 255u ||
        (s->fifo_bytes != 64u && s->fifo_bytes != 128u && s->fifo_bytes != 256u) ||
        !s->bytes || s->bytes > 16384u || !s->active_lines ||
        s->active_lines >= s->total_lines || s->total_lines > 4096u ||
        (((uint64_t)(s->bytes - 1u) / s->fifo_bytes) * s->refill_q8 >= s->line_q8) ||
        (s->interlace && !s->alternate) ||
        !sclk_to_mclk(&f->cfg, cycle, &now)) {
        f->scanout.line_q8 = 0u;
        return;
    }
    const rdv_fabric_scanout old = f->scanout;
    f->scanout = *s;
    if (old.line_q8 == s->line_q8 && old.refill_q8 == s->refill_q8 &&
        old.base_a == s->base_a && old.base_b == s->base_b && old.pitch == s->pitch &&
        old.address_mask == s->address_mask && old.bytes == s->bytes &&
        old.fifo_bytes == s->fifo_bytes && old.active_lines == s->active_lines &&
        old.total_lines == s->total_lines && old.line_double == s->line_double &&
        old.alternate == s->alternate && old.interlace == s->interlace)
        return;
    if (line >= s->total_lines + (s->interlace && even))
        line = 0u;
    f->scanout_origin = now - (((uint64_t)line * s->line_q8) >> 8u);
    f->scanout_even = even;
    f->scanout_line = s->line_double ? (line + 1u) & ~1u : line;
    f->scanout_offset = 0u;
    next_refill(f);
}

static rdv_result reserve_graphics(rdv_fabric *f, rdv_fabric_master master, uint32_t address,
                                    uint32_t wrap_mask, uint64_t bytes, uint64_t start,
                                    uint64_t *ready, bool sgram_fill) {
    uint64_t now;
    if (!f || !f->ready || !ready || master < RDV_MASTER_PIXEL || master > RDV_MASTER_TRIANGLE ||
        bytes > RDV_LOCAL_MAX || (wrap_mask & (wrap_mask + 1u)) ||
        (!wrap_mask && (uint64_t)address + bytes > (UINT64_C(1) << 32u)))
        return RDV_ERR_CONFIG;
    *ready = start;
    const unsigned burst = f->cfg.pixel_burst_bytes;
    if (!bytes || !burst)
        return RDV_OK;
    if (!sclk_to_mclk(&f->cfg, start, &now))
        return RDV_ERR_CONFIG;
    uint64_t done = now;
    const uint64_t row_bytes = UINT64_C(1) << f->cfg.row_bit;
    if (wrap_mask)
        address &= wrap_mask;
    f->stats.requests[master]++;
    f->stats.pixel_bytes += bytes;
    while (bytes) {
        const uint64_t until_row_end = row_bytes - (address & (row_bytes - 1u));
        const unsigned until_burst_end = burst - (address & (burst - 1u));
        /* O(1) fast path for multiple aligned full bursts staying in the same
         * open DRAM row and bank before the next scanout or refresh event. */
        if (until_burst_end == burst && bytes >= (uint64_t)burst * 2u &&
            until_row_end >= (uint64_t)burst * 2u && !f->refresh_pending &&
            now >= f->bus_busy_until) {
            uint64_t limit = bytes < until_row_end ? bytes : until_row_end;
            if (f->cfg.banks > 1u && f->cfg.bank_bit < f->cfg.row_bit) {
                const uint64_t bank_bytes = UINT64_C(1) << f->cfg.bank_bit;
                const uint64_t until_bank_end = bank_bytes - (address & (bank_bytes - 1u));
                if (until_bank_end < limit)
                    limit = until_bank_end;
            }
            if (wrap_mask) {
                const uint64_t until_wrap = (uint64_t)wrap_mask + 1u - address;
                if (until_wrap < limit)
                    limit = until_wrap;
            }
            uint64_t k = limit / burst;
            if (k >= 2u) {
                const unsigned bank_id = (address >> f->cfg.bank_bit) & (f->cfg.banks - 1u);
                const uint32_t row = address >> f->cfg.row_bit;
                rdv_fabric_bank *bank = &f->bank[bank_id];
                if (bank->row_valid && bank->open_row == row && now >= bank->busy_until) {
                    uint64_t horizon = UINT64_MAX;
                    if (f->scanout.line_q8)
                        horizon = f->scanout_next;
                    if (f->cfg.refresh_interval_mclks && f->next_refresh < horizon)
                        horizon = f->next_refresh;
                    const unsigned clocks = sgram_fill ? ((f->memdiag & (1u << 8u)) ? 1u : 2u)
                                                       : (burst + 7u) / 8u;
                    const uint64_t dur = (uint64_t)f->cfg.row_hit_mclks + clocks;
                    if (horizon > now && dur) {
                        const uint64_t safe_k = 1u + (horizon - 1u - now) / dur;
                        if (safe_k < k)
                            k = safe_k;
                        const uint64_t max_no_ovf = (UINT64_MAX - now) / dur;
                        if (max_no_ovf < k)
                            k = max_no_ovf;
                        if (k >= 2u) {
                            done = now + k * dur;
                            bank->busy_until = done;
                            f->bus_busy_until = done;
                            f->stats.row_hits += k;
                            f->stats.pixel_bursts += k;
                            const uint64_t chunk = k * burst;
                            address += (uint32_t)chunk;
                            if (wrap_mask)
                                address &= wrap_mask;
                            bytes -= chunk;
                            now = done;
                            continue;
                        }
                    }
                }
            }
        }
        unsigned n = bytes < until_burst_end ? (unsigned)bytes : until_burst_end;
        if (n > until_row_end)
            n = (unsigned)until_row_end;
        if (wrap_mask && n > (uint64_t)wrap_mask + 1u - address)
            n = (unsigned)((uint64_t)wrap_mask + 1u - address);
        rdv_result rc = service_scanout(f, now);
        if (rc == RDV_OK) {
            /* RDV-EVID-230: an SGRAM block write covers the aligned
             * portion of a fill burst in one memory command. */
            const unsigned clocks = sgram_fill ? ((f->memdiag & (1u << 8u)) ? 1u : 2u)
                                               : ((address & 7u) + n + 7u) / 8u;
            rc = dram_transfer(f, address, now, clocks, &done);
        }
        if (rc != RDV_OK)
            return rc;
        f->stats.pixel_bursts++;
        address += n;
        if (wrap_mask)
            address &= wrap_mask;
        bytes -= n;
        now = done;
    }
    return mclk_to_sclk(&f->cfg, done, ready) ? RDV_OK : RDV_ERR_CONFIG;
}

rdv_result rdv_fabric_reserve_graphics(rdv_fabric *f, rdv_fabric_master master, uint32_t address,
                                       uint32_t wrap_mask, uint64_t bytes, uint64_t start,
                                       uint64_t *ready) {
    return reserve_graphics(f, master, address, wrap_mask, bytes, start, ready, false);
}

rdv_result rdv_fabric_reserve_sgram_fill(rdv_fabric *f, uint32_t address, uint64_t bytes,
                                        uint64_t start, uint64_t *ready) {
    return reserve_graphics(f, RDV_MASTER_FILL, address, 0u, bytes, start, ready, true);
}

/* RDV-EVID-083: rational divider conversion without dropping queued service.
 * Convert MClk deadlines through logical SClk; rounding is conservative.
 * All candidates are calculated before publishing the new clock ratio.
 */
rdv_result rdv_fabric_reclock(rdv_fabric *f, unsigned num, unsigned den) {
    rdv_fabric_profile next;
    uint64_t translated[RDV_FABRIC_MAX_BANKS + 3u], old, sclk;
    if (!f || !f->ready || !num || !den)
        return RDV_ERR_CONFIG;
    if (f->cfg.mclk_numerator == num && f->cfg.mclk_denominator == den)
        return RDV_OK;
    next = f->cfg;
    next.mclk_numerator = num;
    next.mclk_denominator = den;
    for (unsigned i = 0u; i < RDV_FABRIC_MAX_BANKS + 3u; ++i) {
        old = i < RDV_FABRIC_MAX_BANKS    ? f->bank[i].busy_until
              : i == RDV_FABRIC_MAX_BANKS      ? f->bus_busy_until
              : i == RDV_FABRIC_MAX_BANKS + 1u ? f->next_refresh
              : f->scanout.line_q8           ? f->scanout_next : 0u;
        if (!mclk_to_sclk(&f->cfg, old, &sclk) ||
            !scale_clock_wide(sclk, num, den, true, &translated[i]))
            return RDV_ERR_CONFIG;
    }
    for (unsigned i = 0u; i < RDV_FABRIC_MAX_BANKS; ++i)
        f->bank[i].busy_until = translated[i];
    f->bus_busy_until = translated[RDV_FABRIC_MAX_BANKS];
    f->next_refresh = translated[RDV_FABRIC_MAX_BANKS + 1u];
    if (f->scanout.line_q8) {
        f->scanout_origin += translated[RDV_FABRIC_MAX_BANKS + 2u] - f->scanout_next;
        f->scanout_next = translated[RDV_FABRIC_MAX_BANKS + 2u];
    }
    f->cfg = next;
    return RDV_OK;
}
/* This is a distinct bus timeline for PCI master *host-memory* reads.
 * It does not pretend that the host's physical address is local DRAM. */
rdv_result rdv_fabric_request_host(rdv_fabric *f, uint64_t cycle, unsigned dwords,
                                   uint64_t *ready) {
    uint64_t begin, duration;
    if (!f || !f->ready || !ready || !dwords || dwords > 1024u ||
        f->host_word_cycles > UINT64_MAX / dwords)
        return RDV_ERR_CONFIG;
    begin = max64(cycle, f->host_bus_busy_until);
    duration = (uint64_t)dwords * f->host_word_cycles;
    if (!plus(begin, duration, ready) || *ready - cycle > 1000000u)
        return RDV_ERR_CONFIG;
    f->host_bus_busy_until = *ready;
    f->host_requests++;
    f->stats.requests[RDV_MASTER_DMA]++;
    return RDV_OK;
}

/* Synchronous host convenience calls expose the scheduled completion clock.
 * They do NOT run an emulated clock. Their data is the memory snapshot at
 * the call, and therefore cannot be used for delayed speculative reads. */
rdv_result rdv_fabric_read_master(rdv_fabric *f, rdv_fabric_master master, uint32_t address,
                                  unsigned bytes, uint64_t cycle, uint32_t *out, uint64_t *ready) {
    rdv_result rc;
    if (!f || !f->attached || !out || !ready || master >= RDV_MASTER_COUNT)
        return RDV_ERR_CONFIG;
    rc = rdv_fabric_request(f, master, RDV_ACCESS_READ, address, bytes, cycle, ready);
    if (rc != RDV_OK)
        return rc;
    return rdv_memory_read(f->attached, address, bytes, out);
}
rdv_result rdv_fabric_write_master(rdv_fabric *f, rdv_fabric_master master, uint32_t address,
                                   unsigned bytes, uint32_t value, uint64_t cycle,
                                   uint64_t *ready) {
    rdv_result rc;
    if (!f || !f->attached || !ready || master >= RDV_MASTER_COUNT)
        return RDV_ERR_CONFIG;
    rc = rdv_fabric_request(f, master, RDV_ACCESS_WRITE, address, bytes, cycle, ready);
    if (rc != RDV_OK)
        return rc;
    return rdv_memory_write(f->attached, address, bytes, value);
}
