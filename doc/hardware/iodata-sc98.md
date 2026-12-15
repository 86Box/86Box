# I-O DATA SC-98 / SC-98II SCSI

The PC-98 C-BUS SCSI adapter is available as **I-O DATA SC-98/SC-98II SCSI** (`iodata_sc98`). It combines the mainline WD33C93 SCSI controller with the SC-98 board’s indirect register decoding, ROM paging, IRQ routing, C-BUS DMA gate and on-board FIFO.

## ROMs and configuration

The card is hidden when neither option ROM is present. Put an 8 KiB dump at one of these paths under an 86Box ROM directory:

| Selection | ROM path |
| --- | --- |
| SC-98/II BIOS 1.07 (default) | `roms/scsi/iodata/sc98/SC98BIOS.107` |
| SC-98/II BIOS 1.03 | `roms/scsi/iodata/sc98/SC98BIOS.103` |

The runtime-verified image is BIOS 1.07, SHA-256 `65eeea571bcaf9048941eaa833cbf3955e87eeb83b467ba91bf0a253178689d3`. The 1.03 selection uses the same loading path; that image was not exercised during validation. The ROMs and the original vendor driver are not part of the source patch.

| Setting | Choices | Default |
| --- | --- | --- |
| BIOS ROM (8 KiB) | 1.07, 1.03 | 1.07 |
| BIOS address | D0000h, D2000h, D4000h, D6000h, D8000h, DA000h, DC000h, DE000h, E8000h, EA000h, EC000h, EE000h | DC000h |
| I/O base | 0CC0h, 0CD0h, 0CE0h, 0CF0h | 0CC0h |
| IRQ | 3, 5, 6, 9, 12, 13 | 5 |
| Host SCSI ID | 0–7 | 7 |
| DMA channel | 0, 2, 3 | 0 |

Initialization rejects an unaligned base, an invalid ROM range/alignment or an out-of-range IRQ, host ID or DMA channel. The implementation is in [`src/scsi/scsi_iodata_sc98.c`](../../src/scsi/scsi_iodata_sc98.c).

## Implemented behavior

- **Register access.** Base+0 selects a WD33C93 register; base+2 reads or writes its data. Addresses at or above 20h select the board registers. Register 33h reports the host ID and IRQ code. Register 30h holds the board control bits: software reset, interrupt enable and ROM bank. Writing 0Ch to configuration gate 50h opens the BIOS probe and reports board status 37h as ready. Reset sets 37h to 02h.
- **ROM.** The 8 KiB dump provides two 4 KiB banks in the window at the configured BIOS address. Bit 6 of board control 30h selects the bank. Switching invalidates the affected translation and executed-code caches so control flow can continue immediately after the switch. Reset restores the first bank.
- **DMA gate.** Reads from base+4 return the selected channel. Writing 01h opens the C-BUS DMA gate and services the WD33C93 data request through that channel; writing 02h closes the gate and stops the transfer service timer. The default path reaches the guest buffer through the normal PC-98 DMA controller.
- **FIFO / protected-mode reads.** Register 37h bit 2 enables the board’s byte FIFO at base+6 and bit 0 indicates that a byte is available. With that bit set and the DMA gate closed, incoming SCSI data phases (DATA IN) are captured in a 64 KiB on-board ring while the WD33C93 engine drains the SCSI transfer. Reading base+6 returns bytes in order without changing the WD33C93 indirect register address. The terminal interrupt stays pending until software reads the last captured byte. A new WD33C93 command or a board reset discards unread FIFO data and clears any deferred completion.
- **Other phases.** With FIFO mode clear, base+6 accesses the WD33C93 data register. Command, status, message and outgoing data phases use the existing controller behavior; the board capture described above applies only to incoming DATA IN. The WD33C93 core was not modified.

The undocumented board-specific registers are implemented for the accesses made by the tested BIOS and driver. This is a functional model, not a cycle-accurate reconstruction of the original board’s bus timing or complete FIFO hardware.

## Disk geometry

The SC-98 option ROM does not translate an arbitrary DOS partition layout. Its disk initialization uses **8 heads and 32 sectors per track** and derives the cylinder count from the reported capacity. A disk prepared for a different geometry can boot to a blank screen because the ROM reads the partition entry at the wrong LBA, even when sector transfers work correctly.

For the boot test, the DOS test disk was reprovisioned to the adapter’s native geometry: its partition data was relocated to LBA 256 and both the standard BIOS Parameter Block hidden-sector field and the NEC extended hidden-sector field were updated. The source disk was left untouched. With that fixture, the original BIOS loaded the DOS boot sector and system files, and the original driver loaded successfully. No geometry value is overridden in the adapter model.

## Verification

The production build compiled with `ninja -C build 86Box.exe`. No debugger hooks, diagnostic logging enables, temporary FIFO modes or changes to the common SCSI controller are required.

Native tests cover register access, configuration validation, reset/ROM banking, IRQ encoding and gating, the DMA gate, FIFO capture, ordering, wraparound, capacity handling, phase filtering, deferred completion and discard paths. They also check that writing the FIFO-enable bit does not alter the WD33C93 DMA mode bits already selected by software. Configure and run them standalone:

```sh
cmake -S tests/scsi/sc98 -B build/sc98-tests -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/sc98-tests
ctest --test-dir build/sc98-tests --output-on-failure
```

The test executable reports `SC-98/II: 1018 checks, 0 failures` in both Debug and Release builds.

### End-to-end tests

Tests ran on Windows with the SC-98/II BIOS 1.07 option ROM, an NEC MS-DOS 6.20 boot disk, and the original I-O DATA ASPI Manager for PC-98 version 1.06 (`ASPISC98.SYS`, 4355 bytes, SHA-256 `4f016e4014141ae661aa787490b62eb8038456b2aef3ac36542c52118296c62f`). The option ROM initialized the board at I/O CC0h, IRQ 5, DMA 0 and host ID 7. The unmodified driver printed its banner, installed as `SCSIMGR$`, and serviced real ASPI SRBs through its IOCTL entry point.

- **Default DMA path.** A guest ASPI client issued `SC_HA_INQUIRY`, `INQUIRY` and `READ(10)` for LBA 0. The HA reported ID 7, manager `ASPISC98` and identifier `PC-98 SCSI I/F`. The device INQUIRY data began `00 00 02 02 1F 00 01 22`; `READ(10)` returned 512 bytes beginning `EB 0A 90 90 49 50 4C 31 00 00 00 1E A0 84 05 B4`, matching the VHD. ASPI status was `01` (`SS_COMP`).
- **On-board FIFO read path.** The same client then set bit 2 of board register 37h (readback `1Ch`) and marked its READ request for the driver’s protected-mode transfer route. Its INQUIRY and READ(10) again completed with the data above. The final production model returned the 512-byte sector through repeated base+6 reads and only signalled terminal completion after the FIFO was drained.
- **Boot coverage.** MS-DOS 6.20 reached the `A:>` command prompt from the original adapter BIOS, with the original driver resident. No BIOS patching or geometry override is part of the model.

The external end-to-end fixture exercised one 512-byte read through the protected FIFO path and did not exercise writes through that path, multi-block FIFO transfers or the full 64 KiB boundary. Ring wraparound, full-buffer rejection and reset/discard behavior are covered by the native tests. Only the default CC0h/IRQ 5/DMA 0/host 7/DC000h configuration and BIOS 1.07 were run end to end.
