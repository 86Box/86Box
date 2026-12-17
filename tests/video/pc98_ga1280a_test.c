/* Exercise the I-O DATA GA-1280A: the probe, the register and VRAM windows,
 * the ranges it yields to the PC-98, the accelerator's commands and the
 * frames it draws. vid_ga1280a.c is the production code; memory, I/O and the
 * video core are recording stubs. The scenarios follow Neetan's GA-1280A
 * tests (https://github.com/neetandev/neetan, BSD-3-Clause). */
#include "../../src/video/vid_ga1280a.c"

#include "../pc98_video_bus.h"

static bitmap_t   target;
static monitor_t  monitor = { .target_buffer = &target };
static int        output_override;
static int        gfx_mode;
static void      *gfx_listener;
static unsigned   blits;
static ga1280a_t *ga;

mem_mapping_t *read_mapping[MEM_MAPPINGS_NO];
mem_mapping_t *write_mapping[MEM_MAPPINGS_NO];
cpu_state_t    cpu_state;
monitor_t     *video_monitor_pending = &monitor;
uint32_t       video_timing_generation;
uint64_t       TIMER_USEC = 1;
uint64_t       tsc;
int            frames;
static uint8_t force_resize;

int     pc98_gfx_mode(void) { return gfx_mode; }
void    pc98_gfx_mode_listen(void (*cb)(void *), void *p) { (void) cb, gfx_listener = p; }
int     video_set_override(int val) { output_override = val; return 1; }
uint8_t video_force_resize_get_monitor(monitor_t *m) { (void) m; return force_resize; }
void    video_force_resize_set_monitor(uint8_t res, monitor_t *m) { (void) m, force_resize = res; }
void    set_screen_size_monitor(int x, int y, monitor_t *m) { (void) x, (void) y, (void) m; }
void    video_wait_for_buffer_monitor(monitor_t *m) { (void) m; }
void    video_blit_memtoscreen_monitor(int x, int y, int w, int h, monitor_t *m) { (void) x, (void) y, (void) w, (void) h, (void) m, blits++; }
void    video_inform_card(video_timing_t *t, const video_timings_t *d, int ty, monitor_t *m) { (void) t, (void) d, (void) ty, (void) m; }
void    video_timing_update(video_timing_t *t) { (void) t; }
void    timer_add(pc_timer_t *t, void (*cb)(void *), void *p, int s) { (void) t, (void) cb, (void) p, (void) s; }
void    timer_enable(pc_timer_t *t) { (void) t; }

static uint16_t
reg(uint8_t selector, uint8_t offset)
{
    return (selector << 8) | (0xd8 + offset);
}

/* As GAINIT leaves the board, with the display switched to it. */
static void
setup(void)
{
    ga1280a_reset(ga);
    memset(ga->vram, 0, GA1280A_VRAM_BYTES);
    io_outw(reg(0x0e, 0), 0x8000);
    io_outw(reg(0x16, 0), 0x20c1);
    io_outw(reg(0x03, 0), 0xffff);
    io_outw(reg(0x05, 0), 0xffff);
    io_out(reg(0x07, 0), 0xff);
    io_out(reg(0x1b, 0), 0xff);
    io_out(reg(0x14, 0), MIX_SOURCE);
    io_outw(reg(0x1e, 2), 0x1000);
}

static void
palette(uint8_t index, uint8_t r, uint8_t g, uint8_t b)
{
    io_out(reg(0x18, 0), index);
    io_out(reg(0x1a, 0), r);
    io_out(reg(0x1a, 0), g);
    io_out(reg(0x1a, 0), b);
}

static void
crtc(uint8_t index, uint16_t val)
{
    io_out(reg(0x1e, 0), index);
    io_outw(reg(0x1f, 0), val);
}

static void
rectangle(uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    io_outw(reg(0x0a, 2), x);
    io_outw(reg(0x0b, 2), y);
    io_outw(reg(0x04, 2), w - 1);
    io_outw(reg(0x05, 2), h - 1);
}

static void
fill(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color)
{
    io_outw(reg(0x09, 0), color);
    rectangle(x, y, w, h);
    io_outw(reg(0x1f, 2), 0x6fe8);
}

static uint16_t
pixel(uint16_t x, uint16_t y)
{
    io_outw(reg(0x08, 2), x);
    io_outw(reg(0x09, 2), y);
    io_outw(reg(0x04, 2), 0);
    io_outw(reg(0x05, 2), 0);
    io_outw(reg(0x1f, 2), 0x20e8);
    return io_inw(reg(0x1c, 2));
}

static void
depth16(void)
{
    io_out(reg(0x18, 1), 2);
    io_out(reg(0x18, 0), 0x38);
    io_out(reg(0x18, 1), 0);
}

/* Run the board to the start of its next vertical blank. */
static void
next_frame(void)
{
    do
        ga1280a_poll(ga);
    while (!ga->in_vblank);
}

static void
test_probe(void)
{
    static const char id[] = ".O DATA DEVICE I";

    setup();
    for (int i = 0; i < 16; i++)
        CHECK(io_in(reg(0x1d, 1)) == (uint8_t) id[i]);
    io_outw(reg(0x05, 0), 0xbeef);
    CHECK(io_inw(reg(0x05, 0)) == 0xbeef);
    /* A register without a word access is reached through its bytes. */
    io_outw(reg(0x0d, 0), 0x1234);
    CHECK(io_inw(reg(0x0d, 0)) == 0x1234);
}

static void
test_windows(void)
{
    setup();
    CHECK(mapped(0xc0000, 0x4000));
    io_out(0x1600, 0x00);
    io_out(0x1601, 0x00);
    CHECK(!mapped(0xc0000, 0x4000));
    io_out(0x1600, 0xc1);
    io_out(0x1601, 0x20);
    CHECK(mapped(0xc0000, 0x4000));

    /* Plane-wise window access. */
    io_outw(reg(0x03, 0), 0x0001);
    bus_writeb(0xc0000, 0xaa);
    CHECK(bus_readb(0xc0000) == 0xaa);
    CHECK(pixel(0, 0) == 1);
    CHECK(pixel(1, 0) == 0);

    /* The pixel map's width sets the window's line length. */
    io_outw(reg(0x12, 2), 0x03ff);
    bus_writeb(0xc0000 + 128, 0x5a);
    io_outw(reg(0x02, 0), 1);
    CHECK(bus_readb(0xc0000) == 0x5a);

    /* Registers in the window, at 1F00h and at 100h from its end. */
    bus_writew(0xc3f02, 0x5678);
    CHECK(bus_readw(0xc3f02) == 0x5678);
    CHECK(bus_readw(0xc1f02) == 0x5678);
    io_outw(reg(0x16, 0), 0x30c1);
    CHECK(mapped(0xc0000, 0x8000));
    bus_writew(0xc7f40 + 0x0a * 2, 0x1234);
    CHECK(ga->dstx == 0x1234);

    /* A closed window leaves the registers, except where a ROM answers. */
    io_outw(reg(0x16, 0), 0x20c1);
    read_mapping[0xcf000 >> MEM_GRANULARITY_BITS] = &ga->flat_map;
    io_outw(reg(0x16, 0), 0x0000);
    CHECK(mapped(0xc1000, 0x1000));
    CHECK(mapped(0xc3000, 0x1000));
    CHECK(mapped(0xe1000, 0x1000));
    CHECK(!mapping_at(0xc0000));
    CHECK(!mapping_at(0xcf000));
    CHECK(!mapping_at(0xe9000));
    bus_writew(0xc7f02, 0x4321);
    CHECK(ga->srw == 0x4321);
    read_mapping[0xcf000 >> MEM_GRANULARITY_BITS] = NULL;
    io_outw(reg(0x16, 0), 0x20c1);
    CHECK(!mapping_at(0xc7000));

    /* The board answers nowhere below F00000h until it is selected. */
    io_outw(reg(0x0e, 0), 0x0000);
    CHECK(!mapping_at(0xc0000));
    CHECK(mapped(0xf00000, 0x10000));
}

/* The PC-98's fourth plane and 256-colour mode win their areas. */
static void
test_plane_sharing(void)
{
    setup();
    io_outw(reg(0x16, 0), 0x50d1);
    CHECK(mapped(0xd0000, 0x10000));
    CHECK(mapped(0xe0000, 0x8000));
    CHECK(!mapping_at(0xe8000));
    gfx_mode = PC98_GFX_16COLOR;
    ga1280a_gfx_mode_changed(gfx_listener);
    CHECK(mapped(0xd0000, 0x10000));
    CHECK(!mapping_at(0xe0000));
    CHECK(mapped(0xf00000, 0x10000));
    gfx_mode = PC98_GFX_256COLOR;
    ga1280a_gfx_mode_changed(gfx_listener);
    CHECK(!mapping_at(0xf00000));
    gfx_mode = 0;
    ga1280a_gfx_mode_changed(gfx_listener);
    CHECK(mapped(0xe0000, 0x8000));

    /* A window may not land on conventional memory. */
    io_outw(reg(0x16, 0), 0x2000);
    CHECK(!mapping_at(0x00000));
}

/* Register 0Fh places the registers for I-O DATA's Windows 95 driver, which
   selects the board through that window. */
static void
test_register_window(void)
{
    setup();
    io_outw(reg(0x0e, 0), 0x0000);
    io_outw(reg(0x16, 0), 0x0000);
    CHECK(!mapping_at(0xf10000));
    io_outw(reg(0x0f, 0), 0x8f10);
    CHECK(io_inw(reg(0x0f, 0)) == 0x8f10);
    CHECK(mapped(0xf10000, 0x10000));
    CHECK(mapped(0xf00000, 0x10000));
    CHECK(bus_readb(0xf11f3a) & 0x10);
    /* The driver's bank switch reads WBA1 as a double word. */
    CHECK((io_inw(reg(0x16, 0)) == 0) && (io_inw(reg(0x16, 2)) == 0));
    bus_writew(0xf11f02, 0x1357);
    CHECK(ga->srw == 0x1357);
    CHECK(bus_readw(0xf11f02) == 0x1357);
    bus_writew(0xf11f54, 0x0246);
    CHECK(ga->dstx == 0x0246);
    CHECK(bus_readb(0xf10000) == 0xff);
    bus_writeb(0xf11f1d, 0x80);
    CHECK(output_override == 1);

    /* With WBA1 closed, F00000h is the pixels from the line in SRW. Drawing is
       clipped to (2, 2)-(4, 4), the aperture is not. */
    io_outw(reg(0x15, 0), 0x0002);
    io_outw(reg(0x15, 0), 0x1002);
    io_outw(reg(0x15, 0), 0x2004);
    io_outw(reg(0x15, 0), 0x3004);
    io_outw(reg(0x15, 0), 0x4001);
    io_outw(reg(0x12, 2), 0x03ff);
    io_outw(reg(0x01, 0), 64);
    bus_writeb(0xf00000 + 3 * 1024 + 10, 0x77);
    fill(11, 67, 1, 1, 0x55);
    CHECK(pixel(10, 67) == 0x77);
    CHECK(pixel(11, 67) == 0);
    io_outw(reg(0x15, 0), 0x4000);

    /* The PC-98's 256-colour frame buffer is at F00000h, not here. */
    gfx_mode = PC98_GFX_256COLOR;
    ga1280a_gfx_mode_changed(gfx_listener);
    CHECK(mapped(0xf10000, 0x10000));
    gfx_mode = 0;
    ga1280a_gfx_mode_changed(gfx_listener);

    /* The Windows 3.1 drivers name WBA1's window, which has the registers. */
    io_outw(reg(0x0f, 0), 0x80e6);
    CHECK(!mapping_at(0xf10000));
    CHECK(!mapping_at(0xe0000));
    io_outw(reg(0x0f, 0), 0x8f10);
    io_outw(reg(0x0f, 0), 0x0f10);
    CHECK(!mapping_at(0xf10000));
}

static void
test_accelerator(void)
{
    setup();
    fill(2, 3, 4, 3, 5);
    CHECK(pixel(4, 4) == 5);
    CHECK(pixel(6, 4) == 0);

    /* XOR. */
    fill(10, 10, 1, 1, 0x03);
    io_out(reg(0x14, 0), MIX_XOR);
    fill(10, 10, 1, 1, 0xffff);
    CHECK(pixel(10, 10) == 0xfc);
    io_out(reg(0x14, 0), MIX_SOURCE);

    /* An overlapping copy to the right runs from the right. */
    for (int x = 0; x < 5; x++)
        fill(x, 0, 1, 1, x + 1);
    io_outw(reg(0x08, 2), 4);
    io_outw(reg(0x09, 2), 0);
    rectangle(5, 0, 5, 1);
    io_outw(reg(0x1f, 2), 0x60ec);
    CHECK(pixel(0, 0) == 1);
    for (int x = 1; x < 6; x++)
        CHECK(pixel(x, 0) == x);

    /* A line from (20, 20) to (25, 23), and a styled one. */
    io_outw(reg(0x09, 0), 2);
    rectangle(20, 20, 6, 1);
    io_outw(reg(0x01, 2), 1);
    io_outw(reg(0x02, 2), 6);
    io_outw(reg(0x03, 2), (uint16_t) -4);
    io_outw(reg(0x1f, 2), 0x1fe8);
    CHECK((pixel(20, 20) == 2) && (pixel(21, 21) == 2) && (pixel(22, 21) == 2));
    CHECK((pixel(23, 22) == 2) && (pixel(24, 22) == 2) && (pixel(25, 23) == 2));
    CHECK(pixel(22, 22) == 0);
    io_outw(reg(0x06, 2), 0xaaaa);
    rectangle(30, 20, 6, 1);
    io_outw(reg(0x01, 2), (uint16_t) -5);
    io_outw(reg(0x02, 2), 0);
    io_outw(reg(0x1f, 2), 0x1348);
    for (int x = 30; x < 36; x++)
        CHECK(pixel(x, 20) == ((x & 1) ? 0 : 2));

    /* Clipping, inside and outside. */
    io_outw(reg(0x15, 0), 0x0002);
    io_outw(reg(0x15, 0), 0x1002);
    io_outw(reg(0x15, 0), 0x2004);
    io_outw(reg(0x15, 0), 0x3004);
    io_outw(reg(0x15, 0), 0x4001);
    fill(0, 0, 7, 7, 9);
    CHECK((pixel(1, 1) == 0) && (pixel(2, 2) == 9) && (pixel(4, 4) == 9) && (pixel(5, 6) == 0));
    io_outw(reg(0x15, 0), 0x4003);
    fill(0, 0, 7, 7, 8);
    CHECK((pixel(1, 1) == 8) && (pixel(2, 2) == 9) && (pixel(5, 6) == 8));
    io_outw(reg(0x15, 0), 0x4000);

    /* An opaque pattern takes each row in 32-bit units. */
    io_outw(reg(0x10, 0), 1);
    io_outw(reg(0x12, 0), 2);
    io_outw(reg(0x14, 0), 0x0c0c);
    rectangle(40, 40, 16, 2);
    io_outw(reg(0x1f, 2), 0x4a88);
    io_outw(reg(0x1c, 2), 0xff00);
    io_outw(reg(0x1c, 2), 0x0000);
    io_outw(reg(0x1c, 2), 0x00ff);
    io_outw(reg(0x1c, 2), 0x0000);
    CHECK((pixel(40, 40) == 2) && (pixel(48, 40) == 1) && (pixel(40, 41) == 1) && (pixel(48, 41) == 2));

    /* An image written through the data port. */
    rectangle(10, 4, 4, 1);
    io_outw(reg(0x1f, 2), 0x45e8);
    io_outw(reg(0x1c, 2), 0x0201);
    io_outw(reg(0x1c, 2), 0x0403);
    for (int x = 0; x < 4; x++)
        CHECK(pixel(10 + x, 4) == x + 1);

    /* The Windows 95 driver's circle of 4 pixels across. */
    static const uint8_t circle[]  = { 0x12, 0xf1, 0xd2, 0xb1, 0x92, 0x71, 0x52, 0x31 };
    static const char   *outline[] = { ".###.", "#...#", "#...#", "#...#", ".###." };
    io_outw(reg(0x10, 0), 6);
    io_outw(reg(0x0a, 2), 101);
    io_outw(reg(0x0b, 2), 100);
    io_outw(reg(0x1f, 2), 0x0a50);
    for (int i = 0; i < 8; i += 2)
        io_outw(reg(0x1d, 2), circle[i] | (circle[i + 1] << 8));
    CHECK((ga->dstx == 101) && (ga->dsty == 100));
    io_out(reg(0x1d, 2), 0x02);
    CHECK(ga->dstx == 103);
    for (int y = 0; y < 5; y++) {
        for (int x = 0; x < 5; x++)
            CHECK(pixel(100 + x, 100 + y) == ((outline[y][x] == '#') ? 6 : 0));
    }
    io_outw(reg(0x1d, 2), 0x1111);
    CHECK(pixel(103, 100) == 6);
    CHECK(pixel(104, 100) == 0);

    /* Rows of the same circle as a monochrome bitmap of its colour. */
    io_outw(reg(0x09, 0), 6);
    io_outw(reg(0x08, 2), 100);
    io_outw(reg(0x09, 2), 100);
    io_outw(reg(0x04, 2), 15);
    io_outw(reg(0x05, 2), 0);
    io_outw(reg(0x1e, 2), 0x2000);
    io_outw(reg(0x1f, 2), 0x2fe8);
    CHECK(io_inw(reg(0x1c, 2)) == 0x0070);
    io_outw(reg(0x1f, 2), 0x2fe8);
    CHECK(io_inw(reg(0x1c, 2)) == 0x0088);
    io_outw(reg(0x1e, 2), 0x1000);

    /* A rectangle far larger than the pixel map stays inside VRAM. */
    fill(0xfff0, 0xfff0, 0xffff, 0xffff, 3);
    CHECK(pixel(639, 479) == 0);
}

static void
test_display(void)
{
    setup();
    CHECK(output_override == 1);
    palette(5, 0x10, 0x80, 0x30);
    fill(2, 3, 4, 3, 5);
    next_frame();
    CHECK((monitor.mon_xsize == 640) && (monitor.mon_ysize == 480));
    CHECK(target.line[3][2] == 0x108030);
    CHECK(target.line[3][6] == 0);

    /* Only a changed frame is drawn again. */
    blits = 0;
    next_frame();
    CHECK(blits == 0);
    palette(5, 0x90, 0x40, 0xe0);
    next_frame();
    CHECK(blits == 1);
    CHECK(target.line[3][2] == 0x9040e0);

    /* 1024x768, scrolled down by two lines. */
    crtc(0x02, 0x003f);
    crtc(0x12, 0x02ff);
    io_outw(reg(0x12, 2), 0x03ff);
    io_outw(reg(0x13, 2), 0x07ff);
    fill(0, 2, 1, 1, 5);
    crtc(0x31, 0x0002);
    next_frame();
    CHECK((monitor.mon_xsize == 1024) && (monitor.mon_ysize == 768));
    CHECK(target.line[0][0] == 0x9040e0);
    CHECK(target.line[2][0] == 0);

    /* 64K colours. */
    setup();
    depth16();
    fill(2, 2, 2, 2, 0xf800);
    CHECK(pixel(2, 2) == 0xf800);
    next_frame();
    CHECK(target.line[2][2] == 0xff0000);

    /* 16M colours are always 512x480. */
    setup();
    crtc(0x00, 0x00a6);
    crtc(0x02, 0x007f);
    crtc(0x10, 0x020b);
    crtc(0x12, 0x01df);
    crtc(0x36, 0x5084);
    bus_writeb(0xc0000, 0x12);
    bus_writeb(0xc0001, 0x80);
    bus_writeb(0xc0002, 0xe4);
    next_frame();
    CHECK((monitor.mon_xsize == 512) && (monitor.mon_ysize == 480));
    CHECK(target.line[0][0] == 0x1280e4);

    /* Windows 95 takes 5:5:5, Windows 3.1 5:6:5. */
    setup();
    depth16();
    fill(0, 0, 1, 1, 0x7c01);
    next_frame();
    CHECK(target.line[0][0] == 0x7b8208);
    io_out(reg(0x18, 1), 2);
    io_out(reg(0x18, 0), 0x30);
    io_out(reg(0x18, 1), 0);
    next_frame();
    CHECK(target.line[0][0] == 0xff0008);

    /* The hardware cursor at (0, 0), all foreground. */
    setup();
    io_out(reg(0x18, 1), 1);
    io_out(reg(0x18, 0), 0);
    io_out(reg(0x1a, 0), 0xaa);
    io_out(reg(0x1a, 0), 0xbb);
    io_out(reg(0x1a, 0), 0xcc);
    io_out(reg(0x18, 1), 2);
    for (int i = 0; i < 256; i++)
        io_out(reg(0x19, 0), (i < 128) ? 0xff : 0x00);
    io_out(reg(0x18, 1), 3);
    io_out(reg(0x18, 0), 32);
    io_out(reg(0x1a, 0), 0);
    io_out(reg(0x1b, 0), 32);
    io_out(reg(0x19, 0), 0);
    io_out(reg(0x18, 1), 0);
    next_frame();
    CHECK(target.line[0][0] == 0xaabbcc);
    CHECK(target.line[31][31] == 0xaabbcc);
    CHECK(target.line[32][0] == 0);

    /* The same corner with a 64x64 cursor, a page of its planes at a time. */
    for (int page = 0; page < 4; page++) {
        io_out(reg(0x18, 1), 2);
        io_out(reg(0x1b, 0), 0x04 | page);
        io_out(reg(0x18, 1), 0);
        io_out(reg(0x18, 0), 0);
        io_out(reg(0x18, 1), 2);
        for (int i = 0; i < 256; i++)
            io_out(reg(0x19, 0), (page < 2) ? 0xff : 0x00);
    }
    io_out(reg(0x18, 1), 3);
    io_out(reg(0x18, 0), 64);
    io_out(reg(0x1b, 0), 64);
    io_out(reg(0x18, 1), 0);
    next_frame();
    CHECK(target.line[63][63] == 0xaabbcc);
    CHECK(target.line[64][0] == 0);
    io_out(reg(0x18, 1), 2);
    io_out(reg(0x1b, 0), 0);
    io_out(reg(0x18, 1), 0);

    /* The RAMDAC's command registers are apart from its palette and mask. */
    palette(0, 1, 2, 3);
    io_out(reg(0x18, 0), 0);
    io_out(reg(0x18, 1), 2);
    io_out(reg(0x1a, 0), 0x32);
    CHECK(io_in(reg(0x1a, 0)) == 0x32);
    io_out(reg(0x18, 1), 1);
    io_out(reg(0x1b, 0), 0x82);
    CHECK(io_in(reg(0x1b, 0)) == 0x82);
    io_out(reg(0x18, 1), 0);
    CHECK(io_in(reg(0x1b, 0)) == 0xff);
    next_frame();
    CHECK(target.line[100][100] == 0x010203);
    io_out(reg(0x18, 1), 2);
    io_out(reg(0x1a, 0), 0x30);
    io_out(reg(0x18, 1), 0);
    next_frame();
    CHECK(target.line[0][0] == 0x010203);

    /* Vertical blank is visible in CRTC register 3Fh. */
    io_out(reg(0x1e, 0), 0x3f);
    CHECK(io_inw(reg(0x1f, 0)) & 0x0400);
    ga1280a_poll(ga);
    CHECK(!(io_inw(reg(0x1f, 0)) & 0x0400));

    ga1280a_reset(ga);
    CHECK(output_override == 0);
    CHECK(!mapping_at(0xc0000));
}

int
main(void)
{
    target.w   = 2048;
    target.h   = 2112;
    target.dat = calloc(2048 * 2112, sizeof(uint32_t));
    for (int i = 0; i < 2112; i++)
        target.line[i] = &target.dat[i * 2048];

    video_bus_reset();
    ga = ga1280a_init(&pc98_iodata_ga1280a_device);
    test_probe();
    test_windows();
    test_plane_sharing();
    test_register_window();
    test_accelerator();
    test_display();
    ga1280a_close(ga);
    free(target.dat);
    printf("GA-1280A: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
