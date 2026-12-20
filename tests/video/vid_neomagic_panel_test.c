/* Run the real panel hook with a synchronous in-memory monitor. */
#include <stdio.h>
#include "../../src/video/vid_neomagic.c"

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); } } while (0)

uint64_t tsc, TIMER_USEC = 1ULL << 32;
uint128_t timer_cb_ts;
int timer_cb_active;

static neomagic_t dev;
static monitor_t monitor;
static bitmap_t source;
static uint32_t white[16][16];
static int waits, blits;

bitmap_t *
create_bitmap(int w, int h)
{
    bitmap_t *b = calloc(1, sizeof(*b));
    CHECK(b && w == 641 && h == 481);
    b->w = w;
    b->h = h;
    b->dat = calloc((size_t) w * h, sizeof(uint32_t));
    CHECK(b->dat);
    for (int y = 0; y < h; y++)
        b->line[y] = b->dat + w * y;
    return b;
}

uint8_t
video_force_resize_get_monitor(monitor_t *m)
{
    CHECK(m == &monitor);
    return 0;
}

void
video_force_resize_set_monitor(uint8_t value, monitor_t *m)
{
    CHECK(m == &monitor && !value);
}

void
set_screen_size_monitor(int w, int h, monitor_t *m)
{
    CHECK(m == &monitor && w == 640 && h == 480);
}

void
video_wait_for_blit_monitor(monitor_t *m)
{
    CHECK(m->target_buffer == ((waits & 1) ? dev.panel_buf : &source));
    waits++;
}

void
video_blit_memtoscreen_monitor(int x, int y, int w, int h, monitor_t *m)
{
    CHECK(waits == 2 * blits + 1);
    CHECK(m->target_buffer == dev.panel_buf && x == 0 && y == 0 && w == 640 && h == 480);
    blits++;
}

static unsigned
blit(void)
{
    tsc += 16667;
    CHECK(neomagic_panel_blit(&dev.svga, 0, 0, 16, 16));
    CHECK(monitor.target_buffer == &source && waits == 2 * blits);
    CHECK(white[8][8] == 0xffffffffu);
    return dev.panel_buf->line[240][320] & 255;
}

static void
test_copy(void)
{
    bitmap_t *dst = dev.panel_buf;
    for (unsigned y = 0; y < 16; y++)
        for (unsigned x = 0; x < 16; x++)
            white[y][x] = 1 + x + 16 * y;
    dst->line[0][16] = 0x12345678;
    dev.svga.gdcreg[6] = 1;
    neomagic_panel_copy(&dev.svga, &source, dst, 0, 0, 16, 16, 16, 16);
    CHECK(dst->line[0][0] == 1 && dst->line[15][15] == 256);
    CHECK(dst->line[0][16] == 0x12345678);
    neomagic_panel_copy(&dev.svga, &source, dst, 0, 0, 7, 5, 16, 16);
    CHECK(dst->line[15][15] == white[4][6]);
    CHECK(dst->line[8][7] == white[2][3]);
    dev.panel_scaling = 0;
    neomagic_panel_copy(&dev.svga, &source, dst, -2, -1, 8, 8, 16, 16);
    CHECK(!dst->line[4][6] && !dst->line[5][5] && dst->line[5][6] == 1);
    CHECK(dst->line[11][11] == white[6][5] && !dst->line[11][12] && !dst->line[12][11]);
    neomagic_panel_copy(&dev.svga, &source, dst, 1, 1, 15, 15, 8, 8);
    CHECK(dst->line[0][0] == white[1][1] && dst->line[7][7] == white[8][8]);
    dev.svga.scrblank = 1;
    neomagic_panel_copy(&dev.svga, &source, dst, 0, 0, 16, 16, 16, 16);
    CHECK(!dst->line[0][0] && !dst->line[15][15] && dst->line[0][16] == 0x12345678);
}

int
main(void)
{
    for (int id = 0; id < 8; id++) {
        dstn_t *panel = neomagic_dstn_create(id);
        CHECK(!!panel == (id == 1 || id == 3 || id == 4 || id == 7));
        dstn_destroy(panel);
    }
    dev.svga.priv = &dev;
    dev.svga.monitor = &monitor;
    monitor.target_buffer = &source;
    dev.panel_id = 4;
    dev.gr[0x20] = 2;
    memset(white, 255, sizeof(white));
    for (int y = 0; y < 16; y++)
        source.line[y] = white[y];
    CHECK(!neomagic_panel_blit(&dev.svga, 0, 0, 16, 16));
    CHECK(!dev.panel_buf);
    dev.dstn = neomagic_dstn_create(dev.panel_id);
    atomic_init(&dev.panel_controls, neomagic_controls(50, 50));
    CHECK(neomagic_controls(-10, 105) == neomagic_controls(0, 100));
    unsigned first = blit();
    CHECK(first > (dev.panel_buf->line[0][0] & 255));
    for (int i = 0; i < 10; i++)
        blit();
    unsigned bright = blit();
    CHECK(bright > first);
    dev.svga.scrblank = 1;
    unsigned fading = blit();
    CHECK(fading < bright && fading > first);
    dev.svga.scrblank = 0;
    dev.svga.dpms = 1;
    CHECK(blit() < fading);
    dev.gr[0x20] = 1;
    neomagic_output_update(&dev);
    CHECK(!neomagic_panel_blit(&dev.svga, 0, 0, 16, 16));
    CHECK(!dev.panel_tsc && monitor.target_buffer == &source);
    dev.gr[0x20] = 2;
    neomagic_output_update(&dev);
    CHECK(blit() == first);
    atomic_store(&dev.panel_controls, neomagic_controls(0, 50));
    unsigned dim = blit();
    atomic_store(&dev.panel_controls, neomagic_controls(100, 50));
    CHECK(blit() > dim);
    atomic_store(&dev.panel_controls, neomagic_controls(50, 50));
    dev.panel_scaling = 1;
    CHECK(blit() > first && (dev.panel_buf->line[0][0] & 255) > 10);
    dstn_destroy(dev.dstn);
    dev.dstn = NULL;
    CHECK(blit() == 255 && dev.panel_buf->line[0][0] == 0xffffffffu);
    test_copy();
    free(dev.panel_buf->dat);
    free(dev.panel_buf);
    puts("NeoMagic panel tests passed");
    return 0;
}
