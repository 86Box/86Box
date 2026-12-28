# SID to PMD86

Converts one C64 SID chip into a PMD `.M` score for a NEC PC-98 with a
PC-9801-86 sound board. Three FM parts approximate pitched SID voices and
three SSG parts approximate noise. Fast writes to the D418 volume register
become signed PCM in a `.P86` bank for P86DRV. This is an approximation of SID
sound. Conversion requires neither a SID board nor an MML compiler.

## Conversion

Python 3.10+, CMake 3.20+ and a C++17 compiler are required. Setup downloads
the hash-pinned official libsidplayfp 3.1.1 source and builds the capture helper.

```powershell
python tools/sid2pmd.py --setup
python tools/sid2pmd.py song.sid SONG.M --seconds 180 --warmup 0
```

The output basename must follow DOS 8.3 naming. Copy the `.M`, generated
`.BAT`, and optional `.P86` alongside `PMD86.COM`, `PMP.COM` and `P86DRV.COM`
on the PC-98. Run the batch file there. Existing files require `--force`.
Conversion also writes a JSON report with the chosen subtune, duration,
effect approximations, PCM regions and control interval.

Conversion tracks SID rate-counter ADSR, including sustain changes, release,
gate retriggers and the rate-change delay. Pitch retains a stable note anchor
and follows vibrato and slides with detune commands. PWM and waveform combinations
change a four-partial spectrum. Routed filter cutoff, resonance and LP/BP/HP
combinations change FM operator levels live during held notes, including notch
sweeps. Noise also follows filter gain and approximate bandwidth. Ring and sync
use the source oscillator's frequency in the harmonic approximation.

Controls are sampled about every 20 ms. Adaptive reduction retains note edges
and treats pitch and each operator level independently. `--resolution` specifies
level tolerance in 0.75 dB steps.
`--fit auto` (default) relaxes precision until the score fits PMD86's 40 KiB
resident buffer. `--fit strict` keeps the requested precision and fails if it
cannot fit. The JSON report records the actual pitch and level tolerances.
D418 sample rendering stays at 16.5375 kHz. Generated launchers allocate the
score buffer with `/M40 /V0 /E0` and enough EMS pages for the PCM bank.

`--song` selects a 1-based subtune. PAL/NTSC comes from the SID header unless
overridden with `--clock`. `--digi auto` keeps ordinary volume fades in the
FM/SSG master volume and extracts rapid DAC changes. `force` treats all
D418 changes as PCM, and `off` disables extraction. `--digi-gain` adjusts
PCM amplitude. `--warmup` defaults to zero to retain the introduction and
start software envelope tracking from reset.

The capture uses libsidplayfp's full C64 CPU, VIC and CIA scheduler, including
illegal opcodes. RSID tunes need a user-supplied Kernal ROM via `--kernal`.
BASIC tunes also need `--basic`. Multi-SID tunes are rejected.

## Limits and verification

Four FM carriers approximate the waveform spectrum and the filter's complex
frequency response. FM does not reproduce SID analog distortion, phase,
combined-waveform bit coupling or arbitrary non-harmonic ring/sync sidebands.
The 6581/8580 cutoff curves are approximate calibrations, not chip measurements.
The three SSG channels share one noise pitch. The converter does not decode
oscillator or PWM digis. Set the capture duration explicitly with `--seconds`.
The binary format has 16-bit pointers, but this PMD86 resident driver allows
a maximum 40 KiB score buffer. The converter enforces that limit.
PCM supports up to 256 regions.

Run the unit tests from the repository root. For the optional C64
integration test, set `SID2PMD_TRACE` to the built `sidtrace` executable.

```powershell
python -m unittest discover -s tools -p test_sid2pmd.py -v
```

## References

* [libsidplayfp](https://github.com/libsidplayfp/libsidplayfp)
* [original PMD driver](https://github.com/d2lmirrors/pmd)
* [PMD sequence format](https://github.com/ValleyBell/MidiConverters/blob/master/pmd_SeqFormat.txt)
* [independent PMDWin player](https://github.com/mistydemeo/pmdmini)
