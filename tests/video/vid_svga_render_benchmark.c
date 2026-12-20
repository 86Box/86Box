/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Benchmark of the shared SVGA core: time to draw a frame with
 *          each renderer, and rate of the memory accesses that take the
 *          slow (planar, latched or raster-op) path.
 *
 *          Each row times the reference copy in svga_ref/ and the current
 *          code in the same process, in turns, and reports the best of
 *          several runs of each. It measures performance and is not a
 *          correctness test.
 *
 * Usage:   svga_render_benchmark [--render | --memory] [--ms n]
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>
#include <86box/86box.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/mem.h>
#include <86box/timer.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/vid_svga_render.h>

#include "svga_ref/svga_ref.h"
#include "vid_svga_core_stubs.h"

#define VRAM_SIZE  (8 << 20)
#define ROW_PIXELS 2048
#define ROWS       2048
#define RUNS       5

static svga_t    card;
static monitor_t monitor;
static bitmap_t  bitmap;
static double    run_seconds = 0.02;

static double
now(void)
{
    struct timespec ts;

    timespec_get(&ts, TIME_UTC);
    return (double) ts.tv_sec + (double) ts.tv_nsec * 1e-9;
}

/* ------------------------------------------------------------------------
   Renderers
   ------------------------------------------------------------------------ */

typedef void (*render_t)(svga_t *svga);

typedef struct render_case_t {
    const char *name;
    render_t    ref;
    render_t    cur;
    int         bytes_x2; /* of display memory per pixel of hdisp, doubled */
    int         half;     /* hdisp counts pixels before doubling */
    int         special;  /* the card converts 15/16bpp, or maps 24/32bpp through the palette */
} render_case_t;

#define CASE(name, bytes_x2, half)         { #name, ref_svga_render_##name, svga_render_##name, bytes_x2, half, 0 }
#define CASE_SPECIAL(name, bytes_x2, half) { #name "*", ref_svga_render_##name, svga_render_##name, bytes_x2, half, 1 }

/* Like that of the cards with a gamma table. */
static uint32_t
card_conv_16to32(svga_t *svga, uint16_t color, uint8_t bpp)
{
    const uint32_t val = (bpp == 15) ? video_15to32[color] : video_16to32[color];

    return (svga->pallook[getcolr(val)] & 0xff0000) | (svga->pallook[getcolg(val)] & 0x00ff00) | (svga->pallook[getcolb(val)] & 0x0000ff);
}

static const render_case_t render_cases[] = {
    CASE(4bpp_highres, 1, 0),
    CASE(8bpp_highres, 2, 0),
    CASE(15bpp_highres, 4, 0),
    CASE(16bpp_highres, 4, 0),
    CASE(24bpp_highres, 6, 0),
    CASE(32bpp_highres, 8, 0),
    CASE(8bpp_lowres, 1, 0),
    CASE(15bpp_lowres, 4, 1),
    CASE(16bpp_lowres, 4, 1),
    CASE(24bpp_lowres, 6, 1),
    CASE(32bpp_lowres, 8, 1),
    CASE_SPECIAL(16bpp_highres, 4, 0),
    CASE_SPECIAL(24bpp_highres, 6, 0),
    CASE_SPECIAL(32bpp_highres, 8, 0)
};

static void
set_render_state(int old_addr, int hdisp, int special)
{
    card.hdisp             = hdisp;
    card.vram_display_mask = VRAM_SIZE - 1;
    card.vram_mask         = VRAM_SIZE - 1;
    card.vram_max          = VRAM_SIZE;
    card.fullchange        = 1; /* every line is redrawn */
    card.force_old_addr    = (old_addr == 1);
    card.packed_chain4     = (old_addr != 2);
    card.crtc[0x14]        = 0x40;
    card.crtc[0x17]        = (old_addr == 2) ? 0xa3 : 0xe3;
    card.seqregs[1]        = 0x01;
    card.gdcreg[5]         = 0x40;
    card.attrregs[0x10]    = 0x41;
    card.plane_mask        = 0x0f;
    card.dac_mask          = 0xff;
    card.conv_16to32       = special ? card_conv_16to32 : svga_conv_16to32;
    card.lut_map           = special;
    card.map8              = card.pallook;
    svga_recalc_remap_func(&card);
}

static double
time_frames(render_t render, int height, int repeat, uint32_t pitch)
{
    const double start  = now();
    double       spent;
    int          count = 0;

    do {
        card.firstline_draw = 2000;
        for (int y = 0; y < height; y++) {
            card.displine = y;
            card.scanline = y % repeat;
            card.memaddr  = (y / repeat) * pitch;
            render(&card);
        }
        count++;
        spent = now() - start;
    } while (spent < run_seconds);

    return spent / count;
}

static void
bench_frame(const render_case_t *rc, int width, int height, int repeat, int old_addr, const char *label)
{
    const int      hdisp = rc->half ? (width / 2) : width;
    const uint32_t pitch = (uint32_t) hdisp * rc->bytes_x2 / 2;
    static const char *const addresses[3] = { "direct", "old", "remap" };
    double         best[2] = { 1e9, 1e9 };

    set_render_state(old_addr, hdisp, rc->special);
    for (int run = 0; run < RUNS; run++) {
        for (int c = 0; c < 2; c++) {
            const double t = time_frames(c ? rc->cur : rc->ref, height, repeat, pitch);

            if (t < best[c])
                best[c] = t;
        }
    }
    printf("%-16s %-22s %-9s %9.3f %9.3f %7.2fx\n", rc->name, label, addresses[old_addr], best[0] * 1e3, best[1] * 1e3, best[0] / best[1]);
}

static void
bench_renderers(void)
{
    static const int sizes[3][2] = { { 640, 480 }, { 1024, 768 }, { 1600, 1200 } };

    /* "old" is force_old_addr, as the S3 cards set it, and "remap" is mode 13h
       on a card without packed_chain4, such as a plain VGA; "*" is with the
       card's own 15/16bpp conversion or the 24/32bpp look-up table. */
    printf("Frames, every line redrawn (ms per frame)\n");
    printf("%-16s %-22s %-9s %9s %9s %8s\n", "renderer", "output", "address", "reference", "current", "speedup");
    for (size_t i = 0; i < sizeof(render_cases) / sizeof(render_cases[0]); i++) {
        const render_case_t *rc = &render_cases[i];

        for (int s = 0; s < 3; s++) {
            char label[32];

            snprintf(label, sizeof(label), "%dx%d", sizes[s][0], sizes[s][1]);
            for (int old_addr = 0; old_addr < 2; old_addr++)
                bench_frame(rc, sizes[s][0], sizes[s][1], 1, old_addr, label);
        }
        /* Mode 13h and Mode X, such as Duke Nukem 3D's VGA mode: 320x200,
           each pixel and each line drawn twice. */
        if (!strcmp(rc->name, "8bpp_lowres")) {
            for (int old_addr = 0; old_addr < 3; old_addr++)
                bench_frame(rc, 640, 400, 2, old_addr, "320x200 doubled");
        }
    }
    printf("\n");
}

/* ------------------------------------------------------------------------
   Memory access
   ------------------------------------------------------------------------ */

typedef struct mem_funcs_t {
    void (*writeb)(uint32_t addr, uint8_t val, void *priv);
    void (*writew)(uint32_t addr, uint16_t val, void *priv);
    void (*writel)(uint32_t addr, uint32_t val, void *priv);
    uint8_t (*readb)(uint32_t addr, void *priv);
    uint16_t (*readw)(uint32_t addr, void *priv);
    uint32_t (*readl)(uint32_t addr, void *priv);
} mem_funcs_t;

static const mem_funcs_t mem_funcs[2] = {
    { ref_svga_write, ref_svga_writew, ref_svga_writel, ref_svga_read, ref_svga_readw, ref_svga_readl },
    { svga_write,     svga_writew,     svga_writel,     svga_read,     svga_readw,     svga_readl     }
};

typedef struct layout_t {
    const char *name;
    int         chain4;
    uint32_t    adv_flags;
    uint8_t     planes;
} layout_t;

static const layout_t layouts[] = {
    { "planar",          0, 0,                                              0x0f },
    { "Mode X, 1 plane", 0, 0,                                              0x04 },
    { "chain-4",         1, 0,                                              0x0f },
    { "8 planes",        0, FLAG_ADDR_BY8 | FLAG_EXT_WRITE | FLAG_LATCH8, 0xff }
};

typedef struct mem_mode_t {
    const char *name;
    int         read;
    uint8_t     mode;
    uint8_t     gdc1;
    uint8_t     gdc3;
    uint8_t     gdc8;
} mem_mode_t;

static const mem_mode_t mem_modes[] = {
    { "write 0",            0, 0, 0x00, 0x00, 0xff },
    { "write 0 bit mask",   0, 0, 0x00, 0x00, 0x3c },
    { "write 0 set/reset",  0, 0, 0x0f, 0x00, 0x3c },
    { "write 0 AND",        0, 0, 0x00, 0x08, 0xff },
    { "write 0 OR",         0, 0, 0x00, 0x10, 0xff },
    { "write 0 XOR",        0, 0, 0x00, 0x18, 0xff },
    { "write 1",            0, 1, 0x00, 0x00, 0xff },
    { "write 2",            0, 2, 0x00, 0x00, 0x3c },
    { "write 3",            0, 3, 0x00, 0x00, 0xff },
    { "read 0",             1, 0, 0x00, 0x00, 0xff },
    { "read 1",             1, 1, 0x00, 0x00, 0xff }
};

static volatile uint32_t sink;

static double
time_accesses(const mem_funcs_t *f, int read, int size)
{
    const double start = now();
    double       spent;
    uint64_t     count = 0;
    uint32_t     sum   = 0;

    do {
        for (uint32_t addr = 0xa0000; addr < 0xb0000; addr += size) {
            const uint32_t val = addr * 0x01010101u;

            if (read)
                sum += (size == 1) ? f->readb(addr, &card) : (size == 2) ? f->readw(addr, &card) : f->readl(addr, &card);
            else if (size == 1)
                f->writeb(addr, val, &card);
            else if (size == 2)
                f->writew(addr, val, &card);
            else
                f->writel(addr, val, &card);
        }
        count += 0x10000 / size;
        spent = now() - start;
    } while (spent < run_seconds);

    sink = sum;
    return count / spent;
}

static void
bench_memory(void)
{
    static const video_timings_t timing = { .type = VIDEO_PCI };

    card.timing.desc       = &timing;
    card.timing.generation = video_timing_generation;
    card.fast              = 0;
    card.decode_mask       = VRAM_SIZE - 1;
    card.vram_max          = VRAM_SIZE;
    card.vram_mask         = VRAM_SIZE - 1;
    card.miscout           = 0x23;
    card.gdcreg[0]         = 0x05;
    card.gdcreg[6]         = 0x05;
    card.colourcompare     = 0x06;
    card.colournocare      = 0x0f;
    card.latch.q           = 0x123456789abcdef0ULL;
    card.force_old_addr    = 0;
    card.packed_chain4     = 0;

    printf("Slow-path memory access (million accesses per second)\n");
    printf("%-16s %-18s %4s %9s %9s %8s\n", "layout", "mode", "bits", "reference", "current", "speedup");
    for (size_t l = 0; l < sizeof(layouts) / sizeof(layouts[0]); l++) {
        card.chain4     = layouts[l].chain4;
        card.adv_flags  = layouts[l].adv_flags;
        card.writemask  = layouts[l].planes;
        card.seqregs[2] = layouts[l].planes;
        for (size_t m = 0; m < sizeof(mem_modes) / sizeof(mem_modes[0]); m++) {
            const mem_mode_t *mm = &mem_modes[m];

            card.writemode = mm->read ? 0 : mm->mode;
            card.readmode  = mm->read ? mm->mode : 0;
            card.gdcreg[1] = mm->gdc1;
            card.gdcreg[3] = mm->gdc3;
            card.gdcreg[8] = mm->gdc8;
            for (int size = 1; size <= 4; size <<= 1) {
                double best[2] = { 0.0, 0.0 };

                for (int run = 0; run < RUNS; run++) {
                    for (int c = 0; c < 2; c++) {
                        const double rate = time_accesses(&mem_funcs[c], mm->read, size);

                        if (rate > best[c])
                            best[c] = rate;
                    }
                }
                printf("%-16s %-18s %4d %9.1f %9.1f %7.2fx\n", layouts[l].name, mm->name, size * 8, best[0] * 1e-6, best[1] * 1e-6, best[1] / best[0]);
            }
        }
    }
}

/* ------------------------------------------------------------------------ */

int
main(int argc, char **argv)
{
    int      do_render = 1;
    int      do_memory = 1;
    uint64_t rng       = 0x86b0c5;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--render"))
            do_memory = 0;
        else if (!strcmp(argv[i], "--memory"))
            do_render = 0;
        else if (!strcmp(argv[i], "--ms") && (i + 1 < argc))
            run_seconds = atof(argv[++i]) * 1e-3;
        else {
            printf("Usage: %s [--render | --memory] [--ms per run]\n", argv[0]);
            return 2;
        }
    }

    stubs_init(0x5eed);
    card.vram        = calloc(VRAM_SIZE + 4096, 1);
    card.changedvram = calloc((VRAM_SIZE >> 12) + 64, 1);
    bitmap.dat       = calloc((size_t) ROWS * ROW_PIXELS, sizeof(uint32_t));
    if (!card.vram || !card.changedvram || !bitmap.dat) {
        printf("Out of memory\n");
        return 1;
    }
    for (int i = 0; i < ROWS; i++)
        bitmap.line[i] = bitmap.dat + (size_t) i * ROW_PIXELS;
    for (int i = 0; i < VRAM_SIZE; i++)
        card.vram[i] = (uint8_t) (rng_next(&rng) >> 32);
    for (int i = 0; i < 512; i++)
        card.pallook[i] = (uint32_t) rng_next(&rng);
    for (int i = 0; i < 16; i++)
        card.egapal[i] = i;

    monitor.target_buffer        = &bitmap;
    monitor.mon_changeframecount = 2;
    card.monitor                 = &monitor;
    card.x_add                   = 8;

    if (do_render)
        bench_renderers();
    if (do_memory)
        bench_memory();
    return 0;
}
