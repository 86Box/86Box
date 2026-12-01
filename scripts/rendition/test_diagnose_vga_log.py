#!/usr/bin/env python3
"""Stage 2C post-fix host diagnostic regression (not a guest BIOS test)."""
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
from diagnose_vga_log import diagnose, parse_lines

sample = ('noise\nRDV2X VGA STATUS: io=1 window=1 display=1 misc=01 ram=0 '
          'vga_enabled=1 crtc17=00 attr=00 seq1=00 render_blank=1 override=0 '
          'timer=1 on=100 off=100 vram_writes=0 port_writes=0 pci_cmd=03 mode=02\n')
items = parse_lines(sample.splitlines())
assert len(items) == 1
assessment = '\n'.join(diagnose(items))
assert 'No logged VGA port writes' in assessment
assert 'generic SVGA renderer is still blank' in assessment
assert 'generic 86Box planar memory' in assessment
assert 'SVGA scanout timer is disabled' not in assessment
sample2 = sample.replace('render_blank=1', 'render_blank=0').replace('timer=1','timer=0')
assert 'SVGA scanout timer is disabled' in '\n'.join(diagnose(parse_lines(sample2.splitlines())))
print('PASS: RDV2X VGA diagnostic parser scenarios')

# User-reported 7 Hz -> 0 Hz signature: Mode.VGA_Mode still set but
# CRTCCtl.VideoEnable takes the physical mux native; our compatibility
# fallback must keep legacy output visible until native rendering exists.
sample3 = ('RDV2X VGA STATUS: io=1 window=1 display=1 misc=a3 ram=1 '
           'vga_enabled=1 crtc17=80 attr=20 seq1=00 render_blank=0 override=0 '
           'timer=1 on=10 off=10 vram_writes=0 port_writes=0 '
           'pci_cmd=07 mode=02 native_ctl=00001c05 hw_vga=0 fallback=1')
assessment3 = '\n'.join(diagnose(parse_lines(sample3.splitlines())))
assert 'Compatibility fallback active' in assessment3
assert 'V2200 spec Table 5.14a' in assessment3
assert 'SVGA override is enabled' not in assessment3
