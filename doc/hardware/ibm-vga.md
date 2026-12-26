# IBM VGA host addressing and pixel shifting

## Review summary

[86Box #6553](https://github.com/86Box/86Box/issues/6553) groups several
independent questions. On a physical IBM PS/2 Model 30 286 we reproduced
two discrepancies in the IBM VGA model at `e8cb8e2ba`. The CPU could use
the upper half of the 128 KiB window in configurations where 86Box
returned FFh. Clearing the attribute controller's 8-bit enable in BIOS
mode 13h kept the image at full width on the IBM, while 86Box repeated
the byte stream twice across the screen.

The patch changes the host address calculation and the number of DAC
indices emitted per display fetch. Neither correction requires a change
to CRTC row addressing. Their register controls are independent. In
particular, a program can write through one CPU layout and display the
same memory through another.

The physical reference was the **onboard VGA of one Model 30 286** with
1 MiB system RAM. The emulated reference was `ibmps2_m30_286`, internal
video, 10 MHz 286 and 1 MiB. A DOS program and a standalone 286 boot
probe exercised the same memory matrix. The first physical disk could
not be read back. The standalone probe displayed the 408-byte record in
17 rows of 24 bytes, each with a CRC-16/CCITT-FALSE over the data bytes.
All 17 checksums passed on transcription. The photographs of graphics
output came from an analog-input LCD. They establish large-scale
geometry and color relationships, with limited evidence for individual
dot timing.

## 128 KiB host aperture

This addresses the IBM case of [DOSBox-X #6019](https://github.com/joncampbell123/dosbox-x/issues/6019).
All numbers in the following register descriptions are hexadecimal.
Start each case in BIOS mode 12h, set SR02 to 03, and select the A0000–BFFFF
window with GC06 bits 3:2 clear. The test varies four controls. Case
numbers in the table below are decimal.

| Case bit | When clear | When set |
| --- | --- | --- |
| 0 | SR04 bit 1 clear | SR04 bit 1 set (extended memory) |
| 1 | GC06 = 01 | GC06 = 03 (chain odd/even) |
| 2 | Miscellaneous Output bit 5 clear | Miscellaneous Output bit 5 set |
| 3 | SR04 bit 2 clear, GC05 = 10 (odd/even) | SR04 bit 2 set, GC05 = 00 (sequential) |

Each pass writes four words before reading any of them. The four
positions in each cell refer to A0000, A8000, B0000 and B8000 in that
order. A pair such as `1112` means byte 11 at the lower address and
12 at the next address. Pass B writes the rightmost pair first. Both
passes read left to right.

| Source / cases | Pass A | Pass B |
| --- | --- | --- |
| Input bytes | `1112 2122 3132 4142` | `5354 6364 7374 8384` |
| IBM 0–2, 4–6, 8–10, 12–14 | `3132 4142 3132 4142` | `5354 6364 5354 6364` |
| IBM 3, 7 | `1112 2122 3132 4142` | `5354 6364 7374 8384` |
| IBM 11, 15 | `1212 2222 3232 4242` | `5454 6464 7474 8484` |
| Old 86Box, all cases | `1112 2122 FFFF FFFF` | `5354 6364 FFFF FFFF` |

Changing the write order changes which half wins in the first group.
That establishes aliasing at these offsets. The second group preserves
all eight bytes. In the third group each adjacent pair returns the
second byte written, but all four page markers remain distinct. Changing
Miscellaneous Output bit 5 did not change the observed results when
writing and reading under the same setting. This experiment does not
test changing the page bit between writing and reading.

### Why the address calculation changes

The shared core stores four plane bytes per plane offset. The old
planar path retained host A16 when scaling the offset by four. At
B0000 the scaled offset was already 40000h, immediately outside the IBM
card's 256 KiB allocation. The normal bounds checks then dropped writes
and returned FFh. Simply wrapping at 256 KiB would reproduce only the
first group.

For a host offset `a` in map 0 the model now uses the following plane
offsets before multiplying by four.

| Condition | Plane offset |
| --- | --- |
| SR04.1 and GC06.1 both set | `(a & 0xfffe) \| ((a >> 16) & 1)` |
| Otherwise, odd/even | `a & 0xfffe` |
| Otherwise, sequential | `a & 0xffff` |

Odd/even still uses the original A0 to select a read plane or gate the
write mask. Only the offset within a plane substitutes A16 for A0.
Sequential addressing has no A0 plane selection, so the substitution
also explains the duplicate bytes in cases 11 and 15. This is a model
consistent with the samples. The physical VRAM wiring was not probed.

`svga_planar_address()` is shared by byte writes, optimized multi-byte
planar writes, reads and the memory viewer. Reads load the latches from
the same decoded group in this window. Doing the substitution in
`svga_decode_addr()` would lose A0 before plane selection. Changing the
global decode mask would also affect unrelated mappings. Chain-4,
linear accesses, other aperture selections and clone page selection
retain their existing paths.

## 256-color shift with AC10.6 clear

The [packed-pixel report](https://github.com/joncampbell123/dosbox-x/issues/5941)
can be reduced to a single attribute change. Start in mode 13h. Fill
each scanline with eight runs of 40 bytes each, in order
`11 22 12 21 01 02 10 20`. Set DAC entries 01 and 02 to red and green,
11 and 22 to blue and yellow, and 12 and 21 to magenta and cyan.
Compare the standard display with AC10 bit 6 cleared while GC05 bit 6
stays set.

* The IBM retains one sequence across the active width. The first two
  regions stay blue and yellow. Mapping each isolated nibble through
  palette entries 01 and 02 would instead give red and green.
* The 12 and 21 regions acquire fine structure. The 01 and 10 regions
  look similar, as do 02 and 20. Both observations are consistent with
  shifting four new bits into the DAC index on each dot.
* The old high-resolution 8bpp path emitted four byte indices per
  four-plane fetch. The renderer consumed the next row's repeated
  pattern to fill the second half of the line. The defect is visible
  without any row-scan banking.

The IBM path emits eight dots per fetch. For each source byte with high
nibble H and low nibble L, the two indices are `previous_L:H` and
`H:L`, where the colon denotes concatenation. Retain L across fetches
and apply the DAC mask to both indices. For example, a run of 12h
alternates 21h and 12h away from the leading edge. The ordinary packed
8bpp span optimization assumes independent byte indices and cannot
represent this dependency. It remains available for normal mode 13h.

The code seeds the preceding nibble with zero at scanline start and
emits the cross-byte pair first. These are explicit phase assumptions.
The LCD photographs do not resolve the first dot, carry through
blanking, or exact phase under horizontal panning. A future capture
with isolated transitions and a dot-resolving acquisition path could
discriminate those cases. The pixel test pins the chosen model,
including carry across a fetch boundary.

## Scope and controls

The opt-in lives in the standalone IBM VGA and integrated PS/1 VGA
initializers in `vid_vga.c`. The latter also serves this PS/2. The
standalone and other integrated IBM variants inherit the model by
shared device implementation. Only the Model 30 286 was measured.
The generic `vga_init()` is also used by other boards, including the
GB1024, so it does not enable the IBM behavior itself.

* [CGA page switching](https://github.com/joncampbell123/dosbox-x/issues/5560)
  already matched. Mode 04h, 16 KiB pages filled with 55 and FF, and
  CRTC starts 0000 and 2000 produced cyan then white.
* [Row substitution](https://github.com/joncampbell123/dosbox-x/issues/5989)
  matched after explicitly clearing all planes and marking plane
  offsets 0000, 2050, 40A0 and 60F0. With CRTC offset zero, maximum
  scan line 3 and scan doubling, CRTC 17 bits 1:0 set to 11, 10, 01
  and 00 (binary) showed markers 1, 1+2, 1+3 and 1+2+3+4 respectively.
  The first probe's chain-4 fill and DAC entry FF produced an extra
  grid on the IBM. The second probe changed both initialization and the
  white palette index. The grid remains unexplained. This patch makes
  no claim to reproduce it.
* [64 KiB EGA](https://github.com/joncampbell123/dosbox-x/issues/5533)
  requires a separate EGA test. The IBM VGA reported BL=03 for
  INT 10h AH=12h BL=10h. In every case, writing 91 through 94 at
  16 KiB intervals within A0000–AFFFF preserved all four bytes.
  Neither observation establishes native 64 KiB EGA behavior.

## Reproduction and results

Build with `BUILD_TESTING=ON` and run the focused regression tests.

```sh
cmake --build build --target svga_core_tests gb1024_tests
ctest --test-dir build -R '^(Svga[.]Core[.](IBM|Memory|Render)|GB1024([.]PlainVGA)?)$' --output-on-failure
```

`Svga.Core.IBM` encodes the measured table independently of the frozen
shared-core reference. It also checks memory-viewer consistency, upper
page latches, map 1, two successive shifter fetches and the high-resolution
byte path with AC10.6 set. The existing differential tests continue to
use the unmodified reference for non-IBM cards.

Both patched guest runs produced the same 408 bytes as the physical
record, SHA-256
`0e220ab625153fae06c7868cc2e44f62dba51e1d381c11066ba15057fcdc66a7`.
The record contains six BIOS query bytes, sixteen 24-byte cases and
two nine-byte mode baselines. The test patterns outside the changed
pixel mode were byte-identical PNGs to the original emulator captures
(first run 1–3, 5–6 and second run 1, 3–6). Hardware comparisons are
visual. This evidence covers the reduced cases in #6553, not every
engine build or VGA-compatible chipset.
