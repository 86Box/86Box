/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-085/086: private functional renderer interface.
 */
#ifndef RDV_SOFTWARE_INTERNAL_H
#define RDV_SOFTWARE_INTERNAL_H
#include "rdv2x/software_graphics.h"
#include "software_perspective.h"

/* Internal comparison mode outside the guest's three-bit ZBufMode field. */
enum { RDV_Z_LEQUAL_PLUS_ONE = 8 };
rdv_result rdv_software_draw_submit(rdv_software_graphics *, const rdv_graphics_packet *,
                                    uint64_t *);
rdv_result rdv_software_draw_tick(rdv_software_graphics *);
rdv_result rdv_software_draw_burst(rdv_software_graphics *, unsigned max_pixels);
rdv_result rdv_software_pixel(rdv_software_graphics *, int32_t, int32_t, uint32_t);
rdv_result rdv_software_pixel_coverage(rdv_software_graphics *, int32_t, int32_t, uint32_t,
                                       uint8_t);
typedef struct rdv_span_args {
    int32_t x, y, x_step;
    unsigned count;
    uint32_t base_color;
    bool iter_d, iter_a, iter_f;
    uint32_t z, q, u, v;
    uint32_t dz, dq, du, dv;
    int64_t cr, ca, cg, cb, cf;
    int64_t dcr, dca, dcg, dcb, dcf;
} rdv_span_args;
rdv_result rdv_software_pixel_span_fast(rdv_software_graphics *, rdv_span_args *);
uint32_t rdv_software_foreground(const rdv_software_graphics *, uint32_t);
rdv_result rdv_software_triangle_tick(rdv_software_graphics *);
rdv_result rdv_software_triangle_burst(rdv_software_graphics *, unsigned max_pixels);
#endif
