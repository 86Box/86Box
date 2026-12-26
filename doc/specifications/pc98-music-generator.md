# NEC PC-9801-14 Music Generator Board

Select **NEC PC-9801-14 Music Generator** in the Sound settings of a C-BUS
machine such as the PC-9801VX. The emulated defaults are I/O jumper byte
`08h`, interrupt INT6 (IRQ 13), and a music BIOS at physical address `CC000h`.
The 26K and 86 boards share this address space. Select the -14 as the sound
card when using software written for it.

## Firmware

Place dumps of the NEC VFZ02 and VFZ01 ROMs in `roms/sound/pc9801_14/` in an
86Box ROM root. The checksums below were verified against the files used to
test the board. A pre-interleaved 16 KiB `music14.rom` also works.

| File | Bus lane | Size | CRC32 | SHA-1 |
| --- | --- | ---: | --- | --- |
| `vfz02_00.bin` | Even, D0–D7 | 8,192 B | `a386ab6b` | `5b014c5de1b8e41a412cafd61d7e9d18abdeb6be` |
| `vfz01_00.bin` | Odd, D8–D15 | 8,192 B | `3b227477` | `85474b0550d58395ae9ca53658f93ad2f87fdd4d` |

The resulting SHA-256 is
`59ae4a05016cd8e63598b183d312b6fa3216d4cb11a2e2f040c690ca576e93e8`.
The default 16 KiB ROM window ends at `CFFFFh`. The loader accepts an exact-size
`music.rom` as a legacy alias and searches `roms/machines/pc9801/` and
`roms/pc9801_14/` as well. Direct I/O can be exercised with the ROM disabled.

## Chips and signal paths

| Component | Signal path |
| --- | --- |
| 8255A-compatible PPI | C-BUS D0–D7 to the envelope DACs on PA/PB and tone programming on PC |
| TI TMS3631-RI104 | PC7 → CE, PC6 → WCLK, PC5–PC0 → six-bit key code. CH1 has a single 2′ output. CH2–CH8 have 16′, 8′, 4′ and 2′ outputs |
| Eight-channel mask | Bit 0 enables CH1 through bit 7 enabling CH8. Both mask ports share the latch. A board teardown points to a 74LS244 in this circuit |
| Two Motorola MC1408L8 DACs | Identified in a board teardown. PA controls gain on right-side CH6–CH8, PB controls gain on left-side CH3–CH5. CH1–CH2 bypass the envelope DACs and feed both outputs through separately adjustable trims |
| 8253-compatible PIT | Counter 2 OUT goes through the interrupt jumper to INT0, INT41, INT5 or INT6. Its emulated input clock is 249.6 kHz (1.9968 MHz / 8) |
| VFZ01 and VFZ02 | Parallel ROMs on the 16-bit C-BUS data lanes |
| Output | 3.5 mm stereo line output and an onboard mono speaker. Four footage trims, two center-channel trims, and a speaker volume control |

The C-BUS device uses 86Box's PPI, 8253 and PIC implementations. The TMS3631
model follows the pitch dividers, write protocol, and footage assignments
documented in the June 1983 issue of *Transistor Gijutsu*, pp. 261–273. The
RI104 renderer averages the four footage signals over each audio sample.
The envelope DACs use linear gains before stereo routing or mono summing.
The 1.9968 MHz tone clock and its divide-by-eight relation to the PIT input
are model assumptions pending physical measurements, as are the analog
gain values. [UME-3 hardware notes](https://5inch.floppy.jp/tmp/PC-9801-14.txt) · [NEC Technical Databook interrupt table](https://vtda.org/docs/computing/NEC/PC-9800TechnicalDataBookHARDWARE%2BOCR_1993.pdf#page=412)

The relevant standard C-BUS connector assignments are A4–A10 and A12–A20
for AB0–AB15, B4–B10 and B12–B20 for DB0–DB15, A33/A34 for I/O
read/write, A35 for memory read, A44 for high-byte enable, and B34 for reset.
The interrupt pins are A30 (INT0), B28 (INT41), B29 (INT5), and B30 (INT6).
These identify the host interface. Exact board-level traces and the remaining
glue-logic part numbers still require tracing a physical card.
[C-BUS connector pinout](https://ads2.a.la9.jp/98/cbuspin.html)

## I/O decode

| Default port | Reads | Writes |
| --- | --- | --- |
| `0088h` | 8255A PA | Right envelope DAC |
| `008Ah` | 8255A PB | Left envelope DAC |
| `008Ch` | 8255A PC | RI104 key, CE and WCLK |
| `008Eh` | Fixed DIP read | 8255A mode word or bit set/reset |
| `0188h`, `018Ah` | Inverted mask latch observed on a board | Channel enable mask |
| `018Ch` | Count or latched count | PIT channel 2 divisor |
| `018Eh` | IRQ selection in bits 7:6 | PIT channel 2 mode or latch command |

For switch byte `s`, the low bank begins at
`((s & 0xf0) << 6) | ((s & 0x0f) << 4) | 8`. The second bank adds
`100h`. The eight-bit data bus decodes even addresses, and A14/A15 mirror
each bank. The ROM reads the switch byte at fixed `008Eh` and uses it to
locate the IRQ status port. It programs the 8255 with `80h`, sends eight WCLK
pulses to clear the channels plus a ninth for SYNC, then writes `B6h` and
the divisor `0267h` to the PIT. The DIP and IRQ behavior follows the dumped
firmware where published descriptions differ. The reset mask is initialized
to zero. UME-3 reports a different mask read immediately after physical
power-on. [Undocumented 9801/9821 I/O record](https://www.webtech.co.jp/company/doc/undocumented_mem/io_music.txt) · [UME-3 hardware notes](https://5inch.floppy.jp/tmp/PC-9801-14.txt)

## Test programs

- **Kirameki (キラメキ)** on an early N88-BASIC(86) system disk exercises the
  original music BIOS. For BASIC playback, enable the sound-board memory
  switch before rebooting. [Physical hardware demo](https://www.youtube.com/watch?v=F9IViUjdprw)
- **Flappy** and **Galaga**, in their PC-9801 releases, are documented
  users of this board. [Famitsu PC-98 retrospective](https://www.famitsu.com/news/202310/22321283.html)

The standalone sound tests exercise the production device with bus and mixer
adapters, including relocated ports, address mirrors, ROM lane order, 8255
bit set/reset, SYNC, masking, stereo envelope timing, center-channel bypass,
and the BIOS timer divisor on all four supported interrupt settings. An x86
test harness also executed function 00h from the verified NEC dump with the
production device handling its IN and OUT instructions. The routine returned
at both the factory I/O base and `24A8h`, installed the selected interrupt
handler and programmed a running PIT.
