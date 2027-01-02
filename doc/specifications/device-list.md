# Device list

`86Box --list-devices <file>` writes the machines, processors and cards that this
86Box has to a JSON file, and exits without starting a machine. It is meant for
programs that write configurations: the `id` of an entry is the internal name that
stands in `86box.cfg`.

The exit status is 0 if the file has been written. Unix hosts without a display can
use the `offscreen` platform of Qt: `QT_QPA_PLATFORM=offscreen`. A relative file name
is relative to the current directory.

On Unix hosts, the list can also go straight to another program. The log is sent
elsewhere, because it is otherwise written to the standard output, too:

```
86Box -L /dev/null --list-devices /dev/stdout | jq -r '.machines[] | select(.available) | .id'
```

| Key | Content |
|---|---|
| `format` | 1. Grows when a program made for the previous format could misread the file; new keys can come without that. |
| `version` | The version of 86Box. |
| `machines` | The machines, see below. |
| `cpus` | The processor families: `id` (`cpu_family`), `manufacturer` and `name`. |
| `video`, `sound`, `net`, `scsi`, `hdc`, `fdc`, `cdrom_interface`, `isamem`, `isartc`, `isarom`, `mouse` | The cards and mice, without "None" and those on the board. |
| `pcmcia_controller`, `pcmcia_card` | The PC Card controllers, and the cards for their sockets. |

Machines and cards have these keys:

| Key | Content |
|---|---|
| `id` | Internal name. |
| `name` | The name in the settings. |
| `available` | Whether the ROMs that it needs are there. |
| `bus` | For a machine, the buses and ports that it has for cards. For a card, those that it can use: one of them is enough, and none means that it fits everywhere. A PC Card has `pcmcia` or `cardbus`, which is the socket that it needs and not a bus of the machine. |

PC Card controllers also have `sockets`: the kinds of card that their sockets take, `pcmcia` and
`cardbus`.

Machines also have:

| Key | Content |
|---|---|
| `onboard` | What the board has itself: `video`, `sound`, `net`, `scsi`, `ide_pri`, `ide_sec`. A floppy controller on the board is not listed, because 86Box does not know it for every machine before it starts. |
| `video_fixed` | Whether the video on the board can't be replaced by a card. |
| `memory_kb` | The least (`min`) and the most memory (`max`), and the `step` between two sizes, in KB. |
| `cpus` | The processor families that fit, each with its speeds in Hz (`cpu_speed`). |
