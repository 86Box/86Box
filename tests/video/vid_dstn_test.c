/* Standalone DSTN link, addressing and optical regression tests. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vid_dstn.h"

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); } } while (0)

enum { W = 8, H = 600 };
static uint32_t  pixels[H + 1][W + 1];
static uint32_t *lines[H + 1];

static void
fill(unsigned height, uint32_t rgb)
{
    for (unsigned y = 0; y < height; y++)
        for (unsigned x = 0; x < W; x++)
            pixels[y][x] = rgb;
}

static void
check_bus(void *priv, unsigned row, int flm, int wf, const dstn_clock_t *data, unsigned clocks)
{
    unsigned *count = priv;
    CHECK(row == *count % 2);
    CHECK(flm == (row == 0));
    CHECK(wf == (int) ((*count / 2) % 2));
    CHECK(clocks == 3);
    /* Top first line red (100...), bottom blue (001...). */
    unsigned upper = row ? 0x000000 : 0x924924;
    unsigned lower = row ? 0xffffff : 0x249249;
    for (unsigned i = 0; i < clocks; i++) {
        CHECK(data[i].ud == ((upper >> (16 - 8 * i)) & 255));
        CHECK(data[i].ld == ((lower >> (16 - 8 * i)) & 255));
    }
    (*count)++;
}

static void
test_link(void)
{
    unsigned count = 0;
    dstn_t *p = dstn_create(W, 4, &dstn_380d_profile);
    CHECK(p);
    for (unsigned x = 0; x < W; x++) {
        pixels[0][x] = 0xff0000;
        pixels[1][x] = 0;
        pixels[2][x] = 0xff;
        pixels[3][x] = 0xffffff;
    }
    dstn_render(p, lines, 25000, check_bus, &count);
    CHECK(count == 6);
    CHECK((pixels[0][0] >> 16 & 255) > (pixels[0][0] & 255));
    CHECK((pixels[2][0] >> 16 & 255) < (pixels[2][0] & 255));
    CHECK(pixels[3][W] == 0x12345678 && pixels[4][0] == 0x12345678);
    dstn_destroy(p);
}

static void
count_frc(void *priv, unsigned row, int flm, int wf, const dstn_clock_t *data, unsigned clocks)
{
    int (*n)[2] = priv;
    CHECK(!row && flm && clocks == 3);
    n[0][wf] += data[0].ud >> 7;
    n[1][wf] += data[0].ld >> 7;
}

static void
test_frc(void)
{
    int n[2][2] = { { 0 } };
    dstn_t *p = dstn_create(W, 2, &dstn_380d_profile);
    CHECK(p);
    for (int i = 0; i < 128; i++) {
        fill(2, 0x404040);
        pixels[1][0] = 0xc0c0c0;
        dstn_render(p, lines, 8334, count_frc, n);
    }
    CHECK(n[0][0] == 17 && n[1][0] == 49);
    CHECK(n[0][0] == n[0][1] && n[1][0] == n[1][1]);
    dstn_destroy(p);
}

static int
step(dstn_t *p, unsigned rgb, unsigned us)
{
    fill(4, rgb);
    dstn_render(p, lines, us, NULL, NULL);
    return pixels[1][0] & 255;
}

static void
test_time(void)
{
    dstn_t *p = dstn_create(W, 4, &dstn_380d_profile);
    CHECK(p);
    int black = step(p, 0, 0);
    CHECK(step(p, 0xffffff, 8333) == black);
    CHECK(step(p, 0xffffff, 1) > black);
    dstn_reset(p);
    int white = step(p, 0xffffff, 100000);
    dstn_reset(p);
    for (int i = 0; i < 9; i++)
        step(p, 0xffffff, 10000);
    CHECK(step(p, 0xffffff, 10000) == white);
    for (int i = 0; i < 20; i++)
        step(p, 0xffffff, 50000);
    int bright = step(p, 0xffffff, 50000);
    int trail  = step(p, 0, 50000);
    for (int i = 0; i < 20; i++)
        step(p, 0, 50000);
    int dark = step(p, 0, 50000);
    int rise = step(p, 0xffffff, 50000);
    CHECK(dark > 0 && dark < trail && trail < bright && bright < 255);
    CHECK(rise > dark && rise < bright);
    dstn_destroy(p);
}

static void
test_controls(void)
{
    dstn_t *p = dstn_create(W, 4, &dstn_380d_profile);
    CHECK(p);
    /* A rail change cannot affect transmitted light before a field runs. */
    int black = step(p, 0, 0);
    dstn_set_controls(p, 50, 0);
    CHECK(step(p, 0, 0) == black);
    dstn_set_controls(p, 50, 100);
    CHECK(step(p, 0, 0) == black);
    dstn_set_controls(p, 50, 50);
    int white = step(p, 0xffffff, 1500000);
    dstn_set_controls(p, 50, 0);
    CHECK(step(p, 0, 0) == white);
    dstn_set_controls(p, 50, 100);
    CHECK(step(p, 0, 0) == white);
    dstn_set_controls(p, 50, 50);
    int trail = step(p, 0, 33334);
    CHECK(trail > black && trail < white);
    dstn_set_controls(p, 0, 50);
    int dim = step(p, 0, 0);
    dstn_set_controls(p, -10, 50);
    CHECK(dim < trail && step(p, 0, 0) == dim);
    dstn_set_controls(p, 100, 50);
    int bright = step(p, 0, 0);
    dstn_set_controls(p, 120, 50);
    CHECK(bright > trail && step(p, 0, 0) == bright);
    dstn_set_controls(p, 50, 50);
    CHECK(step(p, 0, 0) == trail);
    dstn_destroy(p);
}

static void
test_drive(void)
{
    int rise[3], trail[3], shadow[3];
    dstn_t *p = dstn_create(W, H, &dstn_380d_profile);
    CHECK(p);
    for (int i = 0; i < 3; i++) {
        /* Start from identical states, apply the trim for six fields,
           then read at neutral without clocking another field. A change
           to the display lookup alone cannot pass this test. */
        for (int on = 0; on <= 1; on++) {
            dstn_reset(p);
            dstn_set_controls(p, 50, 50);
            fill(H, on ? 0 : 0xffffff);
            dstn_render(p, lines, 1500000, NULL, NULL);
            dstn_set_controls(p, 50, i * 50);
            fill(H, on ? 0xffffff : 0);
            dstn_render(p, lines, 50000, NULL, NULL);
            dstn_set_controls(p, 50, 50);
            dstn_render(p, lines, 0, NULL, NULL);
            if (on)
                rise[i] = pixels[20][1] & 255;
            else
                trail[i] = pixels[20][1] & 255;
        }

        /* Load the upper bank with a switching column. The observed
           pixels on row 20 both request white throughout the scan. */
        dstn_set_controls(p, 50, i * 50);
        fill(H, 0xffffff);
        for (unsigned y = 1; y < H / 2; y += 2)
            pixels[y][0] = 0;
        dstn_render(p, lines, 2000000, NULL, NULL);
        dstn_set_controls(p, 50, 50);
        dstn_render(p, lines, 0, NULL, NULL);
        shadow[i] = (int) (pixels[20][1] & 255) - (int) (pixels[20][0] & 255);
        CHECK(pixels[H / 2 + 20][0] == pixels[H / 2 + 20][1]);
    }
    CHECK(rise[0] < rise[1] && rise[1] < rise[2]);
    CHECK(trail[0] < trail[1] && trail[1] < trail[2]);
    CHECK(shadow[0] > shadow[1] && shadow[1] > shadow[2] && shadow[2] > 0);
    dstn_destroy(p);
}

static void
test_crosstalk(void)
{
    dstn_profile_t profile = dstn_380d_profile;
    profile.row_coupling = 0;
    dstn_t *p = dstn_create(W, H, &profile);
    CHECK(p);
    for (int i = 0; i < 12; i++) {
        fill(H, 0xffffff);
        for (int y = 1; y < H / 2; y += 2)
            pixels[y][0] = 0;
        dstn_render(p, lines, 50000, NULL, NULL);
    }
    /* Same white target on row 20, different column switching losses. */
    CHECK((pixels[20][0] & 255) + 5 < (pixels[20][1] & 255));
    for (int y = H / 2; y < H; y++)
        CHECK(pixels[y][0] == pixels[y][1]);
    dstn_destroy(p);

    profile.column_rc_us = 0;
    profile.row_coupling = 0.08;
    p = dstn_create(W, 4, &profile);
    CHECK(p);
    for (int i = 0; i < 12; i++) {
        fill(4, 0xffffff);
        for (int x = 1; x < W; x++)
            pixels[0][x] = 0;
        dstn_render(p, lines, 50000, NULL, NULL);
    }
    CHECK((pixels[1][0] & 255) < (pixels[3][0] & 255));
    dstn_destroy(p);
}

static void
observe(void *priv, unsigned row, int flm, int wf, const dstn_clock_t *data, unsigned clocks)
{
    unsigned *fields = priv;
    if (flm)
        (*fields)++;
    CHECK(wf == (int) (((*fields - 1) ^ ((*fields - 1) >> 6)) & 1));
    CHECK(clocks == 24);
    if (*fields <= 2) {
        /* Fig. 7, 32/64 duty, 4x2 blocks. Half the line starts on. */
        int on = ((row >> 1) ^ *fields) & 1;
        CHECK(data[0].ud == (on ? 0xff : 0));
        CHECK(data[1].ud == (on ? 0xf0 : 0x0f));
        CHECK(data[2].ud == (on ? 0 : 0xff));
    }
}

static void
test_reference(void)
{
    uint32_t  a[32][64], b[32][64];
    uint32_t *ar[32], *br[32];
    dstn_t *serial = dstn_create(64, 32, &dstn_380d_profile);
    dstn_t *fast   = dstn_create(64, 32, &dstn_380d_profile);
    unsigned fields = 0;
    CHECK(serial && fast);
    for (unsigned f = 0; f < 64; f++) {
        for (unsigned y = 0; y < 32; y++) {
            ar[y] = a[y];
            br[y] = b[y];
            for (unsigned x = 0; x < 64; x++) {
                unsigned v = x + (y % 8) * 64 + f * 512;
                a[y][x] = b[y][x] = f ? v * 0x9e3779b9u : 0x7c7c7c;
            }
        }
        dstn_render(serial, ar, 16667, observe, &fields);
        dstn_render(fast, br, 16667, NULL, NULL);
        CHECK(!memcmp(a, b, sizeof(a)));
    }
    CHECK(fields == 128);
    dstn_destroy(serial);
    dstn_destroy(fast);
}

static void
ignore_latch(void *priv, unsigned row, int flm, int wf, const dstn_clock_t *data, unsigned clocks)
{
    (void) priv;
    (void) row;
    (void) flm;
    (void) wf;
    (void) data;
    (void) clocks;
}

/* Alternating repeats and unique lines exercise row reuse after the
   source has changed but optical trails are still present. Odd field
   counts move a polarity boundary into the middle of a pair. */
static void
test_variable_fields(void)
{
    enum { WIDTH = 96, HEIGHT = 82 };
    uint32_t a[HEIGHT][WIDTH + 1], b[HEIGHT][WIDTH + 1];
    uint32_t *ar[HEIGHT], *br[HEIGHT];
    dstn_t *serial = dstn_create(WIDTH, HEIGHT, &dstn_380d_profile);
    dstn_t *fast = dstn_create(WIDTH, HEIGHT, &dstn_380d_profile);
    const unsigned times[] = { 8334, 16667, 25000, 0, 16667, 41667, 4166 };
    CHECK(serial && fast);
    for (unsigned f = 0; f < 160; f++) {
        int contrast = (f * 13) % 101;
        dstn_set_controls(serial, 50, contrast);
        dstn_set_controls(fast, 50, contrast);
        if (f == 91) {
            dstn_reset(serial);
            dstn_reset(fast);
        }
        for (unsigned y = 0; y < HEIGHT; y++) {
            ar[y] = a[y];
            br[y] = b[y];
            for (unsigned x = 0; x < WIDTH; x++) {
                unsigned k = (f % 23 < 6 || y == f % HEIGHT) ? y : y % 8;
                a[y][x] = b[y][x] = (x + 107 * k + 257 * f) * 0x9e3779b9u;
            }
            a[y][WIDTH] = b[y][WIDTH] = 0x12345678;
        }
        unsigned us = times[f % (sizeof(times) / sizeof(times[0]))];
        dstn_render(serial, ar, us, ignore_latch, NULL);
        dstn_render(fast, br, us, f % 29 == 17 ? ignore_latch : NULL, NULL);
        CHECK(!memcmp(a, b, sizeof(a)));
        for (unsigned y = 0; y < HEIGHT; y++)
            CHECK(b[y][WIDTH] == 0x12345678);
    }
    dstn_destroy(serial);
    dstn_destroy(fast);
}

static double
luminance(int code)
{
    return pow((code / 255.0 + 0.055) / 1.055, 2.4);
}

static void
test_profile(void)
{
    dstn_t *p = dstn_create(W, 4, &dstn_380d_profile);
    CHECK(p);
    double black = luminance(step(p, 0, 0));
    double white = luminance(step(p, 0xffffff, 1500000));
    CHECK(fabs(white / black - 30) < 1.0);
    for (int rise = 0; rise < 2; rise++) {
        int start = -1;
        int end = -1;
        for (int i = 0; i < 180; i++) {
            double y = luminance(step(p, rise ? 0xffffff : 0, 8334));
            double f = (y - black) / (white - black);
            if (!rise)
                f = 1 - f;
            if (start < 0 && f >= 0.1)
                start = i;
            if (end < 0 && f >= 0.9)
                end = i;
        }
        CHECK(start >= 0 && end > start);
        double ms = 1000.0 * (end - start) / dstn_380d_profile.scan_hz;
        CHECK(fabs(ms - (rise ? dstn_380d_profile.rise_ms : dstn_380d_profile.fall_ms)) <= 9);
    }
    dstn_destroy(p);
}

int
main(void)
{
    CHECK(!dstn_create(7, 2, &dstn_380d_profile));
    CHECK(!dstn_create(8, 3, &dstn_380d_profile));
    CHECK(!dstn_create(8, 2, NULL));
    dstn_destroy(NULL);
    for (unsigned y = 0; y <= H; y++) {
        lines[y] = pixels[y];
        for (unsigned x = 0; x <= W; x++)
            pixels[y][x] = 0x12345678;
    }
    test_link();
    test_frc();
    test_profile();
    test_reference();
    test_variable_fields();
    test_time();
    test_controls();
    test_drive();
    test_crosstalk();
    puts("DSTN tests passed");
    return 0;
}
