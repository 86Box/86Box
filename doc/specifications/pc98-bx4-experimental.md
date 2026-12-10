# PC-9801BX4 experimental firmware profile

The `pc9801bx4` profile uses the user's supplied BX4 ROM banks. It is an
experimental development target, not complete stock BX4 emulation. The VX remains
a separate model with its existing firmware paths, CPU upgrades and RAM limits.
The requested true 386SX model still needs its own identified firmware and
hardware profile; this BX4 entry does not stand in for that model.

The profile is disabled in normal builds. Configure with `-DDEV_BRANCH=ON`
to expose it for development. Standalone machine tests accept the same
option; the default test configuration verifies that BX4 is absent.

## Hardware and implemented scope

[NEC's BX4/U2 specification](https://support.nec-lavie.jp/support/product/data/spec/cpu/95070039-1.html)
identifies the standard CPU as an Intel i486DX2 at 66 MHz, with a DX4 100 MHz
OverDrive option. The machine selector restricts CPUs to those choices. A stock
486SX is not offered. The profile exposes the specified 2 MiB standard RAM and
64 MiB maximum, but high memory and the later machine's memory control hardware
are not yet validated with the firmware.

The current development target reuses the legacy PC-98 dual-GDC graphics,
keyboard, floppy controller, C-BUS peripherals, printer and mouse. It adds
model-specific firmware loading, a 32-bit reset ROM alias, logical flash-bank
selection at 043Fh, a native SDIP NVR backend and the later F6h A20 gate. F6h is decoded only for BX4;
02h enables A20 and 03h masks it. F2h retains the common PC-98 behavior.

SDIP is 24 bytes in two banks selected through 8F1Fh values 80h/C0h; its twelve
byte ports are 841Eh–8F1Eh at intervals of 100h. Guest writes are persisted to
`pc9801bx4.sdip` through the normal per-VM NVR directory. Missing or malformed
NVR starts erased (FFh); firmware owns configuration initialization and parity.
Reset selects bank zero and retains saved bytes. The legacy DIP inputs reflect
the stored SDIP settings. These register and translation semantics are supported
by [MAME's SDIP device](https://github.com/mamedev/mame/blob/master/src/mame/nec/pc98_sdip.h).

The 09A8h display-frequency selector stores bits 0–1, with bit 7 low. Its
reset value is zero. The legacy renderer still uses its existing 24 kHz timing;
31 kHz output timing is not implemented.

The onboard Cirrus Logic GD5430 (1 MiB VRAM by default, 2 MiB optional) is
emulated as an internal PCI function (device 0Ah, 1013:00A0) and as NP2kai's
built-in window accelerator: CA0h-CAFh mirror 3C0h-3CFh, BA4h/BA5h, BAAh,
DA4h/DA5h and DAAh are decoded, FA2h/FA3h and FAAh/FABh are the control
registers (ID 5Bh) and FF82h is the display relay. It is enabled by the
"Onboard Cirrus Logic GD5430 window accelerator" option of the BX4 video device, and is skipped
when a C-bus window accelerator is configured.

The BX4 has an internal PCI bus (configuration mechanism #1 at CF8h/CFCh)
without slots. A host bridge at device 00h reports 1033:0001; that ID is
NP2kai's and is not confirmed from hardware. Port 063Ch selects what the
16 KiB flash window at D8000h shows: bit 0 picks logical bank 0 (1) or the
IDE BIOS in bank 3 (0), and with bank 0 bit 1 picks its upper half. So 01h
shows the PCI BIOS (lower half of bank 0), 03h NEC's ACFG (C-bus plug and
play) ROM in the upper half, and 00h/02h the IDE BIOS. On this firmware
INT 1Ah AH=B1h is not routed to the PCI BIOS; it is reached through the
system BIOS gates (F560:000Ch/000Fh) or the BIOS32 directory, and INT 1Ah
AH=B4h / INT 1Fh AH=CEh reach its ACFG functions. POST initializes the ACFG
ROM once through F560:0015h (FD80:2690h, before the option-ROM scan): it
selects 03h and calls D800:000Ch, which copies the ACFG ROM to 4000:0000h,
runs C-bus PnP isolation there (0259h/0A59h, read ports 0213h-022Fh), takes
3 KiB of the PCI BIOS through 01h and restores the window. The IDE BIOS and
both bank-0 halves call the ACFG runtime (D800:0018h) through a shared gate
at offset 003Ah that selects 03h.

Full firmware setup behavior, PMC and later memory-controller behavior are
missing. The onboard IDE reuses the
Ap/Ap2 interface model (1E8Eh work-RAM gate, DA000h work RAM, task file at
0640h), and the bank-3 IDE BIOS is mapped at D8000h as on the Ap2; the BX4 IDE
BIOS's 0432h bank-select port is not decoded.

9892h/9894h are decoded as read/write latches that power on as zero: the ITF
(F800:4AED) resets the CPU while 9894h bit 3 is set, so an undecoded port
(FFh) kept it resetting before POST. They appear to be CPU clock control
(ITF F800:1C88 programs them before a reset); the clock change is not emulated.

0534h is a read/write latch that powers on as zero and survives a CPU
reset; a write that changes bit 0 resets the CPU as F0h does. The ITF
(F800:430E-433E) writes bit 0 from the CPU-mode setting it keeps in CG
backup RAM, and the setup program's exit path (F800:255C-257E) sets
SHUT0/SHUT1, writes the inverse of bit 0 and halts with interrupts off,
waiting for the board to reset the CPU. Whatever bit 0 switches (presumably
the CPU clock mode) is not emulated.

0439h (DMA access control) powers on as 00h on the BX4, not 04h: the ITF
reads it at every reset (F800:40D6) and treats 00h as a cold start, which
it marks by writing B4h. On any other value it takes the warm-start path,
which trusts the CG backup RAM for the display-mode flag; with that erased
it took the machine for a hi-res one, stored the power-on key flags at
E4000h instead of the CG RAM and read the memory switches from the hi-res
text RAM. This profile does not claim those facilities or successful
operating-system boot. Its title and startup log explicitly identify the
experimental scope.

## ROM input

Supply all eight files `pc98BANK0.BIN` through `pc98BANK7.BIN`, each exactly
32,768 bytes, in `roms/machines/pc9801bx4/` under a configured ROM root. Files
with missing, truncated or oversized banks are rejected. VX firmware is never
used as a fallback. The common character ROMs currently remain under
`roms/machines/pc9801/`; the bank archive contains no character ROMs.

These are logical `getitf98` banks, not raw physical flash-chip order. The
[dump author's ROM-map documentation](https://www7b.biglobe.ne.jp/~marimo9821/knowhow/rommap.html)
describes bank 4 as ITF and banks 5–7 as BASIC and system BIOS. The loader builds
the reset layout from bank 4 and the normal E8000h–FFFFFh layout from banks 5–7.
All eight banks remain available for logical F8000h selection through
043Fh values E0h, E2h, …, EEh. Writing the normal IPL selection at 043Dh restores
the normal mapping. The supplied bank 4 reset vector targets F800:4000, while
bank 7's reset vector targets FD80:0000.

[MAME's NEC driver](https://github.com/mamedev/mame/blob/master/src/mame/nec/pc9801.cpp)
provides an independent reference for the normalized logical-bank ordering and
later PC-98 A20 port behavior. It is not evidence of complete BX4 emulation.
No firmware bytes are committed to this repository.

## Verification

The standalone machine tests use the production machine registration, CPU
catalogue and ROM loader. They verify the allowed DX2/DX4 models, isolated ROM
paths, all exact bank lengths, ITF/BIOS normalization, the 32-bit reset alias and
preservation of VX's 16-bit alias. The video harness exercises actual memory
handlers for reset/normal bank selection and every logical flash bank at low,
16-bit and 32-bit aliases. The shared motherboard harness verifies that F6h
affects BX4 only, ignores unsupported writes and reports active-low A20/NMI
status correctly. SDIP tests cover both banks, persistence across reset/reload,
erased defaults, invalid NVR lengths, selector writes and legacy DIP translation.
The floppy harness also checks that the BX4 powers up with 0439h at 00h
and keeps the value the ITF writes across a CPU reset, and that 0534h
latches and resets the CPU only when bit 0 changes.
These tests pass; real firmware POST and guest boot remain separate runtime checks.

A disposable VM with the supplied ROMs and DX2-66 reached BX4 ITF and wrote
`SET THE SOFTWARE DIP-SWITCH` to native text VRAM. This proves execution from
the supplied BX4 reset bank and display output. The initial 25-second run had
not initialized the disk BIOS vector or BIOS work area; complete POST/boot is
not established by this evidence.

With SDIP and 09A8h implemented, the firmware generates and persists its own
24-byte configuration. A second cold start reads that saved configuration, but
still repeats the configuration-validation/initialization path before normal
BIOS setup. Runtime probes at the SDIP parity tests observe the expected odd
parity for both banks. The later character-generator configuration shadow is
not established: code-mode character 5610h contains FFh in the two bytes that
ITF reads as a checksum length at F800:4741–474Ah, yielding FFFFh. That path scans
further CG storage, including 58xx, while the current VX-derived write decoder
supports 56xx/57xx only. This is a concrete unresolved BX4 configuration and CG
mapping requirement, not evidence that the ROMs are missing. No checksum or
configuration bytes are patched to bypass it.

```powershell
cmake -S tests/machine/pc98 -B build/tests-pc98-machine -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/tests-pc98-machine
ctest --test-dir build/tests-pc98-machine --output-on-failure

cmake -S tests/floppy/pc98 -B build/pc98-floppy-tests -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/pc98-floppy-tests
ctest --test-dir build/pc98-floppy-tests --output-on-failure
```

## Boot status (2026-12-10)

ITF and BIOS POST complete. With an IDE disk laid out in the IDE BIOS's
logical geometry (8 heads, 17 sectors), the BX4 boots from the onboard IDE:
a Windows NT 3.1 disk gets through the IPL and NTLDR into the NT kernel.

Firmware behaviour now modelled for the BX4:

* 9892h/9894h clock control latches (ITF F800:4AED resets while 9894h bit 3
  is set).
* The onboard IDE work RAM at DA000h (ITF F800:1BF2) and the bank-3 IDE BIOS
  at D8000h.
* The BIOS shadow RAM. The ITF copies the BIOS into the RAM under
  E0000h-FFFFFh through the 80000h-9FFFFh window (0461h, bank =
  (value & FEh) << 16, 08h = identity), switches E8000h-FFFFFh to the copy
  with 053Dh bit 1, and then patches it. At F800:19DA it stores the IDE BIOS
  drive mask at F8E8:0010 from F0h bits 5/6 (active-low IDE presence per
  channel). F0h now reports an IDE device on the first channel. Only bit 1
  of 053Dh is modelled.
* The ITF L1 cache test, which on the BX4 runs on 5800:0000 (F800:16CB)
  rather than the Ap2's 8000h.
* The DRAM row controller at 0530h (index) / 0531h (data). Index n (0-9) is
  the first MiB that row n decodes, and 80h|n the last. The ITF sizes the
  fixed DRAM at the bottom by address wrap-around (F800:0B1B), then empties
  the rows (F800:1211) and sizes each row above it the same way (F800:0C12,
  0D60). Rows wrap inside their bank. The installed RAM is laid out as
  power-of-two banks of up to 16 MiB, because the configuration does not
  describe the SIMMs. The A0000h-FFFFFh RAM is not remapped to the top on
  the BX4, so POST reports installed memory less 1 MiB (for example
  `640KB + 7168KB` with 8 MiB), and from 16 MiB up less a further 1 MiB for
  the 15-16 MiB hole (`640KB +14336KB` with 16 MiB, `640KB + 63488KB` with
  64 MiB). The ITF's alias test writes at a row's start + 2, 4, 8 and
  16 MiB while the row ends at FEh, so the decoding mapping covers 1 MiB to
  256 MiB; with 64 MiB the top row starts at 48 MiB and its 16 MiB probe
  lands at 64 MiB (it stopped there before, and POST printed
  `MEMORY ERROR 0004000000 FFFFFFFF`).

* The PEGC 256-colour graphics, shared with the Ap2 model. The ITF tests
  its linear VRAM at F00000h (F800:1416, `EXTENDED GVRAM ERROR` without it),
  and the BIOS switches to 256 colours itself (bank 6 offsets 6231h and
  7D4Fh).

POST now completes without error messages at 4, 8, 16, 24, 32, 48 and
64 MiB.

* The setup menu. Holding HELP at power-on makes the ITF select flash
  bank 3 at F8000h (043Fh <- E6h, F800:2541) and call FA00:0000h, the
  System Setup Menu in bank 3 offsets 2000h-7FFFh (environment, DIP switch
  1-3, power saving and I/O device pages). It writes the SDIP and the CG
  backup RAM and leaves through the 0534h reset. This needs the 0439h cold
  start: on the warm-start path the HELP flag was never seen.
* The ACFG ROM through 063Ch = 03h (see above).
* The C-BUS I/O wait. Like the Ap2, the BX4 now charges about 1.2 us per
  transfer to ports below 0100h and 3FD9h-3FDFh (src/cpu/pc98_wait.c),
  which includes the 8253 and the 5Fh wait port. Without it the ITF's 8253
  tests failed: with the accurate PIT (`pit_mode = 0`) it latched counter 0
  two OUTs after loading FFh in mode 0 before the counter had moved
  (`TIMER ERROR`, F800:0383-03C9), and with the recompiler IRQ0 had not
  followed a count of 1Ah within ten `out 5Fh` waits
  (`TIMER INTERRUPT ERROR`, F800:04A2-04C9). Only the default fast PIT
  under the interpreter got through. POST now passes with either PIT and
  either CPU core.

With the window fixed, a PC-9801-27 SASI disk boots: the IDE BIOS is no
longer run by the F560:0015h ACFG call, so the option-ROM scan reaches the
SASI ROM (D7000h) before the IDE BIOS (D8000h) and it owns DA/UA 80h (BDA
04B0h = D7h). With no IDE device the ITF leaves 063Ch at 01h, which hides
the IDE BIOS from the scan altogether. With an IDE disk and a SASI board
both fitted, the SASI disk is 80h and boots; the IDE BIOS installs no unit
then (it claims 80h only while BDA 04B0h is free, bank 3 offset 071Eh).

Disk boot limits that come from the firmware itself:

* The IDE BIOS uses a fixed 8-head, 17-sector logical geometry. An image laid
  out with another geometry, such as a 4-head SASI-style HDI, loads the wrong
  sectors after the IPL.

## Remaining issues (firmware analysis, 2026-12-10)

Found by tracing every port the supplied firmware touches through POST, the
setup menu and disk boot, and reading the code that uses them. None of these
stops POST or booting.

* Onboard sound is missing. The setup menu offers Sound, its interrupt
  (INT0/INT1/INT41/INT5) and a microphone volume, and the ITF (F800:293B)
  programs a PC-9801-118 style interface: index 0C24h with data 0C2Bh/0C2Dh
  (indices E0h-E2h, table at F800:2A8D), reads the A460h sound ID, then a
  CS4231 codec at 0F40h-0F48h (0F44h index with the INIT bit, 0F45h data,
  I25 version register), with an OPN at 0188h/018Ah. No such device exists
  in 86Box, so the profile has no sound device.
* The second IDE bank is not decoded. The IDE BIOS selects the bank through
  0432h (unit / 2), saves and restores it in its interrupt handler around
  0433h <- 01h and reads 0430h there (the comparison is a no-op). Only bank 0
  exists, so F0h reports no device on the second channel and IDE CD-ROM or a
  third/fourth disk cannot be reached.
* 063Dh is undecoded and reads FFh. Bit 1 places the IDE BIOS work at
  E600h/E800h in hi-res mode only. Bit 6 is a board strap the ITF tests in
  nine places: with it set, a CPU whose reset signature is 043xh (DX2) is
  recorded as 0480h (DX4) by the patch at F800:6A20, so the diagnostic banner
  (CTRL+GRPH+CAPS+KANA at power-on) reports `Processor is DX4` and
  `CPU Clock is 100MHz` for a DX2-66, and the ITF sets up the PMC (6A40h),
  picks different factory defaults (2E9Bh) and CG flags (1901h, 6A71h).
  What the strap means on the board is not known, so it is left as found.
* Keyboard commands are not acknowledged. The ITF sends 9Dh (LED set) at
  F800:4F06 and waits for FAh, retrying four times; the emulated keyboard
  only implements reset, which costs about 0.1 s. The BIOS itself sends no
  commands.
* The power-management controller is absent. Its index/data pair at
  0411h/0413h fails the ID probe (index 00h should read 10h, 50h, 90h, D0h
  in its top bits, F800:4264), so the ITF skips its table; 0B00h/0B02h
  (indices 55h, 59h, 5Ch, 69h), 0238h-023Ch and 98D7h are written without
  effect. The setup menu's power-saving page (disk motor timeout) has
  nothing to drive. Other undecoded ports the ITF reads or writes during
  POST without a visible effect: 0022h, 002Bh/002Dh, 006Ch/006Eh,
  00A7h, 0128h, 0138h, 0149h, 0434h-0436h, 045Fh/0467h (read into CG
  backup RAM), 0567h (the fixed-DRAM size mask), 0610h (POST progress
  codes), 063Eh/063Fh, 09AEh, 0FACh and 98E0h.
* 18F0h/18F2h is an undecoded index/data pair. Index 16h is set to 0 and 1
  around display resynchronization (F800:5284-53A6) and in the BIOS's
  256-colour switch (bank 6 offset 62C1h), index 17h bit 0 gates the PCI
  BIOS's ESCD accesses to CG 56xxh/57xxh (bank 0 offsets 0517h/052Ah), and
  index 15h is written four words and read back five, which the ITF saves
  in CG 562Ah/562Bh (F800:546F-551A); those reads give FFFFh.
* The second serial port (2nd CCU in setup; BIOS ports 0140h-014Eh) and
  31 kHz display timing (09A8h) are not emulated.

