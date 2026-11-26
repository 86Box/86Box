# V2200 renderer capabilities and reconstruction limits

Current inventory: 20 November 2026. This document supersedes older stage statements that no rasterizer is present. It describes the supported software paths, not complete V2200 hardware or accelerated guest-driver conformance. The V2100 compatibility pass has not been performed.

The primary reference is the V2200 Technical Specifications, 1159-001, ECN#0058, Rev B, January 1998: sections 2.6-2.11 and 4.1-4.13. `RDV-EVID-082` covers fills, `RDV-EVID-085` covers the partial pixel/draw implementation and its declared reconstruction policies, and `RDV-EVID-086` covers triangle edge-register rendering. The composite draw claim is conservatively E1/F1 because some arithmetic is inferred; this does not downgrade the underlying explicitly documented register definitions. Passing software tests does not establish silicon-exact behavior.

## Supported command paths

| Path | Current support | Boundaries |
|---|---|---|
| Fill Engine | `mbltfo`, `fill`, `mbrush`, `mblt`, `mbltf`, `cbrush8`, `cbrush16`, `cbrush32`, `cbltf`; documented legal 8/16/32-bit combinations, masks, offsets, brushes, FIFO and chromakey; Table 2.11d startup latency and cbrush reissue-elision state | Register-source `mblt` offset plus length greater than 256 rejects; no invented wrap beyond the eight defined source words. cbrush startup is elided only when the previous Fill Engine command was a cbrush and the current format/offset/brush inputs have unchanged RISC register-write generations. Per-pixel fill progress remains a functional schedule because the specification does not calibrate local-memory throughput. Table 2.11a/c takes precedence over contradictory color-brush prose. |
| Step / stepv | Shadow updates, scalar/vector RISC ADD, count, direction, component saturation, FGColor field preservation and reciprocal seed lookup | The experimental V2200 board binds a labelled reciprocal candidate for ordinary 2D polylines. The generic library requires an explicit binding. The authentic table remains unavailable. |
| Parallel draw | Native packed 8/16/32-bit foreground lanes and SrcFmt=0 Replace copies; single/repeated and resetting `drawpxy`/`rdrawpxy`; word-edge count, both X directions, Cnt/X restoration | Native copies require all-one source masks, no clamp/swap/filter, and the documented dU direction encoding. Other texture modes, depth, blending, alpha rejection and dither reject. Patterning requires the documented left-to-right minimum width. |
| Parameterized draw | Single/repeated documented parameter-pair mapping; XY, color/intensity, alpha and Z iteration; signed count behavior | Pair1 vertical mode 14 (Y/U), odd pair1 Q mappings and reference-profile Q-perspective texture interpolation are implemented; Q requires a priming step and at least two parameter pairs. Authentic reciprocal seed data is still required for the hardware-table profile, and illegal/incomplete RGB iteration sets reject. |
| Triangle / trapezoid | Hardware edge-register DDA; YMid transitions; increasing/decreasing walks; reverse spans and swapxy; line, span, dot and aaedge primitives; persistent mono shadow replication | AA uses an explicit two-column linear coverage policy (RDV-EVID-095), not a silicon-validated coverage equation. Reserved primitive encodings reject. |
| Triangle attributes | Diffuse, alpha, Z, Q, U/V, fog and specular gradients feed the shared pixel pipeline; perspective uses the explicitly selected reciprocal profile | Color start values require microcode precorrection. Authentic seed-ROM contents and exact multiplier rounding remain unavailable; research profiles are explicit. |

The triangle packet captures forwarded shadow-register values, and the `tri` vector ADD is applied before launch. Raw RISC regressions exercise a just-written edge gradient and a final XY pair supplied by `tri`. Pending-triangle writes to physical a0-q15, including segmented aliases, wait for completion; unrelated r240 work can proceed. The resetting E5 draw performs its destination vector ADD exactly once.

## Pixel formats and operations

| Facility | Supported behavior | Explicit limits |
|---|---|---|
| Destination formats | 332, 8-bit intensity using red, 8-bit alpha, 565, 4444, 1555 and ARGB8888 | Reserved formats reject. |
| Source formats | Direct 332, intensity, alpha, 565, 4444, 1555, ARGB8888; indexed 4-bit with 565/4444/1555 palettes; Y0CrY1Cb/Y0CbY1Cr 4:2:2. SrcFmt0 inherits DstFmt. | Indexed chromakey is illegal per Rev B and rejects. |
| Source addressing | Byte-aligned SrcBase, including texels crossing words; documented stride sums; receive-time U/V masks, SwapUV, clamp, wrap, and nearest or bilinear filtering | Filter interpolation uses an explicit integer policy because Rev B does not specify internal product precision. |
| Foreground/background | All single-pixel parameterized and triangle draws consume canonical ARGB; parallel draws select packed native FG/BG lanes by destination alignment | Destination packing follows shading. This matches Rev B sections 4.9/4.10 and the original driver's explicit 565-to-RGB conversion before line and icon-mask draws. |
| Conversion | Documented nearest integer padding when expanding packed colors; SrcColorNoPad/DstColorNoPad left-align packed fields; destination packing uses high bits | These tests validate the selected documented conversion rules, not unspecified internal multiplier widths. |
| Scissor / pattern / ROP | 0 <= X,Y < 2048 and programmed half-open scissor; transparent/opaque MSB-first pattern, offset advances even for scissored pixels; all 16 native ALU truth tables | Pattern restrictions for parallel draw remain enforced. |
| PMask | Encoded destination-plane mask after conversion and native ROP; actual VRAM writes use coherence observers | Fill SDRAM byte enables and SGRAM bit masks remain separate fill semantics. |
| Depth | All eight comparisons and conditional 16-bit Z write; triangle subpixel correction; step/parameterized Z; Z-overflow scissor | Stored Z uses input 21.11 bits26:11, excluding the documented five overflow bits. The stored representation is a derived reconstruction. |
| Alpha / pick | Reject source alpha <= threshold; passing visibility sets PickHit before PMask | Tests include rejection at equality and a hit with zero PMask. |
| Destination reads | Read only when needed by ROP/mask/blend; actual reads invalidate DstColor; DstRdDisable uses explicitly valid canonical ARGB DstColor | Destination read padding/BGR does not alter DstColor's canonical interpretation. |
| BGR | Source BGR after unpack; destination BGR after texture/blend and before pack; destination reads convert back for arithmetic | Lower-depth parallel BGR remains rejected. |
| Dither | Exact documented 4x4 matrix and X/Y offsets, RGB addition/saturation before reduction to 6/5/4/3/2 bits | Parallel dither rejects. Alpha uses high-bit packing. |
| Texture function | Replace, Decal and Modulate; bilinear direct, indexed, and YUV sampling; source chromakey | Fractional texture interpolation uses the reconstruction policy below. Perspective requires an explicitly selected seed or research profile. |
| Blend, haze, and color space | All documented factor codes 0-11 and 15, fog, triangle specular addition, YUV-to-RGB conversion | Signed-add factors use explicit inferred arithmetic; YUV mode rejects simultaneous fog and blending as required by Rev B. |

FGColor component updates preserve unrelated fields and saturate the incoming 16.16 components to 0-255. They switch current foreground interpretation to ARGB; a later native foreground SPR switches it back. This private reconstruction state is not claimed to be an authentic hardware state-save image.

## Reconstructed normalized arithmetic

Rev B specifies normalized texture functions and names blend factors, but does not establish the internal fractional product precision and rounding. This implementation uses the following explicit compatibility policy, rather than claiming hardware-exact fractional arithmetic:

```text
normalized(n) = floor((n + 127) / 255)
DecalRGB = normalized(ColorRGB * (255 - TexAlpha) + TexRGB * TexAlpha)
DecalAlpha = ColorAlpha
ModulateChannel = normalized(ColorChannel * TexChannel)
BlendChannel = min(normalized(S * Fs + D * Fd), 255)
FogRGB = normalized(FogRGB * (255 - f) + SrcRGB * f)
SignedFactor15 = 2 * selectedColorChannel - 255
SpecularRGB = min(SourceRGB + (IterS ? InterpolatedSpecularRGB : SpecColor), 255)
```

The normalized helper sums exact integer products and rounds once to nearest after division by 255. Bilinear interpolation uses two separable 8-bit fractional weights and rounds each axis to nearest. Blend source-alpha saturation uses `min(SrcAlpha, 255 - DstAlpha)`; signed-add factors are modeled as signed channel multipliers. The table specifies the factor names but not these internal encodings, so they remain reconstruction policies. Texture-function output is reduced to eight bits before later blend arithmetic. Blend0 and Blend1 endpoints do not depend on fractional rounding. Fog uses the normalized policy. V2200 Rev B §4.1 and the RRedline Programmer’s Guide describe a specular add and identify the SpecColor register as the default when a vertex has no specular color. Physical comparison is still needed for precision and stage ordering.

The implemented order is pattern/scissor, source sampling/chromakey, alpha visibility, Z overflow/depth visibility, YUV/specular/fog/blend processing, optional destination BGR, documented RGB dither/pack, native ROP and PMask. PickHit is set after visibility and before PMask. Physical comparison is still needed for precision, rounding and uncertain stage ordering.

Each textured draw samples the level selected by the programmed SrcBase, SrcMask, and source stride. A neighboring level can be blended in a second draw through DstMode. Level selection and pass setup are the responsibility of guest graphics code. Parameterized draws use the masks and axis assignment captured when U and V are written, with compatibility handling for the single-row Win95 indexed blits.

## Ownership, memory and scheduling

The board binds an explicit pixel-register state object to `rdv_software_graphics`; the generic RISC pixel callback context remains opaque. Submission accepts an immutable command exactly once or returns a stall/error before acceptance. Repeated polling does not repeat output. Reset cancels work and clears private state while retaining bindings. Graphics work can continue after CPU HALT.

Source/destination/Z GPU reads use `rdv_memory_read_local()` to bypass RISC data-cache snapshots. VRAM writes use `rdv_memory_write()` and retain invalidation/write observers. Pixel register inputs are snapshotted at acceptance; texture contents remain shared VRAM. A bounded error discovered during rendering may leave earlier writes in place; this is an emulator fault policy, not a silicon exception claim.

The wrapper follows the documented ideal parallel word budget of 4/sizeof(pixel) lanes, limited by the first/last word edge. Parameterized draw, fill and triangle scheduling remains a functional model, including span setup work; memory contention and actual throughput are not calibrated. This is not cycle-accurate hardware timing.

## Validation and remaining work

The current MSYS2 MINGW64 GNU 16.2 suite passes 23 CTests. The draw source/tests also pass `-std=c11 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`. Expected numeric values are specified independently in `tests/test_software_draw.c`; the tests do not call renderer helpers to construct their oracle.

Coverage includes native foreground round-trips, all direct source expansions with Pad/NoPad, unaligned texels, packed destination formats and masks, all ALU modes, dither values, reconstructed blend/Decal/Modulate results, stepRGBA and interpolated colors, triangle coverage/depth, receive-time UV masks, source/destination BGR ordering, and raw RISC rendering through HALT. Raw tests also cover exactly-once E5 updates and triangle shadow barriers.

Full 86Box integration separately passed genuine V2200 BIOS, VBE101, VBE111 and raw RISC fill diagnostics. Each of the three full-frame pixel checks had zero mismatches among 307200 pixels. This does not establish a working accelerated Windows driver, a representative 3D application, or physical-card fidelity.

Remaining graphics work includes indexed/YUV textures, filtering, clamp/SwapUV, complete triangle UV receive-time state, perspective with authentic seed evidence, fog/specular, missing primitives and iteration modes, full hardware state save/restore, calibrated arbitration/timing, and genuine driver/application traces. Historical stage and review documents retain their original conclusions as dated checkpoints; this matrix is the current renderer inventory.
