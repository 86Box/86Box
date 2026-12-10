# V2200 option BIOS BankSelect byte-lane regression — corrected

## Failure reproduction

The real V2200 option BIOS, while switching to the 640×480 8-bit native
framebuffer, performs byte I/O writes to the third byte of the `BankSelect`
register (`I/O offset 0x76`). The supplied trace records writes
`0x1f, 0x1e, ..., 0x00`, and later VRAM-sizing probe values including
`0xf0, 0xd0, ...`.

The Stage 2E deep-audit implementation rejected every `outb` to 0x76 with
`RDV_ERR_ALIGNMENT` (diagnostic `result=8`). Consequently `bank_select`
remained zero. The guest repeatedly rewrote the first 64 KiB of VRAM and
could not populate a 640×480 8-bit framebuffer of 307,200 bytes through the
banked window. Observed coverage: `native_written=65536`,
`unknown=241664`, `vesa_hi=0000ffff`.

This is **not** a problem with the CRTC resolution, pitch, or pixel clock.
The failure was introduced by the source's decision to enforce only full
32-bit transactions. The option BIOS demonstrates that this restriction is
incompatible with the actual software using the card.

## Register interpretation

V2200 Technical Spec Rev B January 1998, Table 5.2 (printed page 40):

- Native I/O `BankSelect`: base offset `0x74`, 32-bit register.
- Bit 31: select BIOS ROM instead of local memory.
- Bits 23:13: 8 KiB-aligned base for the 64 KiB VESA aperture at `A0000`.
- All other bits are reserved and documented as zero.
- The host is x86/little-endian. Offset `0x76` therefore targets bits 23:16.

For example, `outb(base + 0x76, 0x1f)` sets the register's byte 2 to 0x1f,
producing an aperture base of `0x001f0000` (31 × 64 KiB). All of these
bits are within the *documented* `BankSelect[23:13]` field. This is **not**
unsupported addressing merely because the public register table calls it
32-bit. Native PCI I/O transactions may carry narrower byte enables.

## Implementation

`src/board/board_bus.c` now:

1. Accepts 8-, 16-, and 32-bit aligned accesses contained entirely within
   offsets 0x74–0x77.
2. Merges writes into the current 32-bit register in little-endian order,
   retaining unchanged bytes.
3. Discards reserved bits, retaining only bit 31 and bits 23:13.
4. Synchronizes `board.bank_select` and the shadow `native[0x74..0x77]`.
5. Implements matching width-aware byte/word/dword readback.
6. Does **not** auto-advance the bank, wrap out-of-bounds VRAM, force a
   synthetic image, or change native CRTC rendering.

`tests/test_stage2c_vga.c` now tests read/modify/write and legal/reserved
bits. The new `tests/test_bankselect_bios.c` replays all 32 observed bank
indices, checks three addresses in each 64 KiB page, then performs real
banked VRAM writes for all 307,200 framebuffer bytes and checks 640×480
indexed scanout at several lines.

## Evidence and remaining limits

The option BIOS byte-I/O pattern is **software-corroborated (E3)**. The
exact partial-access behavior of the physical V2200 register, including
unusual unaligned widths or reserved bits, is still **not hardware-tested**.
Our merge semantics are a conservative host-interface model (E1/F2).
The change is not claimed proven for V2100 silicon.

This patch was verified with standalone GCC and Clang tests and targeted
ASan/UBSan tests, **not** a complete 86Box guest boot. If a framebuffer
problem remains, compare `RDV2X BANK ACCESS` result codes and the
`RDV2X FRAME COVERAGE` statistics after installing this version.

A prior audit (`VRAM_DEEP_AUDIT.md`) stated that partial BankSelect writes
should be rejected. **That finding is superseded by this concrete BIOS
trace, which demonstrates that rejecting the byte writes was a bug.**
