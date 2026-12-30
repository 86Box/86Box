# I-O DATA SC-98III and WorkBit SMIT-98C

## Research status

This page records software reverse engineering of the SC-98III and the limits of a local experimental implementation. The documentation baseline `1489f06a74c58a7e3d15dde90370349bb117bd15` contains the [SC-98II](iodata-sc98ii.md) adapter. It does not contain the SC-98III implementation described here.

The local SC-98III research baseline is commit `ec584b90475be641e1512e63eff84fb63571d276`. Original-driver disk reads had not completed at the last recorded diagnostic round. Loading the option ROM, reaching DOS, installing a driver or seeing a command descriptor block is only partial progress toward that result.

## Board architecture established by software

The SC-98III exposes a WD-compatible controller register interface together with board-specific vendor registers and a WorkBit SMIT transfer path. SMIT allows host software to move blocks through a mapped memory window. The software-visible controller interface alone does not establish the exact WD package fitted to every board revision. A specific WD33C93BJM identification still requires reliable component markings or a parts list.

```text
CPU I/O operations ---> WD-compatible command and status interface
       |
       +-------------> vendor registers and transfer control
       |
       +-------------> mapped DWORD transfer window
                                  |
                         WorkBit SMIT board logic
                                  |
                          controller / SCSI bus
```

The controller, window, readiness status and transfer completion form one protocol. A model that only accepts bulk writes can miss the final status transition on which the original driver waits.

## Firmware provenance

Original utilities recovered BIOS versions 1.02, 1.03 and 1.04. The recovered 1.04 image is 65,536 bytes and has SHA-256 `97b3c0d32f05bef1561b4e0a047bb61f04b215bce2725c1595910e0ee21c7f7f`. Modified DIV0 firmware is tracked separately from the original versions.

The image size, version strings and hash identify the research input. They do not reveal the internal design of the SMIT ASIC. The image itself is not distributed by this document.

## Mapped-window transfer protocol

Analysis of the original Windows NT driver establishes a block transfer path with the following structure.

1. Program vendor registers `43h` and `44h` for the transfer.
2. Poll the board status at `base+4` until the required readiness condition is satisfied.
3. Transfer a chunk of at most 512 bytes through the mapped window.
4. Move `chunk >> 2` DWORDs for that chunk.
5. Repeat for remaining data and wait for the terminating status before closing the transfer control.

Independent FreeBSD `bshw` and Taxan OEM driver paths corroborate the memory window, the direction values written to register `44h`, ready bit `10h` and a terminating status involving `08h`. Their chunk sizes, other register writes and delays differ. Each control flow must be preserved when deriving a model.

The meaning of `08h` depends on the tested condition and driver context. Some paths use it as an end or termination indication. Labelling every occurrence as an error would reverse the meaning of a successful exit condition.

An early hypothesis that Windows 95 used only byte-wide port I/O was superseded by later driver analysis. Different original Windows 95 revisions also contain SMIT modes.

## H, M and L configuration propagation

Later SC98SET utilities, the BIOS and Windows 95 MPD establish a consistent software chain from a saved setting to the transfer control byte.

| Utility 1.13/1.14 setting | Configuration `0Ch` low two bits | Configuration `47h` low two bits | Vendor `36h` bits 7–6 | Default `44h` send / receive |
| --- | --- | --- | --- | --- |
| H | 0 | 0 | `00b` | `03h` / `01h` |
| M | 0 | 1 | `01b` | `43h` / `41h` |
| L | 0 | 2 | `10b` | `83h` / `81h` |

The BIOS moves the low two bits of configuration byte `47h` into the high two bits of vendor register `36h`. The MPD combines them with the direction field.

```text
control_44 = (vendor_36 & C0h) | direction
```

Compatibility branches associated with NZWS or vendor `36h` bit 6 can force `43h` / `41h`, and the `/S` option can override a default. The table describes the SMIT mode. The ordinary I/O and system DMA settings have separate paths.

Utility 1.12 has H/L choices. Its old L setting can produce the same `43h` / `41h` bytes as the later M setting while using different stored encodings and propagation code. Matching final bytes is insufficient to establish identical electrical timing.

## Experimental implementation and stopping point

The local implementation contains vendor registers, a `base+4` status path, a 64 KiB staging queue and an optional DWORD memory window. It can load the original firmware. These mechanisms are functional modelling choices whose remaining hardware assumptions are documented below.

At diagnostic round R26, the original driver submitted INQUIRY. The BIOS wrote a CDB to the controller, programmed DMA and set the start bit at `E8D4h`. Execution then continued waiting for completion. No valid INQUIRY response or READ(10) sector data established end-to-end operation.

The diagnostic tree also used exploratory conditions such as a fixed `WIRE_REPLY=00`, separate handling of ROM instruction fetches and data reads, provisional RAM-page interpretations and artificial memory injection. These conditions must remain identified as diagnostics. They do not establish a recovered EEPROM format or a release-ready board implementation.

## Verification needed

A successful guest regression must record the exact original firmware and driver, the selected transfer mode, command bytes, transfer count, data movement, final controller status and interrupt acknowledgement. READ(10) must return known nonzero sector contents whose hash matches the attached image.

Physical calibration is still needed for the status transition times, H/M/L timing and the relationship between the SMIT window, controller handshake and host interrupt. This documentation update performed source and evidence review without rerunning the original-driver or physical-card tests.

## Related implementation references

The in-tree [SC-98II board source](../../src/scsi/scsi_iodata_sc98.c) and [WD33C93B chip description](wd33c93b.md) provide the supported comparison points. SC-98III has its own board protocol and must retain its separate experimental status.
