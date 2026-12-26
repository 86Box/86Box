# Device tree

The device tree is the third settings layout, beside Classic and [Expansion](expansion-settings.md). It shows the machine as a tree, by connection or by category, and lets devices be added and removed there. This page is for people and agents who change the code: what each part does, which interfaces it relies on, the rules it keeps, its limits and its tests.

The layout is chosen with **Preferences → General → Settings layout**, stored as `expansion_mode = 2` in the global configuration (0 is Classic, 1 is Expansion).

## In short

- The tree is a **view of the settings pages**. It stores nothing in the configuration and has no model of its own: it reads the controls of the pages, and changes them as a user would.
- It is rebuilt from scratch after every change. No entry outlives a refresh.
- It runs on top of the Expansion page, whose board view stays alive but hidden.
- It shows **only what can be queried**. There are no tables of exceptions by machine or device.
- If existing code does not allow something, the tree does not work around it. It is listed among the [problems to solve](#problems-to-solve) instead.

## Files

All are in `src/qt`.

| File | Contents |
| --- | --- |
| `qt_expansion_tree.hpp`, `.cpp` | `Expansion::DeviceTree`, the widget: the two views, the filter, the selection. Knows nothing about 86Box; the unit test builds it without the emulator. |
| `qt_expansion_treebinding.hpp` | `ExpansionTreeBinding`, which joins the widget to the settings pages. Its header comment lists every control and member it uses. |
| `qt_expansion_treebinding.cpp` | Selection, what a double-click opens, what Add does on a node, the context menu. |
| `qt_expansion_treeentries.cpp` | `refresh()` and the `add…()` functions that list what the machine holds. |
| `qt_expansion_treeactions.cpp` | What fits a place, the menu and dialog that offer it, adding and removing. |
| `qt_expansion_treecommon.hpp` | Shared by the last three: row numbers and the table of categories. |

## How it works

### Refresh

`SettingsExpansion::refresh()` calls `ExpansionTreeBinding::refresh()`, which makes a flat `QVector<TreeEntry>` and gives it to `DeviceTree::setEntries()`. An entry names its parent by index, so **a parent must come before its children**. The order is:

1. the machine, the processor and the memory with its sockets;
2. `addBoard()`: buses, bridges, slots and cards, and recursively any secondary board;
3. `addOnboard()`: coprocessors, built-in video, sound and network, MIDI;
4. `addPorts()`: keyboard, mouse, cassette, cartridge, COM, LPT and game ports;
5. `addUsb()` and `addPcmcia()`;
6. `addDrives()`: last, as drives hang on entries made before.

### Rows

An entry is identified by its board and row. Board 0 is the motherboard, higher numbers are the secondary boards in tab order.

| Row | Entry | Edited by |
| --- | --- | --- |
| -1 | the board, or the machine | Expansion page |
| 0, 1 | processor, memory | Expansion page |
| 2 and up | slots, then the components of the board | Expansion page |
| -1000 and below, a hundred for each board | buses and bridges | nothing |
| -100000 - n | entry n of `others`: ports, drives, onboard devices | the page that `Other` names |

### `Other`

`ExpansionTreeBinding::Other` describes an entry that another page holds: the target of `Settings::showManagerProperty()`, a tab or `DriveTreeView`, the place of a drive (`bus`, `unit`), the kind of port (`plug`, `port`) and the combo box with the device in it (`list`). With a `bus` but no `target` it is a free place for a drive.

### Adding

What fits is worked out in one place, and shown in two ways:

1. `driveChoices(bus, unit)` or `portChoices(port)` returns a list of `Choice`: icon, name, category, and the function that adds it.
2. `choiceMenu()` makes the menu of the **Add** button, `pick()` shows the dialog. The menu belongs to the button (`QPushButton::setMenu()`), so Qt places it and draws the arrow. `updateButtons()` sets it for each selected node, and there is none where Add opens something else.
3. `take()` runs the choice, refreshes and restores the selection.

| Action | On a free place or port |
| --- | --- |
| Add button | menu; devices of several kinds go in a submenu for each category, and **More…** opens the dialog |
| Add in the context menu | the same menu, as a submenu |
| Double-click | dialog with the whole list |
| Keyboard port | always the dialog |
| Add on the Input devices heading | dialog that asks for the port, then the dialog of that port |
| Empty slot | the card picker of the Expansion page |
| Bus, or a category of cards | the card picker of the first free slot that takes such a card, on the motherboard first; greyed out if none does |

### Removing

`removeDevice()` makes the call that the other layouts make: `SettingsExpansion::removeSlot()` for a card, `SettingsHarddisks::removeDisk()` or `DriveList::remove()` for a drive, and "None" in the combo box for a device on a port.

## Rules

- **A free port takes Add, a port in use takes Remove.** Nothing is swapped in place. `portChoices()` is empty for a port in use, and a double-click opens its page.
- **Only what is not in the machine yet is offered**: it takes one mouse, one tablet, one kind of joystick.
- **The keyboard is the exception.** There is no "None" for it, so its type is changed in place and it has no Remove.
- **Nothing is written before OK**, as the pages do the writing. Configure dialogs are different, see [Problems to solve](#problems-to-solve).
- **Copy no logic.** If a page knows something the tree needs, make its function callable.

## Interfaces to the core

All of these only read. Anything the tree says about a machine or device comes from here.

| Call | Used for |
| --- | --- |
| `machine_has_bus()` | which buses and ports there are: PCI, ISA, PS/2, AT, XT, HIL, C-bus, cassette, USB |
| `machine_has_flags()`, `machine_has_flags_64()` | built-in video, sound, network, SCSI, game port, keyboard and USB |
| `machine_has_cartridge()`, `cart_fns` | cartridge slots and what is in them |
| `machine_get_vid_device()`, `machine_get_snd_device()`, `machine_get_net_device()`, `machine_get_scsi_device()` | names of the built-in devices |
| `machine_chipset_description()` | the host bridge |
| `keyboard_get_device()`, `mouse_get_device()`, `tablet_get_device()`, `joystick_get_usb_device()` | what a device plugs into |
| `sound_card_getdevice()`, `network_card_getdevice()` | USB speakers, and network cards on a COM or LPT port |
| `char_get_device()` | the device on a COM or LPT port, given to `SettingsPorts::deviceFamily()` |
| `usb_card_get_device()`, `usb_msd_get_device()` | the entry that USB devices and drives hang on |
| `pcmcia_controller_is_internal()`, `pcmcia_controller_is_pci()` | where the PC Card bridge goes |
| `pcmcia_card_get_name()`, `pcmcia_card_get_device()`, `pcmcia_card_is_network()`, `pcmcia_card_is_scsi()` | the PC Cards |

**Device flags** decide what fits a port: `DEVICE_COM`, `DEVICE_LPT`, `DEVICE_PS2_KBC`, `DEVICE_USB`, `DEVICE_HIL` and `DEVICE_ISA`. A new mouse or parallel network card with the right flag shows up without a change here.

**Drives find their controller by device and instance.** `Harddrives::ControllerGroups` gives the owner of a drive as a `device_t *` and an instance, and the slot entries are kept under the same pair in `cardNodes`. Two cards of one kind differ only by instance.

## Interfaces to the Expansion page

`ExpansionTreeBinding` is a friend of `SettingsExpansion` and of `Settings`. Only the binding reads their internals.

**The page calls the tree** in three places: its constructor makes the binding in tree mode, `refresh()` calls `refresh()`, and `selectRow()` calls `selected()`.

**The tree uses of the page:**

| Member | Used for |
| --- | --- |
| `layout`, `children`, `hosts`, `active`, `tabs` | the boards, their slots and components |
| `assignments`, `assignedName()`, `occupiedBay()` | the card in a slot, and slots blocked by a neighbour |
| `memoryPopulation()` | the size and bank of each memory socket |
| `currentRow()`, `selectRow()` | the selection, kept in step both ways |
| `cardChoices()`, `chooseCard()`, `ensureCardPages()` | whether a slot takes a card of a category, and the card picker for it |
| `editRow()`, `editSystem()` | what a row opens, and the processor and memory editors |
| `removeSlot()`, `showSlotContextMenu()` | removing a card, and the menu of a slot |

**Shared with the board view** in `qt_expansion_controls`: `cardBinding()` tells which selector a card is in, and `cardStyle()` gives its icon and `treeCategory`. A new `CardKind` only needs one of the `TreeCategory` values there.

## Interfaces to the other pages

`Settings` builds these pages when it opens in tree mode, as the tree reads their controls. **They are found by object name**, so renaming one drops its entry without a build error; the smoke test catches that.

| Page | What is used |
| --- | --- |
| Settings | `currentMachine()`, `currentPcmciaCard()`, `currentFdc()`, `currentScsiCard()`, `showManagerProperty()`, `openPageDialog()` |
| Machine | the combo boxes of the machine, processor and FPU, the Weitek check box and the RAM spin box |
| Ports | the COM, LPT and USB controls, `deviceFamily()`, `updatePortControls()` |
| Input | the keyboard, mouse, tablet and joystick combo boxes, and the Configure buttons of the mouse and tablet |
| Sound, Network, Display | their combo boxes, for built-in devices, USB speakers and network cards on a port |
| Hard disks | `addDisk()`, `removeDisk()`, `modelName()` and the drive view |
| Floppy, CD-ROM, removable, tape | `DriveList::canAdd()`, `add()`, `canRemove()`, `remove()` and `SettingsFloppyCDROM::modelName()` |
| Any drive page | `Harddrives::populateBuses()`, `populateBusChannels()`, `channelName()`, `ControllerGroups` |
| Any device | `DeviceConfig::ConfiguredPort()`, the port in the saved settings of a device |

## Logic of its own

Most of the code lists what a page or the core says. This is what it works out itself, and where to connect to it.

| Logic | Where | How to connect to it |
| --- | --- | --- |
| What fits a port | `portChoices()` | Give the device the right `DEVICE_*` flag. A new list of devices is one more `offer()` call with its object name, icon, category and test. |
| What fits a place for a drive | `driveChoices()` | Nothing to do: `DriveList::canAdd()` decides. |
| Menu or dialog | `choicesFor()`, `choiceMenu()`, `pick()` | Both show the same `Choice` list. Fill that, not the menu. |
| Buses under one another | `addBoard()` | A new `Expansion::Bus` goes in one of its groups. On a PCI machine AGP hangs on the host bridge, ISA and EISA on a bridge of their own. |
| Which keyboard connector | `addPorts()` | Machine flags, then `port_din` and `port_ps2…` components of the layout. "Adapter" is shown when the plug of the keyboard differs. |
| Primary to Quaternary, Master and Slave | `placeName()` | From the IDE channel number. |
| Free places of a controller | `addDrives()` | From `populateBusChannels()` and `ControllerGroups`. IDE and ATAPI share their places, so each is listed once. |
| Built-in controllers that are not selected | `addOnboard()` | Selected ones come from `ControllerGroups`, with their drives. The floppy controller has the same text on every machine, see [Onboard controllers](#onboard-controllers). |
| Whether onboard IDE can be turned off | `addDrives()` | From `MACHINE_IDE_INTERNAL`, as in `ide_plan()`. |
| Network cards on a port | `addPorts()`, `portChoices()` | By the flag of the card and its `ConfiguredPort()`. |
| USB speakers | `addUsb()`, `portChoices()` | They are sound cards with `DEVICE_USB`, and take the first free sound card list. |
| Port in use | `SettingsPorts::updatePortControls()` | Follows what is chosen in the dialog. Call it after changing a mouse, tablet or network card. |
| Keeping the selection | `keepsSelection()`, `selectPlace()`, `selectPort()` | After a change, select by place or port. Row numbers change with every refresh. |
| Where a device sits, in the category view | `DeviceTree::location()` | From the parents of the entry. |

### Exceptions

Few are left, and each has a reason. Please do not add one for a single machine or device: the data should say it.

- **Keyboard:** changed in place, as there is no "None" for it.
- **Tape drives on a parallel port** are directly under the port, as they have no adapter.
- **LPT is left out of the buses with free places**, as it is among the ports. **Tape drives on the floppy controller are added** to them, as the list of buses is that of the hard disks.
- **Hard disks and CD-ROM drives** are asked for their model, as their lists show the image or the medium.
- **DIP memory:** the chips of a bank are one row, by the banks of `memoryPopulation()`.
- **An FPU inside the processor** is not listed, as it cannot be changed.
- **MIDI** is only listed when something is connected, as there is no telling which card has the port.
- **Printers on a parallel port** and the other families come from a fixed list in `SettingsPorts::deviceFamily()`, which the Ports page had already.

## Extending it

- **A new category:** add it to `TreeCategory` before `Other`, its name to `categoryTitle()`, and a row to `categories` with its icon and what its heading opens.
- **A new kind of port:** add a value to `Plug`, list the port in `addPorts()`, and say what fits it in `portChoices()`. The menu, the dialog and Remove then work by themselves.
- **A new kind of drive:** add its category with the name of its `DriveTreeView`. Listing, adding and removing follow from the view and its `DriveList`.
- **A new device on a COM or LPT port:** give it a family in `SettingsPorts::deviceFamily()`, else it is under Other peripherals.
- **After any of these**, add it to a configuration of the smoke test.

Common mistakes:

- Keeping a reference to an entry of `others` across `page->refresh()`: the refresh clears the list. Copy it first.
- Opening a dialog straight from a double-click: it may rebuild the tree under the event. `activate` defers it with a timer.
- Adding an entry before its parent.

## Problems to solve

These get in the way today. The cause is in shared code or in the data, so each is to be settled there, with whoever owns it, and not worked around in the tree.

### Settings

- **Ports are scattered.** What is on a COM or LPT port is kept in several places, both in the settings pages and in the configuration: the Ports page has most devices, the Input page serial mice and tablets, the Network page network cards, and the drive pages parallel drives. Each needs logic of its own to be collected. The next three problems follow from this.
- **The COM port of a serial mouse or tablet** can only be set in its Configure dialog. Adding one opens that dialog, and the port has to be chosen there, whichever port was clicked.
- **A drive on a parallel port** may end up on another port than the one clicked. The drive dialogs treat the port and its adapter as one channel, so the tree cannot ask for a port alone, and they take the first free one. For a hard disk, the bus is chosen in the dialog as well.
- **A parallel network card** is only offered on the port it is set to, as the port is among its settings.
- **Configure writes at once.** Cancel in Settings does not undo it.
- **Changing a device takes two steps**, Remove and then Add. An earlier version replaced it in place; how that should behave is still to be agreed on.

### Data

- **MIDI, game port and OPL:** the tables do not say which card provides them. MIDI devices are therefore listed under the machine.
- **USB:** the number of ports, and which device is on which, is only known when the machine runs. The tree shows one free port.
- **The keyboard connector** is worked out from the machine flags and the board layout. The core could state it.
- **Links of PLIP, the modem and PC Cards:** PLIP and the modem are set to SLiRP when the machine starts, which the settings cannot query. PC Cards keep their link settings apart from the other network cards.
- **Floppy drive numbering** on the controller is left for a separate change.
- **Biostar M5ATA:** a memory socket is labelled "ram simm72", which comes from its layout.
- **The PC-98 printer** (`lpt_prt_pr201_device`) is missing from `SettingsPorts::deviceFamily()`, so it is not listed among the printers.

### Onboard controllers

- **The floppy controller cannot always be turned off.** Some machines only add theirs when Internal is selected, but the Super I/O chips add one in any case. The tree cannot tell which applies, so it says "Not selected (may still be active)". With a card selected, the drives are shown on the card, though the onboard controller may have the first four.
- **No flag tells which machines have a floppy controller.** `MACHINE_FDC` is missing from many that do, so the entry is shown on all of them, except the PC-98, which always uses its own.
- **Onboard IDE is always on**, except on the machines with `MACHINE_IDE_INTERNAL`. None in the list of controllers does not turn it off, so the tree says "Always on for this machine". That of a built-in sound chip goes with the sound.
- **An IDE card left without a free channel** is only pointed out in the channel list of the drive dialogs, not in the tree.
- **SCSI buses are numbered in the order the controllers start.** Without the onboard one, its drives go to the next controller, and those of that one may be left without any. To avoid this, a drive would have to be stored with its controller.

## Future directions

Nothing is wrong without these. They are what the tree could show or do next, and most need support in the core first.

- **Nesting in the configuration.** The configuration is flat, and has no common way to say what a device is plugged into. Devices behind other devices, such as the hubs and daisy chains below, need an agreed way to store that first. Whether that is a reference to the parent or a format with a tree of its own concerns all of 86Box, not only this module.
- **Media:** inserting and ejecting media from the tree. Media change at once, while settings are applied on OK, so the two have to be reconciled. Cartridges are only shown for the same reason. The Media menu also belongs to the main window of a running machine, so it is not there when Settings is opened on its own, as from the VM manager.
- **Network connections:** showing what a card is connected to, such as SLiRP, PCap, TAP or a switch. The Routing dialog may be the better place, together with virtual switches and a NAT router.
- **Starting without a keyboard**, or detaching it. The core always has one today.
- **Nested USB hubs.** Only one hub can be chosen. The tree could show a chain of them, up to something like the [USB cart of death](https://devblogs.microsoft.com/oldnewthing/20240521-00/?p=109786).
- **More than one processor.** The tree can show several sockets under a machine. Dual-socket boards with a choice of processor for each would be a first step, and symmetric multiprocessing a later one.
- **Daisy chains on a parallel port**, listed one under another.
- **VFIO devices.** Their names and PCI slots are only known later than the tree is built.
- **C-bus, CardBus and the PCjr sidecar.** Neither the tree nor the Expansion page has slots for them.

## Tests

### Unit test

`tests/qt/qt_expansion_tree_test.cpp` tests the widget alone, without the emulator or ROMs: connections, categories, hiding empty places, selection, activation, scrolling and switching views. It also checks that the saved names of `cardBindings()` are unique and match their pages. It runs in CI as `ExpansionTree`.

```sh
cmake -B build-tests -G Ninja -D BUILD_TESTING=ON
ninja -C build-tests expansion_tree_tests
ctest --test-dir build-tests -R '^ExpansionTree$' --output-on-failure
```

### Smoke test

`tests/qt/qt_expansion_tree_smoke.py` starts the real program with `--settings` and preloads `qt_expansion_tree_smoke.cpp`, which uses the dialog as a user would. It needs Linux, a compiler, `pkg-config`, Qt 6 as shared libraries and the ROMs, so it is run by hand. Everything it writes goes to a temporary directory.

```sh
python3 tests/qt/qt_expansion_tree_smoke.py --emulator build/src/86Box --roms ../roms --verbose
```

Run 86Box from its build directory: a copy without its assets fails on the secondary boards. `--all` also switches through every machine that has its ROMs, `--workers` sets how many run at a time, and `--verbose` prints the trees.

For each configuration it:

- selects every node in both views, with and without empty places, and checks that the selection stays;
- double-clicks every node and category heading, and opens every context menu;
- checks that both views hold the same devices with the same icons;
- checks that the Add menu and the dialog offer the same;
- adds, plugs in and removes the devices listed for it, then removes everything that can be;
- checks that the configuration file is unchanged after Cancel, and written after OK.

The tables at the top of the script hold the cases:

| Table | Contents |
| --- | --- |
| `CONFIGS` | the machine, its configuration, and text the tree must show |
| `ADD` | drives to add: `place=drive` |
| `PLUG` | devices to plug in: `port=device=entry=shown`. `None` removes, and `!` marks what must not be offered |
| `ICONS`, `CATEGORIES` | the icon and category of a device |
| `ABSENT` | text the tree must not show |
| `REMOVED` | what Remove must have taken out |
| `SAVED` | what must be in the file after OK |

`controls()` collects the object names from the source of the tree, and the test fails if a page no longer has one.

Not covered: Windows, macOS and real game controllers.
