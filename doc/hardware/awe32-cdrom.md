# Early non-PnP AWE32 proprietary CD interfaces

Early non-PnP AWE32 boards combine Sound Blaster 16-compatible audio, the EMU8000 synthesizer, sample ROM or RAM, and one proprietary CD interface. The interface choice is a board configuration option. It is not a universal property of the AWE32 name.

## Supported early options

The supported early family exposes Creative/MKE, Sony, and Mitsumi choices. The old Philips/LMSI option is disabled for this board family because it does not match the tested early non-PnP resource layout. CT3900 is a later non-PnP combination with IDE and Creative/MKE, and should be described separately from the three-interface early layout.

| Interface | Typical resource rule in the model |
| --- | --- |
| Creative/MKE | Sound Blaster base-relative connector |
| Sony | Sound Blaster base-relative connector with a different protocol |
| Mitsumi | `310h`, IRQ 10, DMA 5 |

The protocol selection changes command framing, status interpretation, and media operations. It is not safe to expose all protocol handlers simultaneously. Ownership is tied to the sound-card instance so two configured boards do not accidentally share the same CD bus state.

## Audio and EMU8000 remain separate

The Sound Blaster DSP, mixer, OPL3, and proprietary CD path form one board group. The EMU8000 and its sample memory form another. A CD transfer does not become an EMU8000 sample upload, and an EMU8000 reset does not reset the CD protocol state. This separation is important when a DOS driver probes the card in several stages.

## Source and limits

The board selection and CD ownership are represented in [`src/sound/snd_sb.c`](../../src/sound/snd_sb.c) and the CD device modules. The current upstream tree models the supported protocol and resource combinations. It does not prove that every early AWE32 PCB exposes the same connector, and it does not include a complete electrical schematic for the CD bus, analogue audio mixing, or every EMU8000 memory population.

## Related pages

Use [`ct2720.md`](ct2720.md) for the PC-98 C-Bus Sound Blaster variant and [`sb16-scsi.md`](sb16-scsi.md) for the CT1770/CT1779 SCSI combination. The chip-level DSP evidence is in [`ct1741.md`](ct1741.md) and [`ct1748-csp.md`](ct1748-csp.md).