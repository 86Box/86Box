/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the EC 1834 COL colour graphics adapter.
 *
 *          A uPD7220 GDC scans and draws in 256 KB of video RAM, which is
 *          four planes of 64 KB. The mode, control and colour registers
 *          select how the board turns the fetched words into dots. All
 *          modes have the raster of a 400 or 480 line monitor, so the
 *          200-line modes of the CGA are drawn with every line twice.
 *
 *          What is left out: the snow and blanking that memory conflicts
 *          cause on the screen, and the scrambled picture that 640x480
 *          gives at half the dot rate.
 *
 * Authors: Falk Ahlendorf
 *
 *          Copyright 2026 Falk Ahlendorf.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/ec1834.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/plat_unused.h>
#include <86box/rom.h>
#include <86box/timer.h>
#include <86box/video.h>
#include "vid_upd7220_rom.h"

#define COL_FONT_PATH "roms/machines/ec1834/col_font.bin"
#define COL_FONT_SIZE 0x1000

/* Mode control register, 3D8h. */
#define MODE_80COL  0x01 /* dots at the full rate */
#define MODE_GRAPH  0x02
#define MODE_BW     0x04 /* for a monochrome monitor only: sets bit 0 of every colour number */
#define MODE_VIDEO  0x08
#define MODE_HIRES  0x10
#define MODE_BLINK  0x20
#define MODE_DMA    0x80

/* Colour select register, 3D9h. */
#define COLOUR_INTENSE 0x10
#define COLOUR_SET     0x20

/* Control register, 3DEh. Bits 0 to 3 are a palette index, a character
   generator line or a selection of planes. */
#define CTRL_INDEX  0x0f
#define CTRL_P0     0x01 /* plane 0 or 2 */
#define CTRL_P1     0x02 /* plane 1 or 3 */
#define CTRL_BOTH   0x04 /* write both groups, only with P0 and P1 */
#define CTRL_GROUP2 0x08 /* read, and write, planes 2 and 3 */
#define CTRL_640400 0x10
#define CTRL_640480 0x20
#define CTRL_CHRGEN 0x40
#define CTRL_CLUT   0x80

/* Status register, 3DAh. Bits 1, 2 and 4 are tied to 0, and bit 7 is the
   monitor coding: 0 for a colour monitor. */
#define STAT_BLANK 0x01
#define STAT_VSYNC 0x08

/* The GDC's 2xWCLK is the 24.6 MHz crystal divided by 8: 3.075 clocks in a
   microsecond, as a fraction. A display word cycle has two of them. */
#define GDC_CLOCK_NUM 123
#define GDC_CLOCK_DEN 40

#define DOTS_PER_CYCLE 16

/* Bit 0 of the status register rises 5120 ns before the horizontal blank. */
#define BLANK_EARLY_CLOCKS 16

/* The line of the monitor while the GDC has not been programmed yet. */
#define IDLE_LINE_CLOCKS 104

/* The attributes' blinker divides VSYNC by 144 (measured on hardware). */
#define BLINK_FRAMES 144

/* A DMA byte takes about nine CPU clocks. This gives the 13 to 15 bytes per
   blank line measured on hardware. */
#define DMA_BYTE_NS 1830

#define COL_BORDER     8
#define COL_MAX_CYCLES 120

/* Wait states in CPU clocks. The access takes a slot of the 320 ns memory
   cycle, and the font EPROM has 350 ns. Estimates. */
#define VRAM_WAIT 1
#define FONT_WAIT 2

typedef struct ec1834_col_t {
    upd7220_t     gdc;
    mem_mapping_t vram_mapping;
    rom_t         font;
    pc_timer_t    line_timer;
    pc_timer_t    gdc_timer;
    pc_timer_t    dma_timer;
    monitor_t    *monitor;

    uint8_t mode;
    uint8_t colour;
    uint8_t ctrl;
    uint8_t pattern;

    uint8_t  clut[16][3]; /* R, G, B as written */
    uint32_t rgb[16];
    uint8_t  chargen[256 * 16];
    uint8_t  vram[4][0x10000];

    /* Line 0 is the first of the vertical back porch, and a line begins with
       its active part, as in the GDC core. */
    uint16_t line;
    uint8_t  phase; /* 0 active, 1 just before the blank, 2 horizontal blank */
    uint8_t  vsync;
    uint32_t frame;

    uint64_t gdc_tsc;
    uint64_t gdc_usec;
    uint64_t gdc_rem;
    uint64_t line_rem;
} ec1834_col_t;

static const video_timings_t timing_ec1834_col = { .type = VIDEO_ISA, .write_b = 8, .write_w = 8, .write_l = 16, .read_b = 8, .read_w = 8, .read_l = 16 };

#ifdef ENABLE_EC1834_COL_LOG
int ec1834_col_do_log = ENABLE_EC1834_COL_LOG;

static void
ec1834_col_log(const char *fmt, ...)
{
    va_list ap;

    if (ec1834_col_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define ec1834_col_log(fmt, ...)
#endif

/* The GDC's clock */

static void
col_gdc_schedule(ec1834_col_t *dev)
{
    const uint32_t clocks = upd7220_next_event(&dev->gdc);
    uint128_t      num;
    uint128_t      den;

    timer_disable(&dev->gdc_timer);
    if (!clocks || !dev->gdc_usec)
        return;

    /* Round up to a whole CPU clock, as the time stamps are in those. */
    num = (uint128_t) clocks * dev->gdc_usec * GDC_CLOCK_DEN - dev->gdc_rem;
    den = (uint128_t) GDC_CLOCK_NUM << 32;
    timer_set_delay_u64(&dev->gdc_timer, (uint64_t) ((num + den - 1) / den) << 32);
}

/* Lets the GDC run up to now. */
static void
col_gdc_sync(ec1834_col_t *dev)
{
    const uint64_t elapsed = (tsc > dev->gdc_tsc) ? (tsc - dev->gdc_tsc) : 0;

    dev->gdc_tsc = tsc;
    if (dev->gdc_usec) {
        const uint64_t den    = dev->gdc_usec * GDC_CLOCK_DEN;
        uint128_t      num    = ((uint128_t) elapsed << 32) * GDC_CLOCK_NUM + dev->gdc_rem;
        const uint64_t clocks = (uint64_t) (num / den);

        dev->gdc_rem = (uint64_t) (num % den);
        if (clocks)
            upd7220_advance(&dev->gdc, (clocks > UINT32_MAX) ? UINT32_MAX : (uint32_t) clocks);
    }
    if (dev->gdc_usec != TIMER_USEC) {
        /* The CPU speed has changed. */
        dev->gdc_usec = TIMER_USEC;
        dev->gdc_rem  = 0;
        dev->line_rem = 0;
    }
    col_gdc_schedule(dev);
}

static void
col_gdc_timer(void *priv)
{
    col_gdc_sync((ec1834_col_t *) priv);
}

/* Video RAM as the GDC addresses it */

/* The board forms the upper address bits by the mode. For the CGA's banks it
   takes AD13 to AD15, where the GDC has the line counter in character display
   cycles, in place of AD12 to AD14. */
static uint16_t
col_vram_addr(const ec1834_col_t *dev, uint32_t addr)
{
    if (dev->ctrl & CTRL_640480)
        return addr & 0xffff;
    if (!(dev->mode & MODE_GRAPH))
        return addr & 0x1fff;
    if ((dev->ctrl & CTRL_640400) || !(dev->mode & MODE_HIRES))
        return (addr & 0x0fff) | ((addr >> 1) & 0x7000);
    return (addr & 0x0fff) | ((addr >> 1) & 0x3000);
}

static void
col_gdc_write(void *priv, uint32_t addr, uint16_t val)
{
    ec1834_col_t  *dev  = (ec1834_col_t *) priv;
    const uint16_t word = col_vram_addr(dev, addr);

    /* One plane of both groups cannot be written: the PROM that gates the
       planes then enables none. The DCP manual (section 7.19.4.7) has no write
       access for these values, and an EC 1834 does the same.
       Values 4 and 12 follow the manual, which has no write access for them
       either. The one EC 1834 measured writes all four planes there. */
    if ((dev->ctrl & CTRL_BOTH) && (!(dev->ctrl & CTRL_P0) != !(dev->ctrl & CTRL_P1)))
        return;

    for (int group = 0; group < 2; group++) {
        if (!(dev->ctrl & CTRL_BOTH) && (group != !!(dev->ctrl & CTRL_GROUP2)))
            continue;
        if (dev->ctrl & CTRL_P0)
            dev->vram[group * 2][word] = val & 0xff;
        if (dev->ctrl & CTRL_P1)
            dev->vram[group * 2 + 1][word] = val >> 8;
    }
}

static uint16_t
col_gdc_read(void *priv, uint32_t addr)
{
    ec1834_col_t  *dev   = (ec1834_col_t *) priv;
    const uint16_t word  = col_vram_addr(dev, addr);
    const int      group = (dev->ctrl & CTRL_GROUP2) ? 2 : 0;
    uint16_t       val;

    /* The character generator takes the pattern register while the GDC reads
       a character code from the video RAM. */
    if (dev->ctrl & CTRL_CHRGEN)
        dev->chargen[(dev->vram[0][word] << 4) | (dev->ctrl & CTRL_INDEX)] = dev->pattern;

    val = dev->vram[group][word] | (dev->vram[group + 1][word] << 8);

    /* The board has a write pulse after each read of the GDC, whether it wants
       to write or not. The GDC then still has the word on the bus, so that it
       goes to all selected planes: with both groups selected, reading copies
       one to the other. Measured on an EC 1834 with RDAT. */
    col_gdc_write(dev, addr, val);

    return val;
}

/* Video RAM and font as the CPU sees them. It reaches the first 16K words of
   planes 0 (even addresses) and 1 (odd addresses). */

static uint8_t
col_vram_readb(uint32_t addr, void *priv)
{
    ec1834_col_t *dev = (ec1834_col_t *) priv;

    col_gdc_sync(dev);
    cycles -= VRAM_WAIT;

    return dev->vram[addr & 1][(addr & 0x7fff) >> 1];
}

static uint16_t
col_vram_readw(uint32_t addr, void *priv)
{
    ec1834_col_t *dev = (ec1834_col_t *) priv;

    col_gdc_sync(dev);
    cycles -= VRAM_WAIT;

    return dev->vram[addr & 1][(addr & 0x7fff) >> 1] | (dev->vram[(addr + 1) & 1][((addr + 1) & 0x7fff) >> 1] << 8);
}

static void
col_vram_writeb(uint32_t addr, uint8_t val, void *priv)
{
    ec1834_col_t *dev = (ec1834_col_t *) priv;

    col_gdc_sync(dev);
    cycles -= VRAM_WAIT;

    dev->vram[addr & 1][(addr & 0x7fff) >> 1] = val;
}

static void
col_vram_writew(uint32_t addr, uint16_t val, void *priv)
{
    ec1834_col_t *dev = (ec1834_col_t *) priv;

    col_gdc_sync(dev);
    cycles -= VRAM_WAIT;

    dev->vram[addr & 1][(addr & 0x7fff) >> 1]             = val & 0xff;
    dev->vram[(addr + 1) & 1][((addr + 1) & 0x7fff) >> 1] = val >> 8;
}

/* A12 to A14 are not decoded: the font repeats from A0000h to A7FFFh. */
static uint8_t
col_font_readb(uint32_t addr, void *priv)
{
    const ec1834_col_t *dev = (ec1834_col_t *) priv;

    cycles -= FONT_WAIT;

    return dev->font.rom[addr & (COL_FONT_SIZE - 1)];
}

/* DMA channel 1 */

static int
col_dma_active(const ec1834_col_t *dev)
{
    return dev->gdc.dma_drq && (dev->mode & MODE_DMA) && (dev->ctrl & CTRL_640480);
}

static void
col_dma_update(ec1834_col_t *dev)
{
    const int active = col_dma_active(dev);

    dma_set_drq(1, active);
    if (!active)
        timer_disable(&dev->dma_timer);
    else if (!timer_is_enabled(&dev->dma_timer))
        timer_set_delay_u64(&dev->dma_timer, TIMER_USEC * DMA_BYTE_NS / 1000);
}

static void
col_drq_changed(void *priv, UNUSED(int level))
{
    col_dma_update((ec1834_col_t *) priv);
}

static void
col_dma_timer(void *priv)
{
    ec1834_col_t *dev = (ec1834_col_t *) priv;

    col_gdc_sync(dev);
    if (!col_dma_active(dev))
        return;

    timer_advance_u64(&dev->dma_timer, TIMER_USEC * DMA_BYTE_NS / 1000);

    if (dev->gdc.cr & 0x80) { /* DMAR, else DMAW */
        if (dma_channel_writable(1))
            (void) dma_channel_write(1, upd7220_dack_read(&dev->gdc));
    } else if (dma_channel_readable(1)) {
        const int val = dma_channel_read(1);

        if (val != DMA_NODATA)
            upd7220_dack_write(&dev->gdc, (val & DMA_VERIFY) ? 0xff : (val & 0xff));
    }
    col_gdc_schedule(dev);
}

/* Registers */

/* The latches hold the intensities inverted. */
static void
col_clut_write(ec1834_col_t *dev, int gun, uint8_t val)
{
    const uint8_t index = dev->ctrl & CTRL_INDEX;
    uint8_t      *entry = dev->clut[index];

    if (!(dev->ctrl & CTRL_CLUT))
        return;

    entry[gun]      = val & 0x0f;
    dev->rgb[index] = ((15 - entry[0]) * 0x110000) | ((15 - entry[1]) * 0x1100) | ((15 - entry[2]) * 0x11);
}

static void
col_out(uint16_t addr, uint8_t val, void *priv)
{
    ec1834_col_t *dev = (ec1834_col_t *) priv;

    ec1834_col_log("COL: [W] %03X = %02X\n", addr, val);

    col_gdc_sync(dev);

    switch (addr) {
        case 0x3d0 ... 0x3d3: /* A0 is not decoded */
            upd7220_write(&dev->gdc, (addr >> 1) & 1, val);
            col_gdc_schedule(dev);
            break;
        case 0x3d8:
            dev->mode = val;
            col_dma_update(dev);
            break;
        case 0x3d9:
            dev->colour = val;
            break;
        case 0x3db:
            col_clut_write(dev, 0, val);
            break;
        case 0x3dc:
            dev->pattern = val;
            break;
        case 0x3dd:
            col_clut_write(dev, 1, val);
            break;
        case 0x3de:
            dev->ctrl = val;
            col_dma_update(dev);
            break;
        case 0x3df:
            col_clut_write(dev, 2, val);
            break;
        default:
            break;
    }
}

static int
col_line_active(const ec1834_col_t *dev)
{
    return (dev->line >= dev->gdc.vbp) && (dev->line < (dev->gdc.vbp + dev->gdc.al));
}

static uint8_t
col_in(uint16_t addr, void *priv)
{
    ec1834_col_t *dev = (ec1834_col_t *) priv;
    uint8_t       ret = 0xff;

    switch (addr) {
        case 0x3d0 ... 0x3d3:
            col_gdc_sync(dev);
            ret = upd7220_read(&dev->gdc, (addr >> 1) & 1);
            col_gdc_schedule(dev);
            break;
        case 0x3da:
            ret = 0x00;
            if (!dev->gdc.de || dev->phase || !col_line_active(dev))
                ret |= STAT_BLANK;
            if (dev->vsync)
                ret |= STAT_VSYNC;
            break;
        default: /* The other registers are write-only. */
            break;
    }

    return ret;
}

/* Picture */

static void
col_render_alpha(const ec1834_col_t *dev, uint32_t *dst, uint32_t addr, unsigned row, int cursor, int width)
{
    const uint16_t word = col_vram_addr(dev, addr);
    const uint8_t  attr = dev->vram[1][word];
    uint8_t        dots = dev->chargen[(dev->vram[0][word] << 4) | (row & 15)];
    uint8_t        bg   = attr >> 4;
    uint32_t       cols[2];

    if (dev->mode & MODE_BLINK) {
        if ((attr & 0x80) && ((dev->frame % BLINK_FRAMES) >= (BLINK_FRAMES / 2)))
            dots = 0;
        bg &= 7;
    }
    /* The cursor inverts what the blinker leaves. */
    if (cursor)
        dots ^= 0xff;

    cols[0] = dev->rgb[bg];
    cols[1] = dev->rgb[attr & 15];
    for (int x = 0; x < (8 * width); x++)
        dst[x] = cols[(dots >> (7 - (x / width))) & 1];
}

/* The CGA's packing: the byte at the even address first, bit 7 leftmost. */
static void
col_render_graph(const ec1834_col_t *dev, uint32_t *dst, uint32_t addr)
{
    const uint16_t word   = col_vram_addr(dev, addr);
    const uint16_t dots   = (dev->vram[0][word] << 8) | dev->vram[1][word];
    const uint8_t  colour = dev->colour & 15;
    uint8_t        set    = 0;

    if (dev->mode & MODE_HIRES) {
        for (int x = 0; x < 16; x++)
            dst[x] = dev->rgb[((dots >> (15 - x)) & 1) ? colour : 0];
        return;
    }

    if (dev->colour & COLOUR_SET)
        set |= 1;
    if (dev->colour & COLOUR_INTENSE)
        set |= 8;
    for (int x = 0; x < 8; x++) {
        const uint8_t dot = (dots >> (14 - x * 2)) & 3;

        dst[x * 2] = dst[x * 2 + 1] = dev->rgb[dot ? ((dot << 1) | set) : colour];
    }
}

/* A plane for each bit of the colour number, bit 0 leftmost. */
static void
col_render_planes(const ec1834_col_t *dev, uint32_t *dst, uint32_t addr, int width)
{
    const uint16_t word = addr & 0xffff;

    for (int x = 0; x < (8 * width); x++) {
        const int bit = x / width;
        int       dot = 0;

        for (int plane = 0; plane < 4; plane++)
            dot |= ((dev->vram[plane][word] >> bit) & 1) << plane;
        dst[x] = dev->rgb[dot];
    }
}

static int
col_width(const ec1834_col_t *dev)
{
    return MIN(dev->gdc.aw, COL_MAX_CYCLES) * DOTS_PER_CYCLE;
}

static void
col_render_line(ec1834_col_t *dev, unsigned y)
{
    const upd7220_t       *gdc    = &dev->gdc;
    uint32_t              *dst    = dev->monitor->target_buffer->line[y + COL_BORDER];
    const int              count  = MIN(gdc->aw, COL_MAX_CYCLES);
    const int              planes = !!(dev->ctrl & CTRL_640480);
    const int              graph  = !!(dev->mode & MODE_GRAPH);
    const int              pair   = (planes || !graph) && (dev->mode & MODE_80COL);
    /* The GDC puts its line counter on AD13 to AD15 in character mode only. In
       mixed mode they stay address bits (NEC data sheet), also in an area of
       characters. A real EC 1834 shows a steady picture in mixed mode. */
    const int              lines  = (gdc->mode & 0x22) == 0x20;
    upd7220_display_line_t line;

    memset(dst, 0, (col_width(dev) + COL_BORDER * 2) * sizeof(uint32_t));
    dst += COL_BORDER;

    /* The graphics bit blackens the 640x480 picture (seen on hardware). */
    if (!gdc->de || !(dev->mode & MODE_VIDEO) || (planes && graph) || !upd7220_get_display_line(gdc, y, &line))
        return;

    for (int cycle = 0; cycle < count; cycle++, dst += DOTS_PER_CYCLE) {
        /* Zoom holds an address for several cycles. */
        uint32_t addr = line.addr + (uint32_t) (cycle / (gdc->disp + 1)) * line.step;
        uint32_t lc   = 0;
        unsigned row;

        if (lines) {
            /* The line counter replaces the upper address bits. */
            addr &= 0x1fff;
            lc  = (uint32_t) line.row_line << 13;
            row = line.row_line;
        } else
            row = (addr >> 13) & 15;

        /* The board reads two words at once and picks them by its own timing
           in a wide display, which ignores bit 0 of the address. */
        if (pair) {
            for (int half = 0; half < 2; half++) {
                const uint32_t word = (addr & ~1u) | half;

                if (planes)
                    col_render_planes(dev, dst + half * 8, word, 1);
                else
                    col_render_alpha(dev, dst + half * 8, word | lc, row, upd7220_cursor_visible(gdc, &line, word, dev->frame), 1);
            }
            continue;
        }

        if (line.step == 2)
            addr = (addr & ~1u) | (cycle & 1);
        if (planes)
            col_render_planes(dev, dst, addr, 2);
        else if (graph)
            col_render_graph(dev, dst, addr | lc);
        else
            col_render_alpha(dev, dst, addr | lc, row, upd7220_cursor_visible(gdc, &line, addr, dev->frame), 2);
    }
}

static void
col_blit(ec1834_col_t *dev)
{
    monitor_t *monitor = dev->monitor;
    const int  w       = col_width(dev);
    const int  h       = dev->gdc.al;
    const int  border  = enable_overscan ? COL_BORDER : 0;
    const int  xsize   = w + border * 2;
    const int  ysize   = h + border * 2;

    if ((monitor->mon_xsize != xsize) || (monitor->mon_ysize != ysize) || video_force_resize_get_monitor(monitor)) {
        monitor->mon_xsize = xsize;
        monitor->mon_ysize = ysize;
        set_screen_size_monitor(xsize, ysize, monitor);
        video_force_resize_set_monitor(0, monitor);
    }

    video_blit_memtoscreen_monitor(COL_BORDER - border, COL_BORDER - border, xsize, ysize, monitor);
    frames++;

    monitor->mon_res_x = w;
    monitor->mon_res_y = h;
    if (dev->ctrl & CTRL_640480)
        monitor->mon_bpp = 4;
    else if (dev->mode & MODE_GRAPH) {
        monitor->mon_bpp = (dev->mode & MODE_HIRES) ? 1 : 2;
        if (!(dev->mode & MODE_HIRES))
            monitor->mon_res_x /= 2;
        if (!(dev->ctrl & CTRL_640400))
            monitor->mon_res_y /= 2;
    } else {
        monitor->mon_bpp = 0;
        monitor->mon_res_x /= (dev->mode & MODE_80COL) ? 8 : 16;
        monitor->mon_res_y /= MAX(dev->gdc.lr, 1);
    }
}

/* Raster */

static void
col_line_begin(ec1834_col_t *dev)
{
    const upd7220_t *gdc   = &dev->gdc;
    const int        end   = gdc->vbp + gdc->al;
    const int        total = end + gdc->vfp + gdc->vs;

    if (++dev->line >= total) {
        /* The GDC reads the display areas for the next frame here, so writes
           to them do not show before that. */
        dev->line = 0;
        upd7220_latch_partitions(&dev->gdc, 0x0f);
    }

    /* Keep the GDC's own idea of the raster in step. */
    if (gdc->bus_line != dev->line)
        upd7220_set_bus_position(&dev->gdc, 0, dev->line);

    if (dev->line == (end + gdc->vfp)) {
        dev->vsync = 1;
        dev->frame++;
    } else if (dev->line < (end + gdc->vfp))
        dev->vsync = 0;

    if (dev->monitor->target_buffer == NULL)
        return;

    if (col_line_active(dev)) {
        if (dev->line == gdc->vbp) {
            video_wait_for_buffer_monitor(dev->monitor);
            for (int y = 0; y < COL_BORDER; y++) {
                memset(dev->monitor->target_buffer->line[y], 0, (col_width(dev) + COL_BORDER * 2) * sizeof(uint32_t));
                memset(dev->monitor->target_buffer->line[gdc->al + COL_BORDER + y], 0, (col_width(dev) + COL_BORDER * 2) * sizeof(uint32_t));
            }
        }
        col_render_line(dev, dev->line - gdc->vbp);
    } else if (dev->line == end)
        col_blit(dev);
}

static void
col_line_timer(void *priv)
{
    ec1834_col_t    *dev = (ec1834_col_t *) priv;
    const upd7220_t *gdc = &dev->gdc;
    uint32_t         clocks;
    uint64_t         num;

    col_gdc_sync(dev);

    /* Without a SYNC, the GDC's counters stand still. */
    if (!gdc->aw || !gdc->al) {
        dev->phase = 2;
        dev->vsync = 0;
        clocks     = IDLE_LINE_CLOCKS;
    } else {
        const uint32_t early = MIN(BLANK_EARLY_CLOCKS, gdc->aw);

        dev->phase = (dev->phase + 1) % 3;
        if (dev->phase == 0) {
            col_line_begin(dev);
            clocks = gdc->aw * 2 - early;
        } else if (dev->phase == 1)
            clocks = early;
        else
            clocks = (gdc->hfp + gdc->hs + gdc->hbp) * 2;
        upd7220_set_retrace(&dev->gdc, dev->phase == 2, dev->vsync, !col_line_active(dev));
        col_gdc_schedule(dev);
    }

    num           = clocks * TIMER_USEC * GDC_CLOCK_DEN + dev->line_rem;
    dev->line_rem = num % GDC_CLOCK_NUM;
    timer_advance_u64(&dev->line_timer, num / GDC_CLOCK_NUM);
}

/* Device */

/* RESET clears the mode register only. */
static void
col_reset(void *priv)
{
    ec1834_col_t *dev = (ec1834_col_t *) priv;

    dev->mode = 0x00;
    col_dma_update(dev);
}

static void
col_speed_changed(void *priv)
{
    col_gdc_sync((ec1834_col_t *) priv);
}

static void
col_force_redraw(void *priv)
{
    const ec1834_col_t *dev = (ec1834_col_t *) priv;

    video_force_resize_set_monitor(1, dev->monitor);
}

static void *
ec1834_col_init(UNUSED(const device_t *info))
{
    ec1834_col_t *dev = (ec1834_col_t *) calloc(1, sizeof(ec1834_col_t));

    if (rom_init(&dev->font, COL_FONT_PATH, 0xa0000, COL_FONT_SIZE, COL_FONT_SIZE - 1, 0, MEM_MAPPING_EXTERNAL) < 0) {
        free(dev);
        return NULL;
    }
    mem_mapping_set_handler(&dev->font.mapping, col_font_readb, NULL, NULL, NULL, NULL, NULL);
    mem_mapping_set_p(&dev->font.mapping, dev);
    mem_mapping_set_exec(&dev->font.mapping, NULL);
    mem_mapping_set_addr(&dev->font.mapping, 0xa0000, 0x8000);

    dev->monitor                 = video_monitor_pending;
    dev->monitor->mon_overscan_x = dev->monitor->mon_overscan_y = COL_BORDER * 2;
    video_inform_card(NULL, &timing_ec1834_col, VIDEO_FLAG_TYPE_CGA, dev->monitor);

    timer_add(&dev->line_timer, col_line_timer, dev, 0);
    timer_add(&dev->gdc_timer, col_gdc_timer, dev, 0);
    timer_add(&dev->dma_timer, col_dma_timer, dev, 0);

    upd7220_init(&dev->gdc, upd7220, dev, col_gdc_read, col_gdc_write);
    upd7220_configure_microcode(&dev->gdc, NULL);
    dev->gdc.drq_changed = col_drq_changed;
    upd7220_set_options(&dev->gdc, UPD7220_OPT_DMA_ALL_VBLANK);
    upd7220_enable_bus_timing(&dev->gdc, 1);
    dev->gdc_tsc = tsc;

    for (int i = 0; i < 16; i++)
        dev->rgb[i] = 0xffffff;

    mem_mapping_add(&dev->vram_mapping, 0xb8000, 0x8000,
                    col_vram_readb, col_vram_readw, NULL,
                    col_vram_writeb, col_vram_writew, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, dev);

    /* An access to 3D4h or 3D5h raises an NMI on the board. */
    io_sethandler(0x03d0, 4, col_in, NULL, NULL, col_out, NULL, NULL, dev);
    io_sethandler(0x03d8, 8, col_in, NULL, NULL, col_out, NULL, NULL, dev);

    timer_set_delay_u64(&dev->line_timer, TIMER_USEC);

    return dev;
}

static void
ec1834_col_close(void *priv)
{
    ec1834_col_t *dev = (ec1834_col_t *) priv;

    free(dev->font.rom);
    free(dev);
}

static int
ec1834_col_available(void)
{
    return rom_present(COL_FONT_PATH);
}

const device_t ec1834_col_device = {
    .name          = "Robotron EC 1834 COL (K7033.10)",
    .internal_name = "ec1834_col",
    .flags         = 0,
    .local         = 0,
    .init          = ec1834_col_init,
    .close         = ec1834_col_close,
    .reset         = col_reset,
    .available     = ec1834_col_available,
    .speed_changed = col_speed_changed,
    .force_redraw  = col_force_redraw,
    .config        = upd7220_config
};
