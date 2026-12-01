# Vérité V1000 implementation notes

Cacodemon345 wrote the V1000 PCI/VGA, Bt485 RAMDAC, DDC, native scanout and
serial PLL code adapted for the shared RVUX core. The board code comes from
[his V1000 branch at a6e91442](https://github.com/Cacodemon345/86Box/commit/a6e91442).

## 86Box device

Select **Rendition Vérité V1000** on a PCI machine and provide the 32 KiB
Phoenix option ROM as `roms/video/verite/phx49.rom`. The board runs the RVUX
V1000 profile and software pixel engine synchronously at the board's
25 MHz RISC clock. The serial pixel PLL is independent of that clock.
The RISC starts held, and the guest can load and start microcode through
the native debug ports. A Creative CGL RISC boot ROM is still unavailable.

Use **Configure** to set VRAM size, RISC dynamic recompilation, rendering and
driver compatibility. The defaults are 4 MiB of VRAM and dynamic recompilation.
Driver compatibility options are enabled by default. Select 2 MiB to run
diagnostics for that memory size.

The original 4 MiB `RELDIAG5` guest suite completes at Pentium II 450 MHz
after advancing the visual prompts. Native CRTC counters reach zero on the
last line or character clock of each phase. The earlier capture of a solid
pink frame came from the suite waiting for that zero before the VGA tests.

The fresh guest log `LOG/EMU` records all 2,790 `TRALU` words matching,
successful DMA tests and zero comparison errors with either the interpreter
or the dynarec. The archive's `LOG/1` contains the hardware reference.
Both execution paths match all 321,900 reference words across the 114
direct replay fixtures.

The Doom-named Mode X fixture `VGA/DOOM.VGA` contains a 320×200
diagnostic color chart. An isolated VGA replay matches all 64,000
framebuffer bytes. The full suite's 640×400 capture also matches the
decoded chart pixel for pixel.

The adapter schedules DMA on the board clock with the shared fabric.
**Model experimental RISC cache timing** enables the SDK-backed topology
of 2 KiB with 32-byte instruction lines and 2 KiB with 8-byte data lines.
EDO and cache timing remain uncalibrated. The shared dynarec uses native
RISC execution kernels within the cycle scheduler during experimental cache
timing and active DMA. The scheduler preserves the order of FIFO delivery
and instruction issue. Nested transfers in delay slots also use the
cycle-by-cycle scheduler.

On Windows 95 OSR2, the inbox driver (4.03.00.2030) reaches a 640×480,
16-bit desktop with 4 MiB of VRAM. DirectX 6.1 DxDiag displayed the
windowed rectangles and both windowed and full-screen bouncing boxes.
The hardware Direct3D pass drew the spinning cube with continuous face
edges in the captured frames. The software pass showed occasional black
gaps along cube edges.

Quake II rendered a textured demo scene through the `ref_v1k` beta 5
RRedline renderer with the matching V1000 reference driver and runtime
from the Rendition SDK. The inbox driver returned “Cannot get board info”
from `VL_OpenVerite`. The Creative driver attempted a RISC ROM read at
`0xfff11000` during startup and reached a memory fault with the supplied ROMs.

A build of the PRISM3D Speedy3D probe with V1000 PCI discovery and
board-specific display setup completed 60 frames at 640×480 RGB565 on
both cards in the same Pentium II 450 MHz setup.

| Adapter | Guest seconds | Host wall seconds | Host process CPU seconds |
| --- | ---: | ---: | ---: |
| V1000 interpreter | 2.25 | 18.55 | 18.89 |
| V1000 dynarec with clocked DMA | 1.25 | 5.74 | 6.03 |
| V2200 default execution path, earlier run | 1.25 | 3.14 | 3.27 |

Each row is one run, timed from launching the demo through its
60-frame completion message. A separate VQuake 1.08 run paired with the
September 1996 Speedy3D SDK microcode entered 640×400 native mode and
stayed black.

## Fixture analysis

The 1996 Rendition `RELDIAG5` suite labels `DIAG4M9` for the 4 MiB V1000
mask steps X and Y. Its archived reference words are the starting point
for a V1000 core. The same payloads have been replayed on the V2200 and on
the linked V1000 branch at `27bce6f169caede1c62a743d77968ffc4a9e5667`.
The [baseline comparison](../v2x00/docs/V1000_DIAGNOSTIC_COMPARISON.md)
records the individual results. The [residual audit](../v2x00/docs/V1000_DIAGNOSTIC_RESIDUALS.md)
records controls that isolate the causes.
The [current V1000 replay](RELDIAG5_RESULTS.md) tests the newer
`bfb1a3660` revision and records V1000-specific repair controls.

## RISC and board behavior

| Area | V1000 fixture or replay evidence | V2200 contract |
| --- | --- | --- |
| Taken jumps in a delay slot | `TRALU` begins with a chain of jumps whose delay slots contain other jumps. The linked core completes it with `PC` and next `PC`. Replacing the entry chain with a legal jump preserves all of that core's FIFO output. | Rev. B §2.5 excludes jumps in jump delay slots. The original `TRALU` faults at `0x14`. |
| Reciprocal seed | All 28 `TRALU` output mismatches on the linked V1000 are reads of the seed register. Its exact-division approximation differs from the archived seed values. | The captured `RUN0017` V2200 table matches all 30 seeds exercised by `TRALU` after the entry edit. Other V1000 seed values still need independent validation. |
| Repeated draw writeback | The tests expect iterated values in the RISC destination pairs after `rdraw`. The compatibility control uses `S2 + Cnt × S1` for each pair. It matches `PET111B`, `PETST11S`, `PETEST4`, `PETEST40`, `PETEST41`, `PETEST8`, `PETEST8A`, `PETEST8X`, and `PETEST13`. For example, `PETEST13` subtracts 40 from X after a 40-pixel draw. | Rev. B §2.9 leaves the RISC registers unchanged on `rdraw`. Four earlier microcode edits remove explicit compensation in the scanline and BIK probes. |
| PCI and host FIFO | The linked V1000 boots using PHX49 and the original DOS diagnostic reaches `TRALU`. Its guest output file stays empty in the timed run with either RISC worker setting. Its direct core supplies all 2,790 FIFO words. | The V1000 DOS diagnostic stops at `vInquirePCI` on the V2200. Direct replay supplies the same input payload after PCI discovery. |

The entry sequence and the host FIFO handoff are separate tests. A working
V1000 core should pass the entry sequence with the original payload and
complete the guest's programmed I/O and DMA path as well.

## Pixel engine

| Area | V1000 fixture behavior or remaining question | V2200 contract or control |
| --- | --- | --- |
| Scissor | The original out-of-range and high-bit cases use wider bounds. A full-width scratch control matches `PET103D` and reaches 131/132 in `PET103A` and 70/72 in `PET103K`. The remaining edge cases need silicon tests. | Rev. B §4 uses 12-bit scissor fields and limits destination coordinates to `[0, 2048)`. |
| Packed parallel source | In `PET104B` a 32-bit parallel Replace writes the packed foreground word, including when `DstBGR` is set. This also accounts for part of `PET107B` and `PET119`. | Rev. B §4.9 specifies native destination lanes for parallel foreground data. The packed path can share this rule. |
| Parallel constant destination | `PET105A` expects two different 565 operands from one packed `DstColor` word. The same control contributes 64 matches in `PET107B` and 100 in `PET119`. `PET107B` still differs in 271 words after both packed controls. | Rev. B §4.12 defines canonical ARGB for `DstColor`. Keep the V1000 parallel-lane convention explicit. |
| Scalar BGR logical operations | The XOR and XNOR fixtures combine operands in destination order. | Scalar `DstColor` stays canonical for blending. The pack into the native destination format precedes the logical operation and plane mask. This explains the 14 BGR constant-color regressions. |
| 8-bit BGR and chroma key | Several archived packed BGR and point-sampled chroma-key probes validate these paths. Exact results and remaining cases are in the comparison. | Preserve the RGB332 component widths in BGR order and use the Rev. B transparency behavior for textured draws and parallel byte enables. |
| Fog precision | `PET106` and `PETEST9` match with rounded Q8 weights `f/256` and `(256-f)/256`, including `f=255`. | Rev. B §4.11 specifies no fog at `f=255`. Retain that endpoint for V2200. |
| YUV conversion ties | With their draw-coordinate edits, `BIK422`, `BBIK422`, and `PET123` match the archived words after lowering the conversion bias by one. In both BIK probes every previously differing channel was on an exact `/255` boundary. | Rev. B §4.15 specifies `+128` and floor division. The `+127` control measures the V1000 reference and leaves physical V2200 ties unmeasured. |
| Bilinear YUV | `BBIK422` matches staged horizontal and vertical rounding with the YUV tie control. The linked V1000 branch's single four-tap rounding leaves extra differences. `CR_YUV10` still differs at filtered samples, and the two wider-fraction controls do not reproduce it. | Test filter precision and conversion precision independently. |
| Modulate and decal | Rounded Q8 modulation matches all `PLANET2` words and improves `PET114A` and `PET114F`. The decal controls leave residuals in `PET114A`, `PET114C`, and `PET114F`. | Rev. B describes the operations without specifying the full internal precision. The current V2200 uses normalized `/255` arithmetic. |
| Packed alpha dithering | `PET112` matches when the dither offset also contributes to alpha quantization in 4444 and 1555. | Rev. B §4.8 gives color dither equations. Alpha dithering remains unverified on V2200. |
| Texture-coordinate and filter edges | `PTST18A` has three residual samples at extreme perspective coordinates. `PETEST14` has two one-step differences in filtered, dithered 565 output. | Use independently measured V1000 and V2200 results to resolve arithmetic precision, overflow, wrapping, and clamping. |

Sources include the archived Rendition `RELDIAG5` payloads, the [V2200
Technical Specification, Rev. B](https://vgamuseum.info/images/doc/rendition/v2200_technical_specifications.pdf),
and the [tested V1000 comparison revision](https://github.com/Cacodemon345/86Box/commit/27bce6f169caede1c62a743d77968ffc4a9e5667).
