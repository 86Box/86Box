# Creative CT1748 CSP and ASP

CT1748 is the separate Creative signal-processing device associated with the CSP or ASP path. It is distinct from the CT1741 host DSP and from the AWE32 EMU8000 synthesizer. The reverse-engineering work combines host-window measurements with an independent diagnostic executor. It does not claim that the ordinary upstream SB backend currently runs the complete CSP algorithm.

## Host window

Physical CT3990 tests establish a 2,048-byte host window and staged 32-bit lane submission. The host writes byte lanes into a current word. The model commits the word only after the observed submission condition is met. Reading also distinguishes fetching a new word from peeking at the currently latched word. The `83h` action advances the address. Related `81h` and `82h` accesses can observe the latch. Address reset selects the starting lane and does not itself fetch a new word.

An implementation that fetches implicitly on every address write shifts the first read. The main DSP reset preserves the window rather than clearing all CSP RAM. These observations define the host path and do not establish the size of every internal program, X, or Y memory.

## Mailboxes and processor visibility

When the processor is stopped, XDATA `80h` accepts host input data and `81h` accepts host input commands. They do not overwrite an output latch already published by the processor. Independent diagnostics read processor E-space `808h` as `data | (command << 8)`, and a write to `808h` publishes its low byte to the host.

The experimental backend describes host-window behavior separately from complete CSP algorithm execution. Its default data-mailbox value is `FFh` when no processor output is available, and unsupported command semantics remain explicit. Diagnostic instruction execution establishes the tested cases. It does not establish that the ordinary sound-card path can execute every uploaded algorithm.

## Diagnostic execution evidence

The local physical reference contains 1,103 independent diagnostic programs and 20 separate host-timing observations. The programs cover measured immediate transfers, A/T/B moves, selected arithmetic and logic operations, saturation, conditional branches, CCR behavior, direct and indirect output, and selected X/Y RAM operations. The timing observations are not counted as instruction comparisons.

The architecture permits an instruction to combine an arithmetic result with a memory operation. A store-and-clear case writes the pre-operation A value while the arithmetic result clears A. The executor samples input buses before committing outputs to preserve that order. Measured CCR examples include `087Fh` for zero, `817Fh` for `8000h`, and `077Fh` for a saturated `7FFFh + 1` case. Those values describe the tested preconditions rather than a complete truth table.

Interrupt diagnostics show that an `688Exxxxh` family update uses `new = (old & ~mask) | (value & mask)` for the eight-bit enable field. A selected bit permits mailbox requests to vector 4. Repeated writes to `81h` can create separate events even when the command byte is unchanged. Pending requests, source masks, global enable, and return order remain separate state.

## Evidence boundary

The measured peripheral and executor sources are `src/sound/ct1748.c`, `src/sound/ct1748_alu.c`, and `src/sound/ct1748_exec.c` in the separate experimental SB/CSP research tree at commit `c8a4a58f20a22405c90bd9938c87be2d5a40d2aa`. These paths are recorded as experimental provenance because they are absent from this upstream checkout. The fixed upstream/master baseline `1489f06a74c58a7e3d15dde90370349bb117bd15` has no complete CT1748 CSP execution backend. The historical 1,103-program result covers the tested instruction and mailbox behaviors. It does not establish full algorithm coverage, every ASIC revision, or cycle-accurate nested-interrupt timing.

## What remains open

- The ordinary sound-card path still needs an integration design that gives firmware ownership of input, output, DMA, mailbox, and reset events.
- Untested instructions, all peripheral address maps, and complete nested interrupt timing remain open.
- Analogue accuracy and physical clock-domain relationships were outside this campaign.
