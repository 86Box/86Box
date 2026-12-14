/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-065, RDV-EVID-070, RDV-EVID-214: host rendering of CRTC scanlines.
 */
#ifndef RDV2X_NATIVE_SCANOUT_H
#define RDV2X_NATIVE_SCANOUT_H

#include "rdv2x/native_crtc.h"

static inline uint32_t rdv_native_crtc_vsync_start(const rdv_native_crtc *c) {
    return c->height + ((c->vert >> 20u) & 63u) + 1u;
}

const uint8_t *rdv_native_crtc_source_row(const rdv_native_crtc *, const uint8_t *vram,
                                          size_t vram_bytes, uint32_t y);
bool rdv_native_crtc_render_row(const rdv_native_crtc *, rdv_native_dac_ramp *,
                                 const uint32_t *palette, uint8_t dac_mask, const uint8_t *row,
                                 uint32_t *rgb);
const uint8_t *rdv_native_cursor_source_row(const rdv_native_cursor *, const uint8_t *vram,
                                            size_t vram_bytes, uint32_t screen_y);
void rdv_native_cursor_compose_row(const rdv_native_cursor *, const uint8_t *row,
                                  uint32_t *rgb, size_t width);
void rdv_native_double_pixels(uint32_t *rgb, uint32_t width);

#ifdef RDV2X_THREADED_PIXELS
typedef struct rdv_native_scanout rdv_native_scanout;
bool rdv_native_crtc_scanout_costly(const rdv_native_crtc *, rdv_native_dac_ramp *,
                                    const uint32_t *palette, uint8_t dac_mask);

/* Called only by the display owner. Accepted lines contain no borrowed guest
 * data. The display owner must advance the palette generation when the DAC
 * lookup table changes. Destination rows remain owned until the next flush. */
rdv_native_scanout *rdv_native_scanout_create(void);
void rdv_native_scanout_destroy(rdv_native_scanout *);
bool rdv_native_scanout_queue(rdv_native_scanout *, const rdv_native_crtc *,
                               rdv_native_dac_ramp *, const uint8_t *vram, size_t vram_bytes,
                               const uint32_t *palette, uint64_t palette_generation,
                               uint8_t dac_mask, uint32_t output_y,
                               bool double_x, uint32_t *destination);
void rdv_native_scanout_flush(rdv_native_scanout *);
#endif

#endif
