# Stage 2D — Native Vérité 8-bit scanout (software-verified)

## Source and observed target

User-provided `mode-transition(1).txt` shows actual guest writes
`Mode 02 → 01 → 02 → 00 → 01` and `CRTCCtl=0x00001c02`.
The last state requests native video output with horizontal and vertical
sync, `ScrnFmt=2`. The emulator previously suppressed the existing VGA
renderer without creating the corresponding native framebuffer output.

The original **V2200 Technical Specification** (Rendition document
1159-001, Rev B, January 1998) supplies the register definitions:

- §4.5, Table 4.5 (p34): `ScrnFmt=2` is 8-bit intensity.
- §5.14, Tables 5.14a/b (pp46–47): native video control, horizontal and
  vertical timing, `FrameBaseA/B`, `CRTCOffset`, scan position and blanking.
- §5.15 (p48): pixel-clock PLL settings.
- §7 (pp51–52): native palette ports map onto the same DAC used by VGA.
- §11 (p57): VESA-mode `0x3DA` reads native blank status; native mode can
  be entered before accelerated Windows drivers are loaded.

## Architecture

`src/display/native_crtc.c` and `include/rdv2x/native_crtc.h` are portable,
independently tested C modules. `src/board/86box_bridge.c` connects them
to the existing 86Box `vga_t`, shared `svga_t.vram`, existing DAC palette,
86Box monitor target buffer and **a separate native video timer**.

86Box's own `vga_in`, `vga_out`, legacy memory latches and planar rendering
are **unchanged**. In native mode, VGA state remains intact, but
`svga_set_override(..., 1)` grants the monitor to the native scanout
callback. The native callback reads VRAM and writes 32-bit RGB scanlines
into 86Box's existing `target_buffer`. At the end of active vertical video
it submits the buffer through `video_blit_memtoscreen_monitor`.

Native palette index/data/mask writes through PCI I/O `0xB0..0xB3` are
forwarded to 86Box VGA DAC operations. Native `0xB3` readback returns the shared palette read index rather than VGA `0x3C7` DAC-operation status; native command-0 `0xB6` bit 1 selects 6-bit/8-bit DAC channel resolution. Native VESA reads of legacy `0x3DA`
combine the existing attribute-controller read side effect with native
horizontal/vertical blank and vertical-retrace status.

## Timing and addressing

- `CRTCHorz` is latched on a `CRTCVert` write; `FrameBaseB` is latched on
  a `FrameBaseA` write, matching the documented update semantics.
- Horizontal timing is advanced through active, front porch, sync, back
  porch at the configured pixel clock. Vertical timing uses the documented
  line counts. These are **software schedules**, not hardware-cycle
  measurements.
- The framebuffer's physical pitch is computed using the exact formula
  documented for `CRTCOffset`, including 64/128/256-byte video FIFO size.
- `CRTCCtl.FrameDisplayed` and vertical frame status change on the frame
  boundary, and the `CRTCTest` blank-status bits respond to scan position.
- The PLL uses the documented 14.318 MHz M/N/P equation when a legal
  divider triple is present, with a provisional fallback to the documented
  25.165 MHz reset rate. Direct-input clock values and phase-lock timing
  remain unknown.
- Configurations outside 2048×2048 pixels or with invalid framebuffer
  pitch are marked invalid, never used for unchecked reads or blits.

## Coverage and limitations

- **Supported scanout format:** `ScrnFmt=2`, 8-bit intensity/indexed
  samples through the existing 256-entry DAC (`svga.pallook`).
- **Not yet supported:** verified rendering for RGB332, RGB565, ARGB4444,
  ARGB1555, ARGB8888; hardware cursor, stereo/interlaced scanout, line
  doubling, pixel-clock direct-input strapping, display FIFO contention,
  physical CRTC phase alignment and calibrated V2100 differences.
- The native CRTC engine is not the triangle, fill or pixel rasterizer.
- A **guest BIOS visibility test** has not been run in this environment.
  Build and software tests are passing but cannot establish visible BIOS
  output on an actual guest.
- The full 86Box executable has not been linked/built in this environment;
  the host adapter was **compiled as an object** against 86Box's actual
  headers. A complete linked boot remains a user-side verification item.

## Testing and diagnostics

```
cmake -S src/video/rendition/v2x00 -B build/rdv2x -DBUILD_TESTING=ON
cmake --build build/rdv2x --parallel
ctest --test-dir build/rdv2x --output-on-failure
```

Enable `-DRDV2X_TRACE_LEGACY_VGA=ON` for display-route logging. New
`RDV2X DISPLAY ROUTE` messages show `native=`, frame dimensions,
stride, framebuffer base, configured scanline duration and `valid=`.
If a screen is still black, these values distinguish a missing/invalid
native CRTC setup from a buffer/palette presentation issue.

The former `RDV2X_STRICT_NATIVE_SCANOUT` fallback switch is obsolete:
there is now a real native scanout callback. Old unused cached CMake
variables may remain in pre-existing build directories, so reconfigure
from a new build directory when testing.
