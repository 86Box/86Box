# PC-98 built-in PCM sound (PC-9801BX4 / PC-9821Xe10)

`pc98_pcm_internal` (`src/sound/snd_pc98_pcm.c`) is the onboard sound of the
`pc9801bx4` and `pc9821xe10` machines. It is the built-in Windows Sound System
style codec that these boards' firmware calls "Sound" (サウンド) in SETUP,
together with its interrupt channel and the microphone volume. It is a
Crystal CS4231 behind a small NEC port decoder; it has no FM part. The
PC-9801-86 or another C-BUS FM board is a separate card.

The device is the machines' `snd_device`, so it is fitted when the sound
card is set to the machine's internal sound. Both machines are in every
build.

## Port decoder

NEC's decoder places the codec's register blocks. The firmware programs it
through three ports, which are always decoded:

| Port | Read | Write |
|---|---|---|
| 0C24h | control value with bits 4-2 set | control: bits 3-0 select an address slot; bits 6-5 both set let 0C2Bh/0C2Dh write the slot; bit 7 enables the decoder |
| 0C2Bh | selected slot's address, low byte | the same, when bits 6-5 of 0C24h are set |
| 0C2Dh | selected slot's address, high byte | the same, when bits 6-5 of 0C24h are set |

Three slots are used; the others are stored only:

| Slot | Power-on address | Block |
|---|---|---|
| 0 | 0F40h | the codec (8 ports) |
| 1 | A460h | the sound ID (1 port) |
| 2 | 0F48h | the codec's second register block (1 port) |

A changed slot address moves that block's I/O handlers. While 0C24h bit 7 is
clear the three blocks do not answer: reads give FFh and writes are ignored.

## Codec block (slot 0, 0F40h)

| Offset | Register |
|---|---|
| +0 | configuration, reads back as written (bits 5-0) |
| +1, +2 | float (FFh) |
| +3 | a register the firmware writes (04h); read back |
| +4 | CS4231 index address (R0) |
| +5 | CS4231 indexed data |
| +6 | CS4231 status |
| +7 | CS4231 PIO data |

Offsets +4..+7 are 86Box's CS4231 (`snd_ad1848.c`, `AD1848_TYPE_CS4231`),
with its mode 2 registers, timer, capture and playback. The configuration
register picks the interrupt and the DMA channel:

| +0 bits 5-3 | Interrupt | | +0 bits 2-0 | DMA channel |
|---|---|---|---|---|
| 000b | none | | 000b, 100b | none |
| 001b | INT0 (IRQ 3) | | 001b, 101b | 0 |
| 010b | INT1 (IRQ 5) | | 010b, 110b | 1 |
| 011b | INT41 (IRQ 10) | | 011b, 111b | 3 |
| 100b | INT5 (IRQ 12) | | | |

These are SETUP's four choices for the sound interrupt channel. NP2kai's table
gives INT1 as IRQ 6, which its own reset code (IRQ 5 -> 010b) and NEC's INT1 =
IRQ 5 contradict, so IRQ 5 is used. With no interrupt selected the codec's
line is parked on IRQ 15, which the PC-98 leaves masked, so an enabled codec
interrupt cannot reach IRQ 0 (the timer); with no DMA channel the codec is
given the cascade channel 4, which never has data.

Slot 2 (0F48h) reads A2h and stores what is written (the firmware writes
02h). Slot 1 (A460h) reads 73h, or the last value written there (the firmware
writes 73h).

## Power-on state

0C24h = 00h (decoder off), slots at 0F40h/A460h/0F48h, configuration 00h (no
interrupt, no DMA), +3 = 00h, sound ID 73h, and the CS4231 at its reset
values. A hard reset returns the decoder and these registers to this state;
the CS4231's own registers keep their values, and the firmware reprograms
the ones it uses.

## What the firmware does

The ITF's sound POST (F800:293B-2A71 in logical bank 4) runs on every cold
start:

1. 0C24h <- 41h, then reads A460h.
2. The decoder table at F800:2A8D: 0C24h <- E2h, 0C2Bh <- 48h, 0C2Dh <- 0Fh
   (slot 2 = 0F48h); 0C24h <- E1h with A460h (slot 1); 0C24h <- E0h with
   0F40h (slot 0); then 0F43h <- 04h. The decoder is enabled from here on.
3. With the setting "used" (record row 4 bit 1 clear), the interrupt channel
   from the configuration record (row 13h bits 5-4) goes to 0F40h as
   08h * (n + 1); with "not used", 0F40h <- 00h.
4. 0F48h <- 02h; waits for the codec's INIT bit at 0F44h to clear; sets mode 2
   (I12 <- C0h); reads the version register I25 through 0F44h/0F45h.
5. If the low three bits of I25 are 0 (a CS4231), with "used" it writes
   A460h <- 73h and leaves 0C24h at C2h/C1h/C0h; with "not used" it leaves
   0C24h at 42h/41h/40h, which turns the decoder off. Otherwise it gives up.

SETUP writes the microphone volume to codec registers 4/5 (table at logical
bank 3 6227h: 88h = mute, then 12h down to 04h) and stores the three items in
the configuration record in the CG backup RAM and the software DIP switches.

## Measured against a real PC-9821Xe10

The [MiSTer PC-9821 core](https://github.com/doublej472/MiSTer_PC9821)
captured the machine with the setting "used" (`docs/bios-setup.md`, "The
built-in sound"; `docs/probes/XE10CFG-XE10-CFGSND.TXT`):

| | Real Xe10 | 86Box after POST, factory settings |
|---|---|---|
| 0F40h-0F48h | 20 FF FF 04 13 08 CC 7F A2 | 20 FF FF 04 13 08 CC FF A2 |
| A460h | 73h | 73h |
| 0C24h | DCh | DCh |

Only the PIO capture register (0F47h) differs. With the setting "not used"
the machine reads 0C24h = 5Ch, 0C2Bh/0C2Dh = 40h/0Fh and 0F40h-0F4Fh float,
which is what the decoder model gives for 0C24h = 40h. The codec answers with
the PC-9801-86 board removed too (`XE10CFG-XE10-CFGSNX.TXT`), so it is the
board's own.

## Limits

* With the built-in sound on, the real Xe10 takes A460h over from a fitted
  PC-9801-86 board and the board's OPNA reads FFh at 188h–18Eh. This is
  modelled as the board's own OPNA mask: the POST's 73h write to A460h also
  reaches the board, and bit 1 cuts its OPNA ports off until software clears
  it. Bit 1 was not captured on its own with 188h read back, so that the bit
  is the cause is inferred from the capture, the undocumented I/O list
  (`io_sound.txt`) and period software. The chip's timers and interrupt are
  assumed to run on while it is cut off; its output was measured to.
* 0B00h/0B02h, the board configuration index/data pair whose index 5Ch bit 7
  the POST writes unless INT5 is chosen, is plain storage on the motherboard:
  that bit has no modelled effect, and nothing in the firmware reads it back.
  Index 69h reads 30h while the built-in sound is fitted and 38h otherwise.
* The CS4231's PIO capture register reads FFh where the machine read 7Fh.
* The codec's audio paths are 86Box's generic CS4231. No PC-98 driver has
  been run against it yet; playback and capture through the Windows 95 or
  DOS drivers are unverified.

## Verification

* After a cold start of each machine with factory settings, the registers
  read as in the table above.
* Programming the CS4231 timer (I20/I21 = 0020h, I10 bit 1, I16 bit 6) sets
  the status INT bit (0F46h = CDh) and raises slave PIC IR4, IRQ 12 = INT5,
  the line the POST selected.
* The machines' POST, SETUP (HELP at power-on) and disk boots are unchanged
  with the device fitted.
* The standalone PC-98 sound tests (`tests/sound/pc98`) build this device
  with the CS4231 calls stubbed and check the decoder's enable bit, moving the
  ID slot, the interrupt and DMA routing, and a PC-9801-86 board's A460h with
  the decoder on (FFh, so the bus reads 73h) and off (the board's own 4xh ID).
  They also check that the POST's 73h write cuts the board's OPNA off, and
  that clearing A460h bit 1 brings it back with the decoder still on.

## References

* NP2kai, [`cbus/cs4231io.c`](https://github.com/AZO234/NP2kai/blob/master/cbus/cs4231io.c)
  (`csctrl_oc24`/`oc2b`/`oc2d`, the decoder slots, the 0F40h interrupt and DMA
  fields; its "Mate-X PCM").
* [MiSTer PC-9821 core](https://github.com/doublej472/MiSTer_PC9821),
  `docs/bios-setup.md` ("The built-in sound", the SETUP items) and its Xe10
  captures in `docs/probes/`.
* The BX4/Xe10 firmware's own POST and SETUP code, as cited above
  (`doc/specifications/pc98-bx4-experimental.md`).
* Cirrus Logic, CS4231A data sheet (register I25, mode 2, the timer).
