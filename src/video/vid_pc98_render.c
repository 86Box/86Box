/* NEC PC-98 display composition, raster timing and frame presentation. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/mem.h>
#include <86box/pic.h>
#include <86box/rom.h>
#include <86box/pc98_log.h>
#include <86box/pc98_rom.h>
#include <86box/timer.h>
#include <86box/vid_cga.h>
#include <86box/vid_pc98.h>
#include <86box/video.h>
#include <86box/ui.h>
#include "vid_pc98_internal.h"

static uint32_t
pc98_digital_rgb(unsigned color)
{
    const uint8_t b = (color & 1u) ? 0xffu : 0u;
    const uint8_t r = (color & 2u) ? 0xffu : 0u;
    const uint8_t g = (color & 4u) ? 0xffu : 0u;
    return makecol(r, g, b);
}

static uint32_t
pc98_graphics_rgb(const pc98_video_t *v, unsigned pen)
{
    if (v->ex_video_ff[0]) {
        const uint8_t *rgb = v->analog_palette[pen & 0x0fu];
        return makecol((uint8_t) (rgb[0] * 0x11u),
                       (uint8_t) (rgb[1] * 0x11u),
                       (uint8_t) (rgb[2] * 0x11u));
    }

    return pc98_digital_rgb(pc98_video_digital_color(v, pen));
}

static uint8_t
pc98_semigraphics_bits(uint8_t tile, unsigned line, unsigned char_size)
{
    uint8_t        bits = 0;
    const unsigned tall = (char_size == 16u);

    for (unsigned sx = 0; sx < 8u; sx++) {
        unsigned gfx_bit = sx & 4u;
        gfx_bit += (line & (2u << tall)) >> (1u + tall);
        gfx_bit += (line & (4u << tall)) >> (1u + tall);
        if ((tile >> gfx_bit) & 1u)
            bits |= (uint8_t) (0x80u >> sx);
    }
    return bits;
}

static int
pc98_cursor_phase(const pc98_86box_t *d, const upd7220_t *g)
{
    if (!g->dc)
        return 0;
    if (g->sc)
        return 1;

    /* uPD7220 CCHAR defines cursor on-time and off-time as 2*BR frames.
     * BR=0 is treated as the shortest useful rate rather than divide-by-zero. */
    unsigned br   = g->br ? g->br : 1u;
    unsigned span = 2u * br;
    return ((d->frame_no / span) & 1u) == 0u;
}

static int
pc98_attribute_blink_off(const pc98_86box_t *d, const upd7220_t *g)
{
    unsigned br     = g->br ? g->br : 1u;
    unsigned period = 8u * br;
    unsigned phase  = d->frame_no % period;

    /* Attribute blink is half the cursor rate with a 3/4-on, 1/4-off duty. */
    return phase >= 6u * br;
}

/* Cosmetic option, like NP2's skipline revision: draw the rasters hidden by
 * the 200-line flip-flop at reduced brightness instead of leaving them black. */
static inline uint32_t
pc98_scale_rgb(uint32_t rgb, unsigned level)
{
    const uint32_t rb = (((rgb & 0x00ff00ffu) * level) >> 8) & 0x00ff00ffu;
    const uint32_t g  = (((rgb & 0x0000ff00u) * level) >> 8) & 0x0000ff00u;

    return (rgb & 0xff000000u) | rb | g;
}

static void
pc98_render_graphics(pc98_86box_t *d, unsigned first, unsigned last)
{
    const unsigned   oy           = d->layout.graph_dy;
    const unsigned   ox           = d->layout.graph_dx;
    const unsigned   width        = d->layout.width;
    pc98_video_t    *v            = &d->core;
    const upd7220_t *g            = &v->graph_gdc;
    const unsigned   lr           = g->lr ? g->lr : 1u;
    const unsigned   zoom         = (unsigned) g->disp + 1u;
    const unsigned   interlace    = ((g->mode & 0x09u) == 0x09u) ? 1u : 0u;
    const unsigned   display_mode = g->mode & 0x22u;
    const int        mixed_mode   = (display_mode == 0x00u);
    const int        bitmap_mode  = (display_mode == 0x02u);
    const int        hide_odd     = v->video_ff[4] && lr > 1u;
    /* linear_graphics pairs frame buffer rows; an odd layer offset would
     * pair the wrong lines. */
    const bool       interpolate  = d->linear_graphics && lr == 2u && !(g->mode & 0x08u) && zoom == 1u && !(oy & 1u);
    const unsigned   active_lines = g->al ? ((unsigned) g->al << interlace) : 400u;
    unsigned         back_y       = 0;

    if (!g->de || (!mixed_mode && !bitmap_mode))
        return;

    /* Each of the four GDC areas has its own start address, length, memory
     * increment and pitch mode. In mixed mode, IM selects bitmap areas and
     * bitmap memory advances once per scanline. */
    for (unsigned part = 0; part < 4u && back_y < last; part++) {
        upd7220_partition_t area;
        upd7220_get_graphics_partition(g, part, &area);

        /* The GDC exposes only three bitmap areas in mixed mode.  Area four
         * may still be text there; the area limit applies when IM selects
         * bitmap data, matching the controller's update path. */
        if (mixed_mode && area.im && part >= 3u)
            break;

        /* Every area paints from bitmap memory.  In graphics mode the
         * uPD7220A datasheet requires IM=0 in every area, and the PC-98 BIOS
         * programs it that way.  In mixed mode an IM=0 area is a character
         * area, but the graphics GDC has no character generator: the board
         * still reads G-VRAM at the address the GDC puts out (Plamo Linux's
         * egcfb console runs in mixed mode with IM=0). */
        unsigned lines = area.len ? area.len : 0x400u;
        if (interlace)
            lines <<= 1;

        /* With IM set the GDC advances its display address every other
         * display cycle (uPD7220A datasheet, PRAM byte 3), so the area
         * fetches AW/2 words per line at half the pitch.  Mixed mode uses
         * the halved pitch and width for every area, as before; the egcfb
         * console needs it to fill 400 lines instead of repeating every
         * 200.  MAME uses the same rule. */
        const unsigned pitch_shift = bitmap_mode ? area.im : 1u;
        unsigned       addr_pitch  = g->pitch >> pitch_shift;
        if (!addr_pitch)
            addr_pitch = 40u;
        unsigned width_words = g->aw ? (g->aw >> pitch_shift) : 40u;
        if (width_words > 40u)
            width_words = 40u;

        unsigned start = first > back_y ? (first - back_y) / zoom : 0u;
        for (unsigned y = start; y < lines && back_y + y * zoom < last; y++) {
            const unsigned y_divisor = mixed_mode ? 1u : lr;
            const uint32_t line_addr = (area.sad & 0x3ffffu) + (y / y_divisor) * addr_pitch;
            for (unsigned z = 0; z < zoom; z++) {
                /* Rows count from this GDC's first active line; oy places
                 * that line in the frame buffer (see pc98_layout). */
                const unsigned src_y = back_y + y * zoom + z;
                if (src_y < first || src_y >= last || src_y >= active_lines)
                    continue;
                /* Frame buffer row: the layer starts oy rows down. */
                const unsigned dst_y = src_y + oy;
                if (dst_y >= PC98_MAX_LINES)
                    continue;
                /* The PC-98 200-line flip-flop blanks odd graphics rasters;
                   the odd-raster brightness option dims them.
                   The text layer is rendered independently. */
                const int dim = hide_odd && (src_y & 1u);
                if (interpolate && (dst_y & 1u) && (dim || (!mixed_mode && (y & 1u)))) {
                    d->linear_rows[dst_y] = 1;
                    continue;
                }
                if (dim && !d->odd_line_level)
                    continue;

                for (unsigned w = 0; w < width_words; w++) {
                    /* The display address counts on across the whole line; PITCH
                     * only sets where the next line starts, so a pitch narrower
                     * than AW runs into the following line's data.  Each plane
                     * is a 32 KB window, so the word address wraps at 16384
                     * words (14 bits), not at the 16000-word picture. */
                    const uint32_t wa = (line_addr + (area.wd + 1u) * w) & 0x3fffu;
                    const uint16_t pb = v->gvram[v->display_page & 1][PC98_PLANE_B][wa];
                    const uint16_t pr = v->gvram[v->display_page & 1][PC98_PLANE_R][wa];
                    const uint16_t pg = v->gvram[v->display_page & 1][PC98_PLANE_G][wa];
                    const uint16_t pi = v->gvram[v->display_page & 1][PC98_PLANE_E][wa];
                    for (unsigned bit = 0; bit < 16; bit++) {
                        const unsigned x = w * 16u + bit + ox;
                        if (x >= width)
                            break;
                        unsigned pen = ((pb >> bit) & 1u) | (((pr >> bit) & 1u) << 1) | (((pg >> bit) & 1u) << 2);
                        if (v->ex_video_ff[0])
                            pen |= ((pi >> bit) & 1u) << 3;
                        uint32_t rgb = pc98_graphics_rgb(v, pen);
                        if (dim)
                            rgb = pc98_scale_rgb(rgb, d->odd_line_level);
                        d->monitor->target_buffer->line[dst_y][x] = rgb;
                    }
                }
                if (interpolate && !(dst_y & 1u)) {
                    memcpy(d->linear_graphics[dst_y / 2u], d->monitor->target_buffer->line[dst_y], sizeof(*d->linear_graphics));
                    d->linear_rows[dst_y] = 1;
                }
            }
        }

        back_y += lines * zoom;
    }
}

static void
pc98_render_text_scanline(pc98_86box_t *d, const upd7220_t *g,
                          uint32_t base,
                          unsigned pitch, unsigned widthmul,
                          unsigned lr, unsigned char_size,
                          unsigned sy, unsigned y,
                          int cursor_on, int blink_off)
{
    const unsigned ox             = d->layout.text_dx;
    const unsigned width          = d->layout.width;
    pc98_video_t  *v              = &d->core;
    const int      pc9821_cg      = pc98_has(v->model, PC98_FEAT_9821_CG);
    unsigned       last_underline = 0;
    unsigned       right_pending  = 0;
    uint16_t       last_pcg       = 0xffffu;

    if (pc9821_cg) {
        v->cg_columns    = (uint8_t) pitch;
        v->cg_line_start = g->bus_hclock;
    }

    for (unsigned col = 0; col < pitch;) {
        const uint32_t ta         = (base + col * widthmul) & 0x0fffu;
        const uint16_t tw         = v->tvram[ta];
        const uint8_t  lo         = (uint8_t) tw;
        const uint8_t  hi         = (uint8_t) (tw >> 8);
        unsigned       halves     = 1;
        unsigned       first_half = 0;

        if (!hi) {
            right_pending = 0;
            last_pcg      = 0xffffu;
        } else if (pc9821_cg) {
            /* PC-9821 V200 (JIS98): a split glyph selects the next
             * splittable cell's right half, even across fullwidth pairs.
             * A forced pair uses both attributes but only its first code.
             * Rows 09h-0Bh consume a pending half without starting one. */
            const unsigned ku = lo & 0x7fu;
            if ((ku >= 0x08u && ku <= 0x0fu) || ku >= 0x56u) {
                first_half    = right_pending;
                right_pending = (ku >= 0x09u && ku <= 0x0bu) ? 0 : !first_half;
            } else {
                halves = 2;
            }
        } else {
            /* Keep the VX/DA pairing rule for adjacent identical gaiji. */
            const uint16_t code = pc98_text_kanji_code(tw);
            if ((code & 0x7e00u) == 0x5600u) {
                first_half = last_pcg == code;
                last_pcg   = first_half ? 0xffffu : code;
            } else {
                halves   = (code & 0x7c00u) == 0x0800u ? 1 : 2;
                last_pcg = 0xffffu;
            }
        }

        for (unsigned half = 0; half < halves && col + half < pitch; half++) {
            uint32_t attr_addr    = ((ta + half) & 0x0fffu) | 0x1000u;
            uint8_t  attr         = (uint8_t) v->tvram[attr_addr];
            unsigned color        = (attr >> 5) & 7u;
            unsigned reverse      = !!(attr & 0x04u);
            unsigned underline    = !!(attr & 0x08u);
            unsigned hidden       = !(attr & 0x01u);
            unsigned blink        = !!(attr & 0x02u) && blink_off;
            unsigned vline        = !v->video_ff[0] && !!(attr & 0x10u);
            unsigned semigraphics = v->video_ff[0] && !!(attr & 0x10u) && !hi;
            unsigned cursor_here  = cursor_on && (((g->ead & 0x0fffu) == ta) || (halves == 2u && ((g->ead + 1u) & 0x0fffu) == ta));

            uint8_t bits = 0;

            /* JIS98 page 1: row 58h displays blank on the V200 even if the
             * font dump captured nonzero data from the display bus there. */
            if (sy < (hi ? 16u : char_size) && !(pc9821_cg && hi && (lo & 0x7f) == 0x58))
                bits = pc98_text_glyph_row(v, tw, sy, first_half + half, lr);
            if (pc9821_cg)
                v->cg_scan[col + half] = bits;

            if (hidden)
                bits = 0;
            else if (semigraphics)
                bits = pc98_semigraphics_bits(lo, sy, char_size);

            if (sy == lr - 1u) {
                if (underline)
                    bits = 0x0fu;
                if (last_underline)
                    bits |= 0xf0u;
            }
            if (vline)
                bits |= 0x08u;

            if (cursor_here && sy >= g->ctop && sy <= g->cbot)
                bits ^= 0xffu;
            if (blink)
                bits = 0;
            if (reverse)
                bits ^= 0xffu;

            for (unsigned sx = 0; sx < 8u; sx++) {
                if (!(bits & (0x80u >> sx)))
                    continue;
                const unsigned x = ((col + half) * 8u + sx) * widthmul + ox;
                if (x >= width)
                    continue;
                d->monitor->target_buffer->line[y][x] = pc98_digital_rgb(color);
                if (widthmul == 2u && x + 1u < width)
                    d->monitor->target_buffer->line[y][x + 1u] = pc98_digital_rgb(color);
            }
            last_underline = underline;
        }
        col += halves;
    }
}

static void
pc98_render_text(pc98_86box_t *d, const upd7220_t *g,
                 unsigned first, unsigned last)
{
    const unsigned oy = d->layout.text_dy;
    pc98_video_t *v = &d->core;
    unsigned      pitch, lr, widthmul, char_size;
    const int     cursor_on = pc98_cursor_phase(d, g);
    const int     blink_off = pc98_attribute_blink_off(d, g);
    unsigned      back_y    = 0;

    if (!g->de || !v->font_rom)
        return;
    pitch = g->pitch ? g->pitch : PC98_TEXT_COLUMNS;
    if (pitch > PC98_TEXT_COLUMNS)
        pitch = PC98_TEXT_COLUMNS;
    lr = g->lr ? g->lr : 16u;
    if (lr > 32u)
        lr = 32u;
    widthmul  = v->video_ff[2] ? 2u : 1u;
    char_size = v->video_ff[3] ? 16u : 8u;
    if (!v->video_ff[3] && lr >= 16u)
        char_size = 16u;

    /* 76h is a four-bit scanline offset (0..15); 78h is the two's-complement
     * top text row and 7Ah stores the scroll-window height minus one. */
    const unsigned scroll       = v->txt_scroll[3] & 0x0fu;
    const unsigned scroll_start = (32u - v->txt_scroll[4]) & 0x1fu;
    unsigned       scroll_rows  = (unsigned) v->txt_scroll[5] + 1u;
    if (scroll_rows > 32u)
        scroll_rows = 32u;

    for (unsigned part = 0; part < 4u && back_y < last; part++) {
        upd7220_partition_t area;
        upd7220_get_text_partition(g, part, &area);
        /* PRAM LEN counts raster lines. Loading a new SAD does not restart
         * the character-row clock. Keep its partial-row phase, including
         * the smooth-scroll carry, across area boundaries. */
        unsigned start = first > back_y ? first - back_y : 0u;
        for (unsigned line = start; line < area.len && back_y + line < last; line++) {
            const unsigned y           = back_y + line;
            const unsigned display_row = y / lr;
            const int      in_scroll   = scroll && display_row >= scroll_start && display_row - scroll_start < scroll_rows;
            const unsigned source_line = (back_y % lr) + line + (in_scroll ? scroll : 0u);
            const uint32_t source_base = (area.sad + (source_line / lr) * pitch) & 0x0fffu;

            pc98_render_text_scanline(d, g, source_base, pitch, widthmul,
                                      lr, char_size, source_line % lr, y + oy,
                                      cursor_on, blink_off);
        }
        /* A zero-length text area is empty and introduces no gap. */
        back_y += area.len;
    }
}


static unsigned
pc98_active_width(const pc98_86box_t *d)
{
    return d->layout.width;
}

static unsigned
pc98_active_height(const pc98_86box_t *d)
{
    return d->layout.height;
}

static void
pc98_render_pegc_graphics(pc98_86box_t *d, const upd7220_t *g, unsigned first, unsigned last)
{
    const pc98_video_t *v     = &d->core;
    const unsigned      oy    = d->layout.graph_dy;
    const unsigned      ox    = d->layout.graph_dx;
    const unsigned      width = d->layout.width;
    if (!g->de)
        return;

    const bool     boundary_512k = (v->ex_video_ff[0x34] != 0);
    const uint32_t page_base     = boundary_512k ? 0u : ((uint32_t) (v->display_page & 1u) * 0x40000u);
    const uint32_t page_mask     = boundary_512k ? 0x7ffffu : 0x3ffffu;
    unsigned       pitch_8px     = g->pitch ? g->pitch : (v->graph_clock_fast ? 80u : 40u);
    if (!v->graph_clock_fast)
        pitch_8px <<= 1;
    pitch_8px &= 0xfeu;
    if (!pitch_8px)
        pitch_8px = 80u;

    unsigned back_y = 0u;
    for (unsigned part = 0; part < 4u && back_y < last; part++) {
        upd7220_partition_t area;
        upd7220_get_graphics_partition(g, part, &area);
        const unsigned lines   = area.len ? area.len : (part == 0u ? last : 0u);
        const uint32_t vad_8px = ((uint32_t) area.sad << 1) & (boundary_512k ? 0xffffu : 0x7fffu);

        const unsigned start = (first > back_y) ? (first - back_y) : 0u;
        for (unsigned line = start; line < lines && back_y + line < last; line++) {
            const unsigned y       = back_y + line + oy;
            if (y >= PC98_MAX_LINES || (int) y >= d->monitor->target_buffer->h)
                break;
            const uint32_t row_off = (vad_8px + line * pitch_8px) << 3;
            uint32_t      *dst     = d->monitor->target_buffer->line[y];
            for (unsigned x = 0; x < 640u; x++) {
                const unsigned dx = x + ox;
                if (dx >= width)
                    break;
                const uint8_t pen = v->ext_gvram[page_base + ((row_off + x) & page_mask)];
                dst[dx]           = makecol(v->pegc_palette[pen][0],
                                            v->pegc_palette[pen][1],
                                            v->pegc_palette[pen][2]);
            }
        }
        back_y += lines;
    }
}

static void
pc98_render_lines(pc98_86box_t *d, unsigned first, unsigned last)
{
    const unsigned disp_h = pc98_active_height(d);
    bitmap_t      *target = d->monitor->target_buffer;
    const unsigned max_y  = (target && (unsigned) target->h < disp_h) ? (unsigned) target->h : disp_h;
    if (!target || first >= max_y)
        return;
    if (last > max_y)
        last = max_y;
    for (unsigned y = first; y < last; y++) {
        memset(d->monitor->target_buffer->line[y], 0, PC98_MAX_WIDTH * sizeof(uint32_t));
        d->linear_rows[y] = 0;
    }

    if (d->core.video_ff[7] && !(d->core.dpms_ctrl & 0xc0u)) {
        const pc98_layout_t *layout = &d->layout;
        /* Each layer renders in its own line numbering; first/last are
         * frame buffer rows, so shift them by the layer's offset. */
        if (last > layout->graph_dy) {
            const unsigned gf = first > layout->graph_dy ? first - layout->graph_dy : 0u;
            const unsigned gl = last - layout->graph_dy;
            if (d->core.has_pegc && d->core.pegc_palette_active)
                pc98_render_pegc_graphics(d, &d->core.graph_gdc, gf, gl);
            else
                pc98_render_graphics(d, gf, gl);
        }
        if (last > layout->text_dy) {
            const unsigned tf = first > layout->text_dy ? first - layout->text_dy : 0u;
            unsigned       tl = last - layout->text_dy;
            /* The text GDC blanks after its own active lines. */
            if (layout->locked && tl > d->core.text_gdc.al)
                tl = d->core.text_gdc.al;
            if (tl > tf)
                pc98_render_text(d, &d->core.text_gdc, tf, tl);
        }
    }
}

static void
pc98_interpolate_rasters(pc98_86box_t *d)
{
    static const uint32_t black[PC98_MAX_WIDTH] = { 0 };

    const unsigned        height     = pc98_active_height(d);
    const unsigned        width      = pc98_active_width(d);

    for (unsigned y = 1; y < height; y += 2u) {
        if (!d->linear_rows[y])
            continue;

        const uint32_t *above = d->linear_rows[y - 1u] ? d->linear_graphics[y / 2u] : black;
        const uint32_t *below = y + 1u < height && d->linear_rows[y + 1u] ? d->linear_graphics[y / 2u + 1u] : black;
        uint32_t *dst = d->monitor->target_buffer->line[y];

        /* Text uses opaque pixels, including black. Only fill the graphics gaps. */
        for (unsigned x = 0; x < width; x++) {
            if (!dst[x])
                dst[x] = cga_interpolate_linear_pixel(above[x], below[x]) | 0xff000000u;
        }
    }
}

static int pc98_present_frame(pc98_86box_t *d);

static void
pc98_set_retrace(pc98_86box_t *d, int hblank)
{
    upd7220_set_retrace(&d->core.text_gdc, hblank, d->in_vsync, d->in_vblank[0]);
    upd7220_set_retrace(&d->core.graph_gdc, hblank, d->in_vsync, d->in_vblank[1]);
}

static void
pc98_begin_vsync(pc98_86box_t *d)
{
    d->in_vsync     = 1;
    d->in_vblank[0] = d->in_vblank[1] = 1;
    pc98_set_retrace(d, 0);
    /* CRTV fires once after power-on and once per reset write at 64h, as on
     * real hardware.
     *
     * Note: Touhou 1 (TH01) freezes at the stage intro on the VX and DA because
     * of this.  It reads glyphs with INT 18h AH=14h, and the BIOS then borrows
     * IRQ 2 without writing 64h again, so the game's own handler never runs
     * again to rearm it.  This is not an emulation bug, so do not raise IRQ 2
     * on every retrace to work around it: use the PC-9801BX4 or the PC-9821Xe10
     * for that game instead. */
    if (d->vrtc_armed) {
        d->vrtc_armed = 0;
        picint(1u << 2);
    }
}

/* JIS X 0208 row/cell to Shift JIS. */
static void
pc98_jis_to_sjis(uint8_t j1, uint8_t j2, uint8_t *s1, uint8_t *s2)
{
    *s1 = (uint8_t) (((j1 + 1u) >> 1) + ((j1 <= 0x5eu) ? 0x70u : 0xb0u));
    if (j1 & 1u)
        *s2 = (uint8_t) (j2 + ((j2 >= 0x60u) ? 0x20u : 0x1fu));
    else
        *s2 = (uint8_t) (j2 + 0x7eu);
}

/* The text screen as the CPU wrote it, for the automation socket: one byte
 * per cell, row by row, as Shift JIS (a full-width character gives its lead
 * byte in its left cell and its trail byte in the right one), and each cell's
 * attribute. Cells that have no Shift JIS form (half-width kanji rows, gaiji)
 * read as '?'. Reads the text RAM directly, so it has none of the side
 * effects of a CPU access (GDC bus arbitration). Returns 0 if no PC-98
 * display is active. */
int
pc98_video_text_screen(uint8_t *chars, uint8_t *attrs, int max_cols, int max_rows,
                       int *cols, int *rows, int *cur_row, int *cur_col)
{
    const pc98_86box_t *d = pc98_active_display();
    const pc98_video_t *v;
    const upd7220_t    *g;
    unsigned            pitch, lr, widthmul, nrows, back_y = 0, part = 0;
    upd7220_partition_t area;

    if (!d)
        return 0;
    v = &d->core;
    g = &v->text_gdc;

    pitch = g->pitch ? g->pitch : 80u;
    if (pitch > 80u)
        pitch = 80u;
    lr = g->lr ? g->lr : 16u;
    if (lr > 32u)
        lr = 32u;
    widthmul = v->video_ff[2] ? 2u : 1u;
    /* Only the text GDC's own active lines hold text rows. */
    nrows    = ((d->layout.locked && g->al) ? g->al : pc98_active_height(d)) / lr;
    if (pitch > (unsigned) max_cols)
        pitch = (unsigned) max_cols;
    if (nrows > (unsigned) max_rows)
        nrows = (unsigned) max_rows;

    *cols    = (int) pitch;
    *rows    = (int) nrows;
    *cur_row = -1;
    *cur_col = -1;

    upd7220_get_text_partition(g, 0, &area);
    for (unsigned r = 0; r < nrows; r++) {
        const unsigned y = r * lr;
        uint32_t       base;
        uint8_t       *c = chars + (r * max_cols);
        uint8_t       *a = attrs + (r * max_cols);

        /* The display area (scroll partition) this row starts in. */
        while ((y >= back_y + area.len) && (part < 3u)) {
            back_y += area.len;
            upd7220_get_text_partition(g, ++part, &area);
        }
        base = (area.sad + (((back_y % lr) + (y - back_y)) / lr) * pitch) & 0x0fffu;

        for (unsigned col = 0; col < pitch;) {
            const uint32_t ta = (base + col * widthmul) & 0x0fffu;
            const uint16_t tw = v->tvram[ta];
            const uint8_t  lo = (uint8_t) tw;
            const uint8_t  hi = (uint8_t) (tw >> 8);

            if (((g->ead & 0x0fffu) == ta) && (*cur_row < 0)) {
                *cur_row = (int) r;
                *cur_col = (int) col;
            }
            a[col] = (uint8_t) v->tvram[ta | 0x1000u];
            if (!hi) {
                c[col++] = lo;
                continue;
            }

            {
                const uint8_t  j1   = (uint8_t) ((lo & 0x7fu) + 0x20u);
                const uint8_t  j2   = hi & 0x7fu;
                const uint16_t code = (uint16_t) (((uint16_t) (lo & 0x7fu) << 8) | j2);

                if (((code & 0x7c00u) == 0x0800u) || ((code & 0x7e00u) == 0x5600u) ||
                    (j1 < 0x21u) || (j1 > 0x7eu) || (j2 < 0x21u) || (j2 > 0x7eu) || ((col + 1u) >= pitch)) {
                    /* Half-width rows, gaiji, or not a valid code. */
                    c[col++] = '?';
                    continue;
                }
                pc98_jis_to_sjis(j1, j2, &c[col], &c[col + 1u]);
                a[col + 1u] = (uint8_t) v->tvram[((ta + 1u) & 0x0fffu) | 0x1000u];
                col += 2u;
            }
        }
    }
    return 1;
}

static void
pc98_raster_limits(const pc98_86box_t *d, uint16_t *total_lines,
                   uint16_t *active_start, uint16_t *active_end,
                   uint16_t *vsync_start)
{
    const upd7220_t *g = &d->core.text_gdc;
    if (!g->al || !g->vs)
        g = &d->core.graph_gdc;
    else if (d->core.graph_gdc.de && d->core.graph_gdc.al && d->core.graph_gdc.vs &&
             d->core.graph_gdc.al > g->al)
        g = &d->core.graph_gdc;
    unsigned total  = (unsigned) g->vs + g->vbp + g->al + g->vfp;
    unsigned active = (unsigned) g->vbp + g->al;
    unsigned top    = g->vbp;

    if (!g->al || !g->vs || total <= active) {
        total        = PC98_DEFAULT_TOTAL_LINES;
        active       = PC98_DEFAULT_ACTIVE_END;
        top          = PC98_DEFAULT_ACTIVE_START;
        *vsync_start = (uint16_t) (total - PC98_DEFAULT_VSYNC_LINES);
    } else {
        *vsync_start = (uint16_t) (total - g->vs);
    }

    *total_lines  = (uint16_t) total;
    *active_start = (uint16_t) top;
    *active_end   = (uint16_t) active;
}

static unsigned
pc98_gdc_frame_lines(const upd7220_t *g)
{
    return (unsigned) g->vs + g->vbp + g->al + g->vfp;
}

static unsigned
pc98_gdc_line_cycles(const upd7220_t *g)
{
    return (unsigned) g->hs + g->hbp + g->aw + g->hfp;
}

/* Height of the shared-origin frame, used while the chips are not locked. */
static unsigned
pc98_unlocked_height(const pc98_86box_t *d)
{
    unsigned h = 0u;
    if (d->core.text_gdc.de && d->core.text_gdc.al)
        h = d->core.text_gdc.al;
    if (d->core.graph_gdc.de && d->core.graph_gdc.al) {
        const unsigned interlace = ((d->core.graph_gdc.mode & 0x09u) == 0x09u) ? 1u : 0u;
        const unsigned gh        = (unsigned) d->core.graph_gdc.al << interlace;
        if (gh > h)
            h = gh;
    }
    if (!h)
        h = 400u;
    if (h > PC98_MAX_LINES)
        h = PC98_MAX_LINES;
    return h;
}

static void
pc98_update_layout(pc98_86box_t *d)
{
    const upd7220_t *t = &d->core.text_gdc;
    const upd7220_t *g = &d->core.graph_gdc;
    pc98_layout_t   *l = &d->layout;
    uint16_t         total, active_start, active_end, vsync_start;

    pc98_raster_limits(d, &total, &active_start, &active_end, &vsync_start);
    l->start           = active_start;
    l->end             = active_end;
    l->width           = PC98_MAX_WIDTH;
    l->height          = pc98_unlocked_height(d);
    l->active_start[0] = l->active_start[1] = active_start;
    l->active_end[0]   = l->active_end[1] = active_end;
    l->text_dy         = 0u;
    l->graph_dy        = 0u;
    l->text_dx         = 0u;
    l->graph_dx        = 0u;
    l->locked          = 0;

    /* Lock on timing alone: the sync generators run while display is off,
     * so toggling DE must not resize the frame. */
    if (!t->al || !t->vs || !g->al || !g->vs)
        return;
    if (g->mode & 0x08u)
        return;
    if (pc98_gdc_frame_lines(t) != total || pc98_gdc_frame_lines(g) != total)
        return;

    const unsigned t_end = (unsigned) t->vbp + t->al;
    const unsigned g_end = (unsigned) g->vbp + g->al;
    const unsigned start = t->vbp < g->vbp ? t->vbp : g->vbp;
    const unsigned end   = t_end > g_end ? t_end : g_end;
    if (end > vsync_start)
        return;

    l->start           = start;
    l->end             = end;
    l->height          = end - start;
    if (l->height > PC98_MAX_LINES)
        l->height = PC98_MAX_LINES;
    l->active_start[0] = t->vbp;
    l->active_end[0]   = t_end;
    l->active_start[1] = g->vbp;
    l->active_end[1]   = g_end;
    l->text_dy         = (unsigned) t->vbp - start;
    l->graph_dy        = (unsigned) g->vbp - start;
    l->locked          = 1;

    /* A text display cycle is one 8-dot character.  Both chips share the
     * line period, so a graphics cycle is 8 dots times the ratio of the two
     * line lengths: 2 at 2.5 MHz (16-dot words), 1 at 5 MHz. */
    const unsigned t_line = pc98_gdc_line_cycles(t);
    const unsigned g_line = pc98_gdc_line_cycles(g);
    if (t->aw && g->aw && g_line && (t_line == g_line || t_line == 2u * g_line)) {
        const unsigned g_dots  = 8u * (t_line / g_line);
        /* At 31.47 kHz the two layers share one left edge whatever their
         * HS + HBP.  The firmware's 31 kHz SYNC blocks (text HS 8 / HBP 8
         * characters, graphics HS 2 / HBP 4 words; NP2kai's defaults are the
         * same) start the text 128 dots and the graphics 96 dots after
         * HSYNC, yet are meant to overlay, as the 24 kHz blocks do exactly
         * (176 dots each).  Placed by HS + HBP, every text screen sat 32 dots
         * right of the graphics and lost its last four columns to the
         * 640-dot frame.  MAME and the MiSTer PC-9821 core draw both layers
         * from one origin. */
        const int      common  = !!(d->core.display_freq & 1u);
        const unsigned t_left  = common ? 0u : 8u * ((unsigned) t->hs + t->hbp);
        const unsigned g_left  = common ? 0u : g_dots * ((unsigned) g->hs + g->hbp);
        const unsigned t_right = t_left + 8u * t->aw;
        const unsigned g_right = g_left + g_dots * g->aw;
        const unsigned left    = t_left < g_left ? t_left : g_left;
        const unsigned right   = t_right > g_right ? t_right : g_right;
        l->text_dx             = t_left - left;
        l->graph_dx            = g_left - left;
        l->width               = right - left;
        if (l->width > PC98_MAX_WIDTH)
            l->width = PC98_MAX_WIDTH;
    }
}

/* Each phase is an integer number of master GDC display words (two clocks).
 * Prefer the text master; use graphics when only the slave is programmed.
 * The reset fallback is the NEC 24 kHz, 80-word, 440-line display. */
static uint64_t
pc98_raster_phase_delay(pc98_86box_t *d, unsigned phase)
{
    const upd7220_t *g       = &d->core.text_gdc;
    unsigned         divisor = 4;
    if (!g->aw || !g->hfp || !g->hs || !g->hbp) {
        g       = &d->core.graph_gdc;
        divisor = pc98_gdc_clock_divisor(d, 1);
    }
    unsigned words;
    if (!g->aw || !g->hfp || !g->hs || !g->hbp) {
        static const unsigned defaults[] = { 80, 8, 8, 10 };
        words                            = defaults[phase - 1];
        divisor                          = 4;
    } else {
        words = phase == 1 ? g->aw : phase == 2 ? g->hfp
            : phase == 3                        ? g->hs
                                                : g->hbp;
    }
    const uint32_t dot_clock_hz = pc98_dot_clock_hz(d);
    uint128_t numerator       = (uint128_t) TIMER_USEC * words * 2u * (1000000u * divisor) + d->raster_clock_remainder;
    uint64_t  delay           = (uint64_t) (numerator / dot_clock_hz);
    d->raster_clock_remainder = (uint32_t) (numerator % dot_clock_hz);
    return delay ? delay : 1;
}

/* Start the free-running raster close to its first vertical retrace. A short
 * initial wait lets VX firmware observe VRTC without delaying boot by a full
 * frame. Phases: 0=first VRTC, 1=AW, 2=HFP, 3=HS, 4=HBP. */
void
pc98_arm_raster(pc98_86box_t *d, unsigned first_vsync_us)
{
    d->in_vsync     = 0;
    d->in_vblank[0] = d->in_vblank[1] = 1;
    d->raster_line  = 0;
    pc98_update_layout(d);
    memset(d->gdc_write_wait, 0, sizeof(d->gdc_write_wait));
    memset(d->gdc_clock_remainder, 0, sizeof(d->gdc_clock_remainder));
    for (unsigned i = 0; i < 2; i++)
        d->gdc_clock_denominator[i] = (uint128_t) TIMER_USEC * (1000000u * pc98_gdc_clock_divisor(d, i));
    d->raster_clock_remainder = 0;
    d->gdc_last_tsc           = tsc;
    d->gdc_timer_usec         = TIMER_USEC;
    timer_disable(&d->gdc_timer);
    d->raster_phase = 0;
    upd7220_enable_bus_timing(&d->core.text_gdc, 1);
    upd7220_enable_bus_timing(&d->core.graph_gdc, 1);
    upd7220_set_bus_position(&d->core.text_gdc, 0, 0);
    upd7220_set_bus_position(&d->core.graph_gdc, 0, 0);
    pc98_set_retrace(d, 0);
    timer_set_delay_u64(&d->scan_timer, TIMER_USEC * (uint64_t) first_vsync_us);
}

void
pc98_scan_tick(void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;

    if (d != pc98_active_display())
        return;

    pc98_gdc_sync(d);

    if (d->raster_phase == 0) {
        uint16_t total_lines;
        uint16_t active_start;
        uint16_t active_end;
        uint16_t vsync_start;
        pc98_raster_limits(d, &total_lines, &active_start, &active_end, &vsync_start);
        (void) total_lines;
        (void) active_end;
        d->raster_line = vsync_start;
        upd7220_set_bus_position(&d->core.text_gdc, 0, vsync_start);
        upd7220_set_bus_position(&d->core.graph_gdc, 0, vsync_start);
        pc98_begin_vsync(d);
        d->raster_phase = 1;
        timer_advance_u64(&d->scan_timer, pc98_raster_phase_delay(d, 1));
        return;
    }

    if (d->raster_phase == 1) {
        /* Games use HBLANK to pace raster effects and line-at-a-time animation. */
        d->raster_phase = 2;
        pc98_set_retrace(d, 1);
        timer_advance_u64(&d->scan_timer, pc98_raster_phase_delay(d, 2));
        return;
    }

    if (d->raster_phase < 4) {
        ++d->raster_phase;
        timer_advance_u64(&d->scan_timer,
                          pc98_raster_phase_delay(d, d->raster_phase));
        return;
    }

    /* End HBLANK and advance one scanline. Command/memory execution has its
     * own clock and no longer advances in coarse raster-sized batches. */
    d->raster_phase = 1;

    uint16_t total_lines;
    uint16_t active_start;
    uint16_t active_end;
    uint16_t vsync_start;
    pc98_raster_limits(d, &total_lines, &active_start, &active_end, &vsync_start);

    d->raster_line++;
    if (d->raster_line >= total_lines) {
        d->raster_line = 0;
        d->in_vsync    = 0;
        pc98_update_layout(d);
    }
    const pc98_layout_t *layout = &d->layout;
    for (unsigned i = 0; i < 2u; i++)
        d->in_vblank[i] = d->raster_line < layout->active_start[i] || d->raster_line >= layout->active_end[i];
    pc98_set_retrace(d, 0);

    /* The frame buffer covers both GDCs' active lines, which can start and
     * end on different raster lines (see pc98_layout_t). */
    if (d->raster_line == layout->end)
        pc98_present_frame(d);
    if (d->raster_line == vsync_start)
        pc98_begin_vsync(d);

    /* Sample display memory as the beam enters each active line. Writes to
     * an already scanned row must not redraw that row at frame end. */
    if (!d->output_override && !(d->wab_regs[3] & 2) && d->raster_line >= layout->start && d->raster_line < layout->end && d->monitor->target_buffer) {
        unsigned interlace = !!(d->core.graph_gdc.mode & 0x08u);
        unsigned y         = (d->raster_line - layout->start) << interlace;
        if (!y) {
            video_wait_for_buffer_monitor(d->monitor);
            memset(d->linear_rows, 0, sizeof(d->linear_rows));
            unsigned height = (layout->end - layout->start) << interlace;
            unsigned max_h  = pc98_active_height(d);
            if ((unsigned) d->monitor->target_buffer->h < max_h)
                max_h = (unsigned) d->monitor->target_buffer->h;
            for (unsigned row = height; row < max_h; row++)
                memset(d->monitor->target_buffer->line[row], 0, PC98_MAX_WIDTH * sizeof(uint32_t));
        }
        pc98_render_lines(d, y, y + (1u << interlace));
    }

    timer_advance_u64(&d->scan_timer, pc98_raster_phase_delay(d, 1));
}

/* Present the completed raster. Returns 0 if there is nowhere to draw. */
static int
pc98_present_frame(pc98_86box_t *d)
{
    monitor_t *monitor = d->monitor;

    if (d->output_override || (d->wab_regs[3] & 2)) {
        d->frame_no++;
        return 0;
    }
    if (!monitor->target_buffer)
        return 0;

#if PC98_LOG_ENABLED
    if (d->core.video_ff[7] != d->display_on || !d->logged_state) {
        d->display_on   = d->core.video_ff[7];
        d->logged_state = 1;
        pc98_log("[PC98] display %s at frame %u (text GDC de=%u, graphics de=%u)\n",
              d->display_on ? "enabled" : "disabled", d->frame_no,
              d->core.text_gdc.de, d->core.graph_gdc.de);
    }
#endif

    /* Reapply the geometry after init and reset, when the renderer may
     * need sizing even if the monitor's dimensions match. */
    const int disp_x = (int) pc98_active_width(d);
    const int disp_y = (int) pc98_active_height(d);
    if (d->need_resize || monitor->mon_xsize != disp_x || monitor->mon_ysize != disp_y || video_force_resize_get_monitor(monitor)) {
        monitor->mon_xsize = disp_x;
        monitor->mon_ysize = disp_y;
        set_screen_size_monitor(disp_x, disp_y, monitor);
        video_force_resize_set_monitor(0, monitor);
        d->need_resize = 0;
    }
    if (d->linear_graphics)
        pc98_interpolate_rasters(d);
    video_blit_memtoscreen_monitor(0, 0, disp_x, disp_y, monitor);
    frames++;
    monitor->mon_res_x = disp_x;
    monitor->mon_res_y = disp_y;
    monitor->mon_bpp   = (d->core.has_pegc && d->core.pegc_palette_active) ? 8 : 4;
    d->frame_no++;
    return 1;
}
