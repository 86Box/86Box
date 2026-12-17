/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Japanese 24-pin ESC/P printer emulation: ESC/P with the kanji
 *          commands that start with FS. prt_escp.c is the Western one.
 *
 *          Based on the ESC/P emulation of Neko Project 21/W rev. 108
 *          (win9x/commng/print/pmescp.cpp). Raster graphics, ESC K, L, Y and
 *          Z, the 48-dot bit images, master select and tab settings are
 *          added here. User-defined characters and bar codes are accepted
 *          and ignored.
 *
 * Copyright (c) 2026 SimK
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 * IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
 * NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
 * THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/lpt.h>
#include <86box/video.h>
#include <86box/prt_kanji.h>
#include <86box/prt_devs.h>
#include <86box/plat_unused.h>

#define ESCPJ_DOT     (1.0 / 180.0)
#define ESCPJ_CHAR    (24.0 * ESCPJ_DOT) /* a 10.5-point character is 24 dots */
#define ESCPJ_HTABS   32
#define ESCPJ_VTABS   16
#define ESCPJ_VFUS    8
#define ESCPJ_EPSILON 0.0005

#define WORD(p) ((p)[0] | ((p)[1] << 8))

enum {
    SCORE_UNDER = 1,
    SCORE_STRIKE,
    SCORE_OVER
};

typedef struct escpj_t {
    kprt_t prt; /* must be first */

    double x; /* print position: from the left margin, */
    double y; /* and from the top of the page */
    double left_margin;
    double right_margin; /* from the left edge of the paper */
    double top;
    double bottom;
    double page_length;
    double line_spacing;
    double unit; /* ESC ( U, or 0 for each command's own */
    double pitch;
    double points;
    double baseline; /* shift of this line's baseline by tall characters */

    double ank_space;
    double kanji_left;
    double kanji_right;
    double half_left;
    double half_right;

    uint8_t color;
    uint8_t score_pos;
    uint8_t score; /* 0 none, 1 single, 2 double; + 2 for broken */
    uint8_t density[4]; /* of ESC K, L, Y and Z */
    bool    gothic;
    bool    bold;
    bool    italic;
    bool    super;
    bool    sub;
    bool    condensed;
    bool    wide;
    bool    wide_line; /* until the end of the line */
    bool    tall;
    bool    half; /* half-width kanji */
    bool    vertical;

    double htabs[ESCPJ_HTABS];
    int    num_htabs;
    double vtabs[ESCPJ_VFUS][ESCPJ_VTABS];
    int    num_vtabs[ESCPJ_VFUS];
    int    vfu;
} escpj_t;

static const kprt_cmd_t escpj_cmds[] = {
    KPRT_FIXED("\x01", 0),
    KPRT_FIXED("\x02", 0),
    KPRT_FIXED("\x03", 0),
    KPRT_FIXED("\x04", 0),
    KPRT_FIXED("\x05", 0),
    KPRT_FIXED("\x06", 0),
    KPRT_FIXED("\x07", 0),
    KPRT_FIXED("\x08", 0), /* BS */
    KPRT_FIXED("\x09", 0), /* HT */
    KPRT_FIXED("\x0a", 0), /* LF */
    KPRT_FIXED("\x0b", 0), /* VT */
    KPRT_FIXED("\x0c", 0), /* FF */
    KPRT_FIXED("\x0d", 0), /* CR */
    KPRT_FIXED("\x0e", 0), /* SO */
    KPRT_FIXED("\x0f", 0), /* SI */
    KPRT_FIXED("\x10", 0),
    KPRT_FIXED("\x11", 0), /* DC1 */
    KPRT_FIXED("\x12", 0), /* DC2 */
    KPRT_FIXED("\x13", 0), /* DC3 */
    KPRT_FIXED("\x14", 0), /* DC4 */
    KPRT_FIXED("\x15", 0),
    KPRT_FIXED("\x16", 0),
    KPRT_FIXED("\x17", 0),
    KPRT_FIXED("\x18", 0),
    KPRT_FIXED("\x19", 0),
    KPRT_FIXED("\x1a", 0),
    KPRT_FIXED("\x1d", 0),
    KPRT_FIXED("\x1e", 0),
    KPRT_FIXED("\x1f", 0),

    KPRT_FIXED("\x1b" "(", 3), /* a letter, and the length of the rest */
    KPRT_FIXED("\x1b" "C", 1),
    KPRT_FIXED("\x1b" "C\0", 1),
    KPRT_FIXED("\x1b" "N", 1),
    KPRT_FIXED("\x1b" "O", 0),
    KPRT_FIXED("\x1b" "Q", 1),
    KPRT_FIXED("\x1b" "l", 1),
    KPRT_FIXED("\x1b" "$", 2),
    KPRT_FIXED("\x1b" "\\", 2),
    KPRT_FIXED("\x1b" "J", 1),
    KPRT_FIXED("\x1b" "j", 1),
    KPRT_FIXED("\x1b" "f", 2),
    KPRT_FIXED("\x1b" "0", 0),
    KPRT_FIXED("\x1b" "1", 0),
    KPRT_FIXED("\x1b" "2", 0),
    KPRT_FIXED("\x1b" "3", 1),
    KPRT_FIXED("\x1b" "+", 1),
    KPRT_FIXED("\x1b" "A", 1),
    KPRT_TERM("\x1b" "D", 0),
    KPRT_TERM("\x1b" "B", 0),
    KPRT_FIXED("\x1b" "b", 1), /* a channel, and tabs ending in NUL */
    KPRT_FIXED("\x1b" "/", 1),
    KPRT_FIXED("\x1b" "e", 2),
    KPRT_FIXED("\x1b" "a", 1),
    KPRT_FIXED("\x1b" "t", 1),
    KPRT_FIXED("\x1b" "R", 1),
    KPRT_FIXED("\x1b" "&", 3), /* define characters */
    KPRT_FIXED("\x1b" ":", 3),
    KPRT_FIXED("\x1b" "%", 1),
    KPRT_FIXED("\x1b" "x", 1),
    KPRT_FIXED("\x1b" "k", 1),
    KPRT_FIXED("\x1b" "X", 3),
    KPRT_FIXED("\x1b" "c", 2),
    KPRT_FIXED("\x1b" "P", 0),
    KPRT_FIXED("\x1b" "M", 0),
    KPRT_FIXED("\x1b" "g", 0),
    KPRT_FIXED("\x1b" "p", 1),
    KPRT_FIXED("\x1b" " ", 1),
    KPRT_FIXED("\x1b" "E", 0),
    KPRT_FIXED("\x1b" "F", 0),
    KPRT_FIXED("\x1b" "G", 0),
    KPRT_FIXED("\x1b" "H", 0),
    KPRT_FIXED("\x1b" "4", 0),
    KPRT_FIXED("\x1b" "5", 0),
    KPRT_FIXED("\x1b" "!", 1),
    KPRT_FIXED("\x1b" "-", 1),
    KPRT_FIXED("\x1b" "S", 1),
    KPRT_FIXED("\x1b" "T", 0),
    KPRT_FIXED("\x1b" "q", 1),
    KPRT_FIXED("\x1b" "\x0e", 0),
    KPRT_FIXED("\x1b" "\x0f", 0),
    KPRT_FIXED("\x1b" "W", 1),
    KPRT_FIXED("\x1b" "w", 1),
    KPRT_FIXED("\x1b" "6", 0),
    KPRT_FIXED("\x1b" "7", 0),
    KPRT_FIXED("\x1b" "I", 1),
    KPRT_FIXED("\x1b" "m", 1),
    KPRT_FIXED("\x1b" "\x19", 1),
    KPRT_FIXED("\x1b" "U", 1),
    KPRT_FIXED("\x1b" "<", 0),
    KPRT_FIXED("\x1b" "8", 0),
    KPRT_FIXED("\x1b" "9", 0),
    KPRT_FIXED("\x1b" "s", 1),
    KPRT_FIXED("\x1b" ".", 6),
    KPRT_FIXED("\x1b" "*", 3),
    KPRT_FIXED("\x1b" "?", 2),
    KPRT_FIXED("\x1b" "K", 2),
    KPRT_FIXED("\x1b" "L", 2),
    KPRT_FIXED("\x1b" "Y", 2),
    KPRT_FIXED("\x1b" "Z", 2),
    KPRT_FIXED("\x1b" "^", 3),
    KPRT_FIXED("\x1b" "r", 1),
    KPRT_FIXED("\x1b" "@", 0),
    KPRT_FIXED("\x1b" "#", 0),
    KPRT_FIXED("\x1b" "=", 0),
    KPRT_FIXED("\x1b" ">", 0),
    KPRT_FIXED("\x1b" "i", 1),

    KPRT_FIXED("\x1c" "S", 2),
    KPRT_FIXED("\x1c" "T", 2),
    KPRT_FIXED("\x1c" "W", 1),
    KPRT_FIXED("\x1c" "J", 0),
    KPRT_FIXED("\x1c" "K", 0),
    KPRT_FIXED("\x1c" "C", 2),
    KPRT_FIXED("\x1c" "D", 4),
    KPRT_FIXED("\x1c" "k", 1),
    KPRT_FIXED("\x1c" "#", 1),
    KPRT_FIXED("\x1c" "U", 0),
    KPRT_FIXED("\x1c" "V", 0),
    KPRT_FIXED("\x1c" "Y", 6),
    KPRT_FIXED("\x1c" "r", 1),
    KPRT_FIXED("\x1c" "-", 1),
    KPRT_FIXED("\x1c" "&", 0),
    KPRT_FIXED("\x1c" ".", 0),
    KPRT_FIXED("\x1c" "\x0f", 0),
    KPRT_FIXED("\x1c" "\x12", 0),
    KPRT_FIXED("\x1c" "!", 1),
    KPRT_FIXED("\x1c" "\x0e", 0),
    KPRT_FIXED("\x1c" "\x14", 0)
};

/* ---- Position ---- */

static void
escpj_end_line(escpj_t *dev)
{
    kprt_flush(&dev->prt, dev->baseline);
    dev->baseline  = 0.0;
    dev->wide_line = false;
}

static void
escpj_eject(escpj_t *dev)
{
    escpj_end_line(dev);
    kprt_eject(&dev->prt);
    dev->y = dev->top;
}

static void
escpj_move_to_y(escpj_t *dev, double y)
{
    escpj_end_line(dev);
    if (y > (dev->bottom - ESCPJ_EPSILON)) {
        kprt_eject(&dev->prt);
        dev->y = dev->top;
    } else
        dev->y = (y > dev->top) ? y : dev->top;
}

static void
escpj_lf(escpj_t *dev)
{
    dev->x = 0.0;
    escpj_move_to_y(dev, dev->y + dev->line_spacing + dev->baseline);
}

static bool
escpj_past_right(const escpj_t *dev, double x)
{
    return (dev->left_margin + x) > (dev->right_margin + ESCPJ_EPSILON);
}

static void
escpj_move_to_x(escpj_t *dev, double x)
{
    if ((x >= 0.0) && !escpj_past_right(dev, x))
        dev->x = x;
}

static double
escpj_unit(const escpj_t *dev, double fallback)
{
    return (dev->unit > 0.0) ? dev->unit : fallback;
}

static double
escpj_ank_pitch(const escpj_t *dev)
{
    double pitch = dev->pitch;

    if (dev->condensed)
        pitch *= (pitch > 0.09) ? (10.0 / 17.14) : ((pitch > 0.08) ? (12.0 / 20.0) : 1.0);
    return pitch;
}

/* ---- Characters ---- */

static void
escpj_score(escpj_t *dev, double top, double height, double width)
{
    const double x      = dev->left_margin + dev->x;
    const bool   twice  = (dev->score == 2) || (dev->score == 4);
    const bool   broken = dev->score > 2;
    double       y;

    if (!dev->score)
        return;
    switch (dev->score_pos) {
        case SCORE_STRIKE:
            y = top + height / 2.0;
            break;
        case SCORE_OVER:
            y = top + ESCPJ_DOT;
            break;
        default:
            y = top + height - ESCPJ_DOT * (twice ? 3.0 : 1.0);
            break;
    }
    kprt_line(&dev->prt, x, x + width, y, ESCPJ_DOT, dev->color, broken);
    if (twice)
        kprt_line(&dev->prt, x, x + width, y + 2.0 * ESCPJ_DOT, ESCPJ_DOT, dev->color, broken);
}

/* code is a JIS code or a single byte; with second, it is the first of two
   half-width characters printed side by side in one cell. */
static void
escpj_print(escpj_t *dev, uint16_t code, uint8_t second, bool kanji)
{
    kprt_glyph_t glyph;
    const int    wide = (dev->wide || dev->wide_line) ? 2 : 1;
    double       before = 0.0;
    double       after  = dev->ank_space;
    double       pitch;
    double       width;
    double       top;
    double       height;

    memset(&glyph, 0, sizeof(glyph));
    glyph.code    = code;
    glyph.second  = second;
    glyph.scale_x = 1.0;
    glyph.scale_y = dev->tall ? 2.0 : 1.0;
    glyph.face    = dev->gothic ? KPRT_GOTHIC : KPRT_MINCHO;
    glyph.color   = dev->color;
    glyph.bold    = dev->bold;
    glyph.italic  = dev->italic;
    glyph.rotate  = dev->vertical && kanji;
    glyph.size    = ESCPJ_CHAR * dev->points / 10.5;

    if (kanji && dev->half && !second) {
        const uint8_t ch = kprt_half_width(code);

        before = dev->half_left;
        after  = dev->half_right;
        pitch  = glyph.size / 2.0;
        width  = pitch;
        if (ch)
            glyph.code = ch;
        else
            glyph.scale_x = 0.5;
    } else if (kanji) {
        before = dev->kanji_left;
        after  = dev->kanji_right;
        pitch  = glyph.size;
        width  = pitch;
    } else {
        pitch = escpj_ank_pitch(dev);
        width = glyph.size / 2.0;
        if (width > pitch) {
            glyph.scale_x = pitch / width;
            width         = pitch;
        }
    }

    before *= wide;
    after *= wide;
    pitch *= wide;
    width *= wide;
    glyph.scale_x *= wide;

    if ((dev->x > 0.0) && escpj_past_right(dev, dev->x + before + pitch))
        escpj_lf(dev);

    height = glyph.size * glyph.scale_y;
    top    = dev->y - glyph.size * (glyph.scale_y - 1.0);
    if (dev->tall && (dev->baseline < glyph.size))
        dev->baseline = glyph.size;
    escpj_score(dev, top, height, before + pitch + after);

    glyph.x = dev->left_margin + dev->x + before + (pitch - width) / 2.0;
    glyph.y = top;
    if (dev->super || dev->sub) {
        glyph.scale_y *= 2.0 / 3.0;
        if (dev->sub)
            glyph.y += height / 3.0;
    }
    kprt_glyph(&dev->prt, &glyph);
    dev->x += before + pitch + after;
}

static void
escpj_put_char(void *priv, uint16_t code)
{
    escpj_t *dev = priv;

    if (dev->prt.two_byte || ((code >= 0x20) && (code != 0x7f) && (code != 0xff)))
        escpj_print(dev, code, 0, dev->prt.two_byte);
}

/* ---- Graphics ---- */

/* Bytes a column of a bit image has. */
static int
escpj_column_bytes(int mode)
{
    return (mode < 32) ? 1 : ((mode < 64) ? 3 : 6);
}

static void
escpj_bit_image(escpj_t *dev, int mode, int columns, const uint8_t *data)
{
    const int bytes = escpj_column_bytes(mode);
    double    width;
    double    height;

    switch (mode) {
        case 0:
        case 32:
            width = 1.0 / 60.0;
            break;
        case 1:
        case 2:
        case 33:
            width = 1.0 / 120.0;
            break;
        case 3:
            width = 1.0 / 240.0;
            break;
        case 4:
            width = 1.0 / 80.0;
            break;
        case 6:
        case 38:
            width = 1.0 / 90.0;
            break;
        case 39:
        case 71:
            width = 1.0 / 180.0;
            break;
        case 40:
        case 72:
        case 73:
            width = 1.0 / 360.0;
            break;
        default:
            return;
    }
    height = (bytes == 1) ? (1.0 / 60.0) : ((bytes == 3) ? (1.0 / 180.0) : (1.0 / 360.0));

    for (int i = 0; i < columns; i++) {
        for (int bit = 0; bit < (bytes * 8); bit++) {
            if (data[bit >> 3] & (0x80 >> (bit & 7)))
                kprt_dot(&dev->prt, dev->left_margin + dev->x, dev->y + bit * height, width, height, dev->color);
        }
        data += bytes;
        dev->x += width;
    }
}

/* ESC . c v h m nL nH: rows from left to right, plain or run-length encoded.
   Returns how many of the bytes after the parameters belong to it, with row
   data in out; or minus the number of bytes that are still missing. */
static int
escpj_raster_data(const uint8_t *data, int len, uint8_t *out)
{
    const int total = data[3] * ((WORD(&data[4]) + 7) / 8);
    int       pos   = 6;

    if (data[0] != 1) {
        if ((len - 6) < total)
            return (len - 6) - total;
        if (out)
            memcpy(out, &data[6], total);
        return total;
    }

    for (int done = 0; done < total;) {
        const int count = (pos < len) ? ((data[pos] & 0x80) ? (257 - data[pos]) : (data[pos] + 1)) : 0;
        const int need  = !count ? 1 : ((data[pos] & 0x80) ? 2 : (count + 1));

        if ((pos + need) > len)
            return len - (pos + need);
        for (int i = 0; out && (i < count) && ((done + i) < total); i++)
            out[done + i] = (data[pos] & 0x80) ? data[pos + 1] : data[pos + 1 + i];
        pos += need;
        done += count;
    }
    return pos - 6;
}

static void
escpj_raster(escpj_t *dev, const uint8_t *data, int len)
{
    const double height  = data[1] / 3600.0;
    const double width   = data[2] / 3600.0;
    const int    rows    = data[3];
    const int    columns = WORD(&data[4]);
    const int    stride  = (columns + 7) / 8;
    uint8_t     *bits;

    if (!rows || !columns || !data[1] || !data[2])
        return;
    bits = calloc(rows, stride);
    if (!bits)
        return;
    if (escpj_raster_data(data, len, bits) >= 0) {
        for (int row = 0; row < rows; row++) {
            for (int col = 0; col < columns; col++) {
                if (bits[row * stride + (col >> 3)] & (0x80 >> (col & 7)))
                    kprt_dot(&dev->prt, dev->left_margin + dev->x + col * width, dev->y + row * height,
                             width, height, dev->color);
            }
        }
    }
    free(bits);
    dev->x += columns * width;
}

/* ---- Commands ---- */

static void
escpj_reset(void *priv)
{
    escpj_t *dev = priv;

    dev->x            = 0.0;
    dev->page_length  = dev->prt.page_height;
    dev->left_margin  = 0.0;
    dev->right_margin = dev->prt.page_width;
    dev->top          = 0.0;
    dev->bottom       = dev->page_length;
    dev->y            = dev->top;
    dev->line_spacing = 1.0 / 6.0;
    dev->unit         = 0.0;
    dev->pitch        = 1.0 / 10.0;
    dev->points       = 10.5;
    dev->baseline     = 0.0;
    dev->ank_space    = 0.0;
    dev->kanji_left   = 0.0;
    dev->kanji_right  = 3.0 * ESCPJ_DOT;
    dev->half_left    = 0.0;
    dev->half_right   = 2.0 * ESCPJ_DOT;
    dev->color        = KPRT_BLACK;
    dev->score_pos    = SCORE_UNDER;
    dev->score        = 0;
    dev->gothic       = false;
    dev->bold         = false;
    dev->italic       = false;
    dev->super        = false;
    dev->sub          = false;
    dev->condensed    = false;
    dev->wide         = false;
    dev->wide_line    = false;
    dev->tall         = false;
    dev->half         = false;
    dev->vertical     = false;
    dev->vfu          = 0;
    for (int i = 0; i < 4; i++)
        dev->density[i] = i;
    for (int i = 0; i < ESCPJ_HTABS; i++)
        dev->htabs[i] = (i + 1) * 8 / 10.0;
    dev->num_htabs = ESCPJ_HTABS;
    memset(dev->num_vtabs, 0, sizeof(dev->num_vtabs));
    dev->prt.two_byte = false;
}

static void
escpj_new_page(void *priv)
{
    escpj_t *dev = priv;

    dev->x        = 0.0;
    dev->y        = dev->top;
    dev->baseline = 0.0;
}

static int
escpj_extra(UNUSED(void *priv), uint32_t cmd, const uint8_t *data, int len)
{
    int total = 0;

    switch (cmd) {
        case KPRT_ESC('('):
            total = 3 + WORD(&data[1]);
            break;
        case KPRT_ESC('b'):
            return ((len == 1) || data[len - 1]) ? 1 : 0;
        case KPRT_ESC('&'):
            total = 3;
            for (int ch = data[1]; ch <= data[2]; ch++) {
                if (len < (total + 3)) {
                    total += 3;
                    break;
                }
                total += 3 + data[total + 1] * 3;
            }
            break;
        case KPRT_ESC('.'):
            total = escpj_raster_data(data, len, NULL);
            return (total < 0) ? -total : 0;
        case KPRT_ESC('*'):
            total = 3 + WORD(&data[1]) * escpj_column_bytes(data[0]);
            break;
        case KPRT_ESC('K'):
        case KPRT_ESC('L'):
        case KPRT_ESC('Y'):
        case KPRT_ESC('Z'):
            {
                const escpj_t *dev = priv;
                const char    *id  = strchr("KLYZ", (int) (cmd & 0xff));

                total = 2 + WORD(data) * escpj_column_bytes(dev->density[id - "KLYZ"]);
            }
            break;
        case KPRT_ESC('^'):
            total = 3 + WORD(&data[1]) * 2;
            break;
        default:
            break;
    }
    return (total > len) ? (total - len) : 0;
}

/* On and off are 1 and 0, as numbers or digits. */
static void
escpj_switch(bool *flag, uint8_t value)
{
    if ((value == 0) || (value == '0'))
        *flag = false;
    else if ((value == 1) || (value == '1'))
        *flag = true;
}

static void
escpj_exec_extended(escpj_t *dev, uint8_t cmd, const uint8_t *data, int len)
{
    switch (cmd) {
        case 'C': /* page length */
            if (len >= 2) {
                dev->page_length = WORD(data) * escpj_unit(dev, 1.0 / 360.0);
                if ((dev->page_length <= 0.0) || (dev->page_length > dev->prt.page_height))
                    dev->page_length = dev->prt.page_height;
                dev->top    = 0.0;
                dev->bottom = dev->page_length;
            }
            break;
        case 'c': /* top and bottom of the print area */
            if (len >= 4) {
                const double top    = WORD(data) * escpj_unit(dev, 1.0 / 360.0);
                const double bottom = WORD(&data[2]) * escpj_unit(dev, 1.0 / 360.0);

                if ((top < bottom) && (top < dev->page_length)) {
                    dev->top    = top;
                    dev->bottom = fmin(bottom, dev->page_length);
                    if (dev->y < dev->top)
                        dev->y = dev->top;
                }
            }
            break;
        case 'U':
            if (len >= 1)
                dev->unit = data[0] / 3600.0;
            break;
        case 'V':
            if (len >= 2)
                escpj_move_to_y(dev, dev->top + WORD(data) * escpj_unit(dev, 1.0 / 360.0));
            break;
        case 'v':
            if (len >= 2)
                escpj_move_to_y(dev, dev->y + (int16_t) WORD(data) * escpj_unit(dev, 1.0 / 360.0));
            break;
        case '-':
            if ((len >= 3) && (data[0] == 1) && (data[1] >= SCORE_UNDER) && (data[1] <= SCORE_OVER)) {
                static const uint8_t styles[] = { 0, 1, 2, 0, 0, 3, 4 };

                dev->score_pos = data[1];
                dev->score     = (data[2] < sizeof(styles)) ? styles[data[2]] : 0;
            }
            break;
        case '^': /* characters, even where they are control codes */
            for (int i = 0; i < len; i++)
                escpj_print(dev, data[i], 0, false);
            break;
        case 'G':
            dev->line_spacing = 24.0 * ESCPJ_DOT;
            break;
        default:
            break;
    }
}

static void
escpj_exec(void *priv, uint32_t cmd, const uint8_t *data, int len)
{
    escpj_t *dev = priv;

    switch (cmd) {
        case 0x08:
            escpj_move_to_x(dev, dev->x - escpj_ank_pitch(dev));
            break;
        case 0x09:
            for (int i = 0; i < dev->num_htabs; i++) {
                if (dev->htabs[i] > (dev->x + ESCPJ_EPSILON)) {
                    escpj_move_to_x(dev, dev->htabs[i]);
                    break;
                }
            }
            break;
        case 0x0a:
            escpj_lf(dev);
            break;
        case 0x0b:
            dev->x = 0.0;
            if (!dev->num_vtabs[dev->vfu])
                escpj_lf(dev);
            else {
                double next = dev->page_length;

                for (int i = dev->num_vtabs[dev->vfu] - 1; i >= 0; i--) {
                    if ((dev->top + dev->vtabs[dev->vfu][i]) > (dev->y + ESCPJ_EPSILON))
                        next = dev->top + dev->vtabs[dev->vfu][i];
                }
                escpj_move_to_y(dev, next);
            }
            break;
        case 0x0c:
            dev->x = 0.0;
            escpj_eject(dev);
            break;
        case 0x0d:
            kprt_flush(&dev->prt, dev->baseline);
            dev->x = 0.0;
            break;
        case 0x0e:
        case KPRT_ESC(0x0e):
        case KPRT_FS(0x0e):
            dev->wide_line = true;
            break;
        case 0x14:
        case KPRT_FS(0x14):
            dev->wide_line = false;
            break;
        case 0x0f:
        case KPRT_ESC(0x0f):
            dev->condensed = true;
            break;
        case 0x12:
            dev->condensed = false;
            break;
        case 0x11:
            dev->prt.deselected = false;
            break;
        case 0x13:
            dev->prt.deselected = true;
            break;

        case KPRT_ESC('('):
            escpj_exec_extended(dev, data[0], &data[3], len - 3);
            break;
        case KPRT_ESC('C'):
        case KPRT_ESC2('C', 0):
            dev->page_length = data[0] * ((cmd == KPRT_ESC('C')) ? dev->line_spacing : 1.0);
            if ((dev->page_length <= 0.0) || (dev->page_length > dev->prt.page_height))
                dev->page_length = dev->prt.page_height;
            dev->top    = 0.0;
            dev->bottom = dev->page_length;
            break;
        case KPRT_ESC('N'):
            if ((data[0] * dev->line_spacing) < dev->page_length) {
                dev->top    = 0.0;
                dev->bottom = dev->page_length - data[0] * dev->line_spacing;
            }
            break;
        case KPRT_ESC('O'):
            dev->top    = 0.0;
            dev->bottom = dev->page_length;
            break;
        case KPRT_ESC('Q'):
            if ((data[0] * escpj_ank_pitch(dev)) > dev->left_margin)
                dev->right_margin = fmin(data[0] * escpj_ank_pitch(dev), dev->prt.page_width);
            break;
        case KPRT_ESC('l'):
            if ((data[0] * escpj_ank_pitch(dev)) < dev->right_margin)
                dev->left_margin = data[0] * escpj_ank_pitch(dev);
            break;
        case KPRT_ESC('$'):
            escpj_move_to_x(dev, WORD(data) * escpj_unit(dev, 1.0 / 60.0));
            break;
        case KPRT_ESC('\\'):
            escpj_move_to_x(dev, dev->x + (int16_t) WORD(data) * escpj_unit(dev, ESCPJ_DOT));
            break;
        case KPRT_ESC('J'):
            escpj_move_to_y(dev, dev->y + data[0] * ESCPJ_DOT);
            break;
        case KPRT_ESC('j'):
            escpj_move_to_y(dev, dev->y - data[0] * ESCPJ_DOT);
            break;
        case KPRT_ESC('f'):
            if (data[0] == 0)
                escpj_move_to_x(dev, dev->x + data[1] * escpj_ank_pitch(dev));
            else if (data[0] == 1) {
                dev->x = 0.0;
                escpj_move_to_y(dev, dev->y + data[1] * dev->line_spacing);
            }
            break;

        case KPRT_ESC('0'):
            dev->line_spacing = 1.0 / 8.0;
            break;
        case KPRT_ESC('1'):
            dev->line_spacing = 7.0 / 72.0;
            break;
        case KPRT_ESC('2'):
            dev->line_spacing = 1.0 / 6.0;
            break;
        case KPRT_ESC('3'):
            dev->line_spacing = data[0] / 180.0;
            break;
        case KPRT_ESC('+'):
            dev->line_spacing = data[0] / 360.0;
            break;
        case KPRT_ESC('A'):
            dev->line_spacing = data[0] / 60.0;
            break;

        case KPRT_ESC('D'):
            dev->num_htabs = 0;
            for (int i = 0; (i < len) && (i < ESCPJ_HTABS); i++)
                dev->htabs[dev->num_htabs++] = data[i] * escpj_ank_pitch(dev);
            break;
        case KPRT_ESC('B'):
        case KPRT_ESC('b'):
            {
                const int channel = (cmd == KPRT_ESC('b')) ? data[0] : 0;

                if (channel >= ESCPJ_VFUS)
                    break;
                if (cmd == KPRT_ESC('b')) {
                    data++;
                    len -= 2;
                }
                dev->num_vtabs[channel] = 0;
                for (int i = 0; (i < len) && (i < ESCPJ_VTABS); i++)
                    dev->vtabs[channel][dev->num_vtabs[channel]++] = data[i] * dev->line_spacing;
            }
            break;
        case KPRT_ESC('/'):
            if (data[0] < ESCPJ_VFUS)
                dev->vfu = data[0];
            break;
        case KPRT_ESC('e'):
            if (!data[1])
                break;
            if (data[0] == 0) {
                dev->num_htabs = ESCPJ_HTABS;
                for (int i = 0; i < ESCPJ_HTABS; i++)
                    dev->htabs[i] = (i + 1) * data[1] * escpj_ank_pitch(dev);
            } else if (data[0] == 1) {
                dev->num_vtabs[0] = ESCPJ_VTABS;
                for (int i = 0; i < ESCPJ_VTABS; i++)
                    dev->vtabs[0][i] = (i + 1) * data[1] * dev->line_spacing;
            }
            break;

        case KPRT_ESC('k'):
        case KPRT_FS('k'):
            dev->gothic = data[0] != 0;
            break;
        case KPRT_ESC('X'):
            if (data[0] >= 5)
                dev->pitch = data[0] / 360.0;
            if (WORD(&data[1]))
                dev->points = WORD(&data[1]) / 2.0;
            break;
        case KPRT_ESC('P'):
            dev->pitch = 1.0 / 10.0;
            break;
        case KPRT_ESC('M'):
            dev->pitch = 1.0 / 12.0;
            break;
        case KPRT_ESC('g'):
            dev->pitch = 1.0 / 15.0;
            break;
        case KPRT_ESC(' '):
            dev->ank_space = data[0] * ESCPJ_DOT;
            break;
        case KPRT_ESC('E'):
        case KPRT_ESC('G'):
            dev->bold = true;
            break;
        case KPRT_ESC('F'):
        case KPRT_ESC('H'):
            dev->bold = false;
            break;
        case KPRT_ESC('4'):
            dev->italic = true;
            break;
        case KPRT_ESC('5'):
            dev->italic = false;
            break;
        case KPRT_ESC('!'):
            dev->pitch     = (data[0] & 0x01) ? (1.0 / 12.0) : (1.0 / 10.0);
            dev->condensed = !!(data[0] & 0x04);
            dev->bold      = !!(data[0] & 0x18);
            dev->wide      = !!(data[0] & 0x20);
            dev->italic    = !!(data[0] & 0x40);
            dev->score     = !!(data[0] & 0x80);
            dev->score_pos = SCORE_UNDER;
            break;
        case KPRT_ESC('-'):
        case KPRT_FS('-'):
            if ((data[0] % '0') <= ((cmd == KPRT_FS('-')) ? 2 : 1)) {
                dev->score     = data[0] % '0';
                dev->score_pos = SCORE_UNDER;
            }
            break;
        case KPRT_ESC('S'):
            dev->super = (data[0] % '0') == 0;
            dev->sub   = (data[0] % '0') == 1;
            break;
        case KPRT_ESC('T'):
            dev->super = false;
            dev->sub   = false;
            break;
        case KPRT_ESC('W'):
            escpj_switch(&dev->wide, data[0]);
            dev->wide_line = false;
            break;
        case KPRT_ESC('w'):
            escpj_switch(&dev->tall, data[0]);
            break;
        case KPRT_ESC(0x19):
            if (data[0] == 'R')
                escpj_eject(dev);
            break;

        case KPRT_ESC('.'):
            escpj_raster(dev, data, len);
            break;
        case KPRT_ESC('*'):
            escpj_bit_image(dev, data[0], WORD(&data[1]), &data[3]);
            break;
        case KPRT_ESC('K'):
            escpj_bit_image(dev, dev->density[0], WORD(data), &data[2]);
            break;
        case KPRT_ESC('L'):
            escpj_bit_image(dev, dev->density[1], WORD(data), &data[2]);
            break;
        case KPRT_ESC('Y'):
            escpj_bit_image(dev, dev->density[2], WORD(data), &data[2]);
            break;
        case KPRT_ESC('Z'):
            escpj_bit_image(dev, dev->density[3], WORD(data), &data[2]);
            break;
        case KPRT_ESC('?'):
            for (int i = 0; i < 4; i++) {
                if (data[0] == "KLYZ"[i])
                    dev->density[i] = data[1];
            }
            break;
        case KPRT_ESC('r'):
            {
                /* Black, magenta, cyan, violet, yellow, red and green. */
                static const uint8_t colors[] = { 0, 3, 5, 1, 6, 2, 4 };

                if (data[0] < sizeof(colors))
                    dev->color = colors[data[0]];
            }
            break;
        case KPRT_ESC('@'):
            {
                /* The paper stays where it is. */
                const double y = dev->y;

                escpj_end_line(dev);
                escpj_reset(dev);
                dev->y = y;
            }
            break;

        case KPRT_FS('&'):
            dev->prt.two_byte = true;
            break;
        case KPRT_FS('.'):
            dev->prt.two_byte = false;
            break;
        case KPRT_FS(0x0f):
            dev->half = true;
            break;
        case KPRT_FS(0x12):
            dev->half = false;
            break;
        case KPRT_FS('S'):
            dev->kanji_left  = data[0] * ESCPJ_DOT;
            dev->kanji_right = data[1] * ESCPJ_DOT;
            break;
        case KPRT_FS('T'):
            dev->half_left  = data[0] * ESCPJ_DOT;
            dev->half_right = data[1] * ESCPJ_DOT;
            break;
        case KPRT_FS('W'):
            escpj_switch(&dev->wide, data[0]);
            escpj_switch(&dev->tall, data[0]);
            break;
        case KPRT_FS('J'):
            dev->vertical = true;
            break;
        case KPRT_FS('K'):
            dev->vertical = false;
            break;
        case KPRT_FS('D'):
            {
                const uint8_t first  = kprt_half_width((data[0] << 8) | data[1]);
                const uint8_t second = kprt_half_width((data[2] << 8) | data[3]);

                if (first && second)
                    escpj_print(dev, first, second, true);
            }
            break;
        case KPRT_FS('!'):
            dev->wide      = !!(data[0] & 0x08);
            dev->tall      = !!(data[0] & 0x04);
            dev->half      = !!(data[0] & 0x02);
            dev->vertical  = !!(data[0] & 0x01);
            dev->score     = !!(data[0] & 0x80);
            dev->score_pos = SCORE_UNDER;
            break;

        default:
            break;
    }
}

static const kprt_callbacks_t escpj_callbacks = {
    .cmds     = escpj_cmds,
    .num_cmds = sizeof(escpj_cmds) / sizeof(escpj_cmds[0]),
    .exec     = escpj_exec,
    .extra    = escpj_extra,
    .put_char = escpj_put_char,
    .new_page = escpj_new_page,
    .reset    = escpj_reset
};

static void *
escpj_init(UNUSED(const device_t *info))
{
    escpj_t *dev = calloc(1, sizeof(escpj_t));

    if (!kprt_init(&dev->prt, &escpj_callbacks, dev)) {
        free(dev);
        return NULL;
    }
    return dev;
}

static void
escpj_close(void *priv)
{
    escpj_t *dev = priv;

    if (!dev)
        return;
    kprt_close(&dev->prt);
    free(dev);
}

// clang-format off
static const device_config_t escpj_config[] = {
    KPRT_PAPER_CONFIG,
    KPRT_FONT_CONFIG("mincho", "Mincho font"),
    KPRT_FONT_CONFIG("gothic", "Gothic font"),
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t lpt_prt_escpj_device = {
    .name          = "Generic Japanese ESC/P Dot-Matrix Printer",
    .internal_name = "dot_matrix_jp",
    .flags         = DEVICE_LPT | DEVICE_HOTPLUG,
    .local         = 0,
    .init          = escpj_init,
    .close         = escpj_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = escpj_config
};
