/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-217, RDV-EVID-218: VPX 3225D video pixel decoder interface.
 */
#ifndef RDV2X_VPX3225D_H
#define RDV2X_VPX3225D_H

#include <stdbool.h>
#include <stdint.h>

#define RDV_VPX3225D_ADDRESS 0x43u
#define RDV_VPX3225D_MAX_WIDTH 864u

typedef struct rdv_vpx_window {
    uint16_t first_line, lines_in, lines_out;
    uint16_t left, width, scaled_width;
    uint8_t disabled_fields;
    bool decimate, swap_chroma;
    uint16_t contrast;
    int16_t brightness;
    unsigned source_width;
    uint32_t luma_phase[RDV_VPX3225D_MAX_WIDTH];
    uint32_t chroma_phase[RDV_VPX3225D_MAX_WIDTH / 2u];
} rdv_vpx_window;

typedef struct rdv_vpx3225d {
    uint16_t fp[0x180];
    uint8_t direct[256];
    uint16_t fp_read_addr, fp_write_addr;
    uint16_t word;
    uint8_t subaddress, byte_index;
    bool addressed, signal, pal, odd;
    rdv_vpx_window window[2];
    uint16_t vbi_start[2], vbi_end[2];
    uint8_t vbi_control;
    uint8_t timing_mode;
    bool standard_50hz, output_frame;
    uint16_t decimation_frames, decimation_phase;
} rdv_vpx3225d;

void rdv_vpx3225d_reset(rdv_vpx3225d *vpx);
void rdv_vpx3225d_start(rdv_vpx3225d *vpx, bool read);
bool rdv_vpx3225d_write(rdv_vpx3225d *vpx, uint8_t byte);
uint8_t rdv_vpx3225d_read(rdv_vpx3225d *vpx);
void rdv_vpx3225d_stop(rdv_vpx3225d *vpx);
void rdv_vpx3225d_field(rdv_vpx3225d *vpx, bool signal, bool pal, bool odd);
bool rdv_vpx3225d_output(const rdv_vpx3225d *vpx);
bool rdv_vpx3225d_scanning(const rdv_vpx3225d *vpx);
bool rdv_vpx3225d_50hz(const rdv_vpx3225d *vpx);
bool rdv_vpx3225d_window_active(const rdv_vpx3225d *vpx, unsigned index, bool odd);
unsigned rdv_vpx3225d_vbi_lines(const rdv_vpx3225d *vpx, bool odd,
                                unsigned active_start, bool *blanked);
/* src is an even-width active UYVY line. dst holds width * 2 bytes. */
void rdv_vpx3225d_row(rdv_vpx3225d *vpx, unsigned index,
                      const uint8_t *src, unsigned src_width, uint8_t *dst);

#endif
