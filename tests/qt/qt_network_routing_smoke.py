#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Smoke test of Routing > Network in the real Settings dialog.

Starts 86Box with --settings and qt_network_routing_smoke.cpp preloaded: that
draws cables with the mouse, and closes the dialog with OK or Cancel. The host
interfaces come from a libpcap made for the test, so it is the same on every
computer. Requires Linux, a C++ compiler, pkg-config, a build with Qt 6 as
shared libraries, and the ROMs of the machine. All writes go to a temporary
directory.
"""
import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

# As on Windows: long, alike at the start, and not in English.
INTERFACES = ["Intel(R) Wi-Fi 6E AX211 160MHz", "Realtek PCIe családú GBe vezérlő", "VirtualBox Host-only kártya",
              "Realtek PCIe GbE Family Controller", "Realtek Gaming USB 2.5GbE Family Controller with a long name #2"]

CONFIG = """[Machine]
machine = p55t2p4
[Sound]
sndcard = sb16
midi_device = opl4-ml
[Network]
net_01_card = ne2kpci
net_01_net_type = slirp
net_02_card = plip
net_02_net_type = slirp
[Ports (COM & LPT)]
serial2_device = char_modem
[PCMCIA]
controller = pcic_pd6722
socket_a = te100pc16
"""

SAVED = ["net_01_net_type = pcap", "net_01_host_device = fake1", "socket_a_net_type = nlswitch"]


def build(folder):
    """The preloaded library, and the libpcap with the interfaces."""
    compiler = os.environ.get("CXX", "c++")
    flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "Qt6Widgets"], text=True))
    library = folder / "smoke.so"
    subprocess.run([compiler, "-std=c++17", "-shared", "-fPIC", str(Path(__file__).with_suffix(".cpp")), "-o", str(library),
                    *flags], check=True)
    # Every function 86Box looks up, from its own source: only the list does anything.
    source = (Path(__file__).parents[2] / "src/network/net_pcap.c").read_text()
    used = sorted(set(re.findall(r'\{ *"(pcap_\w+)"', source)) - {"pcap_findalldevs"})
    code = "struct Dev { Dev *next; const char *name; const char *description; void *addresses; unsigned flags; };\n"
    code += "static Dev devs[] = {\n"
    for i, name in enumerate(INTERFACES):
        following = f"&devs[{i + 1}]" if i + 1 < len(INTERFACES) else "nullptr"
        code += f'    {{ {following}, "fake{i}", "{name}", nullptr, 0 }},\n'
    code += '};\nextern "C" {\nint pcap_findalldevs(Dev **list, char *) { *list = devs; return 0; }\n'
    code += "".join(f"void *{name}() {{ return nullptr; }}\n" for name in used) + "}\n"
    (folder / "pcap.cpp").write_text(code)
    subprocess.run([compiler, "-shared", "-fPIC", str(folder / "pcap.cpp"), "-o", str(folder / "libpcap.so.1")], check=True)
    return library


def run(args, folder, library, save):
    vm = folder / ("ok" if save else "cancel")
    vm.mkdir()
    config = vm / "86box.cfg"
    config.write_text(CONFIG)
    settings = vm / "global.cfg"
    settings.write_text("[General]\nexpansion_mode = 2\n")
    env = dict(os.environ, LD_PRELOAD=str(library), QT_QPA_PLATFORM="offscreen", LC_ALL="C.UTF-8",
               LD_LIBRARY_PATH=f"{folder}:{os.environ.get('LD_LIBRARY_PATH', '')}".rstrip(":"),
               SMOKE_INTERFACES="\n".join(INTERFACES))
    env.pop("VMM_86BOX_SOCKET", None)
    env.pop("VMM_86BOX_PROPERTY", None)
    if save:
        env["SMOKE_SAVE"] = "1"
    elif args.screenshot:
        env["SMOKE_SHOT"] = str(args.screenshot.resolve())
    try:
        done = subprocess.run([str(args.emulator), "--settings", "--assume_moved_vm", "-N", "-O", str(settings), "-P", str(vm),
                               "-R", str(args.roms)], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                              errors="replace", timeout=120)
        output, code = done.stdout, done.returncode
    except subprocess.TimeoutExpired as e:
        output, code = (e.stdout or b"").decode(errors="replace"), "timeout"
    after = config.read_text()
    missing = [text for text in SAVED if text not in after] if save else [] if after == CONFIG else ["86box.cfg as it was"]
    ok = code == 0 and "smoke: PASS" in output and not missing
    print(f"{'PASS' if ok else 'FAIL'} {vm.name}" + ("" if ok else f": exit {code}, missing {missing}"), flush=True)
    if args.verbose or not ok:
        print("\n".join(line for line in output.splitlines() if line.startswith("smoke: ")) or output[-2000:])
    return ok


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--emulator", required=True, type=Path)
    parser.add_argument("--roms", required=True, type=Path)
    parser.add_argument("--screenshot", type=Path, help="save a picture of the tab here")
    parser.add_argument("--verbose", action="store_true", help="print every check")
    args = parser.parse_args()
    args.emulator = args.emulator.resolve(strict=True)
    args.roms = args.roms.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="network-routing-smoke-") as temp:
        folder = Path(temp)
        library = build(folder)
        results = [run(args, folder, library, save) for save in (False, True)]
    return 0 if all(results) else 1


if __name__ == "__main__":
    raise SystemExit(main())
