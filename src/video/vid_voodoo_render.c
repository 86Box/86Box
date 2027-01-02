/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          3DFX Voodoo emulation.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *
 *          Copyright 2008-2020 Sarah Walker.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stddef.h>
#include <wchar.h>
#include <math.h>
#if defined(_M_ARM64) && defined(_MSC_VER)
#    include <intrin.h>
#endif
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/machine.h>
#include <86box/device.h>
#include <86box/mem.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/plat.h>
#include <86box/thread.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/vid_voodoo_common.h>
#include <86box/vid_voodoo_dither.h>
#include <86box/vid_voodoo_regs.h>
#include <86box/vid_voodoo_render.h>
#include <86box/vid_voodoo_texture.h>


typedef struct voodoo_state_t {
    int      xdir;
    uint32_t base_r, base_g, base_b, base_a, base_z;
    struct {
        int64_t base_s, base_t, base_w;
        int     lod;
    } tmu[2];
    int64_t base_w;
    int     lod;
    int     lod_min[2], lod_max[2];
    int     y;
    int32_t dxAB, dxAC, dxBC;
    int     tex_b[2], tex_g[2], tex_r[2], tex_a[2];
    int     tex_s, tex_t;
    int     clamp_s[2], clamp_t[2];

    int32_t vertexAx, vertexAy, vertexBx, vertexBy, vertexCx, vertexCy;

    uint32_t *tex[2][LOD_MAX + 1];
    int       tformat;

    int *tex_w_mask[2];
    int *tex_h_mask[2];
    int *tex_shift[2];
    int *tex_lod[2];

    uint16_t *fb_mem, *aux_mem;

    int32_t ib, ig, ir, ia;
    int32_t z;

    /*Aligned for loads of pairs*/
    _Alignas(16) int64_t tmu0_s;
    int64_t tmu0_t;
    int64_t tmu1_s, tmu1_t;
    int64_t tmu0_w, tmu1_w;
    int64_t w;

    int pixel_count, texel_count;
    int x, x2, x_end;

    uint32_t w_depth;
    uint32_t real_y;

    int lod_frac[2];

    uint32_t stipple;

    /*TMU1's (1 << 48) / W and the LOD term from it, for TMU0 to use*/
    int64_t w_reciprocal;
    int     w_reciprocal_log2;

    /*What a pixel adds to ib..ia, to tmu0_s..texel_count and to z, in the order of those. The recompiled code
      adds several at once.*/
    _Alignas(16) uint32_t pixel_step_rgba[4];
    uint64_t pixel_step_stw[7];
    uint32_t pixel_step_count[2];
    uint32_t pixel_step_z;

    /*What the recompiled code needs of every mip level, see voodoo_codegen_texture_levels()*/
#if (defined __aarch64__ || defined _M_ARM64)
    struct {
        const uint32_t *texels;
        uint64_t        layout;
    } tex_level[LOD_MAX + 1][2];
#elif (defined __amd64__ || defined _M_X64)
    int64_t  tex_round[2][LOD_MAX + 1];
    uint32_t tex_shifts[2][LOD_MAX + 1];
#endif
} voodoo_state_t;

#ifdef ENABLE_VOODOO_RENDER_LOG
int voodoo_render_do_log = ENABLE_VOODOO_RENDER_LOG;

static void
voodoo_render_log(const char *fmt, ...)
{
    va_list ap;

    if (voodoo_render_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define voodoo_render_log(fmt, ...)
#endif

static uint8_t logtable[256] = {
    0x00, 0x01, 0x02, 0x04, 0x05, 0x07, 0x08, 0x09, 0x0b, 0x0c, 0x0e, 0x0f, 0x10, 0x12, 0x13, 0x15,
    0x16, 0x17, 0x19, 0x1a, 0x1b, 0x1d, 0x1e, 0x1f, 0x21, 0x22, 0x23, 0x25, 0x26, 0x27, 0x28, 0x2a,
    0x2b, 0x2c, 0x2e, 0x2f, 0x30, 0x31, 0x33, 0x34, 0x35, 0x36, 0x38, 0x39, 0x3a, 0x3b, 0x3d, 0x3e,
    0x3f, 0x40, 0x41, 0x43, 0x44, 0x45, 0x46, 0x47, 0x49, 0x4a, 0x4b, 0x4c, 0x4d, 0x4e, 0x50, 0x51,
    0x52, 0x53, 0x54, 0x55, 0x57, 0x58, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x60, 0x61, 0x62, 0x63,
    0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x6c, 0x6d, 0x6e, 0x6f, 0x70, 0x71, 0x72, 0x73, 0x74,
    0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x7b, 0x7c, 0x7d, 0x7e, 0x7f, 0x80, 0x81, 0x83, 0x84, 0x85,
    0x86, 0x87, 0x88, 0x89, 0x8a, 0x8b, 0x8c, 0x8c, 0x8d, 0x8e, 0x8f, 0x90, 0x91, 0x92, 0x93, 0x94,
    0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0x9b, 0x9c, 0x9d, 0x9e, 0x9f, 0xa0, 0xa1, 0xa2, 0xa2, 0xa3,
    0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xad, 0xae, 0xaf, 0xb0, 0xb1, 0xb2,
    0xb3, 0xb4, 0xb5, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xbb, 0xbc, 0xbc, 0xbd, 0xbe, 0xbf, 0xc0,
    0xc1, 0xc2, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc8, 0xc9, 0xca, 0xcb, 0xcc, 0xcd, 0xcd,
    0xce, 0xcf, 0xd0, 0xd1, 0xd1, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xda,
    0xdb, 0xdc, 0xdd, 0xde, 0xde, 0xdf, 0xe0, 0xe1, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe5, 0xe6, 0xe7,
    0xe8, 0xe8, 0xe9, 0xea, 0xeb, 0xeb, 0xec, 0xed, 0xee, 0xef, 0xef, 0xf0, 0xf1, 0xf2, 0xf2, 0xf3,
    0xf4, 0xf5, 0xf5, 0xf6, 0xf7, 0xf7, 0xf8, 0xf9, 0xfa, 0xfa, 0xfb, 0xfc, 0xfd, 0xfd, 0xfe, 0xff
};

/*voodoo_tmu_fetch() computes _w = (1 << 48) / W, where W carries 32 fraction bits.
  That makes log2(_w) = 16 + log2(1 / W), so this offset is subtracted to get the per-pixel LOD term.*/
#define W_RECIPROCAL_LOG2_OFFSET 16

static __inline int
fastlog(uint64_t val)
{
    uint64_t oldval = val;
    int      exp    = 63;
    int      frac;

    if (!val || val & (1ULL << 63))
        return 0x80000000;

    if (!(val & 0xffffffff00000000)) {
        exp -= 32;
        val <<= 32;
    }
    if (!(val & 0xffff000000000000)) {
        exp -= 16;
        val <<= 16;
    }
    if (!(val & 0xff00000000000000)) {
        exp -= 8;
        val <<= 8;
    }
    if (!(val & 0xf000000000000000)) {
        exp -= 4;
        val <<= 4;
    }
    if (!(val & 0xc000000000000000)) {
        exp -= 2;
        val <<= 2;
    }
    if (!(val & 0x8000000000000000)) {
        exp -= 1;
        val <<= 1;
    }

    if (exp >= 8)
        frac = (oldval >> (exp - 8)) & 0xff;
    else
        frac = (oldval << (8 - exp)) & 0xff;

    return (exp << 8) | logtable[frac];
}

static inline int
voodoo_fls(uint16_t val)
{
    int num = 0;

#if 0
    voodoo_render_log("fls(%04x) = ", val);
#endif
    if (!(val & 0xff00)) {
        num += 8;
        val <<= 8;
    }
    if (!(val & 0xf000)) {
        num += 4;
        val <<= 4;
    }
    if (!(val & 0xc000)) {
        num += 2;
        val <<= 2;
    }
    if (!(val & 0x8000)) {
        num += 1;
        val <<= 1;
    }
#if 0
    voodoo_render_log("%i %04x\n", num, val);
#endif
    return num;
}

/*S/T/W values and their gradients carry 32 fraction bits.*/
#define VOODOO_STW_FIXED_POINT_ONE 4294967296.0

/*log2(1 + i / 256) for i = 0..256, for voodoo_fast_log2().*/
static double voodoo_log2_table[257];

void
voodoo_lod_table_init(void)
{
    for (int i = 0; i <= 256; i++)
        voodoo_log2_table[i] = log2(1.0 + i / 256.0);
}

/*log2 of a positive double: the exponent from its bits, the mantissa from the table, linearly interpolated.
  Perspective-corrected textures need a new LOD every few pixels, so this is called far more often than libm's log2() can afford.
  The result stays within 3e-6 of log2(); one step of the 8.8 LOD is 1/128 of log2(gradient_squared), so at most a value right on a step changes by 1.*/
static inline double
voodoo_fast_log2(double val)
{
    const int    mantissa_bits_below_index = 44;
    const double index_fraction_scale      = 1.0 / (double) (1ULL << mantissa_bits_below_index);
    uint64_t     bits;
    int          exponent;
    int          index;
    double       fraction;

    memcpy(&bits, &val, sizeof(bits));
    exponent = (int) ((bits >> 52) & 0x7ff) - 1023;
    index    = (int) ((bits >> mantissa_bits_below_index) & 0xff);
    fraction = (double) (bits & ((1ULL << mantissa_bits_below_index) - 1)) * index_fraction_scale;

    return exponent + voodoo_log2_table[index] + (voodoo_log2_table[index + 1] - voodoo_log2_table[index]) * fraction;
}

/*LOD in 8.8 fixed point from screen-space texture gradients: log2 of the longer of the X and Y gradient vectors.
  For perspective-corrected textures the gradients are still multiplied by W; voodoo_tmu_fetch() adds log2(1 / W) per pixel.*/
static int
voodoo_lod_from_gradients(double dsdx, double dtdx, double dsdy, double dtdy)
{
    const double lod_fixed_point_one       = 256.0;      /*LOD values are 8.8 fixed point*/
    const int    lod_base_without_gradient = -(64 << 8); /*log2(0) is undefined; this is far below any lod_min, so the LOD clamps to lod_min*/
    double       gradient_squared_x        = dsdx * dsdx + dtdx * dtdx;
    double       gradient_squared_y        = dsdy * dsdy + dtdy * dtdy;
    double       gradient_squared          = (gradient_squared_x > gradient_squared_y) ? gradient_squared_x : gradient_squared_y;
    double       log2_gradient;

    if (gradient_squared <= 0.0)
        return lod_base_without_gradient;

    /*log2(sqrt(x)) = log2(x) / 2*/
    log2_gradient = voodoo_fast_log2(gradient_squared) / 2.0;

    return (int) (log2_gradient * lod_fixed_point_one);
}

/*Per-triangle base LOD in 8.8 fixed point from the S/W and T/W gradients.
  This is exact for textures without perspective correction, perspective-corrected textures refine it for short parts of each span with voodoo_span_part_lod_base().*/
static int
voodoo_triangle_lod_base(const voodoo_params_t *params, int tmu)
{
    double dsdx = (double) params->tmu[tmu].dSdX / VOODOO_STW_FIXED_POINT_ONE;
    double dtdx = (double) params->tmu[tmu].dTdX / VOODOO_STW_FIXED_POINT_ONE;
    double dsdy = (double) params->tmu[tmu].dSdY / VOODOO_STW_FIXED_POINT_ONE;
    double dtdy = (double) params->tmu[tmu].dTdY / VOODOO_STW_FIXED_POINT_ONE;

    return voodoo_lod_from_gradients(dsdx, dtdx, dsdy, dtdy);
}

/*Base LOD in 8.8 fixed point for a part of a span with perspective-corrected textures.
  The S/W and T/W gradients contain an extra s * d(1/W) term that grows with the absolute texture coordinate.
  Games like Unreal send coordinates thousands of texels away from the origin, which selected mip levels that were far too blurry (issue #5067).
  Removing that term with s and t taken at the middle of the span part leaves the real texel footprint (still multiplied by W) for that part.*/
static int
voodoo_span_part_lod_base(const voodoo_params_t *params, int tmu, int64_t span_middle_s, int64_t span_middle_t, int64_t span_middle_w, int triangle_lod_base)
{
    double texel_s;
    double texel_t;
    double dsdx;
    double dtdx;
    double dsdy;
    double dtdy;

    if (span_middle_w <= 0)
        return triangle_lod_base;

    texel_s = (double) span_middle_s / (double) span_middle_w;
    texel_t = (double) span_middle_t / (double) span_middle_w;

    dsdx = ((double) params->tmu[tmu].dSdX - texel_s * (double) params->tmu[tmu].dWdX) / VOODOO_STW_FIXED_POINT_ONE;
    dtdx = ((double) params->tmu[tmu].dTdX - texel_t * (double) params->tmu[tmu].dWdX) / VOODOO_STW_FIXED_POINT_ONE;
    dsdy = ((double) params->tmu[tmu].dSdY - texel_s * (double) params->tmu[tmu].dWdY) / VOODOO_STW_FIXED_POINT_ONE;
    dtdy = ((double) params->tmu[tmu].dTdY - texel_t * (double) params->tmu[tmu].dWdY) / VOODOO_STW_FIXED_POINT_ONE;

    return voodoo_lod_from_gradients(dsdx, dtdx, dsdy, dtdy);
}

/*tLOD lodbias (4.2 signed) converted to the 8.8 fixed point LOD format.*/
static int
voodoo_lod_bias(const voodoo_params_t *params, int tmu)
{
    const int lod_bias_shift         = 12;
    const int lod_bias_mask          = 0x3f;
    const int lod_bias_sign_bit      = 0x20;
    const int lod_bias_to_lod_scale  = 1 << 6; /*4.2 fixed point to 8.8 fixed point*/
    int       lod_bias               = (params->tLOD[tmu] >> lod_bias_shift) & lod_bias_mask;

    if (lod_bias & lod_bias_sign_bit)
        lod_bias -= lod_bias_mask + 1;

    return lod_bias * lod_bias_to_lod_scale;
}

/*Number of pixels drawn with one base LOD when perspective-corrected textures are used.
  With trilinear filtering even fractional LOD steps between neighbouring triangles are visible; 8 pixels keep the error below 0.2 mip levels in traces from Unreal and Forsaken.*/
#define VOODOO_LOD_SPAN_PART_PIXELS 8

/*Sets state->tmu[].lod for the span part that starts at the current state position and ends span_part_offset pixels further in drawing direction.*/
static void
voodoo_update_span_part_lod(const int tmu_needs_lod[2], const voodoo_params_t *params, voodoo_state_t *state, int span_part_offset, const int triangle_lod_base[2], const int lod_bias[2])
{
    for (uint8_t tmu = 0; tmu < 2; tmu++) {
        int64_t part_start_s;
        int64_t part_start_t;
        int64_t part_start_w;
        int64_t part_half_offset;
        int64_t part_middle_s;
        int64_t part_middle_t;
        int64_t part_middle_w;
        int     part_lod_base;

        if (!tmu_needs_lod[tmu])
            continue;

        part_start_s     = tmu ? state->tmu1_s : state->tmu0_s;
        part_start_t     = tmu ? state->tmu1_t : state->tmu0_t;
        part_start_w     = tmu ? state->tmu1_w : state->tmu0_w;
        part_half_offset = span_part_offset / 2;
        part_middle_s    = part_start_s + params->tmu[tmu].dSdX * part_half_offset;
        part_middle_t    = part_start_t + params->tmu[tmu].dTdX * part_half_offset;
        part_middle_w    = part_start_w + params->tmu[tmu].dWdX * part_half_offset;

        part_lod_base       = voodoo_span_part_lod_base(params, tmu, part_middle_s, part_middle_t, part_middle_w, triangle_lod_base[tmu]);
        state->tmu[tmu].lod = part_lod_base + lod_bias[tmu];
    }
}

/*What voodoo_span_level() needs of a texture unit, the same for the whole triangle, and the mip level it found last.
  The gradients in voodoo_span_part_lod_base() are dSdX - S / W * dWdX and so on. Multiplied by W they are linear: the X
  gradients are the same in a whole line, the Y gradients in a whole column.*/
typedef struct voodoo_span_level_t {
    int    usable;
    int    lod_min, lod_max;     /*from tLOD*/
    int    level;
    double level_low;            /*4 ^ LOD without the bias is in this range for level*/
    double level_high;
    double bias_scale;           /*4 ^ LOD bias*/
    double dsdx_w, dtdx_w;       /*X gradients * W in the line of the start values*/
    double dsdy_w, dtdy_w;       /*Y gradients * W in the column of the start values*/
    double s_change, t_change;   /*what the X gradients gain with every line and the Y gradients lose with every column*/
    double rounding;             /*far above the rounding errors here and in voodoo_span_part_lod_base(), squared*/
} voodoo_span_level_t;

static void
voodoo_span_level_set(voodoo_span_level_t *span_level, int level)
{
    /*4 ^ (8 / 256), more than twice what the LOD of a pixel can be off. In units of 1 / 256 the term from the gradients is cut off by
      less than 1. fastlog((1 << 48) / W) uses the 8 bits below the highest one and is cut off too: together less than 2.4.*/
    const double lod_error = 1.0442737824274138;

    span_level->level      = level;
    span_level->level_low  = (level == span_level->lod_min >> 8) ? -HUGE_VAL : ((double) (1 << (2 * level)) * lod_error / span_level->bias_scale);
    span_level->level_high = (level == span_level->lod_max >> 8) ? HUGE_VAL : ((double) (4 << (2 * level)) / (span_level->bias_scale * lod_error));
}

static void
voodoo_span_level_init(voodoo_span_level_t *span_level, const voodoo_params_t *params, const voodoo_state_t *state, int tmu, int lod_bias)
{
    const double max_steps       = 16384.0;                /*no pixel is more lines and columns away from the start values*/
    const double max_stw         = (double) (1ULL << 62);  /*S, T and W cannot overflow*/
    /*Doubles are rounded by 2 ^ -53 of their value. A difference like dSdX * W - S * dWdX can cancel out, and what is left is off
      by that part of its terms, times the few dozen steps here and in voodoo_span_part_lod_base(): far below 2 ^ -40.*/
    const double max_error       = 1.0 / (double) (1ULL << 40);
    const int    bias_shift      = (lod_bias >> 7) + 16;   /*4 ^ (lod_bias / 256) = 2 ^ (lod_bias / 128), at least 2 ^ -16*/
    const double s               = (double) state->tmu[tmu].base_s;
    const double t               = (double) state->tmu[tmu].base_t;
    const double w               = (double) state->tmu[tmu].base_w;
    const double dsdx            = (double) params->tmu[tmu].dSdX;
    const double dtdx            = (double) params->tmu[tmu].dTdX;
    const double dwdx            = (double) params->tmu[tmu].dWdX;
    const double dsdy            = (double) params->tmu[tmu].dSdY;
    const double dtdy            = (double) params->tmu[tmu].dTdY;
    const double dwdy            = (double) params->tmu[tmu].dWdY;
    const double max_st_gradient = MAX(MAX(fabs(dsdx), fabs(dtdx)), MAX(fabs(dsdy), fabs(dtdy)));
    const double max_w_gradient  = MAX(fabs(dwdx), fabs(dwdy));
    const double max_st          = MAX(fabs(s), fabs(t)) + max_st_gradient * max_steps;
    const double max_w           = fabs(w) + max_w_gradient * max_steps;
    const double rounding        = (max_st_gradient * max_w + max_st * max_w_gradient) * max_error;

    span_level->lod_min    = state->lod_min[tmu];
    span_level->lod_max    = state->lod_max[tmu];
    span_level->usable     = span_level->lod_min <= span_level->lod_max && max_st < max_stw && max_w < max_stw;
    span_level->bias_scale = (double) (1U << bias_shift) / 65536.0 * ((lod_bias & 0x40) ? 1.4142135623730951 : 1.0);
    span_level->dsdx_w     = dsdx * w - s * dwdx;
    span_level->dtdx_w     = dtdx * w - t * dwdx;
    span_level->dsdy_w     = dsdy * w - s * dwdy;
    span_level->dtdy_w     = dtdy * w - t * dwdy;
    span_level->s_change   = dsdx * dwdy - dsdy * dwdx;
    span_level->t_change   = dtdx * dwdy - dtdy * dwdx;
    span_level->rounding   = rounding * rounding;
    voodoo_span_level_set(span_level, span_level->lod_min >> 8);
}

/*The lowest square of the values from a to b*/
static inline double
voodoo_lowest_square(double a, double b)
{
    return (a * b <= 0.0) ? 0.0 : MIN(a * a, b * b);
}

/*The mip level of a span if all its pixels are sure to get the same one, else -1. Nearly all spans have one, and then neither
  a LOD for every part is needed nor the parts.

  4 ^ LOD is (longer gradient * W) ^ 2 / W ^ 4. While W is positive, the values at both ends of the span limit it for all
  pixels in between. line, start_x and end_x count from the start values.*/
static inline int
voodoo_span_level(voodoo_span_level_t *span_level, int line, int start_x, int end_x, int64_t start_w, int64_t end_w)
{
    const uint64_t max_w = 1ULL << 40; /*leaves 8 bits of (1 << 48) / W, enough for its log2*/
    double         dsdx_w, dtdx_w;
    double         start_dsdy_w, start_dtdy_w;
    double         end_dsdy_w, end_dtdy_w;
    double         x_squared, start_y_squared, end_y_squared, lowest_y_squared;
    double         start_w2, end_w2;
    double         min_w4, max_w4;
    double         highest, lowest;

    if (((uint64_t) start_w - 1) >= max_w || ((uint64_t) end_w - 1) >= max_w)
        return -1;

    dsdx_w       = span_level->dsdx_w + span_level->s_change * line;
    dtdx_w       = span_level->dtdx_w + span_level->t_change * line;
    start_dsdy_w = span_level->dsdy_w - span_level->s_change * start_x;
    start_dtdy_w = span_level->dtdy_w - span_level->t_change * start_x;
    end_dsdy_w   = span_level->dsdy_w - span_level->s_change * end_x;
    end_dtdy_w   = span_level->dtdy_w - span_level->t_change * end_x;

    x_squared        = dsdx_w * dsdx_w + dtdx_w * dtdx_w;
    start_y_squared  = start_dsdy_w * start_dsdy_w + start_dtdy_w * start_dtdy_w;
    end_y_squared    = end_dsdy_w * end_dsdy_w + end_dtdy_w * end_dtdy_w;
    lowest_y_squared = voodoo_lowest_square(start_dsdy_w, end_dsdy_w) + voodoo_lowest_square(start_dtdy_w, end_dtdy_w);
    highest          = MAX(x_squared, MAX(start_y_squared, end_y_squared)) + span_level->rounding;
    lowest           = MAX(x_squared, lowest_y_squared) - span_level->rounding;

    start_w2 = (double) start_w * (double) start_w;
    end_w2   = (double) end_w * (double) end_w;
    min_w4   = MIN(start_w2, end_w2) * MIN(start_w2, end_w2);
    max_w4   = MAX(start_w2, end_w2) * MAX(start_w2, end_w2);

    /*Try the level of the span before first, that saves the division*/
    if (!(highest < min_w4 * span_level->level_high && lowest >= max_w4 * span_level->level_low)) {
        const double scale = highest / min_w4 * span_level->bias_scale;
        uint64_t     bits;
        int          level;

        /*The exponent is twice the level*/
        memcpy(&bits, &scale, sizeof(bits));
        level = ((int) (bits >> 52) - 1023) >> 1;
        level = MAX(level, span_level->lod_min >> 8);
        level = MIN(level, span_level->lod_max >> 8);

        voodoo_span_level_set(span_level, level);
        if (!(highest < min_w4 * span_level->level_high && lowest >= max_w4 * span_level->level_low))
            return -1;
    }

    return span_level->level;
}

typedef struct voodoo_texture_state_t {
    int s, t;
    int w_mask, h_mask;
    int tex_shift;
} voodoo_texture_state_t;

static inline void
tex_read(voodoo_state_t *state, voodoo_texture_state_t *texture_state, int tmu)
{
    uint32_t dat;

    if (texture_state->s & ~texture_state->w_mask) {
        if (state->clamp_s[tmu]) {
            if (texture_state->s < 0)
                texture_state->s = 0;
            if (texture_state->s > texture_state->w_mask)
                texture_state->s = texture_state->w_mask;
        } else
            texture_state->s &= texture_state->w_mask;
    }
    if (texture_state->t & ~texture_state->h_mask) {
        if (state->clamp_t[tmu]) {
            if (texture_state->t < 0)
                texture_state->t = 0;
            if (texture_state->t > texture_state->h_mask)
                texture_state->t = texture_state->h_mask;
        } else
            texture_state->t &= texture_state->h_mask;
    }

    dat = state->tex[tmu][state->lod][texture_state->s + (texture_state->t << texture_state->tex_shift)];

    state->tex_b[tmu] = dat & 0xff;
    state->tex_g[tmu] = (dat >> 8) & 0xff;
    state->tex_r[tmu] = (dat >> 16) & 0xff;
    state->tex_a[tmu] = (dat >> 24) & 0xff;
}

#define LOW4(x)  ((x & 0x0f) | ((x & 0x0f) << 4))
#define HIGH4(x) ((x & 0xf0) | ((x & 0xf0) >> 4))

static inline void
tex_read_4(voodoo_state_t *state, voodoo_texture_state_t *texture_state, int s, int t, int *d, int tmu, UNUSED(int x))
{
    rgba_u dat[4];

    if (((s | (s + 1)) & ~texture_state->w_mask) || ((t | (t + 1)) & ~texture_state->h_mask)) {
        for (uint8_t c = 0; c < 4; c++) {
            int _s = s + (c & 1);
            int _t = t + ((c & 2) >> 1);

            if (_s & ~texture_state->w_mask) {
                if (state->clamp_s[tmu]) {
                    if (_s < 0)
                        _s = 0;
                    if (_s > texture_state->w_mask)
                        _s = texture_state->w_mask;
                } else
                    _s &= texture_state->w_mask;
            }
            if (_t & ~texture_state->h_mask) {
                if (state->clamp_t[tmu]) {
                    if (_t < 0)
                        _t = 0;
                    if (_t > texture_state->h_mask)
                        _t = texture_state->h_mask;
                } else
                    _t &= texture_state->h_mask;
            }
            dat[c].u = state->tex[tmu][state->lod][_s + (_t << texture_state->tex_shift)];
        }
    } else {
        dat[0].u = state->tex[tmu][state->lod][s + (t << texture_state->tex_shift)];
        dat[1].u = state->tex[tmu][state->lod][s + 1 + (t << texture_state->tex_shift)];
        dat[2].u = state->tex[tmu][state->lod][s + ((t + 1) << texture_state->tex_shift)];
        dat[3].u = state->tex[tmu][state->lod][s + 1 + ((t + 1) << texture_state->tex_shift)];
    }

    state->tex_r[tmu] = (dat[0].rgba.r * d[0] + dat[1].rgba.r * d[1] + dat[2].rgba.r * d[2] + dat[3].rgba.r * d[3]) >> 8;
    state->tex_g[tmu] = (dat[0].rgba.g * d[0] + dat[1].rgba.g * d[1] + dat[2].rgba.g * d[2] + dat[3].rgba.g * d[3]) >> 8;
    state->tex_b[tmu] = (dat[0].rgba.b * d[0] + dat[1].rgba.b * d[1] + dat[2].rgba.b * d[2] + dat[3].rgba.b * d[3]) >> 8;
    state->tex_a[tmu] = (dat[0].rgba.a * d[0] + dat[1].rgba.a * d[1] + dat[2].rgba.a * d[2] + dat[3].rgba.a * d[3]) >> 8;
}

static inline void
voodoo_get_texture(voodoo_t *voodoo, voodoo_params_t *params, voodoo_state_t *state, int tmu, int x)
{
    voodoo_texture_state_t texture_state;
    int                    d[4];
    int                    s;
    int                    t;
    int                    tex_lod = state->tex_lod[tmu][state->lod];

    texture_state.w_mask    = state->tex_w_mask[tmu][state->lod];
    texture_state.h_mask    = state->tex_h_mask[tmu][state->lod];
    texture_state.tex_shift = 8 - tex_lod;

    if (params->tLOD[tmu] & LOD_TMIRROR_S) {
        if (state->tex_s & 0x1000)
            state->tex_s = ~state->tex_s;
    }
    if (params->tLOD[tmu] & LOD_TMIRROR_T) {
        if (state->tex_t & 0x1000)
            state->tex_t = ~state->tex_t;
    }

    if (voodoo->bilinear_enabled && params->textureMode[tmu] & 6) {
        int _ds;
        int dt;

        state->tex_s -= 1 << (3 + tex_lod);
        state->tex_t -= 1 << (3 + tex_lod);

        s = state->tex_s >> tex_lod;
        t = state->tex_t >> tex_lod;

        _ds = s & 0xf;
        dt  = t & 0xf;

        s >>= 4;
        t >>= 4;
#if 0
        if (x == 80)
        if (voodoo_output)
            voodoo_render_log("s=%08x t=%08x _ds=%02x _dt=%02x\n", s, t, _ds, dt);
#endif
        d[0] = (16 - _ds) * (16 - dt);
        d[1] = _ds * (16 - dt);
        d[2] = (16 - _ds) * dt;
        d[3] = _ds * dt;

#if 0
        texture_state.s = s;
        texture_state.t = t;
#endif
        tex_read_4(state, &texture_state, s, t, d, tmu, x);

#if 0
        state->tex_r = (tex_samples[0].rgba.r * d[0] + tex_samples[1].rgba.r * d[1] + tex_samples[2].rgba.r * d[2] + tex_samples[3].rgba.r * d[3]) >> 8;
        state->tex_g = (tex_samples[0].rgba.g * d[0] + tex_samples[1].rgba.g * d[1] + tex_samples[2].rgba.g * d[2] + tex_samples[3].rgba.g * d[3]) >> 8;
        state->tex_b = (tex_samples[0].rgba.b * d[0] + tex_samples[1].rgba.b * d[1] + tex_samples[2].rgba.b * d[2] + tex_samples[3].rgba.b * d[3]) >> 8;
        state->tex_a = (tex_samples[0].rgba.a * d[0] + tex_samples[1].rgba.a * d[1] + tex_samples[2].rgba.a * d[2] + tex_samples[3].rgba.a * d[3]) >> 8;*/
#endif
#if 0
        state->tex_r = tex_samples[0].r;
        state->tex_g = tex_samples[0].g;
        state->tex_b = tex_samples[0].b;
        state->tex_a = tex_samples[0].a;
#endif
    } else {
#if 0
        rgba_t tex_samples;
        voodoo_texture_state_t texture_state;
        int s = state->tex_s >> (18+state->lod);
        int t = state->tex_t >> (18+state->lod);

        state->tex_s -= 1 << (17+state->lod);
        state->tex_t -= 1 << (17+state->lod);
#endif
        s = state->tex_s >> (4 + tex_lod);
        t = state->tex_t >> (4 + tex_lod);

        texture_state.s = s;
        texture_state.t = t;
        tex_read(state, &texture_state, tmu);

#if 0
        state->tex_r = tex_samples[0].rgba.r;
        state->tex_g = tex_samples[0].rgba.g;
        state->tex_b = tex_samples[0].rgba.b;
        state->tex_a = tex_samples[0].rgba.a;
#endif
    }
}

static inline void
voodoo_tmu_fetch(voodoo_t *voodoo, voodoo_params_t *params, voodoo_state_t *state, int tmu, int x)
{
    if (params->textureMode[tmu] & 1) {
        int64_t _w = 0;

        if (tmu) {
            if (state->tmu1_w)
                _w = (int64_t) ((1ULL << 48) / state->tmu1_w);
            state->tex_s = (int32_t) (((((state->tmu1_s + (1 << 13)) >> 14) * _w) + (1 << 29)) >> 30);
            state->tex_t = (int32_t) (((((state->tmu1_t + (1 << 13)) >> 14) * _w) + (1 << 29)) >> 30);
        } else {
            if (state->tmu0_w)
                _w = (int64_t) ((1ULL << 48) / state->tmu0_w);
            state->tex_s = (int32_t) (((((state->tmu0_s + (1 << 13)) >> 14) * _w) + (1 << 29)) >> 30);
            state->tex_t = (int32_t) (((((state->tmu0_t + (1 << 13)) >> 14) * _w) + (1 << 29)) >> 30);
        }

        int w_reciprocal_log2 = fastlog(_w);

        state->lod = state->tmu[tmu].lod + (w_reciprocal_log2 - (W_RECIPROCAL_LOG2_OFFSET << 8));
    } else {
        if (tmu) {
            state->tex_s = (int32_t) (state->tmu1_s >> (14 + 14));
            state->tex_t = (int32_t) (state->tmu1_t >> (14 + 14));
        } else {
            state->tex_s = (int32_t) (state->tmu0_s >> (14 + 14));
            state->tex_t = (int32_t) (state->tmu0_t >> (14 + 14));
        }
        state->lod = state->tmu[tmu].lod;
    }

    if (state->lod < state->lod_min[tmu])
        state->lod = state->lod_min[tmu];
    else if (state->lod > state->lod_max[tmu])
        state->lod = state->lod_max[tmu];
    state->lod_frac[tmu] = state->lod & 0xff;
    state->lod >>= 8;

    voodoo_get_texture(voodoo, params, state, tmu, x);
}

/*Perform texture fetch and blending for both TMUs*/
static inline void
voodoo_tmu_fetch_and_blend(voodoo_t *voodoo, voodoo_params_t *params, voodoo_state_t *state, int x)
{
    int r;
    int g;
    int b;
    int a;
    int c_reverse;
    int a_reverse;
#if 0
    int c_reverse1;
    int a_reverse1;
#endif
    int factor_r = 0;
    int factor_g = 0;
    int factor_b = 0;
    int factor_a = 0;

    voodoo_tmu_fetch(voodoo, params, state, 1, x);

    /*TMU1 blends with its own reverse blend bits*/
    if ((params->textureMode[1] & TEXTUREMODE_TRILINEAR) && (state->lod & 1)) {
        c_reverse = tc_reverse_blend_1;
        a_reverse = tca_reverse_blend_1;
    } else {
        c_reverse = !tc_reverse_blend_1;
        a_reverse = !tca_reverse_blend_1;
    }
#if 0
    c_reverse1 = c_reverse;
    a_reverse1 = a_reverse;
#endif
    if (tc_sub_clocal_1) {
        switch (tc_mselect_1) {
            case TC_MSELECT_ZERO:
                factor_r = factor_g = factor_b = 0;
                break;
            case TC_MSELECT_CLOCAL:
                factor_r = state->tex_r[1];
                factor_g = state->tex_g[1];
                factor_b = state->tex_b[1];
                break;
            case TC_MSELECT_AOTHER:
                factor_r = factor_g = factor_b = 0;
                break;
            case TC_MSELECT_ALOCAL:
                factor_r = factor_g = factor_b = state->tex_a[1];
                break;
            case TC_MSELECT_DETAIL:
                factor_r = (params->detail_bias[1] - state->lod) << params->detail_scale[1];
                if (factor_r > params->detail_max[1])
                    factor_r = params->detail_max[1];
                factor_g = factor_b = factor_r;
                break;
            case TC_MSELECT_LOD_FRAC:
                factor_r = factor_g = factor_b = state->lod_frac[1];
                break;

            default:
                break;
        }
        if (!c_reverse) {
            r = (-state->tex_r[1] * (factor_r + 1)) >> 8;
            g = (-state->tex_g[1] * (factor_g + 1)) >> 8;
            b = (-state->tex_b[1] * (factor_b + 1)) >> 8;
        } else {
            r = (-state->tex_r[1] * ((factor_r ^ 0xff) + 1)) >> 8;
            g = (-state->tex_g[1] * ((factor_g ^ 0xff) + 1)) >> 8;
            b = (-state->tex_b[1] * ((factor_b ^ 0xff) + 1)) >> 8;
        }
        if (tc_add_clocal_1) {
            r += state->tex_r[1];
            g += state->tex_g[1];
            b += state->tex_b[1];
        } else if (tc_add_alocal_1) {
            r += state->tex_a[1];
            g += state->tex_a[1];
            b += state->tex_a[1];
        }
        state->tex_r[1] = CLAMP(r);
        state->tex_g[1] = CLAMP(g);
        state->tex_b[1] = CLAMP(b);
    }
    if (tca_sub_clocal_1) {
        switch (tca_mselect_1) {
            case TCA_MSELECT_ZERO:
                factor_a = 0;
                break;
            case TCA_MSELECT_CLOCAL:
                factor_a = state->tex_a[1];
                break;
            case TCA_MSELECT_AOTHER:
                factor_a = 0;
                break;
            case TCA_MSELECT_ALOCAL:
                factor_a = state->tex_a[1];
                break;
            case TCA_MSELECT_DETAIL:
                factor_a = (params->detail_bias[1] - state->lod) << params->detail_scale[1];
                if (factor_a > params->detail_max[1])
                    factor_a = params->detail_max[1];
                break;
            case TCA_MSELECT_LOD_FRAC:
                factor_a = state->lod_frac[1];
                break;

            default:
                break;
        }
        if (!a_reverse)
            a = (-state->tex_a[1] * (factor_a + 1)) >> 8;
        else
            a = (-state->tex_a[1] * ((factor_a ^ 0xff) + 1)) >> 8;
        if (tca_add_clocal_1 || tca_add_alocal_1)
            a += state->tex_a[1];
        state->tex_a[1] = CLAMP(a);
    }

    voodoo_tmu_fetch(voodoo, params, state, 0, x);

    if ((params->textureMode[0] & TEXTUREMODE_TRILINEAR) && (state->lod & 1)) {
        c_reverse = tc_reverse_blend;
        a_reverse = tca_reverse_blend;
    } else {
        c_reverse = !tc_reverse_blend;
        a_reverse = !tca_reverse_blend;
    }

    if (!tc_zero_other) {
        r = state->tex_r[1];
        g = state->tex_g[1];
        b = state->tex_b[1];
    } else
        r = g = b = 0;
    if (tc_sub_clocal) {
        r -= state->tex_r[0];
        g -= state->tex_g[0];
        b -= state->tex_b[0];
    }
    switch (tc_mselect) {
        case TC_MSELECT_ZERO:
            factor_r = factor_g = factor_b = 0;
            break;
        case TC_MSELECT_CLOCAL:
            factor_r = state->tex_r[0];
            factor_g = state->tex_g[0];
            factor_b = state->tex_b[0];
            break;
        case TC_MSELECT_AOTHER:
            factor_r = factor_g = factor_b = state->tex_a[1];
            break;
        case TC_MSELECT_ALOCAL:
            factor_r = factor_g = factor_b = state->tex_a[0];
            break;
        case TC_MSELECT_DETAIL:
            factor_r = (params->detail_bias[0] - state->lod) << params->detail_scale[0];
            if (factor_r > params->detail_max[0])
                factor_r = params->detail_max[0];
            factor_g = factor_b = factor_r;
            break;
        case TC_MSELECT_LOD_FRAC:
            factor_r = factor_g = factor_b = state->lod_frac[0];
            break;

        default:
            break;
    }
    if (!c_reverse) {
        r = (r * (factor_r + 1)) >> 8;
        g = (g * (factor_g + 1)) >> 8;
        b = (b * (factor_b + 1)) >> 8;
    } else {
        r = (r * ((factor_r ^ 0xff) + 1)) >> 8;
        g = (g * ((factor_g ^ 0xff) + 1)) >> 8;
        b = (b * ((factor_b ^ 0xff) + 1)) >> 8;
    }
    if (tc_add_clocal) {
        r += state->tex_r[0];
        g += state->tex_g[0];
        b += state->tex_b[0];
    } else if (tc_add_alocal) {
        r += state->tex_a[0];
        g += state->tex_a[0];
        b += state->tex_a[0];
    }

    if (!tca_zero_other)
        a = state->tex_a[1];
    else
        a = 0;
    if (tca_sub_clocal)
        a -= state->tex_a[0];
    switch (tca_mselect) {
        case TCA_MSELECT_ZERO:
            factor_a = 0;
            break;
        case TCA_MSELECT_CLOCAL:
            factor_a = state->tex_a[0];
            break;
        case TCA_MSELECT_AOTHER:
            factor_a = state->tex_a[1];
            break;
        case TCA_MSELECT_ALOCAL:
            factor_a = state->tex_a[0];
            break;
        case TCA_MSELECT_DETAIL:
            factor_a = (params->detail_bias[0] - state->lod) << params->detail_scale[0];
            if (factor_a > params->detail_max[0])
                factor_a = params->detail_max[0];
            break;
        case TCA_MSELECT_LOD_FRAC:
            factor_a = state->lod_frac[0];
            break;

        default:
            break;
    }
    if (a_reverse)
        a = (a * ((factor_a ^ 0xff) + 1)) >> 8;
    else
        a = (a * (factor_a + 1)) >> 8;
    if (tca_add_clocal || tca_add_alocal)
        a += state->tex_a[0];

    state->tex_r[0] = CLAMP(r);
    state->tex_g[0] = CLAMP(g);
    state->tex_b[0] = CLAMP(b);
    state->tex_a[0] = CLAMP(a);

    if (tc_invert_output) {
        state->tex_r[0] ^= 0xff;
        state->tex_g[0] ^= 0xff;
        state->tex_b[0] ^= 0xff;
    }
    if (tca_invert_output)
        state->tex_a[0] ^= 0xff;
}

/*Register state the recompilers bake into a block besides the mode registers, part of the block cache key.*/
static inline uint32_t
voodoo_codegen_detail_key(const voodoo_params_t *params, int tmu)
{
    return params->detail_max[tmu] | (params->detail_bias[tmu] << 8) | (params->detail_scale[tmu] << 14);
}

static inline int
voodoo_codegen_tiled_key(const voodoo_params_t *params)
{
    return (params->col_tiled ? 1 : 0) | (params->aux_tiled ? 2 : 0);
}

#ifndef NO_CODEGEN
/*Fills state->pixel_step_*, for the drawing direction.*/
static void
voodoo_codegen_pixel_steps(const voodoo_params_t *params, voodoo_state_t *state)
{
    const uint64_t dir = state->xdir > 0 ? 1 : -1;

    state->pixel_step_rgba[0]  = params->dBdX * (uint32_t) dir;
    state->pixel_step_rgba[1]  = params->dGdX * (uint32_t) dir;
    state->pixel_step_rgba[2]  = params->dRdX * (uint32_t) dir;
    state->pixel_step_rgba[3]  = params->dAdX * (uint32_t) dir;
    state->pixel_step_stw[0]   = params->tmu[0].dSdX * dir;
    state->pixel_step_stw[1]   = params->tmu[0].dTdX * dir;
    state->pixel_step_stw[2]   = params->tmu[1].dSdX * dir;
    state->pixel_step_stw[3]   = params->tmu[1].dTdX * dir;
    state->pixel_step_stw[4]   = params->tmu[0].dWdX * dir;
    state->pixel_step_stw[5]   = params->tmu[1].dWdX * dir;
    state->pixel_step_stw[6]   = params->dWdX * dir;
    state->pixel_step_count[0] = 1;
    state->pixel_step_count[1] = 0; /*texel_count, which nothing reads*/
    state->pixel_step_z        = params->dZdX * (uint32_t) dir;
}

_Static_assert(offsetof(voodoo_state_t, w) == offsetof(voodoo_state_t, tmu0_s) + 6 * sizeof(int64_t), "tmu0_s..w have to be in the order of pixel_step_stw");
_Static_assert(offsetof(voodoo_state_t, texel_count) == offsetof(voodoo_state_t, w) + sizeof(int64_t) + sizeof(int32_t), "pixel_count and texel_count have to follow w");
#endif

#if (defined __amd64__ || defined _M_X64 || defined __aarch64__ || defined _M_ARM64)
/*Whether the drawn alpha goes to the alpha planes.*/
static inline int
voodoo_codegen_alpha_written(const voodoo_params_t *params)
{
    return (params->fbzMode & (FBZ_DEPTH_WMASK | FBZ_ALPHA_ENABLE)) == (FBZ_DEPTH_WMASK | FBZ_ALPHA_ENABLE);
}

/*Whether a block has to blend. Games leave blending on with the factors one and zero for opaque
  surfaces, which gives the source colour back.*/
static inline int
voodoo_codegen_blend_used(const voodoo_params_t *params)
{
    if (!(params->alphaMode & (1 << 4)))
        return 0;
    return src_afunc != AFUNC_AONE || dest_afunc != AFUNC_AZERO || voodoo_codegen_alpha_written(params);
}

/*Whether a block needs the combined alpha: for the alpha test, the blend factors or the alpha planes.*/
static inline int
voodoo_codegen_combined_alpha_used(const voodoo_params_t *params)
{
    if ((params->alphaMode & (1 << 0)) && alpha_func != AFUNC_NEVER && alpha_func != AFUNC_ALWAYS)
        return 1;
    if (voodoo_codegen_blend_used(params)) {
        if (src_afunc == AFUNC_ASRC_ALPHA || src_afunc == AFUNC_AOMSRC_ALPHA || src_afunc == AFUNC_ASATURATE)
            return 1;
        if (dest_afunc == AFUNC_ASRC_ALPHA || dest_afunc == AFUNC_AOMSRC_ALPHA)
            return 1;
    }
    return voodoo_codegen_alpha_written(params);
}

/*Whether a block needs a_other, a_local or the combined alpha: besides the above, the alpha mask and the
  colour combine take one of the first two.*/
static inline int
voodoo_codegen_alpha_used(const voodoo_params_t *params)
{
    if (params->fbzMode & FBZ_ALPHA_MASK)
        return 1;
    if (cc_mselect == CC_MSELECT_AOTHER || cc_mselect == CC_MSELECT_ALOCAL || cc_add == CC_ADD_ALOCAL)
        return 1;
    return voodoo_codegen_combined_alpha_used(params);
}

/*Whether a block needs the alpha of the texture units' output.*/
static inline int
voodoo_codegen_tex_alpha_used(const voodoo_params_t *params)
{
    if (cc_mselect == CC_MSELECT_TEX || cc_localselect_override)
        return 1;
    return voodoo_codegen_alpha_used(params) && (a_sel == A_SEL_TEX || cca_mselect == CCA_MSELECT_TEX);
}
#endif

#if (defined __amd64__ || defined _M_X64)
#    include <86box/vid_voodoo_codegen_x86-64.h>
#elif (defined __aarch64__ || defined _M_ARM64)
#    include <86box/vid_voodoo_codegen_arm64.h>
#else
int voodoo_recomp = 0;
#endif

/*Sets the iterators for a span that starts lines below and pixels to the right of the start values. They wrap around,
  so the products are unsigned.*/
static inline void
voodoo_span_start(const voodoo_params_t *params, voodoo_state_t *state, int lines, int pixels)
{
    const uint64_t line = lines;
    const uint64_t dx   = pixels;

    state->ir     = state->base_r + params->dRdY * line + params->dRdX * dx;
    state->ig     = state->base_g + params->dGdY * line + params->dGdX * dx;
    state->ib     = state->base_b + params->dBdY * line + params->dBdX * dx;
    state->ia     = state->base_a + params->dAdY * line + params->dAdX * dx;
    state->z      = state->base_z + params->dZdY * line + params->dZdX * dx;
    state->tmu0_s = state->tmu[0].base_s + params->tmu[0].dSdY * line + params->tmu[0].dSdX * dx;
    state->tmu0_t = state->tmu[0].base_t + params->tmu[0].dTdY * line + params->tmu[0].dTdX * dx;
    state->tmu0_w = state->tmu[0].base_w + params->tmu[0].dWdY * line + params->tmu[0].dWdX * dx;
    state->tmu1_s = state->tmu[1].base_s + params->tmu[1].dSdY * line + params->tmu[1].dSdX * dx;
    state->tmu1_t = state->tmu[1].base_t + params->tmu[1].dTdY * line + params->tmu[1].dTdX * dx;
    state->tmu1_w = state->tmu[1].base_w + params->tmu[1].dWdY * line + params->tmu[1].dWdX * dx;
    state->w      = state->base_w + params->dWdY * line + params->dWdX * dx;
}

static void
voodoo_half_triangle(voodoo_t *voodoo, voodoo_params_t *params, voodoo_state_t *state, int ystart, int yend, int odd_even)
{
#if 0
    int rgb_sel                 = params->fbzColorPath & 3;
    int a_sel                   = (params->fbzColorPath >> 2) & 3;
    int cc_localselect          = params->fbzColorPath & (1 << 4);
    int cca_localselect         = (params->fbzColorPath >> 5) & 3;
    int cc_localselect_override = params->fbzColorPath & (1 << 7);
    int cc_zero_other           = params->fbzColorPath & (1 << 8);
    int cc_sub_clocal           = params->fbzColorPath & (1 << 9);
    int cc_mselect              = (params->fbzColorPath >> 10) & 7;
    int cc_reverse_blend        = params->fbzColorPath & (1 << 13);
    int cc_add                  = (params->fbzColorPath >> 14) & 3;
    int cc_add_alocal           = params->fbzColorPath & (1 << 15);
    int cc_invert_output        = params->fbzColorPath & (1 << 16);
    int cca_zero_other          = params->fbzColorPath & (1 << 17);
    int cca_sub_clocal          = params->fbzColorPath & (1 << 18);
    int cca_mselect             = (params->fbzColorPath >> 19) & 7;
    int cca_reverse_blend       = params->fbzColorPath & (1 << 22);
    int cca_add                 = (params->fbzColorPath >> 23) & 3;
    int cca_invert_output       = params->fbzColorPath & (1 << 25);
    int src_afunc               = (params->alphaMode >> 8) & 0xf;
    int dest_afunc              = (params->alphaMode >> 12) & 0xf;
    int alpha_func              = (params->alphaMode >> 1) & 7;
    int a_ref                   = params->alphaMode >> 24;
    int depth_op                = (params->fbzMode >> 5) & 7;
    int dither                  = params->fbzMode & FBZ_DITHER;*/
#endif
    uint32_t pixels_in = 0;
    int triangle_lod_base[2];
    int lod_bias[2];
    int tmu_needs_lod[2] = { 0, 0 };
    int lod_per_span_part;
    voodoo_span_level_t span_level[2];
    const int first_line = ystart;
#ifndef NO_CODEGEN
    uint8_t (*voodoo_draw)(voodoo_state_t * state, voodoo_params_t * params, int x, int real_y);
#endif
    int y_diff   = SLI_ENABLED ? 2 : 1;
    int y_origin = (voodoo->type >= VOODOO_BANSHEE) ? voodoo->y_origin_swap : (voodoo->v_disp - 1);

    state->clamp_s[0] = params->textureMode[0] & TEXTUREMODE_TCLAMPS;
    state->clamp_t[0] = params->textureMode[0] & TEXTUREMODE_TCLAMPT;
    state->clamp_s[1] = params->textureMode[1] & TEXTUREMODE_TCLAMPS;
    state->clamp_t[1] = params->textureMode[1] & TEXTUREMODE_TCLAMPT;

    for (uint8_t c = 0; c <= LOD_MAX; c++) {
        state->tex[0][c] = &voodoo->texture_cache[0][params->tex_entry[0]].data[texture_offset[c]];
        state->tex[1][c] = &voodoo->texture_cache[1][params->tex_entry[1]].data[texture_offset[c]];
    }

    state->tformat = params->tformat[0];

    state->tex_w_mask[0] = params->tex_w_mask[0];
    state->tex_h_mask[0] = params->tex_h_mask[0];
    state->tex_shift[0]  = params->tex_shift[0];
    state->tex_lod[0]    = params->tex_lod[0];
    state->tex_w_mask[1] = params->tex_w_mask[1];
    state->tex_h_mask[1] = params->tex_h_mask[1];
    state->tex_shift[1]  = params->tex_shift[1];
    state->tex_lod[1]    = params->tex_lod[1];

    for (uint8_t tmu = 0; tmu < 2; tmu++) {
        triangle_lod_base[tmu] = voodoo_triangle_lod_base(params, tmu);
        lod_bias[tmu]          = voodoo_lod_bias(params, tmu);
        state->tmu[tmu].lod    = triangle_lod_base[tmu] + lod_bias[tmu];
    }

    /*Only for the units the pixels are sampled from, see voodoo_tmu_fetch_and_blend() and its callers*/
    if (params->fbzColorPath & FBZCP_TEXTURE_ENABLED) {
        const int only_tmu0 = (params->textureMode[0] & TEXTUREMODE_LOCAL_MASK) == TEXTUREMODE_LOCAL || !voodoo->dual_tmus;
        const int only_tmu1 = !only_tmu0 && (params->textureMode[0] & TEXTUREMODE_MASK) == TEXTUREMODE_PASSTHROUGH;

        tmu_needs_lod[0] = !only_tmu1 && (params->textureMode[0] & TEXTUREMODE_TPERSP_ST);
        tmu_needs_lod[1] = !only_tmu0 && (params->textureMode[1] & TEXTUREMODE_TPERSP_ST);
    }

    for (uint8_t tmu = 0; tmu < 2; tmu++) {
        /*Without mipmaps the limits are the same, and the LOD does not matter*/
        if (state->lod_min[tmu] == state->lod_max[tmu])
            tmu_needs_lod[tmu] = 0;
        if (tmu_needs_lod[tmu])
            voodoo_span_level_init(&span_level[tmu], params, state, tmu, lod_bias[tmu]);
    }
    /*Blending with the fraction of the LOD needs more than the level*/
    if (tc_mselect == TC_MSELECT_LOD_FRAC || tca_mselect == TCA_MSELECT_LOD_FRAC)
        span_level[0].usable = 0;
    if (tc_mselect_1 == TC_MSELECT_LOD_FRAC || tca_mselect_1 == TCA_MSELECT_LOD_FRAC)
        span_level[1].usable = 0;

    if ((params->fbzMode & 1) && (ystart < params->clipLowY))
        ystart = params->clipLowY;

    if ((params->fbzMode & 1) && (yend >= params->clipHighY))
        yend = params->clipHighY;

    state->y = ystart;
#if 0
    yend--;
#endif

    if (SLI_ENABLED) {
        int test_y;

        if (params->fbzMode & (1 << 17))
            test_y = y_origin - state->y;
        else
            test_y = state->y;

        if ((!(voodoo->initEnable & INITENABLE_SLI_MASTER_SLAVE) && (test_y & 1)) || ((voodoo->initEnable & INITENABLE_SLI_MASTER_SLAVE) && !(test_y & 1)))
            state->y++;
    }
#ifndef NO_CODEGEN
    if (voodoo->use_recompiler) {
        voodoo_draw = voodoo_get_block(voodoo, params, state, odd_even);
        voodoo_codegen_pixel_steps(params, state);
        voodoo_codegen_texture_levels(params, state);
    } else
        voodoo_draw = NULL;
#endif

    voodoo_render_log("dxAB=%08x dxBC=%08x dxAC=%08x\n", state->dxAB, state->dxBC, state->dxAC);
#if 0
    voodoo_render_log("Start %i %i\n", ystart, voodoo->fbzMode & (1 << 17));
#endif

    for (; state->y < yend; state->y += y_diff) {
        int       x;
        int       x2;
        int       line_y = (state->y << 4) + 8;
        int       real_y;
        int       start_x;
        int       span_end_x;
        int       dx;
        int       clip_left;
        int       clip_right;
        uint32_t  fb_row;
        uint32_t  aux_row;
        uint16_t *fb_mem;
        uint16_t *aux_mem;

        if (params->fbzMode & (1 << 17))
            real_y = y_origin - (line_y >> 4);
        else
            real_y = line_y >> 4;

        if (SLI_ENABLED) {
            if (((real_y >> 1) & voodoo->odd_even_mask) != odd_even)
                continue;
        } else {
            if ((real_y & voodoo->odd_even_mask) != odd_even)
                continue;
        }

        x = (state->vertexAx << 12) + ((state->dxAC * (line_y - state->vertexAy)) >> 4);

        if (line_y < state->vertexBy)
            x2 = (state->vertexAx << 12) + ((state->dxAB * (line_y - state->vertexAy)) >> 4);
        else
            x2 = (state->vertexBx << 12) + ((state->dxBC * (line_y - state->vertexBy)) >> 4);

        if (state->xdir > 0)
            x2 -= (1 << 16);
        else
            x -= (1 << 16);
        /* Edge intersections are 16.16, unlike the 12.4 vertices. Round
           to the nearest pixel with half-way ties down. Losing the low
           12 bits here cuts off the tips of Shadow Warrior's thin spans. */
        x  = (x + 0x7fff) >> 16;
        x2 = (x2 + 0x7fff) >> 16;

        /*With clipping off only the vertices limit the span, it still has to stay inside fb_mem*/
        clip_left  = (params->fbzMode & 1) ? params->clipLeft : 0;
        clip_right = (params->fbzMode & 1) ? params->clipRight : 4096;

        if ((params->fbzMode & 1) || ((x | x2) & ~0xfff)) {
            if (state->xdir > 0) {
                if (x < clip_left)
                    x = clip_left;
                if (x2 >= clip_right)
                    x2 = clip_right - 1;
            } else {
                if (x >= clip_right)
                    x = clip_right - 1;
                if (x2 < clip_left)
                    x2 = clip_left;
            }
        }

        if (x2 < x && state->xdir > 0)
            continue;
        if (x2 > x && state->xdir < 0)
            continue;

        dx = x - ((state->vertexAx + 7) >> 4);
        voodoo_span_start(params, state, state->y - first_line, dx);

        voodoo_render_log("%03i:%03i : Ax=%08x dSdX=%016llx dx=%08x  s=%08x\n", x, state->y, state->vertexAx << 8, params->tmu[0].dSdX, dx, state->tmu0_s);

        if (SLI_ENABLED) {
            fb_row  = (params->draw_offset + ((real_y >> 1) * params->row_width)) & voodoo->fb_mask;
            aux_row = (params->aux_offset + ((real_y >> 1) * params->row_width)) & voodoo->fb_mask;
        } else {
            if (params->col_tiled)
                fb_row = (params->draw_offset + (real_y >> 5) * params->row_width + (real_y & 31) * 128) & voodoo->fb_mask;
            else
                fb_row = (params->draw_offset + (real_y * params->row_width)) & voodoo->fb_mask;
            if (params->aux_tiled)
                aux_row = (params->aux_offset + (real_y >> 5) * params->aux_row_width + (real_y & 31) * 128) & voodoo->fb_mask;
            else
                aux_row = (params->aux_offset + (real_y * params->row_width)) & voodoo->fb_mask;
        }
        state->fb_mem = fb_mem = (uint16_t *) &voodoo->fb_mem[fb_row];
        state->aux_mem = aux_mem = (uint16_t *) &voodoo->fb_mem[aux_row];

        /*The row start is wrapped, the pixels are not: skip rows that would run past the end of video memory*/
        {
            const int      x_last   = (x > x2) ? x : x2;
            const uint32_t x_offset = (uint32_t) ((x_last & 63) | ((x_last >> 6) * 128 * 32 / 2)) * 2 + 2;
            const uint32_t x_linear = (uint32_t) x_last * 2 + 2;
            const uint32_t fb_size  = voodoo->fb_mask + 1;

            if (fb_row + (params->col_tiled ? x_offset : x_linear) > fb_size)
                continue;
            if ((params->fbzMode & (FBZ_DEPTH_ENABLE | FBZ_DEPTH_WMASK | FBZ_ALPHA_ENABLE)) &&
                (aux_row + (params->aux_tiled ? x_offset : x_linear) > fb_size))
                continue;
        }

        voodoo_render_log("%03i: x=%08x x2=%08x dx=%08x\n", state->y, x, x2, dx);

        state->pixel_count = 0;
        state->texel_count = 0;
        span_end_x         = x2;

        lod_per_span_part = 0;
        for (uint8_t tmu = 0; tmu < 2; tmu++) {
            const int64_t start_w = tmu ? state->tmu1_w : state->tmu0_w;
            const int     length  = x2 - x;
            int           level   = -1;

            if (!tmu_needs_lod[tmu])
                continue;

            if (span_level[tmu].usable)
                level = voodoo_span_level(&span_level[tmu], state->y - first_line, dx, dx + length, start_w, start_w + params->tmu[tmu].dWdX * length);

            if (level >= 0) {
                /*With both limits at the level the LOD does not matter*/
                state->lod_min[tmu] = level << 8;
                state->lod_max[tmu] = level << 8;
            } else {
                state->lod_min[tmu] = span_level[tmu].lod_min;
                state->lod_max[tmu] = span_level[tmu].lod_max;
                lod_per_span_part   = 1;
            }
        }

        /*Unless every unit has one mip level, draw the span in parts: perspective-corrected textures get a base LOD for
          every part, see voodoo_update_span_part_lod(). The recompiled code reads state->x, state->x2 and state->tmu[].lod
          on every call, so it draws one part per call.*/
        do {
            if (lod_per_span_part) {
                const int span_part_last_offset = VOODOO_LOD_SPAN_PART_PIXELS - 1;

                if (state->xdir > 0)
                    x2 = (x + span_part_last_offset < span_end_x) ? (x + span_part_last_offset) : span_end_x;
                else
                    x2 = (x - span_part_last_offset > span_end_x) ? (x - span_part_last_offset) : span_end_x;

                voodoo_update_span_part_lod(tmu_needs_lod, params, state, x2 - x, triangle_lod_base, lod_bias);
            } else
                x2 = span_end_x;

            state->x  = x;
            state->x2 = x2;

#ifndef NO_CODEGEN
            if (voodoo->use_recompiler && voodoo_draw) {
                voodoo_draw(state, params, x, real_y);
                x = x2 + state->xdir;
            } else
#endif
            do {
                int x_tiled = (x & 63) | ((x >> 6) * 128 * 32 / 2);
                start_x     = x;
                state->x    = x;
                state->pixel_count++;

                voodoo_render_log("  X=%03i T=%08x\n", x, state->tmu0_t);
#if 0
                if (voodoo->fbzMode & FBZ_RGB_WMASK)
#endif
                {
                    int      update   = 1;
                    uint8_t  cother_r = 0;
                    uint8_t  cother_g = 0;
                    uint8_t  cother_b = 0;
                    uint8_t  aother;
                    uint8_t  clocal_r;
                    uint8_t  clocal_g;
                    uint8_t  clocal_b;
                    uint8_t  alocal;
                    int      src_r = 0;
                    int      src_g = 0;
                    int      src_b = 0;
                    int      src_a = 0;
                    int      colbfog_r = 0;
                    int      colbfog_g = 0;
                    int      colbfog_b = 0;
                    int      msel_r;
                    int      msel_g;
                    int      msel_b;
                    int      msel_a;
                    uint8_t  dest_r;
                    uint8_t  dest_g;
                    uint8_t  dest_b;
                    uint8_t  dest_a;
                    uint16_t dat;
                    int      sel;
                    int32_t  new_depth;
                    int32_t  w_depth;

                    if (state->w & 0xffff00000000)
                        w_depth = 0;
                    else if (!(state->w & 0xffff0000))
                        w_depth = 0xf001;
                    else {
                        int exp  = voodoo_fls((uint16_t) ((uint32_t) state->w >> 16));
                        int mant = (~(uint32_t) state->w >> (19 - exp)) & 0xfff;
                        w_depth  = (exp << 12) + mant + 1;
                        if (w_depth > 0xffff)
                            w_depth = 0xffff;
                    }

                    if (params->fbzMode & FBZ_STIPPLE) {
                        if (params->fbzMode & FBZ_STIPPLE_PATT) {
                            int index = ((real_y & 3) << 3) | (~x & 7);

                            if (!(state->stipple & (1U << index)))
                                goto skip_pixel;
                        } else {
                            state->stipple = (state->stipple << 1) | (state->stipple >> 31);
                            if (!(state->stipple & 0x80000000)) {
                                goto skip_pixel;
                            }
                        }
                    }

#if 0
                    w_depth = CLAMP16(w_depth);
#endif

                    if (params->fbzMode & FBZ_W_BUFFER)
                        new_depth = w_depth;
                    else
                        new_depth = CLAMP16(state->z >> 12);

                    if (params->fbzMode & FBZ_DEPTH_BIAS)
                        new_depth = CLAMP16(new_depth + (int16_t) params->zaColor);

                    if (params->fbzMode & FBZ_DEPTH_ENABLE) {
                        uint16_t old_depth = params->aux_tiled ? aux_mem[x_tiled] : aux_mem[x];

                        DEPTH_TEST((params->fbzMode & FBZ_DEPTH_SOURCE) ? (params->zaColor & 0xffff) : new_depth);
                    }

                    dat    = params->col_tiled ? fb_mem[x_tiled] : fb_mem[x];
                    dest_r = (dat >> 8) & 0xf8;
                    dest_g = (dat >> 3) & 0xfc;
                    dest_b = (dat << 3) & 0xf8;
                    dest_r |= (dest_r >> 5);
                    dest_g |= (dest_g >> 6);
                    dest_b |= (dest_b >> 5);
                    dest_a = 0xff;

                    if (params->fbzMode & FBZ_ALPHA_ENABLE) {
                        if (params->aux_tiled)
                            dest_a = aux_mem[x_tiled];
                        else
                            dest_a = aux_mem[x];
                    }

                    if (params->fbzColorPath & FBZCP_TEXTURE_ENABLED) {
                        if ((params->textureMode[0] & TEXTUREMODE_LOCAL_MASK) == TEXTUREMODE_LOCAL || !voodoo->dual_tmus) {
                            /*TMU0 only sampling local colour or only one TMU, only sample TMU0*/
                            voodoo_tmu_fetch(voodoo, params, state, 0, x);
                        } else if ((params->textureMode[0] & TEXTUREMODE_MASK) == TEXTUREMODE_PASSTHROUGH) {
                            /*TMU0 in pass-through mode, only sample TMU1*/
                            voodoo_tmu_fetch(voodoo, params, state, 1, x);

                            state->tex_r[0] = state->tex_r[1];
                            state->tex_g[0] = state->tex_g[1];
                            state->tex_b[0] = state->tex_b[1];
                            state->tex_a[0] = state->tex_a[1];
                        } else {
                            voodoo_tmu_fetch_and_blend(voodoo, params, state, x);
                        }
                    }

                    if (voodoo->trexInit1[0] & (1 << 18)) {
                        state->tex_r[0] = state->tex_g[0] = 0;
                        state->tex_b[0]                   = voodoo->tmuConfig;
                    }

                    if (cc_localselect_override)
                        sel = (state->tex_a[0] & 0x80) ? 1 : 0;
                    else
                        sel = cc_localselect;

                    if (sel) {
                        clocal_r = (params->color0 >> 16) & 0xff;
                        clocal_g = (params->color0 >> 8) & 0xff;
                        clocal_b = params->color0 & 0xff;
                    } else {
                        clocal_r = CLAMP(state->ir >> 12);
                        clocal_g = CLAMP(state->ig >> 12);
                        clocal_b = CLAMP(state->ib >> 12);
                    }

                    switch (_rgb_sel) {
                        case CC_LOCALSELECT_ITER_RGB: /*Iterated RGB*/
                            cother_r = CLAMP(state->ir >> 12);
                            cother_g = CLAMP(state->ig >> 12);
                            cother_b = CLAMP(state->ib >> 12);
                            break;

                        case CC_LOCALSELECT_TEX: /*TREX Color Output*/
                            cother_r = state->tex_r[0];
                            cother_g = state->tex_g[0];
                            cother_b = state->tex_b[0];
                            break;

                        case CC_LOCALSELECT_COLOR1: /*Color1 RGB*/
                            cother_r = (params->color1 >> 16) & 0xff;
                            cother_g = (params->color1 >> 8) & 0xff;
                            cother_b = params->color1 & 0xff;
                            break;

                        case CC_LOCALSELECT_LFB: /*Linear Frame Buffer*/
                            cother_r = src_r;
                            cother_g = src_g;
                            cother_b = src_b;
                            break;

                        default:
                            break;
                    }

                    if ((params->fbzMode & FBZ_CHROMAKEY) && cother_r == params->chromaKey_r && cother_g == params->chromaKey_g && cother_b == params->chromaKey_b) {
                        voodoo->fbiChromaFail++;
                        goto skip_pixel;
                    }

                    switch (cca_localselect) {
                        case CCA_LOCALSELECT_ITER_A:
                            alocal = CLAMP(state->ia >> 12);
                            break;

                        case CCA_LOCALSELECT_COLOR0:
                            alocal = (params->color0 >> 24) & 0xff;
                            break;

                        case CCA_LOCALSELECT_ITER_Z:
                            alocal = CLAMP(state->z >> 20);
                            break;

                        default:
                            voodoo_render_log("Bad cca_localselect %i\n", cca_localselect);
                            alocal = 0xff;
                            break;
                    }

                    switch (a_sel) {
                        case A_SEL_ITER_A:
                            aother = CLAMP(state->ia >> 12);
                            break;
                        case A_SEL_TEX:
                            aother = state->tex_a[0];
                            break;
                        case A_SEL_COLOR1:
                            aother = (params->color1 >> 24) & 0xff;
                            break;
                        default:
                            voodoo_render_log("Bad a_sel %i\n", a_sel);
                            aother = 0;
                            break;
                    }

                    if ((params->fbzMode & FBZ_ALPHA_MASK) && !(aother & 1)) {
                        goto skip_pixel;
                    }

                    if (cc_zero_other) {
                        src_r = 0;
                        src_g = 0;
                        src_b = 0;
                    } else {
                        src_r = cother_r;
                        src_g = cother_g;
                        src_b = cother_b;
                    }

                    if (cca_zero_other)
                        src_a = 0;
                    else
                        src_a = aother;

                    if (cc_sub_clocal) {
                        src_r -= clocal_r;
                        src_g -= clocal_g;
                        src_b -= clocal_b;
                    }

                    if (cca_sub_clocal)
                        src_a -= alocal;

                    switch (cc_mselect) {
                        case CC_MSELECT_ZERO:
                            msel_r = 0;
                            msel_g = 0;
                            msel_b = 0;
                            break;
                        case CC_MSELECT_CLOCAL:
                            msel_r = clocal_r;
                            msel_g = clocal_g;
                            msel_b = clocal_b;
                            break;
                        case CC_MSELECT_AOTHER:
                            msel_r = aother;
                            msel_g = aother;
                            msel_b = aother;
                            break;
                        case CC_MSELECT_ALOCAL:
                            msel_r = alocal;
                            msel_g = alocal;
                            msel_b = alocal;
                            break;
                        case CC_MSELECT_TEX:
                            msel_r = state->tex_a[0];
                            msel_g = state->tex_a[0];
                            msel_b = state->tex_a[0];
                            break;
                        case CC_MSELECT_TEXRGB:
                            msel_r = state->tex_r[0];
                            msel_g = state->tex_g[0];
                            msel_b = state->tex_b[0];
                            break;

                        default:
                            voodoo_render_log("Bad cc_mselect %i\n", cc_mselect);
                            msel_r = 0;
                            msel_g = 0;
                            msel_b = 0;
                            break;
                    }

                    switch (cca_mselect) {
                        case CCA_MSELECT_ZERO:
                            msel_a = 0;
                            break;
                        case CCA_MSELECT_ALOCAL:
                            msel_a = alocal;
                            break;
                        case CCA_MSELECT_AOTHER:
                            msel_a = aother;
                            break;
                        case CCA_MSELECT_ALOCAL2:
                            msel_a = alocal;
                            break;
                        case CCA_MSELECT_TEX:
                            msel_a = state->tex_a[0];
                            break;

                        default:
                            voodoo_render_log("Bad cca_mselect %i\n", cca_mselect);
                            msel_a = 0;
                            break;
                    }

                    if (!cc_reverse_blend) {
                        msel_r ^= 0xff;
                        msel_g ^= 0xff;
                        msel_b ^= 0xff;
                    }
                    msel_r++;
                    msel_g++;
                    msel_b++;

                    if (!cca_reverse_blend)
                        msel_a ^= 0xff;
                    msel_a++;

                    src_r = (src_r * msel_r) >> 8;
                    src_g = (src_g * msel_g) >> 8;
                    src_b = (src_b * msel_b) >> 8;
                    src_a = (src_a * msel_a) >> 8;

                    switch (cc_add) {
                        case CC_ADD_CLOCAL:
                            src_r += clocal_r;
                            src_g += clocal_g;
                            src_b += clocal_b;
                            break;
                        case CC_ADD_ALOCAL:
                            src_r += alocal;
                            src_g += alocal;
                            src_b += alocal;
                            break;
                        case 0:
                            break;
                        default:
                            voodoo_render_log("Bad cc_add %i\n", cc_add);
                    }

                    if (cca_add)
                        src_a += alocal;

                    src_r = CLAMP(src_r);
                    src_g = CLAMP(src_g);
                    src_b = CLAMP(src_b);
                    src_a = CLAMP(src_a);

                    if (cc_invert_output) {
                        src_r ^= 0xff;
                        src_g ^= 0xff;
                        src_b ^= 0xff;
                    }
                    if (cca_invert_output)
                        src_a ^= 0xff;

                    colbfog_r = src_r;
                    colbfog_g = src_g;
                    colbfog_b = src_b;

                    if (params->fogMode & FOG_ENABLE)
                        APPLY_FOG(src_r, src_g, src_b, state->z, state->ia, state->w);

                    if (params->alphaMode & 1)
                        ALPHA_TEST(src_a);

                    if (params->alphaMode & (1 << 4)) {
                        if (dithersub && !dither2x2 && voodoo->dithersub_enabled) {
                            dest_r = dithersub_rb[dest_r][real_y & 3][x & 3];
                            dest_g = dithersub_g[dest_g][real_y & 3][x & 3];
                            dest_b = dithersub_rb[dest_b][real_y & 3][x & 3];
                        }
                        if (dithersub && dither2x2 && voodoo->dithersub_enabled) {
                            dest_r = dithersub_rb2x2[dest_r][real_y & 1][x & 1];
                            dest_g = dithersub_g2x2[dest_g][real_y & 1][x & 1];
                            dest_b = dithersub_rb2x2[dest_b][real_y & 1][x & 1];
                        }
                        ALPHA_BLEND(src_r, src_g, src_b, src_a);

                        // TODO: Implement proper alpha blending support here for alpha values.
                        src_a = (((dest_aafunc == 4) ? dest_a * 256 : 0) + ((src_aafunc == 4) ? src_a * 256 : 0)) >> 8;
                        /*AONE + AONE can pass 255; the alpha plane saturates*/
                        if (src_a > 0xff)
                            src_a = 0xff;
                    }

                    if (update) {
                        if (dither) {
                            if (dither2x2) {
                                src_r = dither_rb2x2[src_r][real_y & 1][x & 1];
                                src_g = dither_g2x2[src_g][real_y & 1][x & 1];
                                src_b = dither_rb2x2[src_b][real_y & 1][x & 1];
                            } else {
                                src_r = dither_rb[src_r][real_y & 3][x & 3];
                                src_g = dither_g[src_g][real_y & 3][x & 3];
                                src_b = dither_rb[src_b][real_y & 3][x & 3];
                            }
                        } else {
                            src_r >>= 3;
                            src_g >>= 2;
                            src_b >>= 3;
                        }

                        if (params->fbzMode & FBZ_RGB_WMASK) {
                            if (params->col_tiled)
                                fb_mem[x_tiled] = src_b | (src_g << 5) | (src_r << 11);
                            else
                                fb_mem[x] = src_b | (src_g << 5) | (src_r << 11);
                        }
                        if ((params->fbzMode & (FBZ_DEPTH_WMASK | FBZ_ALPHA_ENABLE)) == (FBZ_DEPTH_WMASK | FBZ_ALPHA_ENABLE)) {
                            if (params->aux_tiled)
                                aux_mem[x_tiled] = src_a;
                            else
                                aux_mem[x] = src_a;
                        }
                        else if ((params->fbzMode & (FBZ_DEPTH_WMASK | FBZ_DEPTH_ENABLE)) == (FBZ_DEPTH_WMASK | FBZ_DEPTH_ENABLE)) {
                            if (params->aux_tiled)
                                aux_mem[x_tiled] = new_depth;
                            else
                                aux_mem[x] = new_depth;
                        }
                    }
                }
                voodoo->fbiPixelsOut++;
skip_pixel:
                if (state->xdir > 0) {
                    state->ir += params->dRdX;
                    state->ig += params->dGdX;
                    state->ib += params->dBdX;
                    state->ia += params->dAdX;
                    state->z += params->dZdX;
                    state->tmu0_s += params->tmu[0].dSdX;
                    state->tmu0_t += params->tmu[0].dTdX;
                    state->tmu0_w += params->tmu[0].dWdX;
                    state->tmu1_s += params->tmu[1].dSdX;
                    state->tmu1_t += params->tmu[1].dTdX;
                    state->tmu1_w += params->tmu[1].dWdX;
                    state->w += params->dWdX;
                } else {
                    state->ir -= params->dRdX;
                    state->ig -= params->dGdX;
                    state->ib -= params->dBdX;
                    state->ia -= params->dAdX;
                    state->z -= params->dZdX;
                    state->tmu0_s -= params->tmu[0].dSdX;
                    state->tmu0_t -= params->tmu[0].dTdX;
                    state->tmu0_w -= params->tmu[0].dWdX;
                    state->tmu1_s -= params->tmu[1].dSdX;
                    state->tmu1_t -= params->tmu[1].dTdX;
                    state->tmu1_w -= params->tmu[1].dWdX;
                    state->w -= params->dWdX;
                }

                x += state->xdir;
            } while (start_x != x2);
        } while (x2 != span_end_x);

        pixels_in += state->pixel_count;

        if (voodoo->params.draw_offset == voodoo->params.front_offset && !SLI_ENABLED) {
            if ((real_y >= 0) && (real_y < 2048))
                voodoo->dirty_line[real_y] = 1;
        }
    }

    atomic_fetch_add(&voodoo->fbiPixelsIn, pixels_in);

    voodoo->texture_cache[0][params->tex_entry[0]].refcount_r[odd_even]++;
    voodoo->texture_cache[1][params->tex_entry[1]].refcount_r[odd_even]++;
}

void
voodoo_triangle(voodoo_t *voodoo, voodoo_params_t *params, int odd_even)
{
    voodoo_state_t state = { 0 };
    int            vertexAy_adjusted;
    int            vertexCy_adjusted;
    int            dx;
    int            dy;

    dx = 8 - (params->vertexAx & 0xf);
    if ((params->vertexAx & 0xf) > 8)
        dx += 16;
    dy = 8 - (params->vertexAy & 0xf);
    if ((params->vertexAy & 0xf) > 8)
        dy += 16;

#if 0
voodoo_render_log("voodoo_triangle %i %i %i : vA %f, %f  vB %f, %f  vC %f, %f f %i,%i %08x %08x %08x,%08x tex=%i,%i fogMode=%08x\n",
                  odd_even, PARAMS_READ_IDX(voodoo, odd_even), PARAMS_READ_IDX(voodoo, odd_even) & PARAM_MASK, (float)params->vertexAx / 16.0, (float)params->vertexAy / 16.0,
                  (float)params->vertexBx / 16.0, (float)params->vertexBy / 16.0,
                  (float)params->vertexCx / 16.0, (float)params->vertexCy / 16.0,
                  (params->fbzColorPath & FBZCP_TEXTURE_ENABLED) ? params->tformat[0] : 0,
                  (params->fbzColorPath & FBZCP_TEXTURE_ENABLED) ? params->tformat[1] : 0, params->fbzColorPath, params->alphaMode, params->textureMode[0],params->textureMode[1], params->tex_entry[0],params->tex_entry[1], params->fogMode);
#endif

    state.base_r        = params->startR;
    state.base_g        = params->startG;
    state.base_b        = params->startB;
    state.base_a        = params->startA;
    state.base_z        = params->startZ;
    state.tmu[0].base_s = params->tmu[0].startS;
    state.tmu[0].base_t = params->tmu[0].startT;
    state.tmu[0].base_w = params->tmu[0].startW;
    state.tmu[1].base_s = params->tmu[1].startS;
    state.tmu[1].base_t = params->tmu[1].startT;
    state.tmu[1].base_w = params->tmu[1].startW;
    state.base_w        = params->startW;

    if (params->fbzColorPath & FBZ_PARAM_ADJUST) {
        state.base_r += (dx * params->dRdX + dy * params->dRdY) >> 4;
        state.base_g += (dx * params->dGdX + dy * params->dGdY) >> 4;
        state.base_b += (dx * params->dBdX + dy * params->dBdY) >> 4;
        state.base_a += (dx * params->dAdX + dy * params->dAdY) >> 4;
        state.base_z += (dx * params->dZdX + dy * params->dZdY) >> 4;
        state.tmu[0].base_s += (dx * params->tmu[0].dSdX + dy * params->tmu[0].dSdY) >> 4;
        state.tmu[0].base_t += (dx * params->tmu[0].dTdX + dy * params->tmu[0].dTdY) >> 4;
        state.tmu[0].base_w += (dx * params->tmu[0].dWdX + dy * params->tmu[0].dWdY) >> 4;
        state.tmu[1].base_s += (dx * params->tmu[1].dSdX + dy * params->tmu[1].dSdY) >> 4;
        state.tmu[1].base_t += (dx * params->tmu[1].dTdX + dy * params->tmu[1].dTdY) >> 4;
        state.tmu[1].base_w += (dx * params->tmu[1].dWdX + dy * params->tmu[1].dWdY) >> 4;
        state.base_w += (dx * params->dWdX + dy * params->dWdY) >> 4;
    }

    tris++;

    state.vertexAy = params->vertexAy & ~0xffff0000;
    if (state.vertexAy & 0x8000)
        state.vertexAy |= 0xffff0000;
    state.vertexBy = params->vertexBy & ~0xffff0000;
    if (state.vertexBy & 0x8000)
        state.vertexBy |= 0xffff0000;
    state.vertexCy = params->vertexCy & ~0xffff0000;
    if (state.vertexCy & 0x8000)
        state.vertexCy |= 0xffff0000;

    state.vertexAx = params->vertexAx & ~0xffff0000;
    if (state.vertexAx & 0x8000)
        state.vertexAx |= 0xffff0000;
    state.vertexBx = params->vertexBx & ~0xffff0000;
    if (state.vertexBx & 0x8000)
        state.vertexBx |= 0xffff0000;
    state.vertexCx = params->vertexCx & ~0xffff0000;
    if (state.vertexCx & 0x8000)
        state.vertexCx |= 0xffff0000;

    vertexAy_adjusted = (state.vertexAy + 7) >> 4;
    vertexCy_adjusted = (state.vertexCy + 7) >> 4;

    if (state.vertexBy - state.vertexAy)
        state.dxAB = (int) ((((int64_t) state.vertexBx << 12) - ((int64_t) state.vertexAx << 12)) << 4) / (state.vertexBy - state.vertexAy);
    else
        state.dxAB = 0;
    if (state.vertexCy - state.vertexAy)
        state.dxAC = (int) ((((int64_t) state.vertexCx << 12) - ((int64_t) state.vertexAx << 12)) << 4) / (state.vertexCy - state.vertexAy);
    else
        state.dxAC = 0;
    if (state.vertexCy - state.vertexBy)
        state.dxBC = (int) ((((int64_t) state.vertexCx << 12) - ((int64_t) state.vertexBx << 12)) << 4) / (state.vertexCy - state.vertexBy);
    else
        state.dxBC = 0;

    state.lod_min[0] = (params->tLOD[0] & 0x3f) << 6;
    state.lod_max[0] = ((params->tLOD[0] >> 6) & 0x3f) << 6;
    if (state.lod_min[0] > 0x800)
        state.lod_min[0] = 0x800;
    if (state.lod_max[0] > 0x800)
        state.lod_max[0] = 0x800;
    state.lod_min[1] = (params->tLOD[1] & 0x3f) << 6;
    state.lod_max[1] = ((params->tLOD[1] >> 6) & 0x3f) << 6;
    if (state.lod_min[1] > 0x800)
        state.lod_min[1] = 0x800;
    if (state.lod_max[1] > 0x800)
        state.lod_max[1] = 0x800;

    state.xdir = params->sign ? -1 : 1;

    state.stipple = params->stipple;

    voodoo_half_triangle(voodoo, params, &state, vertexAy_adjusted, vertexCy_adjusted, odd_even);
}

static void
render_thread(void *param, int odd_even)
{
    voodoo_t *voodoo = (voodoo_t *) param;

    while (voodoo->render_thread_run[odd_even]) {
        thread_set_event(voodoo->render_not_full_event[odd_even]);
        thread_wait_event(voodoo->wake_render_thread[odd_even], -1);
        thread_reset_event(voodoo->wake_render_thread[odd_even]);
#if (defined __aarch64__ || defined _M_ARM64)
    process_work:
#endif
        RENDER_VOODOO_BUSY(voodoo, odd_even) = 1;

        while (!PARAM_EMPTY(odd_even)) {
            voodoo_params_t *params = &voodoo->params_buffer[PARAMS_READ_IDX(voodoo, odd_even) & PARAM_MASK];

            voodoo_triangle(voodoo, params, odd_even);

            PARAMS_READ_IDX(voodoo, odd_even)++;

            if (PARAM_ENTRIES(odd_even) > (PARAM_SIZE - 10))
                thread_set_event(voodoo->render_not_full_event[odd_even]);
        }

        RENDER_VOODOO_BUSY(voodoo, odd_even) = 0;
#if (defined __aarch64__ || defined _M_ARM64)
        /* Spin briefly before sleeping to absorb burst triangle submissions
           from the JIT without expensive context-switch overhead. */
        for (int spins = 0; spins < 256; spins++) {
#ifdef _MSC_VER
            __yield();
#else
            __asm__ volatile("yield");
#endif
            if (!PARAM_EMPTY(odd_even))
                goto process_work;
        }
#endif
    }
}

void
voodoo_render_thread_1(void *param)
{
    render_thread(param, 0);
}
void
voodoo_render_thread_2(void *param)
{
    render_thread(param, 1);
}
void
voodoo_render_thread_3(void *param)
{
    render_thread(param, 2);
}
void
voodoo_render_thread_4(void *param)
{
    render_thread(param, 3);
}

void
voodoo_queue_triangle(voodoo_t *voodoo, voodoo_params_t *params)
{
    voodoo_params_t *params_new = &voodoo->params_buffer[PARAMS_WRITE_IDX(voodoo) & PARAM_MASK];

    while (PARAM_FULL(0) || (voodoo->render_threads >= 2 && PARAM_FULL(1)) || (voodoo->render_threads == 4 && (PARAM_FULL(2) || PARAM_FULL(3)))) {
        thread_reset_event(voodoo->render_not_full_event[0]);
        if (voodoo->render_threads >= 2)
            thread_reset_event(voodoo->render_not_full_event[1]);
        if (voodoo->render_threads == 4) {
            thread_reset_event(voodoo->render_not_full_event[2]);
            thread_reset_event(voodoo->render_not_full_event[3]);
        }
        if (PARAM_FULL(0))
            thread_wait_event(voodoo->render_not_full_event[0], -1); /*Wait for room in ringbuffer*/
        if (voodoo->render_threads >= 2 && PARAM_FULL(1))
            thread_wait_event(voodoo->render_not_full_event[1], -1); /*Wait for room in ringbuffer*/
        if (voodoo->render_threads == 4 && PARAM_FULL(2))
            thread_wait_event(voodoo->render_not_full_event[2], -1); /*Wait for room in ringbuffer*/
        if (voodoo->render_threads == 4 && PARAM_FULL(3))
            thread_wait_event(voodoo->render_not_full_event[3], -1); /*Wait for room in ringbuffer*/
    }

    voodoo_use_texture(voodoo, params, 0);
    if (voodoo->dual_tmus)
        voodoo_use_texture(voodoo, params, 1);

    memcpy(params_new, params, sizeof(voodoo_params_t));

    PARAMS_WRITE_IDX(voodoo)++;

    if (PARAM_ENTRIES(0) < 4 || (voodoo->render_threads >= 2 && PARAM_ENTRIES(1) < 4) || (voodoo->render_threads == 4 && (PARAM_ENTRIES(2) < 4 || PARAM_ENTRIES(3) < 4)))
        voodoo_wake_render_thread(voodoo);
}
