# Validation ledger / known departures from hardware

## Current renderer validation — 20 November 2026

The current MINGW64 GNU 16.2 standalone suite has **23 passing CTests**, including exact numeric framebuffer regressions and raw RISC step/draw/triangle/texture programs. `software_draw.c` and its tests also compile with `-std=c11 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`. See [RENDERER_CAPABILITIES.md](RENDERER_CAPABILITIES.md) for supported paths and deliberate rejection boundaries.

Full 86Box integration has separately run a genuine V2200 BIOS and full-frame VBE101, VBE111 and raw-RISC-fill diagnostics on the configured emulator machine, with zero mismatches among 307200 pixels per diagnostic image. These are emulator integration checks, not physical V2200 captures or proof of accelerated Windows-driver compatibility.

Normalized Decal/Modulate and fractional blend tests validate an explicitly reconstructed nearest-/255 policy. No test is presented as proof of silicon-exact fractional multiplier rounding. Triangle coverage/depth tests use independently expected coordinates and numeric values. Native foreground replication, component-updated ARGB state, packed masks, pad/NoPad expansion, dither and GPU cache bypass are covered.

Physical timing, complete driver compatibility, full perspective/textured triangles, and V2100 behavior remain unverified. No confidence rating is promoted solely because CTest passes.

## Historical validation ledger

The entries below retain their original stage scope. Statements that rasterizers or the 86Box adapter are absent were true at those checkpoints and are superseded by the current inventory above.


## Verified now (only software tests)

- GCC C11 compilation of independent static library with `-Wall -Wextra -Wpedantic -Wconversion -Wshadow`.
- Decoding of known instructions and visibility of unknown/decoded-only ones.
- Big-endian byte-order and alignment, no fabricated ROM fallback.
- Register-file segment addressing and read-only constants.
- Five latch pipeline with scalar/two-lane vector ALU forwarding, in-order memory operations, data-dependent branch redirect and non-annulling delay slot; halt drains old operations.
- Bounded DMA command-chain processing, input FIFO backpressure, four byte-swap modes, failed bus-master access reported as error, no fake success interrupt.

## Stage 1B-1 software regression additions

- 26 formerly decoded-only CPU/control/memory opcode slots have execution paths: 14 special ALU, 3 SPR, 2 absolute jumps, 3 prefetch/vector load, 4 specialized stores.
- `test_stage1b1.c` checks opcode dispatch, `abs/f2i/clip/clipv/get*/sort`, callbacks for all three `spr` forms, prefetch/vector reads, the four specialized stores, and absolute jump delay slots.
- The 8192-entry seed ROM is an externally supplied array; tests use an artificial fixture **only to test transport and indexing**. It is not included in production and not a hardware oracle. Missing seed ROM and pixel callbacks fault explicitly.
- Prefetch operations record and optionally forward requests. Cache contents, hit/miss timing and arbitration remain Stage 5 work.

## Not verified

- Physical V2100 behavior of any V2200-only documented feature.
- Cycle exactness, actual multi-operation issue, cache latency, memory conflicts, DRAM clock relationship, pipeline stalls under all hazards.
- RISC reset or instruction fetch with original external EPROM (no valid image supplied and tested in the build).
- Pixel/triangle/fill engine, VGA/native display, complete PCI and 86Box adapter registration.
- ELF `.UC` microcode execution against original hardware; existing tests are synthetic semantic regression tests, not a hardware oracle.

## Known accuracy defects and required changes

1. Single-instruction issue pipeline. Selected two-lane vector operations are implemented, but many legal multiple-operation RISC and graphics instructions remain unimplemented.
2. Load interlock is conservatively stalled; source-register forwarding is model-specific and needs physical trace tests.
3. ROM and local-memory bank wrapping require measurement; no mirroring is assumed.
4. RISC special-register diagnostics now measure issued instruction distance; exact physical forwarding and phase timing remain unverified.
5. Flag register writes and FIFO special-vector semantics need strict bit-level implementation.
6. `rdv_risc_host_start` is a testing/integration hook, not a claim that a physical V2200 powers on in a held state.
7. DMA word throughput is one word per `rdv_dma_step`, an intentionally uncalibrated functional rate.
8. Full device simulation is absent; the project cannot presently boot a V2x00 guest driver.

## Independent checks

For all new RISC instructions: compare interpreter against disassembler, then against real ELF microcode traces. Never test a fabricated input and claim that passing it proves hardware behavior.

## Stage 1B-3 software regression additions

- X2 wait states hold X1/D/F and drain W **once**. Memory callbacks are
  scheduled once per successful request. No memory data are committed before
  the configured latency expires.
- Instruction-fetch waits are nonblocking for older stages. Taken and untaken
  branch delay slots survive 0..7 simulated fetch wait cycles. Wrong-path
  undefined instructions do not fault; forbidden slot branches still do.
- The scalar multiply one-instruction interlock and vector multiply two
  launch clocks are modeled as described in §2.3, with conservative forwarding.
- `test_stage1b3.c` validates stall counts, hazard issue distance, output-FIFO
  writeback blocking, rejection of impossible latency values and telemetry.
- The injected latency numbers are a *testing tool*, NOT measured V2200
  I-cache/D-cache/DRAM figures. Dynamic arbitration is not modeled.


### Stage 2B

`rdv2x_stage2b_tests` validates data cache coherence, bus contention, PCI
config/BAR operations, DMA FIFO and transactional control register writes.
9 CTest targets pass using GCC, Clang and ASan/UBSan. 86Box adapter compiled
against 86Box headers; full application configure blocked by absent
Freetype dependency. Native VGA POST and accelerated drivers untested.
