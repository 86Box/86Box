# Expansion settings

Choose **Preferences → General → Settings layout → Expansion**, then reopen Settings. The default is **Classic**. The **System** menu in Expansion opens the existing settings pages.

![Biostar M5ATA with a PCI bridge in slot 2 and a passive ISA riser in slot 6](expansion-m5ata.png)

Select a part to see its description. Click the description or its close button to dismiss it. The arrow keys move the selection. Enter or a double-click opens the corresponding editor.

- Select an empty slot to add a card. Search by name or browse by category. Occupied slots offer replacement and removal. Some devices have their own configuration dialog.
- Open the CPU editor to change the processor or its appearance. **Show socket** temporarily reveals the socket without removing the processor from the VM.
- Open a memory socket to change total system RAM. The drawing groups the sockets by position and leaves extra clearance between SIMMs and DIMMs. It does not configure individual modules.

## Secondary boards

Choose **Expansion boards** in a compatible slot. A DEC 21150 occupies one PCI position and provides nine slots on a secondary bus. A passive ISA riser shares the existing bus and its interrupt and DMA resources. Each gets a tab named for its host slot. Remove the cards on a secondary board before removing the board.

![The PCI bridge tab with a network adapter in the fourth downstream slot](expansion-pci.png)

## Board layouts

The Qt resources contain simplified physical layouts. Use **Load layout** to override a machine's layout with a matching version 3 JSON file. The examples in [src/qt/expansion](../src/qt/expansion) use the internal 86Box machine ID. Keep connector IDs stable when correcting a layout, as the VM stores assignments by ID.

Machines without a physical layout use a schematic showing supported buses. Its connector count does not establish how many slots a real board has. Package artwork and clearances are illustrative. The emulator does not run an image detector.
