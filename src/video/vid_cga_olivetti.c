/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the Olivetti OGC 8-bit ISA (GO708) and
 *          M21/M24/M28 16-bit bus (GO317/318/380/709) video cards.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *          EngiNerd, <webmaster.crrc@yahoo.it>
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2019 Miran Grca.
 *          Copyright 2017-2019 Fred N. van Kempen.
 *          Copyright 2020      EngiNerd.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#include <wchar.h>
#include <86box/io.h>
#include <86box/video.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/timer.h>
#include <86box/mem.h>
#include <86box/pit.h>
#include <86box/rom.h>
#include <86box/device.h>
#include <86box/vid_cga.h>
extern const device_config_t cga_config[]; /* defined in vid_cga.c */
#include <86box/vid_ogc.h>
#include <86box/vid_cga_comp.h>
#include <86box/plat_unused.h>
#include "xtce_86box.h"

/*
 * Current bugs:
 * - Olivetti diagnostics fail with errors: 6845 crtc write / read error out 0000 in 00ff
 * - Dark blue (almost black) picture in composite mode
 */

#define CGA_RGB       0
#define CGA_COMPOSITE 1

#define COMPOSITE_OLD 0
#define COMPOSITE_NEW 1

/*
 * Display Enhancement Board (GO329, the AT&T PC 6300 DEB), from the AT&T PC 6300 PLUS
 * Hardware Reference Manual pp. 4-76..4-110 and AT&T's DEDRIVER.DEV. Three more 32K
 * bit planes at A0000-B7FFF; with the VDC's own plane at B8000 they address a 256 x
 * 4-bit look-up table. 3DDh selects what a write to 3DFh reaches.
 */
#define DEB_ADDR_MODE       0x01 /* 3DFh writes the mode control register */
#define DEB_ADDR_LUT        0x02 /* 3DFh writes the LUT or its address counter */

#define DEB_MODE_LUTOUT     0x01 /* LUT drives the monitor; clear = transparent */
#define DEB_MODE_COUNT_RUN  0x02 /* -LUTCOUNTLD: clear = a LUT-port write loads the counter */
#define DEB_MODE_LITTLE     0x08 /* LITTLEBIT: only the low 4 LUT address bits */
#define DEB_MODE_16COLOR    0x10 /* LUTSEL: 16-colour graphics; clear = overlay */
#define DEB_MODE_400LINE    0x20 /* OLIB: no line pairing */
#define DEB_MODE_ENHANID    0x40 /* EXPID bits report the DEB's display */
#define DEB_MODE_VIDEO      0x80 /* EVIDE: clear = LUT output forced to black */

static video_timings_t timing_ogc = { .type = VIDEO_ISA, .write_b = 8, .write_w = 16, .write_l = 32, .read_b = 8, .read_w = 16, .read_l = 32 };

static uint8_t mdaattr[256][2][2];

void
ogc_recalctimings(ogc_t *ogc)
{
    double _dispontime;
    double _dispofftime;
    double disptime;

    if (ogc->cga.cgamode & CGA_MODE_FLAG_HIGHRES) {
        disptime    = ogc->cga.crtc[CGA_CRTC_HTOTAL] + 1;
        _dispontime = ogc->cga.crtc[CGA_CRTC_HDISP];
    } else {
        disptime    = (ogc->cga.crtc[CGA_CRTC_HTOTAL] + 1) << 1;
        _dispontime = ogc->cga.crtc[CGA_CRTC_HDISP] << 1;
    }

    _dispofftime = disptime - _dispontime;
    _dispontime *= CGACONST / 2;
    _dispofftime *= CGACONST / 2;
    ogc->cga.dispontime  = (uint64_t) (int64_t) (_dispontime);
    ogc->cga.dispofftime = (uint64_t) (int64_t) (_dispofftime);
}

void
ogc_out(uint16_t addr, uint8_t val, void *priv)
{
    ogc_t *ogc = (ogc_t *) priv;

#if 0
    if (addr >= 0x3c0 && addr <= 0x3cf)
        addr = addr + 16;
#endif

    switch (addr) {
        case 0x3d4:
        case 0x3d5:
        case 0x3d8:
        case 0x3d9:
            cga_out(addr, val, &ogc->cga);
            break;

        case 0x3db:
        case 0x3de:
            if (addr == ogc->ctrl_addr) {
                /* set control register */
                ogc->ctrl_3de = val;
                /* select 1st or 2nd 16k vram block to be used */
                ogc->base = (val & 0x08) ? 0x4000 : 0;
            }
            break;

        /* bit 2 (the DEB's own 6845 at 3DBh/3DCh) is ignored; the driver programs
           it like the VDC's, and the scanout assumes that. */
        case 0x3dd:
            if (ogc->deb_vram)
                ogc->deb_addr = val & 0x07;
            break;

        case 0x3df:
            if (!ogc->deb_vram)
                break;
            if (ogc->deb_addr & DEB_ADDR_MODE)
                ogc->deb_mode = val;
            if (ogc->deb_addr & DEB_ADDR_LUT) {
                if (ogc->deb_mode & DEB_MODE_COUNT_RUN)
                    ogc->deb_lut[ogc->deb_lut_ptr++] = val & 0x0f;
                else
                    ogc->deb_lut_ptr = val;
            }
            break;

        default:
            break;
    }
}

uint8_t
ogc_in(uint16_t addr, void *priv)
{
    ogc_t *ogc = (ogc_t *) priv;

#if 0
    if (addr >= 0x3c0 && addr <= 0x3cf)
        addr = addr + 16;
#endif

    uint8_t ret = 0xff;

    switch (addr) {
        case 0x3d4:
        case 0x3d5:
        case 0x3da:
            /*
             * bits 6-7: 3 = no DEB expansion board installed, 0 = DEB
             *           (with ENHANID set, the DEB display's ID instead)
             * bits 4-5: 2 color, 3 mono
             * bit 3: high during 1st half of vertical retrace in character mode (CCA standard)
             * bit 2: lightpen switch (CGA standard)
             * bit 1: lightpen strobe (CGA standard)
             * bit 0: high during retrace (CGA standard)
             */
            ret = cga_in(addr, &ogc->cga);
            if (addr == 0x3da) {
                ret = (ret & 0x1f) | 0x20;
                if (ogc->mono_display)
                    ret = ret | 0x10;
                if (!ogc->deb_vram)
                    ret = ret | 0xc0;
                else if (ogc->deb_mode & DEB_MODE_ENHANID)
                    ret = ret | (ogc->mono_display ? 0xc0 : 0x80);
            }
            break;

        default:
            break;
    }

    return ret;
}

void
ogc_waitstates(UNUSED(void *priv))
{
    int ws_array[16] = { 3, 4, 5, 6, 7, 8, 4, 5, 6, 7, 8, 4, 5, 6, 7, 8 };
    int ws;

    ws = ws_array[cycles & 0xf];

    if (cpu_is_nec && !xtce_active())
        sub_cycles_vx0(ws);
    else
        sub_cycles(ws);
}

void
ogc_write(uint32_t addr, uint8_t val, void *priv)
{
    ogc_t *ogc = (ogc_t *) priv;
    int    offset;

    ogc->cga.vram[addr & 0x7FFF] = val;
    if (ogc->cga.snow_enabled) {
        /* recreate snow effect */
        offset                          = ((timer_get_remaining_u64(&ogc->cga.timer) / CGACONST) * 4) & 0xfc;
        ogc->cga.charbuffer[offset]     = ogc->cga.vram[addr & 0x7fff];
        ogc->cga.charbuffer[offset | 1] = ogc->cga.vram[addr & 0x7fff];
    }
    ogc_waitstates(&ogc->cga);
}

uint8_t
ogc_read(uint32_t addr, void *priv)
{

    ogc_t *ogc = (ogc_t *) priv;
    int    offset;

    ogc_waitstates(&ogc->cga);

    if (ogc->cga.snow_enabled) {
        /* recreate snow effect */
        offset                          = ((timer_get_remaining_u64(&ogc->cga.timer) / CGACONST) * 4) & 0xfc;
        ogc->cga.charbuffer[offset]     = ogc->cga.vram[addr & 0x7fff];
        ogc->cga.charbuffer[offset | 1] = ogc->cga.vram[addr & 0x7fff];
    }

    return (ogc->cga.vram[addr & 0x7FFF]);
}

/* Planes 0, 1, 2 at A0000, A8000, B0000; the VDC's B8000 plane is plane 3. */
static void
deb_write(uint32_t addr, uint8_t val, void *priv)
{
    ogc_t *ogc = (ogc_t *) priv;

    ogc->deb_vram[addr - 0xa0000] = val;
    ogc_waitstates(ogc);
}

static uint8_t
deb_read(uint32_t addr, void *priv)
{
    ogc_t *ogc = (ogc_t *) priv;

    ogc_waitstates(ogc);
    return ogc->deb_vram[addr - 0xa0000];
}

/*
 * Pass one drawn VDC line through the LUT (pp. 4-100..4-104). y counts raster lines
 * from the top: the 6845 line doubled by lineff, which is also how mode 40h banks its
 * 4 x 8K, so the DEB planes line up with the VDC plane in the 16-colour mode.
 */
static void
deb_line(ogc_t *ogc, int width)
{
    uint32_t     *p      = &ogc->cga.monitor->target_buffer->line[ogc->cga.displine][8];
    const int     n      = (ogc->cga.vc * (ogc->cga.crtc[CGA_CRTC_MAX_SCANLINE_ADDR] + 1)) + ogc->cga.scanline;
    const int     y      = (n << 1) | ogc->lineff;
    const int     blink1 = (ogc->cga.cgablink >> 3) & 1; /* period 16 frames */
    const int     blink2 = (ogc->cga.cgablink >> 4) & 1; /* twice that */
    const uint8_t mode   = ogc->deb_mode;
    uint32_t      base;

    if (mode & DEB_MODE_400LINE)
        base = ((y & 3) << 13) + ((y >> 2) * 80);
    else /* line pairing; PAGESEL picks the second 16K */
        base = (((y >> 1) & 1) << 13) + ((y >> 2) * 80) + ((ogc->ctrl_3de & 0x08) ? 0x4000 : 0);

    for (int x = 0; x < width; x++) {
        const uint32_t a   = (base + (x >> 3)) & 0x7fff;
        const int      bit = 7 - (x & 7);
        const uint8_t  vdc = (p[x] - 16) & 0x0f; /* IRGB */
        uint8_t        deb = ((ogc->deb_vram[a] >> bit) & 1) |
                             (((ogc->deb_vram[0x8000 + a] >> bit) & 1) << 1) |
                             (((ogc->deb_vram[0x10000 + a] >> bit) & 1) << 2);
        uint8_t        lut;

        if (mode & DEB_MODE_16COLOR) /* BLINK1 BLINK2 RA0 PAT1 B P2 P1 P0 */
            lut = (blink1 << 7) | (blink2 << 6) | ((y & 1) << 5) | ((x & 1) << 4) | ((vdc & 1) << 3) | deb;
        else /* overlay: BLINK1 H G R B P2 P1 P0 */
            lut = (blink1 << 7) | ((vdc & 8) << 3) | ((vdc & 2) << 4) | ((vdc & 4) << 2) | ((vdc & 1) << 3) | deb;
        if (mode & DEB_MODE_LITTLE)
            lut &= 0x0f;

        /* The LUT drives B, R, G, H (D0-D3): red and green are swapped against IRGB,
           which is why DEDRIVER.DEV writes green as 4 and red as 2. */
        deb = (mode & DEB_MODE_VIDEO) ? ogc->deb_lut[lut] : 0;
        p[x] = (deb & 0x09) | ((deb & 0x02) << 1) | ((deb & 0x04) >> 1) | 16;
    }
}

void
ogc_poll(void *priv)
{
    ogc_t   *ogc = (ogc_t *) priv;
    uint16_t cursoraddr  = (ogc->cga.crtc[CGA_CRTC_CURSOR_ADDR_LOW] | (ogc->cga.crtc[CGA_CRTC_CURSOR_ADDR_HIGH] << 8)) & 0x3fff;
    int      drawcursor;
    int      x;
    int      c;
    int      xs_temp;
    int      ys_temp;
    int      oldvc;
    uint8_t  chr;
    uint8_t  attr;
    uint16_t dat;
    uint16_t dat2;
    int      cols[4];
    int      scanline_old;
    int      blink     = 0;
    int      underline = 0;

    /* Bind the monitor macros to this card's own display. */


    // Composite color appears dark blue

    /* graphic mode and not mode 40h; under the DEB's LUT, 640x200 stays here, line-doubled */
    if ((ogc->cga.cgamode & CGA_MODE_FLAG_GRAPHICS) && !(ogc->ctrl_3de & 0x1) &&
        !(ogc->deb_vram && (ogc->deb_mode & DEB_MODE_LUTOUT) && (ogc->cga.cgamode & CGA_MODE_FLAG_HIGHRES_GRAPHICS))) {
        /* standard cga mode */
        cga_poll(&ogc->cga);
        return;
    } else {
        /* mode 40h or text mode */
        if (!ogc->cga.linepos) {
            timer_advance_u64(&ogc->cga.timer, ogc->cga.dispofftime);
            ogc->cga.cgastat |= 1;
            ogc->cga.linepos = 1;
            scanline_old            = ogc->cga.scanline;
            if ((ogc->cga.crtc[CGA_CRTC_INTERLACE] & 3) == 3)
                ogc->cga.scanline = ((ogc->cga.scanline << 1) + ogc->cga.oddeven) & 7;
            if (ogc->cga.cgadispon) {
                if (ogc->cga.displine < ogc->cga.firstline) {
                    ogc->cga.firstline = ogc->cga.displine;
                    video_wait_for_buffer_monitor(ogc->cga.monitor);
                }
                ogc->cga.lastline = ogc->cga.displine;
                /* 80-col */
                if (ogc->cga.cgamode & CGA_MODE_FLAG_HIGHRES) {
                    /* for each text column */
                    for (x = 0; x < ogc->cga.crtc[CGA_CRTC_HDISP]; x++) {
                        /* video output enabled */
                        if (ogc->cga.cgamode & CGA_MODE_FLAG_VIDEO_ENABLE) {
                            /* character */
                            chr = ogc->cga.charbuffer[x << 1];
                            /* text attributes */
                            attr = ogc->cga.charbuffer[(x << 1) + 1];
                        } else
                            chr = attr = 0;
                        /* check if cursor has to be drawn */
                        drawcursor = ((ogc->cga.memaddr == cursoraddr) && ogc->cga.cursorvisible && ogc->cga.cursoron);
                        /* check if character underline mode should be set */
                        underline = ((ogc->ctrl_3de & 0x40) && (attr & 0x1) && !(attr & 0x6));
                        if (underline) {
                            /* set forecolor to white */
                            attr = attr | 0x7;
                        }
                        blink = 0;
                        /* set foreground */
                        cols[1] = (attr & 15) + 16;
                        /* blink active */
                        if (ogc->cga.cgamode & CGA_MODE_FLAG_BLINK) {
                            cols[0] = ((attr >> 4) & 7) + 16;
                            /* attribute 7 active and not cursor */
                            if ((ogc->cga.cgablink & 8) && (attr & 0x80) && !ogc->cga.drawcursor) {
                                /* set blinking */
                                cols[1] = cols[0];
                                blink   = 1;
                            }
                        } else {
                            /* Set intensity bit */
                            cols[0] = (attr >> 4) + 16;
                            blink   = (attr & 0x80) * 8 + 7 + 16;
                        }
                        /* character underline active and 7th row of pixels in character height being drawn */
                        if (underline && (ogc->cga.scanline == 7)) {
                            /* for each pixel in character width */
                            for (c = 0; c < 8; c++)
                                ogc->cga.monitor->target_buffer->line[ogc->cga.displine][(x << 3) + c + 8] = mdaattr[attr][blink][1];
                        } else if (drawcursor) {
                            for (c = 0; c < 8; c++)
                                ogc->cga.monitor->target_buffer->line[ogc->cga.displine][(x << 3) + c + 8] = cols[(fontdatm[chr][((ogc->cga.scanline & 7) << 1) | ogc->lineff] & (1 << (c ^ 7))) ? 1 : 0] ^ 15;
                        } else {
                            for (c = 0; c < 8; c++)
                                ogc->cga.monitor->target_buffer->line[ogc->cga.displine][(x << 3) + c + 8] = cols[(fontdatm[chr][((ogc->cga.scanline & 7) << 1) | ogc->lineff] & (1 << (c ^ 7))) ? 1 : 0];
                        }

                        ogc->cga.memaddr++;
                    }
                }
                /* 40-col */
                else if (!(ogc->cga.cgamode & CGA_MODE_FLAG_GRAPHICS)) {
                    for (x = 0; x < ogc->cga.crtc[CGA_CRTC_HDISP]; x++) {
                        if (ogc->cga.cgamode & CGA_MODE_FLAG_VIDEO_ENABLE) {
                            chr  = ogc->cga.vram[((ogc->cga.memaddr << 1) & 0x3fff) + ogc->base];
                            attr = ogc->cga.vram[(((ogc->cga.memaddr << 1) + 1) & 0x3fff) + ogc->base];
                        } else {
                            chr = attr = 0;
                        }
                        drawcursor = ((ogc->cga.memaddr == cursoraddr) && ogc->cga.cursorvisible && ogc->cga.cursoron);
                        /* check if character underline mode should be set */
                        underline = ((ogc->ctrl_3de & 0x40) && (attr & 0x1) && !(attr & 0x6));
                        if (underline) {
                            /* set forecolor to white */
                            attr = attr | 0x7;
                        }
                        blink = 0;
                        /* set foreground */
                        cols[1] = (attr & 15) + 16;
                        /* blink active */
                        if (ogc->cga.cgamode & CGA_MODE_FLAG_BLINK) {
                            cols[0] = ((attr >> 4) & 7) + 16;
                            if ((ogc->cga.cgablink & 8) && (attr & 0x80) && !ogc->cga.drawcursor) {
                                /* set blinking */
                                cols[1] = cols[0];
                                blink   = 1;
                            }
                        } else {
                            /* Set intensity bit */
                            cols[0] = (attr >> 4) + 16;
                            blink   = (attr & 0x80) * 8 + 7 + 16;
                        }

                        /* character underline active and 7th row of pixels in character height being drawn */
                        if (underline && (ogc->cga.scanline == 7)) {
                            /* for each pixel in character width */
                            for (c = 0; c < 8; c++)
                                ogc->cga.monitor->target_buffer->line[ogc->cga.displine][(x << 4) + (c << 1) + 8] = ogc->cga.monitor->target_buffer->line[ogc->cga.displine][(x << 4) + (c << 1) + 1 + 8] = mdaattr[attr][blink][1];
                        } else if (drawcursor) {
                            for (c = 0; c < 8; c++)
                                ogc->cga.monitor->target_buffer->line[ogc->cga.displine][(x << 4) + (c << 1) + 8] = ogc->cga.monitor->target_buffer->line[ogc->cga.displine][(x << 4) + (c << 1) + 1 + 8] = cols[(fontdatm[chr][((ogc->cga.scanline & 7) << 1) | ogc->lineff] & (1 << (c ^ 7))) ? 1 : 0] ^ 15;
                        } else {
                            for (c = 0; c < 8; c++)
                                ogc->cga.monitor->target_buffer->line[ogc->cga.displine][(x << 4) + (c << 1) + 8] = ogc->cga.monitor->target_buffer->line[ogc->cga.displine][(x << 4) + (c << 1) + 1 + 8] = cols[(fontdatm[chr][((ogc->cga.scanline & 7) << 1) | ogc->lineff] & (1 << (c ^ 7))) ? 1 : 0];
                        }

                        ogc->cga.memaddr++;
                    }
                } else {
                    /* 640x400 mode */
                    if (ogc->ctrl_3de & 1) {
                        dat2    = ((ogc->cga.scanline & 1) * 0x4000) | (ogc->lineff * 0x2000);
                        cols[0] = 0;
                        cols[1] = 15 + 16;
                    } else {
                        /* PAGESEL moves both the VDC and the DEB to the second 16K */
                        dat2    = ((ogc->cga.scanline & 1) * 0x2000) + ogc->base;
                        cols[0] = 0;
                        cols[1] = (ogc->cga.cgacol & 15) + 16;
                    }

                    for (x = 0; x < ogc->cga.crtc[CGA_CRTC_HDISP]; x++) {
                        /* video out */
                        if (ogc->cga.cgamode & CGA_MODE_FLAG_VIDEO_ENABLE) {
                            dat = (ogc->cga.vram[((ogc->cga.memaddr << 1) & 0x1fff) + dat2] << 8) | ogc->cga.vram[((ogc->cga.memaddr << 1) & 0x1fff) + dat2 + 1];
                        } else {
                            dat = 0;
                        }
                        ogc->cga.memaddr++;

                        for (c = 0; c < 16; c++) {
                            ogc->cga.monitor->target_buffer->line[ogc->cga.displine][(x << 4) + c + 8] = cols[dat >> 15];
                            dat <<= 1;
                        }
                    }
                }

                if (ogc->deb_vram && (ogc->deb_mode & DEB_MODE_LUTOUT))
                    deb_line(ogc, ogc->cga.crtc[CGA_CRTC_HDISP] << ((ogc->cga.cgamode & CGA_MODE_FLAG_HIGHRES) ? 3 : 4));
            } else {
                /* ogc specific */
                cols[0] = ((ogc->cga.cgamode & 0x12) == 0x12) ? 0 : (ogc->cga.cgacol & 15) + 16;
                /* the DEB blanks outside the 6845's display enable */
                if (ogc->deb_vram && (ogc->deb_mode & DEB_MODE_LUTOUT))
                    cols[0] = 16;
                if (ogc->cga.cgamode & CGA_MODE_FLAG_HIGHRES)
                    hline(ogc->cga.monitor->target_buffer, 0, ogc->cga.displine, ((ogc->cga.crtc[CGA_CRTC_HDISP] << 3) + 16) << 2, cols[0]);
                else
                    hline(ogc->cga.monitor->target_buffer, 0, ogc->cga.displine, ((ogc->cga.crtc[CGA_CRTC_HDISP] << 4) + 16) << 2, cols[0]);
            }

            /* 80 columns */
            if (ogc->cga.cgamode & CGA_MODE_FLAG_HIGHRES)
                x = (ogc->cga.crtc[CGA_CRTC_HDISP] << 3) + 16;
            else
                x = (ogc->cga.crtc[CGA_CRTC_HDISP] << 4) + 16;

            video_process_8_monitor(x, ogc->cga.displine, ogc->cga.monitor);
            video_lightpen_check_trigger_strobe(8, ogc->cga.displine * (ogc->cga.double_type ? 2 : 1), 0, ogc->cga.firstline + 8, 16. * (1. / (CGACONST / (cpuclock * (double) (1ULL << 32)))), ogc->cga.monitor);

            ogc->cga.scanline = scanline_old;
            if (ogc->cga.vc == ogc->cga.crtc[CGA_CRTC_VSYNC] && !ogc->cga.scanline)
                ogc->cga.cgastat |= 8;
            ogc->cga.displine++;
            if (ogc->cga.displine >= 720)
                ogc->cga.displine = 0;
        } else {
            timer_advance_u64(&ogc->cga.timer, ogc->cga.dispontime);
            video_lightpen_hsync(ogc->cga.monitor);
            if (ogc->cga.cgadispon)
                ogc->cga.cgastat &= ~1;
            ogc->cga.linepos = 0;
            /* ogc specific */
            ogc->lineff ^= 1;
            if (ogc->lineff) {
                ogc->cga.memaddr = ogc->cga.memaddr_backup;
            } else {
                if (ogc->cga.vsynctime) {
                    ogc->cga.vsynctime--;
                    if (!ogc->cga.vsynctime)
                        ogc->cga.cgastat &= ~8;
                }
                if (ogc->cga.scanline == (ogc->cga.crtc[CGA_CRTC_CURSOR_END] & 31) || ((ogc->cga.crtc[CGA_CRTC_INTERLACE] & 3) == 3 && ogc->cga.scanline == ((ogc->cga.crtc[CGA_CRTC_CURSOR_END] & 31) >> 1))) {
                    ogc->cga.cursorvisible  = 0;
                }
                if ((ogc->cga.crtc[CGA_CRTC_INTERLACE] & 3) == 3 && ogc->cga.scanline == (ogc->cga.crtc[CGA_CRTC_MAX_SCANLINE_ADDR] >> 1))
                    ogc->cga.memaddr_backup = ogc->cga.memaddr;
                if (ogc->cga.vadj) {
                    ogc->cga.scanline++;
                    ogc->cga.scanline &= 31;
                    ogc->cga.memaddr = ogc->cga.memaddr_backup;
                    ogc->cga.vadj--;
                    if (!ogc->cga.vadj) {
                        ogc->cga.cgadispon = 1;
                        ogc->cga.memaddr = ogc->cga.memaddr_backup = (ogc->cga.crtc[CGA_CRTC_START_ADDR_LOW] | (ogc->cga.crtc[CGA_CRTC_START_ADDR_HIGH] << 8)) & 0x3fff;
                        ogc->cga.scanline                   = 0;
                    }
                    // may cause problems with composite 
                } else if (ogc->cga.scanline == ogc->cga.crtc[CGA_CRTC_MAX_SCANLINE_ADDR] || ((ogc->cga.crtc[CGA_CRTC_INTERLACE] & 3) == 3 && ogc->cga.scanline == (ogc->cga.crtc[CGA_CRTC_MAX_SCANLINE_ADDR] >> 1))) {
                    ogc->cga.memaddr_backup = ogc->cga.memaddr;
                    ogc->cga.scanline     = 0;
                    oldvc           = ogc->cga.vc;
                    ogc->cga.vc++;
                    ogc->cga.vc &= 127;

                    if (ogc->cga.vc == ogc->cga.crtc[CGA_CRTC_VDISP])
                        ogc->cga.cgadispon = 0;

                    if (oldvc == ogc->cga.crtc[CGA_CRTC_VTOTAL]) {
                        ogc->cga.vc   = 0;
                        ogc->cga.vadj = ogc->cga.crtc[CGA_CRTC_VTOTAL_ADJUST];
                        if (!ogc->cga.vadj) {
                            ogc->cga.cgadispon = 1;
                            ogc->cga.memaddr = ogc->cga.memaddr_backup = (ogc->cga.crtc[CGA_CRTC_START_ADDR_LOW] | (ogc->cga.crtc[CGA_CRTC_START_ADDR_HIGH] << 8)) & 0x3fff;
                        }
                        switch (ogc->cga.crtc[CGA_CRTC_CURSOR_START] & 0x60) {
                            case 0x20:
                                ogc->cga.cursoron = 0;
                                break;
                            case 0x60:
                                ogc->cga.cursoron = ogc->cga.cgablink & 0x10;
                                break;
                            default:
                                ogc->cga.cursoron = ogc->cga.cgablink & 0x08;
                                break;
                        }
                    }
                    if (ogc->cga.vc == ogc->cga.crtc[CGA_CRTC_VSYNC]) {
                        ogc->cga.cgadispon = 0;
                        ogc->cga.displine  = 0;
                        video_lightpen_vsync(ogc->cga.monitor);
                        /* ogc specific */
                        ogc->cga.vsynctime = (ogc->cga.crtc[CGA_CRTC_HSYNC_WIDTH] >> 4) + 1;
                        if (ogc->cga.crtc[CGA_CRTC_VSYNC]) {
                            if (ogc->cga.cgamode & CGA_MODE_FLAG_HIGHRES)
                                x = (ogc->cga.crtc[CGA_CRTC_HDISP] << 3) + 16;
                            else
                                x = (ogc->cga.crtc[CGA_CRTC_HDISP] << 4) + 16;
                            ogc->cga.lastline++;

                            xs_temp = x;
                            ys_temp = (ogc->cga.lastline - ogc->cga.firstline);

                            if ((xs_temp > 0) && (ys_temp > 0)) {
                                if (ogc->cga.monitor->mon_xsize < 64)
                                    xs_temp = 656;
                                /* ogc specific */
                                if (ogc->cga.monitor->mon_ysize < 32)
                                    ys_temp = 200;
                                if (!enable_overscan)
                                    xs_temp -= 16;

                                if ((ogc->cga.cgamode & CGA_MODE_FLAG_VIDEO_ENABLE) && ((xs_temp != ogc->cga.monitor->mon_xsize) || (ys_temp != ogc->cga.monitor->mon_ysize) || video_force_resize_get_monitor(ogc->cga.monitor))) {
                                    ogc->cga.monitor->mon_xsize = xs_temp;
                                    ogc->cga.monitor->mon_ysize = ys_temp;
                                    set_screen_size_monitor(ogc->cga.monitor->mon_xsize, ogc->cga.monitor->mon_ysize + (enable_overscan ? 16 : 0), ogc->cga.monitor);

                                    if (video_force_resize_get_monitor(ogc->cga.monitor))
                                        video_force_resize_set_monitor(0, ogc->cga.monitor);
                                }
                                /* ogc specific */
                                if (enable_overscan) {
                                    video_blit_memtoscreen_monitor(0, (ogc->cga.firstline - 8),
                                                           ogc->cga.monitor->mon_xsize, (ogc->cga.lastline - ogc->cga.firstline) + 16, ogc->cga.monitor);
                                } else {
                                    video_blit_memtoscreen_monitor(8, ogc->cga.firstline,
                                                           ogc->cga.monitor->mon_xsize, (ogc->cga.lastline - ogc->cga.firstline), ogc->cga.monitor);
                                }
                            }
                            frames++;

                            ogc->cga.monitor->mon_res_x = ogc->cga.monitor->mon_xsize;
                            ogc->cga.monitor->mon_res_y = ogc->cga.monitor->mon_ysize;
                            /* 80-col */
                            if (ogc->cga.cgamode & CGA_MODE_FLAG_HIGHRES) {
                                ogc->cga.monitor->mon_res_x /= 8;
                                ogc->cga.monitor->mon_res_y /= (ogc->cga.crtc[CGA_CRTC_MAX_SCANLINE_ADDR] + 1) * 2;
                                ogc->cga.monitor->mon_bpp = 0;
                                /* 40-col */
                            } else if (!(ogc->cga.cgamode & CGA_MODE_FLAG_GRAPHICS)) {
                                ogc->cga.monitor->mon_res_x /= 16;
                                ogc->cga.monitor->mon_res_y /= (ogc->cga.crtc[CGA_CRTC_MAX_SCANLINE_ADDR] + 1) * 2;
                                ogc->cga.monitor->mon_bpp = 0;
                            } else if (!(ogc->ctrl_3de & 1)) {
                                ogc->cga.monitor->mon_res_y /= 2;
                                ogc->cga.monitor->mon_bpp = 1;
                            }
                        }
                        ogc->cga.firstline = 1000;
                        ogc->cga.lastline  = 0;
                        ogc->cga.cgablink++;
                        ogc->cga.oddeven ^= 1;
                    }
                } else {
                    ogc->cga.scanline++;
                    ogc->cga.scanline &= 31;
                    ogc->cga.memaddr = ogc->cga.memaddr_backup;
                }

                if (ogc->cga.cgadispon)
                    ogc->cga.cgastat &= ~1;

                if (ogc->cga.scanline == (ogc->cga.crtc[CGA_CRTC_CURSOR_START] & 31) || ((ogc->cga.crtc[CGA_CRTC_INTERLACE] & 3) == 3 && ogc->cga.scanline == ((ogc->cga.crtc[CGA_CRTC_CURSOR_START] & 31) >> 1)))
                    ogc->cga.cursorvisible = 1;
            }
            /* 80-columns */
            if (ogc->cga.cgadispon && (ogc->cga.cgamode & CGA_MODE_FLAG_HIGHRES)) {
                for (x = 0; x < (ogc->cga.crtc[CGA_CRTC_HDISP] << 1); x++)
                    ogc->cga.charbuffer[x] = ogc->cga.vram[(((ogc->cga.memaddr << 1) + x) & 0x3fff) + ogc->base];
            }
        }
    }

}

void
ogc_close(void *priv)
{
    ogc_t *ogc = (ogc_t *) priv;

    free(ogc->deb_vram);
    free(ogc->cga.vram);
    free(ogc);
}

void
ogc_speed_changed(void *priv)
{
    ogc_t *ogc = (ogc_t *) priv;

    ogc_recalctimings(ogc);
}

void
ogc_mdaattr_rebuild(void)
{
    for (uint16_t c = 0; c < 256; c++) {
        mdaattr[c][0][0] = mdaattr[c][1][0] = mdaattr[c][1][1] = 16;
        if (c & 8)
            mdaattr[c][0][1] = 15 + 16;
        else
            mdaattr[c][0][1] = 7 + 16;
    }

    mdaattr[0x70][0][1] = 16;
    mdaattr[0x70][0][0] = mdaattr[0x70][1][0] = mdaattr[0x70][1][1] = 16 + 15;
    mdaattr[0xF0][0][1]                                             = 16;
    mdaattr[0xF0][0][0] = mdaattr[0xF0][1][0] = mdaattr[0xF0][1][1] = 16 + 15;
    mdaattr[0x78][0][1]                                             = 16 + 7;
    mdaattr[0x78][0][0] = mdaattr[0x78][1][0] = mdaattr[0x78][1][1] = 16 + 15;
    mdaattr[0xF8][0][1]                                             = 16 + 7;
    mdaattr[0xF8][0][0] = mdaattr[0xF8][1][0] = mdaattr[0xF8][1][1] = 16 + 15;
    mdaattr[0x00][0][1] = mdaattr[0x00][1][1] = 16;
    mdaattr[0x08][0][1] = mdaattr[0x08][1][1] = 16;
    mdaattr[0x80][0][1] = mdaattr[0x80][1][1] = 16;
    mdaattr[0x88][0][1] = mdaattr[0x88][1][1] = 16;
}

/*
 * Missing features
 * - Composite video mode not working
 */
void *
ogc_init(UNUSED(const device_t *info))
{
#if 0
    int display_type;
#endif
    ogc_t *ogc = (ogc_t *) calloc(1, sizeof(ogc_t));
    ogc->cga.monitor = video_monitor_pending;

    video_inform_card(NULL, &timing_ogc, VIDEO_FLAG_TYPE_CGA, ogc->cga.monitor);


    video_load_font("roms/video/ogc/ogc graphics board go380 258 pqbq.bin", FONT_FORMAT_PC200, LOAD_FONT_NO_OFFSET);

    /* FIXME: composite is not working yet */
#if 0
    display_type = device_get_config_int("display_type");
#endif
    ogc->cga.composite    = 0; // (display_type != CGA_RGB);
    ogc->cga.revision     = device_get_config_int("composite_type");
    ogc->cga.snow_enabled = device_get_config_int("snow_enabled");

    ogc->cga.vram = calloc(1, 0x8000);

    cga_comp_init(ogc->cga.revision);
    timer_add(&ogc->cga.timer, ogc_poll, ogc, 1);
    mem_mapping_add(&ogc->cga.mapping, 0xb8000, 0x08000,
                    ogc_read, NULL, NULL,
                    ogc_write, NULL, NULL, NULL, 0, ogc);
    io_sethandler(0x03d0, 16, ogc_in, NULL, NULL, ogc_out, NULL, NULL, ogc);

    /* Powers up transparent (mode 0), so it shows the VDC until a driver enables it. */
    if (device_get_config_int("deb")) {
        ogc->deb_vram = calloc(1, 0x18000);
        mem_mapping_add(&ogc->deb_mapping, 0xa0000, 0x18000,
                        deb_read, NULL, NULL,
                        deb_write, NULL, NULL, NULL, 0, ogc);
    }

    ogc->cga.monitor->mon_overscan_x = ogc->cga.monitor->mon_overscan_y = 16;
    ogc->cga.rgb_type       = device_get_config_int("rgb_type");
    *ogc->cga.monitor->mon_cga_palette             = (ogc->cga.rgb_type << 1);
    cgapal_rebuild_monitor(ogc->cga.monitor);
    ogc_mdaattr_rebuild();

    /* color display */
    if (device_get_config_int("rgb_type") == 0 || device_get_config_int("rgb_type") == 4)
        ogc->mono_display = 0;
    else
        ogc->mono_display = 1;

    ogc->ctrl_addr = 0x3de;

    return ogc;
}

const device_config_t ogc_m24_config[] = {
  // clang-format off
    {
        /* Olivetti / ATT compatible displays */
        .name           = "rgb_type",
        .description    = "RGB type",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = CGA_RGB,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Color",            .value = 0 },
            { .description = "Green Monochrome", .value = 1 },
            { .description = "Amber Monochrome", .value = 2 },
            { .description = "Gray Monochrome",  .value = 3 },
            { .description = ""                             }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "deb",
        .description    = "Display Enhancement Board (GO329)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "snow_enabled",
        .description    = "Snow emulation",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

const device_t ogc_m24_device = {
    .name          = "Olivetti M21/M24/M28 (GO317/318/380/709)",
    .internal_name = "ogc_m24",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = ogc_init,
    .close         = ogc_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = ogc_speed_changed,
    .force_redraw  = NULL,
    .config        = ogc_m24_config
};

const device_t ogc_device = {
    .name          = "Olivetti OGC (GO708)",
    .internal_name = "ogc",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = ogc_init,
    .close         = ogc_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = ogc_speed_changed,
    .force_redraw  = NULL,
    .config        = cga_config
};
