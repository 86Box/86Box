# Network routing

**Routing → Network** shows the network cards and modems on the left, what the host offers on the right, and a cable for each connection. Below that is the phone book of the modems. This page is for people who change the code.

## In short

- The connections are a **view of the settings pages**. They store nothing: no new configuration keys, no positions. Drawing a cable sets the controls of the Network or the PCMCIA page, as a user would, and only OK in Settings saves them.
- It uses the blocks and cables of the other Routing tabs.
- Nothing in the emulator core was changed for it.

## What a cable means

| Cable | Setting |
| --- | --- |
| to an interface in the PCap box | mode PCap, with that interface |
| to Local Switch | mode Local Switch: the cards share it, also with other 86Box machines on this host and its network |
| to SLiRP | mode SLiRP: each card has a network of its own |
| taken off | Null Driver. The link state of a card is another setting, and is not touched |

- PCap lists the interfaces in use, and others up to two. **Show all** on the box lists the rest.
- VDE, TAP and the Remote Switch need a name. They are shown, in grey, only for a card that has them, and are set up on the page of the card.
- PLIP takes SLiRP only, as `network_attach()` forces it. Another mode in the configuration is shown as SLiRP.
- A modem is always on SLiRP, so its cable is fixed. Calls to an address or an entry of the phone book do not go through it.
- A cable is taken off or moved by pulling on its end or on the cable, with Delete once it is clicked, or from the context menu. The other tabs work the same way. An input with several cables starts a new one, unless one of them is selected.
- **Routing…** in the context menu of a network card or a modem in the device tree opens this tab, as it opens the tabs of video and sound cards.
- A double-click opens the page of a card, or the settings of a modem. "TFTP boot" marks a card whose SLiRP has a TFTP folder or a boot file.

## Phone book

A phone book tells a modem which address a number calls. It is the text file of the modem's **Phonebook File** setting, which this page edits.

- **The format is that of the modem**: a number, an address, and the rest of the line, which the modem ignores and the page shows as the name. Lines that the modem skips stay in the file as they are, and so does every line that is not edited.
- **0000 is built in.** `modem_dial()` connects it to SLiRP, unless the file has an entry for it. It is listed first, in grey, and is not in the file. An entry with the address 0.0.0.0 does the same for another number.
- **It always looks the same.** Without a modem on a COM port it is greyed out.
- **A phone book belongs to its file, not to the modem.** Two modems with the same file share it, and the page says so. **Save a copy…** gives the selected modem a file of its own. Nothing is copied or separated by itself.
- A modem without a file gets `phonebook_com2.txt`, by its port, in the folder of the machine, or the next name that is free. The file and the setting are made with the first number.

| When | Then |
| --- | --- |
| a modem is put on a COM port | its phone book is empty, with only 0000. That is enough for the Internet: nothing has to be set |
| no number is added | no file is made, and the configuration stays as it is |
| the first number is added | OK makes the file, and sets it for the modem |
| the modem is taken out and put back | the numbers are still there |
| the modem goes to another port | its phone book is empty: the setting belongs to the port. **Change…** selects the old file |
| the file is gone | the phone book is empty, and OK makes the file again once there is a number |

- **Nothing is written before OK.** If a file was changed by another program in the meantime, OK asks before it is overwritten. If one cannot be written, Settings stays open and nothing is saved.
- After OK a running modem is started again with the new phone book, as after its Configure window. The machine is not reset, but a call is cut off.
- The setting has the full path, as from the Configure window: `plat_fopen()` looks for a relative one in the folder of the machine on Linux and macOS, but not on Windows.

## Files

All are in `src/qt`.

| File | Contents |
| --- | --- |
| `qt_settingsrouting_network.cpp` | The tab: what it lists, which cables it allows, what they set. |
| `qt_networklink.hpp` | `NetworkLink`: the mode and host interface of a card. |
| `qt_phonebook.cpp` | `PhoneBook`: the lines of a phone book file. |
| `qt_settingsphonebook.cpp` | The phone book page: the modems, their files, and when these are written. |
| `qt_settingsinputrouting.cpp` | Drawing. A block with `Node::sockets` has a labelled input for each. |

## Interfaces to the other pages

| Page | Used |
| --- | --- |
| `SettingsNetwork` | `netCard()`, `netCardName()`, `link()`, `setLink()` |
| `SettingsPcmcia` | `netCardName()`, `link()`, `setLink()`, which ask the `NetLinkOptions` of the socket |
| `SettingsPorts` | `modemPorts()`, `configureModem()`, `modemConfigured()`, `modemChanged()` |

`setLink()` does nothing for a mode the page does not offer. The core is only read: `network_devs`, `network_ndev` and the name of a card. The limits of a phone book are those in `modem_common.h`.

## Limits

- Cards cannot be added or removed here.
- The TFTP folder, boot file and subnet of a card are kept only while it is on SLiRP: `save_net_conf()` drops them after OK with another mode, whichever page set it.
- The page cannot tell that another machine uses the same phone book. A cloned or moved machine keeps the path of the old file.
- The AC'97 softmodem of development builds has a phone book of its own, which is not shown.
- A PCap interface that is gone from the host is already "None" when the configuration is loaded, so its name cannot be shown.

## Test

`tests/qt/qt_network_routing_smoke.py` starts the real program with `--settings`, draws the cables with the mouse, and checks the pages, that Cancel changes nothing and that OK saves. The host interfaces come from a libpcap made for the test. It needs Linux, a compiler, `pkg-config`, Qt 6 as shared libraries and the ROMs, so it is run by hand.

```sh
python3 tests/qt/qt_network_routing_smoke.py --emulator build/src/86Box --roms ../roms --verbose
```

`tests/qt/qt_phone_book_smoke.py`, with the same options, does the same for the phone book: it checks the files byte for byte, for new, edited, shared and copied ones, after OK and after Cancel.

Not covered: Windows, macOS, VDE, TAP, the Remote Switch, and traffic in a running machine.
