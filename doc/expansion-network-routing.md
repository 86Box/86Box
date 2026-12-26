# Network routing

**Routing → Network** shows the network cards and modems on the left, what the host offers on the right, and a cable for each connection. This page is for people who change the code.

## In short

- The tab is a **view of the settings pages**. It stores nothing: no new configuration keys, no positions. Drawing a cable sets the controls of the Network or the PCMCIA page, as a user would, and only OK in Settings saves them.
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
- A double-click opens the page of a card, or the settings of a modem. "TFTP boot" marks a card whose SLiRP has a TFTP folder or a boot file.

## Files

All are in `src/qt`.

| File | Contents |
| --- | --- |
| `qt_settingsrouting_network.cpp` | The tab: what it lists, which cables it allows, what they set. |
| `qt_networklink.hpp` | `NetworkLink`: the mode and host interface of a card. |
| `qt_settingsinputrouting.cpp` | Drawing. A block with `Node::sockets` has a labelled input for each. |

## Interfaces to the other pages

| Page | Used |
| --- | --- |
| `SettingsNetwork` | `netCard()`, `netCardName()`, `link()`, `setLink()` |
| `SettingsPcmcia` | `netCardName()`, `link()`, `setLink()`, which ask the `NetLinkOptions` of the socket |
| `SettingsPorts` | `modemPorts()`, `configureModem()` |

`setLink()` does nothing for a mode the page does not offer. The core is only read: `network_devs`, `network_ndev` and the name of a card.

## Limits

- Cards cannot be added or removed here.
- The TFTP folder, boot file and subnet of a card are kept only while it is on SLiRP: `save_net_conf()` drops them after OK with another mode, whichever page set it.
- A PCap interface that is gone from the host is already "None" when the configuration is loaded, so its name cannot be shown.

## Test

`tests/qt/qt_network_routing_smoke.py` starts the real program with `--settings`, draws the cables with the mouse, and checks the pages, that Cancel changes nothing and that OK saves. The host interfaces come from a libpcap made for the test. It needs Linux, a compiler, `pkg-config`, Qt 6 as shared libraries and the ROMs, so it is run by hand.

```sh
python3 tests/qt/qt_network_routing_smoke.py --emulator build/src/86Box --roms ../roms --verbose
```

Not covered: Windows, macOS, VDE, TAP, the Remote Switch, and traffic in a running machine.
