/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Generic SVGA handling.
 *
 *          This is intended to be used by another SVGA driver,
 *          and not as a card in its own right.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2019 Miran Grca.
 */
#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/timer.h>
#include <86box/io.h>
#include <86box/pit.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/plat.h>
#include <86box/ui.h>
#include <86box/video.h>
#include <86box/vid_8514a.h>
#include <86box/vid_xga.h>
#include <86box/vid_svga.h>
#include <86box/vid_svga_render.h>
#include <86box/vid_xga_device.h>

void svga_doblit(int wx, int wy, svga_t *svga);
void svga_poll(void *priv);
static void svga_window_set(const mem_mapping_t *map);

svga_t *svga_8514;

extern int     cyc_total;
extern uint8_t edatlookup[4][4];

uint8_t svga_rotate[8][256];

/*Primary SVGA device. As multiple video cards are not yet supported this is the
  only SVGA device.*/
static svga_t *svga_pri;

#ifdef ENABLE_SVGA_LOG
int svga_do_log = ENABLE_SVGA_LOG;

static void
svga_log(const char *fmt, ...)
{
    va_list ap;

    if (svga_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define svga_log(fmt, ...)
#endif

svga_t *
svga_get_pri(void)
{
    return svga_pri;
}

/* Whether the card's recalctimings has picked a pixel renderer that the VGA
   registers don't show: a Matrox in MGA mode (CRTCEXT3 bit 7) leaves GR06
   and AR10 as text mode had them. */
static int
svga_render_is_pixels(const svga_t *svga)
{
    static void (*const pixels[])(svga_t *) = {
        svga_render_2bpp_lowres, svga_render_2bpp_highres, svga_render_2bpp_s3_lowres,
        svga_render_2bpp_s3_highres, svga_render_2bpp_headland_highres, svga_render_4bpp_lowres,
        svga_render_4bpp_highres, svga_render_8bpp_lowres, svga_render_8bpp_highres,
        svga_render_4bpp_tseng_highres, svga_render_8bpp_clone_highres, svga_render_8bpp_clone_lowres,
        svga_render_8bpp_tseng_lowres, svga_render_8bpp_tseng_highres, svga_render_15bpp_lowres,
        svga_render_15bpp_highres, svga_render_15bpp_mix_lowres, svga_render_15bpp_mix_highres,
        svga_render_16bpp_lowres, svga_render_16bpp_highres, svga_render_24bpp_lowres,
        svga_render_24bpp_highres, svga_render_32bpp_lowres, svga_render_32bpp_highres,
        svga_render_ABGR8888_highres, svga_render_RGBA8888_highres
    };

    for (size_t i = 0; i < (sizeof(pixels) / sizeof(pixels[0])); i++) {
        if (svga->render == pixels[i])
            return 1;
    }
    return 0;
}

/* Whether the primary SVGA, on the first monitor, shows text: Graphics
   Controller register 06h bit 0 and Attribute Controller register 10h bit 0
   both clear, as svga_recalctimings() decides, unless the card has then
   chosen a pixel renderer itself. For text, *base is where the shown screen
   starts: the memory map that GR06 bits 3-2 select, plus the CRTC start
   address (registers 0Ch-0Dh, in character cells). That start is the BIOS's
   page offset (0:44Eh) as long as only the BIOS sets it, but a console that
   scrolls by moving it, as Linux's does, leaves 0:44Eh behind. Returns 1 for
   text, 0 for graphics, and -1 without such an SVGA. */
int
svga_text_mode(uint32_t *base)
{
    static const uint32_t map_base[4] = { 0xa0000, 0xa0000, 0xb0000, 0xb8000 };
    const svga_t         *svga        = svga_pri;

    if ((svga == NULL) || (svga->monitor != video_primary_monitor))
        return -1;
    if ((svga->gdcreg[6] & 1) || (svga->attrregs[0x10] & 1) || svga_render_is_pixels(svga))
        return 0;
    *base = map_base[(svga->gdcreg[6] >> 2) & 3] + ((((uint32_t) svga->crtc[0x0c] << 8) | svga->crtc[0x0d]) << 1);
    return 1;
}

void
svga_set_poll(svga_t *svga)
{
    svga_log("SVGA Timer activated, enabled?=%x.\n", timer_is_enabled(&svga->timer));
    timer_set_callback(&svga->timer, svga_poll);
    if (!timer_is_enabled(&svga->timer))
        timer_enable(&svga->timer);
}

/* For a card whose reset puts back a copy of its state from when it was
   created: save in that copy what an 8514/A or XGA attached to the card since
   then has put into its SVGA state. */
void
svga_save_attached(svga_t *reset_state, const svga_t *svga)
{
    reset_state->dev8514       = svga->dev8514;
    reset_state->ext8514       = svga->ext8514;
    reset_state->clock_gen8514 = svga->clock_gen8514;
    reset_state->getclock8514  = svga->getclock8514;
    reset_state->clock_8514    = svga->clock_8514;
    reset_state->render8514    = svga->render8514;

    reset_state->timing     = svga->timing; /* the XGA puts its own there */
    reset_state->xga        = svga->xga;
    reset_state->clock_xga  = svga->clock_xga;
    reset_state->render_xga = svga->render_xga;
}

void
svga_set_override(svga_t *svga, int val)
{
    ibm8514_t *dev = (ibm8514_t *) svga->dev8514;
    xga_t     *xga = (xga_t *) svga->xga;
    uint8_t    ret_poll = 0;

    if (svga->override && !val)
        svga->fullchange = svga->monitor->mon_changeframecount;

    svga->override = val;

    svga_log("Override=%x.\n", val);
    /* An 8514/A on its own monitor leaves the VGA's display alone. */
    if (ibm8514_active && (svga->dev8514 != NULL) && !dev->output)
        ret_poll |= 1;

    if (xga_active && (svga->xga != NULL))
        ret_poll |= 2;

    if (svga->override)
        svga_set_poll(svga);
    else {
        switch (ret_poll) {
            case 0:
            default:
                svga_set_poll(svga);
                break;

            case 1:
                if (ibm8514_active && (svga->dev8514 != NULL)) {
                    if (dev->on)
                        ibm8514_set_poll(svga);
                    else
                        svga_set_poll(svga);
                } else
                    svga_set_poll(svga);
                break;

            case 2:
                if (xga_active && (svga->xga != NULL)) {
                    if (xga->on)
                        xga_set_poll(svga);
                    else
                        svga_set_poll(svga);
                } else
                    svga_set_poll(svga);
                break;

            case 3:
                if (ibm8514_active && (svga->dev8514 != NULL) && xga_active && (svga->xga != NULL))  {
                    if (dev->on)
                        ibm8514_set_poll(svga);
                    else if (xga->on)
                        xga_set_poll(svga);
                    else
                        svga_set_poll(svga);
                } else
                    svga_set_poll(svga);
                break;
        }
    }

#ifdef OVERRIDE_OVERSCAN
    if (!val) {
        /* Override turned off, restore overscan X and Y per the CRTC. */
        svga->monitor->mon_overscan_y = (svga->rowcount + 1) << 1;

        if (svga->monitor->mon_overscan_y < 16)
            svga->monitor->mon_overscan_y = 16;

        svga->monitor->mon_overscan_x = (svga->seqregs[1] & 1) ? 16 : 18;

        if (svga->seqregs[1] & 8)
            svga->monitor->mon_overscan_x <<= 1;
    } else
        svga->monitor->mon_overscan_x = svga->monitor->mon_overscan_y = 16;
    /* Override turned off, fix overcan X and Y to 16. */
#endif
}

void
svga_out(uint16_t addr, uint8_t val, void *priv)
{
    svga_t    *svga = (svga_t *) priv;
    ibm8514_t *dev = (ibm8514_t *) svga->dev8514;
    xga_t     *xga = (xga_t *) svga->xga;
    uint8_t    o;
    uint8_t    index;
    uint8_t    pal4to16[16] = { 0, 7, 0x38, 0x3f, 0, 3, 4, 0x3f, 0, 2, 4, 0x3e, 0, 3, 5, 0x3f };

    if ((addr >= 0x2ea) && (addr <= 0x2ed)) {
        if (!dev)
            return;
    }

    switch (addr) {
        case 0x2ea:
            if (dev->dac_mask != val)
                ibm8514_redraw(svga);
            dev->dac_mask = val;
            break;
        case 0x2eb:
        case 0x2ec:
            dev->dac_pos    = 0;
            dev->dac_status = addr & 0x03;
            dev->dac_addr   = (val + (addr & 0x01)) & 0xff;
            if (ATI_GRAPHICS_ULTRA) { /*one DAC behind both port sets: see 3C7h/3C8h*/
                svga->dac_pos    = 0;
                svga->dac_status = dev->dac_status;
                svga->dac_addr   = dev->dac_addr;
            }
            break;
        case 0x2ed:
            ibm8514_redraw(svga);
            switch (dev->dac_pos) {
                case 0:
                    dev->dac_r = val;
                    dev->dac_pos++;
                    break;
                case 1:
                    dev->dac_g = val;
                    dev->dac_pos++;
                    break;
                case 2:
                    index                 = dev->dac_addr & 0xff;
                    dev->dac_b = val;
                    dev->_8514pal[index].r = dev->dac_r;
                    dev->_8514pal[index].g = dev->dac_g;
                    dev->_8514pal[index].b = dev->dac_b;
                    if (svga->ramdac_type == RAMDAC_8BIT)
                        dev->pallook[index] = makecol32(dev->_8514pal[index].r, dev->_8514pal[index].g, dev->_8514pal[index].b);
                    else
                        dev->pallook[index] = makecol32(video_6to8[dev->_8514pal[index].r & 0x3f], video_6to8[dev->_8514pal[index].g & 0x3f], video_6to8[dev->_8514pal[index].b & 0x3f]);
                    dev->dac_pos  = 0;
                    dev->dac_addr = (dev->dac_addr + 1) & 0xff;
                    break;

                default:
                    break;
            }
            break;

        case 0x3c0:
        case 0x3c1:
            /* 3C1h is only for reading, and the palette cannot be written while it belongs to
               the display (PS/2 Model 30 286, Millennium, Rage IIC, Rage 128 Pro). */
            if (svga->vga_rules & VGA_RULE_PALETTE_LOCK) {
                if (addr == 0x3c1)
                    break;
                if (svga->attrff && svga->attr_palette_enable && (svga->attraddr < 0x10)) {
                    svga->attrff = 0;
                    break;
                }
            }
            if (!svga->attrff) {
                svga->attraddr = val & 0x1f;
                if ((val & 0x20) != svga->attr_palette_enable) {
                    svga->fullchange          = 3;
                    svga->attr_palette_enable = val & 0x20;
                    svga_log("Write Port %03x palette enable=%02x.\n", addr, svga->attr_palette_enable);
                    svga_recalctimings(svga);
                }
            } else {
                if ((svga->attraddr == 0x13) && (svga->attrregs[0x13] != val))
                    svga->fullchange = svga->monitor->mon_changeframecount;
                o                                   = svga->attrregs[svga->attraddr & 0x1f];
                if (((svga->attraddr & 0x1f) > 0x14) && !(svga->adv_flags & FLAG_EXT_AR))
                    val = o;

                svga->attrregs[svga->attraddr & 0x1f] = val;
                if (svga->attraddr < 0x10)
                    svga->fullchange = svga->monitor->mon_changeframecount;

                if ((svga->attraddr == 0x10) || (svga->attraddr == 0x14) || (svga->attraddr < 0x10)) {
                    for (int c = 0; c < 0x10; c++) {
                        if (svga->attrregs[0x10] & 0x80)
                            svga->egapal[c] = (svga->attrregs[c] & 0xf) | ((svga->attrregs[0x14] & 0xf) << 4);
                        else if (svga->ati_4color)
                            svga->egapal[c] = pal4to16[(c & 0x03) | ((val >> 2) & 0xc)];
                        else
                            svga->egapal[c] = (svga->attrregs[c] & 0x3f) | ((svga->attrregs[0x14] & 0xc) << 4);
                    }
                    svga->fullchange = svga->monitor->mon_changeframecount;
                }
                /* Recalculate timings on change of attribute register 0x11
                   (overscan border color) too. */
                if (svga->attraddr == 0x10) {
                    if (o != val) {
                        svga_log("ATTR10.\n");
                        svga_recalctimings(svga);
                    }
                } else if (svga->attraddr == 0x11) {
                    svga->overscan_color = svga->pallook[svga->attrregs[0x11]];
                    if (o != val) {
                        svga_log("ATTR11.\n");
                        svga_recalctimings(svga);
                    }
                } else if (svga->attraddr == 0x12) {
                    if ((val & 0xf) != svga->plane_mask)
                        svga->fullchange = svga->monitor->mon_changeframecount;
                    svga->plane_mask = val & 0xf;
                }
            }
            svga->attrff ^= 1;
            break;
        case 0x3c2:
            svga->miscout  = val;
            svga->vidclock = val & 4;
            if (svga->priv_parent == NULL) {
                io_removehandler(0x03a0, 0x0020, svga->video_in, NULL, NULL, svga->video_out, NULL, NULL, svga->priv);
                if (!(val & 1))
                    io_sethandler(0x03a0, 0x0020, svga->video_in, NULL, NULL, svga->video_out, NULL, NULL, svga->priv);
            }
            svga_recalctimings(svga);
            break;
        case 0x3c3:
            if (xga_active && xga)
                xga->on = (val & 0x01) ? 0 : 1;
            if (ibm8514_active && dev)
                dev->on = (val & 0x01) ? 0 : 1;

            svga_log("Write Port 3C3=%x.\n", val & 0x01);
            svga_recalctimings(svga);
            break;
        case 0x3c4:
            svga->seqaddr = val;
            break;
        case 0x3c5:
            if (svga->seqaddr > 0xf)
                return;
            o                                  = svga->seqregs[svga->seqaddr & 0xf];
            svga->seqregs[svga->seqaddr & 0xf] = val;
            switch (svga->seqaddr & 0xf) {
                case 1: {
                    /* Keep register readback immediate. Short Screen Off pulses
                       during palette uploads would blank whole rendered rows. */
                    uint8_t screen_off = svga->dispon ? (svga->scrblank & 0x20) : (val & 0x20);
                    uint8_t blank      = (svga->scrblank & ~0x20) | screen_off;
                    if (svga->scrblank != blank)
                        svga->fullchange = 3;
                    if (svga->scrblank == blank && (o ^ val) == 0x20)
                        break;
                    svga->scrblank = blank;
                    svga_recalctimings(svga);
                    break;
                }
                case 2:
                    svga->writemask = val & 0xf;
                    break;
                case 3:
                    svga->charsetb = (((val >> 2) & 3) * 0x10000) + 2;
                    svga->charseta = ((val & 3) * 0x10000) + 2;
                    if (val & 0x10)
                        svga->charseta += 0x8000;
                    if (val & 0x20)
                        svga->charsetb += 0x8000;
                    break;
                case 4:
                    svga->chain2_write = !(val & 4);
                    svga->chain4       = (svga->chain4 & ~8) | (val & 8);
                    svga->fast         = (svga->gdcreg[8] == 0xff && !(svga->gdcreg[3] & 0x18) && !svga->gdcreg[1]) &&
                                        ((svga->chain4 && (svga->packed_chain4 || svga->force_old_addr)) || svga->fb_only) &&
                                        !(svga->adv_flags & FLAG_ADDR_BY8);
                    break;

                default:
                    break;
            }
            break;
        case 0x3c6:
            svga->dac_mask = val;
            break;
        case 0x3c7:
        case 0x3c8:
            svga->dac_pos    = 0;
            svga->dac_status = addr & 0x03;
            svga->dac_addr   = (val + (addr & 0x01)) & 0xff;
            /* Writing the read index fetches the colour for reading, and a write of the write index
               afterwards leaves it be: it is the first one read back (IBM PS/2 Model 80 VGA). */
            if (addr & 0x01) {
                svga->dac_rd_pos     = 0;
                svga->dac_rd_latched = 1;
                svga->dac_rd_r       = svga->vgapal[val].r;
                svga->dac_rd_g       = svga->vgapal[val].g;
                svga->dac_rd_b       = svga->vgapal[val].b;
            }
            /* The Graphics Ultra has one DAC behind the VGA and 8514/A port sets, so an index set on one
               reads back on the other. ATI's TEST.COM (797Eh) sets the read index on 3C7h and expects
               2ECh to return it plus one; otherwise it takes the VGA for a separate passthrough DAC and
               sets 6AEEh bit 10, which blanks the VGA picture. */
            if ((dev != NULL) && (ATI_GRAPHICS_ULTRA)) {
                dev->dac_pos    = 0;
                dev->dac_status = svga->dac_status;
                dev->dac_addr   = svga->dac_addr;
            }
            break;
        case 0x3c9:
            /* No writes after a write of the read index (Rage IIC). */
            if ((svga->vga_rules & VGA_RULE_DAC_LATCH) && svga->dac_status)
                break;
            if (svga->adv_flags & FLAG_RAMDAC_SHIFT)
                val <<= 2;
            svga->dac_rd_latched = 0;
            svga->fullchange = svga->monitor->mon_changeframecount;
            switch (svga->dac_pos) {
                case 0:
                    svga->dac_r = val;
                    svga->dac_pos++;
                    break;
                case 1:
                    svga->dac_g = val;
                    svga->dac_pos++;
                    break;
                case 2:
                    index                 = svga->dac_addr & 0xff;
                    svga->dac_b           = val;
                    svga->vgapal[index].r = svga->dac_r;
                    svga->vgapal[index].g = svga->dac_g;
                    svga->vgapal[index].b = svga->dac_b;
                    if (svga->ramdac_type == RAMDAC_8BIT)
                        svga->pallook[index] = makecol32(svga->vgapal[index].r, svga->vgapal[index].g, svga->vgapal[index].b);
                    else
                        svga->pallook[index] = makecol32(video_6to8[svga->vgapal[index].r & 0x3f], video_6to8[svga->vgapal[index].g & 0x3f], video_6to8[svga->vgapal[index].b & 0x3f]);
                    svga->dac_pos  = 0;
                    svga->dac_addr = (svga->dac_addr + 1) & 0xff;
                    break;

                default:
                    break;
            }
            break;
        case 0x3ce:
            svga->gdcaddr = val;
            break;
        case 0x3cf:
            o = svga->gdcreg[svga->gdcaddr & 15];
            switch (svga->gdcaddr & 15) {
                case 2:
                    svga->colourcompare = val;
                    break;
                case 4:
                    svga->readplane = val & 3;
                    break;
                case 5:
                    svga->writemode   = val & 3;
                    svga->readmode    = val & 8;
                    svga->chain2_read = val & 0x10;
                    break;
                case 6:
                    if ((svga->gdcreg[6] & 0xc) != (val & 0xc)) {
                        switch (val & 0xc) {
                            case 0x0: /*128k at A0000*/
                                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
                                svga->banked_mask = 0xffff;
                                break;
                            case 0x4: /*64k at A0000*/
                                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
                                svga->banked_mask = 0xffff;
                                if (xga_active && (svga->xga != NULL)) {
                                    xga->on = 0;
                                    mem_mapping_set_handler(&svga->mapping, svga->read, svga->readw, svga->readl, svga->write, svga->writew, svga->writel);
                                }
                                break;
                            case 0x8: /*32k at B0000*/
                                mem_mapping_set_addr(&svga->mapping, 0xb0000, 0x08000);
                                svga->banked_mask = 0x7fff;
                                break;
                            case 0xC: /*32k at B8000*/
                                mem_mapping_set_addr(&svga->mapping, 0xb8000, 0x08000);
                                svga->banked_mask = 0x7fff;
                                break;

                            default:
                                break;
                        }
                    }
                    break;
                case 7:
                    svga->colournocare = val;
                    break;

                default:
                    break;
            }
            svga->gdcreg[svga->gdcaddr & 15] = val;
            svga->fast                       = (svga->gdcreg[8] == 0xff && !(svga->gdcreg[3] & 0x18) && !svga->gdcreg[1]) &&
                                               ((svga->chain4 && (svga->packed_chain4 || svga->force_old_addr)) || svga->fb_only) &&
                                                !(svga->adv_flags & FLAG_ADDR_BY8);;
            if (((svga->gdcaddr & 15) == 5 && (val ^ o) & 0x70) || ((svga->gdcaddr & 15) == 6 && (val ^ o) & 1)) {
                svga_log("GDCADDR%02x recalc.\n", svga->gdcaddr & 0x0f);
                svga_recalctimings(svga);
            }
            break;
        case 0x3da:
            svga->fcr = val;
            break;

        default:
            break;
    }
}

uint8_t
svga_in(uint16_t addr, void *priv)
{
    svga_t    *svga = (svga_t *) priv;
    ibm8514_t *dev = (ibm8514_t *) svga->dev8514;
    xga_t     *xga = (xga_t *) svga->xga;
    uint8_t    index;
    uint8_t    ret = 0xff;

    if ((addr >= 0x2ea) && (addr <= 0x2ed)) {
        if (!dev)
            return ret;
    }

    switch (addr) {
        case 0x2ea:
            ret = dev->dac_mask;
            break;
        case 0x2eb:
            /* The DACs on ATI's 8514/Ultra (Bt478 type) and Graphics Ultra have
               no state register: a read of either address port returns the
               address register, which in read mode runs one entry ahead. Their
               POST ROM and ATI's TEST.COM check this. */
            if (ATI_8514A_ULTRA || ATI_GRAPHICS_ULTRA)
                ret = dev->dac_addr;
            else
                ret = dev->dac_status;
            break;
        case 0x2ec:
            ret = dev->dac_addr;
            break;
        case 0x2ed:
            index = (dev->dac_addr - 1) & 0xff;
            switch (dev->dac_pos) {
                case 0:
                    dev->dac_pos++;
                    if (svga->ramdac_type == RAMDAC_8BIT)
                        ret = dev->_8514pal[index].r;
                    else
                        ret = dev->_8514pal[index].r & 0x3f;
                    break;
                case 1:
                    dev->dac_pos++;
                    if (svga->ramdac_type == RAMDAC_8BIT)
                        ret = dev->_8514pal[index].g;
                    else
                        ret = dev->_8514pal[index].g & 0x3f;
                    break;
                case 2:
                    dev->dac_pos  = 0;
                    dev->dac_addr = (dev->dac_addr + 1) & 0xff;
                    if (svga->ramdac_type == RAMDAC_8BIT)
                        ret = dev->_8514pal[index].b;
                    else
                        ret = dev->_8514pal[index].b & 0x3f;
                    break;

                default:
                    break;
            }
            break;

        case 0x3c0:
            ret = svga->attraddr | svga->attr_palette_enable;
            break;
        case 0x3c1:
            if ((svga->vga_rules & VGA_RULE_PALETTE_LOCK) && svga->attr_palette_enable && (svga->attraddr < 0x10))
                ret = (svga->vga_rules & VGA_RULE_LOCKED_0) ? 0x00 : 0x3f;
            else
                ret = svga->attrregs[svga->attraddr];
            break;
        case 0x3c2:
            if (svga->cable_connected) {
                /*
                   IBM's VGA diagnostics ramp each DAC channel independently
                   and require switch sense to assert no later than 0x26. A
                   sum-only threshold never detects a single primary.
                */
                if (((svga->vgapal[0].r + svga->vgapal[0].g + svga->vgapal[0].b) >= 0x4e) ||
                    (svga->vgapal[0].r >= 0x26) || (svga->vgapal[0].g >= 0x26) ||
                    (svga->vgapal[0].b >= 0x26))
                    ret = 0;
                else
                    ret = 0x10;
            /* Monitor is not connected to the planar VGA if the PS/55 Display Adapter is installed. */
            } else {
                /*
                   The IBM PS/55 Display Adapter has own Monitor Type Detection bit in the different I/O port (I/O 3E0h, 3E1h).
                   When the monitor cable is connected to the Display Adapter, the port 3C2h returns the value as 'no cable connection'.
                   The POST of PS/55 has an extra code. If the monitor is not detected on the planar VGA,
                   it reads the POS data in NVRAM set by the reference diskette, and writes the BIOS Data Area (Mem 487h, 489h).
                   MONCHK.EXE in the reference diskette uses both I/O ports to determine the monitor type, updates the NVRAM and BDA.
                */
                if (svga->vgapal[0].r >= 10 || svga->vgapal[0].g >= 10 || svga->vgapal[0].b >= 10)
                    ret = 0;
                else
                    ret = 0x10;
            }
            if (svga->vert_int)
                ret |= 0x80;
            break;
        case 0x3c3:
            ret = 0x01;
            if (xga_active && xga) {
                if (xga->on)
                    ret = 0x00;
            }
            if (ibm8514_active && dev) {
                if (dev->on)
                    ret = 0x00;
            }
            svga_log("VGA read: (0x%04x) ret=%02x.\n", addr, ret);
            break;
        case 0x3c4:
            ret = svga->seqaddr;
            break;
        case 0x3c5:
            ret = svga->seqregs[svga->seqaddr & 0x0f];
            break;
        case 0x3c6:
            ret = svga->dac_mask;
            break;
        case 0x3c7:
            ret = svga->dac_status;
            break;
        case 0x3c8:
            ret = svga->dac_addr;
            break;
        case 0x3c9:
            if (svga->ibm_vga || (svga->vga_rules & VGA_RULE_DAC_LATCH)) {
                /* Reads are always from the colour fetched last, by a write of the read index or
                   after the third component before. A write of the write index changes neither that
                   nor the component that is next (PS/2 Model 30 286). On the Rage IIC reads after it
                   give the same component again and again. */
                const int rd[3] = { svga->dac_rd_r, svga->dac_rd_g, svga->dac_rd_b };

                ret = rd[svga->dac_rd_pos];
                if (svga->ramdac_type != RAMDAC_8BIT)
                    ret &= 0x3f;
                if (!svga->ibm_vga && !svga->dac_status)
                    break;
                if (++svga->dac_rd_pos == 3) {
                    svga->dac_rd_pos = 0;
                    svga->dac_rd_r   = svga->vgapal[svga->dac_addr].r;
                    svga->dac_rd_g   = svga->vgapal[svga->dac_addr].g;
                    svga->dac_rd_b   = svga->vgapal[svga->dac_addr].b;
                    svga->dac_addr   = (svga->dac_addr + 1) & 0xff;
                }
                break;
            }
            index = (svga->dac_addr - 1) & 0xff;
            {
                const int rd_r = svga->dac_rd_latched ? svga->dac_rd_r : svga->vgapal[index].r;
                const int rd_g = svga->dac_rd_latched ? svga->dac_rd_g : svga->vgapal[index].g;
                const int rd_b = svga->dac_rd_latched ? svga->dac_rd_b : svga->vgapal[index].b;

                switch (svga->dac_pos) {
                    case 0:
                        svga->dac_pos++;
                        ret = (svga->ramdac_type == RAMDAC_8BIT) ? rd_r : (rd_r & 0x3f);
                        break;
                    case 1:
                        svga->dac_pos++;
                        ret = (svga->ramdac_type == RAMDAC_8BIT) ? rd_g : (rd_g & 0x3f);
                        break;
                    case 2:
                        svga->dac_pos        = 0;
                        svga->dac_addr       = (svga->dac_addr + 1) & 0xff;
                        svga->dac_rd_latched = 0;
                        ret = (svga->ramdac_type == RAMDAC_8BIT) ? rd_b : (rd_b & 0x3f);
                        break;

                    default:
                        break;
                }
            }
            if (svga->adv_flags & FLAG_RAMDAC_SHIFT)
                ret >>= 2;
            break;
        case 0x3ca:
            ret = svga->fcr;
            break;
        case 0x3cc:
            ret = svga->miscout;
            break;
        case 0x3ce:
            ret = svga->gdcaddr;
            break;
        case 0x3cf:
            /* The spec says GDC addresses 0xF8 to 0xFB return the latch. */
            switch (svga->gdcaddr) {
                case 0xf8:
                    ret = svga->latch.b[0];
                    break;
                case 0xf9:
                    ret = svga->latch.b[1];
                    break;
                case 0xfa:
                    ret = svga->latch.b[2];
                    break;
                case 0xfb:
                    ret = svga->latch.b[3];
                    break;
                default:
                    ret = svga->gdcreg[svga->gdcaddr & 0xf];
                    break;
            }
            break;
        case 0x3da:
            /* Delay so the XGA BIOS does not fail. */
            if (machine_has_bus(machine, MACHINE_BUS_MCA) ||
                machine_has_bus(machine, MACHINE_BUS_MCA32))
                cycles -= ((int) (isa_timing * 8));
            svga->attrff = 0;

            const uint8_t attr_output = svga->egapal[0x00];

            /*
             * IBM's VGA diagnostic programs graphics mode, enables the
             * attribute palette, and writes a non-zero test pattern to
             * palette register 0 before sampling the colour-plane diagnostic
             * outputs.  Keep the legacy status approximation for normal VGA
             * operation (including the Model 80 POST, which tests with a zero
             * pattern), and expose the selected palette bits only during that
             * diagnostic sequence.
             */
            if ((svga->attrregs[0x10] == 0x01) &&
                ((svga->attrregs[0x12] & 0x0f) == 0x0f) &&
                ((((svga->attrregs[0x12] & 0x30) == 0x00) &&
                  ((attr_output == 0x01) || (attr_output == 0x04))) ||
                 (((svga->attrregs[0x12] & 0x30) == 0x10) &&
                  ((attr_output == 0x10) || (attr_output == 0x20))) ||
                 (((svga->attrregs[0x12] & 0x30) == 0x20) &&
                  ((attr_output == 0x02) || (attr_output == 0x08))))) {
                svga->cgastat &= ~0x30;
                switch (svga->attrregs[0x12] & 0x30) {
                    case 0x00: /* P0 and P2 */
                        if (attr_output & 0x01)
                            svga->cgastat |= 0x10;
                        if (attr_output & 0x04)
                            svga->cgastat |= 0x20;
                        break;
                    case 0x10: /* P4 and P5 */
                        if (attr_output & 0x10)
                            svga->cgastat |= 0x10;
                        if (attr_output & 0x20)
                            svga->cgastat |= 0x20;
                        break;
                    case 0x20: /* P1 and P3 */
                        if (attr_output & 0x02)
                            svga->cgastat |= 0x10;
                        if (attr_output & 0x08)
                            svga->cgastat |= 0x20;
                        break;
                    case 0x30: /* P6 and P7 */
                        if (attr_output & 0x40)
                            svga->cgastat |= 0x10;
                        if (attr_output & 0x80)
                            svga->cgastat |= 0x20;
                        break;

                    default:
                        break;
                }
            } else if (svga->cgastat & 0x01) {
                svga->cgastat &= ~0x30;
            } else {
                svga->cgastat ^= 0x30;
            }

            ret = svga->cgastat;

            if ((svga->fcr & 0x08) && svga->dispon)
                ret |= 0x08;
            break;

        default:
            break;
    }

    if ((addr >= 0x3c6) && (addr <= 0x3c9))
        svga_log("VGA IN addr=%03x, temp=%02x.\n", addr, ret);
    else if ((addr >= 0x2ea) && (addr <= 0x2ed))
        svga_log("8514/A IN addr=%03x, temp=%02x.\n", addr, ret);

    return ret;
}

void
svga_set_ramdac_type(svga_t *svga, int type)
{
    ibm8514_t *dev = (ibm8514_t *) svga->dev8514;
    xga_t *xga = (xga_t *) svga->xga;

    if (svga->ramdac_type != type) {
        svga->ramdac_type = type;

        for (int c = 0; c < 256; c++) {
            if (ibm8514_active && dev) {
                if (svga->ramdac_type == RAMDAC_8BIT)
                    dev->pallook[c] = makecol32(dev->_8514pal[c].r, dev->_8514pal[c].g, dev->_8514pal[c].b);
                else
                    dev->pallook[c] = makecol32((dev->_8514pal[c].r & 0x3f) * 4,
                                                 (dev->_8514pal[c].g & 0x3f) * 4,
                                                 (dev->_8514pal[c].b & 0x3f) * 4);
            }
            if (xga_active && xga) {
                if (svga->ramdac_type == RAMDAC_8BIT)
                    xga->pallook[c] = makecol32(xga->xgapal[c].r, xga->xgapal[c].g, xga->xgapal[c].b);
                else {
                    xga->pallook[c] = makecol32((xga->xgapal[c].r & 0x3f) * 4,
                                                 (xga->xgapal[c].g & 0x3f) * 4,
                                                 (xga->xgapal[c].b & 0x3f) * 4);
                }
            }
            if (svga->ramdac_type == RAMDAC_8BIT)
                svga->pallook[c] = makecol32(svga->vgapal[c].r, svga->vgapal[c].g, svga->vgapal[c].b);
            else
                svga->pallook[c] = makecol32((svga->vgapal[c].r & 0x3f) * 4,
                                             (svga->vgapal[c].g & 0x3f) * 4,
                                             (svga->vgapal[c].b & 0x3f) * 4);
        }
    }
}

/* The bits a write to addr can change, as far as the cards that were measured have
   them in common (Millennium, Rage IIC, Rage 128 Pro): the others read 0. For the
   cards to use, in their own writes. */
uint8_t
svga_vga_bits(const svga_t *svga, uint16_t addr)
{
    static const uint8_t attr_bits[5] = { 0xef, 0xff, 0x3f, 0x0f, 0x0f }; /* 10h-14h */
    static const uint8_t seq_bits[3]  = { 0x0f, 0x3f, 0x0e };             /* 2-4 */
    static const uint8_t gdc_bits[9]  = { 0x0f, 0x0f, 0x0f, 0x1f, 0x03, 0x7b, 0x0f, 0x0f, 0xff };

    switch (addr) {
        case 0x3c0:
            if (!svga->attrff || (svga->attraddr > 0x14))
                return 0xff;
            return (svga->attraddr < 0x10) ? 0x3f : attr_bits[svga->attraddr - 0x10];
        case 0x3c4:
            return 0x07;
        case 0x3c5:
            return ((svga->seqaddr >= 2) && (svga->seqaddr <= 4)) ? seq_bits[svga->seqaddr - 2] : 0xff;
        case 0x3ce: /* F8h to FBh are not the latches. */
            return 0x0f;
        case 0x3cf:
            return (svga->gdcaddr < 9) ? gdc_bits[svga->gdcaddr] : 0x00;
        case 0x3d5:
            switch (svga->crtcreg) {
                case 0x08:
                case 0x0b:
                case 0x14:
                    return 0x7f;
                case 0x0a:
                    return 0x3f;
                default:
                    return 0xff;
            }
        default:
            return 0xff;
    }
}

/* To be called after a write to CRTC register 11. Bit 4 clear clears the
   vertical retrace interrupt and holds it clear. */
void
svga_vert_int_crtc_write(svga_t *svga)
{
    if (!svga->vert_int_update)
        return;

    if (!(svga->crtc[0x11] & 0x10))
        svga->vert_int = 0;

    svga->vert_int_update(svga);
}

/* Whether the vertical retrace interrupt is pending and enabled (CRTC 11 bit 5
   clear). */
int
svga_vert_int_active(const svga_t *svga)
{
    return svga->vert_int && !(svga->crtc[0x11] & 0x20);
}

void
svga_recalctimings(svga_t *svga)
{
    ibm8514_t       *dev = (ibm8514_t *) svga->dev8514;
    xga_t           *xga = (xga_t *) svga->xga;
    uint8_t          set_timer = 0;
    double           crtcconst;
    double           _dispontime;
    double           _dispofftime;
    double           disptime;
    double           crtcconst8514 = 0.0;
    double           _dispontime8514 = 0.0;
    double           _dispofftime8514 = 0.0;
    double           disptime8514 = 0.0;
    double           crtcconst_xga = 0.0;
    double           _dispontime_xga = 0.0;
    double           _dispofftime_xga = 0.0;
    double           disptime_xga = 0.0;
#ifdef ENABLE_SVGA_LOG
    int              vsyncend;
    int              hdispend;
    int              hdispstart;
    int              hsyncstart;
    int              hsyncend;
#endif
    int              old_monitor_overscan_x = svga->monitor->mon_overscan_x;
    int              old_monitor_overscan_y = svga->monitor->mon_overscan_y;

    if (svga->adv_flags & FLAG_PRECISETIME) {
#ifdef USE_DYNAREC
        if (cpu_use_dynarec)
            update_tsc();
#endif
    }

    svga->vtotal      = svga->crtc[6];
    svga->dispend     = svga->crtc[0x12];
    svga->vsyncstart  = svga->crtc[0x10];
    svga->split       = svga->crtc[0x18];
    svga->vblankstart = svga->crtc[0x15];

    if (svga->crtc[7] & 1)
        svga->vtotal |= 0x100;
    if (svga->crtc[7] & 32)
        svga->vtotal |= 0x200;
    svga->vtotal += 2;

    if (svga->crtc[7] & 2)
        svga->dispend |= 0x100;
    if (svga->crtc[7] & 64)
        svga->dispend |= 0x200;
    svga->dispend++;

    if (svga->crtc[7] & 4)
        svga->vsyncstart |= 0x100;
    if (svga->crtc[7] & 128)
        svga->vsyncstart |= 0x200;
    svga->vsyncstart++;

    if (svga->crtc[7] & 0x10)
        svga->split |= 0x100;
    if (svga->crtc[9] & 0x40)
        svga->split |= 0x200;
    svga->split++;

    if (svga->crtc[7] & 0x08)
        svga->vblankstart |= 0x100;
    if (svga->crtc[9] & 0x20)
        svga->vblankstart |= 0x200;
    svga->vblankstart++;

    svga->hdisp = svga->crtc[1];
    /* The VGA displays one character more than CRTC 1 also if that is even (PS/2 Model 30 286,
       Millennium, Rage IIC, Rage 128 Pro). */
    if ((svga->crtc[1] & 1) || (svga->vga_rules & VGA_RULE_WIDTH))
        svga->hdisp++;

    svga->htotal = svga->crtc[0];
    /* +5 has been verified by Sergi to be correct - +6 must have been an off by one error. */
    svga->htotal += 5; /*+5 is required for Tyrian*/

    svga->rowoffset = svga->crtc[0x13];

    svga->clock = (svga->vidclock) ? VGACONST2 : VGACONST1;
    svga->doubling_disabled = disable_doubling;
    svga->doubling_swapped  = 0;

    svga->lowres = !!(svga->attrregs[0x10] & 0x40);

    svga->interlace = 0;

    svga->memaddr_latch = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) + ((svga->crtc[8] & 0x60) >> 5);
    svga->ca_adj   = 0;

    svga->rowcount = svga->crtc[9] & 0x1f;

    svga->hdisp_time = svga->hdisp;
    svga->render     = svga_render_blank;
    if (svga->crtc[0x17] & 0x80) {
        /* TODO: In case of bug reports, disable 9-dots-wide character clocks in graphics modes. */
        if (!(svga->gdcreg[6] & 1) && !(svga->attrregs[0x10] & 1)) {
            if (svga->seqregs[1] & 8) {
                svga->hdisp *= (svga->seqregs[1] & 1) ? 16 : 18;
                svga->dots_per_clock = (svga->seqregs[1] & 1) ? 16 : 18;
            } else {
                svga->hdisp *= (svga->seqregs[1] & 1) ? 8 : 9;
                svga->dots_per_clock = (svga->seqregs[1] & 1) ? 8 : 9;
            }
        } else {
            if (svga->seqregs[1] & 8) {
                svga->hdisp *= 16;
                svga->dots_per_clock = 16;
            } else {
                svga->hdisp *= 8;
                svga->dots_per_clock = 8;
            }
        }

        if (svga->attr_palette_enable) {
            if (!(svga->gdcreg[6] & 1) && !(svga->attrregs[0x10] & 1)) { /*Text mode*/
                if (svga->seqregs[1] & 8)                               /*40 column*/
                    svga->render = svga_render_text_40;
                else
                    svga->render = svga_render_text_80;

                svga->hdisp_old = svga->hdisp;
            } else {
                svga->hdisp_old = svga->hdisp;

                if ((svga->bpp <= 8) || ((svga->gdcreg[5] & 0x60) <= 0x20)) {
                    if ((svga->gdcreg[5] & 0x60) == 0x00) {
                        if (svga->seqregs[1] & 8) { /*Low res (320)*/
                            svga->render = svga_render_4bpp_lowres;
                            svga_log("4 bpp low res.\n");
                        } else
                            svga->render = svga_render_4bpp_highres;
                    } else if ((svga->gdcreg[5] & 0x60) == 0x20) {
                        if (svga->seqregs[1] & 8) { /*Low res (320)*/
                            svga->render = svga_render_2bpp_lowres;
                            svga_log("2 bpp low res.\n");
                        } else
                            svga->render = svga_render_2bpp_highres;
                    } else {
                        svga->map8 = svga->pallook;
                        svga_log("Map8.\n");
                        if (svga->lowres || (svga->seqregs[1] & 8)) { /*Low res (320)*/
                            svga->render = svga_render_8bpp_lowres;
                            svga_log("8 bpp low res.\n");
                        } else
                            svga->render = svga_render_8bpp_highres;
                    }
                } else {
                    switch (svga->gdcreg[5] & 0x60) {
                        case 0x40:
                        case 0x60: /*256+ colours*/
                            switch (svga->bpp) {
                            case 15:
                                    if (svga->lowres)
                                        svga->render = svga_render_15bpp_lowres;
                                    else
                                        svga->render = svga_render_15bpp_highres;
                                    break;
                            case 16:
                                    if (svga->lowres)
                                        svga->render = svga_render_16bpp_lowres;
                                    else
                                        svga->render = svga_render_16bpp_highres;
                                    break;
                            case 17:
                                    if (svga->lowres)
                                        svga->render = svga_render_15bpp_mix_lowres;
                                    else
                                        svga->render = svga_render_15bpp_mix_highres;
                                    break;
                            case 24:
                                    if (svga->lowres)
                                        svga->render = svga_render_24bpp_lowres;
                                    else
                                        svga->render = svga_render_24bpp_highres;
                                    break;
                            case 32:
                                    if (svga->lowres)
                                        svga->render = svga_render_32bpp_lowres;
                                    else
                                        svga->render = svga_render_32bpp_highres;
                                    break;

                            default:
                                    break;
                            }
                            break;

                        default:
                            break;
                    }
                }
            }
        }
    }

    svga->linedbl    = svga->crtc[9] & 0x80;
    svga->char_width = (svga->seqregs[1] & 1) ? 8 : 9;

    svga->monitor->mon_overscan_y = (svga->rowcount + 1) << 1;

    if (svga->monitor->mon_overscan_y < 16)
        svga->monitor->mon_overscan_y = 16;

    if (!(svga->gdcreg[6] & 1) && !(svga->attrregs[0x10] & 1)) {
        svga->monitor->mon_overscan_x = (svga->seqregs[1] & 1) ? 16 : 18;

        if (svga->seqregs[1] & 8)
            svga->monitor->mon_overscan_x <<= 1;
    } else
        svga->monitor->mon_overscan_x = 16;

    svga->hblankstart    = svga->crtc[2];
    svga->hblank_end_val = (svga->crtc[3] & 0x1f) | ((svga->crtc[5] & 0x80) ? 0x20 : 0x00);
    svga->hblank_end_mask = 0x0000003f;

    svga_log("htotal = %i, hblankstart = %i, hblank_end_val = %02X\n",
             svga->htotal, svga->hblankstart, svga->hblank_end_val);

    if (svga->crtc[0x17] & 0x80) {
        /* TODO: In case of bug reports, disable 9-dots-wide character clocks in graphics modes. */
        if (!(svga->gdcreg[6] & 1) && !(svga->attrregs[0x10] & 1)) {
            if (svga->seqregs[1] & 8)
                svga->dots_per_clock = ((svga->seqregs[1] & 1) ? 16 : 18);
            else
                svga->dots_per_clock = ((svga->seqregs[1] & 1) ? 8 : 9);
        } else {
            if (svga->seqregs[1] & 8)
                svga->dots_per_clock = 16;
            else
                svga->dots_per_clock = 8;
        }
    } else
        svga->dots_per_clock = 1;

    /* A card whose 24-bit pixels take three clocks sets this to 3: a character clock is
       then 8/3 pixels, which dots_per_clock alone can't hold. */
    svga->clocks_per_dot = 1;

    svga->multiplier = 1.0;

    svga->hsync_ext  = 0;
    svga->hblank_ext = 0;

    if (svga->recalctimings_ex)
        svga->recalctimings_ex(svga);

    if (ibm8514_active && (svga->dev8514 != NULL)) {
        if (IBM_8514A || ATI_8514A_ULTRA)
            ibm8514_recalctimings(svga);
    }

    if (xga_active && (svga->xga != NULL))
        xga_recalctimings(svga);

    /* Only lines whose memory changes are drawn, so after a mode change the
       others would keep what was on the screen before. */
    if (ibm8514_active && (svga->dev8514 != NULL))
        ibm8514_redraw(svga);

    svga->vblankend = (int) (((uint32_t) svga->vblankstart & 0xffffff80) | (svga->crtc[0x16] & 0x7f));
    if (svga->vblankend <= svga->vblankstart)
        svga->vblankend += 0x00000080;

    if (svga->border_override) {
        svga->y_add         = svga->border_top;
        svga->left_overscan = svga->x_add = svga->border_left;

        svga->hblank_sub = 0;

        svga->htotal &= 0x7fff;
    } else if (svga->hoverride || svga->override) {
        if (svga->hdisp >= 2048)
            svga->monitor->mon_overscan_x = 0;

        svga->y_add = (svga->monitor->mon_overscan_y >> 1);
        svga->left_overscan = svga->x_add = (svga->monitor->mon_overscan_x >> 1);

        svga->hblank_sub = 0;

        svga->htotal &= 0x7fff;
    } else {
        const uint32_t hadj    = (svga->htotal & 0x8000) ? 0x100 : 0;
        svga->htotal &= 0x7fff;

        uint32_t dot = svga->hblankstart;
        uint32_t adj_dot = svga->hblankstart;
        /* Verified with both the Voodoo 3 and the S3 cards: compare 7 bits if bit 7 is set,
           otherwise compare 6 bits. */
        const uint32_t eff_mask = ((uint32_t) svga->hblank_end_val & ~0x0000003f) ? ((uint32_t) svga->hblank_end_mask) : 0x0000003f;
        svga->hblank_sub = 0;

        svga_log("HDISP=%d, CRTC1+1=%d, Blank: %04i-%04i, Total: %04i, "
                 "Mask: %02X, ADJ_DOT=%04i.\n", svga->hdisp, svga->crtc[1] + 1,
                 svga->hblankstart, svga->hblank_end_val,
                 svga->htotal, eff_mask, adj_dot);

        while (adj_dot < (svga->htotal << 1)) {
            if (dot == svga->htotal)
                dot = 0;

            if (adj_dot >= svga->htotal)
                svga->hblank_sub++;

            svga_log("Loop: adjdot=%d, htotal=%d, dotmask=%02x, "
                     "hblankendvalmask=%02x, blankendval=%02x.\n", adj_dot,
                     svga->htotal, dot & eff_mask, svga->hblank_end_val & eff_mask,
                     svga->hblank_end_val);
            if ((dot & eff_mask) == (((uint32_t) svga->hblank_end_val) & eff_mask))
                break;

            dot++;
            adj_dot++;
        }

        const uint32_t hd = svga->hdisp;
        svga->hdisp -= (svga->hblank_sub * svga->dots_per_clock) / svga->clocks_per_dot;

        const uint32_t non_blanked = ((svga->hblankstart + 1 - svga->hblank_sub) * svga->dots_per_clock) / svga->clocks_per_dot;
        svga->hdisp = MIN(svga->hdisp, non_blanked);

        svga->left_overscan = svga->x_add = ((int) ((uint32_t) svga->htotal - adj_dot - hadj - 1) * svga->dots_per_clock) / svga->clocks_per_dot;
        svga->monitor->mon_overscan_x = (int) ((uint32_t) svga->x_add + ((((uint32_t) svga->hblankstart + 1) * (uint32_t) svga->dots_per_clock) / (uint32_t) svga->clocks_per_dot) - hd);
        /* Compensate for the HDISP code above. */
        if ((svga->crtc[1] & 1) || (svga->vga_rules & VGA_RULE_WIDTH))
            svga->monitor->mon_overscan_x++;

        if ((svga->hdisp >= 2048) || (svga->left_overscan < 0)) {
            svga->left_overscan = svga->x_add = 0;
            svga->monitor->mon_overscan_x = 0;
        }

        /* - 1 because + 1 but also - 2 to compensate for the + 2 added to vtotal above. */
        svga->y_add = svga->vtotal - svga->vblankend - 1;
        svga->monitor->mon_overscan_y = svga->y_add + abs(svga->vblankstart - svga->dispend);

        if ((svga->dispend >= 2048) || (svga->y_add < 0)) {
            svga->y_add = 0;
            svga->monitor->mon_overscan_y = 0;
        }
    }

#if TBD
    if (ibm8514_active && (svga->dev8514 != NULL)) {
        if (dev->on) {
            uint32_t _8514_dot = dev->h_sync_start;
            uint32_t _8514_adj_dot = dev->h_sync_start;
            uint32_t _8514_eff_mask = (dev->h_blank_end_val & ~0x0000001f) ? dev->h_blank_end_mask : 0x0000001f;
            dev->h_blank_sub = 0;

            mach_log("8514/A: HDISP=%d, HDISPED=%d, Blank: %04i-%04i, Total: %04i, "
                     "Mask: %02X, ADJ_DOT=%04i.\n", dev->hdisp, (dev->hdisped + 1) << 3,
                     dev->h_sync_start, dev->h_blank_end_val,
                     dev->h_total, _8514_eff_mask, _8514_adj_dot);

            while (_8514_adj_dot < (dev->h_total << 1)) {
                if (_8514_dot == dev->h_total)
                    _8514_dot = 0;

                if (_8514_adj_dot >= dev->h_total)
                    dev->h_blank_sub++;

                mach_log("8514/A: Loop: adjdot=%d, htotal=%d, dotmask=%02x, "
                         "hblankendvalmask=%02x, blankendval=%02x.\n", adj_dot,
                         dev->h_total, _8514_dot & _8514_eff_mask, dev->h_blank_end_val & _8514_eff_mask,
                         dev->h_blank_end_val);
                if ((_8514_dot & _8514_eff_mask) == (dev->h_blank_end_val & _8514_eff_mask))
                    break;

                _8514_dot++;
                _8514_adj_dot++;
            }

            uint32_t _8514_hd = dev->hdisp;
            dev->hdisp -= dev->h_blank_sub;

            svga->left_overscan = svga->x_add = (dev->h_total - _8514_adj_dot - 1) << 3;
            svga->monitor->mon_overscan_x = svga->x_add + (dev->h_sync_start << 3) - _8514_hd + 8;
            svga->monitor->mon_overscan_x++;

            if ((dev->hdisp >= 2048) || (svga->left_overscan < 0)) {
                svga->left_overscan = svga->x_add = 0;
                svga->monitor->mon_overscan_x = 0;
            }

            /* - 1 because + 1 but also - 2 to compensate for the + 2 added to vtotal above. */
            svga->y_add = svga->vtotal - svga->vblankend - 1;
            svga->monitor->mon_overscan_y = svga->y_add + abs(svga->vblankstart - svga->dispend);

            if ((dev->dispend >= 2048) || (svga->y_add < 0)) {
                svga->y_add = 0;
                svga->monitor->mon_overscan_y = 0;
            }
        }
    }
#endif

    if (svga->vblankstart < svga->dispend) {
        svga_log("DISPEND > VBLANKSTART.\n");
        svga->dispend = svga->vblankstart;
    }

    crtcconst = svga->clock * (double) svga->char_width;
    if (ibm8514_active && (svga->dev8514 != NULL)) {
        if (dev->on)
            crtcconst8514 = svga->clock_8514 * 8;
    }
    if (xga_active && (svga->xga != NULL)) {
        if (xga->on)
            crtcconst_xga = svga->clock_xga * 8;
    }

#ifdef ENABLE_SVGA_LOG
    vsyncend = (svga->vsyncstart & 0xfffffff0) | (svga->crtc[0x11] & 0x0f);
    if (vsyncend <= svga->vsyncstart)
        vsyncend += 0x00000010;

    hdispend   = svga->crtc[1] + 1;
    hdispstart = ((svga->crtc[3] >> 5) & 3);
    hsyncstart = svga->crtc[4] + ((svga->crtc[5] >> 5) & 3) + 1;
    hsyncend   = (hsyncstart & 0xffffffe0) | (svga->crtc[5] & 0x1f);
    if (hsyncend <= hsyncstart)
        hsyncend += 0x00000020;
#endif

    svga_log("Last scanline in the vertical period: %i\n"
             "First scanline after the last of active display: %i\n"
             "First scanline with vertical retrace asserted: %i\n"
             "First scanline after the last with vertical retrace asserted: %i\n"
             "First scanline of blanking: %i\n"
             "First scanline after the last of blanking: %i\n"
             "\n"
             "Last character in the horizontal period: %i\n"
             "First character of active display: %i\n"
             "First character after the last of active display: %i\n"
             "First character with horizontal retrace asserted: %i\n"
             "First character after the last with horizontal retrace asserted: %i\n"
             "First character of blanking: %i\n"
             "First character after the last of blanking: %i\n"
             "\n"
             "\n",
             svga->vtotal, svga->dispend, svga->vsyncstart, vsyncend,
             svga->vblankstart, svga->vblankend,
             svga->htotal, hdispstart, hdispend, hsyncstart, hsyncend,
             svga->hblankstart, svga->hblankend);

    disptime    = ((double) (uint32_t) svga->htotal) * svga->multiplier;
    _dispontime = (double) (uint32_t) svga->hdisp_time;

    if (ibm8514_active && (svga->dev8514 != NULL)) {
        if (dev->on) {
            if (ATI_MACH32) {
                disptime8514 = ((double) (uint32_t) svga->htotal) * svga->multiplier;
                _dispontime8514 = (double) (uint32_t) svga->hdisp_time;
            } else {
                disptime8514 = (double) (uint32_t) dev->h_total;
                _dispontime8514 = (double) (uint32_t) dev->h_disp_time;
            }
        }
    }

    if (xga_active && (svga->xga != NULL)) {
        if (xga->on) {
            disptime_xga = (double) (uint32_t) xga->h_total;
            _dispontime_xga = (double) (uint32_t) xga->h_disp_time;
        }
    }

    if (svga->seqregs[1] & 8) {
        disptime *= 2.0;
        _dispontime *= 2.0;
    }

#ifdef USE_HEXT
    _dispofftime = disptime - _dispontime +
                   (double) svga->hblank_ext + (double) svga->hsync_ext;
#else
    _dispofftime = disptime - _dispontime;
#endif
    _dispontime *= crtcconst;
    _dispofftime *= crtcconst;

    svga->dispontime  = (uint64_t) (int64_t) round(_dispontime);
    svga->dispofftime = (uint64_t) (int64_t) round(_dispofftime);
    if (svga->dispontime < TIMER_USEC)
        svga->dispontime = TIMER_USEC;
    if (svga->dispofftime < TIMER_USEC)
        svga->dispofftime = TIMER_USEC;

    if (ibm8514_active && (svga->dev8514 != NULL)) {
        /* An 8514/A on its own monitor keeps its own timer, and the VGA
           keeps drawing on the VGA's. */
        if (dev->output) {
            if (dev->on) {
                _dispofftime8514 = disptime8514 - _dispontime8514;
                _dispontime8514 *= crtcconst8514;
                _dispofftime8514 *= crtcconst8514;

                dev->dispontime  = (uint64_t) (int64_t) round(_dispontime8514);
                dev->dispofftime = (uint64_t) (int64_t) round(_dispofftime8514);
                if (dev->dispontime < TIMER_USEC)
                    dev->dispontime = TIMER_USEC;
                if (dev->dispofftime < TIMER_USEC)
                    dev->dispofftime = TIMER_USEC;
            }
            ibm8514_output_recalctimings(svga);
        } else
            set_timer |= 1;
    }

    if (xga_active && (svga->xga != NULL))
        set_timer |= 2;

    switch (set_timer) {
        default:
        case 0: /*VGA only*/
            svga_set_poll(svga);
            break;

        case 1: /*Plus 8514/A*/
            if (dev->on) {
                if (ATI_MACH32) {
                    _dispofftime8514 = disptime8514 - _dispontime8514;
                    svga_log("DISPTIME8514=%lf, off=%lf, DISPONTIME8514=%lf, CRTCCONST8514=%lf.\n", disptime8514, _dispofftime8514, _dispontime8514, crtcconst8514);
                    _dispontime8514 *= crtcconst8514;
                    _dispofftime8514 *= crtcconst8514;

                    svga->dispontime  = (uint64_t) (int64_t) round(_dispontime8514);
                    svga->dispofftime = (uint64_t) (int64_t) round(_dispofftime8514);
                    if (svga->dispontime < TIMER_USEC)
                        svga->dispontime = TIMER_USEC;
                    if (svga->dispofftime < TIMER_USEC)
                        svga->dispofftime = TIMER_USEC;
                } else {
                    _dispofftime8514 = disptime8514 - _dispontime8514;
                    svga_log("DISPTIME8514=%lf, off=%lf, DISPONTIME8514=%lf, CRTCCONST8514=%lf.\n", disptime8514, _dispofftime8514, _dispontime8514, crtcconst8514);
                    _dispontime8514 *= crtcconst8514;
                    _dispofftime8514 *= crtcconst8514;

                    dev->dispontime  = (uint64_t) (int64_t) round(_dispontime8514);
                    dev->dispofftime = (uint64_t) (int64_t) round(_dispofftime8514);
                    if (dev->dispontime < TIMER_USEC)
                        dev->dispontime = TIMER_USEC;
                    if (dev->dispofftime < TIMER_USEC)
                        dev->dispofftime = TIMER_USEC;
                }
                ibm8514_set_poll(svga);
            } else
                svga_set_poll(svga);
            break;

        case 2: /*Plus XGA*/
            if (xga->on) {
                _dispofftime_xga = disptime_xga - _dispontime_xga;
                _dispontime_xga *= crtcconst_xga;
                _dispofftime_xga *= crtcconst_xga;

                xga->dispontime  = (uint64_t) (int64_t) round(_dispontime_xga);
                xga->dispofftime = (uint64_t) (int64_t) round(_dispofftime_xga);
                if (xga->dispontime < TIMER_USEC)
                    xga->dispontime = TIMER_USEC;
                if (xga->dispofftime < TIMER_USEC)
                    xga->dispofftime = TIMER_USEC;

                xga_set_poll(svga);
            } else
                svga_set_poll(svga);
            break;

        case 3: /*Plus 8514/A and XGA*/
            if (dev->on) {
                if (ATI_MACH32) {
                    _dispofftime8514 = disptime8514 - _dispontime8514;
                    svga_log("DISPTIME8514=%lf, off=%lf, DISPONTIME8514=%lf, CRTCCONST8514=%lf.\n", disptime8514, _dispofftime8514, _dispontime8514, crtcconst8514);
                    _dispontime8514 *= crtcconst8514;
                    _dispofftime8514 *= crtcconst8514;

                    svga->dispontime  = (uint64_t) (int64_t) round(_dispontime8514);
                    svga->dispofftime = (uint64_t) (int64_t) round(_dispofftime8514);
                    if (svga->dispontime < TIMER_USEC)
                        svga->dispontime = TIMER_USEC;
                    if (svga->dispofftime < TIMER_USEC)
                        svga->dispofftime = TIMER_USEC;
                } else {
                    _dispofftime8514 = disptime8514 - _dispontime8514;
                    svga_log("DISPTIME8514=%lf, off=%lf, DISPONTIME8514=%lf, CRTCCONST8514=%lf.\n", disptime8514, _dispofftime8514, _dispontime8514, crtcconst8514);
                    _dispontime8514 *= crtcconst8514;
                    _dispofftime8514 *= crtcconst8514;

                    dev->dispontime  = (uint64_t) (int64_t) round(_dispontime8514);
                    dev->dispofftime = (uint64_t) (int64_t) round(_dispofftime8514);
                    if (dev->dispontime < TIMER_USEC)
                        dev->dispontime = TIMER_USEC;
                    if (dev->dispofftime < TIMER_USEC)
                        dev->dispofftime = TIMER_USEC;
                }
                ibm8514_set_poll(svga);
            } else if (xga->on) {
                _dispofftime_xga = disptime_xga - _dispontime_xga;
                _dispontime_xga *= crtcconst_xga;
                _dispofftime_xga *= crtcconst_xga;

                xga->dispontime  = (uint64_t) round(_dispontime_xga);
                xga->dispofftime = (uint64_t) round(_dispofftime_xga);
                if (xga->dispontime < TIMER_USEC)
                    xga->dispontime = TIMER_USEC;
                if (xga->dispofftime < TIMER_USEC)
                    xga->dispofftime = TIMER_USEC;

                xga_set_poll(svga);
            } else
                svga_set_poll(svga);
            break;
    }

    if (!svga->force_old_addr)
        svga_recalc_remap_func(svga);

    /* Inform the user interface of any DPMS mode changes. */
    if (svga->dpms) {
        if (!svga->monitor->mon_dpms) {
            /* Make sure to black out the entire screen to avoid lingering image. */
            int y_add   = enable_overscan ? svga->monitor->mon_overscan_y : 0;
            int x_add   = enable_overscan ? svga->monitor->mon_overscan_x : 0;
            int y_start = enable_overscan ? 0 : (svga->monitor->mon_overscan_y >> 1);
            int x_start = enable_overscan ? 0 : (svga->monitor->mon_overscan_x >> 1);
            video_wait_for_buffer_monitor(svga->monitor);
            memset(svga->monitor->target_buffer->dat, 0, (size_t) svga->monitor->target_buffer->w * svga->monitor->target_buffer->h * 4);
            video_blit_memtoscreen_monitor(x_start, y_start, svga->monitor->mon_xsize + x_add, svga->monitor->mon_ysize + y_add, svga->monitor);
            video_wait_for_buffer_monitor(svga->monitor);
            svga->monitor->mon_dpms = 1;
        }
    } else if (svga->monitor->mon_dpms)
        svga->monitor->mon_dpms = 0;

    if (enable_overscan && (svga->monitor->mon_overscan_x != old_monitor_overscan_x || svga->monitor->mon_overscan_y != old_monitor_overscan_y))
        video_force_resize_set_monitor(1, svga->monitor);

    svga->force_shifter_bypass = 0;
    svga->hdisp_doubled        = 0;
    /* A double-scanned low resolution mode (320 pixels on 400 or more lines,
       or 400 on 600 scanned twice: the 320x200, 320x240 and 400x300 VESA
       modes of the Mach64 BIOSes) is drawn twice as wide, keeping 4:3. */
    if (!disable_doubling && !svga->override &&
        (((svga->hdisp == 320) && (svga->dispend >= 400)) ||
         ((svga->hdisp == 400) && (svga->dispend >= 600) && ((svga->rowcount == 1) || svga->linedbl)))) {
        svga->hdisp <<= 1;
        svga->hdisp_doubled = 1;
        if (svga->render == svga_render_8bpp_clone_highres)
            svga->render = svga_render_8bpp_clone_lowres;
        else if (svga->render == svga_render_16bpp_highres)
            svga->render = svga_render_16bpp_lowres;
        else if (svga->render == svga_render_15bpp_highres)
            svga->render = svga_render_15bpp_lowres;
        else if (svga->render == svga_render_15bpp_mix_highres)
            svga->render = svga_render_15bpp_mix_lowres;
        else if (svga->render == svga_render_24bpp_highres)
            svga->render = svga_render_24bpp_lowres;
        else if (svga->render == svga_render_32bpp_highres)
            svga->render = svga_render_32bpp_lowres;
        else if (svga->render == svga_render_8bpp_highres) {
            svga->render = svga_render_8bpp_lowres;
            svga->force_shifter_bypass = 1;
        }
        else {
            svga->hdisp >>= 1;
            svga->hdisp_doubled = 0;
        }
    }

    if (disable_doubling) {
        void (*highres)(svga_t *) = NULL;

        if (svga->render == svga_render_2bpp_lowres)
            highres = svga_render_2bpp_highres;
        else if (svga->render == svga_render_2bpp_s3_lowres)
            highres = svga_render_2bpp_s3_highres;
        else if (svga->render == svga_render_4bpp_lowres)
            highres = svga_render_4bpp_highres;
        else if (svga->render == svga_render_8bpp_lowres)
            highres = svga_render_8bpp_highres;
        else if (svga->render == svga_render_8bpp_clone_lowres)
            highres = svga_render_8bpp_clone_highres;
        else if (svga->render == svga_render_8bpp_tseng_lowres)
            highres = svga_render_8bpp_tseng_highres;
        else if (svga->render == svga_render_15bpp_lowres)
            highres = svga_render_15bpp_highres;
        else if (svga->render == svga_render_15bpp_mix_lowres)
            highres = svga_render_15bpp_mix_highres;
        else if (svga->render == svga_render_16bpp_lowres)
            highres = svga_render_16bpp_highres;
        else if (svga->render == svga_render_24bpp_lowres)
            highres = svga_render_24bpp_highres;
        else if (svga->render == svga_render_32bpp_lowres)
            highres = svga_render_32bpp_highres;
        else if (svga->render == bt481_render_24bpp_lowres)
            highres = bt481_render_24bpp_highres;

        /* The lowres renderers emit each pixel twice, so the horizontal geometry is halved.
           8bpp lowres with SR1 bit 3 emits each pixel four times, so halve once more. */
        if (highres != NULL) {
            int shift = ((svga->render == svga_render_8bpp_lowres) && svga->lowres && (svga->dots_per_clock == 16)) ? 2 : 1;

            svga->render = highres;
            svga->doubling_swapped = 1;
            svga->hdisp >>= shift;
            svga->x_add >>= shift;
            svga->left_overscan >>= shift;
            svga->monitor->mon_overscan_x >>= shift;
            svga->force_shifter_bypass = 0;
        }
    }

    svga->monitor->mon_interlace = 0;
    if (!svga->override) {
        switch (set_timer) {
            default:
            case 0: /*VGA only*/
                svga->monitor->mon_interlace = !!svga->interlace;
                break;
            case 1: /*Plus 8514/A*/
                if (dev->on && !ATI_MACH32)
                    svga->monitor->mon_interlace = !!dev->interlace;
                else
                    svga->monitor->mon_interlace = !!svga->interlace;
                break;
            case 2: /*Plus XGA*/
                if (xga->on)
                    svga->monitor->mon_interlace = !!xga->interlace;
                else
                    svga->monitor->mon_interlace = !!svga->interlace;
                break;
            case 3: /*Plus 8514/A and XGA*/
                if (dev->on && !ATI_MACH32)
                    svga->monitor->mon_interlace = !!dev->interlace;
                else if (xga->on)
                    svga->monitor->mon_interlace = !!xga->interlace;
                else
                    svga->monitor->mon_interlace = !!svga->interlace;
                break;
        }
    }

    /*
       Have a maximum value y_add can take, fixes heap corruptions
       during some video resizes.
     */
    if (svga->y_add > 240)
        svga->y_add = 240;
}

/* The cards draw their pointer a pixel a dot. Where svga_recalctimings() has a mode drawn twice as
   wide, the line is halved for the card, and what it changed there is put back twice as wide. */
static void
svga_draw_pointer(svga_t *svga, void (*draw)(svga_t *svga, int displine), int displine)
{
    uint32_t *line = svga->monitor->target_buffer->line[displine];
    uint32_t  wide[2048];
    uint32_t  half[1024];
    const int x0 = svga->x_add;
    const int w  = svga->hdisp >> 1;

    if (!svga->hdisp_doubled || (x0 < 0) || ((x0 + svga->hdisp) > 2048)) {
        draw(svga, displine);
        return;
    }

    memcpy(wide, line, sizeof(wide));
    for (int x = 0; x < w; x++)
        half[x] = line[x0 + x] = wide[x0 + (x << 1)];
    draw(svga, displine);
    for (int x = 0; x < w; x++) {
        if (line[x0 + x] != half[x])
            wide[x0 + (x << 1)] = wide[x0 + (x << 1) + 1] = line[x0 + x];
    }
    memcpy(line, wide, sizeof(wide));
}

static void
svga_do_render(svga_t *svga)
{
    /* Nothing may be drawn past the end of the target buffer, 2048 rows of 2048 pixels.
       displine only wraps above 2000, so a vertical total lowered below the current line lets
       it run on until the top border, or the doubling of vertical_linedbl, carries it past the
       last row. A line may also run on into the row after its own, so the last rows count as
       outside as well: the width allows for the borders, for a start or a cursor position of up
       to 4095, which not every card clips at the right edge, and for the 64 pixels a cursor or
       the last group of a renderer adds, twice as many when doubled. No picture gets that far
       down. The cursor and overlay line counts go on as on any other line. */
    const int row     = svga->displine + svga->y_add;
    const int width   = 4096 + MAX(svga->hdisp, 0) + MAX(svga->left_overscan, 0) +
                        MAX(svga->monitor->mon_overscan_x, 0) + 128;
    const int outside = (row < 0) || (((row * 2048) + width) > (2048 * 2048));
    const int hidden  = svga->override || outside;

    /* Render a blank screen and nothing else while in DPMS mode, unless the device's monitors
       do not all sleep together and it has taken the sleep state over. */
    if (svga->dpms) {
        if (outside)
            return;

        if (svga->dpms_render != NULL)
            svga->dpms_render(svga);
        else if (svga->crtc[0x17] & 0x80)
            svga_render_blank(svga);

        return;
    }

    /* Screen Off (SR01 bit 5) blanks the picture, cursors and overlays included, but leaves
       the timings and the frame size as they are. */
    if (!hidden && (svga->crtc[0x17] & 0x80)) {
        svga->render_line_offset = svga->start_retrace_latch - svga->crtc[0x4];
        if (SVGA_SCREEN_OFF(svga))
            svga_render_blank(svga);
        else
            svga->render(svga);
    }

    if (svga->overlay_on) {
        if (!hidden && !SVGA_SCREEN_OFF(svga) && svga->overlay_draw)
            svga->overlay_draw(svga, svga->displine + svga->y_add);
        svga->overlay_on--;
        if (svga->overlay_on && svga->interlace)
            svga->overlay_on--;
    }

    if (svga->dac_hwcursor_on) {
        if (!hidden && !SVGA_SCREEN_OFF(svga) && svga->dac_hwcursor_draw)
            svga_draw_pointer(svga, svga->dac_hwcursor_draw, (svga->displine + svga->y_add + ((svga->dac_hwcursor_latch.y >= 0) ? 0 : svga->dac_hwcursor_latch.y)) & 2047);
        svga->dac_hwcursor_on--;
        if (svga->dac_hwcursor_on && svga->interlace)
            svga->dac_hwcursor_on--;
    }

    if (svga->hwcursor_on) {
        if (!hidden && !SVGA_SCREEN_OFF(svga) && svga->hwcursor_draw)
            svga_draw_pointer(svga, svga->hwcursor_draw, (svga->displine + svga->y_add + ((svga->hwcursor_latch.y >= 0) ? 0 : svga->hwcursor_latch.y)) & 2047);

        svga->hwcursor_on--;
        if (svga->hwcursor_on && svga->interlace)
            svga->hwcursor_on--;
    }

    if (!hidden && (svga->crtc[0x17] & 0x80)) {
        svga->x_add = svga->left_overscan;
        svga_render_overscan_left(svga);
        svga_render_overscan_right(svga);
        svga->x_add = svga->left_overscan - svga->scrollcache;
    }
}

/* Latch the horizontal pel panning for the next frame. On real VGA hardware (and in DOSBox)
   this happens when vertical retrace ends, not at the start of the next frame: games write
   the start address and the panning right after the end of retrace and expect both to take
   effect on the same frame. */
static void
svga_latch_panning(svga_t *svga)
{
    if (svga->hoverride || svga->border_override || (svga->adv_flags & FLAG_NO_PANNING) || ((svga->adv_flags & FLAG_PANNING_ATI) && svga->panning_blank)) {
        svga->scrollcache = 0;
        svga->half_pixel  = 0;

        svga->x_add       = svga->left_overscan;
    } else {
        svga->scrollcache = (svga->attrregs[0x13] & 0x0f);
        if (!(svga->gdcreg[6] & 1) && !(svga->attrregs[0x10] & 1)) { /*Text mode*/
            if (svga->seqregs[1] & 1)
                svga->scrollcache &= 0x07;
            else {
                svga->scrollcache++;
                if (svga->scrollcache > 8)
                    svga->scrollcache = 0;
            }
            svga->half_pixel  = 0;
        } else if ((svga->render == svga_render_2bpp_lowres) || (svga->render == svga_render_2bpp_highres) ||
                   (svga->render == svga_render_4bpp_lowres) || (svga->render == svga_render_4bpp_highres) ||
                   (svga->render == svga_render_4bpp_tseng_highres)) {
            svga->half_pixel  = 0;
            svga->scrollcache &= 0x07;
        } else {
            if (svga->scrollcache > 7)
                svga->scrollcache = 7;
            svga->half_pixel  = svga->scrollcache & 0x01;
            svga->scrollcache = (svga->scrollcache & 0x06) >> 1;
        }

        /* The plasma panel of the PS/2 Model P70 puts a renderer of its own around this one. */
        if (!svga->doubling_swapped && ((svga->dots_per_clock >= 16) || (svga->render == svga_render_8bpp_lowres) ||
                                        ((svga->plasma != NULL) && svga->lowres && (svga->gdcreg[5] & 0x40))))
            svga->scrollcache <<= 1;

        svga->x_add = svga->left_overscan - svga->scrollcache;
    }
}

/* With doubling disabled, only the first scanline of each group repeated by the
   line doubling bit (and by the row scan counter in graphics modes) is drawn. */
static int
svga_skip_repeated_line(svga_t *svga)
{
    const int text = !(svga->gdcreg[6] & 1) && !(svga->attrregs[0x10] & 1);

    if (!disable_doubling || (svga->vc == 0) || svga->override || svga->interlace)
        return 0;

    /* The low CRTC 0x17 bits make the row scan counter select the VRAM bank (CGA modes). */
    if (!text && ((svga->crtc[0x17] & 3) != 3))
        return 0;

    return svga->linecountff || (!text && (svga->scanline != 0));
}

/* Sets the address of the first line of the next frame or field. */
static void
svga_load_start(svga_t *svga, uint32_t start)
{
    if (svga->interlace && svga->oddeven)
        svga->memaddr = svga->memaddr_backup = start + (svga->rowoffset << 1) + svga->hblank_sub;
    else
        svga->memaddr = svga->memaddr_backup = start + svga->hblank_sub;

    if (!(svga->adv_flags & FLAG_NO_SHIFT3)) {
        svga->memaddr        = (svga->memaddr << 2);
        svga->memaddr_backup = (svga->memaddr_backup << 2);
    }
}

void
svga_poll(void *priv)
{
    svga_t    *svga = (svga_t *) priv;
    uint32_t   x;
    uint32_t   blink_delay;
    int        wx;
    int        wy;
    int        ret;
    int        old_ma;
    int        skip = 0;

    svga_log("SVGA Poll.\n");
    if (!svga->linepos) {
        if (svga->displine == ((svga->hwcursor_latch.y < 0) ? 0 : svga->hwcursor_latch.y) && svga->hwcursor_latch.ena) {
            svga->hwcursor_on      = svga->hwcursor_latch.cur_ysize - svga->hwcursor_latch.yoff;
            svga->hwcursor_oddeven = 0;
        }

        if (svga->displine == (((svga->hwcursor_latch.y < 0) ? 0 : svga->hwcursor_latch.y) + 1) && svga->hwcursor_latch.ena && svga->interlace) {
            svga->hwcursor_on      = svga->hwcursor_latch.cur_ysize - (svga->hwcursor_latch.yoff + 1);
            svga->hwcursor_oddeven = 1;
        }

        if (svga->displine == ((svga->dac_hwcursor_latch.y < 0) ? 0 : svga->dac_hwcursor_latch.y) && svga->dac_hwcursor_latch.ena) {
            svga->dac_hwcursor_on      = svga->dac_hwcursor_latch.cur_ysize - svga->dac_hwcursor_latch.yoff;
            svga->dac_hwcursor_oddeven = 0;
        }

        if (svga->displine == (((svga->dac_hwcursor_latch.y < 0) ? 0 : svga->dac_hwcursor_latch.y) + 1) && svga->dac_hwcursor_latch.ena && svga->interlace) {
            svga->dac_hwcursor_on      = svga->dac_hwcursor_latch.cur_ysize - (svga->dac_hwcursor_latch.yoff + 1);
            svga->dac_hwcursor_oddeven = 1;
        }

        if (svga->displine == svga->overlay_latch.y && svga->overlay_latch.ena) {
            svga->overlay_on      = svga->overlay_latch.cur_ysize - svga->overlay_latch.yoff;
            svga->overlay_oddeven = 0;
        }

        if (svga->displine == svga->overlay_latch.y + 1 && svga->overlay_latch.ena && svga->interlace) {
            svga->overlay_on      = svga->overlay_latch.cur_ysize - svga->overlay_latch.yoff;
            svga->overlay_oddeven = 1;
        }

        timer_advance_u64(&svga->timer, svga->dispofftime);
        svga->cgastat |= 1;
        svga->linepos = 1;

        if (svga->dispon) {
            svga->hdisp_on = 1;

            svga->memaddr &= svga->vram_display_mask;
            if (svga->firstline == 2000) {
                svga->firstline = svga->displine;
                video_wait_for_buffer_monitor(svga->monitor);
            }

            if (svga->hwcursor_on || svga->dac_hwcursor_on || svga->overlay_on)
                svga->changedvram[svga->memaddr >> 12] = svga->changedvram[(svga->memaddr >> 12) + 1] = svga->interlace ? 3 : 2;

            if (svga->vertical_linedbl) {
                old_ma = svga->memaddr;

                svga->displine <<= 1;
                svga->y_add <<= 1;

                svga_do_render(svga);

                svga->displine++;

                svga->memaddr = old_ma;

                svga_do_render(svga);

                svga->y_add >>= 1;
                svga->displine >>= 1;
            } else if (svga_skip_repeated_line(svga))
                skip = 1;
            else
                svga_do_render(svga);

            if (!skip && (svga->lastline < svga->displine))
                svga->lastline = svga->displine;
        }

        video_lightpen_check_trigger_strobe(svga->x_add, svga->displine, 0, svga->firstline, 1. / (svga->clock / (cpuclock * (double) (1ULL << 32))), svga->monitor);
        if (!skip) {
            svga->displine++;
            if (svga->interlace)
                svga->displine++;
        }
        /* On the VGA the flag follows the line counter: it is set at the end of the display
           time of the line CRTC 10 selects, and cleared at the same point of the first line after
           it with the low bits CRTC 11 has (PS/2 Model 30 286, Millennium). On the Rage IIC it is
           set in the line before the vertical blank instead, for 16 lines in every mode. */
        const int retrace_rule  = !!svga_vga_rule(svga, VGA_RULE_RETRACE | VGA_RULE_RETRACE_BLANK);
        const int retrace_blank = !!svga_vga_rule(svga, VGA_RULE_RETRACE_BLANK);
        const int retrace_start = (retrace_blank && (svga->vblankstart < svga->vtotal)) ? svga->vblankstart : svga->vsyncstart;

        if (retrace_rule && (svga->vc == (retrace_start - 1))) {
            svga->cgastat |= 8;
            /* A start address written after this was for the frame after the next. */
            svga->memaddr_retrace = svga->memaddr_latch;
        }
        const int retrace_end = retrace_rule ? ((svga->vc != (retrace_start - 1)) &&
                                                !((svga->vc - (retrace_blank ? (retrace_start - 1) : svga->crtc[0x11])) & 15)) :
                                               (((svga->displine & 15) == (svga->crtc[0x11] & 15)) && svga->vslines);
        if ((svga->cgastat & 8) && retrace_end) {
            svga->cgastat &= ~8;
            /* Latch the panning in the same event that ends retrace, so that anything the guest
               writes after seeing the retrace bit clear applies to the next frame. ATI keeps its
               per-line latch. */
            if (!(svga->adv_flags & FLAG_PANNING_ATI) && !svga->hoverride && !svga->border_override) {
                svga_latch_panning(svga);
                svga->pan_latched = 1;
            }
        }
        svga->vslines++;
        if (svga->displine > 2000)
            svga->displine = 0;
    } else {
        timer_advance_u64(&svga->timer, svga->dispontime);
        video_lightpen_hsync(svga->monitor);

        if (svga->adv_flags & FLAG_PANNING_ATI) {
            if (svga->panning_blank || svga->border_override || (svga->adv_flags & FLAG_NO_PANNING)) {
                svga->scrollcache = 0;
                svga->half_pixel  = 0;

                svga->x_add       = svga->left_overscan;
            } else {
                svga->scrollcache = (svga->attrregs[0x13] & 0x0f);
                if (!(svga->gdcreg[6] & 1) && !(svga->attrregs[0x10] & 1)) { /*Text mode*/
                    if (svga->seqregs[1] & 1)
                        svga->scrollcache &= 0x07;
                    else {
                        svga->scrollcache++;
                        if (svga->scrollcache > 8)
                            svga->scrollcache = 0;
                    }
                    svga->half_pixel  = 0;
                } else if ((svga->render == svga_render_2bpp_lowres) || (svga->render == svga_render_2bpp_highres) ||
                           (svga->render == svga_render_4bpp_lowres) || (svga->render == svga_render_4bpp_highres) ||
                           (svga->render == svga_render_4bpp_tseng_highres)) {
                    svga->half_pixel  = 0;
                    svga->scrollcache &= 0x07;
                } else {
                    if (svga->scrollcache > 7)
                        svga->scrollcache = 7;
                    svga->half_pixel  = svga->scrollcache & 0x01;
                    svga->scrollcache = (svga->scrollcache & 0x06) >> 1;
                }

                if (!svga->doubling_swapped && ((svga->seqregs[1] & 8) || (svga->render == svga_render_8bpp_lowres)))
                    svga->scrollcache <<= 1;

                svga->x_add = svga->left_overscan - svga->scrollcache;
            }
        }

        /* With VGA_RULE_DISPLAY it is below, when it is known whether the line that begins is displayed. */
        const int display_rule = !!svga_vga_rule(svga, VGA_RULE_DISPLAY);

        if (svga->dispon && !display_rule)
            svga->cgastat &= ~1;
        svga->hdisp_on = 0;

        svga->linepos = 0;
        if ((svga->scanline == (svga->crtc[11] & 31)) || (svga->scanline == svga->rowcount))
            svga->cursorvisible = 0;
        if (svga->dispon) {
            /* TODO: Verify real hardware behaviour for out-of-range fine vertical scroll
               - S3 Trio64V2/DX: scanline == rowcount, wrapping 5-bit counter. */
            if (svga->linedbl && !svga->linecountff) {
                svga->linecountff = 1;
                svga->memaddr          = svga->memaddr_backup;
            } else if (svga->scanline == svga->rowcount) {
                svga->linecountff = 0;
                svga->scanline          = 0;

                svga->memaddr_backup += (svga->adv_flags & FLAG_NO_SHIFT3) ? svga->rowoffset : (svga->rowoffset << 3);
                if (svga->interlace)
                    svga->memaddr_backup += (svga->adv_flags & FLAG_NO_SHIFT3) ? svga->rowoffset : (svga->rowoffset << 3);

                svga->memaddr_backup &= svga->vram_display_mask;
                svga->memaddr = svga->memaddr_backup;
            } else {
                svga->linecountff = 0;
                svga->scanline++;
                svga->scanline &= 0x1f;
                svga->memaddr = svga->memaddr_backup;
            }
        }

        svga->hsync_divisor ^= 1;

        if (svga->hsync_divisor && (svga->crtc[0x17] & 4)) {
            if (svga->dispon && display_rule)
                svga->cgastat &= ~1;
            return;
        }

        svga->vc++;
        svga->vc &= 0x7ff;

        if (svga->line_callback)
            svga->line_callback(svga);

        if (svga->vc == svga->split) {
            ret = 1;

            if (svga->line_compare)
                ret = svga->line_compare(svga);

            if (ret) {
                if (svga->interlace && svga->oddeven)
                    svga->memaddr = svga->memaddr_backup = (svga->rowoffset << 1) + svga->hblank_sub;
                else
                    svga->memaddr = svga->memaddr_backup = svga->hblank_sub;

                svga->memaddr     = (svga->memaddr << 2);
                svga->memaddr_backup = (svga->memaddr_backup << 2);

                svga->scanline = 0;
                /* The first line below the split is doubled as the others are, except for a split
                   right after line 0 (PS/2 Model 30 286). */
                if (svga_vga_rule(svga, VGA_RULE_SPLIT) && (svga->split != 1))
                    svga->linecountff = 0;
                if (svga->attrregs[0x10] & 0x20) {
                    if (svga->adv_flags & FLAG_PANNING_ATI)
                        svga->panning_blank = 1;
                    else {
                        svga->scrollcache   = 0;
                        svga->half_pixel    = 0;
                        svga->x_add         = svga->left_overscan;
                    }
                }
            }
        }
        /* On the IBM VGA the interrupt came within half a line of the start of the last line
           displayed (PS/2 Model 30 286). */
        if (svga->vc == (svga->dispend - svga->ibm_vga)) {
            if (svga->vert_int_update && (svga->crtc[0x11] & 0x10)) {
                svga->vert_int = 1;
                svga->vert_int_update(svga);
            }
        }
        if (svga->vc == svga->dispend) {
            if (svga->vblank_start)
                svga->vblank_start(svga);

            svga->dispon = 0;
            blink_delay  = (svga->crtc[11] & 0x60) >> 5;
            if (svga->crtc[10] & 0x20)
                svga->cursoron = 0;
            else if (svga->ibm_vga)
                /* Twice as fast as characters, and only skewed by CRTC 11 bits 6-5
                   (PS/2 Model 30 286). */
                svga->cursoron = (svga->blink + 1) & 8;
            else if (svga_vga_rule(svga, VGA_RULE_BLINK))
                /* CRTC 11 bits 6-5 only skew it here as well (Millennium). */
                svga->cursoron = svga->blink & 16;
            else if (svga->cursor_noblink)
                svga->cursoron = 1;
            else if (blink_delay == 2)
                svga->cursoron = (((svga->blink >> svga->cursor_blink_half) % 96) >= 48);
            else
                svga->cursoron = (svga->blink >> svga->cursor_blink_half) & (16 + (16 * blink_delay));

            /* The periodic full redraw lasts two frames; an interlaced frame
               is two fields, so it lasts three there (one is spent on this
               retrace), as mon_changeframecount does: with two only one field
               was ever redrawn -- always the same one, the blink count being
               even -- and a line of the other field that missed its change
               stayed stale for good. */
            if (svga->ibm_vga ? !((svga->blink + 1) & 7) : !(svga->blink & 15))
                svga->fullchange = svga->interlace ? 3 : 2;

            svga->blink = (svga->blink + 1) & 0x7f;

            for (x = 0; x < ((svga->vram_mask + 1) >> 12); x++) {
                if (svga->changedvram[x])
                    svga->changedvram[x]--;
            }

            if (svga->fullchange)
                svga->fullchange--;

            uint8_t blank = (svga->scrblank & ~0x20) | (svga->seqregs[1] & 0x20);
            if (svga->scrblank != blank) {
                svga->scrblank   = blank;
                svga->fullchange = 3;
                svga_recalctimings(svga);
            } else if (svga->doubling_disabled != disable_doubling) {
                svga->fullchange = 3;
                svga_recalctimings(svga);
            }
        }
        if (svga->vc == svga->vsyncstart) {
            svga->dispon = 0;
            if (!svga_vga_rule(svga, VGA_RULE_RETRACE | VGA_RULE_RETRACE_BLANK))
                svga->cgastat |= 8;
            x = svga->hdisp;

            if (svga->interlace && !svga->oddeven)
                svga->lastline++;
            if (svga->interlace && svga->oddeven)
                svga->firstline--;

            wx = x;

            if (!svga->override) {
                if (svga->vertical_linedbl) {
                    wy = (svga->lastline - svga->firstline) << 1;
                    svga->vdisp = wy + 1;
                    svga_doblit(wx, wy, svga);
                } else {
                    wy = svga->lastline - svga->firstline;
                    svga->vdisp = wy + 1;
                    svga_doblit(wx, wy, svga);
                }
            }

            svga->firstline = 2000;
            svga->lastline  = 0;

            svga->firstline_draw = 2000;
            svga->lastline_draw  = 0;

            svga->oddeven ^= 1;

            svga->monitor->mon_changeframecount = svga->interlace ? 3 : 2;
            svga->vslines                       = 0;

            const uint32_t start = svga->ibm_vga ? svga->memaddr_retrace : svga->memaddr_latch;

            svga_load_start(svga, start);

            svga->cursoraddr     = ((svga->crtc[0xe] << 8) | svga->crtc[0xf]) + ((svga->crtc[0xb] & 0x60) >> 5) + svga->ca_adj;
            svga->cursoraddr     = (svga->cursoraddr << 2);

            if (svga->vsync_callback)
                svga->vsync_callback(svga);

            video_lightpen_vsync(svga->monitor);

            svga->start_retrace_latch = svga->crtc[0x4];
        }
#if 0
        if (svga->vc == lines_num) {
#endif
        if (svga->vc == svga->vtotal) {
            svga->vc       = 0;
            svga->scanline       = (svga->crtc[0x8] & 0x1f);
            svga->dispon   = 1;
            svga->displine = (svga->interlace && svga->oddeven) ? 1 : 0;

            /* One written 30 lines after the retrace flag still counted for the frame that
               began 34 lines after it (Millennium). */
            if (svga_vga_rule(svga, VGA_RULE_START_TOP))
                svga_load_start(svga, svga->memaddr_latch);

            if (svga->pan_latched)
                svga->pan_latched = 0; /* Already latched at the end of vertical retrace. */
            else
                svga_latch_panning(svga);

            svga->linecountff = 0;

            svga->hwcursor_on    = 0;
            svga->hwcursor_latch = svga->hwcursor;

            svga->dac_hwcursor_on    = 0;
            svga->dac_hwcursor_latch = svga->dac_hwcursor;

            svga->overlay_on    = 0;
            svga->overlay_latch = svga->overlay;
        }
        /* The VGA shows no cursor that starts below its end (PS/2 Model 30 286). */
        if ((svga->scanline == (svga->crtc[10] & 31)) &&
            (!svga_vga_rule(svga, VGA_RULE_CURSOR_RANGE) || ((svga->crtc[10] & 31) <= (svga->crtc[11] & 31))))
            svga->cursorvisible = 1;

        if (svga->dispon && display_rule)
            svga->cgastat &= ~1;
    }
}

int
svga_init(const device_t *info, svga_t *svga, void *priv, int memsize,
          void (*recalctimings_ex)(struct svga_t *svga),
          uint8_t (*video_in)(uint16_t addr, void *priv),
          void (*video_out)(uint16_t addr, uint8_t val, void *priv),
          void (*hwcursor_draw)(struct svga_t *svga, int displine),
          void (*overlay_draw)(struct svga_t *svga, int displine))
{
    svga->priv    = priv;
    svga->info    = info;
    svga->monitor = video_monitor_pending;

    vga_window.set = svga_window_set;

    svga->readmode = 0;

    svga->attrregs[0x11] = 0;
    svga->overscan_color = 0x000000;

    /* Color Plane Enable defaults to all four planes enabled. */
    svga->attrregs[0x12] = 0x0f;
    svga->plane_mask     = 0x0f;

    svga->left_overscan           = 8;
    svga->monitor->mon_overscan_x = 16;
    svga->monitor->mon_overscan_y = 32;
    svga->x_add                   = 8;
    svga->y_add                   = 16;
    svga->force_shifter_bypass    = 1;

    svga->crtc[0]           = 63;
    svga->crtc[6]           = 255;
    svga->dispontime        = 1000ULL << 32;
    svga->dispofftime       = 1000ULL << 32;
    svga->bpp               = 8;
    svga->vram              = calloc(memsize + 4096, 1);
    svga->vram_max          = memsize;
    svga->vram_display_mask = svga->vram_mask = memsize - 1;
    svga->decode_mask                         = 0x7fffff;
    svga->changedvram                         = calloc((memsize >> 12) + 1, 1);
    svga->recalctimings_ex                    = recalctimings_ex;
    svga->video_in                            = video_in;
    svga->video_out                           = video_out;
    svga->hwcursor_draw                       = hwcursor_draw;
    svga->overlay_draw                        = overlay_draw;
    svga->conv_16to32                         = svga_conv_16to32;
    svga->render                              = svga_render_blank;

    svga->hwcursor.cur_xsize = svga->hwcursor.cur_ysize = 32;

    svga->dac_hwcursor.cur_xsize = svga->dac_hwcursor.cur_ysize = 32;

    svga->translate_address         = NULL;
    svga->chain2_page_select        = 0;
    svga->ibm_vga                   = 0;
    svga->vga_rules                 = 0;

    svga->cable_connected = 1;
    svga->ksc5601_english_font_type = 0;

    /* TODO: Move DEVICE_MCA to 16-bit once the device flags have been appropriately corrected. */
    if ((info->flags & DEVICE_MCA) || (info->flags & DEVICE_MCA32) ||
        (info->flags & DEVICE_EISA) || (info->flags & DEVICE_AT32) ||
        (info->flags & DEVICE_OLB) || (info->flags & DEVICE_VLB) ||
        (info->flags & DEVICE_PCI) || (info->flags & DEVICE_AGP)) {
        svga->read = svga_read;
        svga->readw = svga_readw;
        svga->readl = svga_readl;
        svga->write = svga_write;
        svga->writew = svga_writew;
        svga->writel = svga_writel;
        mem_mapping_add(&svga->mapping, 0xa0000, 0x20000,
                        svga_read, svga_readw, svga_readl,
                        svga_write, svga_writew, svga_writel,
                        NULL, MEM_MAPPING_EXTERNAL, svga);
    /* The chances of ever seeing a C-BUS (S)VGA card are approximately zero, but you never know. */
    } else if ((info->flags & DEVICE_CBUS) || ((info->flags & machines[machine].bus_flags) & DEVICE_ISA16)) {
        svga->read = svga_read;
        svga->readw = svga_readw;
        svga->readl = NULL;
        svga->write = svga_write;
        svga->writew = svga_writew;
        svga->writel = NULL;
        mem_mapping_add(&svga->mapping, 0xa0000, 0x20000,
                        svga_read, svga_readw, NULL,
                        svga_write, svga_writew, NULL,
                        NULL, MEM_MAPPING_EXTERNAL, svga);
    } else {
        svga->read = svga_read;
        svga->readw = NULL;
        svga->readl = NULL;
        svga->write = svga_write;
        svga->writew = NULL;
        svga->writel = NULL;
        mem_mapping_add(&svga->mapping, 0xa0000, 0x20000,
                        svga_read, NULL, NULL,
                        svga_write, NULL, NULL,
                        NULL, MEM_MAPPING_EXTERNAL, svga);
    }
    svga_debug_add();

    timer_add(&svga->timer, svga_poll, svga, 1);

    if (svga->monitor == video_primary_monitor)
        svga_pri = svga;

    svga->ramdac_type = RAMDAC_6BIT;

    svga->map8            = svga->pallook;

    return 0;
}

void
svga_close(svga_t *svga)
{
    free(svga->changedvram);
    free(svga->vram);

    if ((svga->monitor != NULL) && (svga->monitor->mon_dpms))
        svga->monitor->mon_dpms = 0;

    if (svga_pri == svga)
        svga_pri = NULL;
}

uint32_t
svga_decode_addr(svga_t *svga, uint32_t addr, int write)
{
    int memory_map_mode = (svga->gdcreg[6] >> 2) & 3;

    /* Misc Output bit 1 (RAM Enable) clear: the card does not decode its
       display memory window. Windows 98 multi-monitor support relies on this
       to verify a secondary VGA card's legacy memory is off before it lets
       the card decode its PCI memory. */
    if (!(svga->miscout & 0x02) &&
        ((svga->ven_mem_enabled == NULL) ||
         !svga->ven_mem_enabled(svga->ven_mem_enabled_priv)))
        return 0xffffffff;

    addr &= 0x1ffff;

    switch (memory_map_mode) {
        case 0:
            break;
        case 1:
            if (addr >= 0x10000)
                return 0xffffffff;
            break;
        case 2:
            addr -= 0x10000;
            if (addr >= 0x8000)
                return 0xffffffff;
            break;
        default:
        case 3:
            addr -= 0x18000;
            if (addr >= 0x8000)
                return 0xffffffff;
            break;
    }

    if (memory_map_mode <= 1) {
        if (write)
            addr += svga->write_bank;
        else
            addr += svga->read_bank;
    }

    return addr;
}

/* The offset in the planes, times four. A0 has already selected the plane for
   odd/even accesses. On the VGA it stays in the offset unless graphics
   controller 6 bit 1 replaces it, which does not depend on odd/even mode:
   with A16 in the 128 KiB aperture, and with the page select in the others.
   On the IBM VGA it does that only with extended memory enabled (PS/2 Model
   30 286, #6553), on the others in any case (Millennium, Rage IIC, Rage 128
   Pro). The bits above A16 are a card's bank. */
static inline uint32_t
svga_planar_address(const svga_t *svga, uint32_t addr, int odd_even, int linear)
{
    if (!linear && (svga->vga_rules & VGA_RULE_WINDOW)) {
        const int extended = !(svga->vga_rules & VGA_RULE_WINDOW_SEQ4) || (svga->seqregs[4] & 2);

        if (!(svga->gdcreg[6] & 0x0c)) {
            if (extended && (svga->gdcreg[6] & 2))
                return ((addr & ~0x10001u) | ((addr >> 16) & 1)) << 2;
            addr &= ~0x10000u;
        } else if (svga->gdcreg[6] & 2)
            addr = (addr & ~1u) | (extended && !(svga->miscout & 0x20));
        return addr << 2;
    }

    if (odd_even) {
        unsigned page = svga->chain2_page_select && (svga->gdcreg[6] & 2) && !(svga->miscout & 0x20);
        addr = (addr & ~1u) | page;
    }
    return addr << 2;
}

/* The same for chain-4, where A1 and A0 select the plane. The VGA has A15
   and A14 in their place, and A16 goes nowhere (PS/2 Model 30 286, Rage IIC,
   Rage 128 Pro). A bank is taken to add whole planes of 64 KiB.
   On the Millennium A1 and A0 are 0 in the offset, A16 goes nowhere in the
   128 KiB aperture, nor do A15 and A14 without extended memory. */
static inline __attribute__((always_inline)) uint32_t
svga_chain4_address(const svga_t *svga, uint32_t addr, int linear)
{
    if (!linear && (svga->vga_rules & VGA_RULE_CHAIN4))
        return ((addr & 0xfffc) << 2) | ((addr & 0xc000) >> 12) | ((addr & ((svga->gdcreg[6] & 0x0c) ? ~0xffffu : ~0x1ffffu)) << 2);

    if (!linear && (svga->vga_rules & VGA_RULE_CHAIN4_64K)) {
        if (!(svga->gdcreg[6] & 0x0c))
            addr &= ~0x10000u;
        if (!(svga->seqregs[4] & 2))
            addr &= ~0xc000u;
    }

    return ((addr & 0xfffc) << 2) | ((addr & 0x30000) >> 14) | (addr & ~0x3ffff);
}

/* svga_expand8[n]: byte i is FFh if bit i of n is set. A plane's bit in a
   register becomes the byte that plane has in the latches and in memory; the
   low half serves the four-plane modes. */
#define EXPAND1(n) \
    ((((n) & 0x01) ? 0x00000000000000ffULL : 0) | (((n) & 0x02) ? 0x000000000000ff00ULL : 0) | \
     (((n) & 0x04) ? 0x0000000000ff0000ULL : 0) | (((n) & 0x08) ? 0x00000000ff000000ULL : 0) | \
     (((n) & 0x10) ? 0x000000ff00000000ULL : 0) | (((n) & 0x20) ? 0x0000ff0000000000ULL : 0) | \
     (((n) & 0x40) ? 0x00ff000000000000ULL : 0) | (((n) & 0x80) ? 0xff00000000000000ULL : 0))
#define EXPAND4(n)  EXPAND1(n), EXPAND1((n) + 1), EXPAND1((n) + 2), EXPAND1((n) + 3)
#define EXPAND16(n) EXPAND4(n), EXPAND4((n) + 4), EXPAND4((n) + 8), EXPAND4((n) + 12)
#define EXPAND64(n) EXPAND16(n), EXPAND16((n) + 16), EXPAND16((n) + 32), EXPAND16((n) + 48)

static const uint64_t svga_expand8[256] = { EXPAND64(0), EXPAND64(64), EXPAND64(128), EXPAND64(192) };

#undef EXPAND64
#undef EXPAND16
#undef EXPAND4
#undef EXPAND1

#define REPEAT8(val) ((uint8_t) (val) * 0x0101010101010101ULL)

static __inline uint8_t
svga_reverse8(uint8_t val)
{
    val = (val >> 4) | (val << 4);
    val = ((val & 0xcc) >> 2) | ((val & 0x33) << 2);
    return ((val & 0xaa) >> 1) | ((val & 0x55) << 1);
}

/* What the planes get from a byte written in write modes 0-3: the registers,
   read once per access, and one byte per plane as a result. */
typedef struct latched_write_t {
    uint64_t latch;
    uint8_t  mode;
    uint8_t  set_reset;
    uint8_t  set_reset_enable;
    uint8_t  rotate;
    uint8_t  operation;
    uint8_t  bit_mask;
    uint8_t  plain; /* write mode 0 stores the rotated byte as it is */
} latched_write_t;

static inline __attribute__((always_inline)) latched_write_t
svga_latched_write_setup(const svga_t *svga)
{
    latched_write_t lw;

    lw.latch            = svga->latch.q;
    lw.mode             = svga->writemode;
    lw.set_reset        = svga->gdcreg[0];
    lw.set_reset_enable = svga->gdcreg[1];
    lw.rotate           = svga->gdcreg[3] & 7;
    lw.operation        = svga->gdcreg[3] & 0x18;
    lw.bit_mask         = svga->gdcreg[8];
    lw.plain            = (lw.bit_mask == 0xff) && !lw.operation && (!lw.set_reset_enable || svga->set_reset_disabled);

    return lw;
}

static __inline uint64_t
svga_latched_write_value(const latched_write_t *lw, uint8_t val)
{
    uint8_t  bit_mask = lw->bit_mask;
    uint64_t planes;
    uint64_t mask;

    switch (lw->mode) {
        case 0:
            val    = (val >> lw->rotate) | (val << (8 - lw->rotate));
            planes = REPEAT8(val);
            if (lw->plain)
                return planes;
            /* Set/reset applies here even when it is disabled. */
            mask   = svga_expand8[lw->set_reset_enable];
            planes = (planes & ~mask) | (svga_expand8[lw->set_reset] & mask);
            break;
        case 1:
            return lw->latch;
        case 2:
            planes = svga_expand8[val];
            break;
        default:
            val = (val >> lw->rotate) | (val << (8 - lw->rotate));
            bit_mask &= val;
            planes = svga_expand8[lw->set_reset];
            break;
    }

    mask = REPEAT8(bit_mask);
    switch (lw->operation) {
        case 0x00: /* Set */
            return (planes & mask) | (lw->latch & ~mask);
        case 0x08: /* AND */
            return (planes | ~mask) & lw->latch;
        case 0x10: /* OR */
            return (planes & mask) | lw->latch;
        default: /* XOR */
            return (planes & mask) ^ lw->latch;
    }
}

/* Stores the bytes of the planes selected, and no others: an accelerator may
   be drawing next to them from its own thread. */
static __inline void
svga_store_planes(uint8_t *vram, uint32_t addr, uint64_t val, uint8_t planes, const int count)
{
    if ((count == 4) && (planes == 0x0f) && !(addr & 3)) {
        const uint32_t val32 = (uint32_t) val;

        memcpy(&vram[addr], &val32, sizeof(val32));
    } else if ((count == 8) && (planes == 0xff) && !(addr & 7))
        memcpy(&vram[addr], &val, sizeof(val));
    else {
        /* With an unaligned address two planes can share a byte, which then
           gets the higher one. */
        for (int i = 0; planes; i++, planes >>= 1, val >>= 8) {
            if (planes & 1)
                vram[addr | i] = (uint8_t) val;
        }
    }
}

/* The XGA's memory size probes watch the VGA window. Without an XGA they do
   nothing, so don't even call them: this is in the path of every access. */
static __inline void
svga_xga_write_probe(uint32_t addr, uint8_t val, svga_t *svga)
{
    if (xga_active && svga->xga)
        xga_write_test(addr, val, svga);
}

static __inline void
svga_xga_read_probe(uint32_t addr, svga_t *svga)
{
    if (xga_active && svga->xga)
        (void) xga_read_test(addr, svga);
}

static __inline void
svga_write_common(uint32_t addr, uint8_t val, uint8_t linear, void *priv)
{
    svga_t *svga       = (svga_t *) priv;
    uint8_t writemask2 = svga->writemask;

    if (svga->adv_flags & FLAG_ADDR_BY8)
        writemask2 = svga->seqregs[2];

    cycles -= video_timing_get(&svga->timing)->write_b;

    if (!linear) {
        svga_xga_write_probe(addr, val, svga);
        addr = svga_decode_addr(svga, addr, 1);
        if (addr == 0xffffffff) {
            svga_log("WriteCommon Over.\n");
            return;
        }
    }

    if (!(svga->gdcreg[6] & 1))
        svga->fullchange = svga->monitor->mon_changeframecount;

    if ((svga->adv_flags & FLAG_ADDR_BY16) && (svga->writemode == 4 || svga->writemode == 5))
        addr <<= 4;
    else if ((svga->adv_flags & FLAG_ADDR_BY8) && (svga->writemode < 4))
        addr <<= 3;
    else if (((svga->chain4 && (svga->packed_chain4 || svga->force_old_addr)) || svga->fb_only) && (svga->writemode < 4)) {
        writemask2 &= 1 << (addr & 3);
        addr &= ~3;
    } else if (svga->chain4 && (svga->writemode < 4)) {
        writemask2 &= 1 << (addr & 3);
        if (!linear)
            addr &= ~3;
        addr = svga_chain4_address(svga, addr, linear);
    } else {
        if (svga->chain2_write)
            writemask2 &= 0x5 << (addr & 1);
        addr = svga_planar_address(svga, addr, svga->chain2_write, linear);
    }

    if (!writemask2 && svga->writemode < 4)
        return;

    addr &= svga->decode_mask;

    if (svga->translate_address)
        addr = svga->translate_address(addr, priv);

    if (addr >= svga->vram_max) {
        svga_log("WriteBankedOver=%08x, val=%02x.\n", addr & svga->vram_mask, val);
        return;
    }

    addr &= svga->vram_mask;

    svga->changedvram[addr >> 12] = svga->monitor->mon_changeframecount;

    if (svga->writemode >= 4) {
        if (svga->ven_write)
            svga->ven_write(svga, val, addr);
        return;
    }

    /* Undocumented Cirrus Logic behavior: The datasheet says that, with EXT_WRITE and FLAG_ADDR_BY8, the write mask only
       changes meaning in write modes 4 and 5, as well as write mode 1. In reality, however, all other write modes are also
       affected, as proven by the Windows 3.1 CL-GD 5422/4 drivers in 8bpp modes. */
    if ((svga->adv_flags & FLAG_EXT_WRITE) && (svga->adv_flags & FLAG_ADDR_BY8))
        writemask2 = svga_reverse8(writemask2);

    const latched_write_t lw = svga_latched_write_setup(svga);

    if (svga->adv_flags & FLAG_LATCH8)
        svga_store_planes(svga->vram, addr, svga_latched_write_value(&lw, val), writemask2, 8);
    else
        svga_store_planes(svga->vram, addr, svga_latched_write_value(&lw, val), writemask2 & 0x0f, 4);
}

/* Loads the latches of four or eight planes; the latches of the planes not
   in use keep what they have. */
static __inline void
svga_load_latches(svga_t *svga, uint32_t addr, uint8_t count)
{
    if ((count == 4) && !(addr & 3))
        memcpy(&svga->latch.d[0], &svga->vram[addr], 4);
    else if ((count == 8) && !(addr & 7))
        memcpy(&svga->latch.q, &svga->vram[addr], 8);
    else {
        for (uint8_t i = 0; i < count; i++)
            svga->latch.b[i] = svga->vram[addr | i];
    }
}

/* Read mode 1: a bit is set where every plane that is cared about has the
   colour compared with. */
static __inline uint8_t
svga_color_compare(const svga_t *svga, uint8_t count)
{
    const uint8_t care = svga->colournocare & ((count == 8) ? 0xff : 0x0f);
    uint64_t      diff = (svga->latch.q ^ svga_expand8[svga->colourcompare]) & svga_expand8[care];

    diff |= diff >> 32;
    diff |= diff >> 16;
    diff |= diff >> 8;

    return ~diff & 0xff;
}

static __inline uint8_t
svga_read_common(uint32_t addr, uint8_t linear, void *priv)
{
    svga_t  *svga       = (svga_t *) priv;
    uint32_t latch_addr = 0;
    int      readplane  = svga->readplane;
    uint8_t  count;

    if (svga->adv_flags & FLAG_ADDR_BY8)
        readplane = svga->gdcreg[4] & 7;

    cycles -= video_timing_get(&svga->timing)->read_b;

    if (!linear) {
        svga_xga_read_probe(addr, svga);
        addr = svga_decode_addr(svga, addr, 0);
        if (addr == 0xffffffff)
            return 0xff;
    }

    count = 2;
    if (svga->adv_flags & FLAG_LATCH8)
        count = 3;

    latch_addr = (addr << count) & svga->decode_mask;
    count      = (1 << count);

    if (svga->adv_flags & FLAG_ADDR_BY16)
        addr <<= 4;
    else if (svga->adv_flags & FLAG_ADDR_BY8)
        addr <<= 3;
    else if ((svga->chain4 && (svga->packed_chain4 || svga->force_old_addr)) || svga->fb_only) {
        addr &= svga->decode_mask;
        if (svga->translate_address)
            addr = svga->translate_address(addr, priv);
        if (addr >= svga->vram_max)
            return 0xff;
        latch_addr = (addr & svga->vram_mask) & ~3;
        svga_load_latches(svga, latch_addr, count);
        return svga->vram[addr & svga->vram_mask];
    } else if (svga->chain4 && !svga->force_old_addr) {
        readplane = addr & 3;
        addr      = svga_chain4_address(svga, addr, linear);
        latch_addr = addr;
    } else {
        if (svga->chain2_read)
            readplane = (readplane & 2) | (addr & 1);
        addr = svga_planar_address(svga, addr, svga->chain2_read, linear);
        if ((!linear && (svga->vga_rules & VGA_RULE_WINDOW)) ||
            (svga->chain2_read && (svga->chain2_page_select || (svga->adv_flags & FLAG_CHAIN2_LATCH))))
            latch_addr = addr;
    }

    addr &= svga->decode_mask;

    if (svga->translate_address) {
        latch_addr = svga->translate_address(latch_addr, priv);
        addr       = svga->translate_address(addr, priv);
    }

    /* standard VGA latched access */
    if (latch_addr >= svga->vram_max) {
        for (uint8_t i = 0; i < count; i++)
            svga->latch.b[i] = 0xff;
    } else {
        latch_addr &= svga->vram_mask;
        svga_load_latches(svga, latch_addr, count);
    }

    if (addr >= svga->vram_max)
        return 0xff;

    addr &= svga->vram_mask;

    if (svga->readmode)
        return svga_color_compare(svga, count);

    return svga->vram[addr | readplane];
}

/* The bus charge of a word/dword access on the slow (planar, latched or
   raster-op) path. On an ISA or MCA card it crosses the bus once at the
   card's word/dword timing even though the card splits it into byte
   operations (a 32-bit write to a 16-bit card is two 16-bit bus cycles, not
   four byte ones). On the other buses it is a single bus access as well,
   so it is charged once too; but there a card's word/dword timing can be
   below its byte timing (Rage 128 and Banshee: write_b 2, write_l 1), so
   the charge is never less than that of one byte. */
static __inline int
svga_slow_charge(const svga_t *svga, int timing, int timing_b)
{
    const video_timings_t *t = svga->timing.desc;

    if (t && ((t->type == VIDEO_ISA) || (t->type == VIDEO_MCA)))
        return timing;

    return (timing > timing_b) ? timing : timing_b;
}

/* VRAM at an address svga_write_plain() worked out, marked as changed, or
   NULL if the card has no memory there. */
static __inline uint8_t *
svga_plain_vram(svga_t *svga, uint32_t addr)
{
    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return NULL;

    addr &= svga->vram_mask;
    svga->changedvram[addr >> 12] = svga->monitor->mon_changeframecount;

    return &svga->vram[addr];
}

/* The 64 KiB window in a graphics mode, RAM enabled, nothing odd about its
   addresses but translate_address(). */
static __inline int
svga_is_direct(const svga_t *svga)
{
    if (((svga->gdcreg[6] & (svga_vga_rule(svga, VGA_RULE_WINDOW) ? 0x0f : 0x0d)) ^ 0x05) | (~svga->miscout & 0x02) | svga->chain2_write |
        (svga->adv_flags & (FLAG_ADDR_BY8 | FLAG_LATCH8)) | xga_active)
        return 0;

    return svga->timing.generation == video_timing_generation;
}

/* And write mode 0, set/reset off, no rotation or operation, bit mask FFh. */
static __inline int
svga_is_plain(const svga_t *svga)
{
    if (svga->writemode | svga->gdcreg[1] | (svga->gdcreg[3] & 0x1f) | (svga->gdcreg[8] ^ 0xff))
        return 0;

    return !svga->translate_address && svga_is_direct(svga);
}

/* The short way for a write to A0000-AFFFF in mode 13h, Mode X and the like,
   where only the plane mask stands between the value and the planes. Does
   what one svga_write_common() call per byte does, with the bus charge of
   the access; or returns 0 with nothing done if the write is of another
   kind. The cards change these registers in many places, so they are looked
   at each time; only vga_window keeps them, until anything else has run. */
static inline __attribute__((always_inline)) int
svga_write_plain(svga_t *svga, uint32_t addr, uint32_t val, const int nbytes)
{
    const video_timing_t *timing = &svga->timing;
    uint8_t               planes = svga->writemask;
    uint8_t              *vram;

    if (!svga_is_plain(svga))
        return 0;

    addr &= 0x1ffff;
    if (addr > (0x10000U - nbytes))
        return 0;
    addr += svga->write_bank;
    if (addr > (0xffffffffU - nbytes))
        return 0;

    if (svga->chain4 || svga->fb_only) {
        const int     plane = addr & 3;
        const uint8_t all   = (1 << nbytes) - 1;

        if ((plane + nbytes) > 4)
            return 0;

        addr &= ~3;
        if (!svga->packed_chain4 && !svga->force_old_addr && !svga->fb_only)
            addr = svga_chain4_address(svga, addr, 0);

        planes = (planes >> plane) & all;
        if (planes && ((vram = svga_plain_vram(svga, addr)) != NULL)) {
            vram += plane;
            if (planes == all)
                memcpy(vram, &val, nbytes);
            else {
                for (int i = 0; i < nbytes; i++) {
                    if (planes & (1 << i))
                        vram[i] = (uint8_t) (val >> (i << 3));
                }
            }
        }
    } else if (planes) {
        planes &= 0x0f;
        for (int i = 0; i < nbytes; i++, val >>= 8) {
            if ((vram = svga_plain_vram(svga, (addr + i) << 2)) == NULL)
                continue;
            if (planes == 0x0f)
                memset(vram, (uint8_t) val, 4);
            else {
                for (int plane = 0; plane < 4; plane++) {
                    if (planes & (1 << plane))
                        vram[plane] = (uint8_t) val;
                }
            }
        }
    }

    if (nbytes == 1)
        cycles -= timing->write_b;
    else
        cycles -= svga_slow_charge(svga, (nbytes == 2) ? timing->write_w : timing->write_l, timing->write_b);

    return 1;
}

/* The same for the 16-colour modes: with a bit mask, latches, set/reset and
   so on, and for cards that translate addresses. */
static inline __attribute__((always_inline)) int
svga_write_latched(svga_t *svga, uint32_t addr, uint32_t val, const int nbytes)
{
    const video_timing_t *timing = &svga->timing;
    const uint8_t         planes = svga->writemask & 0x0f;
    latched_write_t       lw;

    addr &= 0x1ffff;
    if (svga->chain4 || svga->fb_only || (svga->writemode > 3) || !planes || !svga_is_direct(svga) || (addr > (0x10000U - nbytes)))
        return 0;
    addr += svga->write_bank;
    if (addr > (0xffffffffU - nbytes))
        return 0;

    lw = svga_latched_write_setup(svga);
    for (int i = 0; i < nbytes; i++, val >>= 8) {
        uint32_t a = ((addr + i) << 2) & svga->decode_mask;

        if (svga->translate_address)
            a = svga->translate_address(a, svga);
        if (a >= svga->vram_max)
            continue;
        a &= svga->vram_mask;
        svga->changedvram[a >> 12] = svga->monitor->mon_changeframecount;
        svga_store_planes(svga->vram, a, svga_latched_write_value(&lw, val & 0xff), planes, 4);
    }

    if (nbytes == 1)
        cycles -= timing->write_b;
    else
        cycles -= svga_slow_charge(svga, (nbytes == 2) ? timing->write_w : timing->write_l, timing->write_b);

    return 1;
}

/* Lets compiled code do the writes to A0000-AFFFF (vga_window), if every
   aligned one is as svga_write_plain() or, with svga->fast set, the direct
   store of svga_writew_common() does it: to all planes in the chain-4 modes
   and to one plane in the others, in memory the card has. */
static void
svga_window_set(const mem_mapping_t *map)
{
    const svga_t         *svga   = (const svga_t *) map->priv;
    const video_timing_t *timing = &svga->timing;
    uint32_t              span   = 0x40000;
    uint32_t              spread = 0;
    uint32_t              planes;
    uint32_t              bank;
    uint32_t              base;
    uint32_t              bits;

    /* A card without a handler for words or dwords gets them in parts. */
    if ((map->write_b != svga_write) || (map->write_w && (map->write_w != svga_writew)) || (map->write_l && (map->write_l != svga_writel)))
        return;

    planes = svga->writemask & 0x0f;
    bank   = svga->write_bank;
    base   = bank;
    if (!svga_is_plain(svga) || (bank >> 28))
        return;

    if (svga->chain4 || svga->fb_only) {
        if (planes != 0x0f)
            return;
        if (svga->packed_chain4 || svga->force_old_addr || svga->fb_only) {
            if (bank & 0xfff)
                return;
            span = 0x10000;
        } else {
            /* The window is not laid out evenly then. */
            if ((bank & 0xffff) || svga->fast || (svga->vga_rules & VGA_RULE_CHAIN4))
                return;
            if ((svga->vga_rules & VGA_RULE_CHAIN4_64K) && !(svga->seqregs[4] & 2))
                return;
            base   = (bank & ~0x3ffff) | ((bank & 0x30000) >> 14);
            spread = ~3;
        }
    } else {
        if (!planes || (planes & (planes - 1)) || (bank & 0x3ff) || svga->fast)
            return;
        base   = (bank << 2) + ((planes == 8) ? 3 : (planes >> 1));
        spread = ~0;
    }

    /* The last byte, and all address bits up to its highest. */
    span += (base & ~0xfff) - 1;
    bits  = 0xffffffff >> __builtin_clz(span);
    if ((span >= svga->vram_max) || ((svga->decode_mask & svga->vram_mask & bits) != bits))
        return;

    vga_window.vram      = &svga->vram[base];
    vga_window.changed   = &svga->changedvram[base >> 12];
    vga_window.spread    = spread;
    vga_window.frames    = svga->monitor->mon_changeframecount;
    vga_window.charge[0] = timing->write_b;
    vga_window.charge[1] = svga->fast ? timing->write_w : svga_slow_charge(svga, timing->write_w, timing->write_b);
    vga_window.charge[2] = svga->fast ? timing->write_l : svga_slow_charge(svga, timing->write_l, timing->write_b);
    if (!map->write_w)
        vga_window.charge[1] = 2 * vga_window.charge[0];
    if (!map->write_l)
        vga_window.charge[2] = 2 * vga_window.charge[1];
    vga_window.len       = 0x10000;
}

/* Not inlined, so that plain writes save no registers for it. */
static __attribute__((noinline)) void
svga_write_other(uint32_t addr, uint8_t val, void *priv)
{
    if (!svga_write_latched((svga_t *) priv, addr, val, 1))
        svga_write_common(addr, val, 0, priv);
}

void
svga_write(uint32_t addr, uint8_t val, void *priv)
{
    if (!svga_write_plain((svga_t *) priv, addr, val, 1))
        svga_write_other(addr, val, priv);
}

void
svga_write_linear(uint32_t addr, uint8_t val, void *priv)
{
    svga_write_common(addr, val, 1, priv);
}

uint8_t
svga_read(uint32_t addr, void *priv)
{
    return svga_read_common(addr, 0, priv);
}

uint8_t
svga_read_linear(uint32_t addr, void *priv)
{
    return svga_read_common(addr, 1, priv);
}

/* For the memory viewer: the byte svga_read_common() returns in read mode 0,
   found the same way but without loading the latches, taking wait states or
   answering the XGA's memory probes. In read mode 1 the byte of the plane
   read mode 0 would read is given instead of the colour compare. Cards whose
   handlers bank and then call svga_read_linear() call this with linear set. */
uint8_t *
svga_debug_ptr_common(uint32_t addr, uint8_t linear, int write, svga_t *svga)
{
    int readplane = svga->readplane;

    if (svga->adv_flags & FLAG_ADDR_BY8)
        readplane = svga->gdcreg[4] & 7;

    if (!linear) {
        addr = svga_decode_addr(svga, addr, 0);
        if (addr == 0xffffffff)
            return NULL;
    }

    if (svga->adv_flags & FLAG_ADDR_BY16)
        addr <<= 4;
    else if (svga->adv_flags & FLAG_ADDR_BY8)
        addr <<= 3;
    else if ((svga->chain4 && (svga->packed_chain4 || svga->force_old_addr)) || svga->fb_only) {
        readplane = 0;
    } else if (svga->chain4 && !svga->force_old_addr) {
        readplane = addr & 3;
        addr      = svga_chain4_address(svga, addr, linear);
    } else {
        if (svga->chain2_read)
            readplane = (readplane & 2) | (addr & 1);
        addr = svga_planar_address(svga, addr, svga->chain2_read, linear);
    }

    addr &= svga->decode_mask;
    if (svga->translate_address)
        addr = svga->translate_address(addr, svga);
    if (addr >= svga->vram_max)
        return NULL;
    addr = (addr & svga->vram_mask) | readplane;

    if (write) {
        svga->changedvram[(addr & svga->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
        svga->fullchange = 2;
    }

    return &svga->vram[addr & svga->vram_mask];
}

static uint8_t *
svga_debug_ptr(uint32_t addr, int write, void *priv)
{
    return svga_debug_ptr_common(addr, 0, write, (svga_t *) priv);
}

static uint8_t *
svga_debug_ptr_linear(uint32_t addr, int write, void *priv)
{
    return svga_debug_ptr_common(addr, 1, write, (svga_t *) priv);
}

/* As svga_readb_linear(). */
static uint8_t *
svga_debug_ptr_linear_fast(uint32_t addr, int write, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    if (!svga->fast)
        return svga_debug_ptr_common(addr, 1, write, svga);

    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return NULL;
    addr &= svga->vram_mask;

    if (write) {
        svga->changedvram[addr >> 12] = svga->monitor->mon_changeframecount;
        svga->fullchange = 2;
    }

    return &svga->vram[addr];
}

/* The memory viewer's way in through this file's handlers, on svga->mapping
   and on the linear frame buffers that have the svga_t as their priv. */
void
svga_debug_add(void)
{
    mem_debug_add(svga_read, svga_write, svga_debug_ptr);
    mem_debug_add(svga_read_linear, svga_write_linear, svga_debug_ptr_linear);
    mem_debug_add(svga_readb_linear, svga_writeb_linear, svga_debug_ptr_linear_fast);
}

void
svga_doblit(int wx, int wy, svga_t *svga)
{
    int       y_add;
    int       x_add;
    int       y_start;
    int       x_start;
    int       bottom;
    uint32_t *p;
    int       i;
    int       j;
    int       xs_temp;
    int       ys_temp;

    y_add   = enable_overscan ? svga->monitor->mon_overscan_y : 0;
    x_add   = enable_overscan ? svga->monitor->mon_overscan_x : 0;
#ifdef USE_OLD_CALCULATION
    y_start = enable_overscan ? 0 : (svga->monitor->mon_overscan_y >> 1);
    x_start = enable_overscan ? 0 : (svga->monitor->mon_overscan_x >> 1);
    bottom  = (svga->monitor->mon_overscan_y >> 1);
#else
    y_start = enable_overscan ? 0 : svga->y_add;
    x_start = enable_overscan ? 0 : svga->left_overscan;
    bottom  = svga->monitor->mon_overscan_y - svga->y_add;
#endif

    if (svga->vertical_linedbl) {
        y_add <<= 1;
        y_start <<= 1;
        bottom <<= 1;
    }

    if ((wx <= 0) || (wy <= 0))
        return;

    if (svga->vertical_linedbl)
        svga->y_add <<= 1;

    xs_temp = wx;
    ys_temp = wy + 1;
    if (svga->vertical_linedbl)
        ys_temp++;
    if (xs_temp < 64)
        xs_temp = 640;
    if (ys_temp < 32)
        ys_temp = 200;

    if (svga->panel_blit && svga->panel_blit(svga, x_start, y_start, xs_temp, ys_temp)) {
        if (svga->vertical_linedbl)
            svga->y_add >>= 1;
        return;
    }

    if ((svga->crtc[0x17] & 0x80) && ((xs_temp != svga->monitor->mon_xsize) || (ys_temp != svga->monitor->mon_ysize) || video_force_resize_get_monitor(svga->monitor))) {
        /* Screen res has changed.. fix up, and let them know. */
        svga->monitor->mon_xsize = xs_temp;
        svga->monitor->mon_ysize = ys_temp;

        if ((svga->monitor->mon_xsize > 1984) || (svga->monitor->mon_ysize > 2016)) {
            /* 2048x2048 is the biggest safe render texture, to account for overscan,
               we suppress overscan starting from x 1984 and y 2016. */
            x_add             = 0;
            y_add             = 0;
            suppress_overscan = 1;
        } else
            suppress_overscan = 0;

        /* Block resolution changes while in DPMS mode to avoid getting a bogus
           screen width (320). We're already rendering a blank screen anyway. */
        if (!svga->dpms)
            set_screen_size_monitor(svga->monitor->mon_xsize + x_add, svga->monitor->mon_ysize + y_add, svga->monitor);

        if (video_force_resize_get_monitor(svga->monitor))
            video_force_resize_set_monitor(0, svga->monitor);
    }

    if ((wx >= 160) && ((wy + 1) >= 120)) {
        /* A border row ends with its row of the target buffer, which is 2048 pixels wide. */
        const int width = MIN(svga->monitor->mon_xsize + x_add, 2048);

        /* Draw (overscan_size - scroll size) lines of overscan on top and bottom. */
        for (i = 0; i < svga->y_add; i++) {
            p = &svga->monitor->target_buffer->line[i & 0x7ff][0];

            for (j = 0; j < width; j++)
                p[j] = svga->dpms ? 0 : svga->overscan_color;
        }

        for (i = 0; i < bottom; i++) {
            p = &svga->monitor->target_buffer->line[(svga->monitor->mon_ysize + svga->y_add + i) & 0x7ff][0];

            for (j = 0; j < width; j++)
                p[j] = svga->dpms ? 0 : svga->overscan_color;
        }
    }

    video_blit_memtoscreen_monitor(x_start, y_start, svga->monitor->mon_xsize + x_add, svga->monitor->mon_ysize + y_add, svga->monitor);

    if (svga->vertical_linedbl)
        svga->y_add >>= 1;
}

void
svga_writeb_linear(uint32_t addr, uint8_t val, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    if (!svga->fast) {
        svga_write_linear(addr, val, priv);
        return;
    }

    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return;
    addr &= svga->vram_mask;
    svga->changedvram[addr >> 12] = svga->monitor->mon_changeframecount;
    svga->vram[addr]              = val;
}

/* A word or dword in write modes 0-3 with the standard four-plane
   addressing: the same VRAM, changedvram and fullchange results as one
   svga_write_common() call per byte, lowest byte first, with the register
   state read once per access. Nothing a byte writes (VRAM, changedvram,
   fullchange, the XGA test state) is read back by the next byte, and the
   latches are only loaded by reads. */
static void
svga_write_planar(svga_t *svga, uint32_t addr, uint32_t val, int nbytes, uint8_t linear)
{
    uint8_t *const       vram        = svga->vram;
    uint8_t *const       changedvram = svga->changedvram;
    const int            framecount  = svga->monitor->mon_changeframecount;
    const uint32_t       decode_mask = svga->decode_mask;
    const uint32_t       vram_max    = svga->vram_max;
    const uint32_t       vram_mask   = svga->vram_mask;
    uint32_t           (*translate)(uint32_t addr, void *priv) = svga->translate_address;
    const uint8_t        writemask   = svga->writemask;
    const int            text        = !(svga->gdcreg[6] & 1);
    const int            chain4_byte = (svga->chain4 && (svga->packed_chain4 || svga->force_old_addr)) || svga->fb_only;
    const int            chain4      = svga->chain4;
    const int            chain2      = svga->chain2_write;
    const latched_write_t lw         = svga_latched_write_setup(svga);

    for (int n = 0; n < nbytes; n++, addr++, val >>= 8) {
        uint32_t a          = addr;
        uint8_t  b          = val & 0xff;
        uint8_t  writemask2 = writemask;

        if (!linear) {
            svga_xga_write_probe(a, b, svga);
            a = svga_decode_addr(svga, a, 1);
            if (a == 0xffffffff)
                continue;
        }

        if (text)
            svga->fullchange = svga->monitor->mon_changeframecount;

        if (chain4_byte) {
            writemask2 &= 1 << (a & 3);
            a &= ~3;
        } else if (chain4) {
            writemask2 &= 1 << (a & 3);
            if (!linear)
                a &= ~3;
            a = svga_chain4_address(svga, a, linear);
        } else {
            if (chain2)
                writemask2 &= 0x5 << (a & 1);
            a = svga_planar_address(svga, a, chain2, linear);
        }

        if (!writemask2)
            continue;

        a &= decode_mask;

        if (translate)
            a = translate(a, svga);

        if (a >= vram_max)
            continue;

        a &= vram_mask;

        changedvram[a >> 12] = framecount;

        svga_store_planes(vram, a, svga_latched_write_value(&lw, b), writemask2 & 0x0f, 4);
    }
}

void
svga_writew_common(uint32_t addr, uint16_t val, uint8_t linear, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    if (!svga->fast) {
        if (!linear && (svga_write_plain(svga, addr, val, 2) || svga_write_latched(svga, addr, val, 2)))
            return;

        int bus_cycles = cycles - svga_slow_charge(svga, video_timing_get(&svga->timing)->write_w, video_timing_get(&svga->timing)->write_b);
        if ((svga->writemode < 4) && !(svga->adv_flags & (FLAG_ADDR_BY8 | FLAG_ADDR_BY16 | FLAG_LATCH8 | FLAG_EXT_WRITE)))
            svga_write_planar(svga, addr, val, 2, linear);
        else {
            svga_write_common(addr, val, linear, priv);
            svga_write_common(addr + 1, val >> 8, linear, priv);
        }
        cycles = bus_cycles;
        return;
    }

    cycles -= video_timing_get(&svga->timing)->write_w;

    if (!linear) {
        svga_xga_write_probe(addr, val & 0xff, svga);
        svga_xga_write_probe(addr + 1, val >> 8, svga);
        addr = svga_decode_addr(svga, addr, 1);

        if (addr == 0xffffffff)
            return;
    }

    addr &= svga->decode_mask;
    if (svga->translate_address) {
        uint32_t addr2 = svga->translate_address(addr, priv);
        if (addr2 < svga->vram_max) {
            svga->vram[addr2 & svga->vram_mask] = val & 0xff;
            svga->changedvram[addr2 >> 12]      = svga->monitor->mon_changeframecount;
        }
        addr2 = svga->translate_address(addr + 1, priv);
        if (addr2 < svga->vram_max) {
            svga->vram[addr2 & svga->vram_mask] = (val >> 8) & 0xff;
            svga->changedvram[addr2 >> 12]      = svga->monitor->mon_changeframecount;
        }
        return;
    }
    if (addr >= svga->vram_max)
        return;
    addr &= svga->vram_mask;

    svga->changedvram[addr >> 12]   = svga->monitor->mon_changeframecount;
    *(uint16_t *) &svga->vram[addr] = val;
}

void
svga_writew(uint32_t addr, uint16_t val, void *priv)
{
    svga_writew_common(addr, val, 0, priv);
}

void
svga_writew_linear(uint32_t addr, uint16_t val, void *priv)
{
    svga_writew_common(addr, val, 1, priv);
}

void
svga_writel_common(uint32_t addr, uint32_t val, uint8_t linear, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    if (!svga->fast) {
        if (!linear && (svga_write_plain(svga, addr, val, 4) || svga_write_latched(svga, addr, val, 4)))
            return;

        int bus_cycles = cycles - svga_slow_charge(svga, video_timing_get(&svga->timing)->write_l, video_timing_get(&svga->timing)->write_b);
        if ((svga->writemode < 4) && !(svga->adv_flags & (FLAG_ADDR_BY8 | FLAG_ADDR_BY16 | FLAG_LATCH8 | FLAG_EXT_WRITE)))
            svga_write_planar(svga, addr, val, 4, linear);
        else {
            svga_write_common(addr, val, linear, priv);
            svga_write_common(addr + 1, val >> 8, linear, priv);
            svga_write_common(addr + 2, val >> 16, linear, priv);
            svga_write_common(addr + 3, val >> 24, linear, priv);
        }
        cycles = bus_cycles;
        return;
    }

    cycles -= video_timing_get(&svga->timing)->write_l;

    if (!linear) {
        svga_xga_write_probe(addr, val & 0xff, svga);
        svga_xga_write_probe(addr + 1, (val >> 8) & 0xff, svga);
        svga_xga_write_probe(addr + 2, (val >> 16) & 0xff, svga);
        svga_xga_write_probe(addr + 3, (val >> 24) & 0xff, svga);
        addr = svga_decode_addr(svga, addr, 1);

        if (addr == 0xffffffff)
            return;
    }

    addr &= svga->decode_mask;
    if (svga->translate_address) {
        uint32_t addr2 = svga->translate_address(addr, priv);
        if (addr2 < svga->vram_max) {
            svga->vram[addr2 & svga->vram_mask] = val & 0xff;
            svga->changedvram[addr2 >> 12]      = svga->monitor->mon_changeframecount;
        }
        addr2 = svga->translate_address(addr + 1, priv);
        if (addr2 < svga->vram_max) {
            svga->vram[addr2 & svga->vram_mask] = (val >> 8) & 0xff;
            svga->changedvram[addr2 >> 12]      = svga->monitor->mon_changeframecount;
        }
        addr2 = svga->translate_address(addr + 2, priv);
        if (addr2 < svga->vram_max) {
            svga->vram[addr2 & svga->vram_mask] = (val >> 16) & 0xff;
            svga->changedvram[addr2 >> 12]      = svga->monitor->mon_changeframecount;
        }
        addr2 = svga->translate_address(addr + 3, priv);
        if (addr2 < svga->vram_max) {
            svga->vram[addr2 & svga->vram_mask] = (val >> 24) & 0xff;
            svga->changedvram[addr2 >> 12]      = svga->monitor->mon_changeframecount;
        }
        return;
    }
    if (addr >= svga->vram_max)
        return;

    addr &= svga->vram_mask;

    svga->changedvram[addr >> 12]   = svga->monitor->mon_changeframecount;
    *(uint32_t *) &svga->vram[addr] = val;
}

void
svga_writel(uint32_t addr, uint32_t val, void *priv)
{
    svga_writel_common(addr, val, 0, priv);
}

void
svga_writel_linear(uint32_t addr, uint32_t val, void *priv)
{
    svga_writel_common(addr, val, 1, priv);
}

uint8_t
svga_readb_linear(uint32_t addr, void *priv)
{
    const svga_t *svga = (svga_t *) priv;

    if (!svga->fast)
        return svga_read_linear(addr, priv);

    addr &= svga->decode_mask;
    if (addr >= svga->vram_max)
        return 0xff;

    return svga->vram[addr & svga->vram_mask];
}

/* On the NM2093 each part of a planar read within an aligned dword
   selects one latch group. A single byte selects itself, multiple bytes
   select the high byte of the last word touched. Process the high part
   first so the low part supplies the latches for a subsequent VGA write.
   The caller accounts for the timing of the entire access. */
static uint32_t
svga_nm_read_planar(svga_t *svga, uint32_t addr, unsigned int width)
{
    uint32_t value = 0;

    while (width) {
        const uint32_t last  = addr + width - 1;
        const uint32_t first = (last & ~3u) > addr ? (last & ~3u) : addr;
        const uint32_t lane  = first == last ? last : (last | 1u);

        if (svga->readmode) {
            /* Color compare is shared by all bytes in this part. */
            const uint32_t compare = svga_read_common(lane, 0, svga);

            for (uint32_t i = first; i <= last; i++)
                value |= compare << ((i - addr) * 8);
        } else {
            for (uint32_t i = first; i <= last; i++)
                value |= (uint32_t) svga_read_common(i, 0, svga) << ((i - addr) * 8);
            if (lane != last)
                (void) svga_read_common(lane, 0, svga);
        }
        width = first - addr;
    }

    return value;
}

uint16_t
svga_readw_common(uint32_t addr, uint8_t linear, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    if (!svga->fast) {
        int      bus_cycles = cycles - svga_slow_charge(svga, video_timing_get(&svga->timing)->read_w, video_timing_get(&svga->timing)->read_b);
        uint16_t ret;

        if ((svga->adv_flags & FLAG_NM_WIDE_READ) && !linear && !svga->chain4 && !svga->fb_only)
            ret = svga_nm_read_planar(svga, addr, 2);
        else
            ret = svga_read_common(addr, linear, priv) | (svga_read_common(addr + 1, linear, priv) << 8);
        cycles              = bus_cycles;
        return ret;
    }

    cycles -= video_timing_get(&svga->timing)->read_w;

    if (!linear) {
        svga_xga_read_probe(addr, svga);
        svga_xga_read_probe(addr + 1, svga);
        addr = svga_decode_addr(svga, addr, 0);
        if (addr == 0xffffffff)
            return 0xffff;
    }

    addr &= svga->decode_mask;
    if (svga->translate_address) {
        uint8_t  val1  = 0xff;
        uint8_t  val2  = 0xff;
        uint32_t addr2 = svga->translate_address(addr, priv);
        if (addr2 < svga->vram_max)
            val1 = svga->vram[addr2 & svga->vram_mask];
        addr2 = svga->translate_address(addr + 1, priv);
        if (addr2 < svga->vram_max)
            val2 = svga->vram[addr2 & svga->vram_mask];
        return (val2 << 8) | val1;
    }
    if (addr >= svga->vram_max)
        return 0xffff;

    return *(uint16_t *) &svga->vram[addr & svga->vram_mask];
}

uint16_t
svga_readw(uint32_t addr, void *priv)
{
    return svga_readw_common(addr, 0, priv);
}

uint16_t
svga_readw_linear(uint32_t addr, void *priv)
{
    return svga_readw_common(addr, 1, priv);
}

uint32_t
svga_readl_common(uint32_t addr, uint8_t linear, void *priv)
{
    svga_t *svga = (svga_t *) priv;

    if (!svga->fast) {
        int      bus_cycles = cycles - svga_slow_charge(svga, video_timing_get(&svga->timing)->read_l, video_timing_get(&svga->timing)->read_b);
        uint32_t ret;

        if ((svga->adv_flags & FLAG_NM_WIDE_READ) && !linear && !svga->chain4 && !svga->fb_only)
            ret = svga_nm_read_planar(svga, addr, 4);
        else
            ret = svga_read_common(addr, linear, priv) | (svga_read_common(addr + 1, linear, priv) << 8) | (svga_read_common(addr + 2, linear, priv) << 16) | (svga_read_common(addr + 3, linear, priv) << 24);
        cycles              = bus_cycles;
        return ret;
    }

    cycles -= video_timing_get(&svga->timing)->read_l;

    if (!linear) {
        svga_xga_read_probe(addr, svga);
        svga_xga_read_probe(addr + 1, svga);
        svga_xga_read_probe(addr + 2, svga);
        svga_xga_read_probe(addr + 3, svga);
        addr = svga_decode_addr(svga, addr, 0);
        if (addr == 0xffffffff)
            return 0xffffffff;
    }

    addr &= svga->decode_mask;
    if (svga->translate_address) {
        uint8_t  val1  = 0xff;
        uint8_t  val2  = 0xff;
        uint8_t  val3  = 0xff;
        uint8_t  val4  = 0xff;
        uint32_t addr2 = svga->translate_address(addr, priv);
        if (addr2 < svga->vram_max)
            val1 = svga->vram[addr2 & svga->vram_mask];
        addr2 = svga->translate_address(addr + 1, priv);
        if (addr2 < svga->vram_max)
            val2 = svga->vram[addr2 & svga->vram_mask];
        addr2 = svga->translate_address(addr + 2, priv);
        if (addr2 < svga->vram_max)
            val3 = svga->vram[addr2 & svga->vram_mask];
        addr2 = svga->translate_address(addr + 3, priv);
        if (addr2 < svga->vram_max)
            val4 = svga->vram[addr2 & svga->vram_mask];
        return (val4 << 24) | (val3 << 16) | (val2 << 8) | val1;
    }
    if (addr >= svga->vram_max)
        return 0xffffffff;

    return *(uint32_t *) &svga->vram[addr & svga->vram_mask];
}

uint32_t
svga_readl(uint32_t addr, void *priv)
{
    return svga_readl_common(addr, 0, priv);
}

uint32_t
svga_readl_linear(uint32_t addr, void *priv)
{
    return svga_readl_common(addr, 1, priv);
}
