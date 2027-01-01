# Original CT1741 firmware: concurrent DSP MIDI observations

These observations use the original firmware and the offscreen VM12 BIOS
diagnostic. They do not patch the ROM, turn failures into passes, or establish
that all physical-card Hanging Note variants are reproduced.

## 2026-12-21: revision `074f9311fc9`

The complete diagnostic performs 24 checks on each of eight ROMs. In this
revision, 167 checks passed, 23 were inapplicable, and two concurrent **DSP
command 38h MIDI + PCM** checks reported different outgoing byte streams:

| DSP | Expected bytes | Actual bytes | First differing byte, zero based |
| --- | ---: | ---: | ---: |
| 4.12 | 18440 | 18440 | 494 (`91h` became `00h`) |
| 4.13 | 18440 | 18437 | 17795 |

The corresponding MPU-port MIDI + PCM checks passed on both versions. The
4.12 DSP case reproduced twice under additional tracing. Running its DSP stress
case alone did not reproduce it, because the preceding tests change the MCU
phase. Separate 120-second DSP and MPU stress cases on 4.05 and 4.13 each
matched all 51848 bytes. Duration alone does not cover the interrupt boundary.

The remaining checks on these two ROMs, and all applicable checks on 2.02,
3.02, 4.04, 4.05, 4.11 and 4.16, passed in this matrix. This is a report of
the observed runs, not a claim that those versions cannot exhibit other bugs.

## Traced 4.12 register corruption

ROM identity: 8192 bytes, CRC32 `f69d1672`, SHA-256
`eda7a09a32a7fbba5f4d85ec0c9ee535f7a7fa9756b2d9fd5685eb015c0454db`.
The archival filename is `v412-8k_e5d3a248.bin`; its suffix is not its actual CRC.

The host writes `91h` at MCU cycle 48739189. The original `dsp_data_read`
routine sets R0 to zero at PC `1340h`, then executes two NOPs before
`MOVX A,@R0` at `1344h`. INT1 interrupts between that assignment and the NOPs.

| MCU cycle | PC | Observed effect |
| ---: | --- | --- |
| 48739750 | `1340h` | `MOV R0,#0` |
| 48739751 | interrupt entry | INT1 takes control |
| 48739772 | `0078h` | ISR pushes direct address `00h` after R0 was changed to 5 |
| 48739824 | `0094h` | RETI; R0 is still 5 |
| 48739828 | `1344h` | `MOVX A,@R0` reads XDATA `05h`, returning `00h` |
| 48739832 | `0BF1h` | `MOV SBUF,A` transmits `00h` |
| 48739894 | `0569h` | Main command dispatch subsequently consumes the waiting `91h` |

PSW selects register bank 0 throughout this interval. The original ISR saves
ACC, changes R0 to 5 for a register access, restores ACC, then saves ACC/DPTR
and direct `00h`. Saving R0 after changing it cannot restore its former value.
The MCU correctly leaves general-register preservation to firmware.

The [archived original 4.12 assembly](https://github.com/S95Sedan/CT1741_DSP/blob/c64cff9a7730a6071f5166872c55b9a91640ac08/assembly/v412-8k_f69d1672.asm)
contains this sequence. The archive's
[third-party 4.13 patch](https://github.com/S95Sedan/CT1741_DSP/blob/c64cff9a7730a6071f5166872c55b9a91640ac08/assembly/v413-8k_b34a9a0e_patch5.asm)
labels its interrupt-handler changes as a Hanging Note fix and moves the R0
save before the register access. That patch was inspected as a reference;
it was **not** used for these tests or included in the emulator's ROM mapping.

At that revision, the separate 4.13 stream difference had not received the same
instruction-level attribution. Neither observation had been compared against the same stimulus
on a physical card. In particular, these command-38h results should not be
generalized to all MPU-401/game-port Hanging Note behavior or CT1747 variants.

## Physical CT3990 register baseline

A separate idle-card measurement on a physical CT3990 / DSP 4.13 returned
`FBh` for XDATA `05h` and `F8h` for XDATA `09h` on four consecutive pairs of
reads through the original firmware. No X-bus register writes or explicit
DSP reset were issued. The ALSA module parameters, PnP resources and saved
mixer state were verified restored afterward.

At revision `5e288170525`, the model returned zero for register `05h`; its full
status/mode readback semantics were not implemented. The native idle value alone does
not establish those semantics across modes, ASICs or firmware versions.
Consequently, the traced 4.12 transmission of `00h` is not proof of a
byte-identical physical-card failure: the firmware's R0 preservation error
is traced, but the resulting byte depends on external register readback.
Register `09h` now returns the stored sample-clock divisor, consistent with
the measured idle value and the original-ROM integration tests.

## 2026-12-22: measured readback and traced 4.13 false input

The subsequent native sweep tested all 256 register-05 write values and found
`F8h | (written & 7)`. The ASIC model now implements that readback, independently
of firmware version. Details and the exact native probes are in
[`ct1741-registers.md`](ct1741-registers.md).

With that correction, a private 4.13 full diagnostic instruction trace identifies
the first strictly differing byte in both command-38h and MPU concurrent PCM
tests. The original ISR changes R0 to 5 before saving direct address 00h, so
the interrupted MPU polling routine resumes with the wrong XDATA pointer.

| Test | Expected / actual bytes | First strict offset | Wrong-pointer read cycle / PC | Serial TX cycle |
| --- | --- | ---: | --- | ---: |
| DSP MIDI + PCM | 18440 / 18565 | 5384 | 52881076 / 0CCEh | 52881717 |
| MPU MIDI + PCM | 18404 / 18406 | 776 | 65418948 / 0CCEh | 65419590 |

At 0CCEh the firmware expects XDATA 02h but instead reads 05h=FBh. Its input
flag test therefore reports a byte when no MPU host byte is pending. At
0CE0h it reads the stale input latch and at 0CE3h writes the resulting zero
to SBUF. The bus trace contains no corresponding host MPU write. Both first
differences have an instruction trace through the pointer error and UART write;
the firmware and MCU core remain unchanged.

The offsets above are strict first-byte comparisons. Aligning repeated zero
bytes with a sequence matcher can place an insertion at an earlier, valid zero
and is not evidence of an earlier UART callback error. A full instruction
window confirms that the earlier zero at cycle 52874869 is expected.

The corrected-register eight-ROM diagnostic reported 163 passes, 23 inapplicable
checks and six concurrent MIDI stream differences (DSP and MPU on 4.11/4.12/4.13).
Those six results remain differences, not passing byte-stream comparisons.
The trace explains the two first 4.13 differences; it is not an attribution of
every later differing byte on every ROM.

The public empty-input regression independently enters MPU UART mode and runs
PCM without ever submitting a host MIDI payload. Across 32 start phases,
original 4.13 emits unsolicited 00h bytes; 4.16 does not. Idle controls on both
ROMs are silent. No private VM, injected firmware or patched ROM is needed for
that test. The same stimulus has not yet been recorded from the physical
CT3990's MIDI output, so this is not a byte-identical physical Hanging Note test.

## Regression coverage

`tools/test_mcs51.c` checks INT1 entry/RETI with a small synthetic ISR. Saving
R0 before modification restores zero; saving it after modification returns
five. This protects the MCU's architectural behavior against automatic
register restoration. It is not a standalone reproduction of the whole-card
MIDI failure. The original-ROM integration suites remain separate.

## 2026-12-22: native DAC completion and clock latch

Revision `37716def172` removes the artificial DAC-drain interrupt delay,
models the measured pending channel samples and reads back P2.4 so the
firmware clock-cache path executes. These changes alter interrupt phase.
They do not modify the MCU ISR, serial core or original ROM bytes.

Its eight-ROM short diagnostic has 166 passing checks, 23 inapplicable
checks and three differing DSP-MIDI-with-PCM streams:

| ROM / interface | Expected / actual bytes | First strict offset |
| --- | --- | ---: |
| 4.11 / DSP | 18440 / 18439 | 940 |
| 4.12 / DSP | 18440 / 18486 | 3797 |
| 4.13 / DSP | 18440 / 18441 | 5682 |

The corresponding short MPU streams match. The 120-second 4.05 DSP and
MPU streams each match 51848 bytes. The 4.13 DSP stream is 51848 bytes but
first differs at 11803; its MPU stream is 51913 versus 51848 bytes, first
differing at 656. These five differing runs are retained in the report.
Their counts are not compared as if they were the earlier revision's
interrupt phase, and every new differing byte has not been traced separately.
The original R0 defect remains covered by the independent empty-input test.

An isolated Windows 98/AWE64 Gold/4.16 run at this revision matches all
576 MME MIDI bytes through the MCU UART during PCM. This and the passing
short MPU runs do not establish that other drivers, games or phases are
immune to Hanging Note behavior.
