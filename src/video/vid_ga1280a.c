/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          I-O DATA GA-1280A C-bus graphics accelerator emulation.
 *
 *          Based on the GA-1280A emulation of Neetan
 *          (https://github.com/neetandev/neetan) in its C++ version from
 *          Neko Project 21/W rev. 108 (wab/ga1280a.cpp), which extends it
 *          for the HGA drivers and Windows 3.1. Neetan's was made from the
 *          DOS and Windows 3.1 drivers and the board's SDK, so registers
 *          whose function no software shows are only stored.
 *
 *          The board has 2 MB of VRAM and a RAMDAC with a hardware cursor,
 *          whose registers the drivers use as the Brooktree Bt485's.
 *          It answers at I/O ports xxD8h-xxDBh, where xx (01h-1Fh) is the
 *          register selector, and in memory at:
 *
 *            C0000h-E7FFFh  VRAM window of 16 to 128 KB, placed by WBA1 or
 *                           WBA2, with the registers mapped into it
 *            F00000h        64 KB flat aperture for protected mode drivers
 *            xx0000h        registers for I-O DATA's Windows 95 driver, placed
 *                           by register 0Fh (F10000h)
 *
 *          Acceleration commands complete at once: the status register has
 *          no known busy bit and the engine's speed is not documented.
 *
 * Copyright (c) 2026 neetan developer team.
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice,
 *    this list of conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice,
 *    this list of conditions and the following disclaimer in the documentation
 *    and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors
 *    may be used to endorse or promote products derived from this software
 *    without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/timer.h>
#include <86box/video.h>
#include <86box/vid_pc98_wab.h>
#include <86box/plat_unused.h>

#ifdef ENABLE_GA1280A_LOG
int ga1280a_do_log = ENABLE_GA1280A_LOG;

static void
ga1280a_log(const char *fmt, ...)
{
    va_list ap;

    if (ga1280a_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define ga1280a_log(fmt, ...)
#endif

static const uint8_t ga1280a_id_stream[16] = { '.', 'O', ' ', 'D', 'A', 'T', 'A', ' ', 'D', 'E', 'V', 'I', 'C', 'E', ' ', 'I' };

enum {
    DEFAULT_GAPORT               = 0x00D8,
    GA1280A_MAX_VISIBLE_WIDTH    = 1600,
    GA1280A_MAX_VISIBLE_HEIGHT   = 1024,
    GA1280A_MAX_PIXEL_MAP_WIDTH  = 2048,
    GA1280A_MAX_PIXEL_MAP_HEIGHT = 2048,
    DEFAULT_WIDTH                = 640,
    DEFAULT_HEIGHT               = 480,
    FULL_COLOR_WIDTH             = 512,
    FULL_COLOR_HEIGHT            = 480,
    CURSOR_MASK_BYTES            = 128,
    CURSOR_PATTERN_BYTES         = CURSOR_MASK_BYTES * 2,
    CURSOR64_PLANE_BYTES         = 512,
    TILE_PATTERN_WORDS           = 8,
    ROP_PATTERN_ROWS             = 8,
    GA1280A_VRAM_BYTES           = 2 * 1024 * 1024,

    SELECTOR_INDEX       = 0x00,
    SELECTOR_SRW         = 0x01,
    SELECTOR_SRR         = 0x02,
    SELECTOR_WPM         = 0x03,
    SELECTOR_WBM         = 0x05,
    SELECTOR_PRS         = 0x06,
    SELECTOR_RPE         = 0x07,
    SELECTOR_COL         = 0x09,
    SELECTOR_TILE        = 0x0B,
    SELECTOR_ROT         = 0x0D,
    SELECTOR_MOD         = 0x0E,
    SELECTOR_RWBA        = 0x0F,
    SELECTOR_FCOL        = 0x10,
    SELECTOR_BCOL_PMW    = 0x12,
    SELECTOR_PMH         = 0x13,
    SELECTOR_MIX         = 0x14,
    SELECTOR_CWB_UNKNOWN = 0x15,
    SELECTOR_WBA1        = 0x16,
    SELECTOR_WBA2        = 0x17,
    SELECTOR_VDAC_ARW_RS = 0x18,
    SELECTOR_VDAC_ARR    = 0x19,
    SELECTOR_VDAC_CPR    = 0x1A,
    SELECTOR_VDAC_MSK    = 0x1B,
    SELECTOR_SYSTEM_PDT  = 0x1C,
    SELECTOR_STATUS_SSV  = 0x1D,
    SELECTOR_CRTC_POP1   = 0x1E,
    SELECTOR_CRTC_POP2   = 0x1F,

    OFFSET_BASE          = 0,
    OFFSET_BASE_PLUS_ONE = 1,
    OFFSET_PLUS_TWO      = 2,
    OFFSET_PLUS_THREE    = 3,

    FIXED_WINDOW_PORT                             = 0x1600,
    COMPATIBILITY_MAPPED_REGISTER_BASE_OFFSET     = 0x1F00,
    COMPATIBILITY_MAPPED_REGISTER_PLUS_TWO_OFFSET = 0x1F40,
    MAPPED_REGISTER_APERTURE_BYTES                = 0x40,
    WBA_LOW_BYTE_SEGMENT_MASK                     = 0x00FE,

    CONVENTIONAL_WINDOW_BASE  = 0x000C0000,
    CONVENTIONAL_WINDOW_BYTES = 0x30000,
    /* Above this the fourth graphics plane can be, and then the BIOS ROM. */
    E_PLANE_WINDOW_BASE = 0x000E0000,
    E_PLANE_WINDOW_END  = 0x000E8000,
    FLAT_APERTURE_BASE  = 0x00F00000,
    FLAT_APERTURE_BYTES = 0x10000,

    /* Register 0Fh: address bits 23-16 in bits 11-4, as WBA1 has them. */
    RWBA_ENABLE           = 0x8000,
    RWBA_ADDRESS_MASK     = 0x0FF0,
    REGISTER_WINDOW_BYTES = 0x10000,

    CRTC_INDEX_HORIZONTAL_TOTAL        = 0x00,
    CRTC_INDEX_VERTICAL_TOTAL          = 0x10,
    CRTC_INDEX_VERTICAL_DISPLAY_END    = 0x12,
    CRTC_INDEX_VSYNC_STATUS            = 0x1F,
    CRTC_INDEX_GA1280_VSYNC_STATUS     = 0x3F,
    CRTC_INDEX_GA1280_VSYNC_STATUS_ALT = 0x3E,
    CRTC_INDEX_DISPLAY_START_LOW       = 0x30,
    CRTC_INDEX_DISPLAY_START_MID       = 0x31,
    CRTC_INDEX_DISPLAY_START_HIGH      = 0x32,
    CRTC_BIT_VSYNC_ACTIVE              = 0x02,
    CRTC_BIT_GA1280_VSYNC_ACTIVE       = 0x0400,

    HOST_WRITE_PIXEL_MASK_MODE   = 0x01,
    HOST_WRITE_ROTATE_WORD_MODE  = 0x02,
    HOST_WRITE_COLOR_EXPAND_MODE = 0x04,

    OPCODE_SOLID_RECTANGLE                           = 0x6FE8,
    OPCODE_ROP_SOLID_RECTANGLE_FOREGROUND            = 0x4AE8,
    OPCODE_ROP_SOLID_RECTANGLE_ALTERNATE             = 0x42F8,
    OPCODE_HGA_ROP_SOLID_RECTANGLE_FOREGROUND        = 0x6AE8,
    OPCODE_ROP_RECTANGLE_FOREGROUND                  = 0x6A28,
    OPCODE_DSTPHASE_ROP_RECTANGLE_FOREGROUND         = 0x4A28,
    OPCODE_SOLID_RECTANGLE_SOURCE                    = 0x4FE8,
    OPCODE_SOLID_RECTANGLE_ALTERNATE                 = 0x4FF8,
    OPCODE_HOST_COLOR_EXPAND                         = 0x0AC8,
    OPCODE_TILED_RECTANGLE                           = 0x50E8,
    OPCODE_IMAGE_RESTORE                             = 0x45E8,
    OPCODE_IMAGE_RESTORE_ALTERNATE                   = 0x45F8,
    OPCODE_HGA_ROP_IMAGE_RESTORE                     = 0x4528,
    OPCODE_PATTERN_EXPAND_RECTANGLE                  = 0x4688,
    OPCODE_OPAQUE_PATTERN_EXPAND_RECTANGLE           = 0x4A88,
    OPCODE_OPAQUE_PATTERN_EXPAND_RECTANGLE_ALTERNATE = 0x4AF8,
    OPCODE_PIXEL_READ                                = 0x20E8,
    OPCODE_COLOR_COMPARE_READ                        = 0x2FE8,
    OPCODE_SHORT_STROKE                              = 0x0A50,
    OPCODE_SHORT_STROKE_ALTERNATE                    = 0x0AF0,
    OPCODE_HGA_COPY_RECTANGLE_BASE                   = 0x6028,
    OPCODE_HGA_COPY_RECTANGLE_ALT_BASE               = 0x6008,
    OPCODE_COPY_RECTANGLE_BASE                       = 0x60E8,
    OPCODE_SOLID_LINE_BASE                           = 0x1FE8,
    OPCODE_STYLED_LINE_BASE                          = 0x1348,
    OPCODE_ROP_LINE_BASE                             = 0x1A48,
    OPCODE_HGA_ROP_LINE_BASE                         = 0x1A58,

    DIRECTION_Y_MAJOR                          = 0x01,
    DIRECTION_DESCENDING_Y                     = 0x02,
    DIRECTION_DESCENDING_X                     = 0x04,
    MIX_XOR                                    = 0x06,
    MIX_DESTINATION                            = 0x0A,
    MIX_SOURCE                                 = 0x0C,
    CLIP_CONTROL_ENABLE                        = 0x0001,
    CLIP_CONTROL_OUTSIDE                       = 0x0002,
    POP1_SCANLINE_PIXEL_READ                   = 0x3000,
    INDEXED_IMAGE_RESTORE_ROW_ALIGNMENT        = 4,
    DIRECT_COLOR16_IMAGE_RESTORE_ROW_ALIGNMENT = 2,
    PIXEL_READ_WORD_WIDTH                      = 16,
    TILE_WIDTH                                 = 8,
    TILE_HEIGHT                                = 8
};

/* Register aperture pages of a closed window: two per 16 KB of C0000h-EFFFFh. */
#define GA1280A_CLOSED_MAPS 24

enum {
    PLANE_INDEXED8,
    PLANE_DIRECTCOLOR16,
    PLANE_FULLCOLOR24
};

enum {
    WINSIZE_DISABLED,
    WINSIZE_16K,
    WINSIZE_32K,
    WINSIZE_64K,
    WINSIZE_128K
};

enum {
    STREAM_INACTIVE,
    STREAM_IMAGE_RESTORE,
    STREAM_PIXEL_READ,
    STREAM_PATTERN_EXPAND
};

enum {
    PIXEL_MIX_SOURCE,
    PIXEL_MIX_XOR
};

typedef struct ga1280a_image_restore_t {
    uint32_t x;
    uint32_t y;
    uint32_t width;
    uint32_t height;
    uint32_t pixel_index;
    uint32_t input_column;
    uint32_t input_row;
    uint8_t  byte_phase;
    uint8_t  byte_accumulator[3];
    bool     xor_pixels;
    uint8_t  direction;
    bool     has_rop;
    uint8_t  rop;
} ga1280a_image_restore_t;

typedef struct ga1280a_pixel_read_t {
    uint32_t x;
    uint32_t y;
    uint32_t width;
    uint32_t height;
    uint32_t row;
    uint32_t column;
    bool     compare;
} ga1280a_pixel_read_t;

typedef struct ga1280a_pattern_expand_t {
    uint32_t x;
    uint32_t y;
    uint32_t width;
    uint32_t height;
    uint32_t row;
    uint32_t column;
    uint8_t  word_phase;
    uint16_t source_word;
    uint32_t foreground_color;
    uint32_t background_color;
    uint8_t  foreground_mix;
    uint8_t  background_mix;
    bool     opaque;
} ga1280a_pattern_expand_t;

/* Refresh rates of GAINIT's screen modes, by CRTC registers 00h and 10h. */
static const struct {
    uint16_t h;
    uint16_t v;
    uint16_t hz;
} mode_refresh_table[] = {
    { 0x009D, 0x032E, 86 },
    { 0x0063, 0x020B, 60 },
    { 0x0069, 0x01B6, 56 },
    { 0x007F, 0x026F, 56 },
    { 0x00A7, 0x0324, 60 },
    { 0x00A5, 0x0324, 70 },
    { 0x00A6, 0x0332, 80 },
    { 0x0082, 0x0298, 72 },
    { 0x0067, 0x0206, 72 },
    { 0x00CA, 0x03F6, 60 },
    { 0x00CC, 0x03DC, 66 },
    { 0x0067, 0x01EE, 51 },
    { 0x0087, 0x01EE, 52 },
    { 0x0079, 0x01EE, 52 },
    { 0x00D1, 0x042B, 60 },
    { 0x008C, 0x0236, 56 },
    { 0x0106, 0x046C, 90 },
    { 0x00A6, 0x020B, 60 },
    { 0x0100, 0x041D, 60 }
};

typedef struct ga1280a_mmio_t {
    bool     host_window_enabled;
    uint32_t host_window_base;
    uint32_t host_window_bytes;

    bool     closed_mapped_register_enabled;
    uint32_t closed_mapped_register_base;
    uint32_t closed_mapped_register_mask;

    uint32_t flat_window_bytes;

    int      mapped_register_window_size;
    uint32_t mapped_register_window_bytes;
    bool     mapped_register_aperture_enabled;
} ga1280a_mmio_t;

static const video_timings_t timing_ga1280a = {
    .type = VIDEO_ISA, .write_b = 3, .write_w = 3, .write_l = 6, .read_b = 8, .read_w = 8, .read_l = 12
};

/* The address ranges the board currently answers. */
typedef struct ga1280a_decode_t {
    uint32_t window_base;
    uint32_t window_size;
    uint32_t e_plane_base;
    uint32_t e_plane_size;
    uint32_t closed_stride;
    uint32_t register_base;
    bool     e_plane_closed;
    bool     flat;
} ga1280a_decode_t;

typedef struct ga1280a_t {
    uint8_t  id_stream_cursor;
    uint16_t index;
    uint16_t srw;
    uint16_t srr;
    uint16_t wpm;
    uint16_t wbm;
    uint8_t  prs;
    uint8_t  prs_high;
    uint8_t  rpe;
    uint8_t  rpe_high;
    uint16_t col;
    uint16_t tile;
    uint16_t tile_pattern[TILE_PATTERN_WORDS];
    uint8_t  tile_pattern_count;
    uint8_t  tile_write_index;
    uint8_t  tile_read_index;
    uint8_t  rop_pattern[ROP_PATTERN_ROWS];
    uint8_t  rop_pattern_index;
    uint8_t  rot;
    uint8_t  rot_high;
    uint8_t  mod1;
    uint8_t  mod2;
    uint16_t fcol;
    uint16_t bcol;
    uint8_t  fmix;
    uint8_t  bmix;
    uint16_t cwb;
    uint16_t clip_sx;
    uint16_t clip_sy;
    uint16_t clip_ex;
    uint16_t clip_ey;
    bool     clip_enabled;
    bool     clip_outside;
    uint16_t wba1;
    int      last_wba1_window_size;
    uint16_t wba2;
    uint8_t  palette_index_write;
    uint8_t  palette_index_read;
    uint8_t  palette_rgb_phase;
    uint8_t  palette[256][3];
    uint8_t  vdac_mask;
    uint8_t  vdac_rs;
    uint8_t  vdac_command[4];
    uint8_t  cursor_color_index;
    uint8_t  cursor_color_rgb_phase;
    uint8_t  cursor_colors[2][3];
    uint16_t cursor_pattern_index;
    union {
        uint8_t cursor_pattern[CURSOR_MASK_BYTES * 2];
        struct {
            uint8_t cursor_xor_pattern[CURSOR_MASK_BYTES];
            uint8_t cursor_and_pattern[CURSOR_MASK_BYTES];
        } planes;
    } cursor;
    uint8_t  cursor64_pattern[CURSOR64_PLANE_BYTES * 2];
    uint16_t cursor64_index;
    uint16_t cursor_x;
    uint16_t cursor_y;
    bool     cursor_visible;
    uint16_t system_register;
    uint8_t  system_auxiliary_register;
    uint8_t  crtc_index;
    uint16_t crtc_registers[128];
    uint32_t active_width;
    uint32_t active_height;
    int      plane_mode;
    uint16_t errs;
    uint16_t k1;
    uint16_t k2;
    uint16_t opd1;
    uint16_t opd2;
    uint16_t lins;
    uint16_t srcx;
    uint16_t srcy;
    uint16_t dstx;
    uint16_t dsty;
    uint16_t pmw;
    uint16_t pmh;
    uint16_t pdt;
    uint16_t pdt_latch[4];
    uint8_t  pdt_read_phase;
    uint8_t  pdt_write_low;
    bool     pdt_write_low_valid;
    bool     indexed8_high_color_mode;
    uint16_t ssv;
    bool     short_stroke;
    uint16_t pop1;
    uint16_t pop2;
    uint16_t rwba;
    uint16_t unknown_sel_14_off2;
    uint8_t  unknown_sel_15_off2;
    uint8_t  full_color_helper_step;
    struct {
        int                      kind;
        ga1280a_image_restore_t  image;
        ga1280a_pixel_read_t     pixel;
        ga1280a_pattern_expand_t pattern;
    } stream;

    /* Everything from here on survives a reset. */
    uint8_t         *vram;
    ga1280a_mmio_t   mmio;
    ga1280a_decode_t decode;
    mem_mapping_t    window_map;
    mem_mapping_t    e_plane_map;
    mem_mapping_t    closed_map[GA1280A_CLOSED_MAPS];
    mem_mapping_t    flat_map;
    mem_mapping_t    register_map;
    video_timing_t   timing;
    monitor_t       *monitor;
    pc_timer_t       timer;
    bool             in_vblank;
    bool             output;
    bool             updated;
} ga1280a_t;

static void ga1280a_update_mappings(ga1280a_t *ga);
static void ga1280a_update_output(ga1280a_t *ga);

static void
ga1280a_mark_updated(ga1280a_t *ga)
{
    ga->updated = true;
}

static void     ga1280a_update_dimensions_from_crtc(ga1280a_t *ga);
static void     ga1280a_update_plane_mode_after_vdac_index_write(ga1280a_t *ga, uint8_t value);
static void     ga1280a_update_plane_mode_after_vdac_mask_write(ga1280a_t *ga, UNUSED(uint8_t value));
static bool     ga1280a_mapped_register_read_byte(ga1280a_t *ga, uint32_t offset, uint8_t *ret);
static bool     ga1280a_mapped_register_write_byte(ga1280a_t *ga, uint32_t offset, uint8_t value);
static bool     ga1280a_mapped_register_read_word(ga1280a_t *ga, uint32_t offset, uint16_t *ret);
static bool     ga1280a_mapped_register_write_word(ga1280a_t *ga, uint32_t offset, uint16_t value);
static bool     ga1280a_write_bit_mask_allows(ga1280a_t *ga, uint32_t x);
static uint32_t ga1280a_read_pixel_color(ga1280a_t *ga, uint32_t x, uint32_t y);
static void     ga1280a_write_pixel_mixed(ga1280a_t *ga, uint32_t x, uint32_t y, uint32_t color, int mix);
static void     ga1280a_write_pixel_rop(ga1280a_t *ga, uint32_t x, uint32_t y, uint32_t source, uint8_t rop);
static void     ga1280a_consume_image_restore_byte(ga1280a_t *ga, uint8_t value);
static void     ga1280a_execute_pattern_expand_rectangle(ga1280a_t *ga, bool opaque);
static void     ga1280a_write_pdt_word(ga1280a_t *ga, uint16_t value);
static uint16_t ga1280a_read_pdt_word(ga1280a_t *ga);
static void     ga1280a_execute_pop2(ga1280a_t *ga, uint16_t opcode);
static void     ga1280a_write_short_stroke(ga1280a_t *ga, uint8_t stroke);
static uint32_t ga1280a_mask_for_active_color(ga1280a_t *ga);
static void     ga1280a_write_pixel_color(ga1280a_t *ga, uint32_t x, uint32_t y, uint32_t color);

static uint32_t
ga1280a_clampu32(uint32_t value, uint32_t minv, uint32_t maxv)
{
    if (value < minv)
        return minv;
    if (value > maxv)
        return maxv;
    return value;
}

static uint32_t
ga1280a_divceil(uint32_t value, uint32_t divisor)
{
    return divisor ? ((value + divisor - 1) / divisor) : 0;
}

static uint32_t
ga1280a_align_up(uint32_t value, uint32_t alignment)
{
    if (alignment <= 1)
        return value;
    return ((value + alignment - 1) / alignment) * alignment;
}

static uint32_t
ga1280a_window_size_bytes(int size)
{
    switch (size) {
        case WINSIZE_16K:
            return 16 * 1024;
        case WINSIZE_32K:
            return 32 * 1024;
        case WINSIZE_64K:
            return 64 * 1024;
        case WINSIZE_128K:
            return 128 * 1024;
        default:
            return 0;
    }
}

static int
ga1280a_window_size_from(uint16_t value)
{
    switch ((value >> 8) & 0x00f0) {
        case 0x20:
            return WINSIZE_16K;
        case 0x30:
            return WINSIZE_32K;
        case 0x40:
            return WINSIZE_64K;
        case 0x50:
            return WINSIZE_128K;
        default:
            return WINSIZE_DISABLED;
    }
}

static uint16_t
ga1280a_window_segment_from(uint16_t value)
{
    if ((value & WBA_LOW_BYTE_SEGMENT_MASK) == 0) {
        return (uint16_t) (((value >> 8) & 0x000f) << 12);
    }
    return (uint16_t) ((value & WBA_LOW_BYTE_SEGMENT_MASK) << 8);
}

static void
ga1280a_rebuild_mmio_cache(ga1280a_t *ga)
{
    int      wba1_size    = ga1280a_window_size_from(ga->wba1);
    int      wba2_size    = ga1280a_window_size_from(ga->wba2);
    int      host_size    = WINSIZE_DISABLED;
    uint16_t host_segment = 0;

    memset(&ga->mmio, 0, sizeof(ga->mmio));

    if (wba1_size != WINSIZE_DISABLED) {
        host_size    = wba1_size;
        host_segment = ga1280a_window_segment_from(ga->wba1);
    } else if (wba2_size != WINSIZE_DISABLED) {
        host_size    = wba2_size;
        host_segment = ga1280a_window_segment_from(ga->wba2);
    }

    if (host_size != WINSIZE_DISABLED) {
        uint32_t bytes = ga1280a_window_size_bytes(host_size);
        if (bytes != 0) {
            ga->mmio.host_window_enabled = true;
            ga->mmio.host_window_base    = ((uint32_t) host_segment) << 4;
            ga->mmio.host_window_bytes   = bytes;
        }
    }

    if (!ga->mmio.host_window_enabled && ga->wba1 == 0) {
        uint32_t bytes = ga1280a_window_size_bytes(ga->last_wba1_window_size);
        if (bytes != 0) {
            ga->mmio.closed_mapped_register_enabled = true;
            ga->mmio.closed_mapped_register_base    = CONVENTIONAL_WINDOW_BASE;
            ga->mmio.closed_mapped_register_mask    = bytes - 1;
        }
    }

    if (wba1_size != WINSIZE_DISABLED) {
        ga->mmio.mapped_register_window_size = wba1_size;
    } else if (ga->wba1 == 0) {
        ga->mmio.mapped_register_window_size = ga->last_wba1_window_size;
    } else {
        ga->mmio.mapped_register_window_size = WINSIZE_DISABLED;
    }
    ga->mmio.mapped_register_window_bytes     = ga1280a_window_size_bytes(ga->mmio.mapped_register_window_size);
    ga->mmio.mapped_register_aperture_enabled = (ga->mod1 == 2) || (ga->mmio.mapped_register_window_size != WINSIZE_DISABLED);

    if ((ga->wba1 & WBA_LOW_BYTE_SEGMENT_MASK) == 0) {
        ga->mmio.flat_window_bytes = ga1280a_window_size_bytes(wba1_size);
    }

    ga1280a_update_mappings(ga);
}

static bool
ga1280a_window_offset(ga1280a_t *ga, uint32_t address, uint32_t *ret)
{
    if ((ga->mod2 & 0x80) == 0)
        return false;
    if (!ga->mmio.host_window_enabled)
        return false;
    uint32_t offset = address - ga->mmio.host_window_base;
    if (offset >= ga->mmio.host_window_bytes)
        return false;
    *ret = offset;
    return true;
}

static bool
ga1280a_mapped_register_offset(ga1280a_t *ga, uint32_t address, uint32_t *ret)
{
    if ((ga->mod2 & 0x80) == 0)
        return false;
    uint32_t offset;
    if (ga1280a_window_offset(ga, address, &offset)) {
        *ret = offset;
        return true;
    }
    if (ga->mmio.host_window_enabled)
        return false;
    if (!ga->mmio.closed_mapped_register_enabled)
        return false;
    offset = address - ga->mmio.closed_mapped_register_base;
    if (offset >= CONVENTIONAL_WINDOW_BYTES)
        return false;
    *ret = offset & ga->mmio.closed_mapped_register_mask;
    return true;
}

static bool
ga1280a_mapped_register_address_at(uint32_t offset, uint32_t base_offset, uint32_t plus_two_offset,
                                   uint8_t *selector, uint8_t *register_offset, uint8_t *byte_offset)
{
    uint32_t aperture_base;
    uint8_t  regoff;
    if (base_offset <= offset && offset < base_offset + MAPPED_REGISTER_APERTURE_BYTES) {
        aperture_base = base_offset;
        regoff        = OFFSET_BASE;
    } else if (plus_two_offset <= offset && offset < plus_two_offset + MAPPED_REGISTER_APERTURE_BYTES) {
        aperture_base = plus_two_offset;
        regoff        = OFFSET_PLUS_TWO;
    } else {
        return false;
    }
    uint32_t relative = offset - aperture_base;
    *selector         = (uint8_t) (relative / 2);
    *register_offset  = regoff;
    *byte_offset      = (uint8_t) (relative & 1);
    return true;
}

static bool
ga1280a_mapped_register_address(ga1280a_t *ga, uint32_t offset, uint8_t *selector, uint8_t *register_offset, uint8_t *byte_offset)
{
    if (ga->mmio.mapped_register_window_size != WINSIZE_DISABLED) {
        if (ga1280a_mapped_register_address_at(offset, COMPATIBILITY_MAPPED_REGISTER_BASE_OFFSET,
                                               COMPATIBILITY_MAPPED_REGISTER_PLUS_TWO_OFFSET,
                                               selector, register_offset, byte_offset)) {
            return true;
        }
    }

    uint32_t size = ga->mmio.mapped_register_window_bytes;
    if (size < 0x100)
        return false;
    uint32_t base = size - 0x100;
    return ga1280a_mapped_register_address_at(offset, base, base + 0x40, selector, register_offset, byte_offset);
}

static bool
ga1280a_mapped_register_aperture_enabled(ga1280a_t *ga)
{
    return ga->mmio.mapped_register_aperture_enabled;
}

static void
ga1280a_write_wba1(ga1280a_t *ga, uint16_t value)
{
    ga->wba1 = value;
    int size = ga1280a_window_size_from(value);
    if (size != WINSIZE_DISABLED && ga1280a_window_segment_from(value) != 0) {
        ga->last_wba1_window_size = size;
    }
    ga1280a_rebuild_mmio_cache(ga);
}

static void
ga1280a_write_wba2(ga1280a_t *ga, uint16_t value)
{
    ga->wba2 = value;
    ga1280a_rebuild_mmio_cache(ga);
}

static bool
ga1280a_decode_port(uint16_t port, uint8_t *selector, uint8_t *offset)
{
    if (FIXED_WINDOW_PORT <= port && port <= FIXED_WINDOW_PORT + 1) {
        *selector = SELECTOR_WBA1;
        *offset   = (uint8_t) (port - FIXED_WINDOW_PORT);
        return true;
    }
    uint8_t sel = (uint8_t) (port >> 8);
    if (sel < 0x01 || sel > 0x1f)
        return false;
    switch (port & 0x00ff) {
        case DEFAULT_GAPORT:
            *offset = OFFSET_BASE;
            break;
        case DEFAULT_GAPORT + 1:
            *offset = OFFSET_BASE_PLUS_ONE;
            break;
        case DEFAULT_GAPORT + 2:
            *offset = OFFSET_PLUS_TWO;
            break;
        case DEFAULT_GAPORT + 3:
            *offset = OFFSET_PLUS_THREE;
            break;
        default:
            return false;
    }
    *selector = sel;
    return true;
}

static bool
ga1280a_word_base_offset(uint8_t offset, uint8_t *base)
{
    switch (offset) {
        case OFFSET_BASE:
        case OFFSET_BASE_PLUS_ONE:
            *base = OFFSET_BASE;
            return true;
        case OFFSET_PLUS_TWO:
        case OFFSET_PLUS_THREE:
            *base = OFFSET_PLUS_TWO;
            return true;
        default:
            return false;
    }
}

static bool
ga1280a_is_high_byte_offset(uint8_t offset)
{
    return (offset & 1) != 0;
}

static uint8_t
ga1280a_status_register(void)
{
    return 0x10 | 0x40 | 0x03;
}

static bool
ga1280a_crtc_matches_full_color_mode(ga1280a_t *ga)
{
    return ga->crtc_registers[0x00] == 0x00a6 && ga->crtc_registers[0x02] == 0x007f && ga->crtc_registers[0x10] == 0x020b && ga->crtc_registers[0x12] == 0x01df && ga->crtc_registers[0x36] == 0x5084;
}

static void
ga1280a_enter_full_color_mode(ga1280a_t *ga)
{
    ga->plane_mode               = PLANE_FULLCOLOR24;
    ga->indexed8_high_color_mode = false;
    ga->active_width             = FULL_COLOR_WIDTH;
    ga->active_height            = FULL_COLOR_HEIGHT;
    ga1280a_update_output(ga);
}

static void
ga1280a_update_full_color_mode_from_crtc(ga1280a_t *ga)
{
    if (ga1280a_crtc_matches_full_color_mode(ga))
        ga1280a_enter_full_color_mode(ga);
}

static void
ga1280a_observe_full_color_helper_write(ga1280a_t *ga, uint8_t selector, uint8_t offset, uint8_t value)
{
    if (!ga1280a_crtc_matches_full_color_mode(ga)) {
        ga->full_color_helper_step = 0;
        return;
    }

    uint8_t esel = 0, eoff = 0, eval = 0;
    switch (ga->full_color_helper_step) {
        case 0:
            esel = SELECTOR_VDAC_ARW_RS;
            eoff = OFFSET_BASE_PLUS_ONE;
            eval = 0x02;
            break;
        case 1:
            esel = SELECTOR_VDAC_ARW_RS;
            eoff = OFFSET_BASE;
            eval = 0x18;
            break;
        case 2:
            esel = SELECTOR_VDAC_ARW_RS;
            eoff = OFFSET_BASE_PLUS_ONE;
            eval = 0x01;
            break;
        case 3:
            esel = SELECTOR_VDAC_MSK;
            eoff = OFFSET_BASE;
            eval = 0x22;
            break;
        case 4:
            esel = SELECTOR_VDAC_ARW_RS;
            eoff = OFFSET_BASE_PLUS_ONE;
            eval = 0x00;
            break;
        case 5:
            esel = SELECTOR_SYSTEM_PDT;
            eoff = OFFSET_BASE;
            eval = 0x03;
            break;
        default:
            ga->full_color_helper_step = 0;
            return;
    }

    if (selector == esel && offset == eoff && value == eval) {
        ga->full_color_helper_step++;
        if (ga->full_color_helper_step == 6) {
            ga1280a_enter_full_color_mode(ga);
            ga->full_color_helper_step = 0;
        }
    } else {
        ga->full_color_helper_step = 0;
    }
}

static uint16_t
ga1280a_crtc_data_word(ga1280a_t *ga, int index)
{
    uint16_t stored = ga->crtc_registers[index & 0x7f];
    bool     vsync  = ga->in_vblank;
    if ((index & 0x7f) == CRTC_INDEX_VSYNC_STATUS) {
        uint16_t masked = (uint16_t) (stored & ~CRTC_BIT_VSYNC_ACTIVE);
        return vsync ? (uint16_t) (masked | CRTC_BIT_VSYNC_ACTIVE) : masked;
    }
    if ((index & 0x7f) == CRTC_INDEX_GA1280_VSYNC_STATUS || (index & 0x7f) == CRTC_INDEX_GA1280_VSYNC_STATUS_ALT) {
        uint16_t masked = (uint16_t) (stored & ~CRTC_BIT_GA1280_VSYNC_ACTIVE);
        return vsync ? (uint16_t) (masked | CRTC_BIT_GA1280_VSYNC_ACTIVE) : masked;
    }
    return stored;
}

static void
ga1280a_write_crtc_data_low_byte(ga1280a_t *ga, int index, uint8_t value)
{
    index &= 0x7f;
    ga->crtc_registers[index] = (uint16_t) ((ga->crtc_registers[index] & 0xff00) | value);
    ga1280a_update_full_color_mode_from_crtc(ga);
    ga1280a_update_dimensions_from_crtc(ga);
}

static void
ga1280a_write_crtc_data_word(ga1280a_t *ga, int index, uint16_t value)
{
    index &= 0x7f;
    ga->crtc_registers[index] = value;
    ga1280a_update_full_color_mode_from_crtc(ga);
    ga1280a_update_dimensions_from_crtc(ga);
}

static uint8_t
ga1280a_read_id_stream(ga1280a_t *ga)
{
    uint8_t value        = ga1280a_id_stream[ga->id_stream_cursor & 0x0f];
    ga->id_stream_cursor = (uint8_t) ((ga->id_stream_cursor + 1) & 0x0f);
    return value;
}
/* Bt485 command registers: 0 has the enable for 3 in bit 7, 1 the pixel
   format, 2 the cursor mode in bits 1-0, and 3 the 64x64 cursor in bit 2 with
   the top of the cursor RAM's address in bits 1-0. */
enum {
    VDAC_COMMAND1_FORMAT_MASK = 0x60,
    VDAC_COMMAND1_16BPP       = 0x20,
    VDAC_COMMAND1_565         = 0x08,
    VDAC_COMMAND2_CURSOR_MASK = 0x03,
    VDAC_COMMAND3_CURSOR64    = 0x04,
    VDAC_COMMAND3_PAGE_MASK   = 0x03
};

static bool
ga1280a_cursor64(const ga1280a_t *ga)
{
    return (ga->vdac_command[3] & VDAC_COMMAND3_CURSOR64) != 0;
}

static bool
ga1280a_cursor_bank(ga1280a_t *ga, uint8_t bank)
{
    return ga->vdac_rs == bank;
}

static uint8_t
ga1280a_read_vdac_arw(ga1280a_t *ga)
{
    if (ga1280a_cursor_bank(ga, 1))
        return ga->cursor_color_index;
    if (ga1280a_cursor_bank(ga, 3))
        return (uint8_t) ga->cursor_x;
    if (ga1280a_cursor_bank(ga, 2))
        return ga->vdac_command[1];
    return ga->palette_index_write;
}

static uint8_t
ga1280a_read_vdac_arr(ga1280a_t *ga)
{
    if (ga1280a_cursor_bank(ga, 3))
        return (uint8_t) (ga->cursor_y >> 8);
    return ga->palette_index_read;
}

static uint8_t
ga1280a_read_palette_component(ga1280a_t *ga)
{
    uint8_t index         = ga->palette_index_read;
    uint8_t phase         = (uint8_t) (ga->palette_rgb_phase % 3);
    uint8_t value         = ga->palette[index][phase];
    ga->palette_rgb_phase = (uint8_t) ((ga->palette_rgb_phase + 1) % 3);
    if (ga->palette_rgb_phase == 0)
        ga->palette_index_read++;
    return value;
}

static uint8_t
ga1280a_read_cursor_color_component(ga1280a_t *ga)
{
    uint8_t index              = (uint8_t) (ga->cursor_color_index & 1);
    uint8_t phase              = (uint8_t) (ga->cursor_color_rgb_phase % 3);
    uint8_t value              = ga->cursor_colors[index][phase];
    ga->cursor_color_rgb_phase = (uint8_t) ((ga->cursor_color_rgb_phase + 1) % 3);
    if (ga->cursor_color_rgb_phase == 0)
        ga->cursor_color_index = (uint8_t) ((ga->cursor_color_index + 1) & 1);
    return value;
}

static uint8_t
ga1280a_read_vdac_cpr(ga1280a_t *ga)
{
    if (ga1280a_cursor_bank(ga, 1))
        return ga1280a_read_cursor_color_component(ga);
    if (ga1280a_cursor_bank(ga, 3))
        return (uint8_t) (ga->cursor_x >> 8);
    if (ga1280a_cursor_bank(ga, 2))
        return ga->vdac_command[2];
    return ga1280a_read_palette_component(ga);
}

static uint8_t
ga1280a_read_vdac_msk(ga1280a_t *ga)
{
    if (ga1280a_cursor_bank(ga, 3))
        return (uint8_t) ga->cursor_y;
    if (ga1280a_cursor_bank(ga, 1))
        return ga->vdac_command[0];
    if (ga1280a_cursor_bank(ga, 2))
        return ga->vdac_command[3];
    return ga->vdac_mask;
}
static void
ga1280a_write_cursor_pattern_byte(ga1280a_t *ga, uint8_t value)
{
    if (ga1280a_cursor64(ga)) {
        ga->cursor64_pattern[ga->cursor64_index] = value;
        ga->cursor64_index                       = (uint16_t) ((ga->cursor64_index + 1) % sizeof(ga->cursor64_pattern));
        ga1280a_mark_updated(ga);
        return;
    }

    uint16_t index = (uint16_t) (ga->cursor_pattern_index % CURSOR_PATTERN_BYTES);
    if (index < CURSOR_MASK_BYTES)
        ga->cursor.planes.cursor_xor_pattern[index] = value;
    else
        ga->cursor.planes.cursor_and_pattern[index - CURSOR_MASK_BYTES] = value;
    ga->cursor_pattern_index = (uint16_t) ((ga->cursor_pattern_index + 1) % CURSOR_PATTERN_BYTES);
    ga1280a_mark_updated(ga);
}

static void
ga1280a_write_cursor_color_component(ga1280a_t *ga, uint8_t value)
{
    uint8_t index                   = (uint8_t) (ga->cursor_color_index & 1);
    uint8_t phase                   = (uint8_t) (ga->cursor_color_rgb_phase % 3);
    ga->cursor_colors[index][phase] = value;
    ga->cursor_color_rgb_phase      = (uint8_t) ((ga->cursor_color_rgb_phase + 1) % 3);
    if (ga->cursor_color_rgb_phase == 0)
        ga->cursor_color_index = (uint8_t) ((ga->cursor_color_index + 1) & 1);
    ga1280a_mark_updated(ga);
}

static void
ga1280a_write_palette_component(ga1280a_t *ga, uint8_t value)
{
    uint8_t index             = ga->palette_index_write;
    uint8_t phase             = (uint8_t) (ga->palette_rgb_phase % 3);
    ga->palette[index][phase] = value;
    ga->palette_rgb_phase     = (uint8_t) ((ga->palette_rgb_phase + 1) % 3);
    if (ga->palette_rgb_phase == 0)
        ga->palette_index_write++;
    ga1280a_mark_updated(ga);
}

static void
ga1280a_write_vdac_rs(ga1280a_t *ga, uint8_t value)
{
    ga->vdac_rs = value;
    if (value == 1)
        ga->cursor_color_rgb_phase = 0;
    if (value == 2) {
        ga->cursor_pattern_index = 0;
        ga->cursor64_index       = (uint16_t) ((ga->vdac_command[3] & VDAC_COMMAND3_PAGE_MASK) << 8);
    }
    ga1280a_observe_full_color_helper_write(ga, SELECTOR_VDAC_ARW_RS, OFFSET_BASE_PLUS_ONE, value);
}

static void
ga1280a_write_vdac_arw(ga1280a_t *ga, uint8_t value)
{
    if (ga1280a_cursor_bank(ga, 1)) {
        ga->cursor_color_index     = (uint8_t) (value & 1);
        ga->cursor_color_rgb_phase = 0;
        return;
    }
    if (ga1280a_cursor_bank(ga, 3)) {
        ga->cursor_x = (uint16_t) ((ga->cursor_x & 0xff00) | value);
        ga1280a_mark_updated(ga);
        return;
    }
    if (ga1280a_cursor_bank(ga, 2)) {
        ga->vdac_command[1] = value;
        ga1280a_mark_updated(ga);
    } else {
        ga->palette_index_write = value;
        ga->palette_rgb_phase   = 0;
    }
    ga1280a_update_plane_mode_after_vdac_index_write(ga, value);
    ga1280a_observe_full_color_helper_write(ga, SELECTOR_VDAC_ARW_RS, OFFSET_BASE, value);
}

static void
ga1280a_write_vdac_arr(ga1280a_t *ga, uint8_t value)
{
    if (ga1280a_cursor_bank(ga, 2)) {
        ga1280a_write_cursor_pattern_byte(ga, value);
        return;
    }
    if (ga1280a_cursor_bank(ga, 3)) {
        ga->cursor_y       = (uint16_t) ((ga->cursor_y & 0x00ff) | ((uint16_t) value << 8));
        ga->cursor_visible = true;
        ga1280a_mark_updated(ga);
        return;
    }
    ga->palette_index_read = value;
    ga->palette_rgb_phase  = 0;
}

static void
ga1280a_write_vdac_cpr(ga1280a_t *ga, uint8_t value)
{
    if (ga1280a_cursor_bank(ga, 1)) {
        ga1280a_write_cursor_color_component(ga, value);
        return;
    }
    if (ga1280a_cursor_bank(ga, 3)) {
        ga->cursor_x = (uint16_t) ((ga->cursor_x & 0x00ff) | ((uint16_t) value << 8));
        ga1280a_mark_updated(ga);
        return;
    }
    if (ga1280a_cursor_bank(ga, 2)) {
        ga->vdac_command[2] = value;
        if (!(value & VDAC_COMMAND2_CURSOR_MASK))
            ga->cursor_visible = false;
        ga1280a_mark_updated(ga);
        return;
    }
    ga1280a_write_palette_component(ga, value);
}

static void
ga1280a_write_vdac_msk(ga1280a_t *ga, uint8_t value)
{
    if (ga1280a_cursor_bank(ga, 3)) {
        ga->cursor_y = (uint16_t) ((ga->cursor_y & 0xff00) | value);
        ga1280a_mark_updated(ga);
        return;
    }
    if (ga1280a_cursor_bank(ga, 1))
        ga->vdac_command[0] = value;
    else if (ga1280a_cursor_bank(ga, 2))
        ga->vdac_command[3] = value;
    else
        ga->vdac_mask = value;
    ga1280a_update_plane_mode_after_vdac_mask_write(ga, value);
    ga1280a_observe_full_color_helper_write(ga, SELECTOR_VDAC_MSK, OFFSET_BASE, value);
    ga1280a_mark_updated(ga);
}

static uint16_t
ga1280a_read_tile_word(ga1280a_t *ga)
{
    int count = ga->tile_pattern_count;
    if (count <= 0)
        return ga->tile;
    int      index = ga->tile_read_index % TILE_PATTERN_WORDS;
    uint16_t value = ga->tile_pattern[index];
    if (count == TILE_PATTERN_WORDS)
        ga->tile_read_index = (uint8_t) ((index + 1) % TILE_PATTERN_WORDS);
    else
        ga->tile_read_index = (uint8_t) ((index + 1) % count);
    return value;
}

static void
ga1280a_write_tile_word(ga1280a_t *ga, uint16_t value)
{
    ga->tile                = value;
    int index               = ga->tile_write_index % TILE_PATTERN_WORDS;
    ga->tile_pattern[index] = value;
    if (ga->tile_pattern_count < TILE_PATTERN_WORDS)
        ga->tile_pattern_count++;
    ga->tile_write_index = (uint8_t) ((ga->tile_write_index + 1) % TILE_PATTERN_WORDS);
    ga->tile_read_index  = (ga->tile_pattern_count == TILE_PATTERN_WORDS) ? ga->tile_write_index : 0;
}

static void
ga1280a_reset_rop_pattern_stream(ga1280a_t *ga, uint8_t value)
{
    ga->unknown_sel_15_off2 = value;
    ga->rop_pattern_index   = (uint8_t) (value & 0x07);
}

static void
ga1280a_write_rop_pattern_byte(ga1280a_t *ga, uint8_t value)
{
    int index              = ga->rop_pattern_index % ROP_PATTERN_ROWS;
    ga->rop_pattern[index] = value;
    ga->rop_pattern_index  = (uint8_t) ((ga->rop_pattern_index + 1) % ROP_PATTERN_ROWS);
}

static void
ga1280a_write_rop_pattern_word(ga1280a_t *ga, uint16_t value)
{
    ga->unknown_sel_14_off2 = value;
    ga1280a_write_rop_pattern_byte(ga, (uint8_t) value);
    ga1280a_write_rop_pattern_byte(ga, (uint8_t) (value >> 8));
}

static bool
ga1280a_read_word(ga1280a_t *ga, uint8_t selector, uint8_t offset, uint16_t *ret)
{
    switch ((selector << 8) | offset) {
        case (SELECTOR_INDEX << 8) | OFFSET_BASE:
            *ret = ga->index;
            return true;
        case (SELECTOR_SRW << 8) | OFFSET_BASE:
            *ret = ga->srw;
            return true;
        case (SELECTOR_SRR << 8) | OFFSET_BASE:
            *ret = ga->srr;
            return true;
        case (SELECTOR_WPM << 8) | OFFSET_BASE:
            *ret = ga->wpm;
            return true;
        case (SELECTOR_WBM << 8) | OFFSET_BASE:
            *ret = ga->wbm;
            return true;
        case (SELECTOR_PRS << 8) | OFFSET_BASE:
            *ret = (uint16_t) (ga->prs | (ga->prs_high << 8));
            return true;
        case (SELECTOR_RPE << 8) | OFFSET_BASE:
            *ret = (uint16_t) (ga->rpe | (ga->rpe_high << 8));
            return true;
        case (SELECTOR_COL << 8) | OFFSET_BASE:
            *ret = ga->col;
            return true;
        case (SELECTOR_TILE << 8) | OFFSET_BASE:
            *ret = ga1280a_read_tile_word(ga);
            return true;
        case (SELECTOR_RWBA << 8) | OFFSET_BASE:
            *ret = ga->rwba;
            return true;
        case (SELECTOR_FCOL << 8) | OFFSET_BASE:
            *ret = ga->fcol;
            return true;
        case (SELECTOR_BCOL_PMW << 8) | OFFSET_BASE:
            *ret = ga->bcol;
            return true;
        case (SELECTOR_MIX << 8) | OFFSET_BASE:
            *ret = (uint16_t) (ga->fmix | (ga->bmix << 8));
            return true;
        case (SELECTOR_CWB_UNKNOWN << 8) | OFFSET_BASE:
            *ret = ga->cwb;
            return true;
        case (SELECTOR_WBA1 << 8) | OFFSET_BASE:
            *ret = ga->wba1;
            return true;
        case (SELECTOR_WBA2 << 8) | OFFSET_BASE:
            *ret = ga->wba2;
            return true;
        /* I-O DATA's Windows 95 driver reads WBA1 with a 32-bit IN and takes
           the window for closed when all of it is 0. */
        case (SELECTOR_WBA1 << 8) | OFFSET_PLUS_TWO:
            *ret = 0;
            return true;
        case (SELECTOR_SYSTEM_PDT << 8) | OFFSET_BASE:
            *ret = ga->system_register;
            return true;
        case (SELECTOR_CRTC_POP2 << 8) | OFFSET_BASE:
            *ret = ga1280a_crtc_data_word(ga, ga->crtc_index & 0x7f);
            return true;
        case (SELECTOR_STATUS_SSV << 8) | OFFSET_PLUS_TWO:
            *ret = ga->ssv;
            return true;
        case (SELECTOR_CRTC_POP1 << 8) | OFFSET_PLUS_TWO:
            *ret = ga->pop1;
            return true;
        case (SELECTOR_CRTC_POP2 << 8) | OFFSET_PLUS_TWO:
            *ret = ga->pop2;
            return true;
        case (SELECTOR_SYSTEM_PDT << 8) | OFFSET_PLUS_TWO:
            *ret = ga1280a_read_pdt_word(ga);
            return true;
        case (SELECTOR_SRW << 8) | OFFSET_PLUS_TWO:
            *ret = ga->errs;
            return true;
        case (SELECTOR_SRR << 8) | OFFSET_PLUS_TWO:
            *ret = ga->k1;
            return true;
        case (SELECTOR_WPM << 8) | OFFSET_PLUS_TWO:
            *ret = ga->k2;
            return true;
        case (0x04 << 8) | OFFSET_PLUS_TWO:
            *ret = ga->opd1;
            return true;
        case (SELECTOR_WBM << 8) | OFFSET_PLUS_TWO:
            *ret = ga->opd2;
            return true;
        case (SELECTOR_PRS << 8) | OFFSET_PLUS_TWO:
            *ret = ga->lins;
            return true;
        case (0x08 << 8) | OFFSET_PLUS_TWO:
            *ret = ga->srcx;
            return true;
        case (SELECTOR_COL << 8) | OFFSET_PLUS_TWO:
            *ret = ga->srcy;
            return true;
        case (0x0A << 8) | OFFSET_PLUS_TWO:
            *ret = ga->dstx;
            return true;
        case (SELECTOR_TILE << 8) | OFFSET_PLUS_TWO:
            *ret = ga->dsty;
            return true;
        case (SELECTOR_BCOL_PMW << 8) | OFFSET_PLUS_TWO:
            *ret = ga->pmw;
            return true;
        case (SELECTOR_PMH << 8) | OFFSET_PLUS_TWO:
            *ret = ga->pmh;
            return true;
        case (SELECTOR_MIX << 8) | OFFSET_PLUS_TWO:
            *ret = ga->unknown_sel_14_off2;
            return true;
        default:
            return false;
    }
}

static void
ga1280a_write_cwb(ga1280a_t *ga, uint16_t value)
{
    ga->cwb = value;
    switch (value & 0xf000) {
        case 0x0000:
            ga->clip_sy = (uint16_t) (value & 0x0fff);
            break;
        case 0x1000:
            ga->clip_sx = (uint16_t) (value & 0x0fff);
            break;
        case 0x2000:
            ga->clip_ey = (uint16_t) (value & 0x0fff);
            break;
        case 0x3000:
            ga->clip_ex = (uint16_t) (value & 0x0fff);
            break;
        case 0x4000:
            ga->clip_enabled = (value & CLIP_CONTROL_ENABLE) != 0;
            ga->clip_outside = (value & CLIP_CONTROL_OUTSIDE) != 0;
            break;
        default:
            break;
    }
}

static bool
ga1280a_write_word(ga1280a_t *ga, uint8_t selector, uint8_t offset, uint16_t value)
{
    switch ((selector << 8) | offset) {
        case (SELECTOR_INDEX << 8) | OFFSET_BASE:
            ga->index = value;
            break;
        case (SELECTOR_SRW << 8) | OFFSET_BASE:
            ga->srw = value;
            break;
        case (SELECTOR_SRR << 8) | OFFSET_BASE:
            ga->srr = value;
            break;
        case (SELECTOR_WPM << 8) | OFFSET_BASE:
            ga->wpm = value;
            break;
        case (SELECTOR_WBM << 8) | OFFSET_BASE:
            ga->wbm = value;
            break;
        case (SELECTOR_PRS << 8) | OFFSET_BASE:
            ga->prs      = (uint8_t) value;
            ga->prs_high = (uint8_t) (value >> 8);
            break;
        case (SELECTOR_RPE << 8) | OFFSET_BASE:
            ga->rpe      = (uint8_t) value;
            ga->rpe_high = (uint8_t) (value >> 8);
            break;
        case (SELECTOR_COL << 8) | OFFSET_BASE:
            ga->col = value;
            break;
        case (SELECTOR_TILE << 8) | OFFSET_BASE:
            ga1280a_write_tile_word(ga, value);
            break;
        case (SELECTOR_ROT << 8) | OFFSET_BASE:
            ga->rot      = (uint8_t) value;
            ga->rot_high = (uint8_t) (value >> 8);
            break;
        case (SELECTOR_MOD << 8) | OFFSET_BASE:
            ga->mod1 = (uint8_t) value;
            ga->mod2 = (uint8_t) (value >> 8);
            ga1280a_rebuild_mmio_cache(ga);
            ga1280a_update_output(ga);
            break;
        case (SELECTOR_RWBA << 8) | OFFSET_BASE:
            ga->rwba = value;
            ga1280a_update_mappings(ga);
            break;
        case (SELECTOR_FCOL << 8) | OFFSET_BASE:
            ga->fcol = value;
            break;
        case (SELECTOR_BCOL_PMW << 8) | OFFSET_BASE:
            ga->bcol = value;
            break;
        case (SELECTOR_MIX << 8) | OFFSET_BASE:
            ga->fmix = (uint8_t) value;
            ga->bmix = (uint8_t) (value >> 8);
            break;
        case (SELECTOR_CWB_UNKNOWN << 8) | OFFSET_BASE:
            ga1280a_write_cwb(ga, value);
            break;
        case (SELECTOR_WBA1 << 8) | OFFSET_BASE:
            ga1280a_write_wba1(ga, value);
            break;
        case (SELECTOR_WBA2 << 8) | OFFSET_BASE:
            ga1280a_write_wba2(ga, value);
            break;
        case (SELECTOR_SYSTEM_PDT << 8) | OFFSET_BASE:
            ga->system_register = value;
            break;
        case (SELECTOR_CRTC_POP1 << 8) | OFFSET_BASE:
            ga->crtc_index = (uint8_t) value;
            ga1280a_write_crtc_data_low_byte(ga, ga->crtc_index & 0x7f, (uint8_t) (value >> 8));
            break;
        case (SELECTOR_CRTC_POP2 << 8) | OFFSET_BASE:
            ga1280a_write_crtc_data_word(ga, ga->crtc_index & 0x7f, value);
            break;
        case (SELECTOR_SRW << 8) | OFFSET_PLUS_TWO:
            ga->errs = value;
            break;
        case (SELECTOR_SRR << 8) | OFFSET_PLUS_TWO:
            ga->k1 = value;
            break;
        case (SELECTOR_WPM << 8) | OFFSET_PLUS_TWO:
            ga->k2 = value;
            break;
        case (0x04 << 8) | OFFSET_PLUS_TWO:
            ga->opd1 = value;
            break;
        case (SELECTOR_WBM << 8) | OFFSET_PLUS_TWO:
            ga->opd2 = value;
            break;
        case (SELECTOR_PRS << 8) | OFFSET_PLUS_TWO:
            ga->lins = value;
            break;
        case (0x08 << 8) | OFFSET_PLUS_TWO:
            ga->srcx = value;
            break;
        case (SELECTOR_COL << 8) | OFFSET_PLUS_TWO:
            ga->srcy = value;
            break;
        case (0x0A << 8) | OFFSET_PLUS_TWO:
            ga->dstx = value;
            break;
        case (SELECTOR_TILE << 8) | OFFSET_PLUS_TWO:
            ga->dsty = value;
            break;
        case (SELECTOR_MIX << 8) | OFFSET_PLUS_TWO:
            ga1280a_write_rop_pattern_word(ga, value);
            break;
        case (SELECTOR_BCOL_PMW << 8) | OFFSET_PLUS_TWO:
            ga->pmw = value;
            break;
        case (SELECTOR_PMH << 8) | OFFSET_PLUS_TWO:
            ga->pmh = value;
            break;
        case (SELECTOR_SYSTEM_PDT << 8) | OFFSET_PLUS_TWO:
            ga1280a_write_pdt_word(ga, value);
            break;
        case (SELECTOR_STATUS_SSV << 8) | OFFSET_PLUS_TWO:
            ga->ssv = value;
            ga1280a_write_short_stroke(ga, (uint8_t) value);
            ga1280a_write_short_stroke(ga, (uint8_t) (value >> 8));
            break;
        case (SELECTOR_CRTC_POP1 << 8) | OFFSET_PLUS_TWO:
            ga->pop1 = value;
            break;
        case (SELECTOR_CRTC_POP2 << 8) | OFFSET_PLUS_TWO:
            ga->pop2 = value;
            ga1280a_execute_pop2(ga, value);
            break;
        default:
            return false;
    }

    return true;
}

static bool
ga1280a_read_byte(ga1280a_t *ga, uint8_t selector, uint8_t offset, uint8_t *ret)
{
    switch ((selector << 8) | offset) {
        case (SELECTOR_PRS << 8) | OFFSET_BASE:
            *ret = ga->prs;
            return true;
        case (SELECTOR_PRS << 8) | OFFSET_BASE_PLUS_ONE:
            *ret = ga->prs_high;
            return true;
        case (SELECTOR_RPE << 8) | OFFSET_BASE:
            *ret = ga->rpe;
            return true;
        case (SELECTOR_RPE << 8) | OFFSET_BASE_PLUS_ONE:
            *ret = ga->rpe_high;
            return true;
        case (SELECTOR_ROT << 8) | OFFSET_BASE:
            *ret = ga->rot;
            return true;
        case (SELECTOR_ROT << 8) | OFFSET_BASE_PLUS_ONE:
            *ret = ga->rot_high;
            return true;
        case (SELECTOR_MOD << 8) | OFFSET_BASE:
            *ret = ga->mod1;
            return true;
        case (SELECTOR_MOD << 8) | OFFSET_BASE_PLUS_ONE:
            *ret = ga->mod2;
            return true;
        case (SELECTOR_MIX << 8) | OFFSET_BASE:
            *ret = ga->fmix;
            return true;
        case (SELECTOR_MIX << 8) | OFFSET_BASE_PLUS_ONE:
            *ret = ga->bmix;
            return true;
        case (SELECTOR_WBA1 << 8) | OFFSET_BASE:
            *ret = (uint8_t) ga->wba1;
            return true;
        case (SELECTOR_WBA1 << 8) | OFFSET_BASE_PLUS_ONE:
            *ret = (uint8_t) (ga->wba1 >> 8);
            return true;
        case (SELECTOR_VDAC_ARW_RS << 8) | OFFSET_BASE:
            *ret = ga1280a_read_vdac_arw(ga);
            return true;
        case (SELECTOR_VDAC_ARW_RS << 8) | OFFSET_BASE_PLUS_ONE:
            *ret = ga->vdac_rs;
            return true;
        case (SELECTOR_VDAC_ARR << 8) | OFFSET_BASE:
            *ret = ga1280a_read_vdac_arr(ga);
            return true;
        case (SELECTOR_VDAC_CPR << 8) | OFFSET_BASE:
            *ret = ga1280a_read_vdac_cpr(ga);
            return true;
        case (SELECTOR_VDAC_MSK << 8) | OFFSET_BASE:
            *ret = ga1280a_read_vdac_msk(ga);
            return true;
        case (SELECTOR_SYSTEM_PDT << 8) | OFFSET_BASE:
            *ret = (uint8_t) ga->system_register;
            return true;
        case (SELECTOR_SYSTEM_PDT << 8) | OFFSET_BASE_PLUS_ONE:
            *ret = ga->system_auxiliary_register;
            return true;
        case (SELECTOR_STATUS_SSV << 8) | OFFSET_BASE:
            *ret = ga1280a_status_register();
            return true;
        case (SELECTOR_STATUS_SSV << 8) | OFFSET_BASE_PLUS_ONE:
            *ret = ga1280a_read_id_stream(ga);
            return true;
        case (SELECTOR_CRTC_POP1 << 8) | OFFSET_BASE:
            *ret = ga->crtc_index;
            return true;
        case (SELECTOR_CRTC_POP2 << 8) | OFFSET_BASE:
            *ret = (uint8_t) ga1280a_crtc_data_word(ga, ga->crtc_index & 0x7f);
            return true;
        default:
            {
                uint8_t  base;
                uint16_t word;
                if (!ga1280a_word_base_offset(offset, &base))
                    return false;
                if (!ga1280a_read_word(ga, selector, base, &word))
                    return false;
                *ret = ga1280a_is_high_byte_offset(offset) ? (uint8_t) (word >> 8) : (uint8_t) word;
                return true;
            }
    }
}

static bool
ga1280a_write_byte(ga1280a_t *ga, uint8_t selector, uint8_t offset, uint8_t value)
{
    switch ((selector << 8) | offset) {
        case (SELECTOR_PRS << 8) | OFFSET_BASE:
            ga->prs = value;
            break;
        case (SELECTOR_PRS << 8) | OFFSET_BASE_PLUS_ONE:
            ga->prs_high = value;
            break;
        case (SELECTOR_RPE << 8) | OFFSET_BASE:
            ga->rpe = value;
            break;
        case (SELECTOR_RPE << 8) | OFFSET_BASE_PLUS_ONE:
            ga->rpe_high = value;
            break;
        case (SELECTOR_ROT << 8) | OFFSET_BASE:
            ga->rot = value;
            break;
        case (SELECTOR_ROT << 8) | OFFSET_BASE_PLUS_ONE:
            ga->rot_high = value;
            break;
        case (SELECTOR_MOD << 8) | OFFSET_BASE:
            ga->mod1 = value;
            ga1280a_rebuild_mmio_cache(ga);
            ga1280a_update_output(ga);
            break;
        case (SELECTOR_MOD << 8) | OFFSET_BASE_PLUS_ONE:
            ga->mod2 = value;
            ga1280a_rebuild_mmio_cache(ga);
            ga1280a_update_output(ga);
            break;
        case (SELECTOR_MIX << 8) | OFFSET_BASE:
            ga->fmix = value;
            break;
        case (SELECTOR_MIX << 8) | OFFSET_BASE_PLUS_ONE:
            ga->bmix = value;
            break;
        case (SELECTOR_WBA1 << 8) | OFFSET_BASE:
            ga1280a_write_wba1(ga, (uint16_t) ((ga->wba1 & 0xff00) | value));
            break;
        case (SELECTOR_WBA1 << 8) | OFFSET_BASE_PLUS_ONE:
            ga1280a_write_wba1(ga, (uint16_t) ((ga->wba1 & 0x00ff) | ((uint16_t) value << 8)));
            break;
        case (SELECTOR_VDAC_ARW_RS << 8) | OFFSET_BASE:
            ga1280a_write_vdac_arw(ga, value);
            break;
        case (SELECTOR_VDAC_ARW_RS << 8) | OFFSET_BASE_PLUS_ONE:
            ga1280a_write_vdac_rs(ga, value);
            break;
        case (SELECTOR_VDAC_ARR << 8) | OFFSET_BASE:
            ga1280a_write_vdac_arr(ga, value);
            break;
        case (SELECTOR_VDAC_CPR << 8) | OFFSET_BASE:
            ga1280a_write_vdac_cpr(ga, value);
            break;
        case (SELECTOR_VDAC_MSK << 8) | OFFSET_BASE:
            ga1280a_write_vdac_msk(ga, value);
            break;
        case (SELECTOR_SYSTEM_PDT << 8) | OFFSET_BASE:
            ga->system_register = (uint16_t) ((ga->system_register & 0xff00) | value);
            ga1280a_observe_full_color_helper_write(ga, selector, offset, value);
            break;
        case (SELECTOR_SYSTEM_PDT << 8) | OFFSET_BASE_PLUS_ONE:
            ga->system_auxiliary_register = value;
            break;
        case (SELECTOR_SYSTEM_PDT << 8) | OFFSET_PLUS_TWO:
            ga->pdt_write_low       = value;
            ga->pdt_write_low_valid = true;
            ga->pdt                 = (uint16_t) ((ga->pdt & 0xff00) | value);
            ga->pdt_latch[0]        = ga->pdt;
            ga->pdt_read_phase      = 0;
            break;
        case (SELECTOR_SYSTEM_PDT << 8) | OFFSET_PLUS_THREE:
            {
                uint16_t word;
                if (ga->pdt_write_low_valid) {
                    word = (uint16_t) (ga->pdt_write_low | ((uint16_t) value << 8));
                } else {
                    word = (uint16_t) ((ga->pdt & 0x00ff) | ((uint16_t) value << 8));
                }
                ga1280a_write_pdt_word(ga, word);
                break;
            }
        case (SELECTOR_STATUS_SSV << 8) | OFFSET_BASE:
            return false;
        case (SELECTOR_STATUS_SSV << 8) | OFFSET_PLUS_TWO:
            ga->ssv = (uint16_t) ((ga->ssv & 0xff00) | value);
            ga1280a_write_short_stroke(ga, value);
            break;
        case (SELECTOR_CRTC_POP1 << 8) | OFFSET_BASE:
            ga->crtc_index = value;
            break;
        case (SELECTOR_CRTC_POP2 << 8) | OFFSET_BASE:
            ga1280a_write_crtc_data_low_byte(ga, ga->crtc_index & 0x7f, value);
            break;
        case (SELECTOR_MIX << 8) | OFFSET_PLUS_TWO:
            ga1280a_write_rop_pattern_byte(ga, value);
            break;
        case (SELECTOR_CWB_UNKNOWN << 8) | OFFSET_PLUS_TWO:
            ga1280a_reset_rop_pattern_stream(ga, 0);
            break;
        default:
            {
                uint8_t  base;
                uint16_t previous;
                if (!ga1280a_word_base_offset(offset, &base))
                    return false;
                if (!ga1280a_read_word(ga, selector, base, &previous))
                    return false;
                if (ga1280a_is_high_byte_offset(offset))
                    previous = (uint16_t) ((previous & 0x00ff) | ((uint16_t) value << 8));
                else
                    previous = (uint16_t) ((previous & 0xff00) | value);
                return ga1280a_write_word(ga, selector, base, previous);
            }
    }

    return true;
}

static uint32_t
ga1280a_pixel_map_width(ga1280a_t *ga)
{
    if (ga->plane_mode == PLANE_FULLCOLOR24)
        return ga->active_width;
    return ga->pmw ? ga1280a_clampu32((uint32_t) ga->pmw + 1, 1, GA1280A_MAX_PIXEL_MAP_WIDTH) : ga->active_width;
}

static uint32_t
ga1280a_pixel_map_height(ga1280a_t *ga)
{
    if (ga->plane_mode == PLANE_FULLCOLOR24)
        return ga->active_height;
    return ga->pmh ? ga1280a_clampu32((uint32_t) ga->pmh + 1, 1, GA1280A_MAX_PIXEL_MAP_HEIGHT) : ga->active_height;
}

static uint32_t
ga1280a_bytes_per_pixel(ga1280a_t *ga)
{
    switch (ga->plane_mode) {
        case PLANE_DIRECTCOLOR16:
            return 2;
        case PLANE_FULLCOLOR24:
            return 3;
        case PLANE_INDEXED8:
        default:
            return 1;
    }
}

static uint32_t
ga1280a_packed_stride(ga1280a_t *ga)
{
    return ga1280a_pixel_map_width(ga) * ga1280a_bytes_per_pixel(ga);
}

static bool
ga1280a_packed_pixel_offset(ga1280a_t *ga, uint32_t x, uint32_t y, uint32_t *offset)
{
    if (x >= ga1280a_pixel_map_width(ga) || y >= ga1280a_pixel_map_height(ga))
        return false;
    uint32_t bpp = ga1280a_bytes_per_pixel(ga);
    uint64_t off = (uint64_t) y * ga1280a_packed_stride(ga) + (uint64_t) x * bpp;
    if (off + bpp > GA1280A_VRAM_BYTES)
        return false;
    *offset = (uint32_t) off;
    return true;
}

static uint32_t
ga1280a_read_packed_pixel(ga1280a_t *ga, uint32_t x, uint32_t y)
{
    uint32_t off;
    if (!ga1280a_packed_pixel_offset(ga, x, y, &off))
        return 0;
    switch (ga->plane_mode) {
        case PLANE_DIRECTCOLOR16:
            return (uint32_t) ga->vram[off] | ((uint32_t) ga->vram[off + 1] << 8);
        case PLANE_FULLCOLOR24:
            return (uint32_t) ga->vram[off] | ((uint32_t) ga->vram[off + 1] << 8) | ((uint32_t) ga->vram[off + 2] << 16);
        case PLANE_INDEXED8:
        default:
            return ga->vram[off];
    }
}

static bool
ga1280a_read_packed_pixel_checked(ga1280a_t *ga, uint32_t x, uint32_t y, uint32_t *color)
{
    uint32_t off;
    if (!ga1280a_packed_pixel_offset(ga, x, y, &off))
        return false;
    *color = ga1280a_read_packed_pixel(ga, x, y);
    return true;
}

static void
ga1280a_write_packed_pixel(ga1280a_t *ga, uint32_t x, uint32_t y, uint32_t color)
{
    uint32_t off;
    if (!ga1280a_packed_pixel_offset(ga, x, y, &off))
        return;
    switch (ga->plane_mode) {
        case PLANE_DIRECTCOLOR16:
            ga->vram[off]     = (uint8_t) color;
            ga->vram[off + 1] = (uint8_t) (color >> 8);
            break;
        case PLANE_FULLCOLOR24:
            ga->vram[off]     = (uint8_t) color;
            ga->vram[off + 1] = (uint8_t) (color >> 8);
            ga->vram[off + 2] = (uint8_t) (color >> 16);
            break;
        case PLANE_INDEXED8:
        default:
            ga->vram[off] = (uint8_t) color;
            break;
    }
    ga1280a_mark_updated(ga);
}

static uint32_t
ga1280a_display_start(ga1280a_t *ga)
{
    return (uint32_t) (ga->crtc_registers[CRTC_INDEX_DISPLAY_START_LOW] & 0xff) | ((uint32_t) (ga->crtc_registers[CRTC_INDEX_DISPLAY_START_MID] & 0xff) << 8) | ((uint32_t) (ga->crtc_registers[CRTC_INDEX_DISPLAY_START_HIGH] & 0xff) << 16);
}

static uint32_t
ga1280a_display_pixels_per_crtc_unit(ga1280a_t *ga)
{
    switch (ga->plane_mode) {
        case PLANE_INDEXED8:
            return 4;
        case PLANE_DIRECTCOLOR16:
            return 2;
        case PLANE_FULLCOLOR24:
            return 1;
        default:
            return 1;
    }
}

static uint32_t
ga1280a_horizontal_pixels_per_crtc_unit(ga1280a_t *ga)
{
    if (ga->plane_mode == PLANE_FULLCOLOR24)
        return 4;
    return (ga->plane_mode == PLANE_INDEXED8) ? 16 : 8;
}

static void
ga1280a_update_dimensions_from_crtc(ga1280a_t *ga)
{
    if (ga->plane_mode == PLANE_FULLCOLOR24) {
        ga->active_width  = FULL_COLOR_WIDTH;
        ga->active_height = FULL_COLOR_HEIGHT;
        ga1280a_update_output(ga);
        return;
    }
    uint32_t width  = ((uint32_t) ga->crtc_registers[0x02] + 1) * ga1280a_horizontal_pixels_per_crtc_unit(ga);
    uint32_t height = (uint32_t) ga->crtc_registers[0x12] + 1;
    if (ga->crtc_registers[0x02] != 0)
        ga->active_width = ga1280a_clampu32(width, 1, GA1280A_MAX_VISIBLE_WIDTH);
    if (ga->crtc_registers[0x12] != 0)
        ga->active_height = ga1280a_clampu32(height, 1, GA1280A_MAX_VISIBLE_HEIGHT);
    ga1280a_update_output(ga);
}

static void
ga1280a_update_plane_mode_after_vdac_index_write(ga1280a_t *ga, uint8_t value)
{
    if (ga1280a_crtc_matches_full_color_mode(ga)) {
        ga1280a_enter_full_color_mode(ga);
        return;
    }
    if (ga->vdac_rs != 2)
        return;
    if ((value & VDAC_COMMAND1_FORMAT_MASK) == VDAC_COMMAND1_16BPP) {
        ga->plane_mode               = PLANE_DIRECTCOLOR16;
        ga->indexed8_high_color_mode = false;
        ga1280a_update_dimensions_from_crtc(ga);
    } else if (value == 0x48) {
        ga->plane_mode               = PLANE_INDEXED8;
        ga->indexed8_high_color_mode = true;
        ga1280a_update_dimensions_from_crtc(ga);
    }
}

static void
ga1280a_update_plane_mode_after_vdac_mask_write(ga1280a_t *ga, UNUSED(uint8_t value))
{
    if (ga1280a_crtc_matches_full_color_mode(ga))
        ga1280a_enter_full_color_mode(ga);
}

static bool
ga1280a_raster_line_checked(ga1280a_t *ga, uint16_t start, uint32_t line_offset, uint32_t *line)
{
    uint32_t height = ga1280a_pixel_map_height(ga);
    if (!height)
        return false;

    if (ga->active_width > 1024) {
        /* NP21/W wraps the 1280x1024 modes; not confirmed on the board. */
        *line = ((uint32_t) start + line_offset) % height;
    } else {
        uint32_t y = (uint32_t) start + line_offset;
        if (y >= height)
            return false;
        *line = y;
    }
    return true;
}

static uint32_t
ga1280a_host_bytes_per_line(ga1280a_t *ga)
{
    return ga1280a_divceil(ga1280a_pixel_map_width(ga), 8);
}

static bool
ga1280a_host_window_position(ga1280a_t *ga, uint32_t offset, uint16_t start_line, uint32_t *line, uint32_t *byte_in_line)
{
    uint32_t bpl = ga1280a_host_bytes_per_line(ga);
    if (!bpl)
        return false;
    if (!ga1280a_raster_line_checked(ga, start_line, offset / bpl, line))
        return false;
    *byte_in_line = offset % bpl;
    return true;
}
static int
ga1280a_active_plane_count(ga1280a_t *ga)
{
    switch (ga->plane_mode) {
        case PLANE_DIRECTCOLOR16:
            return 16;
        case PLANE_FULLCOLOR24:
            return 24;
        case PLANE_INDEXED8:
        default:
            return 8;
    }
}

static bool
ga1280a_indexed8_high_color_context(ga1280a_t *ga)
{
    return ga->plane_mode == PLANE_INDEXED8 && ga->indexed8_high_color_mode;
}

static bool
ga1280a_indexed8_linear_window_selected(ga1280a_t *ga)
{
    return ga1280a_indexed8_high_color_context(ga) && ga1280a_window_size_from(ga->wba1) == WINSIZE_DISABLED && ga1280a_window_size_from(ga->wba2) != WINSIZE_DISABLED;
}

static bool
ga1280a_indexed8_plane_page_context(ga1280a_t *ga)
{
    return ga->plane_mode == PLANE_INDEXED8 && !ga->indexed8_high_color_mode;
}

static uint32_t
ga1280a_lowbit_shift(uint32_t mask)
{
    uint32_t shift = 0;
    if (mask == 0)
        return 0;
    while (((mask >> shift) & 1u) == 0 && shift < 31)
        shift++;
    return shift;
}

static uint32_t
ga1280a_logical_mask_from_plane_mask(ga1280a_t *ga, uint32_t plane_mask)
{
    if (plane_mask == 0)
        return 0;
    if (!ga1280a_indexed8_plane_page_context(ga))
        return plane_mask;
    if ((plane_mask & 0xffu) == 0xffu)
        return 0xffu;
    return (plane_mask >> ga1280a_lowbit_shift(plane_mask)) & 0xffu;
}

static uint32_t
ga1280a_pack_color_to_plane_mask(ga1280a_t *ga, uint32_t color, uint32_t plane_mask)
{
    if (plane_mask == 0)
        return 0;
    if (ga1280a_indexed8_plane_page_context(ga) && (plane_mask & 0xffu) != 0xffu) {
        uint32_t shift        = ga1280a_lowbit_shift(plane_mask);
        uint32_t logical_mask = ga1280a_logical_mask_from_plane_mask(ga, plane_mask);
        return (color & logical_mask) << shift;
    }
    return color & plane_mask;
}

static uint32_t
ga1280a_unpack_color_from_plane_mask(ga1280a_t *ga, uint32_t pixel, uint32_t plane_mask)
{
    if (plane_mask == 0)
        return 0;
    if (ga1280a_indexed8_plane_page_context(ga) && (plane_mask & 0xffu) != 0xffu) {
        return (pixel & plane_mask) >> ga1280a_lowbit_shift(plane_mask);
    }
    return pixel & plane_mask;
}

static uint32_t
ga1280a_active_read_plane_mask(ga1280a_t *ga)
{
    switch (ga->plane_mode) {
        case PLANE_INDEXED8:
            return ga->rpe;
        case PLANE_DIRECTCOLOR16:
        case PLANE_FULLCOLOR24:
        default:
            return (uint32_t) ga->rpe | ((uint32_t) ga->rpe_high << 8);
    }
}

static uint32_t
ga1280a_active_write_plane_mask(ga1280a_t *ga)
{
    if (ga->prs & 0x80) {
        uint32_t plane = ga->prs & 0x0f;
        return (plane < (uint32_t) ga1280a_active_plane_count(ga)) ? (1u << plane) : 0;
    }
    switch (ga->plane_mode) {
        case PLANE_INDEXED8:
            if (ga1280a_indexed8_linear_window_selected(ga))
                return 0x00ff;
            return ga->wpm & 0x00ff;
        case PLANE_DIRECTCOLOR16:
            return ga->wpm;
        case PLANE_FULLCOLOR24:
            return (uint32_t) ga->wpm | 0xff0000u;
        default:
            return ga->wpm;
    }
}
static bool
ga1280a_vram_read_plane_byte(ga1280a_t *ga, int plane, uint32_t line, uint32_t byte_in_line, uint8_t *ret)
{
    if (plane < 0 || plane >= ga1280a_active_plane_count(ga) || line >= ga1280a_pixel_map_height(ga))
        return false;
    uint32_t x_base = byte_in_line * 8;
    if (x_base >= ga1280a_pixel_map_width(ga))
        return false;
    uint32_t plane_bit = 1u << plane;
    uint8_t  result    = 0;
    for (uint32_t bit_index = 0; bit_index < 8; bit_index++) {
        uint32_t x = x_base + bit_index;
        if (x >= ga1280a_pixel_map_width(ga))
            break;
        if (ga1280a_read_packed_pixel(ga, x, line) & plane_bit)
            result |= (uint8_t) (0x80 >> bit_index);
    }
    *ret = result;
    return true;
}

static void
ga1280a_vram_write_plane_byte_masked(ga1280a_t *ga, int plane, uint32_t line, uint32_t byte_in_line, uint8_t value, uint8_t bit_mask)
{
    if (plane < 0 || plane >= ga1280a_active_plane_count(ga) || line >= ga1280a_pixel_map_height(ga))
        return;
    uint32_t x_base = byte_in_line * 8;
    if (x_base >= ga1280a_pixel_map_width(ga))
        return;
    uint32_t plane_bit = 1u << plane;
    for (uint32_t bit_index = 0; bit_index < 8; bit_index++) {
        uint8_t bit = (uint8_t) (0x80 >> bit_index);
        if ((bit_mask & bit) == 0)
            continue;
        uint32_t x = x_base + bit_index;
        if (x >= ga1280a_pixel_map_width(ga))
            break;
        uint32_t pixel = ga1280a_read_packed_pixel(ga, x, line);
        if (value & bit)
            pixel |= plane_bit;
        else
            pixel &= ~plane_bit;
        ga1280a_write_packed_pixel(ga, x, line, pixel);
    }
}

static bool
ga1280a_uses_packed_host_pixels(ga1280a_t *ga)
{
    if (ga->mod1 != 0 || ga->wbm != 0xffff)
        return false;
    return ga->plane_mode == PLANE_FULLCOLOR24 && ga->wpm == 0xffff;
}

static bool
ga1280a_uses_packed_indexed_host_pixels(ga1280a_t *ga)
{
    if (!ga1280a_indexed8_linear_window_selected(ga))
        return false;
    if (ga->wbm != 0xffff)
        return false;
    if ((ga->wpm & 0x00ff) != 0x00ff)
        return false;

    return true;
}

static bool
ga1280a_uses_packed_indexed_host_read_pixels(ga1280a_t *ga)
{
    return ga1280a_indexed8_linear_window_selected(ga);
}

static bool
ga1280a_uses_packed_direct16_host_pixels(ga1280a_t *ga)
{
    if (ga->plane_mode != PLANE_DIRECTCOLOR16)
        return false;
    if (ga->wbm != 0xffff)
        return false;
    if (ga->wpm != 0xffff)
        return false;
    if (ga1280a_window_size_from(ga->wba1) != WINSIZE_DISABLED)
        return false;
    if (ga1280a_window_size_from(ga->wba2) == WINSIZE_DISABLED)
        return false;

    if (ga->mod1 == 0)
        return true;
    if (ga->mod1 == HOST_WRITE_PIXEL_MASK_MODE)
        return true;

    return false;
}

static bool
ga1280a_uses_packed_direct16_host_read_pixels(ga1280a_t *ga)
{
    if (ga->plane_mode != PLANE_DIRECTCOLOR16)
        return false;
    if (ga1280a_window_size_from(ga->wba1) != WINSIZE_DISABLED)
        return false;
    if (ga1280a_window_size_from(ga->wba2) == WINSIZE_DISABLED)
        return false;
    return true;
}

static bool
ga1280a_packed_indexed_position(ga1280a_t *ga, uint32_t offset, uint16_t start, uint32_t *x, uint32_t *y)
{
    uint32_t width = ga1280a_pixel_map_width(ga);
    if (!width)
        return false;
    *x = offset % width;
    return ga1280a_raster_line_checked(ga, start, offset / width, y);
}

static bool
ga1280a_packed_direct16_position(ga1280a_t *ga, uint32_t offset, uint16_t start, uint32_t *x, uint32_t *y, uint32_t *component)
{
    uint32_t width = ga1280a_pixel_map_width(ga);
    if (!width)
        return false;
    uint32_t pixel_offset = offset / 2;
    *x                    = pixel_offset % width;
    *component            = offset & 1;
    return ga1280a_raster_line_checked(ga, start, pixel_offset / width, y);
}

static bool
ga1280a_packed_full_color_position(ga1280a_t *ga, uint32_t offset, uint16_t start, uint32_t *x, uint32_t *y, uint32_t *component)
{
    uint32_t width = ga1280a_pixel_map_width(ga);
    if (!width)
        return false;
    uint32_t pixel_offset = offset / 3;
    *x                    = pixel_offset % width;
    *component            = offset % 3;
    return ga1280a_raster_line_checked(ga, start, pixel_offset / width, y);
}

static bool
ga1280a_flat_aperture_position(ga1280a_t *ga, uint16_t start, uint32_t offset, uint32_t bpp, uint32_t *x, uint32_t *y, uint32_t *component)
{
    uint32_t width = ga1280a_pixel_map_width(ga);
    if (!width || !bpp)
        return false;
    uint32_t pixel_offset = offset / bpp;
    *x                    = pixel_offset % width;
    *component            = offset % bpp;
    return ga1280a_raster_line_checked(ga, start, pixel_offset / width, y);
}

static uint32_t
ga1280a_flat_window_size(ga1280a_t *ga)
{
    return ga->mmio.flat_window_bytes;
}

static uint8_t
ga1280a_host_window_read_packed_direct16(ga1280a_t *ga, uint32_t offset)
{
    uint32_t x, y, component;
    if (!ga1280a_packed_direct16_position(ga, offset, ga->srr, &x, &y, &component))
        return 0xff;
    uint32_t color = ga1280a_read_packed_pixel(ga, x, y);
    return component == 0 ? (uint8_t) color : (uint8_t) (color >> 8);
}

static void
ga1280a_host_window_write_packed_direct16(ga1280a_t *ga, uint32_t offset, uint8_t value)
{
    uint32_t x, y, component;
    if (!ga1280a_packed_direct16_position(ga, offset, ga->srw, &x, &y, &component))
        return;
    uint32_t color = ga1280a_read_packed_pixel(ga, x, y);
    if (component == 0)
        color = (color & 0xff00) | value;
    else
        color = (color & 0x00ff) | ((uint32_t) value << 8);
    ga1280a_write_packed_pixel(ga, x, y, color);
}

static uint8_t
ga1280a_host_window_read_packed_full_color(ga1280a_t *ga, uint32_t offset)
{
    uint32_t x, y, component;
    if (!ga1280a_packed_full_color_position(ga, offset, ga->srr, &x, &y, &component))
        return 0xff;
    uint32_t color = ga1280a_read_packed_pixel(ga, x, y);
    if (component == 0)
        return (uint8_t) (color >> 16);
    if (component == 1)
        return (uint8_t) (color >> 8);
    return (uint8_t) color;
}

static void
ga1280a_host_window_write_packed_full_color(ga1280a_t *ga, uint32_t offset, uint8_t value)
{
    uint32_t x, y, component;
    if (!ga1280a_packed_full_color_position(ga, offset, ga->srw, &x, &y, &component))
        return;
    uint32_t color = ga1280a_read_packed_pixel(ga, x, y);
    if (component == 0)
        color = (color & 0x00ffff) | ((uint32_t) value << 16);
    else if (component == 1)
        color = (color & 0xff00ff) | ((uint32_t) value << 8);
    else
        color = (color & 0xffff00) | value;
    ga1280a_write_packed_pixel(ga, x, y, color & 0x00ffffff);
}

static uint8_t
ga1280a_host_window_read_packed_indexed(ga1280a_t *ga, uint32_t offset)
{
    uint32_t x, y;
    if (!ga1280a_packed_indexed_position(ga, offset, ga->srr, &x, &y))
        return 0xff;
    return (uint8_t) ga1280a_read_packed_pixel(ga, x, y);
}

static void
ga1280a_host_window_write_packed_indexed(ga1280a_t *ga, uint32_t offset, uint8_t palette_index)
{
    uint32_t x, y;
    if (!ga1280a_packed_indexed_position(ga, offset, ga->srw, &x, &y))
        return;

    ga1280a_write_packed_pixel(ga, x, y, palette_index);
}

static void
ga1280a_host_window_rotate_word(ga1280a_t *ga, uint32_t offset)
{
    if (offset & 1)
        return;
    uint32_t line, byte_in_line;
    if (!ga1280a_host_window_position(ga, offset, ga->srw, &line, &byte_in_line))
        return;
    byte_in_line &= ~1u;
    uint8_t low_mask  = (uint8_t) ga->wbm;
    uint8_t high_mask = (uint8_t) (ga->wbm >> 8);
    if (!low_mask && !high_mask)
        return;
    uint32_t plane_mask   = ga1280a_active_write_plane_mask(ga);
    uint32_t rotate_count = ga->rot & 0x0f;
    for (int plane = 0; plane < ga1280a_active_plane_count(ga); plane++) {
        if ((plane_mask & (1u << plane)) == 0)
            continue;
        uint8_t low = 0, high = 0;
        ga1280a_vram_read_plane_byte(ga, plane, line, byte_in_line, &low);
        ga1280a_vram_read_plane_byte(ga, plane, line, byte_in_line + 1, &high);
        uint16_t word    = (uint16_t) (low | ((uint16_t) high << 8));
        uint16_t rotated = (uint16_t) ((word << rotate_count) | (word >> (16 - rotate_count)));
        ga1280a_vram_write_plane_byte_masked(ga, plane, line, byte_in_line, (uint8_t) rotated, low_mask);
        ga1280a_vram_write_plane_byte_masked(ga, plane, line, byte_in_line + 1, (uint8_t) (rotated >> 8), high_mask);
    }
}

static void
ga1280a_host_window_write_raw(ga1280a_t *ga, uint32_t line, uint32_t byte_in_line, uint8_t value, uint8_t bit_mask)
{
    uint32_t plane_mask = ga1280a_active_write_plane_mask(ga);
    for (int plane = 0; plane < ga1280a_active_plane_count(ga); plane++) {
        if ((plane_mask & (1u << plane)) == 0)
            continue;
        ga1280a_vram_write_plane_byte_masked(ga, plane, line, byte_in_line, value, bit_mask);
    }
}

static void
ga1280a_host_window_write_color_expand(ga1280a_t *ga, uint32_t line, uint32_t byte_in_line, uint8_t source_bits, uint8_t bit_mask)
{
    uint32_t x_base = byte_in_line * 8;
    for (uint32_t bit_index = 0; bit_index < 8; bit_index++) {
        uint8_t bit = (uint8_t) (0x80 >> bit_index);
        if ((bit_mask & bit) == 0)
            continue;
        uint32_t color = (source_bits & bit) ? ga->fcol : ga->bcol;
        uint8_t  mix   = (source_bits & bit) ? ga->fmix : ga->bmix;
        ga1280a_write_pixel_rop(ga, x_base + bit_index, line, color, mix);
    }
}

static uint8_t
ga1280a_host_window_read_pixel_mask(ga1280a_t *ga, uint32_t line, uint32_t byte_in_line)
{
    uint32_t plane_mask = ga1280a_active_read_plane_mask(ga);
    if (plane_mask == 0) {
        uint8_t ret;
        return ga1280a_vram_read_plane_byte(ga, ga->prs & 0x0f, line, byte_in_line, &ret) ? ret : 0xff;
    }
    uint8_t value = 0;
    for (int plane = 0; plane < ga1280a_active_plane_count(ga); plane++) {
        if ((plane_mask & (1u << plane)) == 0)
            continue;
        uint8_t b = 0;
        ga1280a_vram_read_plane_byte(ga, plane, line, byte_in_line, &b);
        value |= b;
    }
    return value;
}

static void
ga1280a_host_window_write_pixel_mask(ga1280a_t *ga, uint32_t line, uint32_t byte_in_line, uint8_t pixel_mask)
{
    if (!pixel_mask)
        return;
    uint32_t plane_mask = ga1280a_active_write_plane_mask(ga);
    uint32_t color      = ga->col;
    for (int plane = 0; plane < ga1280a_active_plane_count(ga); plane++) {
        if ((plane_mask & (1u << plane)) == 0)
            continue;
        uint8_t value = (color & (1u << plane)) ? 0xff : 0;
        ga1280a_vram_write_plane_byte_masked(ga, plane, line, byte_in_line, value, pixel_mask);
    }
}

static uint8_t
ga1280a_host_window_read(ga1280a_t *ga, uint32_t offset)
{
    if (ga1280a_uses_packed_host_pixels(ga)) {
        if (ga->plane_mode == PLANE_FULLCOLOR24)
            return ga1280a_host_window_read_packed_full_color(ga, offset);
    }
    if (ga1280a_uses_packed_indexed_host_read_pixels(ga))
        return ga1280a_host_window_read_packed_indexed(ga, offset);
    if (ga1280a_uses_packed_direct16_host_read_pixels(ga))
        return ga1280a_host_window_read_packed_direct16(ga, offset);

    uint32_t line, byte_in_line;
    if (!ga1280a_host_window_position(ga, offset, ga->srr, &line, &byte_in_line))
        return 0xff;
    if (ga->mod1 == HOST_WRITE_PIXEL_MASK_MODE)
        return ga1280a_host_window_read_pixel_mask(ga, line, byte_in_line);

    uint8_t ret;
    return ga1280a_vram_read_plane_byte(ga, ga->prs & 0x0f, line, byte_in_line, &ret) ? ret : 0xff;
}

static void
ga1280a_host_window_write_data(ga1280a_t *ga, uint32_t offset, uint8_t value)
{
    if (ga->stream.kind == STREAM_IMAGE_RESTORE) {
        ga1280a_consume_image_restore_byte(ga, value);
        return;
    }
    if (ga1280a_uses_packed_host_pixels(ga)) {
        if (ga->plane_mode == PLANE_FULLCOLOR24)
            ga1280a_host_window_write_packed_full_color(ga, offset, value);
        return;
    }
    if (ga1280a_uses_packed_indexed_host_pixels(ga)) {
        ga1280a_host_window_write_packed_indexed(ga, offset, value);
        return;
    }
    if (ga1280a_uses_packed_direct16_host_pixels(ga)) {
        ga1280a_host_window_write_packed_direct16(ga, offset, value);
        return;
    }
    if (ga->mod1 == HOST_WRITE_ROTATE_WORD_MODE) {
        ga1280a_host_window_rotate_word(ga, offset);
        return;
    }

    uint32_t line, byte_in_line;
    if (!ga1280a_host_window_position(ga, offset, ga->srw, &line, &byte_in_line))
        return;
    uint8_t bit_mask = (byte_in_line & 1) ? (uint8_t) (ga->wbm >> 8) : (uint8_t) ga->wbm;
    if (!bit_mask)
        return;
    if (ga->mod1 == HOST_WRITE_PIXEL_MASK_MODE)
        ga1280a_host_window_write_pixel_mask(ga, line, byte_in_line, (uint8_t) (value & bit_mask));
    else if (ga->mod1 == HOST_WRITE_COLOR_EXPAND_MODE)
        ga1280a_host_window_write_color_expand(ga, line, byte_in_line, value, bit_mask);
    else
        ga1280a_host_window_write_raw(ga, line, byte_in_line, value, bit_mask);
}

static void
ga1280a_host_window_write(ga1280a_t *ga, uint32_t offset, uint8_t value)
{
    if (ga1280a_mapped_register_write_byte(ga, offset, value))
        return;
    ga1280a_host_window_write_data(ga, offset, value);
}

static uint8_t
ga1280a_flat_aperture_read_byte_at_offset(ga1280a_t *ga, uint32_t offset)
{
    uint32_t fsize = ga1280a_flat_window_size(ga);
    if (fsize) {
        if (offset >= fsize)
            return 0xff;
        uint8_t regv;
        if (ga1280a_mapped_register_read_byte(ga, offset, &regv))
            return regv;
        return ga1280a_host_window_read(ga, offset);
    }

    if (ga->plane_mode == PLANE_INDEXED8) {
        uint32_t x, y, comp;
        if (!ga1280a_flat_aperture_position(ga, ga->srr, offset, 1, &x, &y, &comp))
            return 0xff;
        return (uint8_t) ga1280a_read_pixel_color(ga, x, y);
    }
    if (ga->plane_mode == PLANE_DIRECTCOLOR16) {
        uint32_t x, y, comp;
        if (!ga1280a_flat_aperture_position(ga, ga->srr, offset, 2, &x, &y, &comp))
            return 0xff;
        uint16_t color = (uint16_t) ga1280a_read_pixel_color(ga, x, y);
        return comp == 0 ? (uint8_t) color : (uint8_t) (color >> 8);
    }
    return ga1280a_host_window_read_packed_full_color(ga, offset);
}

/* The clip rectangle is the drawing engine's: the Windows 95 driver leaves it
   on while GDI draws elsewhere through the aperture. */
static void
ga1280a_flat_aperture_write_pixel(ga1280a_t *ga, uint32_t x, uint32_t y, uint32_t color)
{
    if ((x < ga1280a_pixel_map_width(ga)) && (y < ga1280a_pixel_map_height(ga)) && ga1280a_write_bit_mask_allows(ga, x))
        ga1280a_write_pixel_color(ga, x, y, color & ga1280a_mask_for_active_color(ga));
}

static void
ga1280a_flat_aperture_write_byte_at_offset(ga1280a_t *ga, uint32_t offset, uint8_t value)
{
    uint32_t fsize = ga1280a_flat_window_size(ga);
    if (fsize) {
        if (offset < fsize)
            ga1280a_host_window_write(ga, offset, value);
        return;
    }
    if (ga->stream.kind == STREAM_IMAGE_RESTORE) {
        ga1280a_consume_image_restore_byte(ga, value);
        return;
    }
    if (ga->plane_mode == PLANE_INDEXED8) {
        uint32_t x, y, comp;
        if (!ga1280a_flat_aperture_position(ga, ga->srw, offset, 1, &x, &y, &comp))
            return;
        ga1280a_flat_aperture_write_pixel(ga, x, y, value);
    } else if (ga->plane_mode == PLANE_DIRECTCOLOR16) {
        uint32_t x, y, comp;
        if (!ga1280a_flat_aperture_position(ga, ga->srw, offset, 2, &x, &y, &comp))
            return;
        uint32_t color = ga1280a_read_pixel_color(ga, x, y);
        if (comp == 0)
            color = (color & 0xff00) | value;
        else
            color = (color & 0x00ff) | ((uint32_t) value << 8);
        ga1280a_flat_aperture_write_pixel(ga, x, y, color);
    } else {
        ga1280a_host_window_write_packed_full_color(ga, offset, value);
    }
}

static uint16_t
ga1280a_flat_aperture_read_word_at_offset(ga1280a_t *ga, uint32_t offset)
{
    uint32_t fsize = ga1280a_flat_window_size(ga);
    if (fsize) {
        if (offset + 1 >= fsize)
            return 0xffff;
        uint16_t value;
        if (ga1280a_mapped_register_read_word(ga, offset, &value))
            return value;
    }
    return (uint16_t) (ga1280a_flat_aperture_read_byte_at_offset(ga, offset) | ((uint16_t) ga1280a_flat_aperture_read_byte_at_offset(ga, offset + 1) << 8));
}

static void
ga1280a_flat_aperture_write_word_at_offset(ga1280a_t *ga, uint32_t offset, uint16_t value)
{
    uint32_t fsize = ga1280a_flat_window_size(ga);
    if (fsize) {
        if (offset + 1 >= fsize)
            return;
        if (ga1280a_mapped_register_write_word(ga, offset, value))
            return;
        ga1280a_host_window_write(ga, offset, (uint8_t) value);
        ga1280a_host_window_write(ga, offset + 1, (uint8_t) (value >> 8));
        return;
    }
    ga1280a_flat_aperture_write_byte_at_offset(ga, offset, (uint8_t) value);
    ga1280a_flat_aperture_write_byte_at_offset(ga, offset + 1, (uint8_t) (value >> 8));
}

static bool
ga1280a_decoded_register_read_byte(ga1280a_t *ga, uint8_t selector, uint8_t regoff, uint8_t byteoff, uint8_t *ret)
{
    if (byteoff == 0 || regoff == OFFSET_BASE)
        return ga1280a_read_byte(ga, selector, (uint8_t) (regoff + byteoff), ret);
    uint16_t word;
    if (!ga1280a_read_word(ga, selector, regoff, &word))
        return false;
    *ret = (uint8_t) (word >> 8);
    return true;
}

static bool
ga1280a_mapped_register_read_byte(ga1280a_t *ga, uint32_t offset, uint8_t *ret)
{
    if (!ga1280a_mapped_register_aperture_enabled(ga))
        return false;
    uint8_t selector, regoff, byteoff;
    if (!ga1280a_mapped_register_address(ga, offset, &selector, &regoff, &byteoff))
        return false;
    return ga1280a_decoded_register_read_byte(ga, selector, regoff, byteoff, ret);
}

static bool
ga1280a_decoded_register_write_byte(ga1280a_t *ga, uint8_t selector, uint8_t regoff, uint8_t byteoff, uint8_t value)
{
    if (byteoff == 0 || regoff == OFFSET_BASE || selector == SELECTOR_SYSTEM_PDT) {
        return ga1280a_write_byte(ga, selector, (uint8_t) (regoff + byteoff), value);
    }
    uint16_t previous;
    if (!ga1280a_read_word(ga, selector, regoff, &previous))
        return false;
    return ga1280a_write_word(ga, selector, regoff, (uint16_t) ((previous & 0x00ff) | ((uint16_t) value << 8)));
}

static bool
ga1280a_mapped_register_write_byte(ga1280a_t *ga, uint32_t offset, uint8_t value)
{
    if (!ga1280a_mapped_register_aperture_enabled(ga))
        return false;
    uint8_t selector, regoff, byteoff;
    if (!ga1280a_mapped_register_address(ga, offset, &selector, &regoff, &byteoff))
        return false;
    return ga1280a_decoded_register_write_byte(ga, selector, regoff, byteoff, value);
}

static bool
ga1280a_mapped_register_read_word(ga1280a_t *ga, uint32_t offset, uint16_t *ret)
{
    if (!ga1280a_mapped_register_aperture_enabled(ga))
        return false;
    uint8_t selector, regoff, byteoff;
    if (!ga1280a_mapped_register_address(ga, offset, &selector, &regoff, &byteoff))
        return false;
    if (byteoff != 0)
        return false;
    return ga1280a_read_word(ga, selector, regoff, ret);
}

static bool
ga1280a_mapped_register_write_word(ga1280a_t *ga, uint32_t offset, uint16_t value)
{
    if (!ga1280a_mapped_register_aperture_enabled(ga))
        return false;
    uint8_t selector, regoff, byteoff;
    if (!ga1280a_mapped_register_address(ga, offset, &selector, &regoff, &byteoff))
        return false;
    return byteoff == 0 && ga1280a_write_word(ga, selector, regoff, value);
}

static uint32_t
ga1280a_active_color_mask(ga1280a_t *ga)
{
    switch (ga->plane_mode) {
        case PLANE_INDEXED8:
            if (ga1280a_indexed8_plane_page_context(ga)) {
                uint32_t plane_mask = ga1280a_active_write_plane_mask(ga) & 0xffu;
                if (plane_mask != 0 && plane_mask != 0xffu) {
                    return ga1280a_logical_mask_from_plane_mask(ga, plane_mask);
                }
            }
            return 0xff;
        case PLANE_DIRECTCOLOR16:
            return 0xffff;
        case PLANE_FULLCOLOR24:
            return 0x00ffffff;
        default:
            return 0xffffffff;
    }
}

static uint32_t
ga1280a_mask_for_active_color(ga1280a_t *ga)
{
    return ga1280a_active_color_mask(ga);
}

static bool
ga1280a_pixel_writable(ga1280a_t *ga, uint32_t x, uint32_t y)
{
    if (x >= ga1280a_pixel_map_width(ga) || y >= ga1280a_pixel_map_height(ga))
        return false;
    if (!ga1280a_write_bit_mask_allows(ga, x))
        return false;
    if (!ga->clip_enabled)
        return true;
    bool inside = x >= ga->clip_sx && x <= ga->clip_ex && y >= ga->clip_sy && y <= ga->clip_ey;
    return ga->clip_outside ? !inside : inside;
}

static bool
ga1280a_write_bit_mask_allows(ga1280a_t *ga, uint32_t x)
{
    uint32_t byte_in_line = x / 8;
    uint8_t  bit          = (uint8_t) (0x80 >> (x & 7));
    uint8_t  mask         = (byte_in_line & 1) ? (uint8_t) (ga->wbm >> 8) : (uint8_t) ga->wbm;
    return (mask & bit) != 0;
}

static uint32_t
ga1280a_read_pixel_color(ga1280a_t *ga, uint32_t x, uint32_t y)
{
    uint32_t pixel = ga1280a_read_packed_pixel(ga, x, y);

    if (ga1280a_indexed8_plane_page_context(ga)) {
        uint32_t plane_mask = ga1280a_active_read_plane_mask(ga) & 0xffu;
        if (plane_mask != 0 && plane_mask != 0xffu) {
            return ga1280a_unpack_color_from_plane_mask(ga, pixel, plane_mask);
        }
    }

    return pixel & ga1280a_mask_for_active_color(ga);
}

static uint32_t
ga1280a_read_pixel_color_for_write(ga1280a_t *ga, uint32_t x, uint32_t y)
{
    uint32_t pixel = ga1280a_read_packed_pixel(ga, x, y);

    if (ga1280a_indexed8_plane_page_context(ga)) {
        uint32_t plane_mask = ga1280a_active_write_plane_mask(ga) & 0xffu;
        if (plane_mask != 0 && plane_mask != 0xffu) {
            return ga1280a_unpack_color_from_plane_mask(ga, pixel, plane_mask);
        }
    }

    return pixel & ga1280a_mask_for_active_color(ga);
}

static uint32_t
ga1280a_read_pixel_color_signed(ga1280a_t *ga, int32_t x, int32_t y)
{
    if (x < 0 || y < 0)
        return 0;
    return ga1280a_read_pixel_color(ga, (uint32_t) x, (uint32_t) y);
}

static void
ga1280a_write_pixel_color(ga1280a_t *ga, uint32_t x, uint32_t y, uint32_t color)
{
    uint32_t plane_mask = ga1280a_active_write_plane_mask(ga);
    uint32_t current;
    if (plane_mask == 0)
        return;
    if (!ga1280a_read_packed_pixel_checked(ga, x, y, &current))
        return;
    ga1280a_write_packed_pixel(ga, x, y, (current & ~plane_mask) | ga1280a_pack_color_to_plane_mask(ga, color, plane_mask));
}

static void
ga1280a_write_pixel_mixed(ga1280a_t *ga, uint32_t x, uint32_t y, uint32_t color, int mix)
{
    if (!ga1280a_pixel_writable(ga, x, y))
        return;
    uint32_t masked = color & ga1280a_mask_for_active_color(ga);
    if (mix == PIXEL_MIX_XOR)
        masked = (ga1280a_read_pixel_color_for_write(ga, x, y) ^ masked) & ga1280a_mask_for_active_color(ga);
    ga1280a_write_pixel_color(ga, x, y, masked);
}

static void
ga1280a_write_pixel_mixed_signed(ga1280a_t *ga, int32_t x, int32_t y, uint32_t color, int mix)
{
    if (x < 0 || y < 0)
        return;
    ga1280a_write_pixel_mixed(ga, (uint32_t) x, (uint32_t) y, color, mix);
}

static void
ga1280a_write_pixel_rop(ga1280a_t *ga, uint32_t x, uint32_t y, uint32_t source, uint8_t rop)
{
    if (!ga1280a_pixel_writable(ga, x, y))
        return;
    uint32_t dest   = ga1280a_read_pixel_color_for_write(ga, x, y);
    uint32_t mask   = ga1280a_mask_for_active_color(ga);
    uint32_t result = 0;
    switch (rop & 0x0f) {
        case 0x00:
            result = 0;
            break;
        case 0x01:
            result = ~(source | dest);
            break;
        case 0x02:
            result = (~source) & dest;
            break;
        case 0x03:
            result = ~source;
            break;
        case 0x04:
            result = source & (~dest);
            break;
        case 0x05:
            result = ~dest;
            break;
        case 0x06:
            result = source ^ dest;
            break;
        case 0x07:
            result = ~(source & dest);
            break;
        case 0x08:
            result = source & dest;
            break;
        case 0x09:
            result = ~(source ^ dest);
            break;
        case 0x0a:
            result = dest;
            break;
        case 0x0b:
            result = (~source) | dest;
            break;
        case 0x0c:
            result = source;
            break;
        case 0x0d:
            result = source | (~dest);
            break;
        case 0x0e:
            result = source | dest;
            break;
        case 0x0f:
            result = mask;
            break;
        default:
            result = source;
            ga1280a_log("GA-1280A: unknown mix %02X\n", rop);
            break;
    }
    ga1280a_write_pixel_color(ga, x, y, result & mask);
}

static void
ga1280a_write_pixel_rop_signed(ga1280a_t *ga, int32_t x, int32_t y, uint32_t source, uint8_t rop)
{
    if (x < 0 || y < 0)
        return;
    ga1280a_write_pixel_rop(ga, (uint32_t) x, (uint32_t) y, source, rop);
}

static int
ga1280a_foreground_mix(ga1280a_t *ga)
{
    if (ga->fmix == MIX_XOR)
        return PIXEL_MIX_XOR;
    if (ga->fmix == MIX_SOURCE)
        return PIXEL_MIX_SOURCE;
    ga1280a_log("GA-1280A: unknown mix %02X\n", ga->fmix);
    return PIXEL_MIX_SOURCE;
}

static int32_t
ga1280a_signed_word(uint16_t v)
{
    return (int16_t) v;
}

static int32_t
ga1280a_directed_coordinate(uint16_t start, uint32_t delta, uint8_t direction, bool x_axis)
{
    bool    descending = x_axis ? ((direction & DIRECTION_DESCENDING_X) != 0) : ((direction & DIRECTION_DESCENDING_Y) != 0);
    int32_t s          = ga1280a_signed_word(start);
    return descending ? s - (int32_t) delta : s + (int32_t) delta;
}

static bool
ga1280a_line_style_bit(uint16_t style, uint32_t step)
{
    return (style & (0x8000 >> (step & 0x0f))) != 0;
}

static bool
ga1280a_pattern_word_bit(uint16_t word, uint32_t column)
{
    if (column < 8)
        return (word & (0x0080 >> column)) != 0;
    if (column < 16)
        return (word & (0x8000 >> (column - 8))) != 0;
    return false;
}

static uint16_t
ga1280a_pattern_word_bit_mask(uint32_t column)
{
    if (column < 8)
        return (uint16_t) (0x0080 >> column);
    if (column < 16)
        return (uint16_t) (0x8000 >> (column - 8));
    return 0;
}

static bool
ga1280a_rop_pattern_bit(ga1280a_t *ga, uint32_t x, uint32_t y)
{
    uint8_t row = ga->rop_pattern[y & 7];
    return (row & (0x80 >> (x & 7))) != 0;
}

/* Lets the commands skip rows past the pixel map, which a program can ask
   for by the thousand. */
static bool
ga1280a_row_in_map(ga1280a_t *ga, int32_t y)
{
    return (y >= 0) && ((uint32_t) y < ga1280a_pixel_map_height(ga));
}

static void
ga1280a_execute_solid_rectangle_color(ga1280a_t *ga, uint32_t color, int mix)
{
    uint32_t width   = (uint32_t) ga->opd1 + 1;
    uint32_t height  = (uint32_t) ga->opd2 + 1;
    uint32_t start_x = ga->dstx;
    uint32_t start_y = ga->dsty;
    for (uint32_t y = start_y; y < start_y + height; y++) {
        if (!ga1280a_row_in_map(ga, (int32_t) y))
            continue;
        for (uint32_t x = start_x; x < start_x + width; x++)
            ga1280a_write_pixel_mixed(ga, x, y, color, mix);
    }
}

static void
ga1280a_execute_solid_rectangle(ga1280a_t *ga)
{
    ga1280a_execute_solid_rectangle_color(ga, ga->col, ga1280a_foreground_mix(ga));
}

static void
ga1280a_execute_rop_solid_rectangle_foreground(ga1280a_t *ga)
{
    uint32_t width  = (uint32_t) ga->opd1 + 1;
    uint32_t height = (uint32_t) ga->opd2 + 1;
    for (uint32_t y = ga->dsty; y < (uint32_t) ga->dsty + height; y++) {
        if (!ga1280a_row_in_map(ga, (int32_t) y))
            continue;
        for (uint32_t x = ga->dstx; x < (uint32_t) ga->dstx + width; x++)
            ga1280a_write_pixel_rop(ga, x, y, ga->fcol, ga->fmix);
    }
}

static void
ga1280a_execute_rop_rectangle_foreground(ga1280a_t *ga)
{
    uint32_t width  = (uint32_t) ga->opd1 + 1;
    uint32_t height = (uint32_t) ga->opd2 + 1;
    for (uint32_t row = 0; row < height; row++) {
        if (!ga1280a_row_in_map(ga, ga->dsty + row))
            continue;
        for (uint32_t col = 0; col < width; col++) {
            uint32_t sx  = (uint32_t) ga->srcx + col;
            uint32_t sy  = (uint32_t) ga->srcy + row;
            bool     bit = ga1280a_rop_pattern_bit(ga, sx, sy);
            ga1280a_write_pixel_rop(ga, (uint32_t) ga->dstx + col, (uint32_t) ga->dsty + row, bit ? ga->fcol : ga->bcol, bit ? ga->fmix : ga->bmix);
        }
    }
}

static void
ga1280a_execute_dstphase_rop_rectangle_foreground(ga1280a_t *ga)
{
    uint32_t width  = (uint32_t) ga->opd1 + 1;
    uint32_t height = (uint32_t) ga->opd2 + 1;
    for (uint32_t row = 0; row < height; row++) {
        if (!ga1280a_row_in_map(ga, ga->dsty + row))
            continue;
        for (uint32_t col = 0; col < width; col++) {
            uint32_t dx  = (uint32_t) ga->dstx + col;
            uint32_t dy  = (uint32_t) ga->dsty + row;
            bool     bit = ga1280a_rop_pattern_bit(ga, dx, dy);
            ga1280a_write_pixel_rop(ga, dx, dy, bit ? ga->fcol : ga->bcol, bit ? ga->fmix : ga->bmix);
        }
    }
}

static void
ga1280a_execute_copy_rectangle(ga1280a_t *ga, uint8_t direction)
{
    uint32_t width  = (uint32_t) ga->opd1 + 1;
    uint32_t height = (uint32_t) ga->opd2 + 1;
    for (uint32_t row = 0; row < height; row++) {
        if (!ga1280a_row_in_map(ga, ga1280a_directed_coordinate(ga->dsty, row, direction, false)))
            continue;
        for (uint32_t col = 0; col < width; col++) {
            int32_t sx = ga1280a_directed_coordinate(ga->srcx, col, direction, true);
            int32_t sy = ga1280a_directed_coordinate(ga->srcy, row, direction, false);
            int32_t dx = ga1280a_directed_coordinate(ga->dstx, col, direction, true);
            int32_t dy = ga1280a_directed_coordinate(ga->dsty, row, direction, false);
            ga1280a_write_pixel_mixed_signed(ga, dx, dy, ga1280a_read_pixel_color_signed(ga, sx, sy), PIXEL_MIX_SOURCE);
        }
    }
}

static void
ga1280a_execute_copy_rectangle_with_mix(ga1280a_t *ga, uint8_t direction)
{
    uint32_t width  = (uint32_t) ga->opd1 + 1;
    uint32_t height = (uint32_t) ga->opd2 + 1;
    for (uint32_t row = 0; row < height; row++) {
        if (!ga1280a_row_in_map(ga, ga1280a_directed_coordinate(ga->dsty, row, direction, false)))
            continue;
        for (uint32_t col = 0; col < width; col++) {
            int32_t sx = ga1280a_directed_coordinate(ga->srcx, col, direction, true);
            int32_t sy = ga1280a_directed_coordinate(ga->srcy, row, direction, false);
            int32_t dx = ga1280a_directed_coordinate(ga->dstx, col, direction, true);
            int32_t dy = ga1280a_directed_coordinate(ga->dsty, row, direction, false);
            ga1280a_write_pixel_rop_signed(ga, dx, dy, ga1280a_read_pixel_color_signed(ga, sx, sy), ga->fmix);
        }
    }
}

static bool
ga1280a_is_shadow_glyph_mask_copy(ga1280a_t *ga)
{
    if (ga->plane_mode != PLANE_INDEXED8) {
        return false;
    }

    if (ga->srcy < ga->active_height && ga->srcx < ga->active_width) {
        return false;
    }

    if (ga->fmix != 0x0e || ga->bmix != 0x02) {
        return false;
    }

    if ((ga->fcol & 0x000f) != 0x000f) {
        return false;
    }

    if ((ga->bcol & 0x000f) != 0x0000) {
        return false;
    }

    if ((ga1280a_active_read_plane_mask(ga) & 0x000f) == 0) {
        return false;
    }

    return true;
}

static void
ga1280a_execute_hga_copy_rectangle_alt_with_mix(ga1280a_t *ga, uint8_t direction)
{
    uint32_t width  = (uint32_t) ga->opd1 + 1;
    uint32_t height = (uint32_t) ga->opd2 + 1;
    for (uint32_t row = 0; row < height; row++) {
        if (!ga1280a_row_in_map(ga, ga1280a_directed_coordinate(ga->dsty, row, direction, false)))
            continue;
        for (uint32_t col = 0; col < width; col++) {
            int32_t  sx  = ga1280a_directed_coordinate(ga->srcx, col, direction, true);
            int32_t  sy  = ga1280a_directed_coordinate(ga->srcy, row, direction, false);
            int32_t  dx  = ga1280a_directed_coordinate(ga->dstx, col, direction, true);
            int32_t  dy  = ga1280a_directed_coordinate(ga->dsty, row, direction, false);
            uint32_t src = ga1280a_read_pixel_color_signed(ga, sx, sy);
            ga1280a_write_pixel_rop_signed(ga, dx, dy, src, (src & ga1280a_mask_for_active_color(ga)) ? (16 - ga->fmix) : (16 - ga->bmix));
        }
    }
}

static void
ga1280a_execute_shadow_glyph_mask_copy_with_mix(ga1280a_t *ga, uint8_t direction)
{
    uint32_t width     = (uint32_t) ga->opd1 + 1;
    uint32_t height    = (uint32_t) ga->opd2 + 1;
    uint32_t read_mask = ga1280a_active_read_plane_mask(ga);
    for (uint32_t row = 0; row < height; row++) {
        if (!ga1280a_row_in_map(ga, ga1280a_directed_coordinate(ga->dsty, row, direction, false)))
            continue;
        for (uint32_t col = 0; col < width; col++) {
            int32_t  sx   = ga1280a_directed_coordinate(ga->srcx, col, direction, true);
            int32_t  sy   = ga1280a_directed_coordinate(ga->srcy, row, direction, false);
            int32_t  dx   = ga1280a_directed_coordinate(ga->dstx, col, direction, true);
            int32_t  dy   = ga1280a_directed_coordinate(ga->dsty, row, direction, false);
            uint32_t mask = ga1280a_read_pixel_color_signed(ga, sx, sy);
            bool     on   = (mask & read_mask) != 0;
            if (on) {
                ga1280a_write_pixel_rop_signed(ga, dx, dy, ga->fcol, ga->fmix);
            } else {
                ga1280a_write_pixel_rop_signed(ga, dx, dy, ga->bcol, ga->bmix);
            }
        }
    }
}

static void
ga1280a_execute_tiled_rectangle(ga1280a_t *ga)
{
    uint32_t width    = (uint32_t) ga->opd1 + 1;
    uint32_t height   = (uint32_t) ga->opd2 + 1;
    uint32_t source_x = ga->srcx;
    uint32_t source_y = ga->srcy;
    uint32_t dest_x   = ga->dstx;
    uint32_t dest_y   = ga->dsty;

    uint32_t pmw = ga1280a_pixel_map_width(ga);
    uint32_t pmh = ga1280a_pixel_map_height(ga);
    if (!pmw || !pmh)
        return;

    source_x %= pmw;
    source_y %= pmh;

    uint32_t tile_base_x = source_x & ~(TILE_WIDTH - 1);

    for (uint32_t row = 0; row < height; row++) {
        if (!ga1280a_row_in_map(ga, ga->dsty + row))
            continue;
        for (uint32_t col = 0; col < width; col++) {
            uint32_t tile_col = (source_x + col) % TILE_WIDTH;
            uint32_t tile_row = (source_y + row) % TILE_HEIGHT;
            uint32_t x        = (tile_base_x + tile_row * TILE_WIDTH + tile_col) % pmw;

            ga1280a_write_pixel_mixed(ga, dest_x + col, dest_y + row,
                                      ga1280a_read_pixel_color(ga, x, source_y),
                                      PIXEL_MIX_SOURCE);
        }
    }
}
/* Draw a line with the Bresenham terms the program supplies. With rop set,
   the colour and mix come from the line style, else a style of 0 bits skips
   pixels. */
static void
ga1280a_execute_line(ga1280a_t *ga, uint8_t direction, uint16_t style, bool rop)
{
    const int32_t x_step  = (direction & DIRECTION_DESCENDING_X) ? -1 : 1;
    const int32_t y_step  = (direction & DIRECTION_DESCENDING_Y) ? -1 : 1;
    const int32_t k1      = (int16_t) ga->k1;
    const int32_t k2      = (int16_t) ga->k2;
    const bool    y_major = (direction & DIRECTION_Y_MAJOR) != 0;
    const int     mix     = rop ? PIXEL_MIX_SOURCE : ga1280a_foreground_mix(ga);
    int32_t       x       = ga->dstx;
    int32_t       y       = ga->dsty;
    int32_t       err     = (int16_t) ga->errs;

    for (uint32_t step = 0; step <= ga->opd1; step++) {
        const bool on = ga1280a_line_style_bit(style, step);

        if (rop)
            ga1280a_write_pixel_rop_signed(ga, x, y, on ? ga->fcol : ga->bcol, on ? ga->fmix : ga->bmix);
        else if (on)
            ga1280a_write_pixel_mixed_signed(ga, x, y, ga->col, mix);

        if (err >= 0) {
            if (y_major)
                x += x_step;
            else
                y += y_step;
            err += k2;
        } else
            err += k1;

        if (y_major)
            y += y_step;
        else
            x += x_step;
    }
}

static void
ga1280a_execute_host_color_expand(ga1280a_t *ga)
{
    ga1280a_execute_pattern_expand_rectangle(ga, true);
}

static void
ga1280a_execute_image_restore(ga1280a_t *ga, uint8_t direction)
{
    ga1280a_image_restore_t *st = &ga->stream.image;
    memset(st, 0, sizeof(*st));
    st->x           = ga->dstx;
    st->y           = ga->dsty;
    st->width       = (uint32_t) ga->opd1 + 1;
    st->height      = (uint32_t) ga->opd2 + 1;
    st->xor_pixels  = (ga->fmix == MIX_XOR);
    st->direction   = direction;
    st->has_rop     = false;
    ga->stream.kind = STREAM_IMAGE_RESTORE;
}

static void
ga1280a_execute_rop_image_restore(ga1280a_t *ga, uint8_t direction)
{
    ga1280a_image_restore_t *st = &ga->stream.image;
    memset(st, 0, sizeof(*st));
    st->x           = ga->dstx;
    st->y           = ga->dsty;
    st->width       = (uint32_t) ga->opd1 + 1;
    st->height      = (uint32_t) ga->opd2 + 1;
    st->xor_pixels  = false;
    st->direction   = direction;
    st->has_rop     = true;
    st->rop         = ga->fmix;
    ga->stream.kind = STREAM_IMAGE_RESTORE;
}

static bool
ga1280a_image_restore_destination(ga1280a_image_restore_t *st, int32_t *x, int32_t *y)
{
    if (st->pixel_index >= st->width * st->height)
        return false;
    uint32_t row = st->pixel_index / st->width;
    uint32_t col = st->pixel_index % st->width;
    *x           = ga1280a_directed_coordinate((uint16_t) st->x, col, st->direction, true);
    *y           = ga1280a_directed_coordinate((uint16_t) st->y, row, st->direction, false);
    return true;
}

static void
ga1280a_finish_image_restore(ga1280a_t *ga)
{
    ga->stream.kind             = STREAM_INACTIVE;
    ga->stream.image.byte_phase = 0;
    ga->pdt_write_low_valid     = false;
}

static void
ga1280a_advance_image_restore_pixel(ga1280a_t *ga, ga1280a_image_restore_t *st)
{
    st->pixel_index++;
    if (st->pixel_index >= st->width * st->height) {
        ga1280a_finish_image_restore(ga);
    }
}

static void
ga1280a_consume_image_restore_pixel(ga1280a_t *ga, uint32_t color)
{
    if (ga->stream.kind != STREAM_IMAGE_RESTORE)
        return;
    ga1280a_image_restore_t *st = &ga->stream.image;
    int32_t                  x, y;
    if (!ga1280a_image_restore_destination(st, &x, &y)) {
        ga->stream.kind = STREAM_INACTIVE;
        return;
    }
    if (st->has_rop)
        ga1280a_write_pixel_rop_signed(ga, x, y, color, st->rop);
    else
        ga1280a_write_pixel_mixed_signed(ga, x, y, color, st->xor_pixels ? PIXEL_MIX_XOR : PIXEL_MIX_SOURCE);
    ga1280a_advance_image_restore_pixel(ga, st);
}

static void
ga1280a_consume_image_restore_indexed_pixel(ga1280a_t *ga, uint32_t color)
{
    if (ga->stream.kind != STREAM_IMAGE_RESTORE)
        return;
    ga1280a_image_restore_t *st           = &ga->stream.image;
    uint32_t                 padded_width = ga1280a_align_up(st->width, INDEXED_IMAGE_RESTORE_ROW_ALIGNMENT);
    if (padded_width == 0)
        return;
    if (st->input_column < st->width && st->input_row < st->height)
        ga1280a_consume_image_restore_pixel(ga, color);
    st->input_column++;
    if (st->input_column >= padded_width) {
        st->input_column = 0;
        st->input_row++;
        if (st->input_row >= st->height)
            ga->stream.kind = STREAM_INACTIVE;
    }
}

static void
ga1280a_consume_image_restore_direct16_word(ga1280a_t *ga, uint16_t value)
{
    if (ga->stream.kind != STREAM_IMAGE_RESTORE)
        return;

    ga1280a_image_restore_t *st = &ga->stream.image;

    uint32_t padded_width = ga1280a_align_up(st->width, DIRECT_COLOR16_IMAGE_RESTORE_ROW_ALIGNMENT);
    if (padded_width == 0)
        return;

    if (st->input_column < st->width && st->input_row < st->height) {
        ga1280a_consume_image_restore_pixel(ga, value);

        if (ga->stream.kind != STREAM_IMAGE_RESTORE) {
            return;
        }
    }

    st->input_column++;
    if (st->input_column >= padded_width) {
        st->input_column = 0;
        st->input_row++;
        if (st->input_row >= st->height) {
            ga1280a_finish_image_restore(ga);
        }
    }
}

static void
ga1280a_consume_image_restore_rgb_byte(ga1280a_t *ga, uint8_t value)
{
    if (ga->stream.kind != STREAM_IMAGE_RESTORE)
        return;
    ga1280a_image_restore_t *st          = &ga->stream.image;
    st->byte_accumulator[st->byte_phase] = value;
    st->byte_phase                       = (uint8_t) ((st->byte_phase + 1) % 3);
    if (st->byte_phase == 0) {
        uint32_t color = ((uint32_t) st->byte_accumulator[0] << 16) | ((uint32_t) st->byte_accumulator[1] << 8) | st->byte_accumulator[2];
        ga1280a_consume_image_restore_pixel(ga, color);
    }
}

static void
ga1280a_consume_image_restore_direct16_byte(ga1280a_t *ga, uint8_t value)
{
    if (ga->stream.kind != STREAM_IMAGE_RESTORE)
        return;

    ga1280a_image_restore_t *st = &ga->stream.image;

    if (st->byte_phase == 0) {
        st->byte_accumulator[0] = value;
        st->byte_phase          = 1;
        return;
    }

    uint16_t word  = (uint16_t) (st->byte_accumulator[0] | ((uint16_t) value << 8));
    st->byte_phase = 0;

    ga1280a_consume_image_restore_direct16_word(ga, word);
}

static void
ga1280a_consume_image_restore_byte(ga1280a_t *ga, uint8_t value)
{
    if (ga->plane_mode == PLANE_INDEXED8) {
        ga1280a_consume_image_restore_indexed_pixel(ga, value);
    } else if (ga->plane_mode == PLANE_DIRECTCOLOR16) {
        ga1280a_consume_image_restore_direct16_byte(ga, value);
    } else {
        ga1280a_consume_image_restore_rgb_byte(ga, value);
    }
}

static void
ga1280a_consume_image_restore_word(ga1280a_t *ga, uint16_t value)
{
    if (ga->plane_mode == PLANE_INDEXED8) {
        ga1280a_consume_image_restore_indexed_pixel(ga, value & 0xff);
        ga1280a_consume_image_restore_indexed_pixel(ga, (value >> 8) & 0xff);
    } else if (ga->plane_mode == PLANE_DIRECTCOLOR16) {
        ga1280a_consume_image_restore_direct16_word(ga, value);
    } else {
        ga1280a_consume_image_restore_rgb_byte(ga, (uint8_t) value);
        ga1280a_consume_image_restore_rgb_byte(ga, (uint8_t) (value >> 8));
    }
}

static void
ga1280a_execute_scanline_pixel_read(ga1280a_t *ga)
{
    ga1280a_pixel_read_t *st = &ga->stream.pixel;
    memset(st, 0, sizeof(*st));
    st->x                   = ga->srcx;
    st->y                   = ga->srcy;
    st->width               = (uint32_t) ga->opd1 + 1;
    st->height              = (uint32_t) ga->opd2 + 1;
    ga->stream.kind         = STREAM_PIXEL_READ;
    ga->pdt_read_phase      = 0;
    ga->pdt_write_low_valid = false;
}

static void
ga1280a_execute_rect_pixel_read(ga1280a_t *ga)
{
    ga1280a_pixel_read_t *st = &ga->stream.pixel;
    memset(st, 0, sizeof(*st));

    st->x      = ga->srcx;
    st->y      = ga->srcy;
    st->width  = (uint32_t) ga->opd1 + 1;
    st->height = (uint32_t) ga->opd2 + 1;
    st->row    = 0;
    st->column = 0;

    ga->stream.kind         = STREAM_PIXEL_READ;
    ga->pdt_read_phase      = 0;
    ga->pdt_write_low_valid = false;
}

static void
ga1280a_execute_pixel_read(ga1280a_t *ga)
{
    uint32_t width  = (uint32_t) ga->opd1 + 1;
    uint32_t height = (uint32_t) ga->opd2 + 1;

    if (ga->plane_mode == PLANE_DIRECTCOLOR16 && (width > 1 || height > 1)) {
        ga1280a_execute_rect_pixel_read(ga);
        return;
    }

    if (ga->pop1 == POP1_SCANLINE_PIXEL_READ) {
        ga1280a_execute_scanline_pixel_read(ga);
        return;
    }

    if (ga->plane_mode == PLANE_INDEXED8 && (width > 1 || height > 1)) {
        ga1280a_execute_rect_pixel_read(ga);
        return;
    }

    ga->stream.kind         = STREAM_INACTIVE;
    ga->pdt_write_low_valid = false;

    uint32_t color = ga1280a_read_pixel_color(ga, ga->srcx, ga->srcy);
    if (ga->plane_mode == PLANE_FULLCOLOR24) {
        ga->pdt_latch[0] = (uint16_t) color;
        ga->pdt_latch[1] = (uint16_t) ((color >> 16) & 0x00ff);
        ga->pdt_latch[2] = 0;
        ga->pdt_latch[3] = 0;
    } else {
        uint16_t value   = (uint16_t) color;
        ga->pdt_latch[0] = value;
        ga->pdt_latch[1] = value;
        ga->pdt_latch[2] = value;
        ga->pdt_latch[3] = value;
    }

    ga->pdt            = (uint16_t) color;
    ga->pdt_read_phase = 0;
}

static bool
ga1280a_pixel_read_selected_plane_bit(ga1280a_t *ga, uint32_t x, uint32_t y)
{
    if (x >= ga1280a_pixel_map_width(ga) || y >= ga1280a_pixel_map_height(ga))
        return false;

    uint32_t plane_mask = ga1280a_active_read_plane_mask(ga);
    if (plane_mask == 0)
        return false;

    return (ga1280a_read_packed_pixel(ga, x, y) & plane_mask) != 0;
}

static void
ga1280a_advance_pixel_read_word(ga1280a_t *ga, ga1280a_pixel_read_t *st)
{
    st->column += PIXEL_READ_WORD_WIDTH;
    if (st->column >= st->width) {
        st->column = 0;
        st->row++;
        if (st->row >= st->height)
            ga->stream.kind = STREAM_INACTIVE;
    }
}

static void
ga1280a_advance_pixel_read_columns(ga1280a_t *ga, ga1280a_pixel_read_t *st, uint32_t columns, uint32_t input_width)
{
    st->column += columns;

    if (st->column >= input_width) {
        st->column = 0;
        st->row++;

        if (st->row >= st->height) {
            ga->stream.kind = STREAM_INACTIVE;
        }
    }
}

static uint16_t
ga1280a_read_pixel_read_direct16_word(ga1280a_t *ga)
{
    ga1280a_pixel_read_t *st = &ga->stream.pixel;

    uint32_t input_width = ga1280a_align_up(st->width, DIRECT_COLOR16_IMAGE_RESTORE_ROW_ALIGNMENT);
    if (input_width == 0 || st->row >= st->height) {
        ga->stream.kind = STREAM_INACTIVE;
        return ga->pdt;
    }

    uint16_t value = 0;

    if (st->column < st->width) {
        value = (uint16_t) ga1280a_read_pixel_color(ga, st->x + st->column, st->y + st->row);
    }

    ga->pdt = value;
    ga1280a_advance_pixel_read_columns(ga, st, 1, input_width);
    return value;
}

static uint16_t
ga1280a_read_pixel_read_indexed8_word(ga1280a_t *ga)
{
    ga1280a_pixel_read_t *st          = &ga->stream.pixel;
    uint32_t              input_width = ga1280a_align_up(st->width, INDEXED_IMAGE_RESTORE_ROW_ALIGNMENT);
    if (input_width == 0 || st->row >= st->height) {
        ga->stream.kind = STREAM_INACTIVE;
        return ga->pdt;
    }

    uint16_t value = 0;
    if (st->column < st->width) {
        value = (uint16_t) (ga1280a_read_pixel_color(ga, st->x + st->column, st->y + st->row) & 0xffu);
    }
    if (st->column + 1 < st->width) {
        value |= (uint16_t) ((ga1280a_read_pixel_color(ga, st->x + st->column + 1, st->y + st->row) & 0xffu) << 8);
    }

    ga->pdt = value;
    ga1280a_advance_pixel_read_columns(ga, st, 2, input_width);
    return value;
}

/* A 1 for each pixel of the colour in COL, as GDI makes a monochrome bitmap
   out of a colour one. */
static uint16_t
ga1280a_read_color_compare_word(ga1280a_t *ga)
{
    ga1280a_pixel_read_t *st    = &ga->stream.pixel;
    const uint32_t        mask  = ga1280a_mask_for_active_color(ga);
    uint16_t              value = 0;

    for (uint32_t i = 0; i < PIXEL_READ_WORD_WIDTH; i++) {
        const uint32_t col = st->column + i;

        if ((col < st->width) && (((ga1280a_read_pixel_color(ga, st->x + col, st->y + st->row) ^ ga->col) & mask) == 0))
            value |= ga1280a_pattern_word_bit_mask(i);
    }

    ga->pdt = value;
    ga1280a_advance_pixel_read_word(ga, st);
    return value;
}

static uint16_t
ga1280a_read_pixel_read_word(ga1280a_t *ga)
{
    if (ga->stream.kind != STREAM_PIXEL_READ)
        return ga->pdt;

    if (ga->stream.pixel.compare)
        return ga1280a_read_color_compare_word(ga);
    if (ga->plane_mode == PLANE_DIRECTCOLOR16) {
        return ga1280a_read_pixel_read_direct16_word(ga);
    }
    if (ga->plane_mode == PLANE_INDEXED8 && ga->pop1 != POP1_SCANLINE_PIXEL_READ) {
        return ga1280a_read_pixel_read_indexed8_word(ga);
    }

    ga1280a_pixel_read_t *st    = &ga->stream.pixel;
    uint16_t              value = 0;

    for (uint32_t i = 0; i < PIXEL_READ_WORD_WIDTH; i++) {
        uint32_t col = st->column + i;
        if (col >= st->width || st->row >= st->height)
            continue;

        if (ga1280a_pixel_read_selected_plane_bit(ga, st->x + col, st->y + st->row)) {
            value |= ga1280a_pattern_word_bit_mask(i);
        }
    }

    ga->pdt = value;
    ga1280a_advance_pixel_read_word(ga, st);
    return value;
}

static void
ga1280a_execute_pattern_expand_rectangle(ga1280a_t *ga, bool opaque)
{
    ga1280a_pattern_expand_t *st = &ga->stream.pattern;
    memset(st, 0, sizeof(*st));
    st->x                   = ga->dstx;
    st->y                   = ga->dsty;
    st->width               = (uint32_t) ga->opd1 + 1;
    st->height              = (uint32_t) ga->opd2 + 1;
    st->foreground_color    = ga->fcol;
    st->background_color    = ga->bcol;
    st->foreground_mix      = ga->fmix;
    st->background_mix      = ga->bmix;
    st->opaque              = opaque;
    ga->stream.kind         = STREAM_PATTERN_EXPAND;
    ga->pdt_write_low_valid = false;
}

static void
ga1280a_advance_pattern_expand_chunk(ga1280a_t *ga, ga1280a_pattern_expand_t *st, uint32_t input_width)
{
    st->column += 16;
    if (st->column >= input_width) {
        st->column = 0;
        st->row++;
        if (st->row >= st->height)
            ga->stream.kind = STREAM_INACTIVE;
    }
}

static void
ga1280a_draw_pattern_expand_row(ga1280a_t *ga, ga1280a_pattern_expand_t *st, uint16_t source_word, uint16_t mask_word)
{
    for (uint32_t i = 0; i < 16; i++) {
        uint32_t col = st->column + i;
        if (col >= st->width || st->row >= st->height)
            continue;
        if ((mask_word & ga1280a_pattern_word_bit_mask(i)) == 0)
            continue;
        bool src = ga1280a_pattern_word_bit(source_word, i);
        if (src)
            ga1280a_write_pixel_rop(ga, st->x + col, st->y + st->row, st->foreground_color, st->foreground_mix);
        else if (st->background_mix != MIX_DESTINATION)
            ga1280a_write_pixel_rop(ga, st->x + col, st->y + st->row, st->background_color, st->background_mix);
    }
}

static uint32_t
ga1280a_pattern_expand_input_width(const ga1280a_pattern_expand_t *st)
{
    return ga1280a_align_up(st->width, st->opaque ? 32u : 16u);
}

static void
ga1280a_consume_pattern_expand_word(ga1280a_t *ga, uint16_t value)
{
    if (ga->stream.kind != STREAM_PATTERN_EXPAND)
        return;
    ga1280a_pattern_expand_t *st = &ga->stream.pattern;
    if (st->opaque) {
        ga1280a_draw_pattern_expand_row(ga, st, value, 0xffff);
        ga1280a_advance_pattern_expand_chunk(ga, st, ga1280a_pattern_expand_input_width(st));
        return;
    }
    if (st->word_phase == 0) {
        st->source_word = value;
        st->word_phase  = 1;
    } else {
        ga1280a_draw_pattern_expand_row(ga, st, st->source_word, value);
        st->word_phase = 0;
        ga1280a_advance_pattern_expand_chunk(ga, st, ga1280a_pattern_expand_input_width(st));
    }
}

static void
ga1280a_write_pdt_word(ga1280a_t *ga, uint16_t value)
{
    ga->pdt_write_low_valid = false;
    ga->pdt                 = value;
    ga->pdt_latch[0]        = value;
    ga->pdt_read_phase      = 0;

    if (ga->stream.kind == STREAM_IMAGE_RESTORE) {
        ga1280a_consume_image_restore_word(ga, value);
    } else if (ga->stream.kind == STREAM_PIXEL_READ) {
        ga->stream.kind = STREAM_INACTIVE;
    } else if (ga->stream.kind == STREAM_PATTERN_EXPAND) {
        ga1280a_consume_pattern_expand_word(ga, value);
    }
}

static uint16_t
ga1280a_read_pdt_word(ga1280a_t *ga)
{
    if (ga->stream.kind == STREAM_PIXEL_READ)
        return ga1280a_read_pixel_read_word(ga);
    uint8_t  phase     = (uint8_t) (ga->pdt_read_phase & 3);
    uint16_t value     = ga->pdt_latch[phase];
    ga->pdt            = value;
    ga->pdt_read_phase = (uint8_t) ((ga->pdt_read_phase + 1) & 3);
    return value;
}

/* The driver starts this again for each row and sets SRCY only for the first. */
static void
ga1280a_execute_color_compare_read(ga1280a_t *ga)
{
    ga1280a_execute_rect_pixel_read(ga);
    ga->stream.pixel.compare = true;
    ga->srcy += ga->opd2 + 1;
}

/* A short stroke is a direction in bits 7-5, counterclockwise from the right
   in steps of 45 degrees, bit 4 to draw and a length in bits 2-0, the same as
   in an 8514/A but for the shorter length. It draws from DSTX, DSTY, which end
   up on the pixel after its last. */
static void
ga1280a_write_short_stroke(ga1280a_t *ga, uint8_t stroke)
{
    static const int8_t step[8][2] = {
        {  1,  0 },
        {  1, -1 },
        {  0, -1 },
        { -1, -1 },
        { -1,  0 },
        { -1,  1 },
        {  0,  1 },
        {  1,  1 }
    };

    if (!ga->short_stroke)
        return;
    for (int i = stroke & 0x07; i > 0; i--) {
        if (stroke & 0x10)
            ga1280a_write_pixel_rop_signed(ga, (int16_t) ga->dstx, (int16_t) ga->dsty, ga->fcol, ga->fmix);
        ga->dstx += step[stroke >> 5][0];
        ga->dsty += step[stroke >> 5][1];
    }
}

static void
ga1280a_execute_pop2(ga1280a_t *ga, uint16_t opcode)
{
    ga->short_stroke = (opcode == OPCODE_SHORT_STROKE) || (opcode == OPCODE_SHORT_STROKE_ALTERNATE);
    if (ga->short_stroke)
        return;

    if (opcode == OPCODE_SOLID_RECTANGLE || opcode == OPCODE_SOLID_RECTANGLE_SOURCE || opcode == OPCODE_SOLID_RECTANGLE_ALTERNATE) {
        ga1280a_execute_solid_rectangle(ga);
    } else if (opcode == OPCODE_ROP_SOLID_RECTANGLE_FOREGROUND || opcode == OPCODE_ROP_SOLID_RECTANGLE_ALTERNATE || opcode == OPCODE_HGA_ROP_SOLID_RECTANGLE_FOREGROUND) {
        ga1280a_execute_rop_solid_rectangle_foreground(ga);
    } else if (opcode == OPCODE_ROP_RECTANGLE_FOREGROUND) {
        ga1280a_execute_rop_rectangle_foreground(ga);
    } else if (opcode == OPCODE_DSTPHASE_ROP_RECTANGLE_FOREGROUND) {
        ga1280a_execute_dstphase_rop_rectangle_foreground(ga);
    } else if (opcode == OPCODE_HOST_COLOR_EXPAND) {
        ga1280a_execute_host_color_expand(ga);
    } else if (opcode == OPCODE_TILED_RECTANGLE) {
        ga1280a_execute_tiled_rectangle(ga);
    } else if (opcode == OPCODE_PATTERN_EXPAND_RECTANGLE) {
        ga1280a_execute_pattern_expand_rectangle(ga, false);
    } else if (opcode == OPCODE_OPAQUE_PATTERN_EXPAND_RECTANGLE || opcode == OPCODE_OPAQUE_PATTERN_EXPAND_RECTANGLE_ALTERNATE) {
        ga1280a_execute_pattern_expand_rectangle(ga, true);
    } else if (opcode == OPCODE_PIXEL_READ) {
        ga1280a_execute_pixel_read(ga);
    } else if (opcode == OPCODE_COLOR_COMPARE_READ) {
        ga1280a_execute_color_compare_read(ga);
    } else if ((opcode & ~0x0007) == OPCODE_IMAGE_RESTORE) {
        ga1280a_execute_image_restore(ga, (uint8_t) (opcode & 7));
    } else if ((opcode & ~0x0007) == OPCODE_IMAGE_RESTORE_ALTERNATE) {
        ga1280a_execute_rop_image_restore(ga, (uint8_t) (opcode & 7));
    } else if ((opcode & ~0x0007) == OPCODE_HGA_ROP_IMAGE_RESTORE) {
        ga1280a_execute_rop_image_restore(ga, (uint8_t) (opcode & 7));
    } else if ((opcode & ~0x0007) == OPCODE_HGA_COPY_RECTANGLE_BASE) {
        ga1280a_execute_copy_rectangle_with_mix(ga, (uint8_t) (opcode & 7));
    } else if ((opcode & ~0x0007) == OPCODE_HGA_COPY_RECTANGLE_ALT_BASE) {
        if (ga1280a_is_shadow_glyph_mask_copy(ga)) {
            ga1280a_execute_hga_copy_rectangle_alt_with_mix(ga, (uint8_t) (opcode & 7));
        } else {
            ga1280a_execute_shadow_glyph_mask_copy_with_mix(ga, (uint8_t) (opcode & 7));
        }
    } else if ((opcode & ~0x0007) == OPCODE_COPY_RECTANGLE_BASE) {
        if (ga1280a_is_shadow_glyph_mask_copy(ga)) {
            ga1280a_execute_shadow_glyph_mask_copy_with_mix(ga, (uint8_t) (opcode & 7));
        } else {
            ga1280a_execute_copy_rectangle(ga, (uint8_t) (opcode & 7));
        }
    } else if ((opcode & ~0x0007) == OPCODE_SOLID_LINE_BASE) {
        ga1280a_execute_line(ga, (uint8_t) (opcode & 7), 0xffff, false);
    } else if ((opcode & ~0x0007) == OPCODE_STYLED_LINE_BASE) {
        ga1280a_execute_line(ga, (uint8_t) (opcode & 7), ga->lins, false);
    } else if ((opcode & ~0x0007) == OPCODE_ROP_LINE_BASE || (opcode & ~0x0007) == OPCODE_HGA_ROP_LINE_BASE) {
        ga1280a_execute_line(ga, (uint8_t) (opcode & 7), ga->lins, true);
    } else {
        ga1280a_log("GA-1280A: unknown POP2 command %04X\n", opcode);
    }
}
static uint32_t
ga1280a_rgb555_to_xrgb(uint16_t c)
{
    const uint32_t r = (c >> 10) & 0x1f;
    const uint32_t g = (c >> 5) & 0x1f;
    const uint32_t b = c & 0x1f;

    return (((r << 3) | (r >> 2)) << 16) | (((g << 3) | (g >> 2)) << 8) | (b << 3) | (b >> 2);
}

static uint32_t
ga1280a_rgb565_to_xrgb(uint16_t c)
{
    uint32_t r = (c >> 11) & 0x1f;
    uint32_t g = (c >> 5) & 0x3f;
    uint32_t b = c & 0x1f;
    r          = (r << 3) | (r >> 2);
    g          = (g << 2) | (g >> 4);
    b          = (b << 3) | (b >> 2);
    return (r << 16) | (g << 8) | b;
}

static uint8_t
ga1280a_display_palette_index(ga1280a_t *ga, uint32_t pixel)
{
    if (ga1280a_indexed8_plane_page_context(ga)) {
        uint32_t mask = ga->vdac_mask & 0xffu;
        if (mask != 0 && mask != 0xffu) {
            return (uint8_t) ga1280a_unpack_color_from_plane_mask(ga, pixel, mask);
        }
    }
    return (uint8_t) pixel;
}

static uint32_t
ga1280a_pixel_to_xrgb(ga1280a_t *ga, uint32_t pixel)
{
    if (ga->plane_mode == PLANE_INDEXED8) {
        uint8_t index = ga1280a_display_palette_index(ga, pixel);
        return ((uint32_t) ga->palette[index][0] << 16) | ((uint32_t) ga->palette[index][1] << 8) | ga->palette[index][2];
    }
    if (ga->plane_mode == PLANE_DIRECTCOLOR16)
        return (ga->vdac_command[1] & VDAC_COMMAND1_565) ? ga1280a_rgb565_to_xrgb((uint16_t) pixel)
                                                         : ga1280a_rgb555_to_xrgb((uint16_t) pixel);
    return pixel & 0x00ffffff;
}

static uint32_t
ga1280a_cursor_color_xrgb(ga1280a_t *ga, int index)
{
    index &= 1;
    return ((uint32_t) ga->cursor_colors[index][0] << 16) | ((uint32_t) ga->cursor_colors[index][1] << 8) | ga->cursor_colors[index][2];
}

static void
ga1280a_render_cursor(ga1280a_t *ga, int width, int height)
{
    /* A driver that writes fewer bytes than the whole pattern leaves the
       write index part way through. NP21/W then draws the pattern moved on
       by the missing bytes, which read as 0; Windows 3.1's 64K-colour driver
       depends on it. */
    const int      skip = (CURSOR_PATTERN_BYTES - ga->cursor_pattern_index) & (CURSOR_PATTERN_BYTES - 1);
    const bool     large = ga1280a_cursor64(ga);
    const int      size  = large ? 64 : 32;
    const int      cx    = (int) ga->cursor_x - size;
    const int      cy    = (int) ga->cursor_y - size;
    const uint32_t fg   = ga1280a_cursor_color_xrgb(ga, 0);
    const uint32_t bg   = ga1280a_cursor_color_xrgb(ga, 1);

    if (!ga->cursor_visible)
        return;

    for (int y = 0; y < size; y++) {
        const int dy = cy + y;
        if ((dy < 0) || (dy >= height))
            continue;
        for (int x = 0; x < size; x++) {
            const int dx = cx + x;
            if ((dx < 0) || (dx >= width))
                continue;
            const int      xor_index = y * (size / 8) + (x >> 3) - (large ? 0 : skip);
            const int      and_index = xor_index + (large ? CURSOR64_PLANE_BYTES : CURSOR_MASK_BYTES);
            const uint8_t *pattern   = large ? ga->cursor64_pattern : ga->cursor.cursor_pattern;
            const uint8_t  bit       = 0x80 >> (x & 7);
            const bool     xor_bit   = (xor_index >= 0) && (pattern[xor_index] & bit);
            const bool     and_bit   = (and_index >= 0) && (pattern[and_index] & bit);
            uint32_t      *p         = &ga->monitor->target_buffer->line[dy][dx];

            if (!and_bit)
                *p = xor_bit ? fg : bg;
            else if (xor_bit)
                *p ^= 0x00ffffff;
        }
    }
}

static void
ga1280a_render_frame(ga1280a_t *ga)
{
    monitor_t     *monitor    = ga->monitor;
    const int      width      = (int) ga->active_width;
    const int      height     = (int) ga->active_height;
    const uint32_t bpp        = ga1280a_bytes_per_pixel(ga);
    const uint32_t map_pixels = ga1280a_pixel_map_width(ga) * ga1280a_pixel_map_height(ga);
    const uint32_t stride     = ga1280a_pixel_map_width(ga);
    const uint32_t start      = (ga1280a_display_start(ga) * ga1280a_display_pixels_per_crtc_unit(ga)) % map_pixels;
    uint32_t       pens[256];

    if (!monitor->target_buffer)
        return;

    if (ga->plane_mode == PLANE_INDEXED8) {
        for (int i = 0; i < 256; i++)
            pens[i] = ga1280a_pixel_to_xrgb(ga, i);
    }

    video_wait_for_buffer_monitor(monitor);
    for (int y = 0; y < height; y++) {
        uint32_t *dst = monitor->target_buffer->line[y];
        uint32_t  pos = (start + (uint32_t) y * stride) % map_pixels;

        for (int x = 0; x < width; x++) {
            const uint32_t off = pos * bpp;

            if (off + bpp > GA1280A_VRAM_BYTES)
                dst[x] = 0;
            else if (bpp == 1)
                dst[x] = pens[ga->vram[off]];
            else if (bpp == 2)
                dst[x] = ga1280a_pixel_to_xrgb(ga, ga->vram[off] | (ga->vram[off + 1] << 8));
            else
                dst[x] = ga->vram[off] | (ga->vram[off + 1] << 8) | (ga->vram[off + 2] << 16);
            if (++pos == map_pixels)
                pos = 0;
        }
    }
    ga1280a_render_cursor(ga, width, height);

    if ((monitor->mon_xsize != width) || (monitor->mon_ysize != height) || video_force_resize_get_monitor(monitor)) {
        monitor->mon_xsize = width;
        monitor->mon_ysize = height;
        set_screen_size_monitor(width, height, monitor);
        video_force_resize_set_monitor(0, monitor);
    }
    video_blit_memtoscreen_monitor(0, 0, width, height, monitor);
    monitor->mon_res_x = width;
    monitor->mon_res_y = height;
    monitor->mon_bpp   = (int) bpp * 8;
}

/* The board's refresh rate, which the registers do not give: the dot clock is
   not known, but GAINIT's modes are. */
static double
ga1280a_frame_period(const ga1280a_t *ga)
{
    for (size_t i = 0; i < (sizeof(mode_refresh_table) / sizeof(mode_refresh_table[0])); i++) {
        if ((mode_refresh_table[i].h == ga->crtc_registers[CRTC_INDEX_HORIZONTAL_TOTAL]) && (mode_refresh_table[i].v == ga->crtc_registers[CRTC_INDEX_VERTICAL_TOTAL]))
            return 1000000.0 / mode_refresh_table[i].hz;
    }
    return 1000000.0 / 60.0;
}

static void
ga1280a_poll(void *priv)
{
    ga1280a_t *ga     = priv;
    uint32_t   total  = ga->crtc_registers[CRTC_INDEX_VERTICAL_TOTAL] + 1;
    uint32_t   active = ga->crtc_registers[CRTC_INDEX_VERTICAL_DISPLAY_END] + 1;
    double     blank;

    if ((total <= 1) || (active <= 1)) {
        total  = 525;
        active = 480;
    }
    blank = (active < total) ? (double) (total - active) / total : 1.0 / total;

    ga->in_vblank = !ga->in_vblank;
    if (ga->in_vblank && ga->output) {
        if (ga->updated || video_force_resize_get_monitor(ga->monitor)) {
            ga->updated = false;
            ga1280a_render_frame(ga);
        }
        frames++;
    }
    timer_advance_u64(&ga->timer,
                      (uint64_t) (ga1280a_frame_period(ga) * (ga->in_vblank ? blank : 1.0 - blank) * TIMER_USEC));
}

/* The board's relay passes the PC-98's own display through to the monitor
   until MOD2 bit 7 selects the board. */
static void
ga1280a_update_output(ga1280a_t *ga)
{
    const bool output = (ga->mod2 & 0x80) != 0;

    ga->updated = true;
    if (output == ga->output)
        return;
    ga->output = output;
    video_set_override(output);
    video_force_resize_set_monitor(1, ga->monitor);
}

static uint8_t
ga1280a_in(uint16_t port, void *priv)
{
    ga1280a_t *ga = priv;
    uint8_t    selector;
    uint8_t    offset;
    uint8_t    ret;

    if (ga1280a_decode_port(port, &selector, &offset) && ga1280a_read_byte(ga, selector, offset, &ret))
        return ret;
    return 0xff;
}

static uint16_t
ga1280a_inw(uint16_t port, void *priv)
{
    ga1280a_t *ga = priv;
    uint8_t    selector;
    uint8_t    offset;
    uint16_t   ret;

    if (!(port & 1) && ga1280a_decode_port(port, &selector, &offset) && ga1280a_read_word(ga, selector, offset, &ret))
        return ret;
    ret = ga1280a_in(port, priv);
    return ret | (ga1280a_in(port + 1, priv) << 8);
}

static void
ga1280a_out(uint16_t port, uint8_t val, void *priv)
{
    ga1280a_t *ga = priv;
    uint8_t    selector;
    uint8_t    offset;

    if (ga1280a_decode_port(port, &selector, &offset))
        ga1280a_write_byte(ga, selector, offset, val);
}

static void
ga1280a_outw(uint16_t port, uint16_t val, void *priv)
{
    ga1280a_t *ga = priv;
    uint8_t    selector;
    uint8_t    offset;

    if (!(port & 1) && ga1280a_decode_port(port, &selector, &offset) && ga1280a_write_word(ga, selector, offset, val))
        return;
    ga1280a_out(port, val & 0xff, priv);
    ga1280a_out(port + 1, val >> 8, priv);
}

static uint8_t
ga1280a_window_readb(uint32_t addr, void *priv)
{
    ga1280a_t *ga = priv;
    uint32_t   offset;
    uint8_t    ret;

    cycles -= video_timing_get(&ga->timing)->read_b;
    if (ga1280a_mapped_register_offset(ga, addr, &offset) && ga1280a_mapped_register_read_byte(ga, offset, &ret))
        return ret;
    return ga1280a_window_offset(ga, addr, &offset) ? ga1280a_host_window_read(ga, offset) : 0xff;
}

static uint16_t
ga1280a_window_readw(uint32_t addr, void *priv)
{
    ga1280a_t *ga = priv;
    uint32_t   offset;
    uint16_t   ret;

    if (ga1280a_mapped_register_offset(ga, addr, &offset) && ga1280a_mapped_register_read_word(ga, offset, &ret)) {
        cycles -= video_timing_get(&ga->timing)->read_w;
        return ret;
    }
    ret = ga1280a_window_readb(addr, priv);
    return ret | (ga1280a_window_readb(addr + 1, priv) << 8);
}

static void
ga1280a_window_writeb(uint32_t addr, uint8_t val, void *priv)
{
    ga1280a_t *ga = priv;
    uint32_t   offset;

    cycles -= video_timing_get(&ga->timing)->write_b;
    if (ga1280a_window_offset(ga, addr, &offset))
        ga1280a_host_window_write(ga, offset, val);
    else if (ga1280a_mapped_register_offset(ga, addr, &offset))
        ga1280a_mapped_register_write_byte(ga, offset, val);
}

static void
ga1280a_window_writew(uint32_t addr, uint16_t val, void *priv)
{
    ga1280a_t *ga = priv;
    uint32_t   offset;

    if (ga1280a_mapped_register_offset(ga, addr, &offset) && ga1280a_mapped_register_write_word(ga, offset, val)) {
        cycles -= video_timing_get(&ga->timing)->write_w;
        return;
    }
    ga1280a_window_writeb(addr, val & 0xff, priv);
    ga1280a_window_writeb(addr + 1, val >> 8, priv);
}

static uint8_t
ga1280a_flat_readb(uint32_t addr, void *priv)
{
    ga1280a_t *ga = priv;

    cycles -= video_timing_get(&ga->timing)->read_b;
    return ga1280a_flat_aperture_read_byte_at_offset(ga, addr & 0xffff);
}

static uint16_t
ga1280a_flat_readw(uint32_t addr, void *priv)
{
    ga1280a_t *ga = priv;

    cycles -= video_timing_get(&ga->timing)->read_w;
    return ga1280a_flat_aperture_read_word_at_offset(ga, addr & 0xffff);
}

static void
ga1280a_flat_writeb(uint32_t addr, uint8_t val, void *priv)
{
    ga1280a_t *ga = priv;

    cycles -= video_timing_get(&ga->timing)->write_b;
    ga1280a_flat_aperture_write_byte_at_offset(ga, addr & 0xffff, val);
}

static void
ga1280a_flat_writew(uint32_t addr, uint16_t val, void *priv)
{
    ga1280a_t *ga = priv;

    cycles -= video_timing_get(&ga->timing)->write_w;
    ga1280a_flat_aperture_write_word_at_offset(ga, addr & 0xffff, val);
}

/* The window that register 0Fh places holds only the registers, whatever WBA1
   and the mode register say. I-O DATA's Windows 95 driver sets the board up
   through it. */
static bool
ga1280a_register_window_address(uint32_t addr, uint8_t *selector, uint8_t *regoff, uint8_t *byteoff)
{
    return ga1280a_mapped_register_address_at(addr & (REGISTER_WINDOW_BYTES - 1),
                                              COMPATIBILITY_MAPPED_REGISTER_BASE_OFFSET,
                                              COMPATIBILITY_MAPPED_REGISTER_PLUS_TWO_OFFSET,
                                              selector, regoff, byteoff);
}

static uint8_t
ga1280a_register_window_readb(uint32_t addr, void *priv)
{
    ga1280a_t *ga = priv;
    uint8_t    selector;
    uint8_t    regoff;
    uint8_t    byteoff;
    uint8_t    ret;

    cycles -= video_timing_get(&ga->timing)->read_b;
    if (ga1280a_register_window_address(addr, &selector, &regoff, &byteoff) &&
        ga1280a_decoded_register_read_byte(ga, selector, regoff, byteoff, &ret))
        return ret;
    return 0xff;
}

static uint16_t
ga1280a_register_window_readw(uint32_t addr, void *priv)
{
    ga1280a_t *ga = priv;
    uint8_t    selector;
    uint8_t    regoff;
    uint8_t    byteoff;
    uint16_t   ret;

    if (!(addr & 1) && ga1280a_register_window_address(addr, &selector, &regoff, &byteoff) &&
        ga1280a_read_word(ga, selector, regoff, &ret)) {
        cycles -= video_timing_get(&ga->timing)->read_w;
        return ret;
    }
    ret = ga1280a_register_window_readb(addr, priv);
    return ret | (ga1280a_register_window_readb(addr + 1, priv) << 8);
}

static void
ga1280a_register_window_writeb(uint32_t addr, uint8_t val, void *priv)
{
    ga1280a_t *ga = priv;
    uint8_t    selector;
    uint8_t    regoff;
    uint8_t    byteoff;

    cycles -= video_timing_get(&ga->timing)->write_b;
    if (ga1280a_register_window_address(addr, &selector, &regoff, &byteoff))
        ga1280a_decoded_register_write_byte(ga, selector, regoff, byteoff, val);
}

static void
ga1280a_register_window_writew(uint32_t addr, uint16_t val, void *priv)
{
    ga1280a_t *ga = priv;
    uint8_t    selector;
    uint8_t    regoff;
    uint8_t    byteoff;

    if (!(addr & 1) && ga1280a_register_window_address(addr, &selector, &regoff, &byteoff) &&
        ga1280a_write_word(ga, selector, regoff, val)) {
        cycles -= video_timing_get(&ga->timing)->write_w;
        return;
    }
    ga1280a_register_window_writeb(addr, val & 0xff, priv);
    ga1280a_register_window_writeb(addr + 1, val >> 8, priv);
}

/* Set the part of [base, base + size) that lies in [start, end). */
static void
ga1280a_clip_range(uint32_t base, uint32_t size, uint32_t start, uint32_t end, uint32_t *out_base, uint32_t *out_size)
{
    const uint32_t lo = (base > start) ? base : start;
    const uint32_t hi = ((base + size) < end) ? (base + size) : end;

    *out_base = (hi > lo) ? lo : 0;
    *out_size = (hi > lo) ? (hi - lo) : 0;
}

static void
ga1280a_set_map(mem_mapping_t *map, uint32_t base, uint32_t size)
{
    if (size)
        mem_mapping_set_addr(map, base, size);
    else
        mem_mapping_disable(map);
}

/* A window closed through WBA1 still answers at its register apertures, which
   then repeat with the window's size over C0000h-EFFFFh. Leave any page that
   something else answers in, such as a board's ROM, to that. */
static void
ga1280a_map_closed_window(ga1280a_t *ga)
{
    const uint32_t stride = ga->decode.closed_stride;
    int            used   = 0;

    for (uint32_t base = CONVENTIONAL_WINDOW_BASE; stride && (base < E_PLANE_WINDOW_END); base += stride) {
        const uint32_t page[2] = { base + COMPATIBILITY_MAPPED_REGISTER_BASE_OFFSET, base + stride - 0x100 };

        for (int i = 0; (i < 2) && (used < GA1280A_CLOSED_MAPS); i++) {
            const uint32_t addr = page[i] & ~0xfffu;

            if ((addr >= E_PLANE_WINDOW_END) || ((addr >= E_PLANE_WINDOW_BASE) && !ga->decode.e_plane_closed))
                continue;
            if (!read_mapping[addr >> MEM_GRANULARITY_BITS] && !write_mapping[addr >> MEM_GRANULARITY_BITS])
                mem_mapping_set_addr(&ga->closed_map[used++], addr, 0x1000);
        }
    }
}

static void
ga1280a_update_mappings(ga1280a_t *ga)
{
    const int        gfx          = pc98_gfx_mode();
    const bool       e_plane_free = !(gfx & (PC98_GFX_16COLOR | PC98_GFX_256COLOR));
    ga1280a_decode_t decode;

    memset(&decode, 0, sizeof(decode));
    if (ga->mod2 & 0x80) {
        if (ga->mmio.host_window_enabled) {
            ga1280a_clip_range(ga->mmio.host_window_base, ga->mmio.host_window_bytes,
                               CONVENTIONAL_WINDOW_BASE, E_PLANE_WINDOW_BASE,
                               &decode.window_base, &decode.window_size);
            if (e_plane_free)
                ga1280a_clip_range(ga->mmio.host_window_base, ga->mmio.host_window_bytes,
                                   E_PLANE_WINDOW_BASE, E_PLANE_WINDOW_END,
                                   &decode.e_plane_base, &decode.e_plane_size);
        } else if (ga->mmio.closed_mapped_register_enabled) {
            decode.closed_stride  = ga->mmio.closed_mapped_register_mask + 1;
            decode.e_plane_closed = e_plane_free;
        }
    }
    decode.flat = !(gfx & PC98_GFX_256COLOR);
    /* The Windows 3.1 drivers give register 0Fh WBA1's own address, where the
       registers already answer. */
    if (ga->rwba & RWBA_ENABLE) {
        const uint32_t base = (uint32_t) (ga->rwba & RWBA_ADDRESS_MASK) << 12;

        if ((base >= 0x100000) && (base != FLAT_APERTURE_BASE))
            decode.register_base = base;
    }

    if (!memcmp(&decode, &ga->decode, sizeof(decode)))
        return;

    if (ga->decode.closed_stride) {
        for (int i = 0; i < GA1280A_CLOSED_MAPS; i++) {
            if (ga->closed_map[i].enable)
                mem_mapping_disable(&ga->closed_map[i]);
        }
    }
    memcpy(&ga->decode, &decode, sizeof(decode));
    ga1280a_set_map(&ga->window_map, decode.window_base, decode.window_size);
    ga1280a_set_map(&ga->e_plane_map, decode.e_plane_base, decode.e_plane_size);
    ga1280a_set_map(&ga->flat_map, FLAT_APERTURE_BASE, decode.flat ? FLAT_APERTURE_BYTES : 0);
    ga1280a_set_map(&ga->register_map, decode.register_base, decode.register_base ? REGISTER_WINDOW_BYTES : 0);
    ga1280a_map_closed_window(ga);
}

static void
ga1280a_gfx_mode_changed(void *priv)
{
    ga1280a_update_mappings((ga1280a_t *) priv);
}

static void
ga1280a_reset(void *priv)
{
    ga1280a_t *ga = priv;

    memset(ga, 0, offsetof(ga1280a_t, vram));
    ga->clip_ex               = DEFAULT_WIDTH - 1;
    ga->clip_ey               = DEFAULT_HEIGHT - 1;
    ga->last_wba1_window_size = WINSIZE_DISABLED;
    ga->active_width          = DEFAULT_WIDTH;
    ga->active_height         = DEFAULT_HEIGHT;
    ga->plane_mode            = PLANE_INDEXED8;
    ga->stream.kind           = STREAM_INACTIVE;
    memset(ga->rop_pattern, 0xff, sizeof(ga->rop_pattern));
    memset(ga->cursor.planes.cursor_and_pattern, 0xff, sizeof(ga->cursor.planes.cursor_and_pattern));
    ga1280a_rebuild_mmio_cache(ga);
    ga1280a_update_output(ga);
}

static void
ga1280a_add_window(mem_mapping_t *map, ga1280a_t *ga)
{
    mem_mapping_add(map, 0, 0,
                    ga1280a_window_readb, ga1280a_window_readw, NULL,
                    ga1280a_window_writeb, ga1280a_window_writew, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, ga);
    mem_mapping_disable(map);
}

static void *
ga1280a_init(UNUSED(const device_t *info))
{
    ga1280a_t *ga = calloc(1, sizeof(*ga));

    ga->vram    = calloc(1, GA1280A_VRAM_BYTES);
    ga->monitor = video_monitor_pending;
    video_inform_card(&ga->timing, &timing_ga1280a, VIDEO_FLAG_TYPE_SPECIAL, ga->monitor);

    ga1280a_add_window(&ga->window_map, ga);
    ga1280a_add_window(&ga->e_plane_map, ga);
    for (int i = 0; i < GA1280A_CLOSED_MAPS; i++)
        ga1280a_add_window(&ga->closed_map[i], ga);
    mem_mapping_add(&ga->flat_map, 0, 0,
                    ga1280a_flat_readb, ga1280a_flat_readw, NULL,
                    ga1280a_flat_writeb, ga1280a_flat_writew, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, ga);
    mem_mapping_disable(&ga->flat_map);
    mem_mapping_add(&ga->register_map, 0, 0,
                    ga1280a_register_window_readb, ga1280a_register_window_readw, NULL,
                    ga1280a_register_window_writeb, ga1280a_register_window_writew, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, ga);
    mem_mapping_disable(&ga->register_map);

    for (uint16_t selector = 0x01; selector <= 0x1f; selector++)
        io_sethandler((selector << 8) | DEFAULT_GAPORT, 4, ga1280a_in, ga1280a_inw, NULL,
                      ga1280a_out, ga1280a_outw, NULL, ga);
    io_sethandler(FIXED_WINDOW_PORT, 2, ga1280a_in, ga1280a_inw, NULL, ga1280a_out, ga1280a_outw, NULL, ga);

    pc98_gfx_mode_listen(ga1280a_gfx_mode_changed, ga);
    ga1280a_reset(ga);
    timer_add(&ga->timer, ga1280a_poll, ga, 1);

    return ga;
}

static void
ga1280a_close(void *priv)
{
    ga1280a_t *ga = priv;

    pc98_gfx_mode_listen(NULL, NULL);
    free(ga->vram);
    free(ga);
}

static void
ga1280a_force_redraw(void *priv)
{
    ga1280a_t *ga = priv;

    ga->updated = true;
}

const device_t pc98_iodata_ga1280a_device = {
    .name          = "I-O DATA GA-1280A",
    .internal_name = "pc98_iodata_ga1280a",
    .flags         = DEVICE_CBUS,
    .local         = 0,
    .init          = ga1280a_init,
    .close         = ga1280a_close,
    .reset         = ga1280a_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = ga1280a_force_redraw,
    .config        = NULL
};
