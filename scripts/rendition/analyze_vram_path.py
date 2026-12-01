#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Summarize diagnostic-only RDV2X VESA/LFB/FIFO traffic and VRAM samples."""
import argparse
import re
from pathlib import Path


def parse_pairs(line):
    return dict(re.findall(r"([A-Za-z][A-Za-z0-9_]*)=([^\s]+)", line))


def number(value):
    try:
        return int(value, 10)
    except (TypeError, ValueError):
        return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("log", type=Path, help="86Box log compiled with RDV2X_TRACE_LEGACY_VGA=ON")
    args = ap.parse_args()
    lines = args.log.read_text(encoding="utf-8", errors="replace").splitlines()
    paths = [parse_pairs(line) for line in lines if "RDV2X VRAM PATH:" in line]
    if not paths:
        print("No 'RDV2X VRAM PATH' records. Compile the supplied diagnostic bridge with")
        print("-DRDV2X_TRACE_LEGACY_VGA=ON, and launch that newly built 86Box executable.")
        return 1
    control = [line for line in lines if "RDV2X MEMORY CONTROL WRITE" in line]
    vesa = [line for line in lines if "RDV2X VESA WRITE" in line]
    lfb = [line for line in lines if "RDV2X LFB WRITE" in line]
    fifo = [line for line in lines if "RDV2X FIFO WRITE" in line]
    sums = {key: sum(number(row.get(key)) for row in paths)
            for key in ("vesa_rd", "vesa_wr", "lfb_rd", "lfb_wr", "fifo_words")}
    print(f"VRAM path samples: {len(paths)}")
    print("Traffic between status samples (bytes, FIFO = words):")
    print("  " + " ".join(f"{key}={value}" for key, value in sums.items()))
    print("Latest state:")
    row = paths[-1]
    for key in ("mode", "bank", "endian", "fb", "pitch", "size", "bpp",
                "row_hashes", "nonzero", "first16", "palette", "mask"):
        print(f"  {key}: {row.get(key, 'not recorded')}")
    print("Specific writes logged (first dozen per type):")
    for key, data in (("control", control), ("VESA", vesa), ("LFB", lfb), ("FIFO", fifo)):
        print(f"  {key}: {len(data)}")
        if data:
            print("    " + data[0][:160])
    print("Interpretation (hypotheses only):")
    if sums["vesa_wr"] == 0 and sums["lfb_wr"] == 0:
        print("  No native CPU-to-VRAM writes were seen in sampled intervals.")
        print("  The visible image may be leftover VGA storage or require a graphics engine.")
    else:
        print("  Native CPU-to-VRAM writes occurred; compare bank and offset with FrameBaseA.")
    hashes = [p.get("row_hashes") for p in paths]
    if len(set(hashes)) == 1 and len(hashes) > 1:
        print("  Sampled frame contents did not change across captures.")
    if sums["fifo_words"]:
        print("  The guest sent FIFO words. Investigate RISC/graphics engine handling.")
    print("These records do not themselves prove physical V2200 behavior.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
