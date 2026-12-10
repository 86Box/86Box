# Stage 2C: documented CRTCCtl display mux and VGA-POST compatibility fallback

## User-observed log

The supplied report showed `mode=02`, `display=0`, `override=1`, `render_blank=0`, `timer=1`, `vga_enabled=1`, VGA I/O writes and VRAM activity. Thus the 86Box VGA core was initialized and had a nonblank renderer, but its output was explicitly overridden. The report alone cannot establish why the guest programmed CRTCCtl.

## What the 1998 V2200 specification says

- **Section 5.12, Table 5.12, printed p44**: `Mode.VGA_Mode` at offset `0x72`, bit 1, enables VGA compatibility mode; set after VGA-strap reset.
- **Section 5.14, Table 5.14a, printed p46**: `CRTCCtl.VideoEnable` at offset `0x84`, bit 12, selects native video output *even when the chip is still in VGA mode*; in that condition hardware disables VGA CRT video.
- **Section 11, printed p57**: the chip starts in VGA color mode when configured as a VGA device, but can switch display operation later.
- **Section 12, printed p61**: reset disables screen-refresh requests and video output; do not assume an initialized native CRTC after reset.

These are V2200 descriptions; V2100-specific differences remain unconfirmed. The 86Box adapter never had a native CRTC renderer to receive this documented handoff.

## Exact cause of observed black screen in the adapter

Previously `rdv86_update_legacy()` called `rdv_vga_legacy_scanout(mode, crtcctl)` directly and `svga_set_override(..., !show_vga)`. When the guest set `CRTCCtl.VideoEnable`, it suppressed **all** VGA presentation without having an alternate native scanout path. The log shows precisely that state. The remaining uncertainty is whether the option ROM intended a native framebuffer to be active and whether it supplied valid native CRTC parameters.

## Software fallback (E1/F1; not the physical display mux)

`rdv_vga_legacy_scanout` remains a strict representation of the V2200-documented display mux. New `rdv_vga_compat_scanout()` is explicitly *not hardware-accurate*: while `VGA_Mode=1` and a native renderer is unavailable, it retains 86Box VGA presentation even when `CRTCCtl.VideoEnable=1`. It does not alter the guest-visible Mode or CRTCCtl registers. **Once VGA_Mode is cleared, the fallback ends** and a native renderer is still required.

To disable the fallback and enforce documentation-accurate output selection for research, configure the full 86Box build with `-DRDV2X_STRICT_NATIVE_SCANOUT=ON`. The default is OFF because the adapter currently cannot present native frames.

With diagnostics enabled (`-DRDV2X_TRACE_LEGACY_VGA=ON`), logs contain the 32-bit `native_ctl`, `hw_vga`, `fallback` and every Mode/CRTCCtl write, plus explicit `RDV2X DISPLAY ROUTE` transitions. The analyzer understands old and new log formats.

## Validation and limits

Tests verify both physical-mux policy and provisional fallback for the exact reported `mode=02` + bit12 case, native-mode fallback exit, register preservation, plus host integration guards. This does NOT certify that the physical chip would keep VGA visible or that the guest's intent is understood. No full guest visual boot result has been observed here.

## Superseded in Stage 2D

The compatibility fallback documented above is historical. Stage 2D adds
an actual native 8-bit scanout path and removes the former optional
`RDV2X_STRICT_NATIVE_SCANOUT` switch. See `STAGE2D_NATIVE_SCANOUT.md`.
