# Residual V1000 diagnostic differences on V2200

This audit starts from the adjusted 76-of-114 replay at V2200 revision
`bf4ea5a6e`. All 38 remaining probes were traced and replayed with scalar
drawing forced. Their match counts agreed with the adjusted baseline in
both RISC execution modes, and all 7,032 differing word values agreed.
The adjustments and controls ran in scratch builds. The reference words
came from the unchanged Rendition `DIAG4M9` fixtures.

Fifteen probes are fully explained by emulator defects. The same defects
contribute to two mixed cases. Thirteen probes exercise legacy behavior,
including two scissor words still open in `PET103K`. Eight probes retain
an arithmetic or sampling question without a confirmed V2200 defect.

The [main rerun](V1000_DIAGNOSTIC_COMPARISON.md#main-after-the-bgr-fixes)
confirms the two BGR fixes on the original and adjusted payloads.

## Emulator defects

The scalar logical operation packs the shaded source in destination order
and operates on native destination bits. When `DstRdDisable` supplies a
constant, `software_pixel.c` packs `DstColor` in RGB order even with
`DstBGR` set. Rev. B §4.12 defines the constant as canonical ARGB. The
logical operation needs that color in the same packed layout as its source,
as required by the destination format in Table 4.4. For example, `PET105B`
sets `DstColor = 0x12785634` and XORs `0xb814` in BGR565 mode. BGR565 packs
the constant to `0x32af`, giving the expected `0x8abb`. The current path
packs it to `0x7aa6` and returns `0xc2b2`. The destination-format control
recovers every failing word in 14 probes. [V2200 Technical Specification,
Rev. B][revb]

The 32-bit parallel draw path swaps red and blue after selecting the
already packed source. Rev. B §4.9 defines parallel foreground data in
destination lanes. In `PET104B`, `rdrawp` in Replace mode receives
`0xc73cc01c` and writes `0xc71cc03c`. Preserving the packed word recovers
all 66 differences. `PET107B` and `PET119` also improve under this control.
They additionally exercise the V1000 fixture's packed `DstColor` convention
described below. [V2200 Technical Specification, Rev. B][revb]

Combining the two BGR controls raises the adjusted replay from 76 to 91
exact probes in both execution modes. Seventeen probes improve and no
comparison loses a matching word.

## Legacy assumptions

Seven probes return to exact matches solely when repeated parameterized
draws write the iterated values back to their RISC register pairs. In
`PETEST13`, the test subtracts 40 from X after `rdraw2`, so the unported
second row starts at X=-30 instead of X=10. Rev. B §2.9 specifies no
`rdraw` register writeback on V2200. The scratch writeback control used the
interpreter. A microcode port should compensate for this difference.
[V2200 Technical Specification, Rev. B][revb]

The three scissor probes expect pixels outside the documented V2200
range or use high bits of legacy scissor bounds. A scratch control using
the original fixtures and full-width bounds recovers all 13 differences
in `PET103D` and most in `PET103A` and `PET103K`. Two edge words in
`PET103K` remain unexplained by that control. Passing the unrestricted
range through to V2200 would conflict with its scissor register definition.
[V2200 Technical Specification, Rev. B][revb]

`PET105A` expects a parallel XNOR against two different native 565 lanes
from the constant `0xa5de4b3c`. The V2200 spec defines `DstColor` as ARGB.
Interpreting the register as packed lanes recovers 8 words in `PET105A`,
64 in `PET107B`, and 100 in `PET119`. The native packed-source control
independently recovers 128 words in `PET107B` and 224 in `PET119`.
[V2200 Technical Specification, Rev. B][revb]

`PET106` and `PETEST9` match exactly with round-to-nearest fog weights
`f / 256` and `(256 - f) / 256`. This leaves 1/256 fog at factor 255.
The original V2200 path reproduces Rev. B §4.11's explicit no-fog endpoint.
[V2200 Technical Specification, Rev. B][revb]

## Per-probe findings

Counts are matching VRAM words. The adjustment baseline includes the
earlier `rdraw` payload edits, scissor edits, and scratch `+127` YUV bias.

| Probe | Adjusted baseline | Targeted control | Finding |
| --- | ---: | --- | --- |
| `CR_YUV10` | 2,499 / 2,561 | Rounded 8-bit and full 16-bit bilinear fractions give 2,393 and 2,487 matches | All 62 differences occur in the filtered 4:2:2 draws. Filter or chroma precision remains open. |
| `PET103A` | 124 / 132 | Full-width scissor on the original payload gives 131 / 132 | Legacy coordinate range. A remaining case requests a negative X. |
| `PET103D` | 48 / 61 | Full-width scissor gives 61 / 61 | Legacy scissor width and coordinate range. |
| `PET103G1` | 59 / 60 | Pack the constant destination in BGR order, 60 / 60 | Confirmed scalar BGR logical-operation bug. |
| `PET103K` | 63 / 72 | Full-width scissor on the original payload gives 70 / 72 | Legacy scissor range explains seven additional words. Two edge words stay open. |
| `PET103M` | 120 / 136 | Pack the constant destination in BGR order, 136 / 136 | Confirmed scalar BGR logical-operation bug. |
| `PET104B` | 281 / 347 | Preserve the packed parallel source, 347 / 347 | Confirmed extra BGR swap in the 32-bit parallel path. |
| `PET105A` | 12 / 20 | Treat constant destination as two packed 565 lanes, 20 / 20 | Legacy packed constant. The V2200 specification defines a canonical ARGB register. |
| `PET105B` | 10 / 18 | Pack the constant destination in BGR order, 18 / 18 | Confirmed scalar BGR logical-operation bug. |
| `PET105C` | 224 / 384 | Pack the constant destination in BGR order, 384 / 384 | Same confirmed bug. |
| `PET105E` | 80 / 144 | Pack the constant destination in BGR order, 144 / 144 | Same confirmed bug in packed 8-bit output. |
| `PET105F` | 224 / 384 | Pack the constant destination in BGR order, 384 / 384 | Same confirmed bug. |
| `PET105G` | 224 / 384 | Pack the constant destination in BGR order, 384 / 384 | Same confirmed bug. |
| `PET105H` | 224 / 384 | Pack the constant destination in BGR order, 384 / 384 | Same confirmed bug with bilinear sampling. |
| `PET105J` | 80 / 144 | Pack the constant destination in BGR order, 144 / 144 | Same confirmed bug with bilinear sampling and packed 8-bit output. |
| `PET105K` | 384 / 704 | Pack the constant destination in BGR order, 704 / 704 | Same confirmed bug. |
| `PET105L` | 224 / 384 | Pack the constant destination in BGR order, 384 / 384 | Same confirmed bug. |
| `PET106` | 281 / 1,280 | Q8 fog with a divisor of 256, 1,280 / 1,280 | Legacy fog precision, including the factor-255 endpoint. |
| `PET107A` | 1,040 / 1,072 | Pack the constant destination in BGR order, 1,072 / 1,072 | Same confirmed bug in packed 4444 output. |
| `PET107B` | 1,025 / 1,488 | Packed source alone gives 1,153 / 1,488. Both packed operands give 1,217 / 1,488. | Confirmed parallel BGR bug contributes. The legacy constant convention contributes. 271 words stay open. |
| `PET112` | 155 / 311 | Dither alpha like the packed color channels, 311 / 311 | Alpha quantization explains the fixture. Rev. B §4.8 gives color dithering equations and leaves alpha applicability unclear. |
| `PET114A` | 1,248 / 1,943 | Rounded Q8 modulation gives 1,593 / 1,943 | Modulate and decal fixed-point precision. No V2200-specific result establishes the remaining values. |
| `PET114C` | 174 / 222 | Rounded Q8 decal leaves 174 / 222 | Decal output differs near full texel alpha. The tested arithmetic does not reproduce the fixture. |
| `PET114D` | 58 / 74 | Pack the constant destination in BGR order, 74 / 74 | Confirmed scalar BGR logical-operation bug. |
| `PET114F` | 196 / 228 | Rounded Q8 modulation gives 212 / 228 | Mixed modulate and decal rounding. The remaining precision is open. |
| `PET114G` | 60 / 76 | Pack the constant destination in BGR order, 76 / 76 | Confirmed scalar BGR logical-operation bug. |
| `PET119` | 1,604 / 1,928 | Packed source alone gives 1,828 / 1,928. Both packed operands give 1,928 / 1,928. | Confirmed parallel BGR bug and a legacy packed constant. |
| `PETEST4` | 6 / 35 | Restore repeated-draw register writeback, 35 / 35 | Legacy `rdraw` assumption. |
| `PETEST40` | 30 / 605 | Restore repeated-draw register writeback, 605 / 605 | Legacy `rdraw` assumption. |
| `PETEST41` | 204 / 405 | Restore repeated-draw register writeback, 405 / 405 | Legacy `rdraw` assumption. |
| `PETEST8` | 61 / 81 | Restore repeated-draw register writeback, 81 / 81 | Legacy `rdraw` assumption. |
| `PETEST8A` | 61 / 81 | Restore repeated-draw register writeback, 81 / 81 | Legacy `rdraw` assumption. |
| `PETEST8X` | 61 / 81 | Restore repeated-draw register writeback, 81 / 81 | Legacy `rdraw` assumption. |
| `PETEST9` | 128 / 256 | Q8 fog with a divisor of 256, 256 / 256 | Legacy fog precision. Preserving the V2200 no-fog endpoint at 255 gives 255 / 256. |
| `PETEST13` | 52 / 320 | Restore repeated-draw register writeback, 320 / 320 | Legacy `rdraw` assumption. The missing rows come from the X compensation. |
| `PETEST14` | 18 / 20 | Writeback and fractional filter controls leave 18 / 20 | Two one-step RGB565 differences in filtered, dithered draws. |
| `PTST18A` | 433 / 436 | The fractional filter controls leave 433 / 436 | Three texture samples follow extreme perspective coordinates. Overflow, clamping and wrapping need a V2200 reference. |
| `PLANET2` | 16,129 / 17,675 | Rounded Q8 modulation gives 17,675 / 17,675 | The original footprint matches after changing modulation precision alone. Physical V2200 modulation rounding remains unverified. |

[revb]: https://vgamuseum.info/images/doc/rendition/v2200_technical_specifications.pdf
