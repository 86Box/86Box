# Validation ledger / known departures from hardware

## Debug clock overrides

In debug-menu builds, open **Tools → Vérité Debug → Clock Overrides…**.
RISC, memory, and native pixel clocks can each be forced from 0.1 to 2,000.0 MHz
in 0.1 MHz steps for the current emulator session. Select **Guest PLL** for a
domain to use the guest's latest programming. The pixel override applies to
native scanout. Legacy VGA uses its own timing.

## Rendition host-code comparison

The April 1997 `CTRL3221.ZIP` V2K header specifies 2,048 instruction bytes and
32-byte lines. The timed V2200 profile uses 64 modeled direct-mapped instruction
sets. Data lines and shared PCI/RISC transfers remain 16 bytes. Cache set mapping,
fill timing and instruction-cache snooping still need physical V2200 measurement.

The live profile keeps write snooping for compatibility. The standalone
non-snooping profile retains a filled instruction line across VRAM writes and
lets the test observe it before and after the historical flush sequence. The
interpreter invalidates its instruction tags when a Flag write toggles
`ICacheOff`, including when both writes occur while held. The historical mask
also includes bit 17, which Rev B defines as a read-only pixel status bit.
The native dynarec uses a separate translated-block cache with write invalidation
and runs without the fabric's instruction timing model.
The live Force Interpreter switch restores fabric timing and cached reads.
The monitor test switches back to native execution and checks retirement
counters in both modes.

`rdv2x_cache_and_debug_sequences` covers geometry, cross-line invalidation,
register access through the held decode path, full-width forced loads,
single-stepping through a delay slot, and the cache sweep. The unused historical
STEP-only helper leaves the V2200 Hold bit cleared in this model. The forced
helper explicitly writes both Hold and Step.

The provisional two-issue model follows the even and odd datapaths described in
[Rendition patent WO1997034224A1, Fig. 8](https://patents.google.com/patent/WO1997034224A1/en).
Adjacent scalar ALU instructions can issue together when their resolved
destinations are in opposite GPR banks and the younger instruction does not
read the older destination. Both operand reads precede writeback, so the older
instruction can read the younger destination. Segment aliases are resolved
before testing dependencies. Shifts, comparisons, immediate loads and a single
scalar multiply can participate. Two multiply
instructions share a multiplier and issue separately. The interpreter keeps
the multiply result delay. Memory, branch, FIFO, graphics and vector operations
issue separately, and debug stepping advances one word at a time. Physical
pairing rules remain unverified.

Configure the standalone build with
`-DRDV2X_RENDITION_REFERENCE_ARCHIVE=/path/to/CTRL3221.ZIP` to also enable
`rdv2x_original_csrisc`. It checks 16 opcode definitions, five register
assignments, six relative branch targets and all 30 original instruction words.
It then executes the monitor at two addresses on the timed interpreter and
native dynarec, exercising FIFO commands 0/1/2, clamping, call/return, an uploaded
subroutine replacement and the wait for PixelBusy to clear. It reads the original
fixture from the supplied archive at test time.

`V1KRISC.C` narrows its memory-read result to eight bits. The forced-LW test
checks that the emulator exposes a full word through StateData.S1. The
truncation happens in the original host helper, outside the emulated RISC.

### Interpreter graphics pacing

The interpreter previously processed up to 2,048 triangle or span pixels and
1,024 fill pixels per SClk under permissive board settings. The clocked path
now uses one pixel per clock for scalar drawing, aligned destination lanes for
parallel drawing, and the configured memory budget for fills. Blending and
depth writes do not add an unconditional compute clock to filled triangles.
Their clocked path and the native recompiler use Rev B §2.10's four setup
clocks including issue, one per scanline and one per pixel. Memory contention
and concurrent RISC execution during native triangle drawing are uncalibrated.
The live-board tests cover the triangle clock count and framebuffer output.

In 3DMark99 Max at 640 × 480 × 16 with double buffering, forced interpreter
single-texture fill went from 837.1 to 36.0 MTexels/s on the same VM settings.
Native dynarec measured 36.1 MTexels/s before the pacing change. The corrected
forced interpreter measured 36.7 MTexels/s in the multitexture test.
These figures are emulator-run measurements.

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

1. Separate-word dual issue uses the provisional scalar ALU pairing described above.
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
