# Stage 2C — 86Box SVGA integration for V2100/V2200

**Status:** Functional compatibility routing (E2/F2 for V2200 decode, E1/F1 for the
V2100 transfer assumption). No guest BIOS POST or native-video verification.

## Principle: one VGA implementation, not two

The experimental host adapter owns exactly one `svga_t`, initialized using
`svga_init` and using `svga_in`, `svga_out`, the existing 86Box banked VGA
memory handlers, VGA latches, palette, registers, timing and renderer.
Both the native local-memory BAR and the legacy VGA aperture operate on the
same `svga.vram` storage used by the RISC and memory fabric. The host adapter
must invalidate the RISC's data caches after a generic planar VGA store.

**The old Stage 2B implementation had a correctness flaw:** a generic SVGA
GDC6 mapping change could restore `svga->read/write` defaults, causing legacy
VGA writes to bypass the coherency wrapper. Stage 2C installs both mapping
handlers and the SVGA driver's stored handler pointers.

## Mode handling — V2200 specification §§5.11–5.12, 11

| Mode bit(s) | PCI decode | VGA I/O | `A0000` mapping | VGA scanout |
| --- | --- | --- | --- | --- |
| VGA_Mode | enabled | generic 86Box SVGA | planar VGA (GDC6 mapping) | yes, except native VideoEnable |
| Native + VESA_Mode | enabled | generic SVGA registers | 64 KiB linear window | no |
| Native, no VESA_Mode | enabled | none | none | no |
| Any | PCI decode disabled | I/O or memory disabled according to command bits | off if memory disabled | display mode independent |

The host adapter recomputes IO/memory decode on PCI command/BAR writes and
writes to the native `Mode` register (`0x72`). Both VGA and VESA share their
register state. Native `CRTCCtl.VideoEnable` (bit12, `0x84`) takes VGA output
priority even when `VGA_Mode` is set, per table 5.14a.

### VESA bank behavior

`BankSelect` (`0x74`) uses bits `[23:13]` as an 8 KiB-aligned local address
and bit 31 to select the real BIOS option-ROM image (not synthesized ROM).
The `0xA0000` window is 64 KiB long and is read and written through board
memory accessors. It does not run planar VGA read/write logic. Out-of-range
accesses return open bus or are dropped; VRAM does **not** wrap silently.
The precise relationship of the RISC EPROM and x86 option ROM on each OEM
board is *not* established by this software. ROM banking currently reads
from 86Box's loaded x86 option-ROM bytes and must be verified on real cards.

### Other compatibility details

- Read-only VGA extended ports `0x3DE` and `0x3DF` return the high bytes of
  BAR0 and BAR1 (V2200 spec table 11g).
- `VGA_Extend` resets to Compatibility=4 (spec §5.11).
- `MiscOut` resets to color-mode `0x01` (§11).
- The model preserves 86Box's ordinary GDC, sequencer, CRTC, attribute,
  DAC, latch and planar memory semantics rather than shadowing them.
- PCI legacy VGA decode is separately gated from native register IO decode.
- In native mode the generic VGA output is suppressed. **Native Vérité CRTC,
  PLL, RAMDAC/CLUT, native scanout, and real VESA blank status still need work**.
- `VGA_32` fast 32-bit writes and special `VGA_Extend.FastMode` behavior
  are not yet separately modeled, and are not claimed hardware-accurate.

## Tests

`tests/test_stage2c_vga.c` exercises all 16 mode combinations against the
8 common PCI-command bit combinations, bank limits, ROM selection, extended
ports, reset defaults and board mode transition writes. The 86Box host adapter
is also compile-checked as a separate object if the source tree is located
under a checkout containing 86Box headers.

This is a **software-contract check**. A successful adapter object compile
is not a full 86Box executable build and does not establish V2100/V2200
hardware compatibility or BIOS POST.
