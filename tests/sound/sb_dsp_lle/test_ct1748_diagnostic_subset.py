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
        irq = json.loads((FIXTURES / 'ct3990-csp-interrupt-reference.json').read_text())
        cls.irq_groups = {group['name']: group['cases'] for group in irq['groups']}
        output = json.loads((FIXTURES / 'ct3990-csp-output-interrupt-reference.json').read_text())
        cls.output_cases = output['groups'][0]['cases']

    def words(self):
        return [int(word, 16) for word in self.case['words']]

    def rejects(self, words, message):
        with self.assertRaisesRegex(subset.Unsupported, message):
            subset.ObservedSubset(packet(words)).run()

    def test_native_captures(self):
        for name in ('ct3990-csp-isa-reference.json', 'ct3990-csp-multiplier-reference.json',
                     'ct3990-csp-interrupt-reference.json', 'ct3990-csp-output-interrupt-reference.json'):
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
        words[position - 1] = 0x742b0000  # OPIM updates M/N immediately before the read.
        self.rejects(words, 'pipeline separation')

    def test_unmeasured_multiplier_control_rejected(self):
        words = self.words()
        position = next(i for i, word in enumerate(words) if word >> 16 == 0x6821)
        words[position] ^= 0x400
        self.rejects(words, 'unmeasured multiplier control')

    def test_shifted_product_rejected(self):
        words = self.words()
        words[words.index(0x63020000) - 1] = 0x742b0001
        self.rejects(words, 'shifted multiplier result')

    def test_uninitialized_m_rejected(self):
        words = self.words()
        words[words.index(0x04000c00)] &= ~0x800
        self.rejects(words, 'uninitialized multiplier input')

    def test_unmeasured_opdi_operand_side_effect_rejected(self):
        words = self.words()
        words[words.index(0x74a90000) - 8] = 0x40290000  # OPDI reads initialized X RAM.
        self.rejects(words, 'uninitialized multiplier input')

    def test_extended_interrupt_control_rejected(self):
        words = self.words()
        position = next(i for i, word in enumerate(words) if word >> 16 == 0x6821)
        words[position] ^= 0x400
        words[words.index(0x74a90000) - 1] = 0xeb630000
        self.rejects(words, 'interrupt control fields')

    def test_global_enable_preserves_sat(self):
        values = {}
        for instruction in (0x68830000, 0xeb630000):
            name = f'sat_0_enable_{instruction:08x}_low'
            case = next(p for p in self.irq_groups['irq-enable-sat'] if p['name'] == name)
            cpu = subset.ObservedSubset(packet([int(word, 16) for word in case['words']]))
            cpu.run()
            self.assertEqual(case['observed']['reads'], [cpu.output] * 4)
            values[instruction] = cpu.output
        self.assertEqual(values, {0x68830000: 0x49, 0xeb630000: 0x69})

    def test_host_read_returns_old_output_before_irq(self):
        case = self.output_cases[0]
        cpu = subset.ObservedSubset(packet([int(word, 16) for word in case['words']]))
        cpu.run()
        self.assertEqual(cpu.host_read(), case['observed']['reads'][0])
        self.assertEqual(cpu.output, case['observed']['reads'][1])
        self.assertEqual(cpu.host_read(), case['observed']['reads'][1])

    def test_masked_read_unmasking_rejected(self):
        cpu = subset.ObservedSubset(packet([0x742b0001, 0x62808088, 0x688e80ff, 0x68830000]))
        for _ in range(3):
            self.assertTrue(cpu.step())
        self.assertEqual(cpu.host_read(), 1)
        with self.assertRaisesRegex(subset.Unsupported, 'pending-event unmasking'):
            cpu.step()

    def test_output_irq_invalidates_unmeasured_multiplier_inputs(self):
        case = self.output_cases[0]
        cpu = subset.ObservedSubset(packet([int(word, 16) for word in case['words']]))
        cpu.run()
        cpu.m = cpu.n = 0x4000
        cpu.bsc = cpu.mul_delay = 0
        self.assertEqual(cpu.product(0x04a90000), 0x20000000)
        cpu.host_read()
        with self.assertRaisesRegex(subset.Unsupported, 'uninitialized multiplier input'):
            cpu.product(0x04a90000)

    def test_other_peripheral_sources_still_rejected(self):
        words = [int(word, 16) for word in self.output_cases[0]['words']]
        words[words.index(0x688e80ff)] = 0x688e10ff
        self.rejects(words, 'peripheral/external interrupt')

    def test_lsrb_zero_uses_nonzero_intermediate(self):
        for value in (0, 1):
            with self.subTest(input=value):
                name = f't_{value:04x}_instruction_74350000_ccr_high'
                case = next(p for p in self.irq_groups['irq-lsrb-flags'] if p['name'] == name)
                words = [int(word, 16) for word in case['words']]
                cpu = subset.ObservedSubset(packet(words))
                target = words.index(0x74350000)
                for _ in range(100):
                    if cpu.pc == target:
                        break
                    self.assertTrue(cpu.step())
                else:
                    self.fail('Did not reach the measured LSRB operation')
                self.assertTrue(cpu.step())
                self.assertEqual(cpu.a, 0)
                self.assertTrue(cpu.ccr_known & 0x0800)
                self.assertEqual(bool(cpu.ccr & 0x0800), bool(case['observed']['reads'][0] & 8))


if __name__ == '__main__':
    unittest.main()
