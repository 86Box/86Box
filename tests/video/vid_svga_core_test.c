/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Differential test of the shared SVGA core: the renderers of
 *          vid_svga_render.c and the memory access functions of
 *          vid_svga.c, against the reference copies in svga_ref/.
 *
 *          Two cards are put in the same random state, the reference
 *          function runs on one and the current function on the other,
 *          and everything either of them can change is compared. The
 *          reference is the behaviour before the optimisation work,
 *          quirks included; agreement says nothing about the hardware.
 *
 *          The random state is set field by field and the cards are never
 *          cleared, so that state the current code keeps between lines in
 *          svga_t lives as long as the statics of the reference do.
 *
 * Usage:   svga_core_tests [--render | --memory | --ibm-vga] [--cases n] [--seed n]
 *                          [--only renderer]
 */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/timer.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/vid_svga_render.h>

#include "svga_ref/svga_ref.h"
#include "vid_svga_core_stubs.h"

#define REF 0
#define CUR 1

#define MAX_VRAM   (8 << 20)
#define SPARE_VRAM 4096 /* as svga_init() allocates */
/* Entries past the end of changedvram that a renderer may look at: the S3
   2bpp ones look at the page of twice the address without masking it. */
#define SPARE_PAGES ((MAX_VRAM >> 12) + 64)

/* Wide enough for a doubled 1920 pixel line plus what is drawn past its end. */
#define ROW_PIXELS 4096
#define ROWS       40

#define SAME ((size_t) -1)

static svga_t      card[2];
static monitor_t   monitor[2];
static bitmap_t    bitmap[2];
static uint8_t    *vram[2];
static uint8_t    *changed[2];
static uint32_t   *sentinel;
static call_log_t  calls[2];

static uint64_t    seed  = 0x86b0c5f6a5eed001ULL;
static int         cases = 20000;
static const char *only;

static uint64_t rng;
static int      wild; /* one in this many fields has an unusual value */

#define RND(n)    rng_below(&rng, (n))
#define RND8()    ((uint8_t) RND(256))
#define RND32()   ((uint32_t) (rng_next(&rng) >> 32))
#define ONE_IN(n) (RND(n) == 0)

static uint32_t
usually(uint32_t usual, uint32_t odd)
{
    return ONE_IN(wild) ? odd : usual;
}

/* The random numbers of a case depend on its number only. */
static uint64_t
case_seed(int n)
{
    return (seed + ((uint64_t) n + 1) * 0x9e3779b97f4a7c15ULL) | 1;
}

static void *
need(void *p)
{
    if (!p) {
        printf("Out of memory\n");
        exit(1);
    }
    return p;
}

/* ------------------------------------------------------------------------
   Comparison
   ------------------------------------------------------------------------ */

/* The whole of svga_t must agree, apart from the pointers that differ
   between the cards by construction. A field that holds state the reference
   keeps in a static has to be copied here too; whether it is right shows in
   the pixels of the lines that follow. */
static size_t
card_diff(void)
{
    static svga_t want;

    memcpy(&want, &card[CUR], sizeof(svga_t));
    want.monitor     = card[REF].monitor;
    want.vram        = card[REF].vram;
    want.changedvram = card[REF].changedvram;
    want.map8        = card[REF].map8;
    want.remap_func  = card[REF].remap_func;
    want.gfx_col     = card[REF].gfx_col;
    want.gfx_col2    = card[REF].gfx_col2;
    want.text_col    = card[REF].text_col;

    if (!memcmp(&want, &card[REF], sizeof(svga_t)))
        return SAME;

    for (size_t i = 0; i < sizeof(svga_t); i++) {
        if (((uint8_t *) &want)[i] != ((uint8_t *) &card[REF])[i])
            return i;
    }
    return SAME;
}

static void
report_card_diff(void)
{
    const size_t off = card_diff();

    if (off == SAME)
        return;

    printf("  svga_t differs at offset %u; memaddr %08x/%08x, firstline_draw %d/%d, lastline_draw %d/%d,\n"
           "  fullchange %d/%d, latch %016" PRIx64 "/%016" PRIx64 ", gdcreg[8] %02x/%02x (reference/current)\n",
           (unsigned) off, card[REF].memaddr, card[CUR].memaddr, card[REF].firstline_draw, card[CUR].firstline_draw,
           card[REF].lastline_draw, card[CUR].lastline_draw, card[REF].fullchange, card[CUR].fullchange,
           card[REF].latch.q, card[CUR].latch.q, card[REF].gdcreg[8], card[CUR].gdcreg[8]);
}

/* ------------------------------------------------------------------------
   Renderers
   ------------------------------------------------------------------------ */

typedef struct renderer_t {
    const char *name;
    void (*ref)(svga_t *svga);
    void (*cur)(svga_t *svga);
} renderer_t;

#define RENDERER(name) { #name, ref_##name, name },
static const renderer_t renderers[] = { SVGA_RENDERERS(RENDERER) };
#undef RENDERER

/* Stands in for a card's own conversion: depends on the colour, the depth
   and the state of the card. */
static uint32_t
card_conv_16to32(svga_t *svga, uint16_t color, uint8_t bpp)
{
    return (color * 0x10001u) ^ ((uint32_t) bpp << 24) ^ svga->pallook[color & 0xff];
}

/* Stands in for a card's own remapping, such as rage128_scan_remap(): tiles
   of 64 bytes by 8 lines. */
static uint32_t
card_remap(svga_t *svga, uint32_t in_addr)
{
    (void) svga;
    return (in_addr & ~0x1ffu) | ((in_addr & 0x1c0) >> 3) | ((in_addr & 0x38) << 3) | (in_addr & 7);
}

static void
random_render_state(svga_t *svga, const renderer_t *r)
{
    static const int widths[8] = { 320, 360, 640, 720, 800, 1024, 1280, 1600 };
    const int        packed    = strstr(r->name, "8bpp") != NULL;
    const int        ksc       = strstr(r->name, "ksc5601") != NULL;
    uint32_t         mask;
    int              row;

    wild = 4 << RND(4);

    /* Display memory. */
    mask = (1u << (20 + RND(4))) - 1;
    if (ONE_IN(16))
        mask = 0x2fffff; /* memory size - 1, of 3 MB: not a plain wrap */
    svga->vram_display_mask = mask;
    svga->vram_mask         = mask;
    svga->vram_max          = mask + 1;

    /* The line. */
    row            = usually(1 + RND(ROWS - 3), 0);
    svga->y_add    = RND(row + 1);
    svga->displine = row - svga->y_add;
    if (ONE_IN(100))
        svga->displine = -40; /* above the screen: nothing is drawn */
    svga->firstline_draw = ONE_IN(2) ? 2000 : (int) RND(1000);
    svga->lastline_draw  = RND(1000);
    switch (RND(4)) {
        case 0:
            svga->hdisp = RND(65);
            break;
        case 1:
            svga->hdisp = 8 * RND(100);
            break;
        case 2:
            svga->hdisp = RND(1921);
            break;
        default:
            svga->hdisp = widths[RND(8)];
            break;
    }
    svga->scrollcache             = ONE_IN(2) ? 0 : RND(9);
    svga->x_add                   = ONE_IN(2) ? 8 : RND(65);
    svga->left_overscan           = RND(9);
    svga->monitor->mon_overscan_x = 8 + RND(25);
    svga->scrblank                = ONE_IN(16);
    svga->overscan_color          = RND32();
    svga->render_line_offset      = usually(0, ONE_IN(2) ? 2 : (uint32_t) -2);
    svga->scanline                = RND(ksc ? 16 : 32);

    /* Addresses, sometimes so close to the end that the line wraps. */
    if (ONE_IN(4))
        svga->memaddr = mask + 1 - 4 * (1 + RND(svga->hdisp + 16));
    else
        svga->memaddr = RND(mask + 1);
    if ((mask == 0x2fffff) && ONE_IN(2)) /* where this mask folds */
        svga->memaddr = 0x100000 - 4 * (1 + RND(svga->hdisp + 16));
    svga->memaddr &= mask;
    svga->memaddr &= ~usually(3, 0);
    if (ONE_IN(32) && (mask < (MAX_VRAM / 2)))
        svga->memaddr += mask + 1; /* the CRTC can start beyond the mask */
    svga->force_old_addr   = RND(2);
    svga->packed_chain4    = usually(packed && ONE_IN(2), RND(2));
    svga->fb_only          = usually(0, 1);
    svga->force_dword_mode = usually(0, 1);

    /* Registers. */
    svga->crtc[0x14]           = usually(packed ? 0x40 : 0x00, RND8());
    svga->crtc[0x17]           = usually(packed ? 0xa3 : 0xe3, RND8());
    svga->seqregs[1]           = usually(0x01, RND8());
    svga->gdcreg[5]            = usually(packed ? 0x40 : 0x00, RND(4) << 5);
    svga->attrregs[0x10]       = usually(0x41, RND8());
    svga->plane_mask           = usually(0x0f, RND(16));
    svga->blink                = RND(64);
    svga->disable_blink        = RND(2);
    svga->dac_mask             = usually(0xff, RND8());
    svga->force_shifter_bypass = RND(2);
    svga->packed_4bpp          = usually(0, 1);
    svga->ati_4color           = usually(0, 1);
    svga->half_pixel           = usually(0, 1);
    svga->lut_map              = RND(2);
    svga->conv_16to32          = ONE_IN(3) ? card_conv_16to32 : svga_conv_16to32;
    for (int i = 0; i < 16; i++)
        svga->egapal[i] = RND(64);

    /* Text. */
    svga->charseta                  = RND(8) * 0x8000;
    svga->charsetb                  = RND(8) * 0x8000;
    svga->cursoraddr                = (svga->memaddr + 4 * RND(16)) & mask;
    svga->cursorvisible             = RND(2);
    svga->cursoron                  = RND(2);
    svga->ksc5601_sbyte_mask        = ONE_IN(2) ? 0x80 : 0x00;
    svga->ksc5601_udc_area_msb[0]   = 0x80 | RND8();
    svga->ksc5601_udc_area_msb[1]   = 0x80 | RND8();
    svga->ksc5601_swap_mode         = RND(2);
    svga->ksc5601_english_font_type = ONE_IN(2) ? 0 : (0x100 | RND8());

    /* What has changed since the last frame: everything, or some pages. */
    svga->fullchange = ONE_IN(4) ? 0 : RND(3);
    memset(svga->changedvram, 0, (MAX_VRAM >> 12) + SPARE_PAGES);
    if (!svga->fullchange) {
        for (int i = 0; i < 6; i++) {
            const uint32_t page = (svga->memaddr >> 12) + RND(6);

            svga->changedvram[page] = RND(3);
        }
    }

    if (svga == &card[REF])
        ref_svga_recalc_remap_func(svga);
    else
        svga_recalc_remap_func(svga);
    if (ONE_IN(8)) {
        svga->remap_func     = card_remap;
        svga->remap_required = 1;
    }
}

/* Whether a line is the ordinary packed 8bpp a fast path would take, 2 if
   its addresses are remapped as in mode 13h: there must be enough of both for
   the test to mean something. */
static int
is_plain_8bpp(const svga_t *svga, int highres)
{
    if (svga->ati_4color || svga->packed_4bpp || svga->half_pixel)
        return 0;
    if (!highres && !(svga->gdcreg[5] & 0x40) && !svga->force_shifter_bypass)
        return 0;
    if (svga->force_old_addr)
        return (svga->crtc[0x17] & 3) == 3;
    if (!svga->packed_chain4 && ((svga->seqregs[1] & 0x14) || (svga->crtc[0x17] & 0x08) || (svga->crtc[0x14] & 0x20)))
        return 0;
    return svga->remap_required ? 2 : 1;
}

static int
run_renderer(const renderer_t *r)
{
    const int highres = strstr(r->name, "highres") != NULL;
    const int is_8bpp = !strcmp(r->name, "svga_render_8bpp_highres") || !strcmp(r->name, "svga_render_8bpp_lowres");
    int       drawn    = 0;
    int       plain[3] = { 0 };

    for (int n = 0; n < cases; n++) {
        static svga_t before;
        int           first;
        size_t        bytes;
        uint32_t     *line[2];

        for (int c = 0; c < 2; c++) {
            rng = case_seed(n);
            random_render_state(&card[c], r);
        }

        /* The lines above and below are checked as well. */
        first = card[REF].displine + card[REF].y_add - 1;
        bytes = 3 * ROW_PIXELS * sizeof(uint32_t);
        if (first < 0) {
            first = 0;
            bytes = 2 * ROW_PIXELS * sizeof(uint32_t);
        }
        for (int c = 0; c < 2; c++) {
            line[c] = bitmap[c].line[first];
            memcpy(line[c], sentinel, bytes);
        }

        memcpy(&before, &card[REF], sizeof(svga_t));
        r->ref(&card[REF]);
        r->cur(&card[CUR]);

        if (memcmp(line[REF], line[CUR], bytes) || (card_diff() != SAME)) {
            printf("FAIL %s, case %d of seed %" PRIu64 "\n", r->name, n, seed);
            for (size_t i = 0; i < bytes / sizeof(uint32_t); i++) {
                if (line[REF][i] != line[CUR][i]) {
                    printf("  first wrong pixel: line %+d, x %d, %08x instead of %08x\n",
                           first + (int) (i / ROW_PIXELS) - (before.displine + before.y_add),
                           (int) (i % ROW_PIXELS) - before.x_add, line[CUR][i], line[REF][i]);
                    break;
                }
            }
            report_card_diff();
            printf("  hdisp %d, scrollcache %d, memaddr %08x, mask %08x, force_old_addr %d, remap_required %d, packed_chain4 %d,\n"
                   "  render_line_offset %d, crtc14 %02x, crtc17 %02x, seq1 %02x, gdc5 %02x, attr10 %02x, plane_mask %x, blink %02x,\n"
                   "  packed_4bpp %d, ati_4color %d, half_pixel %d, shifter_bypass %d, dac_mask %02x, lut_map %d, card conversion %d\n",
                   before.hdisp, before.scrollcache, before.memaddr, before.vram_display_mask, before.force_old_addr,
                   before.remap_required, before.packed_chain4, before.render_line_offset, before.crtc[0x14], before.crtc[0x17],
                   before.seqregs[1], before.gdcreg[5], before.attrregs[0x10], before.plane_mask, before.blink, before.packed_4bpp,
                   before.ati_4color, before.half_pixel, before.force_shifter_bypass, before.dac_mask, before.lut_map,
                   before.conv_16to32 == card_conv_16to32);
            return 1;
        }

        if (memcmp(line[REF], sentinel, bytes)) {
            drawn++;
            if (is_8bpp)
                plain[is_plain_8bpp(&before, highres)]++;
        }
    }

    printf("ok   %-34s %d lines, %d drawn", r->name, cases, drawn);
    if (is_8bpp)
        printf(", %d plain 8bpp, %d remapped", plain[1], plain[2]);
    printf("\n");

    /* Text is only drawn when everything has changed. */
    if (strcmp(r->name, "svga_render_null") && (drawn < cases / 3)) {
        printf("FAIL %s: too few lines are drawn\n", r->name);
        return 1;
    }
    if (is_8bpp && ((plain[1] < cases / 8) || (plain[2] < cases / 16))) {
        printf("FAIL %s: too few lines are plain 8bpp\n", r->name);
        return 1;
    }
    return 0;
}

/* In the remapped 24bpp modes, the high-res renderer cut the address to its
   low 8 bits. The low-res one never did: it draws the same pixels, twice. */
static int
run_24bpp_remap(void)
{
    svga_t          *svga = &card[CUR];
    const renderer_t r = { "svga_render_24bpp_highres", NULL, NULL };
    static uint32_t high[640];
    static svga_t   saved;

    memcpy(&saved, svga, sizeof(svga_t));
    rng = case_seed(0);
    random_render_state(svga, &r);
    svga->displine           = 1;
    svga->y_add              = 0;
    svga->x_add              = 8;
    svga->hdisp              = 639;
    svga->scrollcache        = 0;
    svga->vram_display_mask  = 0xfffff;
    svga->fullchange         = 1;
    svga->force_old_addr     = 0;
    svga->force_dword_mode   = 0;
    svga->fb_only            = 0;
    svga->lut_map            = 0;
    svga->crtc[0x14]         = 0x00;

    for (int mode = 0; mode < 4; mode++) {
        /* Word addressing with MA13 or MA15, then the same with row scan. */
        svga->crtc[0x17] = 0x80 | ((mode & 1) ? 0x20 : 0x00) | ((mode & 2) ? 0x00 : 0x03);
        svga->scanline   = 3;
        svga_recalc_remap_func(svga);

        svga->memaddr = 0x12340;
        svga_render_24bpp_highres(svga);
        memcpy(high, &bitmap[CUR].line[1][8], sizeof(high));
        svga->memaddr = 0x12340;
        svga_render_24bpp_lowres(svga);
        for (int x = 0; x < 640; x++) {
            if (high[x] != bitmap[CUR].line[1][8 + (x * 2)]) {
                printf("FAIL remapped 24bpp, crtc17 %02x, x %d: high-res %08x, low-res %08x\n",
                       svga->crtc[0x17], x, high[x], bitmap[CUR].line[1][8 + (x * 2)]);
                return 1;
            }
        }
    }
    memcpy(svga, &saved, sizeof(svga_t));
    printf("ok   remapped 24bpp is the same in high-res and low-res\n");
    return 0;
}

/* A card's picture must not depend on what another card draws between its
   lines. The renderers used to keep the pixel carried over to the next line
   in statics that all cards shared. */
static int
run_two_cards(void)
{
    static const struct {
        const char *name;
        void (*render)(svga_t *svga);
    } kinds[2] = {
        { "svga_render_8bpp_highres", svga_render_8bpp_highres },
        { "svga_render_text_80",      svga_render_text_80      }
    };
    static uint32_t alone[16][ROW_PIXELS];
    static svga_t   saved[2];
    int             failed = 0;

    memcpy(saved, card, sizeof(card));
    for (int k = 0; k < 2; k++) {
        const renderer_t r    = { kinds[k].name, NULL, NULL };
        int              same = 1;

        for (int c = 0; c < 2; c++) {
            rng = case_seed(c);
            random_render_state(&card[c], &r);
            card[c].y_add              = 0;
            card[c].x_add              = 8;
            card[c].hdisp              = 640;
            card[c].scrollcache        = 0;
            card[c].fullchange         = 1;
            card[c].render_line_offset = 0;
            card[c].packed_4bpp        = 0;
            card[c].ati_4color         = 0;
            card[c].half_pixel         = 1;
            card[c].attrregs[0x10]     = 0x41;
            card[c].dac_mask           = 0xff;
            card[c].plane_mask         = 0x0f;
        }

        /* First one card on its own, then with the other in between. */
        for (int pass = 0; pass < 2; pass++) {
            for (int c = 0; c < 2; c++) {
                card[c].gfx_col = card[c].gfx_col2 = card[c].text_col = 0;
                card[c].memaddr = 0x1000;
            }
            for (int line = 0; line < 16; line++) {
                for (int c = 0; c <= pass; c++) {
                    card[c].displine = line;
                    card[c].scanline = line;
                    kinds[k].render(&card[c]);
                }
                if (pass == 0)
                    memcpy(alone[line], bitmap[0].line[line], sizeof(alone[line]));
                else if (memcmp(alone[line], bitmap[0].line[line], sizeof(alone[line])))
                    same = 0;
            }
        }
        if (!same) {
            printf("FAIL %s: another card changes the picture\n", kinds[k].name);
            failed++;
        }
    }
    memcpy(card, saved, sizeof(card));
    if (!failed)
        printf("ok   two cards do not affect each other\n");
    return failed;
}

/* A line has to be drawn when any page of display memory that it shows has
   changed: 1600 pixels of 24 or 32 bits can touch three, and a line can go on
   at the start of display memory. */
static int
run_changed_pages(void)
{
    static const struct {
        const char *name;
        void (*render)(svga_t *svga);
        int bytes;
    } kinds[] = {
        { "svga_render_15bpp_highres",    svga_render_15bpp_highres,    2 },
        { "svga_render_16bpp_highres",    svga_render_16bpp_highres,    2 },
        { "svga_render_24bpp_highres",    svga_render_24bpp_highres,    3 },
        { "svga_render_32bpp_highres",    svga_render_32bpp_highres,    4 },
        { "svga_render_ABGR8888_highres", svga_render_ABGR8888_highres, 4 },
        { "svga_render_RGBA8888_highres", svga_render_RGBA8888_highres, 4 }
    };
    static const int      widths[]  = { 640, 1024, 1280, 1600, 1920 };
    static const uint32_t starts[]  = { 0x10000, 0x10700, 0x10ffc, 0xfe800, 0xffffc };
    const renderer_t      r         = { "", NULL, NULL };
    const uint32_t        mask      = 0xfffff;
    svga_t               *svga      = &card[CUR];
    static svga_t         saved;

    memcpy(&saved, svga, sizeof(svga_t));
    rng = case_seed(0);
    random_render_state(svga, &r);
    svga->displine          = 1;
    svga->y_add             = 0;
    svga->x_add             = 8;
    svga->scrollcache       = 0;
    svga->vram_display_mask = mask;
    svga->vram_mask         = mask;
    svga->fullchange        = 0;
    svga->force_dword_mode  = 0;
    svga->fb_only           = 1;
    svga_recalc_remap_func(svga);

    for (int n = 0; n < (6 * 5 * 5 * 2); n++) {
        const int      k         = n % 6;
        const uint32_t start     = starts[(n / 6) % 5];
        uint8_t        shown[256] = { 0 };

        svga->hdisp          = widths[(n / 30) % 5];
        svga->force_old_addr = n / 150;
        for (int i = 0; i < (svga->hdisp * kinds[k].bytes); i++)
            shown[((start + i) & mask) >> 12] = 1;

        /* No page, then each on its own. */
        for (int page = -1; page < 256; page++) {
            memset(svga->changedvram, 0, (MAX_VRAM >> 12) + SPARE_PAGES);
            if (page >= 0)
                svga->changedvram[page] = 1;
            svga->memaddr       = start;
            svga->lastline_draw = -1;
            kinds[k].render(svga);
            if ((page < 0) ? (svga->lastline_draw != -1) : (shown[page] && (svga->lastline_draw != 1))) {
                printf("FAIL %s: %d pixels at %05x, force_old_addr %d, changed page %d: %s\n", kinds[k].name, svga->hdisp, start,
                       svga->force_old_addr, page, (page < 0) ? "drawn" : "not drawn");
                memcpy(svga, &saved, sizeof(svga_t));
                return 1;
            }
        }
    }
    memcpy(svga, &saved, sizeof(svga_t));
    printf("ok   lines are drawn for every changed page they show\n");
    return 0;
}

static int
run_lut(void)
{
    rng = case_seed(0);
    for (int n = 0; n < cases; n++) {
        const uint32_t val = RND32();

        for (int c = 0; c < 2; c++)
            card[c].lut_map = n & 1;
        if (ref_svga_lookup_lut_ram(&card[REF], val) != svga_lookup_lut_ram(&card[CUR], val)) {
            printf("FAIL svga_lookup_lut_ram(%08x), lut_map %d\n", val, n & 1);
            return 1;
        }
    }
    printf("ok   %-34s %d colours\n", "svga_lookup_lut_ram", cases);
    return 0;
}

static void
fill_vram(void)
{
    rng = case_seed(0);
    for (int i = 0; i < MAX_VRAM + SPARE_VRAM; i++)
        vram[REF][i] = RND8();
    memcpy(vram[CUR], vram[REF], MAX_VRAM + SPARE_VRAM);
}

static int
run_renderers(void)
{
    int failed = 0;

    fill_vram();

    for (size_t i = 0; i < sizeof(renderers) / sizeof(renderers[0]); i++) {
        if (!only || !strcmp(only, renderers[i].name))
            failed += run_renderer(&renderers[i]);
    }
    if (!only) {
        failed += run_24bpp_remap();
        failed += run_two_cards();
        failed += run_changed_pages();
        failed += run_lut();
    }

    /* Renderers only read display memory. */
    if (memcmp(vram[REF], vram[CUR], MAX_VRAM + SPARE_VRAM)) {
        printf("FAIL a renderer wrote to display memory\n");
        failed++;
    }
    return failed;
}

/* ------------------------------------------------------------------------
   Memory access
   ------------------------------------------------------------------------ */

static const video_timings_t timings[4] = {
    { .type = VIDEO_ISA, .write_b = 3, .write_w = 5, .write_l = 9,  .read_b = 4,  .read_w = 6,  .read_l = 11 },
    { .type = VIDEO_MCA, .write_b = 2, .write_w = 3, .write_l = 7,  .read_b = 5,  .read_w = 8,  .read_l = 13 },
    { .type = VIDEO_BUS, .write_b = 4, .write_w = 5, .write_l = 10, .read_b = 5,  .read_w = 5,  .read_l = 10 },
    { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 1,  .read_b = 20, .read_w = 20, .read_l = 21 }
};

static void
ven_write(svga_t *svga, uint8_t val, uint32_t addr)
{
    (void) svga;
    log_call(CALL_VEN_WRITE, addr, val);
}

static uint32_t boundary; /* of translate_boundary() */

static uint32_t
translate_identity(uint32_t addr, void *priv)
{
    (void) priv;
    return addr;
}

/* As mach64_vga_translate() and mach32_vga_translate(). */
static uint32_t
translate_boundary(uint32_t addr, void *priv)
{
    (void) priv;
    return (addr >= boundary) ? 0xffffffff : addr;
}

/* As get_et4000_addr() with 1 MB. */
static uint32_t
translate_et4000(uint32_t addr, void *priv)
{
    const uint8_t mode  = ((const svga_t *) priv)->crtc[0x37] & 0x0b;
    const int     shift = ((mode & 3) < 2) ? 0 : ((mode & 3) - 1);
    uint32_t      bank  = 0;

    if (shift == 1)
        bank = (addr & 1) << 1;
    else if (shift == 2)
        bank = addr & 3;

    addr = (addr >> shift) & ((mode & 8) ? 0x3ffff : 0xffff);
    return ((addr << 2) | bank) >> (2 - shift);
}

/* No card does this; it checks that the planes of an unaligned address are
   still stored one by one. */
static uint32_t
translate_unaligned(uint32_t addr, void *priv)
{
    (void) priv;
    return addr | ((addr >> 4) & 3);
}

enum { LAYOUT_PLANAR, LAYOUT_CHAIN4, LAYOUT_PACKED, LAYOUT_FB, LAYOUT_CHAIN2, LAYOUT_MIXED, LAYOUTS };

static void
random_memory_state(svga_t *svga)
{
    static const uint32_t flags[8] = {
        FLAG_ADDR_BY8,
        FLAG_ADDR_BY8 | FLAG_EXT_WRITE,
        FLAG_ADDR_BY8 | FLAG_EXT_WRITE | FLAG_LATCH8,
        FLAG_ADDR_BY8 | FLAG_LATCH8,
        FLAG_ADDR_BY16,
        FLAG_ADDR_BY16 | FLAG_ADDR_BY8 | FLAG_EXT_WRITE | FLAG_LATCH8,
        FLAG_LATCH8,
        FLAG_EXT_WRITE
    };
    static uint32_t (*const translators[4])(uint32_t addr, void *priv) = { translate_identity, translate_boundary, translate_et4000, translate_unaligned };
    const int layout = RND(LAYOUTS);

    wild = 4 << RND(3);

    /* Memory sizes are small, as all of it is compared after each access. */
    svga->vram_max          = 1u << (ONE_IN(4) ? (19 + RND(2)) : 18);
    svga->vram_mask         = (svga->vram_max >> usually(0, 1)) - 1;
    svga->decode_mask       = usually(0x7fffff, (svga->vram_max << RND(2)) - 1);
    svga->translate_address = ONE_IN(4) ? translators[RND(4)] : NULL;
    svga->crtc[0x37]        = RND8();
    boundary                = 4 * RND((svga->vram_max >> 2) + 1);

    svga->adv_flags          = ONE_IN(3) ? flags[RND(8)] : 0;
    svga->chain4             = (layout == LAYOUT_CHAIN4) || (layout == LAYOUT_PACKED);
    svga->packed_chain4      = (layout == LAYOUT_PACKED);
    svga->force_old_addr     = RND(2);
    svga->fb_only            = (layout == LAYOUT_FB);
    svga->chain2_write       = (layout == LAYOUT_CHAIN2);
    svga->chain2_read        = (layout == LAYOUT_CHAIN2);
    svga->chain2_page_select = RND(2);
    if (layout == LAYOUT_MIXED) {
        svga->chain4        = RND(2);
        svga->packed_chain4 = RND(2);
        svga->fb_only       = ONE_IN(4);
        svga->chain2_write  = RND(2);
        svga->chain2_read   = RND(2);
    }
    svga->fast    = ONE_IN(4);
    svga->miscout = usually(0x23, RND8());

    svga->writemode          = RND(6);
    svga->readmode           = RND(2);
    svga->readplane          = RND(4);
    svga->gdcreg[0]          = RND8();
    svga->gdcreg[1]          = usually(0x00, RND8());
    svga->gdcreg[3]          = usually(0x00, RND(32));
    svga->gdcreg[4]          = RND8();
    svga->gdcreg[5]          = RND8();
    svga->gdcreg[6]          = usually(0x05, RND(16));
    svga->gdcreg[8]          = usually(0xff, RND8());
    svga->set_reset_disabled = usually(0, 1);
    svga->colourcompare      = RND8();
    svga->colournocare       = usually(0x0f, RND8());
    svga->latch.q            = rng_next(&rng);
    svga->ven_write          = ONE_IN(8) ? NULL : ven_write;

    /* Cards keep 4 bits in writemask; the 8-plane modes use seqregs[2]. */
    svga->writemask  = (svga->adv_flags & FLAG_LATCH8) ? RND8() : RND(16);
    svga->seqregs[2] = RND8();
    if (ONE_IN(3)) {
        svga->writemask  = (svga->adv_flags & FLAG_LATCH8) ? 0xff : 0x0f;
        svga->seqregs[2] = 0xff;
    }

    svga->write_bank                    = usually(0, RND(svga->vram_max >> 16) << 16);
    svga->read_bank                     = usually(0, RND(svga->vram_max >> 16) << 16);
    svga->fullchange                    = RND(3);
    svga->monitor->mon_changeframecount = 1 + RND(4);

    svga->timing.desc       = &timings[RND(4)];
    svga->timing.generation = video_timing_generation;
    svga->timing.write_b    = svga->timing.desc->write_b;
    svga->timing.write_w    = svga->timing.desc->write_w;
    svga->timing.write_l    = svga->timing.desc->write_l;
    svga->timing.read_b     = svga->timing.desc->read_b;
    svga->timing.read_w     = svga->timing.desc->read_w;
    svga->timing.read_l     = svga->timing.desc->read_l;

    /* Only whether there is one matters: the XGA side is a stub. */
    svga->xga  = ONE_IN(2) ? &boundary : NULL;
    xga_active = ONE_IN(4);
}

/* Brings a state close to those vga_window is for. */
static void
make_window_state(svga_t *svga)
{
    const int chained = svga->chain4 || svga->fb_only;
    const int planes  = (1 << RND(5)) >> 1; /* one or none */
    const int shift   = ONE_IN(2) ? 16 : (8 + RND(8));
    uint32_t  bank    = RND(svga->vram_max >> shift) << shift;

    if (!chained)
        bank >>= 2 + RND(8);
    if (RND(8))
        svga->writemode = 0;
    if (RND(4))
        svga->writemask = chained ? 0x0f : planes;
    if (RND(2))
        svga->write_bank = bank;
}

/* The entry points, the writes first. */
#define WRITES   7
#define ACCESSES 14

static const struct {
    const char *name;
    int         linear;
    int         width;
} accesses[ACCESSES] = {
    { "svga_write", 0, 1 },         { "svga_writew", 0, 2 },         { "svga_writel", 0, 4 },
    { "svga_write_linear", 1, 1 },  { "svga_writeb_linear", 1, 1 },  { "svga_writew_linear", 1, 2 }, { "svga_writel_linear", 1, 4 },
    { "svga_read", 0, 1 },          { "svga_readw", 0, 2 },          { "svga_readl", 0, 4 },
    { "svga_read_linear", 1, 1 },   { "svga_readb_linear", 1, 1 },   { "svga_readw_linear", 1, 2 },  { "svga_readl_linear", 1, 4 }
};

/* The reference charges slow non-ISA/MCA word and dword transfers by the
   byte. They now cost one bus access, with a minimum of one byte time. */
static int
expected_cost(const svga_t *svga, int op, int reference)
{
    const video_timings_t *t     = svga->timing.desc;
    const int              width = accesses[op].width;

    if (svga->fast || (width == 1) || (t->type == VIDEO_ISA) || (t->type == VIDEO_MCA))
        return reference;

    const int byte = (op < WRITES) ? t->write_b : t->read_b;
    const int wide = (op < WRITES) ? ((width == 2) ? t->write_w : t->write_l)
                                   : ((width == 2) ? t->read_w : t->read_l);
    return (wide > byte) ? wide : byte;
}

/* Makes one access; returns what it read. */
#define ACCESS_FUNC(name, prefix)                                        \
    static uint32_t                                                      \
    name(int op, uint32_t addr, uint32_t val, svga_t *svga)              \
    {                                                                    \
        switch (op) {                                                    \
            case 0:                                                      \
                prefix##write(addr, val, svga);                          \
                return 0;                                                \
            case 1:                                                      \
                prefix##writew(addr, val, svga);                         \
                return 0;                                                \
            case 2:                                                      \
                prefix##writel(addr, val, svga);                         \
                return 0;                                                \
            case 3:                                                      \
                prefix##write_linear(addr, val, svga);                   \
                return 0;                                                \
            case 4:                                                      \
                prefix##writeb_linear(addr, val, svga);                  \
                return 0;                                                \
            case 5:                                                      \
                prefix##writew_linear(addr, val, svga);                  \
                return 0;                                                \
            case 6:                                                      \
                prefix##writel_linear(addr, val, svga);                  \
                return 0;                                                \
            case 7:                                                      \
                return prefix##read(addr, svga);                         \
            case 8:                                                      \
                return prefix##readw(addr, svga);                        \
            case 9:                                                      \
                return prefix##readl(addr, svga);                        \
            case 10:                                                     \
                return prefix##read_linear(addr, svga);                  \
            case 11:                                                     \
                return prefix##readb_linear(addr, svga);                 \
            case 12:                                                     \
                return prefix##readw_linear(addr, svga);                 \
            default:                                                     \
                return prefix##readl_linear(addr, svga);                 \
        }                                                                \
    }

ACCESS_FUNC(access_ref, ref_svga_)
ACCESS_FUNC(access_cur, svga_)

/* An aligned write as compiled code makes it, in C: see build_store_vga() in
   the code generators. Returns 0 if vga_window does not take it. */
static int
window_write(uint32_t addr, uint32_t val, int size)
{
    uint32_t offset = addr - 0xa0000;

    if (offset >= vga_window.len)
        return 0;

    offset += 3 * (offset & vga_window.spread);
    cycles -= vga_window.charge[size >> 1];
    vga_window.changed[offset >> 12] = vga_window.frames;
    for (int i = 0; i < size; i++)
        vga_window.vram[offset + ((vga_window.spread & 1) ? (i * 4) : i)] = val >> (i * 8);
    return 1;
}

static int
calls_differ(void)
{
    return (calls[REF].n != calls[CUR].n) || memcmp(calls[REF].calls, calls[CUR].calls, calls[REF].n * sizeof(call_t));
}

/* With 8-byte addressing and 4-byte latches, the plane mask can be non-zero
   and still select none of the planes in use. Such a write changes nothing.
   It used to count the zeros of an empty mask and run off the end of an
   array on the stack. */
static int
run_empty_mask(void)
{
    svga_t *svga = &card[CUR];

    fill_vram();
    rng = case_seed(0);
    random_memory_state(svga);
    svga->miscout           = 0x23;
    svga->gdcreg[6]         = 0x05;
    svga->vram_max          = 1 << 18;
    svga->vram_mask         = svga->vram_max - 1;
    svga->decode_mask       = 0x7fffff;
    svga->translate_address = NULL;
    svga->write_bank        = 0;
    svga->fast              = 0;

    for (int ext = 0; ext < 2; ext++) {
        svga->adv_flags  = FLAG_ADDR_BY8 | (ext ? FLAG_EXT_WRITE : 0);
        svga->seqregs[2] = ext ? 0x0f : 0xf0;
        for (int mode = 0; mode < 4; mode++) {
            for (int rop = 0; rop < 0x20; rop += 0x08) {
                svga->writemode = mode;
                svga->gdcreg[1] = 0x0f;
                svga->gdcreg[3] = rop;
                svga->gdcreg[8] = 0x3c;
                for (uint32_t addr = 0xa0000; addr < 0xa0040; addr++)
                    svga_write(addr, 0xa5, svga);
                if ((svga->gdcreg[8] != 0x3c) || memcmp(vram[REF], vram[CUR], MAX_VRAM + SPARE_VRAM)) {
                    printf("FAIL a write with no plane selected changed something (mode %d, operation %02x, ext_write %d)\n", mode, rop, ext);
                    return 1;
                }
            }
        }
    }
    printf("ok   writes with no plane selected\n");
    return 0;
}

static int
run_memory(void)
{
    static const device_t      info = { 0 };
    static svga_t              unused;
    static const mem_mapping_t map = { .write_b = svga_write, .write_w = svga_writew, .write_l = svga_writel, .priv = &card[CUR] };

    int count[ACCESSES] = { 0 };
    int wrote           = 0;
    int direct          = 0;

    fill_vram();
    svga_init(&info, &unused, NULL, 1 << 16, NULL, NULL, NULL, NULL, NULL); /* sets vga_window.set */

    for (int n = 0; n < cases; n++) {
        const svga_t *s      = &card[REF];
        const int     window = (n & 3) == 3; /* writes go through vga_window if it takes them */
        size_t        used;
        size_t        pages;

        for (int c = 0; c < 2; c++) {
            rng = case_seed(n);
            random_memory_state(&card[c]);
            if (window)
                make_window_state(&card[c]);
        }
        vga_window_drop();
        if (window)
            vga_window.set(&map);
        used  = s->vram_max + SPARE_VRAM;
        pages = (s->vram_max >> 12) + 1;
        for (int c = 0; c < 2; c++)
            memset(changed[c], 0, pages);

        for (int i = 0; i < 8; i++) {
            const int op  = RND(window ? 3 : ACCESSES);
            uint32_t  val = RND32();
            uint32_t  addr;
            uint32_t  ret[2] = { 0 };
            int       cost[2];

            if (window)
                addr = 0xa0000 + (RND(ONE_IN(4) ? 0x20000 : 0x10000) & -accesses[op].width);
            else if (!accesses[op].linear)
                addr = 0xa0000 + RND(0x20000);
            else if (ONE_IN(4)) /* around the end of memory, in each layout */
                addr = (s->vram_max >> RND(5)) - 8 + RND(16);
            else
                addr = RND(s->vram_max);
            if (ONE_IN(4))
                val = (val & 1) ? 0xffffffff : 0;

            for (int c = 0; c < 2; c++) {
                calls[c].n = 0;
                call_log   = &calls[c];
                cycles     = 1000;
                if ((c == CUR) && window_write(addr, val, accesses[op].width))
                    direct++;
                else
                    ret[c] = (c == REF) ? access_ref(op, addr, val, &card[c]) : access_cur(op, addr, val, &card[c]);
                cost[c] = 1000 - cycles;
            }
            call_log = NULL;
            count[op]++;

            const int expected = expected_cost(s, op, cost[REF]);
            if ((ret[REF] == ret[CUR]) && (expected == cost[CUR]) && !calls_differ() && !memcmp(changed[REF], changed[CUR], pages) &&
                !memcmp(vram[REF], vram[CUR], used) && (card_diff() == SAME))
                continue;

            printf("FAIL %s(%08x, %08x), access %d of case %d of seed %" PRIu64 "\n", accesses[op].name, addr, val, i, n, seed);
            if (vga_window.len)
                printf("  vga_window was set, spread %x, write_bank %x\n", vga_window.spread, s->write_bank);
            if (ret[REF] != ret[CUR])
                printf("  read %08x instead of %08x\n", ret[CUR], ret[REF]);
            if (expected != cost[CUR])
                printf("  took %d cycles instead of %d\n", cost[CUR], expected);
            if (calls_differ())
                printf("  made other calls to the card or the XGA (%d instead of %d)\n", calls[CUR].n, calls[REF].n);
            for (size_t k = 0; k < pages; k++) {
                if (changed[REF][k] != changed[CUR][k]) {
                    printf("  changedvram[%x] is %02x instead of %02x\n", (unsigned) k, changed[CUR][k], changed[REF][k]);
                    break;
                }
            }
            for (size_t k = 0; k < used; k++) {
                if (vram[REF][k] != vram[CUR][k]) {
                    printf("  vram[%x] is %02x instead of %02x\n", (unsigned) k, vram[CUR][k], vram[REF][k]);
                    break;
                }
            }
            report_card_diff();
            printf("  writemode %d, readmode %d, adv_flags %x, chain4 %d, packed_chain4 %d, force_old_addr %d, fb_only %d, chain2 %d/%d,\n"
                   "  fast %d, writemask %02x, seq2 %02x, gdc0 %02x, gdc1 %02x, gdc3 %02x, gdc4 %02x, gdc6 %02x, gdc8 %02x,\n"
                   "  set_reset_disabled %d, vram_max %x, vram_mask %x, decode_mask %x, translator %d, latch %016" PRIx64 "\n",
                   s->writemode, s->readmode, s->adv_flags, s->chain4, s->packed_chain4, s->force_old_addr, s->fb_only,
                   s->chain2_write, s->chain2_read, s->fast, s->writemask, s->seqregs[2], s->gdcreg[0], s->gdcreg[1],
                   s->gdcreg[3], s->gdcreg[4], s->gdcreg[6], s->gdcreg[8], s->set_reset_disabled, s->vram_max, s->vram_mask,
                   s->decode_mask, s->translate_address != NULL, s->latch.q);
            return 1;
        }

        for (size_t k = 0; k < pages; k++) {
            if (changed[REF][k]) {
                wrote++;
                break;
            }
        }
    }

    for (int op = 0; op < ACCESSES; op++)
        printf("ok   %-34s %d accesses\n", accesses[op].name, count[op]);

    printf("ok   %d writes were made through vga_window\n", direct);
    if (!direct && (cases >= 1000)) {
        printf("FAIL no write goes through vga_window\n");
        return 1;
    }
    printf("     %d of %d states had a write that reached display memory\n", wrote, cases);
    if (wrote < cases / 2) {
        printf("FAIL too few writes reach display memory\n");
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------------ */

/* PS/2 Model 30 286 observations, independent of the differential
   reference. Each pass writes four words before reading any of them. */
static int
run_ibm_aperture(svga_t *s)
{
    static const uint16_t words[2][4] = {
        { 0x1211, 0x2221, 0x3231, 0x4241 },
        { 0x5453, 0x6463, 0x7473, 0x8483 }
    };
    static const uint16_t expected[3][2][4] = {
        { { 0x3231, 0x4241, 0x3231, 0x4241 }, { 0x5453, 0x6463, 0x5453, 0x6463 } },
        { { 0x1211, 0x2221, 0x3231, 0x4241 }, { 0x5453, 0x6463, 0x7473, 0x8483 } },
        { { 0x1212, 0x2222, 0x3232, 0x4242 }, { 0x5454, 0x6464, 0x7474, 0x8484 } }
    };
    static const int result[16] = { 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 2 };

    s->writemask = 3;
    s->gdcreg[8] = 0xff;
    for (int n = 0; n < 16; n++) {
        s->miscout      = 0xc3 | ((n & 4) << 3);
        s->seqregs[4]   = ((n & 1) << 1) | ((n & 8) >> 1);
        s->gdcreg[6]    = 1 | (n & 2);
        s->chain2_write = s->chain2_read = !(n & 8);
        for (int pass = 0; pass < 2; pass++) {
            for (int i = 0; i < 4; i++) {
                int page = pass ? 3 - i : i;
                svga_writew(0xa0000 + page * 0x8000, words[pass][page], s);
            }
            for (int page = 0; page < 4; page++) {
                uint32_t addr = 0xa0000 + page * 0x8000;
                uint16_t want = expected[result[n]][pass][page];
                uint16_t got  = svga_readw(addr, s);
                if (got != want) {
                    printf("FAIL IBM VGA case %d pass %d at %05x: got %04x, expected %04x\n", n, pass, addr, got, want);
                    return 1;
                }
                for (int i = 0; i < 2; i++) {
                    uint8_t *ptr = svga_debug_ptr_common(addr + i, 0, 0, s);
                    if (!ptr || *ptr != (uint8_t) (want >> (8 * i))) {
                        printf("FAIL IBM VGA memory viewer at %05x in case %d\n", addr + i, n);
                        return 1;
                    }
                }
            }
        }
        for (int i = 0; i < 4; i++)
            svga_write(0xa0000 + i * 0x4000, 0x91 + i, s);
        for (int i = 0; i < 4; i++) {
            if (svga_read(0xa0000 + i * 0x4000, s) != 0x91 + i) {
                printf("FAIL IBM VGA 16 KiB stride in case %d\n", n);
                return 1;
            }
        }
    }
    /* Derived consistency checks. A read from the upper page must load
       that page's latches. With map 1 selected, A16 is not decoded and
       the page select replaces A0, also for sequential accesses: both
       bytes of a word go to the same place. */
    s->chain2_read = s->chain2_write = 1;
    svga_write(0xb0000, 0xab, s);
    svga_write(0xb0001, 0xcd, s);
    svga_read(0xb0001, s);
    if (s->latch.b[0] != 0xab || s->latch.b[1] != 0xcd) {
        printf("FAIL IBM VGA upper page latches\n");
        return 1;
    }
    s->chain2_read = s->chain2_write = 0;
    s->gdcreg[6] = 7;
    svga_writew(0xa0000, 0x4321, s);
    if (svga_readw(0xa0000, s) != 0x4343 || svga_read(0xb0000, s) != 0xff) {
        printf("FAIL IBM VGA 64 KiB aperture\n");
        return 1;
    }
    printf("ok   IBM VGA 128 KiB aperture, 16 configurations\n");
    return 0;
}

static int
run_ibm_shifter(svga_t *s)
{
    /* Two consecutive fetches. The boundary before 34h checks that
       the sliding-pair model carries the previous nibble across loads. */
    static const uint8_t input[] = { 0x11, 0x11, 0x22, 0x12, 0x34, 0x12, 0x12, 0x21 };
    static const uint8_t dots[]  = { 0x01, 0x11, 0x11, 0x11, 0x12, 0x22, 0x21, 0x12,
                                     0x23, 0x34, 0x41, 0x12, 0x21, 0x12, 0x22, 0x21 };

    /* The palette of the BIOS, which changes nothing in 256-color modes. */
    for (int i = 0; i < 16; i++)
        s->attrregs[i] = i;
    s->gdcreg[5]    = 0x40;
    s->gdcreg[6]    = 5;
    s->crtc[0x17]   = 0x43;
    s->plane_mask   = 15;
    s->dac_mask     = 0xff;
    s->hdisp        = 15;
    s->fullchange   = 1;
    svga_recalc_remap_func(s);
    memcpy(s->vram, input, sizeof(input));
    svga_render_8bpp_highres(s);
    for (size_t i = 0; i < sizeof(dots); i++) {
        if (s->monitor->target_buffer->line[0][i] != s->map8[dots[i]]) {
            printf("FAIL IBM VGA nibble shift at dot %zu\n", i);
            return 1;
        }
    }
    if (s->memaddr != 8) {
        printf("FAIL IBM VGA fetch count\n");
        return 1;
    }
    /* High-res output can also result from disabling pixel doubling.
       Keep byte indices if AC10.6 is set. */
    s->attrregs[0x10] = 0x40;
    s->memaddr        = 0;
    s->hdisp          = 7;
    svga_render_8bpp_highres(s);
    for (size_t i = 0; i < sizeof(input); i++) {
        if (s->monitor->target_buffer->line[0][i] != s->map8[input[i]]) {
            printf("FAIL IBM VGA byte mode at pixel %zu\n", i);
            return 1;
        }
    }
    printf("ok   IBM VGA nibble shift\n");
    return 0;
}

static int
run_3da_delay(svga_t *s)
{
    static const video_timings_t desc_isa = { .type = VIDEO_ISA };
    static const video_timings_t desc_mca = { .type = VIDEO_MCA };
    static const video_timings_t desc_bus = { .type = VIDEO_BUS };
    static const video_timings_t desc_pci = { .type = VIDEO_PCI };
    static const video_timings_t desc_agp = { .type = VIDEO_AGP };
    const struct {
        const char            *name;
        int                    mach;
        int                    cpu386;
        const video_timings_t *desc;
        int                    expected;
    } cases[] = {
        { "AT 286 ISA",    0, 0, &desc_isa, 0 },
        { "AT 286 PCI",    0, 0, &desc_pci, 0 },
        { "MCA 286 ISA",   1, 0, &desc_isa, 24 * 8 },
        { "AT 386 NULL",   0, 1, NULL,      24 * 8 },
        { "AT 386 ISA",    0, 1, &desc_isa, 24 * 8 },
        { "AT 386 MCA",    0, 1, &desc_mca, 24 * 8 },
        { "AT 386 BUS",    0, 1, &desc_bus, 6 * 20 },
        { "AT 386 PCI",    0, 1, &desc_pci, 6 * 20 },
        { "AT 386 AGP",    0, 1, &desc_agp, 6 * 20 },
    };
    const int              saved_machine    = machine;
    const int              saved_is386      = is386;
    const double           saved_isa_timing = isa_timing;
    const double           saved_bus_timing = bus_timing;
    const double           saved_pci_timing = pci_timing;
    const int              saved_cycles     = cycles;
    const video_timings_t *saved_desc       = s->timing.desc;
    int                    failed           = 0;

    isa_timing = 24.0;
    bus_timing = 6.0;
    pci_timing = 6.0;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        machine       = cases[i].mach;
        is386         = cases[i].cpu386;
        s->timing.desc = cases[i].desc;
        cycles        = 10000;
        (void) svga_in(0x3da, s);
        const int delta = 10000 - cycles;
        if (delta != cases[i].expected) {
            printf("FAIL 3DA delay %s: got %d cycles, expected %d\n",
                   cases[i].name, delta, cases[i].expected);
            failed++;
        }
    }

    machine       = saved_machine;
    is386         = saved_is386;
    isa_timing    = saved_isa_timing;
    bus_timing    = saved_bus_timing;
    pci_timing    = saved_pci_timing;
    cycles        = saved_cycles;
    s->timing.desc = saved_desc;

    if (!failed)
        printf("ok   3DA delay, %zu configurations\n", sizeof(cases) / sizeof(cases[0]));
    return failed;
}

int
main(int argc, char **argv)
{
    int do_render = 1;
    int do_memory = 1;
    int failed    = 0;
    int ibm_vga   = 0;
    int delay_3da = 0;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--render"))
            do_memory = 0;
        else if (!strcmp(argv[i], "--ibm-vga"))
            ibm_vga = 1;
        else if (!strcmp(argv[i], "--3da-delay"))
            delay_3da = 1;
        else if (!strcmp(argv[i], "--memory"))
            do_render = 0;
        else if (!strcmp(argv[i], "--cases") && (i + 1 < argc))
            cases = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--seed") && (i + 1 < argc))
            seed = strtoull(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--only") && (i + 1 < argc))
            only = argv[++i];
        else {
            printf("Usage: %s [--render | --memory | --ibm-vga | --3da-delay] [--cases n] [--seed n] [--only renderer]\n", argv[0]);
            return 2;
        }
    }

    if (cases < 1) {
        printf("--cases must be at least 1\n");
        return 2;
    }
    if (only) {
        int known = 0;

        for (size_t i = 0; i < sizeof(renderers) / sizeof(renderers[0]); i++)
            known |= !strcmp(only, renderers[i].name);
        if (!known) {
            printf("No renderer is called %s\n", only);
            return 2;
        }
        do_memory = 0;
    }

    stubs_init(0x5eed);

    sentinel = need(malloc(3 * ROW_PIXELS * sizeof(uint32_t)));
    for (int i = 0; i < 3 * ROW_PIXELS; i++)
        sentinel[i] = 0x5a000000 | i;

    for (int c = 0; c < 2; c++) {
        vram[c]    = need(calloc(MAX_VRAM + SPARE_VRAM, 1));
        changed[c] = need(calloc((MAX_VRAM >> 12) + SPARE_PAGES, 1));
        /* One line more than there are: a renderer may write before the
           start of the first one when it moves a short line to the left. */
        bitmap[c].dat = need(calloc((ROWS + 1) * ROW_PIXELS, sizeof(uint32_t)));
        bitmap[c].w   = ROW_PIXELS;
        bitmap[c].h   = ROWS;
        for (int i = 0; i < ROWS; i++)
            bitmap[c].line[i] = bitmap[c].dat + (i + 1) * ROW_PIXELS;

        monitor[c].target_buffer = &bitmap[c];
        card[c].monitor          = &monitor[c];
        card[c].vram             = vram[c];
        card[c].changedvram      = changed[c];
        card[c].map8             = card[c].pallook;
        rng                      = case_seed(0);
        for (int i = 0; i < 512; i++)
            card[c].pallook[i] = RND32();
    }

    if (delay_3da)
        return run_3da_delay(&card[CUR]) != 0;

    if (ibm_vga) {
        svga_t *s = &card[CUR];

        s->ibm_vga           = 1;
        s->vga_rules         = VGA_RULES_IBM;
        s->vram_max          = 1 << 18;
        s->vram_display_mask = s->vram_mask = s->vram_max - 1;
        s->decode_mask       = 0x7fffff;
        failed += run_ibm_aperture(s);
        failed += run_ibm_shifter(s);
        return failed != 0;
    }

    if (do_render)
        failed += run_renderers();
    if (do_memory) {
        /* First, as it leaves the two cards in different states. */
        failed += run_empty_mask();
        failed += run_memory();
    }

    printf("%s\n", failed ? "FAILED" : "All SVGA core checks passed.");
    return failed != 0;
}
