# The IBM 5550 series

The IBM 5550 is a personal computer series that IBM marketed in Japan, Korea, Taiwan and China in the 1980s and 1990s, for business use customers. In Japan, it was introduced in 1983 and promoted as "Multistation 5550 (マルチステーション5550)" because it had three roles in one machine: a PC, a word processing machine which was traditionally marketed as a machine different from a PC in Japan, and an IBM-host attached terminal. (from en.wikipedia.org/wiki/IBM_5550)

## Machine

The 86Box currently supports following machines:

* 5551-Axx; 8086, 5" 720 KB diskette, monochrome with 16x16 font. Released in March 1983.
* 5551-Bxx; 8086, 5" 720 KB diskette, monochrome with 24x24 font. Released in March 1983.
* 5551-M1x; 80286, 5" 1.2 MB diskette, monochrome with 24x24 font. Released in October 1988.
  * M12: Two 5" diskette, M18: One 5" diskette and 30 MB hard disk
* 5535-M18; 80286, 3.5" 1.44 MB diskette, monochrome with 16x16 font. Released in September 1987.

IBM 5550's architecture looks like the IBM PC-XT's, but there are differences not only in keyboard and display, but also in IRQ and PIT.

The model A and B shares the same IPL ROM. The model C was shipped later, so probably doesn't.

## System Board Features

The following is a list of the model 5551-M1x systemboard features:

* Intel 80286 CPU operating at 10 MHz
* Panasonic MN12862 peripheral controller chipset for 808x
  * 8284A: clock generator
  * 8254:  three programmable timer/counter
  * 8237A: four-channel DMA controller
  * 8259A: eight-level programmable interrupt controller
* 32 KB 200 ns IPL ROM
* 512 KB 210 ns font ROM (JIS X 0201, JIS X 0208 Level 1, 2 and IBM character set)
* 1 MB 80 ns DRAM for main memory
* 4 KB 45 ns SRAM for code buffer and 256 KB 130ns DRAM for video memory
* CMOS RAM with battery backup
  * Oki MSM5832: Real-time clock
  * Toshiba TC5514APL-2: 1,024 word in nibble static RAM
* Socket for the 80287 coprocessor
* NEC uPD765A floppy drive controller + SED9420C floppy data separator
* 25-pin RS-232C serial port (INS8250AV)
* 36-pin printer port
* DIN-5 keyboard connector
* DIN-8 monochrome monitor connector
* Three 100-pin expansion slots
* Key lock on the front panel
* 'Test' toggle switch and a yellow LED on the rear panel

Most peripheral devices are controlled by proprietary PLC chips. The model 5551-G06 was released early, and has following controller chips.

* NEC uPD8039 micro controller (for keyboard?)
* NEC uPD7261A hard disk controller
* Hitachi HD46505 CRT controller (more popular as Motorola 6845)

## PIC

The IBM 5550 has different IRQ assignments like the 6580 Displaywriter System.

| IRQ | 5550       | Displaywriter                      | PC-XT            |
| --- | ---------- | ---------------------------------- | ---------------- |
| 0   | ?          | Incoming data for printer sharing  | Timer            |
| 1   | Async Comm | Transfer data to commo data link   | Keyboard         |
| 2   | Fixed Disk | Printer and Mag Card data transfer | Reserved         |
| 3   | Keyboard   | Keyboard incoming data             | Async Comm (Sec) |
| 4   | Diskette   | Diskette interrupt                 | Async Comm (Pri) |
| 5   | ?          | Not used                           | Fixed Disk       |
| 6   | Timer      | Software timer                     | Diskette         |
| 7   | Soft Timer | Error on commo data link           | Printer          |

IRQ 0, 2, 4 and 7 are also assigned to the expansion slot. For example, the SDLC/BSC Communication Adapter uses IRQ 0. The ERROR output of the 80287 coprocessor seems not to be used, but there is an empty jumper pin to connect to the ERROR input of the 80286 on the real 5551-M.

## PIT

Unlike the IBM PC, 5550's PIT is clocked at 2.0 MHz. (Source: IBM JX Technical Reference)

| Channel | Usage                       | 
| ------- | --------------------------- | 
| 0       | DMA                         | 
| 1       | System timer                | 
| 2       | Tone generation for speaker | 

## DMA

The IBM 5550 has four DMA channels.

## Memory map

| Start Address | Function                                                  | 
| ------------- | --------------------------------------------------------- | 
| 0             | 256 KB RAM on System Board                                | 
| 40000h        | 128 KB Expansion RAM Card | \                             | 
| 60000h        | 128 KB Expansion RAM Card | 384/768 KB bank-switch memory | 
| 80000h        | 128 KB Expansion RAM Card | /                             | 
| A0000h        | Video RAM (Font 16: 144 KB, Font 24: 256 KB)              | 
| E0000h        | 4 KB Code/Attribute Buffer                                | 
| E8000h        | 512 byte Hard Disk Control Local Memory                   | 
| F0000h        | 32 KB window for Font ROM (option for Model A, B)         | 
| F8000h        | 32 or 16 KB IPL ROM                                       | 

The 384/768 KB bank-switched memory is used for virtual disk driver ($VDISK.SYS), Multi-phrase Kana-Kanji converter ($MKKCVT0.SYS), 3270PC and 5250PC. They were sold as an option adapter for early models. The model 5551-M and P has 384 KB of bank-switched memory on the system board.

For the CJK font ROM, read 'ibm5550-fontcard.md'.

## Memory latency

Score result from the mt55 (https://github.com/akmed772/mt55).

5551-M:

* Seg 0000 - Main memory: 1280
* Seg A000 - Video memory: 310
* Seg E000 - Code buffer: 430
* Seg F000 - Font ROM: 600
* Seg F800 - IPL ROM: 1030

## Diskette

* 3F0h, 3F1h: Control / Status
* 3F2h: Enable FDC ports
* 3F3h: Disable FDC ports
* 3F4h: FDC 765 Control (same with PC-XT)
* 3F5h: FDC 765 Data (same with PC-XT)

~~~
I/O: 
---3F1--- ---3F0---
Out
xxx1 xxxx xxxx xxxx High density select
xxxx dddx xxxx xxxx Drive select (0=Active)
xxxx xxxx 1xxx xxxx -Reset?
xxxx xxxx xxx1 xxxx Force Ready (used in DOS 0:A177h, IPL FD00:A2)

In
xxxx x1xx xxxx xxxx 3.5" HD?
xxxx xx1x xxxx xxxx Disk inserted or int pending (IPL seg019:006C)
~~~

The Force Ready bit is used to detect the drive is present. When a diskette is not inserted, the Ready signal from the drive is inactive so the FDC fails to send any command to the drive. This bit activates the Ready input so the FDC can execute the Recalibrate command whether a diskette is present or not. The method is also used in the NEC PC98.

## Display

For latching video memory and generating video signals, the IBM 5550 uses the HD46505 (also known as the MC6845)—the same component used in the PC-XT. Unlike the XT, the display adapter is factory-installed within the system unit, and no replacement option was available. The adapter lacks a character ROM; instead, the IBM DOS copies character glyphs from a font file on the DOS system disk into the video memory. The video memory can hold up to 1536 glyphs, but the full font file has about 7000 glyphs. If the glyph is not present in the video memory, disk access occurrs everytime the character code is handled by the DOS API. Later models addressed this flaw by adding the font ROM card.

There were several models with varying display capabilities, differing in terms of monochrome/color support and font size (thus the screen resolution). The video memory map is incompatible with the MDA or CGA adapters. The PS/55 display adapter is compatible with the IBM 5550, and some information regarding memory maps and screen formats can be found in the PS/55 model 5550-S/T/V Technical Reference. Yet, most of the registers remain undocumented.

## Keyboard

Although the 5550 employs a keyboard protocol nearly identical to that of the PC-XT, the keyboard layout and scan codes for the 5556 keyboard are entirely different. These scan codes are identical to the scan code set 0x8A used by the PS/55 5576 keyboard, and they are documented in the DOS K3.3 manual and the Technical Reference for the Model 5550/5570-S/T.

The 5556 keyboard must return the valid three byte of ID during the reset sequence. The DOS K3.44 recognizes following keyboards: 

* A5-xx-1x: Type 1, 2 keyboard (standard layout)
* A6-xx-1x: AIUEO RPQ (request price quotation) keyboard
* B1-xx-1x, B2-xx-1x: Type 3, 4 keyboard (1972 JIS layout)
* B5-xx-1x: ? (standard layout)
* AA: XT keyboard? (The IPL accepts it, but the Japanese DOS doesn't)

## Mouse

The IBM 5550 DOS K3.44 comes with a mouse driver for the M1 and P1 keyboards that have a built-in mouse adapter. The mouse adapter for the expansion slot was also available, but it may require the bundled driver. (not confirmed)

## BIOS

While a few functions—such as disk access—may rely on the IPL ROM, the majority of BIOS functions are implemented within `IBMBIO.COM` (part of the IBM DOS). The API is compatible with the XT, with the exception of differences related to hardware such as display modes and keyboards.

## Identification

The Machine ID is stored at F000:FFFBh (FFFFBh).

* E0h: 5551-A, B
* BDh: 5551-M, P
* BEh: 5535-M

~~~
In DOS INIT:
C3h, C5h, BEh -> have 2 diskette drives if no hard drive
Others -> have max 3 diskette drives

if FFFC:Ch == 02 then 3.5 HD drive (Note: No 3.5" DD drive model in the series)
if FFFC:Ch == 01 then 5.25 HC drive
~~~

## Raw I/O port dump from the real 5551-M

~~~
000: 03 FF 03 FF C0 FF 03 FF 04 04 04 04 04 00 00 00
010: 03 FF 03 FF C0 FF 03 FF 00 00 00 00 00 00 00 00
020: 00 A3 00 A3 00 A3 00 A3 00 A3 00 A3 00 A3 00 A3
030: 00 A3 00 A3 00 A3 00 A3 00 A3 00 A3 00 A3 00 A3
040: 02 16 6A FF FF FF FF FF 00 AE 00 FF FF FF FF FF
050: 01 8F B0 FF FF FF FF FF 00 94 00 FF FF FF FF FF
060: 00 F7 FF FF 00 F7 FF FF 00 F7 FF FF 00 F7 FF FF
070: 00 F7 FF FF 00 F7 FF FF 00 F7 FF FF 00 F7 FF FF
080: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
090: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
0A0: 80 00 BD F7 FF FB FF FB 80 00 BD F7 FF FB FF FB
0B0: 80 00 BD F7 FF FB FF FB 80 00 BD F7 FF FB FF FB
0C0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
0D0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
0E0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
0F0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
100: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
110: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
120: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
130: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
140: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
150: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
160: FF FF FF FF FE FF FF FF FF FF FF FF FF FF FF FF
170: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
180: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
190: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
1A0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
1B0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
1C0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
1D0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
1E0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
1F0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
200: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
210: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
220: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
230: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
240: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
250: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
260: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
270: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
280: FF FF FF FF FE FF FA 00 FF FF 80 FF FF FF FF FF
290: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
2A0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
2B0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
2C0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
2D0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
2E0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
2F0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
300: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
310: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
320: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
330: FD FE FF FF FF FF FF FF F0 F0 F0 F2 F0 F0 F4 F0
340: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
350: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
360: FF FF FF FF FF FF FF FF FF FF F0 FF FF FF FF FF
370: FF FF FF FF FF FF FF FF 00 FF FF FF 00 FF FF FF
380: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
390: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
3A0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
3B0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
3C0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
3D0: FF 20 FF FF FF 20 FF FF FF FF 7F FF FF FF 7F FF
3E0: FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
3F0: C7 E9 FF FF 80 80 FF FF 0D 00 01 03 03 60 30 80
~~~

## Sources

Unfortunately, little information is available for the series.

* 5551-G06, Ardent Tool of Capitalism
  https://ardent-tool.com/IBM_5550/5551g06-e.html
* KDOS - Japanese DOS, Ardent Tool of Capitalism
  https://ardent-tool.com/IBM_5550/KDOS.html

It seems IBM Japan published official reference books in 1986, but are still not available in online.

* IBM Multistation 5550/5540 System Unit Technical Reference (N:GA18-2424)
  * Summary, System, File, Display, Additional technical information, Logic diagrams
* IBM Multistation 5550/5540 Peripherals Technical Reference (N:GA18-2412)
  * Keyboard / Mouse, Printer, Async card, SDLC/BSC card, Additional technical information
