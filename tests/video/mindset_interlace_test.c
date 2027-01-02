/*
 * Test for Mindset interlaced field rendering.
 *
 * 200-line modes with interlaced sync (control word bit7) write source row
 * n to scan line 2*n + field; 400-line modes (bit11) write source row n on
 * its own line when n's parity is the current field. Each field keeps the
 * other field's active lines and refreshes the border.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define PIC_W      640
#define PIC_H      400
#define BORDER_W   80
#define BORDER_H   80
#define WIN_W      (PIC_W + BORDER_W)
#define WIN_H      (PIC_H + BORDER_H)

static uint8_t frame[WIN_W * WIN_H];
static uint8_t src400[PIC_H][PIC_W];
static uint8_t src200[200][PIC_W];

static int
check(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        return 1;
    }
    return 0;
}

static int
is_interlaced(uint16_t dispctrl, int ibm)
{
    if (ibm)
        return (dispctrl & 0x0080) != 0;
    return (dispctrl & 0x0080) != 0 || (dispctrl & 0x0800) != 0;
}

static void
clear_frame(int interlaced, int field, int ox, int oy, uint8_t border)
{
    if (!interlaced) {
        memset(frame, border, sizeof(frame));
        return;
    }
    for (int y = 0; y < WIN_H; y++) {
        uint8_t *row = frame + (y * WIN_W);
        if (y < oy || y >= (oy + PIC_H) || (((y - oy) & 1) == field)) {
            memset(row, border, WIN_W);
        } else {
            memset(row, border, ox);
            memset(row + ox + PIC_W, border, WIN_W - (ox + PIC_W));
        }
    }
}

static void
render_native_200(int interlaced, int field, int ox, int oy)
{
    for (int row = 0; row < 200; row++) {
        int out = (2 * row) + (interlaced ? field : 0);
        memcpy(&frame[(oy + out) * WIN_W + ox], src200[row], PIC_W);
        if (!interlaced)
            memcpy(&frame[(oy + out + 1) * WIN_W + ox], src200[row], PIC_W);
    }
}

static void
render_native_400(int field, int ox, int oy)
{
    for (int row = 0; row < 400; row++) {
        if ((row & 1) != field)
            continue;
        memcpy(&frame[(oy + row) * WIN_W + ox], src400[row], PIC_W);
    }
}

static void
make_sources(void)
{
    for (int y = 0; y < 400; y++)
        for (int x = 0; x < PIC_W; x++)
            src400[y][x] = (uint8_t) (((y * 3) + x) & 0xff);
    for (int y = 0; y < 200; y++)
        for (int x = 0; x < PIC_W; x++)
            src200[y][x] = (uint8_t) (((y * 5) + x + 0x40) & 0xff);
}

int
main(void)
{
    const int     ox = 15, oy = 10;
    const uint8_t border = 0xee;
    int           fails  = 0;

    make_sources();

    fails += check(is_interlaced(0x0000, 0) == 0, "non-interlaced native");
    fails += check(is_interlaced(0x0080, 0) == 1, "bit7 interlaced sync");
    fails += check(is_interlaced(0x0800, 0) == 1, "bit11 400-line interlace");
    fails += check(is_interlaced(0x0000, 1) == 0, "non-interlaced IBM");
    fails += check(is_interlaced(0x0080, 1) == 1, "bit7 IBM");
    fails += check(is_interlaced(0x0800, 1) == 0, "IBM bit11 ignored");

    /* 200-line mode without interlaced sync: both lines of each pair are
       drawn every frame, and clearing touches the entire window. */
    memset(frame, 0x11, sizeof(frame));
    clear_frame(0, 0, ox, oy, border);
    render_native_200(0, 0, ox, oy);
    for (int y = 0; y < WIN_H; y++) {
        for (int x = 0; x < WIN_W; x++) {
            int inside = (x >= ox) && (x < ox + PIC_W) &&
                         (y >= oy) && (y < oy + PIC_H);
            uint8_t exp = border;
            if (inside) {
                int r = y - oy;
                int n = r / 2;
                exp = src200[n][x - ox];
            }
            if (frame[y * WIN_W + x] != exp) {
                fails += check(0, "non-interlaced row/field content");
                goto done_noninter;
            }
        }
    }
done_noninter:

    /* 200-line mode + bit7: each field writes only its parity row of every
       pair and preserves the other field's active rows. */
    for (int y = 0; y < PIC_H; y++)
        memset(&frame[(oy + y) * WIN_W + ox], 0x77, PIC_W); /* sentinel */
    clear_frame(1, 0, ox, oy, border);
    render_native_200(1, 0, ox, oy);
    for (int n = 0; n < 200; n++) {
        if (memcmp(&frame[(oy + 2 * n) * WIN_W + ox], src200[n], PIC_W) != 0) {
            fails += check(0, "200-line even field row");
            break;
        }
        /* spot-check the odd (other-field) line is untouched */
        if (frame[(oy + 2 * n + 1) * WIN_W + ox] != 0x77) {
            fails += check(0, "200-line odd field should be preserved");
            break;
        }
    }
    clear_frame(1, 1, ox, oy, border);
    render_native_200(1, 1, ox, oy);
    for (int y = 0; y < PIC_H; y++) {
        if (memcmp(&frame[(oy + y) * WIN_W + ox], src200[y / 2], PIC_W) != 0) {
            fails += check(0, "200-line two-field result");
            break;
        }
    }
    /* Border pixels remain border even in the preserved rows. */
    fails += check(frame[0] == border && frame[WIN_W * (WIN_H - 1) + WIN_W - 1] == border,
                   "200-line border");
    fails += check(frame[(oy + PIC_H - 1) * WIN_W] == border,
                   "200-line left border of preserved row");

    /* 400-line interlaced mode: even field writes even source rows to even
       scan lines, odd field writes odd source rows; other rows persist. */
    for (int y = 0; y < PIC_H; y++)
        memset(&frame[(oy + y) * WIN_W + ox], 0x88, PIC_W); /* sentinel */
    clear_frame(1, 0, ox, oy, border);
    render_native_400(0, ox, oy);
    for (int y = 0; y < PIC_H; y++) {
        if ((y & 1) == 0) {
            if (memcmp(&frame[(oy + y) * WIN_W + ox], src400[y], PIC_W) != 0) {
                fails += check(0, "400-line even field");
                break;
            }
        } else if (frame[(oy + y) * WIN_W + ox] != 0x88) {
            fails += check(0, "400-line odd field should be preserved");
            break;
        }
    }
    clear_frame(1, 1, ox, oy, border);
    render_native_400(1, ox, oy);
    for (int y = 0; y < PIC_H; y++) {
        if (memcmp(&frame[(oy + y) * WIN_W + ox], src400[y], PIC_W) != 0) {
            fails += check(0, "400-line two-field result");
            break;
        }
    }

    printf("mindset interlace: %s (%d failures)\n",
           fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
