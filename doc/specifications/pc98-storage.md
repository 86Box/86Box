# PC-98 SASI and SCSI adapters

## NEC PC-9801-27 (SASI)

This adapter requires a development build (`DEV_BRANCH=ON`). The current
`sasi.rom` matches the image used for an emulated PC-9801F. We need a
verified dump from a physical PC-9801-27 to check the emulation.

When a regular build opens a VM with this controller, it reports unsupported
hardware. Cancel startup to keep the VM configuration intact. Continuing
removes the controller selection on save and leaves the SASI disks disconnected.

The PC-9801-27 must be selected as a hard disk controller (`pc9801_27`).
Attaching a SASI image alone leaves the controller selection unchanged.
Data uses 80h, status/control uses 82h, and the board uses DMA channel 0
and INT3 (IRQ9).

The current BIOS image addresses 33 logical blocks of 256 bytes per track.
For images with 17 physical sectors of 512 bytes per track, translation
restarts at each track boundary. Writing one half of a sector preserves
its other half.
The BIOS drive profile sets the advertised capacity. The adapter checks
the backing image's bounds separately. An invalid HDI/NHD header must fail
attachment to prevent the header being exposed as sector data.

Holding RESET clears REQ, BSY, ACK and the completion interrupt, discards
the transfer and inhibits data writes. Releasing RESET preserves the
adapter control value written by the guest.

For a supported MS-DOS image with a non-native layout, 86Box relocates
the FAT volumes to a new `<filename>.sasi.hdi` and directs guest writes
to that copy. Import requires one active partition containing `IO.SYS`,
`MSDOS.SYS` and `COMMAND.COM`. The importer accepts up to eight FAT12 or FAT16
partitions within the 40 MB limit. 86Box reuses a copy only if its import
marker matches the source. Move a mismatched copy aside to import again.

The optional `FreeDOS(98) boot compatibility` setting patches the loaded
copy of the controller ROM to return drive geometry for extended SENSE
(`INT 1Bh`, `AH=84h`). The original routine can report success without
returning the geometry that FreeDOS expects. This setting leaves the
ROM file and guest kernel unchanged.

## NEC PC-9801-55 (WD33C93)

The default resources are I/O base 0CC0h, ROM base DC000h, IRQ5, DMA
channel 0 and host ID 7. The two ROMs supply alternating bytes
of an 8 KB image, presented through a banked 4 KB window.

| Variant | ROM directory | Even bytes | Odd bytes |
|---|---|---|---|
| PC-9801-55L | `scsi/nec/pc9801_55l/` | `eta1b_00.bin` | `eta3b_00.bin` |
| PC-9801-55U | `scsi/nec/pc9801_55u/` | `jnc2b_00.bin` | `jnc3b_00.bin` |

Write 30h to the address port and access the board control register at
base + 2. Bit 6 selects the ROM bank, bit 2 enables interrupts and bit 1
controls SCSI bus reset. Machine reset selects bank zero. The 55L BIOS
switches banks from a trampoline at 0000:04F8h and jumps to offset zero
in the newly selected bank. Instruction fetches and data reads therefore
have to see the same bank.

The 55L BIOS polls for BSY and DBR together during programmed I/O. It
acknowledges selection completion before waiting for the first phase
service interrupt. TRANSFER INFO can send a command descriptor block one
byte at a time. OWN ID bits 7–6 select the controller clock. See the
[WD33C93A data sheet](https://www.bitsavers.org/components/westernDigital/WD33C93A_SCSI_Bus_Controller_1991.pdf),
sections 6.2.3, 6.2.16 and 6.2.20.

### Interrupt sharing

The native [mouse clock](pc98-common-peripherals.md) can raise IRQ13
without movement. The 55L BIOS masks the line on entry to its interrupt
handler. If the mouse clock caused the interrupt and the SCSI controller
has no pending status, the handler can return with IRQ13 still masked.
A subsequent SCSI reset then completes without the BIOS seeing its
interrupt. A free interrupt such as the default IRQ5 avoids this conflict.


## NEC PC-9801-92 (WD33C93B)

The PC-9801-92 also uses an indirect register pair at 0CC0h/0CC2h by
default. Board registers occupy indices 30h–35h. Its banked ROM holds
128 KiB. CPU transfer mode uses a 32 KiB FIFO with a separate byte count
and data port. The port pair depends on the board's I/O base.

| I/O base | FIFO count | FIFO data |
|---|---|---|
| 0CC0h | 0C84h | 1C84h |
| 0CD0h | 0D84h | 1D84h |
| 0CE0h | 0E84h | 1E84h |
| 0CF0h | 0F84h | 1F84h |
