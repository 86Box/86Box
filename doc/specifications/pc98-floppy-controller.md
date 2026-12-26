# PC-98 floppy controller

The motherboard presents one µPD765 through two interfaces. The port
used to issue a media command determines the interrupt and DMA route.

| Interface | Main status | Data | Control | IRQ | DMA |
|---|---|---|---|---:|---:|
| 1 MB | 90h | 92h | 94h | 11 | 2 |
| 640 KB | C8h | CAh | CCh | 10 | 3 |

## Command routing

`fdc_pc98.c` keeps the selected route until the controller's result bytes
have been read. A probe through the other port, a mode change at BEh or a
PIO data transfer leaves the route intact. The high nibble of the main
status distinguishes command input (80h), parameters (90h) and PIO write
data (B0h). A byte that looks like a SEEK command in a sector payload is
still data.

SPECIFY with ND set selects programmed I/O. The DMAE bit at CCh can
further inhibit DMA for the 640 KB interface only. Writing 94h bit 6
forces READY on the 1 MB interface. CCh latches its force-ready bit
only when AIE is set.

## Drives and reset

Port 04BEh bits 6–5 select a unit. For an installed internal 3.5-inch
drive, a write with bit 4 set programs the 1.44 MB latch from bit 0.
An empty mechanism still identifies. An absent mechanism reads zero
and ignores mode programming. The TYP bits at 94h/CCh describe interface
types independently of drive presence. The [VX external pair](pc98-vx-external-floppy.md)
uses physical units 2 and 3.

Bit 7 of either control port asserts the same RESET line. Its falling edge
can arrive through either interface. The board establishes the route before
the controller raises its post-reset interrupt. Reset cancels pending
transfers and clears the present cylinder number (PCN). The head stays in
place. RECALIBRATE seeks physical TRACK0 even when PCN is already zero,
while SEEK steps by the difference between the requested cylinder and PCN.

## READY and media removal

A media command issued with READY low, including during spin-up, returns
ST0 = 48h plus the head and unit bits. Losing READY during execution
returns C8h plus the same bits. See the [NEC APC System Reference Guide,
table 3-10 and µPD765 command descriptions](https://bitsavers.computerhistory.org/pdf/nec/APC/819-000100-1003_APC_System_Reference_Guide_Apr83.pdf).

Eject during READ, WRITE or FORMAT releases DRQ and returns a seven-byte
result. A deferred transfer waiting for an implied seek retains its requested
CHRN in the error result. An independent mechanical seek can still finish
and interrupt. Eject preserves partially received commands and existing
result bytes.

Each drive closes the backend that owns the mounted image. In particular,
the Japanese FDI loader delegates to IMG, so IMG owns the close callback.
Drive polling and media callbacks must stop before the backend is released.
Controller shutdown also releases IRQ and DRQ. The [D88/D77 format rules](pc98-d88-format.md)
describe which tracks can be reformatted in place.
