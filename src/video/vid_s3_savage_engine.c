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
#include <86box/agpgart.h>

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

/* Address step, access size and tile layout of a descriptor, worked out
   once per command instead of per pixel. A 1 bpp descriptor steps one byte
   per pixel but, as a destination, is accessed as a dword. */
static void
bd_derive(savage_bd_t *bd)
{
    bd->bpb   = (bd->bpp + 7) >> 3;
    bd->acc   = (bd->bpp == 8) ? 1 : ((bd->bpp == 16) ? 2 : ((bd->bpp == 24) ? 3 : 4));
    bd->tiled = (bd->tile >= 2) && (bd->bpb >= 2);
    bd->tpr   = bd->tiled ? savage_tiles_per_row(bd->stride, bd->bpb) : 0;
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
    bd_derive(bd);
}

static inline int
bd_bytes(const savage_bd_t *bd)
{
    return bd->bpb;
}

static inline uint32_t
bd_addr(savage_t *dev, const savage_bd_t *bd, int x, int y)
{
    if (bd->tiled)
        return (bd->offset + savage_tile_offset(x, y, bd->bpb, bd->tpr)) & dev->vram_mask;
    return (bd->offset + (y * bd->stride + x) * bd->bpb) & dev->vram_mask;
}

/* Little-endian access of acc bytes at a (already masked); only the bytes
   that run past the end of video memory wrap around. */
static inline uint32_t
vram_rd(savage_t *dev, uint32_t a, int acc)
{
    const uint8_t *vram = dev->svga.vram;
    uint32_t       v    = 0;

    if ((a + (uint32_t) acc - 1) <= dev->vram_mask) {
        switch (acc) {
            case 1:
                return vram[a];
            case 2: {
                uint16_t w;

                memcpy(&w, &vram[a], 2);
                return w;
            }
            case 3:
                return vram[a] | (vram[a + 1] << 8) | (vram[a + 2] << 16);
            default:
                memcpy(&v, &vram[a], 4);
                return v;
        }
    }
    for (int i = 0; i < acc; i++)
        v |= (uint32_t) vram[(a + i) & dev->vram_mask] << (i * 8);
    return v;
}

static inline void
vram_wr(savage_t *dev, uint32_t a, int acc, uint32_t val)
{
    uint8_t *vram = dev->svga.vram;

    if ((a + (uint32_t) acc - 1) <= dev->vram_mask) {
        switch (acc) {
            case 1:
                vram[a] = val;
                break;
            case 2: {
                uint16_t w = val;

                memcpy(&vram[a], &w, 2);
                break;
            }
            case 3:
                vram[a]     = val;
                vram[a + 1] = val >> 8;
                vram[a + 2] = val >> 16;
                break;
            default:
                memcpy(&vram[a], &val, 4);
                break;
        }
    } else {
        for (int i = 0; i < acc; i++)
            vram[(a + i) & dev->vram_mask] = val >> (i * 8);
    }
    dev->svga.changedvram[a >> 12] = dev->svga.monitor->mon_changeframecount;
}

static inline uint32_t
px_read(savage_t *dev, const savage_bd_t *bd, int x, int y)
{
    return vram_rd(dev, bd_addr(dev, bd, x, y), bd->acc);
}

/* Mark the pages of [lo, lo + len) as changed (no wrap). */
static inline void
mark_changed(savage_t *dev, uint32_t lo, uint32_t len)
{
    for (uint32_t pg = lo >> 12; pg <= ((lo + len - 1) >> 12); pg++)
        dev->svga.changedvram[pg] = dev->svga.monitor->mon_changeframecount;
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

        dev->shadow_last[0] = s3_savage_engine_busy(dev) ? 0x00000001 : 0x5e000000;
        dev->shadow_last[1] = s3_savage_status_word1(dev);
        mem_writel_phys(addr, dev->shadow_last[0]);
        mem_writel_phys(addr + 4, dev->shadow_last[1]);
    }
}

/* While the render threads work through queued triangles and the 3D event
   tags between them, mirror the tag they have reached (and the engine
   going idle) into the shadow status, from the CPU thread. Drivers that
   poll the shadow (UT's MeTaL renderer writes a 3D event tag after every
   batch) then never make the BCI wait for the queue to drain. */
static void
s3_savage_shadow_timer(void *priv)
{
    savage_t *dev = (savage_t *) priv;
    int       pending;

    if (!(dev->shadow_status & 1))
        return;
    /* Sample the queue before the tags: a render thread can publish the
       last tag between reading the tags and seeing the queue empty, and
       stopping then would leave the shadow one tag behind for good (the
       Windows 9x D3D driver spins on it; Midtown Madness froze in a race).
       The render threads store the tags before they advance the head. */
    pending = s3_savage_3d_pending(dev);
    if (((s3_savage_engine_busy(dev) ? 0x00000001 : 0x5e000000) != dev->shadow_last[0]) ||
        (s3_savage_status_word1(dev) != dev->shadow_last[1]))
        s3_savage_update_shadow(dev);
    if (pending)
        timer_on_auto(&dev->shadow_timer, 4.0);
}

static void
s3_savage_shadow_watch(savage_t *dev)
{
    s3_savage_update_shadow(dev);
    if ((dev->shadow_status & 1) && !timer_is_enabled(&dev->shadow_timer))
        timer_on_auto(&dev->shadow_timer, 4.0);
}

/* ------------------------------------------------------------------ */
/* Pixel pipeline                                                      */
/* ------------------------------------------------------------------ */

static inline int
clip_ok(const savage_engine_t *e, int x, int y)
{
    return (x >= e->cl) && (x <= e->cr) && (y >= e->ct) && (y <= e->cb);
}

/* ROP3 operand dependencies: whether the result ignores D, S or P. */
static inline int
rop_no_d(int rop)
{
    return !((rop ^ (rop >> 1)) & 0x55);
}

static inline int
rop_no_s(int rop)
{
    return !((rop ^ (rop >> 2)) & 0x33);
}

static inline int
rop_no_p(int rop)
{
    return !((rop ^ (rop >> 4)) & 0x0f);
}

/* Pattern sources, decided once per command. */
enum {
    PK_SOLID = 0,  /* foreground color */
    PK_MONO_REGS,  /* 8x8 mono pattern sent with the command */
    PK_MONO_BD,    /* 8x8 mono pattern in a bitmap */
    PK_COLOR,      /* 8x8 color pattern sent with the command */
    PK_COLOR_BD    /* 8x8 color pattern in a bitmap */
};

static inline int
pk_is_mono(int pk)
{
    return (pk == PK_MONO_REGS) || (pk == PK_MONO_BD);
}

/* Latch what the pixel pipeline needs from the command and the engine
   registers, so draw_px() does not decode them per pixel. */
static void
engine_prepare(savage_t *dev)
{
    savage_engine_t *e   = &dev->eng;
    int              pat = CMD_PAT(e->cmd);

    if (pat == 0)
        e->pat_kind = PK_SOLID;
    else if (pat == 3)
        e->pat_kind = PK_MONO_REGS;
    else if (pat_is_mono(pat))
        e->pat_kind = PK_MONO_BD;
    else if (pat == 2)
        e->pat_kind = PK_COLOR;
    else
        e->pat_kind = PK_COLOR_BD;
    e->pat_transp = pk_is_mono(e->pat_kind) && !!(e->cmd & CMD_PAT_TRANSPARENT);
    e->rop        = CMD_ROP(e->cmd);
    e->pmask      = bpp_mask(e->dst.bpp);
    e->wmask      = e->write_mask & e->pmask;
    /* The destination is read only when the ROP or the write mask keeps
       some of it. */
    e->need_d     = !rop_no_d(e->rop) || (e->wmask != e->pmask);
}

/* Row of an 8x8 mono pattern (MSB = leftmost pixel). */
static inline uint32_t
pattern_mono_row(savage_t *dev, const savage_engine_t *e, int y)
{
    int yy = y & 7;

    if (e->pat_kind == PK_MONO_REGS)
        return (e->mono_pat[yy >> 2] >> ((yy & 3) * 8)) & 0xff;
    /* Mono pattern in a bitmap: 8 bytes, one per row. */
    return dev->svga.vram[(e->pat.offset + ((e->py + yy) * (e->pat.stride >> 3)) + (e->px >> 3)) & dev->vram_mask];
}

/* Raster operation and write of one pixel at (x, y) with source S and
   pattern P. */
static inline void
draw_px_sp(savage_t *dev, const savage_engine_t *e, int x, int y, uint32_t S, uint32_t P)
{
    uint32_t a = bd_addr(dev, &e->dst, x, y);
    uint32_t         D;
    uint32_t         R;

    if (!e->need_d) {
        /* With the whole pixel written and a ROP without D, the old
           pixel does not matter. */
        vram_wr(dev, a, e->dst.acc, rop3(e->rop, P, S, 0) & e->pmask);
        return;
    }
    D = vram_rd(dev, a, e->dst.acc);
    R = rop3(e->rop, P, S, D);
    R = (D & ~e->wmask) | (R & e->wmask);
    vram_wr(dev, a, e->dst.acc, R & e->pmask);
}

/* Draw one pixel at (x, y), already known to be inside the clip
   rectangle, with source value S. */
static inline void
draw_px_noclip(savage_t *dev, int x, int y, uint32_t S)
{
    savage_engine_t *e = &dev->eng;
    uint32_t         P;

    switch (e->pat_kind) {
        case PK_SOLID:
            P = e->fg;
            break;
        case PK_MONO_REGS:
        case PK_MONO_BD:
            if ((pattern_mono_row(dev, e, y) >> (7 - (x & 7))) & 1)
                P = e->fg;
            else if (e->pat_transp)
                return;
            else
                P = e->bg;
            break;
        case PK_COLOR:
            P = e->color_pat[((y & 7) << 3) | (x & 7)];
            break;
        default:
            P = px_read(dev, &e->pat, e->px + (x & 7), e->py + (y & 7));
            break;
    }

    draw_px_sp(dev, e, x, y, S, P);
}

static inline void
draw_px(savage_t *dev, int x, int y, uint32_t S)
{
    if (clip_ok(&dev->eng, x, y))
        draw_px_noclip(dev, x, y, S);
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

/* Columns [*c0, *c1] of a w-pixel run starting at d (stepping by dir) that
   fall within [lo, hi]. Returns 0 if none does. */
static inline int
clip_span(int d, int dir, int n, int lo, int hi, int *c0, int *c1)
{
    int64_t a;
    int64_t b;

    if (dir > 0) {
        a = (int64_t) lo - d;
        b = (int64_t) hi - d;
    } else {
        a = (int64_t) d - hi;
        b = (int64_t) d - lo;
    }
    if (a < 0)
        a = 0;
    if (b > (n - 1))
        b = n - 1;
    if (a > b)
        return 0;
    *c0 = (int) a;
    *c1 = (int) b;
    return 1;
}

/* Fill len bytes at p with copies of the acc-byte pixel C (little
   endian): one pixel, then copies of what is already filled, doubling each
   time. */
static inline void
fill_bytes(uint8_t *p, uint32_t len, uint32_t C, int acc)
{
    uint32_t done = acc;

    if (acc == 1) {
        memset(p, C, len);
        return;
    }
    if (acc == 2 && len == 8) {
        uint16_t c = C;

        memcpy(p, &c, 2);
        memcpy(p + 2, &c, 2);
        memcpy(p + 4, p, 4);
        return;
    }
    memcpy(p, &C, acc);
    while (done < len) {
        uint32_t chunk = ((len - done) < done) ? (len - done) : done;

        memcpy(p + done, p, chunk);
        done += chunk;
    }
}

/* A descriptor's address splits into a part from the row and a part from
   the column (for x, y >= 0): bd_addr() == (bd->offset + row + col) & mask. */
static inline uint32_t
bd_row_off(const savage_bd_t *bd, int y)
{
    uint32_t uy = (uint32_t) y;

    if (bd->tiled) {
        int sh = (bd->bpb == 4) ? 2 : 1;

        return ((uy >> 4) * bd->tpr << 11) + (((uy & 15) >> 3) << 10) + ((uy & 7) << (2 + sh));
    }
    return uy * bd->stride * (uint32_t) bd->bpb;
}

static inline uint32_t
bd_col_off(const savage_bd_t *bd, int x)
{
    uint32_t ux = (uint32_t) x;

    if (bd->tiled) {
        int sh  = (bd->bpb == 4) ? 2 : 1;
        int tws = 7 - sh;

        return ((ux >> tws) << 11) + (((ux & ((1u << tws) - 1)) >> 2) << (5 + sh)) + ((ux & 3) << sh);
    }
    return ux * (uint32_t) bd->bpb;
}

/* Solid fill of pixels [xlo, xhi] of row y of a tiled surface, run of
   subtile pixels by run of subtile pixels (four pixels of a subtile row
   are contiguous). Every pixel gets the same value, so the order does not
   matter. */
static void
fill_span_tiled(savage_t *dev, const savage_bd_t *bd, int xlo, int xhi, int y, uint32_t C)
{
    uint8_t *vram    = dev->svga.vram;
    uint32_t mask    = dev->vram_mask;
    int      bpb     = bd->bpb;
    uint32_t row     = bd->offset + bd_row_off(bd, y);
    uint32_t last_pg = ~0u;

    for (int x = xlo; x <= xhi;) {
        int      n   = 4 - (x & 3);
        uint32_t a   = (row + bd_col_off(bd, x)) & mask;
        uint32_t len;

        if (n > (xhi - x + 1))
            n = xhi - x + 1;
        len = (uint32_t) n * bpb;
        if ((a + len - 1) <= mask) {
            uint32_t pg0 = a >> 12;
            uint32_t pg1 = (a + len - 1) >> 12;

            fill_bytes(&vram[a], len, C, bpb);
            if ((pg0 != last_pg) || (pg1 != last_pg)) {
                mark_changed(dev, a, len);
                last_pg = pg1;
            }
        } else {
            for (int i = 0; i < n; i++)
                vram_wr(dev, (row + bd_col_off(bd, x + i)) & mask, bpb, C);
            last_pg = ~0u;
        }
        x += n;
    }
}

/* Solid fill of the tiled rectangle [xlo, xhi] x [ylo, yhi]. Where it
   covers all 16 lines of a row of tiles, the whole tiles in it are one
   contiguous block (tiles of a row follow each other): filled at once. */
static void
fill_rect_tiled(savage_t *dev, const savage_engine_t *e, int xlo, int xhi, int ylo, int yhi, uint32_t C)
{
    const savage_bd_t *bd   = &e->dst;
    uint32_t           mask = dev->vram_mask;
    int                tws  = (bd->bpb == 4) ? 5 : 6; /* log2 tile width */
    int                tw   = 1 << tws;

    for (int y = ylo; y <= yhi;) {
        int ty_end = (y | 15);

        if (((y & 15) == 0) && (ty_end <= yhi)) {
            /* A whole row of tiles: full tiles in one go, the partial ones
               at both ends line by line. */
            int ftx0 = (xlo + tw - 1) >> tws;   /* first full tile */
            int ftx1 = ((xhi + 1) >> tws) - 1;  /* last full tile */

            if (ftx0 <= ftx1) {
                uint32_t a   = bd_addr(dev, bd, ftx0 << tws, y);
                uint32_t len = (uint32_t) (ftx1 - ftx0 + 1) << 11;

                if ((a + len - 1) <= mask) {
                    fill_bytes(&dev->svga.vram[a], len, C, bd->bpb);
                    mark_changed(dev, a, len);
                    for (int yy = y; yy <= ty_end; yy++) {
                        if (xlo < (ftx0 << tws))
                            fill_span_tiled(dev, bd, xlo, (ftx0 << tws) - 1, yy, C);
                        if (xhi > (((ftx1 + 1) << tws) - 1))
                            fill_span_tiled(dev, bd, (ftx1 + 1) << tws, xhi, yy, C);
                    }
                    y = ty_end + 1;
                    continue;
                }
            }
        }
        fill_span_tiled(dev, bd, xlo, xhi, y, C);
        y++;
    }
}

/* Solid fill of the columns [c0, c1] of one row with color C. */
static void
fill_row(savage_t *dev, const savage_engine_t *e, int xdir, int c0, int c1, int y, uint32_t C)
{
    const savage_bd_t *bd  = &e->dst;
    int                xlo = (xdir > 0) ? (e->dx + c0) : (e->dx - c1);
    int                n   = c1 - c0 + 1;
    int                acc = bd->acc;

    if (e->wmask == e->pmask) {
        C &= e->pmask;
        if (!bd->tiled && (acc == bd->bpb)) {
            uint32_t a   = bd_addr(dev, bd, xlo, y);
            uint32_t len = (uint32_t) n * acc;

            if ((a + len - 1) <= dev->vram_mask) {
                fill_bytes(&dev->svga.vram[a], len, C, acc);
                mark_changed(dev, a, len);
                return;
            }
        } else if (bd->tiled && (acc == bd->bpb) && (xlo >= 0) && (y >= 0)) {
            fill_span_tiled(dev, bd, xlo, xlo + n - 1, y, C);
            return;
        }
    }

    /* Pixel by pixel, in the command's X order: a 1 bpp destination is
       written a dword at a time at byte steps, so the writes overlap. */
    for (int col = c0; col <= c1; col++) {
        uint32_t a = bd_addr(dev, bd, e->dx + step_x(e, col), y);

        if (e->wmask == e->pmask)
            vram_wr(dev, a, acc, C);
        else {
            uint32_t D = vram_rd(dev, a, acc);

            vram_wr(dev, a, acc, ((D & ~e->wmask) | (C & e->wmask)) & e->pmask);
        }
    }
}

/* Straight copy of the columns [c0, c1] of one row between surfaces of
   the same depth. Between linear surfaces a row is one memmove, unless it
   wraps at the end of video memory or overlaps in a way the per-pixel
   order (the command's X direction) would smear; otherwise the row is
   copied pixel by pixel in that order, without the ROP and pattern
   stages. */
static void
copy_row_px(savage_t *dev, const savage_engine_t *e, int c0, int c1, int y, int ys)
{
    int acc = e->dst.acc;

    for (int col = c0; col <= c1; col++) {
        uint32_t S = px_read(dev, &e->src, e->sx + step_x(e, col), ys);

        vram_wr(dev, bd_addr(dev, &e->dst, e->dx + step_x(e, col), y), acc, S & e->pmask);
    }
}

/* Copy of a row where either surface is tiled: in runs of pixels that are
   contiguous in both (up to the end of a subtile row of the tiled one), in
   the command's X order. A run whose source and destination bytes overlap
   goes pixel by pixel, as does anything at negative coordinates. */
static void
copy_row_tiled(savage_t *dev, const savage_engine_t *e, int xdir, int c0, int c1, int y, int ys)
{
    uint32_t         mask = dev->vram_mask;
    int              bpb  = e->dst.bpb;
    uint8_t         *vram = dev->svga.vram;
    uint32_t         drow;
    uint32_t         srow;

    if ((y < 0) || (ys < 0)) {
        copy_row_px(dev, e, c0, c1, y, ys);
        return;
    }
    drow = e->dst.offset + bd_row_off(&e->dst, y);
    srow = e->src.offset + bd_row_off(&e->src, ys);
    for (int col = c0; col <= c1;) {
        int      x  = e->dx + step_x(e, col);
        int      xs = e->sx + step_x(e, col);
        int      n  = c1 - col + 1;
        int      xlo;
        int      slo;
        uint32_t da;
        uint32_t sa;
        uint32_t len;

        if (xdir > 0) {
            if (e->dst.tiled && (n > (4 - (x & 3))))
                n = 4 - (x & 3);
            if (e->src.tiled && (n > (4 - (xs & 3))))
                n = 4 - (xs & 3);
            xlo = x;
            slo = xs;
        } else {
            if (e->dst.tiled && (n > ((x & 3) + 1)))
                n = (x & 3) + 1;
            if (e->src.tiled && (n > ((xs & 3) + 1)))
                n = (xs & 3) + 1;
            xlo = x - n + 1;
            slo = xs - n + 1;
        }
        len = (uint32_t) n * bpb;
        if ((xlo >= 0) && (slo >= 0)) {
            da = (drow + bd_col_off(&e->dst, xlo)) & mask;
            sa = (srow + bd_col_off(&e->src, slo)) & mask;
            if (((da + len - 1) <= mask) && ((sa + len - 1) <= mask) &&
                ((da == sa) || (sa >= (da + len)) || (da >= (sa + len)))) {
                /* No overlap: a plain copy. */
                if (len == 16) {
                    uint64_t t[2];

                    memcpy(t, &vram[sa], 16);
                    memcpy(&vram[da], t, 16);
                } else if (len == 8) {
                    uint64_t t;

                    memcpy(&t, &vram[sa], 8);
                    memcpy(&vram[da], &t, 8);
                } else
                    memmove(&vram[da], &vram[sa], len);
                mark_changed(dev, da, len);
                col += n;
                continue;
            }
        }
        copy_row_px(dev, e, col, col + n - 1, y, ys);
        col += n;
    }
}

static void
copy_row(savage_t *dev, const savage_engine_t *e, int xdir, int c0, int c1, int y, int ys)
{
    int              xlo = (xdir > 0) ? (e->dx + c0) : (e->dx - c1);
    int              slo = (xdir > 0) ? (e->sx + c0) : (e->sx - c1);
    uint32_t         len = (uint32_t) (c1 - c0 + 1) * e->dst.bpb;
    uint32_t         da;
    uint32_t         sa;

    if (e->src.tiled || e->dst.tiled) {
        copy_row_tiled(dev, e, xdir, c0, c1, y, ys);
        return;
    }
    da = bd_addr(dev, &e->dst, xlo, y);
    sa = bd_addr(dev, &e->src, slo, ys);
    if (((da + len - 1) > dev->vram_mask) || ((sa + len - 1) > dev->vram_mask) ||
        ((sa < (da + len)) && (da < (sa + len)) && ((xdir > 0) ? (sa < da) : (sa > da)))) {
        copy_row_px(dev, e, c0, c1, y, ys);
        return;
    }
    memmove(&dev->svga.vram[da], &dev->svga.vram[sa], len);
    mark_changed(dev, da, len);
}

/* Whole-tile copy of [c0, c1] x [r0, r1] when both surfaces are tiled with
   matching tile phase. */
static void
copy_rect_tiled(savage_t *dev, const savage_engine_t *e, int xdir, int ydir, int c0, int c1, int r0, int r1)
{
    uint32_t mask = dev->vram_mask;
    uint8_t *vram = dev->svga.vram;
    int      tws  = (e->dst.bpb == 4) ? 5 : 6;
    int      tw   = 1 << tws;
    int      xlo  = (xdir > 0) ? (e->dx + c0) : (e->dx - c1);
    int      xhi  = (xdir > 0) ? (e->dx + c1) : (e->dx - c0);
    int      sxlo = (xdir > 0) ? (e->sx + c0) : (e->sx - c1);
    int      ftx0 = (xlo + tw - 1) >> tws;
    int      ftx1 = ((xhi + 1) >> tws) - 1;
    int      sftx0 = sxlo >> tws;

    for (int row = r0; row <= r1;) {
        int y  = e->dy + step_y(e, row);
        int ys = e->sy + step_y(e, row);

        if (((y & 15) == ((ydir > 0) ? 0 : 15)) && ((row + 15) <= r1) && (ftx0 <= ftx1)) {
            int      ytop  = (ydir > 0) ? y : (y - 15);
            int      ystop = (ydir > 0) ? ys : (ys - 15);
            uint32_t da    = bd_addr(dev, &e->dst, ftx0 << tws, ytop);
            uint32_t sa    = bd_addr(dev, &e->src, (sftx0 + (ftx0 - (xlo >> tws))) << tws, ystop);
            uint32_t len   = (uint32_t) (ftx1 - ftx0 + 1) << 11;

            if (((da + len - 1) <= mask) && ((sa + len - 1) <= mask) &&
                ((da == sa) || (sa >= (da + len)) || (da >= (sa + len)) || ((xdir > 0) ? (sa > da) : (sa < da)))) {
                int lc1 = (ftx0 << tws) - 1;
                int rc0 = (ftx1 + 1) << tws;

                memmove(&vram[da], &vram[sa], len);
                mark_changed(dev, da, len);
                if ((xlo <= lc1) || (rc0 <= xhi)) {
                    for (int k = 0; k < 16; k++) {
                        int yy  = e->dy + step_y(e, row + k);
                        int yys = e->sy + step_y(e, row + k);

                        if (xlo <= lc1) {
                            int lc_c0 = (xdir > 0) ? (xlo - e->dx) : (e->dx - lc1);
                            int lc_c1 = (xdir > 0) ? (lc1 - e->dx) : (e->dx - xlo);

                            copy_row_tiled(dev, e, xdir, lc_c0, lc_c1, yy, yys);
                        }
                        if (rc0 <= xhi) {
                            int rc_c0 = (xdir > 0) ? (rc0 - e->dx) : (e->dx - xhi);
                            int rc_c1 = (xdir > 0) ? (xhi - e->dx) : (e->dx - rc0);

                            copy_row_tiled(dev, e, xdir, rc_c0, rc_c1, yy, yys);
                        }
                    }
                }
                row += 16;
                continue;
            }
        }
        copy_row_tiled(dev, e, xdir, c0, c1, y, ys);
        row++;
    }
}

/* A screen-to-screen or solid rectangle, from engine state e: touches
   only e, video memory and its changed-page map, so render thread 0 can
   run it from a snapshot (s3_savage_engine_exec_deferred()) while the CPU
   thread goes on with dev->eng. */
static void
rect_from_screen_e(savage_t *dev, const savage_engine_t *e)
{
    int              src    = CMD_SRC(e->cmd);
    int              mono   = src_is_mono(src);
    int              transp = !!(e->cmd & CMD_SRC_TRANSPARENT);
    uint32_t         smask  = e->pmask;
    int              xdir   = (e->cmd & CMD_RECT_XP) ? 1 : -1;
    int              ydir   = (e->cmd & CMD_RECT_YP) ? 1 : -1;
    int              rop    = e->rop;
    int              fill   = 0;
    int              copy   = 0;
    uint32_t         C      = 0;
    int              c0;
    int              c1;
    int              r0;
    int              r1;

    /* Only the part of the rectangle inside the clip rectangle is drawn;
       pixels outside it neither read nor write the destination. */
    if (!clip_span(e->dx, xdir, e->w, e->cl, e->cr, &c0, &c1) ||
        !clip_span(e->dy, ydir, e->h, e->ct, e->cb, &r0, &r1))
        return;

    /* A result independent of the destination, from a constant source and
       pattern: a solid fill. */
    if (rop_no_d(rop) && ((src == SRC_SOLID) || (rop_no_s(rop) && !transp)) &&
        ((e->pat_kind == PK_SOLID) || (rop_no_p(rop) && !e->pat_transp))) {
        fill = 1;
        C    = rop3(rop, e->fg, e->fg, 0);
    } else if ((rop == 0xcc) && src_is_bd(src) && !mono && !transp && !e->pat_transp && (e->wmask == e->pmask) &&
               (e->src.bpp == e->dst.bpp) && (e->dst.acc == e->dst.bpb))
        copy = 1; /* SRCCOPY between surfaces of the same depth */

    /* A tiled solid fill with every pixel written whole: every pixel gets
       the same value, in any order. */
    if (fill && e->dst.tiled && (e->wmask == e->pmask) && (e->dst.acc == e->dst.bpb)) {
        int xlo = (xdir > 0) ? (e->dx + c0) : (e->dx - c1);
        int xhi = (xdir > 0) ? (e->dx + c1) : (e->dx - c0);
        int ylo = (ydir > 0) ? (e->dy + r0) : (e->dy - r1);
        int yhi = (ydir > 0) ? (e->dy + r1) : (e->dy - r0);

        if ((xlo >= 0) && (ylo >= 0)) {
            fill_rect_tiled(dev, e, xlo, xhi, ylo, yhi, C & e->pmask);
            return;
        }
    }

    if (copy && e->src.tiled && e->dst.tiled) {
        int tw  = (e->dst.bpb == 4) ? 32 : 64;
        int xlo = (xdir > 0) ? (e->dx + c0) : (e->dx - c1);
        int ylo = (ydir > 0) ? (e->dy + r0) : (e->dy - r1);
        int sxlo = (xdir > 0) ? (e->sx + c0) : (e->sx - c1);
        int sylo = (ydir > 0) ? (e->sy + r0) : (e->sy - r1);

        if ((xlo >= 0) && (ylo >= 0) && (sxlo >= 0) && (sylo >= 0) &&
            ((xlo & (tw - 1)) == (sxlo & (tw - 1))) && ((ylo & 15) == (sylo & 15))) {
            copy_rect_tiled(dev, e, xdir, ydir, c0, c1, r0, r1);
            return;
        }
    }

    for (int row = r0; row <= r1; row++) {
        int      y    = e->dy + step_y(e, row);
        int      ys   = e->sy + step_y(e, row);
        uint32_t mrow = 0;
        int      pk   = e->pat_kind;

        if (fill) {
            fill_row(dev, e, xdir, c0, c1, y, C);
            continue;
        }
        if (copy) {
            copy_row(dev, e, xdir, c0, c1, y, ys);
            continue;
        }
        /* The pattern row is the same for the whole row. */
        if (pk_is_mono(pk))
            mrow = pattern_mono_row(dev, e, y);

        for (int col = c0; col <= c1; col++) {
            int      x  = e->dx + step_x(e, col);
            int      xs = e->sx + step_x(e, col);
            uint32_t S;
            uint32_t P;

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
            switch (pk) {
                case PK_SOLID:
                    P = e->fg;
                    break;
                case PK_MONO_REGS:
                case PK_MONO_BD:
                    if ((mrow >> (7 - (x & 7))) & 1)
                        P = e->fg;
                    else if (e->pat_transp)
                        continue;
                    else
                        P = e->bg;
                    break;
                case PK_COLOR:
                    P = e->color_pat[((y & 7) << 3) | (x & 7)];
                    break;
                default:
                    P = px_read(dev, &e->pat, e->px + (x & 7), e->py + (y & 7));
                    break;
            }
            draw_px_sp(dev, e, x, y, S, P);
        }
    }
}

static void
rect_from_screen(savage_t *dev)
{
    rect_from_screen_e(dev, &dev->eng);
}

/* Monochrome host data is packed like an image transfer across the plane:
   each scanline starts on the next byte, not the next dword, and only the
   whole image is padded to a dword. SciTech SNAP sends a 20x20 mono
   rectangle as 15 dwords (20 rows of 3 bytes); Linux savagefb rounds the
   width of its multi-line mono blits up to 32 pixels for the same reason.
   A single scanline, as most drivers send, needs the same number of dwords
   either way. */
static int
host_mono_dwords(const savage_engine_t *e)
{
    return ((e->h * ((e->w + 7) >> 3)) + 3) >> 2;
}

static void
host_mono_dword(savage_t *dev, uint32_t val)
{
    savage_engine_t *e        = &dev->eng;
    int              transp   = !!(e->cmd & CMD_SRC_TRANSPARENT);
    int              row_bits = (e->w + 7) & ~7;
    int              y        = e->dy + step_y(e, e->cur_y);
    int              yvis     = (y >= e->ct) && (y <= e->cb);

    for (int b = 0; b < 4; b++) {
        uint8_t byte = val >> (b * 8);

        /* The padding at the end of the image. */
        if (e->cur_y >= e->h)
            break;

        /* Nothing to draw: a clipped row, or transparent background bits. */
        if (!yvis || (transp && !byte))
            e->row_px += 8;
        else {
            for (int bit = 7; bit >= 0; bit--) {
                if (e->row_px < e->w) {
                    int set = (byte >> bit) & 1;

                    if (set || !transp)
                        draw_px(dev, e->dx + step_x(e, e->row_px), y, set ? e->fg : e->bg);
                }
                e->row_px++;
            }
        }

        if (e->row_px >= row_bits) {
            e->row_px = 0;
            e->cur_y++;
            y    = e->dy + step_y(e, e->cur_y);
            yvis = (y >= e->ct) && (y <= e->cb);
        }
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

    /* SRCCOPY of whole pixels (1, 2 or 4 bytes, so a dword holds whole
       pixels and rows end on a dword): the pixels go straight to video
       memory, without the pattern, ROP and destination stages. */
    if ((e->rop == 0xcc) && !transp && !e->pat_transp && (e->wmask == e->pmask) && (bpb != 3) &&
        (e->dst.acc == bpb) && !e->pending_n) {
        int y   = e->dy + step_y(e, e->cur_y);
        int npx = 4 / bpb;

        if ((y >= e->ct) && (y <= e->cb)) {
            if (y >= 0) {
                uint32_t row = e->dst.offset + bd_row_off(&e->dst, y);

                if (!e->dst.tiled && (e->cmd & CMD_RECT_XP) && ((e->row_px + npx) <= e->w) &&
                    ((e->dx + e->row_px) >= e->cl) && ((e->dx + e->row_px + npx - 1) <= e->cr)) {
                    uint32_t a = (row + bd_col_off(&e->dst, e->dx + e->row_px)) & dev->vram_mask;

                    if ((a + 3) <= dev->vram_mask) {
                        uint32_t wv = (bpb == 4) ? (val & e->pmask) : val;

                        memcpy(&dev->svga.vram[a], &wv, 4);
                        dev->svga.changedvram[a >> 12] = changeframecount;
                        goto host_color_done;
                    }
                }
                for (int i = 0; i < npx; i++) {
                    int px = e->row_px + i;

                    if (px < e->w) {
                        int x = e->dx + step_x(e, px);

                        if ((x >= e->cl) && (x <= e->cr) && (x >= 0)) {
                            uint32_t S = (bpb == 4) ? val : ((val >> (i * bpb * 8)) & ((1u << (bpb * 8)) - 1));

                            vram_wr(dev, (row + bd_col_off(&e->dst, x)) & dev->vram_mask, bpb, S & e->pmask);
                        }
                    }
                }
            } else {
                for (int i = 0; i < npx; i++) {
                    int px = e->row_px + i;

                    if (px < e->w) {
                        int x = e->dx + step_x(e, px);

                        if ((x >= e->cl) && (x <= e->cr)) {
                            uint32_t S = (bpb == 4) ? val : ((val >> (i * bpb * 8)) & ((1u << (bpb * 8)) - 1));

                            vram_wr(dev, bd_addr(dev, &e->dst, x, y), bpb, S & e->pmask);
                        }
                    }
                }
            }
        }
host_color_done:
        e->row_px += npx;
        e->row_bits += 32;
        if (e->row_bits >= (row_bytes * 8)) {
            e->row_bits = 0;
            e->row_px   = 0;
            e->cur_y++;
        }
        return;
    }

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

/* Run the screen-to-screen or solid rectangle queued as marker idx, on
   render thread 0 (see rect_from_screen_queued()). */
void
s3_savage_engine_exec_deferred(savage_t *dev, int idx)
{
    rect_from_screen_e(dev, &dev->def_eng[idx & (SAVAGE_DEF_MAX - 1)]);
}

/* Bytes of video memory a descriptor's rows 0 to rows - 1 span, from its
   offset (a row of tiles more, for columns past its width). */
static uint32_t
bd_span(const savage_bd_t *bd, int rows)
{
    if (rows < 1)
        rows = 1;
    if (bd->tiled)
        return ((((uint32_t) (rows - 1) >> 4) + 2) * bd->tpr) << 11;
    return ((uint32_t) rows + 1) * bd->stride * (uint32_t) bd->bpb;
}

/* Video memory the rectangle in dev->eng writes (wr[]) or reads, as up to
   three ranges: the destination, a bitmap source and a bitmap pattern,
   rows 0 to the bottom of the rectangle (either Y direction). Returns
   the number of ranges. */
static int
rect_ranges(savage_t *dev, uint32_t *lo, uint32_t *hi, int *wr)
{
    savage_engine_t *e    = &dev->eng;
    int              src  = CMD_SRC(e->cmd);
    int              n    = 0;
    int              ymax = e->dy + e->h + 1;

    lo[n] = e->dst.offset;
    hi[n] = e->dst.offset + bd_span(&e->dst, ((e->dy > ymax) ? e->dy : ymax) + 1);
    wr[n] = 1;
    n++;
    if (src_is_bd(src)) {
        int sy = e->sy + e->h + 1;

        lo[n] = e->src.offset;
        hi[n] = e->src.offset + bd_span(&e->src, ((e->sy > sy) ? e->sy : sy) + 1);
        wr[n] = 0;
        n++;
    }
    if (pat_is_bd(CMD_PAT(e->cmd))) {
        lo[n] = e->pat.offset;
        hi[n] = e->pat.offset + bd_span(&e->pat, e->py + 9);
        wr[n] = 0;
        n++;
    }
    return n;
}

/* Wait for the queued 3D work that touches what the rectangle in dev->eng
   reads or writes (for rectangles drawn from host data as it arrives). */
static void
rect_sync(savage_t *dev)
{
    uint32_t lo[3];
    uint32_t hi[3];
    int      wr[3];
    int      n;

    if (!s3_savage_3d_pending(dev))
        return;
    n = rect_ranges(dev, lo, hi, wr);
    for (int i = 0; i < n; i++)
        s3_savage_3d_sync_range(dev, lo[i], hi[i] - lo[i], wr[i]);
}

/* A screen-to-screen or solid rectangle while 3D work is queued. If none
   of the queued jobs touches what it reads or writes, it runs now. Else
   (Unreal Tournament's MeTaL renderer clears the Z buffer with a SRCCOPY
   before every frame, Quake III that of each 3D model in its status bar)
   instead of waiting for the render threads, it is queued as a marker
   behind the triangles, from a copy of the engine state, and render
   thread 0 runs it once they are drawn; later jobs wait for it. */
static void
rect_from_screen_queued(savage_t *dev)
{
    savage_engine_t *e = &dev->eng;

    if (s3_savage_3d_pending(dev)) {
        uint32_t lo[3];
        uint32_t hi[3];
        int      wr[3];
        int      n    = rect_ranges(dev, lo, hi, wr);
        int      hit  = 0;
        int      last = 0;

        for (int i = 0; i < n; i++) {
            int job;

            if (s3_savage_3d_range_job(dev, lo[i], hi[i] - lo[i], wr[i], &job)) {
                if (!hit || ((int) (job - last) > 0))
                    last = job;
                hit = 1;
            }
        }
        if (hit && ((e->dy + e->h + 1) < 4096)) {
            int idx = dev->def_wr & (SAVAGE_DEF_MAX - 1);
            int job;

            /* The snapshot in this ring entry is free once its marker ran. */
            if (dev->def_used[idx])
                s3_savage_3d_wait_job(dev, dev->def_job[idx]);
            dev->def_eng[idx] = *e;
            job               = s3_savage_3d_queue_marker(dev, idx, lo, hi, wr, n);
            if (job >= 0) {
                dev->def_job[idx]  = job;
                dev->def_used[idx] = 1;
                dev->def_wr++;
                return;
            }
        }
        if (hit)
            s3_savage_3d_wait_job(dev, last);
        /* Written behind queued triangles: no stale decoded texels. */
        s3_savage_3d_invalidate_tex(dev);
    }
    rect_from_screen(dev);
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
        if (src_is_mono(src) && src_is_bd(src)) {
            e->src.bpp = 1;
            bd_derive(&e->src);
        }
        if (pat_is_bd(pat))
            setup_bd_operand(dev, &e->pat, pat_bd_sel(pat), &i);
        setup_clip(dev, &i);
        setup_colors(dev, &i);
    }
    engine_prepare(dev);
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

    /* Rectangles from host data draw it as it comes from the BCI: queued
       3D work that touches what they read or write finishes first. The
       others (inline patterns included, once the pattern is in) run or
       queue in rect_from_screen_queued(). */
    if ((src == SRC_COLOR) || (src == SRC_MONO)) {
        rect_sync(dev);
        s3_savage_3d_invalidate_tex(dev);
    }

    /* The inline pattern follows every rectangle, continuations included:
       the Windows 2000 driver sends PATINVERT (ROP 5Ah) rectangles as one
       command and continuation groups of XY, WH and the 8x8 mono pattern. */
    if (pat == 3) {
        e->data_left = 2;
        e->state     = BCI_POSTDATA;
        return;
    }
    if (pat == 2) {
        e->data_left = (64 * bd_bytes(&e->dst) + 3) >> 2;
        e->state     = BCI_POSTDATA;
        return;
    }

    if ((src == SRC_COLOR) || (src == SRC_MONO)) {
        if (src == SRC_MONO)
            e->data_left = host_mono_dwords(e);
        else
            e->data_left = e->h * (((e->w * bd_bytes(&e->dst)) + 3) >> 2);
        e->state = e->data_left ? BCI_HOSTDATA : BCI_IDLE;
        return;
    }

    rect_from_screen_queued(dev);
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
            e->data_left = host_mono_dwords(e);
        else
            e->data_left = e->h * (((e->w * bd_bytes(&e->dst)) + 3) >> 2);
        e->state = e->data_left ? BCI_HOSTDATA : BCI_IDLE;
        return;
    }
    rect_from_screen_queued(dev);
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
    engine_prepare(dev);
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

    /* Plain Bresenham: the high word of the step dword is the axial
       increment (2 * minor delta), the low word the diagonal increment
       (2 * minor - 2 * major), and the error term starts at
       2 * minor - major. A pixel steps along the minor axis as well when
       the error is not negative. That is what the S3 Windows 9x driver
       sends (gamma curves in its S3 Gamma tab, polylines). */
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
            err += k_diag;
        } else
            err += k_axial;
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
    engine_prepare(dev);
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

        /* Byte text: a byte of transparent background covers up to eight
           pixels of one row, with nothing to draw; so does any byte of a row
           outside the clip rectangle. */
        if (!packed && ((transp && !byte) || (e->cur_y < e->h && (((e->dy + e->cur_y) < e->ct) ||
                                                                   ((e->dy + e->cur_y) > e->cb) ||
                                                                   ((e->dy + e->cur_y) < 0))))) {
            if (e->cur_y >= e->h)
                return;
            if ((e->w - e->row_px) <= 8) {
                e->row_px = 0;
                e->cur_y++;
            } else
                e->row_px += 8;
            continue;
        }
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

    uint32_t old;

    idx &= 0xff;
    old                = dev->s3d.regs[idx];
    dev->s3d.regs[idx] = val;
    switch (idx) {
        /* Background and foreground colors, for commands that do not send
           their own (SciTech SNAP sets them here before its fills). */
        case 0xd5:
            e->bg = val;
            break;
        case 0xd6:
            e->fg = val;
            break;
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
            s3_savage_3d_reg_write(dev, idx, old, val);
            break;
    }
}

static void
dma_execute(savage_t *dev, uint32_t cmd)
{
    uint32_t       addr  = dev->s3d.regs[0x51] & ~3;
    uint32_t       count = ((cmd & 0xffff) + 1) * 2;
    uint32_t       page  = ~0u;
    const uint8_t *ptr   = NULL;

    if (engine_dma_depth > 4)
        return;
    engine_dma_depth++;
    for (uint32_t n = 0; n < count; n++) {
        uint32_t p = addr & ~0xfffu;
        uint32_t dw;

        if (p != page) {
            page = p;
            ptr  = agpgart_bus_ptr(page, 0x1000);
        }
        if (ptr)
            memcpy(&dw, ptr + (addr & 0xfffu), 4);
        else
            dw = mem_readl_phys(addr);
        s3_savage_bci_process(dev, dw);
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
        int pat = CMD_PAT(e->last_cmd);

        /* Text draws as its data comes: let queued triangles finish.
           Rectangles wait in rect_execute() as needed. */
        if (((e->last_cmd >> 24) & 0xf0) == 0x60)
            s3_savage_engine_sync(dev);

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

    /* Everything but 3D drawing, register loads, command DMA, WAIT, page
       flips (which wait at vertical blank, see s3_savage_apply_flip()),
       NOPs (which only load the clip rectangle), rectangles and scanlines
       (which wait in rect_execute() as needed) and event tags without an
       interrupt (queued behind the triangles) reads or writes video memory
       or reports progress: let queued triangles finish first. */
    if (!(((op >= 0x80) && (op <= 0x8f)) || (op == 0x96) || ((op >= 0xa0) && (op <= 0xaf)) || ((op & 0xf8) == 0xc0) ||
          ((op >= 0x40) && (op <= 0x4b)) || ((op >= 0x50) && (op <= 0x53)) ||
          ((op == 0x98) && !(dev->subsys_cntl & 0x20))))
        s3_savage_engine_sync(dev);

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
            if (!(dev->subsys_cntl & 0x20) && s3_savage_3d_pending(dev) &&
                s3_savage_3d_queue_tag(dev, val & 0xffff, !!(val & 0x00400000))) {
                if (dev->shadow_status & 1)
                    s3_savage_shadow_watch(dev);
                break;
            }
            s3_savage_engine_sync(dev);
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
static void s3_savage_engine_apply_pending(savage_t *dev);

void
s3_savage_engine_vblank(savage_t *dev)
{
    s3_savage_engine_apply_pending(dev);
}

/* Apply the pending flip and run the queued commands up to the next one. */
static void
s3_savage_engine_apply_pending(savage_t *dev)
{
    savage_engine_t *e = &dev->eng;

    if (!dev->streams.flip_pending || e->draining)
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

/* Complete every pending and queued page flip now, running the commands
   queued behind them. */
static void
s3_savage_engine_flush_flips(savage_t *dev)
{
    int n = 0;

    while (dev->streams.flip_pending && (n++ < 64))
        s3_savage_engine_apply_pending(dev);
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

static void
s3_savage_apply_flip(savage_t *dev)
{
    /* The flip loads the primary stream address registers themselves, so
       reading them back gives the address on display. */
    dev->streams.flip_pending = 0;
    dev->streams.pri_fb0      = dev->streams.flip_addr;
    dev->streams.pri_fb1      = dev->streams.flip_addr;
    dev->streams.regs[(0x81c0 - 0x8180) >> 2] = dev->streams.flip_addr;
    dev->streams.regs[(0x81c4 - 0x8180) >> 2] = dev->streams.flip_addr;
    s3_savage_update_display_start(dev);
    /* The surface shown is complete: the triangles queued before the flip
       are drawn. With tiled scanout that is waited for when the frame
       starts to show (s3_savage_render_tiled()), not now, so the commands
       held behind the flip go on meanwhile. */
    if (dev->disp_tile_bpb && s3_savage_3d_pending(dev)) {
        dev->flip_sync_job     = s3_savage_3d_tail(dev) - 1;
        dev->flip_sync_pending = 1;
    } else {
        s3_savage_engine_sync(dev);
        dev->flip_sync_pending = 0;
    }
}

void
s3_savage_engine_reset(savage_t *dev)
{
    savage_engine_t *e = &dev->eng;

    /* Queued 3D work (and event tags) lands before the reset. */
    s3_savage_engine_sync(dev);
    e->q_head = e->q_tail = 0;
    e->draining           = 0;
    dev->streams.flip_pending = 0;
    dev->flip_sync_pending    = 0;
    memset(dev->def_used, 0, sizeof(dev->def_used));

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
    timer_add(&dev->shadow_timer, s3_savage_shadow_timer, dev, 0);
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

/* Work out the layout of the five tiled surface apertures. */
void
s3_savage_aperture_update(savage_t *dev)
{
    for (int i = 0; i < 5; i++) {
        savage_aperture_t *a        = &dev->aper[i];
        uint32_t           reg      = dev->tiled_surf[i];
        uint32_t           width    = (reg >> 20) & 0x3f; /* tiles */
        int                bpb;
        uint32_t           pitch;

        if ((reg >> 30) < 2) {
            /* 4/8 bpp surfaces are not tiled on the Savage4. */
            a->bpb = 0;
            continue;
        }
        bpb = ((reg >> 30) == 2) ? 2 : 4;

        /* The aperture has a fixed pitch (4 KB at 16 bpp, 8 KB at 32 bpp)
           in the MS-1 tile mode (MM850C bit 15) and for surfaces with bit
           29 (the "Y range" flag) clear: S3's Windows NT 4 driver programs
           81000000h / C2000000h at 1024x768x16 / x32 and writes its rows
           4 / 8 KB apart. With bit 29 set the pitch is the surface width
           rounded up to a power of two, at least 2 KB at 16 bpp and 4 KB
           at 32 bpp (X.Org GetTileAperturePitch2000; S3's Windows 9x driver
           at 1024x768x16 = 2 KB and 800x600x32 = 4 KB, the Windows 2000
           driver at 1024x768x32 = 4 KB). */
        if ((dev->advfunc_cntl & 0x8000) || !(reg & 0x20000000) || !width)
            pitch = (bpb == 2) ? 0x1000 : 0x2000;
        else {
            pitch = (bpb == 2) ? 0x800 : 0x1000;
            while (pitch < (width << 7))
                pitch <<= 1;
        }

        a->bpb         = bpb;
        a->pitch_shift = 0;
        while ((1u << a->pitch_shift) < pitch)
            a->pitch_shift++;
        /* Bits 19:0: surface offset in 32-byte units. The S3 Windows 9x
           driver points surface 2 at each DirectDraw back buffer in turn
           before locking it (A0A05500h for a 640x480x16 buffer at AA000h). */
        a->base = (reg & 0xfffff) << 5;
        /* A surface without a width is as wide as the aperture pitch. */
        a->tpr = width ? width : (pitch >> 7);
    }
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
    uint32_t          old;

    if (addr >= 0x8300) {
        s->regs[0x20 + ((addr - 0x8300) >> 2)] = val;
        return;
    }
    /* The hardware loads the primary stream addresses when it executes a
       BCI page flip; here a flip waits for vertical blank and holds back
       the commands after it. A direct write comes later in the guest's
       order than every flip already submitted, so those flips are
       completed first, or they land afterwards and put the old address
       back (S3's Windows 9x driver writes the desktop address while a
       full-screen program's last flips are still queued, leaving its
       final frame on the screen). This comes before the check below: the
       desktop address can equal the register while flips are pending. */
    if ((addr == 0x81c0) || (addr == 0x81c4))
        s3_savage_engine_flush_flips(dev);

    old                           = s->regs[(addr - 0x8180) >> 2];
    s->regs[(addr - 0x8180) >> 2] = val;
    /* Drivers rewrite these registers often (the frame buffer address on
       every flip, the whole set on every overlay update). */
    if (old == val)
        return;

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

    switch (addr) {
        case 0x81c0:
        case 0x81c4:
            /* Display start only (flips, panning). */
            s3_savage_update_display_start(dev);
            break;
        case 0x81c8:
        case 0x81cc:
            /* Primary stream: display start, pitch, tiling and the
               double-buffer select (which also picks the overlay buffer). */
            svga->fullchange = svga->monitor->mon_changeframecount;
            svga_recalctimings(svga);
            break;
        case 0x8190:
        case 0x81a0:
        case 0x81d0:
        case 0x81d4:
        case 0x81d8:
        case 0x81f8:
        case 0x81fc:
            /* Overlay format, composition, buffers, position and size. The
               lines the overlay leaves need redrawing; the ones it covers
               are redrawn every frame. */
            s3_savage_overlay_recalc(dev);
            svga->fullchange = svga->monitor->mon_changeframecount;
            break;
        default:
            /* Colour key, scaling, colour adjustment and the registers the
               emulation does not use: the overlay is redrawn every frame on
               the lines it covers, which picks these up. */
            break;
    }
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
    p    = &svga->monitor->target_buffer->line[displine][svga->x_add + svga->overlay_latch.x];

    /* Visible width, and the source column of each pixel as a fraction
       stepped exactly: sx = (x * src_w) / ov_w. */
    {
        int      ov_w = svga->overlay_latch.cur_xsize;
        int      n     = ov_w;
        int      sw    = s->sec_src_w;
        int      qi    = ov_w ? (sw / ov_w) : 0;
        int      ri    = ov_w ? (sw % ov_w) : 0;
        int      sx    = 0;
        int      rem   = 0;
        int      last  = -1;
        uint32_t lcol  = 0;
        uint32_t key   = s->chroma_ctrl & 0xffffff;
        uint32_t k32   = key;
        uint32_t mask  = dev->vram_mask;
        uint32_t pa0   = 0;

        if (n > (svga->hdisp - svga->overlay_latch.x))
            n = svga->hdisp - svga->overlay_latch.x;
        if (keyed) {
            if (svga->bpp == 16)
                k32 = video_16to32[((key >> 8) & 0xf800) | ((key >> 5) & 0x07e0) | ((key >> 3) & 0x1f)] & 0xffffff;
            else if (svga->bpp == 15)
                k32 = video_15to32[((key >> 9) & 0x7c00) | ((key >> 6) & 0x03e0) | ((key >> 3) & 0x1f)] & 0xffffff;
            pa0 = (svga->memaddr_latch << 2) + (uint32_t) (displine - svga->y_add) * (svga->rowoffset << 3) +
                  svga->overlay_latch.x;
        }

        for (int x = 0; x < n; x++) {
            uint32_t a;
            uint32_t col;

            if (x) {
                sx += qi;
                rem += ri;
                if (rem >= ov_w) {
                    sx++;
                    rem -= ov_w;
                }
            }

            if (keyed) {
                /* Color key on the primary stream: compare the displayed pixel. */
                if (svga->bpp == 8) {
                    if (svga->vram[(pa0 + x) & mask] != (key & 0xff))
                        continue;
                } else if (((p[x] & 0xffffff) != key) && ((p[x] & 0xffffff) != k32))
                    continue;
            }

            /* Horizontally stretched pixels repeat the previous source pixel. */
            if (sx == last) {
                p[x] = lcol;
                continue;
            }

            switch (fmt) {
                case 1: /* YCbCr 4:2:2 (YUY2) */
                case 2:
                case 4: {
                    uint8_t *d;

                    a   = (base + (sx & ~1) * 2) & mask;
                    d   = &svga->vram[a];
                    col = yuv_to_rgb((sx & 1) ? d[2] : d[0], d[1], d[3]);
                    break;
                }
                case 3: /* KRGB 1555 */
                    a   = (base + sx * 2) & mask;
                    col = video_15to32[*(uint16_t *) &svga->vram[a & ~1] & 0x7fff];
                    break;
                case 5: /* RGB 565 */
                    a   = (base + sx * 2) & mask;
                    col = video_16to32[*(uint16_t *) &svga->vram[a & ~1]];
                    break;
                case 6: /* RGB 888 */
                    a   = (base + sx * 3) & mask;
                    col = svga->vram[a] | (svga->vram[(a + 1) & mask] << 8) | (svga->vram[(a + 2) & mask] << 16);
                    break;
                default: /* XRGB 8888 */
                    a   = (base + sx * 4) & mask;
                    col = *(uint32_t *) &svga->vram[a & ~3] & 0xffffff;
                    break;
            }
            last = sx;
            lcol = col;
            p[x] = col;
        }
    }
}
