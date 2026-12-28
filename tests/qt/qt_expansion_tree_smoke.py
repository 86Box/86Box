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
import re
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

# Drives to add with the Add button: the free place, and the menu entry.
ADD = {
    "plain": "IDE 0:1=CD-ROM;FDC 0:2=Floppy",
    "bridge": "IDE 0:0=CD-ROM;SCSI 0:05=MO",
}

# Devices to plug in: the node, the device, and the entry it must show in.
# "None" takes it out, and "!" is for what must not be offered: anything for a
# port in use, and a second mouse.
PLUG = {
    # A parallel port takes a drive or another device; it must be free first.
    # The dialogs of the drives take the first free port, whichever was clicked.
    "adapters": "LPT1=Printer=LPT1;LPT1=!new CD-ROM=LPT1=Printer;LPT1=None=LPT1;LPT1=new CD-ROM=LPT1=(LPT1);"
                "LPT1=!Printer=LPT1=(LPT1);LPT3=new removable=LPT2=(LPT2);LPT4=new tape=LPT3=Iomega;LPT3=!Printer=LPT3=Iomega",
    # A port is free as soon as the card or mouse on it is gone, saved or not.
    "ports": "LPT1=None=LPT1;LPT1=Covox=LPT1;LPT1=!Parallel Line=LPT1=Covox;LPT1=None=LPT1;LPT1=Printer=LPT1;LPT1=None=LPT1;"
             "COM1=None=COM1;COM1=Modem=COM1;COM1=None=COM1;LPT1=Parallel Line=LPT1",
    "usb": "Root hub=USB Mouse=Mouse;USB port=USB Gamepad=Game controller;Root hub=Mass Storage=Mass storage",
    "saved": "COM1=Microsoft Serial Mouse=COM1",
    "plain": "COM1=Microsoft Serial Mouse=COM1;COM2=!Microsoft Serial Mouse=COM2=Empty;"
             "PS/2 mouse port=!PS/2 Mouse=PS/2 mouse port=Empty;COM1=None=COM1;PS/2 mouse port=PS/2 Mouse=PS/2 mouse port;LPT1=Printer=LPT1;"
             "Root hub=USB Keyboard=Keyboard;AT keyboard port=PS/2 Keyboard=AT keyboard port;"
             "USB port=USB Gamepad=Game controller;Root hub=Speaker=Speaker;Root hub=Mass Storage=Mass storage",
}

# Text the tree must not show.
ABSENT = {
    "plain": ["Onboard floppy controller |", "Onboard SCSI |"],
    "scsi_onboard": ["Onboard SCSI |"],
    "ide": ["Always on for this machine on ", " in use"],
    "ide_internal": ["Always on"],
    "ide_off": ["Always on", "Primary Master"],
    "ide_sound": ["(Onboard IDE 3) | Always on"],
    "ide_sound_off": ["Quaternary Master"],
    "memory_labels": ["ram simm72", "ram dimm"],
}

# What Settings must write when accepted.
SAVED = {
    "saved": ["mouse_type = msserial"],
}

# Name: machine, the rest of its configuration, and text the tree must hold.
CONFIGS = {
    "saved": ("p55t2p4", "", ["AT keyboard port"]),
    "plain": ("p55t2p4", "", ["IDE 0:0 · Primary Master | Empty", "FDC 0:2 | Empty", "AT keyboard port"]),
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
serial2_device = char_modem
[Input devices]
keyboard_type = usb_keyboard
mouse_type = msserial
[PCMCIA]
controller = pcic_pd6722
socket_a = 3c589d
socket_b = apa1460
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
    "pcjr": ("ibmpcjr", "\n[Storage controllers]\ncassette_enabled = 1\n", ["Cassette recorder", "Cartridge slot 2 | Empty"]),
    "onboard": ("optiplexgxl", "\n[Video]\ngfxcard = internal\n[Sound]\nmidi_device = system_midi\n", ["MIDI out", "Onboard video", "Onboard sound", "Onboard network"]),
    "weitek": ("martin_scsi", "", ["Weitek socket", "Coprocessor | Empty"]),
    "5161": ("ibmxt", f"""
[Expansion ibmxt]
{slot("isa_8-8")} = ibm_5161|ibm_5161
""", ["5161"]),
    # What is on a port goes by its kind, and a network card on a parallel
    # port is named under it.
    "adapters": ("p55t2p4", "".join(["\n[Ports (COM & LPT)]\n"] + [f"lpt{n}_enabled = 1\n" for n in range(1, 5)]),
                 ["left LPT1 | Empty", "left LPT3 | Empty"]),
    # Drives on a parallel port hang under their bridge there.
    "parallel": ("p55t2p4", """
[Ports (COM & LPT)]
lpt2_enabled = 1
lpt3_enabled = 1
lpt4_enabled = 1
serial1_device = pipe
[Hard disks]
hdd_01_parameters = 17, 4, 615, 0, lpt
hdd_01_fn = parallel.img
hdd_01_lpt_port = 0
hdd_01_lpt_bridge = on26
[Floppy and CD-ROM drives]
cdrom_01_parameters = 1, lpt
cdrom_01_lpt_port = 1
cdrom_01_lpt_bridge = bpck
[Other removable devices]
rdisk_01_parameters = 1, lpt
rdisk_01_lpt_port = 2
tape_01_parameters = 5, lpt
tape_01_lpt_port = 3
""", ["OnSpec 90c26 (LPT1)", "MicroSolutions BackPack (LPT2)", "parallel.img | , left LPT1 | Empty", "3.50 | , left LPT2 | Empty"]),
    "usb": ("p55t2p4", "\n[Ports (COM & LPT)]\nusb_card = usb\n", ["Root hub"]),
    "ports": ("p55t2p4", """
[Input devices]
mouse_type = msserial
[Network]
net_01_card = plip
net_01_net_type = slirp
[Ports (COM & LPT)]
serial2_device = char_modem
lpt2_enabled = 1
lpt2_device = lpt_dac
""", ["LPT1 | ", "Parallel Line Internet Protocol"]),
    "printer": ("p55t2p4", "\n[Ports (COM & LPT)]\nlpt1_device = pc_pr201\n", ["NEC PC-PR201 Printer"]),
    # The sockets are named by the manual of the board.
    "memory_labels": ("m5ata", "", [f"72-pin SIMM {n} | " for n in range(1, 5)] + ["168-pin DIMM | "]),
    # A built-in disk controller that is not selected is still listed.
    "fdc_none": ("p55t2p4", f"""
[Storage controllers]
fdc = none
{DRIVES}
""", ["Onboard floppy controller | Not selected", "No controller"]),
    "fdc_card": ("p55t2p4", """
[Storage controllers]
fdc = monster_fdc
""", ["Onboard floppy controller | Not selected", "Monster FDC"]),
    "scsi_none": ("martin_scsi", "", ["Onboard SCSI | ", "(not in use)"]),
    "scsi_card": ("martin_scsi", "\n[Storage controllers]\nscsicard_1 = aha154xcf\n", ["Onboard SCSI | ", "SCSI 0:"]),
    "scsi_onboard": ("martin_scsi", "\n[Storage controllers]\nscsicard_1 = internal\n", ["SCSI 0:"]),
    # The onboard IDE cannot be turned off, but on a few machines.
    "ide": ("p55t2p4", """
[Storage controllers]
hdc_1 = none
hdc_2 = ide_ter
hdc_3 = ide_qua
""", ["Onboard controller (IDE 0/1) | Always on for this machine", "IDE 2:0 · Tertiary Master | Empty", "IDE 2:1 · Tertiary Slave | Empty",
      "IDE 3:0 · Quaternary Master | Empty", "IDE 3:1 · Quaternary Slave | Empty"]),
    # A card whose channels another device has says so.
    "ide_conflict": ("p55t2p4", """
[Storage controllers]
hdc_1 = xtide_at
hdc_2 = ide_ter
hdc_3 = ide_ter
""", ["PC/AT XTIDE · XT-IDE: channels 0, 1 in use", "Tertiary IDE controller · ISA IDE #2: channels 2 in use", "IDE 2:0 · Tertiary Master | Empty"]),
    "ide_internal": ("portableiii", "\n[Storage controllers]\nhdc_1 = internal\n", ["IDE 0:0 · Primary Master"]),
    "ide_off": ("portableiii", "\n[Storage controllers]\nhdc_1 = none\n", []),
    # The IDE of an onboard sound chip goes with the sound. It is off by default,
    # and read as a decimal number: 0xf170 is port 170h, IRQ 15.
    "ide_sound": ("lpm30", """
[Sound]
sndcard = internal
[ESS AudioDrive ES688 #1]
ide_ctrl = 61808
""", ["(Onboard IDE 3) | ", "IDE 3:0 · Quaternary Master", "| Always on for this machine"]),
    "ide_sound_off": ("lpm30", """
[Sound]
sndcard = none
[ESS AudioDrive ES688 #1]
ide_ctrl = 61808
""", ["Onboard sound | ", "| Always on for this machine"]),
    # A drive goes by its model, its own or that of its preset, and a hard
    # disk by its image as well.
    "models": ("p55t2p4", """
[Hard disks]
hdd_01_parameters = 17, 4, 306, 0, ide
hdd_01_fn = preset.img
hdd_01_ide_channel = 0:0
hdd_01_speed = PYXIS7
hdd_02_parameters = 17, 4, 306, 0, ide
hdd_02_fn = custom.img
hdd_02_ide_channel = 0:1
hdd_02_speed = 1997_5400rpm
hdd_02_vendor = ACME
hdd_02_model = Anvil
hdd_03_parameters = 17, 4, 306, 0, ide
hdd_03_fn = generic.img
hdd_03_ide_channel = 1:0
hdd_03_speed = 1997_5400rpm
[Floppy and CD-ROM drives]
cdrom_01_parameters = 1, atapi
cdrom_01_ide_channel = 1:1
cdrom_01_type = hitachi_2000
""", ["Primary Master | [MFM] Ampex PYXIS-7 (5 MB) · preset.img", "Primary Slave | ACME Anvil · custom.img",
      "Secondary Master | [Generic] 1997 (5400 RPM) · generic.img", "Secondary Slave | HITACHI DVD-ROM"]),
    # More PCI cards than slots, from the classic settings: the automatic bridge shows as a card.
    "overflow": ("p55t2p4", """
[Video]
gfxcard = virge_pci
[Sound]
sndcard = es1371
[Network]
net_01_card = ne2kpci
net_01_net_type = slirp
net_02_card = ne2kpci
net_02_net_type = slirp
net_03_card = ne2kpci
net_03_net_type = slirp
""", ["DEC 21150"]),
    # More cards than slots, and drives without their controller.
    "crowded": ("martin_scsi", """
[Sound]
sndcard = sb16
sndcard2 = gus
sndcard3 = adlib
sndcard4 = cms
[Network]
net_01_card = ne2k
net_01_net_type = slirp
net_02_card = 3c503
net_02_net_type = slirp
net_03_card = ne1k
net_03_net_type = slirp
[Storage controllers]
scsicard_1 = aha154xcf
scsicard_2 = bt545s
[Hard disks]
hdd_01_parameters = 17, 4, 615, 0, mfm
hdd_01_fn = old_mfm.img
hdd_01_mfm_channel = 0:0
[Floppy and CD-ROM drives]
cdrom_01_parameters = 0, scsi
cdrom_01_scsi_location = 3:03
""", ["No compatible slot: ", "No controller", "MFM/RLL 0:0"]),
}


# The icon a drive has, by its place: that of its medium, as in the Media menu.
ICONS = {"models": "Secondary Slave=dvdrom", "twins": "SCSI 0:03=cdrom",
         "ports": "Modem=network;Covox Speech Thing=sound",
         "parallel": "90c26 (LPT1)=storage_controllers;BackPack (LPT2)=storage_controllers;EPAT (LPT3)=storage_controllers;"
                     "Named Pipe=other_peripherals"}


# The category a device on a port is listed in.
# What Remove must take out, besides what it finds by itself.
REMOVED = {
    "ports": ["LPT DAC / Covox Speech Thing", "Standard Hayes-compliant Modem", "Parallel Line Internet Protocol"],
    "usb": ["USB Mouse", "USB Gamepad", "Mass Storage"],
}

CATEGORIES = {"printer": {"NEC PC-PR201 Printer": "Printers"},
              "ports": {"Standard Hayes-compliant Modem": "Network", "Parallel Line Internet Protocol": "Network",
                        "LPT DAC": "Sound"},
              "parallel": {"OnSpec 90c26": "Storage controllers", "BackPack": "Storage controllers", "EPAT": "Storage controllers",
                           "Ditto": "Tape drives"}}


def controls():
    """The controls of the settings pages that the tree finds by name, from its
    own source: renaming one there would drop its entry without a word."""
    source = Path(__file__).parents[2] / "src" / "qt"
    code = "".join(path.read_text() for path in sorted(source.glob("qt_expansion_tree*.?pp")))
    names = set(re.findall(r'"((?:comboBox|checkBox|spinBox|treeView|tab[A-Z]|expansion(?!Tree))[A-Za-z0-9]*(?:%1)?)"', code))
    return sorted(name.replace("%1", "1") for name in names)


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
               SMOKE_VERBOSE="1", SMOKE_ADD="" if step else ADD.get(name, ""),
               SMOKE_PLUG="" if step else PLUG.get(name, ""),
               SMOKE_CONTROLS=";".join(controls()) if name == "plain" and not step else "",
               SMOKE_ICONS="" if step else ICONS.get(name, ""),
               SMOKE_STEP=str(step), SMOKE_OFFSET=str(offset))
    if name in SAVED:
        env["SMOKE_SAVE"] = "1"
    before = (vm / "86box.cfg").read_text()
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
    missing += [f"no {text!r}" for text in ([] if step else ABSENT.get(name, [])) if any(text in line for line in lines)]
    after = (vm / "86box.cfg").read_text()
    missing += [f"{text!r} in 86box.cfg" for text in SAVED.get(name, []) if text not in after]
    if name not in SAVED and after != before:
        missing.append("86box.cfg as it was")
    heading, listed = "", set()
    for line in lines:
        text = line.split(": ", 1)[1]
        if not text.startswith(" "):
            heading = text.split(" | ")[0]
        listed.add((heading, text.split(" | ")[0].strip()))
    missing += [f"{device} in {category}" for device, category in ({} if step else CATEGORIES.get(name, {})).items()
                if not any(where == category and device in what for where, what in listed)]
    missing += [f"{device} removed" for device in ([] if step else REMOVED.get(name, []))
                if not any(line.startswith("smoke: removed") and device.lower() in line.lower() for line in lines)]
    if name == "twins":
        # Identical devices must be distinguished by instance. Each has one
        # drive in this fixture, among its free places.
        card, drives = None, []
        for line in lines:
            if " | NCR 53c810" in line:
                card = line.split(":", 1)[1].split("|")[0].strip()
            elif "SCSI " in line and " | Empty" not in line and " on " not in line:
                drives.append((card, line.split(":", 1)[1].split("|")[0].strip()))
        for place in [("Slot 1", "SCSI 0:03"), ("Slot 2", "SCSI 1:04")]:
            if place not in drives:
                missing.append("%s under %s" % place[::-1])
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
