/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-086: private software Triangle Engine interface.
 */
#ifndef RDV2X_SOFTWARE_TRIANGLE_H
#define RDV2X_SOFTWARE_TRIANGLE_H

#include "software_internal.h"

enum rdv_triangle_pixel_field {
    RDV_TRI_X = 0,
    RDV_TRI_Y = 1,
    RDV_TRI_Z = 2,
    RDV_TRI_Q = 3,
    RDV_TRI_R = 4,
    RDV_TRI_A = 5,
    RDV_TRI_G = 6,
    RDV_TRI_B = 7,
    RDV_TRI_F = 8,
    RDV_TRI_U = 9,
    RDV_TRI_V = 10,
    RDV_TRI_I = 11,
    RDV_TRI_RS = 12,
    RDV_TRI_GS = 13,
    RDV_TRI_BS = 14
};

/* Advances one triangle-engine unit of work.  Interpolated pixel parameters
 * are written to draw_values before the shared pixel stage is called. */
rdv_result rdv_software_triangle_tick(rdv_software_graphics *);
rdv_result rdv_software_triangle_burst(rdv_software_graphics *, unsigned max_pixels);
#ifdef RDV2X_THREADED_PIXELS
uint64_t rdv_triangle_batch_width(const uint32_t *triangle, bool decreasing, uint32_t y0, uint32_t y1);
#endif

#endif
