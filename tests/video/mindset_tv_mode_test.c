/*
 * Test for the Mindset television/composite filter.
 *
 * The reference model mirrors the fixed-point path in vid_mindset.c: 3-bit
 * RGB palette levels -> YIQ (Q8) -> precomputed composite sample per palette
 * index and 4-phase subcarrier at f_pix = 4 * f_sc -> single-line 17-tap
 * filters (luma 4.2 MHz, I 1.3 MHz, Q 0.4 MHz) -> YIQ inverse -> RGB.
 * Like the CGA composite model, every scan line starts at the same phase;
 * there is no line-to-line phase flip and no vertical comb.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define WIN_W        655
#define FILTER_HALF  8
#define TAPS         (2 * FILTER_HALF + 1)
#define FILTER_SHIFT 12
#define FILTER_SCALE (1 << FILTER_SHIFT)
#define LINE_PAD     (2 * FILTER_HALF)
#define S_LEN        (WIN_W + 2 * LINE_PAD)
#define IQ_LEN       (WIN_W + 2 * FILTER_HALF)
#define PHASE0       0
#define CHROMA_GAIN  102 /* Q8, ~0.40 of the ideal YIQ chroma */

/* Keep these in step with vid_mindset.c. */
static const int cos_tab[4] = { 1, 0, -1, 0 };
static const int sin_tab[4] = { 0, 1, 0, -1 };

static const int luma_fir[TAPS] = {
    0, 1, -14, 9, 98, -165, -261, 1179, 2402,
    1179, -261, -165, 98, 9, -14, 1, 0
};
static const int i_fir[TAPS] = {
    0, -2, -5, 14, 94, 269, 516, 743, 838,
    743, 516, 269, 94, 14, -5, -2, 0
};
static const int q_fir[TAPS] = {
    0, 7, 35, 95, 197, 334, 477, 588, 630,
    588, 477, 334, 197, 95, 35, 7, 0
};

typedef struct {
    int y[16];
    int i[16];
    int q[16];
    int s[16][4];
} tv_palette_t;

static void
tv_palette_set(tv_palette_t *pal, int idx, int code)
{
    int r = (0x49 * (code & 7)) >> 1;
    int g = (0x49 * ((code >> 3) & 7)) >> 1;
    int b = (0x49 * ((code >> 6) & 7)) >> 1;

    pal->y[idx] = (306 * r + 601 * g + 117 * b + 2) / 4;
    pal->i[idx] = (610 * r - 281 * g - 329 * b) / 4;
    pal->q[idx] = (216 * r - 536 * g + 320 * b) / 4;

    int vi = (pal->i[idx] * CHROMA_GAIN + 128) >> 8;
    int vq = (pal->q[idx] * CHROMA_GAIN + 128) >> 8;

    for (int p = 0; p < 4; p++)
        pal->s[idx][p] = pal->y[idx] + (vi * cos_tab[p]) +
                         (vq * sin_tab[p]);
}

static uint32_t
tv_expected_rgb(int code)
{
    int r = (0x49 * (code & 7)) >> 1;
    int g = (0x49 * ((code >> 3) & 7)) >> 1;
    int b = (0x49 * ((code >> 6) & 7)) >> 1;
    int y = (306 * r + 601 * g + 117 * b + 2) / 4;
    int i = (610 * r - 281 * g - 329 * b) / 4;
    int q = (216 * r - 536 * g + 320 * b) / 4;
    int r_q8;
    int g_q8;
    int b_q8;

    i = (i * CHROMA_GAIN + 128) >> 8;
    q = (q * CHROMA_GAIN + 128) >> 8;

    r_q8 = y + ((245 * i + 159 * q + 128) >> 8);
    g_q8 = y + ((-70 * i - 166 * q + 128) >> 8);
    b_q8 = y + ((-283 * i + 436 * q + 128) >> 8);

    r = (r_q8 + 128) >> 8;
    g = (g_q8 + 128) >> 8;
    b = (b_q8 + 128) >> 8;
    if (r < 0)
        r = 0;
    else if (r > 255)
        r = 255;
    if (g < 0)
        g = 0;
    else if (g > 255)
        g = 255;
    if (b < 0)
        b = 0;
    else if (b > 255)
        b = 255;

    return (uint32_t) ((r << 16) | (g << 8) | b);
}

static void
tv_palette_fill(tv_palette_t *pal, int code)
{
    for (int i = 0; i < 16; i++)
        tv_palette_set(pal, i, code);
}

static void
tv_build_s(const tv_palette_t *pal, const uint8_t *row, int border, int *s)
{
    int phase_base = PHASE0 & 3;

    for (int x = 0; x < S_LEN; x++) {
        int xo  = x - LINE_PAD;
        int p   = (phase_base + x) & 3;
        int idx = ((xo < 0) || (xo >= WIN_W)) ? border : row[xo];

        s[x] = pal->s[idx][p];
    }
}

static void
tv_filter_line(const uint8_t *row, int border, int y_line,
               const tv_palette_t *pal, uint32_t *dest)
{
    int s[S_LEN];
    int ibuf[IQ_LEN];
    int qbuf[IQ_LEN];
    int cbuf[IQ_LEN];
    int phase_base = PHASE0 & 3;

    (void) y_line;

    tv_build_s(pal, row, border, s);

    for (int x = 0; x < IQ_LEN; x++) {
        int xe    = FILTER_HALF + x;
        int sum_i = 0;
        int sum_q = 0;
        int p;

        for (int k = 0; k < TAPS; k++) {
            int idx = xe - FILTER_HALF + k;

            p = (phase_base + idx) & 3;
            if (cos_tab[p] != 0)
                sum_i += s[idx] * cos_tab[p] * i_fir[k];
            if (sin_tab[p] != 0)
                sum_q += s[idx] * sin_tab[p] * q_fir[k];
        }

        int i_q8 = ((sum_i * 2) + (FILTER_SCALE / 2)) >> FILTER_SHIFT;
        int q_q8 = ((sum_q * 2) + (FILTER_SCALE / 2)) >> FILTER_SHIFT;

        p       = (phase_base + xe) & 3;
        ibuf[x] = i_q8;
        qbuf[x] = q_q8;
        cbuf[x] = (i_q8 * cos_tab[p]) + (q_q8 * sin_tab[p]);
    }

    for (int x = 0; x < WIN_W; x++) {
        int sum_y = 0;
        int y_q8;
        int i_q8 = ibuf[x + FILTER_HALF];
        int q_q8 = qbuf[x + FILTER_HALF];
        int r_q8;
        int g_q8;
        int b_q8;
        int r;
        int g;
        int b;

        for (int k = 0; k < TAPS; k++) {
            int xo = x - FILTER_HALF + k;

            sum_y += (s[xo + LINE_PAD] - cbuf[xo + FILTER_HALF]) * luma_fir[k];
        }
        y_q8 = (sum_y + (FILTER_SCALE / 2)) >> FILTER_SHIFT;

        r_q8 = y_q8 + ((245 * i_q8 + 159 * q_q8 + 128) >> 8);
        g_q8 = y_q8 + ((-70 * i_q8 - 166 * q_q8 + 128) >> 8);
        b_q8 = y_q8 + ((-283 * i_q8 + 436 * q_q8 + 128) >> 8);

        r = (r_q8 + 128) >> 8;
        g = (g_q8 + 128) >> 8;
        b = (b_q8 + 128) >> 8;

        if (r < 0)
            r = 0;
        else if (r > 255)
            r = 255;
        if (g < 0)
            g = 0;
        else if (g > 255)
            g = 255;
        if (b < 0)
            b = 0;
        else if (b > 255)
            b = 255;

        dest[x] = ((uint32_t) r << 16) | ((uint32_t) g << 8) | (uint32_t) b;
    }
}

static void
tv_bw_filter_line(const uint8_t *row, int border, const tv_palette_t *pal,
                  uint32_t *dest)
{
    int s[S_LEN];

    for (int x = 0; x < S_LEN; x++) {
        int xo  = x - LINE_PAD;
        int idx = ((xo < 0) || (xo >= WIN_W)) ? border : row[xo];

        s[x] = pal->y[idx];
    }

    for (int x = 0; x < WIN_W; x++) {
        int sum_y = 0;
        int y_q8;
        int y_8;

        for (int k = 0; k < TAPS; k++) {
            int xo = x - FILTER_HALF + k;

            sum_y += s[xo + LINE_PAD] * luma_fir[k];
        }
        y_q8 = (sum_y + (FILTER_SCALE / 2)) >> FILTER_SHIFT;
        y_8  = (y_q8 + 128) >> 8;

        if (y_8 < 0)
            y_8 = 0;
        else if (y_8 > 255)
            y_8 = 255;

        dest[x] = ((uint32_t) y_8 << 16) | ((uint32_t) y_8 << 8) | (uint32_t) y_8;
    }
}

static uint32_t
tv_expected_bw(int code)
{
    int r = (0x49 * (code & 7)) >> 1;
    int g = (0x49 * ((code >> 3) & 7)) >> 1;
    int b = (0x49 * ((code >> 6) & 7)) >> 1;
    int y = ((306 * r + 601 * g + 117 * b + 2) / 4 + 128) >> 8;

    if (y > 255)
        y = 255;

    return (uint32_t) ((y << 16) | (y << 8) | y);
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

static int
abs_diff(int a, int b)
{
    int d = a - b;

    return d < 0 ? -d : d;
}

static int
channel(uint32_t px, int shift)
{
    return (int) ((px >> shift) & 0xff);
}

int
main(void)
{
    static uint8_t  row[WIN_W];
    static uint32_t out[WIN_W];
    static uint32_t out2[WIN_W];
    static const struct {
        const char *name;
        int         code;
    } flat[] = {
        { "black", 0x000 }, { "blue", 0x1c0 }, { "green", 0x038 },
        { "cyan", 0x1f8 }, { "red", 0x007 }, { "magenta", 0x1c7 },
        { "yellow", 0x03f }, { "white", 0x1ff }, { "gray", 0x049 },
        { "mid", 0x124 }, { "darkred", 0x001 }
    };
    tv_palette_t pal;
    int          fails = 0;

    /* Flat fields: every 3-bit palette colour ends up at its chroma-gain
       scaled value (composite bandwidth limits show up on edges and
       high-frequency patterns, not on a flat field). */
    for (size_t i = 0; i < sizeof(flat) / sizeof(flat[0]); i++) {
        tv_palette_fill(&pal, flat[i].code);
        memset(row, 0, sizeof(row));
        tv_filter_line(row, 0, 0, &pal, out);

        uint32_t ref = tv_expected_rgb(flat[i].code);
        for (int x = 0; x < WIN_W; x++) {
            if ((abs_diff(channel(out[x], 16), channel(ref, 16)) > 2) ||
                (abs_diff(channel(out[x], 8), channel(ref, 8)) > 2) ||
                (abs_diff(channel(out[x], 0), channel(ref, 0)) > 2)) {
                fprintf(stderr, "FAIL: flat %s at x=%d got %06x ref %06x\n",
                        flat[i].name, x, out[x], ref);
                fails++;
                break;
            }
        }
    }

    /* Palette change takes effect on the next filtered line. */
    tv_palette_fill(&pal, 0x000);
    memset(row, 0, sizeof(row));
    tv_filter_line(row, 0, 0, &pal, out);
    tv_palette_fill(&pal, 0x007);
    tv_filter_line(row, 0, 0, &pal, out2);
    {
        uint32_t red_ref = tv_expected_rgb(0x007);
        fails += check(out[300] == 0x000000 &&
                           abs_diff(channel(out2[300], 16), channel(red_ref, 16)) <= 2 &&
                           abs_diff(channel(out2[300], 8), channel(red_ref, 8)) <= 2 &&
                           abs_diff(channel(out2[300], 0), channel(red_ref, 0)) <= 2,
                       "palette change updates TV output");
    }

    /* Black and white are exact enough to anchor the level mapping. */
    tv_palette_fill(&pal, 0x000);
    memset(row, 0, sizeof(row));
    tv_filter_line(row, 0, 0, &pal, out);
    for (int x = 0; x < WIN_W; x++)
        fails += check(out[x] == 0x000000, "black field is black");

    tv_palette_fill(&pal, 0x1ff);
    tv_filter_line(row, 0, 0, &pal, out);
    for (int x = 0; x < WIN_W; x++) {
        if ((channel(out[x], 16) < 253) || (channel(out[x], 8) < 253) ||
            (channel(out[x], 0) < 253)) {
            fails += check(0, "white field stays white");
            break;
        }
    }

    /* 1-pixel red/black vertical stripes: luma is band-limited, while the
       alternating pixels demodulate as coherent chroma, giving a dull red
       instead of the flat red field. */
    tv_palette_fill(&pal, 0x000);
    tv_palette_set(&pal, 1, 0x007);
    for (int x = 0; x < WIN_W; x++)
        row[x] = (x & 1) ? 0 : 1;
    tv_filter_line(row, 0, 0, &pal, out);
    {
        int min_r = 255, max_r = 0, max_gb = 0;
        for (int x = 64; x < WIN_W - 64; x++) {
            int r = channel(out[x], 16);
            int gb = channel(out[x], 8) > channel(out[x], 0)
                         ? channel(out[x], 8) : channel(out[x], 0);
            if (r < min_r) min_r = r;
            if (r > max_r) max_r = r;
            if (gb > max_gb) max_gb = gb;
        }
        fails += check(max_r < 245 && min_r > 80,
                       "1-pixel stripes lose luma / keep coherent chroma");
        fails += check(max_gb < 48, "1-pixel red stripes stay red");
    }

    /* 2-pixel red/black stripes sit at the colour-subcarrier frequency.
       Every scan line starts at the same phase (CGA-style), so both lines
       must give the same composite colour; the pattern itself decodes as a
       flat magenta-ish tint rather than alternating bright and dark rows. */
    for (int x = 0; x < WIN_W; x++)
        row[x] = ((x / 2) & 1) ? 0 : 1;
    tv_filter_line(row, 0, 0, &pal, out);
    tv_filter_line(row, 0, 1, &pal, out2);
    {
        int diff = 0;
        int max_blue = 0;
        for (int x = 0; x < WIN_W; x++) {
            if (out[x] != out2[x]) diff++;
            if (channel(out[x], 0) > max_blue) max_blue = channel(out[x], 0);
        }
        fails += check(diff == 0, "scan lines share the same chroma phase");
        fails += check(max_blue > 40, "2-pixel stripes decode as composite chroma");
    }

    /* 4-pixel stripes: the transition spans pixels and changes colour
       across the line rather than reproducing two flat values. */
    for (int x = 0; x < WIN_W; x++)
        row[x] = ((x / 4) & 1) ? 0 : 1;
    tv_filter_line(row, 0, 0, &pal, out);
    {
        int changed = 0;
        for (int x = 1; x < WIN_W; x++)
            if (out[x] != out[x - 1]) changed++;
        fails += check(changed > 100, "4-pixel stripes show edge chroma bleed");
    }

    /* Border colour supplies the out-of-window context: a black picture
       next to a white border must not leave the edge pixels black. */
    tv_palette_fill(&pal, 0x000);
    tv_palette_set(&pal, 7, 0x1ff);
    memset(row, 0, sizeof(row));
    tv_filter_line(row, 7, 0, &pal, out);
    fails += check(out[327] == 0x000000, "interior stays black");
    fails += check(out[0] != 0x000000 && out[WIN_W - 1] != 0x000000,
                   "border colour participates in edge filtering");

    /* Flat picture with a different border still settles to the picture
       colour away from the edge. */
    tv_palette_fill(&pal, 0x000);
    tv_palette_set(&pal, 1, 0x007);
    memset(row, 1, sizeof(row));
    tv_filter_line(row, 7, 0, &pal, out);
    {
        uint32_t red_ref = tv_expected_rgb(0x007);
        fails += check(abs_diff(channel(out[327], 16), channel(red_ref, 16)) <= 2 &&
                           abs_diff(channel(out[327], 8), channel(red_ref, 8)) <= 2 &&
                           abs_diff(channel(out[327], 0), channel(red_ref, 0)) <= 2,
                       "interior matches picture palette");
    }

    /* Black-and-white television carries luma only: flat fields become a
       single grey level and coloured stripes lose all chroma. */
    for (size_t i = 0; i < sizeof(flat) / sizeof(flat[0]); i++) {
        tv_palette_fill(&pal, flat[i].code);
        memset(row, 0, sizeof(row));
        tv_bw_filter_line(row, 0, &pal, out);
        {
            uint32_t ref = tv_expected_bw(flat[i].code);
            fails += check(out[327] == ref, "black-and-white flat field uses luma only");
            fails += check(channel(out[327], 16) == channel(out[327], 8) &&
                               channel(out[327], 16) == channel(out[327], 0),
                           "black-and-white output is grey");
        }
    }

    tv_palette_fill(&pal, 0x000);
    tv_palette_set(&pal, 1, 0x007);
    for (int x = 0; x < WIN_W; x++)
        row[x] = ((x / 4) & 1) ? 0 : 1;
    tv_bw_filter_line(row, 0, &pal, out);
    {
        int changed = 0;
        for (int x = 1; x < WIN_W; x++) {
            fails += check(channel(out[x], 16) == channel(out[x], 8) &&
                               channel(out[x], 16) == channel(out[x], 0),
                           "black-and-white stripes have no chroma");
            if (out[x] != out[x - 1])
                changed++;
        }
        fails += check(changed > 100, "black-and-white stripes keep luma detail");
    }

    tv_palette_fill(&pal, 0x000);
    tv_palette_set(&pal, 7, 0x1ff);
    memset(row, 0, sizeof(row));
    tv_bw_filter_line(row, 7, &pal, out);
    fails += check(out[327] == 0x000000, "black-and-white interior stays black");
    fails += check(out[0] != 0x000000 && out[WIN_W - 1] != 0x000000,
                   "black-and-white border context stays grey");

    printf("mindset TV filter model: %s (%d failures)\n",
           fails ? "FAIL" : "PASS", fails);

    return fails ? 1 : 0;
}
