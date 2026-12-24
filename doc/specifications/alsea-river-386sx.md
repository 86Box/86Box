# Alsea River 386SX

The Alsea River is Sergey Kiselev's SARC RC2016A-based motherboard derived from the
PC Chips M396F. This profile follows the revision 2.3 schematic and uses the
VIA VT82C42N-compatible configuration of the AT keyboard controller. It
models JP6 in position 1–2, which routes the PS/2 auxiliary device to IRQ12.
Video and floppy/IDE controllers are ISA expansion cards on this board.

The Award 4.50 image provided by the board project is a 128 KiB image. Place
it at `roms/machines/alseariver386sx/SARC_RC2016-Award-4.50.bin`. The board
decodes it at E0000h–FFFFFh and aliases it at the top of the 386SX address
space for reset. The first tested CPU/RAM configuration is an Intel 386SX
at 33 MHz with 4 MiB of RAM.

## Chipset model

The model exposes the indexed registers at 22h/23h. It implements the
FPU status bits, fixed turbo-on status, shadow RAM selection, the chipset A20 request
and CPU reset. The keyboard controller retains its separate A20 request.
In the Award POST, register 82h moves from 0Fh to 2Fh and then 3Fh while
copying and switching the system ROM. Register 83h moves from 00h to C0h
and then CCh for the first 32 KiB of the video ROM. In both paths the
first stage allows ROM reads and routes writes to RAM.

The PC/AT core provides the PICs, PIT, DMA, RTC and memory. The model
uses the configured RAM size and preserves the DRAM/EMS register values
for firmware readback. EMS page mapping, DRAM bank aliasing and electrical
timing, turbo speed changes, ISA refresh timing and flash programming
are outside the current model. The tested firmware uses the standard
keyboard-controller path to enable A20 during the extended-memory test.

## References

- [Alsea River hardware project and schematics](https://github.com/skiselev/mb386sx-rc2016).
- [SARC RC2016 register and pin reference](https://github.com/skiselev/mb386sx-rc2016/blob/main/SARC_RC2016.md).
- [Hardware setup and IRQ12 selection](https://github.com/skiselev/mb386sx-rc2016/blob/main/User_Guide.md#jp6---irq12-source-select).
