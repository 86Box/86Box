# PC-9821An firmware and hardware

The `pc9821an` profile uses its own eight ROM banks. It shares the Ap2's
display and sound hardware model, the BX4/Xe10 SIMM decoder and a
two-bank IDE interface. The An also has an ECP printer port and the
serial FIFOs found on early boards.

## The machine

The PC-9821An (98MATE A, May 1994) is the Pentium member of the A-Mate line:
the Ap2's board design in the Ap2's case size, with a Pentium 90 instead of a
486. The An/C9T listed at 900,000 yen at launch (one owner page; pc-9800.net
lists 700,000 yen, possibly after the December 1994 price revision), and the
An sold mostly to companies, including as the AMADA "AMACOM AP40" OEM machine,
which kept it in production until about 1997.

| Model | Standard memory | Drives | Window accelerator |
|---|---|---|---|
| An/U2 | 3.6 MB | 3.5" FDD x2 | none |
| An/M2 | 3.6 MB | 5" FDD x2 | none |
| An/U8W | 7.6 MB | 3.5" FDD, 340 MB IDE HDD | onboard S3 86C928 on the local bus |
| An/C9T | 7.6 MB | 3.5" FDD, 510 MB IDE HDD, SCSI 2x CD-ROM | Matrox MGA-II (PC-9821A-E11) in slot 4 |
| An/U8P | | | PTOS model, successor to the N5200 office computers |

There is no An/C9W: machines sold as one are a C9T with its A-E11 removed,
which leaves only the A-Mate 640x480 256-colour (PEGC) graphics.

### Hardware, as described by owners

From the sources at the end of this document. One of them is a teardown of
a real An board; chip functions there are the author's guesses from markings
and traces, and are marked as such.

* **CPU**: Pentium 90 (P54C), 60 MHz system clock x 1.5. The socket is "Socket
  5 equivalent" but has only the 296 holes of a P54C, not the 320 of a full
  Socket 5, so no Pentium OverDrive fits. The socket gets a single 3.3 V rail
  from the power supply. Early units shipped with the FDIV-bug Pentium.
* **Clock**: a 60.000 MHz crystal is the system clock, separate from the
  keyboard, calendar and serial timing. There is no board setting for the
  system clock or the multiplier (see CPU upgrades below).
* **Cache**: Intel i82497-60 cache controller and ten KU82492-60 burst SRAMs:
  256 KB write-back L2, not expandable.
* **Memory**: four 72-pin parity fast-page SIMM sockets, used in pairs for
  the 64-bit bus, up to 32 MB per socket, 128 MB in all. No memory is
  soldered to the board, unlike earlier A-Mates: with no SIMMs it stops with
  `MEMORY ERROR`. A mismatched pair gives `SIMM SETTING ERROR`.
* **Expansion**: four C-Bus slots, the lower two also 32-bit A-Mate local bus
  (not NESA), on the G8MVY riser; a dedicated SCSI board slot (PC-9821A-E10,
  a PC-9801-92 equivalent); a file slot for cartridge drives (G8MVW riser for
  the 3.5" models, G8MYK for the 5"). No PCI.
* **IDE**: the "dedicated fixed-disk interface" of the A-Mate line, with
  cartridge drives (WD Caviar 2340/2540, Conner CFA340/CFA540). Owners note
  it is not strictly IDE-compliant, so not every IDE device works. A chip
  marked "AIRBUS" is thought to be the IDE controller (guess).
* **Other chips** (functions guessed by the teardown author): "BIG-BIRD"
  (main system control), "GRANDPAPA2" and "CDGAG" (C-Bus and local bus),
  "W-HIKARI" (printer, keyboard, bus mouse), "VL-PALETTE/E" (PEGC), "FDC3LD"
  (floppy controller), uPD72020GC-8 GDC, Bt121 DAC, uPD4993A calendar, 512 KB
  graphics memory, 23C4000 kanji ROM.
* **Sound**: YM2608B (PC-9801-86 equivalent) on a small subboard under the
  power supply, YM3016 DAC; the ADPCM RAM is not fitted.
* **Graphics**: the A-Mate EGC plus PEGC 640x480 in 256 of 16.7M colours. The
  U8W's onboard S3 86C928 is a PC-9821A-E01/A-E09 equivalent on board
  G8PHM. Sources disagree on its VRAM: 1 MB (pc-9800.net, the An owner page)
  or 2 MB (the board teardown).
* **Boards**: G8RGJ (U8W) and G8RGJA (the others, without the accelerator).
  An early revision (1994/6) carries a GAL subboard (13 GAL16V8 and an
  MC88915 PLL); without it the machine stops with `TIMER ERROR`. A late
  revision (1996/10) drops it.
* **Power supply**: Tamura PU732, which adds a 3.3 V output, so its connector
  differs from the Ap2's.
* **Firmware**: Intel flash, PA28F2008X (sticker RGJ0100); if that is a
  28F200-class part it is 2 Mbit (256 KiB), the size of the eight logical
  banks below. ITF revision 0.21 or 0.22 as shipped; NEC's paid PnP update
  (PS98-1222-31/51) reflashes it to 0.51, irreversibly.

## Firmware

The character generator requires `machines/pc9821/font.rom` (46800h
bytes) in the ROM root.

The firmware dump was read with getitf98 V3.26 by まりも on a real An and
reports the CPU as "Pentium またはその上位互換品". It is eight 32 KiB logical
banks. getitf98 reported every bank by its own number, banks 3-7 summing to
00h on both the even and odd byte lanes, and banks 0-3 together summing to
00h.

| Bank | Content | Against the Ap2's `phd0104.rom` | MD5 |
|---|---|---|---|
| 0 | | identical | `0ab2da5b231754f940659738a40542fa` |
| 1 | | identical | `815c2daa758b6c8da15e315f458d91a4` |
| 2 | | identical | `cad2b181b7683860684bb92f80e97bb1` |
| 3 | IDE BIOS (0000h-1FFFh), setup program (2000h-7FFFh) | new, "Copyright (C) NEC Corporation 1994" | `480a48c2f75a4e5d903f49dbf793cc0c` |
| 4 | ITF, reset vector JMP F800:0000 | new, "ROM BIOS Revision 0.22" at 7FE0h | `e551d28b32f6c140c7bc7925a662ef43` |
| 5 | BASIC | identical | `7e260811f10e2cd2df6d3251482c4152` |
| 6 | system BIOS | 99.9% the same | `727cef4dfda3f71f60efeaf64f714bfb` |
| 7 | system BIOS, reset vector JMP FD80:0000 | 97% the same | `d99a22ed25b550e7f92c665cd2edc609` |

So the logical layout is the Ap2's, and the loader treats the set as it
treats the first eight banks of the Ap2's flash image. Offsets below are
`bank:offset` within these files.

### IDE BIOS (bank 3)

The ITF checks 00F0h bit 5 before copying and enabling the IDE BIOS
(F800:1D6Bh and F800:332Ah). Only bank 0 contributes to this check.
An empty primary bank reads 60h at 00F0h, a populated one 40h.
Port 0435h bit 1 is a separate writable latch initialised from the
presence of drives on either bank.

The An's IDE BIOS is the Ap2's with three bug fixes. It uses the same ports
(task file 0640h-064Eh, 074Ch, 1E8Eh, IRQ 9 through the slave 8259), the same
17-entry ATA command table (10h, 20h, 30h, 40h, 50h, 70h, 90h, 91h, E4h, E8h,
ECh, C6h, C4h, C5h, 9Ah, EFh and an unused slot) and the same work RAM
layout. Code from 3:0856 on is the Ap2's shifted by 6 bytes.

* **The 4.56 GB support is an arithmetic fix.** The Ap2 truncates
  cylinders x heads to 16 bits and divides the sector number by 17 first
  (Ap2 3:07F4-0855), so any sector past 17 x 65536 (about 544 MiB) faults
  with a divide overflow. The An computes the full 32-bit sector number and
  divides by 17 x heads first (3:07F4-085B), which reaches 65535 cylinders x
  8 heads x 17 sectors x 512 bytes, the "4.56 GB" of NEC's literature. It is
  the same 544 MB and 4.56 GB limits that PC-98 owners attribute to HDD BIOSes
  before and after June 1994.
* Its sector cache tag is invalidated through the high word (3:049C, 0628,
  0A46) instead of the low word, which a real sector number could match.
* A 256-sector request (count 00h) now wraps to 255 (`dec byte`, 3:0484)
  instead of 65535.
* Its drive-name table gained "Conner Peripherals 340MB - CFA340A" (3:1919),
  but the table count at 3:17B5 is still 9, so the entry is never searched.
* The only use of 0432h (with 043Dh) is a routine with no callers, in both
  firmwares (An 3:0DC3, Ap2 3:0DBD): for a Conner CP30544 in PIO mode 2 it
  writes 0432h <- 11h or 21h (PIO timing) and ORs 10h into 043Dh. 0430h,
  0433h, 0435h and 074Eh are never touched, so the IDE BIOS drives only
  bank 0. The board still has the two-bank interface of the BX4 and Xe10:
  on a real An (the AM432 probe, a WDC AC14300R on bank 0), 0432h reads back
  00h/01h as written and 07h as 01h, 11h and 21h read back as written with
  bank 0 still addressed, a write with bit 7 set changes nothing, 0430h
  reads 40h, and with bank 1 selected (nothing on it) 0644h-064Eh, 074Ch and
  074Eh read FFh; 0640h and 0642h were not read. Windows 2000's atapi.sys addresses four targets
  at 0640h through 0432h, so a single-bank model showed each drive twice.

### ITF (bank 4)

The ITF is the Ap2's reworked for the Pentium, the L2 and SIMM-only memory.
Error messages and where they are raised:

| Message | An | Ap2 | Condition |
|---|---|---|---|
| `CACHE RAM ERROR` | 4:30BF | 4:30A6 | L1 test data mismatch |
| `CACHE ERROR` | 4:30C5 | 4:30B5 | L1 test 043Dh bit 2 mismatch |
| `2ND CACHE RAM ERROR` | 4:317E | 4:31BA | L2 test data mismatch |
| `2ND CACHE ERROR` | 4:3184 | 4:31C0 | L2 test 043Dh bit 2 mismatch |
| `2ND CACHE BOARD SETTING ERROR` | unreferenced | 4:30EC | Ap2 only: 063Dh bits 7:6 = 01b |
| `SIMM SETTING ERROR` | 4:2C48 | unreferenced | one SIMM of a pair failing |
| `TIMER ERROR`, `DMA ERROR`, `TIMER INTERRUPT ERROR`, A20, protected mode, parity, VRAM, ROM sum | shifted | | same tests as the Ap2 |

* **Cache tests.** Both test the L1 by reading memory after a 043Fh <- A0h
  flush and checking 043Dh bit 2 (latched on a DRAM read, cleared on read)
  before and after each dword. The An checks `SI & 1Ch` (Pentium 32-byte
  lines) where the Ap2 checks `SI & 0Ch` (486 16-byte lines). The An fills
  8000h-49FFFh with a pattern (4:3022-306D) and reads back the last 8 KiB,
  48000h-49FFFh (4:3070-30C8), for the L1; then reads 8000h-47FFFh twice for
  its 256 KiB L2, expecting a miss on every line the first time and none the
  second (4:30CB-3187). The tests run only when bit 0 of the setup byte read
  through ports A1h-A9h from 5612h:28h is set (4:2FF8-301F).
* **063Fh and the L2.** The An copies bit 7 of setup byte 5621h:04h into
  063Fh bit 7 (read-modify-write, 4:2FCE-2FDB) and, after the L2 test, reads
  063Fh back: with bit 7 set it checks 043Dh bit 2 once more (4:318A-3198).
  The Ap2 instead senses an optional 2nd cache board through 063Dh bits 7:6
  (0, 128 or 256 KB) and never writes 063Fh; the An never reads 063Dh and
  always records 256 KB (4:31F2-321B). Bit 7 is probably the L2 write-back
  enable (inference); on the BX4, SETUP's CPU mode Low also clears 063Fh
  bit 7.
* **CPU identification.** Neither ITF executes CPUID. Both keep the reset
  value of DX (saved in FS at 4:0001) in setup bytes 5610h:0Dh-0Eh and mask
  it with FFF0h: 0400h/0410h 486DX, 0420h 486SX, 0430h 486DX2, 1530h Pentium
  OverDrive, and on the An 0520h "Processor  is  PENTIUM" (4:1957). The
  Ap2's RDMSR/WRMSR tweak for the Pentium OverDrive (Ap2 4:0001-0016) is
  gone from the An.
* **"CPU Clock is ..." is the 5Fh wait setting, not a measurement.** 045Fh is
  the length of the wait an `OUT 5Fh` inserts: bit 0 enables it and bits 7:1
  count extra CPU clocks (as on the Ap2 and BX4). On a cold boot, when 0439h
  reads 0 and 0534h bit 0 is clear, the An writes 63h to 045Fh (4:00BF-00CE),
  copies 045Fh into setup byte 5610h:0Bh (4:0331) and later prints
  53h -> "75MHz", 63h -> "90MHz", 6Fh -> "100MHz" (4:19B1-19D5). Those are 41,
  49 and 55 extra clocks, about 0.55 us at 75, 90 and 100 MHz (the reading of
  the table as a constant delay is an inference). So the An always reports
  90 MHz after a cold boot, whatever CPU is fitted.
* **Memory sizing** uses the DRAM row controller at 0530h/0531h; see Memory.
* **Ports the An adds** (all written, none checked; see Not modelled): 0138h
  (00h, then 06h, 4:0687), 0434h (40h, 4:0698), 0435h (bit 1 set when F0h
  bit 5 is set, in a late patch at 4:5D31), 0436h (bits 1:0 from a setup
  bit, 4:05A6, where the Ap2 wrote SDIP 8E1Eh bit 1 at Ap2 4:0591), 063Fh
  (above). 0535h is written 00h (4:0681) where the Ap2 writes 05h.
* **Ports the An drops**: 063Dh (2nd cache board sense), 0467h and 0567h
  (the Ap2's memory configuration), 005Eh (a cold-boot ARTIC delay), and the
  0534h bit 1 the Ap2 sets on a cold boot.
* The local-bus video initialisation through AC6Ch/AC6Eh changed (the An
  drops the Ap2's 5421h/5430h/5440h setup and adds 5433h/5432h with a table
  at 4:08BD).

## Machine configuration

| Component | Emulation |
|---|---|
| Machine | `pc9821an`, "[C-BUS] NEC PC-9821An", `MACHINE_TYPE_SOCKET5`, 4-128 MiB in 4 MiB steps |
| Board | `PC98_MODEL_AN` with dedicated motherboard, video and cache devices |
| ROM files | Eight 32,768-byte banks under `machines/pc9821an/`, named `PC98BANK0.BIN` through `PC98BANK7.BIN`. The getitf98 V3.26 names omit the `PC98` prefix. |
| NVR files | `pc9821an.sdip`, `pc9821an_sram.nvr`, `pc9821an_memsw.nvr` |
| CPUs | Pentium (P54C) 90, 120 and 150, IDT WinChip C6 240, IDT WinChip 2 240, AMD K5 PR90, PR120 and PR150, Cyrix 6x86 PR150+, and those under Re-clocked CPUs (`cpu_is_eligible()`, `machine_pc98_cpu_board_speed()`) |
| IDE | `ide_pc9821an_device` with two banks, 256-byte sector support and FFh reads on an empty bank |
| Video | [Dual µPD72020, GRCG, EGC and PEGC](pc98-video.md), optional [S3 86C928 or window accelerator board](pc98-window-accelerators.md) |
| Sound | built-in 86 (YM2608), as the Ap2 |

* **CPU list.** The board has no multiplier or bus setting. These drop into
  the stock socket: the P90; the WinChip C6 and WinChip 2, which read the
  1.5x strap as 4x and run at 240 MHz (IDT's pin table; the C6-240 and
  WinChip 2-240 were sold as 60 MHz x 4 parts); and the AMD K5 PR90 (SSA/5)
  and PR120 (5k86), which run at 90 MHz on it. Faster P54Cs and the other K5
  grades also drop in but run at 90 MHz, so the P90 and K5 entries cover
  them. Owners report Windows 95 hanging on the C6, which they put down to
  power delivery; 86Box does not model that. Offered as 86Box offers
  slotkets, the interposer upgrades 86Box has 60 MHz entries for: the P54C
  120 (2x) and 150 (2.5x) and the K5 PR150 (105 MHz, 1.75x) on a multiplier
  interposer (MTC-40001), and the Cyrix 6x86 PR150+ (120 MHz, 2x) on an A20
  interposer (MTSA-M1T or PK-686P125). 86Box's A20 gate is on the board, so
  the CPUs need no interposer model.
* **Re-clocked CPUs.** Owners also ran other parts in the An, at multiples of
  its 60 MHz bus that 86Box has no CPU table entries for. The An offers the
  entries below and runs each at the board's clock:
  `machine_pc98_cpu_board_speed()` (`m_pc9821.c`) returns 60 MHz times the
  multiple the CPU gets, and `cpu_select_clock()` runs a copy of the entry at
  that clock, as it does for a slowed-down CPU. Memory and the external cache
  keep the 60 MHz bus's timing. The entries skip the bus and voltage checks,
  as the interposers supply the voltage. The CPU list shows the rated name and
  the clock on the An.

  | Entry | Runs at | Real An |
  |---|---|---|
  | Pentium (P54C) 200 | 180 MHz (3x) | MTC-40001; one owner's everyday setup |
  | Pentium MMX 200, 233 | 180 MHz (3x), 210 MHz (3.5x) | drops in, usually after lowering the CPU voltage; works in some Ans only |
  | WinChip 2A 233 | 210 MHz (reads 1.5x as 3.5x) | drops in; owners ran Windows 95, 98 and NT 4.0 |
  | Cyrix MII 233 (PR300) | 210 MHz (3.5x) | A20 and voltage interposers; success high |
  | AMD K6 233 | 210 MHz (3.5x) | on a PK-686P125 in one An/U8W; the report gives neither the model (6 or 7) nor the clock |
  | AMD K6-2 300, 333/66 (old core) | 300 MHz (5x), 330 MHz (5.5x) | PK-686P125 and a voltage interposer (PL-Pro MMX), frame cutting, PSU load resistor; 330 MHz is where most owners stopped |
  | AMD K6-2 366, 400/66 (new core), K6-2+ 366, 400/66, K6-III 300, 366, K6-III+ 300, 366 | 330 MHz (5.5x), 360 MHz (6x) | as above; `CACHE ERROR`, L1 off until a cache utility re-enables it (or turn off the machine setting below) |
  | AMD K6-III 350, 400, 450 | 420, 480, 540 MHz | Melco N4 card, which feeds the CPU 120 MHz; `CACHE ERROR` as above. One owner ran 480 MHz for a month; 540 MHz ran for one and only reached DOS for another |
  | AMD K6-2+ 450, K6-III+ 450 | 540 MHz | Melco NV4 card at 2x (120 MHz x 4.5). A K6-2+ (05D4h) ran a benchmark but reset within two minutes; the K6-III+ card has only an untraced report |

  Not modelled: the N4 and NV4's clock phase setting, and the instability
  owners report.
* **CPU fallback.** The machine's CPU
  window (60 MHz bus, 3.52 V, 1.5x-4x) admits other CPUs too, so
  `cpu_is_eligible()` names these explicitly; the OverDrive families share
  the P54C's package and CPU type, so the window alone cannot exclude them.
  A configuration naming any other CPU falls back to one of them.
* **Cache test** (`pc9821an_cache_device`, `pc9821_cache.c`). 043Dh bit 2
  latches the first read of each 32-byte line in 8000h-49FFFh since the last
  043Fh <- A0h flush, so the ITF's L1 and L2 tests pass. With 16-byte lines
  or the Ap2's 8 KiB window the ITF printed `CACHE ERROR` and left the CPU
  cache disabled (CR0 60000032h); now CR0 reads 00000032h at the boot prompt.
* **K6 data prefetch.** The new-core K6-2, K6-III and their "+" versions fail
  the L1 test on a real An, and the old-core K6-2 passes. AMD gives only the
  failing ones a Data Prefetch Enable bit (EFER bit 1, set after reset; 21850J
  Table 13, 21329L MSR summary): a read miss is "conditionally followed" by a
  fetch of the other line of the 64-byte sector. The ITF never writes EFER.
  `pc9821_cache.c` therefore fills both lines of a sector on a miss while
  EFER.DPE is set and CR0.CD is clear, and the ITF finds no miss at offset 20h
  (4:3087), prints `CACHE ERROR` and sets CR0.CD itself. The CPU's signature is
  not looked at.
  * Measured: on a K6-2+ (05D4h) in a PC-9821V200, in three runs, the other line
    was cached after 120 of 120 misses with DPE set and after none with it
    clear, whichever line was read first.
  * Inferred: that this is what fails the An's test. The V200 has no 043Dh miss
    latch, and no real An has been tested with DPE on and off.
  * The PC-9821Xn also gives `CACHE ERROR` with CPUs that have no such bit
    (Pentium MMX, WinChip, 6x86MX, an old K6-233). Its BIOS update cures only the
    MMX OverDrive, so it probably checks the CPU's signature; the An's ITF does
    not.
  * **Cache error with newer AMD K6 CPUs** (`k6_cache_error`, on by default) in
    the machine's settings turns this off: those CPUs then pass the test and
    keep the L1.
* **DRAM row controller.** See Memory.
* **No 384 KiB top remap.** As on the BX4, the RAM under A0000h-FFFFFh is
  not remapped above the top of RAM, because the ITF sizes by address
  wrap-around and would find the remapped block where it expects a wrap.

## Memory

The An sizes its SIMMs with the BX4's DRAM row controller registers: 0530h
index, 0531h data; index n is the first MiB row n decodes and 80h|n the last.
The [BX4 memory model](pc98-bx4-experimental.md#memory) (`pc98_simm_*`) runs the An
with four rows, banks of up to 32 MiB and no fixed DRAM below the rows.

* The ITF (4:2B68-2C3C) sets row n's start just above the DRAM found so far
  and its end to FFh with one 16-bit `OUT 0530h`, writes zeros at start + 0,
  4, 8 and 16 MiB and a 16-byte signature at the start, and takes the bank
  size from the first of those where the signature reappears, or 32 MiB if it
  does not. A row whose start does not read the signature back is left
  empty, with its end just below its start. If exactly dwords 0 and 2, or 1
  and 3, fail (one SIMM of a pair) it prints `SIMM SETTING ERROR`.
* It saves each row's start and end (end ORed with 03h) in CG backup RAM,
  rows 0-1 in 5772h lines 28h-2Eh and rows 2-3 in 5773h lines 20h-26h
  (4:2C73), and restores them on later boots (4:2AC8) unless setup byte
  5612h:07h bit 2 is set or CG 5771h line 2Dh reads 0, in which case it sizes
  again (4:2A9F-2AC5).
* The installed RAM is laid out as power-of-two banks of 4 to 32 MiB from
  address 0, largest first; what four banks cannot hold is left out. Below
  1 MiB row 0 is the RAM itself, so the decoding mapping starts at 1 MiB.
* When the saved rows do not match the configured RAM, 86Box clears CG 5771h
  line 2Dh so the ITF sizes again; otherwise a layout saved at one RAM size
  was restored at another.

POST reports installed memory less 1 MiB, and from 16 MiB less a further
1 MiB for the 15-16 MiB hole the ITF opens through 043Bh:

| RAM | POST | BIOS data area 0401h / 0594h |
|---|---|---|
| 4 MiB | `MEMORY 640KB + 3072KB OK` | 0018h / 00h |
| 16 MiB | `MEMORY 640KB +14336KB OK` | 0070h / 00h |
| 20 MiB | `MEMORY 640KB +  18432KB OK` | 0070h / 04h |
| 64 MiB | `MEMORY 640KB +  63488KB OK` | 0070h / 30h |
| 128 MiB | `MEMORY 640KB + 129024KB OK` | 0070h / 70h |

The POST memory line is a running counter while the memory test runs; read it
when it stops changing (it finishes at about 9 s with 128 MiB on the P90).
What a real An reports below 16 MiB is not known; with the Ap2's 384 KiB
remap the An reported RAM less 640 KB there instead.

## System setup

Holding HELP at power-on opens the setup menu in bank 3. The I/O device
settings include the window accelerator address (F00/F20/F40/F60), disk
unit and H/N switching.

## Printer port

The An has the 36-pin IEEE 1284 port at 0140h-014Eh with ECP mode
(UNDOCUMENTED 9801/9821, `io_prn.txt`), and its BIOS drives it from bank 6.
The ITF announces it in 0:0458h bit 1 and 0:05B3h bit 7 (4:34E3), from which
Windows 98 installs "36pin Parallel Interface" (`*nEC1401`); with the ports
missing it reports Code 24. The Ap2's ITF does the same (`itf.rom` 1825h).
See the [BX4 and Xe10 register descriptions](pc98-bx4-experimental.md#board-registers).

## RS-232C FIFO

The An has the 16-byte FIFOs at 0130h-0138h, as an early one. UNDOCUMENTED
9801/9821 (`io_rs.txt`) gives them to the An "except some lots", and its
co-author Terumasa Kodaka wrote in PC Watch (1997-09-26,
<https://pc.watch.impress.co.jp/docs/article/970926/98now5.htm>) that they can
be used on early lots and apparently not on later ones. No reading from a real
An is known: 0136h bit 6 alternates between reads if the FIFOs are there. The
ITF's writes to 0138h prove nothing, because the Ap2's ITF makes them too.
013Ah (V-FAST) came later, with the Xa10.

## Not modelled

* **0434h, 0436h, 063Fh, 0535h.** The An model leaves these ports
  undecoded. The ITF reads bit 7 of 063Fh as set and performs an extra
  043Dh check after the L2 test. The An writes 40h to 0434h where the
  BX4 writes 00h. `io_rs.txt` gives bit 6 opposite senses on these two
  boards.
* **The i82497 and its L2** beyond the 043Dh test latch: no cache timing.
* **CPU clock.** 045Fh keeps the value the ITF writes and lengthens `OUT 5Fh`
  accordingly; it does not change the emulated CPU speed, and the ITF reports
  90 MHz with the WinChip 2 as the real board does.
* **ITF 0.51 (PnP)** is untested; only a 0.22 dump exists.
* **The U8W's S3** uses the Ap2's 1 MiB G8PHH model; the An's G8PHM may have
  2 MiB.
* **Interposer upgrades** (below) beyond those listed under CPU list and
  Re-clocked CPUs are not offered.

## CPU upgrades on the real An

From the An owner pages (an.htm and its K6-2 and K6-III subpages) and the
other owner reports listed under Sources. The board
has no multiplier setting: a faster P54C dropped in still runs at 90 MHz
("元と同じ 90MHz動作"). Every other route needs interposers, and the An's
frame, speaker frame and file-slot frame block the socket for most of them.

| CPU | Max on the An | Needs | Owner-reported success |
|---|---|---|---|
| IDT WinChip 2 | 240 MHz (reads 1.5x as 4x) | nothing; Asset Core's AC98D-240An adds a regulator to raise the socket to 3.52 V and was the one accelerator sold with official An support | high, "最も簡単で成功率の高い" |
| IDT WinChip 2 Rev.A | 210 MHz (reads 1.5x as 3.5x) | nothing | high; one owner ran a 3.52 V WinChip 2A 200 at 210 MHz and installed Windows 95, 98 and NT 4.0 "without any particular trouble" |
| AMD K5 | 90 MHz (PR90, PR120); 105 MHz (PR150, PR166) | nothing at 90 MHz; MTC-40001 set to 2.5x for 105 MHz (reported on the PC-9821Xa, where a PL-Pro gave `PARITY ERROR`) | one owner: the An "boots without complaint on an AMD K5" (「AMDのK5だとかでは素直に起動する」) |
| IDT WinChip C6 | 240 MHz (reads 1.5x as 4x; 第三研究所 lists 180 MHz) | nothing; another page calls the C6-240 the one modern CPU the An "accepts as it is" (「唯一そのまま受け入れる最新ＣＰＵ」) | table says high; the text says DOS runs but Windows 95 often hangs while booting, few successes, put down to power delivery (the C6 wants 3.52 V) |
| Pentium (P54C) | 180 MHz (3x) | MTC-40001 multiplier interposer | high; 200 MHz unstable; one owner ran a P54C 200 at 180 MHz this way |
| Cyrix 6x86 | 120 MHz | A20 interposer (MTC MTSA-M1T or I-O DATA PK-686P125), cache software, cooling | high |
| Cyrix 6x86MX, MII | 210 MHz | A20 interposer and PowerLeap PL-Pro NB voltage interposer | high |
| AMD K6-2 (old core) | 330 MHz (5.5x) | PK-686P125 (jumper 7-8) and PowerLeap PL-K6-III, frame cutting, 1 ohm load on the PSU's 3.3 V rail | low |
| AMD K6-2 (new core), K6-III, K6-2+, K6-III+ | 360 MHz (6x) | as above | low; `CACHE ERROR` and L1 disabled ("386相当") until a cache utility re-enables it |
| AMD K6-III on Melco HK6-MS400-V2 | 400 MHz | V2 card on the PK-686 interposer | one owner: Windows booted normally (the post does not mention `CACHE ERROR` either way); on the PL-K6III the same CPU gave `CACHE ERROR`, ran slowly with the L1 off, and hung once a cache utility enabled it |
| AMD K6-III on Melco HK6-MS466-N4 | 480 MHz (the card runs the CPU at 120 MHz) | N4 stacked on the PK-686P125's interposer | one unit; `CACHE ERROR` at every speed tried, cleared up by K6WAIPL.EXE; Windows 95 fails at 540 MHz |
| Melco HK6-MS500-N4 | 480 MHz, benchmarked at 540 MHz | phase setting -2 | one owner: a month at 480 MHz without major trouble |
| AMD K6-2+ on Melco HK6-MD500P-NV4 | 540 MHz (60 MHz x 2 x 4.5) | PK-686P125, phase setting -3, the card's power taken from the PSU | one owner: benchmarked, reset within two minutes; its 1.5x setting never worked |
| Pentium MMX | 210 MHz | A20 and voltage interposers, PSU adjustment | "極めて低い" on the 第三研究所 page, and another owner's MMX 233 gave `MEMORY PARITY ERROR` and was "never stable"; but at least three others ran an MMX 233 at 210 MHz and two an MMX 200 at 180 MHz, most of them straight in the socket |

Interposers that derive the core voltage from 5 V unload the PU732's 3.3 V
rail, which then rises to about 3.9-4.4 V; owners fix it with a 1 ohm 1 W
resistor across the rail inside the supply.

## Sources

* An owner page and CPU swap notes, 第三研究所:
  http://www.amy.hi-ho.ne.jp/nakajima-jr/com/amate/an.htm (with its K6-2 and
  480 MHz K6-III subpages under `com_2/`)
* An board teardown, 第三研究所 企画課 特別企画 第1回:
  http://www.amy.hi-ho.ne.jp/nakajima-jr/kikaku/special1/special1.htm
* PC-98 HDD capacity limits, 第三研究所 企画課 第8回 (special8)
* An/C9T configuration, 第三研究所:
  http://www.amy.hi-ho.ne.jp/nakajima-jr/cominfo/spec/back/9821ana.htm
* Other An owners' CPU reports: naopy,
  https://www7a.biglobe.ne.jp/~naopy/pc_98.html (K5, WinChip 2A);
  replica2st, http://replica2st.la.coocan.jp/DigitalItem/Kinds/9821AnU2.htm
  (OverDrive does not fit, P54C 200 at 180 MHz, WinChip 2, MMX 233, K6-2
  330); どるこむ logs
  http://weblabo.griffonworks.net/dorlog/2nddorcom/mmx/15040.html (K6-2,
  K6-III), 5139.html (NV4 and N4 cards), 1441.html (N4 card), 8965.html (K6-233,
  K6-III), 11172.html, 14977.html and 199808-199905/sled03137.html (Pentium MMX
  233), 199808-199905/sled05103.html (Pentium MMX 200) under the same path,
  https://weblabo.griffonworks.net/dorlog/2nddorcom/pc-98/40381.html (`CACHE ERROR`
  with a new-core K6-2, none with an old-core one in the same An) and https://weblabo.griffonworks.net/dorlog/2nddorcom/pc-98/51315.html
  (WinChip 2A at 210 MHz); ainanda's WinChip page with IDT's pin table,
  https://ainanda.web.fc2.com/computer/cpu/winchip.html (C6 and WinChip 2
  run at 4x and the WinChip 2A at 3.5x on the 1.5x setting); どるこむ log
  https://weblabo.griffonworks.net/dorlog/2nddorcom/mmx/199808-199905/sled00253.html
  (K5 PR166 at 105 MHz on an MTC-40001 in a PC-9821Xa).
* Model list and prices: https://www.pc-9800.net/db_98/data/pc-9821an.htm
* Model specifications: https://inversenet.co.jp/pclist/product/NEC-desk/PC-9821An-U8W.html,
  https://inversenet.co.jp/pclist/product/NEC-desk/PC-9821An-C9T.html
* The getitf98 dump of a real An, ITF revision 0.22, compared byte-for-byte
  and by disassembly against the PC-9821Ap2's `phd0104.rom`.
