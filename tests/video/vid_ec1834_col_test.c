/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests of the EC 1834 COL adapter: every BIOS video mode is set
 *          through the ports as the BIOS does it, and the picture is
 *          compared with one worked out from the memory contents.
 *
 *          The card is included as C, for its private data. Given a
 *          directory, the test also writes a picture of each mode there;
 *          a second argument names a font to use in them.
 */
#include <math.h>
#include <stdbool.h>
#include "../../src/video/vid_ec1834_col.c"

static unsigned failures;
static unsigned checks;

#define CHECK(cond, ...)                                    \
    do {                                                    \
        checks++;                                           \
        if (!(cond)) {                                      \
            fprintf(stderr, "%s:%d: ", __func__, __LINE__); \
            fprintf(stderr, __VA_ARGS__);                   \
            fputc('\n', stderr);                            \
            failures++;                                     \
        }                                                   \
    } while (0)

/* The rest of the emulator */

#define CPU_MHZ 4.9152

static monitor_t     monitor;
static bitmap_t     *bitmap;
static ec1834_col_t *col;
static pc_timer_t   *timers[8];
static int           timer_count;
static uint8_t       font[COL_FONT_SIZE];
static int           blits;
static int           blit_x;
static int           blit_y;
static int           blit_w;
static int           blit_h;
static int           io_ports;
static uint8_t       host_ram[4096];
static unsigned      host_pos;
static int           host_dir; /* 1 memory read, 2 memory write */
static int           host_drq;

monitor_t  *video_monitor_pending = &monitor;
CPU_DEFINE_TEST_STUB();
uint64_t    tsc;
uint64_t    TIMER_USEC;
int         enable_overscan;
int         frames;

void timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start_timer)
{
    (void) start_timer;
    timer->callback       = callback;
    timer->priv           = priv;
    timer->flags          = 0;
    timers[timer_count++] = timer;
}
void timer_enable(pc_timer_t *timer) { timer->flags |= TIMER_ENABLED; }
void timer_disable(pc_timer_t *timer) { timer->flags &= ~TIMER_ENABLED; }

static const char *microcode_path;
int device_get_config_int(const char *name)
{
    CHECK(!strcmp(name, "gdc_microcode"), "unexpected setting %s", name);
    return microcode_path && *microcode_path;
}
void always_log(const char *fmt, ...) { (void) fmt; }
FILE *rom_fopen(const char *path, char *mode)
{
    CHECK(!strcmp(path, UPD7220_ROM_PATH), "unexpected ROM %s", path);
    return microcode_path ? fopen(microcode_path, mode) : NULL;
}
int rom_present(const char *fn) { (void) fn; return 1; }
int rom_init(rom_t *rom, const char *fn, uint32_t address, int size, int mask, int file_offset, uint32_t flags)
{
    (void) fn; (void) address; (void) mask; (void) file_offset; (void) flags;
    rom->rom = malloc(size);
    memcpy(rom->rom, font, size);
    return 0;
}
void mem_mapping_add(mem_mapping_t *map, uint32_t base, uint32_t size,
                     uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *), uint32_t (*rl)(uint32_t, void *),
                     void (*wb)(uint32_t, uint8_t, void *), void (*ww)(uint32_t, uint16_t, void *), void (*wl)(uint32_t, uint32_t, void *),
                     uint8_t *exec, uint32_t flags, void *priv)
{
    (void) rb; (void) rw; (void) rl; (void) wb; (void) ww; (void) wl; (void) exec; (void) flags; (void) priv;
    map->base = base;
    map->size = size;
}
void mem_mapping_set_handler(mem_mapping_t *map,
                             uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *), uint32_t (*rl)(uint32_t, void *),
                             void (*wb)(uint32_t, uint8_t, void *), void (*ww)(uint32_t, uint16_t, void *), void (*wl)(uint32_t, uint32_t, void *))
{
    (void) map; (void) rb; (void) rw; (void) rl; (void) wb; (void) ww; (void) wl;
}
void mem_mapping_set_p(mem_mapping_t *map, void *priv) { (void) map; (void) priv; }
void mem_mapping_set_exec(mem_mapping_t *map, uint8_t *exec) { (void) map; (void) exec; }
void mem_mapping_set_addr(mem_mapping_t *map, uint32_t base, uint32_t size) { map->base = base; map->size = size; }
void io_sethandler(uint16_t base, uint16_t size,
                   uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *), uint32_t (*inl)(uint16_t, void *),
                   void (*outb)(uint16_t, uint8_t, void *), void (*outw)(uint16_t, uint16_t, void *), void (*outl)(uint16_t, uint32_t, void *), void *priv)
{
    (void) inb; (void) inw; (void) inl; (void) outb; (void) outw; (void) outl; (void) priv;
    for (int i = 0; i < size; i++)
        io_ports |= 1 << (base + i - 0x3d0);
}
void set_screen_size_monitor(int x, int y, monitor_t *mon) { (void) x; (void) y; (void) mon; }
uint8_t video_force_resize_get_monitor(monitor_t *mon) { (void) mon; return 0; }
void video_force_resize_set_monitor(uint8_t res, monitor_t *mon) { (void) res; (void) mon; }
void video_inform_card(video_timing_t *timing, const video_timings_t *desc, int type, monitor_t *mon) { (void) timing; (void) desc; mon->mon_vid_type = type; }
void video_wait_for_buffer_monitor(monitor_t *mon) { (void) mon; }
void video_blit_memtoscreen_monitor(int x, int y, int w, int h, monitor_t *mon)
{
    (void) mon;
    blits++;
    blit_x = x;
    blit_y = y;
    blit_w = w;
    blit_h = h;
}
void dma_set_drq(int channel, int set)
{
    if (channel == 1)
        host_drq = set;
}
int dma_channel_readable(int channel) { return (channel == 1) && (host_dir == 1); }
int dma_channel_writable(int channel) { return (channel == 1) && (host_dir == 2); }
int dma_channel_read(int channel)
{
    return dma_channel_readable(channel) ? host_ram[host_pos++ % sizeof(host_ram)] : DMA_NODATA;
}
int dma_channel_write(int channel, uint16_t val)
{
    if (!dma_channel_writable(channel))
        return DMA_NODATA;
    host_ram[host_pos++ % sizeof(host_ram)] = val & 0xff;
    return 0;
}

static void
run_clocks(uint64_t clocks)
{
    const uint64_t end = tsc + clocks;

    for (;;) {
        pc_timer_t *next = NULL;

        for (int i = 0; i < timer_count; i++) {
            if (timer_is_enabled(timers[i]) && (!next || TIMER_LESS_THAN(timers[i], next)))
                next = timers[i];
        }
        if (!next || (next->ts_integer > end))
            break;
        if (next->ts_integer > tsc)
            tsc = next->ts_integer;
        timer_disable(next);
        next->callback(next->priv);
    }
    tsc = end;
}

static uint64_t
clocks_for(double us)
{
    return (uint64_t) (us * CPU_MHZ);
}

static void
port_out(uint16_t port, uint8_t val)
{
    run_clocks(8);
    col_out(port, val, col);
}

static uint8_t
port_in(uint16_t port)
{
    run_clocks(8);
    return col_in(port, col);
}

static void
poke(uint32_t offset, uint8_t val)
{
    col_vram_writeb(0xb8000 + offset, val, col);
}

/* The GDC as the BIOS drives it */

static void
gdc_byte(uint16_t port, uint8_t val)
{
    int polls = 0;

    while (port_in(0x3d0) & UPD7220_SR_FULL) {
        if (++polls > 100000) {
            CHECK(0, "FIFO stays full");
            return;
        }
    }
    port_out(port, val);
}

static void
gdc_cmd(int cmd, int count, ...)
{
    va_list ap;

    gdc_byte(0x3d2, cmd);
    va_start(ap, count);
    for (int i = 0; i < count; i++)
        gdc_byte(0x3d0, va_arg(ap, int));
    va_end(ap);
}

static void
gdc_wait(uint8_t bit)
{
    int polls = 0;

    while (!(port_in(0x3d0) & bit)) {
        if (++polls > 100000) {
            CHECK(0, "status bit %02X stays clear", bit);
            return;
        }
    }
}

typedef struct bios_mode_t {
    uint8_t mode;
    uint8_t reg[3]; /* 3D8h, 3D9h, 3DEh */
    uint8_t lines;  /* CCHAR */
    uint8_t zoom;
    uint8_t area; /* last byte of the display area */
    uint8_t pitch;
    uint8_t sync[8];
} bios_mode_t;

#define SYNC_400 { 0x34, 0x26, 0x82, 0x0c, 0x04, 0x19, 0x90, 0xb5 }
#define SYNC_480 { 0x16, 0x26, 0x82, 0x0c, 0x04, 0x01, 0xe0, 0x55 }

static const bios_mode_t bios_modes[] = {
    { 0, { 0x2c, 0x30, 0x00 }, 0x8f, 0x00, 0x19, 0x28, SYNC_400 },
    { 1, { 0x28, 0x30, 0x00 }, 0x8f, 0x00, 0x19, 0x28, SYNC_400 },
    { 2, { 0x2d, 0x30, 0x00 }, 0x8f, 0x00, 0x99, 0x50, SYNC_400 },
    { 3, { 0x29, 0x30, 0x00 }, 0x8f, 0x00, 0x99, 0x50, SYNC_400 },
    { 4, { 0x2a, 0x30, 0x00 }, 0x01, 0x10, 0x99, 0x28, SYNC_400 },
    { 5, { 0x2e, 0x30, 0x00 }, 0x01, 0x10, 0x99, 0x28, SYNC_400 },
    { 6, { 0x1e, 0x3f, 0x00 }, 0x01, 0x10, 0x99, 0x28, SYNC_400 },
    { 8, { 0x89, 0x30, 0x20 }, 0x00, 0x00, 0x9e, 0x50, SYNC_480 },
    { 9, { 0x1e, 0x3f, 0x10 }, 0x03, 0x00, 0x19, 0x28, SYNC_400 }
};

static void
set_mode(int mode, uint8_t sync_cmd)
{
    const bios_mode_t *m = bios_modes;

    while (m->mode != mode)
        m++;

    gdc_byte(0x3d2, sync_cmd);
    for (int i = 0; i < 8; i++)
        gdc_byte(0x3d0, m->sync[i]);
    gdc_cmd(0x6f, 0);
    gdc_cmd(0x47, 1, m->pitch);
    gdc_cmd(0x70, 8, 0, 0, 0, m->area, 0, 0, 0, 0);
    gdc_cmd(0x46, 1, m->zoom);
    gdc_cmd(0x4b, 3, m->lines, 0x4c, 0x72);
    gdc_cmd(0x6b, 0);
    gdc_cmd(0x49, 3, 0, 0, 0);
    gdc_cmd(0x4a, 2, 0xff, 0xff);
    gdc_cmd(0x4c, 1, 0x02);
    gdc_wait(UPD7220_SR_EMPTY);
    port_out(0x3de, m->reg[2]);
    port_out(0x3d9, m->reg[1]);
    port_out(0x3d8, m->reg[0]);
}

/* Up to the end of the next whole picture. */
static void
run_frame(void)
{
    const int start = blits;

    while (blits < (start + 2))
        run_clocks(200);
}

static uint32_t
pixel(int x, int y)
{
    return bitmap->line[y + blit_y][x + blit_x] & 0xffffff;
}

static void
load_palette(void)
{
    static const uint8_t guns[16][3] = {
        { 0, 0, 0 }, { 0, 0, 10 }, { 0, 10, 0 }, { 0, 10, 10 }, { 10, 0, 0 }, { 10, 0, 10 }, { 10, 5, 0 }, { 10, 10, 10 },
        { 5, 5, 5 }, { 5, 5, 15 }, { 5, 15, 5 }, { 5, 15, 15 }, { 15, 5, 5 }, { 15, 5, 15 }, { 15, 15, 5 }, { 15, 15, 15 }
    };

    port_out(0x3d8, 0x01);
    for (int i = 0; i < 16; i++) {
        port_out(0x3de, i | 0xa0);
        port_out(0x3db, 0x80 | (15 - guns[i][0]));
        port_out(0x3dd, 0x80 | (15 - guns[i][1]));
        port_out(0x3df, 0x80 | (15 - guns[i][2]));
    }
    port_out(0x3de, 0x00);
    /* Without bit 7 of the control register the guns do not change. */
    port_out(0x3db, 0x00);
}

static uint32_t
rgb(int index)
{
    static const uint32_t table[16] = {
        0x000000, 0x0000aa, 0x00aa00, 0x00aaaa, 0xaa0000, 0xaa00aa, 0xaa5500, 0xaaaaaa,
        0x555555, 0x5555ff, 0x55ff55, 0x55ffff, 0xff5555, 0xff55ff, 0xffff55, 0xffffff
    };

    return table[index];
}

/* The BIOS's loader: each code is put in the video RAM once, and the GDC
   reads it back for every line, with the pattern waiting in 3DCh. */
static void
load_font(void)
{
    gdc_cmd(0x0e, 1, 0x24);
    for (int code = 0; code < 256; code++) {
        poke(code * 2, code);
        poke(code * 2 + 1, 7);
    }
    /* A read may run on into the next word. */
    poke(512, 255);
    for (int code = 0; code < 256; code++) {
        for (int row = 0; row < 16; row++) {
            port_out(0x3dc, col_font_readb(0xa0000 + code * 16 + row, col));
            port_out(0x3de, row | 0x40);
            gdc_cmd(0x49, 2, code, 0);
            gdc_cmd(0x4c, 3, 2, 1, 0);
            gdc_cmd(0xb0, 0);
            gdc_wait(UPD7220_SR_DRDY);
        }
    }
    port_out(0x3de, 0x00);
}

static void
save_picture(const char *dir, int mode)
{
    char  path[1024];
    FILE *f;

    if (!dir)
        return;
    snprintf(path, sizeof(path), "%s/mode%d.ppm", dir, mode);
    f = fopen(path, "wb");
    if (!f)
        return;
    fprintf(f, "P6\n%d %d\n255\n", blit_w, blit_h);
    for (int y = 0; y < blit_h; y++) {
        for (int x = 0; x < blit_w; x++) {
            const uint32_t c = pixel(x, y);

            fputc(c >> 16, f);
            fputc((c >> 8) & 0xff, f);
            fputc(c & 0xff, f);
        }
    }
    fclose(f);
}

static uint8_t
rng(void)
{
    static uint32_t state = 1;

    state = state * 1103515245 + 12345;
    return state >> 16;
}

/* Expected pictures. mem is what the CPU wrote to B8000h. */

static uint8_t mem[0x8000];

static void
fill_window(void)
{
    for (int i = 0; i < 0x8000; i++)
        poke(i, mem[i] = rng());
}

/* The colour number of a dot. */
static int
expect_alpha(int columns, int start, int x, int y, int blink, int off, int cursor)
{
    const int     cell = start + columns * (y / 16) + x / (640 / columns);
    const int     at   = (cell * 2) & 0x3fff;
    const int     px   = (x % (640 / columns)) * columns / 80;
    const uint8_t attr = mem[at + 1];
    int           dot  = !!((font[mem[at] * 16 + (y & 15)] << px) & 0x80);
    int           bg   = attr >> 4;

    if (blink) {
        bg = (attr >> 4) & 7;
        if ((attr & 0x80) && off)
            dot = 0;
    }
    /* CCHAR 8F 4C 72: lines 12 to 14. */
    if ((cell == cursor) && ((y & 15) >= 12) && ((y & 15) <= 14))
        dot = !dot;
    return dot ? (attr & 15) : bg;
}

static int
expect_graph(int mode, uint8_t sel, int x, int y)
{
    int at;
    int dot;

    if (mode == 9) {
        at = (y & 3) * 0x2000 + (y / 4) * 80 + x / 8;
        return (mem[at] & (0x80 >> (x & 7))) ? (sel & 15) : 0;
    }
    y /= 2;
    at = (y & 1) * 0x2000 + (y / 2) * 80;
    if (mode == 6)
        return (mem[at + x / 8] & (0x80 >> (x & 7))) ? (sel & 15) : 0;

    x /= 2;
    dot = (mem[at + x / 4] >> (6 - (x & 3) * 2)) & 3;
    if (!dot)
        return sel & 15;
    /* 2, 4, 6 or 3, 5, 7, and 8 more for the alternative set. */
    return dot * 2 + ((sel & 0x20) ? 1 : 0) + ((sel & 0x10) ? 8 : 0);
}

static int
attr_off(void)
{
    return (col->frame % 144) >= 72;
}

static void
test_init(void)
{
    uint64_t start;
    double   period[2];

    CHECK(io_ports == 0xff0f, "ports %04X", io_ports);
    CHECK(monitor.mon_vid_type == VIDEO_FLAG_TYPE_CGA, "monitor type");
    CHECK((col->font.mapping.base == 0xa0000) && (col->font.mapping.size == 0x8000), "font window");
    CHECK((col->vram_mapping.base == 0xb8000) && (col->vram_mapping.size == 0x8000), "video RAM window");
    CHECK(col_font_readb(0xa7123, col) == font[0x123], "the font repeats every 4 KB");
    CHECK(port_in(0x3d8) == 0xff, "write-only port");

    port_out(0x3d8, 0x00);
    set_mode(3, 0x00);
    CHECK(!(port_in(0x3da) & 0xf6), "status %02X", port_in(0x3da));
    load_palette();
    /* Bits 0 to 3 of 3DEh are the line then, but select planes as well: the
       words read go to planes 2 and 3 with line 7, and back with line 15. */
    memset(col->vram[2], 0xa5, 256);
    memset(col->vram[3], 0x5a, 256);
    load_font();
    CHECK(!memcmp(col->chargen, font, sizeof(font)), "character generator contents");
    for (int code = 0; code < 256; code++) {
        for (int p = 0; p < 4; p++) {
            const uint8_t expect = (p & 1) ? 7 : code;

            CHECK(col->vram[p][code] == expect, "plane %d, code %02X after loading: %02X", p, code, col->vram[p][code]);
        }
    }

    /* The BIOS's power-on test: with the display off, both blanking bits must
       come and go within 65536 polls. */
    for (int m = 0; m < 2; m++) {
        set_mode(m ? 8 : 3, 0x0f);
        port_out(0x3d8, 0x00);
        for (int bit = 0; bit < 4; bit += 3) {
            int seen = 0;
            int bad  = 0;

            for (int i = 0; i < 65536 && seen != 3; i++) {
                const uint8_t stat = port_in(0x3da);

                bad |= stat & 0xf6;
                if ((stat >> bit) & 1)
                    seen |= 1;
                else if (seen)
                    seen |= 2;
            }
            CHECK(!bad, "status bits %02X", bad);
            CHECK(seen == 3, "status bit %d does not toggle", bit);
        }

        start = 0;
        for (int i = 0; i < 11; i++) {
            while (port_in(0x3da) & 8)
                ;
            while (!(port_in(0x3da) & 8))
                ;
            if (i == 0)
                start = tsc;
        }
        period[m] = (tsc - start) / CPU_MHZ / 10;
    }
    /* 474 and 506 lines of 832 dots at 24.6 MHz. */
    CHECK(fabs(period[0] - 16031) < 10, "frame of %.0f us", period[0]);
    CHECK(fabs(period[1] - 17114) < 10, "frame of %.0f us", period[1]);
}

static void
compare_alpha(int columns, int start, int blink, int cursor, const char *what)
{
    int bad = 0;

    for (int y = 0; y < 400; y++) {
        for (int x = 0; x < 640; x++)
            bad += pixel(x, y) != rgb(expect_alpha(columns, start, x, y, blink, attr_off(), cursor));
    }
    CHECK(!bad, "%d columns, %s: %d wrong dots", columns, what, bad);
}

static void
test_alpha(const char *dir)
{
    for (int mode = 0; mode < 4; mode++) {
        const int     columns = (mode < 2) ? 40 : 80;
        const int     page    = columns * 32;
        const uint8_t reg     = 0x28 | ((mode & 1) ? 0 : 0x04) | (mode >> 1);

        set_mode(mode, 0x0f);
        gdc_cmd(0x4b, 1, 0x0f); /* no cursor */
        fill_window();
        while ((col->frame % 144) > 60)
            run_frame();
        run_frame();
        CHECK((blit_w == 640) && (blit_h == 400), "size %dx%d", blit_w, blit_h);
        compare_alpha(columns, 0, 1, -1, "text");

        while (!attr_off())
            run_frame();
        run_frame();
        compare_alpha(columns, 0, 1, -1, "text, blinked off");

        port_out(0x3d8, reg & ~MODE_BLINK);
        run_frame();
        compare_alpha(columns, 0, 0, -1, "16 backgrounds");

        gdc_cmd(0x70, 2, page & 0xff, page >> 8);
        run_frame();
        compare_alpha(columns, page, 0, -1, "second page");

        /* A steady cursor at an odd address. */
        port_out(0x3d8, reg);
        gdc_cmd(0x4b, 3, 0x8f, 0x4c | 0x20, 0x72);
        gdc_cmd(0x49, 2, (page + 5) & 0xff, (page + 5) >> 8);
        run_frame();
        compare_alpha(columns, page, 1, page + 5, "cursor");

        port_out(0x3d8, reg & ~MODE_VIDEO);
        run_frame();
        CHECK((pixel(5, 5) == 0) && (pixel(320, 200) == 0) && (pixel(639, 399) == 0), "display off");

        /* Something to look at. */
        set_mode(mode, 0x0f);
        for (int i = 0; i < 0x4000; i += 2) {
            const int ch = i / 2;

            poke(i, (ch < 256) ? ch : (ch < 512) ? 'A' : ' ');
            poke(i + 1, (ch < 256) ? 7 : (ch < 512) ? ch : 0x17);
        }
        gdc_cmd(0x4b, 3, 0x8f, 0x4c | 0x20, 0x72);
        gdc_cmd(0x49, 2, (columns * 14) & 0xff, (columns * 14) >> 8);
        run_frame();
        save_picture(dir, mode);
    }
}

/* The cursor is on and off for 2 * BR frames each: 18 with CCHAR 8F 4C 72. */
static void
test_cursor_blink(void)
{
    int on      = 0;
    int changes = 0;
    int last    = -1;
    int bad     = 0;

    set_mode(3, 0x0f);
    for (int i = 0; i < 0x4000; i += 2) {
        poke(i, 0);
        poke(i + 1, 0x07);
    }
    memset(col->chargen, 0, 16);
    run_frame();
    for (int i = 0; i < 72; i++) {
        const int start = blits;
        int       now;

        while (blits == start)
            run_clocks(200);
        now = pixel(3, 13) == rgb(7);
        bad += (pixel(3, 11) != 0) || (pixel(11, 13) != 0);
        on += now;
        changes += (last >= 0) && (now != last);
        last = now;
    }
    CHECK(!bad, "cursor outside its lines or cell");
    CHECK(on == 36, "cursor on for %d of 72 frames", on);
    CHECK((changes == 3) || (changes == 4), "%d changes", changes);
    memcpy(col->chargen, font, sizeof(font));
}

static void
test_graph(const char *dir)
{
    static const int     modes[] = { 4, 5, 6, 9 };
    static const uint8_t sels[]  = { 0x00, 0x10, 0x21, 0x3f, 0x0c };

    for (int i = 0; i < 4; i++) {
        const int mode  = modes[i];
        const int lines = (mode == 9) ? 400 : 200;
        const int banks = (mode == 9) ? 4 : 2;

        set_mode(mode, 0x0f);
        fill_window();
        for (int s = 0; s < 5; s++) {
            int bad = 0;

            port_out(0x3d9, sels[s]);
            run_frame();
            for (int y = 0; y < 400; y++) {
                for (int x = 0; x < 640; x++)
                    bad += pixel(x, y) != rgb(expect_graph(mode, sels[s], x, y));
            }
            CHECK(!bad, "mode %d, colour register %02X: %d wrong dots", mode, sels[s], bad);
        }

        /* A frame with a diagonal, over bars. */
        set_mode(mode, 0x0f);
        for (int y = 0; y < lines; y++) {
            for (int x = 0; x < 80; x++) {
                uint8_t v = (mode < 6) ? 0x55 * ((x / 10) & 3) : ((x / 10) & 1) ? 0x0f : 0x00;

                if ((y == 0) || (y == (lines - 1)) || (x == (y * 80 / lines)))
                    v = 0xff;
                if (x == 0)
                    v |= 0x80;
                if (x == 79)
                    v |= 0x01;
                poke((y % banks) * 0x2000 + (y / banks) * 80 + x, v);
            }
        }
        run_frame();
        save_picture(dir, mode);
    }

    /* The GDC reaches the CGA's banks through address bits 13 and 14. */
    set_mode(6, 0x0f);
    port_out(0x3de, 0x03);
    gdc_cmd(0x49, 3, 0x05, 0x20, 0);
    gdc_cmd(0x4a, 2, 0xff, 0xff);
    gdc_cmd(0x4c, 3, 2, 0, 0);
    gdc_cmd(0x20, 2, 0x12, 0x34);
    gdc_wait(UPD7220_SR_EMPTY);
    run_clocks(clocks_for(50000));
    CHECK((col_vram_readb(0xba00a, col) == 0x12) && (col_vram_readb(0xba00b, col) == 0x34), "GDC write to the odd bank");
}

/* 640x480 */

static uint8_t planes[4][0x10000];

/* WDAT writes whole bytes in character mode only; in graphics mode bit 0 of a
   byte stands for all of it. */
static void
gdc_char_mode(int on)
{
    gdc_cmd(0x0f, 1, on ? 0x24 : 0x06);
    gdc_cmd(0x47, 1, 80);
}

static void
gdc_fill_planes(void)
{
    gdc_char_mode(1);
    for (int group = 0; group < 2; group++) {
        port_out(0x3de, 0x20 | (group ? 0x0b : 0x03));
        gdc_cmd(0x49, 3, 0, 0, 0);
        gdc_cmd(0x4a, 2, 0xff, 0xff);
        gdc_cmd(0x4c, 3, 2, 0, 0);
        gdc_cmd(0x20, 0);
        for (int i = 0; i < 0x10000; i++) {
            gdc_byte(0x3d0, planes[group * 2][i]);
            gdc_byte(0x3d0, planes[group * 2 + 1][i]);
        }
        gdc_wait(UPD7220_SR_EMPTY);
        run_clocks(1000);
    }
    gdc_char_mode(0);
    port_out(0x3de, 0x20);
}

static void
compare_planes(uint32_t start, int split, uint32_t start2, int zoom, const char *what)
{
    int bad = 0;

    for (int y = 0; y < 480; y++) {
        const int      row  = y / zoom;
        const uint32_t line = (row < split) ? (start + row * 80) : (start2 + (row - split) * 80);

        for (int x = 0; x < 640; x++) {
            /* A fetch of 16 dots is held for as many cycles as the zoom. */
            const uint32_t at  = (line + (x / 16 / zoom) * 2 + ((x / 8) & 1)) & 0xffff;
            int            dot = 0;

            for (int p = 0; p < 4; p++)
                dot |= ((planes[p][at] >> (x & 7)) & 1) << p;
            bad += pixel(x, y) != rgb(dot);
        }
    }
    CHECK(!bad, "%s: %d wrong dots", what, bad);
}

static void
test_planes(const char *dir)
{
    set_mode(8, 0x0f);

    for (int i = 0; i < 0x10000; i++) {
        const int x = i % 80;
        const int y = i / 80;
        const int c = (x / 5 + y / 30) & 15;

        for (int p = 0; p < 4; p++)
            planes[p][i] = (((c >> p) & 1) ? 0xff : 0x00) ^ ((x == 0) ? 0x01 : 0x00);
    }
    gdc_fill_planes();
    run_frame();
    CHECK((blit_w == 640) && (blit_h == 480), "size %dx%d", blit_w, blit_h);
    compare_planes(0, 480, 0, 1, "bars");
    save_picture(dir, 8);

    for (int p = 0; p < 4; p++) {
        for (int i = 0; i < 0x10000; i++)
            planes[p][i] = rng();
    }
    gdc_fill_planes();
    for (int p = 0; p < 4; p++)
        CHECK(!memcmp(planes[p], col->vram[p], 0x10000), "plane %d", p);
    run_frame();
    compare_planes(0, 480, 0, 1, "640x480");

    /* Drivers go to mixed mode for a fast fill while the picture is shown. Its
       areas count as characters, but the address keeps all its bits. */
    gdc_cmd(0x0f, 1, 0x04);
    gdc_cmd(0x47, 1, 80);
    run_frame();
    compare_planes(0, 480, 0, 1, "640x480 in mixed mode");
    gdc_char_mode(0);
    run_frame();
    compare_planes(0, 480, 0, 1, "640x480 after mixed mode");

    /* A new start address waits for the next frame. */
    while (col->line != 200)
        run_clocks(50);
    gdc_cmd(0x70, 4, 0x34, 0x32, 0x00, 0x9e);
    while (col->line < 503)
        run_clocks(50);
    compare_planes(0, 480, 0, 1, "start address set in the picture");
    run_frame();
    compare_planes(0x3234, 480, 0, 1, "start address");

    gdc_cmd(0x70, 2, 0x35, 0x32);
    run_frame();
    compare_planes(0x3234, 480, 0, 1, "odd start address");

    gdc_cmd(0x70, 2, 0x00, 0xc0);
    run_frame();
    compare_planes(0xc000, 480, 0, 1, "wrap at 64K");

    /* 100 lines, then the rest. */
    gdc_cmd(0x70, 8, 0x00, 0x20, 0x40, 0x86, 0x00, 0x80, 0xc0, 0x97);
    run_frame();
    compare_planes(0x2000, 100, 0x8000, 1, "two areas");

    gdc_cmd(0x70, 4, 0x00, 0x00, 0x00, 0x9e);
    gdc_cmd(0x46, 1, 0x10);
    run_frame();
    compare_planes(0, 480, 0, 2, "zoom");
    gdc_cmd(0x46, 1, 0x00);

    port_out(0x3d8, 0x89 | MODE_GRAPH);
    run_frame();
    CHECK((pixel(8, 8) == 0) && (pixel(301, 77) == 0), "graphics bit in 640x480");
}

/* The table in section 7.19.4.7 of the DCP manual: which planes a value of the
   control register writes. An EC 1834 agrees, except for 4 and 12. */
static void
test_plane_select(void)
{
    static const uint8_t written[16] = { 0, 1, 2, 3, 0, 0, 0, 15, 0, 4, 8, 12, 0, 0, 0, 15 };

    set_mode(8, 0x0f);
    gdc_char_mode(1);
    for (int sel = 0; sel < 16; sel++) {
        const int group = (sel & 8) ? 2 : 0;
        uint8_t   data[2];

        for (int p = 0; p < 4; p++)
            col->vram[p][0x9abc] = 0x10 + p;
        port_out(0x3de, 0x20 | sel);
        gdc_cmd(0x49, 3, 0xbc, 0x9a, 0);
        gdc_cmd(0x4a, 2, 0xff, 0xff);
        gdc_cmd(0x4c, 3, 2, 1, 0);
        gdc_cmd(0xa0, 0);
        for (int i = 0; i < 2; i++) {
            gdc_wait(UPD7220_SR_DRDY);
            data[i] = port_in(0x3d2);
        }
        CHECK((data[0] == (0x10 + group)) && (data[1] == (0x11 + group)), "read with %d: %02X %02X", sel, data[0], data[1]);

        /* The board writes the word back into the selected planes. */
        for (int p = 0; p < 4; p++) {
            const uint8_t expect = 0x10 + ((written[sel] & (1 << p)) ? (group + (p & 1)) : p);

            CHECK(col->vram[p][0x9abc] == expect, "read with %d, plane %d after it: %02X", sel, p, col->vram[p][0x9abc]);
            col->vram[p][0x9abc] = 0x10 + p;
        }

        gdc_cmd(0x49, 3, 0xbc, 0x9a, 0);
        gdc_cmd(0x4a, 2, 0xff, 0xff);
        gdc_cmd(0x4c, 3, 2, 0, 0);
        gdc_cmd(0x20, 2, 0x5a, 0x5b);
        gdc_wait(UPD7220_SR_EMPTY);
        run_clocks(1000);
        for (int p = 0; p < 4; p++) {
            const uint8_t expect = (written[sel] & (1 << p)) ? (0x5a + (p & 1)) : (0x10 + p);

            CHECK(col->vram[p][0x9abc] == expect, "write with %d, plane %d: %02X", sel, p, col->vram[p][0x9abc]);
        }
    }
}

static void
test_dma(void)
{
    unsigned bytes;
    int      bad = 0;

    for (unsigned i = 0; i < sizeof(host_ram); i++)
        host_ram[i] = rng();
    memset(col->vram, 0, sizeof(col->vram));
    set_mode(8, 0x0f);
    port_out(0x3de, 0x21);

    /* DMAW of low bytes, 13 rows of 64, with each gate closed. */
    gdc_cmd(0x49, 3, 0x00, 0x10, 0);
    gdc_cmd(0x4a, 2, 0xff, 0xff);
    gdc_cmd(0x4c, 5, 2, 12, 0, 63, 0);
    host_pos = 0;
    host_dir = 1;
    port_out(0x3d8, 0x09);
    gdc_cmd(0x34, 0);
    run_clocks(clocks_for(40000));
    CHECK(!host_drq && !host_pos, "DRQ without bit 7 of the mode register");
    port_out(0x3de, 0x01);
    port_out(0x3d8, 0x89);
    run_clocks(clocks_for(40000));
    CHECK(!host_drq && !host_pos, "DRQ without bit 5 of the control register");

    /* The channel is not set up yet. */
    host_dir = 0;
    port_out(0x3de, 0x21);
    run_clocks(clocks_for(40000));
    CHECK(!host_pos && (port_in(0x3d0) & UPD7220_SR_DMA), "transfer without the channel");

    /* The 21 lines of a back porch at 13 to 15 bytes, then the rest. */
    while (col->line != 100)
        run_clocks(50);
    while (col->line != 0)
        run_clocks(50);
    host_dir = 1;
    while (col->line != 100)
        run_clocks(50);
    bytes = host_pos;
    CHECK((bytes >= 13 * 21) && (bytes <= 15 * 21), "%u bytes in 21 lines", bytes);
    run_clocks(clocks_for(60000));
    CHECK(host_pos == 13 * 64, "%u bytes moved", host_pos);
    CHECK(!host_drq && !(port_in(0x3d0) & UPD7220_SR_DMA), "DMA after the last byte");
    /* With DIR 2, each row is a pitch further. */
    for (int i = 0; i < 13 * 64; i++)
        bad += col->vram[0][(0x1000 + (i / 64) * 80 + (i % 64)) & 0xffff] != host_ram[i];
    CHECK(!bad, "%d wrong bytes in the video RAM", bad);

    /* DMAR brings them back. */
    memcpy(mem, host_ram, 13 * 64);
    memset(host_ram, 0, sizeof(host_ram));
    host_pos = 0;
    host_dir = 2;
    gdc_cmd(0x49, 3, 0x00, 0x10, 0);
    gdc_cmd(0x4c, 5, 2, 12, 0, 63, 0);
    gdc_cmd(0xb4, 0);
    run_clocks(clocks_for(100000));
    CHECK(host_pos == 13 * 64, "%u bytes read back", host_pos);
    CHECK(!memcmp(mem, host_ram, 13 * 64), "data read back");
    host_dir = 0;
}

/* RESET clears the mode register and leaves the rest alone. */
static void
test_reset(void)
{
    set_mode(9, 0x0f);
    col_reset(col);
    CHECK((col->mode == 0) && (col->ctrl == 0x10) && (col->gdc.al == 400), "registers after RESET");
    CHECK(!memcmp(col->chargen, font, sizeof(font)), "character generator after RESET");

    enable_overscan = 1;
    run_frame();
    CHECK((blit_w == 656) && (blit_h == 416) && (monitor.mon_xsize == 656), "size with overscan %dx%d", blit_w, blit_h);
    enable_overscan = 0;
}

int
main(int argc, char **argv)
{
    const char *dir = (argc > 1) ? argv[1] : NULL;

    for (int i = 0; i < COL_FONT_SIZE; i++)
        font[i] = rng();
    if (argc > 2) {
        FILE *f = fopen(argv[2], "rb");

        if (!f || (fread(font, 1, sizeof(font), f) != sizeof(font)))
            return 2;
        fclose(f);
    }

    TIMER_USEC = (uint64_t) (CPU_MHZ * 4294967296.0);
    bitmap     = calloc(1, sizeof(bitmap_t) + 2048 * sizeof(uint32_t *));
    bitmap->w = bitmap->h = 2048;
    for (int y = 0; y < 2048; y++)
        bitmap->line[y] = calloc(2048, sizeof(uint32_t));
    monitor.target_buffer = bitmap;

    CHECK(ec1834_col_device.config && !strcmp(ec1834_col_device.config[0].name, "gdc_microcode") &&
          ec1834_col_device.config[0].default_int == 0, "GDC setting");
    microcode_path = getenv("UPD7220_TEST_ROM");
    col            = ec1834_col_init(NULL);
    CHECK(!!col->gdc.control[0x40] == (microcode_path && *microcode_path), "GDC processor selection");
    test_init();
    test_alpha(dir);
    test_cursor_blink();
    test_graph(dir);
    test_planes(dir);
    test_plane_select();
    test_dma();
    test_reset();
    ec1834_col_close(col);

    printf("EC 1834 COL: %u checks, %u failures\n", checks, failures);
    return !!failures;
}
