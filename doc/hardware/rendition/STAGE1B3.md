# Stage 1B-3 — RISC issue and pipeline scheduling

**Historical checkpoint:** This document preserves its original stage scope. Statements about absent rasterizers, cache/board facilities or untested integration are not the current feature inventory. See [RENDERER_CAPABILITIES.md](RENDERER_CAPABILITIES.md) and the current [validation ledger](VALIDATION.md).

**Engineering status:** E1/F2 for the scheduling policy, E2/F2 for the
narrow documented V2200 multiplier and delay-slot requirements, E0/F2 for
externally supplied test latency. No complete 86Box GPU bridge exists.

## What is implemented

1. **W single-commit:** W clears after successful retirement; an X2 memory
   wait can never cause the same instruction to retire again.
2. **X2 ownership and backpressure:** instruction memory operations request
   one latency grant, record the ready cycle, and block younger X1/D/F
   until their data is available. Older W still retires. A data wait
   returns `RDV_STALL_MEMORY` and increments `data_wait_cycles`.
3. **Independent instruction fetch:** F waits for a scheduled fetch without
   stopping X1/X2/W. The host can inject wait clocks using a callback.
4. **F/D/X1 launch:** scalar multipliers have one interlocked result delay;
   vector multipliers occupy X1's launch slot for two clocks, with the odd
   result available a clock later. See SPEC §2.3 p8. Hardware behavior
   under contention remains unverified.
5. **Special-register hazards:** diagnostic checking tracks issued
   instruction distance. Memory/fetch bubbles do not count as independent
   instructions. Timing within the actual pipeline remains an E1 model.
6. **Delayed branches:** taken branches preserve PC+4 as the delay-slot
   instruction even if its fetch is outstanding. The target fetch follows
   the delay slot. The prohibition against branches/jumps in a slot is
   enforced even after arbitrarily many fetch waits.
7. **FIFO backpressure:** an output FIFO filled after decode can still stall
   the writeback instruction, rather than faulting or losing its value.
8. **Retry-safe input collection:** input FIFO pops are rolled back if
   collecting a multi-source instruction fails at issue.

## Latency contract

The callback signature is in `include/rdv2x/timing.h`:

```c
rdv_result timing(void *user, const rdv_timing_request *req,
                  uint32_t *additional_cycles);
rdv_risc_bind_timing(&gpu.risc, ctx, timing);
```

`kind` identifies instruction fetch, read, write, or prefetch. A zero
additional-cycle return completes within the request clock; N means N
subsequent clock ticks elapse before completion. The callback is called
once for each *accepted* request, not once per waiting clock. It must
return `RDV_OK` or a persistent error; temporary stalls on callback setup
are not part of this interface. Excessive delays (>1,000,000) are rejected.

**The callback does not implement or imply chip cache timing.** All real
cache tags/lines, DRAM wait states, PCI arbitration and DMA contention
belong to Stage 5 and must be hardware-calibrated.

## Verification

`tests/test_stage1b3.c` exercises latency injection, retirement count,
interlocks, FIFO backpressure, 0..7 wait-cycle branch matrices,
slot illegality, and uncalibrated scheduling counters. Run from the 86Box source root.

```sh
cmake -S src/video/rendition/v2x00 -B build/rdv2x -DBUILD_TESTING=ON
cmake --build build/rdv2x --parallel
ctest --test-dir build/rdv2x --output-on-failure
python3 scripts/rendition/verify_evidence.py
```

## Single-clock trace inspector

Build the optional `rdv2x_trace` executable with the standalone module.
It accepts **raw BE32 RISC code**, not ELF `.UC` files, and explicitly
requires a start address. Its CSV is useful for reviewing bubbles,
retirement, fetch requests and branch slots:

```sh
./build/rdv2x_trace --raw tests/fixtures/add_halt_be32.bin \
    --cycles 100 --start 0 --fetch-wait 2 --data-wait 3 > trace.csv
```

`--rom <genuine_128k.bin>` optionally maps an externally supplied 128 KiB
RISC EPROM image. No synthetic ROM is generated, and this does not make
an incomplete device bootable. The supplied fixture is a synthetic *test
program*, not a Rendition BIOS or reference code.

## Unresolved concerns and planned tests

- Physical V2100 variant may differ from V2200.
- No I-cache / D-cache, line refill, fetch-prefetch timing or burst merging.
- No real structural arbitration between graphics, DMA and CPU.
- Vector ALU throughput beyond multiply and true dual-operation scheduling
  are not modeled in hardware clock detail.
- Memory callbacks and RAM access are functional; asynchronous external
  callback rollback and MMIO retry semantics need further integration tests.
- Unsupported graphics opcodes remain explicit errors, not no-ops.
- No claim of microcode-level or hardware-cycle conformance.

## Sources

Primary: *V2200 Technical Specifications (including RISC Programming)*,
1159-001, Rev B (January 1998), §2.3 pp8-9, §2.5 p11, §2.12 p24,
§3.1 p25. Other source/patent registrations remain in `evidence/`.
