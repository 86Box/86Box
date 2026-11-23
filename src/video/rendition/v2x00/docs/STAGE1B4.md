# Stage 1B-4 — Graphics instruction handoff and synchronization

**Historical checkpoint:** This document preserves its original stage scope. Statements about absent rasterizers, cache/board facilities or untested integration are not the current feature inventory. See [RENDERER_CAPABILITIES.md](RENDERER_CAPABILITIES.md) and the current [validation ledger](VALIDATION.md).

**Release:** Stage 1B-4 (19 November 2026)

**Scope:** Vérité V2100/V2200 RISC-side handling of `step`, `stepv`,
`draw`, `rdraw`, `fill`, and `tri`. These instructions are **dispatchable**
with a bound test/graphics engine, but the project does **not** yet contain
working Pixel/Fill/Triangle rasterization hardware. It is not a complete GPU.

## Source priority and confidence

| Evidence | Use | Confidence |
| --- | --- | --- |
| Rendition V2200 Technical Specifications, 1159-001 Rev B, January 1998, §2.6–2.11 pp12–23 | ISA, operands, engine concurrency rules | E2 (documented V2200) |
| Recovered WINSPD3D/CSIM | External historical simulation context only | E3 (authentic source), does **not** imply silicon-matched timing |
| Rendition patent corpus | Hardware implementation ideas and test hypotheses | E1–E2 where individual details are traceable |
| [Vérité reference site](https://verite.3d32.org/) | User-provided additional archival reference | E0 (site not retrievable in this environment; content not used as proof) |
| Emulator packet and callback interface | Engineering contract, not a hardware register | E0/F2 |
| V2100 inheritance of V2200 operations | Chip-family hypothesis | E1; unverified on V2100 silicon |

A patent or a working software test cannot promote E1 to E5.

## Decomposition

```text
src/graphics/
  packet.c       # validated instruction metadata, register-state snapshots
  step.c         # scalar/vector ADD, count, seed-dependent stepping
  draw.c         # single-draw D update, repeated-draw destination preservation
  fill.c         # per-scanline address update, legal length checks
  triangle.c     # two-lane ADD and triangle engine interface
  execute.c      # instruction-family-specific X1 dispatch
  engine.c       # submit/poll/clock, deterministic asynchronous ownership
  internal.h     # internal, module-private prototypes
include/rdv2x/graphics.h  # stable consumer-facing API
```

The engine contract carries an immutable packet and a completion token.
`submit` **must** accept a command exactly once or return a stall without
side effects. `poll` never begins a new command. `tick` advances an external
engine by one emulated clock. The core tracks pending fill, draw, and triangle
operations separately, and never substitutes host C rasterization for
hardware-specific RISC instruction semantics.

### RISC-side implemented behavior

- **Step/stepv:** scalar/vector register additions; shadow register
  payloads sent to the engine. `step cnt`/`stepv cnt` load the engine's
  count from S2 high half. `step q`/`stepv qu` requires an explicit
  8,192-word seed ROM binding and records seed/index/scale.
- **Parallel/parameterized draw:** parameter group sizes, register pair
  alignment, DrawCtl mode validation and count snapshots. Single-draw
  destination registers are updated once by addition when count permits;
  repeated forms leave the destination registers intact.
- **Fill:** source address/length register pair, RISC destination
  `address + delta`, length constraints, independent asynchronous job.
- **Triangle:** DrawCtl V2000-mode guard, vector add, register snapshot,
  independently running triangle job. Writes to shadowed registers block
  while the triangle job is outstanding.
- **Scheduling:** repeated draws and step updates wait for completion;
  fills and triangle operations can continue after the CPU proceeds. An
  independent `rdv_risc_graphics_tick()` advances a backend even when
  the RISC has halted. Retry loops cannot duplicate accepted submits.
- **Fill and triangle hazards:** a0/a1/a2/a3/a8..a15 register-write
  distances, triangle-to-fill spacing, and direct pending-DrawCtl forwarding
  for the no-hazard V2000-mode transition.
- **Illegal/unknown operations:** no backend means an explicit
  `RDV_ERR_UNIMPLEMENTED`; invalid operand alignment or mode is
  visible rather than interpreted as a NOP.

### Deliberate limits

1. **No raster output yet.** The core does not implement textured spans,
   depth, antialiasing, perspective divisions, fill memory writes, or
   triangle edge walking. All 40 opcode entries have a **dispatch path**;
   they do not have complete graphics behavior.
2. **No hardware timing claims.** Conservative cross-engine exclusion,
   packet timing, packet capture, and completion stalls are an F2 model,
   not measured Rendition silicon behavior.
3. **Partial shadow detail.** Full DrawCtl parameter selection, register
   banks, Q pipeline, forwarding between every in-flight draw parameter,
   SGRAM fill arbitration and contentions remain open.
4. **Live ROM data required.** Seed lookup must be bound explicitly. An
   experimental patent-generated table is not loaded automatically.
5. **Current upstream integration incomplete.** The full archive remains
   based on the supplied 86Box snapshot; it does not register a bootable
   Vérité PCI adapter.

## Tests and acceptance

The C regression target `rdv2x_stage1b4` checks:

- All 40 graphics opcodes go through an attached test engine.
- Count shadow updates and single draw register writes.
- Correct operand/snapshot metadata for fill and triangle.
- Back-to-back fill serialization and triangle shadow hazards.
- Exactly-once command submission after repeated callback stalls.
- Explicit DrawCtl mode violations and absence of external seed data.
- Continued asynchronous engine progress after the CPU halts.

The tests use a **software test adapter**, not a physical V2200 oracle.

## Build

```sh
cmake -S src/video/rendition/v2x00 -B build/rdv2x -DBUILD_TESTING=ON
cmake --build build/rdv2x --parallel
ctest --test-dir build/rdv2x --output-on-failure
python3 src/video/rendition/v2x00/scripts/verify_evidence.py
```

The next high-value stage is a graphics-engine implementation that consumes
these immutable packets, with known-answer pixel tests and hardware
comparison traces. It should not be declared faithful until differential
observations support that claim.

## Post-release independent check pass

Audit patch 1 corrects four independently reproduced problems (packet forwarding, per-opcode fill hazards, FIFO/fill arbitration, signed draw counts). See [`AUDIT_2026-11-19.md`](AUDIT_2026-11-19.md). This does not promote the RISC timing model beyond F2 or make the graphics engines functional.
