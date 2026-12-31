/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Number Nine Revolution 3D: "Ticket to Ride" (I-128 Series 3,
 *          PCI 105D:493D) with an IBM RGB526 RAMDAC and 8 MB of WRAM.
 *
 *          Implemented: PCI configuration, the relocatable register
 *          blocks, both linear memory windows, the XY window, the VGA
 *          core, the native CRT controller, the 2D drawing engine (BITBLT,
 *          LINE, ELINE, PLINE, host transfers), blending, the 3D engine
 *          (LINE_3D, TRIAN_3D, texture palettes), the display list processor
 *          (register and XY formats), the YUV conversion of the memory
 *          windows and interrupts.
 *          The 2D data cache follows the Windows 95 driver, version
 *          1.061.142.
 *          Not implemented: bus master DMA, for which no use was found in
 *          that driver, and the 8 KB texture cache.
 *
 *          Register layout: "I-128 Series 3 Technical Reference Manual"
 *          (Number Nine, 1997). The surviving copy is a draft of the Ticket
 *          to Ride IV manual with its changes marked; the deleted text is
 *          the Ticket to Ride. Texture clamping, back face culling, 3D
 *          colour keys, fog tables, floating point colours, 8-bit palettes
 *          and text display lists are all additions for the later chip and
 *          must not work here.
 *
 *          Behaviour that the manual leaves open, or gets wrong for this
 *          chip, was measured on a real 8 MB PCI board (chip revision 1)
 *          by comparing its frame buffer with this code's, pixel by pixel.
 *
 *          Measured, 2D and general:
 *            - power-on register values, PCI configuration, SSWTCH
 *              reading back in both halves;
 *            - register blocks are off until CONFIG1 enables them;
 *            - the RAMDAC reference is 25.175 MHz;
 *            - CRT_LCNT counts from 1, starting at vertical blank;
 *            - a BITBLT running right to left takes its corner as a byte
 *              address: pixels end at byte x * bpp, not x * bpp + bpp - 1;
 *            - how far copies read ahead of what they write, which matters
 *              when they overlap;
 *            - the layout of patterns in video memory;
 *            - the rows of a packed stipple follow each other, padded to
 *              32 bits, whatever DE_SPTCH says; the bits run from bit 0 up
 *              and start at XY0 taken in pixels of the destination size;
 *            - plain copies ignore SSIZE, vertex colours follow it
 *              (measured);
 *            - the position a PLINE continues from after every command;
 *            - what a direction does to fills and colour patterns, and
 *              where rows drawn from their right end are clipped;
 *            - LINE and ELINE step on an exact tie only when drawing to the
 *              right;
 *            - colour keys 4-7 draw when source != key, dest != key,
 *              source == key and dest == key;
 *            - XY4 (Y zoom) had no effect on a plain copy;
 *            - FLOW.CLP is set after any clipped command;
 *            - line patterns are only taken over by a command with PRST;
 *            - packed stipples in video memory stop after 1024 or 1920
 *              bits;
 *            - the YUV conversion, with its tables and rounding;
 *            - the time 2D commands and display list entries take.
 *
 *          Measured, 3D:
 *            - blending at 16 bpp uses colours as factors without scaling
 *              them to 8 bits, which is why real boards lose scenery that
 *              is drawn with multiplied light maps;
 *            - fog, modulation, decal, alpha, dithering and depth;
 *            - the single precision arithmetic of the triangle setup, and
 *              the number of bits every value keeps from there on;
 *            - colours that run just past the end of their range;
 *            - texel positions, filter weights, the choice of maps and the
 *              precision of the perspective division;
 *            - the time triangles take.
 *
 *          Known differences: the texture cache sometimes keeps a texel of the
 *          block before, about one in 40 in every 64th row, and a missed
 *          texel can disturb a colour beside it; both depend on the order of
 *          reads. 32-bit depth, for which no use was found in the drivers,
 *          does not work as the manual says. Stipples from video memory
 *          always run to the right and down; on the chip a direction makes it
 *          read only the first blocks and repeat old ones after that. Block
 *          writes that also blend or compare the destination with a colour
 *          key, and keyed copies from the right end wider than the 2D cache,
 *          go wrong on the chip in ways not copied here. Some triangles that
 *          begin a whole number of lines above the screen, with a steep edge,
 *          stop the real engine; here they are drawn.
 *
 * Authors: Z2k Retro and contributors.
 *
 *          Copyright 2026 Z2k Retro.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/i2c.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/plat.h>
#include <86box/plat_fallthrough.h>
#include <86box/thread.h>
#include <86box/plat_unused.h>
#include <86box/rom.h>
#include <86box/timer.h>
#include <86box/video.h>
#include <86box/vid_ddc.h>
#include <86box/vid_svga.h>
#include <86box/vid_svga_render.h>

#define ROM_REVOLUTION3D "roms/video/number9/revolution3d_30303.bin"

#define VRAM_SIZE        (8 << 20)

/* I/O block (BAR5). */
#define IO_RBASE_G  0x00
#define IO_RBASE_W  0x04
#define IO_RBASE_D  0x08
#define IO_RBASE_C  0x0c
#define IO_RBASE_I  0x10
#define IO_RBASE_E  0x14
#define IO_ID       0x18
#define IO_CONFIG1  0x1c
#define IO_CONFIG2  0x20
#define IO_SGRAM    0x24
#define IO_SSWTCH   0x28
#define IO_DDC      0x2c
#define IO_VGA_CTRL 0x30
#define IO_MW1      0x40
#define IO_BIOS1    0x68
#define IO_DAC      0x80

#define CFG1_EG     0x00000100
#define CFG1_EW     0x00000200
#define CFG1_ED     0x00000400
#define CFG1_EI     0x00001000
#define CFG1_EE     0x00002000
#define CFG1_EW0    0x00010000
#define CFG1_EW1    0x00020000
#define CFG1_EXA    0x00100000

#define VGA_MEM_MUX 0x01
#define VGA_EN      0x02
#define VGA_VID_MUX 0x04
#define VGA_MEM_EN  0x08
#define VGA_VDE     0x80

/* Global block, dword numbers. */
#define G_INT_VCNT (0x20 >> 2)
#define G_INT_HCNT (0x24 >> 2)
#define G_DB_ADR   (0x28 >> 2)
#define G_DB_PTCH  (0x2c >> 2)
#define G_CRT_HAC  (0x30 >> 2)
#define G_CRT_HBL  (0x34 >> 2)
#define G_CRT_VAC  (0x40 >> 2)
#define G_CRT_VBL  (0x44 >> 2)
#define G_CRT_LCNT (0x50 >> 2)
#define G_CRT_ZOOM (0x54 >> 2)
#define G_CRT_1CON (0x58 >> 2)
#define G_CRT_2CON (0x5c >> 2)

/* Memory window registers, dword numbers within one window. */
#define MW_CTRL  0
#define MW_AD    1
#define MW_SZ    2
#define MW_ORG   4
#define MW_ORG_B 5
#define MW_MASK  9
#define MW_REGS  10

/* Drawing engine, dword numbers. */
#define DE_INTP      (0x000 >> 2)
#define DE_INTM      (0x004 >> 2)
#define DE_FLOW      (0x008 >> 2)
#define DE_BUSY      (0x00c >> 2)
#define DE_XYW_AD    (0x010 >> 2)
#define DE_BUF_CTRL  (0x020 >> 2)
#define DE_SORG      (0x028 >> 2)
#define DE_DORG      (0x02c >> 2)
#define DE_SPTCH     (0x040 >> 2)
#define DE_DPTCH     (0x044 >> 2)
#define DE_CMD       (0x048 >> 2)
#define DE_CMD_OPC   (0x050 >> 2)
#define DE_CMD_ROP   (0x054 >> 2)
#define DE_CMD_STYLE (0x058 >> 2)
#define DE_CMD_PATRN (0x05c >> 2)
#define DE_CMD_CLP   (0x060 >> 2)
#define DE_CMD_HDF   (0x064 >> 2)
#define DE_FORE      (0x068 >> 2)
#define DE_BACK      (0x06c >> 2)
#define DE_MASK      (0x070 >> 2)
#define DE_KEY       (0x074 >> 2)
#define DE_LPAT      (0x078 >> 2)
#define DE_PCTRL     (0x07c >> 2)
#define DE_CLPTL     (0x080 >> 2)
#define DE_CLPBR     (0x084 >> 2)
#define DE_XY0       (0x088 >> 2)
#define DE_XY1       (0x08c >> 2)
#define DE_XY2       (0x090 >> 2)
#define DE_XY3       (0x094 >> 2)
#define DE_XY4       (0x098 >> 2)
#define DE_DL_ADR    (0x0f8 >> 2)
#define DE_DL_CNTRL  (0x0fc >> 2)
#define DE_ALPHA     (0x128 >> 2)
#define DE_CMD_3D    (0x168 >> 2)
#define DE_ACNTRL    (0x16c >> 2)
#define DE_CP0       (0x178 >> 2)
#define DE_3D_TRIG   (0x1dc >> 2)
#define DE_REGS      (0x200 >> 2)

#define OPC(cmd)     ((cmd) & 0xff)
#define OPC_NOOP     0x00
#define OPC_BITBLT   0x01
#define OPC_LINE     0x02
#define OPC_ELINE    0x03
#define OPC_PLINE    0x05
#define OPC_RXFER    0x06
#define OPC_WXFER    0x07
#define OPC_LINE_3D  0x08
#define OPC_TRIAN_3D 0x09
#define OPC_INV_TEX  0x0a
#define OPC_LD_TPAL  0x0b

/* Times in us, measured with probes 8 and 9 on a real card: long display lists of one
   command, so that nothing but the chip is in them. A triangle takes TRI, and
   for each line ROW and each pixel PIXEL. */
#define T2R_SPIN_US      5.0
#define T2R_TIME_TRI     1.0
#define T2R_TIME_ROW     0.219
#define T2R_TIME_ROW_Z   0.077 /* more, with depth but no texture */
#define T2R_TIME_ROW_T   0.635 /* instead, with a texture */
#define T2R_TIME_PIXEL   0.03125
#define T2R_TIME_PIXEL_T 0.0355
#define T2R_TIME_BLEND32 0.004
/* 2D lines: per pixel, and more for each step to another row. */
#define T2R_TIME_LINE    0.39
#define T2R_TIME_LINE_P  0.03125
#define T2R_TIME_LINE_Y  0.016
#define T2R_TIME_LINE_Y4 0.0293 /* at 32 bpp */
/* Reading an entry of a display list, and each register that it sets. */
#define T2R_TIME_LIST   0.245
#define T2R_TIME_LIST_R 0.095

/* Copies through a stipple in video memory stop early on the real card. It gets
   1024 bits into the stipple, or 1920 if a whole number of rows is 1024 bits
   long, less the bits by which the source starts inside 16 bytes. The last 16
   bytes that would be drawn are missing. Rows of 64 and 128 bits are complete.
   Found with 622 copies on a card, which all agree. A source that starts below
   row 0 was complete, too.
   Returns how many bits of the stipple are used, or 0 for all. */
static int
t2r_stipple_limit(int srow, int sx, int sy, int bytes)
{
    int shift = (sx * bytes * 8) & 127;

    if (sy || !(128 % srow))
        return 0;
    return (((1024 % srow) || shift) ? 1024 : 1920) - shift;
}

/* And how much of a row is drawn then. */
static int
t2r_stipple_width(int left, int srow, int w, int x, int bytes)
{
    int ppw = 16 / bytes;
    int off = x & (ppw - 1);

    if (left >= srow)
        return w;
    if (left <= 0)
        return 0;
    left = (((off + left) / ppw) - 1) * ppw - off;
    return (left < 0) ? 0 : MIN(left, w);
}

/* 2D areas: a start, and for each row a time that depends on its bytes. The
   rows are what the card needed, with straight lines in between. */
typedef struct {
    int    bytes;
    double us;
} t2r_row_time_t;

enum { T2R_2D_FILL = 0,
       T2R_2D_BLOCK,
       T2R_2D_DST,
       T2R_2D_COPY,
       T2R_2D_COPYDST,
       T2R_2D_STIPPLE };

static const double t2r_2d_start[] = { 0.31, 0.40, 0.31, 0.34, 0.34, 0.47 };

static const t2r_row_time_t t2r_2d_row[][35] = {
    { { 0, 0.2501 }, { 160, 0.2511 }, { 176, 0.259 }, { 256, 0.3344 }, { 260, 0.4923 }, { 336, 0.5002 }, { 384, 0.5329 }, { 512, 0.6658 }, { 516, 0.8127 }, { 592, 0.8228 }, { 768, 0.9955 }, { 832, 1.153 }, { 1024, 1.321 }, { 1152, 1.525 }, { 1280, 1.649 }, { 4096, 5.283 } },
    { { 0, 0.2209 }, { 1024, 0.2241 }, { 1152, 0.2299 }, { 2048, 0.3359 }, { 4096, 0.6668 } },
    { { 0, 0.2503 }, { 64, 0.2532 }, { 68, 0.2821 }, { 80, 0.2821 }, { 84, 0.3124 }, { 96, 0.3124 }, { 128, 0.3765 }, { 132, 0.5354 }, { 144, 0.5354 }, { 176, 0.5777 }, { 256, 0.7423 }, { 260, 0.9108 }, { 288, 0.9197 }, { 384, 1.105 }, { 388, 1.272 }, { 432, 1.307 }, { 512, 1.47 }, { 516, 1.64 }, { 560, 1.673 }, { 640, 1.836 }, { 704, 2.07 }, { 768, 2.203 }, { 832, 2.436 }, { 896, 2.565 }, { 960, 2.801 }, { 1024, 2.931 }, { 4096, 11.69 } },
    { { 0, 0.5197 }, { 112, 0.5217 }, { 116, 0.7423 }, { 128, 0.7423 }, { 132, 0.9402 }, { 224, 0.9396 }, { 228, 1.158 }, { 240, 1.158 }, { 244, 1.37 }, { 336, 1.371 }, { 340, 1.569 }, { 352, 1.569 }, { 356, 1.779 }, { 448, 1.78 }, { 452, 1.98 }, { 464, 1.98 }, { 468, 2.194 }, { 560, 2.198 }, { 592, 2.608 }, { 640, 2.611 }, { 704, 3.02 }, { 768, 3.022 }, { 832, 3.442 }, { 896, 3.445 }, { 960, 3.851 }, { 1024, 4.057 }, { 1152, 4.685 }, { 1792, 6.76 }, { 2048, 8.015 }, { 4096, 15.48 } },
    { { 0, 0.5195 }, { 80, 0.519 }, { 96, 0.5335 }, { 112, 0.5825 }, { 116, 0.743 }, { 128, 0.743 }, { 132, 1.129 }, { 208, 1.13 }, { 224, 1.172 }, { 228, 1.33 }, { 240, 1.33 }, { 244, 1.714 }, { 320, 1.719 }, { 336, 1.76 }, { 352, 1.92 }, { 356, 2.296 }, { 432, 2.303 }, { 448, 2.35 }, { 464, 2.509 }, { 468, 2.886 }, { 560, 2.936 }, { 576, 3.101 }, { 580, 3.476 }, { 640, 3.479 }, { 704, 4.059 }, { 768, 4.069 }, { 832, 4.651 }, { 896, 4.704 }, { 960, 5.248 }, { 1024, 5.447 }, { 1152, 6.414 }, { 1792, 9.412 }, { 2048, 11.13 }, { 4096, 21.72 } },
    { { 0, 0.524 }, { 256, 0.544 }, { 512, 0.881 }, { 960, 1.546 }, { 1920, 2.862 }, { 2560, 3.54 }, { 4000, 5.52 } }
};

static double
t2r_2d_time(int kind, int bytes, int rows)
{
    const t2r_row_time_t *t = t2r_2d_row[kind];

    while (t[2].bytes && (bytes > t[1].bytes))
        t++;
    return t2r_2d_start[kind] + (rows * (t[0].us + (((double) (bytes - t[0].bytes) * (t[1].us - t[0].us)) / (t[1].bytes - t[0].bytes))));
}

/* The 2D data cache, filled through the XY window while no transfer runs. The
   Windows driver uses it as two halves of 64 bytes. */
#define CACHE_SIZE    128
#define BUF_SEN(buf)  (((buf) >> 8) & 3)
#define SEN_CACHE     3
#define BUF_CS        0x20000000 /* XY window writes go to the texel cache */

#define CMD_SOLID     0x00010000
#define CMD_TRNSP     0x00020000
#define CMD_STPLE     0x00080000 /* either stipple format */
#define CMD_STPLE_8   0x00040000 /* padded to 8 bits instead of 32 */
#define CMD_CLIP(cmd) (((cmd) >> 21) & 3)
#define CMD_CSTOP     0x00800000
#define CMD_APAT(cmd) (((cmd) >> 24) & 3)
#define CMD_NLST      0x04000000
#define CMD_PRST      0x08000000

#define GINT_VB       0x01
#define GINT_HB       0x02
#define INT_DD        0x01
#define INT_CL        0x02

typedef struct t2r_t {
    svga_t        svga;
    rom_t         bios_rom;
    mem_mapping_t reg_mapping;
    mem_mapping_t mw_mapping[2];
    mem_mapping_t xyw_mapping;

    uint8_t  pci_slot;
    uint8_t  irq_state;
    uint8_t  pci_command;
    uint8_t  int_line;
    uint32_t bar[6];
    uint32_t rom_bar;
    uint16_t io_base; /* where the I/O handler is now, 0 if nowhere */
    int      vga_io;

    uint32_t rbase[5]; /* G, W, D, C, I */
    uint32_t rbase_e;
    uint32_t config1;
    uint32_t config2;
    uint32_t sgram;
    uint32_t sswtch;
    uint32_t ddc_ctrl;
    uint32_t vga_ctrl;
    uint32_t bios_regs[4];
    uint32_t dma[4];

    uint32_t global[0x100 >> 2];
    uint32_t mw[2][MW_REGS];
    uint32_t mwc_fcnt;
    uint32_t yuv_li;
    uint32_t yuv_adr; /* bytes on their way to a converting window */
    uint32_t yuv_data;
    uint32_t yuv_mask;
    uint32_t mws_ctrl;
    uint32_t gintp;
    uint32_t gintm;
    uint32_t de[DE_REGS];

    int db_pending;
    int fields;

    int      clipped;
    int16_t  last_x;
    int16_t  last_y;
    int      lpat_pos;
    int      lpat_scale;
    uint32_t lpat_cur; /* pattern, length and scale in use: taken over by PRST */
    int      lpat_len;
    int      lpat_max;
    uint16_t pal[16];           /* texture palette */
    uint8_t  cache[CACHE_SIZE]; /* 2D data cache */

    /* Host transfer through the XY window. */
    int      xfer;   /* 0, OPC_RXFER or OPC_WXFER */
    int      xfer_x; /* pixels done on this line */
    int      xfer_y;
    int      xfer_first;
    int      xfer_bytes;
    uint32_t xfer_data;

    /* Display list. */
    uint32_t dl_cur;
    int      dl_running;
    int      dl_used;

    /* Timing: a real board needs a while for what is drawn here at once. */
    int      timing;
    double   work;       /* us taken by the commands since the last look */
    uint64_t busy_until; /* end of everything started so far */
    uint64_t list_start; /* when the last display list gets its turn */

    int chipblend; /* 16 bpp blending with the chip's faults */

    struct t2r_pool_t *pool; /* drawing threads */
    int                spin; /* status reads in a row that found it busy */
    uint64_t           spin_tsc;

    void *i2c;
    void *ddc;
} t2r_t;

static void t2r_sync(t2r_t *t2r);
static void t2r_sync_page(t2r_t *t2r, uint32_t addr, int write);

static video_timings_t timing_t2r_pci = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 1, .read_b = 20, .read_w = 20, .read_l = 21 };

static void t2r_de_write(t2r_t *t2r, uint32_t addr, uint32_t val, uint32_t mask);

#ifdef ENABLE_T2R_LOG
int t2r_do_log = ENABLE_T2R_LOG;

static void
t2r_log(const char *fmt, ...)
{
    va_list ap;

    if (t2r_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define t2r_log(fmt, ...)
#endif

static void
t2r_update_irq(t2r_t *t2r)
{
    uint32_t pend = (t2r->gintp & t2r->gintm & (GINT_VB | GINT_HB)) | (t2r->de[DE_INTP] & t2r->de[DE_INTM] & (INT_DD | INT_CL));

    if (pend && (t2r->gintm & 0x10000))
        pci_set_irq(t2r->pci_slot, PCI_INTA, &t2r->irq_state);
    else
        pci_clear_irq(t2r->pci_slot, PCI_INTA, &t2r->irq_state);
}

/* ------------------------------------------------------------------ */
/* Video memory                                                       */
/* ------------------------------------------------------------------ */
static __inline uint8_t
t2r_vram_r8(const t2r_t *t2r, uint32_t addr)
{
    return t2r->svga.vram[addr & (VRAM_SIZE - 1)];
}

static __inline uint32_t
t2r_vram_r32(const t2r_t *t2r, uint32_t addr)
{
    return AS_U32(t2r->svga.vram[addr & (VRAM_SIZE - 4)]);
}

static __inline uint32_t
t2r_vram_rpix(const t2r_t *t2r, uint32_t addr, int bytes)
{
    uint32_t ret = 0;

    for (int i = 0; i < bytes; i++)
        ret |= (uint32_t) t2r_vram_r8(t2r, addr + i) << (i << 3);
    return ret;
}

static __inline void
t2r_vram_wpix(t2r_t *t2r, uint32_t addr, uint32_t val, int bytes)
{
    svga_t *svga = &t2r->svga;

    for (int i = 0; i < bytes; i++) {
        uint32_t a = (addr + i) & (VRAM_SIZE - 1);

        svga->vram[a]              = val >> (i << 3);
        svga->changedvram[a >> 12] = svga->monitor->mon_changeframecount;
    }
}

static uint32_t
t2r_hdf(uint32_t val, int hdf)
{
    if (hdf & 1) {
        val = ((val >> 1) & 0x55555555) | ((val & 0x55555555) << 1);
        val = ((val >> 2) & 0x33333333) | ((val & 0x33333333) << 2);
        val = ((val >> 4) & 0x0f0f0f0f) | ((val & 0x0f0f0f0f) << 4);
    }
    if (hdf & 2)
        val = ((val >> 8) & 0x00ff00ff) | ((val & 0x00ff00ff) << 8);
    if (hdf & 4)
        val = (val >> 16) | (val << 16);
    return val;
}

/* ------------------------------------------------------------------ */
/* 2D drawing engine                                                  */
/* ------------------------------------------------------------------ */
typedef struct t2r_draw_t {
    uint32_t cmd;
    uint32_t buf;
    int      bytes;
    int      fmt; /* DSIZE */
    int      blend;
    int      cache; /* patterns come from the 2D data cache */
    uint32_t pbase; /* address of the pattern XY0 points at */
    uint32_t pmask; /* bits of one pixel */
    uint32_t fore;
    uint32_t back;
    uint32_t mask;
    uint32_t key;
    int      split; /* clipping leaves two pieces, x0 to split0 and split1 to x1 */
    int      split0;
    int      split1;
    int      clip;
    int      rop;
    int      x0;
    int      y0;
    int      x1;
    int      y1;
    uint32_t sorg;
    uint32_t dorg;
    uint32_t sptch;
    uint32_t dptch;
    int      sx_org;
    int      sy_org;
    int      dx_org;
    int      dy_org;
} t2r_draw_t;

#define REG_X(v) ((int16_t) ((v) >> 16))
#define REG_Y(v) ((int16_t) ((v) & 0xffff))

static void
t2r_draw_setup(const t2r_t *t2r, t2r_draw_t *d)
{
    static const uint8_t sizes[4] = { 1, 2, 4, 2 };
    const uint32_t      *r        = t2r->de;

    d->cmd   = r[DE_CMD];
    d->buf   = r[DE_BUF_CTRL];
    d->bytes = sizes[(d->buf >> 24) & 3];
    d->fmt   = (d->buf >> 24) & 3;
    d->blend = !!(r[DE_ACNTRL] & 0x400);
    d->pmask = (d->bytes == 4) ? 0xffffffff : ((1U << (d->bytes << 3)) - 1);
    d->fore  = r[DE_FORE] & d->pmask;
    d->back  = r[DE_BACK] & d->pmask;
    d->mask  = r[DE_MASK]; /* by the bytes of a word of memory (measured) */
    d->key   = r[DE_KEY] & d->pmask & 0xffffff;
    d->clip  = CMD_CLIP(d->cmd);
    d->rop   = (d->cmd >> 8) & 0xf;
    d->x0    = (int16_t) (REG_X(r[DE_CLPTL]) * d->bytes) / d->bytes; /* 16 bits of bytes (measured) */
    d->y0    = REG_Y(r[DE_CLPTL]);
    d->x1    = (int16_t) (REG_X(r[DE_CLPBR]) * d->bytes) / d->bytes;
    d->y1    = REG_Y(r[DE_CLPBR]);
    d->sptch = r[DE_SPTCH] & 0xfff0;
    d->dptch = r[DE_DPTCH] & 0xfff0;

    d->sx_org = d->sy_org = d->dx_org = d->dy_org = 0;
    if (d->buf & 0x8000) {
        d->sorg = d->dorg = 0;
        d->sx_org         = REG_X(r[DE_SORG]);
        d->sy_org         = REG_Y(r[DE_SORG]);
        d->dx_org         = REG_X(r[DE_DORG]);
        d->dy_org         = REG_Y(r[DE_DORG]);
    } else {
        d->sorg = r[DE_SORG] & 0x01fffff0;
        d->dorg = r[DE_DORG] & 0x01fffff0;
    }

    /* In the cache XY0.x is a byte offset at every depth: the driver uses 0
       and 64 for the two halves. */
    d->cache  = (BUF_SEN(d->buf) == SEN_CACHE);
    d->split  = 0;
    d->split0 = 0;
    d->split1 = 0;
    if (d->cache)
        d->pbase = REG_X(r[DE_XY0]) & (CACHE_SIZE - 1);
    else {
        d->pbase = d->sorg + ((uint32_t) (REG_Y(r[DE_XY0]) + d->sy_org) * d->sptch) + ((REG_X(r[DE_XY0]) + d->sx_org) * d->bytes);
        /* A one-colour pattern begins at a multiple of 16 bytes; bit 3 of XY0.x
           picks the second half for an 8x8 one. */
        if ((d->cmd & CMD_STPLE) && CMD_APAT(d->cmd)) {
            d->pbase &= ~15;
            if ((CMD_APAT(d->cmd) == 1) && (r[DE_XY0] & 0x80000))
                d->pbase += 8;
        }
    }
}

static __inline uint32_t
t2r_rop(int rop, uint32_t s, uint32_t d)
{
    uint32_t r = 0;

    if (rop & 1)
        r |= ~s & ~d;
    if (rop & 2)
        r |= ~s & d;
    if (rop & 4)
        r |= s & ~d;
    if (rop & 8)
        r |= s & d;
    return r;
}

/* Pixels to and from 8 bits a component. fmt is DSIZE: 8, 15, 32 or 16 bpp. */
static uint32_t
t2r_unpack(uint32_t p, int fmt)
{
    uint32_t r;
    uint32_t g;
    uint32_t b;

    switch (fmt) {
        case 0:
            r = (p >> 5) & 7;
            g = (p >> 2) & 7;
            b = p & 3;
            return 0xff000000 | (((r << 5) | (r << 2) | (r >> 1)) << 16) | (((g << 5) | (g << 2) | (g >> 1)) << 8) | (b * 0x55);
        case 1:
            r = (p >> 10) & 31;
            g = (p >> 5) & 31;
            b = p & 31;
            return ((p & 0x8000) ? 0xff000000 : 0) | (((r << 3) | (r >> 2)) << 16) | (((g << 3) | (g >> 2)) << 8) | ((b << 3) | (b >> 2));
        case 3:
            r = (p >> 11) & 31;
            g = (p >> 5) & 63;
            b = p & 31;
            return 0xff000000 | (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
        default:
            return p;
    }
}

static uint32_t
t2r_pack(uint32_t c, int fmt)
{
    switch (fmt) {
        case 0:
            return ((c >> 16) & 0xe0) | ((c >> 11) & 0x1c) | ((c >> 6) & 0x03);
        case 1:
            return ((c >> 16) & 0x8000) | ((c >> 9) & 0x7c00) | ((c >> 6) & 0x03e0) | ((c >> 3) & 0x001f);
        case 3:
            return ((c >> 8) & 0xf800) | ((c >> 5) & 0x07e0) | ((c >> 3) & 0x001f);
        default:
            return c;
    }
}

static __inline uint32_t
t2r_blend_factor(int f, int is_dst, uint32_t s, uint32_t d, uint32_t as, uint32_t ad)
{
    switch (f & 7) {
        case 0:
            return 0;
        case 1:
            return 255;
        case 2:
            return is_dst ? s : d;
        case 3:
            return 255 - (is_dst ? s : d);
        case 4:
            return as;
        case 5:
            return 255 - as;
        case 6:
            return ad;
        default:
            return 255 - ad;
    }
}

/* The OpenGL style blending unit behind every drawing command. */
/* Blending exactly as a real board does it: fits every sample of 156 captures
   with 32 by 32 levels. Factors have five bits, and 31 counts as one. At
   16 bpp the chip forgets to scale: a colour used as a factor is the bare 5 or
   6 bit field, so white is 31 or 63 out of 255 and multiplying two pictures
   gives almost black. Alpha is bit 15 of the pixel there, even at 565, where
   that is the top bit of red. This is why real boards show no walls in 3DMark
   99's first person test and no sky in its race. */
static __inline uint32_t
t2r_chip_factor(uint32_t f, uint32_t other, uint32_t as, uint32_t ad)
{
    uint32_t v;

    switch ((f >> 1) & 3) {
        case 0:
            v = 0;
            break;
        case 1:
            v = other;
            break;
        case 2:
            v = as;
            break;
        default:
            v = ad;
            break;
    }
    if (f & 1)
        v ^= 0xff;
    v >>= 3;
    return v + (v == 31);
}

static uint32_t
t2r_blend_chip(const t2r_t *t2r, uint32_t src, uint32_t dst, int fmt)
{
    static const uint8_t lost[4][4] = {
        { 6, 5, 5, 0 },
        { 3, 3, 3, 0 },
        { 0, 0, 0, 0 },
        { 3, 2, 3, 0 }
    }; /* B, G, R */
    uint32_t acn = t2r->de[DE_ACNTRL];
    uint32_t as  = src >> 24;
    uint32_t ad  = dst >> 24;
    uint32_t out = src & 0xff000000;

    if (fmt == 3) {
        as = (src & 0x00800000) ? 0xff : 0;
        ad = (dst & 0x00800000) ? 0xff : 0;
    } else if (fmt == 1)
        as = (as & 0x80) ? 0xff : 0;
    if (acn & 0x100)
        as = t2r->de[DE_ALPHA] & 0xff;
    if (acn & 0x200)
        ad = (t2r->de[DE_ALPHA] >> 8) & 0xff;

    /* At 32 bpp alpha is blended like the colours. */
    if (fmt == 2)
        out = 0;
    for (int i = 0; i < ((fmt == 2) ? 4 : 3); i++) {
        int      n = lost[fmt][i];
        uint32_t s = ((src >> (i << 3)) & 0xff) >> n;
        uint32_t d = ((dst >> (i << 3)) & 0xff) >> n;
        uint32_t v = (((s * t2r_chip_factor(acn, d, as, ad)) >> 4) + ((d * t2r_chip_factor(acn >> 4, s, as, ad)) >> 4)) >> 1;

        out |= MIN(v, 0xffU >> n) << (n + (i << 3));
    }
    return out;
}

static uint32_t
t2r_blend(const t2r_t *t2r, uint32_t src, uint32_t dst, int fmt)
{
    uint32_t acn = t2r->de[DE_ACNTRL];
    uint32_t as  = src >> 24;
    uint32_t ad  = dst >> 24;
    uint32_t out = 0;

    if ((fmt == 2) || (t2r->chipblend && (fmt != 0)))
        return t2r_blend_chip(t2r, src, dst, fmt);

    /* Constant alphas, of which the low three bits do not count. */
    if (acn & 0x100) {
        as = t2r->de[DE_ALPHA] & 0xf8;
        as |= as >> 5;
    }
    if (acn & 0x200) {
        ad = (t2r->de[DE_ALPHA] >> 8) & 0xf8;
        ad |= ad >> 5;
    }

    for (int i = 0; i < 32; i += 8) {
        uint32_t s = (src >> i) & 0xff;
        uint32_t d = (dst >> i) & 0xff;
        uint32_t v = ((s * t2r_blend_factor(acn, 0, s, d, as, ad)) + (d * t2r_blend_factor(acn >> 4, 1, s, d, as, ad)) + 127) / 255;

        out |= ((v > 255) ? 255 : v) << i;
    }
    return out;
}

/* Colour key, raster operation and plane mask, then the write. */
static __inline void
t2r_store(t2r_t *t2r, const t2r_draw_t *d, uint32_t addr, uint32_t src)
{
    uint32_t dst = t2r_vram_rpix(t2r, addr, d->bytes);
    uint32_t res;

    if (d->buf & 0x04) {
        uint32_t cmp = ((d->buf & 0x01) ? dst : src) ^ d->key;
        /* The top bit does not count in odd bytes at 8 bpp (measured). */
        int equal = !(cmp & ((d->bytes == 1) ? ((addr & 1) ? 0x7f : 0xff) : ((d->bytes == 4) ? 0xff7fff : 0xffff)));

        if (equal != !!(d->buf & 0x02))
            return;
    }

    res = t2r_rop(d->rop, src, dst);
    if (d->mask != 0xffffffff) {
        int      lane = (addr & 3) << 3;
        uint32_t mask = lane ? ((d->mask >> lane) | (d->mask << (32 - lane))) : d->mask;

        res = (res & mask) | (dst & ~mask);
    }
    t2r_vram_wpix(t2r, addr, res, d->bytes);
}

/* Bit of a stipple, counted from the pattern XY0 points at. */
static __inline int
t2r_stipple(const t2r_t *t2r, const t2r_draw_t *d, uint32_t bit)
{
    uint32_t addr = d->pbase + (bit >> 3);
    uint8_t  val  = d->cache ? t2r->cache[addr & (CACHE_SIZE - 1)] : t2r_vram_r8(t2r, addr);

    return (val >> (bit & 7)) & 1;
}

/* Bit number in a screen locked 8x8 or 32x32 stipple. The rows of an 8x8 one
   are always single bytes: the Windows NT driver loads just eight bytes and
   asks for 32-bit padding, the Windows 95 driver for 8-bit padding. */
static __inline uint32_t
t2r_apat_bit(const t2r_draw_t *d, int apat, int x, int y)
{
    int m    = (apat == 1) ? 7 : 31;
    int srow = (apat == 1) ? 8 : 32;

    return ((y & m) * srow) + (x & m);
}

/* Pixel of an 8x8 or 32x32 colour pattern, locked to the screen; at is its
   first byte from the left of the screen. */
static __inline uint32_t
t2r_apat_pixel(const t2r_t *t2r, const t2r_draw_t *d, int apat, int at, int row)
{
    /* Rows begin at a multiple of 16 bytes. So an 8x8 pattern at 8 bpp has rows
       of 16 pixels, which the drivers fill with the pattern twice. */
    int      len  = (apat == 1) ? MAX(16, 8 * d->bytes) : (32 * d->bytes);
    uint32_t addr = (d->pbase & ~15) + ((row & ((apat == 1) ? 7 : 31)) * d->sptch);
    uint32_t ret  = 0;

    if (!(at & (d->bytes - 1)))
        return t2r_vram_rpix(t2r, addr + (at & (len - 1)), d->bytes);
    for (int k = 0; k < d->bytes; k++)
        ret |= (uint32_t) t2r_vram_r8(t2r, addr + ((at + k) & (len - 1))) << (k << 3);
    return ret;
}

/* Whether clipping leaves a pixel. */
static __inline int
t2r_inside(const t2r_draw_t *d, int x, int y)
{
    int inside = (y >= d->y0) && (y <= d->y1) && (d->split ? (((x >= d->x0) && (x <= d->split0)) || ((x >= d->split1) && (x <= d->x1))) : ((x >= d->x0) && (x <= d->x1)));

    return (d->clip < 2) || (inside != (d->clip == 3));
}

/* One pixel at screen position x, y stored at addr. Returns 0 if it was
   clipped. */
static __inline int
t2r_pixel(t2r_t *t2r, const t2r_draw_t *d, int x, int y, uint32_t addr, uint32_t src)
{
    if (!t2r_inside(d, x, y)) {
        t2r->clipped = 1;
        return 0;
    }

    if (d->blend)
        src = t2r_pack(t2r_blend(t2r, t2r_unpack(src, d->fmt), t2r_unpack(t2r_vram_rpix(t2r, addr, d->bytes), d->fmt), d->fmt), d->fmt);
    t2r_store(t2r, d, addr, src);
    return 1;
}

static __inline uint32_t
t2r_dest(const t2r_draw_t *d, int x, int y)
{
    return d->dorg + ((y + d->dy_org) * (int) d->dptch) + ((x + d->dx_org) * d->bytes);
}

/* Blocks of 16 bytes between the first byte of a row and byte i. */
static __inline int
t2r_blocks(uint32_t addr, int i)
{
    return (int) (((addr & 15) + i) >> 4);
}

#define ROW_AHEAD 256 /* bytes, more than 9 blocks */

/* Commands for which the chip reads no source. It does for one that changes
   nothing, ROP A (measured). */
static __inline int
t2r_no_source(const t2r_draw_t *d)
{
    return (d->cmd & CMD_SOLID) || (d->rop == 0x0) || (d->rop == 0x5) || (d->rop == 0xf);
}

/* A PLINE begins where the last command left the chip's own position. After an
   area that is where it was going to read next, with x in bytes, and it moves on
   in that way even if nothing is read. All measured. */
static void
t2r_blit_last(t2r_t *t2r, const t2r_draw_t *d, int w, int h, int dir, uint32_t srow, int limit)
{
    int      apat  = CMD_APAT(d->cmd);
    int      plain = t2r_no_source(d);
    int      rdst  = (((d->rop >> 1) ^ d->rop) & 5) || ((d->buf & 0x04) && ((d->buf & 0x07) != 0x06));
    int      x     = REG_X(t2r->de[DE_XY0]);
    int      y     = REG_Y(t2r->de[DE_XY0]);
    int      dx    = REG_X(t2r->de[DE_XY1]);
    int      row   = REG_Y(t2r->de[DE_XY1]) + ((dir & 1) ? (1 - h) : (h - 1)); /* the last one */
    int      adj   = 0;
    int      turns;
    uint32_t daddr;

    if ((w <= 0) || (h <= 0))
        return;

    if (d->cmd & CMD_STPLE) {
        /* 128 bytes, then 112 for each further turn that is full. */
        uint32_t bytes = ((srow * h) + 7) >> 3;

        x *= d->bytes;
        if (!apat && limit)
            x += 128;
        else if (!apat && (bytes >= 128))
            x += 128 + (((bytes - 128) / 112) * 112);
    } else {
        if (dir & 2) {
            x -= w - 1;
            dx -= w - 1;
            adj = d->bytes - 1;
        }
        x     = (x * d->bytes) - adj;
        daddr = t2r_dest(d, dx, row) - adj;

        /* Block writes leave it where it is. */
        if ((apat != 2) && !(plain && (d->buf & 0x00800000) && !rdst)) {
            /* Seven blocks of 16 bytes for each turn, and one more at the start,
               see below. In a turn the chip copies 7, changes 8 or fills 16. */
            int step;

            turns = t2r_blocks(daddr, (w * d->bytes) - 1) / ((!plain && !apat) ? 7 : (rdst ? 8 : 16)) + 1;
            step  = ((turns * 7) + ((!apat && ((daddr & 15) > (uint32_t) (x & 15))) ? 0 : 1)) << 4;
            x += plain ? (step * h) : step;
        }
        if (apat) /* without a source it stays at the first row */
            y += (REG_Y(t2r->de[DE_XY1]) + (plain ? 0 : (h - 1))) & ((apat == 1) ? 7 : 31);
        else if (!plain)
            y += (dir & 1) ? (1 - h) : (h - 1);
    }
    t2r->last_x = x;
    t2r->last_y = y;
}

static void
t2r_bitblt(t2r_t *t2r)
{
    t2r_draw_t d;
    int        sx  = REG_X(t2r->de[DE_XY0]);
    int        sy  = REG_Y(t2r->de[DE_XY0]);
    int        dx  = REG_X(t2r->de[DE_XY1]);
    int        dy  = REG_Y(t2r->de[DE_XY1]);
    int        w   = t2r->de[DE_XY2] >> 16;
    int        h   = t2r->de[DE_XY2] & 0xffff;
    int        dir = t2r->de[DE_XY3] & 3;
    int        apat;
    int        block;
    int        ys;
    int        adj;
    uint32_t   srow;
    int        right;
    int        full  = w; /* a stipple may end early: h full rows, and part of one */
    int        last  = 0;
    int        limit = 0;
    int        wrote = 0; /* blocks of the row, up to the end of this turn */
    int        extra = 0;
    uint8_t    row[ROW_AHEAD]; /* source read ahead */
    int        byte;
    uint32_t   before = 0;
    t2r_draw_t head = { 0 };
    t2r_draw_t tail = { 0 };

    t2r_draw_setup(t2r, &d);
    /* With a right border left of the screen, and a left one that is not, two
       pieces are left: the 16 bytes that hold either border, as far as they
       lie inside of it (measured). */
    if ((d.x1 < 0) && (d.x0 >= 0)) {
        d.split0 = (d.x0 | ((16 / d.bytes) - 1));
        d.split1 = d.x1 & ~((16 / d.bytes) - 1);
        d.split  = 1;
    }

    /* A block write that leaves out the clip rectangle does the opposite, and
       only looks at x (measured). */
    block = (d.buf & 0x00800000) && (d.cmd & CMD_SOLID) && (d.rop == 0xc) && !(d.buf & 0x04);
    if (block && (d.clip == 3)) {
        d.clip = 2;
        d.y0   = -32768;
        d.y1   = 32767;
    }

    /* Packed (stipple) sources always run left to right, top to bottom. */
    if (d.cmd & CMD_STPLE)
        dir = 0;
    apat = CMD_APAT(d.cmd);
    /* Without a source, XY1 is always a left-hand corner, but the direction
       still changes where the rows end, see below (measured). */
    right = 0;
    if (t2r_no_source(&d)) {
        right = dir & 2;
        dir &= 1;
    }
    ys  = (dir & 1) ? -1 : 1;
    adj = 0;
    if (dir & 2) {
        /* XY0 and XY1 are right-hand corners, but the chip still works from
           left to right (measured). */
        sx -= w - 1;
        dx -= w - 1;
        adj = d.bytes - 1;
        /* Rows of a colour pattern begin at the 16 bytes that hold the corner. */
        if (apat && !(d.cmd & CMD_STPLE))
            d.pbase -= ((w - 1) * d.bytes) + adj;
    }
    if (right && (w > 0) && !block) {
        /* The last block is filled to where the row began in the first one. */
        uint32_t first = t2r_dest(&d, dx, dy) & 15;

        w = (((t2r_blocks(first, (w * d.bytes) - 1) + (first ? 0 : 1)) << 4)) / d.bytes;
    }

    /* Stipple rows follow each other without gaps, padded to 32 or 8 bits;
       the source pitch only finds the first one. */
    srow = (d.cmd & CMD_STPLE_8) ? ((w + 7) & ~7) : ((w + 31) & ~31);

    /* Going up at 8 bpp, nothing is drawn above the first line (measured). */
    if ((d.bytes == 1) && (dir & 1) && (h > (dy + 1)))
        h = MAX(dy + 1, 0);

    /* Fast path: the plain fills that clear the screen and draw windows. */
    if ((d.clip < 2) && !d.blend && !(d.buf & 0x04) && (d.mask == 0xffffffff) && !adj && ((d.cmd & CMD_SOLID) || !d.rop) && !(d.cmd & CMD_STPLE) && ((d.rop == 0x0) || (d.rop == 0xc) || (d.rop == 0xf))) {
        svga_t  *svga = &t2r->svga;
        uint32_t col  = t2r_rop(d.rop, d.fore, 0) & d.pmask;

        for (int j = 0; j < h; j++) {
            uint32_t a   = t2r_dest(&d, dx, dy + (j * ys)) & (VRAM_SIZE - 1);
            uint32_t len = w * d.bytes;

            if ((a + len) > VRAM_SIZE) {
                for (int i = 0; i < w; i++)
                    t2r_vram_wpix(t2r, a + (i * d.bytes), col, d.bytes);
                continue;
            }
            if (d.bytes == 1)
                memset(&svga->vram[a], col, len);
            else if (d.bytes == 2) {
                for (int i = 0; i < w; i++)
                    AS_U16(svga->vram[a + (i << 1)]) = col;
            } else {
                for (int i = 0; i < w; i++)
                    AS_U32(svga->vram[a + (i << 2)]) = col;
            }
            for (uint32_t p = a >> 12; len && (p <= ((a + len - 1) >> 12)); p++)
                svga->changedvram[p] = svga->monitor->mon_changeframecount;
        }
        goto done;
    }

    if (t2r->chipblend && (d.cmd & CMD_STPLE) && !apat && !BUF_SEN(d.buf) && (d.rop != 0x0) && (d.rop != 0x5) && (d.rop != 0xf))
        limit = t2r_stipple_limit(srow, sx, sy, d.bytes);

    /* Pixels that begin in the middle of others on the screen: of the first and
       the last of those only some bytes are written. */
    byte = adj && ((d.clip >= 2) || d.blend || (d.buf & 0x04));
    if (byte) {
        head      = d;
        tail      = d;
        head.mask = d.mask & ((d.pmask & 0xffffff00) << (((t2r_dest(&d, dx - 1, dy) & 3) << 3)));
        tail.mask = d.mask & (0xffU << ((t2r_dest(&d, dx + w - 1, dy) & 3) << 3));
    }

    for (int j = 0; j < h; j++) {
        int      ahead = 0;
        int      y     = dy + (j * ys);
        uint32_t daddr = t2r_dest(&d, dx, y) - adj;
        uint32_t saddr = d.sorg + ((sy + d.sy_org + (j * ys)) * (int) d.sptch) + ((sx + d.sx_org) * d.bytes) - adj;

        if (limit) {
            int part = t2r_stipple_width(limit - (j * srow), srow, w, dx, d.bytes);

            if (part < w) {
                h    = j;
                last = w = part;
            }
        }
        for (int i = 0; i < w; i++) {
            int      x = dx + i;
            uint32_t src;

            if (d.cmd & CMD_STPLE) {
                uint32_t bit;

                if (apat) {
                    /* Outside the clip rectangle these only draw above and
                       below it, not to the left or right (measured). */
                    if ((d.clip == 3) && ((x < d.x0) || (x > d.x1)))
                        continue;
                    bit = t2r_apat_bit(&d, apat, x, y);
                } else
                    bit = (j * srow) + i;
                /* Transparency overrides solid. */
                if (t2r_stipple(t2r, &d, bit))
                    src = d.fore;
                else if (d.cmd & CMD_TRNSP)
                    continue;
                else
                    src = (d.cmd & CMD_SOLID) ? d.fore : d.back;
            } else if (d.cmd & CMD_SOLID)
                src = d.fore;
            else if (apat)
                src = t2r_apat_pixel(t2r, &d, apat, (x * d.bytes) - adj, dy + j); /* down, whatever the direction (measured) */
            else {
                /* The chip writes seven blocks of 16 bytes at a time, and has
                   read their source by then, and one block more unless the
                   source starts at a lower place in its block than the
                   destination. The Windows driver relies on that: to move part
                   of a row to the right over itself, as when a new icon pushes
                   the clock aside, it copies strips of up to 100 bytes from
                   left to right. (All measured.) */
                int at = i * d.bytes;

                if (!i || (t2r_blocks(daddr, at + d.bytes - 1) >= wrote)) {
                    int old = ahead;

                    if (!i) {
                        wrote = 0;
                        extra = ((daddr & 15) > (saddr & 15)) ? 0 : 1;
                    }
                    wrote += 7;
                    for (; (ahead < (w * d.bytes)) && (t2r_blocks(saddr, ahead) < (wrote + extra)); ahead++)
                        row[ahead & (ROW_AHEAD - 1)] = t2r_vram_r8(t2r, saddr + ahead);
                    /* Of a pixel across the border the first bytes were
                       written before that. */
                    for (int k = 0; i && (k < d.bytes) && (t2r_blocks(daddr, at + k) < (wrote - 7)); k++) {
                        int n = (int) (daddr + at + k - saddr);

                        if ((n >= old) && (n < ahead))
                            row[n & (ROW_AHEAD - 1)] = row[(at + k) & (ROW_AHEAD - 1)];
                    }
                }
                src = 0;
                for (int k = 0; k < d.bytes; k++)
                    src |= (uint32_t) row[(at + k) & (ROW_AHEAD - 1)] << (k << 3);
            }

            /* CSTOP only saves the chip time here: the Windows driver sets it
               for text, and relies on glyphs that start outside the clip
               rectangle being drawn where they are inside. */
            if (byte) {
                /* The first byte of a pixel on the screen is the last of one
                   here, and the others belong to the next. Clipping, blending
                   and the colour key see the former (measured). */
                if (!i)
                    before = apat ? t2r_apat_pixel(t2r, &d, apat, ((x - 1) * d.bytes) - adj, dy + j) : ((uint32_t) t2r_vram_r8(t2r, saddr - 1) << (adj << 3));
                t2r_pixel(t2r, i ? &d : &head, x - 1, y, daddr + (i * d.bytes) - 1, (before >> (adj << 3)) | ((src << 8) & d.pmask));
                before = src;
                if (i == (w - 1)) {
                    src = apat ? t2r_apat_pixel(t2r, &d, apat, ((x + 1) * d.bytes) - adj, dy + j) : t2r_vram_rpix(t2r, saddr + (w * d.bytes), d.bytes);
                    t2r_pixel(t2r, &tail, x, y, daddr + (w * d.bytes) - 1, (before >> (adj << 3)) | ((src << 8) & d.pmask));
                }
                continue;
            }
            t2r_pixel(t2r, &d, x, y, daddr + (i * d.bytes), src);
        }
    }

done:
    {
        int rop  = (d.cmd >> 8) & 0xf;
        int rsrc = !(d.cmd & (CMD_SOLID | CMD_STPLE)) && (((rop >> 2) ^ rop) & 3);
        int rdst = !!(((rop >> 1) ^ rop) & 5);
        int kind;

        /* A colour key reads the destination, too. */
        if (d.buf & 0x04)
            rdst = 1;
        if (d.cmd & CMD_STPLE)
            kind = T2R_2D_STIPPLE;
        else if (rsrc)
            kind = rdst ? T2R_2D_COPYDST : T2R_2D_COPY;
        else if (rdst)
            kind = T2R_2D_DST;
        else
            kind = (d.buf & 0x00800000) ? T2R_2D_BLOCK : T2R_2D_FILL;
        t2r->work += t2r_2d_time(kind, full * d.bytes, h);
        if (last)
            t2r->work += t2r_2d_time(kind, last * d.bytes, 1) - t2r_2d_start[kind];
    }
    t2r_blit_last(t2r, &d, full, (dir & 1) ? (int) (t2r->de[DE_XY2] & 0xffff) : (last ? (h + 1) : h), dir, srow, limit && (h < (int) (t2r->de[DE_XY2] & 0xffff)));
}

/* Next line pattern bit. */
/* Only PRST takes over the pattern and its settings; without it a line goes on
   with the ones before, wherever they stopped (measured). */
static void
t2r_lpat_reset(t2r_t *t2r)
{
    uint32_t pctrl = t2r->de[DE_PCTRL];

    t2r->lpat_cur   = t2r->de[DE_LPAT];
    t2r->lpat_len   = pctrl & 0x1f;
    t2r->lpat_max   = (pctrl >> 5) & 7;
    t2r->lpat_pos   = (pctrl >> 8) & 0x1f;
    t2r->lpat_scale = (pctrl >> 13) & 7;
}

static int
t2r_lpat_step(t2r_t *t2r)
{
    int ret = (t2r->lpat_cur >> t2r->lpat_pos) & 1;

    if (t2r->lpat_scale == t2r->lpat_max) {
        t2r->lpat_scale = 0;
        t2r->lpat_pos   = (t2r->lpat_pos + 1) & 0x1f;
        if (t2r->lpat_pos == t2r->lpat_len)
            t2r->lpat_pos = 0;
    } else
        t2r->lpat_scale = (t2r->lpat_scale + 1) & 7;
    return ret;
}

/* A line leaves x in bytes, without a sign (measured). */
static __inline void
t2r_line_last(t2r_t *t2r, int bytes, int x, int y)
{
    t2r->last_x = (uint16_t) (x * bytes) / bytes;
    t2r->last_y = y;
}

static void
t2r_line(t2r_t *t2r, int opc)
{
    t2r_draw_t d;
    int        x  = REG_X(t2r->de[DE_XY0]);
    int        y  = REG_Y(t2r->de[DE_XY0]);
    int        ex = REG_X(t2r->de[DE_XY1]);
    int        ey = REG_Y(t2r->de[DE_XY1]);
    int        dx;
    int        dy;
    int        sx;
    int        sy;
    int        major;
    int        err;
    int        inc_minor;
    int        inc_major;
    int        ymajor;
    int        count;

    t2r_draw_setup(t2r, &d);

    if (opc == OPC_PLINE) {
        x = t2r->last_x;
        y = t2r->last_y;
    }

    dx     = (int16_t) (ex - x);
    dy     = (int16_t) (ey - y);
    sx     = (dx >= 0) ? 1 : -1;
    sy     = (dy >= 0) ? 1 : -1;
    dx     = abs(dx);
    dy     = abs(dy);
    ymajor = dy > dx;
    major  = ymajor ? dy : dx;

    if (opc == OPC_ELINE) {
        err       = REG_X(t2r->de[DE_XY2]);
        inc_major = REG_X(t2r->de[DE_XY3]);
        inc_minor = REG_Y(t2r->de[DE_XY3]);
    } else {
        err       = (int16_t) -major; /* all in 16 bits (measured) */
        inc_major = major << 1;
        inc_minor = (ymajor ? dx : dy) << 1;
    }

    if (d.cmd & CMD_PRST)
        t2r_lpat_reset(t2r);

    count = major + ((d.cmd & CMD_NLST) ? 0 : 1);
    t2r->work += T2R_TIME_LINE + (count * T2R_TIME_LINE_P) + (dy * ((d.bytes == 4) ? T2R_TIME_LINE_Y4 : T2R_TIME_LINE_Y));
    for (int i = 0; i < count; i++) {
        uint32_t src  = d.fore;
        int      draw = 1;
        /* Bytes from the left, in 16 bits: at 32 bpp x starts over after 16384
           (measured). */
        int px = (int16_t) (x * d.bytes) / d.bytes;

        /* The pattern moves on under solid lines, too (measured). */
        if (!t2r_lpat_step(t2r) && !(d.cmd & CMD_SOLID)) {
            src  = d.back;
            draw = !(d.cmd & CMD_TRNSP);
        }
        /* CSTOP ends the line at its first clipped pixel, even if it has not
           been inside yet, or if that pixel is transparent. At 8 bpp a PLINE
           after it goes on from there, but from y of the end (measured). */
        if ((d.cmd & CMD_CSTOP) && !t2r_inside(&d, px, y)) {
            t2r->clipped = 1;
            if (d.bytes == 1)
                ex = x;
            break;
        }
        if (draw)
            t2r_pixel(t2r, &d, px, y, t2r_dest(&d, px, y), src);

        err = (int16_t) (err + inc_minor);
        if ((err > 0) || (!err && (sx > 0))) {
            err = (int16_t) (err - inc_major);
            if (ymajor)
                x += sx;
            else
                y += sy;
        }
        if (ymajor)
            y += sy;
        else
            x += sx;
    }

    t2r_line_last(t2r, d.bytes, ex, ey);
}

/* Host transfers: the XY window is a stream of dwords, each line starting
   with a fresh one. */
static void
t2r_xfer_start(t2r_t *t2r, int opc)
{
    int w = t2r->de[DE_XY2] >> 16;
    int h = t2r->de[DE_XY2] & 0xffff;

    t2r->xfer       = (w && h) ? opc : 0;
    t2r->xfer_x     = 0;
    t2r->xfer_y     = 0;
    t2r->xfer_first = 1;
    t2r->xfer_bytes = 0;
    t2r->xfer_data  = 0;
}

static void
t2r_take_time(t2r_t *t2r, int list);

static void
t2r_command_done(t2r_t *t2r)
{
    if (!t2r->dl_running)
        t2r_take_time(t2r, 0);
    t2r->de[DE_INTP] |= INT_DD;
    if (t2r->clipped)
        t2r->de[DE_INTP] |= INT_CL;
    t2r_update_irq(t2r);
}

static void
t2r_xfer_next_line(t2r_t *t2r)
{
    t2r->xfer_x     = 0;
    t2r->xfer_first = 1;
    if (++t2r->xfer_y >= (int) (t2r->de[DE_XY2] & 0xffff)) {
        t2r->xfer   = 0;
        t2r->last_x = REG_X(t2r->de[DE_XY1]);
        t2r->last_y = REG_Y(t2r->de[DE_XY1]);
        t2r_command_done(t2r);
    }
}

static void
t2r_xfer_write(t2r_t *t2r, uint32_t val)
{
    t2r_draw_t d;
    int        w   = t2r->de[DE_XY2] >> 16;
    int        x   = REG_X(t2r->de[DE_XY1]) + t2r->xfer_x;
    int        y   = REG_Y(t2r->de[DE_XY1]) + t2r->xfer_y;
    int        off = t2r->xfer_first ? ((t2r->de[DE_XY0] >> 16) & 0x1f) : 0;
    int        bits;

    t2r_draw_setup(t2r, &d);
    val             = t2r_hdf(val, (d.cmd >> 28) & 7);
    t2r->xfer_first = 0;

    if (d.cmd & CMD_STPLE) {
        bits = 1;
    } else {
        bits = d.bytes << 3;
        off  = (off & 3) << 3;
    }

    for (; (off + bits) <= 32; off += bits) {
        uint32_t src;
        int      draw = 1;

        if (d.cmd & CMD_STPLE) {
            if (val & (1U << off))
                src = d.fore;
            else {
                src  = (d.cmd & CMD_SOLID) ? d.fore : d.back;
                draw = !(d.cmd & CMD_TRNSP);
            }
        } else
            src = (d.cmd & CMD_SOLID) ? d.fore : ((val >> off) & d.pmask);

        if (draw)
            t2r_pixel(t2r, &d, x, y, t2r_dest(&d, x, y), src);
        x++;
        if (++t2r->xfer_x >= w) {
            t2r_xfer_next_line(t2r);
            if (!t2r->xfer || !(d.cmd & CMD_STPLE) || !(d.cmd & CMD_STPLE_8))
                return;
            /* 8-bit padded stipples: the next line starts at the next byte. */
            off             = ((off + 8) & ~7) - 1;
            t2r->xfer_first = 0;
            x               = REG_X(t2r->de[DE_XY1]);
            y++;
        }
    }
}

/* Outside a transfer, what is written to the XY window stays in the cache. */
static void
t2r_cache_write(t2r_t *t2r, uint32_t addr, uint32_t val, uint32_t mask)
{
    int hdf = (t2r->de[DE_CMD] >> 28) & 7;

    val  = t2r_hdf(val, hdf);
    mask = t2r_hdf(mask, hdf);
    for (int i = 0; i < 4; i++) {
        if (mask & (0xffU << (i << 3)))
            t2r->cache[((addr & ~3) + i) & (CACHE_SIZE - 1)] = val >> (i << 3);
    }
}

static uint32_t
t2r_xfer_read(t2r_t *t2r)
{
    t2r_draw_t d;
    uint32_t   ret = 0;
    int        w   = t2r->de[DE_XY2] >> 16;
    int        off = t2r->xfer_first ? (((t2r->de[DE_XY0] >> 16) & 3) << 3) : 0;
    int        bits;

    t2r_draw_setup(t2r, &d);
    t2r->xfer_first = 0;
    bits            = d.bytes << 3;

    for (; (off + bits) <= 32; off += bits) {
        int x = REG_X(t2r->de[DE_XY1]) + d.sx_org + t2r->xfer_x;
        int y = REG_Y(t2r->de[DE_XY1]) + d.sy_org + t2r->xfer_y;

        ret |= t2r_vram_rpix(t2r, d.sorg + (y * (int) d.sptch) + (x * d.bytes), d.bytes) << off;
        if (++t2r->xfer_x >= w) {
            t2r_xfer_next_line(t2r);
            break;
        }
    }
    return t2r_hdf(ret, (d.cmd >> 28) & 7);
}

/* ------------------------------------------------------------------ */
/* 3D drawing engine                                                  */
/*                                                                    */
/* From the original (Series 3) text of the manual; none of this has  */
/* been compared with a real card yet. Where the manual is silent it  */
/* follows GPLGPU, the open rewrite of the later chip by one of its   */
/* designers (github.com/asicguy/gplgpu; behaviour only, no code):    */
/* pixels at integer coordinates, edges, texel positions, map choice, */
/* the dither matrix and rounding. W is 1/w. Assumed: each mipmap has */
/* half the pitch of the one before.                                  */
/* ------------------------------------------------------------------ */
#define DE_ZPTCH    (0x03c >> 2)
#define DE_ZORG     (0x100 >> 2)
#define DE_LOD0_ORG (0x104 >> 2)
#define DE_TPAL_ORG (0x118 >> 2)
#define DE_HITH     (0x11c >> 2)
#define DE_YON      (0x120 >> 2)
#define DE_FOG_COL  (0x124 >> 2)
#define DE_3D_CTRL  (0x170 >> 2)
#define DE_TEX_CTRL (0x174 >> 2)
#define DE_CP25     (0x1e4 >> 2)

#define C3D_ZE      0x00000001
#define C3D_ZRO     0x00000002
#define C3D_ZLO     0x00000004
#define C3D_PZM     0x00000008
#define C3D_SH      0x01000000
#define C3D_SPE     0x02000000
#define C3D_AMSK    0x04000000
#define C3D_FEN     0x08000000
#define C3D_RT      0x10000000
#define C3D_P8      0x20000000
#define C3D_ZS      0x40000000

#define TEX_TM      0x00000001
#define TEX_MM      0x00000002
#define TEX_TMM     0x00000008
#define TEX_NM      0x00000010
#define TEX_RM      0x00000020
#define TEX_PM      0x00000040
#define TEX_MIRX    0x00000400
#define TEX_MIRY    0x00000800
#define TEX_UVS     0x80000000

#define LIM_3D_MIN  (-2048)
#define LIM_3D_MAX  4095

/* Interpolated values. */
enum { VA = 0,
       VR,
       VG,
       VB,
       VF,
       VSR,
       VSG,
       VSB,
       VW,
       VU,
       VV,
       VZ,
       VFAR,
       NVALS };

typedef struct t2r_vert_t {
    double x;
    double y;
    double v[NVALS];
} t2r_vert_t;

typedef struct t2r_tri_t {
    t2r_draw_t d;
    uint32_t   c3d;
    uint32_t   tex;
    uint32_t   acn;
    uint32_t   alpha;
    uint32_t   fog;
    uint32_t   zorg;
    uint32_t   zptch;
    int        wrap;   /* coordinates below zero as on the chip */
    int        narrow; /* colours are still in steps of the source size */
    int        steep;  /* a line that goes down more than sideways: 1 to the right, -1 to the left */
    int        zbytes;
    uint32_t   zmax;
    int        dither;
    int        fmt;
    int        bpt;
    int        mmn;
    int        wlog;
    int        hlog;
    uint32_t   lod[5];
    uint32_t   tptch;
    double     v0[NVALS]; /* at 0, 0 */
    double     dx[NVALS];
    double     dy[NVALS];
} t2r_tri_t;

static __inline int
t2r_cmp(int op, uint32_t a, uint32_t b)
{
    switch (op & 7) {
        case 0:
            return 0;
        case 1:
            return 1;
        case 2:
            return a < b;
        case 3:
            return a <= b;
        case 4:
            return a == b;
        case 5:
            return a >= b;
        case 6:
            return a > b;
        default:
            return a != b;
    }
}

/* The multipliers of the pixel pipeline keep the high byte of the product and
   round on the bit below, so 255 * 255 gives 254. */
static __inline uint32_t
t2r_mul8(uint32_t a, uint32_t b)
{
    return (a * b) >> 8;
}

static __inline uint32_t
t2r_lerp8(uint32_t a, uint32_t b, uint32_t f)
{
    /* Exactly as captures of fog. */
    return (a >= b) ? (b + (((a - b) * f) >> 8)) : (b - (((b - a) * f) >> 8));
}

static uint32_t
t2r_texel_decode(int fmt, uint32_t t, int chip)
{
#define X2(v) (((v) & 3) << 6)
#define X3(v) (((v) & 7) << 5)
#define X4(v) (((v) & 15) << 4)
/* Measured on a card: short components are only shifted up. So alpha never
   gets to 255, and the single bit of 1555 is one half; without the option for
   authentic blending these two are taken as programs mean them. */
#define X5(v)            (((v) & 31) << 3)
#define X6(v)            (((v) & 63) << 2)
#define ARGB(a, r, g, b) (((uint32_t) (a) << 24) | ((r) << 16) | ((g) << 8) | (b))
    switch (fmt) {
        case 0x0c:
            return ARGB((t & 0x80) ? (chip ? 128 : 255) : 0, X2(t >> 5), X3(t >> 2), X2(t));
        case 0x0d:
            return ARGB(0, X3(t >> 5), X3(t >> 2), X2(t));
        case 0x02:
        case 0x06:
        case 0x0a:
        case 0x10:
            return ARGB(chip ? X4(t >> 12) : (((t >> 12) & 15) * 0x11), X4(t >> 8), X4(t >> 4), X4(t));
        case 0x00:
        case 0x04:
        case 0x08:
        case 0x11:
            return ARGB((t & 0x8000) ? (chip ? 128 : 255) : 0, X5(t >> 10), X5(t >> 5), X5(t));
        case 0x01:
        case 0x05:
        case 0x09:
        case 0x12:
            return ARGB(0, X5(t >> 11), X6(t >> 5), X5(t)); /* alpha 0: measured */
        default:
            return t;
    }
}

static uint32_t
t2r_texel(const t2r_t *t2r, const t2r_tri_t *t, int lod, int u, int v)
{
    int      wl = (t->wlog > lod) ? (t->wlog - lod) : 0;
    int      hl = (t->hlog > lod) ? (t->hlog - lod) : 0;
    uint32_t ptch;
    uint32_t raw;

    u &= (1 << wl) - 1;
    v &= (1 << hl) - 1;

    ptch = t->tptch; /* the same for every map (measured) */
    if (t->bpt >= 8)
        raw = t2r_vram_rpix(t2r, t->lod[lod] + (v * ptch) + (u * (t->bpt >> 3)), t->bpt >> 3);
    else {
        raw = t2r_vram_r8(t2r, t->lod[lod] + (v * ptch) + ((u * t->bpt) >> 3));
        raw = t2r->pal[(raw >> ((u * t->bpt) & 7)) & ((1 << t->bpt) - 1)];
    }
    return t2r_texel_decode(t->fmt, raw, t2r->chipblend || (t->d.fmt == 2));
}

static uint32_t
t2r_sample(const t2r_t *t2r, const t2r_tri_t *t, int lod, double u, double v, uint32_t *tf)
{
    uint32_t c[4];
    uint32_t ret = 0;
    uint32_t low = 0;
    int      iu;
    int      iv;
    int      fu;
    int      fv;

    u /= (double) (1 << lod);
    v /= (double) (1 << lod);
    /* Keep the conversion to integer defined for wild coordinates. */
    if (!(fabs(u) < 1.0e12) || !(fabs(v) < 1.0e12))
        u = v = 0.0;

    /* Not what the manual says: on a card TEX_CTRL bit 11 turns every copy of
       the picture round from left to right and bit 10 does nothing. The other
       texels for a filtered one are still taken from the right. */
    if (t->tex & TEX_NM) {
        iu = (int) (int64_t) floor(u + 0.5);
        if (t->tex & TEX_MIRY)
            iu = ~iu;
        return t2r_texel(t2r, t, lod, iu, (int) (int64_t) floor(v + 0.5));
    }

    iu = (int) (int64_t) floor(u * 256.0);
    iv = (int) (int64_t) floor(v * 256.0);
    fu = iu & 0xe0; /* eight steps between texels, measured */
    fv = iv & 0xe0;
    iu >>= 8;
    iv >>= 8;
    if (t->tex & TEX_MIRY)
        iu = ~iu;
    c[0] = t2r_texel(t2r, t, lod, iu, iv);
    c[1] = t2r_texel(t2r, t, lod, iu + 1, iv);
    c[2] = t2r_texel(t2r, t, lod, iu, iv + 1);
    c[3] = t2r_texel(t2r, t, lod, iu + 1, iv + 1);
    for (int i = 0; i < 32; i += 8) {
        uint32_t top = (((c[0] >> i) & 0xff) * (256 - fu)) + (((c[1] >> i) & 0xff) * fu);
        uint32_t bot = (((c[2] >> i) & 0xff) * (256 - fu)) + (((c[3] >> i) & 0xff) * fu);

        top = ((top * (256 - fv)) + (bot * fv)) >> 8;
        ret |= (top >> 8) << i;
        low |= (top & 0xff) << i;
    }
    *tf = low;
    /* Alpha is not filtered (measured); it comes from the first texel. */
    return (ret & 0xffffff) | (c[0] & 0xff000000);
}

/* The registers and the divider, worked out from captures: coordinates times W
   have 17 bits before the point and 15 after it, W has 8 and 16. Neither has
   a sign, so coordinates below zero wrap to the top of the range, where the
   16 significant bits that enter the divider no longer reach single texels.
   The reciprocal has 16 bits as well. Everything is cut, not rounded. */
static __inline double
t2r_cut16(double v)
{
    uint64_t i;

    memcpy(&i, &v, sizeof(i));
    i &= ~((1ULL << 37) - 1);
    memcpy(&v, &i, sizeof(v));
    return v;
}

static __inline double
t2r_reciprocal(double w)
{
    uint32_t i = (uint32_t) (int64_t) (w * 65536.0) & 0xffffff;

    return i ? t2r_cut16(65536.0 / t2r_cut16((double) i)) : 0.0;
}

/* i: 17.15 bits, q: the reciprocal. The result is shifted into place with four
   bits of fraction. For results close to zero that takes a shift by 32 or more,
   and the chip then shifts by 32 less: a stray texel where a coordinate passes
   through zero (measured). */
static __inline double
t2r_quotient(double i, double q)
{
    double u;

    i = t2r_cut16(i);
    u = i * (1.0 / 32768.0) * q;
    if ((u < 0.0625) && (i >= 16.0)) {
        uint64_t ei;
        uint64_t eq;

        memcpy(&ei, &i, sizeof(ei));
        memcpy(&eq, &q, sizeof(eq));
        if (((int) (ei >> 52) + (int) (eq >> 52) - 2046) <= 9)
            u = (double) (uint32_t) (uint64_t) (u * 68719476736.0) * 0.0625;
    }
    return u;
}

static __inline double
t2r_divide(double uw, double q, int wrap)
{
    int64_t i = (int64_t) (uw * 32768.0);

    return wrap ? t2r_quotient((double) (uint32_t) i, q) : (t2r_cut16((double) i) * (1.0 / 32768.0) * q);
}

/* The divider takes 24 bits of the depth above the point, and of that and the
   fraction 19 significant ones. Only the low 16 of the
   result get into the buffer, even if that has 24 (measured). */
static __inline uint32_t
t2r_depth_over_w(double z, double w)
{
    uint64_t i;

    z -= floor(z * (1.0 / 16777216.0)) * 16777216.0;
    memcpy(&i, &z, sizeof(i));
    i &= ~((1ULL << 34) - 1);
    memcpy(&z, &i, sizeof(z));
    z *= t2r_reciprocal(w);
    return (z <= 0.0) ? 0 : ((uint32_t) (int64_t) z & 0xffff);
}

/* Texture coordinates of a pixel in texels of the largest map, and the map to
   use. */
/* The distance of two coordinates in sixteenths of a texel, as the choice of
   maps sees it. Both are first taken modulo 512 texels, so it is a long way
   across that border (measured). */
static __inline double
t2r_distance(double a, double b)
{
    int d = (int) ((int64_t) floor(a * 16.0) & 0x1fff) - (int) ((int64_t) floor(b * 16.0) & 0x1fff);

    return (double) abs(d);
}

static int
t2r_lod(const t2r_tri_t *t, const double *v, double *pu, double *pw)
{
    double u   = v[VU];
    double w   = v[VV];
    double q   = 1.0;
    int    lod = 0;

    if (t->tex & TEX_PM) {
        q = t2r_reciprocal(v[VW]);
        u = t2r_divide(u, q, t->wrap);
        w = t2r_divide(w, q, t->wrap);
    }
    if (t->tex & TEX_MM) {
        /* Measured: only the step to the next pixel on the right counts, in
           whole sixteenths of a texel, and the maps change at 2, 4, 8 and 16
           texels. The last pixel of a line has no neighbour and always gets
           the largest map. */
        double step = 0.0;

        if (v[VFAR] >= 0.5) {
            double un = v[VU] - (t->dx[VU] * t->dx[VFAR]);
            double wn = v[VV] - (t->dx[VV] * t->dx[VFAR]);

            if (t->tex & TEX_PM) {
                q  = t2r_reciprocal(v[VW] - (t->dx[VW] * t->dx[VFAR]));
                un = t2r_divide(un, q, t->wrap);
                wn = t2r_divide(wn, q, t->wrap);
            }
            un   = t2r_distance(un, u);
            wn   = t2r_distance(wn, w);
            step = MAX(un, wn) / 16.0;
        }
        while ((lod < t->mmn) && (step >= 2.0)) {
            step *= 0.5;
            lod++;
        }
        /* The second pass of a trilinear triangle adds the next map. */
        if ((t->tex & TEX_TMM) && (lod < t->mmn))
            lod++;
    }

    *pu = u;
    *pw = w;
    return lod;
}

/* Second pass of a trilinear triangle: always half and half, whatever the
   distance (measured). */
static __inline uint32_t
t2r_fade(uint32_t col, uint32_t dst)
{
    return (col & dst) + (((col ^ dst) & 0xfefefefe) >> 1);
}

/* Decal: the texture's alpha chooses between it and the shaded colour. The
   rounding is measured, and so is the black where that alpha is zero. */
static __inline uint32_t
t2r_decal(uint32_t texel, uint32_t tf, uint32_t col, uint32_t *frac, int chip)
{
    uint32_t ta  = texel >> 24;
    uint32_t out = 0;
    uint32_t low = 0;

    if (!ta && chip) {
        *frac = 0;
        return 0;
    }
    for (int at = 0; at < 24; at += 8) {
        uint32_t t    = (((texel >> at) & 0xff) << 8) | ((tf >> at) & 0xff);
        uint32_t c    = (((col >> at) & 0xff) << 8) | ((*frac >> at) & 0xff);
        uint32_t keep = (at == 8) ? 0xfff0 : 0xffe0;

        c = (((t * ta) >> 8) & keep) + (((c * (256 - ta)) >> 8) & keep);
        out |= (c >> 8) << at;
        low |= (c & 0xff) << at;
    }
    *frac = low;
    return out;
}

/* Fog changes the stored alpha, too, and the one used for blending, at every
   depth, unless AMSK is set (measured). The alpha test comes before that. */
static __inline int
t2r_fog_alpha(const t2r_tri_t *t)
{
    return !(t->c3d & C3D_AMSK);
}

/* A colour in the highest step the chip can count to comes out as full or as
   none. That depends on the pixel drawn before: where the colour rises it is
   full if that one was outside the step, where it falls none. The first pixel
   counts as its own neighbour. In a steep line its direction decides instead of
   the colour's. (Measured.) */
static __inline double
t2r_top_step(const t2r_tri_t *t, double c, int k, int first, uint32_t steps)
{
    double step = (t->dx[VFAR] > 0.0) ? t->dx[k] : -t->dx[k];
    int    in   = first || !(((uint32_t) (int32_t) floor(c - step) ^ (uint32_t) (int32_t) floor(c)) & (steps - 1));
    int    up   = t->steep ? (t->steep > 0) : (step > 0.0);

    return (in == up) ? 0.0 : (255.0 + (255.0 / 256.0));
}

/* Colours keep their low 8 bits. What is just below zero lies in the highest
   step. */
static double
t2r_level(const t2r_tri_t *t, double c, int k, int first)
{
    double  whole = floor(c);
    int32_t i     = (int32_t) whole & 0xff;

    if ((i == 0xff) && (whole != 255.0) && (t->dx[k] != 0.0))
        return t2r_top_step(t, c, k, first, 256);
    return (c - whole) + i;
}

static __inline uint32_t
t2r_fix8(double v)
{
    return (uint32_t) (v * 256.0);
}

/* Of the fraction red and blue have three bits, green has four (measured). */
static __inline uint32_t
t2r_frac_rgb(const double *v)
{
    return ((t2r_fix8(v[VR]) & 0xe0) << 16) | ((t2r_fix8(v[VG]) & 0xf0) << 8) | (t2r_fix8(v[VB]) & 0xe0);
}

/* Texel times colour, both with their fractions; that of the product is kept
   for the dither (measured). */
static __inline uint32_t
t2r_modulate(uint32_t texel, uint32_t tf, uint32_t col, uint32_t *frac)
{
    uint32_t out = 0;
    uint32_t low = 0;

    for (int at = 0; at < 24; at += 8) {
        uint32_t t = (((texel >> at) & 0xff) << 8) | ((tf >> at) & 0xff);
        uint32_t c = (((col >> at) & 0xff) << 8) | ((*frac >> at) & 0xff);

        t = (uint32_t) (((uint64_t) t * c) >> 16);
        out |= (t >> 8) << at;
        low |= (t & 0xff) << at;
    }
    *frac = low;
    return out;
}

/* Specular light is added with the fractions of both (measured). */
static __inline uint32_t
t2r_specular(uint32_t col, uint32_t *frac, const double *v)
{
    uint32_t m = 0;
    uint32_t f = 0;

    for (int i = 0; i < 3; i++) {
        int      at = 16 - (i << 3);
        uint32_t s  = (((col >> at) & 0xff) << 8) + ((*frac >> at) & 0xff) + (t2r_fix8(v[VSR + i]) & ((i == 1) ? 0xfffffff0 : 0xffffffe0));

        s = MIN(s, 0xffff);
        m |= (s >> 8) << at;
        f |= (s & 0xff) << at;
    }
    *frac = f;
    return m;
}

/* Vertex colours count in the steps of the source pixel size, BUF_CTRL 27:26
   (measured). The Windows 98 driver always says 32 bpp there and gives 0 to
   255. The Windows NT driver says 565 at 16 bpp and gives 1 to 30, for green 1
   to 62: the highest step does not work everywhere, see below. */
static __inline int
t2r_colour_shift(const t2r_tri_t *t, int k)
{
    if ((k == VA) || (k == VF))
        return 0;
    return ((((t->d.buf >> 26) & 3) == 3) && ((k == VG) || (k == VSG))) ? 2 : 3;
}

/* Only the low 5 (or 6) bits of a step count. Alpha and the fog factor keep
   their 8 bits, but the highest of 32 steps goes wrong for them, too. 565 has
   no alpha. All measured. */
static double
t2r_narrow(const t2r_tri_t *t, double c, int k, int first)
{
    int      up = t2r_colour_shift(t, k);
    uint32_t n  = (up == 2) ? 64 : 32;
    uint32_t i;

    i = (uint32_t) (int32_t) floor(c);
    if (((i & (n - 1)) == (n - 1)) && (up || (i != 255)) && (t->dx[k] != 0.0))
        return t2r_top_step(t, c, k, first, n);
    if ((k == VA) && (((t->d.buf >> 26) & 3) == 3))
        return 0.0;
    c -= floor(c);
    return (c + (i & (up ? (n - 1) : 0xff))) * (double) (1 << up);
}

/* Where no colour of a triangle reaches the highest step, it can be widened
   beforehand. */
static void
t2r_colour_setup(t2r_tri_t *t, t2r_vert_t *p)
{
    int size = (t->d.buf >> 26) & 3;
    int last = (t->c3d & C3D_SPE) ? VSB : VB;

    if (!(size & 1))
        return;
    t->narrow = !!(t->c3d & C3D_FEN);
    for (int i = 0; i < 3; i++) {
        for (int k = VA; k <= last; k++) {
            if ((k != VF) && (p[i].v[k] > ((t2r_colour_shift(t, k) == 2) ? 62.0 : 30.0)))
                t->narrow = 1;
        }
    }
    if (t->narrow)
        return;
    for (int i = 0; i < 3; i++) {
        for (int k = VA; k <= VSB; k++)
            p[i].v[k] *= (double) (1 << t2r_colour_shift(t, k));
        if (size == 3)
            p[i].v[VA] = 0.0;
    }
}

/* Colour of one pixel after texturing, lighting and fog. The alpha test takes
   alpha as it is before fog (test; measured at all depths). */
static uint32_t
t2r_fog(const t2r_tri_t *t, uint32_t col, uint32_t f)
{
    uint32_t fog = t2r_lerp8((col >> 24) & 0xff, (t->fog >> 24) & 0xff, f) << 24;

    if (!t2r_fog_alpha(t))
        fog = col & 0xff000000;
    return fog | (t2r_lerp8((col >> 16) & 0xff, (t->fog >> 16) & 0xff, f) << 16) | (t2r_lerp8((col >> 8) & 0xff, (t->fog >> 8) & 0xff, f) << 8) | t2r_lerp8(col & 0xff, t->fog & 0xff, f);
}

static uint32_t
t2r_shade(const t2r_t *t2r, const t2r_tri_t *t, const double *v, uint32_t base, uint32_t *frac, uint32_t *test, uint32_t *fog)
{
    uint32_t col   = base;
    uint32_t alpha = base >> 24;
    double   wide[NVALS];

    for (int k = 0; k < NVALS; k++)
        wide[k] = (k > VSB) ? v[k] : (t->narrow ? t2r_narrow(t, v[k], k, v[VFAR] <= 0.0) : t2r_level(t, v[k], k, v[VFAR] <= 0.0));
    v    = wide;
    *fog = (t->c3d & C3D_FEN) ? (uint32_t) v[VF] : 256;

    if ((t->c3d & C3D_SH) && !(t->d.cmd & CMD_SOLID)) {
        col   = ARGB((uint32_t) (v[VA]), (uint32_t) (v[VR]), (uint32_t) (v[VG]), (uint32_t) (v[VB]));
        alpha = col >> 24;
        *frac = t2r_frac_rgb(v);
    }

    if (t->tex & TEX_TM) {
        uint32_t texel;
        uint32_t tf = 0;
        double   u;
        double   w;
        int      lod = t2r_lod(t, v, &u, &w);

        if ((t->c3d & C3D_P8) && (t->fmt == 0x0d)) {
            int iu = (fabs(u) < 1048576.0) ? (int) floor(u + 0.5) : 0;
            int iv = (fabs(w) < 1048576.0) ? (int) floor(w + 0.5) : 0;

            iu &= (1 << t->wlog) - 1;
            iv &= (1 << t->hlog) - 1;
            *test = 0xff;
            *fog  = 256;
            return 0xff000000 | t2r_vram_r8(t2r, t->lod[0] + (iv * t->tptch) + iu);
        }

        texel = t2r_sample(t2r, t, lod, u, w, &tf);

        if (!(t->acn & 0x01000000))
            alpha = (t->acn & 0x02000000) ? t2r_mul8(texel >> 24, alpha) : (texel >> 24);
        else if (t->acn & 0x02000000)
            alpha = 0;

        if (t->tex & TEX_RM) {
            col = t2r_modulate(texel, tf, col, frac);
        } else {
            if (t->acn & 0x04000000)
                col = t2r_decal(texel, tf, col, frac, t2r->chipblend || (t->d.fmt == 2));
            else {
                *frac = tf;
                col   = texel & 0xffffff;
            }
        }
    } else if ((t->acn & 0x03000000) == 0x03000000)
        alpha = 0;

    if (t->c3d & C3D_SPE) {
        col = t2r_specular(col, frac, v);
    }

    *test = alpha;
    col   = (col & 0xffffff) | (alpha << 24);
    return col;
}

static const uint8_t t2r_bayer[8][8] = {
    { 0,  32, 8,  40, 2,  34, 10, 42 },
    { 48, 16, 56, 24, 50, 18, 58, 26 },
    { 12, 44, 4,  36, 14, 46, 6,  38 },
    { 60, 28, 52, 20, 62, 30, 54, 22 },
    { 3,  35, 11, 43, 1,  33, 9,  41 },
    { 51, 19, 59, 27, 49, 17, 57, 25 },
    { 15, 47, 7,  39, 13, 45, 5,  37 },
    { 63, 31, 55, 23, 61, 29, 53, 21 }
};

/* An offset of up to nearly 8 is added before the low bits are dropped. All of
   this is measured: the matrix loses every other column, green gets twice the
   offset it should at 565 and half of what the others get at 1555. The colour
   still has its fraction here (frac: the same layout, in 1/256). */
static __inline uint32_t
t2r_dither_add(uint32_t col, uint32_t frac, uint32_t th, uint32_t thg)
{
    uint32_t r = (((col >> 8) & 0xff00) | ((frac >> 16) & 0xff)) + th;
    uint32_t g = ((col & 0xff00) | ((frac >> 8) & 0xff)) + thg;
    uint32_t b = (((col << 8) & 0xff00) | (frac & 0xff)) + th;

    if ((r | g | b) & 0x10000) {
        r = MIN(r, 0xffff);
        g = MIN(g, 0xffff);
        b = MIN(b, 0xffff);
    }
    return (col & 0xff000000) | ((r & 0xff00) << 8) | (g & 0xff00) | (b >> 8);
}

static uint32_t
t2r_dither(uint32_t col, uint32_t frac, int fmt, int mode, int x, int y)
{
    int      m  = (1 << mode) - 1;
    uint32_t th = t2r_bayer[y & m][((uint32_t) x << 1) & m];

    if (fmt == 0) /* 8 bpp has not been measured. */
        return (col & 0xff000000) | (MIN(((col >> 16) & 0xff) + ((th >> 3) << 2), 255) << 16) | (MIN(((col >> 8) & 0xff) + ((th >> 3) << 2), 255) << 8) | MIN((col & 0xff) + ((th >> 3) << 3), 255);
    return t2r_dither_add(col, frac, th << 5, (fmt == 1) ? (th << 4) : (th << 5));
}

/* Depth of a pixel in buffer units, with the depth and plane tests. */
static int
t2r_depth(t2r_t *t2r, const t2r_tri_t *t, uint32_t zaddr, uint32_t z)
{
    uint32_t old = t2r_vram_rpix(t2r, zaddr, t->zbytes);

    if (t->zmax != 0xffffffff)
        old &= t->zmax;
    return t2r_cmp(t->c3d >> 11, z, t2r->de[DE_HITH] & t->zmax) && t2r_cmp(t->c3d >> 8, z, t2r->de[DE_YON] & t->zmax) && t2r_cmp(t->c3d >> 5, z, old);
}

/* v: the interpolated values here; z64: a 32.12 depth supplied by the
   driver, used in 32-bit Z mode. */
static int
t2r_pixel_3d(t2r_t *t2r, const t2r_tri_t *t, int x, int y, const double *v, int64_t z64, uint32_t base)
{
    uint32_t addr  = t2r_dest(&t->d, x, y);
    uint32_t zaddr = 0;
    uint32_t z     = 0;
    uint32_t col;
    uint32_t test = 0;
    uint32_t fog  = 256;
    uint32_t frac = 0;
    uint32_t pix;

    /* Clip first: it is the cheapest test. */
    if (t->d.clip >= 2) {
        int inside = (x >= t->d.x0) && (x <= t->d.x1) && (y >= t->d.y0) && (y <= t->d.y1);

        if (inside == (t->d.clip == 3)) {
            t2r->clipped = 1;
            return 0;
        }
    }

    if (t->c3d & C3D_ZE) {
        zaddr = t->zorg + (y * (int) t->zptch) + (x * t->zbytes);
        if (t->zmax == 0xffffffff)
            z = (z64 < 0) ? 0 : (((z64 >> 12) > 0xffffffffLL) ? 0xffffffff : (uint32_t) (z64 >> 12));
        else {
            double dz = v[VZ];

            if (t->c3d & C3D_ZS)
                dz *= t->zmax + 1.0;
            z = ((uint32_t) (int64_t) floor(dz) & t->zmax);
            if (t->c3d & C3D_PZM)
                z = t2r_depth_over_w(dz, v[VW]);
        }
        if (!t2r_depth(t2r, t, zaddr, z))
            return 1;
    }

    col = t2r_shade(t2r, t, v, base, &frac, &test, &fog);
    if ((t->acn & 0x00080000) && !t2r_cmp(t->acn >> 16, test, (t->alpha >> 16) & 0xff))
        return 1;

    if (t->dither && (t->d.fmt != 2))
        col = t2r_dither(col, frac, t->d.fmt, t->dither, x, y); /* before fog and blending: measured */
    if (fog < 256)
        col = t2r_fog(t, col, fog);

    if (t->tex & TEX_TMM) {
        /* Second trilinear pass: fade the next level in over the first. */
        col = t2r_fade(col, t2r_unpack(t2r_vram_rpix(t2r, addr, t->d.bytes), t->d.fmt));
    } else if (t->acn & 0x400)
        col = t2r_blend(t2r, col, t2r_unpack(t2r_vram_rpix(t2r, addr, t->d.bytes), t->d.fmt), t->d.fmt);

    if ((t->c3d & C3D_ZE) && !(t->c3d & C3D_ZRO))
        t2r_vram_wpix(t2r, zaddr, z, t->zbytes);

    pix = ((t->c3d & C3D_P8) && (t->d.bytes == 1)) ? (col & 0xff) : t2r_pack(col, t->d.fmt);
    t2r_store(t2r, &t->d, addr, pix);
    return 1;
}

static uint32_t t2r_lut[2][3][65536]; /* 4444, 1555 and 565 to 8888 */

static void
t2r_make_luts(void)
{
    for (int f = 0; f < 3; f++) {
        for (uint32_t i = 0; i < 65536; i++) {
            t2r_lut[0][f][i] = t2r_texel_decode(0x10 + f, i, 0);
            t2r_lut[1][f][i] = t2r_texel_decode(0x10 + f, i, 1);
        }
    }
}

static __inline int
t2r_ifloor(double v)
{
    int64_t i = (int64_t) v;

    return (int) (i - (v < (double) i));
}

/* Two components in the 32-bit halves of each word. */
static __inline uint64_t
t2r_split_rb(uint32_t c)
{
    return (uint64_t) (c & 0xff) | ((uint64_t) (c & 0xff0000) << 16);
}

static __inline uint64_t
t2r_split_ag(uint32_t c)
{
    return (uint64_t) ((c >> 8) & 0xff) | ((uint64_t) (c >> 24) << 32);
}

/* What nearly every Direct3D triangle needs, without the rarely used parts of
   t2r_pixel_3d(). Both must give the same pixels. */
static int
t2r_span_ok(const t2r_tri_t *t)
{
    const t2r_draw_t *d = &t->d;

    if ((d->bytes == 1) || (d->rop != 0xc) || (d->mask != 0xffffffff) || (d->buf & 0x04) || (d->clip == 3))
        return 0;
    if ((d->cmd & (CMD_SOLID | CMD_STPLE)) || !(t->c3d & C3D_SH) || (t->c3d & C3D_P8))
        return 0;
    if ((t->c3d & C3D_ZE) && (t->zmax == 0xffffffff))
        return 0;
    if ((t->tex & TEX_TM) && ((t->fmt < 0x10) || (t->fmt == 0x13) || (t->fmt > 0x14) || (t->tex & (TEX_MIRX | TEX_MIRY))))
        return 0;
    return 1;
}

static void
t2r_span(t2r_t *t2r, const t2r_tri_t *t, int xmin, int xmax, int y, const double *start)
{
    svga_t         *svga   = &t2r->svga;
    uint8_t        *vram   = svga->vram;
    const uint32_t  vmask  = VRAM_SIZE - 1;
    const uint32_t  c3d    = t->c3d;
    const uint32_t  tex    = t->tex;
    const uint32_t  acn    = t->acn;
    const int       ze     = !!(c3d & C3D_ZE);
    const int       zw     = ze && !(c3d & C3D_ZRO);
    const int       pzm    = !!(c3d & C3D_PZM);
    const double    zscale = (c3d & C3D_ZS) ? (t->zmax + 1.0) : 1.0;
    const uint32_t  hith   = t2r->de[DE_HITH] & t->zmax;
    const uint32_t  yon    = t2r->de[DE_YON] & t->zmax;
    const int       bytes  = t->d.bytes;
    const int       tm     = tex & TEX_TM;
    const int       need_w = (tm && ((tex & (TEX_PM | TEX_MM)) == (TEX_PM | TEX_MM))) || (ze && pzm);
    const uint32_t *lut    = (tm && (t->fmt != 0x14)) ? t2r_lut[t2r->chipblend || (t->d.fmt == 2)][t->fmt - 0x10] : NULL;
    uint32_t        addr   = t2r_dest(&t->d, xmin, y);
    uint32_t        zaddr  = t->zorg + (y * (int) t->zptch) + (xmin * t->zbytes);
    double          v[NVALS];
    double          c[NVALS];
    const int       ctop  = (c3d & C3D_SPE) ? VSB : ((c3d & C3D_FEN) ? VF : VB);
    const int       xfar  = xmin - (int) (start[VFAR] * t->dx[VFAR]); /* where the chip starts */
    int             wrote = 0;
    /* Without a choice of maps the coordinates stay in fixed point. */
    const int fixed = tm && ((tex & (TEX_PM | TEX_MM)) == TEX_PM);
    int64_t   fw    = 0;
    int64_t   fu    = 0;
    int64_t   fv    = 0;
    int64_t   fwdx  = 0;
    int64_t   fudx  = 0;
    int64_t   fvdx  = 0;
    uint32_t  lastw = 0;
    double    q     = 0.0;

    uint32_t th[8];

    for (int i = 0; i < 8; i++)
        th[i] = t2r_bayer[y & ((1 << t->dither) - 1)][(i << 1) & ((1 << t->dither) - 1)] << 5;
    memcpy(v, start, sizeof(v));
    if (fixed) {
        fw   = (int64_t) (v[VW] * 65536.0);
        fu   = (int64_t) (v[VU] * 32768.0);
        fv   = (int64_t) (v[VV] * 32768.0);
        fwdx = (int64_t) (t->dx[VW] * 65536.0);
        fudx = (int64_t) (t->dx[VU] * 32768.0);
        fvdx = (int64_t) (t->dx[VV] * 32768.0);
    }
    for (int x = xmin; x <= xmax; x++, addr += bytes, zaddr += t->zbytes) {
        uint32_t za = zaddr & vmask;
        uint32_t a  = addr & vmask;
        uint32_t z  = 0;
        uint32_t col;
        uint32_t frac = 0;
        uint32_t alpha;

        if (ze) {
            double   dz = v[VZ] * zscale;
            uint32_t old;

            z   = pzm ? t2r_depth_over_w(dz, v[VW]) : ((uint32_t) (int64_t) floor(dz) & t->zmax);
            old = (t->zbytes == 2) ? AS_U16(vram[za & ~1U]) : (AS_U32(vram[za & ~3U]) & t->zmax);
            if (!t2r_cmp(c3d >> 5, z, old) || !t2r_cmp(c3d >> 11, z, hith) || !t2r_cmp(c3d >> 8, z, yon))
                goto next;
        }

        for (int k = VA; k <= ctop; k++)
            c[k] = t2r_level(t, v[k], k, x == xfar);
        col   = ARGB((uint32_t) (c[VA]), (uint32_t) (c[VR]), (uint32_t) (c[VG]), (uint32_t) (c[VB]));
        alpha = col >> 24;
        frac  = t2r_frac_rgb(c);

        if (tm) {
            double   u = v[VU];
            double   w = v[VV];
            int      lod;
            uint32_t texel;
            uint32_t um;
            uint32_t vm;
            uint32_t ptch;
            uint32_t base;
            uint32_t tf = 0;

            if (fixed) {
                uint32_t iw = (uint32_t) fw & 0xffffff;

                if (iw != lastw) {
                    lastw = iw;
                    q     = iw ? t2r_cut16(65536.0 / t2r_cut16((double) iw)) : 0.0;
                }
                if (t->wrap) {
                    u = t2r_quotient((double) (uint32_t) fu, q);
                    w = t2r_quotient((double) (uint32_t) fv, q);
                } else {
                    u = t2r_cut16((double) fu) * (1.0 / 32768.0) * q;
                    w = t2r_cut16((double) fv) * (1.0 / 32768.0) * q;
                }
                lod = 0;
            } else
                lod = t2r_lod(t, v, &u, &w);
            if (lod) {
                u /= (double) (1 << lod);
                w /= (double) (1 << lod);
            }
            if (!(fabs(u) < 1.0e12) || !(fabs(w) < 1.0e12))
                u = w = 0.0;

            um   = (t->wlog > lod) ? ((1U << (t->wlog - lod)) - 1) : 0;
            vm   = (t->hlog > lod) ? ((1U << (t->hlog - lod)) - 1) : 0;
            ptch = t->tptch;
            base = t->lod[lod];
#define FETCH(uu, vv) (lut ? lut[AS_U16(vram[(base + (((vv) & vm) * ptch) + (((uu) & um) << 1)) & vmask & ~1U])] : AS_U32(vram[(base + (((vv) & vm) * ptch) + (((uu) & um) << 2)) & vmask & ~3U]))
            if (tex & TEX_NM)
                texel = FETCH(t2r_ifloor(u + 0.5), t2r_ifloor(w + 0.5));
            else {
                int      iu = t2r_ifloor(u * 256.0);
                int      iv = t2r_ifloor(w * 256.0);
                uint32_t pu = iu & 0xe0;
                uint32_t pv = iv & 0xe0;

                iu >>= 8;
                iv >>= 8;
                {
                    uint32_t c0 = FETCH(iu, iv);
                    uint32_t c1 = FETCH(iu + 1, iv);
                    uint32_t c2 = FETCH(iu, iv + 1);
                    uint32_t c3 = FETCH(iu + 1, iv + 1);

                    if ((c0 == c1) && (c0 == c2) && (c0 == c3))
                        texel = c0;
                    else {
                        uint64_t rb = (((t2r_split_rb(c0) * (256 - pu)) + (t2r_split_rb(c1) * pu)) * (256 - pv)) + (((t2r_split_rb(c2) * (256 - pu)) + (t2r_split_rb(c3) * pu)) * pv);
                        uint64_t ag = (((t2r_split_ag(c0) * (256 - pu)) + (t2r_split_ag(c1) * pu)) * (256 - pv)) + (((t2r_split_ag(c2) * (256 - pu)) + (t2r_split_ag(c3) * pu)) * pv);

                        tf    = (uint32_t) ((rb >> 8) & 0xff) | ((uint32_t) (rb >> 24) & 0xff0000) | ((uint32_t) ag & 0xff00);
                        texel = (uint32_t) ((rb >> 16) & 0xff) | ((uint32_t) (rb >> 32) & 0xff0000) | ((uint32_t) (ag >> 8) & 0xff00) | (c0 & 0xff000000);
                    }
                }
            }
#undef FETCH
            if (!(acn & 0x01000000))
                alpha = (acn & 0x02000000) ? t2r_mul8(texel >> 24, alpha) : (texel >> 24);
            else if (acn & 0x02000000)
                alpha = 0;
            if (tex & TEX_RM)
                col = t2r_modulate(texel, tf, col, &frac);
            else if (acn & 0x04000000)
                col = t2r_decal(texel, tf, col, &frac, t2r->chipblend || (t->d.fmt == 2));
            else {
                col  = texel;
                frac = tf;
            }
        } else if ((acn & 0x03000000) == 0x03000000)
            alpha = 0;

        if ((acn & 0x00080000) && !t2r_cmp(acn >> 16, alpha, (t->alpha >> 16) & 0xff))
            goto next;

        if (c3d & C3D_SPE) {
            col = t2r_specular(col, &frac, c);
        }
        col = (col & 0xffffff) | (alpha << 24);

        if (t->dither && (bytes == 2))
            col = t2r_dither_add(col, frac, th[x & 7], th[x & 7] >> (t->d.fmt == 1));
        if (c3d & C3D_FEN)
            col = t2r_fog(t, col, (uint32_t) c[VF]);

        if ((tex & TEX_TMM) || (acn & 0x400)) {
            uint32_t dst = t2r_unpack((bytes == 2) ? AS_U16(vram[a & ~1U]) : AS_U32(vram[a & ~3U]), t->d.fmt);

            if (tex & TEX_TMM)
                col = t2r_fade(col, dst);
            else
                col = t2r_blend(t2r, col, dst, t->d.fmt);
        }

        if (zw) {
            if (t->zbytes == 2)
                AS_U16(vram[za & ~1U]) = z;
            else
                AS_U32(vram[za & ~3U]) = z;
        }
        if (bytes == 2) {
            AS_U16(vram[a & ~1U]) = t2r_pack(col, t->d.fmt);
        } else
            AS_U32(vram[a & ~3U]) = col;
        wrote = 1;

next:
        /* Only what the triangle uses. */
        v[VA] += t->dx[VA];
        v[VR] += t->dx[VR];
        v[VG] += t->dx[VG];
        v[VB] += t->dx[VB];
        v[VZ] += t->dx[VZ];
        if (need_w)
            v[VW] += t->dx[VW];
        if (fixed) {
            fw += fwdx;
            fu += fudx;
            fv += fvdx;
        } else if (tm) {
            v[VU] += t->dx[VU];
            v[VV] += t->dx[VV];
            v[VFAR] += t->dx[VFAR];
        }
        if (c3d & C3D_FEN)
            v[VF] += t->dx[VF];
        if (c3d & C3D_SPE) {
            v[VSR] += t->dx[VSR];
            v[VSG] += t->dx[VSG];
            v[VSB] += t->dx[VSB];
        }
    }

    if (wrote) {
        uint32_t first = t2r_dest(&t->d, xmin, y);

        for (uint32_t p = first >> 12; p <= ((addr - 1) >> 12); p++)
            svga->changedvram[p & (vmask >> 12)] = svga->monitor->mon_changeframecount;
    }
}

static double
t2r_reg_float(uint32_t reg)
{
    float f;

    memcpy(&f, &reg, sizeof(f));
    /* Infinities and NaNs would only poison the setup. */
    return isfinite(f) ? (double) f : 0.0;
}

/* The setup engine works in single precision with operators of its own, which
   Number Nine's later design (published as GPLGPU) still has: products are
   rounded half up, while a sum drops the bits that the smaller term loses. With
   these the depth of every pixel comes out exactly as on a card. */
static float
t2r_fmul(float fa, float fb)
{
    uint32_t a;
    uint32_t b;
    uint32_t e;
    uint64_t m;

    memcpy(&a, &fa, sizeof(a));
    memcpy(&b, &fb, sizeof(b));
    if (!(a & 0x7f800000) || !(b & 0x7f800000))
        return 0.0f;
    m = (uint64_t) ((a & 0x7fffff) | 0x800000) * ((b & 0x7fffff) | 0x800000);
    e = ((a >> 23) & 0xff) + ((b >> 23) & 0xff);
    if (m >> 47) {
        m >>= 1;
        e++;
    }
    m = (m + 0x400000) >> 23;
    if (m >> 24) {
        m >>= 1;
        e++;
    }
    if (e <= 127)
        return 0.0f;
    a = ((a ^ b) & 0x80000000) | ((MIN(e - 127, 254)) << 23) | (uint32_t) (m & 0x7fffff);
    memcpy(&fa, &a, sizeof(fa));
    return fa;
}

static float
t2r_fadd(float fa, float fb)
{
    uint32_t a;
    uint32_t b;
    int      ea;
    int      eb;
    int32_t  ma;
    int32_t  mb;

    if (fabsf(fa) < fabsf(fb)) {
        float f = fa;

        fa = fb;
        fb = f;
    }
    memcpy(&a, &fa, sizeof(a));
    memcpy(&b, &fb, sizeof(b));
    ea = (a >> 23) & 0xff;
    eb = (b >> 23) & 0xff;
    if (!eb || ((ea - eb) > 23))
        return fa;
    ma = (a & 0x7fffff) | 0x800000;
    mb = ((b & 0x7fffff) | 0x800000) >> (ea - eb);
    ma += ((a ^ b) & 0x80000000) ? -mb : mb;
    if (!ma)
        return 0.0f;
    if (ma >> 24)
        ma &= ~1; /* one bit too many */
    fa = (float) ma;
    memcpy(&b, &fa, sizeof(b));
    ea += (int) (b >> 23) - 150;
    if (ea <= 0)
        return 0.0f;
    a = (a & 0x80000000) | ((uint32_t) MIN(ea, 254) << 23) | (b & 0x7fffff);
    memcpy(&fa, &a, sizeof(fa));
    return fa;
}

/* Of the steps to the right and down, the first is (d2 * y1 - d1 * y2) / area,
   the second (d1 * x2 - d2 * x1) / area. */
static __inline float
t2r_gradient(float a, float b, float c, float d, float rec, int cut)
{
    float  det = t2r_fadd(t2r_fmul(a, b), -t2r_fmul(c, d));
    double p   = (double) det * rec;
    float  f   = t2r_fmul(det, rec);

    /* Not rounded up (measured). */
    if (cut && (fabs((double) f) > fabs(p))) {
        uint32_t i;

        memcpy(&i, &f, sizeof(i));
        i--;
        memcpy(&f, &i, sizeof(f));
    }
    return f;
}

static void
t2r_load_vertex(const t2r_t *t2r, const t2r_tri_t *t, t2r_vert_t *p, int cp)
{
    uint32_t r[8];
    double   us = 1.0;
    double   vs = 1.0;

    /* CP0-4 are the XY registers. */
    for (int i = 0; i < 8; i++)
        r[i] = ((cp + i) <= 4) ? t2r->de[DE_XY0 + cp + i] : t2r->de[DE_CP0 + cp + i];

    p->v[VFAR] = 0.0; /* set for each line of pixels */

    p->x     = t2r_reg_float(r[0]);
    p->y     = t2r_reg_float(r[1]);
    p->v[VZ] = t2r_reg_float(r[2]);
    p->v[VW] = t2r_reg_float(r[3]);
    for (int i = 0; i < 4; i++) {
        p->v[VA + i] = (r[4] >> (24 - (i << 3))) & 0xff;
        p->v[VF + i] = (r[5] >> (24 - (i << 3))) & 0xff;
    }
    if (t->tex & TEX_UVS) {
        us = 1 << t->wlog;
        vs = 1 << t->hlog;
    }
    p->v[VU] = t2r_reg_float(r[6]) * us;
    p->v[VV] = t2r_reg_float(r[7]) * vs;
    {
        p->v[VU] = t2r_fmul((float) p->v[VU], (float) p->v[VW]);
        p->v[VV] = t2r_fmul((float) p->v[VV], (float) p->v[VW]);
    }
}

/* The chip goes down the longest edge and from there along each line, in
   fixed point. Of corners at the same height the later one comes first
   (measured with right-angled triangles). */
typedef struct {
    double x0; /* start of the longest edge, of the upper and lower short one */
    double x1;
    double x2;
    double slope;
    double slope1;
    double slope2;
    int    top; /* first lines of both parts, and the one after the last */
    int    mid;
    int    bottom;
    int    end; /* nothing is drawn from this line on */
    int    late;
    int    right; /* the longest edge is on the right */
    int    n;     /* whole pixels per line */
    int    x;     /* pixel and line that v belongs to */
    int    y;
    int    ok;
    double v[NVALS];
    double step[NVALS]; /* down a line and n to the right */
} t2r_edge_t;

static __inline double
t2r_fixed(double v, double one)
{
    return trunc(v * one) / one;
}

static const struct {
    int    val;
    double one;
} t2r_edge_vals[] = {
    { VW,  65536.0     },
    { VU,  32768.0     },
    { VV,  32768.0     },
    { VA,  4096.0      },
    { VR,  4096.0      },
    { VG,  4096.0      },
    { VB,  4096.0      },
    { VF,  4096.0      },
    { VSR, 4096.0      },
    { VSG, 4096.0      },
    { VSB, 4096.0      },
    { VZ,  268435456.0 }  /* 16.12 bits, or 24.12 */
};
#define N_EDGE_VALS ((int) (sizeof(t2r_edge_vals) / sizeof(t2r_edge_vals[0])))

/* The distance from a corner down to the first line below it. For a triangle
   that begins above the screen it is a line too much, unless the corner lies
   exactly on a line (measured). */
static double
t2r_prestep(double y)
{
    double part = y - floor(y);

    return (part == 0.0) ? 0.0 : ((1.0 - part) + ((y < 0.0) ? 1.0 : 0.0));
}

/* An edge from a to b: its slope, and x on the first line, both in 16.16 bits.
   If a lies a whole number of lines above the screen, or at minus zero, the
   distance to the first line is a zero that the engine does not take for one. An edge with a slope
   under a half then begins at 0, and one under a quarter somewhere far away. */
static double
t2r_edge_start(const t2r_vert_t *a, const t2r_vert_t *b, double pre, double *slope, int *lost)
{
    float dx = t2r_fadd((float) b->x, -(float) a->x);
    float dy = t2r_fadd((float) b->y, -(float) a->y);
    float m  = (dy > 0.0f) ? t2r_fmul(dx, (float) (1.0 / (double) dy)) : 0.0f;

    *slope = t2r_fixed(m, 65536.0);
    *lost  = 0;
    if (signbit(a->y) && (a->y == floor(a->y)) && (m != 0.0f) && (fabsf(m) < 0.5f)) {
        *lost = (fabsf(m) < 0.25f) ? 2 : 1;
        return (*lost == 2) ? ((m > 0.0f) ? 32767.0 : -32768.0) : 0.0;
    }
    return t2r_fixed(t2r_fadd(t2r_fmul(m, (float) pre), (float) a->x), 65536.0);
}

/* Too small to count, but not zero. */
static __inline int
t2r_false_zero(double v)
{
    return (v != 0.0) && (fabs(v) < 0.5);
}

static __inline int
t2r_above(const t2r_vert_t *a, const t2r_vert_t *b)
{
    if (a->y != b->y)
        return a->y < b->y;
    if (signbit(a->y) != signbit(b->y))
        return !!signbit(a->y);
    return signbit(a->y) ? (a < b) : (a > b);
}

static void
t2r_edge_setup(t2r_tri_t *t, const t2r_vert_t *p, t2r_edge_t *e)
{
    const t2r_vert_t *s[3] = { &p[0], &p[1], &p[2] };
    const t2r_vert_t *c;
    double            pre;
    double            f0;
    double            f1;
    int               neg;
    int               early;
    int               lost;
    int               lost1;
    int               lost2;

    for (int i = 0; i < 3; i++) {
        int k = (i == 1) ? 1 : 0;

        if (t2r_above(s[k + 1], s[k])) {
            c        = s[k];
            s[k]     = s[k + 1];
            s[k + 1] = c;
        }
    }
    e->right = 0;
    e->late  = 0;
    e->ok    = (s[2]->y > s[0]->y);
    if (!e->ok)
        return;
    e->late = (s[0]->y < 0.0) && (s[0]->y == floor(s[0]->y));
    neg     = (s[0]->y < 0.0) && !e->late;
    pre     = t2r_prestep(s[0]->y);
    /* Above the screen, but between two lines: a corner that is further from
       its next line than the first one is takes effect a line early. */
    f0        = ceil(s[0]->y) - s[0]->y;
    f1        = ceil(s[1]->y) - s[1]->y;
    e->top    = (int) ceil(s[0]->y) + e->late;
    early     = neg && (f1 > f0);
    e->mid    = (int) ceil(s[1]->y) + e->late - early;
    e->bottom = (int) ceil(s[2]->y) + e->late - (neg && ((ceil(s[2]->y) - s[2]->y) > f0));
    e->x0     = t2r_edge_start(s[0], s[2], pre, &e->slope, &lost);
    e->x1     = t2r_edge_start(s[0], s[1], pre, &e->slope1, &lost1);
    e->x2     = t2r_edge_start(s[1], s[2], t2r_prestep(s[1]->y) - (early && (s[1]->y < 0.0)), &e->slope2, &lost2);
    e->end    = ((lost == 2) || (lost1 == 2)) ? (e->top + 1) : ((lost2 == 2) ? (e->mid + 1) : e->bottom);
    e->right  = (s[1]->x < (s[0]->x + (((s[2]->x - s[0]->x) / (s[2]->y - s[0]->y)) * (s[1]->y - s[0]->y))));
    e->n      = (int) e->slope;
    e->y      = e->top;
    e->x      = (int) floor(e->x0);

    {
        /* Left of the screen the pixel to the right of the start is taken for
           the one to the left, as with the lines above. */
        float xpre = lost ? 0.0f : (float) (trunc(e->x0) - s[0]->x);
        float ypre = (float) pre;
        float x1   = t2r_fadd((float) s[1]->x, -(float) s[0]->x);
        float y1   = t2r_fadd((float) s[1]->y, -(float) s[0]->y);
        float x2   = t2r_fadd((float) s[2]->x, -(float) s[0]->x);
        float y2   = t2r_fadd((float) s[2]->y, -(float) s[0]->y);
        float area = t2r_fadd(t2r_fmul(x2, y1), -t2r_fmul(x1, y2));
        float rec  = (float) (1.0 / (double) area);

        for (int i = 0; i < N_EDGE_VALS; i++) {
            int    k   = t2r_edge_vals[i].val;
            double one = t2r_edge_vals[i].one;
            float  v0  = (float) s[0]->v[k];
            float  d1  = t2r_fadd((float) s[1]->v[k], -v0);
            float  d2  = t2r_fadd((float) s[2]->v[k], -v0);
            float  dx  = t2r_gradient(d2, y1, d1, y2, rec, k <= VSB);
            float  dy  = t2r_gradient(d1, x2, d2, x1, rec, k <= VSB);

            if ((k == VZ) && (t->zbytes == 4))
                one = 68719476736.0;
            /* Widened colours keep their fraction. */
            if ((k <= VSB) && (t->d.buf & 0x04000000) && !t->narrow)
                one /= (double) (1 << t2r_colour_shift(t, k));

            /* The same false zero can swallow a value, too (measured). */
            double unit = (k == VZ) ? (one * (1.0 / 4096.0)) : 1.0;
            int    gone = 0;

            if (signbit(s[0]->y) && (s[0]->y == floor(s[0]->y))) {
                gone = t2r_false_zero(dy * unit);
                if (lost)
                    gone = (gone != t2r_false_zero(dx * e->slope * unit)) || t2r_false_zero(((dx * e->slope) + dy) * unit);
            }
            if (signbit(s[0]->x) && (s[0]->x == 0.0) && (xpre == 0.0f) && !lost)
                gone |= t2r_false_zero(dx * unit);
            if (gone)
                e->v[k] = 0.0;
            else
                e->v[k] = t2r_fixed(t2r_fadd(v0, t2r_fadd(t2r_fmul(xpre, dx), t2r_fmul(ypre, dy))), one);
            e->step[k] = t2r_fixed(t2r_fadd(dy, t2r_fmul((float) e->n, dx)), one);
            t->dx[k]   = t2r_fixed(dx, one);
            t->dy[k]   = dy;
        }
    }
}

static void
t2r_edge_walk(const t2r_tri_t *t, t2r_edge_t *e, int y, int xmin, double *v)
{
    if (!e->ok)
        return;
    while (e->y < y) {
        for (int i = 0; i < N_EDGE_VALS; i++)
            e->v[t2r_edge_vals[i].val] += e->step[t2r_edge_vals[i].val];
        e->x += e->n;
        e->y++;
    }
    for (int i = 0; i < N_EDGE_VALS; i++) {
        int k = t2r_edge_vals[i].val;

        v[k] = e->v[k] + (t->dx[k] * (xmin - e->x));
    }
}

static void
t2r_setup_3d(t2r_t *t2r, t2r_tri_t *t)
{
    const uint32_t *r = t2r->de;

    memset(t, 0x00, sizeof(t2r_tri_t));
    t2r_draw_setup(t2r, &t->d);
    t->c3d   = r[DE_3D_CTRL];
    t->tex   = r[DE_TEX_CTRL];
    t->wrap  = t2r->chipblend;
    t->acn   = r[DE_ACNTRL];
    t->alpha = r[DE_ALPHA];
    t->fog   = r[DE_FOG_COL];
    t->zorg  = r[DE_ZORG] & 0x01fffff0;
    t->zptch = r[DE_ZPTCH] & 0xfff0;
    if (t->d.bytes == 1)
        t->c3d &= ~C3D_ZE; /* no depth at 8 bpp */
    t->zbytes = (t->d.bytes == 4) ? 4 : 2;
    if (t->zbytes == 2)
        t->zmax = 0xffff;
    else if (!(t->c3d & C3D_ZLO))
        t->zmax = 0xffffffff;
    else
        t->zmax = 0xffffff;
    t->dither = (t->c3d >> 16) & 3;

    if (t->tex & TEX_TM) {
        t->fmt = (t->tex >> 24) & 0x1f;
        if (t->fmt < 0x04)
            t->bpt = 1;
        else if (t->fmt < 0x08)
            t->bpt = 2;
        else if (t->fmt < 0x0c)
            t->bpt = 4;
        else if (t->fmt < 0x10)
            t->bpt = 8;
        else
            t->bpt = (t->fmt == 0x14) ? 32 : 16;
        t->mmn = (t->tex >> 13) & 7;
        if (t->mmn > 4)
            t->mmn = 4;
        t->wlog = MIN((t->tex >> 16) & 0xf, 9);
        t->hlog = MIN((t->tex >> 20) & 0xf, 9);
        for (int i = 0; i < 5; i++)
            t->lod[i] = r[DE_LOD0_ORG + i] & 0x01fffff0;
        t->tptch = r[DE_SPTCH] & 0xfff0;
    }
}

/* Colour of an untextured, unshaded pixel: foreground, or for a stippled
   triangle foreground or background from the screen locked pattern.
   Returns 0 when the pixel is transparent. */
static __inline int
t2r_base_colour(const t2r_t *t2r, const t2r_tri_t *t, int x, int y, uint32_t *col)
{
    int apat = CMD_APAT(t->d.cmd);

    *col = t2r->de[DE_FORE];
    if ((t->d.cmd & CMD_STPLE) && apat) {
        if (!t2r_stipple(t2r, &t->d, t2r_apat_bit(&t->d, apat, x, y))) {
            if (t->d.cmd & CMD_TRNSP)
                return 0;
            *col = t2r->de[DE_BACK];
        }
    }
    /* The colour registers hold a pixel; the pipeline works on ARGB. */
    if (t->d.bytes != 4)
        *col = t2r_unpack(*col, t->d.fmt);
    return 1;
}

static int64_t
t2r_cp_z(const t2r_t *t2r, int n)
{
    /* 32.12: the low 20 integer bits and the fraction, then 12 more. */
    uint32_t lo = t2r->de[DE_CP25 + n];
    uint32_t hi = t2r->de[DE_CP25 + n + 1] & 0xfff;

    return ((int64_t) (((uint64_t) hi << 52) | ((uint64_t) lo << 20))) >> 20;
}

/* Everything needed to draw a triangle, so that it can be done later and by
   another thread. */
typedef struct {
    t2r_tri_t  t;
    t2r_edge_t e;
    double     ex[3];
    double     ey[3];
    double     ec[3];
    int        incl[3];
    int        rect;
    int        fast;
    double     rleft; /* rectangle mode */
    double     rright;
    int        ymin;
    int        ymax;
    int64_t    zline;
    int64_t    dzdx;
    int64_t    dzdy;
    /* Registers read while drawing */
    uint32_t hith;
    uint32_t yon;
} t2r_job_t;

/* The pixels of a line that belong to the triangle. xs and xend are its ends
   before clipping. Returns 0 if there are none, and sets clipped. */
static int
t2r_job_line(const t2r_job_t *j, int y, int *pxmin, int *pxmax, int *xs, int *xend, int *clipped)
{
    double left  = -1.0e9;
    double right = 1.0e9;
    int    lincl = 1;
    int    rincl = 0;
    int    xmin;
    int    xmax;

    if (j->rect) {
        left  = j->rleft;
        right = j->rright;
    } else {
        const t2r_edge_t *e  = &j->e;
        double            a  = e->x0 + (e->slope * (y - e->top));
        int               lo = (y >= e->mid);
        double            b  = lo ? (e->x2 + (e->slope2 * (y - e->mid))) : (e->x1 + (e->slope1 * (y - e->top)));

        if (y >= e->end)
            return 0;

        left  = e->right ? b : a;
        right = e->right ? a : b;
    }
    if (right < left)
        return 0;

    xmin = (int) ceil(left);
    if ((xmin == left) && !lincl)
        xmin++;
    xmax = (int) floor(right);
    if ((xmax == right) && !rincl)
        xmax--;

    *xs   = xmin;
    *xend = xmax;
    if (j->t.d.clip == 2) {
        if ((xmin < j->t.d.x0) || (xmax > j->t.d.x1))
            *clipped = 1;
        xmin = MAX(xmin, j->t.d.x0);
        xmax = MIN(xmax, j->t.d.x1);
    }
    *pxmin = MAX(xmin, LIM_3D_MIN);
    *pxmax = MIN(xmax, LIM_3D_MAX);
    return *pxmax >= *pxmin;
}

/* Draw every step-th line from the first one that is n modulo step. */
static void
t2r_job_draw(t2r_t *t2r, t2r_job_t *j, int n, int step)
{
    t2r_tri_t *t       = &j->t;
    t2r_edge_t e       = j->e;
    int        clipped = 0;

    for (int y = j->ymin; y <= j->ymax; y++) {
        double  v[NVALS];
        int64_t zline = j->zline + (j->dzdy * (y - j->ymin));
        int     xmin;
        int     xmax;
        int     xs;
        int     xend;

        if ((step > 1) && ((((unsigned) y) % (unsigned) step) != (unsigned) n))
            continue;
        if (!t2r_job_line(j, y, &xmin, &xmax, &xs, &xend, &clipped))
            continue;
        for (int i = 0; i < NVALS; i++)
            v[i] = t->v0[i] + (t->dy[i] * y) + (t->dx[i] * xmin);
        if (!j->rect)
            t2r_edge_walk(t, &e, y, xmin, v);
        else {
            for (int i = VA; i <= VSB; i++)
                v[i] += 1.0 / 1024.0;
        }
        v[VFAR] = e.right ? (xend - xmin) : (xmin - xs);
        if (j->fast) {
            t2r_span(t2r, t, xmin, xmax, y, v);
            continue;
        }

        for (int x = xmin; x <= xmax; x++) {
            uint32_t base;

            if (t2r_base_colour(t2r, t, x, y, &base))
                t2r_pixel_3d(t2r, t, x, y, v, zline + (j->dzdx * (x - xs)), base);
            for (int i = 0; i < NVALS; i++)
                v[i] += t->dx[i];
        }
    }
}

/* ------------------------------------------------------------------ */
/* Drawing threads                                                    */
/* ------------------------------------------------------------------ */
/* Every thread goes through all triangles in order and draws its own share
   of the lines, so the result does not depend on their number. For each
   4 KB of video memory the pool remembers the last triangle that reads or
   writes it; whoever needs that memory otherwise waits for that triangle. */
#define T2R_MAX_THREADS 4
#define T2R_JOBS        2048
#define T2R_PAGES       (VRAM_SIZE >> 12)

typedef struct {
    struct t2r_pool_t *pool;
    int                n;
    thread_t          *thread;
    event_t           *wake;
    atomic_int         asleep;
    _Atomic uint64_t   done; /* triangles finished */
    t2r_t             *ctx;  /* what the pixel functions look at */
} t2r_worker_t;

typedef struct t2r_pool_t {
    int              count;
    atomic_int       quit;
    atomic_int       waiting; /* the emulation waits for a triangle */
    event_t         *finished;
    _Atomic uint64_t queued;
    uint64_t         known; /* all up to here are known to be finished */
    uint64_t         page_tex[T2R_PAGES];
    uint64_t         page_col[T2R_PAGES];
    uint64_t         page_z[T2R_PAGES];
    /* Lines only stay in order while the buffers keep their layout. */
    uint32_t     col_cfg[3];
    uint32_t     z_cfg[3];
    uint64_t     since;
    int64_t      range[4]; /* colour and depth used in this layout */
    t2r_worker_t w[T2R_MAX_THREADS];
    t2r_job_t    jobs[T2R_JOBS];
} t2r_pool_t;

static void
t2r_relax(void)
{
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    __asm__ volatile("yield");
#endif
}

static uint64_t
t2r_pool_done(t2r_pool_t *pool)
{
    uint64_t done = atomic_load(&pool->w[0].done);

    for (int i = 1; i < pool->count; i++) {
        uint64_t d = atomic_load(&pool->w[i].done);

        done = MIN(done, d);
    }
    pool->known = done;
    return done;
}

/* Wait until triangle n has been drawn. */
static void
t2r_pool_wait(t2r_pool_t *pool, uint64_t n)
{
    /* A triangle that was drawn directly leaves its number behind. */
    n = MIN(n, atomic_load(&pool->queued));
    if (pool->known >= n)
        return;
    for (int i = 0; i < 2000; i++) {
        if (t2r_pool_done(pool) >= n)
            return;
        t2r_relax();
    }
    atomic_store(&pool->waiting, 1);
    while (t2r_pool_done(pool) < n) {
        thread_wait_event(pool->finished, -1);
        thread_reset_event(pool->finished);
    }
    atomic_store(&pool->waiting, 0);
}

static void
t2r_sync(t2r_t *t2r)
{
    if (t2r->pool)
        t2r_pool_wait(t2r->pool, atomic_load(&t2r->pool->queued));
}

/* Before the CPU touches video memory */
static void
t2r_sync_page(t2r_t *t2r, uint32_t addr, int write)
{
    t2r_pool_t *pool = t2r->pool;
    uint32_t    page = (addr & (VRAM_SIZE - 1)) >> 12;
    uint64_t    n;

    if (!pool)
        return;
    n = MAX(pool->page_col[page], pool->page_z[page]);
    if (write)
        n = MAX(n, pool->page_tex[page]);
    t2r_pool_wait(pool, n);
}

static void
t2r_worker(void *param)
{
    t2r_worker_t *w    = (t2r_worker_t *) param;
    t2r_pool_t   *pool = w->pool;
    t2r_t        *ctx  = w->ctx;
    uint64_t      done = 0;

    while (1) {
        t2r_job_t *j;

        for (int i = 0; (i < 4000) && (atomic_load(&pool->queued) == done); i++)
            t2r_relax();
        while (atomic_load(&pool->queued) == done) {
            if (atomic_load(&pool->quit))
                return;
            atomic_store(&w->asleep, 1);
            if ((atomic_load(&pool->queued) == done) && !atomic_load(&pool->quit))
                thread_wait_event(w->wake, -1);
            thread_reset_event(w->wake);
            atomic_store(&w->asleep, 0);
        }

        j                  = &pool->jobs[done % T2R_JOBS];
        ctx->de[DE_HITH]   = j->hith;
        ctx->de[DE_YON]    = j->yon;
        ctx->de[DE_ACNTRL] = j->t.acn;
        ctx->de[DE_ALPHA]  = j->t.alpha;
        t2r_job_draw(ctx, j, w->n, pool->count);

        done++;
        atomic_store(&w->done, done);
        if (atomic_load(&pool->waiting))
            thread_set_event(pool->finished);
    }
}

/* Note that triangle n uses this memory, after waiting for any earlier one
   that uses it in a way that the threads would not keep in order. */
static void
t2r_pool_range(t2r_pool_t *pool, uint64_t *pages, uint32_t addr, uint32_t len, uint64_t n)
{
    uint32_t first = addr >> 12;
    uint32_t last  = (addr + len) >> 12;

    if ((last - first) >= T2R_PAGES)
        last = first + T2R_PAGES - 1;
    for (uint32_t i = first; i <= last; i++) {
        uint32_t page = i & (T2R_PAGES - 1);

        if (pages == pool->page_tex)
            t2r_pool_wait(pool, MAX(pool->page_col[page], pool->page_z[page]));
        else {
            if (pool->page_tex[page] != n)
                t2r_pool_wait(pool, pool->page_tex[page]);
            /* Drawn with another layout */
            if (pool->page_col[page] <= pool->since)
                t2r_pool_wait(pool, pool->page_col[page]);
            if (pool->page_z[page] <= pool->since)
                t2r_pool_wait(pool, pool->page_z[page]);
        }
        pages[page] = n;
    }
}

/* Bytes that all lines between two others cover */
static void
t2r_extent(uint32_t org, int ptch, int bytes, const t2r_job_t *j, int xmin, int xmax, int64_t *lo, int64_t *hi)
{
    int64_t a = (int64_t) org + ((int64_t) j->ymin * ptch);
    int64_t b = (int64_t) org + ((int64_t) j->ymax * ptch);

    *lo = MIN(a, b) + ((int64_t) xmin * bytes);
    *hi = MAX(a, b) + ((int64_t) xmax * bytes) + bytes - 1;
}

/* Hand a triangle to the threads. Returns 0 if it has to be drawn here. */
static int
t2r_pool_add(t2r_t *t2r, const t2r_job_t *job, int xmin, int xmax)
{
    t2r_pool_t      *pool = t2r->pool;
    const t2r_tri_t *t    = &job->t;
    const int        ze   = !!(t->c3d & C3D_ZE);
    uint64_t         n;
    int64_t          clo;
    int64_t          chi;
    int64_t          zlo = 0;
    int64_t          zhi = 0;
    uint32_t         ccfg[3];
    uint32_t         zcfg[3] = { t->zorg, t->zptch, t->zbytes };

    if (!pool || !job->fast)
        return 0;

    ccfg[0] = t2r_dest(&t->d, 0, 0);
    ccfg[1] = t2r_dest(&t->d, 0, 1) - ccfg[0];
    ccfg[2] = t->d.bytes;
    t2r_extent(ccfg[0], (int) ccfg[1], t->d.bytes, job, xmin, xmax, &clo, &chi);
    if (ze)
        t2r_extent(t->zorg, (int) t->zptch, t->zbytes, job, xmin, xmax, &zlo, &zhi);
    /* Odd layouts: lines that overlap, colour in the depth buffer, or
       anything that leaves the memory. */
    if ((clo < 0) || (chi >= VRAM_SIZE) || (zlo < 0) || (zhi >= VRAM_SIZE) || (ze && (clo <= zhi) && (zlo <= chi)))
        return 0;
    if ((job->ymax > job->ymin) && ((abs((int) ccfg[1]) < ((xmax - xmin + 1) * t->d.bytes)) || (ze && (abs((int) t->zptch) < ((xmax - xmin + 1) * t->zbytes)))))
        return 0;

    n = atomic_load(&pool->queued) + 1;
    if (n > T2R_JOBS)
        t2r_pool_wait(pool, n - T2R_JOBS);
    if (memcmp(ccfg, pool->col_cfg, sizeof(ccfg)) || (ze && memcmp(zcfg, pool->z_cfg, sizeof(zcfg)))) {
        memcpy(pool->col_cfg, ccfg, sizeof(ccfg));
        if (ze)
            memcpy(pool->z_cfg, zcfg, sizeof(zcfg));
        pool->since    = n - 1;
        pool->range[0] = pool->range[2] = VRAM_SIZE;
        pool->range[1] = pool->range[3] = -1;
    }
    pool->range[0] = MIN(pool->range[0], clo);
    pool->range[1] = MAX(pool->range[1], chi);
    if (ze) {
        pool->range[2] = MIN(pool->range[2], zlo);
        pool->range[3] = MAX(pool->range[3], zhi);
    }
    if ((pool->range[0] <= pool->range[3]) && (pool->range[2] <= pool->range[1]))
        return 0;

    if (t->tex & TEX_TM) {
        int maps = (t->tex & TEX_MM) ? t->mmn : 0;

        for (int l = 0; l <= maps; l++) {
            uint32_t h = (t->hlog > l) ? (1U << (t->hlog - l)) : 1;
            uint32_t w = (t->wlog > l) ? (1U << (t->wlog - l)) : 1;

            if (t->tptch >= VRAM_SIZE)
                return 0;
            t2r_pool_range(pool, pool->page_tex, t->lod[l] & (VRAM_SIZE - 1), ((h - 1) * t->tptch) + (w * (t->bpt >> 3)), n);
        }
    }
    for (int y = job->ymin; y <= job->ymax; y++) {
        uint32_t a = ccfg[0] + (y * (int) ccfg[1]) + (xmin * t->d.bytes);

        t2r_pool_range(pool, pool->page_col, a, ((xmax - xmin + 1) * t->d.bytes) - 1, n);
        if (ze) {
            a = t->zorg + (y * (int) t->zptch) + (xmin * t->zbytes);
            t2r_pool_range(pool, pool->page_z, a, ((xmax - xmin + 1) * t->zbytes) - 1, n);
        }
    }
    /* A page that two of these share is only a problem if a texture is one of
       them: it could be read before or after it changes. */
    if (t->tex & TEX_TM) {
        for (int64_t a = clo & ~0xfffLL; a <= chi; a += 0x1000) {
            if ((pool->page_tex[a >> 12] == n) && (pool->page_col[a >> 12] == n))
                goto here;
        }
        for (int64_t a = zlo & ~0xfffLL; ze && (a <= zhi); a += 0x1000) {
            if ((pool->page_tex[a >> 12] == n) && (pool->page_z[a >> 12] == n))
                goto here;
        }
    }

    pool->jobs[(n - 1) % T2R_JOBS]      = *job;
    pool->jobs[(n - 1) % T2R_JOBS].hith = t2r->de[DE_HITH];
    pool->jobs[(n - 1) % T2R_JOBS].yon  = t2r->de[DE_YON];
    atomic_store(&pool->queued, n);
    for (int i = 0; i < pool->count; i++) {
        if (atomic_load(&pool->w[i].asleep))
            thread_set_event(pool->w[i].wake);
    }
    return 1;

here:
    /* The pages carry a number that is not taken; the next triangle has it. */
    return 0;
}

static void
t2r_pool_close(t2r_t *t2r)
{
    t2r_pool_t *pool = t2r->pool;

    if (!pool)
        return;
    t2r_sync(t2r);
    atomic_store(&pool->quit, 1);
    for (int i = 0; i < pool->count; i++) {
        thread_set_event(pool->w[i].wake);
        thread_wait(pool->w[i].thread);
        thread_destroy_event(pool->w[i].wake);
        free(pool->w[i].ctx);
    }
    thread_destroy_event(pool->finished);
    free(pool);
    t2r->pool = NULL;
}

static void
t2r_pool_init(t2r_t *t2r, int count)
{
    t2r_pool_t *pool;

    if (count < 1)
        return;
    pool           = (t2r_pool_t *) calloc(1, sizeof(t2r_pool_t));
    pool->count    = MIN(count, T2R_MAX_THREADS);
    pool->finished = thread_create_event();
    for (int i = 0; i < pool->count; i++) {
        t2r_worker_t *w = &pool->w[i];

        w->pool                  = pool;
        w->n                     = i;
        w->wake                  = thread_create_event();
        w->ctx                   = (t2r_t *) calloc(1, sizeof(t2r_t));
        w->ctx->svga.vram        = t2r->svga.vram;
        w->ctx->svga.changedvram = t2r->svga.changedvram;
        w->ctx->svga.monitor     = t2r->svga.monitor;
        w->ctx->chipblend        = t2r->chipblend;
    }
    t2r->pool = pool;
    for (int i = 0; i < pool->count; i++)
        pool->w[i].thread = thread_create(t2r_worker, &pool->w[i]);
}

static void
t2r_trian(t2r_t *t2r)
{
    t2r_job_t  job;
    t2r_tri_t *t = &job.t;
    t2r_vert_t p[3];
    double     area;
    double     lo;
    double     hi;
    int        xlo    = LIM_3D_MAX;
    int        xhi    = LIM_3D_MIN;
    int        yfirst = LIM_3D_MAX;
    int        ylast  = LIM_3D_MIN;
    uint32_t   pixels = 0;
    uint32_t   rows   = 0;

    t2r_setup_3d(t2r, t);
    for (int i = 0; i < 3; i++) {
        t2r_load_vertex(t2r, t, &p[i], 1 + (i << 3));
        if ((fabs(p[i].x) > 32767.0) || (fabs(p[i].y) > 32767.0))
            return;
    }

    t2r_colour_setup(t, p);
    job.fast = t2r_span_ok(t) && !t->narrow;

    area = ((p[1].x - p[0].x) * (p[2].y - p[0].y)) - ((p[2].x - p[0].x) * (p[1].y - p[0].y));
    if (area == 0.0)
        return;
    job.rect = !!(t->c3d & C3D_RT);

    for (int i = 0; i < NVALS; i++) {
        double d1 = p[1].v[i] - p[0].v[i];
        double d2 = p[2].v[i] - p[0].v[i];

        t->dx[i] = ((d1 * (p[2].y - p[0].y)) - (d2 * (p[1].y - p[0].y))) / area;
        t->dy[i] = ((d2 * (p[1].x - p[0].x)) - (d1 * (p[2].x - p[0].x))) / area;
    }

    t2r_edge_setup(t, p, &job.e);
    if (job.e.ok) { /* for a PLINE */
        t2r->last_x = job.e.x;
        t2r->last_y = job.e.top;
    }
    for (int i = 0; i < NVALS; i++)
        t->v0[i] = p[0].v[i] - (t->dx[i] * p[0].x) - (t->dy[i] * p[0].y);
    t->dx[VFAR] = job.e.right ? -1.0 : 1.0;

    /* Edge functions, positive inside, with the top-left rule on zero. */
    for (int i = 0; i < 3; i++) {
        const t2r_vert_t *a = &p[i];
        const t2r_vert_t *b = &p[(i + 1) % 3];
        double            s = (area > 0.0) ? 1.0 : -1.0;

        job.ex[i]   = (a->y - b->y) * s;
        job.ey[i]   = (b->x - a->x) * s;
        job.ec[i]   = -((job.ex[i] * a->x) + (job.ey[i] * a->y));
        job.incl[i] = (job.ex[i] > 0.0) || ((job.ex[i] == 0.0) && (job.ey[i] > 0.0));
    }

    lo = MIN(p[0].y, MIN(p[1].y, p[2].y));
    hi = MAX(p[0].y, MAX(p[1].y, p[2].y));
    if (job.rect) {
        double x3 = p[1].x + p[2].x - p[0].x;
        double y3 = p[1].y + p[2].y - p[0].y;

        lo         = MIN(lo, y3);
        hi         = MAX(hi, y3);
        job.rleft  = MIN(MIN(p[0].x, p[1].x), MIN(p[2].x, x3));
        job.rright = MAX(MAX(p[0].x, p[1].x), MAX(p[2].x, x3));
    }
    job.ymin = (int) ceil(lo) + (job.rect ? 0 : job.e.late);
    job.ymax = ((job.rect || !job.e.ok) ? (int) ceil(hi) : job.e.bottom) - 1;
    if (t->d.clip == 2) {
        if ((job.ymin < t->d.y0) || (job.ymax > t->d.y1))
            t2r->clipped = 1;
        job.ymin = MAX(job.ymin, t->d.y0);
        job.ymax = MIN(job.ymax, t->d.y1);
    }
    /* Nothing sensible lies outside these; without a limit a wild triangle
       would hold up the emulator for a billion pixels. */
    job.ymin = MAX(job.ymin, LIM_3D_MIN);
    job.ymax = MIN(job.ymax, LIM_3D_MAX);

    job.zline = 0;
    job.dzdx  = 0;
    job.dzdy  = 0;
    if ((t->c3d & C3D_ZE) && (t->zmax == 0xffffffff)) {
        job.zline = t2r_cp_z(t2r, 0);
        job.dzdx  = t2r_cp_z(t2r, 2);
        job.dzdy  = t2r_cp_z(t2r, 4);
        job.zline += job.dzdy * (job.ymin - (int) ceil(lo));
    }

    /* What it takes on the card is known without drawing it. */
    for (int y = job.ymin; y <= job.ymax; y++) {
        int xmin;
        int xmax;
        int xs;
        int xend;

        if (!t2r_job_line(&job, y, &xmin, &xmax, &xs, &xend, &t2r->clipped))
            continue;
        pixels += xmax - xmin + 1;
        rows++;
        xlo    = MIN(xlo, xmin);
        xhi    = MAX(xhi, xmax);
        yfirst = MIN(yfirst, y);
        ylast  = y;
    }

    if (rows) {
        job.zline += job.dzdy * (yfirst - job.ymin);
        job.ymin = yfirst;
        job.ymax = ylast;
        if (!t2r_pool_add(t2r, &job, xlo, xhi)) {
            t2r_sync(t2r);
            t2r_job_draw(t2r, &job, 0, 1);
        }
    }

    {
        /* Hidden pixels cost as much as others. Only where the depth test is
           set to "never" does the chip not read the texture. */
        int    tm  = (t->tex & TEX_TM) && (!(t->c3d & C3D_ZE) || (t->c3d & 0xe0));
        double row = tm ? T2R_TIME_ROW_T : (T2R_TIME_ROW + ((t->c3d & C3D_ZE) ? T2R_TIME_ROW_Z : 0.0));
        double pix = tm ? (T2R_TIME_PIXEL_T + (((t->d.bytes == 4) && (t->acn & 0x400)) ? T2R_TIME_BLEND32 : 0.0)) : T2R_TIME_PIXEL;

        t2r->work += T2R_TIME_TRI + (rows * row) + (pixels * pix);
    }
}

static void
t2r_line_3d(t2r_t *t2r)
{
    t2r_tri_t  t;
    t2r_vert_t a;
    t2r_vert_t b;
    int        x0;
    int        y0;
    int        x1;
    int        y1;
    int        dx;
    int        dy;
    int        sx;
    int        sy;
    int        major;
    int        err;
    int        minor;
    int        xs;
    int        ys;
    int        xmajor;
    int64_t    z64;
    double     step[NVALS];
    float      rec;

    t2r_setup_3d(t2r, &t);
    t.tex &= ~TEX_TM; /* textured lines are not supported */
    t2r_load_vertex(t2r, &t, &a, 9);
    t2r_load_vertex(t2r, &t, &b, 17);
    t.narrow = (t.d.buf >> 26) & 1;
    /* Drawn from the top down; of ends at the same height the second comes
       first (measured, like all that follows here). */
    if ((b.y < a.y) || ((b.y == a.y) && (signbit(b.y) ? !signbit(a.y) : !signbit(a.y)))) {
        t2r_vert_t c = a;

        a = b;
        b = c;
    }
    if ((fabs(a.x) > 32767.0) || (fabs(a.y) > 32767.0) || (fabs(b.x) > 32767.0) || (fabs(b.y) > 32767.0))
        return;

    x0     = (int) floor(a.x);
    y0     = (int) floor(a.y);
    x1     = (int) floor(b.x);
    y1     = (int) floor(b.y);
    dx     = abs(x1 - x0);
    dy     = abs(y1 - y0);
    sx     = (x1 >= x0) ? 1 : -1;
    sy     = (y1 >= y0) ? 1 : -1;
    major  = MAX(dx, dy);
    err    = -major;
    xs     = x0;
    ys     = y0;
    xmajor = (fabs(b.x - a.x) >= fabs(b.y - a.y));
    rec    = major ? (float) (1.0 / MAX(fabs(b.x - a.x), fabs(b.y - a.y))) : 0.0f;
    z64    = t2r_cp_z(t2r, 0);
    /* The same arithmetic as in triangles, but the product is not rounded up in
       a colour (measured). */
    for (int i = 0; i < N_EDGE_VALS; i++) {
        int    k   = t2r_edge_vals[i].val;
        double one = ((k == VZ) && (t.zbytes == 4)) ? 68719476736.0 : t2r_edge_vals[i].one;
        float  d   = t2r_fadd((float) b.v[k], -(float) a.v[k]);

        step[k] = t2r_fixed((k == VZ) ? t2r_fmul(d, rec) : ((double) d * rec), one);
        t.dx[k] = step[k];
    }
    step[VFAR] = 0.0;

    t.dx[VFAR] = 1.0;
    t.steep    = xmajor ? 0 : sx;

    t2r_line_last(t2r, t.d.bytes, x1, y1);
    if (t.d.cmd & CMD_PRST)
        t2r_lpat_reset(t2r);

    for (int i = 0; i <= major; i++) {
        uint32_t base = t2r->de[DE_FORE];
        int      draw = 1;
        double   v[NVALS];
        uint32_t c3d = t.c3d;

        if ((i == major) && major && (t.d.cmd & CMD_NLST))
            break;
        if (!t2r_lpat_step(t2r) && !(t.d.cmd & CMD_SOLID)) {
            base = t2r->de[DE_BACK];
            draw = !(t.d.cmd & CMD_TRNSP);
            /* The background is never shaded. */
            t.c3d &= ~C3D_SH;
        }
        if (t.d.bytes != 4) {
            uint32_t top = base & 0x8000;

            /* The top bit is alpha, at 565, too: the alpha test sees it. */
            base = t2r_unpack(base, t.d.fmt);
            if (!top && (t.d.bytes == 2))
                base &= 0xffffff;
        }
        if (draw) {
            /* Values change with x or y, whichever is the longer way. */
            int n = xmajor ? abs(x0 - xs) : (y0 - ys);

            for (int k = 0; k < NVALS; k++)
                v[k] = a.v[k] + (step[k] * n);
            v[VFAR] = i;
            if (!t2r_pixel_3d(t2r, &t, x0, y0, v, z64, base) && (t.d.cmd & CMD_CSTOP))
                return;
        }
        t.c3d = c3d;

        err += MIN(dx, dy) << 1;
        if ((err > 0) || (!err && (sx > 0))) {
            err -= major << 1;
            minor = 1;
        } else
            minor = 0;
        /* Every step in x and in y adds its own step in depth. */
        if ((dx >= dy) || minor) {
            x0 += sx;
            z64 += sx * t2r_cp_z(t2r, 2);
        }
        if ((dx < dy) || minor) {
            y0 += sy;
            z64 += t2r_cp_z(t2r, 4);
        }
    }
}

static void
t2r_command(t2r_t *t2r)
{
    int opc = OPC(t2r->de[DE_CMD]);

    t2r->clipped = 0;
    t2r->xfer    = 0;
    if ((opc != OPC_NOOP) && (opc != OPC_INV_TEX) && (opc != OPC_LINE_3D) && (opc != OPC_TRIAN_3D))
        t2r_sync(t2r);

    switch (opc) {
        case OPC_NOOP:
            break;
        case OPC_BITBLT:
            t2r_bitblt(t2r);
            break;
        case OPC_LINE:
        case OPC_ELINE:
        case OPC_PLINE:
            t2r_line(t2r, opc);
            break;
        case OPC_RXFER:
        case OPC_WXFER:
            t2r_xfer_start(t2r, opc);
            if (t2r->xfer)
                return;
            break;
        case OPC_INV_TEX:
            /* Texels are always read from memory here. */
            break;
        case OPC_LD_TPAL:
            for (int i = 0; i < 16; i++)
                t2r->pal[i] = t2r_vram_rpix(t2r, (t2r->de[DE_TPAL_ORG] & 0x01fffff0) + (i << 1), 2);
            break;
        case OPC_LINE_3D:
        case OPC_TRIAN_3D:
            /* CP1 is XY1: loading a vertex must not start anything. */
            return;

        default:
            t2r_log("T2R: opcode %02X triggered through XY1\n", opc);
            break;
    }
    t2r_command_done(t2r);
}

static void
t2r_command_3d(t2r_t *t2r)
{
    int opc = OPC(t2r->de[DE_CMD]);

    t2r->clipped = 0;
    if (opc == OPC_TRIAN_3D)
        t2r_trian(t2r);
    else if (opc == OPC_LINE_3D) {
        t2r_sync(t2r);
        t2r_line_3d(t2r);
    } else
        t2r_log("T2R: opcode %02X triggered through 3D_TRIG\n", opc);
    t2r_command_done(t2r);
}

/* ------------------------------------------------------------------ */
/* Display list processor                                             */
/* ------------------------------------------------------------------ */
static uint64_t
t2r_us(double us)
{
    return (uint64_t) ((us * (double) TIMER_USEC) / 4294967296.0);
}

/* Let the commands drawn since the last call occupy the engine. */
static void
t2r_take_time(t2r_t *t2r, int list)
{
    if (t2r->timing) {
        uint64_t start = (t2r->busy_until > tsc) ? t2r->busy_until : tsc;

        if (list)
            t2r->list_start = start;
        t2r->busy_until = start + t2r_us(t2r->work);
    }
    t2r->work = 0.0;
}

static __inline int
t2r_busy(const t2r_t *t2r)
{
    return t2r->timing && (tsc < t2r->busy_until);
}

/* A status read found the engine busy until the given time. A program that
   does nothing but ask again would get the same answer until then, so time
   passes in larger steps: running such a loop millions of times a second
   costs the host far more than it is worth. */
static void
t2r_spin(t2r_t *t2r, int busy, uint64_t until)
{
    if (!busy) {
        t2r->spin = 0;
        return;
    }
    if ((++t2r->spin > 3) && (tsc != t2r->spin_tsc) && (until > tsc)) {
        uint64_t left = until - tsc;
        uint64_t most = t2r_us(T2R_SPIN_US);

        cycles -= (int) MIN(left, most);
        t2r->spin_tsc = tsc;
    }
}

static void
t2r_dl_run(t2r_t *t2r, uint32_t ctrl)
{
    uint32_t end  = ctrl & 0x01fffff0;
    int      fmt  = (ctrl >> 29) & 1;
    double   list = 0.0; /* us: when the list processor is done with an entry */
    double   eng  = 0.0; /* and when the engine is done with the last command */

    /* Lists cannot nest, and a list cannot be longer than the memory. */
    if (t2r->dl_running)
        return;
    t2r->dl_running = 1;

    for (int n = 0; (t2r->dl_cur != end) && (n < (VRAM_SIZE >> 4)); n++) {
        uint32_t iw[4];
        int      regs = 4;

        for (int i = 0; i < 4; i++)
            iw[i] = t2r_vram_r32(t2r, t2r->dl_cur + (i << 2));
        t2r->dl_cur = (t2r->dl_cur + 16) & 0x01fffff0;

        if (fmt) {
            t2r_de_write(t2r, DE_XY0 << 2, iw[0], 0xffffffff);
            t2r_de_write(t2r, DE_XY2 << 2, iw[1], 0xffffffff);
            t2r_de_write(t2r, DE_XY3 << 2, iw[2], 0xffffffff);
            t2r_de_write(t2r, DE_XY1 << 2, iw[3], 0xffffffff);
        } else if (iw[0] & 0x02000000) {
            /* Text instructions came with the Ticket to Ride IV; a real
               board draws nothing for them. */
            t2r_log("T2R: display list text instruction %08X\n", iw[0]);
        } else if (iw[0] & 0x01000000) {
            t2r_log("T2R: display list DMA %08X -> %08X\n", iw[1], iw[2]);
        } else {
            int count = (iw[0] >> 26) & 3;

            if (!count)
                count = 3;
            regs = count;
            for (int i = 0; i < count; i++)
                t2r_de_write(t2r, ((iw[0] >> (i << 3)) & 0xfc) | ((iw[0] & (0x10000000 << i)) ? 0x100 : 0), iw[i + 1], 0xffffffff);
        }

        /* The next command is read while the engine draws, but waits for it.
           A small triangle takes less time than its 25 registers. */
        list += T2R_TIME_LIST + (regs * T2R_TIME_LIST_R);
        if (t2r->work > 0.0) {
            list = MAX(list, eng);
            eng  = list + t2r->work;

            t2r->work = 0.0;
        }
    }
    t2r->work       = MAX(list, eng);
    t2r->dl_running = 0;

    /* The address register is left at the end of the list. */
    t2r->dl_used       = 1;
    t2r->de[DE_DL_ADR] = t2r->dl_cur;
    t2r_take_time(t2r, 1);
}

/* ------------------------------------------------------------------ */
/* Register blocks                                                    */
/* ------------------------------------------------------------------ */
static uint32_t
t2r_de_read(t2r_t *t2r, uint32_t addr)
{
    int      reg = (addr & 0x1fc) >> 2;
    uint32_t cmd = t2r->de[DE_CMD];
    int      busy;

    if (reg == (0x1f8 >> 2))
        reg = DE_DL_ADR;
    else if (reg == (0x1fc >> 2))
        reg = DE_DL_CNTRL;

    switch (reg) {
        case DE_PCTRL:
            return (t2r->de[DE_PCTRL] & 0xffff) | (t2r->lpat_len << 16) | (t2r->lpat_max << 21) | (t2r->lpat_pos << 24) | ((uint32_t) t2r->lpat_scale << 29);
        case DE_FLOW:
            t2r_spin(t2r, !t2r->xfer && t2r_busy(t2r), t2r->busy_until);
            /* Bit 3 stays clear during a host transfer (measured), although
               the manual makes it the signal that data can be taken. */
            return (t2r->xfer ? 0x01 : (t2r_busy(t2r) ? 0x1b : 0x00)) | (t2r->clipped ? 0x04 : 0x00);
        case DE_BUSY:
            /* Not ready for a new command, because one waits already. */
            busy = t2r->timing && (tsc < t2r->list_start);
            t2r_spin(t2r, busy, t2r->list_start);
            return busy;
        case DE_CMD_3D:
            return cmd;
        case DE_CMD_OPC:
            return cmd & 0xff;
        case DE_CMD_ROP:
            return (cmd >> 8) & 0xff;
        case DE_CMD_STYLE:
            return (cmd >> 16) & 0x0f;
        case DE_CMD_PATRN:
            return (cmd >> 24) & 0x0f;
        case DE_CMD_CLP:
            return (cmd >> 21) & 0x07;
        case DE_CMD_HDF:
            return (cmd >> 28) & 0x07;
        case DE_CP0 ... DE_CP0 + 4:
            return t2r->de[reg - DE_CP0 + DE_XY0];
        case DE_DL_ADR:
            /* Bit 30: one list runs and another waits. */
            busy = t2r->timing && (tsc < t2r->list_start);
            t2r_spin(t2r, busy, t2r->list_start);
            return (t2r->de[DE_DL_ADR] & ~0x40000000) | (busy ? 0x40000000 : 0);
        case DE_DL_CNTRL:
            /* Only the status bits read back; bit 10 is "stopped". */
            t2r_spin(t2r, t2r_busy(t2r), t2r->busy_until);
            if (t2r_busy(t2r))
                return 0;
            return t2r->dl_used ? 0x00000400 : 0x0001fc70;
        case DE_3D_TRIG:
            return 0;

        default:
            return t2r->de[reg];
    }
}

static void
t2r_recalcmapping(t2r_t *t2r);

static void
t2r_de_write(t2r_t *t2r, uint32_t addr, uint32_t val, uint32_t mask)
{
    int      reg = (addr & 0x1fc) >> 2;
    uint32_t cmd = t2r->de[DE_CMD];
    uint32_t old;

    if (reg == (0x1f8 >> 2))
        reg = DE_DL_ADR;
    else if (reg == (0x1fc >> 2))
        reg = DE_DL_CNTRL;
    else if (reg == DE_CMD_3D)
        reg = DE_CMD;
    else if ((reg >= DE_CP0) && (reg <= (DE_CP0 + 4)))
        reg += DE_XY0 - DE_CP0;

    t2r->spin = 0;
    old       = t2r->de[reg];
    switch (reg) {
        case DE_FLOW:
        case DE_BUSY:
            return;
        case DE_INTP:
            /* A real board reads 0 here after a write of 0, so any write
               clears both bits (or reading does; not told apart yet). */
            t2r->de[DE_INTP] = 0;
            t2r_update_irq(t2r);
            return;
        case DE_CMD_OPC:
            t2r->de[DE_CMD] = (cmd & ~(0x000000ff & mask)) | (val & mask & 0xff);
            return;
        case DE_CMD_ROP:
            t2r->de[DE_CMD] = (cmd & ~(0x0000ff00 & (mask << 8))) | ((val & mask & 0xff) << 8);
            return;
        case DE_CMD_STYLE:
            if (mask & 0xff)
                t2r->de[DE_CMD] = (cmd & ~0x000f0000) | ((val & 0x0f) << 16);
            return;
        case DE_CMD_PATRN:
            if (mask & 0xff)
                t2r->de[DE_CMD] = (cmd & ~0x0f000000) | ((val & 0x0f) << 24);
            return;
        case DE_CMD_CLP:
            if (mask & 0xff)
                t2r->de[DE_CMD] = (cmd & ~0x00e00000) | ((val & 0x07) << 21);
            return;
        case DE_CMD_HDF:
            if (mask & 0xff)
                t2r->de[DE_CMD] = (cmd & ~0x70000000) | ((val & 0x07) << 28);
            return;

        default:
            break;
    }

    t2r->de[reg] = (old & ~mask) | (val & mask);

    switch (reg) {
        case DE_INTM:
            t2r_update_irq(t2r);
            break;
        case DE_XYW_AD:
            t2r_recalcmapping(t2r);
            break;
        case DE_XY1:
            if (mask & 0xff000000)
                t2r_command(t2r);
            break;
        case DE_3D_TRIG:
            if (mask & 0xff000000)
                t2r_command_3d(t2r);
            break;
        case DE_DL_ADR:
            if (mask & 0xff000000)
                t2r->dl_cur = t2r->de[DE_DL_ADR] & 0x01fffff0;
            break;
        case DE_DL_CNTRL:
            if ((mask & 0xff000000) && !(t2r->de[DE_DL_CNTRL] & 0x80000000))
                t2r_dl_run(t2r, t2r->de[DE_DL_CNTRL]);
            break;

        default:
            break;
    }
}

/* RAMDAC registers: RS2-0 of the RGB526. */
static uint8_t
t2r_dac_read(t2r_t *t2r, int rs)
{
    return ibm_rgb528_ramdac_in(0x03c6 + ((rs + 2) & 3), !!(rs & 4), t2r->svga.ramdac, &t2r->svga);
}

static void
t2r_dac_write(t2r_t *t2r, int rs, uint8_t val)
{
    ibm_rgb528_ramdac_out(0x03c6 + ((rs + 2) & 3), !!(rs & 4), val, t2r->svga.ramdac, &t2r->svga);
}

/* The native CRT controller drives the display when the VGA does not. */
static __inline int
t2r_native(const t2r_t *t2r)
{
    return !(t2r->vga_ctrl & VGA_VID_MUX);
}

static int
t2r_native_on(const t2r_t *t2r)
{
    return t2r_native(t2r) && ((t2r->global[G_CRT_1CON] & 0x40) && (t2r->global[G_CRT_2CON] & 0x100));
}

static uint32_t
t2r_global_read(t2r_t *t2r, uint32_t addr)
{
    int      reg  = (addr & 0xfc) >> 2;
    svga_t  *svga = &t2r->svga;
    uint32_t ret;

    if (reg < 8)
        return t2r_dac_read(t2r, reg);
    if ((reg >= (0x70 >> 2)) && (reg < (0xb0 >> 2)))
        return t2r_dac_read(t2r, (reg - (0x70 >> 2)) & 7);

    ret = t2r->global[reg];
    switch (reg) {
        case G_DB_ADR:
            ret &= 0x01ffffff;
            if (t2r->db_pending)
                ret |= 0x80000000;
            if (t2r_native_on(t2r) && (svga->vc < svga->dispend))
                ret |= 0x20000000;
            break;
        case G_CRT_LCNT:
            /* Counts from 1, the first line being the start of blank. */
            if (!t2r_native_on(t2r))
                return 0;
            if (svga->vc >= svga->dispend)
                ret = svga->vc - svga->dispend + 1;
            else
                ret = svga->vc + (svga->vtotal - svga->dispend) + 1;
            break;

        default:
            break;
    }
    return ret;
}

static void
t2r_global_write(t2r_t *t2r, uint32_t addr, uint32_t val, uint32_t mask)
{
    int      reg = (addr & 0xfc) >> 2;
    uint32_t old = t2r->global[reg];

    if (reg < 8) {
        if (mask & 0xff)
            t2r_dac_write(t2r, reg, val);
        return;
    }
    if ((reg >= (0x70 >> 2)) && (reg < (0xb0 >> 2))) {
        if (mask & 0xff)
            t2r_dac_write(t2r, (reg - (0x70 >> 2)) & 7, val);
        return;
    }
    if (reg == G_CRT_LCNT)
        return;

    t2r->global[reg] = (old & ~mask) | (val & mask);
    if (reg == G_DB_ADR) {
        if (t2r_native_on(t2r))
            t2r->db_pending = 1;
        else
            svga_recalctimings(&t2r->svga);
    } else if ((reg >= G_DB_PTCH) && (reg <= G_CRT_2CON) && (old != t2r->global[reg]))
        svga_recalctimings(&t2r->svga);
}

static uint32_t
t2r_mw_read(const t2r_t *t2r, int win, int reg)
{
    if (reg == MW_CTRL)
        return (t2r->mw[win][MW_CTRL] & ~0x100) | 0x100; /* not busy */
    if (reg == MW_ORG_B)
        reg = MW_ORG;
    return t2r->mw[win][reg];
}

static void
t2r_mw_write(t2r_t *t2r, int win, int reg, uint32_t val, uint32_t mask)
{
    if (reg == MW_ORG_B)
        reg = MW_ORG;
    t2r->mw[win][reg] = (t2r->mw[win][reg] & ~mask) | (val & mask);
    if ((reg == MW_AD) || (reg == MW_SZ))
        t2r_recalcmapping(t2r);
    if (reg == MW_CTRL)
        t2r->yuv_mask = 0;
    if ((reg == MW_CTRL) && (t2r->mw[win][MW_CTRL] & 0x00100000))
        t2r_log("T2R: window %i colour space conversion %08X\n", win, t2r->mw[win][MW_CTRL]);
}

/* The colour conversion tables of the memory windows, as read from a card. Red
   and blue are in halves of a step, the two parts of green in quarters. */
static const int16_t t2r_yuv_rv[256] = {
    -351, -348, -345, -343, -340, -337, -335, -332, -329, -326, -324, -321, -318, -315, -313, -310,
    -307, -304, -302, -299, -296, -293, -291, -288, -285, -282, -280, -277, -274, -271, -269, -266,
    -263, -260, -258, -255, -252, -250, -247, -244, -241, -239, -236, -233, -230, -228, -225, -222,
    -219, -217, -214, -211, -208, -206, -203, -200, -197, -195, -192, -189, -186, -184, -181, -178,
    -175, -173, -170, -167, -165, -162, -159, -156, -154, -151, -148, -145, -143, -140, -137, -134,
    -132, -129, -126, -123, -121, -118, -115, -112, -110, -107, -104, -101, -99, -96, -93, -90,
    -88, -85, -82, -80, -77, -74, -71, -69, -66, -63, -60, -58, -55, -52, -49, -47,
    -44, -41, -38, -36, -33, -30, -27, -25, -22, -19, -16, -14, -11, -8, -5, -3,
    0, 3, 5, 8, 11, 14, 16, 19, 22, 25, 27, 30, 33, 36, 38, 41,
    44, 47, 49, 52, 55, 58, 60, 63, 66, 69, 71, 74, 77, 80, 82, 85,
    88, 90, 93, 96, 99, 101, 104, 107, 110, 112, 115, 118, 121, 123, 126, 129,
    132, 134, 137, 140, 143, 145, 148, 151, 154, 156, 159, 162, 165, 167, 170, 173,
    175, 178, 181, 184, 186, 189, 192, 195, 197, 200, 203, 206, 208, 211, 214, 217,
    219, 222, 225, 228, 230, 233, 236, 239, 241, 244, 247, 250, 252, 255, 258, 260,
    263, 266, 269, 271, 274, 277, 280, 282, 285, 288, 291, 293, 296, 299, 302, 304,
    307, 310, 313, 315, 318, 321, 324, 326, 329, 332, 335, 337, 340, 343, 345, 348
};

static const int16_t t2r_yuv_gv[256] = {
    -357, -355, -352, -349, -346, -343, -341, -338, -335, -332, -329, -327, -324, -321, -318, -315,
    -313, -310, -307, -304, -302, -299, -296, -293, -290, -288, -285, -282, -279, -276, -274, -271,
    -268, -265, -262, -260, -257, -254, -251, -248, -246, -243, -240, -237, -235, -232, -229, -226,
    -223, -221, -218, -215, -212, -209, -207, -204, -201, -198, -195, -193, -190, -187, -184, -181,
    -179, -176, -173, -170, -168, -165, -162, -159, -156, -154, -151, -148, -145, -142, -140, -137,
    -134, -131, -128, -126, -123, -120, -117, -114, -112, -109, -106, -103, -101, -98, -95, -92,
    -89, -87, -84, -81, -78, -75, -73, -70, -67, -64, -61, -59, -56, -53, -50, -47,
    -45, -42, -39, -36, -34, -31, -28, -25, -22, -20, -17, -14, -11, -8, -6, -3,
    0, 3, 6, 8, 11, 14, 17, 20, 22, 25, 28, 31, 34, 36, 39, 42,
    45, 47, 50, 53, 56, 59, 61, 64, 67, 70, 73, 75, 78, 81, 84, 87,
    89, 92, 95, 98, 101, 103, 106, 109, 112, 114, 117, 120, 123, 126, 128, 131,
    134, 137, 140, 142, 145, 148, 151, 154, 156, 159, 162, 165, 168, 170, 173, 176,
    179, 181, 184, 187, 190, 193, 195, 198, 201, 204, 207, 209, 212, 215, 218, 221,
    223, 226, 229, 232, 235, 237, 240, 243, 246, 248, 251, 254, 257, 260, 262, 265,
    268, 271, 274, 276, 279, 282, 285, 288, 290, 293, 296, 299, 302, 304, 307, 310,
    313, 315, 318, 321, 324, 327, 329, 332, 335, 338, 341, 343, 346, 349, 352, 355
};

static const int16_t t2r_yuv_bu[256] = {
    -444, -440, -437, -433, -430, -426, -423, -419, -416, -412, -409, -406, -402, -399, -395, -392,
    -388, -385, -381, -378, -374, -371, -367, -364, -360, -357, -354, -350, -347, -343, -340, -336,
    -333, -329, -326, -322, -319, -315, -312, -308, -305, -302, -298, -295, -291, -288, -284, -281,
    -277, -274, -270, -267, -263, -260, -256, -253, -250, -246, -243, -239, -236, -232, -229, -225,
    -222, -218, -215, -211, -208, -204, -201, -198, -194, -191, -187, -184, -180, -177, -173, -170,
    -166, -163, -159, -156, -153, -149, -146, -142, -139, -135, -132, -128, -125, -121, -118, -114,
    -111, -107, -104, -101, -97, -94, -90, -87, -83, -80, -76, -73, -69, -66, -62, -59,
    -55, -52, -49, -45, -42, -38, -35, -31, -28, -24, -21, -17, -14, -10, -7, -3,
    0, 3, 7, 10, 14, 17, 21, 24, 28, 31, 35, 38, 42, 45, 49, 52,
    55, 59, 62, 66, 69, 73, 76, 80, 83, 87, 90, 94, 97, 101, 104, 107,
    111, 114, 118, 121, 125, 128, 132, 135, 139, 142, 146, 149, 153, 156, 159, 163,
    166, 170, 173, 177, 180, 184, 187, 191, 194, 198, 201, 204, 208, 211, 215, 218,
    222, 225, 229, 232, 236, 239, 243, 246, 250, 253, 256, 260, 263, 267, 270, 274,
    277, 281, 284, 288, 291, 295, 298, 302, 305, 308, 312, 315, 319, 322, 326, 329,
    333, 336, 340, 343, 347, 350, 354, 357, 360, 364, 367, 371, 374, 378, 381, 385,
    388, 392, 395, 399, 402, 406, 409, 412, 416, 419, 423, 426, 430, 433, 437, 440
};

static const int16_t t2r_yuv_gu[256] = {
    -173, -171, -170, -169, -167, -166, -164, -163, -162, -160, -159, -158, -156, -155, -154, -152,
    -151, -150, -148, -147, -146, -144, -143, -142, -140, -139, -137, -136, -135, -133, -132, -131,
    -129, -128, -127, -125, -124, -123, -121, -120, -119, -117, -116, -115, -113, -112, -111, -109,
    -108, -106, -105, -104, -102, -101, -100, -98, -97, -96, -94, -93, -92, -90, -89, -88,
    -86, -85, -84, -82, -81, -80, -78, -77, -75, -74, -73, -71, -70, -69, -67, -66,
    -65, -63, -62, -61, -59, -58, -57, -55, -54, -53, -51, -50, -49, -47, -46, -44,
    -43, -42, -40, -39, -38, -36, -35, -34, -32, -31, -30, -28, -27, -26, -24, -23,
    -22, -20, -19, -18, -16, -15, -13, -12, -11, -9, -8, -7, -5, -4, -3, -1,
    0, 1, 3, 4, 5, 7, 8, 9, 11, 12, 13, 15, 16, 18, 19, 20,
    22, 23, 24, 26, 27, 28, 30, 31, 32, 34, 35, 36, 38, 39, 40, 42,
    43, 44, 46, 47, 49, 50, 51, 53, 54, 55, 57, 58, 59, 61, 62, 63,
    65, 66, 67, 69, 70, 71, 73, 74, 75, 77, 78, 80, 81, 82, 84, 85,
    86, 88, 89, 90, 92, 93, 94, 96, 97, 98, 100, 101, 102, 104, 105, 106,
    108, 109, 111, 112, 113, 115, 116, 117, 119, 120, 121, 123, 124, 125, 127, 128,
    129, 131, 132, 133, 135, 136, 137, 139, 140, 142, 143, 144, 146, 147, 148, 150,
    151, 152, 154, 155, 156, 158, 159, 160, 162, 163, 164, 166, 167, 169, 170, 171
};

static uint32_t
t2r_yuv_table(uint32_t li)
{
    int i = li & 0xff;

    if (li & 0x200)
        return ((t2r_yuv_gu[i] & 0x3ff) << 16) | (t2r_yuv_bu[i] & 0x3ff);
    return ((t2r_yuv_gv[i] & 0x3ff) << 16) | (t2r_yuv_rv[i] & 0x3ff);
}

static uint32_t
t2r_mw_size(uint32_t sz);

static __inline int
t2r_byte(int v)
{
    return (v < 0) ? 0 : ((v > 255) ? 255 : v);
}

static uint32_t
t2r_yuv_pixel(int y, int u, int v, int depth)
{
    int r = t2r_byte(((y * 2) + 1 + t2r_yuv_rv[v]) >> 1);
    int g = t2r_byte(y - ((t2r_yuv_gv[v] + t2r_yuv_gu[u]) >> 2));
    int b = t2r_byte(((y * 2) + 1 + t2r_yuv_bu[u]) >> 1);

    switch (depth) {
        case 0: /* 555 */
            return ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
        case 1: /* 565 */
            return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
        default:
            return (r << 16) | (g << 8) | b;
    }
}

/* A window that converts: the CPU writes YUV, the memory gets RGB. This is how
   the DirectDraw driver shows video. Every case was compared with a card. 4:2:2
   has two pixels in a dword, 4:4:4 one, so the addresses stretch or shrink. */
static void
t2r_yuv_write(t2r_t *t2r, int win, uint32_t addr, uint32_t val)
{
    uint32_t ctrl  = t2r->mw[win][MW_CTRL];
    uint32_t size  = t2r_mw_size(t2r->mw[win][MW_SZ]) - 1;
    uint32_t org   = t2r->mw[win][MW_ORG] & 0x01fff000 & ~size;
    int      depth = (((ctrl >> 26) & 3) == 1) ? ((ctrl >> 19) & 1) : 2;
    int      bytes = (depth == 2) ? 4 : 2;
    int      count = (ctrl & 0x00800000) ? 1 : 2;
    uint8_t  flip  = (t2r->mwc_fcnt & 0x00010000) ? 0x80 : 0; /* U and V with a sign */
    uint8_t  u;
    uint8_t  v;

    val  = t2r_hdf(val, (ctrl >> 16) & 7);
    u    = (val & 0xff) ^ flip;
    v    = ((val >> 16) & 0xff) ^ flip;
    addr = (org + ((((addr & size) >> 2) * count) * bytes)) & (VRAM_SIZE - 1);
    t2r_sync_page(t2r, addr, 1);
    for (int i = 0; i < count; i++)
        t2r_vram_wpix(t2r, addr + (i * bytes), t2r_yuv_pixel((val >> (8 + (i * 16))) & 0xff, u, v, depth), bytes);
}

/* Needs a whole dword. A card converts smaller writes at once, and takes what
   the PC has left on the bus for the missing bytes. On a modern PC that is
   the line of memory which the processor fetched last, at the same place in
   the line. That belongs to the PC and not to the card, and a program that is
   copying a picture often has the right bytes there, so collect them. */
static void
t2r_yuv_collect(t2r_t *t2r, int win, uint32_t addr, uint32_t data, uint32_t mask)
{
    addr &= ~3;
    if (addr != t2r->yuv_adr) {
        t2r->yuv_adr  = addr;
        t2r->yuv_mask = 0;
    }
    t2r->yuv_data = (t2r->yuv_data & ~mask) | (data & mask);
    t2r->yuv_mask |= mask;
    if (t2r->yuv_mask == 0xffffffff) {
        t2r->yuv_mask = 0;
        t2r_yuv_write(t2r, win, addr, t2r->yuv_data);
    }
}

static uint32_t
t2r_window_read(t2r_t *t2r, uint32_t addr)
{
    addr &= 0xfc;
    if (addr < 0x28)
        return t2r_mw_read(t2r, 0, addr >> 2);
    if (addr < 0x50)
        return t2r_mw_read(t2r, 1, (addr - 0x28) >> 2);
    switch (addr) {
        case 0x50:
            return t2r->mwc_fcnt;
        case 0x58:
            return t2r->yuv_li;
        case 0x5c:
            return t2r_yuv_table(t2r->yuv_li);
        case 0x60:
            return t2r->mws_ctrl;
        default:
            return 0;
    }
}

static void
t2r_window_write(t2r_t *t2r, uint32_t addr, uint32_t val, uint32_t mask)
{
    addr &= 0xfc;
    if (addr < 0x28)
        t2r_mw_write(t2r, 0, addr >> 2, val, mask);
    else if (addr < 0x50)
        t2r_mw_write(t2r, 1, (addr - 0x28) >> 2, val, mask);
    else if (addr == 0x50)
        t2r->mwc_fcnt = (t2r->mwc_fcnt & ~mask) | (val & mask);
    else if (addr == 0x58)
        t2r->yuv_li = (t2r->yuv_li & ~mask) | (val & mask);
    else if (addr == 0x60)
        t2r->mws_ctrl = (t2r->mws_ctrl & ~mask) | (val & mask);
}

/* The configuration registers, in the I/O block and mirrored at RBASE_I. */
static uint32_t
t2r_config_read(t2r_t *t2r, int reg)
{
    uint32_t ret;

    switch (reg) {
        case IO_RBASE_G:
        case IO_RBASE_W:
        case IO_RBASE_D:
        case IO_RBASE_C:
        case IO_RBASE_I:
            return t2r->rbase[reg >> 2];
        case IO_RBASE_E:
            return t2r->rbase_e | 0x02; /* 128 KB */
        case IO_ID:
            return 0x48408d41;
        case IO_CONFIG1:
            return t2r->config1;
        case IO_CONFIG2:
            return t2r->config2;
        case IO_SGRAM:
            return t2r->sgram;
        case IO_SSWTCH:
            return (t2r->sswtch & 0xff) * 0x00010001;
        case IO_DDC:
            ret = t2r->ddc_ctrl & 0x305;
            if (i2c_gpio_get_sda(t2r->i2c))
                ret |= 0x02;
            if (i2c_gpio_get_scl(t2r->i2c))
                ret |= 0x08;
            return ret;
        case IO_VGA_CTRL:
            return t2r->vga_ctrl;
        default:
            return 0;
    }
}

static void
t2r_vga_update(t2r_t *t2r);

static void
t2r_config_write(t2r_t *t2r, int reg, uint32_t val, uint32_t mask)
{
#define MERGE(old) (((old) & ~mask) | (val & mask))
    switch (reg) {
        case IO_RBASE_G:
        case IO_RBASE_W:
        case IO_RBASE_D:
        case IO_RBASE_C:
        case IO_RBASE_I:
            t2r->rbase[reg >> 2] = MERGE(t2r->rbase[reg >> 2]) & 0xffffff00;
            t2r_recalcmapping(t2r);
            break;
        case IO_CONFIG1:
            t2r->config1 = MERGE(t2r->config1) & 0x33133706;
            if (t2r->config1 & 0x02) {
                /* Soft reset of the drawing engine. */
                t2r->xfer    = 0;
                t2r->clipped = 0;
            }
            t2r_recalcmapping(t2r);
            break;
        case IO_CONFIG2:
            /* The jumpers in bits 31-24 and 6-0 are read only. */
            t2r->config2 = (t2r->config2 & 0xff00007f) | (MERGE(t2r->config2) & 0x00ffff80);
            break;
        case IO_SGRAM:
            t2r->sgram = MERGE(t2r->sgram) & 0x7fffffff;
            break;
        case IO_SSWTCH:
            t2r->sswtch = MERGE(t2r->sswtch) & 0xff;
            break;
        case IO_DDC:
            t2r->ddc_ctrl = MERGE(t2r->ddc_ctrl) & 0x305;
            if (((t2r->ddc_ctrl >> 8) & 3) == 2)
                i2c_gpio_set(t2r->i2c, t2r->ddc_ctrl & 1, !!(t2r->ddc_ctrl & 4));
            else
                i2c_gpio_set(t2r->i2c, 1, 1);
            break;
        case IO_VGA_CTRL:
            t2r->vga_ctrl = MERGE(t2r->vga_ctrl) & 0xffff;
            t2r_vga_update(t2r);
            break;
        default:
            break;
    }
#undef MERGE
}

static uint32_t
t2r_io_dword_read(t2r_t *t2r, int reg)
{
    if (reg <= IO_VGA_CTRL)
        return t2r_config_read(t2r, reg);
    if ((reg >= IO_MW1) && (reg < (IO_MW1 + (MW_REGS << 2))))
        return t2r_mw_read(t2r, 1, (reg - IO_MW1) >> 2);
    if ((reg >= IO_BIOS1) && (reg < (IO_BIOS1 + 0x10)))
        return t2r->bios_regs[(reg - IO_BIOS1) >> 2];
    if ((reg >= IO_DAC) && (reg < (IO_DAC + 0x40)))
        return t2r_dac_read(t2r, ((reg - IO_DAC) >> 2) & 7);
    if ((reg >= 0xd0) && (reg < 0xe0))
        return t2r->dma[(reg - 0xd0) >> 2];
    return 0;
}

static void
t2r_io_dword_write(t2r_t *t2r, int reg, uint32_t val, uint32_t mask)
{
    if (reg <= IO_VGA_CTRL)
        t2r_config_write(t2r, reg, val, mask);
    else if ((reg >= IO_MW1) && (reg < (IO_MW1 + (MW_REGS << 2))))
        t2r_mw_write(t2r, 1, (reg - IO_MW1) >> 2, val, mask);
    else if ((reg >= IO_BIOS1) && (reg < (IO_BIOS1 + 0x10))) {
        uint32_t *r = &t2r->bios_regs[(reg - IO_BIOS1) >> 2];

        *r = (*r & ~mask) | (val & mask);
    } else if ((reg >= IO_DAC) && (reg < (IO_DAC + 0x40))) {
        if (mask & 0xff)
            t2r_dac_write(t2r, ((reg - IO_DAC) >> 2) & 7, val);
    } else if ((reg >= 0xd0) && (reg < 0xe0)) {
        uint32_t *r = &t2r->dma[(reg - 0xd0) >> 2];

        *r = (*r & ~mask) | (val & mask);
    } else if (reg == 0xe0)
        t2r_log("T2R: DMA trigger %08X -> %08X count %08X cmd %08X\n", t2r->dma[0], t2r->dma[1], t2r->dma[2], t2r->dma[3]);
}

static uint32_t
t2r_int_read(t2r_t *t2r, uint32_t addr)
{
    addr &= 0xfc;
    if (addr == 0x00)
        return t2r->gintp | ((t2r->de[DE_INTP] & 3) << 8);
    if (addr == 0x04)
        return t2r->gintm;
    if ((addr >= 0x80) && (addr <= 0xb0))
        return t2r_config_read(t2r, addr - 0x80);
    if ((addr >= 0xb4) && (addr <= 0xc0))
        return t2r->bios_regs[(addr - 0xb4) >> 2];
    if ((addr >= 0xd0) && (addr < 0xe0))
        return t2r->dma[(addr - 0xd0) >> 2];
    return 0;
}

static void
t2r_int_write(t2r_t *t2r, uint32_t addr, uint32_t val, uint32_t mask)
{
    addr &= 0xfc;
    if (addr == 0x00) {
        t2r->gintp &= ~(val & mask & 3);
        t2r_update_irq(t2r);
    } else if (addr == 0x04) {
        t2r->gintm = (t2r->gintm & ~mask) | (val & mask);
        t2r_update_irq(t2r);
    } else if ((addr >= 0x80) && (addr <= 0xb0))
        t2r_config_write(t2r, addr - 0x80, val, mask);
    else if ((addr >= 0xb4) && (addr <= 0xc0))
        t2r_io_dword_write(t2r, IO_BIOS1 + addr - 0xb4, val, mask);
    else if ((addr >= 0xd0) && (addr <= 0xe0))
        t2r_io_dword_write(t2r, addr, val, mask);
}

/* ------------------------------------------------------------------ */
/* Memory decode                                                      */
/* ------------------------------------------------------------------ */
enum {
    SEL_NONE = 0,
    SEL_G,
    SEL_W,
    SEL_D,
    SEL_I,
    SEL_MW0,
    SEL_MW1,
    SEL_XY
};

static __inline uint32_t
t2r_mw_size(uint32_t sz)
{
    sz &= 0x0f;
    return 0x1000 << ((sz > 0x0d) ? 0x0d : sz);
}

static __inline int
t2r_mw_hit(const t2r_t *t2r, int win, uint32_t addr)
{
    return (t2r->config1 & (CFG1_EW0 << win)) && !((addr ^ t2r->mw[win][MW_AD]) & ~(t2r_mw_size(t2r->mw[win][MW_SZ]) - 1));
}

/* Every block has its own address, so all mappings come through here. */
static int
t2r_decode(const t2r_t *t2r, uint32_t addr)
{
    if ((t2r->config1 & CFG1_EG) && ((addr & 0xffffff00) == t2r->rbase[0]))
        return SEL_G;
    if ((t2r->config1 & CFG1_EW) && ((addr & 0xffffff00) == t2r->rbase[1]))
        return SEL_W;
    if ((t2r->config1 & CFG1_ED) && ((addr - t2r->rbase[2]) < 0x200))
        return SEL_D;
    if ((t2r->config1 & CFG1_EI) && ((addr & 0xffffff00) == t2r->rbase[4]))
        return SEL_I;
    if (t2r_mw_hit(t2r, 0, addr))
        return SEL_MW0;
    if (t2r_mw_hit(t2r, 1, addr))
        return SEL_MW1;
    if (t2r->config1 & CFG1_EXA) {
        uint32_t xyw = t2r->de[DE_XYW_AD];

        if (!((addr ^ xyw) & ~(t2r_mw_size(xyw >> 8) - 1)))
            return SEL_XY;
    }
    return SEL_NONE;
}

static uint32_t
t2r_mw_offset(const t2r_t *t2r, int win, uint32_t addr)
{
    uint32_t mask = t2r_mw_size(t2r->mw[win][MW_SZ]) - 1;

    return ((t2r->mw[win][MW_ORG] & 0x01fff000 & ~mask) | (addr & mask)) & (VRAM_SIZE - 1);
}

static uint32_t
t2r_mem_read(t2r_t *t2r, uint32_t addr, int bytes)
{
    int      sel = t2r_decode(t2r, addr);
    uint32_t ret = 0xffffffff;

    /* The processor waits for the answer to a register read. */
    if ((sel != SEL_MW0) && (sel != SEL_MW1))
        cycles -= pci_nonburst_time + pci_burst_time;

    switch (sel) {
        case SEL_G:
            ret = t2r_global_read(t2r, addr) >> ((addr & 3) << 3);
            break;
        case SEL_W:
            ret = t2r_window_read(t2r, addr) >> ((addr & 3) << 3);
            break;
        case SEL_D:
            ret = t2r_de_read(t2r, addr - t2r->rbase[2]) >> ((addr & 3) << 3);
            break;
        case SEL_I:
            ret = t2r_int_read(t2r, addr) >> ((addr & 3) << 3);
            break;
        case SEL_MW0:
        case SEL_MW1:
            {
                int win = sel - SEL_MW0;
                int hdf = (t2r->mw[win][MW_CTRL] >> 16) & 7;

                if ((t2r->mw[win][MW_CTRL] >> 4) & 3)
                    break; /* virtual buffer, which this board does not have, or off */
                addr = t2r_mw_offset(t2r, win, addr);
                t2r_sync_page(t2r, addr, 0);
                if (hdf)
                    ret = t2r_hdf(t2r_vram_r32(t2r, addr), hdf) >> ((addr & 3) << 3);
                else
                    ret = t2r_vram_rpix(t2r, addr, bytes);
                cycles -= video_timing_get(&t2r->svga.timing)->read_l;
                break;
            }
        case SEL_XY:
            if (t2r->xfer == OPC_RXFER) {
                if (!t2r->xfer_bytes) {
                    t2r->xfer_data  = t2r_xfer_read(t2r);
                    t2r->xfer_bytes = 4;
                }
                ret = t2r->xfer_data;
                if (bytes < 4)
                    t2r->xfer_data >>= bytes << 3;
                t2r->xfer_bytes = (t2r->xfer_bytes > bytes) ? (t2r->xfer_bytes - bytes) : 0;
            }
            break;

        default:
            break;
    }
    return ret;
}

static void
t2r_mem_write(t2r_t *t2r, uint32_t addr, uint32_t val, int bytes)
{
    int      sel   = t2r_decode(t2r, addr);
    int      shift = (addr & 3) << 3;
    uint32_t mask  = (bytes == 4) ? 0xffffffff : (((1U << (bytes << 3)) - 1) << shift);

    switch (sel) {
        case SEL_G:
            t2r_global_write(t2r, addr, val << shift, mask);
            break;
        case SEL_W:
            t2r_window_write(t2r, addr, val << shift, mask);
            break;
        case SEL_D:
            t2r_de_write(t2r, addr - t2r->rbase[2], val << shift, mask);
            break;
        case SEL_I:
            t2r_int_write(t2r, addr, val << shift, mask);
            break;
        case SEL_MW0:
        case SEL_MW1:
            {
                int      win  = sel - SEL_MW0;
                int      hdf  = (t2r->mw[win][MW_CTRL] >> 16) & 7;
                uint32_t pl   = t2r->mw[win][MW_MASK];
                uint32_t data = val << shift;

                if ((t2r->mw[win][MW_CTRL] >> 24) & 3)
                    break;
                /* At 8 bpp nothing is converted (measured). */
                if ((t2r->mw[win][MW_CTRL] & 0x00100000) && (t2r->mw[win][MW_CTRL] & 0x0c000000)) {
                    t2r_yuv_collect(t2r, win, addr, data, mask);
                    cycles -= video_timing_get(&t2r->svga.timing)->write_l;
                    break;
                }
                addr = t2r_mw_offset(t2r, win, addr);
                t2r_sync_page(t2r, addr, 1);
                if (hdf || (pl != 0xffffffff)) {
                    data = t2r_hdf(data, hdf);
                    mask = t2r_hdf(mask, hdf) & pl;
                    addr &= ~3;
                    t2r_vram_wpix(t2r, addr, (t2r_vram_r32(t2r, addr) & ~mask) | (data & mask), 4);
                } else
                    t2r_vram_wpix(t2r, addr, val, bytes);
                cycles -= video_timing_get(&t2r->svga.timing)->write_l;
                break;
            }
        case SEL_XY:
            if (t2r->xfer == OPC_WXFER) {
                if (bytes == 4) {
                    t2r_xfer_write(t2r, val);
                    break;
                }
                /* Collect smaller writes into dwords. */
                t2r->xfer_data |= (val & ((1U << (bytes << 3)) - 1)) << (t2r->xfer_bytes << 3);
                t2r->xfer_bytes += bytes;
                if (t2r->xfer_bytes >= 4) {
                    uint32_t dw = t2r->xfer_data;

                    t2r->xfer_data  = 0;
                    t2r->xfer_bytes = 0;
                    t2r_xfer_write(t2r, dw);
                }
            } else if (!(t2r->de[DE_BUF_CTRL] & BUF_CS)) {
                t2r_cache_write(t2r, addr, val << shift, mask);
            }
            break;

        default:
            break;
    }
}

static uint8_t
t2r_readb(uint32_t addr, void *priv)
{
    return t2r_mem_read((t2r_t *) priv, addr, 1);
}

static uint16_t
t2r_readw(uint32_t addr, void *priv)
{
    if ((addr & 3) == 3)
        return t2r_readb(addr, priv) | (t2r_readb(addr + 1, priv) << 8);
    return t2r_mem_read((t2r_t *) priv, addr, 2);
}

static uint32_t
t2r_readl(uint32_t addr, void *priv)
{
    if (addr & 3)
        return t2r_readw(addr, priv) | ((uint32_t) t2r_readw(addr + 2, priv) << 16);
    return t2r_mem_read((t2r_t *) priv, addr, 4);
}

static void
t2r_writeb(uint32_t addr, uint8_t val, void *priv)
{
    t2r_mem_write((t2r_t *) priv, addr, val, 1);
}

static void
t2r_writew(uint32_t addr, uint16_t val, void *priv)
{
    if ((addr & 3) == 3) {
        t2r_writeb(addr, val, priv);
        t2r_writeb(addr + 1, val >> 8, priv);
    } else
        t2r_mem_write((t2r_t *) priv, addr, val, 2);
}

static void
t2r_writel(uint32_t addr, uint32_t val, void *priv)
{
    if (addr & 3) {
        t2r_writew(addr, val, priv);
        t2r_writew(addr + 2, val >> 16, priv);
    } else
        t2r_mem_write((t2r_t *) priv, addr, val, 4);
}

static void
t2r_recalcmapping(t2r_t *t2r)
{
    int mem = !!(t2r->pci_command & PCI_COMMAND_MEM);

    if (mem && (t2r->config1 & (CFG1_EG | CFG1_EW | CFG1_ED | CFG1_EI))) {
        /* The blocks sit within 64 KB of each other: in BAR4, or in the
           real-mode window the BIOS moves them to. */
        uint32_t low  = 0xffffffff;
        uint32_t high = 0;

        for (int i = 0; i < 5; i++) {
            static const uint32_t en[5] = { CFG1_EG, CFG1_EW, CFG1_ED, 0, CFG1_EI };

            if (t2r->config1 & en[i]) {
                if (t2r->rbase[i] < low)
                    low = t2r->rbase[i];
                if (t2r->rbase[i] > high)
                    high = t2r->rbase[i];
            }
        }
        low &= ~MEM_GRANULARITY_MASK;
        high = (high + 0x200 + MEM_GRANULARITY_MASK) & ~MEM_GRANULARITY_MASK;
        if ((high - low) > 0x10000)
            high = low + 0x10000;
        mem_mapping_set_addr(&t2r->reg_mapping, low, high - low);
    } else
        mem_mapping_disable(&t2r->reg_mapping);

    for (int i = 0; i < 2; i++) {
        uint32_t size = t2r_mw_size(t2r->mw[i][MW_SZ]);

        if (mem && (t2r->config1 & (CFG1_EW0 << i)) && (t2r->mw[i][MW_AD] & ~(size - 1)))
            mem_mapping_set_addr(&t2r->mw_mapping[i], t2r->mw[i][MW_AD] & ~(size - 1), size);
        else
            mem_mapping_disable(&t2r->mw_mapping[i]);
    }

    if (mem && (t2r->config1 & CFG1_EXA)) {
        uint32_t size = t2r_mw_size(t2r->de[DE_XYW_AD] >> 8);

        mem_mapping_set_addr(&t2r->xyw_mapping, t2r->de[DE_XYW_AD] & ~(size - 1), size);
    } else
        mem_mapping_disable(&t2r->xyw_mapping);

    if (mem && (t2r->rom_bar & 1) && (t2r->config1 & CFG1_EE) && (t2r->rom_bar & 0xfffe0000))
        mem_mapping_set_addr(&t2r->bios_rom.mapping, t2r->rom_bar & 0xfffe0000, 0x8000);
    else
        mem_mapping_disable(&t2r->bios_rom.mapping);
}

/* ------------------------------------------------------------------ */
/* VGA                                                                */
/* ------------------------------------------------------------------ */
static void
t2r_vga_mapping(t2r_t *t2r)
{
    svga_t *svga = &t2r->svga;

    if ((t2r->pci_command & PCI_COMMAND_MEM) && ((t2r->vga_ctrl & (VGA_EN | VGA_MEM_EN)) == (VGA_EN | VGA_MEM_EN))) {
        switch (svga->gdcreg[6] & 0x0c) {
            case 0x00:
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
                svga->banked_mask = 0xffff;
                break;
            case 0x04:
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
                svga->banked_mask = 0xffff;
                break;
            case 0x08:
                mem_mapping_set_addr(&svga->mapping, 0xb0000, 0x08000);
                svga->banked_mask = 0x7fff;
                break;
            default:
                mem_mapping_set_addr(&svga->mapping, 0xb8000, 0x08000);
                svga->banked_mask = 0x7fff;
                break;
        }
    } else
        mem_mapping_disable(&svga->mapping);

    svga->read_bank = svga->write_bank = (t2r->vga_ctrl >> 8) << 13;
}

static void
t2r_vga_out(uint16_t addr, uint8_t val, void *priv)
{
    t2r_t  *t2r  = (t2r_t *) priv;
    svga_t *svga = &t2r->svga;
    uint8_t old;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (t2r->vga_ctrl & VGA_VDE)
                ibm_rgb528_ramdac_out(addr, 0, val, svga->ramdac, svga);
            return;

        case 0x3cf:
            if ((svga->gdcaddr & 15) == 6) {
                svga_out(addr, val, svga);
                t2r_vga_mapping(t2r);
                return;
            }
            break;

        case 0x3d4:
            svga->crtcreg = val & 0x3f;
            return;
        case 0x3d5:
            if (svga->crtcreg > 0x18)
                return;
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            old                       = svga->crtc[svga->crtcreg];
            svga->crtc[svga->crtcreg] = val;
            if (old != val) {
                if ((svga->crtcreg < 0xe) || (svga->crtcreg > 0x10)) {
                    if ((svga->crtcreg == 0xc) || (svga->crtcreg == 0xd)) {
                        svga->fullchange = 3;
                        if (!t2r_native(t2r))
                            svga->memaddr_latch = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) + ((svga->crtc[8] & 0x60) >> 5);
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
t2r_vga_in(uint16_t addr, void *priv)
{
    t2r_t  *t2r  = (t2r_t *) priv;
    svga_t *svga = &t2r->svga;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            if (t2r->vga_ctrl & VGA_VDE)
                return ibm_rgb528_ramdac_in(addr, 0, svga->ramdac, svga);
            return 0xff;
        case 0x3d4:
            return svga->crtcreg;
        case 0x3d5:
            return (svga->crtcreg > 0x18) ? 0xff : svga->crtc[svga->crtcreg];

        default:
            break;
    }
    return svga_in(addr, svga);
}

static void
t2r_vga_update(t2r_t *t2r)
{
    int on = (t2r->pci_command & PCI_COMMAND_IO) && (t2r->vga_ctrl & VGA_EN);

    if (on != t2r->vga_io) {
        if (on)
            io_sethandler(0x03a0, 0x0040, t2r_vga_in, NULL, NULL, t2r_vga_out, NULL, NULL, t2r);
        else
            io_removehandler(0x03a0, 0x0040, t2r_vga_in, NULL, NULL, t2r_vga_out, NULL, NULL, t2r);
        t2r->vga_io = on;
    }
    t2r_vga_mapping(t2r);
    t2r->svga.fullchange = t2r->svga.monitor->mon_changeframecount;
    svga_recalctimings(&t2r->svga);
}

/* ------------------------------------------------------------------ */
/* Display                                                            */
/* ------------------------------------------------------------------ */
static void
t2r_native_timings(t2r_t *t2r)
{
    svga_t         *svga  = &t2r->svga;
    const uint32_t *g     = t2r->global;
    int             hdisp = g[G_CRT_HAC] & 0x3fff;
    int             hblnk = g[G_CRT_HBL] & 0x3fff;
    int             vdisp = g[G_CRT_VAC] & 0x0fff;
    int             vblnk = g[G_CRT_VBL] & 0x0fff;
    int             bytes = 0;
    double          freq;

    svga->hoverride      = 1;
    svga->char_width     = 1;
    svga->dots_per_clock = 1;
    svga->fb_only        = 1;
    svga->adv_flags |= FLAG_NO_SHIFT3;
    svga->rowoffset         = g[G_DB_PTCH] & 0xfff0;
    svga->memaddr_latch     = g[G_DB_ADR] & 0x01fffff0 & (VRAM_SIZE - 1);
    svga->rowcount          = g[G_CRT_ZOOM] & 0x0f;
    svga->linedbl           = 0;
    svga->lowres            = 0;
    svga->interlace         = 0;
    svga->split             = 0xffffff;
    svga->vram_display_mask = VRAM_SIZE - 1;

    svga->monitor->mon_overscan_x = 16;
    svga->monitor->mon_overscan_y = 16;

    if (!t2r_native_on(t2r) || !hdisp || !vdisp || !hblnk || !vblnk) {
        /* Off or half programmed: blank, with sane timing. */
        svga->render     = svga_render_blank;
        svga->hdisp      = 640;
        svga->hdisp_time = 80;
        svga->htotal     = 100;
        svga->dispend = svga->vblankstart = svga->vsyncstart = 480;
        svga->vtotal                                         = 525;
        svga->clock                                          = (cpuclock * (double) (1ULL << 32)) / (25175000.0 / 8.0);
        return;
    }

    /* The CRT clock takes one 64-bit word of the RAMDAC pixel port, whose
       format says how many pixels that is. */
    for (bytes = 4; bytes >= 1; bytes--) {
        if (ibm_rgb528_ramdac_set_render(svga->ramdac, svga, bytes))
            break;
    }
    if (!bytes) {
        svga->render = svga_render_blank;
        bytes        = 1;
    }

    /* Registers are written one at a time, so odd sizes come up on the way
       from one mode to the next. */
    if (((hdisp << 3) / bytes) > 2048)
        svga->render = svga_render_blank;

    freq = ibm_rgb528_getclock_pll(0x04, svga->ramdac);
    if (freq < 1000000.0)
        freq = 25175000.0;
    freq = (freq * bytes) / 8.0;

    svga->clock       = (cpuclock * (double) (1ULL << 32)) / freq;
    svga->hdisp_time  = hdisp;
    svga->hdisp       = MIN((hdisp << 3) / bytes, 2048);
    svga->htotal      = hdisp + hblnk;
    svga->dispend     = vdisp;
    svga->vblankstart = vdisp;
    svga->vsyncstart  = vdisp + (g[0x48 >> 2] & 0x0fff);
    svga->vtotal      = vdisp + vblnk;

    t2r_log("T2R: %ix%i, %i bytes per pixel, pitch %i, total %ix%i, %f MHz\n", svga->hdisp, vdisp, bytes,
            svga->rowoffset, svga->htotal, svga->vtotal, (freq * 8.0) / bytes / 1000000.0);
}

static void
t2r_recalctimings(svga_t *svga)
{
    t2r_t *t2r = (t2r_t *) svga->priv;

    /* Called from svga_init before the RAMDAC exists. */
    if (!svga->ramdac)
        return;

    if (t2r_native(t2r)) {
        t2r_native_timings(t2r);
        return;
    }

    svga->hoverride = 0;
    svga->fb_only   = 0;
    svga->adv_flags &= ~FLAG_NO_SHIFT3;
    svga->vram_display_mask       = 0x3ffff;
    svga->monitor->mon_overscan_x = 16;
    ibm_rgb528_recalctimings(svga->ramdac, svga);
}

static void
t2r_vblank_start(svga_t *svga)
{
    t2r_t *t2r = (t2r_t *) svga->priv;

    if (t2r->db_pending) {
        /* Never show a picture that is not finished. */
        t2r_sync(t2r);
        t2r->db_pending     = 0;
        svga->memaddr_latch = t2r->global[G_DB_ADR] & 0x01fffff0 & (VRAM_SIZE - 1);
        svga->fullchange    = svga->monitor->mon_changeframecount;
    }

    if (!t2r_native_on(t2r))
        return;

    if (t2r->fields >= (int) (t2r->global[G_INT_VCNT] & 0xff)) {
        t2r->fields = 0;
        t2r->gintp |= GINT_VB;
    } else
        t2r->fields++;
    /* TODO: at the programmed line rather than once a frame. */
    t2r->gintp |= GINT_HB;
    t2r_update_irq(t2r);
}

/* ------------------------------------------------------------------ */
/* I/O and PCI                                                        */
/* ------------------------------------------------------------------ */
static uint8_t
t2r_io_readb(uint16_t addr, void *priv)
{
    return t2r_io_dword_read((t2r_t *) priv, addr & 0xfc) >> ((addr & 3) << 3);
}

static uint16_t
t2r_io_readw(uint16_t addr, void *priv)
{
    if (addr & 1)
        return t2r_io_readb(addr, priv) | (t2r_io_readb(addr + 1, priv) << 8);
    return t2r_io_dword_read((t2r_t *) priv, addr & 0xfc) >> ((addr & 3) << 3);
}

static uint32_t
t2r_io_readl(uint16_t addr, void *priv)
{
    if (addr & 3)
        return t2r_io_readw(addr, priv) | ((uint32_t) t2r_io_readw(addr + 2, priv) << 16);
    return t2r_io_dword_read((t2r_t *) priv, addr & 0xfc);
}

static void
t2r_io_writeb(uint16_t addr, uint8_t val, void *priv)
{
    int shift = (addr & 3) << 3;

    t2r_io_dword_write((t2r_t *) priv, addr & 0xfc, (uint32_t) val << shift, 0xffU << shift);
}

static void
t2r_io_writew(uint16_t addr, uint16_t val, void *priv)
{
    int shift = (addr & 3) << 3;

    if (addr & 1) {
        t2r_io_writeb(addr, val, priv);
        t2r_io_writeb(addr + 1, val >> 8, priv);
    } else
        t2r_io_dword_write((t2r_t *) priv, addr & 0xfc, (uint32_t) val << shift, 0xffffU << shift);
}

static void
t2r_io_writel(uint16_t addr, uint32_t val, void *priv)
{
    if (addr & 3) {
        t2r_io_writew(addr, val, priv);
        t2r_io_writew(addr + 2, val >> 16, priv);
    } else
        t2r_io_dword_write((t2r_t *) priv, addr & 0xfc, val, 0xffffffff);
}

static void
t2r_io_update(t2r_t *t2r)
{
    uint16_t base = (t2r->pci_command & PCI_COMMAND_IO) ? (t2r->bar[5] & 0xff00) : 0;

    if (base == t2r->io_base)
        return;
    if (t2r->io_base)
        io_removehandler(t2r->io_base, 0x0100, t2r_io_readb, t2r_io_readw, t2r_io_readl,
                         t2r_io_writeb, t2r_io_writew, t2r_io_writel, t2r);
    if (base)
        io_sethandler(base, 0x0100, t2r_io_readb, t2r_io_readw, t2r_io_readl,
                      t2r_io_writeb, t2r_io_writew, t2r_io_writel, t2r);
    t2r->io_base = base;
}

static uint8_t
t2r_pci_read(int func, int addr, UNUSED(int len), void *priv)
{
    const t2r_t *t2r = (t2r_t *) priv;

    if (func)
        return 0xff;

    switch (addr) {
        case 0x00:
            return 0x5d;
        case 0x01:
            return 0x10;
        case 0x02:
            return 0x3d;
        case 0x03:
            return 0x49;
        case 0x04:
            return t2r->pci_command;
        case 0x06:
            return 0x80; /* fast back to back */
        case 0x07:
            return 0x02; /* medium DEVSEL */
        case 0x0b:
            return 0x03;
        case 0x10 ... 0x27:
            {
                static const uint8_t flags[6] = { 0x08, 0x08, 0x00, 0x00, 0x00, 0x01 };
                int                  bar      = (addr - 0x10) >> 2;

                return (t2r->bar[bar] | flags[bar]) >> ((addr & 3) << 3);
            }
        case 0x2c:
            return 0x5d;
        case 0x2d:
            return 0x10;
        case 0x2e:
            return 0x04;
        case 0x30 ... 0x33:
            return t2r->rom_bar >> ((addr & 3) << 3);
        case 0x3c:
            return t2r->int_line;
        case 0x3d:
            return PCI_INTA;

        default:
            return 0x00;
    }
}

static void
t2r_pci_write(int func, int addr, UNUSED(int len), uint8_t val, void *priv)
{
    static const uint32_t masks[6] = { 0xff800000, 0xff800000, 0xffc00000, 0xffc00000, 0xffff0000, 0x0000ff00 };
    t2r_t                *t2r      = (t2r_t *) priv;
    int                   shift    = (addr & 3) << 3;

    if (func)
        return;

    switch (addr) {
        case 0x04:
            t2r->pci_command = val & 0x27;
            t2r_io_update(t2r);
            t2r_vga_update(t2r);
            t2r_recalcmapping(t2r);
            break;

        case 0x10 ... 0x27:
            {
                int bar = (addr - 0x10) >> 2;

                t2r->bar[bar] = ((t2r->bar[bar] & ~(0xffU << shift)) | ((uint32_t) val << shift)) & masks[bar];
                /* The BARs shadow into the decode registers. */
                switch (bar) {
                    case 0:
                    case 1:
                        t2r->mw[bar][MW_AD] = t2r->bar[bar];
                        break;
                    case 2:
                        t2r->de[DE_XYW_AD] = (t2r->de[DE_XYW_AD] & 0xfff) | t2r->bar[2];
                        break;
                    case 4:
                        t2r->rbase[0] = t2r->bar[4];
                        t2r->rbase[1] = t2r->bar[4] + 0x2000;
                        t2r->rbase[2] = t2r->bar[4] + 0x4000;
                        t2r->rbase[4] = t2r->bar[4] + 0x8000;
                        break;
                    case 5:
                        t2r_io_update(t2r);
                        break;
                    default:
                        break;
                }
                t2r_recalcmapping(t2r);
                break;
            }

        case 0x30 ... 0x33:
            t2r->rom_bar = ((t2r->rom_bar & ~(0xffU << shift)) | ((uint32_t) val << shift)) & 0xfffe0001;
            t2r->rbase_e = t2r->rom_bar & 0xfffe0000;
            t2r_recalcmapping(t2r);
            break;

        case 0x3c:
            t2r->int_line = val;
            break;

        default:
            break;
    }
}

static void
t2r_reset(void *priv)
{
    t2r_t *t2r = (t2r_t *) priv;

    t2r_sync(t2r);
    t2r->pci_command = 0;
    memset(t2r->bar, 0x00, sizeof(t2r->bar));
    memset(t2r->rbase, 0x00, sizeof(t2r->rbase));
    memset(t2r->global, 0x00, sizeof(t2r->global));
    memset(t2r->mw, 0x00, sizeof(t2r->mw));
    memset(t2r->de, 0x00, sizeof(t2r->de));
    memset(t2r->bios_regs, 0x00, sizeof(t2r->bios_regs));
    memset(t2r->dma, 0x00, sizeof(t2r->dma));
    t2r->rom_bar  = 0;
    t2r->rbase_e  = 0;
    t2r->config1  = 0x00002004;
    t2r->config2  = 0x29030f10;
    t2r->sgram    = 0;
    t2r->sswtch   = 0;
    t2r->ddc_ctrl = 0;
    t2r->vga_ctrl = 0;
    t2r->mwc_fcnt = 0xff;
    t2r->gintp    = 0;
    t2r->gintm    = 0;

    t2r->de[DE_XYW_AD] = 0x00000080;
    t2r->de[DE_SORG]   = 0x80000000;
    t2r->de[DE_DORG]   = 0x80000000;
    t2r->de[DE_DL_ADR] = 0x81fffff0;

    t2r->xfer       = 0;
    t2r->clipped    = 0;
    t2r->dl_used    = 0;
    t2r->busy_until = 0;
    t2r->list_start = 0;
    t2r->work       = 0.0;
    t2r->db_pending = 0;
    t2r->fields     = 0;

    i2c_gpio_set(t2r->i2c, 1, 1);
    t2r_update_irq(t2r);
    t2r_io_update(t2r);
    t2r_recalcmapping(t2r);
    t2r_vga_update(t2r);
}

static void *
t2r_init(const device_t *info)
{
    t2r_t  *t2r  = (t2r_t *) calloc(1, sizeof(t2r_t));
    svga_t *svga = &t2r->svga;

    t2r->timing    = !!device_get_config_int("timing");
    t2r->chipblend = device_get_config_int("chipblend");
    t2r_make_luts();

    rom_init(&t2r->bios_rom, ROM_REVOLUTION3D, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
    mem_mapping_disable(&t2r->bios_rom.mapping);

    video_inform_card(&svga->timing, &timing_t2r_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    svga_init(info, svga, t2r, VRAM_SIZE, t2r_recalctimings, t2r_vga_in, t2r_vga_out, NULL, NULL);

    svga->ramdac    = device_add(&ibm_rgb526_ramdac_device);
    svga->clock_gen = svga->ramdac;
    svga->getclock  = ibm_rgb528_getclock;
    ibm_rgb528_ramdac_set_ref_clock(svga->ramdac, svga, 25175000.0f);
    ibm_rgb528_ramdac_set_port_sel_only(svga->ramdac, svga, 1);
    svga->dac_hwcursor_draw = ibm_rgb528_hwcursor_draw;
    svga->decode_mask       = VRAM_SIZE - 1;
    svga->vblank_start      = t2r_vblank_start;
    t2r_pool_init(t2r, device_get_config_int("threads"));

    mem_mapping_add(&t2r->reg_mapping, 0, 0, t2r_readb, t2r_readw, t2r_readl, t2r_writeb, t2r_writew, t2r_writel,
                    NULL, MEM_MAPPING_EXTERNAL, t2r);
    for (int i = 0; i < 2; i++)
        mem_mapping_add(&t2r->mw_mapping[i], 0, 0, t2r_readb, t2r_readw, t2r_readl, t2r_writeb, t2r_writew, t2r_writel,
                        NULL, MEM_MAPPING_EXTERNAL, t2r);
    mem_mapping_add(&t2r->xyw_mapping, 0, 0, t2r_readb, t2r_readw, t2r_readl, t2r_writeb, t2r_writew, t2r_writel,
                    NULL, MEM_MAPPING_EXTERNAL, t2r);

    t2r->i2c = i2c_gpio_init("ddc_t2r");
    t2r->ddc = ddc_init(i2c_gpio_get_bus(t2r->i2c));

    pci_add_card(PCI_ADD_NORMAL, t2r_pci_read, t2r_pci_write, t2r, &t2r->pci_slot);

    t2r_reset(t2r);

    return t2r;
}

static int
t2r_available(void)
{
    return rom_present(ROM_REVOLUTION3D);
}

static void
t2r_close(void *priv)
{
    t2r_t *t2r = (t2r_t *) priv;

    t2r_pool_close(t2r);
    ddc_close(t2r->ddc);
    i2c_gpio_close(t2r->i2c);
    svga_close(&t2r->svga);
    free(t2r);
}

static void
t2r_speed_changed(void *priv)
{
    t2r_t *t2r = (t2r_t *) priv;

    svga_recalctimings(&t2r->svga);
}

static void
t2r_force_redraw(void *priv)
{
    t2r_t *t2r = (t2r_t *) priv;

    t2r->svga.fullchange = t2r->svga.monitor->mon_changeframecount;
}

// clang-format off
static const device_config_t t2r_config[] = {
    {
        .name           = "timing",
        .description    = "3D speed",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "As fast as possible", .value = 0 },
            { .description = "Real card",           .value = 1 },
            { .description = ""                                  }
        },
        .bios           = { { 0 } }
    },
    {
        /* See t2r_blend_chip(). On, because this is about the real card. */
        .name           = "chipblend",
        .description    = "Authentic rendering (as on the real card)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "threads",
        .description    = "Render threads",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "None", .value = 0 },
            { .description = "1",    .value = 1 },
            { .description = "2",    .value = 2 },
            { .description = "4",    .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t number9_revolution3d_pci_device = {
    .name          = "Number Nine Revolution 3D (Ticket to Ride) (PCI)",
    .internal_name = "revolution3d_pci",
    .flags         = DEVICE_PCI,
    .local         = 0,
    .init          = t2r_init,
    .close         = t2r_close,
    .reset         = t2r_reset,
    .available     = t2r_available,
    .speed_changed = t2r_speed_changed,
    .force_redraw  = t2r_force_redraw,
    .config        = t2r_config
};
