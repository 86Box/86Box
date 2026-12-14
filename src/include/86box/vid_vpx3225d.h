/* SPDX-License-Identifier: GPL-2.0-or-later
 * Shared Micronas VPX 3225D video pixel decoder interface.
 */
#ifndef EMU_VID_VPX3225D_H
#define EMU_VID_VPX3225D_H

#include <stdbool.h>
#include <stdint.h>

#include <86box/vid_video_input.h>

#define VPX3225D_DEFAULT_ADDRESS 0x43u
#define VPX3225D_MAX_WIDTH       864u
#define VPX3225D_MAX_FIELD_LINES 313u

#ifdef __cplusplus
extern "C" {
#endif

typedef enum vpx_model_t {
    VPX_MODEL_3225D = 0,
    VPX_MODEL_3220A = 1
} vpx_model_t;

typedef struct vpx3225d_window_t {
    uint16_t first_line, lines_in, lines_out;
    uint16_t left, width, scaled_width;
    uint8_t  disabled_fields;
    bool     decimate, swap_chroma;
    uint16_t contrast;
    int16_t  brightness;
    unsigned source_width;
    uint32_t luma_phase[VPX3225D_MAX_WIDTH];
    uint32_t chroma_phase[VPX3225D_MAX_WIDTH / 2u];
} vpx3225d_window_t;

typedef struct vpx3225d_t {
    vpx_model_t       model;
    uint16_t          fp[0x180];
    uint8_t           direct[256];
    uint16_t          fp_read_addr, fp_write_addr;
    uint16_t          word;
    uint8_t           subaddress, byte_index;
    bool              addressed, signal, pal, odd;
    video_input_standard_t input_standard;
    vpx3225d_window_t window[2];
    uint16_t          vbi_start[2], vbi_end[2];
    uint8_t           vbi_control;
    uint8_t           timing_mode;
    bool              standard_50hz, output_frame;
    uint16_t          decimation_frames, decimation_phase;
} vpx3225d_t;

typedef struct vpx3225d_field_line_t {
    const uint8_t *data;
    unsigned       bytes;
    bool           blanked;
} vpx3225d_field_line_t;

void     vpx3225d_reset_model(vpx3225d_t *vpx, vpx_model_t model);
void     vpx3225d_reset(vpx3225d_t *vpx);
void     vpx3225d_start(vpx3225d_t *vpx, bool read);
bool     vpx3225d_write(vpx3225d_t *vpx, uint8_t byte);
uint8_t  vpx3225d_read(vpx3225d_t *vpx);
void     vpx3225d_stop(vpx3225d_t *vpx);
void     vpx3225d_field(vpx3225d_t *vpx, bool signal, video_input_standard_t standard, bool odd);
unsigned vpx3225d_luma_input(const vpx3225d_t *vpx);
bool     vpx3225d_output(const vpx3225d_t *vpx);
bool     vpx3225d_scanning(const vpx3225d_t *vpx);
bool     vpx3225d_50hz(const vpx3225d_t *vpx);
bool     vpx3225d_window_active(const vpx3225d_t *vpx, unsigned index, bool odd);
unsigned vpx3225d_vbi_lines(const vpx3225d_t *vpx, bool odd,
                            unsigned active_start, bool *blanked);
/* src is an even-width active UYVY line. dst holds width * 2 bytes. */
void vpx3225d_row(vpx3225d_t *vpx, unsigned index,
                  const uint8_t *src, unsigned src_width, uint8_t *dst);

/* 86Box I2C & field-assembly helpers (implemented in vid_vpx3225d_i2c.c). */
void     vpx3225d_i2c_attach(void *i2c_bus, uint8_t addr7, vpx3225d_t *vpx);
void     vpx3225d_i2c_detach(void *i2c_bus, uint8_t addr7, vpx3225d_t *vpx);
unsigned vpx3225d_build_field(vpx3225d_t *vpx, bool odd,
                              const uint8_t *frame, unsigned frame_width,
                              unsigned frame_height, unsigned frame_stride,
                              bool pal, uint8_t *scratch_pixels,
                              vpx3225d_field_line_t *lines, unsigned max_lines);

#ifdef __cplusplus
}
#endif

#endif /* EMU_VID_VPX3225D_H */
