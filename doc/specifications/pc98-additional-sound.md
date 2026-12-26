# PC-98 sound boards

## NEC PC-9801-26K and PC-9801-86

The PC-9801-26K reports the selected interrupt through the PSG port A
jumper bits. Drivers use them to choose an interrupt vector. The default
is INT5 (IRQ12).

The PC-9801-86 has a YM2608 and an independent 32 KiB PCM FIFO. The
optional [Chibi-oto memory modification](https://ameblo.jp/framgate/entry-12805172195.html)
adds 256 KiB of ADPCM-B sample RAM. FIFO playback works without it.

| Port | Function |
|---|---|
| A460h | Bit 0 enables the extended OPNA ports and six-channel FM. |
| A468h | Bit 7 starts playback, bit 5 enables FIFO interrupts, bit 4 reports a pending event and bit 3 resets the FIFO on its rising edge. |
| A46Ah | With interrupts disabled, selects the sample format. With interrupts enabled, sets the threshold to `(value + 1) × 128` bytes. |
| A46Ch | PCM sample data |
| A66Eh | Bit 0 mutes the PCM output. |

During playback with interrupts enabled, the FIFO compares the low 15 bits
of the byte count with the threshold minus one. Draining a frame to or
across that value, writing a byte to reach it, or starting playback at
that value can latch a request. Changing the threshold alone does not.
Writing bit 4 low clears the flag. Disabling interrupts drops the PCM
request without clearing the flag. FM can still hold the shared IRQ high.

For example, PMD86 uses F2h at A46Ah for signed 8-bit stereo, fills
512 bytes, enables interrupts and writes 01h to the same port for
256-byte refills. The driver checks both PCM and FM status in its handler.
The OS/2 Warp driver acknowledges PCM with 94h followed by B4h at A468h.
The interrupt line behaviour for this sequence is inferred from the
driver. The Xe10 [MiSTer PC-9821 captures](https://github.com/doublej472/MiSTer_PC9821)
in `docs/probes/` (`XAUTO2-XE10-PCMOVF.TXT` and `XAUTO2-XE10-PCMK.TXT`)
cover the FIFO flag and threshold. The OPNA shared the line during these
measurements.

Other references include [NP2kai board86.c](https://github.com/AZO234/NP2kai/blob/5939e0c6d5985c4c08fc70f289a83290e5d3e6f7/cbus/board86.c),
[pcm86io.c](https://github.com/AZO234/NP2kai/blob/5939e0c6d5985c4c08fc70f289a83290e5d3e6f7/cbus/pcm86io.c),
[MAME's PC-9801-86](https://github.com/mamedev/mame/blob/master/src/devices/bus/pc98_cbus/pc9801_86.cpp)
and the [LemonSpin playback notes](https://lainnet.arcesia.net/blog/2023_05_11_n02.html).

## Speak Board and Spark Board

Speak Board exposes a YM2608 at 188h/18Ah/18Ch/18Eh (or 088h/08Ah/08Ch/08Eh),
with six FM channels active after reset and 256 KiB of ADPCM-B sample RAM.
Spark Board adds a YM3438 at 588h/58Ah/58Ch/58Eh (or 488h/48Ah/48Ch/48Eh).
The Spark status ports read the first chip's timer status. Neither board
decodes the PC-9801-86's A460h control or its separate PCM FIFO ports.

Interrupt settings INT0/INT6/INT41/INT5 select IRQ3/13/10/12 and supply the
same setting on the PSG Port A jumper bits. The first mapped host joystick
supplies active-low directions and two buttons. PSG Port B bit 6 disconnects
its lines. The PC-9801-26K also uses this joystick path.

An optional 16 KiB `sound_spb.rom` maps at C8000h, CC000h, D0000h or D4000h.
The default is CC000h. The ROM can be disabled. The loader
checks `roms/sound/speakboard`, `roms/machines/pc9801` and `roms/speakboard`
under the configured ROM roots. The YM2608 rhythm section uses the existing
`ym2608_adpcm_rom.bin` search paths. Direct FM/SSG/ADPCM-B access works without
a BIOS ROM. Rhythm samples require the rhythm ROM. ROMs are not distributed.

The board routing and reset behavior are cross-checked against the primary
[NP2kai boardspb.c implementation](https://github.com/AZO234/NP2kai/blob/master/cbus/boardspb.c)
and [PSG joystick wiring](https://github.com/AZO234/NP2kai/blob/master/sound/fmboard.c).
