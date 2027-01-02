# PC-98 window accelerators

On a C-bus machine, `pc98_wab = 1` in `[Video]` installs one accelerator
and disables the machine's optional onboard accelerator. The native
[PC-98 display](pc98-video.md) remains available. The board's output relay
selects which picture is shown.

## Board selection

The `model` value in `[PC-98 Window Accelerator Board]` is the identifier
from `vid_pc98_wab.h`. The order of the menu entries differs from these IDs.

| ID | Board | Graphics controller | VRAM | Implementation |
|---:|---|---|---:|---|
| 0 | NEC PC-9801-96 (WAB-B3) | Cirrus Logic GD5428 | 1 MB | `vid_cl54xx.c` |
| 1 | NEC PC-9801-85 (WAB-B) | S3 86C928 | 1 MB | `vid_s3.c` |
| 2 | NEC PC-9821A-E11 (WAB-A2) | Matrox MGA-II | 2 MB | `vid_mga_athena.c` |
| 3 | MELCO WAB-S | Cirrus Logic GD5426 | 1 MB | `vid_cl54xx.c` |
| 4 | MELCO WSN-A2F | Cirrus Logic GD5434 | 2 MB | `vid_cl54xx.c` |
| 5 | MELCO WSN-A4F | Cirrus Logic GD5434 | 4 MB | `vid_cl54xx.c` |
| 6 | I-O DATA GA-98NBI/C | Cirrus Logic GD5434 | 1 MB | `vid_cl54xx.c` |
| 7 | I-O DATA GA-98NBII | Cirrus Logic GD5434 | 2 MB | `vid_cl54xx.c` |
| 8 | I-O DATA GA-98NBIV | Cirrus Logic GD5434 | 4 MB | `vid_cl54xx.c` |
| 9 | MELCO WSN-V2 | S3 Trio64V+ | 2 MB | `vid_s3.c` |
| 10 | MELCO WSN-V4 | S3 Trio64V+ | 4 MB | `vid_s3.c` |
| 11 | I-O DATA GA-1280A | GA-1280A with Bt485-style RAMDAC | 2 MB | `vid_ga1280a.c` |

The WAB-A2 uses the MATE local bus. Qt offers it only on the PC-9821Ap2
and PC-9821An. Selecting it in a configuration for another machine falls
back to the default WAB-B3. All other entries use the C-bus.

With the expansion board disabled, `onboard_s3` selects the 1 MB 86C928
on the Ap2 or An. The BX4 and Xe10 use `onboard_gd5430`.

## NEC register interface

FA2h selects a register and FA3h accesses it. The onboard S3 uses FAAh
and FABh. Both Cirrus implementations decode both pairs. Register 0
identifies the board and register 3 bit 1 switches the output.

| Device | ID | Register window |
|---|---|---|
| WAB-B | 20h | Register 1 selects a 4 KB page. Register 2 reads FFh. |
| Onboard S3 | 12h | Page 5Fh selects DF000h. Pages 80h, 88h, 90h and 98h select offsets F80000h through F98000h in steps of 8000h. Register 2 selects a zero or high address prefix. |
| WAB-A2 | 90h | Registers 1 and 2 place the 16 KB Power Graphic aperture, initially at F0F80000h. |
| WAB-B3 | 60h | Relocated VGA at C50h–C5Fh, CRTC at B54h/D54h, output enable at 0902h. |
| Onboard GD5430 | 5Bh | Relocated VGA at CA0h–CAFh, CRTC at BA4h/DA4h, output enable at FF82h. |

On the S3 and Matrox boards, register 3 bit 0 enables the memory window.
On the WAB-B, writing bit 0 at offset 002h (POS) also gates access to the
S3 registers. POS reads FFh in either state. With page 5Fh the window is
at DF000h. PC-9801-85 IPL captures on a PC-9821V200 give FRGD_MIX = 0002h,
BKGD_MIX = 0007h, PIX_CNTL = A080h and ADVFUNC_CNTL = 0002h.

On NEC Cirrus boards register 1 selects a 64 KB banked VRAM window.
Only the onboard GD5430 uses register 2 to map a 4 MB linear aperture.
The register supplies address bits 31–24, with 00h and FFh disabling the
aperture. Register 3 bit 0 reports the video enable latch. Register 4
reads the DIP switches. The WAB-B3 `vram_addr` setting models SW1-1 and
SW1-2.

| Setting | Register 1 at reset | Window base |
|---:|---|---|
| 0 | A0h | F00000h |
| 1 | 80h | F20000h |
| 2 | E0h | F40000h |
| 3 | C0h | F60000h |

Code 10h also selects B0000h. *Undocumented 9801/9821 Vol. 2*
(`io_wab.txt`) and NP2kai assign C0h and E0h in the opposite order.

## MELCO WAB-S, WSN-A and I-O DATA GA-98NB

The Cirrus C-bus interface follows NP2kai's `wab/cirrus_vga.c`. WSN-A
moves the VGA and control ports up by two. The common setup port stays
at 46E8h.

| WAB-S / GA-98NB | WSN-A | Function |
|---|---|---|
| 40E0h–4FE0h | 40E2h–4FE2h | VGA 3C0h–3CFh at intervals of 100h |
| 54E0h, 55E0h, 5AE0h | 54E2h, 55E2h, 5AE2h | VGA 3D4h, 3D5h, 3DAh |
| 58E0h, 59E0h | 58E2h, 59E2h | VGA 3B4h, 3B5h |
| 40E1h | 40E3h | Bit 0 selects output. GA-98NB bit 1 enables memory reads. |
| — | 42E3h | Bits 4 and 3 together select F00000h. |
| 46E8h | 46E8h | Bit 3 enables memory decoding when VGA MISC bit 1 is set. |

The GA-98NB resets with control C2h, setup 10h and the F00000h window
selected. MELCO boards reset with control 7Bh, setup 18h and output off.
WSN-A reads FFh at 51E1h, a latch initially set to C2h at 51E3h and 0Ch
at 59E3h. Bit 3 of the PCM control at 5BE3h distinguishes 2 MB (set)
from 4 MB (clear).

* E0000h–E7FFFh and its FE0000h mirror provide a 32 KB banked window.
  With GR0B bit 0 set, GR09 and GR0A select the two 16 KB banks. In
  single-bank mode the GA-98NB maps BitBLT registers in the upper half,
  repeated every 4 KB. This behaviour is inferred from KOEI software.
* When the fixed F00000h window is inactive, the high nibble of SR07
  selects a 64 KB window at a megabyte boundary. GR0B bit 5 masks the
  low bit of that selection. A zero base disables the window.
* F10000h plus the VGA port number accesses VGA registers. BitBLT
  registers appear at F18000h–F180FFh.

Native 16-colour graphics takes the E0000h plane and disables its mirror.
PEGC 256-colour mode disables all three windows.

## MELCO WSN-V

The S3 boards read C3h at 51E3h and 04h at 59E3h. Port 54E2h bit 0
selects output, bit 1 enables memory and bit 7 selects the MMIO or VRAM
bank latch accessed at 53E2h. Ports 53E3h and 54E3h
mask writes to 53E2h and 54E2h respectively. With bits 3–2 of 54E2h
both set, the board maps two 64 KB windows at F00000h and F10000h
unless PEGC is in 256-colour mode.
Other settings select a 32 KB window at E0000h when the native display
uses neither 16 nor 256 colours.

PCM is available on both models. Two independent options default to off.
`wsn_v_sro_f` adds the MELCO SRO-F FM board (YMF288) and `wsn_v_mbo_d`
adds the MELCO MBO-D MPEG board (S3 Scenic/MX2).

## I-O DATA GA-1280A

The GA-1280A uses ports xxD8h–xxDBh with a register selector from 01h
through 1Fh. WBA1 or WBA2 places a 16–128 KB window within C0000h–E7FFFh.
Native 16- or 256-colour graphics reserves the E0000h portion. A separate
64 KB aperture at F00000h is available outside 256-colour mode. Register
0Fh places a further register window used by the Windows 95 driver.

The implementation follows Neetan and Neko Project 21/W revision 108
(`wab/ga1280a.cpp`). The hardware cursor uses a Bt485-style register
interface. Drawing commands complete immediately because the engine timing
and busy indication are unknown.
