# 3dfx Voodoo3 3500 TV

The Voodoo3 3500 TV combines a graphics processor with a television input and sound-processing chain. VGA or 3D output, RF tuning, decoded video, captured frames, and television audio have separate programming and data paths. The PAL firmware correction must be understood in that board-level context.

This description follows upstream revision `1489f06a74c58a7e3d15dde90370349bb117bd15`. The current selectable peripheral combinations describe emulator configurations. Assigning each combination to a particular physical PCB revision still requires photographs, parts identification, or measurements for that revision.

## Functional connections

```text
host driver -> Voodoo GPIO / I2C -> tuner, video decoder, sound processor
RF channel  -> tuner -> video decoder -> VMI -> display / capture path
                   -> sound IF -> MSP3405D -> sound-card line input
```

| Component or interface | Role in the current model |
| --- | --- |
| Voodoo3 graphics engine | VGA, 2D/3D, display memory, and the video-input consumer |
| VMI | Transfers and schedules decoded video input for the graphics/capture path |
| Philips FI1216 | Tuner selected for the 3500 TV PAL firmware option |
| Philips FM1236 | Television and FM-radio tuner selected for the NTSC and 3500 SE options |
| VPX3225D | Video decoder and input status in the default television configuration |
| MSP3405D | Television/FM sound processing and output to sound-card line input |
| SAA7114 and BT869 | Alternative decoder/encoder configuration offered by the model |

The monitor DDC bus is separate from the peripheral control bus. Both are created from Voodoo GPIO state, but probing monitor information and programming a television tuner address different devices.

## I2C addressing

The tuner is registered at seven-bit address `60h`. The driver places `C0h` on the wire for a write and `C1h` for a read. These values refer to the same device, with the low wire bit selecting transfer direction.

A tuning write supplies a PLL divisor, control information, and band/output selection. A read returns lock or signal-related state supported by the tuner model. The selected station then supplies the video and sound source. The [PAL-D/K explanation](pal-dk.md) works through the divisor and intermediate-frequency values used by the Chinese channel table.

## PAL identity in the option ROM

The PAL configuration uses `V3_3500_AGP_SD_2.15.07_PAL_3500TV-SI.rom`. Its PAL-identifying value is `0061h`. The older file commonly called `35k05p.rom` is a community-edited 2.15.05 image that retains the NTSC value `0060h`.

The driver can use this identity when selecting regional behavior. The filename's PAL implication is insufficient if the bytes still identify the NTSC board. Commit `d7412896f46b` corrects the selected firmware identity in the existing device model.

The ROM change leaves the graphics engine, serial bus implementation, tuner, decoder, and audio processing as independently testable components. A visible VGA desktop establishes considerably less than correct television reception.

## Video path and decoder selection

The default TV path creates the VPX3225D state and its I2C interface, the VMI control logic, an input consumer, and a polling timer. The input consumer is the connection to the emulator's video source. Decoder programming and status determine how the driver interacts with that source.

Selecting the alternative video decoder creates SAA7114 and BT869 devices and connects SAA7114 to the source and tuner. BT869 serves an encoder role. Its presence should not be used to infer that it performs RF tuning or decodes incoming PAL by itself.

Capture correctness depends on the selected input, frame timing, pixel transfer, destination state, and interrupt/control behavior. A successful I2C device probe checks only the first portion of that path.

## Television and FM audio

The default path attaches MSP3405D to the control bus and provides the tuned television station as its video-associated audio source. Where FM1236 supplies FM radio, its radio source is attached separately. The FI1216 selection does not imply the FM-radio capability of FM1236.

The modeled board audio output corresponds to the MSP SCART1 output connected to the sound card's line input. The final sound therefore depends on the TV processor's routing and mute state as well as the sound card's line-input and mixer state. Silent television can arise downstream of correct tuning and video.

## Sources and verification boundaries

The [board implementation](../../src/video/vid_voodoo_banshee.c) shows ROM selection, bus construction, VMI setup, and peripheral connections. The [Philips tuner](../../src/video/vid_philips_tuner.c), [VPX3225D](../../src/video/vid_vpx3225d.c), [VPX serial interface](../../src/video/vid_vpx3225d_i2c.c), [MSP3405D](../../src/video/vid_msp3405d.c), and [MSP serial interface](../../src/video/vid_msp3405d_i2c.c) explain the individual device models.

A useful PAL regression records the ROM identity first, then checks serial writes, channel selection, decoder status, captured frames, and audio at line input. DS-1 and DS-13 exercise different RF bands and the D/K IF rule. This documentation change did not rerun the television guest or claim analogue RF filtering, noise, multipath, or measured PLL lock waveforms.
