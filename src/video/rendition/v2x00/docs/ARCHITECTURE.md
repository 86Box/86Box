# Architecture and cycle contracts

**Historical checkpoint:** This document preserves its original stage scope. Statements about absent rasterizers, cache/board facilities or untested integration are not the current feature inventory. See [RENDERER_CAPABILITIES.md](RENDERER_CAPABILITIES.md) and the current [validation ledger](VALIDATION.md).

## Chip scope and provenance

Primary direct specification is **V2200** Rev B 1/98; we use V2100 as a separate variant whose details must be measured. The V2200 specification §12 states that the RISC PC becomes `0xfffffff0` and execution starts from **EPROM** following reset. The initial Stage-1 model deliberately starts *held* without an EPROM image. This is a host-side test harness behavior, not a claim that physical V2200 reset is held. Once a verified 128KiB EPROM is supplied, an eventual board reset sequence must model the documented fetch from EPROM.

### Physical blocks (V2200 Fig. 1, page 4)

- PCI/AGP interface and PCI bus master
- RISC core with I-cache and D-cache
- local memory controller with RAM/EPROM
- programmable pixel engine, triangle engine, memory fill engine
- VGA, CRTC, RAMDAC, video capture and video output
- input FIFO (32 words) and output FIFO (8 words)

Each block has a separate ownership boundary. **None may access 86Box globals from the portable RISC**. The eventual adapter supplies callbacks for host memory, IRQs, clocks, and video scanout.

## RISC pipeline (SPEC §2.12 p24)

| Stage | Source-defined role | Stage-1 model |
|---|---|---|
| F | Fetch from instruction cache | 32-bit BE instruction fetch; no cache hits/misses yet |
| D | Decode and source-reg read | explicit, side-effect-aware FIFO reads, register forwarding |
| X1 | ALU, pixel launch or address calc | scalar and selected vector integer/branch; draw opcodes fail rather than bypass |
| X2 | second execution, load/store and tag checks | memory read/write, no cache timing yet |
| W | register writeback | state commit and instruction retirement |

The in-order pipeline is explicitly **single instruction per cycle**; selected vector instructions perform two ALU operations (two output lanes), but pairwise multiplication and lane-specific resource timing remain uncalibrated. The complete V2200 can issue multiple operations per instruction and has special graphics operations. The hardware's exact hazard forwarding and cache delay model require further testing. The current implementation has a five-latch model with forwarding for scalar ALU results, a conservative one-instruction load interlock, a non-interlocked special-register hazard diagnostic, and explicit stall counters. It is `E1/F2` as a timing model, not cycle accurate. Operations can be observed with `rdv_pipeline_format()`.

### Branch semantics

SPEC §2.5 p11: conditional and most jump instructions have a **non-annulling** delay slot. A taken branch leaves the instruction at `PC+4` in the pipeline and flushes the wrong-path fetch. Relative branch offsets are scaled by four relative to the delay-slot PC. `halt` and `getpc` do **not** have a branch delay slot. The foundation's branch tests verify those software semantics. ROM-region address wrap and internal fetch scheduling remain low-confidence until hardware-tested.

### Register file and hazards

SPEC §2.2 pp6-7, §3 pp25-27: direct GPRs are `r128..r255`, `r64..r127` indirectly address those registers through four 3-bit segment pointers in the `seg` special register. Constants and read-only masks occupy low registers. `r33` is the FIFO accessor; `r32` swaps input word byte order. Special registers have **non-interlocked hazards**: the foundation reports a strict diagnostic rather than inventing a forwarding result. Source position/flag semantics need differential traces.

### Memory

SPEC §5 p38: local RISC region `0x00000000..0x00ffffff`, EPROM `0xfffe0000..0xffffffff`, and mapped hardware registers near `0xffe0xxxx`. All RISC accesses are big endian. MMIO callbacks return unimplemented if no block owns the address. Access outside mapped local memory returns a memory error; **there is no ROM mirroring or default instruction pattern**.

### DMA

SPEC §6 p50: DMA descriptor is a pair of 32-bit words at 8-byte alignment: a host physical `address` followed by a `length`/link/swap word. A link descriptor points to the next descriptor list; null link terminates the chain. Entries may not cross the 16KiB command-block boundary. Stage-1 moves one dword per call, respecting FIFO capacity and refusing to claim DMA completion when the host bus is unavailable. **This is a functional protocol model, not calibrated PCI arbitration**.

### Unimplemented architecture (intentionally explicit)

Hardware triangle setup; parameterized and parallel drawing; fill engine; reciprocal seed ROM contents; I/D caches and SDRAM/SGRAM timing; interleaved memory banks; multi-operation instruction issue; vector ALU; context switching and state restore; PCI BAR and 86Box device registration; DAC/CRT/video-out timing. These are staged tasks, not silently enabled facilities.

### Stage 2A timing fabric

The RISC's existing `rdv_timing_callback` can bind the `rdv_memory_fabric` scheduler. This model has I/D and shared RISC/PCI **timing tags**, not cached bytes; data still comes from `rdv_memory`. External masters share the same configurable FCFS service slots. SClk/MClk are related by an explicit rational ratio. The cache geometry, row mapping, refresh and arbitration timings are hypotheses (E1/F2), not physical Vérité measurements. Details: `docs/STAGE2A_MEMORY_FABRIC.md`.
