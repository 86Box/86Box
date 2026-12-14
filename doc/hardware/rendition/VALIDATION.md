# Validation ledger / known departures from hardware

See the [V1000 diagnostic comparison](V1000_DIAGNOSTIC_COMPARISON.md) for
legacy raster and RISC payload results, emulator fixes, and open differences.
The [compatibility and discrepancy ledger](COMPATIBILITY.md) links these
measurements with the board, driver, and application findings.

## V2200 silicon capture RUN0017

The FreeDOS v15 PCI I/O probe completed on a physical PCI 1163:2000 rev 06
behind an ASM1083. We ran the same probe in 86Box with the native RISC
dynarec and timed VRAM enabled.

- The 4,096 reachable reciprocal table entries come from `SEED.CSV`.
  All 4,130 sampled seeds, scales, indexes and shifted results match,
  including zero input. The writable segment selectors already contained
  different values at startup. The capture and emulator agree on the
  seed index in the upper 13 bits of Seg.
- Both spans, the three triangle buffers, the indexed RGB565 span and
  the depth buffer match byte for byte. The flat-triangle buffer retains
  its background because the probe writes its geometry before enabling
  triangle shadowing. The depth and Gouraud probes enter with shadowing
  already enabled.
- All 32 timing-loop result words and 16 fill endpoint words match.
  Timing improved after restricting scalar pairing in the measured ADDI
  loop, removing the extra data cache, and accounting for every uncached
  native fetch.

Measured RISC cycles with scanout disabled and the default VM clocks

| Probe | Previous 86Box | Updated 86Box | Physical V2200 |
| --- | ---: | ---: | ---: |
| Opposite-bank ADDI loop | 4,876 | 8,972 | 9,059 |
| Loads with 32-byte stride | 8,752 | 17,017 | 83,101 |
| Opposite-bank ADDI loop with ICacheOff | 9,268 | 26,844 | 242,248 |
| 512-pixel fill | 188 | 194 | 381 |

The physical board reported SClkPLL `008A443A` and MemCtl `00151A5F`.
The baseline VM reported `6002480E` and `00303C0B`. The physical
DirectMClk input frequency was unmeasured. A VM run at 83.044 MHz for
both SClk and MClk still measured about 44,500 cycles for the uncached
opposite-bank loop with scanout off. The physical run took 242,248 cycles.
The RUN0018 results below calibrate ordinary instruction refills and forced
instruction misses. Graphics completion still needs calibration.

Timed native issue charges one clock when an instruction immediately
consumes a load result, including across native blocks and branch targets.
With MClk and SClk at 1:1, the controlled native warm-load loop took
8,974 cycles with an independent consumer and 13,070 with a dependent
consumer across 4,096 loads. The physical dependent loop took 13,201
cycles in RUN0017.

RUN0017 also calibrates the RISC data-read path (RDV-EVID-226). The live
profile adds 14 MClks to demand-read completion after a data-buffer miss.
The underlying DRAM service cost and shared buffer availability follow
the existing scheduler. The 14 MClks represent an effective completion
delay. The capture does not isolate DRAM timing from the RISC return path.

| RUN0017 probe, scanout off | Before at 1:1 | Updated at 1:1 | Physical V2200 |
| --- | ---: | ---: | ---: |
| Repeated load of one word | 13,160 | 13,174 | 13,201 |
| Contiguous loads | 17,111 | 30,787 | 29,131 |
| Loads with 32-byte stride | 29,472 | 83,311 | 83,101 |
| Loads with 32-byte stride and ICacheOff | 249,629 | 303,713 | 365,719 |

The table reports RISC cycles. The mixed instruction-miss and strided-load
test still runs 17% short at 1:1. The default VM's 2:1 memory-to-core ratio
measured 46,147 cycles for strided loads with instruction caching enabled.

FreeDOS capture kit v16 adds `V2200 COLD`. Run it from a fresh boot.
`COLD.CSV` compares two passes through the same previously unexecuted,
aligned payload with scanout off. Use the Flag 0 cold-minus-warm cycle
growth across line counts to estimate the ordinary refill cost. The
zero-line case measures fixed probe overhead. Flag 8 records the
forced-miss control.

RUN0018 measured 24 RISC clocks per 32-byte instruction-cache refill
(RDV-EVID-225). The rerun used the same v16 probe with three trials per
case. At 1:1 MClk:SClk, the emulator matched the card's cache-enabled
warm medians of 3, 11, 35, 131 and 259 clocks. It also matched the cold
medians through 16 lines. At 32 lines it measured 1,059 clocks against
the card's 1,053.

| Payload lines | RUN0018 extra refill clocks | 86Box 1:1 | 86Box 2:1 |
| ---: | ---: | ---: | ---: |
| 1 | 24 | 24 | 12 |
| 4 | 96 | 96 | 48 |
| 16 | 384 | 384 | 192 |
| 32 | 770 | 776 | 388 |

The table subtracts the zero-line cold-minus-warm overhead. With Flag 8,
the 32-line second pass took 6,507 clocks on the card and 6,520 at 1:1
in the emulator, about 25 clocks per payload word after subtracting the
zero-line control. The calibration places the added fetch completion
delay in MClk and keeps the existing DRAM service costs. RUN0020 below
establishes the direct clock used by this board.

## V2200 silicon capture RUN0020

FreeDOS v18 `V2200 TIMING` measured a median Timer rate of 7,159,035 Hz.
`SClkPLL=008A443A` selects equal dividers on the direct clock, which
implies a 14.318 MHz input on this board (RDV-EVID-227). The emulator
uses that nominal input in DirectMClk mode and preserves both dividers.

The live VRAM profile adds 10 MClks to a RISC data-buffer demand miss
while ICacheOff is set (RDV-EVID-228). This approximates the measured
mixed-access cost without charging the PCI path or changing bus
occupancy. The row model uses a 2 KiB boundary and six more MClks to
replace an open row than to access it (RDV-EVID-229). The other bank
address bits remain estimates.

Timed solid fills launch through the asynchronous engine. Its pending
token controls PixelBusy and Sync, and VRAM writes become visible as
the scheduled batches complete. Full-mask SGRAM solid fills use block
writes, with the next command eligible at the end of the previous
batch (RDV-EVID-230). The modeled burst geometry remains provisional.

The emulator replayed all 455 cases at the captured clock setting. The
emulator's PIT estimate was 7,158,947 Hz. The VM kept its normal MemCtl
profile because the physical capture did not establish the programmed
refresh period. Scanout-off medians are shown below.

| Probe | Physical V2200 | Matched-clock 86Box |
| --- | ---: | ---: |
| Mixed-access overhead per strided load, no NOP gap | 12.01 | 12.76 |
| Alternating reads 16 bytes apart | 2,694 | 2,692 |
| Alternating reads 2 KiB apart | 3,685.5 | 3,433 |
| 512-pixel fill time to first post-launch Timer read | 2 | 7 |
| 512-pixel fill time to idle | 152 | 160.5 |

Times are in RISC cycles. Fill values use the second pass at a given
code address. A short launch gap remains at the JIT-to-interpreter
handoff, and short-fill completion is still too slow.

## VQuake CPU and resolution sweeps

`scripts/rendition/vquake_cpu_sweep.py` runs VQuake 1.08 beta 1 `timedemo demo1` with
`r_surfacelookup 1` (Vérité texture conversion) and `0` (CPU conversion).
It checks the selected CPU, native scanout, VQuake's reported resolution and
lookup setting, and the V2200's system and pixel PLLs and memory-control register.
Register values must match between runs at the same resolution. FPS comes from
the in-guest 969-frame timedemo.

From the repository root in MSYS2 UCRT64, use an automation-enabled 86Box build,
Python with Pillow, 7-Zip, and a ROM tree with the Biostar M5ATA, ASUS P3B-F,
and Rendition V2200 ROMs. Point `--template` at a VM directory with `86box.cfg`,
a single VHD that boots to DOS or offers the Windows 95 **Command prompt only**
startup option, and VQuake and its `id1` data installed in `C:\VQUAKE`. The VM
must be configured for a supported Vérité V2x00 card. The runner uses a fresh VHD copy
for each case and resets VQuake's saved settings on the copy.

```bash
python scripts/rendition/vquake_cpu_sweep.py \
    --emulator /path/to/86Box.exe --template /path/to/vquake-vm \
    --roms /path/to/roms --sevenzip '/c/Program Files/7-Zip/7z.exe' \
    --cpu p2-450 --resolution all --jobs 4 --output out/vquake-resolution-sweep
```

`--resolution all` runs 22 cases per supported CPU, covering 320×200, 320×240,
384×288, 400×300, 512×384, 640×400, 640×480, 720×400, 720×480, 768×576, and 856×480.
Pass a list such as `--resolution 320x200 640x480 856x480` to select modes. With
no `--resolution` or `--cpu`, the runner sweeps all CPU profiles at 640×480.
Use `--prepare-only` to check setup without timing a demo.

Use a new output directory each time. `results.csv` records the hardware checks,
score and status for each case. `resolution` is the game's rendering size and
`scanout` is the displayed size after any line doubling. `graph.csv` pairs the
two FPS series in resolution order and leaves missing or invalid scores blank.
The case directories retain console logs, screenshots, and boot diagnostics.
The `completion` column in `results.csv` records how the runner found the score.

The 133 MHz row uses the Mobile Pentium MMX model. The Pentium II rows use a
different motherboard from the MMX rows, so comparisons across those groups
include chipset and memory-system differences. The 866 MHz Pentium III row is
marked unsupported on this branch.

## Debug clock overrides

In debug-menu builds, open **Tools → Vérité Debug → Clock Overrides…**.
RISC, memory, and native pixel clocks can each be forced from 0.1 to 2,000.0 MHz
in 0.1 MHz steps for the current emulator session. Select **Guest PLL** for a
domain to use the guest's latest programming. The pixel override applies to
native scanout. Legacy VGA uses its own timing.

## Shared VRAM timing

The V2200 RISC and PCI share a single 16-byte data buffer. A request for
another data line replaces the previous line. Standalone profiles can
configure a direct-mapped data cache. See V2200 Rev B §2.4.

**Model shared VRAM timing** is enabled by default on the Vérité V2x00 cards.
Native scanout requests discrete FIFO refills paced by the programmed pixel
clock, FIFO size, and active display width. The scheduler uses the latched
frame base and pitch, leaves time for blanking, and gives due refills the bus
between DRAM bursts. A line-doubled row uses one source fetch. MemDiag can
disable CRTC requests. The FIFO timing model follows the consumption-paced
architecture described in [US5767862A](https://patents.google.com/patent/US5767862A/en).

Parameterized spans and area triangles reserve texture, depth, and color
reads and writes against the same DRAM banks as fills, RISC accesses, and
PCI. Draw and triangle scanline pacing overlap the memory budget with pixel
work. Texture footprints estimate contiguous rows from the first texel and
tap count. Noncontiguous spans and masked pixels use estimated traffic.
[US5761720A](https://patents.justia.com/patent/5761720) and
[US5767856A](https://patents.justia.com/patent/5767856) describe the pixel-side
data caches and write accumulation. This model estimates burst costs without
reproducing every cache entry or texel request. The dynarec publishes the
graphics result at the instruction boundary and charges the modeled duration
to the guest clocks.

The board starts with a refresh period of 1,567 MClks and a cost of 7 MClks
per refresh. That is about 15.7 µs between refreshes and 70 ns of service each
at 100 MHz. These are profile estimates. A MemCtl write sets the documented
period in MClks. Scheduled refresh honors blanking and the stop and disable
controls. Physical bank mapping, FIFO watermark and phase, and DRAM times
still require measurements on a fitted board.

**Model native RISC cache timing** is opt-in. It accounts for instruction
fetches, including branch delay slots, and times data loads through the fabric.
Data loads within the most recently timed line run inline. On x86-64, chained
blocks run the same fetch, budget and load-use checks as dispatched blocks.
A register-only self-loop within one ready instruction line can keep guest
registers in host registers across iterations and tally the extra cache hits
at exit. Loops that miss this check still take the normal timed path.
The coherent block path translates instructions from VRAM. A research
profile with noncoherent instruction caching uses the clocked pipeline to
fetch cached instruction words and can still use native execution kernels.

The fabric and draw tests check address-dependent bursts, explicit refills,
programmed refresh, and completion clocks at two memory ratios. The draw
tests also compare interpreter and native results for spans, triangle
scanlines, and fills.

### Previous frame-averaged model

In the Pentium II 450 VQuake sweep, all 22 cases completed 969 frames. At
768×576 the stock-clock model changed the two lookup scores from 28.8/35.6 to
28.1/34.9 FPS. With Vérité lookup and SClk held at 50.113 MHz, the scanout
reservation changed the result from 28.5 to 28.1 FPS at 100.226 MHz memory,
and from 27.3 to 26.0 FPS at 83.522 MHz. The native cache option also measured
28.1 FPS in the 100.226 MHz case.

## Legacy Speedy3D DMA compatibility

Rebel Moon submits some DMA data addresses with two-byte alignment. The card's
**Allow unaligned DMA data addresses** setting is enabled by default in 86Box.
It assembles the requested four bytes from adjacent aligned host reads, then
applies the requested DMA byte swap. Clear the setting to require four-byte
alignment as specified in Rev. B §6. DMA command and link addresses require
eight-byte alignment in both modes. Standalone clients choose the behavior
through `rdv_host_bus.allow_unaligned_payload`. Silicon behavior for unaligned
data addresses is unverified.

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
The native dynarec uses a separate translated-block cache with write invalidation.
The live Force Interpreter switch selects the pipeline's per-instruction
timing and cached reads.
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
issue separately, and debug stepping advances one word at a time. RUN0017
measured the same cached loop duration for opposite-bank, same-bank and
dependent ADDI chains. ADDI followed by ADDI or SUBI issues separately in
both backends. Other scalar pairing rules remain provisional.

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

See the RUN0017 comparison for the physical V2200 cases covered. Complete
driver compatibility, full perspective/textured triangles, and V2100
behavior remain unverified.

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
