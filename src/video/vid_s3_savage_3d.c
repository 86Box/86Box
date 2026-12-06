/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          S3 Savage4 3D engine.
 *
 *          Primitives arrive through the BCI as DRAW_PRIM (inline
 *          vertices) or DRAW_INDEXED_PRIM (16-bit indices into the vertex
 *          buffer at register 3Eh). A full vertex is x, y, z, rhw,
 *          diffuse (BGRA), specular (BGR + fog), u0, v0, u1, v1; the skip
 *          flags in the command drop fields.
 *
 *          State registers (indices for SET_REGISTER) follow the Savage4
 *          layout used by the Linux DRM and the Mesa savage driver:
 *          1Eh draw local control, 1Fh palette, 20h/21h texture control,
 *          22h/23h texture address, 24h/25h texture blend, 27h texture
 *          descriptor, 28h-2Fh fog table, 30h fog, 31h stencil, 32h Z
 *          control, 33h Z buffer, 34h destination, 35h/36h draw control,
 *          39h texture blend color, 3Eh vertex buffer.
 *
 *          Destination and Z buffers are tiled (2 KB tiles); textures use
 *          the Savage4 texture tile layout (2 KB tiles of row-major
 *          subtiles, see the Mesa savagetex.c upload code).
 *
 * Authors: Felipe Andrade Allemand Borges
 *
 *          Copyright 2026 Felipe Andrade Allemand Borges.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <wchar.h>
#include <stdbool.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/mem.h>
#include <86box/plat.h>
#include <86box/thread.h>
#include <86box/rom.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/vid_s3_savage.h>
#include <86box/agpgart.h>

#ifdef ENABLE_S3_SAVAGE_3D_LOG
int s3_savage_3d_do_log = ENABLE_S3_SAVAGE_3D_LOG;

static void
s3_savage_3d_log(const char *fmt, ...)
{
    va_list ap;

    if (s3_savage_3d_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define s3_savage_3d_log(fmt, ...)
#endif

/* Hot pixel-path helpers are forced inline into the specialised span
   loops (draw_triangle_exec()). */
#if defined(__GNUC__) || defined(__clang__)
#    define S3D_INLINE static inline __attribute__((always_inline))
#elif defined(_MSC_VER)
#    define S3D_INLINE static __forceinline
#else
#    define S3D_INLINE static inline
#endif

/* Register indices. */
#define R_DRAWLOCALCTRL 0x1e
#define R_TEXPALADDR    0x1f
#define R_TEXCTRL0      0x20
#define R_TEXCTRL1      0x21
#define R_TEXADDR0      0x22
#define R_TEXADDR1      0x23
#define R_TEXBLEND0     0x24
#define R_TEXBLEND1     0x25
#define R_TEXXPRCLR     0x26
#define R_TEXDESCR      0x27
#define R_FOGTABLE      0x28
#define R_FOGCTRL       0x30
#define R_STENCILCTRL   0x31
#define R_ZBUFCTRL      0x32
#define R_ZBUFOFF       0x33
#define R_DESTCTRL      0x34
#define R_DRAWCTRL0     0x35
#define R_DRAWCTRL1     0x36
#define R_TEXBLENDCOLOR 0x39
#define R_VERTBUFADDR   0x3e

/* Vertex components. */
enum {
    V_X = 0,
    V_Y,
    V_Z,
    V_W,
    V_B,
    V_G,
    V_R,
    V_A,
    V_SB,
    V_SG,
    V_SR,
    V_F,
    V_U0,
    V_V0,
    V_U1,
    V_V1,
    V_N
};

/* Texture formats (texDescr). */
enum {
    TFT_S3TC4Bit = 0,
    TFT_Pal8Bit565,
    TFT_Pal8Bit1555,
    TFT_ARGB8888,
    TFT_ARGB1555,
    TFT_ARGB4444,
    TFT_RGB565,
    TFT_Pal8Bit4444,
    TFT_S3TC4A4Bit,
    TFT_S3TC4CA4Bit,
    TFT_S3TCL4,
    TFT_S3TCA4L4,
    TFT_L8,
    TFT_A4L4,
    TFT_I8,
    TFT_A8
};

typedef struct tile_info_t {
    int tw, th;   /* tile size in texels (blocks for S3TC) */
    int win, hin; /* subtiles per tile */
    int sw, sh;   /* subtile size */
    int tiny[2];  /* offsets of the 2x2 and 1x1 levels */
} tile_info_t;

/* Savage3D / Savage4 texture tiling (Mesa tileInfo_s3d_s4). */
static const tile_info_t tile_dxt1 = { 16, 16, 16, 8, 1, 2, { 0x18, 0x10 } };
static const tile_info_t tile_8    = { 64, 32, 16, 4, 4, 8, { 0x30, 0x20 } };
static const tile_info_t tile_16   = { 64, 16, 16, 2, 4, 8, { 0x60, 0x40 } };
static const tile_info_t tile_dxtn = { 16, 8, 16, 4, 1, 2, { 0x30, 0x20 } };
static const tile_info_t tile_32   = { 32, 16, 8, 2, 4, 8, { 0xc0, 0x80 } };

typedef struct tex_state_t {
    int                enabled;
    int                stage; /* 0 or 1 */
    int                fmt;
    int                lw, lh; /* log2 size */
    uint32_t           base;
    int                in_sys;
    int                filter;
    int                mipmap;
    int                umode, vmode;
    uint32_t           tbc;  /* TexBlendCtrl: the stage's combiner */
    uint32_t           ctrl; /* TexCtrl: filter, wrap, combiner argument modifiers */
    int                max_level;
    int                fast_c, fast_a; /* combiner shortcut, see comb_classify() */
    struct {                           /* TexBlendCtrl / TexCtrl fields, see comb_decode() */
        uint8_t a1_cur, a2_sel, rep1, rep2, inv1, inv2, ba_sel, m1_zero, m2_sel, add_sel;
        uint8_t blend, sub, bias, shift;
        uint8_t aa1_cur, aa2_sel, ainv1, ainv2, am1_zero, am2_sel, aba_sel, aadd, ablend, asub;
        int     bcc[4]; /* blend colour, b g r a */
    } cb;
    int                xpr;
    uint32_t           xpr_key; /* TexXprClr in the texel's ARGB8888 form */
    float              lod_bias;
    const tile_info_t *ti;
    int                bpp; /* bytes per texel, or per block for S3TC */
    int                s3tc;
    uint32_t           level_off[12];
    int                lvw[12], lvh[12]; /* level size in texels */
    int                tws, ths, sws, shs; /* log2 of tile / subtile size */
    uint32_t           subsz; /* bytes per subtile */
    int                levels;
    /* Per-level addressing, worked out by tex_setup() for tex_addr(). */
    struct {
        uint32_t base;    /* texture base + level offset */
        int      kind;    /* LK_* */
        int      wt;      /* tiles per row (LK_TILED) */
        uint32_t tstride; /* bytes per column of tiles (LK_WIDE) */
        int      cols;    /* subtiles per row (LK_NARROW) */
        int      extra;   /* LK_SMALL: subtile rows are a subtile apart */
    } lv[12];
    float              scale_u, scale_v; /* level 0 size as floats (1 when unnormalised) */
    uint32_t           range_lo, range_hi; /* video memory the texture can occupy */
    uint32_t           size; /* bytes of all its levels */
} tex_state_t;

enum {
    LK_TILED = 0, /* whole tiles */
    LK_WIDE,      /* a row of tiles, shorter than a tile */
    LK_NARROW,    /* narrower than a tile: one column of subtiles */
    LK_SUBCOLS,   /* small level wider than a subtile */
    LK_SMALL      /* small level within one subtile column */
};

typedef struct raster_t {
    savage_t   *dev;
    tex_state_t tex[2];
    uint32_t    pal[256];
    int         dst_32;
    uint32_t    dst_off;
    int         dst_wtiles;
    uint32_t    z_off;
    int         z_wtiles;
    int         z_32;
    int         zfunc;
    int         z_en;
    int         z_write;
    int         draw_en;
    int         afunc;
    int         a_test;
    int         a_ref;
    int         src_mode, dst_mode;
    int         sub;
    int         flat;
    int         spec;
    int         fog_en;
    int         fog_vertex;
    uint32_t    fog_color;
    int         sc_x0, sc_y0, sc_x1, sc_y1;
    int         cull;
    int         nonnorm;
    uint32_t    blend_color;
    int         z_float;    /* ZBufCtrl floatZEn: depth stored as float */
    int         z_exp_off;  /* ZBufCtrl zExpOffset */
    int         z_from_w;   /* the vertices carry no Z: depth is W */
    int         st_en;
    int         st_func;
    int         st_ref;
    int         st_rmask;
    int         st_wmask;
    int         st_fail;
    int         st_zfail;
    int         st_zpass;
    int         dither;
    int         hdisp; /* display width the defaults were derived from */
    /* The decoded texels of one triangle stay valid for the next one with
       this state unless a texture lies in system memory (the CPU writes it
       at will) or where this state draws (render to texture). */
    int         tex_volatile;
    int         tex_rtt; /* a texture within reach of the destination or Z buffer */
    /* Video memory this state writes: destination and Z rows up to the
       scissor, plus a row of tiles for columns past the surface width. */
    uint32_t    fp_lo[2], fp_hi[2];
    int         fp_n;
} raster_t;

/* Texel caches of a render thread. An entry is valid while its generation
   matches the current one; the CPU thread decides, per triangle, whether a
   new generation starts (see draw_triangle()). */
#define DXT_CACHE 256
#define ROW_CACHE 512
#define SYS_PAGES 64

/* The four taps of the last bilinear lookup of a stage in a mip level (by
   the level's parity, for trilinear filtering): neighbouring pixels of a
   magnified texture mostly read the same four texels. */
typedef struct tex_taps_t {
    uint32_t gen; /* 0: empty */
    int      level, xa, ya, xb, yb;
    uint32_t c[4];
} tex_taps_t;

/* The S3TC block of the last lookup of a stage in a mip level (by the
   level's parity) and the cache entry it was found in. */
typedef struct tex_blk_memo_t {
    int      bx, by, level, e;
    uint64_t key;
    uint32_t tag;
} tex_blk_memo_t;

typedef struct tex_cache_t {
    const raster_t *r;
    uint32_t        gen;
    tex_blk_memo_t  blk[2][2]; /* [stage][level & 1] */
    /* Decoded S3TC blocks: key = generation << 32 | block address. */
    uint64_t dxt_key[DXT_CACHE];
    uint32_t dxt_tag[DXT_CACHE];
    uint32_t dxt_texel[DXT_CACHE][16];
    /* Decoded rows of 4 texels (one subtile row): key = generation << 32 |
       tag. */
    uint64_t row_key[ROW_CACHE];
    uint32_t row_texel[ROW_CACHE][4];
    tex_taps_t taps[2][2]; /* [stage][level & 1] */
    /* System memory pages read this generation, see tex_bytes(). */
    uint32_t       sys_page[SYS_PAGES];
    uint32_t       sys_gen[SYS_PAGES];
    const uint8_t *sys_ptr[SYS_PAGES];
} tex_cache_t;

/* x * 255 / 31 for 5-bit channels. */
static const uint8_t c5to8[32] = {
    0, 8, 16, 24, 32, 41, 49, 57, 65, 74, 82, 90, 98, 106, 115, 123,
    131, 139, 148, 156, 164, 172, 180, 189, 197, 205, 213, 222, 230, 238, 246, 255
};

static int
vtx_size(int skip)
{
    int n = 10;

    for (int i = 0; i < 8; i++)
        if (skip & (1 << i))
            n--;
    return n;
}

static inline float
dw2f(uint32_t v)
{
    float f;

    memcpy(&f, &v, 4);
    return f;
}

static inline int
clampi(int v, int lo, int hi)
{
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

/* (a * b + 127) / 255 for a, b in [0, 255], without a division (checked
   for every pair). */
static inline int
mul255(int a, int b)
{
    uint32_t x = (uint32_t) (a * b) + 128;

    return (int) ((x + (x >> 8)) >> 8);
}

/* x / 255 for x in [0, 65025] (checked for every value). */
static inline int
div255(uint32_t x)
{
    return (int) ((x + 1 + (x >> 8)) >> 8);
}

static inline float
clampf(float v, float lo, float hi)
{
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

/* ------------------------------------------------------------------ */
/* Textures                                                            */
/* ------------------------------------------------------------------ */

static inline int
ifloor(float f)
{
    int i;

    if (f > 1048576.0f)
        f = 1048576.0f;
    else if (f < -1048576.0f)
        f = -1048576.0f;
    i = (int) f;
    return (f < (float) i) ? (i - 1) : i;
}

static inline int
log2i(int v)
{
    int l = 0;

    while ((1 << l) < v)
        l++;
    return l;
}

static uint32_t
level_size(const tex_state_t *t, int w, int h)
{
    if (t->s3tc) {
        w = (w + 3) / 4;
        h = (h + 3) / 4;
        if (w >= 2 && h >= 2)
            return w * h * t->bpp;
        if (w <= 1 && h <= 1)
            return 0;
        if (w >= 2)
            return w * 2 * t->bpp;
        if (h >= 2)
            return 2 * h * t->bpp;
        return 4 * t->bpp;
    }
    if (w >= 8 && h >= 8)
        return w * h * t->bpp;
    if (w <= 4 && h <= 4)
        return 0;
    if (w >= 8)
        return w * 8 * t->bpp;
    if (h >= 8)
        return 8 * h * t->bpp;
    return 64 * t->bpp;
}

static inline uint32_t rgb565_to_argb(uint16_t c);

static void
tex_setup(raster_t *r, int n)
{
    savage_t    *dev  = r->dev;
    uint32_t     desc = dev->s3d.regs[R_TEXDESCR];
    uint32_t     ctrl = dev->s3d.regs[R_TEXCTRL0 + n];
    uint32_t     addr = dev->s3d.regs[R_TEXADDR0 + n];
    uint32_t     tbc  = dev->s3d.regs[R_TEXBLEND0 + n];
    tex_state_t *t    = &r->tex[n];
    uint32_t     off;
    int          w;
    int          h;

    t->enabled = !!(desc & (1 << (25 + n)));
    t->stage   = n;
    if (!t->enabled)
        return;

    t->lw     = (desc >> (n ? 12 : 0)) & 0xf;
    t->lh     = (desc >> (n ? 16 : 4)) & 0xf;
    t->fmt    = (desc >> (n ? 20 : 8)) & 0xf;
    t->base   = addr & ~7;
    t->in_sys = addr & 1; /* 2 = video memory, 1 = system, 3 = AGP (DRM: bit 0 clear = local) */
    t->filter = ctrl & 3;
    t->mipmap = !!(ctrl & 4);
    t->lod_bias = ((float) (((int32_t) (ctrl << 20)) >> 23)) / 32.0f;
    t->umode  = (ctrl >> 16) & 3;
    t->vmode  = (ctrl >> 18) & 3;
    t->xpr    = !!(ctrl & (1 << 21));
    t->s3tc   = 0;

    switch (t->fmt) {
        case TFT_S3TC4Bit:
        case TFT_S3TCL4:
            t->ti   = &tile_dxt1;
            t->bpp  = 8;
            t->s3tc = 1;
            break;
        case TFT_S3TC4A4Bit:
        case TFT_S3TC4CA4Bit:
        case TFT_S3TCA4L4:
            t->ti   = &tile_dxtn;
            t->bpp  = 16;
            t->s3tc = 1;
            break;
        case TFT_ARGB8888:
            t->ti  = &tile_32;
            t->bpp = 4;
            break;
        case TFT_ARGB1555:
        case TFT_ARGB4444:
        case TFT_RGB565:
        case TFT_A4L4:
            t->ti  = &tile_16;
            t->bpp = 2;
            break;
        default:
            t->ti  = &tile_8;
            t->bpp = 1;
            break;
    }
    if (t->fmt == TFT_A4L4) {
        t->ti  = &tile_8;
        t->bpp = 1;
    }

    /* Mip level offsets. */
    off = 0;
    w   = 1 << t->lw;
    h   = 1 << t->lh;
    t->levels = 0;
    for (int l = 0; l < 12; l++) {
        uint32_t sz;

        t->level_off[l] = off;
        t->lvw[l]       = w;
        t->lvh[l]       = h;
        t->levels++;
        sz = level_size(t, w, h);
        off += sz;
        if (w == 1 && h == 1)
            break;
        if (w > 1)
            w >>= 1;
        if (h > 1)
            h >>= 1;
    }

    t->tbc   = tbc;
    t->ctrl  = ctrl;
    t->tws   = log2i(t->ti->tw);
    t->ths   = log2i(t->ti->th);
    t->sws   = log2i(t->ti->sw);
    t->shs   = log2i(t->ti->sh);
    t->subsz = t->ti->sw * t->ti->sh * t->bpp;

    /* Per-level addressing (the cases of tex_addr()). */
    for (int l = 0; l < t->levels; l++) {
        const tile_info_t *ti = t->ti;
        int                lw = t->lvw[l];
        int                lh = t->lvh[l];
        int                sz = (lw > lh) ? lw : lh;

        t->lv[l].base  = t->base + t->level_off[l];
        t->lv[l].extra = 0;
        if (t->s3tc) {
            lw = (lw + 3) >> 2;
            lh = (lh + 3) >> 2;
        }
        if (t->s3tc ? (lw >= 2 && lh >= 2) : (lw >= 8 && lh >= 8)) {
            if (lw >= ti->tw && lh >= ti->th) {
                t->lv[l].kind = LK_TILED;
                t->lv[l].wt   = lw >> t->tws;
            } else if (lw >= ti->tw) {
                t->lv[l].kind    = LK_WIDE;
                t->lv[l].tstride = ti->tw * t->bpp * lh;
            } else {
                t->lv[l].kind = LK_NARROW;
                t->lv[l].cols = lw >> t->sws;
            }
        } else if (lw > ti->sw)
            t->lv[l].kind = LK_SUBCOLS;
        else {
            t->lv[l].kind = LK_SMALL;
            if (!t->s3tc && (sz > 4))
                t->lv[l].extra = (ti->sw <= 4);
            else if (sz <= 2)
                t->lv[l].base += ti->tiny[sz - 1];
        }
    }
    t->scale_u = (float) (1 << t->lw);
    t->scale_v = (float) (1 << t->lh);
    /* Generous bounds of the memory the texture can occupy. */
    t->range_lo = t->base;
    t->range_hi = t->base + off + 0x10000;
    t->size     = off;

    /* dMax: last mip level the application supplied. */
    t->max_level = t->levels - 1;
    if (((ctrl >> 12) & 0xf) < t->max_level)
        t->max_level = (ctrl >> 12) & 0xf;

    /* texXprEn is a colour key, not an alpha test: a texel equal to
       TexXprClr (26h) gets alpha 0, and the alpha test and alpha blending
       decide what that does. The texel is not dropped on its own: S3's
       Windows 9x OpenGL ICD and D3D driver set texXprEn on every stage
       with a key of 0, and Mesa sets it on Savage4 without loading the key
       ("needed to get alphatest and alpha blending working properly"), so
       a discard would punch holes wherever an opaque texture is pure black
       (the occupants in Midtown Madness' rear windows). Mesa's Savage3D
       note that a zero key "makes all black texels transparent in some
       texture environment modes" fits a forced alpha. Zero-alpha texels
       themselves are kept: dropping them loses additive layers such as
       the Quake III menu banner. The key is held in the texel's own
       format, so convert it like a texel; for S3TC, the zero key matches
       transparent black. */
    t->xpr_key = 0;
    if (t->xpr && !t->s3tc) {
        uint32_t key = dev->s3d.regs[R_TEXXPRCLR];

        switch (t->fmt) {
            case TFT_ARGB8888:
                t->xpr_key = key;
                break;
            case TFT_ARGB1555:
                t->xpr_key = ((key & 0x8000) ? 0xff000000 : 0) | ((((key >> 10) & 0x1f) * 255 / 31) << 16) |
                             ((((key >> 5) & 0x1f) * 255 / 31) << 8) | ((key & 0x1f) * 255 / 31);
                break;
            case TFT_ARGB4444:
                t->xpr_key = (((key >> 12) & 0xf) * 0x11 << 24) | (((key >> 8) & 0xf) * 0x11 << 16) |
                             (((key >> 4) & 0xf) * 0x11 << 8) | ((key & 0xf) * 0x11);
                break;
            case TFT_RGB565:
                t->xpr_key = rgb565_to_argb(key & 0xffff);
                break;
            default:
                /* Palettized and 8-bit formats: transparent black. */
                break;
        }
    }
}

static void apply_texture(const raster_t *r, const tex_state_t *t, uint32_t texel, const int *diff, int *cur);

enum {
    FAST_NONE = 0,
    FAST_MODULATE, /* texel * current */
    FAST_TEX,      /* texel */
    FAST_CUR       /* current, unchanged */
};

/* Most stages reduce to modulate / replace / pass-through. Probe the full
   combiner with a few inputs and use a shortcut when one matches exactly. */
static void
comb_classify(raster_t *r, tex_state_t *t)
{
    static const uint32_t probe_tex[6] = { 0x80ff4020, 0x00123456, 0xff00ff7f, 0x3cc3a55a, 0x01fe8001, 0xc0102030 };
    static const int      probe_cur[6][4] = { { 10, 200, 255, 77 }, { 255, 0, 128, 255 }, { 3, 99, 180, 0 },
                                              { 128, 128, 128, 128 }, { 250, 17, 40, 201 }, { 0, 255, 66, 9 } };
    int                   ok_c[4] = { 0, 1, 1, 1 };
    int                   ok_a[4] = { 0, 1, 1, 1 };

    for (int p = 0; p < 6; p++) {
        int      cur[4];
        int      tx[4] = { probe_tex[p] & 0xff, (probe_tex[p] >> 8) & 0xff, (probe_tex[p] >> 16) & 0xff, probe_tex[p] >> 24 };
        int      diff[4];

        for (int i = 0; i < 4; i++)
            cur[i] = diff[i] = probe_cur[p][i];
        apply_texture(r, t, probe_tex[p], diff, cur);
        for (int i = 0; i < 4; i++) {
            int *ok = (i < 3) ? ok_c : ok_a;

            if (cur[i] != (tx[i] * probe_cur[p][i] + 127) / 255)
                ok[FAST_MODULATE] = 0;
            if (cur[i] != tx[i])
                ok[FAST_TEX] = 0;
            if (cur[i] != probe_cur[p][i])
                ok[FAST_CUR] = 0;
        }
    }
    t->fast_c = t->fast_a = FAST_NONE;
    for (int m = FAST_MODULATE; m <= FAST_CUR; m++) {
        if (ok_c[m] && !t->fast_c)
            t->fast_c = m;
        if (ok_a[m] && !t->fast_a)
            t->fast_a = m;
    }
    /* Both halves must have a shortcut, else run the full combiner. */
    if (!t->fast_c || !t->fast_a)
        t->fast_c = t->fast_a = FAST_NONE;
}

S3D_INLINE void apply_texture_dec(const tex_state_t *t, uint32_t texel, const int *diff, int *cur);

S3D_INLINE void
apply_texture_fast(const raster_t *r, const tex_state_t *t, uint32_t texel, const int *diff, int *cur)
{
    if (t->fast_c == FAST_NONE) {
        apply_texture_dec(t, texel, diff, cur);
        return;
    }
    if (t->fast_c == FAST_MODULATE) {
        cur[0] = mul255((int) (texel & 0xff), cur[0]);
        cur[1] = mul255((int) ((texel >> 8) & 0xff), cur[1]);
        cur[2] = mul255((int) ((texel >> 16) & 0xff), cur[2]);
    } else if (t->fast_c == FAST_TEX) {
        cur[0] = texel & 0xff;
        cur[1] = (texel >> 8) & 0xff;
        cur[2] = (texel >> 16) & 0xff;
    }
    if (t->fast_a == FAST_MODULATE)
        cur[3] = mul255((int) (texel >> 24), cur[3]);
    else if (t->fast_a == FAST_TEX)
        cur[3] = texel >> 24;
}

/* One byte of the palette, read from video or system memory. Runs on the
   CPU thread, without a texel cache. */
static inline uint8_t
pal_rb(savage_t *dev, int in_sys, uint32_t addr)
{
    if (in_sys)
        return mem_readb_phys(addr);
    return dev->svga.vram[addr & dev->vram_mask];
}

static inline int
fmt_is_pal(int fmt)
{
    return (fmt == TFT_Pal8Bit565) || (fmt == TFT_Pal8Bit1555) || (fmt == TFT_Pal8Bit4444);
}

static void
pal_setup(raster_t *r, const tex_state_t *t)
{
    savage_t *dev     = r->dev;
    uint32_t  desc    = dev->s3d.regs[R_TEXDESCR];
    int       new_pal = !!(desc & 0x80000000u);
    int       fmt     = t->fmt;

    /* Savage4 keeps an on-chip 256-entry palette SRAM that is reloaded from
       TexPalAddr only when TexDescr.newPal (bit 31) is set; when newPal is
       clear, subsequent draws (even with textures in another memory space)
       reuse the latched palette. */
    if ((new_pal && dev->s3d.pal_dirty) || !dev->s3d.pal_loaded) {
        uint32_t addr   = dev->s3d.regs[R_TEXPALADDR] & ~7;
        int      size   = 64 * (((desc >> 29) & 3) + 1); /* 64, 128, 192, 256 */
        int      in_sys = t->in_sys || (addr > dev->vram_mask);

        if (size > 256)
            size = 256;
        for (int i = 0; i < 256; i++) {
            dev->s3d.pal_raw[i] = (i < size) ? (pal_rb(dev, in_sys, addr + i * 2) |
                                                (pal_rb(dev, in_sys, addr + i * 2 + 1) << 8))
                                             : 0;
        }
        dev->s3d.pal_loaded = 1;
        dev->s3d.pal_dirty  = 0;
    }

    for (int i = 0; i < 256; i++) {
        uint16_t c = dev->s3d.pal_raw[i];
        uint32_t a;
        uint32_t rr;
        uint32_t g;
        uint32_t b;

        switch (fmt) {
            case TFT_Pal8Bit1555:
                a  = (c & 0x8000) ? 0xff : 0;
                rr = ((c >> 10) & 0x1f) << 3;
                g  = ((c >> 5) & 0x1f) << 3;
                b  = (c & 0x1f) << 3;
                break;
            case TFT_Pal8Bit4444:
                a  = ((c >> 12) & 0xf) * 0x11;
                rr = ((c >> 8) & 0xf) * 0x11;
                g  = ((c >> 4) & 0xf) * 0x11;
                b  = (c & 0xf) * 0x11;
                break;
            default:
                a  = 0xff;
                rr = ((c >> 11) & 0x1f) << 3;
                g  = ((c >> 5) & 0x3f) << 2;
                b  = (c & 0x1f) << 3;
                break;
        }
        r->pal[i] = (a << 24) | (rr << 16) | (g << 8) | b;
    }
}

/* Address of texel (x, y) (blocks for S3TC; both >= 0) in a level, with
   the level's layout worked out by tex_setup(). */
S3D_INLINE uint32_t
tex_addr(const tex_state_t *t, int level, int x, int y)
{
    const tile_info_t *ti = t->ti;
    uint32_t           base = t->lv[level].base;
    int                sub_stride = ti->sw * t->bpp;

    switch (t->lv[level].kind) {
        case LK_TILED: {
            int sx   = (x & (ti->tw - 1)) >> t->sws;
            int sy   = (y & (ti->th - 1)) >> t->shs;
            int in   = (((y & (ti->sh - 1)) << t->sws) + (x & (ti->sw - 1))) * t->bpp;
            int tile = (y >> t->ths) * t->lv[level].wt + (x >> t->tws);

            return base + (tile << 11) + (sy * ti->win + sx) * t->subsz + in;
        }
        case LK_WIDE: {
            int sx = (x & (ti->tw - 1)) >> t->sws;
            int sy = (y & (ti->th - 1)) >> t->shs;
            int in = (((y & (ti->sh - 1)) << t->sws) + (x & (ti->sw - 1))) * t->bpp;

            return base + (x >> t->tws) * t->lv[level].tstride + (sy * ti->win + sx) * t->subsz + in;
        }
        case LK_NARROW: {
            /* Narrower than a tile: one column of row-major subtiles for the
               whole height, which can exceed a tile's (a 32x32 16-bit texture
               is 4 subtile rows, not 2). */
            int sx = (x & (ti->tw - 1)) >> t->sws;
            int in = (((y & (ti->sh - 1)) << t->sws) + (x & (ti->sw - 1))) * t->bpp;

            return base + ((y >> t->shs) * t->lv[level].cols + sx) * t->subsz + in;
        }
        case LK_SUBCOLS:
            return base + (x >> t->sws) * (sub_stride * ti->sh) + y * sub_stride + (x & (ti->sw - 1)) * t->bpp;
        default:
            if (t->lv[level].extra)
                return base + y * sub_stride + (uint32_t) (y >> t->shs) * sub_stride * ti->sh + x * t->bpp;
            return base + y * sub_stride + x * t->bpp;
    }
}

static inline uint32_t
rgb565_to_argb(uint16_t c)
{
    uint32_t r = (c >> 11) & 0x1f;
    uint32_t g = (c >> 5) & 0x3f;
    uint32_t b = c & 0x1f;

    return 0xff000000 | (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
}

/* len (at most 16) bytes of texture memory at a, as the texel reads see
   them. System memory is read in place through a page pointer looked up
   once per page and cache generation (each triangle with such a texture
   starts one), as the Mach64 rasteriser does: the AGP aperture's handlers
   would otherwise translate every byte through the GART. */
static void
tex_bytes(tex_cache_t *tc, const tex_state_t *t, uint32_t a, uint8_t *buf, int len)
{
    savage_t *dev = tc->r->dev;

    if (!t->in_sys) {
        uint32_t m = dev->vram_mask;

        if (((a & m) + (uint32_t) len) <= (m + 1))
            memcpy(buf, &dev->svga.vram[a & m], len);
        else {
            for (int i = 0; i < len; i++)
                buf[i] = dev->svga.vram[(a + i) & m];
        }
        return;
    }
    if (((a & 0xfff) + (uint32_t) len) <= 0x1000) {
        uint32_t page = a & ~0xfffu;
        int      e    = (page >> 12) & (SYS_PAGES - 1);

        if ((tc->sys_page[e] != page) || (tc->sys_gen[e] != tc->gen)) {
            tc->sys_page[e] = page;
            tc->sys_gen[e]  = tc->gen;
            tc->sys_ptr[e]  = agpgart_bus_ptr(page, 0x1000);
        }
        if (tc->sys_ptr[e]) {
            memcpy(buf, tc->sys_ptr[e] + (a & 0xfff), len);
            return;
        }
    }
    for (int i = 0; i < len; i++)
        buf[i] = mem_readb_phys(a + i);
}

/* Decode one 4x4 S3TC block into ARGB8888 texels. */
static void
dxt_decode(tex_cache_t *tc, const tex_state_t *t, uint32_t blk, uint32_t *out)
{
    int      dxt1 = (t->fmt == TFT_S3TC4Bit) || (t->fmt == TFT_S3TCL4);
    uint8_t  b[16];
    uint8_t *cb = dxt1 ? b : (b + 8);
    uint16_t c0;
    uint16_t c1;
    uint32_t bits;
    uint32_t pal[4];
    int      al[16];

    tex_bytes(tc, t, blk, b, dxt1 ? 8 : 16);
    c0   = cb[0] | (cb[1] << 8);
    c1   = cb[2] | (cb[3] << 8);
    bits = cb[4] | (cb[5] << 8) | (cb[6] << 16) | ((uint32_t) cb[7] << 24);
    pal[0] = rgb565_to_argb(c0);
    pal[1] = rgb565_to_argb(c1);
    pal[2] = pal[3] = 0;
    for (int s = 0; s < 24; s += 8) {
        int ca = (pal[0] >> s) & 0xff;
        int cc = (pal[1] >> s) & 0xff;

        if ((c0 > c1) || !dxt1) {
            pal[2] |= (uint32_t) ((2 * ca + cc) / 3) << s;
            pal[3] |= (uint32_t) ((ca + 2 * cc) / 3) << s;
        } else
            pal[2] |= (uint32_t) ((ca + cc) / 2) << s;
    }
    pal[2] |= 0xff000000;
    pal[3] |= ((c0 > c1) || !dxt1) ? 0xff000000 : 0;

    if (dxt1) {
        for (int i = 0; i < 16; i++)
            out[i] = pal[(bits >> (2 * i)) & 3];
        return;
    }
    if (t->fmt == TFT_S3TC4A4Bit) {
        uint32_t lo = b[0] | (b[1] << 8) | (b[2] << 16) | ((uint32_t) b[3] << 24);
        uint32_t hi = b[4] | (b[5] << 8) | (b[6] << 16) | ((uint32_t) b[7] << 24);

        for (int i = 0; i < 16; i++)
            al[i] = (((i < 8) ? (lo >> (4 * i)) : (hi >> (4 * (i - 8)))) & 0xf) * 0x11;
    } else {
        uint64_t q;
        int      a0;
        int      a1;
        uint64_t ab;
        int      apal[8];

        q = 0;
        for (int i = 0; i < 8; i++)
            q |= (uint64_t) b[i] << (8 * i);
        a0 = q & 0xff;
        a1 = (q >> 8) & 0xff;
        ab = q >> 16;
        /* The block's eight alpha values. */
        apal[0] = a0;
        apal[1] = a1;
        for (int ai = 2; ai < 8; ai++) {
            if (a0 > a1)
                apal[ai] = ((8 - ai) * a0 + (ai - 1) * a1) / 7;
            else if (ai == 6)
                apal[ai] = 0;
            else if (ai == 7)
                apal[ai] = 255;
            else
                apal[ai] = ((6 - ai) * a0 + (ai - 1) * a1) / 5;
        }
        for (int i = 0; i < 16; i++)
            al[i] = apal[(ab >> (3 * i)) & 7];
    }
    for (int i = 0; i < 16; i++)
        out[i] = (pal[(bits >> (2 * i)) & 3] & 0xffffff) | ((uint32_t) al[i] << 24);
}

/* Decode the four texels at ra (a row of a subtile) into out. */
static void
tex_row_decode(tex_cache_t *tc, const tex_state_t *t, uint32_t ra, uint32_t *out)
{
    const raster_t *r = tc->r;
    uint8_t         b[16];

    tex_bytes(tc, t, ra, b, 4 * t->bpp);
    for (int i = 0; i < 4; i++) {
        uint32_t v;

        switch (t->fmt) {
            case TFT_ARGB8888:
                out[i] = b[4 * i] | (b[4 * i + 1] << 8) | (b[4 * i + 2] << 16) | ((uint32_t) b[4 * i + 3] << 24);
                break;
            case TFT_ARGB1555:
                v      = b[2 * i] | (b[2 * i + 1] << 8);
                out[i] = ((v & 0x8000) ? 0xff000000 : 0) | ((uint32_t) c5to8[(v >> 10) & 0x1f] << 16) |
                         ((uint32_t) c5to8[(v >> 5) & 0x1f] << 8) | c5to8[v & 0x1f];
                break;
            case TFT_ARGB4444:
                v      = b[2 * i] | (b[2 * i + 1] << 8);
                out[i] = (((v >> 12) & 0xf) * 0x11 << 24) | (((v >> 8) & 0xf) * 0x11 << 16) |
                         (((v >> 4) & 0xf) * 0x11 << 8) | ((v & 0xf) * 0x11);
                break;
            case TFT_RGB565:
                out[i] = rgb565_to_argb(b[2 * i] | (b[2 * i + 1] << 8));
                break;
            case TFT_Pal8Bit565:
            case TFT_Pal8Bit1555:
            case TFT_Pal8Bit4444:
                out[i] = r->pal[b[i]];
                break;
            case TFT_L8:
                v      = b[i];
                out[i] = 0xff000000 | (v << 16) | (v << 8) | v;
                break;
            case TFT_A4L4:
                v      = b[i];
                out[i] = (((v >> 4) * 0x11) << 24) | (((v & 0xf) * 0x11) * 0x010101);
                break;
            case TFT_I8:
                v      = b[i];
                out[i] = (v << 24) | (v << 16) | (v << 8) | v;
                break;
            case TFT_A8:
                out[i] = ((uint32_t) b[i] << 24) | 0xffffff;
                break;
            default:
                out[i] = 0xffffffff;
                break;
        }
    }
}

/* Four horizontally adjacent texels (x & ~3 .. x | 3) are contiguous in
   every uncompressed layout (subtiles are 4 texels wide), so they are
   decoded together and kept while the cache generation lasts. */
S3D_INLINE const uint32_t *
tex_row(tex_cache_t *tc, const tex_state_t *t, int level, int x, int y)
{
    uint32_t stage = (uint32_t) t->stage;
    uint32_t tag   = 0x80000000u | (stage << 27) | ((uint32_t) level << 23) | ((uint32_t) (y & 0xfff) << 11) |
                   ((uint32_t) (x >> 2) & 0x7ff);
    uint64_t key   = ((uint64_t) tc->gen << 32) | tag;
    int      e     = ((x >> 2) + (y << 3) + (level << 5) + (stage << 8)) & (ROW_CACHE - 1);

    if (tc->row_key[e] != key) {
        tex_row_decode(tc, t, tex_addr(t, level, x & ~3, y), tc->row_texel[e]);
        tc->row_key[e] = key;
    }
    return tc->row_texel[e];
}

/* The 16 decoded texels of S3TC block (bx, by) of a level. */
S3D_INLINE const uint32_t *
tex_block(tex_cache_t *tc, const tex_state_t *t, int level, int bx, int by)
{
    tex_blk_memo_t *m = &tc->blk[t->stage][level & 1];
    uint32_t        blk;
    uint32_t        tag;
    uint64_t        key;
    int             e;

    /* Neighbouring pixels mostly stay in the block of the last lookup:
       reuse its cache entry while it still holds that block. */
    if ((m->bx == bx) && (m->by == by) && (m->level == level) && (tc->dxt_key[m->e] == m->key) &&
        (tc->dxt_tag[m->e] == m->tag) && ((uint32_t) (m->key >> 32) == tc->gen))
        return tc->dxt_texel[m->e];

    blk = tex_addr(t, level, bx, by);
    tag = 0x80000000 | (t->fmt << 1) | t->in_sys;
    key = ((uint64_t) tc->gen << 32) | blk;
    e   = ((blk >> 3) ^ (blk >> 11)) & (DXT_CACHE - 1);
    if ((tc->dxt_key[e] != key) || (tc->dxt_tag[e] != tag)) {
        dxt_decode(tc, t, blk, tc->dxt_texel[e]);
        tc->dxt_key[e] = key;
        tc->dxt_tag[e] = tag;
    }
    m->bx    = bx;
    m->by    = by;
    m->level = level;
    m->e     = e;
    m->key   = key;
    m->tag   = tag;
    return tc->dxt_texel[e];
}

/* Fetch texel (x, y) of a level as ARGB8888. */
S3D_INLINE uint32_t
tex_fetch(tex_cache_t *tc, const tex_state_t *t, int level, int x, int y)
{
    if (t->s3tc)
        return tex_block(tc, t, level, x >> 2, y >> 2)[((y & 3) << 2) | (x & 3)];
    return tex_row(tc, t, level, x, y)[x & 3];
}

static inline int
tex_wrap(int c, int size, int mode)
{
    switch (mode) {
        case 1: /* clamp */
            return clampi(c, 0, size - 1);
        case 2: { /* mirror */
            int p = c & (2 * size - 1);

            return (p >= size) ? (2 * size - 1 - p) : p;
        }
        default:
            return c & (size - 1);
    }
}

/* a + (b - a) * f / 256 on all four channels, two at a time. */
static inline uint32_t
lerp_argb(uint32_t a, uint32_t b, int f)
{
    uint32_t arb = a & 0x00ff00ff;
    uint32_t aag = (a >> 8) & 0x00ff00ff;
    uint32_t brb = b & 0x00ff00ff;
    uint32_t bag = (b >> 8) & 0x00ff00ff;
    uint32_t rb  = ((arb * (uint32_t) (256 - f) + brb * (uint32_t) f) >> 8) & 0x00ff00ff;
    uint32_t ag  = ((aag * (uint32_t) (256 - f) + bag * (uint32_t) f) >> 8) & 0x00ff00ff;

    return rb | (ag << 8);
}

/* The bilinear blend of taps c[0] c[1] (top row) and c[2] c[3]. */
static inline uint32_t
bilerp_argb(const uint32_t *c, int fx, int fy)
{
    return lerp_argb(lerp_argb(c[0], c[1], fx), lerp_argb(c[2], c[3], fx), fy);
}

S3D_INLINE uint32_t
tex_sample_level(tex_cache_t *tc, const tex_state_t *t, int level, float u, float v, int linear)
{
    const raster_t *r = tc->r;
    int      w = t->lvw[level];
    int      h = t->lvh[level];
    float    fu;
    float    fv;
    uint32_t out = 0;

    fu = u * w;
    fv = v * h;
    if (r->nonnorm) {
        fu = u / (float) (1 << level);
        fv = v / (float) (1 << level);
    }

    if (!linear) {
        int x = tex_wrap(ifloor(fu), w, t->umode);
        int y = tex_wrap(ifloor(fv), h, t->vmode);

        return tex_fetch(tc, t, level, x, y);
    }

    {
        float    xf = fu - 0.5f;
        float    yf = fv - 0.5f;
        int      x0 = ifloor(xf);
        int      y0 = ifloor(yf);
        int      fx = (int) ((xf - x0) * 256.0f);
        int      fy = (int) ((yf - y0) * 256.0f);
        uint32_t    c[4];
        int         xa = tex_wrap(x0, w, t->umode);
        int         xb = tex_wrap(x0 + 1, w, t->umode);
        int         ya = tex_wrap(y0, h, t->vmode);
        int         yb = tex_wrap(y0 + 1, h, t->vmode);
        tex_taps_t *tp = &tc->taps[t->stage][level & 1];

        /* The taps of the last lookup, while no texture can change under
           the decoded texels within a triangle. */
        if (!r->tex_volatile && (tp->gen == tc->gen) && (tp->xa == xa) && (tp->ya == ya) && (tp->xb == xb) &&
            (tp->yb == yb) && (tp->level == level))
            return bilerp_argb(tp->c, fx, fy);

        if (!t->s3tc && (xb == xa + 1) && ((xa & 3) != 3)) {
            /* Both columns in one decoded row of 4. */
            const uint32_t *ra = tex_row(tc, t, level, xa, ya);

            c[0] = ra[xa & 3];
            c[1] = ra[xb & 3];
            ra   = tex_row(tc, t, level, xa, yb);
            c[2] = ra[xa & 3];
            c[3] = ra[xb & 3];
        } else if (t->s3tc && ((xa >> 2) == (xb >> 2)) && ((ya >> 2) == (yb >> 2))) {
            /* All four taps in one S3TC block. */
            const uint32_t *b = tex_block(tc, t, level, xa >> 2, ya >> 2);

            c[0] = b[((ya & 3) << 2) | (xa & 3)];
            c[1] = b[((ya & 3) << 2) | (xb & 3)];
            c[2] = b[((yb & 3) << 2) | (xa & 3)];
            c[3] = b[((yb & 3) << 2) | (xb & 3)];
        } else {
            c[0] = tex_fetch(tc, t, level, xa, ya);
            c[1] = tex_fetch(tc, t, level, xb, ya);
            c[2] = tex_fetch(tc, t, level, xa, yb);
            c[3] = tex_fetch(tc, t, level, xb, yb);
        }
        if (!r->tex_volatile) {
            tp->gen   = tc->gen;
            tp->level = level;
            tp->xa    = xa;
            tp->ya    = ya;
            tp->xb    = xb;
            tp->yb    = yb;
            memcpy(tp->c, c, sizeof(c));
        }
        out = bilerp_argb(c, fx, fy);
    }
    return out;
}

/* Filter modes (TexCtrl bits 1:0): 0 point, 1 bilinear, 3 trilinear (bilinear
   in the two nearest mip levels, blended by the LOD fraction). Point and
   bilinear use the nearest mip level when mipmapping is on. */
S3D_INLINE uint32_t
tex_sample(tex_cache_t *tc, const tex_state_t *t, float u, float v, float lod)
{
    int      linear = (t->filter != 0);
    int      level;
    int      frac;
    uint32_t a;
    uint32_t b;

    if (!t->mipmap || (lod <= 0.0f) || (t->max_level <= 0))
        return tex_sample_level(tc, t, 0, u, v, linear);

    if (t->filter != 3) {
        level = (int) (lod + 0.5f);
        if (level > t->max_level)
            level = t->max_level;
        return tex_sample_level(tc, t, level, u, v, linear);
    }

    level = (int) lod;
    if (level >= t->max_level)
        return tex_sample_level(tc, t, t->max_level, u, v, 1);
    frac = (int) ((lod - (float) level) * 256.0f);
    a    = tex_sample_level(tc, t, level, u, v, 1);
    if (!frac)
        return a;
    b = tex_sample_level(tc, t, level + 1, u, v, 1);
    return lerp_argb(a, b, frac);
}

/* ------------------------------------------------------------------ */
/* Pixel pipeline                                                      */
/* ------------------------------------------------------------------ */

static inline int
cmp_pass(int func, uint32_t a, uint32_t b)
{
    switch (func) {
        case 0:
            return 0;
        case 1:
            return a < b;
        case 2:
            return a == b;
        case 3:
            return a <= b;
        case 4:
            return a > b;
        case 5:
            return a != b;
        case 6:
            return a >= b;
        default:
            return 1;
    }
}

static inline int
blend_factor(int mode, int src, const int *s, const int *d, int c)
{
    /* c: 0..2 = b,g,r, 3 = alpha. Values 0..255. */
    if (src) {
        switch (mode & 7) {
            case 0:
                return 0;
            case 1:
                return 255;
            case 2:
                return d[c];
            case 3:
                return 255 - d[c];
            case 4:
                return s[3];
            case 5:
                return 255 - s[3];
            case 6:
                return d[3];
            default:
                return 255 - d[3];
        }
    }
    switch (mode & 7) {
        case 0:
            return 0;
        case 1:
            return 255;
        case 2:
            return s[c];
        case 3:
            return 255 - s[c];
        case 4:
            return s[3];
        case 5:
            return 255 - s[3];
        case 6:
            return d[3];
        default:
            return 255 - d[3];
    }
}

/* Savage4 texture combiner: one stage per texture unit, programmed by
   TexBlendCtrl (24h/25h) with argument modifiers in TexCtrl (20h/21h).
   Field layout from Mesa's savage_3d_reg.h; argument and operand encodings
   follow from the TBC_* values its driver and S3's Windows driver use:

     arg1 select    0 = texel, 1 and 3 = current colour (diffuse in stage
                    0), 2 = the other stage's texel (stage 1 only; Mesa
                    loops the same texture back through stage 1, so the
                    stage's own texel stands in for it)
     arg2 select    0 = current colour, 4 = texel
     mod1 select    0 = arg1, 1 = zero
     mod2 select    0 = arg2, 1 = blend alpha (TexCtrl blend alpha select),
                    2 = one, 3 = blend colour
     add select     0 = zero, 1 = arg2, 2 = arg1, 3 = blend colour
     doBlend        result = mod1 * mod2 + add * (1 - mod2)
     otherwise      result = mod1 * mod2 + add (or minus add, 2's complement)
     alpha add      bit 24 adds alpha argument 2

   Mesa's TBC_* values pin down the add select and doBlend: TBC_Add
   (18110C11h) is diffuse + texel, TBC_DecalAlpha (00852A04h) is
   diffuse * (1 - At) + texel * At, and TBC_Blend1 / TBC_BlendInt1 (GL_BLEND
   through the loopback stage) need arg1 select 2 to be the texel.

   followed by the optional -0.5 bias, the left shift (x1/x2/x4) and the
   stage clamp. MeTaL uses a zero blend control on texture unit 1 to
   multiply the first stage's result by the lightmap texel. */
static inline int
comb_alpha_sel(int sel, int ta, const int *cur, const int *diff, uint32_t bc)
{
    switch (sel & 3) {
        case 0:
            return ta;
        case 1:
            return cur[3];
        case 2:
            return (int) (bc >> 24);
        default:
            return diff[3];
    }
}

static inline int
comb_finish(int prod, int add, int do_blend, int m2, int m1, int sub, int bias, int shift, int clamp)
{
    int v;

    if (do_blend)
        v = (m1 * m2 + add * (255 - m2) + 127) / 255;
    else
        v = sub ? (prod - add) : (prod + add);
    if (bias)
        v -= 128;
    v <<= shift;
    (void) clamp; /* framebuffer channels are 8 bits: always saturate */
    return clampi(v, 0, 255);
}

static void
apply_texture(const raster_t *r, const tex_state_t *t, uint32_t texel, const int *diff, int *cur)
{
    uint32_t tbc   = t->tbc;
    uint32_t ctrl  = t->ctrl;
    uint32_t bc    = r->blend_color;
    int      tx[4] = { texel & 0xff, (texel >> 8) & 0xff, (texel >> 16) & 0xff, texel >> 24 };
    int      bcc[4] = { bc & 0xff, (bc >> 8) & 0xff, (bc >> 16) & 0xff, bc >> 24 };
    int      a1[4];
    int      a2[4];
    int      out[4];
    int      shift = (tbc >> 30) & 3;
    int      a1_cur  = ((tbc & 3) == 2) ? !t->stage : !!(tbc & 3);
    int      aa1_cur = (((tbc >> 16) & 3) == 2) ? !t->stage : !!((tbc >> 16) & 3);

    if (shift == 3)
        shift = 2;

    /* Colour arguments. */
    for (int i = 0; i < 3; i++) {
        a1[i] = a1_cur ? cur[i] : tx[i];
        switch ((tbc >> 2) & 7) {
            case 4:
                a2[i] = tx[i];
                break;
            case 3:
                a2[i] = bcc[i];
                break;
            default:
                a2[i] = cur[i];
                break;
        }
    }
    a1[3] = a1_cur ? cur[3] : tx[3];
    switch ((tbc >> 2) & 7) {
        case 4:
            a2[3] = tx[3];
            break;
        case 3:
            a2[3] = bcc[3];
            break;
        default:
            a2[3] = cur[3];
            break;
    }
    if (ctrl & (1 << 24))
        a1[0] = a1[1] = a1[2] = a1[3];
    if (ctrl & (1 << 25))
        a2[0] = a2[1] = a2[2] = a2[3];
    for (int i = 0; i < 3; i++) {
        if (ctrl & (1 << 26))
            a1[i] = 255 - a1[i];
        if (ctrl & (1 << 27))
            a2[i] = 255 - a2[i];
    }

    {
        int blend_a = comb_alpha_sel(ctrl >> 22, tx[3], cur, diff, bc);

        for (int i = 0; i < 3; i++) {
            int m1 = (tbc & (1 << 8)) ? 0 : a1[i];
            int m2;
            int add;

            switch ((tbc >> 9) & 3) {
                case 0:
                    m2 = a2[i];
                    break;
                case 1:
                    m2 = blend_a;
                    break;
                case 2:
                    m2 = 255;
                    break;
                default:
                    m2 = bcc[i];
                    break;
            }
            switch ((tbc >> 11) & 3) {
                case 0:
                    add = 0;
                    break;
                case 1:
                    add = a2[i];
                    break;
                case 2:
                    add = a1[i];
                    break;
                default:
                    add = bcc[i];
                    break;
            }
            out[i] = comb_finish((m1 * m2 + 127) / 255, add, !!(tbc & (1 << 13)), m2, m1, !!(tbc & (1 << 14)),
                                 !!(tbc & (1 << 15)), shift, !!(tbc & (1 << 27)));
        }
    }

    /* Alpha. */
    {
        int aa1 = aa1_cur ? cur[3] : tx[3];
        int aa2;
        int m1;
        int m2;
        int add;

        switch ((tbc >> 18) & 7) {
            case 4:
                aa2 = tx[3];
                break;
            case 3:
                aa2 = bcc[3];
                break;
            default:
                aa2 = cur[3];
                break;
        }
        if (ctrl & (1 << 30))
            aa1 = 255 - aa1;
        if (ctrl & (1u << 31))
            aa2 = 255 - aa2;
        m1 = (tbc & (1 << 21)) ? 0 : aa1;
        switch ((tbc >> 22) & 3) {
            case 0:
                m2 = aa2;
                break;
            case 1:
                m2 = comb_alpha_sel(ctrl >> 28, tx[3], cur, diff, bc);
                break;
            case 2:
                m2 = 255;
                break;
            default:
                m2 = bcc[3];
                break;
        }
        add    = (tbc & (1 << 24)) ? aa2 : 0;
        out[3] = comb_finish((m1 * m2 + 127) / 255, add, !!(tbc & (1 << 25)), m2, m1, !!(tbc & (1 << 26)), 0, 0,
                             !!(tbc & (1 << 28)));
    }

    for (int i = 0; i < 4; i++)
        cur[i] = out[i];
}

/* The combiner fields of a stage, decoded once per state for
   apply_texture_dec(). Selector values: arguments 0 = current, 1 = texel,
   2 = blend colour; blend alpha 0 = texel, 1 = current, 2 = blend colour,
   3 = diffuse. */
static void
comb_decode(const raster_t *r, tex_state_t *t)
{
    uint32_t tbc  = t->tbc;
    uint32_t ctrl = t->ctrl;
    uint32_t bc   = r->blend_color;
    int      sh   = (tbc >> 30) & 3;
    int      a2   = (tbc >> 2) & 7;
    int      aa2  = (tbc >> 18) & 7;

    t->cb.a1_cur   = ((tbc & 3) == 2) ? !t->stage : !!(tbc & 3);
    t->cb.a2_sel   = (a2 == 4) ? 1 : ((a2 == 3) ? 2 : 0);
    t->cb.rep1     = !!(ctrl & (1 << 24));
    t->cb.rep2     = !!(ctrl & (1 << 25));
    t->cb.inv1     = !!(ctrl & (1 << 26));
    t->cb.inv2     = !!(ctrl & (1 << 27));
    t->cb.ba_sel   = (ctrl >> 22) & 3;
    t->cb.m1_zero  = !!(tbc & (1 << 8));
    t->cb.m2_sel   = (tbc >> 9) & 3;
    t->cb.add_sel  = (tbc >> 11) & 3;
    t->cb.blend    = !!(tbc & (1 << 13));
    t->cb.sub      = !!(tbc & (1 << 14));
    t->cb.bias     = !!(tbc & (1 << 15));
    t->cb.shift    = (sh == 3) ? 2 : sh;
    t->cb.aa1_cur  = (((tbc >> 16) & 3) == 2) ? !t->stage : !!((tbc >> 16) & 3);
    t->cb.aa2_sel  = (aa2 == 4) ? 1 : ((aa2 == 3) ? 2 : 0);
    t->cb.ainv1    = !!(ctrl & (1 << 30));
    t->cb.ainv2    = !!(ctrl & (1u << 31));
    t->cb.am1_zero = !!(tbc & (1 << 21));
    t->cb.am2_sel  = (tbc >> 22) & 3;
    t->cb.aba_sel  = (ctrl >> 28) & 3;
    t->cb.aadd     = !!(tbc & (1 << 24));
    t->cb.ablend   = !!(tbc & (1 << 25));
    t->cb.asub     = !!(tbc & (1 << 26));
    t->cb.bcc[0]   = bc & 0xff;
    t->cb.bcc[1]   = (bc >> 8) & 0xff;
    t->cb.bcc[2]   = (bc >> 16) & 0xff;
    t->cb.bcc[3]   = bc >> 24;
}

/* apply_texture() on the decoded fields. */
S3D_INLINE void
apply_texture_dec(const tex_state_t *t, uint32_t texel, const int *diff, int *cur)
{
    const int *bcc   = t->cb.bcc;
    int        tx[4] = { texel & 0xff, (texel >> 8) & 0xff, (texel >> 16) & 0xff, texel >> 24 };
    const int *src[3] = { cur, tx, bcc };
    const int *s1    = t->cb.a1_cur ? cur : tx;
    const int *s2    = src[t->cb.a2_sel];
    int        a1[4];
    int        a2[4];
    int        out[4];
    int        ba;

    for (int i = 0; i < 4; i++) {
        a1[i] = s1[i];
        a2[i] = s2[i];
    }
    if (t->cb.rep1)
        a1[0] = a1[1] = a1[2] = a1[3];
    if (t->cb.rep2)
        a2[0] = a2[1] = a2[2] = a2[3];
    if (t->cb.inv1) {
        for (int i = 0; i < 3; i++)
            a1[i] = 255 - a1[i];
    }
    if (t->cb.inv2) {
        for (int i = 0; i < 3; i++)
            a2[i] = 255 - a2[i];
    }
    switch (t->cb.ba_sel) {
        case 0:
            ba = tx[3];
            break;
        case 1:
            ba = cur[3];
            break;
        case 2:
            ba = bcc[3];
            break;
        default:
            ba = diff[3];
            break;
    }

    for (int i = 0; i < 3; i++) {
        int m1 = t->cb.m1_zero ? 0 : a1[i];
        int m2;
        int add;

        switch (t->cb.m2_sel) {
            case 0:
                m2 = a2[i];
                break;
            case 1:
                m2 = ba;
                break;
            case 2:
                m2 = 255;
                break;
            default:
                m2 = bcc[i];
                break;
        }
        switch (t->cb.add_sel) {
            case 0:
                add = 0;
                break;
            case 1:
                add = a2[i];
                break;
            case 2:
                add = a1[i];
                break;
            default:
                add = bcc[i];
                break;
        }
        out[i] = comb_finish((m1 * m2 + 127) / 255, add, t->cb.blend, m2, m1, t->cb.sub, t->cb.bias, t->cb.shift, 0);
    }

    {
        int aa1 = t->cb.aa1_cur ? cur[3] : tx[3];
        int aa2 = src[t->cb.aa2_sel][3];
        int m1;
        int m2;

        if (t->cb.ainv1)
            aa1 = 255 - aa1;
        if (t->cb.ainv2)
            aa2 = 255 - aa2;
        m1 = t->cb.am1_zero ? 0 : aa1;
        switch (t->cb.am2_sel) {
            case 0:
                m2 = aa2;
                break;
            case 1:
                switch (t->cb.aba_sel) {
                    case 0:
                        m2 = tx[3];
                        break;
                    case 1:
                        m2 = cur[3];
                        break;
                    case 2:
                        m2 = bcc[3];
                        break;
                    default:
                        m2 = diff[3];
                        break;
                }
                break;
            case 2:
                m2 = 255;
                break;
            default:
                m2 = bcc[3];
                break;
        }
        out[3] = comb_finish((m1 * m2 + 127) / 255, t->cb.aadd ? aa2 : 0, t->cb.ablend, m2, m1, t->cb.asub, 0, 0, 0);
    }

    for (int i = 0; i < 4; i++)
        cur[i] = out[i];
}

/* Tiled destination / Z addressing split into a part per line and a part
   per column: (row + col) & mask == (base + savage_tile_offset(x, y, bpb, wtiles)) & mask
   for x, y >= 0. */
static inline uint32_t
surf_row(uint32_t base, int wtiles, int bpb, int y)
{
    uint32_t uy = (uint32_t) y;

    return base + ((uy >> 4) * (uint32_t) wtiles << 11) + (((uy & 15) >> 3) << 10) + ((uy & 7) << ((bpb == 4) ? 4 : 3));
}

static inline uint32_t
surf_col(int bpb, int x)
{
    uint32_t ux = (uint32_t) x;

    if (bpb == 4)
        return ((ux >> 5) << 11) + (((ux & 31) >> 2) << 7) + ((ux & 3) << 2);
    return ((ux >> 6) << 11) + (((ux & 63) >> 2) << 6) + ((ux & 3) << 1);
}

/* Per-line state of the pixel pipeline. */
typedef struct span_t {
    uint32_t drow;   /* destination line address part */
    uint32_t zrow;   /* Z line address part */
    uint32_t dpage;  /* last page marked changed by a colour write, + 1 */
    uint32_t zpage;  /* and by a Z write */
} span_t;

static inline void
mark_page(savage_t *dev, uint32_t a, uint32_t *last)
{
    uint32_t pg = (a >> 12) + 1;

    if (pg != *last) {
        dev->svga.changedvram[pg - 1] = changeframecount;
        *last                         = pg;
    }
}

/* The depth buffer value of depth z. With floatZEn the buffer holds an
   unsigned float (Mesa savagespan.h): 16 bits = 4-bit exponent, 12-bit
   mantissa; 32 bits = 5-bit exponent, 19-bit mantissa; exponent e covers
   [2^(e - zExpOffset), 2^(e + 1 - zExpOffset)). Mesa sends Z in [0, 1] with
   offsets 16 / 32; Unreal Tournament's MeTaL renderer sends no Z at all,
   offset 0, so the eye-space W (1..65536 world units) is the depth. */
S3D_INLINE uint32_t
depth_code(const raster_t *r, float z)
{
    if (r->z_float) {
        uint32_t b;
        int      e;

        memcpy(&b, &z, 4);
        if ((int32_t) b <= 0)
            return 0;
        e = (int) (b >> 23) - 127 + r->z_exp_off;
        if (e < 0)
            return 0;
        if (r->z_32)
            return (e > 31) ? 0xffffff : (((uint32_t) e << 19) | ((b >> 4) & 0x7ffff));
        return (e > 15) ? 0xffff : (((uint32_t) e << 12) | ((b >> 11) & 0xfff));
    }
    if (r->z_32)
        return (uint32_t) (clampf(z, 0.0f, 1.0f) * 16777215.0f);
    return (uint32_t) (clampf(z, 0.0f, 1.0f) * 65535.0f);
}

/* Stencil and depth test of one pixel, with the buffer update. Returns
   whether the pixel passes. The 32-bit depth buffer holds 24 bits of Z and,
   in bits 31:24, the 8-bit stencil (Mesa: zDepthSelect "24-bit depth buffer
   with 8 bits for stencil"). */
S3D_INLINE int
px_depth(const raster_t *r, span_t *sp, int x, float z)
{
    savage_t *dev  = r->dev;
    uint8_t  *vram = dev->svga.vram;
    uint32_t  za   = (sp->zrow + surf_col(r->z_32 ? 4 : 2, x)) & dev->vram_mask;
    uint32_t  old  = r->z_32 ? *(uint32_t *) &vram[za & ~3] : *(uint16_t *) &vram[za & ~1];
    uint32_t  nv   = old;
    int       st   = r->st_en && r->z_32;
    int       sop  = -1;
    int       pass = 1;

    if (st) {
        uint32_t sv = old >> 24;

        if (!cmp_pass(r->st_func, (uint32_t) (r->st_ref & r->st_rmask), sv & r->st_rmask)) {
            sop  = r->st_fail;
            pass = 0;
        }
    }
    if (pass && r->z_en) {
        uint32_t zn;
        uint32_t zo;

        zn = depth_code(r, z);
        zo = r->z_32 ? (old & 0xffffff) : old;
        if (!cmp_pass(r->zfunc, zn, zo)) {
            sop  = r->st_zfail;
            pass = 0;
        } else if (r->z_write)
            nv = r->z_32 ? ((nv & 0xff000000) | zn) : zn;
    }
    if (st) {
        uint32_t sv = old >> 24;
        uint32_t sn = sv;

        if (pass)
            sop = r->st_zpass;
        switch (sop) {
            case 1:
                sn = 0;
                break;
            case 2:
                sn = r->st_ref;
                break;
            case 3:
                sn = (sv < 255) ? sv + 1 : 255;
                break;
            case 4:
                sn = sv ? sv - 1 : 0;
                break;
            case 5:
                sn = ~sv;
                break;
            case 6:
                sn = sv + 1;
                break;
            case 7:
                sn = sv - 1;
                break;
            default:
                break;
        }
        sn = ((sn & r->st_wmask) | (sv & ~r->st_wmask)) & 0xff;
        nv = (nv & 0xffffff) | (sn << 24);
    }
    if (nv != old) {
        if (r->z_32)
            *(uint32_t *) &vram[za & ~3] = nv;
        else
            *(uint16_t *) &vram[za & ~1] = nv;
        mark_page(dev, za, &sp->zpage);
    }
    return pass;
}

/* Blend modes with a shortcut (src | dst << 3, no subtraction). */
enum {
    BL_NONE      = 1 | (0 << 3),  /* ONE, ZERO: no blending */
    BL_ALPHA     = 4 | (5 << 3),  /* SRC_ALPHA, INV_SRC_ALPHA */
    BL_ADD       = 1 | (1 << 3),  /* ONE, ONE */
    BL_MOD_DST   = 2 | (0 << 3),  /* DST_COLOR, ZERO */
    BL_MOD_SRC   = 0 | (2 << 3)   /* ZERO, SRC_COLOR */
};

/* Colour stage of one pixel that passed every test: specular, fog,
   blending, dithering and the write. */
S3D_INLINE void
px_color(const raster_t *r, span_t *sp, int x, int y, int *c, const int *spec, int fog)
{
    savage_t *dev  = r->dev;
    uint8_t  *vram = dev->svga.vram;
    uint32_t  da;
    uint32_t  out;

    if (r->spec) {
        for (int i = 0; i < 3; i++)
            c[i] = clampi(c[i] + spec[i], 0, 255);
    }
    if (r->fog_en) {
        for (int i = 0; i < 3; i++)
            c[i] = div255(c[i] * fog + (int) ((r->fog_color >> (i * 8)) & 0xff) * (255 - fog));
    }

    da = (sp->drow + surf_col(r->dst_32 ? 4 : 2, x)) & dev->vram_mask;
    if ((r->src_mode != 1) || (r->dst_mode != 0)) {
        uint32_t dst;
        int      d[4];
        int      s[4];
        int      mode = r->sub ? -1 : (r->src_mode | (r->dst_mode << 3));

        if (r->dst_32) {
            dst  = *(uint32_t *) &vram[da & ~3];
            d[0] = dst & 0xff;
            d[1] = (dst >> 8) & 0xff;
            d[2] = (dst >> 16) & 0xff;
            d[3] = dst >> 24;
        } else {
            dst  = *(uint16_t *) &vram[da & ~1];
            d[0] = ((dst & 0x1f) << 3) | ((dst & 0x1f) >> 2);
            d[1] = (((dst >> 5) & 0x3f) << 2) | (((dst >> 5) & 0x3f) >> 4);
            d[2] = (((dst >> 11) & 0x1f) << 3) | (((dst >> 11) & 0x1f) >> 2);
            d[3] = 255;
        }
        for (int i = 0; i < 4; i++)
            s[i] = c[i];
        switch (mode) {
            case BL_ALPHA: {
                int a  = s[3];
                int ia = 255 - a;

                /* Channels are 0..255: the sums stay in div255()'s range. */
                for (int i = 0; i < 4; i++)
                    c[i] = div255(s[i] * a + d[i] * ia);
                break;
            }
            case BL_ADD:
                for (int i = 0; i < 4; i++)
                    c[i] = (s[i] + d[i] > 255) ? 255 : (s[i] + d[i]);
                break;
            case BL_MOD_DST:
            case BL_MOD_SRC:
                for (int i = 0; i < 4; i++)
                    c[i] = div255(s[i] * d[i]);
                break;
            default:
                for (int i = 0; i < 4; i++) {
                    int sf = blend_factor(r->src_mode, 1, s, d, i);
                    int df = blend_factor(r->dst_mode, 0, s, d, i);
                    int v;

                    if (r->sub)
                        v = (d[i] * df - s[i] * sf) / 255;
                    else
                        v = (s[i] * sf + d[i] * df) / 255;
                    c[i] = clampi(v, 0, 255);
                }
                break;
        }
    }

    if (r->dst_32) {
        out = c[0] | (c[1] << 8) | (c[2] << 16) | ((uint32_t) c[3] << 24);
        *(uint32_t *) &vram[da & ~3] = out;
    } else {
        if (r->dither) {
            /* 4x4 ordered dither ahead of the 565 truncation. */
            static const uint8_t bayer[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
            int                  b = bayer[y & 3][x & 3];

            c[0] = clampi(c[0] + (b >> 1), 0, 255);
            c[1] = clampi(c[1] + (b >> 2), 0, 255);
            c[2] = clampi(c[2] + (b >> 1), 0, 255);
        }
        out = (c[0] >> 3) | ((c[1] >> 2) << 5) | ((c[2] >> 3) << 11);
        *(uint16_t *) &vram[da & ~1] = out;
    }
    mark_page(dev, da, &sp->dpage);
}

/* ------------------------------------------------------------------ */
/* Triangle setup and scan conversion                                  */
/* ------------------------------------------------------------------ */

/* comb_classify() runs the full combiner a dozen times; its result only
   depends on the stage's TexBlendCtrl and TexCtrl and on the blend color,
   which games switch between a handful of values. */
#define COMB_CACHE_SIZE 64

typedef struct comb_cache_t {
    uint32_t tbc[COMB_CACHE_SIZE];
    uint32_t ctrl[COMB_CACHE_SIZE];
    uint32_t bc[COMB_CACHE_SIZE];
    uint8_t  fast[COMB_CACHE_SIZE]; /* fast_c | (fast_a << 4) */
    uint8_t  valid[COMB_CACHE_SIZE];
} comb_cache_t;

static void
comb_classify_cached(raster_t *r, tex_state_t *t, comb_cache_t *cc)
{
    uint32_t h = t->tbc ^ (t->ctrl * 0x9e3779b1u) ^ (r->blend_color * 0x85ebca6bu);
    int      e = (h ^ (h >> 16) ^ (h >> 8)) & (COMB_CACHE_SIZE - 1);

    if (cc && (cc->valid[e] == 1 + t->stage) && (cc->tbc[e] == t->tbc) && (cc->ctrl[e] == t->ctrl) && (cc->bc[e] == r->blend_color)) {
        t->fast_c = cc->fast[e] & 0x0f;
        t->fast_a = cc->fast[e] >> 4;
        return;
    }
    comb_classify(r, t);
    if (cc) {
        cc->tbc[e]   = t->tbc;
        cc->ctrl[e]  = t->ctrl;
        cc->bc[e]    = r->blend_color;
        cc->fast[e]  = (uint8_t) (t->fast_c | (t->fast_a << 4));
        cc->valid[e] = (uint8_t) (1 + t->stage); /* arg1 select 2 depends on the stage */
    }
}

/* Whether [a0, a1) and [b0, b1), as video memory addresses (wrapping at
   the end of it), can share a byte. Ranges as large as video memory meet
   everything. */
static int
ranges_meet(uint32_t a0, uint32_t a1, uint32_t b0, uint32_t b1, uint32_t mask)
{
    uint32_t la = a1 - a0;
    uint32_t lb = b1 - b0;

    if ((la > mask) || (lb > mask))
        return 1;
    a0 &= mask;
    b0 &= mask;
    /* Distance from a0 up to b0 and from b0 up to a0, modulo the size. */
    return (((b0 - a0) & mask) < la) || (((a0 - b0) & mask) < lb);
}

static void
raster_setup(raster_t *r, savage_t *dev, comb_cache_t *cc)
{
    uint32_t dlc  = dev->s3d.regs[R_DRAWLOCALCTRL];
    uint32_t zc   = dev->s3d.regs[R_ZBUFCTRL];
    uint32_t zo   = dev->s3d.regs[R_ZBUFOFF];
    uint32_t dc   = dev->s3d.regs[R_DESTCTRL];
    uint32_t c0   = dev->s3d.regs[R_DRAWCTRL0];
    uint32_t c1   = dev->s3d.regs[R_DRAWCTRL1];
    uint32_t fogc = dev->s3d.regs[R_FOGCTRL];

    r->dev        = dev;
    r->dst_32     = !!(dc & 0x80000000);
    r->dst_off    = ((dc >> 8) & 0x3fff) << 11;
    r->dst_wtiles = dc & 0x7f;
    r->z_off      = (zo & 0x3fff) << 11;
    r->z_wtiles   = (zo >> 25) & 0x3f;
    r->z_32       = !!(zo & 0x80000000);
    r->zfunc      = zc & 7;
    r->z_en       = !!(zc & 0x20);
    r->z_write    = r->z_en && !!(dlc & (1 << 27));
    r->draw_en    = !!(dlc & (1 << 26));
    r->dst_mode   = dlc & 7;
    r->sub        = !!(dlc & 8);
    r->src_mode   = (dlc >> 4) & 7;
    r->flat       = !!(dlc & (1 << 28));
    r->spec       = !!(dlc & (1 << 29));
    r->sc_x0      = c0 & 0x7ff;
    r->sc_y0      = (c0 >> 12) & 0xfff;
    r->a_ref      = (c0 >> 24) & 0xff;
    r->sc_x1      = c1 & 0x7ff;
    r->sc_y1      = (c1 >> 12) & 0xfff;
    r->nonnorm    = !!(c1 & (1 << 25));
    r->cull       = (c1 >> 26) & 3;
    r->afunc      = (c1 >> 28) & 7;
    r->a_test     = !!(c1 & 0x80000000);
    r->fog_en     = !!(fogc & (1 << 28));
    r->fog_vertex = !!(fogc & (1 << 29));
    r->fog_color  = fogc & 0xffffff;
    r->blend_color = dev->s3d.regs[R_TEXBLENDCOLOR];
    /* ZBufCtrl bit 31 (Rev. B) is the Z/W buffer select, 1 = Z: depth is
       the vertex Z then. Mesa always sets it and sends Z, as does S3's
       Windows 2000 Direct3D driver (80000023h). With the vertices' Z
       skipped (Unreal Tournament's MeTaL renderer, bit 31 clear) the
       depth is W, see z_from_w. */
    r->z_float    = !!(zc & 0x40000000);
    r->z_exp_off  = (int8_t) ((zc >> 7) & 0xff); /* two's complement */
    r->z_from_w   = !!(dev->s3d.prim_skip & 0x01);
    r->dither     = !!(c1 & (1 << 24));
    {
        uint32_t sc = dev->s3d.regs[R_STENCILCTRL];

        r->st_en    = !!(sc & 8);
        r->st_func  = sc & 7;
        r->st_rmask = (sc >> 4) & 0xff;
        r->st_wmask = (sc >> 12) & 0xff;
        r->st_fail  = (sc >> 20) & 7;
        r->st_zfail = (sc >> 23) & 7;
        r->st_zpass = (sc >> 26) & 7;
        r->st_ref   = (zc >> 16) & 0xff;
    }

    /* Drivers that leave the scissor at zero mean "no scissor". */
    if (!r->sc_x1 && !r->sc_y1) {
        r->sc_x1 = 2047;
        r->sc_y1 = 4095;
    }
    if (!r->dst_wtiles)
        r->dst_wtiles = (dev->svga.hdisp + (r->dst_32 ? 31 : 63)) / (r->dst_32 ? 32 : 64);
    if (!r->z_wtiles)
        r->z_wtiles = r->dst_wtiles;

    tex_setup(r, 0);
    tex_setup(r, 1);
    for (int n = 0; n < 2; n++) {
        if (r->tex[n].enabled) {
            comb_classify_cached(r, &r->tex[n], cc);
            comb_decode(r, &r->tex[n]);
        }
    }
    if (r->tex[0].enabled && fmt_is_pal(r->tex[0].fmt))
        pal_setup(r, &r->tex[0]);
    else if (r->tex[1].enabled && fmt_is_pal(r->tex[1].fmt))
        pal_setup(r, &r->tex[1]);

    r->fp_n = 0;
    {
        uint32_t rows = ((uint32_t) r->sc_y1 >> 4) + 2;

        r->fp_lo[r->fp_n] = r->dst_off;
        r->fp_hi[r->fp_n] = r->dst_off + ((rows * r->dst_wtiles) << 11);
        r->fp_n++;
        if (r->z_en || r->st_en) {
            r->fp_lo[r->fp_n] = r->z_off;
            r->fp_hi[r->fp_n] = r->z_off + ((rows * r->z_wtiles) << 11);
            r->fp_n++;
        }
    }

    /* Whether decoded texels can go stale from one triangle to the next
       with this state: a texture in system memory, or one within reach of
       the destination or the Z buffer (the rows up to the scissor). */
    r->tex_volatile = 0;
    r->tex_rtt      = 0;
    for (int n = 0; n < 2; n++) {
        const tex_state_t *t = &r->tex[n];
        uint32_t           rows;

        if (!t->enabled)
            continue;
        if (t->in_sys) {
            r->tex_volatile = 1;
            continue;
        }
        rows = ((uint32_t) r->sc_y1 >> 4) + 1;
        if (ranges_meet(t->range_lo, t->range_hi, r->dst_off, r->dst_off + ((rows * r->dst_wtiles) << 11), dev->vram_mask) ||
            ((r->z_en || r->st_en) &&
             ranges_meet(t->range_lo, t->range_hi, r->z_off, r->z_off + ((rows * r->z_wtiles) << 11), dev->vram_mask))) {
            r->tex_volatile = 1;
            r->tex_rtt      = 1;
            break;
        }
    }
}

/* Fast log2 for the mip level: exponent plus a linear mantissa term
   (within 0.09 of log2f, monotonic). */
static inline float
fast_log2(float v)
{
    union {
        float    f;
        uint32_t u;
    } c;

    /* (exponent - 127) + mantissa / 2^23 is the bit pattern minus 127 << 23,
       over 2^23: one integer conversion, rounded like the sum (positive v). */
    c.f = v;
    return (float) ((int32_t) c.u - (127 << 23)) * (1.0f / 8388608.0f);
}

/* Mip level from the larger screen-space footprint of a pixel. The texture
   coordinates are U/W' and V/W' with U, V and W' (= rhw) affine in screen
   space, so du/dx = (dU/dx - u dW'/dx) / W'. */
S3D_INLINE float
pixel_lod(const raster_t *r, const tex_state_t *t, const float *pu, const float *pv, const float *pw,
          float u, float v, float inv)
{
    float tw  = r->nonnorm ? 1.0f : t->scale_u;
    float th  = r->nonnorm ? 1.0f : t->scale_v;
    float ux  = (pu[1] - u * pw[1]) * inv * tw;
    float vx  = (pv[1] - v * pw[1]) * inv * th;
    float uy  = (pu[2] - u * pw[2]) * inv * tw;
    float vy  = (pv[2] - v * pw[2]) * inv * th;
    float dx  = ux * ux + vx * vx;
    float dy  = uy * uy + vy * vy;
    float rho = (dx > dy) ? dx : dy;

    return ((rho > 0.0f) ? 0.5f * fast_log2(rho) : 0.0f) + t->lod_bias;
}

/* ------------------------------------------------------------------ */
/* Render thread                                                       */
/* ------------------------------------------------------------------ */

/* Triangles are rasterized on a separate thread, as on the ViRGE: the CPU
   thread decodes the BCI, snapshots the decoded 3D state into one of a few
   slots (only after register writes) and queues the triangle. Anything else
   that reads or writes video memory or reports engine status (2D commands,
   page flips, event tags, the legacy engine, the linear aperture) first
   waits for the queue to drain, so the guest sees the usual in-order
   engine. */
#define RQ_SIZE  4096
#define R_SLOTS  256

#define R_MAX_THREADS 4

/* Memory a triangle writes (destination or Z): band layout (offset, tiles
   per row) and byte range. */
typedef struct wregion_t {
    uint32_t off;
    int      wt;
    uint32_t lo, hi;
} wregion_t;

typedef struct tri_job_t {
    int      slot;    /* state slot, -1 for a 3D event tag, -2 for a 2D one, -3 a 2D operation */
    int      barrier; /* wait for the earlier triangles in every band */
    int      serial;  /* drawn whole by thread 0, the others wait */
    uint32_t gen;     /* texel cache generation, or the event tag */
    float    v[3][V_N];
} tri_job_t;

struct render_ctx_t;

/* A render thread. Every thread goes through every triangle but draws
   only its own rows of tiles: 16-line bands b with b % threads == tid, so
   no two threads write the same destination or Z tile. */
typedef struct render_worker_t {
    struct render_ctx_t *c;
    int                  tid;
    ATOMIC_INT           head; /* jobs this thread is done with */
    ATOMIC_INT           sleeping;
    ATOMIC_INT           blocked; /* waiting for the others (barrier) */
    thread_t            *thread;
    event_t             *wake;
    tex_cache_t         *tc;
    char                 pad[64];
} render_worker_t;

typedef struct render_ctx_t {
    raster_t   slot[R_SLOTS];
    uint32_t   slot_job[R_SLOTS]; /* last queued job using the slot */
    int        slot_used[R_SLOTS];
    int        cur;
    tri_job_t *q;
    savage_rq_t rq;  /* jobs finished by every thread (head) and queued (tail), monotonic */
    ATOMIC_INT run;
    ATOMIC_INT waiting;     /* the CPU thread waits for a particular job */
    ATOMIC_INT wait_target; /* for head to reach this */
    savage_t  *dev;
    event_t   *idle;
    mutex_t   *mutex;       /* advancing rq.head */
    int        threaded;
    int        n;           /* render threads */
    render_worker_t w[R_MAX_THREADS];
    comb_cache_t comb;
    /* Texel cache generations, from the CPU thread's view: the one of the
       last queued triangle and the state slot set up since. */
    uint32_t     gen;
    int          gen_slot;
    int          slot_new;
    /* What the triangles queued since the last barrier write (CPU thread):
       their regions and band layouts. */
    int          nws;
    wregion_t    ws[8];
    /* And the textures they read. */
    int          nrs;
    uint32_t     rs_lo[8], rs_hi[8];
    int          pub_head[R_MAX_THREADS]; /* each render thread's head as last published */
    /* A 2D operation queued as a marker (slot -3): the render threads stop
       there until the CPU thread has run it. */
    ATOMIC_INT   mk_done;                /* markers run, monotonic */
    int          mk_seq;                 /* markers queued */
    int          mk_job[SAVAGE_DEF_MAX]; /* their jobs, by sequence number */
    /* Video memory the queued triangles may read (textures) or write
       (destination, Z), from the CPU thread's view: CPU accesses through
       the apertures only wait for the queue when they touch it. Reset
       whenever the queue is seen empty. */
    int          fp_all;  /* too many ranges: assume everything */
    int          fp_slot; /* state slot whose ranges were added last */
    int          fp_nw, fp_nr;
    uint32_t     fpw_lo[16], fpw_hi[16];
    uint32_t     fpr_lo[16], fpr_hi[16];
} render_ctx_t;

static void wait_job(render_ctx_t *c, int job);
static void fp_add(struct render_ctx_t *c, int wr, uint32_t lo, uint32_t hi);
static void draw_triangle_exec(const raster_t *r, tex_cache_t *tc, int tid, int nthr, const float *v0, const float *v1,
                               const float *v2);

static void
wake_workers(render_ctx_t *c)
{
    for (int i = 0; i < c->n; i++) {
        if (c->w[i].sleeping || c->w[i].blocked)
            thread_set_event(c->w[i].wake);
    }
}

/* A thread finished job h: move rq.head to the job every thread is done
   with, applying the event tags it passes, in order. */
static void
publish(render_ctx_t *c, render_worker_t *w, int h)
{
    int old;
    int m;

    w->head = h + 1;
    c->pub_head[w->tid] = h + 1;
    if (c->n > 1)
        thread_wait_mutex(c->mutex);
    m = w->head;
    for (int i = 0; i < c->n; i++) {
        if ((int) (c->w[i].head - m) < 0)
            m = c->w[i].head;
    }
    old = c->rq.head;
    if ((int) (m - old) > 0) {
        for (int k = old; k != m; k++) {
            const tri_job_t *j = &c->q[k & (RQ_SIZE - 1)];

            if (j->slot == -1)
                c->dev->eng.event_tag = j->gen;
            else if (j->slot == -2)
                c->dev->eng.event_tag2d = j->gen;
        }
        c->rq.head = m;
    }
    if (c->n > 1)
        thread_release_mutex(c->mutex);
    if ((int) (m - old) > 0) {
        if (c->waiting && (((int) (m - c->wait_target) >= 0) ||
                           ((c->mk_seq != c->mk_done) && (m == c->mk_job[c->mk_done % SAVAGE_DEF_MAX]))))
            thread_set_event(c->idle);
        if (c->n > 1) {
            for (int i = 0; i < c->n; i++) {
                if (c->w[i].blocked)
                    thread_set_event(c->w[i].wake);
            }
        }
    }
}

/* Whether a render thread other than tid waits at a barrier. */
static inline int
any_blocked(render_ctx_t *c, int tid)
{
    for (int i = 0; i < c->n; i++) {
        if ((i != tid) && c->w[i].blocked)
            return 1;
    }
    return 0;
}

static void
render_thread(void *priv)
{
    render_worker_t *w = (render_worker_t *) priv;
    render_ctx_t    *c = w->c;

    while (c->run) {
        int h = w->head;

        if (h == c->rq.tail) {
            if (h != c->pub_head[w->tid])
                publish(c, w, h - 1);
            w->sleeping = 1;
            if ((w->head == c->rq.tail) && c->run)
                thread_wait_event(w->wake, 2);
            w->sleeping = 0;
            thread_reset_event(w->wake);
            continue;
        }
        {
            tri_job_t *j = &c->q[h & (RQ_SIZE - 1)];

            if (j->slot == -3) {
                /* A 2D operation: everything before it must be drawn, and
                   nothing after it until the CPU thread has run it. */
                if (h != c->pub_head[w->tid])
                    publish(c, w, h - 1);
                w->blocked = 1;
                while (((int) (c->mk_done - (int) j->gen) < 0) && c->run) {
                    thread_wait_event(w->wake, 1);
                    thread_reset_event(w->wake);
                }
                w->blocked = 0;
            } else if ((j->slot >= 0) && j->serial && (c->n > 1)) {
                /* Rows of different bands share memory: thread 0 draws the
                   whole triangle once everything before it is drawn, the
                   others wait for it. */
                if (w->tid) {
                    publish(c, w, h);
                    w->blocked = 1;
                    while (((int) (c->rq.head - (h + 1)) < 0) && c->run) {
                        thread_wait_event(w->wake, 1);
                        thread_reset_event(w->wake);
                    }
                    w->blocked = 0;
                    continue;
                }
                if (w->head != c->pub_head[w->tid])
                    publish(c, w, h - 1);
                w->blocked = 1;
                while (((int) (c->rq.head - h) < 0) && c->run) {
                    thread_wait_event(w->wake, 1);
                    thread_reset_event(w->wake);
                }
                w->blocked = 0;
                w->tc->gen = j->gen;
                draw_triangle_exec(&c->slot[j->slot], w->tc, 0, 1, j->v[0], j->v[1], j->v[2]);
            } else if (j->slot >= 0) {
                /* Memory earlier triangles may still be writing in other
                   bands: those triangles must be done first. */
                if (j->barrier && (c->n > 1)) {
                    if (w->head != c->pub_head[w->tid])
                        publish(c, w, h - 1);
                    w->blocked = 1;
                    while (((int) (c->rq.head - h) < 0) && c->run) {
                        thread_wait_event(w->wake, 1);
                        thread_reset_event(w->wake);
                    }
                    w->blocked = 0;
                }
                w->tc->gen = j->gen;
                draw_triangle_exec(&c->slot[j->slot], w->tc, w->tid, c->n, j->v[0], j->v[1], j->v[2]);
            }
            /* Publishing takes the mutex: with several threads and small
               triangles, doing it after every job is most of the cost.
               Only make progress visible where someone needs it: event
               tags, the CPU thread or another render thread waiting, the
               queue running dry, and every 32 jobs. */
            if ((j->slot < 0) || (c->n <= 1) || c->waiting || (((h + 1) & 31) == 0) || ((h + 1) == c->rq.tail) ||
                any_blocked(c, w->tid))
                publish(c, w, h);
            else
                w->head = h + 1;
        }
    }
    thread_set_event(c->idle);
}

/* UPDATE_EVENT_TAG for the 3D tag: queued behind the triangles before it,
   so the tag reads back once they are drawn, without the CPU waiting.
   Returns 0 when there is no render thread to queue it on. */
int
s3_savage_3d_queue_tag(savage_t *dev, uint32_t tag, int is_2d)
{
    render_ctx_t *c = (render_ctx_t *) dev->s3d.raster;
    tri_job_t    *j;
    int           t;

    if (!c || !c->threaded)
        return 0;
    if ((c->rq.tail - c->rq.head) >= RQ_SIZE)
        wait_job(c, c->rq.tail - RQ_SIZE + 64);
    t       = c->rq.tail;
    j       = &c->q[t & (RQ_SIZE - 1)];
    j->slot    = is_2d ? -2 : -1;
    j->barrier = 0;
    j->serial  = 0;
    j->gen     = tag;
    c->rq.tail = t + 1;
    wake_workers(c);
    return 1;
}

/* Queue a 2D operation the CPU thread runs once every triangle before it
   is drawn (s3_savage_3d_marker_ready()), with the triangles after it
   waiting for it. Returns 0 when there is no render thread or
   SAVAGE_DEF_MAX are pending already. */
int
s3_savage_3d_queue_marker(savage_t *dev, const uint32_t *lo, const uint32_t *hi, const int *wr, int n)
{
    render_ctx_t *c = (render_ctx_t *) dev->s3d.raster;
    tri_job_t    *j;
    int           t;

    if (!c || !c->threaded || ((c->mk_seq - c->mk_done) >= SAVAGE_DEF_MAX))
        return 0;
    if ((c->rq.tail - c->rq.head) >= RQ_SIZE)
        wait_job(c, c->rq.tail - RQ_SIZE + 64);
    t          = c->rq.tail;
    j          = &c->q[t & (RQ_SIZE - 1)];
    j->slot    = -3;
    j->barrier = 0;
    j->serial  = 0;
    j->gen     = (uint32_t) (c->mk_seq + 1); /* runs once mk_done reaches it */
    c->mk_job[c->mk_seq % SAVAGE_DEF_MAX] = t;
    /* The CPU must not touch what it reads or writes until it ran. */
    if (c->rq.head == c->rq.tail) {
        c->fp_all  = 0;
        c->fp_nw   = 0;
        c->fp_nr   = 0;
        c->fp_slot = -1;
    }
    for (int i = 0; i < n; i++)
        fp_add(c, wr[i], lo[i], hi[i]);
    c->slot_new   = 1; /* it may write textures: drop decoded texels */
    c->mk_seq++;
    c->rq.tail = t + 1;
    wake_workers(c);
    return 1;
}

int
s3_savage_3d_marker_ready(savage_t *dev)
{
    render_ctx_t *c = (render_ctx_t *) dev->s3d.raster;

    return c && (c->mk_seq != c->mk_done) && (c->rq.head == c->mk_job[c->mk_done % SAVAGE_DEF_MAX]);
}

void
s3_savage_3d_marker_done(savage_t *dev)
{
    render_ctx_t *c = (render_ctx_t *) dev->s3d.raster;

    c->mk_done++;
    for (int i = 0; i < c->n; i++)
        thread_set_event(c->w[i].wake);
}

int
s3_savage_3d_busy(savage_t *dev)
{
    render_ctx_t *c = (render_ctx_t *) dev->s3d.raster;

    return c && c->threaded && (c->rq.head != c->rq.tail);
}

void
s3_savage_3d_wait_idle(savage_t *dev)
{
    render_ctx_t *c = (render_ctx_t *) dev->s3d.raster;

    if (!c || !c->threaded)
        return;
    if (c->rq.head == c->rq.tail)
        return;
    c->wait_target = c->rq.tail;
    c->waiting     = 1;
    while (c->rq.head != c->rq.tail) {
        s3_savage_engine_run_deferred(dev);
        thread_reset_event(c->idle);
        if (c->rq.head == c->rq.tail)
            break;
        wake_workers(c);
        thread_wait_event(c->idle, 1);
    }
    c->waiting = 0;
}

/* Wait until queued job number job has been drawn (not for the whole
   queue to drain). */
static void
wait_job(render_ctx_t *c, int job)
{
    if (!c->threaded)
        return;
    c->wait_target = job + 1;
    c->waiting     = 1;
    while ((int) (c->rq.head - job) <= 0) {
        s3_savage_engine_run_deferred(c->dev);
        thread_reset_event(c->idle);
        if ((int) (c->rq.head - job) > 0)
            break;
        wake_workers(c);
        thread_wait_event(c->idle, 1);
    }
    c->waiting = 0;
}

/* Current state slot, decoding the registers into a free slot after they
   changed. A slot is reused once the last triangle queued with it has been
   drawn. */
static int
raster_get(savage_t *dev)
{
    render_ctx_t *c = (render_ctx_t *) dev->s3d.raster;

    if (!dev->s3d.raster_valid || (c->slot[c->cur].hdisp != dev->svga.hdisp)) {
        int n = (c->cur + 1) % R_SLOTS;

        if (c->slot_used[n] && ((int) (c->rq.head - (int) c->slot_job[n]) <= 0))
            wait_job(c, (int) c->slot_job[n]);
        raster_setup(&c->slot[n], dev, &c->comb);
        if (c->fp_slot == n)
            c->fp_slot = -1;
        c->slot[n].hdisp      = dev->svga.hdisp;
        c->slot_used[n]       = 0;
        c->cur                = n;
        c->slot_new           = 1;
        dev->s3d.raster_valid = 1;
    }
    return c->cur;
}

/* Ordering between the render threads for a triangle with state r and
   bounding box right edge x1 and lines [y0, y1). A thread may run ahead of the others
   by many triangles, each drawing its own bands; that is only invisible
   when, since the last barrier, no triangle writes memory this one reads
   as a texture, and all writes to shared memory use the same band layout.
   Otherwise this triangle waits for everything before it (barrier). A
   triangle whose own rows of different bands can share memory (Z and
   destination overlapping in another layout, columns past the surface's
   width running into the next row of tiles, a region larger than video
   memory, a texture where it draws) is drawn by one thread (serial). */
static void
hazards(render_ctx_t *c, const raster_t *r, int x1, int y0, int y1, int *barrier, int *serial)
{
    uint32_t  mask = c->dev->vram_mask;
    int       b    = 0;
    int       ser  = 0;
    wregion_t wr[2];
    int       nwr = 0;

    *serial = 0;
    if (c->n <= 1) {
        *barrier = 0;
        return;
    }

    /* What this triangle writes, as rows of tiles. */
    for (int k = 0; k < 2; k++) {
        uint32_t off;
        int      wt;
        int      tws;
        uint32_t reach;

        if (k == 0) {
            off = r->dst_off;
            wt  = r->dst_wtiles;
            tws = r->dst_32 ? 5 : 6;
        } else {
            if (!r->z_en && !r->st_en)
                break;
            off = r->z_off;
            wt  = r->z_wtiles;
            tws = r->z_32 ? 5 : 6;
        }
        reach = ((uint32_t) (x1 - 1) >> tws) + 1;
        if (reach > (uint32_t) wt)
            ser = 1;
        else
            reach = wt;
        wr[nwr].off = off;
        wr[nwr].wt  = wt;
        wr[nwr].lo  = off + (((uint32_t) y0 >> 4) * wt << 11);
        wr[nwr].hi  = off + (((((uint32_t) (y1 - 1) >> 4)) * wt + reach) << 11);
        if ((wr[nwr].hi - wr[nwr].lo) > mask)
            ser = 1;
        nwr++;
    }
    if ((nwr == 2) && ((wr[0].off != wr[1].off) || (wr[0].wt != wr[1].wt)) &&
        ranges_meet(wr[0].lo, wr[0].hi, wr[1].lo, wr[1].hi, mask))
        ser = 1;
    for (int n = 0; n < 2; n++) {
        if (!r->tex[n].enabled || r->tex[n].in_sys)
            continue;
        for (int k = 0; k < nwr; k++) {
            if (ranges_meet(r->tex[n].range_lo, r->tex[n].range_hi, wr[k].lo, wr[k].hi, mask))
                ser = 1;
        }
        for (int i = 0; i < c->nws; i++) {
            if (ranges_meet(r->tex[n].range_lo, r->tex[n].range_hi, c->ws[i].lo, c->ws[i].hi, mask))
                b = 1;
        }
    }
    for (int k = 0; k < nwr; k++) {
        for (int i = 0; i < c->nws; i++) {
            if (((wr[k].off != c->ws[i].off) || (wr[k].wt != c->ws[i].wt)) &&
                ranges_meet(wr[k].lo, wr[k].hi, c->ws[i].lo, c->ws[i].hi, mask))
                b = 1;
        }
        /* Memory earlier triangles may still be reading as a texture. */
        for (int i = 0; i < c->nrs; i++) {
            if (ranges_meet(wr[k].lo, wr[k].hi, c->rs_lo[i], c->rs_hi[i], mask))
                b = 1;
        }
    }
    if (ser)
        b = 1;
    if (b) {
        c->nws = 0;
        c->nrs = 0;
    }

    /* Record the textures this triangle reads. */
    for (int n = 0; n < 2; n++) {
        int dup = 0;

        if (!r->tex[n].enabled || r->tex[n].in_sys)
            continue;
        for (int i = 0; i < c->nrs; i++) {
            if ((c->rs_lo[i] == r->tex[n].range_lo) && (c->rs_hi[i] == r->tex[n].range_hi))
                dup = 1;
        }
        if (dup)
            continue;
        if (c->nrs == 8) {
            /* Too many to track one by one: grow the nearest range to
               cover this texture too (a superset only adds barriers that
               are not needed, and games keep textures away from where
               they draw). Each surface with a lightmap brings a texture of
               its own, so ordering everything here instead would make
               every few surfaces wait for all the threads. */
            uint32_t lo   = r->tex[n].range_lo;
            uint32_t hi   = r->tex[n].range_hi;
            int      best = 0;
            uint32_t bgap = 0xffffffff;

            for (int i = 0; i < c->nrs; i++) {
                uint32_t gap = (lo > c->rs_hi[i]) ? (lo - c->rs_hi[i]) : ((c->rs_lo[i] > hi) ? (c->rs_lo[i] - hi) : 0);

                if (gap < bgap) {
                    bgap = gap;
                    best = i;
                }
            }
            if ((((hi > c->rs_hi[best]) ? hi : c->rs_hi[best]) - ((lo < c->rs_lo[best]) ? lo : c->rs_lo[best])) > mask) {
                /* The hull would span all of video memory: order
                   everything from here. */
                b      = 1;
                c->nws = 0;
                c->nrs = 0;
            } else {
                if (lo < c->rs_lo[best])
                    c->rs_lo[best] = lo;
                if (hi > c->rs_hi[best])
                    c->rs_hi[best] = hi;
                continue;
            }
        }
        c->rs_lo[c->nrs] = r->tex[n].range_lo;
        c->rs_hi[c->nrs] = r->tex[n].range_hi;
        c->nrs++;
    }

    /* Record this triangle's writes, merging regions of one layout. */
    for (int k = 0; k < nwr; k++) {
        int done = 0;

        for (int i = 0; i < c->nws; i++) {
            if ((c->ws[i].off == wr[k].off) && (c->ws[i].wt == wr[k].wt)) {
                /* Same layout: grow the region (within one wrap of video
                   memory; else keep both). */
                uint32_t lo = ((wr[k].lo - c->ws[i].lo) & 0x80000000) ? wr[k].lo : c->ws[i].lo;
                uint32_t hi = ((c->ws[i].hi - wr[k].hi) & 0x80000000) ? wr[k].hi : c->ws[i].hi;

                if ((hi - lo) <= mask) {
                    c->ws[i].lo = lo;
                    c->ws[i].hi = hi;
                    done        = 1;
                    break;
                }
            }
        }
        if (done)
            continue;
        if (c->nws == 8) {
            /* Too many to track: order everything from here (keeping this
               triangle's reads). */
            b      = 1;
            c->nws = 0;
        }
        c->ws[c->nws++] = wr[k];
    }
    *barrier = b;
    *serial  = ser;
}

static void
fp_add(render_ctx_t *c, int wr, uint32_t lo, uint32_t hi)
{
    uint32_t *l = wr ? c->fpw_lo : c->fpr_lo;
    uint32_t *h = wr ? c->fpw_hi : c->fpr_hi;
    int      *n = wr ? &c->fp_nw : &c->fp_nr;

    for (int i = 0; i < *n; i++) {
        if ((lo <= h[i]) && (hi >= l[i])) {
            if (lo < l[i])
                l[i] = lo;
            if (hi > h[i])
                h[i] = hi;
            return;
        }
    }
    if (*n == 16) {
        c->fp_all = 1;
        return;
    }
    l[*n] = lo;
    h[*n] = hi;
    (*n)++;
}

/* Add the memory triangles of state slot sl touch to the footprint. */
static void
fp_note(render_ctx_t *c, int sl)
{
    const raster_t *r = &c->slot[sl];

    if (c->rq.head == c->rq.tail) {
        c->fp_all  = 0;
        c->fp_nw   = 0;
        c->fp_nr   = 0;
        c->fp_slot = -1;
    }
    if (sl == c->fp_slot)
        return;
    c->fp_slot = sl;
    for (int i = 0; i < r->fp_n; i++)
        fp_add(c, 1, r->fp_lo[i], r->fp_hi[i]);
    for (int n = 0; n < 2; n++) {
        if (r->tex[n].enabled && !r->tex[n].in_sys)
            fp_add(c, 0, r->tex[n].base, r->tex[n].base + r->tex[n].size + 0x800);
    }
}

/* Whether a CPU access to video memory [a, a + len) may touch what the
   queued triangles read (a write) or write (any access). */
int
s3_savage_3d_touches(savage_t *dev, uint32_t a, uint32_t len, int write)
{
    render_ctx_t *c    = (render_ctx_t *) dev->s3d.raster;
    uint32_t      mask = dev->vram_mask;

    if (!c || c->fp_all)
        return 1;
    for (int i = 0; i < c->fp_nw; i++) {
        if (ranges_meet(a, a + len, c->fpw_lo[i], c->fpw_hi[i], mask))
            return 1;
    }
    if (write) {
        for (int i = 0; i < c->fp_nr; i++) {
            if (ranges_meet(a, a + len, c->fpr_lo[i], c->fpr_hi[i], mask))
                return 1;
        }
    }
    return 0;
}

static void
draw_triangle(savage_t *dev, const float *v0, const float *v1, const float *v2)
{
    render_ctx_t *c = (render_ctx_t *) dev->s3d.raster;
    int           sl;
    tri_job_t    *j;
    int           t;
    int           box[4];

    if (c->mk_seq != c->mk_done)
        s3_savage_engine_run_deferred(dev);
    sl = raster_get(dev);

    /* Triangles that draw nothing are not queued: degenerate, culled, or
       outside the scissor (the same tests draw_triangle_exec() starts
       with). */
    {
        const raster_t *r    = &c->slot[sl];
        float           area = (v1[V_X] - v0[V_X]) * (v2[V_Y] - v0[V_Y]) - (v2[V_X] - v0[V_X]) * (v1[V_Y] - v0[V_Y]);
        int             bx0;
        int             bx1;
        int             by0;
        int             by1;

        if (fabsf(area) < 1e-6f)
            return;
        if ((r->cull == 2) && (area > 0.0f))
            return;
        if ((r->cull == 3) && (area < 0.0f))
            return;
        bx0 = clampi((int) floorf(fminf(v0[V_X], fminf(v1[V_X], v2[V_X]))), r->sc_x0, r->sc_x1);
        bx1 = clampi((int) floorf(fmaxf(v0[V_X], fmaxf(v1[V_X], v2[V_X]))) + 1, r->sc_x0, r->sc_x1 + 1);
        by0 = clampi((int) floorf(fminf(v0[V_Y], fminf(v1[V_Y], v2[V_Y]))), r->sc_y0, r->sc_y1);
        by1 = clampi((int) floorf(fmaxf(v0[V_Y], fmaxf(v1[V_Y], v2[V_Y]))) + 1, r->sc_y0, r->sc_y1 + 1);
        if ((bx0 >= bx1) || (by0 >= by1))
            return;
        box[0] = bx0;
        box[1] = bx1;
        box[2] = by0;
        box[3] = by1;
    }

    /* A new texel cache generation unless nothing can have changed the
       textures since the last triangle: the same state, still queued
       behind it (with the queue drained, the CPU may have written video
       memory), textures neither in system memory nor where it draws. */
    if (c->slot_new || (sl != c->gen_slot) || (c->rq.head == c->rq.tail) || c->slot[sl].tex_volatile) {
        if (!++c->gen)
            c->gen = 1;
        c->gen_slot = sl;
        c->slot_new = 0;
    }

    if (!c->threaded) {
        c->w[0].tc->gen = c->gen;
        draw_triangle_exec(&c->slot[sl], c->w[0].tc, 0, 1, v0, v1, v2);
        return;
    }
    /* Queue full: wait for room for a batch, not for the whole queue. */
    if ((c->rq.tail - c->rq.head) >= RQ_SIZE)
        wait_job(c, c->rq.tail - RQ_SIZE + 64);

    fp_note(c, sl);
    t       = c->rq.tail;
    j       = &c->q[t & (RQ_SIZE - 1)];
    j->slot    = sl;
    j->gen     = c->gen;
    hazards(c, &c->slot[sl], box[1], box[2], box[3], &j->barrier, &j->serial);
    memcpy(j->v[0], v0, sizeof(j->v[0]));
    memcpy(j->v[1], v1, sizeof(j->v[1]));
    memcpy(j->v[2], v2, sizeof(j->v[2]));
    c->slot_job[sl]  = t;
    c->slot_used[sl] = 1;
    c->rq.tail          = t + 1;
    wake_workers(c);
}

/* Whether pixel centre (px, py) is inside all three edges. Top-left rule:
   a pixel centre exactly on an edge belongs to the triangle only for its
   top and left edges (tl). */
static inline int
tri_inside(const float ex[3][3], const int *tl, float px, float py)
{
    for (int i = 0; i < 3; i++) {
        float e = ex[i][0] + ex[i][1] * px + ex[i][2] * py;

        if ((e < 0.0f) || ((e == 0.0f) && !tl[i]))
            return 0;
    }
    return 1;
}


/* The span loop, instantiated per texture configuration (T0, T1 constant)
   by draw_triangle_exec() so each copy carries only the stages it uses. */
S3D_INLINE void
draw_triangle_body(const raster_t *r, tex_cache_t *tc, int tid, int nthr, const float *v0, const float *v1, const float *v2,
                   const int T0, const int T1)
{
    const float *v[3] = { v0, v1, v2 };
    savage_t    *dev  = r->dev;
    float        area;
    float        sgn;
    float        attr[3][V_N];
    float        pl[V_N][3]; /* plane: value at (0,0), d/dx, d/dy */
    float        ex[3][3];   /* edge functions: value at (0,0), d/dx, d/dy */
    double       at[V_N];    /* attributes at the current pixel */
    double       dt[V_N];    /* and their step per pixel */
    int          act[V_N];   /* the attributes this state uses */
    int          nact = 0;
    int          tl[3];      /* edge owns the pixel centres lying on it */
    float        dx1;
    float        dy1;
    float        dx2;
    float        dy2;
    int          x0;
    int          x1;
    int          y0;
    int          y1;
    int          need_spec;
    int          need_fog;
    int          need_t0;
    int          need_t1;
    int          need_z;
    int          early_z;
    int          defer_z;
    int          skip_shade;
    int          zb  = r->z_32 ? 4 : 2;
    int          db  = r->dst_32 ? 4 : 2;
    uint32_t     msk = dev->vram_mask;
    uint8_t     *vram = dev->svga.vram;
    span_t       sp;

    area = (v1[V_X] - v0[V_X]) * (v2[V_Y] - v0[V_Y]) - (v2[V_X] - v0[V_X]) * (v1[V_Y] - v0[V_Y]);
    if (fabsf(area) < 1e-6f)
        return;
    if ((r->cull == 2) && (area > 0.0f))
        return;
    if ((r->cull == 3) && (area < 0.0f))
        return;
    sgn   = (area < 0.0f) ? -1.0f : 1.0f;
    tc->r = r;

    need_spec = r->spec;
    need_fog  = r->fog_en && r->fog_vertex;
    need_t0   = T0;
    need_t1   = T1;
    need_z    = (r->z_en || (r->fog_en && !r->fog_vertex)) && !r->z_from_w;

    /* Depth first, before any shading: without stencil, a pixel that fails
       it writes nothing. Its Z write waits for the tests that come after
       shading in the pipeline (the alpha test). */
    early_z    = r->z_en && !r->st_en;
    defer_z    = r->a_test;
    skip_shade = early_z && !r->draw_en && !defer_z;

    /* The attributes to interpolate. */
    if (need_z)
        act[nact++] = V_Z;
    act[nact++] = V_W;
    if (!skip_shade) {
        for (int k = V_B; k <= V_A; k++)
            act[nact++] = k;
        if (need_spec) {
            act[nact++] = V_SB;
            act[nact++] = V_SG;
            act[nact++] = V_SR;
        }
        if (need_fog)
            act[nact++] = V_F;
        if (need_t0) {
            act[nact++] = V_U0;
            act[nact++] = V_V0;
        }
        if (need_t1) {
            act[nact++] = V_U1;
            act[nact++] = V_V1;
        }
    }

    /* Perspective: interpolate attribute * rhw and rhw. */
    for (int i = 0; i < 3; i++) {
        float w = v[i][V_W];

        if (w <= 0.0f)
            w = 1.0f;
        for (int k = 0; k < V_N; k++)
            attr[i][k] = v[i][k];
        attr[i][V_W] = w;
        for (int k = V_B; k < V_N; k++)
            attr[i][k] = v[i][k] * w;
    }
    if (r->flat) {
        for (int i = 1; i < 3; i++)
            for (int k = V_B; k <= V_F; k++)
                attr[i][k] = attr[0][k] / attr[0][V_W] * attr[i][V_W];
    }

    /* Attribute planes. Z is interpolated linearly (not divided by W'). */
    dx1 = v1[V_X] - v0[V_X];
    dy1 = v1[V_Y] - v0[V_Y];
    dx2 = v2[V_X] - v0[V_X];
    dy2 = v2[V_Y] - v0[V_Y];
    for (int n = 0; n < nact; n++) {
        int   k  = act[n];
        float d1 = attr[1][k] - attr[0][k];
        float d2 = attr[2][k] - attr[0][k];
        float fx = (d1 * dy2 - d2 * dy1) / area;
        float fy = (d2 * dx1 - d1 * dx2) / area;

        pl[k][1] = fx;
        pl[k][2] = fy;
        pl[k][0] = attr[0][k] - fx * v0[V_X] - fy * v0[V_Y];
    }

    /* Edge i is opposite vertex i, oriented so the inside is >= 0. */
    for (int i = 0; i < 3; i++) {
        const float *a = v[(i + 1) % 3];
        const float *b = v[(i + 2) % 3];

        ex[i][1] = -(b[V_Y] - a[V_Y]) * sgn;
        ex[i][2] = (b[V_X] - a[V_X]) * sgn;
        ex[i][0] = -(ex[i][1] * a[V_X] + ex[i][2] * a[V_Y]);
        /* Left edge: the inside lies towards +x; top edge: horizontal with
           the inside below it (y grows downwards). */
        tl[i] = (ex[i][1] > 0.0f) || ((ex[i][1] == 0.0f) && (ex[i][2] > 0.0f));
    }

    /* Pixel centres are at integer coordinates (the Direct3D convention):
       S3's OpenGL ICD subtracts 0.5 from every vertex, so a full-screen
       quad arrives as -0.5..639.5 x -0.5..479.5. Sampling at x + 0.5 put
       the last row and column exactly on the quad's edges and left them
       undrawn (stale lines at the bottom and right of Quake III's menus). */
    x0 = clampi((int) floorf(fminf(v0[V_X], fminf(v1[V_X], v2[V_X]))), r->sc_x0, r->sc_x1);
    x1 = clampi((int) floorf(fmaxf(v0[V_X], fmaxf(v1[V_X], v2[V_X]))) + 1, r->sc_x0, r->sc_x1 + 1);
    y0 = clampi((int) floorf(fminf(v0[V_Y], fminf(v1[V_Y], v2[V_Y]))), r->sc_y0, r->sc_y1);
    y1 = clampi((int) floorf(fmaxf(v0[V_Y], fmaxf(v1[V_Y], v2[V_Y]))) + 1, r->sc_y0, r->sc_y1 + 1);

    sp.dpage = 0;
    sp.zpage = 0;
    for (int k = 0; k < V_N; k++)
        at[k] = dt[k] = 0.0;
    for (int y = y0; y < y1; y++) {
        float py = (float) y;
        float lo = (float) x0;
        float hi = (float) x1;
        int   xs;
        int   xe;
        int   const_w;
        float inv_row = 0.0f;

        /* Another thread's band of 16 lines. */
        if ((nthr > 1) && (((y >> 4) % nthr) != tid)) {
            y |= 15;
            continue;
        }

        /* Exact span: each edge bounds px on one side. */
        for (int i = 0; i < 3; i++) {
            float e = ex[i][0] + ex[i][2] * py;

            if (ex[i][1] > 0.0f) {
                float b = -e / ex[i][1];

                if (b > lo)
                    lo = b;
            } else if (ex[i][1] < 0.0f) {
                float b = -e / ex[i][1] + 1.0f;

                if (b < hi)
                    hi = b;
            } else if (e < 0.0f)
                hi = lo;
        }
        xs = ifloor(lo);
        xe = -ifloor(-hi);
        if (xs < x0)
            xs = x0;
        if (xe > x1)
            xe = x1;

        /* The span above can be a pixel too wide at either end. Each edge
           function, evaluated along the row, never decreases or never
           increases with px (also in floating point), so the pixels inside
           all three edges form one run, found by testing from both ends. */
        while ((xs < xe) && !tri_inside(ex, tl, (float) xs, py))
            xs++;
        while ((xe > xs) && !tri_inside(ex, tl, (float) (xe - 1), py))
            xe--;
        if (xs >= xe)
            continue;

        /* The attributes at the first pixel, then one step per pixel. Double
           precision keeps the accumulated error far below a float's. */
        {
            double px0 = (double) xs;

            for (int n = 0; n < nact; n++) {
                int k = act[n];

                at[k] = (double) pl[k][0] + (double) pl[k][1] * px0 + (double) pl[k][2] * (double) py;
                dt[k] = pl[k][1];
            }
        }
        /* W' constant along the line (W constant over the triangle): one
           division per line. */
        const_w = (dt[V_W] == 0.0);
        if (const_w) {
            float rhw = (float) at[V_W];

            if (rhw <= 0.0f)
                rhw = 1e-6f;
            inv_row = 1.0f / rhw;
        }
        sp.drow = surf_row(r->dst_off, r->dst_wtiles, db, y);
        sp.zrow = surf_row(r->z_off, r->z_wtiles, zb, y);

        for (int x = xs; x < xe; x++) {
            float    rhw;
            float    inv;
            float    z;
            int      c[4];
            int      diff[4];
            int      spec[3] = { 0, 0, 0 };
            int      fog     = 255;
            int      zpend   = 0;
            uint32_t za      = 0;
            uint32_t znv     = 0;

            if (x != xs) {
                /* Every attribute, unused ones step zero by zero: a fixed
                   count the compiler turns into vector adds. */
                for (int k = 0; k < V_N; k++)
                    at[k] += dt[k];
            }

#define PL(k) ((float) at[k])
            rhw = PL(V_W);
            if (rhw <= 0.0f)
                rhw = 1e-6f;
            z = need_z ? PL(V_Z) : 0.0f;
            if (r->z_from_w)
                z = const_w ? inv_row : (1.0f / rhw);

            if (early_z) {
                uint32_t old;
                uint32_t zn;
                uint32_t zo;

                za  = (sp.zrow + surf_col(zb, x)) & msk;
                old = r->z_32 ? *(uint32_t *) &vram[za & ~3] : *(uint16_t *) &vram[za & ~1];
                zn  = depth_code(r, z);
                zo  = r->z_32 ? (old & 0xffffff) : old;
                if (!cmp_pass(r->zfunc, zn, zo))
                    continue;
                if (r->z_write) {
                    znv = r->z_32 ? ((old & 0xff000000) | zn) : zn;
                    if (znv != old) {
                        if (defer_z)
                            zpend = 1;
                        else {
                            if (r->z_32)
                                *(uint32_t *) &vram[za & ~3] = znv;
                            else
                                *(uint16_t *) &vram[za & ~1] = znv;
                            mark_page(dev, za, &sp.zpage);
                        }
                    }
                }
                if (skip_shade)
                    continue;
            }

            inv  = const_w ? inv_row : (1.0f / rhw);
            c[0] = clampi((int) (PL(V_B) * inv + 0.5f), 0, 255);
            c[1] = clampi((int) (PL(V_G) * inv + 0.5f), 0, 255);
            c[2] = clampi((int) (PL(V_R) * inv + 0.5f), 0, 255);
            c[3] = clampi((int) (PL(V_A) * inv + 0.5f), 0, 255);
            if (need_spec) {
                spec[0] = clampi((int) (PL(V_SB) * inv), 0, 255);
                spec[1] = clampi((int) (PL(V_SG) * inv), 0, 255);
                spec[2] = clampi((int) (PL(V_SR) * inv), 0, 255);
            }
            if (r->fog_en)
                fog = need_fog ? clampi((int) (PL(V_F) * inv), 0, 255) : clampi((int) ((1.0f - z) * 255.0f), 0, 255);

            for (int i = 0; i < 4; i++)
                diff[i] = c[i];
            if (need_t0) {
                float    u     = PL(V_U0) * inv;
                float    vv    = PL(V_V0) * inv;
                float    lod   = r->tex[0].mipmap ? pixel_lod(r, &r->tex[0], pl[V_U0], pl[V_V0], pl[V_W], u, vv, inv) : 0.0f;
                uint32_t texel = tex_sample(tc, &r->tex[0], u, vv, lod);

                if (r->tex[0].xpr && (texel == r->tex[0].xpr_key))
                    texel &= 0x00ffffff;
                apply_texture_fast(r, &r->tex[0], texel, diff, c);
            }
            if (need_t1) {
                float    u     = PL(V_U1) * inv;
                float    vv    = PL(V_V1) * inv;
                float    lod   = r->tex[1].mipmap ? pixel_lod(r, &r->tex[1], pl[V_U1], pl[V_V1], pl[V_W], u, vv, inv) : 0.0f;
                uint32_t texel = tex_sample(tc, &r->tex[1], u, vv, lod);

                apply_texture_fast(r, &r->tex[1], texel, diff, c);
            }
#undef PL

            /* Alpha test. */
            if (r->a_test && !cmp_pass(r->afunc, (uint32_t) c[3], (uint32_t) r->a_ref))
                continue;

            if (early_z) {
                if (zpend) {
                    if (r->z_32)
                        *(uint32_t *) &vram[za & ~3] = znv;
                    else
                        *(uint16_t *) &vram[za & ~1] = znv;
                    mark_page(dev, za, &sp.zpage);
                }
            } else if ((r->z_en || r->st_en) && !px_depth(r, &sp, x, z))
                continue;

            if (!r->draw_en)
                continue;
            px_color(r, &sp, x, y, c, spec, fog);
        }
    }
}

static void
draw_triangle_exec(const raster_t *r, tex_cache_t *tc, int tid, int nthr, const float *v0, const float *v1, const float *v2)
{
    if (r->tex[0].enabled) {
        if (r->tex[1].enabled)
            draw_triangle_body(r, tc, tid, nthr, v0, v1, v2, 1, 1);
        else
            draw_triangle_body(r, tc, tid, nthr, v0, v1, v2, 1, 0);
    } else if (r->tex[1].enabled)
        draw_triangle_body(r, tc, tid, nthr, v0, v1, v2, 0, 1);
    else
        draw_triangle_body(r, tc, tid, nthr, v0, v1, v2, 0, 0);
}

/* ------------------------------------------------------------------ */
/* Primitive assembly                                                  */
/* ------------------------------------------------------------------ */

static void
decode_vertex(const uint32_t *raw, int skip, float *out)
{
    int      i = 0;
    uint32_t cd;
    uint32_t cs;

    out[V_X] = dw2f(raw[i++]);
    out[V_Y] = dw2f(raw[i++]);
    out[V_Z] = (skip & 0x01) ? 0.0f : dw2f(raw[i++]);
    out[V_W] = (skip & 0x02) ? 1.0f : dw2f(raw[i++]);
    cd       = (skip & 0x04) ? 0xffffffff : raw[i++];
    cs       = (skip & 0x08) ? 0xff000000 : raw[i++];
    out[V_U0] = (skip & 0x10) ? 0.0f : dw2f(raw[i++]);
    out[V_V0] = (skip & 0x20) ? 0.0f : dw2f(raw[i++]);
    out[V_U1] = (skip & 0x40) ? 0.0f : dw2f(raw[i++]);
    out[V_V1] = (skip & 0x80) ? 0.0f : dw2f(raw[i++]);
    out[V_B]  = (float) (cd & 0xff);
    out[V_G]  = (float) ((cd >> 8) & 0xff);
    out[V_R]  = (float) ((cd >> 16) & 0xff);
    out[V_A]  = (float) (cd >> 24);
    out[V_SB] = (float) (cs & 0xff);
    out[V_SG] = (float) ((cs >> 8) & 0xff);
    out[V_SR] = (float) ((cs >> 16) & 0xff);
    out[V_F]  = (float) (cs >> 24);
}

static void
emit_vertex(savage_t *dev, const float *vtx)
{
    savage_s3d_t *s = &dev->s3d;

    memcpy(s->strip[s->nverts < 3 ? s->nverts : 2], vtx, sizeof(float) * V_N);

    switch (s->prim_type) {
        case 0: /* triangle list */
            s->nverts++;
            if (s->nverts == 3) {
                draw_triangle(dev, s->strip[0], s->strip[1], s->strip[2]);
                s->nverts = 0;
            }
            break;

        case 1: /* strip */
            if (s->nverts < 2) {
                s->nverts++;
                break;
            }
            if (s->prim_first & 1)
                draw_triangle(dev, s->strip[1], s->strip[0], s->strip[2]);
            else
                draw_triangle(dev, s->strip[0], s->strip[1], s->strip[2]);
            s->prim_first++;
            memcpy(s->strip[0], s->strip[1], sizeof(float) * V_N);
            memcpy(s->strip[1], s->strip[2], sizeof(float) * V_N);
            break;

        case 2: /* fan */
            if (s->nverts < 2) {
                s->nverts++;
                break;
            }
            draw_triangle(dev, s->strip[0], s->strip[1], s->strip[2]);
            memcpy(s->strip[1], s->strip[2], sizeof(float) * V_N);
            break;

        default:
            break;
    }
    dev->eng.ops++;
}

/* Register loads only cost a new render state when they change what
   raster_setup() decodes. Drivers reload whole register blocks before every
   draw, mostly with the values already there. The vertex buffer address is
   not part of the render state; rewriting the palette address reloads the
   palette from video memory even with the same value. */
void
s3_savage_3d_reg_write(savage_t *dev, int idx, uint32_t old, uint32_t val)
{
    idx &= 0xff;
    dev->s3d.regs[idx] = val;
    /* Only the registers raster_setup() decodes make a new state. */
    if (!(((idx >= R_DRAWLOCALCTRL) && (idx <= R_TEXDESCR)) || ((idx >= R_FOGCTRL) && (idx <= R_DRAWCTRL1)) ||
          (idx == R_TEXBLENDCOLOR)))
        return;
    if (idx == R_TEXDESCR) {
        if (val & 0x80000000u) {
            dev->s3d.pal_dirty    = 1;
            dev->s3d.raster_valid = 0;
        } else {
            dev->s3d.pal_dirty = 0;
        }
    } else if (idx == R_TEXPALADDR) {
        if (dev->s3d.regs[R_TEXDESCR] & 0x80000000u) {
            dev->s3d.pal_dirty    = 1;
            dev->s3d.raster_valid = 0;
        }
    }
    if (old != val)
        dev->s3d.raster_valid = 0;
}

void
s3_savage_3d_prim_begin(savage_t *dev, uint32_t cmd)
{
    savage_s3d_t *s = &dev->s3d;
    int           type;

    s->prim_cmd   = cmd;
    s->indexed    = ((cmd >> 24) & 0xf8) == 0x88;
    if ((s->prim_skip ^ cmd) & 0x01)
        s->raster_valid = 0; /* depth source: Z or W */
    s->prim_skip  = cmd & 0xff;
    s->vtx_size   = vtx_size(s->prim_skip);
    s->prim_count = (cmd >> 16) & 0xff;
    s->prim_idx   = 0;
    s->vtx_dw     = 0;
    type          = (cmd >> 25) & 3; /* 0 list, 1 strip, 2 fan */
    if (!(cmd & 0x01000000) || (type != s->prim_type)) {
        s->nverts     = 0;
        s->prim_first = 0;
    }
    s->prim_type = type;
}

int
s3_savage_3d_vertex_dword(savage_t *dev, uint32_t val)
{
    savage_s3d_t *s = &dev->s3d;

    s->vtx_raw[s->vtx_dw++] = val;
    if (s->vtx_dw >= s->vtx_size) {
        float v[V_N];

        decode_vertex(s->vtx_raw, s->prim_skip, v);
        emit_vertex(dev, v);
        s->vtx_dw = 0;
        s->prim_idx++;
    }
    return s->prim_idx < s->prim_count;
}

void
s3_savage_3d_index(savage_t *dev, uint32_t idx)
{
    savage_s3d_t *s      = &dev->s3d;
    uint32_t      vb     = s->regs[R_VERTBUFADDR];
    int           size   = s->vtx_size;
    uint32_t      addr   = (vb & ~7) + idx * size * 4;
    uint32_t      raw[10];
    float         v[V_N];

    /* Bit 0: system memory (bit 1 then picks AGP over PCI); 2 alone is
       video memory (Mesa VIDEO_MEM_ADR). */
    if (vb & 1) {
        for (int i = 0; i < size; i++)
            raw[i] = mem_readl_phys(addr + i * 4);
    } else {
        for (int i = 0; i < size; i++)
            raw[i] = *(uint32_t *) &dev->svga.vram[(addr + i * 4) & dev->vram_mask & ~3];
    }
    decode_vertex(raw, s->prim_skip, v);
    emit_vertex(dev, v);
    s->prim_idx++;
}

void
s3_savage_3d_reset(savage_t *dev)
{
    void *raster = dev->s3d.raster;

    s3_savage_3d_wait_idle(dev);
    memset(&dev->s3d, 0, sizeof(dev->s3d));
    dev->s3d.raster = raster;
}

void
s3_savage_3d_init(savage_t *dev)
{
    render_ctx_t *c;
    int           n = device_get_config_int("render_threads");

    if ((n != 1) && (n != 2) && (n != 4))
        n = 1;
    s3_savage_3d_reset(dev);
    c               = (render_ctx_t *) calloc(1, sizeof(render_ctx_t));
    dev->s3d.raster = c;
    c->q            = (tri_job_t *) calloc(RQ_SIZE, sizeof(tri_job_t));
    c->dev          = dev;
    c->gen          = 1;
    c->idle         = thread_create_event();
    c->mutex        = thread_create_mutex();
    c->run          = 1;
    c->n            = n;
    c->threaded     = 1;
    for (int i = 0; i < n; i++) {
        render_worker_t *w = &c->w[i];

        w->c    = c;
        w->tid  = i;
        w->tc   = (tex_cache_t *) calloc(1, sizeof(tex_cache_t));
        w->wake = thread_create_event();
    }
    for (int i = 0; i < n; i++) {
        c->w[i].thread = thread_create(render_thread, &c->w[i]);
        if (!c->w[i].thread)
            c->threaded = 0;
    }
    if (!c->threaded) {
        /* Without threads, triangles are drawn as they arrive. */
        c->run = 0;
        for (int i = 0; i < n; i++) {
            if (c->w[i].thread)
                thread_wait(c->w[i].thread);
            c->w[i].thread = NULL;
        }
        c->n = 1;
    }
    dev->rq = c->threaded ? &c->rq : NULL;
}

void
s3_savage_3d_close(savage_t *dev)
{
    render_ctx_t *c = (render_ctx_t *) dev->s3d.raster;

    if (!c)
        return;
    if (c->threaded) {
        s3_savage_3d_wait_idle(dev);
        c->run = 0;
        for (int i = 0; i < c->n; i++)
            thread_set_event(c->w[i].wake);
        for (int i = 0; i < c->n; i++)
            thread_wait(c->w[i].thread);
    }
    for (int i = 0; i < R_MAX_THREADS; i++) {
        if (c->w[i].wake)
            thread_destroy_event(c->w[i].wake);
        free(c->w[i].tc);
    }
    thread_destroy_event(c->idle);
    thread_close_mutex(c->mutex);
    free(c->q);
    free(c);
    dev->s3d.raster = NULL;
    dev->rq         = NULL;
}
