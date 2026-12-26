/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Differential test of the renderers of the IBM RGB528 RAMDAC
 *          against the reference copies in svga_ref/, on random lines and
 *          RAMDAC registers: the pixels of the line and of its neighbours,
 *          and all of svga_t. Like the SVGA core test, it checks that the
 *          behaviour is unchanged, not that the hardware behaves so.
 *
 * Usage:   rgb528_tests [--cases n] [--seed n] [--benchmark]
 */
#include <inttypes.h>
#include <time.h>

#include "../../src/video/ramdac/vid_ramdac_ibm_rgb528.c"
#include "svga_ref/vid_ramdac_ibm_rgb528_ref.h"
#include "vid_svga_core_stubs.h"

#define REF 0
#define CUR 1

#define MAX_VRAM    (8 << 20)
#define SPARE_VRAM  4096 /* as svga_init() allocates */
#define SPARE_PAGES ((MAX_VRAM >> 12) + 64)
#define ROW_PIXELS  4096
#define ROWS        3 /* the line and its neighbours */

typedef struct renderer_t {
    const char *name;
    int         bpp;
    void (*ref)(svga_t *svga);
    void (*cur)(svga_t *svga);
} renderer_t;

#define RENDERER(name, bpp) { #name, bpp, ref_ibm_rgb528_render_##name, ibm_rgb528_render_##name }
static const renderer_t renderers[] = {
    RENDERER(4bpp, 4),
    RENDERER(8bpp, 8),
    RENDERER(15_16bpp, 16),
    RENDERER(24bpp, 24),
    RENDERER(32bpp, 32)
};
#define RENDERERS (sizeof(renderers) / sizeof(renderers[0]))

static svga_t              card[2];
static monitor_t           monitor[2];
static bitmap_t            bitmap[2];
static ibm_rgb528_ramdac_t ramdac;
static uint8_t            *vram;
static uint8_t            *changed;

static uint64_t seed  = 0x86b0c5f6a5eed001ULL;
static int      cases = 20000;
static uint64_t rng;

#define RND(n)    rng_below(&rng, (n))
#define RND8()    ((uint8_t) RND(256))
#define RND32()   ((uint32_t) (rng_next(&rng) >> 32))
#define ONE_IN(n) (RND(n) == 0)

static void *
need(void *p)
{
    if (!p) {
        printf("Out of memory\n");
        exit(1);
    }
    return p;
}

static void
random_state(void)
{
    static const uint8_t ports[8]  = { 0, 1, 1, 1, 3, 3, 3, 2 };
    static const int     widths[8] = { 320, 512, 640, 800, 1024, 1152, 1280, 1600 };
    svga_t              *svga      = &card[REF];
    uint32_t             mask      = (1u << (20 + RND(4))) - 1;

    if (ONE_IN(16))
        mask = 0x2fffff; /* of 3 MB: not a plain wrap */
    svga->vram_display_mask = mask;
    svga->vram_mask         = mask;
    svga->vram_max          = mask + 1;

    /* The registers the renderers read: formats, port width, swaps. */
    for (int i = 0x07; i <= 0x0e; i++)
        ramdac.indexed_data[i] = RND8();
    ramdac.indexed_data[0x70] = (RND8() & 0xfc) | ports[RND(8)];
    ramdac.indexed_data[0x72] = ONE_IN(2) ? 0x00 : RND8();
    svga->ramdac_type         = ONE_IN(2) ? RAMDAC_8BIT : RAMDAC_6BIT;

    svga->displine       = ONE_IN(100) ? -40 : 1;
    svga->y_add          = 0;
    svga->x_add          = ONE_IN(2) ? 8 : RND(65);
    svga->firstline_draw = ONE_IN(2) ? 2000 : (int) RND(1000);
    svga->lastline_draw  = RND(1000);
    svga->lowres         = ONE_IN(3);
    svga->hdisp          = ONE_IN(3) ? widths[RND(8)] : (int) RND(ONE_IN(2) ? 80 : 1921);
    svga->scrollcache    = ONE_IN(2) ? 0 : RND(9);

    /* Sometimes so close to the end that the line wraps, or beyond it. */
    svga->memaddr = RND(mask + 1);
    if (ONE_IN(4))
        svga->memaddr = mask + 1 - 4 * (1 + RND(svga->hdisp + 16));
    if ((mask == 0x2fffff) && ONE_IN(2)) /* where this mask folds */
        svga->memaddr = 0x100000 - 4 * (1 + RND(svga->hdisp + 16));
    svga->memaddr &= ONE_IN(8) ? mask : (mask & ~(uint32_t) (ONE_IN(2) ? 7 : 3));
    if (ONE_IN(32) && (mask < (MAX_VRAM / 2)))
        svga->memaddr += mask + 1;

    svga->fullchange = ONE_IN(4) ? 0 : 2;
    memset(changed, 0, (MAX_VRAM >> 12) + SPARE_PAGES);
    if (!svga->fullchange && ONE_IN(2))
        changed[(svga->memaddr >> 12) + RND(5)] = 1;

    memcpy(&card[CUR], &card[REF], sizeof(svga_t));
    card[CUR].monitor = &monitor[CUR];
}

static int
run_renderer(const renderer_t *r, int index)
{
    int drawn = 0;

    for (int n = 0; n < cases; n++) {
        static svga_t before;
        size_t        bad = 0;

        /* The random numbers of a case depend on its number only. */
        rng = (seed + ((uint64_t) n * RENDERERS + index + 1) * 0x9e3779b97f4a7c15ULL) | 1;
        random_state();
        memcpy(&before, &card[REF], sizeof(svga_t));
        for (int c = 0; c < 2; c++) {
            for (int i = 0; i < ROWS * ROW_PIXELS; i++)
                bitmap[c].dat[i] = 0x5a000000 | i;
        }

        r->ref(&card[REF]);
        r->cur(&card[CUR]);

        drawn += card[REF].lastline_draw == card[REF].displine;
        card[CUR].monitor = card[REF].monitor;
        while ((bad < ROWS * ROW_PIXELS) && (bitmap[REF].dat[bad] == bitmap[CUR].dat[bad]))
            bad++;
        if ((bad < ROWS * ROW_PIXELS) || memcmp(&card[REF], &card[CUR], sizeof(svga_t))) {
            printf("FAIL %s, case %d, seed 0x%" PRIx64 "\n", r->name, n, seed);
            printf("  hdisp %d+%d, lowres %d, memaddr %08x, mask %08x, 8-bit DAC %d\n  registers 07-0e:", before.hdisp, before.scrollcache,
                   before.lowres, before.memaddr, before.vram_display_mask, before.ramdac_type == RAMDAC_8BIT);
            for (int i = 0x07; i <= 0x0e; i++)
                printf(" %02x", ramdac.indexed_data[i]);
            printf(", 70: %02x, 72: %02x\n", ramdac.indexed_data[0x70], ramdac.indexed_data[0x72]);
            if (bad < ROWS * ROW_PIXELS)
                printf("  row %d, pixel %d: %08x, should be %08x\n", (int) (bad / ROW_PIXELS) - 1,
                       (int) (bad % ROW_PIXELS) - before.x_add, bitmap[CUR].dat[bad], bitmap[REF].dat[bad]);
            else
                printf("  svga_t differs; memaddr %08x, should be %08x\n", card[CUR].memaddr, card[REF].memaddr);
            return 1;
        }
    }

    if (drawn < cases / 2) {
        printf("FAIL %s: only %d of %d lines were drawn\n", r->name, drawn, cases);
        return 1;
    }
    printf("ok   %-10s %d lines, %d drawn\n", r->name, cases, drawn);
    return 0;
}

/* Every pixel of a 24bpp line keeps its own colour: without the reference,
   as clearing the spare byte of one pixel once cost the next one its blue. */
static int
run_24bpp_colors(void)
{
    svga_t *svga = &card[CUR];

    memset(ramdac.indexed_data, 0, sizeof(ramdac.indexed_data));
    ramdac.indexed_data[0x70] = 0x01;
    svga->monitor             = &monitor[CUR];
    svga->ramdac_type         = RAMDAC_8BIT;
    svga->displine            = 1;
    svga->x_add               = 0;
    svga->lowres              = 0;
    svga->hdisp               = 640;
    svga->scrollcache         = 0;
    svga->memaddr             = 0;
    svga->vram_display_mask   = MAX_VRAM - 1;
    svga->fullchange          = 2;
    ibm_rgb528_render_24bpp(svga);

    for (int x = 0; x < 640; x++) {
        const uint8_t *src  = &vram[x * 3];
        const uint32_t want = (ramdac.palettes[0][src[2]] << 16) | (ramdac.palettes[1][src[1]] << 8) | ramdac.palettes[2][src[0]];

        if (bitmap[CUR].line[1][x] != want) {
            printf("FAIL 24bpp colours, pixel %d: %08x, should be %08x\n", x, bitmap[CUR].line[1][x], want);
            return 1;
        }
    }
    printf("ok   24bpp colours\n");
    return 0;
}

static double
now(void)
{
    struct timespec ts;

    timespec_get(&ts, TIME_UTC);
    return (double) ts.tv_sec + (double) ts.tv_nsec * 1e-9;
}

static void
run_benchmark(void)
{
    svga_t *svga = &card[CUR];

    memset(ramdac.indexed_data, 0, sizeof(ramdac.indexed_data));
    ramdac.indexed_data[0x70] = 0x01;
    svga->monitor             = &monitor[CUR];
    svga->ramdac_type         = RAMDAC_6BIT;
    svga->x_add               = 0;
    svga->displine            = 1;
    svga->lowres              = 0;
    svga->hdisp               = 1024;
    svga->scrollcache         = 0;
    svga->vram_display_mask   = MAX_VRAM - 1;
    svga->fullchange          = 2;

    printf("1024x768, every line redrawn (ms per frame)\n%-10s %-8s %9s %9s %8s\n", "renderer", "colours", "reference", "current", "speedup");
    for (size_t i = 0; i < RENDERERS; i++) {
        for (int direct = 0; direct < ((renderers[i].bpp == 4) ? 1 : 2); direct++) {
            double best[2] = { 1e9, 1e9 };

            ramdac.indexed_data[0x0b] = direct;
            ramdac.indexed_data[0x0c] = direct ? 0xc2 : 0x02;
            ramdac.indexed_data[0x0d] = direct;
            ramdac.indexed_data[0x0e] = direct ? 0x03 : 0x00;
            for (int run = 0; run < 10; run++) {
                const double start = now();
                double       spent;
                int          count = 0;

                do {
                    for (int y = 0; y < 768; y++) {
                        svga->memaddr = y * 128 * renderers[i].bpp;
                        ((run & 1) ? renderers[i].cur : renderers[i].ref)(svga);
                    }
                    count++;
                    spent = now() - start;
                } while (spent < 0.02);
                if ((spent / count) < best[run & 1])
                    best[run & 1] = spent / count;
            }
            printf("%-10s %-8s %9.3f %9.3f %7.2fx\n", renderers[i].name, direct ? "direct" : "palette", best[0] * 1e3, best[1] * 1e3, best[0] / best[1]);
        }
    }
}

int
main(int argc, char **argv)
{
    int benchmark = 0;
    int failed    = 0;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--cases") && (i + 1 < argc))
            cases = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--seed") && (i + 1 < argc))
            seed = strtoull(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--benchmark"))
            benchmark = 1;
        else {
            printf("Usage: %s [--cases n] [--seed n] [--benchmark]\n", argv[0]);
            return 2;
        }
    }
    if (cases < 1) {
        printf("--cases must be at least 1\n");
        return 2;
    }

    stubs_init(0x5eed);
    rng     = seed | 1;
    vram    = need(malloc(MAX_VRAM + SPARE_VRAM));
    changed = need(calloc((MAX_VRAM >> 12) + SPARE_PAGES, 1));
    for (int i = 0; i < MAX_VRAM + SPARE_VRAM; i++)
        vram[i] = RND8();
    for (int i = 0; i < 3 * 256; i++)
        ramdac.palettes[i >> 8][i & 0xff] = RND8();
    for (int c = 0; c < 2; c++) {
        bitmap[c].dat = need(malloc(ROWS * ROW_PIXELS * sizeof(uint32_t)));
        for (int i = 0; i < ROWS; i++)
            bitmap[c].line[i] = bitmap[c].dat + i * ROW_PIXELS;
        monitor[c].target_buffer = &bitmap[c];
        card[c].monitor          = &monitor[c];
        card[c].vram             = vram;
        card[c].changedvram      = changed;
        card[c].ramdac           = &ramdac;
    }

    if (benchmark) {
        run_benchmark();
        return 0;
    }

    for (size_t i = 0; i < RENDERERS; i++)
        failed += run_renderer(&renderers[i], (int) i);
    failed += run_24bpp_colors();

    printf("%s\n", failed ? "FAILED" : "All RGB528 renderer checks passed.");
    return failed != 0;
}
