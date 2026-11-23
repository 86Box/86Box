# Stage 2B: data-backed cache, DRAM arbitration and experimental PCI/VGA adapter

**Historical checkpoint:** This document preserves its original stage scope. Statements about absent rasterizers, cache/board facilities or untested integration are not the current feature inventory. See [RENDERER_CAPABILITIES.md](RENDERER_CAPABILITIES.md) and the current [validation ledger](VALIDATION.md).

**Status: software-contract tests pass. Actual V2100/V2200 hardware and guest-driver startup are NOT validated.**

## Source precedence and evidence

The primary hardware source is *V2200 Technical Specifications*, 1159-001 Rev B (January 1998):
§2.4 (big-endian local loads and shared line buffer), §2.12 (RISC F/D/X1/X2/W),
§5.1 (PCI BAR layout), §§5.2–5.4 (native I/O and MemEndian), §5.13 (MemCtl/Diag)
and §6 (PCI bus-master DMA). This directly documents the V2200. Generalization to
V2100 is **E1** unless separately supported by driver traces or hardware.

The public X.Org PCI device inventory describes the shared V2000/V2100/V2200
vendor/device identity **1163:2000**. That does not prove all three have
identical board straps, revision IDs, VGA firmware or memory configurations.

Source provenance is recorded in `evidence/claims.csv` (RDV-EVID-047..055).
The `verite.3d32.org` site remains supplied but unverified in this environment;
no unseen page is used as evidence. Original Rendition CSIM/UC binaries and
patents are NOT copied into this GPL source release.

## 1. Data-backed cache semantics

`src/memory_controller/fabric.c` maintains **direct-mapped, software-policy
cache-line snapshots** of local VRAM. Instruction fetch calls
`rdv_memory_fetch`, while RISC loads use `rdv_memory_read`. Memory observers
try to satisfy requests from a valid cache-line payload and read backing
VRAM for a miss. RISC and memory writes invalidate affected tag and payload
entries; host/legacy VGA direct writes must explicitly invalidate the fabric.

The authoritative VRAM array is never replaced with a separate shadow copy.
Line-byte size, associativity, miss penalties, prefetch behavior, and cache
coherence policy are an **E1/F2 experimental model**, not an extracted I/D
cache implementation. The model does not reproduce genuine silicon cache RAM
contents, eviction arbitration, write allocation, writeback buffers or all
self-modifying-code edge cases.

## 2. Local SDRAM/SGRAM and host bus

`memctl.c` decodes the documented V2200 configuration fields: SDRAM/SGRAM,
CAS selection, bank count, speed enumeration, refresh settings, and selected
memory gating controls. `fabric.c` schedules RISC, PCI local-memory access,
DMA local-memory writes, pixel, fill, triangle and scanout requests on an
**unverified deterministic FCFS timeline**. PCI host-memory fetches reserve a
**separate host-bus timeline**, not local DRAM clock cycles.

Known limitations:

- `MemCtl` decoding is documented; physical chip-select wiring, actual bank/row
  selection, refresh command timing, read-turnaround and arbitration priority
  are not established from measured hardware.
- Graphics and scanout requests are API-capable, but a complete rasterizer
  and physical display arbitration **are not yet connected**. The standalone
  contention tests submit synthetic clients only.
- Synchronous `rdv_fabric_read_master` and `write_master` helpers remain
  research interfaces, not a fully deferred byte-transaction engine.
- `MemDiag.ICacheOff` is honored, but other diagnostics should be considered
  provisionally implemented unless individually tested.

## 3. Portable board model

`include/rdv2x/board_bus.h` and `src/board/board_bus.c` own PCI config,
BAR registers, native register access, FIFO transactions, selected MemEndian
modes, local VRAM, explicit host physical-memory callbacks and resumable DMA.

The model starts in VGA mode with the RISC held. **No synthetic ROM,
statistical XOR microcode loader or magic host-function trap exists.**
The RISC requires appropriate uploaded instructions and hardware-visible
execution control. DMA descriptors are processed incrementally, preserving
FIFO backpressure and recording a completion interrupt only after completion.

This is **not an entire verified V2x00 register implementation**. Unknown
registers may be diagnostic shadows; no claimed accelerated 2D/3D mode.

## 4. 86Box adapter

`src/board/86box_bridge.c` compiles only with `RDV2X_FOUNDATION=ON` and
`RDV2X_REGISTER_RESEARCH_CARDS=ON`. It creates two **experimental** card
selections, retains the upstream V1000 registration, and uses 86Box SVGA for
legacy VGA output and PCI bus services. Real x86 option ROM images are
required at:

- `roms/video/rendition/v2100.bin`
- `roms/video/rendition/v2200.bin`

The adapter provides PCI BAR0/1/2 access, optional PCI expansion-ROM mapping,
IRQ connection and host-memory DMA callbacks. V2200 RAM options are 2, 4, 8
and 16 MiB, with **board wiring still inferred**. Native 3D/2D pixel, triangle
and fill rasterization is missing. Windows acceleration and real option-ROM
POST have not been verified.

**86Box application build restriction:** This environment lacks Freetype
libraries/headers, so full application CMake configuration could not finish.
The adapter was **syntax-compiled against 86Box headers**, not linked into
and boot-tested in a functioning 86Box executable. Build with real dependencies
installed before testing a guest BIOS.

## 5. Standalone verification

From an 86Box root containing this subsystem:

```sh
cmake -S src/video/rendition/v2x00 -B build/rdv2x -DBUILD_TESTING=ON
cmake --build build/rdv2x --parallel
ctest --test-dir build/rdv2x --output-on-failure
python3 src/video/rendition/v2x00/scripts/verify_evidence.py
```

Optional full 86Box build, only where all upstream build dependencies exist:

```sh
cmake -S . -B build/86box -DRDV2X_FOUNDATION=ON \
  -DRDV2X_REGISTER_RESEARCH_CARDS=ON
cmake --build build/86box --parallel
```

Checks cover payload coherence and direct-write invalidation, memory-class
contention, host DMA independent timeline, MemCtl decode and gating,
transactional failed writes, BAR and register APIs, host-memory DMA into
InputFIFO, and IRQ completion/acknowledgement. Passing software tests cannot
replace hardware timing verification.

## 6. Next prerequisites

1. Finish VGA-native mode/CRTC/RAMDAC and real BIOS POST tests in 86Box.
2. Attach functioning pixel, fill and triangle raster engines; currently only
   the RISC opcode dispatch/packet layer is implemented.
3. Build fully deferred memory requests, ensure DMA and scanout arbitrate from
   actual render/video clients, and investigate direct-map cache model fidelity.
4. Add firmware, driver and original `.UC` loader conformance tests. Do not
   assume Creative CGL streams and Rendition ELF images share a loader format.
5. On a future system with real V2100/V2200, compare register traces, cache
   effects and cycle timing; until then leave those fields E1.
