# IRQ0PROB: PC-98 stale IRQ0 probe

A real-hardware test for 86Box issue #10033 (Steam Heart's has no sound
effects). It checks whether writing a PIT counter 0 control word drops an
IRQ0 request that is already waiting in the master 8259.

- The uPD71054 and uPD8259A datasheets say the request survives a mode 2
  control word (34h). Mode 2's initial OUT is high, and the 8259's IMR "has no
  effect on the IRR".
- NP2kai, and 86Box with the fix, drop the request.

Steam Heart's PCMDRV only works if the request is dropped.

## Build

    nasm -f bin -o IRQ0PROB.COM irq0prob.asm

The source uses 8086 instructions only, so the program runs on any PC-98.

## Run

1. Copy `IRQ0PROB.COM` to a DOS disk.
2. Run it from the DOS prompt on the real machine. Running it right after a
   cold boot is best.

The program uses only PIT counter 0, IRQ0 and int 08h, and puts all three back
when it exits. It takes well under a second.

Photograph the whole screen and report the machine model and CPU, and whether
the machine has a sound board.

## Output

    At start: IMR=7D IRR=01 (IRR bit 0 = 1)
    Test                 (b a n) x4
    T1 nothing           111 111 111 111
    ...

The "At start" line shows the state the BIOS and DOS left. IRR bit 0 = 1 means
the stale request already exists at the DOS prompt.

Each test runs four times. Every trial prints three digits:

| Digit | Meaning |
|---|---|
| b | IRR bit 0 after the setup step, which recreates the BIOS state (mode 0, short count, terminal count with IRQ0 masked). This should be 1; if it isn't, the setup failed and the trial means nothing. |
| a | IRR bit 0 after the test action, with IRQ0 still masked and IF=0. |
| n | Number of IRQ0 interrupts taken in the ~150 us after IRQ0 is unmasked. |

### Tests

| Test | Action | Datasheets predict | 86Box with fix / NP2kai |
|---|---|---|---|
| T1 | nothing (control) | 111 | 111 |
| T2 | 34h + count FFFFh (what PCMDRV writes) | 111 | 100 |
| T3 | 34h only | 111 | 100 |
| T4 | 36h + count FFFFh (mode 3) | 111 | 100 |
| T5 | counter latch command 00h | 111 | 111 |
| T6 | 30h only (mode 0: OUT goes low) | 100 | 100 |
| T7 | count write in mode 0 (OUT goes low) | 100 | 100 |
| T8 | unmask IRQ0 with IF=0, then 34h + count (PCMDRV's order) | 111 | 100 |

T1 checks that the setup works. T6 and T7 check that dropping OUT0 clears the
request.

How to read the results:

- **T2, T3, T4 and T8 show `100`:** real hardware drops the request on the
  control word. That supports the 86Box fix.
- **They show `111`:** real hardware keeps the request, matching the
  datasheets. The fix would then be a game-specific workaround, and something
  else on a real machine would have to explain why Steam Heart's works there.

## Results in 86Box (PC-9801DA, Steam Heart's MEGDOS boot disk)

Without the fix (upstream master a8b3f3d):

    At start: IMR=7D IRR=01 (IRR bit 0 = 1)
    T1 111 x4  T2 111 x4  T3 111 x4  T4 111 x4
    T5 111 x4  T6 100 x4  T7 100 x4  T8 111 x4

With the fix (commit 5573a4c):

    At start: IMR=7D IRR=01 (IRR bit 0 = 1)
    T1 111 x4  T2 100 x4  T3 100 x4  T4 100 x4
    T5 111 x4  T6 100 x4  T7 100 x4  T8 100 x4

## Notes

- Delays use writes to port 5Fh, which take about 0.6 us on models that have
  that port. On models without it, the writes go nowhere and take one bus
  cycle. Every wait still exceeds the counts used: the setup's terminal count
  comes after about 30 us, and the shortest wait is over 1 ms.
- The count FFFFh written in T2, T4, T7 and T8 puts the first new pulse
  27-33 ms away. No fresh interrupt can therefore land in the 150 us window,
  and any IRQ0 taken there is the stale one.
- On exit, counter 0 goes back to mode 0 with count 0, the state the BIOS
  leaves. This recreates the stale request the BIOS normally leaves, so the
  probe changes nothing for later programs.
