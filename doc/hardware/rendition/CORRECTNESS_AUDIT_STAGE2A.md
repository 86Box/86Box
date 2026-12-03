# Stage 2A correctness audit — 19 November 2026

## Tested fixes and observations

| Finding | Reproducer | Corrective action | Result |
|---|---|---|---|
| Local DRAM arbitration incorrectly consumed for EPROM/MMIO | Compare `row_misses` before/after EPROM fetch | Bypass local DRAM timing for non-local addresses | PASS |
| ICache tag hits despite documented ICacheOff=1 at reset | Bound-RISC fetches before/after Flag[3] changes | Default bypass and dynamic toggle invalidation | PASS |
| Partial bus reservation on a failed/overflowing request | Request near `UINT64_MAX`; compare fabric bytes/counters | Clone-before-commit transaction | PASS |
| Detach of RISC-only binding leaves dangling timing callback | Bind RISC without memory observer; detach | Clear independently of observer attachment | PASS |
| CPU/PCI shared line-buffer tags did not exist | RISC load then PCI read in same 16-byte region | Optional single shared buffer, invalidated on writes | PASS |
| Randomized timing determinism / memory coherence | 8000 requests with dual-fabric oracle | Identical schedule and authoritative bytes | PASS |

The initial independent stress test produced different invalidation counters because only one fabric was attached to memory. The test now performs the same initial invalidation for the unbound reference fabric, making the comparison meaningful.

## Scope limits

The tests validate the **software scheduling and memory correctness contract**, *not* Rendition hardware timing. A tag hit does not cache or return data; all reads complete through `rdv_memory_read`. This foundation cannot yet distinguish read-cache payload state from memory state or prove SGRAM/SDRAM bus efficiency. See `STAGE2A_MEMORY_FABRIC.md`.
