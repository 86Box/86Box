/* GDC model differences and uPD7220 behaviour measured on an EC 1834 COL. */
#include <86box/vid_upd7220.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned failures;
static unsigned checks;
#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #expr); \
            failures++;                                                \
            return;                                                    \
        }                                                              \
    } while (0)

/* 24.6 MHz / 8 on the 2xWCLK pin, and 52 display cycles a line. */
#define COL_CLOCK_MHZ   3.075
#define COL_LINE_CLOCKS 104u

static upd7220_t g;
static uint16_t  ram[0x100000];
static unsigned  writes;
static int       drq;

static uint16_t
rd(void *opaque, uint32_t addr)
{
    (void) opaque;
    return ram[addr];
}

static void
wr(void *opaque, uint32_t addr, uint16_t value)
{
    (void) opaque;
    ram[addr] = value;
    writes++;
}

static void
drq_changed(void *opaque, int level)
{
    (void) opaque;
    drq = level;
}

/* Send a command without waiting for its execution. */
static void
send(uint8_t op, const uint8_t *p, unsigned n)
{
    upd7220_write(&g, 1, op);
    for (unsigned i = 0; i < n; i++)
        upd7220_write(&g, 0, p[i]);
}

/* Let queued bytes be decoded and drawing end, but not a DMA. */
static void
cmd(uint8_t op, const uint8_t *p, unsigned n)
{
    send(op, p, n);
    for (unsigned i = 0; i < 100000 && (g.fifo_count || g.busy_clocks || g.work_kind); i++)
        upd7220_advance(&g, 1);
}

static void
figs(unsigned dir, unsigned dc, unsigned d)
{
    const uint8_t p[] = { (uint8_t) dir, (uint8_t) dc, (uint8_t) (dc >> 8),
                          (uint8_t) d, (uint8_t) (d >> 8) };
    cmd(0x4c, p, sizeof(p));
}

static void
cursor(uint32_t addr, unsigned dot)
{
    const uint8_t p[] = { (uint8_t) addr, (uint8_t) (addr >> 8),
                          (uint8_t) ((addr >> 16) | (dot << 4)) };
    cmd(0x49, p, sizeof(p));
}

static void
mask(unsigned value)
{
    const uint8_t p[] = { (uint8_t) value, (uint8_t) (value >> 8) };
    cmd(0x4a, p, sizeof(p));
}

static void
param(uint8_t op, uint8_t value)
{
    cmd(op, &value, 1);
}

/* 40 display cycles, HFP 4, HS 3, HBP 5, VS 4, as every COL mode uses. */
static void
col_mode(uint8_t p1, unsigned al, unsigned vfp, unsigned vbp, uint8_t pitch)
{
    const uint8_t sync[] = { p1, 0x26, 0x82, 0x0c, 0x04, (uint8_t) vfp, (uint8_t) al,
                             (uint8_t) ((al >> 8) | (vbp << 2)) };
    memset(ram, 0, sizeof(ram));
    writes = 0;
    drq    = 0;
    upd7220_init(&g, upd7220, NULL, rd, wr);
    g.drq_changed = drq_changed;
    cmd(0x00, sync, sizeof(sync));
    cmd(0x6b, NULL, 0);
    param(0x47, pitch);
    upd7220_enable_bus_timing(&g, 1);
}

static void
col_graphics(void)
{
    col_mode(0x16, 480, 1, 21, 80);
}

static void
sync_and_pitch(void)
{
    const uint8_t sync[] = { 0x16, 0x26, 0x82, 0x0c, 0x04, 0x01, 0xe0, 0x55 };

    col_graphics();
    CHECK(g.aw == 40 && g.hfp == 4 && g.hs == 3 && g.hbp == 5);
    CHECK(g.al == 480 && g.vfp == 1 && g.vs == 4 && g.vbp == 21 && g.pitch == 80);

    /* A whole SYNC loads PITCH from AW. */
    cmd(0x0f, sync, sizeof(sync));
    CHECK(g.pitch == 40 && g.de);
    param(0x47, 84);

    /* Changing only P1 leaves the raster position and the pitch alone. */
    upd7220_set_bus_position(&g, 10, 100);
    send(0x0f, sync, 1);
    upd7220_advance(&g, 2 * COL_LINE_CLOCKS);
    send(0x0f, (const uint8_t[]) { 0x06 }, 1);
    upd7220_advance(&g, 2 * COL_LINE_CLOCKS);
    CHECK(g.mode == 0x06 && g.pitch == 84 && g.aw == 40 && g.al == 480 && g.vbp == 21);
    CHECK(g.bus_hclock == 10 && g.bus_line == 104);
}

static void
cursor_and_mask(void)
{
    const uint8_t address[] = { 0x34, 0x12 };

    col_graphics();
    mask(0x00ff);
    cmd(0x49, address, sizeof(address));
    CHECK(g.ead == 0x1234 && g.mask == 0x00ff);
    cursor(0x21234, 5);
    CHECK(g.ead == 0x21234 && g.mask == 0x0020);
}

static void
word_writes(void)
{
    const uint8_t ones[]  = { 0xff, 0xff };
    const uint8_t lsb0[]  = { 0xfe, 0xff };
    const uint8_t text[]  = { 0x41, 0x1e };

    /* Graphics mode takes bit 0 of the parameter; MASK selects the bits. */
    col_graphics();
    for (unsigned i = 0; i < 0x1000; i++)
        ram[i] = 0x5555;
    cursor(0x100, 0);
    figs(0, 3, 0);
    mask(0x0ff0);
    cmd(0x20, ones, 2);
    for (unsigned row = 0; row < 4; row++)
        CHECK(ram[0x100 + row * 80] == 0x5ff5);
    CHECK(writes == 4 && g.ead == 0x100 + 4 * 80 && g.mask == 0x0ff0);

    /* DC is used up; DIR stays. */
    cmd(0x20, lsb0, 2);
    CHECK(writes == 5 && ram[0x100 + 4 * 80] == 0x5005 && g.ead == 0x100 + 5 * 80);
    mask(0xff00);
    cmd(0x23, ones, 2);
    CHECK(writes == 6 && ram[0x100 + 5 * 80] == 0xff55 && g.ead == 0x100 + 6 * 80);

    /* Character mode writes both bytes as they are. */
    col_mode(0x34, 400, 25, 45, 80);
    cursor(0x10, 0);
    figs(2, 1, 0);
    mask(0xffff);
    cmd(0x20, text, 2);
    CHECK(ram[0x10] == 0x1e41 && ram[0x11] == 0x1e41 && writes == 2);
}

static void
rdat_count(uint8_t op, unsigned dc)
{
    for (unsigned i = 0; i < dc; i++)
        ram[0x200 + i] = 0x8000 + i;
    cursor(0x200, 0);
    mask(0xffff);
    figs(2, dc, 0);
    send(op, NULL, 0);
    upd7220_advance(&g, 512);
    if (dc > 16)
        CHECK(g.transfer_words_left); /* stalled on the full FIFO */
    for (unsigned i = 0; i < dc; i++) {
        if (op != 0xb8) {
            CHECK(upd7220_read(&g, 0) & UPD7220_SR_DRDY);
            CHECK(upd7220_read(&g, 1) == i);
            upd7220_advance(&g, 32);
        }
        if (op != 0xb0) {
            CHECK(upd7220_read(&g, 0) & UPD7220_SR_DRDY);
            CHECK(upd7220_read(&g, 1) == 0x80);
            upd7220_advance(&g, 32);
        }
    }
    CHECK(!(upd7220_read(&g, 0) & UPD7220_SR_DRDY));
    CHECK(!g.transfer_words_left && !g.command_active);
}

static void
rdat_counts(void)
{
    /* Word counts measured on an EC 1834 COL. */
    static const uint8_t counts[] = { 0, 1, 2, 5, 80 };

    for (unsigned i = 0; i < sizeof(counts); i++)
        rdat_count(0xa0, counts[i]);

    /* In byte mode DC counts bytes (NEC uPD7220A, p. 3-19). */
    rdat_count(0xb0, 2);
    rdat_count(0xb8, 2);
}

static void
rdat_steps(upd7220_model_t model, unsigned dir, const uint8_t *rom)
{
    upd7220_init(&g, model, NULL, rd, wr);
    if (rom)
        CHECK(upd7220_set_microcode(&g, rom, UPD7220_ROM_SIZE));
    param(0x0f, 0x16);
    param(0x47, 80);
    for (unsigned i = 0; i < 33; i++)
        ram[0x200 + i * (dir == 2 ? 1 : 80)] = 0x8000 + i * 0x101;

    /* CURS sets MASK to 0001h. The COL reads each word 16 times going
     * right, but advances by one row on every downward step. */
    cursor(0x200, 0);
    figs(dir, 33, 0);
    send(0xa0, NULL, 0);
    for (unsigned i = 0; i < 33; i++) {
        unsigned word = dir == 2 ? i / 16 : i;
        upd7220_advance(&g, 32);
        CHECK(upd7220_read(&g, 0) & UPD7220_SR_DRDY);
        CHECK(upd7220_read(&g, 1) == word);
        upd7220_advance(&g, 32);
        CHECK(upd7220_read(&g, 0) & UPD7220_SR_DRDY);
        CHECK(upd7220_read(&g, 1) == 0x80 + word);
    }
    upd7220_advance(&g, 32);
    CHECK(!(upd7220_read(&g, 0) & UPD7220_SR_DRDY));
}

/* Time for a WDAT fill, starting with a frame. */
static double
fill_us_per_word(unsigned words, int flashless)
{
    const uint8_t zeros[] = { 0, 0 };
    unsigned      clocks  = 0;

    col_mode(flashless ? 0x16 : 0x06, 400, 25, 45, 80);
    mask(0xffff);
    figs(2, words - 1, 0);
    upd7220_set_bus_position(&g, 0, 0);
    send(0x20, zeros, 2);
    while (writes < words && clocks < 100000000u) {
        upd7220_advance(&g, 1);
        clocks++;
    }
    return clocks / COL_CLOCK_MHZ / words;
}

static void
fill_rate(void)
{
    const double flash     = fill_us_per_word(16384, 0);
    const double flashless = fill_us_per_word(16384, 1);

    printf("COL WDAT fill: F=0 %.2f us/word, F=1 %.2f us/word\n", flash, flashless);
    /* Measured with 4096-word fills and the host's command overhead: 2.7 and
     * 6.2 us. The overhead is the same in both, so compare the difference. */
    CHECK(flash > 1.3 && flash < 1.5);
    CHECK(flashless - flash > 3.2 && flashless - flash < 3.8);
}

/* Serve DMA requests like an 8257 that needs 9 clocks of 4.9152 MHz a byte.
 * Every byte carries its number. Returns the total moved so far. */
static unsigned dma_bytes;

static unsigned
serve_dma(unsigned lines)
{
    const double byte_clocks = 9.0 / 4.9152 * COL_CLOCK_MHZ;
    double       ready       = 0.0;

    for (unsigned clock = 0; clock < lines * COL_LINE_CLOCKS; clock++) {
        if (!drq)
            ready = clock + 1;
        else if (ready <= clock) {
            upd7220_dack_write(&g, (uint8_t) dma_bytes++);
            ready += byte_clocks;
        }
        upd7220_advance(&g, 1);
    }
    return dma_bytes;
}

static void
dma_raster_lines(void)
{
    /* 384 active lines: VBP 63, AL 384, VFP 55, VS 4, as measured. */
    static const struct {
        unsigned line, always, all_vblank;
    } cases[] = {
        { 0, 1, 1 }, { 62, 1, 1 }, { 63, 0, 0 }, { 446, 0, 0 },
        { 447, 0, 1 }, { 501, 0, 1 }, { 502, 0, 1 }, { 505, 0, 1 }
    };
    for (unsigned all = 0; all < 2; all++) {
        col_mode(0x16, 384, 55, 63, 80);
        CHECK(g.options == 0);
        upd7220_set_options(&g, all ? UPD7220_OPT_DMA_ALL_VBLANK : 0);
        mask(0xffff);
        figs(2, 767, 3);
        cmd(0x24, NULL, 0);
        for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            upd7220_set_bus_position(&g, 0, (uint16_t) cases[i].line);
            CHECK(drq == (int) (all ? cases[i].all_vblank : cases[i].always));
            /* Never in the horizontal blank. */
            upd7220_set_bus_position(&g, 80, (uint16_t) cases[i].line);
            CHECK(!drq);
        }
        /* With F=0 the active lines are open too. */
        g.mode = 0x06;
        upd7220_set_bus_position(&g, 0, 100);
        CHECK(drq);
        upd7220_set_bus_position(&g, 0, 460);
        CHECK(drq == (int) all);
    }
    upd7220_reset(&g);
    CHECK(g.options == UPD7220_OPT_DMA_ALL_VBLANK && !drq);
    upd7220_init(&g, upd7220, NULL, rd, wr);
    CHECK(g.options == 0);
}

static void
dma_rate_and_rectangle(void)
{
    col_mode(0x16, 384, 55, 63, 84);
    upd7220_set_options(&g, UPD7220_OPT_DMA_ALL_VBLANK);
    cursor(0x1000, 0);
    figs(2, 767, 3);
    mask(0xffff);
    upd7220_set_bus_position(&g, 0, 300);
    cmd(0x24, NULL, 0);
    upd7220_set_bus_position(&g, 0, 300);

    dma_bytes = 0;

    /* Issued in the picture: starts with the front porch, stops when the next
     * picture begins and goes on in the blank after it. */
    CHECK(serve_dma(147) == 0);
    unsigned first = serve_dma(122);
    printf("COL DMA: %u bytes in 122 blank lines, %.1f a line\n", first, first / 122.0);
    CHECK(first >= 13 * 122 && first <= 15 * 122);
    CHECK(serve_dma(384) == first && (upd7220_read(&g, 0) & UPD7220_SR_DMA));
    CHECK(serve_dma(122) == 768 * 4 && !(upd7220_read(&g, 0) & UPD7220_SR_DMA));
    CHECK(!drq && writes == 768 * 2);
    for (unsigned row = 0; row < 768; row++) {
        const unsigned n = (row * 4) & 0xff;
        CHECK(ram[0x1000 + row * 84] == (n | ((n + 1) << 8)));
        CHECK(ram[0x1001 + row * 84] == ((n + 2) | ((n + 3) << 8)));
        CHECK(ram[0x1002 + row * 84] == 0);
    }
}

static void
pram(uint32_t sad, unsigned len, unsigned im, unsigned wd, unsigned area)
{
    const uint8_t p[] = { (uint8_t) sad, (uint8_t) (sad >> 8),
                          (uint8_t) (((sad >> 16) & 3) | ((len & 15) << 4)),
                          (uint8_t) ((len >> 4) | (im << 6) | (wd << 7)) };
    cmd((uint8_t) (0x70 | (area * 4)), p, sizeof(p));
}

static void
latched_partitions(void)
{
    upd7220_partition_t    live;
    upd7220_partition_t    latched;
    upd7220_display_line_t l;

    col_mode(0x16, 384, 55, 63, 84);
    pram(0x12340, 352, 0, 1, 0);
    pram(0x8000, 32, 0, 1, 1);
    upd7220_latch_partitions(&g, 0x0f);

    pram(0x12344, 100, 0, 1, 0);
    pram(0x8100, 32, 0, 1, 1);
    upd7220_get_graphics_partition(&g, 0, &live);
    upd7220_get_latched_graphics_partition(&g, 0, &latched);
    CHECK(live.sad == 0x12344 && live.len == 100);
    CHECK(latched.sad == 0x12340 && latched.len == 352 && latched.wd && !latched.im);
    CHECK(upd7220_get_display_line(&g, 351, &l) && l.addr == 0x12340 + 351 * 84);

    upd7220_latch_partitions(&g, 1u << 1);
    CHECK(upd7220_get_display_line(&g, 0, &l) && l.addr == 0x12340);
    CHECK(upd7220_get_display_line(&g, 353, &l) && l.addr == 0x8100 + 84 && l.area == 1);
    upd7220_latch_partitions(&g, 1u << 0);
    CHECK(upd7220_get_display_line(&g, 0, &l) && l.addr == 0x12344);
    CHECK(upd7220_get_display_line(&g, 100, &l) && l.addr == 0x8100 && l.area == 1);
}

static void
graphics_lines(void)
{
    const uint8_t          cgalike[] = { 0x01, 0x4c, 0x72 };
    upd7220_display_line_t l;

    /* The line stride is PITCH; the 4 addresses after the 80 shown are not
     * displayed. Address bit 0 is passed on to the board. */
    col_mode(0x16, 480, 1, 21, 84);
    pram(1, 352, 0, 1, 0);
    pram(0x2000, 128, 0, 1, 1);
    /* RA8 to RA15 are a pattern here, not areas 2 and 3. */
    pram(0x3000, 128, 0, 1, 2);
    upd7220_latch_partitions(&g, 0x0f);
    CHECK(upd7220_get_display_line(&g, 10, &l));
    CHECK(l.addr == 1 + 10 * 84 && l.words == 80 && l.step == 2 && !l.row_line && !l.character);
    CHECK(upd7220_get_display_line(&g, 479, &l) && l.addr == 0x2000 + 127 * 84);
    CHECK(!upd7220_get_display_line(&g, 480, &l));
    CHECK(!upd7220_cursor_visible(&g, &l, 0, 0));

    /* 320 x 200: character mode, zoom 2, two lines a row, 400 lines long. */
    col_mode(0x34, 400, 25, 45, 40);
    cmd(0x4b, cgalike, sizeof(cgalike));
    param(0x46, 0x10);
    pram(0, 400, 0, 1, 0);
    upd7220_latch_partitions(&g, 0x0f);
    CHECK(upd7220_get_display_line(&g, 1, &l) && l.addr == 0 && l.row_line == 0 && l.words == 40);
    CHECK(upd7220_get_display_line(&g, 2, &l) && l.addr == 0 && l.row_line == 1);
    CHECK(upd7220_get_display_line(&g, 399, &l) && l.addr == 99 * 40 && l.row_line == 1);

    /* Mixed mode: an image area is scanned once per line at half the rate. */
    col_mode(0x14, 400, 25, 45, 80);
    pram(0x20000, 100, 1, 0, 0);
    pram(0x100, 300, 0, 0, 1);
    param(0x4b, 0x8f);
    upd7220_latch_partitions(&g, 0x0f);
    CHECK(upd7220_get_display_line(&g, 5, &l));
    CHECK(l.addr == 0x20000 + 5 * 40 && l.words == 20 && l.step == 1 && !l.character);
    CHECK(upd7220_get_display_line(&g, 100, &l) && l.character && l.words == 40);
}

static void
text_lines_and_cursor(void)
{
    /* 80 x 25: 16 lines a row, blinking cursor on lines 12 to 14, BR 9. */
    const uint8_t          cchar[] = { 0x8f, 0x4c, 0x72 };
    const uint8_t          steady[] = { 0x8f, 0x6c, 0x72 };
    const uint8_t          odd[]    = { 0xa7, 0x00 }; /* 2 * 80 + 7 */
    upd7220_display_line_t l;
    unsigned               shown = 0;

    col_mode(0x34, 400, 25, 45, 80);
    cmd(0x4b, cchar, sizeof(cchar));
    pram(0, 400, 0, 1, 0);
    upd7220_latch_partitions(&g, 0x0f);
    cmd(0x49, odd, sizeof(odd));
    CHECK(g.dc && !g.sc && g.lr == 16 && g.ctop == 12 && g.cbot == 14 && g.br == 9);

    /* The cursor may be on either word of a display cycle. */
    for (unsigned line = 0; line < 400; line++) {
        CHECK(upd7220_get_display_line(&g, line, &l));
        CHECK(l.addr == line / 16 * 80 && l.row_line == line % 16 && l.words == 80 && l.step == 2 && l.character);
        for (unsigned word = 0; word < l.words; word += l.step)
            for (unsigned half = 0; half < l.step; half++)
                if (upd7220_cursor_visible(&g, &l, l.addr + word + half, 0)) {
                    CHECK(line >= 44 && line <= 46 && word == 6 && half == 1);
                    shown++;
                }
    }
    CHECK(shown == 3);
    CHECK(upd7220_get_display_line(&g, 44, &l));
    CHECK(upd7220_cursor_visible(&g, &l, 167, 17) && !upd7220_cursor_visible(&g, &l, 167, 18));
    CHECK(!upd7220_cursor_visible(&g, &l, 167, 35) && upd7220_cursor_visible(&g, &l, 167, 36));
    cmd(0x4b, steady, sizeof(steady));
    CHECK(upd7220_cursor_visible(&g, &l, 167, 18));
    param(0x4b, 0x0f);
    CHECK(!upd7220_cursor_visible(&g, &l, 167, 18));

    /* 13-bit character addresses wrap; the row goes on across areas. */
    pram(8191, 24, 0, 1, 0);
    pram(400, 376, 0, 1, 1);
    upd7220_latch_partitions(&g, 0x0f);
    CHECK(upd7220_get_display_line(&g, 16, &l) && l.addr == 79 && l.row_line == 0);
    CHECK(upd7220_get_display_line(&g, 24, &l) && l.addr == 400 && l.row_line == 8);
    CHECK(upd7220_get_display_line(&g, 32, &l) && l.addr == 480 && l.row_line == 0);
}

/* NEC uPD7220 User's Manual, Appendix E. */
static void
model_commands(void)
{
    const upd7220_model_t models[] = { upd7220, upd7220a, upd72020 };
    const uint8_t sync[] = { 2, 0x26, 0x82, 0x0c, 0xc4, 0xc1, 0xe0, 0x55 };
    const uint8_t curs[] = { 0x34, 0x12, 0x78 };
    const uint8_t wmask[] = { 0x55, 0xaa, 0x80 };

    for (unsigned i = 0; i < sizeof(models) / sizeof(models[0]); i++) {
        int original = models[i] == upd7220;
        int enhanced = models[i] == upd72020;
        upd7220_init(&g, models[i], NULL, rd, wr);
        cmd(0x0f, sync, sizeof(sync));
        CHECK(g.pitch == (original ? 40 : 296));
        CHECK(g.draw_wait_enabled == !original && g.vh == !original && g.vl == !original);
        param(0x4b, 0x40);
        CHECK(g.ce == !original);
        send(0x49, curs, sizeof(curs));
        upd7220_advance(&g, 14);
        CHECK(g.busy_clocks == (original ? 28u : 0u));
        upd7220_advance(&g, 28);
        CHECK(g.ead == 0x1234 && g.mask == 0x80 && g.wg == !original);
        cmd(0x5a, wmask, sizeof(wmask));
        CHECK(g.wmask == (enhanced ? 0xaa55 : 0xffff));
        CHECK(g.wmask_control == (enhanced ? 0x80 : 0));
        cmd(0x05, NULL, 0);
        CHECK(g.de == original);
        cmd(0x01, NULL, 0);
        CHECK(g.ead == (original ? 0x1234 : 0) && g.wmask == 0xffff && !g.wmask_control);
        cmd(0x0c, NULL, 0);
        cmd(0x09, NULL, 0);
        CHECK(g.de == !original);
        upd7220_reset(&g);
        CHECK(g.model == models[i] && g.wmask == 0xffff && !g.wmask_control);
    }
}

static void
check_readback(uint8_t op, uint32_t address, uint16_t expected_mask)
{
    const uint8_t bytes[] = { (uint8_t) address, (uint8_t) (address >> 8), (uint8_t) (address >> 16),
                              (uint8_t) expected_mask, (uint8_t) (expected_mask >> 8) };
    send(op, NULL, 0);
    upd7220_advance(&g, 32);
    for (unsigned i = 0; i < (op == 0xe0 ? 5u : 3u); i++) {
        CHECK(upd7220_read(&g, 0) & UPD7220_SR_DRDY);
        CHECK(upd7220_read(&g, 1) == bytes[i]);
        upd7220_advance(&g, 4);
    }
    CHECK(!(upd7220_read(&g, 0) & UPD7220_SR_DRDY));
}

/* Address widths with and without the uPD72020 address extension. */
static void
expanded_addresses(void)
{
    static const struct {
        uint8_t  mode;
        uint32_t last;
    } modes[] = { { 0x20, 0x1fff }, { 0, 0xffff }, { 2, 0x3ffff } };
    const uint8_t curs[] = { 0xff, 0xff, 0x3f, 0x80 };
    const uint8_t area[] = { 0xff, 0xff, 0x2f, 0x80 };
    upd7220_display_line_t line;
    upd7220_partition_t    p;

    for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        for (unsigned pn = 0; pn <= 1; pn++) {
            const uint8_t  wmask[] = { 0xff, 0xff, (uint8_t) (pn << 7) };
            const uint32_t last = pn ? (modes[i].last << 2) | 3 : modes[i].last;
            upd7220_init(&g, upd72020, NULL, rd, wr);
            param(0x0f, modes[i].mode);
            cmd(0x5a, wmask, sizeof(wmask));
            param(0x47, 2);
            cmd(0x70, area, sizeof(area));
            upd7220_latch_partitions(&g, 1);
            if (modes[i].mode == 2)
                upd7220_get_graphics_partition(&g, 0, &p);
            else
                upd7220_get_text_partition(&g, 0, &p);
            CHECK(p.sad == last && p.len == 2 && p.wd && !p.im);
            CHECK(upd7220_get_display_line(&g, 0, &line) && line.addr == last);
            CHECK(upd7220_get_display_line(&g, 1, &line) && line.addr == 1);
            cmd(0x49, curs, modes[i].mode == 0x20 ? 2 : 3 + pn);
            CHECK(g.ead == last);
            check_readback(0xe0, last, modes[i].mode == 0x20 ? 0xffff : 8);
            upd7220_lpen(&g, 1, 0xfffff);
            upd7220_lpen(&g, 0, 0);
            upd7220_set_retrace(&g, 0, 1, 1);
            upd7220_set_retrace(&g, 0, 0, 0);
            upd7220_lpen(&g, 1, 0xfffff);
            CHECK(g.sr & UPD7220_SR_LPEN);
            check_readback(0xc0, last, 0);
        }
    }
}

static void
mixed_character_areas(void)
{
    const uint8_t wmask[] = { 0xff, 0xff, 0x80 };
    const uint8_t addr[] = { 0x34, 0x12, 3 };
    upd7220_display_line_t row;
    upd7220_init(&g, upd72020, NULL, rd, wr);
    cmd(0x5a, wmask, sizeof(wmask));
    mask(0x55aa);
    cmd(0x49, addr, sizeof(addr));
    CHECK(g.ead == 0x31234 && g.mask == 0x55aa);
    for (unsigned i = 0; i < 4; i++)
        pram(i << 16, 10, 0, 0, i);
    upd7220_latch_partitions(&g, 0x0f);
    CHECK(upd7220_get_display_line(&g, 30, &row) && row.character && row.addr == 0x30000);
    pram(0, 10, 1, 0, 1);
    upd7220_latch_partitions(&g, 2);
    CHECK(!upd7220_get_display_line(&g, 20, &row));
}

static void
write_mask_and_dma(void)
{
    const uint8_t wmask[] = { 0xf0, 0x0f, 0x80 };
    const uint8_t curs[] = { 0xff, 0xff, 0x0f, 0x80 };
    const uint8_t raw[] = { 0x30, 0x12 };
    upd7220_init(&g, upd72020, NULL, rd, wr);
    param(0x0f, 2);
    cmd(0x5a, wmask, sizeof(wmask));
    cmd(0x49, curs, sizeof(curs));
    CHECK(g.wg && g.ead == 0xfffff);
    mask(0xf0ff);
    figs(2, 1, 0);
    ram[0xfffff] = ram[0] = 0xaaaa;
    cmd(0x20, raw, sizeof(raw));
    CHECK(ram[0xfffff] == 0xaa3a && ram[0] == 0xaa3a && g.ead == 1);
    CHECK(g.mask == 0xf0ff && g.wmask == 0x0ff0);
    /* With PN=1, P3 bit 3 selects A19, not the write gate. */
    const uint8_t bitmap[] = { 0, 0, 8, 0 };
    cmd(0x49, bitmap, sizeof(bitmap));
    CHECK(!g.wg && g.ead == 0x80000);
    mask(0xffff);
    ram[0x80000] = 0xffff;
    cmd(0x20, raw, sizeof(raw));
    CHECK(ram[0x80000] == 0xf00f);
    /* A static write mask must not rotate with the figure mask. */
    const uint8_t pattern[] = { 0xff, 0xff };
    const uint8_t point[] = { 0, 0, 0, 0 };
    cmd(0x78, pattern, sizeof(pattern));
    cmd(0x49, point, sizeof(point));
    figs(2, 15, 0);
    ram[0] = 0;
    cmd(0x6c, NULL, 0);
    CHECK(ram[0] == 0x0ff0 && g.wmask == 0x0ff0);
    cmd(0x24, NULL, 0);
    CHECK(!(g.sr & UPD7220_SR_DMA) && !g.dma_drq);
    cmd(0xa4, NULL, 0);
    CHECK(!(g.sr & UPD7220_SR_DMA) && !g.dma_drq);
    cmd(0x00, NULL, 0);
    CHECK(!g.wg && !g.wmask_control && g.wmask == 0xffff);
    cmd(0x24, NULL, 0);
    CHECK((g.sr & UPD7220_SR_DMA) && g.dma_drq);
    cmd(0x00, NULL, 0);
    const uint8_t dma_mask[] = { 0x0f, 0xf0, 0 };
    cmd(0x5a, dma_mask, sizeof(dma_mask));
    mask(0xffff);
    figs(2, 0, 1);
    ram[0] = 0xaaaa;
    cmd(0x24, NULL, 0);
    upd7220_dack_write(&g, 0x55);
    upd7220_dack_write(&g, 0x55);
    CHECK(ram[0] == 0x5aa5 && !g.dma_drq);
}

/* Arrange for the first RMW to be requested at the specified display
 * word after the 18 clocks taken to decode FIGD. */
static void
dt_draw(unsigned word, unsigned line, unsigned wait)
{
    unsigned h = word * 2;
    if (h < 18) {
        h += COL_LINE_CLOCKS;
        line--;
    }
    upd7220_set_bus_position(&g, h - 18, (uint16_t) line);
    writes = 0;
    send(0x6c, NULL, 0);
    upd7220_advance(&g, 18 + wait + 3);
    CHECK(!writes);
    upd7220_advance(&g, 1);
    CHECK(writes == 1 && !(g.sr & UPD7220_SR_DRAW));
}

static void
dual_port_vram(void)
{
    const uint8_t sync[] = { 0x12, 0x26, 0x82, 0x0c, 4, 1, 0xe0, 0x55 };
    uint8_t       wmask[] = { 0xff, 0xff, 0x20 };
    upd7220_init(&g, upd72020, NULL, rd, wr);
    cmd(0x0f, sync, sizeof(sync));
    upd7220_enable_bus_timing(&g, 1);
    pram(0xf8, 480, 0, 0, 0);
    cmd(0x5a, wmask, sizeof(wmask));
    upd7220_lpen(&g, 1, 0x1234);
    CHECK(!g.lpen_level && g.lpen_age == 2);
    dt_draw(0, g.vbp, 4); /* DT followed by one dummy display cycle */
    dt_draw(4, g.vbp, 0); /* drawing during flashless display */
    dt_draw(7, g.vbp, 6); /* a two-word RMW would overlap DT at DAD=100h */
    dt_draw(8, g.vbp, 4);
    dt_draw(8, 1, 0);     /* no DT in VBP in mode 0 */
    pram(0xfe, 480, 0, 1, 0);
    dt_draw(0, g.vbp, 6); /* successive DTs for FEh and 00h */
    pram(0xf8, 480, 1, 1, 0);
    dt_draw(8, g.vbp, 4); /* DAD repeats 00h, only one DT */
    wmask[2] = 0x30;
    cmd(0x5a, wmask, sizeof(wmask));
    dt_draw(4, 1, 4);
    wmask[2] = 0x38;
    cmd(0x5a, wmask, sizeof(wmask));
    dt_draw(4, 1, 0);
    dt_draw(8, 1, 4);

    param(0x0f, 2);
    for (unsigned i = 0; i < 2; i++) {
        wmask[2] = (uint8_t) (i << 3);
        cmd(0x5a, wmask, sizeof(wmask));
        send(0x6c, NULL, 0);
        upd7220_advance(&g, 18);
        CHECK(upd7220_blank_active(&g) == !i);
        CHECK(!(upd7220_read(&g, 0) & UPD7220_SR_HBLANK));
        upd7220_advance(&g, 4);
    }
}

static void
external_sync(void)
{
    const uint8_t sync[] = { 0x0b, 0x26, 0x82, 0x0c, 4, 1, 0xe0, 0x55 };
    const uint8_t wmask[] = { 0xff, 0xff, 0x40 };
    upd7220_init(&g, upd72020, NULL, rd, wr);
    cmd(0x0f, sync, sizeof(sync));
    upd7220_enable_bus_timing(&g, 1);
    param(0x4b, 0x40);
    upd7220_set_retrace(&g, 0, 1, 1);
    upd7220_set_retrace(&g, 0, 0, 1);
    CHECK(g.bus_hclock == 80 && !g.bus_line && g.field);
    cmd(0x5a, wmask, sizeof(wmask));
    for (unsigned i = 0; i < 2; i++) {
        upd7220_set_retrace(&g, 0, 1, 1);
        upd7220_set_retrace(&g, 0, 0, 1);
        CHECK(g.bus_hclock == 88 && !g.bus_line && !g.field);
    }
    cmd(0x6f, NULL, 0);
    upd7220_set_bus_position(&g, 14, 5);
    upd7220_set_retrace(&g, 0, 1, 1);
    upd7220_set_retrace(&g, 0, 0, 1);
    CHECK(g.bus_hclock == 14 && g.bus_line == 5);
}

static void
microcode_blank(void)
{
    /* Start both blanked and unblanked to distinguish setting DISP
     * from simply ignoring 05h on the original 7220. */
    for (unsigned de = 0; de < 2; de++) {
        cmd(0x0c | de, NULL, 0);
        CHECK(g.de == de && g.resync == !de);
        cmd(0x05, NULL, 0);
        CHECK(g.de == (g.model == upd7220) && !g.resync);
    }
}

static void
microcode_scroll(void)
{
    upd7220_init(&g, upd7220a, NULL, rd, wr);
    for (unsigned i = 0; i < 16; i++)
        g.ra[i] = i + 1;

    /* Suspend a synthetic PRAM write loop between parameters. */
    g.control[0x40] = 0x08a8; /* DB -> RA */
    g.control[0x14] = 0x0869; /* DB -> M */
    g.control[0x74] = 0x03a8; /* advance RA */
    cmd(0x74, (const uint8_t[]) { 0x31, 0x42 }, 2);
    CHECK(g.ra[4] == 0x31 && g.ra[5] == 0x42 && g.ra_addr == 6);

    /* Redirect only the frame entry to RA8. Pass through ROA 20h as
     * ordinary code and return with a nonstandard next address. */
    g.control[0x60] = 0x0643; /* IMM(8) -> RA */
    g.control[0x61] = 0x02c0; /* DADL -> 20h */
    g.control[0x20] = 0x0289; /* DADH -> 44h */
    g.control[0x44] = 0x0345; /* SLL  -> 62h */
    g.control[0x62] = 0x030b; /* SLH  -> 45h */
    g.control[0x45] = 0x0141; /* SCROLL_RET */
    upd7220_latch_partitions(&g, 0x0f);
    CHECK(!memcmp(g.ra_display, g.ra + 8, 4));
    CHECK(!memcmp(g.ra_display + 4, g.ra + 4, 12));
    CHECK(g.seq.roa == 0x14 && g.ra_addr == 6);
    upd7220_write(&g, 0, 0x53);
    upd7220_advance(&g, 4);
    CHECK(g.ra[6] == 0x53 && g.ra_addr == 7);
}

/* Seed the control store directly for synthetic programs. The public
 * loader accepts only a verified dump. */
static void
microcode_switch(void)
{
    uint8_t rom[UPD7220_ROM_SIZE] = { 0 };
    upd7220_init(&g, upd7220, NULL, rd, wr);
    CHECK(!upd7220_set_microcode(&g, rom, sizeof(rom)));
    rom[0x81] = 0x0c;
    CHECK(!upd7220_set_microcode(&g, rom, sizeof(rom) - 1));
    CHECK(!upd7220_set_microcode(&g, rom, sizeof(rom))); /* valid layout, wrong CRC */
    CHECK(!g.control[0x40]);
    g.control[0x40] = 0x0a00; /* DB -> DISP */
    microcode_blank();
    upd7220_init(&g, upd7220a, NULL, rd, wr);
    g.control[0x40] = 0x0a00;
    microcode_blank();

    upd7220_init(&g, upd7220, NULL, rd, wr);
    g.control[0x40] = 0x08e0; /* indirect jump */
    g.control[0x0f] = 0x0d00; /* 47h loads zoom instead of pitch */
    upd7220_write(&g, 1, 0x47);
    CHECK(!upd7220_set_microcode(&g, NULL, 0));
    upd7220_advance(&g, 4);
    CHECK(!g.busy_clocks && g.command_active && g.seq.roa == 0x0f);
    upd7220_write(&g, 0, 0x32);
    upd7220_advance(&g, 2);
    CHECK(!g.pitch && g.disp == 3 && g.gchr == 2);
    upd7220_reset(&g);
    param(0x47, 0x56);
    CHECK(!g.pitch && g.disp == 5 && g.gchr == 6);
    CHECK(upd7220_set_microcode(&g, NULL, 0));
    param(0x47, 80);
    CHECK(g.pitch == 80);

    /* Branch on A + 80h, selecting two different parameter destinations.
     * Even a read command must follow this ROM into a write handler. */
    upd7220_init(&g, upd7220a, NULL, rd, wr);
    g.control[0x40] = 0x2108;
    g.control[0x04] = 0x0c80;
    g.control[0x05] = 0x0cc0;
    param(0x7f, 0x12);
    param(0xe0, 0x34);
    CHECK(g.mask == 0x1234 && !g.fifo_count && !g.read_ready);

    /* Rewire the reply order. Send the mask high byte first and omit
     * the cursor bytes entirely, even for a standard CURD opcode. */
    g.control[0x40] = 0x1183;
    g.control[0x41] = 0x1100;
    upd7220_write(&g, 1, 0xe0);
    upd7220_advance(&g, 8);
    CHECK(upd7220_read(&g, 1) == 0x12);
    upd7220_advance(&g, 4);
    CHECK(upd7220_read(&g, 1) == 0x34);
    CHECK(!g.fifo_count && !g.read_ready);

    /* A new dispatch must not overwrite the VRAM input latch. */
    g.dbin          = 0x7654;
    g.control[0x40] = 0x1000; /* DBINL -> FIFO */
    upd7220_write(&g, 1, 0xe0);
    upd7220_advance(&g, 6);
    CHECK(upd7220_read(&g, 1) == 0x54);

    upd7220_init(&g, upd72020, NULL, rd, wr);
    CHECK(!upd7220_set_microcode(&g, rom, sizeof(rom)));
    param(0x47, 40);
    CHECK(g.pitch == 40);
}

static void
microcode_commands(const uint8_t *rom, upd7220_model_t model)
{
    const uint8_t sync[] = { 2, 0x26, 0x82, 0x0c, 4, 1, 0xe0, 0x55 };
    upd7220_init(&g, model, NULL, rd, wr);
    CHECK(upd7220_set_microcode(&g, rom, UPD7220_ROM_SIZE));
    cmd(0x00, sync, sizeof(sync));
    CHECK(g.mode == 2 && g.aw == 40 && g.al == 480 && g.vbp == 21 && !g.de);
    if (model == upd7220a) {
        microcode_blank();
        cursor(0x1234, 7);
        cmd(0x09, NULL, 0);
        CHECK(g.de && !g.resync && !g.ead);
    }
    cmd(0x6b, NULL, 0);
    CHECK(g.de);
    cmd(0x4b, (const uint8_t[]) { 0x8f, 0x4c, 0x72 }, 3);
    CHECK(g.lr == 16 && g.dc && g.ctop == 12 && g.cbot == 14 && g.br == 9);
    for (unsigned i = 0; i < 16; i++) {
        cursor(0x23456, i);
        CHECK(g.ead == 0x23456 && g.mask == (1u << i));
    }
    /* FFh goes through the read dispatcher to the CURD entry. */
    const uint8_t curd[] = { 0x56, 0x34, 2, 0, 0x80 };
    upd7220_write(&g, 1, 0xff);
    for (unsigned i = 0; i < sizeof(curd); i++) {
        upd7220_advance(&g, 32);
        CHECK(upd7220_read(&g, 0) & UPD7220_SR_DRDY);
        CHECK(upd7220_read(&g, 1) == curd[i]);
    }
    g.lad = 0x12345;
    g.sr |= UPD7220_SR_LPEN;
    upd7220_write(&g, 1, 0xc0);
    upd7220_advance(&g, 32);
    CHECK(!(g.sr & UPD7220_SR_LPEN));
    for (unsigned i = 0; i < 3; i++) {
        upd7220_advance(&g, 4);
        CHECK(upd7220_read(&g, 1) == (uint8_t) (g.lad >> (8 * i)));
    }

    /* Interrupt a PRAM stream with SCROLL and resume at the same byte. */
    cmd(0x74, (const uint8_t[]) { 1, 2, 3, 4 }, 4);
    upd7220_latch_partitions(&g, 2);
    CHECK(!memcmp(&g.ra[4], &g.ra_display[4], 4) && g.ra_display[5] == 2);
    upd7220_write(&g, 0, 0x55);
    upd7220_advance(&g, 8);
    CHECK(g.ra[8] == 0x55 && g.ra_addr == 9);

    param(0x47, 8);
    figs(2, 3, 0x1234);
    CHECK(g.figs.dc == 3 && g.figs.d == 0x1234 && g.figs.d2 == 0x1234);
    CHECK(g.figs.d1 == 0x3fff && g.figs.dm == 0x3fff);
    cursor(0x100, 0);
    ram[0x100] = 0;
    cmd(0x6c, NULL, 0);
    CHECK(ram[0x100] == 5 && g.mask == 16);
    cmd(0x7e, (const uint8_t[]) { 2, 1 }, 2);
    cursor(0x100, 0);
    figs(0x12, 1, 2);
    ram[0x100] = ram[0xf8] = 0;
    send(0x68, NULL, 0);
    param(0x47, 9); /* Must wait for the second row, including DB -> A. */
    CHECK(g.pitch == 9);
    CHECK(ram[0x100] == 1 && ram[0xf8] == 2 && !(g.sr & UPD7220_SR_DRAW));

    param(0x0f, 0);
    figs(2, 0, 1);
    cursor(0x120, 0);
    mask(0xffff);
    cmd(0x20, (const uint8_t[]) { 0xcd, 0xab, 0x34, 0x12 }, 4);
    CHECK(ram[0x120] == 0xabcd && ram[0x121] == 0x1234);
    ram[0x122] = ram[0x123] = 0xffff;
    param(0x30, 0x42);
    param(0x38, 0x53);
    CHECK(ram[0x122] == 0xff42 && ram[0x123] == 0x53ff);
    /* The 10h alias reaches the word loop despite CR bit 4. */
    cmd(0x10, (const uint8_t[]) { 0x57, 0x13 }, 2);
    CHECK(ram[0x124] == 0x1357);

    param(0x0f, 2);
    rdat_counts();
    cursor(0x200, 0);
    figs(2, 80, 1);
    upd7220_write(&g, 1, 0xb8);
    upd7220_advance(&g, 32);
    CHECK(upd7220_read(&g, 1) == 0x80);
    param(0x47, 42); /* abort the byte stream */
    CHECK(g.pitch == 42 && !g.transfer_words_left && !(g.sr & UPD7220_SR_DRDY));

    cursor(0x300, 0);
    mask(0xffff);
    figs(2, 0, 1);
    cmd(0x24, NULL, 0);
    CHECK((g.sr & UPD7220_SR_DMA) && g.dma_drq && g.dma_bytes_left == 2);
    upd7220_dack_write(&g, 0x43);
    upd7220_dack_write(&g, 0x21);
    CHECK(!(g.sr & UPD7220_SR_DMA) && ram[0x300] == 0x2143);

    send(0x62, NULL, 0);
    send(0x47, (const uint8_t[]) { 99 }, 1);
    upd7220_advance(&g, 1000);
    CHECK(!g.busy_clocks && g.fifo_count == 2 && g.pitch == 42);
    send(0x08, NULL, 0);
    CHECK((g.ead == 0) == (model == upd7220a));
    send(0x01, NULL, 0);
    param(0x47, 88);
    CHECK(g.pitch == 88 && !g.fifo_count && !g.ead);
}

static void
microcode_rom(const char *path)
{
    uint8_t rom[UPD7220_ROM_SIZE + 1];
    FILE   *fp = fopen(path, "rb");
    CHECK(fp != NULL);
    size_t size = fread(rom, 1, sizeof(rom), fp);
    fclose(fp);
    CHECK(size == UPD7220_ROM_SIZE);
    upd7220_init(&g, upd72020, NULL, rd, wr);
    CHECK(!upd7220_set_microcode(&g, rom, size));

    /* A single low bit outside the dispatch entry passes the layout
     * checks. Reject it without modifying the installed copy. */
    upd7220_init(&g, upd7220a, NULL, rd, wr);
    CHECK(upd7220_set_microcode(&g, rom, size));
    rom[0] ^= 1;
    CHECK(!upd7220_set_microcode(&g, rom, size));
    rom[0] ^= 1;
    for (unsigned i = 0; i < size; i += 2)
        CHECK(g.control[i / 2] == (rom[i] | (rom[i + 1] << 8)));

    microcode_commands(rom, upd7220);
    microcode_commands(rom, upd7220a);
    rdat_steps(upd7220, 2, rom);
    rdat_steps(upd7220, 0, rom);
    rdat_steps(upd7220a, 2, rom);
    rdat_steps(upd7220a, 0, rom);
}

int
main(void)
{
    microcode_switch();
    microcode_scroll();
    const char *path = getenv("UPD7220_TEST_ROM");
    if (path && *path)
        microcode_rom(path);
    model_commands();
    expanded_addresses();
    mixed_character_areas();
    write_mask_and_dma();
    dual_port_vram();
    external_sync();
    sync_and_pitch();
    cursor_and_mask();
    word_writes();
    col_graphics();
    rdat_counts();
    rdat_steps(upd7220, 2, NULL);
    rdat_steps(upd7220, 0, NULL);
    rdat_steps(upd7220a, 2, NULL);
    rdat_steps(upd7220a, 0, NULL);
    fill_rate();
    dma_raster_lines();
    dma_rate_and_rectangle();
    latched_partitions();
    graphics_lines();
    text_lines_and_cursor();
    printf("uPD7220: %u checks, %u failures\n", checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
