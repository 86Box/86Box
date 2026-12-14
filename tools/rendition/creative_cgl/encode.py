# SPDX-License-Identifier: GPL-2.0-or-later
"""Instruction encoding for the Vérité assembler dialect used by UCDE0920."""

import re
from collections.abc import Callable, Sequence


class Register(int):
    """Distinguish a register alias from an integer expression."""


_REGISTERS = {
    "zero": 0, "zer1": 1, "if0_5": 2, "msb": 3,
    "b0msk": 4, "b1msk": 5, "b2msk": 6, "b3msk": 7,
    "h0msk": 8, "h1msk": 9, "b0b2msk": 10, "b1b3msk": 11,
    "zer2": 12, "minus1": 13, "zer3": 14, "if1_0": 15, "allfs": 16,
    "bit25": 19, "swfifo": 32, "fifo": 33, "seed": 34, "seg": 35, "scale": 36,
    "flag": 37, "clip": 38, "timer": 39, "drawctl": 40,
    "at": 250, "at2": 251, "ra": 254,
}
_BANKS = {"a": (128, 32), "q": (160, 32), "r": (192, 32), "s": (224, 16), "t": (240, 10)}
_REG_NAME = re.compile(r"([aqrst])([0-9]+)v?\Z")
_REG_NUMBER = re.compile(r"%(0[xX][0-9A-Fa-f]+|[0-9]+)\Z")
_OFFSET = re.compile(r"(.*)\(([^()]*)\)\Z")
_SPR = {
    "srcbase": 0, "srcmode": 1, "srcmask": 2, "stride": 3,
    "dstbase": 4, "dstmode": 5, "dstfmt": 6, "pmask": 7,
    "pattern": 8, "ipat": 10, "patmode": 12, "patoffset": 13,
    "scissorx": 14, "scissory": 15, "zbase": 16, "ditheroffst": 17,
    "fgcolor": 19, "bgcolor": 20, "fogcolor": 21, "dstcolor": 22,
    "chromacolor": 23, "chromamask": 26, "pick": 28, "alphathres": 29, "sync": 31,
    "srcstride": 0x3a,
}
_ALU = {
    "add": (0x10, 0x00), "sub": (0x11, 0x01), "andn": (0x12, 0x02),
    "subf": (0x13, 0x03), "and": (0x14, 0x04), "or": (0x15, 0x05), "xor": (0x17, 0x07),
    "mul": (0x18, 0x08), "mulsr16": (0x1a, 0x0a), "mulsr24": (0x1b, 0x0b),
    "rotr": (0x54, 0x44), "sl": (0x55, 0x45), "asr": (0x56, 0x46),
    "sr": (0x57, 0x47), "slt": (0x58, 0x48), "sltu": (0x59, 0x49),
    "seq": (0x5a, 0x4a), "min": (0x5c, 0x4c), "max": (0x5d, 0x4d),
}
_FIXED_IMMEDIATE = {"addi": 0x00, "subi": 0x01, "addif": 0x40, "subif": 0x41,
                    "sri": 0x47, "addsl8": 0x4b}
_VECTOR = {"addv": 0x20, "subv": 0x21, "andv": 0x24, "orv": 0x25, "addvs": 0x30, "andvs": 0x34}
_BRANCH = {"bez": 0x60, "bnez": 0x61, "bgez": 0x62, "blz": 0x63, "bgz": 0x64, "blez": 0x65}
_LOAD = {"lb": (0x70, 1), "lh": (0x71, 2), "lw": (0x72, 4), "lv": (0x74, 8), "lvra": (0x75, 8)}
_STORE = {"sb": (0x78, 1), "sh": (0x79, 2), "sw": (0x7a, 4), "sv": (0x7c, 8)}
_DRAW = {"drawp": 0xe0, "rdrawp": 0xe1, "rdrawpxy": 0xe5, "draw1": 0xf0, "rdraw1": 0xf1,
         "rdraw2": 0xf3, "rdraw4": 0xfb}
_STEP = {"x": 0xd0, "y": 0xd0, "xy": 0xd0, "q": 0xd1, "rv": 0xd2, "v": 0xd2, "z": 0xd6, "cnt": 0xd7}
_STEP_VECTOR = {"xy": 0xd8, "gb": 0xdd, "za": 0xde, "cnt": 0xdf}


def builtin_register(name: str) -> Register | None:
    """Resolve named, banked and percent-prefixed architectural registers."""
    name = name.lower()
    if name in _REGISTERS:
        return Register(_REGISTERS[name])
    if name.endswith("v") and name[:-1] in _REGISTERS:
        return Register(_REGISTERS[name[:-1]])
    match = _REG_NAME.fullmatch(name)
    if match:
        base, length = _BANKS[match[1]]
        index = int(match[2], 10)
        if index < length:
            return Register(base + index)
    match = _REG_NUMBER.fullmatch(name)
    if match:
        index = int(match[1], 16 if match[1].startswith("0x") else 10)
        if index <= 255:
            return Register(index)
    return None


def _field(value: int, width: int, label: str, signed: bool = False) -> int:
    lower = -(1 << (width - 1)) if signed else 0
    upper = 1 << (width - int(signed))
    if not lower <= value < upper:
        raise ValueError(f"{label} {value} does not fit {width} bits")
    return value & ((1 << width) - 1)


def _word(opcode: int, destination: int, source_a: int, source_b: int) -> int:
    return (opcode << 24) | (destination << 16) | (source_a << 8) | source_b


def encode(mnemonic: str, operands: Sequence[str], pc: int, resolve: Callable[[str], int]) -> int:
    """Assemble one source instruction with resolved operands and relocations."""
    op = mnemonic.lower()
    terms = [term.strip() for term in operands]

    def require(*counts):
        if len(terms) not in counts:
            raise ValueError(f"{op} expects {' or '.join(map(str, counts))} operands")

    def register(term):
        value = resolve(term)
        if not isinstance(value, Register):
            raise ValueError(f"{term} is not a register")
        return _field(value, 8, "register")

    def displacement(term, scale):
        match = _OFFSET.fullmatch(term)
        if not match:
            raise ValueError(f"expected byte displacement and base register, got {term}")
        offset = resolve(match[1]) if match[1].strip() else 0
        if offset % scale:
            raise ValueError(f"misaligned byte displacement {offset} for {op}")
        return _field(offset // scale, 8, "displacement"), register(match[2])

    def three():
        require(2, 3)
        return (terms[0], terms[0], terms[1]) if len(terms) == 2 else tuple(terms)

    if op == "nop":
        require(0)
        return 0
    if op == "getpc":
        require(1)
        return _word(0x6b, register(terms[0]), 0, 0)
    if op == "ret":
        require(0)
        return _word(0x6f, 0, 0, 254)
    if op in {"call", "jmpr"}:
        require(1)
        offset, base = displacement(terms[0], 1)
        if offset:
            raise ValueError(f"{op} requires a register without a displacement")
        return _word(0x6f, 254 if op == "call" else 0, 0, base)
    if op in _BRANCH or op == "b":
        require(1 if op == "b" else 2)
        offset = resolve(terms[-1]) - (pc + 4)
        if offset & 3:
            raise ValueError(f"misaligned branch target {terms[-1]}")
        return ((_BRANCH.get(op, 0x60) << 24) | (_field(offset // 4, 16, "branch offset", True) << 8) |
                (0 if op == "b" else register(terms[0])))
    if op in {"jmp", "rjmp"}:
        require(1)
        value = resolve(terms[0]) - (pc + 4 if op == "rjmp" else 0)
        if value & 3:
            raise ValueError(f"misaligned jump target {terms[0]}")
        return (0x68 if op == "rjmp" else 0x6c) << 24 | _field(value // 4, 24, "jump target", op == "rjmp")
    if op in _LOAD:
        require(2)
        opcode, scale = _LOAD[op]
        offset, base = displacement(terms[1], scale)
        return _word(opcode, register(terms[0]), offset, base)
    if op in _STORE:
        require(2)
        opcode, scale = _STORE[op]
        offset, base = displacement(terms[0], scale)
        return _word(opcode, offset, register(terms[1]), base)
    if op == "pre":
        require(1)
        offset, base = displacement(terms[0], 8)
        return _word(0x73, 0, offset, base)
    if op in {"li", "lui", "llo", "lhi", "mov", "movv", "movvs"}:
        require(2)
        destination = register(terms[0])
        value = resolve(terms[1])
        if op == "movv":
            return _word(0x20, destination, register(terms[1]), 0)
        if op == "movvs":
            return _word(0x30, destination, 0, register(terms[1]))
        if op == "mov" and isinstance(value, Register):
            return _word(0x10, destination, register(terms[1]), 0)
        if op == "llo":
            value &= 0xffff
        if op == "lhi":
            value = (value >> 16) & 0xffff
        opcode = 0x77 if op in {"lui", "lhi"} else 0x76
        return (opcode << 24) | (destination << 16) | _field(value, 16, "immediate")
    if op in {"addhblh", "addlo8"}:
        require(2)
        destination = register(terms[0])
        value = resolve(terms[1])
        return _word(0x4b if op == "addhblh" else 0x00, destination, destination,
                     (value >> (8 if op == "addhblh" else 0)) & 0xff)
    if op == "spr":
        require(2)
        target, value = terms
        if target.startswith("("):
            offset, target_register = displacement(target, 1)
            if offset:
                raise ValueError("spr requires a bare selector register")
            return _word(0x5f, 0, register(value), target_register)
        spr = _SPR[target.lower()] if target.lower() in _SPR else resolve(target)
        spr = _field(spr, 8, "SPR selector")
        source = resolve(value)
        if isinstance(source, Register):
            return _word(0x4f, 0, register(value), spr)
        return (0x4e << 24) | (_field(source, 16, "SPR immediate") << 8) | spr
    if op in {"step", "stepv"}:
        require(3, 4)
        selectors = _STEP if op == "step" else _STEP_VECTOR
        selector = terms[0].lower()
        if selector not in selectors:
            raise ValueError(f"unsupported {op} selector {terms[0]}")
        opcode = selectors[selector]
        destination, source_a, source_b = (terms[1], terms[1], terms[2]) if len(terms) == 3 else terms[1:]
        return _word(opcode, register(destination), register(source_a) | int(selector == "v"),
                     register(source_b))
    if op in _DRAW or op in _VECTOR:
        destination, source_a, source_b = three()
        return _word((_DRAW if op in _DRAW else _VECTOR)[op], register(destination),
                     register(source_a), register(source_b))
    if op == "abs":
        require(2)
        return _word(0x52, register(terms[0]), 0, register(terms[1]))
    if op == "seed":
        require(1)
        return _word(0xd1, 0, register(terms[0]), 1)  # Legacy step q pseudo-instruction.
    if op in _ALU or op in _FIXED_IMMEDIATE:
        destination, source_a, source_b = three()
        value = resolve(source_b)
        if op == "subf" and isinstance(value, Register):
            return _word(0x11, register(destination), register(source_b), register(source_a))
        if op in _ALU and isinstance(value, Register):
            return _word(_ALU[op][0], register(destination), register(source_a), register(source_b))
        opcode = _ALU[op][1] if op in _ALU else _FIXED_IMMEDIATE[op]
        return _word(opcode, register(destination), register(source_a), _field(value, 8, "immediate"))
    raise ValueError(f"unsupported Vérité instruction {mnemonic}")
