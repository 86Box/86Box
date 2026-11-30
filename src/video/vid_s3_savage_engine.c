/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          S3 Savage4 Burst Command Interface (BCI) graphics engine,
 *          tiled surfaces and streams processor.
 *
 *          The BCI accepts a stream of dwords written anywhere in
 *          MMIO 10000h-1FFFFh (or fetched by command DMA). Each command
 *          word is followed by parameters whose presence depends on the
 *          command fields; the order used here is the one the X.Org
 *          savage driver, Linux savagefb and the Linux savage DRM emit:
 *
 *            cmd, [src BD lo/hi], [dest BD lo/hi], [pat BD lo/hi],
 *            [clip LR | clip TL, BR], [fg], [bg], [src XY], [pat XY],
 *            dest XY, WH, then host data / mono pattern / color pattern.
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
#include "cpu.h"
#include <86box/io.h>
#include <86box/timer.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/rom.h>
#include <86box/device.h>
#include <86box/plat.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/vid_svga_render.h>
#include <86box/vid_s3_savage.h>

#ifdef ENABLE_S3_SAVAGE_ENGINE_LOG
int s3_savage_engine_do_log = ENABLE_S3_SAVAGE_ENGINE_LOG;

static void
s3_savage_engine_log(const char *fmt, ...)
{
    va_list ap;

    if (s3_savage_engine_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define s3_savage_engine_log(fmt, ...)
#endif

/* BCI command fields. */
#define CMD_SEND_COLOR      0x00008000
#define CMD_SRC_TRANSPARENT 0x00000200
#define CMD_PAT_TRANSPARENT 0x00000010
#define CMD_RECT_XP         0x01000000
#define CMD_RECT_YP         0x02000000
#define CMD_TEXT_WIDE_HDR   0x04000000 /* text: four-dword glyph header */

#define CMD_CLIP(c) (((c) >> 13) & 3)
#define CMD_DST(c)  (((c) >> 10) & 7)
#define CMD_SRC(c)  (((c) >> 5) & 0xf)
#define CMD_PAT(c)  ((c) & 0xf)
#define CMD_ROP(c)  (((c) >> 16) & 0xff)

enum {
    CLIP_NONE    = 0,
    CLIP_CURRENT = 1,
    CLIP_LR      = 2,
    CLIP_NEW     = 3
};

enum {
    SRC_SOLID     = 0x0,
    SRC_GBD       = 0x1,
    SRC_COLOR     = 0x2,
    SRC_MONO      = 0x3,
    SRC_PBD_COLOR = 0x4,
    SRC_PBD_MONO  = 0x5,
    SRC_PBD_CNEW  = 0x6,
    SRC_PBD_MNEW  = 0x7,
    SRC_SBD_COLOR = 0x8,
    SRC_SBD_MONO  = 0x9,
    SRC_SBD_CNEW  = 0xa,
    SRC_SBD_MNEW  = 0xb
};

enum {
    BCI_IDLE = 0,
    BCI_HEADER,
    BCI_HOSTDATA,
    BCI_POSTDATA,
    BCI_SETREG,
    BCI_VERTICES,
    BCI_INDICES,
    BCI_TEXTDATA,
    BCI_SKIP
};

/* Primitive kinds sharing the header parser. */
enum {
    OP_RECT = 0,
    OP_LINE,
    OP_SCANLINE,
    OP_NOP,
    OP_TEXT
};

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

static inline int
src_is_mono(int src)
{
    return (src == SRC_MONO) || (src == SRC_PBD_MONO) || (src == SRC_PBD_MNEW) ||
           (src == SRC_SBD_MONO) || (src == SRC_SBD_MNEW);
}

static inline int
src_is_bd(int src)
{
    return (src == SRC_GBD) || (src >= SRC_PBD_COLOR);
}

static inline int
src_is_new(int src)
{
    return (src == SRC_PBD_CNEW) || (src == SRC_PBD_MNEW) || (src == SRC_SBD_CNEW) || (src == SRC_SBD_MNEW);
}

static inline int
pat_is_mono(int pat)
{
    return (pat == 3) || (pat == 5) || (pat == 7) || (pat == 9) || (pat == 0xb);
}

static inline int
pat_is_bd(int pat)
{
    return pat >= 4;
}

static inline int
pat_is_new(int pat)
{
    return (pat == 6) || (pat == 7) || (pat == 0xa) || (pat == 0xb);
}

/* A pattern origin follows only with a new pattern descriptor (XFree86
   driver). With the current PBD/SBD, the 8x8 pattern sits at the
   descriptor's offset and no origin is sent: S3's Windows 9x driver
   uploads a brush and fills caption gradient strips this way. */
static inline int
pat_has_xy(int pat)
{
    return pat_is_new(pat);
}

static void
bd_decode(savage_bd_t *bd, uint32_t lo, uint32_t hi, int global)
{
    bd->offset = lo;
    bd->stride = hi & 0xffff;
    if (global)
        bd->stride &= 0xfff0; /* low bits carry BCI enable / endian / BD64 */
    bd->bpp  = (hi >> 16) & 0xff;
    bd->tile = (hi >> 24) & 3;
    if ((bd->bpp != 8) && (bd->bpp != 16) && (bd->bpp != 24) && (bd->bpp != 32) && (bd->bpp != 1))
        bd->bpp = 8;
}

static inline int
bd_bytes(const savage_bd_t *bd)
{
    return (bd->bpp + 7) >> 3;
}

static inline uint32_t
tile_addr(uint32_t base, uint32_t pitch_px, int bpp_bytes, int x, int y)
{
    int tw = 128 / bpp_bytes;

    return base + savage_tile_offset(x, y, bpp_bytes, (pitch_px + tw - 1) / tw);
}

static inline uint32_t
bd_addr(savage_t *dev, const savage_bd_t *bd, int x, int y)
{
    int bpb = bd_bytes(bd);

    if (bd->tile >= 2 && bpb >= 2)
        return tile_addr(bd->offset, bd->stride, bpb, x, y) & dev->vram_mask;
    return (bd->offset + (y * bd->stride + x) * bpb) & dev->vram_mask;
}

static inline uint32_t
px_read(savage_t *dev, const savage_bd_t *bd, int x, int y)
{
    uint8_t *vram = dev->svga.vram;
    uint32_t a    = bd_addr(dev, bd, x, y);

    switch (bd->bpp) {
        case 8:
            return vram[a];
        case 15:
        case 16:
            return vram[a] | (vram[(a + 1) & dev->vram_mask] << 8);
        case 24:
            return vram[a] | (vram[(a + 1) & dev->vram_mask] << 8) | (vram[(a + 2) & dev->vram_mask] << 16);
        default:
            return vram[a] | (vram[(a + 1) & dev->vram_mask] << 8) |
                   (vram[(a + 2) & dev->vram_mask] << 16) | ((uint32_t) vram[(a + 3) & dev->vram_mask] << 24);
    }
}

static inline void
px_write(savage_t *dev, const savage_bd_t *bd, int x, int y, uint32_t val)
{
    uint8_t *vram = dev->svga.vram;
    uint32_t a    = bd_addr(dev, bd, x, y);

    switch (bd->bpp) {
        case 8:
            vram[a] = val;
            break;
        case 15:
        case 16:
            vram[a]                         = val;
            vram[(a + 1) & dev->vram_mask]  = val >> 8;
            break;
        case 24:
            vram[a]                         = val;
            vram[(a + 1) & dev->vram_mask]  = val >> 8;
            vram[(a + 2) & dev->vram_mask]  = val >> 16;
            break;
        default:
            vram[a]                         = val;
            vram[(a + 1) & dev->vram_mask]  = val >> 8;
            vram[(a + 2) & dev->vram_mask]  = val >> 16;
            vram[(a + 3) & dev->vram_mask]  = val >> 24;
            break;
    }
    dev->svga.changedvram[a >> 12] = changeframecount;
}

static inline uint32_t
rop3(uint8_t rop, uint32_t P, uint32_t S, uint32_t D)
{
    uint32_t out = 0;

    switch (rop) {
        case 0x00:
            return 0;
        case 0xff:
            return 0xffffffff;
        case 0xcc:
            return S;
        case 0xf0:
            return P;
        case 0xaa:
            return D;
        case 0x55:
            return ~D;
        case 0x33:
            return ~S;
        case 0x0f:
            return ~P;
        case 0x66:
            return S ^ D;
        case 0x5a:
            return P ^ D;
        case 0x88:
            return S & D;
        case 0xee:
            return S | D;
        case 0xbb:
            return ~S | D;
        case 0x44:
            return S & ~D;
        case 0x22:
            return ~S & D;
        case 0xfa:
            return P | D;
        case 0xa0:
            return P & D;
        case 0xb8:
            return (S & P) | (~S & D);
        case 0xe2:
            return (S & D) | (~S & P);
        case 0xca:
            return (P & S) | (~P & D);
        default:
            break;
    }

    for (int i = 0; i < 8; i++) {
        if (rop & (1 << i))
            out |= ((i & 4) ? P : ~P) & ((i & 2) ? S : ~S) & ((i & 1) ? D : ~D);
    }
    return out;
}

static inline uint32_t
bpp_mask(int bpp)
{
    switch (bpp) {
        case 8:
            return 0xff;
        case 15:
        case 16:
            return 0xffff;
        case 24:
            return 0xffffff;
        default:
            return 0xffffffff;
    }
}

/* ------------------------------------------------------------------ */
/* Shadow status / event tags                                          */
/* ------------------------------------------------------------------ */

/* Status word 1: 2D event tag in bits 31:16, 3D event tag in bits 15:0. */
uint32_t
s3_savage_status_word1(savage_t *dev)
{
    return ((dev->eng.event_tag2d & 0xffff) << 16) | (dev->eng.event_tag & 0xffff);
}

/* Shadow status (MM48C0C = physical address | 1): the engine mirrors its
   status words into system memory so drivers can poll without MMIO reads.
   Word 0 reads 5E000000h while the engine is idle with an empty FIFO, the
   value the S3 Windows 9x driver waits for; word 1 holds the event tags. */
void
s3_savage_update_shadow(savage_t *dev)
{
    if (dev->shadow_status & 1) {
        uint32_t addr = dev->shadow_status & ~3;

        mem_writel_phys(addr, s3_savage_engine_busy(dev) ? 0x00000001 : 0x5e000000);
        mem_writel_phys(addr + 4, s3_savage_status_word1(dev));
    }
}

/* ------------------------------------------------------------------ */
/* Pixel pipeline                                                      */
/* ------------------------------------------------------------------ */

static inline int
clip_ok(const savage_engine_t *e, int x, int y)
{
    return (x >= e->cl) && (x <= e->cr) && (y >= e->ct) && (y <= e->cb);
}

static inline uint32_t
pattern_px(savage_t *dev, int x, int y)
{
    savage_engine_t *e   = &dev->eng;
    int              pat = CMD_PAT(e->cmd);

    if (pat == 0)
        return e->fg;
    if (pat_is_mono(pat)) {
        uint32_t row;
        int      yy = y & 7;
        int      bit;

        if (pat == 3)
            row = (e->mono_pat[yy >> 2] >> ((yy & 3) * 8)) & 0xff;
        else {
            /* Mono pattern in a bitmap: 8 bytes, one per row. */
            uint32_t a = (e->pat.offset + ((e->py + yy) * (e->pat.stride >> 3)) + (e->px >> 3)) & dev->vram_mask;
            row        = dev->svga.vram[a];
        }
        bit = (row >> (7 - (x & 7))) & 1;
        return bit ? e->fg : e->bg;
    }
    if (pat == 2)
        return e->color_pat[((y & 7) << 3) | (x & 7)];
    return px_read(dev, &e->pat, e->px + (x & 7), e->py + (y & 7));
}

static inline int
pattern_transparent(savage_t *dev, int x, int y)
{
    savage_engine_t *e   = &dev->eng;
    int              pat = CMD_PAT(e->cmd);
    uint32_t         row;
    int              yy = y & 7;

    if (!(e->cmd & CMD_PAT_TRANSPARENT) || !pat_is_mono(pat))
        return 0;
    if (pat == 3)
        row = (e->mono_pat[yy >> 2] >> ((yy & 3) * 8)) & 0xff;
    else {
        uint32_t a = (e->pat.offset + ((e->py + yy) * (e->pat.stride >> 3)) + (e->px >> 3)) & dev->vram_mask;
        row        = dev->svga.vram[a];
    }
    return !((row >> (7 - (x & 7))) & 1);
}

/* Draw one pixel at (x, y) of the destination with source value S. */
static inline void
draw_px(savage_t *dev, int x, int y, uint32_t S)
{
    savage_engine_t *e = &dev->eng;
    uint32_t         P;
    uint32_t         D;
    uint32_t         R;
    uint32_t         m;

    if (!clip_ok(e, x, y))
        return;
    if (pattern_transparent(dev, x, y))
        return;

    P = pattern_px(dev, x, y);
    D = px_read(dev, &e->dst, x, y);
    R = rop3(CMD_ROP(e->cmd), P, S, D);
    m = e->write_mask & bpp_mask(e->dst.bpp);
    R = (D & ~m) | (R & m);
    px_write(dev, &e->dst, x, y, R & bpp_mask(e->dst.bpp));
}

/* ------------------------------------------------------------------ */
/* Command setup                                                       */
/* ------------------------------------------------------------------ */

static int
color_count(uint32_t cmd)
{
    int src = CMD_SRC(cmd);
    int pat = CMD_PAT(cmd);

    if (!(cmd & CMD_SEND_COLOR))
        return 0;
    if (src_is_mono(src))
        return (cmd & CMD_SRC_TRANSPARENT) ? 1 : 2;
    if (pat_is_mono(pat))
        return (cmd & CMD_PAT_TRANSPARENT) ? 1 : 2;
    return 1;
}

static int
header_len(int op, uint32_t cmd)
{
    int n   = 0;
    int dst = CMD_DST(cmd);
    int src = CMD_SRC(cmd);
    int pat = CMD_PAT(cmd);
    int clip = CMD_CLIP(cmd);

    if (op == OP_NOP) {
        if (clip == CLIP_NEW)
            return 2;
        if (clip == CLIP_LR)
            return 1;
        return 0;
    }

    if ((dst == 3) || (dst == 5))
        n += 2;
    if (op == OP_RECT || op == OP_SCANLINE) {
        if (src_is_new(src))
            n += 2;
        if (pat_is_new(pat))
            n += 2;
    }
    if (clip == CLIP_LR)
        n += 1;
    else if (clip == CLIP_NEW)
        n += 2;
    n += color_count(cmd);

    switch (op) {
        case OP_RECT:
            if (src_is_bd(src))
                n++;
            if (pat_has_xy(pat))
                n++;
            n += 2; /* dest XY, WH */
            break;
        case OP_SCANLINE:
            if (src_is_bd(src))
                n++;
            n += 2;
            break;
        case OP_LINE:
            n += 3; /* XY, steps, misc */
            break;
        case OP_TEXT:
            n += (cmd & CMD_TEXT_WIDE_HDR) ? 5 : 2; /* origin, glyph header */
            break;
        default:
            break;
    }
    return n;
}

static void
setup_dest(savage_t *dev, int *i)
{
    savage_engine_t *e = &dev->eng;

    switch (CMD_DST(e->cmd)) {
        case 2:
            bd_decode(&e->dst, e->pbd_lo, e->pbd_hi, 0);
            break;
        case 3:
            e->pbd_lo = e->hdr[(*i)++];
            e->pbd_hi = e->hdr[(*i)++];
            bd_decode(&e->dst, e->pbd_lo, e->pbd_hi, 0);
            break;
        case 4:
            bd_decode(&e->dst, e->sbd_lo, e->sbd_hi, 0);
            break;
        case 5:
            e->sbd_lo = e->hdr[(*i)++];
            e->sbd_hi = e->hdr[(*i)++];
            bd_decode(&e->dst, e->sbd_lo, e->sbd_hi, 0);
            break;
        default:
            bd_decode(&e->dst, e->gbd_lo, e->gbd_hi, 1);
            break;
    }
}

static void
setup_bd_operand(savage_t *dev, savage_bd_t *bd, int sel, int *i)
{
    savage_engine_t *e = &dev->eng;

    /* sel: 1 = GBD, 2 = PBD, 3 = PBD new, 4 = SBD, 5 = SBD new */
    switch (sel) {
        case 2:
            bd_decode(bd, e->pbd_lo, e->pbd_hi, 0);
            break;
        case 3:
            e->pbd_lo = e->hdr[(*i)++];
            e->pbd_hi = e->hdr[(*i)++];
            bd_decode(bd, e->pbd_lo, e->pbd_hi, 0);
            break;
        case 4:
            bd_decode(bd, e->sbd_lo, e->sbd_hi, 0);
            break;
        case 5:
            e->sbd_lo = e->hdr[(*i)++];
            e->sbd_hi = e->hdr[(*i)++];
            bd_decode(bd, e->sbd_lo, e->sbd_hi, 0);
            break;
        default:
            bd_decode(bd, e->gbd_lo, e->gbd_hi, 1);
            break;
    }
}

static int
src_bd_sel(int src)
{
    switch (src) {
        case SRC_GBD:
            return 1;
        case SRC_PBD_COLOR:
        case SRC_PBD_MONO:
            return 2;
        case SRC_PBD_CNEW:
        case SRC_PBD_MNEW:
            return 3;
        case SRC_SBD_COLOR:
        case SRC_SBD_MONO:
            return 4;
        default:
            return 5;
    }
}

static int
pat_bd_sel(int pat)
{
    switch (pat) {
        case 4:
        case 5:
            return 2;
        case 6:
        case 7:
            return 3;
        case 8:
        case 9:
            return 4;
        default:
            return 5;
    }
}

static void
setup_clip(savage_t *dev, int *i)
{
    savage_engine_t *e = &dev->eng;
    uint32_t         v;

    e->cl = 0;
    e->ct = 0;
    e->cr = 0x7fffffff;
    e->cb = 0x7fffffff;

    switch (CMD_CLIP(e->cmd)) {
        case CLIP_LR:
            v     = e->hdr[(*i)++];
            e->cl = v & 0xfff;
            e->cr = (v >> 16) & 0xfff;
            break;
        case CLIP_NEW:
            v         = e->hdr[(*i)++];
            e->clip_l = v & 0xfff;
            e->clip_t = (v >> 16) & 0xfff;
            v         = e->hdr[(*i)++];
            e->clip_r = v & 0xfff;
            e->clip_b = (v >> 16) & 0xfff;
            fallthrough;
        case CLIP_CURRENT:
            e->cl = e->clip_l;
            e->ct = e->clip_t;
            e->cr = e->clip_r;
            e->cb = e->clip_b;
            break;
        default:
            break;
    }
}

static void
setup_colors(savage_t *dev, int *i)
{
    savage_engine_t *e  = &dev->eng;
    int              n  = color_count(e->cmd);
    int              src = CMD_SRC(e->cmd);

    if (!n)
        return;
    if (n == 2) {
        e->fg = e->hdr[(*i)++];
        e->bg = e->hdr[(*i)++];
    } else if (!src_is_mono(src) && !pat_is_mono(CMD_PAT(e->cmd)) && (src != SRC_SOLID) &&
               (e->cmd & CMD_SRC_TRANSPARENT))
        e->bg = e->hdr[(*i)++]; /* color key */
    else
        e->fg = e->hdr[(*i)++];
}

/* ------------------------------------------------------------------ */
/* Rectangle                                                           */
/* ------------------------------------------------------------------ */

static inline int
step_x(const savage_engine_t *e, int col)
{
    return (e->cmd & CMD_RECT_XP) ? col : -col;
}

static inline int
step_y(const savage_engine_t *e, int row)
{
    return (e->cmd & CMD_RECT_YP) ? row : -row;
}

static void
rect_from_screen(savage_t *dev)
{
    savage_engine_t *e   = &dev->eng;
    int              src = CMD_SRC(e->cmd);
    int              mono = src_is_mono(src);
    int              transp = !!(e->cmd & CMD_SRC_TRANSPARENT);
    uint32_t         smask = bpp_mask(e->dst.bpp);

    for (int row = 0; row < e->h; row++) {
        int y  = e->dy + step_y(e, row);
        int ys = e->sy + step_y(e, row);

        for (int col = 0; col < e->w; col++) {
            int      x  = e->dx + step_x(e, col);
            int      xs = e->sx + step_x(e, col);
            uint32_t S;

            if (src == SRC_SOLID)
                S = e->fg;
            else if (mono) {
                uint32_t a   = (e->src.offset + ys * (e->src.stride >> 3) + (xs >> 3)) & dev->vram_mask;
                int      bit = (dev->svga.vram[a] >> (7 - (xs & 7))) & 1;

                if (!bit && transp)
                    continue;
                S = bit ? e->fg : e->bg;
            } else {
                S = px_read(dev, &e->src, xs, ys);
                if (transp && ((S & smask) == (e->bg & smask)))
                    continue;
            }
            draw_px(dev, x, y, S);
        }
    }
}

static void
host_mono_dword(savage_t *dev, uint32_t val)
{
    savage_engine_t *e      = &dev->eng;
    int              transp = !!(e->cmd & CMD_SRC_TRANSPARENT);
    int              words  = (e->w + 31) >> 5;

    for (int b = 0; b < 4; b++) {
        uint8_t byte = val >> (b * 8);

        for (int bit = 7; bit >= 0; bit--) {
            if (e->row_px < e->w) {
                int set = (byte >> bit) & 1;

                if (set || !transp)
                    draw_px(dev, e->dx + step_x(e, e->row_px), e->dy + step_y(e, e->cur_y),
                            set ? e->fg : e->bg);
            }
            e->row_px++;
        }
    }
    if (e->row_px >= (words << 5)) {
        e->row_px = 0;
        e->cur_y++;
    }
}

static void
host_color_dword(savage_t *dev, uint32_t val)
{
    savage_engine_t *e      = &dev->eng;
    int              bpb    = bd_bytes(&e->dst);
    int              transp = !!(e->cmd & CMD_SRC_TRANSPARENT);
    uint32_t         smask  = bpp_mask(e->dst.bpp);
    int              row_bytes = ((e->w * bpb) + 3) & ~3;

    for (int b = 0; b < 4; b++) {
        e->pending[e->pending_n++] = val >> (b * 8);
        e->row_bits += 8;
        if (e->pending_n == bpb) {
            uint32_t S = 0;

            for (int k = 0; k < bpb; k++)
                S |= e->pending[k] << (k * 8);
            e->pending_n = 0;
            if (e->row_px < e->w) {
                if (!transp || ((S & smask) != (e->bg & smask)))
                    draw_px(dev, e->dx + step_x(e, e->row_px), e->dy + step_y(e, e->cur_y), S);
            }
            e->row_px++;
        }
        if (e->row_bits >= (row_bytes * 8)) {
            e->row_bits  = 0;
            e->row_px    = 0;
            e->pending_n = 0;
            e->cur_y++;
        }
    }
}

static void
rect_execute(savage_t *dev)
{
    savage_engine_t *e   = &dev->eng;
    int              i   = 0;
    int              src = CMD_SRC(e->cmd);
    int              pat = CMD_PAT(e->cmd);
    uint32_t         v;

    if (!e->cont) {
        /* With both a new source and a new destination descriptor, the
           source pair comes first (S3 Windows 9x driver screen copies). */
        if (src_is_bd(src))
            setup_bd_operand(dev, &e->src, src_bd_sel(src), &i);
        setup_dest(dev, &i);
        if (src_is_mono(src) && src_is_bd(src))
            e->src.bpp = 1;
        if (pat_is_bd(pat))
            setup_bd_operand(dev, &e->pat, pat_bd_sel(pat), &i);
        setup_clip(dev, &i);
        setup_colors(dev, &i);
    }
    e->cont_ok  = 1;
    e->last_cmd = e->cmd;
    if (src_is_bd(src)) {
        v     = e->hdr[i++];
        e->sx = v & 0xfff;
        e->sy = (v >> 16) & 0xfff;
    }
    if (pat_has_xy(pat)) {
        v     = e->hdr[i++];
        e->px = v & 0xfff;
        e->py = (v >> 16) & 0xfff;
    } else
        e->px = e->py = 0;
    v     = e->hdr[i++];
    e->dx = v & 0xfff;
    e->dy = (v >> 16) & 0xfff;
    v     = e->hdr[i++];
    e->w  = v & 0xfff;
    e->h  = (v >> 16) & 0xfff;

    e->ops++;
    s3_savage_engine_log("Savage4 BCI: rect cmd=%08X dst=%08X/%d/%d src=%x pat=%x %d,%d <- %d,%d %dx%d rop=%02X fg=%08X bg=%08X\n",
                         e->cmd, e->dst.offset, e->dst.stride, e->dst.bpp, src, pat,
                         e->dx, e->dy, e->sx, e->sy, e->w, e->h, CMD_ROP(e->cmd), e->fg, e->bg);

    e->cur_y       = 0;
    e->row_px      = 0;
    e->row_bits    = 0;
    e->pending_n   = 0;
    e->color_pat_n = 0;

    if ((pat == 3) && !e->cont) {
        e->data_left = 2;
        e->state     = BCI_POSTDATA;
        return;
    }
    if ((pat == 2) && !e->cont) {
        e->data_left = (64 * bd_bytes(&e->dst) + 3) >> 2;
        e->state     = BCI_POSTDATA;
        return;
    }

    if ((src == SRC_COLOR) || (src == SRC_MONO)) {
        if (src == SRC_MONO)
            e->data_left = e->h * ((e->w + 31) >> 5);
        else
            e->data_left = e->h * (((e->w * bd_bytes(&e->dst)) + 3) >> 2);
        e->state = e->data_left ? BCI_HOSTDATA : BCI_IDLE;
        return;
    }

    rect_from_screen(dev);
    e->state = BCI_IDLE;
}

static void
postdata_word(savage_t *dev, uint32_t val)
{
    savage_engine_t *e   = &dev->eng;
    int              pat = CMD_PAT(e->cmd);
    int              src = CMD_SRC(e->cmd);

    if (pat == 3) {
        e->mono_pat[2 - e->data_left] = val;
    } else {
        int bpb = bd_bytes(&e->dst);

        for (int b = 0; b < 4; b++) {
            int byte_idx = e->color_pat_n * 4 + b;
            int px       = byte_idx / bpb;
            int sub      = byte_idx % bpb;

            if (px < 64) {
                if (!sub)
                    e->color_pat[px] = 0;
                e->color_pat[px] |= ((val >> (b * 8)) & 0xff) << (sub * 8);
            }
        }
        e->color_pat_n++;
    }

    if (--e->data_left)
        return;

    if ((src == SRC_COLOR) || (src == SRC_MONO)) {
        if (src == SRC_MONO)
            e->data_left = e->h * ((e->w + 31) >> 5);
        else
            e->data_left = e->h * (((e->w * bd_bytes(&e->dst)) + 3) >> 2);
        e->state = e->data_left ? BCI_HOSTDATA : BCI_IDLE;
        return;
    }
    rect_from_screen(dev);
    e->state = BCI_IDLE;
}

/* ------------------------------------------------------------------ */
/* Lines                                                               */
/* ------------------------------------------------------------------ */

static void
line_execute(savage_t *dev)
{
    savage_engine_t *e = &dev->eng;
    int              i = 0;
    uint32_t         v;
    int              x;
    int              y;
    int16_t          k_diag;
    int16_t          k_axial;
    int32_t          err;
    int              len;
    int              ymajor;
    int              xp;
    int              yp;

    setup_dest(dev, &i);
    setup_clip(dev, &i);
    setup_colors(dev, &i);
    v       = e->hdr[i++];
    x       = (int16_t) (v & 0xffff);
    y       = (int16_t) (v >> 16);
    v       = e->hdr[i++];
    k_diag  = (int16_t) (v & 0xffff);
    k_axial = (int16_t) (v >> 16);
    v       = e->hdr[i++];
    len     = v & 0x1fff;
    ymajor  = !!(v & (1 << 13));
    xp      = !!(v & (1 << 14));
    yp      = !!(v & (1 << 15));
    err     = (int16_t) (v >> 16);

    /* LINE (5Ch) leaves the last pixel out; LINE_LAST_PIXEL (58h) draws it. */
    if ((e->cmd >> 24) == 0x5c && len > 0)
        len--;

    e->ops++;
    s3_savage_engine_log("Savage4 BCI: line %d,%d len=%d ym=%d xp=%d yp=%d k=%d/%d e=%d\n",
                         x, y, len, ymajor, xp, yp, k_diag, k_axial, err);

    err -= k_axial;
    for (int n = 0; n < len; n++) {
        if (x >= 0 && y >= 0)
            draw_px(dev, x, y, e->fg);
        if (ymajor)
            y += yp ? 1 : -1;
        else
            x += xp ? 1 : -1;
        if (err >= 0) {
            if (ymajor)
                x += xp ? 1 : -1;
            else
                y += yp ? 1 : -1;
            err += k_axial;
        } else
            err += k_axial - k_diag;
    }
    e->state = BCI_IDLE;
}

/* ------------------------------------------------------------------ */
/* Text                                                                */
/* ------------------------------------------------------------------ */

/* BYTE_TEXT (60h-67h) and BIT_TEXT (68h-6Fh): one glyph per command.
   After the usual BD / clip / color fields come the glyph origin (x in
   bits 15:0, y in bits 31:16) and a glyph header with the bytes
   [x offset (signed), ascent, width, height]. The glyph's top-left pixel is
   (x + x offset, y - ascent). With command bit 26 set (67h, 6Ch) the glyph
   header is four dwords instead: x offset, y offset (both signed, the
   glyph's top-left pixel is origin + offset), width and height. The bitmap
   follows MSB first: byte text pads each row to a byte, bit text packs the
   rows; the whole bitmap is padded to a dword. The S3 Windows 9x and 2000
   drivers send 63h; the Windows NT 4 driver sends both 63h and 67h. */
static void
text_execute(savage_t *dev)
{
    savage_engine_t *e = &dev->eng;
    int              i = 0;
    uint32_t         v;
    uint32_t         g;
    int              bytes;

    if (!e->cont) {
        setup_dest(dev, &i);
        setup_clip(dev, &i);
        setup_colors(dev, &i);
    }
    /* Further glyphs follow as (origin, header, bitmap) groups. */
    e->cont_ok  = 1;
    e->last_cmd = e->cmd;
    v = e->hdr[i++];
    if (e->cmd & CMD_TEXT_WIDE_HDR) {
        e->dx = (int16_t) (v & 0xffff) + (int32_t) e->hdr[i];
        e->dy = (int16_t) (v >> 16) + (int32_t) e->hdr[i + 1];
        e->w  = e->hdr[i + 2] & 0xfff;
        e->h  = e->hdr[i + 3] & 0xfff;
    } else {
        g     = e->hdr[i];
        e->dx = (int16_t) (v & 0xffff) + (int8_t) (g & 0xff);
        e->dy = (int16_t) (v >> 16) - (int) ((g >> 8) & 0xff);
        e->w  = (g >> 16) & 0xff;
        e->h  = (g >> 24) & 0xff;
    }
    e->cur_y    = 0;
    e->row_px   = 0;
    e->row_bits = (e->cmd >> 24) >= 0x68; /* packed rows */
    e->cmd |= CMD_RECT_XP | CMD_RECT_YP;
    e->ops++;

    if (e->row_bits)
        bytes = (e->w * e->h + 7) >> 3;
    else
        bytes = ((e->w + 7) >> 3) * e->h;
    e->data_left = (bytes + 3) >> 2;
    e->state     = e->data_left ? BCI_TEXTDATA : BCI_IDLE;
}

static void
text_dword(savage_t *dev, uint32_t val)
{
    savage_engine_t *e      = &dev->eng;
    int              transp = !!(e->cmd & CMD_SRC_TRANSPARENT);
    int              packed = e->row_bits;

    for (int b = 0; b < 4; b++) {
        uint8_t byte = val >> (b * 8);

        for (int bit = 7; bit >= 0; bit--) {
            int set;

            if (e->cur_y >= e->h)
                return;
            set = (byte >> bit) & 1;
            if (set || !transp) {
                int x = e->dx + e->row_px;
                int y = e->dy + e->cur_y;

                if ((x >= 0) && (y >= 0))
                    draw_px(dev, x, y, set ? e->fg : e->bg);
            }
            if (++e->row_px >= e->w) {
                e->row_px = 0;
                e->cur_y++;
                if (!packed)
                    break; /* the rest of the byte is padding */
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Command dispatch                                                    */
/* ------------------------------------------------------------------ */

static int engine_dma_depth;

static void s3_savage_bci_process(savage_t *dev, uint32_t val);

static void
setreg_write(savage_t *dev, int idx, uint32_t val)
{
    savage_engine_t *e = &dev->eng;

    idx &= 0xff;
    dev->s3d.regs[idx] = val;
    switch (idx) {
        case 0xd7:
            e->write_mask = val;
            break;
        case 0xd8:
            e->read_mask = val;
            break;
        case 0xe0:
            e->gbd_lo = val;
            break;
        case 0xe1:
            e->gbd_hi = val;
            break;
        case 0xe2:
            e->pbd_lo = val;
            break;
        case 0xe3:
            e->pbd_hi = val;
            break;
        case 0xe4:
            e->sbd_lo = val;
            break;
        case 0xe5:
            e->sbd_hi = val;
            break;
        default:
            s3_savage_3d_reg_write(dev, idx, val);
            break;
    }
}

static void
dma_execute(savage_t *dev, uint32_t cmd)
{
    uint32_t addr  = dev->s3d.regs[0x51] & ~3;
    uint32_t count = ((cmd & 0xffff) + 1) * 2;

    if (engine_dma_depth > 4)
        return;
    engine_dma_depth++;
    for (uint32_t n = 0; n < count; n++) {
        s3_savage_bci_process(dev, mem_readl_phys(addr));
        addr += 4;
    }
    engine_dma_depth--;
}

static void
command_word(savage_t *dev, uint32_t val)
{
    savage_engine_t *e  = &dev->eng;
    uint8_t          op = val >> 24;

    /* A dword that is not a command (bits 31:30 clear) right after a
       rectangle repeats that command with new coordinates: [src XY]
       [pat XY] dest XY, WH, then any host data, reusing the bitmap
       descriptors, clip and colors. Drivers send one such group per
       scanline of a monochrome image. */
    if (!(val & 0xc0000000) && e->cont_ok) {
        int src = CMD_SRC(e->last_cmd);

        s3_savage_3d_wait_idle(dev);
        int pat = CMD_PAT(e->last_cmd);

        e->cmd      = e->last_cmd;
        e->cont     = 1;
        e->hdr[0]   = val;
        e->hdr_n    = 1;
        if (((e->last_cmd >> 24) & 0xf0) == 0x60) /* text: origin, glyph header */
            e->hdr_need = (e->last_cmd & CMD_TEXT_WIDE_HDR) ? 5 : 2;
        else
            e->hdr_need = (src_is_bd(src) ? 1 : 0) + (pat_has_xy(pat) ? 1 : 0) + 2;
        e->state    = BCI_HEADER;
        return;
    }

    /* Everything but 3D drawing, register loads, command DMA and WAIT reads
       or writes video memory or reports progress: let queued triangles
       finish first. */
    if (!(((op >= 0x80) && (op <= 0x8f)) || (op == 0x96) || ((op >= 0xa8) && (op <= 0xaf)) || ((op & 0xf8) == 0xc0)))
        s3_savage_3d_wait_idle(dev);

    e->cmd     = val;
    e->hdr_n   = 0;
    e->cont    = 0;
    if ((op & 0xc0) != 0xc0) /* WAIT keeps the continuation going */
        e->cont_ok = 0;

    switch (op) {
        case 0x40 ... 0x47: /* NOP (+ clip) */
            e->hdr_need = header_len(OP_NOP, val);
            e->state    = e->hdr_need ? BCI_HEADER : BCI_IDLE;
            break;
        case 0x48 ... 0x4b: /* RECT */
            e->hdr_need = header_len(OP_RECT, val);
            e->state    = BCI_HEADER;
            break;
        case 0x50 ... 0x53: /* SCANLINE */
            e->hdr_need = header_len(OP_SCANLINE, val);
            e->state    = BCI_HEADER;
            break;
        case 0x58:
        case 0x5c: /* LINE */
            e->hdr_need = header_len(OP_LINE, val);
            e->state    = BCI_HEADER;
            break;
        case 0x60 ... 0x6f: /* text (byte / bit) */
            e->hdr_need = header_len(OP_TEXT, val);
            e->state    = BCI_HEADER;
            break;

        case 0x80 ... 0x87: /* DRAW_PRIM */
        case 0x88 ... 0x8f: /* DRAW_INDEXED_PRIM */
            s3_savage_3d_prim_begin(dev, val);
            if (dev->s3d.prim_count <= 0)
                e->state = BCI_IDLE;
            else
                e->state = (op >= 0x88) ? BCI_INDICES : BCI_VERTICES;
            e->data_left = (op >= 0x88) ? ((dev->s3d.prim_count + 1) >> 1) : 0;
            break;

        case 0x96: /* SET_REGISTER */
            e->setreg_idx  = val & 0xffff;
            e->setreg_left = (val >> 16) & 0xff;
            e->state       = e->setreg_left ? BCI_SETREG : BCI_IDLE;
            break;

        case 0x98: /* UPDATE_EVENT_TAG: bit 22 selects the 2D tag */
            if (val & 0x00400000)
                e->event_tag2d = val & 0xffff;
            else
                e->event_tag = val & 0xffff;
            s3_savage_update_shadow(dev);
            if (dev->subsys_cntl & 0x20) {
                dev->subsys_stat |= 0x20;
                s3_savage_update_irqs(dev);
            }
            break;

        case 0xa0 ... 0xa7: /* PAGE_FLIP: show the surface at register B0h
                               from the next vertical blank on */
            dev->streams.flip_addr    = dev->s3d.regs[0xb0] & ~7;
            dev->streams.flip_pending = 1;
            s3_savage_update_shadow(dev);
            break;

        case 0xa8 ... 0xaf: /* command DMA */
            e->state = BCI_IDLE;
            dma_execute(dev, val);
            s3_savage_update_shadow(dev);
            break;

        case 0xc0 ... 0xc7: /* WAIT (engine is synchronous) */
            s3_savage_update_shadow(dev);
            break;

        default:
            s3_savage_engine_log("Savage4 BCI: unknown command %08X\n", val);
            break;
    }
}

static void
header_complete(savage_t *dev)
{
    savage_engine_t *e  = &dev->eng;
    uint8_t          op = e->cmd >> 24;
    int              i  = 0;

    switch (op) {
        case 0x40 ... 0x47:
            setup_clip(dev, &i);
            e->state = BCI_IDLE;
            break;
        case 0x48 ... 0x4b:
            rect_execute(dev);
            break;
        case 0x50 ... 0x53: {
            /* Scanline: a one-line rectangle; XY then W. */
            uint32_t xy = e->hdr[e->hdr_n - 2];
            uint32_t ww = e->hdr[e->hdr_n - 1];

            e->hdr[e->hdr_n - 2] = xy;
            e->hdr[e->hdr_n - 1] = (ww & 0xfff) | (1 << 16);
            e->cmd |= CMD_RECT_XP | CMD_RECT_YP;
            rect_execute(dev);
            break;
        }
        case 0x58:
        case 0x5c:
            line_execute(dev);
            break;
        default:
            text_execute(dev);
            break;
    }
}

#define SAVAGE_QUEUE_SIZE (1 << 20) /* dwords */

static void s3_savage_bci_execute(savage_t *dev, uint32_t val);

/* While a page flip waits for vertical blank, everything after it in the
   command stream waits too: drivers draw the next frame into the old front
   buffer right after queueing the flip and rely on the BCI to hold it. */
static void
s3_savage_bci_process(savage_t *dev, uint32_t val)
{
    savage_engine_t *e = &dev->eng;

    if ((dev->streams.flip_pending || (e->q_head != e->q_tail)) && !e->draining) {
        if (e->queue && (((e->q_tail + 1) & (SAVAGE_QUEUE_SIZE - 1)) != e->q_head)) {
            e->queue[e->q_tail] = val;
            e->q_tail           = (e->q_tail + 1) & (SAVAGE_QUEUE_SIZE - 1);
            return;
        }
        /* Queue full: complete the flip now. */
        s3_savage_engine_vblank(dev);
    }
    s3_savage_bci_execute(dev, val);
}

int
s3_savage_engine_busy(savage_t *dev)
{
    return dev->streams.flip_pending || (dev->eng.q_head != dev->eng.q_tail) || s3_savage_3d_busy(dev);
}

static void s3_savage_apply_flip(savage_t *dev);

void
s3_savage_engine_vblank(savage_t *dev)
{
    savage_engine_t *e = &dev->eng;

    if (!dev->streams.flip_pending)
        return;
    s3_savage_apply_flip(dev);

    e->draining = 1;
    while ((e->q_head != e->q_tail) && !dev->streams.flip_pending) {
        uint32_t v = e->queue[e->q_head];

        e->q_head = (e->q_head + 1) & (SAVAGE_QUEUE_SIZE - 1);
        s3_savage_bci_execute(dev, v);
    }
    e->draining = 0;
    s3_savage_update_shadow(dev);
}

static void
s3_savage_bci_execute(savage_t *dev, uint32_t val)
{
    savage_engine_t *e = &dev->eng;


    switch (e->state) {
        case BCI_IDLE:
            command_word(dev, val);
            break;

        case BCI_HEADER:
            e->hdr[e->hdr_n++] = val;
            if (e->hdr_n >= e->hdr_need)
                header_complete(dev);
            break;

        case BCI_TEXTDATA:
            text_dword(dev, val);
            if (!--e->data_left)
                e->state = BCI_IDLE;
            break;

        case BCI_HOSTDATA:
            if (CMD_SRC(e->cmd) == SRC_MONO)
                host_mono_dword(dev, val);
            else
                host_color_dword(dev, val);
            if (!--e->data_left)
                e->state = BCI_IDLE;
            break;

        case BCI_POSTDATA:
            postdata_word(dev, val);
            break;

        case BCI_SETREG:
            setreg_write(dev, e->setreg_idx++, val);
            if (!--e->setreg_left)
                e->state = BCI_IDLE;
            break;

        case BCI_VERTICES:
            if (!s3_savage_3d_vertex_dword(dev, val))
                e->state = BCI_IDLE;
            break;

        case BCI_INDICES:
            s3_savage_3d_index(dev, val & 0xffff);
            if (dev->s3d.prim_idx < dev->s3d.prim_count)
                s3_savage_3d_index(dev, val >> 16);
            if (!--e->data_left)
                e->state = BCI_IDLE;
            break;

        default:
            e->state = BCI_IDLE;
            break;
    }
}

void
s3_savage_bci_write(savage_t *dev, uint32_t val)
{

    s3_savage_bci_process(dev, val);
}

/* CPU access to video memory: finish queued 3D work first (the 2D engine
   runs synchronously with the BCI writes). */
void
s3_savage_engine_sync(savage_t *dev)
{
    s3_savage_3d_wait_idle(dev);
}

static void
s3_savage_apply_flip(savage_t *dev)
{
    dev->streams.flip_pending = 0;
    dev->streams.pri_fb0      = dev->streams.flip_addr;
    dev->streams.pri_fb1      = dev->streams.flip_addr;
    dev->svga.fullchange      = changeframecount;
    svga_recalctimings(&dev->svga);
}

void
s3_savage_engine_reset(savage_t *dev)
{
    savage_engine_t *e = &dev->eng;

    e->q_head = e->q_tail = 0;
    e->draining           = 0;
    dev->streams.flip_pending = 0;

    e->state      = BCI_IDLE;
    e->data_left  = 0;
    e->event_tag  = 0;
    e->write_mask = 0xffffffff;
    e->read_mask  = 0xffffffff;
    e->clip_l     = 0;
    e->clip_t     = 0;
    e->clip_r     = 0xfff;
    e->clip_b     = 0xfff;
    s3_savage_3d_reset(dev);
}

void
s3_savage_engine_init(savage_t *dev)
{
    dev->eng.queue = (uint32_t *) calloc(SAVAGE_QUEUE_SIZE, sizeof(uint32_t));
    s3_savage_engine_reset(dev);
    s3_savage_3d_init(dev);
}

void
s3_savage_engine_close(savage_t *dev)
{
    free(dev->eng.queue);
    dev->eng.queue = NULL;
    s3_savage_3d_close(dev);
}

/* ------------------------------------------------------------------ */
/* Tiled apertures                                                     */
/* ------------------------------------------------------------------ */

uint32_t
s3_savage_tiled_addr(savage_t *dev, uint32_t off)
{
    int      surf;
    uint32_t reg;
    int      bpb;
    uint32_t pitch;
    uint32_t width_px;
    int      x;
    int      y;
    uint32_t base;

    off -= 0x2000000;
    surf = off >> 24;
    if (surf > 4)
        return off & dev->vram_mask;
    off &= 0xffffff;
    reg  = dev->tiled_surf[surf];

    switch (reg >> 30) {
        case 0:
        case 1:
            /* 4/8 bpp surfaces are not tiled on the Savage4. */
            return off & dev->vram_mask;
        case 2:
            bpb = 2;
            break;
        default:
            bpb = 4;
            break;
    }
    width_px = ((reg >> 20) & 0x3f) * (128 / bpb);
    base     = (reg & 0x1fff) << 13;
    /* The aperture has a fixed pitch (4 KB at 16 bpp, 8 KB at 32 bpp) in the
       MS-1 tile mode (MM850C bit 15) and for surfaces with bit 29 (the
       "Y range" flag) clear: S3's Windows NT 4 driver programs 81000000h /
       C2000000h at 1024x768x16 / x32 and writes its rows 4 / 8 KB apart.
       With bit 29 set the pitch is the surface width rounded up to a power
       of two, at least 2 KB at 16 bpp and 4 KB at 32 bpp (X.Org
       GetTileAperturePitch2000; S3's Windows 9x driver at 1024x768x16 = 2 KB
       and 800x600x32 = 4 KB, the Windows 2000 driver at 1024x768x32 = 4 KB). */
    if ((dev->advfunc_cntl & 0x8000) || !(reg & 0x20000000) || !width_px)
        pitch = (bpb == 2) ? 0x1000 : 0x2000;
    else {
        pitch = (bpb == 2) ? 0x800 : 0x1000;
        while (pitch < width_px * bpb)
            pitch <<= 1;
    }
    y = off / pitch;
    x = (off % pitch) / bpb;
    if (!width_px)
        width_px = pitch / bpb;
    return (tile_addr(base, width_px, bpb, x, y) + (off % bpb)) & dev->vram_mask;
}

/* ------------------------------------------------------------------ */
/* Streams processor                                                   */
/* ------------------------------------------------------------------ */

uint32_t
s3_savage_streams_read(savage_t *dev, uint32_t addr)
{
    savage_streams_t *s = &dev->streams;

    if (addr >= 0x8300)
        return s->regs[0x20 + ((addr - 0x8300) >> 2)];
    return s->regs[(addr - 0x8180) >> 2];
}

void
s3_savage_streams_write(savage_t *dev, uint32_t addr, uint32_t val)
{
    savage_streams_t *s    = &dev->streams;
    svga_t           *svga = &dev->svga;

    if (addr >= 0x8300) {
        s->regs[0x20 + ((addr - 0x8300) >> 2)] = val;
        return;
    }
    s->regs[(addr - 0x8180) >> 2] = val;

    switch (addr) {
        case 0x8180:
            s->pri_ctrl = val;
            break;
        case 0x8184:
            s->chroma_ctrl = val;
            break;
        case 0x8190:
            s->sec_ctrl = val;
            break;
        case 0x8194:
            s->chroma_upper = val;
            break;
        case 0x8198:
            s->sec_stretch = val;
            break;
        case 0x819c:
            s->color_adjust = val;
            break;
        case 0x81a0:
            s->blend_ctrl = val;
            break;
        case 0x81c0:
            s->pri_fb0 = val;
            break;
        case 0x81c4:
            s->pri_fb1 = val;
            break;
        case 0x81c8:
            s->pri_stride = val;
            break;
        case 0x81cc:
            s->buffer_ctrl = val;
            break;
        case 0x81d0:
            s->sec_fb0 = val;
            break;
        case 0x81d4:
            s->sec_fb1 = val;
            break;
        case 0x81d8:
            s->sec_stride = val;
            break;
        case 0x81dc:
            s->opaque_ctrl = val;
            break;
        case 0x81e0:
            s->k1_vert_scale = val;
            break;
        case 0x81e4:
            s->k2_vert_scale = val;
            break;
        case 0x81e8:
            s->dda_vert_accum = val;
            break;
        case 0x81f0:
            s->pri_start = val;
            break;
        case 0x81f4:
            s->pri_size = val;
            break;
        case 0x81f8:
            s->sec_start = val;
            break;
        case 0x81fc:
            s->sec_size = val;
            break;
        default:
            break;
    }

    svga->fullchange = changeframecount;
    svga_recalctimings(svga);
}

void
s3_savage_overlay_recalc(savage_t *dev)
{
    savage_streams_t *s     = &dev->streams;
    svga_t           *svga  = &dev->svga;
    int               blend = (s->blend_ctrl >> 24) & 7;

    /* Old streams encodings (X.org OS_XY / OS_WH): start = x << 16 | (y + 1),
       size = (w - 1) << 16 | h; MM8190[11:0] source width, MM81E8[10:0]
       source lines. */
    s->sec_x     = (s->sec_start >> 16) & 0x7ff;
    s->sec_y     = (int) (s->sec_start & 0x7ff) - 1;
    s->sec_w     = ((s->sec_size >> 16) & 0x7ff) + 1;
    s->sec_h     = s->sec_size & 0x7ff;
    s->sec_src_w = s->sec_ctrl & 0xfff;
    if (!s->sec_src_w)
        s->sec_src_w = s->sec_w;

    /* Composition: 0 = secondary over primary, 5 = secondary where the
       primary matches the color key; 1 = primary over secondary. */
    svga->overlay.ena = ((svga->crtc[0x67] & 0x0c) == 0x0c) && (blend != 1) && (s->sec_w > 1) &&
                        (s->sec_h > 0) && (s->sec_y >= 0) && (s->sec_stride & 0xfff);
    if (svga->overlay.ena) {
        svga->overlay.x         = s->sec_x;
        svga->overlay.y         = s->sec_y;
        svga->overlay.cur_xsize = s->sec_w;
        svga->overlay.cur_ysize = s->sec_h;
        svga->overlay.addr      = (s->buffer_ctrl & 2) ? s->sec_fb1 : s->sec_fb0;
    }
}

static inline uint32_t
yuv_to_rgb(int y, int u, int v)
{
    int r = (298 * (y - 16) + 409 * (v - 128) + 128) >> 8;
    int g = (298 * (y - 16) - 100 * (u - 128) - 208 * (v - 128) + 128) >> 8;
    int b = (298 * (y - 16) + 516 * (u - 128) + 128) >> 8;

    r = (r < 0) ? 0 : ((r > 255) ? 255 : r);
    g = (g < 0) ? 0 : ((g > 255) ? 255 : g);
    b = (b < 0) ? 0 : ((b > 255) ? 255 : b);
    return (r << 16) | (g << 8) | b;
}

void
s3_savage_overlay_draw(svga_t *svga, int displine)
{
    savage_t         *dev    = (savage_t *) svga->priv;
    savage_streams_t *s      = &dev->streams;
    int               line   = svga->overlay_latch.cur_ysize - svga->overlay_on;
    int               fmt    = (s->sec_ctrl >> 24) & 7;
    uint32_t          stride = s->sec_stride & 0xfff;
    int               src_h  = s->regs[(0x81e8 - 0x8180) >> 2] & 0x7ff;
    int               keyed  = (((s->blend_ctrl >> 24) & 7) == 5) || (s->chroma_ctrl & 0x10000000);
    int               src_line;
    uint32_t          base;
    uint32_t         *p;

    if (!src_h)
        src_h = s->sec_h;
    src_line = (s->sec_h > 1) ? (line * src_h) / s->sec_h : line;
    if (src_line >= src_h)
        src_line = src_h - 1;

    base = svga->overlay_latch.addr + src_line * stride;
    p    = &buffer32->line[displine][svga->x_add + svga->overlay_latch.x];

    for (int x = 0; x < svga->overlay_latch.cur_xsize; x++) {
        int      sx = (x * s->sec_src_w) / svga->overlay_latch.cur_xsize;
        uint32_t a;
        uint32_t col;

        if ((svga->overlay_latch.x + x) >= svga->hdisp)
            break;

        if (keyed) {
            /* Color key on the primary stream: compare the displayed pixel. */
            uint32_t key = s->chroma_ctrl & 0xffffff;

            if (svga->bpp == 8) {
                uint32_t pa = ((svga->memaddr_latch << 2) +
                               (uint32_t) (displine - svga->y_add) * (svga->rowoffset << 3) +
                               svga->overlay_latch.x + x) & dev->vram_mask;

                if (svga->vram[pa] != (key & 0xff))
                    continue;
            } else if ((p[x] & 0xffffff) != key) {
                uint32_t k32 = key;

                if (svga->bpp == 16)
                    k32 = video_16to32[((key >> 8) & 0xf800) | ((key >> 5) & 0x07e0) | ((key >> 3) & 0x1f)] & 0xffffff;
                else if (svga->bpp == 15)
                    k32 = video_15to32[((key >> 9) & 0x7c00) | ((key >> 6) & 0x03e0) | ((key >> 3) & 0x1f)] & 0xffffff;
                if ((p[x] & 0xffffff) != k32)
                    continue;
            }
        }

        switch (fmt) {
            case 1: /* YCbCr 4:2:2 (YUY2) */
            case 2:
            case 4: {
                uint8_t *d;

                a   = (base + (sx & ~1) * 2) & dev->vram_mask;
                d   = &svga->vram[a];
                col = yuv_to_rgb((sx & 1) ? d[2] : d[0], d[1], d[3]);
                break;
            }
            case 3: /* KRGB 1555 */
                a   = (base + sx * 2) & dev->vram_mask;
                col = video_15to32[*(uint16_t *) &svga->vram[a & ~1] & 0x7fff];
                break;
            case 5: /* RGB 565 */
                a   = (base + sx * 2) & dev->vram_mask;
                col = video_16to32[*(uint16_t *) &svga->vram[a & ~1]];
                break;
            case 6: /* RGB 888 */
                a   = (base + sx * 3) & dev->vram_mask;
                col = svga->vram[a] | (svga->vram[(a + 1) & dev->vram_mask] << 8) |
                      (svga->vram[(a + 2) & dev->vram_mask] << 16);
                break;
            default: /* XRGB 8888 */
                a   = (base + sx * 4) & dev->vram_mask;
                col = *(uint32_t *) &svga->vram[a & ~3] & 0xffffff;
                break;
        }
        p[x] = col;
    }
}
