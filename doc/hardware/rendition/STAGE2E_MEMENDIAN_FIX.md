# Stage 2E — Correcting native VRAM PCI byte lanes

**Observed signal**: User-supplied VRAM path diagnostic recorded 2,131,504 VESA aperture bytes written, no PCI linear framebuffer bytes and no FIFO submissions. The video mode was 640x480 indexed colour, with `MemEndian=01`. The last sampled frame contained partially nonzero data and an eight-pixel grid artifact.

## Confirmed source-level defect

V2200 Rev B Section 5.4 specifies `MemEndian=01` as the setting that **keeps byte data addresses the same on x86 and V2200**. The previous `host_lane()` routine mistakenly applied the table's wire-order swap directly to the emulator's already big-endian RISC canonical memory. In mode 01, a byte write at address 0 stored in VRAM byte 3 instead of byte 0. Its own regression suite asserted that reversed physical address despite the spec wording.

For the emulator's canonical big-endian RISC backing memory, the corrected mapping is:

| MemEndian | Host PCI lane -> canonical RISC byte lane | Required semantic |
|---|---|---|
| 00 | 3,2,1,0 | 32-bit host numeric word is the same when RISC loads it |
| 01 | 0,1,2,3 | Host and RISC byte addresses agree |
| 10 | 2,3,0,1 | Pairwise swapped byte groups |
| 11 | 1,0,3,2 | Host and RISC 16-bit halfword addresses/values agree |

These are **software-level semantics derived from Table 5.4**, not a claim of physical bus signal timing. The VESA aperture already calls the host-memory interface using one-byte accesses, so it benefits from the correction without a separate implementation.

The new `test_vram_endian.c` checks each of the four modes with independent backing-memory byte oracles, native RISC reads, VESA bank-translation, and an 8-bit 640x480 scanout through the CRTC.

## Remaining uncertainty

The log's final BankSelect value `0` does not prove it stayed zero throughout the run; complete bank-write records are required to determine 640x480 framebuffer coverage. This patch corrects one demonstrable byte-order defect but does **not** prove that the visual artifact is fully resolved. No hardware boot has been performed here.
