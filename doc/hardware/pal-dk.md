# PAL-D/K tuning and the Chinese DS channel table

PAL describes a color-encoding system. The D/K RF system additionally specifies parameters such as channel bandwidth and sound-carrier spacing. A channel table gives a channel name its picture-carrier frequency. A tuner converts the driver's PLL programming into a selected RF frequency. These pieces must agree for a virtual station to be selected correctly.

The implementation described here is from upstream revision `1489f06a74c58a7e3d15dde90370349bb117bd15`. Its Voodoo3-specific D/K rule comes from earlier AmigaSport 3.0 `3dfxV3TV` WDM driver observations. Those observations were not repeated for this documentation change.

## System parameters

| Parameter | D/K path |
| --- | --- |
| RF channel bandwidth | 8 MHz |
| Sound offset from picture carrier | 6.5 MHz |
| Sound modulation | FM |
| FI1216 picture IF used for this driver path | 40.125 MHz |
| Divisor step in the observed programming | 62.5 kHz |

The sound offset and the tuner picture IF describe different stages. The former separates the transmitted picture and sound carriers. The latter is the frequency to which the tuner translates the picture carrier internally.

The FI1216 B/G/H path retains its European IF behavior. The `40.125 MHz` selection applies to the modeled FI1216 D/K combination. It should not be propagated to every Philips tuner or every regional standard.

## Divisor calculation

For the recorded driver programming, the divisor is calculated from the picture frequency and IF using the following units.

```text
N = (picture_carrier_MHz + picture_IF_MHz) / 0.0625
picture_carrier_MHz = N * 0.0625 - picture_IF_MHz
```

The driver's quantization determines the final integer for frequencies that do not fall exactly on the chosen step. The current tuner code also recognizes a control-dependent `31.25 kHz` step. The two examples below use the observed `62.5 kHz` setting.

| Windows XP China-table observation | Picture frequency | Calculation | Divisor |
| --- | --- | --- | --- |
| DS-1 as saved by the driver | 49.5 MHz | `(49.5 + 40.125) / 0.0625 = 1434` | `059Ah` |
| DS-13 | 471.25 MHz | `(471.25 + 40.125) / 0.0625 = 8182` | `1FF6h` |

These values exercise low VHF and UHF. They jointly check the step size, IF selection, and frequency units. Using `38.9 MHz` to interpret these same writes introduces a fixed tuning error. Merely adding DS channel names leaves that mismatch unresolved.

The DS-1 value above records what the tested driver saved. It should retain that provenance when comparing it with published channel tables that use different labels, nominal values, or offsets.

## Station selection and audio

The virtual tuner chooses a compatible station near the frequency implied by its PLL and band programming. The station provides input frames and a television-sound source to the board's consumers. A regional-system mismatch can therefore affect selection even when a supplied frame is otherwise valid PAL video.

On the [Voodoo3 3500 TV](voodoo3-3500tv.md), FI1216 handles tuning, the decoder handles video, and MSP3405D handles sound before the sound card's line input. The `6.5 MHz` D/K sound rule does not imply that decoded audio bypasses either the sound processor or the sound-card mixer.

## Sources and limits

The [tuner implementation](../../src/video/vid_philips_tuner.c) contains the IF exception, PLL step, supported systems, and driver-observation comments. The [station implementation](../../src/video/vid_tv_station.c) and [station interface](../../src/include/86box/tv_station.h) supply the input side.

This is a functional model of register programming, station identity, video source, and audio source. It does not establish analogue selectivity, real antenna performance, RF noise, multipath, or the electrical settling time of a physical tuner. Regressions should independently check the selected station, decoder system state, picture, and sound.
