/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NeoMagic posted write and scanout timing tests.
 *
 * Authors: Dizzy O'Malley-Morrison <dizzy@domad.science>
 *
 *          Copyright 2026 Dizzy O'Malley-Morrison.
 */
#include <stdio.h>
#include "../../src/video/vid_neomagic.c"

#define CHECK(expr)                                                    \
    do {                                                               \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            exit(1);                                                   \
        }                                                              \
    } while (0)

CPU_DEFINE_TEST_STUB();
double      pci_timing = 5;
double      cpuclock   = 150000000;
uint32_t    video_timing_generation;

static neomagic_t dev;
static uint64_t   now;

uint64_t
cpu_bus_timestamp(void)
{
    return now;
}

void
video_timing_update(video_timing_t *timing)
{
    timing->generation = video_timing_generation;
}

void
svga_render_blank(svga_t *svga)
{
    (void) svga;
}

static void
setup(int width, int format)
{
    svga_t *svga = &dev.svga;

    memset(&dev, 0, sizeof(dev));
    dev.panel_id        = 2;
    dev.gr[0x20]        = 2;
    dev.gr[0x90]        = format;
    svga->priv          = &dev;
    svga->fast          = 1;
    svga->gdcreg[6]     = 1;
    svga->hdisp         = width;
    svga->dispend       = 480;
    svga->vtotal        = 525;
    svga->vsyncstart    = 490;
    svga->vc            = 200;
    svga->timing.read_l = svga->timing.read_w = 75;
    neomagic_update_scanout_timing(&dev, svga, 0);
    now    = 1000;
    cycles = 0;
}

static int
store(uint32_t addr, unsigned int width, int linear)
{
    return 8 + neomagic_vram_write_timing(&dev.svga, addr, width, linear, 8);
}

static void
test_posting(void)
{
    setup(640, 3);
    CHECK(store(0, 2, 1) == 0);
    const uint64_t first = dev.write_done[2];
    CHECK(first > now);
    CHECK(store(4, 4, 1) == 0);
    CHECK(store(8, 4, 1) == 0);
    CHECK(store(12, 4, 1) == (int) (first - now));
    now               = first;
    const int pending = (int) (dev.write_done[2] - now);
    neomagic_vram_read_timing(&dev.svga, 12, 4, 1);
    CHECK(-cycles == pending + dev.vram_read_turnaround);
    CHECK(!dev.write_done[2] && !dev.vram_write_deadline);

    /* Split and banked accesses retire outstanding linear stores once. */
    for (int linear = 0; linear <= 1; linear++) {
        const uint32_t addr = linear ? 1 : 0;
        setup(640, 3);
        const int isolated = store(addr, 4, linear);
        setup(640, 3);
        CHECK(store(0, 4, 1) == 0);
        const int drain    = (int) (dev.write_done[2] - now);
        dev.vram_cycle_rem = 0;
        CHECK(store(addr, 4, linear) == drain + isolated);
        CHECK(!dev.write_done[2] && !dev.single_write);
    }

    setup(640, 3);
    CHECK(store(0, 4, 1) == 0);
    const int outstanding = (int) (dev.write_done[2] - now);
    neomagic_end_stream(&dev);
    neomagic_end_stream(&dev);
    CHECK(-cycles == outstanding);
    CHECK(!dev.write_done[2] && !dev.vram_write_deadline && !dev.read_done);
}

static void
test_turnaround(void)
{
    setup(640, 3);
    CHECK(store(0, 4, 1) == 0);
    const int pending = (int) (dev.write_done[2] - now);
    neomagic_vram_read_timing(&dev.svga, 0, 4, 1);
    CHECK(-cycles > pending + dev.vram_read_turnaround);

    setup(640, 3);
    CHECK(store(0, 4, 1) == 0);
    now         = dev.vram_write_deadline;
    dev.svga.vc = dev.svga.vsyncstart;
    neomagic_vram_read_timing(&dev.svga, 0, 4, 1);
    CHECK(cycles == 0);
    CHECK(!dev.write_done[2] && !dev.vram_write_deadline);

    dev.gr[0x10] = 0x30;
    CHECK(store(4, 4, 1) > 0);
    CHECK(!dev.write_done[2]);
}

static void
test_scanout(void)
{
    setup(640, 1);
    CHECK(dev.scanout_read_fp > 0);
    CHECK(dev.paced_read_fp == dev.scanout_read_fp && dev.idle_read_fp == dev.scanout_read_fp);
    CHECK(!dev.turnaround_fp);

    setup(640, 3);
    neomagic_vram_read_timing(&dev.svga, 0, 4, 1);
    CHECK(dev.read_done == now + 75 - cycles);
    now = dev.read_done + 36;
    CHECK(neomagic_read_service(&dev, now, 4) > dev.scanout_read_fp);
    CHECK(neomagic_read_service(&dev, now, 2) == dev.scanout_read_fp);
    CHECK(neomagic_read_service(&dev, now + 32, 4) < dev.scanout_read_fp);
    dev.svga.vc = dev.svga.vsyncstart;
    cycles      = 0;
    neomagic_vram_read_timing(&dev.svga, 4, 4, 1);
    CHECK(cycles == 0);
    neomagic_end_stream(&dev);
    CHECK(!dev.read_done);

    setup(800, 3);
    CHECK(dev.paced_read_fp < dev.scanout_read_fp);
    CHECK(dev.idle_read_fp > dev.paced_read_fp);
    CHECK(!dev.turnaround_fp);
}

static void
test_panel_retrace(void)
{
    setup(640, 1);
    CHECK(neomagic_status(&dev, 0x39) == 0x31);
    for (int i = 0; i < 2; i++) {
        dev.svga.vtotal     = i ? 628 : 525;
        dev.svga.crtc[0x11] = i ? 0x8c : 0x8b;
        neomagic_vsync(&dev.svga);
        CHECK(neomagic_status(&dev, 0x31) == 0x39);
        now += 15000; /* 100 us */
        CHECK(neomagic_status(&dev, 0x31) == 0x39);
        now += 1500; /* 110 us */
        CHECK(neomagic_status(&dev, 0x39) == 0x31);
    }

    dev.gr[0x20] = 1;
    neomagic_vsync(&dev.svga);
    CHECK(neomagic_status(&dev, 0x31) == 0x31);
    CHECK(neomagic_status(&dev, 0x39) == 0x39);
}

int
main(void)
{
    test_posting();
    test_turnaround();
    test_scanout();
    test_panel_retrace();
    return 0;
}
