/* Exercise the margins, columns and character tables of the ESC/P printer. The
 * printer is the production code, included here; FreeType, the parallel port,
 * timers and files are stubs, and a page is inspected instead of being written
 * as a PNG file.
 *
 * Every character is a small solid block at the left of its column, so that
 * the characters of a line can be counted and located. */
#include "../../src/printer/prt_kanji.c"
#include "../../src/printer/prt_escp.c"

/* Where the first column and the first line start, in inches. */
#define ORIGIN (1.0 / 36.0)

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
#define CHECK_ROW(row, count, x) check_row(__LINE__, row, count, x)

char            usr_path[1024];
uint64_t        TIMER_USEC = 1;
uint64_t        tsc;
uint64_t        ISACONST;
cpu_state_t     cpu_state;
int             cpu_use_dynarec;
static int      language;
static int      page_count;
static int      last_w;
static int      last_h;
static uint8_t *last_page;
static uint16_t last_codepage;
static int      slanted;

void        pclog(UNUSED(const char *fmt), ...) { }
void        fatal(UNUSED(const char *fmt), ...) { abort(); }
void        update_tsc(void) { }
void        timer_add(UNUSED(pc_timer_t *t), UNUSED(void (*cb)(void *)), UNUSED(void *p), UNUSED(int s)) { }
void        timer_enable(UNUSED(pc_timer_t *t)) { }
void        timer_disable(UNUSED(pc_timer_t *t)) { }
void        timer_stop(UNUSED(pc_timer_t *t)) { }
void        timer_on_auto(UNUSED(pc_timer_t *t), UNUSED(double p)) { }
void        lpt_irq(UNUSED(void *p), UNUSED(int r)) { }
int         device_get_config_int(const char *n) { return strcmp(n, "language") ? 0 : language; }
const char *device_get_config_string(UNUSED(const char *n)) { return NULL; }
int         device_get_instance(void) { return 1; }
int         rom_present(UNUSED(const char *fn)) { return 0; }
void        rom_get_full_path(char *d, const char *fn) { strcpy(d, fn); }
void        path_append_filename(char *d, UNUSED(const char *a), const char *b) { strcpy(d, b); }
void        path_slash(UNUSED(char *p)) { }
int         plat_dir_check(UNUSED(char *p)) { return 1; }
int         plat_dir_create(UNUSED(char *p)) { return 0; }
void        plat_tempfile(char *d, UNUSED(char *p), char *s) { strcpy(d, s); }
char       *plat_get_string(UNUSED(int id)) { return ""; }
int         ui_msgbox(UNUSED(int flags), UNUSED(char *message)) { return 0; }

void
select_codepage(uint16_t num, uint16_t *map)
{
    last_codepage = num;
    map['A']      = 'A';
}

uint8_t *
pc9801_video_load_font_rom(void)
{
    uint8_t *rom = malloc(0x100000);

    memset(rom, 0xff, 0x100000);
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
png_write_rgb(UNUSED(char *fn), uint8_t *pix, int16_t w, int16_t h, UNUSED(uint16_t pitch), UNUSED(PALETTE pal))
{
    page_count++;
    last_w = w;
    last_h = h;
    free(last_page);
    last_page = malloc((size_t) w * h);
    memcpy(last_page, pix, (size_t) w * h);
}

/* The made-up font. In proportional mode, a character is 1/20 inch wide. */
static uint8_t         block[8 * 8];
static FT_SizeRec      block_size;
static FT_GlyphSlotRec block_glyph;
static FT_FaceRec      block_face;

FT_Error
FT_Init_FreeType(FT_Library *library)
{
    memset(block, 0xff, sizeof(block));
    block_glyph.bitmap.rows   = 8;
    block_glyph.bitmap.width  = 8;
    block_glyph.bitmap.pitch  = 8;
    block_glyph.bitmap.buffer = block;
    block_glyph.advance.x     = 360 / 20 * 64;
    block_face.glyph          = &block_glyph;
    block_face.size           = &block_size;

    *library = (FT_Library) block;
    return 0;
}

FT_Error
FT_New_Face(UNUSED(FT_Library library), UNUSED(const char *path), UNUSED(FT_Long index), FT_Face *face)
{
    *face   = &block_face;
    slanted = 0;
    return 0;
}

FT_Error
FT_Load_Glyph(UNUSED(FT_Face face), FT_UInt index, UNUSED(FT_Int32 flags))
{
    block_glyph.bitmap.rows = index ? 8 : 0;
    return 0;
}

FT_UInt  FT_Get_Char_Index(UNUSED(FT_Face face), FT_ULong code) { return code == 'A'; }
FT_Error FT_Done_Face(UNUSED(FT_Face face)) { return 0; }
FT_Error FT_Set_Char_Size(UNUSED(FT_Face face), UNUSED(FT_F26Dot6 w), UNUSED(FT_F26Dot6 h), UNUSED(FT_UInt x), UNUSED(FT_UInt y)) { return 0; }
void     FT_Set_Transform(UNUSED(FT_Face face), FT_Matrix *matrix, UNUSED(FT_Vector *delta)) { slanted = !!matrix->xy; }
FT_Error FT_Render_Glyph(UNUSED(FT_GlyphSlot slot), UNUSED(FT_Render_Mode mode)) { return 0; }
FT_Error FT_Select_Charmap(UNUSED(FT_Face face), UNUSED(FT_Encoding encoding)) { return 0; }
void     FT_Outline_Transform(UNUSED(const FT_Outline *outline), UNUSED(const FT_Matrix *matrix)) { }
void     FT_Outline_Translate(UNUSED(const FT_Outline *outline), UNUSED(FT_Pos x), UNUSED(FT_Pos y)) { }

static void
put(void *dev, const char *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        write_data((uint8_t) data[i], dev);
        strobe(1, 0, dev);
    }
}
#define PUT(dev, s) put(dev, s, sizeof(s) - 1)

static void
print(void *dev, int count)
{
    while (count--)
        PUT(dev, "A");
}

/* Check how many characters are on a line of the page last ejected, and where
   the first one starts, in inches. */
static void
check_row(int line, int row, int count, double x)
{
    const int      y     = (int) ((ORIGIN + row / 6.0) * 360.0) + 4;
    const uint8_t *pix   = &last_page[y * last_w];
    int            found = 0;
    int            first = -1;

    for (int i = 0; i < last_w; i++) {
        if ((pix[i] & 0x1f) && (!i || !(pix[i - 1] & 0x1f))) {
            if (!found++)
                first = i;
        }
    }

    checks++;
    if ((found != count) || (count && (fabs(first - x * 360.0) > 1.0))) {
        fprintf(stderr, "%s:%d: line %d has %d characters from %.3f in, not %d from %.3f in\n", __FILE__, line, row,
                found, first / 360.0, count, x);
        failures++;
    }
}

static void *
open_escp(int lang)
{
    language   = lang;
    page_count = 0;
    return lpt_prt_escp_device.init(&lpt_prt_escp_device);
}

/* A full line and its own line end take one line, not two. */
static void
test_right_margin(void)
{
    static const struct {
        const char *pitch;
        uint8_t     columns;
    } lines[] = {
        { "\x1bP",           80  },
        { "\x1bM",           96  },
        { "\x1bg",           120 },
        { "\x1bP\x0f",       132 },
        { "\x1bP\x1b\x0f",   137 },
        { "\x1bM\x0f",       160 },
        { "\x1bP\x1bW1",     40  },
        { "\x1bP\x1b \x0c",  40  }
    };
    void *dev = open_escp(LANG_ESCP2);

    for (size_t i = 0; i < (sizeof(lines) / sizeof(lines[0])); i++) {
        const char margin[] = { 0x1b, 'Q', (char) lines[i].columns };

        PUT(dev, "\x1b@");
        put(dev, lines[i].pitch, strlen(lines[i].pitch));
        put(dev, margin, sizeof(margin));
        print(dev, lines[i].columns);
        PUT(dev, "\r\nA\r\n");
        print(dev, lines[i].columns + 1);
        PUT(dev, "\x0c");
        CHECK_ROW(0, lines[i].columns, ORIGIN);
        CHECK_ROW(1, 1, ORIGIN);
        CHECK_ROW(2, lines[i].columns, ORIGIN);
        CHECK_ROW(3, 1, ORIGIN);
        CHECK_ROW(4, 0, 0.0);
    }

    /* CR alone goes back to the start of the full line. */
    PUT(dev, "\x1b@\x1bQ\x05" "AAAAA\rAAAAA\r\nA\x0c");
    CHECK_ROW(0, 5, ORIGIN);
    CHECK_ROW(1, 1, ORIGIN);

    /* A full line at the bottom of the page does not start a new one. */
    page_count = 0;
    PUT(dev, "\x1b@\x1bQ\x05\x1b" "C\x03\r\n\r\nAAAAA\x0c");
    CHECK(page_count == 1);
    CHECK_ROW(2, 5, ORIGIN);

    lpt_prt_escp_device.close(dev);
}

static void
test_left_margin(void)
{
    void *dev = open_escp(LANG_ESCP2);

    PUT(dev, "\x1bl\x0a" "A\r\nA\x0c");
    CHECK_ROW(0, 1, ORIGIN + 1.0);
    CHECK_ROW(1, 1, ORIGIN + 1.0);

    /* No margin at all; Ghostscript starts its pages like this. */
    PUT(dev, "\x1b@\x1bP\x1bl\x00\r\x1bQ\x57" "A\x0c");
    CHECK_ROW(0, 1, ORIGIN);

    PUT(dev, "\x1b@\x1bM\x1bl\x0c" "A\x0c");
    CHECK_ROW(0, 1, ORIGIN + 1.0);
    PUT(dev, "\x1b@\x1bg\x1bl\x0f" "A\x0c");
    CHECK_ROW(0, 1, ORIGIN + 1.0);
    PUT(dev, "\x1b@\x0f\x1bl\x0a" "A\x0c");
    CHECK_ROW(0, 1, ORIGIN + 10.0 / 17.14);
    PUT(dev, "\x1b@\x1bM\x1b\x0f\x1bl\x0a" "A\x0c");
    CHECK_ROW(0, 1, ORIGIN + 0.5);
    PUT(dev, "\x1b@\x1b" "c\x48\x00\x1bl\x0a" "A\x0c");
    CHECK_ROW(0, 1, ORIGIN + 2.0);

    /* A later change of pitch does not move the margins. */
    PUT(dev, "\x1b@\x1bl\x0a\x1bQ\x14\x0f\r\n");
    print(dev, 18);
    PUT(dev, "\x0c");
    CHECK_ROW(1, 17, ORIGIN + 1.0);
    CHECK_ROW(2, 1, ORIGIN + 1.0);

    /* Proportional characters count as 1/10 inch, whatever their pitch. */
    PUT(dev, "\x1b@\x1bM\x1bp1\x1bl\x0a\x1bQ\x14");
    print(dev, 21);
    PUT(dev, "\x0c");
    CHECK_ROW(0, 20, ORIGIN + 1.0);
    CHECK_ROW(1, 1, ORIGIN + 1.0);

    lpt_prt_escp_device.close(dev);
}

static void
test_tabs(void)
{
    void *dev = open_escp(LANG_ESCP2);

    PUT(dev, "\x1b" "D\x0a\x00\tA\x0c");
    CHECK_ROW(0, 1, ORIGIN + 1.0);
    PUT(dev, "\x1b@\x0f\x1b" "D\x0a\x14\x00\t\tA\x0c");
    CHECK_ROW(0, 1, ORIGIN + 20.0 / 17.14);

    lpt_prt_escp_device.close(dev);
}

/* The Japanese printer's characters are in the middle of their columns, which
   are 1/10 inch wide, while the characters are 1/15 inch wide or less. */
static void
test_japanese(void)
{
    void *dev = open_escp(LANG_ESCP_JAPAN);

    PUT(dev, "\x1bQ\x50");
    print(dev, 80);
    PUT(dev, "\r\nA\r\n");
    print(dev, 81);
    PUT(dev, "\x0c");
    CHECK_ROW(0, 80, ORIGIN + 0.0167);
    CHECK_ROW(1, 1, ORIGIN + 0.0167);
    CHECK_ROW(2, 80, ORIGIN + 0.0167);
    CHECK_ROW(3, 1, ORIGIN + 0.0167);

    PUT(dev, "\x1b@\x1bl\x0a" "A\x0c");
    CHECK_ROW(0, 1, ORIGIN + 1.0167);

    lpt_prt_escp_device.close(dev);
}

static void
test_character_tables(void)
{
    static const struct {
        uint8_t  d1;
        uint8_t  d2;
        uint8_t  d3;
        uint16_t codepage;
    } tables[] = {
        { 1,   1,  0,  437 },
        { 1,   1,  16, 737 },
        { 1,   3,  0,  850 },
        { 1,   14, 0,  866 },
        { 1,   14, 32, 866 }, /* no map of its own */
        { 1,   24, 0,  861 },
        { '1', 14, 0,  866 },
        { 1,   34, 0,  437 }, /* not supported */
        { 2,   14, 0,  437 }, /* not the active table */
        { 4,   14, 0,  437 }  /* does not exist */
    };
    void *dev = open_escp(LANG_ESCP2);

    for (size_t i = 0; i < (sizeof(tables) / sizeof(tables[0])); i++) {
        const char assign[] = { 0x1b, '(', 't', 3, 0, (char) tables[i].d1, (char) tables[i].d2, (char) tables[i].d3 };

        PUT(dev, "\x1b@");
        put(dev, assign, sizeof(assign));
        CHECK(last_codepage == tables[i].codepage);
    }

    PUT(dev, "\x1b@\x1b(t\x03\x00" "3\x0e\x00");
    CHECK(last_codepage == 437);
    PUT(dev, "\x1bt3");
    CHECK(last_codepage == 866);

    /* The italic table is slanted, also when it replaces the active one. */
    PUT(dev, "\x1b@\x1bx1");
    CHECK(!slanted);
    PUT(dev, "\x1b(t\x03\x00\x01\x00\x00");
    CHECK(slanted);
    PUT(dev, "\x1b(t\x03\x00\x01\x01\x00");
    CHECK(!slanted);

    lpt_prt_escp_device.close(dev);
}

int
main(void)
{
    test_right_margin();
    test_left_margin();
    test_tabs();
    test_japanese();
    test_character_tables();
    free(last_page);
    printf("ESC/P printer: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
