# Multi-stage engineering roadmap

This file describes acceptance criteria; **not a claim that future stages are implemented**. As of 20 November 2026, the [renderer capability matrix](RENDERER_CAPABILITIES.md) is the current graphics inventory; stage notes below are historical checkpoints.

| Stage | Deliverable | Objective exit criteria | Current status |
|---|---|---|---|
| 0 | Evidence system / repository layout | primary sources indexed; two-axis ratings; license boundary; build/tests | **complete** |
| 1A | RISC foundation and decoder | 32-bit words, opcode metadata, explicit five-stage latches, special regs, branch slots, memory, error reporting | **implemented foundation; timing still provisional** |
| 1B | Full RISC ISA | 1B-1 CPU/control/memory implemented with explicit seed/pixel dependencies; 1B-2 special hazards; 1B-3 timing; 1B-4 graphics | **1B-1/1B-2 tested; 1B-3 timing-injection foundation tested; 1B-4 open** |
| 1C | Microcode conformance | all genuine `.UC` ELF loadable segments disassembled, self-checking traces, unknown opcode coverage 0 | **not complete** |
| 2 | 86Box PCI board | config-space identity, BARs, ROM, IRQ, state save, bus mastering and full DMA, strap reset | **not complete** |
| 3 | Display | VGA plane semantics, CRTC timing, PLL, RAMDAC and cursor, VESA/native bridge | **not complete** |
| 4 | Graphics | pixel-mode registers, textures, Z, alpha, dither, triangle and fill engine, queues | **partial functional renderer tested; explicit missing modes and inferred arithmetic/timing remain** |
| 5 | Timing calibration | cache tags/lines, pipeline multi-op scheduling, memory arbitration, foreground/background overlap | **not complete** |
| 6 | Hardware conformance | same driver microcode on 86Box and V2100/V2200 cards, trace/video/dma diff and repro suite | **not complete** |

### Stage 1B precision goals

- **Instruction ISA**: scalar, immediate, vector and vector-scalar ALU; specialized byte/halfword operations; every branch/jump encoding; `getpc`, `halt`, `pre/lv/lvra`; five-stage hazards; `step/stepv`; `draw/rdraw`; triangle and fill launch.
- **Timing**: differentiate X1/X2 issue latencies, multiplier one-cycle delay, special-register write hazards, load interlocks, cache misses, FIFO decode stalls, and draw/fill engine overlap; tie to SPEC Tables 2.3–2.12.
- **Seed ROM**: correlate patents with actual seed ROM dumps. No synthetic lookup table presented as real.
- **Microcode**: parse ELF32 BE 0x3D32 and load `PT_LOAD` segments according to actual linker headers. Never XOR `UC` contents based on statistical guesses.

### Stage 2 precision goals

Expose V2200 PCI device with vendor `1163h`, device `2000h` as specified in §5.1. The V2100 identity must be confirmed independently before registration. Preserve the original `vid_verite.c` V1000 device unchanged. ROM mapping is an external input; no generated boot firmware. Device reset must respect §12, including actual EPROM reset vector and VGA strap state.

### Stage 6 validation protocol

Set up capture matrices by chip and physical board revision. Re-run deterministic RISC snippets, FIFO and DMA saturation tests, CRTC raster scans and true-color reference frame comparisons. Promote claims to E4/E5 only after raw hardware evidence is archived.

## Stage 2A — cache/DRAM research fabric (19 November 2026)

- **Implemented, E1/F2:** tag-based I/D cache timing, optional shared RISC/PCI line buffer, rational SClk↔MClk scheduling, configurable bank/row/refresh service, request-order arbitration, attached write invalidation, and a comprehensive deterministic stress suite.
- **Documented hardware structure, E2:** §2.4 shared line buffer, §3.2 ICacheOff, §5.13 MemCtl and separate memory clock.
- **Unfinished:** data-backed cache, calibrated memory timing, MemCtl bit integration, priority and scanout reservation, true DMA/graphics contention, 86Box device registration. See `STAGE2A_MEMORY_FABRIC.md`.


### Stage 2B (2026-11-19)

Implemented testable cache-byte snapshots, MemCtl field decoder, host PCI
bus separation and experimental 86Box card adapter. Hardware correctness
and native graphics/VGA mode transition remain open. See
`doc/hardware/rendition/STAGE2B_CACHE_BOARD.md`.
