# PC-98 implementation references

The PC-98 devices use the 86Box CPU, bus, interrupt, DMA and timer
interfaces. Several interfaces also draw on other emulator projects.

* The character generator uses the ROM layout and address permutation
  from [MAME's PC-98 driver](https://github.com/mamedev/mame/blob/master/src/mame/nec/pc9801.cpp).
* The original text palette code followed NP2/W's `pal_maketext` and
  `degpal1`. The D88 loader recognises NP2 media extensions including
  `2HD+1`. The [sound boards](specifications/pc98-additional-sound.md)
  and [window accelerators](specifications/pc98-window-accelerators.md)
  document further NP2kai, Neetan and Neko Project 21/W references.
* [Aaron Giles's ymfm](https://github.com/aaronsgiles/ymfm) and libchdr
  were already part of the 86Box codebase used for the PC-98 work.

## Historical source comparison

The [comparison report](https://github.com/86Box/86Box/blob/96ff8ee6d28b26d73a42b07a3ec9b9b409fcbb4a/doc/specifications/pc98-provenance-audit.md),
[comparison script](https://github.com/86Box/86Box/blob/96ff8ee6d28b26d73a42b07a3ec9b9b409fcbb4a/tools/pc98_provenance_audit.py)
and [file hashes and results](https://github.com/86Box/86Box/blob/96ff8ee6d28b26d73a42b07a3ec9b9b409fcbb4a/doc/specifications/pc98-provenance-evidence.json)
cover the original PC-98 import and a working tree based on `630518a54`
with local edits. The comparison used [NP2kai](https://github.com/AZO234/NP2kai/tree/5939e0c6d5985c4c08fc70f289a83290e5d3e6f7)
and an [unofficial NP21/W mirror](https://github.com/roytam1/np21w/tree/e77b1a47962f89c6a8a7ddcc1b5e421f9ba4418a).
The results apply only to those snapshots. File and token comparisons
alone cannot establish the origin of every routine.
