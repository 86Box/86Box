# SPDX-License-Identifier: BSD-3-Clause
"""Optional standard-library checks for the independent diagnostic evaluator."""
from pathlib import Path
import copy
import importlib.util
import json
import struct
import unittest

ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location('ct1748_subset', ROOT / 'tools/ct1748_diagnostic_subset.py')
subset = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(subset)
FIXTURES = Path(__file__).parent / 'fixtures'


def packet(words):
    raw = bytes(subset.unwire(byte) for word in words for byte in word.to_bytes(4, 'little'))
    return raw + struct.pack('<HH', sum(raw) & 65535, 0)


class DiagnosticSubsetTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        fixture = json.loads((FIXTURES / 'ct3990-csp-multiplier-reference.json').read_text())
        cls.case = next(group for group in fixture['groups'] if group['name'] == 'multiply')['cases'][0]

    def words(self):
        return [int(word, 16) for word in self.case['words']]

    def rejects(self, words, message):
        with self.assertRaisesRegex(subset.Unsupported, message):
            subset.ObservedSubset(packet(words)).run()

    def test_native_captures(self):
        for name in ('ct3990-csp-isa-reference.json', 'ct3990-csp-multiplier-reference.json'):
            with self.subTest(fixture=name):
                compared = subset.compare_reference(FIXTURES / name)
                self.assertTrue(compared)
                self.assertTrue(all(row['status'] == 'matched' for row in compared))

    def test_checksum_rejected(self):
        raw = bytearray(packet(self.words()))
        raw[0] ^= 1
        with self.assertRaisesRegex(ValueError, 'checksum mismatch'):
            subset.ObservedSubset(bytes(raw))

    def test_wrong_native_output_rejected(self):
        observed = copy.deepcopy(self.case['observed'])
        observed['reads'] = [observed['reads'][0] ^ 1] * 4
        with self.assertRaises(AssertionError):
            subset.compare_cases([{'name': self.case['name'], 'packet': packet(self.words())}], [observed])

    def test_short_product_pipeline_rejected(self):
        words = self.words()
        position = words.index(0x74a90000)
        words[position - 1] = 0x742b0000  # OPIM updates N immediately before the read.
        self.rejects(words, 'pipeline separation')

    def test_unmeasured_multiplier_control_rejected(self):
        words = self.words()
        position = next(i for i, word in enumerate(words) if word >> 16 == 0x6821)
        words[position] ^= 0x100
        self.rejects(words, 'unmeasured multiplier control')

    def test_shifted_product_rejected(self):
        words = self.words()
        words[words.index(0x63020000) - 1] = 0x742b0001
        self.rejects(words, 'shifted multiplier result')

    def test_uninitialized_m_rejected(self):
        words = self.words()
        words[words.index(0x04000c00)] &= ~0x800
        self.rejects(words, 'uninitialized multiplier input')

    def test_unmeasured_opim_n_side_effect_rejected(self):
        words = self.words()
        words[words.index(0x74a90000) - 8] = 0x741b2000  # OR with an immediate.
        self.rejects(words, 'uninitialized multiplier input')

    def test_multiplier_interrupt_interaction_rejected(self):
        words = self.words()
        words[words.index(0x74a90000) - 1] = 0xeb630000
        self.rejects(words, 'interaction with interrupts')


if __name__ == '__main__':
    unittest.main()
