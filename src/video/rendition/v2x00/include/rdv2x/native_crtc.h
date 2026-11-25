/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-065, RDV-EVID-068, RDV-EVID-069, RDV-EVID-070, RDV-EVID-072:
 * V2200 Technical Specification Rev B, §§4.5, 5.14, 5.15, 7.
 * Host timing, field weaving and the cursor DAC color codes remain F2.
 */
#ifndef RDV2X_NATIVE_CRTC_H
#define RDV2X_NATIVE_CRTC_H

#include "rdv2x/native_cursor.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct rdv_native_crtc {
    uint32_t ctl;
    uint32_t horz_pending, horz;
    uint32_t vert;
    uint32_t frame_b_pending, frame_b;
    uint32_t frame_a, offset;
    uint32_t scanout_base_a, scanout_base_b;
    uint32_t test, pclk;
    uint32_t pixel_clock_override_hz;
    uint32_t line, total_lines;
    unsigned hphase; /* 0 active, 1 front, 2 sync, 3 back */
    uint32_t phase_pixels[4];
    double phase_us[4];
    uint32_t width, height, pitch;
    uint64_t completed_frames;
    double pixel_clock_hz, line_us;
    double direct_pclk_hz, pll_settle_us;
    unsigned bytes_per_pixel;
    bool timing_valid, framebuffer_valid, frame_pending, even_frame;
    bool pll_estimated, pll_doubleclock_inferred;
    rdv_native_cursor cursor;
} rdv_native_crtc;

void rdv_native_crtc_init(rdv_native_crtc *c);
void rdv_native_crtc_set_direct_clock(rdv_native_crtc *c, double hz);
void rdv_native_crtc_override_pixel_clock(rdv_native_crtc *c, uint32_t hz);
bool rdv_native_crtc_write(rdv_native_crtc *c, unsigned off, unsigned width, uint32_t value);
bool rdv_native_crtc_read(const rdv_native_crtc *c, unsigned off, unsigned width, uint32_t *value);
void rdv_native_crtc_advance_line(rdv_native_crtc *c);
void rdv_native_crtc_advance_phase(rdv_native_crtc *c);
bool rdv_native_crtc_active(const rdv_native_crtc *c, uint8_t mode);
uint8_t rdv_native_crtc_vga_status(const rdv_native_crtc *c);
/* Visible host size and line routing for field/frame selection. */
uint32_t rdv_native_crtc_output_height(const rdv_native_crtc *c);
uint32_t rdv_native_crtc_output_y(const rdv_native_crtc *c, uint32_t field_y);
uint32_t rdv_native_crtc_active_frame_base(const rdv_native_crtc *c);
/* Frame-averaged MClks per second occupied by native display fetches.
 * The supplied startup cost per FIFO refill is a DRAM profile parameter. */
uint64_t rdv_native_crtc_fetch_rate(const rdv_native_crtc *c, unsigned startup_mclks);
/* RDV-EVID-214, RDV-EVID-215: cache per-channel RGB888 lookups.
 * Zero-initialize the cache and clear valid after changing palette contents. */
typedef struct rdv_native_dac_ramp {
    uint32_t high[256], green[256], low[256];
    uint32_t key;
    bool valid, linear565;
} rdv_native_dac_ramp;

bool rdv_native_crtc_render_dac(const rdv_native_crtc *c, rdv_native_dac_ramp *ramp,
                                const uint8_t *vram, size_t vram_bytes, const uint32_t *palette,
                                uint8_t dac_mask, uint32_t y, uint32_t *rgb, size_t capacity);

/* Supports all six native scanout formats documented in Table 5.14a. */
bool rdv_native_crtc_render(const rdv_native_crtc *c, const uint8_t *vram, size_t vram_bytes,
                            const uint32_t *palette, uint8_t dac_mask, uint32_t y, uint32_t *rgb,
                            size_t capacity);
/* Kept for callers exercising the earlier 8-bit intensity path. */
bool rdv_native_crtc_render8(const rdv_native_crtc *c, const uint8_t *vram, size_t vram_bytes,
                             const uint32_t *palette, uint8_t dac_mask, uint32_t y, uint32_t *rgb,
                             size_t capacity);
#endif
