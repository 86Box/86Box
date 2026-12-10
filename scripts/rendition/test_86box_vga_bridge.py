#!/usr/bin/env python3
"""RDV-EVID-059/060: regression guard for the 86Box VGA host callback path.

Tests only source integration invariants, not VGA timing or silicon fidelity.
"""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[2] / "src/video/rendition/v2x00"
src = (root / 'src/board/86box_bridge.c').read_text()
upstream = (root / '../../vid_vga.c').resolve()
svga = (root / '../../vid_svga.c').resolve()
assert upstream.exists() and svga.exists(), 'requires an 86Box source checkout'
full_vga = upstream.read_text()
raw_svga = svga.read_text()

checks = {
    'embed 86Box vga_t': re.search(r'\bvga_t\s+vga\s*;', src) is not None,
    'native renderer owns native display': 'rdv86_native_poll' in src and 'native_display_active' in src,
    'real CRTC data integrated': 'rdv_native_crtc_write(&d->native_crtc' in src,
    'native timer shuts down on close': 'timer_disable(&d->native_timer);' in src,
    'native display writes are logged': 'RDV2X NATIVE DISPLAY WRITE' in src,
    'include 86Box VGA public header': '#include <86box/vid_vga.h>' in src,
    'VGA reads routed through vga_in': 'return vga_in(port, &d->vga);' in src,
    'VGA writes routed through vga_out': 'vga_out(port, value, &d->vga);' in src,
    'SVGA callback stores board wrapper': re.search(r'NULL,\s*rdv86_vga_in,\s*rdv86_vga_out,\s*NULL,\s*NULL\)', src) is not None,
    'legacy handler registers board wrapper': re.search(r'io_sethandler\(0x03c0,\s*0x20u,\s*rdv86_vga_in,\s*NULL,\s*NULL,\s*rdv86_vga_out', src) is not None,
    'SVGA scanout timer shutdown': 'timer_disable(&d->vga.svga.timer);' in src,
    'VRAM mapping shutdown': 'mem_mapping_disable(&d->vga.svga.mapping);' in src,
    'actual vga_out implements 3D4': 'case 0x3D4:' in full_vga,
    'actual vga_out implements 3D5': 'case 0x3D5:' in full_vga,
    'actual vga_in implements 3D5': 'case 0x3D5:' in full_vga,
    'raw svga_out not handling CRTC': 'case 0x3d4:' not in raw_svga.lower(),
}
for label, ok in checks.items():
    assert ok, label
print(f'PASS: {len(checks)} VGA dispatch + device-lifecycle invariants')
