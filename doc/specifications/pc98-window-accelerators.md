# PC-98 window accelerator boards

The "PC-98 Window Accelerator Board" video option (`pc98_wab`,
`src/video/vid_pc98_wab.c`) installs one board on a machine with a C-bus.
The board's output replaces the 98 graphics while its relay or output bit is
set.

| Model | Chip, VRAM | Bus | Code |
|---|---|---|---|
| NEC PC-9801-85 (WAB-B) | S3 86C928 | C-bus | `vid_s3.c` |
| NEC PC-9801-96 (WAB-B3) | CL-GD5428, 1 MB | C-bus | `vid_cl54xx.c` |
| NEC PC-9821A-E11 (WAB-A2) | Matrox MGA-II | MATE local bus (Ap2 only) | `vid_mga_athena.c` |
| MELCO WAB-S | CL-GD5428, 1 MB | C-bus | `vid_cl54xx.c` |
| MELCO WSN-A2F / WSN-A4F | CL-GD5434, 2 / 4 MB | C-bus | `vid_cl54xx.c` |
| I-O DATA GA-98NBI/C, II, IV | CL-GD5434, 1 / 2 / 4 MB | C-bus | `vid_cl54xx.c` |

Built-in accelerators are machine options instead: the Ap2's S3
(`vid_pc98.c`) and the BX4 and Xe10's GD5430 (`vid_cl54xx.c`).

## NEC boards (FA2h/FA3h)

Undocumented 9801/9821 Vol. 2 (`io_wab.txt`) describes the NEC interface: an
index at FA2h (FAAh for the built-in chips) and data at FA3h (FABh).
Register 0 is the board ID, register 1 the VRAM window, 3 the output relay
(bit 1) and memory-mapped I/O enable (bit 0, S3 boards) and 4 the DIP
switches. On the PC-9801-96 and the built-in GD54xx, 86Box decodes the
window codes as 80h F20000h, A0h F00000h, C0h F60000h and E0h F40000h;
`io_wab.txt` and NP2kai list C0h and E0h the other way round.

## MELCO and I-O DATA boards

No documentation of these boards was available. They follow NP2kai's
`wab/cirrus_vga.c`, which runs their Windows drivers.

I/O, at a board offset of 0 (WAB-S, GA-98NB) or 2 (WSN):

| Port | Use |
|---|---|
| 40E0h-4FE0h | chip 3C0h-3CFh, one port per 100h |
| 54E0h, 55E0h, 5AE0h | chip 3D4h, 3D5h, 3DAh |
| 58E0h, 59E0h | chip 3B4h, 3B5h |
| 40E1h | control: bit 0 shows the board's output; GA-98NB bit 1 enables memory reads (clear: FFh) |
| 42E1h | WSN: bits 4-3 = 11b open the F00000h window |
| 46E8h (no offset) | bit 3 enables the board's memory |
| 51E1h, 51E3h (no offset), 59E1h, 5BE1h | WSN identification: FFh, latch (C2h), 06h, F7h (FFh with 2 MB) |

Reset values: 40E1h 7Bh (GA-98NB C2h), 46E8h 18h (GA-98NB 10h), 42E1h 00h
(the GA-98NB behaves as 18h). The WSN's 40E1h reads 7Bh, but its output
stays off until the register is written. CR28 reads 03h on the GD5434
boards. NP2kai builds the WAB-S on a GD5426 but answers GD5428 in CR27; it is
emulated as a GD5428.

Memory, while 46E8h bit 3 and the chip's MISC bit 1 are set:

* E0000h-E7FFFh, also at FE0000h: 32 KB banked window. With dual banking
  (GR0B bit 0) GR09 serves its lower 16 KB and GR0A the upper 16 KB. With a
  single bank the GA-98NB's upper 16 KB reach the BitBLT registers instead,
  at the offset within the 4 KB page (above FFh reads FFh), and writes to
  them are ignored during a BitBLT. NP2kai marks this as a guess, made for
  KOEI games.
* F00000h-F0FFFFh: 64 KB banked window, opened by 42E1h (WSN), always on the
  GA-98NB, or by SR07 bits 7-4 (the chip's linear address, here a 64 KB
  window at that megabyte).
* F10000h-F1FFFFh: memory-mapped I/O, the same on all of these boards:
  F10000h + port reaches the chip's 3B0h-3DFh and the BitBLT registers are
  at F18000h-F180FFh.

The windows yield to the 98 graphics as NP2kai's do: the E0000h window is off
in 16-colour mode, when E0000h is the fourth graphics plane, and all three
are off in 256-colour mode (PEGC). The PC-98 video reports both modes when
port 6Ah changes them (`pc98_gfx_mode_set`).

Not taken from NP2kai: its picture-size workarounds and a first-BitBLT
workaround for Windows 3.1 on MELCO boards.

Not emulated: NP2kai's PCI GD5446 and the built-in accelerators of models
86Box does not have, since no PC-98 machine here has PCI slots or those
chips. NP2kai's I-O DATA GA-1280A is not built in any NP2kai configuration.

## Tests

`tests/video/pc98_wab_cirrus_test.c` covers the MELCO and I-O DATA boards: I/O
map, board registers, output bit, windows and their banking, memory-mapped
I/O, the GA-98NB's BitBLT registers in the E0000h window and the graphics
modes they yield to. Build it with
`cmake -S tests/video/pc98 -B build/pc98-tests`.
