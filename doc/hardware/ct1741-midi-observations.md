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

The separate 4.13 stream difference has not received the same instruction-level
attribution. Neither observation has been compared against the same stimulus
on a physical card. In particular, these command-38h results should not be
generalized to all MPU-401/game-port Hanging Note behavior or CT1747 variants.

## Physical CT3990 register baseline

A separate idle-card measurement on a physical CT3990 / DSP 4.13 returned
`FBh` for XDATA `05h` and `F8h` for XDATA `09h` on four consecutive pairs of
reads through the original firmware. No X-bus register writes or explicit
DSP reset were issued. The ALSA module parameters, PnP resources and saved
mixer state were verified restored afterward.

The model currently returns zero for register `05h`; its full status/mode
readback semantics are not implemented. The native idle value alone does
not establish those semantics across modes, ASICs or firmware versions.
Consequently, the traced 4.12 transmission of `00h` is not proof of a
byte-identical physical-card failure: the firmware's R0 preservation error
is traced, but the resulting byte depends on external register readback.
Register `09h` now returns the stored sample-clock divisor, consistent with
the measured idle value and the original-ROM integration tests.

## Regression coverage

`tools/test_mcs51.c` checks INT1 entry/RETI with a small synthetic ISR. Saving
R0 before modification restores zero; saving it after modification returns
five. This protects the MCU's architectural behavior against automatic
register restoration. It is not a standalone reproduction of the whole-card
MIDI failure. The original-ROM integration suites remain separate.
