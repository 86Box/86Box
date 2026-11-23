# Vérité V2200 — Win95 icon-load freeze: control-path fixes

## What was wrong in the supplied implementation

The earlier overflow-word staging fix prevents dropped host commands, but does not fix every source of guest synchronization stalls. An audit against the V2200 Rev B technical specification revealed two additional concrete state-model errors:

1. **Idle interrupt (Intr bit 10, `0x400`) was incompletely implemented.** The previous code asserted it primarily upon HoldRISC transitions. The V2200 specification requires the interrupt when the chip *becomes idle* (including RISC input/output stalls and when the graphics units finish), independently of interrupt enable. The chip may remain idle after software W1C-clears the latch without reasserting until the next busy→idle edge. Code now detects this transition at each clock boundary and when HoldRISC changes, including when graphics completes while the core is held or halted.
2. **Flag.PixelBusy (Flag bit 1) always read as zero from the live register.** The architectural read now reflects whether the Fill, Triangle, or Pixel/Draw engine has in-flight work. This is needed for firmware-side graphics completion checks. It remains read-only.

The earlier FIFO backpressure fix and corrected `%llu` `pclog` diagnostics are retained in the full archive. Source modifications in this release are in `board_bus.c`, `board_bus.h`, `register_file.c`, and `test_stage2b.c`.

## Validation performed

- The rebuilt standalone Vérité library and graphics regression suite compile successfully.
- New tests explicitly exercise a real unheld RISC input-FIFO wait with IdleIntr, a pending graphics engine completing while RISC is held, Flag.PixelBusy asserted/deasserted, W1C non-retrigger while idle, reset, and a second rising idle edge.
- The Stage2B regression program, including all new tests, passes.
- Clang syntax-checks the real 86Box bridge (`86box_bridge.c`) against the project headers successfully.
- Standalone CTest: 24/25 pass. The pre-existing `rdv2x_memory_fabric` test fails with `fabric run fault 7 at 00000200`, as it did before these changes. This remains unresolved and is not reported as passing.

## Crucial limitation

**These are genuine, tested synchronization fixes, but the specific Windows 95 desktop deadlock is NOT VERIFIED AS SOLVED.** No bootable Win95 guest image or execution trace of the freeze was supplied, only the display screenshot, the Vérité source archive, and the driver floppy. The driver floppy contains `V20002D.UC` (ELF containing `BltDIB`, `CSrcBlt`, and pattern-blit symbols), but it cannot itself reproduce a running desktop session. If the freeze persists, the next decisive evidence is the **RDV2X CORE FAULT**, **RDV2X FAULT PACKET** (if trace enabled), and native FIFO/core logs from an actual frozen guest, or a repeatable Win95 VM configuration/disc. Neither rendering a plausible picture nor passing synthetic tests establishes that a guest boot is fixed.

## Apply

From an 86Box source tree that already has the earlier FIFO-staging plus `pclog` fixes, place `Verite-V2200-Win95-Idle-Interrupt-and-PixelBusy.patch` alongside the 86Box directory and run:

```
cd 86Box
patch -p1 < ../Verite-V2200-Win95-Idle-Interrupt-and-PixelBusy.patch
cmake --build build/86box --parallel
```

Or replace the source tree using the accompanying full-source ZIP, which includes the preceding fixes. This patch is incremental: it should not be applied directly to the untouched original ZIP.

## Hardware reference

Rendition Vérité V2200 Technical Specifications, Rev B, §§3.2, 5.5, 5.7, 5.9:
https://vgamuseum.info/images/doc/rendition/v2200_technical_specifications.pdf
