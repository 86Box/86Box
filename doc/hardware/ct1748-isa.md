# CT1748 native instruction and mailbox observations

These observations extend the [host-memory measurements](ct1748.md). Independent
volatile diagnostic programs were executed on the same CT3990 / CT1748-SBP,
main DSP 4.13, CSP 1.0, using Linux PIO. Original Creative firmware and codec
programs were not patched. No Windows driver was executed by these probes.

The [initial reference fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-isa-reference.json)
contains 256 diagnostic programs. The subsequent
[multiplier/control fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-multiplier-reference.json)
adds 430. The [interrupt fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-interrupt-reference.json)
adds 223 programs used in the counts below. The [output-interrupt fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-output-interrupt-reference.json)
adds six. The [output-multiplier fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-output-multiplier-reference.json)
adds forty. Eight source-mask programs, sixteen pending-read programs and sixteen
return-order programs, followed by sixteen pending-command programs, bring the
reference to 1011 programs. Sixteen command-return programs extend the combined
reference to 1027 programs. Twelve signed fractional-feedback controls bring
the combined reference to 1039 programs. Sixteen feedback condition-code programs
and forty-eight overflow and reversal programs bring the total to 1103 programs.
The BSC product fixture adds 176 programs, and the foreground multiplier
replacement fixture adds 144. Sixty-four short-separation condition-code
programs and forty-eight nonzero-seed condition-code programs bring the
combined reference to 1535 programs. Eight FIFO control and status programs
bring the combined reference to 1543 programs. Two earlier interrupt programs
bring the total to 1545 programs and their physical output bytes.
Capture and native-source hashes identify each group. The flags-and-input group
in the initial reference fixture preserves an unsuccessful immediate restoration;
a separate follow-up restored and compared all 2048 bytes successfully. Subsequent groups record their successful
restoration attempt count, including a second attempt for the multiplier
holdout group. ALSA, EMU8000 and the saved mixer state were restored after
the later probes.

A separate [peripheral timing fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-peripheral-timing.json)
contains 20 host-timed counter observations. They are not additional passes
of the untimed evaluator and do not increase its 1545-program comparison count.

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
and 0068h with saturation. Executing the original word 68830000h in the latter
setup changed it to 0069h. Later interrupt diagnostics below isolate its
global-enable action and show that it preserves the existing SAT value.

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
python tools/ct1748_diagnostic_subset.py tests/sound/sb_dsp_lle/fixtures/ct3990-csp-isa-reference.json tests/sound/sb_dsp_lle/fixtures/ct3990-csp-multiplier-reference.json tests/sound/sb_dsp_lle/fixtures/ct3990-csp-interrupt-reference.json tests/sound/sb_dsp_lle/fixtures/ct3990-csp-output-interrupt-reference.json tests/sound/sb_dsp_lle/fixtures/ct3990-csp-output-multiplier-reference.json
python tests/sound/sb_dsp_lle/test_ct1748_diagnostic_subset.py
```

It evaluates instruction fields and compares computed output with the native
fixture. It retains encoded input bytes, applies the wiring at fetch, tracks
uninitialized register/flag fields and stops at unsupported instructions.
No successful codec reply is synthesized by matching a program ID or checksum.

The **untimed diagnostic evaluator** includes visible 16-bit results and the
measured signed 16.16 A-feedback addition described below. Complex and
double-precision modes, circular/external memories, loop control, precise FIFO
and interrupt timing, ADC/DAC and DMA remain outside its scope. The production
86Box CSP execution path continues to report unsupported execution.

Original mu-law/A-law packets stop at word address 00Bh, instruction 63900000h;
the original IMA initializer now passes 0FFh, instruction 68830000h, and reaches
100h, where its enabled peripheral interrupt sources remain unsupported.
This is still an unsupported execution, not a successful
initializer or codec. These packets can write AAh before stopping. That early write,
and the original MCU's zero completion status by itself, must not be taken as
evidence that a codec executed successfully.

## Shift control and intermediate precision

The measured words 62820000h, 63020000h and 63820000h load the low five
bits of the visible A, D and B values into a shift control. Word 64C00001h
returns `FFE0h | control` through T. Tests include D values 0, 1, 2, 4,
31, 32, 1234h and FFFFh, plus distinguishable A=3, D=5 and B=9.
The earlier 62920000h/63920000h source comparison also changed bit 20:
it did not establish an inability to transfer A/B. Those extra-bit forms
remain unsupported. The family documentation calls the five-bit control BSC.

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
observed distinctions. The separate feedback measurements below extend this
to selected A-accumulator additions.

### Signed fractional A feedback

Sixteen register-only programs on 2026-12-25 compare full fractional feedback
with truncation after each operation. With BSC=1, an initial A=+0.5 and the
measured word 74430000h adding -0.5 produce zero. Clearing SR gives FFFFh.
The follow-up observes four positive quarters summing to 1 and four negative
quarters summing to FFFFh, cancellation at BSC=2, 4 and 16, repeated additions,
and the same quarter sum with eight NOPs between additions. All 64 host reads
match the predictions saved before native execution. The twelve programs
without extended-transfer candidates are in the
[feedback reference](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-accumulator-reference.json).

The evaluator retains the signed 16.16 A value after measured ADDS operations
and known immediate/clear writes. It accepts the measured 74430000h feedback
form, including the overflow writeback measured below. Other SR forms and
feedback after an unmeasured precision-producing instruction stop evaluation.
Full-width results from overflowing non-feedback writes and feedback
multiplier-input side effects remain unknown.
The stable-state comparison includes fractional A bits so an unchanged visible
high word cannot hide a changing accumulator.

The separate [transfer observations](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-transfer-accumulator.json)
preserve all eight first-batch programs, including four with 63900000h or
62900000h inserted around the fractional value. These four retain the observed
cancellation result. Their extended-transfer destination and complete semantics
remain unresolved. Each batch records complete upload readback, first-attempt
2048-byte program-RAM restoration, and restored CSP, EMU8000 and mixer state.

### Fractional-feedback condition codes

Sixteen further register programs sample both CCR bytes after 74430000h.
All 64 reads match predictions saved before native execution. Initial CCR values
0000h, FF80h and 5380h exercise flag updates and retained fields. Sampling
immediately or after eight NOPs agrees at BSC=1, 2 and 16. The
[condition-code reference](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-accumulator-flags-reference.json)
preserves both native batches and their upload and restoration hashes.

With an initial zero CCR, cancellation gives 287Fh, a positive fractional
remainder with carry gives 207Fh, a negative remainder gives 807Fh, and a
positive remainder without carry gives 007Fh. At BSC=16 a residual low bit
keeps Z clear despite a zero visible high word. Initial FF80h followed by
cancellation reads 7BFFh, while initial 5380h with a negative remainder reads
D3FFh. The evaluator uses the full intermediate for Z and carry and retains
the prior 5380h fields and their known-bit mask. Unknown retained fields
continue to prevent a complete CCR read.

### Feedback overflow and full-width saturation

Six register-only batches add forty-eight programs and 192 host reads. They
sample both result and CCR bytes with BSC=0, 1 and 16 and eight NOPs around
each 74430000h. The [overflow reference](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-accumulator-overflow-reference.json)
preserves the uploaded words, original competing predictions, physical reads
and capture hashes. Every batch read back its complete upload and restored all
2048 program-RAM bytes on the first attempt. CSP, EMU8000 and mixer restoration
were verified. These programs use registers throughout.

With A=7FFF0000h and an increment of 00010000h, SAT clear produces a visible
8000h and CCR=877Fh. SAT set produces 7FFFh and CCR=077Fh. With A=80000000h
and an increment of FFFF0000h, the corresponding pairs are 7FFFh/277Fh and
8000h/A77Fh. Reversing the increment then gives 7FFFh/277Fh and 8000h/877Fh
with SAT clear, establishing wrapped 32-bit feedback in these controls.

With SAT set, reversing the increment gives 7FFEh/237Fh and 8001h/837Fh.
The fractional follow-up distinguishes the stored low bits. A positive
overflow from A=7FFF8000h followed by a BSC=16 decrement of one low bit
still reads 7FFFh. Clearing the fractional bits on saturation would read
7FFEh. A negative fractional overflow followed by the same decrement with
SAT clear reads 7FFFh, which excludes retaining the overflowing fraction.
Together these controls support saturation to 7FFFFFFFh or 80000000h.
The first positive case rejects the zero-fraction prediction recorded before
native execution. Flags use the full pre-writeback sum, the visible saturated
sign and the retained 5380h fields. The evaluator applies this writeback to the
measured A-feedback form.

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
values intact. The foreground multiplier and mailbox-interrupt observations
below extend support for D1FFh/D9FFh controls; they do not establish every
control field or interrupt interaction. The later
[FIFO control fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-fifo-control-reference.json)
replays eight older programs with 6821D1FFh or 6821D9FFh after two FIFO writes.
Both controls produced status 0168h and CCR 017Fh, with each output byte read
four times. The native source contains the transmitted packets, while the capture
records host replies but no byte-for-byte upload memory readback.

The optional evaluator supports these narrow controls and separated FIFO
value transfers. It conservatively requires eight intervening instructions
after the latest push before consuming queued data; this is an observation boundary, **not a
claim about hardware latency**. It rejects overflow and underflow. Native
underflow after clearing returned stale data in these probes, which is not
converted into a constant successful result. The fixture lists observations
excluded for unsupported control fields, uninitialized state or underflow.

## Foreground multiplier and control observations

For the sampled real-mode multiplier results, numeric control bits 4 and 3
select signed interpretation of M and N respectively. Bit 1 adds a 4000h
bias before normalization. When both operands are signed, the result is
then doubled and the positive overflow case clipped:

```
m = sign16(M) if bit4 else M
n = sign16(N) if bit3 else N
p = m * n + (0x4000 if bit1 else 0)
if bit4 and bit3:
    p = min(p * 2, 0x7fffffff)
p &= 0xffffffff
visible = p >> 16
```

This describes the tested real-mode subset with bits 2/5 at 0/0,
not a complete register specification. The calculation reproduces visible
outputs and sampled flags; unexposed product low bits are not independently
validated. The evaluator records masked control
writes and rejects unsupported combinations on product use or interrupt
execution. Bit 0's measured interrupt behavior is described below. Complex mode,
general product ALU operations and accumulating product operations remain unsupported.

With M=N=4000h, D1FFh gives 1000h and D9FFh gives 2000h. The rounding
threshold with M=1 is N=C000h in D3h mode and N=4000h in DBh mode;
the immediately preceding tested values remain zero. The 8000h*8000h
signed-format overflow gives 7FFFh with SAT explicitly cleared or set.
CCR tests distinguish a zero visible result with a nonzero product from
an actually zero product, including the rounding bias on a zero product.
The 32 holdout diagnostics were predicted before running them on the
card; all predictions matched. The fixture records its prediction hash.

The measured OPIM forms with source T and SL=0 clock M from the old T value
and N from the immediate value. This was isolated for all fifteen scalar
ALU operations implemented by the subset. For example, with M=N=4000h,
changing only T to 2000h and then issuing an immediate 4000h transfer changes
the stable product from 2000h to 1000h. Separately changing the immediate
to 2000h with T held at 4000h gives the same result through N. The native
probes also isolate M-only, N-only and combined OPIN loads. Changing the
rounding control takes effect with two intervening NOPs in the sampled
sequence. Initial operand loads, control writes and other load forms retain
the evaluator's conservative eight-instruction separation before reading P.
The foreground replacement observations below extend specific instruction
sequences after this initial settling interval. OPDI, unmeasured
OPIM input forms and the limited Y0-right-bus NOP/store forms invalidate
both tracked multiplier inputs. Their input effects have not been isolated.
They cannot silently retain usable old inputs for a later product read.

### BSC retention during settled product transfers

On 2026-12-31, 22 register-only batches exercised 176 programs and 704 host
reads on the CT3990 with DSP 4.13 and CSP 1.0. The
[BSC product reference](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-multiplier-bsc-reference.json)
records both 04A90000h and 74A90000h with every initialized BSC value from 0
through 31. After eight separating NOPs, each transfer returns the same visible
product. Control reads after 04A90000h retain BSC values 0, 1, 16 and 31.
The evaluator accepts these measured transfer words with initialized nonzero
BSC. Other product-transfer fields with nonzero BSC stop evaluation.

The sampled format controls include unsigned, signed-M, signed-N and signed
rounded products at BSC=31 for both words. Condition-code reads at BSC=0 and
31 distinguish a zero visible high word with a nonzero full product from an
actually zero product and cover negative and clipped signed products. These
observations extend settled register transfers and sampled flags. Full-width
product feedback, other ALU operations and complete pipeline timing remain unresolved.

Every accepted batch verified the complete uploaded program window, restored
all 2048 saved program-RAM bytes and passed a second restoration in the host
cleanup path. CSP 1.0, EMU8000 PCM, the saved mixer state and the original
system-file hashes were checked after cleanup. The programs use registers
throughout. One format batch stopped during DSP preparation before its second
upload. Its original failure and successful restoration are retained, and the
same frozen packets completed under bounded STOP/reset preparation. Every
program in that retry was ready on its first preparation attempt.

### Foreground operand replacement

On 2027-01-01, eighteen register-only batches executed 144 programs and 576
host reads on the CT3990. The
[replacement reference](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-multiplier-pipeline-reference.json)
preserves the instruction words, pre-execution predictions, captured bytes
and hashes of each native source and capture. Every batch verified the
uploaded program window, restored all 2048 saved bytes in both cleanup paths
on the first attempt, and recovered CSP 1.0, EMU8000 PCM and the saved mixer.

The initial 48 programs set BSC to zero and control to D8h, load M=6000h and
N=2002h, then wait eight NOPs. An OPIM immediate replaces N with 4004h while
T retains M. With zero intervening NOPs, both 04A90000h and 74A90000h return
the previous visible product 1801h. With one through eleven NOPs they return
the replacement product 3003h. Separate low/high-byte programs each perform
four host reads.

Ninety-six confirmation programs cover M-only loading through 04000800h,
simultaneous OPIM M/N replacement, consecutive N replacements, unsigned and
mixed-sign formats, negative results and the rounding control. Gaps of zero,
one and two NOPs preserve the same boundary. In the consecutive sequence,
the adjacent product read exposes the immediately preceding operand pair.

The evaluator retains the pair sampled before the preceding instruction.
Short-separation reads accept the measured product words in foreground code
with initialized BSC zero and unchanged format controls. Measured replacement
forms are 742Bxxxxh and 04000800h, with NOP separation. Initial or unsupported
load histories, nonzero BSC, interrupt-context replacements and other
intervening instructions retain the conservative rejection boundary.
Complete clock timing and codec audio remain open.

### Condition codes after foreground replacement

Eight further register-only batches executed 64 programs and 256 host reads.
The [short-separation condition-code reference](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-multiplier-short-flags-reference.json)
captures both CCR bytes with 04005001h immediately after 04A90000h or
74A90000h. Gaps of zero, one, two and eight NOPs follow the operand replacement.
Each program explicitly initializes CCR before preparing the multiplier inputs.

At gap zero, sampled flags describe the previous operand pair. At gaps one,
two and eight, they describe the replacement pair. Signed N replacement
changes CCR from 017Fh to 817Fh, while the sampled M-only replacement changes
it from 817Fh to 017Fh. A nonzero fractional product with a zero visible high
word gives 007Fh, followed by 087Fh after replacement with zero. The unsigned
extension-bit sequence changes from 817Fh to 807Fh. Both measured transfer
words produce the same sampled CCR bytes.

The evaluator applies the settled product flag update to the operand pair
selected by the measured replacement boundary. Preserved CCR fields retain
their initialization requirements. Nonzero-BSC short reads, changed format
controls, interrupt-context replacements and unmeasured instruction histories
retain their existing rejection behavior. Every batch verified the uploaded
program and restored all 2048 saved program-RAM bytes in both cleanup paths
on the first attempt, with CSP 1.0, EMU8000 PCM and mixer recovery verified.

The [nonzero-seed condition-code reference](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-multiplier-retained-flags-reference.json)
adds six batches containing 48 register-only programs and 192 host reads.
Each loads CCR with 5280h or 5380h before preparing the operands and captures
both bytes immediately after either measured product transfer. The sampled
signed N replacement, fractional-zero replacement and M-only replacement use
gaps of zero and one NOP. The operand preparation instructions update CCR
before the product transfer, and the frozen predictions include those updates.

For seed 5280h, the signed N sequence returns 53FFh at gap zero and D3FFh
at gap one. The fractional-zero sequence returns 52FFh and 5AFFh, while
the M-only sign reversal returns D3FFh and 53FFh. With seed 5380h, the
fractional-zero sequence returns 53FFh and 5BFFh. Both transfer words give
identical bytes, and each byte is sampled four times. All 192 reads match
the predictions frozen before execution. These observations confirm the
existing retained-field and sticky-extension updates within the sampled
signed register histories. Unsigned nonzero-seed histories remain open.
Every batch verified the uploaded program, restored the complete program-RAM
snapshot through both cleanup paths on the first attempt, and recovered
CSP 1.0, EMU8000 PCM and the saved mixer state.

## Initializer stores and unresolved transfer

NOP/store diagnostics with R selected from X0 or Y0 preserve the same A/D
store value and increment X0. A sampled SVR X0-to-X-RAM transfer returns
FF00h | X0 at pointer values 00h, 01h, 02h, 36h, 3Fh and 7Fh. No wider
pointer range, circular mode or boundary behavior is inferred.

Repeated identical external-condition diagnostics returned different
combinations (60h, 2Ch and 28h) both with and without 63900000h.
An initial apparent difference therefore did not establish its function.
That instruction remains unsupported; it is not implemented as a NOP.

## Mailbox interrupt control and input retention

Two earlier CT3990 programs did not explicitly enable mailbox interrupts. In
each capture, four host reads and four distinct command exchanges returned AAh.
The native source contains the transmitted packets and the full program RAM
was restored. The capture did not record byte-for-byte upload memory readback.

Word 68830000h enables the measured mailbox interrupt path. With only
source bit 6 enabled, four distinct host commands each reach vector 4 and
return their own byte. Disabling the global flag with EB620000h suppresses
them, and another 68830000h restores delivery. Repeated enables also work.
These tests include D1FFh and D9FFh control initialization.

68830000h preserves SAT: after an explicit SAT clear, legacy status is
0049h. The older INI enable EB630000h instead sets SAT, yielding 0069h.
Treating the two words as identical initialization would lose this difference.
The observed global status bit remains set during the sampled mailbox ISR.
Pending host-read delivery is covered by the settled sequence described below.
Pending command delivery is covered by the separate vector-5 sequence below.
General nesting and peripheral interrupts require further measurements.

Eight further CT3990 programs measured source-mask writes on 2026-12-25.
Writing 688Exxxxh clears the global interrupt-enable flag, including a write
with a zero field mask. Same-value, partial-mask and zero-mask writes inside
vector 4 leave the counter at its first increment. Writing 68830000h after
the mask update restores successive command delivery. Reversing those two
instructions leaves delivery disabled. Legacy status bit 0 reads zero after
the mask update and one after the subsequent enable. No data RAM is written
by these programs. Their uploaded code was read back before execution, and
the full program RAM window was restored and verified afterward.

The [mask-order fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-mask-order-reference.json)
preserves those programs, the raw-capture hashes and their observations.

Numeric bit 0 in 6821xxxxh controls multiplier input loading during the
measured interrupt. With D9h and M=N=4000h, the ISR loads M=2002h and
N=3004h and produces 0C01h. D8h suppresses these loads and retains 2000h,
both inside the handler and after RTI. Reloading only M or only N outside
the handler separates the retained input values.

Changing this bit inside the ISR distinguishes input inhibition from an
automatic restoration at return. Enabling before the loads permits the
new product; enabling only after ignored loads still gives the old product.
Temporarily enabling the loads and restoring D8h before RTI retains the
new operands in the caller. No automatic M/N context restoration is added.
Sampled low-byte A/B/D/T changes and both directions of SR/Z changes are
also visible to the caller. This does not establish every context field.

Six additional output predictions for new operand pairs and gate transitions
were saved before running the corresponding native programs; all matched.
The interrupt fixture records their prediction hash.

## LSRB intermediate flags

The sampled OPIM/OPIN LSRB forms retain a 32-bit intermediate for flags:

```
intermediate = (L << 16) >> 8
visible = intermediate >> 16
```

L=0 and L=1 both have visible output zero, but their CCR high bytes are
08h and 00h respectively. Z therefore cannot be derived from the visible
16-bit result. Correcting this also reproduces successive legacy-status
reads inside the mailbox ISR without inventing CCR save/restore behavior.
LSRB-produced accumulator precision and T fractional feedback remain outside
the measured feedback subset.

## Host-output read interrupt and initializer readback

With enable bit 7 (80h), reading host output register 80h triggers vector 5.
The host receives the old latch value; the interrupt can publish the next
value afterward. A handler counter publishes 0, 1, 2, 3 on successive reads.
Two 50 ms waits do not advance that counter, nor do isolated data/command
writes. Registers 81h/82h return the measured version byte 10h in this running
mode and do not produce the same output-read event. This does not replace
the separate stopped RAM-mode alias observations.

The event also occurs on repeated reads when vector 5 does not publish new
output: a separate vector-4 command handler reveals its counter afterward.
Source 40h remains the command-write event, independent of the read event.
Six new programs varied the initial counter, increment, global enable and
which handler publishes; all 48 initial-read/command-reply bytes matched
predictions saved before their native execution. Timing, simultaneous events and
nesting remain unresolved. The evaluator now
models settled host output reads explicitly instead of sampling a constant
latch four times.

Sixteen programs measured masked host reads on 2026-12-25. With only source
40h enabled, one, four or seven output reads leave one pending event. A vector-4
handler writes 688EC0FFh, enables globally with 68830000h, then immediately
returns. A subsequent command publishes one counter increment for those masked
reads. Initially enabled controls count every read separately. Mixed masked
and enabled reads preserve their combined count, including a step-three holdout.

A second batch follows the complete host sequence through repeated mask and
enable rounds. Once consumed, the old event stays cleared across another enable
without a new read. A new masked read rearms it, and several masked reads still
merge into one event. Step-three output wraparound and three step-seven rounds
match predictions saved before execution. The handlers retain B across these
settled exchanges. Every uploaded program was read back, and all 2048 program-RAM
bytes were restored on the first attempt in both batches. These programs use
registers without writing X/Y data RAM.

The [pending-read fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-pending-read-reference.json)
and [rearming fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-pending-read-rearm-reference.json)
preserve all reads and command writes in order, together with source and capture
hashes. The untimed evaluator settles the measured vector-4 return
path by consuming one pending bit through vector 5 and retaining the original
foreground return address.

Sixteen further programs compare CLR B or SET B markers around global enable in vector 4.
The sampled NOP gaps are 0, 1, 4, 16, 64 and 256 instructions. The later counter
values retain these marker writes before consuming the pending read. A direct-output
follow-up also disables global service or writes the source mask after the marker
and before RTI. Its output remains at the marker value. Enabled controls publish
the pending increment followed by another increment on the next host read, including
SET B wraparound. All sixteen uploaded programs were read back, and all 2048
program-RAM bytes were restored on the first attempt. The probes use registers
without writing X/Y data RAM.

The [marker-order fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-pending-entry-reference.json)
and [return-control fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-pending-entry-control-reference.json)
preserve the complete host sequences and predictions saved before execution.
The evaluator admits straight-line NOP padding through the largest sampled gap
of 256 instructions, a CLR B or SET B marker, optional B output and the sampled
disable forms before RTI. The enable guard requires vector 4 and this bounded
return sequence. Branches, memory operations and additional enables in that tail
remain outside its measured scope. Exact interrupt entry cycles and general nested
service order require further measurements.

## Masked host commands and mailbox retention

Sixteen programs measured masked commands on 2026-12-25. With only source
80h enabled, one, four or seven command writes leave one pending command.
Vector 5 writes 688EC0FFh, enables globally with 68830000h and immediately
returns. The next output read observes one vector-4 counter increment.
Initially enabled controls count every command. Four distinguishable data
and command bytes establish that the handler sees the most recent mailbox
contents when it consumes the coalesced event.

The second batch alternates mask and enable rounds. An already consumed event
stays cleared when no new command is written. A new masked command rearms it,
and several masked commands still coalesce. Mixed enabled and masked writes,
step-three wraparound and three step-seven rounds match predictions saved
before native execution. All sixteen uploaded programs passed full readback.
Each batch restored all 2048 program-RAM bytes on the first attempt and
restored the CSP, EMU8000 and mixer state. These probes use registers and
mailboxes without writing X/Y data RAM.

The [command fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-pending-command-reference.json)
and [command-rearming fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-pending-command-rearm-reference.json)
preserve the complete host sequence, predictions and source/capture hashes.
The evaluator consumes one pending command through vector 4 at the measured
vector-5 return boundary and retains the original foreground return address.
Its command-enable guard accepts the sampled immediate return and the bounded
marker sequences below. Branches and the legacy INI enable form need separate evidence.
Exact command-entry cycles and simultaneous-source arbitration remain open.

Sixteen further programs distinguish command service from marker execution in
vector 5. With a masked command pending, 68830000h followed by CLR B after
zero, one, four or sixteen NOPs yields a later output of 1. SET B yields 0
after the increment wraps its low byte. A CLR-before-enable control with a
step of three yields 3, the empty-pending control retains its output, and a
step-seven control yields 7. The first read returns the previous output latch.
Subsequent reads enter vector 5 again, so the fixtures preserve all three reads.

The control batch extends the gap to 64 and 256 NOPs and publishes B before
returning. CLR/output/RTI yields read bytes 20h, 01h, 00h. SET with a step of
three yields 20h, 02h, FFh. Inserting EB620000h, a same-mask 688EC0FFh write
or a 688E80FFh command-source mask before RTI suppresses the observed increment.
The same-mask write also clears global enable. These results support settling
the sampled pending command at the enabled return boundary in the untimed model.
They do not identify the exact hardware entry cycle or general nesting rules.

The [command-return fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-command-entry-reference.json)
and [return-control fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-command-entry-control-reference.json)
record 16 programs and 107 complete host operations. Every program passed full
code readback, and both batches restored all 2048 program-RAM bytes on the first
attempt before restoring CSP 1.0, EMU8000 and the saved mixer. The first batch
was repeated with complete local capture after its initial local log was incomplete.
Recovered remote result bytes match that repeat. Only the complete repeat and
control batch contribute to the 16-program comparison count. These programs
write registers and mailboxes without writing X/Y data RAM.

The return guard accepts up to 256 NOPs followed by CLR/SET B, an optional
output and the sampled disable forms before RTI. The command-source remask and
INI disable require the measured marker/output/return tail. Unmeasured branches,
memory operations, additional enables and longer gaps still stop evaluation.

Forty additional programs measured multiplier input gating at vector 5 on
2026-12-24. With M=N=4000h, D8h retains 2000h when the handler attempts
M=2002h and N=3004h. D9h permits those loads and produces 0C01h inside
the handler and after RTI. Gate changes before and after the loads distinguish
input inhibition from automatic restoration. Separate foreground M/N reloads
produce 1802h/1001h after the enabled handler. Eight new operand-pair holdouts
matched predictions saved before their hardware run.

The [output-multiplier fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-output-multiplier-reference.json)
retains all forty programs, four read bytes per program, source/capture hashes
and cleanup results. These five original instruction fixtures contain 955 programs.
The evaluator now applies the measured bit-0 gate to both mailbox interrupt
vectors and retains M/N across vector-5 entry and return. Unknown inputs,
short product separation and unsupported peripheral sources still stop
evaluation. Complete code readback and first-attempt restoration of all
2048 program-RAM bytes succeeded in each of the five groups.

Single-source probes with 10h and 20h entered vectors 2 and 3. Their timing,
cause and acknowledgement are not established; the evaluator still rejects
these enabled sources by default. Writing FFFFh through 63900000h before
enable did not distinguish the single-source results. That word remains
unsupported, not a NOP.

The unchanged original IMA initializer returned AAh, 55h, 55h, 55h on the
physical card. Subsequent synthetic read-only programs recovered all 40 X-RAM
and 91 Y-RAM words initialized by that packet; all 262 bytes matched a projection
saved before the hardware run. The original packet, checksum and program ID
were retained byte for byte. The read-only programs did not rewrite the data
RAM they inspected. This also directly measures the initialized data surviving
replacement of code RAM in this sequence.

That comparison explicitly used an untimed projection with no events from
sources 10h/20h. It validates these initialized words and the sampled mailbox
handshake, not complete peripheral IRQ behavior, codec execution or audio.
Default inspection of the original packet still stops at PC 100h because
those sources remain enabled and unmodeled. No original firmware is included
in these synthetic fixtures or modified to bypass that stop.

## Recurring sources 10h/20h in the idle card

Single-source programs counted entries in X RAM[0] and then stopped the
processor. A new read-only program recovered the 16-bit count. Each handler
reads that word, adds one and writes it back; its count does not rely on
accumulator context surviving RTI. Both uploaded programs were read back
before running. No PCM stream or DMA transfer was started.

The host records its 24-bit PM timer immediately before sending the final
70h RUN and C0h STOP command bytes. Its nominal frequency is
[3,579,545 Hz](https://sources.debian.org/src/linux/4.9.25-1/include/linux/acpi_pmtmr.h/).
The measured interval includes main-DSP command processing, CSP startup and
interrupt-phase effects; it is not an exact count of core clock cycles.

Both sources recur while foreground code advances between entries.
Requested waits of 1 ms and 5 ms gave approximately 3.018 ms/134 entries
and 7.012 ms/310 entries, respectively. Standalone DSP commands 41h/42h
setting 8000 or 44100 Hz did not materially change these idle observations.
This does not establish their behavior during active playback/capture.

Longer 100 ms and 600 ms requested waits gave 4501 and 26555 entries for
both sources. The difference reduces shared boundary overhead:

| Enable value / vector | Count difference | PM tick difference | Differential entries/s |
| --- | ---: | ---: | ---: |
| 10h / 2 | 22054 | 1789981 | 44102.862 |
| 20h / 3 | 22054 | 1789974 | 44103.035 |

These are approximately 44.1 kHz sources in this tested configuration.
Their relative phase, simultaneous-source priority, data registers and
acknowledgement semantics remain undetermined. No ST18933/40 serial-port
map or ADC/DAC direction is substituted from this frequency alone.
Default evaluator execution therefore still rejects these enabled sources.

On 2026-12-24, separate vector-2 and vector-3 handlers incremented X RAM[0]
and X RAM[1] during the same stopped-after-measurement interval. With both
sources masked, each counter stayed zero. At approximately 32.0 ms, either
source alone produced 1413 entries and both together produced 1413 entries
each. Reversing the order of the four measurements produced the same counts.
At approximately 602.1 ms, the two enabled together produced 26554 entries
each, while the isolated sources produced 26555 and 26554 entries. Using the
short and long dual-source intervals, each counter advances at approximately
44101.8 entries/s after differencing the host PM-timer measurements.

The [paired timing fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-paired-irq-timing.json)
retains all 24 uploaded and read-back programs, individual counts, PM ticks,
source hashes and program-RAM restoration results. These idle-card observations
show that both sampled handlers receive service when enabled together. They do
not determine event priority, nesting, relative phase or active-audio behavior.
The difference from the previous single-source estimate includes measurement
boundaries and does not establish a change in source frequency.

A separate bounded event-log probe recorded the first 16 interrupt-handler
entries in X RAM. With both sources enabled, the recorded sequence was
2, 3 repeated eight times. With only one source enabled, every entry was its
corresponding vector. With both masked, the initialized log stayed intact.
The dual-source sequence was the same when the vector-3 handler appeared
earlier in program RAM and the host measured the configurations in reverse
order. Both complete groups and the individual uploaded programs are in the
[vector-order fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-irq-order.json).
The event log establishes this observed service order, while simultaneous-arrival
priority, nested interrupt rules and the physical signal phase remain unresolved.

An intermediate swapped-layout attempt stopped during upload verification of
its third sampling program. Its program RAM was restored on the first attempt
and the card returned to its idle state. The incomplete attempt is retained in
the research capture and excluded from the complete fixture.

Further idle probes did not identify 63900000h. They compared numeric
register readbacks, sampled external conditions, mixer IRQ status and
secondary DMA request status, including original SET/CLR preparations and
68800030h/68803030h control settings. The host-line tests masked only the
card's DMA1/5 and never programmed a DMA address/count or enabled a transfer.
SET B followed by 63900000h, an immediate FFFFh transfer to B followed by
63900000h, and SET A followed by 62900000h also did not materially change
the recurring-source frequency or the sampled foreground execution rate.
This does not exclude effects in an active audio/DMA or other processor
state. The instruction remains unsupported, not a NOP.

Eight register-only programs on 2026-12-25 test 63900000h while a mailbox event
is pending. Four masked output reads coalesce before vector 4 executes the
candidate and releases source 80h. SET B, CLR B and B=0080h produce the same
read sequence as the control, 20h four times followed by 21h, 22h and 23h.
Four masked command writes likewise coalesce before vector 5 executes the
candidate and releases source 40h. SET B, CLR B and B=0040h preserve the
control sequence 20h, 21h, 20h. Each releasing handler restores B to 0020h
before enabling service. The sampled pending event survives every candidate.

The [pending-event transfer fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-transfer-pending.json)
records all eight programs and 60 host operations with pre-execution predictions
and capture/source hashes. Every program passed code readback. All 2048 program-RAM
bytes were restored on the first attempt, followed by CSP 1.0, EMU8000 and mixer
restoration. These observations are separate from the evaluator comparison count. The
destination and complete semantics of 63900000h remain unresolved, and both
diagnostic implementations continue to stop at that instruction.

A separate 2026-12-24 idle-card experiment initialized X and Y RAM words
0 through 3 to distinct values, loaded B with 5AA5h, executed the candidate
instruction and copied the eight locations to a separate X RAM readback
window. The baseline, 63900000h with direct fields 0, 1 and 2, 63800000h,
and 62900000h retained every sampled X/Y value. Known writes of B to X[0] and
Y[0] changed only the targeted word to 5AA5h, validating both readback paths.
The [transfer RAM fixture](../../tests/sound/sb_dsp_lle/fixtures/ct3990-csp-transfer-ram.json)
preserves the 16 uploaded programs, observations and restoration evidence.
These samples do not identify the destination or behavior of the extended bit.
The tested programs modified internal data RAM. Its prior contents were not
saved, and program-RAM restoration does not restore those data words.

## Instruction-budget execution (2027-01-01)

`ct1748_exec_advance(exec, budget, &executed)` advances the measured diagnostic
machine by at most `budget` instructions. Each successful call retains the
registers, RAM, FIFO and sampled multiplier history for its next invocation.
Budget exhaustion returns success with the completed instruction count. A zero
budget on a healthy instance returns zero completed instructions. A taken-in-place
foreground branch counts once and ends the call early. A multi-instruction loop
continues until its budget is consumed. Both pointers are required, and an
execution failure retains its original diagnostic reason and the count of the
completed prefix. The existing `ct1748_exec_run` entry continues to use its
stable-state and instruction-limit contract.

Each executed self-branch also updates the diagnostic FIFO separation marker
and multiplier history. `ct1748_exec_run` stops after the first taken-in-place
branch, while subsequent `ct1748_exec_advance` calls each execute it once.
Consequently, a host event injected at either boundary can encounter different
diagnostic separation states. A synthetic FIFO/mailbox regression checks these
boundaries; it assigns no hardware duration to the branch or event.

`ct1748_c_advance_py` exercises the 1,535 captured programs using single-instruction,
two-instruction and mixed instruction budgets. It compares the program counter
and initialized output latch at each slice boundary, then checks settled host-read
behavior against the Python reference. Additional cases cover zero budgets,
invalid pointers, exact code-end boundaries, repeated loops, persistent errors
and interrupt validation after a pause. This entry establishes instruction-level
continuation. Hardware clock timing, live-device scheduling and codec audio
remain open work.

## Deferred host-event execution (2027-01-01)

`ct1748_exec_begin_host_exchange` and `ct1748_exec_begin_host_read` apply the
existing stable-boundary mailbox transitions and return before executing an
instruction. An enabled exchange selects vector 4, and an enabled output read
selects vector 5. A successful begin-read returns the captured old output latch.
Masked events retain their existing coalescing and measured return-sequence
rules. A new host event during an active handler retains the nested-event error.

`ct1748_exec_handler_active` reports whether the handler still owns the saved
foreground return address. Callers can inspect this state and the output latch
between calls to `ct1748_exec_advance`. Returning through a measured RTI sequence
clears the active state after any supported pending event has completed. The
query reports masked pending events as inactive, since they have not entered a
handler. Zero instruction budgets preserve a paused handler.

The existing synchronous host functions use the same begin transitions and run
the enabled handler with their original instruction limit. A synchronous read
writes its caller's output only after successful execution, including when a
zero limit or unsupported handler instruction causes failure.

`ct1748_c_host_events_py` replays the complete captured reads, commands, data-only
events and host sequences through single-instruction and mixed-budget handlers.
It compares PC, initialized output and active-handler state against the Python
reference at each slice boundary. Pointer, masked-event, nested-event, zero-budget
and failed synchronous-read cases exercise the API boundary. These are untimed
execution-interface checks using the existing hardware observations.

## Encoded program RAM input (2027-01-01)

`ct1748_exec_create_encoded` accepts 4 through 2048 program RAM bytes in
four-byte-aligned lengths. The caller supplies the code after stripping any
container and the packet's four-byte checksum/program-ID trailer. Destination
bits 0 through 7 take encoded bits 5, 4, 7, 6, 1, 0, 3, 2. Four decoded bytes
form a little-endian instruction word. Creation retains a private decoded copy
and accepts an unaligned input address. The decoded-word constructor keeps its
existing contract.

`ct1748_c_encoded_py` exercises all 256 input-byte values, both RAM-length
boundaries, invalid pointers and lengths, source-buffer lifetime and the complete
captured host traffic for all 1,535 reference programs. The new entry feeds the
same measured diagnostic executor and its execution, host-event and error APIs.

## Current-source diagnostic-core regression (2026-12-31)

The current source was rebuilt with the Windows CMake/Ninja test project while
the configure, build and CTest processes were each restricted to logical
processors 12 and 13 (affinity mask 0x3000). CTest ran the four registered
CT1748 Python tests: ALU vectors, hardware fixtures, supported-subset limits
and rejected encodings. All 4 passed. The test DLL
`build/current-csp-check-20261231/cmake/libct1748_diag_core.dll` was 51,910
bytes with SHA-256
`85eb243e9ae7ea95a57ad11b5055c5ac53d01d9cfa1cd27430c411781478595a`. A
separate direct-GCC build was 46,529 bytes with SHA-256
`50fddab9cc3faca3029b0e3b066f0c61a6086646785b8bf5b3312a95184225f3`; these
are distinct build outputs. The CTest log is retained under the ignored build
directory at `build/current-csp-check-20261231/affinity-build-and-tests.log`.

A second CMake/Ninja build enabled GCC `-Wall -Wextra -Werror -fanalyzer` and
re-ran the same four tests with the same CPU affinity. Configuration, build and
CTest all exited successfully, with 4/4 tests passing. Its DLL was 46,529 bytes
with SHA-256
`09794641b242ef6314a740be96e767d93158f5f0783ca4c246e8ad701cbba4a1`;
the corresponding log is
`build/current-csp-check-20261231/affinity-analyzer-build-and-tests.log`.
An additional UBSan attempt stopped at CMake's compiler check because the
installed toolchain has no linkable `libubsan` (`ld.exe: cannot find -lubsan`),
so no UBSan test result is claimed.

This validates the measured, untimed diagnostic subset only. It does not add
CSP execution to the live sound-card path or validate codec audio.

Two incomplete attempts (a missing command reply and an initialization
failure before rate commands) were recovered and excluded from the timing
fixture. Final checks verified restored program RAM, saved mixer bytes and
loaded SBAWE/EMU8000/CSP drivers. These observations do not add a runtime
CSP execution core or validate codec audio.

The same CMake project was then configured with the eight staged original DSP
ROM files and the three original CSP packets. All 39 registered CTest cases
passed under the same 0x3000 affinity: seven core/diagnostic tests, 29 DSP and
firmware cases, and three CSP upload, checksum/program-ID and code-window
readback cases. The CSP packet cases verify transport and host-memory behavior
through the original DSP/8052 path. They do not execute the signal-processing
programs or validate mu-law, A-law or IMA audio decoding. The complete test log
is retained at `build/current-csp-check-20261231/affinity-build-and-tests.log`.

## Randomized mailbox-state differential check

A fixed-seed software-state regression replays each of the 1,103 captured instruction cases into twelve fresh C/Python diagnostic instances. Each supported initial state receives up to 24 deterministic randomized run, mailbox exchange, host read or data-write operations, comparing return status and reason, program counter, host-read byte and output-latch initialization/value. A matching rejection ends that trial.

On 2026-12-31, seed `0x174813` compared 317,664 operations over 13,236 instances with no state or error-reason mismatch. CMake registers this as `ct1748_c_randomized_parity_py`; all 39 tests in the isolated CSP/DSP regression project passed with configure, build and CTest process affinity verified as mask `0x3000` (logical processors 12 and 13). The result compares the native diagnostic evaluator to the current Python reference on the captured subset. It does not validate unmeasured hardware semantics, cycle timing, CSP audio or codec processing.
