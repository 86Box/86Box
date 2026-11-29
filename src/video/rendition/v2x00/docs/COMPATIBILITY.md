# Vérité compatibility and discrepancy ledger

In the VM's **Settings → Display**, select the generic V2200, Diamond
Stealth II S220 (V2100), or Hercules Thriller 3D in the **Video** field.
Click **Configure** beside that card and open its **Advanced** tab.
All boxes start checked. Select **I know what I'm doing** to edit them. The warning icon
marks the tab and each setting that differs from its default. The unlock
checkbox resets when the dialog closes. Compatibility choices are stored
per card and VM and take effect when the machine is reset.
During card initialization, any override is listed under
`RDV2X WARNING: COMPATIBILITY OVERRIDES ARE ENABLED` in the emulator log.

## Configurable driver behavior

| Setting | Checked | Unchecked | Evidence |
| --- | --- | --- | --- |
| Allow unaligned DMA data addresses | Reconstructs a data word from two aligned PCI reads, then applies the descriptor's byte swap. | Requires four-byte-aligned payload addresses. | Rebel Moon with `SPEEDY3D_DMA=1` submitted halfword-aligned payloads such as `0x004890ca` and stalled in strict mode. Mission 1 rendered with this workaround. Rev. B §6 requires a word-aligned payload. Hardware behavior at that address is unmeasured. |
| Keep DMA enabled across card soft reset | Retains the existing `Mode.DMA_En` bit across a guest `SoftReset`. The reset still cancels active DMA, clears FIFOs, and restarts the RISC. | Clears `DMA_En` during `SoftReset`. | Hercules Thriller CD 1.80 (Win95 0.83.3539) writes `Mode=0x09`, then `Debug=0x03`. Myth v1.2 uploads and starts 3D firmware, receives the `0x08` reply, then stalls because DMA is disabled. Setting only `DMA_En` after Windows boots allows Crow's Bridge to render and respond to input. The later Hercules 0.85.3596 driver works with the documented reset behavior. See Rev. B §§5.12 and 12. |
| Accept legacy zero DMA list terminator | Ends the list on the Speedy3D `{address=0, length=0}` pair as well as a null link. | Ends the list on a null link with the link bit set. A zero-length data descriptor advances to the next pair. | The legacy pair occurs in the Speedy3D/VQuake path. Rev. B §6 describes termination via a null list pointer and uses bit 31 to mark a link. |
| Allow STEP Z clear in triangle mode | Allows only the all-zero `STEP Z` used by Windows 95 2D microcode during restoration. | Rejects the instruction while triangle mode is still active. | Win95 `V20002D.UC` clears Z before replacing DrawCtl on return from 3D. This affects V2100 as well as V2200. Both RISC execution paths enforce Rev. B §2.6 when unchecked. See `af26295da`. |
| Allow unaligned native control register access | Allows unaligned multi-byte accesses across the byte-addressed control blocks supported by the bridge. | Requires natural alignment for these accesses. Byte reads, byte writes and documented packed writes still work. | VQuake polls `FIFOOutValid` with a dword read at `I/O base + 0x41`. Rev. B §5 describes the individual register offsets and widths. This option is independent of DMA payload alignment. |
| Allow packed RGB palette reads | Reads and advances through three palette components in one dword access at `PaletteData`. | Uses byte reads for palette components. A packed read returns all ones without advancing the palette position. | The existing bridge supports packed reads for guests. Rev. B §7 documents byte reads and a packed RGB **write**. The packed write works in both modes. Physical read behavior for this width is unmeasured. |
| Allow one depth step in read-only multiplicative passes | Accepts a fragment one depth unit behind the stored value in perspective-textured, read-only multiplicative triangle passes using LEQUAL. | Uses exact LEQUAL for those passes. | Different triangulations of a surface can straddle a 16-bit depth boundary. The workaround is limited to the qualifying blend and leaves the depth buffer unchanged. |

PCI bus mastering and `DMA_En` must still be enabled before a list can start.
Command and link addresses retain eight-byte alignment, and the DMA engine
keeps the documented list boundary and byte-swap rules in either mode.
A machine reset initializes the board with DMA disabled. The soft-reset
workaround applies only to an enable bit that guest software previously set.

The runtime switches were tested end to end with the original Hercules
0.83.3539 Win95 driver and with Rebel Moon in DOS. Myth v1.2 ran Crow's Bridge
with the soft-reset workaround and stalled on its loading screen with that
single switch cleared. Rebel Moon ran and accepted movement in Mission 1
with `SPEEDY3D_DMA=1` and the unaligned payload workaround. Clearing that
switch reproduced the stall at the first DMA list. The three card profiles
also passed I/O checks for DMA reset, packed palette reads and native
control register alignment in both modes.

## Corrected emulator discrepancies

| Area | Finding and resolution |
| --- | --- |
| PCI and BIOS on ABIT BX6 | The expansion ROM must decode after PCI BAR assignment when its enable bits allow it. Corrected in `645919d11`. The test matrix also exercised Rage Pro and the BE6-II, BF6, and other motherboard controls. |
| VGA POST, VESA banking, native scanout | Early black or transient 7 Hz output involved CRTCCtl, legacy VGA routing and memory decode. The former software-only VGA POST fallback was retired when native scanout landed. The BIOS uses byte writes to BankSelect, including offset `0x76`. The emulator now honors those lanes and keeps VRAM byte order coherent across the native and VESA apertures. See the [black-screen audit](STAGE2C_BLACK_SCREEN_HZ_AUDIT.md), [BankSelect fix](V2200_BIOS_BANKSELECT_FIX.md), [native scanout](STAGE2D_NATIVE_SCANOUT.md) and [MemEndian fix](STAGE2E_MEMENDIAN_FIX.md). |
| Win95 startup and desktop | FIFO writes could be lost when the 32-entry hardware input FIFO filled and the 86Box host callback could not retry the PCI transaction. The host now stages accepted writes in order and reports backpressure. Idle interrupt edges and PixelBusy/FillIdle report engine progress. See the [FIFO and draw audit](WIN95_ICON_STALL_FIFO_AND_DRAW_2026-11-20.md) and [interrupt audit](WIN95_IDLE_INTERRUPT_AND_PIXELBUSY_2026-11-20.md). |
| nCubed solid/antialiased geometry | Flat triangle color and alpha must come from shadowed start values when RGB/alpha iteration is disabled. `82fd74863` fixed the dark edges and missing colors. |
| Monochrome desktop icons after 3D | A direct foreground write supersedes stale triangle color state. `48b422a66` corrected this transition in the interpreter and native recompiler. |
| S220 Win95 2D restoration | Zero `STEP Z` during restoration previously faulted on V2100. `af26295da` extended the narrow V2200 handling to V2100, including the path investigated with MTM2 and 3D-to-desktop transitions. The compatibility control above now selects this behavior. |
| Packed fills, destination formats and chroma key | `404f82b2c`, `9a672f0d8`, and `f064881a3` corrected packed solid fills, textured chroma key and parallel byte enables, RGB332/BGR channel widths, BGR constant-destination logical operations, and a redundant swap of already packed parallel data. Cases and match counts are in the [V1000 probe comparison](V1000_DIAGNOSTIC_COMPARISON.md). |
| Rendering throughput and visibility | The untimed interpreter previously consumed large batches without charging corresponding graphics clocks. Scalar/parallel draw and triangle setup, per-line and per-pixel timing were corrected. Shared VRAM now accounts for display fetches, burst transfers, scanout priority and fills. SODA and VQuake optimizations retain the same pixel operations. See the [timing validation](VALIDATION.md). |
| Physical RISC timing and reciprocal seeds | RUN0017 confirmed reciprocal/scale results and several raster, depth and fill results. It exposed excess scalar pairing, missing load-use costs, too-fast strided reads and uncharged uncached fetches. RUN0018 corrected the refill cost and Timer undercount on short warm passes. RUN0020 calibrated overlapping fetch/data stalls, bank/row timing and fill completion at the measured 7.159 MHz clock. See the [capture results](VALIDATION.md#v2200-silicon-capture-run0017). |
| Video input and VPX 3225D | Genoa V-CAM needs the external decoder's identity, lock and frame controls as well as the V2200 capture registers. Tracks include VBI row placement, parity, crop and decoded field delivery. File filters, looped local media and live source changes are host integration behavior. See the [decoder and capture notes](../src/video_input/README.md). |

## Driver, application, and fixture findings

| Case | Finding |
| --- | --- |
| Win95 reference driver/firmware pairing | One cloned BX6 guest's driver requested firmware class `0x20000000` while the installed `V20002D.UC` declared `0x10000000`. It left VGA and skipped native CRTC setup after rejecting the firmware. The diagnostic header edit was specific to that test disk. Matching Hercules packages verified separately use an unmodified 2D header. |
| nCubed/nFinal indexed palette | The reported Win9x `VL_SetSurfacePalette` quirk affects indexed `V_PIXFMT_565I` colors in the driver upload. It is distinct from the emulator's flat triangle and RGB/BGR fixes. A demo using its own asset or conversion path does not establish that the driver quirk occurred. |
| nCubed quit at different desktop depths | On the S220 test guest, the 16-bit Q-key exit reached the frame-rate dialog. At 32-bit the same exit produced a guest invalid page fault in `VERITE.DLL` at `0137:10004488`. Closing the dialog returned to a readable desktop. The reported corrupt exit screen has different conditions from the fixed in-scene triangle colors. |
| DOS titles in Win95 on BX6 | Duke 3D and Doom v1.666 were exercised with AWE64 in the test guest. Doom played music and effects and exited after Alt+Tab. The Hercules 0.85.3596 README nevertheless documents a Doom crash on this sequence. The successful Doom test used the BX6 guest's existing display driver, so the outcome does not settle that Hercules-specific warning. |
| V1000 test fixtures on V2x00 | The V1000 diagnostics expect branch-in-delay-slot behavior, repeated-draw register writeback, wider scissor bounds, packed destination constants, and different fog or YUV arithmetic. The scratch controls that reproduce these cases are evidence about the legacy fixtures. The V2x00 boards retain their own chip rules. See the [generation notes](../../v1000/README.md) and [38-probe audit](V1000_DIAGNOSTIC_RESIDUALS.md). |
| Physical capture setup | The ASM1083 bridge and non-primary card produced zero BARs, missing PCI register windows, and several stalled or incomplete RISC captures during bring-up. The completed captures are the hardware evidence. The failed transport and reset attempts do not establish V2200 instruction semantics. See the [capture ledger](VALIDATION.md). |
| Host video input memory growth | A Windows FFmpeg pipe can buffer decoded output while guest capture is paused or idle. This is a host buffering issue in the video input path, separate from the card's VRAM and DMA behavior. |

## Remaining measurements

- **Timing**. RUN0020 still puts alternating 2 KiB reads about 7% faster in
  the emulator and a warm 512-pixel fill about 6% slower. The exact bank bits,
  refresh scheduling, short-fill launch delay, full dual-issue pairing table,
  instruction-cache snooping and mixed-access timing remain open. VQuake
  scores also depend on guest CPU speed, memory clock and
  `r_surfacelookup`. See the [sweep and timing tables](VALIDATION.md).
- **Rendering precision**. Filtered YUV, conversion ties, modulate and decal
  rounding, packed alpha dither and extreme perspective/filter coordinates
  still need independent V2200 samples. The BIK differences are consistent
  with one conversion bias step in the V1000 reference. This does not
  establish the physical V2200 tie rule. See the
  [renderer matrix](RENDERER_CAPABILITIES.md) and
  [per-probe results](V1000_DIAGNOSTIC_COMPARISON.md#per-probe-comparison).
  The original emulator-versus-card scene comparison also showed a sky
  color difference and distant geometry differences. The responsible
  texture, color, or geometry operation remains unresolved. The measured
  reciprocal seed profile remains the default, with exact mathematical
  perspective available for comparison. The one-step multipass tolerance
  described above is enabled by default.
- **Other firmware tolerance**. The live adapter accepts zero-length
  fills, applies hardware-compatible default pixel state, and tolerates
  certain address and operand forms that the strict conformance harness
  rejects. Those harness checks include unmeasured behavior and do not
  define an alternate hardware model. See the
  [board and renderer audit](V2200_MISSING_IMPLEMENTATIONS.md) and
  [open silicon questions](OPEN_QUESTIONS.md).
- **Guest reports**. The Win95 window-redraw lines, nCubed exit corruption at
  different desktop depths, and the tester's other Direct3D, DOS and slowdown
  reports have differing reproduction conditions. Treat them as separate
  cases until a trace identifies a shared cause. Driver mode, desktop
  depth and in-guest fullscreen/windowed mode are part of the test setup.
  On the BX6/Pentium II 350/64 MB/AWE64 tester configuration, the open
  reports include Thexder 95, Recoil and Fury 3 slowdowns, a Fury 3
  fullscreen freeze, FIFA 99 and NFS 3 Direct3D black screens, Fighting
  Force corruption, and the DOS Doom `0028:C024E393` exception. The Duke
  and Doom control runs above establish the result for the local test
  driver and guest image.
- **Video input**. FFmpeg supplies decoded fields. Analog demodulation,
  actual VBI payloads, decoder filter taps and pin-level timing remain open.
  See the [VPX scope](../src/video_input/README.md#vpx-3225d-video-pixel-decoder).

Primary hardware reference is the *V2200 Technical Specification*, 1159-001,
ECN#0058, Rev. B, January 1998. See the [source ledger](SOURCES.md).
