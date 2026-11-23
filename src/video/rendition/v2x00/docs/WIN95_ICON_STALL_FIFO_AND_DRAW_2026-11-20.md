# V2200 Windows 95 icon-loading stall: host FIFO delivery and additional graphics paths

Date: 20 November 2026. Applies to the experimental 86Box Rendition Vérité V2200 implementation in this source tree. This document supersedes the bounded FIFO-wait approach discussed in the earlier root-level `WIN95_GPU_FIFO_FIX_REPORT.md`.

## Scope and evidence

The screenshot shows a partially drawn 640x480 Windows 95 desktop, an hourglass cursor, and no completed icons. It does not disclose the GPU's RISC PC, FIFO occupancy, pending commands, guest-side driver wait address, or a trace of the instant the desktop stopped updating. Consequently the following is a **concrete code-level failure and fix**, not a proven full-guest reproduction of the exact screenshot. A live Win95 boot with logging is still required.

The uploaded driver floppy contains genuine 2D microcode (`V20002D.UC`, SHA256 `a2f0b92ca651cdc759e27d4d49ee83d8e2bbb3076fd9e6988a97163f8825b8fb`). Its ELF32 BE image loaded successfully. The standalone RISC conformance tool retired 24 setup instructions in 100,000 clocks and then waited for the host input FIFO without a core fault. This only validates firmware initialization without 2D command traffic; it cannot validate Win95 icon blits.

## Root mechanism repaired: lost PCI input FIFO words

The host calls `native_write()` synchronously for PCI I/O and MMIO. The existing code called `rdv_board_native_write_wait()` for FIFO writes at offsets `0x00`, `0x04`, `0x08`, and `0x0c`. It gave the 32-entry device FIFO a bounded 32,768-clock chance to become writable. If the RISC was held, halted, stalled, or unable to consume enough words, this returned `RDV_STALL_INPUT`. The 86Box callback could not return a PCI RETRY, so it returned to the guest having **never committed the x86 write**. A partially delivered blit or rendering packet leaves the driver waiting for a completion word/event that cannot be produced.

The host bridge now calls `rdv_board_host_fifo_write()`, which accepts one dword exactly once into either the real FIFO or a dynamically grown, **host-only ordered staging queue**. The queue stores both the original four-lane FIFO aperture and the word. `rdv_board_tick()` pumps oldest staged words into the physical FIFO before/after running the RISC, applying the existing byte swaps through the normal native-write path. `InputFree` reports zero while any older host writes are pending, including the FIFO-low interrupt-watermark calculation. SoftReset atomically cancels uncommitted host staging words along with the hardware FIFO. The bridge logs a fatal staging-allocation failure instead of quietly implying that the write was delivered.

This is an **86Box compatibility policy**; it is not a claim that V2200 silicon has a 1-million-entry hardware queue, nor a cycle-exact model of PCI RETRY/wait states. The hard staging limit is one million dwords. A truly unconsumed stream can still exhaust memory or wait forever; it will no longer quietly corrupt the command stream at 32,768 clocks.

## Other source changes

- The native `Mode` register at `0x72` rejects direct 16-/32-bit writes while preserving the separately documented `0x70` dword that spans Scratch/Mode/Scratch1.
- The software Draw engine now accepts `DrawCtl.pair1=14` (vertical `Y,U`) and the documented odd `Q` pair forms with the required preceding `step q` and at least two pairs. These were previously rejected despite being listed in Table 2.9c and section 2.9 of the V2200 specification.
- Parameterized textured draws can perform `UQ/Q` and `VQ/Q` interpolation with an explicitly selected reciprocal profile. The default remains strict: absent an authentic reciprocal table, it does **not** invent production seed-ROM data. The 86Box V2200 settings now offer `Experimental mathematical perspective correction (not hardware-exact)` (off by default), which enables the existing mathematical reference evaluator.
- The 86Box periodic engine and first-fault logs report `host_fifo_pending`, cumulative `staged`, and `drained` counters. `scripts/analyze_win95_gpu_stall.py` recognizes the new `FIFO STAGED`, `FIFO WRITE FAILED`, and `ENGINE STATUS` messages and flags persistent unretired queues for inspection.
- Updated regression expectations account for the explicitly modeled cbrush/mblt Table 2.11d setup clocks. No graphics latency was deleted just to make the tests pass. Updated reset-state tests respect documented partial known-bit defaults rather than inventing a reset scissor image.

## Tests executed

The standalone V2200 CMake Debug build completed; **25 / 25 CTests passed**. The host FIFO backpressure test includes a 132-write burst (32 physical FIFO words + 100 staged), aperture byte swaps, staging queue growth, readback watermarks, exactly ordered drainage and pending-word cancellation across reset. Software Draw covers vertical `Y/U`, rejected unprimed Q, valid primed Q, and a reference-profile perspective texture read (UQ=2, VQ=0.5, Q=0.5 -> U=4, V=1). The real 86Box host bridge also passed `clang -std=gnu11 -fsyntax-only` with the repository's public include directories.

```sh
cmake -S src/video/rendition/v2x00 -B build/rdv2x-debug -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON
cmake --build build/rdv2x-debug -j8
ctest --test-dir build/rdv2x-debug -j8 --output-on-failure
```

The test suite does **not** run the Windows 95 driver in a booted 86Box guest. No claim of a fully verified Win95 fix, untested chipset timing, authentic seed math, or complete stub implementation is made.

## How to determine whether the icon freeze is resolved

1. Back up the existing VM/VHD, apply the new source, and build 86Box with the V2200 research card enabled. Do not replace the guest driver while comparing this change.
2. Enable the existing `RDV2X_TRACE_LEGACY_VGA` trace build switch, reproduce the desktop setup, and collect the 86Box log. Leave the math-perspective option off for the initial A/B comparison.
3. Run `python src/video/rendition/v2x00/scripts/analyze_win95_gpu_stall.py 86box.log` and inspect the last `RDV2X ENGINE STATUS` and `RDV2X CORE FAULT` entries. If `host_fifo_pending > 0` while `retired` never advances, examine whether the RISC is held, halted, waiting for input or output, or faulted. A fault's opcode and packet state identify the next rendering feature to implement.
4. Verify that the icons finish drawing, pointer and keyboard input remain responsive, and a window can be moved/redrawn repeatedly. A mouse cursor that moves over a frozen desktop is not sufficient evidence of graphics-command completion.

## Remaining unsupported or unverified areas

The many intentional `RDV_ERR_UNIMPLEMENTED` results are not interchangeable stubs: some reject reserved encodings, invalid state, missing authentic seed data, incomplete synchronization or unverified hardware modes. Replacing all of them with success would make faults silent and can break 2D driver progress in more subtle ways. Continued work requires a real command trace to prioritize the mode actually used by Win95 and to validate correct guest-visible completion semantics. Hardware-identical texture multiplication, complete 3D calibration, and a Win95 boot replay remain outstanding.

Reference: Rendition *V2200 Technical Specifications*, Rev B, January 1998, §§2.9, 2.11, 4, 5. The specification is available externally; no copyrighted proprietary ROM, `.UC`, or driver is included with this source distribution.
