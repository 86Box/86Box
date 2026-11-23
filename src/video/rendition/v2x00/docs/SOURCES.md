# Source ledger

| ID | Primary reference | Exact scope | Limitations |
|---|---|---|---|
| SPEC | Rendition V2200 Technical Specifications 1159-001; ECN 0058; Rev B, Jan 1998 (user provided) | V2200 RISC §2, special regs §3, pixel §4, PCI §5, DMA §6, reset §12 | V2100 differences require hardware confirmation |
| REND-CSIM-1997 | `REND_DECRYPTED(3).zip` → `REND/97apr/d45554/WINSPD3D/CSIM/` | period engineering simulator, DMA/FIFO/memory/triangle material | README/source states unpublished proprietary code; **no redistribution or transplantation** |
| UC-CORPUS | user supplied `all.zip` | original V1000/V2000 `.UC` ELF32 big-endian executable images | binary presence is evidence of microcode, not hardware timing |
| V1000-OPTION-ROM | Sierra Screamin' 3D `CAN76(2).ROM` | legacy PCI VGA BIOS; only V1000 | not a V2100/2200 EPROM or RISC ROM |
| 86BOX | github.com/86Box/86Box, `master` reported 8c251c156572e66d99de867b91c74806f923bce1 at review | upstream project integration API/style | local baseline is user-supplied 86Box source ZIP, NOT that exact GitHub commit |
| PATENTS | Rendition and Micron-era patent disclosures; see `PATENTS.md` | mechanism design, block diagrams, interlocks | patent coverage is not proof of exact shipped silicon |

The delivered source archive deliberately excludes the original Rendition proprietary files, ROMs and microcode. They remain inputs to a future local test harness.

## Additional user-supplied historical reference (Stage 1B-4)

- https://verite.3d32.org/ — provided as a research reference. Attempts to fetch it through browser and container DNS failed in this session; therefore no technical statement in Stage 1B-4 is attributed to its inaccessible content. Added as pending-verification source only.
