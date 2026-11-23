# Stage 1B-1: CPU, control flow and memory instruction completion

**Historical checkpoint:** This document preserves its original stage scope. Statements about absent rasterizers, cache/board facilities or untested integration are not the current feature inventory. See [RENDERER_CAPABILITIES.md](RENDERER_CAPABILITIES.md) and the current [validation ledger](VALIDATION.md).

**Review status**: C11 build + tests verified on Linux/GCC. Hardware truth is **not** inferred from passing this test suite. `E` = evidence; `F` = current implementation fidelity.

## Change manifest

| Opcode family | Opcodes implemented this stage | Delivery | Evidence |
|---|---|---|---|
| special scalar/vector ALU | `0E 0F 1E 1F 2E 3E 42 52 53 C0 C1 C2 C3 C4` | `src/risc/special_alu.c` | SPEC §2.3 pp8–9; §3.4–3.5 p26 (E2/F1) |
| special pixel-register stores | `4E 4F 5F` | `risc/pipeline.c` + `risc/memory_ops.c` | SPEC §2.3 p9; §4 p28 (E2/F1 interface) |
| absolute jumps with delay slot | `6C 6E` | `risc/pipeline.c` | SPEC §2.5 p11; ROM-page mapping is E1/F1 |
| prefetch and 64-bit vector load | `73 74 75` | `risc/memory_ops.c` | SPEC §2.4 p10 (E2/F1, no real cache yet) |
| 64-bit vector and scattered stores | `7C 7D 7E 7F` | `risc/memory_ops.c` | SPEC §2.4 p10 (E2/F1, no DRAM timing) |

This brings **execution-path coverage to 124 / 164 named opcodes**. The other 40 are `step/stepv`, graphics draw, fill and triangle instructions. 124 does **not** mean 124 validated complete silicon operations.

## Semantic details implemented

- `clip/clipi/clipv/clipvs` update the six-bit Clip history, **setting a bit when signed S2 > S1**, and retire the flags in program order; vector comparisons append even then odd.
- `f2i` is implemented in bit-level IEEE754 binary32 with floor rounding and signed saturation; no dependency on host floating-point mode. Inputs outside the specified scaling range (S1 > 30) and NaNs generate explicit configuration errors rather than unverifiable results.
- `abs` uses S1 as its argument; the 32-bit minimum stays unchanged under wrapped absolute value. `getxy/getyx/getra/getgb` generate even/odd 16.16 register pairs. `sort` selects Seg0..2 and appends four clip bits with S1/S2 tie priority.
- `seedsr/seedsri` determine Scale and the normalized 13-bit index and read an **externally bound 8192-word seed ROM**. Without a ROM, execution returns `RDV_ERR_UNIMPLEMENTED`; no fabricated table is bundled. Exact actual ROM data and stage hazards remain missing.
- `sprii`, `spri`, `spr` provide indexed Pixel Engine writes through `pixel_register_write`. The CPU reports an error when no engine is attached. This is an instruction interface, **not** a working pixel engine.
- `pre` and `lvra` request prefetch by callback or record the request. `lv/lvra` read paired big-endian words. `sv` writes two big-endian words; `sy`, `scr`, and `scb` write only their documented byte lanes, leaving untouched bytes intact.
- `jmp/jmpl` execute their delay slot. High-immediate-bit address-to-ROM resolution currently follows sign-extended 24-bit word addressing (E1). Verify on actual hardware before promoting this rule.

## External hardware boundary

`rdv_risc_bind_seed_rom(r, table, 8192)` **borrows** a 8192-word output table. The CPU does not own it. Supply values observed from hardware; a test fixture is not such a source. The pointer survives `rdv_risc_reset_held`, and may be unbound with `(NULL,0)`.

`rdv_risc_bind_pixel_registers(r, user, callback)` is required for all SPR forms. Without it, instructions fail visibly. This is the intended future interface to the pixel-engine register file.

`rdv_risc_bind_prefetch(r, user, callback)` optionally accepts cache-hint requests. With no callback, the CPU records the address and count; it does **not** claim a cache hit or emulate line-fill bandwidth.

## Remaining work outside 1B-1

1. True special-register hazards, cache/line-buffer timing, FIFO special-vector semantics, multiplier and dual-issue latencies (1B-2/1B-3).
2. Step, vector step, parallel/parameterized draw, fill and triangle engine launch and interlocks (1B-4).
3. Hardware-dumped seed ROM, original microcode conformance and V2100-versus-V2200 distinctions (1C/6).
4. The complete 86Box PCI/video card, VGA/CRTC and rasterizer (Stages 2–4).

## Running tests

```
cmake -S src/video/rendition/v2x00 -B build/rdv2x -DBUILD_TESTING=ON
cmake --build build/rdv2x --parallel
ctest --test-dir build/rdv2x --output-on-failure
python3 src/video/rendition/v2x00/scripts/verify_evidence.py
```

The suite is specification-driven and intentionally synthetic: it checks software logic, **not** hardware equivalence.
