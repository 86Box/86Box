# CT1748 native instruction and mailbox observations

These observations extend the [host-memory measurements](ct1748.md). Independent
volatile diagnostic programs were executed on the same CT3990 / CT1748-SBP,
main DSP 4.13, CSP 1.0, using Linux PIO. Original Creative firmware and codec
programs were not patched. No Windows driver was executed by these probes.

The [reference fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-isa-reference.json)
contains 256 diagnostic programs and their physical output bytes. These are
sampled observations, not complete instruction-set coverage. Capture and
native-source hashes identify each group. The second group preserves an
unsuccessful immediate restoration; a separate follow-up restored and compared
all 2048 bytes successfully. The later groups restored successfully on their
first attempt. ALSA and EMU8000 were reloaded after probing.

## Instruction sources and limits

Instruction-byte wiring follows
[mkarcher's reverse engineering](https://www.vogons.org/viewtopic.php?f=62&t=86739&p=1051126).
The base layouts are documented in the
[1989 SGS Modem Databook](https://bitsavers.org/components/sgs/_dataBooks/1989_SGS_Modem_Databook_and_Applications.pdf),
ST18930/31 section, printed pages 583-592. The same book's ST18940/41 section
provides architecture context, but its register layout and enhanced operations
cannot simply be substituted for the CT1748's behavior.

The diagnostics cover immediate transfer, A/T/B transfers, selected arithmetic
and logic, saturation, both outcomes of SR/Z branches, CCR reads and direct/
indirect output. High-byte observations accompany selected low-byte results.
For example, the tested CCR reads after explicit LCCR initialization were
087Fh for zero, 817Fh for 8000h and 077Fh for saturated 7FFFh + 1. These do
not establish untested flag behavior or complete 32-bit accumulator precision.

The tested control setup's legacy status read was 0048h without saturation
and 0068h with saturation. Executing the original word 68830000h changed it
to 0069h. This observation alone does not specify every effect of that word.

## Internal data RAM

Thirty additional low/high-byte diagnostics cover X/Y RAM in real mode.
Direct write/read pairs returned 1234h at sampled X addresses 00h and BFh
and Y addresses 00h and 7Fh. At address 20h, X retained 1234h while Y
retained 5678h. X0/Y0 indirect reads returned the same values. Post-modified
stores followed by an indirect read selected the separately initialized
neighbor for both increment-by-one and decrement-by-one.

A parallel store/clear diagnostic preserved the pre-instruction A value in
X RAM. A simultaneous X read and Y write loaded A from X while storing
the previous A into Y. The evaluator reads its input buses before committing
results. These samples do not establish memory capacity, address wrap,
circular addressing, uninitialized contents or double-precision storage.

The original [ST18933 datasheet](https://www.datasheetarchive.com/datasheet/ST18933/STMicroelectronics?term=st18933)
identifies its ST18932 core and provides further programming examples. It
does not provide the missing complete instruction-bit table. Its peripheral
map is not substituted for the CT1748's measured map.

## Mailbox data path

With the processor stopped, host writes to XDATA 80h update input data and
writes to 81h update input command. They do not overwrite the output latch.
A diagnostic read through processor E-space address 808h returns
`data | (command << 8)`. A processor write at 808h publishes the low byte
to the host's 80h data read. Repeated host reads retain that output value.

The diagnostics used base INI word EB630000h to enable the global interrupt
flag and EB620000h to disable it. The observed 688Exxxxh instruction family
updates an 8-bit interrupt-enable value using the immediate high byte as
value and low byte as mask. Tested full, partial, zero-mask and clearing
operations match:

```
new = (old & ~mask) | (value & mask)
```

Within this family, 688E40FFh selects mailbox delivery at vector 4. A standalone
handler reads the command through 808h and writes it back. Host commands
80h, 81h, 23h and D0h each returned their own byte. Clearing bit 6 or disabling
the global flag suppresses these replies. Enabling bit 5 also reaches the
vector-3 diagnostic entry without a host command; clearing it while retaining
bit 6 restores mailbox operation. This is evidence for the tested control
fields, not a complete map of peripheral interrupt sources.

Counter diagnostics separate host data writes from command writes. Four
successive writes of the same 80h command through XDATA 81h produced counts
1, 2, 3, 4. Data-only writes through 80h and extra output reads did not advance
the count. The same result held when the handler neither read 808h nor wrote
FFFFh, and when the foreground delayed publishing the counter by 32 NOPs.
The probes do not determine exact interrupt-accept/return latency, nested
interrupt behavior or multiple pending writes during service.

## Diagnostic evaluator

Run the optional standard-library-only tool separately from the emulator:

```sh
python tools/ct1748_diagnostic_subset.py tests/sound/sb_dsp_lle/fixtures/ct3990-csp-isa-reference.json
```

It evaluates instruction fields and compares computed output with the native
fixture. It retains encoded input bytes, applies the wiring at fetch, tracks
uninitialized register/flag fields and stops at unsupported instructions.
No successful codec reply is synthesized by matching a program ID or checksum.

This is an **untimed, 16-bit-visible diagnostic evaluator**, not the production
ST18932 core. Multiplication, full accumulator feedback/precision, complex and
double-precision modes, circular/external memories, loop control, precise FIFO
and interrupt timing, ADC/DAC and DMA remain outside its scope. It is not connected to the
86Box runtime, whose unsupported CSP execution path still reports failure.

Original mu-law/A-law packets stop at word address 00Bh, instruction 63900000h;
the original IMA initializer stops at 008h, instruction 6821D9FFh. Mu-law/A-law
can write AAh before this unsupported transfer is reached. That early write,
and the original MCU's zero completion status by itself, must not be taken as
evidence that a codec executed successfully.

## Shift control and intermediate precision

The measured word 63020000h loads the low five bits of the visible D value
into a shift control. Word 64C00001h returns `FFE0h | control` through T.
Tests include values 0, 1, 2, 4, 31, 32, 1234h and FFFFh. Changing source
bits to form 62920000h or 63920000h did not transfer the corresponding A/B
values in the distinguishing probe; those forms are not generalized by the
evaluator. The family documentation calls the five-bit shift control BSC.

For the sampled real-mode operations, ADDS and SUBS use the following
intermediate calculation, where the visible L/R operands are signed 16-bit:

```
scaled = (sign16(L) << 16) >> BSC
ADDS = (sign16(R) << 16) + scaled
SUBS = (sign16(R) << 16) - scaled
```

High/low output bytes, nonzero R operands, both signs, saturation and sampled
CCR results were compared with the physical card. In particular, ADDS with
L=1, R=0 and BSC=16 has visible output 0000h but CCR=007Fh: Z is clear.
With BSC=31 the same input gives CCR=087Fh: Z is set. SUBS with L=1,
R=1 and BSC=16 also has visible output 0000h with Z clear (CCR=207Fh).
Truncating to a 16-bit intermediate before evaluating Z would lose these
observed distinctions. This does not establish full accumulator feedback.

## FIFO and narrow control fields

After documented INI FIFO initialization, two immediate transfers to F
followed by eight NOPs return 1234h then 5678h through the Z-bus FIFO source.
The legacy status read changes from 0128h while these values are queued to
0168h after both are removed. CCR reads remain 017Fh while data are queued:
its low seven bits are not a substitute for the legacy status EF bit.

In the 6821xxxxh family, the immediate low byte selects control fields.
Mask bit 6 clears the FIFO for both 68214040h and 68210040h, regardless of
the corresponding value bit. Mask bit 7 updates SAT from value bit 7;
68210080h clears it and 68218080h sets it. A zero mask leaves the queued
values intact. Full original D1FFh/D9FFh forms also affect other observed
control fields; their complete meanings are not established and remain
unsupported. Unsupported fields are rejected before changing state.

The optional evaluator supports these narrow controls and separated FIFO
value transfers. It conservatively requires eight intervening instructions
after the latest push before consuming queued data; this is an observation boundary, **not a
claim about hardware latency**. It rejects overflow and underflow. Native
underflow after clearing returned stale data in these probes, which is not
converted into a constant successful result. The fixture lists observations
excluded for unsupported control fields, uninitialized state or underflow.
