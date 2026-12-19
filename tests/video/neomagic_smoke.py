#!/usr/bin/env python3
#
# 86Box    A hypervisor and IBM PC system emulator that specializes in
#          running old operating systems and software designed for IBM
#          PC systems and compatibles from 1981 through fairly recent
#          system designs based on the PCI bus.
#
#          This file is part of the 86Box distribution.
#
#          Guest-driven regression test for the NeoMagic MagicGraph 128ZV.
#
# Authors: Dizzy O'Malley-Morrison <dizzy@domad.science>
#
#          Copyright 2026 Dizzy O'Malley-Morrison.
#
"""Exercise the experimental NM2093 with a user-supplied ROM and PCI system BIOS."""
import argparse
import configparser
import json
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import tempfile
import time
import zlib


def png_pixel(path, x, y):
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"{path}: not a PNG")
    offset, compressed, width, height = 8, bytearray(), 0, 0
    while offset < len(data):
        size = struct.unpack_from(">I", data, offset)[0]
        kind = data[offset + 4:offset + 8]
        chunk = data[offset + 8:offset + 8 + size]
        offset += size + 12
        if kind == b"IHDR":
            width, height, depth, color, compression, filtering, interlace = struct.unpack(">IIBBBBB", chunk)
            if (depth, color, compression, filtering, interlace) != (8, 2, 0, 0, 0):
                raise ValueError(f"{path}: unsupported PNG format")
        elif kind == b"IDAT":
            compressed.extend(chunk)
        elif kind == b"IEND":
            break
    if not (0 <= x < width and 0 <= y < height):
        raise ValueError(f"{path}: pixel outside {width}x{height}")
    raw = zlib.decompress(compressed)
    stride = width * 3
    previous = bytearray(stride)
    for row in range(y + 1):
        start = row * (stride + 1)
        filter_type = raw[start]
        current = bytearray(raw[start + 1:start + 1 + stride])
        for i in range(stride):
            left = current[i - 3] if i >= 3 else 0
            above = previous[i]
            upper_left = previous[i - 3] if i >= 3 else 0
            if filter_type == 1:
                predictor = left
            elif filter_type == 2:
                predictor = above
            elif filter_type == 3:
                predictor = (left + above) // 2
            elif filter_type == 4:
                p = left + above - upper_left
                distances = (abs(p - left), abs(p - above), abs(p - upper_left))
                predictor = (left, above, upper_left)[distances.index(min(distances))]
            elif filter_type == 0:
                predictor = 0
            else:
                raise ValueError(f"{path}: unsupported PNG filter {filter_type}")
            current[i] = (current[i] + predictor) & 0xff
        previous = current
    return tuple(previous[x * 3:x * 3 + 3])


def wait_for_emulator_exit(process, log):
    try:
        returncode = process.wait(timeout=10)
    except subprocess.TimeoutExpired as exc:
        raise RuntimeError("Emulator did not exit after quit") from exc
    if returncode:
        log.flush()
        log.seek(0)
        raise RuntimeError(f"Emulator exited with status {returncode}:\n{log.read()}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--emulator", type=Path, required=True, help="Automation-enabled 86Box")
    parser.add_argument("--system-roms", type=Path, required=True, help="86Box ROM root including zappa")
    parser.add_argument("--video-rom", type=Path, required=True, help="NM2093 option ROM")
    parser.add_argument("--video-bios", choices=("380d", "cfm31"), default="380d",
                        help="VBIOS selection and filename (default: 380d)")
    parser.add_argument("--other-video-rom", type=Path, help="Install the other VBIOS as well")
    parser.add_argument("--default-video-bios", action="store_true",
                        help="Leave VBIOS unconfigured to test automatic selection")
    parser.add_argument("--work-dir", type=Path, help="Parent for small temporary test files")
    parser.add_argument("--panel", type=int, choices=range(8),
                        help="Panel ID strap to configure (default: leave unconfigured, ID 6)")
    parser.add_argument("--invalid-blit", choices=("control", "bounds", "windows-bounds", "source-bounds", "reverse-underflow",
        "pattern-bounds", "pattern-overlap", "pattern-pitch",
                                                   "extent-linear-bounds", "extent-linear-variant",
                                                   "linear-mono-source-bounds", "linear-mono-dest-bounds",
                                                   "linear-mono-overlap", "linear-mono-pitch",
                                                   "ddraw-unaligned", "ddraw-bounds", "ddraw-pitch-zero",
                                                   "ddraw8-bounds", "ddraw8-pitch-zero", "ddraw8-zero",
                                                   "ddraw-copy-overlap", "ddraw-copy-overlap-pitches", "ddraw-copy-source-bounds",
                                                   "ddraw-copy-dest-bounds", "ddraw-copy-invert-dest-bounds", "ddraw-copy-pitch",
                                                   "ddraw-copy-source-unaligned", "ddraw-copy-dest-unaligned",
                                                   "ddraw-copy-zero", "ddraw-copy8-overlap", "ddraw-copy8-source-bounds",
                                                   "ddraw-copy8-dest-bounds", "ddraw-copy8-pitch", "ddraw-copy8-zero",
                                                   "ddraw-reverse-source-underflow", "ddraw-reverse-dest-underflow",
                                                   "ddraw-reverse-source-bounds", "ddraw-reverse-dest-bounds",
                                                   "ddraw-reverse-pitch", "ddraw-reverse-unaligned",
                                                   "ddraw-reverse-half-y", "ddraw-reverse-xdec-underflow",
                                                   "ddraw-key-missing", "ddraw-key-missing16",
                                                   "ddraw-key-mismatch", "ddraw-key-offset",
                                                   "ddraw-key-overlap", "ddraw-key-source-bounds",
                                                   "ddraw-key-dest-bounds", "ddraw-key-pitch", "ddraw-key-zero", "ddraw-key-depth",
                                                   "ddraw-transfer-pitch-zero", "ddraw-transfer-pitch-short",
                                                   "ddraw-transfer-bounds", "ddraw-transfer-source",
                                                   "ddraw-transfer-zero-width", "ddraw-transfer-zero-height",
                                                   "ddraw-transfer-byte", "ddraw-transfer-width",
                                                   "ddraw-transfer-interrupt", "ddraw-transfer-depth",
                                                   "ddraw-transfer16-pitch-short", "ddraw-transfer16-bounds",
                                                   "ddraw-transfer16-stream-large", "ddraw-transfer16-odd-rows",
                                                   "ddraw-transfer8-odd-rows",
                                                   "ddraw-transfer-key-missing", "ddraw-transfer-key-mismatch",
                                                   "win-copy-underflow", "win-copy-bounds",
                                                   "win-copy-source-underflow", "win-copy-source-bounds",
                                                   "win-multi-underflow",
                                                   "win-forward-source-bounds", "win-forward-bounds",
                                                   "transfer-bounds", "transfer-zero", "transfer-source",
                                                   "transfer-byte", "transfer-width", "transfer-interrupt",
                                                   "mono-bounds", "mono-size", "mono-zero-width", "mono-zero-height",
                                                   "mono-bit-offset",
                                                   "mono-width", "mono-interrupt",
                                                   "vram8-source-bounds", "vram8-dest-bounds", "vram8-overlap",
                                                   "vramtrans-source-bounds",
                                                   "vramtrans-offset7-source-bounds",
                                                   "vramtrans-large-source-bounds",
                                                   "vramtrans-dest-bounds", "vramtrans-overlap",
                                                   "vramcopy-source-bounds",
                                                   "vramcopy-32-source-bounds",
                                                   "vramcopy-dest-bounds", "vramcopy-overlap",
                                                   "vram20-source-bounds",
                                                   "vram20-shift-source-bounds", "vram20-dest-bounds",
                                                   "vram31-source-bounds", "vram31-dest-bounds", "vram31-overlap",
                                                   "vram-source-bounds", "vram-dest-bounds", "vram-overlap",
                                                   "vram32-source-bounds", "vram32-dest-bounds", "vram32-overlap",
                                                   "vram32-compact-source-bounds", "vram32-compact-overlap",
                                                   "vram32-zero-source-bounds", "vram32-zero-overlap"), default="control",
                        help="Invalid command to test after the successful fills")
    args = parser.parse_args()
    rom = args.video_rom.read_bytes()
    if len(rom) != 0xa000 or rom[:2] != b"\x55\xaa":
        raise ValueError("Expected the supplied 40 KiB NM2093 option ROM")

    with tempfile.TemporaryDirectory(prefix="neomagic-smoke-", dir=args.work_dir) as temporary:
        root = Path(temporary)
        video_dir = root / "roms/video/neomagic"
        video_dir.mkdir(parents=True)
        shutil.copyfile(args.video_rom, video_dir / f"{args.video_bios}.rom")
        if args.other_video_rom:
            other_bios = "cfm31" if args.video_bios == "380d" else "380d"
            shutil.copyfile(args.other_video_rom, video_dir / f"{other_bios}.rom")
        boot = root / "vga.img"
        subprocess.run(["nasm", "-f", "bin", str(Path(__file__).with_name("neomagic_vga_boot.asm")),
                        "-o", str(boot)], check=True)
        with boot.open("ab") as image:
            image.truncate(1440 * 1024)
        (root / "86box.cfg").write_text("""[General]
confirm_exit = 0
vid_renderer = qt_software
[Machine]
machine = zappa
cpu_family = pentium_p54c
cpu_multi = 2
cpu_speed = 133333333
cpu_use_dynarec = 1
fpu_type = internal
mem_size = 32768
[Video]
gfxcard = neomagic_nm2093
[Floppy and CD-ROM drives]
fdd_01_type = 35_2hd
fdd_01_fn = vga.img
fdd_02_type = none
""")
        if not args.default_video_bios or args.panel is not None:
            with (root / "86box.cfg").open("a") as config:
                config.write("\n[NeoMagic MagicGraph 128ZV #1]\n")
                if not args.default_video_bios:
                    config.write(f"bios = {args.video_bios}\n")
                if args.panel is not None:
                    config.write(f"panel = {args.panel}\n")
        endpoint = root / "control.sock"
        command = [str(args.emulator.resolve()), "-N", "-P", str(root),
                   "-O", str(root / "global.cfg"), "-R", str(root / "roms"),
                   "-R", str(args.system_roms.resolve()), "--automation", f"unix:{endpoint}",
                   "--automation-hold"]
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", SDL_AUDIODRIVER="dummy")
        with (root / "emulator.log").open("w+") as log:
            process = subprocess.Popen(command, env=env, stdout=log, stderr=subprocess.STDOUT)
            client = None
            try:
                deadline = time.monotonic() + 30
                while not endpoint.exists() and process.poll() is None and time.monotonic() < deadline:
                    time.sleep(0.1)
                if not endpoint.exists():
                    log.flush()
                    log.seek(0)
                    raise RuntimeError(f"Emulator did not start automation:\n{log.read()}")
                client = socket.socket(socket.AF_UNIX)
                client.settimeout(120)
                client.connect(str(endpoint))
                stream = client.makefile("rwb", buffering=0)

                def request(line):
                    stream.write((line + "\n").encode())
                    result = json.loads(stream.readline())
                    if not result.get("ok"):
                        raise RuntimeError(f"{line}: {result}")
                    return result

                request("step 3000")
                status = request("status")
                assert status["bios_mode"] == 3 and status["frames"] > 0, status
                text = request("text")
                assert text["cols"] == 80 and text["rows"] >= 25, text
                assert b"AMIBIOS" in bytes.fromhex("".join(text["chars"])), text
                assert request("memr 0x40 4")["data"][4:] == "00c0"

                def wait_stage(stage):
                    result = request(f"wait mem 20000 0x500 {stage:02x}")
                    if not result["matched"]:
                        raise AssertionError((stage, result, request("status"), request("info")))

                def image_pixel(label):
                    path = root / f"{label}.png"
                    shot = request(f"screenshot {path}")
                    return shot, png_pixel(path, shot["w"] // 2, shot["h"] // 2)

                prompt = request("wait text 20000 Press <F1> for Setup")
                assert prompt["matched"], prompt
                request("step 1000")
                request("key down 0x01")
                request("step 100")
                request("key up 0x01")
                wait_stage(1)
                assert request("memr 0xb8000 2")["data"] == "411e"
                text = request("text")
                assert bytes.fromhex(text["chars"][0])[0] == ord("A")
                video_control = int(request("memr 0x489 1")["data"], 16)
                assert not video_control & 2, f"POST chose a monochrome monitor: {video_control:02x}"
                request(f"memw 0x489 {video_control | 2:02x}")
                request("memw 0x501 01")
                wait_stage(5)

                def dac_color(index):
                    request(f"iow 0x3c7 1 {index}")
                    return tuple(request("ior 0x3c9 1")["values"][0] for _ in range(3))

                gray = dac_color(2)
                assert gray[0] == gray[1] == gray[2] and gray[0] != 0, gray
                request(f"memw 0x489 {video_control & ~2:02x}")
                request("memw 0x501 05")
                wait_stage(6)
                color = dac_color(2)
                assert color == (0, 0x2a, 0), color
                request("memw 0x501 06")
                wait_stage(2)
                request("step 200")
                shot, pixel = image_pixel("planar")
                assert (shot["w"], shot["h"]) == (640, 480), shot
                assert pixel == (0, 255, 0), pixel
                for plane, expected in ((0, "00"), (1, "ff"), (2, "00"), (3, "00")):
                    request(f"iow 0x3ce 2 {(plane << 8) | 4}")
                    assert request("memr 0xa0000 1")["data"] == expected
                    assert request("memr 0xa7fff 1")["data"] == expected
                request("memw 0x501 02")
                wait_stage(3)
                request("step 200")
                shot, pixel = image_pixel("chain4")
                assert (shot["w"], shot["h"]) == (640, 400), shot
                assert pixel == (255, 0, 0), pixel
                assert request("memr 0xa0000 4")["data"] == "01020304"
                assert request("memr 0xaf9ff 1")["data"] == "01"
                # NM2093 (380D): in unchained mode, odd/even reads ignore A0
                # when loading all four latches, independent of read mode.
                request("iow 0x3c4 2 0x0604")
                request("iow 0x3ce 2 0x0506")
                for plane in range(4):
                    request(f"iow 0x3c4 2 {(0x100 << plane) | 2}")
                    request(f"memw 0xa0000 1{plane}2{plane}")
                request("iow 0x3c4 2 0x0f02")
                for mode in (0x41, 0x49, 0x51, 0x59):
                    request("memw 0xa0010 ffff")
                    request(f"iow 0x3ce 2 {(mode << 8) | 5}")
                    for offset in range(2):
                        request(f"memr {0xa0000 + offset} 1")
                        request(f"memw {0xa0010 + offset} 00")
                    request("iow 0x3ce 2 0x4005")
                    for plane in range(4):
                        request(f"iow 0x3ce 2 {(plane << 8) | 4}")
                        actual = request("memr 0xa0010 2")["data"]
                        expected = f"1{plane}1{plane}" if mode & 0x10 else f"1{plane}2{plane}"
                        assert actual == expected, (mode, plane, actual, expected)
                # The 380D advances the visible DAC index after green,
                # including wraparound, without skipping the blue component.
                request("iow 0x3c8 1 254")
                for component in range(1, 7):
                    request(f"iow 0x3c9 1 {component}")
                    assert request("ior 0x3c8 1")["values"][0] == (254 + component // 3) % 256
                request("iow 0x3c7 1 254")
                for component, index in enumerate((255, 0, 0, 0, 1, 1), 1):
                    assert request("ior 0x3c9 1")["values"][0] == component
                    assert request("ior 0x3c8 1")["values"][0] == index

                # A wide read leaves the first aligned part's latches.
                # Read mode 1 shares the compare result within each part.
                request("iow 0x3ce 2 0x0004")
                request("iow 0x3ce 2 0x0002")
                request("iow 0x3ce 2 0x0f07")
                request("memw 0xa0000 0001020304050607")
                for mode, offset, width, data, latch in (
                    (0x41, 1, 2, "0102", "03"),
                    (0x41, 3, 2, "0304", "03"),
                    (0x41, 1, 4, "01020304", "03"),
                    (0x49, 1, 4, "fcfcfcfb", "03"),
                    (0x49, 3, 4, "fcf8f8f8", "03"),
                    (0x59, 1, 4, "fdfdfdfb", "02"),
                ):
                    request(f"iow 0x3ce 2 {(mode << 8) | 5}")
                    actual = request(f"memr {0xa0000 + offset} {width} {width}")["data"]
                    assert actual == data, (mode, offset, width, actual, data)
                    request("memw 0xa0010 00")
                    request("iow 0x3ce 2 0x4005")
                    assert request("memr 0xa0010 1")["data"] == latch
                request("memw 0x501 03")
                wait_stage(4)
                assert request("status")["bios_mode"] == 3
                request("memw 0x501 04")
                wait_stage(7)
                assert request("memr 0x510 2")["data"] == "4f00"
                vbe = bytes.fromhex(request("memr 0x600 32")["data"])
                assert struct.unpack_from("<HH", vbe, 4) == (64, 64)
                assert struct.unpack_from("<HH", vbe, 18) == (640, 480)
                assert vbe[25] == 8
                request("memw 0x501 07")
                wait_stage(8)
                assert request("memr 0x512 2")["data"] == "4f00"
                request("memw 0x501 08")
                wait_stage(9)
                request("step 200")
                path = root / "vbe101.png"
                shot = request(f"screenshot {path}")
                assert (shot["w"], shot["h"]) == (640, 480), shot
                for x, y, expected in ((320, 100, (255, 0, 0)),
                                       (255, 102, (255, 0, 0)),
                                       (256, 102, (0, 255, 0)),
                                       (320, 110, (0, 255, 0)),
                                       (320, 210, (0, 0, 255)),
                                       (320, 315, (255, 255, 255)),
                                       (320, 430, (255, 255, 0))):
                    pixel = png_pixel(path, x, y)
                    assert pixel == expected, (x, y, pixel, expected)
                request("iow 0x3c4 2 0x2101")
                request("step 200")
                _, pixel = image_pixel("vbe101-blank")
                assert pixel == (0, 0, 0), pixel
                request("iow 0x3c4 2 0x0101")
                request("step 200")
                _, pixel = image_pixel("vbe101-unblank")
                assert pixel == (0, 0, 255), pixel
                request("iow 0x3ce 2 0x2609")
                request("iow 0x3ce 1 0x15")
                assert request("memr 0x514 2")["data"] == "4f00"
                assert request("ior 0x3cf 1")["values"] == [4]
                assert request("memr 0xa0000 1")["data"] == "02"
                request("iow 0x3ce 1 0x90")
                depth = request("ior 0x3cf 1")["values"][0]
                assert depth & 7 == 1, depth
                request(f"iow 0x3ce 2 {(depth & ~7) << 8 | 0x90}")
                request("step 200")
                _, pixel = image_pixel("vbe101-depth-off")
                assert pixel != (0, 0, 255), pixel
                request(f"iow 0x3ce 2 {depth << 8 | 0x90}")
                request("step 200")
                _, pixel = image_pixel("vbe101-depth-restored")
                assert pixel == (0, 0, 255), pixel

                def frames_per_second():
                    start = request("status")["frames"]
                    return request("step 1000")["frames"] - start

                # VCLK0: clearing the post divider doubles the refresh rate.
                assert request("ior 0x3cc 1")["values"][0] & 0x0c == 0
                request("iow 0x3ce 1 0x98")
                numerator = request("ior 0x3cf 1")["values"][0]
                assert numerator & 0x80, numerator
                rate = frames_per_second()
                assert 58 <= rate <= 62, rate
                request(f"iow 0x3ce 2 {(numerator & 0x7f) << 8 | 0x98}")
                rate = frames_per_second()
                assert 117 <= rate <= 123, rate
                request(f"iow 0x3ce 2 {numerator << 8 | 0x98}")
                request("iow 0x3ce 2 0x0015")
                request("memw 0xa0000 11")
                request("memw 0xa4000 33")
                request("iow 0x3ce 2 0x0415")
                request("memw 0xa0000 22")
                request("iow 0x3ce 2 0x0015")
                assert request("memr 0xa0000 1")["data"] == "11"
                request("iow 0x3ce 2 0x0115")
                assert request("memr 0xa0000 1")["data"] == "33"
                request("iow 0x3ce 2 0x0415")
                assert request("memr 0xa0000 1")["data"] == "22"
                request("iow 0x3ce 2 0x4715")
                request("memw 0xa3fff 7e")
                assert request("memr 0xa3fff 2")["data"] == "7eff"
                request("iow 0x3ce 2 0x4815")
                assert request("memr 0xa0000 1")["data"] == "ff"
                request("iow 0x3ce 2 0x0015")
                request("memw 0x501 09")
                wait_stage(10)

                request("iow 0x3ce 1 0x09")
                gr_lock = request("ior 0x3cf 1")["values"][0]
                crtc_index = request("ior 0x3d4 1")["values"][0]
                request("iow 0x3ce 2 0x2609")
                request("iow 0x3d4 1 0x1a")
                chip_id = request("ior 0x3d5 1")["values"][0]
                assert chip_id == 0x43, chip_id
                request(f"iow 0x3d4 1 {crtc_index}")
                request(f"iow 0x3ce 2 {(gr_lock << 8) | 9}")

                def bios_video(ax, bx=0, cx=0, dx=0):
                    request(f"memw 0x520 {struct.pack('<HHHH', ax, bx, cx, dx).hex()}")
                    request("memw 0x502 01")
                    result = request("wait mem 20000 0x502 00")
                    assert result["matched"], (ax, bx, cx, dx, result)
                    return struct.unpack("<HHHH", bytes.fromhex(request("memr 0x528 8")["data"]))

                request("memw 0x600 " + "00" * 256)
                assert bios_video(0x4f00)[0] == 0x004f
                controller = bytes.fromhex(request("memr 0x600 256")["data"])
                assert controller[:4] == b"VESA", controller[:4]
                offset, segment = struct.unpack_from("<HH", controller, 14)
                mode_list = segment * 16 + offset
                modes = []
                for index in range(256):
                    address = mode_list + index * 2
                    mode = int.from_bytes(bytes.fromhex(request(f"memr {address:#x} 2")["data"]),
                                          "little")
                    if mode == 0xffff:
                        break
                    modes.append(mode)
                else:
                    raise AssertionError("Unterminated VBE mode list")
                high_color_modes = {
                    0x110: (640, 480, 15, 0x12, (0x7c00, 0x03e0, 0x001f)),
                    0x111: (640, 480, 16, 0x13, (0xf800, 0x07e0, 0x001f)),
                    0x112: (640, 480, 24, 0x14, (0xff0000, 0x00ff00, 0x0000ff)),
                    0x113: (800, 600, 15, 0x12, (0x7c00, 0x03e0, 0x001f)),
                    0x114: (800, 600, 16, 0x13, (0xf800, 0x07e0, 0x001f)),
                }
                for mode, (width, height, bpp, _, _) in high_color_modes.items():
                    assert mode in modes, (mode, modes)
                    request("memw 0x600 " + "00" * 256)
                    result = bios_video(0x4f01, cx=mode)
                    info = bytes.fromhex(request("memr 0x600 64")["data"])
                    assert result[0] == 0x004f, (mode, result)
                    attributes = struct.unpack_from("<H", info)[0]
                    granularity, window_size, window_segment = struct.unpack_from("<HHH", info, 4)
                    assert attributes & 0x11 == 0x11 and info[2] & 5 == 5, (mode, info.hex())
                    assert (granularity, window_size, window_segment) == (64, 64, 0xa000), (mode, info.hex())
                    pitch, x, y = struct.unpack_from("<HHH", info, 16)
                    assert (pitch, x, y, info[25]) == (width * ((bpp + 7) // 8), width, height, bpp), (mode, info.hex())
                    masks = {
                        15: (5, 10, 5, 5, 5, 0),
                        16: (5, 11, 6, 5, 5, 0),
                        24: (8, 16, 8, 8, 8, 0),
                    }[bpp]
                    assert info[27] == 6 and tuple(info[31:37]) == masks, (mode, info.hex())

                assert bios_video(0x4f07, cx=0, dx=100)[0] == 0x004f
                request("step 200")
                _, pixel = image_pixel("vbe101-panned")
                assert pixel == (255, 255, 255), pixel
                assert bios_video(0x4f07, cx=0, dx=0)[0] == 0x004f
                request("step 200")
                _, pixel = image_pixel("vbe101-pan-reset")
                assert pixel == (0, 0, 255), pixel
                result = bios_video(0x4f06, cx=800)
                assert result[0] == 0x004f and result[1] == 800, result
                request("step 200")
                path = root / "vbe101-pitch.png"
                request(f"screenshot {path}")
                pixel = png_pixel(path, 320, 200)
                assert pixel == (0, 0, 255), pixel
                result = bios_video(0x4f06, cx=640)
                assert result[0] == 0x004f and result[1] == 640, result
                offset = 640 * (410 + 240) + 320
                request(f"iow 0x3ce 2 {((offset // 0x4000) << 8) | 0x15}")
                request(f"memw {0xa0000 + offset % 0x4000:#x} {'02' * 64}")
                assert bios_video(0x4f07, cx=0, dx=410)[0] == 0x004f
                request("iow 0x3ce 2 0x2609")
                request("iow 0x3ce 1 0x0e")
                assert request("ior 0x3cf 1")["values"][0] & 0x0f == 1
                request("step 200")
                _, pixel = image_pixel("vbe101-extended-start")
                assert pixel == (0, 255, 0), pixel
                assert bios_video(0x4f07, cx=0, dx=0)[0] == 0x004f
                result = bios_video(0x4f06, cx=2048)
                assert result[0] == 0x004f and result[1] == 2048, result
                request("iow 0x3ce 2 0x2609")
                request("iow 0x3ce 1 0x0f")
                assert request("ior 0x3cf 1")["values"][0] & 3 == 1
                for y, color in ((200, 1), (201, 2)):
                    offset = 2048 * y + 320
                    request(f"iow 0x3ce 2 {((offset // 0x4000) << 8) | 0x15}")
                    request(f"memw {0xa0000 + offset % 0x4000:#x} {f'{color:02x}' * 64}")
                request("step 200")
                path = root / "vbe101-extended-pitch.png"
                request(f"screenshot {path}")
                for y, expected in ((200, (255, 0, 0)), (201, (0, 255, 0))):
                    pixel = png_pixel(path, 320, y)
                    assert pixel == expected, (y, pixel, expected)
                assert bios_video(0x4f02, bx=0x103)[0] == 0x004f
                request("iow 0x3ce 2 0x2609")
                request("iow 0x3c8 1 1")
                for component in (63, 0, 0, 0, 63, 0, 0, 0, 63):
                    request(f"iow 0x3c9 1 {component}")
                for x, y, color in ((400, 100, 1), (400, 300, 2), (400, 500, 3)):
                    offset = 800 * y + x
                    request(f"iow 0x3ce 2 {((offset // 0x4000) << 8) | 0x15}")
                    request(f"memw {0xa0000 + offset % 0x4000:#x} {f'{color:02x}' * 64}")
                request("step 200")
                path = root / "vbe103.png"
                shot = request(f"screenshot {path}")
                assert (shot["w"], shot["h"]) == (800, 600), shot
                for y, expected in ((100, (255, 0, 0)), (300, (0, 255, 0)), (500, (0, 0, 255))):
                    pixel = png_pixel(path, 400, y)
                    assert pixel == expected, (y, pixel, expected)

                result = bios_video(0x4f06, cx=1600)
                assert result[0] == 0x004f and result[1] == 1600, result
                request("iow 0x3ce 2 0x2609")
                for depth, words in ((0x12, (0x7c00, 0x03e0, 0x001f)),
                                     (0x13, (0xf800, 0x07e0, 0x001f))):
                    request(f"iow 0x3ce 2 {(depth << 8) | 0x90}")
                    for y, word in zip((100, 200, 201, 300, 500),
                                       (words[0], words[0], words[1], words[1], words[2])):
                        offset = 1600 * y + 400 * 2
                        request(f"iow 0x3ce 2 {((offset // 0x4000) << 8) | 0x15}")
                        request(f"memw {0xa0000 + offset % 0x4000:#x} "
                                f"{struct.pack('<H', word).hex() * 64}")
                    request("step 200")
                    path = root / f"rgb{depth:02x}.png"
                    shot = request(f"screenshot {path}")
                    assert (shot["w"], shot["h"]) == (800, 600), shot
                    for y, expected in ((100, (255, 0, 0)), (200, (255, 0, 0)),
                                        (201, (0, 255, 0)), (300, (0, 255, 0)),
                                        (500, (0, 0, 255))):
                        pixel = png_pixel(path, 400, y)
                        assert pixel == expected, (depth, y, pixel, expected)
                    request("iow 0x3c4 2 0x2101")
                    request("step 200")
                    _, pixel = image_pixel(f"rgb{depth:02x}-blank")
                    assert pixel == (0, 0, 0), (depth, pixel)
                    request("iow 0x3c4 2 0x0101")
                    request("step 200")
                    _, pixel = image_pixel(f"rgb{depth:02x}-unblank")
                    assert pixel == (0, 255, 0), (depth, pixel)
                for mode, (width, height, bpp, depth, words) in high_color_modes.items():
                    result = bios_video(0x4f02, bx=mode)
                    assert result[0] == 0x004f, (mode, result)
                    current_mode = bios_video(0x4f03)
                    assert current_mode[0] == 0x004f and current_mode[1] & 0x1ff == mode, (mode, current_mode)
                    request("iow 0x3ce 2 0x2609")
                    request("iow 0x3ce 1 0x90")
                    actual_depth = request("ior 0x3cf 1")["values"][0]
                    assert actual_depth & 7 == depth & 7, (mode, actual_depth)
                    rows = (100, 200, 201, 300, height - 100)
                    colors = (words[0], words[0], words[1], words[1], words[2])
                    bytes_per_pixel = (bpp + 7) // 8
                    for y, word in zip(rows, colors):
                        offset = width * bytes_per_pixel * y + (width // 2) * bytes_per_pixel
                        assert bios_video(0x4f05, dx=offset // 0x10000)[0] == 0x004f
                        request(f"memw {0xa0000 + offset % 0x10000:#x} "
                                f"{word.to_bytes(bytes_per_pixel, 'little').hex() * 64}")
                    request("step 200")
                    path = root / f"vbe{mode:03x}.png"
                    shot = request(f"screenshot {path}")
                    assert (shot["w"], shot["h"]) == (width, height), (mode, shot)
                    expected_colors = ((255, 0, 0), (255, 0, 0), (0, 255, 0),
                                       (0, 255, 0), (0, 0, 255))
                    for y, expected in zip(rows, expected_colors):
                        pixel = png_pixel(path, width // 2, y)
                        assert pixel == expected, (mode, y, pixel, expected)
                    if bpp == 24:
                        assert bios_video(0x4f07, cx=0, dx=1)[0] == 0x004f
                        request("step 200")
                        path = root / "vbe112-panned.png"
                        request(f"screenshot {path}")
                        assert png_pixel(path, width // 2, 200) == (0, 255, 0)
                        request("iow 0x3c4 2 0x2101")
                        request("step 200")
                        _, pixel = image_pixel("vbe112-blank")
                        assert pixel == (0, 0, 0), pixel
                        request("iow 0x3c4 2 0x0101")
                        request("step 200")
                        path = root / "vbe112-unblank.png"
                        request(f"screenshot {path}")
                        assert png_pixel(path, width // 2, 200) == (0, 255, 0)
                        assert bios_video(0x4f07, cx=0, dx=0)[0] == 0x004f
                        result = bios_video(0x4f06, cx=672)
                        assert result[0] == 0x004f and result[1] == 2016, result
                        for y, color in ((200, words[0]), (201, words[1])):
                            offset = result[1] * y + (width // 2) * bytes_per_pixel
                            assert bios_video(0x4f05, dx=offset // 0x10000)[0] == 0x004f
                            request(f"memw {0xa0000 + offset % 0x10000:#x} "
                                    f"{color.to_bytes(bytes_per_pixel, 'little').hex() * 64}")
                        request("step 200")
                        path = root / "vbe112-pitch.png"
                        request(f"screenshot {path}")
                        for y, expected in ((200, (255, 0, 0)), (201, (0, 255, 0))):
                            pixel = png_pixel(path, width // 2, y)
                            assert pixel == expected, (y, pixel, expected)
                assert bios_video(3)[0] == 3
                assert request("status")["bios_mode"] == 3

                matches = []
                for slot in range(32):
                    result = request(f"pcir 0 {slot} 0 0 4")
                    if result["data"] == "c8100300":
                        matches.append(slot)
                assert len(matches) == 1, matches
                pci = f"0 {matches[0]} 0"
                assert request(f"pcir {pci} 4 4")["data"][4:8] == "8002"
                assert request(f"pcir {pci} 8 4")["data"] == "02000003"
                assert request(f"pcir {pci} 0x3d 1")["data"] == "01"
                request(f"pciw {pci} 0x3c 0b")
                assert request(f"pcir {pci} 0x3c 2")["data"] == "0b01"
                request(f"pciw {pci} 0x3d ff")
                assert request(f"pcir {pci} 0x3d 1")["data"] == "01"
                request(f"pciw {pci} 0x10 ffffffff")
                assert request(f"pcir {pci} 0x10 4")["data"] == "0800c0ff"
                request(f"pciw {pci} 0x10 000000d0")
                assert request(f"pcir {pci} 0x10 4")["data"] == "080000d0"
                request(f"pciw {pci} 0x30 ffffffff")
                assert request(f"pcir {pci} 0x30 4")["data"] == "0100ffff"
                request(f"pciw {pci} 0x30 010000d1")
                assert request("memr 0xd1000000 16")["data"] == rom[:16].hex()
                assert request("memr 0xd1009fff 2")["data"] == rom[-1:].hex() + "ff"
                request(f"pciw {pci} 0x30 000000d1")
                assert request("memr 0xd1000000 2")["data"] == "ffff"

                def out(port, value):
                    request(f"iow {port} 2 {value}")

                def read_gr(index):
                    request(f"iow 0x3ce 1 {index}")
                    return request("ior 0x3cf 1")["values"][0]

                def read_cr(index):
                    request(f"iow 0x3d4 1 {index}")
                    return request("ior 0x3d5 1")["values"][0]

                out("0x3ce", "0x2609")
                # Panel width in GR20 bits 4:3, as the VBIOS chose it from the
                # panel ID (IBM: CR2E straps; Panasonic: always ID 6).
                panel = 6 if args.panel is None else args.panel
                panel_id = panel if args.video_bios == "380d" else 6
                expected_width = {0: 2, 1: 2, 4: 0, 5: 0}.get(panel_id, 1)
                assert (read_gr(0x20) >> 3) & 3 == expected_width, hex(read_gr(0x20))
                # The straps read on CR2E bits 2:0 with GR17 bit 3 set or clear (380D).
                gr17 = read_gr(0x17)
                for value in (gr17 | 0x08, gr17 & ~0x08 & 0xff):
                    out("0x3ce", f"0x{value:02x}17")
                    assert read_cr(0x2e) & 7 == panel
                out("0x3ce", f"0x{gr17:02x}17")
                # Panel power-down status (CR25 bit 1) follows GR1C bit 3.
                gr1c = read_gr(0x1c)
                out("0x3ce", f"0x{gr1c | 0x08:02x}1c")
                assert read_cr(0x25) & 2
                out("0x3ce", f"0x{gr1c & ~0x08 & 0xff:02x}1c")
                assert not read_cr(0x25) & 2
                out("0x3ce", f"0x{gr1c:02x}1c")

                # DDC: read the start of the EDID through GRa1 (bit 0 SCL,
                # bit 2 SDA, bit 4 SDA drive, bit 5 SCL drive; inputs 1 and 3).
                def ddc(scl, sda):
                    out("0x3ce", f"0x{0x20 | 0x10 | scl | (sda << 2):02x}a1")

                def ddc_sda_in():
                    return (read_gr(0xa1) >> 3) & 1

                def ddc_byte(value):
                    for bit in range(7, -1, -1):
                        ddc(0, (value >> bit) & 1)
                        ddc(1, (value >> bit) & 1)
                    out("0x3ce", "0x20a1")
                    out("0x3ce", "0x21a1")
                    ack = not ddc_sda_in()
                    out("0x3ce", "0x20a1")
                    return ack

                def ddc_read(last):
                    value = 0
                    for _ in range(8):
                        out("0x3ce", "0x20a1")
                        out("0x3ce", "0x21a1")
                        value = (value << 1) | ddc_sda_in()
                    out("0x3ce", "0x20a1")
                    ddc(0, 1 if last else 0)
                    ddc(1, 1 if last else 0)
                    ddc(0, 1 if last else 0)
                    return value

                ddc(1, 1)
                ddc(1, 0)
                assert ddc_byte(0xa0)
                assert ddc_byte(0x00)
                ddc(0, 1)
                ddc(1, 1)
                ddc(1, 0)
                assert ddc_byte(0xa1)
                header = bytes(ddc_read(i == 7) for i in range(8))
                ddc(0, 0)
                ddc(1, 0)
                ddc(1, 1)
                assert header == bytes.fromhex("00ffffffffffff00"), header.hex()

                out("0x3ce", "0x5a20")
                assert read_gr(0x20) == 0x5a
                out("0x3ce", "0x0009")
                out("0x3ce", "0xa520")
                assert read_gr(0x20) == 0xff
                out("0x3ce", "0x2609")
                assert read_gr(0x20) == 0x5a
                out("0x3ce", "0x35a1")
                clock = read_gr(0xa1)
                # Idle DDC lines read high on bits 1 and 3, as on the 380D (3fh).
                assert clock & 0x7f == 0x3f
                assert read_gr(0xa1) == clock
                out("0x3ce", "0xb5a1")
                assert read_gr(0xa1) == clock
                out("0x3ce", "0x0009")
                assert read_gr(0xa1) == 0xff
                out("0x3ce", "0x2609")
                request("memw 0x502 02")
                result = request("wait mem 5000 0x502 00")
                assert result["matched"], result
                transitions = int.from_bytes(bytes.fromhex(request("memr 0x530 2")["data"]), "little")
                cycles = int.from_bytes(bytes.fromhex(request("memr 0x534 4")["data"]), "little")
                expected = cycles * 65536 / 133333333
                assert abs(transitions - expected) <= 4, (transitions, cycles, expected)
                assert read_gr(0xa1) & 0x7f == 0x3f
                out("0x3ce", "0x0500")
                out("0x3ce", "0x6090")
                assert read_gr(0x00) == 0x05
                assert read_gr(0x90) == 0x60
                misc = request("ior 0x3cc 1")["values"][0]
                request(f"iow 0x3c2 1 {misc & ~1}")
                request("iow 0x3b4 1 14")
                assert request("ior 0x3b4 1")["values"] == [14]
                request("iow 0x3b4 1 0x1a")
                assert request("ior 0x3b5 1")["values"] == [0x43]
                request("iow 0x3b4 1 14")
                request(f"pciw {pci} 4 02")
                assert request("ior 0x3ce 1")["values"] == [0xff]
                assert request("ior 0x3b4 1")["values"] == [0xff]
                request(f"pciw {pci} 4 03")
                assert request("ior 0x3b4 1")["values"] == [14]
                request(f"iow 0x3c2 1 {misc | 1}")
                request("iow 0x3d4 1 14")
                assert request("ior 0x3d4 1")["values"] == [14]
                request(f"pciw {pci} 4 02")
                assert request("ior 0x3d4 1")["values"] == [0xff]
                request(f"pciw {pci} 4 03")
                assert request("ior 0x3d4 1")["values"] == [14]

                out("0x3c4", "0x0f02")
                out("0x3c4", "0x0e04")
                out("0x3ce", "0x0005")
                out("0x3ce", "0xff08")
                out("0x3ce", "0x8011")
                for offset, value in ((0, "12"), (0x110000, "34"), (0x11ffff, "56"),
                                      (0x120000, "78")):
                    request(f"memw {0xd0000000 + offset:#x} {value}")
                for offset, value in ((0, "12"), (0x110000, "34"), (0x11ffff, "56"),
                                      (0x120000, "ff")):
                    assert request(f"memr {0xd0000000 + offset:#x} 1")["data"] == value
                request("memw 0xd011ffff aabb 2")
                assert request("memr 0xd011ffff 2")["data"] == "aaff"
                out("0x3ce", "0x0011")
                assert request("memr 0xd0000000 1")["data"] == "ff"
                out("0x3ce", "0x8011")
                assert request("memr 0xd0000000 1")["data"] == "12"
                request(f"pciw {pci} 4 01")
                assert request("memr 0xd0000000 1")["data"] == "ff"
                request(f"pciw {pci} 4 03")
                assert request("memr 0xd0000000 1")["data"] == "12"
                # Colour monitor sense: the VBIOS greys need bit 4 set.
                for rgb, expected in (((0x21, 0x21, 0x21), 0x10),
                                      ((0x10, 0x21, 0x10), 0x10),
                                      ((0x29, 0x29, 0x29), 0x10),
                                      ((0x2a, 0x00, 0x00), 0),
                                      ((0x00, 0x2a, 0x00), 0),
                                      ((0x00, 0x00, 0x2a), 0)):
                    request("iow 0x3c8 1 0")
                    for component in rgb:
                        request(f"iow 0x3c9 1 {component}")
                    assert request("ior 0x3c2 1")["values"][0] & 0x10 == expected

                assert bios_video(0x4f02, bx=0x114)[0] == 0x004f
                request(f"pciw {pci} 0x10 000000d0")
                out("0x3ce", "0x2609")
                out("0x3ce", "0x8011")
                mmio = 0xd0200000
                assert request(f"memr {mmio:#x} 1")["data"] == "ff"
                out("0x3ce", "0xc011")
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                request(f"pciw {pci} 4 01")
                assert request(f"memr {mmio:#x} 1")["data"] == "ff"
                request(f"pciw {pci} 4 03")
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0

                def mmio_write(offset, value, width):
                    request(f"memw {mmio + offset:#x} {value.to_bytes(width, 'little').hex()} {width}")

                cursor_addr = 0x110000
                cursor = bytearray(1024)
                cursor[0] = 0x30
                cursor[8] = 0x60
                request(f"memw {0xd0000000 + cursor_addr:#x} {cursor.hex()}")
                cursor_pos = ((cursor_addr >> 10) & 0x0f) << 8 | ((cursor_addr >> 14) & 0xff)
                mmio_write(0x114, cursor_pos, 4)
                mmio_write(0x10c, 0x0c0b0a, 4)
                mmio_write(0x110, 0x030201, 4)
                mmio_write(0x104, 40, 4)
                mmio_write(0x108, 40, 4)
                for width in (1, 2, 4):
                    assert request(f"memr {mmio + 0x100:#x} 24 {width}")["data"] == "00" * 24
                request("step 100")
                path = root / "cursor-before.png"
                request(f"screenshot {path}")
                before = [png_pixel(path, 40 + x, 40) for x in range(4)]
                mmio_write(0x100, 1, 4)
                assert read_gr(0x82) == 1
                assert request(f"memr {mmio + 0x100:#x} 24 4")["data"] == "00" * 24
                request("step 100")
                path = root / "cursor-visible.png"
                request(f"screenshot {path}")
                assert png_pixel(path, 40, 40) == before[0]
                assert png_pixel(path, 41, 40) == (1, 2, 3)
                assert png_pixel(path, 42, 40) == (10, 11, 12)
                assert png_pixel(path, 43, 40) == tuple(255 - c for c in before[3])
                mmio_write(0x104, 100, 4)
                request("step 100")
                path = root / "cursor-moved.png"
                request(f"screenshot {path}")
                assert [png_pixel(path, 40 + x, 40) for x in range(4)] == before
                assert png_pixel(path, 101, 40) == (1, 2, 3)
                request(f"memw {0xd0000000 + cursor_addr + 8:#x} 20")
                request("step 100")
                path = root / "cursor-updated.png"
                request(f"screenshot {path}")
                assert png_pixel(path, 101, 40) != (1, 2, 3)
                assert png_pixel(path, 102, 40) == (10, 11, 12)
                request(f"memw {0xd0000000 + cursor_addr:#x} 00")
                request(f"memw {0xd0000000 + cursor_addr + 8:#x} 80")
                mmio_write(0x104, 799, 4)
                mmio_write(0x108, 599, 4)
                request("step 100")
                path = root / "cursor-edge.png"
                request(f"screenshot {path}")
                assert png_pixel(path, 799, 599) == (1, 2, 3)
                out("0x3ce", "0x0082")
                assert request(f"memr {mmio + 0x100:#x} 1")["data"] == "00"
                request("step 100")
                path = root / "cursor-hidden.png"
                request(f"screenshot {path}")
                assert png_pixel(path, 799, 599) != (1, 2, 3)

                # GR70-79 position and colour the cursor like MMIO 104h-112h.
                request(f"memw {0xd0000000 + cursor_addr:#x} {cursor.hex()}")
                mmio_write(0x10c, 0, 4)
                mmio_write(0x110, 0, 4)
                for index, value in enumerate((0x28, 0x01, 0x03, 0x01, 10, 11, 12, 1, 2, 3), 0x70):
                    out("0x3ce", f"{(value << 8) | index:#06x}")
                out("0x3ce", "0x0182")
                request("step 100")
                path = root / "cursor-vga.png"
                request(f"screenshot {path}")
                assert png_pixel(path, 297, 259) == (1, 2, 3)
                assert png_pixel(path, 298, 259) == (10, 11, 12)
                out("0x3ce", "0x0082")

                for mode in (0x101, 0x112):
                    assert bios_video(0x4f02, bx=mode)[0] == 0x004f
                    request(f"pciw {pci} 0x10 000000d0")
                    out("0x3ce", "0x2609")
                    out("0x3ce", "0xc011")
                    request(f"memw {0xd0000000 + cursor_addr:#x} {cursor.hex()}")
                    mmio_write(0x114, cursor_pos, 4)
                    mmio_write(0x104, 40, 4)
                    mmio_write(0x108, 40, 4)
                    mmio_write(0x100, 1, 4)
                    request("step 100")
                    path = root / f"cursor-mode-{mode:x}.png"
                    request(f"screenshot {path}")
                    assert png_pixel(path, 41, 40) == (1, 2, 3)
                    assert png_pixel(path, 42, 40) == (10, 11, 12)
                    mmio_write(0x100, 0, 4)

                def overlay_reg(index, value):
                    out("0x3ce", f"0x{value:02x}{index:02x}")

                def overlay_source(address):
                    words = address >> 1
                    for index, value in ((0xb7, words >> 16), (0xb8, (words >> 8) & 255),
                                         (0xb9, words & 255)):
                        overlay_reg(index, value)

                def overlay_shot(label):
                    request("step 100")
                    path = root / f"overlay-{label}.png"
                    request(f"screenshot {path}")
                    return path

                for mode, bpp, red, green, key_red in ((0x101, 1, 1, 0, 1),
                                                        (0x110, 2, 0x7c00, 0x03e0, 31),
                                                        (0x111, 2, 0xf800, 0x07e0, 31),
                                                        (0x112, 3, 0xff0000, 0x00ff00, 255)):
                    assert bios_video(0x4f02, bx=mode)[0] == 0x004f
                    request(f"pciw {pci} 0x10 000000d0")
                    out("0x3ce", "0x2609")
                    out("0x3ce", "0x8011")
                    if bpp == 1:
                        request("iow 0x3c8 1 1")
                        for component in (63, 0, 0):
                            request(f"iow 0x3c9 1 {component}")
                    key = red.to_bytes(bpp, "little")
                    background = green.to_bytes(bpp, "little")
                    for y in range(39, 45):
                        row = background * 2 + key * 2 + background * 6
                        request(f"memw {0xd0000000 + (y * 640 + 39) * bpp:#x} {row.hex()}")
                    source = 0x100000
                    request(f"memw {0xd0000000 + source:#x} 1080eb80515a51f0eb80108029f0296e")
                    overlay_source(source)
                    for index, value in ((0xba, 0), (0xbb, 4),
                                         (0xb1, 0), (0xb2, 40), (0xb3, 43),
                                         (0xb4, 0), (0xb5, 40), (0xb6, 41),
                                         (0xc0, 0x10), (0xc1, 0), (0xc2, 0x10), (0xc3, 0),
                                         (0xc5, 0 if mode == 0x111 else key_red), (0xc6, 0),
                                         (0xc7, key_red if mode == 0x111 else 0)):
                        overlay_reg(index, value)
                    overlay_reg(0xb0, 0)
                    before_path = overlay_shot(f"{mode:x}-before")
                    before = {(x, y): png_pixel(before_path, x, y)
                              for x, y in ((39, 40), (40, 40), (41, 40), (42, 40),
                                           (43, 40), (44, 40), (40, 42))}
                    overlay_reg(0xb0, 1)
                    path = overlay_shot(f"{mode:x}-shown")
                    for x, expected in enumerate(((0, 0, 0), (255, 255, 255),
                                                  (255, 0, 0), (255, 0, 0)), 40):
                        assert png_pixel(path, x, 40) == expected
                    assert png_pixel(path, 40, 41) == (255, 255, 255)
                    assert png_pixel(path, 42, 41) == (0, 0, 255)
                    for pos in ((39, 40), (44, 40), (40, 42)):
                        assert png_pixel(path, *pos) == before[pos]
                    overlay_reg(0xb0, 3)
                    path = overlay_shot(f"{mode:x}-keyed")
                    assert png_pixel(path, 40, 40) == before[(40, 40)]
                    assert png_pixel(path, 41, 40) == (255, 255, 255)
                    assert png_pixel(path, 42, 40) == (255, 0, 0)
                    assert png_pixel(path, 43, 40) == before[(43, 40)]
                    overlay_reg(0xb0, 0)
                    path = overlay_shot(f"{mode:x}-hidden")
                    for pos in before:
                        assert png_pixel(path, *pos) == before[pos]

                    if mode == 0x111:
                        swatches = (0x0001, 0x0020, 0x0800)
                        swatch_addr = 0xd0000000 + (40 * 640 + 40) * 2
                        request(f"memw {swatch_addr:#x} "
                                f"{b''.join(pixel.to_bytes(2, 'little') for pixel in swatches).hex()}")
                        path = overlay_shot("565-swatches-before")
                        swatch_before = [png_pixel(path, x, 40) for x in range(40, 43)]
                        overlay_reg(0xb0, 3)
                        for selected in range(3):
                            for index, value in zip((0xc5, 0xc6, 0xc7),
                                                    (int(component == selected) for component in range(3))):
                                overlay_reg(index, value)
                            path = overlay_shot(f"565-swatch-{selected}")
                            output = ((0, 0, 0), (255, 255, 255), (255, 0, 0))
                            for pos in range(3):
                                expected = output[pos] if pos == selected else swatch_before[pos]
                                assert png_pixel(path, 40 + pos, 40) == expected
                        overlay_reg(0xb0, 0)
                        row = background * 2 + key * 2 + background * 6
                        request(f"memw {0xd0000000 + (40 * 640 + 39) * bpp:#x} {row.hex()}")

                    for index, value in ((0xb3, 47), (0xb6, 43), (0xc0, 8), (0xc2, 8)):
                        overlay_reg(index, value)
                    overlay_reg(0xb0, 1)
                    path = overlay_shot(f"{mode:x}-scaled")
                    # Fractional horizontal positions blend adjacent pixels.
                    # The last tap must stay inside the pitch.
                    for x, expected in enumerate(((0, 0, 0), (128, 128, 128),
                                                  (255, 255, 255), (255, 128, 128),
                                                  (255, 0, 0), (255, 0, 0),
                                                  (255, 0, 0), (255, 0, 0)), 40):
                        assert png_pixel(path, x, 40) == expected
                    assert png_pixel(path, 40, 41) == (0, 0, 0)
                    assert png_pixel(path, 40, 42) == (255, 255, 255)

                    overlay_reg(0xb0, 0)
                    if mode == 0x111:
                        # 380D driver 96 -> 640. The white right edge remains
                        # visible. Its exact intensity is a model prediction.
                        overlay_source(source + 0x200)
                        pattern = "10801080" * 47 + "1080eb80"
                        request(f"memw {0xd0000000 + source + 0x200:#x} {pattern}")
                        for index, value in ((0xb1, 0x20), (0xb2, 0), (0xb3, 127), (0xbb, 96),
                                             (0xc0, 2), (0xc1, 0x60), (0xb0, 1)):
                            overlay_reg(index, value)
                        path = overlay_shot("wide-border")
                        assert png_pixel(path, 633, 40) == (0, 0, 0)
                        assert png_pixel(path, 639, 40) == (217, 217, 217)
                        for index, value in ((0xb0, 0), (0xb1, 0), (0xb2, 40), (0xbb, 4), (0xc1, 0)):
                            overlay_reg(index, value)
                    overlay_source(0x11fffc)
                    request("memw 0xd011fffc 1080eb80")
                    overlay_reg(0xb3, 43)
                    overlay_reg(0xb6, 41)
                    overlay_reg(0xc0, 0x10)
                    overlay_reg(0xc2, 0x10)
                    overlay_reg(0xb0, 1)
                    path = overlay_shot(f"{mode:x}-bounds")
                    assert png_pixel(path, 40, 40) == (0, 0, 0)
                    assert png_pixel(path, 41, 40) == (255, 255, 255)
                    assert png_pixel(path, 42, 40) == before[(42, 40)]
                    overlay_source(source)
                    overlay_reg(0xbb, 2)
                    path = overlay_shot(f"{mode:x}-short-pitch")
                    assert png_pixel(path, 41, 40) == (255, 255, 255)
                    assert png_pixel(path, 42, 40) == before[(42, 40)]
                    overlay_reg(0xbb, 0)
                    path = overlay_shot(f"{mode:x}-zero-pitch")
                    assert png_pixel(path, 41, 40) == before[(41, 40)]
                    overlay_reg(0xbb, 4)
                    overlay_reg(0xb0, 0x11)
                    path = overlay_shot(f"{mode:x}-unsupported")
                    assert png_pixel(path, 41, 40) == before[(41, 40)]

                    # RGB565 source, whatever the display depth (physical 380D).
                    rgb = b"".join(pixel.to_bytes(2, "little") for pixel in (0xf800, 0x07e0, 0x001f, 0xffff))
                    request(f"memw {0xd0000000 + source + 0x100:#x} {rgb.hex()}")
                    overlay_source(source + 0x100)
                    overlay_reg(0xb0, 0x21)
                    path = overlay_shot(f"{mode:x}-rgb")
                    for x, expected in enumerate(((255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 255)), 40):
                        assert png_pixel(path, x, 40) == expected
                    overlay_reg(0xc0, 8)
                    path = overlay_shot(f"{mode:x}-rgb-scaled")
                    assert png_pixel(path, 41, 40) == (128, 128, 0)
                    assert png_pixel(path, 43, 40) == (0, 128, 128)
                    overlay_reg(0xc0, 0x10)
                    # The swatch checks above leave a different key programmed.
                    for index, value in ((0xc5, 0 if mode == 0x111 else key_red), (0xc6, 0),
                                         (0xc7, key_red if mode == 0x111 else 0)):
                        overlay_reg(index, value)
                    overlay_reg(0xb0, 0x23)
                    path = overlay_shot(f"{mode:x}-rgb-keyed")
                    assert png_pixel(path, 40, 40) == before[(40, 40)]
                    assert png_pixel(path, 41, 40) == (0, 255, 0)
                    overlay_source(source)
                    overlay_reg(0xb0, 1)
                    overlay_reg(0xc0, 0)
                    path = overlay_shot(f"{mode:x}-zero-scale")
                    assert png_pixel(path, 41, 40) == before[(41, 40)]
                    overlay_reg(0xb0, 0)

                for first, second in ((0x101, 0x111), (0x111, 0x101)):
                    assert bios_video(0x4f02, bx=first)[0] == 0x004f
                    request(f"pciw {pci} 0x10 000000d0")
                    out("0x3ce", "0x2609")
                    out("0x3ce", "0x8011")
                    request("memw 0xd0100000 1080eb80")
                    request("memw 0xd0101000 515a51f0")
                    overlay_source(0x100000)
                    for index, value in ((0xba, 0), (0xbb, 2),
                                         (0xb1, 0), (0xb2, 40), (0xb3, 41),
                                         (0xb4, 0), (0xb5, 40), (0xb6, 40),
                                         (0xc0, 0x10), (0xc1, 0), (0xc2, 0x10), (0xc3, 0),
                                         (0xb0, 1)):
                        overlay_reg(index, value)
                    path = overlay_shot(f"switch-{first:x}-initial")
                    assert png_pixel(path, 41, 40) == (255, 255, 255)
                    overlay_reg(0xb0, 0)
                    assert bios_video(0x4f02, bx=second)[0] == 0x004f
                    request(f"pciw {pci} 0x10 000000d0")
                    out("0x3ce", "0x2609")
                    out("0x3ce", "0x8011")
                    assert [read_gr(index) for index in (0xb7, 0xb8, 0xb9)] == [8, 0, 0]
                    request("memw 0xd0100000 1080eb80")
                    request("memw 0xd0101000 515a51f0")
                    overlay_reg(0xb0, 1)
                    path = overlay_shot(f"switch-{first:x}-stale")
                    pixel = png_pixel(path, 41, 40)
                    assert pixel == (255, 255, 255), (first, second, pixel,
                                                        [read_gr(i) for i in range(0xb0, 0xc4)])
                    overlay_source(0x101000)
                    path = overlay_shot(f"switch-{first:x}-updated")
                    assert png_pixel(path, 41, 40) == (255, 0, 0)
                    overlay_reg(0xb0, 0)

                assert bios_video(0x4f02, bx=0x114)[0] == 0x004f
                request(f"pciw {pci} 0x10 000000d0")
                out("0x3ce", "0x2609")
                out("0x3ce", "0xc011")

                # Physical 380D: SR06 ignores writes, locked or not (not a Cirrus chip).
                for lock in ("0x0009", "0x2609"):
                    out("0x3ce", lock)
                    for index in (0x06, 0x05, 0x1f):
                        out("0x3c4", f"{0x1200 | index:#06x}")
                        request(f"iow 0x3c4 1 {index}")
                        assert request("ior 0x3c5 1")["values"][0] == 0

                # The physical GR45 capture follows byte 1 of these MMIO control writes.
                mmio_write(4, 0x620c0d08, 4)
                assert read_gr(0x45) == 0x0d
                mmio_write(4, 0x620c0e08, 4)
                assert read_gr(0x45) == 0x0e
                mmio_write(5, 0x0d, 1)
                assert read_gr(0x45) == 0x0d
                out("0x3ce", "0x0009")
                mmio_write(4, 0x0e08, 2)
                assert read_gr(0x45) == 0xff
                out("0x3ce", "0x2609")
                assert read_gr(0x45) == 0x0e

                # Coordinate host transfers pad each row, unlike linear transfers.
                x, y = 100, 610
                first_row = 0xd0000000 + y * 800 + x - 1
                cases = [(width, 12, False) for width in (1, 2, 3, 4, 5, 18)]
                cases += [(5, rop, alternate) for rop in range(16) for alternate in (False, True)]
                for width, rop, alternate in cases:
                    height = 3
                    source = bytes((row * 47 + col * 29 + 17) & 0xff
                                   for row in range(height) for col in range(width))
                    destination = bytes((row * 31 + col * 13 + 79) & 0xff
                                        for row in range(height) for col in range(width))
                    for row in range(height):
                        data = destination[row * width:(row + 1) * width]
                        request(f"memw {first_row + row * 800:#x} 5a{data.hex()}a5")
                    mmio_write(4, 0x62000d80 | (rop << 16), 4)
                    mmio_write(0x24, 0, 4)
                    mmio_write(0x2c, (y << 16) | x, 4)
                    mmio_write(0x30, (height << 16) | width, 4)
                    for row in range(height):
                        data = source[row * width:(row + 1) * width]
                        padded = data + b"\xee" * (-width % 4)
                        for offset in range(0, len(padded), 4):
                            final = row == height - 1 and offset + 4 == len(padded)
                            # The window is a data port, so any offset feeds the stream.
                            port_offset = (row * 0x45c + offset + 0x11c) % 0x1000 if alternate else offset
                            mmio_write(0x100000 + port_offset,
                                       int.from_bytes(padded[offset:offset + 4], "little"), 4)
                            assert bool(int(request(f"memr {mmio:#x} 1")["data"], 16) & 1) == (not final)
                    for row in range(height):
                        expected = bytearray()
                        for col in range(width):
                            s = source[row * width + col]
                            d = destination[row * width + col]
                            result = ((~s & ~d if rop & 1 else 0) |
                                      (~s & d if rop & 2 else 0) |
                                      (s & ~d if rop & 4 else 0) |
                                      (s & d if rop & 8 else 0))
                            expected.append(result & 0xff)
                        assert request(f"memr {first_row + row * 800:#x} {width + 2}")["data"] == \
                               "5a" + expected.hex() + "a5"

                # Windows also uses an 8-bit XOR fill when drawing the edit caret.
                request(f"memw {first_row:#x} 5a123456a5")
                mmio_write(4, 0x62060d08, 4)
                mmio_write(0x0c, 0xffff, 4)
                mmio_write(0x2c, (y << 16) | x, 4)
                mmio_write(0x30, (1 << 16) | 3, 4)
                assert request(f"memr {first_row:#x} 5")["data"] == "5aedcba9a5"

                # Hardware alternates the foreground word by destination X parity.
                for control in (0x620c0d08, 0x62060d08):
                    for x in range(100, 104):
                        width, height = 8, 2
                        for row in range(height):
                            address = 0xd0000000 + (y + row) * 800 + x - 1
                            request(f"memw {address:#x} 5a{'3412' * 4}a5")
                        mmio_write(4, control, 4)
                        mmio_write(0x0c, 0x36c35aa5, 4)
                        mmio_write(0x2c, (y << 16) | x, 4)
                        mmio_write(0x30, (height << 16) | width, 4)
                        for row in range(height):
                            expected = bytearray()
                            for col in range(width):
                                fg = (0x5a if (x + col) & 1 else 0xa5)
                                expected.append(fg ^ (0x12 if col & 1 else 0x34)
                                                if control == 0x62060d08 else fg)
                            address = 0xd0000000 + (y + row) * 800 + x - 1
                            assert request(f"memr {address:#x} {width + 2}")["data"] == \
                                   "5a" + expected.hex() + "a5"

                # Linear host transfers consume each row as whole dwords and discard the padding.
                # The data offset does not matter. Physical support for the padding is indirect:
                # see the device comment.
                transfer_dest = 0x10d100
                for control, pixel_bytes, width, height, pitch, addressing in (
                        (0x700c0980, 1, 5, 3, 8, "stream"), (0x700c0d80, 1, 5, 3, 8, "stream"),
                        (0x700c0980, 1, 5, 3, 8, "row"), (0x700c0980, 1, 5, 3, 8, "final-base"),
                        (0x700c0980, 1, 8, 2, 12, "row"),
                        (0x700c0a80, 2, 4, 3, 14, "stream"), (0x700c0a80, 2, 5, 1, 14, "stream"),
                        (0x700c0a80, 2, 5, 2, 14, "stream"), (0x700c0a80, 2, 5, 2, 14, "row"),
                        (0x700c0a80, 2, 5, 2, 14, "final-base"), (0x600c0a80, 2, 5, 2, 14, "row"),
                        (0x700c0a80, 2, 5, 2, 14, "scattered")):
                    row_bytes = width * pixel_bytes
                    stream_pitch = (row_bytes + 3) & ~3
                    rows = [bytes((row * 53 + i * 37 + 11) & 0xff for i in range(row_bytes))
                            for row in range(height)]
                    padded_data = b"".join(row + b"\xee" * (stream_pitch - row_bytes) for row in rows)
                    request(f"memw {0xd0000000 + transfer_dest:#x} {'a5' * 48}")
                    mmio_write(4, control, 4)
                    mmio_write(0x14, (pitch << 16) | pitch, 4)
                    mmio_write(0x24, 0, 4)
                    # Control bit 28 starts the operation on the destination write; clear, on the extent.
                    trigger_last = ((0x30, (height << 16) | width), (0x2c, transfer_dest + 2))
                    if not control & 0x10000000:
                        trigger_last = trigger_last[::-1]
                    mmio_write(trigger_last[0][0], trigger_last[0][1], 4)
                    assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                    mmio_write(trigger_last[1][0], trigger_last[1][1], 4)
                    assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1
                    for position in range(0, len(padded_data), 4):
                        last = position + 4 >= len(padded_data)
                        offset = (0xffffc - position if addressing == "scattered" else
                                  0 if addressing == "final-base" and last else
                                  position if addressing == "stream" else position % stream_pitch)
                        mmio_write(0x100000 + offset, int.from_bytes(padded_data[position:position + 4], "little"), 4)
                        assert bool(int(request(f"memr {mmio:#x} 1")["data"], 16) & 1) == (not last)
                    expected = bytearray([0xa5] * 48)
                    for row in range(height):
                        expected[2 + row * pitch:2 + row * pitch + row_bytes] = rows[row]
                    assert request(f"memr {0xd0000000 + transfer_dest:#x} 48")["data"] == expected.hex(), \
                           (hex(control), width, height, addressing)

                # Physical NMH16: an odd-width 5x2 16-bit transfer stayed busy after only the
                # 20 bytes of a tightly packed stream. The padded model expects 24.
                request(f"memw {0xd0000000 + transfer_dest:#x} {'a5' * 48}")
                mmio_write(4, 0x700c0a80, 4)
                mmio_write(0x14, 14 << 16, 4)
                mmio_write(0x24, 0, 4)
                mmio_write(0x30, (2 << 16) | 5, 4)
                mmio_write(0x2c, transfer_dest, 4)
                for offset in range(0, 20, 4):
                    mmio_write(0x100000 + offset, 0x11111111 * (offset // 4 + 1), 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1
                mmio_write(0x100014, 0x66666666, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0

                # The DirectDraw driver programs linear copy size and pitches before destination.
                source_addr, dest_addr = 0x10d000, 0x10d100
                source = bytes(range(30))
                request(f"memw {0xd0000000 + source_addr:#x} {source.hex()}")
                request(f"memw {0xd0000000 + dest_addr:#x} {'a5' * 40}")
                mmio_write(4, 0x700c0e00, 4)
                mmio_write(0x14, (18 << 16) | 10, 4)
                mmio_write(0x24, source_addr, 4)
                mmio_write(0x30, (2 << 16) | 3, 4)
                assert request(f"memr {0xd0000000 + dest_addr:#x} 40")["data"] == "a5" * 40
                mmio_write(0x2c, dest_addr + 2, 4)
                expected = bytearray([0xa5] * 40)
                expected[2:8] = source[:6]
                expected[20:26] = source[10:16]
                assert request(f"memr {0xd0000000 + dest_addr:#x} 40")["data"] == expected.hex()
                assert request(f"memr {0xd0000000 + source_addr:#x} 30")["data"] == source.hex()

                # Reverse linear copies start at the last pixel and trigger on destination.
                for pixel_bytes, control in ((1, 0x700c0913), (2, 0x700c0a13)):
                    pitch = 12 * pixel_bytes
                    width, height = 5, 3
                    base = 0x10d000
                    initial = bytes((i * 37 + 13) & 0xff for i in range(10 * pitch))
                    for dst_offset in (pixel_bytes, pitch, pitch + pixel_bytes, 6 * pitch):
                        expected = bytearray(initial)
                        for row in range(height):
                            for col in range(width):
                                src = row * pitch + col * pixel_bytes
                                dst = dst_offset + src
                                expected[dst:dst + pixel_bytes] = initial[src:src + pixel_bytes]
                        request(f"memw {0xd0000000 + base:#x} {initial.hex()}")
                        mmio_write(4, control, 4)
                        mmio_write(0x14, (pitch << 16) | pitch, 4)
                        last = (height - 1) * pitch + (width - 1) * pixel_bytes
                        mmio_write(0x24, base + last, 4)
                        mmio_write(0x30, (height << 16) | width, 4)
                        assert request(f"memr {0xd0000000 + base:#x} {len(initial)}")["data"] == initial.hex()
                        mmio_write(0x2c, base + dst_offset + last, 4)
                        assert request(f"memr {0xd0000000 + base:#x} {len(initial)}")["data"] == expected.hex()

                    for src_offset in (pixel_bytes, pitch, pitch + pixel_bytes, 6 * pitch):
                        expected = bytearray(initial)
                        for row in range(height):
                            for col in range(width):
                                dst = row * pitch + col * pixel_bytes
                                src = src_offset + dst
                                expected[dst:dst + pixel_bytes] = initial[src:src + pixel_bytes]
                        request(f"memw {0xd0000000 + base:#x} {initial.hex()}")
                        mmio_write(4, control & ~0x13, 4)
                        mmio_write(0x14, (pitch << 16) | pitch, 4)
                        mmio_write(0x24, base + src_offset, 4)
                        mmio_write(0x30, (height << 16) | width, 4)
                        assert request(f"memr {0xd0000000 + base:#x} {len(initial)}")["data"] == initial.hex()
                        mmio_write(0x2c, base, 4)
                        assert request(f"memr {0xd0000000 + base:#x} {len(initial)}")["data"] == expected.hex()

                    src_pitch, dst_pitch = 12 * pixel_bytes, 14 * pixel_bytes
                    initial = bytes((i * 11 + 29) & 0xff for i in range(120 * pixel_bytes))
                    expected = bytearray(initial)
                    for row in range(height):
                        for col in range(width):
                            src = row * src_pitch + col * pixel_bytes
                            dst = 70 * pixel_bytes + row * dst_pitch + col * pixel_bytes
                            expected[dst:dst + pixel_bytes] = initial[src:src + pixel_bytes]
                    request(f"memw {0xd0000000 + base:#x} {initial.hex()}")
                    mmio_write(4, control, 4)
                    mmio_write(0x14, (dst_pitch << 16) | src_pitch, 4)
                    mmio_write(0x24, base + (height - 1) * src_pitch + (width - 1) * pixel_bytes, 4)
                    mmio_write(0x30, (height << 16) | width, 4)
                    assert request(f"memr {0xd0000000 + base:#x} {len(initial)}")["data"] == initial.hex()
                    mmio_write(0x2c, base + 70 * pixel_bytes + (height - 1) * dst_pitch +
                               (width - 1) * pixel_bytes, 4)
                    assert request(f"memr {0xd0000000 + base:#x} {len(initial)}")["data"] == expected.hex()

                if args.invalid_blit not in ("ddraw-key-missing", "ddraw-key-missing16",
                                             "ddraw-transfer-key-missing"):
                    keyed_source = bytes([0, 0x8b, 0x55, 3, 0, 0x8b, 6, 0x55,
                                          0, 9, 0x8b, 0x55, 12, 0, 14, 0x8b,
                                          16, 0x55, 18, 19, 20, 21, 22, 23])
                    request(f"memw {0xd0000000 + source_addr:#x} {keyed_source.hex()}")
                    for control, key in ((0x700c0904, 0), (0x700c0904, 0x8b),
                                         (0x700c0d04, 0x55)):
                        request(f"memw {0xd0000000 + dest_addr:#x} {'a5' * 40}")
                        mmio_write(4, control, 4)
                        mmio_write(8, key * 0x101, 2)
                        mmio_write(0x14, (9 << 16) | 7, 4)
                        mmio_write(0x20, 0, 4)
                        mmio_write(0x24, source_addr + 1, 4)
                        mmio_write(0x30, (3 << 16) | 5, 4)
                        assert request(f"memr {0xd0000000 + dest_addr:#x} 40")["data"] == "a5" * 40
                        mmio_write(0x2c, dest_addr + 1, 4)
                        expected = bytearray([0xa5] * 40)
                        for row in range(3):
                            for col in range(5):
                                pixel = keyed_source[1 + row * 7 + col]
                                if pixel != key:
                                    expected[1 + row * 9 + col] = pixel
                        assert request(f"memr {0xd0000000 + dest_addr:#x} 40")["data"] == expected.hex()
                        assert request(f"memr {0xd0000000 + source_addr:#x} 24")["data"] == keyed_source.hex()
                        assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                    request(f"memw {0xd0000000 + source_addr:#x} {source.hex()}")

                    key16_pixels = (0x0000, 0x003c, 0x5a00, 0x5a3c, 0x3c5a, 0x3c00, 0x005a, 0xffff,
                                    0x3c5a, 0x5a55, 0x773c, 0x0000, 0x3c55, 0x775a, 0x1357, 0xaaaa)
                    key16_source = struct.pack("<16H", *key16_pixels)
                    request(f"memw {0xd0000000 + source_addr:#x} {key16_source.hex()}")
                    for control, key, transparent in ((0x700c0a04, 0, 0),
                                                       (0x700c0a04, 0x5a3c, 0x3c5a),
                                                       (0x700c0a04, 0x3c5a, 0x5a3c),
                                                       (0x700c0e04, 0x5713, 0x1357)):
                        request(f"memw {0xd0000000 + dest_addr:#x} {'a5' * 48}")
                        mmio_write(4, control, 4)
                        mmio_write(8, key, 2)
                        mmio_write(0x14, (20 << 16) | 16, 4)
                        mmio_write(0x20, 0, 4)
                        mmio_write(0x24, source_addr, 4)
                        mmio_write(0x30, (2 << 16) | 8, 4)
                        assert request(f"memr {0xd0000000 + dest_addr:#x} 48")["data"] == "a5" * 48
                        mmio_write(0x2c, dest_addr + 2, 4)
                        expected = bytearray([0xa5] * 48)
                        for index, pixel in enumerate(key16_pixels):
                            if pixel != transparent:
                                struct.pack_into("<H", expected, 2 + (index // 8) * 20 + (index % 8) * 2, pixel)
                        assert request(f"memr {0xd0000000 + dest_addr:#x} 48")["data"] == expected.hex()
                        assert request(f"memr {0xd0000000 + source_addr:#x} 32")["data"] == key16_source.hex()
                        assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                    request(f"memw {0xd0000000 + source_addr:#x} {source.hex()}")

                    for control in (0x700c0984, 0x700c0d84):
                        request(f"memw {0xd0000000 + dest_addr:#x} {'a5' * 40}")
                        mmio_write(4, control, 4)
                        mmio_write(8, 0x8b8b, 2)
                        mmio_write(0x14, 9 << 16, 4)
                        mmio_write(0x20, 0, 4)
                        mmio_write(0x24, 0, 4)
                        mmio_write(0x30, (3 << 16) | 5, 4)
                        assert request(f"memr {0xd0000000 + dest_addr:#x} 40")["data"] == "a5" * 40
                        mmio_write(0x2c, dest_addr + 1, 4)
                        assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1
                        # Odd-width rows are padded to dwords; padding is not key-compared.
                        keyed_stream = b"".join(keyed_source[row * 5:row * 5 + 5] + b"\x8b\x00\x8b"
                                                for row in range(3))
                        for offset in range(0, len(keyed_stream), 4):
                            mmio_write(0x100000 + offset,
                                       int.from_bytes(keyed_stream[offset:offset + 4], "little"), 4)
                        expected = bytearray([0xa5] * 40)
                        for pixel, value in enumerate(keyed_source[:15]):
                            if value != 0x8b:
                                expected[1 + (pixel // 5) * 9 + pixel % 5] = value
                        assert request(f"memr {0xd0000000 + dest_addr:#x} 40")["data"] == expected.hex()
                        assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0

                    # 16-bit keyed host transfer (Windows DirectDraw, control 700c0e84 seen from the 380D's driver:
                    # real 380D, 2026-12-17, S1 keyed sys->vid Blt matched the software reference). The key register
                    # holds the colour byte-swapped, as for the 16-bit keyed copy; each 16-bit pixel is compared, never
                    # a byte, and row padding is not compared.
                    key16_transparent = 0x1357
                    key16_stream_pixels = (0x1357, 0x3c5a, 0x5713, 0x1357, 0xaaaa,
                                           0x0000, 0x1357, 0x5a3c, 0x1313, 0x5757,
                                           0x57ff, 0xff13, 0x1357, 0x0001, 0x1357)
                    for control in (0x700c0a84, 0x700c0e84):
                        request(f"memw {0xd0000000 + dest_addr:#x} {'a5' * 48}")
                        mmio_write(4, control, 4)
                        mmio_write(8, 0x5713, 2)
                        mmio_write(0x14, 12 << 16, 4)
                        mmio_write(0x20, 0, 4)
                        mmio_write(0x24, 0, 4)
                        mmio_write(0x30, (3 << 16) | 5, 4)
                        assert request(f"memr {0xd0000000 + dest_addr:#x} 48")["data"] == "a5" * 48
                        mmio_write(0x2c, dest_addr + 2, 4)
                        assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1
                        key16_stream = b"".join(struct.pack("<5H", *key16_stream_pixels[row * 5:row * 5 + 5]) +
                                                struct.pack("<H", key16_transparent) for row in range(3))
                        for offset in range(0, len(key16_stream), 4):
                            mmio_write(0x100000 + offset,
                                       int.from_bytes(key16_stream[offset:offset + 4], "little"), 4)
                        expected = bytearray([0xa5] * 48)
                        for index, pixel in enumerate(key16_stream_pixels):
                            if pixel != key16_transparent:
                                struct.pack_into("<H", expected, 2 + (index // 5) * 12 + (index % 5) * 2, pixel)
                        assert request(f"memr {0xd0000000 + dest_addr:#x} 48")["data"] == expected.hex()
                        assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0

                request(f"memw {0xd0000000 + source_addr:#x} {source.hex()}")
                for control in (0x700c0908, 0x700c0d08):
                    request(f"memw {0xd0000000 + dest_addr:#x} {'a5' * 40}")
                    mmio_write(4, control, 4)
                    mmio_write(0x0c, 0x1234, 4)
                    mmio_write(0x14, 9 << 16, 4)
                    mmio_write(0x30, (3 << 16) | 5, 4)
                    assert request(f"memr {0xd0000000 + dest_addr:#x} 40")["data"] == "a5" * 40
                    mmio_write(0x2c, dest_addr + 1, 4)
                    expected = bytearray([0xa5] * 40)
                    for row in range(3):
                        start = 1 + row * 9
                        for column in range(5):
                            offset = start + column
                            expected[offset] = 0x12 if (dest_addr + offset) & 1 else 0x34
                    assert request(f"memr {0xd0000000 + dest_addr:#x} 40")["data"] == expected.hex()

                for control in (0x700c0900, 0x700c0d00):
                    request(f"memw {0xd0000000 + dest_addr:#x} {'a5' * 40}")
                    mmio_write(4, control, 4)
                    mmio_write(0x14, (9 << 16) | 7, 4)
                    mmio_write(0x24, source_addr + 1, 4)
                    mmio_write(0x30, (3 << 16) | 5, 4)
                    assert request(f"memr {0xd0000000 + dest_addr:#x} 40")["data"] == "a5" * 40
                    mmio_write(0x2c, dest_addr + 1, 4)
                    expected = bytearray([0xa5] * 40)
                    for row in range(3):
                        expected[1 + row * 9:6 + row * 9] = source[1 + row * 7:6 + row * 7]
                    assert request(f"memr {0xd0000000 + dest_addr:#x} 40")["data"] == expected.hex()
                    assert request(f"memr {0xd0000000 + source_addr:#x} 30")["data"] == source.hex()

                # The 380D capture checks both Diablo 20x20 GXand offsets.
                mono_source = bytes(((i * 73 + 19) ^ (i * 11)) & 0xff for i in range(62))
                request(f"memw 0xd010dfff 5a{mono_source.hex()}a5")
                mono_row = 0xd0000000 + (610 * 800 + 31) * 2
                # Bit 3 is ignored, as Win98 GDI source pitches require.
                for bit_offset, start_bit in ((0, 0), (0x14, 4), (0x28, 0), (0x3c, 4)):
                    for row in range(-1, 21):
                        request(f"memw {mono_row + row * 1600:#x} {'3412' * 22}")
                    mmio_write(4, 0x62080e40, 4)
                    mmio_write(0x0c, 0xffff, 4)
                    mmio_write(0x10, 0, 4)
                    mmio_write(0x14, 0x06400003, 4)
                    mmio_write(0x20, bit_offset, 4)
                    mmio_write(0x24, 0x10e000, 4)
                    mmio_write(0x2c, (610 << 16) | 32, 4)
                    mmio_write(0x30, (20 << 16) | 20, 4)
                    assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                    for row in range(20):
                        expected = b"".join(
                            struct.pack("<H", 0x1234 if mono_source[row * 3 + (col + start_bit) // 8]
                                        & (0x80 >> ((col + start_bit) % 8)) else 0)
                            for col in range(20))
                        assert request(f"memr {mono_row + row * 1600:#x} 44")["data"] == \
                               "3412" + expected.hex() + "3412"
                    for row in (-1, 20):
                        assert request(f"memr {mono_row + row * 1600:#x} 44")["data"] == "3412" * 22
                assert request("memr 0xd010dfff 64")["data"] == "5a" + mono_source.hex() + "a5"

                # The WinBench installer case extrapolates the measured bit-offset rule.
                winbench_source = bytes.fromhex("e1374c92ab5e03d67f28")
                request(f"memw 0xd010dfff 5a{winbench_source.hex()}a5")
                for row in range(-1, 6):
                    request(f"memw {mono_row + row * 1600:#x} {'3412' * 10}")
                mmio_write(4, 0x62080e40, 4)
                mmio_write(0x0c, 0xffff, 4)
                mmio_write(0x10, 0, 4)
                mmio_write(0x14, 0x06400002, 4)
                mmio_write(0x20, 0x16, 4)
                mmio_write(0x24, 0x10e000, 4)
                mmio_write(0x2c, (610 << 16) | 32, 4)
                mmio_write(0x30, (5 << 16) | 8, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                for row in range(5):
                    expected = b"".join(
                        struct.pack("<H", 0x1234 if winbench_source[row * 2 + (col + 6) // 8]
                                    & (0x80 >> ((col + 6) % 8)) else 0)
                        for col in range(8))
                    assert request(f"memr {mono_row + row * 1600:#x} 20")["data"] == \
                           "3412" + expected.hex() + "3412"
                for row in (-1, 5):
                    assert request(f"memr {mono_row + row * 1600:#x} 20")["data"] == "3412" * 10
                assert request("memr 0xd010dfff 12")["data"] == "5a" + winbench_source.hex() + "a5"

                # WinBench's 79x13 transparent mono cases were measured on the 380D;
                # The other widths and colors extrapolate the same source rules.
                trans_source = bytes(((i * 37 + 11) ^ (i >> 2)) & 0xff for i in range(307))
                request(f"memw 0xd010d000 5a{trans_source.hex()}a5")
                for width, stride, bit_start, fg, bg in (
                        (79, 16, 0, 0xffff, 0x000f),
                        (79, 16, 7, 0xffff, 0x000f),
                        (66, 12, 0, 0xbdf7, 0x7bef),
                        (66, 16, 7, 0xbdf7, 0x7bef),
                        (55, 12, 0, 0xbdf7, 0x7bef),
                        (32, 12, 7, 0xbdf7, 0x7bef),
                        (144, 24, 5, 0xffff, 0x000f),
                        (144, 24, 4, 0xffff, 0x000f)):
                    for row in range(-1, 14):
                        request(f"memw {mono_row + row * 1600:#x} {'3412' * 146}")
                    mmio_write(4, 0x620c0e44, 4)
                    mmio_write(0x0c, fg, 4)
                    mmio_write(0x10, bg, 4)
                    mmio_write(0x14, 0x06400000 | stride, 4)
                    mmio_write(0x20, bit_start, 4)
                    mmio_write(0x24, 0x10d001, 4)
                    mmio_write(0x2c, (610 << 16) | 32, 4)
                    mmio_write(0x30, (13 << 16) | width, 4)
                    assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                    for row in range(13):
                        expected = b"".join(
                            struct.pack("<H", fg if trans_source[row * stride + (col + bit_start) // 8]
                                        & (0x80 >> ((col + bit_start) % 8)) else 0x1234)
                            for col in range(width))
                        assert request(f"memr {mono_row + row * 1600:#x} 292")["data"] == \
                               "3412" + expected.hex() + "3412" * (145 - width)
                    for row in (-1, 13):
                        assert request(f"memr {mono_row + row * 1600:#x} 292")["data"] == "3412" * 146
                assert request("memr 0xd010d000 309")["data"] == "5a" + trans_source.hex() + "a5"

                # The opaque mono copy is inferred from the measured source layout.
                for width, stride in ((16, 8), (18, 8), (32, 8), (58, 8),
                                      (39, 12), (79, 12)):
                    for row in range(-1, 14):
                        request(f"memw {mono_row + row * 1600:#x} {'3412' * 81}")
                    mmio_write(4, 0x620c0e40, 4)
                    mmio_write(0x0c, 0, 4)
                    mmio_write(0x10, 0xbdf7, 4)
                    mmio_write(0x14, 0x06400000 | stride, 4)
                    mmio_write(0x20, 6, 4)
                    mmio_write(0x24, 0x10d001, 4)
                    mmio_write(0x2c, (610 << 16) | 32, 4)
                    mmio_write(0x30, (13 << 16) | width, 4)
                    assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                    for row in range(13):
                        expected = b"".join(
                            struct.pack("<H", 0 if trans_source[row * stride + (col + 6) // 8]
                                        & (0x80 >> ((col + 6) % 8)) else 0xbdf7)
                            for col in range(width))
                        assert request(f"memr {mono_row + row * 1600:#x} 162")["data"] == \
                               "3412" + expected.hex() + "3412" * (80 - width)
                    for row in (-1, 13):
                        assert request(f"memr {mono_row + row * 1600:#x} 162")["data"] == "3412" * 81
                assert request("memr 0xd010d000 309")["data"] == "5a" + trans_source.hex() + "a5"

                # Exercise the ROP truth table, depths, colors, pitches and alignments
                # beyond the physically captured monochrome combinations.
                def expected_rop(rop, source, destination, mask):
                    return (0, ~source & ~destination, ~source & destination, ~source,
                            source & ~destination, ~destination, source ^ destination,
                            ~(source & destination), source & destination, ~(source ^ destination),
                            destination, ~source | destination, source, source | ~destination,
                            source | destination, mask)[rop] & mask

                for pixel_bytes, width, height, stride, bit_offset in (
                        (1, 5, 1, 2, 0x6d), (1, 19, 3, 5, 0x6d),
                        (2, 19, 3, 0, 0x2d), (2, 177, 4, 26, 0x27)):
                    mask = (1 << (pixel_bytes * 8)) - 1
                    foreground, background = 0xa57c & mask, 0x39e2 & mask
                    source = bytes((i * 43 + (i >> 2) + 71) & 0xff for i in range(height * stride + 4))
                    request(f"memw 0xd010cfff 5a{source.hex()}a5")
                    start_bit = bit_offset & 7
                    pitch = 800
                    dest_row = 0xd0000000 + (630 * pitch + 99) * pixel_bytes
                    for rop in range(16):
                        for transparent in (False, True):
                            for row in range(-1, height + 1):
                                values = [((row + 2) * 211 + col * 37 + 0x1234) & mask
                                          for col in range(width + 2)]
                                data = b"".join(v.to_bytes(pixel_bytes, "little") for v in values)
                                request(f"memw {dest_row + row * pitch * pixel_bytes:#x} {data.hex()}")
                            control = (0x62000d40 if pixel_bytes == 1 else 0x62000e40)
                            control |= rop << 16
                            if transparent:
                                control |= 4
                            mmio_write(4, control, 4)
                            mmio_write(0x0c, foreground, 4)
                            mmio_write(0x10, background, 4)
                            mmio_write(0x14, (pitch * pixel_bytes << 16) | stride, 4)
                            mmio_write(0x20, bit_offset, 4)
                            mmio_write(0x24, 0x10d000, 4)
                            mmio_write(0x2c, (630 << 16) | 100, 4)
                            mmio_write(0x30, (height << 16) | width, 4)
                            assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                            for row in range(-1, height + 1):
                                values = [((row + 2) * 211 + col * 37 + 0x1234) & mask
                                          for col in range(width + 2)]
                                if 0 <= row < height:
                                    for col in range(width):
                                        bit = start_bit + col
                                        is_set = source[row * stride + bit // 8] & (0x80 >> (bit & 7))
                                        if is_set or not transparent:
                                            src = foreground if is_set else background
                                            values[col + 1] = expected_rop(rop, src, values[col + 1], mask)
                                expected = b"".join(v.to_bytes(pixel_bytes, "little") for v in values)
                                assert request(f"memr {dest_row + row * pitch * pixel_bytes:#x} "
                                               f"{len(expected)}")["data"] == expected.hex()
                    assert request(f"memr 0xd010cfff {len(source) + 2}")["data"] == \
                           "5a" + source.hex() + "a5"

                # The physical 380D produced a red 4x2 fill for this exact control.
                physical_row = 0xd0000000 + (610 * 800 + 31) * 2
                for row in (physical_row, physical_row + 1600):
                    request(f"memw {row:#x} 341234123412341234123412")
                mmio_write(0x0c, 0xf800, 4)
                mmio_write(4, 0x620c0e08, 4)
                mmio_write(0x2c, (610 << 16) | 32, 4)
                mmio_write(0x30, (2 << 16) | 4, 4)
                for row in (physical_row, physical_row + 1600):
                    assert request(f"memr {row:#x} 12")["data"] == "3412" + "00f8" * 4 + "3412"
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0

                # The physical 380D transfer probe's 4x2 data and row addressing.
                for row in (physical_row - 1600, physical_row, physical_row + 1600, physical_row + 3200):
                    request(f"memw {row:#x} 341234123412341234123412")
                mmio_write(4, 0x620c0e80, 4)
                mmio_write(0x24, 0, 4)
                mmio_write(0x2c, (610 << 16) | 32, 4)
                mmio_write(0x30, (2 << 16) | 4, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1
                request(f"pciw {pci} 4 01")
                mmio_write(0x100000, 0xffffffff, 4)
                assert request(f"memr {mmio:#x} 1")["data"] == "ff"
                request(f"pciw {pci} 4 03")
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1
                for index, value in enumerate((0x07e0f800, 0xffff001f, 0x001fffff, 0xf80007e0)):
                    mmio_write(0x100000 + (index % 2) * 4, value, 4)
                    assert bool(int(request(f"memr {mmio:#x} 1")["data"], 16) & 1) == (index < 3)
                assert request(f"memr {physical_row:#x} 12")["data"] == "341200f8e0071f00ffff3412"
                assert request(f"memr {physical_row + 1600:#x} 12")["data"] == "3412ffff1f00e00700f83412"
                for row in (physical_row - 1600, physical_row + 3200):
                    assert request(f"memr {row:#x} 12")["data"] == "3412" * 6

                # Windows' observed 48x18 row structure, with synthetic pixel data.
                mmio_write(0x2c, (578 << 16) | 6, 4)
                mmio_write(0x30, (18 << 16) | 48, 4)
                for row in range(18):
                    for col in range(0, 48, 2):
                        value = (row * 48 + col) | ((row * 48 + col + 1) << 16)
                        mmio_write(0x100000 + col * 2, value, 4)
                        if row != 17 or col != 46:
                            assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1
                    addr = 0xd0000000 + ((578 + row) * 800 + 6) * 2
                    expected = b"".join(struct.pack("<H", row * 48 + col) for col in range(48))
                    assert request(f"memr {addr:#x} 96")["data"] == expected.hex()
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                mmio_write(0x100000, 0xffffffff, 4)
                assert request(f"memr {addr:#x} 4")["data"] == struct.pack("<HH", 816, 817).hex()
                assert request(f"memr {0xd0000000 + (578 * 800 + 6) * 2:#x} 4")["data"] == "00000100"

                # Odd-width rows consume one padded 32-bit word at the end.
                odd_row = 0xd0000000 + (610 * 800 + 99) * 2
                request(f"memw {odd_row:#x} aaaa341234123412bbbb")
                mmio_write(4, 0x620c0e80, 4)
                mmio_write(0x24, 0, 4)
                mmio_write(0x2c, (610 << 16) | 100, 4)
                mmio_write(0x30, (1 << 16) | 3, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1
                mmio_write(0x100000, 0x22221111, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1
                mmio_write(0x100004, 0xdead3333, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                assert request(f"memr {odd_row:#x} 10")["data"] == \
                       "aaaa111122223333bbbb"

                mmio_write(0x30, (1 << 16) | 3, 4)
                mmio_write(0x100000, 0x22221111, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1
                mmio_write(0x100000, 0xdead3333, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                assert request(f"memr {odd_row:#x} 10")["data"] == \
                       "aaaa111122223333bbbb"

                # Windows' alternate transfer ROP is GXxor, not GXcopy.
                xor_x, xor_y = 100, 610
                xor_destination = [((0x1234 + i * 0x3d7) & 0xffff) for i in range(16 * 16)]
                xor_source = [((0x9e37 + i * 0x791b) & 0xffff) for i in range(16 * 16)]
                xor_row = 0xd0000000 + (xor_y * 800 + xor_x - 1) * 2
                for row in range(16):
                    pixels = xor_destination[row * 16:(row + 1) * 16]
                    request(f"memw {xor_row + row * 1600:#x} "
                            f"{struct.pack('<18H', 0x4321, *pixels, 0x1234).hex()}")
                mmio_write(4, 0x62060e80, 4)
                mmio_write(0x24, 0, 4)
                mmio_write(0x2c, (xor_y << 16) | xor_x, 4)
                mmio_write(0x30, (16 << 16) | 16, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1
                for row in range(16):
                    for col in range(0, 16, 2):
                        index = row * 16 + col
                        value = xor_source[index] | (xor_source[index + 1] << 16)
                        mmio_write(0x100000 + col * 2, value, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                for row in range(16):
                    expected = b"".join(
                        struct.pack("<H", xor_destination[row * 16 + col] ^
                                    xor_source[row * 16 + col])
                        for col in range(16)
                    )
                    assert request(f"memr {xor_row + row * 1600:#x} 36")["data"] == \
                           "2143" + expected.hex() + "3412"

                # All host-transfer ROPs use the same source/destination truth table.
                source_pixels = (0x1234, 0xabcd, 0x5aa5, 0xf0f0, 0x369c, 0x0ff0)
                destination_pixels = (0x56a7, 0x9876, 0x3c3c, 0xcccc, 0xa53c, 0x3333)
                for rop in range(16):
                    for row in range(2):
                        pixels = destination_pixels[row * 3:(row + 1) * 3]
                        request(f"memw {odd_row + row * 1600:#x} "
                                f"{struct.pack('<5H', 0x4321, *pixels, 0x1234).hex()}")
                    mmio_write(4, 0x62000e80 | (rop << 16), 4)
                    mmio_write(0x24, 0, 4)
                    mmio_write(0x2c, (610 << 16) | 100, 4)
                    mmio_write(0x30, (2 << 16) | 3, 4)
                    assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1
                    for row in range(2):
                        first, second, third = source_pixels[row * 3:(row + 1) * 3]
                        mmio_write(0x100000, first | (second << 16), 4)
                        mmio_write(0x100004, third | (0xdead << 16), 4)
                        assert bool(int(request(f"memr {mmio:#x} 1")["data"], 16) & 1) == (row == 0)
                    for row in range(2):
                        expected = []
                        for source, destination in zip(source_pixels[row * 3:(row + 1) * 3],
                                                       destination_pixels[row * 3:(row + 1) * 3]):
                            result = ((~source & ~destination if rop & 1 else 0) |
                                      (~source & destination if rop & 2 else 0) |
                                      (source & ~destination if rop & 4 else 0) |
                                      (source & destination if rop & 8 else 0))
                            expected.append(result & 0xffff)
                        assert request(f"memr {odd_row + row * 1600:#x} 10")["data"] == \
                               struct.pack("<5H", 0x4321, *expected, 0x1234).hex()

                # Exact physical monochrome probe: right and bottom clip edges are exclusive.
                for row in range(-1, 12):
                    request(f"memw {physical_row + row * 1600:#x} {'3412' * 7}")
                mmio_write(0x0c, 0xf800, 4)
                mmio_write(0x10, 0x07e0, 4)
                mmio_write(0x18, (612 << 16) | 33, 4)
                mmio_write(0x1c, (618 << 16) | 35, 4)
                mmio_write(4, 0x660c0ec4, 4)
                mmio_write(0x20, 0, 4)
                mmio_write(0x24, 0, 4)
                mmio_write(0x2c, (610 << 16) | 32, 4)
                mmio_write(0x30, (11 << 16) | 5, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1
                for index, value in enumerate((0x10204080, 0xa800f808, 0x0080f850)):
                    mmio_write(0x100000 + index * 4, value, 4)
                    assert bool(int(request(f"memr {mmio:#x} 1")["data"], 16) & 1) == (index < 2)
                physical_pixels = (
                    "3412" * 5, "3412" * 5, "3412341200f834123412",
                    "3412" * 5, "3412" * 5, "341200f800f834123412",
                    "3412" * 5, "3412341200f834123412", "3412" * 5,
                    "3412" * 5, "3412" * 5,
                )
                for row, expected in enumerate(physical_pixels):
                    assert request(f"memr {physical_row + row * 1600:#x} 14")["data"] == "3412" + expected + "3412"
                for row in (-1, 11):
                    assert request(f"memr {physical_row + row * 1600:#x} 14")["data"] == "3412" * 7

                # The Windows glyph has the same extent; its full clip includes the rectangle.
                mmio_write(0x0c, 0, 4)
                mmio_write(0x18, (578 << 16) | 717, 4)
                mmio_write(0x1c, (597 << 16) | 797, 4)
                mmio_write(0x2c, (581 << 16) | 738, 4)
                for row in range(11):
                    addr = 0xd0000000 + ((581 + row) * 800 + 738) * 2
                    request(f"memw {addr:#x} {'3412' * 5}")
                mmio_write(0x30, (11 << 16) | 5, 4)
                for index, value in enumerate((0x88700000, 0x08788888, 0x00708808)):
                    mmio_write(0x100000 + index * 4, value, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                for row, bits in enumerate(bytes.fromhex("0000708888887808088870")):
                    addr = 0xd0000000 + ((581 + row) * 800 + 738) * 2
                    expected = b"".join(struct.pack("<H", 0 if bits & (0x80 >> col) else 0x1234)
                                        for col in range(5))
                    assert request(f"memr {addr:#x} 10")["data"] == expected.hex()

                # The physical Windows-color capture confirms host-fed bits are
                # independent of the source register; unset bits remain transparent.
                window_glyph = bytes.fromhex("0000788484848484848478")
                for source in (0, 0x10e000):
                    for row in range(11):
                        addr = 0xd0000000 + ((581 + row) * 800 + 748) * 2
                        request(f"memw {addr:#x} {'3412' * 5}")
                    mmio_write(0x0c, 0, 4)
                    mmio_write(0x10, 0xbdf7, 4)
                    mmio_write(0x18, (578 << 16) | 737, 4)
                    mmio_write(0x1c, (597 << 16) | 797, 4)
                    mmio_write(0x24, source, 4)
                    mmio_write(0x2c, (581 << 16) | 748, 4)
                    mmio_write(0x30, (11 << 16) | 5, 4)
                    for index, value in enumerate((0x84780000, 0x84848484, 0x00788484)):
                        mmio_write(0x100000 + index * 4, value, 4)
                    assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                    for row, bits in enumerate(window_glyph):
                        addr = 0xd0000000 + ((581 + row) * 800 + 748) * 2
                        expected = b"".join(
                            struct.pack("<H", 0 if bits & (0x80 >> col) else 0x1234)
                            for col in range(5)
                        )
                        assert request(f"memr {addr:#x} 10")["data"] == expected.hex()

                # The next Windows command is 1x8; byte-per-row packing is extrapolated.
                for row in range(8):
                    addr = 0xd0000000 + ((584 + row) * 800 + 744) * 2
                    request(f"memw {addr:#x} 3412")
                mmio_write(0x2c, (584 << 16) | 744, 4)
                mmio_write(0x30, (8 << 16) | 1, 4)
                mmio_write(0x100000, 0x00800080, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1
                mmio_write(0x100004, 0x80008000, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                for row in range(8):
                    addr = 0xd0000000 + ((584 + row) * 800 + 744) * 2
                    assert request(f"memr {addr:#x} 2")["data"] == ("0000" if row in (0, 2, 5, 7) else "3412")

                # Foreground and clipping are latched when a transfer starts.
                for row in range(8):
                    addr = 0xd0000000 + ((584 + row) * 800 + 744) * 2
                    request(f"memw {addr:#x} 3412")
                mmio_write(0x0c, 0xf800, 4)
                mmio_write(0x30, (8 << 16) | 1, 4)
                mmio_write(0x0c, 0x07e0, 4)
                mmio_write(0x1c, 0, 4)
                mmio_write(0x100000, 0x80808080, 4)
                mmio_write(0x100004, 0x80808080, 4)
                for row in range(8):
                    addr = 0xd0000000 + ((584 + row) * 800 + 744) * 2
                    assert request(f"memr {addr:#x} 2")["data"] == "00f8"

                # Physical 380D 16x16 VRAM-sourced monochrome blit.
                source_seed = bytes(((i * 73 + 19) ^ (i * 11)) & 0xff for i in range(128))
                request(f"memw 0xd010dfff 5a{source_seed.hex()}a5")
                for row in range(-1, 17):
                    request(f"memw {physical_row + row * 1600:#x} {'3412' * 18}")
                mmio_write(0x14, 0x06400008, 4)
                mmio_write(0x0c, 0xffff, 4)
                mmio_write(0x10, 0, 4)
                mmio_write(4, 0x620b0e40, 4)
                mmio_write(0x20, 0x10, 4)
                mmio_write(0x24, 0x10e000, 4)
                mmio_write(0x2c, (610 << 16) | 32, 4)
                mmio_write(0x30, (16 << 16) | 16, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                for row in range(16):
                    expected = b"".join(struct.pack("<H", 0x1234 if source_seed[row * 8 + col // 8]
                                                     & (0x80 >> (col % 8)) else 0xffff)
                                        for col in range(16))
                    assert request(f"memr {physical_row + row * 1600:#x} 36")["data"] == "3412" + expected.hex() + "3412"
                for row in (-1, 16):
                    assert request(f"memr {physical_row + row * 1600:#x} 36")["data"] == "3412" * 18
                assert request("memr 0xd010e000 128")["data"] == source_seed.hex()

                # Physical comparisons produced the same pixels at 10h, 20h and 30h.
                state = 0x67a9e321
                comparison_seed = bytearray()
                for _ in range(512):
                    state = (state * 1664525 + 1013904223) & 0xffffffff
                    comparison_seed.append(state >> 24)
                request(f"memw 0xd010dfff 5a{comparison_seed.hex()}a5")
                for bit_offset in (0x10, 0x20, 0x30):
                    for row in range(-1, 17):
                        request(f"memw {physical_row + row * 1600:#x} {'3412' * 18}")
                    mmio_write(0x20, bit_offset, 4)
                    mmio_write(0x24, 0x10e000, 4)
                    mmio_write(0x2c, (610 << 16) | 32, 4)
                    mmio_write(0x30, (16 << 16) | 16, 4)
                    assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                    for row in range(16):
                        expected = b"".join(struct.pack("<H", 0x1234 if comparison_seed[row * 8 + col // 8]
                                                         & (0x80 >> (col % 8)) else 0xffff)
                                            for col in range(16))
                        assert request(f"memr {physical_row + row * 1600:#x} 36")["data"] == "3412" + expected.hex() + "3412"
                    for row in (-1, 16):
                        assert request(f"memr {physical_row + row * 1600:#x} 36")["data"] == "3412" * 18
                    assert request("memr 0xd010dfff 514")["data"] == "5a" + comparison_seed.hex() + "a5"

                # Extrapolated relocation and arbitrary existing destination colors.
                request(f"memw 0xd010e100 {source_seed.hex()}")
                for row in range(16):
                    addr = 0xd0000000 + ((630 + row) * 800 + 40) * 2
                    request(f"memw {addr:#x} {'efbe' * 16}")
                mmio_write(0x20, 0x10, 4)
                mmio_write(0x24, 0x10e100, 4)
                mmio_write(0x2c, (630 << 16) | 40, 4)
                mmio_write(0x30, (16 << 16) | 16, 4)
                for row in range(16):
                    addr = 0xd0000000 + ((630 + row) * 800 + 40) * 2
                    expected = b"".join(struct.pack("<H", 0xbeef if source_seed[row * 8 + col // 8]
                                                     & (0x80 >> (col % 8)) else 0xffff)
                                        for col in range(16))
                    assert request(f"memr {addr:#x} 32")["data"] == expected.hex()

                # Windows uses the same mono source with the GXand ROP.
                and_seed = [((0x4567 + i * 0x103) & 0xffff) for i in range(16 * 16)]
                request(f"memw 0xd010e000 {source_seed.hex()}")
                and_row = 0xd0000000 + (610 * 800 + 31) * 2
                for row in range(-1, 17):
                    if 0 <= row < 16:
                        values = and_seed[row * 16:(row + 1) * 16]
                    else:
                        values = [0x1234] * 16
                    request(f"memw {and_row + row * 1600:#x} "
                            f"{struct.pack('<18H', 0x1234, *values, 0x4321).hex()}")
                mmio_write(0x0c, 0xffff, 4)
                mmio_write(0x10, 0, 4)
                mmio_write(4, 0x62080e40, 4)
                mmio_write(0x20, 0, 4)
                mmio_write(0x24, 0x10e000, 4)
                mmio_write(0x2c, (610 << 16) | 32, 4)
                mmio_write(0x30, (16 << 16) | 16, 4)
                for row in range(16):
                    expected = b"".join(
                        struct.pack("<H", and_seed[row * 16 + col]
                                    if source_seed[row * 8 + col // 8] & (0x80 >> (col % 8)) else 0)
                        for col in range(16)
                    )
                    actual = request(f"memr {and_row + row * 1600:#x} 36")["data"]
                    assert actual == "3412" + expected.hex() + "2143", (row, actual, expected.hex())
                for row in (-1, 16):
                    assert request(f"memr {and_row + row * 1600:#x} 36")["data"] == \
                           "3412" * 17 + "2143"
                assert request("memr 0xd010e000 128")["data"] == source_seed.hex()

                # Physical 32x32 source pattern under both tested register states.
                mmio_write(0x16, 0x0640, 2)
                mmio_write(4, 0x620b0e40, 4)
                first_seed = bytes(((i * 73 + 19) ^ (i * 11)) & 0xff for i in range(512))
                sparse_seed = bytes(((i * 43 + 37) ^ (i >> 2) ^ (i >> 4)) & 0xff for i in range(31 * 16))
                request(f"memw 0xd010e000 {first_seed.hex()}")
                for row in range(1, 32):
                    data = sparse_seed[(row - 1) * 16:row * 16]
                    request(f"memw {0xd010e000 + row * 1600:#x} {data.hex()}")
                cases = [(0x0640, 1600, 0x60)]
                cases.extend((0x0004, 4, offset) for offset in range(0, 0x70, 0x10))
                for pitch_word, stride, bit_offset in cases:
                    mmio_write(0x14, pitch_word, 2)
                    for row in range(34):
                        addr = 0xd0000000 + ((610 + row) * 800 + 32) * 2
                        request(f"memw {addr:#x} {'3412' * 34}")
                    mmio_write(0x20, bit_offset, 4)
                    mmio_write(0x24, 0x10e000, 4)
                    mmio_write(0x2c, (611 << 16) | 33, 4)
                    mmio_write(0x30, (32 << 16) | 32, 4)
                    assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                    for row in range(34):
                        addr = 0xd0000000 + ((610 + row) * 800 + 32) * 2
                        if row in (0, 33):
                            expected = "3412" * 34
                        else:
                            source = (first_seed[(row - 1) * 4:] if stride == 4 else
                                      first_seed if row == 1 else sparse_seed[(row - 2) * 16:(row - 1) * 16])
                            pixels = b"".join(struct.pack("<H", 0x1234 if source[col // 8] &
                                                         (0x80 >> (col % 8)) else 0xffff)
                                              for col in range(32))
                            expected = "3412" + pixels.hex() + "3412"
                        assert request(f"memr {addr:#x} 68")["data"] == expected

                # The 32-pixel VRAM monochrome path generalizes across row counts.
                short_source = bytes(((row * 37 + byte * 91 + 0x5a) & 0xff)
                                     for row in range(11) for byte in range(4))
                request(f"memw 0xd010e000 {short_source.hex()}")
                short_x, short_y = 32, 650
                for row in range(13):
                    address = 0xd0000000 + ((short_y + row) * 800 + short_x) * 2
                    request(f"memw {address:#x} {'3412' * 34}")
                mmio_write(0x14, 4, 2)
                mmio_write(0x20, 0x60, 4)
                mmio_write(0x24, 0x10e000, 4)
                mmio_write(0x2c, ((short_y + 1) << 16) | (short_x + 1), 4)
                mmio_write(0x30, (11 << 16) | 32, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                for row in range(13):
                    address = 0xd0000000 + ((short_y + row) * 800 + short_x) * 2
                    if row in (0, 12):
                        expected = "3412" * 34
                    else:
                        source = short_source[(row - 1) * 4:row * 4]
                        pixels = b"".join(
                            struct.pack("<H", 0x1234 if source[col // 8] & (0x80 >> (col % 8)) else 0xffff)
                            for col in range(32)
                        )
                        expected = "3412" + pixels.hex() + "3412"
                    assert request(f"memr {address:#x} 68")["data"] == expected

                # The 31-pixel, one-bit-shifted command is an unmeasured extrapolation.
                shifted_source = bytes(((i * 73 + 19) ^ (i * 11)) & 0xff for i in range(128))
                request(f"memw 0xd010e000 {shifted_source.hex()}")
                for shifted_height in (11, 32):
                    for row in range(shifted_height + 2):
                        address = 0xd0000000 + ((610 + row) * 800 + 32) * 2
                        request(f"memw {address:#x} {'3412' * 33}")
                    mmio_write(0x20, 1, 4)
                    mmio_write(0x24, 0x10e000, 4)
                    mmio_write(0x2c, (611 << 16) | 33, 4)
                    mmio_write(0x30, (shifted_height << 16) | 31, 4)
                    assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                    for row in range(shifted_height + 2):
                        address = 0xd0000000 + ((610 + row) * 800 + 32) * 2
                        if row in (0, shifted_height + 1):
                            expected = "3412" * 33
                        else:
                            source = shifted_source[(row - 1) * 4:row * 4]
                            pixels = b"".join(
                                struct.pack("<H", 0x1234 if source[(col + 1) // 8] &
                                            (0x80 >> ((col + 1) % 8)) else 0xffff)
                                for col in range(31)
                            )
                            expected = "3412" + pixels.hex() + "3412"
                        assert request(f"memr {address:#x} 66")["data"] == expected
                    assert request("memr 0xd010e000 128")["data"] == shifted_source.hex()
                mmio_write(0x14, 0x0640, 2)

                # The physical 6x11 host transfer gives identical results for both source values.
                mmio_write(0x16, 0x0640, 2)
                mmio_write(0x14, 4, 2)
                seed = bytes(((i * 73 + 19) ^ (i * 11)) & 0xff for i in range(512))
                request(f"memw 0xd010e000 {seed.hex()}")
                for source in (0, 0x10e000):
                    for row in range(13):
                        addr = 0xd0000000 + ((610 + row) * 800 + 32) * 2
                        request(f"memw {addr:#x} {'3412' * 8}")
                    mmio_write(0x0c, 0xffff, 4)
                    mmio_write(0x10, 0x03ef, 4)
                    mmio_write(0x18, (611 << 16) | 32, 4)
                    mmio_write(0x1c, (624 << 16) | 69, 4)
                    mmio_write(4, 0x660c0ec4, 4)
                    mmio_write(0x20, 0, 4)
                    mmio_write(0x24, source, 4)
                    mmio_write(0x2c, (611 << 16) | 33, 4)
                    mmio_write(0x30, (11 << 16) | 6, 4)
                    for index, value in enumerate((0x84780000, 0x84848484, 0x00788484)):
                        mmio_write(0x100000 + index * 4, value, 4)
                        assert bool(int(request(f"memr {mmio:#x} 1")["data"], 16) & 1) == (index < 2)
                    for row in range(13):
                        addr = 0xd0000000 + ((610 + row) * 800 + 32) * 2
                        if row in (0, 12):
                            expected = "3412" * 8
                        else:
                            bits = bytes.fromhex("0000788484848484848478")[row - 1]
                            pixels = b"".join(struct.pack("<H", 0xffff if bits & (0x80 >> col) else 0x1234)
                                              for col in range(6))
                            expected = "3412" + pixels.hex() + "3412"
                        assert request(f"memr {addr:#x} 16")["data"] == expected
                    assert request("memr 0xd010e000 512")["data"] == seed.hex()

                # Wider host-monochrome rows continue across byte and dword boundaries.
                wide_x, wide_y, wide_width, wide_height = 200, 620, 11, 11
                wide_row_bytes = (wide_width + 7) // 8
                wide_pattern = bytes(
                    (0xa5 ^ (row * 19)) & 0xff if col == 0 else
                    (0xe0 >> (row % 4)) & 0xe0
                    for row in range(wide_height) for col in range(wide_row_bytes)
                )
                wide_base = 0xd0000000 + (wide_y * 800 + wide_x - 1) * 2
                for row in range(wide_height):
                    request(f"memw {wide_base + row * 1600:#x} {'3412' * (wide_width + 2)}")
                mmio_write(0x0c, 0, 4)
                mmio_write(0x10, 0x7bef, 4)
                mmio_write(0x18, ((wide_y - 1) << 16) | (wide_x - 1), 4)
                mmio_write(0x1c, ((wide_y + wide_height) << 16) |
                           (wide_x + wide_width), 4)
                mmio_write(4, 0x660c0ec4, 4)
                mmio_write(0x20, 0, 4)
                mmio_write(0x24, 0, 4)
                mmio_write(0x2c, (wide_y << 16) | wide_x, 4)
                mmio_write(0x30, (wide_height << 16) | wide_width, 4)
                wide_stream = wide_pattern + bytes((-len(wide_pattern)) % 4)
                for offset in range(0, len(wide_stream), 4):
                    value = struct.unpack_from("<I", wide_stream, offset)[0]
                    mmio_write(0x100000 + offset, value, 4)
                    assert bool(int(request(f"memr {mmio:#x} 1")["data"], 16) & 1) == \
                           (offset + 4 < len(wide_stream))
                for row in range(wide_height):
                    expected_pixels = [0x1234]
                    for col in range(wide_width):
                        byte = wide_pattern[row * wide_row_bytes + col // 8]
                        expected_pixels.append(
                            0 if byte & (0x80 >> (col & 7)) else 0x1234
                        )
                    expected_pixels.append(0x1234)
                    expected = struct.pack("<13H", *expected_pixels).hex()
                    actual = request(f"memr {wide_base + row * 1600:#x} 26")["data"]
                    assert actual == expected, f"wide monochrome row {row}: {actual} != {expected}"

                # Three additional physical glyphs, each with a separate zero-source control.
                mmio_write(0x0c, 0xffff, 4)
                mmio_write(0x2c, (611 << 16) | 33, 4)
                glyphs = (
                    (5, 8, (608 << 16) | 24, (621 << 16) | 61,
                     (0x88880000, 0x68988888), bytes.fromhex("0000888888889868")),
                    (2, 10, (610 << 16) | 18, (623 << 16) | 55,
                     (0x80800000, 0x808080c0, 0x80804080), bytes.fromhex("00008080c08080808040")),
                    (1, 11, (611 << 16) | 15, (624 << 16) | 52,
                     (0x80800000, 0x80808080, 0x00808080), bytes.fromhex("0000808080808080808080")),
                    (7, 11, (609 << 16) | 31, (622 << 16) | 40,
                     (0x38c655aa, 0x82fe1ce0, 0x0000d66c), bytes.fromhex("aa55c638e01cfe826cd600")),
                )
                for width, height, clip_lt, clip_rb, words, bits_by_row in glyphs:
                    for source in (0, 0x10e000):
                        for row in range(13):
                            addr = 0xd0000000 + ((610 + row) * 800 + 32) * 2
                            request(f"memw {addr:#x} {'3412' * 8}")
                        mmio_write(0x18, clip_lt, 4)
                        mmio_write(0x1c, clip_rb, 4)
                        mmio_write(0x24, source, 4)
                        mmio_write(0x30, (height << 16) | width, 4)
                        for index, value in enumerate(words):
                            mmio_write(0x100000 + index * 4, value, 4)
                            assert bool(int(request(f"memr {mmio:#x} 1")["data"], 16) & 1) == (index < len(words) - 1)
                        for row in range(13):
                            addr = 0xd0000000 + ((610 + row) * 800 + 32) * 2
                            expected = b"".join(struct.pack("<H", 0xffff if 1 <= row <= height and
                                                           1 <= col <= width and
                                                           bits_by_row[row - 1] & (0x80 >> (col - 1))
                                                           else 0x1234) for col in range(8))
                            actual = request(f"memr {addr:#x} 16")["data"]
                            assert actual == expected.hex(), (
                                f"mono {width}x{height} source={source:#x} row={row}: "
                                f"{actual} != {expected.hex()}"
                            )
                        assert request("memr 0xd010e000 512")["data"] == seed.hex()

                # Other widths and heights within that range are extrapolated.
                for width, height, words, rows in (
                    (1, 1, (0x00000080,), bytes.fromhex("80")),
                    (5, 11, (0x80800000, 0xc0a09080, 0x008890a0),
                     bytes.fromhex("000080808090a0c0a09088")),
                    (4, 8, (0x90900000, 0x90906060), bytes.fromhex("0000909060609090")),
                    (5, 10, (0x88f00000, 0xf0888888, 0x88f08080),
                     bytes.fromhex("0000f088888888f08080")),
                ):
                    for row in range(13):
                        addr = 0xd0000000 + ((610 + row) * 800 + 32) * 2
                        request(f"memw {addr:#x} {'3412' * 8}")
                    mmio_write(0x18, (610 << 16) | 32, 4)
                    mmio_write(0x1c, (623 << 16) | 40, 4)
                    mmio_write(0x24, 0x10e000, 4)
                    mmio_write(0x30, (height << 16) | width, 4)
                    for index, value in enumerate(words):
                        mmio_write(0x100000 + index * 4, value, 4)
                        assert bool(int(request(f"memr {mmio:#x} 1")["data"], 16) & 1) == (index < len(words) - 1)
                    for row in range(13):
                        bits = rows[row - 1] if 1 <= row <= height else 0
                        expected = b"".join(struct.pack("<H", 0xffff if 1 <= col <= width and
                                                       bits & (0x80 >> (col - 1)) else 0x1234)
                                            for col in range(8))
                        addr = 0xd0000000 + ((610 + row) * 800 + 32) * 2
                        assert request(f"memr {addr:#x} 16")["data"] == expected.hex()

                # A different full-coverage clip for the verified 5x8 shape is extrapolated.
                mmio_write(0x18, (611 << 16) | 33, 4)
                mmio_write(0x1c, (619 << 16) | 38, 4)
                mmio_write(0x24, 0x10e000, 4)
                for row in range(13):
                    addr = 0xd0000000 + ((610 + row) * 800 + 32) * 2
                    request(f"memw {addr:#x} {'3412' * 8}")
                mmio_write(0x30, (8 << 16) | 5, 4)
                mmio_write(0x100000, 0x88880000, 4)
                mmio_write(0x100004, 0x68988888, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                for row in range(13):
                    bits = bytes.fromhex("0000888888889868")[row - 1] if 1 <= row <= 8 else 0
                    expected = b"".join(struct.pack("<H", 0xffff if 1 <= col <= 5 and
                                                   bits & (0x80 >> (col - 1)) else 0x1234)
                                        for col in range(8))
                    addr = 0xd0000000 + ((610 + row) * 800 + 32) * 2
                    assert request(f"memr {addr:#x} 16")["data"] == expected.hex()

                # The larger first Windows fill is an extrapolation from that probe.
                mmio_write(4, 0x620c0e08, 4)
                mmio_write(0x0c, 0x1234, 4)
                mmio_write(0x2c, 0, 4)
                mmio_write(0x30, (600 << 16) | 800, 4)
                for offset in (0, (300 * 800 + 400) * 2, (600 * 800 - 1) * 2):
                    assert request(f"memr {0xd0000000 + offset:#x} 2")["data"] == "3412"
                mmio_write(0x0c, 0, 4)
                mmio_write(0x30, (600 << 16) | 800, 4)

                # The same XY fill in a 640-pixel, 16-bit full-screen mode.
                for row in (0, 479, 480):
                    request(f"memw {0xd0000000 + (row * 640 + 638) * 2:#x} 34123412")
                mmio_write(4, 0x620c0a08, 4)
                mmio_write(0x0c, 0xabcd, 4)
                mmio_write(0x2c, 639, 4)
                mmio_write(0x30, (480 << 16) | 1, 4)
                for row, expected in ((0, "3412cdab"), (479, "3412cdab"), (480, "34123412")):
                    assert request(f"memr {0xd0000000 + (row * 640 + 638) * 2:#x} 4")["data"] == expected

                # Host-to-screen transfers use the selected destination pitch too.
                for row in (0, 1, 2):
                    request(f"memw {0xd0000000 + (row * 640 + 10) * 2:#x} {'3412' * 6}")
                mmio_write(4, 0x620c0a80, 4)
                mmio_write(0x24, 0, 4)
                mmio_write(0x2c, 11, 4)
                mmio_write(0x30, (2 << 16) | 4, 4)
                for offset, value in ((0, 0x11112222), (4, 0x33334444),
                                      (0, 0x55556666), (4, 0x77778888)):
                    mmio_write(0x100000 + offset, value, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                assert request(f"memr {0xd0000000 + 10 * 2:#x} 12")["data"] == "341222221111444433333412"
                assert request(f"memr {0xd0000000 + (640 + 10) * 2:#x} 12")["data"] == "341266665555888877773412"
                assert request(f"memr {0xd0000000 + (1280 + 10) * 2:#x} 12")["data"] == "3412" * 6

                for row in range(11):
                    request(f"memw {0xd0000000 + ((5 + row) * 640 + 6) * 2:#x} {'3412' * 8}")
                mmio_write(4, 0x660c0ac4, 4)
                mmio_write(0x0c, 0xffff, 4)
                mmio_write(0x18, (5 << 16) | 7, 4)
                mmio_write(0x1c, (16 << 16) | 13, 4)
                mmio_write(0x20, 0, 4)
                mmio_write(0x2c, (5 << 16) | 7, 4)
                mmio_write(0x30, (11 << 16) | 6, 4)
                for offset, value in ((0, 0xffffffff), (4, 0xffffffff), (8, 0x00ffffff)):
                    mmio_write(0x100000 + offset, value, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                for row in range(11):
                    assert request(f"memr {0xd0000000 + ((5 + row) * 640 + 6) * 2:#x} 16")["data"] == \
                           "3412" + "ffff" * 6 + "3412"

                # Diablo's exit exposed the same host-monochrome operation in 8-bit mode.
                for row in range(11):
                    request(f"memw {0xd0000000 + (39 + row) * 640 + 94:#x} {'12' * 8}")
                mmio_write(4, 0x660c09c4, 4)
                mmio_write(0x0c, 0xffff, 4)
                mmio_write(0x18, (41 << 16) | 96, 4)
                mmio_write(0x1c, (48 << 16) | 100, 4)
                mmio_write(0x20, 0, 4)
                mmio_write(0x2c, (40 << 16) | 95, 4)
                mmio_write(0x30, (9 << 16) | 6, 4)
                for offset, value in ((0, 0x00fc54a8), (4, 0x30c00480), (8, 0x00000048)):
                    mmio_write(0x100000 + offset, value, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                pattern = bytes.fromhex("a854fc008004c03048")
                for row in range(11):
                    y = 39 + row
                    bits = pattern[y - 40] if 40 <= y < 49 else 0
                    expected = bytes(0xff if 41 <= y < 48 and 96 <= x < 100 and
                                     bits & (0x80 >> (x - 95)) else 0x12
                                     for x in range(94, 102))
                    assert bytes.fromhex(request(f"memr {0xd0000000 + y * 640 + 94:#x} 8")["data"]) == expected

                # The same decoded operation supports an 8-bit destination.
                request("memw 0xd0000190 123456")
                mmio_write(4, 0x620c0908, 4)
                mmio_write(0x0c, 0xabab, 4)
                mmio_write(0x2c, (0 << 16) | 401, 4)
                mmio_write(0x30, (1 << 16) | 1, 4)
                assert request("memr 0xd0000190 3")["data"] == "12ab56"
                request("memw 0xd0000190 000000")

                # DxDiag starts this unclipped linear fill by writing the destination.
                mmio_write(4, 0x700c0e08, 4)
                mmio_write(0x0c, 0xffff, 4)
                mmio_write(0x10, 0x000f, 4)
                mmio_write(0x18, 0x004c0074, 4)
                mmio_write(0x1c, 0x005e0287, 4)
                mmio_write(0x14, 0x06400004, 4)
                mmio_write(0x30, (472 << 16) | 672, 4)
                assert request(f"memr {0xd0000000 + (64 * 800 + 64) * 2:#x} 2")["data"] == "0000"
                mmio_write(0x2c, (64 * 800 + 64) * 2, 4)
                for y, expected in ((63, "000000"), (64, "0000ffff"),
                                    (535, "0000ffff"), (536, "000000")):
                    address = 0xd0000000 + (y * 800 + 63) * 2
                    actual = request(f"memr {address:#x} {len(expected) // 2}")["data"]
                    assert actual == expected, (y, expected, actual)
                assert request(f"memr {0xd0000000 + (64 * 800 + 735) * 2:#x} 4")["data"] == "ffff0000"
                mmio_write(0x0c, 0, 4)
                mmio_write(0x2c, (64 * 800 + 64) * 2, 4)

                # The back buffer starts at 0xea600 and has a 400-byte pitch.
                back_buffer = 0xd0000000 + 0xea600
                request(f"memw {back_buffer - 2:#x} 3412")
                request(f"memw {back_buffer + 80000:#x} 7856")
                mmio_write(0x14, 0x01900004, 4)
                mmio_write(0x0c, 0xabcd, 4)
                mmio_write(0x30, (200 << 16) | 200, 4)
                mmio_write(0x2c, 0xea600, 4)
                assert request(f"memr {back_buffer - 2:#x} 4")["data"] == "3412cdab"
                assert request(f"memr {back_buffer + 400 * 100:#x} 2")["data"] == "cdab"
                assert request(f"memr {back_buffer + 80000 - 2:#x} 4")["data"] == "cdab7856"
                mmio_write(0x0c, 0, 4)
                mmio_write(0x2c, 0xea600, 4)

                # D6 measured alternating foreground bytes in indexed linear fills.
                # Exercise both byte phases, overlapping rows, and a page crossing.
                base = 0xd00a0ff0
                saved = request(f"memr {base:#x} 128")["data"]
                for control, color, pixel_bytes, width, height, pitch, dest in (
                    (0x600c0908, 0x1234ab, 1, 4, 2, 10, 14),
                    (0x700c0908, 0x1234ab, 1, 7, 3, 10, 15),
                    (0x700c0908, 0x1234ab, 1, 7, 3, 3, 14),
                    (0x700c0908, 0x1234ab, 1, 1, 3, 3, 15),
                    (0x700c0a08, 0x1234abcd, 2, 7, 3, 18, 14),
                    (0x700c0a08, 0x12345656, 2, 7, 3, 4, 14),
                    (0x700c0a08, 0x1234abcd, 2, 1, 3, 4, 14),
                    (0x700c0a08, 0x1234abcd, 2, 7, 3, 4, 14),
                ):
                    expected = bytearray(b"\xa5" * 128)
                    for row in range(height):
                        start = dest + row * pitch
                        for i in range(start, start + width * pixel_bytes):
                            expected[i] = (color >> (8 * (i & 1))) & 0xff
                    request(f"memw {base:#x} {'a5' * 128}")
                    mmio_write(4, control, 4)
                    mmio_write(0x0c, color, 4)
                    mmio_write(0x14, (pitch << 16) | 4, 4)
                    dst = (base & 0x1fffff) + dest
                    extent = (height << 16) | width
                    if control & 0x10000000:
                        mmio_write(0x30, extent, 4)
                        mmio_write(0x2c, dst, 4)
                    else:
                        mmio_write(0x2c, dst, 4)
                        mmio_write(0x30, extent, 4)
                    assert request(f"memr {base:#x} 128")["data"] == expected.hex()
                request(f"memw {base:#x} {saved}")

                # Physical NMF60: destination is latched; extent starts a 16-bit linear fill.
                destination_rows = [0xd0000000 + row * 1600 for row in range(610, 615)]
                saved_rows = [request(f"memr {address:#x} 1600")["data"]
                              for address in destination_rows]
                alternate_rows = [0xd0000000 + row * 1600 + 108 * 2 for row in range(88, 92)]
                alternate_before = [request(f"memr {address:#x} 32")["data"]
                                    for address in alternate_rows]
                mmio_write(0x0c, 0xf800, 4)
                mmio_write(4, 0x620c0e08, 4)
                mmio_write(0x2c, 610 << 16, 4)
                mmio_write(0x30, (1 << 16) | 1, 4)
                for address in destination_rows:
                    request(f"memw {address:#x} {'3412' * 800}")
                mmio_write(0x14, 0x06400010, 4)
                mmio_write(0x0c, 0x5aa5, 4)
                mmio_write(4, 0x600c0a08, 4)
                mmio_write(0x2c, 611 * 1600 + 16, 4)
                for address in destination_rows:
                    assert request(f"memr {address:#x} 1600")["data"] == "3412" * 800
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                mmio_write(0x30, (2 << 16) | 4, 4)
                for row, address in enumerate(destination_rows):
                    expected = bytearray(b"\x34\x12" * 800)
                    if row in (1, 2):
                        expected[16:24] = b"\xa5\x5a" * 4
                    assert request(f"memr {address:#x} 1600")["data"] == expected.hex()
                for address, expected in zip(alternate_rows, alternate_before):
                    assert request(f"memr {address:#x} 32")["data"] == expected
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                for address, data in zip(destination_rows, saved_rows):
                    request(f"memw {address:#x} {data}")

                # Linear solid-source ROPs: phase is irrelevant without pattern fill.
                base = 0xd00a0ff0
                saved = request(f"memr {base:#x} 64")["data"]
                for pixel_bytes in (1, 2):
                    for trigger_dst in (False, True):
                        for phase in range(8):
                            for rop in range(16):
                                initial = bytes((i * 37 + 19) & 0xff for i in range(64))
                                expected = bytearray(initial)
                                pitch = 4
                                mask = (1 << (8 * pixel_bytes)) - 1
                                foreground = 0x5aa5
                                first_byte = 9 if pixel_bytes == 1 else 8
                                for row in range(3):
                                    for col in range(3):
                                        start = first_byte + row * pitch + col * pixel_bytes
                                        source = foreground >> (8 * (start & 1)) if pixel_bytes == 1 else foreground
                                        destination = int.from_bytes(expected[start:start + pixel_bytes], "little")
                                        result = expected_rop(rop, source & mask, destination, mask)
                                        expected[start:start + pixel_bytes] = result.to_bytes(pixel_bytes, "little")
                                request(f"memw {base:#x} {initial.hex()}")
                                control = (0x60000008 | (phase << 20) | (rop << 16) |
                                           (0x0900 if pixel_bytes == 1 else 0x0a00) |
                                           (0x10000000 if trigger_dst else 0))
                                mmio_write(4, control, 4)
                                mmio_write(0x0c, foreground, 4)
                                mmio_write(0x14, pitch << 16, 4)
                                dst = (base & 0x1fffff) + first_byte
                                first, second = ((0x30, (3 << 16) | 3), (0x2c, dst)) if trigger_dst else \
                                                ((0x2c, dst), (0x30, (3 << 16) | 3))
                                mmio_write(*first, 4)
                                assert request(f"memr {base:#x} 64")["data"] == initial.hex()
                                mmio_write(*second, 4)
                                assert request(f"memr {base:#x} 64")["data"] == expected.hex(), \
                                       (pixel_bytes, trigger_dst, phase, rop)
                                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                request(f"memw {base:#x} {saved}")

                # Linear screen copies use the same independent ROP and phase fields.
                base = 0xd00a0ff0
                saved = request(f"memr {base:#x} 128")["data"]
                for pixel_bytes in (1, 2):
                    for trigger_dst in (False, True):
                        for phase in range(8):
                            for rop in range(16):
                                initial = bytes((i * 37 + 19) & 0xff for i in range(128))
                                expected = bytearray(initial)
                                pitch = 16
                                mask = (1 << (8 * pixel_bytes)) - 1
                                for row in range(3):
                                    for col in range(3):
                                        source_index = 64 + row * pitch + col * pixel_bytes
                                        dest_index = 8 + row * pitch + col * pixel_bytes
                                        source = int.from_bytes(expected[source_index:source_index + pixel_bytes], "little")
                                        destination = int.from_bytes(expected[dest_index:dest_index + pixel_bytes], "little")
                                        result = expected_rop(rop, source, destination, mask)
                                        expected[dest_index:dest_index + pixel_bytes] = result.to_bytes(pixel_bytes, "little")
                                request(f"memw {base:#x} {initial.hex()}")
                                control = (0x60000000 | (phase << 20) | (rop << 16) |
                                           (0x0900 if pixel_bytes == 1 else 0x0a00) |
                                           (0x10000000 if trigger_dst else 0))
                                mmio_write(4, control, 4)
                                mmio_write(0x14, (pitch << 16) | pitch, 4)
                                mmio_write(0x24, 0xa1030, 4)
                                first, second = ((0x30, (3 << 16) | 3), (0x2c, 0xa0ff8)) if trigger_dst else \
                                                ((0x2c, 0xa0ff8), (0x30, (3 << 16) | 3))
                                mmio_write(*first, 4)
                                assert request(f"memr {base:#x} 128")["data"] == initial.hex()
                                mmio_write(*second, 4)
                                assert request(f"memr {base:#x} 128")["data"] == expected.hex(), \
                                       (pixel_bytes, trigger_dst, phase, rop)
                                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                request(f"memw {base:#x} {saved}")

                # Linear VRAM monochrome expansion shares ROP, phase and trigger decoding.
                base = 0xd00a0ff0
                saved = request(f"memr {base:#x} 128")["data"]
                for pixel_bytes in (1, 2):
                    for trigger_dst in (False, True):
                        for transparent in (False, True):
                            for phase in (0, 5):
                                for rop in range(16):
                                    initial = bytes((i * 37 + 19) & 0xff for i in range(128))
                                    expected = bytearray(initial)
                                    mask = (1 << (8 * pixel_bytes)) - 1
                                    for row in range(3):
                                        for col in range(5):
                                            bit = col + 3
                                            is_fg = bool(expected[64 + row * 2 + bit // 8] & (0x80 >> (bit & 7)))
                                            if transparent and not is_fg:
                                                continue
                                            source = (0x5aa5 if is_fg else 0xc36d) & mask
                                            dest_index = 8 + row * 16 + col * pixel_bytes
                                            destination = int.from_bytes(expected[dest_index:dest_index + pixel_bytes], "little")
                                            result = expected_rop(rop, source, destination, mask)
                                            expected[dest_index:dest_index + pixel_bytes] = result.to_bytes(pixel_bytes, "little")
                                    request(f"memw {base:#x} {initial.hex()}")
                                    control = (0x60000040 | (phase << 20) | (rop << 16) |
                                               (0x0900 if pixel_bytes == 1 else 0x0a00) |
                                               (0x10000000 if trigger_dst else 0) |
                                               (4 if transparent else 0))
                                    mmio_write(4, control, 4)
                                    mmio_write(0x0c, 0x5aa5, 4)
                                    mmio_write(0x10, 0xc36d, 4)
                                    mmio_write(0x14, (16 << 16) | 2, 4)
                                    mmio_write(0x20, 3, 4)
                                    mmio_write(0x24, 0xa1030, 4)
                                    first, second = ((0x30, (3 << 16) | 5), (0x2c, 0xa0ff8)) if trigger_dst else \
                                                    ((0x2c, 0xa0ff8), (0x30, (3 << 16) | 5))
                                    mmio_write(*first, 4)
                                    assert request(f"memr {base:#x} 128")["data"] == initial.hex()
                                    mmio_write(*second, 4)
                                    assert request(f"memr {base:#x} 128")["data"] == expected.hex(), \
                                           (pixel_bytes, trigger_dst, transparent, phase, rop)
                                    assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                request(f"memw {base:#x} {saved}")

                # Linear host-color transfers apply the same ROP per streamed byte.
                base = 0xd00a0ff0
                saved = request(f"memr {base:#x} 64")["data"]
                host_data = bytes((i * 43 + 29) & 0xff for i in range(16))
                for pixel_bytes in (1, 2):
                    for trigger_dst in (False, True):
                        for phase in (0, 5):
                            for rop in range(16):
                                initial = bytes((i * 37 + 19) & 0xff for i in range(64))
                                expected = bytearray(initial)
                                row_bytes = 4 * pixel_bytes
                                for i in range(row_bytes * 2):
                                    dest = 8 + (i // row_bytes) * 16 + i % row_bytes
                                    source, destination = host_data[i], expected[dest]
                                    expected[dest] = expected_rop(rop, source, destination, 0xff)
                                request(f"memw {base:#x} {initial.hex()}")
                                control = (0x60000080 | (phase << 20) | (rop << 16) |
                                           (0x0900 if pixel_bytes == 1 else 0x0a00) |
                                           (0x10000000 if trigger_dst else 0))
                                mmio_write(4, control, 4)
                                mmio_write(0x14, 16 << 16, 4)
                                mmio_write(0x24, 0, 4)
                                first, second = ((0x30, (2 << 16) | 4), (0x2c, 0xa0ff8)) if trigger_dst else \
                                                ((0x2c, 0xa0ff8), (0x30, (2 << 16) | 4))
                                mmio_write(*first, 4)
                                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                                mmio_write(*second, 4)
                                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1
                                for i in range(0, row_bytes * 2, 4):
                                    offset = i if not (phase & 1) else i % row_bytes
                                    mmio_write(0x100000 + offset, int.from_bytes(host_data[i:i + 4], "little"), 4)
                                assert request(f"memr {base:#x} 64")["data"] == expected.hex(), \
                                       (pixel_bytes, trigger_dst, phase, rop)
                                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                request(f"memw {base:#x} {saved}")

                # Source-independent ROPs must not read or validate the unused source.
                base = 0xd00a0ff0
                saved = request(f"memr {base:#x} 128")["data"]
                for pixel_bytes in (1, 2):
                    for reverse in (False, True):
                        for trigger_dst in (False, True):
                            for rop in (0, 5, 10, 15):
                                initial = bytes((i * 37 + 19) & 0xff for i in range(128))
                                expected = bytearray(initial)
                                mask = (1 << (8 * pixel_bytes)) - 1
                                for row in range(3):
                                    for col in range(3):
                                        index = 8 + row * 16 + col * pixel_bytes
                                        destination = int.from_bytes(expected[index:index + pixel_bytes], "little")
                                        result = expected_rop(rop, 0, destination, mask)
                                        expected[index:index + pixel_bytes] = result.to_bytes(pixel_bytes, "little")
                                request(f"memw {base:#x} {initial.hex()}")
                                control = (0x60000000 | (0x13 if reverse else 0) | (rop << 16) |
                                           (0x0900 if pixel_bytes == 1 else 0x0a00) |
                                           (0x10000000 if trigger_dst else 0))
                                mmio_write(4, control, 4)
                                mmio_write(0x14, 16 << 16, 4)
                                mmio_write(0x24, 0x120001, 4)
                                dst = 0xa0ff8 + (32 + 2 * pixel_bytes if reverse else 0)
                                first, second = ((0x30, (3 << 16) | 3), (0x2c, dst)) if trigger_dst else \
                                                ((0x2c, dst), (0x30, (3 << 16) | 3))
                                mmio_write(*first, 4)
                                assert request(f"memr {base:#x} 128")["data"] == initial.hex()
                                mmio_write(*second, 4)
                                assert request(f"memr {base:#x} 128")["data"] == expected.hex(), \
                                       (pixel_bytes, reverse, trigger_dst, rop)
                                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                request(f"memw {base:#x} {saved}")

                # Linear copies with direction bits traverse overlapping rectangles from the
                # corner they are given: X_DEC (2), both Y_DEC bits (11h) or all three.
                base = 0xd00a0ff0
                saved = request(f"memr {base:#x} 128")["data"]
                for direction in (0x02, 0x11, 0x13):
                    for pixel_bytes in (1, 2):
                        x_step = -pixel_bytes if direction & 0x02 else pixel_bytes
                        row_step = -16 if direction & 0x11 else 16
                        dest = 80 - (0 if direction & 0x02 else 2 * pixel_bytes) - (0 if direction & 0x11 else 32)
                        source_anchor = dest - 2 if direction & 0x02 else dest + 2
                        for trigger_dst in (False, True):
                            for phase in (0, 5):
                                for rop in range(16):
                                    initial = bytes((i * 37 + 19) & 0xff for i in range(128))
                                    expected = bytearray(initial)
                                    mask = (1 << (8 * pixel_bytes)) - 1
                                    for row in range(3):
                                        for col in range(3):
                                            source_index = source_anchor + row * row_step + col * x_step
                                            dest_index = dest + row * row_step + col * x_step
                                            source = int.from_bytes(expected[source_index:source_index + pixel_bytes], "little")
                                            destination = int.from_bytes(expected[dest_index:dest_index + pixel_bytes], "little")
                                            result = expected_rop(rop, source, destination, mask)
                                            expected[dest_index:dest_index + pixel_bytes] = result.to_bytes(pixel_bytes, "little")
                                    request(f"memw {base:#x} {initial.hex()}")
                                    control = (0x60000000 | direction | (phase << 20) | (rop << 16) |
                                               (0x0900 if pixel_bytes == 1 else 0x0a00) |
                                               (0x10000000 if trigger_dst else 0))
                                    mmio_write(4, control, 4)
                                    mmio_write(0x14, (16 << 16) | 16, 4)
                                    mmio_write(0x24, 0xa0ff0 + source_anchor, 4)
                                    first, second = ((0x30, (3 << 16) | 3), (0x2c, 0xa0ff0 + dest)) if trigger_dst else \
                                                    ((0x2c, 0xa0ff0 + dest), (0x30, (3 << 16) | 3))
                                    mmio_write(*first, 4)
                                    assert request(f"memr {base:#x} 128")["data"] == initial.hex()
                                    mmio_write(*second, 4)
                                    assert request(f"memr {base:#x} 128")["data"] == expected.hex(), \
                                           (direction, pixel_bytes, trigger_dst, phase, rop)
                                    assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                request(f"memw {base:#x} {saved}")

                # Interleaved rows can have overlapping bounding spans without sharing pixels.
                base = 0xd00a0ff0
                saved = request(f"memr {base:#x} 128")["data"]
                for pixel_bytes in (1, 2):
                    initial = bytes((i * 37 + 19) & 0xff for i in range(128))
                    expected = bytearray(initial)
                    for row in range(4):
                        src = 8 + row * 16
                        expected[src + 4:src + 4 + pixel_bytes] = initial[src:src + pixel_bytes]
                    request(f"memw {base:#x} {initial.hex()}")
                    mmio_write(4, 0x600c0900 if pixel_bytes == 1 else 0x600c0a00, 4)
                    mmio_write(0x14, (16 << 16) | 16, 4)
                    mmio_write(0x24, 0xa0ff8, 4)
                    mmio_write(0x2c, 0xa0ffc, 4)
                    mmio_write(0x30, (4 << 16) | 1, 4)
                    assert request(f"memr {base:#x} 128")["data"] == expected.hex()
                    assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                request(f"memw {base:#x} {saved}")

                source_640 = bytes((i * 73 + 19) & 0xff for i in range(128))
                request(f"memw 0xd010e000 {source_640.hex()}")
                for row in range(-1, 33):
                    address = 0xd0000000 + ((2 + row) * 640 + 95) * 2
                    request(f"memw {address:#x} {'3412' * 34}")
                mmio_write(0x14, 0x05000004, 4)
                mmio_write(4, 0x620b0a40, 4)
                mmio_write(0x0c, 0xffff, 4)
                mmio_write(0x10, 0, 4)
                mmio_write(0x20, 0x60, 4)
                mmio_write(0x24, 0x10e000, 4)
                mmio_write(0x2c, (2 << 16) | 96, 4)
                mmio_write(0x30, (32 << 16) | 32, 4)
                for row in range(-1, 33):
                    expected = [0x1234] * 34
                    if 0 <= row < 32:
                        expected[1:33] = [
                            0x1234 if source_640[row * 4 + col // 8] & (0x80 >> (col % 8)) else 0xffff
                            for col in range(32)
                        ]
                    address = 0xd0000000 + ((2 + row) * 640 + 95) * 2
                    assert request(f"memr {address:#x} 68")["data"] == struct.pack("<34H", *expected).hex()
                assert request("memr 0xd010e000 128")["data"] == source_640.hex()

                # Windows GXinvert ignores both color and disabled clipping registers.
                invert_x, invert_y = 200, 200
                invert_seed = [[((0x1357 + row * 0x2101 + col * 0x0349) & 0xffff)
                                for col in range(12)] for row in range(6)]
                for row, pixels in enumerate(invert_seed):
                    address = 0xd0000000 + ((invert_y - 1 + row) * 800 + invert_x - 2) * 2
                    request(f"memw {address:#x} {struct.pack('<12H', *pixels).hex()}")
                mmio_write(4, 0x62050e08, 4)
                mmio_write(0x0c, 0xffff, 4)
                mmio_write(0x10, 0xbdf7, 4)
                mmio_write(0x18, ((invert_y + 1) << 16) | (invert_x + 2), 4)
                mmio_write(0x1c, ((invert_y + 3) << 16) | (invert_x + 7), 4)
                mmio_write(0x2c, (invert_y << 16) | invert_x, 4)
                mmio_write(0x30, (4 << 16) | 10, 4)
                for row, pixels in enumerate(invert_seed):
                    expected = [
                        pixel ^ 0xffff if 1 <= row < 5 and 2 <= col < 12 else pixel
                        for col, pixel in enumerate(pixels)
                    ]
                    address = 0xd0000000 + ((invert_y - 1 + row) * 800 + invert_x - 2) * 2
                    assert request(f"memr {address:#x} 24")["data"] == \
                           struct.pack("<12H", *expected).hex()
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0

                disjoint_x, disjoint_y = 140, 392
                disjoint_seed = [
                    [((0x2468 + row * 0x0317 + col * 0x0509) & 0xffff)
                     for col in range(99)] for row in range(13)
                ]
                for row, pixels in enumerate(disjoint_seed):
                    address = 0xd0000000 + ((disjoint_y + row) * 800 + disjoint_x) * 2
                    request(f"memw {address:#x} {struct.pack('<99H', *pixels).hex()}")
                mmio_write(0x18, 0x015a0107, 4)
                mmio_write(0x1c, 0x01670157, 4)
                mmio_write(0x2c, (disjoint_y << 16) | disjoint_x, 4)
                mmio_write(0x30, 0x000d0063, 4)
                for row, pixels in enumerate(disjoint_seed):
                    address = 0xd0000000 + ((disjoint_y + row) * 800 + disjoint_x) * 2
                    assert request(f"memr {address:#x} 198")["data"] == \
                           struct.pack("<99H", *(pixel ^ 0xffff for pixel in pixels)).hex()
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0

                # The Windows alternate fill ROP is GXxor.
                xor_fill_x, xor_fill_y = 94, 151
                xor_fill_fg = 0x0f0f
                for row in range(2):
                    pixels = [((0x1234 + row * 0x1111 + col * 0x2345) & 0xffff)
                              for col in range(11)]
                    address = 0xd0000000 + ((xor_fill_y + row) * 800 + xor_fill_x - 2) * 2
                    request(f"memw {address:#x} {struct.pack('<11H', *pixels).hex()}")
                mmio_write(4, 0x62060e08, 4)
                mmio_write(0x0c, xor_fill_fg, 4)
                mmio_write(0x2c, (xor_fill_y << 16) | xor_fill_x, 4)
                mmio_write(0x30, (2 << 16) | 7, 4)
                for row in range(2):
                    pixels = [((0x1234 + row * 0x1111 + col * 0x2345) & 0xffff)
                              for col in range(11)]
                    expected = pixels[:2] + [pixel ^ xor_fill_fg for pixel in pixels[2:9]] + pixels[9:]
                    address = 0xd0000000 + ((xor_fill_y + row) * 800 + xor_fill_x - 2) * 2
                    assert request(f"memr {address:#x} 22")["data"] == \
                           struct.pack("<11H", *expected).hex()
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0

                # X.Org's NM2093 solid fill, GXcopy, 800 pixels wide, 16 bpp.
                mmio_write(4, 0x8b0c0e08, 4)
                mmio_write(0x0c, 0xf800, 2)
                mmio_write(0x2c, (100 << 16) | 100, 4)
                mmio_write(0x30, (3 << 16) | 4, 4)
                for y in range(99, 104):
                    offset = (y * 800 + 99) * 2
                    expected = "0000" + ("00f8" * 4 if 100 <= y < 103 else "0000" * 4) + "0000"
                    assert request(f"memr {0xd0000000 + offset:#x} 12")["data"] == expected
                request("step 200")
                path = root / "mmio-fill.png"
                request(f"screenshot {path}")
                assert png_pixel(path, 101, 101) == (255, 0, 0)
                assert png_pixel(path, 99, 101) == (0, 0, 0)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                request("step 5000")
                request(f"screenshot {path}")
                assert png_pixel(path, 101, 101) == (255, 0, 0)
                assert png_pixel(path, 99, 101) == (0, 0, 0)

                mmio_write(0x0c, 0x07e0, 2)
                mmio_write(0x2c, (102 << 16) | 102, 4)
                mmio_write(0x30, 2, 2)
                assert request(f"memr {0xd0000000 + (102 * 800 + 102) * 2:#x} 4")["data"] == "00f800f8"
                mmio_write(0x32, 2, 2)
                assert request(f"memr {0xd0000000 + (102 * 800 + 102) * 2:#x} 4")["data"] == "e007e007"
                mmio_write(4, 0x8b0c0d08, 4)
                mmio_write(0x0c, 0x5a, 1)
                mmio_write(0x2c, (10 << 16) | 10, 4)
                mmio_write(0x30, (2 << 16) | 3, 4)
                assert request(f"memr {0xd0000000 + 8010:#x} 4")["data"] == "5a5a5a00"
                assert request(f"memr {0xd0000000 + 8810:#x} 4")["data"] == "5a5a5a00"
                mmio_write(0x0c, 0x33, 1)
                mmio_write(0x30, 0, 4)
                assert request(f"memr {0xd0000000 + 8010:#x} 4")["data"] == "5a5a5a00"
                mmio_write(4, 0x8b0c0e08, 4)
                mmio_write(0x0c, 0x1234, 2)
                mmio_write(0x2c, (737 << 16) | 223, 4)
                mmio_write(0x30, (1 << 16) | 1, 4)
                assert request("memr 0xd011fffe 3")["data"] == "3412ff"

                # The same fill takes any ROP; X.Org sends GXxor and GXclear.
                rop_line = 0xd0000000 + (400 * 800 + 40) * 2
                seed = [0x1234, 0x5678, 0x9abc, 0xdef0]
                request(f"memw {rop_line:#x} {struct.pack('<4H', *seed).hex()}")
                for control, expected in ((0x8b060e08, [seed[0], seed[1] ^ 0x0f0f, seed[2] ^ 0x0f0f, seed[3]]),
                                          (0x8b000e08, [seed[0], 0, 0, seed[3]])):
                    mmio_write(4, control, 4)
                    mmio_write(0x0c, 0x0f0f, 2)
                    mmio_write(0x2c, (400 << 16) | 41, 4)
                    mmio_write(0x30, (1 << 16) | 2, 4)
                    assert request(f"memr {rop_line:#x} 8")["data"] == struct.pack("<4H", *expected).hex()
                    assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0

                # XFree86 3.3 host monochrome: transparent with XOR, then opaque.
                mono_rows = [0xd0000000 + ((410 + row) * 800 + 40) * 2 for row in range(2)]
                mono_bits = bytes((0xa0, 0x40, 0x01, 0x00))
                for control, rop, transparent in ((0x8a060ec4, 6, True), (0x8a0c0ec0, 12, False)):
                    for address in mono_rows:
                        request(f"memw {address:#x} {struct.pack('<11H', *([0x1234] * 11)).hex()}")
                    mmio_write(4, control, 4)
                    mmio_write(0x0c, 0x0f0f, 2)
                    mmio_write(0x10, 0x5555, 2)
                    mmio_write(0x20, 0, 4)
                    mmio_write(0x2c, (410 << 16) | 40, 4)
                    mmio_write(0x30, (2 << 16) | 10, 4)
                    mmio_write(0x100000, int.from_bytes(mono_bits, "little"), 4)
                    for row, address in enumerate(mono_rows):
                        expected = []
                        for col in range(10):
                            bit = mono_bits[row * 2 + col // 8] & (0x80 >> (col & 7))
                            if rop == 6:
                                expected.append(0x1234 ^ 0x0f0f if bit else 0x1234)
                            else:
                                expected.append(0x0f0f if bit else 0x5555)
                        expected.append(0x1234)
                        assert request(f"memr {address:#x} 22")["data"] == struct.pack("<11H", *expected).hex()
                    assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0

                # X.Org's NM2093 overlapping screen copies in both directions.
                copy_line = 0xd0000000 + 30 * 800 + 50
                request(f"memw {copy_line:#x} 0102030405060708")
                mmio_write(4, 0x8b0c0d13, 4)
                mmio_write(0x24, (30 << 16) | 54, 4)
                mmio_write(0x2c, (30 << 16) | 56, 4)
                mmio_write(0x30, (1 << 16) | 5, 4)
                assert request(f"memr {copy_line:#x} 8")["data"] == "0102010203040508"
                mmio_write(4, 0x8b0c0d00, 4)
                mmio_write(0x24, (30 << 16) | 52, 4)
                mmio_write(0x2c, (30 << 16) | 50, 4)
                mmio_write(0x30, (1 << 16) | 5, 4)
                assert request(f"memr {copy_line:#x} 8")["data"] == "0102030405040508"

                row100 = 0xd0000000 + (100 * 800 + 300) * 2
                row101 = row100 + 1600
                row102 = row101 + 1600
                request(f"memw {row100:#x} 00f8e007")
                request(f"memw {row101:#x} 1f00ffff")
                request(f"memw {row102:#x} 00000000")
                mmio_write(4, 0x8b0c0e13, 4)
                mmio_write(0x24, (101 << 16) | 301, 4)
                mmio_write(0x2c, (102 << 16) | 301, 4)
                mmio_write(0x30, (2 << 16) | 2, 4)
                assert request(f"memr {row100:#x} 4")["data"] == "00f8e007"
                assert request(f"memr {row101:#x} 4")["data"] == "00f8e007"
                assert request(f"memr {row102:#x} 4")["data"] == "1f00ffff"
                request("step 200")
                path = root / "mmio-copy.png"
                request(f"screenshot {path}")
                assert png_pixel(path, 300, 101) == (255, 0, 0)
                assert png_pixel(path, 300, 102) == (0, 0, 255)

                # Physical 380D 79-pixel overlapping reverse copy and guards.
                copy_line = 0xd0000000 + (610 * 800 + 46) * 2
                copy_seed = [(0x4a31 + i * 0x2d7) & 0xffff for i in range(85)]
                request(f"memw {copy_line:#x} {struct.pack('<85H', *copy_seed).hex()}")
                mmio_write(4, 0x620c0e13, 4)
                mmio_write(0x0c, 0xabcd, 4)
                mmio_write(0x10, 0x7bef, 4)
                mmio_write(0x20, 0x30, 4)
                mmio_write(0x24, (610 * 800 + 126) * 2, 4)
                mmio_write(0x2c, (610 << 16) | 128, 4)
                mmio_write(0x30, (1 << 16) | 79, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                copy_expected = copy_seed.copy()
                copy_expected[4:83] = copy_seed[2:81]
                assert request(f"memr {copy_line:#x} 170")["data"] == struct.pack("<85H", *copy_expected).hex()

                # The physical 60x19 test after both observed register writes.
                copy_rows = 0xd0000000 + (609 * 800 + 64) * 2
                multi_seed = [(0x4a31 + i * 0x2d7) & 0xffff for i in range(21 * 66)]
                for row in range(21):
                    data = struct.pack("<66H", *multi_seed[row * 66:(row + 1) * 66])
                    request(f"memw {copy_rows + row * 1600:#x} {data.hex()}")
                mmio_write(0x16, 0x0640, 2)
                mmio_write(0x14, 0x0640, 2)
                mmio_write(4, 0x620c0e13, 4)
                mmio_write(0x0c, 0xbdf7, 4)
                mmio_write(0x10, 0, 4)
                mmio_write(0x20, 0x30, 4)
                mmio_write(0x24, (628 * 800 + 126) * 2, 4)
                mmio_write(0x2c, (628 << 16) | 128, 4)
                mmio_write(0x30, (19 << 16) | 60, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                for row in range(21):
                    expected = multi_seed[row * 66:(row + 1) * 66]
                    if 1 <= row <= 19:
                        expected[5:65] = multi_seed[row * 66 + 3:row * 66 + 63]
                    assert request(f"memr {copy_rows + row * 1600:#x} 132")["data"] == struct.pack("<66H", *expected).hex()

                forward_seed = [(0x4a31 + i * 0x2d7) & 0xffff for i in range(21 * 5)]
                for row in range(21):
                    data = struct.pack("<5H", *forward_seed[row * 5:(row + 1) * 5])
                    request(f"memw {copy_rows + row * 1600:#x} {data.hex()}")
                mmio_write(4, 0x620c0e00, 4)
                mmio_write(0x24, (610 * 800 + 64) * 2, 4)
                mmio_write(0x2c, (610 << 16) | 66, 4)
                mmio_write(0x30, (19 << 16) | 1, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                for row in range(21):
                    expected = forward_seed[row * 5:(row + 1) * 5]
                    if 1 <= row <= 19:
                        expected[2] = expected[0]
                    assert request(f"memr {copy_rows + row * 1600:#x} 10")["data"] == struct.pack("<5H", *expected).hex()

                # Windows also uses this operation for a wider overlapping copy.
                forward79_base = 0xd0000000 + (577 * 800 + 700) * 2
                forward79_seed = [(0x4a31 + i * 0x2d7) & 0xffff for i in range(98)]
                request(f"memw {forward79_base:#x} {struct.pack('<98H', *forward79_seed).hex()}")
                mmio_write(0x24, 0x000e1bdc, 4)
                mmio_write(0x2c, (577 << 16) | 701, 4)
                mmio_write(0x30, (1 << 16) | 79, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                forward79_expected = forward79_seed.copy()
                forward79_expected[1:80] = forward79_seed[18:97]
                assert request(f"memr {forward79_base:#x} 196")["data"] == \
                       struct.pack("<98H", *forward79_expected).hex()

                # Physical 380D 43x19 reverse copy, including its 17-pixel overlap.
                copy43_base = 0xd0000000 + (577 * 800 + 730) * 2
                copy43_seed = [(0x4a31 + i * 0x2d7) & 0xffff for i in range(21 * 70)]
                for row in range(21):
                    data = struct.pack("<70H", *copy43_seed[row * 70:(row + 1) * 70])
                    request(f"memw {copy43_base + row * 1600:#x} {data.hex()}")
                mmio_write(0x16, 0x0640, 2)
                mmio_write(0x14, 0x0640, 2)
                mmio_write(0x18, 0x00260006, 4)
                mmio_write(0x1c, 0x00330044, 4)
                mmio_write(0x0c, 0xffff, 4)
                mmio_write(0x10, 0x03ef, 4)
                mmio_write(4, 0x620c0e13, 4)
                mmio_write(0x20, 0, 4)
                mmio_write(0x24, 0x000e9316, 4)
                mmio_write(0x2c, (596 << 16) | 796, 4)
                mmio_write(0x30, (19 << 16) | 43, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                expected43 = copy43_seed.copy()
                for row in range(1, 20):
                    expected43[row * 70 + 24:row * 70 + 67] = copy43_seed[
                        row * 70 + 7:row * 70 + 50]
                for row in range(21):
                    expected = struct.pack("<70H", *expected43[row * 70:(row + 1) * 70])
                    assert request(f"memr {copy43_base + row * 1600:#x} 140")["data"] == expected.hex()
                for row in range(21):
                    request(f"memw {copy43_base + row * 1600:#x} " +
                            struct.pack("<70H", *copy43_seed[row * 70:(row + 1) * 70]).hex())
                mmio_write(0x0c, 0xbdf7, 4)
                mmio_write(0x10, 0x7bef, 4)
                mmio_write(4, 0x620c0e13, 4)
                mmio_write(0x20, 0, 4)
                mmio_write(0x24, 0x000e9316, 4)
                mmio_write(0x2c, (596 << 16) | 796, 4)
                mmio_write(0x30, (19 << 16) | 43, 4)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                for row in range(21):
                    expected = struct.pack("<70H", *expected43[row * 70:(row + 1) * 70])
                    assert request(f"memr {copy43_base + row * 1600:#x} 140")["data"] == expected.hex()

                # Generalized screen copies: unrelated source/destination locations,
                # odd source pitches, both pixel depths and both traversal directions.
                source_data = bytes((i * 43 + 17) & 0xff for i in range(256))
                request(f"memw 0xd010d000 {source_data.hex()}")
                for pixel_bytes, reverse in ((1, False), (2, False), (1, True), (2, True)):
                    width, height, stride = 7, 3, 23
                    row_bytes = 800 * pixel_bytes
                    dest_base = 0xd0000000 + (630 * 800 + 293) * pixel_bytes
                    initial = bytes((i * 19 + 83) & 0xff for i in range(9 * pixel_bytes))
                    for row in range(-height, height + 1):
                        request(f"memw {dest_base + row * row_bytes:#x} {initial.hex()}")
                    control = (0x620c0d00 if pixel_bytes == 1 else 0x620c0e00) | (0x13 if reverse else 0)
                    mmio_write(4, control, 4)
                    mmio_write(0x14, (row_bytes << 16) | stride, 4)
                    mmio_write(0x20, 0x2d, 4)
                    source_index = 128 if reverse else 2
                    mmio_write(0x24, 0x10d000 + source_index, 4)
                    mmio_write(0x2c, (630 << 16) | (300 if reverse else 294), 4)
                    mmio_write(0x30, (height << 16) | width, 4)
                    assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                    for row in range(-height, height + 1):
                        expected = bytearray(initial)
                        op_row = -row if reverse else row
                        if 0 <= op_row < height:
                            for col in range(width):
                                src = source_index + (-1 if reverse else 1) * (op_row * stride + col * pixel_bytes)
                                dst = (7 - col if reverse else col + 1) * pixel_bytes
                                expected[dst:dst + pixel_bytes] = source_data[src:src + pixel_bytes]
                        assert request(f"memr {dest_base + row * row_bytes:#x} "
                                       f"{len(initial)}")["data"] == expected.hex()
                assert request("memr 0xd010d000 256")["data"] == source_data.hex()

                # Idle status as read on the physical 380D.
                assert request(f"memr {mmio:#x} 4")["data"] == "00080000"

                def rop2(rop, src, dst):
                    return (((~src & ~dst) if rop & 1 else 0) | ((~src & dst) if rop & 2 else 0) |
                            ((src & ~dst) if rop & 4 else 0) | ((src & dst) if rop & 8 else 0))

                def pixels(values, size):
                    return b"".join((v & (0xffff if size == 2 else 0xff)).to_bytes(size, "little")
                                    for v in values)

                def blt(control, dst, extent, src=0, pitch=0x06400040, fg=0, bg=0, bitoff=0):
                    mmio_write(4, control, 4)
                    mmio_write(0x14, pitch, 4)
                    mmio_write(0x0c, fg, 4)
                    mmio_write(0x10, bg, 4)
                    mmio_write(0x20, bitoff, 4)
                    mmio_write(0x24, src, 4)
                    order = ((0x30, extent), (0x2c, dst)) if control & 0x10000000 else ((0x2c, dst), (0x30, extent))
                    for register, value in order:
                        mmio_write(register, value, 4)
                    assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0

                depths = ((1, 0x0d00), (2, 0x0e00))
                area, source_at, width, height = 0x101d00, 0x108000, 13, 3
                seed = [(0x4a31 + i * 0x2d7) & 0xffff for i in range(width + 3)]
                texels = [(0x1357 + i * 0x0b4f) & 0xffff for i in range(64)]

                def check(size, ys, expected_at):
                    """Compare width+3 pixels per row, one of them left of the rectangle."""
                    for row in range(-1, ys + 1):
                        wanted = list(seed)
                        if 0 <= row < ys:
                            for col in range(width):
                                wanted[col + 1] = expected_at(row, col, seed[col + 1])
                        start = 0xd0000000 + area + row * 800 * size
                        assert request(f"memr {start:#x} {len(seed) * size}")["data"] == pixels(wanted, size).hex()

                def fill_area(size, ys):
                    for row in range(-1, ys + 1):
                        start = 0xd0000000 + area + row * 800 * size
                        request(f"memw {start:#x} {pixels(seed, size).hex()}")

                for size, depth in depths:
                    y, x = divmod(area // size, 800)
                    xy = (y << 16) | (x + 1)
                    extent = (height << 16) | width
                    request(f"memw {0xd0000000 + source_at:#x} {pixels(texels, size).hex()}")
                    # Coordinate fills and copies take any ROP. Sources that the
                    # ROP ignores are not validated.
                    for rop in range(16):
                        uses_source = (rop ^ (rop >> 2)) & 3
                        fill_area(size, height)
                        blt(0x62000008 | (rop << 16) | depth, xy, extent, fg=0x5a5a)
                        check(size, height, lambda row, col, old: rop2(rop, 0x5a5a, old))
                        fill_area(size, height)
                        blt(0x62000000 | (rop << 16) | depth, xy, extent,
                            src=source_at if uses_source else 0x11ffff, pitch=width * size)
                        check(size, height,
                              lambda row, col, old: rop2(rop, texels[row * width + col], old))
                        fill_area(size, height)
                        last = source_at + ((height - 1) * width + width - 1) * size
                        blt(0x62000013 | (rop << 16) | depth,
                            ((y + height - 1) << 16) | (x + width), extent,
                            src=last if uses_source else 0, pitch=width * size)
                        check(size, height,
                              lambda row, col, old: rop2(rop, texels[row * width + col], old))
                    # Pattern fills: the column follows the destination pixel, the
                    # row the destination Y or control bits 20-22 in linear form.
                    mono = bytes((0xcc, 0x66, 0x33, 0x99, 0xf0, 0x81, 0x18, 0x0f))
                    for is_mono in (0, 1):
                        request(f"memw {0xd0000000 + source_at:#x} " +
                                (mono.hex() if is_mono else pixels(texels, size).hex()))
                        # Bit 2 keys colour patterns on a colour, and makes clear
                        # bits of monochrome ones transparent.
                        for linear, rop, phase, trans in ((0, 0x0c, y & 7, 0), (0, 0x06, y & 7, 0),
                                                          (1, 0x0c, 5, 0), (1, 0x05, 2, 0),
                                                          (0, 0x0c, y & 7, 4), (1, 0x06, 3, 4)):
                            if trans and not is_mono:
                                continue
                            fill_area(size, 10)

                            def pattern(row, col, old):
                                column = (area // size + 1 + col) & 7
                                line = (phase + row) & 7
                                if is_mono:
                                    if trans and not mono[line] & (0x80 >> column):
                                        return old
                                    value = 0x1234 if mono[line] & (0x80 >> column) else 0xabcd
                                else:
                                    value = texels[line * 8 + column]
                                return rop2(rop, value, old)

                            control = 0x20 | (is_mono << 6) | (rop << 16) | depth | trans
                            control |= (0x60000000 | (phase << 20)) if linear else 0x62000000
                            blt(control, area + size if linear else xy, (10 << 16) | width, src=source_at,
                                pitch=((800 * size) << 16) | 8, fg=0x1234, bg=0xabcd)
                            check(size, 10, pattern)
                    # Win98 GDI sets bits 20-23 on some linear fills.
                    fill_area(size, height)
                    blt(0x60f60008 | depth, area + size, extent, pitch=(800 * size) << 16, fg=0x0ff0)
                    check(size, height,
                          lambda row, col, old: old ^ (0x0ff0 if size == 2 else
                                                      (0x0f if (area + 1 + col) & 1 else 0xf0)))
                    # NT 3.51 leaves the width field zero in linear forms (ROP 0 here).
                    fill_area(size, height)
                    blt(0x70000000 | (depth & 0x300), area + size, extent, pitch=(800 * size) << 16)
                    check(size, height, lambda row, col, old: 0)
                    # NT 4 (IBM 3.34, 24 bpp) copies one linear row with a zero
                    # source pitch, which a single row never uses.
                    request(f"memw {0xd0000000 + source_at:#x} {pixels(texels, size).hex()}")
                    fill_area(size, 1)
                    blt(0x700c0000 | (depth & 0x300), area + size, (1 << 16) | width, src=source_at,
                        pitch=(800 * size) << 16)
                    check(size, 1, lambda row, col, old: texels[col])
                    # A linear pattern's row is bits 20-22 (bit 23 is ignored) and its
                    # column follows the address, whatever the pitch. Physical 380D
                    # for 8bpp monochrome; 16bpp is inferred.
                    request(f"memw {0xd0000000 + source_at:#x} {mono.hex()}")
                    sheared = 0x10a000 + 3 * size
                    for row_pitch, nibble in ((99 * size, 15), (101 * size, 5)):
                        for row in range(10):
                            request(f"memw {0xd0000000 + sheared + row * row_pitch:#x} {'a5' * width * size}")
                        blt(0x600c0060 | (nibble << 20) | depth, sheared, (10 << 16) | width,
                            src=source_at, pitch=(row_pitch << 16) | 1, fg=0x1234, bg=0xabcd)
                        for row in range(10):
                            start = sheared + row * row_pitch
                            wanted = [0x1234 if mono[(nibble + row) & 7] & (0x80 >> ((start // size + col) & 7))
                                      else 0xabcd for col in range(width)]
                            assert request(f"memr {0xd0000000 + start:#x} {width * size}")["data"] == \
                                   pixels(wanted, size).hex()
                    # The low three bits of a monochrome linear pattern's source address do not move the
                    # row (the Win98 driver passes base + (destination row & 7)); physical 380D, 8bpp.
                    for offset in (1, 3, 7):
                        for row in range(10):
                            request(f"memw {0xd0000000 + sheared + row * 99 * size:#x} {'a5' * width * size}")
                        blt(0x600c0060 | (5 << 20) | depth, sheared, (10 << 16) | width,
                            src=source_at + offset, pitch=((99 * size) << 16) | 1, fg=0x1234, bg=0xabcd)
                        for row in range(10):
                            start = sheared + row * 99 * size
                            wanted = [0x1234 if mono[(5 + row) & 7] & (0x80 >> ((start // size + col) & 7))
                                      else 0xabcd for col in range(width)]
                            assert request(f"memr {0xd0000000 + start:#x} {width * size}")["data"] == \
                                   pixels(wanted, size).hex()
                    # Monochrome VRAM sources start at bit offset & 7.
                    stripes = bytes((0xb4, 0x2d, 0x93)) * height
                    request(f"memw {0xd0000000 + source_at:#x} {stripes.hex()}")
                    fill_area(size, height)
                    blt(0x620c0040 | depth, xy, extent, src=source_at, pitch=3, fg=0xffff, bitoff=0x0b)
                    check(size, height, lambda row, col, old:
                          0xffff if stripes[row * 3 + (col + 3) // 8] & (0x80 >> ((col + 3) & 7)) else 0)

                    # Forms first seen with the OS/2 drivers. A fill ignores source addressing.
                    fill_area(size, height)
                    blt(0x63060008 | depth, xy, extent, fg=0x3c3c)
                    check(size, height, lambda row, col, old: old ^ 0x3c3c)
                    # Coordinate source and destination, each axis in either direction.
                    sy, sx = divmod(source_at // size, 800)
                    for row in range(height):
                        start = 0xd0000000 + source_at + row * 800 * size
                        request(f"memw {start:#x} {pixels(texels[row * width:(row + 1) * width], size).hex()}")
                    for base, directions, rop in ((0x63000000, 0x00, 0x0c), (0x63000000, 0x13, 0x0c),
                                                  (0x63000000, 0x02, 0x06), (0x63000000, 0x11, 0x05),
                                                  (0x8b000000, 0x13, 0x0e)):
                        across = width - 1 if directions & 0x02 else 0
                        down = height - 1 if directions & 0x11 else 0
                        fill_area(size, height)
                        blt(base | (rop << 16) | directions | depth, ((y + down) << 16) | (x + 1 + across),
                            extent, src=((sy + down) << 16) | (sx + across))
                        check(size, height,
                              lambda row, col, old: rop2(rop, texels[row * width + col], old))
                    # A keyed colour pattern. Coordinate mode ignores the phase field.
                    # The missing-key cases need a key register that was never written.
                    if args.invalid_blit not in ("ddraw-key-missing", "ddraw-key-missing16",
                                                 "ddraw-transfer-key-missing"):
                        request(f"memw {0xd0000000 + source_at:#x} {pixels(texels, size).hex()}")
                        key = texels[(y & 7) * 8 + 3] & (0xffff if size == 2 else 0xff)
                        mmio_write(8, ((key >> 8) | (key << 8)) & 0xffff if size == 2 else key | (key << 8), 2)

                        def keyed(row, col, old):
                            value = texels[((y + row) & 7) * 8 + ((x + 1 + col) & 7)]
                            return old if value & (0xffff if size == 2 else 0xff) == key else value

                        # Physical 380D: zero, x & 7 and another value draw the same.
                        for phase in (0, (x + 1) & 7, (x + 4) & 7):
                            fill_area(size, 10)
                            blt(0x620c0024 | (phase << 20) | depth, xy, (10 << 16) | width,
                                src=0xff400000 | source_at)
                            check(size, 10, keyed)

                    def host(control, dst, extent, data, offsets, fg=0, bg=0, pitch=0x06400040, bitoff=0):
                        mmio_write(4, control, 4)
                        mmio_write(0x14, pitch, 4)
                        mmio_write(0x0c, fg, 4)
                        mmio_write(0x10, bg, 4)
                        mmio_write(0x20, bitoff, 4)
                        mmio_write(0x24, 0, 4)
                        mmio_write(0x2c, dst, 4)
                        mmio_write(0x30, extent, 4)
                        data += bytes(-len(data) % 4)
                        for index, offset in zip(range(0, len(data), 4), offsets):
                            assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1
                            mmio_write(0x100000 + offset,
                                       struct.unpack_from("<I", data, index)[0], 4)
                        assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0

                    # Host monochrome without a clip: transparent, then opaque with a ROP.
                    glyph = bytes((0xb4, 0xd8, 0x2d, 0x70, 0x93, 0xa8))

                    def lit(row, col):
                        return glyph[row * 2 + col // 8] & (0x80 >> (col & 7))

                    def colour(value, col):
                        # Physical 380D: at 8bpp the two low colour bytes alternate
                        # by address. Column 0 of the rectangle is at an odd one.
                        return value >> (8 * ((col + 1) & 1)) if size == 1 else value

                    fill_area(size, height)
                    host(0x620c00c4 | depth, xy, extent, glyph, (0, 0), fg=0x1234, bg=0xabcd)
                    check(size, height, lambda row, col, old: colour(0x1234, col) if lit(row, col) else old)
                    fill_area(size, height)
                    host(0x620600c0 | depth, xy, extent, glyph, (0, 4), fg=0x1234, bg=0xabcd)
                    check(size, height,
                          lambda row, col, old: old ^ colour(0x1234 if lit(row, col) else 0xabcd, col))
                    # A clipped row skips its first bits. The second extent needs a
                    # second dword only because of the skip.
                    skipped = bytes((0xb4, 0xd8, 0x2d, 0x70, 0x93))
                    for wide, offsets in ((width, (0,)), (30, (0, 4))):
                        fill_area(size, 1)
                        host(0x620c00c4 | depth, xy, (1 << 16) | wide, skipped[:(wide + 5 + 7) // 8],
                             offsets, fg=0x1234, bitoff=5)
                        wanted = list(seed)
                        for col in range(-1, len(seed) - 1):
                            if 0 <= col < wide and skipped[(col + 5) // 8] & (0x80 >> ((col + 5) & 7)):
                                wanted[col + 1] = colour(0x1234, col)
                        assert request(f"memr {0xd0000000 + area:#x} {len(seed) * size}")["data"] == \
                            pixels(wanted, size).hex()
                    # A single linear row, with undecoded address bits set.
                    fill_area(size, 1)
                    host(0x600c00c0 | depth, 0xff400000 | (area + size), (1 << 16) | width, glyph[:2],
                         (0,), fg=0x1234, bg=0xabcd)
                    check(size, 1,
                          lambda row, col, old: colour(0x1234 if lit(row, col) else 0xabcd, col))
                    # A single linear row skips its first bits too (NT 3.51 text,
                    # which also leaves the width field zero).
                    fill_area(size, 1)
                    host(0x600c00c0 | (depth & 0x300), area + size, (1 << 16) | width,
                         skipped[:(width + 5 + 7) // 8], (0,), fg=0x1234, bg=0xabcd, bitoff=5)
                    check(size, 1, lambda row, col, old: colour(
                        0x1234 if skipped[(col + 5) // 8] & (0x80 >> ((col + 5) & 7)) else 0xabcd, col))
                    # More linear rows: each starts on the next byte of the stream.
                    fill_area(size, height)
                    host(0x600c00c0 | depth, area + size, extent, glyph, (0, 0), fg=0x1234,
                         bg=0xabcd, pitch=((800 * size) << 16) | 0x40)
                    check(size, height,
                          lambda row, col, old: colour(0x1234 if lit(row, col) else 0xabcd, col))
                    # Host colour rows: data advancing across padded rows, or held at the base.
                    row_bytes = (width * size + 3) & ~3
                    image = b"".join(
                        pixels(texels[row * width:(row + 1) * width], size).ljust(row_bytes, b"\0")
                        for row in range(height))
                    for offsets in (range(0, len(image), 4), (0,) * (len(image) // 4)):
                        fill_area(size, height)
                        host(0x620c0080 | depth, xy, extent, image, offsets)
                        check(size, height, lambda row, col, old: texels[row * width + col])

                request(f"pciw {pci} 0x10 000040d0")
                assert request(f"memr {mmio:#x} 1")["data"] == "ff"
                mmio += 0x400000
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                assert request("memr 0xd0400000 1")["data"] == "00"

                def vram():
                    return [request(f"memr {0xd0400000 + base:#x} 65536")["data"]
                            for base in range(0, 0x120000, 65536)]

                def busy():
                    return int(request(f"memr {mmio:#x} 1")["data"], 16) & 1

                vram_before = vram()
                if args.invalid_blit == "control":
                    mmio_write(4, 0x620c0c08, 4)
                    mmio_write(0x30, (1 << 16) | 1, 4)
                elif args.invalid_blit == "bounds":
                    mmio_write(4, 0x8b0c0e08, 4)
                    mmio_write(0x2c, (737 << 16) | 223, 4)
                    mmio_write(0x30, (1 << 16) | 2, 4)
                elif args.invalid_blit == "windows-bounds":
                    mmio_write(4, 0x620c0e08, 4)
                    mmio_write(0x2c, (737 << 16) | 223, 4)
                    mmio_write(0x30, (1 << 16) | 2, 4)
                elif args.invalid_blit.startswith("extent-linear-"):
                    address = 0xd0400000 + 0x11ffe0
                    before = request(f"memr {address:#x} 32")["data"]
                    mmio_write(0x14, 0x06400010, 4)
                    mmio_write(0x0c, 0x5aa5, 4)
                    mmio_write(4, 0x605c0a28 if args.invalid_blit == "extent-linear-variant"
                               else 0x600c0a08, 4)
                    mmio_write(0x2c, 0x11ffe0 if args.invalid_blit == "extent-linear-variant"
                               else 0x11fffe, 4)
                    mmio_write(0x30, (1 << 16) | 2, 4)
                    assert request(f"memr {address:#x} 32")["data"] == before
                elif args.invalid_blit.startswith("linear-mono-"):
                    destination = 0x11fffe if args.invalid_blit == "linear-mono-dest-bounds" else 0x10d100
                    source = (0x11ffff if args.invalid_blit == "linear-mono-source-bounds" else
                              destination if args.invalid_blit == "linear-mono-overlap" else 0x10e000)
                    guard = 0xd0400000 + min(destination, 0x11ffe0)
                    before = request(f"memr {guard:#x} 32")["data"]
                    mmio_write(4, 0x600c0a40, 4)
                    mmio_write(0x14, (0 if args.invalid_blit == "linear-mono-pitch" else 16) << 16 | 2, 4)
                    mmio_write(0x20, 0, 4)
                    mmio_write(0x24, source, 4)
                    mmio_write(0x2c, destination, 4)
                    mmio_write(0x30, (2 << 16) | 4, 4)
                    assert request(f"memr {guard:#x} 32")["data"] == before
                elif args.invalid_blit in ("ddraw-transfer16-odd-rows", "ddraw-transfer8-odd-rows"):
                    # Stop one dword into the second row, leaving the transfer unfinished.
                    pixel_bytes = 2 if args.invalid_blit == "ddraw-transfer16-odd-rows" else 1
                    stream_pitch = (5 * pixel_bytes + 3) & ~3
                    destination = 0x10d100
                    request(f"memw {0xd0400000 + destination:#x} {'a5' * 32}")
                    mmio_write(4, 0x700c0a80 if pixel_bytes == 2 else 0x700c0980, 4)
                    mmio_write(0x14, 16 << 16, 4)
                    mmio_write(0x24, 0, 4)
                    mmio_write(0x30, (2 << 16) | 5, 4)
                    mmio_write(0x2c, destination, 4)
                    for offset in range(0, stream_pitch, 4):
                        mmio_write(0x100000 + offset, 0x5a5a5a5a, 4)
                    mmio_write(0x100000, 0x12345678, 4)
                    expected = bytearray([0xa5] * 32)
                    expected[0:5 * pixel_bytes] = b"\x5a" * (5 * pixel_bytes)
                    expected[16:20] = bytes.fromhex("78563412")
                    assert request(f"memr {0xd0400000 + destination:#x} 32")["data"] == expected.hex()
                    assert busy()
                    # A command during a transfer is rejected and ends the transfer.
                    vram_before = vram()
                    mmio_write(0x2c, destination, 4)
                    mmio_write(0x100000, 0xffffffff, 4)
                elif args.invalid_blit.startswith(("ddraw-transfer-", "ddraw-transfer16-")):
                    case = args.invalid_blit
                    destination = (0x11fffe if case in ("ddraw-transfer-bounds", "ddraw-transfer16-bounds")
                                   else 0 if case == "ddraw-transfer16-stream-large" else 0x10d100)
                    guard = 0xd0400000 + min(destination, 0x11ffe0)
                    destination_before = request(f"memr {guard:#x} 32")["data"]
                    pitch = (0 if case == "ddraw-transfer-pitch-zero" else
                             4 if case == "ddraw-transfer-pitch-short" else
                             12 if case in ("ddraw-transfer16-bounds", "ddraw-transfer16-odd-rows") else
                             1600 if case == "ddraw-transfer16-stream-large" else 8)
                    width = (0 if case == "ddraw-transfer-zero-width" else
                             800 if case == "ddraw-transfer16-stream-large" else
                             6 if case in ("ddraw-transfer16-pitch-short", "ddraw-transfer16-bounds") else 5)
                    height = 0 if case == "ddraw-transfer-zero-height" else 700 if case == "ddraw-transfer16-stream-large" else 2
                    keyed = args.invalid_blit.startswith("ddraw-transfer-key-")
                    depth16 = case.startswith("ddraw-transfer16-")
                    control = 0x700c0b80 if case == "ddraw-transfer-depth" else 0x700c0a80 if depth16 else 0x700c0980
                    mmio_write(4, control | (4 if keyed else 0), 4)
                    if keyed and args.invalid_blit != "ddraw-transfer-key-missing":
                        mmio_write(8, 0x0100 if args.invalid_blit == "ddraw-transfer-key-mismatch" else 0, 2)
                    if keyed:
                        mmio_write(0x20, 0, 4)
                    mmio_write(0x14, pitch << 16, 4)
                    mmio_write(0x24, int(args.invalid_blit == "ddraw-transfer-source"), 4)
                    mmio_write(0x30, (height << 16) | width, 4)
                    mmio_write(0x2c, destination, 4)
                    if args.invalid_blit == "ddraw-transfer-byte":
                        mmio_write(0x100000, 0x12, 1)
                    elif args.invalid_blit == "ddraw-transfer-width":
                        mmio_write(0x100000, 0x1234, 2)
                    elif args.invalid_blit == "ddraw-transfer-interrupt":
                        mmio_write(0x2c, destination, 4)
                    mmio_write(0x100000, 0xffffffff, 4)
                    assert request(f"memr {guard:#x} 32")["data"] == destination_before
                elif args.invalid_blit.startswith("ddraw-reverse-"):
                    case = args.invalid_blit
                    source = (2 if case == "ddraw-reverse-source-underflow" else
                              0x120000 if case == "ddraw-reverse-source-bounds" else 0x100)
                    destination = (0 if case == "ddraw-reverse-xdec-underflow" else
                                   2 if case == "ddraw-reverse-dest-underflow" else
                                   0x120000 if case == "ddraw-reverse-dest-bounds" else
                                   0x201 if case == "ddraw-reverse-unaligned" else 0x200)
                    guard = 0xd0400000 + min(destination, 0x11ffe0)
                    before = request(f"memr {guard:#x} 32")["data"]
                    mmio_write(4, 0x700c0a01 if case == "ddraw-reverse-half-y" else
                               0x700c0a02 if case == "ddraw-reverse-xdec-underflow" else 0x700c0a13, 4)
                    mmio_write(0x14, 0x00020004 if case == "ddraw-reverse-pitch" else 0x00040004, 4)
                    mmio_write(0x24, source, 4)
                    mmio_write(0x30, (2 << 16) | 2, 4)
                    mmio_write(0x2c, destination, 4)
                    assert request(f"memr {guard:#x} 32")["data"] == before
                elif args.invalid_blit.startswith(("ddraw-copy-", "ddraw-copy8-")):
                    copy8 = args.invalid_blit.startswith("ddraw-copy8-")
                    case = args.invalid_blit.replace("ddraw-copy8-", "ddraw-copy-")
                    mmio_write(4, 0x70050900 if copy8 and case == "ddraw-copy-invert-dest-bounds" else
                               0x70050e00 if case == "ddraw-copy-invert-dest-bounds" else
                               0x700c0900 if copy8 else 0x700c0e00, 4)
                    mmio_write(0x14, 0x00010004 if copy8 and case == "ddraw-copy-pitch" else
                               0x00020004 if case == "ddraw-copy-pitch" else
                               0x00040006 if case == "ddraw-copy-overlap-pitches" else 0x00040004, 4)
                    source = ((0x11ffff if copy8 else 0x11fffe) if case == "ddraw-copy-source-bounds" else
                              2 if case == "ddraw-copy-overlap-pitches" else
                              1 if args.invalid_blit == "ddraw-copy-source-unaligned" else 0)
                    destination = ((1 if copy8 else 2) if case == "ddraw-copy-overlap" else
                                   0 if case == "ddraw-copy-overlap-pitches" else
                                   (0x11ffff if copy8 else 0x11fffe) if case in
                                   ("ddraw-copy-dest-bounds", "ddraw-copy-invert-dest-bounds") else
                                   0x101 if args.invalid_blit == "ddraw-copy-dest-unaligned" else 0x100)
                    guard = 0xd0400000 + min(destination, 0x11ffe0)
                    destination_before = request(f"memr {guard:#x} 32")["data"]
                    mmio_write(0x24, source, 4)
                    mmio_write(0x30, (1 << 16) | (0 if case == "ddraw-copy-zero" else 2), 4)
                    mmio_write(0x2c, destination, 4)
                    assert request(f"memr {guard:#x} 32")["data"] == destination_before
                elif args.invalid_blit.startswith("ddraw-key-"):
                    case = args.invalid_blit
                    source = 0x11ffff if case == "ddraw-key-source-bounds" else 0
                    destination = (1 if case == "ddraw-key-overlap" else
                                   0x11ffff if case == "ddraw-key-dest-bounds" else 0x100)
                    guard = 0xd0400000 + min(destination, 0x11ffe0)
                    before = request(f"memr {guard:#x} 32")["data"]
                    control = (0x700c0f04 if case == "ddraw-key-depth" else
                               0x700c0a04 if case == "ddraw-key-missing16" else 0x700c0904)
                    mmio_write(4, control, 4)
                    mmio_write(8, 0x0100 if case == "ddraw-key-mismatch" else 0,
                               1 if case in ("ddraw-key-missing", "ddraw-key-missing16") else 2)
                    mmio_write(0x14, 0x00010004 if case == "ddraw-key-pitch" else 0x00040004, 4)
                    mmio_write(0x20, int(case == "ddraw-key-offset"), 4)
                    mmio_write(0x24, source, 4)
                    mmio_write(0x30, (1 << 16) | (0 if case == "ddraw-key-zero" else 2), 4)
                    mmio_write(0x2c, destination, 4)
                    assert request(f"memr {guard:#x} 32")["data"] == before
                elif args.invalid_blit.startswith("ddraw8-"):
                    destination = 0x11ffff if args.invalid_blit == "ddraw8-bounds" else 0x100
                    guard = 0xd0000000 + min(destination, 0x11ffe0)
                    destination_before = request(f"memr {guard:#x} 32")["data"]
                    mmio_write(4, 0x700c0908, 4)
                    mmio_write(0x14, 0 if args.invalid_blit == "ddraw8-pitch-zero" else 4 << 16, 4)
                    mmio_write(0x30, (1 << 16) | (0 if args.invalid_blit == "ddraw8-zero" else 2), 4)
                    mmio_write(0x2c, destination, 4)
                    assert request(f"memr {guard:#x} 32")["data"] == destination_before
                elif args.invalid_blit.startswith("ddraw-"):
                    destination_before = request("memr 0xd0400000 32")["data"]
                    mmio_write(4, 0x700c0e08, 4)
                    mmio_write(0x14, 0x00000004 if args.invalid_blit == "ddraw-pitch-zero" else 0x06400004, 4)
                    mmio_write(0x30, (1 << 16) | 2, 4)
                    destination = (1 if args.invalid_blit == "ddraw-unaligned" else
                                   0x11fffe if args.invalid_blit == "ddraw-bounds" else 0)
                    mmio_write(0x2c, destination, 4)
                    assert request("memr 0xd0400000 32")["data"] == destination_before
                elif args.invalid_blit == "source-bounds":
                    mmio_write(4, 0x8b0c0e00, 4)
                    mmio_write(0x24, (737 << 16) | 223, 4)
                    mmio_write(0x2c, (737 << 16) | 222, 4)
                    mmio_write(0x30, (1 << 16) | 2, 4)
                elif args.invalid_blit == "reverse-underflow":
                    mmio_write(4, 0x8b0c0e13, 4)
                    mmio_write(0x24, 0, 4)
                    mmio_write(0x2c, (737 << 16) | 223, 4)
                    mmio_write(0x30, (1 << 16) | 2, 4)
                elif args.invalid_blit.startswith("win-forward-"):
                    destination_before = request("memr 0xd0400000 132")["data"]
                    mmio_write(4, 0x620c0e00, 4)
                    mmio_write(0x0c, 0xbdf7, 4)
                    mmio_write(0x10, 0, 4)
                    mmio_write(0x20, 0x30, 4)
                    y = 730 if args.invalid_blit == "win-forward-bounds" else 610
                    source = 0x11ffff if args.invalid_blit == "win-forward-source-bounds" else (y * 800 + 64) * 2
                    mmio_write(0x24, source, 4)
                    mmio_write(0x2c, (y << 16) | 66, 4)
                    mmio_write(0x30, (19 << 16) | 1, 4)
                    assert request("memr 0xd0400000 132")["data"] == destination_before
                elif args.invalid_blit.startswith("win-multi-"):
                    destination_before = request("memr 0xd0400000 132")["data"]
                    mmio_write(4, 0x620c0e13, 4)
                    mmio_write(0x0c, 0xbdf7, 4)
                    mmio_write(0x10, 0, 4)
                    mmio_write(0x20, 0x30, 4)
                    y = 17
                    source = (y * 800 + 126) * 2
                    mmio_write(0x24, source, 4)
                    mmio_write(0x2c, (y << 16) | 128, 4)
                    mmio_write(0x30, (19 << 16) | 60, 4)
                    assert request("memr 0xd0400000 132")["data"] == destination_before
                elif args.invalid_blit.startswith("win-copy-"):
                    destination_before = request("memr 0xd0400000 170")["data"]
                    mmio_write(4, 0x620c0e13, 4)
                    mmio_write(0x0c, 0xbdf7, 4)
                    mmio_write(0x10, 0, 4)
                    mmio_write(0x20, 0x30, 4)
                    x = 77 if args.invalid_blit == "win-copy-underflow" else 224 if args.invalid_blit == "win-copy-bounds" else 128
                    y = 737 if args.invalid_blit == "win-copy-bounds" else 0
                    source = (100 if args.invalid_blit == "win-copy-source-underflow" else
                              0x11ffff if args.invalid_blit == "win-copy-source-bounds" else
                              (y * 800 + x - 2) * 2)
                    mmio_write(0x24, source, 4)
                    mmio_write(0x2c, (y << 16) | x, 4)
                    mmio_write(0x30, (1 << 16) | 79, 4)
                    assert request("memr 0xd0400000 170")["data"] == destination_before
                elif args.invalid_blit.startswith("vramcopy-"):
                    case = args.invalid_blit
                    mmio_write(4, 0x620c0e40, 4)
                    mmio_write(0x0c, 0, 4)
                    mmio_write(0x10, 0xbdf7, 4)
                    mmio_write(0x14, 0x06400008, 4)
                    mmio_write(0x20, 6, 4)
                    source = (0x11ff9e if case == "vramcopy-source-bounds" else
                              0x11ff9c if case == "vramcopy-32-source-bounds" else
                              0 if case == "vramcopy-overlap" else 0x10d001)
                    mmio_write(0x24, source, 4)
                    mmio_write(0x2c, (737 << 16) if case == "vramcopy-dest-bounds" else 0, 4)
                    mmio_write(0x30, (13 << 16) |
                               (32 if case == "vramcopy-32-source-bounds" else 16), 4)
                elif args.invalid_blit.startswith("vramtrans-"):
                    case = args.invalid_blit
                    mmio_write(4, 0x620c0e44, 4)
                    mmio_write(0x0c, 0xffff, 4)
                    mmio_write(0x10, 0x000f, 4)
                    mmio_write(0x14, 0x06400018 if case == "vramtrans-large-source-bounds"
                               else 0x06400010, 4)
                    mmio_write(0x20, 7 if case == "vramtrans-offset7-source-bounds"
                               else 5 if case == "vramtrans-large-source-bounds" else 0, 4)
                    source = (0x11ff37 if case == "vramtrans-source-bounds" else
                              0x11ff36 if case == "vramtrans-offset7-source-bounds" else
                              0x11fece if case == "vramtrans-large-source-bounds" else
                              0 if case == "vramtrans-overlap" else 0x10d001)
                    mmio_write(0x24, source, 4)
                    mmio_write(0x2c, (737 << 16) if case == "vramtrans-dest-bounds" else 0, 4)
                    mmio_write(0x30, (13 << 16) |
                               (144 if case == "vramtrans-large-source-bounds" else 79), 4)
                elif args.invalid_blit.startswith("vram8-"):
                    destination_before = request("memr 0xd0400000 16")["data"]
                    mmio_write(4, 0x62080e40, 4)
                    mmio_write(0x0c, 0xffff, 4)
                    mmio_write(0x10, 0, 4)
                    mmio_write(0x14, 0x06400002, 4)
                    mmio_write(0x20, 0x16, 4)
                    source = (0x11fff7 if args.invalid_blit == "vram8-source-bounds" else
                              0 if args.invalid_blit == "vram8-overlap" else 0x10e000)
                    mmio_write(0x24, source, 4)
                    mmio_write(0x2c, (737 << 16) if args.invalid_blit == "vram8-dest-bounds" else 0, 4)
                    mmio_write(0x30, (5 << 16) | 8, 4)
                    assert request("memr 0xd0400000 16")["data"] == destination_before
                elif args.invalid_blit.startswith("vram20-"):
                    destination = ((737 << 16) | 223) if args.invalid_blit == "vram20-dest-bounds" else (610 << 16) | 32
                    guard = 0xd0400000 + ((610 * 800 + 32) * 2)
                    destination_before = request(f"memr {guard:#x} 40")["data"]
                    mmio_write(4, 0x62080e40, 4)
                    mmio_write(0x0c, 0xffff, 4)
                    mmio_write(0x10, 0, 4)
                    mmio_write(0x14, 0x06400003, 4)
                    bit_offset = 0x2f if args.invalid_blit == "vram20-shift-source-bounds" else 0
                    source = (0x11ffff if args.invalid_blit == "vram20-source-bounds" else
                              0x120000 - 60 if args.invalid_blit == "vram20-shift-source-bounds" else 0x10e000)
                    mmio_write(0x20, bit_offset, 4)
                    mmio_write(0x24, source, 4)
                    mmio_write(0x2c, destination, 4)
                    mmio_write(0x30, (20 << 16) | 20, 4)
                    assert request(f"memr {guard:#x} 40")["data"] == destination_before
                elif args.invalid_blit.startswith("vram31-"):
                    destination_before = request("memr 0xd0400000 62")["data"]
                    mmio_write(4, 0x620b0e40, 4)
                    mmio_write(0x0c, 0xffff, 4)
                    mmio_write(0x10, 0, 4)
                    mmio_write(0x14, 0x06400004, 4)
                    mmio_write(0x20, 1, 4)
                    source = (0x11ff81 if args.invalid_blit == "vram31-source-bounds" else
                              0 if args.invalid_blit == "vram31-overlap" else 0x10e000)
                    mmio_write(0x24, source, 4)
                    mmio_write(0x2c, (730 << 16) if args.invalid_blit == "vram31-dest-bounds" else 0, 4)
                    mmio_write(0x30, (32 << 16) | 31, 4)
                    assert request("memr 0xd0400000 62")["data"] == destination_before
                elif args.invalid_blit.startswith("vram32-"):
                    destination_before = request("memr 0xd0400000 32")["data"]
                    if args.invalid_blit.startswith("vram32-compact-") or args.invalid_blit.startswith("vram32-zero-"):
                        mmio_write(0x14, 4, 2)
                    mmio_write(4, 0x620b0e40, 4)
                    mmio_write(0x0c, 0xffff, 4)
                    mmio_write(0x10, 0, 4)
                    offset = 0 if args.invalid_blit.startswith("vram32-zero-") else 0x60
                    mmio_write(0x20, offset, 4)
                    source = (0x11ffff if args.invalid_blit == "vram32-source-bounds" else
                              0x11ff81 if args.invalid_blit in ("vram32-compact-source-bounds", "vram32-zero-source-bounds") else
                              0 if args.invalid_blit in ("vram32-overlap", "vram32-compact-overlap", "vram32-zero-overlap") else 0x10e000)
                    mmio_write(0x24, source, 4)
                    mmio_write(0x2c, (730 << 16) if args.invalid_blit == "vram32-dest-bounds" else 0, 4)
                    mmio_write(0x30, (32 << 16) | 32, 4)
                    assert request("memr 0xd0400000 32")["data"] == destination_before
                elif args.invalid_blit.startswith("vram-"):
                    destination_before = request("memr 0xd0400000 32")["data"]
                    mmio_write(4, 0x620b0e40, 4)
                    mmio_write(0x0c, 0xffff, 4)
                    mmio_write(0x10, 0, 4)
                    mmio_write(0x14, 0x06400008, 4)
                    mmio_write(0x20, 0x10, 4)
                    src = 0x11ff87 if args.invalid_blit == "vram-source-bounds" else 0 if args.invalid_blit == "vram-overlap" else 0x10e000
                    mmio_write(0x24, src, 4)
                    mmio_write(0x2c, ((737 << 16) | 223) if args.invalid_blit == "vram-dest-bounds" else 0, 4)
                    mmio_write(0x30, (16 << 16) | 16, 4)
                    assert request("memr 0xd0400000 32")["data"] == destination_before
                elif args.invalid_blit.startswith("pattern-"):
                    destination_before = request("memr 0xd0400000 32")["data"]
                    linear = args.invalid_blit == "pattern-pitch"
                    control = 0x600c0e20 if linear else 0x620c0e20
                    mmio_write(4, control, 4)
                    # The linear case splits 16bpp pixels with an odd pitch.
                    mmio_write(0x14, 0x06430008, 4)
                    mmio_write(0x24, 0x11ff81 if args.invalid_blit == "pattern-bounds" else
                                     0 if args.invalid_blit == "pattern-overlap" else 0x10e000, 4)
                    mmio_write(0x2c, 0, 4)
                    mmio_write(0x30, (2 << 16) | 8, 4)
                    assert request("memr 0xd0400000 32")["data"] == destination_before
                elif args.invalid_blit.startswith("mono-"):
                    mmio_write(4, 0x660c0ec4, 4)
                    mmio_write(0x20, int(args.invalid_blit == "mono-bit-offset"), 4)
                    mmio_write(0x24, 0, 4)
                    mmio_write(0x2c, ((737 << 16) | 223) if args.invalid_blit == "mono-bounds" else 0, 4)
                    width = 801 if args.invalid_blit == "mono-size" else 0 if args.invalid_blit == "mono-zero-width" else 5
                    height = 0 if args.invalid_blit == "mono-zero-height" else 11
                    mmio_write(0x30, (height << 16) | width, 4)
                    if args.invalid_blit == "mono-width":
                        mmio_write(0x100000, 0xffff, 2)
                    elif args.invalid_blit == "mono-interrupt":
                        mmio_write(0x30, (11 << 16) | 5, 4)
                    mmio_write(0x100000, 0xffffffff, 4)
                    assert request("memr 0xd0400000 4")["data"] == "00000000"
                else:
                    mmio_write(4, 0x620c0e80, 4)
                    mmio_write(0x24, int(args.invalid_blit == "transfer-source"), 4)
                    mmio_write(0x2c, ((737 << 16) | 223) if args.invalid_blit == "transfer-bounds" else 0, 4)
                    width = 0 if args.invalid_blit == "transfer-zero" else 2
                    mmio_write(0x30, (1 << 16) | width, 4)
                    if args.invalid_blit == "transfer-byte":
                        mmio_write(0x100000, 0x12, 1)
                    elif args.invalid_blit == "transfer-width":
                        mmio_write(0x100000, 0x1234, 2)
                    elif args.invalid_blit == "transfer-interrupt":
                        mmio_write(0x30, (1 << 16) | 2, 4)
                    mmio_write(0x100000, 0xffffffff, 4)
                    assert request("memr 0xd0400000 4")["data"] == "00000000"
                # A rejected command draws nothing, leaves the engine idle and does not
                # stop the next one.
                assert not busy()
                assert vram() == vram_before
                assert request("memr 0xd051fffe 3")["data"] == "3412ff"
                mmio_write(4, 0x8b0c0e08, 4)
                mmio_write(0x0c, 0x5aa5, 4)
                mmio_write(0x2c, 0, 4)
                mmio_write(0x30, (1 << 16) | 2, 4)
                assert not busy()
                assert request("memr 0xd0400000 4")["data"] == "a55aa55a"
                # A host transfer waits for its data. A PCI bus reset (port CF9)
                # releases the busy engine and clears the BARs.
                mmio_write(4, 0x620c0e80, 4)
                mmio_write(0x24, 0, 4)
                mmio_write(0x2c, 0, 4)
                mmio_write(0x30, (1 << 16) | 2, 4)
                assert busy()
                request("iow 0xcf9 1 6")
                assert request(f"pcir {pci} 0x10 4")["data"] == "08000000"
                request(f"pciw {pci} 0x04 03")
                request(f"pciw {pci} 0x10 000040d0")
                for index, value in ((0x09, 0x26), (0x11, 0xc0)):
                    out(0x3ce, index)
                    out(0x3cf, value)
                assert int(request(f"memr {mmio:#x} 1")["data"], 16) & 1 == 0
                request("quit")
                wait_for_emulator_exit(process, log)
                if args.default_video_bios and args.video_bios == "cfm31" and not args.other_video_rom:
                    saved_config = configparser.ConfigParser()
                    saved_config.read(root / "86box.cfg")
                    assert saved_config["NeoMagic MagicGraph 128ZV #1"]["bios"] == "cfm31"
                print("PASS: ROM POST, VGA, VESA, scanout, overlay, PCI, banking, GRa1, VRAM and MMIO blits")
            finally:
                if client is not None:
                    client.close()
                if process.poll() is None:
                    process.terminate()
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()


if __name__ == "__main__":
    main()
