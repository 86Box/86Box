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
} tex_state_t;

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
    int         w_buffer;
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
    /* Decoded S3TC blocks, valid for one triangle. */
    uint32_t    dxt_addr[64];
    uint32_t    dxt_tag[64];
    uint32_t    dxt_gen[64];
    uint32_t    dxt_texel[64][16];
    /* Decoded rows of 4 texels (one subtile row), valid for one triangle. */
    uint32_t    row_tag[256];
    uint32_t    row_gen[256];
    uint32_t    row_texel[256][4];
    /* The texel caches hold entries of the current triangle only: an entry
       is valid when its generation matches. */
    uint32_t    tri_gen;
} raster_t;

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

static inline float
clampf(float v, float lo, float hi)
{
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

/* ------------------------------------------------------------------ */
/* Memory                                                              */
/* ------------------------------------------------------------------ */

static inline uint8_t
tex_rb(savage_t *dev, const tex_state_t *t, uint32_t addr)
{
    if (t->in_sys)
        return mem_readb_phys(addr);
    return dev->svga.vram[addr & dev->vram_mask];
}

static inline uint32_t
tex_rl(savage_t *dev, const tex_state_t *t, uint32_t addr)
{
    if (t->in_sys)
        return mem_readl_phys(addr);
    if (!(addr & 3))
        return *(uint32_t *) &dev->svga.vram[addr & dev->vram_mask];
    return dev->svga.vram[addr & dev->vram_mask] | (dev->svga.vram[(addr + 1) & dev->vram_mask] << 8) |
           (dev->svga.vram[(addr + 2) & dev->vram_mask] << 16) | ((uint32_t) dev->svga.vram[(addr + 3) & dev->vram_mask] << 24);
}

static inline uint16_t
tex_rw(savage_t *dev, const tex_state_t *t, uint32_t addr)
{
    if (!t->in_sys && !(addr & 1))
        return *(uint16_t *) &dev->svga.vram[addr & dev->vram_mask];
    return tex_rb(dev, t, addr) | (tex_rb(dev, t, addr + 1) << 8);
}

/* Destination / Z tiled addressing: 2 KB tiles of 128 bytes x 16 lines. */
static inline uint32_t
surf_addr(uint32_t base, int wtiles, int bpb, int x, int y)
{
    int tw = 128 / bpb;

    (void) tw;
    return base + savage_tile_offset(x, y, bpb, wtiles);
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

    /* dMax: last mip level the application supplied. */
    t->max_level = t->levels - 1;
    if (((ctrl >> 12) & 0xf) < t->max_level)
        t->max_level = (ctrl >> 12) & 0xf;

    /* texXprEn is a colour key, not an alpha test: a texel equal to
       TexXprClr (26h) is dropped. S3's Windows 9x OpenGL ICD and D3D driver
       set it on every stage with a key of 0, which only drops black texels
       of zero alpha (they add nothing under the usual blends); dropping
       every zero-alpha texel loses additive layers such as the Quake III
       menu banner. The key is held in the texel's own format, so convert it
       like a texel; for S3TC, the zero key matches transparent black. */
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

static void apply_texture(raster_t *r, const tex_state_t *t, uint32_t texel, const int *diff, int *cur);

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

static inline void
apply_texture_fast(raster_t *r, const tex_state_t *t, uint32_t texel, const int *diff, int *cur)
{
    if (t->fast_c == FAST_NONE) {
        apply_texture(r, t, texel, diff, cur);
        return;
    }
    if (t->fast_c == FAST_MODULATE) {
        cur[0] = ((int) (texel & 0xff) * cur[0] + 127) / 255;
        cur[1] = ((int) ((texel >> 8) & 0xff) * cur[1] + 127) / 255;
        cur[2] = ((int) ((texel >> 16) & 0xff) * cur[2] + 127) / 255;
    } else if (t->fast_c == FAST_TEX) {
        cur[0] = texel & 0xff;
        cur[1] = (texel >> 8) & 0xff;
        cur[2] = (texel >> 16) & 0xff;
    }
    if (t->fast_a == FAST_MODULATE)
        cur[3] = ((int) (texel >> 24) * cur[3] + 127) / 255;
    else if (t->fast_a == FAST_TEX)
        cur[3] = texel >> 24;
}

static void
pal_setup(raster_t *r)
{
    savage_t *dev  = r->dev;
    uint32_t  addr = dev->s3d.regs[R_TEXPALADDR] & ~7;
    int       size = 64 << ((dev->s3d.regs[R_TEXDESCR] >> 29) & 3);
    int       fmt  = (dev->s3d.regs[R_TEXDESCR] >> 8) & 0xf;

    if (size > 256)
        size = 256;
    for (int i = 0; i < 256; i++) {
        uint16_t c = (i < size) ? (dev->svga.vram[(addr + i * 2) & dev->vram_mask] |
                                   (dev->svga.vram[(addr + i * 2 + 1) & dev->vram_mask] << 8)) : 0;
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

/* Address of texel (x, y) (blocks for S3TC) in a level of w x h texels. */
static inline uint32_t
tex_addr(const tex_state_t *t, int level, int x, int y)
{
    const tile_info_t *ti   = t->ti;
    int                w    = t->lvw[level];
    int                h    = t->lvh[level];
    int                size = (w > h) ? w : h;
    int                sub_stride;
    uint32_t           base = t->base + t->level_off[level];

    if (t->s3tc) {
        w = (w + 3) >> 2;
        h = (h + 3) >> 2;
    }
    sub_stride = ti->sw * t->bpp;

    if (t->s3tc ? (w >= 2 && h >= 2) : (w >= 8 && h >= 8)) {
        int sx = (x & (ti->tw - 1)) >> t->sws;
        int sy = (y & (ti->th - 1)) >> t->shs;
        int in = (((y & (ti->sh - 1)) << t->sws) + (x & (ti->sw - 1))) * t->bpp;

        if (w >= ti->tw && h >= ti->th) {
            int tile = (y >> t->ths) * (w >> t->tws) + (x >> t->tws);

            return base + (tile << 11) + (sy * ti->win + sx) * t->subsz + in;
        }
        if (w >= ti->tw) {
            uint32_t tile_stride = ti->tw * t->bpp * h;

            return base + (x >> t->tws) * tile_stride + (sy * ti->win + sx) * t->subsz + in;
        }
        /* Narrower than a tile: one column of row-major subtiles for the
           whole height, which can exceed a tile's (a 32x32 16-bit texture
           is 4 subtile rows, not 2). */
        return base + ((y >> t->shs) * (w >> t->sws) + sx) * t->subsz + in;
    }

    /* Small levels. */
    if (w > ti->sw) {
        int sx = x / ti->sw;

        return base + sx * (sub_stride * ti->sh) + y * sub_stride + (x % ti->sw) * t->bpp;
    }
    if (!t->s3tc && size > 4) {
        uint32_t extra = (ti->sw <= 4) ? (uint32_t) (y / ti->sh) * sub_stride * ti->sh : 0;

        return base + y * sub_stride + extra + x * t->bpp;
    }
    if (t->s3tc && size > 4)
        return base + y * sub_stride + x * t->bpp;
    return base + ((size <= 2) ? ti->tiny[size - 1] : 0) + y * sub_stride + x * t->bpp;
}

static inline uint32_t
rgb565_to_argb(uint16_t c)
{
    uint32_t r = (c >> 11) & 0x1f;
    uint32_t g = (c >> 5) & 0x3f;
    uint32_t b = c & 0x1f;

    return 0xff000000 | (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
}

/* Decode one 4x4 S3TC block into ARGB8888 texels. */
static void
dxt_decode(savage_t *dev, const tex_state_t *t, uint32_t blk, uint32_t *out)
{
    int      dxt1 = (t->fmt == TFT_S3TC4Bit) || (t->fmt == TFT_S3TCL4);
    uint32_t cb   = dxt1 ? blk : blk + 8;
    uint16_t c0   = tex_rw(dev, t, cb);
    uint16_t c1   = tex_rw(dev, t, cb + 2);
    uint32_t bits = tex_rl(dev, t, cb + 4);
    uint32_t pal[4];
    int      al[16];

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
        uint32_t lo = tex_rl(dev, t, blk);
        uint32_t hi = tex_rl(dev, t, blk + 4);

        for (int i = 0; i < 16; i++)
            al[i] = (((i < 8) ? (lo >> (4 * i)) : (hi >> (4 * (i - 8)))) & 0xf) * 0x11;
    } else {
        int      a0 = tex_rb(dev, t, blk);
        int      a1 = tex_rb(dev, t, blk + 1);
        uint64_t ab = 0;

        for (int i = 0; i < 6; i++)
            ab |= (uint64_t) tex_rb(dev, t, blk + 2 + i) << (8 * i);
        for (int i = 0; i < 16; i++) {
            int ai = (ab >> (3 * i)) & 7;

            if (ai == 0)
                al[i] = a0;
            else if (ai == 1)
                al[i] = a1;
            else if (a0 > a1)
                al[i] = ((8 - ai) * a0 + (ai - 1) * a1) / 7;
            else if (ai == 6)
                al[i] = 0;
            else if (ai == 7)
                al[i] = 255;
            else
                al[i] = ((6 - ai) * a0 + (ai - 1) * a1) / 5;
        }
    }
    for (int i = 0; i < 16; i++)
        out[i] = (pal[(bits >> (2 * i)) & 3] & 0xffffff) | ((uint32_t) al[i] << 24);
}

static inline uint32_t tex_convert(raster_t *r, const tex_state_t *t, uint32_t a);

/* Four horizontally adjacent texels (x & ~3 .. x | 3) are contiguous in
   every uncompressed layout (subtiles are 4 texels wide), so they are
   decoded together and kept for the rest of the triangle. */
static inline const uint32_t *
tex_row(raster_t *r, const tex_state_t *t, int level, int x, int y)
{
    uint32_t tag = 0x80000000u | ((uint32_t) (t - r->tex) << 27) | ((uint32_t) level << 23) |
                   ((uint32_t) (y & 0xfff) << 11) | ((uint32_t) (x >> 2) & 0x7ff);
    int      e   = ((x >> 2) + (y << 3) + (level << 5)) & 255;

    if ((r->row_tag[e] != tag) || (r->row_gen[e] != r->tri_gen)) {
        uint32_t ra = tex_addr(t, level, x & ~3, y);

        for (int i = 0; i < 4; i++)
            r->row_texel[e][i] = tex_convert(r, t, ra + i * t->bpp);
        r->row_tag[e] = tag;
        r->row_gen[e] = r->tri_gen;
    }
    return r->row_texel[e];
}

/* Fetch texel (x, y) of a level as ARGB8888. */
static uint32_t
tex_fetch(raster_t *r, const tex_state_t *t, int level, int x, int y)
{
    savage_t *dev = r->dev;

    if (t->s3tc) {
        uint32_t blk = tex_addr(t, level, x >> 2, y >> 2);
        uint32_t tag = 0x80000000 | (t->fmt << 1) | t->in_sys;
        int      e   = ((blk >> 3) ^ (blk >> 9)) & 63;

        if ((r->dxt_addr[e] != blk) || (r->dxt_tag[e] != tag) || (r->dxt_gen[e] != r->tri_gen)) {
            dxt_decode(dev, t, blk, r->dxt_texel[e]);
            r->dxt_addr[e] = blk;
            r->dxt_tag[e]  = tag;
            r->dxt_gen[e]  = r->tri_gen;
        }
        return r->dxt_texel[e][((y & 3) << 2) | (x & 3)];
    }

    return tex_row(r, t, level, x, y)[x & 3];
}

/* One texel of an uncompressed format at addr, as ARGB8888. */
static inline uint32_t
tex_convert(raster_t *r, const tex_state_t *t, uint32_t a)
{
    savage_t *dev = r->dev;
    uint32_t  v;

    switch (t->fmt) {
        case TFT_ARGB8888:
            return tex_rl(dev, t, a);
        case TFT_ARGB1555:
            v = tex_rw(dev, t, a);
            return ((v & 0x8000) ? 0xff000000 : 0) | ((((v >> 10) & 0x1f) * 255 / 31) << 16) |
                   ((((v >> 5) & 0x1f) * 255 / 31) << 8) | ((v & 0x1f) * 255 / 31);
        case TFT_ARGB4444:
            v = tex_rw(dev, t, a);
            return (((v >> 12) & 0xf) * 0x11 << 24) | (((v >> 8) & 0xf) * 0x11 << 16) |
                   (((v >> 4) & 0xf) * 0x11 << 8) | ((v & 0xf) * 0x11);
        case TFT_RGB565:
            return rgb565_to_argb(tex_rw(dev, t, a));
        case TFT_Pal8Bit565:
        case TFT_Pal8Bit1555:
        case TFT_Pal8Bit4444:
            return r->pal[tex_rb(dev, t, a)];
        case TFT_L8:
            v = tex_rb(dev, t, a);
            return 0xff000000 | (v << 16) | (v << 8) | v;
        case TFT_A4L4:
            v = tex_rb(dev, t, a);
            return (((v >> 4) * 0x11) << 24) | (((v & 0xf) * 0x11) * 0x010101);
        case TFT_I8:
            v = tex_rb(dev, t, a);
            return (v << 24) | (v << 16) | (v << 8) | v;
        case TFT_A8:
            v = tex_rb(dev, t, a);
            return (v << 24) | 0xffffff;
        default:
            return 0xffffffff;
    }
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

static uint32_t
tex_sample_level(raster_t *r, const tex_state_t *t, int level, float u, float v, int linear)
{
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

        return tex_fetch(r, t, level, x, y);
    }

    {
        float    xf = fu - 0.5f;
        float    yf = fv - 0.5f;
        int      x0 = ifloor(xf);
        int      y0 = ifloor(yf);
        int      fx = (int) ((xf - x0) * 256.0f);
        int      fy = (int) ((yf - y0) * 256.0f);
        uint32_t c[4];
        int      xa = tex_wrap(x0, w, t->umode);
        int      xb = tex_wrap(x0 + 1, w, t->umode);
        int      ya = tex_wrap(y0, h, t->vmode);
        int      yb = tex_wrap(y0 + 1, h, t->vmode);

        if (!t->s3tc && (xb == xa + 1) && ((xa & 3) != 3)) {
            /* Both columns in one decoded row of 4. */
            const uint32_t *ra = tex_row(r, t, level, xa, ya);

            c[0] = ra[xa & 3];
            c[1] = ra[xb & 3];
            ra   = tex_row(r, t, level, xa, yb);
            c[2] = ra[xa & 3];
            c[3] = ra[xb & 3];
        } else {
            c[0] = tex_fetch(r, t, level, xa, ya);
            c[1] = tex_fetch(r, t, level, xb, ya);
            c[2] = tex_fetch(r, t, level, xa, yb);
            c[3] = tex_fetch(r, t, level, xb, yb);
        }
        out = lerp_argb(lerp_argb(c[0], c[1], fx), lerp_argb(c[2], c[3], fx), fy);
    }
    return out;
}

/* Filter modes (TexCtrl bits 1:0): 0 point, 1 bilinear, 3 trilinear (bilinear
   in the two nearest mip levels, blended by the LOD fraction). Point and
   bilinear use the nearest mip level when mipmapping is on. */
static uint32_t
tex_sample(raster_t *r, const tex_state_t *t, float u, float v, float lod)
{
    int      linear = (t->filter != 0);
    int      level;
    int      frac;
    uint32_t a;
    uint32_t b;

    if (!t->mipmap || (lod <= 0.0f) || (t->max_level <= 0))
        return tex_sample_level(r, t, 0, u, v, linear);

    if (t->filter != 3) {
        level = (int) (lod + 0.5f);
        if (level > t->max_level)
            level = t->max_level;
        return tex_sample_level(r, t, level, u, v, linear);
    }

    level = (int) lod;
    if (level >= t->max_level)
        return tex_sample_level(r, t, t->max_level, u, v, 1);
    frac = (int) ((lod - (float) level) * 256.0f);
    a    = tex_sample_level(r, t, level, u, v, 1);
    if (!frac)
        return a;
    b = tex_sample_level(r, t, level + 1, u, v, 1);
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

     arg1 select    0 = texel, 1..3 = current colour (diffuse in stage 0)
     arg2 select    0 = current colour, 4 = texel
     mod1 select    0 = arg1, 1 = zero
     mod2 select    0 = arg2, 1 = blend alpha (TexCtrl blend alpha select),
                    2 = one, 3 = blend colour
     add select     0 = zero, 1 = arg1, 2 = arg2, 3 = blend colour
     doBlend        result = mod1 * (1 - mod2) + add * mod2
     otherwise      result = mod1 * mod2 + add (or minus add, 2's complement)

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
        v = (m1 * (255 - m2) + add * m2 + 127) / 255;
    else
        v = sub ? (prod - add) : (prod + add);
    if (bias)
        v -= 128;
    v <<= shift;
    (void) clamp; /* framebuffer channels are 8 bits: always saturate */
    return clampi(v, 0, 255);
}

static void
apply_texture(raster_t *r, const tex_state_t *t, uint32_t texel, const int *diff, int *cur)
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

    if (shift == 3)
        shift = 2;

    /* Colour arguments. */
    for (int i = 0; i < 3; i++) {
        a1[i] = (tbc & 3) ? cur[i] : tx[i];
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
    a1[3] = (tbc & 3) ? cur[3] : tx[3];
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
                    add = a1[i];
                    break;
                case 2:
                    add = a2[i];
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
        int aa1 = ((tbc >> 16) & 3) ? cur[3] : tx[3];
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
        add    = (tbc & (1 << 24)) ? aa1 : 0;
        out[3] = comb_finish((m1 * m2 + 127) / 255, add, !!(tbc & (1 << 25)), m2, m1, !!(tbc & (1 << 26)), 0, 0,
                             !!(tbc & (1 << 28)));
    }

    for (int i = 0; i < 4; i++)
        cur[i] = out[i];
}

static void
plot(raster_t *r, int x, int y, float z, int *c, int *spec, int fog)
{
    savage_t *dev = r->dev;
    uint8_t  *vram = dev->svga.vram;
    uint32_t  da;
    uint32_t  dst;
    int       d[4];
    int       s[4];
    uint32_t  out;

    /* Alpha test. */
    if (r->a_test && !cmp_pass(r->afunc, (uint32_t) c[3], (uint32_t) r->a_ref))
        return;

    /* Stencil and depth. The 32-bit depth buffer holds 24 bits of Z and,
       in bits 31:24, the 8-bit stencil (Mesa: zDepthSelect "24-bit depth
       buffer with 8 bits for stencil"). */
    if (r->z_en || r->st_en) {
        uint32_t za  = surf_addr(r->z_off, r->z_wtiles, r->z_32 ? 4 : 2, x, y) & dev->vram_mask;
        uint32_t old = r->z_32 ? *(uint32_t *) &vram[za & ~3] : *(uint16_t *) &vram[za & ~1];
        uint32_t nv  = old;
        int      st  = r->st_en && r->z_32;
        int      sop = -1;
        int      pass = 1;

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

            if (r->z_32) {
                zn = (uint32_t) (clampf(z, 0.0f, 1.0f) * 16777215.0f);
                zo = old & 0xffffff;
            } else {
                zn = (uint32_t) (clampf(z, 0.0f, 1.0f) * 65535.0f);
                zo = old;
            }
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
            dev->svga.changedvram[za >> 12] = changeframecount;
        }
        if (!pass)
            return;
    }

    if (!r->draw_en)
        return;

    if (r->spec) {
        for (int i = 0; i < 3; i++)
            c[i] = clampi(c[i] + spec[i], 0, 255);
    }
    if (r->fog_en) {
        for (int i = 0; i < 3; i++)
            c[i] = (c[i] * fog + (int) ((r->fog_color >> (i * 8)) & 0xff) * (255 - fog)) / 255;
    }

    da = surf_addr(r->dst_off, r->dst_wtiles, r->dst_32 ? 4 : 2, x, y) & dev->vram_mask;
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
    if ((r->src_mode != 1) || (r->dst_mode != 0)) {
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
    dev->svga.changedvram[da >> 12] = changeframecount;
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

    if (cc && cc->valid[e] && (cc->tbc[e] == t->tbc) && (cc->ctrl[e] == t->ctrl) && (cc->bc[e] == r->blend_color)) {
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
        cc->valid[e] = 1;
    }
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
    r->w_buffer   = !!(zc & 0x80000000);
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
        if (r->tex[n].enabled)
            comb_classify_cached(r, &r->tex[n], cc);
    }
    if (r->tex[0].enabled && ((r->tex[0].fmt == TFT_Pal8Bit565) || (r->tex[0].fmt == TFT_Pal8Bit1555) ||
                              (r->tex[0].fmt == TFT_Pal8Bit4444)))
        pal_setup(r);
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

    c.f = v;
    return (float) ((int) ((c.u >> 23) & 0xff) - 127) + (float) (c.u & 0x7fffff) / 8388608.0f;
}

/* Mip level from the larger screen-space footprint of a pixel. The texture
   coordinates are U/W' and V/W' with U, V and W' (= rhw) affine in screen
   space, so du/dx = (dU/dx - u dW'/dx) / W'. */
static inline float
pixel_lod(const raster_t *r, const tex_state_t *t, const float *pu, const float *pv, const float *pw,
          float u, float v, float rhw)
{
    float tw  = r->nonnorm ? 1.0f : (float) (1 << t->lw);
    float th  = r->nonnorm ? 1.0f : (float) (1 << t->lh);
    float inv = 1.0f / rhw;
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
#define R_SLOTS  32

typedef struct tri_job_t {
    int   slot;
    float v[3][V_N];
} tri_job_t;

typedef struct render_ctx_t {
    raster_t   slot[R_SLOTS];
    uint32_t   slot_job[R_SLOTS]; /* last queued job using the slot */
    int        slot_used[R_SLOTS];
    int        cur;
    tri_job_t *q;
    savage_rq_t rq;  /* jobs finished (head) and queued (tail), monotonic */
    ATOMIC_INT run;
    ATOMIC_INT sleeping;
    ATOMIC_INT waiting; /* the CPU thread waits for a particular job */
    thread_t  *thread;
    event_t   *wake;
    event_t   *idle;
    int        threaded;
    comb_cache_t comb;
} render_ctx_t;

static void draw_triangle_exec(raster_t *r, const float *v0, const float *v1, const float *v2);

static void
render_thread(void *priv)
{
    render_ctx_t *c = (render_ctx_t *) priv;

    while (c->run) {
        int h = c->rq.head;

        if (h == c->rq.tail) {
            thread_set_event(c->idle);
            c->sleeping = 1;
            if ((c->rq.head == c->rq.tail) && c->run)
                thread_wait_event(c->wake, 2);
            c->sleeping = 0;
            thread_reset_event(c->wake);
            continue;
        }
        {
            tri_job_t *j = &c->q[h & (RQ_SIZE - 1)];

            draw_triangle_exec(&c->slot[j->slot], j->v[0], j->v[1], j->v[2]);
        }
        c->rq.head = h + 1;
        if (c->waiting)
            thread_set_event(c->idle);
    }
    thread_set_event(c->idle);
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
    while (c->rq.head != c->rq.tail) {
        thread_reset_event(c->idle);
        if (c->rq.head == c->rq.tail)
            break;
        if (c->sleeping)
            thread_set_event(c->wake);
        thread_wait_event(c->idle, 1);
    }
}

/* Wait until queued job number job has been drawn (not for the whole
   queue to drain). */
static void
wait_job(render_ctx_t *c, int job)
{
    if (!c->threaded)
        return;
    c->waiting = 1;
    while ((int) (c->rq.head - job) <= 0) {
        thread_reset_event(c->idle);
        if ((int) (c->rq.head - job) > 0)
            break;
        if (c->sleeping)
            thread_set_event(c->wake);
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
        c->slot[n].hdisp      = dev->svga.hdisp;
        c->slot_used[n]       = 0;
        c->cur                = n;
        dev->s3d.raster_valid = 1;
    }
    return c->cur;
}

static void
draw_triangle(savage_t *dev, const float *v0, const float *v1, const float *v2)
{
    render_ctx_t *c  = (render_ctx_t *) dev->s3d.raster;
    int           sl = raster_get(dev);
    tri_job_t    *j;
    int           t;


    if (!c->threaded) {
        draw_triangle_exec(&c->slot[sl], v0, v1, v2);
        return;
    }
    if ((c->rq.tail - c->rq.head) >= RQ_SIZE)
        s3_savage_3d_wait_idle(dev);

    t       = c->rq.tail;
    j       = &c->q[t & (RQ_SIZE - 1)];
    j->slot = sl;
    memcpy(j->v[0], v0, sizeof(j->v[0]));
    memcpy(j->v[1], v1, sizeof(j->v[1]));
    memcpy(j->v[2], v2, sizeof(j->v[2]));
    c->slot_job[sl]  = t;
    c->slot_used[sl] = 1;
    c->rq.tail          = t + 1;
    if (c->sleeping)
        thread_set_event(c->wake);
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

static inline void
interp_step(double *at, const double *dt)
{
    for (int k = V_Z; k < V_N; k++)
        at[k] += dt[k];
}

static void
draw_triangle_exec(raster_t *r, const float *v0, const float *v1, const float *v2)
{
    const float *v[3] = { v0, v1, v2 };
    float        area;
    float        sgn;
    float        attr[3][V_N];
    float        pl[V_N][3]; /* plane: value at (0,0), d/dx, d/dy */
    float        ex[3][3];   /* edge functions: value at (0,0), d/dx, d/dy */
    double       at[V_N];    /* attributes at the current pixel */
    double       dt[V_N];    /* and their step per pixel */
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

    area = (v1[V_X] - v0[V_X]) * (v2[V_Y] - v0[V_Y]) - (v2[V_X] - v0[V_X]) * (v1[V_Y] - v0[V_Y]);
    if (fabsf(area) < 1e-6f)
        return;
    if ((r->cull == 2) && (area > 0.0f))
        return;
    if ((r->cull == 3) && (area < 0.0f))
        return;
    sgn = (area < 0.0f) ? -1.0f : 1.0f;
    /* Texture memory may change between triangles: start the texel caches
       afresh. */
    if (!++r->tri_gen) {
        memset(r->dxt_gen, 0, sizeof(r->dxt_gen));
        memset(r->row_gen, 0, sizeof(r->row_gen));
        r->tri_gen = 1;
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

    need_spec = r->spec;
    need_fog  = r->fog_en && r->fog_vertex;
    need_t0   = r->tex[0].enabled;
    need_t1   = r->tex[1].enabled;

    /* Attribute planes. */
    dx1 = v1[V_X] - v0[V_X];
    dy1 = v1[V_Y] - v0[V_Y];
    dx2 = v2[V_X] - v0[V_X];
    dy2 = v2[V_Y] - v0[V_Y];
    for (int k = V_Z; k < V_N; k++) {
        float d1 = attr[1][k] - attr[0][k];
        float d2 = attr[2][k] - attr[0][k];
        float fx = (d1 * dy2 - d2 * dy1) / area;
        float fy = (d2 * dx1 - d1 * dx2) / area;

        pl[k][1] = fx;
        pl[k][2] = fy;
        pl[k][0] = attr[0][k] - fx * v0[V_X] - fy * v0[V_Y];
    }
    /* Z is interpolated linearly (not divided by W'). */
    {
        float d1 = v1[V_Z] - v0[V_Z];
        float d2 = v2[V_Z] - v0[V_Z];
        float fx = (d1 * dy2 - d2 * dy1) / area;
        float fy = (d2 * dx1 - d1 * dx2) / area;

        pl[V_Z][1] = fx;
        pl[V_Z][2] = fy;
        pl[V_Z][0] = v0[V_Z] - fx * v0[V_X] - fy * v0[V_Y];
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

    for (int y = y0; y < y1; y++) {
        float py = (float) y;
        float lo = (float) x0;
        float hi = (float) x1;
        int   xs;
        int   xe;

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

            for (int k = V_Z; k < V_N; k++) {
                at[k] = (double) pl[k][0] + (double) pl[k][1] * px0 + (double) pl[k][2] * (double) py;
                dt[k] = pl[k][1];
            }
        }

        for (int x = xs; x < xe; x++, interp_step(at, dt)) {
            float rhw;
            float inv;
            float z;
            int   c[4];
            int   diff[4];
            int   spec[3] = { 0, 0, 0 };
            int   fog     = 255;

#define PL(k) ((float) at[k])
            rhw = PL(V_W);
            if (rhw <= 0.0f)
                rhw = 1e-6f;
            inv = 1.0f / rhw;
            z   = PL(V_Z);
            if (r->w_buffer)
                z = 1.0f - rhw;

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
                float    lod   = r->tex[0].mipmap ? pixel_lod(r, &r->tex[0], pl[V_U0], pl[V_V0], pl[V_W], u, vv, rhw) : 0.0f;
                uint32_t texel = tex_sample(r, &r->tex[0], u, vv, lod);

                if (r->tex[0].xpr && (texel == r->tex[0].xpr_key))
                    continue;
                apply_texture_fast(r, &r->tex[0], texel, diff, c);
            }
            if (need_t1) {
                float    u     = PL(V_U1) * inv;
                float    vv    = PL(V_V1) * inv;
                float    lod   = r->tex[1].mipmap ? pixel_lod(r, &r->tex[1], pl[V_U1], pl[V_V1], pl[V_W], u, vv, rhw) : 0.0f;
                uint32_t texel = tex_sample(r, &r->tex[1], u, vv, lod);

                apply_texture_fast(r, &r->tex[1], texel, diff, c);
            }
#undef PL

            plot(r, x, y, z, c, spec, fog);
        }
    }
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

    memset(out, 0, sizeof(float) * V_N);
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
    if (idx == R_VERTBUFADDR)
        return;
    if ((old != val) || (idx == R_TEXPALADDR))
        dev->s3d.raster_valid = 0;
}

void
s3_savage_3d_prim_begin(savage_t *dev, uint32_t cmd)
{
    savage_s3d_t *s = &dev->s3d;
    int           type;

    s->prim_cmd   = cmd;
    s->indexed    = ((cmd >> 24) & 0xf8) == 0x88;
    s->prim_skip  = cmd & 0xff;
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
    if (s->vtx_dw >= vtx_size(s->prim_skip)) {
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
    int           size   = vtx_size(s->prim_skip);
    uint32_t      addr   = (vb & ~7) + idx * size * 4;
    uint32_t      raw[10];
    float         v[V_N];

    for (int i = 0; i < size; i++) {
        if (vb & 3)
            raw[i] = mem_readl_phys(addr + i * 4);
        else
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

    s3_savage_3d_reset(dev);
    c               = (render_ctx_t *) calloc(1, sizeof(render_ctx_t));
    dev->s3d.raster = c;
    c->q            = (tri_job_t *) calloc(RQ_SIZE, sizeof(tri_job_t));
    c->wake         = thread_create_event();
    c->idle         = thread_create_event();
    c->run          = 1;
    c->thread       = thread_create(render_thread, c);
    c->threaded     = (c->thread != NULL);
    dev->rq         = c->threaded ? &c->rq : NULL;
}

void
s3_savage_3d_close(savage_t *dev)
{
    render_ctx_t *c = (render_ctx_t *) dev->s3d.raster;

    if (!c)
        return;
    if (c->thread) {
        s3_savage_3d_wait_idle(dev);
        c->run = 0;
        thread_set_event(c->wake);
        thread_wait(c->thread);
    }
    thread_destroy_event(c->wake);
    thread_destroy_event(c->idle);
    free(c->q);
    free(c);
    dev->s3d.raster = NULL;
    dev->rq         = NULL;
}
