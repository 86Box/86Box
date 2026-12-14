# Source ledger

| ID | Primary reference | Exact scope | Limitations |
|---|---|---|---|
| SPEC | Rendition V2200 Technical Specifications 1159-001; ECN 0058; Rev B, Jan 1998 | V2200 RISC §2, special regs §3, pixel §4, PCI §5, DMA §6, reset §12 | V2100 differences require hardware confirmation |
| REND-CSIM-1997 | `REND_DECRYPTED(3).zip` → `REND/97apr/d45554/WINSPD3D/CSIM/` | period engineering simulator, DMA/FIFO/memory/triangle material | README/source states unpublished proprietary code; **no redistribution or transplantation** |
| UC-CORPUS | Archived driver microcode | original V1000/V2000 `.UC` ELF32 big-endian executable images | binary presence is evidence of microcode, not hardware timing |
| V1000-OPTION-ROM | Sierra Screamin' 3D `CAN76(2).ROM` | legacy PCI VGA BIOS; only V1000 | not a V2100/2200 EPROM or RISC ROM |
| 86BOX | [86Box upstream](https://github.com/86Box/86Box) | Project integration API and coding style | Early bring-up used an archived source snapshot |
| PATENTS | Rendition and Micron-era patent disclosures; see `PATENTS.md` | mechanism design, block diagrams, interlocks | patent coverage is not proof of exact shipped silicon |

Original Rendition firmware, microcode and proprietary simulator source are external reference inputs.

## Additional historical reference

- [Vérité reference site](https://verite.3d32.org/) is an unverified archival reference.
