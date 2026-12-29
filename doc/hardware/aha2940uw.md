# Adaptec AHA-2940UW firmware variants

The AHA-2940UW is a PCI Ultra Wide SCSI host adapter from the AIC-7880 family. Its option ROM runs on the host CPU during system startup. The operating-system driver uses the controller, host-memory command structures, sequencer, DMA, and interrupt paths to perform I/O.

This page records the board and firmware choices in upstream revision `1489f06a74c58a7e3d15dde90370349bb117bd15`. The recent `1.32S8` addition, commit `372fb8a76a4f`, extends an existing AIC7xxx implementation with another original firmware image.

## Controller, board, and option ROM

The SCSI controller is responsible for bus sequencing and data movement. The PCI board connects it to the host and provides board-specific identity and nonvolatile configuration. The option ROM supplies pre-OS configuration and boot services. Those layers interact, but they have different execution and storage locations.

The x86 adapter BIOS is distinct from the controller's sequencer program. Selecting another adapter BIOS does not replace the host CPU with an AIC sequencer or establish a different chip revision. Operating-system I/O can also exercise controller behavior that a successful boot-time scan never reaches.

Ultra and Wide identify SCSI transfer capabilities. They do not mean that every attached device will use the maximum transfer rate or width. Negotiation, target capabilities, bus state, and driver programming determine the active parameters.

## Current ROM selection

| Version | Image size |
| --- | --- |
| 1.21 | 32768 bytes |
| 1.23 | 65536 bytes |
| 1.25.0 | 65536 bytes |
| 1.32S8 | 32768 bytes |
| 1.34.3 | 65536 bytes |
| 2.20.0 | 65536 bytes |

The default is 2.20.0. Both 1.21 and 1.32S8 are 32 KiB images. Their smaller size must be preserved when checking the configuration against the firmware files.

The image size describes the option-ROM contents loaded by the board model. It does not directly describe the sequencer memory, SCSI transfer FIFO, available host-memory descriptors, or target disk capacity.

## What the firmware change establishes

The new selection exposes the 1.32S8 image through the existing board configuration and load path. It permits investigation of its POST banner, adapter setup, target scan, boot services, and register sequence against the same controller model.

The addition alone does not establish that synchronous negotiation, wide transfers, scatter/gather, disconnect/reselection, or error recovery have been retested across every listed ROM version. The large shared controller implementation includes earlier work that should retain its original provenance.

## Sources and useful checks

The [AIC7xxx implementation and AHA-2940UW configuration](../../src/scsi/scsi_aic7xxx.c) contain the controller and firmware entries. Each firmware regression should record the exact version, byte length, checksum, POST identity, controller resources, attached targets, and guest driver.

A useful progression checks firmware enumeration, adapter setup, boot reads, operating-system discovery, reads and writes across command boundaries, and recovery from target errors. Wide and synchronous operation require their own checks. This documentation change checked the source declarations and did not rerun that hardware or guest matrix.
