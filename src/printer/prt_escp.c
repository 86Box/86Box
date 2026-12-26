/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of a generic ESC/P 2 dot-matrix printer.
 *
 * Authors: Lili Kurek, <lili@lili.lgbt>
 *
 *          Based on code by Frederic Weymann (originally for DOSBox.)
 *
 *          Copyright 2025-2026 Lili Kurek.
 *
 *          The Japanese commands, which start with FS, and the way kanji are
 *          placed are based on the ESC/P emulation of Neko Project 21/W
 *          rev. 108 (win9x/commng/print/pmescp.cpp):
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

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdint.h>
#include <math.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/timer.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/pit.h>
#include <86box/path.h>
#include <86box/plat.h>
#include <86box/ui.h>
#include <86box/lpt.h>
#include <86box/video.h>
#include <86box/png_struct.h>
#include <86box/printer.h>
#include <86box/prt_devs.h>
#include <86box/prt_papersizes.h>
#include <86box/prt_kanji.h>

enum {
    LANG_EX1000 = 0, // last printer with ESC i and j
    LANG_9PIN,
    LANG_ESCP, // also known as 24/48-pin
    LANG_ESCP2,
    LANG_ESCP_JAPAN // ESC/P 2 with kanji
};

enum {
    QUALITY_DRAFT = 0,
    QUALITY_LQ
};

enum {
    PAPER_LETTER = 0,
    PAPER_A4,
    PAPER_LEGAL_SIDE,
    PAPER_B4_SIDE
};

enum {
    RASTER_RLE_COUNTER = 0,
    RASTER_RLE_LITERAL,
    RASTER_RLE_REPEAT
};

/* Default page values (for now.) */
#define COLOR_BLACK  7 << 5
#define PAGE_CPI     10.0 /* standard 10 cpi */
#define PAGE_LPI     6.0  /* standard 6 lpi */
#define LEFT_EDGE    (1.0 / 36.0) /* first printable column (inch) */

/* FreeType library handles - global so they can be shared. */
FT_Library ft_lib = NULL;

/* The fonts. */
enum {
    FONT_DEFAULT   = 0,
    FONT_ROMAN,
    FONT_SANSSERIF,
    FONT_COURIER,
    FONT_SCRIPT,
    FONT_OCRA,
    FONT_OCRB
};

/* Font styles. */
#define STYLE_PROP               0x0002
#define STYLE_CONDENSED          0x0004
#define STYLE_BOLD               0x0008
#define STYLE_DOUBLESTRIKE       0x0010
#define STYLE_DOUBLEWIDTH        0x0020
#define STYLE_ITALICS            0x0040
#define STYLE_UNDERLINE          0x0080
#define STYLE_SUPERSCRIPT        0x0100
#define STYLE_SUBSCRIPT          0x0200
#define STYLE_STRIKETHROUGH      0x0400
#define STYLE_OVERSCORE          0x0800
#define STYLE_DOUBLEWIDTHONELINE 0x1000
#define STYLE_DOUBLEHEIGHT       0x2000

/* Underlining styles. */
#define SCORE_NONE         0x00
#define SCORE_SINGLE       0x01
#define SCORE_DOUBLE       0x02
#define SCORE_SINGLEBROKEN 0x05
#define SCORE_DOUBLEBROKEN 0x06

/* Typefaces. */
enum {
    TYPEFACE_ROMAN = 0,
    TYPEFACE_SANSSERIF,
    TYPEFACE_COURIER,
    TYPEFACE_PRESTIGE,
    TYPEFACE_SCRIPT,
    TYPEFACE_OCRB,
    TYPEFACE_OCRA,
    TYPEFACE_ORATOR,
    TYPEFACE_ORATORS,
    TYPEFACE_SCRIPTC,
    TYPEFACE_ROMANT,
    TYPEFACE_SANSSERIFH,
    TYPEFACE_SVBUSABA = 30,
    TYPEFACE_SVJITTRA
};

/* Some helper macros. */
#define PARAM16(x) (dev->esc_parms[x + 1] * 256 + dev->esc_parms[x])
#define PIXX       ((unsigned) round(dev->curr_x * dev->dpi))
#define PIXY       ((unsigned) round(dev->curr_y * dev->dpi))

typedef struct psurface_t {
    int8_t dirty; /* has the page been printed on? */
    char   pad;

    uint16_t w; /* size and pitch //INFO */
    uint16_t h;
    uint16_t pitch;

    uint8_t *pixels; /* grayscale pixel data */
} psurface_t;

typedef struct escp_t {
    const char *name;

    void *lpt;

    pc_timer_t pulse_timer;
    pc_timer_t timeout_timer;

    int lang;
    int paper_size;

    char    page_fn[260];
    uint8_t color;

    bool dc1_selected;

    /* page data (TODO: make configurable) */
    double   page_width; /* all in inches */
    double   page_height;
    double   left_margin;
    double   top_margin;
    double   right_margin;
    double   bottom_margin;
    uint16_t dpi;
    double   cpi; /* defined chars per inch */
    double   lpi; /* defined lines per inch */

    /* font data */
    double actual_cpi;  /* actual cpi as with current font */
    double linespacing; /* in inch */
    double hmi;         /* hor. motion index (inch); overrides CPI */

    /* tabstops */
    double  horizontal_tabs[32];
    uint8_t num_horizontal_tabs;
    double  vertical_tabs[16];
    int8_t  num_vertical_tabs;

    /* bit graphics data */
    uint16_t bg_h_density; /* in dpi */
    uint16_t bg_v_density; /* in dpi */
    int8_t   bg_adjacent;  /* print adjacent pixels */
    uint8_t  bg_bytes_per_column;
    uint16_t bg_remaining_bytes; /* #bytes left before img is complete */
    uint8_t  bg_column[6];       /* #bytes of the current and last col */
    uint8_t  bg_previous[6];     // for non-adjacent pixels in graphics mode
    uint8_t  bg_bytes_read;      /* #bytes read so far for current col */

    /* raster graphics data (ESC .) */
    bool     rg_active;
    uint8_t  rg_compression;
    uint8_t  rg_rle_state;
    uint16_t rg_h_density;
    uint16_t rg_v_density;
    uint16_t rg_width;
    uint16_t rg_bytes_per_row;
    uint16_t rg_rle_remaining;
    uint32_t rg_bytes_read;
    uint32_t rg_bytes_total;
    double   rg_origin_x;
    double   rg_origin_y;

    /* handshake data */
    uint8_t data;
    bool ack;
    bool select;
    bool busy;
    bool int_pending;
    bool error;
    bool autofeed;

    /* ESC command data */
    bool     esc_seen; /* set if an ESC char was seen */
    bool     fss_seen;
    uint16_t esc_pending; /* in which ESC command are we */
    uint8_t  esc_parms_req;
    uint8_t  esc_parms_curr;
    uint8_t  esc_parms[20]; /* 20 should be enough for everybody */

    /* internal page data */
    char        fontpath[1024];
    char        pagepath[sizeof(usr_path) + sizeof("printer/")];
    psurface_t *page;
    double      curr_x; /* print head position (x, inch) */
    double      curr_y; /* print head position (y, inch) */
    uint16_t    current_font;
    FT_Face     fontface;
    int8_t      lq_typeface;
    uint16_t    font_style;
    uint8_t     print_quality;
    uint8_t     font_score;
    double      extra_intra_space; /* extra spacing between chars (inch) */

    /* other internal data */
    uint16_t char_tables[4];  /* the character tables for ESC t */
    uint8_t  curr_char_table; /* the active char table index */
    uint16_t curr_cpmap[256]; /* current ASCII->Unicode map table */

    int8_t multipoint_mode; /* multipoint mode, ESC X */
    double multipoint_size; /* size of font, in points */
    double multipoint_cpi;  /* chars per inch in multipoint mode */

    uint8_t density_k; /* density modes for ESC K/L/Y/Z */
    uint8_t density_l;
    uint8_t density_y;
    uint8_t density_z;

    int8_t print_upper_control;    /* ESC 6, ESC 7 */
    int8_t print_everything_count; /* for ESC ( ^ */

    double defined_unit; /* internal unit for some ESC/P
                          * commands. -1 = use default */

    uint8_t msb; /* MSB mode, -1 = off */
    uint8_t ctrl;

    PALETTE palcol;

    bool auto_lf;

    uint8_t  default_quality;
    uint8_t  draft_font;
    uint16_t skip_bytes; /* data left of a command that is not supported */
    uint16_t user_chars; /* characters left of ESC & */

    /* Japanese printers only */
    kprt_page_t kanji;          /* has the pixels of page */
    bool        kanji_mode;     /* characters are two bytes */
    bool        kanji_half;     /* and half as wide */
    bool        kanji_turned;   /* for vertical writing */
    uint8_t     kanji_first;    /* 1st byte of a character */
    double      kanji_space[2]; /* left and right of kanji, */
    double      half_space[2];  /* and of half-width ones */
    double      baseline;       /* how far tall characters move this line's */
} escp_t;

/* The registered character tables of ESC ( t. The first match is used, and an
   entry with d3 = 0 also stands for the variants that are not listed. */
static const struct {
    uint8_t  d2;
    uint8_t  d3;
    uint16_t codepage;
} char_table_ids[] = {
  // clang-format off
    { 0,  0,  0   }, /* italics */
    { 1,  16, 737 }, /* PC437 Greek, four symbols differ */
    { 1,  0,  437 },
    { 2,  0,  932 },
    { 3,  0,  850 },
    { 4,  0,  851 },
    { 5,  0,  853 },
    { 6,  0,  855 },
    { 7,  0,  860 },
    { 8,  0,  863 },
    { 9,  0,  865 },
    { 10, 0,  852 },
    { 11, 0,  857 },
    { 12, 0,  862 },
    { 13, 0,  864 },
    { 14, 0,  866 },
    { 24, 0,  861 }
  // clang-format on
};

/* "patches" to the codepage for the international charsets
 * these bytes patch the following 12 positions of the char table, in order:
 * 0x23  0x24  0x40  0x5b  0x5c  0x5d  0x5e  0x60  0x7b  0x7c  0x7d  0x7e
 */
static const uint16_t intCharSets[15][12] = {
    { 0x0023, 0x0024, 0x0040, 0x005b, 0x005c, 0x005d, /* 0 USA */
      0x005e, 0x0060, 0x007b, 0x007c, 0x007d, 0x007e},

    { 0x0023, 0x0024, 0x00e0, 0x00ba, 0x00e7, 0x00a7, /* 1 France */
      0x005e, 0x0060, 0x00e9, 0x00f9, 0x00e8, 0x00a8},

    { 0x0023, 0x0024, 0x00a7, 0x00c4, 0x00d6, 0x00dc, /* 2 Germany */
      0x005e, 0x0060, 0x00e4, 0x00f6, 0x00fc, 0x00df},

    { 0x00a3, 0x0024, 0x0040, 0x005b, 0x005c, 0x005d, /* 3 UK */
      0x005e, 0x0060, 0x007b, 0x007c, 0x007d, 0x007e},

    { 0x0023, 0x0024, 0x0040, 0x00c6, 0x00d8, 0x00c5, /* 4 Denmark I */
      0x005e, 0x0060, 0x00e6, 0x00f8, 0x00e5, 0x007e},

    { 0x0023, 0x00a4, 0x00c9, 0x00c4, 0x00d6, 0x00c5, /* 5 Sweden */
      0x00dc, 0x00e9, 0x00e4, 0x00f6, 0x00e5, 0x00fc},

    { 0x0023, 0x0024, 0x0040, 0x00ba, 0x005c, 0x00e9, /* 6 Italy */
      0x005e, 0x00f9, 0x00e0, 0x00f2, 0x00e8, 0x00ec},

    { 0x20a7, 0x0024, 0x0040, 0x00a1, 0x00d1, 0x00bf, /* 7 Spain I */
      0x005e, 0x0060, 0x00a8, 0x00f1, 0x007d, 0x007e},

    { 0x0023, 0x0024, 0x0040, 0x005b, 0x00a5, 0x005d, /* 8 Japan (Eng) */
      0x005e, 0x0060, 0x007b, 0x007c, 0x007d, 0x007e},

    { 0x0023, 0x00a4, 0x00c9, 0x00c6, 0x00d8, 0x00c5, /* 9 Norway */
      0x00dc, 0x00e9, 0x00e6, 0x00f8, 0x00e5, 0x00fc},

    { 0x0023, 0x0024, 0x00c9, 0x00c6, 0x00d8, 0x00c5, /* 10 Denmark II */
      0x00dc, 0x00e9, 0x00e6, 0x00f8, 0x00e5, 0x00fc},

    { 0x0023, 0x0024, 0x00e1, 0x00a1, 0x00d1, 0x00bf, /* 11 Spain II */
      0x00e9, 0x0060, 0x00ed, 0x00f1, 0x00f3, 0x00fa},

    { 0x0023, 0x0024, 0x00e1, 0x00a1, 0x00d1, 0x00bf, /* 12 Lat America */
      0x00e9, 0x00fc, 0x00ed, 0x00f1, 0x00f3, 0x00fa},

    { 0x0023, 0x0024, 0x0040, 0x005b, 0x20a9, 0x005d, /* 13 Korea */
      0x005e, 0x0060, 0x007b, 0x007c, 0x007d, 0x007e},

    { 0x0023, 0x0024, 0x00a7, 0x00ba, 0x2019, 0x201d, /* 64 Legal */
      0x00b6, 0x0060, 0x00a9, 0x00ae, 0x2020, 0x2122}
};

#ifdef ENABLE_ESCP_LOG
static void
escp_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    pclog_ex(fmt, ap);
    va_end(ap);
}
#else
#    define escp_log(fmt, ...)
#endif

/* Dump the current page into a formatted file. */
static void
dump_page(escp_t *dev)
{
    char path[sizeof(dev->pagepath) + sizeof(dev->page_fn)];

    if (!path_join(path, sizeof(path), dev->pagepath, dev->page_fn))
        return;
    png_write_rgb(path, dev->page->pixels, dev->page->w, dev->page->h, dev->page->pitch, dev->palcol);
}

/* Japanese characters wait until their line is complete, as taller ones move
   its baseline down. */
static void
flush_line(escp_t *dev)
{
    kprt_flush(&dev->kanji, dev->baseline);
    if (dev->kanji.dirty)
        dev->page->dirty = 1;
    dev->kanji.dirty = false;
    dev->baseline    = 0.0;
}

static void
new_page(escp_t *dev, int8_t save, int8_t resetx)
{
    flush_line(dev);

    /* Dump the current page if needed. */
    if (save && dev->page)
        dump_page(dev);
    if (resetx)
        dev->curr_x = dev->left_margin;

    /* Clear page. */
    dev->curr_y = dev->top_margin;
    if (dev->page) {
        dev->page->dirty = 0;
        memset(dev->page->pixels, 0x00, (size_t) dev->page->pitch * dev->page->h);
    }

    /* Make the page's file name. */
    plat_tempfile(dev->page_fn, NULL, ".png");
}

static void
line_feed(escp_t *dev)
{
    const double shift = dev->baseline;

    flush_line(dev);
    dev->curr_x = dev->left_margin;
    dev->curr_y += dev->linespacing + shift;
    if ((dev->curr_y + 0.0001) > dev->bottom_margin)
        new_page(dev, 1, 0);
}

static void
pulse_timer(void *priv)
{
    escp_t *dev = (escp_t *) priv;

    if (dev->ack) {
        dev->ack = false;
        lpt_irq(dev->lpt, 1);
    }

    timer_disable(&dev->pulse_timer);
}

static void
timeout_timer(void *priv)
{
    escp_t *dev = (escp_t *) priv;

    flush_line(dev);
    if (dev->page->dirty)
        new_page(dev, 1, 1);

    timer_stop(&dev->timeout_timer);
}

static void
fill_palette(uint8_t redmax, uint8_t greenmax, uint8_t bluemax, uint8_t colorID, escp_t *dev)
{
    const uint8_t colormask = colorID <<= 5;

    const double red   = (double) redmax / (double) 30.9;
    const double green = (double) greenmax / (double) 30.9;
    const double blue  = (double) bluemax / (double) 30.9;

    for (uint8_t i = 0; i < 32; i++) {
        dev->palcol[i + colormask].r = 255 - (uint8_t) floor(red * (double) i);
        dev->palcol[i + colormask].g = 255 - (uint8_t) floor(green * (double) i);
        dev->palcol[i + colormask].b = 255 - (uint8_t) floor(blue * (double) i);
    }
}

static void
update_font(escp_t *dev)
{
    char        path[1024];
    const char *fn;
    FT_Matrix   matrix;
    double      hpoints = 10.5;
    double      vpoints = 10.5;

    /* We need the FreeType library. */
    if (!ft_lib)
        return;

    /* Release current font if we have one. */
    if (dev->fontface)
        FT_Done_Face(dev->fontface);

    if (dev->print_quality == QUALITY_DRAFT) {
        if (dev->draft_font == 1)
            fn = (dev->font_style & STYLE_ITALICS) ? FONT_FILE_DOTMATRIX_MONO_ITALIC : FONT_FILE_DOTMATRIX_MONO;
        else
            fn = (dev->font_style & STYLE_ITALICS) ? FONT_FILE_DOTMATRIX_ITALIC : FONT_FILE_DOTMATRIX;
    } else
        switch (dev->lq_typeface) {
            case TYPEFACE_ROMAN:
                fn = (dev->font_style & STYLE_PROP) ? FONT_FILE_ROMAN : FONT_FILE_COURIER;
                break;
            case TYPEFACE_SANSSERIF:
                fn = FONT_FILE_SANSSERIF;
                break;
            case TYPEFACE_COURIER:
                fn = FONT_FILE_COURIER;
                break;
            case TYPEFACE_SCRIPT:
                fn = FONT_FILE_SCRIPT;
                break;
            case TYPEFACE_OCRA:
                fn = FONT_FILE_OCRA;
                break;
            case TYPEFACE_OCRB:
                fn = FONT_FILE_OCRB;
                break;
            default:
                fn = FONT_FILE_ROMAN;
        }

    /* Create a full pathname for the ROM file. */
    if (!path_join(path, sizeof(path), dev->fontpath, fn)) {
        dev->fontface = NULL;
        return;
    }

    escp_log("Temp file=%s\n", path);

    /* Load the new font. The Japanese ones are in the kanji page. */
    if (dev->lang == LANG_ESCP_JAPAN)
        dev->fontface = NULL;
    else if (FT_New_Face(ft_lib, path, 0, &dev->fontface)) {
        escp_log("ESC/P: unable to load font '%s'\n", path);
        dev->fontface = NULL;
    }

    if (!dev->multipoint_mode) {
        dev->actual_cpi = dev->cpi;

        if (!(dev->font_style & STYLE_CONDENSED)) {
            hpoints *= 10.0 / dev->cpi;
            vpoints *= 10.0 / dev->cpi;
        }

        if (!(dev->font_style & STYLE_PROP)) {
            if ((dev->cpi == 10.0) && (dev->font_style & STYLE_CONDENSED)) {
                dev->actual_cpi = 17.14;
                hpoints *= 10.0 / 17.14;
            }

            if ((dev->cpi == 12) && (dev->font_style & STYLE_CONDENSED)) {
                dev->actual_cpi = 20.0;
                hpoints *= 10.0 / 20.0;
                vpoints *= 10.0 / 12.0;
            }
        } else if (dev->font_style & STYLE_CONDENSED)
            hpoints /= 2.0;

        if ((dev->font_style & STYLE_DOUBLEWIDTH) || (dev->font_style & STYLE_DOUBLEWIDTHONELINE)) {
            dev->actual_cpi /= 2.0;
            hpoints *= 2.0;
        }

        if (dev->font_style & STYLE_DOUBLEHEIGHT)
            vpoints *= 2.0;
    } else {
        /* Multipoint mode. */
        dev->actual_cpi = dev->multipoint_cpi;
        hpoints = vpoints = dev->multipoint_size;
    }

    if ((dev->font_style & STYLE_SUPERSCRIPT) || (dev->font_style & STYLE_SUBSCRIPT)) {
        hpoints *= 2.0 / 3.0;
        vpoints *= 2.0 / 3.0;
        dev->actual_cpi /= 2.0 / 3.0;
    }

    if (!dev->fontface)
        return;

    FT_Set_Char_Size(dev->fontface,
                     (uint16_t) (hpoints * 64), (uint16_t) (vpoints * 64),
                     dev->dpi, dev->dpi);

    if ((dev->print_quality != QUALITY_DRAFT) && ((dev->font_style & STYLE_ITALICS) || (dev->char_tables[dev->curr_char_table] == 0))) {
        /* Italics transformation. */
        matrix.xx = 0x10000L;
        matrix.xy = (FT_Fixed) (0.20 * 0x10000L);
        matrix.yx = 0;
        matrix.yy = 0x10000L;
        FT_Set_Transform(dev->fontface, &matrix, 0);
    }
}

/* The width of a column in the current pitch, for margins and tabs. In
   proportional mode it is that of 10 cpi. */
static double
column_width(const escp_t *dev)
{
    if (dev->font_style & STYLE_PROP)
        return 1.0 / PAGE_CPI;

    return ((dev->hmi > 0.0) ? dev->hmi : (1.0 / dev->actual_cpi)) + dev->extra_intra_space;
}

/* Select a ASCII->Unicode mapping by CP number */
static void
init_codepage(escp_t *dev, uint16_t num)
{
    /* Get the codepage map for this number. */
    select_codepage(num, dev->curr_cpmap);
}

/* Assign a registered character table to one of the four for ESC t */
static void
assign_char_table(escp_t *dev, uint8_t d1, uint8_t d2, uint8_t d3)
{
    if ((d1 >= '0') && (d1 <= '3'))
        d1 -= '0';
    if (d1 >= 4)
        return;

    for (uint8_t i = 0; i < (sizeof(char_table_ids) / sizeof(char_table_ids[0])); i++) {
        if ((char_table_ids[i].d2 == d2) && ((char_table_ids[i].d3 == d3) || (char_table_ids[i].d3 == 0))) {
            dev->char_tables[d1] = char_table_ids[i].codepage;
            if (d1 == dev->curr_char_table) {
                init_codepage(dev, dev->char_tables[d1]);
                update_font(dev);
            }
            return;
        }
    }
}

/* Everything but the paper. */
static void
reset_settings(escp_t *dev)
{
    dev->top_margin           = 1.0 / 36.0;
    dev->left_margin          = LEFT_EDGE;
    dev->right_margin         = dev->page_width;
    switch (dev->paper_size) {
        case PAPER_A4:
            dev->page_height = A4_PAGE_HEIGHT;
            break;
        case PAPER_LEGAL_SIDE:
            dev->page_height = LEGAL_PAGE_WIDTH;
            break;
        case PAPER_B4_SIDE:
            dev->page_height = B4_PAGE_WIDTH;
            break;
        case PAPER_LETTER:
        default:
            dev->page_height = LETTER_PAGE_HEIGHT;
    }
    dev->bottom_margin = dev->page_height - 1.0 / 36.0;
    /* TODO: these should be configurable. */
    dev->color  = COLOR_BLACK;
    dev->dc1_selected         = true;
    dev->curr_x = dev->curr_y = 0.0;
    dev->esc_seen             = false;
    dev->fss_seen             = false;
    dev->esc_pending          = 0;
    dev->esc_parms_req = dev->esc_parms_curr = 0;
    dev->lpi                  = PAGE_LPI;
    dev->linespacing          = 1.0 / dev->lpi;
    dev->cpi                  = PAGE_CPI;
    dev->curr_char_table      = 1;
    dev->font_style           = 0;
    dev->print_quality        = dev->default_quality;
    dev->extra_intra_space    = 0.0;
    dev->print_upper_control  = 1;
    dev->bg_remaining_bytes   = 0;
    dev->rg_active            = false;
    dev->density_k            = 0;
    dev->density_l            = 1;
    dev->density_y            = 2;
    dev->density_z            = 3;
    dev->char_tables[0]       = 0;                             /* italics */
    dev->char_tables[1] = dev->char_tables[2] = dev->char_tables[3] = 437; /* all other tables use CP437 */
    dev->defined_unit                                               = -1.0;
    dev->multipoint_mode                                            = 0;
    dev->multipoint_size                                            = 0.0;
    dev->multipoint_cpi                                             = 0.0;
    dev->hmi                                                        = -1;
    dev->msb                                                        = 255;
    dev->print_everything_count                                     = 0;
    dev->lq_typeface                                                = (dev->lang == LANG_ESCP_JAPAN) ? TYPEFACE_ROMAN : TYPEFACE_COURIER;
    dev->skip_bytes                                                 = 0;
    dev->user_chars                                                 = 0;
    dev->kanji_mode                                                 = false;
    dev->kanji_half                                                 = false;
    dev->kanji_turned                                               = false;
    dev->kanji_first                                                = 0;
    dev->kanji_space[0]                                             = 0.0;
    dev->kanji_space[1]                                             = 3.0 / 180.0;
    dev->half_space[0]                                              = 0.0;
    dev->half_space[1]                                              = 2.0 / 180.0;

    init_codepage(dev, dev->char_tables[dev->curr_char_table]);

    update_font(dev);

    for (uint8_t i = 0; i < 32; i++)
        dev->horizontal_tabs[i] = i * 8.0 * (1.0 / dev->cpi);
    dev->num_horizontal_tabs = 32;
    dev->num_vertical_tabs   = -1;
}

static void
reset_printer(escp_t *dev)
{
    reset_settings(dev);

    dev->kanji.num_items = 0;
    new_page(dev, 0, 1);

    if (dev->page)
        dev->page->dirty = 0;

    escp_log("ESC/P: width=%.1fin,height=%.1fin dpi=%i cpi=%i lpi=%i\n",
             dev->page_width, dev->page_height, (int) dev->dpi,
             (int) dev->cpi, (int) dev->lpi);
}

static void
reset_printer_hard(escp_t *dev)
{
    dev->ack = false;
    timer_disable(&dev->pulse_timer);
    timer_stop(&dev->timeout_timer);
    reset_printer(dev);
}

static void
setup_bit_image(escp_t *dev, uint8_t density, uint16_t num_columns)
{
    escp_log("Density=%d\n", density);
    switch (density) {
        case 0:
            dev->bg_h_density        = 60;
            dev->bg_v_density        = dev->lang >= LANG_ESCP ? 60 : 72;
            dev->bg_adjacent         = 1;
            dev->bg_bytes_per_column = 1;
            break;

        case 1:
            dev->bg_h_density        = 120;
            dev->bg_v_density        = dev->lang >= LANG_ESCP ? 60 : 72;
            dev->bg_adjacent         = 1;
            dev->bg_bytes_per_column = 1;
            break;

        case 2:
            dev->bg_h_density        = 120;
            dev->bg_v_density        = dev->lang >= LANG_ESCP ? 60 : 72;
            dev->bg_adjacent         = 0;
            dev->bg_bytes_per_column = 1;
            break;

        case 3:
            dev->bg_h_density        = 240;
            dev->bg_v_density        = dev->lang >= LANG_ESCP ? 60 : 72;
            dev->bg_adjacent         = 0;
            dev->bg_bytes_per_column = 1;
            break;

        case 4:
            dev->bg_h_density        = 80;
            dev->bg_v_density        = dev->lang >= LANG_ESCP ? 60 : 72;
            dev->bg_adjacent         = 1;
            dev->bg_bytes_per_column = 1;
            break;

        case 5:
            if (dev->lang >= LANG_ESCP)
                break;
            dev->bg_h_density        = 72;
            dev->bg_v_density        = 72;
            dev->bg_adjacent         = 1;
            dev->bg_bytes_per_column = 1;
            break;

        case 6:
            dev->bg_h_density        = 90;
            dev->bg_v_density        = dev->lang >= LANG_ESCP ? 60 : 72;
            dev->bg_adjacent         = 1;
            dev->bg_bytes_per_column = 1;
            break;

        case 7:
            if (dev->lang >= LANG_ESCP)
                break;
            dev->bg_h_density        = 144;
            dev->bg_v_density        = 72;
            dev->bg_adjacent         = 1;
            dev->bg_bytes_per_column = 1;
            break;

        case 32:
            if (dev->lang < LANG_ESCP)
                break;
            dev->bg_h_density        = 60;
            dev->bg_v_density        = 180;
            dev->bg_adjacent         = 1;
            dev->bg_bytes_per_column = 3;
            break;

        case 33:
            if (dev->lang < LANG_ESCP)
                break;
            dev->bg_h_density        = 120;
            dev->bg_v_density        = 180;
            dev->bg_adjacent         = 1;
            dev->bg_bytes_per_column = 3;
            break;

        case 38:
            if (dev->lang < LANG_ESCP)
                break;
            dev->bg_h_density        = 90;
            dev->bg_v_density        = 180;
            dev->bg_adjacent         = 1;
            dev->bg_bytes_per_column = 3;
            break;

        case 39:
            if (dev->lang < LANG_ESCP)
                break;
            dev->bg_h_density        = 180;
            dev->bg_v_density        = 180;
            dev->bg_adjacent         = 1;
            dev->bg_bytes_per_column = 3;
            break;

        case 40:
            if (dev->lang < LANG_ESCP)
                break;
            dev->bg_h_density        = 360;
            dev->bg_v_density        = 180;
            dev->bg_adjacent         = 0;
            dev->bg_bytes_per_column = 3;
            break;

        case 71:
            if (dev->lang < LANG_ESCP)
                break;
            dev->bg_h_density        = 180;
            dev->bg_v_density        = 360;
            dev->bg_adjacent         = 1;
            dev->bg_bytes_per_column = 6;
            break;

        case 72:
            if (dev->lang < LANG_ESCP)
                break;
            dev->bg_h_density        = 360;
            dev->bg_v_density        = 360;
            dev->bg_adjacent         = 0;
            dev->bg_bytes_per_column = 6;
            break;

        case 73:
            if (dev->lang < LANG_ESCP2)
                break;
            dev->bg_h_density        = 360;
            dev->bg_v_density        = 360;
            dev->bg_adjacent         = 1;
            dev->bg_bytes_per_column = 6;
            break;

        case 254:
            if (dev->lang >= LANG_ESCP)
                break;
            dev->bg_h_density        = 120;
            dev->bg_v_density        = 72;
            dev->bg_adjacent         = 1;
            dev->bg_bytes_per_column = 2;
            break;

        case 255:
            if (dev->lang >= LANG_ESCP)
                break;
            dev->bg_h_density        = 60;
            dev->bg_v_density        = 72;
            dev->bg_adjacent         = 1;
            dev->bg_bytes_per_column = 2;
            break;

        default:
            escp_log("ESC/P: Unsupported bit image density %d.\n", density);
            break;
    }
    for (uint8_t i = 0; i < dev->bg_bytes_per_column; ++i)
        dev->bg_previous[i] = 0;

    dev->bg_remaining_bytes = num_columns * dev->bg_bytes_per_column;
    dev->bg_bytes_read      = 0;
}

static void
setup_raster_graphics(escp_t *dev)
{
    const uint8_t  compression = dev->esc_parms[0];
    const uint8_t  v           = dev->esc_parms[1];
    const uint8_t  h           = dev->esc_parms[2];
    const uint8_t  rows        = dev->esc_parms[3];
    const uint16_t width       = PARAM16(4);

    dev->rg_active = false;

    if ((compression > 1) ||
        ((v != 5) && (v != 10) && (v != 20)) ||
        ((h != 5) && (h != 10) && (h != 20)) ||
        ((rows != 1) && (rows != 8) && (rows != 24)) ||
        (width == 0)) {
        escp_log("ESC/P: Invalid raster graphics parameters: c=%u v=%u h=%u m=%u n=%u.\n",
                 compression, v, h, rows, width);
        return;
    }

    dev->rg_compression   = compression;
    dev->rg_h_density     = 3600 / h;
    dev->rg_v_density     = 3600 / v;
    dev->rg_width         = width;
    dev->rg_bytes_per_row = (width + 7) / 8;
    dev->rg_rle_state     = RASTER_RLE_COUNTER;
    dev->rg_rle_remaining = 0;
    dev->rg_bytes_read    = 0;
    dev->rg_bytes_total   = (uint32_t) rows * dev->rg_bytes_per_row;
    dev->rg_origin_x      = dev->curr_x;
    dev->rg_origin_y      = dev->curr_y;
    dev->rg_active        = true;
}

/* ---- Japanese printers ---- */

#define ESCP_DOT (1.0 / 180.0)

/* The kanji page's colour codes are the NEC ones: what light is left. */
static uint8_t
kanji_color(const escp_t *dev)
{
    const uint8_t ink = dev->color >> 5; /* magenta, cyan, yellow */

    return ((ink & 4) ? 0 : 1) | ((ink & 2) ? 0 : 2) | ((ink & 1) ? 0 : 4);
}

static void
score_kanji(escp_t *dev, double top, double height, double width)
{
    const bool twice  = (dev->font_score == SCORE_DOUBLE) || (dev->font_score == SCORE_DOUBLEBROKEN);
    const bool broken = (dev->font_score == SCORE_SINGLEBROKEN) || (dev->font_score == SCORE_DOUBLEBROKEN);
    double     y;

    if (dev->font_score == SCORE_NONE)
        return;
    if (dev->font_style & STYLE_UNDERLINE)
        y = top + height - ESCP_DOT * (twice ? 3.0 : 1.0);
    else if (dev->font_style & STYLE_STRIKETHROUGH)
        y = top + height / 2.0;
    else if (dev->font_style & STYLE_OVERSCORE)
        y = top + ESCP_DOT;
    else
        return;
    for (int i = 0; i <= (twice ? 1 : 0); i++)
        kprt_line(&dev->kanji, dev->curr_x, dev->curr_x + width, y + i * 2.0 * ESCP_DOT, ESCP_DOT,
                  kanji_color(dev), broken);
}

/* code is a JIS code, or with kanji false a byte; with second, it is the first
   of two half-width characters that share a cell, side by side. */
static void
print_japanese(escp_t *dev, uint16_t code, uint8_t second, bool kanji)
{
    kprt_glyph_t glyph  = { 0 };
    const bool   multi  = dev->multipoint_mode != 0;
    const bool   wide   = !multi && (dev->font_style & (STYLE_DOUBLEWIDTH | STYLE_DOUBLEWIDTHONELINE));
    const bool   tall   = !multi && (dev->font_style & STYLE_DOUBLEHEIGHT);
    const bool   small  = (dev->font_style & (STYLE_SUPERSCRIPT | STYLE_SUBSCRIPT)) != 0;
    double       before = 0.0;
    double       after  = dev->extra_intra_space;
    double       pitch;
    double       width;

    glyph.code    = code;
    glyph.second  = second;
    glyph.size    = 24.0 * ESCP_DOT * (multi ? (dev->multipoint_size / 10.5) : 1.0);
    glyph.scale_x = wide ? 2.0 : 1.0;
    glyph.scale_y = tall ? 2.0 : 1.0;
    glyph.face    = (dev->lq_typeface == TYPEFACE_ROMAN) ? KPRT_MINCHO : KPRT_GOTHIC;
    glyph.color   = kanji_color(dev);
    glyph.bold    = (dev->font_style & (STYLE_BOLD | STYLE_DOUBLESTRIKE)) != 0;
    glyph.italic  = (dev->font_style & STYLE_ITALICS) != 0;
    glyph.rotate  = dev->kanji_turned && kanji;

    if (kanji) {
        const bool    half  = dev->kanji_half && !second;
        const double *space = half ? dev->half_space : dev->kanji_space;

        before = space[0] * glyph.scale_x;
        after  = space[1] * glyph.scale_x;
        width  = glyph.size * glyph.scale_x;
        if (half) {
            const uint8_t ch = kprt_half_width(code);

            width /= 2.0;
            if (ch)
                glyph.code = ch;
            else
                glyph.scale_x /= 2.0;
        }
        pitch = width;
    } else {
        pitch = (dev->hmi > 0.0) ? dev->hmi : (1.0 / dev->actual_cpi);
        if (small)
            glyph.scale_x *= 2.0 / 3.0;
        width = glyph.size / 2.0 * glyph.scale_x;
        if (width > pitch) {
            glyph.scale_x *= pitch / width;
            width = pitch;
        }
    }

    if ((dev->curr_x > (dev->left_margin + 0.0005)) &&
        ((dev->curr_x + before + pitch) > (dev->right_margin + 0.0005)))
        line_feed(dev);

    if (tall && (dev->baseline < glyph.size))
        dev->baseline = glyph.size;
    glyph.x = dev->curr_x + before + (pitch - width) / 2.0;
    glyph.y = dev->curr_y - glyph.size * (glyph.scale_y - 1.0);
    score_kanji(dev, glyph.y, glyph.size * glyph.scale_y, before + pitch + after);
    if (small) {
        if (dev->font_style & STYLE_SUBSCRIPT)
            glyph.y += glyph.size * glyph.scale_y / 3.0;
        glyph.scale_y *= 2.0 / 3.0;
    }
    kprt_glyph(&dev->kanji, &glyph);
    dev->curr_x += before + pitch + after;
}

/* The number of parameters of a command that starts with FS, or -1. */
static int
japanese_parameters(uint8_t ch)
{
    switch (ch) {
        case '&':  /* kanji mode on */
        case '.':  /* and off */
        case 0x0e: /* double width, for one line */
        case 0x14:
        case 0x0f: /* half width */
        case 0x12:
        case 'J': /* vertical writing */
        case 'K': /* horizontal writing */
        case 'U':
        case 'V':
            return 0;
        case '!': /* kanji print mode */
        case '-': /* underline */
        case 'W': /* quadruple size */
        case 'k': /* typeface */
        case 'r': /* superscript or subscript */
        case '#':
            return 1;
        case '2': /* define a character */
        case 'S': /* space around full-width characters */
        case 'T': /* and half-width ones */
        case 'C':
            return 2;
        case 'D': /* two half-width characters in one cell */
            return 4;
        case 'Y':
            return 6;
        default:
            return -1;
    }
}

static void
set_style(escp_t *dev, uint16_t style, bool on)
{
    if (on)
        dev->font_style |= style;
    else
        dev->font_style &= ~style;
}

static void
japanese_command(escp_t *dev, uint8_t ch)
{
    const uint8_t *parms = dev->esc_parms;
    double        *space = (ch == 'S') ? dev->kanji_space : dev->half_space;

    switch (ch) {
        case '&':
            dev->kanji_mode = true;
            break;
        case '.':
            dev->kanji_mode = false;
            break;
        case 0x0e:
        case 0x14:
            set_style(dev, STYLE_DOUBLEWIDTHONELINE, ch == 0x0e);
            break;
        case 0x0f:
        case 0x12:
            dev->kanji_half = (ch == 0x0f);
            break;
        case 'J':
        case 'K':
            dev->kanji_turned = (ch == 'J');
            break;
        case '!':
            dev->kanji_turned = !!(parms[0] & 0x01);
            dev->kanji_half   = !!(parms[0] & 0x02);
            set_style(dev, STYLE_DOUBLEHEIGHT, parms[0] & 0x04);
            set_style(dev, STYLE_DOUBLEWIDTH, parms[0] & 0x08);
            set_style(dev, STYLE_UNDERLINE, parms[0] & 0x80);
            dev->font_score = SCORE_SINGLE;
            break;
        case '-':
            if ((parms[0] % '0') <= SCORE_DOUBLE) {
                set_style(dev, STYLE_UNDERLINE, parms[0] % '0');
                dev->font_score = parms[0] % '0';
            }
            break;
        case 'W':
            if ((parms[0] % '0') <= 1)
                set_style(dev, STYLE_DOUBLEWIDTH | STYLE_DOUBLEHEIGHT, parms[0] % '0');
            break;
        case 'k':
            dev->lq_typeface = parms[0] ? TYPEFACE_SANSSERIF : TYPEFACE_ROMAN;
            break;
        case 'r':
            set_style(dev, STYLE_SUPERSCRIPT, (parms[0] % '0') == 0);
            set_style(dev, STYLE_SUBSCRIPT, (parms[0] % '0') == 1);
            break;
        case '2':
            dev->skip_bytes = 72;
            break;
        case 'S':
        case 'T':
            space[0] = parms[0] * ESCP_DOT;
            space[1] = parms[1] * ESCP_DOT;
            break;
        case 'D':
            {
                const uint8_t first  = kprt_half_width((parms[0] << 8) | parms[1]);
                const uint8_t second = kprt_half_width((parms[2] << 8) | parms[3]);

                if (first && second)
                    print_japanese(dev, first, second, true);
            }
            break;
        default:
            break;
    }
    update_font(dev);
}

/* A byte that is not part of a command. */
static void
japanese_char(escp_t *dev, uint8_t ch, bool literal)
{
    if (!dev->kanji_mode || literal) {
        if ((ch >= 0x20) && (ch != 0x7f) && (ch != 0xff))
            print_japanese(dev, ch, 0, false);
    } else if (!dev->kanji_first)
        dev->kanji_first = ch;
    else {
        const uint16_t code = (dev->kanji_first << 8) | ch;

        dev->kanji_first = 0;
        print_japanese(dev, code, 0, true);
    }
}

/* This is the actual ESC/P interpreter. */
static int
process_char(escp_t *dev, uint8_t ch)
{
    double   new_x;
    double   new_y;
    double   move_to;
    double   unit_size;
    double   reverse;
    double   new_top;
    double   new_bottom;
    int16_t  i;
    /* The Japanese printers have no draft font here. */
    const bool draft = (dev->print_quality == QUALITY_DRAFT) && (dev->lang != LANG_ESCP_JAPAN);

    if (dev->skip_bytes) {
        dev->skip_bytes--;
        return 1;
    }

    escp_log("Esc_seen=%d, fss_seen=%d\n", dev->esc_seen, dev->fss_seen);
    /* Determine number of additional command params that are expected. */
    if (dev->esc_seen || dev->fss_seen) {
        dev->esc_pending = ch;
        if (dev->fss_seen)
            dev->esc_pending |= (dev->lang == LANG_ESCP_JAPAN) ? 0x400 : 0x800;
        dev->esc_seen = dev->fss_seen = false;
        dev->esc_parms_curr           = 0;

        escp_log("Command pending=%02x, font path=%s\n", dev->esc_pending, dev->fontpath);
        if (dev->esc_pending & 0x400) {
            const int count = japanese_parameters(ch);

            dev->esc_parms_req = (count > 0) ? count : 0;
            if (count < 0) {
                dev->esc_pending = 0;
                return 1;
            }
        } else switch (dev->esc_pending) {
            case 0x02: // Undocumented
            case 0x0e: // Select double-width printing (one line) (ESC SO)
            case 0x0f: // Select condensed printing (ESC SI)
            case '#': // Cancel MSB control
            case '0': // Select 1/8-inch line spacing
            case '2': // Select 1/6-inch line spacing
            case '4': // Select italic font
            case '5': // Cancel italic font
            case '6': // Enable printing of upper control codes
            case '7': // Enable upper control codes
            case '<': // Unidirectional mode (one line)
            case '=': // Set MSB to 0
            case '>': // Set MSB to 1
            case '@': // Initialize printer
            case 'E': // Select bold font
            case 'F': // Cancel bold font
            case 'G': // Select double-strike printing
            case 'H': // Cancel double-strike printing
            case 'M': // Select 10.5-point, 12-cpi
            case 'O': // Cancel bottom margin
            case 'P': // Select 10.5-point, 10-cpi
            case 'T': // Cancel superscript/subscript printing
                dev->esc_parms_req = 0;
                break;
            case 'g': // Select 10.5-point, 15-cpi
                dev->esc_parms_req = 0;
                if (dev->lang == LANG_EX1000) {
                    dev->esc_pending = 0;
                    return 1;
                }
                break;
            case '1': // Select 7/72-inch line spacing
            case '8': // Disable paper-out detector
            case '9': // Enable paper-out detector
                dev->esc_parms_req = 0;
                if ((dev->lang >= LANG_ESCP) && (dev->lang != LANG_ESCP_JAPAN)) {
                    dev->esc_pending = 0;
                    return 1;
                }
                break;
            case 0x0a: // Reverse line feed (IBM's ESC LF)
            case 0x0c: // Return to top of current page (IBM's ESC FF)
            case 0x834: // Select italic font (FS 4)    (= ESC 4)
            case 0x835: // Cancel italic font (FS 5)    (= ESC 5)
            case 0x846: // Select forward feed mode (FS F)
            case 0x852: // Select reverse feed mode (FS R)
                dev->esc_parms_req = 0;
                if (dev->lang < LANG_ESCP2) {
                    dev->esc_pending = 0;
                    return 1;
                }
                break;

            case 'h':  // Select double or quadruple size (IBM's)
            case '~':  // Select/Deselect slash zero (IBM's?)
            case 0x832: // Select 1/6-inch line spacing (FS 2)    (= ESC 2)
            case 0x833: // Set n/360-inch line spacing (FS 3)    (= ESC +)
            case 0x841: // Set n/60-inch line spacing (FS A)    (= ESC A)
            case 0x843: // Select LQ type style (FS C)    (= ESC k)
            case 0x845: // Select character width (FS E)
            case 0x849: // Select character table (FS I)    (= ESC t)
            case 0x853: // Select High Speed/High Density elite pitch (FS S)
            case 0x856: // Turn double-height printing on/off (FS V)    (= ESC w)
                if (dev->lang < LANG_ESCP2) {
                    dev->esc_parms_req = 0;
                    dev->esc_pending = 0;
                    return 1;
                }
            case '+':  // Set n/360-inch line spacing
                if (dev->lang < LANG_ESCP) {
                    dev->esc_parms_req = 0;
                    dev->esc_pending = 0;
                    return 1;
                }
            case 'w':  // Turn double-height printing on/off
                if (dev->lang == LANG_EX1000) {
                    dev->esc_parms_req = 0;
                    dev->esc_pending = 0;
                    return 1;
                }
            case 0x19:  // Control paper loading/ejecting (ESC EM)
            case ' ':  // Set intercharacter space
            case '!':  // Master select
            case '-':  // Turn underline on/off
            case '/':  // Select vertical tab channel
            case '3':  // Set n/180-inch line spacing
            case 'A':  // Set n/60-inch line spacing
            case 'C':  // Set page length in lines
            case 'I':  // Select character type and print pitch
            case 'J':  // Advance print position vertically
            case 'N':  // Set bottom margin
            case 'Q':  // Set right margin
            case 'R':  // Select an international character set
            case 'S':  // Select superscript/subscript printing
            case 'U':  // Turn unidirectional mode on/off
            case 'W':  // Turn double-width printing on/off
            case 'a':  // Select justification
            case 'k':  // Select typeface
            case 'l':  // Set left margin
            case 'p':  // Turn proportional mode on/off
            case 'r':  // Select printing color
            case 's':  // Select low-speed mode
            case 't':  // Select character table
            case 'x':  // Select LQ or draft
                dev->esc_parms_req = 1;
                break;
            case 'm':  // Print control codes or not (Japanese)
            case 'q':  // Select outlined and shaded characters (Japanese)
                if (dev->lang != LANG_ESCP_JAPAN) {
                    dev->esc_parms_req = 0;
                    dev->esc_pending = 0;
                    return 1;
                }
                dev->esc_parms_req = 1;
                break;
            case 'f':  // Absolute horizontal tab in columns
                if (dev->lang == LANG_ESCP_JAPAN) { // Skip characters or lines
                    dev->esc_parms_req = 2;
                    break;
                }
                if (dev->lang != LANG_9PIN) {
                    dev->esc_parms_req = 0;
                    dev->esc_pending = 0;
                    return 1;
                }
                dev->esc_parms_req = 1;
                break;
            case 'i':  // Immediate print
            case 'j':  // Reverse paper feed
                if ((dev->lang != LANG_EX1000) && (dev->lang != LANG_ESCP_JAPAN)) {
                    dev->esc_parms_req = 0;
                    dev->esc_pending = 0;
                    return 1;
                }
                dev->esc_parms_req = 1;
                break;

            case 'c':  // Set horizontal motion index (HMI)
                if (dev->lang < LANG_ESCP2) {
                    dev->esc_parms_req = 0;
                    dev->esc_pending = 0;
                    return 1;
                }
            case '$':  // Set absolute horizontal print position
            case '?':  // Reassign bit-image mode
            case 'K':  // Select 60-dpi graphics
            case 'L':  // Select 120-dpi graphics
            case 'Y':  // Select 120-dpi, double-speed graphics
            case 'Z':  // Select 240-dpi graphics
            case '\\':  // Set relative horizontal print position
            case 0x85a: // Print 24-bit hex-density graphics (FS Z)
                dev->esc_parms_req = 2;
                break;
            case 'e':  // Set vertical tab stops every n lines
                if ((dev->lang != LANG_9PIN) && (dev->lang != LANG_ESCP_JAPAN)) {
                    dev->esc_parms_req = 0;
                    dev->esc_pending = 0;
                    return 1;
                }
                dev->esc_parms_req = 2;
                break;

            case 'X': // Select font by pitch and point
                if (dev->lang < LANG_ESCP2) {
                    dev->esc_parms_req = 0;
                    dev->esc_pending = 0;
                    return 1;
                }
            case '^': /* 9-pin ESC/P: Select 60/120-dpi, 9-bit graphics
                         IBM: Enable printing of all character codes on next character */
                if (dev->lang <= LANG_9PIN)
                    dev->esc_parms_req = 3;
                else {
                    dev->esc_parms_req = 0;
                    if (dev->lang == LANG_ESCP)
                        dev->esc_pending = 0;
                }
                break;
            case '*': // Select bit image
                dev->esc_parms_req = 3;
                break;

            case '[': // Select character height, width, line spacing (IBM's)
                if (dev->lang < LANG_ESCP2) {
                    dev->esc_parms_req = 0;
                    dev->esc_pending = 0;
                    return 1;
                }
                dev->esc_parms_req = 7;
                break;

            case 'b': // Set vertical tabs in VFU channels
            case 'B': // Set vertical tabs
                dev->num_vertical_tabs = 0;
                return 1;

            case 'D': // Set horizontal tabs
                dev->num_horizontal_tabs = 0;
                return 1;

            case '%': // Select user-defined set
            case '&': // Define user-defined characters
            case ':': // Copy ROM to RAM
                escp_log("ESC/P: User-defined characters not supported (0x%02x).\n", dev->esc_pending);
                dev->esc_parms_req = (ch == '%') ? 1 : 3;
                break;

            case '(': // Two bytes sequence
                if (dev->lang == LANG_EX1000) {
                    dev->esc_parms_req = 0;
                    dev->esc_pending = 0;
                }
                /* return and wait for second ESC byte */
                return 1;

            case '.':
                if (dev->lang >= LANG_ESCP2) {
                    dev->esc_parms_req = 6;
                    break;
                }
                dev->esc_parms_req = 0;
                dev->esc_pending = 0;
                return 1;

            default:
                escp_log("ESC/P: Unknown command ESC %c (0x%02x). Unable to skip parameters.\n",
                         dev->esc_pending >= 0x20 ? dev->esc_pending : '?', dev->esc_pending);
                dev->esc_parms_req = 0;
                dev->esc_pending   = 0;
                return 1;
        }

        if (dev->esc_parms_req > 0) {
            /* return and wait for parameters to appear */
            return 1;
        }
    }

    /* parameter checking for the 2-byte ESC/P2 commands */
    if (dev->esc_pending == '(') {
        dev->esc_pending = 0x0200 + ch;

        escp_log("Two-byte command pending=%03x, font path=%s\n", dev->esc_pending, dev->fontpath);
        switch (dev->esc_pending) {
            case 0x025e: // Print data as characters (ESC (^)
                if (dev->lang < LANG_ESCP2)
            default:
                /* ESC ( commands are always followed by a "number of parameters" word parameter */
                    dev->esc_pending = 0x101; /* dummy value to be checked later */
            case 0x0242: // Bar code setup and print (ESC (B)
                dev->esc_parms_req = 2;
                break;

            case 0x0255: // Set unit (ESC (U)
                if (dev->lang < LANG_ESCP2) {
                    dev->esc_parms_req = 2;
                    dev->esc_pending = 0x101;
                    break;
                }
                dev->esc_parms_req = 3;
                break;

            case 0x0243: // Set page length in defined unit (ESC (C)
            case 0x0256: // Set absolute vertical print position (ESC (V)
            case 0x0276: // Set relative vertical print position (ESC (v)
                if (dev->lang < LANG_ESCP2) {
                    dev->esc_parms_req = 2;
                    dev->esc_pending = 0x101;
                    break;
                }
                dev->esc_parms_req = 4;
                break;

            case 0x022d: // Select line/score (ESC (-)
                if (dev->lang == LANG_9PIN) {
                    dev->esc_parms_req = 2;
                    dev->esc_pending = 0x101;
                    break;
                }
            case 0x0274: // Assign character table (ESC (t)
                dev->esc_parms_req = 5;
                break;

            case 0x0263: // Set page format (ESC (c)
                if (dev->lang < LANG_ESCP2) {
                    dev->esc_parms_req = 2;
                    dev->esc_pending = 0x101;
                    break;
                }
                dev->esc_parms_req = 6;
                break;
        }

        // Wait for more parameters.
        return 1;
    }

    /* Ignore VFU channel setting. */
    if (dev->esc_pending == 'b') {
        dev->esc_pending = 'B';
        return 1;
    }

    /* Collect vertical tabs. */
    if (dev->esc_pending == 'B') {
        /* check if we're done */
        if ((ch == 0) || (dev->num_vertical_tabs > 0 && dev->vertical_tabs[dev->num_vertical_tabs - 1] > (double) ch * dev->linespacing)) {
            dev->esc_pending = 0;
        } else {
            if (dev->num_vertical_tabs >= 0 && dev->num_vertical_tabs < 16)
                dev->vertical_tabs[dev->num_vertical_tabs++] = (double) ch * dev->linespacing;
        }
        return 1;
    }

    /* Collect horizontal tabs. */
    if (dev->esc_pending == 'D') {
        /* check if we're done... */
        if ((ch == 0) || (dev->num_horizontal_tabs > 0 && dev->horizontal_tabs[dev->num_horizontal_tabs - 1] > (double) ch * column_width(dev))) {
            dev->esc_pending = 0;
        } else {
            if (dev->num_horizontal_tabs < 32)
                dev->horizontal_tabs[dev->num_horizontal_tabs++] = (double) ch * column_width(dev);
        }
        return 1;
    }

    /* Check if we're still collecting parameters for the current command. */
    if (dev->esc_parms_curr < dev->esc_parms_req) {
        /* store current parameter */
        dev->esc_parms[dev->esc_parms_curr++] = ch;

        /* do we still need to continue collecting parameters? */
        if (dev->esc_parms_curr < dev->esc_parms_req)
            return 1;
    }

    if (dev->esc_pending & 0x400) {
        japanese_command(dev, dev->esc_pending & 0xff);
        dev->esc_pending = 0;
        return 1;
    }

    /* Handle the pending ESC command. */
    if (dev->esc_pending != 0) {
        switch (dev->esc_pending) {
            case 0x02: /* undocumented; ignore */
                break;

            case 0x0e: /* select double-width (one line) (ESC SO) */
                if (!dev->multipoint_mode) {
                    dev->hmi = -1;
                    dev->font_style |= STYLE_DOUBLEWIDTHONELINE;
                    update_font(dev);
                }
                break;

            case 0x0f: /* select condensed printing (ESC SI) */
                if (!dev->multipoint_mode && (dev->cpi != 15.0)) {
                    dev->hmi = -1;
                    dev->font_style |= STYLE_CONDENSED;
                    update_font(dev);
                }
                break;

            case 0x19: /* control paper loading/ejecting (ESC EM) */
                       /* We are not really loading paper, so most
                        * commands can be ignored */
                if (dev->esc_parms[0] == 'R')
                    new_page(dev, 1, 0);

                break;
            case 0x20: /* set intercharacter space (ESC SP) */
                if (!dev->multipoint_mode) {
                    dev->extra_intra_space = (double) dev->esc_parms[0] / (draft ? 120.0 : 180.0);
                    dev->hmi               = -1;
                    update_font(dev);
                }
                break;

            case '!': /* master select */
                dev->cpi = (dev->esc_parms[0]) & 0x01 ? 12.0 : 10.0;

                /* Reset first seven style bits (starting from two as CPI had one). */
                dev->font_style &= 0xFF01;
                dev->font_style |= dev->esc_parms[0];
                if (dev->esc_parms[0] & 0x80)
                    dev->font_score = SCORE_SINGLE;

                dev->hmi             = -1;
                dev->multipoint_mode = 0;
                update_font(dev);
                break;

            case '#': /* cancel MSB control */
                dev->msb = 255;
                break;

            case '$': /* set abs horizontal print position */
                unit_size = dev->defined_unit;
                if (unit_size < 0)
                    unit_size = 60.0;

                new_x = dev->left_margin + ((double) PARAM16(0) / unit_size);
                if (new_x <= dev->right_margin)
                    dev->curr_x = new_x;
                break;

            case 0x85a: /* Print 24-bit hex-density graphics (FS Z) */
                setup_bit_image(dev, 40, PARAM16(0));
                break;

            case '*': /* select bit image */
                setup_bit_image(dev, dev->esc_parms[0], PARAM16(1));
                break;

            case '.': /* print raster graphics */
                setup_raster_graphics(dev);
                break;

            case 0x833: /* Set n/360-inch line spacing (FS 3) */
            case '+':  /* set n/360-inch line spacing */
                dev->linespacing = (double) dev->esc_parms[0] / 360.0;
                break;

            case 0x2d: /* turn underline on/off (ESC -) */
                if (dev->esc_parms[0] == 0 || dev->esc_parms[0] == '0')
                    dev->font_style &= ~STYLE_UNDERLINE;
                if (dev->esc_parms[0] == 1 || dev->esc_parms[0] == '1') {
                    dev->font_style |= STYLE_UNDERLINE;
                    dev->font_score = SCORE_SINGLE;
                }
                update_font(dev);
                break;

            case '/': /* select vertical tab channel */
                /* Ignore */
                break;

            case '0': /* select 1/8-inch line spacing */
                dev->linespacing = 1.0 / 8.0;
                break;

            case '1': /* select 7/72-inch line spacing */
                dev->linespacing = 7.0 / 72.0;
                break;

            case '2': /* select 1/6-inch line spacing */
                dev->linespacing = 1.0 / 6.0;
                break;

            case '3': /* set n/180 or n/216-inch line spacing */
                dev->linespacing = (double) dev->esc_parms[0] / (dev->lang >= LANG_ESCP ? 180.0 : 216.0);
                break;

            case '4': /* select italic font */
                dev->font_style |= STYLE_ITALICS;
                update_font(dev);
                break;

            case '5': /* cancel italic font */
                dev->font_style &= ~STYLE_ITALICS;
                update_font(dev);
                break;

            case '6': /* enable printing of upper control codes */
                dev->print_upper_control = 1;
                break;

            case '7': /* enable upper control codes */
                dev->print_upper_control = 0;
                break;

            case '8': // disable
            case '9': // enable  paper-out sensor
                // We don't have real paper, ignore.

            case '<': /* unidirectional mode (one line) */
                       /* We don't have a print head, so just
                        * ignore this. */
                break;

            case '=': /* set MSB to 0 */
                dev->msb = 0;
                break;

            case '>': /* set MSB to 1 */
                dev->msb = 1;
                break;

            case '?': /* reassign bit-image mode */
                if ((dev->esc_parms[1] == 3 || dev->esc_parms[1] == 5) && dev->lang >= LANG_ESCP)
                    break;
                if (dev->esc_parms[1] > 7) {
                    if (dev->lang < LANG_ESCP)
                        break;
                    if (dev->esc_parms[1] > 40 && dev->lang < LANG_ESCP2)
                        break;
                }
                if (dev->esc_parms[0] == 'K')
                    dev->density_k = dev->esc_parms[1];
                if (dev->esc_parms[0] == 'L')
                    dev->density_l = dev->esc_parms[1];
                if (dev->esc_parms[0] == 'Y')
                    dev->density_y = dev->esc_parms[1];
                if (dev->esc_parms[0] == 'Z')
                    dev->density_z = dev->esc_parms[1];
                break;

            case '@': /* initialize printer */
                /* The paper stays where it is, and keeps what is on it. */
                flush_line(dev);
                new_y = dev->curr_y;
                reset_settings(dev);
                dev->curr_x = dev->left_margin;
                dev->curr_y = fmax(new_y, dev->top_margin);
                break;

            case 'A': /* set n/60 or n/72-inch line spacing */
            case 0x841: // FS A
                dev->linespacing = (double) dev->esc_parms[0] / (dev->lang >= LANG_ESCP ? 60.0 : 72.0);
                break;

            case 'C': /* set page length in lines */
                if (dev->esc_parms[0] != 0) {
                    dev->page_height = dev->bottom_margin = (double) dev->esc_parms[0] * dev->linespacing;
                } else { /* == 0 => Set page length in inches */
                    dev->esc_parms_req  = 1;
                    dev->esc_parms_curr = 0;
                    dev->esc_pending    = 0x100; /* dummy value for later */
                    return 1;
                }
                break;

            case 'E': /* select bold font */
                dev->font_style |= STYLE_BOLD;
                update_font(dev);
                break;

            case 'F': /* cancel bold font */
                dev->font_style &= ~STYLE_BOLD;
                update_font(dev);
                break;

            case 'G': /* select double-strike printing */
                dev->font_style |= STYLE_DOUBLESTRIKE;
                break;

            case 'H': /* cancel double-strike printing */
                dev->font_style &= ~STYLE_DOUBLESTRIKE;
                break;

            case 'J': /* advance print pos vertically */
                flush_line(dev);
                dev->curr_y += ((double) dev->esc_parms[0] / (dev->lang >= LANG_ESCP ? 180.0 : 216.0));
                if (dev->curr_y > dev->bottom_margin)
                    new_page(dev, 1, 0);
                break;

            case 'K': /* select 60-dpi graphics */
                setup_bit_image(dev, dev->density_k, PARAM16(0));
                break;

            case 'L': /* select 120-dpi graphics */
                setup_bit_image(dev, dev->density_l, PARAM16(0));
                break;

            case 'M': /* select 10.5-point, 12-cpi */
                dev->cpi             = 12.0;
                dev->hmi             = -1;
                dev->multipoint_mode = 0;
                update_font(dev);
                break;

            case 'N': /* set bottom margin */
                dev->top_margin = 0.0;
                new_bottom      = dev->page_height - (double) dev->esc_parms[0] * dev->linespacing;
                if (new_bottom > 0.0)
                    dev->bottom_margin = new_bottom;
                break;

            case 'O': /* cancel bottom (and top) margin */
                dev->top_margin    = 0.0;
                dev->bottom_margin = dev->page_height;
                break;

            case 'P': /* select 10.5-point, 10-cpi */
                dev->cpi             = 10.0;
                dev->hmi             = -1;
                dev->multipoint_mode = 0;
                update_font(dev);
                break;

            case 'Q': /* set right margin */
                dev->right_margin = LEFT_EDGE + (double) dev->esc_parms[0] * column_width(dev);
                break;

            case 'R': /* select an intl character set */
                if ((dev->esc_parms[0] <= 13) || (dev->esc_parms[0] == 64)) {
                    if (dev->esc_parms[0] == 64)
                        dev->esc_parms[0] = 14;

                    dev->curr_cpmap[0x23] = intCharSets[dev->esc_parms[0]][0];
                    dev->curr_cpmap[0x24] = intCharSets[dev->esc_parms[0]][1];
                    dev->curr_cpmap[0x40] = intCharSets[dev->esc_parms[0]][2];
                    dev->curr_cpmap[0x5b] = intCharSets[dev->esc_parms[0]][3];
                    dev->curr_cpmap[0x5c] = intCharSets[dev->esc_parms[0]][4];
                    dev->curr_cpmap[0x5d] = intCharSets[dev->esc_parms[0]][5];
                    dev->curr_cpmap[0x5e] = intCharSets[dev->esc_parms[0]][6];
                    dev->curr_cpmap[0x60] = intCharSets[dev->esc_parms[0]][7];
                    dev->curr_cpmap[0x7b] = intCharSets[dev->esc_parms[0]][8];
                    dev->curr_cpmap[0x7c] = intCharSets[dev->esc_parms[0]][9];
                    dev->curr_cpmap[0x7d] = intCharSets[dev->esc_parms[0]][10];
                    dev->curr_cpmap[0x7e] = intCharSets[dev->esc_parms[0]][11];
                }
                break;

            case 'S': /* select superscript/subscript printing */
                dev->font_style &= ~(STYLE_SUPERSCRIPT | STYLE_SUBSCRIPT);
                if ((dev->esc_parms[0] == 0) || (dev->esc_parms[0] == '0'))
                    dev->font_style |= STYLE_SUPERSCRIPT;
                if ((dev->esc_parms[0] == 1) || (dev->esc_parms[0] == '1'))
                    dev->font_style |= STYLE_SUBSCRIPT;
                update_font(dev);
                break;

            case 'T': /* cancel superscript/subscript printing */
                dev->font_style &= ~(STYLE_SUPERSCRIPT | STYLE_SUBSCRIPT);
                update_font(dev);
                break;

            case 'U': /* turn unidirectional mode on/off */
                /* We don't have a print head, so just ignore this. */
                break;

            case 'W': /* turn double-width printing on/off */
                if (!dev->multipoint_mode) {
                    dev->hmi = -1;
                    if ((dev->esc_parms[0] == 0) || (dev->esc_parms[0] == '0'))
                        dev->font_style &= ~STYLE_DOUBLEWIDTH;
                    if ((dev->esc_parms[0] == 1) || (dev->esc_parms[0] == '1'))
                        dev->font_style |= STYLE_DOUBLEWIDTH;
                    update_font(dev);
                }
                break;

            case 'X': /* select font by pitch and point */
                dev->multipoint_mode = 1;
                /* Copy currently non-multipoint CPI if no value was set so far. */
                if (dev->multipoint_cpi == 0.0) {
                    dev->multipoint_cpi = dev->cpi;
                }
                if (dev->esc_parms[0] > 0) { /* set CPI */
                    if (dev->esc_parms[0] == 1) {
                        /* Proportional spacing. */
                        dev->font_style |= STYLE_PROP;
                    } else if (dev->esc_parms[0] >= 5)
                        dev->multipoint_cpi = 360.0 / (double) dev->esc_parms[0];
                }
                if (dev->multipoint_size == 0.0)
                    dev->multipoint_size = 10.5;
                if (PARAM16(1) > 0) {
                    /* set points */
                    dev->multipoint_size = ((double) PARAM16(1)) / 2.0;
                }
                update_font(dev);
                break;

            case 'Y': /* select 120-dpi, double-speed graphics */
                setup_bit_image(dev, dev->density_y, PARAM16(0));
                break;

            case 'Z': /* select 240-dpi graphics */
                setup_bit_image(dev, dev->density_z, PARAM16(0));
                break;

            case '\\': /* set relative horizontal print pos */
                unit_size = dev->defined_unit;
                if (unit_size < 0)
                    unit_size = (draft || dev->lang < LANG_ESCP) ? 120.0 : 180.0;
                new_x = dev->curr_x + (double) ((int16_t) PARAM16(0)) / unit_size;
                if ((new_x > (dev->left_margin - 0.0005)) && (new_x < dev->right_margin))
                    dev->curr_x = new_x;
                break;

            case '^': // Select 60/120-dpi, 9-pin graphics)
                setup_bit_image(dev, 255 - dev->esc_parms[0], PARAM16(0));
                break;

            case 'a': /* select justification */
                /* Ignore. */
                break;

            case 'c': /* set horizontal motion index (HMI) */
                dev->hmi               = (double) PARAM16(0) / 360.0;
                dev->extra_intra_space = 0.0;
                break;

            case 'g': /* select 10.5-point, 15-cpi */
                dev->cpi             = 15;
                dev->hmi             = -1;
                dev->multipoint_mode = 0;
                update_font(dev);
                break;

            case 0x846: // Select forward feed mode (FS F) - set reverse not implemented yet
                if (dev->linespacing < 0)
                    dev->linespacing *= -1;
                break;

            case 'j': // Reverse paper feed (ESC j)
                flush_line(dev);
                reverse     = dev->curr_y - (double) dev->esc_parms[0] / (dev->lang >= LANG_ESCP ? 180.0 : 216.0);
                dev->curr_y = fmax(reverse, dev->top_margin);
                break;

            case 'f': // Skip characters or lines (Japanese)
                if (dev->lang != LANG_ESCP_JAPAN)
                    break;
                if (dev->esc_parms[0] == 0) {
                    new_x = dev->curr_x + dev->esc_parms[1] / dev->actual_cpi;
                    if (new_x < dev->right_margin)
                        dev->curr_x = new_x;
                } else if (dev->esc_parms[0] == 1) {
                    flush_line(dev);
                    dev->curr_x = dev->left_margin;
                    dev->curr_y += dev->esc_parms[1] * dev->linespacing;
                    if (dev->curr_y > dev->bottom_margin)
                        new_page(dev, 1, 0);
                }
                break;

            case 'e': // Set tab stops every n characters or lines (Japanese)
                if ((dev->lang != LANG_ESCP_JAPAN) || !dev->esc_parms[1])
                    break;
                if (dev->esc_parms[0] == 0) {
                    dev->num_horizontal_tabs = 32;
                    for (i = 0; i < 32; i++)
                        dev->horizontal_tabs[i] = (i + 1) * dev->esc_parms[1] / dev->cpi;
                } else if (dev->esc_parms[0] == 1) {
                    dev->num_vertical_tabs = 16;
                    for (i = 0; i < 16; i++)
                        dev->vertical_tabs[i] = (i + 1) * dev->esc_parms[1] * dev->linespacing;
                }
                break;

            case '&': // User-defined characters, with 3 bytes per column if it has 24 pins
                if ((dev->lang >= LANG_ESCP) && (dev->esc_parms[2] >= dev->esc_parms[1])) {
                    dev->user_chars     = dev->esc_parms[2] - dev->esc_parms[1] + 1;
                    dev->esc_parms_curr = 0;
                    dev->esc_pending    = 0x102; /* one of them */
                    return 1;
                }
                break;

            case 0x0102:
                dev->skip_bytes     = dev->esc_parms[1] * 3;
                dev->esc_parms_curr = 0;
                if (--dev->user_chars)
                    return 1;
                break;

            case 'k': /* select typeface */
                if ((dev->esc_parms[0] <= 11) || (dev->esc_parms[0] == 30) ||
                    (dev->esc_parms[0] == 31))
                    dev->lq_typeface = dev->esc_parms[0];
                update_font(dev);
                break;

            case 'l': /* set left margin */
                dev->left_margin = LEFT_EDGE + (double) dev->esc_parms[0] * column_width(dev);
                if (dev->curr_x < dev->left_margin)
                    dev->curr_x = dev->left_margin;
                break;

            case 'p': /* Turn proportional mode on/off */
                if ((dev->esc_parms[0] == 0) || (dev->esc_parms[0] == '0'))
                    dev->font_style &= ~STYLE_PROP;
                if ((dev->esc_parms[0] == 1) || (dev->esc_parms[0] == '1')) {
                    dev->font_style |= STYLE_PROP;
                    dev->print_quality = QUALITY_LQ;
                }
                dev->multipoint_mode = 0;
                dev->hmi             = -1;
                update_font(dev);
                break;

            case 'r': /* select printing color */
                if (dev->esc_parms[0] == 0 || dev->esc_parms[0] > 6)
                    dev->color = COLOR_BLACK;
                else
                    dev->color = dev->esc_parms[0] << 5;
                break;

            case 's': /* select low-speed mode */
                /* Ignore. */
                break;

            case 't':  /* select character table */
            case 0x849: /* Select character table (FS I) */
                if (dev->esc_parms[0] < 4) {
                    dev->curr_char_table = dev->esc_parms[0];
                } else if ((dev->esc_parms[0] >= '0') && (dev->esc_parms[0] <= '3')) {
                    dev->curr_char_table = dev->esc_parms[0] - '0';
                }
                init_codepage(dev, dev->char_tables[dev->curr_char_table]);
                update_font(dev);
                break;

            case 'w': /* turn double-height printing on/off */
                if (!dev->multipoint_mode) {
                    if ((dev->esc_parms[0] == 0) || (dev->esc_parms[0] == '0'))
                        dev->font_style &= ~STYLE_DOUBLEHEIGHT;
                    if ((dev->esc_parms[0] == 1) || (dev->esc_parms[0] == '1'))
                        dev->font_style |= STYLE_DOUBLEHEIGHT;
                    update_font(dev);
                }
                break;

            case 'x': /* select LQ or draft */
                if (dev->lang == LANG_ESCP_JAPAN)
                    break;
                if ((dev->esc_parms[0] == 0) || (dev->esc_parms[0] == '0')) {
                    dev->print_quality = QUALITY_DRAFT;
                    dev->font_style |= STYLE_CONDENSED;
                }
                if ((dev->esc_parms[0] == 1) || (dev->esc_parms[0] == '1')) {
                    dev->print_quality = QUALITY_LQ;
                    dev->font_style &= ~STYLE_CONDENSED;
                }
                dev->hmi = -1;
                update_font(dev);
                break;

            /* Our special command markers. */
            case 0x0100: /* set page length in inches (ESC C NUL) */
                dev->page_height   = (double) dev->esc_parms[0];
                dev->bottom_margin = dev->page_height;
                dev->top_margin    = 0.0;
                break;

            case 0x0101: /* skip unsupported ESC ( command */
                dev->skip_bytes = PARAM16(0);
                break;

            /* Extended ESC ( <x> commands */
            case 0x0274: /* assign character table (ESC (t) */
                assign_char_table(dev, dev->esc_parms[2], dev->esc_parms[3], dev->esc_parms[4]);
                break;

            case 0x022d: /* select line/score (ESC (-)  */
                dev->font_style &= ~(STYLE_UNDERLINE | STYLE_STRIKETHROUGH | STYLE_OVERSCORE);
                dev->font_score = dev->esc_parms[4];
                if (dev->font_score) {
                    if (dev->esc_parms[3] == 1)
                        dev->font_style |= STYLE_UNDERLINE;
                    if (dev->esc_parms[3] == 2)
                        dev->font_style |= STYLE_STRIKETHROUGH;
                    if (dev->esc_parms[3] == 3)
                        dev->font_style |= STYLE_OVERSCORE;
                }
                update_font(dev);
                break;

            case 0x0242: /* bar code setup and print (ESC (B) */
                // ERRLOG("ESC/P: Barcode printing not supported.\n");

                /* Find out how many bytes to skip. */
                dev->skip_bytes = PARAM16(0);
                break;

            case 0x0243: /* set page length in defined unit (ESC (C) */
                if (PARAM16(2) && (dev->defined_unit > 0)) {
                    dev->page_height = dev->bottom_margin = (double) PARAM16(2) / dev->defined_unit;
                    dev->top_margin                       = 0.0;
                }
                break;

            case 0x0255: /* set unit (ESC (U) */
                dev->defined_unit = 3600.0 / (double) dev->esc_parms[2];
                break;

            case 0x0256: /* set abse vertical print pos (ESC (V) */
                unit_size = dev->defined_unit;
                if (unit_size < 0)
                    unit_size = 360.0;
                flush_line(dev);
                new_y = dev->top_margin + (double) PARAM16(2) / unit_size;
                if (new_y > dev->bottom_margin)
                    new_page(dev, 1, 0);
                else
                    dev->curr_y = new_y;
                break;

            case 0x025e: /* print data as characters (ESC (^) */
                dev->print_everything_count = PARAM16(0);
                break;

            case 0x0263: /* set page format (ESC (c) */
                if (dev->defined_unit > 0.0) {
                    new_top    = (double) PARAM16(2) / dev->defined_unit;
                    new_bottom = (double) PARAM16(4) / dev->defined_unit;
                    if (new_top >= new_bottom)
                        break;
                    if (new_top < dev->page_height)
                        dev->top_margin = new_top;
                    if (new_bottom < dev->page_height)
                        dev->bottom_margin = new_bottom;
                    if (dev->top_margin > dev->curr_y)
                        dev->curr_y = dev->top_margin;
                }
                break;

            case 0x0276: /* set relative vertical print pos (ESC (v) */
                {
                    unit_size = dev->defined_unit;
                    if (unit_size < 0.0)
                        unit_size = 360.0;
                    flush_line(dev);
                    new_y = dev->curr_y + (double) ((int16_t) PARAM16(2)) / unit_size;
                    if (new_y >= dev->top_margin) {
                        if (new_y > dev->bottom_margin)
                            new_page(dev, 1, 0);
                        else
                            dev->curr_y = new_y;
                    }
                }
                break;

            default:
                break;
        }

        dev->esc_pending = 0;
        return 1;
    }

    escp_log("CH=%02x\n", ch);

    /* A control code ends half a kanji. */
    if (ch < 0x20)
        dev->kanji_first = 0;

    /* Now handle the "regular" control characters. */
    switch (ch) {
        case 0x00:
            return 1;

        case 0x07: /* Beeper (BEL) */
            /* TODO: beep? */
            return 1;

        case 0x08: /* Backspace (BS) */
            new_x = dev->curr_x - (1.0 / dev->actual_cpi);
            if (dev->hmi > 0)
                new_x = dev->curr_x - dev->hmi;
            if (new_x >= dev->left_margin)
                dev->curr_x = new_x;
            return 1;

        case 0x09: /* Tab horizontally (HT) */
            /* Find tab right to current pos. */
            move_to = -1.0;
            for (i = 0; i < dev->num_horizontal_tabs; i++) {
                if ((dev->left_margin + dev->horizontal_tabs[i]) > (dev->curr_x + 0.0005)) {
                    move_to = dev->left_margin + dev->horizontal_tabs[i];
                    break;
                }
            }

            /* Nothing found or out of page bounds => Ignore. */
            if (move_to > 0.0 && move_to < dev->right_margin)
                dev->curr_x = move_to;

            return 1;

        case 0x0b: /* Tab vertically (VT) */
            if (dev->num_vertical_tabs == 0) {
                /* All tabs cleared? => Act like CR */
                dev->curr_x = dev->left_margin;
            } else if (dev->num_vertical_tabs < 0) {
                /* No tabs set since reset => Act like LF */
                line_feed(dev);
            } else {
                /* Find tab below current pos. */
                move_to = -1;
                for (i = 0; i < dev->num_vertical_tabs; i++) {
                    if ((dev->top_margin + dev->vertical_tabs[i]) > (dev->curr_y + 0.0005)) {
                        move_to = dev->top_margin + dev->vertical_tabs[i];
                        break;
                    }
                }
                flush_line(dev);

                /* Nothing found => Act like FF. */
                if (move_to > dev->bottom_margin || move_to < 0)
                    new_page(dev, 1, 0);
                else
                    dev->curr_y = move_to;
            }

            if (dev->font_style & STYLE_DOUBLEWIDTHONELINE) {
                dev->font_style &= ~STYLE_DOUBLEWIDTHONELINE;
                update_font(dev);
            }
            return 1;

        case 0x0c: /* Form feed (FF) */
            if (dev->font_style & STYLE_DOUBLEWIDTHONELINE) {
                dev->font_style &= ~STYLE_DOUBLEWIDTHONELINE;
                update_font(dev);
            }
            new_page(dev, 1, 1);
            return 1;

        case 0x0d: /* Carriage Return (CR) */
            dev->curr_x = dev->left_margin;
            if (!dev->autofeed && !dev->auto_lf)
                return 1;
            fallthrough;

        case 0x0a: /* Line feed */
            if (dev->font_style & STYLE_DOUBLEWIDTHONELINE) {
                dev->font_style &= ~STYLE_DOUBLEWIDTHONELINE;
                update_font(dev);
            }
            line_feed(dev);
            return 1;

        case 0x0e: /* select Real64-width printing (one line) (SO) */
            if (!dev->multipoint_mode) {
                dev->hmi = -1;
                dev->font_style |= STYLE_DOUBLEWIDTHONELINE;
                update_font(dev);
            }
            return 1;

        case 0x0f: /* select condensed printing (SI) */
            if (!dev->multipoint_mode) {
                dev->hmi = -1;
                dev->font_style |= STYLE_CONDENSED;
                update_font(dev);
            }
            return 1;

        case 0x11: /* select printer (DC1) */
            dev->dc1_selected = true;
            return 1;

        case 0x12: /* cancel condensed printing (DC2) */
            dev->hmi = -1;
            dev->font_style &= ~STYLE_CONDENSED;
            update_font(dev);
            return 1;

        case 0x13: /* deselect printer (DC3) */
            dev->dc1_selected = false;
            return 1;

        case 0x14: /* cancel double-width printing (one line) (DC4) */
            dev->hmi = -1;
            dev->font_style &= ~STYLE_DOUBLEWIDTHONELINE;
            update_font(dev);
            return 1;

        case 0x18: /* cancel line (CAN) */
            return 1;

        case 0x1b: /* ESC */
            dev->esc_seen = true;
            return 1;

        case 0x1c: /* FS (IBM Proprinter II, or the kanji commands)
                      TODO: Make an IBM printer. */
            if (dev->lang >= LANG_ESCP2) {
                dev->fss_seen = true;
                return 1;
            }

        default:
            /* This is a printable character -> print it. */
            return 0;
    }
}

/* TODO: This can be optimized quite a bit... I'm just too lazy right now ;-) */
static void
blit_glyph(escp_t *dev, unsigned destx, unsigned desty, int8_t add)
{
    const FT_Bitmap *bitmap = &dev->fontface->glyph->bitmap;
    uint8_t          src;
    uint8_t         *dst;

    /* check if freetype is available */
    if (!ft_lib)
        return;

    for (unsigned int y = 0; y < bitmap->rows; y++) {
        for (unsigned int x = 0; x < bitmap->width; x++) {
            src = *(bitmap->buffer + x + y * bitmap->pitch);
            /* ignore background, and respect page size */
            if (src > 0 && (destx + x < (unsigned) dev->page->w) && (desty + y < (unsigned) dev->page->h)) {
                dst = (uint8_t *) dev->page->pixels + (x + destx) + (y + desty) * dev->page->pitch;
                src >>= 3;

                if (add) {
                    if (((*dst) & 0x1f) + src > 31)
                        *dst |= (dev->color | 0x1f);
                    else {
                        *dst += src;
                        *dst |= dev->color;
                    }
                } else
                    *dst = src | dev->color;
            }
        }
    }
}

/* Draw anti-aliased line. */
static void
draw_hline(escp_t *dev, unsigned from_x, unsigned to_x, unsigned y, int8_t broken)
{
    unsigned breakmod = dev->dpi / 15;
    unsigned gapstart = (breakmod * 4) / 5;

    for (unsigned int x = from_x; x <= to_x; x++) {
        /* Skip parts if broken line or going over the border. */
        if ((!broken || (x % breakmod <= gapstart)) && (x < dev->page->w)) {
            if (y > 0 && (y - 1) < dev->page->h)
                *((uint8_t *) dev->page->pixels + x + (y - 1) * (unsigned) dev->page->pitch) = 240;
            if (y < dev->page->h)
                *((uint8_t *) dev->page->pixels + x + y * (unsigned) dev->page->pitch) = !broken ? 255 : 240;
            if (y + 1 < dev->page->h)
                *((uint8_t *) dev->page->pixels + x + (y + 1) * (unsigned) dev->page->pitch) = 240;
        }
    }
}

static void
print_bit_graph(escp_t *dev, uint8_t ch)
{
    dev->bg_column[dev->bg_bytes_read++] = ch;
    dev->bg_remaining_bytes--;

    /* Only print after reading a full column. */
    if (dev->bg_bytes_read < dev->bg_bytes_per_column)
        return;

    /* vertical density is how big the dot is
     * (horziontal / vertical / 2) is how many middle points between two full dots are
     * if horizontal < vertical, this means a column is printed multiple times
     */
    uint8_t dot_size_x;
    const uint8_t dot_size_y = round((double) dev->dpi / (double) dev->bg_v_density);
    if (dev->bg_h_density < dev->bg_v_density)
        dot_size_x = round((double) dev->dpi / (double) dev->bg_h_density);
    else
        dot_size_x = dot_size_y;

    const double old_y = dev->curr_y;

    for (uint8_t i = 0; i < dev->bg_bytes_per_column; i++) {
        /* for each byte */
        for (uint8_t j = 128; j != 0; j >>= 1) {
            if (dev->bg_v_density == 72 && i == 1 && j != 128) // 9-bit mode from ESC ^
                break;
            /* for each bit */
            if (dev->bg_column[i] & j) {
                if (!(dev->bg_adjacent) && (dev->bg_previous[i] & j)) {
                    dev->bg_column[i] &= ~j;
                    dev->curr_y += 1.0 / (double) dev->bg_v_density;
                    continue;
                }
                /* draw a dot */
                for (uint8_t xx = 0; xx < dot_size_x; ++xx) {
                    if ((PIXX + xx) >= (unsigned) dev->page->w)
                        break;

                    for (uint8_t yy = 0; yy < dot_size_y; ++yy) {
                        if ((PIXY + yy) >= (unsigned) dev->page->h)
                            break;

                        *((uint8_t *) dev->page->pixels + (PIXX + xx) + (PIXY + yy) * dev->page->pitch) |= (dev->color | 0x1f);
                    }
                }
            }

            dev->curr_y += 1.0 / (double) dev->bg_v_density;
        }
    }

    memcpy(dev->bg_previous, dev->bg_column, dev->bg_bytes_per_column * sizeof(uint8_t));

    /* Mark page dirty. */
    dev->page->dirty = 1;

    /* Restore Y-position. */
    dev->curr_y = old_y;

    dev->bg_bytes_read = 0;

    /* Advance print head. */
    dev->curr_x += 1.0 / dev->bg_h_density;
}

static void
print_raster_byte(escp_t *dev, uint8_t ch)
{
    const uint32_t row        = dev->rg_bytes_read / dev->rg_bytes_per_row;
    const uint32_t byte_x     = dev->rg_bytes_read % dev->rg_bytes_per_row;
    const unsigned dot_size_x = fmax(1.0, round((double) dev->dpi / dev->rg_h_density));
    const unsigned dot_size_y = fmax(1.0, round((double) dev->dpi / dev->rg_v_density));

    for (uint8_t bit = 0; bit < 8; bit++) {
        const uint32_t dot_x = byte_x * 8 + bit;

        if (dot_x >= dev->rg_width)
            break;
        if (!(ch & (0x80 >> bit)))
            continue;

        const unsigned page_x = (unsigned) round((dev->rg_origin_x + (double) dot_x / dev->rg_h_density) * dev->dpi);
        const unsigned page_y = (unsigned) round((dev->rg_origin_y + (double) row / dev->rg_v_density) * dev->dpi);

        for (unsigned xx = 0; (xx < dot_size_x) && ((page_x + xx) < dev->page->w); xx++) {
            for (unsigned yy = 0; (yy < dot_size_y) && ((page_y + yy) < dev->page->h); yy++)
                dev->page->pixels[(page_y + yy) * dev->page->pitch + page_x + xx] |= (dev->color | 0x1f);
        }

        dev->page->dirty = 1;
    }

    dev->rg_bytes_read++;
    if (dev->rg_bytes_read >= dev->rg_bytes_total) {
        dev->curr_x    = dev->rg_origin_x + (double) dev->rg_width / dev->rg_h_density;
        dev->rg_active = false;
    }
}

static void
print_raster_graph(escp_t *dev, uint8_t ch)
{
    if (dev->rg_compression == 0) {
        print_raster_byte(dev, ch);
        return;
    }

    switch (dev->rg_rle_state) {
        case RASTER_RLE_COUNTER:
            if (ch <= 127) {
                dev->rg_rle_remaining = (uint16_t) ch + 1;
                dev->rg_rle_state     = RASTER_RLE_LITERAL;
            } else {
                dev->rg_rle_remaining = 257 - (uint16_t) ch;
                dev->rg_rle_state     = RASTER_RLE_REPEAT;
            }
            break;

        case RASTER_RLE_LITERAL:
            print_raster_byte(dev, ch);
            if (--dev->rg_rle_remaining == 0)
                dev->rg_rle_state = RASTER_RLE_COUNTER;
            break;

        case RASTER_RLE_REPEAT:
            while (dev->rg_active && (dev->rg_rle_remaining > 0)) {
                dev->rg_rle_remaining--;
                print_raster_byte(dev, ch);
            }
            dev->rg_rle_state = RASTER_RLE_COUNTER;
            break;
    }
}

static void
handle_char(escp_t *dev, uint8_t ch)
{
    FT_UInt  char_index;
    uint16_t pen_x;
    uint16_t pen_y;
    uint16_t line_start;
    uint16_t line_y;
    double   x_advance;
    bool     literal = false;

    if (!(dev->page))
        return;

    /* MSB mode */
    if (dev->msb == 0)
        ch &= 0x7f;
    else if (dev->msb == 1)
        ch |= 0x80;
    // else it's neutral at 255

    if (!(dev->dc1_selected) && ch != 0x11)
        return;

    if (dev->rg_active) {
        print_raster_graph(dev, ch);
        return;
    }

    if (dev->bg_remaining_bytes > 0) {
        print_bit_graph(dev, ch);
        return;
    }

    /* "print everything" mode? aka. ESC ( ^ */
    if (dev->print_everything_count > 0) {
        escp_log("Print everything count=%d\n", dev->print_everything_count);
        /* do not process command char, just continue */
        dev->print_everything_count--;
        literal = true;
    } else if (process_char(dev, ch)) {
        /* command was processed */
        return;
    }

    if (dev->lang == LANG_ESCP_JAPAN) {
        japanese_char(dev, ch, literal);
        return;
    }

    /* We cannot print if we have no font loaded. */
    if (!(dev->fontface))
        return;

    if (ch == 0x01)
        ch = 0x20;

    /* ok, so we need to print the character now */
    if (ft_lib) {
        char_index = FT_Get_Char_Index(dev->fontface, dev->curr_cpmap[ch]);
        FT_Load_Glyph(dev->fontface, char_index, FT_LOAD_DEFAULT);
        FT_Render_Glyph(dev->fontface->glyph, FT_RENDER_MODE_NORMAL);
    }

    if (dev->font_style & STYLE_PROP)
        x_advance = dev->fontface->glyph->advance.x / (dev->dpi * 64.0);
    else {
        if (dev->hmi < 0)
            x_advance = 1.0 / dev->actual_cpi;
        else
            x_advance = dev->hmi;
    }

    x_advance += dev->extra_intra_space;

    /* Only a character that does not fit starts a new line, as a full line may
       be followed by its own line end. */
    if ((dev->curr_x > (dev->left_margin + 0.0005)) &&
        ((dev->curr_x + x_advance) > (dev->right_margin + 0.0005)))
        line_feed(dev);

    pen_x = PIXX + fmax(0.0, dev->fontface->glyph->bitmap_left);
    pen_y = (uint16_t) (PIXY + fmax(0.0, -dev->fontface->glyph->bitmap_top + dev->fontface->size->metrics.ascender / 64));

    if (dev->font_style & STYLE_SUBSCRIPT)
        pen_y += dev->fontface->glyph->bitmap.rows / 2;

    /* mark the page as dirty if anything is drawn */
    if ((ch != 0x20) || (dev->font_score != SCORE_NONE))
        dev->page->dirty = 1;

    /* draw the glyph */
    blit_glyph(dev, pen_x, pen_y, 0);
    blit_glyph(dev, pen_x + 1, pen_y, 1);

    /* doublestrike -> draw glyph a second time, 1px below */
    if (dev->font_style & STYLE_DOUBLESTRIKE) {
        blit_glyph(dev, pen_x, pen_y + 1, 1);
        blit_glyph(dev, pen_x + 1, pen_y + 1, 1);
    }

    /* bold -> draw glyph a second time, 1px to the right */
    if (dev->font_style & STYLE_BOLD) {
        blit_glyph(dev, pen_x + 1, pen_y, 1);
        blit_glyph(dev, pen_x + 2, pen_y, 1);
        blit_glyph(dev, pen_x + 3, pen_y, 1);
    }

    line_start = PIXX;

    dev->curr_x += x_advance;

    /* Line printing (underline etc.) */
    if (dev->font_score != SCORE_NONE && (dev->font_style & (STYLE_UNDERLINE | STYLE_STRIKETHROUGH | STYLE_OVERSCORE))) {
        /* Find out where to put the line. */
        line_y = PIXY;

        if (dev->font_style & STYLE_UNDERLINE)
            line_y = (PIXY + (uint16_t) (dev->fontface->size->metrics.y_ppem * 0.9));
        if (dev->font_style & STYLE_STRIKETHROUGH)
            line_y = (PIXY + (uint16_t) (dev->fontface->size->metrics.y_ppem * 0.45));
        if (dev->font_style & STYLE_OVERSCORE)
            line_y = PIXY - ((dev->font_score == SCORE_DOUBLE || dev->font_score == SCORE_DOUBLEBROKEN) ? 5 : 0);

        draw_hline(dev, pen_x, PIXX, line_y, dev->font_score == SCORE_SINGLEBROKEN || dev->font_score == SCORE_DOUBLEBROKEN);

        if (dev->font_score == SCORE_DOUBLE || dev->font_score == SCORE_DOUBLEBROKEN)
            draw_hline(dev, line_start, PIXX, line_y + 5, dev->font_score == SCORE_SINGLEBROKEN || dev->font_score == SCORE_DOUBLEBROKEN);
    }
}

static void
write_data(uint8_t val, void *priv)
{
    escp_t *dev = (escp_t *) priv;

    if (!dev)
        return;

    dev->data = val;
}

static void
strobe(uint8_t old, uint8_t val, void *priv)
{
    escp_t *dev = (escp_t *) priv;

    if (!dev)
        return;

    /* Data is strobed to the parallel printer on the falling edge of the
       strobe bit. */
    if (!(val & 0x01) && (old & 0x01)) {
        /* Process incoming character. */
        handle_char(dev, dev->data);

        if (timer_is_on(&dev->timeout_timer)) {
            timer_stop(&dev->timeout_timer);
#ifdef USE_DYNAREC
            if (cpu_use_dynarec)
                update_tsc();
#endif
        }
        /* ACK it, will be read on next READ STATUS. */
        dev->ack = true;
        timer_set_delay_u64(&dev->pulse_timer, ISACONST);

        timer_on_auto(&dev->timeout_timer, 5000000.0);
    }
}

static void
write_ctrl(uint8_t val, void *priv)
{
    escp_t *dev = (escp_t *) priv;

    if (!dev)
        return;

    if (val & 0x08) { /* SELECT */
        /* select printer */
        dev->select = true;
    }

    if ((val & 0x04) && !(dev->ctrl & 0x04)) {
        /* reset printer */
        dev->select = false;

        reset_printer_hard(dev);
    }

    /* Data is strobed to the parallel printer on the falling edge of the
       strobe bit. */
    if (!(val & 0x01) && (dev->ctrl & 0x01)) {
        /* Process incoming character. */
        handle_char(dev, dev->data);

        if (timer_is_on(&dev->timeout_timer)) {
            timer_stop(&dev->timeout_timer);
#ifdef USE_DYNAREC
            if (cpu_use_dynarec)
                update_tsc();
#endif
        }
        /* ACK it, will be read on next READ STATUS. */
        dev->ack = true;
        timer_set_delay_u64(&dev->pulse_timer, ISACONST);

        timer_on_auto(&dev->timeout_timer, 5000000.0);
    }

    dev->ctrl = val;

    dev->autofeed = ((val & 0x02) > 0);
}

static uint8_t
read_ctrl(void *priv)
{
    const escp_t *dev = (escp_t *) priv;

    return 0xc0 | (dev->autofeed ? 0x02 : 0x00) | (dev->ctrl & 0xfd);
}

static uint8_t
read_status(void *priv)
{
    const escp_t *dev = (escp_t *) priv;
    uint8_t ret = 0x1f;

    ret |= 0x80;

    if (!dev->ack)
        ret |= 0x40;

    return ret;
}

static void *
escp_init(const device_t *info)
{
    escp_t *dev = NULL;

    /* Initialize FreeType. */
    if (!ft_lib) {
        if (FT_Init_FreeType(&ft_lib)) {
            pclog("ESC/P: FT_Init_FreeType failed\n");
            ft_lib = NULL;
            return(NULL);
        }
    }

    /* Initialize a device instance. */
    dev = (escp_t *) calloc(1, sizeof(escp_t));
    dev->ctrl = 0x04;

    dev->lpt  = lpt_attach(write_data, write_ctrl, strobe, read_status, read_ctrl, NULL, NULL, dev);

    dev->lang = device_get_config_int("language");

    rom_get_full_path(dev->fontpath, sizeof(dev->fontpath), "roms/printer/fonts/");

    /* Create a full pathname for the font files. */
    if (strlen(dev->fontpath) == 0) {
        ui_msgbox(MBX_ERROR, plat_get_string(STRING_ESCP_ERROR));
        free(dev);
        return(NULL);
    }

    /* Create the full path for the page images. */
    path_join(dev->pagepath, sizeof(dev->pagepath), usr_path, "printer");
    if (!plat_dir_check(dev->pagepath))
        plat_dir_create(dev->pagepath);

    dev->paper_size = device_get_config_int("paper_size");

    switch (dev->paper_size) {
        case PAPER_A4:
            dev->page_width  = A4_PAGE_WIDTH;
            dev->page_height = A4_PAGE_HEIGHT;
            break;
        case PAPER_LEGAL_SIDE:
            dev->page_height = LEGAL_PAGE_WIDTH;
            dev->page_width  = LEGAL_PAGE_HEIGHT;
            break;
        case PAPER_B4_SIDE:
            dev->page_height = B4_PAGE_WIDTH;
            dev->page_width  = B4_PAGE_HEIGHT;
            break;
        case PAPER_LETTER:
        default:
            dev->page_width  = LETTER_PAGE_WIDTH;
            dev->page_height = LETTER_PAGE_HEIGHT;
    }

    dev->auto_lf         = device_get_config_int("auto_lf");
    dev->default_quality = device_get_config_int("quality");
    dev->draft_font      = device_get_config_int("draft_font");

    dev->dpi           = dev->lang >= LANG_ESCP ? 360 : 240;

    /* Create 8-bit grayscale buffer for the page. */
    dev->page         = (psurface_t *) calloc(1, sizeof(psurface_t));
    dev->page->w      = (int) (dev->dpi * dev->page_width);
    dev->page->h      = (int) (dev->dpi * dev->page_height);
    dev->page->pitch  = dev->page->w;
    dev->page->pixels = (uint8_t *) calloc(dev->page->h, (size_t) dev->page->pitch);

    if (dev->lang == LANG_ESCP_JAPAN) {
        dev->kanji.width  = dev->page->w;
        dev->kanji.height = dev->page->h;
        dev->kanji.pixels = dev->page->pixels;
        kprt_page_init(&dev->kanji);
    }

    /* Initialize parameters. */
    /* 0 = all white needed for logic 000 */
    for (uint8_t i = 0; i < 32; i++) {
        dev->palcol[i].r = 255;
        dev->palcol[i].g = 255;
        dev->palcol[i].b = 255;
    }

    /* 1 = magenta* 001 */
    fill_palette(0, 255, 0, 1, dev);
    /* 2 = cyan*    010 */
    fill_palette(255, 0, 0, 2, dev);
    /* 3 = "violet" 011 */
    fill_palette(255, 255, 0, 3, dev);
    /* 4 = yellow*  100 */
    fill_palette(0, 0, 255, 4, dev);
    /* 5 = red      101 */
    fill_palette(0, 255, 255, 5, dev);
    /* 6 = green    110 */
    fill_palette(255, 0, 255, 6, dev);
    /* 7 = black    111 */
    fill_palette(255, 255, 255, 7, dev);

    dev->color    = COLOR_BLACK;
    dev->fontface = 0;
    dev->autofeed = false;

    reset_printer(dev);

    escp_log("ESC/P: created a virtual page of dimensions %d x %d pixels.\n",
             dev->page->w, dev->page->h);

    timer_add(&dev->pulse_timer, pulse_timer, dev, 0);
    timer_add(&dev->timeout_timer, timeout_timer, dev, 0);

    return dev;
}

static void
escp_close(void *priv)
{
    escp_t *dev = (escp_t *) priv;

    if (!dev)
        return;

    if (dev->page) {
        /* Print last page if it contains data. */
        flush_line(dev);
        if (dev->page->dirty)
            dump_page(dev);

        if (dev->page->pixels)
            free(dev->page->pixels);
        free(dev->page);
    }

    timer_disable(&dev->pulse_timer);
    timer_disable(&dev->timeout_timer);

    FT_Done_Face(dev->fontface);
    kprt_page_close(&dev->kanji);
    free(dev);
}

// clang-format off
static const device_config_t lpt_prt_escp_config[] = {
    {
        .name           = "language",
        .description    = "Language",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = LANG_ESCP2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "EX-1000", .value = LANG_EX1000 },
#if 0
            { .description = "9-pin",   .value = LANG_9PIN },
            { .description = "ESC/P",   .value = LANG_ESCP },
#endif
            { .description = "ESC/P 2", .value = LANG_ESCP2 },
            { .description = "ESC/P (Japanese)", .value = LANG_ESCP_JAPAN },
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "paper_size",
        .description    = "Paper Size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Letter",           .value = PAPER_LETTER     },
            { .description = "A4",               .value = PAPER_A4         },
            { .description = "Legal (sideways)", .value = PAPER_LEGAL_SIDE },
            { .description = "B4 (sideways)",    .value = PAPER_B4_SIDE    },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "quality",
        .description    = "Quality",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Draft",         .value = QUALITY_DRAFT },
            { .description = "(Near) Letter", .value = QUALITY_LQ    },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "draft_font",
        .description    = "Draft font",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Dot Matrix",      .value = 0 },
            { .description = "Dot Matrix Mono", .value = 1 },
            { .description = ""                            }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "auto_lf",
        .description    = "Auto LF",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    KPRT_FONT_CONFIG("mincho", "Mincho font"),
    KPRT_FONT_CONFIG("gothic", "Gothic font"),
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t lpt_prt_escp_device = {
    .name          = "Generic ESC/P 2 Dot-Matrix Printer",
    .internal_name = "dot_matrix",
    .flags         = DEVICE_LPT | DEVICE_HOTPLUG,
    .local         = 0,
    .init          = escp_init,
    .close         = escp_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = lpt_prt_escp_config
};
