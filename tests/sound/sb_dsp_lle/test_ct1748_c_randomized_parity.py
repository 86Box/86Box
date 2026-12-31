# SPDX-License-Identifier: BSD-3-Clause
"""Compare randomized mailbox sequences against the CT1748 diagnostic reference.

This checks software-state parity only. It does not model CSP timing, audio, or codec behavior.
"""
from __future__ import annotations

import argparse
import ctypes
import json
import random
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import test_ct1748_c_core as native
import test_ct1748_diagnostic_subset as reference

TRIALS_PER_CASE = 12
STEPS_PER_TRIAL = 24
SEED = 0x174813


def compare_output(api, cpu, expected, location):
    value = ctypes.c_uint8()
    status = api.peek_output(cpu.handle, ctypes.byref(value))
    if expected is None:
        if status == 0 or 'uninitialized output latch' not in cpu.error_text():
            raise AssertionError(f'{location}: C output latch should be uninitialized')
        return False
    if status != 0 or value.value != expected:
        raise AssertionError(
            f'{location}: output expected {expected!r}, got status={status}, value={value.value}'
        )
    return True


def compare_error(python_error, native_status, native_error, location):
    if (python_error is None) != (native_status == 0):
        raise AssertionError(
            f'{location}: status differs, Python={python_error!r}, '
            f'C status={native_status}, C error={native_error!r}'
        )
    if python_error is not None:
        reason = python_error.split(': ', 1)[-1]
        if reason not in native_error:
            raise AssertionError(
                f'{location}: rejection reason differs, Python={reason!r}, C={native_error!r}'
            )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path, help='path to the CT1748 diagnostic DLL/so')
    args = parser.parse_args()
    if not args.library.is_file():
        parser.error(f'native executor not found: {args.library}')

    randomizer = random.Random(SEED)
    instances = 0
    operations = 0
    matching_error_stops = 0
    uninitialized_outputs = 0
    with native.loaded_executor(args.library) as api:
        for fixture_name in native.DEFAULT_FIXTURES:
            path = native.FIXTURES_DIR / fixture_name
            fixture = json.loads(path.read_text(encoding='utf-8'))
            if fixture.get('format') != native.FIXTURE_FORMAT:
                raise AssertionError(f'{fixture_name}: unexpected fixture format')
            for group in fixture['groups']:
                inactive = group['inactive_interrupt_source_bits']
                for case in group['cases']:
                    words = native.parse_and_check_words(case['name'], case)
                    packet = reference.packet(words)
                    for trial in range(TRIALS_PER_CASE):
                        python_cpu = reference.subset.ObservedSubset(
                            packet, inactive_sources=inactive
                        )
                        c_cpu = native.CpuInstance(api, words, 0, 0, inactive)
                        location = f'{fixture_name}/{case["name"]}/trial={trial}'
                        try:
                            try:
                                python_cpu.run()
                                python_error = None
                            except reference.subset.Unsupported as error:
                                python_error = str(error)
                            c_status = api.run(c_cpu.handle, native.RUN_LIMIT)
                            c_error = c_cpu.error_text() if c_status else None
                            compare_error(python_error, c_status, c_error, location + '/initial')
                            if python_error is not None:
                                matching_error_stops += 1
                                continue
                            if c_cpu.pc() != python_cpu.pc:
                                raise AssertionError(
                                    f'{location}/initial: PC Python={python_cpu.pc}, C={c_cpu.pc()}'
                                )
                            if not compare_output(api, c_cpu, python_cpu.output, location + '/initial'):
                                uninitialized_outputs += 1
                                continue

                            for step in range(STEPS_PER_TRIAL):
                                kind = randomizer.choice(('run', 'exchange', 'read', 'set_data'))
                                if kind == 'exchange':
                                    arguments = (randomizer.randrange(256), randomizer.randrange(256))
                                elif kind == 'set_data':
                                    arguments = (randomizer.randrange(256),)
                                else:
                                    arguments = ()
                                try:
                                    if kind == 'run':
                                        python_cpu.run()
                                        expected = None
                                    elif kind == 'exchange':
                                        python_cpu.host_exchange(*arguments)
                                        expected = None
                                    elif kind == 'set_data':
                                        python_cpu.data = arguments[0]
                                        expected = None
                                    else:
                                        expected = python_cpu.host_read()
                                    python_error = None
                                except reference.subset.Unsupported as error:
                                    python_error = str(error)
                                    expected = None

                                if kind == 'run':
                                    c_status = api.run(c_cpu.handle, native.RUN_LIMIT)
                                    actual = None
                                elif kind == 'exchange':
                                    c_status = api.host_exchange(
                                        c_cpu.handle, *arguments, native.RUN_LIMIT
                                    )
                                    actual = None
                                elif kind == 'set_data':
                                    api.set_data(c_cpu.handle, arguments[0])
                                    c_status = 0
                                    actual = None
                                else:
                                    value = ctypes.c_uint8()
                                    c_status = api.host_read(
                                        c_cpu.handle, ctypes.byref(value), native.RUN_LIMIT
                                    )
                                    actual = value.value if c_status == 0 else None
                                c_error = c_cpu.error_text() if c_status else None
                                step_location = f'{location}/step={step}/{kind}'
                                compare_error(python_error, c_status, c_error, step_location)
                                if python_error is not None:
                                    matching_error_stops += 1
                                    break
                                if kind == 'read' and actual != expected:
                                    raise AssertionError(
                                        f'{step_location}: host_read Python={expected}, C={actual}'
                                    )
                                if c_cpu.pc() != python_cpu.pc:
                                    raise AssertionError(
                                        f'{step_location}: PC Python={python_cpu.pc}, C={c_cpu.pc()}'
                                    )
                                if not compare_output(
                                    api, c_cpu, python_cpu.output, step_location
                                ):
                                    uninitialized_outputs += 1
                                    break
                                operations += 1
                        finally:
                            c_cpu.close()
                        instances += 1

    if instances == 0 or operations == 0:
        raise AssertionError('the randomized parity test performed no comparisons')
    print(json.dumps({
        'fixture_cases': instances // TRIALS_PER_CASE,
        'instances': instances,
        'operations_compared': operations,
        'matching_error_stops': matching_error_stops,
        'uninitialized_outputs': uninitialized_outputs,
        'seed': f'0x{SEED:x}',
        'result': 'PASS',
    }, sort_keys=True))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
