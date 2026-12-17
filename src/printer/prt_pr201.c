/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NEC PC-PR201 series printer emulation.
 *
 *          Based on the PC-PR201 emulation of Neko Project 21/W rev. 108
 *          (win9x/commng/print/pmpr201.cpp). Horizontal tabs, the VFU and
 *          half-width hiragana, which it parses but does not act on, are
 *          added here, and the pitch of single-byte characters is the
 *          printer's 10, 12 or 17 CPI.
 *
 *          The printer has 24 wires and a pitch of 1/160 inch in both
 *          directions. Downloaded characters are accepted and ignored.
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

#define PR201_DOT      (1.0 / 160.0)
#define PR201_CHAR     (24.0 * PR201_DOT) /* height of a character, 10.8 points */
#define PR201_WIDTH    13.6               /* 136 columns */
#define PR201_VFU_LINE (1.0 / 6.0)
#define PR201_VFU_MAX  256
#define PR201_TABS     64
#define PR201_EPSILON  0.0005

typedef struct pr201_t {
    kprt_t prt; /* must be first */

    double x; /* print position: from the left margin, */
    double y; /* and from the top of the page */
    double page_length;
    double left_margin;
    double right_margin; /* from the left edge of the paper */
    double line_feed;
    double kanji_width;
    double kanji_scale; /* horizontal only */
    double baseline;    /* shift of this line's baseline by tall characters */
    int    line_scale;  /* tallest character in this line */

    char    mode; /* N HS pica, H HD pica, Q condensed, E elite, P proportional, K kanji, t vertical */
    char    script;
    uint8_t scale_x;
    uint8_t scale_y;
    uint8_t color;
    uint8_t line_pos; /* 1 under, 2 over */
    uint8_t line_count;
    uint8_t line_width;
    int     space_left; /* in dots */
    int     space_right;
    bool    line_on;
    bool    bold;
    bool    hiragana;
    bool    reverse;
    bool    pair; /* next two half-width characters share a cell */
    uint8_t pair_first;

    double   tabs[PR201_TABS];
    int      num_tabs;
    uint16_t vfu[PR201_VFU_MAX]; /* channels 1-12 in bits 0-11 */
    int      vfu_lines;
} pr201_t;

static const kprt_cmd_t pr201_cmds[] = {
    KPRT_FIXED("\x01", 0),
    KPRT_FIXED("\x02", 0),
    KPRT_FIXED("\x03", 0),
    KPRT_FIXED("\x04", 0),
    KPRT_FIXED("\x05", 0),
    KPRT_FIXED("\x06", 0),
    KPRT_FIXED("\x07", 0),
    KPRT_FIXED("\x08", 0),
    KPRT_FIXED("\x09", 0), /* HT */
    KPRT_FIXED("\x0a", 0), /* LF */
    KPRT_FIXED("\x0b", 0), /* VT */
    KPRT_FIXED("\x0c", 0), /* FF */
    KPRT_FIXED("\x0d", 0), /* CR */
    KPRT_FIXED("\x0e", 0), /* SO: double width */
    KPRT_FIXED("\x0f", 0), /* SI: normal width */
    KPRT_FIXED("\x10", 0),
    KPRT_FIXED("\x11", 0), /* DC1: select */
    KPRT_FIXED("\x12", 0),
    KPRT_FIXED("\x13", 0), /* DC3: deselect */
    KPRT_FIXED("\x14", 0),
    KPRT_FIXED("\x15", 0),
    KPRT_FIXED("\x16", 0),
    KPRT_FIXED("\x17", 0),
    KPRT_FIXED("\x18", 0), /* CAN */
    KPRT_FIXED("\x19", 0),
    KPRT_FIXED("\x1a", 0),
    KPRT_TERM("\x1d", 0x1e), /* GS ... RS: VFU */
    KPRT_FIXED("\x1e", 0),
    KPRT_FIXED("\x1f", 1), /* US: VFU channel or line feeds */

    KPRT_FIXED("\x1b" "N", 0),
    KPRT_FIXED("\x1b" "H", 0),
    KPRT_FIXED("\x1b" "Q", 0),
    KPRT_FIXED("\x1b" "E", 0),
    KPRT_FIXED("\x1b" "P", 0),
    KPRT_FIXED("\x1b" "K", 0),
    KPRT_FIXED("\x1b" "t", 0),
    KPRT_FIXED("\x1b" "n", 1),
    KPRT_FIXED("\x1b" "$", 0), /* katakana */
    KPRT_FIXED("\x1b" "&", 0), /* hiragana */
    KPRT_FIXED("\x1b" "#", 0),
    KPRT_FIXED("\x1b" "s", 1),
    KPRT_FIXED("\x1b" "+", 3 + 72), /* 24 x 24 user character */
    KPRT_FIXED("\x1b" "*", 3 + 32), /* 16 x 16 user character */
    KPRT_FIXED("\x1b" "l", 6),      /* download characters */
    KPRT_FIXED("\x1b" "l+", 0),
    KPRT_FIXED("\x1b" "l-", 0),
    KPRT_FIXED("\x1b" "l0", 0),
    KPRT_FIXED("\x1b" "e", 2), /* character scale */
    KPRT_FIXED("\x1b" "R", 4), /* repeat a character */
    KPRT_FIXED("\x1b" "!", 0),
    KPRT_FIXED("\x1b" "\"", 0),
    KPRT_FIXED("\x1b" "_", 1),
    KPRT_FIXED("\x1b" "X", 0),
    KPRT_FIXED("\x1b" "Y", 0),
    KPRT_FIXED("\x1b" "d", 1),
    KPRT_FIXED("\x1b" "\x00", 0), /* dot spaces */
    KPRT_FIXED("\x1b" "\x01", 0),
    KPRT_FIXED("\x1b" "\x02", 0),
    KPRT_FIXED("\x1b" "\x03", 0),
    KPRT_FIXED("\x1b" "\x04", 0),
    KPRT_FIXED("\x1b" "\x05", 0),
    KPRT_FIXED("\x1b" "\x06", 0),
    KPRT_FIXED("\x1b" "\x07", 0),
    KPRT_FIXED("\x1b" "\x08", 0),
    KPRT_COUNT("\x1b" "S", 4, 1), /* graphics: 8, 16 and 24 dots high */
    KPRT_COUNT("\x1b" "I", 4, 2),
    KPRT_COUNT("\x1b" "J", 4, 3),
    KPRT_FIXED("\x1b" "V", 4 + 1), /* the same, repeating one column */
    KPRT_FIXED("\x1b" "W", 4 + 2),
    KPRT_FIXED("\x1b" "U", 4 + 3),
    KPRT_FIXED("\x1b" "F", 4), /* horizontal position */
    KPRT_FIXED("\x1b" "D", 0), /* copy mode */
    KPRT_FIXED("\x1b" "M", 0), /* native mode */
    KPRT_FIXED("\x1b" ">", 0),
    KPRT_FIXED("\x1b" "]", 0),
    KPRT_TERM("\x1b" "(", '.'), /* set tabs */
    KPRT_TERM("\x1b" ")", '.'), /* clear tabs */
    KPRT_FIXED("\x1b" "2", 0),  /* clear all tabs */
    KPRT_TERM("\x1b" "v", '.'),
    KPRT_FIXED("\x1b" "L", 3), /* margins */
    KPRT_FIXED("\x1b" "/", 3),
    KPRT_FIXED("\x1b" "h", 1),
    KPRT_FIXED("\x1b" "q", 0), /* two characters in a cell */
    KPRT_FIXED("\x1b" "A", 0), /* line feeds */
    KPRT_FIXED("\x1b" "B", 0),
    KPRT_FIXED("\x1b" "T", 2),
    KPRT_FIXED("\x1b" "f", 0),
    KPRT_FIXED("\x1b" "r", 0),
    KPRT_FIXED("\x1b" "a", 0), /* eject */
    KPRT_FIXED("\x1b" "b", 0),
    KPRT_FIXED("\x1b" "O", 1),
    KPRT_FIXED("\x1b" "C", 1), /* colour */
    KPRT_FIXED("\x1b" "c1", 0), /* initialize */

    KPRT_FIXED("\x1c" "04L", 3), /* underline style */
    KPRT_TERM("\x1c" "w", '.'),  /* dot spaces around characters */
    KPRT_TERM("\x1c" "m", '.'),
    KPRT_TERM("\x1c" "f", '.'),
    KPRT_FIXED("\x1c" "P", 0),
    KPRT_FIXED("\x1c" "A", 0), /* kanji sizes and pitches */
    KPRT_FIXED("\x1c" "B", 0),
    KPRT_FIXED("\x1c" "C", 0),
    KPRT_FIXED("\x1c" "D", 0),
    KPRT_FIXED("\x1c" "F", 0),
    KPRT_FIXED("\x1c" "G", 0),
    KPRT_TERM("\x1c" "p", '.'),
    KPRT_FIXED("\x1c" "04S", 3), /* kanji size */
    KPRT_FIXED("\x1c" "06F", 5),
    KPRT_TERM("\x1c" "c", '.')
};

/* A number of fixed length, where anything but a digit counts as 0. */
static int
pr201_number(const uint8_t *data, int digits)
{
    int value = 0;

    for (int i = 0; i < digits; i++)
        value = value * 10 + (((data[i] >= '0') && (data[i] <= '9')) ? (data[i] - '0') : 0);
    return value;
}

/* Numbers separated by commas. */
static int
pr201_list(const uint8_t *data, int len, int *values, int max)
{
    int count = 0;

    for (int i = 0; (i < len) && (count < max); i++) {
        int value = 0;

        for (; (i < len) && (data[i] != ','); i++) {
            if ((data[i] >= '0') && (data[i] <= '9') && (value < 10000))
                value = value * 10 + (data[i] - '0');
        }
        values[count++] = value;
    }
    return count;
}

/* Width of a single-byte character at normal scale, outside kanji mode. */
static double
pr201_ank_width(const pr201_t *dev)
{
    switch (dev->mode) {
        case 'Q':
            return 1.0 / 17.0;
        case 'E':
            return 1.0 / 12.0;
        case 'P': /* Widths really depend on the character. */
            return 0.9 / 10.0;
        case 'K':
        case 't':
            return dev->kanji_width / 2.0;
        default:
            return 1.0 / 10.0;
    }
}

static void
pr201_end_line(pr201_t *dev)
{
    kprt_flush(&dev->prt.page, dev->baseline);
    dev->baseline   = 0.0;
    dev->line_scale = 1;
}

static void
pr201_eject(pr201_t *dev)
{
    pr201_end_line(dev);
    kprt_eject(&dev->prt);
    dev->y = 0.0;
}

static void
pr201_line_feed(pr201_t *dev, double distance)
{
    pr201_end_line(dev);
    dev->y += dev->reverse ? -distance : distance;
    if (dev->y < 0.0)
        dev->y = 0.0;
    if (dev->y > (dev->page_length - PR201_EPSILON)) {
        const double rest = dev->y - dev->page_length;

        kprt_eject(&dev->prt);
        dev->y = (rest > 0.0) ? fmod(rest, dev->page_length) : 0.0;
    }
}

static void
pr201_lf(pr201_t *dev)
{
    if (dev->line_feed > 0.0)
        pr201_line_feed(dev, dev->line_feed * dev->line_scale);
    else {
        /* Without paper movement it only returns the print head. */
        kprt_flush(&dev->prt.page, dev->baseline);
        dev->x = 0.0;
    }
}

/* Make room for something of this width, starting a new line if need be. */
static void
pr201_make_room(pr201_t *dev, double width)
{
    if ((dev->x > 0.0) && ((dev->x + width) > (dev->right_margin - dev->left_margin + PR201_EPSILON))) {
        dev->x = 0.0;
        pr201_lf(dev);
    }
    if ((dev->y + PR201_CHAR) > (dev->prt.page_height + PR201_EPSILON))
        pr201_eject(dev);
}

/* Lines above or below what is printed from here on. */
static void
pr201_score(pr201_t *dev, double width)
{
    const double x     = dev->left_margin + dev->x;
    const double top   = dev->y - PR201_CHAR * (dev->scale_y - 1);
    const double thick = ((dev->line_width > 3) ? 2.0 : 1.0) * PR201_DOT;

    if (!dev->line_on)
        return;
    for (int i = 0; i < dev->line_count; i++) {
        const double inset = thick * (0.5 + 2.0 * i);

        kprt_line(&dev->prt.page, x, x + width,
                  (dev->line_pos == 2) ? (top + inset) : (top + PR201_CHAR * dev->scale_y - inset),
                  thick, dev->color, false);
    }
}

static void
pr201_put_char(void *priv, uint16_t code)
{
    pr201_t     *dev = priv;
    kprt_glyph_t glyph;
    double       pitch;
    double       width;
    uint8_t      second = 0;
    const bool   kanji  = dev->prt.two_byte;

    if (kanji) {
        const uint8_t row = code >> 8;

        /* Half-width characters also have two-byte codes: 00h before the
           character, or rows 9 and 10 for ASCII and katakana. */
        if (row == 0x29)
            code &= 0x7f;
        else if (row == 0x2a)
            code = (code & 0x7f) | 0x80;
        else if (row == 0xff)
            return;
    } else if ((code < 0x20) || (code == 0x7f) || (code == 0xff))
        return;

    if (dev->pair) {
        if (!kanji || (code > 0xff))
            dev->pair = false;
        else if (!dev->pair_first) {
            dev->pair_first = (uint8_t) code;
            return;
        } else {
            second          = (uint8_t) code;
            code            = dev->pair_first;
            dev->pair       = false;
            dev->pair_first = 0;
        }
    }

    memset(&glyph, 0, sizeof(glyph));
    glyph.code     = code;
    glyph.second   = second;
    glyph.size     = PR201_CHAR;
    glyph.scale_x  = dev->scale_x;
    glyph.scale_y  = dev->scale_y;
    glyph.face     = KPRT_MINCHO;
    glyph.color    = dev->color;
    glyph.bold     = dev->bold;
    glyph.rotate   = dev->mode == 't';
    glyph.hiragana = dev->hiragana;

    if ((code > 0xff) || second) {
        pitch = dev->kanji_width;
        glyph.scale_x *= dev->kanji_scale;
        width = glyph.size * glyph.scale_x;
    } else {
        pitch = pr201_ank_width(dev);
        if (kanji)
            glyph.scale_x *= dev->kanji_scale;
        else if (dev->mode == 'Q')
            glyph.scale_x *= 10.0 / 17.0;
        else if (dev->mode == 'E')
            glyph.scale_x *= 10.0 / 12.0;
        width = glyph.size * glyph.scale_x / 2.0;
    }
    pitch *= dev->scale_x;

    pr201_make_room(dev, dev->space_left * PR201_DOT + pitch);
    pr201_score(dev, (dev->space_left + dev->space_right) * PR201_DOT + pitch);
    dev->x += dev->space_left * PR201_DOT;

    glyph.x = dev->left_margin + dev->x + (pitch - width) / 2.0;
    glyph.y = dev->y - PR201_CHAR * (dev->scale_y - 1);
    if (dev->script != '0') {
        glyph.scale_y /= 2.0;
        if (dev->script == '2')
            glyph.y += glyph.size * glyph.scale_y;
    }
    kprt_glyph(&dev->prt.page, &glyph);

    if (dev->scale_y > dev->line_scale) {
        dev->line_scale = dev->scale_y;
        dev->baseline   = PR201_CHAR * (dev->scale_y - 1);
    }
    dev->x += pitch + dev->space_right * PR201_DOT;
}

/* Bit 0 of a column's first byte is its top dot. */
static void
pr201_graphics(pr201_t *dev, const uint8_t *data, int bytes, bool repeat)
{
    const int    columns = pr201_number(data, 4);
    const double width   = dev->scale_x * PR201_DOT;
    const double height  = ((bytes == 1) ? 2.0 : 1.0) * PR201_DOT; /* 8 dots are as high as 16 */

    data += 4;
    pr201_make_room(dev, columns * width);
    for (int i = 0; i < columns; i++) {
        for (int bit = 0; bit < (bytes * 8); bit++) {
            if (data[bit >> 3] & (1 << (bit & 7)))
                kprt_dot(&dev->prt.page, dev->left_margin + dev->x, dev->y + bit * height, width, height, dev->color);
        }
        dev->x += width;
        if (!repeat)
            data += bytes;
    }
}

/* Feed the paper to the next line punched in a VFU channel. Until a program
   loads the VFU, channel 2 is punched every 6 lines. */
static void
pr201_skip(pr201_t *dev, int channel)
{
    const int line = (int) floor(dev->y / PR201_VFU_LINE + PR201_EPSILON);

    if (channel == 1) {
        pr201_eject(dev);
        return;
    }
    if (dev->vfu_lines) {
        for (int i = line + 1; i < dev->vfu_lines; i++) {
            if (dev->vfu[i] & (1 << (channel - 1))) {
                pr201_end_line(dev);
                dev->y = i * PR201_VFU_LINE;
                return;
            }
        }
        pr201_eject(dev);
    } else if (channel == 2) {
        pr201_end_line(dev);
        dev->y = (line / 6 + 1) * 6 * PR201_VFU_LINE;
        if (dev->y > (dev->page_length - PR201_EPSILON))
            pr201_eject(dev);
    }
}

/* Two bytes a line, of six channels each, marked by bit 6. Channel 1 is
   punched in the first line and in the one after the last. */
static void
pr201_load_vfu(pr201_t *dev, const uint8_t *data, int len)
{
    int lines = 0;

    dev->vfu_lines   = 0;
    dev->page_length = dev->prt.page_height;
    for (int i = 0; ((i + 1) < len) && (lines < PR201_VFU_MAX); i += 2) {
        if (!(data[i] & 0x40))
            return;
        dev->vfu[lines] = (data[i] & 0x3f) | ((data[i + 1] & 0x3f) << 6);
        if (lines && (dev->vfu[lines] & 1))
            break;
        lines++;
    }
    if (lines < 2)
        return;
    dev->vfu_lines = lines;
    if ((lines * PR201_VFU_LINE) < dev->page_length)
        dev->page_length = lines * PR201_VFU_LINE;
}

static void
pr201_set_tabs(pr201_t *dev, const uint8_t *data, int len, bool set)
{
    int columns[PR201_TABS];
    int count = pr201_list(data, len, columns, PR201_TABS);

    for (int i = 0; i < count; i++) {
        const double pos = columns[i] * pr201_ank_width(dev) * dev->scale_x;
        int          j;

        for (j = 0; j < dev->num_tabs; j++) {
            if (fabs(dev->tabs[j] - pos) < PR201_EPSILON)
                break;
        }
        if (set && (j == dev->num_tabs) && (j < PR201_TABS))
            dev->tabs[dev->num_tabs++] = pos;
        else if (!set && (j < dev->num_tabs))
            dev->tabs[j] = dev->tabs[--dev->num_tabs];
    }
}

static void
pr201_tab(pr201_t *dev)
{
    double next = 0.0;

    for (int i = 0; i < dev->num_tabs; i++) {
        if ((dev->tabs[i] > (dev->x + PR201_EPSILON)) && ((next == 0.0) || (dev->tabs[i] < next)))
            next = dev->tabs[i];
    }
    if ((next > 0.0) && (next < (dev->right_margin - dev->left_margin)))
        dev->x = next;
}

static void
pr201_set_kanji(pr201_t *dev, double points, double width)
{
    dev->kanji_scale = points / 10.8;
    dev->kanji_width = width;
}

static void
pr201_defaults(pr201_t *dev)
{
    dev->x            = 0.0;
    dev->page_length  = dev->prt.page_height;
    dev->left_margin  = 0.0;
    dev->right_margin = PR201_WIDTH;
    dev->line_feed    = 1.0 / 6.0;
    dev->baseline     = 0.0;
    dev->line_scale   = 1;
    dev->mode         = 'N';
    dev->script       = '0';
    dev->scale_x      = 1;
    dev->scale_y      = 1;
    dev->color        = KPRT_BLACK;
    dev->line_pos     = 1;
    dev->line_count   = 1;
    dev->line_width   = 2;
    dev->space_left   = 0;
    dev->space_right  = 0;
    dev->line_on      = false;
    dev->bold         = false;
    dev->hiragana     = false;
    dev->reverse      = false;
    dev->pair         = false;
    dev->pair_first   = 0;
    dev->num_tabs     = 0;
    dev->vfu_lines    = 0;
    pr201_set_kanji(dev, 10.8, 3.0 / 20.0);

    if (dev->right_margin > dev->prt.page_width)
        dev->right_margin = dev->prt.page_width;
    dev->prt.two_byte = false;
}

static void
pr201_reset(void *priv)
{
    pr201_t *dev = priv;

    dev->y = 0.0;
    pr201_defaults(dev);
}

static void
pr201_new_page(void *priv)
{
    pr201_t *dev = priv;

    dev->x          = 0.0;
    dev->y          = 0.0;
    dev->baseline   = 0.0;
    dev->line_scale = 1;
}

static int
pr201_extra(void *priv, uint32_t cmd, const uint8_t *data, int len)
{
    const pr201_t *dev = priv;
    int            total = 0;

    switch (cmd) {
        case KPRT_ESC('l'):
            switch (dev->mode) {
                case 'N':
                case 'H':
                    total = 6 + 50;
                    break;
                case 'Q':
                    total = 6 + 38;
                    break;
                case 'E':
                    total = 6 + 41;
                    break;
                case 'P':
                    total = 6 + 3 * pr201_number(&data[2], 2);
                    break;
                default:
                    break;
            }
            break;
        case KPRT_ESC('R'):
            total = dev->prt.two_byte ? 5 : 4;
            break;
        default:
            break;
    }
    return (total > len) ? (total - len) : 0;
}

static void
pr201_exec(void *priv, uint32_t cmd, const uint8_t *data, int len)
{
    pr201_t *dev = priv;

    switch (cmd) {
        case 0x09:
            pr201_tab(dev);
            break;
        case 0x0a:
            pr201_lf(dev);
            break;
        case 0x0b:
            pr201_skip(dev, 2);
            break;
        case 0x0c:
            pr201_eject(dev);
            break;
        case 0x0d:
            kprt_flush(&dev->prt.page, dev->baseline);
            dev->x = 0.0;
            break;
        case 0x0e:
            dev->scale_x = 2;
            break;
        case 0x0f:
            dev->scale_x = 1;
            break;
        case 0x11:
            dev->prt.deselected = false;
            break;
        case 0x13:
            dev->prt.deselected = true;
            break;
        case 0x1d:
            pr201_load_vfu(dev, data, len);
            break;
        case 0x1f:
            if ((data[0] >= 1) && (data[0] <= 12))
                pr201_skip(dev, data[0]);
            for (int i = 16; i < data[0]; i++)
                pr201_lf(dev);
            break;

        case KPRT_ESC('N'):
        case KPRT_ESC('H'):
        case KPRT_ESC('Q'):
        case KPRT_ESC('E'):
        case KPRT_ESC('P'):
        case KPRT_ESC('K'):
        case KPRT_ESC('t'):
            dev->mode         = cmd & 0xff;
            dev->prt.two_byte = (dev->mode == 'K') || (dev->mode == 't');
            break;
        case KPRT_ESC('$'):
            dev->hiragana = false;
            break;
        case KPRT_ESC('&'):
            dev->hiragana = true;
            break;
        case KPRT_ESC('s'):
            if ((data[0] >= '0') && (data[0] <= '2'))
                dev->script = data[0];
            break;
        case KPRT_ESC('e'):
            if ((data[0] >= '1') && (data[0] <= '9'))
                dev->scale_y = data[0] - '0';
            if ((data[1] >= '1') && (data[1] <= '9'))
                dev->scale_x = data[1] - '0';
            break;
        case KPRT_ESC('R'):
            for (int i = pr201_number(data, 3); i > 0; i--)
                pr201_put_char(dev, (len == 5) ? ((data[3] << 8) | data[4]) : data[3]);
            break;
        case KPRT_ESC('!'):
            dev->bold = true;
            break;
        case KPRT_ESC('"'):
            dev->bold = false;
            break;
        case KPRT_ESC('_'):
            if ((data[0] == '1') || (data[0] == '2'))
                dev->line_pos = data[0] - '0';
            break;
        case KPRT_ESC('X'):
            dev->line_on = true;
            break;
        case KPRT_ESC('Y'):
            dev->line_on = false;
            break;
        case KPRT_ESC(0):
        case KPRT_ESC(1):
        case KPRT_ESC(2):
        case KPRT_ESC(3):
        case KPRT_ESC(4):
        case KPRT_ESC(5):
        case KPRT_ESC(6):
        case KPRT_ESC(7):
        case KPRT_ESC(8):
            if ((dev->mode == 'P') || dev->prt.two_byte) {
                const double width = (cmd & 0xff) * dev->scale_x * PR201_DOT;

                pr201_score(dev, width);
                dev->x += width;
            }
            break;
        case KPRT_ESC('S'):
        case KPRT_ESC('V'):
            pr201_graphics(dev, data, 1, cmd == KPRT_ESC('V'));
            break;
        case KPRT_ESC('I'):
        case KPRT_ESC('W'):
            pr201_graphics(dev, data, 2, cmd == KPRT_ESC('W'));
            break;
        case KPRT_ESC('J'):
        case KPRT_ESC('U'):
            pr201_graphics(dev, data, 3, cmd == KPRT_ESC('U'));
            break;
        case KPRT_ESC('F'):
            dev->x = pr201_number(data, 4) * PR201_DOT;
            break;
        case KPRT_ESC('('):
        case KPRT_ESC(')'):
            pr201_set_tabs(dev, data, len, cmd == KPRT_ESC('('));
            break;
        case KPRT_ESC('2'):
            dev->num_tabs = 0;
            break;
        case KPRT_ESC('L'):
            dev->left_margin = pr201_number(data, 3) * pr201_ank_width(dev);
            break;
        case KPRT_ESC('/'):
            dev->right_margin = pr201_number(data, 3) * pr201_ank_width(dev);
            if (dev->right_margin > dev->prt.page_width)
                dev->right_margin = dev->prt.page_width;
            break;
        case KPRT_ESC('q'):
            dev->pair       = true;
            dev->pair_first = 0;
            break;
        case KPRT_ESC('A'):
            dev->line_feed = 1.0 / 6.0;
            break;
        case KPRT_ESC('B'):
            dev->line_feed = 1.0 / 8.0;
            break;
        case KPRT_ESC('T'):
            dev->line_feed = pr201_number(data, 2) / 120.0;
            break;
        case KPRT_ESC('f'):
            dev->reverse = false;
            break;
        case KPRT_ESC('r'):
            dev->reverse = true;
            break;
        case KPRT_ESC('a'):
        case KPRT_ESC('b'):
            pr201_eject(dev);
            break;
        case KPRT_ESC('C'):
            dev->color = data[0] & 7;
            break;
        case KPRT_ESC2('c', '1'):
            pr201_end_line(dev);
            pr201_defaults(dev);
            break;

        case KPRT_FS3('0', '4', 'L'):
            dev->line_count = (data[1] == '2') ? 2 : 1;
            dev->line_width = data[2] - '0';
            break;
        case KPRT_FS('w'):
            {
                int spaces[2] = { 0, 0 };

                pr201_list(data, len, spaces, 2);
                dev->space_left  = spaces[0];
                dev->space_right = spaces[1];
            }
            break;
        case KPRT_FS('A'):
            pr201_set_kanji(dev, 10.8, 3.0 / 20.0);
            break;
        case KPRT_FS('B'):
            pr201_set_kanji(dev, 10.8, 1.0 / 5.0);
            break;
        case KPRT_FS('C'):
            pr201_set_kanji(dev, 9.6, 1.0 / 6.0);
            break;
        case KPRT_FS('D'):
            pr201_set_kanji(dev, 9.6, 2.0 / 15.0);
            break;
        case KPRT_FS('F'):
            pr201_set_kanji(dev, 7.2, 1.0 / 10.0);
            break;
        case KPRT_FS('G'):
            pr201_set_kanji(dev, 12.0, 1.0 / 6.0);
            break;
        case KPRT_FS3('0', '4', 'S'):
            {
                /* In tenths of a point. The pitch stays, unless the
                   character would not fit. */
                static const struct {
                    int    tenths;
                    double points;
                } sizes[] = {
                    { 120, 12.0 }, { 108, 10.8 }, { 105, 10.8 }, { 96, 9.6 }, { 95, 9.6 }, { 72, 7.2 }, { 70, 7.2 }
                };
                const int tenths = pr201_number(data, 3);

                for (size_t i = 0; i < (sizeof(sizes) / sizeof(sizes[0])); i++) {
                    if (sizes[i].tenths == tenths)
                        pr201_set_kanji(dev, sizes[i].points, fmax(3.0 / 20.0, sizes[i].points / 72.0));
                }
            }
            break;

        default:
            break;
    }
}

static const kprt_callbacks_t pr201_callbacks = {
    .cmds     = pr201_cmds,
    .num_cmds = sizeof(pr201_cmds) / sizeof(pr201_cmds[0]),
    .exec     = pr201_exec,
    .extra    = pr201_extra,
    .put_char = pr201_put_char,
    .new_page = pr201_new_page,
    .reset    = pr201_reset
};

static void *
pr201_init(UNUSED(const device_t *info))
{
    pr201_t *dev = calloc(1, sizeof(pr201_t));

    if (!kprt_init(&dev->prt, &pr201_callbacks, dev)) {
        free(dev);
        return NULL;
    }
    return dev;
}

static void
pr201_close(void *priv)
{
    pr201_t *dev = priv;

    if (!dev)
        return;
    kprt_close(&dev->prt);
    free(dev);
}

// clang-format off
static const device_config_t pr201_config[] = {
    KPRT_PAPER_CONFIG,
    KPRT_FONT_CONFIG("mincho", "Mincho font"),
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t lpt_prt_pr201_device = {
    .name          = "NEC PC-PR201 Printer",
    .internal_name = "pc_pr201",
    .flags         = DEVICE_LPT | DEVICE_HOTPLUG,
    .local         = 0,
    .init          = pr201_init,
    .close         = pr201_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = pr201_config
};
