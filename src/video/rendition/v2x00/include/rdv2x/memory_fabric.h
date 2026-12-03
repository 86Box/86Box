/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-044 RDV-EVID-045 RDV-EVID-046 RDV-EVID-047 RDV-EVID-048 RDV-EVID-049: V2200
 * §2.4/§2.12/§5.13; US5761720. E2: documented structure; E1: cache geometry, arbitration, row
 * mapping, and latency are profile assumptions. Cache payloads are backed by local memory.
 */
#ifndef RDV2X_MEMORY_FABRIC_H
#define RDV2X_MEMORY_FABRIC_H

#include "memctl.h"
#include "memory.h"
#include "timing.h"

struct rdv_risc;

#define RDV_FABRIC_MAX_SETS 256u
#define RDV_FABRIC_MAX_BANKS 8u
/* Rendition CTRL3221.ZIP, CENTRAL/V1KREGS.H and CENTRAL/V2KREGS.H. */
#define RDV_ICACHE_BYTES 2048u
#define RDV_ICACHE_LINE_BYTES 32u

typedef enum rdv_fabric_master {
    RDV_MASTER_RISC_I = 0,
    RDV_MASTER_RISC_D,
    RDV_MASTER_PCI,
    RDV_MASTER_DMA,
    RDV_MASTER_PIXEL,
    RDV_MASTER_FILL,
    RDV_MASTER_TRIANGLE,
    RDV_MASTER_SCANOUT,
    RDV_MASTER_COUNT
} rdv_fabric_master;

typedef struct rdv_fabric_profile {
    unsigned line_bytes;        /* modeled transfer beat, 8..64 */
    unsigned shared_line_bytes; /* 0 off, else 8 or 16; same size as line_bytes here */
    unsigned i_sets, d_sets;    /* 0 bypasses this cache; 1..256 power-of-two direct mapping */
    unsigned banks;             /* power of two, 1..8 */
    unsigned bank_bit, row_bit; /* modeled mapping; NOT chip bit assignments */
    unsigned mclk_numerator, mclk_denominator; /* MClk/SClk ratio */
    unsigned hit_cycles;        /* extra SClks for data hits and external ROM/MMIO */
    unsigned row_hit_mclks, row_miss_mclks, precharge_mclks;
    unsigned burst_mclks;
    unsigned refresh_interval_mclks, refresh_duration_mclks;
    unsigned i_line_bytes;      /* 0 inherits line_bytes; otherwise power of two, 8..64 */
    unsigned d_line_bytes;      /* private data-cache line; same constraints as i_line_bytes */
    unsigned i_refill_mclks;    /* instruction-side completion delay after a cached line read */
    unsigned i_bypass_mclks;    /* completion delay for each ICacheOff fetch */
    unsigned d_read_miss_mclks; /* RISC demand-read completion delay after a data fill */
    unsigned d_read_bypass_mclks; /* additional delay when instruction fetches bypass cache */
    bool icache_noncoherent;    /* research profile: VRAM writes do not snoop I-cache */
    unsigned pixel_burst_bytes; /* zero retains the ideal span model */
    bool sgram_block_fill;     /* time solid SGRAM writes as memory block commands */
    bool native_cache_timing;   /* time dynarec fetches and loads */
} rdv_fabric_profile;

typedef struct rdv_fabric_line {
    uint32_t tag;
    uint64_t ready_sclk;
    bool valid;
    bool payload_valid; /* loaded only after request reaches completion */
    uint8_t payload[64];
} rdv_fabric_line;

typedef struct rdv_fabric_bank {
    uint32_t open_row;
    uint64_t busy_until;
    bool row_valid;
} rdv_fabric_bank;

typedef struct rdv_fabric_stats {
    uint64_t requests[RDV_MASTER_COUNT];
    uint64_t i_hits, i_misses, d_hits, d_misses;
    uint64_t merged_misses, row_hits, row_misses;
    uint64_t shared_hits, shared_misses;
    uint64_t bus_conflicts, bank_conflicts, refresh_events;
    uint64_t invalidations, uncached_requests, total_queued_mclks;
    uint64_t pixel_bursts, pixel_bytes;
} rdv_fabric_stats;

/* Refill cadence uses 1/256 MClk units. Separating line and refill cadence
 * preserves horizontal blanking without ticking at the pixel clock. */
typedef struct rdv_fabric_scanout {
    uint32_t line_q8, refill_q8;
    uint32_t base_a, base_b, pitch, address_mask;
    unsigned bytes, fifo_bytes, active_lines, total_lines;
    bool line_double, alternate, interlace;
} rdv_fabric_scanout;

typedef struct rdv_fabric {
    rdv_fabric_profile cfg;
    unsigned line_shift;
    uint32_t line_mask;
    unsigned i_line_shift;
    uint32_t i_line_mask;
    unsigned d_line_shift;
    rdv_memory *attached;
    const struct rdv_risc *bound_risc; /* optional; honors Flag.ICacheOff */
    bool icache_enabled;               /* manual control when no RISC is bound */
    bool icache_active_last;           /* reset tags across ICacheOff transitions */
    rdv_fabric_line i_line[RDV_FABRIC_MAX_SETS];
    rdv_fabric_line d_line[RDV_FABRIC_MAX_SETS];
    rdv_fabric_line shared_line; /* The shared RISC/PCI data buffer. */
    rdv_fabric_bank bank[RDV_FABRIC_MAX_BANKS];
    rdv_fabric_stats stats;
    /* RDV-EVID-052: MemCtl/Diag decode is documented; physical address
     * geometry and scheduling are still an explicit experimental profile. */
    uint32_t memctl, memdiag;
    unsigned fitted_megabytes;
    bool memctl_configured, video_blank;
    /* PCI master and DMA host-bus arbitration is separate from DRAM. */
    uint64_t host_bus_busy_until;
    uint64_t host_requests;
    uint32_t host_word_cycles;
    uint64_t bus_busy_until, next_refresh;
    unsigned refresh_pending;
    rdv_fabric_scanout scanout;
    uint64_t scanout_origin, scanout_next;
    unsigned scanout_line, scanout_offset;
    bool scanout_even;
    bool ready;
} rdv_fabric;

/* Callers must select and record an experimental profile explicitly. */
rdv_result rdv_fabric_init(rdv_fabric *f, const rdv_fabric_profile *profile);
/* Attaches a write observer; direct modifications to local[] need explicit
 * rdv_fabric_invalidate() after their writes. Attach lifetime must exceed m. */
rdv_result rdv_fabric_attach(rdv_fabric *f, rdv_memory *m);
void rdv_fabric_detach(rdv_fabric *f);
void rdv_fabric_invalidate(rdv_fabric *f, uint32_t address, unsigned bytes);
/* Notify a VRAM write, honoring the profile's I-cache snoop policy. */
void rdv_fabric_local_written(rdv_fabric *f, uint32_t address, unsigned bytes);
void rdv_fabric_invalidate_all(rdv_fabric *f);
/* When bound, Flag.ICacheOff overrides manual I-cache policy. */
rdv_result rdv_fabric_bind_risc(rdv_fabric *f, struct rdv_risc *r);
void rdv_fabric_set_icache_enabled(rdv_fabric *f, bool enabled);
/* Accepted once. Return completion clock, never fabricated data. Arbitration:
 * deterministic request-order FCFS; priority, bank mapping, and rates E1. */
rdv_result rdv_fabric_request(rdv_fabric *f, rdv_fabric_master master, rdv_access_kind kind,
                              uint32_t address, unsigned bytes, uint64_t cycle,
                              uint64_t *complete_cycle);
/* Exactly matches rdv_timing_callback's 1-request / 1-result contract. */
rdv_result rdv_fabric_timing(void *user, const rdv_timing_request *request,
                             uint32_t *additional_cycles);

/* These functions do not infer an unknown V2100 memory topology. */
rdv_result rdv_fabric_configure_memctl(rdv_fabric *f, uint32_t memctl, uint32_t memdiag,
                                       unsigned fitted_mb);
void rdv_fabric_set_blank(rdv_fabric *f, bool blank);
void rdv_fabric_program_refresh(rdv_fabric *f, uint64_t cycle);
void rdv_fabric_set_scanout(rdv_fabric *f, const rdv_fabric_scanout *mode, uint64_t cycle,
                            unsigned line, bool even);
/* Reserve a contiguous graphics stream, keeping bank and row addresses.
 * A nonzero wrap mask describes local VRAM. */
rdv_result rdv_fabric_reserve_graphics(rdv_fabric *f, rdv_fabric_master master,
                                       uint32_t address, uint32_t wrap_mask, uint64_t bytes,
                                       uint64_t start_sclk, uint64_t *ready_sclk);
rdv_result rdv_fabric_reserve_sgram_fill(rdv_fabric *f, uint32_t address, uint64_t bytes,
                                        uint64_t start_sclk, uint64_t *ready_sclk);
/* RDV-EVID-083: preserve already queued logical SClk deadlines when a
 * documented PLL divider ratio changes. This is inferred transition policy. */
rdv_result rdv_fabric_reclock(rdv_fabric *f, unsigned numerator, unsigned denominator);
rdv_result rdv_fabric_request_host(rdv_fabric *f, uint64_t cycle, unsigned dwords, uint64_t *ready);
/* A completed access can be satisfied from stored line bytes, never an
 * invented value; writes always publish to authoritative VRAM first. */
rdv_result rdv_fabric_read_master(rdv_fabric *f, rdv_fabric_master master, uint32_t address,
                                  unsigned bytes, uint64_t cycle, uint32_t *out, uint64_t *ready);
rdv_result rdv_fabric_write_master(rdv_fabric *f, rdv_fabric_master master, uint32_t address,
                                   unsigned bytes, uint32_t value, uint64_t cycle, uint64_t *ready);
#endif
