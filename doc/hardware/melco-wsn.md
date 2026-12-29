# MELCO WSN-A2F and WSN-A4F

The WSN-A2F and WSN-A4F combine a Cirrus Logic CL-GD5434 graphics accelerator with [Yamaha YMF288 OPN3-L](ymf288.md) synthesis and a Crystal CS4231 PCM codec on one PC-98 C-Bus card. The variants provide 2 MiB and 4 MiB of video memory respectively. Their graphics and sound controls share the card's address decoder.

This description follows source revision `1489f06a74c58a7e3d15dde90370349bb117bd15`. The source explicitly records the lack of a complete board manual. The sound decode was reconstructed from MELCO initialization and Windows drivers, PC-98 BSD code, and Windows 95 probes. Graphics decoding also follows the NP2kai implementation cited in the source. Those sources support a functional model while leaving electrical and analogue details open.

## Functional organization

The CL-GD5434 side owns the board registers, framebuffer windows, output selection, and identification values. It passes the current FM-mask, sound-ID, and PCM-enable latches to the sound instance. The YMF288 provides the FM/SSG/rhythm stream at `7,987,200 Hz`. The CS4231 uses a separate WSS-style host block and system-DMA stream.

There is no card sound BIOS in this implementation. Initialization comes from guest software. The 8 KiB rhythm content supplied to the YMF288 is sound sample content, independent of an x86 option ROM.

## Sound ports and shared controls

The board-relative register names in the source omit the WSN address offset of 2. The following table includes both forms where needed.

| Function | Address in this WSN model | Meaning |
| --- | --- | --- |
| YMF288 | `0188h/018Ah/018Ch/018Eh` | Two address/data pairs |
| Sound identification | `A460h` | Board ID and low-two-bit synthesis control |
| FM control | `51E2h` (`51E0h + 2`) | Bit 1 masks the FM interrupt |
| Sound-ID control | `57E3h` (`57E1h + 2`) | Bit 6 enables the ID response, inverted bits 5–4 select its ID bits |
| PCM control | `5BE3h` (`5BE1h + 2`) | Bit 1 enables codec access, bit 3 readback identifies video memory size |
| PCM resource configuration | `0F40h` | IRQ selection in bits 5–3 and DMA encoding in bits 2–0 |
| CS4231 | `0F44h` through `0F47h` | Indexed codec interface |
| Extension latch | `0F48h` | Stored extension value, reset value `A2h` |

The codec signature location at `0F43h` returns `FFh`. The FreeBSD driver used as evidence deliberately skips a normal WSS signature check for this card. Neither MELCO's driver paths nor the reconstructed model use NEC's `0C24h` port decoder to place the codec.

FM uses fixed INT5 / IRQ12, subject to the FM control mask. `A460h` bit 0 selects the extended YMF288 interface and six-channel mode, while bit 1 controls synthesis output enable. PCM configuration is separate. The IRQ encoding table is `unconnected, 3, 5, 10, 12, 6, unconnected, unconnected`, and the DMA table is `unconnected, 0, 1, 3, unconnected, 0, 1, 3`.

`57E3h` bit 6 gates the ID response. When enabled, the value is `40h | (~sound_id & 30h) | low_two_control_bits`. MELCO's initializer uses the resulting -86-compatible or PCM-compatible identity to choose its setup path. When the gate is off, this card contributes `FFh`, allowing another responder on the shared port to determine the read value.

The PCM control's bit 2 is written by drivers but has no separately established effect in the current sound model. Bit 3 belongs to the graphics-memory identity and is reconstructed by the graphics wrapper during a read. It must not be treated as an independently writable codec function.

## Built-in PCM conflicts

When a machine's internal CS4231 already owns the same `0F40h` ports and DMA path, the WSN wrapper omits creation of a second codec. Two emulated consumers on that DMA channel would divide the sample stream. The card's FM and identification responses can remain present, because WAB.VXD probes them even when internal PCM owns the codec range.

This is the current emulator's resource-conflict policy. It does not establish a physical bus arbiter on the WSN card. Selecting built-in sound and selecting the expansion card's PCM are configuration decisions that affect which device the emulator instantiates.

## Graphics register translation

The graphics wrapper maps standard VGA registers onto widely spaced C-Bus ports. VGA `3C0h` through `3CFh` become `40E2h` through `4FE2h`, in steps of `0100h`. Color CRTC index/data/status become `54E2h`, `55E2h`, and `5AE2h`. Monochrome CRTC access uses `58E2h` and `59E2h`.

A 16-bit host write to an index port must reach the chip as a combined index/data access. MELCO's Windows 95 driver uses word writes even though the byte data port is `0100h` above its index port. Splitting the operation into adjacent C-Bus byte addresses would discard the data byte. The wrapper therefore translates a word to the corresponding standard VGA index/data pair before dispatch.

## Framebuffer windows and output selection

Memory visibility requires board setup `46E8h` bit 3 and the VGA miscellaneous-output memory-enable bit. Native PC-98 graphics mode also affects which windows can coexist.

| Window | Current behavior |
| --- | --- |
| `E0000h–E7FFFh`, mirrored at `FE0000h` | 32 KiB banked access, disabled when native 16- or 256-color graphics occupies the conflicting region |
| `F00000h–F0FFFFh` | 64 KiB banked window opened by the board window control or a selected sequencer mapping |
| `F10000h–F1FFFFh` | VGA register access at the lower offsets and BitBLT registers at `F18000h`, disabled in native 256-color mode |

The board's output-selection latch is separate from memory enable. Its reset control readback follows the referenced emulator behavior while output remains unselected until the driver writes the control register. A successful framebuffer write consequently does not prove that the board's video output has been selected for display.

## Identification and evidence limits

Windows 95 combines several observations to distinguish these cards, including CL-GD5434 identity, a board signature, the memory-size bit, and whether `A460h` follows the sound-ID control. The source records composite signatures `0CAAh` for A2F and `0CABh` for A4F. A single sound-ID value therefore cannot identify the whole combination card reliably.

The [graphics and shared-control source](../../src/video/vid_cl54xx.c), [WSN sound source](../../src/sound/snd_pc98_wsn.c), [codec engine](../../src/sound/snd_ad1848.c), and [sound regression](../../tests/sound/pc98_sound_test.c) define the current implementation. Original driver names and reference URLs are retained in the source comments. This documentation update did not repeat a full MELCO Windows installation, capture physical C-Bus cycles, or measure the card's analogue output.
