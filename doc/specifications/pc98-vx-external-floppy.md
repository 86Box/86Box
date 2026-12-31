# PC-9801VX external 1 MB floppy pair

The VX motherboard supports physical FDC units 2 and 3 as external 1 MB
mechanisms, alongside internal dual-mode units 0 and 1. This uses the default
SW1-4 numbering. Pair swapping is unsupported. The external pair accepts
5.25-inch 1.2 MB and 3.5-inch NEC 1.25 MB mechanisms.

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
including units 2/3. The [controller](pc98-floppy-controller.md) holds
the IRQ/DMA route through the result phase.

The external pair supports 1 MB operation only. The PC-9801-87 adapter
used on other machines is outside this model. DOS drive letters depend on
the installed block devices.

[NEC/ASCII, PC-9800 Technical Data Book, Hardware (1993)](https://vtda.org/docs/computing/NEC/PC-9800TechnicalDataBookHARDWARE%2BOCR_1993.pdf)
