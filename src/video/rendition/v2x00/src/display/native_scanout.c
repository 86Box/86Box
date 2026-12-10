/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-065, RDV-EVID-070, RDV-EVID-214: preserve the visible scanline
 * capture points while overlapping host-only DAC conversion and cursor work.
 */
#include "native_scanout.h"
#include "../graphics/software_pixel_worker.h"

#include <stdlib.h>
#include <string.h>

enum {
    SCANOUT_BATCH_ROWS = 24,
    SCANOUT_MIN_BATCH_ROWS = 8,
    SCANOUT_MIN_WIDTH = 800,
    SCANOUT_MAX_WIDTH = 2048
};

typedef struct rdv_scanout_row {
    uint32_t *destination;
    rdv_native_cursor cursor;
    bool cursor_visible;
    uint8_t cursor_planes[16];
    uint8_t pixels[SCANOUT_MAX_WIDTH * 4];
} rdv_scanout_row;

typedef struct rdv_scanout_batch {
    rdv_native_crtc crtc;
    uint32_t palette[256];
    unsigned count;
    uint8_t dac_mask;
    bool double_x, have_palette;
    rdv_scanout_row rows[SCANOUT_BATCH_ROWS];
    rdv_native_dac_ramp ramp;
    uint64_t palette_generation;
} rdv_scanout_batch;

struct rdv_native_scanout {
    struct rdv_pixel_worker *worker;
    unsigned staging, last_y;
    bool worker_requested, pending, have_y;
    rdv_scanout_batch batches[2];
};

static void convert_rows(void *context, unsigned begin, unsigned end) {
    rdv_scanout_batch *batch = context;
    const unsigned width = batch->crtc.width;
    const unsigned output_width = batch->double_x ? width * 2u : width;
    for (unsigned i = begin; i < end; ++i) {
        const rdv_scanout_row *row = &batch->rows[i];
        uint32_t *destination = row->destination;
        if (!rdv_native_crtc_render_row(&batch->crtc, &batch->ramp, batch->palette, batch->dac_mask,
                                         row->pixels, destination))
            memset(destination, 0, output_width * sizeof(*destination));
        else if (batch->double_x)
            rdv_native_double_pixels(destination, width);
        if (row->cursor_visible)
            rdv_native_cursor_compose_row(&row->cursor, row->cursor_planes, destination,
                                           output_width);
    }
}

rdv_native_scanout *rdv_native_scanout_create(void) {
    return calloc(1, sizeof(rdv_native_scanout));
}

void rdv_native_scanout_flush(rdv_native_scanout *scanout) {
    if (!scanout || !scanout->have_y)
        return;
    rdv_scanout_batch *batch = &scanout->batches[scanout->staging];
    if (batch->count) {
        /* Staging rows have distinct destinations from the older job. */
        convert_rows(batch, 0u, batch->count);
        batch->count = 0u;
    }
    if (scanout->pending)
        rdv_pixel_worker_wait(scanout->worker, 1u);
    scanout->pending = scanout->have_y = false;
}

void rdv_native_scanout_destroy(rdv_native_scanout *scanout) {
    if (scanout) {
        rdv_native_scanout_flush(scanout);
        rdv_pixel_worker_destroy(scanout->worker);
        free(scanout);
    }
}

static void dispatch(rdv_native_scanout *scanout) {
    rdv_scanout_batch *batch = &scanout->batches[scanout->staging];
    if (batch->count < SCANOUT_MIN_BATCH_ROWS ||
        (scanout->pending && !rdv_pixel_worker_single_idle(scanout->worker))) {
        /* Small raster effects and worker backlog stay local to bound handoff cost. */
        convert_rows(batch, 0u, batch->count);
        batch->count = 0u;
        return;
    }
    rdv_pixel_worker_submit(scanout->worker, 0u, convert_rows, batch, 0u, batch->count);
    scanout->pending = true;
    scanout->staging ^= 1u;
    scanout->batches[scanout->staging].count = 0u;
}

bool rdv_native_scanout_queue(rdv_native_scanout *scanout, const rdv_native_crtc *c,
                               rdv_native_dac_ramp *ramp, const uint8_t *vram, size_t vram_bytes,
                               const uint32_t *palette, uint64_t palette_generation,
                               uint8_t dac_mask, uint32_t output_y,
                               bool double_x, uint32_t *destination) {
    if (!scanout || !ramp || !palette || !destination || c->width < SCANOUT_MIN_WIDTH ||
        c->width > SCANOUT_MAX_WIDTH ||
        c->bytes_per_pixel > 4u || !rdv_native_crtc_scanout_costly(c, ramp, palette, dac_mask))
        return false;
    const uint8_t *source = rdv_native_crtc_source_row(c, vram, vram_bytes, c->line);
    if (!source)
        return false;
    if (!scanout->worker) {
        if (!scanout->worker_requested) {
            scanout->worker_requested = true;
            scanout->worker = rdv_pixel_worker_create_single();
        }
        if (!scanout->worker)
            return false;
    }
    /* Reset, field weaving, mode switches and a host redraw can revisit a
     * destination. Finish the prior writes before reusing any of those rows. */
    if (scanout->have_y && output_y <= scanout->last_y)
        rdv_native_scanout_flush(scanout);

    rdv_scanout_batch *batch = &scanout->batches[scanout->staging];
    const unsigned mode = c->ctl & 0x800fu;
    if (batch->count && (batch->crtc.ctl != mode || batch->crtc.width != c->width ||
                         batch->crtc.cursor.command0 != c->cursor.command0 ||
                         batch->crtc.cursor.command1 != c->cursor.command1 ||
                         batch->crtc.cursor.command2 != c->cursor.command2 ||
                         batch->dac_mask != dac_mask || batch->double_x != double_x ||
                         batch->palette_generation != palette_generation)) {
        dispatch(scanout);
        batch = &scanout->batches[scanout->staging];
    }
    if (!batch->count) {
        batch->crtc = *c;
        batch->crtc.ctl = mode;
        batch->dac_mask = dac_mask;
        batch->double_x = double_x;
        if (!batch->have_palette || batch->palette_generation != palette_generation) {
            memcpy(batch->palette, palette, sizeof(batch->palette));
            batch->palette_generation = palette_generation;
            batch->have_palette = true;
            batch->ramp.valid = false;
        }
    }

    rdv_scanout_row *row = &batch->rows[batch->count++];
    row->destination = destination;
    memcpy(row->pixels, source, (size_t)c->width * c->bytes_per_pixel);
    const uint8_t *cursor = rdv_native_cursor_source_row(&c->cursor, vram, vram_bytes, output_y);
    row->cursor_visible = cursor != NULL;
    if (cursor) {
        row->cursor = c->cursor;
        memcpy(row->cursor_planes, cursor, sizeof(row->cursor_planes));
    }
    scanout->last_y = output_y;
    scanout->have_y = true;
    if (batch->count == SCANOUT_BATCH_ROWS)
        dispatch(scanout);
    return true;
}
