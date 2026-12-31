# SPDX-License-Identifier: BSD-3-Clause
'''Negative regressions: ObservedSubset against the native ct1748_exec_* core.

Usage: python test_ct1748_c_rejections.py LIBRARY

LIBRARY is the DLL/SO of the independent C diagnostic core. It is loaded
through the ExecutorAPI declared by test_ct1748_c_core.py so both scripts
share one description of the ct1748_exec_* boundary. Every case runs twice:

1. Python: tools/ct1748_diagnostic_subset.ObservedSubset must reject with the
   expected reason at the expected call, or - for the accepted control - reach
   a stable state; its stop PC is recorded.
2. C: ct1748_exec_run / ct1748_exec_host_read must return a nonzero status for
   a rejection (zero for the control), must carry a nonempty error string while
   rejecting, and ct1748_exec_pc must equal the Python stop PC.

Instruction words come only from the real failures already exercised by
test_ct1748_diagnostic_subset.py (its multiplier and output-interrupt fixture
mutations) or from encodings the Python model itself defines; this file
invents no semantics. Exit status: 0 only when every case agrees on both
sides, 1 when any case disagrees, 2 when the library cannot be loaded.
'''
from __future__ import annotations

import argparse
import contextlib
import ctypes
import importlib.util
import json
import struct
import sys
from pathlib import Path
from typing import Optional, Sequence

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
FIXTURES = HERE / 'fixtures'

SPEC = importlib.util.spec_from_file_location(
    'ct1748_subset', ROOT / 'tools' / 'ct1748_diagnostic_subset.py')
subset = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(subset)

sys.path.insert(0, str(HERE))
try:
    from test_ct1748_c_core import loaded_executor
except Exception as error:  # reported below as exit status 2
    print(f'ERROR: cannot import test_ct1748_c_core: {error}', file=sys.stderr)
    raise SystemExit(2)

RUN_LIMIT = 10_000


def packet(words):
    '''Encode words with the measured input-wire permutation plus checksum.'''
    raw = bytes(subset.unwire(byte) for word in words
                for byte in word.to_bytes(4, 'little'))
    return raw + struct.pack('<HH', sum(raw) & 65535, 0)


def _multiply_words():
    fixture = json.loads(
        (FIXTURES / 'ct3990-csp-multiplier-reference.json').read_text(encoding='utf-8'))
    case = next(group for group in fixture['groups']
                if group['name'] == 'multiply')['cases'][0]
    return [int(word, 16) for word in case['words']]


def _output_words():
    fixture = json.loads(
        (FIXTURES / 'ct3990-csp-output-interrupt-reference.json').read_text(encoding='utf-8'))
    return [int(word, 16) for word in fixture['groups'][0]['cases'][0]['words']]


def build_cases():
    '''Every rejection below is already defined by the Python model.'''
    cases = []

    def add(name, note, words, reason=None, limit=RUN_LIMIT,
            reject_at='run', expect=True, prime_command=False):
        cases.append({'name': name, 'note': note, 'words': list(words),
                      'reason': reason, 'limit': limit,
                      'reject_at': reject_at, 'expect': expect,
                      'prime_command': prime_command})

    # doc/hardware/ct1748-isa.md: the original mu-law/A-law packet stops at
    # word address 00Bh on instruction 63900000h.
    add('extended_63900000', '63900000h extended transfer instruction',
        [0] * 11 + [0x63900000], 'extended transfer fields')

    # X0 = 0, then an LDN that reads X RAM before anything was stored there.
    add('uninitialized_data_ram', 'read of never-written data RAM',
        [0xF8000000, 0x00000400], 'uninitialized data RAM')

    # An L-form load from the T register before T was ever written.
    add('uninitialized_t_register', 'load from never-initialized T register',
        [0x04000800], 'uninitialized T register')

    multiply = _multiply_words()

    words = list(multiply)
    words[words.index(0x04000c00)] &= ~0x800
    add('uninitialized_multiplier_input', 'M input never marked initialized',
        words, 'uninitialized multiplier input')

    words = list(multiply)
    position = next(i for i, word in enumerate(words) if word >> 16 == 0x6821)
    words[position] ^= 0x400
    add('unmeasured_multiplier_control', 'control bit outside the measured set',
        words, 'unmeasured multiplier control combination')

    words = list(multiply)
    words[words.index(0x74a90000) - 1] = 0x742b0000
    add('short_product_pipeline', 'OPIM immediately before the product read',
        words, 'multiplier pipeline separation')

    pipeline = json.loads((FIXTURES / 'ct3990-csp-multiplier-pipeline-reference.json').read_text(encoding='utf-8'))
    case = pipeline['groups'][0]['cases'][0]
    original = [int(word, 16) for word in case['words']]
    replacement = case['settings']['replacement_pc']
    for kind in ('nonzero_bsc', 'control_write', 'other_opim', 'other_instruction', 'other_product'):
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
        add('short_replacement_' + kind, 'unmeasured short-delay replacement history',
            words, 'multiplier pipeline separation')
    short_flags = json.loads((FIXTURES / 'ct3990-csp-multiplier-short-flags-reference.json').read_text(encoding='utf-8'))
    words = [int(word, 16) for word in short_flags['groups'][0]['cases'][0]['words']]
    add('short_product_flags_accepted', 'measured immediate CCR capture',
        words, expect=False, reject_at=None)
    words = list(words)
    words[words.index(0x04120000)] = 0x04000000
    add('short_product_flags_uninitialized', 'preserved CCR fields still require initialization',
        words, 'uninitialized CCR fields')

    words = _output_words()
    words[words.index(0x688e80ff)] = 0x688e10ff
    add('peripheral_interrupt_not_modeled', 'enabled peripheral interrupt source',
        words, 'peripheral/external interrupt')

    add('rti_without_interrupt_context',
        'RTI with no mailbox interrupt to return from',
        [0xA8080000], 'RTI without a supported mailbox exchange')

    # B = 0, B -> output latch, mask 80h with every source known, enable, then
    # a stable self-branch; the host read then vectors to 5 inside a 5-word
    # program, so the handler address lies outside the uploaded code.
    add('interrupt_vector_outside_code', 'vector-5 host read beyond the program',
        [0x00278000, 0x63808088, 0x688E80FF, 0x68830000, 0x88000100],
        'outside uploaded code', reject_at='host_read')

    pending = json.loads((FIXTURES / 'ct3990-csp-pending-read-reference.json').read_text(encoding='utf-8'))
    words = [int(word, 16) for word in pending['groups'][0]['cases'][0]['words']]
    enable = words.index(0x688ec0ff) + 1
    words[enable + 1] = 0
    add('pending_read_enable_before_extra_instruction',
        'pending read enable followed by an unmeasured handler continuation',
        words, 'pending-read enable outside measured', reject_at='host_exchange')
    words = [int(word, 16) for word in pending['groups'][0]['cases'][0]['words']]
    words[enable] = 0xeb630000
    add('pending_read_legacy_enable', 'pending read enabled through the unmeasured INI form',
        words, 'pending-event unmasking is not modeled', reject_at='host_exchange')

    entry = json.loads((FIXTURES / 'ct3990-csp-pending-entry-reference.json').read_text(encoding='utf-8'))
    entry_words = [int(word, 16) for word in entry['groups'][0]['cases'][0]['words']]
    enable = entry_words.index(0x688ec0ff) + 1
    for name, continuation in (
        ('pending_return_branch', [0x88000000]),
        ('pending_return_memory', [0xf8000000]),
        ('pending_return_second_enable', [0x68830000]),
        ('pending_return_missing_rti', []),
        ('pending_return_beyond_measured_gap', [0] * 257 + [0x04278000, 0xa8080000]),
    ):
        words = entry_words[:enable + 1] + continuation
        add(name, 'pending-read continuation outside the measured straight-line return',
            words, 'pending-read enable outside measured', reject_at='host_exchange')

    command = json.loads((FIXTURES / 'ct3990-csp-pending-command-reference.json').read_text(encoding='utf-8'))
    command_words = [int(word, 16) for word in command['groups'][0]['cases'][1]['words']]
    mask = command_words.index(0x688ec0ff)
    for name, position, replacement, reason in (
        ('pending_command_mask_outside_sequence', mask, 0x688e40ff,
         'pending-command mask write outside measured'),
        ('pending_command_extra_instruction', mask + 2, 0,
         'pending-command enable outside measured'),
        ('pending_command_branch_before_return', mask + 2, 0x88000000,
         'pending-command enable outside measured'),
        ('pending_command_legacy_enable', mask + 1, 0xeb630000,
         'pending-event unmasking is not modeled'),
        ('pending_command_disable_without_marker', mask + 1, 0xeb620000,
         'pending-command disable outside measured'),
    ):
        words = list(command_words)
        words[position] = replacement
        add(name, 'pending command outside the measured vector-5 return sequence',
            words, reason, reject_at='host_read', prime_command=True)

    command_entry = json.loads((FIXTURES / 'ct3990-csp-command-entry-reference.json').read_text(encoding='utf-8'))
    command_entry_words = [int(word, 16) for word in command_entry['groups'][0]['cases'][0]['words']]
    enable = command_entry_words.index(0x688ec0ff) + 1
    for name, continuation in (
        ('pending_command_return_branch', [0x88000000]),
        ('pending_command_return_memory', [0xf8000000]),
        ('pending_command_return_second_enable', [0x68830000]),
        ('pending_command_return_missing_rti', []),
        ('pending_command_return_beyond_measured_gap', [0] * 257 + [0x04278000, 0xa8080000]),
        ('pending_command_return_wrong_source_mask', [0x04278000, 0x63808088, 0x688e40ff, 0xa8080000]),
    ):
        words = command_entry_words[:enable + 1] + continuation
        add(name, 'pending-command continuation outside the measured straight-line return',
            words, 'pending-command enable outside measured', reject_at='host_read', prime_command=True)
    words = list(command_words)
    words[mask] = 0x688e80ff
    add('pending_command_remask_without_marker',
        'command-source remask outside the measured marker/output/return tail',
        words, 'pending-command mask write outside measured', reject_at='host_read', prime_command=True)

    for suffix, target_offset in (('marker_and_output', 3), ('marker', 2)):
        for name, instruction, reason in (
            ('disable', 0xeb620000, 'pending-command disable outside measured'),
            ('remask', 0x688e80ff, 'pending-command mask write outside measured'),
        ):
            words = command_entry_words[:enable]
            target = len(words) + target_offset
            words += [0x88000000 | (target << 6),
                      0x04278000, 0x63808088, instruction, 0xa8080000]
            add(f'pending_command_{name}_skipped_{suffix}',
                'branch bypasses the marker/output instructions before the return control',
                words, reason, reject_at='host_read', prime_command=True)

    add('accumulator_precision_uninitialized', 'A feedback before a known full-width write',
        [0x74430000], 'uninitialized or unmeasured accumulator precision')
    add('accumulator_feedback_other_immediate', 'SR form with an unmeasured immediate field',
        [0x74430001], 'accumulator ALU input selection')
    add('accumulator_feedback_after_unmeasured_load', '16-bit L transfer has unmeasured low precision',
        [0x742b0001, 0x04002001, 0x04290000, 0x74430000],
        'uninitialized or unmeasured accumulator precision')
    add('accumulator_feedback_without_shift', 'known A and T with no BSC initialization',
        [0x742b0001, 0x04002001, 0x74430000], 'uninitialized shift control')
    for name, value in (('positive', 0x7fff), ('negative', 0x8000)):
        words = [0x742b0000, 0x63020000, 0x742b0000 | value, 0x04002001, 0x74430000]
        words.append(0x88000000 | (len(words) << 6))
        add(f'accumulator_feedback_{name}_overflow', 'measured signed feedback overflow',
            words, expect=False, reject_at=None)
    add('accumulator_after_unmeasured_immediate_overflow', 'overflowing non-feedback write has unmeasured low precision',
        [0x742b0000, 0x63020000, 0x742b7fff, 0x04002001, 0x74030001, 0x74430000],
        'uninitialized or unmeasured accumulator precision')
    accumulator = json.loads((FIXTURES / 'ct3990-csp-accumulator-reference.json').read_text(encoding='utf-8'))
    feedback_words = [int(word, 16) for word in accumulator['groups'][0]['cases'][3]['words']]
    output = feedback_words.index(0x62808088)
    add('accumulator_feedback_zero_branch', 'measured cancellation sets Z before the branch',
        feedback_words[:output] + [0x8c000000 | (output << 6), 0xffffffff],
        expect=False, reject_at=None)
    add('accumulator_feedback_retained_flags_unknown', 'feedback preserves knowledge of prior CCR fields',
        [0x742b0000, 0x63020000, 0x742b0001, 0x04002001, 0x74430000, 0x04005001],
        'uninitialized CCR fields')
    add('accumulator_feedback_multiplier_unknown', 'SR operand multiplier side effects remain unmeasured',
        feedback_words[:output] + [0x74a90000], 'uninitialized multiplier input/control fields')
    add('changing_fractional_state_same_pc_not_stable', 'fraction changes while the visible A high word stays zero',
        [0x742b0010, 0x63020000, 0x742b0001, 0x04002001, 0x742b0000, 0x74430000, 0x88000140],
        'instruction limit exceeded', limit=200)

    # Control: one instruction that jumps to itself is a stable repeated
    # state, so neither side may reject it.
    add('repeated_state_loop_accepted', 'minimal repeated-state loop',
        [0x88000000], expect=False, reject_at=None)

    # A = 0; loop: T = A; A = T + 1; branch back. The PC repeats every lap
    # while a register keeps changing, so stability must not be judged on the
    # PC alone, and a short budget must still end in the step-limit rejection.
    changing = [0x00270000, 0x00002001, 0x74050001, 0x88000040]
    add('step_limit_exceeded', 'finite step budget too small',
        changing, 'instruction limit exceeded', limit=10)
    add('changing_state_same_pc_not_stable',
        'same PC, register state changes every lap',
        changing, 'instruction limit exceeded', limit=200)
    return cases


def python_eval(case):
    '''Run one case through ObservedSubset: (status, pc, detail, call).'''
    cpu = subset.ObservedSubset(packet(case['words']))
    call = 'run'
    try:
        cpu.run(case['limit'])
        if case['prime_command']:
            call = 'host_exchange'
            cpu.host_exchange(1, 0x23)
        if case['reject_at'] == 'host_read':
            call = 'host_read'
            cpu.host_read()
        if case['reject_at'] == 'host_exchange':
            call = 'host_read'
            cpu.host_read()
            call = 'host_exchange'
            cpu.host_exchange(1, 0x23)
    except subset.Unsupported as error:
        return 'reject', cpu.pc, str(error), call
    except Exception as error:
        return 'error', cpu.pc, f'{type(error).__name__}: {error}', call
    return 'accept', cpu.pc, '', call


def native_eval(api, case):
    '''Run one case through the C core: (status, pc, detail, call).'''
    words = (ctypes.c_uint32 * len(case['words']))(*case['words'])
    handle = api.create(words, len(case['words']), 0, 0, 0)
    if not handle:
        return 'error', None, 'ct1748_exec_create returned NULL', 'run'
    try:
        call = 'run'
        status = api.run(handle, case['limit'])
        if status == 0 and case['prime_command']:
            call = 'host_exchange'
            status = api.host_exchange(handle, 1, 0x23, case['limit'])
        if status == 0 and case['reject_at'] == 'host_read':
            call = 'host_read'
            value = ctypes.c_uint8()
            status = api.host_read(handle, ctypes.byref(value), case['limit'])
        if status == 0 and case['reject_at'] == 'host_exchange':
            call = 'host_read'
            value = ctypes.c_uint8()
            status = api.host_read(handle, ctypes.byref(value), case['limit'])
            if status == 0:
                call = 'host_exchange'
                status = api.host_exchange(handle, 1, 0x23, case['limit'])
        raw = api.error(handle)
        detail = raw.decode('utf-8', 'replace') if isinstance(raw, bytes) else (raw or '')
        detail = ' '.join(detail.split())
        return ('reject' if status else 'accept'), int(api.pc(handle)), detail, call
    finally:
        api.destroy(handle)


def compare(case, py, native):
    '''Return the list of ways this case failed to agree.'''
    problems = []
    expected_call = case['reject_at']
    reason = case['reason']
    p_status, p_pc, p_detail, p_call = py
    if case['expect']:
        if p_status != 'reject':
            problems.append(
                f'Python {p_status} instead of rejecting (pc=0x{p_pc:03x})')
        else:
            if p_call != expected_call:
                problems.append(
                    f'Python rejected at {p_call}, expected {expected_call}')
            if reason not in p_detail:
                problems.append(f'Python reason {p_detail!r} lacks {reason!r}')
    elif p_status != 'accept':
        problems.append(f'Python rejected the stable control: {p_detail}')

    if native is None:
        return problems
    n_status, n_pc, n_detail, n_call = native
    if n_status == 'error' or n_pc is None:
        problems.append(f'C error: {n_detail}')
        return problems
    want = 'reject' if case['expect'] else 'accept'
    if n_status != want:
        problems.append(f'C {n_status} instead of {want}: {n_detail}')
        return problems
    if n_status == 'reject':
        if n_call != expected_call:
            problems.append(f'C rejected at {n_call}, expected {expected_call}')
        if not n_detail:
            problems.append('C rejection carried no error text')
        elif reason not in n_detail:
            problems.append(f'C reason {n_detail!r} lacks {reason!r}')
    if n_pc != p_pc:
        problems.append(f'PC mismatch: python=0x{p_pc:03x} c=0x{n_pc:03x}')
    return problems


def describe(py, native):
    p_status, p_pc, p_detail, p_call = py
    text = f'python={p_status}@{p_call} pc=0x{p_pc:03x}'
    if native is None:
        return text + ' c=unavailable'
    n_status, n_pc, n_detail, n_call = native
    pc = 'pc=?' if n_pc is None else f'pc=0x{n_pc:03x}'
    return f'{text} c={n_status}@{n_call} {pc}'


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('library', type=Path,
                        help='path to the native ct1748_exec_* DLL/SO')
    args = parser.parse_args(argv)

    api = None
    load_error = None
    stack = contextlib.ExitStack()
    try:
        if not args.library.is_file():
            raise FileNotFoundError(f'native executor not found: {args.library}')
        api = stack.enter_context(loaded_executor(args.library))
    except Exception as error:
        load_error = error

    cases = build_cases()
    failed = 0
    try:
        for case in cases:
            py = python_eval(case)
            native = native_eval(api, case) if api is not None else None
            problems = compare(case, py, native)
            verdict = 'FAIL' if problems else 'PASS'
            if problems:
                failed += 1
            name = case['name']
            note = case['note']
            line = f'{verdict} {name}: {describe(py, native)}'
            if py[2] and case['expect']:
                line += f' :: {py[2]}'
            print(line)
            for problem in problems:
                print(f'     - {problem}')
            if note:
                print(f'     ({note})')
    finally:
        stack.close()

    print(f'TOTAL: cases={len(cases)} failed={failed}')
    if load_error is not None:
        print(f'ERROR: C side not executed: {load_error}', file=sys.stderr)
    if failed:
        return 1
    if load_error is not None:
        return 2
    print('All cases agree: Python and C reject/accept at the same PC.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
