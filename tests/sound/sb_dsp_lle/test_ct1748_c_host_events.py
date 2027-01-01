# SPDX-License-Identifier: BSD-3-Clause
"""Replay measured host traffic while pausing vector-4 and vector-5 handlers."""
import ctypes
import copy
import json
from pathlib import Path
import sys

import test_ct1748_c_advance as sliced
import test_ct1748_c_core as native
import test_ct1748_diagnostic_subset as reference


class DeferredReference(reference.subset.ObservedSubset):
    """Reuse reference event injection while deferring its synchronous run."""

    defer_run = False

    def run(self, limit=native.RUN_LIMIT):
        if self.defer_run:
            return 0
        return super().run(limit)

    def begin(self, operation, *args):
        self.defer_run = True
        try:
            return operation(*args)
        finally:
            self.defer_run = False


class EventCpu(native.CpuInstance):
    """Expose the fixture's synchronous protocol through bounded event slices."""

    def __init__(self, api, words, data, command, inactive_sources, schedule, stats):
        super().__init__(api, words, data, command, inactive_sources)
        self.oracle = DeferredReference(reference.packet(words), data, command, inactive_sources)
        self.schedule = schedule
        self.stats = stats
        self.calls = 0

    def active(self):
        value = ctypes.c_int(-1)
        self._require_ok(self.api.handler_active(self.handle, ctypes.byref(value)),
                         'ct1748_exec_handler_active')
        sliced.require(value.value in (0, 1), 'handler state is not boolean')
        return value.value != 0

    def compare_state(self):
        sliced.require(self.pc() == self.oracle.pc, 'event-slice PC differs from Python')
        sliced.require(self.active() == (self.oracle.return_pc is not None),
                       'event-slice handler state differs from Python')
        if self.oracle.output is not None:
            sliced.require(self.peek_output() == self.oracle.output,
                           'event-slice output differs from Python')

    def run(self):
        super().run()
        self.oracle.run()
        self.compare_state()

    def finish_handler(self):
        if not self.active():
            return
        settled = copy.deepcopy(self.oracle)
        remaining = settled.run()
        while remaining:
            budget = min(self.schedule[self.calls % len(self.schedule)], remaining)
            for _ in range(budget):
                advanced = self.oracle.step()
                sliced.require(advanced or self.oracle.return_pc is None,
                               'reference handler entered a stable branch')
            actual = sliced.advance(self.api, self, budget)
            sliced.require(actual == budget, 'event-slice completed count differs')
            self.calls += 1
            self.stats['calls'] += 1
            self.stats['instructions'] += actual
            remaining -= actual
            self.compare_state()
        sliced.require(not self.active(), 'settled event retained its return address')
        sliced.require(self.pc() == settled.pc and self.peek_output() == settled.output,
                       'sliced event did not reach the synchronous stable boundary')

    def host_exchange(self, data, command):
        self._require_ok(self.api.begin_host_exchange(self.handle, data, command),
                         'ct1748_exec_begin_host_exchange')
        self.oracle.begin(self.oracle.host_exchange, data, command)
        self.stats['exchanges'] += 1
        self.compare_state()
        self.finish_handler()

    def host_read(self):
        value = ctypes.c_uint8(0xCC)
        self._require_ok(self.api.begin_host_read(self.handle, ctypes.byref(value)),
                         'ct1748_exec_begin_host_read')
        expected = self.oracle.begin(self.oracle.host_read)
        sliced.require(value.value == expected, 'begin read did not return the old output')
        self.stats['reads'] += 1
        self.compare_state()
        self.finish_handler()
        return value.value

    def set_data(self, data):
        super().set_data(data)
        self.oracle.data = data
        self.compare_state()


def check_references(api):
    stats = dict(programs=0, instances=0, exchanges=0, reads=0, calls=0, instructions=0)
    for schedule in ((1,), (3, 1, 7, 2)):
        def factory(api, words, data, command, inactive_sources):
            stats['instances'] += 1
            return EventCpu(api, words, data, command, inactive_sources, schedule, stats)

        for filename in native.DEFAULT_FIXTURES:
            fixture = json.loads((native.FIXTURES_DIR / filename).read_text(encoding='utf-8'))
            for group in fixture['groups']:
                for case in group['cases']:
                    try:
                        native.replay_case(api, group['inactive_interrupt_source_bits'], case,
                                           cpu_factory=factory)
                    except Exception as error:
                        raise AssertionError(f"{filename}/{case['name']}/{schedule}: {error}") from error
                    stats['programs'] += 1
    sliced.require(stats['calls'] > 0, 'no event handlers were sliced')
    print('PASS sliced host traffic: ' + json.dumps(stats, sort_keys=True))


def expect_failure(api, cpu, status, reason):
    sliced.require(status != 0 and reason in cpu.error_text(),
                   f'expected {reason}: {cpu.error_text()}')
    original = cpu.error_text()
    value = ctypes.c_int(123)
    sliced.require(api.handler_active(cpu.handle, ctypes.byref(value)) != 0,
                   'handler query accepted a sticky failure')
    sliced.require(value.value == 123, 'failed handler query changed output')
    sliced.require(api.begin_host_exchange(cpu.handle, 0, 0) != 0, 'sticky exchange accepted')
    byte = ctypes.c_uint8(0xCC)
    sliced.require(api.begin_host_read(cpu.handle, ctypes.byref(byte)) != 0, 'sticky read accepted')
    sliced.require(byte.value == 0xCC and cpu.error_text() == original, 'sticky failure changed')


def check_contract(api):
    active = ctypes.c_int(123)
    value = ctypes.c_uint8(0xCC)
    sliced.require(api.handler_active(None, ctypes.byref(active)) != 0, 'NULL query accepted')
    sliced.require(active.value == 123, 'invalid query changed output')
    sliced.require(api.begin_host_exchange(None, 1, 2) != 0, 'NULL exchange accepted')
    sliced.require(api.begin_host_read(None, ctypes.byref(value)) != 0, 'NULL read accepted')
    sliced.require(value.value == 0xCC, 'invalid read changed output')
    cpu = native.CpuInstance(api, [0x88000000], 0, 0, 0)
    try:
        sliced.require(api.handler_active(cpu.handle, None) != 0, 'NULL query output accepted')
        sliced.require(api.begin_host_read(cpu.handle, None) != 0, 'NULL read output accepted')
        sliced.require(not api.error(cpu.handle) and cpu.pc() == 0, 'invalid output changed CPU')
        status = api.begin_host_read(cpu.handle, ctypes.byref(value))
        expect_failure(api, cpu, status, 'uninitialized output latch')
        sliced.require(value.value == 0xCC, 'uninitialized read changed output')
    finally:
        cpu.close()

    masked = [0x688e00ff, 0x742b0007, 0x62808088, 0x880000C0]
    cpu = native.CpuInstance(api, masked, 0, 0, 0)
    try:
        cpu.run()
        for data in (1, 2):
            cpu._require_ok(api.begin_host_exchange(cpu.handle, data, data + 1), 'masked exchange')
        cpu._require_ok(api.begin_host_read(cpu.handle, ctypes.byref(value)), 'masked read')
        sliced.require(value.value == 7 and cpu.pc() == 3, 'masked injection executed code')
        cpu._require_ok(api.handler_active(cpu.handle, ctypes.byref(active)), 'masked query')
        sliced.require(active.value == 0, 'masked pending event reported as active')
        cpu._require_ok(api.host_exchange(cpu.handle, 3, 4, 0), 'legacy masked zero-limit exchange')
        cpu._require_ok(api.host_read(cpu.handle, ctypes.byref(value), 0), 'legacy masked zero-limit read')
        sliced.require(value.value == 7, 'legacy masked read changed its old output')
    finally:
        cpu.close()

    read_failure = [0x688e80ff, 0x68830000, 0x742b0007, 0x62808088, 0x88000100, 0x63900000]
    for limit in (0, native.RUN_LIMIT):
        cpu = native.CpuInstance(api, read_failure, 0, 0, 0)
        try:
            cpu.run()
            value.value = 0xCC
            status = api.host_read(cpu.handle, ctypes.byref(value), limit)
            reason = 'instruction limit exceeded' if limit == 0 else 'extended transfer fields'
            expect_failure(api, cpu, status, reason)
            sliced.require(value.value == 0xCC, 'failed legacy read changed caller output')
        finally:
            cpu.close()
    cpu = native.CpuInstance(api, read_failure, 0, 0, 0)
    try:
        cpu.run()
        cpu._require_ok(api.begin_host_read(cpu.handle, ctypes.byref(value)), 'deferred read')
        sliced.require(value.value == 7 and cpu.pc() == 5, 'begin read executed handler code')
        cpu._require_ok(api.handler_active(cpu.handle, ctypes.byref(active)), 'paused query')
        sliced.require(active.value == 1, 'begin read did not retain its return address')
        sliced.require(sliced.advance(api, cpu, 0) == 0 and cpu.pc() == 5, 'zero slice advanced handler')
        count = ctypes.c_uint(123)
        status = api.advance(cpu.handle, 1, ctypes.byref(count))
        expect_failure(api, cpu, status, 'extended transfer fields')
        sliced.require(count.value == 0 and value.value == 7, 'deferred failure changed completed data')
    finally:
        cpu.close()

    exchange = [0x688e40ff, 0x68830000, 0x88000080]
    for operation in ('exchange', 'read'):
        cpu = native.CpuInstance(api, exchange, 0, 0, 0)
        try:
            cpu.run()
            cpu._require_ok(api.begin_host_exchange(cpu.handle, 1, 2), 'deferred exchange')
            sliced.require(cpu.pc() == 4, 'begin exchange executed handler code')
            cpu._require_ok(api.handler_active(cpu.handle, ctypes.byref(active)), 'paused exchange query')
            sliced.require(active.value == 1, 'begin exchange did not retain its return address')
            if operation == 'exchange':
                status = api.begin_host_exchange(cpu.handle, 3, 4)
            else:
                value.value = 0xCC
                status = api.begin_host_read(cpu.handle, ctypes.byref(value))
                sliced.require(value.value == 0xCC, 'nested read changed output')
            expect_failure(api, cpu, status, 'nested host ' + operation)
            sliced.require(cpu.pc() == 4, 'nested rejection changed the vector PC')
        finally:
            cpu.close()
    print('PASS deferred host-event pointer, pending, pause, old-output and sticky-error contracts')


def check_self_branch_fifo_boundary(api):
    # Synthetic software-state test using the measured FIFO and mailbox forms.
    # The self-branch has no assigned hardware duration in this evaluator.
    words = [
        0x88000200, 0x88000040, 0x88000080, 0x880000c0,
        0x88000400, 0x88000140, 0x88000180, 0x880001c0,
        0xc5636808, 0x688e40ff, 0x68830000, 0x742b0000,
        0x62808088, 0xf3600000, 0x742a1234, 0x880003c0,
        0x04001001, 0x74290000, 0x62808088, 0xa8080000,
    ]
    for extra_steps in (0, 5, 6, 9):
        oracle = reference.subset.ObservedSubset(reference.packet(words))
        cpu = native.CpuInstance(api, words, 0, 0, 0)
        try:
            oracle.run()
            cpu.run()
            sliced.require(cpu.pc() == oracle.pc == 15,
                           "self-branch did not stop at the expected PC")
            for _ in range(extra_steps):
                sliced.require(not oracle.step(), "reference left the self-branch")
                sliced.require(sliced.advance(api, cpu, 1) == 1 and cpu.pc() == 15,
                               "native self-branch did not complete exactly once")
            try:
                oracle.host_exchange(0, 0)
                python_error = ""
            except reference.subset.Unsupported as error:
                python_error = str(error)
            status = api.host_exchange(cpu.handle, 0, 0, native.RUN_LIMIT)
            if extra_steps < 6:
                reason = "FIFO pipeline separation is outside measured scope"
                sliced.require(reason in python_error and status != 0 and
                               reason in cpu.error_text(),
                               "early event bypassed the FIFO observation boundary")
            else:
                sliced.require(not python_error and status == 0,
                               "separated event failed in the diagnostic model")
                sliced.require(cpu.peek_output() == oracle.output == 0x34 and
                               cpu.pc() == oracle.pc == 15,
                               "separated event produced a different output or PC")
        finally:
            cpu.close()
    print("PASS self-branch FIFO and host-event observation boundaries")


def main():
    if len(sys.argv) != 2:
        raise SystemExit('usage: test_ct1748_c_host_events.py LIBRARY')
    with native.loaded_executor(Path(sys.argv[1])) as api:
        check_contract(api)
        check_self_branch_fifo_boundary(api)
        check_references(api)


if __name__ == '__main__':
    main()
