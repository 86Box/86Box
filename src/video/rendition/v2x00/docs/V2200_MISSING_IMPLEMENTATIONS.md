# Rendition Vérité V2200 — Missing Implementations & Spec Conformance Audit

**Source of Truth**: *V2200 3D/2D Graphics and Video Processor — Technical Specifications* (`1159-001; ECN# 0058; Rev B 1/98`, 69 pages).

**Target Tree**: `src/video/rendition/v2x00/`

**Machine-Readable Index**: [V2200_MISSING_IMPLEMENTATIONS.json](file:///c:/Users/Clara/Downloads/Verite-V2200-Win95-Graphics-Fixed-Full-Source/86Box/src/video/rendition/v2x00/docs/V2200_MISSING_IMPLEMENTATIONS.json)

---

## 1. Visual Bug Root-Cause Mapping (User Screenshots)

| Screenshot | Guest App / Symptom | Root Cause IDs | Status | Exact Mechanism & Fix |
| --- | --- | --- | --- | --- |
| `media_1795199397098_ff9cc2be.png` | **Win95 Mystify (`ssmyst.scr`)**: Only 1 isolated dot per polygon vertex; zero diagonal lines. | `SEED-001`, `TRI-001` | **Implemented** | `PolylineSolid` uses `STEP Q` + signed `mulsr*` to compute line slopes. `seed_rom.c` used `1ULL << 63` instead of `1ULL << 62`, making every reachable seed entry **negative** (`bit 31 = 1`, `[0x80000000, 0xFFFE0000]`) and 2× too large. Pixel 0 landed at the vertex; pixels `1..N` jumped off-screen and were scissored away. Fixed to positive signed Q31 `(1ULL << 62) / highest_input` in `[0x40000000, 0x7FFFFFFF]` and updated `RDV_SEED_Q31_SCALE_OFFSET` from `7` to `6`. |
| `media_1795199411734_5ba80a61.png` | **Win95 Béziers (`ssbezier.scr`)**: Curved polylines rendered as isolated vertex dots except strictly horizontal segments (`dy == 0`), which rendered solid. | `SEED-001`, `TRI-001` | **Implemented** | Same `SEED-001` negative/2× reciprocal bug broke every sloped segment (`dy != 0`), while horizontal segments (`dy == 0`) multiplied by `0` or used solid fill and drew normally. Fixed by `SEED-001` + `TRI-001`. |
| `media_1795199425451_a4ea46fd.png` | **Win95 Verite 16×16 Taskbar Icon (`MonoSourceBlt`)**: Every odd scanline (rows 1, 3, 5, 7, 9, 11, 13) had solid black horizontal stripes across the transparent icon background. | `PIPE-001` | **Implemented** | **PDF §2.10 p19** requires the current triangle to finish before the RISC modifies Pixel Engine state. `memory_ops.c` previously ran `spr` while `graphics_tri` was still active: row 1's `spr Pattern` reset `PatOffset = 0`, then row 0's remaining `TRI` pixels overwrote `pixel_state->words[13] = 16`, making row 1 read the zero-padded low 16 bits of the 32-bit pattern word. Fixed by draining `r->graphics_tri` and `r->graphics_draw` via `rdv_graphics_poll()` before `sprii`/`spri`/`spr`. |

---

## 2. Audit & Implementation Status

| ID | Area | Severity | Spec Reference | Status | Summary of Implementation |
| --- | --- | --- | --- | --- | --- |
| `PIPE-001` | RISC / Pixel Sync | Critical | §2.10 p19, §4 p28, §4.7 p33 | **Implemented** | `memory_ops.c`: `sprii`/`spri`/`spr` (`0x4e`/`0x4f`/`0x5f`) now drain active `graphics_tri` and `graphics_draw` via `rdv_graphics_poll()`. |
| `SEED-001` | Reciprocal Seed ROM | Critical | §2.3 Table 2.3a fn `*` p8, §3.5 p26 | **Implemented** | `seed_rom.c`, `generate_seed_rom.py`: switched from `2^63` to positive signed Q31 `2^62` (`[0x40000000, 0x7FFFFFFF]`, 15 mantissa bits); `software_perspective.c`: `RDV_SEED_Q31_SCALE_OFFSET = 6`. |
| `SEED-002` | Perspective Profile | High | §2.10 p20 | **Implemented** | `86box_bridge.c`: defaults V2200 `perspective_profile` to `RDV_PERSPECTIVE_PATENT_CANDIDATE` (or `MATH_REFERENCE` when configured) so bound candidate seeds work for 3D perspective texturing. |
| `TRI-001` | Triangle Engine | High | §2.10 Tables 2.10e-f pp18-19 | **Implemented** | `software_draw.c`, `software_triangle.c`: implemented `decreasing == 1` (`dX[0]`) downward walks, 0-pixel empty intervals, skipped unused `YBot` on `span`/`dot`, added X subpixel correction on `span_tick`, removed span-gradient/X-subpixel correction from `line_tick` and `aaedge_tick`. |
| `TRI-002` | Triangle `DrawCtl` | High | §2.10 Tables 2.10b-c p17, p19 | **Implemented** | `software_triangle.c`, `software_draw.c`: gated `Z/Q/U/V/D/A/S/F` gradient iteration on `DrawCtl` bits 4..11, preserved constant values when disabled, and fixed `DrawCtl` mask `0x5f3bu` → `0x5ffbu` (which previously rejected `U`/`V` iterate bits 6 & 7). |
| `TRI-003` | Textured `TRI` & `SwapUV` | High | §2.10 pp17-19, §4.1-4.2 pp30-31 | **Implemented** | `software_draw.c`: allowed `SwapUV = 1` in `capture_uv_mask()` and captured U/V masks for textured V2000 triangles from `SrcMask`/`SrcMode`. |
| `DRAW-001` | Parameterized `rdraw` | High | §2.9 pp14-15, Table 2.9c | **Implemented** | `software_draw.c`, `software_graphics.h`: implemented odd-`pair1` automatic `±1` `XShadow` stepping (`X`, or `Y` for `pair1=15`) and 1-pixel pipelined `Q`. |
| `DRAW-002` | Pixel Mode Validation | Medium | §4.1 p30, §4.14 pp36-37, §4.15 p37 | **Implemented** | `software_draw.c`, `software_pixel.c`: allowed benign texture bits when `SrcFunc == 0`, added parallel ChromaKey discard, allowed ChromaKey on `SrcFmt = 13` (YUV), relaxed `YUV2RGB` format restriction, and relaxed `SpecularEn` on non-triangles / constant `SpecColor`. |
| `DRAW-003` | `DRAW` FIFO Operands | Medium | §2.8-2.9 pp13-15, §3.1 p25 | **Implemented** | `pipeline.c`, `packet.c`: reserved input FIFO words for `RDV_IC_DRAW` source banks and read via `rdv_risc_read_forwarded()`. |
| `PIXEL-001` | 4-bit Indexed Textures | High | §4.1 Table 4.1 p29 | **Implemented** | `software_pixel.c`: fixed `palette_format = format - 4u` (mapping 8/9/10 to 565/4444/1555). |
| `PIXEL-002` | ChromaKey Matching | High | §4.14 Table 4.14 pp36-37 | **Implemented** | `software_pixel.c`: removed duplicate 8/16-bit replication and replicated the selected texel's `Y` byte for 4:2:2 YUV ChromaKey comparison. |
| `PIXEL-003` | U/V Clamp, Fog, Filter | High | §2.6 p12, §4.1 Table 4.1 p30 | **Implemented** | `software_pixel.c`: signed `int32_t` U/V clamping to `[0, Mask]`, signed fog `F` saturation to `[0, 255]`, and enabled bilinear filtering with `ChromaBlackYUV`. |
| `FILL-001` | Fill Engine | High | §2.11 pp21-23, Tables 2.11a-c | **Implemented** | `software.c`, `packet.c`, `pipeline.c`: fixed `cbrush16` word count (`4u * bpp`), forwarded `fill_registers[0..15]`, and allowed non-FIFO constant/segmented registers for `S1`/`S2`/`D`. |
| `RISC-001` | RISC Regs & Interrupts | Medium | §2.2 Table 2.2b p7, §3.6 Table 3.6 p27 | **Implemented** | `register_file.c`, `86box_bridge.c`: added `%56` (`msk12 = 0xFFFFF000`) & `%57` (`msk11 = 0xFFFFF800`), ignored RO register writes, computed `riscintr[31]`, and wired `VertIntr` to `risc.riscintr |= 1u`. |
| `CTX-001` | Context Switch & MMIO | Medium | §5 Table 5 p38, §5.15 p48, §7 p51, §8 p53, §10 p56 | **Implemented** | `software_draw.c`, `board_bus.c`, `86box_bridge.c`: added `StateIndex` 112–125 & 131–133 readback on Host `StateData` (`0x64`) and RISC MMIO (`0xffe00800..0xffe00ff8`), plus RISC MMIO for Palette/Cursor (`0xffe00580..0xffe005f8`), `PClkPLL` (`0xffe00600`), `SClkPLL` RO (`0xffe00620`), and VideoIn/`WriteIntr` (`0xffe00680..0xffe006e0`). |
| `BOARD-001` | Board, PCI, Palette, CRTC | Medium | §5.5, §5.9, §5.14, §6, §7, §8, §11 | **Implemented** | `address_space.c`, `board_bus.c`, `86box_bridge.c`, `native_crtc.c`: added `WriteIntr0`/`WriteIntr1` watchpoints (host + RISC/GPU writes), PCI `0x50` R/W, independent `PixelIdle`/`FillIdle` in `Status` (`0x4a`), `DMA_En = 0` pause cleanup, Palette `Status` (`0xba`) & `VGAStatus` (`0xbb`), and CRTC `FrameSwitched` vblank semantics. |
| `VIN-001` | Video input | Medium | §8 | **Decoded fields supported** | The Qt card can feed video files, animated GIFs, still images, or network streams into the guest-programmed field buffers. Pin-level and VBI input remain pending. |
| `EXT-001` | External Hardware Pins | Low | §3.5, §5.10, §5.14, §9 | **Deferred (External HW)** | Digital `VOut`, external `XBus` `Device1` (`0xf0..0xff`), monitor DDC I2C responses, and physical V2200 silicon 8192-word Seed ROM dump. |

## Follow-up vQuake / Speedy3D / Scanout & Performance Fixes

| Area | Status | Details |
|---|---|---|
| Perspective `Q = 1.0` (`0x01000000`) & `seedsr`/`f2i` edge cases | **Implemented** | Removed `0x00ffffff` Q cap in `software_perspective.c`, saturated grazing quotients, handled signed `seedsr` shifts (`S2 == 0`, negative/`>30`), and non-faulting `f2i` in live hardware mode. |
| Live-board hardware permissive profile | **Implemented** | Disabled `strict_hazards` on live 86Box board (init + `SoftReset`), added `rdv_pixel_registers_apply_hardware_defaults()` / `rdv_software_graphics_apply_hardware_defaults()`, allowed constant discard `D = %0`, single-channel `R` draws, `pair2[0..7]`, blend factors `12..14`, alignment masking on `pre`/`lv`/`sv`/`draw`, and power-of-two VRAM wrapping. |
| Microcode loader, DMA & RISC palette | **Implemented** | Synchronous `HoldRISC`/`StepRISC` drain before `StateData` access, DMA `{0, 0}` list terminator + `dma_bm_read()`, and RISC 32-bit `sw` expansion to 3 RGB bytes on `PaletteData` (`0xffe00588`). |
| VGA RAMDAC & `CRTCCtl.LineDouble` scanout | **Implemented** | Restored `RAMDAC_6BIT` on Native → VGA transitions; fixed `LineDouble` (bit 17) to repeat VRAM rows (`y >> 1`) within `CRTCVert.Active` lines and horizontally double low-res widths (`320×200` → `640×400` instead of `320×800` half-black). |
| Emulation throughput | **Implemented** | Disabled `RDV86_TRACE_LEGACY_VGA` by default in `build_verite_mingw64.sh` (eliminating ~100M `snprintf()`/sec), raised active timer quantum `1 µs → 50 µs` and display timer to 1/scanline, moved `rdv_graphics_packet` to end of `rdv_latch` (`latch_move`/`latch_clear`), eliminated per-`step` 2.4 KB struct copy, and batched 64 pixels/tick in live hardware draw/triangle mode. |
