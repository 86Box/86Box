#!/usr/bin/env python3
"""Build the CRT-free MME probe and put it on a FAT12 data disk.

Requires GCC/binutils with the i386pe target, and a 1.44 MB FAT12 template.
The template supplies the BPB only; its files and boot program are not copied.
Run DSPWIN.EXE inside an already booted, isolated Windows 98 guest, after
injecting a known ADC tone through the emulator's automation interface.
"""
from pathlib import Path
import argparse
import os
import re
import shutil
import struct
import subprocess
import zlib

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--template', type=Path, required=True)
p.add_argument('--output', type=Path, required=True)
args = p.parse_args()
src = Path(__file__).with_name('test_sb_dsp_win32.c')
out = args.output.resolve().parent
out.mkdir(parents=True, exist_ok=True)
env = os.environ.copy()
if os.name == 'nt':
    env['PATH'] = 'C:/msys64/ucrt64/bin;C:/msys64/usr/bin;' + env['PATH']

def run(*command, capture=False):
    values = list(map(str, command))
    values[0] = shutil.which(values[0], path=env['PATH']) or values[0]
    return subprocess.run(values, cwd=out, env=env, check=True,
                          capture_output=capture, text=capture)

obj = out / 'dspwin.o'
run('gcc', '-m32', '-march=i386', '-mno-sse', '-mno-sse2', '-mno-mmx',
    '-Os', '-Wall', '-Wextra', '-Werror', '-ffreestanding',
    '-fno-builtin', '-fno-stack-protector', '-fno-asynchronous-unwind-tables',
    '-mno-stack-arg-probe', '-c', src, '-o', obj)
imports = re.findall(r'U __imp__(\w+@\d+)', run('nm', '-u', obj, capture=True).stdout)
assert imports
for library in ('kernel32', 'winmm'):
    names = [name for name in imports if name.startswith(('wave', 'midi')) == (library == 'winmm')]
    deffile = out / (library + '.def')
    deffile.write_text('LIBRARY ' + library + '.dll\nEXPORTS\n' + '\n'.join(names) + '\n')
    run('dlltool', '-m', 'i386', '-f', '--32', '-k', '-D', library + '.dll', '-d', deffile,
        '-l', out / ('lib' + library + '.a'))
exe = out / 'DSPWIN.EXE'
run('ld', '-mi386pe', '--subsystem', 'windows:4.0', '--major-os-version', '4',
    '--minor-os-version', '0', '--entry', '_entry', '-o', exe, obj,
    out / 'libkernel32.a', out / 'libwinmm.a')
template = args.template.read_bytes()
assert len(template) == 1474560 and template[510:512] == b'\x55\xaa'
bps, spc, reserved, fats, entries, sectors, media, spf = struct.unpack_from('<HBHBHHBH', template, 11)
assert bps == 512 and spc == 1 and fats == 2 and sectors == 2880 and media == 0xf0
root_sector = reserved + fats * spf
data_sector = root_sector + (entries * 32 + bps - 1) // bps
disk = bytearray(len(template))
disk[:3] = b'\xeb\x3c\x90'
disk[3:11] = b'DSPMME  '
disk[11:62] = template[11:62]
disk[62:66] = b'\xcd\x18\xeb\xfc'  # data disk: return to BIOS
disk[510:512] = b'\x55\xaa'
fat = bytearray(spf * bps)
fat[:3] = bytes((media, 255, 255))
program = exe.read_bytes()
struct.pack_into('<I', disk, 39, zlib.crc32(program))
clusters = (len(program) + bps - 1) // bps
for index in range(clusters):
    cluster = index + 2
    value = 0xfff if index == clusters - 1 else cluster + 1
    offset = cluster + cluster // 2
    if cluster & 1:
        fat[offset] = (fat[offset] & 15) | ((value & 15) << 4)
        fat[offset + 1] = value >> 4
    else:
        fat[offset] = value & 255
        fat[offset + 1] = (fat[offset + 1] & 0xf0) | (value >> 8)
for index in range(fats):
    start = (reserved + index * spf) * bps
    disk[start:start + len(fat)] = fat
directory = root_sector * bps
disk[directory:directory + 11] = b'DSPWIN  EXE'
disk[directory + 11] = 0x20
struct.pack_into('<HI', disk, directory + 26, 2, len(program))
start = data_sector * bps
disk[start:start + len(program)] = program
args.output.write_bytes(disk)
print(f'Wrote {exe} ({len(program)} bytes) and {args.output}')
