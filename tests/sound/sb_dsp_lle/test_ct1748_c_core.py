# SPDX-License-Identifier: BSD-3-Clause
"""Replay CT1748 physical-capture fixtures through a native executor.

Usage: python test_ct1748_c_core.py LIBRARY [FIXTURE ...]

LIBRARY is a DLL/so exposing the ct1748_exec_* C API. With no FIXTURE arguments,
the fixed CT3990 reference fixtures are read from the fixtures directory.
A FIXTURE may be a path or a filename in that directory. Each case builds its
encoded bytes using the measured input-wire permutation, checks the declared
checksum, and then replays the original words and observed host traffic through
LIBRARY. This file does not call the Python evaluator and does not modify a fixture.

Input rows are separate synthetic runs: each gets a fresh native instance with
its own data/command bytes, and the previous instance is destroyed. Their
before_run and after_run values use the raw output-latch getter, not host_read.
All other observations, including the three event reads, use host_read so that
its read side effects are exercised. Any API failure, mismatch, or malformed
fixture is counted as failed and makes the process exit nonzero.
"""
from __future__ import annotations

import argparse
import contextlib
import ctypes
import json
import os
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterator, Optional, Sequence


FIXTURE_FORMAT = "ct1748-native-diagnostics-1"
RUN_LIMIT = 10_000  # Same untimed instruction/IRQ budget as ObservedSubset.run().

# Independent measured wiring: destination bit -> source bit of an encoded byte.
WIRE_SOURCES = (5, 4, 7, 6, 1, 0, 3, 2)

HERE = Path(__file__).resolve().parent
FIXTURES_DIR = HERE / "fixtures"
DEFAULT_FIXTURES = (
    "ct3990-csp-isa-reference.json",
    "ct3990-csp-multiplier-reference.json",
    "ct3990-csp-interrupt-reference.json",
    "ct3990-csp-output-interrupt-reference.json",
    "ct3990-csp-output-multiplier-reference.json",
    "ct3990-csp-mask-order-reference.json",
    "ct3990-csp-pending-read-reference.json",
    "ct3990-csp-pending-read-rearm-reference.json",
    "ct3990-csp-pending-entry-reference.json",
    "ct3990-csp-pending-entry-control-reference.json",
    "ct3990-csp-pending-command-reference.json",
    "ct3990-csp-pending-command-rearm-reference.json",
    "ct3990-csp-command-entry-reference.json",
    "ct3990-csp-command-entry-control-reference.json",
    "ct3990-csp-accumulator-reference.json",
    "ct3990-csp-accumulator-flags-reference.json",
    "ct3990-csp-accumulator-overflow-reference.json",
    "ct3990-csp-multiplier-bsc-reference.json",
    "ct3990-csp-multiplier-pipeline-reference.json",
    "ct3990-csp-multiplier-short-flags-reference.json",
    "ct3990-csp-multiplier-retained-flags-reference.json",
    "ct3990-csp-fifo-control-reference.json",
)


class FixtureError(Exception):
    """The fixture is malformed or its declared checksum is not the encoded sum."""


class CaseFailure(Exception):
    """A native call, comparison, or observation failed for one program."""

    def __init__(self, detail: str, pc: Optional[int] = None):
        super().__init__(detail)
        self.detail = detail
        self.pc = pc


@dataclass
class FixtureResult:
    name: str
    matched: int = 0
    total: int = 0
    failed: int = 0
    failures: list[str] = field(default_factory=list)


class ExecutorAPI:
    """Typed declarations for the native executor shared-library boundary."""

    def __init__(self, library: ctypes.CDLL):
        self._library = library

        self.create = library.ct1748_exec_create
        self.create.argtypes = [
            ctypes.POINTER(ctypes.c_uint32),
            ctypes.c_size_t,
            ctypes.c_uint8,
            ctypes.c_uint8,
            ctypes.c_uint8,
        ]
        self.create.restype = ctypes.c_void_p

        self.create_encoded = library.ct1748_exec_create_encoded
        self.create_encoded.argtypes = [
            ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t, ctypes.c_uint8,
            ctypes.c_uint8, ctypes.c_uint8,
        ]
        self.create_encoded.restype = ctypes.c_void_p

        self.destroy = library.ct1748_exec_destroy
        self.destroy.argtypes = [ctypes.c_void_p]
        self.destroy.restype = None

        self.run = library.ct1748_exec_run
        self.run.argtypes = [ctypes.c_void_p, ctypes.c_uint]
        self.run.restype = ctypes.c_int

        self.advance = library.ct1748_exec_advance
        self.advance.argtypes = [
            ctypes.c_void_p, ctypes.c_uint, ctypes.POINTER(ctypes.c_uint),
        ]
        self.advance.restype = ctypes.c_int

        self.begin_host_exchange = library.ct1748_exec_begin_host_exchange
        self.begin_host_exchange.argtypes = [
            ctypes.c_void_p, ctypes.c_uint8, ctypes.c_uint8,
        ]
        self.begin_host_exchange.restype = ctypes.c_int

        self.begin_host_read = library.ct1748_exec_begin_host_read
        self.begin_host_read.argtypes = [
            ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8),
        ]
        self.begin_host_read.restype = ctypes.c_int

        self.handler_active = library.ct1748_exec_handler_active
        self.handler_active.argtypes = [
            ctypes.c_void_p, ctypes.POINTER(ctypes.c_int),
        ]
        self.handler_active.restype = ctypes.c_int

        self.host_exchange = library.ct1748_exec_host_exchange
        self.host_exchange.argtypes = [
            ctypes.c_void_p,
            ctypes.c_uint8,
            ctypes.c_uint8,
            ctypes.c_uint,
        ]
        self.host_exchange.restype = ctypes.c_int

        self.host_read = library.ct1748_exec_host_read
        self.host_read.argtypes = [
            ctypes.c_void_p,
            ctypes.POINTER(ctypes.c_uint8),
            ctypes.c_uint,
        ]
        self.host_read.restype = ctypes.c_int

        self.set_data = library.ct1748_exec_set_data
        self.set_data.argtypes = [ctypes.c_void_p, ctypes.c_uint8]
        self.set_data.restype = None

        self.error = library.ct1748_exec_error
        self.error.argtypes = [ctypes.c_void_p]
        self.error.restype = ctypes.c_char_p

        self.pc = library.ct1748_exec_pc
        self.pc.argtypes = [ctypes.c_void_p]
        self.pc.restype = ctypes.c_uint

        # Raw latch inspection must not issue a host read or service vector 5.
        self.peek_output = library.ct1748_exec_peek_output
        self.peek_output.argtypes = [
            ctypes.c_void_p,
            ctypes.POINTER(ctypes.c_uint8),
        ]
        self.peek_output.restype = ctypes.c_int


@contextlib.contextmanager
def loaded_executor(library_path: Path) -> Iterator[ExecutorAPI]:
    """Load the library, keeping its directory available for dependent DLLs."""
    resolved = library_path.resolve()
    directory_handle = None
    if os.name == "nt" and hasattr(os, "add_dll_directory"):
        directory_handle = os.add_dll_directory(str(resolved.parent))
    try:
        yield ExecutorAPI(ctypes.CDLL(str(resolved)))
    finally:
        if directory_handle is not None:
            directory_handle.close()


def unwire(value: int) -> int:
    """Undo the measured byte wiring to recover the encoded program byte."""
    return sum(((value >> source) & 1) << dest
               for dest, source in enumerate(WIRE_SOURCES))


def parse_and_check_words(case_name: str, case: dict) -> list[int]:
    """Parse original instruction words and validate the independently encoded sum."""
    words: list[int] = []
    for index, text in enumerate(case["words"]):
        try:
            word = int(text, 16)
        except (TypeError, ValueError) as error:
            raise FixtureError(
                f"case {case_name!r}: words[{index}] is not hexadecimal: {text!r}"
            ) from error
        if not 0 <= word <= 0xFFFFFFFF:
            raise FixtureError(
                f"case {case_name!r}: words[{index}] is outside uint32: {text!r}"
            )
        words.append(word)

    encoded = bytes(
        unwire(byte)
        for word in words
        for byte in word.to_bytes(4, "little")
    )
    computed = sum(encoded) & 0xFFFF
    declared = case.get("encoded_checksum")
    if computed != declared:
        raise FixtureError(
            f"case {case_name!r}: encoded checksum mismatch: "
            f"words encode to 0x{computed:04x}, fixture declares {declared!r}"
        )
    return words


class CpuInstance:
    """Own one native executor instance, including its input words array."""

    def __init__(self, api: ExecutorAPI, words: Sequence[int], data: int,
                 command: int, inactive_sources: int):
        self.api = api
        self.words_array = (ctypes.c_uint32 * len(words))(*words)
        self.handle = api.create(
            self.words_array, len(words), data, command, inactive_sources
        )
        if not self.handle:
            raise CaseFailure("ct1748_exec_create returned NULL", None)

    def error_text(self) -> str:
        raw = self.api.error(self.handle)
        if not raw:
            return "(no error text)"
        text = raw.decode("utf-8", "replace") if isinstance(raw, bytes) else str(raw)
        return " ".join(text.split()) or "(empty error text)"

    def _require_ok(self, status: int, call: str) -> None:
        if status != 0:
            raise CaseFailure(
                f"{call} returned {status}: {self.error_text()}", self.pc()
            )

    def run(self) -> None:
        self._require_ok(self.api.run(self.handle, RUN_LIMIT),
                         f"ct1748_exec_run(limit={RUN_LIMIT})")

    def host_exchange(self, data: int, command: int) -> None:
        status = self.api.host_exchange(self.handle, data, command, RUN_LIMIT)
        self._require_ok(
            status,
            f"ct1748_exec_host_exchange(data={data}, command={command}, " +
            f"limit={RUN_LIMIT})",
        )

    def host_read(self) -> int:
        value = ctypes.c_uint8()
        status = self.api.host_read(self.handle, ctypes.byref(value), RUN_LIMIT)
        self._require_ok(status, f"ct1748_exec_host_read(limit={RUN_LIMIT})")
        return value.value

    def peek_output(self) -> int:
        value = ctypes.c_uint8()
        status = self.api.peek_output(self.handle, ctypes.byref(value))
        if status != 0:
            raise CaseFailure(
                f"ct1748_exec_peek_output returned {status} " +
                f"(uninitialized output latch): {self.error_text()}",
                self.pc(),
            )
        return value.value

    def set_data(self, data: int) -> None:
        self.api.set_data(self.handle, data)

    def pc(self) -> int:
        return int(self.api.pc(self.handle))

    def close(self) -> None:
        if self.handle is not None:
            self.api.destroy(self.handle)
            self.handle = None
            self.words_array = None


def expect_equal(cpu: CpuInstance, field_name: str, actual: int, expected: int) -> None:
    if actual != expected:
        raise CaseFailure(
            f"{field_name}: actual 0x{actual:02x}, expected 0x{expected:02x}",
            cpu.pc(),
        )


def replay_case(api: ExecutorAPI, inactive_sources: int, case: dict,
                *, cpu_factory=CpuInstance) -> None:
    """Mirror compare_cases for one case, including its instance replacement rules."""
    name = case["name"]
    observed = case["observed"]
    words = parse_and_check_words(name, case)
    if observed["name"] != name:
        raise CaseFailure(
            f"program/observation name mismatch: observed {observed['name']!r}",
            None,
        )

    cpu: Optional[CpuInstance] = None
    try:
        cpu = cpu_factory(api, words, 0, 0, inactive_sources)
        cpu.run()
        cpu.peek_output()  # Must be initialized before any initial host read.

        for index, expected in enumerate(observed["reads"]):
            actual = cpu.host_read()
            expect_equal(cpu, f"reads[{index}]", actual, expected)

        # Each input row is a new instance, not a continuation of the old one.
        # Peek only: host_read here would wrongly consume a vector-5 event.
        for index, row in enumerate(observed.get("inputs", [])):
            actual = cpu.peek_output()
            expect_equal(cpu, f"inputs[{index}].before_run", actual, row["before_run"])
            replacement = cpu_factory(
                api, words, row["data"], row["command"], inactive_sources
            )
            old, cpu = cpu, replacement
            old.close()
            cpu.run()
            actual = cpu.peek_output()
            expect_equal(cpu, f"inputs[{index}].after_run", actual, row["after_run"])

        for index, row in enumerate(observed.get("commands", [])):
            cpu.host_exchange(row["data"], row["command"])
            actual = cpu.host_read()
            expect_equal(cpu, f"commands[{index}].reply", actual, row["reply"])

        # Data-only write, run, read; then the command write and its read effects.
        for index, row in enumerate(observed.get("events", [])):
            prefix = f"events[{index}]"
            cpu.set_data(row["data"])
            cpu.run()
            actual = cpu.host_read()
            expect_equal(cpu, f"{prefix}.after_data_write", actual, row["after_data_write"])
            cpu.host_exchange(row["data"], row["same_command"])
            actual = cpu.host_read()
            expect_equal(cpu, f"{prefix}.after_command_write", actual, row["after_command_write"])
            cpu.run()
            actual = cpu.host_read()
            expect_equal(cpu, f"{prefix}.reread", actual, row["reread"])

        for index, row in enumerate(observed.get("host_sequence", [])):
            if row["kind"] == "exchange":
                cpu.host_exchange(row["data"], row["command"])
            elif row["kind"] == "read":
                expect_equal(cpu, f"host_sequence[{index}].value", cpu.host_read(), row["value"])
            else:
                raise FixtureError("unsupported host sequence operation")
    finally:
        if cpu is not None:
            cpu.close()


def describe_failure(fixture: str, group: str, case: str, detail: str,
                     pc: Optional[int]) -> str:
    location = f"pc=0x{pc:04x}" if pc is not None else "pc=unavailable"
    return f"fixture={fixture!r} group={group!r} case={case!r} {location}: {detail}"


def replay_fixture(api: ExecutorAPI, path: Path) -> FixtureResult:
    """Validate and replay every case in a CT1748 reference fixture."""
    fixture = json.loads(path.read_text(encoding="utf-8"))
    if fixture.get("format") != FIXTURE_FORMAT:
        raise FixtureError(f"unsupported fixture format: {fixture.get('format')!r}")

    result = FixtureResult(name=path.name)
    for group in fixture["groups"]:
        group_name = str(group.get("name", "<unnamed group>"))
        inactive_sources = group["inactive_interrupt_source_bits"]
        for case in group["cases"]:
            result.total += 1
            case_name = str(case.get("name", "<unnamed case>"))
            try:
                replay_case(api, inactive_sources, case)
            except CaseFailure as error:
                result.failed += 1
                result.failures.append(describe_failure(
                    path.name, group_name, case_name, error.detail, error.pc
                ))
            except FixtureError as error:
                # Invalid instruction words or checksum: no native call was made.
                result.failed += 1
                result.failures.append(describe_failure(
                    path.name, group_name, case_name, str(error), None
                ))
            except Exception as error:
                # Invalid observation fields or an unexpected ctypes conversion
                # failure belong to this case; keep reporting the remaining cases.
                result.failed += 1
                detail = f"{type(error).__name__}: {error}"
                result.failures.append(describe_failure(
                    path.name, group_name, case_name, detail, None
                ))
            else:
                result.matched += 1
    return result


def resolve_fixture(argument: str) -> Optional[Path]:
    """Resolve a fixture path or a filename relative to the fixtures directory."""
    supplied = Path(argument)
    for candidate in (supplied, FIXTURES_DIR / supplied):
        if candidate.is_file():
            return candidate.resolve()
    return None


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("library", type=Path, help="path to the native executor DLL/so")
    parser.add_argument("fixtures", nargs="*",
                        help="fixture path/filename; default: the fixed CT3990 references")
    args = parser.parse_args(argv)

    library = args.library
    if not library.is_file():
        parser.error(f"native executor not found: {library}")
    if args.fixtures:
        fixtures = []
        for argument in args.fixtures:
            path = resolve_fixture(argument)
            if path is None:
                parser.error(f"fixture not found: {argument}")
            fixtures.append(path)
    else:
        fixtures = [FIXTURES_DIR / name for name in DEFAULT_FIXTURES]
        for path in fixtures:
            if not path.is_file():
                parser.error(f"default fixture not found: {path}")

    results: list[FixtureResult] = []
    try:
        with loaded_executor(library) as api:
            for path in fixtures:
                try:
                    results.append(replay_fixture(api, path))
                except Exception as error:
                    # A fixture-level failure cannot be assigned to a replayable case.
                    detail = f"{type(error).__name__}: {error}"
                    results.append(FixtureResult(
                        name=path.name,
                        matched=0,
                        total=1,
                        failed=1,
                        failures=[describe_failure(
                            path.name, "<fixture>", "<fixture>", detail, None
                        )],
                    ))
    except (OSError, AttributeError) as error:
        print(f"ERROR: cannot load native executor {library}: {error}", file=sys.stderr)
        return 2

    for result in results:
        for failure in result.failures:
            print(f"FAIL {failure}")
    matched = sum(result.matched for result in results)
    total = sum(result.total for result in results)
    failed = sum(result.failed for result in results)
    for result in results:
        print(f"{result.name}: matched={result.matched} total={result.total} "
              f"failed={result.failed}")
    print(f"TOTAL: matched={matched} total={total} failed={failed}")
    return 0 if total > 0 and failed == 0 and matched == total else 1


if __name__ == "__main__":
    sys.exit(main())
