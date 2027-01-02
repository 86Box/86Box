# PC-98 display controllers

The text GDC uses ports 60h/62h and the graphics GDC uses A0h/A2h.
The lower port reads status and accepts parameters. The upper port reads
data and accepts commands. Each controller has its own FIFO, clock and
display parameters.

| Machine | Text and graphics GDC | PEGC access |
|---|---|---|
| PC-9801VX, PC-9801DA | µPD7220A | None |
| PC-9821Ap2, PC-9821An | µPD72020 | Packed and planar |
| PC-9801BX4, PC-9821Xe10 | µPD72020 | Packed |

The shared core also supports the original µPD7220 used by the EC 1834
COL. Model differences follow the uPD7220 User's Manual, Appendix E.

## Commands and memory timing

The µPD72020 accepts WMASK (5Ah). The first two parameters form a
16-bit write mask, applied together with MASK. The third controls address
extension (PN), external sync timing (TM), dual-port VRAM transfers (DTE)
and cycle selection (CY). PN expands the address from 13 to 15 bits in
character mode, 16 to 18 in mixed mode and 18 to 20 in graphics mode.
The host machine determines which address lines reach VRAM.

The core queues up to 16 commands and parameters. An overflowing input
FIFO loses the oldest byte. RESET can abort work even with a full FIFO.
RDAT stalls when output space runs out. CURD returns the three address
bytes followed by the two mask bytes. Transferring each byte into the
host data register takes four GDC clocks.

A fresh FIGS sets DC to 0, D and D2 to 8, and D1 and DM to −1 before
parameters arrive. It preserves the pattern latch. Finishing a drawing
operation reloads the pattern from PRAM while retaining the direction.

The video wrapper accounts for fractional GDC clocks across CPU accesses.
Command execution and display scanout advance separately. Drawing occupies
memory cycles until the last pixel or word completes. Display fetches,
refresh and CPU VRAM access compete for memory cycles. Dual-port transfer
timing and [VX bus waits](pc98-vx-cycle-timing.md) are model estimates.

See the [NEC µPD7220/µPD7220A User's Manual](https://www.bitsavers.org/components/nec/uPD7220/uPD7220-uPD7220A_User_Manual_Dec85.pdf),
table 3-1 for command timing, p. 4-9 for FIGS and pp. 5-1–5-2 for FIFO
turnaround and reset.

## Text partitions and scrolling

Each PRAM area starts at its own word address (SAD). LEN counts raster
lines. The text renderer skips empty areas and keeps the character-row
phase across a partition boundary. For example, a 40-line area with
16-line characters leaves the next area eight lines into a character.
An eight-line smooth scroll then advances the source by one row from the
new SAD. Port 76h holds the scanline offset, 78h the two's complement of
the top text row and 7Ah the scroll height minus one.

See the [PC-9801 Programmer's Bible, p. 97](https://pc98.ne.jp/devdocs/pc-9801programmersbible.pdf)
and the character-mode PRAM diagram in [NEC's GDC description, p. 5](https://www.bitsavers.org/components/nec/uPD7220/uPD7220_A_Single-Chip_Graphics_Display_Controller_Feb1981.pdf).

## Vertical interrupt

Power-on arms one CRTV request on IRQ2. Vertical sync consumes it. A write
of any value to 64h rearms it. Multiple writes before the next vertical
sync yield a single request. A PIC acknowledge or EOI alone cannot rearm
the source. See [NEC/ASCII, PC-9800 Technical Data Book, Hardware (1993),
p. 182, note 2](https://vtda.org/docs/computing/NEC/PC-9800TechnicalDataBookHARDWARE%2BOCR_1993.pdf).

The VX YLL BIOS uses this handshake for INT 18h AH=10h. It temporarily
replaces the IRQ2 vector at 0000:0028h, unmasks IRQ2, writes 64h at
FD80:0A97h and waits at FD80:0A99h. AH=11h and AH=13h issue GDC
commands without the extra vertical wait.

Skirmish's GE10.COM unmasks IRQ2 before installing its INT 42h chain.
A DOS call can enable interrupts in that interval. An unsolicited
per-frame IRQ2 would invoke INT 42h before its handler exists.

## Planar VRAM and graphics chargers

A4h selects the displayed page. A6h selects the drawing page for both
the CPU and graphics GDC. CPU planes B, R, G and E start at A8000h,
B0000h, B8000h and E0000h. The graphics GDC addresses them in E, B, R, G
order. Pixel bit order reverses within each byte at the CPU interface.
The E plane shares its range with some [window accelerators](pc98-window-accelerators.md).

Port 7Ch selects the GRCG mode and resets the tile index. Writes to 7Eh
repeat a tile byte into both halves of a foreground latch. The EGC shares
these four latches. In compatibility read-modify-write mode, CPU write
data supplies the shared mask with zero in the inactive byte lane.
Reads in this mode return zero in 86Box. NEC prohibits such reads.

Writing 07h to 6Ah unlocks mode changes. Values 04h and 05h select
compatibility and extended mode respectively, and 06h locks the selection.
Extended register writes require extended mode and bit 7 of 7Ch.
The VX registers at 04A0h–04AEh are write-only, normally accessed as
aligned words. Odd CPU word accesses to VRAM split into two byte cycles.

* Pattern selection permits mask writes. Foreground or background
  selection permits colour writes. Changing the selection preserves
  the latches.
* Operation bit 13 compares active planes with the foreground latches.
  A lead-plane read returns unshifted data. CPU-source mode returns the
  previous CPU VRAM write without clocking VRAM into the source shifter.
* PLOAD_R loads the selected plane, or all active planes in compare mode.
  PLOAD_W captures all active destination planes before the store, even
  with compare disabled. Both preserve the other byte lane on byte access.
  The EGC v1.3 captures B06, W10 and W11 distinguish these paths.
* Changing the raster operation at 04A4h preserves the loaded source.
  Shift and length writes restart the stream. Inhibited planes still
  clock CPU source data.
* With the charger enabled, preliminary GDC reads return zero. GDC writes
  reach enabled planes without consuming the CPU shift stream or its
  first and last word masks.

The 1987 [NEC/ASCII supplement](https://hackipedia.org/browse.cgi/Computer/Platform/PC%2C%20NEC%20PC-98/Collections),
pp. 42–47, and Terakawa's [EGC Manual](http://www.yl.is.s.u-tokyo.ac.jp/`oiwa/tsg/buho/Old-buho_Project/181.pdf),
pp. 18–30, describe shifted transfers, comparison and the shared latches.
Their compare polarity and mask rules take precedence where
[Undocumented 9801/9821 Vol. 2](https://www.webtech.co.jp/company/doc/undocumented_mem/index.html)
(`io_egc.txt` and `io_disp.txt`) differs. See also the 1993 Hardware
volume, pp. 190–194, and the Programmer's Bible, p. 464, for GDC access
through the charger. Mixed-width transfers and early VX revisions remain
less well documented.
