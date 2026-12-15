# I-O DATA SC-98II SCSI

The PC-98 C-BUS SCSI adapter is available as **I-O DATA SC-98II SCSI** (`iodata_sc98`). It has its own WD33C93B controller model (`wd33c93b_t` in [`src/scsi/scsi_wd33c93b.c`](../../src/scsi/scsi_wd33c93b.c)); it does not use the legacy WD33C93/WD33C93A model retained by the other SCSI adapters. The adapter keeps its existing internal identifier for saved-configuration compatibility. The separate legacy controller source and header are unchanged.

The board layer models indirect register decoding, ROM paging, IRQ routing, the C-BUS DMA gate, and the base+6 protected-mode byte FIFO. The controller layer remains a register/protocol model, not a circuit-level or cycle-accurate WD33C93B. Its implemented scope and limits are listed below.

## ROMs and configuration

The generic device list hides the card when none of its supported option ROM files are installed, so at least one of these 8 KiB dumps must be present under an 86Box ROM directory:

| Selection | ROM path |
| --- | --- |
| SC-98II BIOS 1.07 (default) | `roms/scsi/iodata/sc98/SC98BIOS.107` |
| SC-98II BIOS 1.03 | `roms/scsi/iodata/sc98/SC98BIOS.103` |
| SC-98II BIOS 1.07 + DIV0 (third-party) | `roms/scsi/iodata/sc98/SC98BIOS_DIV0.107` |

The BIOS 1.07 image exercised in end-to-end validation has SHA-256 `65eeea571bcaf9048941eaa833cbf3955e87eeb83b467ba91bf0a253178689d3`. BIOS 1.03 (`72e3359ec5868e6dc65853a21238dbdd8c511955f55b54f956dd33cf8b116553`) and the patched 1.07+DIV0 image (`111558f1e422cd5fe0d3ad23e171a8a5c89acdc1d551100501edf5696d948512`) use the same loading path and are covered by the native selection/mapping tests, not by separate guest end-to-end runs. The DIV0 variant adds an MCtek large-disk patch; it is third-party firmware, not an I-O DATA release. ROMs and the original vendor driver are not part of the source patch. The ROM paths and legacy configuration key names are unchanged.

| Setting | Choices | Default |
| --- | --- | --- |
| BIOS ROM (8 KiB) | 1.07, 1.03, 1.07 + DIV0 (third-party) | 1.07 |
| BIOS address | None, D0000h, D2000h, D4000h, D6000h, D8000h, DA000h, DC000h, DE000h, E8000h, EA000h, EC000h, EE000h | DC000h |
| I/O base | 0CC0h, 0CD0h, 0CE0h, 0CF0h | 0CC0h |
| IRQ | 3, 5, 6, 9, 12, 13 | 5 |
| Host SCSI ID | 0–7 | 7 |
| DMA channel | 0, 2, 3 | 0 |

With BIOS address set to None, the board still initializes its controller registers, IRQ, DMA and FIFO, but allocates no option ROM mapping. It therefore provides no guest firmware services until software loads a suitable driver or ROM itself. This is selectable once any one supported ROM file is installed. Initialization rejects an unaligned base, a nonzero invalid ROM range/alignment or an out-of-range IRQ, host ID or DMA channel. The adapter implementation is in [`src/scsi/scsi_iodata_sc98.c`](../../src/scsi/scsi_iodata_sc98.c).

## WD33C93B controller model

The register model is based on the Western Digital *WD33C93B* data manual (1993 databook, chapter 24), rather than treating the B as an alias for the A. Its public contract is in [`src/include/86box/scsi_wd33c93b.h`](../../src/include/86box/scsi_wd33c93b.h).

### Advanced operating mode and RAF

- Writing Own ID (address 00h) supplies configuration; the soft reset command (00h) latches it. EAF (`08h`) selects the advanced feature set shared with the A. RAF (`20h`) is tracked separately and makes `wd33c93b_really_advanced()` true only after it is latched; it is not inferred merely from using the B class. A-level and reserved use does not acquire the B-only fault behavior.
- In latched RAF mode, a soft reset exposes a microcode revision in CDB1. The value is the model constant `01h`, explicitly **not** a value measured from a physical chip; the manual does not publish it. Without RAF this CDB1 write is omitted. Reset reports CSR 01h when advanced features are enabled and 00h otherwise.
- `wd33c93b_wire_fault(wd, WD33C93B_FAULT_PROTOCOL)` is a deterministic protocol-fault stimulus for an active data transfer. In latched RAF mode it aborts the transfer, drops the internal FIFO, releases the bus and reports CSR 25h (`PROTOCOL_ERROR`), retaining the count of bytes not yet transferred over SCSI. It returns zero without changing state when RAF is off or no DATA IN/OUT transfer is active. Noise is injected explicitly; ordinary transfers do not invent REQ/ACK errors, and this is not a probabilistic physical-bus error model.
- A and B both share advanced features such as unknown-group CDB sizing; those are not presented as B-only additions.

### Fast synchronous timing

- Synchronous Transfer (register 11h) selects asynchronous data for offset 0, synchronous offsets 1–12, and leaves offsets 13–15 inactive as undefined/reserved encodings. TP (`bits 6:4`) yields 8 cycles for encodings 0 and 1 and 2–7 cycles for encodings 2–7.
- FSS (`bit 7`) doubles the timing rate only for synchronous transfers with a 16–20 MHz input clock and the FS divide-by-four selection latched from Own ID. `wd33c93b_fast_sync_active()` reports that conjunction. The core computes internal cycle time, byte time and programmed rate with `wd33c93b_transfer_cycle_ps()`, `wd33c93b_transfer_byte_ps()` and `wd33c93b_transfer_rate_kbps()` (decimal kB/s). For example, 20 MHz with FS÷4, TP=2 and FSS=1 gives 50 ns per internal cycle, 100 ns per byte and 10000 kB/s; with FSS clear it gives 5 MB/s.
- These timing properties describe the programmed synchronous transfer capability. The shared bus backend remains a synchronous functional protocol engine; this is not a nanosecond-accurate REQ/ACK waveform scheduler or a wall-clock throughput benchmark. FSS does not speed up asynchronous transfers.

### Queue tags

- Queue Tag (register 1Ah) is read/write on the B model. The previous A model treats it as read-only. Destination ID `bits 4:3` select no tag, simple (`20h`), head-of-queue (`21h`), or ordered (`22h`).
- A Select-And-Transfer with ATN sends Identify followed, when tagging is selected, by the tag message type and then the Queue Tag register byte. The transfer is paced across actual message-out REQ/ACK phases on the shared bus, not placed into the CDB or copied directly into a device buffer. For the tag case the bus helper holds message-out open long enough for all three bytes. `scsi_bus_t.msgout_expected` is opt-in and zero for every other controller, preserving their existing message length behavior.
- `wd33c93b_expected_identify()` and `wd33c93b_queue_tag_message()` expose the Identify XOR and message encoding. `wd33c93b_tag_matches()` compares a tag with the register; the model does not itself fabricate an inbound queued transaction. The scope is outbound tagged selection on this single-command bus: there is no concurrent queued-I/O scheduler, target-role RAT/WFSR receive path, or full tag-mismatch/reselection state machine.

### Internal FIFO status and Set IDI

- The controller's own 12-byte staging FIFO is distinct from the SC-98II board's 64 KiB ring. DBR in ASR says data is available for reading or that space exists for writing. In the B status view FFE (ASR bit 2) is direction-dependent: on an incoming data phase it accompanies DBR when all 12 bytes are buffered; on an outgoing phase it marks an empty write FIFO. Reading or writing DATA updates DBR/FFE. Reads accept polled bytes and DMA bursts; SBT and asynchronous accesses remain polled. Outgoing DATA writes are flushed on each write, so the outbound empty flag is observable but the full eleven-byte no-poll programming pattern is not claimed as supported.
- Command 0Fh (`SET_IDI`, also accepted with SBT) sets Control.IDI without disturbing the active transfer or an unread reset interrupt. This implements the Level I request to arm the intermediate disconnect interrupt; it does not claim a complete overlapped multi-target resume implementation.
- Transfer Pad (21h), withdrawn on the A/B, is rejected as an invalid command (CSR 40h), as are the unimplemented target-role commands. The model implements the initiator select/SAT/Transfer Info operations needed by the adapter and its tests; the complete handbook command set is not present.

### Known simplifications

The independent core is a tested functional subset, not a drop-in replacement for every WD33C93B firmware. In particular: multiple completion reasons use the inherited interrupt gating/queue structure, not a strict single hardware CSR latch (software must still obey the handbook rule against issuing another Level II command while INT is pending); Abort is simplified; target mode, reselect/receive tag comparison (CSR 26h/27h), RAT/WFSR/Send/Receive commands and WD-bus direct-buffer mastering are not implemented. Unsupported encodings keep their register readback but do not drive the host DMA engine. These boundaries are intentional; passing the protocol tests below is not a claim of complete B silicon compatibility.

## Board implementation

- **Register access.** Base+0 selects a controller register; base+2 reads or writes it. Addresses at or above 20h select board registers. Register 33h reports host ID and IRQ code. Register 30h holds board control bits: software reset, interrupt enable and ROM bank. Writing 0Ch to configuration gate 50h opens the BIOS probe and reports board status 37h as ready. Reset sets 37h to 02h.
- **ROM.** When an option ROM is mapped, its two 4 KiB banks occupy the configured window. Bit 6 of board control 30h selects the bank; switching invalidates affected translation and executed-code caches. Reset restores the first bank. With BIOS address None, bank writes update the board register but do not install, switch or invalidate a ROM mapping.
- **DMA gate.** Reads from base+4 return the selected channel. Writing 01h opens the C-BUS DMA gate and services controller data requests through that channel; writing 02h closes the gate and stops its service timer. The default path reaches the guest buffer through the normal PC-98 DMA controller.
- **FIFO / protected-mode reads.** Register 37h bit 2 enables the board byte FIFO at base+6 and bit 0 reports a byte available. With that bit set and the DMA gate closed, incoming SCSI DATA IN is accepted by the B transfer engine into a 64 KiB board ring instead of the guest DMA channel. Base+6 pops bytes in order without changing the controller's indirect address. The terminal interrupt remains pending until software has read the last captured byte. A new controller command or reset discards unread data and clears deferred completion. Incoming DATA IN only is captured here; outgoing data, command and message phases retain their normal behavior.

The board-specific registers are modelled for accesses made by the tested BIOS and driver. They are not a complete reverse-engineered register specification or cycle-accurate reconstruction of the original board.

## Disk geometry

The SC-98II option ROM does not translate an arbitrary DOS partition layout. Its disk initialization uses **8 heads and 32 sectors per track** and derives the cylinder count from reported capacity. A disk prepared for another geometry can boot to a blank screen because the ROM reads the partition entry at the wrong LBA even when sector transfers work.

For a boot-disk fixture the DOS test disk was reprovisioned to this geometry by relocating its partition data to LBA 256 and updating both the standard BPB and NEC extended hidden-sector fields. The source disk was left untouched. No geometry value is overridden in the model. The B regression uses a separate, explicitly generated RAW SCSI target whose first sector identifies the new test; it does not reuse screenshots from the earlier A milestone.

## Verification

Native controller tests cover the B contract independently of the board. Board tests compile the adapter against the new core and exercise register windows, reset/ROM banking, IRQ, DMA routing and FIFO ordering/defer/discard. From the repository root:

```sh
cmake -S tests/scsi/wd33c93b -B build/wd33c93b-tests -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/wd33c93b-tests
ctest --test-dir build/wd33c93b-tests --output-on-failure
cmake -S tests/scsi/sc98 -B build/sc98-tests -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/sc98-tests
ctest --test-dir build/sc98-tests --output-on-failure
```

Both configurations are run in Debug and Release. Controller tests report `WD33C93B: 3524 checks, 0 failures`; board tests report `SC-98II: 1081 checks, 0 failures`. The controller suite includes timing vectors at boundary clocks/divisors, FSS only in its valid mode, revision gating, Set IDI with pending DMA/IRQ, FFE direction transitions and 12-byte PIO drain, genuine shared-bus tag message traces (`Identify`, type, tag), RAF fault abort and non-RAF no-op, hard-reset preservation and invalid commands. It also checks the status after Select without ATN: success (`11h`), followed by service required for the command phase (`8Ah`, the `88h` base with MCI=010b). The base is not `80h`; the `80h`–`87h` range contains distinct reselection and disconnect events. The board suite includes routing a real controller DATA IN transfer into the board ring without altering programmed DMA mode bits. It also checks the three BIOS selections and their filenames, missing-file behavior, the None choices, and reset/ROM-bank writes with no mapping installed.

### End-to-end regression

A clean Release evidence build (`AUTOMATION=ON`, with no controller or board diagnostics enabled) was run offscreen with the PC-9821 AP2 machine, genuine SC-98II BIOS 1.07, I/O base `0CC0h`, IRQ 5, DMA channel 0 and host ID 7. Its SHA-256 is recorded with the regression evidence outside the source tree. The guest was a bootable NEC MS-DOS 6.20 floppy built from the original distribution disk with the original `ASPISC98.SYS` and a synthetic DOS ASPI regression probe. The probe is a test fixture, not part of the emulator or its normal test build. Both runs below returned to the `A:\>` prompt with `DONE`.

- **Normal DMA mode.** The original ROM/driver initialized successfully and the probe's HA inquiry returned `STAT=01`, `ID=07`, vendor `ASPISC98`, product `PC-98 SCSI I/F`. EXEC INQUIRY returned `STAT=01`, requested length `0024h` and data `00 00 02 02 1F 00 01 22`. EXEC READ10 (LBA 0, one block) returned `STAT=01` and first 16 bytes `53 43 39 38 49 49 2D 42 2D 43 4F 52 45 2D 30 31`, the ASCII `SC98II-B-CORE-01` preset in the generated target's first sector. This exercises the real firmware/driver path, controller command and data phases, target backend and PC-98 DMA transport.
- **Protected-mode board FIFO.** The probe invocation with `p` set board register 37h to `1Ch` (reported as `PIO/FIFO 37h=1C`) and used the driver's FIFO path. The same inquiry and READ10 results and nonzero sector prefix were returned. In a separate diagnostic run with temporary board logging (removed from the submitted source), the transfer recorded 512 FIFO captures and 512 host reads from base+6, ending with `remaining 0` and last byte `AAh`; no host DMA gate OPEN occurred during that capture/read interval. This checks data movement through the board ring rather than only the register readback.

These are emulated guest integration checks of the implemented paths, not measurements on physical WD33C93B silicon. The DOS firmware run does not exercise every B-specific addition; fast synchronous timing, outbound queue tags, FFE direction transitions, Set IDI and explicit RAF fault reporting are covered by the controller suite above. Earlier A-core screenshots are not used as evidence for this regression.
