# Expansion card drawing references

The component-side views in `src/qt/artwork/card_models.json` are drawings based on photographs. Their origin is the upper left corner of the rectangular PCB body. Width and height exclude the bracket, edge fingers and any projecting tab. The ISA and VLB views have their brackets on the right. PCI and AGP brackets are on the left.

## Diamond Monster 3D, 4 MiB

The [Rev G component-side photograph](https://www.vgamuseum.info/images/palcal/diamond/350_diamond_monster_rev.g_top_hq.jpg) in the [VGA Legacy MKIII collection](https://www.vgamuseum.info/index.php/cpu/item/548-diamond-monster-3d-3dfx-voodoo-1) shows a 1997 PCB. In the 1600 × 924 image the PCB body runs approximately from (84, 2) to (1597, 851). The PCI tongue spans roughly x = 442 to 1126. Scaling its 684 pixels to the catalogue's 79.24 mm gives a body of about 175 × 98 mm, with the tongue starting 41.5 mm from the left. The short bracket tab is about 15.5 mm wide.

The photograph places U12 (500-0004-02) above U4 (500-0003-03). The upper memory row reads U15, U16, U14, U13 from left to right. The more closely spaced lower row reads U9, U6, U8, U7. The drawing also follows the positions of U10, the 14.31818 MHz crystal, U3, both VGA connectors, the two upper mounting holes and the visible groups of capacitors. Each row represents 2 MiB. The memory roles are inferred from the positions of the processors.

## Other representative boards

| Model | Component-side reference | Scale and identifying features |
| --- | --- | --- |
| Voodoo2 | [Diamond Monster 3D II Rev A, VGA Legacy MKIII](https://www.vgamuseum.info/images/palcal/diamond/662_diamond_monster_ii_rev.a_top_hq.jpg) | 589 pixels across the PCI tongue. Two upper texture processors, lower frame buffer processor, 12 front memory packages and an upper left SLI header. |
| Voodoo3 | [STB Voodoo3 2000 AGP Rev C, VGA Legacy MKIII](https://vgamuseum.info/images/vlask/3dfx/v3200agpfb.jpg) | 621 pixels across the AGP tongue. Four upright and four horizontal memory packages around the black heat sink. The 3000 ID shares this view, including the cooler. |
| AdLib | [1990 ISA card, Wikimedia Commons](https://commons.wikimedia.org/wiki/File:Adlib.jpg) | 468 pixels across the ISA tongue. Four lower logic packages, large YM3812 on the right and volume control above the jack. |
| Sound Blaster 16 | [Creative CT1740 photograph](https://dosdays.co.uk/topics/images/ct1740_1.jpg) and [DOS Days board notes](https://www.dosdays.co.uk/topics/Manufacturers/creative/ct1740.php) | 861 pixels across the combined ISA tongues. Early board with a vacant ASP socket, a vertical CD-ROM header at left and three audio jacks. |
| Cirrus Logic VLB | [CL-542X-VLB-U with CL-GD5424, VGA Legacy MKIII](https://www.vgamuseum.info/images/palcal/cirrus/817_cl-542x-vlb-u_cirrus_logic_cl-gd5424_top_hq.jpg) | 510 pixels across the 8-bit ISA tongue. The gap before VLB is intentional. Two installed memory chips sit to the right of a bank of vacant footprints. The other GD542x IDs share this layout. |

## Limits

Dimensions and offsets are photographic estimates. Package shapes, passive parts, exposed copper, solder mask colours, mounting hardware and connector overhangs are simplified. Where markings are unclear, component names, pin counts and designators are approximate. Back-side components, internal layers and differences between board revisions or memory options are outside these drawings. The photographs remain at the linked sources.
## Drawing format

The pack also contains [sound](sound-card-references.md), [video](video-card-references.md) and [Ethernet and SCSI](io-card-references.md) families. A model lists device IDs, PCB size and colour, edge type and bracket offset. A variant can inherit a same-file `base`, `replace` a part by reference (null removes it) and append `extra` parts. IDs are always explicit.

Part rows give reference, description, package, pin count, x, y, width, height and optionally repetition count, x step and y step in millimetres. Repeats append 1-based indices. Decorative details are excluded from hit testing. The same geometry drives the inspector and the narrow installed view.

The motherboard view projects the component footprints onto the long edge of the card. The metal bracket sits at the rear of the board where space permits. Parts are painted from the connector towards the upper edge, with PCI and ISA components on opposite faces. Slot walls and unused banks stay visible. A model's physical ISA edge can be wider than the bus access mode reported by the emulator.

This view compresses the projected length to avoid nearby components and limits component heights to the slot lane. Unmodelled cards use a generic green PCB and a simple package profile. The projection is illustrative and does not check physical clearance in a case.

For cards with upgrade sockets, `memory.key` identifies the device option. Each `banks` row starts with a minimum native value or a list of exact selector values, followed by one or more expanded socket references. Paired sockets change together. Inspector edits are staged in the existing device configuration dialog. The picker is read-only. Devices without a mapped bank retain the standard controls.

## Card edges

The conventional 5 V PCI and ISA contact spacing and shapes were measured from KiCad's [BUS_PCI](https://gitlab.com/kicad/libraries/kicad-footprints/-/blob/master/Connector_PCBEdge.pretty/BUS_PCI.kicad_mod) and [BUS_AT](https://gitlab.com/kicad/libraries/kicad-footprints/-/blob/master/Connector_PCBEdge.pretty/BUS_AT.kicad_mod) footprints. See the [KiCad library licence](https://www.kicad.org/libraries/license/). The drawings only show the visible face. Universal PCI uses both key gaps. VLB and MCA outlines and key clearances are illustrative. These previews must not be used as manufacturing footprints.

## Card connectors and power packages

The 3.3 V edge follows [Intel AGP 1.0, figures 5-1 to 5-3](https://www.playtool.com/pages/agpcompat/agp10.pdf#page=100). Its visible face has 21 and 41 positions at 1 mm pitch, a 1.88 mm key gap, and 5 mm between the centres of B21 and B26. The alternating pads are 1.09 mm across with 0.60 mm necks. The contact geometry stops at the bevel. It does not imply any PCB routing.

Standard posts use [Samtec TSW](https://www.samtec.com/products/tsw-101-23-t-d) proportions, 0.64 mm square on a 2.54 mm grid. Shrouded IDC bodies follow [KiCad's vertical 40-pin footprint](https://gitlab.com/kicad/libraries/kicad-footprints/-/blob/master/Connector_IDC.pretty/IDC-Header_2x20_P2.54mm_Vertical.kicad_mod). Small headers and high-density connectors have their own 2 mm and 1.27 mm grids. Some [CD audio connectors](https://www.vogonswiki.com/index.php/CD_audio_connectors) use the smaller pitch. Assignments from photos remain estimates where no connector part number is available.

The [TO-220 outline](https://www.ti.com/lit/ml/mpsf025a/mpsf025a.pdf) is drawn with bent leads ending in plated holes. The Voodoo3 reference has a five-lead [EZ1582CM](https://datasheet4u.com/pdf-down/E/Z/1/EZ1582_SemtechCorporation.pdf#page=2) with surface pads. The Voodoo2 uses a three-lead surface package. Only exposed leads are shown in the component-side view.

## Brackets and diagnostics

The shared chassis ledge follows [PCI CEM figure 6-4](https://tecsmith.github.io/homeassistant-pc-switch/specs/pci-express-card-electromechanical-specification-revision-2.pdf#page=87) and [Protocase's enclosure guide](https://www.protocase.com/pdf/guide/Motherboard%20Enclosure%20Design%20Guide.pdf#page=12). Each bracket occupies one 20.32 mm position. The drawing omits the common ledge where the bay centres would miss their brackets.

The [Micro 2000 POST Probe](https://www.minuszerodegrees.net/images3/micro_2000_post_probe_with_comment.jpg) and [ASUS PORT_80H](https://i.ebayimg.com/images/g/VCYAAOSwUXFiHv6M/s-l1200.jpg) are alternative views of the emulator's primary POST byte. Click the POST status text to open the live card. The digits stay blank until the first write. Power lamps indicate receipt of a code. The other LEDs are illustrative. Selecting another face leaves guest I/O unchanged.

See [jumper and switch references](card-switch-references.md) for the controls available in card properties.
