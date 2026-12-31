# SPDX-License-Identifier: BSD-3-Clause
"""Check resumable instruction budgets against the measured reference programs."""
import ctypes
import json
from pathlib import Path
import sys

import test_ct1748_c_core as native
import test_ct1748_c_limits as limits
import test_ct1748_diagnostic_subset as reference


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def advance(api, cpu, budget):
    executed = ctypes.c_uint(0xFFFFFFFF)
    status = api.advance(cpu.handle, budget, ctypes.byref(executed))
    require(status == 0, f'advance({budget}): {cpu.error_text()}')
    require(executed.value <= budget, 'completed count exceeded the budget')
    return executed.value


def check_program(api, label, words, data, command, inactive_sources, schedule):
    oracle = reference.subset.ObservedSubset(
        reference.packet(words), data, command, inactive_sources)
    steps = oracle.run()
    sliced = reference.subset.ObservedSubset(
        reference.packet(words), data, command, inactive_sources)
    cpu = native.CpuInstance(api, words, data, command, inactive_sources)
    completed = 0
    calls = 0
    try:
        require(advance(api, cpu, 0) == 0, f'{label}: zero budget advanced')
        while completed < steps:
            budget = min(schedule[calls % len(schedule)], steps - completed)
            actual = advance(api, cpu, budget)
            require(actual == budget, f'{label}: stopped after {actual}/{budget}')
            for _ in range(budget):
                sliced.step()
            completed += budget
            calls += 1
            require(cpu.pc() == sliced.pc, f'{label}: sliced PC mismatch')
            if sliced.output is not None:
                require(cpu.peek_output() == sliced.output, f'{label}: sliced output mismatch')
        require(cpu.pc() == oracle.pc, f'{label}: final PC mismatch')
        require(cpu.peek_output() == oracle.output, f'{label}: final output mismatch')
        cpu.run()
        oracle.run()
        require(cpu.pc() == oracle.pc, f'{label}: legacy run changed the settled PC')
        for _ in range(4):
            require(cpu.host_read() == oracle.host_read(), f'{label}: host read mismatch')
            require(cpu.pc() == oracle.pc, f'{label}: host-read PC mismatch')
    finally:
        cpu.close()
    return calls


def check_references(api):
    schedules = ((1,), (2,), (3, 1, 7, 2), (31, 5))
    programs = 0
    instances = 0
    calls = 0
    for filename in native.DEFAULT_FIXTURES:
        fixture = json.loads((native.FIXTURES_DIR / filename).read_text(encoding='utf-8'))
        for group in fixture['groups']:
            inactive_sources = group['inactive_interrupt_source_bits']
            for case in group['cases']:
                words = native.parse_and_check_words(case['name'], case)
                inputs = [(0, 0)] + [(row['data'], row['command'])
                                      for row in case['observed'].get('inputs', [])]
                for data, command in inputs:
                    for schedule in schedules:
                        label = f"{filename}/{case['name']}/{data:02x}/{command:02x}/{schedule}"
                        calls += check_program(api, label, words, data, command,
                                               inactive_sources, schedule)
                        instances += 1
                programs += 1
    require(programs > 0, 'no physical reference programs were checked')
    print(f'PASS sliced references: programs={programs} instances={instances} calls={calls}')


def check_budget_contract(api):
    count = ctypes.c_uint(123)
    require(api.advance(None, 1, ctypes.byref(count)) != 0, 'NULL executor accepted')
    require(count.value == 0, 'invalid executor did not clear completed count')
    cpu = native.CpuInstance(api, [0x04000000, 0x88000000], 0, 0, 0)
    try:
        require(api.advance(cpu.handle, 1, None) != 0, 'NULL count accepted')
        require(cpu.pc() == 0 and not api.error(cpu.handle), 'invalid count changed the CPU')
        require(advance(api, cpu, 0) == 0 and cpu.pc() == 0, 'zero budget changed PC')
        require(advance(api, cpu, 1) == 1 and cpu.pc() == 1, 'one instruction did not pause')
        require(advance(api, cpu, 3) == 3 and cpu.pc() == 0, 'loop budget did not resume')
        require(advance(api, cpu, 100) == 100 and cpu.pc() == 0, 'loop stopped before its budget')
        cpu.run()
        require(not api.error(cpu.handle), 'legacy run failed after sliced execution')
    finally:
        cpu.close()
    cpu = native.CpuInstance(api, [0x88000000], 0, 0, 0)
    try:
        require(advance(api, cpu, 0xFFFFFFFF) == 1, 'self branch did not stop after one instruction')
        require(advance(api, cpu, 1) == 1 and cpu.pc() == 0, 'self branch was not resumable')
        require(api.run(cpu.handle, 0) != 0, 'legacy zero budget unexpectedly succeeded')
        error = cpu.error_text()
        count.value = 123
        require(api.advance(cpu.handle, 0, ctypes.byref(count)) != 0, 'sticky error was cleared')
        require(count.value == 0 and cpu.error_text() == error, 'sticky error details changed')
    finally:
        cpu.close()
    cpu = native.CpuInstance(api, [0x04000000], 0, 0, 0)
    try:
        require(advance(api, cpu, 1) == 1 and cpu.pc() == 1, 'exact final instruction failed')
        count.value = 123
        require(api.advance(cpu.handle, 1, ctypes.byref(count)) != 0, 'outside-code execution succeeded')
        require(count.value == 0 and 'outside uploaded code' in cpu.error_text(),
                'outside-code failure count or reason changed')
    finally:
        cpu.close()
    cpu = native.CpuInstance(api, [0x04000000, 0x63900000], 0, 0, 0)
    try:
        count.value = 123
        require(api.advance(cpu.handle, 3, ctypes.byref(count)) != 0, 'unsupported instruction succeeded')
        require(count.value == 1 and cpu.pc() == 1, 'failure did not preserve the completed prefix')
        require('extended transfer fields' in cpu.error_text(), 'unsupported-instruction reason changed')
    finally:
        cpu.close()
    cpu = native.CpuInstance(api, [0x688e10ff, 0x68830000, 0x88000080], 0, 0, 0)
    try:
        require(advance(api, cpu, 2) == 2 and cpu.pc() == 2, 'IRQ setup did not pause at its budget')
        require(advance(api, cpu, 0) == 0, 'zero budget checked the next instruction')
        count.value = 123
        require(api.advance(cpu.handle, 1, ctypes.byref(count)) != 0, 'IRQ guard was bypassed after a slice')
        require(count.value == 0 and cpu.pc() == 2, 'IRQ guard changed count or PC')
        require('enabled peripheral/external interrupt source is not modeled' in cpu.error_text(),
                'IRQ guard error changed')
    finally:
        cpu.close()
    print('PASS zero, invalid-pointer, loop, exact-budget and sticky-error contracts')


def check_rejections(api):
    checked = 0
    for label, words, _, reason in limits.programs():
        if reason == 'instruction limit exceeded':
            continue
        cpu = native.CpuInstance(api, words, 0, 0, 0)
        try:
            count = ctypes.c_uint(123)
            status = api.advance(cpu.handle, 10000, ctypes.byref(count))
            require(status != 0 and reason in cpu.error_text(),
                    f'{label}: sliced execution bypassed rejection: {cpu.error_text()}')
            error = cpu.error_text()
            count.value = 123
            require(api.advance(cpu.handle, 1, ctypes.byref(count)) != 0, f'{label}: error was not sticky')
            require(count.value == 0 and cpu.error_text() == error, f'{label}: error state changed')
            checked += 1
        finally:
            cpu.close()
    print(f'PASS sliced rejection cases: {checked}')


def main():
    if len(sys.argv) != 2:
        raise SystemExit('usage: test_ct1748_c_advance.py LIBRARY')
    with native.loaded_executor(Path(sys.argv[1])) as api:
        check_budget_contract(api)
        check_rejections(api)
        check_references(api)


if __name__ == '__main__':
    main()
