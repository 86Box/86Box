/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Common part of the Japanese printers: the parallel interface, the
 *          command parser, and a page with kanji, vertical writing and eight
 *          colours that is written out as a PNG file.
 *
 *          The parser works like that of Neko Project 21/W rev. 108
 *          (win9x/commng/print/cmdparser.cpp). NP21/W draws with Windows'
 *          GDI, this with FreeType.
 *
 *          Fonts are taken from, in this order: the device's settings,
 *          mincho.ttf/.ttc/.otf and gothic.ttf/.ttc/.otf in
 *          roms/printer/fonts, Windows' own Japanese fonts, and the 16-dot
 *          fonts in the PC-98's ROMs.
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
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/pit.h>
#include <86box/path.h>
#include <86box/plat.h>
#include <86box/lpt.h>
#include <86box/video.h>
#include <86box/png_struct.h>
#include <86box/printer.h>
#include <86box/prt_kanji.h>
#include <86box/prt_papersizes.h>
#include <86box/vid_pc98.h>
#include "prt_jisx0208.h"

#define KPRT_DPI 360

/* Height of the baseline above the bottom of the character cell, as in the
   usual Japanese fonts. */
#define KPRT_DESCENT 0.14

/* Page pixels hold the ink in bits 7-5, and its strength in bits 4-0. Magenta,
   cyan and yellow ink take the green, red and blue out of the NEC colour code. */
#define KPRT_INK(color) ((uint8_t) ((((color) & 4) ? 0 : 0x20) | (((color) & 2) ? 0 : 0x40) | (((color) & 1) ? 0 : 0x80)))

struct kprt_item_t {
    bool         is_line;
    bool         broken;
    uint8_t      color;
    double       x1;
    double       thickness;
    kprt_glyph_t glyph; /* x and y are also a line's */
};

extern FT_Library ft_lib;

#ifdef ENABLE_KPRT_LOG
int kprt_do_log = ENABLE_KPRT_LOG;

static void
kprt_log(const char *fmt, ...)
{
    va_list ap;

    if (kprt_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define kprt_log(fmt, ...)
#endif

/* ---- Characters ---- */

static uint16_t
kprt_jis_to_unicode(uint16_t jis)
{
    const int row  = (jis >> 8) - 0x20;
    const int cell = (jis & 0xff) - 0x20;

    if ((row < 1) || (row > 94) || (cell < 1) || (cell > 94) || !kanji_rows[row])
        return 0;
    return kanji_unicode[kanji_rows[row] - 1][cell - 1];
}

/* Hiragana for A6h-DDh, in the order of JIS X 0201's katakana. */
static const uint16_t kana_hiragana[] = {
    0x3092, 0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3083, 0x3085, 0x3087, 0x3063, 0x30fc, /* A6h-B0h */
    0x3042, 0x3044, 0x3046, 0x3048, 0x304a, 0x304b, 0x304d, 0x304f, 0x3051, 0x3053,         /* B1h-BAh */
    0x3055, 0x3057, 0x3059, 0x305b, 0x305d, 0x305f, 0x3061, 0x3064, 0x3066, 0x3068,         /* BBh-C4h */
    0x306a, 0x306b, 0x306c, 0x306d, 0x306e, 0x306f, 0x3072, 0x3075, 0x3078, 0x307b,         /* C5h-CEh */
    0x307e, 0x307f, 0x3080, 0x3081, 0x3082, 0x3084, 0x3086, 0x3088,                         /* CFh-D6h */
    0x3089, 0x308a, 0x308b, 0x308c, 0x308d, 0x308f, 0x3093                                  /* D7h-DDh */
};

static uint16_t
kprt_ank_to_unicode(uint8_t ch, bool hiragana)
{
    if (ch == 0x5c)
        return 0x00a5;
    if (ch == 0x7e)
        return 0x203e;
    if ((ch >= 0x20) && (ch <= 0x7e))
        return ch;
    if (hiragana && (ch >= 0xa6) && (ch <= 0xdd))
        return kana_hiragana[ch - 0xa6];
    if ((ch >= 0xa1) && (ch <= 0xdf))
        return 0xff61 + (ch - 0xa1);
    return 0;
}

uint8_t
kprt_half_width(uint16_t jis)
{
    const uint16_t uc = kprt_jis_to_unicode(jis);

    if ((uc >= 0xff01) && (uc <= 0xff5d))
        return uc - 0xff01 + '!';
    switch (uc) {
        case 0x3000:
            return ' ';
        case 0x3001:
            return ',';
        case 0x3002:
            return '.';
        case 0x2019:
        case 0x2032:
            return '\'';
        case 0x2018:
            return '`';
        case 0x201c:
        case 0x201d:
        case 0x2033:
            return '"';
        case 0xffe5:
            return '\\';
        default:
            return 0;
    }
}

/* In vertical writing these follow the direction of the text, so they stay as
   they are when the other characters are turned. */
static bool
kprt_follows_text(uint16_t uc)
{
    static const uint16_t chars[] = {
        0x2010, 0x2015, 0x2025, 0x2026, 0x3014, 0x3015, 0x30fc, 0xff08, 0xff09, 0xff0d, 0xff1a, 0xff1b,
        0xff1c, 0xff1d, 0xff1e, 0xff3b, 0xff3d, 0xff3f, 0xff5b, 0xff5c, 0xff5d, 0xff5e
    };

    if ((uc >= 0x3008) && (uc <= 0x3011))
        return true;
    for (size_t i = 0; i < (sizeof(chars) / sizeof(chars[0])); i++) {
        if (chars[i] == uc)
            return true;
    }
    return false;
}

/* ---- The page ---- */

static void
kprt_put_pixel(kprt_page_t *page, int x, int y, uint8_t color, unsigned strength)
{
    uint8_t *p;
    uint8_t  old;

    if ((x < 0) || (y < 0) || (x >= page->width) || (y >= page->height) || !strength || ((color & 7) == KPRT_WHITE))
        return;

    p   = &page->pixels[(size_t) y * page->width + x];
    old = *p & 0x1f;
    *p  = (*p & 0xe0) | KPRT_INK(color) | ((strength > old) ? strength : old);

    page->dirty = true;
}

static void
kprt_draw_rect(kprt_page_t *page, int x0, int y0, int x1, int y1, uint8_t color)
{
    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    for (int y = y0; (y < y1) && (y < page->height); y++) {
        for (int x = x0; (x < x1) && (x < page->width); x++)
            kprt_put_pixel(page, x, y, color, 31);
    }
}

/* Draw one character into a cell centred on (cx, cy), in pixels. */
static bool
kprt_draw_outline(kprt_page_t *page, const kprt_glyph_t *g, uint16_t uc, bool half, double cx, double cy, bool rotate)
{
    const double size    = g->size * KPRT_DPI;
    const double cell    = half ? (size / 2.0) : size;
    const double scale_x = g->scale_x * 65536.0;
    const double scale_y = g->scale_y * 65536.0;
    FT_Face      face    = page->face[g->face] ? page->face[g->face] : page->face[g->face ^ 1];
    FT_UInt      index;
    FT_Matrix    matrix;
    FT_Outline  *outline;
    FT_Bitmap   *bitmap;
    double       squeeze = 1.0;
    double       advance;
    double       dx;
    double       dy;

    if (!face || !uc)
        return false;
    index = FT_Get_Char_Index(face, uc);
    if (!index)
        return false;
    if (FT_Set_Char_Size(face, 0, (FT_F26Dot6) (size * 64.0), 72, 72) ||
        FT_Load_Glyph(face, index, FT_LOAD_NO_BITMAP | FT_LOAD_NO_HINTING) ||
        (face->glyph->format != FT_GLYPH_FORMAT_OUTLINE))
        return false;

    advance = face->glyph->advance.x / 64.0;
    if (advance > (cell * 1.02))
        squeeze = cell / advance;
    dx = -(advance * squeeze) / 2.0;
    dy = size * (KPRT_DESCENT - 0.5);

    /* Punctuation sits in another corner of the cell in vertical writing. */
    if (rotate && ((uc == 0x3001) || (uc == 0x3002) || (uc == 0xff0c) || (uc == 0xff0e))) {
        dx += size * 0.6;
        dy += size * 0.6;
    }

    outline   = &face->glyph->outline;
    matrix.xx = (FT_Fixed) (squeeze * 65536.0);
    matrix.xy = g->italic ? (FT_Fixed) (0.20 * 65536.0) : 0;
    matrix.yx = 0;
    matrix.yy = 0x10000;
    FT_Outline_Transform(outline, &matrix);
    FT_Outline_Translate(outline, (FT_Pos) (dx * 64.0), (FT_Pos) (dy * 64.0));

    matrix.xx = rotate ? 0 : (FT_Fixed) scale_x;
    matrix.xy = rotate ? (FT_Fixed) -scale_x : 0;
    matrix.yx = rotate ? (FT_Fixed) scale_y : 0;
    matrix.yy = rotate ? 0 : (FT_Fixed) scale_y;
    FT_Outline_Transform(outline, &matrix);

    if (FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL))
        return false;

    bitmap = &face->glyph->bitmap;
    for (int y = 0; y < (int) bitmap->rows; y++) {
        for (int x = 0; x < (int) bitmap->width; x++) {
            const unsigned strength = bitmap->buffer[y * bitmap->pitch + x] >> 3;
            const int      px       = (int) lround(cx) + face->glyph->bitmap_left + x;
            const int      py       = (int) lround(cy) - face->glyph->bitmap_top + y;

            for (int b = 0; b <= (g->bold ? 3 : 0); b++)
                kprt_put_pixel(page, px + b, py, g->color, strength);
        }
    }
    return true;
}

/* The same, from the PC-98's character generator. */
static void
kprt_draw_rom(kprt_page_t *page, const kprt_glyph_t *g, uint16_t code, double cx, double cy, bool rotate)
{
    const bool half = code < 0x100;
    const int  cols = half ? 8 : 16;
    const int  w    = (int) lround(g->size * g->scale_x * KPRT_DPI * ((half && !rotate) ? 0.5 : 1.0));
    const int  h    = (int) lround(g->size * g->scale_y * KPRT_DPI * ((half && rotate) ? 0.5 : 1.0));
    const int  x0   = (int) lround(cx - w / 2.0);
    const int  y0   = (int) lround(cy - h / 2.0);
    uint32_t   base;

    if (!page->font_rom)
        return;
    if (half)
        base = 0x800 + code * 16;
    else {
        const int row = (code >> 8) - 0x20;

        if ((row < 1) || (row > 0x5f))
            return;
        base = (((uint32_t) row << 8) | (code & 0x7f)) << 5;
    }

    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            /* Turned characters read from the bottom to the top. */
            const int col  = rotate ? ((h - 1 - y) * cols / h) : (x * cols / w);
            const int row  = rotate ? (x * 16 / w) : (y * 16 / h);
            uint8_t   bits = page->font_rom[half ? (base + row) : (base + row * 2 + (col >> 3))];

            if (bits & (0x80 >> (col & 7))) {
                for (int b = 0; b <= (g->bold ? 3 : 0); b++)
                    kprt_put_pixel(page, x0 + x + b, y0 + y, g->color, 31);
            }
        }
    }
}

static void
kprt_draw_glyph(kprt_page_t *page, const kprt_glyph_t *g, double shift)
{
    const double h      = g->size * g->scale_y;
    double       w      = g->size * g->scale_x;
    bool         rotate = g->rotate;
    uint16_t     uc;
    double       cx;
    double       cy;

    if (g->second) {
        /* Two characters side by side, turned together. */
        for (int i = 0; i < 2; i++) {
            const uint8_t ch = i ? g->second : (uint8_t) g->code;

            uc = kprt_ank_to_unicode(ch, false);
            cx = (g->x + w / 2.0) * KPRT_DPI;
            cy = (g->y + shift + h * (i ? 0.25 : 0.75)) * KPRT_DPI;
            if (!kprt_draw_outline(page, g, uc, true, cx, cy, true))
                kprt_draw_rom(page, g, ch, cx, cy, true);
        }
        return;
    }

    if (g->code < 0x100) {
        uc     = kprt_ank_to_unicode((uint8_t) g->code, g->hiragana);
        rotate = false;
        w /= 2.0;
    } else {
        uc = kprt_jis_to_unicode(g->code);
        if (rotate && kprt_follows_text(uc))
            rotate = false;
    }
    cx = (g->x + w / 2.0) * KPRT_DPI;
    cy = (g->y + shift + h / 2.0) * KPRT_DPI;
    if (!kprt_draw_outline(page, g, uc, g->code < 0x100, cx, cy, rotate))
        kprt_draw_rom(page, g, g->code, cx, cy, rotate);
}

static void
kprt_draw_line(kprt_page_t *page, const kprt_item_t *item, double shift)
{
    const int x0    = (int) lround(item->glyph.x * KPRT_DPI);
    const int x1    = (int) lround(item->x1 * KPRT_DPI);
    int       thick = (int) lround(item->thickness * KPRT_DPI);
    int       y;

    if (thick < 1)
        thick = 1;
    y = (int) lround((item->glyph.y + shift) * KPRT_DPI) - thick / 2;
    if (!item->broken) {
        kprt_draw_rect(page, x0, y, x1, y + thick, item->color);
        return;
    }
    for (int x = x0; x < x1; x++) {
        if ((x % (KPRT_DPI / 15)) < (KPRT_DPI / 20))
            kprt_draw_rect(page, x, y, x + 1, y + thick, item->color);
    }
}

static kprt_item_t *
kprt_add_item(kprt_page_t *page)
{
    kprt_item_t *item;

    if (page->num_items == page->max_items) {
        const int    max  = page->max_items ? (page->max_items * 2) : 256;
        kprt_item_t *more = realloc(page->items, max * sizeof(*more));

        if (!more)
            return NULL;
        page->items     = more;
        page->max_items = max;
    }
    item = &page->items[page->num_items++];
    memset(item, 0, sizeof(*item));
    return item;
}

void
kprt_glyph(kprt_page_t *page, const kprt_glyph_t *glyph)
{
    kprt_item_t *item;

    if ((glyph->code == 0x2121) || ((glyph->code == ' ') && !glyph->second))
        return;
    item = kprt_add_item(page);
    if (item)
        item->glyph = *glyph;
}

void
kprt_line(kprt_page_t *page, double x0, double x1, double y, double thickness, uint8_t color, bool broken)
{
    kprt_item_t *item = kprt_add_item(page);

    if (!item)
        return;
    item->is_line   = true;
    item->broken    = broken;
    item->color     = color;
    item->glyph.x   = x0;
    item->glyph.y   = y;
    item->x1        = x1;
    item->thickness = thickness;
}

void
kprt_dot(kprt_page_t *page, double x, double y, double w, double h, uint8_t color)
{
    const int x0 = (int) lround(x * KPRT_DPI);
    const int y0 = (int) lround(y * KPRT_DPI);
    int       x1 = (int) lround((x + w) * KPRT_DPI);
    int       y1 = (int) lround((y + h) * KPRT_DPI);

    if (x1 <= x0)
        x1 = x0 + 1;
    if (y1 <= y0)
        y1 = y0 + 1;
    kprt_draw_rect(page, x0, y0, x1, y1, color);
}

void
kprt_flush(kprt_page_t *page, double shift)
{
    for (int i = 0; i < page->num_items; i++) {
        const kprt_item_t *item = &page->items[i];

        if (item->is_line)
            kprt_draw_line(page, item, shift);
        else
            kprt_draw_glyph(page, &item->glyph, shift);
    }
    page->num_items = 0;
}

void
kprt_eject(kprt_t *prt)
{
    if (prt->page.dirty) {
        char suffix[32];
        char name[260];
        char path[1024 + 260];

        /* Pages can follow each other faster than the clock ticks. */
        snprintf(suffix, sizeof(suffix), "-%03u.png", prt->page_num++ % 1000);
        plat_tempfile(name, NULL, suffix);
        snprintf(path, sizeof(path), "%s%s", prt->pagepath, name);
        png_write_rgb(path, prt->page.pixels, (int16_t) prt->page.width, (int16_t) prt->page.height, (uint16_t) prt->page.width, prt->palcol);
    }
    memset(prt->page.pixels, 0x00, (size_t) prt->page.width * prt->page.height);
    prt->page.dirty = false;
}

/* ---- Commands ---- */

static uint32_t
kprt_cmd_id(const kprt_cmd_t *cmd)
{
    uint32_t id = 0;

    for (int i = 0; i < cmd->seq_len; i++)
        id = (id << 8) | (uint8_t) cmd->seq[i];
    return id;
}

static void
kprt_end_cmd(kprt_t *prt)
{
    prt->cmd        = NULL;
    prt->params_len = 0;
}

static void
kprt_run_cmd(kprt_t *prt)
{
    const uint32_t id  = kprt_cmd_id(prt->cmd);
    const int      len = prt->params_len;

    kprt_end_cmd(prt);
    prt->cb->exec(prt->priv, id, prt->params, len);
}

/* Run the command once it has all its parameters. */
static void
kprt_check_cmd(kprt_t *prt)
{
    const kprt_cmd_t *cmd = prt->cmd;

    while (prt->needed == 0) {
        if ((cmd->type == KPRT_CMD_COUNT) && !prt->counted) {
            int count = 0;

            for (int i = 0; i < cmd->len; i++) {
                const uint8_t digit = prt->params[i];

                if ((digit < '0') || (digit > '9')) {
                    kprt_log("Printer: bad count for command %08X\n", kprt_cmd_id(cmd));
                    kprt_end_cmd(prt);
                    return;
                }
                count = count * 10 + (digit - '0');
            }
            prt->counted = true;
            prt->needed  = count * cmd->elem;
            continue;
        }
        prt->needed = prt->cb->extra(prt->priv, kprt_cmd_id(cmd), prt->params, prt->params_len);
        if (prt->needed <= 0) {
            kprt_run_cmd(prt);
            return;
        }
    }
}

static void
kprt_param(kprt_t *prt, uint8_t ch)
{
    if ((prt->cmd->type == KPRT_CMD_TERM) && (ch == prt->cmd->term)) {
        kprt_run_cmd(prt);
        return;
    }

    if (prt->params_len == prt->params_size) {
        const int size = prt->params_size * 2;
        uint8_t  *more = realloc(prt->params, size);

        if (!more) {
            kprt_end_cmd(prt);
            return;
        }
        prt->params      = more;
        prt->params_size = size;
    }
    prt->params[prt->params_len++] = ch;

    if (prt->cmd->type != KPRT_CMD_TERM) {
        prt->needed--;
        kprt_check_cmd(prt);
    } else if (prt->params_len >= 4096) {
        kprt_log("Printer: command %08X has no end\n", kprt_cmd_id(prt->cmd));
        kprt_end_cmd(prt);
    }
}

static void
kprt_receive(kprt_t *prt, uint8_t ch)
{
    const kprt_cmd_t *best = NULL;
    uint8_t           rest[sizeof(prt->seq)];
    int               rest_len;

    if (prt->cmd) {
        kprt_param(prt, ch);
        return;
    }

    if (prt->deselected && (ch != 0x11))
        return;

    /* Collect bytes for as long as they can start a longer command. */
    prt->seq[prt->seq_len++] = ch;
    for (int i = 0; i < prt->cb->num_cmds; i++) {
        const kprt_cmd_t *cmd = &prt->cb->cmds[i];

        if (cmd->seq_len > prt->seq_len) {
            if (!memcmp(cmd->seq, prt->seq, prt->seq_len))
                return;
        } else if (!memcmp(cmd->seq, prt->seq, cmd->seq_len) && (!best || (cmd->seq_len > best->seq_len)))
            best = cmd;
    }

    if (best) {
        /* If a longer command was still possible, this one's parameters have
           begun already. */
        rest_len = prt->seq_len - best->seq_len;
        memcpy(rest, &prt->seq[best->seq_len], rest_len);
        prt->seq_len    = 0;
        prt->cmd        = best;
        prt->counted    = false;
        prt->params_len = 0;
        prt->needed     = best->len;
        if (best->type != KPRT_CMD_TERM)
            kprt_check_cmd(prt);
        for (int i = 0; i < rest_len; i++)
            kprt_receive(prt, rest[i]);
        return;
    }

    if ((prt->seq[0] == 0x1b) || (prt->seq[0] == 0x1c)) {
        kprt_log("Printer: unknown command %02X %02X\n", prt->seq[0], prt->seq[1]);
        prt->seq_len = 0;
        return;
    }

    if (prt->two_byte) {
        if (prt->seq_len < 2)
            return;
        prt->seq_len = 0;
        /* A control code ends half a character. */
        if (ch < 0x20)
            kprt_receive(prt, ch);
        else
            prt->cb->put_char(prt->priv, (prt->seq[0] << 8) | ch);
        return;
    }

    prt->seq_len = 0;
    prt->cb->put_char(prt->priv, ch);
}

/* ---- Parallel interface ---- */

static void
kprt_reset(kprt_t *prt)
{
    prt->page.num_items = 0;
    prt->seq_len    = 0;
    prt->two_byte   = false;
    prt->deselected = false;
    kprt_end_cmd(prt);
    prt->cb->reset(prt->priv);
}

static void
kprt_pulse_timer(void *priv)
{
    kprt_t *prt = priv;

    if (prt->ack) {
        prt->ack = false;
        lpt_irq(prt->lpt, 1);
    }
    timer_disable(&prt->pulse_timer);
}

/* Nothing received for a while: what is on the page is all there is. */
static void
kprt_timeout_timer(void *priv)
{
    kprt_t *prt = priv;

    timer_stop(&prt->timeout_timer);
    kprt_flush(&prt->page, 0.0);
    if (prt->page.dirty) {
        kprt_eject(prt);
        prt->cb->new_page(prt->priv);
    }
}

static void
kprt_write_data(uint8_t val, void *priv)
{
    kprt_t *prt = priv;

    prt->data = val;
}

static void
kprt_strobe(uint8_t old, uint8_t val, void *priv)
{
    kprt_t *prt = priv;

    /* Data is taken on the falling edge of the strobe bit. */
    if ((val & 0x01) || !(old & 0x01))
        return;

    kprt_receive(prt, prt->data);

    if (timer_is_on(&prt->timeout_timer)) {
        timer_stop(&prt->timeout_timer);
#ifdef USE_DYNAREC
        if (cpu_use_dynarec)
            update_tsc();
#endif
    }

    prt->ack = true;
    timer_set_delay_u64(&prt->pulse_timer, ISACONST);
    timer_on_auto(&prt->timeout_timer, 5000000.0);
}

static void
kprt_write_ctrl(uint8_t val, void *priv)
{
    kprt_t *prt = priv;

    if ((val & 0x04) && !(prt->ctrl & 0x04)) {
        prt->ack = false;
        timer_disable(&prt->pulse_timer);
        timer_stop(&prt->timeout_timer);
        kprt_flush(&prt->page, 0.0);
        kprt_eject(prt);
        kprt_reset(prt);
    }

    kprt_strobe(prt->ctrl, val, prt);
    prt->ctrl = val;
}

static uint8_t
kprt_read_ctrl(void *priv)
{
    const kprt_t *prt = priv;

    return 0xc0 | prt->ctrl;
}

static uint8_t
kprt_read_status(void *priv)
{
    const kprt_t *prt = priv;

    return prt->ack ? 0x9f : 0xdf;
}

/* ---- Setup ---- */

static bool
kprt_load_font(kprt_page_t *page, int face, const char *path)
{
    if (!path[0] || FT_New_Face(ft_lib, path, 0, &page->face[face])) {
        page->face[face] = NULL;
        return false;
    }
    if (!FT_IS_SCALABLE(page->face[face]) || FT_Select_Charmap(page->face[face], FT_ENCODING_UNICODE) ||
        !FT_Get_Char_Index(page->face[face], 0x6f22)) {
        pclog("Printer: %s has no scalable kanji, not used\n", path);
        FT_Done_Face(page->face[face]);
        page->face[face] = NULL;
        return false;
    }
    return true;
}

static void
kprt_find_font(kprt_page_t *page, int face)
{
    static const char *const names[KPRT_FACES] = { "mincho", "gothic" };
    static const char *const extensions[]      = { "ttf", "ttc", "otf" };
    const char              *configured        = device_get_config_string(names[face]);
    char                     path[1024];
    char                     fn[64];

    if (configured && kprt_load_font(page, face, configured))
        return;

    for (size_t i = 0; i < (sizeof(extensions) / sizeof(extensions[0])); i++) {
        snprintf(fn, sizeof(fn), "roms/printer/fonts/%s.%s", names[face], extensions[i]);
        if (rom_present(fn)) {
            rom_get_full_path(path, sizeof(path), fn);
            if (kprt_load_font(page, face, path))
                return;
        }
    }

#ifdef _WIN32
    static const char *const system_fonts[KPRT_FACES][3] = {
        { "msmincho.ttc", "yumin.ttf",   "BIZ-UDMinchoM.ttc" },
        { "msgothic.ttc", "YuGothR.ttc", "meiryo.ttc"        }
    };
    const char *windir = getenv("WINDIR");

    for (int i = 0; windir && (i < 3); i++) {
        snprintf(path, sizeof(path), "%s/Fonts/%s", windir, system_fonts[face][i]);
        if (kprt_load_font(page, face, path))
            return;
    }
#endif
}

void
kprt_page_init(kprt_page_t *page)
{
    for (int face = 0; face < KPRT_FACES; face++)
        kprt_find_font(page, face);
    page->font_rom = pc9801_video_load_font_rom();
    if (!page->face[KPRT_MINCHO] && !page->face[KPRT_GOTHIC])
        pclog("Printer: no Japanese font found, %s\n",
              page->font_rom ? "using the PC-98 font ROMs" : "characters will not print");
}

void
kprt_page_close(kprt_page_t *page)
{
    for (int face = 0; face < KPRT_FACES; face++) {
        if (page->face[face])
            FT_Done_Face(page->face[face]);
    }
    free(page->font_rom);
    free(page->items);
}

static void
kprt_init_palette(kprt_t *prt)
{
    for (int i = 0; i < 256; i++) {
        const int     ink   = i >> 5;
        const uint8_t light = 255 - ((i & 0x1f) * 255) / 31;

        /* Each ink bit takes away one colour of light. */
        prt->palcol[i].g = (ink & 1) ? light : 255;
        prt->palcol[i].r = (ink & 2) ? light : 255;
        prt->palcol[i].b = (ink & 4) ? light : 255;
    }
}

bool
kprt_init(kprt_t *prt, const kprt_callbacks_t *cb, void *priv)
{
    static const struct {
        double width;
        double height;
    } papers[] = {
        { A4_PAGE_WIDTH,  A4_PAGE_HEIGHT },
        { A4_PAGE_HEIGHT, A4_PAGE_WIDTH  },
        { B4_PAGE_WIDTH,  B4_PAGE_HEIGHT },
        { B4_PAGE_HEIGHT, B4_PAGE_WIDTH  },
        { 10.0,           11.0           },
        { 15.0,           11.0           }
    };
    int paper = device_get_config_int("paper_size");

    if (!path_join(prt->pagepath, sizeof(prt->pagepath), usr_path, "printer/"))
        return false;

    if (!ft_lib && FT_Init_FreeType(&ft_lib)) {
        pclog("Printer: FT_Init_FreeType failed\n");
        ft_lib = NULL;
        return false;
    }

    if ((paper < 0) || (paper >= (int) (sizeof(papers) / sizeof(papers[0]))))
        paper = 0;

    prt->cb          = cb;
    prt->priv        = priv;
    prt->ctrl        = 0x04;
    prt->page_width  = papers[paper].width;
    prt->page_height = papers[paper].height;
    prt->page.width  = (int) (prt->page_width * KPRT_DPI);
    prt->page.height = (int) (prt->page_height * KPRT_DPI);
    prt->page.pixels = calloc((size_t) prt->page.width * prt->page.height, 1);
    prt->params_size = 256;
    prt->params      = malloc(prt->params_size);
    kprt_init_palette(prt);

    kprt_page_init(&prt->page);

    if (!plat_dir_check(prt->pagepath))
        plat_dir_create(prt->pagepath);

    timer_add(&prt->pulse_timer, kprt_pulse_timer, prt, 0);
    timer_add(&prt->timeout_timer, kprt_timeout_timer, prt, 0);

    kprt_reset(prt);
    prt->lpt = lpt_attach(kprt_write_data, kprt_write_ctrl, kprt_strobe, kprt_read_status, kprt_read_ctrl, NULL, NULL, prt);
    return true;
}

void
kprt_close(kprt_t *prt)
{
    timer_disable(&prt->pulse_timer);
    timer_disable(&prt->timeout_timer);

    kprt_flush(&prt->page, 0.0);
    kprt_eject(prt);

    kprt_page_close(&prt->page);
    free(prt->params);
    free(prt->page.pixels);
}
