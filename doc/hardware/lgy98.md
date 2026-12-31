# Melco LGY-98

The LGY-98 is a PC-98 C-Bus Ethernet adapter. Its software interface combines a DP8390-compatible packet engine, packet RAM, a separate address PROM, a 93C46 serial configuration EEPROM, and Melco-specific address decoding. The current model shares the NE2000 packet engine while retaining the LGY-98 board interface.

This description follows upstream revision `1489f06a74c58a7e3d15dde90370349bb117bd15`. Register behavior comes from the current implementation and the earlier card dump and driver investigation. Hardware observations mentioned here were recorded during that investigation. They were not repeated for this documentation change.

## Packet and host data paths

For transmission, the driver places an Ethernet frame in packet RAM, programs the transmit start page and byte count, and issues the DP8390 transmit command. Completion is reflected in the controller status and interrupt registers. On reception, the controller places a packet header and frame into its receive ring. The driver advances the ring boundary after consuming the frame.

The controller's remote DMA mechanism moves bytes between the host data port and card memory. The name describes the DP8390 memory-access engine. It does not imply a PC-98 system DMA channel or bus-master access to arbitrary host RAM. The board also provides a shared-memory mapping in the current implementation. The register protocol, RAM aliasing, and memory aperture are separate parts of the board contract.

A DP8390-compatible interface identifies the behavior required by software. It does not establish the markings or die identity of every LGY-98 PCB revision.

## C-Bus I/O layout

Offsets below are relative to the EEPROM-selected base address.

| Offset | Function | Important behavior |
| --- | --- | --- |
| `000h-00Fh` | DP8390 command and paged registers | Contiguous byte registers, with the selected page controlled by the command register |
| `200h` | Remote DMA data port | Byte and word transfers are registered separately from the control registers |
| `300h` | Reset port | Reading resets the NIC and withdraws its IRQ, then returns `FFh` in the model |
| `30Ah-30Ch` | Identification | Reads `00h`, `40h`, `26h` |
| `30Dh` | Serial EEPROM and configuration control | Serial data and clock pins, plus configuration reload on a write of `62h` |

The original reset-port return value remains unverified. Vendor drivers read that port and write the value back. The current write handler accepts the write without assigning additional unproven side effects.

For the default base `00D0h`, these groups appear at `00D0h`, `02D0h`, and `03D0h`. They must move together when the EEPROM changes the base. A conventional NE2000 assumption that the data port is at base plus `10h` would address the wrong LGY-98 location.

## Two different nonvolatile identity views

The 128-byte 93C46 image contains 64 little-endian words. The factory template was reconstructed from the physical card's `ORIG.EEP` dump. It includes the configured address, resource fields, duplicated MAC data, and manufacturer words whose meaning is still unknown. Unknown words are retained so the factory image remains useful evidence.

The controller's 32-byte address PROM has a different layout. MAC octets occupy even byte offsets, with a second copy beginning at offset `10h`. Odd offsets preserve board markers. Offsets `01h` and `11h` contain `66h`, while the other odd offsets contain `62h`. The `57h` NE2000 detection bytes are also retained. Replacing this layout with duplicated MAC bytes changes what a 16-bit probe observes.

The configured MAC is applied consistently to both PROM copies and both EEPROM copies. In the EEPROM, each octet pair is reversed within a little-endian word. For example, `00:40:26:38:A6:EC` is stored as `40 00 38 26 EC A6` at offsets `00h-05h` and `78h-7Dh`.

## EEPROM fields and serial signaling

| EEPROM location | Current interpretation |
| --- | --- |
| Bytes `00h-05h` | First MAC copy in word-oriented order |
| Word `03h`, bytes `06h-07h` | I/O base |
| Word `06h`, low masked bits `27h` | IRQ selection |
| Words `33h-37h` | Preserved manufacturer data with incompletely established semantics |
| Bytes `70h-77h` | Factory identifier text `LGY98-DT` |
| Bytes `78h-7Dh` | Second MAC copy |
| Word `3Fh`, bytes `7Eh-7Fh` | Configuration-utility polynomial remainder |

At the serial control port, bit 2 drives CS, bit 3 drives SK, and bit 1 drives DI. Bit 0 of a read supplies DO. Active serial reads return `06h` or `07h`, while an idle read normally returns `0Bh`. A write of `62h` reloads the programmed resources. Reload is a board operation in addition to serial EEPROM signaling.

The checksum routine consumes words 0 through 62 in little-endian order and shifts each word most-significant bit first. On each bit, the incoming bit enters bit 0 of a 16-bit remainder. If the old top bit was set, the shifted remainder is XORed with `1021h`. The resulting word is stored at `3Fh`. The ordering and initial zero remainder matter when reproducing the vendor utility's result.

## Resources and persistence

A valid base has the form `00D0h + n * 1000h`, for `n` from 0 through 7. The current reload code accepts it using `(base & 8FFFh) == 00D0h`. IRQ masks `01h`, `02h`, `04h`, and `20h` select IRQ3, IRQ5, IRQ6, and IRQ12. A zero mask represents no selected interrupt. The implementation uses an internal sentinel for that case.

When an IRQ route changes, the old host line is withdrawn before the pending state is applied to the new route. This prevents a latched network event from leaving an obsolete PIC line asserted. I/O handlers are likewise removed from the old base and reinstalled at the new one.

A per-card EEPROM image takes precedence over the old resource-specific image names. Migration recognizes the exact former synthetic factory image. It preserves guest-written data and does not repair an arbitrary guest checksum. Old menu values are used to locate a legacy image, while the EEPROM becomes the authoritative resource configuration.

## Evidence and useful regression cases

The main sources are the [LGY-98 board interface](../../src/network/net_ne2000.c), [DP8390 core](../../src/network/net_dp8390.c), and [93Cxx serial EEPROM implementation](../../src/mem/nmc93cxx.c). The address PROM and EEPROM reconstruction were checked against the recorded physical dump. That evidence is stronger than a generic NE2000 template for these board-specific bytes.

Useful checks include a word-oriented PROM probe, an EEPROM read through the vendor utility, a base and IRQ change followed by `62h`, a restart with the same per-card image, and transmit/receive traffic across a ring wrap. A synthetic PROM test establishes the programmed byte layout. A driver-level packet test additionally exercises the board decoder and interrupt path. Neither establishes unmeasured analogue Ethernet behavior.
