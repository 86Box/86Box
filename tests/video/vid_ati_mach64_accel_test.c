/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests of the Mach64 draw engine, the overlay and the 3D Rage
 *          II+'s engine timing.
 *
 *          The engine is included as C, for its private functions. The
 *          FIFO thread runs on the test's own thread, and a 1 GHz CPU
 *          clock makes a time stamp tick a nanosecond.
 *
 * Authors: Avastrap2, <https://github.com/Avastrap2>
 *
 *          Copyright 2026 Avastrap2.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/video/vid_ati_mach64_accel.c"

#define VRAM_SIZE (4 << 20)

#define CHECK(cond, ...)                                    \
    do {                                                    \
        if (!(cond)) {                                      \
            fprintf(stderr, "%s:%d: ", __FILE__, __LINE__); \
            fprintf(stderr, __VA_ARGS__);                   \
            fputc('\n', stderr);                            \
            failures++;                                     \
        }                                                   \
    } while (0)

/* As in vid_ati_mach64.c. */
int mach64_width[8] = { WIDTH_1BIT, WIDTH_4BIT, 0, 1, 1, 2, 2, 0 };

CPU_DEFINE_TEST_STUB();
int         cpu_pci_speed = 33333333;
int         cpu_use_dynarec;

static int       failures;
static mach64_t *fifo_owner;
static int       fifo_waits;

void
thread_set_event(event_t *event)
{
    (void) event;
}

void
thread_reset_event(event_t *event)
{
    (void) event;
}

/* The FIFO thread's loop runs once: its second wait ends it. */
int
thread_wait_event(event_t *event, int timeout)
{
    (void) event;
    (void) timeout;

    if (fifo_owner && (++fifo_waits > 1))
        fifo_owner->thread_run = 0;
    return 0;
}

int
thread_wait_mutex(mutex_t *mutex)
{
    (void) mutex;
    return 1;
}

int
thread_release_mutex(mutex_t *mutex)
{
    (void) mutex;
    return 1;
}

uint64_t
plat_timer_read(void)
{
    return 0;
}

void
pclog(const char *format, ...)
{
    (void) format;
}

/* No 3D engine: every register belongs to the draw engine. */
int
mach64_3d_write(mach64_t *mach64, uint32_t addr, uint32_t val, uint32_t type)
{
    (void) mach64;
    (void) addr;
    (void) val;
    (void) type;
    return 0;
}

/* This suite isolates the legacy 2D/FIFO path. Bus-master transfers and
   Pro setup are covered by the bus-master and 3D suites. */
int
mach64_3d_setup_write(mach64_t *mach64, int reg, uint32_t val)
{
    (void) mach64;
    (void) reg;
    (void) val;
    return 0;
}

int
mach64_ragepro_gui_write(mach64_t *mach64, uint32_t addr, uint32_t val, uint32_t type)
{
    (void) mach64;
    (void) addr;
    (void) val;
    (void) type;
    return 0;
}

static mach64_t *
card_create(void)
{
    mach64_t *mach64 = calloc(1, sizeof(mach64_t));

    if (mach64) {
        mach64->svga.vram        = calloc(1, VRAM_SIZE);
        mach64->svga.changedvram = calloc(VRAM_SIZE >> 12, 1);
        mach64->svga.monitor     = calloc(1, sizeof(monitor_t));
    }
    if (!mach64 || !mach64->svga.vram || !mach64->svga.changedvram || !mach64->svga.monitor) {
        fprintf(stderr, "Out of memory\n");
        exit(1);
    }
    mach64->svga.priv = mach64;
    mach64->vram_size = VRAM_SIZE >> 20;
    mach64->vram_mask = VRAM_SIZE - 1;
    mach64->type      = MACH64_GTB;
    return mach64;
}

static void
card_close(mach64_t *mach64)
{
    free(mach64->svga.monitor);
    free(mach64->svga.changedvram);
    free(mach64->svga.vram);
    free(mach64);
}

static void
write_reg(mach64_t *mach64, uint32_t addr, uint32_t val)
{
    mach64_queue(mach64, addr, val, FIFO_WRITE_DWORD);
}

/* Runs what is queued, as the FIFO thread does. */
static void
fifo_run(mach64_t *mach64)
{
    fifo_owner         = mach64;
    fifo_waits         = 0;
    mach64->thread_run = 1;
    mach64_fifo_thread(mach64);
    fifo_owner = NULL;
}

static uint32_t
vram_read(const mach64_t *mach64, int bpp, uint32_t addr)
{
    uint32_t val = 0;

    for (int i = 0; i < (bpp >> 3); i++)
        val |= (uint32_t) mach64->svga.vram[(addr + i) & mach64->vram_mask] << (i << 3);
    return val;
}

static void
vram_write(mach64_t *mach64, int bpp, uint32_t addr, uint32_t val)
{
    for (int i = 0; i < (bpp >> 3); i++)
        mach64->svga.vram[(addr + i) & mach64->vram_mask] = val >> (i << 3);
}

/*
 * Color compare: a write is inhibited where the compare is true. Each case
 * is a transparent blit as the Rage II+ DirectDraw driver writes it, from a
 * 128-pixel pitch to the screen: 128x128 pixels to (100, 100) at 640x480,
 * and at 16 bpp 64x64 pixels to (728, 8) at 800x600. The blit has two
 * regions, the left and right halves or the center and the rest.
 */
typedef struct key_case_t {
    const char *name;
    int         bpp;
    int         halves;
    uint32_t    cmp_cntl; /* CLR_CMP_CNTL */
    uint32_t    cmp_msk;  /* CLR_CMP_MSK */
    uint32_t    cmp_clr;  /* CLR_CMP_CLR */
    uint32_t    src[2];   /* in each region */
    uint32_t    dst[2];
    uint32_t    result[2]; /* the destination afterwards */
} key_case_t;

static const key_case_t key_cases[] = {
    { "source equal",                  32, 0, 0x01000005, 0xffffffff, 0x00ff00ff, { 0x0000ff00, 0x00ff00ff }, { 0x000000ff, 0x000000ff }, { 0x0000ff00, 0x000000ff } },
    { "source equal, 8 bpp",           8,  0, 0x01000005, 0xffffffff, 0x05,       { 0x02, 0x05 },             { 0x04, 0x04 },             { 0x02, 0x04 }             },
    { "destination not equal, 8 bpp",  8,  0, 0x00000004, 0xffffffff, 0x00,       { 0x01, 0x01 },             { 0x00, 0x04 },             { 0x01, 0x04 }             },
    { "source equal, 16 bpp",          16, 0, 0x01000005, 0xffffffff, 0x7c1f,     { 0x03e0, 0x7c1f },         { 0x001f, 0x001f },         { 0x03e0, 0x001f }         },
    { "destination not equal, 16 bpp", 16, 0, 0x00000004, 0xffffffff, 0x03e0,     { 0x7c00, 0x7c00 },         { 0x03e0, 0x001f },         { 0x7c00, 0x001f }         },
    { "source not equal, masked",      32, 1, 0x01000004, 0x00ffffff, 0x000000ff, { 0xa50000ff, 0x00ff0000 }, { 0x000000ff, 0x000000ff }, { 0xa50000ff, 0x000000ff } },
    { "false",                         32, 1, 0x00000000, 0xffffffff, 0x000000ff, { 0x0000ff00, 0x0000ff00 }, { 0x000000ff, 0x00ff0000 }, { 0x0000ff00, 0x0000ff00 } },
    { "true",                          32, 1, 0x00000001, 0xffffffff, 0x000000ff, { 0x0000ff00, 0x0000ff00 }, { 0x000000ff, 0x00ff0000 }, { 0x000000ff, 0x00ff0000 } },
    { "destination equal",             32, 1, 0x00000005, 0xffffffff, 0x000000ff, { 0x0000ff00, 0x0000ff00 }, { 0x000000ff, 0x00ff0000 }, { 0x000000ff, 0x0000ff00 } },
    { "destination not equal, masked", 32, 1, 0x00000004, 0x00ffffff, 0x000000ff, { 0x0000ff00, 0x0000ff00 }, { 0xa50000ff, 0x00ff0000 }, { 0x0000ff00, 0x00ff0000 } }
};

typedef struct key_blit_t {
    int      size;
    int      screen_w;
    int      screen_h;
    int      x;
    int      y;
    uint32_t src; /* bytes */
} key_blit_t;

static const key_blit_t key_blit_640 = { 128, 640, 480, 100, 100, 0x12f200 };
static const key_blit_t key_blit_800 = { 64, 800, 600, 728, 8, 0x0ec540 };

static int
key_region(const key_case_t *c, int size, int x, int y)
{
    if (c->halves)
        return x >= (size / 2);
    return (x < (size / 4)) || (x >= (size * 3 / 4)) || (y < (size / 4)) || (y >= (size * 3 / 4));
}

static void
key_blit(mach64_t *mach64, const key_case_t *c, const key_blit_t *b)
{
    uint32_t pix_width = (c->bpp == 8) ? 0x00020202 : ((c->bpp == 16) ? 0x30030303 : 0x60060606);

    write_reg(mach64, 0x130, (c->bpp == 16) ? 0 : 3);           /* DST_CNTL */
    write_reg(mach64, 0x2c8, 0xffffffff);                       /* DP_WRITE_MASK */
    write_reg(mach64, 0x2d0, pix_width);                        /* DP_PIX_WIDTH */
    write_reg(mach64, 0x2a8, (b->screen_w - 1) << 16);          /* SC_LEFT_RIGHT */
    write_reg(mach64, 0x2b4, (b->screen_h - 1) << 16);          /* SC_TOP_BOTTOM */
    write_reg(mach64, 0x180, ((128 / 8) << 22) | (b->src / 8)); /* SRC_OFF_PITCH */
    write_reg(mach64, 0x100, (b->screen_w / 8) << 22);          /* DST_OFF_PITCH */
    write_reg(mach64, 0x198, (b->size << 16) | b->size);        /* SRC_HEIGHT1_WIDTH1 */
    write_reg(mach64, 0x2d8, 0x00000300);                       /* DP_SRC: the blit source */
    write_reg(mach64, 0x2d4, 0x00070003);                       /* DP_MIX: S, else D */
    write_reg(mach64, 0x308, c->cmp_cntl);
    write_reg(mach64, 0x304, c->cmp_msk);
    write_reg(mach64, 0x300, c->cmp_clr);
    if (c->bpp == 16)
        write_reg(mach64, 0x330, 0x00000003);            /* GUI_TRAJ_CNTL */
    write_reg(mach64, 0x18c, 0x00000000);                /* SRC_Y_X */
    write_reg(mach64, 0x10c, (b->x << 16) | b->y);       /* DST_Y_X */
    write_reg(mach64, 0x118, (b->size << 16) | b->size); /* DST_HEIGHT_WIDTH */
    fifo_run(mach64);
}

static void
key_tests(void)
{
    for (size_t i = 0; i < (sizeof(key_cases) / sizeof(key_cases[0])); i++) {
        const key_case_t *c      = &key_cases[i];
        const key_blit_t *b      = (c->bpp == 16) ? &key_blit_800 : &key_blit_640;
        mach64_t         *mach64 = card_create();
        int               bytes  = c->bpp >> 3;
        int               wrong  = 0;

        for (int y = 0; y < b->size; y++) {
            for (int x = 0; x < b->size; x++) {
                int r = key_region(c, b->size, x, y);

                vram_write(mach64, c->bpp, b->src + ((y * 128) + x) * bytes, c->src[r]);
                vram_write(mach64, c->bpp, (((b->y + y) * b->screen_w) + b->x + x) * bytes, c->dst[r]);
            }
        }

        key_blit(mach64, c, b);

        for (int y = 0; y < b->size; y++) {
            for (int x = 0; x < b->size; x++) {
                int      r   = key_region(c, b->size, x, y);
                uint32_t src = vram_read(mach64, c->bpp, b->src + ((y * 128) + x) * bytes);
                uint32_t dst = vram_read(mach64, c->bpp, (((b->y + y) * b->screen_w) + b->x + x) * bytes);

                if (((src != c->src[r]) || (dst != c->result[r])) && !wrong++)
                    fprintf(stderr, "Color compare, %s: at %d,%d source %08x, destination %08x, not %08x\n",
                            c->name, x, y, src, dst, c->result[r]);
            }
        }
        CHECK(!wrong, "color compare, %s: %d pixels wrong", c->name, wrong);
        CHECK(!mach64->accel.busy && (mach64->fifo_read_idx == mach64->fifo_write_idx),
              "color compare, %s: the engine did not finish", c->name);
        card_close(mach64);
    }
}

/*
 * DP_SET_GUI_ENGINE (2FCh) sets the engine up in one write; it also turns
 * the color compare off. The Rage II+ Windows 95 driver writes it before
 * each solid fill and then only the color and the rectangle, so the
 * scissors it opens (SC_LEFT_RIGHT 1FFF0000h, "OPEN completely" in
 * RRG-G03300 5-54) must not clip the fill. An SC_RIGHT of 3FFFh, -1 in the
 * IIC's 14 bits and the II+'s 13, written afterwards still clips all of it;
 * so does 1FFFh on the II+, whose DP_SET_GUI_ENGINE opens them to 0FFFh
 * instead. Returns the pixels the 4x2 fill drew.
 */
static int
gui_engine_fill(uint32_t sc_left_right, int rage2c)
{
    mach64_t *mach64 = card_create();
    int       drawn  = 0;

    mach64->rage2c = rage2c;
    write_reg(mach64, 0x2fc, 0x0010a070); /* 32 bpp, 1024 pixels a line, a color fill */
    if (sc_left_right)
        write_reg(mach64, 0x2a8, sc_left_right);
    write_reg(mach64, 0x2c4, 0x00c0c0c0); /* DP_FRGD_CLR */
    write_reg(mach64, 0x10c, (16 << 16) | 8);
    write_reg(mach64, 0x118, (4 << 16) | 2);
    fifo_run(mach64);

    for (int y = 0; y < 2; y++) {
        for (int x = 0; x < 4; x++) {
            if (vram_read(mach64, 32, (((8 + y) * 1024) + 16 + x) * 4) == 0x00c0c0c0)
                drawn++;
        }
    }
    card_close(mach64);
    return drawn;
}

static void
gui_engine_tests(void)
{
    mach64_t *mach64 = card_create();
    int       drawn;

    /* The source-equal transparent blit of ATI's TBLIT sample. */
    mach64->clr_cmp_cntl = 0x01000005;
    mach64->clr_cmp_clr  = 0x00007c1f;
    mach64->clr_cmp_mask = 0xffffffff;
    write_reg(mach64, 0x2fc, 0x00000000);
    fifo_run(mach64);
    CHECK(mach64->fifo_read_idx == mach64->fifo_write_idx, "DP_SET_GUI_ENGINE stayed in the FIFO");
    CHECK(mach64->clr_cmp_cntl == 0, "DP_SET_GUI_ENGINE left CLR_CMP_CNTL at %08x", mach64->clr_cmp_cntl);
    card_close(mach64);

    for (int rage2c = 0; rage2c <= 1; rage2c++) {
        drawn = gui_engine_fill(0, rage2c);
        CHECK(drawn == 8, "a fill after DP_SET_GUI_ENGINE drew %d of 8 pixels (IIC %d)", drawn, rage2c);
        drawn = gui_engine_fill(0x3fff0000, rage2c);
        CHECK(drawn == 0, "a fill with SC_RIGHT 3FFFh drew %d pixels (IIC %d)", drawn, rage2c);
    }
    /* Both II+DVD and PCI IIC have 13-bit horizontal scissors: SC_RIGHT 1FFFh
       is -1 and clips everything. */
    drawn = gui_engine_fill(0x1fff0000, 0);
    CHECK(drawn == 0, "a II+ fill with SC_RIGHT 1FFFh drew %d pixels", drawn);
    drawn = gui_engine_fill(0x1fff0000, 1);
    CHECK(drawn == 0, "an IIC fill with SC_RIGHT 1FFFh drew %d pixels", drawn);
    /* Rage II 2D colour compare: FCN 3/6/7 act as 1/4/5, sources 2/3 never inhibit. */
    {
        mach64_t *m = card_create();

        m->dp_pix_width = 0x30030303; /* 16 bpp */
        m->clr_cmp_clr  = 0xffff0005;
        m->clr_cmp_mask = 0xffffffff;
        m->clr_cmp_cntl = 3; /* always */
        CHECK(mach64_blit_calc_cmp_clr(m, 0x0001, 0x0002) == 1, "Rage II 2D FCN 3 must always inhibit");
        m->clr_cmp_cntl = 6; /* != (high 16 bits ignored at 16 bpp) */
        CHECK(mach64_blit_calc_cmp_clr(m, 0, 0x0005) == 0, "Rage II 2D FCN 6 equal low 16 bits must pass");
        CHECK(mach64_blit_calc_cmp_clr(m, 0, 0x0006) == 1, "Rage II 2D FCN 6 unequal must inhibit");
        m->clr_cmp_cntl = 7; /* == */
        CHECK(mach64_blit_calc_cmp_clr(m, 0, 0x0005) == 1, "Rage II 2D FCN 7 equal must inhibit");
        m->clr_cmp_cntl = 0x02000001; /* source 2 ignored in 2D */
        CHECK(mach64_blit_calc_cmp_clr(m, 0, 0) == 0, "Rage II 2D source 2 must never inhibit");
        card_close(m);
    }
}

/* On a real II+DVD DST_WIDTH and DST_HEIGHT read what was last written to
   DST_BRES_LNTH: its bits 14:0 and 30:16. Elsewhere only DST_WIDTH. */
static void
bres_lnth_alias_tests(void)
{
    for (int rage2c = 0; rage2c <= 1; rage2c++) {
        mach64_t *mach64 = card_create();
        uint32_t  expected;

        mach64->rage2c           = rage2c;
        mach64->dst_height_width = 0x00110022;
        write_reg(mach64, 0x120, 0x80230005); /* LINE_DIS: nothing drawn */
        fifo_run(mach64);
        expected = 0x00050023;
        CHECK(mach64->dst_height_width == expected, "DST_BRES_LNTH left DST_HEIGHT_WIDTH at %08x, not %08x (IIC %d)",
              mach64->dst_height_width, expected, rage2c);
        card_close(mach64);
    }
}

/* A 24x16 color fill at the origin, set up as ATI's 5.24 driver does it. */
static void
composite_xor_fill(mach64_t *mach64, uint32_t frgd_clr_mix)
{
    write_reg(mach64, 0x2fc, 0x0010a058); /* DP_SET_GUI_ENGINE: 15 bpp, 1024 pixels a line, a color fill */
    write_reg(mach64, 0x330, 0x00000023); /* GUI_TRAJ_CNTL */
    write_reg(mach64, 0x2dc, frgd_clr_mix);
    write_reg(mach64, 0x10c, 0x00000000);
    write_reg(mach64, 0x118, (24 << 16) | 16);
    fifo_run(mach64);
}

/*
 * DP_FRGD_CLR_MIX (2DCh) and DP_FRGD_BKGD_CLR (2E0h) load colors and mixes
 * in one write (RRG-G03300 5-44, 5-45). ATI's 5.24 Windows 95 driver draws
 * disabled text with them at 15 bpp: an XOR fill with the color, an AND with
 * the text's mask from the host, and the XOR fill again, so the color lands
 * only where the mask is clear. These are its writes for 24x16 pixels of the
 * white part of disabled text over gray; with the registers ignored, the
 * fills painted all of it white (issue 8181). The mask here is clear on the
 * odd lines, so the result does not depend on the order of its bits.
 */
static void
composite_tests(void)
{
    const uint32_t face   = 0x5ef7;
    const uint32_t white  = 0x7fff;
    mach64_t      *mach64 = card_create();
    int            wrong  = 0;

    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 32; x++)
            vram_write(mach64, 16, ((y * 1024) + x) * 2, face);
    }

    composite_xor_fill(mach64, 0x03057fff); /* white; XOR, else D */
    CHECK(mach64->dp_mix == 0x00050003, "DP_FRGD_CLR_MIX left DP_MIX at %08x", mach64->dp_mix);
    CHECK((mach64->dp_frgd_clr & 0xffff) == white, "DP_FRGD_CLR_MIX left DP_FRGD_CLR at %08x", mach64->dp_frgd_clr);

    write_reg(mach64, 0x2fc, 0x00312018); /* 15 bpp, a monochrome expansion from the host */
    write_reg(mach64, 0x330, 0x00000003);
    write_reg(mach64, 0x2d4, 0x000c000c); /* DP_MIX: D AND S */
    write_reg(mach64, 0x2a8, 23 << 16);   /* SC_LEFT_RIGHT */
    write_reg(mach64, 0x2c4, 0x40ffffff); /* DP_FRGD_CLR */
    write_reg(mach64, 0x2c0, 0x40000000); /* DP_BKGD_CLR */
    write_reg(mach64, 0x10c, 0x00000000);
    write_reg(mach64, 0x118, (32 << 16) | 16);
    for (int y = 0; y < 16; y++)
        write_reg(mach64, 0x200, (y & 1) ? 0x00000000 : 0xffffffff);
    fifo_run(mach64);

    composite_xor_fill(mach64, 0x03057fff);

    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 32; x++) {
            uint32_t expect = ((x < 24) && (y & 1)) ? white : face;
            uint32_t got    = vram_read(mach64, 16, ((y * 1024) + x) * 2);

            if ((got != expect) && !wrong++)
                fprintf(stderr, "Disabled text: at %d,%d %04x, not %04x\n", x, y, got, expect);
        }
    }
    CHECK(!wrong, "disabled text: %d pixels wrong", wrong);

    /* DP_FRGD_BKGD_CLR: an expansion in blue on red. */
    write_reg(mach64, 0x2fc, 0x00312018);
    write_reg(mach64, 0x330, 0x00000003);
    write_reg(mach64, 0x2e0, 0x7c00001f);
    write_reg(mach64, 0x10c, 20);
    write_reg(mach64, 0x118, (32 << 16) | 2);
    write_reg(mach64, 0x200, 0xffffffff);
    write_reg(mach64, 0x200, 0x00000000);
    fifo_run(mach64);
    CHECK(((mach64->dp_frgd_clr & 0xffff) == 0x001f) && ((mach64->dp_bkgd_clr & 0xffff) == 0x7c00),
          "DP_FRGD_BKGD_CLR left the colors at %08x and %08x", mach64->dp_frgd_clr, mach64->dp_bkgd_clr);
    wrong = 0;
    for (int x = 0; x < 32; x++) {
        if (vram_read(mach64, 16, ((20 * 1024) + x) * 2) != 0x001f)
            wrong++;
        if (vram_read(mach64, 16, ((21 * 1024) + x) * 2) != 0x7c00)
            wrong++;
    }
    CHECK(!wrong, "DP_FRGD_BKGD_CLR: %d pixels wrong", wrong);
    card_close(mach64);
}

/*
 * The overlay: a source of two lines of four pixels, drawn eight pixels wide
 * on four lines with the video everywhere. That is mixer function 2, or on
 * the GT-B, whose mixer has only functions 0 and Ch, both keys true and
 * function Ch. What follows the source in memory must never reach the
 * screen.
 */
#define OVERLAY_SRC_W   4
#define OVERLAY_SRC_H   2
#define OVERLAY_PITCH   8 /* pixels */
#define OVERLAY_W       8
#define OVERLAY_H       4

#define SCALE_REPLICATE (SCALE_HORZ_MODE | SCALE_VERT_MODE)

static uint32_t overlay_screen[OVERLAY_H][OVERLAY_W];

/* ARGB8888, eight dwords a line. */
static const uint32_t overlay_rgb[(OVERLAY_SRC_H + 1) * OVERLAY_PITCH] = {
    0x100000, 0x200000, 0x300000, 0x400000, 0xbad001, 0xbad002, 0xbad003, 0xbad004,
    0x000100, 0x000200, 0x000300, 0x000400, 0xbad005, 0xbad006, 0xbad007, 0xbad008,
    0xbad009, 0xbad00a, 0xbad00b, 0xbad00c, 0xbad00d, 0xbad00e, 0xbad00f, 0xbad010
};

/* VYUY422, a pair (Y, U, Y, V) a dword and four dwords a line: grey, with
   luma 20h, 60h, A0h and E0h, then 10h more. */
static const uint32_t overlay_grey[(OVERLAY_SRC_H + 1) * (OVERLAY_PITCH / 2)] = {
    0x80608020, 0x80e080a0, 0x0000ff00, 0x00ff00ff,
    0x80708030, 0x80f080b0, 0x0000ff00, 0x00ff00ff,
    0x0000ff00, 0x00ff00ff, 0x0000ff00, 0x00ff00ff
};

/* Luma 80h, U 80h in the first pair and C0h in the second. */
static const uint32_t overlay_blue[(OVERLAY_SRC_H + 1) * (OVERLAY_PITCH / 2)] = {
    0x80808080, 0x8080c080, 0x0000ff00, 0x00ff00ff,
    0x80808080, 0x8080c080, 0x0000ff00, 0x00ff00ff,
    0x0000ff00, 0x00ff00ff, 0x0000ff00, 0x00ff00ff
};

static void
overlay_draw(int type, int format, const uint32_t *source, int dwords, int ecp_div, uint32_t scale_cntl, uint32_t scale_inc)
{
    mach64_t *mach64 = card_create();
    bitmap_t *bitmap = calloc(1, sizeof(bitmap_t));

    if (!bitmap) {
        fprintf(stderr, "Out of memory\n");
        exit(1);
    }
    for (int i = 0; i < dwords; i++)
        vram_write(mach64, 32, i * 4, source[i]);
    for (int y = 0; y < OVERLAY_H; y++)
        bitmap->line[y] = overlay_screen[y];
    mach64->svga.monitor->target_buffer = bitmap;

    mach64->type                         = type;
    mach64->svga.overlay.pitch           = OVERLAY_PITCH;
    mach64->svga.overlay_latch.cur_xsize = OVERLAY_W;
    mach64->scaler_format                = format;
    mach64->scaler_height_width          = (OVERLAY_SRC_W << 16) | OVERLAY_SRC_H;
    mach64->overlay_scale_cntl           = scale_cntl;
    mach64->overlay_scale_inc            = scale_inc;
    mach64->overlay_key_cntl             = (type == MACH64_GTB) ? 0x111 : 0x200;
    mach64->pll_regs[5]                  = ecp_div << 4;
    mach64->scaler_update                = 1;

    for (int y = 0; y < OVERLAY_H; y++)
        mach64_overlay_draw(&mach64->svga, y);

    mach64->svga.monitor->target_buffer = NULL;
    free(bitmap);
    card_close(mach64);
}

static void
overlay_draw_rgb(int type, int ecp_div, uint32_t scale_inc)
{
    overlay_draw(type, 6, overlay_rgb, sizeof(overlay_rgb) / 4, ecp_div, 0, scale_inc);
}

static void
overlay_draw_yuv(int type, const uint32_t *source, uint32_t scale_cntl, uint32_t scale_inc)
{
    overlay_draw(type, 0xb, source, sizeof(overlay_grey) / 4, 0, scale_cntl, scale_inc);
}

static void
overlay_check(const char *card, const char *name, int y, const uint32_t expect[OVERLAY_W])
{
    int x = 0;

    while ((x < OVERLAY_W) && (overlay_screen[y][x] == expect[x]))
        x++;
    CHECK(x == OVERLAY_W, "%s overlay, %s: line %d pixel %d is %06x, not %06x", card, name, y, x, overlay_screen[y][x],
          expect[x]);
}

static void
overlay_tests(void)
{
    static const struct {
        int         type;
        const char *name;
    } cards[] = {
        { MACH64_VT2, "VT2" },
        { MACH64_GT, "3D Rage" },
        { MACH64_GTB, "GT-B" }
    };
    static const uint32_t pairs[OVERLAY_W] = { 0x100000, 0x100000, 0x200000, 0x200000, 0x300000, 0x300000, 0x400000, 0x400000 };
    static const uint32_t quads[OVERLAY_W] = { 0x100000, 0x100000, 0x100000, 0x100000, 0x300000, 0x300000, 0x300000, 0x300000 };
    static const uint32_t edge[OVERLAY_W]  = { 0x100000, 0x200000, 0x300000, 0x400000, 0x400000, 0x400000, 0x400000, 0x400000 };
    static const uint32_t last[OVERLAY_W]  = { 0x000100, 0x000200, 0x000300, 0x000400, 0x000400, 0x000400, 0x000400, 0x000400 };
    /* The grey source at 2x: its lines 0 and 1, the line halfway between,
       and the three with pixels replicated. */
    static const uint32_t grey_0[OVERLAY_W]     = { 0x202020, 0x404040, 0x606060, 0x808080, 0xa0a0a0, 0xc0c0c0, 0xe0e0e0, 0xe0e0e0 };
    static const uint32_t grey_1[OVERLAY_W]     = { 0x303030, 0x505050, 0x707070, 0x909090, 0xb0b0b0, 0xd0d0d0, 0xf0f0f0, 0xf0f0f0 };
    static const uint32_t grey_half[OVERLAY_W]  = { 0x282828, 0x484848, 0x686868, 0x888888, 0xa8a8a8, 0xc8c8c8, 0xe8e8e8, 0xe8e8e8 };
    static const uint32_t grey_0_rep[OVERLAY_W] = { 0x202020, 0x202020, 0x606060, 0x606060, 0xa0a0a0, 0xa0a0a0, 0xe0e0e0, 0xe0e0e0 };
    static const uint32_t grey_1_rep[OVERLAY_W] = { 0x303030, 0x303030, 0x707070, 0x707070, 0xb0b0b0, 0xb0b0b0, 0xf0f0f0, 0xf0f0f0 };
    static const uint32_t half_rep[OVERLAY_W]   = { 0x282828, 0x282828, 0x686868, 0x686868, 0xa8a8a8, 0xa8a8a8, 0xe8e8e8, 0xe8e8e8 };
    /* Halved: pixels 0 and 1 blended 50-50, then pixel 2 and the last. */
    static const uint32_t halved[OVERLAY_W] = { 0x404040, 0xa0a0a0, 0xe0e0e0, 0xe0e0e0, 0xe0e0e0, 0xe0e0e0, 0xe0e0e0, 0xe0e0e0 };
    /* U at half the rate of Y: 80h, 90h, A0h, B0h, then C0h. */
    static const uint32_t blue[OVERLAY_W] = { 0x808080, 0x807b9c, 0x8075b8, 0x8070d4, 0x806af1, 0x806af1, 0x806af1, 0x806af1 };

    for (size_t i = 0; i < (sizeof(cards) / sizeof(cards[0])); i++) {
        int         type = cards[i].type;
        const char *card = cards[i].name;

        /* A 2x zoom with ECP at VCLK / 2: the driver doubles HORZ_INC to
           1.0, and each step covers two pixels, as the Rage II+ Windows 95
           driver has it at 1280x960. RGB is replicated, blends or not. */
        overlay_draw_rgb(type, 1, 0x10000800);
        overlay_check(card, "ECP at VCLK / 2", 0, pairs);

        /* ECP at VCLK / 4: HORZ_INC four times as large, a step every four
           pixels. */
        overlay_draw_rgb(type, 2, 0x20000800);
        overlay_check(card, "ECP at VCLK / 4", 0, quads);

        /* Past the last pixel and line of the source, they are repeated. */
        overlay_draw_rgb(type, 0, 0x10001000);
        overlay_check(card, "last pixel", 0, edge);
        overlay_check(card, "last line", 2, last);
        overlay_check(card, "last line", 3, last);

        /* YUV at 2x, blended both ways. */
        overlay_draw_yuv(type, overlay_grey, 0, 0x08000800);
        overlay_check(card, "blends", 0, grey_0);
        overlay_check(card, "blends", 1, grey_half);
        overlay_check(card, "blends", 2, grey_1);
        overlay_check(card, "blends", 3, grey_1);

        /* Replicated both ways, then one way each. */
        overlay_draw_yuv(type, overlay_grey, SCALE_REPLICATE, 0x08000800);
        overlay_check(card, "replication", 0, grey_0_rep);
        overlay_check(card, "replication", 1, grey_0_rep);
        overlay_check(card, "replication", 2, grey_1_rep);
        overlay_draw_yuv(type, overlay_grey, SCALE_HORZ_MODE, 0x08000800);
        overlay_check(card, "pixel replication", 1, half_rep);
        overlay_draw_yuv(type, overlay_grey, SCALE_VERT_MODE, 0x08000800);
        overlay_check(card, "line replication", 1, grey_0);

        /* A step of two pixels takes the 50-50 blend. */
        overlay_draw_yuv(type, overlay_grey, 0, 0x20001000);
        overlay_check(card, "2:1", 0, halved);

        overlay_draw_yuv(type, overlay_blue, 0, 0x08000800);
        overlay_check(card, "U and V", 0, blue);
    }
}

/*
 * An engine reset (GEN_GUI_EN to 0) runs the writes queued before it and
 * ends the operation in progress. ATI's Windows NT 3.5 driver for the 3D
 * Rage II+ sets the scissors to its 800x600 screen, opens them over all of
 * video memory and resets the engine at once, the opening still queued;
 * then it caches bitmaps from line 627 down. With the opening dropped,
 * those were clipped away (issue 8188). These are its writes at 8 bpp.
 */
static void
engine_reset_tests(void)
{
    mach64_t        *mach64 = card_create();
    int              wrong = 0;

    write_reg(mach64, 0x100, 0x1a000000); /* DST_OFF_PITCH: 832 pixels a line */
    write_reg(mach64, 0x130, 0x00000003); /* DST_CNTL */
    write_reg(mach64, 0x2c8, 0xffffffff); /* DP_WRITE_MASK */
    write_reg(mach64, 0x2d0, 0x00020202); /* DP_PIX_WIDTH: 8 bpp */
    write_reg(mach64, 0x2d8, 0x00000100); /* DP_SRC: DP_FRGD_CLR */
    write_reg(mach64, 0x2d4, 0x00070003); /* DP_MIX: S, else D */
    write_reg(mach64, 0x2a8, 0x03200000); /* SC_LEFT_RIGHT: the screen */
    write_reg(mach64, 0x2b4, 0x02580000); /* SC_TOP_BOTTOM */
    fifo_run(mach64);

    write_reg(mach64, 0x2a8, 0x0fff0000);
    write_reg(mach64, 0x2b4, 0x13b10000); /* down to line 5041, the end of video memory */
    mach64_reset_engine(mach64);

    write_reg(mach64, 0x2c4, 0x00000007); /* DP_FRGD_CLR */
    write_reg(mach64, 0x10c, 627);        /* DST_Y_X */
    write_reg(mach64, 0x118, (8 << 16) | 2);
    fifo_run(mach64);
    for (int y = 627; y < 629; y++) {
        for (int x = 0; x < 8; x++) {
            if (vram_read(mach64, 8, (y * 832) + x) != 7)
                wrong++;
        }
    }
    CHECK(!wrong, "a fill at line 627 after the reset: %d of 16 pixels not drawn", wrong);

    /* A host data blit waiting for its data ends; what follows draws nothing. */
    write_reg(mach64, 0x2d8, 0x00000200); /* DP_SRC: host data */
    write_reg(mach64, 0x10c, 640);
    write_reg(mach64, 0x118, (8 << 16) | 1);
    fifo_run(mach64);
    CHECK(mach64->accel.busy, "the host data blit did not start");
    mach64_reset_engine(mach64);
    CHECK(!mach64->accel.busy, "the reset left the engine busy");
    write_reg(mach64, 0x200, 0x0f0f0f0f);
    write_reg(mach64, 0x200, 0x0f0f0f0f);
    fifo_run(mach64);
    wrong = 0;
    for (int x = 0; x < 8; x++) {
        if (vram_read(mach64, 8, (640 * 832) + x) != 0)
            wrong++;
    }
    CHECK(!wrong, "host data after the reset drew %d pixels", wrong);
    card_close(mach64);
}

static void
extended_raw_format_tests(void)
{
    static const unsigned formats[] = { 7, 8, 9, 11, 12, 14, 15 };
    for (unsigned n = 0; n < sizeof(formats)/sizeof(formats[0]); n++) {
        mach64_t *m = card_create();
        unsigned fmt = formats[n];
        unsigned bytes = fmt < 10 ? 1 : fmt == 15 ? 2 : 4;
        m->ragepro = 1;
        memset(m->svga.vram, 0x7e, 64);
        write_reg(m, 0x2d0, fmt | (fmt << 8) | (fmt << 16));
        write_reg(m, 0x100, 1u << 22); /* pitch 8 pixels */
        write_reg(m, 0x2a8, 7u << 16);
        write_reg(m, 0x2b4, 0);
        write_reg(m, 0x2c8, ~0u);
        write_reg(m, 0x2c4, 0x33333333);
        write_reg(m, 0x2d8, 0x100); /* constant foreground */
        write_reg(m, 0x2d4, 0x70007);
        write_reg(m, 0x130, DST_X_DIR | DST_Y_DIR);
        write_reg(m, 0x10c, 0);
        write_reg(m, 0x118, 0x00040001);
        fifo_run(m);
        for (unsigned i = 0; i < 4 * bytes; i++)
            CHECK(m->svga.vram[i] == 0x33, "format %u byte %u incorrectly addressed", fmt, i);
        CHECK(m->svga.vram[4 * bytes] == 0x7e, "format %u overwrote the guard", fmt);
        card_close(m);
    }
}

static void
xl_planar_overlay_test(void)
{
    mach64_t *m = card_create();
    uint32_t out[4];
    m->idct = mach64_idct_init();
    if (!m->idct) {
        fprintf(stderr, "Out of memory\n");
        exit(1);
    }
    m->scaler_format = 0xa;
    m->overlay_base = 0x100;
    m->svga.overlay.pitch = 8;
    m->rp.blk1[0x1d4 >> 2] = 0x1000;
    m->rp.blk1[0x1d8 >> 2] = 0x2000;
    for (unsigned y = 0; y < 3; y++) {
        for (unsigned x = 0; x < 4; x++)
            m->svga.vram[0x100 + y*8+x] = 20+y*4+x;
        m->svga.vram[0x1000 + (y>>1)*4] = 80+(y>>1)*8;
        m->svga.vram[0x1001 + (y>>1)*4] = 90+(y>>1)*8;
        m->svga.vram[0x2000 + (y>>1)*4] = 140+(y>>1)*8;
        m->svga.vram[0x2001 + (y>>1)*4] = 150+(y>>1)*8;
        uint8_t *src = &m->svga.vram[0x100 + y * 8];
        mach64_overlay_decode(m, out, src, mach64_overlay_uv_line(m, src, y, 0, NULL), 4);
        for (unsigned x = 0; x < 4; x++) {
            uint32_t expected = (20+y*4+x) | ((80+(x>>1)*10+(y>>1)*8)<<8) | ((140+(x>>1)*10+(y>>1)*8)<<16);
            CHECK(out[x] == expected, "planar overlay %u,%u: %06x != %06x", x,y,out[x],expected);
        }
    }
    mach64_idct_close(m->idct);
    m->idct = NULL;
    card_close(m);
}

int
main(void)
{
    key_tests();
    extended_raw_format_tests();
    xl_planar_overlay_test();
    gui_engine_tests();
    bres_lnth_alias_tests();
    composite_tests();
    overlay_tests();
    engine_reset_tests();

    if (failures) {
        fprintf(stderr, "Mach64 draw engine: %d checks failed\n", failures);
        return 1;
    }
    printf("Mach64 draw engine: all checks passed\n");
    return 0;
}
