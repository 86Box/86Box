# Perspective correction and reciprocal seed profiles

## What the sources establish

V2200 Technical Specifications 1159-001 Rev B §2.10 (pp. 16–20) defines the
triangle DDA inputs, subpixel corrections, and the Q iterate enable. Page 20
says that perspective correction of U and V uses the Triangle Engine reciprocal
unit and multiplier. §2.6 (p. 12) identifies Q as `0I.24F`; §3.5 (p. 26)
documents seed normalization, the 13-bit index, scale, and left-aligned seed
result. US 6,240,338 B1 / WO 1997/008615 describes a normalized reciprocal
seed-ROM method.

Those sources do **not** specify the 8,192 production output words, exact seed
word binary point, triangle U/V product-bit selection, rounding, overflow, or
whether triangle U/V registers contain preweighted numerators. The project
therefore implements an explicit compatibility interpretation; it does not
claim bit-exact V2200 or V2100 behavior.

## Input interpretation and arithmetic

The software pixel stage interprets interpolated Q as unsigned Q0.24 and U/V
as signed 16.16 Q-weighted numerators (`UQ` and `VQ`). It applies:

```
U = trunc_toward_zero((int32_t)UQ * 2^24 / Q)
V = trunc_toward_zero((int32_t)VQ * 2^24 / Q)
```

This matches the usual perspective interpolation construction and the spec's
reciprocal-plus-multiplier description. The register-domain interpretation is
an inference; the spec does not call the U/V registers `UQ`/`VQ`.

The `MATH_REFERENCE` profile evaluates those ratios directly with signed
64-bit integer arithmetic. It is useful as a high-precision model, not a
hardware profile. Division truncates toward zero. Q=0, Q outside the documented
0.24 range, and corrected coordinates outside signed 16.16 range are rejected
instead of silently wrapping or saturating.

The `SEED_ROM` and `PATENT_CANDIDATE` profiles use the normalized seed index
`(Q << (32 - scale)) >> 19`, where `scale = bit_width(Q)`. The current
research interpretation treats the 32-bit seed word as a Q31 reciprocal of
the normalized mantissa and computes:

```
U = trunc_toward_zero((int32_t)UQ * seed[index] / 2^(scale + 7))
V = trunc_toward_zero((int32_t)VQ * seed[index] / 2^(scale + 7))
```

The V2200 preset uses one fixed-point Newton refinement of the measured seed
before multiplying U and V. Using the seed directly can select the wrong texel
on highly repeated textures, as seen in the 3DMark 99 point-sampling test.
`perspective-reciprocal` selects the raw seed (0) or the refined seed (1) for
measured tables. The V1000 preset uses the raw seed to preserve the measured
`PTST18A` results. The separate RISC `SEED` operation returns the ROM word.

The C generator can build a conservative candidate using the patent-inspired
normalized reciprocal method. It is labeled `RDV_SEED_PATENT_CANDIDATE` and
must be bound explicitly by an integration. The experimental 86Box V2200
board now binds it for RISC `step q` and `seedsr`, since the original 2D
PolylineSolid routine also needs reciprocal seeds. The generic library does
not bind it automatically. Perspective texturing retains its separate
configuration option and provenance checks. Its 15-bit
quantization, Q31 output mapping, and per-index lower-bound construction are
project hypotheses. The patent does not publish the production table, and a
real hardware dump would still be needed to validate the Triangle Engine's
product scaling and rounding.

## Selecting a profile

The generic library initializes in `RDV_PERSPECTIVE_SEED_ROM` mode. Perspective
draws require an externally bound 8,192-word table and fail closed if the
table is missing. This preserves the strict default and the existing
`rdv_risc_bind_seed_rom[_labeled]` API.

`rdv_software_graphics_enable_research_profile()` is the opt-in helper for an
experimental board configuration:

- `RDV_PERSPECTIVE_PATENT_CANDIDATE` builds a 15-bit candidate into caller-owned
  storage and binds it with candidate provenance if no other table is bound.
  An existing non-candidate external binding takes precedence and selects the
  `SEED_ROM` profile without replacing its pointer or provenance. If an
  external table is rebound later, the next accepted draw packet snapshots and
  selects that table automatically.
- `RDV_PERSPECTIVE_MATH_REFERENCE` selects direct ratio arithmetic and leaves
  the RISC seed binding unchanged.

`rdv_software_graphics_set_perspective_profile()` can select any declared
profile while the renderer is idle. Reset preserves the selected profile.
Accepted draw packets snapshot the profile, seed pointer, length, and origin;
rebinding the RISC table cannot change an in-flight packet. The caller-owned
table must remain immutable and alive while referenced.

Perspective correction is performed before the pixel stage calculates the
texture address. Texture reads and render-target/depth writes continue through
the existing local-memory accessors, so memory observers and the board's
cache-coherence path remain in effect. The reciprocal ROM is a separate
caller-owned input and is not cached or treated as VRAM.

## Fidelity boundary

Documented triangle coverage and Q/U/V interpolation can be implemented from
§2.10. Perspective numerator semantics and seed multiplier scaling are
source-informed reconstructions (E1/F1); the exact ROM remains unknown (F0 as
a silicon data set). No patent candidate, generated table, smooth curve, or
passing software regression proves V2200/V2100 bit accuracy. See
[`SEED_ROM_PATENT.md`](SEED_ROM_PATENT.md) for candidate construction details
and hardware-capture acceptance criteria.
