"""Exercise the original monitor without redistributing Rendition's code."""
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
from zipfile import ZipFile


archive, executable, decoder_file = map(Path, sys.argv[1:])
with ZipFile(archive) as source:
    registers = source.read("CENTRAL/V2KREGS.H").decode("ascii", "replace")
    opcodes = source.read("CENTRAL/V2KRISC.H").decode("ascii", "replace")
    monitor = source.read("CENTRAL/CSRISC.H").decode("ascii", "replace")


def definitions(header, expression):
    return {
        name: int(value, 0)
        for name, value in re.findall(
            rf"^#define\s+({expression})\s+(0x[0-9a-fA-F]+|[0-9]+)\b",
            header,
            re.MULTILINE,
        )
    }


lookup = {
    name: int(op, 16)
    for op, name in re.findall(
        r'\[0x([0-9a-fA-F]+)\]\s*=\s*\{"(\w+)"',
        decoder_file.read_text(encoding="utf-8"),
    )
}
codes = definitions(opcodes, r"\w+_OP")
assert len(codes) == 16, codes
aliases = {"ADDIFI": "addif"}
for macro, expected in codes.items():
    name = macro.removesuffix("_OP")
    assert lookup[aliases.get(name, name.lower())] == expected, macro
assert definitions(opcodes, "RISC_(?:FLAG|SP|IRA|RA|FP)") == {
    "RISC_FLAG": 37, "RISC_SP": 252, "RISC_IRA": 253, "RISC_RA": 254, "RISC_FP": 255
}
assert definitions(registers, "ICACHESIZE|ICACHELINESIZE|HOLDRISC|STEPRISC|STATEINDEX_IR|"
                              "STATEINDEX_PC|STATEINDEX_S1") == {
    "ICACHESIZE": 2048, "ICACHELINESIZE": 32, "HOLDRISC": 2, "STEPRISC": 4,
    "STATEINDEX_IR": 128, "STATEINDEX_PC": 129, "STATEINDEX_S1": 130,
}
print("16 Rendition opcode definitions, five register assignments and cache geometry agree",
      flush=True)
words = [
    int(word, 16)
    for word in re.findall(r"0x([0-9a-fA-F]{8})L\b", monitor.split("csrisc[]", 1)[1])
]
assert len(words) == 30, len(words)
for index, expected in {9: 15, 11: 15, 13: 22, 20: 0, 23: 22, 28: 0}.items():
    offset = (words[index] >> 8) & 0xffff
    offset = offset - 65536 if offset & 0x8000 else offset
    assert index + 1 + offset == expected, index
with tempfile.TemporaryDirectory() as directory:
    fixture = Path(directory) / "csrisc.be32"
    fixture.write_bytes(struct.pack(">30I", *words))
    subprocess.run([str(executable), str(fixture)], check=True)
