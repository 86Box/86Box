# Speak Board

Speak Board is a PC-98 C-Bus sound card built around a [Yamaha YM2608 OPNA](ym2608.md) with 256 KiB of ADPCM-B sample RAM. It exposes the six-channel synthesizer configuration from reset, a joystick input, a selectable interrupt, and a 16 KiB sound BIOS window. The [Spark Board](sparkboard.md) adds another FM chip to this design.

This page follows source revision `1489f06a74c58a7e3d15dde90370349bb117bd15`. The port and status routing in the implementation follows the NP2kai board model cited in the source. The documentation distinguishes this functional correspondence from direct electrical verification.

## Board resources

| Resource | Current model |
| --- | --- |
| OPNA ports | Default `0188h/018Ah/018Ch/018Eh`, optionally `0088h/008Ah/008Ch/008Eh` |
| OPNA clock | `7,987,200 Hz` |
| ADPCM-B sample RAM | 256 KiB, allocated with the board |
| Interrupt | Default IRQ12, configurable IRQ3, IRQ13, IRQ10, or IRQ12 |
| Sound BIOS | Default `CC000h`, alternatives `C8000h`, `D0000h`, `D4000h`, or disabled |

Speak has no PC-9801-86 PCM FIFO and no `A460h` extended-mode register in this implementation. Software that detects a YM2608 and then assumes the -86 FIFO ports exist is relying on an additional board feature.

## Register and status decode

The host accesses two address/data pairs on even byte addresses. Odd addresses return `FFh` and ignore writes. Both status addresses read the OPNA extended status. This shared routing is visible to detection code and ADPCM upload routines, so it is retained separately from the internal core's native port arrangement.

The wrapper enables extended mode after every chip reset. Guests can access all six FM channels and the upper pair immediately. The board-selected extended configuration is also preserved when the guest writes the OPNA control register through the common wrapper.

## Sample memory and rhythm content

ADPCM-B RAM is writable sample storage attached to the OPNA integration. Driver uploads reach it through the chip's transfer protocol. It is separate from the fixed 8 KiB rhythm sample content loaded for the percussion voices.

The rhythm loader tries the shared Yamaha ROM locations. If it cannot obtain that content, rhythm playback is silent while direct FM and sample-RAM operations remain available. The optional sound BIOS is another independent image, conventionally `sound_spb.rom`. Missing BIOS content leaves direct chip access enabled.

The current reset path resets the synthesizer and re-enables extended mode without freeing and reallocating the ADPCM-B memory. The source regression checks retention of uploaded RAM across this reset. Device destruction releases the RAM. A test of retained bytes does not characterize electrical power-loss retention.

## Joystick and IRQ wiring

Speak exposes one connector when PSG port B bit 6 is clear. With that bit set the low joystick input bits read high. Port A bits 7–6 encode the configured interrupt selection, allowing software to choose a matching interrupt handler.

The primary OPNA drives the selected IRQ. The wrapper tracks its asserted level and deasserts it on reset. The joystick gate differs from both the 26K's connector multiplexer and the -86's `10b` connector selection, so it is implemented in the card wrapper.

## Sources and limits

The [Speak/Spark implementation](../../src/sound/snd_pc98_spb.c), [OPN integration](../../src/sound/snd_pc98_opn.cpp), [board specification](../specifications/pc98-additional-sound.md), and [regression source](../../tests/sound/pc98_sound_test.c) document the implemented behavior. The NP2kai reference is linked in the board source. The existing tests cover register access, memory transfers, IRQ selection, and reset. This documentation work did not reproduce physical pin measurements or a complete original-driver test matrix.
