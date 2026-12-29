# I-O DATA SC-98 family and model identification

## Scope and implementation status

The historical SC-98 name occurs in source filenames, saved configurations, firmware directories and research notes. The device currently registered by `scsi_iodata_sc98_device` is **I-O DATA SC-98II SCSI**. Its internal identifier remains `iodata_sc98` so that existing configurations continue to select the same adapter.

This page explains that naming boundary and the division between the controller and the board. The [SC-98II hardware description](iodata-sc98ii.md) contains the implemented board register contract and historical regression results. The [SC-98III research description](iodata-sc98iii.md) covers a separate experimental implementation.

| Name encountered | Meaning supported by the evidence |
| --- | --- |
| `iodata_sc98` | Compatibility identifier of the current SC-98II device |
| `scsi_iodata_sc98.c` | Source file implementing the current SC-98II adapter |
| SC-98II | C-Bus board using the independent WD33C93B controller model |
| SC-98III | Separate board-level research involving a WD-compatible interface and a WorkBit SMIT transfer path |
| Original SC-98 | A product identity requiring its own board photographs, component identification and firmware evidence |

The retained identifier does not establish the controller fitted to an original SC-98 card. An earlier combined family label also cannot establish that every generation has the same silicon, clock, memory or transfer logic.

## Controller and board responsibilities

The current SC-98II implementation contains an independent `wd33c93b_t` controller. That component owns SCSI commands, command and message phases, transfer counts, controller interrupts and its internal FIFO. The surrounding adapter implements the C-Bus address decoder, interrupt gate, system DMA connection, option ROM window and protected-mode byte FIFO.

```text
PC-98 CPU and system DMA controller
                  |
        C-Bus address and control logic
          |          |             |
   banked BIOS   board FIFO   IRQ and DMA gates
                  |                |
             WD33C93B controller
                       |
                    SCSI bus
```

This division matters when diagnosing a driver. A correct controller status does not prove that a byte reached host memory. The board DMA gate may be closed, the programmed system DMA channel may be masked, or the driver may have selected the board FIFO path.

## Current SC-98II resource contract

| Resource | Default or implemented selection |
| --- | --- |
| Host interface | PC-98 C-Bus |
| I/O base | `0CC0h`, with `0CD0h`, `0CE0h` and `0CF0h` alternatives |
| Controller address and data | `base+0` and `base+2` |
| DMA gate and byte FIFO | `base+4` and `base+6` |
| IRQ | Default 5, selectable 3, 5, 6, 9, 12 or 13 in emulator IRQ numbering |
| System DMA | Default 0, selectable 0, 2 or 3 |
| Initiator ID | Default 7, selectable 0 through 7 |
| Option ROM | 8 KiB image through a 4 KiB banked window, default physical base `DC000h` |
| Protected-mode receive buffer | 64 KiB board-level ring in the functional implementation |

The controller has a separate 12-byte internal FIFO. The [WD33C93B description](wd33c93b.md) explains the distinction and the limits of the controller model. Neither the 64 KiB software ring nor a firmware transfer length should be read as a measurement of controller silicon storage.

## Firmware identity

The SC-98II configuration offers BIOS 1.07, BIOS 1.03 and a separately labelled third-party DIV0 variant of 1.07. The corresponding filenames are `SC98BIOS.107`, `SC98BIOS.103` and `SC98BIOS_DIV0.107` under the SC-98 ROM directory. A directory name is an installation convention. The device registration and the firmware contents determine which model and revision are being described.

Changing firmware can change POST probes, register writes and driver entry points without changing the emulator device selected by the configuration. Preserve the firmware version when recording a failure or comparing an old session with the current source.

## Evidence and remaining work

The present conclusions are anchored in the [SC-98II board implementation](../../src/scsi/scsi_iodata_sc98.c) and its existing hardware page. They describe the source baseline used for this documentation. Historical guest tests remain identified as historical in that page. This documentation update did not reconnect a physical SC-98-family card.

An original SC-98 deserves a distinct hardware contract when its component markings, ROM, resource switches and transfer path have been established independently. Until then, the SC-98II resource table above applies to the currently registered SC-98II device.
