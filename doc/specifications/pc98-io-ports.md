# PC-98 motherboard I/O ports

This is a selection of ports from Kodaka and Kono's
[Undocumented 9801/9821 Vol. 2](https://www.webtech.co.jp/company/doc/undocumented_mem/index.html)
and their implementations in 86Box. Machine names below abbreviate
PC-9801VX, PC-9801DA, PC-9821Ap2, PC-9821An, PC-9801BX4 and PC-9821Xe10.
The Ap2, An, BX4 and Xe10 share the extended I/O and PEGC feature flags
in `pc98_rom.h`.

## Display

| Port | Machines | Function |
|---|---|---|
| 60h/62h, A0h/A2h | All | [Text and graphics GDC](pc98-video.md) |
| 64h | All | Rearm the vertical interrupt on IRQ2 |
| 68h/6Ah | All | Mode flip-flops. Readback is available on PEGC models. |
| 6Ah | All | 82h/83h and 84h/85h clear/set the two graphics clock bits. Both must be set for 5 MHz. Otherwise the clock is 2.5 MHz. |
| 6Ch | All | Border colour, readable on PEGC models |
| 6Eh | VX, DA | Monitor frequency latch, bit 0 |
| 6Eh, A7h | Ap2, An, BX4, Xe10 | Extended attributes and ruled-line colour |
| 09A2h | Ap2, An, BX4, Xe10 | DPMS sync masks in bits 7–6. Either bit blanks the display. |
| 0EAAh | Ap2, An, BX4, Xe10 | Detach text and planar VRAM from the CPU address space |
| 0FACh | BX4, Xe10 | Display relay latch in bits 1–0. Upper bits read as ones. |

The [window accelerator](pc98-window-accelerators.md) has its own output
selection and memory mapping.

## IDE

| Port | Machines | Function |
|---|---|---|
| 00F0h | An | Bit 5 indicates an empty primary bank when set. The ITF checks this bit before loading the IDE BIOS. |
| 00F0h/00F1h | BX4, Xe10 | Bits 5 and 6 of F0h report active-low presence on banks 0 and 1. After a write to F1h the next two F0h reads report each bank in turn through bit 5. |
| 0430h/0432h/0433h | An, BX4, Xe10 | Interrupting bank, task-file bank select and interrupt acknowledge |
| 0435h | An, BX4, Xe10 | Writable bit 1 starts set when both banks are empty. |
| 074Eh | Ap2, An, BX4, Xe10 | Digital Input Register with write gate, inverted head number and drive select |

The [An IDE BIOS](pc98-an-experimental.md#ide-bios-bank-3) uses bank 0.
The [BX4 and Xe10 BIOS](pc98-bx4-experimental.md#onboard-ide) selects
both banks. See also the [SASI and SCSI adapters](pc98-storage.md).

## System, memory and DMA

| Port | Machines | Function |
|---|---|---|
| 00F4h | All except VX | DMA speed latch, reset value 04h |
| 0411h/0413h | BX4, Xe10 | Motherboard configuration index and data. Index 00h returns 10h, 50h, 90h, D0h on successive reads. Bit 0 at indices 21h, 81h and B1h gates the floppy controller, primary serial port and calendar interrupt. Index 91h controls the Xe10's second CCU. |
| 045Fh | Ap2, An, BX4, Xe10 | Additional wait for `OUT 5Fh`. Reset value 29h. With bit 0 set, clocks above 20 in bits 7–1 add to the normal I/O delay. |
| 0463h | All | A0000h–BFFFFh RAM window bank, readable on BX4 and Xe10 |
| 0567h | All | Protect-memory registration latch, reset value 00h |
| 0B00h/0B02h | BX4, Xe10 | Board configuration index and data. Index 69h reads 30h with [built-in PCM](pc98-builtin-pcm.md) and 38h otherwise. |
| 98D7h | Ap2, An, BX4, Xe10 | Mouse interrupt enable in bit 0. Bits 4–1 select IRQ3, 5, 6, 9, 10, 12 or 13 for values 0–6. |

## Serial and calendar

| Port | Machines | Function |
|---|---|---|
| 22h | Ap2, An, BX4, Xe10 | µPD4993 extended-mode latch, bit 4. Writes to 20h still reach the calendar. |
| 34h | BX4, Xe10 | CD, DSR and CTS status and signal-change interrupts on IRQ4 |
| 0128h | Ap2, An, BX4, Xe10 | Calendar timer. Bits 1:0 select TP, TP/2, off or TP/4. Bit 7 enables IRQ15. Bit 4 latches each selected tick even with interrupts disabled. Reading or writing the port clears the flag and leaves the divider running. |
| 0130h–0138h | An, BX4, Xe10 | 16-byte FIFOs. Even ports select data, line status, modem status, interrupt identification and FIFO control. Bit 6 of 0136h alternates on reads. |
| 013Ah | BX4, Xe10 | V-FAST baud rate divider |
| 0238h–023Fh | Xe10 | Second CCU, a 16550 on COM4 |
| 0434h | BX4, Xe10 | Bit 6 scales the baud clock by four. Bit 0 disconnects the primary serial interface and withdraws IRQ4. |

See [peripheral interfaces](pc98-common-peripherals.md) for PC-9861K
channel assignments and the mouse and printer PPIs.

## Keyboard commands

Command 9Ch programs the initial delay and repeat rate. Command 95h
accepts a mode byte. In mode 03h the extended keyboard sends right Shift
as 7Dh and the Windows and Application keys as 77h–79h. Other modes use
70h for right Shift and suppress those extra keys. Command 96h returns
FAh A0h 85h.

## Other devices

The [floppy controller](pc98-floppy-controller.md), [Music Generator](pc98-music-generator.md)
and [FM and PCM boards](pc98-additional-sound.md) have separate port maps.
The motherboard profiles do not provide the EMS frame controls at
08E1h–08E9h or the C-bus Plug and Play ports at 0259h, 0A59h and 03FFh.
