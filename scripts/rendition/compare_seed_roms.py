#!/usr/bin/env python3
"""Compare two external 8192xBE32 seed tables, never infer authenticity.
RDV-EVID-025/026: hardware matching requires physical-capture provenance.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import struct
from pathlib import Path

WORDS = 8192
BYTES = WORDS * 4


def load_table(path: Path) -> tuple[list[int], str]:
    binary = path.read_bytes()
    if len(binary) != BYTES:
        raise ValueError(f"{path}: expected {BYTES} bytes, got {len(binary)}")
    return list(struct.unpack(">8192I", binary)), hashlib.sha256(binary).hexdigest()


def compare(a: list[int], b: list[int]) -> dict:
    if len(a) != WORDS or len(b) != WORDS:
        raise ValueError("both tables require 8192 words")
    bad = [i for i in range(WORDS) if a[i] != b[i]]
    return {
        "mismatches": len(bad),
        "matches": WORDS - len(bad),
        "max_abs_word_difference": max((abs(a[i] - b[i]) for i in bad), default=0),
        "first_mismatches": [
            {"index": i, "reference": f"0x{a[i]:08x}", "candidate": f"0x{b[i]:08x}"}
            for i in bad[:32]
        ],
        "NOTE": "Equality is not physical provenance; provenance needs board capture metadata."
    }


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("reference", type=Path)
    p.add_argument("candidate", type=Path)
    p.add_argument("--json", type=Path, help="save full comparison summary")
    args = p.parse_args()
    a, hash_a = load_table(args.reference)
    b, hash_b = load_table(args.candidate)
    report = compare(a, b)
    report["reference_sha256"] = hash_a
    report["candidate_sha256"] = hash_b
    output = json.dumps(report, indent=2) + "\n"
    if args.json:
        args.json.write_text(output, encoding="utf-8")
    print(output, end="")

if __name__ == "__main__":
    main()
