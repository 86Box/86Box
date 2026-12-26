# PC-98 peripheral interfaces

The native mouse and printer use the motherboard's existing 8255 ports.
The standalone MIDI option selects a C-BUS MPU-401 on PC-98 machines. None
of these interfaces installs an IBM PC peripheral decoder on a PC-98.

| Interface | Guest programming | Host connection |
| --- | --- | --- |
| Mouse | 7FD9h data, 7FDBh machine inputs, 7FDDh control, 7FDFh 8255 mode/BSR, BFDBh interrupt divider | Select **NEC PC-9872 mouse**. Relative capture and fullscreen input feed two buttons and eight-bit movement counters |
| Printer | 40h data, 42h system/active-low BUSY inputs, 44h control, 46h 8255 mode/BSR | Enable LPT1 and select an existing printer or character backend in Ports |
| Roland MPU-PC98 | E0D0h data and E0D2h command/status by default | Enable **Standalone MPU-401** and select MIDI input/output in Sound |

## Mouse

Mouse control multiplexes the X/Y low/high nibbles. A rising latch edge
captures both counters and clears the live counters. Subsequent movement
continues separately while the guest reads its snapshot. The mouse clock
runs at 120, 60, 30 or 15 Hz even without movement. It defaults to IRQ13.
[Port 98D7h](pc98-io-ports.md#system-memory-and-dma) selects the interrupt
on the Ap2, An, BX4 and Xe10. The existing DIP/CPU-mode inputs
remain available on the other PPI pins. The wiring is cross-checked against
[MAME's native PC-98 implementation](https://github.com/mamedev/mame/blob/master/src/mame/nec/pc9801.cpp).

The mouse inhibit bit prevents future pulses. Interrupts already latched
by the PIC remain pending. The [PC-9801-55L BIOS](pc98-storage.md#interrupt-sharing)
can mask IRQ13 if it shares that line with the mouse clock.

## Printer

The printer backend receives data and the active-low PC7 strobe. System
PC6 masks that strobe. Host BUSY feeds the PPI input without replacing its
clock-family and DIP-switch bits. The backend is initialized without AT
378h/278h/3BCh decoding. The native printer has one guest-visible port.
The backend's existing output-file, pipe and emulated-printer connections
handle the output.

The IEEE 1284 interface at 0140h–014Eh on the Ap2, An, BX4 and Xe10
shares LPT1 with the native printer. The Ap2 lacks ECP mode according to
*Undocumented 9801/9821*, `io_prn.txt`.

## MIDI

The MIDI interface uses the existing intelligent MPU-401 protocol engine,
including UART mode and MIDI input. Its two registers are on the even byte
lane, and the odd ports do not decode. Jumper choices cover C0D0h through
FCD0h in 400h increments and IRQ3/5/6/12 (INT0/1/2/5). Defaults are E0D0h
and IRQ6. Reset clears queued input, pending commands and timers. Close
removes handlers and MIDI input registration. Port and IRQ choices follow
[NP2kai's MPU-98 implementation](https://github.com/AZO234/NP2kai/blob/master/cbus/mpu98ii.c).

## Serial ports

COM1 uses the native 8251 at 30h/32h, clocked by PIT channel 2. Selecting
the PC-9861K under **Serial Board** installs two additional 8251 channels
on COM2 and COM3. Both channels decode even if a port has no device
attached. Windows 95 probes one channel and reads the other's IRQ jumper
at 0B2h. The board configuration sets the interrupt and bit rate for
each channel.

On the Xe10, COM4 is the second CCU, a 16550 at 238h–23Fh on INT1.
Motherboard register 91h bit 0 controls its decoder.

## System speaker

PIT channel 1 drives the speaker through BUZ, the active-low bit 3 of
system PPI port C. Writing 06h or 07h to the bit set/reset register at
37h enables or disables the signal. Writes to 35h also update BUZ.
PIT ports 73h and 77h have mirrors at 3FDBh and 3FDFh. On the VX,
a mode 3 count of 998 at 1.9968 MHz produces about 2 kHz.

See the [PC-9800 Technical Data Book, Hardware (1993), p. 124](https://vtda.org/docs/computing/NEC/PC-9800TechnicalDataBookHARDWARE%2BOCR_1993.pdf)
for the two clock families and the [PC-9801 Programmer's Bible](https://pc98.ne.jp/devdocs/pc-9801programmersbible.pdf)
for BUZ and the 8255 controls.
