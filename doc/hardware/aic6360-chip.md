# Adaptec AIC-6360 SCSI controller chip

AIC-6360 is the FIFO-oriented SCSI controller used by the Creative CT1770 and CT1779 embedded SCSI function and by the standalone AHA-1520A. The chip is a SCSI bus engine with host registers and a PIO-oriented data path. On CT1770 and CT1779, the board integration deliberately does not allocate a SCSI DMA channel and does not provide a SCSI boot BIOS.

## Host contract

The controller exposes a compact register set for command, status, target selection, FIFO, and SCSI phase service. The Creative board maps it at a configurable I/O base. The default is `340h`, with host SCSI ID 7 and IRQ 11. The alternate base is `140h`, and the supported IRQ choices are 9, 10, 11, and 12.

The embedded CT1770 or CT1779 controller uses PIO for SCSI data. Audio DMA and audio IRQ remain independent resources. A configuration that changes the sound-card DMA does not silently rewire the SCSI function. This separation is central to reproducing the physical combination card.

## Registers and transfer machinery

The host register block has 32 byte positions. Several status locations have direction-dependent clear or control semantics, so software must distinguish reads from writes at the same offset.

| Offset | Register group | Purpose |
| --- | --- | --- |
| `00h` | SCSISEQ | Selection and SCSI reset sequencing |
| `01h–02h` | SXFRCTL0/1 | SCSI-side transfer control |
| `03h` | SCSISIG | SCSI phase and handshake signals |
| `04h–05h` | SCSIRATE, SCSIID | Negotiated-rate fields and initiator/target IDs |
| `06h–07h` | SCSIDAT, SCSIBUS | Programmed SCSI data and bus state |
| `08h–0Ah` | STCNT0/1/2 | 24-bit SCSI transfer count |
| `0Bh–0Fh` | SSTAT0–4 | Latched and current SCSI status |
| `10h–11h` | SIMODE0/1 | Interrupt-source enables |
| `12h–13h` | DMACNTRL0/1 | Host FIFO mode, direction and DMA/PIO controls |
| `14h–15h` | DMASTAT, FIFOSTAT | Host-side progress and FIFO occupancy |
| `16h–17h` | DATAPORT | Host FIFO data |
| `18h`, `1Ah–1Eh` | Burst, PORTA/B, revision, stack, test | Configuration straps and supporting state |

The host FIFO contains 128 bytes. Host access and SCSI phase progress are separate operations. Residual FIFO bytes deliberately survive a phase transition, which allows software to consume the final data after the bus has advanced. Resetting the FIFO on every phase change would silently discard that tail.

The phase encodings used by the model are DATA OUT `00h`, DATA IN `40h`, COMMAND `80h`, STATUS `C0h`, MESSAGE OUT `A0h`, MESSAGE IN `E0h`, with `FFh` for bus free. A transfer must reconcile the requested count, available FIFO space or data, current phase, and the target completion state. A command finishing at the SCSI layer does not automatically mean that the host has drained every buffered byte.

`DMACNTRL0` includes `ENDMA=80h`, `BIT8=40h`, `DMAMODE=20h`, `DWORDPIO=10h`, `WRITE=08h`, `INTEN=04h`, `RSTFIFO=02h` and `SWINT=01h`. These names describe the host interface. They do not grant a board a DMA channel. In an instance with DMA wiring, the current core moves one byte or one word per host DMA unit, tracks terminal count and updates DRQ from FIFO capacity. On the AC-520 and the embedded Creative paths, software services the same FIFO using I/O.

The DWORD PIO window can extend FIFO data access through offsets `18h–1Bh` when the required control bits are set. Those addresses otherwise have other roles. This overlap is why a register dump without transfer-control context can be misleading.

## AHA-1520A versus embedded use

The standalone AHA-1520A uses the same controller family with a 16 KiB BIOS and configurable BIOS address. The embedded Creative controller has no SCSI option ROM. The AHA-1520A can therefore offer firmware services when its ROM is mapped, while CT1770 and CT1779 require a guest driver such as an AIC-6260 or AIC-6360 compatible ASPI stack after the machine boots from another device.

## What this page does not claim

The current implementation is a functional host and SCSI phase model. It does not claim cycle-accurate FIFO timings, analogue bus waveforms, or every undocumented silicon revision. It also does not imply that the Creative board has a hidden DMA path merely because another AIC-6360 card or a generic ISA controller can expose DMA-related configuration.

## Evidence and source

The upstream SCSI family is implemented in [`src/scsi/scsi_aic6360.c`](../../src/scsi/scsi_aic6360.c) and related headers. The Creative board integration is in [`src/sound/snd_sb.c`](../../src/sound/snd_sb.c). The current English board explanation is [`aic6360.md`](aic6360.md). The default resources and PIO boundary are source-backed. Exact analogue board wiring, unmeasured FIFO corner timing, and all original ROM revisions remain outside the evidence collected for this page.
