/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-086: host execution of otherwise independent triangle scanlines.
 */
#ifndef RDV_SOFTWARE_PIXEL_BATCH_H
#define RDV_SOFTWARE_PIXEL_BATCH_H
#include "software_internal.h"

enum { RDV_PIXEL_BATCH_ROWS = 64 };

typedef struct rdv_pixel_batch {
    struct rdv_pixel_worker *worker;
    unsigned rows, pixels, min_pixels, row_limit, pixel_limit;
    rdv_span_args spans[RDV_PIXEL_BATCH_ROWS];
} rdv_pixel_batch;

bool rdv_pixel_batch_prepare(const rdv_software_graphics *, rdv_pixel_batch *, bool decreasing,
                             unsigned max_pixels);
void rdv_pixel_batch_add(rdv_software_graphics *, rdv_pixel_batch *, rdv_span_args *);
void rdv_pixel_batch_flush(rdv_software_graphics *, rdv_pixel_batch *);
#endif
