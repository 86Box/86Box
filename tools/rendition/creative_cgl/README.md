# Creative CT6240 CGL 1.70 emulator ROM

`loader.S` assembles the supplied functional reconstruction of the VÃ©ritÃ© V1000 bootstrap. The December 10, 2026 research bundle supplies the original 32 KiB Creative 3D Blaster PCI 1.10.03P3 option ROM for revision 3 and later, experimental combined ROMs, and four CGL modules for verification. The physical board's original CGL bootstrap remains unavailable.

## Reproduce the local ROM

Run with Python 3.10 or later from the repository root. The builder uses the repository's VÃ©ritÃ© assembler and the Python standard library.

```powershell
python tools/rendition/creative_cgl/creative_cgl.py `
  --bundle C:/path/to/Rendition_V1000_Creative_CGL_Complete_Research_Bundle.zip `
  --output roms/video/creative_ct6240/ct6240-cgl-rev3.rom `
  --manifest tmp/ct6240/verify.json --fixtures tmp/ct6240
```

The renderer's ROM directory is local to the emulator installation. If starting 86Box with another ROM root, install the resulting `video/creative_ct6240/ct6240-cgl-rev3.rom` under that root. Keep the original ZIP and all generated binary artifacts external to source control. The `--option-rom` input accepts the original revision 3 or later BIOS in place of the bundle and produces the same combined ROM.

| File offset | Bytes | Contents |
|---|---:|---|
| `0x00000` | 32,768 | Original PCI x86 option ROM, preserved byte for byte. The PCI structure identifies VÃ©ritÃ© `1163:0001` and the option ROM checksum is zero modulo 256. |
| `0x10000` | 2,048 | Reassembled big-endian RISC code and erased padding. The first 260 bytes contain 65 instructions. The CGL host obtains them from RISC address `0xfff10000`. |
| `0x1fff0` | 8 | Synthetic emulator reset idle loop and its delay slot. |

Other bytes contain `0xff`, including the unresolved region corresponding to the separate `0xfff11000` read seen in earlier Creative driver research. The combined image reproduces the emulator layout from the bundle. This is a local emulator artifact and has no physical flash validation.

| Artifact | SHA-256 |
|---|---|
| External research bundle | `5740e1be56b42b66718c04eb4d9cb8a0314b4d697fb9486b5478e2a4b908e39b` |
| Original 32 KiB rev. â‰¥3 option ROM | `881c983481b16d466a738bf53c35b25838d132346eae81822cbb2a0fda663736` |
| Assembled 2 KiB bootstrap | `624fc0029b034596f76dbd3cdde5f950363392988d14e5ac26c064e6e171f870` |
| Combined 128 KiB emulator ROM | `a382436ed7975176b07cc7a3217cb64d8af373b0607fd936d5de4a0b4a4b33be` |

## Wire format and verification

CGL copies 512 words to the last 2 KiB of fitted VRAM and starts execution there. The replacement accepts an address and dword count from the normal FIFO, receives encrypted data dwords through the byte-swapped FIFO register, and writes canonical big-endian words to the requested addresses. Its internal jumps are PC-relative. `0,0` ends the stream and transfers control to the first nonempty section address, including address zero. The assembler verifies that both the 2 MiB and 4 MiB top-of-VRAM placements yield identical instruction bytes.

The offline verification fingerprints `VRITB170.CGL`, `VRITC170.CGL`, `VRITE170.CGL` and `VRITI170.CGL` individually. Each has the same observed zero-based `e6DAT` section with 33,716 encoded bytes. The decoder derives the 128-byte effective XOR mask by rotating four independent 32-bit seeds right by four bits after each group of four words. Each decoded section matches the archived candidate byte for byte, with SHA-256 `038916a71109c6c986165f6a6e7adc411c8d13f646ff3a882a24845581d086ba`. This verifies the replacement decode for the observed stream. The original HotLink record mappings and Creative's key generation remain separate research questions.

`--fixtures` exports `cgl-loader.bin` (2,048 ROM bytes), `cgl170.fifo` (33,732 bytes including the section header and terminator expressed as host little-endian writes), and `cgl170.decoded` (the expected canonical VRAM bytes). These inputs allow a board test to check every decoded byte before executing the uploaded firmware. The offline checks alone do not establish guest game startup or verify the uploaded game's rendering.
