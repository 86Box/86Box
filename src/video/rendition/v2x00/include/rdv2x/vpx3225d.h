/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-217, RDV-EVID-218: compatibility wrapper around shared VPX 3225D decoder.
 */
#ifndef RDV2X_VPX3225D_H
#define RDV2X_VPX3225D_H

#include <86box/vid_vpx3225d.h>

#define RDV_VPX3225D_ADDRESS   VPX3225D_DEFAULT_ADDRESS
#define RDV_VPX3225D_MAX_WIDTH VPX3225D_MAX_WIDTH

typedef vpx3225d_window_t rdv_vpx_window;
typedef vpx3225d_t        rdv_vpx3225d;

#define rdv_vpx3225d_reset         vpx3225d_reset
#define rdv_vpx3225d_start         vpx3225d_start
#define rdv_vpx3225d_write         vpx3225d_write
#define rdv_vpx3225d_read          vpx3225d_read
#define rdv_vpx3225d_stop          vpx3225d_stop
#define rdv_vpx3225d_field         vpx3225d_field
#define rdv_vpx3225d_output        vpx3225d_output
#define rdv_vpx3225d_scanning      vpx3225d_scanning
#define rdv_vpx3225d_50hz          vpx3225d_50hz
#define rdv_vpx3225d_window_active vpx3225d_window_active
#define rdv_vpx3225d_vbi_lines     vpx3225d_vbi_lines
#define rdv_vpx3225d_row           vpx3225d_row

#endif
