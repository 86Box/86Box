# V2200 native-display / VESA memory audit

## Evidence

- V2200 Spec Rev B §5.2 Table 5.2 p40: `BankSelect` is a 32-bit register. Only bits 31 and 23:13 are defined. An aligned 64-KiB A0000 bank maps the named byte offset into local VRAM; there is no documented automatic advance.
- §5.4 p41: `MemEndian=01` preserves byte address identity; the Stage 2E correction is reflected in this release.
- §5.13 p44: MemAdrSwizzle controls physical memory organization and is **not** permission to invent different CPU-visible logical bank addresses.
- §5.14 pp46–47: 640 x 480, 8-bit indexed scanout, base 0, 640-byte pitch require 307,200 framebuffer bytes.
- §11 p57: the VESA banked window is 64 KiB and supports 8-KiB-aligned banks. Native VESA modes can be activated by BIOS calls before any Windows driver.
- The original V2200 PCI option ROM supplied with this project contains the observed 640x480 timing constants; it was examined, but is **not** redistributed.

## Observation from user trace

- 2,131,504 byte writes through VESA, none through linear BAR0, and no native FIFO words in the sampled run.
- `BankSelect=0` in all logged writes and end-state, so **at most the first 65,536 byte addresses** were populated by that VESA path.
- The framebuffer consumes 307,200 bytes. At least 241,664 bytes cannot be attributed to that VESA path, although VGA and other paths may have modified them.
- An 8-pixel grid of artifacts is consistent with stale VGA-plane memory but not proof of its precise byte origin.

## Findings and corrections

1. **Fixed independent register-state divergence:** `rdv_board_native_write(0x70, 4, ...)` modifies the Mode byte at 0x72, but the original board updated `device.vga_mode` only for writes starting at 0x72. A C regression tests the documented mixed-width access.
2. **New exact positive-evidence tracing:** with `RDV2X_TRACE_LEGACY_VGA=ON`, `RDV2X FRAME COVERAGE` counts output framebuffer bytes that have been written through native VESA or LFB callbacks. Unmarked bytes are **unknown, not necessarily unwritten**: earlier planar VGA writes and other uninstrumented engine paths may have populated them.
3. **Consistent bank-register access validation:** A previously accepted write to 0x75/0x76/0x77 changed only shadow bytes, not BankSelect. It is now explicitly rejected as an unsupported partial access, preserving state coherence. **Partial-write hardware support is unknown**; do not assume this rule matches actual silicon.
4. **Rejected bank accesses:** `RDV2X BANK ACCESS` records attempted bank-register accesses at 0x74..77, including rejected writes and writes silently accepted only into shadow bytes without changing the effective bank. The public spec calls this a 32-bit register; rejecting such accesses could matter for guest compatibility, but broadening the behavior without a captured guest request or silicon evidence would be speculative.

## What is not fixed

This release **does not** auto-increment BankSelect, clear VRAM on mode changes, synthesize pixel data, reinterpret the 640x480 timing, or assert a successful guest display. Those would conceal the underlying issue and violate the documented model. To establish why guest software did not select other banks, capture actual rejected accesses, VESA write coverage, and (where possible) the guest software's VBE bank-control calls.

## Retrace

```bash
cmake -S . -B build/86box -DRDV2X_FOUNDATION=ON -DRDV2X_REGISTER_RESEARCH_CARDS=ON -DRDV2X_TRACE_LEGACY_VGA=ON
cmake --build build/86box --parallel

grep -E 'RDV2X (FRAME COVERAGE|BANK ACCESS|VESA WRITE|MEMORY CONTROL WRITE)' 86box.log > vram-coverage.txt
```

The trace requires running the **new binary**. The extra one-byte-per-VRAM-byte provenance map only exists in explicitly enabled diagnostic builds.

## Correction based on later BIOS traces (2026-11-20)

**The earlier conclusion that byte/halfword BankSelect writes should be
rejected is wrong for this BIOS.** The subsequently captured
`vram-coverage.txt` shows real V2200 option ROM code issuing a sequence
of byte writes to offset `0x76`; each was rejected with `result=8`.
These writes select legitimate 64-KiB-aligned windows through the documented
`BankSelect[23:13]` address field. The revised code implements subword
host I/O write merging and consistent readback. See
[`V2200_BIOS_BANKSELECT_FIX.md`](V2200_BIOS_BANKSELECT_FIX.md).
