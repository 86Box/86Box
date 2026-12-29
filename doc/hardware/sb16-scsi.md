# Sound Blaster 16 SCSI-2 CT1770 and CT1779

CT1770 and CT1779 combine Sound Blaster 16 audio with an embedded Adaptec AIC-6360 SCSI function. The SCSI block is a board sub-controller, not a hidden audio DMA mode. Audio resources and SCSI resources must be configured independently.

## Board composition

| Function | Controller or path | Resource rule |
| --- | --- | --- |
| Digital audio | Sound Blaster 16 DSP and mixer | Audio base, IRQ, and DMA |
| FM synthesis | OPL3 path | Shares the audio board address family |
| MIDI | MPU-401 path | Own status and IRQ source |
| SCSI | AIC-6360 | Default `340h`, IRQ 11, SCSI ID 7 |

The SCSI base can be changed to `140h`. Supported SCSI IRQ choices are 9 through 12. The SCSI function uses PIO and has no SCSI DMA assignment. It also has no boot BIOS in the embedded Creative card, so the guest loads an ASPI or vendor driver after booting from another device.

## Why the resource split matters

The audio DMA channel transfers PCM bytes. The SCSI function services its FIFO through host I/O. Changing the audio DMA does not change the SCSI path, and enabling a SCSI IRQ does not enable audio DMA. A board-level model that allocates a single DMA field to both functions creates impossible conflicts and can make an otherwise valid CT1770 configuration fail at boot.

## SCSI controller behavior

AIC-6360 handles SCSI phases, target selection, status, and FIFO service. The embedded board exposes the host register set but not the standalone AHA-1520A BIOS path. See [`aic6360-chip.md`](aic6360-chip.md) for the chip boundary and [`aic6360.md`](aic6360.md) for the existing product-level explanation.

## Status and limits

The [Sound Blaster board integration](../../src/sound/snd_sb.c) supplies the audio and embedded SCSI attachment, while the [AIC-6360 implementation](../../src/scsi/scsi_aic6360.c) supplies the controller. The CT1770 and CT1779 board composition and default resources are current source-backed model behavior. The exact Creative PCB revision, termination resistor population, and unmeasured FIFO electrical timing are not inferred from the device name. No SCSI boot option ROM should be added unless a specific card dump proves one exists.
