# PC-9801VX firmware and bus timing

## Firmware

The VX loads one system ROM set from `machines/pc9801vx/` in the ROM root.
An explicitly selected, complete four-chip set takes priority. Otherwise
`pc98_ipl_load()` looks for `ipl.rom` (30000h bytes), then the pair
`itf.rom` (8000h) and `bios.rom` (18000h), then the first complete chip
set in the order below.

Each chip holds 8000h bytes. The low pair contains the F0000h and E8000h
banks, the high pair the F8000h bank and ITF. The YLL filenames start
with `nec_d27c256d-15_cpu_extboard_`.

| BIOS setting | Low even | Low odd | High even | High odd |
|---|---|---|---|---|
| `yll` | `yll01.bin` | `yll03.bin` | `yll02.bin` | `yll04.bin` |
| `apc_1357` | `apc03.bin` | `apc07.bin` | `apc01.bin` | `apc05.bin` |
| `apc_2468` | `apc04.bin` | `apc08.bin` | `apc02.bin` | `apc06.bin` |

In the normalized IPL image offsets 00000h–0FFFFh are erased, 10000h–17FFFh
hold ITF and 18000h–2FFFFh hold the BIOS. Every layout also requires
`machines/pc9801/font.rom` (46800h bytes) and `24256c-x01.bin` through
`24256c-x04.bin` (8000h bytes each) in the same font directory.

## 80286 wait states

`cpu_pc98_vx_bus_active()` selects these timings for the VX with an Intel
80286 at 8 or 10 MHz and a matching bus clock. The core already accounts
for the base bus cycles.

| Operation | Extra clocks at 8 MHz | Extra clocks at 10 MHz |
|---|---:|---:|
| External ROM, C0000h–DFFFFh | 4 | 5 |
| I/O | 3 | 4 |
| Interrupt acknowledge, each of two cycles | 5 | 5 |

Memory and I/O waits apply per physical 16-bit transfer. An unaligned word
takes two transfers. The prefetch queue holds six bytes.

The native 8237 uses four channels. Channel 0 is available for the
[PC-9801-27 SASI interface](pc98-storage.md). DMA accounts for S1 when
needed, S2–S4, board waits and compressed or verify cycles. The synchronous
interface does not model physical HOLD/HLDA arbitration.

The [display controllers](pc98-video.md) arbitrate CPU and display access
to VRAM. CPU reads and writes take two GDC clocks. A charger read-modify-write
takes four and uses the data captured at the end of the read phase.
These costs and the page-switch delay are estimates.

## Manufacturer references and limits

- NEC, [uPD7220/uPD7220A User's Manual, December 1985](https://www.bitsavers.org/components/nec/uPD7220/uPD7220-uPD7220A_User_Manual_Dec85.pdf):
  clocking, command processing, memory grants, refresh, character-row
  preparation and DMA request windows.
- NEC/ASCII, [PC-9800 Series Technical Data Book, Hardware, 1993](https://vtda.org/docs/computing/NEC/PC-9800TechnicalDataBookHARDWARE%2BOCR_1993.pdf):
  printed p.39 gives stock 286 waits, p.71 describes SW2-8, pp.163,
  175-176, 188 and 191 describe video access, exclusion and charger WAIT,
  p.330 gives DMA timing and pp.349/351 describe video clocks and raster.
- Intel, [80286 Hardware Reference Manual, 1987](https://www.bitsavers.org/components/intel/80286/210760-002_80286_Hardware_Reference_Manual_1987.pdf):
  independent bus/execution units and the six-byte prefetch queue.
- Intel, [8237A data sheet, order 231466](https://read.seas.harvard.edu/~kohler/class/04f-aos/ref/hardware/8237A.pdf):
  service modes, requests, priority, terminal count and conditional S1.
