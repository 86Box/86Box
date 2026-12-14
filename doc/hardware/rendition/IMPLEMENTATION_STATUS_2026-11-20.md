# Verite V2200 implementation checkpoint — 20 November 2026

This checkpoint incorporates the supplied Idle-Interrupt-and-PixelBusy source archive and subsequent live Windows 95 icon and line-drawing fixes. Earlier audit documents describe earlier checkpoints.

## Fixed failures

- GETPC produces the PC+8 link required by genuine microcode relocation.
- Native parallel texture copies support packed 8/16/32-bit Replace data and both directions.
- PCI register accesses charge the host emulator bus timings. Ordered host staging preserves acknowledged FIFO words; it is a software compatibility policy, separate from the physical 32-entry input FIFO.
- IdleIntr records busy-to-idle transitions, PixelBusy reflects pending rendering, and the scheduler services admissible staged writes and pending idle edges without spinning on a full held FIFO.
- The experimental V2200 board binds an explicitly labelled reciprocal candidate. Ordinary 2D PolylineSolid uses STEP Q even without perspective texturing; absent seed data previously faulted at PC 0x46ec.
- TRI accepts a constant destination pair to discard its auxiliary vector addition. The genuine MonoSourceBlt icon-mask path uses FE000000 at PC 0x3cfc.
- All single-pixel foreground and opaque background colors use canonical ARGB, independently of destination format. Parallel draws retain packed native lanes. Native-format reinterpretation previously rejected or corrupted line/icon colors supplied by the original driver.
- Fully enabled solid fills coalesce aligned 8/16-bit pixels into coherent word stores within the existing clock budget. Edges and partial masks retain their normal handling.

## Validation

- Full 86Box Release application compiled and linked using MSYS2 MINGW64.
- All 24 tests available in this Windows standalone configuration pass with assertions enabled. The previously reported memory-fabric failure does not reproduce in a clean build.
- Production and test C/H files were formatted and checked with the upstream 86Box clang-format configuration; generated evidence code remains generator-owned.
- The installed Windows 95 reference driver was exercised on Biostar M5ATA, Pentium 90, 32 MB RAM, V2200 with 4 MB video RAM, native 640x480 RGB565 output.
- Desktop icons and the Welcome window render. My Computer opens and its window moves with the background restored. Date/Time Properties renders its calendar, analog clock, text and buttons, and the clock continues updating.
- The final clean guest run records zero GPU core faults and zero failed host FIFO writes. Its five staged words are all delivered, and its final pending count is zero.

The clock check used a fresh copy of the installed-driver disk after an earlier disposable run entered a VGA recovery path following graphics faults. Original downloaded media and the user-installed master disk were preserved.

## Fidelity limits and remaining work

The authentic 8192-word reciprocal seed table remains unavailable. The bound RISC table is an E1 reconstruction, not a hardware dump. Perspective multiplication, AA coverage, memory arbitration and the ideal fill-throughput budget retain explicit inference limits. The mathematical perspective-texturing option remains separate from the RISC seed binding.

This is representative Windows 95 2D validation at one native mode, not exhaustive driver, DirectDraw, game, 3D, timing or hardware conformance. Other resolutions and V2100 compatibility remain unverified. Reserved or unsupported states continue to return explicit errors.

No private BIOS, driver microcode, guest disk or proprietary Rendition source is included in the redistributed source archive.
