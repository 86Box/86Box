#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the iolog automation command against a headless 86Box.

Launches the emulator with --automation on a UNIX socket, held (no guest OS
needed: the iow/ior commands call outb()/inb() on the CPU thread), and checks
the port filter, the record layout, read/clear/off, the reads keyword and,
with --wrap, the ring's wrap-around. Needs a build with AUTOMATION=ON and a
ROM set; run --help for the paths.
"""
import argparse
import json
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

RECORD = struct.Struct("<IQHBBIHH")  # seq, tsc, port, size, flags, val, cs, eip
assert RECORD.size == 24

F_READ = 0x01
RING = 65536

CFG = """[General]
vid_renderer = qt_software
[Machine]
machine = pb430
cpu_family = i486dx2
cpu_speed = 66666666
cpu_multi = 2
cpu_use_dynarec = 0
fpu_type = internal
mem_size = 8192
[Video]
gfxcard = internal
[Input devices]
mouse_type = none
"""


class Client:
    def __init__(self, sock):
        self.sock = sock
        self.buf = b""

    def cmd(self, line):
        self.sock.sendall(line.encode() + b"\n")
        while b"\n" not in self.buf:
            chunk = self.sock.recv(1 << 20)
            if not chunk:
                raise RuntimeError("connection closed")
            self.buf += chunk
        line, self.buf = self.buf.split(b"\n", 1)
        return json.loads(line)


def connect(path, timeout):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if os.path.exists(path):
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            try:
                s.connect(path)
                return s
            except OSError:
                s.close()
        time.sleep(0.2)
    raise RuntimeError("socket never appeared")


def records(reply):
    data = bytes.fromhex(reply["data"])
    assert len(data) == reply["count"] * RECORD.size, (len(data), reply["count"])
    return [RECORD.unpack(data[i * RECORD.size:(i + 1) * RECORD.size]) for i in range(reply["count"])]


def run(c, wrap, failures):
    def check(cond, msg):
        print(("PASS " if cond else "FAIL ") + msg)
        if not cond:
            failures.append(msg)

    r = c.cmd("iolog read")
    check(r.get("ok") is False, "iolog read before on fails")
    check(c.cmd("iolog on 3c4-zz").get("ok") is False, "bad range rejected")
    check(c.cmd("iolog on 10000").get("ok") is False, "port > ffff rejected")

    r = c.cmd("iolog on 3c4-3c5")
    check(r.get("ok") is True and r.get("recsize") == 24 and r.get("reads") is False, "iolog on 3c4-3c5")

    # iow/ior take C-syntax numbers, iolog ports are hex.
    c.cmd("iow 0x3c4 1 5")
    c.cmd("iow 0x3c5 1 7")
    c.cmd("iow 0x3d4 1 9")
    c.cmd("iow 0x3c4 2 0x1234")
    r = c.cmd("iolog read")
    check(r.get("count") == 3, "port filter: 3 of 4 writes logged, got %s" % r.get("count"))
    recs = records(r)
    check([x[0] for x in recs] == [0, 1, 2], "seq 0,1,2")
    check([x[2] for x in recs] == [0x3c4, 0x3c5, 0x3c4], "ports 3c4,3c5,3c4")
    check([x[3] for x in recs] == [1, 1, 2], "sizes 1,1,2 (word access is one record)")
    check([x[5] for x in recs] == [5, 7, 0x1234], "values 5,7,0x1234")
    check(all((x[4] & F_READ) == 0 for x in recs), "all writes")

    r = c.cmd("iolog read 1 1")
    check(r.get("count") == 1 and records(r)[0][2] == 0x3c5, "read <from> <max>")

    c.cmd("iolog clear")
    r = c.cmd("iolog read")
    check(r.get("count") == 0 and r.get("next") == 0, "clear empties the log")

    c.cmd("iow 0x3c4 1 1")
    c.cmd("iolog off")
    c.cmd("iow 0x3c4 1 2")
    r = c.cmd("iolog read")
    check(r.get("on") is False and r.get("count") == 1 and records(r)[0][5] == 1,
          "off stops logging, records stay readable")

    r = c.cmd("iolog on reads")
    check(r.get("ok") is True and r.get("reads") is True, "iolog on reads (no ports: all)")
    c.cmd("iow 0x3d4 1 9")
    c.cmd("ior 0x3d4 1")
    r = c.cmd("iolog read")
    recs = records(r)
    check(r.get("count") == 2 and (recs[0][4] & F_READ) == 0 and (recs[1][4] & F_READ) != 0,
          "reads keyword logs reads too")

    c.cmd("iolog on 3d4")
    c.cmd("ior 0x3d4 1")
    c.cmd("iow 0x3d4 1 3")
    r = c.cmd("iolog read")
    check(r.get("count") == 1 and r.get("reads") is False, "without reads, reads aren't logged")

    c.cmd("iolog clear")
    c.cmd("iolog on 3c4")
    c.cmd("iow 0x3c4 1 1")
    c.cmd("iow 0x3c5 1 2")
    check(c.cmd("iolog read").get("count") == 1, "single port filter")

    # A word access is logged when any byte port it covers is in the filter:
    # with only the data port 3c5 filtered, a word write at the index port
    # 3c4 (covering 3c4-3c5) is logged as one record, and a word write at
    # 3c6 (covering 3c6-3c7) is not.
    c.cmd("iolog clear")
    c.cmd("iolog on 3c5")
    c.cmd("iow 0x3c4 2 0x1234")
    c.cmd("iow 0x3c6 2 0x5678")
    r = c.cmd("iolog read")
    recs = records(r)
    check(r.get("count") == 1 and recs[0][2] == 0x3c4 and recs[0][3] == 2 and recs[0][5] == 0x1234,
          "word write logged when any covered port is in the filter, got count=%s" % r.get("count"))

    if wrap:
        c.cmd("iolog on")
        total = 0
        batch = " ".join(str(i & 0xff) for i in range(13))
        while total < RING + 100:
            c.cmd("iow 0x500 1 " + batch)
            total += 13
        r = c.cmd("iolog read 0 5")
        check(r["next"] == total and r["first"] == total - RING and r["lost"] == total - RING,
              "wrap: next=%s first=%s lost=%s" % (r["next"], r["first"], r["lost"]))
        check([x[0] for x in records(r)] == list(range(total - RING, total - RING + 5)),
              "wrap: oldest kept records")
        r = c.cmd("iolog read %d 5" % (total - 5))
        check([x[0] for x in records(r)] == list(range(total - 5, total)), "wrap: newest records")

    c.cmd("quit")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ["emulator", "roms"]:
        p.add_argument("--" + name, type=Path, required=True)
    p.add_argument("--timeout", type=float, default=60)
    p.add_argument("--wrap", action="store_true", help="also fill the 65536-record ring (slow)")
    a = p.parse_args()

    failures = []
    with tempfile.TemporaryDirectory() as dest:
        dest = Path(dest)
        sock_path = dest / "auto.sock"
        (dest / "86box.cfg").write_text(CFG)
        (dest / "global.cfg").write_text("[Emulator]\nvmm_path = " + str(dest) + "/\n")
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", ALSOFT_DRIVERS="null")
        with (dest / "console.log").open("wb") as log:
            proc = subprocess.Popen(
                [str(a.emulator), "-N", "-O", str(dest / "global.cfg"), "-P", str(dest),
                 "-R", str(a.roms), "-L", str(dest / "86box.log"),
                 "--automation", "unix:" + str(sock_path), "--automation-hold"],
                env=env, stdout=log, stderr=log)
            try:
                run(Client(connect(str(sock_path), a.timeout)), a.wrap, failures)
            except Exception as e:
                print("FAIL exception: %r" % e)
                failures.append(repr(e))
            finally:
                try:
                    proc.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    proc.kill()

    print("\n%d failures" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
