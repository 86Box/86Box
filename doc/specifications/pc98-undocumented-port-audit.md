# PC-98 I/O port audit against *UNDOCUMENTED 9801/9821 Vol.2*

## Scope and method

Source: Kodaka / Kono, *UNDOCUMENTED 9801/9821 Vol.2*
([authors' original publication](https://www.webtech.co.jp/company/doc/undocumented_mem/index.html)),
all 48 `io_*.txt`, `mem*.txt` and `pci_*.txt` files.

All 488 `I/O xxxxh` entries were parsed and compared against the ports the
PC-98 code registers (`io_sethandler`, base-relative registrations and
loops) and decodes (`case` labels in the port handlers). Only gaps that
matter for the emulated machines — PC-9801VX, PC-9801DA, PC-9821Ap2,
PC-9801BX4 and PC-9821Xe10 — are listed as missing.

This is a port-level audit. Register-level coverage was checked only for
the display mode flip-flops (68h/6Ah) and the keyboard command set; the bit
semantics of other already-handled ports (FDC, EGC, PIT, ...) were not
re-verified.

## Status of audited ports on emulated machines

All ports listed in the audit for PC-9801VX, PC-9801DA, PC-9821Ap2, PC-9801BX4, and PC-9821Xe10 have been implemented (with the exception of low-priority/PnP-dependent ports noted below):

### Display

| Port | Function | Machines | State |
|------|----------|----------|-------|
| 6Ch | Border (overscan) color | All normal-resolution | Implemented (read-only/latch on PEGC, write-only on VX/DA) |
| 6Eh | 15/24 kHz monitor frequency switch | VX, DA | Implemented (latched bit 0) |
| 6Eh | Extended attribute / NPC mode, ruled-line (罫線) mode F/F, 00A7h color | Ap2, BX4, Xe10 | Implemented (6Eh attribute F/Fs + 00A7h ruled-line color R/W) |
| 68h/6Ah (read) | Mode F/F state read-back | 9821, BX4 | Implemented (`pc98_video_in8` for 0068h/006Ah on PEGC models; FFh on VX/DA) |
| 6Ah F/F 82h–85h | GDC CLOCK-1 / CLOCK-2 switching | Normal-resolution (VX, DA, Ap2, BX4, Xe10) | Implemented (`graph_clock_fast` requires both CLOCK-1 and CLOCK-2 set) |
| 09A2h | DPMS HSYNC/VSYNC masking | Ap2, BX4, Xe10 | Implemented (R/W bits 7–6; blanks rendered output when non-zero) |
| 0EAAh | VRAM detach from CPU address space | 9821, BX4 | Implemented (detaches/reattaches `tvram_map` and planar `gvram_map[0..3]`) |
| 0FACh | Display output relay (built-in graphics vs. PCI card RGB IN) | BX4, Xe10 | Implemented (R/W latch bits 1–0, upper bits read 1) |

### IDE

| Port | Function | Machines | State |
|------|----------|----------|-------|
| 00F1h | IDE presence F/F reset | BX4, Xe10 | Implemented (write 00F1h triggers two-read sequence on 00F0h bit 5 for bank 0 then bank 1, preserving direct 00F0h reads) |
| 0435h | IDE HDD presence (bit 1) | BX4, Xe10 | Implemented (initialized active-low from bank 0/1 presence, R/W) |
| 074Eh | IDE Digital Input Register | Ap2, BX4, Xe10 | Implemented (derives Write Gate, inverted head select, and master/slave select from task-file SDH) |

### System, memory and DMA

| Port | Function | Machines | State |
|------|----------|----------|-------|
| 00F4h | DMA clock / speed select | DA and later | Implemented (reset 04h, R/W latch) |
| 045Fh | Length of the `OUT 5Fh` wait | 486 machines | Implemented (reset 29h; `OUT 5Fh` adds extra `cpu_bus_stall` clocks when `(val >> 1) > 20` and bit 0 = 1) |
| 0463h | RAM window mapping (readable on BX4/Xe10) | Normal-resolution | Implemented (R/W bank at A0000h–BFFFFh on BX4/Xe10, write-only on others) |
| 0567h | Protect-memory registration | 286 and later | Implemented (reset 00h, R/W latch) |
| 0411h/0413h | Motherboard configurator (FDD, IDE, primary serial, calendar disable) | BX4, Xe10 | Implemented (index 00h returns 4-read ID `10h/50h/90h/D0h`; regs `21h`/`81h`/`91h`/`b1h` etc. initialized and FDD/RS-232C/calendar gating active) |
| 0B00h/0B02h | Board configuration index/data; reg 69h built-in sound presence | BX4, Xe10 | Implemented (reg `69h` = `30h` when `SOUND_INTERNAL` fitted, else `38h`) |
| 98D7h | Mouse interrupt vector select & enable | 486 machines (Ap2, BX4, Xe10) | Implemented (vector bits 4–1 -> IRQs 3/5/6/9/10/12/13, bit 0 enables; non-486 models remain fixed on IRQ 13) |

### Serial

| Port | Function | Machines | State |
|------|----------|----------|-------|
| 0034h | Signal-change interrupts | BX4, Xe10 | Implemented (R/W bits 7,5–3 + live CD/DSR/CTS readback and edge-triggered IRQ 4) |
| 0130h–0138h | 16-byte FIFO mode | An, BX4, Xe10 | Implemented (16-byte receive and transmit FIFOs, `0130h` RX/TX, `0132h` LSR, `0134h` MSR+delta, `0136h` IIR with bit-6 FIFO-ID toggle, `0138h` FCR; the trigger level in FCR bits 7–6 and the modem interrupt enable in bit 4 are read out of Windows 98's `ser8251f.vxd`) |
| 013Ah | 115200 bps "V-FAST" divider | BX4, Xe10 | Implemented |
| 0434h | Extended RS-232C control (clock ÷4 / ×4, port detach) | BX4, Xe10 | Implemented (bit 6 scales 8251 baud clock ×4, bit 0 detaches `0030h`/`0032h`/`0034h`/`0130h–013Ah` and withdraws IRQ 4; unused bits read 1) |

### Calendar

| Port | Function | Machines | State |
|------|----------|----------|-------|
| 0128h | Calendar timer interrupt | 486 machines (Ap2, BX4, Xe10) | Implemented (read clears IRQ 15; write clears IRQ 15 when bit 0 = 0; gated by `0413h[b1h]` on BX4/Xe10) |
| 0022h | μPD4993 extended-mode switch | 486 machines (Ap2, BX4, Xe10) | Implemented (bit 4 R/W; blocks legacy `0020h` μPD4990A writes while set) |

### Keyboard

* Command `9Ch` (typematic) is acknowledged and applies the decoded initial delay and repeat rate (`kbd_repeat_delay_ms`, `kbd_repeat_rate_ms`) to both emulated and host repeat scheduling.
* Command `95h` (Windows-key / extended mode) is acknowledged (`FAh`), accepts its mode byte (`kbd_ext_mode`), and acknowledges it (`FAh`). Mode `03h` makes the keyboard send right Shift as `7Dh` and the Windows and Application keys as `77h`-`79h`; other modes send right Shift as `70h` and drop `75h` and up.
* Command `96h` is acknowledged (`FAh A0h 85h`).

### Lower priority / intentionally unimplemented

* 08E1h–08E9h: EMS page frames and protect-memory address (not required on 486/flat-memory DOS extenders or standard EMS drivers).
* AC6Ch/AC6Eh: sound function control (target machine unverified in source spec).
* 0259h/0A59h/03FFh: C-bus Plug and Play (only matters once a PnP C-bus card is emulated).

## Flagged by the scan but already handled

Registered from a base address or a loop, so they do not appear as literal
port numbers:

* 26K/86 board OPN/OPNA ports (188h/288h); 86 board PCM A466h–A46Ch and
  A66Eh.
* PC-9821 Windows Sound System block (F40h–F4Bh) and A460h.
* PC-9801-55 SCSI registers.
* Second RS-232C port on 238h (`serial_setup`).
* CL-GD54xx window accelerator board ports: NEC FA2h/FAAh and CA0h/C50h,
  MELCO and I-O DATA 40E0h-5AE0h (see pc98-window-accelerators.md).
* PCI configuration ports CF8h/CFCh.

## Not applicable

Not needed unless the matching machine or board is added:

* PC-H98: NESA, AGDC, 09A4h/09A6h/09AEh, 0EA0h–0EAEh except EAAh, 98F0h,
  98D2h/98D4h, 0448h, 0431h, 9896h.
* 98NOTE, PCMCIA, RED WOOD and Golden Gate chipsets.
* CanBe, FC-98, PC-98GS.
* High-resolution-only ports: mouse at 61h–67h, 91h/93h.
* Cassette (CMT), GP-IB, 2D floppy, PC-9801-92 SCSI and video capture
  boards. (The PC-9801-14 music board, listed here when the audit was
  written, is now emulated: `src/sound/snd_pc98_14.c`.)
* V33A/V50 internal registers.
