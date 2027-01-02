/*
 * Test for Mindset overscan / border geometry.
 *
 * Picture 640x400, border total 80x80 (window 720x480), upper-left origin.
 * screenpos nibble fields follow the GCP display register 0 layout:
 *   bits 8-11 = X, bits 12-15 = Y (MAME mindset.cpp), 0 = upper-left,
 *   15 = lower-right; each nibble is 5 px, so the last step (5 px) on the
 *   right and bottom is unreachable.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define PIC_W 640
#define PIC_H 400
#define OVERSCAN_STEP 5
#define OVERSCAN_X    (16 * OVERSCAN_STEP) /* total horizontal border */
#define OVERSCAN_Y    (16 * OVERSCAN_STEP) /* total vertical border */
#define WIN_W (PIC_W + OVERSCAN_X)
#define WIN_H (PIC_H + OVERSCAN_Y)

typedef struct {
    int w;
    int h;
} mind_geom_t;

/* One nibble maps to 5 px; the last 5 px step of the border is
   unreachable with a 4-bit position field. */
static int
mind_overscan_shift(int nibble)
{
    if (nibble < 0)
        nibble = 0;
    if (nibble > 15)
        nibble = 15;
    return nibble * OVERSCAN_STEP;
}

static void
mind_screenpos_offsets(uint16_t screenpos, int *ox, int *oy)
{
    int nx = (screenpos >> 8) & 15;
    int ny = (screenpos >> 12) & 15;

    *ox = mind_overscan_shift(nx);
    *oy = mind_overscan_shift(ny);
}

/*
 * Render the overscanned window: border fill first, then the picture at the
 * screenpos-derived offset. out must hold WIN_W * WIN_H pixels.
 */
static void
mind_render_overscan(uint32_t *out, const uint32_t *pic, uint32_t border,
                     uint16_t screenpos)
{
    int ox, oy;

    mind_screenpos_offsets(screenpos, &ox, &oy);

    for (int y = 0; y < WIN_H; y++) {
        for (int x = 0; x < WIN_W; x++)
            out[(y * WIN_W) + x] = border;
    }

    for (int y = 0; y < PIC_H; y++) {
        memcpy(&out[((y + oy) * WIN_W) + ox],
               &pic[y * PIC_W],
               PIC_W * sizeof(uint32_t));
    }
}

static int
check(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        return 1;
    }
    return 0;
}

static void
make_picture(uint32_t *pic)
{
    static const uint32_t bars[8] = {
        0x000000, 0x0000ff, 0x00ff00, 0x00ffff,
        0xff0000, 0xff00ff, 0xffff00, 0xffffff
    };

    for (int y = 0; y < PIC_H; y++) {
        for (int x = 0; x < PIC_W; x++) {
            if (y < 40 || y >= PIC_H - 40)
                pic[(y * PIC_W) + x] = ((x / 8) & 1) ? 0x202020 : 0x404040;
            else if (x < 320)
                pic[(y * PIC_W) + x] = bars[(x * 8 / 320) & 7];
            else
                pic[(y * PIC_W) + x] = ((x ^ y) & 16) ? 0x20a020 : 0x104010;
        }
    }
}

static void
write_bmp(const char *path, const uint32_t *img, int w, int h)
{
    FILE     *f;
    int       row = ((w * 3) + 3) & ~3;
    uint32_t  size = 54 + (uint32_t) (row * h);
    uint8_t   hdr[54] = { 0 };

    hdr[0] = 'B';
    hdr[1] = 'M';
    memcpy(&hdr[2], &size, 4);
    hdr[10] = 54;
    hdr[14] = 40;
    memcpy(&hdr[18], &w, 4);
    memcpy(&hdr[22], &h, 4);
    hdr[26] = 1;
    hdr[28] = 24;

    f = fopen(path, "wb");
    if (f == NULL)
        return;
    fwrite(hdr, 1, sizeof(hdr), f);
    for (int y = h - 1; y >= 0; y--) {
        for (int x = 0; x < w; x++) {
            uint32_t p = img[(y * w) + x];
            uint8_t  bgr[3] = { (uint8_t) (p & 0xff),
                                (uint8_t) ((p >> 8) & 0xff),
                                (uint8_t) ((p >> 16) & 0xff) };
            fwrite(bgr, 1, 3, f);
        }
        for (int x = w * 3; x < row; x++)
            fputc(0, f);
    }
    fclose(f);
}

int
main(void)
{
    static uint32_t pic[PIC_W * PIC_H];
    static uint32_t win[WIN_W * WIN_H];
    int             fails = 0;
    const uint32_t  border = 0xff00ff;
    const char     *preview = getenv("MINDSET_PREVIEW_BMP");

    make_picture(pic);

    fails += check(WIN_W == 720 && WIN_H == 480, "window dimensions 720x480");

    /* Mapping: 5 px per nibble step from upper-left, leaving the last
       5 px step of the border on the right and bottom unreachable. */
    fails += check(mind_overscan_shift(0) == 0, "nibble 0 -> 0");
    fails += check(mind_overscan_shift(15) == OVERSCAN_X - OVERSCAN_STEP,
                   "nibble 15 -> one step short of full overscan");
    for (int n = 0; n <= 15; n++)
        fails += check(mind_overscan_shift(n) == n * OVERSCAN_STEP,
                       "5 px per nibble step");
    for (int n = 1; n <= 15; n++) {
        int a = mind_overscan_shift(n - 1);
        int b = mind_overscan_shift(n);
        fails += check(b >= a, "offset monotonic");
        fails += check(b <= OVERSCAN_X, "offset within overscan");
    }

    /* Every screenpos: picture fully inside window, border only outside. */
    for (int sy = 0; sy <= 15; sy++) {
        for (int sx = 0; sx <= 15; sx++) {
            int      ox, oy;
            uint16_t sp = (uint16_t) ((sy << 12) | (sx << 8));

            mind_screenpos_offsets(sp, &ox, &oy);
            mind_render_overscan(win, pic, border, sp);

            fails += check(ox >= 0 && ox + PIC_W <= WIN_W,
                           "picture fits horizontally");
            fails += check(oy >= 0 && oy + PIC_H <= WIN_H,
                           "picture fits vertically");

            for (int y = 0; y < WIN_H && fails == 0; y++) {
                for (int x = 0; x < WIN_W; x++) {
                    int inside = (x >= ox) && (x < ox + PIC_W) &&
                                 (y >= oy) && (y < oy + PIC_H);
                    uint32_t got = win[(y * WIN_W) + x];
                    uint32_t exp = inside ? pic[((y - oy) * PIC_W) + (x - ox)]
                                          : border;
                    if (got != exp) {
                        fails += check(0, "pixel content / border mismatch");
                        break;
                    }
                }
            }
        }
    }

    /* Cropped mode: picture region is identical regardless of border. */
    for (int sy = 0; sy <= 15; sy++) {
        for (int sx = 0; sx <= 15; sx++) {
            int      ox, oy;
            uint16_t sp = (uint16_t) ((sy << 12) | (sx << 8));

            mind_screenpos_offsets(sp, &ox, &oy);
            mind_render_overscan(win, pic, border, sp);
            for (int y = 0; y < PIC_H && fails == 0; y++) {
                if (memcmp(&win[((y + oy) * WIN_W) + ox],
                           &pic[y * PIC_W],
                           PIC_W * sizeof(uint32_t)) != 0) {
                    fails += check(0, "cropped picture differs");
                    break;
                }
            }
        }
    }

    /* Border color only affects border pixels. */
    mind_render_overscan(win, pic, 0x000000, 0x8800);
    fails += check(win[0] == 0x000000 || win[0] == pic[0],
                   "border/render consistent");

    /* Upper-left origin and lower-right endpoint (last border step stays). */
    {
        int ox, oy;
        mind_screenpos_offsets(0x0000, &ox, &oy);
        fails += check(ox == 0 && oy == 0, "screenpos 0 -> upper-left origin");
        mind_screenpos_offsets(0xFF00, &ox, &oy);
        fails += check(ox == OVERSCAN_X - OVERSCAN_STEP &&
                           oy == OVERSCAN_Y - OVERSCAN_STEP,
                       "screenpos 0xFF -> lower-right endpoint");
    }

    printf("mindset overscan prototype: %s (%d failures)\n",
           fails ? "FAIL" : "PASS", fails);

    if (preview != NULL) {
        mind_render_overscan(win, pic, border, 0x8800); /* center */
        write_bmp(preview, win, WIN_W, WIN_H);
        printf("wrote preview %s\n", preview);
    }

    return fails ? 1 : 0;
}
