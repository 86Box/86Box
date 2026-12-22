# Sound Blaster DSP firmware execution

Creative SB 2.0, SB Pro 2, SB16, AWE and C-Bus CT2720 devices have an
experimental `dsp_lle` option. Its default is zero. Compatible cards always
retain `snd_sb_dsp_hle.c`, including when an old configuration contains this
option. The normal mixer, DMA bus adapters, FM and MPU devices are shared.

When enabled, the selected original ROM executes on the MCS-51 core. DSP
command parsing, ADPCM, MIDI UART handling and interrupt service routines
execute as firmware instructions. No ROM byte patches, version substitutions
or HLE fallback are applied. A missing, unsupported or incorrectly sized ROM
is an initialization error.

## ROM files

Place these files under `roms/sound/creative/dsp` in a ROM search path.
Firmware is not included in the source tree.

| DSP | File | Bytes | CRC32 |
| --- | --- | ---: | --- |
| 2.02 | `sbv202.bin` | 4096 | `001ad348` |
| 3.02 | `v302_4k_4701c5fc.bin` | 4096 | `4701c5fc` |
| 4.04 | `v404-8k_49fc3869.bin` | 8192 | `49fc3869` |
| 4.05 | `v405-8k_e51aff23.bin` | 8192 | `e51aff23` |
| 4.11 | `v411-8k_4d75e821.bin` | 8192 | `4d75e821` |
| 4.12 | `v412-8k_e5d3a248.bin` | 8192 | `f69d1672` |
| 4.13 | `v413-8k_e22e9001.bin` | 8192 | `e22e9001` |
| 4.16 | `v416-8k_b15514ef.bin` | 8192 | `b15514ef` |

The 2.02 image is assembled from
[TubeTime's original firmware disassembly](https://github.com/TubeTimeUS/sb-firmware/blob/a45580807f0aaec4469977e6b8a9d32f060319c9/sbv202.asm).
The 3.02 image is assembled from
[S95Sedan's CT1341 disassembly](https://github.com/S95Sedan/CT1741_DSP/blob/c64cff9a7730a6071f5166872c55b9a91640ac08/assembly/v302_4k_4701c5fc.asm).
Assemble with AS31 to Intel HEX, then extract the physical 0000h-0FFFh ROM
address range. For 3.02, the source emits one additional FFh at 1000h, outside
the 4 KiB device; the 4096 bytes inside it match the published CRC32.
Windows AS31 binary output can translate LF bytes; use its Intel HEX output.
The six 8 KiB images are original, decrypted files from
[S95Sedan's firmware archive](https://github.com/S95Sedan/CT1741_DSP/tree/c64cff9a7730a6071f5166872c55b9a91640ac08/firmware).
Do not use the archive's patched 4.13 or custom 4.17 images for these entries.

The 4.12 archive filename contains a stale checksum. Its actual CRC32 is
`f69d1672`; the bytes match the repository's initial upload at
[`7f91e1c9482c23194ce203276816989fab31157f`](https://github.com/S95Sedan/CT1741_DSP/commit/7f91e1c9482c23194ce203276816989fab31157f).
The loader retains the archive filename; no firmware bytes were changed.

Original 1.03, 1.05, 2.00, 2.01, 3.00, 3.01 and 4.06 firmware is not mapped.
Their existing HLE version choices do not provide MCU ROM data.

## Hardware models

`ct1351.c` executes the 4 KiB 8051 ROM at 12 MHz, with the host mailboxes,
DMA/IRQ strobes, DAC, SAR comparator and MIDI wire documented by
[Snark Barker](https://github.com/schlae/snark-barker/blob/master/Sb202Spec.md).
CT1341 uses the same MCU interface with its parallel ADC strobe on P2.4.

`ct1741.c` executes the 8 KiB 8052 ROM at 24 MHz. Its register and FIFO map
derives from [MAME's CT1741 device](https://github.com/mamedev/mame/blob/master/src/devices/sound/ct1741.cpp).
It also implements the software DMA handshake, ADC samples and MCU MIDI
UART. The existing 8031 entry point remains available to SoundMan Wave;
8052 RAM and Timer 2 are enabled only by `mcs51_create_8052`.

## Capture and MPU connection

Host capture retains its native sample rate. ADC strobes index that buffer
using elapsed MCU cycles, with a bounded capture margin after idle or rate
changes. SB Pro P2.3 controls the stereo ADC multiplexer. SB16 OPL capture
has a separate MUSIC_FREQ ring and is summed with the selected host input
at the ADC, rather than overwriting it at the playback rate.

The SB16 MPU bus interface remains on the existing MPU device for ISA,
C-Bus and PnP address decoding. Its UART backend uses CT1741 XDATA 01h/02h
and P1.6. The original firmware acknowledges UART entry and moves bytes
between host latches and the MCU serial port. The ASIC handles FFh reset.
DSP and MPU share the same MIDI input wire; an independent HLE transmitter
does not bypass the MCU in this mode.

Native CT3990 measurements also cover register-05 and FIFO-control readback,
MIDI warm-reset retention, MPU status/reset behavior and replaceable host
output latches. The measured readback corrections are implemented in the ASIC,
while firmware-specific DEh/DFh and warm-boot writes remain in the original ROM.
See [`ct1741-registers.md`](../hardware/ct1741-registers.md) for exact probes and
the remaining FIFO flag/clock-handshake limitations.

The ADC FIFO stores channel samples rather than complete stereo frames; the
native 8/16-bit mono/stereo drain boundary is 17 samples. Input hold, output
readiness and stable 17h empty/full states follow the CT3990 probes. Both DMA
engines count byte/word bus units, so odd stereo lengths do not consume an
extra unit. Exact FIFO clock crossings and native partial-DAC analog timing
remain unvalidated.

Each DMA terminal count generates an INT1 edge, including when the other
DMA engine completes during an interrupt handler. It is not deferred until
DAC output drains. Native analog loopback of 128-unit single-cycle blocks
leaves two channel samples pending in bypass and eighteen with FIFO, for
both sample widths and channel modes. The original ISR can discard that
tail; auto-init preserves it. The model counts DAC channel samples rather
than stereo frames. P2.4 also reflects the MCU clock-state latch, allowing
the original firmware to cache rates in IRAM 37h until DMA start.
Host acknowledgement of
IRQ8 preserves pending IRQ16, and vice versa.

IRQ and DMA resource changes synchronize elapsed MCU time before changing
the route. Pending requests move to the new channel immediately, releasing
the old channel without resetting firmware, FIFO contents or transfer counts.
Disabled IRQ 0 does not drive the PIC, and disabled DMA 4 (the cascade channel)
and FFh do not reach the DMA controller. Re-enabling a valid resource restores
the pending signal. The existing 16-bit shared-low-channel and translated DMA
selections remain available. Closing the firmware backend releases IRQ and DRQ.

The settings dialog disables and unchecks firmware execution when the selected
version has no mapped, readable ROM of the required size. Switching back to
an available version within the dialog restores the previous preference,
like the PC-9801-118 Sound BIOS option. Fixed-version cards use the same
effective firmware selection in the UI and their initializers.

## Tests

Supply original firmware externally:

```sh
cmake -S tests/sound/sb_dsp_lle -B build/lle-tests \
  -DCMAKE_BUILD_TYPE=Release \
  -DSB_DSP_FIRMWARE_DIR=/absolute/path/to/roms/sound/creative/dsp
cmake --build build/lle-tests
ctest --test-dir build/lle-tests --output-on-failure
```

Without ROMs, the MCU instruction/Timer 2 and CT1748 memory trace tests run. Each supplied ROM
adds reset/version, identification, IRQ, direct DAC, PCM, three ADPCM modes,
ADC DMA, DMA identification, MIDI TX/RX and warm-reset checks. Classic
firmware additionally checks auto-init/pause/resume; 3.02 checks stereo ADC.
SB16 checks signed stereo/FIFO playback and capture, auto-init capture with
pause/resume, independent IRQ8/IRQ16 acknowledgement, simultaneous 8/16-bit
playback/capture in both directions, and the firmware MPU UART connection.
Assertions remain active in Release builds. No ROM is embedded in a test.

Original 4.13 and 4.16 additionally enable an empty-MPU-input regression with
32 idle and 32 PCM start phases. It submits no MIDI payload: 4.13 emits
unsolicited zeros during PCM because of its original ISR pointer bug, whereas
4.16 and both idle controls stay silent. The model preserves that behavior.

Each supplied ROM also enables a resource-routing test using the original MCU
firmware and production DSP/DMA adapters with passive PIC and DMA endpoints.
It covers pending IRQ migration, disable/re-enable, DMA remapping while
transferring, and synchronization against the previous route. SB16 also checks
16-bit/translated/shared-low DMA and simultaneous playback/capture in both
directions while two request sources share a channel. These are adapter tests;
they do not replace a complete PnP OS/driver compatibility test.

For DSP 4.04 through 4.13, a second test replays CT3990 CSP memory traces
through the original MCU firmware. It checks the 2048-byte window, 32-bit
write commits, address sharing and reset retention, and rejects an upload
that would require execution of the unimplemented signal processor. See
[`ct1748.md`](../hardware/ct1748.md) for the physical evidence and limits.

The tests also replay 81h/82h read aliases and the memory-word prefetch latch.
They replay two memory-presence probes from original Creative Windows
drivers, with native CT3990 reference results: the NT driver's four-byte probe
passes; the inspected early `CSP.SYS` single-byte probe fails on both the card
and the model. This is not whole-driver or Windows audio validation.
Optionally set `SB_CSP_FIRMWARE_DIR` to a directory containing original
`mulaw_main.csp`, `alaw_main.csp` and `ima_adpcm_init.csp` packets. Three more
tests check unchanged packet transport, checksum handling, program-ID storage
and code-window readback through DSP 4.13. Signal processing remains unsupported;
these tests require rejection of execution rather than a fabricated ACK.

The Qt availability state transitions can run without a window:

```sh
cmake -S tests/qt/sb_dsp_lle -B build/lle-ui-tests
cmake --build build/lle-ui-tests
ctest --test-dir build/lle-ui-tests --output-on-failure
```

Whole-emulator validation also used a private BIOS boot diagnostic on an
isolated VM12 configuration, with no source hard disk attached. Across all
eight original ROMs, 169 applicable checks passed and 23 unsupported checks
were skipped. Injected 1 kHz ADC capture passed at 8 kHz for 2.02/3.02 and
22050 Hz for SB16. Dense DSP MIDI/PCM runs matched 18440 bytes per ROM;
SB16 MPU MIDI/PCM runs matched 18404 bytes per ROM through the MCU UART.
Two 120-second MPU/PCM/pause-resume runs, on 4.05 and 4.13, each matched
51848 bytes. No MIDI byte corruption was observed in those runs; this is
not a reproduction of the Hanging Note Bug or proof of its universal
absence. ISA and C-Bus integration covered 8/16-bit DMA playback, firmware
MPU TX, and left/right FM capture selection. ESS/Aztech HLE playback was
checked separately. These private VM scripts and ROMs are not in the PR.

The 2026-12-21 resource change also passed 480 adapter checks across all eight
ROMs and reran the VM12 boot diagnostic with DSP 4.13: 23 checks passed and
the inapplicable legacy high-speed DMA check was skipped. A separate
isolated SB16 PnP VM exercised the real ISA PnP configuration ports: active
8-bit DMA moved from channel 1 to 3, 16-bit DMA from 5 to 6, both paused during
device deactivation and resumed without losing their 4096-byte/2048-word
transfer counts. The DSP I/O base also moved between 220h and 240h while a
transfer was pending. No guest operating-system PnP driver was involved.

An eight-second full diagnostic on that same revision subsequently found
DSP command-38h MIDI corruption on original 4.12 and 4.13. The matrix reported
167 passes, 23 inapplicable checks and two MIDI differences. Four separate
120-second DSP/MPU cases on 4.05/4.13 matched 51848 bytes each. A 4.12
instruction trace identifies R0 being saved after it is changed by the original
INT1 handler; the emulator retains that behavior. See
[`ct1741-midi-observations.md`](../hardware/ct1741-midi-observations.md) for
the exact stimulus, ROM identity, trace and limits. Earlier passing runs do
not supersede this result.

After the measured register-05 correction, an eight-ROM diagnostic reported
163 passes, 23 inapplicable checks and six concurrent MIDI stream differences
(DSP and MPU on 4.11/4.12/4.13). Both first 4.13 differences are now traced to
the original ISR saving R0 after changing it, followed by a false MPU-input
flag and stale-byte transmission. Those tests are still reported as stream
differences. The public empty-input test preserves the firmware behavior;
physical-card byte-for-byte Hanging Note validation remains separate.

The ADC/DAC FIFO suite runs 206 cases for each of the six original SB16
ROMs, plus the 4.13 clock-cache check: byte/word mono/stereo drain boundaries,
single-cycle transfer lengths, completion IRQ timing and DAC tail versus
auto-init output. This covers 1237 cases alongside the
existing 480 resource-routing checks, without embedding firmware in a test.

### Windows MME probe

`tools/test_sb_dsp_win32.c` is an optional, CRT-free Win32 guest program.
It logs to `A:\DSPWIN.TXT`, selecting Creative playback/capture devices by
their reported `MM_CREATIVE` manufacturer ID rather than the system mapper.
It checks six PCM formats, queued buffers, pause/restart, reset/reopen, three
capture formats, and external MIDI during playback when such a Creative
endpoint is present. Raw input files are `CAP0.PCM` (11025 Hz, unsigned 8-bit
mono), `CAP1.PCM` (22050 Hz, signed 16-bit mono) and `CAP2.PCM` (44100 Hz,
signed 16-bit stereo). File completion alone does not verify their audio.

Build with GCC/binutils supporting `i386pe` and a 1.44 MB FAT12 template:

```sh
python tools/build_sb_dsp_win32.py --template /path/to/fat12.img \
  --output build/mme-probe.img
```

The template supplies filesystem geometry only. The resulting data disk has
no operating system; mount it after booting a private Windows 98 VM. The
builder targets i386 instructions and Windows subsystem 4.0, and imports only
Kernel32/WinMM. It changes the volume serial when the program changes so that
Windows does not reuse cached sectors from an earlier probe disk.

Inject a known ADC tone through automation before starting `A:\DSPWIN.EXE`;
capture raw MIDI and audio independently on the host. A missing Creative
device fails readiness checks. A missing external MIDI endpoint is explicitly
skipped. This program is separate from the host CTest suite and does not prove
that a guest's installed drivers or PnP configuration are working.

Validate the written disk, main audio capture and the JSON response from
`midi trace read` with the optional standard-library-only host tool:

```sh
python tools/analyze_sb_dsp_win32.py --image DSP-MME.img \
  --audio capture/main.wav --midi-json midi-capture.json --output report
```

It checks the guest log, exact ADC lengths and injected 1 kHz energy, all 576
MIDI bytes and their MCU origin, and six long bipolar 500 Hz output segments.
Five-ms windows separate the intentional short abort/reopen tone from full
queued playback. Both channels require at least 300 complete-cycle crossings,
pitch within 10 Hz and no internal period over 3 ms in the measured segment.
The tool rejects `python -O`; assertions must remain active. A negative control
that removes 200 ms from one full test tone is rejected despite an unchanged
successful guest log, ADC files and MIDI trace.

The initial Windows 98 image had a separate Code 15 resource conflict between
MPU ports 300h-301h and a stale NE2000 device. Removing that device on a private
copy cleared the conflict. HLE then exposed working Creative wave endpoints,
while original DSP 4.16 still failed to start with Code 10. A driver-start trace
ended at an X-bus 09h probe: the clock divisor was stored on writes but reads
fell through to FFh. Returning the stored divisor fixes that missing readback;
no firmware or host DSP-command substitution is involved. Each original SB16
ROM now tests both its F8h cold-start value and a programmed 7Ch value through
its own 0Eh/0Fh command handlers.

Four consecutive read pairs on the physical CT3990 / DSP 4.13 returned
05h=FBh and 09h=F8h. The native probe performed no X-bus register writes or
explicit DSP reset; driver parameters, PnP resources and mixer state were
verified restored. At that revision only the idle readback was established;
the subsequent complete low-bit sweep and repair are documented above.

With this repair, the offscreen Windows 98/AWE64 Gold guest passed all six
playback formats and three capture formats above, including queued-buffer
completion, pause/restart and reset/reopen. The probe reported 456 successful
API/status checks, zero failures and zero skips. Host capture matched all
576 MIDI bytes through the MCU UART. The three one-second input files had
the expected sizes, with at least 99.7% of AC energy in the injected 1 kHz
tone on each channel. All six output tone segments were present in both
channels; complete-cycle measurements of the nominal 500 Hz waveform ranged
from 498.1 to 499.7 Hz. Constant held DAC values at reset/reopen boundaries
were excluded from pitch measurement. These results apply to this driver and
configuration, not every Windows driver or Creative card. The source VM's
configuration and hard disk were verified unchanged.

After merging upstream `a3061d1daf6`, the rebuilt executable repeated the
Windows probe with the same 456 passes, zero failures/skips and exact 576-byte
MIDI capture. The project-wide CTest run completed 973 entries: 957 passed,
14 QEMU-dependent image checks skipped, two benchmarks disabled, no failures.
These project tests are separate from the original-ROM and guest-audio runs.

## Remaining scope

After the CT3990 analog-tail and clock-latch correction at `37716def172`,
the rebuilt offscreen Windows 98 guest repeated all 456 checks with no
failures/skips, exact 576-byte MCU MIDI and all three correct-length ADC
files. Injected 1 kHz energy exceeded 99.8% on each channel. Six complete
output segments measured 500.00-500.05 Hz on both channels. The original VM
configuration and disk remained unchanged.

The eight-ROM short diagnostic at that revision reports 166 passes,
23 inapplicable checks and three DSP-MIDI-with-PCM differences on
4.11/4.12/4.13. All non-MIDI checks pass. Separate 120-second 4.05 DSP/MPU
runs each match 51848 bytes; both 4.13 long streams differ. These remain
reported differences, not physical-card Hanging Note validation. See the
revision-specific results in the MIDI observations.

This remains experimental. The ASP/CSP host memory window and version
register are connected; the separate signal processor, mailbox protocol
and audio algorithms remain unimplemented. Full PnP activation and resource
assignment by guest operating systems, and long-running DOS/Windows driver
compatibility, still need validation. Passing these tests does not establish compatibility with every
game, driver or analog mixer configuration. Original ROM bugs are retained;
the emulator does not patch their code.
