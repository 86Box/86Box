# Stage 1B-2 — special-register handling and operand-routing upgrade

**Historical checkpoint:** This document preserves its original stage scope. Statements about absent rasterizers, cache/board facilities or untested integration are not the current feature inventory. See [RENDERER_CAPABILITIES.md](RENDERER_CAPABILITIES.md) and the current [validation ledger](VALIDATION.md).

**Status:** compiler + regression validated. **Not cycle-calibrated hardware emulation.**

## Implemented

- `register_file.c` now owns the canonical segmented-operand index translation (`%64..%127` -> `%128..%255`); pipeline and direct register API use the same logic. Indirect destinations are resolved **at decode/issue**, then retain that physical index through writeback even if `Seg` changes.
- `hazard.c` supplies an explicit non-interlocked special-register hazard checker: Seg, Flag, Timer = 3, Seed = 2, Scale/Clip/WinClip/seed-index = 1 simulated instruction interval. Direct writes to `Seg` also block indirect register-file access for the documented interval. In strict mode illegal access returns `RDV_ERR_HAZARD`, rather than guessing an undefined silicon result.
- Registers with in-flight Seed/Scale/Clip updates can return the correct pending value once the defined gap has passed. Clip history appends bits in issue/retirement order. This is still a **single-issue, cycle-synchronous approximation**, not physical forwarding circuitry.
- ALU/vector destinations may use segmented indirect addressing where the actual resolved destinations are general-purpose registers. Pair alignment remains checked. Paired-load forwarding from X2 now waits for a completed memory read, then forwards the resolved value; incorrect writeback retargeting due to a subsequent Seg change was removed.
- `swfifo` as a vector source consumes **one** FIFO word, producing swapped-even and original-odd values. `npswfifo`/`npfifo` vector reads perform peek-only behavior and stall when the FIFO is empty. `FIFOOutForce` is accounted for when computing `Flag.FIFOOutRdy` (the physical 8-entry FIFO never grows beyond capacity).
- Branch/jump opcodes in a branch delay slot are rejected; documented exceptions `halt` and `getpc` remain allowed.
- `drawctl` is now retained on write through special register `%40`. Read of `%40` remains the separate `npswfifo` alias. No pixel engine is fabricated by doing this.
- `rdv_risc_host_start` clears prior stopping/fault state for a new explicitly host-started stream.
- `seed_rom.c` decodes/encodes exact-length external BE32 table files. `rdv_risc_bind_seed_rom_labeled` explicitly distinguishes unvalidated mathematical candidates from fixtures and verified external dumps. Actual authenticity remains the caller's responsibility.
- `scripts/rendition/generate_seed_rom.py` supplies a patent-method reconstruction and an exploratory 8,192-entry `seedsr` candidate; see **SEED_ROM_PATENT.md** before using either.

## Evidence and precise limits

| Feature | Source | Rating | Limits |
|---|---|---|---|
| Four-bank segmented addressing | V2200 §3.3 p26 | E2/F2 | V2100 not independently established |
| Noninterlocked hazards | V2200 §2.2, §3.3–3.5 | E2/F2 | simulated one-issue interval; actual pipeline stage timing uncalibrated |
| Vector FIFO swap/peek | V2200 §3.1 p25 | E2/F2 | outside full context-switch/graphics interplay |
| Branch-delay legality | V2200 §2.5 p11 | E2/F2 | exact silicon response to illegal instruction unspecified |
| Patent dual-ROM method | US6240338B1 Figs 1–2 | E2/F0 | proof of disclosed design, not shipped V2200 contents |
| 8192-word `seedsr` candidate | V2200 §3.5 + patent analogy + modeled Q32 quantization | E1/F1 | **not a real ROM** |
| BE32 transport/provenance labels | project software policy | E0/F1 | caller still responsible for validating source |

## What has *not* been completed

The five-latch engine is still **single-issue** and lacks complete documented multiply, load tag/cache, double-operation, and memory-arbitration timing. Issue-to-writeback phases are an ordered model with some cycle tracking, **not a verified five-cycle trace**. The current unit suite does not execute genuine `.UC` images end-to-end and does not prove V2100 inheritance. Pixel/triangle/fill instructions still require stage 1B-4.

A patent-only generated seed table is useful for exploring the instruction path, but must **never** be promoted to E4 without a physical hardware corpus.

## Verification

1. Original stage1 and stage1B1 regression suites.
2. `tests/test_stage1b2.c`: segmented hazards and alias destinations; FIFO vector one-pop/peek; clip/flag/seed availability; seed index; reset/restart; illegal delay-slot branches; provenance checks; binary-format sanity.
3. `scripts/rendition/test_generate_seed_rom.py`: exhaustive 4,096 input and 8,192 index checks, deterministic hashes, correct file sizes.
4. GCC/Clang warnings-as-errors and address/undefined sanitizers.

All tests are **specification-driven software tests**. Real hardware matching is a future milestone.
