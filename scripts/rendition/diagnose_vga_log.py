#!/usr/bin/env python3
"""Explain Stage 2C post-fix VGA state logs (software diagnostics only).

Usage: python diagnose_vga_log.py 86Box.log
Never infers physical Rendition behavior from an emulated register snapshot.
"""
from __future__ import annotations
import re
import sys
from pathlib import Path

PREFIX = 'RDV2X VGA STATUS:'

def parse_lines(lines: list[str]) -> list[dict[str, str]]:
    result: list[dict[str, str]] = []
    for line in lines:
        if PREFIX not in line:
            continue
        fields = dict(re.findall(r'([a-z_]+)=([0-9a-fA-F]+)', line.split(PREFIX, 1)[1]))
        if fields:
            result.append(fields)
    return result

def diagnose(items: list[dict[str, str]]) -> list[str]:
    if not items:
        return ["No RDV2X VGA STATUS records. Check RDV2X_TRACE_LEGACY_VGA=ON,",
                "card selection, and whether the emulator wrote this log."]
    first, last = items[0], items[-1]
    result = [f"VGA status samples: {len(items)}", f"Initial: {first}", f"Latest: {last}"]
    def all_eq(key: str, val: str) -> bool:
        return all(i.get(key) == val for i in items)
    if all_eq('port_writes', '0'):
        result.append('No logged VGA port writes: verify option-ROM dispatch and legacy I/O decode.')
    if all_eq('vram_writes', '0'):
        result.append('No logged VGA VRAM writes: BIOS may not have enabled/used the legacy aperture.')
    if last.get('pci_cmd') == '00':
        result.append('PCI command is 00: I/O and memory decoding are disabled.')
    if last.get('fallback') == '1':
        result.append('Compatibility fallback active: hardware CRTCCtl requests native output, but Stage 2C preserves VGA because no native renderer exists.')
    elif last.get('display') == '0':
        result.append('Legacy VGA display disabled: inspect Mode and CRTCCtl.VideoEnable (bit 12), and verify native CRTC support.')
    if last.get('ram') == '0':
        result.append('VGA MiscOut bit1 is clear: generic 86Box planar memory access is disabled.')
    if last.get('render_blank') == '1':
        result.append('The generic SVGA renderer is still blank: check CRTC17, palette enable, and sequencer blanking.')
    if last.get('timer') == '0':
        result.append('SVGA scanout timer is disabled: investigate the timer callback/state transitions.')
    if last.get('override') == '1':
        result.append('SVGA override is enabled: native-mode handoff is suppressing legacy output.')
    if last.get('mode') == '02' and last.get('hw_vga') == '0':
        result.append('V2200 spec Table 5.14a: CRTCCtl.VideoEnable selects native video even with VGA_Mode=1.')
    if not any(x in ' '.join(result) for x in ['renderer is still blank', 'scanout timer is disabled', 'Legacy VGA display disabled', 'override is enabled']):
        result.append('VGA reports an active rendering path. Investigate option-ROM contents, framebuffer data and frame presentation.')
    result.append('Software snapshot only; an observed guest boot is still needed to establish the actual cause.')
    return result

def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print('usage: python diagnose_vga_log.py <86Box.log>', file=sys.stderr)
        return 2
    path = Path(argv[1])
    for line in diagnose(parse_lines(path.read_text(encoding='utf-8', errors='replace').splitlines())):
        print(line)
    return 0

if __name__ == '__main__':
    raise SystemExit(main(sys.argv))
