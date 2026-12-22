# CT1741 register and MPU observations

These observations were collected on a Creative CT3990 with original DSP
4.13 firmware, on 2026-12-21/22. They describe the measured ASIC interface;
they do not replace the original firmware command parser. Other DSP versions
are exercised with their own unchanged ROMs, rather than patched to return
the 4.13 command behavior.

The machine-readable reference is
[`ct3990-dsp-register-reference.json`](ct3990-dsp-register-reference.json).
Each successful group contains the exact C probe, its SHA-256 and the captured
values. Register access uses original DSP commands 0Eh/0Fh. Driver parameters,
PnP resources and saved mixer bytes were verified restored after each group.

## Readback and warm reset

| XDATA | Measured behavior | Scope |
| --- | --- | --- |
| 05h | `(written & 7) | F8h` | All 256 values; two reads per value |
| 0Eh | `(written & 7) | F8h` | All 256 DAC FIFO control values |
| 16h | `(written & 7) | F8h` | All 256 ADC FIFO control values |
| 06h/07h | High nibble Fh; idle F0h | Idle, masked-DMA capture and bounded DMA snapshots |
| 09h | Stored sample-clock divisor | Idle F8h; MIDI warm reset retains programmed 7Ch |

On 4.13, DFh clears register-05 bit 1 and DEh sets it. Speaker commands
D1h/D3h do not change it. The firmware is responsible for these operations:
4.04/4.05/4.11/4.12 manipulate bit 0, while 4.16 DEh sets bits 0/1 and DFh
clears bit 1. These differences are retained by executing the respective ROMs.

Entering DSP MIDI UART mode with 34h and resetting the DSP takes a firmware
warm-boot path. Across all eight low-bit patterns, native 4.13 preserves
register 09h=7Ch and returns `F8h | pattern | 2` from 05h. A second reset takes
cold boot and reprograms 09h to F8h. The ASIC model retains the divisor and
05h latch through MCU reset; the ROM decides what to write afterward.

## MPU latches

The native `mpu-sequence`, `mpu-alias` and `mpu-latches` groups establish:

* XDATA 02h reads 3Fh in its low six bits. Bit 7 indicates an empty host output
  latch; bit 6 indicates a pending host input byte.
* Writing XDATA 02h replaces the host output byte even when unread data is
  already pending. Posting 5Ah followed by A5h returns A5h in UART mode.
* In command mode, host data reads return FEh regardless of the posted byte.
  In UART mode, they return the last posted byte, including repeated empty reads.
* FFh sent while leaving UART mode clears the readable-data flag. A raw data
  read still returns FEh. A second FFh, already in command mode, advertises
  the FEh acknowledgement normally. This held at delays from 0 to 10000 us.
* The original firmware supplies the 3Fh UART-entry acknowledgement through
  XDATA 02h. It must not be synthesized immediately by a separate HLE UART.
* Reading XDATA 01h or resetting the DSP does not consume a pending MPU output
  byte in the measured sequences.

Linux's
[`snd_mpu401_uart_cmd`](https://github.com/torvalds/linux/blob/v4.9/sound/drivers/mpu401/mpu401_uart.c)
also accepts a direct FEh data read after its normal ready-status polling
expires. That driver fallback is consistent with the native reset observation;
it is not used to fabricate the measured register values.

## FIFO observations and limits

Clock-stopped ADC FIFO reset reads 17h=3Eh. Slow fill observations include
7Eh, BCh, FCh and FDh. FIFO reset returns it to 3Eh. These values do not yet
establish the meaning or thresholds of every flag.

Two bounded DMA groups keep an ALSA capture handle open so the kernel owns
and pins a valid DMA-5 buffer throughout each test. The probe never writes
a DMA address or page. The
[`Linux SB16 prepare path`](https://github.com/torvalds/linux/blob/v4.9/sound/isa/sb/sb16_main.c)
programs that buffer; single-mode counts use the definitions in
[`arch/x86/include/asm/dma.h`](https://github.com/torvalds/linux/blob/v4.9/arch/x86/include/asm/dma.h).
The channel is masked before the buffer is released. No captured sample
contents are exported.

The 52-case group covers mono/stereo, FIFO enabled/disabled and requested
lengths 1, 2, 3, 4, 7, 8, 15, 16, 17, 31, 32, 33 and 128 words. With 09h
stopped, every case advances DMA by exactly one word. Thus this setup cannot
measure FIFO depth by draining it. It is evidence of a clock/handshake limit,
not evidence that the FIFO stores one word. FIFO-enabled cases read FDh
before the word and BDh afterward; FIFO-disabled cases read FCh then BCh.
06h/07h remain F0h in these snapshots.

Further probes below establish the stable ADC FIFO states. Exact transient
clock-domain handshakes, the complete 0Fh flag map and 07h phase semantics
remain outside this validation.

An earlier 8-bit FIFO observation ended with probe exit 5; it is excluded
from the successful fixture. The first variable-length DMA attempt stopped
at its initial-count guard because a prepare interval had already moved DMA;
its partial transcript is also excluded. The successful version records the
current address and validates that the remaining pinned buffer is sufficient.
All of these attempts restored the driver, resources and mixer.

## Controlled ADC drain and exact DMA lengths

The subsequent `fifo-dma-clock` probe keeps 09h running at divisor 1 and tests
16h bit 1 separately. With FIFO enabled and bit 1 set, both mono and stereo
drain exactly 17 channel samples before becoming empty. In bypass mode, that
bit does not stop new acquisition. Merely toggling DMA pause does not make a
clock-stopped FIFO continue draining.

The word-DMA `fifo-dma-depth` and byte-DMA `fifo-dma-byte-reserved` groups each
test 13 requested lengths in mono and stereo. Their results agree exactly:

| Successful DMA units after a full FIFO | Stable 17h after the drain |
| --- | --- |
| 1 through 15 | 7Ch |
| 16 | 7Eh |
| 17 | 3Eh |
| Requests larger than 17 | Stop at 17; 17h remains 3Eh |

The byte test reserves the unused 16-bit PCM direction with an open,
non-started handle, so the Linux v4.9 driver selects its documented 8-bit DMA
capture path. Its first unreserved attempt was rejected by ALSA's format
selection before any probe DMA; that failed attempt is excluded.

The model now stores channel samples rather than stereo frames in the ADC
queue. It represents the 17 readable samples as a 16-entry queue and output
latch, preserves channel order under backpressure, and permits the existing
output to be consumed when the sample clock is stopped. It models the measured
input hold and stable ready/empty/full flags. Conversion to the selected
signedness/width occurs at the DMA bus, with a separate current-channel bypass
path. Its prefetch timing is not a cycle-accurate characterization of the
physical ASIC's clock crossings.

The `fifo-raw` and `fifo-repeat` groups also record that direct 1Bh reads and
16h=4 writes do not clear a full FIFO in the tested sequences. The model no
longer clears the ADC queue merely on the transition to bypass. The measured
16h=1 then 0 reset sequence still clears it.

Native single-cycle capture and muted playback additionally test lengths
1, 2, 3, 5, 7, 8, 9, 15, 16 and 17 in mono/stereo. They use pinned ALSA
buffers, with playback speaker-off verified before unmasking DMA. Word-DMA
playback and byte/word capture matched the programmed lengths, including odd
stereo lengths. The first byte-playback sweep has one anomalous stereo
16-byte request that advanced by one byte; its transcript remains included,
and its cause is not assigned. It is not a universal expected-result table.
An additional 60-case byte-playback run adds clock/counter readback and
matches all 60 programmed lengths. The added polling changes MCU phase;
it does not establish the cause of the earlier one-byte observation.
One combined before-counter telemetry value in that repeat is negative and
is incomplete; it is preserved and excluded from counter-readback claims.
The confirmed odd-length cases do not round up to a complete stereo frame.
The model's two counters
now count byte/word bus units; a terminal left-only DAC update does not fetch
an additional right-channel unit. The model holds the prior right output for
that partial update; native DAC edge timing/analog behavior was not recorded.

## Regression coverage

`tools/test_sb_dsp_lle.c` replays register masks, firmware-specific DEh/DFh,
warm-reset retention, MPU reset status and output-latch replacement for every
supplied SB16 ROM. These checks failed on the previous register/readback
implementation and pass after the ASIC corrections.

`tools/test_sb_dsp_midi_empty.c` runs 32 idle and 32 PCM phases per ROM without
writing any host MIDI payload. Original 4.13 emits unsolicited zero bytes only
with PCM active; original 4.16 remains silent in both conditions. This protects
the original firmware's false-ready behavior from accidental emulator fixes.
See [`ct1741-midi-observations.md`](ct1741-midi-observations.md) for instruction
traces and the distinction from a physical-card Hanging Note reproduction.

`tools/test_sb_dsp_adc_fifo.c` adds 188 FIFO and transfer-length cases per
original SB16 ROM: 52 byte/word mono/stereo drains, 68 capture lengths and
68 playback lengths. Across six supplied SB16 ROMs this is 1128 cases. The
previous implementation fails both the stable FIFO-state check and a
one-byte stereo playback request by consuming two bytes. Existing stereo
capture, duplex, pause/resume and resource-routing tests run alongside it.
