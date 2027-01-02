/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          SVGA renderers.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2019 Miran Grca.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/mem.h>
#include <86box/plat_unused.h>
#include <86box/timer.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/vid_svga_render.h>
#include <86box/vid_svga_render_remap.h>

static inline uint32_t
svga_lut_apply(const uint32_t *pallook, uint32_t val)
{
    uint8_t r = getcolr(pallook[getcolr(val)]);
    uint8_t g = getcolg(pallook[getcolg(val)]);
    uint8_t b = getcolb(pallook[getcolb(val)]);
    return makecol32(r, g, b) | (val & 0xFF000000);
}

uint32_t
svga_lookup_lut_ram(svga_t* svga, uint32_t val)
{
    return svga->lut_map ? svga_lut_apply(svga->pallook, val) : val;
}

void
svga_render_null(svga_t *svga)
{
    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;
}

void
svga_render_blank(svga_t *svga)
{
    if (((svga->displine + svga->y_add) < 0) ||
        ((svga->displine + svga->y_add) >= 2048) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    /* hdisp is in pixels here, as for the other renderers. */
    uint32_t *line_ptr   = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];
    int32_t   line_width = (uint32_t) (svga->hdisp + svga->scrollcache) * sizeof(uint32_t);

    if (svga->x_add < 0) {
        line_ptr = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][0];
        line_width -= svga->x_add;
    }

    if ((line_ptr != NULL) && ((svga->hdisp + svga->scrollcache) > 0) && (line_width >= 0))
        memset(line_ptr, 0, line_width);
}

void
svga_render_overscan_left(svga_t *svga)
{
    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (SVGA_SCREEN_OFF(svga) || (svga->hdisp <= 0))
        return;

    uint32_t *line_ptr = svga->monitor->target_buffer->line[svga->displine + svga->y_add];

    if ((line_ptr != NULL) && (svga->x_add >= 0))  for (int i = 0; i < svga->x_add; i++)
        *line_ptr++ = svga->overscan_color;
}

void
svga_render_overscan_right(svga_t *svga)
{
    int right;

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (SVGA_SCREEN_OFF(svga) || (svga->hdisp <= 0))
        return;

    uint32_t *line_ptr = svga->monitor->target_buffer->line[svga->displine + svga->y_add];
    right              = svga->monitor->mon_overscan_x  - svga->left_overscan;

    if (line_ptr != NULL) {
        line_ptr += svga->x_add + svga->hdisp;

        for (int i = 0; i < right; i++)
            *line_ptr++ = svga->overscan_color;
    }
}

/* Whether characters and pixels that blink are shown: for 16 frames, or 32 on a
   Millennium. */
static __inline int
svga_render_blink_on(const svga_t *svga)
{
    return svga->blink & (svga_vga_rule(svga, VGA_RULE_BLINK) ? 32 : 16);
}

/* The underline of the VGA is in the line CRTC 14h selects, for blue
   characters on black and also in color modes. It did not reach the ninth dot
   of blanks (PS/2 Model 30 286). */
static inline bool
svga_render_underline(const svga_t *svga, uint8_t attr)
{
    return svga_vga_rule(svga, VGA_RULE_UNDERLINE) && ((attr & 0x77) == 0x01) && (svga->scanline == (svga->crtc[0x14] & 0x1f));
}

void
svga_render_text_40(svga_t *svga)
{
    uint32_t *p;
    int       xx;
    int       drawcursor;
    int       xinc;
    uint8_t   chr;
    uint8_t   attr;
    uint8_t   dat;
    uint32_t  charaddr;
    uint32_t  fg;
    uint32_t  bg;
    uint32_t  addr = 0;

    if (svga->render_override) {
        svga->render_override(svga->priv_parent);
        return;
    }

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    if (svga->fullchange) {
        p    = &svga->monitor->target_buffer->line[(svga->displine + svga->y_add) & 2047][(svga->x_add) & 2047];
        xinc = (svga->seqregs[1] & 1) ? 16 : 18;

        for (int x = 0; x < (svga->hdisp + svga->scrollcache); x += xinc) {
            if (!svga->force_old_addr)
                addr = svga->remap_func(svga, svga->memaddr) & svga->vram_display_mask;

            drawcursor = ((svga->memaddr == svga->cursoraddr) && svga->cursorvisible && svga->cursoron);

            if (svga->force_old_addr) {
                chr  = svga->vram[(svga->memaddr << 1) & svga->vram_display_mask];
                attr = svga->vram[((svga->memaddr << 1) + 1) & svga->vram_display_mask];
            } else {
                chr  = svga->vram[addr];
                attr = svga->vram[addr + 1];
            }

            if (attr & 8)
                charaddr = svga->charsetb + (chr * 128);
            else
                charaddr = svga->charseta + (chr * 128);

            if (drawcursor) {
                bg = svga->pallook[svga->egapal[(attr & 15) & svga->plane_mask] & svga->dac_mask];
                fg = svga->pallook[svga->egapal[(attr >> 4) & svga->plane_mask] & svga->dac_mask];
            } else {
                fg = svga->pallook[svga->egapal[(attr & 15) & svga->plane_mask] & svga->dac_mask];
                bg = svga->pallook[svga->egapal[(attr >> 4) & svga->plane_mask] & svga->dac_mask];

                if (attr & 0x80 && svga->attrregs[0x10] & 8) {
                    bg = svga->pallook[svga->egapal[((attr >> 4) & 7) & svga->plane_mask] & svga->dac_mask];
                    if (svga_render_blink_on(svga))
                        fg = bg;
                }
            }

            dat = svga->vram[charaddr + (svga->scanline << 2)];
            if (svga_render_underline(svga, attr))
                dat = 0xff;
            if (svga->seqregs[1] & 1) {
                for (xx = 0; xx < 16; xx += 2)
                    p[xx] = p[xx + 1] = (dat & (0x80 >> (xx >> 1))) ? fg : bg;
            } else {
                for (xx = 0; xx < 16; xx += 2)
                    p[xx] = p[xx + 1] = (dat & (0x80 >> (xx >> 1))) ? fg : bg;
                if ((chr & ~0x1f) != 0xc0 || !(svga->attrregs[0x10] & 4))
                    p[16] = p[17] = bg;
                else
                    p[16] = p[17] = (dat & 1) ? fg : bg;
            }
            svga->memaddr += 4;
            p += xinc;
        }
        svga->memaddr &= svga->vram_display_mask;
    }
}

void
svga_render_text_80(svga_t *svga)
{
    uint32_t *p;
    int       xx;
    int       drawcursor;
    int       xinc;
    uint8_t   chr;
    uint8_t   attr;
    uint8_t   dat;
    uint32_t  charaddr;
    uint32_t  fg;
    uint32_t  bg;
    uint32_t  addr = 0;

    if (svga->render_override) {
        svga->render_override(svga->priv_parent);
        return;
    }

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    if (svga->fullchange) {
        p    = &svga->monitor->target_buffer->line[(svga->displine + svga->y_add) & 2047][(svga->x_add) & 2047];
        xinc = (svga->seqregs[1] & 1) ? 8 : 9;

        uint32_t col = svga->text_col;

        for (int x = 0; x < (svga->hdisp + svga->scrollcache); x += xinc) {
            if (!svga->force_old_addr)
                addr = svga->remap_func(svga, svga->memaddr) & svga->vram_display_mask;

            drawcursor = ((svga->memaddr == svga->cursoraddr) && svga->cursorvisible && svga->cursoron);

            if (svga->force_old_addr) {
                chr  = svga->vram[(svga->memaddr << 1) & svga->vram_display_mask];
                attr = svga->vram[((svga->memaddr << 1) + 1) & svga->vram_display_mask];
            } else {
                chr  = svga->vram[addr];
                attr = svga->vram[addr + 1];
            }

            if (attr & 8)
                charaddr = svga->charsetb + (chr * 128);
            else
                charaddr = svga->charseta + (chr * 128);

            if (drawcursor) {
                bg = attr & 15;
                fg = attr >> 4;
            } else {
                fg = attr & 15;
                bg = attr >> 4;
                if (attr & 0x80 && svga->attrregs[0x10] & 8) {
                    bg = (attr >> 4) & 7;
                    if (svga_render_blink_on(svga))
                        fg = bg;
                }
            }

            dat = svga->vram[charaddr + (svga->scanline << 2)];
            if (svga_render_underline(svga, attr))
                dat = 0xff;

            if (svga->attrregs[0x10] & 0x40) {
                if (svga->seqregs[1] & 1) {
                    for (xx = 0; xx < 8; xx++) {
                        uint32_t col16 = (dat & (0x80 >> xx)) ? fg : bg;
                        if ((x + xx - svga->scrollcache) & 1) {
                            col |= col16;
                            if ((x + xx - 1) >= 0)
                                p[xx - 1] = svga->pallook[col & svga->dac_mask];
                            if ((x + xx) >= 0)
                                p[xx] = svga->pallook[col & svga->dac_mask];
                        } else
                           col = col16 << 4;
                    }
                } else {
                    for (xx = 0; xx < 9; xx++) {
                        uint32_t col16;
                        if (xx < 8)
                            col16 = (dat & (0x80 >> xx)) ? fg : bg;
                        else if ((chr & ~0x1F) != 0xC0 || !(svga->attrregs[0x10] & 4))
                            col16 = bg;
                        else
                            col16 = (dat & 1) ? fg : bg;
                        if ((x + xx - svga->scrollcache) & 1) {
                            col |= col16;
                            if ((x + xx - 1) >= 0)
                                p[xx - 1] = svga->pallook[col & svga->dac_mask];
                            if ((x + xx) >= 0)
                                p[xx] = svga->pallook[col & svga->dac_mask];
                        } else
                           col = col16 << 4;
                    }
                }
            } else {
                if (svga->seqregs[1] & 1) {
                    for (xx = 0; xx < 8; xx++) {
                        col = (col << 4) | ((dat & (0x80 >> xx)) ? fg : bg);
                        p[xx] = svga->pallook[svga->egapal[col & svga->plane_mask] & svga->dac_mask];
                    }
                } else {
                    for (xx = 0; xx < 8; xx++) {
                        col = (col << 4) | ((dat & (0x80 >> xx)) ? fg : bg);
                        p[xx] = svga->pallook[svga->egapal[col & svga->plane_mask] & svga->dac_mask];
                    }
                    if ((chr & ~0x1F) != 0xC0 || !(svga->attrregs[0x10] & 4))
                        col = (col << 4) | bg;
                    else
                        col = (col << 4) | ((dat & 1) ? fg : bg);
                    p[8] = svga->pallook[svga->egapal[col & svga->plane_mask] & svga->dac_mask];
                }
            }

            svga->memaddr += 4;
            p += xinc;
        }
        svga->memaddr &= svga->vram_display_mask;
        svga->text_col = col;
    }
}

/*Not available on most generic cards.*/
void
svga_render_text_80_ksc5601(svga_t *svga)
{
    uint32_t *p;
    int       xx;
    int       drawcursor;
    int       xinc;
    uint8_t   chr;
    uint8_t   attr;
    uint8_t   dat;
    uint8_t   nextchr;
    uint32_t  charaddr;
    uint32_t  fg;
    uint32_t  bg;

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    if (svga->fullchange) {
        p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

        xinc = (svga->seqregs[1] & 1) ? 8 : 9;

        for (int x = 0; x < (svga->hdisp + svga->scrollcache); x += xinc) {
            uint32_t addr = svga->remap_func(svga, svga->memaddr) & svga->vram_display_mask;
            drawcursor    = ((svga->memaddr == svga->cursoraddr) && svga->cursorvisible && svga->cursoron);
            chr           = svga->vram[addr];
            nextchr       = svga->vram[addr + 8];
            attr          = svga->vram[addr + 1];

            if (drawcursor) {
                bg = svga->pallook[svga->egapal[(attr & 15) & svga->plane_mask] & svga->dac_mask];
                fg = svga->pallook[svga->egapal[(attr >> 4) & svga->plane_mask] & svga->dac_mask];
            } else {
                fg = svga->pallook[svga->egapal[(attr & 15) & svga->plane_mask] & svga->dac_mask];
                bg = svga->pallook[svga->egapal[(attr >> 4) & svga->plane_mask] & svga->dac_mask];
                if (attr & 0x80 && svga->attrregs[0x10] & 8) {
                    bg = svga->pallook[svga->egapal[((attr >> 4) & 7) & svga->plane_mask] & svga->dac_mask];
                    if (svga_render_blink_on(svga))
                        fg = bg;
                }
            }

            if ((x + xinc) < svga->hdisp && (chr & (nextchr | svga->ksc5601_sbyte_mask) & 0x80)) {
                if ((chr == svga->ksc5601_udc_area_msb[0] || chr == svga->ksc5601_udc_area_msb[1]) && (nextchr > 0xa0 && nextchr < 0xff))
                    dat = fontdatksc5601_user[(chr == svga->ksc5601_udc_area_msb[1] ? 96 : 0) + (nextchr & 0x7F) - 0x20].chr[svga->scanline];
                else if (nextchr & 0x80) {
                    if (svga->ksc5601_swap_mode == 1 && (nextchr > 0xa0 && nextchr < 0xff)) {
                        if (chr >= 0x80 && chr < 0x99)
                            chr += 0x30;
                        else if (chr >= 0xB0 && chr < 0xC9)
                            chr -= 0x30;
                    }
                    dat = fontdatksc5601[((chr & 0x7F) << 7) | (nextchr & 0x7F)].chr[svga->scanline];
                } else
                    dat = 0xff;
            } else {
                if (attr & 8)
                    charaddr = svga->charsetb + (chr * 128);
                else
                    charaddr = svga->charseta + (chr * 128);

                if ((svga->ksc5601_english_font_type >> 8) == 1)
                    dat = fontdatksc5601[((svga->ksc5601_english_font_type & 0x7F) << 7) | (chr >> 1)].chr[((chr & 1) << 4) | svga->scanline];
                else
                    dat = svga->vram[charaddr + (svga->scanline << 2)];
            }

            if (svga->seqregs[1] & 1) {
                for (xx = 0; xx < 8; xx++)
                    p[xx] = (dat & (0x80 >> xx)) ? fg : bg;
            } else {
                for (xx = 0; xx < 8; xx++)
                    p[xx] = (dat & (0x80 >> xx)) ? fg : bg;
                if (((chr & ~0x1f) != 0xc0) || !(svga->attrregs[0x10] & 4))
                    p[8] = bg;
                else
                    p[8] = (dat & 1) ? fg : bg;
            }
            svga->memaddr += 4;
            p += xinc;

            if ((x + xinc) < svga->hdisp && (chr & (nextchr | svga->ksc5601_sbyte_mask) & 0x80)) {
                attr = svga->vram[((svga->memaddr << 1) + 1) & svga->vram_display_mask];

                if (drawcursor) {
                    bg = svga->pallook[svga->egapal[(attr & 15) & svga->plane_mask] & svga->dac_mask];
                    fg = svga->pallook[svga->egapal[(attr >> 4) & svga->plane_mask] & svga->dac_mask];
                } else {
                    fg = svga->pallook[svga->egapal[(attr & 15) & svga->plane_mask] & svga->dac_mask];
                    bg = svga->pallook[svga->egapal[(attr >> 4) & svga->plane_mask] & svga->dac_mask];
                    if (attr & 0x80 && svga->attrregs[0x10] & 8) {
                        bg = svga->pallook[svga->egapal[((attr >> 4) & 7) & svga->plane_mask] & svga->dac_mask];
                        if (svga_render_blink_on(svga))
                            fg = bg;
                    }
                }

                if ((chr == svga->ksc5601_udc_area_msb[0] || chr == svga->ksc5601_udc_area_msb[1]) && (nextchr > 0xa0 && nextchr < 0xff))
                    dat = fontdatksc5601_user[(chr == svga->ksc5601_udc_area_msb[1] ? 96 : 0) + (nextchr & 0x7F) - 0x20].chr[svga->scanline + 16];
                else if (nextchr & 0x80)
                    dat = fontdatksc5601[((chr & 0x7f) << 7) | (nextchr & 0x7F)].chr[svga->scanline + 16];
                else
                    dat = 0xff;

                if (svga->seqregs[1] & 1) {
                    for (xx = 0; xx < 8; xx++)
                        p[xx] = (dat & (0x80 >> xx)) ? fg : bg;
                } else {
                    for (xx = 0; xx < 8; xx++)
                        p[xx] = (dat & (0x80 >> xx)) ? fg : bg;
                    if (((chr & ~0x1f) != 0xc0) || !(svga->attrregs[0x10] & 4))
                        p[8] = bg;
                    else
                        p[8] = (dat & 1) ? fg : bg;
                }

                svga->memaddr += 4;
                p += xinc;
                x += xinc;
            }
        }
        svga->memaddr &= svga->vram_display_mask;
    }
}

void
svga_render_2bpp_s3_lowres(svga_t *svga)
{
    int       changed_offset;
    int       x;
    uint8_t   dat[2];
    uint32_t  addr;
    uint32_t *p;
    uint32_t  changed_addr;

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (svga->force_old_addr) {
        changed_offset = ((svga->memaddr << 1) + (svga->scanline & ~svga->crtc[0x17] & 3) * 0x8000) >> 12;

        if (svga->changedvram[changed_offset] || svga->changedvram[changed_offset + 1] || svga->fullchange) {
            p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

            if (svga->firstline_draw == 2000)
                svga->firstline_draw = svga->displine;
            svga->lastline_draw = svga->displine;

            for (x = 0; x <= (svga->hdisp + svga->scrollcache); x += 16) {
                addr = svga->memaddr;

                if (!(svga->crtc[0x17] & 0x40)) {
                    addr = (addr << 1) & svga->vram_mask;
                    addr &= ~7;

                    if ((svga->crtc[0x17] & 0x20) && (svga->memaddr & 0x20000))
                        addr |= 4;

                    if (!(svga->crtc[0x17] & 0x20) && (svga->memaddr & 0x8000))
                        addr |= 4;
                }

                if (!(svga->crtc[0x17] & 0x01))
                    addr = (addr & ~0x8000) | ((svga->scanline & 1) ? 0x8000 : 0);

                if (!(svga->crtc[0x17] & 0x02))
                    addr = (addr & ~0x10000) | ((svga->scanline & 2) ? 0x10000 : 0);

                dat[0] = svga->vram[addr];
                dat[1] = svga->vram[addr | 0x1];
                if (svga->seqregs[1] & 4)
                    svga->memaddr += 2;
                else
                    svga->memaddr += 4;
                svga->memaddr &= svga->vram_mask;
                p[0] = p[1] = svga->pallook[svga->egapal[(dat[0] >> 6) & 3] & svga->dac_mask];
                p[2] = p[3] = svga->pallook[svga->egapal[(dat[0] >> 4) & 3] & svga->dac_mask];
                p[4] = p[5] = svga->pallook[svga->egapal[(dat[0] >> 2) & 3] & svga->dac_mask];
                p[6] = p[7] = svga->pallook[svga->egapal[dat[0] & 3] & svga->dac_mask];
                p[8] = p[9] = svga->pallook[svga->egapal[(dat[1] >> 6) & 3] & svga->dac_mask];
                p[10] = p[11] = svga->pallook[svga->egapal[(dat[1] >> 4) & 3] & svga->dac_mask];
                p[12] = p[13] = svga->pallook[svga->egapal[(dat[1] >> 2) & 3] & svga->dac_mask];
                p[14] = p[15] = svga->pallook[svga->egapal[dat[1] & 3] & svga->dac_mask];
                p += 16;
            }
        }
    } else {
        changed_addr = svga->remap_func(svga, svga->memaddr);

        if (svga->changedvram[changed_addr >> 12] || svga->changedvram[(changed_addr >> 12) + 1] || svga->fullchange) {
            p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

            if (svga->firstline_draw == 2000)
                svga->firstline_draw = svga->displine;
            svga->lastline_draw = svga->displine;

            for (x = 0; x <= (svga->hdisp + svga->scrollcache); x += 16) {
                addr = svga->remap_func(svga, svga->memaddr);

                dat[0] = svga->vram[addr];
                dat[1] = svga->vram[addr | 0x1];
                if (svga->seqregs[1] & 4)
                    svga->memaddr += 2;
                else
                    svga->memaddr += 4;

                svga->memaddr &= svga->vram_mask;

                p[0] = p[1] = svga->pallook[svga->egapal[(dat[0] >> 6) & 3] & svga->dac_mask];
                p[2] = p[3] = svga->pallook[svga->egapal[(dat[0] >> 4) & 3] & svga->dac_mask];
                p[4] = p[5] = svga->pallook[svga->egapal[(dat[0] >> 2) & 3] & svga->dac_mask];
                p[6] = p[7] = svga->pallook[svga->egapal[dat[0] & 3] & svga->dac_mask];
                p[8] = p[9] = svga->pallook[svga->egapal[(dat[1] >> 6) & 3] & svga->dac_mask];
                p[10] = p[11] = svga->pallook[svga->egapal[(dat[1] >> 4) & 3] & svga->dac_mask];
                p[12] = p[13] = svga->pallook[svga->egapal[(dat[1] >> 2) & 3] & svga->dac_mask];
                p[14] = p[15] = svga->pallook[svga->egapal[dat[1] & 3] & svga->dac_mask];

                p += 16;
            }
        }
    }
}

void
svga_render_2bpp_s3_highres(svga_t *svga)
{
    int       changed_offset;
    int       x;
    uint8_t   dat[2];
    uint32_t  addr;
    uint32_t *p;
    uint32_t  changed_addr;

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (svga->force_old_addr) {
        changed_offset = ((svga->memaddr << 1) + (svga->scanline & ~svga->crtc[0x17] & 3) * 0x8000) >> 12;

        if (svga->changedvram[changed_offset] || svga->changedvram[changed_offset + 1] || svga->fullchange) {
            p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

            if (svga->firstline_draw == 2000)
                svga->firstline_draw = svga->displine;
            svga->lastline_draw = svga->displine;

            for (x = 0; x <= (svga->hdisp + svga->scrollcache); x += 8) {
                addr = svga->memaddr;

                if (!(svga->crtc[0x17] & 0x40)) {
                    addr = (addr << 1) & svga->vram_mask;
                    addr &= ~7;

                    if ((svga->crtc[0x17] & 0x20) && (svga->memaddr & 0x20000))
                        addr |= 4;

                    if (!(svga->crtc[0x17] & 0x20) && (svga->memaddr & 0x8000))
                        addr |= 4;
                }

                if (!(svga->crtc[0x17] & 0x01))
                    addr = (addr & ~0x8000) | ((svga->scanline & 1) ? 0x8000 : 0);

                if (!(svga->crtc[0x17] & 0x02))
                    addr = (addr & ~0x10000) | ((svga->scanline & 2) ? 0x10000 : 0);

                dat[0] = svga->vram[addr];
                dat[1] = svga->vram[addr | 0x1];
                if (svga->seqregs[1] & 4)
                    svga->memaddr += 2;
                else
                    svga->memaddr += 4;
                svga->memaddr &= svga->vram_mask;
                p[0] = svga->pallook[svga->egapal[(dat[0] >> 6) & 3] & svga->dac_mask];
                p[1] = svga->pallook[svga->egapal[(dat[0] >> 4) & 3] & svga->dac_mask];
                p[2] = svga->pallook[svga->egapal[(dat[0] >> 2) & 3] & svga->dac_mask];
                p[3] = svga->pallook[svga->egapal[dat[0] & 3] & svga->dac_mask];
                p[4] = svga->pallook[svga->egapal[(dat[1] >> 6) & 3] & svga->dac_mask];
                p[5] = svga->pallook[svga->egapal[(dat[1] >> 4) & 3] & svga->dac_mask];
                p[6] = svga->pallook[svga->egapal[(dat[1] >> 2) & 3] & svga->dac_mask];
                p[7] = svga->pallook[svga->egapal[dat[1] & 3] & svga->dac_mask];
                p += 8;
            }
        }
    } else {
        changed_addr = svga->remap_func(svga, svga->memaddr);

        if (svga->changedvram[changed_addr >> 12] || svga->changedvram[(changed_addr >> 12) + 1] || svga->fullchange) {
            p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

            if (svga->firstline_draw == 2000)
                svga->firstline_draw = svga->displine;
            svga->lastline_draw = svga->displine;

            for (x = 0; x <= (svga->hdisp + svga->scrollcache); x += 8) {
                addr = svga->remap_func(svga, svga->memaddr);

                dat[0] = svga->vram[addr];
                dat[1] = svga->vram[addr | 0x1];
                if (svga->seqregs[1] & 4)
                    svga->memaddr += 2;
                else
                    svga->memaddr += 4;

                svga->memaddr &= svga->vram_mask;

                p[0] = svga->pallook[svga->egapal[(dat[0] >> 6) & 3] & svga->dac_mask];
                p[1] = svga->pallook[svga->egapal[(dat[0] >> 4) & 3] & svga->dac_mask];
                p[2] = svga->pallook[svga->egapal[(dat[0] >> 2) & 3] & svga->dac_mask];
                p[3] = svga->pallook[svga->egapal[dat[0] & 3] & svga->dac_mask];
                p[4] = svga->pallook[svga->egapal[(dat[1] >> 6) & 3] & svga->dac_mask];
                p[5] = svga->pallook[svga->egapal[(dat[1] >> 4) & 3] & svga->dac_mask];
                p[6] = svga->pallook[svga->egapal[(dat[1] >> 2) & 3] & svga->dac_mask];
                p[7] = svga->pallook[svga->egapal[dat[1] & 3] & svga->dac_mask];

                p += 8;
            }
        }
    }
}

void
svga_render_2bpp_headland_highres(svga_t *svga)
{
    int       oddeven;
    uint32_t  addr;
    uint32_t *p;
    uint8_t   edat[4];
    uint8_t   dat;
    uint32_t  changed_addr;

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    changed_addr = svga->remap_func(svga, svga->memaddr);

    if (svga->changedvram[changed_addr >> 12] || svga->changedvram[(changed_addr >> 12) + 1] || svga->fullchange) {
        p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

        if (svga->firstline_draw == 2000)
            svga->firstline_draw = svga->displine;
        svga->lastline_draw = svga->displine;

        for (int x = 0; x <= (svga->hdisp + svga->scrollcache); x += 8) {
            addr    = svga->remap_func(svga, svga->memaddr);
            oddeven = 0;

            if (svga->seqregs[1] & 4) {
                oddeven = (addr & 4) ? 1 : 0;
                edat[0] = svga->vram[addr | oddeven];
                edat[2] = svga->vram[addr | oddeven | 0x2];
                edat[1] = edat[3] = 0;
            } else {
                *(uint32_t *) (&edat[0]) = *(uint32_t *) (&svga->vram[addr]);
            }
            svga->memaddr += 4;
            svga->memaddr &= svga->vram_mask;

            dat  = edatlookup[edat[0] >> 6][edat[1] >> 6] | (edatlookup[edat[2] >> 6][edat[3] >> 6] << 2);
            p[0] = svga->pallook[svga->egapal[(dat >> 4) & svga->plane_mask] & svga->dac_mask];
            p[1] = svga->pallook[svga->egapal[dat & svga->plane_mask] & svga->dac_mask];
            dat  = edatlookup[(edat[0] >> 4) & 3][(edat[1] >> 4) & 3] | (edatlookup[(edat[2] >> 4) & 3][(edat[3] >> 4) & 3] << 2);
            p[2] = svga->pallook[svga->egapal[(dat >> 4) & svga->plane_mask] & svga->dac_mask];
            p[3] = svga->pallook[svga->egapal[dat & svga->plane_mask] & svga->dac_mask];
            dat  = edatlookup[(edat[0] >> 2) & 3][(edat[1] >> 2) & 3] | (edatlookup[(edat[2] >> 2) & 3][(edat[3] >> 2) & 3] << 2);
            p[4] = svga->pallook[svga->egapal[(dat >> 4) & svga->plane_mask] & svga->dac_mask];
            p[5] = svga->pallook[svga->egapal[dat & svga->plane_mask] & svga->dac_mask];
            dat  = edatlookup[edat[0] & 3][edat[1] & 3] | (edatlookup[edat[2] & 3][edat[3] & 3] << 2);
            p[6] = svga->pallook[svga->egapal[(dat >> 4) & svga->plane_mask] & svga->dac_mask];
            p[7] = svga->pallook[svga->egapal[dat & svga->plane_mask] & svga->dac_mask];

            p += 8;
        }
    }
}

#include <inttypes.h>

#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__)
#    error "The SVGA renderers need a little-endian host"
#endif

/* Shifts the line just drawn left for a negative render_line_offset. */
static void
svga_render_line_shift_left(svga_t *svga, int charwidth)
{
    uint32_t *orig_line = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];
    memmove(orig_line, orig_line + (charwidth * -svga->render_line_offset), (svga->hdisp) * 4);
    memset((orig_line + svga->hdisp) - (charwidth * -svga->render_line_offset), svga->overscan_color, (size_t) charwidth * -svga->render_line_offset * 4);
}

#ifndef SVGA_NO_FAST_PATHS
/* The plane mask and blink logic of svga_render_indexed_gfx(), reduced to
   out = ((in & and_mask) | ((in | or_mask) & blink_on)) ^ invert. */
typedef struct packed8_mask_t {
    uint32_t and_mask;
    uint32_t or_mask;
    uint32_t blink_on;
    uint32_t invert;
} packed8_mask_t;

/* Whether the address is remapped the VGA's way. Cards can put in a function
   of their own, for tiled display memory. */
static bool
svga_render_is_vga_remap(const svga_t *svga)
{
    for (int i = 0; i < 20; i++) {
        if (svga->remap_func == address_remap_funcs[i])
            return true;
    }
    return false;
}

/* Draws count groups of four consecutive 8bpp pixels, the groups stride
   bytes apart. The flags are constants in every call, for the compiler to
   make a loop of each. */
static inline void
svga_render_packed8_span(uint32_t *restrict p, const uint8_t *restrict src, const uint32_t *restrict palette,
                         int count, uint32_t stride, uint8_t dac_mask, const packed8_mask_t *mask, const bool doubled, const bool masked)
{
    if (!masked && (stride == 4)) {
        for (int i = 0; i < (count * 4); i++) {
            const uint32_t pixel = palette[src[i] & dac_mask];

            if (doubled)
                p[i * 2] = p[(i * 2) + 1] = pixel;
            else
                p[i] = pixel;
        }
        return;
    }

    const packed8_mask_t m = *mask;

    for (int i = 0; i < count; i++) {
        uint32_t dat;

        memcpy(&dat, &src[i * stride], sizeof(dat));
        if (masked)
            dat = ((dat & m.and_mask) | ((dat | m.or_mask) & m.blink_on)) ^ m.invert;

        for (int j = 0; j < 4; j++) {
            const uint32_t pixel = palette[(dat >> (j * 8)) & dac_mask];

            if (doubled)
                *p++ = pixel;
            *p++ = pixel;
        }
    }
}
#endif

/* Whether the low four bits of the palette registers are their own index. */
static bool
svga_render_palette_plain(const svga_t *svga)
{
    for (int c = 0; c < 16; c++) {
        if ((svga->attrregs[c] & 0x0f) != c)
            return false;
    }
    return true;
}

static void
svga_render_indexed_gfx(svga_t *svga, bool highres, bool combine8bits)
{
    int       x;
    uint32_t  addr;
    uint32_t *p;
    uint32_t  changed_offset;

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    const bool blinked   = !!svga_render_blink_on(svga);
    const bool attrblink = (!svga->disable_blink) && ((svga->attrregs[0x10] & 0x08) != 0);

    /*
       The following is likely how it works on an IBM VGA - that is, it works with its BIOS.
       But on some cards, certain modes are broken.
       - S3 Trio: mode 13h (320x200x8), incbypow2 given as 2 treated as 0
       - ET4000/W32i: mode 2Eh (640x480x8), incevery given as 2 treated as 1
     */
    const bool forcepacked = combine8bits && (svga->force_old_addr || svga->packed_chain4);

    /*
       SVGA cards with a high-resolution 8bpp mode may actually bypass the VGA shifter logic.
       - HT-216 (+ other Video7 chipsets?) has 0x3C4.0xC8 bit 4 which, when set to 1, loads
         bytes directly, bypassing the shifters.
     */
    const bool highres8bpp = (combine8bits && highres) || svga->force_shifter_bypass;

    const bool     dwordload  = ((svga->seqregs[0x01] & 0x10) != 0);
    const bool     wordload   = ((svga->seqregs[0x01] & 0x04) != 0) && !dwordload;
    const bool     wordincr   = ((svga->crtc[0x17] & 0x08) != 0);
    const bool     dwordincr  = ((svga->crtc[0x14] & 0x20) != 0) && !wordincr;
    const bool     dwordshift = ((svga->crtc[0x14] & 0x40) != 0);
    const bool     wordshift  = ((svga->crtc[0x17] & 0x40) == 0) && !dwordshift;
    const uint32_t incbypow2  = forcepacked ? 0 : (dwordshift ? 2 : wordshift ? 1 : 0);
    const uint32_t incevery   = forcepacked ? 1 : (dwordincr ? 4 : wordincr ? 2 : 1);
    const uint32_t loadevery  = forcepacked ? 1 : (dwordload ? 4 : wordload ? 2 : 1);

    const bool shift4bit = ((svga->gdcreg[0x05] & 0x40) == 0x40) || highres8bpp;
    const bool shift2bit = (((svga->gdcreg[0x05] & 0x60) == 0x20) && !shift4bit);

    /* The IBM 256-colour shifter still emits eight nibbles per fetch
       with AC10.6 clear. Each dot then exposes a new DAC index. */
    const bool ibm_nibbles = svga->ibm_vga && combine8bits && highres &&
                             (svga->gdcreg[5] & 0x40) && !(svga->attrregs[0x10] & 0x40);

    const int      dwshift   = (highres ? 0 : 1) +
                               ((combine8bits && !highres && svga->lowres && (svga->dots_per_clock == 16)) ? 1 : 0);
    const int      dotwidth  = 1 << dwshift;
    const int      charwidth = dotwidth * ((combine8bits && !svga->packed_4bpp && !ibm_nibbles) ? 4 : 8);
    const uint32_t planemask = 0x11111111 * (uint32_t) (svga->plane_mask);
    const uint32_t blinkmask = (attrblink ? 0x88888888 : 0x0);
    const uint32_t blinkval  = (attrblink && blinked ? 0x88888888 : 0x0);

    /*
       This is actually a 8x 3-bit lookup table,
       preshifted by 2 bits to allow shifting by multiples of 4 bits.

       Anyway, when we perform a planar-to-chunky conversion,
       we keep the pixel values in a scrambled order.
       This lookup table unscrambles them.

       WARNING: Octal values are used here!
     */
    const uint32_t shift_values = (shift4bit
                                       ? ((067452301) << 2)
                                       : shift2bit
                                       ? ((026370415) << 2)
                                       : ((002461357) << 2));

    if ((svga->displine + svga->y_add) < 0)
        return;

    if (svga->force_old_addr)
        changed_offset = (svga->memaddr + (svga->scanline & ~svga->crtc[0x17] & 3) * 0x8000) >> 12;
    else
        changed_offset = svga->remap_func(svga, svga->memaddr) >> 12;

    if (!(svga->changedvram[changed_offset] || svga->changedvram[changed_offset + 1] || svga->fullchange))
        return;
    p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];
    if (p < svga->monitor->target_buffer->line[0])
        return;

    if (svga->render_line_offset) {
        if (svga->render_line_offset > 0) {
            memset(p, svga->overscan_color, (size_t) charwidth * svga->render_line_offset * sizeof(uint32_t));
            p += charwidth * svga->render_line_offset;
        }
    }

    /* The VGA looks up both halves of a 256-color pixel in the palette too. The BIOS has
       it give them back unchanged (PS/2 Model 30 286). */
    const uint32_t *map8     = svga->map8;
    uint8_t         dac_mask = svga->dac_mask;
    uint32_t        palette8[256];

    if (combine8bits && svga_vga_rule(svga, VGA_RULE_PALETTE8) && !svga_render_palette_plain(svga)) {
        for (int c = 0; c < 256; c++)
            palette8[c] = map8[(((svga->attrregs[c >> 4] & 0x0f) << 4) | (svga->attrregs[c & 0x0f] & 0x0f)) & dac_mask];
        map8     = palette8;
        dac_mask = 0xff;
    }

    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    uint32_t col  = svga->gfx_col;
    uint32_t col2 = svga->gfx_col2;

#ifndef SVGA_NO_FAST_PATHS
    /* Packed 8bpp: the nibble shifter puts the bytes of display memory back
       together, so look them up directly. */
    if (combine8bits && shift4bit && !ibm_nibbles && !svga->ati_4color && !svga->packed_4bpp && !svga->half_pixel &&
        (dwshift <= 1) && (loadevery == 1) && (incevery == 1) &&
        (!svga->force_old_addr || ((incbypow2 == 0) && ((svga->crtc[0x17] & 3) == 3)))) {
        const packed8_mask_t mask         = { planemask & ~blinkmask, ~planemask, blinkmask & blinkval, blinkmask };
        const bool           masked       = (planemask != 0xffffffff) || attrblink;
        const uint32_t       display_mask = svga->vram_display_mask;
        const uint32_t       align        = svga->force_old_addr ? ~3u : ~0u;
        const bool           remap        = !svga->force_old_addr && svga->remap_required;
        const bool           vga_remap    = remap && ((display_mask & 0x7fff) == 0x7fff) && svga_render_is_vga_remap(svga);
        const int            last_x       = svga->hdisp + svga->scrollcache;
        uint32_t             memaddr      = svga->memaddr;
        int                  count        = (last_x < 0) ? 0 : ((last_x / charwidth) + 1);

        while (count > 0) {
            uint32_t src    = memaddr & align & display_mask;
            uint32_t stride = 4;
            int      span   = 1;

            if (remap) {
                /* The VGA's remappings move address bits 2-12 up by 0 to 2
                   places and leave them in order; what they do with the others
                   does not change within 8 KB. So the groups there are equally
                   far apart, as they are in mode 13h: 16 bytes. An address
                   beyond the mask is only masked after the first group. */
                src = svga->remap_func(svga, memaddr);
                if (vga_remap && !(memaddr & ~display_mask)) {
                    const int left = (int) ((0x1fff - (memaddr & 0x1fff)) >> 2) + 1;

                    span = (left < count) ? left : count;
                    if (span > 1)
                        stride = svga->remap_func(svga, memaddr + 4) - src;
                }
                src &= display_mask;
            } else if (!(display_mask & (display_mask + 1))) {
                /* Go on to where the address wraps, if the mask only wraps. */
                const uint32_t left = ((display_mask - src) >> 2) + 1;

                span = (left < (uint32_t) count) ? (int) left : count;
            }

            if (highres) {
                if (masked)
                    svga_render_packed8_span(p, &svga->vram[src], map8, span, stride, dac_mask, &mask, false, true);
                else
                    svga_render_packed8_span(p, &svga->vram[src], map8, span, stride, dac_mask, &mask, false, false);
            } else {
                if (masked)
                    svga_render_packed8_span(p, &svga->vram[src], map8, span, stride, dac_mask, &mask, true, true);
                else
                    svga_render_packed8_span(p, &svga->vram[src], map8, span, stride, dac_mask, &mask, true, false);
            }

            p += span * charwidth;
            memaddr = (memaddr + ((uint32_t) span * 4)) & display_mask;
            count -= span;
            svga->gfx_col = p[-1];
        }
        svga->memaddr = memaddr;

        if (svga->render_line_offset < 0)
            svga_render_line_shift_left(svga, charwidth);
        return;
    }
#endif

    uint32_t incr_counter = 0;
    uint32_t load_counter = 0;
    uint32_t edat         = 0;
    uint32_t prev_nibble  = 0;
    for (x = 0; x <= (svga->hdisp + svga->scrollcache); x += charwidth) {
        if (load_counter == 0) {
            /* Find our address */
            if (svga->force_old_addr) {
                addr = ((svga->memaddr & ~0x3) << incbypow2);

                if (incbypow2 == 2) {
                    if (svga->memaddr & (4 << 15))
                        addr |= 0x8;
                    if (svga->memaddr & (4 << 14))
                        addr |= 0x4;
                } else if (incbypow2 == 1) {
                    if ((svga->crtc[0x17] & 0x20)) {
                        if (svga->memaddr & (4 << 15))
                            addr |= 0x4;
                    } else {
                        if (svga->memaddr & (4 << 13))
                            addr |= 0x4;
                    }
                } else {
                    /* Nothing */
                }

                if (!(svga->crtc[0x17] & 0x01))
                    addr = (addr & ~0x8000) | ((svga->scanline & 1) ? 0x8000 : 0);
                if (!(svga->crtc[0x17] & 0x02))
                    addr = (addr & ~0x10000) | ((svga->scanline & 2) ? 0x10000 : 0);
            } else if (svga->remap_required)
                addr = svga->remap_func(svga, svga->memaddr);
            else
                addr = svga->memaddr;

            addr &= svga->vram_display_mask;

            /* Load VRAM */
            edat = *(uint32_t *) &svga->vram[addr];

            /*
               EGA and VGA actually use 4bpp planar as its native format.
               But 4bpp chunky is generally easier to deal with on a modern CPU.
               shift4bit is the native format for this renderer (4bpp chunky).
             */
            if (svga->ati_4color || !shift4bit) {
                if (shift2bit && !svga->ati_4color) {
                    /* Group 2x 2bpp values into 4bpp values */
                    edat = (edat & 0xCCCC3333) | ((edat << 14) & 0x33330000) | ((edat >> 14) & 0x0000CCCC);
                } else {
                    /* Group 4x 1bpp values into 4bpp values */
                    edat = (edat & 0xAA55AA55) | ((edat << 7) & 0x55005500) | ((edat >> 7) & 0x00AA00AA);
                    edat = (edat & 0xCCCC3333) | ((edat << 14) & 0x33330000) | ((edat >> 14) & 0x0000CCCC);
                }
            }
        } else {
            /*
               According to the 82C451 VGA clone chipset datasheet, all 4 planes chain in a ring.
               So, rotate them all around.
               Planar version: edat = (edat >> 8) | (edat << 24);
               Here's the chunky version...
             */
            edat = ((edat >> 1) & 0x77777777) | ((edat << 3) & 0x88888888);
        }
        load_counter += 1;
        if (load_counter >= loadevery)
            load_counter = 0;

        incr_counter += 1;
        if (incr_counter >= incevery) {
            incr_counter = 0;
            svga->memaddr += 4;
            /* DISCREPANCY TODO FIXME 2/4bpp used vram_mask, 8bpp used vram_display_mask --GM */
            svga->memaddr &= svga->vram_display_mask;
        }

        uint32_t current_shift = shift_values;
        uint32_t out_edat      = edat;
        /*
           Apply blink
           FIXME: Confirm blink behaviour on real hardware

           The VGA 4bpp graphics blink logic was a pain to work out.

           If plane 3 is enabled in the attribute controller, then:
           - if bit 3 is 0, then we force the output of it to be 1.
           - if bit 3 is 1, then the output blinks.
           This can be tested with Lotus 1-2-3 release 2.3 with the WYSIWYG addon.

           If plane 3 is disabled in the attribute controller, then the output blinks.
           This can be tested with QBASIC SCREEN 10 - anything using color #2 should
           blink and nothing else.

           If you can simplify the following and have it still work, give yourself a medal.
         */
        out_edat = ((out_edat & planemask & ~blinkmask) | ((out_edat | ~planemask) & blinkmask & blinkval)) ^ blinkmask;

        for (int i = 0; i < (8 + (svga->ati_4color ? 8 : 0)); i += (svga->ati_4color ? 4 : 2)) {
            /*
               c0 denotes the first 4bpp pixel shifted, while c1 denotes the second.
               For 8bpp modes, the first 4bpp pixel is the upper 4 bits.
             */
            uint32_t c0 = (out_edat >> (current_shift & 0x1C)) & 0xF;
            current_shift >>= 3;
            uint32_t c1 = (out_edat >> (current_shift & 0x1C)) & 0xF;
            current_shift >>= 3;

            if (svga->ati_4color) {
                uint32_t  q[4];
                q[0]      = svga->pallook[svga->egapal[(c0 & 0x0c) >> 2]];
                q[1]      = svga->pallook[svga->egapal[c0 & 0x03]];
                q[2]      = svga->pallook[svga->egapal[(c1 & 0x0c) >> 2]];
                q[3]      = svga->pallook[svga->egapal[c1 & 0x03]];

                const int outoffs = i << dwshift;
                for (int ch = 0; ch < 4; ch++) {
                    for (int subx = 0; subx < dotwidth; subx++)
                        p[outoffs + subx + (dotwidth * ch)] = q[ch];
                }
            } else if (ibm_nibbles) {
                /* Model the DAC input as a sliding pair. Repeated 11h
                   selects 11h, while 12h alternates 21h and 12h. */
                p[i]        = map8[((prev_nibble << 4) | c0) & dac_mask];
                p[i + 1]    = map8[((c0 << 4) | c1) & dac_mask];
                prev_nibble = c1;
            } else if (combine8bits) {
                if (svga->packed_4bpp) {
                    uint32_t  p0;
                    uint32_t  p1;
                    if (svga->packed_4bpp == 2) {
                        const uint32_t left = c1;

                        c1 = c0;
                        c0 = left;
                    }
                    if (svga->half_pixel) {
                        col                 &= 0xf0;
                        col                 |= (c0 >> 4) & 0xff;
                        col2                 = (c0 << 4) & 0xff;
                        col2                |= (c1 >> 4) & 0xff;
                        p0                  = map8[col & dac_mask];
                        p1                  = map8[col2 & dac_mask];
                        col                 = (c1 << 4) & 0xff;
                    } else {
                        p0                = map8[c0 & dac_mask];
                        p1                = map8[c1 & dac_mask];
                        col                 = p1;
                    }
                    const int outoffs = i << dwshift;
                    for (int subx = 0; subx < dotwidth; subx++)
                        p[outoffs + subx] = p0;
                    for (int subx = 0; subx < dotwidth; subx++)
                        p[outoffs + subx + dotwidth] = p1;
                } else {
                    uint32_t  ccombined = (c0 << 4) | c1;
                    uint32_t  p0;
                    if (svga->half_pixel) {
                        col                 &= 0xf0;
                        col                 |= (ccombined >> 4) & 0xff;
                        p0                  = map8[col & dac_mask];
                        col                 = (ccombined << 4) & 0xff;
                    } else {
                        p0                  = map8[ccombined & dac_mask];
                        col                 = p0;
                    }
                    const int outoffs   = (i >> 1) << dwshift;
                    for (int subx = 0; subx < dotwidth; subx++)
                        p[outoffs + subx] = p0;
                }
            } else {
                uint32_t  p0      = svga->pallook[svga->egapal[c0] & svga->dac_mask];
                uint32_t  p1      = svga->pallook[svga->egapal[c1] & svga->dac_mask];
                const int outoffs = i << dwshift;
                for (int subx = 0; subx < dotwidth; subx++)
                    p[outoffs + subx] = p0;
                for (int subx = 0; subx < dotwidth; subx++)
                    p[outoffs + subx + dotwidth] = p1;
                if ((x + i - svga->scrollcache) & 0x01)
                    /* The lower 4 bits are undefined at this point. */
                    col = c1 << 4;
                else
                    col = (c0 << 4) | c1;
            }
        }

        if (svga->ati_4color)
            p += (charwidth << 1);
            // p += charwidth;
        else
            p += charwidth;
    }
    svga->gfx_col  = col;
    svga->gfx_col2 = col2;

    if (svga->render_line_offset < 0)
        svga_render_line_shift_left(svga, charwidth);
}

/*
   Remap these to the paletted renderer
   (*, highres, combine8bits)
 */
void svga_render_2bpp_lowres(svga_t *svga) { svga_render_indexed_gfx(svga, false, false); }
void svga_render_2bpp_highres(svga_t *svga) { svga_render_indexed_gfx(svga, true, false); }
void svga_render_4bpp_lowres(svga_t *svga) { svga_render_indexed_gfx(svga, false, false); }
void svga_render_4bpp_highres(svga_t *svga) { svga_render_indexed_gfx(svga, true, false); }
void svga_render_8bpp_lowres(svga_t *svga) { svga_render_indexed_gfx(svga, false, true); }
void svga_render_8bpp_highres(svga_t *svga) { svga_render_indexed_gfx(svga, true, true); }

void
svga_render_4bpp_tseng_highres(svga_t *svga)
{
    int       changed_offset;
    int       x;
    int       oddeven;
    uint32_t  addr;
    uint32_t *p;
    uint8_t   edat[4];
    uint8_t   dat;
    uint32_t  changed_addr;

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (svga->force_old_addr) {
        changed_offset = (svga->memaddr + (svga->scanline & ~svga->crtc[0x17] & 3) * 0x8000) >> 12;

        if (svga->changedvram[changed_offset] || svga->changedvram[changed_offset + 1] || svga->fullchange) {
            p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

            if (svga->firstline_draw == 2000)
                svga->firstline_draw = svga->displine;
            svga->lastline_draw = svga->displine;

            for (x = 0; x <= (svga->hdisp + svga->scrollcache); x += 8) {
                addr    = svga->memaddr;
                oddeven = 0;

                if (!(svga->crtc[0x17] & 0x40)) {
                    addr = (addr << 1) & svga->vram_mask;

                    if (svga->seqregs[1] & 4)
                        oddeven = (addr & 4) ? 1 : 0;

                    addr &= ~7;

                    if ((svga->crtc[0x17] & 0x20) && (svga->memaddr & 0x20000))
                        addr |= 4;
                    if (!(svga->crtc[0x17] & 0x20) && (svga->memaddr & 0x8000))
                        addr |= 4;
                }

                if (!(svga->crtc[0x17] & 0x01))
                    addr = (addr & ~0x8000) | ((svga->scanline & 1) ? 0x8000 : 0);
                if (!(svga->crtc[0x17] & 0x02))
                    addr = (addr & ~0x10000) | ((svga->scanline & 2) ? 0x10000 : 0);

                if (svga->seqregs[1] & 4) {
                    edat[0] = svga->vram[addr | oddeven];
                    edat[2] = svga->vram[addr | oddeven | 0x2];
                    edat[1] = edat[3] = 0;
                    svga->memaddr += 2;
                } else {
                    *(uint32_t *) (&edat[0]) = *(uint32_t *) (&svga->vram[addr]);
                    svga->memaddr += 4;
                }
                svga->memaddr &= svga->vram_mask;

                dat  = edatlookup[edat[0] >> 6][edat[1] >> 6] | (edatlookup[edat[2] >> 6][edat[3] >> 6] << 2);
                p[0] = svga->pallook[svga->egapal[(dat >> 4) & svga->plane_mask]];
                p[1] = svga->pallook[svga->egapal[dat & svga->plane_mask]];
                dat  = edatlookup[(edat[0] >> 4) & 3][(edat[1] >> 4) & 3] | (edatlookup[(edat[2] >> 4) & 3][(edat[3] >> 4) & 3] << 2);
                p[2] = svga->pallook[svga->egapal[(dat >> 4) & svga->plane_mask]];
                p[3] = svga->pallook[svga->egapal[dat & svga->plane_mask]];
                dat  = edatlookup[(edat[0] >> 2) & 3][(edat[1] >> 2) & 3] | (edatlookup[(edat[2] >> 2) & 3][(edat[3] >> 2) & 3] << 2);
                p[4] = svga->pallook[svga->egapal[(dat >> 4) & svga->plane_mask]];
                p[5] = svga->pallook[svga->egapal[dat & svga->plane_mask]];
                dat  = edatlookup[edat[0] & 3][edat[1] & 3] | (edatlookup[edat[2] & 3][edat[3] & 3] << 2);
                p[6] = svga->pallook[svga->egapal[(dat >> 4) & svga->plane_mask]];
                p[7] = svga->pallook[svga->egapal[dat & svga->plane_mask]];

                p += 8;
            }
        }
    } else {
        changed_addr = svga->remap_func(svga, svga->memaddr);

        if (svga->changedvram[changed_addr >> 12] || svga->changedvram[(changed_addr >> 12) + 1] || svga->fullchange) {
            p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

            if (svga->firstline_draw == 2000)
                svga->firstline_draw = svga->displine;
            svga->lastline_draw = svga->displine;

            for (x = 0; x <= (svga->hdisp + svga->scrollcache); x += 8) {
                addr    = svga->remap_func(svga, svga->memaddr);
                oddeven = 0;

                if (svga->seqregs[1] & 4) {
                    oddeven = (addr & 4) ? 1 : 0;
                    edat[0] = svga->vram[addr | oddeven];
                    edat[2] = svga->vram[addr | oddeven | 0x2];
                    edat[1] = edat[3] = 0;
                    svga->memaddr += 2;
                } else {
                    *(uint32_t *) (&edat[0]) = *(uint32_t *) (&svga->vram[addr]);
                    svga->memaddr += 4;
                }
                svga->memaddr &= svga->vram_mask;

                dat  = edatlookup[edat[0] >> 6][edat[1] >> 6] | (edatlookup[edat[2] >> 6][edat[3] >> 6] << 2);
                p[0] = svga->pallook[svga->egapal[(dat >> 4) & svga->plane_mask]];
                p[1] = svga->pallook[svga->egapal[dat & svga->plane_mask]];
                dat  = edatlookup[(edat[0] >> 4) & 3][(edat[1] >> 4) & 3] | (edatlookup[(edat[2] >> 4) & 3][(edat[3] >> 4) & 3] << 2);
                p[2] = svga->pallook[svga->egapal[(dat >> 4) & svga->plane_mask]];
                p[3] = svga->pallook[svga->egapal[dat & svga->plane_mask]];
                dat  = edatlookup[(edat[0] >> 2) & 3][(edat[1] >> 2) & 3] | (edatlookup[(edat[2] >> 2) & 3][(edat[3] >> 2) & 3] << 2);
                p[4] = svga->pallook[svga->egapal[(dat >> 4) & svga->plane_mask]];
                p[5] = svga->pallook[svga->egapal[dat & svga->plane_mask]];
                dat  = edatlookup[edat[0] & 3][edat[1] & 3] | (edatlookup[edat[2] & 3][edat[3] & 3] << 2);
                p[6] = svga->pallook[svga->egapal[(dat >> 4) & svga->plane_mask]];
                p[7] = svga->pallook[svga->egapal[dat & svga->plane_mask]];

                p += 8;
            }
        }
    }
}

void
svga_render_8bpp_clone_highres(svga_t *svga)
{
    int       x;
    uint32_t *p;
    uint32_t  dat;
    uint32_t  changed_addr;
    uint32_t  addr;

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (svga->force_old_addr) {
        if (svga->changedvram[svga->memaddr >> 12] || svga->changedvram[(svga->memaddr >> 12) + 1] || svga->fullchange) {
            p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

            if (svga->firstline_draw == 2000)
                svga->firstline_draw = svga->displine;
            svga->lastline_draw = svga->displine;

            for (x = 0; x <= (svga->hdisp /* + svga->scrollcache*/); x += 8) {
                dat  = *(uint32_t *) (&svga->vram[svga->memaddr & svga->vram_display_mask]);
                p[0] = svga->map8[dat & svga->dac_mask & 0xff];
                p[1] = svga->map8[(dat >> 8) & svga->dac_mask & 0xff];
                p[2] = svga->map8[(dat >> 16) & svga->dac_mask & 0xff];
                p[3] = svga->map8[(dat >> 24) & svga->dac_mask & 0xff];

                dat  = *(uint32_t *) (&svga->vram[(svga->memaddr + 4) & svga->vram_display_mask]);
                p[4] = svga->map8[dat & svga->dac_mask & 0xff];
                p[5] = svga->map8[(dat >> 8) & svga->dac_mask & 0xff];
                p[6] = svga->map8[(dat >> 16) & svga->dac_mask & 0xff];
                p[7] = svga->map8[(dat >> 24) & svga->dac_mask & 0xff];

                svga->memaddr += 8;
                p += 8;
            }
            svga->memaddr &= svga->vram_display_mask;
        }
    } else {
        changed_addr = svga->remap_func(svga, svga->memaddr);

        if (svga->changedvram[changed_addr >> 12] || svga->changedvram[(changed_addr >> 12) + 1] || svga->fullchange) {
            p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

            if (svga->firstline_draw == 2000)
                svga->firstline_draw = svga->displine;
            svga->lastline_draw = svga->displine;

            if (!svga->remap_required) {
                for (x = 0; x <= (svga->hdisp /* + svga->scrollcache*/); x += 8) {
                    dat  = *(uint32_t *) (&svga->vram[svga->memaddr & svga->vram_display_mask]);
                    p[0] = svga->map8[dat & svga->dac_mask & 0xff];
                    p[1] = svga->map8[(dat >> 8) & svga->dac_mask & 0xff];
                    p[2] = svga->map8[(dat >> 16) & svga->dac_mask & 0xff];
                    p[3] = svga->map8[(dat >> 24) & svga->dac_mask & 0xff];

                    dat  = *(uint32_t *) (&svga->vram[(svga->memaddr + 4) & svga->vram_display_mask]);
                    p[4] = svga->map8[dat & svga->dac_mask & 0xff];
                    p[5] = svga->map8[(dat >> 8) & svga->dac_mask & 0xff];
                    p[6] = svga->map8[(dat >> 16) & svga->dac_mask & 0xff];
                    p[7] = svga->map8[(dat >> 24) & svga->dac_mask & 0xff];

                    svga->memaddr += 8;
                    p += 8;
                }
            } else {
                for (x = 0; x <= (svga->hdisp /* + svga->scrollcache*/); x += 4) {
                    addr = svga->remap_func(svga, svga->memaddr);
                    dat  = *(uint32_t *) (&svga->vram[addr & svga->vram_display_mask]);
                    p[0] = svga->map8[dat & svga->dac_mask & 0xff];
                    p[1] = svga->map8[(dat >> 8) & svga->dac_mask & 0xff];
                    p[2] = svga->map8[(dat >> 16) & svga->dac_mask & 0xff];
                    p[3] = svga->map8[(dat >> 24) & svga->dac_mask & 0xff];

                    svga->memaddr += 4;
                    p += 4;
                }
            }
            svga->memaddr &= svga->vram_display_mask;
        }
    }
}

/* svga_render_8bpp_clone_highres() with each pixel drawn twice, for a
   double-scanned low resolution mode whose width svga_recalctimings() has
   doubled (hdisp counts output pixels). */
void
svga_render_8bpp_clone_lowres(svga_t *svga)
{
    int       x;
    uint32_t *p;
    uint32_t  dat;
    uint32_t  changed_addr;
    uint32_t  addr;

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (svga->force_old_addr) {
        if (svga->changedvram[svga->memaddr >> 12] || svga->changedvram[(svga->memaddr >> 12) + 1] || svga->fullchange) {
            p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

            if (svga->firstline_draw == 2000)
                svga->firstline_draw = svga->displine;
            svga->lastline_draw = svga->displine;

            for (x = 0; x <= (svga->hdisp /* + svga->scrollcache*/); x += 16) {
                dat  = *(uint32_t *) (&svga->vram[svga->memaddr & svga->vram_display_mask]);
                p[0] = p[1] = svga->map8[dat & svga->dac_mask & 0xff];
                p[2] = p[3] = svga->map8[(dat >> 8) & svga->dac_mask & 0xff];
                p[4] = p[5] = svga->map8[(dat >> 16) & svga->dac_mask & 0xff];
                p[6] = p[7] = svga->map8[(dat >> 24) & svga->dac_mask & 0xff];

                dat    = *(uint32_t *) (&svga->vram[(svga->memaddr + 4) & svga->vram_display_mask]);
                p[8]  = p[9]  = svga->map8[dat & svga->dac_mask & 0xff];
                p[10] = p[11] = svga->map8[(dat >> 8) & svga->dac_mask & 0xff];
                p[12] = p[13] = svga->map8[(dat >> 16) & svga->dac_mask & 0xff];
                p[14] = p[15] = svga->map8[(dat >> 24) & svga->dac_mask & 0xff];

                svga->memaddr += 8;
                p += 16;
            }
            svga->memaddr &= svga->vram_display_mask;
        }
    } else {
        changed_addr = svga->remap_func(svga, svga->memaddr);

        if (svga->changedvram[changed_addr >> 12] || svga->changedvram[(changed_addr >> 12) + 1] || svga->fullchange) {
            p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

            if (svga->firstline_draw == 2000)
                svga->firstline_draw = svga->displine;
            svga->lastline_draw = svga->displine;

            if (!svga->remap_required) {
                for (x = 0; x <= (svga->hdisp /* + svga->scrollcache*/); x += 16) {
                    dat  = *(uint32_t *) (&svga->vram[svga->memaddr & svga->vram_display_mask]);
                    p[0] = p[1] = svga->map8[dat & svga->dac_mask & 0xff];
                    p[2] = p[3] = svga->map8[(dat >> 8) & svga->dac_mask & 0xff];
                    p[4] = p[5] = svga->map8[(dat >> 16) & svga->dac_mask & 0xff];
                    p[6] = p[7] = svga->map8[(dat >> 24) & svga->dac_mask & 0xff];

                    dat    = *(uint32_t *) (&svga->vram[(svga->memaddr + 4) & svga->vram_display_mask]);
                    p[8]  = p[9]  = svga->map8[dat & svga->dac_mask & 0xff];
                    p[10] = p[11] = svga->map8[(dat >> 8) & svga->dac_mask & 0xff];
                    p[12] = p[13] = svga->map8[(dat >> 16) & svga->dac_mask & 0xff];
                    p[14] = p[15] = svga->map8[(dat >> 24) & svga->dac_mask & 0xff];

                    svga->memaddr += 8;
                    p += 16;
                }
            } else {
                for (x = 0; x <= (svga->hdisp /* + svga->scrollcache*/); x += 8) {
                    addr = svga->remap_func(svga, svga->memaddr);
                    dat  = *(uint32_t *) (&svga->vram[addr & svga->vram_display_mask]);
                    p[0] = p[1] = svga->map8[dat & svga->dac_mask & 0xff];
                    p[2] = p[3] = svga->map8[(dat >> 8) & svga->dac_mask & 0xff];
                    p[4] = p[5] = svga->map8[(dat >> 16) & svga->dac_mask & 0xff];
                    p[6] = p[7] = svga->map8[(dat >> 24) & svga->dac_mask & 0xff];

                    svga->memaddr += 4;
                    p += 8;
                }
            }
            svga->memaddr &= svga->vram_display_mask;
        }
    }
}

// TODO: Integrate more of this into the generic paletted renderer --GM
#if 0
void
svga_render_8bpp_lowres(svga_t *svga)
{
    int       x;
    uint32_t *p;
    uint32_t  dat;
    uint32_t  changed_addr;
    uint32_t  addr;

    if ((svga->displine + svga->y_add) < 0)
        return;

    if (svga->force_old_addr) {
        if (svga->changedvram[svga->memaddr >> 12] || svga->changedvram[(svga->memaddr >> 12) + 1] || svga->fullchange) {
            p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

            if (svga->firstline_draw == 2000)
                svga->firstline_draw = svga->displine;
            svga->lastline_draw = svga->displine;

            for (x = 0; x <= (svga->hdisp + svga->scrollcache); x += 8) {
                dat = *(uint32_t *) (&svga->vram[svga->memaddr & svga->vram_display_mask]);

                p[0] = p[1] = svga->map8[dat & 0xff];
                p[2] = p[3] = svga->map8[(dat >> 8) & 0xff];
                p[4] = p[5] = svga->map8[(dat >> 16) & 0xff];
                p[6] = p[7] = svga->map8[(dat >> 24) & 0xff];

                svga->memaddr += 4;
                p += 8;
            }
            svga->memaddr &= svga->vram_display_mask;
        }
    } else {
        changed_addr = svga->remap_func(svga, svga->memaddr);

        if (svga->changedvram[changed_addr >> 12] || svga->changedvram[(changed_addr >> 12) + 1] || svga->fullchange) {
            p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

            if (svga->firstline_draw == 2000)
                svga->firstline_draw = svga->displine;
            svga->lastline_draw = svga->displine;

            if (!svga->remap_required) {
                for (x = 0; x <= (svga->hdisp + svga->scrollcache); x += 8) {
                    dat  = *(uint32_t *) (&svga->vram[svga->memaddr & svga->vram_display_mask]);
                    p[0] = p[1] = svga->map8[dat & svga->dac_mask & 0xff];
                    p[2] = p[3] = svga->map8[(dat >> 8) & svga->dac_mask & 0xff];
                    p[4] = p[5] = svga->map8[(dat >> 16) & svga->dac_mask & 0xff];
                    p[6] = p[7] = svga->map8[(dat >> 24) & svga->dac_mask & 0xff];

                    svga->memaddr += 4;
                    p += 8;
                }
            } else {
                for (x = 0; x <= (svga->hdisp + svga->scrollcache); x += 8) {
                    addr = svga->remap_func(svga, svga->memaddr);
                    dat  = *(uint32_t *) (&svga->vram[addr & svga->vram_display_mask]);
                    p[0] = p[1] = svga->map8[dat & svga->dac_mask & 0xff];
                    p[2] = p[3] = svga->map8[(dat >> 8) & svga->dac_mask & 0xff];
                    p[4] = p[5] = svga->map8[(dat >> 16) & svga->dac_mask & 0xff];
                    p[6] = p[7] = svga->map8[(dat >> 24) & svga->dac_mask & 0xff];

                    svga->memaddr += 4;
                    p += 8;
                }
            }
            svga->memaddr &= svga->vram_display_mask;
        }
    }
}

void
svga_render_8bpp_highres(svga_t *svga)
{
    int       x;
    uint32_t *p;
    uint32_t  dat;
    uint32_t  changed_addr;
    uint32_t  addr;

    if ((svga->displine + svga->y_add) < 0)
        return;

    if (svga->force_old_addr) {
        if (svga->changedvram[svga->memaddr >> 12] || svga->changedvram[(svga->memaddr >> 12) + 1] || svga->fullchange) {
            p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

            if (svga->firstline_draw == 2000)
                svga->firstline_draw = svga->displine;
            svga->lastline_draw = svga->displine;

            for (x = 0; x <= (svga->hdisp /* + svga->scrollcache*/); x += 8) {
                dat  = *(uint32_t *) (&svga->vram[svga->memaddr & svga->vram_display_mask]);
                p[0] = svga->map8[dat & svga->dac_mask & 0xff];
                p[1] = svga->map8[(dat >> 8) & svga->dac_mask & 0xff];
                p[2] = svga->map8[(dat >> 16) & svga->dac_mask & 0xff];
                p[3] = svga->map8[(dat >> 24) & svga->dac_mask & 0xff];

                dat  = *(uint32_t *) (&svga->vram[(svga->memaddr + 4) & svga->vram_display_mask]);
                p[4] = svga->map8[dat & svga->dac_mask & 0xff];
                p[5] = svga->map8[(dat >> 8) & svga->dac_mask & 0xff];
                p[6] = svga->map8[(dat >> 16) & svga->dac_mask & 0xff];
                p[7] = svga->map8[(dat >> 24) & svga->dac_mask & 0xff];

                svga->memaddr += 8;
                p += 8;
            }
            svga->memaddr &= svga->vram_display_mask;
        }
    } else {
        changed_addr = svga->remap_func(svga, svga->memaddr);

        if (svga->changedvram[changed_addr >> 12] || svga->changedvram[(changed_addr >> 12) + 1] || svga->fullchange) {
            p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

            if (svga->firstline_draw == 2000)
                svga->firstline_draw = svga->displine;
            svga->lastline_draw = svga->displine;

            if (!svga->remap_required) {
                for (x = 0; x <= (svga->hdisp /* + svga->scrollcache*/); x += 8) {
                    dat  = *(uint32_t *) (&svga->vram[svga->memaddr & svga->vram_display_mask]);
                    p[0] = svga->map8[dat & svga->dac_mask & 0xff];
                    p[1] = svga->map8[(dat >> 8) & svga->dac_mask & 0xff];
                    p[2] = svga->map8[(dat >> 16) & svga->dac_mask & 0xff];
                    p[3] = svga->map8[(dat >> 24) & svga->dac_mask & 0xff];

                    dat  = *(uint32_t *) (&svga->vram[(svga->memaddr + 4) & svga->vram_display_mask]);
                    p[4] = svga->map8[dat & svga->dac_mask & 0xff];
                    p[5] = svga->map8[(dat >> 8) & svga->dac_mask & 0xff];
                    p[6] = svga->map8[(dat >> 16) & svga->dac_mask & 0xff];
                    p[7] = svga->map8[(dat >> 24) & svga->dac_mask & 0xff];

                    svga->memaddr += 8;
                    p += 8;
                }
            } else {
                for (x = 0; x <= (svga->hdisp /* + svga->scrollcache*/); x += 4) {
                    addr = svga->remap_func(svga, svga->memaddr);
                    dat  = *(uint32_t *) (&svga->vram[addr & svga->vram_display_mask]);
                    p[0] = svga->map8[dat & svga->dac_mask & 0xff];
                    p[1] = svga->map8[(dat >> 8) & svga->dac_mask & 0xff];
                    p[2] = svga->map8[(dat >> 16) & svga->dac_mask & 0xff];
                    p[3] = svga->map8[(dat >> 24) & svga->dac_mask & 0xff];

                    svga->memaddr += 4;
                    p += 4;
                }
            }
            svga->memaddr &= svga->vram_display_mask;
        }
    }
}
#endif

void
svga_render_8bpp_tseng_lowres(svga_t *svga)
{
    uint32_t *p;
    uint32_t  dat;

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (svga->changedvram[svga->memaddr >> 12] || svga->changedvram[(svga->memaddr >> 12) + 1] || svga->fullchange || svga->render_line_offset) {
        p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

        if (svga->firstline_draw == 2000)
            svga->firstline_draw = svga->displine;
        svga->lastline_draw = svga->displine;

        if (svga->render_line_offset) {
            if (svga->render_line_offset > 0) {
                memset(p, svga->overscan_color, 8 * svga->render_line_offset * sizeof(uint32_t));
                p += 8 * svga->render_line_offset;
            }
        }

        for (int x = 0; x <= (svga->hdisp + svga->scrollcache); x += 8) {
            dat = *(uint32_t *) (&svga->vram[svga->memaddr & svga->vram_display_mask]);
            if (svga->attrregs[0x10] & 0x80)
                dat = (dat & ~0xf0) | ((svga->attrregs[0x14] & 0x0f) << 4);
            p[0] = p[1] = svga->map8[dat & svga->dac_mask & 0xff];
            dat >>= 8;
            if (svga->attrregs[0x10] & 0x80)
                dat = (dat & ~0xf0) | ((svga->attrregs[0x14] & 0x0f) << 4);
            p[2] = p[3] = svga->map8[dat & svga->dac_mask & 0xff];
            dat >>= 8;
            if (svga->attrregs[0x10] & 0x80)
                dat = (dat & ~0xf0) | ((svga->attrregs[0x14] & 0x0f) << 4);
            p[4] = p[5] = svga->map8[dat & svga->dac_mask & 0xff];
            dat >>= 8;
            if (svga->attrregs[0x10] & 0x80)
                dat = (dat & ~0xf0) | ((svga->attrregs[0x14] & 0x0f) << 4);
            p[6] = p[7] = svga->map8[dat & svga->dac_mask & 0xff];

            svga->memaddr += 4;
            p += 8;
        }
        if (svga->render_line_offset < 0) {
            uint32_t *orig_line = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];
            memmove(orig_line, orig_line + (8 * -svga->render_line_offset), (svga->hdisp) * 4);
            memset((orig_line + svga->hdisp) - (8 * -svga->render_line_offset), svga->overscan_color, 8 * -svga->render_line_offset * 4);
        }
        svga->memaddr &= svga->vram_display_mask;
    }
}

void
svga_render_8bpp_tseng_highres(svga_t *svga)
{
    uint32_t *p;
    uint32_t  dat;

    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    if (svga->changedvram[svga->memaddr >> 12] || svga->changedvram[(svga->memaddr >> 12) + 1] || svga->fullchange || svga->render_line_offset) {
        p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];

        if (svga->firstline_draw == 2000)
            svga->firstline_draw = svga->displine;
        svga->lastline_draw = svga->displine;

        if (svga->render_line_offset) {
            if (svga->render_line_offset > 0) {
                memset(p, svga->overscan_color, 8 * svga->render_line_offset * sizeof(uint32_t));
                p += 8 * svga->render_line_offset;
            }
        }

        for (int x = 0; x <= (svga->hdisp /* + svga->scrollcache*/); x += 8) {
            dat = *(uint32_t *) (&svga->vram[svga->memaddr & svga->vram_display_mask]);
            if (svga->attrregs[0x10] & 0x80)
                dat = (dat & ~0xf0) | ((svga->attrregs[0x14] & 0x0f) << 4);
            p[0] = svga->map8[dat & svga->dac_mask & 0xff];
            dat >>= 8;
            if (svga->attrregs[0x10] & 0x80)
                dat = (dat & ~0xf0) | ((svga->attrregs[0x14] & 0x0f) << 4);
            p[1] = svga->map8[dat & svga->dac_mask & 0xff];
            dat >>= 8;
            if (svga->attrregs[0x10] & 0x80)
                dat = (dat & ~0xf0) | ((svga->attrregs[0x14] & 0x0f) << 4);
            p[2] = svga->map8[dat & svga->dac_mask & 0xff];
            dat >>= 8;
            if (svga->attrregs[0x10] & 0x80)
                dat = (dat & ~0xf0) | ((svga->attrregs[0x14] & 0x0f) << 4);
            p[3] = svga->map8[dat & svga->dac_mask & 0xff];

            dat = *(uint32_t *) (&svga->vram[(svga->memaddr + 4) & svga->vram_display_mask]);
            if (svga->attrregs[0x10] & 0x80)
                dat = (dat & ~0xf0) | ((svga->attrregs[0x14] & 0x0f) << 4);
            p[4] = svga->map8[dat & svga->dac_mask & 0xff];
            dat >>= 8;
            if (svga->attrregs[0x10] & 0x80)
                dat = (dat & ~0xf0) | ((svga->attrregs[0x14] & 0x0f) << 4);
            p[5] = svga->map8[dat & svga->dac_mask & 0xff];
            dat >>= 8;
            if (svga->attrregs[0x10] & 0x80)
                dat = (dat & ~0xf0) | ((svga->attrregs[0x14] & 0x0f) << 4);
            p[6] = svga->map8[dat & svga->dac_mask & 0xff];
            dat >>= 8;
            if (svga->attrregs[0x10] & 0x80)
                dat = (dat & ~0xf0) | ((svga->attrregs[0x14] & 0x0f) << 4);
            p[7] = svga->map8[dat & svga->dac_mask & 0xff];

            svga->memaddr += 8;
            p += 8;
        }

        if (svga->render_line_offset < 0) {
            uint32_t *orig_line = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];
            memmove(orig_line, orig_line + (8 * -svga->render_line_offset), (svga->hdisp) * 4);
            memset((orig_line + svga->hdisp) - (8 * -svga->render_line_offset), svga->overscan_color, 8 * -svga->render_line_offset * 4);
        }

        svga->memaddr &= svga->vram_display_mask;
    }
}

/* ------------------------------------------------------------------------
   Direct colour
   ------------------------------------------------------------------------ */

uint32_t
svga_conv_16to32(UNUSED(struct svga_t *svga), uint16_t color, uint8_t bpp)
{
    return (bpp == 15) ? video_15to32[color] : video_16to32[color];
}

/* Where to draw the current line; NULL if there is nowhere to. */
static inline uint32_t *
svga_render_target(const svga_t *svga)
{
    if (((svga->displine + svga->y_add) < 0) ||
        (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return NULL;

    return &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];
}

/* Whether the line has to be drawn; marks it as drawn if so. */
static inline bool
svga_render_line_changed(svga_t *svga, uint32_t changed_addr, int bytes_per_pixel)
{
    if (!svga_line_changed(svga, changed_addr, bytes_per_pixel))
        return false;

    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    return true;
}

/* How many of count units of 4 bytes can be read in one go from addr, which
   is within the mask: up to where the address wraps. The last unit may reach
   up to 3 bytes past the mask, into the spare page of display memory. A mask
   that does more than wrap is applied to every unit. */
static inline int
svga_render_span(uint32_t addr, uint32_t mask, int count)
{
#ifdef SVGA_NO_FAST_PATHS
    return 1;
#else
    uint32_t left;

    if (mask & (mask + 1))
        return 1;

    left = ((mask - addr) >> 2) + 1;
    return (left < (uint32_t) count) ? (int) left : count;
#endif
}

static inline uint32_t
svga_render_read32(const uint8_t *src)
{
    uint32_t dat;

    memcpy(&dat, src, sizeof(dat));
    return dat;
}

/* The colour table of the default 15/16bpp conversion; NULL for cards that
   have their own. */
static inline const uint32_t *
svga_render_16bpp_table(const svga_t *svga, int bpp)
{
#ifndef SVGA_NO_FAST_PATHS
    if (svga->conv_16to32 == svga_conv_16to32)
        return (bpp == 15) ? video_15to32 : video_16to32;
#endif
    return NULL;
}

/* Draws count pixels of 15/16bpp. With mix, bit 15 selects the palette. */
static inline void
svga_render_16bit_span(svga_t *svga, uint32_t *restrict p, const uint8_t *restrict src, int count,
                       const uint32_t *restrict table, const int bpp, const bool doubled, const bool mix)
{
    for (int i = 0; i < count; i++) {
        uint16_t color;
        uint32_t pixel;

        memcpy(&color, &src[i * 2], sizeof(color));
        if (mix && (color & 0x8000))
            pixel = svga->pallook[color & 0xff];
        else
            pixel = table ? table[color] : svga->conv_16to32(svga, color, bpp);

        if (doubled)
            p[i * 2] = p[(i * 2) + 1] = pixel;
        else
            p[i] = pixel;
    }
}

static inline void
svga_render_16bit(svga_t *svga, const int bpp, const bool doubled, const bool mix)
{
    uint32_t *p = svga_render_target(svga);

    if (p == NULL)
        return;

    const bool direct = mix || svga->force_old_addr;

    if (!svga_render_line_changed(svga, direct ? svga->memaddr : svga->remap_func(svga, svga->memaddr), 2))
        return;

    const uint8_t  *vram    = svga->vram;
    const uint32_t  mask    = svga->vram_display_mask;
    const uint32_t  memaddr = svga->memaddr;
    const uint32_t *table   = svga_render_16bpp_table(svga, bpp);
    const bool      remap   = !direct && svga->remap_required;
    const int       last_x  = svga->hdisp + svga->scrollcache;
    /* Pixels are drawn in groups: the line ends with a whole one. */
    const int       group   = remap ? 2 : (doubled ? 4 : 8);
    const int       pairs   = (last_x < 0) ? 0 : (((last_x / group) + 1) * (group / 2));
    const int       width   = doubled ? 4 : 2;

    for (int i = 0; i < pairs;) {
        uint32_t addr = memaddr + ((uint32_t) i * 4);
        int      span = 1;

        if (remap)
            addr = svga->remap_func(svga, addr) & mask;
        else {
            addr &= mask;
            span = svga_render_span(addr, mask, pairs - i);
        }

        if (table)
            svga_render_16bit_span(svga, p, &vram[addr], span * 2, table, bpp, doubled, mix);
        else
            svga_render_16bit_span(svga, p, &vram[addr], span * 2, NULL, bpp, doubled, mix);
        p += span * width;
        i += span;
    }
    svga->memaddr = (memaddr + ((uint32_t) pairs * 4)) & mask;
}

void svga_render_15bpp_lowres(svga_t *svga) { svga_render_16bit(svga, 15, true, false); }
void svga_render_15bpp_highres(svga_t *svga) { svga_render_16bit(svga, 15, false, false); }
void svga_render_15bpp_mix_lowres(svga_t *svga) { svga_render_16bit(svga, 15, true, true); }
void svga_render_15bpp_mix_highres(svga_t *svga) { svga_render_16bit(svga, 15, false, true); }
void svga_render_16bpp_lowres(svga_t *svga) { svga_render_16bit(svga, 16, true, false); }
void svga_render_16bpp_highres(svga_t *svga) { svga_render_16bit(svga, 16, false, false); }

/* Stores a 24-bit colour, through the look-up table if there is one, and
   returns the place of the next. */
static inline uint32_t *
svga_render_put(uint32_t *restrict p, const uint32_t *restrict lut, uint32_t color, const bool doubled)
{
    const uint32_t pixel = lut ? svga_lut_apply(lut, color) : color;

    *p++ = pixel;
    if (doubled)
        *p++ = pixel;
    return p;
}

/* Four pixels from the 12 bytes in three words. */
static inline uint32_t *
svga_render_24bit_group(uint32_t *restrict p, const uint32_t *restrict lut, uint32_t dat0, uint32_t dat1, uint32_t dat2, const bool doubled)
{
    p = svga_render_put(p, lut, dat0 & 0xffffff, doubled);
    p = svga_render_put(p, lut, (dat0 >> 24) | ((dat1 & 0xffff) << 8), doubled);
    p = svga_render_put(p, lut, (dat1 >> 16) | ((dat2 & 0xff) << 16), doubled);
    return svga_render_put(p, lut, dat2 >> 8, doubled);
}

#ifndef SVGA_NO_FAST_PATHS
/* Draws count pixels of 24bpp from consecutive addresses. */
static inline void
svga_render_24bit_span(uint32_t *restrict p, const uint8_t *restrict src, int count, const uint32_t *restrict lut, const bool doubled)
{
    for (; count >= 4; count -= 4) {
        p = svga_render_24bit_group(p, lut, svga_render_read32(src), svga_render_read32(src + 4), svga_render_read32(src + 8), doubled);
        src += 12;
    }
    for (; count > 0; count--) {
        p = svga_render_put(p, lut, src[0] | (src[1] << 8) | (src[2] << 16), doubled);
        src += 3;
    }
}
#endif

static inline void
svga_render_24bit(svga_t *svga, const bool doubled)
{
    uint32_t *p = svga_render_target(svga);

    if (p == NULL)
        return;

    const bool old_addr = svga->force_old_addr;

    if (!svga_render_line_changed(svga, old_addr ? svga->memaddr : svga->remap_func(svga, svga->memaddr), 3))
        return;

    const uint8_t  *vram    = svga->vram;
    const uint32_t  mask    = svga->vram_display_mask;
    const uint32_t *lut     = svga->lut_map ? svga->pallook : NULL;
    const bool      remap   = !old_addr && svga->remap_required;
    const int       last_x  = svga->hdisp + svga->scrollcache;
    uint32_t        memaddr = svga->memaddr;
    int             count   = 0;

    /* Low-res lines with force_old_addr end after any pixel, the others
       after a group of four. */
    if (last_x >= 0)
        count = (old_addr && doubled) ? (last_x + 1) : (((last_x / 4) + 1) * 4);

#ifndef SVGA_NO_FAST_PATHS
    if (!remap && !(mask & (mask + 1)) && (memaddr <= mask) && (((uint32_t) count * 3) <= (mask - memaddr + 1))) {
        /* The address does not wrap within the line. */
        if (lut)
            svga_render_24bit_span(p, &vram[memaddr], count, lut, doubled);
        else
            svga_render_24bit_span(p, &vram[memaddr], count, NULL, doubled);
        svga->memaddr = (memaddr + ((uint32_t) count * 3)) & mask;
        return;
    }
#endif

    if (old_addr && doubled) {
        for (int i = 0; i < count; i++) {
            p = svga_render_put(p, lut, vram[memaddr] | (vram[memaddr + 1] << 8) | (vram[memaddr + 2] << 16), true);
            memaddr = (memaddr + 3) & mask;
        }
        svga->memaddr = memaddr;
        return;
    }

    if (old_addr) {
        for (int i = 0; i < count; i++) {
            p = svga_render_put(p, lut, svga_render_read32(&vram[memaddr & mask]) & 0xffffff, false);
            memaddr += 3;
        }
    } else {
        for (int i = 0; i < count; i += 4) {
            uint32_t dat[3];

            for (int j = 0; j < 3; j++) {
                const uint32_t addr = memaddr + (j * 4);

                dat[j] = svga_render_read32(&vram[(remap ? svga->remap_func(svga, addr) : addr) & mask]);
            }
            p = svga_render_24bit_group(p, lut, dat[0], dat[1], dat[2], doubled);
            memaddr += 12;
        }
    }
    svga->memaddr = memaddr & mask;
}

void svga_render_24bpp_lowres(svga_t *svga) { svga_render_24bit(svga, true); }
void svga_render_24bpp_highres(svga_t *svga) { svga_render_24bit(svga, false); }

enum {
    ORDER_XRGB,
    ORDER_XBGR,
    ORDER_RGBX
};

/* Draws count pixels of 32bpp from consecutive addresses. */
static inline void
svga_render_32bit_span(uint32_t *restrict p, const uint8_t *restrict src, int count, const uint32_t *restrict lut, const int order, const bool doubled)
{
    for (int i = 0; i < count; i++) {
        uint32_t color = svga_render_read32(&src[i * 4]);

        if (order == ORDER_XBGR)
            color = ((color & 0xff0000) >> 16) | (color & 0x00ff00) | ((color & 0x0000ff) << 16);
        else if (order == ORDER_RGBX)
            color >>= 8;
        else
            color &= 0xffffff;

        if (lut)
            color = svga_lut_apply(lut, color);

        if (doubled)
            p[i * 2] = p[(i * 2) + 1] = color;
        else
            p[i] = color;
    }
}

static inline void
svga_render_32bit(svga_t *svga, const int order, const bool doubled)
{
    uint32_t *p = svga_render_target(svga);

    if (p == NULL)
        return;

    const bool old_addr = (order == ORDER_XRGB) && svga->force_old_addr;

    if (!svga_render_line_changed(svga, old_addr ? svga->memaddr : svga->remap_func(svga, svga->memaddr), 4))
        return;

    const uint8_t  *vram    = svga->vram;
    const uint32_t  mask    = svga->vram_display_mask;
    const uint32_t *lut     = svga->lut_map ? svga->pallook : NULL;
    const bool      remap   = !old_addr && svga->remap_required;
    const int       last_x  = svga->hdisp + svga->scrollcache;
    const int       count   = (last_x < 0) ? 0 : (last_x + 1);
    const int       width   = doubled ? 2 : 1;
    /* Low-res lines with force_old_addr use the first address as it is and
       mask it after each pixel, the others mask it when they use it. */
    const bool      stepped = old_addr && doubled;
    uint32_t        memaddr = svga->memaddr;

    for (int i = 0; i < count;) {
        uint32_t addr = memaddr;
        int      span = 1;

        if (remap)
            addr = svga->remap_func(svga, addr) & mask;
        else {
            if (!stepped)
                addr &= mask;
            if (addr <= mask)
                span = svga_render_span(addr, mask, count - i);
        }

        if (lut)
            svga_render_32bit_span(p, &vram[addr], span, lut, order, doubled);
        else
            svga_render_32bit_span(p, &vram[addr], span, NULL, order, doubled);
        p += span * width;
        i += span;
        memaddr += (uint32_t) span * 4;
        if (stepped)
            memaddr &= mask;
    }

    if (old_addr && !doubled)
        svga->memaddr = (svga->memaddr + 4) & mask;
    else if (doubled && !remap)
        svga->memaddr = memaddr; /* not masked without force_old_addr */
    else
        svga->memaddr = memaddr & mask;
}

void svga_render_32bpp_lowres(svga_t *svga) { svga_render_32bit(svga, ORDER_XRGB, true); }
void svga_render_32bpp_highres(svga_t *svga) { svga_render_32bit(svga, ORDER_XRGB, false); }
void svga_render_ABGR8888_highres(svga_t *svga) { svga_render_32bit(svga, ORDER_XBGR, false); }
void svga_render_RGBA8888_highres(svga_t *svga) { svga_render_32bit(svga, ORDER_RGBX, false); }
