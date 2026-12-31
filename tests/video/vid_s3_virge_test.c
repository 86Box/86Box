/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests of the S3 ViRGE's S3d engine, through its registers.
 *
 *          vid_s3_virge_vectors.h has register writes and the pixels a
 *          real ViRGE/VX drew for them. They are asserted on every chip:
 *          the ViRGE and ViRGE/VX books describe the same engine, and the
 *          ViRGE/DX and later start "100% compatible with ViRGE" (S3
 *          ViRGE/DX & GX booklet p. 3-7). The own mode of the ViRGE/DX
 *          and later is tested against that booklet. No such card was
 *          measured.
 *
 *          The tests of the VGA side (locks, bank, display start, windows
 *          and 3C3h) follow the books alone, no card was measured.
 *
 *          The engine is included as C, for its private functions. The
 *          FIFO thread and one render lane run on the test's own thread.
 *
 * Authors: Andreas Zdziarstek, <https://github.com/gmcn42>
 *
 *          Copyright 2026 Andreas Zdziarstek.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/video/vid_s3_virge.c"
#include "vid_s3_virge_vectors.h"

#define VRAM_SIZE (4 << 20)

double      cpuclock = 233333333.0;
uint64_t    tsc;
double      pci_timing = 0.0;
uint32_t   *video_15to32, *video_16to32;
int         xga_active;
static uint8_t i2c_scl = 1, i2c_sda = 1, i2c_slave_sda = 1;
CPU_DEFINE_TEST_STUB();

static virge_t      virge;
static s3d_render_t render;
static uint8_t      vram[VRAM_SIZE + 16];
static uint8_t      changed[VRAM_SIZE >> 12];
static monitor_t    monitor;
static int          own_mode; /* MMB508 bits 31-29 for a script: 4 to 7 are the ViRGE/DX's own mode */
static int          uv_8bits; /* Use only 8 fraction bits of a script's U and V */
static int          failures;
static int          verbose;

static const struct {
    int         chip;
    const char *name;
} chips[] = {
    { S3_VIRGE,    "ViRGE"     },
    { S3_VIRGEVX,  "ViRGE/VX"  },
    { S3_VIRGEDX,  "ViRGE/DX"  },
    { S3_VIRGEGX2, "ViRGE/GX2" },
    { S3_TRIO3D2X, "Trio3D/2X" }
};

#define NUM_CHIPS   (sizeof(chips) / sizeof(chips[0]))
#define NUM_VECTORS (sizeof(vectors) / sizeof(vectors[0]))

// clang-format off
/* Outside the tested paths. */
#include <86box/vid_saa7110.h>
#include <86box/vid_philips_tuner.h>
void fatal(const char *fmt, ...) { abort(); }
void sound_in_add_source(void (*mix)(int16_t *buffer, int frames, int rate, void *priv), void *priv) { (void) mix; (void) priv; }
void sound_in_remove_source(void (*mix)(int16_t *buffer, int frames, int rate, void *priv), void *priv) { (void) mix; (void) priv; }
int64_t sound_in_line_lead_us(void) { return 0; }
size_t video_input_consumer_audio_read(video_input_consumer_t *consumer, video_input_audio_reader_t *reader,
                                       int16_t *out, size_t frames, uint32_t out_rate, int64_t lead_us)
{ (void) consumer; (void) reader; (void) out; (void) frames; (void) out_rate; (void) lead_us; return 0; }
void saa7110_init(saa7110_t *dev) { (void) dev; }
void saa7110_reset(saa7110_t *dev) { (void) dev; }
void saa7110_i2c_attach(void *bus, uint8_t addr7, saa7110_t *dev) { (void) bus; (void) addr7; (void) dev; }
void saa7110_i2c_detach(void *bus, uint8_t addr7, saa7110_t *dev) { (void) bus; (void) addr7; (void) dev; }
bool saa7110_rf_selected(const saa7110_t *dev) { (void) dev; return false; }
bool saa7110_field(saa7110_t *dev, bool signal, bool is_50hz, int *width) { (void) dev; (void) signal; (void) is_50hz; (void) width; return false; }
bool saa7110_snow_field(saa7110_t *dev, bool is_50hz, int *width) { (void) dev; (void) is_50hz; (void) width; return false; }
void saa7110_render_line(const saa7110_t *dev, const video_input_field_t *input, int line, unsigned width, bool yfirst, uint8_t *buf)
{ (void) dev; (void) input; (void) line; (void) width; (void) yfirst; (void) buf; }
philips_tuner_t *philips_tuner_init(void *bus, uint8_t addr, philips_tuner_model_t model, video_input_consumer_t *source, bool fm_radio)
{ (void) bus; (void) addr; (void) model; (void) source; (void) fm_radio; return NULL; }
void philips_tuner_close(philips_tuner_t *tuner) { (void) tuner; }
void philips_tuner_reset(philips_tuner_t *tuner) { (void) tuner; }
bool philips_tuner_select(const philips_tuner_t *tuner, bool rf) { (void) tuner; (void) rf; return true; }
uint8_t i2c_gpio_get_scl(void *dev_handle) { return i2c_scl; }
uint8_t i2c_gpio_get_sda(void *dev_handle) { return i2c_sda && i2c_slave_sda; }
void i2c_gpio_set(void *dev_handle, uint8_t scl, uint8_t sda) { i2c_scl = scl; i2c_sda = sda; }
int rom_present(const char *fn) { abort(); }
uint8_t svga_in(uint16_t addr, void *priv) { return 0x01; } /* 3C3h of a card without the enable */
uint8_t svga_read_linear(uint32_t addr, void *priv) { abort(); }
uint16_t svga_readw_linear(uint32_t addr, void *priv) { abort(); }
uint32_t svga_readl_linear(uint32_t addr, void *priv) { abort(); }
void svga_write_linear(uint32_t addr, uint8_t val, void *priv) { abort(); }
void svga_writew_linear(uint32_t addr, uint16_t val, void *priv) { abort(); }
void svga_writel_linear(uint32_t addr, uint32_t val, void *priv) { abort(); }
void dma_bm_read(uint32_t PhysAddress, uint8_t *DataRead, uint32_t TotalSize, int TransferSize) { abort(); }
video_input_consumer_t *video_input_consumer_attach(video_input_notify_cb_t on_change, void *priv) { abort(); }
void video_input_consumer_detach(video_input_consumer_t *consumer) { abort(); }
bool video_input_is_50hz(void) { abort(); }
double video_input_field_period(bool is_50hz) { abort(); }
void video_input_field_reset(video_input_field_t *field) { abort(); }
bool video_input_field_next(video_input_field_t *field) { abort(); }
bool video_input_field_yuyv_line(const video_input_field_t *field, unsigned line, uint8_t *out, unsigned width) { abort(); }
void timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start_timer) { abort(); }
void timer_disable(pc_timer_t *timer) { abort(); }
void timer_on_auto(pc_timer_t *timer, double period) { abort(); }
/* Mappings only need their state. */
void mem_mapping_disable(mem_mapping_t *map) { map->enable = 0; }
void mem_mapping_set_addr(mem_mapping_t *map, uint32_t base, uint32_t size) { map->base = base; map->size = size; map->enable = 1; }
void mem_mapping_set_handler(mem_mapping_t *map, uint8_t (*read_b)(uint32_t addr, void *priv),
                             uint16_t (*read_w)(uint32_t addr, void *priv), uint32_t (*read_l)(uint32_t addr, void *priv),
                             void (*write_b)(uint32_t addr, uint8_t val, void *priv),
                             void (*write_w)(uint32_t addr, uint16_t val, void *priv),
                             void (*write_l)(uint32_t addr, uint32_t val, void *priv)) { abort(); }
void mem_mapping_set_write_l_run(mem_mapping_t *map, uint32_t (*write_l_run)(uint32_t addr, const uint32_t *src, uint32_t n, void *priv)) { abort(); }
void svga_recalctimings(svga_t *svga) { }
void svga_set_ramdac_type(svga_t *svga, int type) { }
int svga_vert_int_active(const svga_t *svga) { abort(); }
void svga_vert_int_crtc_write(svga_t *svga) { }
void svga_render_blank(svga_t *svga) { abort(); }
void svga_render_2bpp_lowres(svga_t *svga) { abort(); }
void svga_render_2bpp_highres(svga_t *svga) { abort(); }
void svga_render_2bpp_s3_lowres(svga_t *svga) { abort(); }
void svga_render_2bpp_s3_highres(svga_t *svga) { abort(); }
void svga_render_8bpp_highres(svga_t *svga) { abort(); }
void svga_render_15bpp_highres(svga_t *svga) { abort(); }
void svga_render_16bpp_highres(svga_t *svga) { abort(); }
void svga_render_24bpp_highres(svga_t *svga) { abort(); }
void svga_render_32bpp_highres(svga_t *svga) { abort(); }

/* The engine reports with events and an interrupt. Nothing waits for them here. */
void pci_irq(uint8_t slot, uint8_t pci_int, int level, int set, uint8_t *irq_state) { }
void thread_set_event(event_t *arg) { }
void thread_reset_event(event_t *arg) { }
int thread_wait_event(event_t *arg, int timeout);
// clang-format on

static uint8_t events[3]; /* Only their addresses are used. */

/* Waiting for one of the threads runs it, until it would sleep. */
int
thread_wait_event(event_t *arg, UNUSED(int timeout))
{
    int blocked = 0;

    if (arg == virge.wake_fifo_thread)
        virge.fifo_thread_run = 0; /* Its loop ends after this round. */
    else if (arg == virge.fifo_not_full_event) {
        virge.fifo_thread_run = 1;
        fifo_thread(&virge);
    } else if (arg == virge.not_full_event)
        s3d_lane_run(&virge, 0, &blocked);
    else
        abort();

    return 0;
}

/* The number of handlers on each port, as io.c keeps them: a removal takes one. */
static int io_handlers[0x10000];

void
io_sethandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t port, void *priv),
              uint16_t (*inw)(uint16_t port, void *priv), uint32_t (*inl)(uint16_t port, void *priv),
              void (*outb)(uint16_t port, uint8_t val, void *priv), void (*outw)(uint16_t port, uint16_t val, void *priv),
              void (*outl)(uint16_t port, uint32_t val, void *priv), void *priv)
{
    for (int i = 0; i < size; i++)
        io_handlers[base + i]++;
}

void
io_removehandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t port, void *priv),
                 uint16_t (*inw)(uint16_t port, void *priv), uint32_t (*inl)(uint16_t port, void *priv),
                 void (*outb)(uint16_t port, uint8_t val, void *priv), void (*outw)(uint16_t port, uint16_t val, void *priv),
                 void (*outl)(uint16_t port, uint32_t val, void *priv), void *priv)
{
    for (int i = 0; i < size; i++)
        if (io_handlers[base + i])
            io_handlers[base + i]--;
}

static int dac_writes;  /* Writes that reach the DAC (3C6h-3C9h) */
static int attr_writes; /* Writes that reach the attribute controller */

/* What the VGA side needs of the real one: GR06 maps the VGA window by itself. */
void
svga_out(uint16_t addr, uint8_t val, void *priv)
{
    svga_t *svga = priv;

    dac_writes += (addr >= 0x3c6) && (addr <= 0x3c9);
    attr_writes += (addr == 0x3c0) || (addr == 0x3c1);

    /* 3C2h is the miscout, as in the real svga_out(); the DCLK / 2 test writes it. */
    if (addr == 0x3c2)
        svga->miscout = val;
    else if (addr == 0x3ce)
        svga->gdcaddr = val;
    else if (addr == 0x3cf) {
        if (((svga->gdcaddr & 15) == 6) && ((svga->gdcreg[6] ^ val) & 0x0c)) {
            static const uint32_t window[4][2] = {
                { 0xa0000, 0x20000 },
                { 0xa0000, 0x10000 },
                { 0xb0000, 0x08000 },
                { 0xb8000, 0x08000 }
            };

            mem_mapping_set_addr(&svga->mapping, window[(val >> 2) & 3][0], window[(val >> 2) & 3][1]);
        }
        svga->gdcreg[svga->gdcaddr & 15] = val;
    }
}

static void
reset_engine(int chip)
{
    memset(&virge, 0, sizeof(virge));
    memset(&render, 0, sizeof(render));
    memset(vram, 0, sizeof(vram));
    virge.chip              = chip;
    virge.vram_mask         = VRAM_SIZE - 1;
    virge.memory_size       = 4;
    virge.bilinear_enabled  = 1;
    virge.dithering_enabled = 1;
    virge.render_threads    = 1;
    virge.render_thread_run = 1;
    virge.s3d_render        = &render;
    virge.svga.vram         = vram;
    virge.svga.changedvram  = changed;
    virge.svga.monitor      = &monitor;
    own_mode                = 0;
    uv_8bits                = 0;

    virge.wake_fifo_thread    = &events[0];
    virge.fifo_not_full_event = &events[1];
    virge.not_full_event      = &events[2];
}

/* A doubleword write to the new MMIO window, and what the FIFO and render threads do with it. */
static void
write_reg(uint32_t addr, uint32_t val)
{
    int blocked = 0;

    switch (addr) {
        case 0xb508: /* TBU */
            val |= (uint32_t) own_mode << 29;
            break;
        case 0xb51c: /* U and V */
        case 0xb520:
        case 0xb528:
        case 0xb52c:
        case 0xb534:
        case 0xb538:
            if (uv_8bits)
                val &= ~0xfu;
            if (own_mode) /* 12 to 8 fraction bits */
                val = (uint32_t) ((int32_t) val >> 4);
            break;
        default:
            break;
    }

    s3_virge_queue(&virge, addr, val, FIFO_WRITE_DWORD);
    while (virge.fifo_read_idx != virge.fifo_write_idx) {
        const fifo_entry_t *fifo = &virge.fifo[virge.fifo_read_idx & FIFO_MASK];
        const uint32_t      a    = fifo->addr_type & FIFO_ADDR;

        if ((a & 0xfffc) < 0x8000) {
            uint32_t dat = fifo->val;

            if (virge.s3d.cmd_set & CMD_SET_MS)
                dat = (dat >> 24) | ((dat >> 8) & 0xff00) | ((dat << 8) & 0xff0000) | (dat << 24);
            s3_virge_bitblt(&virge, 32, dat);
        } else
            s3_virge_mmio_write_fifo_l(&virge, a & 0xfffc, fifo->val);
        virge.fifo_read_idx++;
        s3d_lane_run(&virge, 0, &blocked);
    }
}

/* The picture a script draws into and dumps */
static struct {
    uint32_t pitch;
    uint32_t bypp;
    uint32_t base;
    uint32_t x0;
    uint32_t y0;
    uint32_t x1;
    uint32_t y1;
} pic;

static uint32_t
pixel_addr(uint32_t x, uint32_t y, uint32_t byte)
{
    return (pic.base + (y * pic.pitch) + (x * pic.bypp) + byte) & (VRAM_SIZE - 1);
}

static uint32_t
get_pixel(uint32_t x, uint32_t y)
{
    uint32_t val = 0;

    for (uint32_t i = 0; i < pic.bypp; i++)
        val |= (uint32_t) vram[pixel_addr(x, y, i)] << (8 * i);

    return val;
}

static void
put_pixel(uint32_t x, uint32_t y, uint32_t val)
{
    for (uint32_t i = 0; i < pic.bypp; i++)
        vram[pixel_addr(x, y, i)] = (val >> (8 * i)) & 0xff;
}

static void
put_dword(uint32_t addr, uint32_t val)
{
    for (uint32_t i = 0; i < 4; i++)
        vram[(addr + i) & (VRAM_SIZE - 1)] = (val >> (8 * i)) & 0xff;
}

/* The test pattern behind some of the measurements */
static uint32_t
hash(uint32_t x, uint32_t y, uint32_t seed)
{
    uint32_t h = (seed * 0x9e3779b1u) + (x * 0x85ebu) + (y * 0xc2b2ae35u);

    h ^= h >> 13;
    h *= 0x27d4eb2du;
    h ^= h >> 15;

    return h;
}

/* The expected rows against the picture. Prints the first difference. */
static int
compare(const char *exp)
{
    while (*exp) {
        char          *p;
        const uint32_t first = strtoul(exp, &p, 10);
        const uint32_t last  = (*p == '-') ? strtoul(p + 1, &p, 10) : first;
        uint32_t       x     = pic.x0;

        p++; /* ':' */
        while (*p != '\n') {
            const uint32_t val   = strtoul(p, &p, 16);
            uint32_t       count = 1;

            if (*p == '*')
                count = strtoul(p + 1, &p, 10);
            for (; count; count--, x++) {
                for (uint32_t y = first; y <= last; y++) {
                    if (get_pixel(x, y) != val) {
                        printf("    x %u y %u: %X, expected %X\n", x, y, get_pixel(x, y), val);
                        return 0;
                    }
                }
            }
        }
        exp = p + 1;
    }

    return 1;
}

/*
 * geom PITCH BYTES_PER_PIXEL BASE    picture in VRAM
 * region X0 Y0 X1 Y1                 part of it that is filled and compared
 * fill VALUE, pat SEED               one colour, hash pattern
 * mem ADDR VALUE...                  VRAM doublewords
 * memfill ADDR COUNT VALUE
 * nl REG VALUE, nlr REG VALUE...     register write, writes to consecutive registers
 * img VALUE...                       image data
 */
static void
run_script(const char *script)
{
    uint32_t img = 0;

    while (*script) {
        char        line[1024];
        const char *end = strchr(script, '\n');
        size_t      len = (size_t) (end - script);
        uint32_t    arg[64];
        int         n = 0;
        char       *p;

        if (len >= sizeof(line))
            abort();
        memcpy(line, script, len);
        line[len] = 0;
        script    = end + 1;

        p = strchr(line, ' ');
        if (p)
            *p++ = 0;
        while (p && *p) {
            if (n == 64)
                abort();
            arg[n++] = strtoul(p, &p, 0);
        }

        if (!strcmp(line, "geom")) {
            pic.pitch = arg[0];
            pic.bypp  = arg[1];
            pic.base  = arg[2];
        } else if (!strcmp(line, "region")) {
            pic.x0 = arg[0];
            pic.y0 = arg[1];
            pic.x1 = arg[2];
            pic.y1 = arg[3];
        } else if (!strcmp(line, "fill") || !strcmp(line, "pat")) {
            for (uint32_t y = pic.y0; y <= pic.y1; y++)
                for (uint32_t x = pic.x0; x <= pic.x1; x++)
                    put_pixel(x, y, (line[0] == 'p') ? hash(x, y, arg[0]) : arg[0]);
        } else if (!strcmp(line, "mem")) {
            for (int i = 1; i < n; i++)
                put_dword(arg[0] + (4 * (i - 1)), arg[i]);
        } else if (!strcmp(line, "memfill")) {
            for (uint32_t i = 0; i < arg[1]; i++)
                put_dword(arg[0] + (4 * i), arg[2]);
        } else if (!strcmp(line, "nl") || !strcmp(line, "nlr")) {
            for (int i = 1; i < n; i++)
                write_reg(arg[0] + (4 * (i - 1)), arg[i]);
        } else if (!strcmp(line, "img")) {
            for (int i = 0; i < n; i++, img = (img + 4) & 0x7ffc)
                write_reg(img, arg[i]);
        } else if (strcmp(line, "dump"))
            abort();
    }
}

static void
report(const char *topic, const char *name, const char *chip, int ok)
{
    if (!ok)
        failures++;
    if (!ok || verbose)
        printf("%s %s %s: %s\n", ok ? "ok  " : "FAIL", topic, name, chip);
}

static void
test_vectors(void)
{
    for (size_t i = 0; i < NUM_VECTORS; i++) {
        for (size_t c = 0; c < NUM_CHIPS; c++) {
            reset_engine(chips[c].chip);
            run_script(vectors[i].script);
            report(vectors[i].topic, vectors[i].name, chips[c].name, compare(vectors[i].expected));
        }
    }
}

/* ViRGE/DX & GX booklet p. 4-4: in the own mode U and V have 8 fraction bits, not 12. The same triangle has
   the same pixels in both modes. */
static void
test_own_mode_uv(void)
{
    static uint8_t compatible[VRAM_SIZE];
    int            found = 0;

    for (size_t i = 0; i < NUM_VECTORS; i++) {
        if (strcmp(vectors[i].name, "n1_w1_dx"))
            continue;
        found = 1;
        for (size_t c = 0; c < NUM_CHIPS; c++) {
            if (chips[c].chip < S3_VIRGEDX)
                continue;
            reset_engine(chips[c].chip);
            uv_8bits = 1;
            run_script(vectors[i].script);
            memcpy(compatible, vram, VRAM_SIZE);

            reset_engine(chips[c].chip);
            uv_8bits = 1;
            own_mode = 4;
            run_script(vectors[i].script);
            report("own_mode", "uv_format", chips[c].name, !memcmp(compatible, vram, VRAM_SIZE));
        }
    }
    if (!found)
        report("own_mode", "uv_format", "no vector", 0);
}

/*
 * ViRGE/DX & GX booklet p. 3-7, MMB508 bits 31-29: 100b takes the mip level from D, 101b, 110b and 111b are
 * L0 - log2 D, L0 - 2 log2 D and L0 - 1.5 log2 D. L0 (MMB504 bits 31-22) has 5 fraction bits there and D has 19,
 * as S3's Windows 95 driver for the ViRGE/GX2 writes them.
 * The texture is 8 x 8 with 4 levels of one colour each, D is constant over the triangle.
 */
static void
test_own_mode_log_d(void)
{
    static const uint16_t colour[4] = { 0x7c00, 0x03e0, 0x001f, 0x7fff };
    static const struct {
        int      mode;
        uint32_t l0; /* In levels * 32 */
        uint32_t d;
        int      level; /* Below the largest one */
    } cases[] = {
        { 4, 31 * 32, 2 << 27,   2 },
        { 5, 0,       1 << 19,   0 },
        { 5, 64,      1 << 19,   2 },
        { 5, 64,      2 << 19,   1 },
        { 5, 64,      1 << 18,   3 },
        { 6, 160,     2 << 19,   3 },
        { 6, 160,     4 << 19,   1 },
        { 7, 14 * 32, 256 << 19, 2 },
        { 7, 12 * 32, 256 << 19, 0 },
        { 7, 0,       1 << 17,   3 },
        { 7, 0,       8 << 19,   0 },
    };

    for (size_t i = 0; i < (sizeof(cases) / sizeof(cases[0])); i++) {
        for (size_t c = 0; c < NUM_CHIPS; c++) {
            uint32_t addr = 0x200000;
            char     name[32];
            uint32_t val;

            if (chips[c].chip < S3_VIRGEDX)
                continue;
            reset_engine(chips[c].chip);
            /* The largest level comes first. */
            for (int level = 0; level < 4; level++)
                for (int t = 0; t < (64 >> (2 * level)); t++, addr += 2) {
                    vram[addr]     = colour[level] & 0xff;
                    vram[addr + 1] = colour[level] >> 8;
                }
            pic.pitch = 512;
            pic.bypp  = 2;
            pic.base  = 0x100000;

            write_reg(0xb4d4, 0x180000);          /* Z base */
            write_reg(0xb4d8, 0x100000);          /* Destination base */
            write_reg(0xb4e4, 512 << 16);         /* Strides */
            write_reg(0xb4ec, 0x200000);          /* Texture base */
            write_reg(0xb504, cases[i].l0 << 22); /* L0, base V */
            write_reg(0xb508, (uint32_t) cases[i].mode << 29);
            for (uint32_t reg = 0xb50c; reg <= 0xb578; reg += 4)
                write_reg(reg, 0);
            write_reg(0xb514, 1 << 19);                /* W */
            write_reg(0xb530, cases[i].d);             /* D */
            write_reg(0xb56c, 8 << 20);                /* X end 01 */
            write_reg(0xb578, 7);                      /* Y start */
            write_reg(0xb57c, (1u << 31) | (8 << 16)); /* 8 lines, left to right */
            /* 3D, unlit texture with perspective, wrapping, no Z, M1TPP, ARGB1555, 8 x 8, 16 bpp */
            write_reg(0xb500, (1u << 31) | (6 << 27) | (1 << 26) | (3 << 24) | (2 << 5) | (3 << 8) | (1 << 2));

            val = get_pixel(4, 4) & 0x7fff;
            snprintf(name, sizeof(name), "log_d mode %d case %d", cases[i].mode, (int) i);
            if (val != colour[cases[i].level])
                printf("    %04X, expected %04X\n", val, colour[cases[i].level]);
            report("own_mode", name, chips[c].name, val == colour[cases[i].level]);
        }
    }
}

/* Polygons with an edge at the left end of the screen or beyond it, not measured on a real chip. S3's Windows 98
   driver draws the first one. The edges are taken as signed, as for lines. */
static void
test_polygon_left_end(void)
{
    static const struct {
        const char *name;
        uint32_t    right;
        uint32_t    left;
    } cases[] = {
        { "x 6 to 0",  0x00080000, 0x00680000 },
        { "x 0 to 6",  0x00680000, 0x00080000 },
        { "x 6 to -2", 0xffe80000, 0x00680000 },
        { "x -2 to 6", 0x00680000, 0xffe80000 }
    };

    for (size_t c = 0; c < NUM_CHIPS; c++) {
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            reset_engine(chips[c].chip);
            run_script("geom 256 1 0x100000\n"
                       "region 0 8 23 10\n"
                       "fill 0x11\n"
                       "nlr 0xacd4 0x100000 0x100000 0x16 0x11 0x1000100\n"
                       "nlr 0xace8 0xffffffff 0xffffffff 0x5a 0xc3\n"
                       "nl 0xad78 9\n"
                       "nl 0xad00 0x2fe00123\n");
            write_reg(0xad6c, cases[i].right);
            write_reg(0xad74, cases[i].left);
            write_reg(0xad7c, 0x30000001);
            report("polygon_2d", cases[i].name, chips[c].name, compare("8: 11*24\n9: C3*6 11*18\n10: 11*24\n"));
        }
    }
}

/* MM8200, MM8204, MM8208 and MM820C keep what is written (DB019 and DB025 section 21). The ViRGE/GX2 book doesn't
   have them. */
static void
test_mem_port(void)
{
    static const uint32_t defaults[4] = { 0x00010400, 0x00000000, 0x00000808, 0x08080810 };
    static const uint32_t values[4]   = { 0x0000c000, 0x00000504, 0x00011020, 0x12345678 };

    for (size_t c = 0; c < NUM_CHIPS; c++) {
        const int has = chips[c].chip < S3_VIRGEGX2;
        int       ok  = 1;

        reset_engine(chips[c].chip);
        s3_virge_mem_port_reset(&virge);
        for (uint32_t i = 0; i < 4; i++) {
            const uint32_t def = ((i == 1) && (chips[c].chip == S3_VIRGEDX)) ? 0x60000000 : defaults[i];

            ok &= s3_virge_mmio_read_l(0x8200 + (4 * i), &virge) == (has ? def : 0xffffffff);
        }
        report("mem_port", "power-on", chips[c].name, ok);

        ok = 1;
        for (uint32_t i = 0; i < 4; i++)
            s3_virge_mmio_write_l(0x8200 + (4 * i), values[i], &virge);
        for (uint32_t i = 0; i < 4; i++) {
            const uint32_t addr = 0x8200 + (4 * i);
            const uint32_t val  = has ? values[i] : 0xffffffff;

            ok &= s3_virge_mmio_read_l(addr, &virge) == val;
            ok &= s3_virge_mmio_read_w(addr + 2, &virge) == (val >> 16);
            ok &= s3_virge_mmio_read(addr + 1, &virge) == ((val >> 8) & 0xff);
        }
        report("mem_port", "read back", chips[c].name, ok);

        s3_virge_mmio_write_w(0x820c, 0xaabb, &virge);
        s3_virge_mmio_write(0x820f, 0xcc, &virge);
        ok = s3_virge_mmio_read_l(0x820c, &virge) == (has ? 0xcc34aabb : 0xffffffff);
        report("mem_port", "byte and word", chips[c].name, ok);

        s3_virge_mmio_write_l(0x8204, 0xe0000000, &virge);
        ok = s3_virge_mmio_read_l(0x8204, &virge) == (has ? ((chips[c].chip == S3_VIRGEDX) ? 0x60000000 : 0xe0000000) : 0xffffffff);
        report("mem_port", "MM8204 bit 31", chips[c].name, ok);
    }
}

static int
lpb_test_line(void *src, int line, uint8_t *buf)
{
    (void) line;
    memcpy(buf, src, 16);
    return 1;
}

static void
test_lpb_new_hdecim(void)
{
    /* Y0 U01 Y1 V01 Y2 U23 Y3 V23 Y4 U45 Y5 V45 Y6 U67 Y7 V67 */
    static const uint8_t src[16] = {
        0x10, 0x20, 0x11, 0x30, 0x12, 0x40, 0x13, 0x50,
        0x14, 0x60, 0x15, 0x70, 0x16, 0x80, 0x17, 0x90
    };
    static const struct {
        uint32_t hmask;
        uint32_t hoff;
        uint8_t  expected[16];
        int      len;
        const char *name;
    } cases[] = {
        { 0x55555555u, 0, { 0x11, 0x20, 0x13, 0x30, 0x15, 0x60, 0x17, 0x70 }, 8,  "drop even Y" },
        { 0xaaaaaaaau, 0, { 0x10, 0x20, 0x12, 0x30, 0x14, 0x60, 0x16, 0x70 }, 8,  "drop odd Y"  },
        { 0x00000000u, 0, { 0x10, 0x20, 0x11, 0x30, 0x12, 0x40, 0x13, 0x50,
                            0x14, 0x60, 0x15, 0x70, 0x16, 0x80, 0x17, 0x90 }, 16, "identity"    },
        { 0x55555555u, 2, { 0x12, 0x40, 0x14, 0x50, 0x16, 0x80 },             6,  "hoff=2 drop even" },
        { 0xaaaaaaaau, 2, { 0x11, 0x20, 0x13, 0x30, 0x15, 0x60, 0x17, 0x70 }, 8,  "hoff=2 drop odd"  },
    };
    virge_lpb_t lpb;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        memset(&virge, 0, sizeof(virge));
        memset(&lpb, 0, sizeof(lpb));
        memset(vram, 0xee, 64);
        memset(changed, 0, sizeof(changed));
        monitor.mon_changeframecount = 1;
        virge.svga.vram        = vram;
        virge.svga.vram_mask   = VRAM_SIZE - 1;
        virge.svga.changedvram = changed;
        virge.svga.monitor     = &monitor;
        virge.lpb              = &lpb;
        lpb.r.mode             = LPB_ENABLE | (LPB_MODE_V8 << 1) | LPB_NO_SWAP | LPB_NEW_HDECIM;
        lpb.r.window           = 14; /* 16 bytes wide, 1 line tall */
        lpb.r.offsets          = cases[i].hoff;
        lpb.r.hmask            = cases[i].hmask;

        s3_virge_lpb_take_frame(&virge, 1, 1, 16, lpb_test_line, (void *) src);
        report("lpb", cases[i].name, "ViRGE/DX", memcmp(vram, cases[i].expected, (size_t) cases[i].len) == 0);
    }
}

/* MM8504 bit 13, as a program polls it */
static int
engine_idle(void)
{
    return !!(s3_virge_mmio_read_l(0x8504, &virge) & (1 << 13));
}

/* An 8 bpp BitBLT of 8x4 pixels at (0, 0) that takes its source from the CPU: 2 doublewords a line. */
static void
host_blit_start(void)
{
    write_reg(0xa4d8, 0);               /* DEST_BASE */
    write_reg(0xa4e4, (64 << 16) | 64); /* Strides */
    write_reg(0xa500, CMD_SET_COMMAND_BITBLT | CMD_SET_AE | CMD_SET_DE | CMD_SET_IDS | CMD_SET_ITA_DWORD | CMD_SET_XP | CMD_SET_YP | (0xcc << 17));
    write_reg(0xa504, (7 << 16) | 4); /* Width - 1, height */
    write_reg(0xa50c, 0);             /* Starts it */
}

/* MM8504 bit 13 stays 0 until a BitBLT has all of its image data. */
static void
test_host_data_busy(void)
{
    for (size_t c = 0; c < NUM_CHIPS; c++) {
        int ok;

        reset_engine(chips[c].chip);
        ok = engine_idle();
        host_blit_start();
        for (int i = 0; i < 8; i++) {
            ok &= !engine_idle();
            /* The byte and the word show the same, with 16 slots free. */
            ok &= (s3_virge_mmio_read(0x8505, &virge) & 0x3f) == 0x10;
            ok &= (s3_virge_mmio_read_w(0x8504, &virge) & 0x3f00) == 0x1000;
            write_reg(0x0000, 0x11111111u * (i + 1));
        }
        ok &= engine_idle() && (vram[0] == 0x11) && (vram[(3 * 64) + 7] == 0x88);

        /* Another command ends the wait. */
        host_blit_start();
        write_reg(0xa500, CMD_SET_COMMAND_RECTFILL | CMD_SET_AE | CMD_SET_DE | CMD_SET_XP | CMD_SET_YP | (0xf0 << 17));
        write_reg(0xa50c, 0);
        ok &= engine_idle();
        report("busy", "host data", chips[c].name, ok);
    }
}

static void
reset_mm8504_l(void)
{
    s3_virge_mmio_write_l(0x8504, 0x807f, &virge);
}

static void
reset_mm8504_w(void)
{
    s3_virge_mmio_write_w(0x8504, 0x807f, &virge);
}

static void
reset_mm8504_b(void)
{
    s3_virge_mmio_write(0x8505, 0x80, &virge);
}

static void
reset_cr66(void)
{
    virge.svga.miscout    = 0x01;
    virge.svga.crtc[0x39] = 0xa5;
    s3_virge_out(0x3d4, 0x66, &virge);
    s3_virge_out(0x3d5, 0x03, &virge);
    s3_virge_out(0x3d5, 0x01, &virge);
}

/* MM8504 bits 15-14 = 10b and CR66 bit 1 stop the command and drop the queue (DB019-B pp. 18-25 and 22-4). The
   next command draws. */
static void
test_engine_reset(void)
{
    static const struct {
        const char *name;
        void (*reset)(void);
    } ways[] = {
        { "MM8504 dword", reset_mm8504_l },
        { "MM8504 word",  reset_mm8504_w },
        { "MM8504 byte",  reset_mm8504_b },
        { "CR66",         reset_cr66     }
    };

    for (size_t w = 0; w < (sizeof(ways) / sizeof(ways[0])); w++) {
        for (size_t c = 0; c < NUM_CHIPS; c++) {
            int ok;

            if (chips[c].chip == S3_TRIO3D2X)
                continue;

            /* In the middle of the image data */
            reset_engine(chips[c].chip);
            host_blit_start();
            write_reg(0x0000, 0x11111111);
            ways[w].reset();
            ok = engine_idle();
            write_reg(0x0000, 0x22222222);
            ok &= (vram[0] == 0x11) && (vram[4] == 0x00) && (vram[64] == 0x00);

            /* With a rectangle fill still in the queue */
            s3_virge_queue(&virge, 0xa4f4, 0x33, FIFO_WRITE_DWORD);
            s3_virge_queue(&virge, 0xa500, CMD_SET_COMMAND_RECTFILL | CMD_SET_AE | CMD_SET_DE | CMD_SET_XP | CMD_SET_YP | (0xf0 << 17), FIFO_WRITE_DWORD);
            s3_virge_queue(&virge, 0xa50c, 100 << 16, FIFO_WRITE_DWORD);
            ok &= !engine_idle();
            ways[w].reset();
            ok &= engine_idle() && (vram[100] == 0x00);

            /* Enabled again */
            s3_virge_mmio_write_l(0x8504, 0x407f, &virge);
            host_blit_start();
            for (int i = 0; i < 8; i++)
                write_reg(0x0000, 0x44444444);
            ok &= engine_idle() && (vram[0] == 0x44) && (vram[(3 * 64) + 7] == 0x44);
            report("reset", ways[w].name, chips[c].name, ok);
        }
    }
}

static void
seq_w(uint8_t reg, uint8_t val)
{
    virge.svga.seqaddr = reg;
    s3_virge_out(0x3c5, val, &virge);
}

static uint8_t
seq_r(uint8_t reg)
{
    virge.svga.seqaddr = reg;
    return s3_virge_in(0x3c5, &virge);
}

/* The dot clock in kHz */
static int
timing_clock(void)
{
    virge.svga.clock = (cpuclock * (double) (1ULL << 32)) / 25175000.0; /* What svga_recalctimings() starts with */
    s3_virge_recalctimings(&virge.svga);

    return (int) (((cpuclock * (double) (1ULL << 32)) / virge.svga.clock / 1000.0) + 0.5);
}

/* Let the clock test counter run on DCLK or MCLK for 100 us. */
static int
clock_count(int mclk)
{
    const uint8_t sel = mclk ? 0x08 : 0x00;

    seq_w(0x14, 0x10 | sel);
    seq_w(0x14, 0x04 | sel);
    tsc += (uint64_t) (cpuclock / 10000.0);
    seq_w(0x14, sel);
    tsc += (uint64_t) (cpuclock / 10000.0); /* Stopped */

    return (seq_r(0x16) << 8) | seq_r(0x17);
}

/* The PLLs run on what was loaded into them, not on what SR10-SR13 hold (DB019-B 9.2 and pp. 17-4 to 17-9). */
static void
test_clock_load(void)
{
    for (size_t c = 0; c < NUM_CHIPS; c++) {
        /* The VX and the GX2 have the VGA clocks in registers of their own. */
        const int own = (chips[c].chip == S3_VIRGEVX) || (chips[c].chip == S3_VIRGEGX2);
        int       ok  = 1;

        if (chips[c].chip == S3_TRIO3D2X)
            continue;
        reset_engine(chips[c].chip);
        virge.svga.priv          = &virge;
        virge.svga.bpp           = 8;
        virge.svga.crtc[0x3a]    = 0x10;
        virge.svga.seqregs[0x08] = 0x06;
        s3_clkgen_init(&virge.clkgen, virge.svga.seqregs);

        /* Power-on, SR15 = 00h: nothing loads. SR12 and SR13 = 40.09 MHz. */
        ok &= timing_clock() == 25175;
        s3_virge_out(0x3c2, 0x0f, &virge);
        seq_w(0x12, (chips[c].chip == S3_VIRGEGX2) ? 0x82 : 0x42);
        seq_w(0x13, 0x2b);
        ok &= timing_clock() == 25175;
        /* Bit 1 loads DCLK, and keeps doing so. */
        seq_w(0x15, 0x02);
        ok &= timing_clock() == 40270;
        seq_w(0x13, 0x28);
        ok &= timing_clock() == 37585;
        seq_w(0x15, 0x00);
        seq_w(0x13, 0x2b);
        ok &= timing_clock() == 37585;
        /* A 1 and a 0 in bit 5 load it once. */
        seq_w(0x15, 0x20);
        seq_w(0x15, 0x00);
        ok &= timing_clock() == 40270;
        report("clocks", "SR15 loads DCLK", chips[c].name, ok);

        /* 3C2h bits 3-2 = 00b and 01b bring their own values. */
        seq_w(0x15, 0x02);
        s3_virge_out(0x3c2, 0x07, &virge);
        ok = timing_clock() == 28322;
        s3_virge_out(0x3c2, 0x0f, &virge);
        ok &= timing_clock() == (own ? 40270 : 28311);
        s3_virge_out(0x3c2, 0x03, &virge);
        ok &= timing_clock() == 25175;
        ok &= (seq_r(0x13) == (own ? 0x2b : 0x28));
        /* Without SR15 bit 1 the clock stays, but the VX and the GX2 only switch between registers. */
        seq_w(0x15, 0x00);
        s3_virge_out(0x3c2, 0x07, &virge);
        ok &= timing_clock() == (own ? 28322 : 25175);
        /* Bit 5 loads SR12 and SR13 once 3C2h selects them. */
        seq_w(0x12, (chips[c].chip == S3_VIRGEGX2) ? 0x82 : 0x42);
        seq_w(0x13, 0x2b);
        seq_w(0x15, 0x20);
        seq_w(0x15, 0x00);
        ok &= timing_clock() == 28322;
        s3_virge_out(0x3c2, 0x0f, &virge);
        ok &= timing_clock() == 40270;
        report("clocks", "3C2h selects DCLK", chips[c].name, ok);

        /* The clock test counter shows both (9.4). */
        ok = abs(clock_count(0) - 4027) <= 3;
        ok &= abs(clock_count(1) - 4500) <= 3;
        seq_w(0x10, 0x22);
        seq_w(0x11, 0x20); /* 60.85 MHz */
        ok &= abs(clock_count(1) - 4500) <= 3;
        seq_w(0x15, 0x01);
        seq_w(0x15, 0x00);
        ok &= abs(clock_count(1) - 6085) <= 3;
        ok &= abs(clock_count(0) - 4027) <= 3;
        seq_w(0x14, 0x10);
        ok &= (seq_r(0x16) == 0) && (seq_r(0x17) == 0);
        report("clocks", "SR15 loads MCLK, clock test counter", chips[c].name, ok);
    }
}

static void
crtc_w(uint8_t reg, uint8_t val)
{
    s3_virge_out(0x3d4, reg, &virge);
    s3_virge_out(0x3d5, val, &virge);
}

static uint8_t
crtc_r(uint8_t reg)
{
    s3_virge_out(0x3d4, reg, &virge);
    return s3_virge_in(0x3d5, &virge);
}

static void
gr06_w(uint8_t val)
{
    s3_virge_out(0x3ce, 0x06, &virge);
    s3_virge_out(0x3cf, val, &virge);
}

/* A card with its S3 registers unlocked, PCI I/O and memory on, and mode 03h's window at B8000h. */
static void
reset_vga(int chip)
{
    reset_engine(chip);
    memset(io_handlers, 0, sizeof(io_handlers));
    virge.svga.miscout    = 0x01;
    virge.svga.crtc[0x38] = 0x48;
    virge.svga.crtc[0x39] = 0xa5;
    s3_virge_pci_write(0, PCI_REG_COMMAND, 1, PCI_COMMAND_IO | PCI_COMMAND_MEM, &virge);
    s3_virge_out(0x3c3, 0x01, &virge);
    gr06_w(0x0e);
}

static int
window_is(const mem_mapping_t *map, uint32_t base, uint32_t size)
{
    return map->enable && (map->base == base) && (map->size == size);
}

/* CR35 bits 5-4 (DB019 p. 18-6). On the ViRGE/GX2 bit 5 does not lock CR1. The Trio3D/2X has no known locks. */
static void
test_timing_locks(void)
{
    static const struct {
        uint8_t reg;
        uint8_t htmg;
        uint8_t vtmg;
    } regs[] = {
        { 0x00, 0xff, 0x00 },
        { 0x01, 0xff, 0x00 },
        { 0x02, 0xff, 0x00 },
        { 0x03, 0xff, 0x00 },
        { 0x04, 0xff, 0x00 },
        { 0x05, 0xff, 0x00 },
        { 0x06, 0x00, 0xff },
        { 0x07, 0x00, 0xad },
        { 0x08, 0x00, 0x00 },
        { 0x09, 0x00, 0x20 },
        { 0x0c, 0x00, 0x00 },
        { 0x10, 0x00, 0xff },
        { 0x11, 0x00, 0x0f },
        { 0x12, 0x00, 0x00 },
        { 0x13, 0x00, 0x00 },
        { 0x15, 0x00, 0xff },
        { 0x16, 0x00, 0xff },
        { 0x17, 0x04, 0x00 },
        { 0x18, 0x00, 0x00 }
    };

    for (size_t c = 0; c < NUM_CHIPS; c++) {
        int ok = 1;

        for (uint8_t cr35 = 0x00; cr35 <= 0x30; cr35 += 0x10) {
            for (size_t i = 0; i < (sizeof(regs) / sizeof(regs[0])); i++) {
                /* CR11 bit 7 would protect CR0-CR7. */
                const uint8_t val  = (regs[i].reg == 0x11) ? 0x7f : 0xff;
                uint8_t       lock = ((cr35 & 0x20) ? regs[i].htmg : 0x00) | ((cr35 & 0x10) ? regs[i].vtmg : 0x00);

                if ((chips[c].chip == S3_TRIO3D2X) || ((chips[c].chip == S3_VIRGEGX2) && (regs[i].reg == 0x01)))
                    lock = 0x00;
                reset_vga(chips[c].chip);
                crtc_w(0x35, cr35);
                crtc_w(regs[i].reg, val);
                if (crtc_r(regs[i].reg) != (val & ~lock)) {
                    printf("    CR35 %02X: CR%02X %02X, expected %02X\n", cr35, regs[i].reg, crtc_r(regs[i].reg), val & ~lock);
                    ok = 0;
                }
            }
            /* The lock register itself and its bank bits stay writable. */
            crtc_w(0x35, 0x0f);
            ok &= crtc_r(0x35) == 0x0f;
        }
        report("locks", "timing", chips[c].name, ok);
    }
}

/* CR33 bits 1, 4 and 6 (DB019 p. 18-4) */
static void
test_cr33_locks(void)
{
    for (size_t c = 0; c < NUM_CHIPS; c++) {
        const int locks = chips[c].chip != S3_TRIO3D2X;
        int       ok;

        reset_vga(chips[c].chip);
        crtc_w(0x11, 0x80);
        crtc_w(0x07, 0xff);
        ok = crtc_r(0x07) == 0x10;
        crtc_w(0x33, 0x02);
        crtc_w(0x07, 0xff);
        ok &= crtc_r(0x07) == (locks ? 0x52 : 0x10);
        report("locks", "CR7 bits 1 and 6", chips[c].name, ok);

        reset_vga(chips[c].chip);
        crtc_w(0x33, 0x10);
        dac_writes = 0;
        for (uint16_t port = 0x3c6; port <= 0x3c9; port++)
            s3_virge_out(port, 0x00, &virge);
        ok = dac_writes == (locks ? 0 : 4);
        crtc_w(0x33, 0x00);
        dac_writes = 0;
        for (uint16_t port = 0x3c6; port <= 0x3c9; port++)
            s3_virge_out(port, 0x00, &virge);
        ok &= dac_writes == 4;
        report("locks", "RAMDAC", chips[c].name, ok);

        reset_vga(chips[c].chip);
        crtc_w(0x33, 0x40);
        attr_writes = 0;
        s3_virge_out(0x3c0, 0x05, &virge); /* The index is not locked. */
        ok                  = attr_writes == 1;
        virge.svga.attrff   = 1;
        virge.svga.attraddr = 0x0f;
        s3_virge_out(0x3c0, 0x3f, &virge);
        ok &= attr_writes == (locks ? 1 : 2);
        ok &= virge.svga.attrff == (locks ? 0 : 1); /* svga_out() toggles it otherwise. */
        attr_writes         = 0;
        virge.svga.attrff   = 1;
        virge.svga.attraddr = 0x10;
        s3_virge_out(0x3c0, 0x41, &virge);
        ok &= attr_writes == 1;
        report("locks", "palette", chips[c].name, ok);
    }
}

/* CR31 bit 0 enables CR35 bits 3-0, CR51 bits 3-2 and CR6A (DB019 pp. 18-2 and 18-28). */
static void
test_bank_enable(void)
{
    for (size_t c = 0; c < NUM_CHIPS; c++) {
        const int gated = chips[c].chip != S3_TRIO3D2X;
        int       ok;

        reset_vga(chips[c].chip);
        virge.svga.chain4 = 1;
        crtc_w(0x35, 0x05);
        crtc_w(0x51, 0x04);
        ok = virge.svga.write_bank == (gated ? 0 : 0x150000);
        crtc_w(0x31, 0x01);
        ok &= virge.svga.write_bank == 0x150000;
        crtc_w(0x6a, 0x03);
        ok &= (virge.svga.write_bank == 0x30000) && (virge.svga.read_bank == 0x30000);
        crtc_w(0x31, 0x00);
        ok &= (virge.svga.write_bank == (gated ? 0 : 0x30000)) && (virge.svga.read_bank == virge.svga.write_bank);
        ok &= (crtc_r(0x35) == 0x05) && (crtc_r(0x51) == 0x04) && (crtc_r(0x6a) == 0x03);
        report("bank", "CR31 bit 0", chips[c].name, ok);
    }
}

static uint32_t
display_start(void)
{
    /* A CRD write sets the latch. */
    crtc_w(0x0d, 0x01);
    crtc_w(0x0d, 0x00);
    return virge.svga.memaddr_latch >> 16;
}

/* A non-zero CR69 overrides CR31 bits 5-4 and CR51 bits 1-0, and none of them changes another (DB019 p. 18-27). */
static void
test_display_start(void)
{
    for (size_t c = 0; c < NUM_CHIPS; c++) {
        int ok;

        reset_vga(chips[c].chip);
        crtc_w(0x31, 0x10);
        crtc_w(0x51, 0x02);
        ok = display_start() == 0x9;
        crtc_w(0x69, 0x02);
        ok &= display_start() == 0x2;
        ok &= (crtc_r(0x31) == 0x10) && (crtc_r(0x51) == 0x02);
        crtc_w(0x31, 0x00);
        crtc_w(0x51, 0x00);
        ok &= (display_start() == 0x2) && (crtc_r(0x69) == 0x02);
        crtc_w(0x31, 0x20);
        crtc_w(0x69, 0x00);
        ok &= display_start() == 0x2;
        crtc_w(0x31, 0x30);
        ok &= display_start() == 0x3;
        report("start", "CR69", chips[c].name, ok);
    }
}

static void
test_vga_window(void)
{
    for (size_t c = 0; c < NUM_CHIPS; c++) {
        mem_mapping_t *vga  = &virge.svga.mapping;
        mem_mapping_t *mmio = &virge.mmio_mapping;
        int            ok;

        /* CR31 bit 3 fixes the window at A0000h whatever GR06 says (DB019 p. 18-3). */
        reset_vga(chips[c].chip);
        ok = window_is(vga, 0xb8000, 0x8000);
        crtc_w(0x31, 0x08);
        gr06_w(0x04);
        ok &= window_is(vga, 0xa0000, 0x10000);
        gr06_w(0x0e);
        ok &= window_is(vga, 0xa0000, 0x10000);
        crtc_w(0x31, 0x00);
        ok &= window_is(vga, 0xb8000, 0x8000);
        report("window", "CR31 bit 3", chips[c].name, ok);

        /* The old MMIO window takes A0000h-AFFFFh, or B8000h-BFFFFh (DB019 15.1.1). */
        reset_vga(chips[c].chip);
        crtc_w(0x53, 0x10);
        ok = window_is(vga, 0xb8000, 0x8000) && window_is(mmio, 0xa0000, 0x10000);
        gr06_w(0x04);
        ok &= !vga->enable;
        gr06_w(0x00);
        ok &= !vga->enable;
        gr06_w(0x08);
        ok &= window_is(vga, 0xb0000, 0x8000);
        crtc_w(0x53, 0x30);
        ok &= window_is(vga, 0xb0000, 0x8000) && window_is(mmio, 0xb8000, 0x8000);
        gr06_w(0x04);
        ok &= window_is(vga, 0xa0000, 0x10000);
        gr06_w(0x0c);
        ok &= !vga->enable;
        crtc_w(0x53, 0x00);
        ok &= window_is(vga, 0xb8000, 0x8000) && !mmio->enable;
        report("window", "old MMIO", chips[c].name, ok);

        /* Linear addressing takes A0000h-AFFFFh (DB019 p. 18-20). */
        reset_vga(chips[c].chip);
        crtc_w(0x59, 0x10);
        crtc_w(0x58, 0x13);
        ok = window_is(vga, 0xb8000, 0x8000) && virge.linear_mapping.enable;
        gr06_w(0x04);
        ok &= !vga->enable;
        crtc_w(0x58, 0x03);
        ok &= window_is(vga, 0xa0000, 0x10000);
        /* ... except as a 64K window there. MM850C bit 5 is CR53 bit 4 and takes it again. */
        crtc_w(0x59, 0x00);
        crtc_w(0x5a, 0x0a);
        gr06_w(0x0e);
        crtc_w(0x58, 0x10);
        ok &= window_is(vga, 0xa0000, 0x10000);
        s3_virge_mmio_write_l(0x850c, 0x20, &virge);
        ok &= !vga->enable && window_is(mmio, 0xa0000, 0x10000);
        report("window", "linear", chips[c].name, ok);

        /* PCI COMMAND bit 1 is above all of them. */
        reset_vga(chips[c].chip);
        s3_virge_pci_write(0, PCI_REG_COMMAND, 1, PCI_COMMAND_IO, &virge);
        gr06_w(0x04);
        ok = !vga->enable;
        report("window", "PCI memory off", chips[c].name, ok);
    }
}

/* 3C3h bit 0 enables the VGA on the ViRGE and ViRGE/VX (DB019 and DB025 p. 16-4). */
static void
test_vga_enable(void)
{
    for (size_t c = 0; c < NUM_CHIPS; c++) {
        const int      has = (chips[c].chip == S3_VIRGE) || (chips[c].chip == S3_VIRGEVX);
        mem_mapping_t *vga = &virge.svga.mapping;
        int            ok;

        reset_vga(chips[c].chip);
        crtc_w(0x59, 0x10);
        crtc_w(0x58, 0x13);
        crtc_w(0x53, 0x18);
        ok = (s3_virge_in(0x3c3, &virge) == 0x01) && (io_handlers[0x3d4] == 1) && vga->enable;

        s3_virge_out(0x3c3, 0x00, &virge);
        if (has) {
            ok &= s3_virge_in(0x3c3, &virge) == 0x00;
            ok &= !io_handlers[0x3c0] && !io_handlers[0x3d4] && !vga->enable;
        } else
            ok &= (s3_virge_in(0x3c3, &virge) == 0x01) && (io_handlers[0x3d4] == 1) && vga->enable;
        /* The way back, and what is not VGA */
        ok &= (io_handlers[0x3c3] == 1) && (io_handlers[0xe8] == 1);
        ok &= virge.linear_mapping.enable && virge.mmio_mapping.enable && virge.new_mmio_mapping.enable;

        /* Nothing else brings the VGA back. */
        gr06_w(0x04);
        gr06_w(0x0e);
        crtc_w(0x31, 0x08);
        crtc_w(0x31, 0x00);
        crtc_w(0x53, 0x00);
        crtc_w(0x5a, 0x0a);
        crtc_w(0x59, 0x00);
        crtc_w(0x58, 0x10);
        s3_virge_pci_write(0, PCI_REG_COMMAND, 1, PCI_COMMAND_MEM, &virge);
        ok &= !io_handlers[0x3c3] && !io_handlers[0x3d4] && !io_handlers[0xe8];
        s3_virge_pci_write(0, PCI_REG_COMMAND, 1, PCI_COMMAND_IO | PCI_COMMAND_MEM, &virge);
        ok &= (io_handlers[0x3c3] == 1) && (io_handlers[0x3d4] == !has) && (vga->enable == !has);
        crtc_w(0x58, 0x00);

        s3_virge_out(0x3c3, 0x01, &virge);
        ok &= (s3_virge_in(0x3c3, &virge) == 0x01) && window_is(vga, 0xb8000, 0x8000);
        for (uint16_t port = 0x3c0; port <= 0x3df; port++)
            ok &= io_handlers[port] == 1;
        ok &= !io_handlers[0x3b4] && (io_handlers[0xe8] == 1);
        report("enable", "3C3h", chips[c].name, ok);
    }
}

/* CR3A bit 4 selects the 8 bpp picture by itself and leaves GR05 alone (DB019-B p. 18-10), as in vid_s3.c. */
static void
test_enhanced_256(void)
{
    static const uint8_t gr05[] = { 0x00, 0x10, 0x40 };

    for (size_t c = 0; c < NUM_CHIPS; c++) {
        int ok = 1;

        for (size_t i = 0; i < sizeof(gr05); i++) {
            reset_engine(chips[c].chip);
            virge.svga.priv       = &virge;
            virge.svga.miscout    = 0x01;
            virge.svga.crtc[0x38] = 0x48;
            virge.svga.bpp        = 8;
            virge.svga.gdcreg[5]  = gr05[i];

            crtc_w(0x3a, 0x15);
            virge.svga.render = NULL;
            s3_virge_recalctimings(&virge.svga);
            ok &= (virge.svga.gdcreg[5] == gr05[i]) && !virge.svga.lowres && (virge.svga.render == svga_render_8bpp_highres);

            crtc_w(0x3a, 0x05);
            virge.svga.render = NULL;
            s3_virge_recalctimings(&virge.svga);
            ok &= (virge.svga.gdcreg[5] == gr05[i]) && virge.svga.lowres && (virge.svga.render == NULL);
        }
        report("CR3A", "bit 4", chips[c].name, ok);
    }
}

/* The dot clock in kHz, with DCLK at 40.27 MHz (SR12 = 42h, SR13 = 2Bh) */
static int
dot_clock(uint8_t miscout, uint8_t sr15, uint8_t sr18)
{
    virge.svga.priv          = &virge;
    virge.svga.clock         = (cpuclock * (double) (1ULL << 32)) / 25175000.0; /* What svga_recalctimings() starts with */
    virge.svga.bpp           = 8;
    virge.svga.crtc[0x3a]    = 0x10;
    virge.svga.seqregs[0x08] = 0x06;
    s3_virge_out(0x3c2, miscout, &virge);
    seq_w(0x12, 0x42);
    seq_w(0x13, 0x2b);
    seq_w(0x15, sr15);
    seq_w(0x18, sr18);
    s3_virge_recalctimings(&virge.svga);

    return (int) (((cpuclock * (double) (1ULL << 32)) / virge.svga.clock / 1000.0) + 0.5);
}

/* SR15 bit 4 halves the pixel rate, but not in the clock-doubled mode (DB019-B p. 17-9 and 9.3). */
static void
test_dclk_div2(void)
{
    for (size_t c = 0; c < NUM_CHIPS; c++) {
        const int div = (chips[c].chip == S3_TRIO3D2X) ? 1 : 2;
        int       full;
        int       ok;

        reset_engine(chips[c].chip);
        full = dot_clock(0x0f, 0x02, 0x00);
        ok   = full > 25175;
        ok &= abs((dot_clock(0x0f, 0x12, 0x00) * div) - full) <= 1;
        ok &= dot_clock(0x0f, 0x12, 0x80) == dot_clock(0x0f, 0x02, 0x80);
        /* As in vid_s3.c, not with the fixed VGA clocks */
        ok &= dot_clock(0x03, 0x12, 0x00) == 25175;
        report("SR15", "DCLK / 2", chips[c].name, ok);
    }
}

/* The strapping registers take writes only with CR39 = A5h (DB019-B pp. 18-7 to 18-9, 18-26 and 18-29). */
static void
test_strapping_locks(void)
{
    static const uint8_t regs[] = { 0x36, 0x37, 0x68, 0x6f };

    for (size_t c = 0; c < NUM_CHIPS; c++) {
        int ok = 1;

        for (size_t i = 0; i < sizeof(regs); i++) {
            /* Bits 1-0 of CR36, the bus type, are read only, but not on the GX2. */
            const uint8_t ro     = ((regs[i] == 0x36) && (chips[c].chip < S3_VIRGEGX2)) ? 0x03 : 0x00;
            const int     locked = (regs[i] == 0x36) || (chips[c].chip != S3_TRIO3D2X);
            uint8_t      *reg    = &virge.svga.crtc[regs[i]];

            reset_vga(chips[c].chip);
            *reg = 0x12;
            crtc_w(0x39, 0xa0);
            crtc_w(regs[i], 0x65);
            ok &= *reg == (locked ? 0x12 : 0x65);
            crtc_w(0x39, 0xa5);
            crtc_w(regs[i], 0x65);
            ok &= *reg == ((0x65 & ~ro) | (0x12 & ro));
        }
        report("locks", "strapping registers", chips[c].name, ok);
    }
}

/* CR5C reads back as written (DB019-B p. 18-22), apart from the serial lines that some boards have on bits 4 and 6. */
static void
test_cr5c_readback(void)
{
    static const uint8_t values[] = { 0x00, 0x01, 0x43, 0x5f, 0x2a, 0x8c };

    for (size_t c = 0; c < NUM_CHIPS; c++) {
        int ok = 1;

        reset_engine(chips[c].chip);
        virge.svga.miscout    = 0x05;
        virge.svga.crtc[0x39] = 0xa5;
        virge.svga.crtcreg    = 0x5c;
        i2c_slave_sda         = 1;
        for (size_t i = 0; i < sizeof(values); i++) {
            s3_virge_out(0x3d5, values[i], &virge);
            ok &= s3_virge_in(0x3d5, &virge) == values[i];
        }
        s3_virge_out(0x3d5, 0xc3, &virge); /* SCL high, SDA low */
        s3_virge_out(0x3d5, 0xf3, &virge);
        ok &= s3_virge_in(0x3d5, &virge) == 0xe3;
        report("CR5C", "readback", chips[c].name, ok);
    }
}

/* Bits 2 and 3 of the serial port show the pins, also while bit 4 = 0 keeps bits 0 and 1 off them (MMFF20 in
   DB019-B). */
static void
test_serial_port(void)
{
    static const struct {
        uint8_t write;
        uint8_t slave_sda;
        uint8_t read;
        uint8_t lines; /* SCL in bit 0 and SDA in bit 1 */
    } steps[] = {
        { 0x00, 1, 0x0c, 0x03 }, /* Power-on: free lines are high */
        { 0x03, 1, 0x0f, 0x03 },
        { 0x10, 1, 0x10, 0x00 }, /* Enabled, both low */
        { 0x11, 1, 0x15, 0x01 },
        { 0x13, 1, 0x1f, 0x03 },
        { 0x13, 0, 0x17, 0x03 }, /* A device pulls SDA low */
        { 0x10, 1, 0x10, 0x00 },
        { 0x00, 1, 0x0c, 0x03 }, /* Disabled: both lines go high again */
        { 0x00, 0, 0x04, 0x03 }
    };

    for (size_t c = 0; c < NUM_CHIPS; c++) {
        int ok = 1;

        reset_engine(chips[c].chip);
        i2c_scl = i2c_sda = 1;
        for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
            s3_virge_mmio_write(0xff20, steps[i].write, &virge);
            i2c_slave_sda = steps[i].slave_sda;
            ok &= s3_virge_mmio_read(0xff20, &virge) == steps[i].read;
            ok &= (i2c_scl | (i2c_sda << 1)) == steps[i].lines;
        }
        report("MMFF20", "serial port pins", chips[c].name, ok);
    }
}

int
main(int argc, char **argv)
{
    verbose = (argc > 1) && !strcmp(argv[1], "-v");

    test_vectors();
    test_polygon_left_end();
    test_mem_port();
    test_own_mode_uv();
    test_own_mode_log_d();
    test_lpb_new_hdecim();
    test_enhanced_256();
    test_host_data_busy();
    test_engine_reset();
    test_clock_load();
    test_timing_locks();
    test_cr33_locks();
    test_bank_enable();
    test_display_start();
    test_vga_window();
    test_vga_enable();
    test_dclk_div2();
    test_strapping_locks();
    test_cr5c_readback();
    test_serial_port();

    if (failures)
        printf("%d failed\n", failures);

    return failures ? 1 : 0;
}
