/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the common part of the Japanese printers: the
 *          parallel interface, the command parser and the page.
 */
#ifndef EMU_PRT_KANJI_H
#define EMU_PRT_KANJI_H

/* NEC's colour codes, also used for mixing: bit 0 is blue, bit 1 red and bit
   2 green, so that inks on top of each other AND their codes. */
#define KPRT_BLACK 0
#define KPRT_WHITE 7

enum {
    KPRT_MINCHO = 0,
    KPRT_GOTHIC,
    KPRT_FACES
};

enum {
    KPRT_CMD_FIXED = 0, /* len parameter bytes */
    KPRT_CMD_COUNT,     /* len decimal digits, giving a number of elements */
    KPRT_CMD_TERM       /* parameters up to the byte term */
};

/* A command's bytes packed into a number, for the exec callback's switch. */
#define KPRT_ESC(c)       (0x1b00 | (c))
#define KPRT_ESC2(c, d)   (0x1b0000 | ((c) << 8) | (d))
#define KPRT_FS(c)        (0x1c00 | (c))
#define KPRT_FS3(c, d, e) (0x1c000000 | ((c) << 16) | ((d) << 8) | (e))

typedef struct kprt_cmd_t {
    char    seq[5];
    uint8_t seq_len;
    uint8_t type;
    uint8_t len;
    uint8_t elem;
    uint8_t term;
} kprt_cmd_t;

#define KPRT_FIXED(s, n)    { s, sizeof(s) - 1, KPRT_CMD_FIXED, n, 0, 0 }
#define KPRT_COUNT(s, n, e) { s, sizeof(s) - 1, KPRT_CMD_COUNT, n, e, 0 }
#define KPRT_TERM(s, t)     { s, sizeof(s) - 1, KPRT_CMD_TERM, 0, 0, t }

typedef struct kprt_callbacks_t {
    const kprt_cmd_t *cmds;
    int               num_cmds;

    /* A complete command. len is the number of parameter bytes in data. */
    void (*exec)(void *priv, uint32_t cmd, const uint8_t *data, int len);
    /* How many more parameter bytes a command needs after the len it has.
       Asked again after each answer, until that is 0. */
    int (*extra)(void *priv, uint32_t cmd, const uint8_t *data, int len);
    /* A character: one byte, or a JIS code in two-byte mode. */
    void (*put_char)(void *priv, uint16_t code);
    /* The paper was moved to the top of a new page. */
    void (*new_page)(void *priv);
    /* The printer's power-on state. */
    void (*reset)(void *priv);
} kprt_callbacks_t;

/* A character cell. Positions and sizes are in inches. */
typedef struct kprt_glyph_t {
    double   x;
    double   y;    /* top, before the line's baseline shift */
    double   size; /* height, and width of a full-width cell */
    double   scale_x;
    double   scale_y;
    uint16_t code;   /* 00h-FFh: half width, JIS X 0201; else JIS X 0208 */
    uint8_t  second; /* 2nd half-width character sharing a rotated cell */
    uint8_t  face;
    uint8_t  color;
    bool     bold;
    bool     italic;
    bool     rotate;   /* for vertical writing */
    bool     hiragana; /* A6h-DDh are hiragana */
} kprt_glyph_t;

typedef struct kprt_item_t kprt_item_t;

/* What characters are printed on. prt_escp.c prints on its own page with it. */
typedef struct kprt_page_t {
    int          width; /* in pixels of 1/360 inch */
    int          height;
    uint8_t     *pixels; /* ink in bits 7-5: magenta, cyan, yellow; strength in 4-0 */
    bool         dirty;
    kprt_item_t *items;
    int          num_items;
    int          max_items;
    FT_Face      face[KPRT_FACES];
    uint8_t     *font_rom;
} kprt_page_t;

typedef struct kprt_t {
    const kprt_callbacks_t *cb;
    void                   *priv;
    bool                    two_byte;   /* characters are JIS codes */
    bool                    deselected; /* ignore everything up to DC1 */
    double                  page_width; /* in inches */
    double                  page_height;

    /* Everything from here on is private to prt_kanji.c. */
    void      *lpt;
    pc_timer_t pulse_timer;
    pc_timer_t timeout_timer;
    uint8_t    data;
    uint8_t    ctrl;
    bool       ack;

    uint8_t           seq[5];
    uint8_t           seq_len;
    const kprt_cmd_t *cmd;
    uint8_t          *params;
    int               params_len;
    int               params_size;
    int               needed;
    bool              counted;

    kprt_page_t page;
    unsigned    page_num;
    char        pagepath[1024];
    PALETTE     palcol;
} kprt_t;

extern bool kprt_init(kprt_t *prt, const kprt_callbacks_t *cb, void *priv);
extern void kprt_close(kprt_t *prt);

/* Find the fonts for a page, as the device's configuration has them. */
extern void kprt_page_init(kprt_page_t *page);
extern void kprt_page_close(kprt_page_t *page);

/* Characters and lines wait until their line of text is complete, as taller
   characters move its baseline down. Dots are printed at once. */
extern void kprt_glyph(kprt_page_t *page, const kprt_glyph_t *glyph);
extern void kprt_line(kprt_page_t *page, double x0, double x1, double y, double thickness, uint8_t color, bool broken);
extern void kprt_dot(kprt_page_t *page, double x, double y, double w, double h, uint8_t color);
extern void kprt_flush(kprt_page_t *page, double shift);
/* Write the page out, if there is anything on it, and start the next. */
extern void kprt_eject(kprt_t *prt);

/* The half-width character that looks like a full-width one, or 0. */
extern uint8_t kprt_half_width(uint16_t jis);

/* Configuration entries common to the printers. */
#define KPRT_PAPER_CONFIG                                                 \
    {                                                                     \
        .name           = "paper_size",                                   \
        .description    = "Paper Size",                                   \
        .type           = CONFIG_SELECTION,                               \
        .default_string = NULL,                                           \
        .default_int    = 0,                                              \
        .file_filter    = NULL,                                           \
        .spinner        = { 0 },                                          \
        .selection      = {                                               \
            { .description = "A4",                         .value = 0 },  \
            { .description = "A4 (sideways)",              .value = 1 },  \
            { .description = "B4",                         .value = 2 },  \
            { .description = "B4 (sideways)",              .value = 3 },  \
            { .description = "Continuous, 10 x 11 inches", .value = 4 },  \
            { .description = "Continuous, 15 x 11 inches", .value = 5 },  \
            { .description = "" }                                         \
        },                                                                \
        .bios           = { { 0 } }                                       \
    }

#define KPRT_FONT_FILTER "Font files (*.ttf *.ttc *.otf)|*.ttf,*.ttc,*.otf"

#define KPRT_FONT_CONFIG(id, text)          \
    {                                       \
        .name           = id,               \
        .description    = text,             \
        .type           = CONFIG_FNAME,     \
        .default_string = NULL,             \
        .default_int    = 0,                \
        .file_filter    = KPRT_FONT_FILTER, \
        .spinner        = { 0 },            \
        .selection      = { { 0 } },        \
        .bios           = { { 0 } }         \
    }

#endif /*EMU_PRT_KANJI_H*/
