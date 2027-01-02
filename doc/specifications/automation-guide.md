# Automation guide

With the automation socket, another program can control 86Box. The program can
be a test, a script or an AI agent. It can:

- stop the emulated machine, and run it for an exact amount of emulated time
- press keys and move the mouse
- read the screen, the memory and the CPU registers
- log what the guest does

This guide explains how to start and use the socket.
[The protocol reference](automation.md) lists every command and reply in
detail.

In this guide, the **guest** is the software that runs in the emulated machine.
The **client** is your program, which connects to the socket. **Emulated time**
is the time inside the emulated machine.

## Getting started

### Building

You need a custom build of 86Box. The automation socket is off by default, so
the builds that you can download do not have it.

1. Follow the
   [build guide](https://86box.readthedocs.io/en/latest/dev/buildguide.html) to
   install the compiler and the libraries, and to get the source code. Install
   Ninja too.
2. Open a terminal in the source code directory and run:

   ```
   cmake -S . -B build --preset regular -D AUTOMATION=ON
   cmake --build build
   ```

The first command creates the directory `build` and prepares the build there.
`-D AUTOMATION=ON` turns on the automation socket. The second command compiles
86Box. If you change the source code later, run only the second command again.

On Linux, the new program is `build/src/86Box`. To check that it has the
automation socket, run `build/src/86Box --help` and look for `--automation`.

If you already have a build directory, run
`cmake -D AUTOMATION=ON <build directory>` and then build again. Your other
settings do not change.

### Starting

Start the 86Box that you built with this command:

```
86Box --automation unix:/tmp/auto.sock --automation-hold --assume_copied_vm
```

The command has three options:

- `--automation <endpoint>` turns on the automation socket. The **endpoint** is
  the address that the client connects to. Here it is the UNIX socket
  `/tmp/auto.sock`.
- `--automation-hold` starts the machine **held**, which means stopped. Emulated
  time does not pass until the client sends `step`, `wait` or `release`. The
  `key` command also runs the machine, for 2 ms per key.
- `--assume_copied_vm` tells 86Box that the VM directory is a copy. Use it when
  you work with a copy of a VM. Without it, 86Box shows the message "This
  machine might have been moved or copied." and waits for an answer. Until then,
  the client gets no replies. With this option, 86Box gives the copy a new UUID
  and new MAC addresses, so the copy and the original can be on the same
  network.

You can also use TCP. The command is the same, only the endpoint is different:

```
86Box --automation tcp:12345 --automation-hold --assume_copied_vm
```

Here the client connects to TCP port 12345. Choose one of the two endpoints:

- **UNIX socket** (`unix:/path`): only your own user can connect, and no
  password is needed. Use this if you can.
- **TCP** (`tcp:[host:]port`): only programs on the same computer can connect,
  unless you also use `--automation-allow-remote`. The client must send a token.
  86Box writes the token to the file `automation.token` in the VM directory. To
  use another file, add `--automation-token-file <path>`. The first line that
  the client sends must be `auth <token>`.

If you leave out `unix:` or `tcp:`, 86Box reads the endpoint as a UNIX socket
path on Linux and macOS, and as a TCP port on Windows.

Only one client can be connected at a time.

You can add these options to both commands:

- `--automation-seed <n>` makes the emulator's random numbers the same in every
  run. `<n>` is a number that you choose, for example 109. 86Box uses random
  numbers for new MAC addresses and for weak bits on floppies.
- `--assume_moved_vm` is for a VM directory that you moved. Use it instead of
  `--assume_copied_vm`. It changes only the UUID.

`--assume_copied_vm` and `--assume_moved_vm` are written with underscores (`_`),
not hyphens (`-`). They work only in the Qt version of 86Box.

### Commands and replies

The client sends one command per line. 86Box answers each command with one line
of JSON.

- Every reply has `"ok": true` or `"ok": false`. If it is `false`, `"error"`
  tells you what went wrong.
- Replies to commands that control the machine (`step`, `key`, `iow`, `hold` and
  others) also have `"ms"` (emulated time in milliseconds), `"frames"` and
  `"held"`. The reply to `info` has them too.
- Replies to commands that only read (`memr`, `text`, `regs`, `ior`, `pcir`,
  `iolog read`) have only the data.

## What you can do

The protocol reference has the exact syntax of each command.

| Task | Commands | What they do |
|---|---|---|
| Control the machine | `hold`, `release`, `step <ms>`, `wait text\|mem\|sound\|silence\|serial ...`, `wake`, `status`, `ff`, `reset hard\|cad`, `quit [soft]` | `step` runs the machine for an exact time. `wait` runs it until something happens on the screen, in memory, in the sound or on a serial port, or until a time limit. `status` gives the screen size, the BIOS video mode and more. |
| Send input | `key down\|up <scancode>...`, `mouse <dx> <dy> <buttons>`, `tablet <x> <y> <buttons>`, `joystick <x> <y> <buttons>`, `paddle <n> <axis> <button>` | Send keys, mouse movement and game port input to the guest. A tablet, joystick or paddle must first be set up in the VM. A joystick or paddle stays in its position until you change or release it, or until the client disconnects. |
| Read the state | `info`, `regs`, `fpu`, `text`, `screenshot <file>`, `timing`, `svgaregs`, `log [<from> [<max>]]` | Read the machine configuration, the CPU and FPU registers, the text on the screen (CP437, as hex), the timing of the video card and the 86Box log. `screenshot` saves a PNG file. `svgaregs` reads the SVGA registers without using the ports, so reading does not change anything in the card. |
| Use memory and I/O | `memr`, `memw`, `ior`, `iow`, `pcir`, `pciw` | Read and write guest memory, I/O ports and PCI configuration. Port commands work like the `IN` and `OUT` instructions. |
| Log what the guest does | `inttrace ...`, `iolog ...` | `inttrace` logs `INT n` calls, with the registers before and after. `iolog` logs writes to I/O ports, and also reads if you ask for them. |
| Change media | `fdd`, `cd`, `rdisk`, `mo`, `usb`, `pccard`, `media put\|remove` | Insert and eject floppies, CDs, disks and flash drives. Copy files into the VM directory. |
| Use serial ports | `serial read\|write\|lines ...` | Send and receive data on a COM port, and use its modem lines. First set `serialN_device = automation` under `[Ports (COM & LPT)]` in `86box.cfg`. If you do not, the commands fail with "COMN has no automation backend". |
| Record | `record start\|stop\|pull`, `audio` | Record the picture and the sound. |

## How a session works

Most sessions have these steps:

1. Connect. With TCP, send `auth <token>` first.
2. Send `info`. Check that the machine, the CPU and the video card are the ones
   you expect.
3. Send `step <ms>` to let the machine start. Repeat it, and use `status` or
   `text` each time to see if the guest is ready.
4. Do something, for example with `key`, `memw` or `iow`, or change a disk.
5. Send `step` again. Then read the result with `text`, `memr`, `regs`,
   `screenshot` or a log.

Emulated time passes only when you ask for it. This means that a slow client
does not change the result: the same commands in the same order should give the
same result. A few things can still be different from run to run, such as
devices that use their own threads, and random numbers if you do not use
`--automation-seed`. See "Determinism notes" in the protocol reference.

## Example: start DOS and type a command

Start 86Box with
`--automation unix:/tmp/auto.sock --automation-hold --automation-seed 109`. Then
run this Python script:

```python
import json
import socket

connection = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
connection.connect("/tmp/auto.sock")    # the path given to --automation
stream = connection.makefile("rwb")

def run(command):
    stream.write((command + "\n").encode())
    stream.flush()
    reply = json.loads(stream.readline())
    if not reply["ok"]:
        raise RuntimeError(f"{command.split()[0]} failed: {reply['error']}")
    return reply

info = run("info")                       # check machine, cpu_hz and video

# Run the machine until the video card shows a picture. Then read the text
# screen. Each row is CP437 text, written as hex.
while not run("status")["w"]:
    run("step 500")
run("step 200")
screen = "\n".join(bytes.fromhex(line).decode("cp437")
                   for line in run("text")["chars"])

# Type "dir" and press Enter (0x1C). The numbers are set 1 scan codes.
# For capital letters, also hold down Left Shift (0x2A).
KEYS = {"d": 0x20, "i": 0x17, "r": 0x13}
for char in "dir":
    code = KEYS[char]
    run(f"key down {code}"); run(f"key up {code}")
run("key down 0x1C"); run("key up 0x1C")
run("step 1000")
run("screenshot /tmp/screen.png")        # use an absolute path
```

If the machine does not start, `regs` and `status` can help you to find out why.

To find the I/O address of a PCI video card, use `pcir 0 <dev> 0 <reg> 4`.

## Example: read the screen

`text` reads the screen when it is in a text mode. The reply has the characters
and their attributes (colors), the number of columns and rows, and the position
of the cursor. Each row is one string of hex numbers, in the CP437 character
set.

`wait text <timeout_ms> <text>` runs the machine until the text is on the
screen. The text must be in one row. With these two commands, a script can wait
for a prompt, a message or a menu, and then read it. It does not need
screenshots.

What `text` can read depends on the video card:

- **VGA and SVGA:** all text modes with up to 132 columns and 60 rows. This
  includes 80x25, 80x43 and 80x50, the text modes that are special to one card,
  and these VESA modes: 108h (80x60), 109h (132x25), 10Ah (132x43), 10Bh
  (132x50) and 10Ch (132x60). Versions of 86Box without 86Box/86Box#9512 can
  read only BIOS modes 0-3 and 7.
- **CGA, MDA, Hercules and EGA:** BIOS modes 0-3 and 7.
- **PC-98:** the text plane. See the protocol reference.

In a graphics mode, `text` fails with "not a text mode", and `wait text` does
not find anything. Use `screenshot` instead.

On VGA and SVGA cards, 86Box uses the registers of the card to see if the screen
is in a text mode. The number of columns and rows, the cursor position and
`mode` come from the BIOS data area in guest memory. `mode` is the value at
0040:0049. In a VESA mode, the video BIOS chooses this value, and it is not the
VESA mode number.

## Example: log port writes with `iolog`

`iolog` records each time the guest writes to the ports that you choose, and
when it happened. You can use it to see how the BIOS or a driver programs a
video card, for example. See [I/O log](automation.md#io-log) in the protocol
reference for all the details.

This example does not need an operating system in the guest, because the `iow`
commands write to the ports:

```python
import struct

# run() is the function from the DOS example above.
run("iolog on 3c4-3c5")        # ports are in hex; without ports, all 65536 are logged
run("iow 0x3c4 1 5")           # port 3C4h, 1 byte, value 5
run("iow 0x3c5 1 7")
run("iow 0x3d4 1 9")           # not one of the chosen ports: not recorded
reply = run("iolog read")      # {"ok":true,"on":true,"reads":false,"next":2,"first":0,"start":0,"count":2,"lost":0,"recsize":24,"data":"<hex>"}

RECORD = struct.Struct("<IQHBBIHH")   # 24 bytes, little-endian
for i in range(reply["count"]):
    seq, cycles, port, size, flags, val, cs, eip = \
        RECORD.unpack(bytes.fromhex(reply["data"])[i * 24:(i + 1) * 24])
    # seq: record number; starts at 0 after `iolog on` or `iolog clear`
    # cycles: CPU cycles since then (from the CPU's timestamp counter)
    # port: the port number
    # size: 1, 2 or 4 bytes
    # val: the value written or read
    # flags: bit 0 = read, bit 1 = no device uses this port, bit 2 = in SMM
    # cs, eip: the instruction that used the port (low 16 bits of EIP). For
    # the iow and ior commands, it is the place where the CPU is stopped.
```

Other `iolog` commands:

- `iolog on ... reads` also records reads.
- `iolog off` stops recording. You can still read the records.
- `iolog clear` deletes the records.
- `iolog read <from> <max>` reads a part of the log.

The log holds 65536 records. When it is full, new records replace the oldest
ones. `lost` in the reply is the number of records that you asked for but that
are no longer in the log.

`inttrace` also uses record numbers, `next`, `first`, `lost` and hex `data`, so
your code can read both logs in almost the same way.

`iolog` does not record registers that the guest uses through memory (MMIO).

## Tips

- **Write the length for `memr` as a decimal number.** The address can be hex,
  but the length cannot. `memr 0xC0000 32768` works. `memr 0xC0000 0x8000`
  fails.
- **Type slowly.** The BIOS keyboard buffer holds only about 15 keys. If the
  guest is busy, for example when it copies a file, the buffer gets full and
  keys are lost. Send `step 33` after each `key down` and each `key up`. Wait
  until one command is finished before you type the next one. Read the screen to
  check that the command was typed correctly.
- **Check the reply to `wait text`.** If the time limit is reached, the reply
  has `"matched": false`. Take a `screenshot` to see what is on the screen. The
  guest may still be working.
- **Use one backslash in DOS paths**, for example `c:\tests`. In Python, use a
  raw string, such as `r"c:\tests"`.

## More information

- [automation.md](automation.md): the protocol reference.
- `tests/automation/iolog_smoke.py`: a complete client that uses a UNIX socket
  and tests `iolog`.
- `tests/README.md`: the other tests.
