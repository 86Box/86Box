# The VGA modes of six SVGA cards

A boot disk measured the plain VGA modes of six cards in one Pentium II, with
the tests that were run before on an IBM PS/2 Model 30 286 (`ibm-vga.md`). It
writes only standard VGA registers and leaves the sync timings as the BIOS of
the card sets them. Each card was run once.

| Card | 86Box | Picture |
| --- | --- | --- |
| Matrox Millennium (MGA-2064W), PCI | yes | color bits in 3DAh |
| ATI Rage IIC, AGP | yes | photos only |
| ATI Rage 128 Pro, AGP | yes | photos only |
| Nvidia TNT2 M64, AGP | no | color bits in 3DAh |
| Nvidia GeForce 6200 (10DE:0221), PCI | no | color bits in 3DAh |
| Trident 9880, PCI | no | color bits in 3DAh |

Bits 4 and 5 of 3DAh show two bits of the color on the screen, if the card has
them. The ATI cards do not, so what depends on the picture was photographed or
is not known: see the last section.

`vga_rules` in `vid_svga.h` has a bit for each behavior. Only the cards that
were measured set them. `svga_vga_rule()` turns off those for the picture and
the timing in extended modes. Those for registers, the DAC, the windows and even
values of CRTC 1 have no such check. VESA modes looked the same with them.

## The same on all six and on the IBM VGA

* CRTC 1 + 1 characters are displayed, also if CRTC 1 is even.
* Characters with attributes 01, 09, 81 and 89 are underlined in the line CRTC
  14h selects, in color modes as well. (01 and 81 in the photos of ATI.)
* A cursor that starts below its end is not shown.
* 256-color pixels pass the palette registers, four bits at a time. The BIOS
  sets these so that nothing changes.
* 3C1h ignores writes. Palette registers cannot be written while bit 5 of 3C0h
  gives them to the display. They read 3F then on the Millennium, the Trident
  and the IBM, 00 on ATI, and their contents on Nvidia.
* A read loads the latches from the offset that the data comes from.
* Graphics controller index F8h to FBh does not select the latches.
* Bit 7 of 3C2h is set at the end of the picture, not at the retrace flag.

These bits can be written, the same on all six: sequencer 2 to 4: 0F, 3F, 0E.
Graphics controller 0 to 8: 0F, 0F, 0F, 1F, 03, 7B, 0F, 0F, FF. CRTC 8, 0A, 0B
and 14h: 7F, 3F, 7F, 7F. Attribute controller 10h to 14h: EF, FF, 3F, 0F, 0F,
but for FF in 10h on the Rage IIC.

## Different from card to card

| | IBM | Millennium | Rage IIC | Rage 128 Pro | Nvidia | Trident |
| --- | --- | --- | --- | --- | --- | --- |
| Retrace flag, lines in mode 3 / 12h | 2 / 2 | 2 / 2 | 16 / 16 | 42 / 37 | 2 / 2 | 2 / 2 |
| Flag to picture, lines in mode 3 / 12h | not compared | 36 / 34 | 42 / 37 | 42 / 37 | 36 / 35 | 36 / 34 |
| Interrupt request | IRQ 2 | INTA | INTA | INTA | none seen | INTA |
| Cursor blinks every | 8 frames | 16 | ? | ? | 8 | 8 |
| Characters blink every | 16 frames | 32 | ? | ? | 16 | 16 |
| Start address is taken | at the flag | at the picture | ? | ? | at the flag | at the flag |
| Panning is taken | as the flag ends | at once | ? | ? | as the flag ends | as the flag ends |
| First line below a split, doubled lines | doubled | doubled | ? | ? | doubled | not doubled |
| Chain-4 | A15, A14 | own | as IBM | as IBM | as IBM | as IBM |

* Where the flag is 2 lines long it follows CRTC 10h and 11h. On ATI it starts
  with the vertical blank, and ends after 16 lines on the Rage IIC and just
  before the picture on the Rage 128 Pro.
* The Millennium took a start address written 30 lines after the flag for the
  frame that began 34 lines after it, and not one written after 35.
* CRTC 0Bh bits 6 and 5 move the cursor. They do not change how fast it blinks
  on any of the cards that can tell.
* No request was seen from the Nvidia cards with the standard registers alone.
  That does not show that they have none.

### Memory windows

With graphics controller 6 bit 1 set, A0 in the plane offset is replaced. In
the 128 KiB window A16 takes its place, and in the others the page select (bit
5 of 3C2h). On the IBM VGA this needs extended memory (sequencer 4 bit 1). The
Millennium, the Rage IIC and the Rage 128 Pro do it in any case, and are the
same in all 128 combinations that were tried. The Nvidia cards are the same as
each other and the Trident is different again. Neither is described here.

### Chain-4

The IBM VGA and the ATI cards have A15 and A14 in the place of A1 and A0 of the
plane offset. On the Millennium A1 and A0 are 0 there. A16 goes nowhere in the
128 KiB window, nor do A15 and A14 with extended memory disabled.

### DAC

* Millennium (TVP3026): one index and one component that is next, for reads and
  writes together. A component is stored as it is written.
* Rage IIC: a read index fetches a color, and reads are of the color that was
  fetched last. After a write index they give the same component each time.
  After a read index, writes of data are dropped.
* Rage 128 Pro: one index, which does not run ahead in read mode. The
  components of reads and writes are counted apart. Reading red takes the whole
  color, and green and blue come from it.

The other three differ from these, and are not described here.

## Not known

* Blinking, start address, panning and splits on the ATI cards. 86Box keeps what
  it did before for them.
* Whether any of this holds in extended modes.
* Other chips of the same makers. The Rage 128 GL of the PCI boards, the other
  Mach64 chips and the other Matrox chips keep what they did before. The TVP3026
  is the exception: the other cards that have it get its palette access too.

## Tests

`Svga.Cards` checks the rules, and `Rage128.Registers` the Rage 128 Pro's own
registers, against the values that were measured.

```sh
cmake --build build --target svga_cards_tests
ctest --test-dir build -R '^(Svga[.]Cards|Rage128[.]Registers)' --output-on-failure
```
