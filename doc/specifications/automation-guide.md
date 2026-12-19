# Automation guide

What the automation socket can do, and how to drive it. This is the
task-oriented companion to [the protocol reference](automation.md), which has
the exact commands, reply fields and record layouts; read that for the wire
format, this for the shape of a session.

The socket lets an external program — a test harness, a script, an AI agent —
hold the emulated machine, advance it by an exact amount of emulated time,
inject input, and read back the screen, memory, registers and traces. The
examples below show the patterns end to end; `tests/automation/iolog_smoke.py`
is a working client in this repository.

## Getting started

Build with `-D AUTOMATION=ON`, then start 86Box with an endpoint:

```
86Box --automation unix:/tmp/auto.sock --automation-hold --assume_copied_vm
86Box --automation tcp:12345 --automation-hold --automation-seed 109 --assume_copied_vm
```

- A **UNIX socket** (`unix:/path`) is created owner-only and needs no
  authentication. Prefer it where you can. A bare value is a UNIX socket path
  on Linux/macOS and a TCP port on Windows.
- **TCP** (`tcp:[host:]port`, loopback only unless you also pass
  `--automation-allow-remote`) requires a token: 86Box writes 32 random bytes,
  hex-encoded, to `automation.token` in the VM directory (or
  `--automation-token-file <path>`), and the client's first line must be
  `auth <token>`.
- `--automation-hold` starts the machine **held**: no emulated time passes
  until the client asks for it with `step`, `wait` or `release` — or injects
  input: `key` also advances emulated time, 2 ms per key (`KEY_GAP_MS`). One
  client is accepted at a time.
- `--automation-seed <n>` draws the emulator's random numbers (generated MACs,
  floppy weak bits) from a fixed seed, so runs repeat.
- `--assume_copied_vm` (underscores, not hyphens) says the VM folder is a
  **copy**: 86Box regenerates the VM's UUID and network MAC addresses instead
  of stopping at the modal "This machine might have been moved or copied."
  dialog. Without it, a copied VM waits on that dialog before it runs and
  automation requests get no answer — so pass it whenever you drive a scratch
  copy of a VM; the fresh UUID and MACs also keep the copy from clashing with
  the original on the network. `--assume_moved_vm` is the sibling for a moved
  folder: it regenerates only the UUID. Both are Qt-UI flags, handled before
  the machine starts.

The protocol is one command per line, one JSON reply per line. Every reply has
`"ok": true` or `"ok": false` with an `"error"` string. Replies to control
commands (`step`, `key`, `iow`, `hold`, ...) also carry `"ms"` (emulated
milliseconds so far), `"frames"` and `"held"`; read commands (`memr`, `text`,
`regs`, `ior`, `pcir`, `iolog read`) answer with just their data — except
`info`, which reports `"ms"`, `"frames"` and `"held"` along with the machine
state.

## What you can do

Grouped by task; the protocol reference has each command's exact syntax and
reply fields.

| Task | Commands | What they give you |
|---|---|---|
| Drive the machine | `hold`, `release`, `step <ms>`, `wait text\|mem\|sound\|silence\|serial ...`, `wake`, `status`, `ff`, `reset hard\|cad`, `quit [soft]` | Exact control of emulated time: `step` runs a fixed amount, `wait` runs until a screen, memory, sound or serial condition (or a timeout); `status` reports screen size, BIOS mode and more |
| Inject input | `key down\|up <scancode>...`, `mouse <dx> <dy> <buttons>`, `tablet <x> <y> <buttons>` | Scan codes and pointer input, as the guest would see them |
| Read state | `info`, `regs`, `fpu`, `text`, `screenshot <file>`, `timing`, `svgaregs`, `log [<from> [<max>]]` | Machine/CPU/video configuration; CPU and FPU registers; the text screen as CP437 hex; PNG screenshots; the video card's timing; the SVGA registers read straight from the model's state, with no port handler run (no side effects); the emulator's own log |
| Memory and I/O | `memr`, `memw`, `ior`, `iow`, `pcir`, `pciw` | Read/write guest memory in any view; port and PCI configuration reads and writes, as `IN`/`OUT` would do them |
| Trace the guest | `inttrace ...`, `iolog ...` | Every `INT n` call for chosen vectors, with registers in and out; every port write (and, optionally, read) to chosen ports, with its emulated time — see below |
| Media | `fdd`, `cd`, `rdisk`, `mo`, `usb`, `pccard`, `media put\|remove` | Load and eject floppies, CDs, disks and flash drives; push files into the VM |
| Serial ports | `serial read\|write\|lines ...` | Exchange bytes and modem lines with the guest over a COM port; the port must be configured with `serialN_device = automation` in `86box.cfg` (under `[Ports (COM & LPT)]`), otherwise the `serial` commands fail with "COMN has no automation backend" |
| Capture | `record start\|stop\|pull`, `audio` | Frame and audio capture |

## The hold/step model

A session usually looks like this:

1. Connect (and `auth` on TCP).
2. `info` — check the machine, CPU and video card are the ones you configured
   before driving anything.
3. `step <ms>` to let POST run, polling `status` or `text` until the guest
   reaches the state you want.
4. Act — `key`, `memw`, `iow`, media commands — then `step` again and read the
   result back with `text`, `memr`, `regs`, `screenshot` or a trace.

Because emulated time only moves when you say so, a slow client cannot change
the outcome: the same commands in the same order give the same run. See
"Determinism notes" in the protocol reference for what can still vary (host
threads in some devices, the host timestamp counter in random numbers — fixed
with `--automation-seed`).

## Example: booting DOS and typing commands

A condensed pattern for driving a DOS guest. Launch 86Box with
`--automation unix:/tmp/auto.sock --automation-hold --automation-seed 109`, then:

```python
import json
import socket

connection = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
connection.connect("/tmp/auto.sock")    # the --automation unix: endpoint; no auth line needed
stream = connection.makefile("rwb")

def run(command):
    stream.write((command + "\n").encode())
    stream.flush()
    reply = json.loads(stream.readline())
    if not reply["ok"]:
        raise RuntimeError(f"{command.split()[0]} failed: {reply['error']}")
    return reply

info = run("info")                       # verify machine, cpu_hz, video

# Boot: step until VGA output appears, then read the text screen (CP437 hex)
# and press keys until a DOS prompt shows up.
while not run("status")["w"]:
    run("step 500")
run("step 200")
screen = "\n".join(bytes.fromhex(line).decode("cp437")
                   for line in run("text")["chars"])

# Type a command: key down/up per character; Enter is 0x1C. Set-1 scan codes
# for the letters of "dir" here; a full script also holds 0x2A, Left Shift,
# down for shifted characters.
KEYS = {"d": 0x20, "i": 0x17, "r": 0x13}
for char in "dir":
    code = KEYS[char]
    run(f"key down {code}"); run(f"key up {code}")
run("key down 0x1C"); run("key up 0x1C")
run("step 1000")
run("screenshot /tmp/screen.png")        # use an absolute path, then read the PNG
```

The same session can read PCI configuration with `pcir 0 <dev> 0 <reg> 4` to find
the video card's I/O base, and dumps `regs` alongside `status` when a boot
fails — both handy diagnostics in their own right.

## Example: reading the screen

The `text` request returns what is on the guest's screen in a text mode: the
characters and their attributes, one hex string per row (CP437), with the
number of columns and rows and the cursor position. `wait text <timeout_ms>
<text>` runs the machine until the given text appears in one row of that
screen. Together they let a script wait for a prompt, a message or a menu and
read the result, without looking at screenshots — the DOS example above reads
the prompt this way.

On a machine with a VGA or SVGA card, the card's own registers decide whether
the screen is in text mode, as they decide what 86Box draws. So the extended
text modes of SVGA cards work as well as the standard 80x25 one: the VESA modes
108h (80x60), 109h (132x25), 10Ah (132x43), 10Bh (132x50) and 10Ch (132x60),
the vendor-specific text modes, and 80x43 or 80x50 screens with smaller fonts.
The number of columns and rows and the cursor come from the BIOS data area,
where the video BIOS keeps them, and `mode` in the reply is the BIOS's mode
number (0040:0049) — for a VESA mode, whatever the video BIOS chose to store,
not the VESA mode number. Text screens of up to 132 columns and 60 rows can be
read. This was added in 86Box/86Box#9512; before it, only BIOS modes 0-3 and 7
could be read.

With CGA, MDA, Hercules and EGA cards, the screen is text in BIOS modes 0-3 and
7. In graphics modes, `text` fails with "not a text mode" and `wait text`
doesn't match; take a `screenshot` instead. On PC-98 machines, `text` reads the
text plane instead (see the protocol reference for the full detail).

## Example: logging port writes with `iolog`

`iolog` records every port write the guest makes to the ports you name, with
its emulated time — the order POST and a mode set program the chip in. The
protocol reference has the exact syntax, reply fields and record layout in
[I/O log](automation.md#io-log). `tests/automation/iolog_smoke.py` exercises
it over a UNIX socket with the machine held — no guest OS needed, because the
`iow`/`ior` commands make the port accesses themselves on the CPU thread:

```python
# UNIX socket: no auth line needed.
run("iolog on 3c4-3c5")        # ports in hex; no ports would mean all 65536
run("iow 0x3c4 1 5")           # iow/ior take C-syntax numbers: one byte to 3C4h
run("iow 0x3c5 1 7")
run("iow 0x3d4 1 9")           # outside the filter: not recorded
reply = run("iolog read")      # {"ok":true,"on":true,"reads":false,"next":2,"first":0,"start":0,"count":2,"lost":0,"recsize":24,"data":"<hex>"}

RECORD = struct.Struct("<IQHBBIHH")   # 24 bytes, little-endian
for i in range(reply["count"]):
    seq, cycles, port, size, flags, val, cs, eip = \
        RECORD.unpack(bytes.fromhex(reply["data"])[i * 24:(i + 1) * 24])
    # seq: record number from 0 at `iolog on`/`clear`
    # cycles: CPU cycles since then (from the CPU's timestamp counter)
    # port, size (1/2/4), val: the access
    # flags: bit 0 read, bit 1 unclaimed (no handler took it), bit 2 in SMM
    # cs:eip: the instruction that made the access (EIP low 16 bits); for
    # iow/ior accesses, wherever the held CPU is stopped, since no guest
    # instruction made them
```

`iolog on ... reads` records reads too (logged after dispatch, where the value
is known); `iolog off` stops logging but keeps the records readable;
`iolog clear` empties the log; `iolog read <from> <max>` pages through it, and
the reply's `lost` counts records that aged out of the 65536-record ring.
`iolog` and `inttrace` share their reader shape — sequence numbers, `next` /
`first` / `lost`, hex `data` of fixed-size records — so one reader can serve
both. Memory-mapped registers (MMIO windows, PCI BARs) do not go through the
port handlers and are not recorded.

## Practical notes

From driving scratch copies of a real VM over the socket:

- **`memr`'s length is decimal.** The address takes C syntax
  (`memr 0xC0000 32768`), but the length is read with `atoi`: `memr 0xC0000
  0x8000` reads zero bytes and fails, although the reference says numbers
  accept C syntax.
- **Type slowly.** Key events are delivered 2 ms of emulated time apart, and
  the BIOS keyboard buffer holds about 15 keys: a burst typed while the guest
  is busy (a COPY, a program loading) overflows it and loses keys. Step about
  33 ms of emulated time after each `key down` and each `key up`, type one
  command and let it finish (`step` or `wait text`) before typing the next,
  and check the echoed command line on the screen before trusting the result.
- **`wait text` answers `"matched": false` on a timeout** — take a
  `screenshot` (absolute path) and look at what the screen actually shows
  before concluding the guest is stuck.
- **DOS paths take one backslash** between parts (`c:\tests`); in Python
  use a raw string so no layer of escaping doubles or drops it, and check the
  echoed command line on the guest's screen.

## Where to look next

- [doc/specifications/automation.md](automation.md) — the protocol reference:
  transports and security, every command with its reply fields, the
  `inttrace` record layout, determinism notes.
- `tests/automation/iolog_smoke.py` — a full UNIX-socket client for `iolog`,
  including the ring's wrap-around (`--wrap`).
- `tests/README.md` — the rest of the test suites.
