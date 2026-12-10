# Stage 2A — cache/DRAM scheduling and correctness audit

**Historical checkpoint:** This document preserves its original stage scope. Statements about absent rasterizers, cache/board facilities or untested integration are not the current feature inventory. See [RENDERER_CAPABILITIES.md](RENDERER_CAPABILITIES.md) and the current [validation ledger](VALIDATION.md).

**Status:** C11 compilable; software-contract and end-to-end RISC tests pass. **Not** calibrated to a real V2100/V2200. The 86Box card remains intentionally unregistered.

## Scope and evidence

| Item | Evidence | Implementation | Notes |
|---|---|---|---|
| Distinct SClk/MClk | E2: V2200 technical spec §5.13 p44 | F2 | Rational clocks, externally configured |
| ICacheOff at reset | E2: §3.2 p25, §12 p61 | F2 | Bound-RISC `Flag[3]` honored |
| Shared RISC-load/PCI-read line buffer | E2: §2.4 p9 | F2 | One tag, optional 8/16-byte modeled block |
| Configurable I/D cache geometry | E1: project hypothesis | F2 | Direct-mapped **timing tags only**; no cached payload |
| DRAM banks, row activation/precharge, refresh | E1 timing; E2 MemCtl fields | F2 | FCFS request-order model, not pin-level DRAM commands |
| Pixel/texture caching | Rendition US5761720 patent disclosure, E2 for concept only | F0 | Not imported as a RISC cache layout |
| V2100-specific cache timings | No verified reference | F0 | Reuse of V2200 software model is *not* silicon evidence |

The cached **bytes are never fabricated**. `rdv_memory_read` is authoritative after the scheduled delay. I-cache, D-cache and line-buffer tags influence only timing. This is intentionally conservative for correctness but **not** a data-backed hardware cache implementation. See claim IDs `RDV-EVID-044` to `RDV-EVID-049`.

### Main pipeline

```text
V2x00 CPU (F/D/X1/X2/W) ── timing requests ────┐
                                                │
PCI/DMA/Pixel/Fill/Triangle/Scanout ─────────────┤
                                                ▼
                                rdv_memory_fabric_request()
                                      │         │
                      Cache tags / pending-fill merge
                                      │         │
                 Shared PCI/RISC-data line-buffer tag
                                      │
                         DRAM issue order (FCFS)
                                      │
                          Bank open-row + busy cycles
                                      │
                          Refresh service and clocks
                                      │
                         Completion in SClk cycles
                                      │
                               Original memory API
```

**Reservation is transactional:** a request that returns a configuration or overflow error leaves cache tags, counters, and the arbitration state untouched. An accepted request records a completion cycle; retrying an accepted request is a caller bug. The Stage 1B-3 pipeline already submits each fetch/data request once and waits.

## Correctness contract

- Cache *tags* never replace the authoritative bytes. Reads observe `rdv_memory_read` at completion, preserving big-endian semantics and write visibility.
- `rdv_fabric_attach()` installs a local-memory write observer. The observer invalidates matching instruction, data and shared-buffer tags **after** a successful write. Writes directly to `memory.local` bypass this observer and **must** call `rdv_fabric_invalidate()` or `rdv_fabric_invalidate_all()`.
- With a bound RISC, `Flag.ICacheOff` controls I-cache bypass and invalidates the prior tags when toggled. With no RISC bound, I-cache is **disabled by default** until the caller explicitly enables it.
- Local DRAM is `0..0x00FFFFFF`. EPROM and memory-mapped device-register accesses **never reserve local DRAM**. Their true bus timings remain an independent research task.
- D-cache and shared-buffer geometry are parameters rather than hardware claims; the test profile is intentionally artificial. The shared buffer is optional (0/8/16-byte block; with this prototype it must match the cache-line length).
- The arbitration model is first-accepted, first-served by request order; external masters can reserve service slots using the same interface. No unsupported claim is made about actual V2200 priority/scanout arbitration.
- A refresh model may be enabled by setting an interval and duration in **MClk**. Real refresh queue accounting, CRTC blanking hold bits and DRAM command strobes are not yet emulated.
- `rdv_fabric_detach()` unregisters both the write observer and the RISC timing callback independently. Caller-owned `rdv_fabric` storage must remain live until detach.

## Standalone usage

```c
#include "rdv2x/device.h"
#include "rdv2x/memory_fabric.h"

rdv_fabric fabric;
rdv_fabric_profile cfg = {
    /* TEST VALUES ONLY; NOT A MEASURED RENDITION CONFIGURATION */
    .line_bytes = 16, .shared_line_bytes = 16,
    .i_sets = 8, .d_sets = 8, .banks = 2,
    .bank_bit = 4, .row_bit = 9,
    .mclk_numerator = 2, .mclk_denominator = 1,
    .row_hit_mclks = 2, .row_miss_mclks = 7,
    .precharge_mclks = 3, .burst_mclks = 2
};

if (rdv_fabric_init(&fabric, &cfg) != RDV_OK) { /* handle error */ }
if (rdv_fabric_attach(&fabric, &device.mem) != RDV_OK) { /* handle error */ }
if (rdv_fabric_bind_risc(&fabric, &device.risc) != RDV_OK) { /* handle error */ }
/* Run the RISC; send additional external client requests using
 * rdv_fabric_request() at their own relevant cycle timestamps. */
rdv_fabric_detach(&fabric);
```

## Software verification (2026-11-19)

- Eight CTest targets pass under GCC `-Werror`, Clang `-Werror`, and Clang with AddressSanitizer + UndefinedBehaviorSanitizer.
- Standalone fabric tests cover miss/hit/merged pending fills, clock ratios, cross-line accesses, competing clients, bank and row changes, refresh, shared line-buffer PCI/RISC exchange, on-write invalidation, ICacheOff transitions, failed-request transactional rollback, observer and timing callback teardown, and ROM/MMIO bypass.
- The randomized regression runs 8,000 deterministic requests across all eight client classes with two independent fabrics; their completion clocks and arbitration counters match, and every read matches an independent memory-byte oracle.
- The end-to-end RISC test executes a real load/ALU/halt instruction sequence through the fabric timing callback and verifies the same architectural results as ideal memory with more elapsed cycles and no duplicate retirement.
- Evidence linter checks all claims and C/H file SPDX tags. This is not a substitute for physical hardware captures.

## Explicit remaining gaps

1. Actual I-Cache / D-Cache geometry, data RAM, miss/refill details, writeback/coherence, cache disable bits in MemDiag, prefetch overlap, and the original shared line-buffer behavior.
2. Exact DRAM row/bank address decoding, MemCtl/SGRAM command sequencing, refresh backlog (up to 32 requests), SClk↔MClk phase alignment, and row-activation timings.
3. Video scanout priority, real DMA and triangle/fill/pixel contention, graphics renderer memory reads/writes, and concurrent progress at the 86Box event scheduler level.
4. Performance calibration from physical V2100/V2200 hardware traces. Do not promote an E1 timing value to E4 without a reproducible capture.
5. Upstream 86Box application integration and a bootable PCI VGA adapter. The source overlay only optionally adds objects to `vid`.

**Implementation classification:** Stage 2A E1/F2 timing hypothesis constrained by E2 structural evidence, not a finished hardware-accurate memory controller.
