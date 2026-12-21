#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Refresh the expansion artwork hints for boards without declarative tables.

Run from any directory after changing machine initialization. Only read literal,
unconditional registrations in the specific machine function. Do not execute
guest initialization or infer sockets from onboard PCI functions.
"""
import json
from pathlib import Path
import re

root = Path(__file__).resolve().parents[1]
machine = root / "machine"
functions = {}
for path in sorted(machine.glob("m_*.c")):
    source = re.sub(r"/\*.*?\*/|//[^\n]*", "", path.read_text(encoding="utf-8"), flags=re.S)
    for name, body in re.findall(r"^(machine_\w+_init)\([^\n]*\)\s*\{(.*?)^\}", source, re.M | re.S):
        functions[name] = body

hints = {}
table = (machine / "machine_table.c").read_text(encoding="utf-8")
for board, init in re.findall(r'\.internal_name\s*=\s*"([^"]+)"[^{}]*?\.init\s*=\s*(\w+)', table):
    body = functions.get(init, "")
    if not body:
        continue
    entry = {}
    calls = re.findall(r"^    pci_register_slot\(\s*(0x[\da-fA-F]+|\d+),\s*PCI_CARD_NORMAL\s*,", body, re.M)
    if calls and len(calls) == body.count("PCI_CARD_NORMAL") and "pci_register_bus_slot" not in body:
        devices = [int(value, 0) for value in calls]
        if len(set(devices)) == len(devices):
            entry["pci"] = devices
    devices = re.findall(r"^    device_add(?:_params)?\(&(\w+)_device\b", body, re.M)
    if any(d.startswith(("fdc37", "w83977", "w83877", "w837x7", "pc873", "um866",
                         "it8661", "it8671", "ali5113", "ali5123", "ali1543")) for d in devices):
        entry["super_io"] = True
    # Discrete ISA floppy adapters do not imply a header on the motherboard.
    match = re.search(r"^    spd_register\(SPD_TYPE_(SDRAM|EDO),\s*(0x[\da-fA-F]+),\s*(\d+)\);", body, re.M)
    if match:
        banks = bin(int(match[2], 16)).count("1")
        if 1 <= banks <= 8:
            entry[match[1].lower()] = banks
            entry["spd_mask"] = int(match[2], 16)
            entry["spd_max_mb"] = int(match[3])
    if entry:
        hints[board] = entry

dest = root / "qt/artwork/board_hints.json"
with dest.open("w", encoding="utf-8", newline="\n") as out:
    out.write("{\n")
    out.write(",\n".join(f'    {json.dumps(key)}: {json.dumps(value)}' for key, value in sorted(hints.items())))
    out.write("\n}\n")
