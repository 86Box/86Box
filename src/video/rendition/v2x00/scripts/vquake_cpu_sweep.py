#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Sweep VQuake demo1 by CPU, resolution and lookup mode in a DOS-ready 86Box guest."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import configparser
import csv
from dataclasses import dataclass
import json
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import time


@dataclass(frozen=True)
class CPU:
    name: str
    machine: str
    family: str
    hz: int
    multiplier: str


CPUS = {
    "mmx133": CPU("Mobile Pentium MMX 133", "m5ata", "pentium_tillamook", 133333333, "2"),
    "mmx166": CPU("Pentium MMX 166", "m5ata", "pentium_p55c", 166666666, "2.5"),
    "mmx200": CPU("Pentium MMX 200", "m5ata", "pentium_p55c", 200000000, "3"),
    "mmx233": CPU("Pentium MMX 233", "m5ata", "pentium_p55c", 233333333, "3.5"),
    "p2-300": CPU("Pentium II 300", "p3bf", "pentium2_deschutes", 300000000, "4.5"),
    "p2-450": CPU("Pentium II 450", "p3bf", "pentium2_deschutes", 450000000, "4.5"),
    "p3-866": None,  # The branch has no Pentium III CPU model.
}
FAMILY_NAMES = {"pentium_p55c": "Pentium MMX", "pentium_tillamook": "Mobile Pentium MMX",
                "pentium2_deschutes": "Pentium II (Deschutes)"}
# VQuake 1.08 beta 1 vid_describemodes order.
RESOLUTIONS = ("320x200", "320x240", "384x288", "400x300", "512x384", "640x400",
               "640x480", "720x400", "720x480", "768x576", "856x480")
DIMENSIONS = {resolution: tuple(map(int, resolution.split("x"))) for resolution in RESOLUTIONS}
VERITE_CARDS = {
    "rdv2x_v2200_experimental",  # Saved ID of the original generic V2200.
    "rdv2x_stealth_ii_s220",
    "rdv2x_thriller3d",
}
KEYS = {
    **dict(zip("1234567890", range(2, 12))),
    **dict(zip("qwertyuiop", range(0x10, 0x1A))),
    **dict(zip("asdfghjkl", range(0x1E, 0x27))),
    **dict(zip("zxcvbnm", range(0x2C, 0x33))),
    " ": 0x39, ".": 0x34, "\\": 0x2B, ":": 0x27, ";": 0x27,
    "-": 0x0C, "_": 0x0C, "+": 0x0D,
}
DEMO_COMMAND = "timedemo demo1;toggleconsole"
SCORE = re.compile(r"(?m)^[ \t]*(\d+) frames\s+([\d.]+) seconds\s+([\d.]+) fps")
MODE = re.compile(r"(?m)^\]vid_describecurrentmode\n(\d+x\d+)[ \t]*$")


def verify_setup(log, lookup, resolution):
    if MODE.findall(log) != [resolution] or f'"r_surfacelookup" is "{lookup}"' not in log:
        raise ValueError(f"the console log did not confirm {resolution} with lookup {lookup}")
    if "]disconnect\n" not in log or "]startdemos\n0 demo(s) in loop" not in log:
        raise ValueError("the console log did not confirm that the attract demo stopped")


def parse_score(log, lookup, resolution):
    setup, separator, demo = log.partition("]" + DEMO_COMMAND)
    verify_setup(setup, lookup, resolution)
    if not separator:
        raise ValueError("the console log did not confirm the timedemo command")
    scores = SCORE.findall(demo)
    if len(scores) != 1 or int(scores[0][0]) != 969:
        raise ValueError("expected one complete, 969-frame demo1 timedemo")
    frames, seconds, fps = scores[0]
    return {"frames": int(frames), "guest_seconds": float(seconds), "guest_fps": float(fps)}


def prepare_config(template, case, cpu):
    config = configparser.ConfigParser(interpolation=None, delimiters=("=",))
    config.read(template / "86box.cfg", encoding="utf-8-sig")
    card = config.get("Video", "gfxcard", fallback="")
    if card not in VERITE_CARDS:
        raise ValueError("the VM template must use a Rendition Vérité V2x00 card")
    if not config.has_section("Hard disks") or not config.has_section("Machine"):
        raise ValueError("the VM template needs Hard disks and Machine sections")
    disks = config["Hard disks"]
    if any(value and re.fullmatch(r"hdd_(?!01_)\d+_fn", key) for key, value in disks.items()):
        raise ValueError("the VM template must have a single hard disk")
    disk = template / disks.get("hdd_01_fn", "")
    if disk.suffix.lower() != ".vhd" or not disk.is_file():
        raise ValueError("the VM template needs an accessible DOS VHD")
    disks["hdd_01_fn"] = "sweep.vhd"
    shutil.copyfile(disk, case / "sweep.vhd")
    if (template / "nvr").is_dir():
        shutil.copytree(template / "nvr", case / "nvr")
    config["Machine"].update({"machine": cpu.machine, "cpu_family": cpu.family,
                              "cpu_speed": str(cpu.hz), "cpu_multi": cpu.multiplier})
    for section in ("Floppy and CD-ROM drives", "Other removable devices"):
        if config.has_section(section):
            for key in list(config[section]):
                if "_image_path" in key:
                    del config[section][key]
    with (case / "86box.cfg").open("w", encoding="utf-8") as file:
        config.write(file)
    (case / "global.cfg").write_text("[General]\n", encoding="utf-8")
    return card


class Guest:
    def __init__(self, directory):
        self.directory = directory
        self.io_base = None
        self.connection = None
        self.stream = None

    def connect(self, port, process):
        deadline = time.monotonic() + 30
        while self.connection is None:
            if process.poll() is not None or time.monotonic() >= deadline:
                raise RuntimeError("86Box did not start automation; see 86box.log")
            try:
                self.connection = socket.create_connection(("127.0.0.1", port), 1)
            except (ConnectionRefusedError, TimeoutError):
                time.sleep(0.1)
        self.connection.settimeout(180)
        self.stream = self.connection.makefile("rwb")
        self.run("auth " + (self.directory / "automation.token").read_text().strip())

    def close(self):
        if self.stream:
            self.stream.close()
        if self.connection:
            self.connection.close()

    def run(self, command, check=True):
        self.stream.write((command + "\n").encode())
        self.stream.flush()
        reply = self.stream.readline()
        if not reply:
            raise RuntimeError("86Box closed the automation connection")
        response = json.loads(reply)
        if check and not response["ok"]:
            # The command might contain the automation token.
            raise RuntimeError(f"automation {command.split()[0]} failed: {response['error']}")
        return response

    def step(self, ms):
        self.run(f"step {ms}")

    def press(self, *keys):
        self.run("key down " + " ".join(map(str, keys)))
        self.run("key up " + " ".join(map(str, reversed(keys))))

    def command(self, message, ms=200):
        for char in message:
            key = KEYS[char.lower()]
            self.press(*((0x2A, key) if char.isupper() or char in ":_+" else (key,)))
        self.press(0x1C)
        if ms:
            self.step(ms)

    def screenshot(self, name):
        self.run(f"screenshot {name}.png")
        return self.directory / f"{name}.png"

    def boot_dos(self):
        for _ in range(100):
            if self.run("status")["w"]:
                break
            self.step(500)
        menu_selected = False
        for _ in range(260):
            if not self.run("status")["w"]:
                screen = "No VGA output during POST"
                break
            if not menu_selected:
                self.press(0x42)  # F8, Windows 95 startup menu.
            self.step(200)
            reply = self.run("text", check=False)
            screen = "\n".join(bytes.fromhex(line).decode("cp437").rstrip("\0 ")
                               for line in reply.get("chars", []))
            if re.search(r"(?im)^C:\\(?:WINDOWS)?>", screen):
                return
            choice = re.search(r"([1-9])\.\s+Command prompt only", screen, re.I)
            if not menu_selected and choice:
                self.press(int(choice[1]) + 1)
                self.step(150)
                self.press(0x1C)
                menu_selected = True
            elif "press f1 to continue" in screen.lower():
                self.press(0x3B)
        (self.directory / "boot-screen.txt").write_text(
            screen + "\n" + json.dumps(self.run("status")) + "\n" + json.dumps(self.run("regs")),
            encoding="utf-8",
        )
        raise RuntimeError("could not boot into native DOS")

    def native_mode(self):
        state = self.run("status")
        control, horizontal, vertical = (self.video_reg(offset) for offset in (0x84, 0x88, 0x8C))
        width = ((horizontal & 0xFF) + 1) * 8
        height = (vertical & 0x7FF) + 1
        interlaced = bool(control & (1 << 19))
        doubled = bool(control & (1 << 17)) and not interlaced
        # LineDouble repeats VRAM rows inside the programmed vertical active area.
        scanout = (width * 2 if doubled else width, height * 2 if interlaced else height)
        if (not control & (1 << 12) or state["bios_mode"] != 127
                or scanout != (state["w"], state["h"])):
            return None
        return (width, height // 2 if doubled else scanout[1]), scanout

    def wait_mode(self, resolution):
        dimensions = DIMENSIONS[resolution]
        for _ in range(30):
            mode = self.native_mode()
            if mode is not None and mode[0] == dimensions:
                return mode
            self.step(400)
        raise RuntimeError(f"VQuake did not enter {resolution}; last native mode {mode}")

    def start_quake(self, lookup, resolution):
        self.command(r"del c:\vquake\id1\qconsole.log")
        self.command(r"del c:\vquake\id1\config.cfg")
        self.command(r"del c:\vquake\id1\autoexec.cfg")
        self.command(r"cd \vquake")
        self.command("vquake.exe -nosound -nocdaudio -nolan -condebug +stopdemo", 1000)
        self.wait_mode("320x200")
        self.step(750)
        self.press(0x29)
        self.step(600)
        self.step(500)
        self.command(f"vid_mode {RESOLUTIONS.index(resolution)}", 600)
        mode = self.wait_mode(resolution)
        self.command(f"r_surfacelookup {lookup}")
        self.command("r_surfacelookup")
        self.command("vid_describecurrentmode")
        # Clear the attract loop while its demo is still playing, then disconnect.
        self.command("startdemos")
        self.command("disconnect", 600)
        return mode

    def video_reg(self, offset):
        if self.io_base is None:
            for dev in range(32):
                pci = self.run(f"pcir 0 {dev} 0 0 4")
                if bytes.fromhex(pci["data"]) == b"\x63\x11\x00\x20":
                    bar = self.run(f"pcir 0 {dev} 0 0x14 4")
                    self.io_base = int.from_bytes(bytes.fromhex(bar["data"]), "little") & 0xFF00
                    break
            if not self.io_base:
                raise RuntimeError("no I/O BAR on the Vérité V2200")
        return self.run(f"ior {self.io_base + offset} 4")["values"][0]

    def video_registers(self):
        engine, pixel, memctl = (self.video_reg(offset) for offset in (0x68, 0xC0, 0xA0))
        return (engine & ~(1 << 25), pixel, memctl)  # SClkStart is a programming strobe.

    def timedemo(self, image_module, configuration, mode, clocks, timeout):
        # A disconnected client has a full-height console. Only its right edge is sampled.
        with image_module.open(configuration) as image:
            width, height = image.size
            points = [(x, y) for x in range(width - 30, width - 2, 4)
                      for y in range(height * 54 // 100, height * 95 // 100, max(1, height // 68))]
            background = [image.getpixel(point) for point in points]
        self.command(DEMO_COMMAND, 0)
        played = False
        for elapsed in range(1, timeout + 1):
            self.step(1000)
            if self.native_mode() != mode or self.video_registers() != clocks:
                raise RuntimeError("the V2200 changed mode or timing during demo1")
            with image_module.open(self.screenshot("probe")) as image:
                match = sum(image.getpixel(point) == value
                            for point, value in zip(points, background)) / len(points)
            if elapsed >= 3 and match < 0.15 and not played:
                played = True
                shutil.copyfile(self.directory / "probe.png", self.directory / "game.png")
            if played and match > 0.90:
                return "console"
        # A complete, fresh console log remains authoritative if the image probe times out.
        return "timeout"


def run_case(args, cpu_id, resolution, lookup, image_module):
    cpu = CPUS[cpu_id]
    row = {"cpu": cpu_id, "guest_cpu": cpu.name if cpu else "Pentium III 866",
           "machine": cpu.machine if cpu else "", "cpu_hz": cpu.hz if cpu else "",
           "resolution": resolution, "r_surfacelookup": lookup}
    if cpu is None:
        return dict(row, status="unsupported", detail="Pentium III is not modeled in this branch")

    label = f"{cpu_id} {resolution} lookup {lookup}"
    case = args.output / f"{cpu_id}-{resolution}-lookup{lookup}"
    case.mkdir()
    guest = Guest(case)
    process = None
    try:
        card = prepare_config(args.template, case, cpu)
        with socket.socket() as reserve:
            reserve.bind(("127.0.0.1", 0))
            port = reserve.getsockname()[1]
        with (case / "86box.log").open("wb") as log:
            process = subprocess.Popen(
                [str(args.emulator), "-R", str(args.roms), "-C", "86box.cfg", "-G", "global.cfg",
                 "--automation", f"tcp:{port}", "--automation-hold", "--automation-seed", "109"],
                cwd=case, stdout=log, stderr=subprocess.STDOUT,
                env=dict(os.environ, QT_QPA_PLATFORM="offscreen"),
            )
        guest.connect(port, process)
        info = guest.run("info")
        if info["video"] != card:
            raise RuntimeError(f"86Box selected {info['video']} instead of {card}")
        if info["cpu_hz"] != cpu.hz or info["machine"] != cpu.machine:
            raise RuntimeError(f"86Box selected {info['machine']} / {info['cpu_hz']} Hz")
        if info["cpu_family"] != FAMILY_NAMES[cpu.family]:
            raise RuntimeError(f"86Box selected CPU family {info['cpu_family']}")
        guest.boot_dos()
        mode = guest.start_quake(lookup, resolution)
        row["scanout"] = "x".join(map(str, mode[1]))
        configuration = guest.screenshot("configuration")
        clocks = guest.video_registers()
        row.update(zip(("sclk_pll", "pclk_pll", "memctl"), (f"{reg:08x}" for reg in clocks)))
        print(f"{label}: ready, {row['sclk_pll']}/{row['pclk_pll']}", flush=True)
        if not args.prepare_only:
            row["completion"] = guest.timedemo(image_module, configuration, mode, clocks, args.timeout)
            if row["completion"] == "timeout":
                guest.press(0x29)
                guest.step(600)
                guest.command("disconnect", 600)
        guest.screenshot("result")
        guest.command("quit", 750)
        guest.run("quit")
        if process.wait(15) != 0:
            raise RuntimeError("86Box returned an error")

        subprocess.run([args.sevenzip, "e", "sweep.vhd", "qconsole.log", "-r", "-bso0"],
                       cwd=case, check=True, capture_output=True, timeout=60)
        log = next((path for path in case.iterdir() if path.name.lower() == "qconsole.log"), None)
        if log is None:
            raise RuntimeError("the guest did not produce qconsole.log")
        console = log.read_text(encoding="cp437")
        if args.prepare_only:
            verify_setup(console, lookup, resolution)
            row["status"] = "ready"
        else:
            row.update(parse_score(console, lookup, resolution), status="ok")
            if row["completion"] == "timeout":
                row["completion"] = "log"
            print(f"{label}: {row['guest_fps']} guest FPS", flush=True)
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        row.update(status="failed", detail=str(error))
        print(f"{label}: {error}", flush=True)
        if guest.stream and process.poll() is None:
            try:
                guest.screenshot("failure")
            except (OSError, RuntimeError, ValueError):
                pass
    finally:
        if process is not None and process.poll() is None:
            try:
                if guest.stream:
                    guest.run("quit")
                    process.wait(8)
            except (OSError, RuntimeError, ValueError, subprocess.TimeoutExpired):
                pass
            if process.poll() is None:
                process.terminate()
                process.wait(8)
        guest.close()
        (case / "sweep.vhd").unlink(missing_ok=True)
    return row


def write_graph_csv(path, rows):
    series = {}
    for row in rows:
        key = (row["cpu"], row["resolution"])
        point = series.setdefault(key, {"cpu": row["cpu"], "guest_cpu": row["guest_cpu"],
                                        "resolution": row["resolution"]})
        lookup = row["r_surfacelookup"]
        point[f"lookup{lookup}_status"] = row["status"]
        if row["status"] == "ok":
            point[f"lookup{lookup}_fps"] = row["guest_fps"]
    columns = ("cpu", "guest_cpu", "resolution", "lookup1_fps", "lookup0_fps",
               "lookup1_status", "lookup0_status")
    with path.open("w", newline="", encoding="utf-8") as file:
        writer = csv.DictWriter(file, fieldnames=columns)
        writer.writeheader()
        writer.writerows(series.values())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("emulator", "template", "roms", "output"):
        parser.add_argument(f"--{option}", type=Path, required=True)
    parser.add_argument("--cpu", nargs="+", choices=CPUS, default=list(CPUS))
    parser.add_argument("--resolution", nargs="+", choices=(*RESOLUTIONS, "all"), default=["640x480"],
                        help="VQuake display modes to test (default: 640x480)")
    parser.add_argument("--lookup", nargs="+", type=int, choices=(0, 1), default=[1, 0])
    parser.add_argument("--sevenzip", default=shutil.which("7z") or shutil.which("7zz"))
    parser.add_argument("--jobs", type=int, default=1, help="number of concurrent guest runs")
    parser.add_argument("--timeout", type=int, default=95, help="guest seconds allowed for demo1")
    parser.add_argument("--prepare-only", action="store_true", help="verify configuration without timing")
    args = parser.parse_args()
    if args.jobs < 1 or args.timeout < 1:
        parser.error("jobs and timeout must be positive")
    sevenzip = shutil.which(args.sevenzip) if args.sevenzip else None
    if not sevenzip:
        parser.error("provide a 7-Zip executable with --sevenzip")
    args.sevenzip = str(Path(sevenzip).resolve())
    for key in ("emulator", "template", "roms", "output"):
        setattr(args, key, getattr(args, key).resolve())
    if not args.emulator.is_file() or not args.roms.is_dir() or not (args.template / "86box.cfg").is_file():
        parser.error("provide an 86Box executable, a ROM directory and a VM template with 86box.cfg")
    try:
        from PIL import Image
    except ImportError:
        parser.error("Pillow is required to inspect console screenshots")
    if args.output.exists():
        parser.error("use a new output directory")
    args.output.mkdir(parents=True)
    resolutions = RESOLUTIONS if "all" in args.resolution else tuple(dict.fromkeys(args.resolution))
    cases = [(cpu, resolution, lookup) for cpu in dict.fromkeys(args.cpu)
             for resolution in resolutions for lookup in dict.fromkeys(args.lookup)]
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        rows = list(pool.map(lambda pair: run_case(args, *pair, Image), cases))
    registers = ("sclk_pll", "pclk_pll", "memctl")
    for resolution in resolutions:
        valid = [row for row in rows if row["resolution"] == resolution and row["status"] in ("ok", "ready")]
        if len({tuple(row[key] for key in registers) for row in valid}) > 1:
            for row in valid:
                row.update(status="timing-mismatch", detail="V2200 timing or memory settings differed at this resolution")
    columns = ("cpu", "guest_cpu", "machine", "cpu_hz", "resolution", "scanout", "r_surfacelookup", *registers,
               "frames", "guest_seconds", "guest_fps", "completion", "status", "detail")
    with (args.output / "results.csv").open("w", newline="", encoding="utf-8") as file:
        writer = csv.DictWriter(file, fieldnames=columns)
        writer.writeheader()
        writer.writerows(rows)
    write_graph_csv(args.output / "graph.csv", rows)
    print(args.output / "results.csv")
    return int(any(row["status"] in ("failed", "timing-mismatch") for row in rows))


if __name__ == "__main__":
    raise SystemExit(main())
