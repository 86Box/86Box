# SPDX-License-Identifier: BSD-3-Clause
"""Conformance tests for the native CT1748 ALU subset against ObservedSubset.alu.

Usage: python test_ct1748_alu.py LIBRARY [--random-count N] [--seed S] [--verbose]

LIBRARY is a shared library exposing ct1748_alu_execute() with ct1748_alu.h.
The reference module and implementation are only read, never modified. Every
vector gets independent native and reference states. A failure prints a
reproducible input in Python-literal form and exits nonzero.
"""
from __future__ import annotations

import argparse
import ctypes
import importlib.util
import random
import sys
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
REFERENCE_PATH = ROOT / "tools" / "ct1748_diagnostic_subset.py"
CODES = (0, 1, 2, 4, 6, 9, 12, 13, 14, 19, 20, 21, 26, 28, 29)
DEFAULT_RANDOM_COUNT = 60_000
DEFAULT_SEED = 0x1748A1


def load_reference():
    spec = importlib.util.spec_from_file_location("ct1748_subset_alu_ref", REFERENCE_PATH)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"cannot load reference module: {REFERENCE_PATH}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.ObservedSubset, module.Unsupported


class State(ctypes.Structure):
    _fields_ = [
        ("ccr", ctypes.c_uint16),
        ("ccr_known", ctypes.c_uint16),
        ("d", ctypes.c_uint16),
        ("bsc", ctypes.c_int),
        ("sat", ctypes.c_int),
    ]


@dataclass(frozen=True)
class Vector:
    name: str
    code: int = 0
    left: int = 0
    right: int = 0
    ccr: int = 0
    ccr_known: int = 0
    d: int = 0
    bsc: int = -1
    sat: int = 0

    def render(self) -> str:
        return (
            f"Vector(name={self.name!r}, code={self.code}, left=0x{self.left:04x}, "
            f"right=0x{self.right:04x}, ccr=0x{self.ccr:04x}, "
            f"ccr_known=0x{self.ccr_known:04x}, d=0x{self.d:04x}, "
            f"bsc={self.bsc}, sat={self.sat})"
        )


def configure(lib: ctypes.CDLL) -> None:
    lib.ct1748_alu_execute.argtypes = [
        ctypes.POINTER(State), ctypes.c_uint, ctypes.c_uint16, ctypes.c_uint16,
        ctypes.POINTER(ctypes.c_uint16), ctypes.POINTER(ctypes.c_int),
    ]
    lib.ct1748_alu_execute.restype = ctypes.c_int
    lib.ct1748_alu_add_accumulator.argtypes = [
        ctypes.POINTER(State), ctypes.c_uint16, ctypes.c_uint32, ctypes.c_int,
        ctypes.POINTER(ctypes.c_uint32),
    ]
    lib.ct1748_alu_add_accumulator.restype = ctypes.c_int


def reference_step(ObservedSubset, Unsupported, vector: Vector):
    """Evaluate one vector on a fresh reference instance."""
    ref = ObservedSubset(bytes(8))
    ref.ccr = vector.ccr & 0xFFFF
    ref.ccr_known = vector.ccr_known & 0xFFFF
    ref.d = vector.d & 0xFFFF
    ref.bsc = None if vector.bsc < 0 else int(vector.bsc)
    ref.sat = bool(vector.sat)
    try:
        out = ref.alu(vector.code, vector.left & 0xFFFF, vector.right & 0xFFFF, 0)
    except Unsupported as exc:
        return ("rejected", 0, ref.ccr, ref.ccr_known, ref.d, str(exc), None)
    if out is None:
        return ("executed", 0, ref.ccr, ref.ccr_known, ref.d, None, None)
    return ("executed", 1, ref.ccr, ref.ccr_known, ref.d, None, out & 0xFFFF)


def native_step(lib: ctypes.CDLL, vector: Vector):
    state = State(vector.ccr & 0xFFFF, vector.ccr_known & 0xFFFF, vector.d & 0xFFFF, vector.bsc, vector.sat)
    result = ctypes.c_uint16(0xA5A5)
    has_result = ctypes.c_int(-1)
    returned = lib.ct1748_alu_execute(
        ctypes.byref(state), vector.code, vector.left & 0xFFFF, vector.right & 0xFFFF,
        ctypes.byref(result), ctypes.byref(has_result),
    )
    return (
        returned, state.ccr, state.ccr_known, state.d, state.bsc, state.sat,
        has_result.value, result.value if has_result.value == 1 else None,
    )


def compare(lib: ctypes.CDLL, ObservedSubset, Unsupported, vector: Vector) -> str | None:
    expected = reference_step(ObservedSubset, Unsupported, vector)
    actual = native_step(lib, vector)
    exp_status, exp_has, exp_ccr, exp_known, exp_d, exp_reason, exp_result = expected
    act_status, act_ccr, act_known, act_d, act_bsc, act_sat, act_has, act_result = actual
    expected_ok = 1 if exp_status == "executed" else 0
    differences = []
    if act_status != expected_ok:
        differences.append(f"status: got {act_status}, expected {expected_ok}")
    if act_ccr != exp_ccr:
        differences.append(f"ccr: got 0x{act_ccr:04x}, expected 0x{exp_ccr:04x}")
    if act_known != exp_known:
        differences.append(f"ccr_known: got 0x{act_known:04x}, expected 0x{exp_known:04x}")
    if act_d != exp_d:
        differences.append(f"d: got 0x{act_d:04x}, expected 0x{exp_d:04x}")
    if (act_bsc, act_sat) != (vector.bsc, vector.sat):
        differences.append(f"unchanged control fields: got bsc={act_bsc}, sat={act_sat}; expected bsc={vector.bsc}, sat={vector.sat}")
    if act_has != exp_has:
        differences.append(f"has_result: got {act_has}, expected {exp_has}")
    if exp_has == 1 and act_result != exp_result:
        differences.append(f"result: got 0x{act_result:04x}, expected 0x{exp_result:04x}")
    if expected_ok == 0 or vector.code == 0:
        if (act_ccr, act_known, act_d) != (vector.ccr & 0xFFFF, vector.ccr_known & 0xFFFF, vector.d & 0xFFFF):
            differences.append("rejection/no-result changed ccr/ccr_known/d")
        if act_has != 0:
            differences.append("rejection/no-result did not clear has_result")
    if differences:
        reason = f"; reference={exp_status}: {exp_reason}" if exp_reason else f"; reference={exp_status}"
        return vector.render() + " => " + "; ".join(differences) + reason
    return None


def deterministic_vectors():
    # Every code with known bsc values including all 0..31 and uninitialized.
    lefts = (0x0000, 0x0001, 0x7FFF, 0x8000, 0xFFFF, 0x5A5A, 0xA5A5, 0x1234)
    rights = (0x0000, 0x0001, 0x7FFF, 0x8000, 0xFFFF, 0x3C3C, 0xC3C3, 0x4321)
    ccr_values = (0x0000, 0xFFFF, 0xAC00, 0x5380, 0x2000, 0x0100, 0x0800)
    known_values = (0x0000, 0xFFFF, 0xAC00, 0x5380, 0xA580)
    for code in CODES:
        for bsc in (-1, *range(32), 32):
            for sat in (0, 1):
                for i in range(len(lefts)):
                    left = lefts[i]
                    right = rights[(i + code + (bsc if bsc >= 0 else 7)) % len(rights)]
                    yield Vector("matrix", code, left, right, ccr_values[(i + code) % len(ccr_values)],
                                 known_values[(i + bsc + 1) % len(known_values)],
                                 left ^ right ^ (bsc * 0x1111 if bsc >= 0 else 0x8888), bsc, sat)
    # Explicit signed-overflow and boundary add/sub/shift vectors, including
    # positive and negative saturation and no-saturation wrap-around.
    boundaries = (
        (2, 0x7FFF, 0x0000), (2, 0x7FFF, 0x0001), (2, 0x7FFF, 0x7FFF),
        (2, 0x8000, 0x8000), (2, 0x8000, 0x8001), (2, 0x8000, 0xFFFF),
        (2, 0xFFFF, 0x0001), (2, 0xFFFF, 0xFFFF), (2, 0x4000, 0x4000), (2, 0xC000, 0xC000),
        (4, 0x8000, 0x0000), (4, 0x8000, 0x0001), (4, 0x8000, 0x7FFF),
        (4, 0x7FFF, 0xFFFF), (4, 0x7FFF, 0x8000), (4, 0x0000, 0x0001), (4, 0xFFFF, 0xFFFF),
        (6, 0x0000, 0x7FFF), (6, 0x0000, 0x8000), (6, 0xFFFF, 0x7FFF),
        (6, 0xFFFF, 0x8000), (6, 0x0001, 0x8000), (6, 0x7FFF, 0x8000), (6, 0xFFFF, 0x0000),
        (26, 0x0000, 0xFFFF), (26, 0x0001, 0x0000), (26, 0x0080, 0xFFFF),
        (26, 0x0100, 0x0000), (26, 0x7FFF, 0x0000), (26, 0x8000, 0xFFFF), (26, 0xFFFF, 0x0000),
        (1, 0x0000, 0x0000), (1, 0x7FFF, 0x7FFF), (1, 0x8000, 0x8000), (1, 0xFFFF, 0xFFFF), (1, 0x0001, 0xFFFF),
        (1, 0x0000, 0x8000), (1, 0x8000, 0x0000), (1, 0x7FFF, 0x8000),
        (29, 0x0000, 0x0000), (29, 0x7FFF, 0x7FFF), (29, 0x8000, 0x8000), (29, 0xFFFF, 0xFFFF), (29, 0x0001, 0xFFFF),
        (29, 0x0000, 0x8000), (29, 0x8000, 0x0000), (29, 0x7FFF, 0x8000),
    )
    for code, left, right in boundaries:
        for bsc in (-1, 0, 1, 15, 16, 17, 31, 32, 63, 64, 127):
            for sat in (0, 1):
                for ccr in (0, 0xFFFF, 0xAC00, 0x2000, 0x0100):
                    yield Vector("boundary", code, left, right, ccr, 0xFFFF, 0xA55A, bsc, sat)
    # Every observed code with all sat values and a state-invariance sentinel.
    for code in (*CODES, 3, 5, 7, 8, 10, 11, 15, 16, 17, 18, 22, 23, 24, 25, 27, 30, 31, 32, 0xFFFFFFFF):
        for left, right in ((0, 0), (0x8000, 0x7FFF), (0xFFFF, 0x0001)):
            for bsc in (-2, -1, 0, 16, 31):
                for sat in (-1, 0, 1, 2):
                    yield Vector("state-invariance", code, left, right, 0x5A5A, 0xA5A5, 0x1234, bsc, sat)


def random_vectors(count: int, seed: int):
    rng = random.Random(seed)
    interesting = (0x0000, 0x0001, 0x007F, 0x0080, 0x00FF, 0x0100, 0x7FFF, 0x8000, 0x8001, 0xFFFE, 0xFFFF)
    for index in range(count):
        roll = rng.random()
        code = rng.choice(CODES) if roll < 0.82 else rng.choice((*CODES, rng.randrange(0, 64)))
        if rng.random() < 0.35:
            left = rng.choice(interesting)
        else:
            left = rng.randrange(0, 0x10000)
        if rng.random() < 0.35:
            right = rng.choice(interesting)
        else:
            right = rng.randrange(0, 0x10000)
        bsc_roll = rng.random()
        if bsc_roll < 0.18:
            bsc = -1
        elif bsc_roll < 0.75:
            bsc = rng.randrange(0, 32)
        else:
            bsc = rng.choice((32, 33, 63, 64, 65, 127, rng.randrange(-8, 0)))
        yield Vector(
            f"random[{index}]", code, left, right, rng.randrange(0, 0x10000),
            rng.choice((0, 0xFFFF, rng.randrange(0, 0x10000))), rng.randrange(0, 0x10000),
            bsc, rng.choice((0, 1)) if rng.random() < 0.9 else rng.randrange(0, 3))


def run_case(lib, ObservedSubset, Unsupported, vector: Vector, failures: list[str], verbose: bool) -> None:
    failure = compare(lib, ObservedSubset, Unsupported, vector)
    if failure:
        failures.append(failure)
        if verbose or len(failures) <= 10:
            print(f"FAIL {failure}", file=sys.stderr)
    elif verbose:
        print(f"PASS {vector.render()}")


def accumulator_cases(lib, failures):
    total = 0
    for bsc in (-1, *range(32), 32, 63, 64, 127):
        for left in (0, 1, 0x7fff, 0x8000, 0xffff):
            for right in (0, 1, 0x8000, 0x10000, 0x7fffffff, 0x80000000, 0xffff8000, 0xffffffff):
                left_signed = left - 0x10000 if left & 0x8000 else left
                right_signed = right - 0x100000000 if right & 0x80000000 else right
                shifted = (left_signed << 16) >> max(bsc, 0)
                intermediate = right_signed + shifted
                raw = intermediate >> 16
                for sat in (0, 1):
                    for feedback in (0, 1):
                        state = State(0x5a5a, 0xa5a5, 0x1234, bsc, sat)
                        before = bytes(state)
                        output = ctypes.c_uint32(0xa55aa55a)
                        status = lib.ct1748_alu_add_accumulator(ctypes.byref(state), left, right, feedback, ctypes.byref(output))
                        in_range = -0x80000000 <= intermediate <= 0x7fffffff
                        accepted = bsc >= 0 and (feedback or in_range)
                        expected = max(-0x80000000, min(0x7fffffff, intermediate)) if feedback and sat else intermediate
                        raw = intermediate >> 16
                        visible = raw & 0xffff
                        if sat and (raw < -32768 or raw > 32767):
                            visible = 0x7fff if raw > 32767 else 0x8000
                        ccr = 0x5a5a & 0x5380
                        known = 0xa5a5 & 0x5380 | 0xac00
                        if visible & 0x8000:
                            ccr |= 0x8000
                        if intermediate == 0:
                            ccr |= 0x0800
                        if right + (shifted & 0xffffffff) > 0xffffffff:
                            ccr |= 0x2000
                        if raw < -32768 or raw > 32767:
                            ccr |= 0x0600
                            known |= 0x0200
                        if (raw >> 14 ^ raw >> 15) & 1:
                            ccr |= 0x0100
                            known |= 0x0100
                        correct = status == int(accepted)
                        if accepted:
                            correct = correct and output.value == expected & 0xffffffff
                            correct = correct and (state.d, state.ccr, state.ccr_known) == (visible, ccr, known)
                            correct = correct and (state.bsc, state.sat) == (bsc, sat)
                        else:
                            correct = correct and bytes(state) == before and output.value == 0xa55aa55a
                        if not correct:
                            failures.append(f'accumulator bsc={bsc} sat={sat} feedback={feedback} left={left:04x} right={right:08x} status={status} output={output.value:08x}')
                        total += 1
    state = State(0x5a5a, 0xa5a5, 0x1234, 1, 1)
    before = bytes(state)
    output = ctypes.c_uint32(0xa55aa55a)
    if lib.ct1748_alu_add_accumulator(None, 1, 0, 1, ctypes.byref(output)) or output.value != 0xa55aa55a:
        failures.append('accumulator null state accepted or changed output')
    if lib.ct1748_alu_add_accumulator(ctypes.byref(state), 1, 0, 1, None) or bytes(state) != before:
        failures.append('accumulator null output accepted or changed state')
    return total + 2


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path, help="shared library exposing ct1748_alu_execute")
    parser.add_argument("--random-count", type=int, default=DEFAULT_RANDOM_COUNT, help="seeded random vectors (default 60000)")
    parser.add_argument("--seed", type=int, default=DEFAULT_SEED, help="deterministic random seed")
    parser.add_argument("--verbose", action="store_true", help="print every passing vector too")
    args = parser.parse_args(argv)
    if args.random_count < 0:
        parser.error("--random-count must be >= 0")
    failures: list[str] = []
    total = 0
    try:
        ObservedSubset, Unsupported = load_reference()
        if not args.library.is_file():
            raise FileNotFoundError(f"library not found: {args.library}")
        lib = ctypes.CDLL(str(args.library.resolve()))
        configure(lib)
    except Exception as exc:
        print(f"ERROR {type(exc).__name__}: {exc}", file=sys.stderr)
        return 2
    try:
        for vector in deterministic_vectors():
            total += 1
            run_case(lib, ObservedSubset, Unsupported, vector, failures, args.verbose)
        print(f"deterministic: {total} vectors attempted")
        seen = total
        for vector in random_vectors(args.random_count, args.seed):
            total += 1
            run_case(lib, ObservedSubset, Unsupported, vector, failures, args.verbose)
        print(f"random: {total - seen} vectors (seed={args.seed})")
        count = accumulator_cases(lib, failures)
        total += count
        print(f"accumulator: {count} boundary and API checks")
    except Exception as exc:
        print(f"ERROR {type(exc).__name__}: {exc}", file=sys.stderr)
        failures.append(f"fatal: {type(exc).__name__}: {exc}")
    if failures:
        print(f"FAILED: {len(failures)} of {total} vectors mismatched", file=sys.stderr)
        return 1
    print(f"PASS: {total} vectors matched ObservedSubset.alu")
    return 0


if __name__ == "__main__":
    sys.exit(main())
