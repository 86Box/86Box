# PC-9801VX external 1 MB floppy pair

The VX motherboard supports physical FDC units 2 and 3 as external 1 MB
mechanisms, alongside internal dual-mode units 0 and 1. This uses the default
SW1-4 numbering; pair swapping is not added by this change. Configure the third
and fourth floppy mechanisms and mount ordinary PC-98 2HD media. Both 5.25-inch
1.2 MB and 3.5-inch NEC 1.25 MB mechanisms are covered.

NEC/ASCII's *PC-9800 Technical Data Book, Hardware* (1993), section 8.3,
printed pp.213 and 218-219, distinguishes the internal dual-mode pair from
the external 1 MB pair. FDE changes only the internal pair. TYP0=1 and TYP1=0
describe these drive types, not whether external mechanisms or media are
present. They therefore remain unchanged when configuring external drives.
EMTON does not apply to the VX. The external pair does not use the later
internal 04BEh three-mode latches.

The PC-98 floppy interface reconciles the external pair's enabled motors after the
drive timers have been installed. Its generic DOR reset writes preserve those
motor pins even with internal MTON clear. Selecting an external unit fixes
its data rate at 500 kbit/s and chooses the NEC 3.5-inch DENSEL polarity when
needed. For a 5.25-inch mechanism, the VX accounts for the configured drive's
DENSEL wiring inversion. CCh READY follows the selected physical unit,
including units 2/3.
The existing command route still owns IRQ/DMA until its result is drained.

`pc98_vx_external_tests` uses the production motherboard, FDC, drive timers and
IMG/86F backend with host scheduling, IRQ observation and DMA memory adapted.
Four different synthetic images expose incorrect drive selection and writes
to another mechanism. Tests read both heads of every drive, write and read
back only the external pair, and compare all four files against the exact
expected images. They cover normal/turbo modes, 3.5/5.25-inch media, write
protection, empty external mechanisms, fixed external density, READY and reset.

This does not add an external PC-9801-87 adapter, external 640 KB or 1.44 MB
operation, or external-drive support to other motherboard models. DOS drive
letters and installation of additional DOS block devices are separate from
the physical FDC units and BIOS unit addresses.

Manual: <https://vtda.org/docs/computing/NEC/PC-9800TechnicalDataBookHARDWARE%2BOCR_1993.pdf>.
