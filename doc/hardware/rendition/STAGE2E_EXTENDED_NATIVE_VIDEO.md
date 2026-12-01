# Stage 2E — Expanded native scanout and hardware cursor

Source: **Rendition V2200 Technical Specification**, document 1159-001,
ECN 0058, Rev B (January 1998), §§4.5, 5.14, 5.15, 7.
This release is derived from and includes the Stage 2D native 8-bit path.

## Supported native scanout formats

| ScrnFmt | Representation | Host output |
| --- | --- | --- |
| `1` | RGB 3:3:2 | RGB888 |
| `2` | 8-bit intensity/index, shared VGA DAC | RGB888 |
| `4` | RGB 5:6:5 | RGB888 |
| `5` | ARGB 4:4:4:4 | RGB888 (alpha discarded) |
| `6` | ARGB 1:5:5:5 | RGB888 (alpha discarded) |
| `C` | ARGB 8:8:8:8 | RGB888 (alpha discarded) |

`CRTCCtl.FrameBufferBGR` swaps R and B for direct-color formats. The bytes
per pixel are included in the documented `CRTCOffset` stride expression; the
previous 8-bit-only pitch calculation was incorrect for 16/32-bit modes.
Out-of-bounds scanlines fail closed to black without reading beyond VRAM.
Unsupported formats remain disabled; no placeholder pixels are returned.

## Hardware cursor

- New `src/display/native_cursor.c` module, separate from the VGA cursor.
- 64×64, two interleaved 64-bit cursor planes in local VRAM, **top line at
  base+1008/base+1016**, bottom line at base+0/base+8, left pixel at bit 63.
- `CursorBase` at native offset `0xAC`, 1024-byte aligned (bits 23:10).
- Native DAC cursor index/data/control registers `0xB4`–`0xB9`, and cursor
  position registers `0xBC`–`0xBF`; position becomes valid as a group on `CYHR`
  write and the currently scanned frame retains its original position.
- Three-color mode and two-color highlight/X-Windows dispatch. The **specific
  two-color LUT interpretation is E1/F2**, informed by the related BT485 DAC
  implementation in 86Box (`src/video/ramdac/vid_ramdac_bt48x.c`), not
  established from a V2200 cursor-output capture. It may require revision.
- 6-bit versus 8-bit cursor RGB output follows native Command0 bit 1.
- The cursor is composed into native output; this does not yet add hardware
  cursor overlay to 86Box's legacy VGA mode.

## Stereo, interlace, and line doubling

- Stereo (`CRTCCtl` bit 13) alternates between `FrameBaseA` and latched
  `FrameBaseB` on successive frames, updating read-only EvenFrame status.
- Interlace (`CRTCCtl` bit 19) displays frame A on even lines and frame B on
  odd lines, weaving both fields into one host picture. The even field is
  **one scanline longer**, as stated in §5.14.
- The frame-B register is not effective until a FrameBaseA write.
- LineDouble (`CRTCCtl` bit 17) expands each framebuffer line to two host
  rows, without doubling the overlaid hardware cursor.
- **Limitations:** precise horizontal offset of the even-field VSync from
  `CRTCTest[15:5]`, sub-character field timing, monitor sync polarity,
  stereoscopic shutter phase and the physical DMA FIFO overlap remain
  software hypotheses or unimplemented. The source never claims these
  details have been hardware validated.

## Pixel clock / PLL

- Uses the documented `PClk = 14.318 MHz × M / (N × P)` ratio and bit fields
  `M[8:0], P[12:9], N[18:13]` with division-by-zero rejection.
- `ExtraDiv2` is applied **only when VOutEn is asserted**; Stage 2D applied
  it without checking VOutEn.
- `DirectPClk` requires an explicitly configured external input frequency.
  An unknown strap or invalid divisor falls back to the documented 25.165 MHz
  reset output, with `pll_estimated=true`.
- `DoubleClock` is represented by a provisional 2× pixel-output ratio,
  surfaced with `pll_doubleclock_inferred=true`. Exact clock-doubler phase,
  jitter and board-specific analog behavior are unknown.
- Records the documented **200 μs PLL settling interval** after a start
  pulse, advancing that counter with the native display timer. This is
  *not* an electrical PLL model, nor a calibrated frequency-lock measurement.
- Reset sets `CRTCCtl` sync-polarity bits and documented PClkPLL control
  bits; reset M/N/P strap values are not fabricated.

## Integration and tests

A separate scanout conversion function, `rdv_native_crtc_render`, now
handles all six formats. The existing `render8` entry remains compatible.
Native cursor I/O is attached to 86Box native offsets without replacing
legacy `vga_in`/`vga_out`. `rdv86_native_draw_scanline` handles host height,
stereo base selection, interlace weaving, line doubling and cursor overlays.

`tests/test_native_video_extended.c` exercises all formats, channel swaps,
per-format pitch, VRAM bounds, stereo alternating frame bases, even/odd field
weaving, line doubling, bitplane addressing, cursor position latch, palette
index auto-increment, and PLL direct/indirect/div2/double configurations.
These are **software contract tests**, not an observed guest ROM boot or
physical V2200 calibration.
