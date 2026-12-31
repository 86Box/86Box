# Spark Board

Spark Board extends [Speak Board](speakboard.md) with a [Yamaha YM3438](ym3438.md) alongside the primary [YM2608 OPNA](ym2608.md). The primary chip supplies six FM channels, SSG, rhythm, and access to 256 KiB ADPCM-B RAM. The second chip adds six FM channels and its own direct-DAC programming interface.

The implementation described here is source revision `1489f06a74c58a7e3d15dde90370349bb117bd15`. Its shared status routing follows the NP2kai board model identified in the source and remains distinct from an independently measured board netlist.

## Address and resource map

| Block | Default address group | Alternative group |
| --- | --- | --- |
| YM2608 primary | `0188h/018Ah/018Ch/018Eh` | `0088h/008Ah/008Ch/008Eh` |
| YM3438 secondary | `0588h/058Ah/058Ch/058Eh` | `0488h/048Ah/048Ch/048Eh` |

The second group is always primary base + `0400h`. Both chips use the `7,987,200 Hz` source constant. Interrupt, sound BIOS, sample RAM, and joystick configuration are shared with the Speak wrapper. The default IRQ is 12 and the default 16 KiB sound BIOS window begins at `CC000h`.

## Shared status and independent data paths

Writes in the primary group reach the YM2608, while writes in the second group reach the YM3438. Data reads also follow the selected instance. Status reads through the second group are redirected to the primary chip's timer status. The upper status address further masks that status to the low two bits.

The extra chip is created without a board IRQ callback. It therefore contributes sound without introducing a second selectable C-Bus interrupt source in the current model. A secondary status read is consequently an observation of the card's shared wiring, not a reliable read of that chip's private timer state.

The YM3438 has no SSG parallel ports or OPNA ADPCM-B memory. Joystick selection and ADPCM uploads continue through the primary chip. Spark also has no -86 FIFO data port or `A460h` mode latch in this implementation.

## Reset and audio combination

Reset initializes both synthesizers, enables the primary OPNA extended configuration, clears the primary selected-register latch, and deasserts the board IRQ. The common YM3438 reset path additionally clears DAC enable and initializes DAC data to `80h`.

Both chips advance against the same board sound-stream position. The mixing callback first generates the primary output and then adds the secondary output to the same left/right buffer. Preserving that common time reference prevents one synthesizer's register writes from moving its sound independently of the other.

The primary ADPCM-B memory allocation survives this reset path. The eight-kilobyte rhythm content and optional sound BIOS are loaded independently. Missing rhythm content silences the associated percussion path, while a missing BIOS affects BIOS calls. Neither absence removes direct FM register access.

## Evidence and remaining limits

See the [board implementation](../../src/sound/snd_pc98_spb.c), [OPN wrapper](../../src/sound/snd_pc98_opn.cpp), [board specification](../specifications/pc98-additional-sound.md), and [sound regression](../../tests/sound/pc98_sound_test.c). Existing regression checks exercise dual-chip operation and reset of the secondary DAC. They do not establish a complete analogue transfer function, hardware noise characteristics, or a newly executed original-driver compatibility result.
