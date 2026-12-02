# Display and CRTC modules

`native_crtc.c` implements the V2200 documented native video register
front-end and six pixel-format scanout paths. `native_cursor.c` owns the
V2200 64×64 two-plane cursor, its palette and position registers. Both
modules render through existing 86Box video infrastructure, not a new
legacy VGA emulation. Provenance and limitations: see
`doc/hardware/rendition/STAGE2E_EXTENDED_NATIVE_VIDEO.md`.
