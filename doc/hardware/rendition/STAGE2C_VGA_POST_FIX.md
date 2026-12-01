# V2100/V2200 Stage 2C — VGA POST black-screen repair

**Status:** software defect confirmed and patched; guest BIOS POST **not**
re-run in this build environment. Evidence IDs: RDV-EVID-059 and RDV-EVID-060.

## Root cause: wrong 86Box VGA integration layer

`86Box/src/video/vid_svga.c` implements generic SVGA sequencer, graphics,
attribute, DAC and scanout helpers. It **does not implement indexed VGA CRTC
I/O at ports 03D4h/03D5h**. Those accesses, their mono aliases at 03B4h/03B5h,
CRTC write protection and start address registers live in 86Box's
`src/video/vid_vga.c`, in `vga_in()` and `vga_out()`.

Stage 2C instantiated `svga_t` directly and delegated guest VGA I/O to
`svga_in()`/`svga_out()`. A BIOS could execute CPU-side normally but failed to
program its display timing registers. The `svga_t` renderer initially starts at
`svga_render_blank` and depends on valid CRTC and attribute programming to
select a text/graphics renderer.

## Repair

- Embed `vga_t` and continue using its `svga` member for shared VRAM, VGA
  planes and 86Box scanout. No custom VGA rasterizer or shadow CRTC.
- Dispatch guest VGA ports through `vga_in()`/`vga_out()` while preserving
  the chip-specific read-only 03DEh/03DFh registers.
- Forward **the board pointer**, not `vga_t`, from the registered I/O callbacks
  and from `svga_init()`, and translate to `&board->vga` before calling 86Box.
- Preserve GDC6 bank-mapping update logic and the VRAM-cache invalidation
  wrappers.
- Remove the mono 03A0h window when VGA decode is disabled; restore it if
  VGA resumes with monochrome mode selected.
- Disable SVGA's own timer and memory mappings before freeing buffers in
  both normal teardown and failed initialization, and release the real x86
  ROM image on shutdown.

## Verification

`tests/test_86box_vga_crtc.c` compiles **the original 86Box vid_vga.c** with
only external SVGA/platform services stubbed; it verifies color CRTC index and
data port readback, display address latch, protected registers, and mono
aliases. `scripts/rendition/test_86box_vga_bridge.py` independently verifies callback
routing in the actual experimental card source. Both run in CTest when the
checkout is available (the CRTC C test requires Linux and GCC or Clang).

The normal RDV2X tests remain in place. The 86Box-facing device also compiles
with warnings treated as errors. A complete 86Box executable or graphical
BIOS boot **has not** been tested in this environment.

## Retesting in 86Box

Provide the actual V2100 or V2200 **x86** option ROM expected by your selected
research card, at `roms/video/rendition/v2100.bin` or
`roms/video/rendition/v2200.bin`. Do not substitute a V1000 BIOS or a RISC
EPROM image. Enable both `RDV2X_FOUNDATION=ON` and
`RDV2X_REGISTER_RESEARCH_CARDS=ON` at CMake configuration, rebuild 86Box, and
select the experimental card.

Optional verbose VGA diagnostic logging can be compiled with
`-DRDV2X_TRACE_LEGACY_VGA=ON`. If BIOS POST remains black, inspect the
sequence of 03C2h, 03D4h/03D5h, and GDC6 writes first; the new logging
is not enabled by default.

## Limitations

No physical card was tested, and the V2100-specific reset sequence and native
Vérité scanout remain unvalidated. The patch addresses an independently
confirmed 86Box port-dispatch defect, not every possible BIOS incompatibility.
