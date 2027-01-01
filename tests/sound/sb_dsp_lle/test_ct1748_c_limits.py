# SPDX-License-Identifier: BSD-3-Clause
"""Compare native executor stop conditions with the untimed reference model."""
import ctypes
import json
from pathlib import Path
import sys

import test_ct1748_c_core as native
import test_ct1748_diagnostic_subset as reference

FIXTURES = Path(__file__).resolve().parent / "fixtures"


def programs():
    fixture = json.loads((FIXTURES / "ct3990-csp-multiplier-reference.json").read_text(encoding="utf-8"))
    case = next(group for group in fixture["groups"] if group["name"] == "multiply")["cases"][0]
    base = [int(word, 16) for word in case["words"]]
    short = base.copy()
    short[short.index(0x74a90000) - 1] = 0x742b0000
    bad_control = base.copy()
    position = next(i for i, word in enumerate(bad_control) if word >> 16 == 0x6821)
    bad_control[position] ^= 0x400
    missing_bsc = base.copy()
    missing_bsc[missing_bsc.index(0x63020000)] = 0x04000000
    product_fields = []
    for instruction in (0x74a80000, 0x70a90000, 0x74a90001):
        words = base.copy()
        words[words.index(0x63020000) - 1] = 0x742b001f
        words[words.index(0x74a90000)] = instruction
        product_fields.append((f"unmeasured BSC product fields {instruction:08x}",
                               words, 10000, "unmeasured BSC product-transfer fields"))
    return [
        ("extended transfer", [0x63900000], 100, "extended transfer fields"),
        ("RTI without interrupt", [0xa8080000], 100, "RTI without a supported mailbox exchange"),
        ("uninitialized data RAM", [0x40290000], 100, "uninitialized data RAM"),
        ("shift code 1 without BSC", [0x742b0001, 0x00002001, 0x74030000], 100, "uninitialized shift control"),
        ("shift code 29 without BSC", [0x742b0001, 0x00002001, 0x743b0000], 100, "uninitialized shift control"),
        ("unknown interrupt enable fields", [0x68830000, 0x88000040], 100, "uninitialized interrupt-enable fields"),
        ("unmodeled periodic source", [0x688e10ff, 0x68830000, 0x88000080], 100, "enabled peripheral/external interrupt source is not modeled"),
        ("short multiplier pipeline", short, 10000, "pipeline separation"),
        ("unmeasured multiplier control", bad_control, 10000, "unmeasured multiplier control"),
        ("product without initialized BSC", missing_bsc, 10000, "uninitialized shift control"),
        ("zero instruction budget", [0x88000000], 0, "instruction limit exceeded"),
        ("two-step loop needs three checks", [0x04000000, 0x88000000], 2, "instruction limit exceeded"),
    ] + product_fields


def check_case(api, label, words, limit, reason):
    py = reference.subset.ObservedSubset(reference.packet(words))
    try:
        py.run(limit)
    except reference.subset.Unsupported as error:
        if reason not in str(error):
            raise AssertionError(f"{label}: unexpected Python error {error}") from error
    else:
        raise AssertionError(f"{label}: Python unexpectedly accepted the program")
    cpu = native.CpuInstance(api, words, 0, 0, 0)
    try:
        status = api.run(cpu.handle, limit)
        error = cpu.error_text()
        if status == 0 or reason not in error:
            raise AssertionError(f"{label}: C status={status}, error={error}")
        if cpu.pc() != py.pc:
            raise AssertionError(f"{label}: Python pc={py.pc:#x}, C pc={cpu.pc():#x}")
        if api.run(cpu.handle, limit) == 0 or cpu.error_text() != error:
            raise AssertionError(f"{label}: native error was not sticky")
    finally:
        cpu.close()
    print(f"PASS {label}: pc={py.pc:#x} {reason}")


def check_stable(api, words, limit):
    py = reference.subset.ObservedSubset(reference.packet(words))
    py.run(limit)
    cpu = native.CpuInstance(api, words, 0, 0, 0)
    try:
        status = api.run(cpu.handle, limit)
        if status != 0 or cpu.pc() != py.pc:
            raise AssertionError(f"stable loop: C status={status}, C pc={cpu.pc():#x}, Python pc={py.pc:#x}")
    finally:
        cpu.close()


def check_tracking_growth(api):
    for length in (31, 32, 63, 64, 127, 128, 255, 256, 1023):
        words = [0x04000000] * (length - 1) + [0x88000000]
        check_case(api, f"{length}-state loop exhausts its exact budget",
                   words, length, "instruction limit exceeded")
        check_stable(api, words, length + 1)
    saved_limit = None
    if sys.platform == "linux":
        import os
        import resource

        saved_limit = resource.getrlimit(resource.RLIMIT_AS)
        virtual_bytes = int(Path("/proc/self/statm").read_text().split()[0]) * os.sysconf("SC_PAGE_SIZE")
        soft_limit = virtual_bytes + 64 * 1024 * 1024
        if saved_limit[0] != resource.RLIM_INFINITY:
            soft_limit = min(soft_limit, saved_limit[0])
        resource.setrlimit(resource.RLIMIT_AS, (soft_limit, saved_limit[1]))
    maximum_budget = ctypes.c_uint(-1).value
    try:
        check_stable(api, [0x88000000], maximum_budget)
        check_stable(api, [0x04000000, 0x88000000], maximum_budget)
    finally:
        if saved_limit is not None:
            resource.setrlimit(resource.RLIMIT_AS, saved_limit)
    print("PASS state tracking growth and maximum-budget short loops")


def check_vector_outside_code(api):
    words = [0x688e40ff, 0x68830000, 0x88000080]
    py = reference.subset.ObservedSubset(reference.packet(words))
    py.run()
    try:
        py.host_exchange(0, 0x23)
    except reference.subset.Unsupported as error:
        if "outside uploaded code" not in str(error):
            raise AssertionError(f"unexpected Python interrupt error: {error}") from error
    else:
        raise AssertionError("Python unexpectedly accepted an out-of-bounds interrupt vector")
    cpu = native.CpuInstance(api, words, 0, 0, 0)
    try:
        if api.run(cpu.handle, 10000) != 0:
            raise AssertionError(f"native setup failed: {cpu.error_text()}")
        status = api.host_exchange(cpu.handle, 0, 0x23, 10000)
        if status == 0 or "outside uploaded code" not in cpu.error_text() or cpu.pc() != py.pc:
            raise AssertionError(f"interrupt vector: C status={status}, pc={cpu.pc():#x}, Python pc={py.pc:#x}, error={cpu.error_text()}")
    finally:
        cpu.close()
    print(f"PASS interrupt vector outside code: pc={py.pc:#x}")


def main():
    if len(sys.argv) != 2:
        raise SystemExit("usage: test_ct1748_c_limits.py LIBRARY")
    with native.loaded_executor(Path(sys.argv[1])) as api:
        for label, words, limit, reason in programs():
            check_case(api, label, words, limit, reason)
        check_stable(api, [0x88000000], 1)
        check_stable(api, [0x04000000, 0x88000000], 3)
        check_tracking_growth(api)
        check_vector_outside_code(api)
    print(f"PASS: {len(programs()) + 10} refusal cases and 13 stable loops")


if __name__ == "__main__":
    main()
