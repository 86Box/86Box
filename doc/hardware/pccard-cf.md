# PC Card CompactFlash ATA

This page describes the 16-bit PC Card CompactFlash ATA device implemented in 86Box. A CompactFlash card presents an ATA task file through several PC Card configurations. Socket power, attribute-memory access, configuration selection, and ATA command execution are separate stages of initialization.

The implementation described here is from source revision `1489f06a74c58a7e3d15dde90370349bb117bd15`. The identification tuples are a constructed compatibility identity. They must not be treated as a byte-for-byte dump of a particular physical SunDisk card.

## Functional organization

```text
host memory or I/O window
    -> PCMCIA socket controller
    -> card memory/I/O decode and COR selection
    -> ATA task-file registers and 16-bit data register
    -> shared IDE CompactFlash backend
```

The [socket controller](pcmcia-controllers.md) translates host addresses into card addresses. The card then decides whether those addresses select attribute memory, the common-memory task file, or an enabled I/O configuration. A correctly mapped host window can still return open bus when the socket is in reset or the card is configured for a different access mode.

## CIS and configuration registers

The constructed CIS identifies a SunDisk SDP-family ATA card, with manufacturer/product values `0045h/0401h` and the compatibility match value `6DC7h` used by the implementation. CIS bytes occupy even attribute-memory addresses. The byte at card attribute address `2*n` is tuple byte `n`.

The CONFIG tuple places the configuration registers at attribute address `0200h`.

| Attribute address | Register | Implemented behavior |
| --- | --- | --- |
| `0200h` | COR | Configuration selection and software reset |
| `0202h` | CCSR | Retained control bits, interrupt-pending indication, and pin-status contribution |
| `0204h` | PRR | Pin replacement register |
| `0206h` | COPY | Copy selection using bit 4 |

COR bit 7 requests software reset. Bit 6 is excluded from the configuration-mode calculation. The remaining value selects one of the implemented configurations below. Unsupported values do not enable an arbitrary ATA I/O range.

| Configuration | Access method | Task-file placement |
| --- | --- | --- |
| 0 | Common memory | Card common-memory addresses `0000h-000Fh` |
| 1 | Relocatable I/O | A 16-port task-file interface through the socket I/O window |
| 2 | Primary ATA I/O | `01F0h-01F7h` and alternate/control port `03F6h` |
| 3 | Secondary ATA I/O | `0170h-0177h` and alternate/control port `0376h` |

This table describes the card's own decode. The controller's I/O windows, optional I/O offsets, and socket gates still apply.

## Common-memory and data-register accesses

In memory configuration 0, addresses `0000h-000Fh` select the task-file register numbers directly. The range `0400h-07FFh` provides the repeated data-access window, selecting register `8 + (address & 1)`.

The ATA data register consumes a 16-bit word for each word transfer. The card therefore handles word accesses to task-file register 0 and the data-window aliases 8 and 9 with one `ide_cf_read_data()` or `ide_cf_write_data()` operation. Implementing the access as two unrelated byte reads would advance the ATA data stream incorrectly. Ordinary non-data registers can be combined from their byte operations.

The COPY register affects the drive/head selection bit and the low address-read bits. Its state belongs to the card configuration path. It should not be conflated with an extra emulated disk or a socket number.

## Interrupt path

The card asserts IREQ only in the supported I/O configurations 1 through 3 and when the ATA backend has an active interrupt. The controller subsequently routes that card signal to the configured host IRQ. CCSR bit 1 reports the pending interrupt. Writing a status value does not replace the ATA operation that acknowledges or clears the underlying condition.

A useful failure classification follows the physical initialization order.

1. No CIS bytes suggests attribute mapping, card presence, power, or reset trouble.
2. A readable CIS with no task-file response suggests COR selection or I/O-window decode trouble.
3. Working task-file registers with corrupt sector data suggests transfer width or data-register sequencing trouble.
4. Polling works but interrupt-driven I/O stalls suggests the ATA interrupt, card IREQ gate, or host IRQ route.

## Implementation and evidence limits

The primary source is [pccard_cf.c](../../src/pcmcia/pccard_cf.c), together with the [IDE backend](../../src/disk/hdc_ide.c). The device models the PC Card interface to the emulator's storage backend. Flash translation, erase-block wear, analog power sequencing, and a particular manufacturer's firmware are outside this interface model.

The earlier development investigation informed the initialization and transfer-width explanation. No new physical-card capture or guest regression was performed for this documentation change.
