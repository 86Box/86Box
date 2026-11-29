# RELDIAG5 results on Cacodemon345’s V1000

The 4 MiB `DIAG4M9` direct replay completed all 114 reference probes on
`bfb1a3660fb0206c792df114f84d21edda596793`. **52 matched exactly and 62
differed.** The interpreter and x86-64 recompiler agreed on the result of
every probe and on all 242,848 differing reference word values. The previous
revision, `27bce6f169caede1c62a743d77968ffc4a9e5667`, gave the same scores.
The current revision's own Vérité regression and x86-64 differential tests
also passed. [Current revision][head] · [Previous revision][old]

## Test setup

The replay takes the 114 `.DOK` and `.FOK` comparisons listed in `DIAG4M9.VDT`,
in script order, with a fresh core and 4 MiB of VRAM for each probe. It loads
the original `.HEX` microcode, sends any `.FIN` words through the core's host
FIFO API, and compares the resulting VRAM or output FIFO. The framebuffer is
prefilled blue as in the script, with the explicit grey fill for `PLANET2`.
Expected `x` nibbles are masked out. Exact matches require halt, the full
input to have been submitted, the expected output FIFO length, and equality
of all checked bits. The independent controls below run the interpreter
with one or more changes in a scratch build and keep the original fixtures.

| Direct replay | Exact probes | Matching words |
| --- | ---: | ---: |
| Current source, interpreter and x86-64 recompiler | 52 / 114 | 79,052 / 321,900 |
| Repeated-draw register writeback | 59 / 114 | 286,118 / 321,900 |
| Writeback, staged YUV filtering and `+127` conversion bias | 62 / 114 | 305,875 / 321,900 |
| Packed BGR332 and both constant-destination changes alone | 68 / 114 | 81,175 / 321,900 |
| Combined writeback, YUV, BGR, constant operands, scissor, fog and modulation controls | 81 / 114 | 310,270 / 321,900 |

The filter and conversion changes together cost 20 matches in `CR_YUV10`.
The combined control leaves 33 probes with differences. Its score measures
the effect of the proposed changes on the archived references. Production
changes need targeted regressions and equivalent behavior in the interpreter
and both native backends.

## Original FreeDOS runner

The current V1000 device booted FreeDOS on a Pentium II 450 with the
PHX49 ROM. The untouched `VDT1 /log log\EMU diag4m9` run failed to return
within 65 seconds of guest time. A second run on the same revision with
the RISC worker disabled captured the stall in `TRALU`. The guest loaded
the expected program and released RISC hold. At PC `0x840` the RISC stalled
with eight output words pending. The input FIFO then reached 32 words,
and the guest continued issuing writes to port offset `0x00`. The traced
handoff explains why the direct replay proceeds. It drains pending output
after each 64-cycle slice while continuing to submit input.

A scratch build raised the RISC's output backpressure threshold from eight
words to 4,096. The original guest script then wrote all 2,790 `TRALU`
output words and matched 2,762, the same score as the direct core replay.
This confirms that the threshold is part of the stall. The enlarged queue
serves as a diagnostic control for guest timing. The 65-second guest run
with this control also ended without a visible return marker or a flushed
`LOG/EMU`, so later DOS checks remain unverified.

Investigate the V1000 output-space flag, input-free status and interrupts
together with the guest's send/receive sequence. Reproduce the full-duplex
stall in a board-level test and check that the 151 input words and 2,790
output words transfer in order with the worker enabled and disabled. Run
the full DOS script through its memory, DMA, VGA and visual stages after
the FIFO handoff works. [RISC output stall][fifo-stall] · [Host FIFO I/O][fifo-host]

## Fixes demonstrated by the replay

### Repeated draw register writeback

`pixel_draw_param` writes `S2 + S1` to destination registers for single draws.
Its repeated paths consume `Cnt` pixels with no corresponding destination
writeback. RELDIAG5 compensates for the iterated registers. For example,
`PETEST13` subtracts 40 from X after a 40-pixel draw, so the missing
writeback moves the following row 40 pixels left. Writing
`S2 + Cnt × S1`, with 32-bit wrap, in the scratch interpreter restores
207,066 matches across 11 probes. Seven become exact (`PETEST4`, `PETEST40`,
`PETEST41`, `PETEST8`, `PETEST8A`, `PETEST8X`, and `PETEST13`). `PET111B`
rises from 128 to 29,637 of 32,768, and `PETST11S` from 128 to 1,157 of 1,280.

Capture both operand groups before drawing and write the results after the
draw so overlapping registers retain their original operand values. Use the
original positive count and route the writeback through
the V1000 RISC register semantics. Cover the C perspective shortcut,
compiled parameter spans, and inline x86-64 and AArch64 RISC draw sites.
Exercise different register group widths, clipped pixels, zero count, and
overlapping source and destination groups in the instruction tests.
[Parameter draw implementation][parameter]

### YUV conversion and bilinear precision

After writeback, `BIK422` differs in 197 words and `BBIK422` differs in
19,577. The point-sampled `BIK422` isolates conversion. The filtered
`BBIK422` also exposes the difference between a single four-tap weighted
sum and rounding at each interpolation stage.

| Control on top of writeback | `BIK422` / 42,240 | `BBIK422` / 153,600 | `CR_YUV10` / 2,561 |
| --- | ---: | ---: | ---: |
| Writeback alone | 42,043 | 134,023 | 1,408 |
| `+127` before division by 255 | 42,240 | 134,548 | 1,410 |
| Round horizontally, then vertically | 42,043 | 152,914 | 1,384 |
| Both | 42,240 | 153,600 | 1,388 |

The `+127` control also makes `PET123` exact at 2,315 words. Add V1000
conversion tie vectors at exact multiples of 255 and separate staged
interpolation vectors. Resolve the `CR_YUV10` regression before applying
staged rounding across all YUV modes. Trace the luma and chroma taps,
pair parity, interpolation fractions, keyed texels and conversion inputs
on its first failing draw. Staged rounding across all formats in a separate
control fixes `PETEST16` and `PETEST25`, improves every failing `PTRI`
probe, and reproduces the `CR_YUV10` regression.
[Texture sampler][sample] · [YUV conversion][yuv]

### Native pixel packing and logical destination operands

- **BGR332.** `decode` unpacks RGB332 and then swaps red and blue. `encode`
  swaps the components while retaining the RGB bit widths. The fixture
  expects blue in bits 7–6, green in bits 5–3 and red in bits 2–0. A
  format-aware unpack and pack restores 1,135 matches and six exact probes,
  including `PET104A`, `PET109C` and `PET112`. Preserve this component
  allocation for source samples, destination reads and destination writes.
- **Scalar logical operations.** With `DstRdDisable` set and blending
  disabled, the logical operation currently receives zero for the
  destination operand. Packing the constant `DstColor` in the active
  format and channel order before the ROP recovers 388 words and makes
  `PET103G1`, `PET105B`, `PET107A`, `PET114B` and `PET114E` exact. Keep
  the existing canonical color representation for the blend arithmetic
  and handle the logical operand and plane mask at their packed width.
- **Parallel logical operations.** Under `DstRdDisable`, select the native
  lane from the 32-bit `DstColor` at the destination address. This makes
  `PET105A` (20/20), `PET107B` (1,488/1,488) and `PET119` (1,928/1,928)
  exact. `PET104B` already matches the full packed parallel source, so
  preserve that path and test distinct values in adjacent constant lanes.

Together the packing and constant controls fix 16 probes and recover 2,123
words. Several `PET105` cases still differ. Use a failing draw to test the
ROP, blend, mask and `DstRdDisable` combination before broadening the
constant rule. [Packed color conversion][packing] · [Scalar ROP][scalar] · [Parallel ROP][parallel]

### Fog and scissor

- **Fog.** Rounded Q8 weights `(f × src + (256 − f) × fog + 128) >> 8`
  recover all 1,229 differences in `PET106` and `PETEST9`. Include factors
  0 and 255 and channels on either side of the fog color in the V1000
  regression. [Fog implementation][fog]
- **Scissor.** The branch masks each bound to 12 bits and caps drawable X
  and Y at 2048 in several paths. A scratch interpreter with unsigned
  16-bit bounds and no 2048 cap makes `PET103D` exact (61/61). `PET103A`
  and `PET103K` stay at 0/132 and 31/72, respectively. Trace their raw
  bound writes and parameter coordinates before choosing the final signed
  and out-of-range rules. Once measured, share the clip rule across scalar
  draws, parallel copies and the native span compilers. Include negative
  X, coordinates at and above 2048, and register readback in that test.
  [Scalar clipping][clip] · [Native clipping][jit-clip]

### Reciprocal seed

`TRALU` emits the expected 2,790 words. All 28 differences occur in the
last word of a 93-word group, the `SEED` register read at PC
`0x9f0`. For example, the branch returns `0x5da95430` where the fixture
expects `0x5da60000`. The implementation uses integer division of `2^62`
by the normalized operand, while the archived values show quantization.
Substituting the captured V2200 seed table for nonzero inputs makes 2,789
of the 2,790 words match. The remaining word is the zero input at FIFO
index 92. Returning `0x7fea0000` for zero in the scratch build gives
2,790/2,790 in both execution modes. This confirms the entries used by this
probe. Validate the full lookup and zero-input scale/index behavior against
V1000 hardware, then test both seed instructions and Q latching.
[Seed implementation][seed] · [Archived seed trace discussion](../v2x00/docs/V1000_DIAGNOSTIC_COMPARISON.md#cacodemon345-v1000-branch)

## Remaining renderer work

| Probe group | Remaining evidence and next test |
| --- | --- |
| `PET111B`, `PETST11S` | 3,131 and 123 words still differ after writeback. Staged filtering leaves these scores unchanged. Compare the first failing row's source coordinates, destination coordinates, Z, interpolated channels and packed output. |
| `PET103E`, `PET103M`, `PET105C/D/E/F/G/H/I/J/K/L` | Packing and constant controls recover part of the word sets. Dump both packed operands, blend factors and plane-mask bits for one failing draw per mode before changing shared arithmetic. |
| `PET109E`, `PET121` | The combined control leaves 145 and 90 differences. Compare the first divergent texture/destination operation. For `PET109E`, check keyed texel alpha, output bytes and alpha test ordering, including the point-sampled shortcut. |
| `PET114A/C/F`, `PLANET2` | Rounded Q8 modulation helps, with `PLANET2` reaching 14,813/17,675. `PET114A/C/F` reach 1,593/1,943, 198/222 and 212/228 in the combined replay. Isolate modulation, decal alpha endpoints and output quantization with single-pixel vectors. |
| `PETEST14`, `PETEST16`, `PETEST25`, `PTRI1/2/3/4/6`, `PTST18A` | The all-format filter control fixes two probes and improves the triangle group. Record integer taps and UV fractions at the remaining triangle differences, then test perspective Q timing, overflow and wrapping using `PTST18A`. The Q8 modulation control closes only one of `PETEST14`'s two mismatches. |

The [earlier comparison](../v2x00/docs/V1000_DIAGNOSTIC_COMPARISON.md)
covers V2200-specific controls and provides a second implementation for
isolating shared behavior. This run used the RELDIAG5 V1000 mask-step X/Y
references and the V1000 guest configuration.

[head]: https://github.com/Cacodemon345/86Box/commit/bfb1a3660fb0206c792df114f84d21edda596793
[old]: https://github.com/Cacodemon345/86Box/commit/27bce6f169caede1c62a743d77968ffc4a9e5667
[parameter]: https://github.com/Cacodemon345/86Box/blob/bfb1a3660fb0206c792df114f84d21edda596793/src/video/verite/pixel.c#L1523
[sample]: https://github.com/Cacodemon345/86Box/blob/bfb1a3660fb0206c792df114f84d21edda596793/src/video/verite/pixel.c#L631
[yuv]: https://github.com/Cacodemon345/86Box/blob/bfb1a3660fb0206c792df114f84d21edda596793/src/video/verite/pixel.c#L724
[packing]: https://github.com/Cacodemon345/86Box/blob/bfb1a3660fb0206c792df114f84d21edda596793/src/video/verite/pixel.c#L225
[scalar]: https://github.com/Cacodemon345/86Box/blob/bfb1a3660fb0206c792df114f84d21edda596793/src/video/verite/pixel.c#L1429
[parallel]: https://github.com/Cacodemon345/86Box/blob/bfb1a3660fb0206c792df114f84d21edda596793/src/video/verite/pixel.c#L915
[fog]: https://github.com/Cacodemon345/86Box/blob/bfb1a3660fb0206c792df114f84d21edda596793/src/video/verite/pixel.c#L1423
[clip]: https://github.com/Cacodemon345/86Box/blob/bfb1a3660fb0206c792df114f84d21edda596793/src/video/verite/pixel.c#L467
[jit-clip]: https://github.com/Cacodemon345/86Box/blob/bfb1a3660fb0206c792df114f84d21edda596793/src/video/verite/pixel_jit_x64.c#L1226
[seed]: https://github.com/Cacodemon345/86Box/blob/bfb1a3660fb0206c792df114f84d21edda596793/src/video/verite/risc.c#L242
[fifo-stall]: https://github.com/Cacodemon345/86Box/blob/bfb1a3660fb0206c792df114f84d21edda596793/src/video/verite/risc.c#L382
[fifo-host]: https://github.com/Cacodemon345/86Box/blob/bfb1a3660fb0206c792df114f84d21edda596793/src/video/verite/core.c#L246
