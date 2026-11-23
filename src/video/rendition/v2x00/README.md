# RDV2X — Rendition Vérité V2100/V2200 reconstruction

**Current status (20 November 2026):** The V2200 research board binds a functional partial software renderer: all nine fill opcodes, scalar/vector step state, parallel and parameterized draw, direct-color pixel conversion, nearest affine textures, depth/alpha, blending and DDA triangle coverage. See the precise [renderer capability matrix](docs/RENDERER_CAPABILITIES.md), including reconstructed rounding and explicit unsupported modes. A full MSYS2 MINGW64 86Box build has run a genuine V2200 BIOS and VBE/raw-fill diagnostics; this is software integration evidence, not physical-chip conformance or proof of accelerated Windows-driver compatibility. V2100 behavior and silicon timing remain unvalidated. The existing V1000 implementation remains separate.

For the full integration results, timing assumptions and remaining work, see [the implementation checkpoint](docs/IMPLEMENTATION_STATUS_2026-11-20.md). From the 86Box root, bash scripts/build_verite_mingw64.sh builds both the core tests and the experimental adapter in MINGW64.

**Primary source:** *V2200 Integrated 3D / 2D / Video Accelerator — Technical Specifications (including RISC Programming)*, 1159-001, ECN#0058, Rev B (January 1998), 69 pages.

**Code policy:** Never pretend that an inferred register, synthetic firmware, guessed bus access, statistical microcode transformation, or unimplemented graphics opcode is real silicon. Unknown means error, not a silent NOP. A decoded or dispatchable opcode is not necessarily hardware-execution-complete. Every claim has an evidence ID and a separate fidelity rating.

## Build the independent Stage-1 core

```sh
cmake -S src/video/rendition/v2x00 -B build/rdv2x -DBUILD_TESTING=ON
cmake --build build/rdv2x --parallel
ctest --test-dir build/rdv2x --output-on-failure
python3 src/video/rendition/v2x00/scripts/verify_evidence.py
```

Run from the top-level 86Box directory, or change the source path to `.` inside this module. C11, no external dependencies. The current Windows validation uses the MSYS2 **MINGW64** login shell and GNU 16.2 targeting `x86_64-w64-mingw32`; UCRT64 is not the selected build environment. Compiler temporary files must be placed in a writable workspace directory. Earlier Linux runs are historical validation records.

## 86Box integration (opt-in research cards)

`RDV2X_FOUNDATION=ON` compiles the portable core into 86Box. `RDV2X_REGISTER_RESEARCH_CARDS=ON` enables the experimental board registrations. The board binds the pixel SPR container and partial software graphics backend. A compatible external option ROM and machine configuration are required; firmware is not fabricated or bundled. These flags enable a research implementation and do not establish full V2100/V2200 or guest-driver compatibility.

## Directory structure

```text
src/video/rendition/v2x00/
  include/rdv2x/            # stable C API; no 86Box-specific dependencies
    types.h evidence.h isa.h risc.h memory.h fifo.h dma.h pci.h timing.h
    device.h trace.h
  src/evidence/             # structured claim ledger exposed in C
  src/board/                # lifecycle and board-strap ownership
  src/pci/                  # PCI identification and config/interrupts (Stage 2)
  src/bus/                  # endian-correct local/EPROM/MMIO address space and FIFOs
  src/dma/                  # resumable PCI bus-master command lists
  src/risc/                 # decoder, register file, ALU, pipeline, disassembler
  src/debug/                # cycle/stage traces and differential-debug hooks
  src/display/              # native CRTC/cursor/format conversion and scanout
  src/graphics/             # instruction handoff and partial software rasterizer
  src/memory_controller/    # cache snapshots and inferred memory scheduling
  src/video_input/          # reserved: capture interface
  tests/                    # no fake hardware-oracle tests
  evidence/                 # machine-readable sources, claims, patents
  docs/                     # architecture, measurements, roadmap, known unknowns
  scripts/                  # evidence lint, UC inspector, report generation
  86box_sources.cmake       # opt-in 86Box object source integration
  CMakeLists.txt            # standalone library and CTest
```

Subsystem `README.md` files describe their boundaries; `video_input` remains reserved. Current renderer support is listed in `docs/RENDERER_CAPABILITIES.md`. Earlier stage documents describe historical checkpoints, not the current feature inventory.

## Design principles

1. **No guessed ROM.** The RISC will not fetch a synthetic instruction sequence. Without a genuine external ROM mapping, it remains host-held; tests can explicitly start guest-supplied code.
2. **No hidden microcode decoder.** ELF program segments and Creative CGL streams are distinct software formats. Any version-specific transform must be fingerprinted, tested and isolated above the device.
3. **No magic C entry points.** Hardware-visible operations happen through MMIO/I/O, DMA and RISC instructions. Host callbacks only supply the bus implementation.
4. **Unimplemented means visible failure.** Missing graphics engines or seed-ROM data return `RDV_ERR_UNIMPLEMENTED`, even when the opcode has an executable dispatch path.
5. **Forwarding and timing are not presumed accurate.** Pipeline occupancy exists, but cycle timing is `E1/F2` until physical measurements.
6. **V2100 and V2200 are not automatically identical.** Rev B directly documents V2200; V2100 inheritance is explicitly E1 until corroborated.
7. **Original proprietary source remains external.** Never copy the recovered Rendition `WINSPD3D/CSIM` source into redistributed 86Box code.

Stage 1B-1/1B-2 interfaces: `rdv_risc_bind_seed_rom` (requires authentic 8192-word reciprocal table), `rdv_risc_bind_pixel_registers` (SPR writes), and `rdv_risc_bind_prefetch` (cache hint request). Without the seed table, `seedsr` fails explicitly. Without a pixel sink, SPR fails explicitly. Prefetch is not a fabricated cache implementation.

See `docs/STAGE1B1.md`, `docs/ARCHITECTURE.md`, `docs/EVIDENCE_POLICY.md`, `docs/VALIDATION.md` and `docs/ROADMAP.md` before extending the emulator.

## Historical stage notes

The following stage entries retain their original scope and limitations. Current renderer support supersedes statements below that graphics engines are absent; it does not supersede unresolved hardware-fidelity questions.

## Stage 1B-2 update

See [`docs/STAGE1B2.md`](docs/STAGE1B2.md) and [`docs/SEED_ROM_PATENT.md`](docs/SEED_ROM_PATENT.md). The generated seed ROM is a **mathematical patent-inspired candidate**, not a hardware dump. The core does not automatically bind it. New sources: `src/risc/hazard.c`, `src/risc/seed_rom.c` and updated register-file/forwarding logic. New regression executable `rdv2x_stage1b2_tests` and optional Python seed generator CTest. Use `python3 scripts/generate_seed_rom.py --output-dir ./seed-studies` explicitly.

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

The build script enables `RDV2X_DEBUG_MENU` by default. Set the environment
variable `RDV2X_DEBUG_MENU=OFF` to omit the menu. With the option enabled,
open **Tools › Vérité Debug › Dynarec Settings** to force the interpreter,
toggle block chaining, self-loop compilation, or IR optimization, and change
the maximum number of instructions compiled per block. Changing settings
takes effect on the next device tick, flushes the native code cache, and
lasts for the emulator process. The per-device RISC dynarec setting must be
enabled to switch back to native execution. **Log Dynarec Statistics** writes
lifetime counters for the active card to the 86Box log. Use `-L path` to
capture the log in a file.

The standalone differential suite automatically uses the bundled V2200 EPROM.
Set `RDV2X_TEST_ROM` to substitute a ROM or `RDV2X_TEST_UC_2D` and
`RDV2X_TEST_UC_3D` to add optional driver microcode fixtures. The native RISC
and fast graphics paths use the board's permissive timing model. Strict
hazard checking uses the five-stage pipeline.

### Upstream V2200 integration

The 86Box integration registers only the experimental V2200 PCI card. Shared
V2x00 model code remains available to the standalone core and its tests.
Place a V2200 option ROM at `video/rendition/v2200.bin` under an 86Box ROM
search directory. For the standalone EPROM regression, set `RDV2X_TEST_ROM`
to the full path to that ROM. ROM images are distributed separately.
