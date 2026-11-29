# RDV2X — Rendition Vérité V2100/V2200 reconstruction

## Current status (28 November 2026)

86Box registers a generic Vérité V2200 and PCI profiles for the Diamond
Stealth II S220 and Hercules Thriller 3D. They boot with their own option ROMs
and support legacy VGA, native scanout, PCI DMA, and an x86-64 or ARM64 RISC
recompiler. The graphics backend implements all nine fill instructions and supports
textured draws, depth testing, blending, and triangle rasterization. The native
RAMDAC palette also supports the Win9x driver's gamma and color-temperature controls.
See the [renderer capability matrix](docs/RENDERER_CAPABILITIES.md) for supported modes.

Video input accepts still images, animated GIFs, video files, and network streams
through FFmpeg. Local videos and GIFs loop, and changing sources takes effect
without resetting the guest. The optional VPX 3225D video pixel decoder exposes
the register and field controls used by the Genoa V-CAM driver. See the
[video input setup and decoder limits](src/video_input/README.md).

### Physical V2200 validation

- **RUN0017** supplied the 4,096 reachable reciprocal seeds used by the adapter.
  All 4,130 sampled reciprocal results and all seven tested raster and depth
  buffers matched. The timing tests also calibrated scalar issue, the native
  load-use interlock, and VRAM data reads.
  The [patent-based generator](docs/SEED_ROM_PATENT.md#v2200-generator-verified-against-run0017)
  reproduces every captured seed from integer arithmetic.
- **RUN0018** measured 24 RISC clocks per 32-byte instruction-cache refill at
  equal memory and core clocks. The emulator matched all five warm-pass medians
  after the Timer counting fix.
- **RUN0020** calibrated mixed instruction-fetch and data-read stalls, VRAM row
  timing, and asynchronous SGRAM fills. The emulator replayed all 455 cases at
  the card's measured boot-clock setting of about 7.159 MHz for both core and
  memory. With scanout off, mixed-access overhead was 12.76 cycles per strided
  load in 86Box versus 12.01 on the card. Alternating reads 2 KiB apart take
  about 7% fewer cycles in 86Box, while a warm 512-pixel fill takes 160.5 cycles
  versus 152 on the card. The exact bank mapping, refresh timing, and short-fill
  launch delay remain open.

See the [validation ledger](docs/VALIDATION.md) for test conditions and cycle
tables. Physical measurements so far cover one V2200 rev 06 board. V2100 shares
the standalone model and still needs hardware validation. V1000 uses its own
implementation in 86Box.

The [V1000 implementation notes](../v1000/README.md) record the differences
found by replaying Rendition's original diagnostics on both generations.

### VQuake after RUN0020

VQuake 1.08 beta 1 completed the 969-frame `demo1` at all 11 tested resolutions
with both texture conversion settings on a Pentium II 450 guest. At 640×480 it
reached **32.0 FPS** with `r_surfacelookup 1` (Vérité conversion) and **37.9 FPS**
with `r_surfacelookup 0` (CPU conversion). CPU conversion is sensitive to the
guest CPU, so compare that setting using matched CPU configurations. See the
[sweep procedure](docs/VALIDATION.md#vquake-cpu-and-resolution-sweeps).

**Primary source:** *V2200 Integrated 3D / 2D / Video Accelerator — Technical Specifications (including RISC Programming)*, 1159-001, ECN#0058, Rev B (January 1998), 69 pages.

**Code policy:** Never pretend that an inferred register, synthetic firmware, guessed bus access, statistical microcode transformation, or unimplemented graphics opcode is real silicon. Unknown means error, not a silent NOP. A decoded or dispatchable opcode is not necessarily hardware-execution-complete. Every claim has an evidence ID and a separate fidelity rating.

## Build the standalone core

```sh
cmake -S src/video/rendition/v2x00 -B build/rdv2x -DBUILD_TESTING=ON
cmake --build build/rdv2x --parallel
ctest --test-dir build/rdv2x --output-on-failure
python3 src/video/rendition/v2x00/scripts/verify_evidence.py
```

Run from the top-level 86Box directory, or change the source path to `.` inside
this module. The standalone core uses C11. For a Windows build that also
includes the Qt adapter, use the [MSYS2 UCRT64 build](#msys2-ucrt64-dynarec-build).

## 86Box integration

86Box builds the V2x00 core and exposes the PCI cards by default.
CMake controls these through `RDV2X_FOUNDATION` and
`RDV2X_REGISTER_RESEARCH_CARDS`, respectively.
Install the option ROM for the card you want in the ROM tree under
`video/rendition/`, then select the card in the guest's Display settings.

| PCI card | Chip | Fitted memory | ROM filename |
| --- | --- | --- | --- |
| Rendition Verite V2200 | V2200 | Selectable | `v2200.bin` |
| Diamond Stealth II S220 | V2100 | 4 MiB SGRAM | `stealth_ii_s220.bin` |
| Hercules Thriller 3D | V2200 | 4 or 8 MiB SGRAM | `thriller3d_4mb.bin` or `thriller3d_8mb.bin` |

The Thriller's **Memory size** setting selects TH2204 at 4 MB or TH2218SG
at 8 MB. Each choice loads the corresponding firmware.

The generic card retains the saved configuration ID
`rdv2x_v2200_experimental`. 86Box migrates existing settings sections to the
shorter device name.

The S220 uses Diamond BIOS 1.31, supplied as `PHX2131.ROM`.
The Thriller boards use Hercules BIOS 1.04.141, extracted as complete
32 KiB PCI option ROMs from `FT141_4.EXE` and `FT141_8N.EXE`. Their PLL
settings come from the corresponding guest ROM and driver. The 8 MiB Video
card has the VPX 3225D connected by default.
[Diamond firmware archive](https://vogonsdrivers.com/getfile.php?fileid=321&menustate=0)
· [Hercules firmware archive](https://www.vogonsdrivers.com/getfile.php?fileid=320&menustate=0)
· [Hercules specifications and capture driver notes](https://qsl.net/oh7fes/cameras/hercules.htm).

The device configuration has an **Advanced** tab for driver compatibility.
Its settings start enabled on each card. Select **I know what I'm
doing** to edit them. A warning icon marks settings that differ from their
defaults. Clear an individual setting to use the corresponding datasheet
rule at the next machine reset. See the
[compatibility and discrepancy ledger](docs/COMPATIBILITY.md) for the options,
software affected, verified fixes, and remaining differences.

RISC recompilation and shared VRAM timing are enabled by default. The
**Model native RISC cache timing** option in General is opt-in. Checking it
shows 86Box's accuracy warning. Both 86Box and the standalone core enable host
rendering and scanout workers (`RDV2X_THREADED_PIXELS`) by default.

## Directory structure

```text
src/video/rendition/v2x00/
  include/rdv2x/            # stable C API; no 86Box-specific dependencies
    types.h evidence.h isa.h risc.h memory.h fifo.h dma.h pci.h timing.h
    device.h trace.h
  dynarec/                  # RISC recompiler and x86-64/ARM64 backends
  src/evidence/             # structured claim ledger exposed in C
  src/board/                # lifecycle and board-strap ownership
  src/pci/                  # PCI identification and config/interrupts (Stage 2)
  src/bus/                  # endian-correct local/EPROM/MMIO address space and FIFOs
  src/dma/                  # resumable PCI bus-master command lists
  src/risc/                 # decoder, register file, ALU, pipeline, disassembler
  src/debug/                # cycle/stage traces and differential-debug hooks
  src/display/              # native CRTC/cursor/format conversion and scanout
  src/graphics/             # instruction handoff and partial software rasterizer
  src/memory_controller/    # caches and shared VRAM timing
  src/video_input/          # FFmpeg host sources and VPX 3225D decoder
  tests/                    # no fake hardware-oracle tests
  evidence/                 # machine-readable sources, claims, patents
  docs/                     # architecture, measurements, roadmap, known unknowns
  scripts/                  # evidence lint, UC inspector, report generation
  86box_sources.cmake       # 86Box video library integration
  CMakeLists.txt            # standalone library and CTest
```

Subsystem `README.md` files describe their boundaries. The [20 November checkpoint](docs/IMPLEMENTATION_STATUS_2026-11-20.md) records the earlier integration.

## Design principles

1. **No guessed ROM.** The RISC will not fetch a synthetic instruction sequence. Without a genuine external ROM mapping, it remains host-held; tests can explicitly start guest-supplied code.
2. **No hidden microcode decoder.** ELF program segments and Creative CGL streams are distinct software formats. Any version-specific transform must be fingerprinted, tested and isolated above the device.
3. **No magic C entry points.** Hardware-visible operations happen through MMIO/I/O, DMA and RISC instructions. Host callbacks only supply the bus implementation.
4. **Unimplemented means visible failure.** Missing graphics engines or seed-ROM data return `RDV_ERR_UNIMPLEMENTED`, even when the opcode has an executable dispatch path.
5. **Calibrate timing against hardware.** The validation ledger records measured cases and identifies where arbitration, burst geometry, and scheduling still rely on inference.
6. **V2100 and V2200 are not automatically identical.** Rev B directly documents V2200; V2100 inheritance is explicitly E1 until corroborated.
7. **Original proprietary source remains external.** Never copy the recovered Rendition `WINSPD3D/CSIM` source into redistributed 86Box code.

The V2200 adapter binds the measured reciprocal table with
`rdv_risc_bind_v2200_seed_rom`. Standalone users can supply their own table through
`rdv_risc_bind_seed_rom`. The core also exposes `rdv_risc_bind_pixel_registers`
for SPR writes and `rdv_risc_bind_prefetch` for cache hints.

See `docs/STAGE1B1.md`, `docs/ARCHITECTURE.md`, `docs/EVIDENCE_POLICY.md`, `docs/VALIDATION.md` and `docs/ROADMAP.md` before extending the emulator.

## Historical stage notes

The following stage entries retain their original scope and limitations. Current renderer support supersedes statements below that graphics engines are absent; it does not supersede unresolved hardware-fidelity questions.

## Stage 1B-2 update

See [`docs/STAGE1B2.md`](docs/STAGE1B2.md) for the original research candidate
and [`docs/SEED_ROM_PATENT.md`](docs/SEED_ROM_PATENT.md) for the later
RUN0017-verified generator. This stage introduced `src/risc/hazard.c`,
`src/risc/seed_rom.c`, updated forwarding logic, and regression tests.

## Stage 1B-3 — latency-injection scheduling (new)

`rdv_risc_bind_timing()` accepts an optional deterministic callback for each
instruction-fetch, data-read, data-write or prefetch request. It returns
*additional wait clocks*; zero (the default without any callback) is an
ideal-memory research configuration, **not** the actual V2100/V2200 timing.

The F/D/X1/X2/W pipeline now preserves younger latches through X2 waits,
commits W exactly once, stalls on writeback-output FIFO congestion, and
models the V2200 specification's scalar/vector multiplier launch distinction.
Special-register hazards are measured in issued-instruction distance rather
than elapsed wall clocks. Delay slots survive arbitrary instruction fetch
bubbles. The new `rdv_timing_format()` reports scheduling state.

**No I-cache/D-cache tag RAM, DRAM bank arbitration, DMA/pixel-engine overlap,
true dual-issue, or silicon-calibrated cycle timings are implemented yet.**
See `docs/STAGE1B3.md` before interpreting the trace as a hardware result.

### Trace a raw RISC test image

```sh
./build/rdv2x/rdv2x_trace \
  --raw src/video/rendition/v2x00/tests/fixtures/add_halt_be32.bin \
  --fetch-wait 2 --data-wait 3 --cycles 100 > clock_trace.csv
```

The CSV includes every clock, occupied pipeline PCs, outstanding requests,
issued/retired counts and stall statistics. These are **model outputs**, not
silicon traces. An ELF `.UC` must use a verified ELF loader in later stages.

## Stage 1B-4 — graphics instruction dispatch and formatting

All 40 step/draw/fill/triangle opcode entries now pass through a typed,
evidence-labeled instruction-to-engine boundary. The core captures register
operands, updates selected RISC destinations, serializes conflicting engine
operations, and supports asynchronous graphics after RISC HALT. It does
**not** draw actual pixels or emulate triangle/fill engine internals.

`src/graphics/` now contains individually formatted modules for packet
construction, step, draw, fill, triangle, execution and asynchronous engine
transport. `.clang-format` and `.editorconfig` specify the source format.

See [Stage 1B-4](docs/STAGE1B4.md) and the
[graphics API contract](docs/GRAPHICS_INTERFACE.md). The user-provided
[Vérité reference](https://verite.3d32.org/) is indexed in the source ledger,
but was unavailable for retrieval and has not been treated as verified
evidence.

## Independent release audit

The Stage 1B-4 audit patch adds four corrective regressions and a source review: see [`docs/AUDIT_2026-11-19.md`](docs/AUDIT_2026-11-19.md). No claim of complete rasterization, 86Box card integration, or hardware-cycle fidelity is made.

## Stage 2A memory-fabric research subsystem

The separate `src/memory_controller/fabric.c` and `include/rdv2x/memory_fabric.h` implement a deterministic, **configurable and explicitly uncalibrated** cache/DRAM timing foundation, with RISC integration, external-master requests, write-tag invalidation, and regression tests. See `docs/STAGE2A_MEMORY_FABRIC.md` and `docs/CORRECTNESS_AUDIT_STAGE2A.md`. This is **not** a finished or physically verified memory controller or a registered 86Box graphics card.

## Stage 2B — data-backed cache and experimental V2x00 adapter

The Stage 2B implementation adds a locally coherent cache-payload model,
MemCtl/Diag decoding, separate PCI host-bus scheduling, a portable board
API, incremental host-memory DMA and opt-in 86Box PCI/VGA adapter. Real
BIOS files are required; no synthetic RISC startup ROM is supplied.

**Software-only validation:** nine CTest targets pass with GCC, Clang and
sanitizers; the adapter is syntax-compiled against 86Box headers. A full
86Box executable did not build here because Freetype headers/libraries are
missing. Graphics acceleration, correct native scanout and real hardware
timing remain unimplemented/unverified. See
[`docs/STAGE2B_CACHE_BOARD.md`](docs/STAGE2B_CACHE_BOARD.md).


## Stage 2C: VGA integration (software contract)

The experimental `86box_bridge.c` uses **86Box's existing SVGA core** for
legacy VGA functionality and provides a V2200-specific native/VESA decode
and bank selector. See [docs/STAGE2C_SVGA_BRIDGE.md](docs/STAGE2C_SVGA_BRIDGE.md).
This is not native Vérité scanout or validated guest BIOS POST.

## Stage 2D — Native V2200 scanout for VESA 8-bit modes

The V2200 CRTC now renders the observed `Mode=01`, `CRTCCtl=00001c02`
configuration through 86Box's existing monitor and DAC. A separate native
scanline scheduler provides horizontal and vertical retrace status and
handles VGA/native ownership, while conventional VGA still uses the
existing 86Box `vga_t`/`svga_t`. This is a source-tested **8-bit mode**
implementation and is not a verified end-to-end BIOS boot or a complete
video/raster graphics emulator. See
[`docs/STAGE2D_NATIVE_SCANOUT.md`](docs/STAGE2D_NATIVE_SCANOUT.md).

## Stage 2E — Extended V2200 native scanout

Six documented native scanout formats, two-plane 64×64 cursor and native
cursor DAC ports, stereo frame-base alternation, interlaced field weaving,
line-doubling, and reference/PLL divider and 200 μs settle accounting are
implemented. **Direct-clock straps, DoubleClock phase, DAC cursor two-colour
LUT and interlaced horizontal VSync offset are not hardware verified.**
See [`docs/STAGE2E_EXTENDED_NATIVE_VIDEO.md`](docs/STAGE2E_EXTENDED_NATIVE_VIDEO.md).

## Stage 2E — V2200 BIOS BankSelect byte-lane fix

A real BIOS trace revealed that `BankSelect+2` (I/O offset `0x76`) receives
successive byte writes to select 64 KiB VESA pages. An earlier audit wrongly
rejected those writes, leaving only the first 64 KiB of a 307,200-byte
native framebuffer addressable. This release fixes the host-register merge
and adds a full 640×480 framebuffer coverage regression. See
[`docs/V2200_BIOS_BANKSELECT_FIX.md`](docs/V2200_BIOS_BANKSELECT_FIX.md).

## MSYS2 UCRT64 dynarec build

Run `bash scripts/build_verite_ucrt64.sh` from the 86Box source root in an
MSYS2 UCRT64 shell. It builds and tests the standalone core, runs the
`rdv2x_jit_profile` benchmark, and links the Qt executable. The standalone
benchmarks exercise arithmetic loops, VRAM store loops, and exact invalidation
checks with 2,048 resident code blocks.

Set the environment variable `RDV2X_DEBUG_MENU=ON` before running the script
to enable the optional Qt debug menu. Open **Tools › Vérité Debug › Dynarec
Settings** to force the interpreter, toggle block chaining, self-loop
compilation, or IR optimization, and change the maximum number of instructions
compiled per block. Changes take effect on the next device tick, flush the
native code cache, and last for the emulator process. Enable the per-device
RISC dynarec setting to switch back to native execution. **Log Dynarec Statistics** writes
lifetime counters for the active card to the 86Box log. Use `-L path` to
capture the log in a file.

The standalone differential suite finds the EPROM if `roms/video/rendition/v2200.bin`
is present in the source tree at configure time. Set `RDV2X_TEST_ROM` to its
full path when keeping the ROM elsewhere. `RDV2X_TEST_UC_2D` and
`RDV2X_TEST_UC_3D` add optional driver microcode fixtures. The native RISC
and fast graphics paths use the board's permissive timing model. Strict
hazard checking uses the five-stage pipeline.
