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
        output_mul = json.loads((FIXTURES / 'ct3990-csp-output-multiplier-reference.json').read_text())
        cls.output_mul_cases = output_mul['groups'][0]['cases']

    def words(self):
        return [int(word, 16) for word in self.case['words']]

    def rejects(self, words, message):
        with self.assertRaisesRegex(subset.Unsupported, message):
            subset.ObservedSubset(packet(words)).run()

    def test_native_captures(self):
        for name in ('ct3990-csp-isa-reference.json', 'ct3990-csp-multiplier-reference.json',
                     'ct3990-csp-interrupt-reference.json', 'ct3990-csp-output-interrupt-reference.json',
                     'ct3990-csp-output-multiplier-reference.json', 'ct3990-csp-mask-order-reference.json',
                     'ct3990-csp-pending-read-reference.json', 'ct3990-csp-pending-read-rearm-reference.json',
                     'ct3990-csp-pending-entry-reference.json', 'ct3990-csp-pending-entry-control-reference.json',
                     'ct3990-csp-pending-command-reference.json', 'ct3990-csp-pending-command-rearm-reference.json',
                     'ct3990-csp-command-entry-reference.json', 'ct3990-csp-command-entry-control-reference.json',
                     'ct3990-csp-accumulator-reference.json', 'ct3990-csp-accumulator-flags-reference.json',
                     'ct3990-csp-accumulator-overflow-reference.json',
                     'ct3990-csp-multiplier-bsc-reference.json',
                     'ct3990-csp-multiplier-pipeline-reference.json',
                     'ct3990-csp-multiplier-short-flags-reference.json',
                     'ct3990-csp-multiplier-retained-flags-reference.json',
                     'ct3990-csp-fifo-control-reference.json'):
            with self.subTest(fixture=name):
                compared = subset.compare_reference(FIXTURES / name)
                self.assertTrue(compared)
                self.assertTrue(all(row['status'] == 'matched' for row in compared))

    def test_paired_interrupt_timing_fixture(self):
        fixture = json.loads((FIXTURES / 'ct3990-csp-paired-irq-timing.json').read_text(encoding='utf-8'))
        self.assertEqual(fixture['format'], 'ct1748-native-paired-irq-timing-1')
        self.assertEqual(fixture['pm_timer_hz'], 3579545)
        self.assertEqual(len(fixture['groups']), 3)
        for group in fixture['groups']:
            with self.subTest(group=group['name']):
                self.assertEqual(group['cleanup'], {'restored_program_ram': True, 'restore_attempts': 1,
                                                     'final_reset': 0, 'native_error': 0})
                self.assertEqual({row['mask'] for row in group['cases']}, {0, 0x10, 0x20, 0x30})
                for row in group['cases']:
                    for label in ('sample_program', 'readback_program'):
                        program = row[label]
                        encoded = packet([int(word, 16) for word in program['words']])
                        self.assertEqual(int.from_bytes(encoded[-4:-2], 'little'), program['encoded_checksum'])
                    sample, readback = row['observed_sample'], row['observed_readback']
                    self.assertTrue(sample['program_readback'] and readback['program_readback'])
                    self.assertEqual(sample['timed_ticks'], row['pm_ticks'])
                    self.assertEqual([entry['command'] for entry in readback['commands']], [0x80, 0x81, 0x80, 0x81])
                    replies = [entry['reply'] for entry in readback['commands']]
                    self.assertEqual(row['vector_counts'], [replies[0] | replies[1] << 8,
                                                            replies[2] | replies[3] << 8])
                    for count, bit in zip(row['vector_counts'], (0x10, 0x20)):
                        self.assertEqual(count != 0, bool(row['mask'] & bit))

    def test_interrupt_order_fixture(self):
        fixture = json.loads((FIXTURES / 'ct3990-csp-irq-order.json').read_text(encoding='utf-8'))
        self.assertEqual(fixture['format'], 'ct1748-native-irq-order-1')
        self.assertEqual(len(fixture['groups']), 2)
        for group in fixture['groups']:
            with self.subTest(group=group['name']):
                self.assertEqual(group['cleanup'], {'restored_program_ram': True, 'restore_attempts': 1,
                                                     'final_reset': 0, 'native_error': 0})
                self.assertEqual({row['mask'] for row in group['cases']}, {0, 0x10, 0x20, 0x30})
                for row in group['cases']:
                    for label in ('sample_program', 'readback_program'):
                        program = row[label]
                        encoded = packet([int(word, 16) for word in program['words']])
                        self.assertEqual(int.from_bytes(encoded[-4:-2], 'little'), program['encoded_checksum'])
                    sampled, readback = row['observed_sample'], row['observed_readback']
                    self.assertTrue(sampled['program_readback'] and readback['program_readback'])
                    replies = [item['reply'] for item in readback['commands']]
                    self.assertEqual([item['command'] for item in readback['commands']], [0x80, 0x81] * 17)
                    words = [replies[i] | replies[i + 1] << 8 for i in range(0, len(replies), 2)]
                    self.assertEqual(words, [row['pointer'], *row['entries']])
                    expected = {0: [0xdead] * 16, 0x10: [2] * 16, 0x20: [3] * 16, 0x30: [2, 3] * 8}
                    self.assertEqual(row['entries'], expected[row['mask']])

    def test_transfer_ram_fixture(self):
        fixture = json.loads((FIXTURES / 'ct3990-csp-transfer-ram.json').read_text(encoding='utf-8'))
        self.assertEqual(fixture['format'], 'ct1748-native-transfer-ram-1')
        self.assertEqual(len(fixture['groups']), 2)
        baseline = [0x1100, 0x1101, 0x1102, 0x1103, 0x2200, 0x2201, 0x2202, 0x2203, 0xcafe]
        writers = {
            'baseline_sample': 0x04000000,
            'b_6390_addr0_sample': 0x63900000,
            'b_6380_addr0_sample': 0x63800000,
            'b_6390_addr1_sample': 0x63900010,
            'b_6390_addr2_sample': 0x63900020,
            'a_6290_addr0_sample': 0x62900000,
            'positive_x0_sample': 0x6380000c,
            'positive_y0_sample': 0x63800004,
        }
        cases = [case for group in fixture['groups'] for case in group['cases']]
        self.assertEqual(len(cases), len(writers))
        self.assertEqual({case['name'] for case in cases}, set(writers))
        for group in fixture['groups']:
            with self.subTest(group=group['name']):
                self.assertEqual(group['cleanup'], {'restored_program_ram': True, 'restore_attempts': 1,
                                                     'final_reset': 0, 'native_error': 0})
                self.assertEqual(len(group['cases']), 4)
                for row in group['cases']:
                    self.assertEqual(row['writer'], writers[row['name']])
                    self.assertIn(row['writer'], [int(word, 16) for word in row['sample_program']['words']])
                    for label in ('sample_program', 'readback_program'):
                        program = row[label]
                        encoded = packet([int(word, 16) for word in program['words']])
                        self.assertEqual(int.from_bytes(encoded[-4:-2], 'little'), program['encoded_checksum'])
                    sampled, readback = row['observed_sample'], row['observed_readback']
                    self.assertTrue(sampled['program_readback'] and readback['program_readback'])
                    self.assertEqual([item['command'] for item in readback['commands']], [0x80, 0x81] * 9)
                    replies = [item['reply'] for item in readback['commands']]
                    self.assertEqual(row['values'], [replies[i] | replies[i + 1] << 8
                                                     for i in range(0, len(replies), 2)])
                    expected = baseline.copy()
                    if row['name'] == 'positive_x0_sample':
                        expected[0] = 0x5aa5
                    elif row['name'] == 'positive_y0_sample':
                        expected[4] = 0x5aa5
                    self.assertEqual(row['values'], expected)

    def test_transfer_pending_fixture(self):
        fixture = json.loads((FIXTURES / 'ct3990-csp-transfer-pending.json').read_text(encoding='utf-8'))
        self.assertEqual(fixture['format'], 'ct1748-native-transfer-pending-1')
        self.assertFalse(fixture['writes_xy_data_ram'])
        self.assertEqual(fixture['cleanup'], {'restored_program_ram': True, 'restore_attempts': 1,
                                            'final_reset': 0, 'native_error': 0})
        self.assertEqual(len(fixture['cases']), 8)
        interactions = 0
        for event, source_bit in (('read', 0x80), ('command', 0x40)):
            cases = [row for row in fixture['cases'] if row['event'] == event]
            self.assertEqual(len(cases), 4)
            self.assertEqual({(row['candidate'], row['source_b']) for row in cases},
                             {(False, 0xffff), (True, 0xffff), (True, 0), (True, source_bit)})
            expected_reads = [0x20] * 4 + [0x21, 0x22, 0x23] if event == 'read' else [0x20, 0x21, 0x20]
            expected_ops = ['read'] * 4 + ['exchange'] + ['read'] * 3 if event == 'read' else ['exchange'] * 4 + ['read'] * 3
            for row in cases:
                with self.subTest(case=row['name']):
                    words = [int(word, 16) for word in row['words']]
                    encoded = packet(words)
                    self.assertEqual(int.from_bytes(encoded[-4:-2], 'little'), row['encoded_checksum'])
                    self.assertEqual(words.count(0x63900000), int(row['candidate']))
                    observed = row['observed']
                    self.assertTrue(observed['program_readback'])
                    operations = observed['host_sequence']
                    self.assertEqual([item['kind'] for item in operations], expected_ops)
                    replies = [item['value'] for item in operations if item['kind'] == 'read']
                    self.assertEqual(replies, expected_reads)
                    self.assertEqual(replies, row['prediction']['retained_event_read_values'])
                    self.assertNotEqual(replies, row['prediction']['cleared_event_read_values'])
                    interactions += len(operations)
        self.assertEqual(interactions, fixture['host_interactions'])
        self.assertEqual(interactions, 60)
        self.rejects([0x04398000, 0x63900000], 'extended transfer fields')
        self.rejects([0x04278000, 0x63900000], 'extended transfer fields')

    def test_transfer_accumulator_fixture(self):
        fixture = json.loads((FIXTURES / 'ct3990-csp-transfer-accumulator.json').read_text(encoding='utf-8'))
        self.assertEqual(fixture['format'], 'ct1748-native-transfer-accumulator-1')
        self.assertFalse(fixture['writes_xy_data_ram'])
        self.assertEqual(fixture['cleanup'], {'restored_program_ram': True, 'restore_attempts': 1,
                                            'final_reset': 0, 'native_error': 0})
        self.assertEqual(len(fixture['cases']), 8)
        candidates = 0
        for row in fixture['cases']:
            with self.subTest(case=row['name']):
                words = [int(word, 16) for word in row['words']]
                self.assertTrue(row['observed']['program_readback'])
                self.assertEqual(row['observed']['reads'], row['prediction']['full_precision_reads'])
                self.assertEqual(len(row['observed']['reads']), 4)
                encoded = packet(words)
                self.assertEqual(int.from_bytes(encoded[-4:-2], 'little'), row['encoded_checksum'])
                if row['settings']['candidate'] is not None:
                    candidates += 1
                    self.assertEqual(sum(word in (0x63900000, 0x62900000) for word in words), 1)
                    self.rejects(words, 'extended transfer fields')
        self.assertEqual(candidates, 4)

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

    def test_short_product_replacement_scope_rejected(self):
        fixture = json.loads((FIXTURES / 'ct3990-csp-multiplier-pipeline-reference.json').read_text(encoding='utf-8'))
        case = fixture['groups'][0]['cases'][0]
        original = [int(word, 16) for word in case['words']]
        replacement = case['settings']['replacement_pc']
        for kind in ('nonzero_bsc', 'control_write', 'other_opim', 'other_instruction', 'other_product'):
            with self.subTest(kind=kind):
                words = list(original)
                if kind == 'nonzero_bsc':
                    words[words.index(0x63020000) - 1] = 0x742b0001
                elif kind == 'control_write':
                    words.insert(replacement, 0x6821d8ff)
                elif kind == 'other_opim':
                    words[replacement] = 0x74290004
                elif kind == 'other_instruction':
                    words.insert(replacement + 1, 0x04002001)
                else:
                    words[replacement + 1] = 0x74a90001
                self.rejects(words, 'pipeline separation')

    def test_short_product_flags_require_initialized_preserved_bits(self):
        fixture = json.loads((FIXTURES / 'ct3990-csp-multiplier-short-flags-reference.json').read_text(encoding='utf-8'))
        case = fixture['groups'][0]['cases'][0]
        words = [int(word, 16) for word in case['words']]
        words[words.index(0x04120000)] = 0x04000000  # Omit the explicit LCCR initialization.
        self.rejects(words, 'uninitialized CCR fields')

    def test_unmeasured_multiplier_control_rejected(self):
        words = self.words()
        position = next(i for i, word in enumerate(words) if word >> 16 == 0x6821)
        words[position] ^= 0x400
        self.rejects(words, 'unmeasured multiplier control')

    def test_product_without_initialized_bsc_rejected(self):
        words = self.words()
        words[words.index(0x63020000)] = 0x04000000
        self.rejects(words, 'uninitialized shift control')

    def test_nonzero_bsc_unmeasured_product_fields_rejected(self):
        for instruction in (0x74a80000, 0x70a90000, 0x74a90001):
            with self.subTest(instruction=instruction):
                words = self.words()
                words[words.index(0x63020000) - 1] = 0x742b001f
                words[words.index(0x74a90000)] = instruction
                self.rejects(words, 'unmeasured BSC product-transfer fields')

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

    def test_foreground_pending_read_enable_rejected(self):
        cpu = subset.ObservedSubset(packet([0x742b0001, 0x62808088, 0x688e80ff, 0x68830000]))
        for _ in range(3):
            self.assertTrue(cpu.step())
        self.assertEqual(cpu.host_read(), 1)
        with self.assertRaisesRegex(subset.Unsupported, 'pending-read enable outside measured'):
            cpu.step()

    def test_output_irq_multiplier_gate_and_return_retention(self):
        for control, inputs in ((0xd8, (0x4000, 0x4000)), (0xd9, (0x2002, 0x3004))):
            name = f'vector5_control_{control:02x}_inside_latch_enable_68830000_gate_none_low'
            case = next(row for row in self.output_mul_cases if row['name'] == name)
            with self.subTest(control=control):
                cpu = subset.ObservedSubset(packet([int(word, 16) for word in case['words']]))
                cpu.run()
                self.assertEqual(cpu.host_read(), 0xaa)
                self.assertEqual((cpu.m, cpu.n), inputs)
                self.assertIsNone(cpu.return_pc)
                self.assertEqual(cpu.host_read(), case['observed']['reads'][1])

    def test_output_irq_preserves_unknown_multiplier_input_boundary(self):
        cpu = subset.ObservedSubset(packet([0x88000000]))
        cpu.return_pc = 0
        cpu.irq_vector = 5
        cpu.load_multiplier('m', 0x2002)
        self.assertIsNone(cpu.m)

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
