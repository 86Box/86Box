#!/usr/bin/env python3
"""Rendition reciprocal seed ROM study generator (RDV-EVID-025/026).

Patent US6240338B1 / WO1997008615A1 discloses a 256x13 seed ROM and a
256x6 correction ROM for a 12-bit normalized fraction; its actual ROM
contents and a directly equivalent 8192-entry V2200 ROM dump are absent.

This file deliberately produces a RECONSTRUCTION/CANDIDATE, not a silicon ROM.
It neither asserts nor supplies proven Rendition table contents.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import struct
from pathlib import Path

INDEX_BITS = 13
WORDS = 1 << INDEX_BITS
SHIFT = 32 - INDEX_BITS
# Implementation-selected fixed-point precision. Patent describes a 15-bit
# normalized result; the V2200 seed register is a left-aligned 32-bit word.
PRECISION = 15


def true_q15(mantissa12: int) -> int:
    """An EXPLICITLY CHOSEN Q14 reference, not a patent-derived ROM value.

    X = 1 + mantissa / 4096, reciprocal fixed with binary point at bit14.
    Integer floor makes all samples deterministic (no float/libm dependency).
    """
    if not 0 <= mantissa12 < 4096:
        raise ValueError("12-bit mantissa must be 0..4095")
    return ((1 << 14) * 4096) // (4096 + mantissa12)


def patent_dual_reconstruction() -> tuple[list[int], list[int], dict]:
    """Implement the patent's address-sharing/minimum-error procedure.

    Seed uses bits 11..4; correction uses bits 11..8 and 3..0. All
    entries are selected from the minimum across equivalent input groups.
    The *numerical fixed-point convention* is our own, NOT patent ROM data.
    """
    base = [min(true_q15((hi << 4) | lo) for lo in range(16))
            for hi in range(256)]
    correction = []
    for address in range(256):
        upper4, lower4 = address >> 4, address & 15
        correction.append(min(true_q15((upper4 << 8) | (middle << 4) | lower4)
                              - base[(upper4 << 4) | middle]
                              for middle in range(16)))
    assert all(0 <= v < 64 for v in correction)
    worst_error = 0
    exact = 0
    for m in range(4096):
        address = ((m >> 8) << 4) | (m & 15)
        guess = base[m >> 4] + correction[address]
        assert guess <= true_q15(m)
        worst_error = max(worst_error, true_q15(m) - guess)
        exact += guess == true_q15(m)
    return base, correction, {
        "model": "PATENT_TWO_TABLE_RECONSTRUCTION_NOT_HARDWARE_DATA",
        "seed_entries": 256, "seed_storage_bits_in_patent": 13,
        "correction_entries": 256, "correction_storage_bits_in_patent": 6,
        "chosen_q_point": 14, "max_correction": max(correction),
        "max_error_q14": worst_error, "exact_inputs": exact,
    }


def candidate_word(index: int, precision: int = PRECISION) -> int:
    """Conservative 13-bit-indexed, left-aligned candidate for normalized 1/x.

    Normalize 32-bit input such that bit31=1. Each index covers 2^19 input
    values; use the *largest* input in that interval so estimate <= true
    reciprocal for any original word with that index. Reconstruct fixed
    Q32 output with exact rational integer arithmetic; quantize DOWN to
    15 significant bits, left aligned. Unreachable index 0..4095 = zero.

    NOTE: Neither this quantization nor the 32-bit output mapping is
    established to match the physical V2200, only the index normalization.
    """
    if not 0 <= index < WORDS or not 1 <= precision <= 32:
        raise ValueError("bad index or precision")
    if index < (1 << (INDEX_BITS - 1)):
        return 0
    highest_input = ((index + 1) << SHIFT) - 1
    raw = min(0x7FFFFFFF, (1 << 62) // highest_input)
    discard = 0 if precision >= 31 else (31 - precision)
    return (raw >> discard) << discard


def candidate_table(precision: int = PRECISION) -> list[int]:
    return [candidate_word(i, precision) for i in range(WORDS)]


def write_outputs(destination: Path, precision: int = PRECISION) -> dict:
    destination.mkdir(parents=True, exist_ok=True)
    words = candidate_table(precision)
    be = b"".join(struct.pack(">I", w) for w in words)
    (destination / "seedsr_candidate_8192_be32.bin").write_bytes(be)
    seed, corr, stats = patent_dual_reconstruction()
    # Separate files: generator NEVER silently connects these to the CPU.
    (destination / "patent_reconstruction_estimate256_be16.bin").write_bytes(
        b"".join(struct.pack(">H", x) for x in seed))
    (destination / "patent_reconstruction_error256_u8.bin").write_bytes(bytes(corr))
    md = {
        "WARNING": "EXPERIMENTAL; NOT A DUMP OR VERIFIED CHIP ROM",
        "patent": "US6240338B1; WO1997008615A1",
        "technical_spec": "Rendition V2200 1159-001 RevB sections 2.3 and 3.5",
        "table_kind": "PATENT_INSPIRED_NORMALIZED_RECIPROCAL_LOWER_BOUND",
        "table_words": WORDS, "word_bits": 32, "big_endian": True,
        "precision_bits_candidate": precision,
        "index": "(input << clz32(input)) >> 19 for nonzero inputs",
        "normalization": "32-bit unsigned, leading one aligned to bit31",
        "unreachable_indexes": "0x0000..0x0fff (zeroed)",
        "candidate_formula": "floor(2^63 / ((((index+1) << 19) - 1))) quantized downward",
        "sha256": hashlib.sha256(be).hexdigest(),
        "first_reachable_index": f"0x{words[4096]:08x}",
        "last_index": f"0x{words[-1]:08x}",
        "patent_two_table_reconstruction": stats,
        "validated_against_hardware": False,
    }
    (destination / "seedsr_candidate_metadata.json").write_text(
        json.dumps(md, indent=2) + "\n", encoding="utf-8")
    return md


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--output-dir", type=Path, required=True)
    p.add_argument("--precision", type=int, choices=range(1, 33), default=PRECISION,
                   metavar="1..32")
    args = p.parse_args()
    md = write_outputs(args.output_dir, args.precision)
    print("EXPERIMENTAL PATENT-INSPIRED SEED ROM (NOT hardware-validated)")
    print(json.dumps({k: md[k] for k in ("table_words", "sha256", "first_reachable_index",
                                          "last_index", "patent_two_table_reconstruction")}, indent=2))


if __name__ == "__main__":
    main()
