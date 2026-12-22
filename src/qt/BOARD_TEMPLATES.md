# Mechanical references for generic motherboard layouts

The Expansion view uses a generic layout when it has no board-specific layout.
Read the result as an illustration of the emulated machine. A mounting pattern
can establish the size of a board and its slot pitch. It cannot tell us where
an OEM installed a particular chipset, how many PCI devices have physical
connectors, or which optional headers the OEM populated.

Coordinates are in millimetres on the component side, with the rear I/O edge at
x = 0. Depth runs toward the front of the chassis. Width runs parallel to the
rear panel. The table gives **depth x width**, so a specification drawing with
the rear at the top must be rotated for this view. The extra decimal places
in converted dimensions preserve the source grid (25.4 mm per inch).

## Board outlines

| Family | Reference envelope (mm) | Mechanical basis |
| --- | --- | --- |
| XT | 304.8 x 215.9 | [IBM 5160 Technical Reference, April 1983, System Board](https://minuszerodegrees.net/manuals/IBM_5160_Technical_Reference_APR83.pdf#page=15) gives approximate dimensions. The XT has eight connectors. |
| AT | 350.52 x 304.8 | [IBM 5170 Technical Reference, March 1986, System Board](https://www.minuszerodegrees.net/manuals/IBM/IBM_5170_Technical_Reference_MAR86.pdf#page=18) describes two planars. Use the type 1 outline. Type 2 was narrower at 9.3 inches. |
| Baby AT | 331.216 x 217.678 | [Mueller, Upgrading and Repairing PCs, 6th ed., Fig. 4.1](https://ptgmedia.pearsoncmg.com/imprint_downloads/informit/que/upgrading/fourteenth_edition/DVD/PCs6th.pdf#page=100) gives an 8.57 by 13.04 inch example and mounting coordinates. Baby AT is a convention with many shorter boards. |
| LPX | 330.2 x 228.6 | [Intel CU430HX, Fig. 2](https://www.infania.net/misc/moboarchive/POWER_UTILS/cd4/intel/28183901.pdf#page=10) is the full-size example. [Intel RU430HX, Fig. 2](https://www.elhvb.com/mboards/Intel/files/oem/RU430HX/28181002.PDF#page=9) illustrates a much shorter 8.6 inch implementation. Riser geometry varies. |
| NLX | 254 x 209.55 | [Intel NLX 1.8, section 3.1.2 and Figs. 3-8](https://xdevs.com/doc/_PC_HW/Form_factors/nlx1_8.pdf#page=16) permits 10-13.6 inch lengths and 8-9 inch widths. Use the [Intel BL440ZX, Fig. 4](https://www.infania.net/misc/moboarchive/Intel/BL440ZX_72609201.pdf#page=41) outline and mounts. The [340-contact interface](https://xdevs.com/doc/_PC_HW/Form_factors/nlx1_8.pdf#page=28) runs along the edge to a riser. |
| ATX | 243.84 x 304.8 | [ATX 2.2, sections 3.1-3.3, Figs. 2-3](https://www.synthmind.com/developer_specs_atx2_2.pdf#page=9). Up to seven card positions. Hole B is historical on full ATX. |
| microATX | 243.84 x 243.84 | [microATX 1.2, Figs. 2-3](https://xdevs.com/doc/_PC_HW/Form_factors/matxspe1.2.pdf#page=10). Four positions with the same rear datum and pitch as ATX. |
| FlexATX | 190.5 x 228.6 | [FlexATX addendum 1.0, Table 2 and Fig. 2](https://xdevs.com/doc/_PC_HW/Form_factors/FlexATXaddn1_0.pdf#page=7). The profile allows three positions within the smaller outline. |
| Mini-ITX | 170 x 170 | [VIA Mini-ITX, Table 2](https://linuxdevices.org/ldfiles/misc/Mini-ITX.pdf#page=7) gives the square outline. [Intel Mini-ITX addendum 1.1, Table 3](https://www.manualshelf.com/manual/intel/t7200/mini-itx-addendum-version-1-1-to-the-microatx-motherboard-interface-specification-version-1-2/page-1.html) lists mounts C, F, H and J. |
| BTX / microBTX / nanoBTX / picoBTX | 266.70 x 325.12 / 264.16 / 223.52 / 203.20 | [BTX 1.0b, Table 6 and Fig. 2](https://xdevs.com/doc/_PC_HW/Form_factors/BTX_Specification%20v1.0b.pdf#page=11). Seven, four, two and one positions respectively. The expansion bank is on the other side of the rear I/O area compared with ATX. |

The original [IBM 5150](https://ozgurkazancci.com/ibm/IBM_5150_Technical_Reference_6025005_AUG81.pdf#page=22)
had an approximately 11 by 8.5 inch board. Its [five openings on 1 inch centres](https://www.lo-tech.co.uk/wiki/IBM_Personal_Computer_System_Case)
are a distinct case from the XT. The PC variant uses a 279.4 x 215.9 mm
outline. A form factor with a riser does not establish the number or electrical
layout of the riser's slots.

The profile selector prefers a named form factor or a known machine. Where
these are unavailable, bus types, processor generation, PS/2 capability and
the number of expansion positions guide the choice. This is a heuristic.
For example, the AT envelope approximates a Micro Channel planar, and
different OEM risers can use the same LPX illustration.

## Expansion geometry

* [PCI Local Bus 2.2, section 5.2.2, Figs. 5-33 to 5-35](https://www.elhvb.com/mobokive/archive/Chaintech/other/pci22.pdf#page=198)
  uses 20.32 mm centres for ISA/EISA and 21.59 mm for Micro Channel. The
  conventional PCI layout permits one shared position at the transition.
  A PCI and an ISA socket sharing that position accept one card between them.
  A PCI device number is a logical address. Onboard functions and bridge
  devices need not correspond to additional openings.
* In [ATX Fig. 3](https://www.synthmind.com/developer_specs_atx2_2.pdf#page=12)
  and [microATX Fig. 3](https://xdevs.com/doc/_PC_HW/Form_factors/matxspe1.2.pdf#page=12),
  the rear mounting datum is 10.16 mm inboard. Add 0.600, 1.225 and
  2.232 inches respectively to obtain the **pin 1** depths of ISA (25.40 mm),
  PCI (41.275 mm) and AGP (66.853 mm). The first ISA pin row lies
  (0.650 - 0.500) inches or 3.81 mm from the expansion end on full ATX.
  The housing extends around the contacts. Its outside corner and centre
  line have different offsets from the pin datum.
* [AGP 1.0, chapter 5](https://www.dcs.ed.ac.uk/home/ecole/agp/agp10.pdf#page=99)
  reuses a PCI bracket position with a different connector setback.
  [VESA VL-Bus 2.0, section 8.1](https://bitsavers.trailing-edge.com/pdf/vesa/VLB/VL_Bus_2.0_199311.pdf.PDF#page=66)
  places the extension in line with its host bus. The last host pin and first
  extension pin are 12.70 mm apart, centre to centre. Both parts occupy one
  row. The specification leaves the choice of rows to the designer.

## Clearance and connectors

[ATX 2.2, sections 3.3-3.4](https://www.synthmind.com/developer_specs_atx2_2.pdf#page=11)
recommends keeping parts below 15.2 mm in the full-length card path. This
is a height limit. In a plan view, reserve space for tall memory, coolers,
regulators and upright cable plugs. Low parts can fit beneath a card.
The rear opening measures 158.75 x 44.45 mm in the **chassis plane**.
The second dimension is vertical. The board drawing shows the accessible
connector area reaching 22.86 mm beyond the rear mount datum.

Place disk and front-panel connectors near the front, accounting for the
cable plug and drive bays. Keep the CPU supply near the regulator. ATX
recommends these locations and leaves exact coordinates to the manufacturer.
Older AT designs often use a rear DIN keyboard connector with other I/O on
brackets. For examples of contemporary rear ports, three-pin fans, 34-pin
floppy, 40-pin IDE and front-panel groups see
[Intel SE440BX, Figs. 5-7 and connector tables](https://ftp.infania.net/pub/Windows%20Drivers/Intel/SE440BX/69114101.pdf#page=24).
An activity LED header alone is insufficient evidence for onboard SCSI.
[Supermicro 440GX, motherboard features](https://www.supermicro.com/manuals/motherboard/440GX/MNL-018.pdf#page=22)
shows actual 50- and 68-contact SCSI interfaces. [Intel DH61WW, Fig. 12](https://static6.arrow.com/aropdfconversion/64c992e61b78adb0aa4a3133efce4bd697f5caaf/dh61ww_techprodspec06.pdf#page=50)
illustrates a later two-port USB header keyed at pin 9. Shrouds, blank
positions and optional headers vary across vendors and eras.

[Intel's 440BX design guide, Figs. 2-2 and 2-3](https://www.synthmind.com/29063401.pdf#page=26)
shows the processor, host bridge, memory, graphics and I/O relationships on
ATX and NLX. These examples guide placement when coordinates are unknown.
Keep the socket, heatsink, retention hardware and fan together when reserving
space. Compare the [PGA370 Pentium III mechanical drawings, section 5.3 and Figs. 30-31](https://lafibre.info/images/materiel/200106_intel_pentium3_coppermine_socket370.pdf#page=80)
with the [BTX thermal module zones, Figs. 3-4](https://xdevs.com/doc/_PC_HW/Form_factors/BTX_Specification%20v1.0b.pdf#page=13).
Each applies to its stated hardware. A generic 2D envelope approximates
component and cable clearance and cannot certify a physical build.

## Applying the guides

In the Expansion view a slot ID identifies a connector. A shared bay ID
identifies one chassis opening. Explicit assignments take precedence, including
the Dell risers with multiple shared positions. On calibrated boards without
bay data, a PCI connector and a parallel ISA, EISA or VLB connector can share
one opening. The inferred range of 9 to 17.5 mm between their centrelines
allows for variation around the measured 11 to 16 mm offsets in the bundled
layouts. Check the rear setback too. A full-pitch separation alone does not
imply a shared bracket. See [PCI 2.2 §5.2.2](https://www.elhvb.com/mobokive/archive/Chaintech/other/pci22.pdf#page=198).

Use the [VA-503+ layout](https://www.elhvb.com/mobokive/archive/fic/manual/VA-503plus/VA-503plusA2AddEn.pdf#page=1)
and [Biostar M5ATA drawing](https://www.dosdays.co.uk/media/biostar/BIOSTAR_M5ATA_jumper_settings.pdf)
as examples of AT cable routing. Keep breakout headers near the rear and
the switch and LED header near the front corner. Prefer an edge-aligned
IDC bank near the AT power connector or along the front edge of an ATX
board. If clearance is insufficient, rotate or split the bank.

Photo regions locate the centre of a package. Explicit physical dimensions
take priority. The [Intel 82443BX package drawing](https://media.digikey.com/pdf/Data%20Sheets/Intel%20PDFs/82443BX.pdf#page=131)
gives a 35 mm square body. A round metal insert is opt-in via
`package.finish = "round_slug"` or a card's `finishes` map keyed by reference
designator. The component type alone does not establish its finish.

## Power and package references

A voltage setting describes the supply a CPU needs. It does not specify the
number of converter phases. Fixed 5 V boards can use the PSU rail directly.
A 3.3 V processor on a 5 V AT supply or a VRE processor can still require
a regulator. See [Linear Technology AN63](https://www.analog.com/media/en/technical-documentation/application-notes/an63.pdf)
and [Intel AP-579](https://www.ardent-tool.com/CPU/docs/Intel/Pentium/243187-002.pdf).
[VRM 8.2](https://www.kentie.net/article/deskproupgrade/vrm8.2.pdf) describes the
VID-controlled supply for the cartridge generation. SE440BX-2 and AX6BC
photos guide the upright toroid and capacitor banks. MS-6318 illustrates
an input and output inductor around one switching stage. Generic layouts
estimate the circuit and component sizes. No simulated supply behavior changes.

The [Vérité V1000-E close-up and full board](https://vgamuseum.ru/gpu/rendition/rendition-verite-v1000-e/)
show a flush insert, short leads and diagonal recesses. Use a diameter close
to 78% of the body width excluding leads. This is also the visual default
for an explicitly requested round insert on a BGA.

For the 100-lead 386SX see the [Intel PQFP outline](https://mark-ogden.uk/files/intel/publications/231658-006%20Microcommunications-Jan91.pdf#page=126)
and [NG80386SX-33 photograph](https://s3.amazonaws.com/s3.timetoast.com/public/uploads/photos/12685783/Intel_NG80386SX33_top.jpg).
The moulded guards run past the lead tips. Nominal spans are 19.05 mm for
the body, 22.352 mm for the leads and 22.86 mm across the guards.
