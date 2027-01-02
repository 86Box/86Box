/* PC-98 graphics controller and VRAM access tests. */
#include <86box/vid_pc98.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned failures, checks;
#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #expr); \
            failures++;                                                \
            return;                                                    \
        }                                                              \
    } while (0)

typedef struct fixture_t {
    upd7220_t g;
    uint16_t  ram[0x40000];
    unsigned  writes;
    int       drq;
} fixture_t;

static uint8_t      microcode[UPD7220_ROM_SIZE];
static bool         use_microcode;
static fixture_t    f;
static pc98_video_t v;
static uint8_t      font[PC98_FONT_ADDRESS_SIZE];

static uint16_t
rd(void *p, uint32_t a)
{
    return ((fixture_t *) p)->ram[a];
}
static void
wr(void *p, uint32_t a, uint16_t x)
{
    fixture_t *t = p;
    t->ram[a]    = x;
    t->writes++;
}
static void
drq(void *p, int level)
{
    ((fixture_t *) p)->drq = level;
}
static void
init_gdc_model(upd7220_model_t model)
{
    memset(&f, 0, sizeof(f));
    upd7220_init(&f.g, model, &f, rd, wr);
    if (use_microcode && model != upd72020)
        CHECK(upd7220_set_microcode(&f.g, microcode, sizeof(microcode)));
    f.g.drq_changed = drq;
    f.g.mode        = 2;
    f.g.pitch       = 40;
    f.g.ra[8] = f.g.ra[9] = 0xff;
    f.g.pattern           = 0xffff;
}

static void
init_gdc(void)
{
    init_gdc_model(upd7220a);
}

static uint8_t
gdc_status(void)
{
    return upd7220_read(&f.g, 0);
}

static void
settle(upd7220_t *g)
{
    upd7220_advance(g, 1000000);
}
static void
cmd(upd7220_t *g, uint8_t op, const uint8_t *p, unsigned n)
{
    upd7220_write(g, 1, op);
    for (unsigned i = 0; i < n; i++) {
        if (upd7220_read(g, 0) & UPD7220_SR_FULL)
            settle(g);
        upd7220_write(g, 0, p[i]);
    }
    settle(g);
}
static void
figs(upd7220_t *g, unsigned type, unsigned dir, unsigned dc,
     unsigned d, unsigned d2, unsigned d1, unsigned dm)
{
    uint8_t p[] = { (uint8_t) ((type << 3) | dir), (uint8_t) dc, (uint8_t) (dc >> 8),
                    (uint8_t) d, (uint8_t) (d >> 8), (uint8_t) d2, (uint8_t) (d2 >> 8),
                    (uint8_t) d1, (uint8_t) (d1 >> 8), (uint8_t) dm, (uint8_t) (dm >> 8) };
    cmd(g, 0x4c, p, sizeof(p));
}

static void
partial_figs(unsigned same_p1, unsigned fields)
{
    init_gdc();
    figs(&f.g, 1, 2, 0x309, 71, 43, 7, 5);
    f.g.pattern = 0xa55a; /* FIGS must not reload this latch from PRAM. */
    uint8_t p[] = { (uint8_t) ((same_p1 ? 1 : 0) << 3 | 2), 6, 0 };
    cmd(&f.g, 0x4c, p, fields ? 3 : 1);
    CHECK(f.g.figs.dc == (fields ? 6 : 0));
    CHECK(f.g.figs.d == 8 && f.g.figs.d2 == 8);
    CHECK(f.g.figs.d1 == 0x3fff && f.g.figs.dm == 0x3fff);
    CHECK(f.g.figs.gd == 0 && f.g.pattern == 0xa55a);
    cmd(&f.g, 0x6c, NULL, 0);
    CHECK(f.writes == (fields ? 7 : 1));
}

static void
reset_display_state(void)
{
    static const uint8_t reset_commands[] = { 0x00, 0x01, 0x09 };
    const uint8_t cursor[] = { 0x23, 0x01, 0x40 };

    for (unsigned i = 0; i < sizeof(reset_commands); i++) {
        init_gdc();
        cmd(&f.g, 0x49, cursor, sizeof(cursor));
        cmd(&f.g, i == 2 ? 0x0c : 0x6b, NULL, 0);
        CHECK(f.g.de == (i != 2));
        cmd(&f.g, reset_commands[i], NULL, 0);
        CHECK(f.g.ead == 0 && f.g.mask == 0);
        CHECK(f.g.de == (i == 2));
    }
}

static void
egc_setup(void)
{
    pc98_video_init(&v, PC98_MODEL_VX);
    pc98_video_out8(&v, 0x7c, 0x80);
    pc98_video_out8(&v, 0x6a, 7);
    pc98_video_out8(&v, 0x6a, 5);
    pc98_video_out8(&v, 0x6a, 6);
    pc98_video_out16(&v, 0x4a0, 0xfff0);
    pc98_video_out16(&v, 0x4a2, 0x00ff);
    pc98_video_out16(&v, 0x4a8, 0xffff);
    pc98_video_out16(&v, 0x4ac, 0);
    pc98_video_out16(&v, 0x4ae, 15);
}
static uint16_t
reverse_bytes(uint16_t x)
{
    x = (uint16_t) (((x & 0x5555) << 1) | ((x >> 1) & 0x5555));
    x = (uint16_t) (((x & 0x3333) << 2) | ((x >> 2) & 0x3333));
    return (uint16_t) (((x & 0x0f0f) << 4) | ((x >> 4) & 0x0f0f));
}
static const uint16_t old_d[4] = { 0xa55a, 0xc33c, 0xf00f, 0x6996 };
static void
seed_destination(unsigned off)
{
    for (unsigned plane = 0; plane < 4; plane++) {
        v.gvram[0][plane][off] = reverse_bytes(old_d[plane]);
        v.egc.pat[plane]       = reverse_bytes((uint16_t) (0x1357 + plane));
    }
}
static void
egc_capture(void)
{
    egc_setup();
    seed_destination(0);
    pc98_video_out16(&v, 0x4a4, 0x0200); /* Compare=0, PLOAD_W, direct CPU. */
    pc98_gvram_write16(&v, 0, 0, 0, 0xffff);
    for (unsigned i = 0; i < 4; i++)
        CHECK(v.egc.pat[i] == reverse_bytes(old_d[i]));
}
static void
egc_use_captured_pattern(void)
{
    egc_setup();
    seed_destination(0);
    pc98_video_out16(&v, 0x4a4, 0x0200);
    pc98_gvram_write16(&v, 0, 0, 0, 0xffff);
    pc98_video_out16(&v, 0x4a4, 0x1000); /* Direct P on a later write. */
    pc98_video_out16(&v, 0x4ae, 15);
    pc98_gvram_write16(&v, 0, 1, 0, 0xffff);
    for (unsigned i = 0; i < 4; i++)
        CHECK(v.gvram[0][i][1] == reverse_bytes(old_d[i]));
}
static void
egc_prewrite_rop(void)
{
    egc_setup();
    seed_destination(0);
    pc98_video_out16(&v, 0x4a4, 0x0af0); /* ROP S, PLOAD_W. */
    pc98_gvram_write16(&v, 0, 0, 0xffff, 0xffff);
    for (unsigned i = 0; i < 4; i++)
        CHECK(v.egc.pat[i] == reverse_bytes(old_d[i]));
}
static void
egc_pattern_capture_between_rows(void)
{
    egc_setup();
    pc98_video_out16(&v, 0x4ac, 0x0080); /* Start eight pixels into the word. */
    pc98_video_out16(&v, 0x4ae, 18);     /* Draw 19 pixels per row. */

    for (unsigned row = 0; row < 2; row++) {
        const unsigned off = 1 + row * 40;
        const uint16_t pattern = row ? 0x5555 : 0xaaaa;
        v.gvram[0][0][0] = pattern;
        v.gvram[0][0][off] = 0x1111;
        v.gvram[0][0][off + 1] = 0x1111;

        pc98_video_out16(&v, 0x4a4, 0x0acc); /* Capture P; preserve D. */
        pc98_gvram_write16(&v, 0, 0, 0, 0xffff);
        pc98_video_out16(&v, 0x4a4, 0x0caa); /* Draw P with the CPU shifter active. */
        pc98_gvram_write16(&v, 0, off, 0, 0xffff);
        pc98_gvram_write16(&v, 0, off + 1, 0, 0xffff);

        CHECK(v.gvram[0][0][0] == pattern);
        CHECK(v.gvram[0][0][off] == (uint16_t) (0x0011 | (pattern & 0xff00)));
        CHECK(v.gvram[0][0][off + 1] == (uint16_t) (0x1000 | (pattern & 0x07ff)));
        CHECK(v.egc.first && v.egc.count == 19);
    }
    pc98_video_destroy(&v);
}

static void
egc_rop_with_shifted_read_pattern(void)
{
    egc_setup();
    for (unsigned i = 0; i < 4; i++) {
        v.gvram[0][i][0] = (uint16_t) (0x0020u << i);
        v.gvram[0][i][1] = 0x8001;
    }
    pc98_video_out16(&v, 0x4ac, 0x0040); /* Shift source right four pixels. */
    pc98_video_out16(&v, 0x4a4, 0x29be); /* VRAM source, PLOAD_R, ROP. */
    (void) pc98_gvram_read16(&v, 0, 0, 0xffff);
    pc98_gvram_write16(&v, 0, 1, 0, 0xffff);
    for (unsigned i = 0; i < 4; i++) {
        CHECK(v.gvram[0][i][1] == (uint16_t) (0x8001u | (0x0200u << i)));
        CHECK(v.egc.pat[i] == (uint16_t) (0x0020u << i));
    }
    pc98_video_destroy(&v);
}

static void
egc_read_and_byte_latches(void)
{
    egc_setup();
    seed_destination(0);
    uint16_t saved[4];
    memcpy(saved, v.egc.pat, sizeof(saved));
    pc98_video_out16(&v, 0x4a2, 0x02ff);
    pc98_video_out16(&v, 0x4a4, 0x0100);
    CHECK(pc98_gvram_read16(&v, 0, 0, 0xffff) == old_d[2]);
    for (unsigned i = 0; i < 4; i++)
        CHECK(v.egc.pat[i] == (i == 2 ? reverse_bytes(old_d[i]) : saved[i]));
    memcpy(saved, v.egc.pat, sizeof(saved));
    pc98_video_out16(&v, 0x4a0, 0xfff4); /* Inhibit green. */
    pc98_video_out16(&v, 0x4a4, 0x0200);
    pc98_gvram_write8(&v, 0, 0, 0);
    for (unsigned i = 0; i < 4; i++)
        CHECK(v.egc.pat[i] == (i == 2 ? saved[i] : (uint16_t) ((saved[i] & 0xff00) | (reverse_bytes(old_d[i]) & 0xff))));
}
static void
rop_truth_table(void)
{
    /* All 256 Boolean functions, with all eight input tuples in parallel. */
    for (unsigned truth = 0; truth < 256; truth++)
        CHECK(pc98_egc_rop((uint8_t) truth, 0xf0f0, 0xaaaa, 0xcccc) == (uint16_t) (truth | (truth << 8)));
}

static void
clocked_drawing_and_fifo(void)
{
    init_gdc();
    uint8_t p = 40;
    upd7220_write(&f.g, 1, 0x47);
    upd7220_write(&f.g, 0, p);
    CHECK(!(gdc_status() & (UPD7220_SR_EMPTY | UPD7220_SR_DRAW)));
    CHECK(upd7220_read(&f.g, 1) == 0xff); /* Does not erase input. */
    upd7220_advance(&f.g, 11);
    CHECK(f.g.pitch == 40 && (gdc_status() & UPD7220_SR_EMPTY));
    upd7220_advance(&f.g, 1);
    f.g.mask = 1;
    figs(&f.g, 0, 2, 7, 8, 8, 0x3fff, 0x3fff);
    upd7220_write(&f.g, 1, 0x6c);
    CHECK(f.writes == 0);
    upd7220_advance(&f.g, 18);
    CHECK((gdc_status() & UPD7220_SR_DRAW) && f.writes == 0);
    upd7220_advance(&f.g, 4);
    CHECK(f.writes == 1 && f.ram[0] == 1 && f.g.mask == 2);
    /* Overflow discards the oldest command (START) and keeps PITCH last. */
    upd7220_write(&f.g, 1, 0x6b);
    for (unsigned i = 1; i < 15; i++)
        upd7220_write(&f.g, 1, 0x46);
    CHECK(!(gdc_status() & UPD7220_SR_FULL));
    upd7220_write(&f.g, 1, 0x46);
    CHECK(gdc_status() & UPD7220_SR_FULL);
    upd7220_write(&f.g, 1, 0x47);
    CHECK(gdc_status() & UPD7220_SR_FULL);
    upd7220_advance(&f.g, 27);
    CHECK(f.writes == 7 && (gdc_status() & UPD7220_SR_DRAW));
    upd7220_advance(&f.g, 1);
    CHECK(f.writes == 8 && !(gdc_status() & UPD7220_SR_DRAW));
    CHECK(!(gdc_status() & (UPD7220_SR_FULL | UPD7220_SR_EMPTY)));
    settle(&f.g);
    CHECK((gdc_status() & UPD7220_SR_EMPTY) && !f.g.de && f.g.pitch == 40);
    upd7220_write(&f.g, 0, 42);
    settle(&f.g);
    CHECK(f.g.pitch == 42);
}
static void
work_scaling_and_wdat(void)
{
    init_gdc();
    figs(&f.g, 0, 2, 63, 8, 8, 0x3fff, 0x3fff);
    uint8_t curs[] = { 0, 0, 8 }; /* 7220A raw bitmap write gate. */
    cmd(&f.g, 0x49, curs, 3);
    uint8_t mask[] = { 0xff, 0xff };
    cmd(&f.g, 0x4a, mask, 2);
    uint8_t word[] = { 0x5a, 0xa5 };
    upd7220_write(&f.g, 1, 0x20);
    upd7220_write(&f.g, 0, word[0]);
    upd7220_write(&f.g, 0, word[1]);
    upd7220_advance(&f.g, 18 + 4 * 63);
    CHECK(f.writes == 63 && (gdc_status() & UPD7220_SR_DRAW));
    upd7220_advance(&f.g, 4);
    CHECK(f.writes == 64 && !(gdc_status() & UPD7220_SR_DRAW));
    CHECK(f.ram[0] == 0xa55a && f.ram[63] == 0xa55a && f.g.ead == 64);
    CHECK(f.g.figs.dc == 0);
    upd7220_write(&f.g, 0, 0xaa);
    upd7220_write(&f.g, 0, 0x55);
    settle(&f.g);
    CHECK(f.writes == 65 && f.ram[64] == 0x55aa);
}
static void
reset_recovers_full_fifo(void)
{
    init_gdc();
    figs(&f.g, 0, 2, 999, 8, 8, 0x3fff, 0x3fff);
    upd7220_write(&f.g, 1, 0x6c);
    upd7220_advance(&f.g, 22);
    for (unsigned i = 0; i < 16; i++)
        upd7220_write(&f.g, 1, 0x46);
    upd7220_write(&f.g, 1, 0);
    CHECK((gdc_status() & (UPD7220_SR_EMPTY | UPD7220_SR_DRAW | UPD7220_SR_DMA)) == UPD7220_SR_EMPTY);
    settle(&f.g);
    CHECK(f.writes == 1 && f.g.ead == 0 && f.g.mask == 0);
}
static void
rdat_refill_and_abort(void)
{
    for (unsigned type = 0; type < 4; type++) {
        init_gdc();
        for (unsigned i = 0; i < 32; i++)
            f.ram[i] = (uint16_t) (0xb000 + i);
        figs(&f.g, 0, 2, 19, 8, 8, 0x3fff, 0x3fff);
        cmd(&f.g, (uint8_t) (0xa0 | (type << 3)), NULL, 0);
        /* A8h uses the same two-byte FIFO refill as A0h. */
        CHECK(f.g.fifo_count == (type < 2 ? 15 : 16) && (gdc_status() & UPD7220_SR_DRDY));
        if (type < 2) {
            CHECK(upd7220_read(&f.g, 1) == 0);
            CHECK(!(gdc_status() & UPD7220_SR_DRDY));
            upd7220_advance(&f.g, 3);
            CHECK(f.g.fifo_count == 15 && upd7220_read(&f.g, 1) == 0xff);
            upd7220_advance(&f.g, 1);
            CHECK(f.g.fifo_count == 14 && (gdc_status() & UPD7220_SR_DRDY));
            CHECK(upd7220_read(&f.g, 1) == 0xb0);
            upd7220_advance(&f.g, 4);
            CHECK(f.g.fifo_count == 15 && (gdc_status() & UPD7220_SR_DRDY));
        }
        /* CURD replaces unread output; it must not inherit RDAT's count. */
        cmd(&f.g, 0xe0, NULL, 0);
        CHECK(f.g.transfer_words_left == 0 && f.g.fifo_count == 4);
        for (unsigned i = 0; i < 5; i++) {
            CHECK(gdc_status() & UPD7220_SR_DRDY);
            (void) upd7220_read(&f.g, 1);
            upd7220_advance(&f.g, 4);
        }
        CHECK((gdc_status() & (UPD7220_SR_EMPTY | UPD7220_SR_DRDY)) == UPD7220_SR_EMPTY);
    }
}
static void
dma_word_addresses_and_reset(void)
{
    init_gdc();
    f.ram[0] = 0x1234;
    f.ram[1] = 0xabcd;
    figs(&f.g, 0, 2, 0, 2, 1, 0x3fff, 0x3fff);
    cmd(&f.g, 0xa4, NULL, 0);
    CHECK(f.drq == 1);
    CHECK(upd7220_dack_read(&f.g) == 0x34);
    CHECK(upd7220_dack_read(&f.g) == 0x12);
    CHECK(f.g.ead == 1 && f.g.mask == 0xffff);
    CHECK(upd7220_dack_read(&f.g) == 0xcd);
    CHECK(upd7220_dack_read(&f.g) == 0xab && f.drq == 0);
    cmd(&f.g, 0x24, NULL, 0);
    upd7220_write(&f.g, 1, 0);
    CHECK(f.drq == 0 && f.g.dma_bytes_left == 0);
    cmd(&f.g, 0x24, NULL, 0);
    CHECK(f.drq == 1);
    upd7220_reset(&f.g);
    CHECK(f.drq == 0 && gdc_status() == UPD7220_SR_EMPTY && f.g.mask == 0xffff);
}

static void
nec_dma_rectangles(void)
{
    /* Word DMAW examples from NEC Design Manual 4.21.3. */
    const unsigned start = 0x200;
    const uint8_t cursor[] = { 0, 2, 0 };
    const uint8_t mask[]   = { 0xff, 0xff };
    const int across[]    = { 40, 41, 1, -39, -40, -41, -1, 39 };
    const int between[]   = { -1, 39, 40, 41, 1, -39, -40, -41 };
    for (unsigned dir = 0; dir < 8; dir++) {
        init_gdc();
        cmd(&f.g, 0x49, cursor, sizeof(cursor));
        cmd(&f.g, 0x4a, mask, sizeof(mask));
        figs(&f.g, 0, dir, 5, 3, 0, 0x3fff, 0x3fff);
        cmd(&f.g, 0x24, NULL, 0);
        for (unsigned byte = 1; byte <= 24; byte++) {
            CHECK(f.drq);
            upd7220_dack_write(&f.g, (uint8_t) byte);
            upd7220_advance(&f.g, 4);
        }
        CHECK(!f.drq && f.writes == 12 && !(gdc_status() & UPD7220_SR_DMA));
        for (int row = 0; row < 6; row++) {
            const int addr = (int) start + row * between[dir];
            const unsigned lo = 4 * (unsigned) row + 1;
            CHECK(f.ram[addr] == (lo | ((lo + 1) << 8)));
            CHECK(f.ram[addr + across[dir]] == ((lo + 2) | ((lo + 3) << 8)));
        }
        cmd(&f.g, 0x49, cursor, sizeof(cursor));
        cmd(&f.g, 0x4a, mask, sizeof(mask));
        figs(&f.g, 0, dir, 5, 2, 1, 0x3fff, 0x3fff);
        cmd(&f.g, 0xa4, NULL, 0);
        for (unsigned byte = 1; byte <= 24; byte++) {
            CHECK(f.drq && upd7220_dack_read(&f.g) == byte);
            upd7220_advance(&f.g, 4);
        }
        CHECK(!f.drq && !(gdc_status() & UPD7220_SR_DMA));
    }
    for (unsigned lane = 0; lane < 2; lane++) {
        init_gdc();
        f.ram[0] = f.ram[1] = f.ram[2] = 0xa55a;
        f.ram[40] = f.ram[41] = f.ram[42] = 0xa55a;
        figs(&f.g, 0, 2, 1, 2, 0, 0x3fff, 0x3fff);
        cmd(&f.g, (uint8_t) (0x34 | (lane << 3)), NULL, 0);
        for (unsigned byte = 1; byte <= 6; byte++)
            upd7220_dack_write(&f.g, (uint8_t) byte);
        CHECK(!f.drq && f.writes == 6);
        CHECK(f.ram[3] == 0 && f.ram[40] == (lane ? 0x045a : 0xa504));
        f.g.ead = 0;
        cmd(&f.g, (uint8_t) (0xb4 | (lane << 3)), NULL, 0);
        for (unsigned byte = 1; byte <= 6; byte++)
            CHECK(f.drq && upd7220_dack_read(&f.g) == byte);
        CHECK(!f.drq);
    }
}

static void
nec_light_pen_and_cursor_readback(void)
{
    init_gdc();
    upd7220_set_bus_position(&f.g, 12, 4);
    upd7220_lpen(&f.g, 1, 0x23456);
    CHECK(!(gdc_status() & UPD7220_SR_LPEN));
    upd7220_lpen(&f.g, 0, 0);
    upd7220_lpen(&f.g, 1, 0x23456);
    CHECK(!(gdc_status() & UPD7220_SR_LPEN)); /* Same field. */
    upd7220_lpen(&f.g, 0, 0);
    upd7220_set_retrace(&f.g, 0, 1, 1);
    upd7220_set_retrace(&f.g, 0, 0, 0);
    upd7220_set_bus_position(&f.g, 14, 4);
    upd7220_lpen(&f.g, 1, 0x23456);
    CHECK(!(gdc_status() & UPD7220_SR_LPEN)); /* Different raster position. */
    upd7220_lpen(&f.g, 0, 0);
    for (unsigned field = 0; field < 2; field++) {
        upd7220_set_retrace(&f.g, 0, 1, 1);
        upd7220_set_retrace(&f.g, 0, 0, 0);
    }
    upd7220_lpen(&f.g, 1, 0x23456);
    CHECK(!(gdc_status() & UPD7220_SR_LPEN)); /* Skipped field. */
    upd7220_lpen(&f.g, 0, 0);
    upd7220_set_retrace(&f.g, 0, 1, 1);
    upd7220_set_retrace(&f.g, 0, 0, 0);
    upd7220_lpen(&f.g, 1, 0x23456);
    CHECK(gdc_status() & UPD7220_SR_LPEN);
    cmd(&f.g, 0xc0, NULL, 0);
    CHECK(!(gdc_status() & UPD7220_SR_LPEN));
    CHECK(upd7220_read(&f.g, 1) == 0x56);
    upd7220_advance(&f.g, 4);
    CHECK(upd7220_read(&f.g, 1) == 0x34);
    upd7220_advance(&f.g, 4);
    CHECK(upd7220_read(&f.g, 1) == 0x02);

    const uint8_t cursor[] = { 0x21, 0x43, 0x12 };
    cmd(&f.g, 0x49, cursor, sizeof(cursor));
    upd7220_write(&f.g, 1, 0xe0);
    upd7220_advance(&f.g, 17);
    CHECK(!(gdc_status() & UPD7220_SR_DRDY));
    upd7220_advance(&f.g, 1);
    CHECK(gdc_status() & UPD7220_SR_DRDY);
    CHECK(upd7220_read(&f.g, 1) == 0x21);
    upd7220_advance(&f.g, 3);
    CHECK(!(gdc_status() & UPD7220_SR_DRDY));
    CHECK(upd7220_read(&f.g, 1) == 0xff);
    upd7220_advance(&f.g, 1);
    CHECK(upd7220_read(&f.g, 1) == 0x43);
    upd7220_write(&f.g, 1, 0x00); /* Reset while the next byte is in flight. */
    settle(&f.g);
    CHECK(gdc_status() == UPD7220_SR_EMPTY && upd7220_read(&f.g, 1) == 0xff);
}

static void
nec_draw_wait(void)
{
    const uint8_t sync[] = { 2, 38, 0x43, 12, 0x82, 7, 0x90, 0x65 };
    init_gdc();
    cmd(&f.g, 0x0f, sync, sizeof(sync));
    figs(&f.g, 0, 2, 4, 8, 8, 0x3fff, 0x3fff);
    upd7220_lpen(&f.g, 1, 0);
    upd7220_advance(&f.g, 5);
    cmd(&f.g, 0x6c, NULL, 0);
    CHECK(!f.writes && !upd7220_next_event(&f.g));
    CHECK(!(gdc_status() & UPD7220_SR_LPEN));
    upd7220_lpen(&f.g, 0, 0);
    upd7220_advance(&f.g, 4);
    CHECK(f.writes == 1);
    upd7220_lpen(&f.g, 1, 0);
    upd7220_advance(&f.g, 4);
    CHECK(f.writes == 2 && upd7220_next_event(&f.g) == 4);
    settle(&f.g);
    CHECK(f.writes == 3 && !upd7220_next_event(&f.g));
    upd7220_lpen(&f.g, 0, 0);
    settle(&f.g);
    CHECK(f.writes == 5 && !(gdc_status() & UPD7220_SR_DRAW));
}

static void
nec_figure_patterns(void)
{
    /* NEC Design Manual Figure 4.26, in ascending PRAM address order. */
    const uint8_t glyph[] = { 0, 0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x1f };
    const uint16_t rows[] = { 0x1f, 1, 1, 0xf, 1, 1, 0x1f };
    const uint8_t cursor[] = { 0x40, 0, 0x40 };
    init_gdc();
    cmd(&f.g, 0x78, glyph, sizeof(glyph));
    cmd(&f.g, 0x49, cursor, sizeof(cursor));
    figs(&f.g, 2, 6, 6, 5, 5, 0x3fff, 0x3fff);
    cmd(&f.g, 0x23, NULL, 0);
    cmd(&f.g, 0x68, NULL, 0);
    CHECK(f.writes == 35);
    for (unsigned row = 0; row < sizeof(rows) / sizeof(rows[0]); row++)
        CHECK(f.ram[0x40 + row * 40] == rows[row]);

    init_gdc();
    const uint8_t pattern[] = { 0x08, 0x80 };
    const uint8_t rect_cursor[] = { 0xe0, 1, 0 };
    cmd(&f.g, 0x78, pattern, sizeof(pattern));
    cmd(&f.g, 0x49, rect_cursor, sizeof(rect_cursor));
    figs(&f.g, 8, 2, 3, 3, 6, 0x3fff, 3);
    cmd(&f.g, 0x6c, NULL, 0);
    CHECK(f.writes == 18);
    CHECK(f.ram[12 * 40] == 8); /* Pattern bit 3 on the first corner. */
    CHECK(f.ram[9 * 40] == 1);  /* Pattern bit 15 on the fourth side. */
}

static void
nec_unsigned_vector_d1(void)
{
    const uint8_t sync[] = { 2, 62, 0x43, 12, 0x42, 7, 0x90, 0x65 };
    const uint8_t cursor[] = { 0, 0, 0 };
    const uint8_t pitch = 64;
    init_gdc();
    cmd(&f.g, 0x0f, sync, sizeof(sync));
    cmd(&f.g, 0x47, &pitch, 1); /* PH from SYNC plus 64 words. */
    cmd(&f.g, 0x49, cursor, sizeof(cursor));
    CHECK(f.g.pitch == 320);
    figs(&f.g, 1, 0, 5500, 2900, 0x3fff + 1 - 2600, 8400, 0x3fff);
    upd7220_write(&f.g, 1, 0x6c);
    upd7220_advance(&f.g, 18 + 4 * 5);
    /* User's Manual 4-12, nearest dependent coordinate for 4200/5500. */
    CHECK(f.ram[0] == 1 && f.ram[320] == 2 && f.ram[640] == 4 && f.ram[960] == 4);
    CHECK(f.writes == 5 && f.ram[1280] == 8);
    settle(&f.g);
    CHECK(f.writes == 5501);
}

static void
nec_vector_wrap(void)
{
    /* CURD masks measured on a uPD72020. With DIR=0 each diagonal step
     * rotates the mask left once, including the step after the last dot. */
    static const struct {
        uint16_t dc, d, d2, d1, mask;
    } cases[] = {
        { 4, 0x3fff, 0,             0x3fff, 0x0001 },
        { 4, 0x2000, 0,             0x3fff, 0x0010 },
        { 4, 0x3ffe, 0,             0x2000, 0x0010 },
        { 4, 0x3ffe, 0,             0x2002, 0x0008 },
        { 4, 1679,   0x4000 - 5042, 8400,   0x0004 },
        { 5, 1679,   0x4000 - 5042, 8400,   0x0008 }
    };
    const uint8_t cursor[]  = { 0, 0x90, 0 };
    const uint8_t partial[] = { 0x08, 4, 0, 0xff, 0x3f, 0, 0 };

    upd7220_init(&f.g, upd72020, &f, rd, wr);
    f.g.mode  = 2;
    f.g.pitch = 40;
    cmd(&f.g, 0x49, cursor, sizeof(cursor));
    cmd(&f.g, 0x4c, partial, sizeof(partial)); /* Omit D1. */
    cmd(&f.g, 0x6c, NULL, 0);
    CHECK(f.g.mask == 0x0001);

    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        cmd(&f.g, 0x49, cursor, sizeof(cursor));
        figs(&f.g, 1, 0, cases[i].dc, cases[i].d, cases[i].d2, cases[i].d1, 0x3fff);
        cmd(&f.g, 0x6c, NULL, 0);
        CHECK(f.g.mask == cases[i].mask);
    }
}

static void
nec_arc_steps(void)
{
    /* CURD masks measured on a uPD72020 with DIR=0 and DM=0. */
    static const struct {
        uint16_t dc, d, d2, d1, mask;
    } cases[] = {
        {  3, 15,     30, 0x3fff, 0x0002 }, /* 14, 11, 6, -1: first diagonal */
        {  8, 15,     30, 0x3fff, 0x0008 },
        {  8, 15,     30, 0x3ffb, 0x0010 },
        { 10, 15,     18, 0x3fff, 0x0040 },
        {  1, 0x3fff,  4, 0x3fff, 0x0004 },
        {  1, 0x3fff,  5, 0x3fff, 0x0002 }, /* Second sum is zero. */
        {  1, 0x1fff,  0,      1, 0x0002 }, /* Wrap to -8192 and back. */
        {  1, 0x1fff,  0,      2, 0x0004 }
    };
    const uint8_t cursor[] = { 0, 0x50, 0 };

    upd7220_init(&f.g, upd72020, &f, rd, wr);
    f.g.mode  = 2;
    f.g.pitch = 40;
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        cmd(&f.g, 0x49, cursor, sizeof(cursor));
        figs(&f.g, 4, 0, cases[i].dc, cases[i].d, cases[i].d2, cases[i].d1, 0);
        cmd(&f.g, 0x6c, NULL, 0);
        CHECK(f.g.ead == 0x5000u + 40u * (cases[i].dc + 1u));
        CHECK(f.g.mask == cases[i].mask);
    }
}

static void
nec_arc_default_dm(void)
{
    /* With DM omitted, only the last dot of a full-length arc is drawn. */
    const uint8_t cursor[]  = { 0, 0x50, 0 };
    uint8_t       partial[] = { 0x20, 0xfe, 0x3f, 15, 0, 30, 0, 0xff, 0x3f };

    upd7220_init(&f.g, upd72020, &f, rd, wr);
    f.g.mode  = 2;
    f.g.pitch = 2;
    f.writes  = 0;
    cmd(&f.g, 0x49, cursor, sizeof(cursor));
    cmd(&f.g, 0x4c, partial, sizeof(partial));
    cmd(&f.g, 0x6c, NULL, 0);
    CHECK(f.writes == 0 && f.g.ead == 0xd1e5 && f.g.mask == 0x0004);

    partial[1]    = 0xff; /* DC = 0x3fff. */
    f.g.pattern   = 0xffff;
    f.ram[0xd1e5] = 0;
    cmd(&f.g, 0x49, cursor, sizeof(cursor));
    cmd(&f.g, 0x4c, partial, sizeof(partial));
    cmd(&f.g, 0x6c, NULL, 0);
    CHECK(f.writes == 1 && f.ram[0xd1e5] == 0x0004);
    CHECK(f.g.ead == 0xd1e7 && f.g.mask == 0x0004);
}

static void
long_parameter_stream(void)
{
    init_gdc();
    cmd(&f.g, 0x78, NULL, 0);
    for (unsigned i = 0; i < 300; i++) {
        upd7220_write(&f.g, 0, (uint8_t) i);
        settle(&f.g);
        if (i == 7)
            CHECK(f.g.ra[8] == 0 && f.g.ra[15] == 7);
    }
    CHECK(f.g.param_ptr == sizeof(f.g.pr));
    /* The parser saturates but the four-bit PRAM pointer keeps wrapping.
     * Writes 284..299 are the last complete window, starting at RA4. */
    CHECK(f.g.ra_addr == 4);
    for (unsigned i = 284; i < 300; i++)
        CHECK(f.g.ra[(8 + i) & 15] == (uint8_t) i);
    CHECK(f.g.pattern == 0xffff);
    cmd(&f.g, 0x6c, NULL, 0);
    CHECK(f.g.pattern == 0x2120);
    uint8_t p = 17;
    cmd(&f.g, 0x47, &p, 1);
    CHECK(f.g.pitch == 17);
}

static void
rectangle_counters(void)
{
    /* PC-9821V200 graphics GDC, RDAT98 1.4 and 1.6. Start at 7FC0h,
     * dAD=4, DIR=2. The last four words are rows 0, -1, -2 and -3. */
    static const struct {
        uint16_t dc, d, d2, d1, dm, ead, mask, rows[4];
    } cases[] = {
        { 0, 5, 3, 0x3fff, 5, 0x7fc0, 0x0200, { 0x01f0 } },
        { 1, 5, 3, 0x3fff, 5, 0x7f48, 0x0200, { 0x03f0, 0x0200, 0x0200 } },
        { 2, 5, 3, 0x3fff, 1, 0x7f98, 0x0040, { 0x03f0, 0x0380 } },
        { 3, 5, 3, 0x3fff, 5, 0x7fc0, 0x0010, { 0x03f0, 0x0210, 0x0210, 0x03f0 } },
        { 4, 5, 3, 0x3fff, 2, 0x7fc0, 0x0200, { 0x03f0, 0x0240, 0x03c0 } },
        { 3, 6, 4, 0x3ffe, 2, 0x7fc0, 0x0040, { 0x00f0, 0x00c0, 0x00c0 } }
    };
    const uint8_t cursor[] = { 0xc0, 0x7f, 0x40 };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        init_gdc_model(upd72020);
        cmd(&f.g, 0x49, cursor, sizeof(cursor));
        figs(&f.g, 8, 2, cases[i].dc, cases[i].d, cases[i].d2, cases[i].d1, cases[i].dm);
        cmd(&f.g, 0x6c, NULL, 0);
        CHECK(!(gdc_status() & UPD7220_SR_DRAW));
        CHECK(f.g.ead == cases[i].ead && f.g.mask == cases[i].mask);
        for (unsigned row = 0; row < 4; row++)
            CHECK(f.ram[0x7fc0 - row * 40] == cases[i].rows[row]);
    }
}

static void
rectangle_wrap(void)
{
    /* RDAT98 1.7 on the uPD72020. D=5, D1=-3 passes through negative
     * values before reaching zero. A zero in D, D2 or DM takes a full
     * counter period, including when the value is loaded at a corner. */
    static const struct {
        uint16_t dir, dc, d, d2, d1, dm, writes, ead, mask;
    } cases[] = {
        { 2, 0, 5, 0, 0x3ffd, 0,  5463, 0x7fd5, 0x0800 },
        { 2, 0, 0, 0, 0x3ffc, 0,  4096, 0x7f80, 0x0010 },
        { 0, 1, 4, 0, 0x3ffc, 4,  4097, 0x7fa8, 0x0010 },
        { 0, 2, 4, 4, 0x3ffc, 0,  4098, 0x7f80, 0x0010 },
        { 2, 0, 4, 0, 0x0004, 0,  4095, 0x7f80, 0x0008 },
        { 2, 0, 0, 0, 0x3fff, 0, 16384, 0x8280, 0x0010 }
    };
    const uint8_t cursor[] = { 0x80, 0x7e, 0x40 };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        init_gdc_model(upd72020);
        cmd(&f.g, 0x49, cursor, sizeof(cursor));
        figs(&f.g, 8, cases[i].dir, cases[i].dc, cases[i].d, cases[i].d2, cases[i].d1, cases[i].dm);
        cmd(&f.g, 0x6c, NULL, 0);
        CHECK(!(gdc_status() & UPD7220_SR_DRAW));
        CHECK(f.writes == cases[i].writes);
        CHECK(f.g.ead == cases[i].ead && f.g.mask == cases[i].mask);
    }
}

static void
rectangle_busy(void)
{
    /* RDAT98 1.7 cases N and P still had DRAW set at the polling limit.
     * Neither counter can reach zero. RESET must still interrupt drawing. */
    const uint8_t cursor[] = { 0x80, 0x7e, 0x40 };
    for (unsigned i = 0; i < 2; i++) {
        init_gdc_model(upd72020);
        cmd(&f.g, 0x49, cursor, sizeof(cursor));
        figs(&f.g, 8, 2, 0, i ? 4 : 5, 0, i ? 0 : 0x3ffe, 0);
        upd7220_write(&f.g, 1, 0x6c);
        upd7220_advance(&f.g, 18 + 4 * 16384);
        CHECK(f.writes == 16384 && (gdc_status() & UPD7220_SR_DRAW));
        upd7220_advance(&f.g, 4);
        CHECK(f.writes == 16385);
        cmd(&f.g, 0x00, NULL, 0);
        CHECK(f.writes == 16385 && !(gdc_status() & UPD7220_SR_DRAW));
    }
}

static void
rectangle_and_character_timing(void)
{
    init_gdc();
    figs(&f.g, 8, 2, 3, 11, 9, 0x3fff, 11);
    upd7220_write(&f.g, 1, 0x6c);
    upd7220_advance(&f.g, 18 + 4 * 40 - 1);
    CHECK(f.writes == 39 && (gdc_status() & UPD7220_SR_DRAW));
    upd7220_advance(&f.g, 1);
    CHECK(f.writes == 40 && !(gdc_status() & UPD7220_SR_DRAW));

    uint8_t zoom = 2;
    cmd(&f.g, 0x46, &zoom, 1);
    figs(&f.g, 2, 2, 5, 8, 8, 0x3fff, 0x3fff);
    upd7220_write(&f.g, 1, 0x68);
    upd7220_advance(&f.g, 16 + 4 * 432 + 6 * 17 - 1);
    CHECK(f.writes == 471 && (gdc_status() & UPD7220_SR_DRAW));
    upd7220_advance(&f.g, 1);
    CHECK(f.writes == 472 && !(gdc_status() & UPD7220_SR_DRAW));

    /* Display zoom lengthens memory cycles separately from character zoom. */
    zoom = 0x20;
    cmd(&f.g, 0x46, &zoom, 1);
    figs(&f.g, 0, 2, 0, 8, 8, 0x3fff, 0x3fff);
    upd7220_write(&f.g, 1, 0x6c);
    upd7220_advance(&f.g, 23);
    CHECK(f.writes == 472 && (gdc_status() & UPD7220_SR_DRAW));
    upd7220_advance(&f.g, 1);
    CHECK(f.writes == 473 && !(gdc_status() & UPD7220_SR_DRAW));
}

static void
bus_fixture(unsigned mode, unsigned line, unsigned h, unsigned zoom)
{
    init_gdc();
    f.g.aw   = 40;
    f.g.hfp  = 4;
    f.g.hs   = 4;
    f.g.hbp  = 5;
    f.g.vbp  = 25;
    f.g.al   = 400;
    f.g.vfp  = 7;
    f.g.vs   = 8;
    f.g.mode = (uint8_t) mode;
    f.g.de   = 1;
    f.g.disp = (uint8_t) zoom;
    upd7220_enable_bus_timing(&f.g, 1);
    upd7220_set_bus_position(&f.g, h, (uint16_t) line);
}

static void
nec_sync_counts(void)
{
    const uint8_t sync[]  = { 0x02, 0x4e, 0x43, 0x0c, 0x02, 0x47, 0x90, 0x65 };
    const uint8_t reset[] = { 0x02, 0xff, 0x03, 0x0c, 0x42, 0x80, 0, 0 };

    init_gdc();
    cmd(&f.g, 0x0f, sync, sizeof(sync));
    CHECK(f.g.aw == 80 && f.g.pitch == 0x4e);
    CHECK(f.g.al == 400 && f.g.vfp == 7 && f.g.vbp == 25 && f.g.vs == 2);

    cmd(&f.g, 0x00, reset, sizeof(reset));
    CHECK(f.g.aw == 256 && f.g.pitch == 0x1ff);
    CHECK(f.g.al == 1024 && f.g.vfp == 64 && f.g.vbp == 64 && f.g.vs == 32);
    CHECK(f.g.vh == 1);
}

static void
nec_cchar_blink_rate(void)
{
    const uint8_t full[] = { 0x8f, 0x40, 0x7e };
    const uint8_t edit[] = { 0x8f, 0x82, 0x38 };

    init_gdc();
    cmd(&f.g, 0x4b, full, sizeof(full));
    CHECK(f.g.br == 25 && f.g.cbot == 15);
    cmd(&f.g, 0x4b, edit, 2);
    CHECK(f.g.br == 26 && f.g.ctop == 2 && f.g.cbot == 15);
    cmd(&f.g, 0x4b, edit, sizeof(edit));
    CHECK(f.g.br == 2 && f.g.cbot == 7);
}

static void
nec_mode_only_sync(void)
{
    bus_fixture(2, 25, 0, 0);
    const uint8_t mode = 0x12;
    const uint8_t pitch = 42;
    cmd(&f.g, 0x47, &pitch, 1);
    cmd(&f.g, 0x0f, &mode, 1);
    CHECK(f.g.aw == 40 && f.g.al == 400 && f.g.pitch == 42);
    upd7220_set_bus_position(&f.g, 0, 25);
    upd7220_write(&f.g, 1, 0x6c);
    upd7220_advance(&f.g, 83);
    CHECK(f.writes == 0 && (gdc_status() & UPD7220_SR_DRAW));
    upd7220_advance(&f.g, 1);
    CHECK(f.writes == 1);
}

/* An independent edge-by-edge oracle: each clock interval must be free,
 * with refresh taking precedence and flashless display owning AW. */
static int
reference_free(unsigned tick, unsigned mode, unsigned de)
{
    unsigned h = tick % 106, line = (tick / 106) % 440;
    if ((mode & 4) && h >= 88 && h < 96)
        return 0;
    return !(de && (mode & 16) && h < 80 && line >= 25 && line < 425);
}

static void
display_bus_arbitration(void)
{
    const unsigned modes[]  = { 2, 6, 18, 22 };
    const unsigned lines[]  = { 0, 24, 25, 424, 425, 439 };
    const unsigned starts[] = { 0, 1, 59, 61, 62, 63, 64, 65, 69, 77, 87, 105 };
    const unsigned zooms[]  = { 0, 1, 2, 15 };
    for (unsigned m = 0; m < 4; m++)
        for (unsigned l = 0; l < 6; l++)
            for (unsigned s = 0; s < 12; s++)
                for (unsigned z = 0; z < 4; z++)
                    for (unsigned de = 0; de < 2; de++) {
                        bus_fixture(modes[m], lines[l], starts[s], zooms[z]);
                        f.g.de           = (uint8_t) de;
                        unsigned initial = lines[l] * 106 + starts[s];
                        unsigned cost    = zooms[z] > 1 ? 2 * (zooms[z] + 1) : 4;
                        unsigned grant   = initial + 18; /* FIGD preparation. */
                        for (;; grant++) {
                            if (grant & 1)
                                continue;
                            unsigned free;
                            for (free = 0; free < cost; free++)
                                if (!reference_free(grant + free, modes[m], de))
                                    break;
                            if (free == cost)
                                break;
                        }
                        upd7220_write(&f.g, 1, 0x6c);
                        upd7220_advance(&f.g, grant - initial + cost - 1);
                        CHECK(f.writes == 0 && (gdc_status() & UPD7220_SR_DRAW));
                        upd7220_advance(&f.g, 1);
                        CHECK(f.writes == 1 && !(gdc_status() & UPD7220_SR_DRAW));
                        CHECK(f.g.bus_hclock == (grant + cost) % 106);
                        CHECK(f.g.bus_line == ((grant + cost) / 106) % 440);
                    }
}

static void
bus_chunk_invariance_and_reset(void)
{
    static fixture_t other;
    bus_fixture(22, 424, 17, 0);
    f.g.figs.dc = 999;
    upd7220_write(&f.g, 1, 0x6c);
    other          = f;
    other.g.opaque = &other;
    upd7220_advance(&f.g, 9000);
    for (unsigned i = 0; i < 9000; i++)
        upd7220_advance(&other.g, 1);
    /* Compare the output and timing, excluding callbacks and struct padding. */
    CHECK(f.writes == 1000 && other.writes == f.writes);
    CHECK(!memcmp(f.ram, other.ram, sizeof(f.ram)));
    CHECK(f.drq == other.drq && gdc_status() == upd7220_read(&other.g, 0));
    CHECK(upd7220_next_event(&f.g) == upd7220_next_event(&other.g));
    CHECK(f.g.bus_hclock == other.g.bus_hclock && f.g.bus_line == other.g.bus_line);
    CHECK(f.g.ead == other.g.ead && f.g.mask == other.g.mask);
    upd7220_advance(&f.g, 440u * 106u + 13u);
    CHECK(f.g.bus_hclock == (other.g.bus_hclock + 13u) % 106u);
    bus_fixture(22, 25, 0, 0);
    upd7220_write(&f.g, 1, 0x6c);
    upd7220_advance(&f.g, 18);
    CHECK(f.g.bus_waiting && !f.writes);
    upd7220_write(&f.g, 1, 0);
    upd7220_advance(&f.g, 1000);
    CHECK(!f.writes && !f.g.bus_waiting && !f.g.row_waiting);
    upd7220_reset(&f.g);
    CHECK(f.g.bus_timing_enabled && !f.g.bus_hclock && !f.g.bus_line);
}

static void
character_row_preparation(void)
{
    init_gdc();
    figs(&f.g, 2, 2, 1, 8, 8, 0x3fff, 0x3fff);
    upd7220_write(&f.g, 1, 0x68);
    upd7220_write(&f.g, 1, 0x47); /* Parser waits through the row gap. */
    upd7220_write(&f.g, 0, 77);
    upd7220_advance(&f.g, 16 + 8 * 4);
    CHECK(f.writes == 8 && !(gdc_status() & UPD7220_SR_DRAW));
    CHECK(!(gdc_status() & UPD7220_SR_EMPTY) && f.g.pitch == 40);
    upd7220_advance(&f.g, 5);
    CHECK(f.writes == 8 && !(gdc_status() & UPD7220_SR_DRAW));
    upd7220_advance(&f.g, 1);
    CHECK((gdc_status() & UPD7220_SR_DRAW) && f.writes == 8);
    upd7220_advance(&f.g, 8 * 4);
    CHECK(f.writes == 16 && !(gdc_status() & UPD7220_SR_DRAW));
    upd7220_advance(&f.g, 12);
    CHECK(f.g.pitch == 77);
}

static void
dma_blanking_windows(void)
{
    bus_fixture(22, 24, 61, 0);
    f.g.figs.d  = 0;
    f.g.figs.d2 = 0;
    upd7220_write(&f.g, 1, 0xa4);
    upd7220_advance(&f.g, 14); /* Back porch AW: two-byte request. */
    CHECK(f.drq && upd7220_next_event(&f.g) == 5);
    upd7220_advance(&f.g, 5);
    CHECK(!f.drq && f.g.dma_bytes_left == 2);
    CHECK(upd7220_dack_read(&f.g) == 0xff && f.g.dma_bytes_left == 2);
    upd7220_advance(&f.g, 26);
    CHECK(!f.drq && f.g.bus_line == 25); /* Flashless AL blocked. */
    upd7220_set_bus_position(&f.g, 0, 0);
    CHECK(f.drq);
    upd7220_dack_read(&f.g);
    upd7220_dack_read(&f.g);
    CHECK(!f.drq && !(gdc_status() & UPD7220_SR_DMA));
    bus_fixture(6, 25, 0, 0);
    f.g.figs.d = 1;
    upd7220_write(&f.g, 1, 0x24);
    upd7220_advance(&f.g, 12);
    CHECK(f.drq); /* Flash mode permits active display. */
    upd7220_set_bus_position(&f.g, 0, 432);
    CHECK(!f.drq); /* VFP/VS does not request DMA. */
    upd7220_set_bus_position(&f.g, 0, 0);
    upd7220_dack_write(&f.g, 0xaa);
    upd7220_dack_write(&f.g, 0x55);
    CHECK(f.ram[0] == 0x55aa && !f.drq);
}

static void
dma_immediate_ack_at_bus_edge(void *opaque, int level)
{
    fixture_t *t = opaque;
    t->drq = level;
    if (level)
        upd7220_dack_write(&t->g, 0x5a);
}

static void
dma_ack_preserves_command_clocks(void)
{
    for (unsigned single_step = 0; single_step < 2; single_step++) {
        bus_fixture(2, 0, 80, 0); /* Begin low-byte DMA during HBLANK. */
        f.g.figs.d = 0;
        f.g.drq_changed = dma_immediate_ack_at_bus_edge;
        upd7220_write(&f.g, 1, 0x34);
        upd7220_advance(&f.g, 12);
        upd7220_write(&f.g, 1, 0x47);
        upd7220_write(&f.g, 0, 31);
        if (single_step) {
            for (unsigned i = 0; i < 14; i++)
                upd7220_advance(&f.g, 1);
        } else {
            upd7220_advance(&f.g, 14);
        }
        CHECK(f.ram[0] == 0x5a && !f.drq);
        /* The sequencer schedules the first two-clock instruction of
         * the ten-clock dispatch. PITCH still completes at clock 12. */
        CHECK(upd7220_next_event(&f.g) == (use_microcode ? 2 : 10));
        upd7220_advance(&f.g, 11);
        CHECK(f.g.pitch != 31);
        upd7220_advance(&f.g, 1);
        CHECK(f.g.pitch == 31);
    }
}

static void
rendering_characterization(void)
{
    /* Snapshots of the pre-refactor renderer with complete FIGS parameters.
     * 480 cases: five primitives, eight directions, four RMW modes, three
     * character zooms. These preserve existing geometry, not certify hardware.
     * Hashes include the whole VRAM, final EAD/mask/direction and write count.
     * The GCHRD snapshot was retaken once its rows were aligned and drawn
     * from RA15; graphics_character_geometry checks that picture directly.
     * The rectangle snapshot uses a closed 11 by 9 step path. See
     * rectangle_counters for cursor positions and nec_figure_patterns for phase.
     * The arc snapshot uses the D1 and D2 updates checked by nec_arc_steps. */
    const uint64_t expected[] = {
        UINT64_C(0xdb749d3f831dc543), UINT64_C(0x5ed936d4dfdfeee9),
        UINT64_C(0x87895f1202e6d158), UINT64_C(0x44488e087a519fed),
        UINT64_C(0xd1c9e4aabd76b0ad)
    };
    const unsigned types[] = { 0, 1, 4, 8, 2 };
    const uint64_t prime   = UINT64_C(1099511628211);
    for (unsigned kind = 0; kind < 5; kind++) {
        uint64_t matrix = UINT64_C(14695981039346656037);
        for (unsigned dir = 0; dir < 8; dir++)
            for (unsigned mod = 0; mod < 4; mod++)
                for (unsigned zoom = 0; zoom < 3; zoom++) {
                    init_gdc();
                    for (unsigned a = 0; a < 0x40000; a++)
                        f.ram[a] = (uint16_t) (a * 317u + 0x36a5);
                    for (unsigned a = 8; a < 16; a++)
                        f.g.ra[a] = (uint8_t) (a * 37u + 11);
                    f.g.pattern = (uint16_t) (f.g.ra[8] | ((uint16_t) f.g.ra[9] << 8));
                    f.g.ead     = 0x21000;
                    f.g.mask    = 0x0080;
                    uint8_t z   = (uint8_t) zoom;
                    cmd(&f.g, 0x46, &z, 1);
                    cmd(&f.g, (uint8_t) (0x20 | mod), NULL, 0);
                    if (types[kind] == 8)
                        figs(&f.g, 8, dir, 3, 11, 9, 0x3fff, 11);
                    else
                        figs(&f.g, types[kind], dir, kind == 4 ? 5 : 17, kind == 2 ? 23 : 8,
                             9, 0x3ff9, kind == 2 ? 3 : 0x3fff);
                    cmd(&f.g, kind == 4 ? 0x68 : 0x6c, NULL, 0);
                    uint64_t hash = UINT64_C(14695981039346656037);
                    for (unsigned a = 0; a < 0x40000; a++) {
                        hash = (hash ^ (f.ram[a] & 255)) * prime;
                        hash = (hash ^ (f.ram[a] >> 8)) * prime;
                    }
                    matrix = (matrix ^ hash) * prime;
                    matrix = (matrix ^ f.g.ead) * prime;
                    matrix = (matrix ^ f.g.mask) * prime;
                    matrix = (matrix ^ f.g.figs.dir) * prime;
                    matrix = (matrix ^ f.writes) * prime;
                }
        CHECK(matrix == expected[kind]);
    }
}

/* GCHRD draws RA15 first and keeps every row aligned (the core draws odd
 * rows backwards). Compare whole areas with a coordinate model: dots advance
 * by dx, rows by (rx, ry), and each pattern bit and row repeats zoom times. */
static void
graphics_character_geometry(void)
{
    static const struct {
        unsigned type, dir, gchr, dc, x0, y0;
        int      dx, rx, ry;
        uint32_t ead;
        uint16_t mask;
    } cases[] = {
        { 0x02, 2, 0, 7, 0, 12, 1, 0, -1, 4 * 40, 0x0001 },
        { 0x02, 2, 1, 2, 0, 18, 1, 0, -1, 12 * 40, 0x0001 },
        { 0x12, 2, 0, 7, 0, 12, 1, 1, -1, 4 * 40, 0x0100 },
        { 0x02, 6, 0, 4, 31, 4, -1, 0, 1, 9 * 40 + 1, 0x0100 },
    };
    static const uint8_t glyph[8] = { 0x81, 0x42, 0x24, 0x18, 0x0f, 0x33, 0x55, 0xc1 };

    for (unsigned c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        init_gdc();
        cmd(&f.g, 0x78, glyph, sizeof(glyph));
        uint8_t zoom = (uint8_t) cases[c].gchr;
        cmd(&f.g, 0x46, &zoom, 1);
        uint32_t ead     = cases[c].y0 * 40 + cases[c].x0 / 16;
        uint8_t  curs[3] = { (uint8_t) ead, (uint8_t) (ead >> 8),
                             (uint8_t) ((cases[c].x0 & 15) << 4) };
        cmd(&f.g, 0x49, curs, sizeof(curs));
        figs(&f.g, cases[c].type, cases[c].dir, cases[c].dc, 8, 8, 8, 0);
        cmd(&f.g, 0x68, NULL, 0);

        static uint8_t want[24][64];
        memset(want, 0, sizeof(want));
        unsigned z = cases[c].gchr + 1;
        for (unsigned r = 0; r <= cases[c].dc; r++)
            for (unsigned zr = 0; zr < z; zr++) {
                int R  = (int) (r * z + zr);
                int ox = (int) cases[c].x0 + R * cases[c].rx;
                int oy = (int) cases[c].y0 + R * cases[c].ry;
                for (unsigned b = 0; b < 8; b++)
                    for (unsigned zi = 0; zi < z; zi++)
                        if (glyph[7 - (r & 7)] & (1u << b))
                            want[oy][ox + (int) (b * z + zi) * cases[c].dx] = 1;
            }
        for (unsigned y = 0; y < 24; y++)
            for (unsigned x = 0; x < 64; x++)
                CHECK(((f.ram[y * 40 + x / 16] >> (x & 15)) & 1) == want[y][x]);
        CHECK(f.g.ead == cases[c].ead && f.g.mask == cases[c].mask);
        CHECK(f.writes == (cases[c].dc + 1) * 8 * z * z);
    }
}

static void
external_memory_ownership(void)
{
    init_gdc();
    f.g.figs.dc = 2;
    upd7220_write(&f.g, 1, 0x6c);
    upd7220_advance(&f.g, 18);
    CHECK(upd7220_host_bus_begin(&f.g) == 4);
    upd7220_advance(&f.g, 3);
    CHECK(!f.writes);
    upd7220_advance(&f.g, 1);
    CHECK(f.writes == 1 && f.g.work_index == 1 && !f.g.busy_clocks);
    upd7220_advance(&f.g, 100);
    CHECK(f.writes == 1); /* CPU reservation blocks subsequent memory work. */
    upd7220_host_bus_end(&f.g);
    upd7220_advance(&f.g, 8);
    CHECK(f.writes == 3 && !f.g.work_kind);

    init_gdc();
    upd7220_write(&f.g, 1, 0x6c);
    CHECK(!upd7220_host_bus_begin(&f.g)); /* Command decode uses no VRAM. */
    upd7220_advance(&f.g, 100);
    CHECK(!f.writes && f.g.work_kind && !f.g.busy_clocks);
    upd7220_host_bus_end(&f.g);
    upd7220_advance(&f.g, 4);
    CHECK(f.writes == 1);

    init_gdc();
    f.g.aw   = 80;
    f.g.hfp  = 8;
    f.g.hs   = 8;
    f.g.hbp  = 10;
    f.g.vbp  = 25;
    f.g.al   = 400;
    f.g.vfp  = 7;
    f.g.vs   = 8;
    f.g.mode = 0x16;
    f.g.de   = 1;
    upd7220_enable_bus_timing(&f.g, 1);
    upd7220_set_bus_position(&f.g, 0, 25);
    upd7220_write(&f.g, 1, 0x6c);
    upd7220_advance(&f.g, 18);
    CHECK(f.g.bus_waiting && !upd7220_host_bus_begin(&f.g));
    CHECK(!f.g.busy_clocks && !f.g.bus_waiting);
    CHECK(upd7220_host_bus_wait(&f.g, 2) == 0); /* CPU glue ignores flashless. */
    upd7220_set_bus_position(&f.g, 176, 25);
    CHECK(upd7220_host_bus_wait(&f.g, 2) == 16);
    upd7220_set_bus_position(&f.g, 174, 25);
    CHECK(upd7220_host_bus_wait(&f.g, 4) == 18); /* No RMW across refresh. */
    f.g.de = 0;
    upd7220_set_bus_position(&f.g, 176, 0);
    CHECK(upd7220_host_bus_wait(&f.g, 2) == 16);
    f.g.mode &= ~4u;
    CHECK(upd7220_host_bus_wait(&f.g, 2) == 0);
    upd7220_reset(&f.g);
    CHECK(!f.g.host_bus_requested); /* Reset cannot strand bus ownership. */
}

static void
cg_window_halves(void)
{
    pc98_video_init(&v, PC98_MODEL_VX);
    v.font_rom = font;
    /* Blackthorne reads both halves of its border through the odd lane. */
    pc98_video_out8(&v, 0xa1, 0x27);
    for (unsigned row = 0x0c; row <= 0x0f; row++) {
        const unsigned off = ((row << 8) | 0x27) * 32 + 6;

        font[off]     = 0x01;
        font[off + 1] = 0x80;
        pc98_video_out8(&v, 0xa3, row);
        pc98_video_out8(&v, 0xa5, 0x20);
        CHECK(pc98_cg_window_read(&v, 7) == 0x01);
        pc98_video_out8(&v, 0xa5, 0x00);
        CHECK(pc98_cg_window_read(&v, 7) == 0x80);
    }

    /* Ordinary kanji still use the two byte lanes of the same word. */
    font[0x1027 * 32 + 6] = 0x12;
    font[0x1027 * 32 + 7] = 0x34;
    pc98_video_out8(&v, 0xa3, 0x10);
    pc98_video_out8(&v, 0xa5, 0x20);
    CHECK(pc98_cg_window_read(&v, 7) == 0x34);
    pc98_video_out8(&v, 0xa5, 0x00);
    CHECK(pc98_cg_window_read(&v, 6) == 0x12);
    pc98_video_destroy(&v);
}

static void
pc9821_cg_window(void)
{
    pc98_video_init(&v, PC98_MODEL_AP2);
    v.font_rom = font;
    font[0x0821 * 32] = font[0x0821 * 32 + 1] = 0;
    pc98_video_out8(&v, 0xa1, 0x21);
    pc98_video_out8(&v, 0xa3, 0x08);
    pc98_video_out8(&v, 0xa5, 0);
    CHECK(pc98_cg_window_read(&v, 0) == 0xff);
    CHECK(pc98_cg_window_read(&v, 1) == 0);
    CHECK(pc98_video_in8(&v, 0xa9) == 0);

    /* CGDUMP reads both halves at odd addresses through A5h.
     * A9h takes its line from A5h, the memory window from the address. */
    const unsigned rows[] = { 0x09, 0x0a, 0x0b, 0x0d, 0x56, 0x57, 0x59, 0x5a, 0x5b, 0x5c };
    for (unsigned i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        const unsigned off = ((rows[i] << 8) | 0x21) * 32;
        font[off + 2] = 0x11;
        font[off + 3] = 0x22;
        font[off + 6] = 0x33;
        font[off + 7] = 0x44;
        pc98_video_out8(&v, 0xa3, rows[i]);
        pc98_video_out8(&v, 0xa5, 0x21);
        CHECK(pc98_cg_window_read(&v, 7) == 0x33);
        CHECK(pc98_video_in8(&v, 0xa9) == 0x11);
        pc98_video_out8(&v, 0xa5, 0x01);
        CHECK(pc98_cg_window_read(&v, 7) == 0x44);
        CHECK(pc98_video_in8(&v, 0xa9) == 0x22);
        CHECK(pc98_cg_window_read(&v, 6) == ((rows[i] == 0x56 || rows[i] == 0x57) ? 0xcf : 0xff));
    }

    /* JIS98 W: no display fetch yet. Row zero must not alias ANK. */
    pc98_video_out8(&v, 0xa3, 0x58);
    CHECK(pc98_cg_window_read(&v, 6) == 0xcf);
    CHECK(pc98_cg_window_read(&v, 7) == 0);
    CHECK(pc98_video_in8(&v, 0xa9) == 0);
    pc98_video_out8(&v, 0xa3, 0);
    font[0x21 * 32 + 3] = 0x42;
    CHECK(pc98_video_in8(&v, 0xa9) == 0);

    /* Ordinary kanji use byte lanes. A3h=08h also selects ANK code 08h
     * when A1h is zero. */
    pc98_video_out8(&v, 0xa3, 0x10);
    font[0x1021 * 32]     = 0x55;
    font[0x1021 * 32 + 1] = 0xaa;
    CHECK(pc98_cg_window_read(&v, 0) == 0x55);
    pc98_video_out8(&v, 0xa5, 0x20);
    CHECK(pc98_cg_window_read(&v, 1) == 0xaa);
    v.font_dump_size = PC98_FONT_DUMP_SIZE;
    pc98_video_out8(&v, 0xa1, 0);
    pc98_video_out8(&v, 0xa3, 8);
    font[8 * 8] = 0x5a;
    CHECK(pc98_cg_window_read(&v, 0) == 0x5a);

    /* The VX mirrors the left half of row 09h and uses byte lanes at 59h. */
    pc98_video_destroy(&v);
    pc98_video_init(&v, PC98_MODEL_VX);
    v.font_rom = font;
    pc98_video_out8(&v, 0xa1, 0x21);
    pc98_video_out8(&v, 0xa3, 0x09);
    pc98_video_out8(&v, 0xa5, 0x01);
    CHECK(pc98_cg_window_read(&v, 7) == 0x33);
    CHECK(pc98_video_in8(&v, 0xa9) == 0x11);
    pc98_video_out8(&v, 0xa3, 0x59);
    pc98_video_out8(&v, 0xa5, 0x21);
    CHECK(pc98_cg_window_read(&v, 7) == 0x44);
    pc98_video_destroy(&v);
}

static void
text_glyph_rows(void)
{
    pc98_video_init(&v, PC98_MODEL_VX);
    v.font_rom = font;
    /* FMP Music Disk Vol. 7 erases a falling star with 2100h/A100h.
     * Poison both ANK banks so even an accidental blank glyph is detected. */
    memset(font, 0xff, 0x1800);
    memset(font + 0x21 * 8, 0x08, 8);
    memset(font + 0x800 + 0x21 * 16, 0x10, 16);
    for (unsigned sel = 0; sel < 2; sel++) {
        v.video_ff[3] = sel;
        for (unsigned y = 0; y < 16; y++) {
            CHECK(pc98_text_glyph_row(&v, 0x0021, y, 0, 16) == (sel ? 0x10 : 0x08));
            CHECK(pc98_text_glyph_row(&v, 0x2100, y, 0, 16) == 0);
            CHECK(pc98_text_glyph_row(&v, 0x2100, y, 1, 16) == 0);
            CHECK(pc98_text_glyph_row(&v, 0xa100, y, 1, 16) == 0);
        }
    }

    /* The programmable star still has distinct left and right halves. */
    font[0x5663 * 32 + 6] = 0x12;
    font[0x5663 * 32 + 7] = 0x34;
    CHECK(pc98_text_glyph_row(&v, 0x6356, 3, 0, 16) == 0x12);
    CHECK(pc98_text_glyph_row(&v, 0xe356, 3, 1, 16) == 0x34);
    pc98_video_destroy(&v);
}

static void
digital_palette_lookup(void)
{
    static const uint8_t expected[8] = { 3, 4, 5, 2, 1, 6, 7, 0 };

    pc98_video_init(&v, PC98_MODEL_VX);
    /* Each nibble has a distinct color and its unused bit set. */
    pc98_video_out8(&v, 0xa8, 0xa8);
    pc98_video_out8(&v, 0xaa, 0xce);
    pc98_video_out8(&v, 0xac, 0xdf);
    pc98_video_out8(&v, 0xae, 0xb9);
    for (unsigned pen = 0; pen < 8; pen++)
        CHECK(pc98_video_digital_color(&v, pen) == expected[pen]);

    pc98_video_out8(&v, 0xa8, 0x76);
    CHECK(pc98_video_digital_color(&v, 3) == 7);
    CHECK(pc98_video_digital_color(&v, 7) == 6);
    CHECK(pc98_video_digital_color(&v, 0) == expected[0]);
    pc98_video_destroy(&v);
}

static void
init_pegc(void)
{
    pc98_video_init(&v, PC98_MODEL_VX);
    v.has_pegc        = true;
    v.has_pegc_planar = true;
}

static void
pegc_palette_isolation(void)
{
    init_pegc();
    pc98_video_out8(&v, 0xae, 0x04);
    pc98_video_out8(&v, 0x6a, 0x01);
    pc98_video_out8(&v, 0xa8, 0x0f);
    pc98_video_out8(&v, 0xae, 0x07);

    pc98_video_out8(&v, 0x6a, 0x21);
    pc98_video_out8(&v, 0xa8, 0xff);
    pc98_video_out8(&v, 0xaa, 0x12);
    pc98_video_out8(&v, 0xac, 0x34);
    pc98_video_out8(&v, 0xae, 0x56);
    CHECK(pc98_video_in8(&v, 0xaa) == 0x12);
    CHECK(pc98_video_in8(&v, 0xac) == 0x34);
    CHECK(pc98_video_in8(&v, 0xae) == 0x56);

    pc98_video_out8(&v, 0x6a, 0x20);
    CHECK(pc98_video_in8(&v, 0xa8) == 0x0f);
    CHECK(pc98_video_in8(&v, 0xae) == 0x07);
    pc98_video_out8(&v, 0x6a, 0x00);
    CHECK(pc98_video_in8(&v, 0xae) == 0x04);
    CHECK(pc98_video_digital_color(&v, 0) == 0);

    pc98_video_out8(&v, 0x6a, 0x21);
    pc98_video_reset(&v);
    pc98_video_ext2_ff_out(&v, 0x0a);
    CHECK(!(pc98_video_ext2_ff_in(&v) & 1));
    pc98_video_out8(&v, 0x6a, 0x21);
    CHECK(pc98_video_ext2_ff_in(&v) & 1);
    CHECK(pc98_video_in8(&v, 0xa8) == 0);
    pc98_video_out8(&v, 0xa8, 0xff);
    CHECK(pc98_video_in8(&v, 0xae) == 0);
    pc98_video_destroy(&v);
}

static void
odd_raster_flip_flop(void)
{
    pc98_video_init(&v, PC98_MODEL_VX);
    /* A 200-line BIOS mode set followed by the game's direct override. */
    pc98_video_out8(&v, 0x68, 0x02);
    pc98_video_out8(&v, 0x68, 0x09);
    CHECK(v.video_ff[4] == 1);
    pc98_video_out8(&v, 0x68, 0x08);
    CHECK(v.video_ff[4] == 0);
    pc98_video_out8(&v, 0x68, 0x09);
    CHECK(v.video_ff[4] == 1);
    pc98_video_destroy(&v);
}

static void
pegc_planar_shifts(void)
{
    init_pegc();

    /* A word transfer ignores the fifth bit in both shift registers. */
    pc98_pegc_mmio_write8(&v, 0x0100u, 1u);
    pc98_pegc_mmio_write16(&v, 0x0108u, 0x0100u); /* CPU data */
    pc98_pegc_mmio_write16(&v, 0x010cu, 0xffffu);
    pc98_pegc_mmio_write16(&v, 0x0110u, 15u);
    pc98_pegc_mmio_write16(&v, 0x0112u, 0x1010u);
    pc98_pegc_vram_write16(&v, 0u, 0x0080u);
    CHECK(v.ext_gvram[0] == 0xffu && v.ext_gvram[1] == 0u);
    CHECK(v.pegc_remain == 0u);

    pc98_pegc_mmio_write16(&v, 0x0108u, 0x90f0u);
    pc98_pegc_vram_write16(&v, 2u, 0xffffu);
    pc98_pegc_vram_write16(&v, 4u, 0u);
    CHECK(memcmp(v.ext_gvram + 16, v.ext_gvram, 16) == 0);
    CHECK(memcmp(v.ext_gvram + 32, v.ext_gvram, 16) == 0);

    memset(v.ext_gvram + 48, 0x53, 16);
    (void) pc98_pegc_vram_read16(&v, 6u);
    pc98_pegc_vram_write16(&v, 8u, 0u);
    pc98_pegc_vram_write16(&v, 10u, 0u);
    CHECK(memcmp(v.ext_gvram + 80, v.ext_gvram + 48, 16) == 0);
    pc98_pegc_mmio_write16(&v, 0x0112u, 1u);
    (void) pc98_pegc_vram_read16(&v, 0u);
    pc98_pegc_vram_write16(&v, 10u, 0u);
    CHECK(memcmp(v.ext_gvram + 80, v.ext_gvram + 48, 16) == 0);

    /* A dword can select and mask pixels in its upper half. */
    pc98_pegc_mmio_write8(&v, 0x0100u, 1u);
    pc98_pegc_mmio_write16(&v, 0x0108u, 0x0100u);
    pc98_pegc_mmio_write32(&v, 0x010cu, 0x00080000u);
    pc98_pegc_mmio_write16(&v, 0x0110u, 0u);
    pc98_pegc_mmio_write16(&v, 0x0112u, 0x1411u);
    pc98_pegc_vram_write32(&v, 0u, 0x00400000u);
    CHECK(v.ext_gvram[19] == 0u && v.ext_gvram[20] == 0xffu && v.ext_gvram[21] == 0u);
    CHECK(v.pegc_remain == 0u);

    for (unsigned reverse = 0; reverse < 2; reverse++) {
        /* Copy the last pixel of a dword in each traversal direction. */
        for (unsigned i = 0; i < 32u; i++)
            v.ext_gvram[i] = (uint8_t) (i + 1u);
        memset(&v.ext_gvram[32], 0, 32u);
        pc98_pegc_mmio_write16(&v, 0x0108u, 0xa000u | (reverse ? 0x0200u : 0u));
        pc98_pegc_mmio_write32(&v, 0x010cu, 0xffffffffu);
        pc98_pegc_mmio_write16(&v, 0x0112u, 0x1f1fu);
        (void) pc98_pegc_vram_read32(&v, 0u);
        CHECK(pc98_pegc_mmio_read8(&v, 0x0120u) == 1u);
        CHECK(pc98_pegc_mmio_read8(&v, 0x019cu) == 32u);
        pc98_pegc_vram_write32(&v, 4u, 0u);
        CHECK(v.ext_gvram[32] == (reverse ? 1u : 0u));
        CHECK(v.ext_gvram[63] == (reverse ? 0u : 32u));
        CHECK(v.pegc_remain == 0u);
    }

    pc98_video_destroy(&v);
}

static void
pegc_mmio_and_vram(void)
{
    init_pegc();

    pc98_video_out8(&v, 0x6a, 0x21);
    pc98_video_out8(&v, 0x6a, 0x69);
    pc98_video_out8(&v, 0x6a, 0x83);
    pc98_video_out8(&v, 0x6a, 0x85);

    pc98_video_ext2_ff_out(&v, 0x0a);
    CHECK((pc98_video_ext2_ff_in(&v) & 0x03u) == 0x03u);
    pc98_video_ext2_ff_out(&v, 0x0d);
    CHECK((pc98_video_ext2_ff_in(&v) & 0x03u) == 0x03u);

    pc98_pegc_mmio_write8(&v, 0x0100u, 0x00u);
    pc98_pegc_mmio_write8(&v, 0x0004u, 0x03u);
    pc98_pegc_vram_write32(&v, 0x00000u, 0x12345678u);
    CHECK(v.ext_gvram[0x18000u] == 0x78u && v.ext_gvram[0x18003u] == 0x12u);
    CHECK(pc98_pegc_vram_read32(&v, 0x00000u) == 0x12345678u);

    /* Planar mode CPU-source write with pattern ROP */
    pc98_pegc_mmio_write8(&v, 0x0100u, 0x01u);
    pc98_pegc_mmio_write8(&v, 0x0104u, 0x00u);
    pc98_pegc_mmio_write16(&v, 0x0108u, 0x1daau); /* CPU source, RMW, pat1/pal2 */
    pc98_pegc_mmio_write32(&v, 0x010cu, 0xffffffffu);
    pc98_pegc_mmio_write16(&v, 0x0110u, 15u);
    pc98_pegc_mmio_write8(&v, 0x0114u, 0xa5u);
    pc98_pegc_mmio_write8(&v, 0x0118u, 0x5au);
    pc98_pegc_vram_write16(&v, 0x00000u, 0x00ffu);
    CHECK(v.ext_gvram[0] == 0xa5u && v.ext_gvram[7] == 0xa5u);
    CHECK(v.ext_gvram[8] == 0x5au && v.ext_gvram[15] == 0x5au);

    pc98_video_destroy(&v);
}

/* The PC-9821Xe10's PEGC, as MiSTer_PC9821 docs/probes/XAUTO2-XE10-PEGCR.TXT
 * measured it: E0100h and E0104h-E019Fh read 0 after every write. */
static void
pegc_packed_only(void)
{
    static const uint8_t values[] = { 0x00, 0x01, 0xff, 0x80 };

    init_pegc();
    v.has_pegc_planar = false;
    pc98_video_out8(&v, 0x6a, 0x21);

    for (unsigned i = 0; i < sizeof(values); i++) {
        pc98_pegc_mmio_write8(&v, 0x0100u, values[i]);
        CHECK(pc98_pegc_mmio_read8(&v, 0x0100u) == 0u);
        CHECK(pc98_pegc_mmio_read16(&v, 0x0100u) == 0u);
        CHECK(pc98_pegc_mmio_read32(&v, 0x0100u) == 0u);
        pc98_pegc_mmio_write8(&v, 0x0102u, values[i]);
        CHECK(pc98_pegc_mmio_read8(&v, 0x0102u) == (values[i] & 1u));
        pc98_pegc_mmio_write8(&v, 0x0102u, 0u);
    }

    /* The probe's passes: bytes 5A, A5 and the offset, then words and dwords. */
    for (unsigned pass = 0; pass < 5; pass++) {
        const unsigned step = (pass < 3) ? 1u : ((pass == 3) ? 2u : 4u);
        for (uint32_t off = 0x0104u; off < 0x01a0u; off += step) {
            if (pass < 3)
                pc98_pegc_mmio_write8(&v, off, (pass == 0) ? 0x5au : ((pass == 1) ? 0xa5u : (uint8_t) off));
            else if (pass == 3)
                pc98_pegc_mmio_write16(&v, off, (uint16_t) (0x1234u ^ off));
            else
                pc98_pegc_mmio_write32(&v, off, 0x89abcdefu ^ off);
        }
        for (uint32_t off = 0x0104u; off < 0x01a0u; off++)
            CHECK(pc98_pegc_mmio_read8(&v, off) == 0u);
    }

    /* Asking for planar mode leaves VRAM packed. */
    pc98_pegc_mmio_write16(&v, 0x0100u, 1u);
    pc98_pegc_mmio_write8(&v, 0x0004u, 0x03u);
    pc98_pegc_vram_write16(&v, 0x00000u, 0x5678u);
    CHECK(v.ext_gvram[0x18000u] == 0x78u && v.ext_gvram[0x18001u] == 0x56u);
    CHECK(pc98_pegc_vram_read16(&v, 0x00000u) == 0x5678u);
    pc98_pegc_vram_write32(&v, 0x00004u, 0x12345678u);
    CHECK(v.ext_gvram[0x18004u] == 0x78u && v.ext_gvram[0x18007u] == 0x12u);
    CHECK(pc98_pegc_vram_read32(&v, 0x00004u) == 0x12345678u);

    pc98_video_destroy(&v);
}

static void
undocumented_display_ports(void)
{
    /* Non-PEGC (VX/DA): readback is FFh, 006Eh latches bit 0, 006Ah uses CLOCK-1 & CLOCK-2 AND. */
    pc98_video_init(&v, PC98_MODEL_VX);
    v.has_pegc = false;
    CHECK(pc98_video_in8(&v, 0x0068) == 0xffu);
    CHECK(pc98_video_in8(&v, 0x006a) == 0xffu);
    CHECK(pc98_video_in8(&v, 0x006c) == 0xffu);
    CHECK(pc98_video_in8(&v, 0x006e) == 0xffu);
    CHECK(pc98_video_in8(&v, 0x00a7) == 0xffu);
    CHECK(pc98_video_in8(&v, 0x09a2) == 0xffu);

    pc98_video_out8(&v, 0x006e, 0x05u);
    CHECK(v.mon_freq_6e == 0x01u);

    pc98_video_out8(&v, 0x006a, 0x82u);
    pc98_video_out8(&v, 0x006a, 0x84u);
    CHECK(!v.graph_clock_fast);
    pc98_video_out8(&v, 0x006a, 0x85u);
    CHECK(!v.graph_clock_fast);
    pc98_video_out8(&v, 0x006a, 0x83u);
    CHECK(v.graph_clock_fast);
    pc98_video_out8(&v, 0x006a, 0x82u);
    CHECK(!v.graph_clock_fast);
    pc98_video_destroy(&v);

    /* PEGC (Ap2/BX4/Xe10): 0068h/006Ah/006Ch/006Eh/00A7h/09A2h read-back & CLOCK-1/2 AND. */
    init_pegc();
    pc98_video_out8(&v, 0x006a, 0x85u);
    CHECK(!v.graph_clock_fast);
    pc98_video_out8(&v, 0x006a, 0x83u);
    CHECK(v.graph_clock_fast);
    pc98_video_out8(&v, 0x006a, 0x84u);
    CHECK(!v.graph_clock_fast);

    pc98_video_out8(&v, 0x0068, 0x09u);
    pc98_video_out8(&v, 0x0068, 0x0bu);
    pc98_video_out8(&v, 0x0068, 0x01u);
    CHECK((pc98_video_in8(&v, 0x0068) & 0xc1u) == 0xc1u);

    CHECK((pc98_video_in8(&v, 0x006a) & 0x01u) == 0x01u);
    pc98_video_out8(&v, 0x006e, 0x03u);
    pc98_video_out8(&v, 0x006e, 0x1fu);
    CHECK(pc98_video_in8(&v, 0x006a) == 0x10u);

    pc98_video_out8(&v, 0x006c, 0x3au);
    CHECK(pc98_video_in8(&v, 0x006c) == 0x3au);

    pc98_video_out8(&v, 0x006e, 0x03u);
    pc98_video_out8(&v, 0x006e, 0x17u);
    pc98_video_out8(&v, 0x006e, 0x12u);
    CHECK(pc98_video_in8(&v, 0x006e) == 0x91u);

    pc98_video_out8(&v, 0x00a7, 0x05u);
    CHECK(pc98_video_in8(&v, 0x00a7) == 0x05u);

    pc98_video_out8(&v, 0x09a2, 0xffu);
    CHECK(pc98_video_in8(&v, 0x09a2) == 0xc0u);
    pc98_video_destroy(&v);
}

static void
gdc_models(void)
{
    static const struct {
        pc98_model_t    board;
        upd7220_model_t chip;
    } models[] = {
        { PC98_MODEL_VX,   upd7220a },
        { PC98_MODEL_DA,   upd7220a },
        { PC98_MODEL_AP2,  upd72020 },
        { PC98_MODEL_BX4,  upd72020 },
        { PC98_MODEL_XE10, upd72020 },
        { PC98_MODEL_AN,   upd72020 }
    };
    for (unsigned i = 0; i < sizeof(models) / sizeof(models[0]); i++) {
        int enhanced = models[i].chip == upd72020;
        pc98_video_init(&v, models[i].board);
        if (use_microcode) {
            CHECK(upd7220_set_microcode(&v.text_gdc, microcode, sizeof(microcode)) == !enhanced);
            CHECK(upd7220_set_microcode(&v.graph_gdc, microcode, sizeof(microcode)) == !enhanced);
        }
        CHECK(v.text_gdc.model == models[i].chip && v.graph_gdc.model == models[i].chip);
        pc98_video_out8(&v, 0xa2, 0x5a);
        pc98_video_out8(&v, 0xa0, 0x34);
        pc98_video_out8(&v, 0xa0, 0x12);
        pc98_video_out8(&v, 0xa0, 0x80);
        upd7220_advance(&v.graph_gdc, 64);
        CHECK(v.graph_gdc.wmask == (enhanced ? 0x1234 : 0xffff));
        CHECK(v.text_gdc.wmask == 0xffff && !v.text_gdc.wmask_control);
        pc98_video_out8(&v, 0x62, 0x5a);
        pc98_video_out8(&v, 0x60, 0xcd);
        pc98_video_out8(&v, 0x60, 0xab);
        pc98_video_out8(&v, 0x60, 0);
        upd7220_advance(&v.text_gdc, 64);
        CHECK(v.text_gdc.wmask == (enhanced ? 0xabcd : 0xffff));
        CHECK(v.graph_gdc.wmask == (enhanced ? 0x1234 : 0xffff));
        pc98_video_reset(&v);
        CHECK(v.text_gdc.model == models[i].chip && v.graph_gdc.model == models[i].chip);
        CHECK(v.text_gdc.wmask == 0xffff && v.graph_gdc.wmask == 0xffff);
        CHECK(!!(v.graph_gdc.options & UPD7220_OPT_CURD_HIGH) == enhanced);
        CHECK(!(v.text_gdc.options & UPD7220_OPT_CURD_HIGH));
        pc98_video_destroy(&v);
    }
}

int
main(void)
{
    const char *path = getenv("UPD7220_TEST_ROM");
    if (path && *path) {
        FILE *fp = fopen(path, "rb");
        if (!fp)
            return EXIT_FAILURE;
        use_microcode = fread(microcode, 1, sizeof(microcode), fp) == sizeof(microcode) &&
                        fgetc(fp) == EOF && !ferror(fp);
        fclose(fp);
        if (!use_microcode)
            return EXIT_FAILURE;
    }
    gdc_models();
    partial_figs(0, 0);
    partial_figs(0, 1);
    partial_figs(1, 0);
    partial_figs(1, 1);
    reset_display_state();
    egc_capture();
    egc_use_captured_pattern();
    egc_prewrite_rop();
    egc_pattern_capture_between_rows();
    egc_rop_with_shifted_read_pattern();
    egc_read_and_byte_latches();
    rop_truth_table();
    clocked_drawing_and_fifo();
    work_scaling_and_wdat();
    reset_recovers_full_fifo();
    rdat_refill_and_abort();
    dma_word_addresses_and_reset();
    nec_dma_rectangles();
    nec_light_pen_and_cursor_readback();
    nec_draw_wait();
    nec_figure_patterns();
    nec_unsigned_vector_d1();
    nec_vector_wrap();
    nec_arc_steps();
    nec_arc_default_dm();
    long_parameter_stream();
    rectangle_counters();
    rectangle_wrap();
    rectangle_busy();
    rectangle_and_character_timing();
    rendering_characterization();
    graphics_character_geometry();
    nec_sync_counts();
    nec_cchar_blink_rate();
    nec_mode_only_sync();
    display_bus_arbitration();
    bus_chunk_invariance_and_reset();
    character_row_preparation();
    dma_blanking_windows();
    dma_ack_preserves_command_clocks();
    external_memory_ownership();
    cg_window_halves();
    pc9821_cg_window();
    text_glyph_rows();
    digital_palette_lookup();
    pegc_palette_isolation();
    odd_raster_flip_flop();
    pegc_mmio_and_vram();
    pegc_planar_shifts();
    pegc_packed_only();
    undocumented_display_ports();
    printf("PC-98 graphics: %u checks, %u failures\n", checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
