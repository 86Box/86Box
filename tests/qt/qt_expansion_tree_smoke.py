#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Smoke test of the device tree in the real Settings dialog.

Starts 86Box with --settings for a few machines filled with cards and
drives, with qt_expansion_tree_smoke.cpp preloaded: that walks the tree,
opens every node and closes the dialog. Requires Linux, a C++ compiler,
pkg-config, a build with Qt 6 as shared libraries, and the ROMs of the
machines. All writes go to a temporary directory.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile


def slot(name):
    """The key of a slot, as SettingsExpansion saves it."""
    return "slot_" + hashlib.sha256(name.encode()).hexdigest()[:20]


DRIVES = """
[Floppy and CD-ROM drives]
fdd_01_type = 35_2hd
fdd_02_type = 525_2hd
cdrom_01_parameters = 1, atapi
cdrom_01_ide_channel = 1:0
cdrom_02_parameters = 0, scsi
cdrom_02_scsi_location = 0:03
"""

# Name: machine, the rest of its configuration, and text the tree must hold.
CONFIGS = {
    "plain": ("p55t2p4", "", []),
    "bridge": ("p55t2p4", f"""
[Video]
gfxcard = virge325_pci
[Sound]
sndcard = sb16
[Network]
net_01_card = ne2kpci
net_01_net_type = slirp
[Storage controllers]
scsicard_1 = ncr53c810
[Ports (COM & LPT)]
usb_card = usb
[PCMCIA]
controller = pd6722
{DRIVES}
[Expansion p55t2p4]
{slot("pci-2")} = dec21150|dec21150
{slot("secondary.pci.4")} = comboBoxSCSI1|ncr53c810
""", ["DEC 21150", "SCSI 0:03", "FDC 0:0"]),
    "riser": ("p55t2p4", f"""
[Sound]
sndcard = sb16
[Expansion p55t2p4]
{slot("isa_16-2")} = isa_riser|isa_riser
{slot("secondary.isa.3")} = comboBoxSoundCard1|sb16
""", ["ISA expansion riser"]),
    "twins": ("p55t2p4", f"""
[Storage controllers]
scsicard_1 = ncr53c810
scsicard_2 = ncr53c810
{DRIVES}
[Other removable devices]
md_01_parameters = 01, scsi
md_01_scsi_location = 1:04
[Expansion p55t2p4]
{slot("pci-1")} = comboBoxSCSI1|ncr53c810
{slot("pci-2")} = comboBoxSCSI2|ncr53c810
""", ["SCSI 0:03", "SCSI 1:04"]),
    "schematic": ("ap5s", "", []),
    "5161": ("ibmxt", f"""
[Expansion ibmxt]
{slot("isa_8-8")} = ibm_5161|ibm_5161
""", ["5161"]),
}


def build(folder):
    """The preloaded library, built with the compiler and Qt of the system."""
    source = Path(__file__).with_suffix(".cpp")
    library = folder / "smoke.so"
    flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "Qt6Widgets"], text=True))
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-shared", "-fPIC", str(source), "-o", str(library), *flags],
                   check=True)
    return library


def run(args, folder, library, name, step=0, offset=0):
    machine, extra, expected = CONFIGS[name]
    vm = folder / f"{name}-{step}-{offset}"
    vm.mkdir()
    (vm / "86box.cfg").write_text(f"[Machine]\nmachine = {machine}\n{extra}")
    settings = vm / "global.cfg"
    settings.write_text("[General]\nexpansion_mode = 2\n")
    env = dict(os.environ, LD_PRELOAD=str(library), QT_QPA_PLATFORM="offscreen", LC_ALL="C.UTF-8",
               SMOKE_VERBOSE="1", SMOKE_STEP=str(step), SMOKE_OFFSET=str(offset))
    env.pop("VMM_86BOX_SOCKET", None)
    env.pop("VMM_86BOX_PROPERTY", None)
    try:
        done = subprocess.run([str(args.emulator), "--settings", "--assume_moved_vm", "-N", "-O", str(settings),
                                 "-P", str(vm), "-R", str(args.roms)],
                                env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                errors="replace", timeout=1200 if step else 120)
        output, code = done.stdout, done.returncode
    except subprocess.TimeoutExpired as e:
        output, code = (e.stdout or b"").decode(errors="replace"), "timeout"
    lines = [line for line in output.splitlines() if line.startswith("smoke: ")]
    missing = [text for text in expected if not any(text in line for line in lines)]
    if name == "twins":
        # Identical devices must be distinguished by instance. Each drive is
        # the only child of its controller in this fixture.
        for slot_no, address in [(1, "0:03"), (2, "1:04")]:
            if not any(f"Slot {slot_no} | NCR 53c810" in card and f"SCSI {address} |" in drive
                       for card, drive in zip(lines, lines[1:])):
                missing.append(f"SCSI {address} under slot {slot_no}")
    ok = code == 0 and any(line.startswith("smoke: PASS") for line in lines) and not missing
    print(f"{'PASS' if ok else 'FAIL'} {name} ({machine})" + (f", other machines {offset + 1}/{step}" if step else "")
          + ("" if ok else f": exit {code}, missing {missing}"),
          flush=True)
    if args.verbose or not ok:
        print("\n".join(lines if args.verbose else output.splitlines()[-15:]))
    return ok


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--emulator", required=True, type=Path)
    parser.add_argument("--roms", required=True, type=Path)
    parser.add_argument("--all", action="store_true", help="also switch through every machine that has its ROMs")
    parser.add_argument("--workers", type=int, default=4, help="86Box processes at a time")
    parser.add_argument("--verbose", action="store_true", help="print the trees")
    args = parser.parse_args()
    if args.workers < 1:
        parser.error("Invalid worker count")
    args.emulator = args.emulator.resolve(strict=True)
    args.roms = args.roms.resolve(strict=True)
    for name in [os.environ.get("CXX", "c++"), "pkg-config"]:
        if not shutil.which(name):
            parser.error("Missing executable: " + name)
    with tempfile.TemporaryDirectory(prefix="expansion-tree-smoke-") as temp:
        folder = Path(temp)
        library = build(folder)
        cases = [(name,) for name in CONFIGS]
        if args.all:
            cases += [("plain", args.workers, offset) for offset in range(args.workers)]
        with ThreadPoolExecutor(max_workers=args.workers) as pool:
            results = list(pool.map(lambda case: run(args, folder, library, *case), cases))
    return 0 if all(results) else 1


if __name__ == "__main__":
    raise SystemExit(main())
