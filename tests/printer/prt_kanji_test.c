/* Exercise the Japanese printers: command parsing, positions, characters,
 * graphics and pages. The printers are the production code, included here;
 * the parallel port, timers and files are stubs, and a page is inspected
 * instead of being written as a PNG file.
 *
 * Characters are printed with a made-up font ROM in which every one is a
 * solid block, so that a character's cell can be measured on the page. */
#include "../../src/printer/prt_kanji.c"

#if __has_include("../../src/printer/prt_pr201.c")
#    include "../../src/printer/prt_pr201.c"
#    define HAVE_PR201
#endif
#if __has_include("../../src/printer/prt_escpj.c")
#    include "../../src/printer/prt_escpj.c"
#    define HAVE_ESCPJ
#endif

static unsigned checks;
static unsigned failures;
#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                \
        }                                                              \
    } while (0)

FT_Library         ft_lib;
char               usr_path[1024];
uint64_t           TIMER_USEC = 1;
uint64_t           tsc;
uint64_t           ISACONST;
cpu_state_t        cpu_state;
static int         paper;
static int         use_rom = 1;
static int         page_count;
static const char *save_as;
static int         last_w;
static int         last_h;
static uint8_t    *last_page;

void        pclog(UNUSED(const char *fmt), ...) { }
void        fatal(UNUSED(const char *fmt), ...) { abort(); }
void        timer_add(pc_timer_t *t, UNUSED(void (*cb)(void *)), UNUSED(void *p), UNUSED(int s)) { (void) t; }
void        timer_enable(UNUSED(pc_timer_t *t)) { }
void        timer_disable(UNUSED(pc_timer_t *t)) { }
void        timer_stop(UNUSED(pc_timer_t *t)) { }
void        timer_on_auto(UNUSED(pc_timer_t *t), UNUSED(double p)) { }
void        lpt_irq(UNUSED(void *p), UNUSED(int r)) { }
int         device_get_config_int(UNUSED(const char *n)) { return paper; }
const char *device_get_config_string(UNUSED(const char *n)) { return use_rom ? NULL : getenv("KPRT_TEST_FONT"); }
int         device_get_instance(void) { return 1; }
int         rom_present(UNUSED(const char *fn)) { return 0; }
void        rom_get_full_path(char *d, UNUSED(const char *fn)) { d[0] = 0; }
void        path_append_filename(char *d, UNUSED(const char *a), const char *b) { strcpy(d, b); }
void        path_slash(UNUSED(char *p)) { }
int         plat_dir_check(UNUSED(char *p)) { return 1; }
int         plat_dir_create(UNUSED(char *p)) { return 0; }
void        plat_tempfile(char *d, UNUSED(char *p), char *s) { strcpy(d, s); }

uint8_t *
pc9801_video_load_font_rom(void)
{
    uint8_t *rom;

    if (!use_rom)
        return NULL;
    rom = malloc(0x100000);
    memset(rom, 0xff, 0x100000);
    /* One character with a mark at its top left only, to see it turned. */
    memset(&rom[((0x10 << 8) | 0x21) << 5], 0x00, 32);
    memset(&rom[((0x10 << 8) | 0x21) << 5], 0xf0, 1);
    return rom;
}

void *
lpt_attach_ex(UNUSED(int port), UNUSED(void (*wd)(uint8_t, void *)), UNUSED(void (*wc)(uint8_t, void *)),
              UNUSED(void (*st)(uint8_t, uint8_t, void *)), UNUSED(uint8_t (*rs)(void *)), UNUSED(uint8_t (*rc)(void *)),
              UNUSED(void (*ed)(uint8_t, uint8_t, void *)), UNUSED(void (*er)(uint8_t, void *)), void *p)
{
    return p;
}

void
png_write_rgb(UNUSED(char *fn), uint8_t *pix, int16_t w, int16_t h, UNUSED(uint16_t pitch), PALETTE pal)
{
    page_count++;
    last_w = w;
    last_h = h;
    free(last_page);
    last_page = malloc((size_t) w * h);
    memcpy(last_page, pix, (size_t) w * h);

    if (save_as) {
        char  path[256];
        FILE *f;

        snprintf(path, sizeof(path), "%s-%d.ppm", save_as, page_count);
        f = fopen(path, "wb");
        if (f) {
            fprintf(f, "P6\n%d %d\n255\n", w, h);
            for (int i = 0; i < w * h; i++) {
                const uint8_t rgb[3] = { pal[pix[i]].r, pal[pix[i]].g, pal[pix[i]].b };

                fwrite(rgb, 1, 3, f);
            }
            fclose(f);
        }
    }
}

static void
put(void *dev, const void *data, size_t len)
{
    const uint8_t *p = data;

    for (size_t i = 0; i < len; i++) {
        kprt_write_data(p[i], dev);
        kprt_write_ctrl(0x0d, dev);
        kprt_write_ctrl(0x0c, dev);
    }
}
#define PUT(dev, s) put(dev, s, sizeof(s) - 1)

/* What is at a place given in inches, on the page last ejected: the NEC
   colour code, or 7 if it is blank. */
static int
at(double x, double y)
{
    const int px = (int) (x * KPRT_DPI);
    const int py = (int) (y * KPRT_DPI);
    uint8_t   v;

    if (!last_page || (px < 0) || (py < 0) || (px >= last_w) || (py >= last_h))
        return -1;
    v = last_page[py * last_w + px];
    return (v & 0x1f) ? (((v & 0x80) ? 0 : 1) | ((v & 0x40) ? 0 : 2) | ((v & 0x20) ? 0 : 4)) : 7;
}

/* Whether the cell starting at (x, y) is printed in full, and only it. */
static bool
cell(double x, double y, double w, double h)
{
    const double e = 0.006;

    return (at(x + e, y + e) == 0) && (at(x + w - e, y + e) == 0) && (at(x + e, y + h - e) == 0) &&
           (at(x + w - e, y + h - e) == 0);
}

static void
close_printer(const device_t *device, void *dev)
{
    device->close(dev);
}

#ifdef HAVE_PR201
static void *
open_pr201(void)
{
    page_count = 0;
    return lpt_prt_pr201_device.init(&lpt_prt_pr201_device);
}

static void
test_pr201_text(void)
{
    void *dev = open_pr201();

    /* 10 CPI: characters are 12 of 16 dots wide, in the middle. */
    PUT(dev, "AA\r\nA\r\x0c");
    CHECK(page_count == 1);
    CHECK((last_w == (int) (A4_PAGE_WIDTH * 360)) && (last_h == (int) (A4_PAGE_HEIGHT * 360)));
    CHECK(cell(0.0125, 0.0, 0.075, 0.15));
    CHECK(at(0.1, 0.05) == 7);
    CHECK(cell(0.1125, 0.0, 0.075, 0.15));
    CHECK(at(0.25, 0.05) == 7);
    CHECK(cell(0.0125, 1.0 / 6.0, 0.075, 0.15));

    /* Only CR returns the print head. */
    PUT(dev, "A\nA\x0c" "A\r\x0c");
    CHECK(cell(0.2125, 0.0, 0.075, 0.15));
    CHECK(at(0.05, 0.05) == 7);
    CHECK(page_count == 3);

    /* Nothing on the page: nothing written. */
    PUT(dev, "\x0c\r\x0c");
    CHECK(page_count == 3);

    /* Kanji are 24 dots wide; half-width ones come as 00h xx or 29h xx. */
    PUT(dev, "\x1bK" "\x30\x22" "\x00\x41" "\x21\x21" "\x29\x41" "\x1bH" "A\r\x0c");
    CHECK(cell(0.0, 0.0, 0.15, 0.15));
    CHECK(cell(0.15, 0.0, 0.075, 0.15));
    CHECK(at(0.23, 0.05) == 7);
    CHECK(cell(0.375, 0.0, 0.075, 0.15));
    CHECK(cell(0.4625, 0.0, 0.075, 0.15));

    /* A control code in the middle of a kanji ends it. */
    PUT(dev, "\x1bK\x30\r\n\x30\x22\r\x0c");
    CHECK(at(0.05, 0.05) == 7);
    CHECK(cell(0.0, 1.0 / 6.0, 0.15, 0.15));

    /* Double height moves the whole line's baseline, and feeds two lines. */
    PUT(dev, "\x1b" "c1" "\x1bK\x30\x22\x1b" "e21\x30\x22\x1b" "e11\r\n\x30\x22\r\x0c");
    CHECK(at(0.05, 0.05) == 7);
    CHECK(cell(0.0, 0.15, 0.15, 0.15));
    CHECK(cell(0.15, 0.0, 0.15, 0.3));
    CHECK(cell(0.0, 2.0 / 6.0, 0.15, 0.15));

    /* Deselected, it ignores everything, also what looks like a command. */
    PUT(dev, "\x1b" "c1\x13" "AB\x1bK\x11" "A\r\x0c");
    CHECK(cell(0.0125, 0.0, 0.075, 0.15));
    CHECK(at(0.15, 0.05) == 7);

    /* Repeat, unknown commands, and the right margin. */
    PUT(dev, "\x1bz\x1bR010A\r\x0c");
    CHECK(cell(0.9125, 0.0, 0.075, 0.15));
    CHECK(at(1.05, 0.05) == 7);
    PUT(dev, "\x1b/005\x1bR006A\r\x0c");
    CHECK(cell(0.4125, 0.0, 0.075, 0.15));
    CHECK(at(0.55, 0.05) == 7);
    CHECK(cell(0.0125, 1.0 / 6.0, 0.075, 0.15));

    /* Vertical writing turns a mark at the top left to the bottom left. */
    PUT(dev, "\x1b" "c1\x1bK\x30\x21\r\x0c");
    CHECK((at(0.01, 0.005) == 0) && (at(0.01, 0.145) == 7));
    PUT(dev, "\x1bt\x30\x21\r\x0c");
    CHECK((at(0.005, 0.01) == 7) && (at(0.005, 0.14) == 0));

    /* Two half-width characters in one cell. */
    PUT(dev, "\x1bq\x00\x31\x00\x32\x30\x22\r\x0c");
    CHECK(cell(0.0, 0.0, 0.15, 0.15));
    CHECK(cell(0.15, 0.0, 0.15, 0.15));
    CHECK(at(0.31, 0.05) == 7);

    close_printer(&lpt_prt_pr201_device, dev);
}

static void
test_pr201_position(void)
{
    void *dev = open_pr201();

    /* Tabs: set, part cleared, all cleared. */
    PUT(dev, "\x1b(010,020,030.\x09" "A\x1b)020.\x09" "A\x1b" "2\x09" "A\r\x0c");
    CHECK(cell(1.0125, 0.0, 0.075, 0.15));
    CHECK(at(2.05, 0.05) == 7);
    CHECK(cell(3.0125, 0.0, 0.075, 0.15));
    CHECK(cell(3.1125, 0.0, 0.075, 0.15));

    /* ESC F counts dots; ESC T 1/120 inch; US feeds lines. */
    PUT(dev, "\x1b" "F0160A\r\x1bT60\nA\r\x1b" "A\x1f\x13" "A\r\x0c");
    CHECK(cell(1.0125, 0.0, 0.075, 0.15));
    CHECK(cell(0.0125, 0.5, 0.075, 0.15));
    CHECK(cell(0.0125, 1.0, 0.075, 0.15));

    /* VT goes to every 6th line, or to VFU channel 2. */
    PUT(dev, "A\r\x0b" "A\r\x0b" "A\r\x0c");
    CHECK(cell(0.0125, 1.0, 0.075, 0.15));
    CHECK(cell(0.0125, 2.0, 0.075, 0.15));
    PUT(dev, "\x1d\x41\x40\x40\x40\x42\x40\x40\x40\x44\x40\x40\x40\x41\x40\x1e");
    PUT(dev, "A\r\x0b" "A\r\x1f\x03" "A\r\x0c");
    CHECK(cell(0.0125, 2.0 / 6.0, 0.075, 0.15));
    CHECK(cell(0.0125, 4.0 / 6.0, 0.075, 0.15));

    /* This VFU's page is 6 lines long. */
    page_count = 0;
    PUT(dev, "A\r\n\n\n\n\n\n");
    CHECK(page_count == 1);
    PUT(dev, "A\r\x0c");
    CHECK(page_count == 2);
    CHECK(cell(0.0125, 0.0, 0.075, 0.15));

    /* ESC a and ESC b eject only a page with something on it. */
    PUT(dev, "\x1b" "a\x1b" "b");
    CHECK(page_count == 2);

    close_printer(&lpt_prt_pr201_device, dev);
}

static void
test_pr201_graphics(void)
{
    void  *dev = open_pr201();
    double d   = 1.0 / 160.0;

    /* 24 dots: bit 0 of the first byte is on top. */
    PUT(dev, "\x1bJ0002\x01\x00\x80\xff\xff\xff" "\r\x0c");
    CHECK(at(0.5 * d, 0.5 * d) == 0);
    CHECK(at(0.5 * d, 1.5 * d) == 7);
    CHECK(at(0.5 * d, 23.5 * d) == 0);
    CHECK(at(1.5 * d, 12.5 * d) == 0);
    CHECK(at(2.5 * d, 12.5 * d) == 7);

    /* Colours mix: red over yellow stays red, over cyan it is black. */
    PUT(dev, "\x1b" "C6\x1bU0010\xff\xff\xff\r\x1b" "C2\x1bU0005\xff\xff\xff\r\x0c");
    CHECK(at(2.5 * d, 5.5 * d) == 2);
    CHECK(at(7.5 * d, 5.5 * d) == 6);
    PUT(dev, "\x1b" "C5\x1bU0010\xff\xff\xff\r\x1b" "C2\x1bU0005\xff\xff\xff\x1b" "C0\r\x0c");
    CHECK(at(2.5 * d, 5.5 * d) == 0);
    CHECK(at(7.5 * d, 5.5 * d) == 5);

    /* 8 and 16 dots have the same height; data may look like commands. */
    PUT(dev, "\x1bS0002\x1b\x80" "\x1bI0001\x00\x80\r\x0c");
    CHECK(at(0.5 * d, 1.0 * d) == 0);
    CHECK(at(1.5 * d, 15.0 * d) == 0);
    CHECK(at(2.5 * d, 15.5 * d) == 0);
    CHECK(at(2.5 * d, 14.5 * d) == 7);

    /* An underline runs on through dot spaces. */
    PUT(dev, "\x1bK\x1bX\x30\x22\x1b\x08\x1bY\r\x0c");
    CHECK(at(0.15 + 4.5 * d, 23.5 * d) == 0);
    CHECK(at(0.15 + 8.5 * d, 23.5 * d) == 7);

    close_printer(&lpt_prt_pr201_device, dev);
}
#endif

#ifdef HAVE_ESCPJ
static void *
open_escpj(void)
{
    page_count = 0;
    return lpt_prt_escpj_device.init(&lpt_prt_escpj_device);
}

static void
test_escpj_text(void)
{
    const double em  = 24.0 / 180.0;
    const double off = (0.1 - em / 2.0) / 2.0;
    void        *dev = open_escpj();

    PUT(dev, "A\r\nA\x0c");
    CHECK(page_count == 1);
    CHECK(cell(off, 0.0, em / 2.0, em));
    CHECK(at(0.12, 0.05) == 7);
    CHECK(cell(off, 1.0 / 6.0, em / 2.0, em));

    /* Kanji: 24 dots and 3 of space; half width, 12 and 2. */
    PUT(dev, "\x1c&\x30\x22\x30\x22\x1c\x0f\x23\x41\x30\x22\x1c\x12\x1c.A\x0c");
    CHECK(cell(0.0, 0.0, em, em));
    CHECK(at(0.142, 0.05) == 7);
    CHECK(cell(0.15, 0.0, em, em));
    CHECK(cell(0.3, 0.0, em / 2.0, em));
    CHECK(cell(0.3 + 14.0 / 180.0, 0.0, em / 2.0, em));
    CHECK(cell(0.3 + 28.0 / 180.0 + off, 0.0, em / 2.0, em));

    /* Without spaces, kanji touch. */
    PUT(dev, "\x1c&\x1cS\x00\x00\x30\x22\x30\x22\x0c");
    CHECK(at(em, 0.05) == 0);

    /* Quadruple size moves the baseline of its line and the next line. */
    PUT(dev, "\x1b@\x1c&\x30\x22\x1cW1\x30\x22\x1cW0\r\n\x30\x22\x0c");
    CHECK(at(0.05, 0.05) == 7);
    CHECK(cell(0.0, em, em, em));
    CHECK(cell(0.15, 0.0, em * 2.0, em * 2.0));
    CHECK(cell(0.0, 1.0 / 6.0 + em, em, em));

    /* Double width until the end of the line. */
    PUT(dev, "\x1b@\x1c&\x1cS\x00\x00\x0e\x30\x22\x30\x22\r\n\x30\x22\x0c");
    CHECK(cell(0.0, 0.0, em * 2.0, em));
    CHECK(at(em * 4.0 - 0.01, 0.05) == 0);
    CHECK(at(em + 0.01, 1.0 / 6.0 + 0.05) == 7);

    /* 15 and 17 CPI characters do not overlap. */
    PUT(dev, "\x1b@\x0f" "A A\x0c");
    CHECK(at(1.5 / 17.14, 0.05) == 7);
    CHECK(at(2.5 / 17.14, 0.05) == 0);

    /* Vertical writing, and two characters in one cell. */
    PUT(dev, "\x1b@\x1c&\x1cJ\x30\x21\x0c");
    CHECK((at(0.005, 0.01) == 7) && (at(0.005, em - 0.01) == 0));
    PUT(dev, "\x1c" "D\x23\x31\x23\x32\x0c");
    CHECK(cell(0.0, 0.0, em, em));

    close_printer(&lpt_prt_escpj_device, dev);
}

static void
test_escpj_position(void)
{
    const double em  = 24.0 / 180.0;
    const double off = (0.1 - em / 2.0) / 2.0;
    void        *dev = open_escpj();

    /* ESC $ 1/60 inch, ESC \ 1/180 and signed, tabs every 8 columns. */
    PUT(dev, "\x1b$\x3c\x00" "A\x1b\\\xee\xff" "A\x09" "A\x0c");
    CHECK(cell(1.0 + off, 0.0, em / 2.0, em));
    CHECK(at(1.15, 0.05) == 7);
    CHECK(cell(1.6 + off, 0.0, em / 2.0, em));
    PUT(dev, "\x1b" "D\x05\x0a\x00\x09" "A\x09" "A\x09" "A\x0c");
    CHECK(cell(0.5 + off, 0.0, em / 2.0, em));
    CHECK(cell(1.0 + off, 0.0, em / 2.0, em));
    CHECK(cell(1.1 + off, 0.0, em / 2.0, em));

    /* Line spacing and vertical movement. */
    PUT(dev, "\x1b" "3\x5a\r\nA\r\x1bJ\xb4" "A\r\x1b(V\x02\x00\xd0\x02" "A\x0c");
    CHECK(cell(off, 0.5, em / 2.0, em));
    CHECK(cell(off, 1.5, em / 2.0, em));
    CHECK(cell(off, 2.0, em / 2.0, em));

    /* A page of 3 lines. */
    PUT(dev, "\x1b@\x1b" "C\x03");
    page_count = 0;
    PUT(dev, "A\r\nA\r\nA\r\nA\r\n");
    CHECK(page_count == 1);
    PUT(dev, "\x0c");
    CHECK(page_count == 2);

    /* Margins, and wrapping at the right one. */
    PUT(dev, "\x1b@\x1bl\x0a\x1bQ\x0f" "AAAAAA\x0c");
    CHECK(cell(1.0 + off, 0.0, em / 2.0, em));
    CHECK(cell(1.4 + off, 0.0, em / 2.0, em));
    CHECK(at(1.55, 0.05) == 7);
    CHECK(cell(1.0 + off, 1.0 / 6.0, em / 2.0, em));

    close_printer(&lpt_prt_escpj_device, dev);
}

static void
test_escpj_graphics(void)
{
    const double d = 1.0 / 180.0;
    void        *dev = open_escpj();

    /* 24 dots at 180 dpi: the top dot is bit 7 of the first byte. */
    PUT(dev, "\x1b*\x27\x02\x00\x80\x00\x01\xff\xff\xff\x0c");
    CHECK((at(0.5 * d, 0.5 * d) == 0) && (at(0.5 * d, 1.5 * d) == 7) && (at(0.5 * d, 23.5 * d) == 0));
    CHECK((at(1.5 * d, 10.5 * d) == 0) && (at(2.5 * d, 10.5 * d) == 7));

    /* 8 dots, through ESC K at 60 dpi and then at ESC ?'s 80. */
    PUT(dev, "\x1bK\x02\x00\x80\x01" "A\x0c");
    CHECK((at(0.008, 0.008) == 0) && (at(0.025, 0.008) == 7) && (at(0.025, 7.5 / 60.0) == 0));
    PUT(dev, "\x1b?K\x04\x1bK\x01\x00\xff\x0c");
    CHECK((at(0.012, 0.05) == 0) && (at(0.014, 0.05) == 7));

    /* Raster graphics, plain and run-length encoded, then text. */
    PUT(dev, "\x1b.\x00\x14\x14\x08\x10\x00"
             "\x80\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xff\xff\r\x0c");
    CHECK((at(0.5 * d, 0.5 * d) == 0) && (at(1.5 * d, 0.5 * d) == 7) && (at(15.5 * d, 0.5 * d) == 0));
    CHECK((at(5.5 * d, 7.5 * d) == 0) && (at(5.5 * d, 6.5 * d) == 7));
    PUT(dev, "\x1b.\x01\x14\x14\x08\x10\x00\x01\x80\x01\xf5\x00\x01\xff\xff\x1b$\x3c\x00" "A\x0c");
    CHECK((at(0.5 * d, 0.5 * d) == 0) && (at(1.5 * d, 0.5 * d) == 7) && (at(15.5 * d, 0.5 * d) == 0));
    CHECK((at(5.5 * d, 7.5 * d) == 0) && (at(5.5 * d, 6.5 * d) == 7));
    CHECK(at(1.05, 0.05) == 0);

    /* Colours: 4 is yellow and 5 red, in ESC/P's numbers. */
    PUT(dev, "\x1br\x04\x1b*\x27\x01\x00\xff\xff\xff\x1br\x05\x1b*\x27\x01\x00\xff\xff\xff\x1br\x00\x0c");
    CHECK((at(0.5 * d, 0.05) == 6) && (at(1.5 * d, 0.05) == 2));

    /* Skipped: user characters, unknown ESC ( commands. */
    PUT(dev, "\x1b&\x00\x41\x42\x00\x02\x00" "ABCDEF\x00\x01\x00" "ABC\x1b(Z\x03\x00" "ABC"
             "\x1b$\x3c\x00" "A\x0c");
    CHECK((at(0.05, 0.05) == 7) && (at(1.05, 0.05) == 0));

    close_printer(&lpt_prt_escpj_device, dev);
}
#endif

/* With a font given in KPRT_TEST_FONT, save sample pages to look at. */
static void
make_samples(const char *dir)
{
    /* "Kanji test, 86Box ga insatsu shimashita." and vertical punctuation. */
    static const uint8_t text[] = "\x34\x41\x3b\x7a\x25\x46\x25\x39\x25\x48\x21\x22\x23\x38\x23\x36\x23\x42\x23\x6f\x23\x78"
                                  "\x24\x2c\x30\x75\x3a\x7e\x24\x37\x24\x5e\x24\x37\x24\x3f\x21\x23\x21\x56\x21\x3c\x21\x57";
    char                 name[512];

    use_rom = 0;
#ifdef HAVE_PR201
    void *dev = open_pr201();

    snprintf(name, sizeof(name), "%s/pr201", dir);
    save_as = name;
    PUT(dev, "PC-PR201 HS pica 10 CPI 0123456789 \\ ~ \xb1\xb2\xb3\xb4\xb5 \x1b&\xb1\xb2\xb3\xb4\xb5\x1b$\r\n");
    PUT(dev, "\x1b" "EElite 12 CPI 0123456789\r\n\x1bQCondensed 17 CPI 0123456789\r\n\x1bN\x1b!Bold\x1b\"\r\n\r\n\x1bK");
    put(dev, text, sizeof(text) - 1);
    PUT(dev, "\r\n\r\n\x1bt");
    put(dev, text, sizeof(text) - 1);
    PUT(dev, "\x1bq\x00" "1\x00" "2\r\n\r\n\x1bK\x1b" "e22");
    put(dev, text, 22);
    PUT(dev, "\x1b" "e11\r\n\r\n\x1b" "C2\x1bX");
    put(dev, text, 22);
    PUT(dev, "\x1bY\x1b" "C1");
    put(dev, text, 22);
    PUT(dev, "\x1b" "C0\r\n\x0c");
    close_printer(&lpt_prt_pr201_device, dev);
#endif
#ifdef HAVE_ESCPJ
    void *escpj = open_escpj();

    snprintf(name, sizeof(name), "%s/escpj", dir);
    save_as = name;
    PUT(escpj, "ESC/P 10 CPI 0123456789 \xb1\xb2\xb3\xb4\xb5\r\n\x1bM12 CPI 0123456789\r\n\x1bg15 CPI 0123456789\x1bP\r\n");
    PUT(escpj, "\x1b" "4Italic\x1b" "5 \x1b" "EBold\x1b" "F \x1b-1Underline\x1b-0 x\x1bS0super\x1bS1sub\x1bT\r\n\r\n\x1c&");
    put(escpj, text, sizeof(text) - 1);
    PUT(escpj, "\r\n\x1ck\x01");
    put(escpj, text, sizeof(text) - 1);
    PUT(escpj, "\x1ck\x00\r\n\x1c\x0f");
    put(escpj, text, sizeof(text) - 1);
    PUT(escpj, "\x1c\x12\r\n\x1cJ");
    put(escpj, text, sizeof(text) - 1);
    PUT(escpj, "\x1c" "D\x23\x31\x23\x32\x1cK\r\n\x1cW1");
    put(escpj, text, 22);
    PUT(escpj, "\x1cW0\r\n\x1b(-\x03\x00\x01\x02\x02");
    put(escpj, text, 22);
    PUT(escpj, "\x1b(-\x03\x00\x01\x01\x05");
    put(escpj, text, 22);
    PUT(escpj, "\r\n\x0c");
    close_printer(&lpt_prt_escpj_device, escpj);
#endif
    save_as = NULL;
}

int
main(int argc, char **argv)
{
    if (argc > 1) {
        make_samples(argv[1]);
        return 0;
    }
#ifdef _WIN32
    /* Keep to the font ROM, whatever fonts this computer has. */
    _putenv("WINDIR=");
#endif

#ifdef HAVE_PR201
    test_pr201_text();
    test_pr201_position();
    test_pr201_graphics();
#endif
#ifdef HAVE_ESCPJ
    test_escpj_text();
    test_escpj_position();
    test_escpj_graphics();
#endif
    free(last_page);
    printf("Japanese printers: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
