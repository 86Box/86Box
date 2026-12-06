/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-086: host execution of independent triangle scanlines and draw spans.
 */
#ifndef RDV_SOFTWARE_PIXEL_BATCH_H
#define RDV_SOFTWARE_PIXEL_BATCH_H
#include "software_internal.h"

enum {
    RDV_PIXEL_BATCH_ROWS = 64,
    /* A worker wake and join costs more than a typical screen-width draw. */
    RDV_PIXEL_DRAW_MIN_PIXELS = 1536
};

typedef struct rdv_pixel_span_report {
    uint32_t address[2]; /* one unwrapped range each for depth and color */
    unsigned bytes[2], writes;
} rdv_pixel_span_report;

typedef struct rdv_pixel_batch_job {
    rdv_software_graphics renderer;
    const rvux_pixel_config *pixel_profile;
    struct rdv_pixel_render_scratch *scratch;
    const rdv_span_args *spans;
    uint8_t *local;
    size_t local_bytes;
    unsigned rows, helpers, first_split;
    bool wrap, observe_writes;
    rdv_pixel_span_report reports[RDV_PIXEL_BATCH_ROWS];
    struct {
        bool pick_hit, destination_read;
    } partition[3];
} rdv_pixel_batch_job;

typedef struct rdv_pixel_batch {
    struct rdv_pixel_worker *worker;
    unsigned rows, pixels, min_pixels, row_limit, pixel_limit, staging;
    bool skip_observer;
    rdv_span_args spans[2][RDV_PIXEL_BATCH_ROWS];
    rdv_pixel_batch_job job;
} rdv_pixel_batch;

bool rdv_pixel_batch_prepare(const rdv_software_graphics *, rdv_pixel_batch *, bool decreasing,
                             unsigned max_pixels);
void rdv_pixel_batch_add(rdv_software_graphics *, rdv_pixel_batch *, rdv_span_args *);
void rdv_pixel_batch_flush(rdv_software_graphics *, rdv_pixel_batch *);
/* The caller permits coalescing write observations and has validated the span
 * kernel's draw mode. Wait for both halves before returning. */
bool rdv_pixel_batch_draw_span(rdv_software_graphics *, const rdv_span_args *,
                               struct rdv_pixel_worker *);
#endif
