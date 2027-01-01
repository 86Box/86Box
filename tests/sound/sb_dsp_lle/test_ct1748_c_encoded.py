# SPDX-License-Identifier: BSD-3-Clause
"""Check raw program RAM decoding and replay captured host traffic."""
import ctypes
import json
from pathlib import Path
import sys

import test_ct1748_c_core as native
import test_ct1748_c_limits as limits


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def encode(words):
    return bytes(native.unwire(byte) for word in words
                 for byte in word.to_bytes(4, "little"))


class EncodedCpu(native.CpuInstance):
    """Create from unaligned temporary input and immediately overwrite that input."""

    def __init__(self, api, words, data, command, inactive_sources):
        self.api = api
        self.words_array = None
        raw = encode(words)
        storage = (ctypes.c_uint8 * (len(raw) + 3))()
        offset = (1 - ctypes.addressof(storage)) % 4
        pointer = ctypes.cast(ctypes.byref(storage, offset),
                              ctypes.POINTER(ctypes.c_uint8))
        ctypes.memmove(pointer, raw, len(raw))
        self.handle = api.create_encoded(pointer, len(raw), data, command, inactive_sources)
        ctypes.memset(storage, 0x5A, ctypes.sizeof(storage))
        if not self.handle:
            raise native.CaseFailure("ct1748_exec_create_encoded returned NULL", None)


def check_lengths(api):
    sample = (ctypes.c_uint8 * 4)(0, 0, 0, 0)
    largest = ctypes.c_size_t(-1).value
    for length in (0, 1, 2, 3, 5, 7, 2047, 2049, 2052, largest):
        handle = api.create_encoded(sample, length, 0, 0, 0)
        if handle:
            api.destroy(handle)
            raise AssertionError(f"invalid byte length accepted: {length}")
    for length in (0, 4, 2048):
        require(not api.create_encoded(None, length, 0, 0, 0),
                f"NULL code accepted: bytes={length}")
    for count in (1, 2, 511, 512):
        target = count - 1
        words = [0x04000000] * count
        words[0] = 0x88000000 | (target << 6)
        words[target] = 0x88000000 | (target << 6)
        cpu = EncodedCpu(api, words, 0, 0, 0)
        try:
            cpu.run()
            require(cpu.pc() == target, f"RAM length boundary lost code: {count} words")
        finally:
            cpu.close()
    cpu = native.CpuInstance(api, [0x88000000] * 513, 0, 0, 0)
    try:
        cpu.run()
        require(cpu.pc() == 0, "decoded-word constructor contract changed")
    finally:
        cpu.close()
    print("PASS encoded input: NULL, invalid lengths, 4/8/2044/2048 bytes and private copy")


def check_byte_wiring(api):
    for value in range(256):
        decoded = native.unwire(value)
        require(native.unwire(decoded) == value, "reference wiring is not self-inverse")
        immediate = decoded | (decoded << 8)
        for high in (False, True):
            words = [0xC5636808, 0x688E00FF, 0xEB620000, 0x742B0000 | immediate]
            if high:
                words += [0x04002001, 0x04350000]
            words += [0x62808088]
            words += [0x88000000 | (len(words) << 6)]
            require(encode(words)[12:14] == bytes((value, value)),
                    "reference immediate bytes do not cover the requested encoded value")
            cpu = EncodedCpu(api, words, 0, 0, 0)
            try:
                cpu.run()
                require(cpu.peek_output() == decoded,
                        f"encoded byte {value:02x}, high={high}: output mismatch")
                require(cpu.host_read() == decoded, "encoded output read changed")
            finally:
                cpu.close()
    print("PASS all 256 encoded byte values in low/high immediate output paths")


def check_rejections(api):
    cases = limits.programs()
    for label, words, budget, reason in cases:
        cpu = EncodedCpu(api, words, 0, 0, 0)
        original = native.CpuInstance(api, words, 0, 0, 0)
        try:
            status = api.run(cpu.handle, budget)
            expected = api.run(original.handle, budget)
            require(status != 0 and status == expected, f"{label}: rejection status changed")
            require(cpu.pc() == original.pc() and cpu.error_text() == original.error_text(),
                    f"{label}: rejection location or diagnostic changed")
            require(reason in cpu.error_text(), f"{label}: expected diagnostic is missing")
        finally:
            cpu.close()
            original.close()
    print(f"PASS encoded rejection equivalence: {len(cases)} cases")


def check_references(api):
    stats = dict(programs=0, instances=0)

    def factory(api, words, data, command, inactive_sources):
        stats["instances"] += 1
        return EncodedCpu(api, words, data, command, inactive_sources)

    for filename in native.DEFAULT_FIXTURES:
        fixture = json.loads((native.FIXTURES_DIR / filename).read_text(encoding="utf-8"))
        for group in fixture["groups"]:
            for case in group["cases"]:
                try:
                    native.replay_case(api, group["inactive_interrupt_source_bits"], case,
                                       cpu_factory=factory)
                except Exception as error:
                    raise AssertionError(f'{filename}/{case["name"]}: {error}') from error
                stats["programs"] += 1
    require(stats["programs"] > 0, "no reference programs were checked")
    print("PASS encoded host traffic: " + json.dumps(stats, sort_keys=True))


def main():
    if len(sys.argv) != 2:
        raise SystemExit("usage: test_ct1748_c_encoded.py LIBRARY")
    with native.loaded_executor(Path(sys.argv[1])) as api:
        check_lengths(api)
        check_byte_wiring(api)
        check_rejections(api)
        check_references(api)


if __name__ == "__main__":
    main()
