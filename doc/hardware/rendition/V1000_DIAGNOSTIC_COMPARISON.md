# Rendition V1000 diagnostics on Vérité emulators

This comparison uses the 1996 Rendition `RELDIAG5` `DIAG4M9` microcode, input
FIFO streams, and expected output. The fixtures target a 4 MiB V1000. The direct
replays start on a fresh board per payload and compare the archived framebuffer
words or output FIFO words. This covers 114 payloads with output references. The
DOS runner also exercises PCI discovery, memory, debug, DMA, VGA, and interactive
display checks.

Reference digits marked `x` are ignored nibble by nibble. Correcting this in
the replay harness raised the V2200's initial exact matches from 28 to 61.
The framebuffer starts with the script's blue RGB565 clear, with the explicit
grey prefill for `PLANET2`. Replaying the graphics cases in script order also
gave 61 exact matches before the renderer fixes. Individual partial counts
varied with the inherited framebuffer contents.

## V2200 results

At `bf4ea5a6e`, 70 of 114 original payloads match the V1000 references exactly.
Another 43 halt with framebuffer differences. `TRALU` faults at PC `0x14`
before producing any FIFO words. The interpreter and x86-64 dynarec agree on
the comparison counts. The original DOS executable stops at `vInquirePCI` on
the V2200 PCI device. The direct replay supplies the payloads after that step.

### Legacy payload assumptions

Rev B §2.5 excludes a jump in a jump delay slot. `TRALU` executes `jmp` at
`0x10` with a second `jmp` at `0x14`. Rev B §2.9 leaves the RISC destination
registers unchanged after a parameterized `rdraw`. Four V1000 payloads
subtract the drawn width after `rdraw` and therefore shift subsequent rows on
V2200. In the temporary ports, the PET probes keep the Y increment and the
video probes drop the X/U compensation. The V2200 scissor fields in §4 are
12 bits wide. The legacy bounds in `PET103A` and `PET103K` collapse to an
empty interval. Setting both axes to `[0, 2048)` exposes the draw. Seven of
the remaining `PET103A` mismatches exercise coordinates at or above 2048,
and the eighth uses a negative X coordinate. Nine `PET103K` words still
need a V2200 reference. [V2200 Technical Specification, Rev. B][revb]

| Probe | Original matching words | Temporary V2200 payload | Finding |
| --- | ---: | ---: | --- |
| `TRALU` | 0 / 2,790 FIFO | — | Jump in a jump delay slot |
| `PET103A` | 0 / 132 | 124 / 132 | Scissor register encoding and coordinate range |
| `PET103K` | 31 / 72 | 63 / 72 | Scissor register encoding and nine unresolved words |
| `PET111B` | 128 / 32,768 | 32,768 / 32,768 | `rdraw2` destination registers |
| `PETST11S` | 128 / 1,280 | 1,280 / 1,280 | Same `rdraw2` assumption |
| `BIK422` | 350 / 42,240 | 42,043 / 42,240 | `rdraw1` destination registers and conversion boundaries |
| `BBIK422` | 321 / 153,600 | 152,914 / 153,600 | Same `rdraw1` issue with bilinear sampling |

The adjusted `BIK422` and `BBIK422` residuals cover 236 and 878 pixels,
respectively. Every changed channel has a conversion numerator exactly
divisible by 255. The adjusted replay uses the Rev B §4.15 floor division
and its `+128` luma bias. A scratch build changes the bias to `+127` and
matches both complete references in the interpreter and dynarec. This explains
the one-step RGB565 differences through YUV conversion. The independent
reconstruction reproduced every replayed pixel using the existing filter.
The physical V2200's result at an exact boundary remains unmeasured.
[V2200 Technical Specification, §4.15][revb-yuv]

### Renderer bugs fixed on V2200

The point-sampled texture path discarded chroma-key matches before the alpha
test. Rev B §4.14 supplies a transparent texel for textured draws and clears
the destination byte enables for parallel blits. The fix reaches the generic
path, single native copies, and repeated RGB565 spans. Packed RGB332 in BGR
order puts red in the low three bits and blue in the high two bits. The fix
preserves these widths during packed sampling, destination reads, and writes.
Together the fixes improve 14 probes, with 1,516 additional reference word
matches and zero new mismatches. [V2200 Technical Specification, Rev. B][revb]

| Probe | Before | After | Corrected behavior |
| --- | ---: | ---: | --- |
| `PET103E` | 37 / 39 | 39 / 39 | Packed BGR |
| `PET103H` | 10 / 12 | 12 / 12 | Packed BGR |
| `PET103L` | 4,096 / 4,256 | 4,256 / 4,256 | Chroma key |
| `PET104A` | 591 / 1,127 | 1,127 / 1,127 | Packed BGR |
| `PET105E` | 0 / 144 | 80 / 144 | Packed BGR |
| `PET105J` | 0 / 144 | 80 / 144 | Packed BGR |
| `PET109B` | 798 / 864 | 864 / 864 | Chroma key |
| `PET109C` | 4 / 284 | 284 / 284 | Chroma key and packed BGR |
| `PET109E` | 1,025 / 1,056 | 1,056 / 1,056 | Chroma key |
| `PET110` | 216 / 240 | 240 / 240 | Packed BGR |
| `PET112` | 82 / 311 | 155 / 311 | Packed BGR |
| `PET114D` | 0 / 74 | 58 / 74 | Packed BGR |
| `PET114G` | 0 / 76 | 60 / 76 | Packed BGR |
| `PET144A` | 512 / 576 | 576 / 576 | Packed BGR |

### Full V2200 replay with legacy adjustments

All 114 payloads were replayed at `bf4ea5a6e` with the interpreter and
x86-64 dynarec. The two execution modes agree on completion and comparison
counts. Each row adds one control to the previous row. All rows use the
original expected framebuffer and FIFO data.

| Replay | Exact probes | Probes completed | Matching reference words |
| --- | ---: | ---: | ---: |
| Original payloads | 70 / 114 | 113 / 114 | 82,949 / 321,900 |
| Four `rdraw` coordinate edits and two scissor edits | 72 / 114 | 113 / 114 | 311,183 / 321,900 |
| Legal `TRALU` entry | 73 / 114 | 114 / 114 | 313,973 / 321,900 |
| Scratch `+127` YUV conversion bias | 76 / 114 | 114 / 114 | 314,868 / 321,900 |

The `TRALU` entry edit replaces its jump-only prologue with a jump to the
ALU test at `0x800` and a NOP in the delay slot. The rest of its microcode
and both FIFO fixtures are unchanged. Replaying the same edit in the linked
V1000 core preserves all 2,790 output words, including its 28 seed
mismatches. The adjusted V2200 replay matches all 2,790 words with the
physical V2200 seed values captured in `RUN0017`. This tests the `TRALU`
ALU and FIFO output after bypassing the legacy branch chain.

The combined control makes `TRALU`, `PET111B`, `PETST11S`, `BIK422`,
`BBIK422`, and `PET123` newly exact. The scratch YUV bias recovers `PET123`'s
last three words and nine additional `CR_YUV10` words, bringing it to
2,499 / 2,561. The two scissor probes retain the adjusted counts above.
Nine probes improve in total. The other 105 comparison counts are equal.
The remaining 38 probes complete with differences. The payload edits and
YUV bias control were applied in the test workspace.

### Residual V2200 results

The [residual probe audit](V1000_DIAGNOSTIC_RESIDUALS.md) traces all 38
differences after the legacy adjustments, with controls for confirmed
BGR bugs, legacy draw and scissor assumptions, and unresolved precision.

### Main after the BGR fixes

The scalar renderer now packs the constant `DstColor` in destination
order for logical operations and masks. The parallel path writes already
packed source lanes directly. The MSYS2 UCRT64 rerun used the interpreter
and x86-64 dynarec with the same 114 reference payloads. Both execution
modes agreed on completion and reference match counts.

| Replay | Exact before | Exact after | Completed after |
| --- | ---: | ---: | ---: |
| Original payloads | 70 / 114 | 85 / 114 | 113 / 114 |
| Draw, scissor, and legal `TRALU` entry edits | 73 / 114 | 88 / 114 | 114 / 114 |
| Same edits and scratch `+127` YUV bias | 76 / 114 | 91 / 114 | 114 / 114 |

In each replay 17 probes gain 1,755 matching words altogether, with no
new differing addresses. `PET104B` reaches 347 / 347, `PET107B` reaches
1,153 / 1,488, and `PET119` reaches 1,828 / 1,928. The original `TRALU`
entry still faults at PC `0x14`. Both adjusted runs match all 2,790 FIFO
words. The extra YUV bias was compiled into the scratch control only.
All 28 standalone V2x00 tests pass, including the scalar BGR565 XOR and
parallel packed fill and copy regressions.

## Cacodemon345 V1000 branch

The GitHub branch head and the local GitHub ZIP both identify
`27bce6f169caede1c62a743d77968ffc4a9e5667`. Its original source passed the
branch's standalone Vérité regression and x86-64 differential tests in
MSYS2 UCRT64. [Tested V1000 source revision][v1000-revision]

The archived payloads ran directly through the branch's core and FIFO API.
All 114 halt with the interpreter and x86-64 recompiler, with identical
comparison counts across those execution modes. Of the 114 payloads, 52
match the reference exactly. The two emulators share 51 exact matches.
`PET104B` matches exactly on this V1000 build and has 66 differing words
on the V2200 build. Nineteen probes match exactly only on the V2200 build.

`TRALU` emits all 2,790 expected FIFO words on the V1000 build, with 28
data mismatches. Every mismatch is in the last word of a 93-word group.
The trace ties that slot to the reciprocal `SEED` register read at PC
`0x9f0`. The branch computes the seed by dividing `2^62` by the normalized
operand. The fixture's seed words are consistent with a quantized lookup.
One division returns `0x5da95430` for a seed the fixture records as
`0x5da60000`.
[V1000 RISC core at the tested revision][v1000-risc]

`PET103A` and `PET103K` report the same scissor counts as the V2200 build.
The V1000 branch applies 12-bit scissor bounds and clips the draw to
coordinates below 2048. The two BIK probes and the two PET scanline probes
have the same low original scores on both emulators. Applying the four
coordinate edits above to the V1000 replay reveals additional differences.

| Probe | V2200 after coordinate edit | V1000 after the same edit |
| --- | ---: | ---: |
| `PET111B` | 32,768 / 32,768 | 29,637 / 32,768 |
| `PETST11S` | 1,280 / 1,280 | 1,157 / 1,280 |
| `BIK422` | 42,043 / 42,240 | 42,043 / 42,240 |
| `BBIK422` | 152,914 / 153,600 | 134,023 / 153,600 |

For YUV bilinear sampling the branch combines all four taps and rounds
once. The V2200 implementation rounds each horizontal interpolation and
then rounds vertically. Both use the Rev. B `+128` bias before division
by 255. Scratch controls on the V1000 branch isolate both effects after
the coordinate edits. The interpreter and recompiler agree on each result.
[V1000 pixel engine at the tested revision][v1000-pixel]

| V1000 scratch control | `BIK422` matching words | `BBIK422` matching words |
| --- | ---: | ---: |
| `+127` conversion bias | 42,240 / 42,240 | 134,548 / 153,600 |
| Staged bilinear rounding | 42,043 / 42,240 | 152,914 / 153,600 |
| Staged rounding and `+127` | 42,240 / 42,240 | 153,600 / 153,600 |

Applying staged bilinear rounding across source formats made two more
original V1000 probes exact, `PETEST16` and `PETEST25`. `PET103E` gained
one matching word and `PTRI6` gained 45. `CR_YUV10` lost 24 matches.
The same control left the adjusted `PET111B` and `PETST11S` residuals
unchanged.

### Original DOS runner on V1000

The full MSYS2 UCRT64 build boots FreeDOS with the V1000 selected and runs
the original `VDT1 DIAG4M9` script. On a Pentium II 450 guest with the PHX49
ROM, the runner progressed to `TRALU`. It opened `FOUT\TRALU.OUT` and the
file stayed empty over a 65-second guest-time window. `LOG\EMU` stayed
empty and the script never returned. Repeating with the board's RISC
worker disabled gave the same result. The 114 results above come from the
direct core replay.

## Per-probe comparison

The table includes all 63 original payloads that differ from the reference
on either emulator. The other 51 match on both. Counts are matching words
out of words checked in VRAM. `TRALU` checks the output FIFO. The table uses
the unchanged diagnostic payloads and the fresh-board setup above.

Seventeen of these payloads have identical mismatching addresses and masked
values on both builds. `PET105A` and `PET105B` differ in value at the same
failing addresses. `BBIK422` and `PET107A` have equal totals with different
sets of failing addresses.

| Probe | V2200 matching | V1000 matching | Finding |
| --- | ---: | ---: | --- |
| `TRALU` | 0 / 2,790 | 2,762 / 2,790 | V2200 delay-slot fault. V1000 FIFO data differs. |
| `CR_YUV10` | 2,490 / 2,561 | 1,408 / 2,561 | Open point and bilinear 4:2:2 cases |
| `PET103A` | 0 / 132 | 0 / 132 | Legacy scissor setup and coordinate range |
| `PET103D` | 48 / 61 | 48 / 61 | Open scissor boundary cases |
| `PET103E` | 39 / 39 | 36 / 39 | Packed BGR fix on V2200 |
| `PET103G1` | 59 / 60 | 47 / 60 | Open |
| `PET103H` | 12 / 12 | 10 / 12 | Packed BGR fix on V2200 |
| `PET103K` | 31 / 72 | 31 / 72 | Legacy scissor setup and nine open edge words |
| `PET103M` | 120 / 136 | 69 / 136 | Open |
| `PET104A` | 1,127 / 1,127 | 591 / 1,127 | Packed BGR fix on V2200 |
| `PET104B` | 281 / 347 | 347 / 347 | V2200 residual. Exact on V1000. |
| `PET105A` | 12 / 20 | 12 / 20 | Open |
| `PET105B` | 10 / 18 | 10 / 18 | Open |
| `PET105C` | 224 / 384 | 104 / 384 | Open |
| `PET105D` | 224 / 224 | 64 / 224 | Open on V1000 |
| `PET105E` | 80 / 144 | 0 / 144 | Packed BGR fix on V2200 with residual differences |
| `PET105F` | 224 / 384 | 104 / 384 | Open |
| `PET105G` | 224 / 384 | 104 / 384 | Open |
| `PET105H` | 224 / 384 | 64 / 384 | Open |
| `PET105I` | 224 / 224 | 32 / 224 | Open on V1000 |
| `PET105J` | 80 / 144 | 0 / 144 | Packed BGR fix on V2200 with residual differences |
| `PET105K` | 384 / 704 | 104 / 704 | Open |
| `PET105L` | 224 / 384 | 64 / 384 | Open |
| `PET106` | 281 / 1,280 | 179 / 1,280 | Open |
| `PET107A` | 1,040 / 1,072 | 1,040 / 1,072 | Open |
| `PET107B` | 1,025 / 1,488 | 1,368 / 1,488 | Open |
| `PET109C` | 284 / 284 | 44 / 284 | Chroma-key and packed BGR fixes on V2200 |
| `PET109E` | 1,056 / 1,056 | 911 / 1,056 | Chroma-key fix on V2200 |
| `PET110` | 240 / 240 | 216 / 240 | Packed BGR fix on V2200 |
| `PET111B` | 128 / 32,768 | 128 / 32,768 | Legacy `rdraw2` register writeback assumption |
| `PET112` | 155 / 311 | 238 / 311 | Packed BGR fix on V2200 with residual differences |
| `PET114A` | 1,248 / 1,943 | 1,248 / 1,943 | Open |
| `PET114B` | 111 / 111 | 87 / 111 | Open on V1000 |
| `PET114C` | 174 / 222 | 150 / 222 | Open |
| `PET114D` | 58 / 74 | 0 / 74 | Packed BGR fix on V2200 with residual differences |
| `PET114E` | 114 / 114 | 90 / 114 | Open on V1000 |
| `PET114F` | 196 / 228 | 164 / 228 | Open |
| `PET114G` | 60 / 76 | 0 / 76 | Packed BGR fix on V2200 with residual differences |
| `PET119` | 1,604 / 1,928 | 1,528 / 1,928 | Open |
| `PET121` | 5,770 / 5,770 | 5,680 / 5,770 | Open on V1000 |
| `PET123` | 2,312 / 2,315 | 2,312 / 2,315 | Open |
| `PET144A` | 576 / 576 | 512 / 576 | Packed BGR fix on V2200 |
| `PETEST4` | 6 / 35 | 6 / 35 | Open |
| `PETEST40` | 30 / 605 | 30 / 605 | Open |
| `PETEST41` | 204 / 405 | 204 / 405 | Open |
| `PETEST8` | 61 / 81 | 61 / 81 | Open |
| `PETEST8A` | 61 / 81 | 61 / 81 | Open |
| `PETEST8X` | 61 / 81 | 61 / 81 | Open |
| `PETEST9` | 128 / 256 | 128 / 256 | Open |
| `PETST11S` | 128 / 1,280 | 128 / 1,280 | Legacy `rdraw2` register writeback assumption |
| `PETEST13` | 52 / 320 | 52 / 320 | Open |
| `PETEST14` | 18 / 20 | 18 / 20 | Open |
| `PETEST16` | 20 / 20 | 19 / 20 | Open on V1000 |
| `PTST18A` | 433 / 436 | 425 / 436 | Open |
| `PETEST25` | 204 / 204 | 177 / 204 | Open on V1000 |
| `PTRI1` | 1,238 / 1,238 | 864 / 1,238 | Open on V1000 |
| `PTRI2` | 220 / 220 | 167 / 220 | Open on V1000 |
| `PTRI3` | 220 / 220 | 167 / 220 | Open on V1000 |
| `PTRI4` | 220 / 220 | 167 / 220 | Open on V1000 |
| `PTRI6` | 1,695 / 1,695 | 1,194 / 1,695 | Open on V1000 |
| `BBIK422` | 321 / 153,600 | 321 / 153,600 | Legacy `rdraw1` writeback. Adjusted V1000 also has bilinear differences. |
| `BIK422` | 350 / 42,240 | 350 / 42,240 | Legacy `rdraw1` writeback and YUV conversion ties |
| `PLANET2` | 16,129 / 17,675 | 14,169 / 17,675 | Open texture, depth, and dither case |

[revb]: https://vgamuseum.info/images/doc/rendition/v2200_technical_specifications.pdf
[revb-yuv]: https://vgamuseum.info/images/doc/rendition/v2200_technical_specifications.pdf#page=37
[v1000-revision]: https://github.com/Cacodemon345/86Box/commit/27bce6f169caede1c62a743d77968ffc4a9e5667
[v1000-pixel]: https://github.com/Cacodemon345/86Box/blob/27bce6f169caede1c62a743d77968ffc4a9e5667/src/video/verite/pixel.c
[v1000-risc]: https://github.com/Cacodemon345/86Box/blob/27bce6f169caede1c62a743d77968ffc4a9e5667/src/video/verite/risc.c
