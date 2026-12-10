/* SPDX-License-Identifier: GPL-2.0-or-later
 * Bt829A video decoder register model, driven through the 86Box I2C bus:
 * - reset values of every register (Bt829A data sheet register pages)
 * - write/readback with the documented read-only bits and registers
 * - auto-increment in write and read cycles, SRESET, unanswered addresses
 * - STATUS with and without a source, NUML/CSEL detection, ADC sleep
 * - output field size for the Table 6 setups and common driver windows
 * - field data against a row- and column-coded picture (field parity,
 *   vertical offset, horizontal map), three-state port, temporal
 *   decimation, the field description on dropped fields
 * - the flat blue field with no source, past the picture controls
 * - VBI line output (VTC VBIEN): line count from VDELAY, bytes per line,
 *   blanking level, no VBI without a signal; VBI frame output sends no
 *   field
 */
#undef NDEBUG
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <86box/i2c.h>
#include <86box/vid_bt829.h>

#define ADDR BT829_I2C_ADDR_CS_HIGH

static void *bus;

/* S 8Ah sub data... P */
static void
wr(uint8_t sub, const uint8_t *data, unsigned n)
{
    assert(i2c_start(bus, ADDR, 0));
    assert(i2c_write(bus, ADDR, sub));
    for (unsigned i = 0; i < n; i++)
        assert(i2c_write(bus, ADDR, data[i]));
    i2c_stop(bus, ADDR);
}

static void
wr1(uint8_t sub, uint8_t val)
{
    wr(sub, &val, 1);
}

/* S 8Ah sub Sr 8Bh data... P (Bt829A datasheet, p. 61, Figure 40) */
static void
rd(uint8_t sub, uint8_t *data, unsigned n)
{
    assert(i2c_start(bus, ADDR, 0));
    assert(i2c_write(bus, ADDR, sub));
    assert(i2c_start(bus, ADDR, 1));
    for (unsigned i = 0; i < n; i++)
        data[i] = i2c_read(bus, ADDR);
    i2c_stop(bus, ADDR);
}

static uint8_t
rd1(uint8_t sub)
{
    uint8_t v;
    rd(sub, &v, 1);
    return v;
}

/* Register page reset values; STATUS reads COF because ADC resets with the
   chroma ADC asleep (C_SLEEP = 1). */
static const struct {
    uint8_t sub, val;
} reset_rows[] = {
    { 0x00, 0x01 }, { 0x01, 0x58 }, { 0x02, 0x00 }, { 0x03, 0x12 }, { 0x04, 0x16 },
    { 0x05, 0xe0 }, { 0x06, 0x78 }, { 0x07, 0x80 }, { 0x08, 0x02 }, { 0x09, 0xac },
    { 0x0a, 0x00 }, { 0x0b, 0x20 }, { 0x0c, 0xd8 }, { 0x0d, 0xfe }, { 0x0e, 0xb4 },
    { 0x0f, 0x00 }, { 0x10, 0x00 }, { 0x11, 0xcf }, { 0x12, 0x06 }, { 0x13, 0x60 },
    { 0x14, 0x00 }, { 0x15, 0x01 }, { 0x16, 0x00 }, { 0x17, 0xe0 }, { 0x18, 0x68 },
    { 0x19, 0x5d }, { 0x1a, 0x82 }, { 0x1b, 0x00 }, { 0x1c, 0x40 }, { 0x1d, 0x00 },
    { 0x1e, 0x7f }, { 0x3f, 0x00 },
};

static int rows;

static void
check_reset_values(void)
{
    uint8_t block[0x1f];

    for (unsigned i = 0; i < sizeof(reset_rows) / sizeof(reset_rows[0]); i++) {
        const uint8_t got = rd1(reset_rows[i].sub);
        if (got != reset_rows[i].val)
            printf("reset %02X: got %02X want %02X\n", reset_rows[i].sub, got, reset_rows[i].val);
        assert(got == reset_rows[i].val);
        rows++;
    }
    /* The same through one auto-incrementing read of 00h-1Eh, as a
       register dump program sees them. */
    rd(0x00, block, sizeof(block));
    for (unsigned i = 0; i < sizeof(block); i++)
        assert(block[i] == reset_rows[i].val);
    rows++;
}

static void
test_reset_values(bt829_t *bt)
{
    (void) bt;
    check_reset_values();
    printf("test_reset_values: PASSED\n");
}

static void
test_write_readback(bt829_t *bt)
{
    static const uint8_t pat[] = { 0x55, 0xaa, 0xff, 0x00, 0x5a };

    for (unsigned sub = 0x01; sub <= 0x1e; sub++) {
        for (unsigned p = 0; p < sizeof(pat); p++) {
            const uint8_t before = rd1((uint8_t) sub);
            uint8_t       want;

            wr1((uint8_t) sub, pat[p]);
            switch (sub) {
                case BT829_TEST:
                case BT829_IDCODE:
                case BT829_CC_DATA:
                    want = before; /* read only */
                    break;
                case BT829_CC_STATUS:
                    want = (uint8_t) ((before & 0x8f) | (pat[p] & 0x70));
                    break;
                default:
                    want = pat[p];
                    break;
            }
            const uint8_t got = rd1((uint8_t) sub);
            if (got != want)
                printf("rw %02X <- %02X: got %02X want %02X\n", sub, pat[p], got, want);
            assert(got == want);
            rows++;
        }
    }
    /* STATUS: writes do not change the live bits. */
    wr1(BT829_ADC, 0x82);
    wr1(BT829_STATUS, 0xff);
    assert(rd1(BT829_STATUS) == 0x01);
    wr1(BT829_STATUS, 0x00);
    assert(rd1(BT829_STATUS) == 0x01);
    rows += 2;

    /* P_IO: OUT[3:0] only in 8-bit mode; leaving it zeroes them; IN[3:0]
       read VD[7:4]. */
    wr1(BT829_OFORM, 0x06); /* LEN = 1 */
    wr1(BT829_P_IO, 0x0f);
    assert(rd1(BT829_P_IO) == 0x00);
    wr1(BT829_OFORM, 0x0a); /* LEN = 0, CODE = 1: 8-bit ByteStream with codes */
    wr1(BT829_P_IO, 0xf2);
    assert(rd1(BT829_P_IO) == 0x02);
    assert(bt829_pio_out(bt) == 0x02);
    bt->vd_in = 0x0a;
    assert(rd1(BT829_P_IO) == 0xa2);
    bt->vd_in = 0;
    wr1(BT829_OFORM, 0x06);
    assert(rd1(BT829_P_IO) == 0x00);
    wr1(BT829_OFORM, 0x0a);
    assert(rd1(BT829_P_IO) == 0x00);
    rows += 6;

    /* SRESET: any value restores every register. */
    wr1(BT829_SRESET, 0x5a);
    check_reset_values();
    printf("test_write_readback: PASSED\n");
}

static void
test_auto_increment(bt829_t *bt)
{
    /* A driver loading 00h-1Ah in two cycles of many bytes each, with the
       320-wide one-field window. */
    static const uint8_t cif[27] = {
        0x00, 0x58, 0x00, 0x11, 0x16, 0xe0, 0x40, 0x40,
        0x11, 0xf0, 0x00, 0x20, 0xd8, 0xfe, 0xb4, 0x00,
        0x00, 0xcf, 0x0a, 0x40, 0x00, 0x01, 0x00, 0x70,
        0x68, 0x5d, 0x80
    };
    uint8_t back[27];

    wr(0x00, cif, 14);
    wr(0x0e, cif + 14, 13);
    rd(0x00, back, sizeof(back));
    for (unsigned i = 0; i < sizeof(back); i++) {
        uint8_t want = cif[i];
        if (i == BT829_STATUS)
            want = 0x00; /* ADC 80h: no ADC asleep */
        if (i == BT829_IDCODE)
            want = 0xe0; /* read only: the 70h written is ignored */
        assert(back[i] == want);
    }
    rows++;

    /* A read cycle continues from the address register the last cycle
       left: S 8Bh with no subaddress. */
    wr1(BT829_HUE, 0x33); /* address register now 10h */
    assert(i2c_start(bus, ADDR, 1));
    assert(i2c_read(bus, ADDR) == cif[0x10]);
    assert(i2c_read(bus, ADDR) == cif[0x11]);
    i2c_stop(bus, ADDR);
    rows++;

    /* Unassigned subaddresses read the released bus and ignore writes. */
    wr1(0x20, 0x12);
    assert(rd1(0x20) == 0xff);
    assert(rd1(0x3e) == 0xff);
    assert(rd1(BT829_SRESET) == 0xff);
    rows += 3;

    /* The other strap address is not answered. */
    assert(!i2c_start(bus, BT829_I2C_ADDR_CS_LOW, 0));
    i2c_stop(bus, BT829_I2C_ADDR_CS_LOW);
    rows++;
    (void) bt;
    wr1(BT829_SRESET, 0);
    printf("test_auto_increment: PASSED\n");
}

/* ---- Field output ---- */

#define SRC_W 720u
#define SRC_H 480u

static uint8_t src_frame[SRC_W * 2u * 576u];

typedef struct sink_t {
    int                begins, ends, lines;
    bt829_field_info_t info;
    unsigned           last_bytes;
    uint8_t            line0[BT829_MAX_PIXELS * 2u];
    uint8_t            y0[400]; /* luma of pixel 0, per line */
} sink_t;

static void
sink_begin(void *priv, const bt829_field_info_t *info)
{
    sink_t *s = priv;
    s->begins++;
    s->info  = *info;
    s->lines = 0;
}

static void
sink_line(void *priv, unsigned line, const uint8_t *data, unsigned bytes)
{
    sink_t *s = priv;
    assert(line == (unsigned) s->lines);
    if (line == 0)
        memcpy(s->line0, data, bytes);
    if (line < sizeof(s->y0))
        s->y0[line] = data[1];
    s->last_bytes = bytes;
    s->lines++;
}

static void
sink_end(void *priv, const bt829_field_info_t *info)
{
    sink_t *s = priv;
    assert(info->lines == (unsigned) s->lines);
    s->ends++;
}

static const bt829_output_t sink_ops = { sink_begin, sink_line, sink_end };

/* VBI lines: count, size of the last, and whether every byte was v. */
typedef struct vbi_sink_t {
    sink_t   s;
    int      vbi;
    unsigned vbi_bytes;
    bool     all_v;
    uint8_t  v;
} vbi_sink_t;

static void
vbi_sink_begin(void *priv, const bt829_field_info_t *info)
{
    vbi_sink_t *v = priv;
    sink_begin(&v->s, info);
    v->vbi   = 0;
    v->all_v = true;
}

static void
vbi_sink_line(void *priv, unsigned line, const uint8_t *data, unsigned bytes)
{
    sink_line(&((vbi_sink_t *) priv)->s, line, data, bytes);
}

static void
vbi_sink_end(void *priv, const bt829_field_info_t *info)
{
    sink_end(&((vbi_sink_t *) priv)->s, info);
}

static void
vbi_sink_vbi(void *priv, unsigned line, const uint8_t *data, unsigned bytes)
{
    vbi_sink_t *v = priv;
    assert(line == (unsigned) v->vbi && v->s.lines == 0); /* before the picture */
    for (unsigned i = 0; i < bytes; i++)
        if (data[i] != v->v)
            v->all_v = false;
    v->vbi_bytes = bytes;
    v->vbi++;
}

static const bt829_output_t vbi_sink_ops = { vbi_sink_begin, vbi_sink_line, vbi_sink_end,
                                             vbi_sink_vbi };

static video_input_frame_t
make_frame(video_input_standard_t std, unsigned h, uint8_t y, uint8_t u, uint8_t v)
{
    video_input_frame_t f;
    for (unsigned i = 0; i < SRC_W * h; i += 2) {
        src_frame[i * 2 + 0] = u;
        src_frame[i * 2 + 1] = y;
        src_frame[i * 2 + 2] = v;
        src_frame[i * 2 + 3] = y;
    }
    memset(&f, 0, sizeof(f));
    f.data       = src_frame;
    f.width      = SRC_W;
    f.height     = h;
    f.stride     = SRC_W * 2u;
    f.standard   = std;
    f.has_signal = true;
    return f;
}

static void
test_status(bt829_t *bt)
{
    video_input_frame_t ntsc = make_frame(VIDEO_INPUT_NTSC_M, SRC_H, 0x80, 0x80, 0x80);
    video_input_frame_t pal  = make_frame(VIDEO_INPUT_PAL_B, 576, 0x80, 0x80, 0x80);

    wr1(BT829_SRESET, 0);
    wr1(BT829_ADC, 0x80); /* both ADCs awake */

    /* No source: no video, odd field reads FIELD 0, even 1. */
    bt829_field(bt, NULL, true, NULL);
    assert(rd1(BT829_STATUS) == 0x00);
    bt829_field(bt, NULL, false, NULL);
    assert(rd1(BT829_STATUS) == 0x20);
    rows += 2;

    /* A source: PRES and HLOC. */
    bt829_field(bt, &ntsc, true, NULL);
    assert(rd1(BT829_STATUS) == 0xc0);
    bt829_field(bt, &ntsc, false, NULL);
    assert(rd1(BT829_STATUS) == 0xe0);
    rows += 2;

    /* A frame flagged without signal counts as no source. */
    ntsc.has_signal = false;
    bt829_field(bt, &ntsc, true, NULL);
    assert(!(rd1(BT829_STATUS) & 0x80));
    ntsc.has_signal = true;
    rows++;

    /* 625 lines: NUML (and CSEL under auto crystal select) after 32
       consecutive fields, not before. */
    for (unsigned i = 0; i < 31; i++)
        bt829_field(bt, &pal, (i & 1) == 0, NULL);
    assert(!(rd1(BT829_STATUS) & 0x10));
    bt829_field(bt, &pal, false, NULL);
    assert((rd1(BT829_STATUS) & 0x18) == 0x18);
    rows += 2;
    /* XTSEL 01 forces XT0, 10 XT1. */
    wr1(BT829_IFORM, 0x48);
    assert((rd1(BT829_STATUS) & 0x18) == 0x10);
    wr1(BT829_IFORM, 0x50);
    assert((rd1(BT829_STATUS) & 0x18) == 0x18);
    rows += 2;
    /* Back to 525 lines takes 32 fields again. */
    for (unsigned i = 0; i < 32; i++)
        bt829_field(bt, &ntsc, (i & 1) == 0, NULL);
    assert(!(rd1(BT829_STATUS) & 0x10));
    rows++;

    /* Luma ADC asleep: no sync found, LOF set. */
    wr1(BT829_IFORM, 0x58);
    wr1(BT829_ADC, 0x84);
    bt829_field(bt, &ntsc, true, NULL);
    assert(rd1(BT829_STATUS) == 0x02);
    /* System clock down: nothing decoded. */
    wr1(BT829_ADC, 0x88);
    bt829_field(bt, &ntsc, true, NULL);
    assert(!(rd1(BT829_STATUS) & 0x80));
    rows += 2;
    wr1(BT829_SRESET, 0);
    printf("test_status: PASSED\n");
}

static void
set_window(unsigned vdelay, unsigned vactive, unsigned hdelay, unsigned hactive,
           unsigned hscale, unsigned vscale_hi, unsigned vscale_lo)
{
    wr1(BT829_CROP, (uint8_t) (((vdelay >> 8) << 6) | ((vactive >> 8) << 4) |
                               ((hdelay >> 8) << 2) | (hactive >> 8)));
    wr1(BT829_VDELAY_LO, (uint8_t) vdelay);
    wr1(BT829_VACTIVE_LO, (uint8_t) vactive);
    wr1(BT829_HDELAY_LO, (uint8_t) hdelay);
    wr1(BT829_HACTIVE_LO, (uint8_t) hactive);
    wr1(BT829_HSCALE_HI, (uint8_t) (hscale >> 8));
    wr1(BT829_HSCALE_LO, (uint8_t) hscale);
    wr1(BT829_VSCALE_HI, (uint8_t) vscale_hi);
    wr1(BT829_VSCALE_LO, (uint8_t) vscale_lo);
}

static void
test_geometry(bt829_t *bt)
{
    /* pixels and lines per field: Table 6 (Bt829A datasheet, p. 24) and
       common driver windows. VACTIVE 480/576 is the full
       frame; VSCALE scales it. */
    static const struct {
        const char *name;
        unsigned    vdelay, vactive, hdelay, hactive, hscale, vs_hi, vs_lo;
        bool        pal;
        unsigned    pixels, lines;
    } g[] = {
        { "reset NTSC SQ 640x480", 0x16, 480, 0x78, 640, 0x02ac, 0x60, 0x00, false, 640, 240 },
        { "720x480 CCIR", 0x16, 480, 0x80, 720, 0x00f8, 0x60, 0x00, false, 720, 240 },
        { "320x240 one field", 0x16, 480, 0x40, 320, 0x11f0, 0x40, 0x00, false, 320, 240 },
        { "CIF both fields", 0x16, 480, 0x40, 320, 0x1555, 0x7e, 0x00, false, 320, 120 },
        { "QCIF both fields", 0x16, 480, 0x20, 160, 0x3aaa, 0x7a, 0x00, false, 160, 60 },
        { "ICON both fields", 0x16, 480, 0x10, 80, 0x861a, 0x72, 0x00, false, 80, 30 },
        { "PAL CCIR 720x576", 0x16, 576, 0x90, 720, 0x0504, 0x60, 0x00, true, 720, 288 },
        { "PAL QCIF both fields", 0x16, 576, 0x20, 192, 0x3cf2, 0x7a, 0x00, true, 192, 72 },
    };
    bt829_field_info_t info;

    for (unsigned i = 0; i < sizeof(g) / sizeof(g[0]); i++) {
        wr1(BT829_SRESET, 0);
        set_window(g[i].vdelay, g[i].vactive, g[i].hdelay, g[i].hactive, g[i].hscale,
                   g[i].vs_hi, g[i].vs_lo);
        bt829_geometry(bt, g[i].pal, &info);
        if (info.pixels != g[i].pixels || info.lines != g[i].lines)
            printf("%s: %ux%u want %ux%u\n", g[i].name, info.pixels, info.lines,
                   g[i].pixels, g[i].lines);
        assert(info.pixels == g[i].pixels && info.lines == g[i].lines);
        assert(info.bytes == g[i].pixels * 2u);
        rows++;
    }
    wr1(BT829_SRESET, 0);
    printf("test_geometry: PASSED\n");
}

static void
test_field_output(bt829_t *bt)
{
    sink_t              s;
    video_input_frame_t ntsc = make_frame(VIDEO_INPUT_NTSC_M, SRC_H, 0x80, 0x60, 0xa0);

    memset(&s, 0, sizeof(s));
    bt->oe_pin_high = false;
    bt829_set_output(bt, &sink_ops, &s);
    wr1(BT829_SRESET, 0);

    /* Reset: 640 x 240 field, 16-bit port, no codes. */
    assert(bt829_field(bt, &ntsc, true, NULL));
    assert(s.begins == 1 && s.ends == 1 && s.lines == 240);
    assert(s.info.pixels == 640 && s.last_bytes == 1280 && s.info.len16 && !s.info.code);
    assert(s.info.odd && s.info.signal && !s.info.is_50hz);
    rows += 2;
    /* Unity gains: mid-gray in, Cb 60h Y 80h Cr A0h Y 80h out. */
    assert(s.line0[0] == 0x60 && s.line0[1] == 0x80 && s.line0[2] == 0xa0 && s.line0[3] == 0x80);
    rows++;
    /* CBSENSE swaps the chroma order. */
    wr1(BT829_CONTROL, 0x30);
    bt829_field(bt, &ntsc, false, NULL);
    assert(s.line0[0] == 0xa0 && s.line0[2] == 0x60);
    wr1(BT829_CONTROL, 0x20);
    rows++;
    /* BRIGHT adds to luma; CONTRAST 0 leaves black plus brightness. */
    wr1(BT829_BRIGHT, 0x10);
    bt829_field(bt, &ntsc, true, NULL);
    assert(s.line0[1] == 0x90);
    wr1(BT829_CONTRAST, 0x00);
    bt829_field(bt, &ntsc, true, NULL);
    assert(s.line0[1] == 0x20);
    rows += 2;
    /* Saturation 0: chroma at 128. */
    wr1(BT829_SRESET, 0);
    wr1(BT829_SAT_U_LO, 0);
    wr1(BT829_SAT_V_LO, 0);
    bt829_field(bt, &ntsc, true, NULL);
    assert(s.line0[0] == 0x80 && s.line0[2] == 0x80);
    rows++;
    /* HDELAY 0 starts the window inside horizontal blanking: black. */
    wr1(BT829_SRESET, 0);
    wr1(BT829_CROP, 0x12);
    wr1(BT829_HDELAY_LO, 0x00);
    bt829_field(bt, &ntsc, true, NULL);
    assert(s.line0[1] == 0x10 && s.line0[0] == 0x80);
    rows++;
    /* No source: a flat blue field of the same size (free running),
       Cb F0h Y 29h Cr 6Eh Y 29h on every pixel. */
    wr1(BT829_SRESET, 0);
    assert(bt829_field(bt, NULL, true, NULL));
    assert(s.lines == 240 && !s.info.signal);
    assert(s.line0[0] == 0xf0 && s.line0[1] == 0x29 && s.line0[2] == 0x6e && s.line0[3] == 0x29);
    assert(s.line0[1276] == 0xf0 && s.line0[1277] == 0x29 && s.line0[1278] == 0x6e
           && s.line0[1279] == 0x29);
    assert(s.y0[0] == 0x29 && s.y0[239] == 0x29);
    rows += 4;
    /* A frame flagged without signal gives the same field. */
    ntsc.has_signal = false;
    bt829_field(bt, &ntsc, true, NULL);
    ntsc.has_signal = true;
    assert(!s.info.signal && s.line0[0] == 0xf0 && s.line0[1] == 0x29 && s.line0[2] == 0x6e);
    rows++;
    /* CBSENSE still sets the chroma order of the blue field. */
    wr1(BT829_CONTROL, 0x30);
    bt829_field(bt, NULL, true, NULL);
    assert(s.line0[0] == 0x6e && s.line0[2] == 0xf0 && s.line0[1] == 0x29);
    wr1(BT829_CONTROL, 0x20);
    rows++;
    /* The picture controls and the output range leave the generated
       field alone (modeled). */
    wr1(BT829_BRIGHT, 0x10);
    wr1(BT829_CONTRAST, 0x00);
    wr1(BT829_SAT_U_LO, 0);
    wr1(BT829_SAT_V_LO, 0);
    wr1(BT829_OFORM, 0x80);
    bt829_field(bt, NULL, true, NULL);
    assert(s.line0[0] == 0xf0 && s.line0[1] == 0x29 && s.line0[2] == 0x6e && s.line0[3] == 0x29);
    rows++;
    /* With the luma ADC asleep no sync is found: the blue field. */
    wr1(BT829_SRESET, 0);
    wr1(BT829_ADC, 0x82 | 0x04);
    bt829_field(bt, &ntsc, true, NULL);
    assert(!s.info.signal && s.line0[0] == 0xf0 && s.line0[1] == 0x29);
    rows++;
    /* Control: a source with the window in horizontal blanking is still
       black, not blue. */
    wr1(BT829_SRESET, 0);
    wr1(BT829_CROP, 0x12);
    wr1(BT829_HDELAY_LO, 0x00);
    bt829_field(bt, &ntsc, true, NULL);
    assert(s.info.signal && s.line0[1] == 0x10 && s.line0[0] == 0x80);
    wr1(BT829_SRESET, 0);
    rows++;
    /* VDELAY past the picture: black lines; the window stays 240 lines. */
    wr1(BT829_CROP, 0x12 | 0x80);
    bt829_field(bt, &ntsc, true, NULL);
    assert(s.lines == 240 && s.line0[1] == 0x10);
    rows++;

    /* Pixel port three-stated: VPOLE OUT_EN 1 with pin 85 low; with pin 85
       high it takes OUT_EN 1 to drive the port. */
    wr1(BT829_SRESET, 0);
    s.begins = 0;
    wr1(BT829_VPOLE, 0x80);
    assert(!bt829_field(bt, &ntsc, true, NULL));
    bt->oe_pin_high = true;
    assert(bt829_field(bt, &ntsc, true, NULL));
    wr1(BT829_VPOLE, 0x00);
    assert(!bt829_field(bt, &ntsc, true, NULL));
    assert(s.begins == 1);
    bt->oe_pin_high = false;
    rows += 3;

    /* Full range with control codes keeps luma at 16 and above. */
    wr1(BT829_OFORM, 0x88);
    wr1(BT829_HDELAY_LO, 0x00);
    bt829_field(bt, &ntsc, true, NULL);
    assert(s.line0[1] == 0x10 && !s.info.len16 && s.info.code);
    wr1(BT829_OFORM, 0x80);
    bt829_field(bt, &ntsc, true, NULL);
    assert(s.line0[1] == 0x00);
    rows += 2;

    wr1(BT829_SRESET, 0);
    bt829_set_output(bt, NULL, NULL);
    printf("test_field_output: PASSED\n");
}

/* A picture whose samples say where they came from: luma is 16 + frame
   row (mod 200), Cb is 2 + column / 4, Cr is 128. Unity gains pass both
   through unchanged. */
static video_input_frame_t
make_coded_frame(void)
{
    video_input_frame_t f = make_frame(VIDEO_INPUT_NTSC_M, SRC_H, 0x80, 0x80, 0x80);

    for (unsigned row = 0; row < SRC_H; row++) {
        uint8_t *r = src_frame + row * SRC_W * 2u;
        for (unsigned x = 0; x < SRC_W; x += 2) {
            r[x * 2 + 0] = (uint8_t) (2u + x / 4u);
            r[x * 2 + 1] = (uint8_t) (16u + row % 200u);
            r[x * 2 + 2] = 0x80;
            r[x * 2 + 3] = (uint8_t) (16u + row % 200u);
        }
    }
    return f;
}

static int map_fails;

#define CHECK(name, got, want)                                                       \
    do {                                                                             \
        const int g_ = (int) (got), w_ = (int) (want);                               \
        rows++;                                                                      \
        if (g_ != w_) {                                                              \
            printf("FAIL %s: got %d want %d\n", (name), g_, w_);                     \
            map_fails++;                                                             \
        }                                                                            \
    } while (0)

/* Where each output sample comes from: field parity, VDELAY, the
   horizontal map at unity and 2:1 scale, VSCALE. Expected values follow
   from Bt829A datasheet pp. 23-29 and 56: output pixel k sits at CLKx1
   sample (HDELAY + k) * (4096 + HSCALE) / 4096 after HRESET, the
   picture spans samples 135-888 of the 525-line line, and output line j
   reads field line (VDELAY - 16h) / 2 + j * (512 + VSCALE step) / 512. */
static void
test_field_mapping(bt829_t *bt)
{
    sink_t              s;
    video_input_frame_t f = make_coded_frame();

    memset(&s, 0, sizeof(s));
    bt829_set_output(bt, &sink_ops, &s);
    map_fails = 0;

    /* Reset window: pixel 0 is sample 140, column 4. Odd fields read
       frame rows 1, 3, 5...; even fields rows 0, 2, 4... */
    wr1(BT829_SRESET, 0);
    bt829_field(bt, &f, true, NULL);
    CHECK("reset odd line 0 row", s.y0[0], 16 + 1);
    CHECK("reset odd line 10 row", s.y0[10], 16 + 21);
    CHECK("reset odd line 0 column", s.line0[0], 2 + 4 / 4);
    CHECK("reset first_line", s.info.first_line, 22);
    bt829_field(bt, &f, false, NULL);
    CHECK("reset even line 0 row", s.y0[0], 16 + 0);
    CHECK("reset even line 10 row", s.y0[10], 16 + 20);

    /* VDELAY 18h: one field line down. VDELAY 3Eh: twenty. */
    wr1(BT829_VDELAY_LO, 0x18);
    bt829_field(bt, &f, true, NULL);
    CHECK("vdelay 18h odd line 0 row", s.y0[0], 16 + 3);
    CHECK("vdelay 18h first_line", s.info.first_line, 23);
    wr1(BT829_VDELAY_LO, 0x3e);
    bt829_field(bt, &f, false, NULL);
    CHECK("vdelay 3Eh even line 0 row", s.y0[0], 16 + 40);

    /* 720-wide CCIR window, HDELAY 80h, HSCALE 00F8h: pixel 0 is sample
       135, the first column; pixel 400 sample 559, column 404; pixel 700
       sample 878, column 709. */
    wr1(BT829_SRESET, 0);
    wr1(BT829_HDELAY_LO, 0x80);
    wr1(BT829_HACTIVE_LO, 0xd0);
    wr1(BT829_HSCALE_HI, 0x00);
    wr1(BT829_HSCALE_LO, 0xf8);
    bt829_field(bt, &f, true, NULL);
    CHECK("720 pixel 0 column", s.line0[0], 2 + 0 / 4);
    CHECK("720 pixel 400 column", s.line0[400 * 2], 2 + 404 / 4);
    CHECK("720 pixel 700 column", s.line0[700 * 2], 2 + 709 / 4);

    /* 320-wide one-field window, HDELAY 40h, HSCALE 11F0h, VSCALE 0:
       pixel 100 is sample 347, column 202; pixel 300 sample 772, column
       608; line 98 of the odd field is frame row 197. */
    wr1(BT829_CROP, 0x11);
    wr1(BT829_HDELAY_LO, 0x40);
    wr1(BT829_HACTIVE_LO, 0x40);
    wr1(BT829_HSCALE_HI, 0x11);
    wr1(BT829_HSCALE_LO, 0xf0);
    wr1(BT829_VSCALE_HI, 0x40);
    bt829_field(bt, &f, true, NULL);
    CHECK("320 pixel 0 column", s.line0[0], 2 + 0 / 4);
    CHECK("320 pixel 100 column", s.line0[100 * 2], 2 + 202 / 4);
    CHECK("320 pixel 300 column", s.line0[300 * 2], 2 + 608 / 4);
    CHECK("320 line 98 row", s.y0[98], 16 + 197);

    /* VSCALE 1E00h (2:1 from both fields): line j reads field line 2j;
       odd line 5 is frame row 21. */
    wr1(BT829_VSCALE_HI, 0x7e);
    bt829_field(bt, &f, true, NULL);
    CHECK("cif odd line 5 row", s.y0[5], 16 + 21);
    CHECK("cif lines", s.lines, 120);

    if (map_fails)
        printf("test_field_mapping: %d FAILED rows\n", map_fails);
    assert(map_fails == 0);
    wr1(BT829_SRESET, 0);
    bt829_set_output(bt, NULL, NULL);
    printf("test_field_mapping: PASSED\n");
}

/* The field description reaches the caller on every field, output or not. */
static void
test_field_info(bt829_t *bt)
{
    sink_t              s;
    bt829_field_info_t  info;
    video_input_frame_t ntsc = make_frame(VIDEO_INPUT_NTSC_M, SRC_H, 0x80, 0x80, 0x80);
    video_input_frame_t pal  = make_frame(VIDEO_INPUT_PAL_B, 576, 0x80, 0x80, 0x80);

    memset(&s, 0, sizeof(s));
    bt829_set_output(bt, &sink_ops, &s);
    wr1(BT829_SRESET, 0);

    assert(bt829_field(bt, &ntsc, true, &info));
    assert(info.output && !info.decimated && info.signal && info.odd);
    assert(info.first_line == 22 && info.lines == 240 && info.pixels == 640);
    assert(info.period_us > 16683.0 && info.period_us < 16684.0);
    rows += 3;
    /* Decimated: dropped, still described. */
    wr1(BT829_TDEC, 0x9e);
    assert(!bt829_field(bt, &ntsc, true, &info));
    assert(info.decimated && !info.output && info.first_line == 22 && info.period_us > 16683.0);
    wr1(BT829_TDEC, 0x00);
    rows++;
    /* Three-stated port. */
    wr1(BT829_VPOLE, 0x80);
    assert(!bt829_field(bt, &pal, false, &info));
    assert(!info.output && !info.decimated && !info.odd);
    assert(info.is_50hz && info.period_us == 20000.0 && info.first_line == 23);
    wr1(BT829_VPOLE, 0x00);
    rows += 2;
    /* System clock asleep: the programmed format's period (FORMAT auto,
       NUML 0: 525 lines). */
    wr1(BT829_ADC, 0x8a);
    assert(!bt829_field(bt, &pal, true, &info));
    assert(!info.output && !info.signal && info.period_us < 17000.0);
    rows++;

    wr1(BT829_SRESET, 0);
    bt829_set_output(bt, NULL, NULL);
    printf("test_field_info: PASSED\n");
}

static unsigned
run_fields(bt829_t *bt, const video_input_frame_t *f, unsigned n, bool first_odd, uint8_t *pattern)
{
    unsigned out = 0;
    for (unsigned i = 0; i < n; i++) {
        const bool odd = ((i & 1) == 0) == first_odd;
        const bool got = bt829_field(bt, f, odd, NULL);
        if (pattern)
            pattern[i] = got;
        out += got;
    }
    return out;
}

static void
test_decimation(bt829_t *bt)
{
    sink_t              s;
    video_input_frame_t ntsc = make_frame(VIDEO_INPUT_NTSC_M, SRC_H, 0x80, 0x80, 0x80);
    video_input_frame_t pal  = make_frame(VIDEO_INPUT_PAL_B, 576, 0x80, 0x80, 0x80);
    uint8_t             pat[240];

    memset(&s, 0, sizeof(s));
    bt829_set_output(bt, &sink_ops, &s);

    /* 9Eh: 30 of 60 fields dropped. FLDALIGN 0 drops an odd field first,
       per the FLDALIGN text (Bt829A datasheet, p. 82), against the p. 30
       9Eh example (modeled). */
    wr1(BT829_SRESET, 0);
    wr1(BT829_TDEC, 0x9e);
    assert(run_fields(bt, &ntsc, 120, true, pat) == 60);
    for (unsigned i = 0; i < 120; i++)
        assert(pat[i] == (i & 1)); /* odd (even i) dropped */
    rows++;
    /* FLDALIGN 1: even fields go first. */
    wr1(BT829_TDEC, 0x00);
    wr1(BT829_TDEC, 0xde);
    assert(run_fields(bt, &ntsc, 120, true, pat) == 60);
    assert(pat[0] == 1 && pat[1] == 0);
    rows++;
    /* 02h: 2 of 60 frames dropped, both fields of each: 4 of 120. */
    wr1(BT829_TDEC, 0x00);
    wr1(BT829_TDEC, 0x02);
    assert(run_fields(bt, &ntsc, 240, true, pat) == 232);
    for (unsigned i = 0; i < 240; i += 2)
        assert(pat[i] == pat[i + 1]);
    /* Phase of the p. 30 02h example: frames 1-29 out, the 30th dropped. */
    for (unsigned i = 0; i < 58; i++)
        assert(pat[i]);
    assert(!pat[58] && !pat[59] && pat[60]);
    rows += 2;
    /* 01h with PAL: 1 of 50 frames, 2 of 100. */
    wr1(BT829_TDEC, 0x00);
    wr1(BT829_TDEC, 0x01);
    assert(run_fields(bt, &pal, 200, true, NULL) == 196);
    rows++;
    /* 00h: everything. */
    wr1(BT829_TDEC, 0x00);
    assert(run_fields(bt, &ntsc, 120, true, NULL) == 120);
    rows++;

    wr1(BT829_SRESET, 0);
    bt829_set_output(bt, NULL, NULL);
    printf("test_decimation: PASSED\n");
}

/* VBI line output (Bt829A datasheet, pp. 34-38): the lines from VRESET to
   the first active line, 1690 samples at 525 lines and 2140 at 625, at
   blanking level 38h (p. 44) for a source with no VBI data. */
static void
test_vbi(bt829_t *bt)
{
    vbi_sink_t          v;
    bt829_field_info_t  info;
    video_input_frame_t ntsc = make_frame(VIDEO_INPUT_NTSC_M, SRC_H, 0x80, 0x80, 0x80);
    video_input_frame_t pal  = make_frame(VIDEO_INPUT_PAL_B, 576, 0x80, 0x80, 0x80);

    memset(&v, 0, sizeof(v));
    v.v             = 0x38;
    bt->oe_pin_high = false;
    bt829_set_output(bt, &vbi_sink_ops, &v);
    wr1(BT829_SRESET, 0);
    wr1(BT829_ADC, 0x80);

    /* Off at reset. */
    assert(bt829_field(bt, &ntsc, true, &info));
    assert(v.vbi == 0 && info.vbi_lines == 0 && v.s.lines == 240);
    rows++;
    /* VBIEN at the reset VDELAY 16h: 11 lines, 11 to 21, above line 22. */
    wr1(BT829_VTC, 0x10);
    assert(bt829_field(bt, &ntsc, true, &info));
    assert(v.vbi == 11 && v.vbi_bytes == 1690 && v.all_v && v.s.lines == 240);
    assert(info.vbi_first_line == 11 && info.first_line == 22 && info.vbi_lines == 11);
    rows += 2;
    /* VBIFMT (the 4.11 WDM driver's 19h) changes nothing on a blank line;
       VDELAY 1Ah adds two lines: 13, 11 to 23, above line 24. */
    wr1(BT829_VTC, 0x19);
    wr1(BT829_VDELAY_LO, 0x1a);
    assert(bt829_field(bt, &ntsc, false, &info));
    assert(v.vbi == 13 && v.all_v && info.first_line == 24 && info.vbi_first_line == 11);
    rows++;
    /* VDELAY 0: no line before the first active one. */
    wr1(BT829_VDELAY_LO, 0x00);
    bt829_field(bt, &ntsc, true, &info);
    assert(v.vbi == 0 && info.vbi_lines == 0);
    rows++;
    /* 625 lines: 2140 bytes, from line 12. */
    wr1(BT829_VDELAY_LO, 0x16);
    bt829_field(bt, &pal, true, &info);
    assert(v.vbi == 11 && v.vbi_bytes == 2140 && v.all_v && info.vbi_first_line == 12);
    rows++;
    /* No signal: no VBI lines; the picture lines still go out. */
    assert(bt829_field(bt, NULL, true, &info));
    assert(v.vbi == 0 && info.vbi_lines == 0 && v.s.lines == 240);
    rows++;
    /* VBI frame output supersedes VBIEN and is not modeled: no field. */
    wr1(BT829_OFORM, 0x16);
    v.s.begins = 0;
    assert(!bt829_field(bt, &ntsc, true, &info));
    assert(v.s.begins == 0 && info.vbi_frame && !info.output && info.vbi_lines == 0);
    rows++;

    wr1(BT829_SRESET, 0);
    bt829_set_output(bt, NULL, NULL);
    printf("test_vbi: PASSED\n");
}

int
main(void)
{
    static bt829_t bt;

    bus = i2c_addbus("bt829 test");
    memset(&bt, 0, sizeof(bt));
    bt829_init(&bt);
    bt829_i2c_attach(bus, ADDR, &bt);

    test_reset_values(&bt);
    test_write_readback(&bt);
    test_auto_increment(&bt);
    test_status(&bt);
    test_geometry(&bt);
    test_field_output(&bt);
    test_field_mapping(&bt);
    test_field_info(&bt);
    test_decimation(&bt);
    test_vbi(&bt);

    bt829_i2c_detach(bus, ADDR, &bt);
    i2c_removebus(bus);
    printf("Bt829 decoder tests passed: %d rows\n", rows);
    return 0;
}
