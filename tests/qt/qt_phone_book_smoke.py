#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Smoke test of the phone book under Routing > Network.

Starts 86Box with --settings and qt_phone_book_smoke.cpp preloaded, once for
each scenario, then checks the files and the configuration that are left.
Requires Linux, a C++ compiler, pkg-config, a build with Qt 6 as shared
libraries, and the ROMs of the machine. All writes go to a temporary directory.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

SECTION = "[Standard Hayes-compliant Modem #{}]\n"
# Lines that the modem skips, spaces around, a name in an old code page, both line endings.
MINE = (b"My numbers\r\n\r\n  111\tone.example.com:23   First one\r\n222 two.example.com\r\n55-5 bad.example.com Bad\r\n"
        b"333 three.example.com:2323 Third\r\n555\r\nabc \xf5\xfb\r\n")
EDITED = (b"My numbers\r\n\r\n222 two.example.com:99 Second\r\n55-5 bad.example.com Bad\r\n"
          b"333 three.example.com:2323 Third\r\n555\r\nabc \xf5\xfb\r\n444 four.example.com\r\n")
ADDED = MINE + b"444 four.example.com\r\n"
SEVEN = b"0000 seven.example.com"  # In place of the built in one, and without a line ending.

# The ports with a modem, and those that have mine.txt; then the files expected, and the setting of each port.
BOTH = {"mine.txt": MINE, "phonebook_com2.txt": SEVEN}
SCENARIOS = {
    "none": ([], [], BOTH, {}),
    "added": ([], [], BOTH, {}),
    "added and used": ([], [], {**BOTH, "phonebook_com2_2.txt": b"5551234 bbs.example.com\n"}, {2: "phonebook_com2_2.txt"}),
    "missing": ([2], [], {**BOTH, "gone.txt": b"5551234 bbs.example.com\n"}, {2: "gone.txt"}),
    "new": ([2], [], {**BOTH, "phonebook_com2_2.txt": "5551234 bbs.example.com:23 Kedvenc BBS, őű\n".encode()},
            {2: "phonebook_com2_2.txt"}),
    "untouched": ([1, 2], [2], BOTH, {2: "mine.txt"}),
    "edit": ([2], [2], {**BOTH, "mine.txt": EDITED}, {2: "mine.txt"}),
    "cancel": ([2], [2], BOTH, {2: "mine.txt"}),
    "outside": ([2], [2], {**BOTH, "mine.txt": MINE + b"999 nine.example.com\n"}, {2: "mine.txt"}),
    "shared": ([1, 2], [1, 2], {**BOTH, "mine.txt": ADDED, "own.txt": ADDED.replace(b"  111\tone.example.com:23   First one\r\n", b"")},
               {1: "mine.txt", 2: "own.txt"}),
    "change": ([2], [2], BOTH, {2: "phonebook_com2.txt"}),
}


def build(folder):
    library = folder / "smoke.so"
    flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "Qt6Widgets"], text=True))
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-shared", "-fPIC", str(Path(__file__).with_suffix(".cpp")),
                    "-o", str(library), *flags], check=True)
    return library


def run(args, folder, library, name):
    modems, own, files, paths = SCENARIOS[name]
    vm = folder / name
    vm.mkdir()
    for file, data in BOTH.items():
        (vm / file).write_bytes(data)
    text = "[Machine]\nmachine = p55t2p4\n[Ports (COM & LPT)]\n"
    text += "".join(f"serial{port}_device = char_modem\n" for port in modems)
    # A relative name for one, a full path for the other: the same file.
    text += "".join(SECTION.format(port) + f"phonebook_file = {'mine.txt' if port == 1 else vm / 'mine.txt'}\n" for port in own)
    if name == "missing":
        text += SECTION.format(2) + f"phonebook_file = {vm / 'gone.txt'}\n"
    config = vm / "86box.cfg"
    config.write_text(text)
    settings = folder / f"{name}.cfg"
    settings.write_text("[General]\nexpansion_mode = 2\n")
    env = dict(os.environ, LD_PRELOAD=str(library), QT_QPA_PLATFORM="offscreen", LC_ALL="C.UTF-8", SMOKE_SCENARIO=name, SMOKE_VM=str(vm))
    env.pop("VMM_86BOX_SOCKET", None)
    env.pop("VMM_86BOX_PROPERTY", None)
    if args.screenshots:
        env["SMOKE_SHOT"] = str(args.screenshots.resolve() / f"{name}.png")
    try:
        done = subprocess.run([str(args.emulator), "--settings", "--assume_moved_vm", "-N", "-O", str(settings), "-P", str(vm),
                               "-R", str(args.roms)], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                              errors="replace", timeout=120)
        output, code = done.stdout, done.returncode
    except subprocess.TimeoutExpired as e:
        output, code = (e.stdout or b"").decode(errors="replace"), "timeout"

    wrong = [] if code == 0 and "smoke: PASS" in output else [f"exit {code}"]
    left = {path.name: path.read_bytes() for path in vm.glob("*.txt")}
    wrong += [f"{file}: {left.get(file)}" for file in sorted(set(left) | set(files)) if left.get(file) != files.get(file)]
    after = config.read_text()
    for port in (1, 2, 3, 4):
        section = after.partition(SECTION.format(port))[2].partition("\n[")[0]
        found = [line.partition("= ")[2] for line in section.splitlines() if line.startswith("phonebook_file")]
        wanted = [paths[port]] if port in paths else []
        if [Path(path).name for path in found] != wanted or any(not (vm / path).is_file() for path in found):
            wrong.append(f"COM{port}: {found}")
    lines = [line for line in output.splitlines() if line.startswith("smoke: ")] or [output[-2000:]]
    return name, wrong, lines


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--emulator", required=True, type=Path)
    parser.add_argument("--roms", required=True, type=Path)
    parser.add_argument("--screenshots", type=Path, help="save a picture of each scenario in this folder")
    parser.add_argument("--verbose", action="store_true", help="print every check")
    args = parser.parse_args()
    args.emulator = args.emulator.resolve(strict=True)
    args.roms = args.roms.resolve(strict=True)
    failed = False
    with tempfile.TemporaryDirectory(prefix="phone-book-smoke-") as temp:
        folder = Path(temp)
        library = build(folder)
        with ThreadPoolExecutor(2) as pool:
            for name, wrong, lines in pool.map(lambda name: run(args, folder, library, name), SCENARIOS):
                failed |= bool(wrong)
                print(f"{'FAIL' if wrong else 'PASS'} {name}" + "".join(f"\n  {what}" for what in wrong), flush=True)
                if args.verbose or wrong:
                    print("\n".join(lines))
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
