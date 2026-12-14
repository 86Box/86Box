/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          S3 Savage4 legacy graphics engine.
 *
 *          The Savage4 keeps the 8514/A-derived S3 engine of the Trio
 *          and Vision families. It is programmed through the packed
 *          MMIO registers at 8100h-8163h (and their 48100h alias) or
 *          the classic I/O ports 82E8h-D2E8h, with CPU pixel data going
 *          through MMIO 0000h-7FFFh or port E2E8h. The S3 Windows 3.1
 *          driver draws with it.
 *
 *          Geometry comes from CR50 (screen width and pixel size), or
 *          from the global bitmap descriptor when CR50 selects it.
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
#include <wchar.h>
#include <stdbool.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/io.h>
#include <86box/timer.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/device.h>
#include <86box/plat.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/vid_s3_savage.h>

#ifdef ENABLE_S3_SAVAGE_LEGACY_LOG
int s3_savage_legacy_do_log = ENABLE_S3_SAVAGE_LEGACY_LOG;

static void
s3_savage_legacy_log(const char *fmt, ...)
{
    va_list ap;

    if (s3_savage_legacy_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define s3_savage_legacy_log(fmt, ...)
#endif

#define PIX_CNTL  multifunc[0xa]
#define MULT_MISC multifunc[0xe]

enum {
    LEG_NOP     = 0,
    LEG_LINE    = 1,
    LEG_RECT    = 2,
    LEG_POLY    = 3,
    LEG_BLIT    = 6,
    LEG_PATTERN = 7
};

typedef struct leg_geom_t {
    uint32_t base;
    uint32_t pitch; /* bytes */
    int      bpb;   /* bytes per pixel */
} leg_geom_t;

static void
leg_geometry(savage_t *dev, leg_geom_t *g)
{
    svga_t  *svga  = &dev->svga;
    uint8_t  cr50  = svga->crtc[0x50];
    uint32_t width = 1024;

    if ((cr50 & 0xc1) == 0xc1) {
        uint32_t hi  = dev->eng.gbd_hi;
        int      bpp = (hi >> 16) & 0xff;

        g->bpb   = (bpp + 7) >> 3;
        if (!g->bpb || g->bpb > 4)
            g->bpb = 1;
        g->pitch = (hi & 0xfff0) * g->bpb;
        g->base  = dev->eng.gbd_lo;
        if (!g->pitch)
            g->pitch = svga->rowoffset << 3;
        return;
    }

    switch (cr50 & 0xc1) {
        case 0x00:
            width = 1024;
            break;
        case 0x01:
            width = 1152;
            break;
        case 0x40:
            width = 640;
            break;
        case 0x41:
            width = 2048;
            break;
        case 0x80:
            width = 800;
            break;
        case 0x81:
            width = 1600;
            break;
        case 0xc0:
            width = 1280;
            break;
        default:
            break;
    }
    switch ((cr50 >> 4) & 3) {
        case 0:
            g->bpb = 1;
            break;
        case 1:
            g->bpb = 2;
            break;
        case 2:
            g->bpb = 3;
            break;
        default:
            g->bpb = 4;
            break;
    }
    g->pitch = width * g->bpb;
    g->base  = 0;
}

static inline uint32_t
leg_read(savage_t *dev, const leg_geom_t *g, uint32_t base, int x, int y)
{
    uint32_t a    = (base + y * g->pitch + x * g->bpb) & dev->vram_mask;
    uint8_t *vram = dev->svga.vram;

    switch (g->bpb) {
        case 1:
            return vram[a];
        case 2:
            return vram[a] | (vram[(a + 1) & dev->vram_mask] << 8);
        case 3:
            return vram[a] | (vram[(a + 1) & dev->vram_mask] << 8) | (vram[(a + 2) & dev->vram_mask] << 16);
        default:
            return vram[a] | (vram[(a + 1) & dev->vram_mask] << 8) |
                   (vram[(a + 2) & dev->vram_mask] << 16) | ((uint32_t) vram[(a + 3) & dev->vram_mask] << 24);
    }
}

static inline void
leg_write(savage_t *dev, const leg_geom_t *g, uint32_t base, int x, int y, uint32_t v)
{
    uint32_t a    = (base + y * g->pitch + x * g->bpb) & dev->vram_mask;
    uint8_t *vram = dev->svga.vram;

    for (int i = 0; i < g->bpb; i++)
        vram[(a + i) & dev->vram_mask] = v >> (i * 8);
    dev->svga.changedvram[a >> 12] = dev->svga.monitor->mon_changeframecount;
}

static inline uint32_t
leg_mix(int fn, uint32_t S, uint32_t D)
{
    switch (fn & 0xf) {
        case 0x0:
            return ~D;
        case 0x1:
            return 0;
        case 0x2:
            return ~0;
        case 0x3:
            return D;
        case 0x4:
            return ~S;
        case 0x5:
            return S ^ D;
        case 0x6:
            return ~(S ^ D);
        case 0x7:
            return S;
        case 0x8:
            return ~(S & D);
        case 0x9:
            return ~S | D;
        case 0xa:
            return S | ~D;
        case 0xb:
            return S | D;
        case 0xc:
            return S & D;
        case 0xd:
            return S & ~D;
        case 0xe:
            return ~S & D;
        default:
            return ~(S | D);
    }
}

static inline uint32_t
leg_pixmask(int bpb)
{
    return (bpb >= 4) ? 0xffffffff : ((1u << (bpb * 8)) - 1);
}

/* Draw one pixel with the current mixes. fg selects the foreground mix;
   cpu is the CPU color for mix source 2; src the display memory source
   for mix source 3. */
static void
leg_plot(savage_t *dev, const leg_geom_t *g, int x, int y, int fg, uint32_t cpu, uint32_t src)
{
    savage_legacy_t *l    = &dev->leg;
    uint8_t          mix  = fg ? l->frgd_mix : l->bkgd_mix;
    uint32_t         mask = leg_pixmask(g->bpb);
    uint32_t         S;
    uint32_t         D;
    uint32_t         R;
    int              clip_t = l->multifunc[1] & 0xfff;
    int              clip_l = l->multifunc[2] & 0xfff;
    int              clip_b = l->multifunc[3] & 0xfff;
    int              clip_r = l->multifunc[4] & 0xfff;

    x &= 0xfff;
    y &= 0xfff;
    if ((x < clip_l) || (x > clip_r) || (y < clip_t) || (y > clip_b))
        return;

    switch ((mix >> 5) & 3) {
        case 0:
            S = l->bkgd_color;
            break;
        case 1:
            S = l->frgd_color;
            break;
        case 2:
            S = cpu;
            break;
        default:
            S = src;
            break;
    }
    S &= mask;

    if (l->MULT_MISC & 0x100) {
        uint32_t cmp = l->color_cmp & mask;

        if (l->MULT_MISC & 0x80) {
            if (S != cmp)
                return;
        } else if (S == cmp)
            return;
    }

    /* Mixes 1, 2, 4 and 7 (0, 1, ~S, S) ignore the destination: with the
       whole pixel writable, it is not read. */
    if (((0x96u >> (mix & 0xf)) & 1) && ((l->wrt_mask & mask) == mask)) {
        leg_write(dev, g, g->base, x, y, leg_mix(mix, S, 0) & mask);
        return;
    }
    D = leg_read(dev, g, g->base, x, y);
    R = leg_mix(mix, S, D);
    R = (R & l->wrt_mask) | (D & ~l->wrt_mask);
    leg_write(dev, g, g->base, x, y, R & mask);
}

/* ------------------------------------------------------------------ */
/* Operation state machine                                             */
/* ------------------------------------------------------------------ */

static inline int
leg_xdir(const savage_legacy_t *l)
{
    return (l->cmd & 0x20) ? 1 : -1;
}

static inline int
leg_ydir(const savage_legacy_t *l)
{
    return (l->cmd & 0x80) ? 1 : -1;
}

/* Advance one pixel of a rectangle-shaped operation. Returns 1 at the end
   of a row, 2 when the whole operation is done. */
static int
leg_advance_rect(savage_legacy_t *l)
{
    int w = (l->maj_axis_pcnt & 0xfff) + 1;

    l->cx += leg_xdir(l);
    l->dx += leg_xdir(l);
    if (--l->sx > 0)
        return 0;

    l->sx = w;
    l->cx -= w * leg_xdir(l);
    l->dx -= w * leg_xdir(l);
    l->cy += leg_ydir(l);
    l->dy += leg_ydir(l);
    if (--l->sy <= 0) {
        l->busy = 0;
        return 2;
    }
    return 1;
}

/* Source pixel for the display-memory mix source. */
static uint32_t
leg_source(savage_t *dev, const leg_geom_t *g, int op)
{
    savage_legacy_t *l = &dev->leg;

    if (op == LEG_BLIT)
        return leg_read(dev, g, g->base, l->cx & 0xfff, l->cy & 0xfff);
    if (op == LEG_PATTERN) {
        int px = (l->pattern_base & 0xfff) + (l->dx & 7);
        int py = (l->pattern_base >> 16) + (l->dy & 7);

        return leg_read(dev, g, g->base, px, py);
    }
    return 0;
}

/* One pixel of a rectangle / blit / pattern operation. */
static int
leg_rect_pixel(savage_t *dev, const leg_geom_t *g, int fg, uint32_t cpu, int have_mix)
{
    savage_legacy_t *l   = &dev->leg;
    int              op  = l->cmd >> 13;
    uint32_t         src = leg_source(dev, g, op);
    int              x   = (op == LEG_RECT) ? l->cx : l->dx;
    int              y   = (op == LEG_RECT) ? l->cy : l->dy;

    if (!have_mix) {
        if ((l->PIX_CNTL & 0xc0) == 0xc0) {
            uint32_t rm = l->rd_mask & leg_pixmask(g->bpb);

            fg = ((src & rm) == rm);
        } else
            fg = 1;
    }

    if (l->cmd & 0x10)
        leg_plot(dev, g, x, y, fg, cpu, src);

    return leg_advance_rect(l);
}

/* Bresenham / radial line: one pixel. Returns 2 when done. */
static int
leg_line_pixel(savage_t *dev, const leg_geom_t *g, int fg, uint32_t cpu)
{
    savage_legacy_t *l    = &dev->leg;
    int              last = (l->sy == 0);

    if ((l->cmd & 0x10) && !(last && (l->cmd & 0x04)))
        leg_plot(dev, g, l->cx, l->cy, fg, cpu, 0);

    if (last) {
        l->cur_x = l->cx & 0xfff;
        l->cur_y = l->cy & 0xfff;
        l->busy  = 0;
        return 2;
    }

    if (l->cmd & 0x08) {
        /* Radial: direction in bits 7:5, 45 degree steps. */
        switch (l->cmd & 0xe0) {
            case 0x00:
                l->cx++;
                break;
            case 0x20:
                l->cx++;
                l->cy--;
                break;
            case 0x40:
                l->cy--;
                break;
            case 0x60:
                l->cx--;
                l->cy--;
                break;
            case 0x80:
                l->cx--;
                break;
            case 0xa0:
                l->cx--;
                l->cy++;
                break;
            case 0xc0:
                l->cy++;
                break;
            default:
                l->cx++;
                l->cy++;
                break;
        }
    } else if (l->cmd & 0x40) {
        /* Y major. */
        l->cy += leg_ydir(l);
        if (l->err >= 0) {
            l->err += l->destx_distp;
            l->cx += leg_xdir(l);
        } else
            l->err += l->desty_axstp;
    } else {
        l->cx += leg_xdir(l);
        if (l->err >= 0) {
            l->err += l->destx_distp;
            l->cy += leg_ydir(l);
        } else
            l->err += l->desty_axstp;
    }
    l->err = (int16_t) l->err;
    l->sy--;
    l->cur_x = l->cx & 0xfff;
    l->cur_y = l->cy & 0xfff;
    l->err_term = l->err;
    return 0;
}

static int
leg_pixel(savage_t *dev, const leg_geom_t *g, int fg, uint32_t cpu, int have_mix)
{
    int op = dev->leg.cmd >> 13;

    if (op == LEG_LINE)
        return leg_line_pixel(dev, g, have_mix ? fg : 1, cpu);
    return leg_rect_pixel(dev, g, fg, cpu, have_mix);
}

/* Polygon fill solid (Trio64 command 3): spans between two edges, edge 1
   from (CUR_X, CUR_Y) to (DESTX, DESTY), edge 2 from (CUR_X2, CUR_Y2) to
   (DESTX2, DESTY2), one scanline per step until either edge ends. The edge
   positions carry over to the next command, so a driver only reloads the
   end point of the edge that finished. */
static void
leg_poly(savage_t *dev, const leg_geom_t *g)
{
    savage_legacy_t *l    = &dev->leg;
    int              y1   = l->cur_y & 0xfff;
    int              y2   = l->cur_y2 & 0xfff;
    int              end1 = l->desty_axstp & 0xfff;
    int              end2 = l->desty_axstp2 & 0xfff;
    int32_t          ex1  = (l->destx_distp & 0xfff) << 16;
    int32_t          ex2  = (l->destx_distp2 & 0xfff) << 16;
    int32_t          x1   = l->poly_x1;
    int32_t          x2   = l->poly_x2;
    int32_t          dx1  = (end1 > y1) ? (ex1 - x1) / (end1 - y1) : 0;
    int32_t          dx2  = (end2 > y2) ? (ex2 - x2) / (end2 - y2) : 0;

    while ((y1 < end1) && (y2 < end2)) {
        int xa = x1 >> 16;
        int xb = x2 >> 16;

        if (xa > xb) {
            int t = xa;

            xa = xb;
            xb = t;
        }
        if (l->cmd & 0x10) {
            for (int x = xa; x <= xb; x++)
                leg_plot(dev, g, x, y1, 1, 0, 0);
        }
        x1 += dx1;
        x2 += dx2;
        y1++;
        y2++;
    }
    if (y1 >= end1)
        x1 = ex1;
    if (y2 >= end2)
        x2 = ex2;

    l->poly_x1 = x1;
    l->poly_x2 = x2;
    l->cur_x   = (x1 >> 16) & 0xfff;
    l->cur_x2  = (x2 >> 16) & 0xfff;
    l->cur_y   = y1 & 0xfff;
    l->cur_y2  = y2 & 0xfff;
}

/* Rectangle fill with a constant colour (no CPU data, a mix of the
   foreground or background colour that ignores the destination, every
   pixel bit writable, no colour compare): every pixel inside the clip gets
   the same value, so whole clipped rows are filled at once. Leaves the
   registers as the pixel loop would. Returns 0 when it does not apply. */
static int
leg_fill_fast(savage_t *dev, const leg_geom_t *g)
{
    savage_legacy_t *l    = &dev->leg;
    uint8_t          mix  = l->frgd_mix;
    uint32_t         mask = leg_pixmask(g->bpb);
    int              w    = (l->maj_axis_pcnt & 0xfff) + 1;
    int              h    = (l->multifunc[0] & 0xfff) + 1;
    int              xd   = leg_xdir(l);
    int              yd   = leg_ydir(l);
    int              cl   = l->multifunc[2] & 0xfff;
    int              cr   = l->multifunc[4] & 0xfff;
    int              ct   = l->multifunc[1] & 0xfff;
    int              cb   = l->multifunc[3] & 0xfff;
    int              xlo;
    int              xhi;
    uint32_t         C;
    uint8_t         *vram = dev->svga.vram;

    if ((l->cmd & 0x100) || !(l->cmd & 0x10) || ((l->PIX_CNTL & 0xc0) == 0xc0) || (l->MULT_MISC & 0x100) ||
        (((mix >> 5) & 3) >= 2) || !((0x96u >> (mix & 0xf)) & 1) || ((l->wrt_mask & mask) != mask))
        return 0;
    /* Columns without wrapping at 4096. */
    xlo = (xd > 0) ? l->cx : (l->cx - w + 1);
    xhi = xlo + w - 1;
    if ((xlo < 0) || (xhi > 0xfff))
        return 0;
    if (xlo < cl)
        xlo = cl;
    if (xhi > cr)
        xhi = cr;

    C = leg_mix(mix, (((mix >> 5) & 3) ? l->frgd_color : l->bkgd_color) & mask, 0) & mask;
    for (int j = 0; (j < h) && (xlo <= xhi); j++) {
        int      y   = (l->cy + j * yd) & 0xfff;
        uint32_t a   = (g->base + y * g->pitch + xlo * g->bpb) & dev->vram_mask;
        uint32_t len = (uint32_t) (xhi - xlo + 1) * g->bpb;

        if ((y < ct) || (y > cb))
            continue;
        if ((a + len - 1) <= dev->vram_mask) {
            for (uint32_t o = 0; o < len; o += g->bpb)
                for (int i = 0; i < g->bpb; i++)
                    vram[a + o + i] = C >> (i * 8);
            /* The pages of the pixels' first bytes, as leg_write() marks. */
            for (uint32_t pg = a >> 12; pg <= ((a + len - g->bpb) >> 12); pg++)
                dev->svga.changedvram[pg] = dev->svga.monitor->mon_changeframecount;
        } else {
            for (int x = xlo; x <= xhi; x++)
                leg_write(dev, g, g->base, x, y, C);
        }
    }

    l->cy += h * yd;
    l->dy += h * yd;
    l->sx   = w;
    l->sy   = 0;
    l->busy = 0;
    return 1;
}

static void
leg_start(savage_t *dev)
{
    savage_legacy_t *l  = &dev->leg;
    int              op = l->cmd >> 13;
    leg_geom_t       g;

    s3_savage_engine_sync(dev);

    leg_geometry(dev, &g);
    l->ops++;

    s3_savage_legacy_log("Savage4 legacy: cmd=%04X pix=%04X mix=%02X/%02X fg=%08X bg=%08X cur=%d,%d dst=%d,%d "
                             "w=%d h=%d err=%d k=%d/%d clip=%d,%d-%d,%d wm=%08X geom=%08X/%d/%d misc=%04X\n",
                             l->cmd, l->PIX_CNTL, l->frgd_mix, l->bkgd_mix, l->frgd_color, l->bkgd_color,
                             l->cur_x, l->cur_y, l->destx_distp, l->desty_axstp,
                             l->maj_axis_pcnt, l->multifunc[0], l->err_term, l->desty_axstp, l->destx_distp,
                             l->multifunc[2], l->multifunc[1], l->multifunc[4], l->multifunc[3], l->wrt_mask,
                             g.base, g.pitch, g.bpb, l->MULT_MISC);

    switch (op) {
        case LEG_LINE:
            l->cx  = l->cur_x & 0xfff;
            l->cy  = l->cur_y & 0xfff;
            l->sy  = l->maj_axis_pcnt & 0xfff;
            l->err = l->err_term;
            break;

        case LEG_RECT:
            l->cx = l->cur_x & 0xfff;
            l->cy = l->cur_y & 0xfff;
            l->dx = l->cx;
            l->dy = l->cy;
            l->sx = (l->maj_axis_pcnt & 0xfff) + 1;
            l->sy = (l->multifunc[0] & 0xfff) + 1;
            break;

        case LEG_BLIT:
        case LEG_PATTERN:
            l->cx = l->cur_x & 0xfff;
            l->cy = l->cur_y & 0xfff;
            l->dx = l->destx_distp & 0xfff;
            l->dy = l->desty_axstp & 0xfff;
            l->sx = (l->maj_axis_pcnt & 0xfff) + 1;
            l->sy = (l->multifunc[0] & 0xfff) + 1;
            l->pattern_base = (l->cx & 0xfff) | ((l->cy & 0xfff) << 16);
            break;

        case LEG_NOP:
            l->busy = 0;
            return;

        case LEG_POLY:
            leg_poly(dev, &g);
            l->busy = 0;
            return;

        default:
            s3_savage_legacy_log("Savage4 legacy: unsupported command %04X\n", l->cmd);
            l->busy = 0;
            return;
    }

    l->busy = 1;
    if (l->cmd & 0x100)
        return; /* wait for CPU data */

    if ((op == LEG_RECT) && leg_fill_fast(dev, &g)) {
        l->cur_x = l->cx & 0xfff;
        l->cur_y = l->cy & 0xfff;
        return;
    }

    while (l->busy) {
        if (leg_pixel(dev, &g, 1, 0, 0) == 2)
            break;
    }

    if (op == LEG_RECT) {
        l->cur_x = l->cx & 0xfff;
        l->cur_y = l->cy & 0xfff;
    }
}

static void
leg_short_stroke(savage_t *dev, uint8_t ssv)
{
    savage_legacy_t *l = &dev->leg;
    leg_geom_t       g;
    uint16_t         cmd = l->cmd;

    if (!ssv)
        return;
    s3_savage_engine_sync(dev);
    leg_geometry(dev, &g);
    l->cmd = (cmd & ~0xf8) | 0x08 | (ssv & 0xe0) | ((ssv & 0x10) ? 0x10 : 0);
    l->cmd = (l->cmd & 0x1fff) | (LEG_LINE << 13);
    l->cx  = l->cur_x;
    l->cy  = l->cur_y;
    l->sy  = ssv & 0x0f;
    l->busy = 1;
    while (leg_line_pixel(dev, &g, 1, 0) != 2)
        ;
    l->cmd = cmd;
}

/* ------------------------------------------------------------------ */
/* CPU pixel data                                                      */
/* ------------------------------------------------------------------ */

void
s3_savage_legacy_pixtrans(savage_t *dev, uint32_t val, int len)
{
    savage_legacy_t *l = &dev->leg;
    leg_geom_t       g;
    int              mono;
    int              bits = len * 8;
    int              bus;

    if (!l->busy || !(l->cmd & 0x100))
        return;

    s3_savage_engine_sync(dev);
    leg_geometry(dev, &g);
    mono = ((l->PIX_CNTL & 0xc0) == 0x80) || (l->cmd & 0x02);
    if (((l->frgd_mix & 0x60) == 0x40) && ((l->bkgd_mix & 0x60) == 0x40))
        mono = 0;

    /* Bus width in bits from CMD[10:9]. */
    switch (l->cmd & 0x600) {
        case 0x000:
            bus = 8;
            break;
        case 0x200:
            bus = 16;
            break;
        default:
            bus = 32;
            break;
    }
    if (bus > bits)
        bus = bits;

    if (mono) {
        /* Mono data is split into units consumed MSB first; a row ending
           inside a unit discards the rest of that unit only. The unit
           size and byte order follow CMD[10:9] and CMD[12] as on the
           Trio/Vision engines. */
        uint32_t units[4];
        int      unit_bits;
        int      nunits = 0;

        switch (l->cmd & 0x600) {
            case 0x000: /* 8-bit: low byte of each 16-bit word */
                unit_bits = 8;
                for (int w = 0; w < len; w += 2) {
                    uint16_t d = val >> (w * 8);

                    if (l->cmd & 0x1000)
                        d = (d >> 8) | (d << 8);
                    units[nunits++] = d & 0xff;
                }
                break;
            case 0x200: /* 16-bit */
                unit_bits = 16;
                for (int w = 0; w < len; w += 2) {
                    uint16_t d = val >> (w * 8);

                    if (len == 1)
                        d = val & 0xff;
                    if (l->cmd & 0x1000)
                        d = (d >> 8) | (d << 8);
                    units[nunits++] = d;
                }
                break;
            case 0x400: /* 32-bit */
                unit_bits = 32;
                if (len == 4) {
                    uint32_t d = val;

                    if (l->cmd & 0x1000)
                        d = ((d >> 24) & 0xff) | ((d >> 8) & 0xff00) | ((d & 0xff00) << 8) | ((d & 0xff) << 24);
                    units[nunits++] = d;
                } else {
                    uint32_t d = val & 0xffff;

                    if (l->cmd & 0x1000)
                        d = ((d >> 8) & 0xff) | ((d & 0xff) << 8);
                    units[nunits++] = d | (d << 16);
                }
                break;
            default: /* 0x600: byte packed */
                unit_bits = 8;
                if (len == 4) {
                    uint32_t d = val;

                    if (l->cmd & 0x1000)
                        d = ((d >> 24) & 0xff) | ((d >> 8) & 0xff00) | ((d & 0xff00) << 8) | ((d & 0xff) << 24);
                    units[nunits++] = (d >> 24) & 0xff;
                    units[nunits++] = (d >> 16) & 0xff;
                    units[nunits++] = (d >> 8) & 0xff;
                    units[nunits++] = d & 0xff;
                } else if (len == 2) {
                    uint16_t d = val;

                    if (l->cmd & 0x1000)
                        d = (d >> 8) | (d << 8);
                    units[nunits++] = (d >> 8) & 0xff;
                    units[nunits++] = d & 0xff;
                } else
                    units[nunits++] = val & 0xff;
                break;
        }
        (void) bus;

        for (int u = 0; u < nunits; u++) {
            for (int b = unit_bits - 1; b >= 0; b--) {
                int r = leg_pixel(dev, &g, (units[u] >> b) & 1, 0, 1);

                if (r == 2)
                    return;
                if (r)
                    break; /* end of row: rest of this unit is discarded */
            }
        }
    } else {
        /* Color data: little-endian pixels. */
        int n = len / g.bpb;

        if (!n)
            n = 1;
        for (int i = 0; i < n; i++) {
            uint32_t c = (g.bpb >= 4) ? val : ((val >> (i * g.bpb * 8)) & leg_pixmask(g.bpb));
            int      r = leg_pixel(dev, &g, 1, c, 0);

            if (r)
                return;
        }
    }
}

/* Reading the pixel transfer register during a rectangle command with
   CMD bit 0 (write) clear returns the rectangle's pixels, packed little
   endian, in the command's direction. */
uint32_t
s3_savage_legacy_pixtrans_read(savage_t *dev, int len)
{
    savage_legacy_t *l   = &dev->leg;
    uint32_t         val = 0;
    leg_geom_t       g;
    int              n;

    if (!l->busy || !(l->cmd & 0x100) || (l->cmd & 0x01))
        return 0xffffffff;

    s3_savage_engine_sync(dev);
    leg_geometry(dev, &g);
    n = len / g.bpb;
    if (!n)
        n = 1;
    for (int i = 0; i < n; i++) {
        int      op = l->cmd >> 13;
        int      x  = (op == LEG_RECT) ? l->cx : l->dx;
        int      y  = (op == LEG_RECT) ? l->cy : l->dy;
        uint32_t v  = leg_read(dev, &g, g.base, x & 0xfff, y & 0xfff) & leg_pixmask(g.bpb);

        val |= (g.bpb >= 4) ? v : (v << (i * g.bpb * 8));
        if (leg_advance_rect(l) == 2)
            break;
    }
    return val;
}

/* ------------------------------------------------------------------ */
/* Registers                                                           */
/* ------------------------------------------------------------------ */

static void
leg_write16(savage_t *dev, uint32_t addr, uint16_t val)
{
    savage_legacy_t *l = &dev->leg;

    switch (addr) {
        case 0x8100:
            l->cur_y = val & 0xfff;
            break;
        case 0x8102:
            l->cur_x   = val & 0xfff;
            l->poly_x1 = l->cur_x << 16;
            break;
        case 0x8104:
            l->cur_y2 = val & 0xfff;
            break;
        case 0x8106:
            l->cur_x2  = val & 0xfff;
            l->poly_x2 = l->cur_x2 << 16;
            break;
        case 0x8108:
            l->desty_axstp = val & 0x3fff;
            if (val & 0x2000)
                l->desty_axstp |= ~0x3fff;
            break;
        case 0x810a:
            l->destx_distp = val & 0x3fff;
            if (val & 0x2000)
                l->destx_distp |= ~0x3fff;
            break;
        case 0x810c:
            l->desty_axstp2 = val;
            break;
        case 0x810e:
            l->destx_distp2 = val;
            break;
        case 0x8110:
            l->err_term = val & 0x3fff;
            if (val & 0x2000)
                l->err_term |= ~0x3fff;
            break;
        case 0x8112:
            l->err_term2 = val;
            break;
        case 0x8118:
            l->cmd = val;
            leg_start(dev);
            break;
        case 0x811a:
            l->cmd2 = val;
            break;
        case 0x811c:
            l->short_stroke = val;
            leg_short_stroke(dev, val & 0xff);
            leg_short_stroke(dev, val >> 8);
            break;
        case 0x8120:
            l->bkgd_color = (l->bkgd_color & 0xffff0000) | val;
            break;
        case 0x8122:
            l->bkgd_color = (l->bkgd_color & 0x0000ffff) | (val << 16);
            break;
        case 0x8124:
            l->frgd_color = (l->frgd_color & 0xffff0000) | val;
            break;
        case 0x8126:
            l->frgd_color = (l->frgd_color & 0x0000ffff) | (val << 16);
            break;
        case 0x8128:
            l->wrt_mask = (l->wrt_mask & 0xffff0000) | val;
            dev->eng.write_mask = l->wrt_mask;
            break;
        case 0x812a:
            l->wrt_mask = (l->wrt_mask & 0x0000ffff) | (val << 16);
            dev->eng.write_mask = l->wrt_mask;
            break;
        case 0x812c:
            l->rd_mask = (l->rd_mask & 0xffff0000) | val;
            dev->eng.read_mask = l->rd_mask;
            break;
        case 0x812e:
            l->rd_mask = (l->rd_mask & 0x0000ffff) | (val << 16);
            dev->eng.read_mask = l->rd_mask;
            break;
        case 0x8130:
            l->color_cmp = (l->color_cmp & 0xffff0000) | val;
            break;
        case 0x8132:
            l->color_cmp = (l->color_cmp & 0x0000ffff) | (val << 16);
            break;
        case 0x8134:
            l->bkgd_mix = val & 0xff;
            break;
        case 0x8136:
            l->frgd_mix = val & 0xff;
            break;
        case 0x8138:
            l->multifunc[1] = val & 0xfff;
            break;
        case 0x813a:
            l->multifunc[2] = val & 0xfff;
            break;
        case 0x813c:
            l->multifunc[3] = val & 0xfff;
            break;
        case 0x813e:
            l->multifunc[4] = val & 0xfff;
            break;
        case 0x8140:
            l->multifunc[0xa] = val & 0xfff;
            break;
        case 0x8142:
            l->multifunc[0xd] = val & 0xfff;
            break;
        case 0x8144:
            l->multifunc[0xe] = val & 0xfff;
            break;
        case 0x8146:
            l->multifunc[0xf] = val & 0xfff;
            break;
        case 0x8148:
            l->multifunc[0] = val & 0xfff;
            break;
        case 0x814a:
            l->maj_axis_pcnt = val & 0xfff;
            break;
        case 0x814c:
            l->maj_axis_pcnt2 = val & 0xfff;
            break;
        case 0x8150:
            l->ropmix = val;
            break;
        case 0x8154:
            l->destx_distp = val & 0x3fff;
            break;
        case 0x8156:
            l->maj_axis_pcnt = val & 0xfff;
            break;
        case 0x8160:
            l->pat_bg = (l->pat_bg & 0xffff0000) | val;
            break;
        case 0x8162:
            l->pat_bg = (l->pat_bg & 0x0000ffff) | (val << 16);
            break;
        default:
            break;
    }
}

static uint16_t
leg_read16(savage_t *dev, uint32_t addr)
{
    savage_legacy_t *l = &dev->leg;

    switch (addr) {
        case 0x8100:
            return l->cur_y;
        case 0x8102:
            return l->cur_x;
        case 0x8104:
            return l->cur_y2;
        case 0x8106:
            return l->cur_x2;
        case 0x8108:
            return l->desty_axstp;
        case 0x810a:
            return l->destx_distp;
        case 0x8110:
            return l->err_term;
        case 0x8118:
            /* GP_STAT: engine idle, FIFO empty. */
            return l->busy ? 0x0200 : 0x0000;
        case 0x811a:
            return l->cmd2;
        case 0x8120:
            return l->bkgd_color;
        case 0x8122:
            return l->bkgd_color >> 16;
        case 0x8124:
            return l->frgd_color;
        case 0x8126:
            return l->frgd_color >> 16;
        case 0x8128:
            return l->wrt_mask;
        case 0x812a:
            return l->wrt_mask >> 16;
        case 0x812c:
            return l->rd_mask;
        case 0x812e:
            return l->rd_mask >> 16;
        case 0x8130:
            return l->color_cmp;
        case 0x8132:
            return l->color_cmp >> 16;
        case 0x8134:
            return l->bkgd_mix;
        case 0x8136:
            return l->frgd_mix;
        case 0x8138:
            return l->multifunc[1];
        case 0x813a:
            return l->multifunc[2];
        case 0x813c:
            return l->multifunc[3];
        case 0x813e:
            return l->multifunc[4];
        case 0x8140:
            return l->multifunc[0xa];
        case 0x8142:
            return l->multifunc[0xd];
        case 0x8144:
            return l->multifunc[0xe];
        case 0x8146:
            return l->multifunc[0xf];
        case 0x8148:
            return l->multifunc[0];
        case 0x814a:
            return l->maj_axis_pcnt;
        case 0x8150:
            return l->ropmix;
        default:
            return 0;
    }
}

void
s3_savage_legacy_write(savage_t *dev, uint32_t addr, uint32_t val, int len)
{
    switch (len) {
        case 4:
            leg_write16(dev, addr & ~1, val & 0xffff);
            leg_write16(dev, (addr & ~1) + 2, val >> 16);
            break;
        case 2:
            leg_write16(dev, addr & ~1, val);
            break;
        default: {
            uint16_t old = leg_read16(dev, addr & ~1);

            if ((addr & ~1) == 0x8118) {
                /* The command starts on the write of its high byte. */
                if (addr & 1)
                    leg_write16(dev, 0x8118, (dev->leg.cmd & 0x00ff) | (val << 8));
                else
                    dev->leg.cmd = (dev->leg.cmd & 0xff00) | (val & 0xff);
                break;
            }
            if (addr & 1)
                old = (old & 0x00ff) | (val << 8);
            else
                old = (old & 0xff00) | (val & 0xff);
            leg_write16(dev, addr & ~1, old);
            break;
        }
    }
}

uint32_t
s3_savage_legacy_read(savage_t *dev, uint32_t addr, int len)
{
    uint32_t v = leg_read16(dev, addr & ~1);

    switch (len) {
        case 4:
            return v | (leg_read16(dev, (addr & ~1) + 2) << 16);
        case 2:
            return v;
        default:
            return (addr & 1) ? (v >> 8) : (v & 0xff);
    }
}

/* ------------------------------------------------------------------ */
/* I/O ports (enabled by CR40 bit 0)                                   */
/* ------------------------------------------------------------------ */

static uint32_t
leg_port_to_mmio(uint16_t port)
{
    switch (port & 0xfffe) {
        case 0x82e8:
            return 0x8100;
        case 0x86e8:
            return 0x8102;
        case 0x82ea:
            return 0x8104;
        case 0x86ea:
            return 0x8106;
        case 0x8ae8:
            return 0x8108;
        case 0x8ee8:
            return 0x810a;
        case 0x8aea:
            return 0x810c;
        case 0x8eea:
            return 0x810e;
        case 0x92e8:
            return 0x8110;
        case 0x92ea:
            return 0x8112;
        case 0x96e8:
            return 0x814a;
        case 0x96ea:
            return 0x814c;
        case 0x9ae8:
            return 0x8118;
        case 0x9aea:
            return 0x811a;
        case 0x9ee8:
            return 0x811c;
        case 0xa2e8:
            return 0x8120;
        case 0xa2ea:
            return 0x8122;
        case 0xa6e8:
            return 0x8124;
        case 0xa6ea:
            return 0x8126;
        case 0xaae8:
            return 0x8128;
        case 0xaaea:
            return 0x812a;
        case 0xaee8:
            return 0x812c;
        case 0xaeea:
            return 0x812e;
        case 0xb2e8:
            return 0x8130;
        case 0xb2ea:
            return 0x8132;
        case 0xb6e8:
            return 0x8134;
        case 0xbae8:
            return 0x8136;
        case 0xd2e8:
            return 0x8150;
        default:
            return 0;
    }
}

static void
leg_bee8_write(savage_t *dev, uint16_t val)
{
    savage_legacy_t *l   = &dev->leg;
    int              idx = val >> 12;

    l->multifunc[idx] = val & 0xfff;
}

static void
leg_port_outw(uint16_t port, uint16_t val, void *priv)
{
    savage_t *dev = (savage_t *) priv;
    uint32_t  a;

    if ((port & 0xfffe) == 0xbee8) {
        leg_bee8_write(dev, val);
        return;
    }
    if ((port & 0xfffc) == 0xe2e8) {
        s3_savage_legacy_pixtrans(dev, val, 2);
        return;
    }
    a = leg_port_to_mmio(port);
    if (a)
        leg_write16(dev, a, val);
}

static void
leg_port_outb(uint16_t port, uint8_t val, void *priv)
{
    savage_t *dev = (savage_t *) priv;
    uint32_t  a;

    if ((port & 0xfffe) == 0xbee8) {
        static uint8_t lo;

        if (!(port & 1))
            lo = val;
        else
            leg_bee8_write(dev, lo | (val << 8));
        return;
    }
    if ((port & 0xfffc) == 0xe2e8) {
        s3_savage_legacy_pixtrans(dev, val, 1);
        return;
    }
    a = leg_port_to_mmio(port & ~1);
    if (a)
        s3_savage_legacy_write(dev, a | (port & 1), val, 1);
}

static void
leg_port_outl(uint16_t port, uint32_t val, void *priv)
{
    savage_t *dev = (savage_t *) priv;

    if ((port & 0xfffc) == 0xe2e8) {
        s3_savage_legacy_pixtrans(dev, val, 4);
        return;
    }
    leg_port_outw(port, val & 0xffff, priv);
    leg_port_outw(port + 2, val >> 16, priv);
}

static uint16_t
leg_port_inw(uint16_t port, void *priv)
{
    savage_t *dev = (savage_t *) priv;
    uint32_t  a;

    if ((port & 0xfffe) == 0x9ae8)
        return dev->leg.busy ? 0x0200 : 0x0000;
    if ((port & 0xfffe) == 0x42e8)
        return dev->subsys_stat;
    if ((port & 0xfffe) == 0xbee8) {
        int idx = dev->leg.multifunc[0xf] & 0xf;

        return (idx << 12) | (dev->leg.multifunc[idx] & 0xfff);
    }
    if ((port & 0xfffc) == 0xe2e8)
        return s3_savage_legacy_pixtrans_read(dev, 2);
    a = leg_port_to_mmio(port);
    if (a)
        return leg_read16(dev, a);
    return 0xffff;
}

static uint8_t
leg_port_inb(uint16_t port, void *priv)
{
    uint16_t v = leg_port_inw(port & ~1, priv);

    return (port & 1) ? (v >> 8) : (v & 0xff);
}

static uint32_t
leg_port_inl(uint16_t port, void *priv)
{
    return leg_port_inw(port, priv) | (leg_port_inw(port + 2, priv) << 16);
}

static const uint16_t leg_ports[] = {
    0x82e8, 0x86e8, 0x8ae8, 0x8ee8, 0x92e8, 0x96e8, 0x9ae8, 0x9ee8,
    0xa2e8, 0xa6e8, 0xaae8, 0xaee8, 0xb2e8, 0xb6e8, 0xbae8, 0xbee8,
    0xd2e8, 0xe2e8
};

static void
leg_subsys_out(uint16_t port, uint8_t val, void *priv)
{
    savage_t *dev = (savage_t *) priv;

    if (port == 0x42e8)
        dev->subsys_stat &= ~(val & 0x7f);
    else if (port == 0x42e9)
        dev->subsys_cntl = val & 0x7f;
    else if (port == 0x4ae8)
        dev->advfunc_cntl = (dev->advfunc_cntl & ~0xff) | val;
    s3_savage_update_irqs(dev);
}

static uint8_t
leg_subsys_in(uint16_t port, void *priv)
{
    savage_t *dev = (savage_t *) priv;

    if (port == 0x42e8)
        return (dev->subsys_stat & 0x7f) | 0x80;
    if (port == 0x42e9)
        return 0x30; /* FIFO empty, engine idle */
    if (port == 0x4ae8)
        return dev->advfunc_cntl & 0xff;
    return 0xff;
}

void
s3_savage_legacy_io_set(savage_t *dev, int enable)
{
    if (dev->legacy_io == enable)
        return;
    for (unsigned i = 0; i < sizeof(leg_ports) / sizeof(leg_ports[0]); i++) {
        if (enable)
            io_sethandler(leg_ports[i], 4, leg_port_inb, leg_port_inw, leg_port_inl,
                          leg_port_outb, leg_port_outw, leg_port_outl, dev);
        else
            io_removehandler(leg_ports[i], 4, leg_port_inb, leg_port_inw, leg_port_inl,
                             leg_port_outb, leg_port_outw, leg_port_outl, dev);
    }
    if (enable) {
        io_sethandler(0x42e8, 2, leg_subsys_in, NULL, NULL, leg_subsys_out, NULL, NULL, dev);
        io_sethandler(0x4ae8, 1, leg_subsys_in, NULL, NULL, leg_subsys_out, NULL, NULL, dev);
    } else {
        io_removehandler(0x42e8, 2, leg_subsys_in, NULL, NULL, leg_subsys_out, NULL, NULL, dev);
        io_removehandler(0x4ae8, 1, leg_subsys_in, NULL, NULL, leg_subsys_out, NULL, NULL, dev);
    }
    dev->legacy_io = enable;
}

void
s3_savage_legacy_reset(savage_t *dev)
{
    savage_legacy_t *l = &dev->leg;

    memset(l, 0, sizeof(*l));
    l->wrt_mask     = 0xffffffff;
    l->rd_mask      = 0xffffffff;
    l->multifunc[3] = 0xfff;
    l->multifunc[4] = 0xfff;
}
