# PC-9801BX4 and PC-9821Xe10 experimental firmware profiles

The `pc9801bx4` and `pc9821xe10` profiles run NEC's firmware from the user's
supplied ROM banks. They are experimental development targets, not complete
emulation of either machine. The VX remains a separate model with its existing
firmware paths, CPU upgrades and RAM limits. The requested true 386SX model
still needs its own identified firmware and hardware profile; neither entry
stands in for that model.

Both profiles are disabled in normal builds. Configure with `-DDEV_BRANCH=ON`
to expose them for development. Standalone machine tests accept the same
option; the default test configuration verifies that they are absent.

## One firmware, two boards

The supplied BX4 banks are also the PC-9821Xe10's firmware. The
[MiSTer PC-9821 core](https://github.com/doublej472/MiSTer_PC9821), built from
a real Xe10, cites the same code at the same offsets: the setup program in
bank 3 2000h-7FFFh called from bank 4 254Ch, the sound POST at bank 4 293Bh,
the 8F1Eh/043Bh code at bank 4 148Ah and 244Eh, and the CG accessor at bank 3
2322h, all byte-for-byte as here. In 86Box both machines are the BX4 board
family (`PC98_MODEL_BX4`) with a board variant that each machine's init selects
(`pc98_board_variant`). The firmware tells the boards apart by the 063Dh strap
(below). What differs:

| | PC-9801BX4 | PC-9821Xe10 |
|---|---|---|
| CPU | i486DX2-66 (Intel DX4-100 OverDrive offered) | Am486DX4-100 (resets with 0432h, no CPUID) |
| 063Dh strap | BDh: bit 6 clear | ECh (measured): bit 6 set |
| F0h | drive-present bits 5/6 only | 89h strap with the drive-present bits (measured) |
| PCI bus, onboard GD5430 | internal PCI bus with the GD5430 window accelerator | none (0CF8h-0CFFh float, measured) |
| 2nd CCU | none (setup hides it) | 16550 at 238h-23Fh on INT1 (IRQ 5), COM4 slot |
| ROM files | `roms/machines/pc9801bx4/PC98BANK0-7.BIN` | the same set |
| NVR files | `pc9801bx4.sdip`, `pc9801bx4_sram.nvr` | `pc9821xe10.sdip`, `pc9821xe10_sram.nvr` |

Everything else in this document applies to both.

## Hardware and implemented scope

[NEC's BX4/U2 specification](https://support.nec-lavie.jp/support/product/data/spec/cpu/95070039-1.html)
identifies the BX4's standard CPU as an Intel i486DX2 at 66 MHz, with a DX4
100 MHz OverDrive option; the BX4 machine offers those two. The Xe10 machine
offers the Am486DX4 at 100 MHz, the CPU the MiSTer core measured (reset
signature 0432h, no CPUID). Both expose 2 MiB to 64 MiB of RAM.

The boards reuse the legacy PC-98 dual-GDC graphics with the PEGC, keyboard,
floppy controller, C-BUS peripherals, printer and mouse. They add
model-specific firmware loading, a 32-bit reset ROM alias, logical flash-bank
selection at 043Fh, a native SDIP NVR backend and the later F6h A20 gate. F6h
is decoded only for these boards; 02h enables A20 and 03h masks it. F2h
retains the common PC-98 behavior.

SDIP is 24 bytes in two banks selected through 8F1Fh values 80h/C0h; its twelve
byte ports are 841Eh–8F1Eh at intervals of 100h. Guest writes are persisted to
the board's `.sdip` file through the normal per-VM NVR directory. Missing or
malformed NVR starts erased (FFh); firmware owns configuration initialization
and parity. Reset selects bank zero and retains saved bytes. The legacy DIP
inputs reflect the stored SDIP settings. These register and translation
semantics are supported by
[MAME's SDIP device](https://github.com/mamedev/mame/blob/master/src/mame/nec/pc98_sdip.h).

The 09A8h display-frequency selector stores bits 0–1, with bit 7 low, reset
zero. Bit 0 selects the 31 kHz raster (25.175 MHz dot clock, up to 480 lines)
for the PEGC's 640x480 mode; the ITF programs the board's clock generator
through bits 0-1 (F800:52C8-5326) and leaves the bit at the configured mode.
The MiSTer core measured the Xe10's 31 kHz oscillator at 25.168 MHz.

### PCI bus and onboard GD5430 (BX4 only)

The onboard Cirrus Logic GD5430 (1 MiB VRAM by default, 2 MiB optional) is
emulated as an internal PCI function (device 0Ah, 1013:00A0) and as NP2kai's
built-in window accelerator: CA0h-CAFh mirror 3C0h-3CFh, BA4h/BA5h, BAAh,
DA4h/DA5h and DAAh are decoded, FA2h/FA3h and FAAh/FABh are the control
registers (ID 5Bh) and FF82h is the display relay. It is enabled by the
"Onboard Cirrus Logic GD5430 window accelerator" option of the BX4 video
device, and is skipped when a C-bus window accelerator is configured. The BX4
has an internal PCI bus (configuration mechanism #1 at CF8h/CFCh) without
slots. A host bridge at device 00h reports 1033:0001; that ID is NP2kai's and
is not confirmed from hardware. The Xe10 has neither: the MiSTer core measured
0CF8h-0CFFh floating, and notes that answering as a host bridge diverts the
BIOS's IDE path.

### Flash window, PCI BIOS and ACFG (063Ch)

Port 063Ch selects what the 16 KiB flash window at D8000h shows: bit 0 picks
logical bank 0 (1) or the IDE BIOS in bank 3 (0), and with bank 0 bit 1 picks
its upper half. So 01h shows the PCI BIOS (lower half of bank 0), 03h NEC's
ACFG (C-bus plug and play) ROM in the upper half, and 00h/02h the IDE BIOS. On
this firmware INT 1Ah AH=B1h is not routed to the PCI BIOS; it is reached
through the system BIOS gates (F560:000Ch/000Fh) or the BIOS32 directory, and
INT 1Ah AH=B4h / INT 1Fh AH=CEh reach its ACFG functions. POST initializes the
ACFG ROM once through F560:0015h (FD80:2690h, before the option-ROM scan): it
selects 03h and calls D800:000Ch, which copies the ACFG ROM to 4000:0000h, runs
C-bus PnP isolation there (0259h/0A59h, read ports 0213h-022Fh), takes 3 KiB of
the PCI BIOS through 01h and restores the window. The IDE BIOS and both bank-0
halves call the ACFG runtime (D800:0018h) through a shared gate at offset 003Ah
that selects 03h.

### Onboard IDE

The onboard IDE reuses the Ap/Ap2 interface model (1E8Eh work-RAM gate,
DA000h work RAM, task file at 0640h, 074Ch), with the bank-3 IDE BIOS at D8000h,
and adds the second bank (`ide_pc9801bx4_device`). 0432h selects the bank the
task file addresses (the IDE BIOS writes unit / 2; a write with bit 7 set
changes nothing, and the BIOS writes 80h before reading it back); 0430h reads
the bank that raised IRQ 9, with bit 7 set until read; 0433h is accepted. Each
bank is one 86Box IDE channel (primary = bank 0, secondary = bank 1; the IDE
BIOS registers a bank's master only). F0h bits 5/6 are active-low drive
presence for banks 0/1 (ITF F800:19DF builds the IDE BIOS's drive bitmap from
them). A disk on bank 1 alone boots; with disks on both banks the BIOS numbers
them 80h and 81h. NP2kai's cbus/ideio.c decodes the same ports; the MiSTer core
runs the Xe10 with an ATAPI CD-ROM (the stock layout) or a second disk on
bank 1.

### Built-in PCM sound

The device is described in detail in
[`pc98-builtin-pcm.md`](pc98-builtin-pcm.md).

SETUP's "Sound" item is the board's built-in Windows Sound System codec
(`pc98_pcm_internal`, the machines' onboard sound), not an FM board. NEC's
port decoder sits at 0C24h (control) with 0C2Bh/0C2Dh: bits 3-0 of 0C24h pick
an address slot, with bits 6-5 set 0C2Bh/0C2Dh write the slot's address, and
bit 7 enables the decoder; 0C24h reads back with bits 4-2 set. Slot 0 is the
codec (0F40h): +0 configuration (bits 5-3 INT0/INT1/INT41/INT5 = IRQ
3/5/10/12, bits 2-0 DMA 0/1/3), +3 a register the ITF writes, +4..+7 a CS4231.
Slot 1 is the sound ID (A460h, 73h while the decoder is on), slot 2 (0F48h)
reads A2h. The ITF (F800:293B) sets the three slots with 0C24h = E2h/E1h/E0h,
probes the codec through its I25 register and leaves 0C24h at C2h/C1h/C0h with
the setting on, or 42h/41h/40h with it off.

After POST with the factory setting the emulated block reads
`20 FF FF 04 13 08 CC FF A2` at 0F40h-0F48h; the MiSTer core captured
`20 FF FF 04 13 08 CC 7F A2` on a real Xe10 (only the PIO capture register
differs), with 0C24h DCh and A460h 73h, as here. The codec's interrupt reaches
INT5. The semantics follow NP2kai's cbus/cs4231io.c ("Mate-X PCM"). On the
real Xe10 the built-in sound being on also takes A460h over from a fitted
PC-9801-86 board and makes the board's OPNA read FFh. The A460h part is
modelled (the -86 board leaves A460h reads to the built-in sound while it
claims the port, so A460h reads 73h); the OPNA part is not, and A460h writes
still reach the -86 board.

### CG backup RAM (18F0h/18F2h)

18F0h (index) / 18F2h (data) is a 16-bit register pair. Index 17h bit 0 maps
the battery-backed CG backup RAM over the 56xxh/57xxh character cells, as SDIP
8E1Eh bit 2 does on the Ap2: the ITF clears it at reset (F800:006D), sets it
once it starts (F800:0106, 40C8), keeps its settings, boot-key flags and memory
configuration in those cells, and clears it again before handing over to the
BIOS (F800:23AA, 2489), which then wipes the gaiji. The PCI BIOS sets it
around its ESCD accesses (bank 0 offsets 0517h/052Ah). The RAM is saved to the
board's `_sram.nvr` file whenever the firmware releases the select line (and at
close), and comes up erased (FFh), from which the firmware installs NEC's
factory settings (ROM BASIC off, so a machine without a disk stops at
`システムディスクをセットしてください`). Index 16h is kept as written; index 15h,
whose results the ITF saves in CG 562Ah/562Bh (F800:546F-551A), reads FFFFh.

### Board registers

* **0439h** (DMA access control) powers on as 00h, not 04h: the ITF reads it
  at every reset (F800:40D6) and treats 00h as a cold start, which it marks by
  writing B4h. On any other value it takes the warm-start path, which trusts
  the CG backup RAM for the display-mode flag; before this it took the machine
  for a hi-res one, stored the power-on key flags at E4000h and read the
  memory switches from the hi-res text RAM. The MiSTer core names 0439h the
  ITF's cold-start write too.
* **0534h** is a latch that powers on as zero and survives a CPU reset; a
  write that changes bit 0 resets the CPU as F0h does. The ITF
  (F800:430E-433E) writes bit 0 from the CPU-mode setting, and the setup
  program's exit path (F800:255C-257E, the MiSTer core's `BANK4@0x2574`)
  writes its inverse and halts with interrupts off, waiting for the reset.
* **063Dh** is a read-only strap. Bit 1 places the IDE BIOS's work at
  E600h/E800h and is read only in hi-res mode (0 here). Bit 6 marks the Xe10:
  with it set the ITF records a CPU with reset signature 043xh as 0480h (a DX4)
  (patch at F800:6A20), sets up the controller at 0411h/0413h and the 16550 at
  238h (F800:6A40, 42BB, 6A80), and setup offers the 2nd CCU (bank 3 7BF1h
  picks menu table 0370h over 4B52h). The Xe10's Am486DX4 resets with 0432h,
  which is why the strap exists; on the BX4 (a DX2 board) it is clear, so a
  DX2 shows as `486DX2`, `66MHz` in the diagnostic banner (CTRL+GRPH+CAPS+KANA
  at power-on), and a DX4 is still found through its own signature.
* **063Eh** reads FEh and **063Fh** is a latch from 6Ch (measured on the
  Xe10; SETUP's CPU mode Low clears 063Fh bit 7).
* **9892h/9894h** are latches that power on as zero: the ITF (F800:4AED)
  resets the CPU while 9894h bit 3 is set. They appear to be CPU clock control
  (ITF F800:1C88 programs them before a reset); the clock change is not
  emulated.
* **The extended printer interface** at 0140h-014Eh shares the printer
  connector (LPT1) with the 8255 port at 40h-46h. 149h is a mode latch
  (00h at power-on, measured on the Xe10); with bit 4 set, 140h/141h/142h are
  IEEE 1284 data, status and control and 14Bh/14Dh/14Eh ECP-style registers
  (14Eh bits 1-0 read 01b); with it clear the other registers float, as the
  MiSTer core read them on the Xe10. The ITF announces the interface with
  0:0458h bit 1 (F800:1AF8); the BIOS switches to it (149h <- 10h,
  14Eh <- 00h, 142h <- 04h, bank 6 offsets 5D07h-5D19h, then 0:0458h bit 2)
  and prints through 140h with STROBE on 142h and BUSY from 141h. NP2kai's
  io/printif.c models the same registers. The ECP FIFO is not modelled.
* **The keyboard** answers host commands `95h` (extended mode byte, `FAh`),
  `96h` (`FAh A0h 85h`), `9Ch` (typematic delay and rate applied), `9Dh`
  (LEDs, `FAh`), `9Fh` (`FAh A0h 80h`), and NAKs unknown commands; the ITF
  sets the LEDs with `9Dh` at `F800:4F06`. Mode byte `03h` turns on the
  PC-9801-119 keys: right Shift as `7Dh` and left Windows, right Windows and
  Application as `77h`, `78h` and `79h` (host Windows and Menu keys). In any
  other mode, and after a keyboard reset, right Shift is `70h` and the others
  are not sent, as in NP2kai's keystat.c. Host F13 is VF5 (`56h`).
* **The C-BUS I/O wait**: about 1.2 us per transfer to ports below 0100h and
  3FD9h-3FDFh (src/cpu/pc98_wait.c), as on the Ap2. The ITF's 8253 tests
  depend on it: with the accurate PIT it latched counter 0 two OUTs after
  loading FFh before it had moved (`TIMER ERROR`, F800:0383-03C9), and with the
  recompiler IRQ0 had not followed a count of 1Ah within ten `out 5Fh` waits
  (`TIMER INTERRUPT ERROR`, F800:04A2-04C9). POST now passes with either PIT
  and either CPU core.

## ROM input

Both profiles load one set: `pc98BANK0.BIN` through `pc98BANK7.BIN` (the dump
author's getitf98 names) in `roms/machines/pc9801bx4/`. It is the same
firmware on both boards, so an Xe10 dump (the MiSTer core's `BANK0.BIN` to
`BANK7.BIN`) goes there under these names. Each file is exactly 32,768 bytes;
missing, truncated or oversized banks are rejected, which makes both machines
unavailable. VX firmware is never used as a fallback. The common
character ROMs remain under `roms/machines/pc9801/`; the bank archives contain
no character ROMs.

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
later PC-98 A20 port behavior. It is not evidence of complete emulation of
either machine. No firmware bytes are committed to this repository.

## Verification

The standalone machine tests use the production machine registrations, CPU
catalogue and ROM loader. They verify the allowed CPUs of both machines (BX4:
DX2-66 and DX4-100; Xe10: Am486DX4-100), the Xe10's registration (no internal
PCI, its video and IDE devices), the one ROM set both boards load, all exact
bank lengths, ITF/BIOS normalization, the 32-bit reset alias and preservation
of VX's 16-bit alias. The video harness exercises actual memory handlers for
reset/normal bank selection and every logical flash bank at low, 16-bit and
32-bit aliases. The shared motherboard harness verifies that F6h affects these
boards only, ignores unsupported writes and reports active-low A20/NMI status
correctly. SDIP tests cover both banks, persistence across reset/reload, erased
defaults, invalid NVR lengths, selector writes and legacy DIP translation. It
also checks 0439h's power-on value and its survival of a CPU reset, the 0534h
latch and its reset on a bit-0 change, the 18F0h/18F2h registers and the backup
RAM select line, the keyboard's command replies, F0h and 063Dh for each board,
the 063Eh/063Fh latches and the extended printer interface's mode gate.

Runtime checks with the supplied banks under both profiles (headless 86Box with
the automation socket):

* POST completes without error messages at 4, 8, 16, 24, 32, 48 and 64 MiB
  on the BX4 and at 16 and 64 MiB on the Xe10, with the fast or the accurate
  PIT, under the interpreter or the recompiler.
* HELP at power-on opens the System Setup Menu; changed settings survive a
  power cycle; leaving it resets the machine into POST.
* Boot sectors boot from an IDE disk on bank 0, from bank 1 alone, and from a
  PC-9801-27 SASI disk (the SASI ROM at D7000h owns 80h; with an IDE disk too
  the SASI disk boots and the IDE BIOS installs no unit, as it claims 80h only
  while BDA 04B0h is free, bank 3 offset 071Eh).
* The Xe10 reads 063Dh ECh, F0h E9h/C9h/89h (no drive, disk on bank 0, disks
  or disk and ATAPI CD-ROM on both banks; the MiSTer core's measured values),
  floats 0CF8h-0CFFh, shows `DX4`, `100MHz`, offers the 2nd CCU in setup, and
  its 16550 at 238h answers with COM4 enabled.
* With LPT1 on the text printer, bytes written to 140h with STROBE pulses on
  142h after 149h <- 10h reach the printer output; before it, 140h-142h read
  FFh.
* CPU mode Low reaches the 9892h/9894h programming (9892h <- 02h,
  9894h <- 0Bh on a DX2) and the reset that follows, and POST completes.

An earlier 2026-12-10 run booted a Windows NT 3.1 IDE disk laid out in the IDE
BIOS's logical geometry (8 heads, 17 sectors) through the IPL and NTLDR into
the NT kernel on the BX4.

```powershell
cmake -S tests/machine/pc98 -B build/tests-pc98-machine -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/tests-pc98-machine
ctest --test-dir build/tests-pc98-machine --output-on-failure

cmake -S tests/floppy/pc98 -B build/pc98-floppy-tests -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/pc98-floppy-tests
ctest --test-dir build/pc98-floppy-tests --output-on-failure
```

## Memory

The ITF's BIOS shadow, cache test and DRAM sizing as modelled:

* The BIOS shadow RAM. The ITF copies the BIOS into the RAM under
  E0000h-FFFFFh through the 80000h-9FFFFh window (0461h, bank =
  (value & FEh) << 16, 08h = identity), switches E8000h-FFFFFh to the copy
  with 053Dh bit 1, and then patches it. Only bit 1 of 053Dh is modelled.
* The ITF L1 cache test, which runs on 5800:0000 (F800:16CB) rather than the
  Ap2's 8000h.
* The DRAM row controller at 0530h (index) / 0531h (data). Index n (0-9) is
  the first MiB that row n decodes, and 80h|n the last. The ITF sizes the
  fixed DRAM at the bottom by address wrap-around (F800:0B1B), then empties
  the rows (F800:1211) and sizes each row above it the same way (F800:0C12,
  0D60). Rows wrap inside their bank. After sizing, the ITF increments
  `end[n]` by 1 (`last_mib + 1`) and stores `(start, end + 1)` in CG backup
  RAM (`F800:0DBA`), restoring those exact bytes back into `0530h`/`0531h` on
  subsequent warm/cold boots (`F800:0A69`). `pc98_simm_is_flat()` therefore
  accepts both inclusive `last_mib` (cold sizing) and `last_mib + 1` (CG
  backup RAM restore) for populated banks so the flat `ram_high_mapping`
  (with direct `exec` backing required for 386/486 paging such as `EMM386`)
  stays active across reboots. Even when SRAM/row registers mismatch the
  configured RAM size, `ram_high_mapping` remains enabled over the fixed
  bottom DRAM (`0x00100000` to `simm_fixed`), while `simm_map` covers only
  `simm_fixed` to 256 MiB. The installed RAM is laid out as power-of-two banks
  of up to 16 MiB, because the configuration does not describe the SIMMs. The
  A0000h-FFFFFh RAM is not remapped to the top, so POST reports installed
  memory less 1 MiB (`640KB + 7168KB` with 8 MiB), and from 16 MiB up less a
  further 1 MiB for the 15-16 MiB system space (`640KB +14336KB` with 16 MiB,
  `640KB + 63488KB` with 64 MiB). The ITF's alias test writes at a row's start
  + 2, 4, 8 and 16 MiB while the row ends at FEh, so the decoding mapping
  covers `simm_fixed` to 256 MiB; with 64 MiB the top row starts at 48 MiB
  and its 16 MiB probe lands at 64 MiB.
* Newly wired BX4/Xe10 and shared 486 ports:
  * **0411h/0413h** (motherboard configurator): index `00h` emits the 4-step
    ID probe (`10h`, `50h`, `90h`, `D0h`), initialized defaults for FDD/IDE/RS-232C/calendar
    registers, and active gating for FDD (`21h`), primary RS-232C (`81h`), and
    calendar IRQ (`b1h`).
  * **0B00h/0B02h** (board configuration): index/data pair; register `69h`
    reports active-low built-in PCM sound presence in bit 3 (`30h` with
    `SOUND_INTERNAL`, `38h` otherwise).
  * **0434h / 0130h–013Ah / 0034h**: extended RS-232C control (clock scaling
    and port detach), FIFO / LSR / MSR / IIR (bit-6 FIFO-ID toggle) / FCR /
    V-FAST divider, and signal-change IRQ4 control.
  * **0435h / 00F1h / 074Eh**: IDE HDD presence bit 1, two-read `00F1h`/`00F0h`
    presence sequence (alongside direct `00F0h` reads), and IDE Digital Input
    Register.
  * **0463h / 0FACh / 0EAAh / 09A2h / 0068h–006Eh / 00A7h**: A0000h–BFFFFh
    RAM window bank (R/W on BX4/Xe10), display output relay, VRAM CPU-bus
    detach, DPMS blanking, display mode F/F read-back, GDC CLOCK-1/CLOCK-2
    AND-logic, border/ruled-line color, and extended attribute F/Fs.
  * **98D7h / 045Fh / 0567h / 00F4h / 0022h / 0128h**: mouse IRQ vector &
    enable, programmable `OUT 5Fh` extra stalls, protect-memory registration,
    DMA speed latch, μPD4993 extended-mode gate on `0020h`, and calendar
    timer IRQ clear.
* The PEGC 256-colour graphics, shared with the Ap2 model. The ITF tests its
  linear VRAM at F00000h (F800:1416, `EXTENDED GVRAM ERROR` without it), and
  the BIOS switches to 256 colours itself (bank 6 offsets 6231h and 7D4Fh).

## Remaining limits

None of these stops POST or booting.

* 18F2h index 15h reads FFFFh: what it computes is not known.
* The CPU mode Low setting does not slow the CPU. Low (SDIP 8F1Eh bit 2)
  makes the ITF set 0534h bit 0 (F800:430E-433E), clear 063Fh bit 7
  (F800:1610) and store 04h in 0:045Ah instead of the CPU's code (F800:1A7C;
  High stores 57h for a DX2, 27h for a DX4, 93h for a Pentium). With 0534h
  bit 0 set it looks the CPU up in the table at F800:1CB2 (486SX 35h, DX2
  32h, DX4 25h, Pentium 00h), writes the low nibble to 9892h and 08h | the
  high nibble to 9894h (a DX2: 02h, 0Bh), resets, and on the next pass
  clears both and writes 98E0h <- 05h (F800:4AED). These are codes for an
  undocumented clock generator: nothing in the firmware gives the frequency
  they select, and the MiSTer core (built from a real Xe10) does not slow its
  CPU for the setting either. 86Box keeps the configured speed; the latches,
  the 0534h reset and the BIOS data area behave as on the machine.
* A fitted PC-9801-86 board's OPNA keeps answering while the built-in PCM is
  on (see above); only its A460h reads give way.
* The IDE BIOS uses a fixed 8-head, 17-sector logical geometry; an image laid
  out with another geometry, such as a 4-head SASI-style HDI, loads the wrong
  sectors after the IPL. This is the firmware's own limit.
* Undecoded ports the ITF writes or reads during POST with no visible effect:
  002Bh/002Dh, 0436h, 0467h (read into CG backup RAM), 0610h (POST progress
  codes), 09AEh, and 98E0h.
