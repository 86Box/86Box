# Rendition V2100/V2200 — transient 7 Hz then 0 Hz: code audit

**Scope:** the Stage 2C x86 VGA compatibility adapter in the supplied 86Box source snapshot. **Not a confirmed guest BIOS POST fix.**

## What 7 Hz -> 0 Hz does and does not mean

86Box's `video_update_framerates()` counts `mon_renderedframes` each second, not timer interruptions. A video status that briefly shows 7 Hz and then 0 Hz means that new rendered frames ceased during the measurement interval. This alone does **not** establish whether the RISC halted, the SVGA timer stopped, the VGA ROM failed to initialize, or the renderer was blank.

## Source-level defects and defensive corrections

1. **Engine timer runaway during VGA POST.** `rdv86_tick` was scheduled every 1 microsecond and called `rdv_board_tick` 25 times unconditionally—even though native `HoldRISC` was asserted and graphics/DMA queues were inactive. This is 1 million timer callbacks and 25 million speculative board ticks per emulated second without meaningful work. New behavior: while idle, one callback per 1 millisecond, zero board ticks; native work resumes the old (unverified) 1 microsecond / 25-tick schedule. This removes avoidable host overhead without changing conventional VGA ports or scanout.
2. **VGA controller state left implicit.** 86Box's generic `svga_init()` leaves `vga_enabled` false until the hosting adapter sets it. The V2100/V2200 adapter now synchronizes it with PCI/legacy mode decode. It also calls `svga_recalctimings()` after the documented VGA `MiscOut=0x01` reset default is applied. **It does not fabricate CRTC registers or force text mode**; the x86 option ROM still has to initialize VGA display registers.
3. **Oversized legacy VGA option-ROM decode.** The previous adapter always mapped 128 KiB at `C0000h` for any x86 VGA ROM. The bridge now uses the conventional `55 AA`, length-in-512-byte-blocks header for a naturally aligned, power-of-two legacy mapping, retaining the original maximum when the image header is invalid or nonstandard. A 32 KiB x86 ROM now occupies only `C0000h..C7FFFh` in legacy decode; the separate PCI ROM BAR aperture remains 128 KiB. This is a host-emulation mapping correction, **not** the hardware RISC EPROM.
4. **No useful 0 Hz diagnostics.** The opt-in `RDV2X_TRACE_LEGACY_VGA=ON` build emits one summary per emulated second with mode, PCI command, `MiscOut`, memory enable, CRTC17, palette state, blank renderer, renderer override, scanout timer, and counts of BIOS port writes and legacy VRAM writes. It logs PCI command / ROM BAR changes and the actual x86 option-ROM header. The included `scripts/diagnose_vga_log.py` summarizes these logs.

## Software tests performed

- 13 CTest targets: existing core, real 86Box VGA CRTC wrapper, adapter callback guard, new ROM-size and idle-work tests, new diagnostic-parser test.
- GCC and Clang host adapter compile; use `-Werror` to enforce strict warnings.
- Clang ASan/UBSan test suite.
- Evidence ledger: 64 claims, labels on 55 C/H files.

**Not yet done:** a complete graphical 86Box guest boot with a genuine x86 V2100 or V2200 option ROM. There is no real user boot log or guest VGA port trace in the artifacts supplied to this audit. Nothing here proves that the user's 7 Hz -> 0 Hz symptom is resolved.

## On the user's machine

Build the experimental cards with:

```sh
cmake -S . -B build/86box -DRDV2X_FOUNDATION=ON -DRDV2X_REGISTER_RESEARCH_CARDS=ON -DRDV2X_TRACE_LEGACY_VGA=ON
cmake --build build/86box --parallel
```

Use a genuine **x86 VGA option ROM** for the selected experimental V2100/V2200 card (`roms/video/rendition/v2100.bin` or `v2200.bin`), not the separate RISC EPROM and not a V1000 VGA BIOS.

Once the Hz falls to zero, inspect the `RDV2X VGA STATUS:` records in the 86Box log and run:

```sh
python src/video/rendition/v2x00/scripts/diagnose_vga_log.py 86Box.log
```

- `port_writes=0`: no observed VGA BIOS I/O programming; confirm option ROM execution and legacy I/O decode.
- `ram=0`: `MiscOut` VGA RAM enable not set, so the 86Box VGA planar decoder rejects writes.
- `render_blank=1`: generic SVGA has no active text/graphics renderer; look at CRTC17 and palette-enable register state.
- `timer=0`: actual timer disabled; investigate timer callback state.
- `display=0` or `override=1`: legacy VGA display was handed off to unsupported native scanout.
- `port_writes>0`, `vram_writes>0`, `render_blank=0`, `timer=1`: investigate frame presentation, refresh cycles and guest ROM setup further.

**Caution:** 86Box refresh diagnostics are snapshots of an emulator state. None of these flags prove V2100 or V2200 silicon behavior.

## Follow-up from actual guest log (Nov 19)

The user observed `mode=02`, `display=0`, `override=1`, `render_blank=0`, `timer=1`, VGA port/VRAM activity. V2200 Table 5.14a explains that `CRTCCtl.VideoEnable` may select native video with VGA_Mode still set. See `STAGE2C_DOCUMENTED_DISPLAY_MUX_FIX.md` for the strict hardware interpretation and separate software fallback.
