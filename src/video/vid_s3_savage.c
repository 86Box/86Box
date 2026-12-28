/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          S3 Savage4 (86C397/86C398) emulation.
 *
 *          VGA core with the S3 extended CRTC/sequencer registers,
 *          banked and linear frame buffer, new MMIO (PCI BAR 0, 512 KB),
 *          hardware cursor, streams processor (primary stream), and the
 *          Burst Command Interface (BCI) graphics engine.
 *
 *          The register layout follows the S3 Savage4 hardware reference
 *          (DB046, April 1999) and the behaviour that the X.Org savage
 *          driver, the Linux savagefb driver and the Linux savage DRM
 *          driver rely on.
 *
 * Authors: Felipe Andrade Allemand Borges
 *
 *          Copyright 2026 Felipe Andrade Allemand Borges.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <stdbool.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/io.h>
#include <86box/timer.h>
#include <86box/dma.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/rom.h>
#include <86box/device.h>
#include <86box/plat.h>
#include <86box/video.h>
#include <86box/i2c.h>
#include <86box/vid_ddc.h>
#include <86box/vid_svga.h>
#include <86box/vid_svga_render.h>
#include <86box/vid_s3_savage.h>

#define ROM_SAVAGE4           "roms/video/s3savage/savage4.rom"
#define ROM_STEALTHIII_S540   "roms/video/s3savage/stealthiii.rom"

/* Board variants */
enum {
    SAVAGE4_GENERIC = 0,
    SAVAGE4_STEALTHIII_S540
};

/* Status word idle values, with the FIFO count zero.
   MM48C00 (STATUS_WORD0): idle bits 30/28/27/26/25, as in the shadow status
   word 0. The S3 Windows 9x/ME VxD (S3VDD8.VXD, on PBT_APMQUERYSUSPEND)
   waits for this register to read exactly 5E000000h, and the S3 Windows
   3.x driver polls bit 27.
   MM48C60 (ALT_STATUS_WORD0): the same idle bits shifted right by 4 (bits
   26/24/23/22/21), which the S3 Windows 9x/ME/2000 drivers, X.Org and Linux
   poll. Bit 27 must stay clear here: the S3 Windows 2000 driver reads it as
   busy (DirectDraw GetFlipStatus/GetBltStatus return DDERR_WASSTILLDRAWING
   while it is set).
   Bit 19 (the Savage3D idle bit) must stay clear in both: on the Savage4 it
   is part of the FIFO count, and the Windows 2000 driver hangs at startup
   waiting for (ALT_STATUS_WORD0 & 05FFFFFFh) == 05E00000h. */
#define SAVAGE_IDLE_STATUS     0x5e000000
#define SAVAGE_ALT_IDLE_STATUS 0x05e00000

#ifdef ENABLE_S3_SAVAGE_LOG
int s3_savage_do_log = ENABLE_S3_SAVAGE_LOG;

static void
s3_savage_log(const char *fmt, ...)
{
    va_list ap;

    if (s3_savage_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define s3_savage_log(fmt, ...)
#endif

/* Subsystem status/control (MM8504) interrupt bits. */
#define INT_VSY      (1 << 0)
#define INT_3D_DONE  (1 << 1)
#define INT_FIFO_OVF (1 << 2)
#define INT_FIFO_EMP (1 << 3)
#define INT_HOST_DN  (1 << 4)
#define INT_BCI      (1 << 5)
#define INT_3DF_EMP  (1 << 6)
#define INT_MASK     0x7f

#define SERIAL_PORT_SCW (1 << 0)
#define SERIAL_PORT_SDW (1 << 1)
#define SERIAL_PORT_SCR (1 << 2)
#define SERIAL_PORT_SDR (1 << 3)

static video_timings_t timing_savage4_pci = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 3, .read_b = 20, .read_w = 20, .read_l = 35 };
static video_timings_t timing_savage4_agp = { .type = VIDEO_AGP, .write_b = 2, .write_w = 2, .write_l = 3, .read_b = 20, .read_w = 20, .read_l = 35 };

static void s3_savage_updatemapping(savage_t *dev);
static void s3_savage_recalctimings(svga_t *svga);
static void s3_savage_out(uint16_t addr, uint8_t val, void *priv);
static uint8_t s3_savage_in(uint16_t addr, void *priv);

/* ------------------------------------------------------------------ */
/* Interrupts                                                          */
/* ------------------------------------------------------------------ */

void
s3_savage_update_irqs(savage_t *dev)
{
    if ((dev->svga.crtc[0x32] & 0x10) &&
        ((dev->subsys_stat & dev->subsys_cntl & INT_MASK) || svga_vert_int_active(&dev->svga)))
        pci_set_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
    else
        pci_clear_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
}

static void
s3_savage_vert_int_update(svga_t *svga)
{
    s3_savage_update_irqs((savage_t *) svga->priv);
}

static void
s3_savage_vblank_start(svga_t *svga)
{
    savage_t *dev = (savage_t *) svga->priv;

    dev->vblank_count++;
    s3_savage_streams_vblank(dev);
    s3_savage_engine_vblank(dev);
    dev->subsys_stat |= INT_VSY;
    s3_savage_update_irqs(dev);
}

/* ------------------------------------------------------------------ */
/* DDC (serial port at CRA0 and MMFF20)                                */
/* ------------------------------------------------------------------ */

static void
s3_savage_serial_write_port(void *i2c, uint8_t *reg, uint8_t val)
{
    *reg = val & ~(SERIAL_PORT_SCR | SERIAL_PORT_SDR);
    if (*reg & 0x10)
        i2c_gpio_set(i2c, !!(*reg & SERIAL_PORT_SCW), !!(*reg & SERIAL_PORT_SDW));
    else
        i2c_gpio_set(i2c, 1, 1);
}

static uint8_t
s3_savage_serial_read_port(void *i2c, uint8_t reg)
{
    uint8_t ret = reg;

    if (ret & 0x10) {
        if (i2c_gpio_get_scl(i2c) && (ret & SERIAL_PORT_SCW))
            ret |= SERIAL_PORT_SCR;
        if (i2c_gpio_get_sda(i2c) && (ret & SERIAL_PORT_SDW))
            ret |= SERIAL_PORT_SDR;
    }
    return ret;
}

/* CRA0/MMFF20 is the flat panel serial bus (nothing attached); CRB1 is the
   DDC2 monitor bus on revision 2+ parts, as the BIOS and Linux expect. */
static void
s3_savage_serial_write(savage_t *dev, uint8_t val)
{
    s3_savage_serial_write_port(dev->i2c_fp, &dev->serialport, val);
}

static uint8_t
s3_savage_serial_read(savage_t *dev)
{
    return s3_savage_serial_read_port(dev->i2c_fp, dev->serialport);
}

/* ------------------------------------------------------------------ */
/* Banking                                                             */
/* ------------------------------------------------------------------ */

static void
s3_savage_update_bank(savage_t *dev)
{
    svga_t  *svga = &dev->svga;
    uint32_t bank;

    if (svga->crtc[0x31] & 0x01)
        bank = svga->crtc[0x6a] | ((svga->crtc[0x92] & 0x20) << 3); /* 64K units, up to 32 MB */
    else
        bank = (svga->crtc[0x35] & 0x0f) | ((svga->crtc[0x51] & 0x0c) << 2);

    if (svga->chain4 || (svga->crtc[0x31] & 0x01))
        svga->write_bank = svga->read_bank = bank << 16;
    else
        svga->write_bank = svga->read_bank = bank << 14;

    /* Enhanced mode (CR66 bit 0) and the enhanced memory mapping (CR31
       bit 3) make the A0000 window a linear view of display memory,
       independent of the VGA plane logic. */
    svga->fb_only = !!((svga->crtc[0x66] & 0x01) || (svga->crtc[0x31] & 0x08));
}

/* ------------------------------------------------------------------ */
/* Power management                                                    */
/* ------------------------------------------------------------------ */

/* DPMS: SR0D bits 4/6 turn the sync signals off (X.Org, the BIOS), CR56
   bits 1/2 do the same through the CRTC. Entering DPMS blanks the monitor's
   buffer (svga_recalctimings()); leaving it has to redraw every line, not
   just the lines whose video memory changed in the meantime, or the screen
   comes back black with only freshly drawn areas (the cursor's rows,
   repainted windows) showing. */
static int
s3_savage_update_dpms(savage_t *dev)
{
    svga_t *svga = &dev->svga;
    int     dpms = (svga->seqregs[0x0d] & 0x50) || (svga->crtc[0x56] & 0x06);

    if (dpms == svga->dpms)
        return 0;
    svga->dpms       = dpms;
    svga->fullchange = svga->monitor->mon_changeframecount;
    svga_recalctimings(svga);
    return 1;
}

/* Hardware cursor registers changed. The VGA core redraws the lines the
   cursor was on in the last frame through the pages of their linear
   addresses; a tiled display line lies elsewhere, in its row of tiles, so
   mark the tile rows under the cursor as it was last displayed. */
static void
s3_savage_cursor_changed(savage_t *dev)
{
    svga_t  *svga  = &dev->svga;
    uint32_t tiles = dev->disp_tile_width ? dev->disp_tile_width : 1;
    uint32_t base  = svga->memaddr_latch << 2;
    int      y0    = svga->hwcursor_latch.y;
    int      y1    = y0 + 64;

    if (!dev->disp_tile_bpb)
        return;
    if (y0 < 0)
        y0 = 0;
    for (int ty = y0 >> 4; ty <= ((y1 - 1) >> 4); ty++) {
        uint32_t row = base + (((uint32_t) ty * tiles) << 11);

        for (uint32_t o = 0; o < (tiles << 11); o += 0x1000)
            svga->changedvram[((row + o) & dev->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
        svga->changedvram[((row + (tiles << 11) - 1) & dev->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
    }
}

/* CRTC registers that neither the VGA core nor s3_savage_recalctimings()
   read: writing them needs no new timings and no full redraw. */
static inline int
s3_savage_crtc_no_timing(int reg)
{
    switch (reg) {
        case 0x32:
        case 0x35:
        case 0x38:
        case 0x39:
        case 0x40:
        case 0x45 ... 0x4f:
        case 0x53:
        case 0x58 ... 0x5a:
        case 0x6a:
        case 0x92:
        case 0xa0:
        case 0xb1:
            return 1;
        default:
            return 0;
    }
}

/* ------------------------------------------------------------------ */
/* I/O ports                                                           */
/* ------------------------------------------------------------------ */

static void
s3_savage_out(uint16_t addr, uint8_t val, void *priv)
{
    savage_t *dev  = (savage_t *) priv;
    svga_t   *svga = &dev->svga;
    uint8_t   old;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c2:
            svga_out(addr, val, svga);
            /* The I/O base follows MISC bit 0; re-register the mono ports. */
            return;

        case 0x3c3:
            dev->vga_enable = val & 1;
            return;

        case 0x3c5:
            if (svga->seqaddr >= 0x09) {
                if ((svga->seqregs[0x08] & 0x0f) != 0x06)
                    return;
                old                          = svga->seqregs[svga->seqaddr];
                svga->seqregs[svga->seqaddr] = val;
                s3_savage_log("Savage4: SR%02X = %02X (%04X:%04X)\n", svga->seqaddr, val, CS, cpu_state.pc);
                switch (svga->seqaddr) {
                    case 0x0d:
                        s3_savage_update_dpms(dev);
                        break;
                    case 0x10 ... 0x13:
                    case 0x15:
                    case 0x18:
                    case 0x1b:
                    case 0x29:
                        if (old != val)
                            svga_recalctimings(svga);
                        break;
                    default:
                        break;
                }
                return;
            }
            if (svga->seqaddr == 0x08) {
                svga->seqregs[0x08] = val;
                return;
            }
            if (svga->seqaddr == 0x04) {
                svga_out(addr, val, svga);
                s3_savage_update_bank(dev);
                return;
            }
            break;

        case 0x3d4:
            svga->crtcreg = val;
            return;

        case 0x3d5:
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            if ((svga->crtcreg >= 0x20) && (svga->crtcreg < 0x40) && (svga->crtcreg != 0x38) &&
                (svga->crtcreg != 0x39) && ((svga->crtc[0x38] & 0xcc) != 0x48))
                return;
            if ((svga->crtcreg >= 0x40) && ((svga->crtc[0x39] & 0xe0) != 0xa0))
                return;
            /* Read-only: chip ID, revision, strapping reads. */
            if ((svga->crtcreg >= 0x2d) && (svga->crtcreg <= 0x30))
                return;

            old                       = svga->crtc[svga->crtcreg];
            svga->crtc[svga->crtcreg] = val;
            s3_savage_log("Savage4: CR%02X = %02X (%04X:%04X)\n", svga->crtcreg, val, CS, cpu_state.pc);

            switch (svga->crtcreg) {
                case 0x11:
                    svga_vert_int_crtc_write(svga);
                    if ((val & ~0x30) == (old & ~0x30))
                        old = val;
                    break;

                case 0x31:
                case 0x35:
                case 0x6a:
                case 0x92:
                    s3_savage_update_bank(dev);
                    s3_savage_updatemapping(dev);
                    break;
                case 0x51:
                    if (val & 0x80) {
                        dev->streams.erl_pri_pending = 1;
                        dev->streams.erl_sec_pending = 1;
                        svga->crtc[0x51] &= ~0x80;
                        val &= ~0x80; /* do not trigger svga_recalctimings solely for ERL strobe */
                    }
                    s3_savage_update_bank(dev);
                    break;

                case 0x32:
                    s3_savage_update_irqs(dev);
                    break;

                case 0x3a:
                    if (val & 0x10)
                        svga->gdcreg[5] |= 0x40;
                    break;

                case 0x45:
                    svga->hwcursor.ena = val & 1;
                    if (old != val)
                        s3_savage_cursor_changed(dev);
                    break;
                case 0x46 ... 0x49:
                case 0x4c ... 0x4f:
                    if (old != val)
                        s3_savage_cursor_changed(dev);
                    svga->hwcursor.x    = ((svga->crtc[0x46] << 8) | svga->crtc[0x47]) & 0x7ff;
                    svga->hwcursor.y    = ((svga->crtc[0x48] << 8) | svga->crtc[0x49]) & 0x7ff;
                    svga->hwcursor.xoff = svga->crtc[0x4e] & 0x3f;
                    svga->hwcursor.yoff = svga->crtc[0x4f] & 0x3f;
                    svga->hwcursor.addr = ((((svga->crtc[0x4c] << 8) | svga->crtc[0x4d]) & 0x7fff) * 1024) +
                                          (svga->hwcursor.yoff * 16);
                    break;

                case 0x4a:
                    dev->hwc_fg_col = (dev->hwc_fg_col & ~(0xff << (dev->hwc_fg_pos * 8))) |
                                      (val << (dev->hwc_fg_pos * 8));
                    if (dev->hwc_fg_pos < 3)
                        dev->hwc_fg_pos++;
                    dev->hwc_fg_n = dev->hwc_fg_pos;
                    break;
                case 0x4b:
                    dev->hwc_bg_col = (dev->hwc_bg_col & ~(0xff << (dev->hwc_bg_pos * 8))) |
                                      (val << (dev->hwc_bg_pos * 8));
                    if (dev->hwc_bg_pos < 3)
                        dev->hwc_bg_pos++;
                    dev->hwc_bg_n = dev->hwc_bg_pos;
                    break;

                case 0x53:
                case 0x58:
                    s3_savage_updatemapping(dev);
                    break;
                case 0x59:
                case 0x5a:
                    /* Legacy linear window address: aliases PCI BAR 1. */
                    dev->linear_base = (svga->crtc[0x59] << 24) & 0xf8000000;
                    s3_savage_updatemapping(dev);
                    break;

                case 0x56:
                    /* A DPMS change already recalculated the timings. */
                    if (s3_savage_update_dpms(dev))
                        return;
                    break;

                case 0x5c:
                    break;

                case 0x40:
                    s3_savage_legacy_io_set(dev, val & 1);
                    break;

                case 0x66:
                    if ((val & 0x02) && !(old & 0x02))
                        s3_savage_engine_reset(dev);
                    s3_savage_update_bank(dev);
                    break;

                case 0x67:
                    switch (val >> 4) {
                        case 0x02:
                        case 0x03:
                            svga->bpp = 15;
                            break;
                        case 0x04:
                        case 0x05:
                            svga->bpp = 16;
                            break;
                        case 0x07:
                            svga->bpp = 24;
                            break;
                        case 0x0d:
                            svga->bpp = 32;
                            break;
                        default:
                            svga->bpp = 8;
                            break;
                    }
                    break;

                case 0x69:
                    /* Recalculated below when it changes. */
                    break;

                case 0xa0:
                    s3_savage_serial_write(dev, val);
                    break;
                case 0xb1:
                    s3_savage_serial_write_port(dev->i2c, &dev->serialport2, val);
                    break;

                default:
                    break;
            }

            if ((old != val) && !s3_savage_crtc_no_timing(svga->crtcreg)) {
                if ((svga->crtcreg < 0xe) || (svga->crtcreg > 0x10)) {
                    if ((svga->crtcreg == 0xc) || (svga->crtcreg == 0xd)) {
                        svga->fullchange    = 3;
                        svga->memaddr_latch = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) +
                                              ((svga->crtc[8] & 0x60) >> 5);
                        svga->memaddr_latch |= ((svga->crtc[0x69] & 0x7f) << 16);
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
            }
            return;

        default:
            break;
    }

    svga_out(addr, val, svga);
}

static uint8_t
s3_savage_in(uint16_t addr, void *priv)
{
    savage_t *dev  = (savage_t *) priv;
    svga_t   *svga = &dev->svga;
    uint8_t   ret;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c1:
            if (svga->attraddr > 0x14)
                ret = 0xff;
            else
                ret = svga_in(addr, svga);
            break;

        case 0x3c2:
            /* Monitor sense: report an attached monitor. */
            if ((svga->vgapal[0].r + svga->vgapal[0].g + svga->vgapal[0].b) >= 0x4e)
                ret = 0;
            else
                ret = 0x10;
            if (svga->vert_int)
                ret |= 0x80;
            break;

        case 0x3c3:
            ret = dev->vga_enable;
            break;

        case 0x3c5:
            if (svga->seqaddr >= 0x08)
                ret = svga->seqregs[svga->seqaddr];
            else if (svga->seqaddr <= 4)
                ret = svga_in(addr, svga);
            else
                ret = 0xff;
            break;

        case 0x3d4:
            ret = svga->crtcreg;
            break;

        case 0x3d5:
            switch (svga->crtcreg) {
                case 0x2d:
                    ret = dev->id_high;
                    break;
                case 0x2e:
                    ret = dev->id_low;
                    break;
                case 0x2f:
                    ret = dev->revision;
                    break;
                case 0x30:
                    ret = 0xe1; /* Extended chip ID: Savage family */
                    break;
                case 0x45:
                    dev->hwc_fg_pos = 0;
                    dev->hwc_bg_pos = 0;
                    ret             = svga->crtc[0x45];
                    break;
                case 0xa0:
                    ret = s3_savage_serial_read(dev);
                    break;
                case 0xb1:
                    ret = s3_savage_serial_read_port(dev->i2c, dev->serialport2);
                    break;
                default:
                    ret = svga->crtc[svga->crtcreg];
                    break;
            }
            break;

        default:
            ret = svga_in(addr, svga);
            break;
    }

    return ret;
}

/* ------------------------------------------------------------------ */
/* Timings                                                             */
/* ------------------------------------------------------------------ */

/* Tiled scanout: 2 KB tiles of 128 bytes x 16 lines, in the same layout as
   the graphics engines and the tiled apertures. The layout comes from
   s3_savage_display_tiling().

   A display line lies inside one row of tiles, so it is redrawn only when
   a page of that tile row changed (or the whole screen must be redrawn, or
   the cursor or overlay is on the line: the VGA core marks the pages of
   the linear address for those, which do not cover a tiled line).

   Within a tile row, a line is the same row of every subtile: subtiles are
   32 * bpb bytes apart and tiles 2 KB apart, and the four pixels of a
   subtile row are contiguous. The line is walked four pixels at a time with
   that stride; only a run of four that wraps at the end of video memory
   goes pixel by pixel. */

/* svga_lookup_lut_ram() with the gamma LUT on, without the call. */
static inline uint32_t
s3_savage_lut(const svga_t *svga, uint32_t val)
{
    uint8_t r = getcolr(svga->pallook[getcolr(val)]);
    uint8_t g = getcolg(svga->pallook[getcolg(val)]);
    uint8_t b = getcolb(svga->pallook[getcolb(val)]);

    return makecol32(r, g, b) | (val & 0xff000000);
}

static void
s3_savage_render_tiled(svga_t *svga)
{
    savage_t       *dev   = (savage_t *) svga->priv;
    int             bpb   = dev->disp_tile_bpb;
    uint32_t        tiles = dev->disp_tile_width;
    uint32_t        mask  = dev->vram_mask;
    uint32_t        base  = svga->memaddr_latch << 2;
    uint32_t        pitch = svga->rowoffset << 3;
    int             y;
    const uint8_t  *vram  = svga->vram;
    uint32_t       *p;
    int             dblx  = dev->disp_tile_dblx;
    int             hdisp = dblx ? (svga->hdisp >> 1) : svga->hdisp;
    int             sh    = (bpb == 4) ? 2 : 1;
    int             gsh   = 5 - sh;              /* log2 of the runs of four per tile */
    uint32_t        gmsk  = (1u << gsh) - 1;
    uint32_t        lim   = mask - (4u << sh) + 1; /* last run start without a wrap */
    uint32_t        rowb;
    int             lut   = svga->lut_map;

    /* The frame a page flip brought up starts to show: the triangles
       queued before the flip must be drawn by now (normally they are). */
    if (dev->flip_sync_pending) {
        dev->flip_sync_pending = 0;
        s3_savage_3d_wait_job(dev, dev->flip_sync_job);
    }

    if (((svga->displine + svga->y_add) < 0) || (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;
    if (!tiles)
        tiles = 1;

    /* The surface row is the CRTC row counter, not the scanline: in the
       double-scanned modes (400x300 is 600 scanlines, CR09 bit 7 or a row
       scan count of 1) each row is shown on two scanlines. The row address
       advances one CRTC offset per row from the display start. */
    y = (int) (((svga->memaddr_backup - base) & mask) / (pitch ? pitch : 1));

    if (!svga->fullchange && !svga->hwcursor_on && !svga->dac_hwcursor_on && !svga->overlay_on) {
        uint32_t row     = base + (((uint32_t) (y >> 4) * tiles) << 11);
        uint32_t row_len = tiles << 11;
        int      changed = svga->changedvram[((row + row_len - 1) & mask) >> 12];

        for (uint32_t o = 0; !changed && (o < row_len); o += 0x1000)
            changed = svga->changedvram[((row + o) & mask) >> 12];
        if (!changed)
            return;
    }

    p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];
    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    /* Start of this line in the first tile of its row: subtile row
       (y & 15) >> 3 (1 KB in), pixel row y & 7 within it. */
    rowb = base + (((uint32_t) (y >> 4) * tiles) << 11) + (((uint32_t) (y & 15) >> 3) << 10) +
           ((uint32_t) (y & 7) << (2 + sh));

    {
        int      h4      = hdisp & ~3;
        uint32_t g_last  = (hdisp > 0) ? (uint32_t) ((hdisp - 1) >> 2) : 0;
        uint32_t max_off = ((g_last >> gsh) << 11) + ((g_last & gmsk) << (2 + sh));
        int      no_wrap = (hdisp > 0) && (rowb <= lim) && (max_off <= (lim - rowb));

        if (bpb == 4) {
            if (no_wrap && !lut) {
                for (int x = 0, g = 0; x < h4; x += 4, g++) {
                    uint32_t        a = rowb + (((uint32_t) g >> gsh) << 11) + (((uint32_t) g & gmsk) << 7);
                    const uint32_t *s = (const uint32_t *) &vram[a];

                    p[x]     = s[0] & 0xffffff;
                    p[x + 1] = s[1] & 0xffffff;
                    p[x + 2] = s[2] & 0xffffff;
                    p[x + 3] = s[3] & 0xffffff;
                }
                if (h4 < hdisp) {
                    uint32_t        a = rowb + (((uint32_t) (h4 >> 2) >> gsh) << 11) + (((uint32_t) (h4 >> 2) & gmsk) << 7);
                    const uint32_t *s = (const uint32_t *) &vram[a];

                    for (int i = 0; i < (hdisp - h4); i++)
                        p[h4 + i] = s[i] & 0xffffff;
                }
            } else if (lut) {
                for (int x = 0, g = 0; x < hdisp; x += 4, g++) {
                    uint32_t a = (rowb + (((uint32_t) g >> gsh) << 11) + (((uint32_t) g & gmsk) << 7)) & mask;
                    int      n = ((hdisp - x) < 4) ? (hdisp - x) : 4;

                    if (a <= lim) {
                        const uint32_t *s = (const uint32_t *) &vram[a];

                        for (int i = 0; i < n; i++)
                            p[x + i] = s3_savage_lut(svga, s[i] & 0xffffff);
                    } else {
                        for (int i = 0; i < n; i++)
                            p[x + i] = svga_lookup_lut_ram(svga, *(const uint32_t *) &vram[(a + (i << 2)) & mask] & 0xffffff);
                    }
                }
            } else {
                for (int x = 0, g = 0; x < hdisp; x += 4, g++) {
                    uint32_t a = (rowb + (((uint32_t) g >> gsh) << 11) + (((uint32_t) g & gmsk) << 7)) & mask;
                    int      n = ((hdisp - x) < 4) ? (hdisp - x) : 4;

                    if (a <= lim) {
                        const uint32_t *s = (const uint32_t *) &vram[a];

                        for (int i = 0; i < n; i++)
                            p[x + i] = s[i] & 0xffffff;
                    } else {
                        for (int i = 0; i < n; i++)
                            p[x + i] = *(const uint32_t *) &vram[(a + (i << 2)) & mask] & 0xffffff;
                    }
                }
            }
        } else {
            const uint32_t *conv = (svga->bpp == 15) ? video_15to32 : video_16to32;
            uint32_t        cm   = (svga->bpp == 15) ? 0x7fff : 0xffff;

            if (no_wrap && !lut) {
                for (int x = 0, g = 0; x < h4; x += 4, g++) {
                    uint32_t        a = (rowb + (((uint32_t) g >> gsh) << 11) + (((uint32_t) g & gmsk) << 6)) & ~1u;
                    const uint16_t *s = (const uint16_t *) &vram[a];

                    p[x]     = conv[s[0] & cm];
                    p[x + 1] = conv[s[1] & cm];
                    p[x + 2] = conv[s[2] & cm];
                    p[x + 3] = conv[s[3] & cm];
                }
                if (h4 < hdisp) {
                    uint32_t        a = (rowb + (((uint32_t) (h4 >> 2) >> gsh) << 11) + (((uint32_t) (h4 >> 2) & gmsk) << 6)) & ~1u;
                    const uint16_t *s = (const uint16_t *) &vram[a];

                    for (int i = 0; i < (hdisp - h4); i++)
                        p[h4 + i] = conv[s[i] & cm];
                }
            } else if (lut) {
                for (int x = 0, g = 0; x < hdisp; x += 4, g++) {
                    uint32_t a = (rowb + (((uint32_t) g >> gsh) << 11) + (((uint32_t) g & gmsk) << 6)) & mask & ~1;
                    int      n = ((hdisp - x) < 4) ? (hdisp - x) : 4;

                    if (a <= lim) {
                        const uint16_t *s = (const uint16_t *) &vram[a];

                        for (int i = 0; i < n; i++)
                            p[x + i] = s3_savage_lut(svga, conv[s[i] & cm]);
                    } else {
                        for (int i = 0; i < n; i++)
                            p[x + i] = svga_lookup_lut_ram(svga, conv[*(const uint16_t *) &vram[(a + (i << 1)) & mask] & cm]);
                    }
                }
            } else {
                for (int x = 0, g = 0; x < hdisp; x += 4, g++) {
                    uint32_t a = (rowb + (((uint32_t) g >> gsh) << 11) + (((uint32_t) g & gmsk) << 6)) & mask & ~1;
                    int      n = ((hdisp - x) < 4) ? (hdisp - x) : 4;

                    if (a <= lim) {
                        const uint16_t *s = (const uint16_t *) &vram[a];

                        for (int i = 0; i < n; i++)
                            p[x + i] = conv[s[i] & cm];
                    } else {
                        for (int i = 0; i < n; i++)
                            p[x + i] = conv[*(const uint16_t *) &vram[(a + (i << 1)) & mask] & cm];
                    }
                }
            }
        }
    }

    /* Spread the line out to twice its width, from the right end in. */
    if (dblx) {
        for (int x = hdisp - 1; x >= 0; x--)
            p[(x << 1) + 1] = p[x << 1] = p[x];
    }
}

/* Whether the primary stream (CR69 bit 7) scans out a tiled surface, and its
   layout. Two ways to say so:
   - MM81C8 bits 31:30 = 10b (16 bpp tiles) or 11b (32 bpp tiles), the
     width in tiles in bits 29:24 and the stride in bytes in bits 12:0 (S3's
     Windows 9x driver; X.Org on the MX). The width is what counts: after a
     DPMS off/on the Windows 9x/ME driver resets the mode through its VBE
     path, which writes the unpadded stride (1600 bytes at 800x600x16, 12.5
     tiles) with the rounded-up width (13 tiles); the stride alone is only
     a fallback when the width field is zero;
   - a tiled surface register (MM48C40-MM48C50: bits 31:30 depth, 25:20
     width in tiles, 12:0 base in 8 KB units) of the display depth that
     covers the display start. The Windows 2000 drivers (S3's 5.12.01.8011
     and the one in Windows 2000) only set tiled surface 0 and leave
     MM81C0-MM81C8 at zero; the Windows 9x driver sets both, with the same
     width and depth. */
static void
s3_savage_display_tiling(savage_t *dev)
{
    svga_t  *svga  = &dev->svga;
    uint32_t start = (svga->memaddr_latch << 2) & dev->vram_mask;
    uint32_t best  = 0;
    int      bpb   = 0;

    dev->disp_tile_bpb   = 0;
    dev->disp_tile_width = 0;

    if (!(svga->crtc[0x69] & 0x80) || svga->lowres)
        return;

    if (dev->streams.pri_stride & 0x80000000) {
        dev->disp_tile_bpb   = (dev->streams.pri_stride & 0x40000000) ? 4 : 2;
        dev->disp_tile_width = (dev->streams.pri_stride >> 24) & 0x3f;
        if (!dev->disp_tile_width)
            dev->disp_tile_width = ((dev->streams.pri_stride & 0x1fff) + 0x7f) >> 7;
        return;
    }

    if ((svga->bpp == 15) || (svga->bpp == 16))
        bpb = 2;
    else if (svga->bpp == 32)
        bpb = 4;
    else
        return;

    for (int i = 0; i < 5; i++) {
        uint32_t reg   = dev->tiled_surf[i];
        uint32_t base  = (reg & 0xfffff) << 5;
        uint32_t width = (reg >> 20) & 0x3f;

        if (((reg >> 30) != ((bpb == 2) ? 2 : 3)) || !width || (base > start))
            continue;
        if (!dev->disp_tile_bpb || (base >= best)) {
            best                 = base;
            dev->disp_tile_bpb   = bpb;
            dev->disp_tile_width = width;
        }
    }
}

/* The primary stream address registers changed (a page flip or a direct
   write). When they drive the display, only the display start and the
   choice of tiled scanout can change; everything else that
   svga_recalctimings() works out stays as it is. */
void
s3_savage_update_display_start(savage_t *dev)
{
    svga_t  *svga = &dev->svga;
    int      bpb  = dev->disp_tile_bpb;
    uint32_t tw   = dev->disp_tile_width;
    uint32_t base;

    if (!((svga->crtc[0x69] & 0x80) ||
          (((svga->crtc[0x67] & 0x0c) == 0x0c) && (dev->streams.pri_stride & 0x1fff))))
        return; /* the CRTC start address drives the display */

    base                = s3_savage_primary_addr(dev);
    svga->memaddr_latch = (base & dev->vram_mask) >> 2;
    svga->fullchange    = svga->monitor->mon_changeframecount;
    s3_savage_display_tiling(dev);
    if ((dev->disp_tile_bpb != bpb) || (dev->disp_tile_width != tw))
        svga_recalctimings(svga);
}

static inline uint32_t
s3_savage_read_pri_px(const savage_t *dev, const svga_t *svga, int x, int y, uint32_t base, uint32_t pitch)
{
    uint32_t mask = dev->vram_mask;
    const uint8_t *vram = svga->vram;
    uint32_t a;
    uint32_t col;

    if (dev->disp_tile_bpb)
        a = (base + savage_tile_offset(x, y, dev->disp_tile_bpb, dev->disp_tile_width ? dev->disp_tile_width : 1)) & mask;
    else {
        int bpb = (svga->bpp == 15) ? 2 : (svga->bpp >> 3);

        a = (base + (uint32_t) y * pitch + (uint32_t) x * (uint32_t) bpb) & mask;
    }

    switch (svga->bpp) {
        case 8:
            col = svga->pallook[vram[a]];
            break;
        case 15:
            col = video_15to32[*(const uint16_t *) &vram[a & ~1u] & 0x7fff];
            break;
        case 16:
            col = video_16to32[*(const uint16_t *) &vram[a & ~1u]];
            break;
        case 24:
            col = vram[a] | (vram[(a + 1) & mask] << 8) | (vram[(a + 2) & mask] << 16);
            break;
        default:
            col = *(const uint32_t *) &vram[a & ~3u] & 0xffffff;
            break;
    }
    if (svga->lut_map && (svga->bpp > 8))
        col = s3_savage_lut(svga, col);
    return col & 0xffffff;
}

static void
s3_savage_render_pri_2x(svga_t *svga)
{
    savage_t *dev   = (savage_t *) svga->priv;
    int       psfc  = (dev->streams.pri_ctrl >> 28) & 7;
    uint32_t  base  = (svga->memaddr_latch << 2) & dev->vram_mask;
    uint32_t  pitch = svga->rowoffset << 3;
    int       src_y = svga->displine >> 1;
    int       src_w = svga->hdisp >> 1;
    uint32_t *p;

    if (dev->flip_sync_pending) {
        dev->flip_sync_pending = 0;
        s3_savage_3d_wait_job(dev, dev->flip_sync_job);
    }

    if (((svga->displine + svga->y_add) < 0) || (svga->monitor->target_buffer == NULL) ||
        (svga->monitor->target_buffer->line[svga->displine + svga->y_add] == NULL))
        return;

    p = &svga->monitor->target_buffer->line[svga->displine + svga->y_add][svga->x_add];
    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    for (int x = 0; x < src_w; x++) {
        uint32_t c0 = s3_savage_read_pri_px(dev, svga, x, src_y, base, pitch);

        p[x << 1] = c0;
        if ((psfc == 2) && ((x + 1) < src_w)) {
            uint32_t c1 = s3_savage_read_pri_px(dev, svga, x + 1, src_y, base, pitch);
            uint32_t r  = (((c0 >> 16) & 0xff) + ((c1 >> 16) & 0xff)) >> 1;
            uint32_t g  = (((c0 >> 8) & 0xff) + ((c1 >> 8) & 0xff)) >> 1;
            uint32_t b  = ((c0 & 0xff) + (c1 & 0xff)) >> 1;

            p[(x << 1) + 1] = (r << 16) | (g << 8) | b;
        } else {
            p[(x << 1) + 1] = c0;
        }
    }
    if (svga->hdisp & 1)
        p[svga->hdisp - 1] = s3_savage_read_pri_px(dev, svga, src_w, src_y, base, pitch);
}

static void
s3_savage_recalctimings(svga_t *svga)
{
    savage_t *dev = (savage_t *) svga->priv;
    int       streams_mode = (svga->crtc[0x67] >> 2) & 3;
    int       psfc         = (dev->streams.pri_ctrl >> 28) & 7;
    double    freq;
    int       m;
    int       n;
    int       r;

    svga->hdisp = svga->hdisp_old;

    svga_set_ramdac_type(svga, (svga->seqregs[0x1b] & 0x10) ? RAMDAC_8BIT : RAMDAC_6BIT);
    /* SR1B bit 3: pass 15/16/24/32 bpp pixels through the palette RAM, one
       entry per colour component (the gamma correction LUT), as on the
       Trio3D/2X. */
    svga->lut_map = !!(svga->seqregs[0x1b] & 0x08);

    /* The character clock does not change while the screen is blanked
       (SR01 bit 5, which drivers and the BIOS set around DPMS changes and
       mode sets) or the CRTC is in sync reset. The VGA core leaves it at 1
       then, which would shrink the display width to the character count
       and resize the screen to a sliver (128 pixels at 1024x768) until the
       screen is turned back on. Use the clock the core picks with the
       screen on. */
    if (svga->scrblank || !(svga->crtc[0x17] & 0x80)) {
        if (!(svga->gdcreg[6] & 1) && !(svga->attrregs[0x10] & 1)) {
            if (svga->seqregs[1] & 8)
                svga->dots_per_clock = (svga->seqregs[1] & 1) ? 16 : 18;
            else
                svga->dots_per_clock = (svga->seqregs[1] & 1) ? 8 : 9;
        } else
            svga->dots_per_clock = (svga->seqregs[1] & 8) ? 16 : 8;
    }
    if ((svga->crtc[0x33] & 0x20) || (streams_mode == 3))
        svga->dots_per_clock = (svga->seqregs[1] & 8) ? 16 : 8;
    /* CR43 bit 7 doubles the horizontal counts in every mode, as on the other S3s: the width and the
       line's length in time. */
    if (svga->crtc[0x43] & 0x80) {
        svga->dots_per_clock <<= 1;
        svga->char_width <<= 1;
    }

    svga->htotal = svga->crtc[0] + ((svga->crtc[0x5d] & 0x01) ? 0x100 : 0);
    svga->htotal += 5;

    svga->hdisp = svga->crtc[1] + ((svga->crtc[0x5d] & 0x02) ? 0x100 : 0);
    svga->hdisp++;
    svga->hdisp_time = svga->hdisp;
    svga->hdisp *= svga->dots_per_clock;

    svga->vtotal = svga->crtc[6];
    if (svga->crtc[7] & 0x01)
        svga->vtotal |= 0x100;
    if (svga->crtc[7] & 0x20)
        svga->vtotal |= 0x200;
    if (svga->crtc[0x5e] & 0x01)
        svga->vtotal |= 0x400;
    svga->vtotal += 2;

    svga->dispend = svga->crtc[0x12];
    if (svga->crtc[7] & 0x02)
        svga->dispend |= 0x100;
    if (svga->crtc[7] & 0x40)
        svga->dispend |= 0x200;
    if (svga->crtc[0x5e] & 0x02)
        svga->dispend |= 0x400;
    svga->dispend++;

    svga->vblankstart = svga->crtc[0x15];
    if (svga->crtc[7] & 0x08)
        svga->vblankstart |= 0x100;
    if (svga->crtc[9] & 0x20)
        svga->vblankstart |= 0x200;
    if (svga->crtc[0x5e] & 0x04)
        svga->vblankstart |= 0x400;
    svga->vblankstart++;

    svga->vsyncstart = svga->crtc[0x10];
    if (svga->crtc[7] & 0x04)
        svga->vsyncstart |= 0x100;
    if (svga->crtc[7] & 0x80)
        svga->vsyncstart |= 0x200;
    if (svga->crtc[0x5e] & 0x10)
        svga->vsyncstart |= 0x400;
    svga->vsyncstart++;

    svga->split = svga->crtc[0x18];
    if (svga->crtc[7] & 0x10)
        svga->split |= 0x100;
    if (svga->crtc[9] & 0x40)
        svga->split |= 0x200;
    if (svga->crtc[0x5e] & 0x40)
        svga->split |= 0x400;
    svga->split++;

    svga->interlace = !!(svga->crtc[0x42] & 0x20);

    if (((svga->miscout >> 2) & 3) == 3) {
        /* DCLK PLL: f = 14.318 * (M + 2) / ((N + 2) * 2^R). */
        n = (svga->seqregs[0x12] & 0x3f) | ((svga->seqregs[0x29] & 0x10) << 2);
        r = ((svga->seqregs[0x12] >> 6) & 3) | (svga->seqregs[0x29] & 4);
        m = svga->seqregs[0x13] | ((svga->seqregs[0x29] & 0x08) << 5);
        freq = (14318184.0 * ((double) m + 2.0)) / (((double) n + 2.0) * (double) (1 << r));
        if (freq < 1000000.0)
            freq = 25175000.0;
        svga->clock = (cpuclock * (float) (1ULL << 32)) / freq;
    }

    if ((svga->crtc[0x33] & 0x20) || (streams_mode == 3)) {
        svga->hblankstart              = (((svga->crtc[0x5d] & 0x02) >> 1) << 8) + svga->crtc[1];
        svga->hblank_end_val           = svga->htotal - 1;
        svga->monitor->mon_overscan_y = 0;
        svga->monitor->mon_overscan_x = 0;
        svga->vblankstart              = svga->dispend;
    } else {
        svga->hblankstart    = (((svga->crtc[0x5d] & 0x04) >> 2) << 8) + svga->crtc[2];
        svga->hblank_end_val = (svga->crtc[3] & 0x1f) | (((svga->crtc[5] & 0x80) >> 7) << 5);
    }
    svga->hblank_ext = (svga->crtc[0x5d] & 0x08) ? 64 : 0;
    svga->hsync_ext  = (svga->crtc[0x5d] & 0x20) ? 32 : 0;

    /* Display start address: CR0C/0D + CR69[6:0]. */
    svga->memaddr_latch |= ((svga->crtc[0x69] & 0x7f) << 16);

    /* Offset: CR13 + CR51[5:4]. (CR90/CR91 hold the display fetch count.) */
    if (svga->crtc[0x51] & 0x30)
        svga->rowoffset |= (svga->crtc[0x51] & 0x30) << 4;
    else if (svga->crtc[0x43] & 0x04)
        svga->rowoffset |= 0x100;
    if (!svga->rowoffset)
        svga->rowoffset = 0x100;

    svga->lowres = !((svga->gdcreg[5] & 0x40) && (svga->crtc[0x3a] & 0x10));

    /* With Streams Processor enabled, primary stream format comes from MM8180[26:24]
       rather than CR67[7:4]. */
    if ((streams_mode == 3) || ((streams_mode == 1) && !svga->lowres)) {
        switch ((dev->streams.pri_ctrl >> 24) & 7) {
            case 0:
                svga->bpp = 8;
                break;
            case 1:
                svga->bpp = 32; /* 4-bit Alpha RGB (AAAAxxxx.8.8.8) */
                break;
            case 3:
                svga->bpp = 15;
                break;
            case 5:
                svga->bpp = 16;
                break;
            case 6:
                svga->bpp = 24;
                break;
            case 7:
                svga->bpp = 32;
                break;
            default:
                svga->bpp = 8;
                break;
        }
    } else {
        switch (svga->crtc[0x67] >> 4) {
            case 0x02:
            case 0x03:
                svga->bpp = 15;
                break;
            case 0x04:
            case 0x05:
                svga->bpp = 16;
                break;
            case 0x07:
                svga->bpp = 24;
                break;
            case 0x0d:
                svga->bpp = 32;
                break;
            default:
                svga->bpp = 8;
                break;
        }
    }

    if ((streams_mode == 3) && !svga->lowres && dev->streams.pri_size) {
        uint32_t pri_w = ((dev->streams.pri_size >> 16) & 0x7ff) + 1;
        uint32_t pri_h = dev->streams.pri_size & 0x7ff;

        if (pri_w > 1)
            svga->hdisp = (int) pri_w;
        if (pri_h && ((int) pri_h < svga->dispend))
            svga->dispend = (int) pri_h;
    }

    if ((svga->crtc[0x69] & 0x80) ||
        ((streams_mode == 3) && (dev->streams.pri_stride & 0x1fff))) {
        /* The primary stream registers (MM81C0/MM81C4/MM81C8) drive the display. */
        uint32_t base   = s3_savage_primary_addr(dev);
        uint32_t stride = dev->streams.pri_stride & 0x1fff;

        svga->memaddr_latch = (base & dev->vram_mask) >> 2;
        if (stride)
            svga->rowoffset = stride >> 3;
    }

    if (!svga->lowres) {
        switch (svga->bpp) {
            case 8:
                svga->render = svga_render_8bpp_highres;
                break;
            case 15:
                svga->render = svga_render_15bpp_highres;
                break;
            case 16:
                svga->render = svga_render_16bpp_highres;
                break;
            case 24:
                svga->render = svga_render_24bpp_highres;
                break;
            case 32:
                svga->render = svga_render_32bpp_highres;
                break;
            default:
                break;
        }
    }

    svga->vram_display_mask = dev->vram_mask;

    s3_savage_display_tiling(dev);
    dev->disp_tile_dblx = 0;
    if (dev->disp_tile_bpb) {
        svga->render = s3_savage_render_tiled;
        /* The double-scanned low resolution modes are drawn twice as wide,
           as svga_recalctimings() does for the linear renderers (which it
           cannot do for this one). */
        if (!disable_doubling && !svga->override &&
            (((svga->hdisp == 320) && (svga->dispend >= 400)) ||
             ((svga->hdisp == 400) && (svga->dispend >= 600) && ((svga->rowcount == 1) || svga->linedbl)))) {
            dev->disp_tile_dblx = 1;
            svga->hdisp <<= 1;
        }
    }

    if ((streams_mode == 3) && !svga->lowres && ((psfc == 1) || (psfc == 2)))
        svga->render = s3_savage_render_pri_2x;

    /* Only a new display size or overscan needs the monitor resized; mode
       sets, flips and DPMS changes recalculate the timings far more often. */
    if ((svga->hdisp != dev->last_hdisp) || (svga->dispend != dev->last_dispend) ||
        (svga->monitor->mon_overscan_x != dev->last_ovx) || (svga->monitor->mon_overscan_y != dev->last_ovy)) {
        dev->last_hdisp   = svga->hdisp;
        dev->last_dispend = svga->dispend;
        dev->last_ovx     = svga->monitor->mon_overscan_x;
        dev->last_ovy     = svga->monitor->mon_overscan_y;
        video_force_resize_set_monitor(1, svga->monitor);
    }

    if (svga->bpp > 8 && !svga->lowres)
        svga->hoverride = 1;
    else
        svga->hoverride = !!((svga->crtc[0x3a] & 0x10) && !svga->lowres);

    if (svga->render == svga_render_2bpp_lowres)
        svga->render = svga_render_2bpp_s3_lowres;
    else if (svga->render == svga_render_2bpp_highres)
        svga->render = svga_render_2bpp_s3_highres;

    /* Screen off (SR01 bit 5) or CRTC sync reset (CR17 bit 7 clear): keep
       the blank renderer the VGA core chose instead of scanning out video
       memory with the extended renderers above. */
    if (svga->scrblank || !(svga->crtc[0x17] & 0x80))
        svga->render = svga_render_blank;

    s3_savage_overlay_recalc(dev);
}

/* ------------------------------------------------------------------ */
/* Memory mappings                                                     */
/* ------------------------------------------------------------------ */

static void
s3_savage_updatemapping(savage_t *dev)
{
    svga_t *svga = &dev->svga;

    if (!(dev->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM)) {
        mem_mapping_disable(&svga->mapping);
        mem_mapping_disable(&dev->linear_mapping);
        mem_mapping_disable(&dev->tiled_mapping);
        mem_mapping_disable(&dev->mmio_mapping);
        return;
    }

    if (svga->crtc[0x31] & 0x08) {
        mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
        svga->banked_mask = 0xffff;
    } else {
        switch (svga->gdcreg[6] & 0x0c) {
            case 0x0:
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
                svga->banked_mask = 0xffff;
                break;
            case 0x4:
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
                svga->banked_mask = 0xffff;
                break;
            case 0x8:
                mem_mapping_set_addr(&svga->mapping, 0xb0000, 0x08000);
                svga->banked_mask = 0x7fff;
                break;
            case 0xc:
                mem_mapping_set_addr(&svga->mapping, 0xb8000, 0x08000);
                svga->banked_mask = 0x7fff;
                break;
            default:
                break;
        }
    }

    /* BAR 1: 128 MB frame buffer aperture: 32 MB linear, then the tiled
       apertures. */
    if (dev->linear_base) {
        mem_mapping_set_addr(&dev->linear_mapping, dev->linear_base, 0x2000000);
        mem_mapping_set_addr(&dev->tiled_mapping, dev->linear_base + 0x2000000, 0x6000000);
    } else {
        mem_mapping_disable(&dev->linear_mapping);
        mem_mapping_disable(&dev->tiled_mapping);
    }

    /* BAR 0: new MMIO, 512 KB (the BAR claims 16 MB; mirrored). */
    if (dev->mmio_base)
        mem_mapping_set_addr(&dev->mmio_mapping, dev->mmio_base, 0x1000000);
    else
        mem_mapping_disable(&dev->mmio_mapping);
}

/* BAR 1. The first 32 MB is the linear frame buffer (linear_mapping); the
   rest holds the tiled surface apertures (16 MB each) at offset 32 MB
   (tiled_mapping). Both share the handlers below, instantiated once per
   mapping so neither decides per access which one it is. */
#define LFB_FUNCS(name, addr_expr)                                                                           \
    static inline uint32_t                                                                                   \
    name##_addr(const savage_t *dev, uint32_t addr)                                                          \
    {                                                                                                        \
        return addr_expr;                                                                                    \
    }                                                                                                        \
                                                                                                             \
    /* An aligned word or dword always lands on contiguous bytes: the tiled                                  \
       apertures hold 16 or 32 bpp pixels, and 4 pixels of a row sit next to                                 \
       each other in a subtile. Only unaligned accesses go byte by byte. */                                  \
    static uint8_t                                                                                           \
    name##_readb(uint32_t addr, void *priv)                                                                  \
    {                                                                                                        \
        savage_t *dev = (savage_t *) priv;                                                                   \
        uint32_t  a   = name##_addr(dev, addr);                                                              \
                                                                                                             \
        s3_savage_engine_sync_vram(dev, a, 1, 0);                                                            \
        return dev->svga.vram[a];                                                                            \
    }                                                                                                        \
                                                                                                             \
    static uint16_t                                                                                          \
    name##_readw(uint32_t addr, void *priv)                                                                  \
    {                                                                                                        \
        savage_t *dev  = (savage_t *) priv;                                                                  \
        uint8_t  *vram = dev->svga.vram;                                                                     \
        uint32_t  a;                                                                                         \
                                                                                                             \
        if (addr & 1) {                                                                                      \
            s3_savage_engine_sync_vram(dev, name##_addr(dev, addr & ~3), 8, 0);                              \
            return vram[name##_addr(dev, addr)] | (vram[name##_addr(dev, addr + 1)] << 8);                   \
        }                                                                                                    \
        a = name##_addr(dev, addr);                                                                          \
        s3_savage_engine_sync_vram(dev, a, 2, 0);                                                            \
        return *(uint16_t *) &vram[a];                                                                       \
    }                                                                                                        \
                                                                                                             \
    static uint32_t                                                                                          \
    name##_readl(uint32_t addr, void *priv)                                                                  \
    {                                                                                                        \
        savage_t *dev  = (savage_t *) priv;                                                                  \
        uint8_t  *vram = dev->svga.vram;                                                                     \
        uint32_t  ret  = 0;                                                                                  \
        uint32_t  a;                                                                                         \
                                                                                                             \
        if (addr & 3) {                                                                                      \
            s3_savage_engine_sync_vram(dev, name##_addr(dev, addr & ~3), 8, 0);                              \
            for (int i = 0; i < 4; i++)                                                                      \
                ret |= (uint32_t) vram[name##_addr(dev, addr + i)] << (i << 3);                              \
            return ret;                                                                                      \
        }                                                                                                    \
        a = name##_addr(dev, addr);                                                                          \
        s3_savage_engine_sync_vram(dev, a, 4, 0);                                                            \
        return *(uint32_t *) &vram[a];                                                                       \
    }                                                                                                        \
                                                                                                             \
    static inline void                                                                                       \
    name##_putb(savage_t *dev, uint32_t addr, uint8_t val)                                                   \
    {                                                                                                        \
        uint32_t a = name##_addr(dev, addr);                                                                 \
                                                                                                             \
        dev->svga.vram[a]              = val;                                                                \
        dev->svga.changedvram[a >> 12] = dev->svga.monitor->mon_changeframecount;                           \
    }                                                                                                        \
                                                                                                             \
    static void                                                                                              \
    name##_writeb(uint32_t addr, uint8_t val, void *priv)                                                    \
    {                                                                                                        \
        savage_t *dev = (savage_t *) priv;                                                                   \
        uint32_t  a   = name##_addr(dev, addr);                                                              \
                                                                                                             \
        s3_savage_engine_sync_vram(dev, a, 1, 1);                                                            \
        dev->svga.vram[a]              = val;                                                                \
        dev->svga.changedvram[a >> 12] = dev->svga.monitor->mon_changeframecount; \
    }                                                                                                        \
                                                                                                             \
    static void                                                                                              \
    name##_writew(uint32_t addr, uint16_t val, void *priv)                                                   \
    {                                                                                                        \
        savage_t *dev = (savage_t *) priv;                                                                   \
        uint32_t  a;                                                                                         \
                                                                                                             \
        if (addr & 1) {                                                                                      \
            s3_savage_engine_sync_vram(dev, name##_addr(dev, addr & ~3), 8, 1);                              \
            name##_putb(dev, addr, val & 0xff);                                                              \
            name##_putb(dev, addr + 1, val >> 8);                                                            \
            return;                                                                                          \
        }                                                                                                    \
        a = name##_addr(dev, addr);                                                                          \
        s3_savage_engine_sync_vram(dev, a, 2, 1);                                                            \
        *(uint16_t *) &dev->svga.vram[a] = val;                                                              \
        dev->svga.changedvram[a >> 12]   = dev->svga.monitor->mon_changeframecount;                         \
    }                                                                                                        \
                                                                                                             \
    static void                                                                                              \
    name##_writel(uint32_t addr, uint32_t val, void *priv)                                                   \
    {                                                                                                        \
        savage_t *dev = (savage_t *) priv;                                                                   \
        uint32_t  a;                                                                                         \
                                                                                                             \
        if (addr & 3) {                                                                                      \
            s3_savage_engine_sync_vram(dev, name##_addr(dev, addr & ~3), 8, 1);                              \
            for (int i = 0; i < 4; i++)                                                                      \
                name##_putb(dev, addr + i, val >> (i << 3));                                                 \
            return;                                                                                          \
        }                                                                                                    \
        a = name##_addr(dev, addr);                                                                          \
        s3_savage_engine_sync_vram(dev, a, 4, 1);                                                            \
        *(uint32_t *) &dev->svga.vram[a] = val;                                                              \
        dev->svga.changedvram[a >> 12]   = dev->svga.monitor->mon_changeframecount;                         \
    }

/* An unaligned access at the end of the linear 32 MB runs into the tiled
   apertures, as before the split: the byte past it goes through the tiled
   address. */
static inline uint32_t
s3_savage_bar1_addr(const savage_t *dev, uint32_t addr)
{
    addr -= dev->linear_base;
    if (addr >= 0x2000000)
        return s3_savage_tiled_addr(dev, addr - 0x2000000);
    return addr & dev->vram_mask;
}

LFB_FUNCS(s3_savage_lfb, ((addr - dev->linear_base) < 0x2000000) ? ((addr - dev->linear_base) & dev->vram_mask)
                                                                  : s3_savage_bar1_addr(dev, addr))
LFB_FUNCS(s3_savage_tap, ((addr - dev->linear_base) >= 0x2000000) ? s3_savage_tiled_addr(dev, addr - dev->linear_base - 0x2000000)
                                                                     : s3_savage_bar1_addr(dev, addr))

/* ------------------------------------------------------------------ */
/* MMIO                                                                */
/* ------------------------------------------------------------------ */

static uint32_t
s3_savage_mmio_readl_reg(savage_t *dev, uint32_t addr)
{
    svga_t  *svga = &dev->svga;
    uint32_t ret  = 0;

    if (addr >= 0x48000 && addr < 0x48c00)
        addr -= 0x40000;
    if (addr >= 0x8100 && addr < 0x8164)
        return s3_savage_legacy_read(dev, addr, 4);

    switch (addr) {
        case 0x8168:
            return dev->eng.gbd_lo;
        case 0x816c:
            return dev->eng.gbd_hi;
        case 0x8170:
            return dev->eng.pbd_lo;
        case 0x8174:
            return dev->eng.pbd_hi;
        case 0x8178:
            return dev->eng.sbd_lo;
        case 0x817c:
            return dev->eng.sbd_hi;

        case 0x8180 ... 0x8218:
        case 0x8300 ... 0x830f:
            return s3_savage_streams_read(dev, addr);

        case 0x8504:
            /* Low byte: interrupt status; bit 13: engine idle.
               The status registers no longer wait for queued 3D work:
               drivers poll them in loops, and draining the render thread on
               every read stalled the emulated CPU instead of letting the two
               run side by side. Everything that touches video memory (the
               apertures, 2D commands, event tags) still waits for it. */
            return dev->subsys_stat | 0x3000 | (dev->subsys_cntl << 16);
        case 0x850c:
            return dev->advfunc_cntl;

        case 0xa4d4 ... 0xa4ff:
            return dev->old2d[(addr - 0xa4d4) >> 2];

        case 0xff20:
            return s3_savage_serial_read(dev);

        case 0x48c00: /* STATUS_WORD0: idle, FIFO empty */
            return (dev->leg.busy || s3_savage_engine_busy(dev)) ? 0x00000001 : SAVAGE_IDLE_STATUS;
        case 0x48c04: /* STATUS_WORD1: event tags (set in command order) */
            return s3_savage_status_word1(dev);
        case 0x48c08: /* STATUS_WORD2: vertical retrace count [18:11] | scan line [10:0] */
            return ((uint32_t) dev->vblank_count << 11) | ((uint32_t) svga->vc & 0x7ffu);
        case 0x48c0c:
            return dev->shadow_status;
        case 0x48c10:
            return dev->bci_threshold;
        case 0x48c14:
            return dev->cob_ctrl;
        case 0x48c18:
            return dev->bci_ctrl;
        case 0x48c40 ... 0x48c53:
            return dev->tiled_surf[(addr - 0x48c40) >> 2];
        case 0x48c60: /* ALT_STATUS_WORD0: idle, FIFO empty */
            return (dev->leg.busy || s3_savage_engine_busy(dev)) ? 0x00000001 : SAVAGE_ALT_IDLE_STATUS;
        case 0x48c64:
            return s3_savage_status_word1(dev);

        default:
            if (addr >= 0x48000 && addr < 0x49000)
                return dev->gx_regs[(addr - 0x48000) >> 2];
            s3_savage_log("Savage4: MMIO read  %05X\n", addr);
            /* Holes in the 8000h-8FFFh register block float high. The WfW
               driver relies on it: a routine Windows Setup calls reads its
               own flags at 8969h/8977h with DS still on the MMIO selector,
               and only "FFh" keeps it from loading a selector from MMIO
               (GPF in SAVAGE4.DRV at 0001:7141 otherwise). */
            if ((addr >= 0x8000) && (addr < 0x9000))
                ret = 0xffffffff;
            break;
    }
    (void) svga;
    return ret;
}

static void
s3_savage_mmio_writel_reg(savage_t *dev, uint32_t addr, uint32_t val)
{
    if (addr >= 0x48000 && addr < 0x48c00)
        addr -= 0x40000;
    if (addr >= 0x8100 && addr < 0x8164) {
        s3_savage_legacy_write(dev, addr, val, 4);
        return;
    }

    switch (addr) {
        case 0x8168:
            dev->eng.gbd_lo = val;
            break;
        case 0x816c:
            dev->eng.gbd_hi = val;
            break;
        case 0x8170:
            dev->eng.pbd_lo = val;
            break;
        case 0x8174:
            dev->eng.pbd_hi = val;
            break;
        case 0x8178:
            dev->eng.sbd_lo = val;
            break;
        case 0x817c:
            dev->eng.sbd_hi = val;
            break;

        case 0x8180 ... 0x8218:
        case 0x8300 ... 0x830f:
            s3_savage_streams_write(dev, addr, val);
            break;

        case 0x8504:
            dev->subsys_stat &= ~(val & INT_MASK);
            dev->subsys_cntl = (val >> 8) & INT_MASK;
            s3_savage_update_irqs(dev);
            break;
        case 0x850c:
            dev->advfunc_cntl = val;
            s3_savage_aperture_update(dev);
            s3_savage_updatemapping(dev);
            break;

        case 0xa4d4 ... 0xa4ff:
            dev->old2d[(addr - 0xa4d4) >> 2] = val;
            break;

        case 0xff20:
            s3_savage_serial_write(dev, val & 0xff);
            break;

        case 0x48c0c:
            dev->shadow_status = val;
            s3_savage_update_shadow(dev);
            break;
        case 0x48c10:
            dev->bci_threshold = val;
            break;
        case 0x48c14:
            /* Command overflow buffer location/size. The COB only takes
               BCI data when the on-chip FIFO is full; the emulated BCI runs
               every dword as it arrives, so the COB always reads as empty. */
            dev->cob_ctrl = val;
            break;
        case 0x48c18:
            dev->bci_ctrl = val;
            break;
        case 0x48c40 ... 0x48c53:
            if (dev->tiled_surf[(addr - 0x48c40) >> 2] != val) {
                int      bpb = dev->disp_tile_bpb;
                uint32_t tw  = dev->disp_tile_width;

                dev->tiled_surf[(addr - 0x48c40) >> 2] = val;
                s3_savage_aperture_update(dev);
                /* The display may scan out a tiled surface: only a change
                   of its layout needs new timings and a full redraw. */
                s3_savage_display_tiling(dev);
                if ((dev->disp_tile_bpb != bpb) || (dev->disp_tile_width != tw)) {
                    dev->svga.fullchange = dev->svga.monitor->mon_changeframecount;
                    svga_recalctimings(&dev->svga);
                }
            }
            break;

        default:
            if (addr >= 0x48000 && addr < 0x49000) {
                dev->gx_regs[(addr - 0x48000) >> 2] = val;
                break;
            }
            s3_savage_log("Savage4: MMIO write %05X = %08X\n", addr, val);
            break;
    }
}

static uint8_t
s3_savage_mmio_readb(uint32_t addr, void *priv)
{
    savage_t *dev = (savage_t *) priv;

    addr &= 0x7ffff;
    if (addr >= 0x83b0 && addr <= 0x83df)
        return s3_savage_in(addr & 0x3ff, dev);
    if (addr >= 0x8000 && addr < 0x8100) /* other VGA/legacy ports aliased */
        return 0xff;
    if (addr < 0x8000)
        return s3_savage_legacy_pixtrans_read(dev, 1);
    if (addr >= 0x10000 && addr < 0x20000)
        return 0xff;
    if ((addr & 0xfff00) == 0x48100)
        addr -= 0x40000;
    if (addr >= 0x8100 && addr < 0x8164)
        return s3_savage_legacy_read(dev, addr, 1);
    return (s3_savage_mmio_readl_reg(dev, addr & ~3) >> ((addr & 3) * 8)) & 0xff;
}

static uint16_t
s3_savage_mmio_readw(uint32_t addr, void *priv)
{
    savage_t *dev = (savage_t *) priv;

    addr &= 0x7ffff;
    if (addr >= 0x83b0 && addr <= 0x83df)
        return s3_savage_mmio_readb(addr, priv) | (s3_savage_mmio_readb(addr + 1, priv) << 8);
    if (addr < 0x8000)
        return s3_savage_legacy_pixtrans_read(dev, 2);
    if (addr >= 0x10000 && addr < 0x20000)
        return 0xffff;
    if ((addr & 0xfff00) == 0x48100)
        addr -= 0x40000;
    if (addr >= 0x8100 && addr < 0x8164)
        return s3_savage_legacy_read(dev, addr, 2);
    return (s3_savage_mmio_readl_reg(dev, addr & ~3) >> ((addr & 2) * 8)) & 0xffff;
}

static uint32_t
s3_savage_mmio_readl(uint32_t addr, void *priv)
{
    savage_t *dev = (savage_t *) priv;

    addr &= 0x7ffff;
    if (addr >= 0x83b0 && addr <= 0x83df)
        return s3_savage_mmio_readw(addr, priv) | (s3_savage_mmio_readw(addr + 2, priv) << 16);
    if (addr < 0x8000)
        return s3_savage_legacy_pixtrans_read(dev, 4);
    if (addr >= 0x10000 && addr < 0x20000)
        return 0xffffffff;
    return s3_savage_mmio_readl_reg(dev, addr & ~3);
}

static void
s3_savage_mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    savage_t *dev = (savage_t *) priv;

    addr &= 0x7ffff;
    if (addr >= 0x10000 && addr < 0x20000) {
        s3_savage_bci_write(dev, val);
        return;
    }
    if (addr < 0x8000) {
        /* Image transfer port: host data for the current command. */
        /* Data arriving while no CPU-source command is active is ignored,
           as on the hardware (drivers pad glyph data to whole words). */
        if (dev->leg.busy && (dev->leg.cmd & 0x100))
            s3_savage_legacy_pixtrans(dev, val, 4);
        return;
    }
    if (addr >= 0x83b0 && addr <= 0x83df) {
        s3_savage_out(addr & 0x3ff, val & 0xff, dev);
        s3_savage_out((addr + 1) & 0x3ff, (val >> 8) & 0xff, dev);
        s3_savage_out((addr + 2) & 0x3ff, (val >> 16) & 0xff, dev);
        s3_savage_out((addr + 3) & 0x3ff, (val >> 24) & 0xff, dev);
        return;
    }
    s3_savage_mmio_writel_reg(dev, addr & ~3, val);
}

static void
s3_savage_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    savage_t *dev = (savage_t *) priv;
    uint32_t  old;
    int       shift;

    addr &= 0x7ffff;
    if (addr >= 0x83b0 && addr <= 0x83df) {
        s3_savage_out(addr & 0x3ff, val & 0xff, dev);
        s3_savage_out((addr + 1) & 0x3ff, val >> 8, dev);
        return;
    }
    if (addr < 0x8000 && dev->leg.busy && (dev->leg.cmd & 0x100)) {
        s3_savage_legacy_pixtrans(dev, val, 2);
        return;
    }
    if (addr < 0x8000 || (addr >= 0x10000 && addr < 0x20000)) {
        /* 16-bit BCI writes are paired up into dwords. */
        if (!(addr & 2)) {
            dev->bci_word = val;
        } else
            s3_savage_bci_write(dev, dev->bci_word | (val << 16));
        return;
    }
    if ((addr & 0xfff00) == 0x48100)
        addr -= 0x40000;
    if (addr >= 0x8100 && addr < 0x8164) {
        s3_savage_legacy_write(dev, addr, val, 2);
        return;
    }
    shift = (addr & 2) * 8;
    old   = s3_savage_mmio_readl_reg(dev, addr & ~3);
    s3_savage_mmio_writel_reg(dev, addr & ~3, (old & ~(0xffff << shift)) | (val << shift));
}

static void
s3_savage_mmio_writeb(uint32_t addr, uint8_t val, void *priv)
{
    savage_t *dev = (savage_t *) priv;
    uint32_t  old;
    int       shift;

    addr &= 0x7ffff;
    if (addr >= 0x83b0 && addr <= 0x83df) {
        s3_savage_out(addr & 0x3ff, val, dev);
        return;
    }
    if (addr < 0x8000 && dev->leg.busy && (dev->leg.cmd & 0x100)) {
        s3_savage_legacy_pixtrans(dev, val, 1);
        return;
    }
    if (addr < 0x8000 || (addr >= 0x10000 && addr < 0x20000)) {
        dev->bci_byte[addr & 3] = val;
        if ((addr & 3) == 3)
            s3_savage_bci_write(dev, dev->bci_byte[0] | (dev->bci_byte[1] << 8) |
                                     (dev->bci_byte[2] << 16) | (dev->bci_byte[3] << 24));
        return;
    }
    if ((addr & 0xfff00) == 0x48100)
        addr -= 0x40000;
    if (addr >= 0x8100 && addr < 0x8164) {
        s3_savage_legacy_write(dev, addr, val, 1);
        return;
    }
    shift = (addr & 3) * 8;
    old   = s3_savage_mmio_readl_reg(dev, addr & ~3);
    s3_savage_mmio_writel_reg(dev, addr & ~3, (old & ~(0xff << shift)) | (val << shift));
}

/* ------------------------------------------------------------------ */
/* Hardware cursor                                                     */
/* ------------------------------------------------------------------ */

static uint32_t
s3_savage_cursor_color(savage_t *dev, uint32_t col, int n)
{
    svga_t *svga = &dev->svga;

    switch (svga->bpp) {
        case 8:
            return svga->pallook[col & 0xff];
        case 15:
            if (n < 3)
                return video_15to32[col & 0xffff];
            return col & 0xffffff;
        case 16:
            if (n < 3)
                return video_16to32[col & 0xffff];
            return col & 0xffffff;
        default:
            return col & 0xffffff;
    }
}

static void
s3_savage_hwcursor_draw(svga_t *svga, int displine)
{
    savage_t *dev    = (savage_t *) svga->priv;
    int       offset = svga->hwcursor_latch.x - svga->hwcursor_latch.xoff;
    uint32_t  fg     = s3_savage_cursor_color(dev, dev->hwc_fg_col, dev->hwc_fg_n);
    uint32_t  bg     = s3_savage_cursor_color(dev, dev->hwc_bg_col, dev->hwc_bg_n);
    uint32_t *p      = svga->monitor->target_buffer->line[displine]; /* this card's monitor */
    uint16_t  dat[2];

    if (svga->interlace && svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += 16;

    for (int x = 0; x < 64; x += 16) {
        dat[0] = (svga->vram[svga->hwcursor_latch.addr & dev->vram_mask] << 8) |
                 svga->vram[(svga->hwcursor_latch.addr + 1) & dev->vram_mask];
        dat[1] = (svga->vram[(svga->hwcursor_latch.addr + 2) & dev->vram_mask] << 8) |
                 svga->vram[(svga->hwcursor_latch.addr + 3) & dev->vram_mask];

        for (int xx = 0; xx < 16; xx++) {
            if (offset >= svga->hwcursor_latch.x) {
                if (svga->crtc[0x55] & 0x10) {
                    /* X11 */
                    if (dat[0] & 0x8000)
                        p[offset + svga->x_add] = (dat[1] & 0x8000) ? fg : bg;
                } else {
                    /* Windows */
                    if (!(dat[0] & 0x8000))
                        p[offset + svga->x_add] = (dat[1] & 0x8000) ? fg : bg;
                    else if (dat[1] & 0x8000)
                        p[offset + svga->x_add] ^= 0xffffff;
                }
            }
            offset++;
            dat[0] <<= 1;
            dat[1] <<= 1;
        }
        svga->hwcursor_latch.addr += 4;
    }

    if (svga->interlace && !svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += 16;
}

/* ------------------------------------------------------------------ */
/* PCI                                                                 */
/* ------------------------------------------------------------------ */

static uint8_t
s3_savage_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    const savage_t *dev  = (savage_t *) priv;
    const svga_t   *svga = &dev->svga;
    uint8_t         ret  = 0x00;

    if (func)
        return 0xff;

    switch (addr) {
        case 0x00:
            ret = 0x33;
            break;
        case 0x01:
            ret = 0x53;
            break;
        case 0x02:
            ret = dev->id_low;
            break;
        case 0x03:
            ret = dev->id_high;
            break;
        case 0x04:
            ret = dev->pci_regs[0x04] & 0x27;
            break;
        case 0x05:
            ret = dev->pci_regs[0x05] & 0x01;
            break;
        case 0x06:
            ret = 0x10; /* capabilities list */
            break;
        case 0x07:
            ret = dev->pci_regs[0x07] | 0x02;
            break;
        case 0x08:
            ret = dev->revision;
            break;
        case 0x0b:
            ret = 0x03;
            break;
        case 0x0d:
            ret = dev->pci_regs[0x0d] & 0xf8;
            break;

        case 0x13:
            ret = dev->mmio_base >> 24;
            break;
        case 0x14:
            ret = 0x08; /* prefetchable memory */
            break;
        case 0x17:
            ret = dev->linear_base >> 24;
            break;

        case 0x2c:
            ret = svga->crtc[0x81];
            break;
        case 0x2d:
            ret = svga->crtc[0x82];
            break;
        case 0x2e:
            ret = svga->crtc[0x83];
            break;
        case 0x2f:
            ret = svga->crtc[0x84];
            break;

        case 0x30:
            ret = dev->pci_regs[0x30] & 0x01;
            break;
        case 0x32:
            ret = dev->pci_regs[0x32];
            break;
        case 0x33:
            ret = dev->pci_regs[0x33];
            break;

        case 0x34:
            ret = 0xdc;
            break;

        case 0x3c:
            ret = dev->pci_regs[0x3c];
            break;
        case 0x3d:
            ret = PCI_INTA;
            break;
        case 0x3e:
            ret = 0x04;
            break;
        case 0x3f:
            ret = 0xff;
            break;

        case 0x80:
            ret = dev->is_agp ? 0x02 : 0x00;
            break;
        case 0x82:
            ret = dev->is_agp ? 0x20 : 0x00; /* AGP 2.0 */
            break;
        case 0x84:
            ret = dev->is_agp ? 0x07 : 0x00; /* 1x/2x/4x */
            break;
        case 0x85:
            ret = dev->is_agp ? 0x02 : 0x00; /* sideband */
            break;
        case 0x87:
            ret = dev->is_agp ? 0x1f : 0x00;
            break;
        case 0x88 ... 0x8b:
            ret = dev->is_agp ? dev->pci_regs[addr] : 0x00;
            break;

        case 0xdc:
            ret = 0x01; /* power management */
            break;
        case 0xdd:
            ret = dev->is_agp ? 0x80 : 0x00;
            break;
        case 0xde:
            ret = 0x21;
            break;
        case 0xdf:
            ret = 0x06;
            break;
        case 0xe0 ... 0xe3:
            ret = dev->pci_regs[addr];
            break;

        default:
            break;
    }

    return ret;
}

static void
s3_savage_io_set(savage_t *dev)
{
    io_removehandler(0x03a0, 0x0040, s3_savage_in, NULL, NULL, s3_savage_out, NULL, NULL, dev);
    if (dev->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_IO)
        io_sethandler(0x03a0, 0x0040, s3_savage_in, NULL, NULL, s3_savage_out, NULL, NULL, dev);
}

static void
s3_savage_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    savage_t *dev  = (savage_t *) priv;
    svga_t   *svga = &dev->svga;

    if (func)
        return;

    switch (addr) {
        case 0x04:
            dev->pci_regs[0x04] = val & 0x27;
            s3_savage_io_set(dev);
            s3_savage_updatemapping(dev);
            break;
        case 0x05:
            dev->pci_regs[0x05] = val & 0x01;
            break;
        case 0x07:
            dev->pci_regs[0x07] &= ~(val & 0x30);
            break;
        case 0x0d:
            dev->pci_regs[0x0d] = val & 0xf8;
            break;

        case 0x13:
            dev->mmio_base = val << 24;
            s3_savage_updatemapping(dev);
            break;
        case 0x17:
            dev->linear_base = (val << 24) & 0xf8000000;
            svga->crtc[0x59] = dev->linear_base >> 24;
            svga->crtc[0x5a] = 0x00;
            s3_savage_updatemapping(dev);
            break;

        case 0x30:
        case 0x32:
        case 0x33:
            dev->pci_regs[addr] = val;
            if (dev->pci_regs[0x30] & 0x01) {
                uint32_t biosaddr = (dev->pci_regs[0x32] << 16) | (dev->pci_regs[0x33] << 24);
                mem_mapping_set_addr(&dev->bios_rom.mapping, biosaddr & 0xffff0000, 0x10000);
            } else
                mem_mapping_disable(&dev->bios_rom.mapping);
            break;

        case 0x3c:
            dev->pci_regs[0x3c] = val;
            break;

        case 0x88:
            dev->pci_regs[0x88] = val & 0x07;
            break;
        case 0x89:
            dev->pci_regs[0x89] = val & 0x03;
            break;
        case 0x8b:
            dev->pci_regs[0x8b] = val;
            break;

        case 0xe0:
            dev->pci_regs[0xe0] = val & 0x03;
            break;
        case 0xe1:
            dev->pci_regs[0xe1] = val & 0x01;
            break;

        default:
            break;
    }
}

/* ------------------------------------------------------------------ */
/* Device                                                              */
/* ------------------------------------------------------------------ */

static void
s3_savage_reset_regs(savage_t *dev)
{
    svga_t *svga = &dev->svga;

    /* Power-on strapping (CR36, CR37, CRB0). */
    switch (dev->memory_size) {
        case 8:
            svga->crtc[0x36] = 0x40 | 0x19;
            break;
        case 32:
            svga->crtc[0x36] = 0xa0 | 0x19;
            break;
        default:
            svga->crtc[0x36] = 0x80 | 0x19;
            break;
    }
    svga->crtc[0x37] = dev->is_agp ? 0xe7 : 0xa7;
    svga->crtc[0x68] = 0x40; /* SDRAM */
    svga->crtc[0xb0] = 0xa4; /* Savage4 Pro, parallel EPROM, mapping 0 */
    svga->crtc[0x81] = 0x33;
    svga->crtc[0x82] = 0x53;
    svga->crtc[0x83] = dev->id_low;
    svga->crtc[0x84] = dev->id_high;
    svga->crtc[0x53] = 0x08;
    svga->crtc[0x59] = dev->linear_base >> 24;

    dev->vga_enable = 1;
}

static void *
s3_savage_init(const device_t *info)
{
    savage_t *dev = (savage_t *) calloc(1, sizeof(savage_t));

    const char *bios_fn;
    int         variant = device_get_bios_local(info, device_get_config_bios("bios"));

    dev->memory_size = device_get_config_int("memory");
    dev->is_agp      = !!(info->flags & DEVICE_AGP);
    dev->id_high     = 0x8a;
    dev->id_low      = 0x22;
    dev->revision    = 0x02;
    dev->vram_mask   = (dev->memory_size << 20) - 1;

    switch (variant) {
        default:
        case SAVAGE4_GENERIC:
            bios_fn = ROM_SAVAGE4;
            break;
        case SAVAGE4_STEALTHIII_S540:
            bios_fn = ROM_STEALTHIII_S540;
            break;
    }

    rom_init(&dev->bios_rom, bios_fn, 0xc0000, 0x10000, 0xffff, 0, MEM_MAPPING_EXTERNAL);
    mem_mapping_disable(&dev->bios_rom.mapping);

    svga_init(info, &dev->svga, dev, dev->memory_size << 20,
              s3_savage_recalctimings,
              s3_savage_in, s3_savage_out,
              s3_savage_hwcursor_draw,
              s3_savage_overlay_draw);
    dev->svga.hwcursor.cur_xsize = 64;
    dev->svga.hwcursor.cur_ysize = 64;
    dev->svga.vram_mask          = dev->vram_mask;
    dev->svga.vram_max           = dev->memory_size << 20;
    dev->svga.decode_mask        = dev->vram_mask;
    dev->svga.vblank_start       = s3_savage_vblank_start;
    dev->svga.vert_int_update    = s3_savage_vert_int_update;
    dev->svga.force_old_addr     = 1;

    mem_mapping_add(&dev->linear_mapping, 0, 0,
                    s3_savage_lfb_readb, s3_savage_lfb_readw, s3_savage_lfb_readl,
                    s3_savage_lfb_writeb, s3_savage_lfb_writew, s3_savage_lfb_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_add(&dev->tiled_mapping, 0, 0,
                    s3_savage_tap_readb, s3_savage_tap_readw, s3_savage_tap_readl,
                    s3_savage_tap_writeb, s3_savage_tap_writew, s3_savage_tap_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_add(&dev->mmio_mapping, 0, 0,
                    s3_savage_mmio_readb, s3_savage_mmio_readw, s3_savage_mmio_readl,
                    s3_savage_mmio_writeb, s3_savage_mmio_writew, s3_savage_mmio_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->linear_mapping);
    mem_mapping_disable(&dev->tiled_mapping);
    mem_mapping_disable(&dev->mmio_mapping);

    dev->pci_regs[0x04] = 0x07;
    dev->pci_regs[0x32] = 0x0c;
    dev->mmio_base      = 0x70000000;
    dev->linear_base    = 0x78000000;
    s3_savage_reset_regs(dev);
    s3_savage_engine_init(dev);
    s3_savage_legacy_reset(dev);

    io_sethandler(0x03a0, 0x0040, s3_savage_in, NULL, NULL, s3_savage_out, NULL, NULL, dev);

    pci_add_card(dev->is_agp ? PCI_ADD_AGP : PCI_ADD_NORMAL, s3_savage_pci_read, s3_savage_pci_write, dev, &dev->pci_slot);

    dev->i2c = i2c_gpio_init("ddc_s3_savage");
    dev->ddc = ddc_init(i2c_gpio_get_bus(dev->i2c));
    dev->i2c_fp = i2c_gpio_init("i2c_s3_savage_fp");

    video_inform_card(&dev->svga.timing, dev->is_agp ? &timing_savage4_agp : &timing_savage4_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    return dev;
}

static void
s3_savage_reset(void *priv)
{
    savage_t *dev = (savage_t *) priv;

    s3_savage_engine_sync(dev);
    s3_savage_engine_reset(dev);
    s3_savage_streams_reset(dev);
    s3_savage_legacy_reset(dev);
    s3_savage_legacy_io_set(dev, 0);
    dev->vblank_count   = 0;
    dev->pci_regs[0x04] = 0x07;
    s3_savage_reset_regs(dev);
    s3_savage_io_set(dev);
    s3_savage_updatemapping(dev);
}

static void
s3_savage_close(void *priv)
{
    savage_t *dev = (savage_t *) priv;

    s3_savage_legacy_io_set(dev, 0);
    s3_savage_engine_close(dev);
    svga_close(&dev->svga);
    ddc_close(dev->ddc);
    i2c_gpio_close(dev->i2c);
    i2c_gpio_close(dev->i2c_fp);
    free(dev);
}

static void
s3_savage_speed_changed(void *priv)
{
    savage_t *dev = (savage_t *) priv;

    svga_recalctimings(&dev->svga);
}

static void
s3_savage_force_redraw(void *priv)
{
    savage_t *dev = (savage_t *) priv;

    dev->svga.fullchange = dev->svga.monitor->mon_changeframecount;
}

static const device_config_t s3_savage4_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "savage4",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "Generic",
                .internal_name = "savage4",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = SAVAGE4_GENERIC,
                .size          = 65536,
                .files         = { ROM_SAVAGE4, "" }
            },
            {
                .name          = "Diamond Stealth III S540",
                .internal_name = "stealthiii_s540",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = SAVAGE4_STEALTHIII_S540,
                .size          = 65536,
                .files         = { ROM_STEALTHIII_S540, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 16,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "8 MB",  .value =  8 },
            { .description = "16 MB", .value = 16 },
            { .description = "32 MB", .value = 32 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "render_threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1", .value = 1 },
            { .description = "2", .value = 2 },
            { .description = "4", .value = 4 },
            { .description = ""              }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t s3_savage4_pci_device = {
    .name          = "S3 Savage4 PCI",
    .internal_name = "savage4_pci",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = s3_savage_init,
    .close         = s3_savage_close,
    .reset         = s3_savage_reset,
    .available     = NULL,
    .speed_changed = s3_savage_speed_changed,
    .force_redraw  = s3_savage_force_redraw,
    .config        = s3_savage4_config
};

const device_t s3_savage4_agp_device = {
    .name          = "S3 Savage4 AGP",
    .internal_name = "savage4_agp",
    .flags         = DEVICE_AGP,
    .local         = 0,
    .init          = s3_savage_init,
    .close         = s3_savage_close,
    .reset         = s3_savage_reset,
    .available     = NULL,
    .speed_changed = s3_savage_speed_changed,
    .force_redraw  = s3_savage_force_redraw,
    .config        = s3_savage4_config
};
