#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build the CT6240 rev>=3 emulator ROM and verify the external CGL 1.70 data."""

import argparse
from contextlib import nullcontext
import hashlib
from io import BytesIO
import json
from pathlib import Path
import struct
from zipfile import BadZipFile, ZipFile

from encode import builtin_register, encode

HERE = Path(__file__).resolve().parent

OPTION_BYTES = 0x8000
ROM_BYTES = 0x20000
LOADER_OFFSET = 0x10000
LOADER_BYTES = 0x800
IDLE_OFFSET = 0x1fff0
BIOS = "06_quick_access/3d_blaster_pci_1.10.03P3_pci_revision_ge_3.rom"
ARCHIVED_LOADER = "06_quick_access/cgl_verite_native/cgl_loader_2kb_be.bin"
ARCHIVED_ROM = "06_quick_access/CT6240_CGL_ROM_REPLACEMENT/emulator/CT6240_CGL_rev_ge3_BE_emulator_128KiB.rom"
ARCHIVED_KEY = "06_quick_access/cgl170_key_recovery/cgl170_xor_key.bin"
ARCHIVED_DECODE = "06_quick_access/cgl170_key_recovery/cgl170_decoded_candidate.bin"
REBMOON = "01_original_reference_archives/REBMOON.zip"
MODULES = "01_original_reference_archives/CGL_modules_extracted/"

BIOS_SHA256 = "881c983481b16d466a738bf53c35b25838d132346eae81822cbb2a0fda663736"
LOADER_SHA256 = "624fc0029b034596f76dbd3cdde5f950363392988d14e5ac26c064e6e171f870"
KEY_SHA256 = "3741bf8127c21535a0dfa153714060a1ec279ac32bc08dd1526ff10814a3fb87"
ENCODED_SHA256 = "548f09bf191dae5f13922013d332e6b1b1899cce743cf083bbd1716842ff4ec8"
DECODED_SHA256 = "038916a71109c6c986165f6a6e7adc411c8d13f646ff3a882a24845581d086ba"
MODULE_SHA256 = {
    "VRITB170.CGL": "9f4510efb8f4c2191bf61564d89b7d731bc3a8169cd9fa55835c5ca05c08be75",
    "VRITC170.CGL": "4e457f6f947912ee08b02bb44e5991e39e625a0f2ddc3396f39ba0a1c9d20cb4",
    "VRITE170.CGL": "75693f5ab0cc65cd002703f03e35ff06bb484c9f2376529b4f1fde1064b35f5d",
    "VRITI170.CGL": "17d840af2bc0a11e4e828a57068efcb1b620186ad2bc0ef0a282e8bc9ce94397",
}
SEEDS = (0x214c5443, 0x90a62a21, 0xc8531510, 0x64298a88)


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def require_hash(data, expected, label):
    value = sha256(data)
    if value != expected:
        raise ValueError(f"{label}: expected SHA-256 {expected}, found {value}")
    return value


def assemble(source, base=0):
    aliases = {}
    symbols = {}
    instructions = []

    def resolve(term):
        if term in aliases:
            return aliases[term]
        if term in symbols:
            return symbols[term]
        register = builtin_register(term)
        return register if register is not None else int(term, 0)

    for number, line in enumerate(source.read_text(encoding="utf-8").splitlines(), 1):
        line = line.split(";", 1)[0].strip()
        if not line:
            continue
        pc = base + 4 * len(instructions)
        if line.endswith(":"):
            label = line[:-1]
            if label in symbols:
                raise ValueError(f"line {number}: duplicate label {label}")
            symbols[label] = pc
            continue
        mnemonic, *rest = line.split(None, 1)
        operands = [term.strip() for term in rest[0].split(",")] if rest else []
        if line in (".text", ".set noreorder") or mnemonic == ".global":
            continue
        if mnemonic == ".set":
            alias, value = operands
            aliases[alias] = resolve(value)
            continue
        instructions.append((number, pc, mnemonic, operands))

    output = bytearray()
    for number, pc, mnemonic, operands in instructions:
        try:
            output.extend(struct.pack(">I", encode(mnemonic, operands, pc, resolve)))
        except ValueError as error:
            raise ValueError(f"line {number}: {error}") from error
    if len(output) != 260:
        raise ValueError("unexpected loader size")
    return bytes(output), symbols


def layout(bios, source):
    require_hash(bios, BIOS_SHA256, "Creative revision >=3 option ROM")
    if len(bios) != OPTION_BYTES or bios[:3] != b"\x55\xaa\x40" or sum(bios) & 255:
        raise ValueError("invalid option ROM header or checksum")
    pcir, = struct.unpack_from("<H", bios, 0x18)
    if bios[pcir:pcir + 8] != b"PCIR\x63\x11\x01\x00":
        raise ValueError("missing Vérité V1000 PCI identity")

    code, symbols = assemble(source)
    for relocated in (0x1ff800, 0x3ff800):
        if assemble(source, relocated)[0] != code:
            raise ValueError("bootstrap changes when relocated to high local VRAM")
    loader = code.ljust(LOADER_BYTES, b"\xff")
    require_hash(loader, LOADER_SHA256, "assembled V1000 CGL loader")
    idle = code[symbols["CglIdle"]:symbols["CglLoaderEnd"]]
    rom = bytearray(b"\xff" * ROM_BYTES)
    rom[:OPTION_BYTES] = bios
    rom[LOADER_OFFSET:LOADER_OFFSET + LOADER_BYTES] = loader
    rom[IDLE_OFFSET:IDLE_OFFSET + len(idle)] = idle
    return bytes(rom), loader, pcir


def mask_bytes():
    return b"".join(struct.pack(">I", ((seed >> shift) | (seed << (32 - shift))) & 0xffffffff)
                    for shift in range(0, 32, 4) for seed in SEEDS)


def observed_payload(module):
    start = module.find(b"C3DB")
    if start < 0 or start + 32 > len(module) or module.find(b"C3DB", start + 4, start + 32) >= 0:
        raise ValueError("missing or ambiguous C3DB header")
    if module[start + 8:start + 12] != b"\xe6000" or module[start + 20:start + 24] != b"\xe6DAT":
        raise ValueError("missing CGL 1.70 record tags")
    frame_size, = struct.unpack_from("<I", module, start + 4)
    count, = struct.unpack_from("<I", module, start + 16)
    size, destination = struct.unpack_from("<II", module, start + 24)
    payload_at = start + 32
    end = start + 20 + size
    if count != 1 or destination != 0 or size != 33728 or end != start + 4 + frame_size or end > len(module):
        raise ValueError("module does not have the observed single zero-based e6DAT section")
    return payload_at, destination, module[payload_at:end]


def verify_bundle(bundle, rom, loader, pcir, fixtures):
    manifest = {"option_rom_sha256": BIOS_SHA256, "option_rom_bytes": OPTION_BYTES, "pci_data_offset": pcir,
                "loader_offset": LOADER_OFFSET, "loader_sha256": sha256(loader),
                "emulator_idle_offset": IDLE_OFFSET, "rom_bytes": len(rom), "rom_sha256": sha256(rom)}
    if bundle is None:
        return manifest
    if loader != bundle.read(ARCHIVED_LOADER) or rom != bundle.read(ARCHIVED_ROM):
        raise ValueError("generated ROM or loader differs from experimental bundle reference")

    key = mask_bytes()
    require_hash(key, KEY_SHA256, "derived mask")
    if key != bundle.read(ARCHIVED_KEY):
        raise ValueError("derived mask differs from bundle mask")
    expected_decode = bundle.read(ARCHIVED_DECODE)
    require_hash(expected_decode, DECODED_SHA256, "decoded candidate")
    checks = {}
    original_archive = bundle.read(REBMOON)
    with ZipFile(BytesIO(original_archive)) as originals:
        for name, digest in MODULE_SHA256.items():
            module = originals.read("REBMOON/" + name)
            require_hash(module, digest, name)
            if module != bundle.read(MODULES + name):
                raise ValueError(f"{name}: extracted artifact differs from original archive")
            offset, destination, payload = observed_payload(module)
            require_hash(payload, ENCODED_SHA256, name + " encoded section")
            decoded = bytes(byte ^ key[i % len(key)] for i, byte in enumerate(payload))
            if decoded != expected_decode:
                raise ValueError(f"{name}: decoded result differs from the reference")
            checks[name] = {"sha256": digest, "payload_offset": offset, "destination": destination,
                            "payload_bytes": len(payload), "decoded_sha256": sha256(decoded)}
    manifest.update(shareware_zip_sha256=sha256(original_archive), mask_sha256=KEY_SHA256,
                    encoded_sha256=ENCODED_SHA256, modules=checks)
    if fixtures is not None:
        fixtures.mkdir(parents=True, exist_ok=True)
        fifo = struct.pack("<II", destination, len(payload) // 4) + payload + bytes(8)
        (fixtures / "cgl170.fifo").write_bytes(fifo)
        (fixtures / "cgl170.decoded").write_bytes(expected_decode)
        (fixtures / "cgl-loader.bin").write_bytes(loader)
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    inputs = parser.add_mutually_exclusive_group(required=True)
    inputs.add_argument("--bundle", type=Path, help="external Creative CGL research bundle ZIP")
    inputs.add_argument("--option-rom", type=Path, help="original Creative rev>=3 32 KiB ROM")
    parser.add_argument("--output", type=Path, required=True, help="local combined 128 KiB emulator ROM")
    parser.add_argument("--manifest", type=Path, help="write verification hashes and section information")
    parser.add_argument("--fixtures", type=Path, help="export local decoder and FIFO test inputs from the bundle")
    args = parser.parse_args()
    if args.fixtures and not args.bundle:
        parser.error("--fixtures requires --bundle")
    files = [args.bundle or args.option_rom, args.output, args.manifest]
    distinct = [path.resolve() for path in files if path is not None]
    if len(set(distinct)) != len(distinct):
        parser.error("input, ROM output and manifest paths must be distinct")
    try:
        with ZipFile(args.bundle) if args.bundle else nullcontext() as bundle:
            bios = bundle.read(BIOS) if bundle else args.option_rom.read_bytes()
            rom, loader, pcir = layout(bios, HERE / "loader.S")
            report = verify_bundle(bundle, rom, loader, pcir, args.fixtures)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_bytes(rom)
        if args.manifest:
            args.manifest.parent.mkdir(parents=True, exist_ok=True)
            args.manifest.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        print(f"{args.output}: {len(rom)} bytes, SHA-256 {report['rom_sha256']}")
        if "modules" in report:
            print(f"{len(report['modules'])} CGL modules: exact decoded reference and archived ROM verified")
    except (OSError, ValueError, KeyError, BadZipFile) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
