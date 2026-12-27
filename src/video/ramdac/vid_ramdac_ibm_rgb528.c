/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the IBM RGB 528 true colour RAMDAC, and of the
 *          RGB 525 it extends.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2020 Miran Grca.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/mem.h>
#include <86box/timer.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/plat_unused.h>

typedef union ibm_rgb528_pixel8_t {
    uint8_t pixel;
    struct {
        uint8_t b : 2;
        uint8_t g : 3;
        uint8_t r : 2;
    };
} ibm_rgb528_pixel8_t;

typedef union ibm_rgb528_pixel32_t {
    uint32_t pixel;
    struct {
        uint8_t b;
        uint8_t g;
        uint8_t r;
        uint8_t a;
    };
} ibm_rgb528_pixel32_t;

typedef struct ibm_rgb528_ramdac_t {
    int                  type;
    PALETTE              extpal;
    uint32_t             extpallook[256];
    uint8_t              indexed_data[2048];
    uint8_t              cursor32_data[256];
    uint8_t              cursor64_data[1024];
    uint8_t              palettes[3][256];
    ibm_rgb528_pixel32_t extra_pal[4];
    int16_t              hwc_y;
    int16_t              hwc_x;
    uint16_t             index;
    uint16_t             smlc_part;
    uint8_t              cmd_r0;
    uint8_t              cmd_r1;
    uint8_t              cmd_r2;
    uint8_t              cmd_r3;
    uint8_t              cmd_r4;
    uint8_t              status;
    uint8_t              indx_cntl;
    uint8_t              cursor_array;
    uint8_t              cursor_hotspot_x;
    uint8_t              cursor_hotspot_y;
    uint8_t              misc_clock;
    uint8_t              pix_f_ref_div;
    uint8_t              pix_f[16];
    uint8_t              pix_n[8];
    uint8_t              pix_m[8];
    float                ref_clock;
    uint8_t              port_sel_only;
} ibm_rgb528_ramdac_t;

/* Pixels converted at a time: whole groups of the port at every format. */
#define RGB528_CHUNK 256

/* How a line gets from display memory to the screen. */
typedef struct ibm_rgb528_line_t {
    const ibm_rgb528_ramdac_t *ramdac;
    int                        bpp;   /* in display memory, 16 for 15 as well */
    int                        group; /* bytes the port reads at a time */
    int                        step;  /* bytes the address moves by after a group, 0 if it stays */
    int                        no_port; /* nothing is read: all pixels are 0 */
    int                        swap_word;
    int                        swap_rb;  /* 15 and 16 tell 5:5:5 from 5:6:5 */
    uint32_t                   invert; /* colour bits with the other polarity */
    uint32_t                   expand; /* 0x030303 to fill up 6-bit colours */
    uint32_t                   lut[3][256];
    void (*convert)(const struct ibm_rgb528_line_t *line, uint32_t *restrict p, const uint8_t *restrict src, int count);
} ibm_rgb528_line_t;

static inline uint32_t
ibm_rgb528_expand(const ibm_rgb528_line_t *line, uint32_t val)
{
    return val | ((val >> 6) & line->expand);
}

/* A colour through the palette, each component on its own. */
static inline uint32_t
ibm_rgb528_look_up(const ibm_rgb528_line_t *line, uint32_t val)
{
    const ibm_rgb528_ramdac_t *ramdac = line->ramdac;

    return ibm_rgb528_expand(line, (ramdac->palettes[0][(val >> 16) & 0xff] << 16) | (ramdac->palettes[1][(val >> 8) & 0xff] << 8) | ramdac->palettes[2][val & 0xff]);
}

static inline uint16_t
ibm_rgb528_read16(const uint8_t *src)
{
    uint16_t dat;

    memcpy(&dat, src, sizeof(dat));
    return dat;
}

static inline uint32_t
ibm_rgb528_read32(const uint8_t *src)
{
    uint32_t dat;

    memcpy(&dat, src, sizeof(dat));
    return dat;
}

static void
ibm_rgb528_convert_4bpp(const ibm_rgb528_line_t *line, uint32_t *restrict p, const uint8_t *restrict src, int count)
{
    for (int i = 0; i < count; i++)
        p[i] = line->lut[0][(i & 1) ? (src[i >> 1] & 0x0f) : (src[i >> 1] >> 4)];
}

static void
ibm_rgb528_convert_4bpp_swapped(const ibm_rgb528_line_t *line, uint32_t *restrict p, const uint8_t *restrict src, int count)
{
    for (int i = 0; i < count; i++)
        p[i] = line->lut[0][(i & 1) ? (src[i >> 1] >> 4) : (src[i >> 1] & 0x0f)];
}

static void
ibm_rgb528_convert_8bpp(const ibm_rgb528_line_t *line, uint32_t *restrict p, const uint8_t *restrict src, int count)
{
    for (int i = 0; i < count; i++)
        p[i] = line->lut[0][src[i]];
}

static void
ibm_rgb528_convert_8bpp_direct(UNUSED(const ibm_rgb528_line_t *line), uint32_t *restrict p, const uint8_t *restrict src, int count)
{
    for (int i = 0; i < count; i++)
        p[i] = src[i] * 0x010101;
}

static void
ibm_rgb528_convert_15bpp(const ibm_rgb528_line_t *line, uint32_t *restrict p, const uint8_t *restrict src, int count)
{
    for (int i = 0; i < count; i++) {
        const uint16_t dat = ibm_rgb528_read16(&src[i * 2]);

        p[i] = line->lut[0][(dat >> 10) & 0x1f] | line->lut[1][(dat >> 5) & 0x1f] | line->lut[2][dat & 0x1f];
    }
}

static void
ibm_rgb528_convert_15bpp_direct(UNUSED(const ibm_rgb528_line_t *line), uint32_t *restrict p, const uint8_t *restrict src, int count)
{
    const uint32_t *restrict table = video_15to32;

    for (int i = 0; i < count; i++)
        p[i] = table[ibm_rgb528_read16(&src[i * 2]) & 0x7fff] & 0xffffff;
}

/* Bit 15 selects between the palette and direct colour. */
static void
ibm_rgb528_convert_15bpp_mixed(const ibm_rgb528_line_t *line, uint32_t *restrict p, const uint8_t *restrict src, int count)
{
    for (int i = 0; i < count; i++) {
        const uint16_t dat = ibm_rgb528_read16(&src[i * 2]) ^ line->invert;

        if (dat & 0x8000)
            p[i] = video_15to32[dat & 0x7fff] & 0xffffff;
        else
            p[i] = line->lut[0][(dat >> 10) & 0x1f] | line->lut[1][(dat >> 5) & 0x1f] | line->lut[2][dat & 0x1f];
    }
}

static void
ibm_rgb528_convert_16bpp(const ibm_rgb528_line_t *line, uint32_t *restrict p, const uint8_t *restrict src, int count)
{
    for (int i = 0; i < count; i++) {
        const uint16_t dat = ibm_rgb528_read16(&src[i * 2]);

        p[i] = line->lut[0][dat >> 11] | line->lut[1][(dat >> 5) & 0x3f] | line->lut[2][dat & 0x1f];
    }
}

static void
ibm_rgb528_convert_16bpp_direct(UNUSED(const ibm_rgb528_line_t *line), uint32_t *restrict p, const uint8_t *restrict src, int count)
{
    const uint32_t *restrict table = video_16to32;

    for (int i = 0; i < count; i++)
        p[i] = table[ibm_rgb528_read16(&src[i * 2])] & 0xffffff;
}

static void
ibm_rgb528_convert_24bpp(const ibm_rgb528_line_t *line, uint32_t *restrict p, const uint8_t *restrict src, int count)
{
    for (int i = 0; i < count; i++)
        p[i] = ibm_rgb528_look_up(line, ibm_rgb528_read32(&src[i * 3]));
}

static void
ibm_rgb528_convert_24bpp_direct(UNUSED(const ibm_rgb528_line_t *line), uint32_t *restrict p, const uint8_t *restrict src, int count)
{
    for (int i = 0; i < count; i++)
        p[i] = ibm_rgb528_read32(&src[i * 3]) & 0xffffff;
}

static void
ibm_rgb528_convert_32bpp(const ibm_rgb528_line_t *line, uint32_t *restrict p, const uint8_t *restrict src, int count)
{
    for (int i = 0; i < count; i++)
        p[i] = ibm_rgb528_look_up(line, ibm_rgb528_read32(&src[i * 4]));
}

static void
ibm_rgb528_convert_32bpp_direct(UNUSED(const ibm_rgb528_line_t *line), uint32_t *restrict p, const uint8_t *restrict src, int count)
{
    for (int i = 0; i < count; i++)
        p[i] = ibm_rgb528_read32(&src[i * 4]) & 0xffffff;
}

/* Bit 24 selects between the palette and direct colour. */
static void
ibm_rgb528_convert_32bpp_mixed(const ibm_rgb528_line_t *line, uint32_t *restrict p, const uint8_t *restrict src, int count)
{
    for (int i = 0; i < count; i++) {
        const uint32_t dat = ibm_rgb528_read32(&src[i * 4]) ^ line->invert;

        p[i] = (dat & 0x01000000) ? (dat & 0xffffff) : ibm_rgb528_look_up(line, dat);
    }
}

/* Reads the groups that hold the next count pixels and moves the address past
   those that are used up. The address wraps between groups, not within one,
   except at 24bpp, where a group is made of three reads. */
static void
ibm_rgb528_fetch(svga_t *svga, const ibm_rgb528_line_t *line, uint8_t *restrict buf, int count)
{
    const uint32_t mask   = svga->vram_display_mask;
    const int      pixels = (line->group * 8) / line->bpp; /* in a group */
    const int      groups = (count + pixels - 1) / pixels;
    const int      done   = count / pixels;
    const uint32_t bytes  = groups * line->group;

    if ((line->step == line->group) && !(mask & (mask + 1)) && (svga->memaddr <= mask) && ((mask - svga->memaddr) >= (bytes - 1))) {
        memcpy(buf, &svga->vram[svga->memaddr], bytes);
        svga->memaddr = (svga->memaddr + (done * line->group)) & mask;
        return;
    }

    for (int i = 0; i < groups; i++, buf += line->group) {
        if (line->bpp == 24) {
            for (int j = 0; j < 24; j += 8)
                memcpy(&buf[j], &svga->vram[(svga->memaddr + j) & mask], 8);
        } else
            memcpy(buf, &svga->vram[svga->memaddr], line->group);
        if ((i < done) && line->step)
            svga->memaddr = (svga->memaddr + line->step) & mask;
    }
}

/* Exchanges the halves of every 64 bits. */
static void
ibm_rgb528_swap_words(uint8_t *buf, int bytes)
{
    for (int i = 0; i < bytes; i += 8) {
        uint64_t dat;

        memcpy(&dat, &buf[i], sizeof(dat));
        dat = (dat << 32) | (dat >> 32);
        memcpy(&buf[i], &dat, sizeof(dat));
    }
}

static void
ibm_rgb528_swap_red_blue(uint8_t *buf, const ibm_rgb528_line_t *line, int count)
{
    switch (line->bpp) {
        case 16:
            for (int i = 0; i < count; i++) {
                uint16_t dat = ibm_rgb528_read16(&buf[i * 2]);

                if (line->swap_rb == 16)
                    dat = (dat >> 11) | (dat & 0x07e0) | (dat << 11);
                else
                    dat = ((dat >> 10) & 0x001f) | (dat & 0x83e0) | ((dat & 0x001f) << 10);
                memcpy(&buf[i * 2], &dat, sizeof(dat));
            }
            break;
        case 24:
            for (int i = 0; i < count; i++) {
                const uint8_t temp = buf[i * 3];

                buf[i * 3]       = buf[(i * 3) + 2];
                buf[(i * 3) + 2] = temp;
            }
            break;
        case 32:
            for (int i = 0; i < count; i++) {
                uint32_t dat = ibm_rgb528_read32(&buf[i * 4]);

                dat = (dat & 0xff00ff00) | ((dat >> 16) & 0xff) | ((dat & 0xff) << 16);
                memcpy(&buf[i * 4], &dat, sizeof(dat));
            }
            break;

        default:
            break;
    }
}

/* Where to draw the current line; NULL if there is nowhere to, or if nothing
   on it has changed. */
static uint32_t *
ibm_rgb528_start_line(svga_t *svga)
{
    const uint8_t *changed = &svga->changedvram[svga->memaddr >> 12];

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return NULL;

    if (!(changed[0] || changed[1] || changed[2] || svga->fullchange))
        return NULL;

    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    return &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];
}

static void
ibm_rgb528_draw_line(svga_t *svga, uint32_t *p, const ibm_rgb528_line_t *line)
{
    /* As 64-bit words only for the alignment; 24bpp reads a byte past the last pixel. */
    uint64_t  words[(RGB528_CHUNK / 2) + 1];
    uint8_t  *buf = (uint8_t *) words;
    uint32_t  pixels[RGB528_CHUNK];
    const int total = svga->hdisp + svga->scrollcache + 1;

    for (int x = 0; x < total; x += RGB528_CHUNK) {
        const int count = ((total - x) < RGB528_CHUNK) ? (total - x) : RGB528_CHUNK;

        if (line->no_port)
            memset(buf, 0, sizeof(words));
        else
            ibm_rgb528_fetch(svga, line, buf, count);
        if (line->swap_word)
            ibm_rgb528_swap_words(buf, ((count * line->bpp) + 7) >> 3);
        if (line->swap_rb)
            ibm_rgb528_swap_red_blue(buf, line, count);

        if (svga->lowres) {
            line->convert(line, pixels, buf, count);
            for (int i = 0; i < count; i++)
                p[(x + i) * 2] = p[((x + i) * 2) + 1] = pixels[i];
        } else
            line->convert(line, &p[x], buf, count);
    }
}

/* Width of the VRAM port in bytes. 128 bits draw the same as 64 but for where
   the address wraps. */
static int
ibm_rgb528_port_bytes(const ibm_rgb528_ramdac_t *ramdac)
{
    switch (ramdac->indexed_data[0x70] & 0x03) {
        case 0x01:
            return 8;
        case 0x03:
            return 16;

        default:
            return 4;
    }
}

static void
ibm_rgb528_init_line(ibm_rgb528_line_t *line, const svga_t *svga, int bpp, int group)
{
    const ibm_rgb528_ramdac_t *ramdac = (ibm_rgb528_ramdac_t *) svga->ramdac;

    line->ramdac    = ramdac;
    line->bpp       = bpp;
    line->group     = group;
    line->step      = group;
    line->swap_word = (group >= 8) && (ramdac->indexed_data[0x72] & 0x10);
    line->no_port   = 0;
    line->swap_rb   = 0;
    line->invert    = 0;
    line->expand    = ((svga->ramdac_type != RAMDAC_8BIT) && !(ramdac->indexed_data[0x07] & 0x80)) ? 0x030303 : 0x000000;
}

/* The first count palette entries from base, as whole colours. */
static void
ibm_rgb528_load_palette(ibm_rgb528_line_t *line, int base, int count)
{
    const uint8_t *restrict r = &line->ramdac->palettes[0][base];
    const uint8_t *restrict g = &line->ramdac->palettes[1][base];
    const uint8_t *restrict b = &line->ramdac->palettes[2][base];

    for (int i = 0; i < count; i++)
        line->lut[0][i] = (r[i] << 16) | (g[i] << 8) | b[i];
}

void
ibm_rgb528_render_4bpp(svga_t *svga)
{
    const ibm_rgb528_ramdac_t *ramdac = (ibm_rgb528_ramdac_t *) svga->ramdac;
    uint32_t                  *p      = ibm_rgb528_start_line(svga);
    ibm_rgb528_line_t          line;

    if (p == NULL)
        return;

    ibm_rgb528_init_line(&line, svga, 4, ibm_rgb528_port_bytes(ramdac));
    if ((ramdac->indexed_data[0x70] & 0x03) == 0x02)
        line.step = 0; /* no such port width */

    /* 4 BPP always goes through the palette. */
    ibm_rgb528_load_palette(&line, (ramdac->indexed_data[0x07] & 0x0f) << 4, 16);
    line.convert = (ramdac->indexed_data[0x72] & 0x21) ? ibm_rgb528_convert_4bpp_swapped : ibm_rgb528_convert_4bpp;

    ibm_rgb528_draw_line(svga, p, &line);
}

void
ibm_rgb528_render_8bpp(svga_t *svga)
{
    const ibm_rgb528_ramdac_t *ramdac = (ibm_rgb528_ramdac_t *) svga->ramdac;
    uint32_t                  *p      = ibm_rgb528_start_line(svga);
    ibm_rgb528_line_t          line;

    if (p == NULL)
        return;

    ibm_rgb528_init_line(&line, svga, 8, ibm_rgb528_port_bytes(ramdac));
    if ((ramdac->indexed_data[0x70] & 0x03) == 0x02)
        line.step = 0; /* no such port width */

    if (ramdac->indexed_data[0x0b] & 0x01) {
        /* Palette bypass: the same value goes to all three DACs. */
        line.convert = ibm_rgb528_convert_8bpp_direct;
    } else {
        ibm_rgb528_load_palette(&line, 0, 256);
        line.convert = ibm_rgb528_convert_8bpp;
    }

    ibm_rgb528_draw_line(svga, p, &line);
}

void
ibm_rgb528_render_15_16bpp(svga_t *svga)
{
    const ibm_rgb528_ramdac_t *ramdac   = (ibm_rgb528_ramdac_t *) svga->ramdac;
    const uint8_t              b16_dcol = ramdac->indexed_data[0x0c] >> 6;
    const bool                 is_565   = (ramdac->indexed_data[0x0c] & 0x02) && (b16_dcol != 0x01);
    uint32_t                  *p        = ibm_rgb528_start_line(svga);
    ibm_rgb528_line_t          line;

    if (p == NULL)
        return;

    ibm_rgb528_init_line(&line, svga, 16, (ramdac->indexed_data[0x70] & 0x01) ? 8 : 4);
    if (ramdac->indexed_data[0x72] & 0x80)
        line.swap_rb = is_565 ? 16 : 15;
    if (ramdac->indexed_data[0x0c] & 0x20)
        line.invert = 0x8000;

    if (b16_dcol >= 0x02)
        line.convert = is_565 ? ibm_rgb528_convert_16bpp_direct : ibm_rgb528_convert_15bpp_direct;
    else {
        /* Each component indexes the palette on its own, either within a
           partition or spread over all of it. */
        const bool    sparse    = !(ramdac->indexed_data[0x0c] & 0x01);
        const uint8_t partition = (ramdac->indexed_data[0x07] & (is_565 ? 0x0c : 0x0e)) << 4;

        for (int i = 0; i < 32; i++) {
            const int index = sparse ? (i << 3) : (partition | i);

            line.lut[0][i] = ibm_rgb528_expand(&line, ramdac->palettes[0][index] << 16);
            line.lut[2][i] = ibm_rgb528_expand(&line, ramdac->palettes[2][index]);
        }
        for (int i = 0; i < (is_565 ? 64 : 32); i++) {
            const int index = sparse ? (i << (is_565 ? 2 : 3)) : (partition | i);

            line.lut[1][i] = ibm_rgb528_expand(&line, ramdac->palettes[1][index] << 8);
        }

        if (is_565)
            line.convert = ibm_rgb528_convert_16bpp;
        else
            line.convert = (b16_dcol == 0x01) ? ibm_rgb528_convert_15bpp_mixed : ibm_rgb528_convert_15bpp;
    }

    ibm_rgb528_draw_line(svga, p, &line);
}

void
ibm_rgb528_render_24bpp(svga_t *svga)
{
    const ibm_rgb528_ramdac_t *ramdac = (ibm_rgb528_ramdac_t *) svga->ramdac;
    uint32_t                  *p      = ibm_rgb528_start_line(svga);
    ibm_rgb528_line_t          line;

    if (p == NULL)
        return;

    ibm_rgb528_init_line(&line, svga, 24, 24);
    /* Packed 24 bpp needs a 64 or 128-bit VRAM port, and reads 0 without one. */
    line.no_port = !(ramdac->indexed_data[0x70] & 0x01);
    line.swap_rb = ramdac->indexed_data[0x72] & 0x80;
    line.convert = (ramdac->indexed_data[0x0d] & 0x01) ? ibm_rgb528_convert_24bpp_direct : ibm_rgb528_convert_24bpp;

    ibm_rgb528_draw_line(svga, p, &line);
}

void
ibm_rgb528_render_32bpp(svga_t *svga)
{
    const ibm_rgb528_ramdac_t *ramdac = (ibm_rgb528_ramdac_t *) svga->ramdac;
    uint32_t                  *p      = ibm_rgb528_start_line(svga);
    ibm_rgb528_line_t          line;

    if (p == NULL)
        return;

    ibm_rgb528_init_line(&line, svga, 32, (ramdac->indexed_data[0x70] & 0x01) ? 8 : 4);
    line.swap_rb = ramdac->indexed_data[0x72] & 0x80;
    if (ramdac->indexed_data[0x0e] & 0x04)
        line.invert = 0x01000000;

    switch (ramdac->indexed_data[0x0e] & 0x03) {
        case 0x00:
            line.convert = ibm_rgb528_convert_32bpp;
            break;
        case 0x01:
            line.convert = ibm_rgb528_convert_32bpp_mixed;
            break;

        default:
            line.convert = ibm_rgb528_convert_32bpp_direct;
            break;
    }

    ibm_rgb528_draw_line(svga, p, &line);
}

/* Bits per pixel of the VRAM pixel port format, 0 when the VGA port is selected. */
static int
ibm_rgb528_port_bpp(const ibm_rgb528_ramdac_t *ramdac)
{
    uint8_t b16_dcol = (ramdac->indexed_data[0x0c] & 0xc0) >> 6;
    uint8_t b555_565 = ramdac->indexed_data[0x0c] & 0x02;

    if (!(ramdac->indexed_data[0x071] & 0x01))
        return 0;

    switch (ramdac->indexed_data[0x00a] & 0x07) {
        case 0x02:
            return 4;
        case 0x03:
        default:
            return 8;
        case 0x04:
            return (b555_565 && (b16_dcol != 0x01)) ? 16 : 15;
        case 0x05:
            return 24;
        case 0x06:
            return 32;
    }
}

static void
ibm_rgb528_set_bpp(ibm_rgb528_ramdac_t *ramdac, svga_t *svga)
{
    int bpp = ibm_rgb528_port_bpp(ramdac);

    svga->bpp = bpp ? bpp : 8;

    svga_recalctimings(svga);
}

void
ibm_rgb528_ramdac_out(uint16_t addr, int rs2, uint8_t val, void *priv, svga_t *svga)
{
    ibm_rgb528_ramdac_t *ramdac = (ibm_rgb528_ramdac_t *) priv;
    uint16_t             index;
    uint8_t              rs        = (addr & 0x03);
    uint16_t             da_mask   = 0x03ff;
    uint8_t              updt_cntl = (ramdac->indexed_data[0x30] & 0x08);
    rs |= (!!rs2 << 2);

    switch (rs) {
        case 0x00: /* Palette Write Index Register (RS value = 0000) */
        case 0x03:
            svga->dac_pos    = 0;
            svga->dac_status = addr & 0x03;
            svga->dac_addr   = val;
            if (svga->dac_status)
                svga->dac_addr = (svga->dac_addr + 1) & da_mask;
            break;
        case 0x01: /* Palette Data Register (RS value = 0001) */
            index = svga->dac_addr & 255;
            if (svga->ramdac_type == RAMDAC_8BIT)
                ramdac->palettes[svga->dac_pos][index] = val;
            else
                ramdac->palettes[svga->dac_pos][index] = (val & 0x3f) << 2;
            svga_out(addr, val, svga);
            break;
        case 0x02: /* Pixel Read Mask Register (RS value = 0010) */
            svga_out(addr, val, svga);
            break;
        case 0x04:
            ramdac->index = (ramdac->index & 0x0700) | val;
            if ((ramdac->index >= 0x0100) && (ramdac->index <= 0x04ff))
                ramdac->cursor_array = 1;
            break;
        case 0x05:
            ramdac->index = (ramdac->index & 0x00ff) | ((val & 0x07) << 0x08);
            if ((ramdac->index >= 0x0100) && (ramdac->index <= 0x04ff))
                ramdac->cursor_array = 1;
            break;
        case 0x06:
            if ((ramdac->index < 0x0100) || (ramdac->index > 0x04ff) || ramdac->cursor_array)
                ramdac->indexed_data[ramdac->index] = val;

            switch (ramdac->index) {
                case 0x00a:
                case 0x00c:
                    ibm_rgb528_set_bpp(ramdac, svga);
                    break;
                case 0x014:
                    ramdac->pix_f_ref_div = val;
                    break;
                case 0x020:
                case 0x022:
                case 0x024:
                case 0x026:
                case 0x028:
                case 0x02a:
                case 0x02c:
                case 0x02e:
                    switch (ramdac->indexed_data[0x0010] & 0x03) {
                        case 0x00:
                            ramdac->pix_f[(ramdac->index - 0x0020)] = val;
                            break;
                        case 0x01:
                            ramdac->pix_m[(ramdac->index - 0x0020) >> 1] = val;
                            break;
                        case 0x02:
                            ramdac->pix_f[(ramdac->index - 0x0020)] = val;
                            break;
                        case 0x03:
                            ramdac->pix_m[(ramdac->index - 0x0020) >> 1] = val;
                            break;
                        default:
                            break;
                    }
                    break;
                case 0x021:
                case 0x023:
                case 0x025:
                case 0x027:
                case 0x029:
                case 0x02b:
                case 0x02d:
                case 0x02f:
                    switch (ramdac->indexed_data[0x0010] & 0x03) {
                        case 0x00:
                            ramdac->pix_f[(ramdac->index - 0x0020)] = val;
                            break;
                        case 0x01:
                            ramdac->pix_n[(ramdac->index - 0x0020) >> 1] = val;
                            break;
                        case 0x02:
                            ramdac->pix_f[(ramdac->index - 0x0020)] = val;
                            break;
                        case 0x03:
                            ramdac->pix_n[(ramdac->index - 0x0020) >> 1] = val;
                            break;
                        default:
                            break;
                    }
                    break;

                case 0x030:
                    switch (val & 0xc0) {
                        case 0x00:
                            ramdac->smlc_part = 0x0100;
                            break;
                        case 0x40:
                            ramdac->smlc_part = 0x0200;
                            break;
                        case 0x80:
                            ramdac->smlc_part = 0x0300;
                            break;
                        case 0xc0:
                            ramdac->smlc_part = 0x0400;
                            break;

                        default:
                            break;
                    }
                    svga->dac_hwcursor.addr      = ramdac->smlc_part;
                    svga->dac_hwcursor.cur_xsize = svga->dac_hwcursor.cur_ysize = (val & 0x04) ? 64 : 32;
                    svga->dac_hwcursor.ena                                      = ((val & 0x03) != 0x00);
                    break;
                case 0x031:
                    if (!updt_cntl)
                        break;
                    ramdac->hwc_x        = (ramdac->hwc_x & 0xff00) | val;
                    svga->dac_hwcursor.x = ((int) ramdac->hwc_x) - ramdac->cursor_hotspot_x;
                    break;
                case 0x032:
                    /* Sign-extend the sign bit (7) to the remaining bits (6-4). */
                    val &= 0x8f;
                    if (val & 0x80)
                        val |= 0x70;
                    ramdac->indexed_data[ramdac->index] = val;
                    if (!updt_cntl)
                        break;
                    ramdac->hwc_x        = (ramdac->hwc_x & 0x00ff) | (val << 8);
                    svga->dac_hwcursor.x = ((int) ramdac->hwc_x) - ramdac->cursor_hotspot_x;
                    break;
                case 0x033:
                    if (!updt_cntl)
                        break;
                    ramdac->hwc_y        = (ramdac->hwc_y & 0xff00) | val;
                    svga->dac_hwcursor.y = ((int) ramdac->hwc_y) - ramdac->cursor_hotspot_y;
                    break;
                case 0x034:
                    /* Sign-extend the sign bit (7) to the remaining bits (6-4). */
                    val &= 0x8f;
                    if (val & 0x80)
                        val |= 0x70;
                    ramdac->indexed_data[ramdac->index] = val;
                    if (updt_cntl) {
                        ramdac->hwc_y        = (ramdac->hwc_y & 0x00ff) | (val << 8);
                        svga->dac_hwcursor.y = ((int) ramdac->hwc_y) - ramdac->cursor_hotspot_y;
                    } else {
                        ramdac->hwc_x = ramdac->indexed_data[0x031];
                        ramdac->hwc_x |= (ramdac->indexed_data[0x032] << 8);
                        ramdac->hwc_y = ramdac->indexed_data[0x033];
                        ramdac->hwc_y |= (val << 8);
                        svga->dac_hwcursor.x = ((int) ramdac->hwc_x) - ramdac->cursor_hotspot_x;
                        svga->dac_hwcursor.y = ((int) ramdac->hwc_y) - ramdac->cursor_hotspot_y;
                    }
                    break;
                case 0x035:
                    if (svga->dac_hwcursor.cur_xsize == 64)
                        ramdac->cursor_hotspot_x = (val & 0x3f);
                    else
                        ramdac->cursor_hotspot_x = (val & 0x1f);
                    svga->dac_hwcursor.x = ((int) ramdac->hwc_x) - ramdac->cursor_hotspot_x;
                    break;
                case 0x036:
                    if (svga->dac_hwcursor.cur_xsize == 64)
                        ramdac->cursor_hotspot_y = (val & 0x3f);
                    else
                        ramdac->cursor_hotspot_y = (val & 0x1f);
                    svga->dac_hwcursor.y = ((int) ramdac->hwc_y) - ramdac->cursor_hotspot_y;
                    break;
                case 0x040:
                case 0x043:
                case 0x046:
                    ramdac->extra_pal[(ramdac->index - 0x40) / 3].r = val;
                    break;
                case 0x041:
                case 0x044:
                case 0x047:
                    ramdac->extra_pal[(ramdac->index - 0x41) / 3].g = val;
                    break;
                case 0x042:
                case 0x045:
                case 0x048:
                    ramdac->extra_pal[(ramdac->index - 0x42) / 3].b = val;
                    break;
                case 0x060:
                    ramdac->extra_pal[3].r = val;
                    break;
                case 0x061:
                    ramdac->extra_pal[3].g = val;
                    break;
                case 0x062:
                    ramdac->extra_pal[3].b = val;
                    break;
                case 0x071:
                    svga->ramdac_type = (val & 0x04) ? RAMDAC_8BIT : RAMDAC_6BIT;
                    ibm_rgb528_set_bpp(ramdac, svga);
                    break;
                default:
                    break;
            }
            if (ramdac->indx_cntl) {
                if (ramdac->index == 0x00ff)
                    ramdac->cursor_array = 0;
                ramdac->index++;
            }
            break;
        case 0x07:
            ramdac->indx_cntl = val & 0x01;
            break;

        default:
            break;
    }

    return;
}

uint8_t
ibm_rgb528_ramdac_in(uint16_t addr, int rs2, void *priv, svga_t *svga)
{
    ibm_rgb528_ramdac_t *ramdac   = (ibm_rgb528_ramdac_t *) priv;
    uint8_t              temp     = 0xff;
    uint8_t              rs       = (addr & 0x03);
    uint8_t              loc_read = (ramdac->indexed_data[0x30] & 0x10);
    rs |= (!!rs2 << 2);

    switch (rs) {
        case 0x00: /* Palette Write Index Register (RS value = 0000) */
        case 0x01: /* Palette Data Register (RS value = 0001) */
        case 0x02: /* Pixel Read Mask Register (RS value = 0010) */
            temp = svga_in(addr, svga);
            break;
        case 0x03: /* Palette Read Index Register (RS value = 0011) */
            temp = svga->dac_addr & 0xff;
            if (ramdac->indexed_data[0x070] & 0x20)
                temp = (temp & 0xfc) | svga->dac_status;
            break;
        case 0x04:
            temp = ramdac->index & 0xff;
            break;
        case 0x05:
            temp = ramdac->index >> 8;
            break;
        case 0x06:
            temp = ramdac->indexed_data[ramdac->index];
            switch (ramdac->index) {
                case 0x0000: /* Revision */
                    temp = (ramdac->type == 525) ? 0xf0 : ((ramdac->type == 526) ? 0xc0 : 0xe0);
                    break;
                case 0x0001: /* ID */
                    temp = (ramdac->type == 525) ? 0x01 : 0x02;
                    break;
                case 0x0031:
                    if (loc_read)
                        temp = ramdac->hwc_x & 0xff;
                    break;
                case 0x0032:
                    if (loc_read)
                        temp = ramdac->hwc_x >> 8;
                    break;
                case 0x0033:
                    if (loc_read)
                        temp = ramdac->hwc_y & 0xff;
                    break;
                case 0x0034:
                    if (loc_read)
                        temp = ramdac->hwc_y >> 8;
                    break;
                default:
                    temp = ramdac->indexed_data[ramdac->index];
                    break;
            }
            if (ramdac->indx_cntl) {
                if (ramdac->index == 0x00ff)
                    ramdac->cursor_array = 0;
                ramdac->index++;
            }
            break;
        case 0x07:
            temp = ramdac->indx_cntl;
            break;

        default:
            break;
    }

    return temp;
}

static int
ibm_rgb528_select_render(const ibm_rgb528_ramdac_t *ramdac, svga_t *svga, int bpp)
{
    switch (bpp) {
        case 4:
            svga->render = ibm_rgb528_render_4bpp;
            break;
        case 8:
            svga->render = ibm_rgb528_render_8bpp;
            break;
        case 15:
        case 16:
            svga->render = ibm_rgb528_render_15_16bpp;
            break;
        case 24:
            /* Packed 24 bpp needs a 64 or 128-bit VRAM port. */
            if (!(ramdac->indexed_data[0x070] & 0x03))
                return 0;
            svga->render = ibm_rgb528_render_24bpp;
            break;
        case 32:
            svga->render = ibm_rgb528_render_32bpp;
            break;

        default:
            return 0;
    }

    return 1;
}

void
ibm_rgb528_recalctimings(void *priv, svga_t *svga)
{
    const ibm_rgb528_ramdac_t *ramdac = (ibm_rgb528_ramdac_t *) priv;
    int                        vga_gfx;

    svga->interlace = !!(ramdac->indexed_data[0x071] & 0x20);
    //pclog("MiscClockControl idx002=%02x, SystemClockControl idx008=%02x, Misc2 idx071=%02x, Misc1 idx070=%02x, Misc4 idx073=%02x, bpp=%d.\n",
    //      ramdac->indexed_data[0x002], ramdac->indexed_data[0x008], ramdac->indexed_data[0x071], ramdac->indexed_data[0x070], ramdac->indexed_data[0x073], svga->bpp);

    if (ramdac->indexed_data[0x071] & 0x01) {
        if ((ramdac->indexed_data[0x070] & 0x03) == 0x03) {
            switch ((ramdac->indexed_data[0x002] & 0x0e) >> 1) {
                case 0x00:
                default:
                    svga->clock_multiplier = 0;
                    break;
                case 0x01:
                    svga->clock_multiplier = 1;
                    break;
                case 0x02:
                    svga->clock_multiplier = 3;
                    break;
                case 0x03:
                    svga->clock_multiplier = 7;
                    break;
                case 0x04:
                    svga->clock_multiplier = 15;
                    break;
            }
        } else if ((ramdac->indexed_data[0x070] & 0x03) == 0x01) {
            switch ((ramdac->indexed_data[0x002] & 0x0e) >> 1) {
                case 0x00:
                default:
                    svga->clock_multiplier = 1;
                    svga->clock *= 2.0;
                    break;
                case 0x01:
                    svga->clock_multiplier = 1;
                    break;
                case 0x02:
                    svga->clock_multiplier = 3;
                    break;
                case 0x03:
                    svga->clock_multiplier = 7;
                    break;
                case 0x04:
                    svga->clock_multiplier = 15;
                    break;
            }
        }
    }

    /* By default the VRAM pixel port renderers are only used in VGA 256-colour
       graphics modes. With port_sel_only set, PORT SEL alone decides, as on
       the real chip. */
    vga_gfx = (svga->scrblank || !svga->attr_palette_enable) &&
              ((svga->gdcreg[6] & 1) || (svga->attrregs[0x10] & 1)) &&
              (((svga->gdcreg[5] & 0x60) == 0x40) || ((svga->gdcreg[5] & 0x60) == 0x60));

    if ((ramdac->port_sel_only || vga_gfx) && (ramdac->indexed_data[0x071] & 0x01))
        ibm_rgb528_select_render(ramdac, svga, svga->bpp);
}

/* Use the VRAM pixel port renderer when the RAMDAC is set up for the given
   pixel size; returns its bits per pixel, or 0 if the caller should keep its
   own renderer. */
int
ibm_rgb528_ramdac_set_render(void *priv, svga_t *svga, int bytes_pp)
{
    const ibm_rgb528_ramdac_t *ramdac = (ibm_rgb528_ramdac_t *) priv;
    int                        bpp    = ibm_rgb528_port_bpp(ramdac);

    if ((bpp < 8) || (((bpp + 7) >> 3) != bytes_pp) || !ibm_rgb528_select_render(ramdac, svga, bpp))
        return 0;

    svga->bpp = bpp;
    return bpp;
}

float
ibm_rgb528_getclock(int clock, void *priv)
{
    const ibm_rgb528_ramdac_t *ramdac = (ibm_rgb528_ramdac_t *) priv;
    int                     pll_vco_div_cnt;
    int                     pll_df;
    int                     pll_ref_div_cnt;
    int                     ddot_divs[8]    = { 1, 2, 4, 8, 16, 1, 1, 1 };
    int                     ddot_div        = ddot_divs[(ramdac->indexed_data[0x0002] >> 1) & 0x07];
    float                   f_pll;

    if (clock == 0)
        return 25175000.0f;
    if (clock == 1)
        return 28322000.0f;

    switch (ramdac->indexed_data[0x0010] & 0x03) {
        case 0x00:
        default:
            pll_vco_div_cnt = ramdac->pix_f[clock & 0x03] & 0x3f;
            pll_df = 8 >> (ramdac->pix_f[clock & 0x03] >> 6);
            pll_ref_div_cnt = ramdac->pix_f_ref_div & 0x1f;
            break;
        case 0x01:
            pll_vco_div_cnt = ramdac->pix_m[clock & 0x03] & 0x3f;
            pll_df = 8 >> (ramdac->pix_m[clock & 0x03] >> 6);
            pll_ref_div_cnt = ramdac->pix_n[clock & 0x03] & 0x1f;
            break;
        case 0x02:
            pll_vco_div_cnt = ramdac->pix_f[ramdac->indexed_data[0x0011] & 0x0f] & 0x3f;
            pll_df = 8 >> (ramdac->pix_f[ramdac->indexed_data[0x0011] & 0x0f] >> 6);
            pll_ref_div_cnt = ramdac->pix_f_ref_div & 0x1f;
            break;
        case 0x03:
            pll_vco_div_cnt = ramdac->pix_m[ramdac->indexed_data[0x0011] & 0x0f] & 0x3f;
            pll_df = 8 >> (ramdac->pix_m[ramdac->indexed_data[0x0011] & 0x0f] >> 6);
            pll_ref_div_cnt = ramdac->pix_n[ramdac->indexed_data[0x0011] & 0x0f] & 0x1f;
            break;
    }
    f_pll = ramdac->ref_clock * (float) (pll_vco_div_cnt + 65) / (float) (pll_ref_div_cnt * pll_df);
    f_pll /= (float) ddot_div;

    //pclog("PIXCTRL1=%02x, clock=%d, m=%d, df=%d, n=%d, ctrl2=%02x, miscclock=%02x, sysclock=%02x, f_pll=%f.\n",
    //      ramdac->indexed_data[0x010], clock, pll_vco_div_cnt, pll_df, pll_ref_div_cnt, ramdac->indexed_data[0x011], ramdac->indexed_data[0x002], ramdac->indexed_data[0x008], f_pll);
    return f_pll;
}

/* The PLL output before the DDOTCLK divider, which SCLK is derived from. */
float
ibm_rgb528_getclock_pll(int clock, void *priv)
{
    const ibm_rgb528_ramdac_t *ramdac    = (ibm_rgb528_ramdac_t *) priv;
    static const int           ddot_divs[8] = { 1, 2, 4, 8, 16, 1, 1, 1 };

    return ibm_rgb528_getclock(clock, priv) * (float) ddot_divs[(ramdac->indexed_data[0x0002] >> 1) & 0x07];
}

void
ibm_rgb528_hwcursor_draw(svga_t *svga, int displine)
{
    uint8_t                    dat;
    uint8_t                    four_pixels = 0x00;
    int                        pitch;
    int                        x_pos;
    int                        y_pos;
    int                        offset = svga->dac_hwcursor_latch.x - svga->dac_hwcursor_latch.xoff;
    uint32_t                  *p;
    const ibm_rgb528_ramdac_t *ramdac      = (ibm_rgb528_ramdac_t *) svga->ramdac;
    uint8_t                    pix_ordr    = ramdac->indexed_data[0x30] & 0x20;
    uint8_t                    cursor_mode = ramdac->indexed_data[0x30] & 0x03;

    /* The planes come in one part, and each plane is 2bpp,
       so a 32x32 cursor has 8 bytes per line, and a 64x64
       cursor has 16 bytes per line. */
    pitch = (svga->dac_hwcursor_latch.cur_xsize >> 2); /* Bytes per line. */

    if ((ramdac->indexed_data[0x071] & 0x20) && svga->dac_hwcursor_oddeven)
        svga->dac_hwcursor_latch.addr += pitch;

    y_pos = displine;
    x_pos = offset + svga->x_add;
    p     = svga->monitor->target_buffer->line[y_pos];

    for (int x = 0; x < svga->dac_hwcursor_latch.cur_xsize; x++) {
        if (!(x & 3))
            four_pixels = ramdac->indexed_data[svga->dac_hwcursor_latch.addr];

        if (pix_ordr)
            dat = (four_pixels >> (((3 - x) & 3) << 1)) & 0x03;
        else
            dat = (four_pixels >> ((x & 3) << 1)) & 0x03;

        x_pos = offset + svga->x_add + x;

        switch (cursor_mode) {
            case 0x01:
                switch (dat) {
                    case 0x01:
                        /* Cursor Color 1 */
                        p[x_pos] = ramdac->extra_pal[0].pixel;
                        break;
                    case 0x02:
                        /* Cursor Color 2 */
                        p[x_pos] = ramdac->extra_pal[1].pixel;
                        break;
                    case 0x03:
                        /* Cursor Color 3 */
                        p[x_pos] = ramdac->extra_pal[2].pixel;
                        break;

                    default:
                        break;
                }
                break;
            case 0x02:
                switch (dat) {
                    case 0x00:
                        /* Cursor Color 1 */
                        p[x_pos] = ramdac->extra_pal[0].pixel;
                        break;
                    case 0x01:
                        /* Cursor Color 2 */
                        p[x_pos] = ramdac->extra_pal[1].pixel;
                        break;
                    case 0x03:
                        /* Complement */
                        p[x_pos] ^= 0xffffff;
                        break;

                    default:
                        break;
                }
                break;
            case 0x03:
                switch (dat) {
                    case 0x02:
                        /* Cursor Color 1 */
                        p[x_pos] = ramdac->extra_pal[0].pixel;
                        break;
                    case 0x03:
                        /* Cursor Color 2 */
                        p[x_pos] = ramdac->extra_pal[1].pixel;
                        break;

                    default:
                        break;
                }
                break;

            default:
                break;
        }

        if ((x & 3) == 3)
            svga->dac_hwcursor_latch.addr++;
    }

    if ((ramdac->indexed_data[0x071] & 0x20) && !svga->dac_hwcursor_oddeven)
        svga->dac_hwcursor_latch.addr += pitch;
}

void
ibm_rgb528_ramdac_set_ref_clock(void *priv, svga_t *svga, float ref_clock)
{
    ibm_rgb528_ramdac_t *ramdac = (ibm_rgb528_ramdac_t *) priv;

    if (ramdac)
        ramdac->ref_clock = ref_clock;

    svga_recalctimings(svga);
}

void
ibm_rgb528_ramdac_set_port_sel_only(void *priv, svga_t *svga, int port_sel_only)
{
    ibm_rgb528_ramdac_t *ramdac = (ibm_rgb528_ramdac_t *) priv;

    if (ramdac)
        ramdac->port_sel_only = !!port_sel_only;

    svga_recalctimings(svga);
}

void *
ibm_rgb528_ramdac_init(const device_t *info)
{
    ibm_rgb528_ramdac_t *ramdac = (ibm_rgb528_ramdac_t *) calloc(1, sizeof(ibm_rgb528_ramdac_t));

    ramdac->type = info->local;

    ramdac->smlc_part            = 0x0100;
    ramdac->ref_clock            = 14318184.0f;
    ramdac->pix_f_ref_div        = 0x07; /*Per datasheet regarding the reference clock value.*/

    ramdac->indexed_data[0x0008] = 0x0001;
    ramdac->indexed_data[0x0015] = 0x0008;
    ramdac->indexed_data[0x0016] = 0x0041;

    return ramdac;
}

static void
ibm_rgb528_ramdac_close(void *priv)
{
    ibm_rgb528_ramdac_t *ramdac = (ibm_rgb528_ramdac_t *) priv;

    if (ramdac)
        free(ramdac);
}

const device_t ibm_rgb528_ramdac_device = {
    .name          = "IBM RGB528 RAMDAC",
    .internal_name = "ibm_rgb528_ramdac",
    .flags         = 0,
    .local         = 528,
    .init          = ibm_rgb528_ramdac_init,
    .close         = ibm_rgb528_ramdac_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t ibm_rgb525_ramdac_device = {
    .name          = "IBM RGB525 RAMDAC",
    .internal_name = "ibm_rgb525_ramdac",
    .flags         = 0,
    .local         = 525,
    .init          = ibm_rgb528_ramdac_init,
    .close         = ibm_rgb528_ramdac_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t ibm_rgb526_ramdac_device = {
    .name          = "IBM RGB526 RAMDAC",
    .internal_name = "ibm_rgb526_ramdac",
    .flags         = 0,
    .local         = 526,
    .init          = ibm_rgb528_ramdac_init,
    .close         = ibm_rgb528_ramdac_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
