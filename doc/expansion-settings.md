# Expansion settings

Choose **Preferences → General → Settings layout → Expansion**, then reopen Settings. The default is **Classic**. The **System** menu in Expansion opens the existing settings pages.

![Biostar M5ATA with a PCI bridge in slot 2 and a passive ISA riser in slot 6](expansion-m5ata.png)

Select a part to see its details in **Information**. The arrow keys move the selection. Enter or a double-click opens the corresponding editor. Press Escape or click an empty area to return to the board summary. Clear **Show board labels** in General preferences to hide the callouts.

- Select an empty slot to add a card. Search by name or browse by category. Occupied slots offer replacement and removal. Some devices have their own configuration dialog.
- In **Graphics**, choose **Additional graphics adapter** to keep the current primary card. **Replace primary** shows cards that can take its place. The Display page and the emulator apply the same compatibility rules. A passive riser adds connectors but cannot resolve video resource conflicts.
- Open the CPU editor to change the processor or its appearance. **Show socket** or **Show slot** temporarily reveals the connector without removing the processor from the VM.
- Open a memory socket to change total system RAM. The drawing groups the sockets by position and leaves extra clearance between SIMMs and DIMMs. It does not configure individual modules.

## Secondary boards

Choose **Expansion boards** in a compatible slot. A DEC 21150 occupies one PCI position and provides nine slots on a secondary bus. A passive ISA riser shares the existing bus and its interrupt and DMA resources. Each gets a tab named for its host slot. Remove the cards on a secondary board before removing the board.

![The PCI bridge tab with a network adapter in the fourth downstream slot](expansion-pci.png)

## PCI slots

The slots and the bridge saved with a VM apply in all three layouts, including Classic. Changing the layout does not change the hardware.

Classic does not limit PCI cards to the number of slots. If they do not fit when the VM starts, a DEC 21150 is added in the last slot and the remaining cards go behind it.

Expansion and the device tree show this bridge as a card when Settings opens, or when another machine is chosen there, and save it with **OK**. They do not add one at any other time, and allow only one. **No compatible slot** is still shown for a card that is not PCI, when the slots behind the bridge are full as well, or when the machine does not support the bridge.

## Board layouts

The Qt frontend registers **86Box-expansion.rcc** at startup and reads entries on demand. See [Drive power and asset overrides](ide-power.md). Keep it beside the executable or in the app bundle’s Resources folder on macOS. Use **Load layout** to override a machine's layout with a matching version 3 JSON file. The examples in [src/qt/expansion](../src/qt/expansion) use the internal 86Box machine ID. Keep connector IDs stable when correcting a layout, as the VM stores assignments by ID.

For custom layouts, use `label` for the text that appears on screen. If an older layout describes hardware only in that text, add the corresponding fields to the component.

| Component | Fields |
| --- | --- |
| Northbridge or southbridge | Set `kind` to `chipset_northbridge` or `chipset_southbridge`. For a heatsink, set `heatsink` to `true` inside `package`, as in [P3B-F](../src/qt/expansion/p3bf.json). |
| Real-time clock with a built-in battery | Set `kind` to `rtc_cmos` and `integrated_battery` to `true` inside `package`, as in [HOT-433](../src/qt/expansion/hot433a.json). |
| Onboard SCSI controller | Set `kind` to `onboard_scsi` and supply a `model` such as `53C875N` to select the package. |

Machines without a physical layout use a schematic showing supported buses. Its connector count does not establish how many slots a real board has. Package artwork and clearances are illustrative. The emulator does not run an image detector.

## Artwork

[expansion.qrc](../src/qt/expansion.qrc) lists the layouts and drawing profiles. Rebuild the CMake target `expansion_art` after editing an existing profile. The pack preserves `:/expansion/<machine>.json` paths in saved configurations. Load only board JSON through **Load layout**.

- [CPU profiles](../src/qt/artwork/cpu.json) give the package style, socket width and length, package width in mm and contact count. The cartridge and empty slot use the same contact banks. The gap measures the distance between pad centres across a key. The three cooler dimensions describe width, depth and height.
- [Slot profiles](../src/qt/artwork/slots.json) count contacts on one face, starting at the rear bracket. The gap is in pitch units. Conventional PCI slots default to 5 V unless the layout specifies a key or signal voltage. Secondary PCI slots inherit the host slot’s voltage. This default does not apply to PCI-X or to cards. A visual profile does not determine electrical compatibility.

The SC242 key and stagger follow Intel’s [Pentium II figures 35–36](https://datasheets.chipdb.org/Intel/x86/Pentium%20II/24365702.pdf#page=57). The SC330 uses the [Xeon cartridge envelope and contact count](https://datasheets.chipdb.org/Intel/x86/Pentium%20II%20Xeon/24377003.PDF#page=61) with approximate key spacing based on [figure 3.32](https://ptgmedia.pearsoncmg.com/images/9780789734044/samplechapter/0789734044_CH03.pdf#page=66). The [Pentium Pro pin map](https://stffrdhrn.github.io/content/2019/Intel_PentiumPro.pdf#page=67) defines Socket 8. The 286 ceramic socket follows the [3M Textool LCC drawing](https://multimedia.3m.com/mws/media/96420O/3m-tm-textool-tm-oem-lcc-production-socket.pdf#page=3).
