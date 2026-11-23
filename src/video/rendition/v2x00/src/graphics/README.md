# Graphics instruction boundary and partial software renderer

The RISC instruction modules capture commands and perform architectural register updates. `software.c` and `software_draw.c` provide the board-bound functional backend. This is a partial renderer with explicit mode rejection, not complete V2200 silicon emulation.

- `packet.c`: immutable operand/state snapshots, including forwarded triangle parameters.
- `step.c`, `draw.c`, `fill.c`, `triangle.c`: RISC-side arithmetic, writeback and launch semantics.
- `engine.c`: asynchronous submit/poll/clock and exactly-once command ownership.
- `software.c`: fill rendering, backend lifecycle and ideal parallel-word scheduling.
- `software_draw.c`: step shadows, parameter mapping, pixel arithmetic/conversion, nearest affine texture and DDA triangle rendering.
- `software_internal.h`: private backend interface.

The authoritative current support and rejection matrix is [RENDERER_CAPABILITIES.md](../../docs/RENDERER_CAPABILITIES.md). [GRAPHICS_INTERFACE.md](../../docs/GRAPHICS_INTERFACE.md) describes the API. Stage 1B-4 documents are historical interface milestones and do not describe today's renderer coverage.

`RDV-EVID-085` includes explicitly reconstructed normalized-product rounding; `RDV-EVID-086` covers the documented triangle edge-register path. No synthetic seed ROM is presented as authentic, and no proprietary CSIM production code was copied.
