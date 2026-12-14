# Graphics interface contract

The RISC describes graphics operations using `rdv_graphics_packet`, which is
**internal project transport**, not a Rendition-defined binary ABI.

## API responsibilities

| Callback | Required semantics | Error semantics |
| --- | --- | --- |
| `submit(user, packet, &token)` | Accept exactly once; immutable packet; return unique token | A stall must produce no side effects |
| `poll(user, token, &done)` | Poll a previously accepted token; never resubmit | Non-`RDV_OK` propagates to RISC |
| `tick(user, cycle)` | Optional clock advance, even while RISC stalled | Non-`RDV_OK` is fatal in the core |

`rdv_risc_bind_graphics()` is a configuration action; call it only with the
RISC held and engines quiescent. A binding does not prove hardware semantics.

## Asynchronous lifetime

- `step` completion blocks younger work that needs its shadow state.
- `rdraw` completion blocks X2 while the asynchronous engine runs.
- `fill` runs asynchronously until another conflicting operation waits.
- `tri` runs asynchronously; shadowed register writes wait until complete.
- A halted CPU does not implicitly cancel engine work. Call
  `rdv_risc_graphics_tick()` to continue external engine time.

The current core deliberately serializes more operations than the hardware
might require: this is E1/F2 conservative scheduling. Exact overlap and
resource sharing require differential measurement.

## Board-bound software backend

The board binds `rdv_software_graphics` and an explicit `rdv_pixel_registers` pointer through `rdv_software_graphics_bind_pixels()`. The opaque `risc->pixel_user` callback context is not cast to a renderer state object. Rebinding active work is ignored; reset first. Reset cancels work and clears private shadows while preserving explicit bindings.

Supported commands snapshot pixel inputs at acceptance; source texel memory remains shared VRAM. GPU reads use `rdv_memory_read_local()` and bypass RISC data-cache snapshots. Writes use `rdv_memory_write()` so shared-memory observers and coherence invalidation remain active. Completion is polled during normal RISC clocks as well as explicit halted-engine clocks. Completed tokens remain pollable without resubmission.

The [capability matrix](RENDERER_CAPABILITIES.md) lists supported formats, arithmetic policies and rejected modes. The renderer is an implementation behind this API; the packet remains a project transport rather than a hardware descriptor.

## Known limitations

- The RISC operand packet contains snapshots of physical register locations.
  Supplementary draw and triangle reads use forwarding and have raw-RISC regressions; physical bypass timing remains unvalidated.
- The packet includes fill-register and triangle-shadow snapshots, but it is
  not a complete hardware engine-state save image. The partial software backend does not imply full pixel-hardware coverage.
- Some silicon-illegal/undefined cases are reported as structured errors in
  strict mode. This is an emulator diagnostic policy, not a claim that the
  real Vérité raises equivalent exceptions.

The test callback in `tests/test_stage1b4.c` is intentionally small, and
returns completion after arbitrary *test* delays. It is not a renderer.
