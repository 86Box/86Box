/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ATI 3D Rage II+ (Mach64 GT-B) 3D engine and front-end scaler.
 *
 *          The draw engine of the Rage II+ adds a 3D pipeline to the Mach64
 *          one: Gouraud shaded, texture mapped, Z buffered and alpha blended
 *          trapezoids and lines, and a front-end scaler that stretches and
 *          color converts video into the frame buffer. Its registers sit in
 *          the GUI register block next to the 2D ones; the 2D engine keeps
 *          those it shares with them (vid_ati_mach64_accel.c).
 *
 *          Register layout and fixed-point formats are those of the
 *          "mach64 Register Reference Guide - ATI-264VT and 3D RAGE",
 *          RRG-G02700 (the VT/RAGE RRG below), chapter 6.
 *
 * Authors: Avastrap2, <https://github.com/Avastrap2>
 *
 *          Copyright 2026 Avastrap2.
 */

#include <float.h>
#include <math.h>
#include <simde/x86/sse2.h>
#include "vid_ati_mach64.h"
#include <86box/dma.h>
#include <86box/agpgart.h>

/* GUI registers, byte offsets in the register block. */
#define DST_BRES_LNTH  0x120 /* also LEAD_BRES_LNTH */
#define DST_Y_X_ALIAS  0x134
#define TRAIL_BRES_ERR 0x138
#define TRAIL_BRES_INC 0x13c
#define TRAIL_BRES_DEC 0x140
#define LEAD_BRES_LNTH 0x144
#define Z_OFF_PITCH    0x148
#define Z_CNTL         0x14c
#define TEX_0_OFF      0x1c0 /* TEX_0_OFF..TEX_10_OFF, the mip maps */
#define TEX_10_OFF     0x1e8
#define SCALE_Y_OFF    0x1c0 /* TEX_0_OFF */
#define SCALE_WIDTH    0x1dc /* TEX_7_OFF */
#define SCALE_HEIGHT   0x1e0 /* TEX_8_OFF */
#define SCALE_Y_PITCH  0x1ec
#define SCALE_X_INC    0x1f0
#define SCALE_Y_INC    0x1f4
#define SCALE_VACC     0x1f8
#define SCALE_3D_CNTL  0x1fc
#define FIFO_STAT      0x310
#define GUI_STAT       0x338
#define S_X_INC2       0x340
#define S_Y_INC2       0x344
#define S_XY_INC2      0x348
#define S_XINC_START   0x34c
#define S_Y_INC        0x350 /* also SCALE_Y_PITCH */
#define S_START        0x354
#define T_X_INC2       0x358
#define T_Y_INC2       0x35c
#define T_XY_INC2      0x360
#define T_XINC_START   0x364
#define T_Y_INC        0x368
#define T_START        0x36c
#define TEX_SIZE_PITCH 0x370
#define TEX_PALETTE    0x37c
#define RED_X_INC      0x3c0 /* also SCALE_X_INC */
#define RED_Y_INC      0x3c4
#define RED_START      0x3c8 /* also SCALE_HACC */
#define GREEN_X_INC    0x3cc /* also SCALE_Y_INC */
#define GREEN_Y_INC    0x3d0
#define GREEN_START    0x3d4
#define BLUE_X_INC     0x3d8 /* also SCALE_XUV_INC */
#define BLUE_Y_INC     0x3dc
#define BLUE_START     0x3e0 /* also SCALE_UV_HACC */
#define Z_X_INC        0x3e4
#define Z_Y_INC        0x3e8
#define Z_START        0x3ec
#define ALPHA_X_INC    0x3f0
#define ALPHA_Y_INC    0x3f4
#define ALPHA_START    0x3f8
#define SCALE_HACC     RED_START
#define SCALE_XUV_INC  BLUE_X_INC
#define SCALE_UV_HACC  BLUE_START

/* DST_BRES_LNTH */
#define DRAW_TRAP (1u << 15)
#define LINE_DIS  (1u << 31) /* DST_BRES_LNTH_LINE_DIS */

/* DST_CNTL, GT-B additions */
#define TRAIL_X_DIR     (1u << 13)
#define TRAP_FILL_DIR   (1u << 14)
#define TRAIL_BRES_SIGN (1u << 15)
#define BRES_SIGN_AUTO  (1u << 16)

/* Z_CNTL */
#define Z_EN         (1u << 0)
#define Z_TEST_SHIFT 4
#define Z_MASK       (1u << 8)

/* SCALE_3D_CNTL */
#define SCALE_PIX_EXPAND   (1u << 0)
#define SCALE_DITHER       (1u << 1)
#define DITHER_EN          (1u << 2)
#define DITHER_INIT        (1u << 3)
#define ROUND_EN           (1u << 4)
#define SCALE_3D_FCN_SHIFT 6
#define SCALE_PIX_REP      (1u << 8)
#define NEAREST_TEX_VIS    (1u << 9)
#define APPLE_YUV_MODE     (1u << 10)
#define ALPHA_FOG_SHIFT    11
#define COLOR_OVERRIDE     (1u << 13)
#define RED_DITHER_MAX     (1u << 14)
#define ALPHA_BLEND_SRC    16
#define ALPHA_BLEND_DST    19
#define TEX_LIGHT_FCN      22
#define MIP_MAP_DISABLE    (1u << 24)
#define BILINEAR_TEX_EN    (1u << 25)
#define TEX_BLEND_FCN      26
#define TEX_AMASK_AEN      (1u << 28)
#define TEX_AMASK_MODE     (1u << 29)
#define TEX_MAP_AEN        (1u << 30)
#define SRC_3D_SEL         (1u << 31)

/* SCALE_3D_FCN */
#define FCN_SCALE   1
#define FCN_TEXTURE 2
#define FCN_SHADE   3

/* ALPHA_FOG_EN */
#define ALPHA_FOG_BLEND 1
#define ALPHA_FOG_FOG   2

/* DP_PIX_WIDTH, the bank and nibble of a 4-bit texel */
#define CI4_RGB_INDEX_SHIFT 20
#define CI4_RGB_LOW_NIBBLE  (1u << 26)
#define CI4_RGB_HIGH_NIBBLE (1u << 27)

/* Horizontal scissors are 13 bits signed on the Rage II family (II, II+,
   II+DVD and PCI IIC, where SC_RIGHT 1FFFh clips everything and 2000h lets
   column 0 through); the Rage Pro family keeps 14 bits. */
#define SC_X_BITS 14

static inline int
mach64_3d_sc_x_bits(const mach64_t *mach64)
{
    return mach64_rage2_family(mach64) ? 13 : SC_X_BITS;
}

/* Block 0 registers of the Rage Pro (atiregs.h "GTPro"). */
#define RP_ALPHA_TST_CNTL      0x150
#define RP_SECONDARY_STW_EXP   0x158
#define RP_SECONDARY_T_START   0x17c
#define RP_BM_HOSTDATA         0x244
#define RP_BM_ADDR             0x248
#define RP_BM_GUI_TABLE_CMD    0x24c
#define RP_TEX_PALETTE_INDEX   0x340
#define RP_STW_EXP             0x344
#define RP_LOG_MAX_INC         0x348
#define RP_W_X_INC             0x358
#define RP_W_Y_INC             0x35c
#define RP_W_START             0x360
#define RP_TEX_CNTL            0x374
#define RP_SECONDARY_TEX_OFF   0x378
#define RP_SCALE_PITCH_BOTH    0x380
#define RP_SCALE_OFF_ACC       0x388
#define RP_SCALE_DST_Y_X       0x38c
#define XL_SCALE_DST_HEIGHT_WIDTH 0x390
#define RP_COMPOSITE_SHADOW_ID 0x398
#define RP_SPECULAR_FIRST      0x39c
#define RP_SPECULAR_LAST       0x3bc

#define RP_TEX_PALETTE_INDEX_MASK 0x3ffu

/* SETUP_CNTL */
#define RP_DONT_START_TRI   (1u << 0)
#define RP_DONT_START_ANY   (1u << 2)
#define RP_FLAT_SHADE_SHIFT 3

/* TEX_CNTL */
#define RP_LOD_BIAS_SHIFT      0
#define RP_COMP_FACTOR_SHIFT   4
#define RP_TEXTURE_COMPOSITE   (1u << 8)
#define RP_COMP_COMBINE_SHIFT  9
#define RP_COMP_BLEND_BILINEAR (1u << 11)
#define RP_COMP_FILTER_BILIN   (1u << 12)
#define RP_COMP_ALPHA          (1u << 13)
#define RP_TEXTURE_TILING      (1u << 14)
#define RP_COMPOSITE_TEX_TILING (1u << 15)
#define RP_TEXTURE_CLAMP_S     (1u << 17)
#define RP_TEXTURE_CLAMP_T     (1u << 18)
#define RP_TEX_ST_DIRECT       (1u << 19)
#define RP_TEX_SRC_AGP         (1u << 20)
#define RP_TEX_VQ              (1u << 21)
#define RP_TEX_CACHE_FLUSH     (1u << 23)
#define RP_TEX_CACHE_SIZE_SELECT (1u << 30)
#define RP_SEC_TEX_CLAMP_S     (1u << 24)
#define RP_SEC_TEX_CLAMP_T     (1u << 25)
#define RP_SECONDARY_STW       (1u << 31)

/* ALPHA_TST_CNTL */
#define RP_ALPHA_TEST_EN       (1u << 0)
#define RP_ALPHA_TEST_SHIFT    4
#define RP_ALPHA_DST_SHIFT     8
#define RP_ALPHA_TST_SRC_ALPHA (1u << 12)
#define RP_IDCT_EN             (1u << 15) /* the Rage XL's */
#define RP_REF_ALPHA_SHIFT     16
#define RP_SPECULAR_LIGHT_EN   (1u << 31)

/* SCALE_3D_CNTL bits that differ from the GT-B's. */
#define RP_ALPHA_BLEND_SAT (1u << 13)

/* S/T trajectory registers that hold the hidden accumulator bits. */
#define TEX_HIDDEN_S_XINC  (1u << 0)
#define TEX_HIDDEN_S_YINC  (1u << 1)
#define TEX_HIDDEN_S_START (1u << 2)
#define TEX_HIDDEN_T_XINC  (1u << 3)
#define TEX_HIDDEN_T_YINC  (1u << 4)
#define TEX_HIDDEN_T_START (1u << 5)
#define TEX_HIDDEN_ALL     0x3f

typedef struct rgba_t {
    int r;
    int g;
    int b;
    int a;
} rgba_t;

/* X error diffusion: the scan line it is on and each component's error. */
typedef struct mach64_3d_dither_t {
    int valid;
    int y;
    int err[3];
} mach64_3d_dither_t;

/* A row of a trapezoid as the edge walk leaves it: its span and the
   interpolators at its leading edge. */
typedef struct mach64_3d_row_t {
    int     y;
    int     lead;
    int     first;
    int     end;
    int64_t r, g, b, a, z;
    int64_t s, sxi, syi;
    int64_t t, txi, tyi;
} mach64_3d_row_t;

#define MACH64_3D_ROWS    128 /* rows walked before they are drawn */
#define MACH64_3D_THREADS 4   /* the emulation thread and up to three helpers */
#define MACH64_RP_AGP_PAGES 256

typedef struct mach64_3d_rows_job_t mach64_3d_rows_job_t;
typedef struct mach64_rp_tri_t      mach64_rp_tri_t;

/* The AGP pages a triangle's texels have come from, direct mapped by page
   number: the page's bus address with bit 0 set, and where it is in host
   memory, NULL for a page read through the handlers. The guest runs only
   between triangles, so they hold for one. Each drawing thread has its
   own. */
typedef struct mach64_rp_agp_cache_t {
    unsigned       gen;
    uint32_t       tag[MACH64_RP_AGP_PAGES];
    const uint8_t *ptr[MACH64_RP_AGP_PAGES];
} mach64_rp_agp_cache_t;

/* A row of a Rage Pro triangle: its pixels first to last, inclusive. */
typedef struct mach64_rp_span_t {
    int y;
    int first;
    int last;
} mach64_rp_span_t;

/* A helper thread, drawing every threads-th row from its index on. */
typedef struct mach64_3d_helper_t {
    struct mach64_3d_t   *ctx;
    int                   index;
    thread_t             *thread;
    event_t              *go;
    atomic_int            sleeping;
    unsigned              seen; /* the last batch it took, from its making on */
    mach64_3d_dither_t    dither;
    mach64_rp_agp_cache_t agp;
} mach64_3d_helper_t;

struct mach64_3d_t {
    mach64_t *mach64;
    int       idct_render_intra;
    uint32_t  regs[256];            /* the register block, as dwords */
    uint32_t  texture_palette[256]; /* CI8 texels, 0x00RRGGBB */
    uint8_t   texture_palette_ram[0x800]; /* Rage Pro texture cache palette image */
    uint32_t  texture_palette_index;

    /* The trailing edge is a live trajectory register, like DST_Y_X. */
    int trail_x;
    int trail_valid;

    /* TEX_HIDDEN_*: the S/T registers whose value is the live accumulator,
       wider than the register, until the guest writes them again. */
    uint8_t tex_hidden;

    /* X error diffusion of the current scan line. */
    mach64_3d_dither_t dither;

    /*
     * The rows a trapezoid has walked and not yet drawn, and the threads
     * that draw them: 1, 2 or 4 with the emulation thread. The helpers are
     * made on first use; a draw returns only when all its rows are done.
     * job_gen counts the batches handed to the helpers, job_left the
     * helpers still drawing the last one.
     */
    mach64_3d_row_t             rows[MACH64_3D_ROWS];
    int                         threads;
    int                         helpers_made;
    int                         helpers_quit;
    mach64_3d_helper_t          helpers[MACH64_3D_THREADS - 1];
    const mach64_3d_rows_job_t *job;
    const mach64_rp_tri_t      *rp_job; /* a Rage Pro triangle's spans instead */
    int                         job_threads;
    atomic_uint                 job_gen;
    atomic_int                  job_left;
    uint64_t                    spin_ticks;

    /* The 3D Rage Pro's setup engine. Each vertex's S, T, W,
       SPEC_ARGB, Z, ARGB and X_Y as written, by any of their addresses, and
       its secondary S, T and W; SETUP_CNTL. */
    uint32_t vtx[3][7];
    uint32_t vtx_sec[3][3];
    uint32_t setup_cntl;
    uint32_t one_over_area;
    /* The emulation thread's AGP pages, and the rows of a triangle found
       and not yet drawn. */
    mach64_rp_agp_cache_t agp;
    mach64_rp_span_t      rp_spans[MACH64_3D_ROWS];
    int                   rp_nspans;
    void                 *rp_tex_cache;
};

static void mach64_rp_draw_spans(mach64_3d_t *ctx, const mach64_rp_tri_t *tri, int first, int step, mach64_3d_dither_t *dither,
                                 mach64_rp_agp_cache_t *agp);

static int
mach64_3d_clamp8(int v)
{
    return (v < 0) ? 0 : ((v > 255) ? 255 : v);
}

/* A color as 0xAARRGGBB, which the texture path carries, and back; the
   components must be 0 to 255. */
static inline rgba_t
mach64_3d_argb_rgba(uint32_t argb)
{
    rgba_t c = { (argb >> 16) & 0xff, (argb >> 8) & 0xff, argb & 0xff, argb >> 24 };

    return c;
}

static inline uint32_t
mach64_3d_rgba_argb(rgba_t c)
{
    return ((uint32_t) c.a << 24) | ((uint32_t) c.r << 16) | ((uint32_t) c.g << 8) | (uint32_t) c.b;
}

static int
mach64_3d_sign_extend(uint32_t v, unsigned bits)
{
    uint32_t sign = 1u << (bits - 1);

    v &= (1u << bits) - 1;
    return (int) ((v ^ sign) - sign);
}

/*
 * The trajectory and interpolator registers use only some of their 32 bits
 * (VT/RAGE RRG chapter 6). Values are kept in the raw accumulator scale the
 * engine uses, with the reserved bits dropped and the sign taken from the
 * field's top bit.
 */
static int32_t
mach64_3d_signed_field_decode(uint32_t raw, unsigned lsb, unsigned width)
{
    uint32_t mask  = (UINT32_C(1) << width) - 1;
    uint32_t sign  = UINT32_C(1) << (width - 1);
    uint32_t field = (raw >> lsb) & mask;
    int32_t  value = (int32_t) ((field ^ sign) - sign);

    return (int32_t) ((int64_t) value * (INT64_C(1) << lsb));
}

/* S.10.16: S/T X_INC2, Y_INC2 and XY_INC2. */
static int32_t
mach64_3d_s10_16_decode(uint32_t raw)
{
    return mach64_3d_signed_field_decode(raw, 0, 27);
}

static uint32_t
mach64_3d_s10_16_encode(int64_t value)
{
    return (uint32_t) value & 0x07ffffff;
}

/* S.11.16: S/T XINC_START and Y_INC. */
static int32_t
mach64_3d_s11_16_decode(uint32_t raw)
{
    return mach64_3d_signed_field_decode(raw, 0, 28);
}

static uint32_t
mach64_3d_s11_16_encode(int64_t value)
{
    return (uint32_t) value & 0x0fffffff;
}

/* S/T START: unsigned 10.11 in bits 25:5, in the 16-bit fraction scale. */
static int32_t
mach64_3d_u10_11_decode(uint32_t raw)
{
    return (int32_t) (raw & 0x03ffffe0);
}

static uint32_t
mach64_3d_u10_11_encode(int64_t value)
{
    return (uint32_t) value & 0x03ffffe0;
}

/* Color and alpha: S.8.12 in bits 24:4, so 16 fraction bits as stored. */
static int32_t
mach64_3d_s8_12_decode(uint32_t raw)
{
    return mach64_3d_signed_field_decode(raw, 4, 21);
}

static uint32_t
mach64_3d_s8_12_encode(int64_t value)
{
    return (uint32_t) value & 0x01fffff0;
}

/*
 * An interpolated color goes through the register's own field before it is
 * clamped: ATI's set-up can carry an interpolator outside the field beyond
 * the edge of a thin triangle and back to a valid color at the next sample,
 * which a clamp of the wide sum would lose. Only the sign and the eight
 * integer bits matter here.
 */
static int
mach64_3d_s8_12_color(int64_t value)
{
    uint32_t integer = ((uint32_t) value >> 16) & 0x1ff;

    return (integer & 0x100) ? 0 : (int) integer;
}

/*
 * The Rage II family's drawn color clamps at both ends: on a real II+DVD an
 * integer part of 100h to 12Ch (bit 24 set) draws 255 and one of 1F8h to
 * 1FFh draws 0. Where between the two it turns is unmeasured; it is taken
 * here as the middle, bit 23, the field's last bit but the sign.
 */
static inline int
mach64_3d_s8_12_color_sat(int64_t value, int saturate)
{
    uint32_t integer = ((uint32_t) value >> 16) & 0x1ff;

    if (!(integer & 0x100))
        return (int) integer;
    if (!saturate || (integer & 0x080))
        return 0;
    return 255;
}

/* Z: S.16.12 in bits 28:0. */
static int32_t
mach64_3d_s16_12_decode(uint32_t raw)
{
    return mach64_3d_signed_field_decode(raw, 0, 29);
}

static uint32_t
mach64_3d_s16_12_encode(int64_t value)
{
    return (uint32_t) value & 0x1fffffff;
}

/* The Rage II family clamps Z as it clamps color: 65536 and up writes FFFFh
   (a rising Z holds FFFFh from 65535 on), below 0 writes 0. The turn between
   the two is taken at the middle, as for color. */
static inline uint16_t
mach64_3d_s16_12_depth_sat(int64_t value, int saturate)
{
    uint32_t integer = ((uint32_t) value >> 12) & 0x1ffff;

    if (!(integer & 0x10000))
        return (uint16_t) integer;
    if (!saturate || (integer & 0x08000))
        return 0;
    return 0xffff;
}

/*
 * The video memory accesses of the engine, little endian and wrapping
 * like the frame buffer, marking each changed page once per pixel.
 */
static uint8_t
mach64_3d_vram_read8(mach64_t *mach64, uint32_t addr)
{
    return mach64->svga.vram[addr & mach64->vram_mask];
}

/* Only a value at the very end of video memory wraps to its start. */
static inline uint16_t
mach64_3d_vram_read16(mach64_t *mach64, uint32_t addr)
{
    const uint8_t *vram = mach64->svga.vram;
    uint32_t       mask = mach64->vram_mask;
    uint32_t       a    = addr & mask;

    if (a < mask)
        return vram[a] | (vram[a + 1] << 8);
    return vram[a] | (vram[0] << 8);
}

static inline uint32_t
mach64_3d_vram_read32(mach64_t *mach64, uint32_t addr)
{
    const uint8_t *vram = mach64->svga.vram;
    uint32_t       mask = mach64->vram_mask;
    uint32_t       a    = addr & mask;

    if (a < (mask - 2))
        return vram[a] | (vram[a + 1] << 8) | (vram[a + 2] << 16) | ((uint32_t) vram[a + 3] << 24);
    return vram[a] | (vram[(addr + 1) & mask] << 8) | (vram[(addr + 2) & mask] << 16) | ((uint32_t) vram[(addr + 3) & mask] << 24);
}

static uint32_t
mach64_3d_vram_read(mach64_t *mach64, uint32_t addr, int bpp)
{
    switch (bpp) {
        case 1:
            return mach64_3d_vram_read8(mach64, addr);
        case 2:
            return mach64_3d_vram_read16(mach64, addr);
        case 4:
            return mach64_3d_vram_read32(mach64, addr);
        default:
            return 0;
    }
}

/* A page already marked is not written again, so threads drawing rows of
   the same pages do not fight over its cache line. */
static inline void
mach64_3d_vram_changed(mach64_t *mach64, uint32_t addr, unsigned bytes)
{
    uint32_t first = addr & mach64->vram_mask;
    uint32_t last  = (addr + bytes - 1) & mach64->vram_mask;
    uint8_t  stamp = mach64->svga.monitor->mon_changeframecount;

    if (mach64->svga.changedvram[first >> 12] != stamp)
        mach64->svga.changedvram[first >> 12] = stamp;
    if (((first >> 12) != (last >> 12)) && (mach64->svga.changedvram[last >> 12] != stamp))
        mach64->svga.changedvram[last >> 12] = stamp;
}

/* Marks every 4 KB page touched by a contiguous or wrapping span. */
static inline void
mach64_3d_vram_mark_range(mach64_t *mach64, uint32_t addr, uint32_t bytes)
{
    uint32_t first_pg = (addr & mach64->vram_mask) >> 12;
    uint32_t last_pg  = ((addr + bytes - 1) & mach64->vram_mask) >> 12;
    uint8_t  stamp    = mach64->svga.monitor->mon_changeframecount;
    uint8_t *chg      = mach64->svga.changedvram;

    if (first_pg <= last_pg) {
        for (uint32_t pg = first_pg; pg <= last_pg; pg++) {
            if (chg[pg] != stamp)
                chg[pg] = stamp;
        }
    } else {
        uint32_t max_pg = mach64->vram_mask >> 12;

        for (uint32_t pg = first_pg; pg <= max_pg; pg++) {
            if (chg[pg] != stamp)
                chg[pg] = stamp;
        }
        for (uint32_t pg = 0; pg <= last_pg; pg++) {
            if (chg[pg] != stamp)
                chg[pg] = stamp;
        }
    }
}

static inline void
mach64_3d_vram_write(mach64_t *mach64, uint32_t addr, uint32_t val, int bpp)
{
    uint32_t mask = mach64->vram_mask;
    uint8_t *vram = mach64->svga.vram;
    uint32_t a    = addr & mask;

    if ((bpp == 2) && (a < mask)) {
        uint16_t v = val;

        memcpy(&vram[a], &v, 2); /* little endian, as the loop stores it */
    } else if ((bpp == 4) && (a < (mask - 2)))
        memcpy(&vram[a], &val, 4);
    else {
        for (int i = 0; i < bpp; i++)
            vram[(addr + i) & mask] = val >> (i * 8);
    }
    mach64_3d_vram_changed(mach64, addr, bpp);
}

/* DP_DST_PIX_WIDTH is the frame buffer's pixel type, DP_SCALE_PIX_WIDTH
   that of the texture or scaler source. */
static int
mach64_3d_dst_format(const mach64_t *mach64)
{
    return mach64->dp_pix_width & 15;
}

static int
mach64_3d_src_format(const mach64_t *mach64)
{
    return (mach64->dp_pix_width >> 28) & 15;
}

static int
mach64_3d_bytes_per_pixel(int format)
{
    switch (format) {
        case 2: /* 8 bpp, CI8 as a source */
        case 7: /* RGB 332 */
        case 8: /* Y8 */
            return 1;
        case 3:  /* ARGB 1555 */
        case 4:  /* RGB 565 */
        case 15: /* ARGB 4444 */
            return 2;
        case 6:  /* ARGB 8888 */
        case 11: /* YUV 422, read in pairs */
        case 14: /* AYUV 8888 */
            return 4;
        default:
            return 0;
    }
}

/*
 * SCALE_PIX_EXPAND selects how a component narrower than 8 bits enters the
 * 24-bit pipeline: clear, zero extended; set, "dynamic range" corrected,
 * which repeats the component's bits into the low ones.
 */
static uint8_t
mach64_3d_expand_component(unsigned value, unsigned bits, int dynamic_range)
{
    unsigned result;
    unsigned remaining;

    if (!bits || (bits >= 8))
        return value;

    value &= (1u << bits) - 1;
    result = value << (8 - bits);
    if (!dynamic_range)
        return result;

    remaining = 8 - bits;
    while (remaining) {
        unsigned copy = (bits < remaining) ? bits : remaining;

        result |= (value >> (bits - copy)) << (remaining - copy);
        remaining -= copy;
    }
    return result;
}

/* mach64_3d_expand_component of every component narrower than 8 bits, by
   [dynamic range][bits][value], made by mach64_3d_init. */
static uint8_t mach64_3d_expand_table[2][8][128];

static void
mach64_3d_expand_table_init(void)
{
    for (int dynamic_range = 0; dynamic_range < 2; dynamic_range++) {
        for (unsigned bits = 1; bits < 8; bits++) {
            for (unsigned value = 0; value < (1u << bits); value++)
                mach64_3d_expand_table[dynamic_range][bits][value] = mach64_3d_expand_component(value, bits, dynamic_range);
        }
    }
}

/* The 16-bit pixel types as 0xAARRGGBB; dynamic_range is 0 or 1. */
static inline uint32_t
mach64_3d_argb1555(uint32_t raw, int dynamic_range)
{
    const uint8_t *x5 = mach64_3d_expand_table[dynamic_range][5];

    return ((raw & 0x8000) ? 0xff000000 : 0) | ((uint32_t) x5[(raw >> 10) & 31] << 16) | ((uint32_t) x5[(raw >> 5) & 31] << 8) | x5[raw & 31];
}

static inline uint32_t
mach64_3d_argb565(uint32_t raw, int dynamic_range)
{
    const uint8_t *x5 = mach64_3d_expand_table[dynamic_range][5];
    const uint8_t *x6 = mach64_3d_expand_table[dynamic_range][6];

    return 0xff000000 | ((uint32_t) x5[(raw >> 11) & 31] << 16) | ((uint32_t) x6[(raw >> 5) & 63] << 8) | x5[raw & 31];
}

static inline uint32_t
mach64_3d_argb4444(uint32_t raw, int dynamic_range)
{
    const uint8_t *x4 = mach64_3d_expand_table[dynamic_range][4];

    return ((((raw >> 12) & 15) * 17) << 24) | ((uint32_t) x4[(raw >> 8) & 15] << 16) | ((uint32_t) x4[(raw >> 4) & 15] << 8) | x4[raw & 15];
}

/*
 * YUV. APPLE_YUV_MODE makes U and V two's complement around zero instead of
 * unsigned around 128.
 */
typedef struct mach64_yuv_rgb_t {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} mach64_yuv_rgb_t;

static int
mach64_yuv_chroma(uint8_t raw, int signed_uv)
{
    return signed_uv ? (int) (int8_t) raw : ((int) raw - 128);
}

static mach64_yuv_rgb_t
mach64_yuv_centered_to_rgb(int y, int u, int v)
{
    mach64_yuv_rgb_t rgb;

    rgb.r = mach64_3d_clamp8(y + ((359 * v) >> 8));
    rgb.g = mach64_3d_clamp8(y - ((88 * u + 183 * v) >> 8));
    rgb.b = mach64_3d_clamp8(y + ((454 * u) >> 8));
    return rgb;
}

static mach64_yuv_rgb_t
mach64_yuv_to_rgb(uint8_t y, uint8_t u, uint8_t v, int signed_uv)
{
    return mach64_yuv_centered_to_rgb(y, mach64_yuv_chroma(u, signed_uv), mach64_yuv_chroma(v, signed_uv));
}

/* YUV 422 pixel pairs are Y0, U, Y1, V from the low byte up. */
static uint8_t
mach64_yuyv_y(uint32_t packed, unsigned pixel)
{
    return packed >> ((pixel & 1) ? 16 : 0);
}

static uint8_t
mach64_yuyv_u(uint32_t packed)
{
    return packed >> 8;
}

static uint8_t
mach64_yuyv_v(uint32_t packed)
{
    return packed >> 24;
}

static rgba_t
mach64_3d_yuv_rgba(int y, int u, int v, int a)
{
    mach64_yuv_rgb_t rgb = mach64_yuv_centered_to_rgb(y, u, v);
    rgba_t           c   = { rgb.r, rgb.g, rgb.b, mach64_3d_clamp8(a) };

    return c;
}

/*
 * Texture palette. CI4 texels use the CI8 path: DP_PIX_WIDTH 23:20 picks a
 * bank of 16 entries, and bit 26 or 27 whether a byte gives its low or high
 * nibble. With neither, or the undocumented both, the byte is a CI8 index.
 */
static uint8_t
mach64_3d_texture_palette_texel_index(uint32_t dp_pix_width, uint8_t texel)
{
    uint32_t ci4  = dp_pix_width & (CI4_RGB_LOW_NIBBLE | CI4_RGB_HIGH_NIBBLE);
    uint8_t  bank = (dp_pix_width >> CI4_RGB_INDEX_SHIFT) & 0x0f;

    if ((ci4 != CI4_RGB_LOW_NIBBLE) && (ci4 != CI4_RGB_HIGH_NIBBLE))
        return texel;
    return (bank << 4) | ((ci4 == CI4_RGB_HIGH_NIBBLE) ? (texel >> 4) : (texel & 0x0f));
}

/* On pre-Pro chips TEX_PALETTE takes one entry at a time, with the index in bits 31:24. */
static void
mach64_3d_texture_palette_store(uint32_t *palette, uint32_t value)
{
    palette[value >> 24] = value & 0x00ffffff;
}

/*
 * The Rage II family has no texture palette of its own: real II+DVD and PCI
 * IIC cards colour a CL8 texture from the DAC's 256 entries, and TEX_PALETTE
 * loads those only while DAC_CNTL bits 10 and 11 are both set (bit 8 does not
 * matter). Entries are 8 bits and textures read all 8 even in 6-bit DAC
 * mode, where a 6-bit DAC read shows the top 6; texture_palette keeps the
 * full 8-bit entries written via TEX_PALETTE so vgapal stays 6-bit.
 */
static void
mach64_3d_dac_palette_store(mach64_t *mach64, uint32_t value)
{
    svga_t  *svga  = &mach64->svga;
    unsigned index = value >> 24;
    uint8_t  r     = (value >> 16) & 0xff;
    uint8_t  g     = (value >> 8) & 0xff;
    uint8_t  b     = value & 0xff;

    if ((mach64->dac_cntl & 0x0c00u) != 0x0c00u)
        return;

    mach64->gt3d->texture_palette[index] = value & 0x00ffffffu;
    if (svga->ramdac_type == RAMDAC_8BIT) {
        svga->vgapal[index].r = r;
        svga->vgapal[index].g = g;
        svga->vgapal[index].b = b;
        svga->pallook[index]  = makecol32(r, g, b);
    } else {
        svga->vgapal[index].r = r >> 2;
        svga->vgapal[index].g = g >> 2;
        svga->vgapal[index].b = b >> 2;
        svga->pallook[index]  = makecol32(video_6to8[r >> 2], video_6to8[g >> 2], video_6to8[b >> 2]);
    }
    if (svga->monitor)
        svga->fullchange = svga->monitor->mon_changeframecount;
}

/* A CL8 texel's colour, 0xffRRGGBB. */
static inline uint32_t
mach64_3d_texture_palette_color(const mach64_3d_t *ctx, uint8_t index)
{
    const mach64_t *mach64 = ctx->mach64;

    if (mach64_rage2_family(mach64)) {
        const svga_t *svga = &mach64->svga;
        unsigned      r    = svga->vgapal[index].r;
        unsigned      g    = svga->vgapal[index].g;
        unsigned      b    = svga->vgapal[index].b;

        if (svga->ramdac_type != RAMDAC_8BIT) {
            uint32_t full = ctx->texture_palette[index];
            unsigned fr   = (full >> 16) & 0xff;
            unsigned fg   = (full >> 8) & 0xff;
            unsigned fb   = full & 0xff;

            r = ((r & 0x3f) == (fr >> 2)) ? fr : ((r & 0x3f) << 2);
            g = ((g & 0x3f) == (fg >> 2)) ? fg : ((g & 0x3f) << 2);
            b = ((b & 0x3f) == (fb >> 2)) ? fb : ((b & 0x3f) << 2);
        }
        return 0xff000000 | (r << 16) | (g << 8) | b;
    }
    return 0xff000000 | (ctx->texture_palette[index] & 0x00ffffff);
}

static uint16_t
mach64_3d_texture_palette_word(const mach64_3d_t *ctx, unsigned offset)
{
    return ctx->texture_palette_ram[offset] | ((uint16_t) ctx->texture_palette_ram[offset + 1] << 8);
}

static void
mach64_3d_texture_palette_cache_byte(mach64_3d_t *ctx, uint32_t addr, uint8_t value)
{
    unsigned offset = addr & 0x7ff;
    unsigned slot   = (offset & 0x3ff) >> 2;
    unsigned index  = slot >> 1;
    uint16_t packed;

    /* ATID3DR3 packs {low, low, high, high} RGB565 words in each
       8-byte group; the second 0x400-byte half reverses low and high. */
    ctx->texture_palette_ram[offset] = value;
    index += ((((slot & 1) != 0) ^ (offset >= 0x400)) ? 128 : 0);
    offset &= ~1u;
    packed = mach64_3d_texture_palette_word(ctx, offset);
    ctx->texture_palette[index] = mach64_3d_argb565(packed, 1) & 0x00ffffff;
}

/*
 * The color comparator (CLR_CMP_CNTL). CLR_CMP_FCN 1 is "always", 4 "not
 * equal" and 5 "equal"; a true compare keeps the destination, so the write
 * is inhibited. CLR_CMP_SRC 0 compares the destination, 2 the texel or the
 * scaler source; a pseudo-color source compares its index.
 */
/* On the Rage II family CLR_CMP_FCN is a full 3-bit field: 1 and 3 always
   inhibit, 4 and 6 not equal, 5 and 7 equal; 2 is never for dst/src1 and
   always for the texel/scaler source (handled by the caller). */
static inline int
mach64_3d_rage2_key_inhibits(const mach64_t *mach64, int fn, uint32_t value, uint32_t bits)
{
    int equal = !((value ^ mach64->clr_cmp_clr) & mach64->clr_cmp_mask & bits);

    return (fn == 1) || (fn == 3) || (((fn | 2) == 6) && !equal) || (((fn | 2) == 7) && equal);
}

static int
mach64_3d_color_compare_inhibits(uint32_t cntl, uint32_t key, uint32_t mask, uint32_t selected)
{
    uint32_t reference = key & mask;

    selected &= mask;
    switch (cntl & 7) {
        case 1:
            return 1;
        case 4:
            return selected != reference;
        case 5:
            return selected == reference;
        default:
            return 0;
    }
}

static int
mach64_3d_destination_compare_enabled(uint32_t cntl)
{
    unsigned fcn = cntl & 7;

    return (((cntl >> 24) & 3) == 0) && ((fcn == 1) || (fcn == 4) || (fcn == 5));
}

static int
mach64_3d_destination_compare_inhibits(uint32_t cntl, uint32_t key, uint32_t mask,
                                       uint32_t destination, uint32_t pixel_mask)
{
    if (!mach64_3d_destination_compare_enabled(cntl))
        return 0;
    return mach64_3d_color_compare_inhibits(cntl, key & pixel_mask, mask & pixel_mask, destination & pixel_mask);
}

static int
mach64_3d_texel_key_compare(uint32_t cntl, uint32_t key, uint32_t mask, uint32_t selected)
{
    if (((cntl >> 24) & 3) != 2)
        return 0;
    return mach64_3d_color_compare_inhibits(cntl, key, mask, selected);
}

static int
mach64_3d_texel_key_match(uint32_t cntl, uint32_t key, uint32_t mask, uint8_t red, uint8_t green, uint8_t blue)
{
    return mach64_3d_texel_key_compare(cntl, key, mask, (red << 16) | (green << 8) | blue);
}

static int
mach64_3d_texel_key_match_index(uint32_t cntl, uint32_t key, uint32_t mask, uint8_t index)
{
    return mach64_3d_texel_key_compare(cntl, key, mask, index);
}

/* NEAREST_TEX_VIS: only the nearest of the filtered texels can hide a
   pixel; otherwise any of them does. */
static int
mach64_3d_texel_visibility_inhibits(int nearest_only, int nearest_inhibits, int any_inhibits)
{
    return nearest_only ? nearest_inhibits : any_inhibits;
}

/*
 * With DP_MONO_SRC 0, always one, DP_FRGD_SRC picks the color entering the
 * data path. ATI's alpha-mask pass switches it from DP_BKGD_CLR to the 3D
 * data, so both are taken here; the others are left to the 3D color.
 */
static uint32_t
mach64_3d_dp_select_source(uint32_t dp_src, uint32_t bkgd_clr, uint32_t frgd_clr, uint32_t color_3d)
{
    if (((dp_src >> 16) & 3) != 0)
        return color_3d;

    switch ((dp_src >> 8) & 7) {
        case SRC_BG:
            return bkgd_clr;
        case SRC_FG:
            return frgd_clr;
        default:
            return color_3d;
    }
}

/* RED_DITHER_MAX keeps a dithered RGB 332 red below 7, leaving palette
   entries 224-255 alone. */
static unsigned
mach64_3d_rgb8_red_code(unsigned red, int dithering, int red_dither_max)
{
    red &= 7;
    if (dithering && red_dither_max && (red > 6))
        red = 6;
    return red;
}

/* TEX_BLEND_FCN 3 with alpha blending takes alpha from the mip map
   distance, for ATI's two-pass trilinear filter. */
static int
mach64_3d_uses_lod_alpha(unsigned alpha_fog, unsigned tex_blend_fcn)
{
    return ((alpha_fog & 3) == ALPHA_FOG_BLEND) && ((tex_blend_fcn & 3) == 3);
}

static rgba_t
mach64_3d_yuv_to_rgba(mach64_3d_t *ctx, int y, int u, int v, int a)
{
    int              signed_uv = !!(ctx->regs[SCALE_3D_CNTL >> 2] & APPLE_YUV_MODE);
    mach64_yuv_rgb_t rgb       = mach64_yuv_to_rgb(y, u, v, signed_uv);
    rgba_t           c         = { rgb.r, rgb.g, rgb.b, mach64_3d_clamp8(a) };

    return c;
}

/* Unpacks a pixel to 8 bits a component, as 0xAARRGGBB. A destination pixel
   is always range corrected, a texel or scaler source one per
   SCALE_PIX_EXPAND. */
static uint32_t
mach64_3d_unpack_argb(mach64_3d_t *ctx, int format, uint32_t raw, int source)
{
    int      dynamic = !source || (ctx->regs[SCALE_3D_CNTL >> 2] & SCALE_PIX_EXPAND);
    uint32_t p;

    switch (format) {
        case 2:
            if (source)
                return mach64_3d_texture_palette_color(ctx, mach64_3d_texture_palette_texel_index(ctx->mach64->dp_pix_width, raw));
            p = ctx->mach64->svga.pallook[raw & 0xff];
            return 0xff000000 | ((uint32_t) getcolr(p) << 16) | ((uint32_t) getcolg(p) << 8) | (uint32_t) getcolb(p);
        case 3:
            return mach64_3d_argb1555(raw, dynamic);
        case 4:
            return mach64_3d_argb565(raw, dynamic);
        case 6:
            return raw;
        case 7:
            return 0xff000000 | ((uint32_t) mach64_3d_expand_table[dynamic][3][(raw >> 5) & 7] << 16) |
                   ((uint32_t) mach64_3d_expand_table[dynamic][3][(raw >> 2) & 7] << 8) | mach64_3d_expand_table[dynamic][2][raw & 3];
        case 8:
        case 9: /* RGB8 intensity, like Y8 on reads (XL RRG 5-45). */
            return 0xff000000 | ((raw & 0xff) * 0x010101);
        case 14:
            return mach64_3d_rgba_argb(mach64_3d_yuv_to_rgba(ctx, (raw >> 16) & 0xff, (raw >> 8) & 0xff, raw & 0xff, (raw >> 24) & 0xff));
        case 15:
            return mach64_3d_argb4444(raw, dynamic);
        default:
            return 0xff000000;
    }
}

static rgba_t
mach64_3d_unpack(mach64_3d_t *ctx, int format, uint32_t raw, int source)
{
    return mach64_3d_argb_rgba(mach64_3d_unpack_argb(ctx, format, raw, source));
}

/*
 * The reduction of the 24-bit pipeline to the frame buffer's pixel type,
 * SCALE_3D_CNTL 4:1: DITHER_EN dithers, by X error diffusion or, with
 * SCALE_DITHER, a fixed two-dimensional table; DITHER_INIT clears the error
 * at each scan line; ROUND_EN rounds when not dithering.
 *
 * Two tables exist for SCALE_DITHER, one function each. The ordered
 * (4x4 Bayer) table is the stand-in used for every chip and format that has no
 * measurement. The Rage Pro 555 and 565 tables are used only on a Rage Pro
 * writing a 16 bpp surface, the cases measured on a real card.
 */
static const uint8_t mach64_3d_bayer4[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };

/* What the Bayer table adds before the low bits are dropped, by [bits
   dropped][Y and X in the cell], made by mach64_3d_dither_table_init. */
static uint8_t mach64_3d_dither_add[8][16];

static uint16_t mach64_rp_dither_r5_565[16][256];
static uint16_t mach64_rp_dither_g6_565[16][256];
static uint8_t  mach64_rp_dither_b5[16][256];
static uint16_t mach64_rp_dither_r5_555[16][256];
static uint16_t mach64_rp_dither_g5_555[16][256];

static void
mach64_dither_rp_luts_init(void)
{
    for (int rank = 0; rank < 16; rank++) {
        for (int v = 0; v < 256; v++) {
            int m5 = 2 * v - (v >> 4) + (v >> 7);
            int q5 = (m5 + rank) >> 4;
            int mg5 = m5 - ((v >> 3) & ~(v >> 6) & 1);
            int qg5 = (mg5 + rank) >> 4;
            int m6 = 4 * v - (v >> 4) + (v >> 6);
            int q6 = (m6 + rank) >> 4;

            if (q5 > 31)
                q5 = 31;
            if (qg5 > 31)
                qg5 = 31;
            if (q6 > 63)
                q6 = 63;

            mach64_rp_dither_r5_565[rank][v] = (uint16_t) (q5 << 11);
            mach64_rp_dither_g6_565[rank][v] = (uint16_t) (q6 << 5);
            mach64_rp_dither_b5[rank][v]     = (uint8_t) q5;
            mach64_rp_dither_r5_555[rank][v] = (uint16_t) (q5 << 10);
            mach64_rp_dither_g5_555[rank][v] = (uint16_t) (qg5 << 5);
        }
    }
}

static void
mach64_3d_dither_table_init(void)
{
    for (int drop = 0; drop < 8; drop++) {
        int span = (1 << drop) - 1;

        for (int i = 0; i < 16; i++)
            mach64_3d_dither_add[drop][i] = (mach64_3d_bayer4[i] * span + 7) / 15;
    }
    mach64_dither_rp_luts_init();
}

static inline int
mach64_3d_quantize_bayer(int v, int bits, int x, int y)
{
    int drop = 8 - bits;
    int max  = (1 << bits) - 1;
    int q    = (mach64_3d_clamp8(v) + mach64_3d_dither_add[drop][((y & 3) << 2) | (x & 3)]) >> drop;

    return (q > max) ? max : q;
}

/*
 * The Rage Pro 555 table. It is 4 pixels wide and 8 rows tall, indexed
 * by the absolute screen X and Y, and holds a rank 0..15 per pixel. A real
 * Rage Pro (ATI driver 5.30, 3DCIF 4.11.1.2692, 555 surface) reduces an
 * 8-bit component v to min(31, (M(v) + rank) >> 4): M is v scaled to the
 * output range in 4 fractional bits, and the rank is added in the last of
 * them. M is not the exact quotient v * 31 * 16 / 255 but a shift-and-add
 * form of it:
 *   red, blue  M = 2 v - (v >> 4) + (v >> 7)
 *   green      the same, less 1 where bit 3 of v is set and bit 6 is clear.
 * Dithering off, the component is truncated, v >> 3.
 */
static const uint8_t mach64_3d_dither_rank[8][4] = {
    { 15, 7, 13, 5 }, { 3, 11, 1, 9 }, { 12, 4, 14, 6 }, { 0, 8, 2, 10 },
    { 13, 5, 15, 7 }, { 1, 9, 3, 11 }, { 14, 6, 12, 4 }, { 2, 10, 0, 8 }
};

static inline int
mach64_3d_quantize_ragepro555(int v, int channel, int x, int y)
{
    int m;
    int q;

    v = mach64_3d_clamp8(v);
    m = 2 * v - (v >> 4) + (v >> 7);
    if (channel == 1)
        m -= (v >> 3) & ~(v >> 6) & 1;
    q = (m + mach64_3d_dither_rank[y & 7][x & 3]) >> 4;
    return (q > 31) ? 31 : q;
}

/*
 * The Rage Pro 565 table. Red and blue are the 555 table unchanged. Green has six
 * bits: the same rank is added to v scaled to 0..63 in 4 fractional bits,
 *   M = 4 v - (v >> 4) + (v >> 6)
 * with no further correction, and the sum is shifted down by 4 and capped at
 * 63. Read off the same real-card captures as the 555 table, drawing into a
 * surface the driver was told is 565 (green: the count of pixels at the upper
 * of two adjacent levels is M mod 16).
 */
static inline int
mach64_3d_quantize_ragepro565_green(int v, int x, int y)
{
    int m;
    int q;

    v = mach64_3d_clamp8(v);
    m = 4 * v - (v >> 4) + (v >> 6);
    q = (m + mach64_3d_dither_rank[y & 7][x & 3]) >> 4;
    return (q > 63) ? 63 : q;
}

static inline int
mach64_3d_quantize_round(int v, int bits)
{
    int drop = 8 - bits;
    int max  = (1 << bits) - 1;
    int q    = (mach64_3d_clamp8(v) + (1 << (drop - 1))) >> drop;

    return (q > max) ? max : q;
}

/* The quantization error carries into the next pixel in X. */
static inline int
mach64_3d_quantize_diffuse(int v, int bits, int *err)
{
    int max = (1 << bits) - 1;
    int a   = mach64_3d_clamp8(v + *err);
    int q   = a >> (8 - bits);

    if (q > max)
        q = max;
    *err = a - (q * 255 + max / 2) / max;
    return q;
}

/*
 * The Rage II family's "error diffusion" (DITHER_EN without SCALE_DITHER, the
 * Mac OS driver's usual mode), as real II+DVD and PCI IIC cards do it at 555
 * and 565: the same M(v) as the ordered table's, with the rank replaced by a
 * carry accumulator, s = M + e, q = min(top, s >> 4), e = s & 15. On real
 * hardware the carry never restarts by itself (only DITHER_INIT restarts it
 * per span, every walked pixel adds to it whether drawn or not, ordered mode
 * leaves the cell rank, and dither off advances by the unadjusted low bits).
 * 86Box intentionally keeps the carry per span (within 1 step) so rows can
 * still be shared across threads and scissored pixels stay skipped.
 */
static inline int
mach64_3d_quantize_rage2_diffuse(int v, int bits, int channel, int *carry)
{
    int max = (1 << bits) - 1;
    int m;
    int s;
    int q;

    v = mach64_3d_clamp8(v);
    if (bits == 6)
        m = 4 * v - (v >> 4) + (v >> 6);
    else {
        m = 2 * v - (v >> 4) + (v >> 7);
        if (channel == 1)
            m -= (v >> 3) & ~(v >> 6) & 1;
    }
    s      = m + *carry;
    q      = s >> 4;
    *carry = s & 15;
    return (q > max) ? max : q;
}

/* measured: the Rage Pro tables apply (a 15/16 bpp surface of a chip they
   were measured on); rage2: so do the Rage II family's diffusion rules. */
static inline int
mach64_3d_quantize(mach64_3d_dither_t *dither, uint32_t cntl, int measured, int rage2, int v, int bits, int channel, int x, int y)
{
    if (cntl & DITHER_EN) {
        if (cntl & SCALE_DITHER) {
            if (!measured)
                return mach64_3d_quantize_bayer(v, bits, x, y);
            return (bits == 6) ? mach64_3d_quantize_ragepro565_green(v, x, y) : mach64_3d_quantize_ragepro555(v, channel, x, y);
        }
        if (rage2)
            return mach64_3d_quantize_rage2_diffuse(v, bits, channel, &dither->err[channel]);
        return mach64_3d_quantize_diffuse(v, bits, &dither->err[channel]);
    }
    if (cntl & ROUND_EN)
        return mach64_3d_quantize_round(v, bits);
    return v >> (8 - bits);
}

static inline uint32_t
mach64_3d_pack(mach64_3d_t *ctx, mach64_3d_dither_t *dither, int format, rgba_t c, int x, int y)
{
    uint32_t cntl = ctx->regs[SCALE_3D_CNTL >> 2];
    int      measured = (ctx->mach64->ragepro || (ctx->mach64->type == MACH64_GTB)) && ((format == 3) || (format == 4));
    int      rage2 = measured && mach64_rage2_family(ctx->mach64);
#ifndef MACH64_RAGEPRO_ERROR_DIFFUSION
    int      track_diffusion = !ctx->mach64->ragepro;
#else
    const int track_diffusion = 1;
#endif
    int      r;
    int      g;
    int      b;

    c.r = mach64_3d_clamp8(c.r);
    c.g = mach64_3d_clamp8(c.g);
    c.b = mach64_3d_clamp8(c.b);
    c.a = mach64_3d_clamp8(c.a);

    if (rage2) {
        /* The Rage II family's diffusion keeps its carry per span: the draw
           clears it at each span's first pixel, nothing else does. */
    } else if (!track_diffusion) {
        /* Keep ordered dithering and the normal ROUND_EN quantization. */
        if (!(cntl & SCALE_DITHER))
            cntl &= ~DITHER_EN;
    } else if (!(cntl & DITHER_EN))
        dither->valid = 0;
    else if (!(cntl & SCALE_DITHER)) {
        if (!dither->valid) {
            dither->valid  = 1;
            dither->y      = y;
            dither->err[0] = dither->err[1] = dither->err[2] = 0;
        } else if (y != dither->y) {
            if (cntl & DITHER_INIT)
                dither->err[0] = dither->err[1] = dither->err[2] = 0;
            dither->y = y;
        }
    }

    switch (format) {
        case 3:
            r = mach64_3d_quantize(dither, cntl, measured, rage2, c.r, 5, 0, x, y);
            g = mach64_3d_quantize(dither, cntl, measured, rage2, c.g, 5, 1, x, y);
            b = mach64_3d_quantize(dither, cntl, measured, rage2, c.b, 5, 2, x, y);
            return ((c.a >= 128) ? 0x8000 : 0) | (r << 10) | (g << 5) | b;
        case 4:
            r = mach64_3d_quantize(dither, cntl, measured, rage2, c.r, 5, 0, x, y);
            g = mach64_3d_quantize(dither, cntl, measured, rage2, c.g, 6, 1, x, y);
            b = mach64_3d_quantize(dither, cntl, measured, rage2, c.b, 5, 2, x, y);
            return (r << 11) | (g << 5) | b;
        case 6:
            return ((uint32_t) c.a << 24) | (c.r << 16) | (c.g << 8) | c.b;
        case 7:
            r = mach64_3d_quantize(dither, cntl, measured, rage2, c.r, 3, 0, x, y);
            g = mach64_3d_quantize(dither, cntl, measured, rage2, c.g, 3, 1, x, y);
            b = mach64_3d_quantize(dither, cntl, measured, rage2, c.b, 2, 2, x, y);
            r = mach64_3d_rgb8_red_code(r, !!(cntl & DITHER_EN), !!(cntl & RED_DITHER_MAX));
            return (r << 5) | (g << 2) | b;
        case 8:
            return (c.r * 77 + c.g * 150 + c.b * 29) >> 8;
        case 9: /* RGB8 intensity writes use the green channel. */
            return c.g;
        case 5: /* Packed BGR24, scaler destination only. */
            return (c.r << 16) | (c.g << 8) | c.b;
        case 15:
            r = mach64_3d_quantize(dither, cntl, measured, rage2, c.r, 4, 0, x, y);
            g = mach64_3d_quantize(dither, cntl, measured, rage2, c.g, 4, 1, x, y);
            b = mach64_3d_quantize(dither, cntl, measured, rage2, c.b, 4, 2, x, y);
            return ((c.a >> 4) << 12) | (r << 8) | (g << 4) | b;
        default:
            return 0;
    }
}

static rgba_t
mach64_3d_read_dst(mach64_3d_t *ctx, uint32_t addr, int format)
{
    int    bpp   = mach64_3d_bytes_per_pixel(format);
    rgba_t black = { 0, 0, 0, 255 };

    if (!bpp)
        return black;
    return mach64_3d_unpack(ctx, format, mach64_3d_vram_read(ctx->mach64, addr, bpp), 0);
}

/* WRITE_MASK picks the bits written; the whole pixel needs no read. */
static inline void
mach64_3d_write_dst_raw(mach64_3d_t *ctx, uint32_t addr, int format, uint32_t raw)
{
    mach64_t *mach64     = ctx->mach64;
    int       bpp        = mach64_3d_bytes_per_pixel(format);
    uint32_t  pixel_mask = (bpp == 4) ? 0xffffffff : ((1u << (bpp * 8)) - 1);
    uint32_t  write_mask = mach64->write_mask & pixel_mask;

    if (!bpp)
        return;
    if (write_mask != pixel_mask)
        raw = (mach64_3d_vram_read(mach64, addr, bpp) & ~write_mask) | (raw & write_mask);
    mach64_3d_vram_write(mach64, addr, raw, bpp);
}

/* The pixel at x, y of the destination, which dithering goes by. */
static inline void
mach64_3d_write_dst(mach64_3d_t *ctx, mach64_3d_dither_t *dither, uint32_t addr, int format, rgba_t c, int x, int y)
{
    mach64_t *mach64 = ctx->mach64;
    uint32_t  cntl   = ctx->regs[SCALE_3D_CNTL >> 2];
    uint32_t  raw;

    if (format == 2) {
        raw = ((mach64_3d_clamp8(c.r) >> 5) << 5) | ((mach64_3d_clamp8(c.g) >> 5) << 2) | (mach64_3d_clamp8(c.b) >> 6);
        mach64_3d_vram_write(mach64, addr, raw, 1);
        return;
    }

    /*
     * The Rage II family writes alpha 0 with every 3D pixel: the ARGB1555 bit
     * and the ARGB8888 byte are clear whatever the iterator, the texel, the
     * blend or the destination held (a real II+DVD, 2D fills keeping theirs).
     * Alpha is only a blend factor and, with TEX_AMASK_AEN, a pixel mask.
     */
    if (mach64_rage2_family(mach64))
        c.a = 0;

    raw = mach64_3d_pack(ctx, dither, format, c, x, y);

    /*
     * A blended 15/16-bpp pixel through the dither table: a component equal
     * to the destination's keeps the destination's bits. The table would
     * otherwise raise an already quantized component even where the blend
     * added nothing, as with a black additive texel. Neither a Rage Pro nor a
     * Rage II+ does: each dithers the blended value like any other, in either
     * dither mode, which can land a level off the stored one (a real II+DVD
     * expands the destination by bit replication, blends and quantizes).
     */
    if (!mach64->ragepro && !mach64_rage2_family(mach64) && ((format == 3) || (format == 4)) &&
        (((cntl >> ALPHA_FOG_SHIFT) & 3) == ALPHA_FOG_BLEND) &&
        ((cntl & (DITHER_EN | SCALE_DITHER)) == (DITHER_EN | SCALE_DITHER))) {
        uint32_t old  = mach64_3d_vram_read16(mach64, addr);
        rgba_t   dst  = mach64_3d_unpack(ctx, format, old, 0);
        uint32_t keep = 0;

        if (c.r == dst.r)
            keep |= (format == 3) ? 0x7c00 : 0xf800;
        if (c.g == dst.g)
            keep |= (format == 3) ? 0x03e0 : 0x07e0;
        if (c.b == dst.b)
            keep |= 0x001f;
        raw = (raw & ~keep) | (old & keep);
    }
    mach64_3d_write_dst_raw(ctx, addr, format, raw);
}

/* Exact (x / 255) for all 0 <= x <= 65025 (255 * 255). */
static inline int
mach64_3d_div255(int x)
{
    return (x + 1 + (x >> 8)) >> 8;
}

/* Alpha and fog weights run from 0 to 255 inclusive. */
static inline rgba_t
mach64_3d_lerp(rgba_t a, rgba_t b, int t)
{
    rgba_t r;
    int    it;

    t   = mach64_3d_clamp8(t);
    it  = 255 - t;
    r.r = mach64_3d_div255(a.r * it + b.r * t + 127);
    r.g = mach64_3d_div255(a.g * it + b.g * t + 127);
    r.b = mach64_3d_div255(a.b * it + b.b * t + 127);
    r.a = mach64_3d_div255(a.a * it + b.a * t + 127);
    return r;
}

/*
 * A texture coordinate's fraction is binary: 128 is one half, and 255 is
 * 255/256 of the way to the next texel, not the next texel. Each component
 * is (a * (256 - fraction) + b * fraction + 128) >> 8, worked out for two at
 * a time in 16-bit lanes, which the largest sum, 65408, cannot overflow.
 */
static inline uint32_t
mach64_3d_lerp_texel(uint32_t a, uint32_t b, unsigned fraction)
{
    uint32_t rb = ((a & 0x00ff00ff) * (256 - fraction) + (b & 0x00ff00ff) * fraction + 0x00800080) >> 8;
    uint32_t ag = (((a >> 8) & 0x00ff00ff) * (256 - fraction) + ((b >> 8) & 0x00ff00ff) * fraction + 0x00800080) >> 8;

    return (rb & 0x00ff00ff) | ((ag & 0x00ff00ff) << 8);
}

static int
mach64_3d_component(rgba_t c, int channel)
{
    switch (channel) {
        case 0:
            return c.r;
        case 1:
            return c.g;
        case 2:
            return c.b;
        default:
            return c.a;
    }
}

/* ALPHA_BLEND_SRC and _DST: zero, one, the other side's color, one minus
   it, source alpha and one minus source alpha. */
static int
mach64_3d_blend_factor(int code, rgba_t src, rgba_t dst, int channel, int is_source)
{
    int other = mach64_3d_component(is_source ? dst : src, channel);

    switch (code) {
        case 0:
            return 0;
        case 1:
            return 255;
        case 2:
            return other;
        case 3:
            return 255 - other;
        case 4:
            return src.a;
        case 5:
            return 255 - src.a;
        default:
            return 255;
    }
}

/*
 * The Rage II family's blend, as real II+DVD and PCI IIC cards compute it:
 * each side's color scaled by its factor on its own, T(x, f), the two added
 * and saturated. With F = f + 1, T(x, f) = ((x (F >> 4) >> 3) +
 * (x (F & 15) >> 7)) >> 1, matching all 65,536 measured entries. The factors
 * (ALPHA_BLEND_SRC/_DST) are 0, 255, the other side's color, 255 less it,
 * the source alpha, 255 less it, and codes 6 and 7 are bitwise: alpha OR the
 * other color, 255 less (alpha AND it) -- except on the Rage IIC, where
 * source codes 6 and 7 act as 4 and 5 (destination 6 and 7 remain bitwise).
 * No destination alpha is read.
 */
static inline int
mach64_3d_rage2_product(int x, int f)
{
    int big = f + 1;

    return (((x * (big >> 4)) >> 3) + ((x * (big & 15)) >> 7)) >> 1;
}

static inline int
mach64_3d_rage2_blend_factor(int code, int alpha, int other, int is_source, int rage2c)
{
    if (rage2c && is_source && (code >= 6))
        code -= 2;
    switch (code) {
        case 0:
            return 0;
        case 1:
            return 255;
        case 2:
            return other;
        case 3:
            return 255 - other;
        case 4:
            return alpha;
        case 5:
            return 255 - alpha;
        case 6:
            return alpha | other;
        default:
            return 255 - (alpha & other);
    }
}

/* dst is the destination's color, or the fog color for fog. */
static rgba_t
mach64_3d_rage2_blend(uint32_t cntl, rgba_t src, rgba_t dst, int rage2c)
{
    int    src_code = (cntl >> ALPHA_BLEND_SRC) & 7;
    int    dst_code = (cntl >> ALPHA_BLEND_DST) & 7;
    int    alpha    = mach64_3d_clamp8(src.a);
    int    out[4];
    rgba_t o;

    for (int ch = 0; ch < 4; ch++) {
        int s = mach64_3d_clamp8(mach64_3d_component(src, ch));
        int d = mach64_3d_clamp8(mach64_3d_component(dst, ch));
        int v = mach64_3d_rage2_product(s, mach64_3d_rage2_blend_factor(src_code, alpha, d, 1, rage2c)) +
                mach64_3d_rage2_product(d, mach64_3d_rage2_blend_factor(dst_code, alpha, s, 0, rage2c));

        out[ch] = (v > 255) ? 255 : v;
    }
    o.r = out[0];
    o.g = out[1];
    o.b = out[2];
    o.a = out[3];
    return o;
}

static rgba_t
mach64_3d_blend(uint32_t cntl, rgba_t src, rgba_t dst)
{
    int    src_code = (cntl >> ALPHA_BLEND_SRC) & 7;
    int    dst_code = (cntl >> ALPHA_BLEND_DST) & 7;
    int    out[4];
    rgba_t o;

    for (int ch = 0; ch < 4; ch++)
        out[ch] = mach64_3d_clamp8((mach64_3d_component(src, ch) * mach64_3d_blend_factor(src_code, src, dst, ch, 1) +
                                    mach64_3d_component(dst, ch) * mach64_3d_blend_factor(dst_code, src, dst, ch, 0) + 127) / 255);
    o.r = out[0];
    o.g = out[1];
    o.b = out[2];
    o.a = out[3];
    return o;
}

/* Z_TEST: never, <, <=, ==, >=, >, != and always. */
static inline int
mach64_3d_z_test(uint16_t src, uint16_t dst, int test)
{
    switch (test & 7) {
        case 0:
            return 0;
        case 1:
            return src < dst;
        case 2:
            return src <= dst;
        case 3:
            return src == dst;
        case 4:
            return src >= dst;
        case 5:
            return src > dst;
        case 6:
            return src != dst;
        default:
            return 1;
    }
}

/* TEX_LIGHT_FCN: 0 replaces with the texel, 1 modulates by the shading,
   2 blends towards the texel by its alpha. COLOR_OVERRIDE keeps the shading
   with the texel's alpha. */
static inline rgba_t
mach64_3d_texture_light(uint32_t cntl, rgba_t texel, rgba_t shade)
{
    if (cntl & COLOR_OVERRIDE) {
        int a = texel.a;

        texel   = shade;
        texel.a = a;
        return texel;
    }

    switch ((cntl >> TEX_LIGHT_FCN) & 3) {
        case 1:
            texel.r = texel.r * shade.r / 255;
            texel.g = texel.g * shade.g / 255;
            texel.b = texel.b * shade.b / 255;
            break;
        case 2:
            {
                rgba_t lit = mach64_3d_lerp(shade, texel, texel.a);

                lit.a = shade.a;
                texel = lit;
                break;
            }
        default:
            break;
    }
    return texel;
}

/*
 * The texel's alpha. Without TEX_MAP_AEN it is the interpolated alpha.
 * TEX_AMASK_AEN makes the texel's low alpha bit a mask: with TEX_AMASK_MODE
 * clear a 0 drops the pixel, set a 1 makes it opaque. Returns 0 to drop.
 */
static inline int
mach64_3d_texture_alpha(uint32_t cntl, rgba_t *texel, int alpha)
{
    if (mach64_3d_uses_lod_alpha((cntl >> ALPHA_FOG_SHIFT) & 3, (cntl >> TEX_BLEND_FCN) & 3))
        return 1;
    if (!(cntl & TEX_MAP_AEN)) {
        texel->a = alpha;
        return 1;
    }
    if (cntl & TEX_AMASK_AEN) {
        int mask = texel->a & 1;

        if (!(cntl & TEX_AMASK_MODE)) {
            if (!mask)
                return 0;
            texel->a = alpha;
        } else
            texel->a = mask ? 255 : alpha;
    }
    return 1;
}

/*
 * Mip maps. ATI's drivers repeat the smallest map's offset in the TEX_n_OFF
 * of every smaller level, so the chain of distinct offsets down from the
 * largest map ends at the smallest one there is; a level past it would read
 * that map with a smaller pitch.
 */
static int
mach64_3d_mip_lowest_populated_level(const uint32_t offsets[11], int largest_level)
{
    int level;

    if (largest_level < 0)
        largest_level = 0;
    if (largest_level > 10)
        largest_level = 10;

    level = largest_level;
    while ((level > 0) && (offsets[level - 1] != offsets[level]))
        level--;
    return level;
}

typedef struct mach64_3d_mip_lod_t {
    int minifying;
    int floor_lod;
    int nearest_lod;
    int fraction;
} mach64_3d_mip_lod_t;

static uint64_t
mach64_3d_abs64(int64_t value)
{
    return (value < 0) ? (uint64_t) -value : (uint64_t) value;
}

/*
 * The level comes from the S/T derivatives: coord_shift is the shift that
 * gives a texel of the largest map. fraction is the place between the two
 * levels on either side, and nearest_lod changes at the square root of two
 * between them, 106/256 of the way. max_lod counts the levels there are
 * below the largest map, which with a repeated offset is fewer than its
 * size suggests.
 */
static mach64_3d_mip_lod_t
mach64_3d_mip_lod(int64_t dsdx, int64_t dtdx, int64_t dsdy, int64_t dtdy, int coord_shift, int max_lod)
{
    mach64_3d_mip_lod_t result = { 0, 0, 0, 0 };
    uint64_t            rho    = mach64_3d_abs64(dsdx);
    uint64_t            scale;

    if (mach64_3d_abs64(dtdx) > rho)
        rho = mach64_3d_abs64(dtdx);
    if (mach64_3d_abs64(dsdy) > rho)
        rho = mach64_3d_abs64(dsdy);
    if (mach64_3d_abs64(dtdy) > rho)
        rho = mach64_3d_abs64(dtdy);

    if (coord_shift < 0)
        coord_shift = 0;
    if (coord_shift > 62)
        coord_shift = 62;
    if (max_lod < 0)
        max_lod = 0;

    scale = UINT64_C(1) << coord_shift;
    if (rho <= scale)
        return result;

    result.minifying = 1;
    while ((result.floor_lod < max_lod) && (scale <= (UINT64_MAX / 2)) && (rho >= (scale * 2))) {
        scale *= 2;
        result.floor_lod++;
    }

    if ((result.floor_lod < max_lod) && (rho > scale)) {
        result.fraction = ((rho - scale) * 255 + scale / 2) / scale;
        if (result.fraction > 255)
            result.fraction = 255;
    }

    result.nearest_lod = result.floor_lod;
    if ((result.fraction >= 106) && (result.nearest_lod < max_lod))
        result.nearest_lod++;
    return result;
}

/*
 * The Rage II family's level, as a real II+DVD picks it from rho, the
 * largest of the four steps (S and T out of the pixel along the span, S and
 * T down the rows), in coordinate units, coord_shift giving a texel of the
 * largest map:
 *  - it minifies from a step of exactly one texel on (0.998 still filters as
 *    magnified, 1.0 doesn't);
 *  - nearest_lod, for TEX_BLEND_FCN 0 and 2, is the largest level L with
 *    rho >= 9/8 x 2^(L - 1) texels (level 1 from 1.125, 2 from 2.25, 3 from
 *    4.5), not at the square root of two;
 *  - floor_lod is floor(log2 rho), for FCN 1 and 3, and fraction their
 *    weight of level floor_lod + 1 out of 256 by the eighth k of the octave
 *    rho is in: 32 k - 16, or 0 in the first eighth.
 */
static mach64_3d_mip_lod_t
mach64_3d_mip_lod_rage2(int64_t dsdx, int64_t dtdx, int64_t dsdy, int64_t dtdy, int coord_shift, int max_lod)
{
    mach64_3d_mip_lod_t result = { 0, 0, 0, 0 };
    uint64_t            rho    = mach64_3d_abs64(dsdx);
    uint64_t            texel;
    uint64_t            scale;
    int                 k;

    if (mach64_3d_abs64(dtdx) > rho)
        rho = mach64_3d_abs64(dtdx);
    if (mach64_3d_abs64(dsdy) > rho)
        rho = mach64_3d_abs64(dsdy);
    if (mach64_3d_abs64(dtdy) > rho)
        rho = mach64_3d_abs64(dtdy);
    if (coord_shift < 0)
        coord_shift = 0;
    if (coord_shift > 32)
        coord_shift = 32;
    if (max_lod < 0)
        max_lod = 0;
    if (rho > (UINT64_C(1) << 40))
        rho = UINT64_C(1) << 40;

    texel = UINT64_C(1) << coord_shift;
    if (rho < texel)
        return result;
    result.minifying = 1;

    scale = texel;
    while ((result.floor_lod < max_lod) && (rho >= (scale * 2))) {
        scale *= 2;
        result.floor_lod++;
    }
    if (result.floor_lod < max_lod) {
        k = (int) (((rho - scale) * 8) / scale);
        if (k > 7)
            k = 7;
        result.fraction = k ? (32 * k - 16) : 0;
    }

    while ((result.nearest_lod < max_lod) && ((rho * 8) >= (9 * (texel << result.nearest_lod))))
        result.nearest_lod++;
    return result;
}

typedef enum mach64_3d_texture_filter_t {
    MACH64_3D_TEXTURE_FILTER_NONE = 0,
    MACH64_3D_TEXTURE_FILTER_NEAREST,
    MACH64_3D_TEXTURE_FILTER_BILINEAR
} mach64_3d_texture_filter_t;

/*
 * BILINEAR_TEX_EN filters a magnified texture, TEX_BLEND_FCN a minified one.
 * TEX_BLEND_FCN 2 or 3 without BILINEAR_TEX_EN draws nothing while
 * magnifying, for ATI's multipass filters, rather than falling back to the
 * nearest texel.
 */
static mach64_3d_texture_filter_t
mach64_3d_texture_filter(int minifying, unsigned tex_blend_fcn, int bilinear_tex_en)
{
    tex_blend_fcn &= 3;

    if (!minifying) {
        if (!bilinear_tex_en && ((tex_blend_fcn == 2) || (tex_blend_fcn == 3)))
            return MACH64_3D_TEXTURE_FILTER_NONE;
        return bilinear_tex_en ? MACH64_3D_TEXTURE_FILTER_BILINEAR : MACH64_3D_TEXTURE_FILTER_NEAREST;
    }
    return ((tex_blend_fcn == 2) || (tex_blend_fcn == 3)) ? MACH64_3D_TEXTURE_FILTER_BILINEAR : MACH64_3D_TEXTURE_FILTER_NEAREST;
}

/* Rounding shared by the Rage II family's bilinear filter (n = 8), mip level
   blend (n = 16) and front-end scaler filter (n = 16). */
static inline int
mach64_3d_rage2_between(int p, int q, int f, int n)
{
    int shift = (n == 8) ? 2 : 3;

    return (((p * (n - f)) >> shift) + ((q * f) >> shift) + 1) >> 1;
}

/* The Rage II family's 4-bit row-pitch exponent decoder: exact for 0..10,
   and past a non-square map's short side (15, 14, ...) produces multiple OR'd
   shift lines whose lowest set bit masks the coordinate. */
static inline int
mach64_3d_rage2_shifts(int e)
{
    int b3    = (e >> 3) & 1;
    int b2    = (e >> 2) & 1;
    int b1    = (e >> 1) & 1;
    int b0    = e & 1;
    int lines = 0;

    if (!b3 || b2)
        lines |= 1 << (e & 7);
    if (b3 && !b1 && !b0)
        lines |= 1 << 8;
    if (b3 && b0)
        lines |= 1 << 9;
    if (b3 && b1)
        lines |= 1 << 10;
    return lines;
}

/*
 * A texture map: the largest, or the one a level selects. SCALE_PIX_EXPAND
 * and the texel color key hold through a draw, so they are taken with the
 * map: CLR_CMP_FCN when CLR_CMP_SRC is the texel, else 0, and the masked key.
 */
typedef struct mach64_3d_texture_t {
    int      format;
    int      dynamic_range;
    int      bpp;
    int      pitch_log2;
    int      size_log2;
    int      height_log2;
    int      max_lod;
    int      width;
    int      width_mask;
    int      height_mask;
    int      pitch_lines; /* non-zero on Rage II past a non-square map's short side */
    int      coord_shift;
    int      rage2; /* the Rage II family's filter and mask */
    uint32_t base;
    unsigned key_fcn;
    uint32_t key;
    uint32_t key_mask;
} mach64_3d_texture_t;

/* A texel, or the texels of a filter blended, as 0xAARRGGBB. */
typedef struct mach64_3d_texel_t {
    uint32_t argb;
    int      nearest_inhibits;
    int      any_inhibits;
    unsigned point_alpha; /* the alpha of the texel holding the coordinate */
} mach64_3d_texel_t;

/*
 * S and T are normalized: the whole map spans 1024 coordinate units, whatever
 * its size. START's 10.11 field sits in bits 25:5, a 16-bit fraction as
 * stored, so a texel of a map of 2^size_log2 is 1 << (26 - size_log2). The
 * Windows 95 HAL's cube program START 0 and 04000000h at the edges of a
 * 256x256 map (TEX_SIZE_PITCH 888h).
 */
static void
mach64_3d_texture_select(mach64_3d_t *ctx, mach64_3d_texture_t *map, int pitch_log2, int size_log2, int height_log2)
{
    map->pitch_log2  = pitch_log2;
    map->size_log2   = size_log2;
    map->height_log2 = height_log2;
    map->pitch_lines = 0;
    map->width       = 1 << pitch_log2;
    map->width_mask  = map->width - 1;
    map->height_mask = (1 << height_log2) - 1;
    map->coord_shift = 26 - size_log2;
    map->base        = ctx->regs[(TEX_0_OFF + (size_log2 << 2)) >> 2];
}

static void
mach64_3d_texture_rage2_select(mach64_3d_t *ctx, mach64_3d_texture_t *map, int pitch_exp, int size_log2, int height_exp)
{
    int a = mach64_3d_rage2_shifts(pitch_exp & 15);
    int d = mach64_3d_rage2_shifts(height_exp & 15);

    if (size_log2 < 0)
        size_log2 = 0;
    if (size_log2 > 10)
        size_log2 = 10;
    map->pitch_log2  = pitch_exp;
    map->size_log2   = size_log2;
    map->height_log2 = height_exp;
    map->width_mask  = (a & -a) - 1;
    map->height_mask = (d & -d) - 1;
    map->pitch_lines = (a & (a - 1)) ? a : 0;
    map->width       = a;
    map->coord_shift = 26 - size_log2;
    map->base        = ctx->regs[(TEX_0_OFF + (size_log2 << 2)) >> 2];
}

/* TEX_SIZE_PITCH holds through a draw: the largest map is set up once. */
static void
mach64_3d_texture_init(mach64_3d_t *ctx, int format, mach64_3d_texture_t *map)
{
    mach64_t *mach64         = ctx->mach64;
    uint32_t  tex_size_pitch = ctx->regs[TEX_SIZE_PITCH >> 2];
    int       pitch_log2     = tex_size_pitch & 15;
    int       size_log2      = (tex_size_pitch >> 4) & 15;
    int       height_log2    = (tex_size_pitch >> 8) & 15;
    int       rage2          = mach64_rage2_family(mach64);
    uint32_t  offsets[11];

    if (!rage2 && (pitch_log2 > 10))
        pitch_log2 = 10;
    if (size_log2 > 10)
        size_log2 = 10;
    if (!rage2 && (height_log2 > 10))
        height_log2 = 10;
    if (!height_log2)
        height_log2 = size_log2;
    for (int level = 0; level <= 10; level++)
        offsets[level] = ctx->regs[(TEX_0_OFF + (level << 2)) >> 2];

    map->format        = format;
    map->rage2         = rage2;
    map->dynamic_range = !!(ctx->regs[SCALE_3D_CNTL >> 2] & SCALE_PIX_EXPAND);
    map->bpp           = mach64_3d_bytes_per_pixel(format);
    map->max_lod       = rage2 ? size_log2 : (size_log2 - mach64_3d_mip_lowest_populated_level(offsets, size_log2));
    map->key_fcn       = (((mach64->clr_cmp_cntl >> 24) & 3) == 2) ? (mach64->clr_cmp_cntl & 7) : 0;
    map->key           = mach64->clr_cmp_clr & mach64->clr_cmp_mask;
    map->key_mask      = mach64->clr_cmp_mask;
    if (rage2)
        mach64_3d_texture_rage2_select(ctx, map, pitch_log2, size_log2, height_log2);
    else
        mach64_3d_texture_select(ctx, map, pitch_log2, size_log2, height_log2);
}

static void
mach64_3d_texture_level(mach64_3d_t *ctx, const mach64_3d_texture_t *largest, int lod, mach64_3d_texture_t *map)
{
    int pitch_log2;
    int size_log2;
    int height_log2;

    if (lod < 0)
        lod = 0;
    if (lod > largest->max_lod)
        lod = largest->max_lod;
    pitch_log2  = largest->pitch_log2 - lod;
    size_log2   = largest->size_log2 - lod;
    height_log2 = largest->height_log2 - lod;

    *map = *largest;
    if (largest->rage2)
        mach64_3d_texture_rage2_select(ctx, map, pitch_log2, size_log2, height_log2);
    else
        mach64_3d_texture_select(ctx, map, (pitch_log2 < 0) ? 0 : pitch_log2, (size_log2 < 0) ? 0 : size_log2,
                                 (height_log2 < 0) ? 0 : height_log2);
}

/* The texel color key of a map, as mach64_3d_texel_key_compare. */
static inline int
mach64_3d_texel_key_inhibits(const mach64_3d_texture_t *map, uint32_t selected)
{
    switch (map->key_fcn) {
        case 1:
            return 1;
        case 4:
            return (selected & map->key_mask) != map->key;
        case 5:
            return (selected & map->key_mask) == map->key;
        default:
            return 0;
    }
}

/* What the texel key compares a texel by: the 16 and 8-bit RGB types by the
   texel as stored, as a pseudo-color one by its index, before expansion to
   8 bits a channel. ATI's Windows 9x driver keys black RGB565 and ARGB1555
   textures with CLR_CMP_CLR 0 and CLR_CMP_MASK FFFFh (Forsaken), so a key on
   the expanded color would take any pure red texel, whose low 16 bits are 0,
   for the key. The other types keep their 24-bit color. */
static inline uint32_t
mach64_3d_texel_key_value(int format, uint32_t raw, uint32_t argb)
{
    switch (format) {
        case 3:  /* ARGB 1555 */
        case 4:  /* RGB 565 */
        case 15: /* ARGB 4444 */
            return raw & 0xffff;
        case 7:  /* RGB 332 */
            return raw & 0xff;
        default:
            return argb & 0x00ffffff;
    }
}

/* The texel at u, v, and whether the key hides it: a pseudo-color texel by
   its index, any other by its color. The 16 and 32-bit types are unpacked
   here, the others by mach64_3d_unpack_argb. The 2x2 filter fetches four,
   so it is inlined even there. */
__attribute__((always_inline)) static inline uint32_t
mach64_3d_texel_at(mach64_3d_t *ctx, const mach64_3d_texture_t *map, int u, int v, int *inhibits)
{
    mach64_t *mach64 = ctx->mach64;
    uint32_t  index;
    uint32_t  addr;
    uint32_t  raw;
    uint32_t  argb;

    if (map->pitch_lines) {
        index = (uint32_t) u;
        for (int k = 0; k <= 10; k++) {
            if ((map->pitch_lines >> k) & 1)
                index |= (uint32_t) v << k;
        }
    } else
        index = (uint32_t) (v * map->width + u);
    addr = map->base + index * map->bpp;

    switch (map->format) {
        case 3:
            raw  = mach64_3d_vram_read16(mach64, addr);
            argb = mach64_3d_argb1555(raw, map->dynamic_range);
            break;
        case 4:
            raw  = mach64_3d_vram_read16(mach64, addr);
            argb = mach64_3d_argb565(raw, map->dynamic_range);
            break;
        case 6:
            raw  = argb = mach64_3d_vram_read32(mach64, addr);
            break;
        case 15:
            raw  = mach64_3d_vram_read16(mach64, addr);
            argb = mach64_3d_argb4444(raw, map->dynamic_range);
            break;
        case 11:
            raw  = mach64_3d_vram_read32(mach64, map->base + (v * map->width + (u & ~1)) * 2);
            argb = mach64_3d_rgba_argb(mach64_3d_yuv_to_rgba(ctx, mach64_yuyv_y(raw, u), mach64_yuyv_u(raw), mach64_yuyv_v(raw), 255));
            break;
        default:
            raw  = mach64_3d_vram_read(mach64, addr, map->bpp);
            argb = mach64_3d_unpack_argb(ctx, map->format, raw, 1);
            if (!map->rage2 && (map->format == 2)) {
                *inhibits = mach64_3d_texel_key_inhibits(map, mach64_3d_texture_palette_texel_index(mach64->dp_pix_width, raw));
                return argb;
            }
            break;
    }
    if (map->rage2) {
        /* Real Rage II+DVD and PCI IIC compare texels widened to 8:8:8 with
           alpha 255 (CL8 by its palette colour), with CLR_CMP_FCN 2 always
           inhibiting. */
        if (((mach64->clr_cmp_cntl >> 24) & 3) == 2)
            *inhibits = (map->key_fcn == 2) || mach64_3d_rage2_key_inhibits(mach64, (int) map->key_fcn, argb | 0xff000000u, ~0u);
        else
            *inhibits = 0;
    } else
        *inhibits = mach64_3d_texel_key_inhibits(map, mach64_3d_texel_key_value(map->format, raw, argb));
    return argb;
}

/*
 * One sample at S/T. The 2x2 filter weights texel centers, half a texel past
 * each integer coordinate: the HAL passes Direct3D's coordinates without a
 * half-texel bias, so T 0 of a wrapping map blends its last and first rows
 * equally, which the rim of Final Reality's neon entrance relies on.
 * Without the filter the sample is the texel holding the coordinate.
 */
static inline mach64_3d_texel_t
mach64_3d_sample_map(mach64_3d_t *ctx, const mach64_3d_texture_t *map, int bilinear, int64_t s, int64_t t)
{
    int               shift = map->coord_shift;
    int64_t           si    = s & 0x3ffffff;
    int64_t           ti    = t & 0x3ffffff;
    int               u;
    int               v;
    int               u1;
    int               v1;
    unsigned          fu;
    unsigned          fv;
    int               i00;
    int               i10;
    int               i01;
    int               i11;
    uint32_t          c00;
    uint32_t          c10;
    uint32_t          c01;
    uint32_t          c11;
    mach64_3d_texel_t result;

    if (!bilinear) {
        u                       = (int) (si >> shift) & map->width_mask;
        v                       = (int) (ti >> shift) & map->height_mask;
        c00                     = mach64_3d_texel_at(ctx, map, u, v, &i00);
        result.argb             = c00;
        result.nearest_inhibits = result.any_inhibits = i00;
        result.point_alpha      = c00 >> 24;
        return result;
    }

    {
        int64_t half = (int64_t) 1 << (shift - 1);

        s = si - half;
        t = ti - half;
    }
    u   = (int) (s >> shift) & map->width_mask;
    v   = (int) (t >> shift) & map->height_mask;
    u1  = (u + 1) & map->width_mask;
    v1  = (v + 1) & map->height_mask;
    c00 = mach64_3d_texel_at(ctx, map, u, v, &i00);
    c10 = mach64_3d_texel_at(ctx, map, u1, v, &i10);
    c01 = mach64_3d_texel_at(ctx, map, u, v1, &i01);
    c11 = mach64_3d_texel_at(ctx, map, u1, v1, &i11);
    result.any_inhibits = i00 || i10 || i01 || i11;

    if (map->rage2) {
        /* Real II+DVD and PCI IIC weigh in eighths (truncated), V first then
           U, with ((p * (8 - f) >> 2) + (q * f >> 2) + 1) >> 1; alpha is not
           filtered and comes from the point-sampled texel. */
        int      near_inhibits;
        int      nu   = (int) (si >> shift) & map->width_mask;
        int      nv   = (int) (ti >> shift) & map->height_mask;
        uint32_t near = mach64_3d_texel_at(ctx, map, nu, nv, &near_inhibits);
        int      r;
        int      g;
        int      b;

        fu = (unsigned) (s >> (shift - 3)) & 7;
        fv = (unsigned) (t >> (shift - 3)) & 7;
        r  = mach64_3d_rage2_between(mach64_3d_rage2_between((int) ((c00 >> 16) & 0xff), (int) ((c01 >> 16) & 0xff), (int) fv, 8),
                                     mach64_3d_rage2_between((int) ((c10 >> 16) & 0xff), (int) ((c11 >> 16) & 0xff), (int) fv, 8),
                                     (int) fu, 8);
        g  = mach64_3d_rage2_between(mach64_3d_rage2_between((int) ((c00 >> 8) & 0xff), (int) ((c01 >> 8) & 0xff), (int) fv, 8),
                                     mach64_3d_rage2_between((int) ((c10 >> 8) & 0xff), (int) ((c11 >> 8) & 0xff), (int) fv, 8),
                                     (int) fu, 8);
        b  = mach64_3d_rage2_between(mach64_3d_rage2_between((int) (c00 & 0xff), (int) (c01 & 0xff), (int) fv, 8),
                                     mach64_3d_rage2_between((int) (c10 & 0xff), (int) (c11 & 0xff), (int) fv, 8),
                                     (int) fu, 8);
        result.point_alpha      = near >> 24;
        result.argb             = (result.point_alpha << 24) | ((uint32_t) r << 16) | ((uint32_t) g << 8) | (uint32_t) b;
        result.nearest_inhibits = near_inhibits;
        return result;
    }

    fu                  = (unsigned) (s >> (shift - 8)) & 255;
    fv                  = (unsigned) (t >> (shift - 8)) & 255;
    result.argb         = mach64_3d_lerp_texel(mach64_3d_lerp_texel(c00, c10, fu), mach64_3d_lerp_texel(c01, c11, fu), fv);
    if (fv >= 128)
        result.nearest_inhibits = (fu >= 128) ? i11 : i01;
    else
        result.nearest_inhibits = (fu >= 128) ? i10 : i00;

    /* The texel point sampling would read, half a texel on: one of the four. */
    {
        int64_t half  = (int64_t) 1 << (shift - 1);
        int     right = ((int) ((s + half) >> shift) & map->width_mask) != u;
        int     below = ((int) ((t + half) >> shift) & map->height_mask) != v;

        result.point_alpha = (below ? (right ? c11 : c01) : (right ? c10 : c00)) >> 24;
    }
    return result;
}

/* Whether the S/T derivatives minify the largest map, as mach64_3d_mip_lod
   decides it without the level. */
static inline int
mach64_3d_minifying(int64_t dsdx, int64_t dtdx, int64_t dsdy, int64_t dtdy, int coord_shift)
{
    uint64_t rho = mach64_3d_abs64(dsdx);

    if (mach64_3d_abs64(dtdx) > rho)
        rho = mach64_3d_abs64(dtdx);
    if (mach64_3d_abs64(dsdy) > rho)
        rho = mach64_3d_abs64(dsdy);
    if (mach64_3d_abs64(dtdy) > rho)
        rho = mach64_3d_abs64(dtdy);

    if (coord_shift < 0)
        coord_shift = 0;
    if (coord_shift > 62)
        coord_shift = 62;
    return rho > (UINT64_C(1) << coord_shift);
}

/*
 * The Rage II family's texel, from real II+DVD and PCI IIC cards: the level
 * and the blend between levels by mach64_3d_mip_lod_rage2, the filter by
 * mach64_3d_texture_filter (FCN 2 or 3 without BILINEAR_TEX_EN draws nothing
 * while magnifying). *lod_weight is set to 0..255 for FCN 3 (0 while
 * magnified or with MIP_MAP_DISABLE), else -1.
 */
static inline mach64_3d_texel_t
mach64_3d_sample_texture_rage2(mach64_3d_t *ctx, const mach64_3d_texture_t *maps, uint32_t cntl, int64_t s, int64_t t,
                               int64_t dsdx, int64_t dtdx, int64_t dsdy, int64_t dtdy, int *draw, int *lod_weight)
{
    const mach64_3d_texture_t *largest = &maps[0];
    int                        blend   = (cntl >> TEX_BLEND_FCN) & 3;
    int                        levels  = (cntl & MIP_MAP_DISABLE) ? 0 : largest->max_lod;
    mach64_3d_mip_lod_t        lod     = mach64_3d_mip_lod_rage2(dsdx, dtdx, dsdy, dtdy, largest->coord_shift, levels);
    mach64_3d_texture_filter_t filter  = mach64_3d_texture_filter(lod.minifying, blend, !!(cntl & BILINEAR_TEX_EN));
    int                        bilinear = (filter == MACH64_3D_TEXTURE_FILTER_BILINEAR);
    mach64_3d_texel_t          texel   = { 0, 0, 0, 0 };

    *lod_weight = -1;
    if (filter == MACH64_3D_TEXTURE_FILTER_NONE) {
        *draw = 0;
        return texel;
    }

    if (!lod.minifying) {
        if (blend == 3)
            *lod_weight = 0;
        return mach64_3d_sample_map(ctx, largest, bilinear, s, t);
    }

    if (blend == 1) {
        /* The nearest texels of levels floor and floor + 1, blended in
           sixteenths; alpha and mask bit are level floor + 1's while its
           weight is non-zero. */
        texel = mach64_3d_sample_map(ctx, &maps[lod.floor_lod], 0, s, t);
        if ((lod.floor_lod < levels) && lod.fraction) {
            mach64_3d_texel_t b = mach64_3d_sample_map(ctx, &maps[lod.floor_lod + 1], 0, s, t);
            int               w = lod.fraction >> 4;
            int               r = mach64_3d_rage2_between((int) ((texel.argb >> 16) & 0xff), (int) ((b.argb >> 16) & 0xff), w, 16);
            int               g = mach64_3d_rage2_between((int) ((texel.argb >> 8) & 0xff), (int) ((b.argb >> 8) & 0xff), w, 16);
            int               bl = mach64_3d_rage2_between((int) (texel.argb & 0xff), (int) (b.argb & 0xff), w, 16);

            texel.point_alpha = b.point_alpha;
            texel.argb        = (texel.point_alpha << 24) | ((uint32_t) r << 16) | ((uint32_t) g << 8) | (uint32_t) bl;
        }
    } else if (blend == 3) {
        /* Level floor, filtered, with the weight (0 in the first eighth or
           with MIP_MAP_DISABLE) as the alpha everywhere except decal under
           TEX_MAP_AEN. */
        texel       = mach64_3d_sample_map(ctx, &maps[lod.floor_lod], 1, s, t);
        *lod_weight = (256 - lod.fraction) & 0xff;
    } else
        texel = mach64_3d_sample_map(ctx, &maps[lod.nearest_lod], blend == 2, s, t);
    return texel;
}

/*
 * The texel for a pixel, by the filter and mip map mode, from maps[0], the
 * largest map, or the level maps after it. *draw is cleared when the filter
 * draws nothing, *key_inhibit set when the source color key hides the pixel.
 * *mask_alpha is the alpha of the texel the coordinate is in, which a Rage
 * II masks the pixel by while filtering. *lod_weight is >= 0 for Rage II
 * TEX_BLEND_FCN 3.
 */
static inline uint32_t
mach64_3d_sample_texture(mach64_3d_t *ctx, const mach64_3d_texture_t *maps, uint32_t cntl, int64_t s, int64_t t, int64_t dsdx,
                         int64_t dtdx, int64_t dsdy, int64_t dtdy, int *draw, int *key_inhibit, unsigned *mask_alpha, int *lod_weight)
{
    const mach64_3d_texture_t *largest = &maps[0];
    int                        blend   = (cntl >> TEX_BLEND_FCN) & 3;
    int                        nearest = !!(cntl & NEAREST_TEX_VIS);
    int                        minifying;
    mach64_3d_texture_filter_t filter;
    mach64_3d_texel_t          texel;

    *draw        = 1;
    *key_inhibit = 0;
    *mask_alpha  = 0;
    *lod_weight  = -1;
    if (largest->rage2) {
        texel        = mach64_3d_sample_texture_rage2(ctx, maps, cntl, s, t, dsdx, dtdx, dsdy, dtdy, draw, lod_weight);
        *mask_alpha  = texel.point_alpha;
        *key_inhibit = mach64_3d_texel_visibility_inhibits(nearest, texel.nearest_inhibits, texel.any_inhibits);
        return texel.argb;
    }

    minifying = mach64_3d_minifying(dsdx, dtdx, dsdy, dtdy, largest->coord_shift);
    filter    = mach64_3d_texture_filter(minifying, blend, !!(cntl & BILINEAR_TEX_EN));
    if (filter == MACH64_3D_TEXTURE_FILTER_NONE) {
        *draw = 0;
        return 0;
    }

    if (!minifying || (cntl & MIP_MAP_DISABLE)) {
        /* One map: the nearest texel, or the 2x2 filter of TEX_BLEND_FCN 2
           and 3. */
        texel = mach64_3d_sample_map(ctx, largest, filter == MACH64_3D_TEXTURE_FILTER_BILINEAR, s, t);
    } else {
        mach64_3d_mip_lod_t lod = mach64_3d_mip_lod(dsdx, dtdx, dsdy, dtdy, largest->coord_shift, largest->max_lod);

        if ((blend == 1) && (lod.floor_lod < largest->max_lod)) {
            /* Nearest texels of the two levels, blended between them. */
            mach64_3d_texel_t a = mach64_3d_sample_map(ctx, &maps[lod.floor_lod], 0, s, t);
            mach64_3d_texel_t b = mach64_3d_sample_map(ctx, &maps[lod.floor_lod + 1], 0, s, t);

            texel.argb             = mach64_3d_rgba_argb(mach64_3d_lerp(mach64_3d_argb_rgba(a.argb), mach64_3d_argb_rgba(b.argb), lod.fraction));
            texel.any_inhibits     = a.any_inhibits || b.any_inhibits;
            texel.nearest_inhibits = (lod.nearest_lod == lod.floor_lod) ? a.nearest_inhibits : b.nearest_inhibits;
        } else if (blend == 2) {
            /* The 2x2 filter in the nearest level. */
            texel = mach64_3d_sample_map(ctx, &maps[lod.nearest_lod], 1, s, t);
        } else if (blend == 3) {
            /* One pass of the two-pass trilinear filter: the 2x2 filter in
               the other level, its distance as alpha. */
            int      other = (lod.nearest_lod == lod.floor_lod) ? (lod.floor_lod + 1) : lod.floor_lod;
            uint32_t alpha = (lod.nearest_lod == lod.floor_lod) ? lod.fraction : (255 - lod.fraction);

            if (other > largest->max_lod)
                other = largest->max_lod;
            texel      = mach64_3d_sample_map(ctx, &maps[other], 1, s, t);
            texel.argb = (texel.argb & 0x00ffffff) | (alpha << 24);
        } else
            texel = mach64_3d_sample_map(ctx, &maps[lod.nearest_lod], 0, s, t);
    }

    *key_inhibit = mach64_3d_texel_visibility_inhibits(nearest, texel.nearest_inhibits, texel.any_inhibits);
    *mask_alpha  = texel.argb >> 24;
    return texel.argb;
}

/*
 * S/T START has 11 fraction bits and the S/T increments 16, so a trapezoid
 * leaves the trajectory five bits finer than the registers show. ATI's HAL
 * draws the second trapezoid of a triangle on that live state without
 * writing S/T again; a register the guest writes is back to its field.
 */
static uint8_t
mach64_3d_tex_hidden_bit(uint32_t reg)
{
    switch (reg) {
        case S_XINC_START:
            return TEX_HIDDEN_S_XINC;
        case S_Y_INC:
            return TEX_HIDDEN_S_YINC;
        case S_START:
            return TEX_HIDDEN_S_START;
        case T_XINC_START:
            return TEX_HIDDEN_T_XINC;
        case T_Y_INC:
            return TEX_HIDDEN_T_YINC;
        case T_START:
            return TEX_HIDDEN_T_START;
        default:
            return 0;
    }
}

/* The value the guest reads back: the register's field, never the hidden
   precision or the reserved bits. */
static uint32_t
mach64_3d_visible_reg(uint32_t reg, uint32_t raw)
{
    switch (reg) {
        case S_X_INC2:
        case S_Y_INC2:
        case S_XY_INC2:
        case T_X_INC2:
        case T_Y_INC2:
        case T_XY_INC2:
            return mach64_3d_s10_16_encode((int32_t) raw);
        case S_XINC_START:
        case S_Y_INC:
        case T_XINC_START:
        case T_Y_INC:
            return mach64_3d_s11_16_encode((int32_t) raw);
        case S_START:
        case T_START:
            return mach64_3d_u10_11_encode(raw);
        case RED_X_INC:
        case RED_Y_INC:
        case RED_START:
        case GREEN_X_INC:
        case GREEN_Y_INC:
        case GREEN_START:
        case BLUE_X_INC:
        case BLUE_Y_INC:
        case BLUE_START:
        case ALPHA_X_INC:
        case ALPHA_Y_INC:
        case ALPHA_START:
            return mach64_3d_s8_12_encode((int32_t) raw);
        case Z_X_INC:
        case Z_Y_INC:
        case Z_START:
            return mach64_3d_s16_12_encode((int32_t) raw);
        default:
            return raw;
    }
}

static int64_t
mach64_3d_tex_decode(mach64_3d_t *ctx, uint32_t reg)
{
    uint32_t raw = ctx->regs[reg >> 2];

    if (ctx->tex_hidden & mach64_3d_tex_hidden_bit(reg))
        return (int32_t) raw;

    switch (reg) {
        case S_XINC_START:
        case S_Y_INC:
        case T_XINC_START:
        case T_Y_INC:
            return mach64_3d_s11_16_decode(raw);
        case S_START:
        case T_START:
            return mach64_3d_u10_11_decode(raw);
        default:
            return (int32_t) raw;
    }
}

/*
 * The interpolators of a draw: color, alpha and Z by their X and Y
 * increments, S and T also by their second-order ones. An X increment is for
 * a step in DST_X_DIR and a Y increment for one in DST_Y_DIR, so a step adds
 * them whatever the direction.
 */
typedef struct mach64_3d_interp_t {
    int64_t r, g, b, a, z, s, t;
    int64_t rx, gx, bx, ax, zx;
    int64_t ry, gy, by, ay, zy;
    int64_t sxi, syi, sx2, sy2, sxy2;
    int64_t txi, tyi, tx2, ty2, txy2;
    int64_t st_mask; /* what of a first-order S/T increment a step adds */
} mach64_3d_interp_t;

/*
 * The Rage II family adds a first-order S/T increment (XINC, Y_INC) without
 * its low five bits at every step, along a span, down the rows and for a
 * lead step; the second-order terms keep theirs and carry them into the
 * increments, which keep all their bits (a real II+DVD, every pixel of 17
 * fitted walks). S therefore keeps START's five clear low bits. A negative
 * increment rounds down.
 */
#define MACH64_3D_ST_LOW_BITS (~(int64_t) 31)

/* S or T and its increment n steps on, n < 0 stepping back. */
static inline void
mach64_3d_st_walk(int64_t *v, int64_t *inc, int64_t inc2, int64_t mask, int n)
{
    for (; n > 0; n--) {
        *v += *inc & mask;
        *inc += inc2;
    }
    for (; n < 0; n++) {
        *inc -= inc2;
        *v -= *inc & mask;
    }
}

static void
mach64_3d_interp_load(mach64_3d_t *ctx, mach64_3d_interp_t *p)
{
    const uint32_t *regs = ctx->regs;

    p->r    = mach64_3d_s8_12_decode(regs[RED_START >> 2]);
    p->rx   = mach64_3d_s8_12_decode(regs[RED_X_INC >> 2]);
    p->ry   = mach64_3d_s8_12_decode(regs[RED_Y_INC >> 2]);
    p->g    = mach64_3d_s8_12_decode(regs[GREEN_START >> 2]);
    p->gx   = mach64_3d_s8_12_decode(regs[GREEN_X_INC >> 2]);
    p->gy   = mach64_3d_s8_12_decode(regs[GREEN_Y_INC >> 2]);
    p->b    = mach64_3d_s8_12_decode(regs[BLUE_START >> 2]);
    p->bx   = mach64_3d_s8_12_decode(regs[BLUE_X_INC >> 2]);
    p->by   = mach64_3d_s8_12_decode(regs[BLUE_Y_INC >> 2]);
    p->a    = mach64_3d_s8_12_decode(regs[ALPHA_START >> 2]);
    p->ax   = mach64_3d_s8_12_decode(regs[ALPHA_X_INC >> 2]);
    p->ay   = mach64_3d_s8_12_decode(regs[ALPHA_Y_INC >> 2]);
    p->z    = mach64_3d_s16_12_decode(regs[Z_START >> 2]);
    p->zx   = mach64_3d_s16_12_decode(regs[Z_X_INC >> 2]);
    p->zy   = mach64_3d_s16_12_decode(regs[Z_Y_INC >> 2]);
    p->s    = mach64_3d_tex_decode(ctx, S_START);
    p->sxi  = mach64_3d_tex_decode(ctx, S_XINC_START);
    p->syi  = mach64_3d_tex_decode(ctx, S_Y_INC);
    p->sx2  = mach64_3d_s10_16_decode(regs[S_X_INC2 >> 2]);
    p->sy2  = mach64_3d_s10_16_decode(regs[S_Y_INC2 >> 2]);
    p->sxy2 = mach64_3d_s10_16_decode(regs[S_XY_INC2 >> 2]);
    p->t    = mach64_3d_tex_decode(ctx, T_START);
    p->txi  = mach64_3d_tex_decode(ctx, T_XINC_START);
    p->tyi  = mach64_3d_tex_decode(ctx, T_Y_INC);
    p->tx2  = mach64_3d_s10_16_decode(regs[T_X_INC2 >> 2]);
    p->ty2  = mach64_3d_s10_16_decode(regs[T_Y_INC2 >> 2]);
    p->txy2 = mach64_3d_s10_16_decode(regs[T_XY_INC2 >> 2]);
    p->st_mask = mach64_rage2_family(ctx->mach64) ? MACH64_3D_ST_LOW_BITS : ~(int64_t) 0;
}

static void
mach64_3d_interp_step_x(mach64_3d_interp_t *p)
{
    p->r += p->rx;
    p->g += p->gx;
    p->b += p->bx;
    p->a += p->ax;
    p->z += p->zx;
    p->s += p->sxi & p->st_mask;
    p->sxi += p->sx2;
    p->syi += p->sxy2;
    p->t += p->txi & p->st_mask;
    p->txi += p->tx2;
    p->tyi += p->txy2;
}

static void
mach64_3d_interp_step_y(mach64_3d_interp_t *p)
{
    p->r += p->ry;
    p->g += p->gy;
    p->b += p->by;
    p->a += p->ay;
    p->z += p->zy;
    p->s += p->syi & p->st_mask;
    p->syi += p->sy2;
    p->sxi += p->sxy2;
    p->t += p->tyi & p->st_mask;
    p->tyi += p->ty2;
    p->txi += p->txy2;
}

/* The value of a second-order interpolator after n steps, and the step
   that leaves it in the given direction. */
static int64_t
mach64_3d_quad_at(int64_t start, int64_t inc, int64_t inc2, int n)
{
    return start + (int64_t) n * inc + ((int64_t) n * (n - 1) / 2) * inc2;
}

static int64_t
mach64_3d_quad_step(int64_t inc, int64_t inc2, int n, int dir)
{
    return (dir > 0) ? (inc + (int64_t) n * inc2) : (-inc - (int64_t) (n - 1) * inc2);
}

/*
 * One scan line of an edge's Bresenham walker: the axial Y step adds INC,
 * then each X step adds DEC until the error turns. A shallow edge moves X
 * by more than a pixel between scan lines. zero_negative breaks the tie of
 * a zero error. The DEC of a valid edge is negative; a bad one cannot hang
 * the walker.
 */
static int
mach64_3d_edge_step(int *x, int *err, int inc, int dec, int dir, int zero_negative)
{
    int old   = *x;
    int steps = 0;

    *err += inc;
    while (((*err > 0) || ((*err == 0) && !zero_negative)) && (steps < 8192)) {
        *x += dir;
        *err += dec;
        steps++;
        if ((dec >= 0) && ((*err > 0) || ((*err == 0) && !zero_negative)))
            break;
    }
    return *x - old;
}

/*
 * The Rage II family's walker, as a real II+DVD walks it: the error is 18
 * bits and its sums wrap, so a term the driver set outside the field still
 * works (a DEC of -23280h is kept as 1CD80h and adds as the negative it
 * was); X wraps at 13 bits. A DEC that never turns the error is cut off
 * after a whole turn of X. Returns the X steps taken.
 */
static int
mach64_3d_edge_step_rage2(int *x, int *err, int inc, int dec, int dir, int zero_negative)
{
    int steps = 0;

    *err = mach64_3d_sign_extend((uint32_t) (*err + inc), 18);
    while (((*err > 0) || ((*err == 0) && !zero_negative)) && (steps < 8192)) {
        *x   = mach64_3d_sign_extend((uint32_t) (*x + dir), 13);
        *err = mach64_3d_sign_extend((uint32_t) (*err + dec), 18);
        steps++;
    }
    return steps;
}

/*
 * The pixels of a scan line between the edges. They follow the edges' roles,
 * not left and right: the leading edge owns its boundary pixel and the
 * trailing one does not, so a left to right fill (TRAP_FILL_DIR) is
 * [lead, trail) and a right to left one (trail, lead]. Edges that cross draw
 * nothing, and a span with lead == trail is empty: ATI's HAL gives a shared
 * edge that only one side may draw the same lead and trail, and drawing it
 * shows the edges bright in additive scenes.
 */
static int
mach64_3d_trapezoid_clip_span(int lead, int trail, int fill_left_to_right, int sc_left, int sc_right, int *first, int *end)
{
    int lo;
    int hi;

    if ((sc_left > sc_right) || (lead == trail))
        return 0;

    if (fill_left_to_right) {
        if (lead > trail)
            return 0;
        lo = lead;
        hi = trail;
    } else {
        if (trail > lead)
            return 0;
        lo = trail + 1;
        hi = lead + 1;
    }

    if (lo < sc_left)
        lo = sc_left;
    if (hi > (sc_right + 1))
        hi = sc_right + 1;
    if (lo >= hi)
        return 0;

    *first = lo;
    *end   = hi;
    return 1;
}

/*
 * The Rage II family's spans. A real II+DVD doesn't skip crossed edges: the
 * row runs from the leading edge in the fill direction until X, wrapping at
 * 13 bits, meets the trailing edge, so a crossed row draws everything but
 * [trail, lead) (left to right) inside the scissors; lead == trail draws
 * nothing. The pieces of the row inside the scissors, at most two, each
 * with the X its interpolators count from: the lead, or the lead 8192 on
 * for the piece past the wrap.
 */
static int
mach64_3d_rage2_spans(int lead, int trail, int fill_left_to_right, int sc_left, int sc_right, int first[2], int end[2], int from[2])
{
    int lo[2];
    int hi[2];
    int base[2];
    int pieces;
    int n = 0;

    if ((sc_left > sc_right) || (lead == trail))
        return 0;

    if (fill_left_to_right) {
        lo[0]   = lead;
        base[0] = lead;
        if (lead < trail) {
            hi[0]  = trail;
            pieces = 1;
        } else {
            hi[0]   = 4096;
            lo[1]   = -4096;
            hi[1]   = trail;
            base[1] = lead - 8192;
            pieces  = 2;
        }
    } else {
        hi[0]   = lead + 1;
        base[0] = lead;
        if (trail < lead) {
            lo[0]  = trail + 1;
            pieces = 1;
        } else {
            lo[0]   = -4096;
            lo[1]   = trail + 1;
            hi[1]   = 4096;
            base[1] = lead + 8192;
            pieces  = 2;
        }
    }

    for (int i = 0; i < pieces; i++) {
        if (lo[i] < sc_left)
            lo[i] = sc_left;
        if (hi[i] > (sc_right + 1))
            hi[i] = sc_right + 1;
        if (lo[i] < hi[i]) {
            first[n] = lo[i];
            end[n]   = hi[i];
            from[n]  = base[i];
            n++;
        }
    }
    return n;
}

/* The destination of a draw, with the scissors cut to it. */
typedef struct mach64_3d_dst_t {
    uint32_t base;
    int      pitch;
    int      format;
    int      bpp;
    int      left;
    int      right;
    int      top;
    int      bottom;
} mach64_3d_dst_t;

/*
 * The scissors are signed and inclusive, and an inverted rectangle draws
 * nothing. X is further cut to the pitch: past it a draw would only run
 * into the next rows, and a default scissor of 8191 pixels would turn a bad
 * draw into millions of host operations. Rows past the end of video memory
 * wrap to its start.
 *
 * The Rage II+ draws where its scissors say and nowhere else is it cut: X
 * below 0 lands at the end of the row above, X past the pitch at the start
 * of the next, and rows above 0 before the surface, every address wrapping
 * through video memory (a real II+DVD; the Mac OS driver addresses its
 * 32 bpp back buffer at Y 4CFDh, -13059, with a scissor top as negative).
 * With 13-bit scissors a row is at most 8192 pixels.
 */
static int
mach64_3d_dst_init(mach64_t *mach64, mach64_3d_dst_t *dst)
{
    int sc_bits = mach64_3d_sc_x_bits(mach64);

    dst->format = mach64_3d_dst_format(mach64);
    dst->bpp    = mach64_3d_bytes_per_pixel(dst->format);
    dst->base   = (mach64->dst_off_pitch & 0xfffff) << 3;
    dst->pitch  = ((mach64->dst_off_pitch >> 22) & 0x3ff) << 3;
    dst->left   = mach64_3d_sign_extend(mach64->sc_left_right, sc_bits);
    dst->right  = mach64_3d_sign_extend(mach64->sc_left_right >> 16, sc_bits);
    dst->top    = mach64_3d_sign_extend(mach64->sc_top_bottom, 15);
    dst->bottom = mach64_3d_sign_extend(mach64->sc_top_bottom >> 16, 15);
    if (!dst->pitch)
        return 0;

    if (mach64_rage2_family(mach64))
        return 1;
    if (dst->left < 0)
        dst->left = 0;
    if (dst->top < 0)
        dst->top = 0;
    if (dst->right >= dst->pitch)
        dst->right = dst->pitch - 1;
    return 1;
}

/* What every pixel of a draw shares: texture[0] is the largest map, and
   with mip mapping on the levels below it follow. */
typedef struct mach64_3d_pixel_t {
    uint32_t            cntl;
    uint32_t            z_cntl;
    int                 textured;
    int                 alpha_fog;
    int                 z_enabled;
    int                 z_write;
    int                 dst_compare;
    int                 rage2;  /* the Rage II family's pixel rules */
    int                 rage2c; /* PCI/AGP Rage IIC: source blend 6/7 act as 4/5 */
    uint32_t            dst_compare_mask;
    rgba_t              fog;
    mach64_3d_texture_t texture[11];
} mach64_3d_pixel_t;

static void
mach64_3d_pixel_init(mach64_3d_t *ctx, const mach64_3d_dst_t *dst, int z_pitch, mach64_3d_pixel_t *px)
{
    mach64_t *mach64 = ctx->mach64;

    px->cntl             = ctx->regs[SCALE_3D_CNTL >> 2];
    px->z_cntl           = ctx->regs[Z_CNTL >> 2];
    px->textured         = (((px->cntl >> SCALE_3D_FCN_SHIFT) & 3) == FCN_TEXTURE);
    px->alpha_fog        = (px->cntl >> ALPHA_FOG_SHIFT) & 3;
    px->z_enabled        = (px->z_cntl & Z_EN) && z_pitch;
    px->z_write          = px->z_enabled && (px->z_cntl & Z_MASK);
    px->dst_compare      = mach64_3d_destination_compare_enabled(mach64->clr_cmp_cntl);
    px->rage2            = mach64_rage2_family(mach64);
    px->rage2c           = px->rage2 && mach64->rage2c;
    px->dst_compare_mask = (dst->bpp == 1) ? 0xff : ((dst->bpp == 2) ? 0xffff : 0xffffffff);
    px->fog.r            = (mach64->dp_frgd_clr >> 16) & 0xff;
    px->fog.g            = (mach64->dp_frgd_clr >> 8) & 0xff;
    px->fog.b            = mach64->dp_frgd_clr & 0xff;
    px->fog.a            = 255;
    if (px->textured) {
        mach64_3d_texture_init(ctx, mach64_3d_src_format(mach64), &px->texture[0]);
        if (!(px->cntl & MIP_MAP_DISABLE)) {
            for (int lod = 1; lod <= px->texture[0].max_lod; lod++)
                mach64_3d_texture_level(ctx, &px->texture[0], lod, &px->texture[lod]);
        }
    }
}

/*
 * The source of a pixel: the shading, or the texel lit by it, then fog
 * (ALPHA_FOG_EN 2) blends towards DP_FRGD_CLR by the shading's alpha.
 * Returns 0 when the texture draws nothing there.
 *
 * On the Rage II family fog is the blend itself with the fog color in place
 * of the destination, min(255, T(src, ALPHA_BLEND_SRC) + T(fog,
 * ALPHA_BLEND_DST)): the Mac OS driver fogs with SRCALPHA/INVSRCALPHA and
 * the fog color in DP_FRGD_CLR, and both factors ZERO fog to black. The
 * destination isn't read.
 */
static inline int
mach64_3d_pixel_source(mach64_3d_t *ctx, const mach64_3d_pixel_t *px, rgba_t shade, int64_t s, int64_t t, int64_t dsdx,
                       int64_t dtdx, int64_t dsdy, int64_t dtdy, rgba_t *src)
{
    *src = shade;
    if (px->textured) {
        int      draw;
        int      key_inhibit;
        int      lod_weight = -1;
        unsigned mask_alpha = 0;
        rgba_t   texel      = mach64_3d_argb_rgba(mach64_3d_sample_texture(ctx, px->texture, px->cntl, s, t, dsdx, dtdx, dsdy, dtdy, &draw,
                                                                      &key_inhibit, &mask_alpha, &lod_weight));

        if (!draw || key_inhibit)
            return 0;
        if (px->rage2) {
            uint32_t cntl    = px->cntl;
            int      map     = !!(cntl & TEX_MAP_AEN);
            int      masking = !!(cntl & TEX_AMASK_AEN);
            int      light   = (cntl >> TEX_LIGHT_FCN) & 3;
            int      ta      = texel.a;
            int      a       = (lod_weight >= 0) ? lod_weight : ((map && !masking) ? ta : shade.a);
            int      decal   = (lod_weight >= 0) ? a : shade.a;

            if (map && masking && !(cntl & TEX_AMASK_MODE) && !(mask_alpha & 1))
                return 0;
            switch (light) {
                case 0:
                    src->r = texel.r;
                    src->g = texel.g;
                    src->b = texel.b;
                    break;
                case 1:
                    src->r = mach64_3d_rage2_product(texel.r, shade.r);
                    src->g = mach64_3d_rage2_product(texel.g, shade.g);
                    src->b = mach64_3d_rage2_product(texel.b, shade.b);
                    break;
                case 2:
                    if (map) {
                        src->r = mach64_3d_rage2_product(texel.r, ta) + mach64_3d_rage2_product(shade.r, 255 - ta);
                        src->g = mach64_3d_rage2_product(texel.g, ta) + mach64_3d_rage2_product(shade.g, 255 - ta);
                        src->b = mach64_3d_rage2_product(texel.b, ta) + mach64_3d_rage2_product(shade.b, 255 - ta);
                        if (src->r > 255)
                            src->r = 255;
                        if (src->g > 255)
                            src->g = 255;
                        if (src->b > 255)
                            src->b = 255;
                    } else {
                        src->r = mach64_3d_rage2_product(texel.r, decal);
                        src->g = mach64_3d_rage2_product(texel.g, decal);
                        src->b = mach64_3d_rage2_product(texel.b, decal);
                    }
                    break;
                default:
                    src->r = mach64_3d_rage2_product(texel.r, a);
                    src->g = mach64_3d_rage2_product(texel.g, a);
                    src->b = mach64_3d_rage2_product(texel.b, a);
                    break;
            }
            src->a = ((light != 2) || (lod_weight >= 0)) ? a : shade.a;
        } else {
            if (!mach64_3d_texture_alpha(px->cntl, &texel, shade.a))
                return 0;
            *src = mach64_3d_texture_light(px->cntl, texel, shade);
        }
    }
    if (px->alpha_fog == ALPHA_FOG_FOG)
        *src = px->rage2 ? mach64_3d_rage2_blend(px->cntl, *src, px->fog, px->rage2c) : mach64_3d_lerp(px->fog, *src, shade.a);
    return 1;
}

/* What the rows of a trapezoid share, read only while they are drawn. */
struct mach64_3d_rows_job_t {
    mach64_3d_dst_t    dst;
    mach64_3d_pixel_t  px;
    mach64_3d_interp_t p; /* the increments; each row has its values */
    int                lead_dir;
    int                fill_dir; /* TRAP_FILL_DIR: 1 left to right, -1 right to left */
    uint32_t           z_base;
    int                z_pitch;
    int                dp_constant;
    int                nrows;
};

static uint32_t mach64_scaler_mix(uint32_t src, uint32_t dst, unsigned function);

/* End of every Rage II pixel (3D trapezoid, 3D line and front-end scaler):
   optional fog (scaler), blend, quantize with alpha 0, CLR_CMP_SRC 0/1,
   DP_MIX, DP_WRITE_MASK and Z write. */
static inline void
mach64_3d_rage2_output(mach64_3d_t *ctx, mach64_3d_dither_t *dither, int x, int y, rgba_t c, uint16_t depth,
                       int format, int bpp, uint32_t addr, uint32_t z_addr, int z_write, int do_fog, int dp_constant)
{
    mach64_t *mach64 = ctx->mach64;
    uint32_t  cntl   = ctx->regs[SCALE_3D_CNTL >> 2];
    int       blend  = (cntl >> ALPHA_FOG_SHIFT) & 3;
    int       fcn    = mach64->clr_cmp_cntl & 7;
    int       source = (mach64->clr_cmp_cntl >> 24) & 3;
    uint32_t  bits   = (bpp == 4) ? ~0u : ((1u << (bpp * 8)) - 1);
    uint32_t  old    = mach64_3d_vram_read(mach64, addr, bpp);
    uint32_t  out;

    if ((blend == ALPHA_FOG_BLEND) || (do_fog && (blend == ALPHA_FOG_FOG))) {
        rgba_t dst;

        if (blend == ALPHA_FOG_FOG) {
            dst.r = (mach64->dp_frgd_clr >> 16) & 0xff;
            dst.g = (mach64->dp_frgd_clr >> 8) & 0xff;
            dst.b = mach64->dp_frgd_clr & 0xff;
            dst.a = 255;
        } else
            dst = mach64_3d_unpack(ctx, format, old, 0);
        c = mach64_3d_rage2_blend(cntl, c, dst, mach64->rage2c);
    }
    c.a = 0;
    if (format == 2)
        out = ((mach64_3d_clamp8(c.r) >> 5) << 5) | ((mach64_3d_clamp8(c.g) >> 5) << 2) | (mach64_3d_clamp8(c.b) >> 6);
    else
        out = mach64_3d_pack(ctx, dither, format, c, x, y) & bits;
    if (dp_constant)
        out = mach64_3d_dp_select_source(mach64->dp_src, mach64->dp_bkgd_clr, mach64->dp_frgd_clr, out) & bits;
    if ((source == 0) && mach64_3d_rage2_key_inhibits(mach64, fcn, old, bits))
        return;
    if ((source == 1) && mach64_3d_rage2_key_inhibits(mach64, fcn, out, bits))
        return;
    out = mach64_scaler_mix(out, old, (mach64->dp_mix >> 16) & 0x1f) & bits;
    mach64_3d_vram_write(mach64, addr, (old & ~mach64->write_mask) | (out & mach64->write_mask), bpp);
    if (z_write)
        mach64_3d_vram_write(mach64, z_addr, depth, 2);
}

/* A pixel of a row at x, y: its source, Z test, blend and write. */
static inline void
mach64_3d_draw_pixel(mach64_3d_t *ctx, const mach64_3d_rows_job_t *job, mach64_3d_dither_t *dither, uint32_t addr, uint32_t z_addr,
                     int x, int y, rgba_t shade, int64_t z, int64_t s, int64_t t, int64_t dsdx, int64_t dtdx, int64_t dsdy, int64_t dtdy)
{
    mach64_t                *mach64 = ctx->mach64;
    const mach64_3d_dst_t   *dst    = &job->dst;
    const mach64_3d_pixel_t *px     = &job->px;
    rgba_t                   src;
    uint16_t                 depth = 0;
    int                      draw  = mach64_3d_pixel_source(ctx, px, shade, s, t, dsdx, dtdx, dsdy, dtdy, &src);

    if (draw && px->z_enabled) {
        depth = mach64_3d_s16_12_depth_sat(z, px->rage2);
        draw  = mach64_3d_z_test(depth, mach64_3d_vram_read16(mach64, z_addr), (px->z_cntl >> Z_TEST_SHIFT) & 7);
    }
    if (!draw)
        return;
    if (px->rage2) {
        mach64_3d_rage2_output(ctx, dither, x, y, src, depth, dst->format, dst->bpp, addr, z_addr, px->z_write, 0, job->dp_constant);
        return;
    }
    {
        uint32_t raw        = 0;
        int      raw_source = 0;

        if (px->alpha_fog == ALPHA_FOG_BLEND) {
            rgba_t old = mach64_3d_read_dst(ctx, addr, dst->format);

            src = mach64_3d_blend(px->cntl, src, old);
        }
        if (job->dp_constant) {
            raw        = mach64_3d_dp_select_source(mach64->dp_src, mach64->dp_bkgd_clr, mach64->dp_frgd_clr,
                                                    mach64_3d_pack(ctx, dither, dst->format, src, x, y));
            src        = mach64_3d_unpack(ctx, dst->format, raw, 0);
            raw_source = 1;
        }
        if (px->dst_compare &&
            mach64_3d_destination_compare_inhibits(mach64->clr_cmp_cntl, mach64->clr_cmp_clr, mach64->clr_cmp_mask,
                                                   mach64_3d_vram_read(mach64, addr, dst->bpp), px->dst_compare_mask))
            draw = 0;
        if (draw) {
            if (raw_source)
                mach64_3d_write_dst_raw(ctx, addr, dst->format, raw);
            else
                mach64_3d_write_dst(ctx, dither, addr, dst->format, src, x, y);
            if (px->z_write)
                mach64_3d_vram_write(mach64, z_addr, depth, 2);
        }
    }
}

/* The pixels of a row, from its leading edge's interpolators. */
static void
mach64_3d_draw_row(mach64_3d_t *ctx, const mach64_3d_rows_job_t *job, const mach64_3d_row_t *row, mach64_3d_dither_t *dither)
{
    const mach64_3d_dst_t    *dst      = &job->dst;
    const mach64_3d_pixel_t  *px       = &job->px;
    const mach64_3d_interp_t *p        = &job->p;
    int                       lead_dir = job->lead_dir;
    int                       y        = row->y;

    /* The interpolators at the first pixel, which is n steps along
       DST_X_DIR from the leading edge. */
    int      n      = (row->first - row->lead) * lead_dir;
    int64_t  r      = row->r + p->rx * n;
    int64_t  g      = row->g + p->gx * n;
    int64_t  b      = row->b + p->bx * n;
    int64_t  a      = row->a + p->ax * n;
    int64_t  z      = row->z + p->zx * n;
    int64_t  s      = 0;
    int64_t  t      = 0;
    int64_t  dsdx   = 0;
    int64_t  dtdx   = 0;
    int64_t  dsdy   = 0;
    int64_t  dtdy   = 0;
    uint32_t addr   = dst->base + (y * dst->pitch + row->first) * dst->bpp;
    uint32_t z_addr = px->z_enabled ? (job->z_base + (y * job->z_pitch + row->first) * 2) : 0;

    if (px->textured) {
        s    = mach64_3d_quad_at(row->s, row->sxi, p->sx2, n);
        t    = mach64_3d_quad_at(row->t, row->txi, p->tx2, n);
        dsdx = mach64_3d_quad_step(row->sxi, p->sx2, n, lead_dir);
        dtdx = mach64_3d_quad_step(row->txi, p->tx2, n, lead_dir);
        dsdy = row->syi + n * p->sxy2;
        dtdy = row->tyi + n * p->txy2;
    }

    for (int x = row->first; x < row->end; x++) {
        rgba_t shade = { mach64_3d_s8_12_color(r), mach64_3d_s8_12_color(g), mach64_3d_s8_12_color(b), mach64_3d_s8_12_color(a) };

        mach64_3d_draw_pixel(ctx, job, dither, addr, z_addr, x, y, shade, z, s, t, dsdx, dtdx, dsdy, dtdy);

        addr += dst->bpp;
        if (px->z_enabled)
            z_addr += 2;
        r += p->rx * lead_dir;
        g += p->gx * lead_dir;
        b += p->bx * lead_dir;
        a += p->ax * lead_dir;
        z += p->zx * lead_dir;
        if (px->textured) {
            s += dsdx;
            t += dtdx;
            dsdx += p->sx2;
            dtdx += p->tx2;
            dsdy += p->sxy2 * lead_dir;
            dtdy += p->txy2 * lead_dir;
        }
    }
}

/*
 * A row of the Rage II family, walked as real II+DVD and PCI IIC cards walk
 * it: from the leading edge in the fill direction, first-order S/T increments
 * without their low 5 bits, spans running against the increments starting at
 * X_INC2 + ~XINC, and the row's Y increment stepping by +/-(XY_INC2 & ~127)
 * per pixel for the mip level. Colors and Z clamp at both ends. The dither
 * carry is kept per span (see mach64_3d_quantize_rage2_diffuse).
 */
static void
mach64_3d_draw_row_rage2(mach64_3d_t *ctx, const mach64_3d_rows_job_t *job, const mach64_3d_row_t *row, mach64_3d_dither_t *dither)
{
    const mach64_3d_dst_t    *dst      = &job->dst;
    const mach64_3d_pixel_t  *px       = &job->px;
    const mach64_3d_interp_t *p        = &job->p;
    int                       lead_dir = job->lead_dir;
    int                       dir      = job->fill_dir;
    int                       step     = dir * lead_dir; /* along DST_X_DIR a pixel */
    int                       y        = row->y;
    int                       x        = (dir > 0) ? row->first : (row->end - 1);
    int                       n        = (x - row->lead) * lead_dir;
    int                       steps    = n * step; /* pixels skipped from lead in fill dir */
    int64_t                   r        = row->r + p->rx * n;
    int64_t                   g        = row->g + p->gx * n;
    int64_t                   b        = row->b + p->bx * n;
    int64_t                   a        = row->a + p->ax * n;
    int64_t                   z        = row->z + p->zx * n;
    int64_t                   s        = row->s;
    int64_t                   sxi      = row->sxi;
    int64_t                   sd       = row->syi;
    int64_t                   t        = row->t;
    int64_t                   txi      = row->txi;
    int64_t                   td       = row->tyi;
    int64_t                   sxy      = step * (p->sxy2 & ~(int64_t) 127);
    int64_t                   txy      = step * (p->txy2 & ~(int64_t) 127);
    int32_t                   addr_step = dir * dst->bpp;
    uint32_t                  addr      = dst->base + (y * dst->pitch + x) * dst->bpp;
    uint32_t                  z_addr    = px->z_enabled ? (job->z_base + (y * job->z_pitch + x) * 2) : 0;

    if (px->textured) {
        if (step < 0) {
            sxi = p->sx2 + ~sxi;
            txi = p->tx2 + ~txi;
            sd += sxy;
            td += txy;
        }
        for (int k = 0; k < steps; k++) {
            sd += sxy;
            td += txy;
            s += sxi & p->st_mask;
            sxi += p->sx2;
            t += txi & p->st_mask;
            txi += p->tx2;
        }
    }
    dither->err[0] = dither->err[1] = dither->err[2] = 0;

    for (int i = row->end - row->first; i > 0; i--) {
        rgba_t shade = { mach64_3d_s8_12_color_sat(r, 1), mach64_3d_s8_12_color_sat(g, 1), mach64_3d_s8_12_color_sat(b, 1),
                         mach64_3d_s8_12_color_sat(a, 1) };

        mach64_3d_draw_pixel(ctx, job, dither, addr, z_addr, x, y, shade, z, s, t, sxi, txi, sd, td);

        x += dir;
        addr += (uint32_t) addr_step;
        if (px->z_enabled)
            z_addr += (uint32_t) (dir * 2);
        r += p->rx * step;
        g += p->gx * step;
        b += p->bx * step;
        a += p->ax * step;
        z += p->zx * step;
        if (px->textured) {
            sd += sxy;
            td += txy;
            s += sxi & p->st_mask;
            sxi += p->sx2;
            t += txi & p->st_mask;
            txi += p->tx2;
        }
    }
}

static inline void
mach64_3d_draw_job_row(mach64_3d_t *ctx, const mach64_3d_rows_job_t *job, const mach64_3d_row_t *row, mach64_3d_dither_t *dither)
{
    if (job->px.rage2)
        mach64_3d_draw_row_rage2(ctx, job, row, dither);
    else
        mach64_3d_draw_row(ctx, job, row, dither);
}

/* Whether two runs of video memory share a byte, each wrapping at its end
   as the frame buffer does. */
static int
mach64_3d_ranges_overlap(uint64_t a, uint64_t a_len, uint64_t b, uint64_t b_len, uint64_t size)
{
    uint64_t a_to_b;
    uint64_t b_to_a;

    if ((size & (size - 1)) == 0) {
        a &= size - 1;
        b &= size - 1;
    } else {
        a %= size;
        b %= size;
    }
    a_to_b = (b >= a) ? (b - a) : (b + size - a);
    b_to_a = (a >= b) ? (a - b) : (a + size - b);
    return (a_to_b < a_len) || (b_to_a < b_len);
}

/* Fewer pixels than this are drawn by the emulation thread alone. */
#define MACH64_3D_SHARED_PIXELS 1024

/*
 * Whether the rows may be drawn by several threads at once, which needs no
 * row to read what another writes. The X error diffusion runs on from row
 * to row. Rows of the destination or the Z buffer meet only if they wrap
 * around video memory, or a span is wider than the Z buffer's pitch; the
 * destination, the Z buffer and the texture must not share memory either.
 */
static int
mach64_3d_rows_shared(mach64_3d_t *ctx, const mach64_3d_rows_job_t *job, uint32_t pixels)
{
    uint64_t size  = (uint64_t) ctx->mach64->vram_mask + 1;
    int      y_min = ctx->rows[0].y;
    int      y_max = ctx->rows[0].y;
    int      x_min = ctx->rows[0].first;
    int      x_max = ctx->rows[0].end;
    uint64_t dst_start;
    uint64_t dst_len;
    uint64_t z_start = 0;
    uint64_t z_len   = 0;

    if ((ctx->threads < 2) || (job->nrows < 2) || (pixels < MACH64_3D_SHARED_PIXELS))
        return 0;
    /* The Rage II family intentionally keeps the carry per span so rows can
       still be shared across threads (see mach64_3d_quantize_rage2_diffuse). */
    if ((job->px.cntl & DITHER_EN) && !(job->px.cntl & SCALE_DITHER) && !job->px.rage2)
        return 0;

    for (int i = 1; i < job->nrows; i++) {
        const mach64_3d_row_t *row = &ctx->rows[i];

        y_min = (row->y < y_min) ? row->y : y_min;
        y_max = (row->y > y_max) ? row->y : y_max;
        x_min = (row->first < x_min) ? row->first : x_min;
        x_max = (row->end > x_max) ? row->end : x_max;
    }
    /* A Rage II+ row past either end of the pitch runs into the next. */
    if ((y_min < 0) || (x_min < 0) || (x_max > job->dst.pitch))
        return 0;

    dst_start = job->dst.base + ((uint64_t) y_min * job->dst.pitch + x_min) * job->dst.bpp;
    dst_len   = ((uint64_t) (y_max - y_min) * job->dst.pitch + (x_max - x_min)) * job->dst.bpp;
    if (dst_len >= size)
        return 0;
    if (job->px.z_enabled) {
        if (x_max > job->z_pitch)
            return 0;
        z_start = job->z_base + ((uint64_t) y_min * job->z_pitch + x_min) * 2;
        z_len   = ((uint64_t) (y_max - y_min) * job->z_pitch + (x_max - x_min)) * 2;
        if ((z_len >= size) || mach64_3d_ranges_overlap(dst_start, dst_len, z_start, z_len, size))
            return 0;
    }
    if (job->px.textured) {
        int levels = (job->px.cntl & MIP_MAP_DISABLE) ? 0 : job->px.texture[0].max_lod;

        for (int lod = 0; lod <= levels; lod++) {
            const mach64_3d_texture_t *map = &job->px.texture[lod];
            uint64_t                   len;

            if (map->pitch_lines)
                return 0;
            len = ((uint64_t) map->width << map->height_log2) * map->bpp + 4;

            if ((len >= size) || mach64_3d_ranges_overlap(map->base, len, dst_start, dst_len, size) ||
                (job->px.z_write && mach64_3d_ranges_overlap(map->base, len, z_start, z_len, size)))
                return 0;
        }
    }
    return 1;
}

/* A short wait in a spin loop. */
static inline void
mach64_3d_pause(void)
{
#if defined(__i386__) || defined(__x86_64__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    __asm__ __volatile__("yield");
#endif
}

/*
 * A helper draws its rows of each batch. Batches of a scene come close
 * together, so it spins a while for the next one before it sleeps; whoever
 * hands one out wakes the helpers found sleeping. A helper flags itself
 * sleeping before it looks at the batch count a last time, so either it
 * sees the new batch or the batch's maker sees it asleep.
 */
static void
mach64_3d_helper_thread(void *param)
{
    mach64_3d_helper_t *helper = (mach64_3d_helper_t *) param;
    mach64_3d_t        *ctx    = helper->ctx;
    unsigned            seen   = helper->seen;

    for (;;) {
        uint64_t start = plat_timer_read();

        while (atomic_load(&ctx->job_gen) == seen) {
            if ((plat_timer_read() - start) < ctx->spin_ticks) {
                mach64_3d_pause();
                continue;
            }
            atomic_store(&helper->sleeping, 1);
            if (atomic_load(&ctx->job_gen) == seen) {
                thread_wait_event(helper->go, -1);
                thread_reset_event(helper->go); /* the Unix events stay set */
            }
            atomic_store(&helper->sleeping, 0);
            start = plat_timer_read();
        }
        seen = atomic_load(&ctx->job_gen);
        if (ctx->helpers_quit)
            break;
        if (ctx->rp_job)
            mach64_rp_draw_spans(ctx, ctx->rp_job, helper->index, ctx->job_threads, &helper->dither, &helper->agp);
        else {
            for (int i = helper->index; i < ctx->job->nrows; i += ctx->job_threads)
                mach64_3d_draw_job_row(ctx, ctx->job, &ctx->rows[i], &helper->dither);
        }
        atomic_fetch_sub(&ctx->job_left, 1);
    }
}

static void
mach64_3d_helpers_make(mach64_3d_t *ctx)
{
    ctx->spin_ticks = timer_freq / 5000; /* 200 us */
    for (int i = 0; i < (ctx->threads - 1); i++) {
        mach64_3d_helper_t *helper = &ctx->helpers[i];

        helper->ctx    = ctx;
        helper->index  = i + 1;
        helper->seen   = atomic_load(&ctx->job_gen);
        helper->go     = thread_create_event();
        helper->thread = thread_create(mach64_3d_helper_thread, helper);
    }
    ctx->helpers_made = 1;
}

/* Hands the helpers a batch: job, job_threads and their dither copies are
   set before the count moves on. */
static void
mach64_3d_helpers_start(mach64_3d_t *ctx)
{
    atomic_store(&ctx->job_left, ctx->job_threads - 1);
    atomic_fetch_add(&ctx->job_gen, 1);
    for (int i = 0; i < (ctx->job_threads - 1); i++) {
        if (atomic_load(&ctx->helpers[i].sleeping))
            thread_set_event(ctx->helpers[i].go);
    }
}

static void
mach64_3d_helpers_close(mach64_3d_t *ctx)
{
    if (!ctx->helpers_made)
        return;
    ctx->helpers_quit = 1;
    atomic_fetch_add(&ctx->job_gen, 1);
    for (int i = 0; i < (ctx->threads - 1); i++) {
        thread_set_event(ctx->helpers[i].go);
        thread_wait(ctx->helpers[i].thread);
        thread_destroy_event(ctx->helpers[i].go);
    }
    ctx->helpers_made = 0;
}

/*
 * The rows walked so far. Shared among the threads, each draws every
 * threads-th row; the helpers dither on copies, as no X error diffusion
 * runs then, and a pixel any of them packs without dithering ends the
 * diffusion state as one packed by this thread would.
 */
static void
mach64_3d_draw_rows(mach64_3d_t *ctx, const mach64_3d_rows_job_t *job, uint32_t pixels)
{
    mach64_3d_dither_t own;
    int                threads = ctx->threads;

    if (!mach64_3d_rows_shared(ctx, job, pixels)) {
        for (int i = 0; i < job->nrows; i++)
            mach64_3d_draw_job_row(ctx, job, &ctx->rows[i], &ctx->dither);
        return;
    }

    if (!ctx->helpers_made)
        mach64_3d_helpers_make(ctx);
    ctx->job         = job;
    ctx->rp_job      = NULL;
    ctx->job_threads = threads;
    for (int i = 0; i < (threads - 1); i++)
        ctx->helpers[i].dither = ctx->dither;
    mach64_3d_helpers_start(ctx);

    own = ctx->dither;
    for (int i = 0; i < job->nrows; i += threads)
        mach64_3d_draw_job_row(ctx, job, &ctx->rows[i], &own);
    while (atomic_load(&ctx->job_left))
        mach64_3d_pause();

    for (int i = 0; i < (threads - 1); i++) {
        if (!ctx->helpers[i].dither.valid)
            own.valid = 0;
    }
    ctx->dither.valid = own.valid;
}

static void
mach64_3d_interp_store(mach64_3d_t *ctx, const mach64_3d_interp_t *p)
{
    ctx->regs[RED_START >> 2]    = mach64_3d_s8_12_encode(p->r);
    ctx->regs[GREEN_START >> 2]  = mach64_3d_s8_12_encode(p->g);
    ctx->regs[BLUE_START >> 2]   = mach64_3d_s8_12_encode(p->b);
    ctx->regs[ALPHA_START >> 2]  = mach64_3d_s8_12_encode(p->a);
    ctx->regs[Z_START >> 2]      = mach64_3d_s16_12_encode(p->z);
    ctx->regs[S_START >> 2]      = p->s;
    ctx->regs[S_Y_INC >> 2]      = p->syi;
    ctx->regs[S_XINC_START >> 2] = p->sxi;
    ctx->regs[T_START >> 2]      = p->t;
    ctx->regs[T_Y_INC >> 2]      = p->tyi;
    ctx->regs[T_XINC_START >> 2] = p->txi;
    ctx->tex_hidden              = TEX_HIDDEN_ALL;
}

/*
 * A trapezoid (DST_BRES_LNTH with DRAW_TRAP): the leading edge is DST_Y_X's
 * walker with the 2D engine's error terms, the trailing edge its own one
 * from TRAIL_BRES_*. A triangle is two trapezoids sharing the leading edge.
 * The edges are walked first, a batch of rows at a time, and the rows then
 * drawn, by more than one thread when they are many.
 */
static void
mach64_3d_draw_trapezoid(mach64_3d_t *ctx, uint32_t cmd)
{
    mach64_t            *mach64 = ctx->mach64;
    uint32_t             cntl   = ctx->regs[SCALE_3D_CNTL >> 2];
    int                  fcn    = (cntl >> SCALE_3D_FCN_SHIFT) & 3;
    int                  len    = cmd & 0x7fff;
    int                  lead;
    int                  trail;
    int                  y;
    int                  lead_err;
    int                  trail_err;
    int                  lead_inc   = mach64_3d_sign_extend(mach64->dst_bres_inc, 18);
    int                  lead_dec   = mach64_3d_sign_extend(mach64->dst_bres_dec, 18);
    int                  trail_inc  = mach64_3d_sign_extend(ctx->regs[TRAIL_BRES_INC >> 2], 18);
    int                  trail_dec  = mach64_3d_sign_extend(ctx->regs[TRAIL_BRES_DEC >> 2], 18);
    int                  y_dir      = (mach64->dst_cntl & DST_Y_DIR) ? 1 : -1;
    int                  lead_dir   = (mach64->dst_cntl & DST_X_DIR) ? 1 : -1;
    int                  trail_dir  = (mach64->dst_cntl & TRAIL_X_DIR) ? 1 : -1;
    int                  fill_l2r   = !!(mach64->dst_cntl & TRAP_FILL_DIR);
    int                  lead_zneg  = !!(mach64->dst_cntl & DST_BRES_SIGN);
    int                  trail_zneg = !!(mach64->dst_cntl & TRAIL_BRES_SIGN);
    int                  rage2      = mach64_rage2_family(mach64);
    uint32_t             z_off_pitch;
    int                  initial_steps;
    uint32_t             batch = 0;
    mach64_3d_rows_job_t job;
    mach64_3d_interp_t  *p = &job.p;

    if (!len || !fcn || !mach64_3d_bytes_per_pixel(mach64_3d_dst_format(mach64)))
        return;
    if ((fcn == FCN_TEXTURE) && !mach64_3d_bytes_per_pixel(mach64_3d_src_format(mach64)))
        return;
    /* The Rage II family has no ARGB4444 destination: a real II+DVD's 3D
       engine stalls on one (until an engine reset), drawing nothing. */
    if (rage2 && (mach64_3d_dst_format(mach64) == 15))
        return;

    lead = mach64_3d_sign_extend(mach64->dst_y_x >> 16, 13);
    y    = mach64_3d_sign_extend(mach64->dst_y_x, 15);

    /* TRAIL_X loads with bit 31 of the command, else it is where the last
       trapezoid left it (VT/RAGE RRG 4-46). */
    if ((cmd & LINE_DIS) || !ctx->trail_valid) {
        ctx->trail_x     = mach64_3d_sign_extend(cmd >> 16, 13);
        ctx->trail_valid = 1;
    }
    trail     = ctx->trail_x;
    /* The leading and trailing Bresenham fields are signed 18-bit values,
       just as for lines. Reserved high bits must not change an edge's
       slope or turn a zero-extended negative error into an initial X walk. */
    lead_err  = mach64_3d_sign_extend(mach64->dst_bres_err, 18);
    trail_err = mach64_3d_sign_extend(ctx->regs[TRAIL_BRES_ERR >> 2], 18);

    if (!mach64_3d_dst_init(mach64, &job.dst))
        return;
    z_off_pitch = ctx->regs[Z_OFF_PITCH >> 2];
    job.z_base  = (z_off_pitch & 0xfffff) << 3;
    job.z_pitch = ((z_off_pitch >> 22) & 0x3ff) << 3;
    job.nrows   = 0;
    job.lead_dir = lead_dir;
    job.fill_dir = fill_l2r ? 1 : -1;
    mach64_3d_pixel_init(ctx, &job.dst, job.z_pitch, &job.px);
    mach64_3d_interp_load(ctx, p);

    /* DP_MONO_SRC always one with DP_FRGD_SRC a constant color: the data
       path takes that color instead of the 3D one. */
    job.dp_constant = (((mach64->dp_src >> 16) & 3) == MONO_SRC_1) && ((((mach64->dp_src >> 8) & 7) == SRC_BG) || (((mach64->dp_src >> 8) & 7) == SRC_FG));

    /*
     * ATI's HAL leaves a positive starting error for the walkers to take up
     * (ATI3DCIF 4.03.2510 takes these X steps in software for older chips):
     * take them before the first span, without INC or a Y step. START may
     * be a point outside the triangle; the field wraps on the way to the
     * edge rather than clamping.
     */
    if (rage2) {
        initial_steps = (lead_dec < 0) ? mach64_3d_edge_step_rage2(&lead, &lead_err, 0, lead_dec, lead_dir, lead_zneg) : 0;
        if (trail_dec < 0)
            mach64_3d_edge_step_rage2(&trail, &trail_err, 0, trail_dec, trail_dir, trail_zneg);
    } else {
        initial_steps = (lead_dec < 0) ? mach64_3d_edge_step(&lead, &lead_err, 0, lead_dec, lead_dir, lead_zneg) : 0;
        if (initial_steps < 0)
            initial_steps = -initial_steps;
        if (trail_dec < 0)
            mach64_3d_edge_step(&trail, &trail_err, 0, trail_dec, trail_dir, trail_zneg);
    }
    if (initial_steps) {
        p->r = mach64_3d_s8_12_decode((uint32_t) (p->r + p->rx * initial_steps));
        p->g = mach64_3d_s8_12_decode((uint32_t) (p->g + p->gx * initial_steps));
        p->b = mach64_3d_s8_12_decode((uint32_t) (p->b + p->bx * initial_steps));
        p->a = mach64_3d_s8_12_decode((uint32_t) (p->a + p->ax * initial_steps));
        p->z = mach64_3d_s16_12_decode((uint32_t) (p->z + p->zx * initial_steps));
        if (rage2) {
            for (int step = 0; step < initial_steps; step++) {
                p->syi += p->sxy2;
                p->tyi += p->txy2;
            }
            mach64_3d_st_walk(&p->s, &p->sxi, p->sx2, p->st_mask, initial_steps);
            mach64_3d_st_walk(&p->t, &p->txi, p->tx2, p->st_mask, initial_steps);
        } else {
            p->s = mach64_3d_quad_at(p->s, p->sxi, p->sx2, initial_steps);
            p->sxi += p->sx2 * initial_steps;
            p->syi += p->sxy2 * initial_steps;
            p->t = mach64_3d_quad_at(p->t, p->txi, p->tx2, initial_steps);
            p->txi += p->tx2 * initial_steps;
            p->tyi += p->txy2 * initial_steps;
        }
    }

    for (int i = 0; i < len; i++) {
        int first[2];
        int end[2];
        int from[2] = { lead, lead };
        int pieces  = 0;
        int lead_steps;

        if ((y >= job.dst.top) && (y <= job.dst.bottom)) {
            if (rage2)
                pieces = mach64_3d_rage2_spans(lead, trail, fill_l2r, job.dst.left, job.dst.right, first, end, from);
            else
                pieces = mach64_3d_trapezoid_clip_span(lead, trail, fill_l2r, job.dst.left, job.dst.right, &first[0], &end[0]);
        }
        for (int piece = 0; piece < pieces; piece++) {
            mach64_3d_row_t *row = &ctx->rows[job.nrows++];

            row->y     = y;
            row->lead  = from[piece];
            row->first = first[piece];
            row->end   = end[piece];
            row->r     = p->r;
            row->g     = p->g;
            row->b     = p->b;
            row->a     = p->a;
            row->z     = p->z;
            row->s     = p->s;
            row->sxi   = p->sxi;
            row->syi   = p->syi;
            row->t     = p->t;
            row->txi   = p->txi;
            row->tyi   = p->tyi;
            batch += end[piece] - first[piece];
            if (job.nrows == MACH64_3D_ROWS) {
                mach64_3d_draw_rows(ctx, &job, batch);
                job.nrows = 0;
                batch     = 0;
            }
        }

        /* Down a scan line: on the Rage II family, when the span fills in the
           direction the leading edge steps, the X steps come before the Y step
           (visible with the dropped low 5 bits of S/T increments). */
        if (rage2) {
            lead_steps = mach64_3d_edge_step_rage2(&lead, &lead_err, lead_inc, lead_dec, lead_dir, lead_zneg);
            mach64_3d_edge_step_rage2(&trail, &trail_err, trail_inc, trail_dec, trail_dir, trail_zneg);
        } else {
            lead_steps = mach64_3d_edge_step(&lead, &lead_err, lead_inc, lead_dec, lead_dir, lead_zneg);
            if (lead_steps < 0)
                lead_steps = -lead_steps;
            mach64_3d_edge_step(&trail, &trail_err, trail_inc, trail_dec, trail_dir, trail_zneg);
        }
        {
            int late = rage2 && (lead_dir == job.fill_dir);

            if (!late)
                mach64_3d_interp_step_y(p);
            for (int step = 0; step < lead_steps; step++)
                mach64_3d_interp_step_x(p);
            if (late)
                mach64_3d_interp_step_y(p);
        }
        y += y_dir;
        if (rage2)
            y = mach64_3d_sign_extend((uint32_t) y, 15);
    }
    if (job.nrows)
        mach64_3d_draw_rows(ctx, &job, batch);

    /*
     * The edges and interpolators are live registers, like a line's DST_Y_X:
     * the HAL draws a triangle's second trapezoid with a new TRAIL_X and
     * DST_Y_X left where the first one ended.
     */
    mach64->dst_y_x                = ((lead & 0x1fff) << 16) | (y & 0x7fff);
    mach64->dst_bres_err           = lead_err;
    ctx->trail_x                   = trail;
    ctx->regs[TRAIL_BRES_ERR >> 2] = trail_err;
    mach64_3d_interp_store(ctx, p);
}

/*
 * 3D lines. DP_SRC's foreground source 5 is the scaler or 3D data: an
 * ordinary Bresenham line, colored by the interpolators (SCALE_3D_FCN 3) or
 * the texture (2). The Windows 95 HAL draws wireframe edges and points so.
 * Lines that are not shading or texturing, polygon outlines and the scaler
 * stay with the 2D engine.
 */
static int
mach64_3d_is_line(mach64_3d_t *ctx, uint32_t cmd)
{
    mach64_t *mach64 = ctx->mach64;
    unsigned  fcn    = (ctx->regs[SCALE_3D_CNTL >> 2] >> SCALE_3D_FCN_SHIFT) & 3;

    if ((cmd & DRAW_TRAP) || (mach64->dst_cntl & DST_POLYGON_EN))
        return 0;
    return ((fcn == FCN_TEXTURE) || (fcn == FCN_SHADE)) && (((mach64->dp_src >> 16) & 3) == MONO_SRC_1) && (((mach64->dp_src >> 8) & 7) == SRC_3D);
}

/*
 * The tie of a zero error: DST_BRES_SIGN, or with BRES_SIGN_AUTO positive
 * for an X-major line going up the screen (DST_Y_DIR 0) or a Y-major one
 * going left (DST_X_DIR 0), negative the other way. Connected line strips
 * join on it.
 */
static int
mach64_3d_line_zero_negative(const mach64_t *mach64, int y_major)
{
    if (!(mach64->dst_cntl & BRES_SIGN_AUTO))
        return !!(mach64->dst_cntl & DST_BRES_SIGN);
    if (y_major)
        return !!(mach64->dst_cntl & DST_X_DIR);
    return !!(mach64->dst_cntl & DST_Y_DIR);
}

static void
mach64_3d_draw_line(mach64_3d_t *ctx, uint32_t cmd)
{
    mach64_t          *mach64  = ctx->mach64;
    int                len     = cmd & 0x7fff;
    int                x       = mach64_3d_sign_extend(mach64->dst_y_x >> 16, 13);
    int                y       = mach64_3d_sign_extend(mach64->dst_y_x, 15);
    int                x_dir   = (mach64->dst_cntl & DST_X_DIR) ? 1 : -1;
    int                y_dir   = (mach64->dst_cntl & DST_Y_DIR) ? 1 : -1;
    int                y_major = !!(mach64->dst_cntl & DST_Y_MAJOR);
    int                zneg    = mach64_3d_line_zero_negative(mach64, y_major);
    int                err     = mach64_3d_sign_extend(mach64->dst_bres_err, 18);
    int                inc     = mach64_3d_sign_extend(mach64->dst_bres_inc, 18);
    int                dec     = mach64_3d_sign_extend(mach64->dst_bres_dec, 18);
    uint32_t           z_off_pitch;
    uint32_t           z_base;
    int                z_pitch;
    mach64_3d_dst_t    dst;
    mach64_3d_pixel_t  px;
    mach64_3d_interp_t p;

    /* LINE_DIS loads the line without drawing it. */
    if (cmd & LINE_DIS)
        return;

    /* Without a pixel type the line draws nothing, as for a trapezoid. */
    if (!len || !mach64_3d_bytes_per_pixel(mach64_3d_dst_format(mach64)))
        return;
    if (mach64_rage2_family(mach64) && (mach64_3d_dst_format(mach64) == 15))
        return;
    if ((((ctx->regs[SCALE_3D_CNTL >> 2] >> SCALE_3D_FCN_SHIFT) & 3) == FCN_TEXTURE) && !mach64_3d_bytes_per_pixel(mach64_3d_src_format(mach64)))
        return;
    if (!mach64_3d_dst_init(mach64, &dst))
        return;

    z_off_pitch = ctx->regs[Z_OFF_PITCH >> 2];
    z_base      = (z_off_pitch & 0xfffff) << 3;
    z_pitch     = ((z_off_pitch >> 22) & 0x3ff) << 3;
    mach64_3d_pixel_init(ctx, &dst, z_pitch, &px);
    mach64_3d_interp_load(ctx, &p);
    /* A line is one span to the Rage II family's per-span dither carry;
       BRES_SIGN_AUTO is not kept and ERR starts with INC added. */
    if (px.rage2) {
        zneg = !!(mach64->dst_cntl & DST_BRES_SIGN);
        err  = mach64_3d_sign_extend((uint32_t) (mach64->dst_bres_err + inc), 18);
        ctx->dither.err[0] = ctx->dither.err[1] = ctx->dither.err[2] = 0;
    }

    for (int i = 0; i < len; i++) {
        /* DST_LAST_PEL draws the last pixel. */
        int draw = ((i < (len - 1)) || (mach64->dst_cntl & DST_LAST_PEL)) && (x >= dst.left) && (x <= dst.right) && (y >= dst.top) && (y <= dst.bottom);

        if (draw) {
            uint32_t addr   = dst.base + (y * dst.pitch + x) * dst.bpp;
            uint32_t z_addr = 0;
            uint16_t depth  = 0;
            rgba_t   shade  = { mach64_3d_s8_12_color_sat(p.r, px.rage2), mach64_3d_s8_12_color_sat(p.g, px.rage2),
                                mach64_3d_s8_12_color_sat(p.b, px.rage2), mach64_3d_s8_12_color_sat(p.a, px.rage2) };
            rgba_t   src;

            draw = mach64_3d_pixel_source(ctx, &px, shade, p.s, p.t, p.sxi, p.txi, p.syi, p.tyi, &src);
            if (draw && px.z_enabled) {
                if (!px.rage2 && ((x < 0) || (x >= z_pitch) || (y < 0)))
                    draw = 0;
                else {
                    z_addr = z_base + (y * z_pitch + x) * 2;
                    depth  = mach64_3d_s16_12_depth_sat(p.z, px.rage2);
                    draw   = mach64_3d_z_test(depth, mach64_3d_vram_read16(mach64, z_addr), (px.z_cntl >> Z_TEST_SHIFT) & 7);
                }
            }
            if (draw) {
                if (px.rage2)
                    mach64_3d_rage2_output(ctx, &ctx->dither, x, y, src, depth, dst.format, dst.bpp, addr, z_addr, px.z_write, 0, 0);
                else {
                    if (px.alpha_fog == ALPHA_FOG_BLEND) {
                        rgba_t old = mach64_3d_read_dst(ctx, addr, dst.format);

                        src = mach64_3d_blend(px.cntl, src, old);
                    }
                    if (px.dst_compare &&
                        mach64_3d_destination_compare_inhibits(mach64->clr_cmp_cntl, mach64->clr_cmp_clr, mach64->clr_cmp_mask,
                                                               mach64_3d_vram_read(mach64, addr, dst.bpp), px.dst_compare_mask))
                        draw = 0;
                    if (draw) {
                        mach64_3d_write_dst(ctx, &ctx->dither, addr, dst.format, src, x, y);
                        if (px.z_write)
                            mach64_3d_vram_write(mach64, z_addr, depth, 2);
                    }
                }
            }
        }

        if (i == (len - 1))
            break;

        if (px.rage2) {
            /* If the error stays positive (or 0 with DST_BRES_SIGN clear)
               after DEC, DEC is added a second time instead of INC. */
            int minor = (err > 0) || ((err == 0) && !zneg);

            err = mach64_3d_sign_extend((uint32_t) (err + (minor ? dec : inc)), 18);
            if (minor)
                err = mach64_3d_sign_extend((uint32_t) (err + (((err > 0) || ((err == 0) && !zneg)) ? dec : inc)), 18);
            if (minor || !y_major) {
                x = mach64_3d_sign_extend((uint32_t) (x + x_dir), 13);
                mach64_3d_interp_step_x(&p);
            }
            if (minor || y_major) {
                y = mach64_3d_sign_extend((uint32_t) (y + y_dir), 15);
                mach64_3d_interp_step_y(&p);
            }
        } else {
            /* The HAL programs the Bresenham terms in accumulator form: INC on
               every major step, DEC as well when the minor axis moves. */
            if (y_major) {
                y += y_dir;
                mach64_3d_interp_step_y(&p);
            } else {
                x += x_dir;
                mach64_3d_interp_step_x(&p);
            }
            err += inc;
            if ((err > 0) || ((err == 0) && !zneg)) {
                err += dec;
                if (y_major) {
                    x += x_dir;
                    mach64_3d_interp_step_x(&p);
                } else {
                    y += y_dir;
                    mach64_3d_interp_step_y(&p);
                }
            }
        }
    }

    /* DST_X/Y end on the last pixel of the line, drawn or not: Windows
       chains connected lines from there. On real Rage II+DVD and PCI IIC
       DST_BRES_ERR and the interpolators hold their values there as well. */
    mach64->dst_y_x = ((x & 0x1fff) << 16) | (y & 0x7fff);
    if (px.rage2) {
        mach64->dst_bres_err = err;
        mach64_3d_interp_store(ctx, &p);
    }
}

/*
 * The front-end scaler (SCALE_3D_FCN 1). The X and Y accumulators keep a
 * 16-bit fraction as stored, the low four bits reserved. ATI's later Rage
 * Pro and derivatives guide describes the Rage II/II+ scaler's filter as 2
 * taps with 4-bit coefficients, where the 1996 register guide says 5 bits;
 * the later book is taken here, the top four fraction bits.
 */
static int
mach64_scaler_accum_pixel(int32_t accumulator)
{
    int pixel = accumulator / 0x10000;

    if ((accumulator < 0) && (accumulator % 0x10000))
        pixel--;
    return pixel;
}

static unsigned
mach64_scaler_accum_fraction4(int32_t accumulator)
{
    return ((uint32_t) accumulator >> 12) & 15;
}

static uint8_t
mach64_scaler_lerp4(uint8_t first, uint8_t second, unsigned coefficient)
{
    coefficient &= 15;
    return (first * (16 - coefficient) + second * coefficient + 8) >> 4;
}

/* Signed U and V (APPLE_YUV_MODE) are interpolated about zero. */
static int
mach64_scaler_lerp4_signed(int first, int second, unsigned coefficient)
{
    int value;

    coefficient &= 15;
    value = first * (int) (16 - coefficient) + second * (int) coefficient;
    if (value >= 0)
        return (value + 8) / 16;
    return -((-value + 8) / 16);
}

/* DP_MIX's functions; 17h averages source and destination. */
static uint32_t
mach64_scaler_mix(uint32_t src, uint32_t dst, unsigned function)
{
    switch (function & 0x1f) {
        case 0x00:
            return ~dst;
        case 0x01:
            return 0;
        case 0x02:
            return 0xffffffff;
        case 0x03:
            return dst;
        case 0x04:
            return ~src;
        case 0x05:
            return src ^ dst;
        case 0x06:
            return ~(src ^ dst);
        case 0x07:
            return src;
        case 0x08:
            return ~(src & dst);
        case 0x09:
            return ~src | dst;
        case 0x0a:
            return src | ~dst;
        case 0x0b:
            return src | dst;
        case 0x0c:
            return src & dst;
        case 0x0d:
            return src & ~dst;
        case 0x0e:
            return ~src & dst;
        case 0x0f:
            return ~(src | dst);
        case 0x17:
            return (src + dst) >> 1;
        default:
            return src;
    }
}

/* The scaler's two YUV 422 types: 11, VYUY 422, pairs of Y0 U Y1 V from
   the low byte up; 12, YVYU 422, pairs of Y0 V Y1 U. */
static int
mach64_scaler_yuv422(int format)
{
    return (format == 11) || (format == 12);
}

/* YUV 422 takes 2 bytes a pixel in the scaler, read in 4-byte pairs. */
static int
mach64_scaler_source_bpp(int format)
{
    if (format == 9)
        return 1;
    return mach64_scaler_yuv422(format) ? 2 : mach64_3d_bytes_per_pixel(format);
}

/* And writes 2 bytes a pixel: its Y and the pair's U or V. */
static int
mach64_scaler_destination_bpp(int format)
{
    if (format == 5)
        return 3;
    if (format == 9)
        return 1;
    return mach64_scaler_yuv422(format) ? 2 : mach64_3d_bytes_per_pixel(format);
}

static int
mach64_scaler_destination_supported(int format)
{
    switch (format) {
        case 2:
        case 3:
        case 4:
        case 5:
        case 6:
        case 7:
        case 8:
        case 9:
        case 11:
        case 12:
        case 15:
            return 1;
        default:
            return 0;
    }
}

static rgba_t
mach64_scaler_read_source(mach64_3d_t *ctx, int format, uint32_t base, uint32_t pitch, int x, int y)
{
    mach64_t *mach64 = ctx->mach64;
    int    bpp   = mach64_scaler_source_bpp(format);
    rgba_t black = { 0, 0, 0, 255 };
    uint32_t addr;
    uint32_t raw;

    if ((bpp != 1) && (bpp != 2) && (bpp != 4))
        return black;
    addr = base + (y * pitch + x) * bpp;
    raw  = mach64_3d_vram_read(mach64, addr, bpp);
    if (mach64->ragepro && format == 8 && (ctx->regs[RP_TEX_CNTL >> 2] & RP_TEX_CACHE_SIZE_SELECT)) {
        /* A cache fill brings in the whole line, including the bytes
           between the scaler's samples (32 source bytes per pixel in
           ATI's palette upload). */
        for (unsigned i = 0; i < 32; i++) {
            uint32_t fetch = (addr & ~31u) + i;
            mach64_3d_texture_palette_cache_byte(ctx, fetch, mach64_3d_vram_read8(mach64, fetch));
        }
    }
    return mach64_3d_unpack(ctx, format, raw, 1);
}

static uint32_t
mach64_scaler_yuyv_pair(mach64_t *mach64, uint32_t base, uint32_t pitch, int pair_x, int y)
{
    return mach64_3d_vram_read32(mach64, base + (y * pitch + pair_x * 2) * 2);
}

static uint8_t
mach64_scaler_yuyv_luma(mach64_t *mach64, uint32_t base, uint32_t pitch, int x, int y)
{
    return mach64_yuyv_y(mach64_scaler_yuyv_pair(mach64, base, pitch, x >> 1, y), x);
}

/* A pair's U and V as stored, by its type's byte order. */
static void
mach64_scaler_yuv422_raw_uv(uint32_t raw, int format, uint8_t *u, uint8_t *v)
{
    *u = (format == 12) ? mach64_yuyv_v(raw) : mach64_yuyv_u(raw);
    *v = (format == 12) ? mach64_yuyv_u(raw) : mach64_yuyv_v(raw);
}

static void
mach64_scaler_yuyv_chroma(mach64_t *mach64, int format, uint32_t base, uint32_t pitch, int pair_x, int y, int signed_uv,
                          int passthrough, int *u, int *v)
{
    uint32_t raw = mach64_scaler_yuyv_pair(mach64, base, pitch, pair_x, y);
    uint8_t  ru;
    uint8_t  rv;

    mach64_scaler_yuv422_raw_uv(raw, format, &ru, &rv);
    *u = passthrough ? ru : mach64_yuv_chroma(ru, signed_uv);
    *v = passthrough ? rv : mach64_yuv_chroma(rv, signed_uv);
}

/*
 * A YUV 422 sample: Y by the X accumulator, U and V by their own one
 * (SCALE_XUV_INC, SCALE_UV_HACC), each filtered over two lines and two
 * samples unless SCALE_PIX_REP replicates the nearest.
 */
static rgba_t
mach64_scaler_sample_yuyv(mach64_3d_t *ctx, int format, int passthrough, uint32_t base, uint32_t pitch, int x, int x_next, int uv_x,
                          int uv_x_next, int y, int y_next, unsigned h_fraction, unsigned uv_fraction, unsigned v_fraction,
                          int replicate)
{
    mach64_t *mach64    = ctx->mach64;
    int       signed_uv = !!(ctx->regs[SCALE_3D_CNTL >> 2] & APPLE_YUV_MODE);
    int       u00;
    int       v00;
    int       luma;
    int       u;
    int       v;

    mach64_scaler_yuyv_chroma(mach64, format, base, pitch, uv_x, y, signed_uv, passthrough, &u00, &v00);
    if (replicate) {
        luma = mach64_scaler_yuyv_luma(mach64, base, pitch, x, y);
        u    = u00;
        v    = v00;
    } else {
        int y00 = mach64_scaler_yuyv_luma(mach64, base, pitch, x, y);
        int y01 = mach64_scaler_yuyv_luma(mach64, base, pitch, x_next, y);
        int y10 = mach64_scaler_yuyv_luma(mach64, base, pitch, x, y_next);
        int y11 = mach64_scaler_yuyv_luma(mach64, base, pitch, x_next, y_next);
        int u01;
        int v01;
        int u10;
        int v10;
        int u11;
        int v11;

        mach64_scaler_yuyv_chroma(mach64, format, base, pitch, uv_x_next, y, signed_uv, passthrough, &u01, &v01);
        mach64_scaler_yuyv_chroma(mach64, format, base, pitch, uv_x, y_next, signed_uv, passthrough, &u10, &v10);
        mach64_scaler_yuyv_chroma(mach64, format, base, pitch, uv_x_next, y_next, signed_uv, passthrough, &u11, &v11);
        luma = mach64_scaler_lerp4(mach64_scaler_lerp4(y00, y10, v_fraction), mach64_scaler_lerp4(y01, y11, v_fraction), h_fraction);
        u    = mach64_scaler_lerp4_signed(mach64_scaler_lerp4_signed(u00, u10, v_fraction),
                                          mach64_scaler_lerp4_signed(u01, u11, v_fraction), uv_fraction);
        v    = mach64_scaler_lerp4_signed(mach64_scaler_lerp4_signed(v00, v10, v_fraction),
                                          mach64_scaler_lerp4_signed(v01, v11, v_fraction), uv_fraction);
    }
    if (passthrough) {
        /* Y, U and V as stored, in the red, green and blue lanes. */
        rgba_t c = { luma, mach64_3d_clamp8(u), mach64_3d_clamp8(v), 255 };

        return c;
    }
    return mach64_3d_yuv_rgba(luma, u, v, 255);
}

/* The source color key (CLR_CMP_SRC 2) on one source pixel. */
static int
mach64_scaler_source_key_inhibits(mach64_3d_t *ctx, int format, uint32_t base, uint32_t pitch, int x, int y)
{
    mach64_t *mach64 = ctx->mach64;
    rgba_t    color;

    if (((mach64->clr_cmp_cntl >> 24) & 3) != 2)
        return 0;

    if (format == 2)
        return mach64_3d_texel_key_match_index(mach64->clr_cmp_cntl, mach64->clr_cmp_clr, mach64->clr_cmp_mask,
                                               mach64_3d_texture_palette_texel_index(mach64->dp_pix_width,
                                                                                     mach64_3d_vram_read8(mach64, base + y * pitch + x)));

    if (mach64_scaler_yuv422(format)) {
        uint32_t raw       = mach64_scaler_yuyv_pair(mach64, base, pitch, x >> 1, y);
        int      signed_uv = !!(ctx->regs[SCALE_3D_CNTL >> 2] & APPLE_YUV_MODE);
        uint8_t  u;
        uint8_t  v;

        mach64_scaler_yuv422_raw_uv(raw, format, &u, &v);
        color = mach64_3d_yuv_rgba(mach64_yuyv_y(raw, x), mach64_yuv_chroma(u, signed_uv), mach64_yuv_chroma(v, signed_uv), 255);
    } else
        color = mach64_scaler_read_source(ctx, format, base, pitch, x, y);

    return mach64_3d_texel_key_match(mach64->clr_cmp_cntl, mach64->clr_cmp_clr, mach64->clr_cmp_mask, mach64_3d_clamp8(color.r),
                                     mach64_3d_clamp8(color.g), mach64_3d_clamp8(color.b));
}

/* As for a texture: any of the filtered pixels, or with NEAREST_TEX_VIS
   only the nearest one, can hide a destination pixel. */
static int
mach64_scaler_source_inhibits(mach64_3d_t *ctx, int format, uint32_t base, uint32_t pitch, int x, int x_next, int y, int y_next,
                              unsigned h_fraction, unsigned v_fraction, int replicate)
{
    int p00;
    int p10;
    int p01;
    int p11;

    if (((ctx->mach64->clr_cmp_cntl >> 24) & 3) != 2)
        return 0;

    p00 = mach64_scaler_source_key_inhibits(ctx, format, base, pitch, x, y);
    if (replicate)
        return p00;
    p10 = mach64_scaler_source_key_inhibits(ctx, format, base, pitch, x_next, y);
    p01 = mach64_scaler_source_key_inhibits(ctx, format, base, pitch, x, y_next);
    p11 = mach64_scaler_source_key_inhibits(ctx, format, base, pitch, x_next, y_next);

    if (ctx->regs[SCALE_3D_CNTL >> 2] & NEAREST_TEX_VIS) {
        if (v_fraction >= 8)
            return (h_fraction >= 8) ? p11 : p01;
        return (h_fraction >= 8) ? p10 : p00;
    }
    return p00 || p10 || p01 || p11;
}

static rgba_t
mach64_scaler_lerp_rgba(rgba_t first, rgba_t second, unsigned coefficient)
{
    rgba_t result;

    result.r = mach64_scaler_lerp4(mach64_3d_clamp8(first.r), mach64_3d_clamp8(second.r), coefficient);
    result.g = mach64_scaler_lerp4(mach64_3d_clamp8(first.g), mach64_3d_clamp8(second.g), coefficient);
    result.b = mach64_scaler_lerp4(mach64_3d_clamp8(first.b), mach64_3d_clamp8(second.b), coefficient);
    result.a = mach64_scaler_lerp4(mach64_3d_clamp8(first.a), mach64_3d_clamp8(second.a), coefficient);
    return result;
}

/*
 * One destination pixel: blended when ALPHA_FOG_EN says so, compared,
 * mixed by DP_MIX's foreground function and written through WRITE_MASK.
 * CLR_CMP_SRC 1 compares the scaled pixel itself; 3 is reserved.
 */
/*
 * A YUV 422 destination pixel: its Y, and U or V by its place in the pair
 * (U first for VYUY, V first for YVYU). The pipeline carries Y, U and V in
 * the red, green and blue lanes, as a YUV 422 source passes them on
 * unconverted; an RGB source is converted. ATI's DirectDraw driver
 * (macxdd32 4.11) does its MPEG motion compensation on packed YUV surfaces
 * so: copies, ONE/ONE adds of the error blocks and averages (DP_MIX 17h).
 */
static int
mach64_scaler_yuv422_pixel_is_v(uint32_t addr, int format)
{
    return ((addr >> 1) & 1) ^ (format == 12);
}

static rgba_t
mach64_scaler_yuv422_read_dst(mach64_t *mach64, uint32_t addr, int format)
{
    uint32_t raw = mach64_3d_vram_read(mach64, addr, 2);
    rgba_t   c   = { raw & 0xff, 128, 128, 255 };

    if (mach64_scaler_yuv422_pixel_is_v(addr, format))
        c.b = raw >> 8;
    else
        c.g = raw >> 8;
    return c;
}

/* BT.601, full range, the inverse of mach64_yuv_centered_to_rgb(). */
static rgba_t
mach64_scaler_rgb_to_yuv(rgba_t c)
{
    int    r   = mach64_3d_clamp8(c.r);
    int    g   = mach64_3d_clamp8(c.g);
    int    b   = mach64_3d_clamp8(c.b);
    int    y   = (77 * r + 150 * g + 29 * b + 128) >> 8;
    rgba_t yuv = { y, mach64_3d_clamp8((((b - y) * 144) >> 8) + 128), mach64_3d_clamp8((((r - y) * 183) >> 8) + 128), c.a };

    return yuv;
}

/* DP_MIX on a YUV 422 pixel works on its two bytes apart; 17h averages
   each, as MPEG's bidirectional prediction wants. */
static uint32_t
mach64_scaler_mix_bytes(uint32_t src, uint32_t dst, unsigned function, int bytes)
{
    uint32_t ret = 0;

    if ((function & 0x1f) != 0x17)
        return mach64_scaler_mix(src, dst, function);
    for (int i = 0; i < bytes; i++)
        ret |= ((((src >> (i * 8)) & 0xff) + ((dst >> (i * 8)) & 0xff)) >> 1) << (i * 8);
    return ret;
}

/*
 * The Rage XL's IDCT_EN: the IDCT's residual sample takes the place of the
 * destination in the blend, which becomes Src + Dst, clamped to 0-255
 * (XL/XC RRG: ALPHA_TST_CNTL, p. 5-19 / PDF 163). It goes into every
 * component the pixel has.
 */
static rgba_t
mach64_scaler_add_residual(rgba_t src, int resid)
{
    src.r = mach64_3d_clamp8(src.r + resid);
    src.g = mach64_3d_clamp8(src.g + resid);
    src.b = mach64_3d_clamp8(src.b + resid);
    return src;
}

static void
mach64_scaler_write_pixel_yuv422(mach64_3d_t *ctx, uint32_t addr, int format, rgba_t src, int src_is_yuv, int source_inhibits, int idct,
                                 int resid)
{
    mach64_t *mach64 = ctx->mach64;
    uint32_t  cntl   = ctx->regs[SCALE_3D_CNTL >> 2];
    uint32_t  dst    = mach64_3d_vram_read(mach64, addr, 2);
    int       is_v   = mach64_scaler_yuv422_pixel_is_v(addr, format);
    uint32_t  packed;
    uint32_t  result;
    int       inhibits;

    if (!src_is_yuv)
        src = mach64_scaler_rgb_to_yuv(src);
    if (idct)
        src = mach64_scaler_add_residual(src, resid);
    else if (((cntl >> ALPHA_FOG_SHIFT) & 3) == ALPHA_FOG_BLEND)
        src = mach64_3d_blend(cntl, src, mach64_scaler_yuv422_read_dst(mach64, addr, format));
    packed = mach64_3d_clamp8(src.r) | ((uint32_t) mach64_3d_clamp8(is_v ? src.b : src.g) << 8);

    switch ((mach64->clr_cmp_cntl >> 24) & 3) {
        case 0:
            inhibits = mach64_3d_color_compare_inhibits(mach64->clr_cmp_cntl, mach64->clr_cmp_clr, mach64->clr_cmp_mask, dst);
            break;
        case 1:
            inhibits = mach64_3d_color_compare_inhibits(mach64->clr_cmp_cntl, mach64->clr_cmp_clr, mach64->clr_cmp_mask, packed);
            break;
        case 2:
            inhibits = source_inhibits;
            break;
        default:
            inhibits = 0;
            break;
    }
    if (inhibits)
        return;

    result = mach64_scaler_mix_bytes(packed, dst, (mach64->dp_mix >> 16) & 0x1f, 2) & 0xffff;
    result = (result & mach64->write_mask) | (dst & ~mach64->write_mask);
    mach64_3d_vram_write(mach64, addr, result & 0xffff, 2);
}

static void
mach64_scaler_write_pixel(mach64_3d_t *ctx, uint32_t addr, int format, int x, int y, rgba_t src, int source_inhibits, int idct, int resid)
{
    mach64_t *mach64     = ctx->mach64;
    uint32_t  cntl       = ctx->regs[SCALE_3D_CNTL >> 2];
    int       bpp        = mach64_scaler_destination_bpp(format);
    uint32_t  pixel_mask = bpp == 4 ? 0xffffffffu : ((1u << (bpp * 8)) - 1);
    uint32_t  dst        = mach64_3d_vram_read(mach64, addr, bpp);
    uint32_t  packed;
    uint32_t  result;
    int       inhibits;

    if (idct)
        src = mach64_scaler_add_residual(src, resid);
    else if (((cntl >> ALPHA_FOG_SHIFT) & 3) == ALPHA_FOG_BLEND)
        src = mach64_3d_blend(cntl, src, mach64_3d_unpack(ctx, format, dst, 0));

    if (format == 2)
        packed = ((mach64_3d_clamp8(src.r) >> 5) << 5) | ((mach64_3d_clamp8(src.g) >> 5) << 2) | (mach64_3d_clamp8(src.b) >> 6);
    else
        packed = mach64_3d_pack(ctx, &ctx->dither, format, src, x, y);
    packed &= pixel_mask;

    switch ((mach64->clr_cmp_cntl >> 24) & 3) {
        case 0:
            inhibits = mach64_3d_color_compare_inhibits(mach64->clr_cmp_cntl, mach64->clr_cmp_clr, mach64->clr_cmp_mask, dst);
            break;
        case 1:
            inhibits = mach64_3d_color_compare_inhibits(mach64->clr_cmp_cntl, mach64->clr_cmp_clr, mach64->clr_cmp_mask, packed);
            break;
        case 2:
            inhibits = source_inhibits;
            break;
        default:
            inhibits = 0;
            break;
    }
    if (inhibits || (bpp < 1) || (bpp > 4))
        return;

    result = mach64_scaler_mix(packed, dst, (mach64->dp_mix >> 16) & 0x1f) & pixel_mask;
    result = (result & mach64->write_mask) | (dst & ~mach64->write_mask);
    mach64_3d_vram_write(mach64, addr, result & pixel_mask, bpp);
}

typedef struct mach64_rage2_walk_t {
    int32_t at;
    int32_t rest;
} mach64_rage2_walk_t;

static inline void
mach64_rage2_walk_take(mach64_rage2_walk_t *w)
{
    if (w->rest >= 0) {
        w->at += w->rest >> 16;
        if (w->at > 0x1fff)
            w->at = 0x1fff;
        w->rest &= 0xffff;
    }
}

static inline void
mach64_rage2_walk_start(mach64_rage2_walk_t *w, uint32_t raw)
{
    w->at   = 0;
    w->rest = mach64_3d_sign_extend(raw & ~15u, 21);
    mach64_rage2_walk_take(w);
}

static inline void
mach64_rage2_walk_step(mach64_rage2_walk_t *w, uint32_t raw)
{
    w->rest = mach64_3d_sign_extend((uint32_t) (w->rest + mach64_3d_sign_extend(raw & ~15u, 21)), 21);
    mach64_rage2_walk_take(w);
}

static inline int
mach64_rage2_walk_at(const mach64_rage2_walk_t *w)
{
    return (w->at << 16) | ((w->rest > 0) ? w->rest : 0);
}

typedef struct mach64_rage2_chroma_t {
    int pair;
    int next;
    int pending;
    int rest;
} mach64_rage2_chroma_t;

static inline void
mach64_rage2_chroma_shift(mach64_rage2_chroma_t *c, int luma)
{
    int whole = ((c->rest > 0) ? c->rest : 0) >> 16;

    if (whole)
        c->rest &= 0xffff;
    if (whole || c->pending) {
        int own = luma >> 17;

        c->pair = (whole > 2) ? (own - 1) : ((whole == 2) ? own : c->next);
        c->next = own + 1;
    }
    if (c->pending)
        c->pending--;
}

static inline int
mach64_rage2_clamp(int v, int lo, int hi)
{
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static inline int
mach64_rage2_yuv_pair_byte(mach64_t *mach64, uint32_t base, int pitch, int sw, int sh, int pair_x, int row, int byte)
{
    return mach64_3d_vram_read8(mach64, base + (uint32_t) mach64_rage2_clamp(row, 0, sh - 1) * (uint32_t) pitch * 2u +
                                            (uint32_t) mach64_rage2_clamp(pair_x, 0, (sw - 1) >> 1) * 4u + (uint32_t) byte);
}

static inline int
mach64_rage2_yuv_luma(mach64_t *mach64, uint32_t base, int pitch, int sw, int sh, int x, int row)
{
    int cx = mach64_rage2_clamp(x, 0, sw - 1);

    return mach64_rage2_yuv_pair_byte(mach64, base, pitch, sw, sh, cx >> 1, row, 1 + (cx & 1) * 2);
}

static inline int
mach64_rage2_yuv_key(mach64_t *mach64, uint32_t base, int pitch, int sw, int sh, const mach64_rage2_chroma_t *ch,
                       int fcn, int u, int v, int ii, int jj)
{
    int      qx   = ii ? ch->next : ch->pair;
    int      ry   = v + jj;
    int      cu   = mach64_rage2_yuv_pair_byte(mach64, base, pitch, sw, sh, qx, ry, 0);
    int      cy   = mach64_rage2_yuv_luma(mach64, base, pitch, sw, sh, u + ii, ry);
    int      cv   = mach64_rage2_yuv_pair_byte(mach64, base, pitch, sw, sh, qx, ry, 2);
    uint32_t val  = 0xff000000u | ((uint32_t) cu << 16) | ((uint32_t) cy << 8) | (uint32_t) cv;

    return (fcn == 2) || mach64_3d_rage2_key_inhibits(mach64, fcn, val, ~0u);
}

static inline int
mach64_rage2_yuv_opaque(mach64_t *mach64, uint32_t base, int pitch, int sw, int sh, int u, int v, int ii, int jj)
{
    int cu    = mach64_rage2_clamp(u + ii, -8192, sw - 1);
    int byte3 = mach64_rage2_yuv_pair_byte(mach64, base, pitch, sw, sh, cu >> 1, v + jj, 3);

    return (byte3 >> ((jj && (cu & 1)) ? 4 : 0)) & 1;
}

/*
 * The Rage II family's front-end scaler, as measured on real II+DVD and PCI
 * IIC cards (YUV destinations are left to mach64_scaler_draw): signed 21-bit
 * remainder accumulators, between() in sixteenths (V then U), alpha from the
 * right(/below) source pixel, alpha mask from the closest pixel, UYVY byte
 * order for format 11 (and 12 repeating row 0) with chroma shift register,
 * Z test/writes, fog, 3D blend product, DP_MIX and 3D alpha-0 output.
 */
static void
mach64_scaler_draw_rage2(mach64_3d_t *ctx)
{
    mach64_t             *mach64      = ctx->mach64;
    const uint32_t       *regs        = ctx->regs;
    uint32_t              cntl        = regs[SCALE_3D_CNTL >> 2];
    uint32_t              base        = regs[SCALE_Y_OFF >> 2] & ~7u;
    int                   sw          = regs[SCALE_WIDTH >> 2] & 0x1fff;
    int                   sh          = regs[SCALE_HEIGHT >> 2] & 0x1fff;
    int                   pitch       = regs[SCALE_Y_PITCH >> 2] & 0x1fff;
    int                   width       = (mach64->dst_height_width >> 16) & 0x1fff;
    int                   height      = mach64->dst_height_width & 0x7fff;
    int                   x0          = mach64_3d_sign_extend(mach64->dst_y_x >> 16, 13);
    int                   y           = mach64_3d_sign_extend(mach64->dst_y_x, 15);
    int                   xd          = (mach64->dst_cntl & DST_X_DIR) ? 1 : -1;
    int                   yd          = (mach64->dst_cntl & DST_Y_DIR) ? 1 : -1;
    int                   src_format  = mach64_3d_src_format(mach64);
    int                   dst_format  = mach64_3d_dst_format(mach64);
    int                   yuv         = mach64_scaler_yuv422(src_format);
    int                   src_bpp     = mach64_scaler_source_bpp(src_format);
    int                   dst_bpp     = mach64_scaler_destination_bpp(dst_format);
    int                   filter      = !(cntl & SCALE_PIX_REP);
    int                   map         = !!(cntl & TEX_MAP_AEN);
    int                   masking     = !!(cntl & TEX_AMASK_AEN);
    int                   vis         = !!(cntl & NEAREST_TEX_VIS);
    int                   keying      = ((mach64->clr_cmp_cntl >> 24) & 3) == 2;
    int                   fcn         = mach64->clr_cmp_cntl & 7;
    uint32_t              z_cntl      = regs[Z_CNTL >> 2];
    uint32_t              z_off_pitch = regs[Z_OFF_PITCH >> 2];
    uint32_t              z_base      = (z_off_pitch & 0xfffff) << 3;
    int                   z_pitch     = ((z_off_pitch >> 22) & 0x3ff) << 3;
    int                   z_enabled   = !!(z_cntl & Z_EN);
    int                   z_write     = z_enabled && !!(z_cntl & Z_MASK);
    int                   z_test      = (z_cntl >> Z_TEST_SHIFT) & 7;
    mach64_3d_interp_t    p;
    mach64_3d_dst_t       dst;
    mach64_rage2_walk_t   row;
    int32_t               a0;
    int32_t               z0;

    if (!sh)
        sh = 1;
    if (!sw || !pitch || !width || !height || !src_bpp || !dst_bpp ||
        !mach64_scaler_destination_supported(dst_format) || !mach64_3d_dst_init(mach64, &dst))
        return;

    mach64_3d_interp_load(ctx, &p);
    mach64_rage2_walk_start(&row, regs[SCALE_VACC >> 2]);
    a0 = p.a;
    z0 = p.z;

    for (int j = 0; j < height; j++) {
        mach64_rage2_walk_t   col;
        mach64_rage2_chroma_t ch;
        int32_t               a = a0;
        int32_t               z = z0;

        mach64_rage2_walk_start(&col, regs[SCALE_HACC >> 2]);
        ch.pair    = 0;
        ch.next    = 1;
        ch.rest    = mach64_3d_sign_extend(regs[BLUE_START >> 2] & ~15u, 21);
        ch.pending = ((ch.rest >> 16) > 0) ? (ch.rest >> 16) : 0;
        if (ch.rest >= 0)
            ch.rest &= 0xffff;
        mach64_rage2_chroma_shift(&ch, mach64_rage2_walk_at(&col));
        /* Per-span carry (see mach64_3d_quantize_rage2_diffuse). */
        ctx->dither.err[0] = ctx->dither.err[1] = ctx->dither.err[2] = 0;

        for (int i = 0; i < width; i++) {
            int      x      = mach64_3d_sign_extend((uint32_t) (x0 + i * xd), 13);
            int      across = mach64_rage2_walk_at(&col);
            int      down   = mach64_rage2_walk_at(&row);
            int      alpha  = mach64_3d_s8_12_color_sat(a, 1);
            uint16_t depth  = mach64_3d_s16_12_depth_sat(z, 1);
            uint32_t addr   = dst.base + (uint32_t) (y * dst.pitch + x) * (uint32_t) dst_bpp;
            uint32_t z_addr = z_base + (uint32_t) (y * z_pitch + x) * 2u;
            int      drawn  = (x >= dst.left) && (x <= dst.right) && (y >= dst.top) && (y <= dst.bottom);

            if (drawn && z_enabled)
                drawn = mach64_3d_z_test(depth, mach64_3d_vram_read16(mach64, z_addr), z_test);
            if (drawn) {
                rgba_t src = { 0, 0, 0, alpha };

                if (yuv) {
                    int u;
                    int v;
                    int fu;
                    int fv;
                    int cf;
                    int luma;
                    int uv[2];
                    int flip;
                    int l;
                    int cb;
                    int cr;
                    int rb;
                    int nu;
                    int nv;

                    if (src_format == 12)
                        down = 0;
                    u    = across >> 16;
                    v    = down >> 16;
                    fu   = (across >> 12) & 15;
                    fv   = (down >> 12) & 15;
                    cf   = (((ch.rest > 0) ? ch.rest : 0) >> 12) & 15;
                    luma = mach64_rage2_yuv_luma(mach64, base, pitch, sw, sh, u, v);
                    if (filter) {
                        int y01 = mach64_rage2_yuv_luma(mach64, base, pitch, sw, sh, u, v + 1);
                        int y10 = mach64_rage2_yuv_luma(mach64, base, pitch, sw, sh, u + 1, v);
                        int y11 = mach64_rage2_yuv_luma(mach64, base, pitch, sw, sh, u + 1, v + 1);

                        luma = mach64_3d_rage2_between(mach64_3d_rage2_between(luma, y01, fv, 16),
                                                       mach64_3d_rage2_between(y10, y11, fv, 16), fu, 16);
                    }
                    for (int k = 0; k < 2; k++) {
                        int c00 = mach64_rage2_yuv_pair_byte(mach64, base, pitch, sw, sh, ch.pair, v, 2 * k);

                        if (filter) {
                            int c01 = mach64_rage2_yuv_pair_byte(mach64, base, pitch, sw, sh, ch.pair, v + 1, 2 * k);
                            int c10 = mach64_rage2_yuv_pair_byte(mach64, base, pitch, sw, sh, ch.next, v, 2 * k);
                            int c11 = mach64_rage2_yuv_pair_byte(mach64, base, pitch, sw, sh, ch.next, v + 1, 2 * k);

                            c00 = mach64_3d_rage2_between(mach64_3d_rage2_between(c00, c01, fv, 16),
                                                          mach64_3d_rage2_between(c10, c11, fv, 16), cf, 16);
                        }
                        uv[k] = c00;
                    }
                    flip  = (cntl & APPLE_YUV_MODE) ? 0x80 : 0;
                    l     = (9 * (mach64_rage2_clamp(luma, 16, 235) - 16)) >> 3;
                    cb    = mach64_rage2_clamp(uv[0] ^ flip, 16, 240) - 128;
                    cr    = mach64_rage2_clamp(uv[1] ^ flip, 16, 240) - 128;
                    src.r = mach64_rage2_clamp(l + ((25 * cr) >> 3), 0, 255);
                    src.g = mach64_rage2_clamp(l - ((25 * cb) >> 6) - ((13 * cr) >> 4), 0, 255);
                    src.b = mach64_rage2_clamp(l + 2 * cb, 0, 255);

                    rb = filter && fv;
                    nu = filter ? ((across >> 15) & (cf >> 3) & 1) : 0;
                    nv = filter ? ((down >> 15) & 1) : 0;
                    if (keying) {
                        if (!filter || vis) {
                            if (mach64_rage2_yuv_key(mach64, base, pitch, sw, sh, &ch, fcn, u, v, nu, nv))
                                drawn = 0;
                        } else if (mach64_rage2_yuv_key(mach64, base, pitch, sw, sh, &ch, fcn, u, v, 0, 0) ||
                                   mach64_rage2_yuv_key(mach64, base, pitch, sw, sh, &ch, fcn, u, v, 1, 0) ||
                                   mach64_rage2_yuv_key(mach64, base, pitch, sw, sh, &ch, fcn, u, v, 0, rb) ||
                                   mach64_rage2_yuv_key(mach64, base, pitch, sw, sh, &ch, fcn, u, v, 1, rb))
                            drawn = 0;
                    }
                    if (drawn && map && masking) {
                        if (!(cntl & TEX_AMASK_MODE) && !mach64_rage2_yuv_opaque(mach64, base, pitch, sw, sh, u, v, nu, nv))
                            drawn = 0;
                    } else if (drawn && map)
                        src.a = mach64_rage2_yuv_opaque(mach64, base, pitch, sw, sh, u, v, 1, rb) ? 255 : 0;
                } else {
                    rgba_t q[4];
                    int    key[4];
                    int    u       = across >> 16;
                    int    v       = down >> 16;
                    int    fu      = (across >> 12) & 15;
                    int    fv      = (down >> 12) & 15;
                    int    closest = filter ? ((fv >= 8) * 2 + (fu >= 8)) : 0;

                    for (int k = 0; k < 4; k++) {
                        int      uu  = mach64_rage2_clamp(u + (k & 1), 0, sw - 1);
                        int      vv  = mach64_rage2_clamp(v + (k >> 1), 0, sh - 1);
                        uint32_t raw = mach64_3d_vram_read(mach64, base + (uint32_t) (vv * pitch + uu) * (uint32_t) src_bpp, src_bpp);

                        q[k]   = mach64_3d_unpack(ctx, src_format, raw, 1);
                        key[k] = 0;
                        if (keying) {
                            uint32_t val = 0xff000000u | ((uint32_t) q[k].r << 16) | ((uint32_t) q[k].g << 8) | (uint32_t) q[k].b;

                            key[k] = (fcn == 2) || mach64_3d_rage2_key_inhibits(mach64, fcn, val, ~0u);
                        }
                    }
                    if (filter) {
                        src.r = mach64_3d_rage2_between(mach64_3d_rage2_between(q[0].r, q[2].r, fv, 16),
                                                        mach64_3d_rage2_between(q[1].r, q[3].r, fv, 16), fu, 16);
                        src.g = mach64_3d_rage2_between(mach64_3d_rage2_between(q[0].g, q[2].g, fv, 16),
                                                        mach64_3d_rage2_between(q[1].g, q[3].g, fv, 16), fu, 16);
                        src.b = mach64_3d_rage2_between(mach64_3d_rage2_between(q[0].b, q[2].b, fv, 16),
                                                        mach64_3d_rage2_between(q[1].b, q[3].b, fv, 16), fu, 16);
                    } else {
                        src.r = q[0].r;
                        src.g = q[0].g;
                        src.b = q[0].b;
                    }
                    if (keying && (!filter ? key[0] : (vis ? key[closest] : (key[0] || key[1] || (fv ? (key[2] || key[3]) : 0)))))
                        drawn = 0;
                    if (drawn && map && masking) {
                        if (!(cntl & TEX_AMASK_MODE) && !(q[closest].a & 1))
                            drawn = 0;
                    } else if (drawn && map)
                        src.a = q[(filter && fv) ? 3 : 1].a;
                }
                if (drawn)
                    mach64_3d_rage2_output(ctx, &ctx->dither, x, y, src, depth, dst_format, dst_bpp, addr, z_addr, z_write, 1, 0);
            }

            mach64_rage2_walk_step(&col, regs[SCALE_X_INC >> 2]);
            ch.rest = mach64_3d_sign_extend((uint32_t) (ch.rest + mach64_3d_sign_extend(regs[BLUE_X_INC >> 2] & ~15u, 21)), 21);
            mach64_rage2_chroma_shift(&ch, mach64_rage2_walk_at(&col));
            a += p.ax;
            z += p.zx;
        }
        a0 += p.ay;
        z0 += p.zy;
        y = mach64_3d_sign_extend((uint32_t) (y + yd), 15);
        if (j == (height - 2)) {
            int left = row.rest + mach64_3d_sign_extend(regs[SCALE_Y_INC >> 2] & ~15u, 21);
            int hi   = left >> 16;

            if (hi > 1)
                hi = 1;
            ctx->regs[SCALE_VACC >> 2] = (uint32_t) ((hi << 16) | (left & 0xffff)) & 0x01fffff0u;
        }
        mach64_rage2_walk_step(&row, regs[SCALE_Y_INC >> 2]);
    }
}

/*
 * A scaled rectangle, started like a 2D one by the destination size: the
 * source is SCALE_Y_OFF, SCALE_WIDTH by SCALE_HEIGHT in SCALE_Y_PITCH, read
 * by the X and Y accumulators from SCALE_HACC and SCALE_VACC; a pixel past
 * the source's edge repeats the edge.
 */
static void
mach64_scaler_draw(mach64_3d_t *ctx)
{
    mach64_t       *mach64     = ctx->mach64;
    const uint32_t *regs       = ctx->regs;
    int             replicate  = !!(regs[SCALE_3D_CNTL >> 2] & SCALE_PIX_REP);
    uint32_t        src_base   = regs[SCALE_Y_OFF >> 2] & (mach64->ragepro ? ~3u : ~7u);
    int             src_width  = regs[SCALE_WIDTH >> 2] & 0x1fff;
    int             src_height = regs[SCALE_HEIGHT >> 2] & 0x1fff;
    uint32_t        src_pitch  = regs[SCALE_Y_PITCH >> 2] & 0x1fff;
    /* The increments are unsigned, 12 fraction bits and 8
       integer ones (RAGE PRO and Derivatives Programmer's Guide 8-14, for
       the RAGE II/II+/IIC; RED_X_INC's S.8.12, RRG-G02700 6-12). */
    uint32_t        x_inc      = regs[SCALE_X_INC >> 2] & 0x00fffff0;
    uint32_t        xuv_inc    = regs[SCALE_XUV_INC >> 2] & 0x00fffff0;
    uint32_t        y_inc      = regs[SCALE_Y_INC >> 2] & 0x00fffff0;
    int32_t         h_start    = mach64_3d_sign_extend(regs[SCALE_HACC >> 2], 21);
    int32_t         uv_start   = mach64_3d_sign_extend(regs[SCALE_UV_HACC >> 2], 21);
    int32_t         v_start    = mach64_3d_sign_extend(regs[SCALE_VACC >> 2], 21);
    int             src_format = mach64_3d_src_format(mach64);
    int             dst_format = mach64_3d_dst_format(mach64);
    int             dst_bpp    = mach64_scaler_destination_bpp(dst_format);
    /* YUV 422 in and out: Y, U and V go through as they are. */
    int             passthrough = mach64_scaler_yuv422(src_format) && mach64_scaler_yuv422(dst_format);
    int             dst_pitch  = ((mach64->dst_off_pitch >> 22) & 0x3ff) << 3;
    uint32_t        dst_base   = (mach64->dst_off_pitch & 0xfffff) << 3;
    int             dst_x      = mach64_3d_sign_extend(mach64->dst_y_x >> 16, 13);
    int             dst_y      = mach64_3d_sign_extend(mach64->dst_y_x, 15);
    /* Real II+DVD and PCI IIC cards scale to a 13-bit width and a 15-bit
       height inside 13-bit horizontal scissors, and draw at negative X and Y
       wrapping through video memory. */
    int             rage2      = mach64_rage2_family(mach64);
    int             dst_width  = (mach64->dst_height_width >> 16) & 0x1fff;
    int             dst_height = mach64->dst_height_width & (rage2 ? 0x7fff : 0x1fff);
    int             x_dir      = (mach64->dst_cntl & DST_X_DIR) ? 1 : -1;
    int             y_dir      = (mach64->dst_cntl & DST_Y_DIR) ? 1 : -1;
    int             sc_left    = mach64_3d_sign_extend(mach64->sc_left_right, mach64_3d_sc_x_bits(mach64));
    int             sc_right   = mach64_3d_sign_extend(mach64->sc_left_right >> 16, mach64_3d_sc_x_bits(mach64));
    int             sc_top     = mach64_3d_sign_extend(mach64->sc_top_bottom, 15);
    int             sc_bottom  = mach64_3d_sign_extend(mach64->sc_top_bottom >> 16, 15);
    uint64_t        vram_size  = (uint64_t) mach64->vram_mask + 1;
    uint32_t        cntl       = regs[SCALE_3D_CNTL >> 2];
    int32_t         a_start    = mach64_3d_s8_12_decode(regs[ALPHA_START >> 2]);
    int32_t         a_x_inc    = mach64_3d_s8_12_decode(regs[ALPHA_X_INC >> 2]);
    int32_t         a_y_inc    = mach64_3d_s8_12_decode(regs[ALPHA_Y_INC >> 2]);
    /* Inter draws add residuals to the scaled prediction; native intra
       draws reconstruct around 128 even with alpha blending disabled. */
    int             idct       = mach64->idct && (regs[RP_ALPHA_TST_CNTL >> 2] & RP_IDCT_EN) &&
                                 ((((cntl >> ALPHA_FOG_SHIFT) & 3) == ALPHA_FOG_BLEND) || ctx->idct_render_intra);
    uint32_t        vacc_advanced;

    if (rage2 && !mach64_scaler_yuv422(dst_format)) {
        mach64_scaler_draw_rage2(ctx);
        return;
    }

    /* XL RRG 5-45 permits packed 24-bit output only for scaling, without
       alpha blending. Keep it out of the 3D pixel-width table. */
    if (dst_format == 5 && (((cntl >> ALPHA_FOG_SHIFT) & 3) == ALPHA_FOG_BLEND))
        return;
    if (src_width && src_height && src_pitch && dst_width && dst_height && mach64_scaler_source_bpp(src_format) && dst_bpp &&
        mach64_scaler_destination_supported(dst_format)) {
        if (idct)
            mach64_idct_draw_begin(mach64, dst_width, dst_height);
        for (int dy = 0; dy < dst_height; dy++) {
            int      y          = dst_y + dy * y_dir;
            int32_t  v_acc      = v_start + (int32_t) (dy * y_inc);
            int      src_y      = mach64_scaler_accum_pixel(v_acc);
            unsigned v_fraction = mach64_scaler_accum_fraction4(v_acc);
            int      src_y_next;

            if (src_y < 0)
                src_y = 0;
            if (src_y >= src_height)
                src_y = src_height - 1;
            src_y_next = (src_y + 1 >= src_height) ? (src_height - 1) : (src_y + 1);

            /* The Rage II family's diffusion carry starts afresh with
               each row, as with a trapezoid's spans (not measured here). */
            if (mach64_rage2_family(mach64))
                ctx->dither.err[0] = ctx->dither.err[1] = ctx->dither.err[2] = 0;

            for (int dx = 0; dx < dst_width; dx++) {
                int      x          = dst_x + dx * x_dir;
                int32_t  h_acc      = h_start + (int32_t) (dx * x_inc);
                int      src_x      = mach64_scaler_accum_pixel(h_acc);
                unsigned h_fraction = mach64_scaler_accum_fraction4(h_acc);
                int      src_x_next;
                int      inhibits;
                int      resid;
                int64_t  addr;
                rgba_t   src;

                if ((!rage2 && ((x < 0) || (y < 0))) || (x < sc_left) || (x > sc_right) || (y < sc_top) || (y > sc_bottom))
                    continue;

                if (src_x < 0)
                    src_x = 0;
                if (src_x >= src_width)
                    src_x = src_width - 1;
                src_x_next = (src_x + 1 >= src_width) ? (src_width - 1) : (src_x + 1);

                inhibits = mach64_scaler_source_inhibits(ctx, src_format, src_base, src_pitch, src_x, src_x_next, src_y,
                                                         src_y_next, h_fraction, v_fraction, replicate);

                if (mach64_scaler_yuv422(src_format)) {
                    int      uv_width    = (src_width + 1) >> 1;
                    /* Into a YUV 422 destination a pixel pair takes one
                       chroma sample, at its first pixel: the second one's
                       V (or U) comes from the same source pair. */
                    int      pair_dx     = (passthrough && (((dst_base >> 1) + (uint32_t) (y * (dst_pitch >> 1)) + (uint32_t) x) & 1))
                                               ? (dx - x_dir) : dx;
                    int32_t  uv_acc      = uv_start + (int32_t) (pair_dx * xuv_inc);
                    int      uv_x        = mach64_scaler_accum_pixel(uv_acc);
                    unsigned uv_fraction = mach64_scaler_accum_fraction4(uv_acc);
                    int      uv_x_next;

                    if (uv_x < 0)
                        uv_x = 0;
                    if (uv_x >= uv_width)
                        uv_x = uv_width - 1;
                    uv_x_next = (uv_x + 1 >= uv_width) ? (uv_width - 1) : (uv_x + 1);

                    src = mach64_scaler_sample_yuyv(ctx, src_format, passthrough, src_base, src_pitch, src_x, src_x_next, uv_x,
                                                    uv_x_next, src_y, src_y_next, h_fraction, uv_fraction, v_fraction, replicate);
                } else {
                    rgba_t nearest;

                    src     = mach64_scaler_read_source(ctx, src_format, src_base, src_pitch, src_x, src_y);
                    nearest = src;
                    if (!replicate) {
                        rgba_t below       = mach64_scaler_read_source(ctx, src_format, src_base, src_pitch, src_x, src_y_next);
                        rgba_t right       = mach64_scaler_read_source(ctx, src_format, src_base, src_pitch, src_x_next, src_y);
                        rgba_t below_right = mach64_scaler_read_source(ctx, src_format, src_base, src_pitch, src_x_next,
                                                                       src_y_next);

                        src = mach64_scaler_lerp_rgba(mach64_scaler_lerp_rgba(src, below, v_fraction),
                                                      mach64_scaler_lerp_rgba(right, below_right, v_fraction), h_fraction);
                    }

                    /* The scaled pixel's alpha follows the texel
                       rules: without TEX_MAP_AEN it is the interpolated alpha
                       (ALPHA_START and its increments), and TEX_AMASK_AEN
                       makes the source's alpha bit a mask, taken from the
                       nearest source pixel. Midway TouchMaster II fades 1555
                       images through ALPHA_START with the mask on, and masks
                       its 1555 glyphs. */
                    if (cntl & TEX_AMASK_AEN)
                        src.a = nearest.a;
                    if (!mach64_3d_texture_alpha(cntl, &src, mach64_3d_s8_12_color((int64_t) a_start + (int64_t) dx * a_x_inc +
                                                                                       (int64_t) dy * a_y_inc)))
                        continue;
                }

                if (idct && ctx->idct_render_intra) {
                    src.r = src.g = src.b = 128;
                    src.a = 255;
                    inhibits = 0;
                }
                addr = (int64_t) dst_base + ((int64_t) y * dst_pitch + x) * dst_bpp;
                if (rage2)
                    addr &= (int64_t) mach64->vram_mask;
                if ((addr < 0) || (((uint64_t) addr + dst_bpp) > vram_size))
                    continue;
                resid = idct ? mach64_idct_residual(mach64, dx, dy) : 0;
                if (mach64_scaler_yuv422(dst_format))
                    mach64_scaler_write_pixel_yuv422(ctx, addr, dst_format, src, passthrough, inhibits, idct, resid);
                else
                    mach64_scaler_write_pixel(ctx, addr, dst_format, x, y, src, inhibits, idct, resid);
            }
        }
        if (idct)
            mach64_idct_draw_end(mach64);
    }

    /* SCALE_VACC moves on by the lines drawn. */
    vacc_advanced              = (uint32_t) ((int64_t) v_start + (int64_t) dst_height * y_inc);
    ctx->regs[SCALE_VACC >> 2] = (ctx->regs[SCALE_VACC >> 2] & ~0x001ffff0) | (vacc_advanced & 0x001ffff0);
}

/* XL queues reconstruction rectangles ahead of their coefficient blocks.
   Keep the submitted state until the IDCT producer has supplied each block. */
#define XL_SCALER_FIELDS(X) \
    X(dp_pix_width) X(dp_src) X(dp_mix) X(write_mask) X(dst_off_pitch) \
    X(dst_y_x) X(dst_height_width) X(dst_cntl) X(sc_left_right) \
    X(sc_top_bottom) X(clr_cmp_cntl) X(clr_cmp_clr) X(clr_cmp_mask)
typedef struct xl_scaler_state_t {
    uint32_t regs[256];
    int intra;
#define XL_DECLARE(f) uint32_t f;
    XL_SCALER_FIELDS(XL_DECLARE)
#undef XL_DECLARE
} xl_scaler_state_t;

static void
xl_scaler_capture(mach64_3d_t *ctx, xl_scaler_state_t *s)
{
    memcpy(s->regs, ctx->regs, sizeof(s->regs));
    s->intra = ctx->idct_render_intra;
#define XL_CAPTURE(f) s->f = ctx->mach64->f;
    XL_SCALER_FIELDS(XL_CAPTURE)
#undef XL_CAPTURE
}

static void
xl_scaler_restore(mach64_3d_t *ctx, const xl_scaler_state_t *s)
{
    memcpy(ctx->regs, s->regs, sizeof(s->regs));
    ctx->idct_render_intra = s->intra;
#define XL_RESTORE(f) ctx->mach64->f = s->f;
    XL_SCALER_FIELDS(XL_RESTORE)
#undef XL_RESTORE
}
#undef XL_SCALER_FIELDS

static void
xl_scaler_render(mach64_t *m, const void *state)
{
    mach64_3d_t *ctx = m->gt3d;
    xl_scaler_state_t saved;
    xl_scaler_capture(ctx, &saved);
    xl_scaler_restore(ctx, state);
    mach64_scaler_draw(ctx);
    xl_scaler_restore(ctx, &saved);
}

static void
mach64_scaler_submit(mach64_3d_t *ctx)
{
    mach64_t *m = ctx->mach64;
    unsigned width = (m->dst_height_width >> 16) & 0x1fff;
    unsigned height = m->dst_height_width & 0x1fff;
    int intra = mach64_idct_intra(m);
    if (m->idct && (ctx->regs[RP_ALPHA_TST_CNTL >> 2] & RP_IDCT_EN) &&
        (intra || (((ctx->regs[SCALE_3D_CNTL >> 2] >> ALPHA_FOG_SHIFT) & 3) == ALPHA_FOG_BLEND))) {
        xl_scaler_state_t *s = malloc(sizeof(*s));
        if (!s)
            return;
        xl_scaler_capture(ctx, s);
        s->intra = intra;
        mach64_idct_defer(m, s, ((width + 7) / 8) * ((height + 7) / 8), xl_scaler_render);
        return;
    }
    mach64_scaler_draw(ctx);
}

/* A write that completes its register, the last byte of a byte or word
   write or a dword one. */
static int
mach64_3d_write_complete(uint32_t addr, uint32_t type)
{
    if (type == FIFO_WRITE_DWORD)
        return (addr & 3) == 0;
    if (type == FIFO_WRITE_WORD)
        return (addr & 3) == 2;
    return (addr & 3) == 3;
}

static uint32_t
mach64_3d_merge_write(uint32_t old, uint32_t addr, uint32_t val, uint32_t type)
{
    int n = (type == FIFO_WRITE_DWORD) ? 4 : ((type == FIFO_WRITE_WORD) ? 2 : 1);

    for (int i = 0; i < n; i++) {
        unsigned shift = ((addr + i) & 3) * 8;

        old = (old & ~(0xffu << shift)) | (((val >> (i * 8)) & 0xff) << shift);
    }
    return old;
}

/*
 * A scaled rectangle starts on DST_WIDTH, DST_HEIGHT_WIDTH or DST_X_WIDTH as
 * a 2D one does, with the width's top bit clear. The scaler then takes the
 * destination from the write here, ahead of the 2D FIFO, where its source
 * would be no pixel the 2D engine has.
 */
static int
mach64_scaler_start(uint32_t addr, uint32_t val, uint32_t type)
{
    uint32_t reg = addr & ~3;
    unsigned top = (type == FIFO_WRITE_DWORD) ? 24 : ((type == FIFO_WRITE_WORD) ? 8 : 0);

    if ((reg != 0x110) && (reg != 0x118) && (reg != 0x11c))
        return 0;
    return mach64_3d_write_complete(addr, type) && !((val >> top) & 0x80);
}

/* DST_X, DST_Y, DST_Y_X, DST_HEIGHT, DST_WIDTH, DST_HEIGHT_WIDTH and
   DST_X_WIDTH as they set DST_Y_X and DST_HEIGHT_WIDTH. */
static void
mach64_scaler_write_dst(mach64_t *mach64, uint32_t addr, uint32_t val, uint32_t type)
{
    int n = (type == FIFO_WRITE_DWORD) ? 4 : ((type == FIFO_WRITE_WORD) ? 2 : 1);

    for (int i = 0; i < n; i++) {
        uint32_t byte_addr = (addr + i) & 0x3ff;
        uint32_t byte      = (val >> (i * 8)) & 0xff;

        if (((byte_addr >= 0x104) && (byte_addr <= 0x105)) || ((byte_addr >= 0x11c) && (byte_addr <= 0x11d)))
            mach64->dst_y_x = mach64_3d_merge_write(mach64->dst_y_x, byte_addr + 2, byte, FIFO_WRITE_BYTE);
        else if (((byte_addr >= 0x108) && (byte_addr <= 0x109)) || ((byte_addr >= 0x10c) && (byte_addr <= 0x10f)))
            mach64->dst_y_x = mach64_3d_merge_write(mach64->dst_y_x, byte_addr, byte, FIFO_WRITE_BYTE);
        else if ((byte_addr >= 0x110) && (byte_addr <= 0x111))
            mach64->dst_height_width = mach64_3d_merge_write(mach64->dst_height_width, byte_addr + 2, byte, FIFO_WRITE_BYTE);
        else if (((byte_addr >= 0x114) && (byte_addr <= 0x115)) || ((byte_addr >= 0x118) && (byte_addr <= 0x11b)) ||
                 ((byte_addr >= 0x11e) && (byte_addr <= 0x11f)))
            mach64->dst_height_width = mach64_3d_merge_write(mach64->dst_height_width, byte_addr, byte, FIFO_WRITE_BYTE);
    }
}

/* The registers only the 3D engine and the scaler have. */
static int
mach64_3d_register(uint32_t reg)
{
    return ((reg >= TRAIL_BRES_ERR) && (reg <= Z_CNTL)) || ((reg >= TEX_0_OFF) && (reg <= TEX_10_OFF)) ||
           ((reg >= SCALE_Y_PITCH) && (reg <= SCALE_VACC)) || (reg == SCALE_3D_CNTL) ||
           ((reg >= S_X_INC2) && (reg <= TEX_SIZE_PITCH)) || (reg == TEX_PALETTE) || ((reg >= RED_X_INC) && (reg <= ALPHA_START));
}

/* The registers a draw steps: the starts, the first-order S/T increments
   (SCALE_Y_PITCH is S_Y_INC) and SCALE_VACC. */
static int
mach64_3d_accumulator(uint32_t reg)
{
    switch (reg) {
        case RED_START:
        case GREEN_START:
        case BLUE_START:
        case ALPHA_START:
        case Z_START:
        case S_START:
        case T_START:
        case S_XINC_START:
        case T_XINC_START:
        case S_Y_INC:
        case T_Y_INC:
        case SCALE_Y_PITCH:
        case SCALE_VACC:
            return 1;
        default:
            return 0;
    }
}

/* SCALE_Y_PITCH, SCALE_X_INC and SCALE_Y_INC are also at S_Y_INC, RED_X_INC
   and GREEN_X_INC: one register at two addresses. */
static uint32_t
mach64_3d_alias(uint32_t reg)
{
    switch (reg) {
        case SCALE_Y_PITCH:
            return S_Y_INC;
        case S_Y_INC:
            return SCALE_Y_PITCH;
        case SCALE_X_INC:
            return RED_X_INC;
        case RED_X_INC:
            return SCALE_X_INC;
        case SCALE_Y_INC:
            return GREEN_X_INC;
        case GREEN_X_INC:
            return SCALE_Y_INC;
        default:
            return 0;
    }
}

/*
 * The 3D registers, the setup engine's among them, are written through the
 * FIFO in turn with the 2D ones, and a draw runs on the engine thread with
 * the write that starts it. A read of one from the CPU waits for the FIFO
 * to run out.
 */
static void
mach64_3d_sync(mach64_3d_t *ctx)
{
    mach64_wait_fifo_idle(ctx->mach64);
}

/*
 * GUI_STAT. Its free entry count is of the 48-entry FIFO, and the Windows 95
 * HAL waits for room for more than 32 before its first draw. The scissor
 * bits compare DST_X/DST_Y with the scissors at all times; the HAL reads them
 * while it sets the 3D engine up. A real II+DVD has them at bits 8-11, as
 * the VT book does, compared with its 13-bit horizontal scissors.
 */
static uint32_t
mach64_3d_gui_stat(mach64_t *mach64)
{
    uint32_t used    = mach64_status_fifo_used(mach64);
    uint32_t ret;
    int      busy    = (used != 0);
    int      shift   = mach64_rage2_family(mach64) ? 4 : 0;
    int      sc_bits = mach64_3d_sc_x_bits(mach64);
    int      dst_x;
    int      dst_y;

    ret = ((used >= mach64_fifo_depth(mach64)) ? 0 : (mach64_fifo_depth(mach64) - used)) << 16;
    if (busy || mach64->accel.busy)
        ret |= 0x01; /* GUI_ACTIVE */

    dst_x = mach64_3d_sign_extend(mach64->dst_y_x >> 16, 13);
    dst_y = mach64_3d_sign_extend(mach64->dst_y_x, 15);
    if (dst_x < mach64_3d_sign_extend(mach64->sc_left_right, sc_bits))
        ret |= 0x10 << shift; /* DSTX_LT_SCISSOR_LEFT */
    if (dst_x > mach64_3d_sign_extend(mach64->sc_left_right >> 16, sc_bits))
        ret |= 0x20 << shift; /* DSTX_GT_SCISSOR_RIGHT */
    if (dst_y < mach64_3d_sign_extend(mach64->sc_top_bottom, 15))
        ret |= 0x40 << shift; /* DSTY_LT_SCISSOR_TOP */
    if (dst_y > mach64_3d_sign_extend(mach64->sc_top_bottom >> 16, 15))
        ret |= 0x80 << shift; /* DSTY_GT_SCISSOR_BOTTOM */
    return ret;
}

/*
 * Real II+DVD and PCI IIC cards read packed coordinate and scissor registers
 * as 0, and their halves as their fields: DST_X, SC_LEFT and SC_RIGHT 13
 * bits, DST_Y, SC_TOP and SC_BOTTOM 15. Returns 0 for the other registers.
 */
static int
mach64_3d_rage2_field_read(const mach64_t *mach64, uint32_t reg, uint32_t *val)
{
    switch (reg) {
        case 0x10c: /* DST_Y_X */
        case 0x118: /* DST_HEIGHT_WIDTH */
        case 0x11c: /* DST_X_WIDTH */
        case DST_Y_X_ALIAS:
        case 0x2a8: /* SC_LEFT_RIGHT */
        case 0x2b4: /* SC_TOP_BOTTOM */
        case 0x2e8: /* DST_X_Y */
        case 0x2ec: /* DST_WIDTH_HEIGHT */
            *val = 0;
            return 1;
        case 0x104: /* DST_X */
            *val = (mach64->dst_y_x >> 16) & 0x1fff;
            return 1;
        case 0x108: /* DST_Y */
            *val = mach64->dst_y_x & 0x7fff;
            return 1;
        case 0x2a0: /* SC_LEFT */
            *val = mach64->sc_left_right & 0x1fff;
            return 1;
        case 0x2a4: /* SC_RIGHT */
            *val = (mach64->sc_left_right >> 16) & 0x1fff;
            return 1;
        case 0x2ac: /* SC_TOP */
            *val = mach64->sc_top_bottom & 0x7fff;
            return 1;
        case 0x2b0: /* SC_BOTTOM */
            *val = (mach64->sc_top_bottom >> 16) & 0x7fff;
            return 1;
        default:
            return 0;
    }
}

static int mach64_3d_ragepro_register(uint32_t reg);

/*
 * Reads the GUI register at addr for the GT-B. Returns 0 to leave it to the
 * 2D engine; otherwise *val is the whole dword holding it.
 */
int
mach64_3d_read(mach64_t *mach64, uint32_t addr, uint32_t *val)
{
    mach64_3d_t *ctx  = mach64->gt3d;
    uint32_t     reg  = addr & 0x3fc;
    uint32_t     used = 0;

    if (mach64_rage2_family(mach64) && mach64_3d_rage2_field_read(mach64, reg, val)) {
        /* Again once the FIFO has run. */
        mach64_3d_sync(ctx);
        return mach64_3d_rage2_field_read(mach64, reg, val);
    }

    switch (reg) {
        case GUI_STAT:
            *val = mach64_3d_gui_stat(mach64);
            return 1;
        case FIFO_STAT:
            /* On the 3D RAGE FIFO_STAT has a bit for each full
               entry past the first 16, "if there are 23 full entries, then
               bits 6:0 will be set" (RRG-G02700 4-101); the free entries are
               GUI_STAT's FIFO_CNT. */
            used = mach64_status_fifo_used(mach64);
            if (mach64->ragepro || mach64->rage2c) {
                /* The IIC/Pro's 16 bits stand for their whole FIFO, a
                   sixteenth of it each, filling from bit 0 (the DRI
                   driver waits for "slots <= 0x8000 >> entries"). */
                uint32_t step = mach64_fifo_depth(mach64) / 16;

                used = (used + step - 1) / step;
                *val = (used >= 16) ? 0xffff : ((1u << used) - 1);
                return 1;
            }
            used = (used > 16) ? (used - 16) : 0;
            *val = (used >= 16) ? 0xffff : ((1u << used) - 1);
            return 1;
        case DST_BRES_LNTH:
            /* The 2D line length, unless the last command was a 3D one. */
            mach64_3d_sync(ctx);
            if (!(ctx->regs[DST_BRES_LNTH >> 2] & DRAW_TRAP))
                return 0;
            *val = ctx->regs[DST_BRES_LNTH >> 2];
            return 1;
        case LEAD_BRES_LNTH:
            mach64_3d_sync(ctx);
            *val = ctx->regs[DST_BRES_LNTH >> 2];
            return 1;
        default:
            if (mach64->ragepro && (reg == RP_TEX_PALETTE_INDEX || reg == TEX_PALETTE)) {
                mach64_3d_sync(ctx);
                if (reg == RP_TEX_PALETTE_INDEX)
                    *val = ctx->texture_palette_index;
                else {
                    *val = mach64_3d_texture_palette_word(ctx, ctx->texture_palette_index * 2);
                    ctx->texture_palette_index = (ctx->texture_palette_index + 1) & RP_TEX_PALETTE_INDEX_MASK;
                }
                return 1;
            }
            if (mach64->ragepro && mach64_3d_ragepro_register(reg)) {
                mach64_3d_sync(ctx);
                *val = ctx->regs[reg >> 2];
                return 1;
            }
            if (mach64_rage2_family(mach64) && (reg == TEX_PALETTE)) {
                mach64_3d_sync(ctx);
                *val = 0;
                return 1;
            }
            if (!mach64_3d_register(reg))
                return 0;
            mach64_3d_sync(ctx);
            *val = mach64_3d_visible_reg(reg, ctx->regs[reg >> 2]);
            return 1;
    }
}

/*
 * A write to DST_BRES_LNTH or its 3D address LEAD_BRES_LNTH. Byte and word
 * writes land in the 3D copy as they come, as a driver may write the low
 * length bits before DRAW_TRAP. Returns 0 for a 2D line, which goes on to
 * the 2D engine.
 */
static int
mach64_3d_write_length(mach64_3d_t *ctx, uint32_t addr, uint32_t val, uint32_t type)
{
    mach64_t *mach64   = ctx->mach64;
    uint32_t  cmd      = mach64_3d_merge_write(ctx->regs[DST_BRES_LNTH >> 2], addr, val, type);
    int       complete = mach64_3d_write_complete(addr, type);

    if (mach64_rage2_family(mach64))
        mach64->dst_height_width = mach64_rage2_bres_lnth_size(cmd);

    if (complete) {
        /* A line command loads TRAIL_X, LINE_DIS ones included; a trapezoid
           keeps it unless bit 31 is set (VT/RAGE RRG 4-46). */
        if (!(cmd & DRAW_TRAP) || (cmd & LINE_DIS)) {
            ctx->trail_x     = mach64_3d_sign_extend(cmd >> 16, 13);
            ctx->trail_valid = 1;
        }

        if (mach64_3d_is_line(ctx, cmd)) {
            ctx->regs[DST_BRES_LNTH >> 2] = cmd;
            mach64->dst_bres_lnth         = mach64_3d_merge_write(mach64->dst_bres_lnth, addr, val, type);
            mach64_3d_draw_line(ctx, cmd);
            return 1;
        }
    }

    ctx->regs[DST_BRES_LNTH >> 2] = cmd;
    if (!(cmd & DRAW_TRAP) && ((addr & ~3) != LEAD_BRES_LNTH))
        return 0;
    if ((cmd & DRAW_TRAP) && complete)
        mach64_3d_draw_trapezoid(ctx, cmd);
    return 1;
}

/*
 * Writes the GUI register at addr for the GT-B, as the FIFO takes it.
 * Returns 0 for a register of the 2D engine, which takes it then.
 */
int
mach64_3d_write(mach64_t *mach64, uint32_t addr, uint32_t val, uint32_t type)
{
    mach64_3d_t *ctx = mach64->gt3d;
    uint32_t     reg;
    uint32_t     alias;

    addr &= 0x3ff;
    reg = addr & ~3;

    /* The Rage Pro's own block 0 registers; its bus master's
       (vid_ati_mach64_ragepro.c) have been seen before the FIFO. */
    if (mach64->ragepro) {
        if (reg == RP_TEX_PALETTE_INDEX) {
            ctx->texture_palette_index = mach64_3d_merge_write(ctx->texture_palette_index, addr, val, type) &
                                         RP_TEX_PALETTE_INDEX_MASK;
            return 1;
        }
        if (reg == TEX_PALETTE)
            return 1; /* Read-only on Rage Pro. */

        /* Native XL MCAM batches use the combined scaler aliases:
           E0 pitches, E2 source/reset, E3 destination, E4 draw dimensions.
           The E4 launch is present in ATIMCRAE's native command stream;
           it is not a Rage Pro specular/triangle command. */
        if (mach64->idct && reg == XL_SCALE_DST_HEIGHT_WIDTH) {
            ctx->regs[reg >> 2] = mach64_3d_merge_write(ctx->regs[reg >> 2], addr, val, type);
            if (mach64_3d_write_complete(addr, type)) {
                mach64->dst_height_width = ctx->regs[reg >> 2];
                if (((ctx->regs[SCALE_3D_CNTL >> 2] >> SCALE_3D_FCN_SHIFT) & 3) == FCN_SCALE)
                    mach64_scaler_submit(ctx);
            }
            return 1;
        }
        if (mach64_3d_ragepro_register(reg)) {
            ctx->regs[reg >> 2] = mach64_3d_merge_write(ctx->regs[reg >> 2], addr, val, type);
            /* J5.30's CI8 GDI bitmap expansion uses the Rage Pro alias
               to load a new source and restart both scaler accumulators.
               Leaving these at the preceding palette-cache upload makes
               ATI's display-property bitmaps sample the staging buffer. */
            if ((reg == RP_SCALE_OFF_ACC) && mach64_3d_write_complete(addr, type)) {
                ctx->regs[SCALE_Y_OFF >> 2] = ctx->regs[reg >> 2];
                ctx->regs[SCALE_HACC >> 2] = 0;
                ctx->regs[SCALE_VACC >> 2] = 0;
            }
            if (mach64->idct && mach64_3d_write_complete(addr, type)) {
                if (reg == RP_SCALE_PITCH_BOTH) {
                    ctx->regs[SCALE_Y_PITCH >> 2] = ctx->regs[reg >> 2] & 0x1fff;
                    ctx->regs[0x368 >> 2] = (ctx->regs[reg >> 2] >> 16) & 0x1fff;
                } else if (reg == RP_SCALE_DST_Y_X)
                    mach64->dst_y_x = ctx->regs[reg >> 2];
            }
            return 1;
        }
    }

    /* A scaled rectangle, started from the destination's size. */
    if (mach64_scaler_start(addr, val, type) && (((ctx->regs[SCALE_3D_CNTL >> 2] >> SCALE_3D_FCN_SHIFT) & 3) == FCN_SCALE)) {
        if (!(ctx->regs[SCALE_3D_CNTL >> 2] & SRC_3D_SEL) && (((mach64->dp_src >> 8) & 7) == SRC_3D)) {
            mach64_scaler_write_dst(mach64, addr, val, type);
            mach64_scaler_draw(ctx);
            return 1;
        }
    }

    switch (reg) {
        case DST_Y_X_ALIAS:
            /* A write-only DST_Y_X; the HAL sets trapezoids up through it. */
            mach64->dst_y_x = mach64_3d_merge_write(mach64->dst_y_x, addr, val, type);
            return 1;
        case DST_BRES_LNTH:
        case LEAD_BRES_LNTH:
            return mach64_3d_write_length(ctx, addr, val, type);
        case TEX_PALETTE:
            ctx->regs[reg >> 2] = mach64_3d_merge_write(ctx->regs[reg >> 2], addr, val, type);
            if (mach64_3d_write_complete(addr, type)) {
                if (mach64_rage2_family(mach64))
                    mach64_3d_dac_palette_store(mach64, ctx->regs[reg >> 2]);
                else
                    mach64_3d_texture_palette_store(ctx->texture_palette, ctx->regs[reg >> 2]);
            }
            return 1;
        default:
            break;
    }

    if (!mach64_3d_register(reg))
        return 0;

    /* With SCALE_3D_FCN 0 real II+DVD and PCI IIC accumulators ignore writes,
       and keep what the last draw left in them: SCALE_3D_CNTL comes first. */
    if (mach64_rage2_family(mach64) && !((ctx->regs[SCALE_3D_CNTL >> 2] >> SCALE_3D_FCN_SHIFT) & 3) && mach64_3d_accumulator(reg))
        return 1;

    /* The register keeps only its own field, after every partial write. */
    ctx->regs[reg >> 2] = mach64_3d_visible_reg(reg, mach64_3d_merge_write(ctx->regs[reg >> 2], addr, val, type));
    ctx->tex_hidden &= ~mach64_3d_tex_hidden_bit(reg);
    alias = mach64_3d_alias(reg);
    if (alias) {
        ctx->regs[alias >> 2] = ctx->regs[reg >> 2];
        ctx->tex_hidden &= ~mach64_3d_tex_hidden_bit(alias);
    }
    return 1;
}

/*
 * The 3D Rage Pro's setup engine.
 *
 * The Rage Pro takes a triangle as its three vertices and the reciprocal of
 * its doubled area, and works the edges and gradients out itself, where the
 * GT-B wants trapezoids set up by the driver. Its registers are in block 1
 * (MM index 190h-1CFh); ATI documents them in no manual we have, so the
 * formats are those the open drivers write (XFree86/X.Org's mach64 driver,
 * atimach64render.c and atiregs.h, and the DRI driver, mach64_tris.c):
 *
 *   VERTEX_n_X_Y      X in 31:16 and Y in 15:0, signed, quarter pixels
 *   VERTEX_n_Z        Z in 31:16 with 16 fraction bits below (the DRI
 *                     driver sends its 16.1 depth shifted left by 15)
 *   VERTEX_n_ARGB     8:8:8:8 shading, VERTEX_n_SPEC_ARGB the specular
 *                     color, its alpha the fog factor
 *   VERTEX_n_S/T/W    IEEE single floats: S and T normalized to the map,
 *                     W = 1/w; with TEX_ST_DIRECT (TEX_CNTL 19) S and T come
 *                     multiplied by W, else the engine multiplies them
 *   ONE_OVER_AREA     IEEE single, 1 / ((x1-x3)(y2-y3) - (y1-y3)(x2-x3)) in
 *                     pixels: the sign gives the winding
 *
 * A write of ONE_OVER_AREA (at any of its three addresses, unless SETUP_CNTL
 * has DONT_START_TRI or DONT_START_ANY) or of ONE_OVER_AREA_UC (always) draws
 * the triangle of the vertices as they are: the drivers draw a quad's second
 * half by rewriting vertex 1 only. MM 1ABh-1BFh hold the same registers again
 * grouped by kind (all S, all T ... all X_Y), for packed DMA writes.
 *
 * The pixels are sampled at their centres with the top-left rule, and every
 * value is interpolated in the plane its three vertices give it, the red,
 * green and blue channels truncated to 8 bits and alpha rounded; S/W, T/W and W in screen space, then divided, which is the chip's
 * perspective correction. (ATI's Windows 2000 driver, atidrab, adds half a
 * pixel to Direct3D's coordinates: alphabox, sampling at the centres of
 * those, matched Direct3D's software rasteriser pixel for pixel.) A pixel
 * then goes through the texture
 * (primary and, with TEX_CNTL TEXTURE_COMPOSITE, the composite one), the
 * texture lighting, specular addition, fog, the alpha test, Z, blending and
 * the dither of the GT-B's pipeline above.
 */

/* The attributes of a vertex as written. */
enum {
    RP_S,
    RP_T,
    RP_W,
    RP_SPEC,
    RP_Z,
    RP_ARGB,
    RP_XY
};

static float
mach64_rp_float(uint32_t raw)
{
    float f;

    memcpy(&f, &raw, sizeof(f));
    return f;
}

/* Is reg (a block 0 offset) one of the Rage Pro's own 3D registers? */
static int
mach64_3d_ragepro_register(uint32_t reg)
{
    switch (reg) {
        case RP_ALPHA_TST_CNTL:
        case RP_SECONDARY_STW_EXP ... RP_SECONDARY_T_START:
        case RP_STW_EXP:
        case RP_LOG_MAX_INC:
        case RP_W_X_INC:
        case RP_W_Y_INC:
        case RP_W_START:
        case 0x368: /* SECONDARY_SCALE_PITCH */
        case RP_TEX_CNTL:
        case RP_SECONDARY_TEX_OFF:
        case RP_SCALE_PITCH_BOTH ... (RP_SCALE_PITCH_BOTH + 0x0c): /* and SCALE_OFF_ACC, SCALE_DST_Y_X */
        case RP_COMPOSITE_SHADOW_ID:
        case RP_SPECULAR_FIRST ... RP_SPECULAR_LAST:
            return 1;
        default:
            return 0;
    }
}

/* A map of the Rage Pro's texture: its size from TEX_SIZE_PITCH (the
   primary's in 11:0, the composite's in 27:16), clamps per axis. */
typedef struct mach64_rp_map_t {
    mach64_3d_texture_t tex; /* for mach64_3d_texel_at: base, width, format, key */
    int                 w;   /* texels across: the pitch, 2^(3:0) */
    int                 h;
    int                 clamp_s;
    int                 clamp_t;
    int                 agp; /* TEX_SRC_AGP: in system memory, AGP_BASE + the offset */
    int                 vq;  /* TEX_VQ: the map is a map of codebook indices, one per 2x2 texels */
    const uint32_t     *tile_u; /* TEXTURE_TILING: where texel u, v of the map is, */
    const uint32_t     *tile_v; /* as tile_u[u] ^ tile_v[v]; NULL when it is linear */
} mach64_rp_map_t;

/*
 * Tiled textures (TEX_CNTL TEXTURE_TILING, and COMPOSITE_TEX_TILING for the
 * composite one). No document we have describes the layout; this is what
 * ATI's Windows 9x driver (macxw4 5.30) leaves in AGP memory, worked out
 * from 3DMark 99's textures: 4x4 texel tiles, their texels in rows, and
 * the tiles in Morton order, X first. As texel address bits, from the
 * lowest: x0 x1 y0 y1, then x2 y2 x3 y3 and on, a map's missing bits left
 * out, so a narrow map's remaining y bits (or a short one's x bits) come
 * last; and x5's bit holds x5 XOR y5, which turns every other 32-row band
 * of 32-texel blocks about (a bank swizzle). Checked on the font, the HUD
 * and the wall textures of 3DMark 99 against their source images.
 *
 * 32 bpp textures (3DMark 99 on a 32 bpp desktop) are tiled otherwise: the
 * texels wholly in Morton order, X first (x0 y0 x1 y1 and on), with y4
 * holding y4 XOR x5. That is the same byte address bit as the 16 bpp x5,
 * the swizzle being of memory, not of texels. Found by de-tiling 3DMark
 * 99's 64x64 to 256x256 maps every way and keeping the smoothest, then
 * telling it from its transpose by the HUD's lettering.
 *
 * 8 bpp uses x0 x1 y0 x2 y1 y2, then x3 y3 x4 y4 and so on,
 * with y5 XOR x6. This matches all 65536 bytes of Forsaken's 256x256
 * menu texture against its original bitmap. Each format's bank XOR
 * therefore lands on byte address bit 11.
 *
 * mach64_rp_tile[depth][l2w][l2h] holds, for 8/16/32 bpp and a 2^l2w x 2^l2h map, each u's
 * and each v's share of the texel index, to be XORed: 1024 entries for u,
 * then 1024 for v.
 */
static uint32_t *mach64_rp_tile[3][11][11];

static void
mach64_rp_tile_init(void)
{
    if (mach64_rp_tile[0][0][0])
        return;
    for (int depth = 0; depth < 3; depth++)
        for (int l2w = 0; l2w <= 10; l2w++)
            for (int l2h = 0; l2h <= 10; l2h++) {
                uint32_t *t     = calloc(2048, sizeof(uint32_t));
                int       first = (depth == 2) ? 0 : ((depth == 0) ? 3 : 2);
                int       xbit[10];
                int       ybit[10];
                int       pos = 0;

                if (depth == 0) {
                    /* 0..9 name X bits, 10..19 name Y bits. */
                    static const int prefix[] = { 0, 1, 10, 2, 11, 12 };
                    for (unsigned i = 0; i < sizeof(prefix) / sizeof(prefix[0]); i++) {
                        int bit = prefix[i] % 10;
                        if (prefix[i] < 10) {
                            if (bit < l2w)
                                xbit[bit] = pos++;
                        } else if (bit < l2h)
                            ybit[bit] = pos++;
                    }
                } else {
                    for (int i = 0; i < first; i++)
                        if (i < l2w)
                            xbit[i] = pos++;
                    for (int i = 0; i < first; i++)
                        if (i < l2h)
                            ybit[i] = pos++;
                }
                for (int i = first; i < 10; i++) {
                    if (i < l2w)
                        xbit[i] = pos++;
                    if (i < l2h)
                        ybit[i] = pos++;
                }
                for (int c = 0; c < 1024; c++)
                    for (int i = 0; i < 10; i++) {
                        if ((i < l2w) && ((c >> i) & 1))
                            t[c] |= 1u << xbit[i];
                        if ((i < l2h) && ((c >> i) & 1))
                            t[1024 + c] |= 1u << ybit[i];
                    }
                /* The bank swizzle of byte address bit 11. */
                if ((depth == 0) && (l2w > 6) && (l2h > 5))
                    for (int c = 0; c < 1024; c++)
                        if ((c >> 6) & 1)
                            t[c] ^= 1u << ybit[5];
                if ((depth == 1) && (l2w > 5) && (l2h > 5))
                    for (int c = 0; c < 1024; c++)
                        if ((c >> 5) & 1)
                            t[1024 + c] ^= 1u << xbit[5];
                if ((depth == 2) && (l2w > 5) && (l2h > 4))
                    for (int c = 0; c < 1024; c++)
                        if ((c >> 5) & 1)
                            t[c] ^= 1u << ybit[4];
                mach64_rp_tile[depth][l2w][l2h] = t;
            }
}

static void
mach64_rp_map_tiled(mach64_rp_map_t *map)
{
    int depth = (map->tex.bpp == 4) ? 2 : ((map->tex.bpp == 2) ? 1 : 0);
    const uint32_t *t;

    /* A VQ map's bytes are its index map, w/2 by h/2 of them. */
    if (map->vq)
        t = mach64_rp_tile[0][(map->w > 1) ? (log2i(map->w) - 1) : 0][(map->h > 1) ? (log2i(map->h) - 1) : 0];
    else
        t = mach64_rp_tile[depth][log2i(map->w)][log2i(map->h)];

    map->tile_u = t;
    map->tile_v = t + 1024;
}

typedef struct mach64_rp_texture_t {
    int                    levels; /* maps[0] the largest */
    mach64_rp_map_t        maps[11];
    const mach64_rp_map_t *active_map;
    int                    active_bilinear;
    int                    bilinear_mag;
    int                    blend_fcn; /* TEX_BLEND_FCN, or the composite's 2 or 0 */
    double                 lod_bias;  /* log2 of the threshold stride (the composite) */
    int                    bias16;    /* the LOD bias field, sixteenths of a level (the primary) */
    int                    lod_used;  /* there are levels, or the filters differ */
} mach64_rp_texture_t;

typedef struct mach64_rp_tex_cache_t {
    int                 pri_valid;
    uint32_t            pri_cntl;
    uint32_t            pri_tex_cntl;
    uint32_t            pri_tsp;
    uint32_t            pri_dp_pix;
    uint32_t            pri_clr_cntl;
    uint32_t            pri_clr_clr;
    uint32_t            pri_clr_mask;
    uint32_t            pri_off[11];
    mach64_rp_texture_t pri_tx;
    int                 comp_valid;
    uint32_t            comp_mip_dis;
    uint32_t            comp_tex_cntl;
    uint32_t            comp_tsp;
    uint32_t            comp_dp_pix;
    uint32_t            comp_clr_cntl;
    uint32_t            comp_clr_clr;
    uint32_t            comp_clr_mask;
    uint32_t            comp_off;
    mach64_rp_texture_t comp_tx;
} mach64_rp_tex_cache_t;

static void
mach64_rp_map_level(mach64_3d_t *ctx, mach64_rp_map_t *map, int format, uint32_t base, int l2w, int l2h, int clamp_s, int clamp_t)
{
    mach64_t *mach64 = ctx->mach64;

    memset(map, 0, sizeof(*map));
    if (l2w < 0)
        l2w = 0;
    if (l2h < 0)
        l2h = 0;
    map->w                 = 1 << l2w;
    map->h                 = 1 << l2h;
    map->clamp_s           = clamp_s;
    map->clamp_t           = clamp_t;
    map->tex.format        = format;
    map->tex.dynamic_range = !!(ctx->regs[SCALE_3D_CNTL >> 2] & SCALE_PIX_EXPAND);
    map->tex.bpp           = mach64_3d_bytes_per_pixel(format);
    map->tex.width         = map->w;
    map->tex.width_mask    = map->w - 1;
    map->tex.height_mask   = map->h - 1;
    map->tex.base          = base;
    map->tex.key_fcn       = (((mach64->clr_cmp_cntl >> 24) & 3) == 2) ? (mach64->clr_cmp_cntl & 7) : 0;
    map->tex.key           = mach64->clr_cmp_clr & mach64->clr_cmp_mask;
    map->tex.key_mask      = mach64->clr_cmp_mask;
}

/*
 * VQ textures (TEX_CNTL TEX_VQ, Rage Pro only). The texture is a map of one
 * byte indices, one for each 2x2 block of texels, and a codebook of 256
 * blocks, each four 16-bit texels in the order upper left, upper right,
 * lower left, lower right (the SDK's C3D_CODEBOOKENTRY). The index map is (w/2) x (h/2) bytes at
 * TEX_n_OFF; a mip level takes an index map of its own, and the smallest
 * levels all point at the same last index map.
 *
 * Measured on a real Rage Pro with ATI3DCIF 4.11.2692 (doc/hardware/
 * ati-ragepro-vq.md):
 *
 * - The codebook goes into the 0x800 bytes of the texture cache palette
 *   image the way a CI8 palette does (a Y8 scaler pass). The driver stages it
 *   swizzled: for k below 128, offset 8k holds the upper words of block k
 *   and the lower words of block k + 128, and offset 0x400 + 8k holds the
 *   upper words of block k + 128 and the lower words of block k. The texel
 *   fetch undoes that: see mach64_rp_vq_word_offset.
 * - The codebook words are RGB565 when DP_PIX_WIDTH 31:28 is 2, which is what
 *   the driver writes.
 * - TEX_SIZE_PITCH gives the texture's size in texels, the index map is half
 *   that on each axis.
 *
 * Not measured: whether TEXTURE_TILING tiles the index map (RP_VQ_TILED_INDEX_MAP
 * assumes it does, as an 8 bpp map of w/2 by h/2), and the texel type for a
 * DP_PIX_WIDTH 31:28 of 3, 4 or 15, which no driver we have writes for VQ.
 */
#define RP_VQ_TILED_INDEX_MAP 1

/* The codebook texel type: DP_PIX_WIDTH 31:28 when it names a 16-bit type, else RGB565 (the driver writes 2). */
static int
mach64_rp_vq_texel_format(const mach64_t *mach64)
{
    int format = mach64_3d_src_format(mach64);

    return ((format == 3) || (format == 4) || (format == 15)) ? format : 4;
}

/*
 * Where in the palette image the word of codebook block i, row r (0 upper, 1
 * lower) and column c is. The two halves of the image hold blocks i and
 * i ^ 128 with their lower rows exchanged, so a lower row comes from the
 * other half.
 */
static inline unsigned
mach64_rp_vq_word_offset(unsigned i, unsigned r, unsigned c)
{
    return ((((i >> 7) & 1) ^ r) << 10) + ((i & 127) << 3) + (r << 2) + (c << 1);
}

/* The primary texture and its mip maps: level n is TEX_<size-n>_OFF. */
static int
mach64_rp_texture_init(mach64_3d_t *ctx, mach64_rp_texture_t *tx)
{
    mach64_t *mach64   = ctx->mach64;
    uint32_t  cntl     = ctx->regs[SCALE_3D_CNTL >> 2];
    uint32_t  tex_cntl = ctx->regs[RP_TEX_CNTL >> 2];
    uint32_t  tsp      = ctx->regs[TEX_SIZE_PITCH >> 2];
    int       format   = mach64_3d_src_format(mach64);
    int       l2w      = tsp & 15;
    int       size     = (tsp >> 4) & 15;
    int       l2h      = (tsp >> 8) & 15;
    int       lowest;
    int       bias     = (tex_cntl >> RP_LOD_BIAS_SHIFT) & 15;
    int       vq       = !!(tex_cntl & RP_TEX_VQ);

    if (vq)
        format = mach64_rp_vq_texel_format(mach64);
    if (!mach64_3d_bytes_per_pixel(format))
        return 0;
    if (l2w > 10)
        l2w = 10;
    if (l2h > 10)
        l2h = 10;
    if (size > 10)
        size = 10;
    if (size < l2w)
        size = l2w;
    if (size < l2h)
        size = l2h;
    /* The levels follow the size field, not the offsets: level k of a size-s
       map is read from TEX_(s-k)_OFF whatever those hold. Measured with
       pointers into poison memory, the last map's pointer repeated, and NULL
       (892 of the 904 triangles recorded per mode were analysed): the card's
       frames match this on every triangle. So a driver that repeats the last
       map's pointer gets that map again. That a level at 0 is fetched from
       address 0 is inferred from the black the card shows for NULL levels;
       no capture put distinguishable contents at address 0.
       TEX_SIZE_PITCH 15:12 can still raise the smallest map. */
    if (cntl & MIP_MAP_DISABLE)
        lowest = size;
    else {
        lowest = (tsp >> 12) & 15;
        if (lowest > size)
            lowest = size;
    }
    tx->levels = size - lowest + 1;
    for (int n = 0; n < tx->levels; n++) {
        uint32_t offset = ctx->regs[(TEX_0_OFF >> 2) + size - n];

        mach64_rp_map_level(ctx, &tx->maps[n], format, offset, l2w - n, l2h - n, !!(tex_cntl & RP_TEXTURE_CLAMP_S),
                            !!(tex_cntl & RP_TEXTURE_CLAMP_T));
        tx->maps[n].agp = !!(tex_cntl & RP_TEX_SRC_AGP);
        tx->maps[n].vq  = vq;
        if ((tex_cntl & RP_TEXTURE_TILING) && (!vq || RP_VQ_TILED_INDEX_MAP))
            mach64_rp_map_tiled(&tx->maps[n]);
    }
    tx->bilinear_mag    = !!(cntl & BILINEAR_TEX_EN);
    tx->blend_fcn       = (cntl >> TEX_BLEND_FCN) & 3;
    tx->lod_bias        = 0.0;
    tx->bias16          = bias;
    tx->lod_used        = (tx->levels > 1) || (tx->bilinear_mag != (tx->blend_fcn >= 2));
    tx->active_map      = &tx->maps[0];
    tx->active_bilinear = tx->bilinear_mag;
    return 1;
}

/* The composite texture: one map at SECONDARY_TEX_OFFSET, its format in
   DP_PIX_WIDTH 7:4 (DP_COMPOSITE_PIX_WIDTH). */
static int
mach64_rp_composite_init(mach64_3d_t *ctx, mach64_rp_texture_t *tx)
{
    mach64_t *mach64   = ctx->mach64;
    uint32_t  tex_cntl = ctx->regs[RP_TEX_CNTL >> 2];
    uint32_t  tsp      = ctx->regs[TEX_SIZE_PITCH >> 2];
    int       format   = (mach64->dp_pix_width >> 4) & 15;
    int       l2w      = (tsp >> 16) & 15;
    int       size     = (tsp >> 20) & 15;
    int       l2h      = (tsp >> 24) & 15;
    int       lowest   = (tsp >> 12) & 15;
    uint32_t  base     = ctx->regs[RP_SECONDARY_TEX_OFF >> 2];

    if (!mach64_3d_bytes_per_pixel(format))
        return 0;
    if (l2w > 10 || l2h > 10)
        return 0;
    if (size > 10)
        size = 10;
    if (size < l2w)
        size = l2w;
    if (size < l2h)
        size = l2h;

    /* Its mip maps have no TEX_n_OFF of their own: they follow the largest
       one in memory, each straight after the one above, which is how ATI's
       Windows 9x driver lays out every mip-mapped texture (3DMark 99's
       texture filtering tunnel draws its checkerboard as the composite).
       The smallest is the one TEX_SIZE_PITCH 15:12 names, as for the
       primary texture; the driver fills nothing below it. */
    if (ctx->regs[SCALE_3D_CNTL >> 2] & MIP_MAP_DISABLE)
        lowest = size;
    else if (lowest > size)
        lowest = size;
    tx->levels = size - lowest + 1;
    for (int n = 0; n < tx->levels; n++) {
        mach64_rp_map_level(ctx, &tx->maps[n], format, base, l2w - n, l2h - n, !!(tex_cntl & RP_SEC_TEX_CLAMP_S),
                            !!(tex_cntl & RP_SEC_TEX_CLAMP_T));
        tx->maps[n].agp = !!(tex_cntl & RP_TEX_SRC_AGP); /* both textures are local or both AGP */
        if (tex_cntl & RP_COMPOSITE_TEX_TILING)
            mach64_rp_map_tiled(&tx->maps[n]);
        base += tx->maps[n].w * tx->maps[n].h * tx->maps[n].tex.bpp;
    }
    tx->bilinear_mag    = !!(tex_cntl & RP_COMP_FILTER_BILIN);
    tx->blend_fcn       = (tex_cntl & RP_COMP_BLEND_BILINEAR) ? 2 : 0;
    tx->lod_bias        = 0.0;
    tx->bias16          = 0;
    tx->lod_used        = (tx->levels > 1) || (tx->bilinear_mag != (tx->blend_fcn >= 2));
    tx->active_map      = &tx->maps[0];
    tx->active_bilinear = tx->bilinear_mag;
    return 1;
}

/* A coordinate of a map: wrapped, or with the clamp held at the edges. */
static inline int
mach64_rp_wrap(int i, int size, int clamp)
{
    if (clamp)
        return (i < 0) ? 0 : ((i >= size) ? (size - 1) : i);
    return i & (size - 1);
}

/* len bytes of AGP memory at bus address addr. The chipset's aperture
   (agpgart.c) takes the read to system memory; a page that is plain memory
   there is looked up once a triangle and read in place. */
static inline void
mach64_rp_agp_read(mach64_rp_agp_cache_t *agp, uint32_t addr, void *dst, unsigned len)
{
    uint32_t page = addr & ~0xfffu;
    unsigned slot = (page >> 12) & (MACH64_RP_AGP_PAGES - 1);

    if (((addr & 0xfff) + len) <= 0x1000) {
        if (agp->tag[slot] != (page | 1)) {
            agp->tag[slot] = page | 1;
            agp->ptr[slot] = agpgart_bus_ptr(page, 0x1000);
        }
        if (agp->ptr[slot]) {
            memcpy(dst, agp->ptr[slot] + (addr & 0xfff), len);
            return;
        }
    }
    dma_bm_read(addr, (uint8_t *) dst, len, len);
}

/* A VQ map's texel u, v, as 0xAARRGGBB: the codebook block its 2x2 index names. */
static uint32_t
mach64_rp_texel_vq(mach64_3d_t *ctx, mach64_rp_agp_cache_t *agp, const mach64_rp_map_t *map, int u, int v, int *inhibits)
{
    mach64_t *mach64 = ctx->mach64;
    int       iw     = (map->w > 1) ? (map->w >> 1) : 1;
    int       iu     = u >> 1;
    int       iv     = v >> 1;
    uint32_t  off    = map->tile_u ? (map->tile_u[iu] ^ map->tile_v[iv]) : (uint32_t) (iv * iw + iu);
    uint8_t   index  = 0;
    uint32_t  raw;
    uint32_t  argb;

    if (map->agp)
        mach64_rp_agp_read(agp, mach64->rp.agp_base + map->tex.base + off, &index, 1);
    else
        index = mach64_3d_vram_read8(mach64, map->tex.base + off);
    off = mach64_rp_vq_word_offset(index, v & 1, u & 1);
    raw = mach64_3d_texture_palette_word(ctx, off);
    switch (map->tex.format) {
        case 3:
            argb = mach64_3d_argb1555(raw, map->tex.dynamic_range);
            break;
        case 15:
            argb = mach64_3d_argb4444(raw, map->tex.dynamic_range);
            break;
        default:
            argb = mach64_3d_argb565(raw, map->tex.dynamic_range);
            break;
    }
    *inhibits = mach64_3d_texel_key_inhibits(&map->tex, mach64_3d_texel_key_value(map->tex.format, raw, argb));
    return argb;
}

static inline void
mach64_rp_agp_sync(mach64_t *mach64, mach64_rp_agp_cache_t *agp)
{
    unsigned gen = atomic_load_explicit(&mach64->rp.agp_gen, memory_order_acquire);

    if (agp->gen != gen) {
        memset(agp->tag, 0, sizeof(agp->tag));
        agp->gen = gen;
    }
}

static inline uint32_t
mach64_rp_texel_agp_addr(mach64_3d_t *ctx, mach64_rp_agp_cache_t *agp, const mach64_3d_texture_t *map, uint32_t off, int u,
                         int *inhibits)
{
    mach64_t *mach64 = ctx->mach64;
    uint32_t  addr   = mach64->rp.agp_base + map->base + off;
    uint32_t  raw    = 0;
    uint32_t  argb;

    switch (map->format) {
        case 3:
            mach64_rp_agp_read(agp, addr, &raw, 2);
            argb = mach64_3d_argb1555(raw, map->dynamic_range);
            break;
        case 4:
            mach64_rp_agp_read(agp, addr, &raw, 2);
            argb = mach64_3d_argb565(raw, map->dynamic_range);
            break;
        case 6:
            mach64_rp_agp_read(agp, addr, &raw, 4);
            argb = raw;
            break;
        case 15:
            mach64_rp_agp_read(agp, addr, &raw, 2);
            argb = mach64_3d_argb4444(raw, map->dynamic_range);
            break;
        case 11:
            mach64_rp_agp_read(agp, mach64->rp.agp_base + map->base + off, &raw, 4);
            argb = mach64_3d_rgba_argb(mach64_3d_yuv_to_rgba(ctx, mach64_yuyv_y(raw, u), mach64_yuyv_u(raw), mach64_yuyv_v(raw), 255));
            break;
        default:
            mach64_rp_agp_read(agp, addr, &raw, map->bpp);
            argb = mach64_3d_unpack_argb(ctx, map->format, raw, 1);
            if (map->format == 2) {
                *inhibits = mach64_3d_texel_key_inhibits(map, mach64_3d_texture_palette_texel_index(mach64->dp_pix_width, raw));
                return argb;
            }
            break;
    }
    *inhibits = mach64_3d_texel_key_inhibits(map, mach64_3d_texel_key_value(map->format, raw, argb));
    return argb;
}

__attribute__((unused)) static inline uint32_t
mach64_rp_texel_agp(mach64_3d_t *ctx, mach64_rp_agp_cache_t *agp, const mach64_3d_texture_t *map, int u, int v, int *inhibits)
{
    uint32_t off = (map->format == 11) ? ((uint32_t) (v * map->width + (u & ~1)) * 2u) :
                                         ((uint32_t) (v * map->width + u) * (uint32_t) map->bpp);

    return mach64_rp_texel_agp_addr(ctx, agp, map, off, u, inhibits);
}

static inline uint32_t
mach64_rp_texel_vram_addr(mach64_3d_t *ctx, const mach64_3d_texture_t *map, uint32_t off, int u, int *inhibits)
{
    mach64_t *mach64 = ctx->mach64;
    uint32_t  addr   = map->base + off;
    uint32_t  raw;
    uint32_t  argb;

    switch (map->format) {
        case 3:
            raw  = mach64_3d_vram_read16(mach64, addr);
            argb = mach64_3d_argb1555(raw, map->dynamic_range);
            break;
        case 4:
            raw  = mach64_3d_vram_read16(mach64, addr);
            argb = mach64_3d_argb565(raw, map->dynamic_range);
            break;
        case 6:
            raw  = argb = mach64_3d_vram_read32(mach64, addr);
            break;
        case 15:
            raw  = mach64_3d_vram_read16(mach64, addr);
            argb = mach64_3d_argb4444(raw, map->dynamic_range);
            break;
        case 11:
            raw  = mach64_3d_vram_read32(mach64, addr);
            argb = mach64_3d_rgba_argb(mach64_3d_yuv_to_rgba(ctx, mach64_yuyv_y(raw, u), mach64_yuyv_u(raw), mach64_yuyv_v(raw), 255));
            break;
        default:
            raw  = mach64_3d_vram_read(mach64, addr, map->bpp);
            argb = mach64_3d_unpack_argb(ctx, map->format, raw, 1);
            if (map->format == 2) {
                *inhibits = mach64_3d_texel_key_inhibits(map, mach64_3d_texture_palette_texel_index(mach64->dp_pix_width, raw));
                return argb;
            }
            break;
    }
    *inhibits = mach64_3d_texel_key_inhibits(map, mach64_3d_texel_key_value(map->format, raw, argb));
    return argb;
}

static inline uint32_t
mach64_rp_texel(mach64_3d_t *ctx, mach64_rp_agp_cache_t *agp, const mach64_rp_map_t *map, int u, int v, int *inhibits)
{
    uint32_t idx;
    uint32_t off;

    u = mach64_rp_wrap(u, map->w, map->clamp_s);
    v = mach64_rp_wrap(v, map->h, map->clamp_t);
    if (map->vq)
        return mach64_rp_texel_vq(ctx, agp, map, u, v, inhibits);
    if (map->tex.format == 11) {
        if (map->tile_u) {
            uint32_t i = map->tile_u[u] ^ map->tile_v[v];

            u = i & (map->w - 1);
            v = i / map->w;
        }
        off = (uint32_t) (v * map->w + (u & ~1)) * 2u;
    } else {
        idx = map->tile_u ? (map->tile_u[u] ^ map->tile_v[v]) : (uint32_t) (v * map->w + u);
        off = idx * (uint32_t) map->tex.bpp;
    }
    if (map->agp)
        return mach64_rp_texel_agp_addr(ctx, agp, &map->tex, off, u, inhibits);
    return mach64_rp_texel_vram_addr(ctx, &map->tex, off, u, inhibits);
}

/*
 * The 2x2 filter's texels at u, v to u + 1, v + 1, as mach64_rp_texel gives
 * them, in the order 00, 10, 01, 11: for CI8 and the 16 and 32-bit types the
 * coordinates are wrapped, the type decoded and the key looked at once for
 * the four. A texel's index in the map is v * w + u, or tile_u[u] ^
 * tile_v[v] tiled. A CI8 texel's key is of its palette index.
 */
static inline void
mach64_rp_texels_2x2(mach64_3d_t *ctx, mach64_rp_agp_cache_t *agp, const mach64_rp_map_t *map, int u, int v, uint32_t *c, int *inh)
{
    mach64_t                  *mach64 = ctx->mach64;
    const mach64_3d_texture_t *tex    = &map->tex;
    int                        bpp    = tex->bpp;
    int                        u0;
    int                        u1;
    int                        v0;
    int                        v1;
    uint32_t                   idx[4];
    uint32_t                   raw[4] = { 0, 0, 0, 0 };

    if (map->vq || ((tex->format != 2) && (tex->format != 3) && (tex->format != 4) && (tex->format != 6) && (tex->format != 15))) {
        c[0] = mach64_rp_texel(ctx, agp, map, u, v, &inh[0]);
        c[1] = mach64_rp_texel(ctx, agp, map, u + 1, v, &inh[1]);
        c[2] = mach64_rp_texel(ctx, agp, map, u, v + 1, &inh[2]);
        c[3] = mach64_rp_texel(ctx, agp, map, u + 1, v + 1, &inh[3]);
        return;
    }

    u0 = mach64_rp_wrap(u, map->w, map->clamp_s);
    u1 = mach64_rp_wrap(u + 1, map->w, map->clamp_s);
    v0 = mach64_rp_wrap(v, map->h, map->clamp_t);
    v1 = mach64_rp_wrap(v + 1, map->h, map->clamp_t);
    if (map->tile_u) {
        idx[0] = map->tile_u[u0] ^ map->tile_v[v0];
        idx[1] = map->tile_u[u1] ^ map->tile_v[v0];
        idx[2] = map->tile_u[u0] ^ map->tile_v[v1];
        idx[3] = map->tile_u[u1] ^ map->tile_v[v1];
    } else {
        idx[0] = v0 * map->w + u0;
        idx[1] = v0 * map->w + u1;
        idx[2] = v1 * map->w + u0;
        idx[3] = v1 * map->w + u1;
    }

    if (map->agp) {
        uint32_t base = mach64->rp.agp_base + tex->base;
        uint32_t a0   = base + idx[0] * bpp;
        uint32_t a1   = base + idx[1] * bpp;
        uint32_t a2   = base + idx[2] * bpp;
        uint32_t a3   = base + idx[3] * bpp;

        if ((((a0 ^ a1) | (a0 ^ a2) | (a0 ^ a3)) & ~0xfffu) == 0 && ((a0 & (bpp - 1)) == 0)) {
            uint32_t page = a0 & ~0xfffu;
            unsigned slot = (page >> 12) & (MACH64_RP_AGP_PAGES - 1);

            if (agp->tag[slot] != (page | 1)) {
                agp->tag[slot] = page | 1;
                agp->ptr[slot] = agpgart_bus_ptr(page, 0x1000);
            }
            if (agp->ptr[slot]) {
                const uint8_t *pg = agp->ptr[slot];

                if (bpp == 2) {
                    raw[0] = *(const uint16_t *) (pg + (a0 & 0xfff));
                    raw[1] = *(const uint16_t *) (pg + (a1 & 0xfff));
                    raw[2] = *(const uint16_t *) (pg + (a2 & 0xfff));
                    raw[3] = *(const uint16_t *) (pg + (a3 & 0xfff));
                } else if (bpp == 4) {
                    raw[0] = *(const uint32_t *) (pg + (a0 & 0xfff));
                    raw[1] = *(const uint32_t *) (pg + (a1 & 0xfff));
                    raw[2] = *(const uint32_t *) (pg + (a2 & 0xfff));
                    raw[3] = *(const uint32_t *) (pg + (a3 & 0xfff));
                } else {
                    raw[0] = pg[a0 & 0xfff];
                    raw[1] = pg[a1 & 0xfff];
                    raw[2] = pg[a2 & 0xfff];
                    raw[3] = pg[a3 & 0xfff];
                }
                goto decode;
            }
        }
        mach64_rp_agp_read(agp, a0, &raw[0], bpp);
        mach64_rp_agp_read(agp, a1, &raw[1], bpp);
        mach64_rp_agp_read(agp, a2, &raw[2], bpp);
        mach64_rp_agp_read(agp, a3, &raw[3], bpp);
    } else if (bpp == 4) {
        for (int i = 0; i < 4; i++)
            raw[i] = mach64_3d_vram_read32(mach64, tex->base + idx[i] * 4);
    } else if (bpp == 2) {
        if ((idx[1] == idx[0] + 1) && (idx[3] == idx[2] + 1)) {
            uint32_t p0 = mach64_3d_vram_read32(mach64, tex->base + idx[0] * 2);
            uint32_t p1 = mach64_3d_vram_read32(mach64, tex->base + idx[2] * 2);

            raw[0] = p0 & 0xffff;
            raw[1] = p0 >> 16;
            raw[2] = p1 & 0xffff;
            raw[3] = p1 >> 16;
        } else {
            for (int i = 0; i < 4; i++)
                raw[i] = mach64_3d_vram_read16(mach64, tex->base + idx[i] * 2);
        }
    } else {
        for (int i = 0; i < 4; i++)
            raw[i] = mach64_3d_vram_read8(mach64, tex->base + idx[i]);
    }
decode:

    switch (tex->format) {
        case 2:
            for (int i = 0; i < 4; i++) {
                raw[i] = mach64_3d_texture_palette_texel_index(mach64->dp_pix_width, raw[i]);
                c[i]   = 0xff000000 | (ctx->texture_palette[raw[i]] & 0x00ffffff);
            }
            if (!tex->key_fcn)
                inh[0] = inh[1] = inh[2] = inh[3] = 0;
            else {
                for (int i = 0; i < 4; i++)
                    inh[i] = mach64_3d_texel_key_inhibits(tex, raw[i]);
            }
            return;
        case 3:
            for (int i = 0; i < 4; i++)
                c[i] = mach64_3d_argb1555(raw[i], tex->dynamic_range);
            break;
        case 4:
            for (int i = 0; i < 4; i++)
                c[i] = mach64_3d_argb565(raw[i], tex->dynamic_range);
            break;
        case 6:
            for (int i = 0; i < 4; i++)
                c[i] = raw[i];
            break;
        default:
            for (int i = 0; i < 4; i++)
                c[i] = mach64_3d_argb4444(raw[i], tex->dynamic_range);
            break;
    }

    if (!tex->key_fcn)
        inh[0] = inh[1] = inh[2] = inh[3] = 0;
    else {
        for (int i = 0; i < 4; i++)
            inh[i] = mach64_3d_texel_key_inhibits(tex, mach64_3d_texel_key_value(tex->format, raw[i], c[i]));
    }
}

/* floor() of a sample coordinate, without the library call: exact for any
   value whose integer part an int64_t holds, the others go to floor(). */
static inline double
mach64_rp_floor(double v)
{
    if ((v > -9.0e15) && (v < 9.0e15)) {
        double t = (double) (int64_t) v;

        return (t > v) ? (t - 1.0) : t;
    }
    return floor(v);
}

/*
 * The cell of a 2x2 filter's fraction. a is the coordinate in texels less
 * half a texel, so a whole number is the centre of texel a. The fraction is
 * quantised to bits bits, in cells (m / L, (m + 1) / L] with L = 1 << bits:
 * the left texel is m >> bits and the weight of the right one is
 * m & (L - 1) steps of 1 / L. A coordinate exactly on a cell edge, a texel
 * centre included, takes the lower cell. Measured on a Rage Pro, for the
 * magnification strips of RGB565, ARGB1555, ARGB4444, CI8, CI4, RGB332 and
 * ARGB8888 textures (bits 4) and of VQ textures (bits 3), coordinates a
 * multiple of 1 / 2048 texel apart.
 *
 * The coordinate is rounded to 1 / 4096 of a cell first. This is inferred,
 * not measured: the card told the two sides of an edge apart at 1 / 2048 of
 * a texel (1 / 128 of a cell at 16 steps), which is as fine as the captures
 * went, and the plane evaluation here reaches an edge a hair off (about 1e-7
 * of a texel), so without the rounding 14 of the 7656 probes of the plain
 * strips differ. The effect is that a coordinate up to 1 / 8192 of a cell
 * from an edge, which is 2^-17 texel at bits 4 and 2^-16 at bits 3, is taken
 * for the edge, whichever side it is on, and a coordinate beyond that is not
 * moved. A register-format model of the setup engine's S, T and W gradients
 * (24 less the exponent of fraction bits, the low bits of which are not
 * established) was not tried in its place.
 *
 * bits 8 is the 256 step weight and the floor of the coordinate that this
 * filter had before the measurement, kept for the formats that were not
 * measured.
 */
static inline void
mach64_rp_filter_cell(double a, int bits, int *texel, unsigned *weight)
{
    if (bits >= 8) {
        double f = mach64_rp_floor(a);

        *texel  = (int) f;
        *weight = (unsigned) ((a - f) * 256.0);
        if (*weight > 255)
            *weight = 255;
    } else {
        double  v = a * (double) (4096 << bits) + 0.5;
        int64_t k = (int64_t) v; /* floor of v: v is far inside the range */
        int64_t m;

        if ((double) k > v)
            k--;
        m       = ((k + 4095) >> 12) - 1; /* ceil(k / 4096) - 1 */
        *texel  = (int) (m >> bits);
        *weight = (unsigned) (m & ((1 << bits) - 1)) << (8 - bits);
    }
}

/* The fraction bits of a map's 2x2 filter: measured on a Rage Pro for the
   formats it lists, 3 for a VQ map and 4 for the others; any other format
   (Y8, YUV 4:2:2, AYUV 8888) keeps the 8 bit fraction the filter had before. */
static inline int
mach64_rp_filter_bits(const mach64_rp_map_t *map)
{
    if (map->vq)
        return 3;
    switch (map->tex.format) {
        case 2:  /* CI8, CI4 */
        case 3:  /* ARGB 1555 */
        case 4:  /* RGB 565 */
        case 6:  /* ARGB 8888 */
        case 7:  /* RGB 332 */
        case 15: /* ARGB 4444 */
            return 4;
        default:
            return 8;
    }
}

/* Point sampling rounds to 16 fraction bits, then scales towards zero by
   (1 - 2^-20) so an exact positive texel edge takes the texel below it. */
static inline int
mach64_rp_point_coord(double coord)
{
    if ((coord >= -131072.0) && (coord <= 131072.0)) {
        double  scaled = coord * 65536.0 + 0.5;
        int64_t fixed = (int64_t) scaled;

        fixed -= ((double) fixed > scaled);
        /* The scaled product is exact in binary64 in this range.
           floor(fixed - fixed * 2^-20) is fixed - ceil(fixed * 2^-20). */
        return (int) ((fixed - ((fixed + (1 << 20) - 1) >> 20)) >> 16);
    }
    if (!(coord >= -1.0e9 && coord <= 1.0e9))
        return 0;
    coord = mach64_rp_floor(coord * 65536.0 + 0.5) / 65536.0;
    return (int) mach64_rp_floor(coord * (1.0 - 1.0 / (1 << 20)));
}

static inline uint32_t
mach64_rp_sample_map_scaled(mach64_3d_t *ctx, mach64_rp_agp_cache_t *agp, const mach64_rp_map_t *map, int bilinear, double fs,
                            double ft, int *inhibits)
{
    int      inh[4];
    uint32_t c[4];
    int      u, v;
    int      bits;
    unsigned fu, fv;

    if (map->clamp_s)
        fs = (fs < 0.0) ? 0.0 : ((fs > map->w) ? map->w : fs);
    if (map->clamp_t)
        ft = (ft < 0.0) ? 0.0 : ((ft > map->h) ? map->h : ft);
    if (!bilinear)
        return mach64_rp_texel(ctx, agp, map, mach64_rp_point_coord(fs), mach64_rp_point_coord(ft), inhibits);

    fs -= 0.5;
    ft -= 0.5;
    if (fs > 1.0e9 || fs < -1.0e9)
        fs = 0.0;
    if (ft > 1.0e9 || ft < -1.0e9)
        ft = 0.0;
    bits = mach64_rp_filter_bits(map);
    mach64_rp_filter_cell(fs, bits, &u, &fu);
    mach64_rp_filter_cell(ft, bits, &v, &fv);
    mach64_rp_texels_2x2(ctx, agp, map, u, v, c, inh);
    *inhibits = inh[((fv >= 128) ? 2 : 0) + ((fu >= 128) ? 1 : 0)];
    return mach64_3d_lerp_texel(mach64_3d_lerp_texel(c[0], c[1], fu), mach64_3d_lerp_texel(c[2], c[3], fu), fv);
}

/* One map at s, t (0-1 across it): the nearest texel, or the 2x2 filter of
   the four whose centers surround the point. */
static uint32_t
mach64_rp_sample_map(mach64_3d_t *ctx, mach64_rp_agp_cache_t *agp, const mach64_rp_map_t *map, int bilinear, double s, double t,
                     int *inhibits)
{
    return mach64_rp_sample_map_scaled(ctx, agp, map, bilinear, s * map->w, t * map->h, inhibits);
}

/*
 * A texture at s, t, with lod the log2 of the texels a pixel steps across in
 * the largest map. TEX_BLEND_FCN picks the minifying filter: 0 the nearest
 * texel of the nearest map, 1 the nearest texels of the two maps either side,
 * blended, 2 the 2x2 filter of the nearest map, 3 trilinear; BILINEAR_TEX_EN
 * filters a magnified one. The level steps where lod reaches the bias.
 *
 * The map is the one whose detail the sample has reached, lod truncated,
 * not the nearest; and two maps are blended linearly in texels per pixel,
 * not in its log (halfway from level 1, 2 texels a pixel, to level 2, 4, is
 * 3), as a level read from a floating point exponent and mantissa would
 * be. Both are what Direct3D's software rasteriser does, and what
 * alphabox's Rage Pro matched it with, pixel for pixel.
 */
/* Replaced by mach64_rp_sample_composite above. */

/*
 * The primary texture at s, t, with the level named by the triangle's
 * LOG_MAX_INC less the LOD bias plus -log2 of the pixel's W, in 16.16 log2
 * of texels per pixel: lmi.
 *
 * Measured on a Rage Pro (3DCIF 4.11.2692, mip chain registered): a single
 * level filter shows the level above the value, ceil(lmi / 65536), where
 * the 4 bits at 15:12 are a bit of the mantissa's top three, so any
 * fraction at all steps to the next map. A filter that blends levels shows
 * floor(lmi / 65536) blended toward the next by nibble / 16 (a weight of
 * 16 nibble in 256, the one weight every gray ramp of the card's output
 * agrees with). Nothing is minified at lmi <= 0.
 */
static uint32_t
mach64_rp_sample_lmi(mach64_3d_t *ctx, mach64_rp_agp_cache_t *agp, const mach64_rp_texture_t *tx, double s, double t, int32_t lmi,
                     int *inhibits)
{
    int      top = tx->levels - 1;
    int      last;
    int      level;
    unsigned nibble;
    unsigned frac;
    int      ia;
    int      ib;
    uint32_t a;
    uint32_t b;

    if ((lmi <= 0) || !top)
        return mach64_rp_sample_map(ctx, agp, &tx->maps[0], (lmi <= 0) ? tx->bilinear_mag : (tx->blend_fcn >= 2), s, t, inhibits);

    /* A filter that is bilinear within a map stops two maps short of the
       smallest: the card shows the 4x4 map of a 256 texture however far
       the triangle shrinks it (measured for the filters 1, 2, 5 and 6 of
       ATI3DCIF), where the point-sampled and blending ones reach the 1x1. */
    last   = ((tx->blend_fcn >= 2) && (top >= 2)) ? (top - 2) : top;
    level  = lmi >> 16;
    nibble = (lmi >> 12) & 15;
    switch (tx->blend_fcn) {
        case 1:
        case 3:
            if (level >= last)
                return mach64_rp_sample_map(ctx, agp, &tx->maps[last], tx->blend_fcn == 3, s, t, inhibits);
            frac = nibble * 16;
            a    = mach64_rp_sample_map(ctx, agp, &tx->maps[level], tx->blend_fcn == 3, s, t, &ia);
            b    = mach64_rp_sample_map(ctx, agp, &tx->maps[level + 1], tx->blend_fcn == 3, s, t, &ib);
            *inhibits = (frac >= 128) ? ib : ia;
            return mach64_3d_lerp_texel(a, b, frac);
        default:
            if (lmi & 0xffff)
                level++;
            if (level > last)
                level = last;
            return mach64_rp_sample_map(ctx, agp, &tx->maps[level], tx->blend_fcn == 2, s, t, inhibits);
    }
}

/*
 * LOG_MAX_INC from the largest texel step across the triangle, texels of the
 * largest map per pixel: the exponent in 23:16 and in 15:12 a nibble of the
 * mantissa's top three bits j, 2 j + 1, or 0 for j = 0 (measured: the
 * register reads exactly that for steps of 1 + k/64 times a power of two).
 */
static int32_t
mach64_rp_log_max_inc(double step)
{
    int    e;
    double m;
    int    j;

    if (!(step > 0.0) || !isfinite(step))
        return -(128 << 16);
    m = frexp(step, &e);
    e--;
    j = (int) floor(8.0 * (2.0 * m - 1.0));
    if (j > 7)
        j = 7;
    if (e < -128)
        return -(128 << 16);
    if (e > 127)
        e = 127;
    return (int32_t) (e * 65536 + (j ? (2 * j + 1) : 0) * 4096);
}

/*
 * -log2(w) of a positive W, 16.16, as the chip takes it per pixel: the
 * exponent and, in 15:12, a nibble for the top three bits of the mantissa.
 * The nibbles are measured, with the LOD bias as the probe: they are the
 * ones where the level of a constant-W triangle drops (W 0.5 to 1 in sixteenths
 * of an octave). They follow log2, where LOG_MAX_INC's follow 2 j + 1.
 */
static inline int32_t
mach64_rp_w_term(double w)
{
    static const int8_t nibble[8] = { 0, 2, 5, 7, 9, 11, 13, 14 };
    int                 e;
    int                 j;
    double              scaled = w * (1.0 + 1e-9);
    double              m;

#if (DBL_MANT_DIG == 53) && (DBL_MAX_EXP == 1024)
    uint64_t bits;
    unsigned exponent;

    memcpy(&bits, &scaled, sizeof(bits));
    exponent = (bits >> 52) & 0x7ff;
    if (exponent && (exponent != 0x7ff)) {
        /* frexp's top three fraction bits for positive, normal binary64 W. */
        j = (bits >> 49) & 7;
        return -(((int) exponent - 1023) * 65536 + nibble[j] * 4096);
    }
#endif
    m = frexp(scaled, &e);
    j = (int) floor(8.0 * (2.0 * m - 1.0));
    if (j > 7)
        j = 7;
    return -((e - 1) * 65536 + nibble[j] * 4096);
}

/* A plane: value at the origin and its X and Y gradients. */
typedef struct mach64_rp_plane_t {
    double c, dx, dy;
} mach64_rp_plane_t;

static inline double
mach64_rp_at(const mach64_rp_plane_t *p, double x, double y)
{
    return p->c + p->dx * x + p->dy * y;
}

/* RP_* plane indices */
enum {
    RPP_R,
    RPP_G,
    RPP_B,
    RPP_A,
    RPP_SR,
    RPP_SG,
    RPP_SB,
    RPP_FOG,
    RPP_Z,
    RPP_W,
    RPP_S,
    RPP_T,
    RPP_W2,
    RPP_S2,
    RPP_T2,
    RPP_COUNT
};

/* Alpha blend factors of the Rage Pro: 0 zero, 1 one, 2 the other side's
   color, 3 one minus it, 4 source alpha, 5 one minus it, 6 destination
   alpha, 7 one minus it. */
static int
mach64_rp_blend_factor(int code, rgba_t src, rgba_t dst, int channel, int is_source, int saturate)
{
    int other = mach64_3d_component(is_source ? dst : src, channel);

    switch (code) {
        case 0:
            return 0;
        case 1:
            return 255;
        case 2:
            return other;
        case 3:
            return 255 - other;
        case 4:
            if (saturate && is_source && (channel < 3))
                return (src.a < (255 - dst.a)) ? src.a : (255 - dst.a);
            return src.a;
        case 5:
            return 255 - src.a;
        case 6:
            return dst.a;
        default:
            return 255 - dst.a;
    }
}

static rgba_t
mach64_rp_blend(uint32_t cntl, rgba_t src, rgba_t dst)
{
    int    src_code = (cntl >> ALPHA_BLEND_SRC) & 7;
    int    dst_code = (cntl >> ALPHA_BLEND_DST) & 7;
    int    sat      = !!(cntl & RP_ALPHA_BLEND_SAT);
    int    out[4];
    rgba_t o;

    if (!sat) {
        if ((src_code == 4) && (dst_code == 5)) {
            int sa = src.a + 1;
            int ia = 256 - src.a;

            o.r = ((src.r * sa) >> 8) + ((dst.r * ia) >> 8);
            o.g = ((src.g * sa) >> 8) + ((dst.g * ia) >> 8);
            o.b = ((src.b * sa) >> 8) + ((dst.b * ia) >> 8);
            o.a = mach64_3d_clamp8(mach64_3d_div255(src.a * src.a + dst.a * (255 - src.a) + 127));
            return o;
        }
        if ((src_code == 4) && (dst_code == 1)) {
            int sa = src.a + 1;

            o.r = mach64_3d_clamp8(((src.r * sa) >> 8) + dst.r);
            o.g = mach64_3d_clamp8(((src.g * sa) >> 8) + dst.g);
            o.b = mach64_3d_clamp8(((src.b * sa) >> 8) + dst.b);
            o.a = mach64_3d_clamp8(mach64_3d_div255(src.a * src.a + dst.a * 255 + 127));
            return o;
        }
        if ((src_code == 1) && (dst_code == 1)) {
            o.r = mach64_3d_clamp8(src.r + dst.r);
            o.g = mach64_3d_clamp8(src.g + dst.g);
            o.b = mach64_3d_clamp8(src.b + dst.b);
            o.a = mach64_3d_clamp8(src.a + dst.a);
            return o;
        }
        if (((src_code == 2) && (dst_code == 0)) || ((src_code == 0) && (dst_code == 2))) {
            o.r = mach64_3d_div255(src.r * dst.r + 127);
            o.g = mach64_3d_div255(src.g * dst.g + 127);
            o.b = mach64_3d_div255(src.b * dst.b + 127);
            o.a = mach64_3d_div255(src.a * dst.a + 127);
            return o;
        }
        if ((src_code == 1) && (dst_code == 5)) {
            int ia = 255 - src.a;

            o.r = mach64_3d_clamp8(src.r + mach64_3d_div255(dst.r * ia + 127));
            o.g = mach64_3d_clamp8(src.g + mach64_3d_div255(dst.g * ia + 127));
            o.b = mach64_3d_clamp8(src.b + mach64_3d_div255(dst.b * ia + 127));
            o.a = mach64_3d_clamp8(src.a + mach64_3d_div255(dst.a * ia + 127));
            return o;
        }
    }

    for (int ch = 0; ch < 4; ch++) {
        int s = mach64_3d_component(src, ch);
        int d = mach64_3d_component(dst, ch);

        if ((ch < 3) && !sat && (src_code == 4) && (dst_code == 5))
            out[ch] = ((s * (src.a + 1)) >> 8) + ((d * (256 - src.a)) >> 8);
        else if ((ch < 3) && !sat && (src_code == 4) && (dst_code == 1))
            out[ch] = mach64_3d_clamp8(((s * (src.a + 1)) >> 8) + d);
        else
            out[ch] = mach64_3d_clamp8(mach64_3d_div255(s * mach64_rp_blend_factor(src_code, src, dst, ch, 1, sat) +
                                                        d * mach64_rp_blend_factor(dst_code, src, dst, ch, 0, sat) + 127));
    }
    o.r = out[0];
    o.g = out[1];
    o.b = out[2];
    o.a = out[3];
    return o;
}

/* Does dst's pixel type have an alpha channel? */
static int
mach64_rp_format_has_alpha(int format)
{
    return (format == 3) || (format == 6) || (format == 15);
}

/* ALPHA_DST_SEL: the alpha written with the pixel. */
static int
mach64_rp_dst_alpha(uint32_t alpha_tst, int src_a, int dst_a)
{
    switch ((alpha_tst >> RP_ALPHA_DST_SHIFT) & 7) {
        case 0:
            return 0;
        case 1:
            return 255;
        case 4:
            return src_a;
        case 5:
            return 255 - src_a;
        case 6:
            return dst_a;
        case 7:
            return 255 - dst_a;
        default:
            return src_a;
    }
}

static int
mach64_rp_edge_top_left(int64_t nx, int64_t ny)
{
    return (nx > 0) || ((nx == 0) && (ny > 0));
}

/* What a triangle draw shares. */
struct mach64_rp_tri_t {
    mach64_3d_dst_t     dst;
    uint32_t            cntl;
    uint32_t            tex_cntl;
    uint32_t            alpha_tst;
    uint32_t            z_base;
    int                 z_pitch;
    int                 z_on;
    int                 z_test;
    int                 z_write;
    int                 textured;
    int                 composite;
    int                 secondary_stw;
    int                 texture_light;
    int                 alpha_fog;
    int                 dst_compare;
    uint32_t            dst_compare_mask;
    int                 dp_constant;
    rgba_t              fog;
    rgba_t              flat_shade;
    int                 shade_flat;
    int                 shade_rgb;
    mach64_rp_plane_t   pl[RPP_COUNT];
    mach64_rp_texture_t tex;
    mach64_rp_texture_t tex2;
    int32_t             texture_lmi; /* LOG_MAX_INC less texture LOD bias, in 16.16 */
    int                 w_const; /* W is the same at every pixel: its reciprocal and LOD term are per triangle */
    double              w_rcp;
    int32_t             w_term;
    uint8_t             pack_mode;       /* 0 = trunc, 1 = round, 2 = Rage Pro ordered dither, 3 = error diffusion */
    uint8_t             full_write_mask; /* WRITE_MASK covers all destination pixel bits */
    uint8_t             tex_agp;         /* primary or composite texture lives in AGP memory */
};

/* The plane through the three values a0, a1, a2 at the vertices, from the
   triangle's 1/area as the driver gave it, X and Y in pixels. */
static inline void
mach64_rp_plane_factors(mach64_rp_plane_t *p, const double *vx, const double *vy, double a0, double a1, double a2,
                        double dx0, double dx1, double dy0, double dy1)
{
    double da0 = a0 - a2;
    double da1 = a1 - a2;

    p->dx = da0 * dx0 - da1 * dx1;
    p->dy = da1 * dy0 - da0 * dy1;
    p->c  = a2 - p->dx * vx[2] - p->dy * vy[2];
}

/* An 8-bit plane at x, y, rounded and clamped; NaN is 0. */
static inline int
mach64_rp_at8(const mach64_rp_plane_t *p, double x, double y)
{
    double v = mach64_rp_at(p, x, y) + 0.5;

    if (!(v >= 0.0))
        return 0;
    return (v >= 255.0) ? 255 : (int) v;
}

/* An 8-bit color plane at x, y, truncated and clamped; NaN is 0. A real Rage
   Pro's Gouraud color steps to the next 8-bit value where the interpolant
   reaches it, not half a step before. */
static inline int
mach64_rp_at8_floor(const mach64_rp_plane_t *p, double x, double y)
{
    double v = mach64_rp_at(p, x, y);

    if (!(v >= 0.0))
        return 0;
    return (v >= 255.0) ? 255 : (int) v;
}

/* The level of detail at s, t: log2 of the texels of the largest map a
   pixel steps across, along the screen axis that steps across more.
   d(S/W)/dx = (dS/dx - s dW/dx) / W. */
static double
mach64_rp_rho2(const mach64_rp_plane_t *ps, const mach64_rp_plane_t *pt, const mach64_rp_plane_t *pw, double s, double t, double rw,
               const mach64_rp_map_t *largest)
{
    double dsdx = (ps->dx - s * pw->dx) * rw * largest->w;
    double dtdx = (pt->dx - t * pw->dx) * rw * largest->h;
    double dsdy = (ps->dy - s * pw->dy) * rw * largest->w;
    double dtdy = (pt->dy - t * pw->dy) * rw * largest->h;
    double rx   = dsdx * dsdx + dtdx * dtdx;
    double ry   = dsdy * dsdy + dtdy * dtdy;

    return (rx > ry) ? rx : ry;
}

static uint32_t
mach64_rp_sample_composite(mach64_3d_t *ctx, mach64_rp_agp_cache_t *agp, const mach64_rp_texture_t *tx, double s, double t,
                           double rho2, int *inhibits)
{
    static const double inv_pow2[12] = {
        1.0, 0.5, 0.25, 0.125, 0.0625, 0.03125, 0.015625, 0.0078125, 0.00390625, 0.001953125, 0.0009765625, 0.00048828125
    };
    int      top = tx->levels - 1;
    int      level;
    unsigned frac;
    int      ia;
    int      ib;
    uint32_t a;
    uint32_t b;

    if (!(rho2 > 1.0) || !top)
        return mach64_rp_sample_map(ctx, agp, &tx->maps[0], !(rho2 > 1.0) ? tx->bilinear_mag : (tx->blend_fcn >= 2), s, t, inhibits);

#if (DBL_MANT_DIG == 53) && (DBL_MAX_EXP == 1024)
    {
        uint64_t bits;
        int      exp;

        memcpy(&bits, &rho2, sizeof(bits));
        exp = (int) ((bits >> 52) & 0x7ff);
        if (exp && (exp != 0x7ff))
            level = (exp - 1023) >> 1;
        else {
            double lod = 0.5 * log2(rho2);

            level = (lod > top) ? top : (int) lod;
        }
    }
#else
    {
        double lod = 0.5 * log2(rho2);

        level = (lod > top) ? top : (int) lod;
    }
#endif
    if (level > top)
        level = top;

    switch (tx->blend_fcn) {
        case 1:
        case 3:
            if (level >= top)
                return mach64_rp_sample_map(ctx, agp, &tx->maps[top], tx->blend_fcn == 3, s, t, inhibits);
            frac = (unsigned) ((sqrt(rho2) * inv_pow2[level] - 1.0) * 256.0);
            if (frac > 255)
                frac = 255;
            a = mach64_rp_sample_map(ctx, agp, &tx->maps[level], tx->blend_fcn == 3, s, t, &ia);
            b = mach64_rp_sample_map(ctx, agp, &tx->maps[level + 1], tx->blend_fcn == 3, s, t, &ib);
            *inhibits = (frac >= 128) ? ib : ia;
            return mach64_3d_lerp_texel(a, b, frac);
        case 2:
            return mach64_rp_sample_map(ctx, agp, &tx->maps[level], 1, s, t, inhibits);
        default:
            return mach64_rp_sample_map(ctx, agp, &tx->maps[level], 0, s, t, inhibits);
    }
}

/*
 * What a span function knows of its triangles besides tri, so that the
 * compiler drops what they do not do. RPK_SIMPLE: no composite texture,
 * specular light, destination compare or constant DP_SRC, and a 1555
 * destination, or 565 with RPK_565; RPK_TEX textured, RPK_Z with Z. Without
 * RPK_SIMPLE, all is read from tri.
 */
#define RPK_SIMPLE (1u << 0)
#define RPK_TEX    (1u << 1)
#define RPK_Z      (1u << 2)
#define RPK_565    (1u << 3)

/*
 * One colour channel of the modulate combine of a composite texture: the
 * primary p and the secondary s, both 0 to 255. Measured on a Rage Pro for
 * RGB565, ARGB1555 and ARGB4444 secondaries point sampled or bilinear, over a
 * solid RGB565 primary, with the diffuse colour applied afterwards by the
 * modulate light function (see mach64_rp_pixel). Only the top four bits n of s
 * take part: the result is 0 when n is 0, and otherwise (16 (n + 1) p) >> 8;
 * with a white primary that is s with its low four bits set. The diffuse
 * channel d then gives (x (d + 1)) >> 8. Fitted to 1352 distinct
 * secondary, primary and diffuse combinations of RGB565 (896 of ARGB1555, 448
 * of ARGB4444), none of which was among the draws the form of the rule was
 * first read from. Not measured, and left as they were: the alpha channel, the
 * blend and add-specular combines, a VQ secondary, a primary that is filtered
 * or not RGB565, and the other light functions.
 */
static inline int
mach64_rp_modulate(int p, int s)
{
    int n = s >> 4;

    return n ? ((16 * (n + 1) * p) >> 8) : 0;
}

static inline uint32_t
mach64_rp_pack16(mach64_3d_t *ctx, const mach64_rp_tri_t *tri, mach64_3d_dither_t *dither, int format, rgba_t c, int x, int y)
{
    int r = mach64_3d_clamp8(c.r);
    int g = mach64_3d_clamp8(c.g);
    int b = mach64_3d_clamp8(c.b);

    if (tri->pack_mode == 2) {
        unsigned rk = mach64_3d_dither_rank[y & 7][x & 3];

        if (format == 4)
            return mach64_rp_dither_r5_565[rk][r] | mach64_rp_dither_g6_565[rk][g] | mach64_rp_dither_b5[rk][b];
        return ((c.a >= 128) ? 0x8000u : 0u) | mach64_rp_dither_r5_555[rk][r] | mach64_rp_dither_g5_555[rk][g] | mach64_rp_dither_b5[rk][b];
    }
    if (tri->pack_mode == 0) {
        if (format == 4)
            return ((uint32_t) (r >> 3) << 11) | ((uint32_t) (g >> 2) << 5) | (uint32_t) (b >> 3);
        return ((c.a >= 128) ? 0x8000u : 0u) | ((uint32_t) (r >> 3) << 10) | ((uint32_t) (g >> 3) << 5) | (uint32_t) (b >> 3);
    }
    return mach64_3d_pack(ctx, dither, format, c, x, y);
}

/* A pixel of a triangle, through the whole pipeline, sampled at its centre. */
__attribute__((always_inline)) static inline void
mach64_rp_pixel(mach64_3d_t *ctx, const mach64_rp_tri_t *tri, mach64_3d_dither_t *dither, mach64_rp_agp_cache_t *agp, int x, int y,
                uint32_t addr, uint32_t z_addr, uint8_t *vram_dst, uint16_t *vram_z, int *wrote, const unsigned k)
{
    mach64_t *mach64    = ctx->mach64;
    const int simple    = !!(k & RPK_SIMPLE);
    const int z_on      = simple ? !!(k & RPK_Z) : tri->z_on;
    const int textured  = simple ? !!(k & RPK_TEX) : tri->textured;
    const int composite = !simple && tri->composite;
    const int format    = simple ? ((k & RPK_565) ? 4 : 3) : tri->dst.format;
    double    fx        = x + 0.5;
    double    fy        = y + 0.5;
    rgba_t    shade;
    rgba_t    src;
    rgba_t    dst;
    int       tex_a = 255;
    int       inhibit;
    uint16_t  depth  = 0;
    int       spec_r = 0;
    int       spec_g = 0;
    int       spec_b = 0;
    int       fog_f  = 255;

    if (z_on && ((tri->z_test != 7) || tri->z_write)) {
        double   z     = mach64_rp_at(&tri->pl[RPP_Z], fx, fy);
        uint16_t dst_z;

        depth = (z <= 0.0) ? 0 : ((z >= 65535.0) ? 65535 : (uint16_t) z);
        if (tri->z_test != 7) {
            dst_z = vram_z ? *vram_z : mach64_3d_vram_read16(mach64, z_addr);
            if (!mach64_3d_z_test(depth, dst_z, tri->z_test))
                return;
        }
    }

    if (textured) {
        double   w    = tri->w_const ? tri->pl[RPP_W].c : mach64_rp_at(&tri->pl[RPP_W], fx, fy);
        double   rw   = tri->w_const ? tri->w_rcp : ((w != 0.0) ? (1.0 / w) : 1.0);
        double   s    = mach64_rp_at(&tri->pl[RPP_S], fx, fy) * rw;
        double   t    = mach64_rp_at(&tri->pl[RPP_T], fx, fy) * rw;
        uint32_t argb;
        rgba_t   texel;
        int      comp_mod = 0;

        if (tri->tex.lod_used) {
            int32_t w_term = tri->w_const ? tri->w_term : ((w > 0.0) ? mach64_rp_w_term(w) : 0);

            argb = mach64_rp_sample_lmi(ctx, agp, &tri->tex, s, t, tri->texture_lmi + w_term, &inhibit);
        } else
            argb = mach64_rp_sample_map(ctx, agp, tri->tex.active_map, tri->tex.active_bilinear, s, t, &inhibit);

        if (inhibit)
            return;
        texel = mach64_3d_argb_rgba(argb);

        if (composite) {
            const mach64_rp_plane_t *ps = &tri->pl[tri->secondary_stw ? RPP_S2 : RPP_S];
            const mach64_rp_plane_t *pt = &tri->pl[tri->secondary_stw ? RPP_T2 : RPP_T];
            const mach64_rp_plane_t *pw = &tri->pl[tri->secondary_stw ? RPP_W2 : RPP_W];
            double rw2 = rw;
            double s2  = s;
            double t2  = t;

            if (tri->secondary_stw) {
                double w2 = mach64_rp_at(pw, fx, fy);

                rw2 = (w2 != 0.0) ? (1.0 / w2) : 1.0;
                s2  = mach64_rp_at(ps, fx, fy) * rw2;
                t2  = mach64_rp_at(pt, fx, fy) * rw2;
            }
            double   rho2 = tri->tex2.lod_used ? mach64_rp_rho2(ps, pt, pw, s2, t2, rw2, &tri->tex2.maps[0]) : 0.0;
            int      inh2;
            uint32_t c2   = mach64_rp_sample_composite(ctx, agp, &tri->tex2, s2, t2, rho2, &inh2);
            rgba_t   sec  = mach64_3d_argb_rgba(c2);
            int      f;

            switch ((tri->tex_cntl >> RP_COMP_COMBINE_SHIFT) & 3) {
                case 0: /* blend by COMP_FACTOR/16, or by the composite's alpha */
                    f = (tri->tex_cntl & RP_COMP_ALPHA) ? sec.a : (((tri->tex_cntl >> RP_COMP_FACTOR_SHIFT) & 15) * 255 / 16);
                    texel = mach64_3d_lerp(texel, sec, f);
                    break;
                case 1: /* modulate: see mach64_rp_modulate */
                    texel.r = mach64_rp_modulate(texel.r, sec.r);
                    texel.g = mach64_rp_modulate(texel.g, sec.g);
                    texel.b = mach64_rp_modulate(texel.b, sec.b);
                    texel.a = texel.a * sec.a / 255;
                    comp_mod = 1;
                    break;
                default: /* specular addition: the primary lit, plus the composite */
                    shade = tri->flat_shade;
                    if (!tri->shade_flat && tri->shade_rgb) {
                        shade.r = mach64_rp_at8_floor(&tri->pl[RPP_R], fx, fy);
                        shade.g = mach64_rp_at8_floor(&tri->pl[RPP_G], fx, fy);
                        shade.b = mach64_rp_at8_floor(&tri->pl[RPP_B], fx, fy);
                    }
                    texel.r = mach64_3d_clamp8(texel.r * shade.r / 255 + sec.r);
                    texel.g = mach64_3d_clamp8(texel.g * shade.g / 255 + sec.g);
                    texel.b = mach64_3d_clamp8(texel.b * shade.b / 255 + sec.b);
                    break;
            }
        }

        tex_a = (tri->cntl & TEX_MAP_AEN) ? texel.a : 255;
        if ((tri->cntl & (TEX_MAP_AEN | TEX_AMASK_AEN | TEX_AMASK_MODE)) == (TEX_MAP_AEN | TEX_AMASK_AEN)) {
            if (!(texel.a & 1))
                return;
        }

        shade = tri->flat_shade;
        if (!tri->shade_flat) {
            if (tri->shade_rgb) {
                shade.r = mach64_rp_at8_floor(&tri->pl[RPP_R], fx, fy);
                shade.g = mach64_rp_at8_floor(&tri->pl[RPP_G], fx, fy);
                shade.b = mach64_rp_at8_floor(&tri->pl[RPP_B], fx, fy);
            }
            if (!(tri->cntl & TEX_MAP_AEN) || (tri->cntl & TEX_AMASK_AEN) || (tri->texture_light == 1) || (tri->texture_light == 2) ||
                (tri->alpha_fog == ALPHA_FOG_BLEND) || ((tri->alpha_tst & RP_ALPHA_TEST_EN) && (tri->alpha_tst & RP_ALPHA_TST_SRC_ALPHA)) ||
                (((tri->alpha_tst >> RP_ALPHA_DST_SHIFT) & 6) == 4))
                shade.a = mach64_rp_at8(&tri->pl[RPP_A], fx, fy);
        }

        if (!(tri->cntl & TEX_MAP_AEN))
            texel.a = shade.a;
        else if (tri->cntl & TEX_AMASK_AEN) {
            int mask = texel.a & 1;

            if (!(tri->cntl & TEX_AMASK_MODE))
                texel.a = shade.a;
            else
                texel.a = mask ? 255 : shade.a;
        }

        if (composite && (((tri->tex_cntl >> RP_COMP_COMBINE_SHIFT) & 3) >= 2))
            src = texel;
        else {
            switch (tri->texture_light) {
                case 1: /* modulate */
                    if (comp_mod) {
                        src.r = (texel.r * (shade.r + 1)) >> 8;
                        src.g = (texel.g * (shade.g + 1)) >> 8;
                        src.b = (texel.b * (shade.b + 1)) >> 8;
                    } else {
                        src.r = mach64_3d_div255(texel.r * shade.r);
                        src.g = mach64_3d_div255(texel.g * shade.g);
                        src.b = mach64_3d_div255(texel.b * shade.b);
                    }
                    src.a = (tri->cntl & TEX_MAP_AEN) ? mach64_3d_div255(texel.a * shade.a) : shade.a;
                    break;
                case 2: /* alpha decal */
                    src   = mach64_3d_lerp(shade, texel, texel.a);
                    src.a = shade.a;
                    break;
                default: /* replace */
                    src = texel;
                    break;
            }
        }
    } else {
        shade = tri->flat_shade;
        if (!tri->shade_flat) {
            if (tri->shade_rgb) {
                shade.r = mach64_rp_at8_floor(&tri->pl[RPP_R], fx, fy);
                shade.g = mach64_rp_at8_floor(&tri->pl[RPP_G], fx, fy);
                shade.b = mach64_rp_at8_floor(&tri->pl[RPP_B], fx, fy);
            }
            shade.a = mach64_rp_at8(&tri->pl[RPP_A], fx, fy);
        }
        src = shade;
    }

    if (!simple && (tri->alpha_tst & RP_SPECULAR_LIGHT_EN)) {
        spec_r = mach64_rp_at8(&tri->pl[RPP_SR], fx, fy);
        spec_g = mach64_rp_at8(&tri->pl[RPP_SG], fx, fy);
        spec_b = mach64_rp_at8(&tri->pl[RPP_SB], fx, fy);
        src.r  = mach64_3d_clamp8(src.r + spec_r);
        src.g  = mach64_3d_clamp8(src.g + spec_g);
        src.b  = mach64_3d_clamp8(src.b + spec_b);
    }

    if (tri->alpha_fog == ALPHA_FOG_FOG) {
        int a = src.a;

        fog_f = mach64_rp_at8(&tri->pl[RPP_FOG], fx, fy);
        src   = mach64_3d_lerp(tri->fog, src, fog_f);
        src.a = a;
    }

    if (tri->alpha_tst & RP_ALPHA_TEST_EN) {
        int ref = (tri->alpha_tst >> RP_REF_ALPHA_SHIFT) & 0xff;
        int a   = (tri->alpha_tst & RP_ALPHA_TST_SRC_ALPHA) ? src.a : tex_a;

        if (!mach64_3d_z_test(a, ref, (tri->alpha_tst >> RP_ALPHA_TEST_SHIFT) & 7))
            return;
    }

    dst.r = dst.g = dst.b = 0;
    dst.a = 255;
    {
        int need_dst = (((tri->alpha_tst >> RP_ALPHA_DST_SHIFT) & 6) == 6);

        if (!need_dst && (tri->alpha_fog == ALPHA_FOG_BLEND)) {
            int sc = (tri->cntl >> ALPHA_BLEND_SRC) & 7;
            int dc = (tri->cntl >> ALPHA_BLEND_DST) & 7;

            if ((dc != 0) || (sc == 2) || (sc == 3) || (sc == 6) || (sc == 7) || (tri->cntl & RP_ALPHA_BLEND_SAT))
                need_dst = 1;
        }
        if (need_dst) {
            if (vram_dst && ((format == 3) || (format == 4))) {
                uint16_t raw_dst = *(const uint16_t *) vram_dst;

                dst = mach64_3d_argb_rgba((format == 4) ? mach64_3d_argb565(raw_dst, 1) : mach64_3d_argb1555(raw_dst, 1));
            } else
                dst = mach64_3d_read_dst(ctx, addr, format);
            if (!mach64_rp_format_has_alpha(format))
                dst.a = 255;
        }
    }
    if (tri->alpha_fog == ALPHA_FOG_BLEND) {
        int a = src.a;

        src   = mach64_rp_blend(tri->cntl, src, dst);
        src.a = a;
    }
    src.a = mach64_rp_dst_alpha(tri->alpha_tst, src.a, dst.a);

    if (!simple && tri->dst_compare &&
        mach64_3d_destination_compare_inhibits(mach64->clr_cmp_cntl, mach64->clr_cmp_clr, mach64->clr_cmp_mask,
                                               mach64_3d_vram_read(mach64, addr, tri->dst.bpp), tri->dst_compare_mask))
        return;

    if (!simple && tri->dp_constant) {
        mach64_3d_write_dst_raw(ctx, addr, format,
                                mach64_3d_dp_select_source(mach64->dp_src, mach64->dp_bkgd_clr, mach64->dp_frgd_clr,
                                                           mach64_3d_pack(ctx, dither, format, src, x, y)));
    } else if (vram_dst && tri->full_write_mask && ((format == 3) || (format == 4))) {
        *(uint16_t *) vram_dst = (uint16_t) mach64_rp_pack16(ctx, tri, dither, format, src, x, y);
        *wrote                 = 1;
    } else {
        mach64_3d_write_dst(ctx, dither, addr, format, src, x, y);
    }
    if (z_on && tri->z_write) {
        if (vram_z) {
            *vram_z = depth;
            *wrote  = 1;
        } else {
            mach64_3d_vram_write(mach64, z_addr, depth, 2);
        }
    }
}

/* Each edge supplies an inclusive X bound, or clips a whole row if horizontal.
   For a sloped edge, keep the quotient and nonnegative remainder of the
   bound's numerator so advancing a row needs no division. */
typedef struct mach64_rp_edge_t {
    int64_t bound, step, remainder, remainder_step, divisor;
    int     direction;
} mach64_rp_edge_t;

static void
mach64_rp_divmod_floor(int64_t n, int64_t d, int64_t *q, int64_t *r)
{
    *q = n / d;
    *r = n % d;
    if (*r < 0) {
        --*q;
        *r += d;
    }
}

static void
mach64_rp_edge_init(mach64_rp_edge_t *edge, int64_t a, int64_t b, int64_t db)
{
    if (a == 0) {
        *edge = (mach64_rp_edge_t) { .bound = b, .step = db, .divisor = 1 };
        return;
    }

    edge->direction = (a > 0) ? 1 : -1;
    edge->divisor   = (a > 0) ? a : -a;
    /* a > 0 gives ceil(-b/a), which is floor((-b+a-1)/a). */
    mach64_rp_divmod_floor((a > 0) ? (-b + a - 1) : b, edge->divisor, &edge->bound, &edge->remainder);
    mach64_rp_divmod_floor((a > 0) ? -db : db, edge->divisor, &edge->step, &edge->remainder_step);
}

static inline void
mach64_rp_edge_advance(mach64_rp_edge_t *edge)
{
    edge->bound += edge->step;
    edge->remainder += edge->remainder_step;
    if (edge->remainder >= edge->divisor) {
        edge->remainder -= edge->divisor;
        edge->bound++;
    }
}

static inline simde__m128i
mach64_rp_simd_clamp_u8_4(simde__m128d v01, simde__m128d v23)
{
    const simde__m128d zero = simde_mm_setzero_pd();
    const simde__m128d maxv = simde_mm_set1_pd(255.0);
    simde__m128i       i01  = simde_mm_cvttpd_epi32(simde_mm_min_pd(simde_mm_max_pd(v01, zero), maxv));
    simde__m128i       i23  = simde_mm_cvttpd_epi32(simde_mm_min_pd(simde_mm_max_pd(v23, zero), maxv));

    return simde_mm_packs_epi32(simde_mm_unpacklo_epi64(i01, i23), simde_mm_setzero_si128());
}

static inline simde__m128i
mach64_rp_simd_dither_5(simde__m128i v, simde__m128i rk)
{
    simde__m128i m = simde_mm_add_epi16(simde_mm_sub_epi16(simde_mm_slli_epi16(v, 1), simde_mm_srli_epi16(v, 4)), simde_mm_srli_epi16(v, 7));

    return simde_mm_min_epi16(simde_mm_srli_epi16(simde_mm_add_epi16(m, rk), 4), simde_mm_set1_epi16(31));
}

static inline simde__m128i
mach64_rp_simd_dither_555g(simde__m128i v, simde__m128i rk)
{
    simde__m128i m   = simde_mm_add_epi16(simde_mm_sub_epi16(simde_mm_slli_epi16(v, 1), simde_mm_srli_epi16(v, 4)), simde_mm_srli_epi16(v, 7));
    simde__m128i adj = simde_mm_and_si128(simde_mm_andnot_si128(simde_mm_srli_epi16(v, 6), simde_mm_srli_epi16(v, 3)), simde_mm_set1_epi16(1));

    return simde_mm_min_epi16(simde_mm_srli_epi16(simde_mm_add_epi16(simde_mm_sub_epi16(m, adj), rk), 4), simde_mm_set1_epi16(31));
}

static inline simde__m128i
mach64_rp_simd_dither_6(simde__m128i v, simde__m128i rk)
{
    simde__m128i m = simde_mm_add_epi16(simde_mm_sub_epi16(simde_mm_slli_epi16(v, 2), simde_mm_srli_epi16(v, 4)), simde_mm_srli_epi16(v, 6));

    return simde_mm_min_epi16(simde_mm_srli_epi16(simde_mm_add_epi16(m, rk), 4), simde_mm_set1_epi16(63));
}

/* Every step-th span found, from the first-th on, knowing k of them. */
__attribute__((always_inline)) static inline void
mach64_rp_draw_spans_k(mach64_3d_t *ctx, const mach64_rp_tri_t *tri, int first, int step, mach64_3d_dither_t *dither,
                       mach64_rp_agp_cache_t *agp, const unsigned k)
{
    mach64_t *mach64  = ctx->mach64;
    const int simple  = !!(k & RPK_SIMPLE);
    const int bpp     = simple ? 2 : tri->dst.bpp;
    const int z_on    = simple ? !!(k & RPK_Z) : tri->z_on;
    const int textured = simple ? !!(k & RPK_TEX) : tri->textured;
    const int format  = simple ? ((k & RPK_565) ? 4 : 3) : tri->dst.format;
    const int use_agp = tri->tex_agp;
    uint32_t  vsize   = mach64->vram_mask + 1;
    uint8_t  *vram    = mach64->svga.vram;
    const int opaque_fast = simple && (tri->alpha_fog == 0) && !(tri->alpha_tst & RP_ALPHA_TEST_EN) &&
                            (!z_on || (tri->z_test == 1) || (tri->z_test == 2)) && tri->full_write_mask &&
                            ((tri->pack_mode == 2) || (tri->pack_mode == 0)) &&
                            (!textured || (!tri->tex.lod_used && !(tri->cntl & TEX_AMASK_AEN) &&
                                           !tri->tex.active_map->tex.key_fcn && !tri->tex.active_map->vq &&
                                           (tri->texture_light <= 1)));

    if (use_agp)
        mach64_rp_agp_sync(mach64, agp);

    for (int i = first; i < ctx->rp_nspans; i += step) {
        const mach64_rp_span_t *sp       = &ctx->rp_spans[i];
        uint32_t                len      = (uint32_t) (sp->last - sp->first + 1);
        uint32_t                addr     = tri->dst.base + (sp->y * tri->dst.pitch + sp->first) * bpp;
        uint32_t                z_addr   = z_on ? (tri->z_base + (sp->y * tri->z_pitch + sp->first) * 2) : 0;
        uint32_t                dst_a    = addr & mach64->vram_mask;
        uint32_t                z_a      = z_addr & mach64->vram_mask;
        int                     nowrap   = ((dst_a + len * (uint32_t) bpp) <= vsize) && (!z_on || ((z_a + len * 2u) <= vsize));
        uint8_t                *vram_dst = nowrap ? &vram[dst_a] : NULL;
        uint16_t               *vram_z   = (nowrap && z_on) ? (uint16_t *) &vram[z_a] : NULL;
        int                     wrote    = 0;
        int                     x        = sp->first;

        if (opaque_fast && nowrap) {
            double                 fy      = sp->y + 0.5;
            double                 z_cy    = z_on ? (tri->pl[RPP_Z].c + tri->pl[RPP_Z].dy * fy) : 0.0;
            double                 z_dx    = z_on ? tri->pl[RPP_Z].dx : 0.0;
            double                 r_cy    = (!tri->shade_flat && tri->shade_rgb) ? (tri->pl[RPP_R].c + tri->pl[RPP_R].dy * fy) : 0.0;
            double                 g_cy    = (!tri->shade_flat && tri->shade_rgb) ? (tri->pl[RPP_G].c + tri->pl[RPP_G].dy * fy) : 0.0;
            double                 b_cy    = (!tri->shade_flat && tri->shade_rgb) ? (tri->pl[RPP_B].c + tri->pl[RPP_B].dy * fy) : 0.0;
            double                 r_dx    = (!tri->shade_flat && tri->shade_rgb) ? tri->pl[RPP_R].dx : 0.0;
            double                 g_dx    = (!tri->shade_flat && tri->shade_rgb) ? tri->pl[RPP_G].dx : 0.0;
            double                 b_dx    = (!tri->shade_flat && tri->shade_rgb) ? tri->pl[RPP_B].dx : 0.0;
            const mach64_rp_map_t *map     = textured ? tri->tex.active_map : NULL;
            int                    bilin   = textured ? tri->tex.active_bilinear : 0;
            double                 w_cy    = (textured && !tri->w_const) ? (tri->pl[RPP_W].c + tri->pl[RPP_W].dy * fy) : 0.0;
            double                 w_dx    = (textured && !tri->w_const) ? tri->pl[RPP_W].dx : 0.0;
            double                 s_cy    = textured ? (tri->pl[RPP_S].c + tri->pl[RPP_S].dy * fy) : 0.0;
            double                 s_dx    = textured ? tri->pl[RPP_S].dx : 0.0;
            double                 t_cy    = textured ? (tri->pl[RPP_T].c + tri->pl[RPP_T].dy * fy) : 0.0;
            double                 t_dx    = textured ? tri->pl[RPP_T].dx : 0.0;
            double                 fs_cy   = (textured && tri->w_const) ? (s_cy * tri->w_rcp * map->w) : 0.0;
            double                 fs_dx   = (textured && tri->w_const) ? (s_dx * tri->w_rcp * map->w) : 0.0;
            double                 ft_cy   = (textured && tri->w_const) ? (t_cy * tri->w_rcp * map->h) : 0.0;
            double                 ft_dx   = (textured && tri->w_const) ? (t_dx * tri->w_rcp * map->h) : 0.0;
            const uint8_t         *rk_row  = mach64_3d_dither_rank[sp->y & 7];

            const int need_alpha = (format == 3) && !(textured && (tri->cntl & TEX_MAP_AEN));
            const int simd_ok    = !need_alpha || tri->shade_flat;

            if (simd_ok) {
                const simde__m128i z_bias  = simde_mm_set1_epi16((int16_t) 0x8000);
                const simde__m128i z_bias32 = simde_mm_set1_epi32(32768);
                const simde__m128d zero_d  = simde_mm_setzero_pd();
                const simde__m128d maxz_d  = simde_mm_set1_pd(65535.0);
                const simde__m128d one_d   = simde_mm_set1_pd(1.0);
                const simde__m128i ones_16 = simde_mm_set1_epi16(1);
                const simde__m128i a1555   = simde_mm_set1_epi16((format == 3 && !textured && tri->flat_shade.a >= 128) ? (int16_t) 0x8000 : 0);

                for (; (x + 3) <= sp->last; x += 4, vram_dst += 8) {
                    simde__m128i pass     = simde_mm_set1_epi16(-1);
                    simde__m128i src_z_16 = simde_mm_setzero_si128();
                    int          zmask    = 0xff;
                    simde__m128d fx01     = simde_mm_set_pd((double) x + 1.5, (double) x + 0.5);
                    simde__m128d fx23     = simde_mm_set_pd((double) x + 3.5, (double) x + 2.5);

                    if (z_on) {
                        simde__m128d zv01 = simde_mm_min_pd(simde_mm_max_pd(simde_mm_add_pd(simde_mm_set1_pd(z_cy), simde_mm_mul_pd(simde_mm_set1_pd(z_dx), fx01)), zero_d), maxz_d);
                        simde__m128d zv23 = simde_mm_min_pd(simde_mm_max_pd(simde_mm_add_pd(simde_mm_set1_pd(z_cy), simde_mm_mul_pd(simde_mm_set1_pd(z_dx), fx23)), zero_d), maxz_d);
                        simde__m128i zi01 = simde_mm_sub_epi32(simde_mm_cvttpd_epi32(zv01), z_bias32);
                        simde__m128i zi23 = simde_mm_sub_epi32(simde_mm_cvttpd_epi32(zv23), z_bias32);
                        simde__m128i sz_b = simde_mm_packs_epi32(simde_mm_unpacklo_epi64(zi01, zi23), simde_mm_setzero_si128());
                        simde__m128i dz_b = simde_mm_xor_si128(simde_mm_loadl_epi64((const simde__m128i *) vram_z), z_bias);

                        src_z_16 = simde_mm_xor_si128(sz_b, z_bias);
                        if (tri->z_test == 1)
                            pass = simde_mm_cmplt_epi16(sz_b, dz_b);
                        else
                            pass = simde_mm_andnot_si128(simde_mm_cmpgt_epi16(sz_b, dz_b), simde_mm_set1_epi16(-1));
                        zmask = simde_mm_movemask_epi8(pass) & 0xff;
                        if (!zmask) {
                            vram_z += 4;
                            continue;
                        }
                    }

                    simde__m128i rv, gv, bv, av1555 = a1555;
                    if (textured) {
                        double   fs[4], ft[4];
                        uint32_t tex_c[4] = { 0, 0, 0, 0 };
                        int      inh_dummy;

                        if (tri->w_const) {
                            simde_mm_storeu_pd(&fs[0], simde_mm_add_pd(simde_mm_set1_pd(fs_cy), simde_mm_mul_pd(simde_mm_set1_pd(fs_dx), fx01)));
                            simde_mm_storeu_pd(&fs[2], simde_mm_add_pd(simde_mm_set1_pd(fs_cy), simde_mm_mul_pd(simde_mm_set1_pd(fs_dx), fx23)));
                            simde_mm_storeu_pd(&ft[0], simde_mm_add_pd(simde_mm_set1_pd(ft_cy), simde_mm_mul_pd(simde_mm_set1_pd(ft_dx), fx01)));
                            simde_mm_storeu_pd(&ft[2], simde_mm_add_pd(simde_mm_set1_pd(ft_cy), simde_mm_mul_pd(simde_mm_set1_pd(ft_dx), fx23)));
                        } else {
                            simde__m128d w01  = simde_mm_add_pd(simde_mm_set1_pd(w_cy), simde_mm_mul_pd(simde_mm_set1_pd(w_dx), fx01));
                            simde__m128d w23  = simde_mm_add_pd(simde_mm_set1_pd(w_cy), simde_mm_mul_pd(simde_mm_set1_pd(w_dx), fx23));
                            simde__m128d nz01 = simde_mm_cmpneq_pd(w01, zero_d);
                            simde__m128d nz23 = simde_mm_cmpneq_pd(w23, zero_d);
                            simde__m128d rw01 = simde_mm_or_pd(simde_mm_and_pd(nz01, simde_mm_div_pd(one_d, w01)), simde_mm_andnot_pd(nz01, one_d));
                            simde__m128d rw23 = simde_mm_or_pd(simde_mm_and_pd(nz23, simde_mm_div_pd(one_d, w23)), simde_mm_andnot_pd(nz23, one_d));
                            simde__m128d mw   = simde_mm_set1_pd((double) map->w);
                            simde__m128d mh   = simde_mm_set1_pd((double) map->h);

                            simde_mm_storeu_pd(&fs[0], simde_mm_mul_pd(simde_mm_mul_pd(simde_mm_add_pd(simde_mm_set1_pd(s_cy), simde_mm_mul_pd(simde_mm_set1_pd(s_dx), fx01)), rw01), mw));
                            simde_mm_storeu_pd(&fs[2], simde_mm_mul_pd(simde_mm_mul_pd(simde_mm_add_pd(simde_mm_set1_pd(s_cy), simde_mm_mul_pd(simde_mm_set1_pd(s_dx), fx23)), rw23), mw));
                            simde_mm_storeu_pd(&ft[0], simde_mm_mul_pd(simde_mm_mul_pd(simde_mm_add_pd(simde_mm_set1_pd(t_cy), simde_mm_mul_pd(simde_mm_set1_pd(t_dx), fx01)), rw01), mh));
                            simde_mm_storeu_pd(&ft[2], simde_mm_mul_pd(simde_mm_mul_pd(simde_mm_add_pd(simde_mm_set1_pd(t_cy), simde_mm_mul_pd(simde_mm_set1_pd(t_dx), fx23)), rw23), mh));
                        }
                        for (int j = 0; j < 4; j++) {
                            if (zmask & (3 << (j * 2)))
                                tex_c[j] = mach64_rp_sample_map_scaled(ctx, agp, map, bilin, fs[j], ft[j], &inh_dummy);
                        }
                        rv = simde_mm_set_epi16(0, 0, 0, 0, (tex_c[3] >> 16) & 0xff, (tex_c[2] >> 16) & 0xff, (tex_c[1] >> 16) & 0xff, (tex_c[0] >> 16) & 0xff);
                        gv = simde_mm_set_epi16(0, 0, 0, 0, (tex_c[3] >> 8) & 0xff, (tex_c[2] >> 8) & 0xff, (tex_c[1] >> 8) & 0xff, (tex_c[0] >> 8) & 0xff);
                        bv = simde_mm_set_epi16(0, 0, 0, 0, tex_c[3] & 0xff, tex_c[2] & 0xff, tex_c[1] & 0xff, tex_c[0] & 0xff);
                        if (format == 3) {
                            if (tri->cntl & TEX_MAP_AEN) {
                                av1555 = simde_mm_set_epi16(0, 0, 0, 0, ((tex_c[3] >> 24) >= 128) ? (int16_t) 0x8000 : 0,
                                                            ((tex_c[2] >> 24) >= 128) ? (int16_t) 0x8000 : 0,
                                                            ((tex_c[1] >> 24) >= 128) ? (int16_t) 0x8000 : 0,
                                                            ((tex_c[0] >> 24) >= 128) ? (int16_t) 0x8000 : 0);
                            } else
                                av1555 = simde_mm_set1_epi16((tri->flat_shade.a >= 128) ? (int16_t) 0x8000 : 0);
                        }
                        if (tri->texture_light == 1) {
                            simde__m128i sr, sg, sb;

                            if (tri->shade_flat || !tri->shade_rgb) {
                                sr = simde_mm_set1_epi16((int16_t) tri->flat_shade.r);
                                sg = simde_mm_set1_epi16((int16_t) tri->flat_shade.g);
                                sb = simde_mm_set1_epi16((int16_t) tri->flat_shade.b);
                            } else {
                                sr = mach64_rp_simd_clamp_u8_4(simde_mm_add_pd(simde_mm_set1_pd(r_cy), simde_mm_mul_pd(simde_mm_set1_pd(r_dx), fx01)),
                                                               simde_mm_add_pd(simde_mm_set1_pd(r_cy), simde_mm_mul_pd(simde_mm_set1_pd(r_dx), fx23)));
                                sg = mach64_rp_simd_clamp_u8_4(simde_mm_add_pd(simde_mm_set1_pd(g_cy), simde_mm_mul_pd(simde_mm_set1_pd(g_dx), fx01)),
                                                               simde_mm_add_pd(simde_mm_set1_pd(g_cy), simde_mm_mul_pd(simde_mm_set1_pd(g_dx), fx23)));
                                sb = mach64_rp_simd_clamp_u8_4(simde_mm_add_pd(simde_mm_set1_pd(b_cy), simde_mm_mul_pd(simde_mm_set1_pd(b_dx), fx01)),
                                                               simde_mm_add_pd(simde_mm_set1_pd(b_cy), simde_mm_mul_pd(simde_mm_set1_pd(b_dx), fx23)));
                            }
                            simde__m128i pr = simde_mm_add_epi16(simde_mm_mullo_epi16(rv, sr), ones_16);
                            simde__m128i pg = simde_mm_add_epi16(simde_mm_mullo_epi16(gv, sg), ones_16);
                            simde__m128i pb = simde_mm_add_epi16(simde_mm_mullo_epi16(bv, sb), ones_16);
                            rv = simde_mm_srli_epi16(simde_mm_add_epi16(pr, simde_mm_srli_epi16(pr, 8)), 8);
                            gv = simde_mm_srli_epi16(simde_mm_add_epi16(pg, simde_mm_srli_epi16(pg, 8)), 8);
                            bv = simde_mm_srli_epi16(simde_mm_add_epi16(pb, simde_mm_srli_epi16(pb, 8)), 8);
                        }
                    } else {
                        if (tri->shade_flat || !tri->shade_rgb) {
                            rv = simde_mm_set1_epi16((int16_t) tri->flat_shade.r);
                            gv = simde_mm_set1_epi16((int16_t) tri->flat_shade.g);
                            bv = simde_mm_set1_epi16((int16_t) tri->flat_shade.b);
                        } else {
                            rv = mach64_rp_simd_clamp_u8_4(simde_mm_add_pd(simde_mm_set1_pd(r_cy), simde_mm_mul_pd(simde_mm_set1_pd(r_dx), fx01)),
                                                           simde_mm_add_pd(simde_mm_set1_pd(r_cy), simde_mm_mul_pd(simde_mm_set1_pd(r_dx), fx23)));
                            gv = mach64_rp_simd_clamp_u8_4(simde_mm_add_pd(simde_mm_set1_pd(g_cy), simde_mm_mul_pd(simde_mm_set1_pd(g_dx), fx01)),
                                                           simde_mm_add_pd(simde_mm_set1_pd(g_cy), simde_mm_mul_pd(simde_mm_set1_pd(g_dx), fx23)));
                            bv = mach64_rp_simd_clamp_u8_4(simde_mm_add_pd(simde_mm_set1_pd(b_cy), simde_mm_mul_pd(simde_mm_set1_pd(b_dx), fx01)),
                                                           simde_mm_add_pd(simde_mm_set1_pd(b_cy), simde_mm_mul_pd(simde_mm_set1_pd(b_dx), fx23)));
                        }
                    }

                    simde__m128i packed;
                    if (tri->pack_mode == 2) {
                        simde__m128i rk = simde_mm_set_epi16(0, 0, 0, 0, rk_row[(x + 3) & 3], rk_row[(x + 2) & 3], rk_row[(x + 1) & 3], rk_row[x & 3]);
                        simde__m128i qr = mach64_rp_simd_dither_5(rv, rk);
                        simde__m128i qb = mach64_rp_simd_dither_5(bv, rk);

                        if (format == 4) {
                            simde__m128i qg = mach64_rp_simd_dither_6(gv, rk);
                            packed          = simde_mm_or_si128(simde_mm_slli_epi16(qr, 11), simde_mm_or_si128(simde_mm_slli_epi16(qg, 5), qb));
                        } else {
                            simde__m128i qg = mach64_rp_simd_dither_555g(gv, rk);
                            packed          = simde_mm_or_si128(av1555, simde_mm_or_si128(simde_mm_slli_epi16(qr, 10), simde_mm_or_si128(simde_mm_slli_epi16(qg, 5), qb)));
                        }
                    } else {
                        simde__m128i qr = simde_mm_srli_epi16(rv, 3);
                        simde__m128i qb = simde_mm_srli_epi16(bv, 3);

                        if (format == 4) {
                            simde__m128i qg = simde_mm_srli_epi16(gv, 2);
                            packed          = simde_mm_or_si128(simde_mm_slli_epi16(qr, 11), simde_mm_or_si128(simde_mm_slli_epi16(qg, 5), qb));
                        } else {
                            simde__m128i qg = simde_mm_srli_epi16(gv, 3);
                            packed          = simde_mm_or_si128(av1555, simde_mm_or_si128(simde_mm_slli_epi16(qr, 10), simde_mm_or_si128(simde_mm_slli_epi16(qg, 5), qb)));
                        }
                    }

                    if (!z_on || (zmask == 0xff)) {
                        simde_mm_storel_epi64((simde__m128i *) vram_dst, packed);
                        if (z_on && tri->z_write)
                            simde_mm_storel_epi64((simde__m128i *) vram_z, src_z_16);
                    } else {
                        simde__m128i old_dst = simde_mm_loadl_epi64((const simde__m128i *) vram_dst);
                        simde__m128i new_dst = simde_mm_or_si128(simde_mm_and_si128(pass, packed), simde_mm_andnot_si128(pass, old_dst));

                        simde_mm_storel_epi64((simde__m128i *) vram_dst, new_dst);
                        if (tri->z_write) {
                            simde__m128i old_z = simde_mm_loadl_epi64((const simde__m128i *) vram_z);
                            simde__m128i new_z = simde_mm_or_si128(simde_mm_and_si128(pass, src_z_16), simde_mm_andnot_si128(pass, old_z));

                            simde_mm_storel_epi64((simde__m128i *) vram_z, new_z);
                        }
                    }
                    wrote = 1;
                    if (z_on)
                        vram_z += 4;
                }
            }
            for (; x <= sp->last; x++, vram_dst += 2) {
                double   fx    = x + 0.5;
                uint16_t depth = 0;

                if (z_on) {
                    double   z     = z_cy + z_dx * fx;
                    uint16_t dst_z = *vram_z;

                    depth = (z <= 0.0) ? 0 : ((z >= 65535.0) ? 65535 : (uint16_t) z);
                    if ((tri->z_test == 1) ? !(depth < dst_z) : !(depth <= dst_z)) {
                        vram_z++;
                        continue;
                    }
                }

                rgba_t src = tri->flat_shade;
                if (!tri->shade_flat) {
                    if (tri->shade_rgb) {
                        double rv = r_cy + r_dx * fx;
                        double gv = g_cy + g_dx * fx;
                        double bv = b_cy + b_dx * fx;

                        src.r = !(rv >= 0.0) ? 0 : ((rv >= 255.0) ? 255 : (int) rv);
                        src.g = !(gv >= 0.0) ? 0 : ((gv >= 255.0) ? 255 : (int) gv);
                        src.b = !(bv >= 0.0) ? 0 : ((bv >= 255.0) ? 255 : (int) bv);
                    }
                    if ((format == 3) && !(textured && (tri->cntl & TEX_MAP_AEN)))
                        src.a = mach64_rp_at8(&tri->pl[RPP_A], fx, fy);
                }

                if (textured) {
                    double   fs, ft;
                    int      inh_dummy;
                    uint32_t argb;
                    rgba_t   texel;

                    if (tri->w_const) {
                        fs = fs_cy + fs_dx * fx;
                        ft = ft_cy + ft_dx * fx;
                    } else {
                        double w  = w_cy + w_dx * fx;
                        double rw = (w != 0.0) ? (1.0 / w) : 1.0;

                        fs = (s_cy + s_dx * fx) * rw * map->w;
                        ft = (t_cy + t_dx * fx) * rw * map->h;
                    }
                    argb  = mach64_rp_sample_map_scaled(ctx, agp, map, bilin, fs, ft, &inh_dummy);
                    texel = mach64_3d_argb_rgba(argb);
                    if (!(tri->cntl & TEX_MAP_AEN))
                        texel.a = src.a;
                    if (tri->texture_light == 1) {
                        src.r = mach64_3d_div255(texel.r * src.r);
                        src.g = mach64_3d_div255(texel.g * src.g);
                        src.b = mach64_3d_div255(texel.b * src.b);
                        src.a = (tri->cntl & TEX_MAP_AEN) ? mach64_3d_div255(texel.a * src.a) : src.a;
                    } else
                        src = texel;
                }

                uint32_t packed;
                if (tri->pack_mode == 2) {
                    unsigned rk = rk_row[x & 3];

                    if (format == 4)
                        packed = mach64_rp_dither_r5_565[rk][src.r] | mach64_rp_dither_g6_565[rk][src.g] | mach64_rp_dither_b5[rk][src.b];
                    else
                        packed = ((src.a >= 128) ? 0x8000u : 0u) | mach64_rp_dither_r5_555[rk][src.r] |
                                 mach64_rp_dither_g5_555[rk][src.g] | mach64_rp_dither_b5[rk][src.b];
                } else {
                    if (format == 4)
                        packed = ((uint32_t) (src.r >> 3) << 11) | ((uint32_t) (src.g >> 2) << 5) | (uint32_t) (src.b >> 3);
                    else
                        packed = ((src.a >= 128) ? 0x8000u : 0u) | ((uint32_t) (src.r >> 3) << 10) |
                                 ((uint32_t) (src.g >> 3) << 5) | (uint32_t) (src.b >> 3);
                }
                *(uint16_t *) vram_dst = (uint16_t) packed;
                if (z_on) {
                    if (tri->z_write)
                        *vram_z = depth;
                    vram_z++;
                }
                wrote = 1;
            }
        } else {
            for (; x <= sp->last; x++) {
                mach64_rp_pixel(ctx, tri, dither, agp, x, sp->y, addr, z_addr, vram_dst, vram_z, &wrote, k);
                addr += bpp;
                if (vram_dst)
                    vram_dst += bpp;
                if (z_on) {
                    z_addr += 2;
                    if (vram_z)
                        vram_z++;
                }
            }
        }
        if (wrote) {
            mach64_3d_vram_mark_range(mach64, dst_a, len * (uint32_t) bpp);
            if (z_on && tri->z_write)
                mach64_3d_vram_mark_range(mach64, z_a, len * 2u);
        }
    }
}

typedef void (*mach64_rp_spans_fn)(mach64_3d_t *ctx, const mach64_rp_tri_t *tri, int first, int step, mach64_3d_dither_t *dither,
                                   mach64_rp_agp_cache_t *agp);

#define MACH64_RP_SPANS(k)                                                                                  \
    static void mach64_rp_draw_spans_##k(mach64_3d_t *ctx, const mach64_rp_tri_t *tri, int first, int step, \
                                         mach64_3d_dither_t *dither, mach64_rp_agp_cache_t *agp)            \
    {                                                                                                       \
        mach64_rp_draw_spans_k(ctx, tri, first, step, dither, agp, k);                                      \
    }
MACH64_RP_SPANS(0)
MACH64_RP_SPANS(1)
MACH64_RP_SPANS(3)
MACH64_RP_SPANS(5)
MACH64_RP_SPANS(7)
MACH64_RP_SPANS(9)
MACH64_RP_SPANS(11)
MACH64_RP_SPANS(13)
MACH64_RP_SPANS(15)

/* By RPK_* bits; without RPK_SIMPLE, the one for any triangle. */
static const mach64_rp_spans_fn mach64_rp_spans_fns[16] = {
    mach64_rp_draw_spans_0, mach64_rp_draw_spans_1,  mach64_rp_draw_spans_0, mach64_rp_draw_spans_3,
    mach64_rp_draw_spans_0, mach64_rp_draw_spans_5,  mach64_rp_draw_spans_0, mach64_rp_draw_spans_7,
    mach64_rp_draw_spans_0, mach64_rp_draw_spans_9,  mach64_rp_draw_spans_0, mach64_rp_draw_spans_11,
    mach64_rp_draw_spans_0, mach64_rp_draw_spans_13, mach64_rp_draw_spans_0, mach64_rp_draw_spans_15,
};

/* The RPK_* bits that hold for a triangle. */
static unsigned
mach64_rp_known(const mach64_rp_tri_t *tri)
{
    if (tri->composite || tri->dst_compare || tri->dp_constant || (tri->alpha_tst & RP_SPECULAR_LIGHT_EN) ||
        ((tri->dst.format != 3) && (tri->dst.format != 4)))
        return 0;
    return RPK_SIMPLE | (tri->textured ? RPK_TEX : 0) | (tri->z_on ? RPK_Z : 0) | ((tri->dst.format == 4) ? RPK_565 : 0);
}

static void
mach64_rp_draw_spans(mach64_3d_t *ctx, const mach64_rp_tri_t *tri, int first, int step, mach64_3d_dither_t *dither,
                     mach64_rp_agp_cache_t *agp)
{
    mach64_rp_spans_fns[mach64_rp_known(tri)](ctx, tri, first, step, dither, agp);
}

/*
 * Whether the spans may be drawn by several threads at once, which needs no
 * pixel to read what another thread writes: as for a trapezoid's rows
 * (mach64_3d_rows_shared), with the composite texture besides. A texture
 * in AGP memory is in system memory, which the draw never writes.
 */
static int
mach64_rp_spans_shared(mach64_3d_t *ctx, const mach64_rp_tri_t *tri, uint32_t pixels)
{
    uint64_t size  = (uint64_t) ctx->mach64->vram_mask + 1;
    int      y_min = ctx->rp_spans[0].y;
    int      y_max = ctx->rp_spans[ctx->rp_nspans - 1].y;
    int      x_min = ctx->rp_spans[0].first;
    int      x_max = ctx->rp_spans[0].last + 1;
    uint64_t dst_start;
    uint64_t dst_len;
    uint64_t z_start = 0;
    uint64_t z_len   = 0;

    if ((ctx->threads < 2) || (ctx->rp_nspans < 2) || (pixels < MACH64_3D_SHARED_PIXELS))
        return 0;
#ifdef MACH64_RAGEPRO_ERROR_DIFFUSION
    if ((tri->cntl & DITHER_EN) && !(tri->cntl & SCALE_DITHER)) {
        /* DITHER_INIT breaks the dependency between scanlines. */
        if (!(tri->cntl & DITHER_INIT))
            return 0;
    }
#endif

    for (int i = 1; i < ctx->rp_nspans; i++) {
        const mach64_rp_span_t *sp = &ctx->rp_spans[i];

        x_min = (sp->first < x_min) ? sp->first : x_min;
        x_max = ((sp->last + 1) > x_max) ? (sp->last + 1) : x_max;
    }

    /* Rows of the destination or the Z buffer meet when a span is wider
       than the pitch, or they wrap around video memory. */
    if ((x_max - x_min) > tri->dst.pitch)
        return 0;
    dst_start = tri->dst.base + ((uint64_t) y_min * tri->dst.pitch + x_min) * tri->dst.bpp;
    dst_len   = ((uint64_t) (y_max - y_min) * tri->dst.pitch + (x_max - x_min)) * tri->dst.bpp;
    if (dst_len >= size)
        return 0;
    if (tri->z_on) {
        if ((x_max - x_min) > tri->z_pitch)
            return 0;
        z_start = tri->z_base + ((uint64_t) y_min * tri->z_pitch + x_min) * 2;
        z_len   = ((uint64_t) (y_max - y_min) * tri->z_pitch + (x_max - x_min)) * 2;
        if ((z_len >= size) || mach64_3d_ranges_overlap(dst_start, dst_len, z_start, z_len, size))
            return 0;
    }
    for (int n = 0; n < 2; n++) {
        const mach64_rp_texture_t *tx = n ? &tri->tex2 : &tri->tex;

        if (!tri->textured || (n && !tri->composite))
            break;
        for (int level = 0; level < tx->levels; level++) {
            const mach64_rp_map_t *map = &tx->maps[level];
            uint64_t               len = (uint64_t) map->w * map->h * map->tex.bpp + 4;

            if (map->agp)
                continue;
            if ((len >= size) || mach64_3d_ranges_overlap(map->tex.base, len, dst_start, dst_len, size) ||
                (tri->z_write && mach64_3d_ranges_overlap(map->tex.base, len, z_start, z_len, size)))
                return 0;
        }
    }
    return 1;
}

/* Draws the spans found so far, on the helpers as well when they may, as
   mach64_3d_draw_rows does a trapezoid's rows. */
static void
mach64_rp_draw_batch(mach64_3d_t *ctx, const mach64_rp_tri_t *tri, uint32_t pixels)
{
    int                threads = ctx->threads;
    mach64_3d_dither_t own = ctx->dither;

    if (!mach64_rp_spans_shared(ctx, tri, pixels)) {
        mach64_rp_draw_spans(ctx, tri, 0, 1, &ctx->dither, &ctx->agp);
        ctx->rp_nspans = 0;
        return;
    }

#ifdef MACH64_RAGEPRO_ERROR_DIFFUSION
    if (((tri->cntl & (DITHER_EN | SCALE_DITHER)) == DITHER_EN) && ctx->dither.valid &&
        (ctx->dither.y > ctx->rp_spans[0].y) && (ctx->dither.y <= ctx->rp_spans[ctx->rp_nspans - 1].y)) {
        /* Incoming error can belong to an interior row. Draw in order until
           a colour is packed (resetting that error), or that row is passed.
           Rejected pixels do not reset it. The remaining rows are independent. */
        int done = 0;

        do {
            const mach64_rp_span_t *sp = &ctx->rp_spans[done];

            mach64_rp_draw_spans(ctx, tri, done, ctx->rp_nspans, &ctx->dither, &ctx->agp);
            pixels -= sp->last - sp->first + 1;
            done++;
        } while ((done < ctx->rp_nspans) && (ctx->dither.y > ctx->rp_spans[done - 1].y));
        ctx->rp_nspans -= done;
        memmove(ctx->rp_spans, ctx->rp_spans + done, ctx->rp_nspans * sizeof(ctx->rp_spans[0]));
        if (ctx->rp_nspans)
            mach64_rp_draw_batch(ctx, tri, pixels);
        return;
    }
#endif

    if (!ctx->helpers_made)
        mach64_3d_helpers_make(ctx);
    ctx->job         = NULL;
    ctx->rp_job      = tri;
    ctx->job_threads = threads;
#ifdef MACH64_RAGEPRO_ERROR_DIFFUSION
    for (int i = 0; i < (threads - 1); i++)
        ctx->helpers[i].dither = ctx->dither;
    if ((tri->cntl & (DITHER_EN | SCALE_DITHER)) == DITHER_EN) {
        for (int i = 0; i < (threads - 1); i++)
            ctx->helpers[i].dither.valid = 0;
    }
    if (((tri->cntl & (DITHER_EN | SCALE_DITHER)) == DITHER_EN) && (own.y != ctx->rp_spans[0].y))
        own.valid = 0;
#endif
    mach64_3d_helpers_start(ctx);
    mach64_rp_draw_spans(ctx, tri, 0, threads, &own, &ctx->agp);
    while (atomic_load(&ctx->job_left))
        mach64_3d_pause();

#ifdef MACH64_RAGEPRO_ERROR_DIFFUSION
    if ((tri->cntl & (DITHER_EN | SCALE_DITHER)) == DITHER_EN) {
        /* A rejected pixel never packs a colour, and a whole lane can be
           rejected. The last row that actually packed a pixel owns the
           outgoing error, irrespective of which lane drew it. */
        for (int i = 0; i < (threads - 1); i++) {
            const mach64_3d_dither_t *d = &ctx->helpers[i].dither;

            if (d->valid && (!own.valid || (d->y > own.y)))
                own = *d;
        }
        if (own.valid)
            ctx->dither = own;
    } else {
        for (int i = 0; i < (threads - 1); i++) {
            if (!ctx->helpers[i].dither.valid)
                own.valid = 0;
        }
        ctx->dither.valid = own.valid;
    }
#endif
    ctx->rp_nspans    = 0;
}

/* The triangle of the three vertices, ONE_OVER_AREA = ooa. */
static void
mach64_3d_ragepro_triangle(mach64_3d_t *ctx, uint32_t ooa_raw)
{
    mach64_t       *mach64 = ctx->mach64;
    double          ooa    = mach64_rp_float(ooa_raw);
    mach64_rp_tri_t tri;
    int64_t         qx[3];
    int64_t         qy[3];
    double          vx[3];
    double          vy[3];
    int64_t         cross;
    int64_t         nx[3];
    int64_t         ny[3];
    int64_t         ec[3];
    int             bias[3];
    int             fcn;
    int             flat;
    int             x0, x1, y0, y1;
    uint32_t        pixels = 0;
    uint32_t        batch  = 0;
    uint32_t        z_cntl;
    unsigned        planes = 0;
    double          a[RPP_COUNT][3];

    fcn = (ctx->regs[SCALE_3D_CNTL >> 2] >> SCALE_3D_FCN_SHIFT) & 3;
    if (!fcn || !isfinite(ooa) || (ooa == 0.0))
        return;
    if (!mach64_3d_bytes_per_pixel(mach64_3d_dst_format(mach64)) || !mach64_3d_dst_init(mach64, &tri.dst))
        return;

    for (int i = 0; i < 3; i++) {
        uint32_t xy = ctx->vtx[i][RP_XY];

        qx[i] = (int16_t) (xy >> 16);
        qy[i] = (int16_t) (xy & 0xffff);
        vx[i] = qx[i] / 4.0;
        vy[i] = qy[i] / 4.0;
    }
    cross = (qx[0] - qx[2]) * (qy[1] - qy[2]) - (qy[0] - qy[2]) * (qx[1] - qx[2]);
    if (!cross)
        return;

    {
        int64_t qx_min = qx[0], qx_max = qx[0];
        int64_t qy_min = qy[0], qy_max = qy[0];

        if (qx[1] < qx_min) qx_min = qx[1];
        if (qx[2] < qx_min) qx_min = qx[2];
        if (qx[1] > qx_max) qx_max = qx[1];
        if (qx[2] > qx_max) qx_max = qx[2];
        if (qy[1] < qy_min) qy_min = qy[1];
        if (qy[2] < qy_min) qy_min = qy[2];
        if (qy[1] > qy_max) qy_max = qy[1];
        if (qy[2] > qy_max) qy_max = qy[2];

        x0 = (int) (qx_min >> 2);
        x1 = (int) ((qx_max + 3) >> 2);
        y0 = (int) (qy_min >> 2);
        y1 = (int) ((qy_max + 3) >> 2);
        if (x0 < tri.dst.left)
            x0 = tri.dst.left;
        if (x1 > tri.dst.right)
            x1 = tri.dst.right;
        if (y0 < tri.dst.top)
            y0 = tri.dst.top;
        if (y1 > tri.dst.bottom)
            y1 = tri.dst.bottom;
        /* Rows past the end of video memory would only wrap over it again. */
        if ((y1 - y0) > (int) ((mach64->vram_mask + 1) / (uint32_t) (tri.dst.pitch * tri.dst.bpp)))
            y1 = y0 + (int) ((mach64->vram_mask + 1) / (uint32_t) (tri.dst.pitch * tri.dst.bpp));
        if ((x0 > x1) || (y0 > y1))
            return;
    }

    /* ooa is 1/area in pixels; with the winding it has the sign of cross. */
    if ((cross > 0) != (ooa > 0.0))
        mach64_log("Rage Pro setup: ONE_OVER_AREA %g against a doubled area of %g\n", ooa, cross / 16.0);

    tri.cntl      = ctx->regs[SCALE_3D_CNTL >> 2];
    tri.tex_cntl  = ctx->regs[RP_TEX_CNTL >> 2];
    tri.alpha_tst = ctx->regs[RP_ALPHA_TST_CNTL >> 2];
    z_cntl        = ctx->regs[Z_CNTL >> 2];
    tri.z_base    = (ctx->regs[Z_OFF_PITCH >> 2] & 0xfffff) << 3;
    tri.z_pitch   = ((ctx->regs[Z_OFF_PITCH >> 2] >> 22) & 0x3ff) << 3;
    tri.z_on      = (z_cntl & Z_EN) && tri.z_pitch;
    tri.z_test    = (z_cntl >> Z_TEST_SHIFT) & 7;
    tri.z_write   = tri.z_on && (z_cntl & Z_MASK);
    tri.textured  = (fcn == FCN_TEXTURE);
    tri.alpha_fog = (tri.cntl >> ALPHA_FOG_SHIFT) & 3;
    tri.fog.r     = (mach64->dp_frgd_clr >> 16) & 0xff;
    tri.fog.g     = (mach64->dp_frgd_clr >> 8) & 0xff;
    tri.fog.b     = mach64->dp_frgd_clr & 0xff;
    tri.fog.a     = 255;
    tri.dst_compare      = mach64_3d_destination_compare_enabled(mach64->clr_cmp_cntl);
    tri.dst_compare_mask = (tri.dst.bpp == 1) ? 0xff : ((tri.dst.bpp == 2) ? 0xffff : 0xffffffff);
    tri.full_write_mask  = ((mach64->write_mask & tri.dst_compare_mask) == tri.dst_compare_mask);
    tri.dp_constant      = (((mach64->dp_src >> 16) & 3) == MONO_SRC_1) &&
                      ((((mach64->dp_src >> 8) & 7) == SRC_BG) || (((mach64->dp_src >> 8) & 7) == SRC_FG));
    tri.texture_light = (tri.cntl >> TEX_LIGHT_FCN) & 3;
    if ((tri.cntl & (DITHER_EN | SCALE_DITHER)) == (DITHER_EN | SCALE_DITHER))
        tri.pack_mode = (mach64->ragepro || (mach64->type == MACH64_GTB)) ? 2 : 1;
    else if (tri.cntl & DITHER_EN) {
#ifdef MACH64_RAGEPRO_ERROR_DIFFUSION
        tri.pack_mode = 3;
#else
        tri.pack_mode = (tri.cntl & ROUND_EN) ? 1 : 0;
#endif
    } else
        tri.pack_mode = (tri.cntl & ROUND_EN) ? 1 : 0;

    tri.composite = 0;
    tri.tex_agp   = 0;
    if (tri.textured) {
        mach64_rp_tex_cache_t *tc       = (mach64_rp_tex_cache_t *) ctx->rp_tex_cache;
        uint32_t               tsp      = ctx->regs[TEX_SIZE_PITCH >> 2];
        uint32_t               pri_cntl = tri.cntl & (SCALE_PIX_EXPAND | MIP_MAP_DISABLE | BILINEAR_TEX_EN | (3u << TEX_BLEND_FCN));

        if (tc && tc->pri_valid && (tc->pri_cntl == pri_cntl) && (tc->pri_tex_cntl == tri.tex_cntl) &&
            (tc->pri_tsp == tsp) && (tc->pri_dp_pix == mach64->dp_pix_width) &&
            (tc->pri_clr_cntl == mach64->clr_cmp_cntl) && (tc->pri_clr_clr == mach64->clr_cmp_clr) &&
            (tc->pri_clr_mask == mach64->clr_cmp_mask) &&
            (memcmp(tc->pri_off, &ctx->regs[TEX_0_OFF >> 2], sizeof(tc->pri_off)) == 0)) {
            tri.tex            = tc->pri_tx;
            tri.tex.active_map = &tri.tex.maps[0];
        } else {
            if (!mach64_rp_texture_init(ctx, &tri.tex))
                return;
            if (tc) {
                tc->pri_valid    = 1;
                tc->pri_cntl     = pri_cntl;
                tc->pri_tex_cntl = tri.tex_cntl;
                tc->pri_tsp      = tsp;
                tc->pri_dp_pix   = mach64->dp_pix_width;
                tc->pri_clr_cntl = mach64->clr_cmp_cntl;
                tc->pri_clr_clr  = mach64->clr_cmp_clr;
                tc->pri_clr_mask = mach64->clr_cmp_mask;
                memcpy(tc->pri_off, &ctx->regs[TEX_0_OFF >> 2], sizeof(tc->pri_off));
                tc->pri_tx = tri.tex;
            }
        }
        if (tri.tex_cntl & RP_TEXTURE_COMPOSITE) {
            uint32_t mip_dis  = tri.cntl & MIP_MAP_DISABLE;
            uint32_t comp_off = ctx->regs[RP_SECONDARY_TEX_OFF >> 2];

            if (tc && tc->comp_valid && (tc->comp_mip_dis == mip_dis) && (tc->comp_tex_cntl == tri.tex_cntl) &&
                (tc->comp_tsp == tsp) && (tc->comp_dp_pix == mach64->dp_pix_width) &&
                (tc->comp_clr_cntl == mach64->clr_cmp_cntl) && (tc->comp_clr_clr == mach64->clr_cmp_clr) &&
                (tc->comp_clr_mask == mach64->clr_cmp_mask) && (tc->comp_off == comp_off)) {
                tri.tex2            = tc->comp_tx;
                tri.tex2.active_map = &tri.tex2.maps[0];
                tri.composite       = 1;
            } else if (mach64_rp_composite_init(ctx, &tri.tex2)) {
                tri.composite = 1;
                if (tc) {
                    tc->comp_valid    = 1;
                    tc->comp_mip_dis  = mip_dis;
                    tc->comp_tex_cntl = tri.tex_cntl;
                    tc->comp_tsp      = tsp;
                    tc->comp_dp_pix   = mach64->dp_pix_width;
                    tc->comp_clr_cntl = mach64->clr_cmp_cntl;
                    tc->comp_clr_clr  = mach64->clr_cmp_clr;
                    tc->comp_clr_mask = mach64->clr_cmp_mask;
                    tc->comp_off      = comp_off;
                    tc->comp_tx       = tri.tex2;
                }
            }
        }
        tri.tex_agp = !!(tri.tex_cntl & RP_TEX_SRC_AGP);
    }

    /* The vertices' values; FLAT_SHADE_VERTEX_n gives every vertex the
       colors of vertex n. */
    flat = (ctx->setup_cntl >> RP_FLAT_SHADE_SHIFT) & 3;
    tri.flat_shade = mach64_3d_argb_rgba(ctx->vtx[flat ? flat - 1 : 0][RP_ARGB]);
    tri.shade_flat = flat || ((ctx->vtx[0][RP_ARGB] == ctx->vtx[1][RP_ARGB]) &&
                             (ctx->vtx[0][RP_ARGB] == ctx->vtx[2][RP_ARGB]));
    tri.shade_rgb = !tri.textured || (tri.texture_light == 1) || (tri.texture_light == 2) ||
                    (tri.composite && (((tri.tex_cntl >> RP_COMP_COMBINE_SHIFT) & 3) >= 2));
    tri.secondary_stw = tri.composite && (tri.tex_cntl & RP_SECONDARY_STW);
    double raw_s[3] = { 0.0, 0.0, 0.0 };
    double raw_t[3] = { 0.0, 0.0, 0.0 };
    for (int i = 0; i < 3; i++) {
        int      ci   = flat ? (flat - 1) : i;
        uint32_t argb = ctx->vtx[ci][RP_ARGB];
        uint32_t spec = ctx->vtx[ci][RP_SPEC];
        double   w, s, t;
        a[RPP_A][i]   = (argb >> 24) & 0xff;
        a[RPP_R][i]   = (argb >> 16) & 0xff;
        a[RPP_G][i]   = (argb >> 8) & 0xff;
        a[RPP_B][i]   = argb & 0xff;
        a[RPP_FOG][i] = (spec >> 24) & 0xff;
        a[RPP_SR][i]  = (spec >> 16) & 0xff;
        a[RPP_SG][i]  = (spec >> 8) & 0xff;
        a[RPP_SB][i]  = spec & 0xff;
        a[RPP_Z][i]   = ctx->vtx[i][RP_Z] / 65536.0;
        if (!tri.textured)
            continue;
        w = mach64_rp_float(ctx->vtx[i][RP_W]);
        s = mach64_rp_float(ctx->vtx[i][RP_S]);
        t = mach64_rp_float(ctx->vtx[i][RP_T]);
        if (!isfinite(w))
            w = 1.0;
        if (!isfinite(s))
            s = 0.0;
        if (!isfinite(t))
            t = 0.0;
        raw_s[i]    = s;
        raw_t[i]    = t;
        a[RPP_W][i] = w;
        a[RPP_S][i] = (tri.tex_cntl & RP_TEX_ST_DIRECT) ? s : (s * w);
        a[RPP_T][i] = (tri.tex_cntl & RP_TEX_ST_DIRECT) ? t : (t * w);
        /* The composite texture's own S, T and W with SECONDARY_STW, else
           the primary's. */
        if (tri.secondary_stw) {
            double w2 = mach64_rp_float(ctx->vtx_sec[i][2]);
            double s2 = mach64_rp_float(ctx->vtx_sec[i][0]);
            double t2 = mach64_rp_float(ctx->vtx_sec[i][1]);
            if (!isfinite(w2))
                w2 = 1.0;
            if (!isfinite(s2))
                s2 = 0.0;
            if (!isfinite(t2))
                t2 = 0.0;
            a[RPP_W2][i] = w2;
            a[RPP_S2][i] = (tri.tex_cntl & RP_TEX_ST_DIRECT) ? s2 : (s2 * w2);
            a[RPP_T2][i] = (tri.tex_cntl & RP_TEX_ST_DIRECT) ? t2 : (t2 * w2);
        }
    }
    if (!tri.shade_flat) {
        planes |= 1u << RPP_A;
        if (tri.shade_rgb)
            planes |= (1u << RPP_R) | (1u << RPP_G) | (1u << RPP_B);
    }
    if (tri.alpha_tst & RP_SPECULAR_LIGHT_EN)
        planes |= (1u << RPP_SR) | (1u << RPP_SG) | (1u << RPP_SB);
    if (tri.alpha_fog == ALPHA_FOG_FOG)
        planes |= 1u << RPP_FOG;
    if (tri.z_on && ((tri.z_test != 7) || tri.z_write))
        planes |= 1u << RPP_Z;
    if (tri.textured)
        planes |= (1u << RPP_W) | (1u << RPP_S) | (1u << RPP_T);
    if (tri.secondary_stw)
        planes |= (1u << RPP_W2) | (1u << RPP_S2) | (1u << RPP_T2);
    {
        double dx0 = (vy[1] - vy[2]) * ooa;
        double dx1 = (vy[0] - vy[2]) * ooa;
        double dy0 = (vx[0] - vx[2]) * ooa;
        double dy1 = (vx[1] - vx[2]) * ooa;

        while (planes) {
            unsigned p = __builtin_ctz(planes);

            mach64_rp_plane_factors(&tri.pl[p], vx, vy, a[p][0], a[p][1], a[p][2], dx0, dx1, dy0, dy1);
            planes &= planes - 1;
        }
    }
    tri.w_const = tri.textured && (tri.pl[RPP_W].dx == 0.0) && (tri.pl[RPP_W].dy == 0.0);
    if (tri.w_const) {
        double w = tri.pl[RPP_W].c;

        tri.w_rcp  = (w != 0.0) ? (1.0 / w) : 1.0;
        tri.w_term = (tri.tex.lod_used && (w > 0.0)) ? mach64_rp_w_term(w) : 0;
    }

    /* LOG_MAX_INC: the steepest of the four gradients of the texture
       coordinates U = S / W and V = T / W across the screen, in texels of the
       largest map, times the largest W of the vertices. */
    if (tri.textured) {
        mach64_rp_plane_t pu;
        mach64_rp_plane_t pv;
        double            wmax = a[RPP_W][0];
        double            wmin = a[RPP_W][0];
        double            step;
        double            rcp = ooa;

        if (a[RPP_W][1] > wmax) wmax = a[RPP_W][1];
        if (a[RPP_W][2] > wmax) wmax = a[RPP_W][2];
        if (a[RPP_W][1] < wmin) wmin = a[RPP_W][1];
        if (a[RPP_W][2] < wmin) wmin = a[RPP_W][2];
        if (wmax <= 0.0)
            wmax = 1.0;
        {
            double u[3];
            double v[3];
            double dx0, dx1, dy0, dy1;

            if (tri.tex_cntl & RP_TEX_ST_DIRECT) {
                for (int i = 0; i < 3; i++) {
                    u[i] = (a[RPP_W][i] != 0.0) ? (a[RPP_S][i] / a[RPP_W][i]) : 0.0;
                    v[i] = (a[RPP_W][i] != 0.0) ? (a[RPP_T][i] / a[RPP_W][i]) : 0.0;
                }
            } else {
                for (int i = 0; i < 3; i++) {
                    u[i] = (a[RPP_W][i] != 0.0) ? raw_s[i] : 0.0;
                    v[i] = (a[RPP_W][i] != 0.0) ? raw_t[i] : 0.0;
                }
            }
            /* Inferred approximation: the card's gradients seem to come from a
               reciprocal a little below the true one. A triangle whose step is
               exactly a power of two reads just under it, which moves
               LOG_MAX_INC down a nibble (0x2f000 for a step of 8), and the
               driver's own 1/area is rounded either way, so the one above is
               taken a step down. The mechanism and the precision of the card's
               reciprocal are not identified (any precision from 5 to 24
               mantissa bits fits the readings), and two power-of-two vectors
               are still not reproduced (known divergences in the tests). */
            if (fabs(rcp * (cross / 16.0)) > 1.0)
                rcp = (double) nextafterf((float) rcp, 0.0f);
            dx0 = (vy[1] - vy[2]) * rcp;
            dx1 = (vy[0] - vy[2]) * rcp;
            dy0 = (vx[0] - vx[2]) * rcp;
            dy1 = (vx[1] - vx[2]) * rcp;
            mach64_rp_plane_factors(&pu, vx, vy, u[0], u[1], u[2], dx0, dx1, dy0, dy1);
            mach64_rp_plane_factors(&pv, vx, vy, v[0], v[1], v[2], dx0, dx1, dy0, dy1);
        }
        step = fmax(fmax(fabs(pu.dx), fabs(pu.dy)) * tri.tex.maps[0].w, fmax(fabs(pv.dx), fabs(pv.dy)) * tri.tex.maps[0].h) * wmax;
        int32_t lmi = mach64_rp_log_max_inc(step);

        tri.texture_lmi = lmi - 4096 * tri.tex.bias16;
        ctx->regs[RP_LOG_MAX_INC >> 2] = ((uint32_t) (lmi >> 16) & 0xff) << 16 | (((uint32_t) lmi >> 12) & 15) << 12;

        if (tri.tex.lod_used && (wmin > 0.0)) {
            int32_t lmi_min = tri.texture_lmi + mach64_rp_w_term(wmax);
            int32_t lmi_max = tri.texture_lmi + mach64_rp_w_term(wmin);
            int     top     = tri.tex.levels - 1;

            if ((lmi_max <= 0) || !top) {
                tri.tex.lod_used        = 0;
                tri.tex.active_map      = &tri.tex.maps[0];
                tri.tex.active_bilinear = tri.tex.bilinear_mag;
            } else if (lmi_min > 0) {
                int last = ((tri.tex.blend_fcn >= 2) && (top >= 2)) ? (top - 2) : top;

                if ((tri.tex.blend_fcn != 1) && (tri.tex.blend_fcn != 3)) {
                    int lv_lo = (lmi_min >> 16) + !!(lmi_min & 0xffff);
                    int lv_hi = (lmi_max >> 16) + !!(lmi_max & 0xffff);

                    if (lv_lo > last)
                        lv_lo = last;
                    if (lv_hi > last)
                        lv_hi = last;
                    if (lv_lo == lv_hi) {
                        tri.tex.lod_used        = 0;
                        tri.tex.active_map      = &tri.tex.maps[lv_lo];
                        tri.tex.active_bilinear = (tri.tex.blend_fcn == 2);
                    }
                } else if ((lmi_min >> 16) >= last) {
                    tri.tex.lod_used        = 0;
                    tri.tex.active_map      = &tri.tex.maps[last];
                    tri.tex.active_bilinear = (tri.tex.blend_fcn == 3);
                }
            }
        }
    }

    /* Edges as functions of quarter-pixel coordinates, positive inside. */
    for (int e = 0; e < 3; e++) {
        int     i  = e;
        int     j  = (e + 1) % 3;
        int64_t dx = qx[j] - qx[i];
        int64_t dy = qy[j] - qy[i];

        /* E(p) = dx (py - yi) - dy (px - xi): positive on the side of the
           third vertex when cross > 0 (y down). */
        nx[e] = -dy;
        ny[e] = dx;
        if (cross < 0) {
            nx[e] = -nx[e];
            ny[e] = -ny[e];
        }
        ec[e]   = -(nx[e] * qx[i] + ny[e] * qy[i]);
        bias[e] = mach64_rp_edge_top_left(nx[e], ny[e]) ? 0 : -1;
    }

    /* At the first pixel centre of row y0, edge k is in where
       (4 nx) x + nx (2) + ny (4y0 + 2) + ec + bias >= 0. */
    mach64_rp_edge_t edges[3];
    for (int k = 0; k < 3; k++)
        mach64_rp_edge_init(&edges[k], nx[k] * 4, nx[k] * 2 + ny[k] * ((int64_t) y0 * 4 + 2) + ec[k] + bias[k], ny[k] * 4);

    ctx->rp_nspans = 0;
    for (int y = y0; y <= y1; y++) {
        int64_t first = x0;
        int64_t last  = x1;

        for (int k = 0; k < 3; k++) {
            mach64_rp_edge_t *edge = &edges[k];

            if (edge->direction > 0) {
                if (edge->bound > first)
                    first = edge->bound;
            } else if (edge->direction < 0) {
                if (edge->bound < last)
                    last = edge->bound;
            } else if (edge->bound < 0)
                last = x0 - 1;
            mach64_rp_edge_advance(edge);
        }
        if (first > last)
            continue;

        ctx->rp_spans[ctx->rp_nspans].y     = y;
        ctx->rp_spans[ctx->rp_nspans].first = first;
        ctx->rp_spans[ctx->rp_nspans].last  = last;
        ctx->rp_nspans++;
        batch += last - first + 1;
        if (ctx->rp_nspans == MACH64_3D_ROWS) {
            mach64_rp_draw_batch(ctx, &tri, batch);
            pixels += batch;
            batch = 0;
        }
    }
    if (ctx->rp_nspans) {
        mach64_rp_draw_batch(ctx, &tri, batch);
        pixels += batch;
    }

    if (mach64->rp.trace > 0) {
        mach64->rp.trace--;
        pclog("Rage Pro tri: %08X %08X %08X ooa %g cross %g bbox %d,%d-%d,%d: %u pixels\n", ctx->vtx[0][RP_XY], ctx->vtx[1][RP_XY],
              ctx->vtx[2][RP_XY], ooa, cross / 16.0, x0, y0, x1, y1, pixels);
    }
    mach64->rp.triangles++;
    mach64->rp.pixels += pixels;
    mach64->rp.last_dst   = tri.dst.base;
    mach64->rp.last_pitch = tri.dst.pitch * tri.dst.bpp;
}

/*
 * A write to the setup engine's block 1 registers, reg the dword index in
 * the block: 90h-A7h the vertices by vertex, A8h-AAh vertex 3's secondary
 * S/T/W, ABh-BFh the same by kind, C0h ONE_OVER_AREA_UC, C1h SETUP_CNTL,
 * CAh-CFh vertices 1 and 2's secondary S/T/W.
 */
int
mach64_3d_setup_write(mach64_t *mach64, int reg, uint32_t val)
{
    mach64_3d_t *ctx = mach64->gt3d;
    int          v;
    int          k;

    if (!ctx)
        return 0;

    if ((reg >= 0x90) && (reg <= 0xa7)) {
        v = (reg - 0x90) >> 3;
        k = (reg - 0x90) & 7;
        if (k == 7) {
            ctx->one_over_area = val;
            if (!(ctx->setup_cntl & (RP_DONT_START_TRI | RP_DONT_START_ANY))) {
                mach64_3d_ragepro_triangle(ctx, val);
            }
        } else
            ctx->vtx[v][k] = val;
        return 1;
    }
    if ((reg >= 0xa8) && (reg <= 0xaa)) {
        ctx->vtx_sec[2][reg - 0xa8] = val;
        return 1;
    }
    if ((reg >= 0xab) && (reg <= 0xbf)) {
        k = reg - 0xab;
        if (k < 9)
            ctx->vtx[k / 3][RP_S + (k % 3)] = val;
        else
            ctx->vtx[(k - 9) % 3][RP_SPEC + (k - 9) / 3] = val;
        return 1;
    }
    if (reg == 0xc0) {
        /* ONE_OVER_AREA_UC starts the triangle whatever SETUP_CNTL says:
           ATI3DCIF sets DONT_START_ANY (44h) and draws every triangle
           with it. */
        ctx->one_over_area = val;
        mach64_3d_ragepro_triangle(ctx, val);
        return 1;
    }
    if (reg == 0xc1) {
        ctx->setup_cntl = val;
        return 1;
    }
    if ((reg >= 0xca) && (reg <= 0xcf)) {
        ctx->vtx_sec[(reg - 0xca) / 3][(reg - 0xca) % 3] = val;
        return 1;
    }
    return 0;
}

int
mach64_3d_setup_read(mach64_t *mach64, int reg, uint32_t *val)
{
    mach64_3d_t *ctx = mach64->gt3d;
    int          k;

    if (!ctx)
        return 0;

    if ((reg >= 0x90) && (reg <= 0xa7)) {
        k    = (reg - 0x90) & 7;
        *val = (k == 7) ? ctx->one_over_area : ctx->vtx[(reg - 0x90) >> 3][k];
        return 1;
    }
    if ((reg >= 0xa8) && (reg <= 0xaa)) {
        *val = ctx->vtx_sec[2][reg - 0xa8];
        return 1;
    }
    if ((reg >= 0xab) && (reg <= 0xbf)) {
        k    = reg - 0xab;
        *val = (k < 9) ? ctx->vtx[k / 3][RP_S + (k % 3)] : ctx->vtx[(k - 9) % 3][RP_SPEC + (k - 9) / 3];
        return 1;
    }
    if (reg == 0xc0) {
        *val = ctx->one_over_area;
        return 1;
    }
    if (reg == 0xc1) {
        *val = ctx->setup_cntl;
        return 1;
    }
    if ((reg >= 0xca) && (reg <= 0xcf)) {
        *val = ctx->vtx_sec[(reg - 0xca) / 3][(reg - 0xca) % 3];
        return 1;
    }
    return 0;
}

void
mach64_3d_ragepro_dump(mach64_t *mach64)
{
    mach64_3d_t *ctx = mach64->gt3d;

    if (!ctx)
        return;
    pclog("Rage Pro 3D: SCALE_3D_CNTL %08X TEX_CNTL %08X ALPHA_TST_CNTL %08X Z_CNTL %08X SETUP_CNTL %08X\n",
          ctx->regs[SCALE_3D_CNTL >> 2], ctx->regs[RP_TEX_CNTL >> 2], ctx->regs[RP_ALPHA_TST_CNTL >> 2], ctx->regs[Z_CNTL >> 2],
          ctx->setup_cntl);
    pclog("Rage Pro 3D: TEX_SIZE_PITCH %08X TEX_0_OFF.. %08X %08X %08X SECONDARY_TEX_OFF %08X Z_OFF_PITCH %08X DP_PIX_WIDTH %08X\n",
          ctx->regs[TEX_SIZE_PITCH >> 2], ctx->regs[TEX_0_OFF >> 2], ctx->regs[(TEX_0_OFF + 4) >> 2], ctx->regs[(TEX_0_OFF + 8) >> 2],
          ctx->regs[RP_SECONDARY_TEX_OFF >> 2], ctx->regs[Z_OFF_PITCH >> 2], mach64->dp_pix_width);
    for (int i = 0; i < 3; i++)
        pclog("Rage Pro 3D: vertex %d: S %08X T %08X W %08X SPEC %08X Z %08X ARGB %08X X_Y %08X\n", i + 1, ctx->vtx[i][RP_S],
              ctx->vtx[i][RP_T], ctx->vtx[i][RP_W], ctx->vtx[i][RP_SPEC], ctx->vtx[i][RP_Z], ctx->vtx[i][RP_ARGB], ctx->vtx[i][RP_XY]);
    pclog("Rage Pro 3D: ONE_OVER_AREA %08X, %llu triangles, %llu pixels; last to %06X pitch %d; CRTC_OFF_PITCH %08X DST_OFF_PITCH %08X "
          "SC %08X %08X DST_CNTL %08X\n",
          ctx->one_over_area, (unsigned long long) mach64->rp.triangles, (unsigned long long) mach64->rp.pixels, mach64->rp.last_dst,
          mach64->rp.last_pitch, mach64->crtc_off_pitch, mach64->dst_off_pitch, mach64->sc_left_right, mach64->sc_top_bottom,
          mach64->dst_cntl);
}

mach64_3d_t *
mach64_3d_init(mach64_t *mach64)
{
    mach64_3d_t *ctx = calloc(1, sizeof(mach64_3d_t));

    mach64_3d_expand_table_init();
    mach64_3d_dither_table_init();
    mach64_rp_tile_init();
    ctx->mach64       = mach64;
    ctx->threads      = ((mach64->render_threads == 2) || (mach64->render_threads == 4)) ? mach64->render_threads : 1;
    ctx->rp_tex_cache = calloc(1, sizeof(mach64_rp_tex_cache_t));
    ctx->agp.gen      = ~0u;
    for (int i = 0; i < (MACH64_3D_THREADS - 1); i++)
        ctx->helpers[i].agp.gen = ~0u;
    return ctx;
}

void
mach64_3d_close(mach64_3d_t *ctx)
{
    mach64_3d_helpers_close(ctx);
    free(ctx->rp_tex_cache);
    free(ctx);
}
