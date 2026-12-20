/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the EGA and Chips & Technologies SuperEGA
 *          graphics cards.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Jasmine Iwanek, <jriwanek@gmail.com>
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2019 Miran Grca.
 *          Copyright 2026      Jasmine Iwanek.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/io.h>
#include <86box/timer.h>
#include <86box/pic.h>
#include <86box/pit.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/video.h>
#include <86box/mouse.h>
#include <86box/vid_ati_eeprom.h>
#include <86box/vid_ega.h>
#include <86box/plat_unused.h>

#define EGA_VDBL(e) ((e)->vres && !disable_doubling)

/* Light pen state, set by the "EGA lightpen" mouse device. */
bool   ega_lightpen_enabled = false;
float ega_luma_threshold   = 0.125f;

/* Average luminance of the 5x5 area around (x, y) in the rendered frame. */
static float
ega_sample_luma(bitmap_t *buf, int x, int y)
{
    float total = 0.0f;

    for (int ky = -2; ky <= 2; ky++) {
        for (int kx = -2; kx <= 2; kx++) {
            uint32_t px = buf->line[((uint32_t) (y + ky)) & 2047][((uint32_t) (x + kx)) & 2047];
            float    r  = ((px >> 16) & 0xff) / 255.0f;
            float    g  = ((px >> 8) & 0xff) / 255.0f;
            float    b  = (px & 0xff) / 255.0f;

            total += (r * 0.3f) + (g * 0.4f) + (b * 0.7f);
        }
    }

    return total / 25.0f;
}

/* Pen position in render buffer coordinates, using the same window geometry
   that ega_doblit() hands to video_blit_memtoscreen_monitor(). */
static int
ega_lightpen_pos(ega_t *ega, int *bx, int *by)
{
    double abs_x = 0.0;
    double abs_y = 0.0;
    int    unscaled_overscan_y;
    int    y_add;
    int    x_add;
    int    y_start;
    int    x_start;

    if (!ega_lightpen_enabled || !mouse_tablet_in_proximity || (mouse_get_input_monitor() != ega->monitor))
        return 0;

    mouse_get_abs_coords(&abs_x, &abs_y);

    unscaled_overscan_y = EGA_VDBL(ega) ? ega->monitor->mon_overscan_y >> 1 : ega->monitor->mon_overscan_y;
    y_add               = enable_overscan ? unscaled_overscan_y : 0;
    x_add               = enable_overscan ? ega->monitor->mon_overscan_x : 0;
    y_start             = enable_overscan ? 0 : (unscaled_overscan_y >> 1);
    x_start             = enable_overscan ? 0 : (ega->monitor->mon_overscan_x >> 1);
    if (EGA_VDBL(ega)) {
        y_add <<= 1;
        y_start <<= 1;
    }

    *bx = x_start + (int) (abs_x * (ega->monitor->mon_xsize + x_add - 1));
    *by = y_start + (int) (abs_y * (ega->monitor->mon_ysize + y_add - 1));

    return 1;
}

void ega_doblit(int wx, int wy, ega_t *ega);

#define BIOS_IBM_PATH    "roms/video/ega/ibm_6277356_ega_card_u44_27128.bin"
#define BIOS_CPQ_PATH    "roms/video/ega/108281-001.bin"
#define BIOS_SEGA_PATH   "roms/video/ega/lega.vbi"
#define BIOS_ATIEGA800P_PATH "roms/video/ega/ATI EGA Wonder 800+ N1.00.BIN"
#define BIOS_ISKRA_PATH  "roms/video/ega/143-02.bin", "roms/video/ega/143-03.bin"
#define BIOS_TSENG_PATH  "roms/video/ega/EGA ET2000.BIN"

static video_timings_t timing_ega = { .type = VIDEO_ISA, .write_b = 8, .write_w = 16, .write_l = 32, .read_b = 8, .read_w = 16, .read_l = 32 };
static uint8_t         ega_rotate[8][256];
static int             active             = 0;
uint32_t               pallook16[256];
uint32_t               pallook64[256];
static int             ega_type           = EGA_TYPE_IBM;

/* 3C2 controls default mode on EGA. On VGA, it determines monitor type (mono or colour):
    7=CGA mode (200 lines), 9=EGA mode (350 lines), 8=EGA mode (200 lines). */
int egaswitchread;
int egaswitches     = 9;
int update_overscan = 0;

uint8_t ega_in(uint16_t addr, void *priv);

static int
ega_secondary_switches(int primary_type, int monitor_type)
{
    const int selected = monitor_type & 0x0f;

    if (primary_type == VIDEO_FLAG_TYPE_MDA) {
        /* Monochrome primary, EGA secondary: 40-column, 80-column,
           enhanced emulation, and enhanced high-resolution respectively. */
        switch (selected) {
            case 6:
            case 7:
            case 8:
            case 9:
                return selected - 6;
            default:
                pclog("EGA: monochrome primary requires a color EGA monitor; using enhanced color\n");
                return 3;
        }
    }

    if (primary_type == VIDEO_FLAG_TYPE_CGA) {
        /* The system's CGA switch setting selects 80-column mode. */
        if (selected != 0x0b)
            pclog("EGA: color primary requires a monochrome EGA monitor; using white monochrome\n");
        return 5;
    }

    return selected;
}

void
ega_out(uint16_t addr, uint8_t val, void *priv)
{
    ega_t  *ega = (ega_t *) priv;
    uint8_t o;
    uint8_t old;
    int     type     = ega_type;
    int     atype    = ega->actual_type;
    uint8_t gdcmask  = (ega_type == EGA_SUPEREGA) ? 0xff : 0x0f;
    uint8_t crtcmask = (atype == EGA_SUPEREGA) ? 0xff : 0x1f;

    if (atype == EGA_IBM && ega->monitor != video_primary_monitor &&
        !(ega->miscout & 1) && ((addr & 0xfff0) == 0x3d0))
        return;

    if (((((addr & 0xfff0) == 0x3d0) || ((addr & 0xfff0) == 0x2d0)) || (((addr & 0xfff0) == 0x3b0) || ((addr & 0xfff0) == 0x2b0))) && !(ega->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x1ce:
            ega->index = val;
            break;
        case 0x1cf:
            ega->regs[ega->index] = val;
            switch (ega->index) {
                case 0xb0:
                    ega_recalctimings(ega);
                    break;
                case 0xb3:
                    ati_eeprom_write((ati_eeprom_t *) ega->eeprom, val & 8, val & 2, val & 1);
                    break;

                default:
                    break;
            }
            break;

        case 0x2db:
        case 0x3db: /* Clear light pen latch */
            ega->status &= ~2;
            break;
        case 0x2dc:
        case 0x3dc: /* Preset light pen latch */
            if (!(ega->status & 2)) {
                ega->status |= 2;
                ega->light_pen = (ega->memaddr >> 2) & 0xffff;
            }
            break;

        case 0x2c0:
        case 0x3c0:
        case 0x2c1:
        case 0x3c1:
            if (atype == EGA_SUPEREGA)
                val &= 0x7f; /* Bit 7 indicates the flipflop status (read only) */
            if (!ega->attrff) {
                ega->attraddr = val & 31;
                if ((val & 0x20) != ega->attr_palette_enable) {
                    ega->fullchange          = 3;
                    ega->attr_palette_enable = val & 0x20;
                    ega_recalctimings(ega);
                }
            } else {
                if ((ega->attraddr == 0x13) && (ega->attrregs[0x13] != val))
                    ega->fullchange = ega->monitor->mon_changeframecount;
                uint8_t aidx        = ega->attraddr & 31;
                o                   = ega->attrregs[aidx];
                ega->attrregs[aidx] = val;
                if (ega->attraddr < 16)
                    ega->fullchange = ega->monitor->mon_changeframecount;
                int is_attr14 = ega->chipset && (ega->attraddr == 0x14);
                if ((ega->attraddr == 0x10) || is_attr14 || (ega->attraddr < 0x10)) {
                    for (uint8_t c = 0; c < 16; c++) {
                        if (ega->chipset) {
                            if (ega->attrregs[0x10] & 0x80)
                                ega->egapal[c] = (ega->attrregs[c] & 0xf) | ((ega->attrregs[0x14] & 0xf) << 4);
                            else
                                ega->egapal[c] = (ega->attrregs[c] & 0x3f) | ((ega->attrregs[0x14] & 0xc) << 4);
                        } else
                            ega->egapal[c] = ega->attrregs[c] & 0x3f;
                    }
                    ega->fullchange = ega->monitor->mon_changeframecount;
                }
                /* Recalculate timings on change of attribute register 0x11
                   (overscan border color) too. */
                if (ega->attraddr == 0x10) {
                    if (o != val)
                        ega_recalctimings(ega);
                } else if (ega->attraddr == 0x11) {
                    ega->overscan_color = ega->vres ? pallook16[val & 0x0f] : pallook64[val & 0x3f];
                    if (o != val)
                        ega_recalctimings(ega);
                } else if (ega->attraddr == 0x12)
                    ega->plane_mask = val & 0xf;
            }
            ega->attrff ^= 1;
            break;
        case 0x2c2:
        case 0x3c2:
            o                   = ega->miscout;
            egaswitchread       = (val & 0xc) >> 2;
            ega->vres           = !(val & 0x80);
            ega->pallook        = ega->vres ? pallook16 : pallook64;
            ega->vidclock       = val & 4;
            ega->miscout        = val;
            ega->overscan_color = ega->vres ? pallook16[ega->attrregs[0x11] & 0x0f] :
                                              pallook64[ega->attrregs[0x11] & 0x3f];

            uint16_t base_addr = 0x03a0;
#ifdef EGA_ALT_ADDR_SUPPORT
            if (ega->alt_addr == 1)
                base_addr = 0x02a0;
#endif
            if (ega->priv_parent == NULL) {
                io_removehandler(base_addr, 0x0020, ega_in, NULL, NULL, ega_out, NULL, NULL, ega);
                if (!(val & 1))
                    io_sethandler(base_addr, 0x0020, ega_in, NULL, NULL, ega_out, NULL, NULL, ega);
            }
            ega_recalctimings(ega);
            if ((type == EGA_TYPE_COMPAQ) && !(val & 0x02))
                mem_mapping_disable(&ega->mapping);
            else switch (ega->gdcreg[6] & 0xc) {
                case 0x0: /*128k at A0000*/
                    mem_mapping_set_addr(&ega->mapping, 0xa0000, 0x20000);
                    break;
                case 0x4: /*64k at A0000*/
                    mem_mapping_set_addr(&ega->mapping, 0xa0000, 0x10000);
                    break;
                case 0x8: /*32k at B0000*/
                    mem_mapping_set_addr(&ega->mapping, 0xb0000, 0x08000);
                    break;
                case 0xC: /*32k at B8000*/
                    mem_mapping_set_addr(&ega->mapping, 0xb8000, 0x08000);
                    break;

                default:
                    break;
            }
            break;
        case 0x2c4:
        case 0x3c4:
            ega->seqaddr = val;
            break;
        case 0x2c5:
        case 0x3c5:
            o                                = ega->seqregs[ega->seqaddr & 0xf];
            ega->seqregs[ega->seqaddr & 0xf] = val;
            if (o != val && (ega->seqaddr & 0xf) == 1)
                ega_recalctimings(ega);
            switch (ega->seqaddr & 0xf) {
                case 1:
                    if (ega->scrblank && !(val & 0x20))
                        ega->fullchange = 3;
                    ega->scrblank = (ega->scrblank & ~0x20) | (val & 0x20);
                    break;
                case 2:
                    ega->writemask = val & 0xf;
                    break;
                case 3:
                    ega->charsetb = (((val >> 2) & 3) * 0x10000) + 2;
                    ega->charseta = ((val & 3) * 0x10000) + 2;
                    break;
                case 4:
                    ega->chain2_write = !(val & 4);
                    break;

                default:
                    break;
            }
            break;
        case 0x2c6:
        case 0x3c6:
            if (type == EGA_TYPE_COMPAQ)
                ega->ctl_mode = val;
            break;
        case 0x2ce:
        case 0x3ce:
            ega->gdcaddr = val;
            break;
        case 0x2cf:
        case 0x3cf: {
            uint8_t reg = ega->gdcaddr & gdcmask;
            ega->gdcreg[reg] = val;
            switch (reg) {
                case 2:
                    ega->colourcompare = val;
                    break;
                case 4:
                    ega->readplane = val & 3;
                    break;
                case 5:
                    ega->writemode   = val & 3;
                    ega->readmode    = val & 8;
                    ega->chain2_read = val & 0x10;
                    break;
                case 6:
                    if ((type == EGA_TYPE_COMPAQ) && !(ega->miscout & 0x02))
                        mem_mapping_disable(&ega->mapping);
                    else switch (val & 0xc) {
                        case 0x0: /*128k at A0000*/
                            mem_mapping_set_addr(&ega->mapping, 0xa0000, 0x20000);
                            break;
                        case 0x4: /*64k at A0000*/
                            mem_mapping_set_addr(&ega->mapping, 0xa0000, 0x10000);
                            break;
                        case 0x8: /*32k at B0000*/
                            mem_mapping_set_addr(&ega->mapping, 0xb0000, 0x08000);
                            break;
                        case 0xC: /*32k at B8000*/
                            mem_mapping_set_addr(&ega->mapping, 0xb8000, 0x08000);
                            break;

                        default:
                            break;
                    }
                    break;
                case 7:
                    ega->colournocare = val;
                    break;

                case 0xf8:
                    ega->la = val;
                    break;
                case 0xf9:
                    ega->lb = val;
                    break;
                case 0xfa:
                    ega->lc = val;
                    break;
                case 0xfb:
                    ega->ld = val;
                    break;

                default:
                    break;
            }
            break;
        }
        case 0x2d0:
        case 0x3d0:
        case 0x2d4:
        case 0x3d4:
            ega->crtcreg = ega->chipset ? (val & 0x3f) : val;
            return;
        case 0x2d1:
        case 0x3d1:
        case 0x2d5:
        case 0x3d5: {
            int idx = ega->crtcreg;

            if (ega->chipset) {
                if ((idx < 7) && (ega->crtc[0x11] & 0x80) && !(ega->regs[0xb4] & 0x80))
                    return;
                if ((idx == 7) && (ega->crtc[0x11] & 0x80) && !(ega->regs[0xb4] & 0x80))
                    val = (ega->crtc[7] & ~0x10) | (val & 0x10);
            } else {
                idx &= crtcmask;
                if ((idx >= 0x19) && (idx <= 0xf6))
                    return;
                if ((idx < 7) && (ega->crtc[0x11] & 0x80))
                    return;
                if ((idx == 7) && (ega->crtc[0x11] & 0x80))
                    val = (ega->crtc[7] & ~0x10) | (val & 0x10);
            }
            old            = ega->crtc[idx];
            ega->crtc[idx] = val;
            if (old != val) {
                if ((idx < 0xe) || (idx > 0x10)) {
                    if ((idx == 0xc) || (idx == 0xd)) {
                        ega->fullchange = 3;
                        ega->memaddr_latch   = ((ega->crtc[0xc] << 8) | ega->crtc[0xd]) +
                                          ((ega->crtc[8] & 0x60) >> 5);
                    } else {
                        ega->fullchange = ega->monitor->mon_changeframecount;
                        ega_recalctimings(ega);
                    }
                }
            }
            break;

        }

        default:
            break;
    }
}

uint8_t
ega_in(uint16_t addr, void *priv)
{
    ega_t  *ega      = (ega_t *) priv;
    uint8_t ret      = 0xff;
    int     type     = ega_type;
    int     atype    = ega->actual_type;
    uint8_t gdcmask  = (atype == EGA_SUPEREGA) ? 0xff : 0x0f;
    uint8_t crtcmask = (atype == EGA_SUPEREGA) ? 0xff : 0x1f;

    if (atype == EGA_IBM && ega->monitor != video_primary_monitor &&
        !(ega->miscout & 1) && ((addr & 0xfff0) == 0x3d0))
        return 0xff;

    if (((((addr & 0xfff0) == 0x3d0) || ((addr & 0xfff0) == 0x2d0)) || (((addr & 0xfff0) == 0x3b0) || ((addr & 0xfff0) == 0x2b0))) && !(ega->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x1ce:
            ret = ega->index;
            break;
        case 0x1cf:
            switch (ega->index) {
                case 0xb7:
                    ret = ega->regs[ega->index] & ~8;
                    if (ati_eeprom_read((ati_eeprom_t *) ega->eeprom))
                        ret |= 8;
                    break;

                default:
                    ret = ega->regs[ega->index];
                    break;
            }
            break;

        case 0x2c0:
        case 0x3c0:
        case 0x2c1:
        case 0x3c1:
            if (type == EGA_TYPE_OTHER) {
                int data = (atype == EGA_SUPEREGA) ? (ega->attrff & 1) : (addr & 1);
                if (data)
                    ret = ega->attrregs[ega->attraddr];
                else
                    ret = ega->attraddr | ega->attr_palette_enable;
                if (atype == EGA_SUPEREGA)
                    /* Bit 7 indicates the flipflop status (read only) */
                    ret = (ret & 0x3f) | (ega->attrff ? 0x80 : 0x00);
            }
            break;
        case 0x2c2:
        case 0x3c2:
            ret = (egaswitches & (8 >> egaswitchread)) ? 0x10 : 0x00;
            break;
        case 0x2c4:
        case 0x3c4:
            if (type == EGA_TYPE_OTHER) {
                if (atype == EGA_SUPEREGA)
                    ret = 0x1f | ((ega->miscout & 0x01) << 5);
                else
                    ret = ega->seqaddr;
            }
            break;
        case 0x2c5:
        case 0x3c5:
            if (type == EGA_TYPE_OTHER) {
                uint8_t idx = ega->seqaddr & 0xf;
                if (idx > 0x04)
                    ret = ega->chipset ? ega->seqregs[idx] : 0xff;
                else
                    ret = ega->seqregs[idx];
            }
            break;
        case 0x2c6:
        case 0x3c6:
            if (type == EGA_TYPE_COMPAQ)
                ret = ega->ctl_mode;
            break;
        case 0x2c8:
        case 0x3c8:
            if (type == EGA_TYPE_OTHER)
                ret = 2;
            break;
        case 0x2cc:
        case 0x3cc:
            if (type == EGA_TYPE_OTHER)
                ret = ega->miscout;
            break;
        case 0x2ce:
        case 0x3ce:
            if (type == EGA_TYPE_OTHER) {
                ret = ega->gdcaddr;
                if (atype == EGA_SUPEREGA) {
                    ret = (ret & 0x0f) | 0xe0;
                    if ((ega->gdcaddr & 0xe0) == 0xe0)
                        ret |= 0x10;
                }
            }
            break;
        case 0x2cf:
        case 0x3cf:
            if (type == EGA_TYPE_OTHER) {
                uint8_t gidx = ega->gdcaddr & gdcmask;
                switch (gidx) {
                    default:
                        ret = ega->gdcreg[gidx];
                        break;
                    case 0x09 ... 0xf7:
                        ret = ega->chipset ? ega->gdcreg[gidx] : 0xff;
                        break;
                    case 0xf8:
                        ret = ega->la;
                        break;
                    case 0xf9:
                        ret = ega->lb;
                        break;
                    case 0xfa:
                        ret = ega->lc;
                        break;
                    case 0xfb:
                        ret = ega->ld;
                        break;
                }
            }
            break;
        case 0x2d0:
        case 0x3d0:
        case 0x2d4:
        case 0x3d4:
            if (type == EGA_TYPE_OTHER) {
                ret = ega->crtcreg;
                if (atype == EGA_SUPEREGA) {
                    ret = (ret & 0x1f) | 0xc0;
                    if ((ega->crtcreg & 0xc0) == 0xc0)
                        ret |= 0x20;
                }
            }
            break;
        case 0x2d1:
        case 0x3d1:
        case 0x2d5:
        case 0x3d5:
            switch (ega->crtcreg & crtcmask) {
                case 0xc:
                case 0xd:
                case 0xe:
                case 0xf:
                    ret = ega->crtc[ega->crtcreg];
                    break;

                case 0x10:
                    if (type == EGA_TYPE_OTHER)
                        ret = ega->crtc[ega->crtcreg];
                    else
                        ret = ega->light_pen >> 8;
                    break;

                case 0x11:
                    if (type == EGA_TYPE_OTHER)
                        ret = ega->crtc[ega->crtcreg];
                    else
                        ret = ega->light_pen & 0xff;
                    break;

                case 0x19 ... 0xf6:
                    if (type == EGA_TYPE_OTHER)
                        ret = ega->chipset ? ega->crtc[ega->crtcreg] : 0xff;
                    break;

                default:
                    if (type == EGA_TYPE_OTHER)
                        ret = ega->crtc[ega->crtcreg];
                    break;
            }
            break;
        case 0x2db:
        case 0x3db: /* Clear light pen latch */
            ega->status &= ~2;
            break;
        case 0x2dc:
        case 0x3dc: /* Preset light pen latch */
            if (!(ega->status & 2)) {
                ega->status |= 2;
                ega->light_pen = (ega->memaddr >> 2) & 0xffff;
            }
            break;

        case 0x2da:
        case 0x3da:
            ega->attrff = 0;
            if (type == EGA_TYPE_COMPAQ) {
                ret = ega->status & 0xcf;
                switch ((ega->attrregs[0x12] >> 4) & 0x03) {
                    case 0x00:
                        /* 00 = Pri. Red (5), Pri. Blue (4) */
                        ret |= (ega->color_mux & 0x04) ? 0x20 : 0x00;
                        ret |= (ega->color_mux & 0x01) ? 0x10 : 0x00;
                        break;
                    case 0x01:
                    case 0x03:
                        /* 01 = Sec. Red (5), Sec. Green (4) */
                        /* 11 = Sec. Red (5), Sec. Green (4) */
                        ret |= (ega->color_mux & 0x20) ? 0x20 : 0x00;
                        ret |= (ega->color_mux & 0x10) ? 0x10 : 0x00;
                        break;
                    case 0x02:
                        /* 10 = Sec. Blue (5), Pri. Green (4) */
                        ret |= (ega->color_mux & 0x08) ? 0x20 : 0x00;
                        ret |= (ega->color_mux & 0x02) ? 0x10 : 0x00;
                        break;
                }
            } else {
                ega->status ^= 0x30; /* Fools IBM EGA video BIOS self-test. */
                ret = ega->status;
            }
            /* Bit 1 = light pen latch set (kept in ega->status), bit 2 = pen
               switch open (reads 0 while the pen button is pressed). */
            ret = (ret & ~4) | ((!ega_lightpen_enabled || !tablet_get_buttons_ex()) ? 4 : 0);
            break;
        case 0x7c6:
            ret = 0xfd; /* EGA mode supported. */
            break;
        case 0xbc6:
            /* 0000 = None;
               0001 = Compaq Dual-Mode (DM) Monitor;
               0010 = RGBI Color Monitor;
               0011 = COMPAQ Color Monitor (RrGgBb) or Compatible;
               0100 - 1111 = Reserved. */
            ret = 0x01;
            break;
        case 0xfc6:
            ret = 0xfd;
            break;

        default:
            break;
    }

    return ret;
}

void
ega_recalctimings(ega_t *ega)
{
    int clksel;
    int color;

    double _dispontime;
    double _dispofftime;
    double disptime;
    double crtcconst;
    double mdiv = (ega->seqregs[1] & 1) ? 8.0 : 9.0;

    ega->vtotal     = ega->crtc[6];
    ega->dispend    = ega->crtc[0x12];
    ega->vsyncstart = ega->crtc[0x10];
    ega->split      = ega->crtc[0x18];

    if (ega->crtc[7] & 1)
        ega->vtotal |= 0x100;
    if ((ega->actual_type != EGA_SUPEREGA) && (ega->crtc[7] & 32))
        ega->vtotal |= 0x200;
    ega->vtotal += 2;

    if (ega->crtc[7] & 2)
        ega->dispend |= 0x100;
    if ((ega->actual_type != EGA_SUPEREGA) && (ega->crtc[7] & 64))
        ega->dispend |= 0x200;
    ega->dispend++;

    if (ega->crtc[7] & 4)
        ega->vsyncstart |= 0x100;
    if ((ega->actual_type != EGA_SUPEREGA) && (ega->crtc[7] & 128))
        ega->vsyncstart |= 0x200;
    ega->vsyncstart++;

    if (ega->crtc[7] & 0x10)
        ega->split |= 0x100;
    if (ega->crtc[9] & 0x40)
        ega->split |= 0x200;
    ega->split++;

    ega->doubling_disabled = disable_doubling;

    ega->hdisp = ega->crtc[1];
    ega->hdisp++;

    ega->rowoffset = ega->crtc[0x13];

    ega->linedbl  = ega->crtc[9] & 0x80;
    ega->rowcount = ega->crtc[9] & 0x1f;

    if (ega->actual_type == EGA_SUPEREGA) {
        switch ((ega->miscout >> 2) & 0x03) {
            case 0x00:
                crtcconst = (cpuclock / 16257000.0 * (double) (1ULL << 32));
                break;
            case 0x01:
                crtcconst = (cpuclock / (157500000.0 / 11.0) * (double) (1ULL << 32));
                break;
            default:
            case 0x02: case 0x03:
                crtcconst = (cpuclock / 25110000.0 * (double) (1ULL << 32));
                break;
        }

        crtcconst *= mdiv;
    } else if (ega_type == EGA_TYPE_COMPAQ) {
        color = (ega->miscout & 1);
        clksel = ((ega->miscout & 0xc) >> 2);

        if (color) {
            if (ega->vidclock)
                crtcconst = (cpuclock / 16257000.0 * (double) (1ULL << 32));
            else
                crtcconst = (cpuclock / (157500000.0 / 11.0) * (double) (1ULL << 32));
        } else {
            if (ega->vidclock)
                crtcconst = (cpuclock / 18981000.0 * (double) (1ULL << 32));
            else
                crtcconst = (cpuclock / 16872000.0 * (double) (1ULL << 32));
        }
        crtcconst *= mdiv;
    } else if (ega->eeprom) {
        clksel = ((ega->miscout & 0xc) >> 2) | ((ega->regs[0xbe] & 0x10) ? 4 : 0);

        switch (clksel) {
            case 0:
                crtcconst = (cpuclock / 25175000.0 * (double) (1ULL << 32));
                break;
            case 1:
                crtcconst = (cpuclock / 28322000.0 * (double) (1ULL << 32));
                break;
            case 4:
                crtcconst = (cpuclock / 14318181.0 * (double) (1ULL << 32));
                break;
            case 5:
                crtcconst = (cpuclock / 16257000.0 * (double) (1ULL << 32));
                break;
            case 7:
            default:
                crtcconst = (cpuclock / 36000000.0 * (double) (1ULL << 32));
                break;
        }
        crtcconst *= mdiv;
    } else {
        if (ega->vidclock)
            crtcconst = (cpuclock / 16257000.0 * (double) (1ULL << 32));
        else
            crtcconst = (cpuclock / (157500000.0 / 11.0) * (double) (1ULL << 32));
        crtcconst *= mdiv;
    }
    ega->dot_clock = crtcconst / mdiv;

    ega->interlace = 0;

    ega->memaddr_latch = (ega->crtc[0xc] << 8) | ega->crtc[0xd];

    ega->render = ega_render_blank;
    if (!ega->scrblank && ega->attr_palette_enable) {
        if (!(ega->gdcreg[6] & 1)) {
            if (ega->seqregs[1] & 8)
                ega->hdisp *= (ega->seqregs[1] & 1) ? 16 : 18;
            else
                ega->hdisp *= (ega->seqregs[1] & 1) ? 8 : 9;
            ega->render = ega_render_text;
        } else {
            ega->hdisp *= (ega->seqregs[1] & 8) ? 16 : 8;
            ega->render = ega_render_graphics;
        }
        ega->hdisp_old = ega->hdisp;
    }

    if (ega->chipset) {
        if (ega->hdisp >= 800) {
            ega->dispend <<= 1;
            ega->vtotal <<= 1;
            ega->split <<= 1;
            ega->vsyncstart <<= 1;
        }
    }

    ega->monitor->mon_overscan_y = (ega->rowcount + 1) << 1;

    if (ega->monitor->mon_overscan_y < 16)
        ega->monitor->mon_overscan_y = 16;

    ega->monitor->mon_overscan_x = (ega->seqregs[1] & 1) ? 16 : 18;

    if (EGA_VDBL(ega))
        ega->monitor->mon_overscan_y <<= 1;

    if (ega->seqregs[1] & 8)
        ega->monitor->mon_overscan_x <<= 1;

    ega->y_add = (ega->monitor->mon_overscan_y >> 1);
    ega->x_add = (ega->monitor->mon_overscan_x >> 1) - ega->scrollcache;

    if (EGA_VDBL(ega))
        ega->y_add >>= 1;

    if (ega->seqregs[1] & 8) {
        disptime     = (double) ((ega->crtc[0] + 2) << 1);
        _dispontime  = (double) ((ega->crtc[1] + 1) << 1);
    } else {
        disptime     = (double) (ega->crtc[0] + 2);
        _dispontime  = (double) (ega->crtc[1] + 1);
    }
    if ((ega->actual_type == EGA_SUPEREGA) && (ega->crtc[0x17] & 0x10) &&
        (ega->crtc[0xf9] & 0x01)) {
        disptime    *= 2.0;
        _dispontime *= 2.0;
    }
    _dispofftime = disptime - _dispontime;
    _dispontime *= crtcconst;
    _dispofftime *= crtcconst;

    ega->dispontime  = (uint64_t) (int64_t) (_dispontime);
    ega->dispofftime = (uint64_t) (int64_t) (_dispofftime);
    if (ega->dispontime < TIMER_USEC)
        ega->dispontime = TIMER_USEC;
    if (ega->dispofftime < TIMER_USEC)
        ega->dispofftime = TIMER_USEC;

    if (ega_type == EGA_TYPE_COMPAQ) {
        ega->dot_time  = (uint64_t) (int64_t) (ega->dot_clock);
        if (ega->dot_time < TIMER_USEC)
            ega->dot_time = TIMER_USEC;
        timer_disable(&ega->dot_timer);
        timer_set_delay_u64(&ega->dot_timer, ega->dot_time);
        ega->cca = 0;
        active   = 1;
        ega->dot = 0;
    }

    ega_recalc_remap_func(ega);
}

/* This is needed for the Compaq EGA so that it can pass the 3DA
   palette mux part of the self-test. */
void
ega_dot_poll(void *priv)
{
    ega_t          *ega           = (ega_t *) priv;
    static uint8_t  chr;
    static uint8_t  attr;
    const bool      doublewidth   = ((ega->seqregs[1] & 8) != 0);
    const bool      attrblink     = ((ega->attrregs[0x10] & 8) != 0);
    const bool      attrlinechars = (ega->attrregs[0x10] & 4);
    const bool      crtcreset     = ((ega->crtc[0x17] & 0x80) == 0);
    const bool      seq9dot       = ((ega->seqregs[1] & 1) == 0);
    const bool      blinked       = ega->blink & 0x10;
    const int       dwshift       = doublewidth ? 1 : 0;
    const int       dotwidth      = 1 << dwshift;
    const int       charwidth     = dotwidth * (seq9dot ? 9 : 8);
    const int       cursoron      = (ega->scanline == (ega->crtc[10] & 31));
    const int       cursoraddr    = (ega->crtc[0xe] << 8) | ega->crtc[0xf];
    uint32_t        addr;
    int             drawcursor;
    uint32_t        charaddr;
    static int      fg            = 0;
    static int      bg            = 0;
    static uint32_t dat           = 0x00000000;
    static int      cclock        = 0;
    static int      disptime;
    static int      _dispontime;
    static int      _dispofftime;

    if (ega->seqregs[1] & 8) {
        disptime    = ((ega->crtc[0] + 2) << 1);
        _dispontime = ((ega->crtc[1] + 1) << 1);
    } else {
        disptime    = (ega->crtc[0] + 2);
        _dispontime = (ega->crtc[1] + 1);
    }
    _dispofftime = disptime - _dispontime;

    timer_advance_u64(&ega->dot_timer, ega->dot_time);

    if (ega->render == ega_render_text)
        ega->color_mux = (dat & (0x100 >> (ega->dot >> dwshift))) ? fg : bg;
    else
        ega->color_mux = 0x00;

    addr = ega->remap_func(ega, ega->cca) & ega->vrammask;

    if (!crtcreset) {
        chr  = ega->vram[addr];
        attr = ega->vram[addr + 1];
    } else
        chr = attr = 0;

    drawcursor = ((ega->cca == cursoraddr) && cursoron && ega->cursoron);

    if (attr & 8)
        charaddr = ega->charsetb + (chr * 0x80);
    else
        charaddr = ega->charseta + (chr * 0x80);

    dat = ega->vram[charaddr + (ega->scanline << 2)];
    dat <<= 1;
    if ((chr & ~0x1F) == 0xC0 && attrlinechars)
        dat |= (dat >> 1) & 1;

    if (!active)
        dat = 0x200;

    if (drawcursor) {
        bg = ega->egapal[attr & 0x0f];
        fg = ega->egapal[attr >> 4];
    } else {
        fg = ega->egapal[attr & 0x0f];
        bg = ega->egapal[attr >> 4];
        if ((attr & 0x80) && attrblink) {
            bg = ega->egapal[(attr >> 4) & 7];
            if (blinked)
                fg = bg;
        }
    }

    ega->dot = (ega->dot + 1) % charwidth;

    if (ega->dot == 0) {
        ega->cca = (ega->cca + 4) & 0x3ffff;

        cclock++;

        if (active && (cclock == _dispofftime))
            active = 0;
        else if (!active && (cclock == _dispontime))
            active = 1;
    }
}

/* With doubling disabled, only the first scanline of each group repeated by the
   line doubling bit (and by the row scan counter in graphics modes) is drawn. */
static int
ega_skip_repeated_line(ega_t *ega)
{
    const int text = !(ega->gdcreg[6] & 1) && !(ega->attrregs[0x10] & 1);

    if (!disable_doubling || (ega->vc == 0) || ega->interlace)
        return 0;

    return ega->linecountff || (!text && (ega->scanline != 0));
}

void
ega_poll(void *priv)
{
    ega_t   *ega = (ega_t *) priv;
    int      old_ma;
    int      wx = 640;
    int      wy = 350;
    int      skip = 0;

    if (!ega->linepos) {
        timer_advance_u64(&ega->timer, ega->dispofftime);
        ega->status |= 1;
        ega->linepos = 1;

        if (ega->dispon) {
            ega->hdisp_on = 1;

            ega->memaddr &= ega->vrammask;
            if (ega->firstline == 2000) {
                ega->firstline = ega->displine;
                video_wait_for_buffer_monitor(ega->monitor);
            }

            old_ma = ega->memaddr;
            skip   = ega_skip_repeated_line(ega);
            if (!skip) {
                ega->displine *= EGA_VDBL(ega) + 1;
                ega->y_add *= EGA_VDBL(ega) + 1;
                for (int y = 0; y <= EGA_VDBL(ega); y++) {
                    /* Render scanline */
                    ega->render(ega);

                    /* Light pen: remember the character cell under the pen. */
                    if (!ega->lp_latch_found && ega_lightpen_enabled) {
                        int lpx;
                        int lpy;

                        if (ega_lightpen_pos(ega, &lpx, &lpy) && (lpy == (ega->displine + ega->y_add))
                            && (lpx >= ega->x_add) && (lpx < (ega->x_add + ega->hdisp))) {
                            int dots = (ega->seqregs[1] & 1) ? 8 : 9;

                            if (ega->seqregs[1] & 8)
                                dots <<= 1;
                            ega->lp_latch_found      = 1;
                            ega->lp_latch_found_x    = lpx;
                            ega->lp_latch_found_y    = lpy;
                            ega->lp_latch_found_memaddr = (uint16_t) (((old_ma >> 2) + ((lpx - ega->x_add) / dots)) & 0xffff);
                        }
                    }

                    /* Render overscan */
                    ega->x_add = (ega->monitor->mon_overscan_x >> 1);
                    ega_render_overscan_left(ega);
                    ega_render_overscan_right(ega);
                    ega->x_add = (ega->monitor->mon_overscan_x >> 1) - ega->scrollcache;

                    if (y != EGA_VDBL(ega)) {
                        ega->memaddr = old_ma;
                        ega->displine++;
                    }
                }
                ega->displine /= EGA_VDBL(ega) + 1;
                ega->y_add /= EGA_VDBL(ega) + 1;

                if (ega->lastline < ega->displine)
                    ega->lastline = ega->displine;
            }
        }

        video_lightpen_check_trigger_strobe(8, ega->displine, 0, ega->firstline, (1. / (ega->dot_clock / (cpuclock * (double) (1ULL << 32)))) * ((ega->seqregs[1] & 1) ? 8.0 : 9.0), ega->monitor);
        if (!skip) {
            ega->displine++;
            if (ega->interlace)
                ega->displine++;
        }
        if ((ega->status & 8) && ((ega->displine & 15) == (ega->crtc[0x11] & 15)) && ega->vslines)
            ega->status &= ~8;
        ega->vslines++;
        if (ega->chipset) {
            if (ega->hdisp >= 800) {
                if (ega->displine > 2000)
                    ega->displine = 0;
            } else {
                if (ega->displine > 500)
                    ega->displine = 0;
            }
        } else {
            if (ega->displine > 500)
                ega->displine = 0;
        }
    } else {
        timer_advance_u64(&ega->timer, ega->dispontime);
        video_lightpen_hsync(ega->monitor);

        if (ega->dispon)
            ega->status &= ~1;
        ega->hdisp_on = 0;

        ega->linepos = 0;
        if ((ega->scanline == (ega->crtc[11] & 31)) || (ega->scanline == ega->rowcount))
            ega->cursorvisible = 0;
        if (ega->dispon) {
            /* TODO: Verify real hardware behaviour for out-of-range fine vertical scroll */
            if (ega->linedbl && !ega->linecountff) {
                ega->linecountff = 1;
                ega->memaddr          = ega->memaddr_backup;
                ega->cca          = ega->memaddr_backup;
            }
            if (ega->scanline == (ega->crtc[9] & 31)) {
                ega->linecountff = 0;
                ega->scanline          = 0;

                ega->memaddr_backup += (ega->rowoffset << 3);
                if (ega->interlace)
                    ega->memaddr_backup += (ega->rowoffset << 3);
                ega->memaddr_backup &= ega->vrammask;
                ega->memaddr = ega->memaddr_backup;
                ega->cca = ega->memaddr_backup;
            } else {
                ega->linecountff = 0;
                ega->scanline++;
                ega->scanline &= 31;
                ega->memaddr = ega->memaddr_backup;
                ega->cca = ega->memaddr_backup;
            }
        }
        ega->real_vc++;
        if ((ega->actual_type != EGA_SUPEREGA) || !(ega->crtc[0xf9] & 0x02) ||
            !(ega->real_vc & 1))
            ega->vc++;
        if (ega->chipset) {
            if (ega->hdisp >= 800)
                ega->vc &= 1023;
            else
                ega->vc &= 511;
        } else
            ega->vc &= 511;
        if (ega->vc == ega->split) {
            // TODO: Implement the hardware bug where the first scanline is drawn twice when the split happens
            if (ega->interlace && ega->oddeven)
                ega->memaddr = ega->memaddr_backup = ega->rowoffset << 1;
            else
                ega->memaddr = ega->memaddr_backup = 0;
            ega->memaddr <<= 2;
            ega->cca = ega->memaddr;
            ega->memaddr_backup <<= 2;
            ega->scanline = 0;
        }
        if (ega->vc == ega->dispend) {
            ega->dispon = 0;
            if (ega->doubling_disabled != disable_doubling)
                ega_recalctimings(ega);
            uint32_t blink_delay = (ega->crtc[11] & 0x60) >> 5;
            if (ega->crtc[10] & 0x20)
                ega->cursoron = 0;
            else if (blink_delay == 2)
                ega->cursoron = ((ega->blink % 96) >= 48);
            else
                ega->cursoron = ega->blink & (16 + (16 * blink_delay));

            if (!(ega->gdcreg[6] & 1) && !(ega->blink & 15))
                ega->fullchange = 2;
            ega->blink = (ega->blink + 1) & 0x7f;

            if (ega->fullchange)
                ega->fullchange--;
        }
        if (ega->vc == ega->vsyncstart) {
            ega->dispon = 0;
            ega->status |= 8;
#if 0
            picint(1 << 2);
#endif
//            x = ega->hdisp;

            video_lightpen_vsync(ega->monitor);

            /* Light pen: the frame is rendered, check the light under the pen. */
            if (ega->lp_latch_found) {
                if (ega_lightpen_enabled && (mouse_tablet_in_proximity > 0) && !(ega->status & 2)
                    && (ega_sample_luma(ega->monitor->target_buffer, ega->lp_latch_found_x, ega->lp_latch_found_y) >= ega_luma_threshold)) {
                    ega->status |= 2;
                    ega->light_pen = ega->lp_latch_found_memaddr;
                }
                ega->lp_latch_found = 0;
            }

            if (ega->interlace && !ega->oddeven)
                ega->lastline++;
            if (ega->interlace && ega->oddeven)
                ega->firstline--;

            wx = ega->hdisp;

            if (EGA_VDBL(ega)) {
                wy = (ega->lastline - ega->firstline) << 1;
                if ((ega->actual_type == EGA_SUPEREGA) && (ega->crtc[0xf9] & 0x02))
                    wy >>= 1;
                ega_doblit(wx, wy, ega);
            } else {
                wy = ega->lastline - ega->firstline;
                if ((ega->actual_type == EGA_SUPEREGA) && (ega->crtc[0xf9] & 0x02))
                    wy >>= 1;
                ega_doblit(wx, wy, ega);
            }

            frames++;

            ega->firstline = 2000;
            ega->lastline  = 0;

            ega->firstline_draw = 2000;
            ega->lastline_draw  = 0;

            ega->oddeven ^= 1;

            ega->monitor->mon_changeframecount = ega->interlace ? 3 : 2;
            ega->vslines     = 0;

            if (ega->interlace && ega->oddeven)
                ega->memaddr = ega->memaddr_backup = ega->memaddr_latch + (ega->rowoffset << 1);
            else
                ega->memaddr = ega->memaddr_backup = ega->memaddr_latch;
            ega->cursoraddr = (ega->crtc[0xe] << 8) | ega->crtc[0xf];

            ega->memaddr <<= 2;
            ega->memaddr_backup <<= 2;
            ega->cursoraddr <<= 2;
            ega->cca = ega->memaddr;
        }
        if (ega->vc == ega->vtotal) {
            ega->vc       = 0;
            ega->scanline       = (ega->crtc[0x8] & 0x1f);
            ega->dispon   = 1;
            ega->displine = (ega->interlace && ega->oddeven) ? 1 : 0;

            ega->scrollcache = (ega->attrregs[0x13] & 0x0f);
            if (ega->scrollcache >= 0x8)
                ega->scrollcache = 0;
            else
                ega->scrollcache++;

            if (ega->seqregs[1] & 8)
                ega->scrollcache <<= 1;

            ega->x_add = (ega->monitor->mon_overscan_x >> 1) - ega->scrollcache;

            ega->linecountff = 0;
        }
        if (ega->scanline == (ega->crtc[10] & 31))
            ega->cursorvisible = 1;
    }
}

void
ega_doblit(int wx, int wy, ega_t *ega)
{
    int       unscaled_overscan_y = EGA_VDBL(ega) ? ega->monitor->mon_overscan_y >> 1 : ega->monitor->mon_overscan_y;
    int       y_add   = enable_overscan ? unscaled_overscan_y : 0;
    int       x_add   = enable_overscan ? ega->monitor->mon_overscan_x : 0;
    int       y_start = enable_overscan ? 0 : (unscaled_overscan_y >> 1);
    int       x_start = enable_overscan ? 0 : (ega->monitor->mon_overscan_x >> 1);
    int       bottom  = (unscaled_overscan_y >> 1);
    int       xs_temp;
    int       ys_temp;

    if (EGA_VDBL(ega)) {
        y_add <<= 1;
        y_start <<= 1;
        bottom <<= 1;
    }

    if ((wx <= 0) || (wy <= 0))
        return;

    if (EGA_VDBL(ega))
        ega->y_add <<= 1;

    xs_temp = wx;
    ys_temp = wy + 1;
    if (EGA_VDBL(ega))
        ys_temp++;
    if (xs_temp < 64)
        xs_temp = 640;
    if (ys_temp < 32)
        ys_temp = 200;

    if ((ega->crtc[0x17] & 0x80) && ((xs_temp != ega->monitor->mon_xsize) || (ys_temp != ega->monitor->mon_ysize) || video_force_resize_get_monitor(ega->monitor))) {
        /* Screen res has changed.. fix up, and let them know. */
        ega->monitor->mon_xsize = xs_temp;
        ega->monitor->mon_ysize = ys_temp;

        if ((ega->monitor->mon_xsize > 1984) || (ega->monitor->mon_ysize > 2016)) {
            /* 2048x2048 is the biggest safe render texture, to account for overscan,
               we suppress overscan starting from x 1984 and y 2016. */
            x_add             = 0;
            y_add             = 0;
            suppress_overscan = 1;
        } else
            suppress_overscan = 0;

        set_screen_size_monitor(ega->monitor->mon_xsize + x_add, ega->monitor->mon_ysize + y_add, ega->monitor);

        if (video_force_resize_get_monitor(ega->monitor))
            video_force_resize_set_monitor(0, ega->monitor);
    }

    if ((wx >= 160) && ((wy + 1) >= 120)) {
        /* Draw (overscan_size - scroll size) lines of overscan on top and bottom. */
        for (int i = 0; i < ega->y_add; i++) {
            uint32_t *p = &ega->monitor->target_buffer->line[i & 0x7ff][0];

            for (int j = 0; j < (ega->monitor->mon_xsize + x_add); j++)
                p[j] = ega->overscan_color;
        }

        for (int i = 0; i < bottom; i++) {
            uint32_t *p = &ega->monitor->target_buffer->line[(ega->monitor->mon_ysize + ega->y_add + i) & 0x7ff][0];

            for (int j = 0; j < (ega->monitor->mon_xsize + x_add); j++)
                p[j] = ega->overscan_color;
        }
    }

    video_blit_memtoscreen_monitor(x_start, y_start, ega->monitor->mon_xsize + x_add, ega->monitor->mon_ysize + y_add, ega->monitor);

    if (EGA_VDBL(ega))
        ega->y_add >>= 1;
}

uint32_t
ega_remap_cpu_addr(uint32_t inaddr, ega_t *ega)
{
    int      a0mux;
    uint32_t addr = inaddr;

    // The CPU A0 line is multiplexed via a 3-to-8 mux.
    // Input bits are:
    // bit 0: 1 = 64K, 0 = 128K+ (from memory expansion connector)
    // bit 1: 1 = Odd/Even mode, 0 = normal mode (from GC reg 6 bit 1)
    // bit 2: 1 = 128K mapping, 0 = other mapping (from memory decode PROM)
    a0mux = 0;

    if (ega->gdcreg[6] & 2)
        a0mux |= 2;

    if (ega->vram_limit <= 64 * 1024)
        a0mux |= 1;

    switch (ega->gdcreg[6] & 0xC) {
        case 0x0: // 128K A000
            addr &= 0xFFFF;
            // TODO: Confirm the behaviour of this on actual hardware
            a0mux |= 4;
            break;
        case 0x4: // 64K A000
            addr &= 0xFFFF;
            break;
        case 0x8: // 32K B000
            addr &= 0x7FFF;
            break;
        case 0xC: // 32K B800
            addr &= 0x7FFF;
            break;

        default:
            break;
    }

    switch (a0mux) {
        case 0:
        case 1:
        case 4:
        case 5:
        case 7: // A0 becomes A0
            break;
        case 2:
            // A0 becomes the inversion of PGSEL (reg 0x3C2, miscout, bit 5)
            // That is, 1 selects the "low" 64k, and 0 selects the "high" 64k.
            addr &= ~1;
            addr |= (~ega->miscout >> 5) & 1;
            break;
        case 3: // A0 becomes A14
            addr &= ~1;
            addr |= (inaddr >> 14) & 1;
            break;
        case 6: // A0 becomes A16
            addr &= ~1;
            addr |= (inaddr >> 16) & 1;
            break;

        default:
            break;
    }

    // In 64k mode, only select the first 16Kword/64KB bank
    if (!(ega->seqregs[4] & 2)) {
        addr &= 0x3FFF;
    }
    return addr;
}

void
ega_write(uint32_t addr, uint8_t val, void *priv)
{
    ega_t  *ega = (ega_t *) priv;
    uint8_t vala;
    uint8_t valb;
    uint8_t valc;
    uint8_t vald;
    int     writemask2 = ega->writemask;

    cycles -= video_timing_get(&ega->timing)->write_b;

    if (ega->chain2_write)
        writemask2 &= 0x5 << (addr & 1);

    addr = ega_remap_cpu_addr(addr, ega);

    addr <<= 2;

    if (addr >= ega->vram_limit)
        return;

    if (!(ega->gdcreg[6] & 1))
        ega->fullchange = 2;

    switch (ega->writemode) {
        case 1:
            if (writemask2 & 1)
                ega->vram[addr] = ega->la;
            if (writemask2 & 2)
                ega->vram[addr | 0x1] = ega->lb;
            if (writemask2 & 4)
                ega->vram[addr | 0x2] = ega->lc;
            if (writemask2 & 8)
                ega->vram[addr | 0x3] = ega->ld;
            break;
        case 0:
            if (ega->gdcreg[3] & 7)
                val = ega_rotate[ega->gdcreg[3] & 7][val];

            if ((ega->gdcreg[8] == 0xff) && !(ega->gdcreg[3] & 0x18) && !ega->gdcreg[1]) {
                if (writemask2 & 1)
                    ega->vram[addr] = val;
                if (writemask2 & 2)
                    ega->vram[addr | 0x1] = val;
                if (writemask2 & 4)
                    ega->vram[addr | 0x2] = val;
                if (writemask2 & 8)
                    ega->vram[addr | 0x3] = val;
            } else {
                if (ega->gdcreg[1] & 1)
                    vala = (ega->gdcreg[0] & 1) ? 0xff : 0;
                else
                    vala = val;
                if (ega->gdcreg[1] & 2)
                    valb = (ega->gdcreg[0] & 2) ? 0xff : 0;
                else
                    valb = val;
                if (ega->gdcreg[1] & 4)
                    valc = (ega->gdcreg[0] & 4) ? 0xff : 0;
                else
                    valc = val;
                if (ega->gdcreg[1] & 8)
                    vald = (ega->gdcreg[0] & 8) ? 0xff : 0;
                else
                    vald = val;
                switch (ega->gdcreg[3] & 0x18) {
                    case 0: /*Set*/
                        if (writemask2 & 1)
                            ega->vram[addr] = (vala & ega->gdcreg[8]) | (ega->la & ~ega->gdcreg[8]);
                        if (writemask2 & 2)
                            ega->vram[addr | 0x1] = (valb & ega->gdcreg[8]) | (ega->lb & ~ega->gdcreg[8]);
                        if (writemask2 & 4)
                            ega->vram[addr | 0x2] = (valc & ega->gdcreg[8]) | (ega->lc & ~ega->gdcreg[8]);
                        if (writemask2 & 8)
                            ega->vram[addr | 0x3] = (vald & ega->gdcreg[8]) | (ega->ld & ~ega->gdcreg[8]);
                        break;
                    case 8: /*AND*/
                        if (writemask2 & 1)
                            ega->vram[addr] = (vala | ~ega->gdcreg[8]) & ega->la;
                        if (writemask2 & 2)
                            ega->vram[addr | 0x1] = (valb | ~ega->gdcreg[8]) & ega->lb;
                        if (writemask2 & 4)
                            ega->vram[addr | 0x2] = (valc | ~ega->gdcreg[8]) & ega->lc;
                        if (writemask2 & 8)
                            ega->vram[addr | 0x3] = (vald | ~ega->gdcreg[8]) & ega->ld;
                        break;
                    case 0x10: /*OR*/
                        if (writemask2 & 1)
                            ega->vram[addr] = (vala & ega->gdcreg[8]) | ega->la;
                        if (writemask2 & 2)
                            ega->vram[addr | 0x1] = (valb & ega->gdcreg[8]) | ega->lb;
                        if (writemask2 & 4)
                            ega->vram[addr | 0x2] = (valc & ega->gdcreg[8]) | ega->lc;
                        if (writemask2 & 8)
                            ega->vram[addr | 0x3] = (vald & ega->gdcreg[8]) | ega->ld;
                        break;
                    case 0x18: /*XOR*/
                        if (writemask2 & 1)
                            ega->vram[addr] = (vala & ega->gdcreg[8]) ^ ega->la;
                        if (writemask2 & 2)
                            ega->vram[addr | 0x1] = (valb & ega->gdcreg[8]) ^ ega->lb;
                        if (writemask2 & 4)
                            ega->vram[addr | 0x2] = (valc & ega->gdcreg[8]) ^ ega->lc;
                        if (writemask2 & 8)
                            ega->vram[addr | 0x3] = (vald & ega->gdcreg[8]) ^ ega->ld;
                        break;

                    default:
                        break;
                }
            }
            break;
        case 2:
            if (!(ega->gdcreg[3] & 0x18) && !ega->gdcreg[1]) {
                if (writemask2 & 1)
                    ega->vram[addr] = (((val & 1) ? 0xff : 0) & ega->gdcreg[8]) | (ega->la & ~ega->gdcreg[8]);
                if (writemask2 & 2)
                    ega->vram[addr | 0x1] = (((val & 2) ? 0xff : 0) & ega->gdcreg[8]) | (ega->lb & ~ega->gdcreg[8]);
                if (writemask2 & 4)
                    ega->vram[addr | 0x2] = (((val & 4) ? 0xff : 0) & ega->gdcreg[8]) | (ega->lc & ~ega->gdcreg[8]);
                if (writemask2 & 8)
                    ega->vram[addr | 0x3] = (((val & 8) ? 0xff : 0) & ega->gdcreg[8]) | (ega->ld & ~ega->gdcreg[8]);
            } else {
                vala = ((val & 1) ? 0xff : 0);
                valb = ((val & 2) ? 0xff : 0);
                valc = ((val & 4) ? 0xff : 0);
                vald = ((val & 8) ? 0xff : 0);
                switch (ega->gdcreg[3] & 0x18) {
                    case 0: /*Set*/
                        if (writemask2 & 1)
                            ega->vram[addr] = (vala & ega->gdcreg[8]) | (ega->la & ~ega->gdcreg[8]);
                        if (writemask2 & 2)
                            ega->vram[addr | 0x1] = (valb & ega->gdcreg[8]) | (ega->lb & ~ega->gdcreg[8]);
                        if (writemask2 & 4)
                            ega->vram[addr | 0x2] = (valc & ega->gdcreg[8]) | (ega->lc & ~ega->gdcreg[8]);
                        if (writemask2 & 8)
                            ega->vram[addr | 0x3] = (vald & ega->gdcreg[8]) | (ega->ld & ~ega->gdcreg[8]);
                        break;
                    case 8: /*AND*/
                        if (writemask2 & 1)
                            ega->vram[addr] = (vala | ~ega->gdcreg[8]) & ega->la;
                        if (writemask2 & 2)
                            ega->vram[addr | 0x1] = (valb | ~ega->gdcreg[8]) & ega->lb;
                        if (writemask2 & 4)
                            ega->vram[addr | 0x2] = (valc | ~ega->gdcreg[8]) & ega->lc;
                        if (writemask2 & 8)
                            ega->vram[addr | 0x3] = (vald | ~ega->gdcreg[8]) & ega->ld;
                        break;
                    case 0x10: /*OR*/
                        if (writemask2 & 1)
                            ega->vram[addr] = (vala & ega->gdcreg[8]) | ega->la;
                        if (writemask2 & 2)
                            ega->vram[addr | 0x1] = (valb & ega->gdcreg[8]) | ega->lb;
                        if (writemask2 & 4)
                            ega->vram[addr | 0x2] = (valc & ega->gdcreg[8]) | ega->lc;
                        if (writemask2 & 8)
                            ega->vram[addr | 0x3] = (vald & ega->gdcreg[8]) | ega->ld;
                        break;
                    case 0x18: /*XOR*/
                        if (writemask2 & 1)
                            ega->vram[addr] = (vala & ega->gdcreg[8]) ^ ega->la;
                        if (writemask2 & 2)
                            ega->vram[addr | 0x1] = (valb & ega->gdcreg[8]) ^ ega->lb;
                        if (writemask2 & 4)
                            ega->vram[addr | 0x2] = (valc & ega->gdcreg[8]) ^ ega->lc;
                        if (writemask2 & 8)
                            ega->vram[addr | 0x3] = (vald & ega->gdcreg[8]) ^ ega->ld;
                        break;

                    default:
                        break;
                }
            }
            break;

        default:
            break;
    }
}

/* For the memory viewer: the byte ega_read() returns in read mode 0, found
   without loading the latches or taking wait states. */
static uint8_t *
ega_debug_ptr(uint32_t addr, UNUSED(int write), void *priv)
{
    ega_t *ega       = (ega_t *) priv;
    int    readplane = ega->readplane;

    if (ega->chain2_read)
        readplane = (readplane & 2) | (addr & 1);

    addr = ega_remap_cpu_addr(addr, ega) << 2;
    if (addr >= ega->vram_limit)
        return NULL;
    if ((ega_type == EGA_TYPE_COMPAQ) && (ega->gdcreg[4] & 0x04))
        return NULL;

    return &ega->vram[addr | readplane];
}

uint8_t
ega_read(uint32_t addr, void *priv)
{
    ega_t  *ega = (ega_t *) priv;
    uint8_t temp;
    uint8_t temp2;
    uint8_t temp3;
    uint8_t temp4;
    int     readplane = ega->readplane;

    cycles -= video_timing_get(&ega->timing)->read_b;

    if (ega->chain2_read)
        readplane = (readplane & 2) | (addr & 1);

    addr = ega_remap_cpu_addr(addr, ega);

    addr <<= 2;

    if (addr >= ega->vram_limit)
        return 0xff;

    ega->la = ega->vram[addr];
    ega->lb = ega->vram[addr | 0x1];
    ega->lc = ega->vram[addr | 0x2];
    ega->ld = ega->vram[addr | 0x3];
    if (ega->readmode) {
        temp = ega->la;
        temp ^= (ega->colourcompare & 1) ? 0xff : 0;
        temp &= (ega->colournocare & 1) ? 0xff : 0;
        temp2 = ega->lb;
        temp2 ^= (ega->colourcompare & 2) ? 0xff : 0;
        temp2 &= (ega->colournocare & 2) ? 0xff : 0;
        temp3 = ega->lc;
        temp3 ^= (ega->colourcompare & 4) ? 0xff : 0;
        temp3 &= (ega->colournocare & 4) ? 0xff : 0;
        temp4 = ega->ld;
        temp4 ^= (ega->colourcompare & 8) ? 0xff : 0;
        temp4 &= (ega->colournocare & 8) ? 0xff : 0;
        return ~(temp | temp2 | temp3 | temp4);
    }

    if ((ega_type == EGA_TYPE_COMPAQ) && (ega->gdcreg[4] & 0x04))
        return 0xff;

    return ega->vram[addr | readplane];
}

void
ega_init(ega_t *ega, int monitor_type, int is_mono)
{
    ega->monitor = video_monitor_pending;

    /* For the memory viewer; here, as machines with the card built in map
       the same handlers. */
    mem_debug_add(ega_read, ega_write, ega_debug_ptr);

    ega->vram     = calloc(1, 0x40000);
    ega->vrammask = 0x3ffff;

    for (uint16_t c = 0; c < 256; c++) {
        int e = c;
        for (uint8_t d = 0; d < 8; d++) {
            ega_rotate[d][c] = e;
            e                = (e >> 1) | ((e & 1) ? 0x80 : 0);
        }
    }

    if (is_mono) {
        for (uint16_t c = 0; c < 256; c++) {
            if (((c >> 3) & 3) == 0)
                pallook64[c] = pallook16[c] = makecol32(0, 0, 0);
            else
                switch (monitor_type >> 4) {
                    case DISPLAY_GREEN:
                        switch ((c >> 3) & 3) {
                            case 1:
                                pallook64[c] = pallook16[c] = makecol32(0x08, 0xc7, 0x2c);
                                break;
                            case 2:
                                pallook64[c] = pallook16[c] = makecol32(0x04, 0x8a, 0x20);
                                break;
                            case 3:
                                pallook64[c] = pallook16[c] = makecol32(0x34, 0xff, 0x5d);
                                break;

                            default:
                                break;
                        }
                        break;
                    case DISPLAY_AMBER:
                        switch ((c >> 3) & 3) {
                            case 1:
                                pallook64[c] = pallook16[c] = makecol32(0xef, 0x79, 0x00);
                                break;
                            case 2:
                                pallook64[c] = pallook16[c] = makecol32(0xb2, 0x4d, 0x00);
                                break;
                            case 3:
                                pallook64[c] = pallook16[c] = makecol32(0xff, 0xe3, 0x34);
                                break;

                            default:
                                break;
                        }
                        break;
                    case DISPLAY_WHITE:
                    default:
                        switch ((c >> 3) & 3) {
                            case 1:
                                pallook64[c] = pallook16[c] = makecol32(0xaf, 0xb3, 0xb0);
                                break;
                            case 2:
                                pallook64[c] = pallook16[c] = makecol32(0x7a, 0x81, 0x83);
                                break;
                            case 3:
                                pallook64[c] = pallook16[c] = makecol32(0xff, 0xfd, 0xed);
                                break;

                            default:
                                break;
                        }
                        break;
                }
        }
    } else {
        for (uint16_t c = 0; c < 256; c++) {
            pallook64[c] = makecol32(((c >> 2) & 1) * 0xaa, ((c >> 1) & 1) * 0xaa, (c & 1) * 0xaa);
            pallook64[c] += makecol32(((c >> 5) & 1) * 0x55, ((c >> 4) & 1) * 0x55, ((c >> 3) & 1) * 0x55);
            pallook16[c] = makecol32(((c >> 2) & 1) * 0xaa, ((c >> 1) & 1) * 0xaa, (c & 1) * 0xaa);
            pallook16[c] += makecol32(((c >> 4) & 1) * 0x55, ((c >> 4) & 1) * 0x55, ((c >> 4) & 1) * 0x55);
            if ((c & 0x17) == 6)
                pallook16[c] = makecol32(0xaa, 0x55, 0);
        }
    }

    ega->pallook = pallook16;

    for (uint16_t c = 0; c < 256; c++) {
        ega->mda_attr_to_color_table[c][0][0] = ega->mda_attr_to_color_table[c][1][0] = ega->mda_attr_to_color_table[c][1][1] = 16;
        if (c & 8)
            ega->mda_attr_to_color_table[c][0][1] = 15 + 16;
        else
            ega->mda_attr_to_color_table[c][0][1] = 7 + 16;
    }
    ega->mda_attr_to_color_table[0x70][0][1] = 16;
    ega->mda_attr_to_color_table[0x70][0][0] = ega->mda_attr_to_color_table[0x70][1][0] = ega->mda_attr_to_color_table[0x70][1][1] = 16 + 15;
    ega->mda_attr_to_color_table[0xF0][0][1]                                                       = 16;
    ega->mda_attr_to_color_table[0xF0][0][0] = ega->mda_attr_to_color_table[0xF0][1][0] = ega->mda_attr_to_color_table[0xF0][1][1] = 16 + 15;
    ega->mda_attr_to_color_table[0x78][0][1]                                                       = 16 + 7;
    ega->mda_attr_to_color_table[0x78][0][0] = ega->mda_attr_to_color_table[0x78][1][0] = ega->mda_attr_to_color_table[0x78][1][1] = 16 + 15;
    ega->mda_attr_to_color_table[0xF8][0][1]                                                       = 16 + 7;
    ega->mda_attr_to_color_table[0xF8][0][0] = ega->mda_attr_to_color_table[0xF8][1][0] = ega->mda_attr_to_color_table[0xF8][1][1] = 16 + 15;
    ega->mda_attr_to_color_table[0x00][0][1] = ega->mda_attr_to_color_table[0x00][1][1] = 16;
    ega->mda_attr_to_color_table[0x08][0][1] = ega->mda_attr_to_color_table[0x08][1][1] = 16;
    ega->mda_attr_to_color_table[0x80][0][1] = ega->mda_attr_to_color_table[0x80][1][1] = 16;
    ega->mda_attr_to_color_table[0x88][0][1] = ega->mda_attr_to_color_table[0x88][1][1] = 16;

    egaswitches = monitor_type & 0xf;

    ega->vram_limit = 256 * 1024;
    ega->vrammask   = ega->vram_limit - 1;

    /* Color Plane Enable defaults to all four planes enabled. */
    ega->attrregs[0x12] = 0x0f;
    ega->plane_mask     = 0x0f;

    ega->miscout |= 0x22;
    ega->oddeven_page = 0;

    ega->seqregs[4] |= 2;
    ega->extvram = 1;

    update_overscan = 0;

    ega->crtc[0] = 63;
    ega->crtc[6] = 255;

    ega->render_override = NULL;

    timer_add(&ega->timer, ega_poll, ega, 1);
    if (ega_type == EGA_TYPE_COMPAQ)
        timer_add(&ega->dot_timer, ega_dot_poll, ega, 1);
}

void
ega_set_type(void *priv, uint32_t local)
{
    ega_t *ega = (ega_t *) priv;

    if ((local == EGA_IBM) || (local == EGA_ISKRA) || (local == EGA_TSENG))
        ega_type = EGA_TYPE_IBM;
    else if (local == EGA_COMPAQ)
        ega_type = EGA_TYPE_COMPAQ;
    else
        ega_type = EGA_TYPE_OTHER;

    ega->actual_type = local;
    ega->chipset = 0;

    switch (local) {
        default:
            break;
        case EGA_ATI800P:
            ega->chipset = 1;
            break;
    }
}

static void *
ega_standalone_init(const device_t *info)
{
    ega_t *ega = calloc(1, sizeof(ega_t));
    ega->monitor = video_monitor_pending;
    int    monitor_type;

    video_inform_card(&ega->timing, &timing_ega,
                      (info->local == EGA_IBM) ? VIDEO_FLAG_TYPE_SEC : VIDEO_FLAG_TYPE_SPECIAL,
                      ega->monitor);

    ega->monitor->mon_overscan_x = 16;
    ega->monitor->mon_overscan_y = 28;
    ega->x_add = 8;
    ega->y_add = 14;

    if ((info->local == EGA_IBM) || (info->local == EGA_ISKRA) || (info->local == EGA_TSENG))
        ega_type = EGA_TYPE_IBM;
    else if (info->local == EGA_COMPAQ)
        ega_type = EGA_TYPE_COMPAQ;
    else
        ega_type = EGA_TYPE_OTHER;

    ega->actual_type = info->local;
    ega->chipset = 0;

    switch (info->local) {
        default:
        case EGA_IBM:
            rom_init(&ega->bios_rom, BIOS_IBM_PATH,
                     0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            break;
        case EGA_COMPAQ:
            ega->ctl_mode = 0x21;
            rom_init(&ega->bios_rom, BIOS_CPQ_PATH,
                     0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            break;
        case EGA_SUPEREGA:
            rom_init(&ega->bios_rom, BIOS_SEGA_PATH,
                     0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            break;
        case EGA_ATI800P:
            rom_init(&ega->bios_rom, BIOS_ATIEGA800P_PATH,
                     0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            ega->chipset = 1;
            break;
        case EGA_ISKRA:
            rom_init_interleaved(&ega->bios_rom, BIOS_ISKRA_PATH,
                                 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            break;
        case EGA_TSENG:
            rom_init(&ega->bios_rom, BIOS_TSENG_PATH,
                     0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
            break;
    }

    if ((ega->bios_rom.rom[0x3ffe] == 0xaa) && (ega->bios_rom.rom[0x3fff] == 0x55)) {
        for (uint16_t c = 0; c < 0x2000; c++) {
            uint8_t temp                  = ega->bios_rom.rom[c];
            ega->bios_rom.rom[c]          = ega->bios_rom.rom[0x3fff - c];
            ega->bios_rom.rom[0x3fff - c] = temp;
        }
    }

    monitor_type = ega->chipset ? 0x09 : device_get_config_int("monitor_type");
    int switches = monitor_type & 0x0f;
    int is_mono = switches == 0x0b;
    if (info->local == EGA_IBM && ega->monitor != video_primary_monitor) {
        const int primary_type = video_get_primary_flags(machine, gfxcard[0]);
        switches = ega_secondary_switches(primary_type, monitor_type);
        is_mono = primary_type == VIDEO_FLAG_TYPE_CGA;
        if (is_mono && (monitor_type & 0x0f) != 0x0b)
            monitor_type = 0x0b | (DISPLAY_WHITE << 4);
    }
    ega_init(ega, monitor_type, is_mono);
    egaswitches = switches;

    ega->vram_limit = device_get_config_int("memory") * 1024;
    ega->vrammask   = ega->vram_limit - 1;

    mem_mapping_add(&ega->mapping, 0xa0000, 0x20000, ega_read, NULL, NULL, ega_write, NULL, NULL, NULL, MEM_MAPPING_EXTERNAL, ega);
    if (ega_type == EGA_TYPE_COMPAQ)
        mem_mapping_disable(&ega->mapping);
    uint16_t addr = 0x03a0;
#ifdef EGA_ALT_ADDR_SUPPORT
    if (ega_type == EGA_TYPE_IBM) {
        addr = device_get_config_hex16("base") - 0x0020;
        if (addr == 0x02a0)
            ega->alt_addr = 1;
    }
#endif
    io_sethandler(addr, 0x0040, ega_in, NULL, NULL, ega_out, NULL, NULL, ega);

    if (ega->chipset) {
        io_sethandler(0x01ce, 0x0002, ega_in, NULL, NULL, ega_out, NULL, NULL, ega);
        ega->eeprom = calloc(1, sizeof(ati_eeprom_t));
        ati_eeprom_load((ati_eeprom_t *) ega->eeprom, "egawonder800p.nvr", 0);
    } else if (info->local == EGA_COMPAQ) {
        io_sethandler(0x0084, 0x0001, ega_in, NULL, NULL, ega_out, NULL, NULL, ega);
        io_sethandler(0x07c6, 0x0001, ega_in, NULL, NULL, ega_out, NULL, NULL, ega);
        io_sethandler(0x0bc6, 0x0001, ega_in, NULL, NULL, ega_out, NULL, NULL, ega);
        io_sethandler(0x0fc6, 0x0001, ega_in, NULL, NULL, ega_out, NULL, NULL, ega);
    }

    return ega;
}

static int
ega_standalone_available(void)
{
    return rom_present(BIOS_IBM_PATH);
}

static int
cpqega_standalone_available(void)
{
    return rom_present(BIOS_CPQ_PATH);
}

static int
sega_standalone_available(void)
{
    return rom_present(BIOS_SEGA_PATH);
}

static int
atiega800p_standalone_available(void)
{
    return rom_present(BIOS_ATIEGA800P_PATH);
}

static int
iskra_ega_standalone_available(void)
{
    return rom_present("roms/video/ega/143-02.bin") && rom_present("roms/video/ega/143-03.bin");
}

static int
et2000_standalone_available(void)
{
    return rom_present(BIOS_TSENG_PATH);
}

static void *
ega_lightpen_init(UNUSED(const device_t *info))
{
    tablet_set_buttons(2);
    mouse_set_poll_ex(NULL, NULL);
    ega_luma_threshold   = device_get_config_int("luma_thresh") / 100.0f;
    ega_lightpen_enabled = 1;

    return (void *) 1;
}

static void
ega_lightpen_close(UNUSED(void *priv))
{
    ega_lightpen_enabled = false;
}

static const device_config_t ega_lightpen_config[] = {
  // clang-format off
    {
        .name           = "luma_thresh",
        .description    = "Luminance threshold (%)",
        .type           = CONFIG_SPINNER,
        .default_string = NULL,
        .default_int    = 12,
        .file_filter    = NULL,
        .spinner        = { .min = 0, .max = 100, .step = 1 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

static void
ega_close(void *priv)
{
    ega_t *ega = (ega_t *) priv;

    if (ega->eeprom)
        free(ega->eeprom);
    free(ega->vram);
    free(ega);
}

static void
ega_speed_changed(void *priv)
{
    ega_t *ega = (ega_t *) priv;

    ega_recalctimings(ega);
}

/* SW1 SW2 SW3 SW4
   OFF OFF  ON OFF  Monochrome                      (5151) 1011 0x0B
    ON OFF OFF  ON  Color 40x25                     (5153) 0110 0x06
   OFF OFF OFF  ON  Color 80x25                     (5153) 0111 0x07
    ON  ON  ON OFF  Enhanced Color - Normal Mode    (5154) 1000 0x08
   OFF  ON  ON OFF  Enhanced Color - Enhanced Mode  (5154) 1001 0x09

   0 = Switch closed (ON);
   1 = Switch open   (OFF). */
static const device_config_t ega_ibm_config[] = {
  // clang-format off
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 256,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description =  "32 KB", .value =  32 },
            { .description =  "64 KB", .value =  64 },
            { .description = "128 KB", .value = 128 },
            { .description = "256 KB", .value = 256 },
            { .description = ""                     }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "monitor_type",
        .description    = "Monitor type",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 9,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Monochrome (5151/MDA) (white)",             .value = 0x0B | (DISPLAY_WHITE << 4) },
            { .description = "Monochrome (5151/MDA) (green)",             .value = 0x0B | (DISPLAY_GREEN << 4) },
            { .description = "Monochrome (5151/MDA) (amber)",             .value = 0x0B | (DISPLAY_AMBER << 4) },
            { .description = "Color 40x25 (5153/CGA)",                    .value = 0x06                        },
            { .description = "Color 80x25 (5153/CGA)",                    .value = 0x07                        },
            { .description = "Enhanced Color - Normal Mode (5154/ECD)",   .value = 0x08                        },
            { .description = "Enhanced Color - Enhanced Mode (5154/ECD)", .value = 0x09                        },
            { .description = ""                                                                                }
        },
        .bios           = { { 0 } }
    },
#ifdef EGA_ALT_ADDR_SUPPORT
    {
        .name           = "base",
        .description    = "Address",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x03a0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "0x3C0", .value = 0x03a0 },
            { .description = "0x2C0", .value = 0x02a0 },
            { .description = ""                       }
        },
        .bios           = { { 0 } }
    },
#endif
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

static const device_config_t ega_config[] = {
  // clang-format off
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 256,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description =  "32 KB", .value =  32 },
            { .description =  "64 KB", .value =  64 },
            { .description = "128 KB", .value = 128 },
            { .description = "256 KB", .value = 256 },
            { .description = ""                     }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "monitor_type",
        .description    = "Monitor type",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 9,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Monochrome (5151/MDA) (white)",             .value = 0x0B | (DISPLAY_WHITE << 4) },
            { .description = "Monochrome (5151/MDA) (green)",             .value = 0x0B | (DISPLAY_GREEN << 4) },
            { .description = "Monochrome (5151/MDA) (amber)",             .value = 0x0B | (DISPLAY_AMBER << 4) },
            { .description = "Color 40x25 (5153/CGA)",                    .value = 0x06                        },
            { .description = "Color 80x25 (5153/CGA)",                    .value = 0x07                        },
            { .description = "Enhanced Color - Normal Mode (5154/ECD)",   .value = 0x08                        },
            { .description = "Enhanced Color - Enhanced Mode (5154/ECD)", .value = 0x09                        },
            { .description = ""                                                                                }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

static const device_config_t atiega800p_config[] = {
  // clang-format off
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 256,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description =  "32 KB", .value =  32 },
            { .description =  "64 KB", .value =  64 },
            { .description = "128 KB", .value = 128 },
            { .description = "256 KB", .value = 256 },
            { .description = ""                     }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

const device_t ega_device = {
    .name          = "IBM EGA",
    .internal_name = "ega",
    .flags         = DEVICE_ISA,
    .local         = EGA_IBM,
    .init          = ega_standalone_init,
    .close         = ega_close,
    .reset         = NULL,
    .available     = ega_standalone_available,
    .speed_changed = ega_speed_changed,
    .force_redraw  = NULL,
    .config        = ega_ibm_config
};

const device_t mouse_ega_lightpen_device = {
    .name          = "EGA lightpen",
    .internal_name = "ega_lightpen",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = ega_lightpen_init,
    .close         = ega_lightpen_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = ega_lightpen_config
};

const device_t cpqega_device = {
    .name          = "Compaq EGA",
    .internal_name = "compaq_ega",
    .flags         = DEVICE_ISA,
    .local         = EGA_COMPAQ,
    .init          = ega_standalone_init,
    .close         = ega_close,
    .reset         = NULL,
    .available     = cpqega_standalone_available,
    .speed_changed = ega_speed_changed,
    .force_redraw  = NULL,
    .config        = ega_config
};

const device_t sega_device = {
    .name          = "Chips & Technologies SuperEGA",
    .internal_name = "superega",
    .flags         = DEVICE_ISA,
    .local         = EGA_SUPEREGA,
    .init          = ega_standalone_init,
    .close         = ega_close,
    .reset         = NULL,
    .available     = sega_standalone_available,
    .speed_changed = ega_speed_changed,
    .force_redraw  = NULL,
    .config        = ega_config
};

const device_t atiega800p_device = {
    .name          = "ATI EGA Wonder 800+",
    .internal_name = "egawonder800p",
    .flags         = DEVICE_ISA,
    .local         = EGA_ATI800P,
    .init          = ega_standalone_init,
    .close         = ega_close,
    .reset         = NULL,
    .available     = atiega800p_standalone_available,
    .speed_changed = ega_speed_changed,
    .force_redraw  = NULL,
    .config        = atiega800p_config
};

const device_t iskra_ega_device = {
    .name          = "Iskra EGA (Cyrillic ROM)",
    .internal_name = "iskra_ega",
    .flags         = DEVICE_ISA,
    .local         = EGA_ISKRA,
    .init          = ega_standalone_init,
    .close         = ega_close,
    .reset         = NULL,
    .available     = iskra_ega_standalone_available,
    .speed_changed = ega_speed_changed,
    .force_redraw  = NULL,
    .config        = ega_config
};

const device_t et2000_device = {
    .name          = "Tseng Labs ET2000",
    .internal_name = "et2000",
    .flags         = DEVICE_ISA,
    .local         = EGA_TSENG,
    .init          = ega_standalone_init,
    .close         = ega_close,
    .reset         = NULL,
    .available     = et2000_standalone_available,
    .speed_changed = ega_speed_changed,
    .force_redraw  = NULL,
    .config        = ega_config
};
