#!/usr/bin/env python3
"""Algebra checks and regression against the RUN0017 V2200 seed capture."""
import re
import tempfile
import unittest
from pathlib import Path
from compare_seed_roms import compare
from generate_seed_rom import (candidate_table, candidate_word, patent_dual_reconstruction,
                               true_q15, v2200_seed_rom, write_outputs)

class SeedGeneratorTests(unittest.TestCase):
    def test_patent_address_sharing_and_conservative_outputs(self):
        seed, corr, m = patent_dual_reconstruction()
        self.assertEqual(len(seed), 256)
        self.assertEqual(len(corr), 256)
        self.assertLess(max(corr), 64)
        for x in range(4096):
            self.assertLessEqual(seed[x >> 4] + corr[((x >> 8) << 4) | (x & 15)], true_q15(x))
        self.assertLess(m['max_error_q14'], 200)

    def test_13_bit_candidate_is_conservative_and_monotone(self):
        values = candidate_table()
        self.assertEqual(len(values), 8192)
        self.assertEqual(values[:4096], [0] * 4096)
        self.assertEqual(values[4096], candidate_word(4096))
        for index in range(4096, 8192):
            self.assertEqual(values[index] & ((1 << 16) - 1), 0)
            self.assertLessEqual(values[index], ((1 << 62) // (((index + 1) << 19) - 1)))
            self.assertLess(values[index], 0x80000000)
            if index > 4096:
                self.assertLessEqual(values[index], values[index - 1])

    def test_v2200_generator_matches_every_reachable_seed(self):
        snapshot = Path(__file__).resolve().parents[2] / "src/video/rendition/v2x00" / "src/risc/seed_rom_v2200.inc"
        captured = [int(value, 16) << 16 for value in
                    re.findall(r"\b0x([0-9a-f]{4})u\b", snapshot.read_text(encoding="utf-8"))]
        base, correction, words = v2200_seed_rom()
        self.assertEqual(len(base), 256)
        self.assertEqual(len(correction), 256)
        self.assertEqual(max(correction), 53)
        self.assertEqual(len(captured), 4096)
        self.assertEqual(words[:4096], [0] * 4096)
        self.assertEqual(words[4096:], captured)

    def test_comparison_requires_exact_8192_words(self):
        a = candidate_table()
        b = a.copy()
        self.assertEqual(compare(a, b)['mismatches'], 0)
        b[4096] ^= 0x20
        report = compare(a, b)
        self.assertEqual(report['mismatches'], 1)
        self.assertEqual(report['first_mismatches'][0]['index'], 4096)
        with self.assertRaises(ValueError):
            compare(a, b[:100])

    def test_deterministic_files(self):
        with tempfile.TemporaryDirectory() as temp:
            dest = Path(temp)
            a = write_outputs(dest)
            b = write_outputs(dest)
            self.assertEqual(a, b)
            self.assertEqual((dest/'seedsr_candidate_8192_be32.bin').stat().st_size, 32768)
            self.assertEqual((dest/'patent_reconstruction_estimate256_be16.bin').stat().st_size, 512)
            self.assertEqual((dest/'patent_reconstruction_error256_u8.bin').stat().st_size, 256)

if __name__ == '__main__':
    unittest.main()
