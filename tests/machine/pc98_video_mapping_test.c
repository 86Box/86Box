/* Initialize the actual chipset and video wrapper with synthetic ROMs and
   inspect the registered bus handlers. Host presentation and clocks are passive adapters. */
#include "../../src/chipset/nec_pc98.c"
#include "../../src/video/vid_pc98.c"
#include "../../src/video/vid_pc98_render.c"
#include <86box/pit.h>
#include "../../src/pic.c"
#include "../pc98_pic_stubs.h"

#include "../pc98_video_bus.h"
#include "pc98_config.inc"

void *
config_get_ini(void)
{
    return NULL;
}

uint64_t        tsc, TIMER_USEC = 1ULL << 32, timer_target;
uint64_t        xt_cpu_multi = 1;
int             is286, is386, cpu_16bitbus = 1;
static unsigned vram_stall_clocks;
void
cpu_bus_stall(int clocks)
{
    tsc += clocks;
    vram_stall_clocks += clocks;
}
static monitor_t     test_monitor;
monitor_t           *video_monitor_pending = &test_monitor;
int                   frames;
static int            vx_roms, da_roms, bx4_roms, ap2_roms, an_roms, font_roms = 1;
static size_t         pc9821_font_size = PC98_FONT_DUMP_SIZE;
static unsigned       bank_opens;
static unsigned       vrtc_raises;
static int            onboard_sound = 1;
static int            wab_option, wab_selected;
static int            gd5430_option, gd5430_added;
static int            internal_sound_enabled;
int                   pc98_wab_enabled;

void
pc98_86_set_internal_enabled(int enable)
{
    internal_sound_enabled = enable;
}

void
video_set_override_handler(void *priv, void (*set_override)(void *, int))
{
    (void) priv;
    (void) set_override;
}

static bool           wab_window_enabled;
static uint32_t       wab_prefix;
const device_t        s3_pc9821ap2_device       = { .internal_name = "s3_pc9821ap2" };
const device_t        pc98_gd5430_onboard_device = { .internal_name = "pc98_gd5430_onboard" };
static int            gpu_token;

void *
device_add(const device_t *dev)
{
    if (dev == &pc98_gd5430_onboard_device)
        gd5430_added++;
    else
        CHECK(dev == &s3_pc9821ap2_device);
    return &gpu_token;
}

void
s3_pc98_init_window(void *gpu, mem_mapping_t *map)
{
    CHECK(gpu == &gpu_token);
    mem_mapping_add(map, 0, 0, NULL, NULL, NULL, NULL, NULL, NULL, NULL, MEM_MAPPING_EXTERNAL, gpu);
}

void
s3_pc98_set_window(void *gpu, bool enabled, uint32_t prefix)
{
    CHECK(gpu == &gpu_token);
    wab_window_enabled = enabled;
    wab_prefix = enabled ? prefix : 0;
}

void
s3_pc98_select_output(void *gpu, bool selected)
{
    CHECK(gpu == &gpu_token);
    wab_selected = selected;
}

/* The graphics mode reported to C-bus window accelerators. */
static int gfx_mode;
void
pc98_gfx_mode_set(int mode)
{
    gfx_mode = mode;
}

static int         microcode_option;
static unsigned    microcode_opens;
static unsigned    microcode_size;
static const char *microcode_path;

int
device_get_config_int(const char *name)
{
    if (!strcmp(name, "gdc_microcode")) {
        CHECK(vx_roms || da_roms);
        return microcode_option;
    }
    if (!strcmp(name, "onboard_s3"))
        return wab_option;
    if (!strcmp(name, "onboard_gd5430"))
        return gd5430_option;
    CHECK(!strcmp(name, "linear_line_doubling"));
    return 0;
}

static int da_clock = 20;

int
machine_get_config_int(char *name)
{
    if (!strcmp(name, "cpu_clock"))
        return da_clock;
    if (!strcmp(name, "onboard_sound"))
        return onboard_sound;
    return 0;
}
FILE *
rom_fopen(const char *path, char *mode)
{
    if (!strcmp(path, UPD7220_ROM_PATH)) {
        microcode_opens++;
        if (microcode_path && *microcode_path)
            return fopen(microcode_path, mode);
        if (!microcode_size)
            return NULL;
        FILE *fp = tmpfile();
        if (!fp)
            abort();
        /* A single MAST write at the dispatch root. */
        for (unsigned i = 0; i < microcode_size; i++)
            fputc(i == 0x81 ? 0x0c : 0, fp);
        rewind(fp);
        return fp;
    }
    size_t   size = 0;
    unsigned seed = 0;
    if ((strstr(path, "pc9801vx/ipl.rom") && vx_roms) ||
        (strstr(path, "pc9801da/ipl.rom") && da_roms)) {
        size = 0x30000;
        seed = 3;
    } else if ((strstr(path, "pc9801bx4/PC98BANK") && bx4_roms) ||
               (strstr(path, "pc9821an/PC98BANK") && an_roms)) {
        bank_opens++;
        size = 0x8000;
        seed = 10 + (strstr(path, "PC98BANK")[8] - '0');
    } else if (strstr(path, "pc9821ap2/phd0104.rom") && ap2_roms) {
        bank_opens++;
        size = 0x80000;
    } else if (!strcmp(path, "roms/machines/pc9821/font.rom")) {
        size = pc9821_font_size;
        seed = 5;
    } else if (font_roms && !strcmp(path, "roms/machines/pc9801/font.rom"))
        size = PC98_FONT_DUMP_SIZE;
    else if (font_roms && strstr(path, "24256c-x"))
        size = 0x8000;
    if (!size)
        return NULL;
    FILE *f = tmpfile();
    if (!f)
        abort();
    for (unsigned i = 0; i < size; i++)
        fputc((seed * 31 + (i >> 8) + i) & 255, f);
    rewind(f);
    return f;
}
FILE *
nvr_fopen(char *name, char *mode)
{
    (void) name;
    return mode[0] == 'w' ? tmpfile() : NULL;
}
int
rom_present(const char *p)
{
    FILE *f = rom_fopen(p, "rb");
    if (f)
        fclose(f);
    return f != NULL;
}

uint8_t
rom_read(uint32_t addr, void *priv)
{
    const rom_t *rom = priv;
    return rom->rom[(addr - rom->mapping.base) & rom->mask];
}

int
rom_init_data(rom_t *rom, const uint8_t *data, uint32_t addr, int sz, int mask, uint32_t flags)
{
    rom->rom = malloc(sz);
    if (!rom->rom)
        return -1;
    memcpy(rom->rom, data, sz);
    rom->sz   = sz;
    rom->mask = mask;
    mem_mapping_add(&rom->mapping, addr, sz, rom_read, NULL, NULL, NULL, NULL, NULL,
                    rom->rom, flags | MEM_MAPPING_ROM_WS, rom);
    return 0;
}

void(pclog)(const char *fmt, ...) { (void) fmt; }
void always_log(const char *fmt, ...) { (void) fmt; }
void
timer_enable(pc_timer_t *t)
{
    t->flags |= TIMER_ENABLED;
}
void
timer_disable(pc_timer_t *t)
{
    t->flags &= ~TIMER_ENABLED;
}
void
timer_on_auto(pc_timer_t *t, double period)
{
    if (period > 0.0)
        timer_set_delay_u64(t, (uint64_t) (period * TIMER_USEC));
    else
        timer_disable(t);
}
void
timer_add(pc_timer_t *t, void (*cb)(void *), void *p, int start)
{
    t->callback = cb;
    t->priv     = p;
    t->flags    = start ? TIMER_ENABLED : 0;
}
static uint8_t bios_gdc_clock;
uint8_t
mem_readb_phys(uint32_t a)
{
    if (a == 0x54d)
        return bios_gdc_clock;
    return bus_readb(a);
}
void
mem_writeb_phys(uint32_t a, uint8_t v)
{
    bus_writeb(a, v);
}
static void
irq_notification(uint16_t mask, int set, void *priv)
{
    (void) priv;
    if (set && (mask & (1u << 2)))
        vrtc_raises++;
}
static void
test_update_pending(void)
{
}
int acpi_rtc_status;
void
smi_raise(void)
{
}
void
flushmmucache(void)
{
}
uint32_t video_timing_generation = 1;
void video_timing_update(video_timing_t *timing) { timing->generation = video_timing_generation; }
void video_inform_card(video_timing_t *timing, const video_timings_t *desc, int type, monitor_t *monitor)
{
    if (timing) {
        timing->desc       = desc;
        timing->generation = video_timing_generation;
    }
    (void) type;
    (void) monitor;
}
void
video_blit_memtoscreen_monitor(int x, int y, int w, int h, monitor_t *monitor)
{
    (void) x;
    (void) y;
    (void) w;
    (void) h;
    (void) monitor;
}
void
video_wait_for_buffer_monitor(monitor_t *monitor)
{
    (void) monitor;
}
void
video_force_resize_set_monitor(uint8_t v, monitor_t *monitor)
{
    (void) v;
    (void) monitor;
}
uint8_t
video_force_resize_get_monitor(monitor_t *monitor)
{
    (void) monitor;
    return 0;
}
static unsigned resize_count;
void
set_screen_size_monitor(int x, int y, monitor_t *monitor)
{
    (void) x;
    (void) y;
    (void) monitor;
    resize_count++;
}

uint32_t      mem_size = 8192;
uint8_t      *ram;
mem_mapping_t ram_high_mapping, ram_remapped_mapping;
int           sound_card_current[SOUND_CARD_MAX];
static int    ram_remaps;
static int    hole_15m_access;

void
mem_remap_top_extended(int kb)
{
    CHECK(kb == 384);
    ram_remaps++;
}

void
mem_set_access(uint8_t bitmap, int mode, uint32_t base, uint32_t size, uint16_t access)
{
    (void) bitmap;
    (void) mode;
    CHECK(base == 0x00f00000 && size == 0x00100000);
    hole_15m_access = access;
}

int
pc98_has_ccu2(pc98_model_t model)
{
    (void) model;
    return 0;
}

int
pc98_onboard_ide_present(unsigned bank)
{
    (void) bank;
    return 0;
}

static nec_pc98_t     *chipset;
static const device_t *chipset_device;

static const device_t *
chipset_for(const device_t *dev)
{
    if (dev == &pc9801da_video_device)
        return &pc9801da_chipset_device;
    if (dev == &pc9801bx4_video_device)
        return &pc9801bx4_chipset_device;
    if (dev == &pc9821xe10_video_device)
        return &pc9821xe10_chipset_device;
    if (dev == &pc9821ap2_video_device)
        return &pc9821ap2_chipset_device;
    if (dev == &pc9821an_video_device)
        return &pc9821an_chipset_device;
    return &pc9801vx_chipset_device;
}

static pc98_86box_t *
open_video(const device_t *dev)
{
    video_bus_reset();
    vx_roms  = dev == &pc9801_video_device;
    da_roms  = dev == &pc9801da_video_device;
    bx4_roms = dev == &pc9801bx4_video_device || dev == &pc9821xe10_video_device;
    ap2_roms = dev == &pc9821ap2_video_device;
    an_roms  = dev == &pc9821an_video_device;
    bank_opens     = 0;
    chipset_device = chipset_for(dev);
    chipset        = chipset_device->init(chipset_device);
    CHECK(chipset != NULL);
    pc98_86box_t *d = dev->init(dev);
    CHECK(d != NULL);
    if (chipset && d)
        nec_pc98_attach_video(chipset, d);
    if (ap2_roms)
        CHECK(bank_opens == 1);
    if (bx4_roms || an_roms)
        CHECK(bank_opens == 8);
    return d;
}

/* Reset and close in the order device.c does. */
static void
reset_video(const device_t *dev, pc98_86box_t *d)
{
    chipset_device->reset(chipset);
    dev->reset(d);
}

static void
close_video(const device_t *dev, pc98_86box_t *d)
{
    dev->close(d);
    chipset_device->close(chipset);
    chipset = NULL;
}

static void
test_microcode_config(void)
{
    const device_t *boards[] = { &pc9801_video_device, &pc9801da_video_device,
                                 &pc9821ap2_video_device, &pc9821an_video_device,
                                 &pc9801bx4_video_device, &pc9821xe10_video_device };
    CHECK(!microcode_opens);
    microcode_option = 1;
    microcode_path   = getenv("UPD7220_TEST_ROM");
    for (unsigned i = 0; i < sizeof(boards) / sizeof(boards[0]); i++) {
        const device_config_t *cfg = boards[i]->config;
        while (cfg && cfg->type != CONFIG_END && strcmp(cfg->name, "gdc_microcode"))
            cfg++;
        CHECK((cfg && cfg->type == CONFIG_BINARY && !cfg->default_int) == (i < 2));
        microcode_size  = UPD7220_ROM_SIZE;
        microcode_opens = 0;
        pc98_86box_t *d = open_video(boards[i]);
        CHECK(microcode_opens == (i < 2));
        if (!d)
            continue;
        reset_video(boards[i], d);
        bool enabled = i < 2 && microcode_path && *microcode_path;
        CHECK(!!d->core.text_gdc.control[0x40] == enabled);
        CHECK(!!d->core.graph_gdc.control[0x40] == enabled);
        close_video(boards[i], d);
    }
    microcode_path = NULL;
    const unsigned sizes[] = { 0, UPD7220_ROM_SIZE - 1, UPD7220_ROM_SIZE, UPD7220_ROM_SIZE + 1 };
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        microcode_size = sizes[i];
        pc98_86box_t *d = open_video(&pc9801_video_device);
        if (!d)
            continue;
        CHECK(!d->core.text_gdc.control[0x40] && !d->core.graph_gdc.control[0x40]);
        close_video(&pc9801_video_device, d);
    }
    microcode_option = 0;
}

/* Raster and clock tests need the core without ROMs or bus registration. */
static pc98_86box_t *
new_video_core(void)
{
    pc98_86box_t *d = calloc(1, sizeof(*d));
    if (!d)
        abort();
    d->monitor = &test_monitor;
    pc98_video_init(&d->core, PC98_MODEL_VX);
    return d;
}

static void
free_video_core(pc98_86box_t *d)
{
    pc98_video_destroy(&d->core);
    free(d);
}

static void
test_ide_bios_window(void)
{
    /* A checksummed IDE option ROM in flash bank 3. */
    static uint8_t banks[PC98_BX4_BANKS_SIZE];
    uint8_t       *bios = banks + 3u * PC98_BX4_BANK_SIZE;
    bios[9]  = 0x55;
    bios[10] = 0xaa;
    bios[11] = 0x01;

    nec_pc98_t *d = calloc(1, sizeof(*d));
    if (!d)
        abort();
    d->model          = PC98_MODEL_AN;
    d->firmware_banks = banks;

    video_bus_reset();
    pc98_install_ide_bios(d);
    CHECK(!mapping_at(0xd8000));
    io_out(0x053d, 0x10); /* Copy the ROM during POST. */
    CHECK(bus_readw(0xd8009) == 0xaa55);
    io_out(0x053d, 0x00);
    CHECK(!mapping_at(0xd8000));
    io_out(0x053d, 0x86); /* No primary IDE device. */
    CHECK(!mapping_at(0xd8000));
    io_out(0x053d, 0x96);
    CHECK(io_in(0x053d) == 0x96);
    CHECK(bus_readw(0xd8009) == 0xaa55);
    nec_pc98_reset(d);
    CHECK(io_in(0x053d) == 0 && !mapping_at(0xd8000));

    video_bus_reset();
    d->model = PC98_MODEL_AP2;
    pc98_install_ide_bios(d);
    CHECK(!io_slots[0x053d].out);
    CHECK(bus_readw(0xd8009) == 0xaa55);
    video_bus_reset();
    free(d);
}

static bitmap_t *
attach_screen(pc98_86box_t *d)
{
    bitmap_t *b = calloc(1, sizeof(*b));
    if (!b)
        abort();
    b->w   = PC98_MAX_WIDTH;
    b->h   = 400;
    b->dat = calloc(b->w * b->h, sizeof(*b->dat));
    if (!b->dat)
        abort();
    for (int y = 0; y < b->h; y++)
        b->line[y] = b->dat + y * b->w;
    d->monitor->target_buffer = b;
    return b;
}

static void
detach_screen(void)
{
    bitmap_t *b = test_monitor.target_buffer;
    test_monitor.target_buffer = NULL;
    free(b->dat);
    free(b);
}

static void
test_model(const device_t *dev, unsigned aliases, unsigned seed)
{
    pc98_86box_t *d = open_video(dev);
    if (!d)
        return;
    CHECK(bus_readb(0xa3fee) == (dev == &pc9801da_video_device ? 0x08 : 0x00));
    const unsigned initial_vrtc = vrtc_raises;
    pc98_begin_vsync(d);
    CHECK(vrtc_raises == initial_vrtc + 1); /* One request after power-on. */
    CHECK(pic.irr & (1u << 2));
    pic.interrupt = 2;
    pic_acknowledge(&pic);
    CHECK(!(pic.irr & (1u << 2)) && (pic.isr & (1u << 2)));
    pic_write(0, 0x20, &pic); /* EOI releases service but does not reset CRTV. */
    CHECK(!(pic.isr & (1u << 2)));
    for (unsigned frame = 0; frame < 10; frame++)
        pc98_begin_vsync(d);
    CHECK(vrtc_raises == initial_vrtc + 1); /* No reset at 64h: no repeats. */
    CHECK(!(pic.irr & (1u << 2)));
    pc9801_video_vrtc_reset(d);
    pc9801_video_vrtc_reset(d); /* Two writes before VSYNC request one frame. */
    CHECK(!(pic.irr & (1u << 2)) && vrtc_raises == initial_vrtc + 1);
    pc98_begin_vsync(d);
    CHECK(pic.irr & (1u << 2));
    CHECK(vrtc_raises == initial_vrtc + 2);
    pc98_begin_vsync(d);
    CHECK(vrtc_raises == initial_vrtc + 2);
    reset_video(dev, d);
    CHECK(!(pic.irr & (1u << 2)));
    pc98_begin_vsync(d);
    pc98_begin_vsync(d);
    CHECK(vrtc_raises == initial_vrtc + 3);
    CHECK(mapped(0xa0000, 0x4000) && mapped(0xa4000, 0x1000));
    CHECK(mapped(0xa8000, 0x8000) && mapped(0xb0000, 0x8000));
    CHECK(mapped(0xb8000, 0x8000) && mapped(0xe0000, 0x8000));
    CHECK((mapping_at(0xfffffff0u) != NULL) == (aliases == 3));
    const uint32_t base[]    = { 0xe8000u, 0xfe8000u, 0xfffe8000u };
    const int      bx4       = dev == &pc9801bx4_video_device;
    const unsigned reset_off = bx4 ? 0x7f : 0x17f;
    const uint8_t  bios      = (uint8_t) ((bx4 ? 17 : seed) * 31 + (bx4 ? 0x7f : 0x2ff) + 0xf0);
    for (unsigned n = 0; n < aliases; n++) {
        mem_mapping_t *m = mapping_at(base[n]);
        CHECK(mapped(base[n], 0x18000));
        CHECK(m && !m->write_b && !m->write_w && !m->write_l);
        const uint32_t reset = base[n] + 0x17ff0u;
        CHECK(bus_readb(reset) == (uint8_t) (seed * 31 + reset_off + 0xf0));
        uint32_t expected = 0;
        for (unsigned b = 0; b < 4; b++)
            expected |= (uint32_t) (uint8_t) (seed * 31 + reset_off + 0xf0 + b) << (b * 8);
        CHECK(bus_readl(reset) == expected);
        io_out(0x43d, 2);
        CHECK(bus_readb(reset) == bios);
        io_out(0x43d, 0xff); /* reserved writes do not change the bank */
        CHECK(bus_readb(reset) == bios);
        reset_video(dev, d);
        CHECK(bus_readb(reset) == (uint8_t) (seed * 31 + reset_off + 0xf0));
        if (bx4) {
            for (unsigned bank = 0; bank < 8; bank++) {
                io_out(0x43f, 0xe0 + bank * 2);
                CHECK(bus_readb(reset) == (uint8_t) ((10 + bank) * 31 + 0x7f + 0xf0));
                CHECK(bus_readb(base[n] + 0x8000) == (uint8_t) (0xff));
            }
            io_out(0x43f, 0xe0);
            CHECK(bus_readb(reset) == (uint8_t) (10 * 31 + 0x7f + 0xf0));
            io_out(0x43d, 2);
            CHECK(bus_readb(reset) == bios);
            reset_video(dev, d);
        }
    }
    close_video(dev, d);
}

static upd7220_t *
setup_text_display(pc98_86box_t *d)
{
    upd7220_t *g = &d->core.text_gdc;
    g->de        = 1;
    g->lr        = 16;
    g->pitch     = 80;
    g->al        = 400;
    pc98_update_layout(d);
    return g;
}

static void
text_partition(upd7220_t *g, unsigned part, unsigned sad, unsigned lines)
{
    unsigned p   = part * 4;
    g->ra[p]     = sad;
    g->ra[p + 1] = (sad >> 8) & 0x1f;
    g->ra[p + 2] = (lines & 15) << 4;
    g->ra[p + 3] = (lines >> 4) & 0x3f;
}

static void
test_text_glyph_halves(void)
{
    /* JIS98 on a PC-9821 V200. Use ASCII values as synthetic scanline
       bitmaps to identify the glyph and half, even for blank ROM cells. */
    enum { A = 0x7a56, B = 0x7b57, K = 0x3b15, H = 0x4109, O = 0x210d, V = 0x2155, U = 0x2158 };
    static const struct {
        uint16_t words[5];
        char     pixels[6];
    } cases[] = {
        { { A },                      "1"     },
        { { B },                      "3"     },
        { { A, B },                   "14"    },
        { { A | 0x80, A, B, B },      "1234"  },
        { { A, K, 'X', B },           "1LR4"  },
        { { A, K, K | 0x80, 'X', B }, "1LRX3" },
        { { H, B },                   "H3"    },
        { { A, H, H, B },             "1hH3"  },
        { { A, O, O, B },             "1)(4"  },
        { { A, V, 'X', B },           "1ab4"  },
        { { A, K, K, A, B },          "1LR23" },
        { { U, B },                   " 4"    },
        { { A, U, B },                "1 3"   },
        { { A, A, A, B },             "1214"  }
    };
    pc98_86box_t *d = new_video_core();
    bitmap_t     *b = attach_screen(d);
    pc98_video_t *v = &d->core;
    upd7220_t    *g = setup_text_display(d);
    v->model        = PC98_MODEL_AP2;
    v->font_rom     = calloc(1, PC98_FONT_ADDRESS_SIZE);
    if (!v->font_rom)
        abort();
    v->owns_font                  = 1;
    v->video_ff[3]                = 1;
    v->font_rom[0x800 + 'X' * 16] = 'X';
    memcpy(v->font_rom + pc98_text_kanji_code(A) * 32, "12", 2);
    memcpy(v->font_rom + pc98_text_kanji_code(B) * 32, "34", 2);
    memcpy(v->font_rom + pc98_text_kanji_code(K) * 32, "LR", 2);
    memcpy(v->font_rom + pc98_text_kanji_code(H) * 32, "Hh", 2);
    memcpy(v->font_rom + pc98_text_kanji_code(O) * 32, "()", 2);
    memcpy(v->font_rom + pc98_text_kanji_code(V) * 32, "ab", 2);
    memset(v->font_rom + pc98_text_kanji_code(U) * 32, 0xff, 2);

    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        unsigned count = (unsigned) strlen(cases[i].pixels);
        for (unsigned col = 0; col < count; col++) {
            v->tvram[col]          = cases[i].words[col];
            v->tvram[0x1000 + col] = cases[i].words[col] == U ? 0x45 : ((col & 1) ? 0xc1 : 0xa1);
        }
        pc98_render_text_scanline(d, g, 0, count, 1, 16, 16, 0, i, 0, 0);
        for (unsigned col = 0; col < count; col++) {
            if (cases[i].pixels[col] == ' ') {
                for (unsigned x = 0; x < 8; x++)
                    CHECK(b->line[i][col * 8 + x] == pc98_digital_rgb(2));
                continue;
            }
            uint32_t color = pc98_digital_rgb((col & 1) ? 6 : 5);
            for (unsigned x = 0; x < 8; x++) {
                int set = cases[i].pixels[col] & (0x80 >> x);
                CHECK(b->line[i][col * 8 + x] == (set ? color : 0));
            }
        }
    }
    detach_screen();
    free_video_core(d);
}

static void
test_cg_display_fetch(void)
{
    /* JIS98 F, pattern U: alternating gaiji. Only A left and B right
     * appear. The low nibble tags the glyph scanline. */
    pc98_86box_t *d = new_video_core();
    attach_screen(d);
    pc98_video_t *v = &d->core;
    upd7220_t    *g = setup_text_display(d);
    v->model        = PC98_MODEL_AP2;
    v->font_rom     = calloc(1, PC98_FONT_ADDRESS_SIZE);
    if (!v->font_rom)
        abort();
    v->owns_font = 1;
    g->aw        = 80;
    g->hfp       = 4;
    g->hs        = 8;
    g->hbp       = 8;
    for (unsigned i = 0; i < 32; i++) {
        v->font_rom[0x5621 * 32 + i] = ((i & 1) ? 0x20 : 0x10) + i / 2;
        v->font_rom[0x5721 * 32 + i] = ((i & 1) ? 0x40 : 0x30) + i / 2;
    }
    for (unsigned col = 0; col < 80; col++) {
        v->tvram[col]          = (col & 1) ? 0x2157 : 0x2156;
        v->tvram[0x1000 + col] = (col & 1) ? 0xe5 : 0xe0; /* reversed or hidden */
    }
    pc98_video_out8(v, 0xa1, 0x21);
    pc98_video_out8(v, 0xa3, 0x58);
    for (unsigned line = 0; line < 16; line++) {
        g->bus_hclock = 160;
        pc98_render_text_scanline(d, g, 0, 80, 1, 16, 16, line, line, 0, 0);
        for (unsigned col = 0; col < 80; col++) {
            g->bus_hclock = (160 + col * 2) % 200;
            pc98_video_out8(v, 0xa5, (col & 1) ? 0x20 : 0x0f);
            uint8_t expected = ((col & 1) ? 0x40 : 0x10) + line;
            CHECK(pc98_video_in8(v, 0xa9) == expected);
            CHECK(pc98_cg_window_read(v, 1) == expected);
            CHECK(pc98_cg_window_read(v, 0) == 0xcf);
        }
    }
    /* Wrap to the start of a line during blanking. The last visible
     * byte must survive, even if software has already replaced the tile. */
    g->bus_hclock = 160;
    v->tvram[79]  = 0x2156;
    upd7220_set_retrace(g, 1, 0, 0);
    CHECK(pc98_video_in8(v, 0xa9) == 0x4f);
    upd7220_set_retrace(g, 0, 1, 1);
    pc98_video_out8(v, 0xa3, 0x5d);
    CHECK(pc98_cg_window_read(v, 31) == 0x4f);
    pc98_video_out8(v, 0xa3, 0xff);
    CHECK(pc98_video_in8(v, 0xa9) == 0x4f);
    pc98_video_out8(v, 0xa3, 0x56);
    CHECK(pc98_video_in8(v, 0xa9) == 0x10);

    /* A new line restarts the half selection even after an unpaired A. */
    upd7220_set_retrace(g, 0, 0, 0);
    pc98_video_out8(v, 0xa3, 0x58);
    pc98_render_text_scanline(d, g, 0, 1, 1, 16, 16, 0, 16, 0, 0);
    pc98_render_text_scanline(d, g, 1, 2, 1, 16, 16, 0, 17, 0, 0);
    CHECK(pc98_video_in8(v, 0xa9) == 0x30);
    pc98_video_reset(v);
    pc98_video_out8(v, 0xa1, 0x21);
    pc98_video_out8(v, 0xa3, 0x58);
    CHECK(pc98_video_in8(v, 0xa9) == 0);
    /* VX and DA retain their original font mapping. */
    v->model                 = PC98_MODEL_VX;
    v->font_rom[0x5821 * 32] = 0x5a;
    CHECK(pc98_video_in8(v, 0xa9) == 0x5a);
    detach_screen();
    free_video_core(d);
}

static void
test_text_partitions(void)
{
    pc98_86box_t *d = new_video_core();
    bitmap_t     *b = attach_screen(d);
    pc98_video_t *v = &d->core;
    v->font_rom     = calloc(1, PC98_FONT_ADDRESS_SIZE);
    if (!v->font_rom)
        abort();
    v->owns_font = 1;
    pc98_video_out8(v, 0x68, 0x07);
    for (unsigned i = 0; i < 0x1000; i++)
        v->tvram[i | 0x1000] = 0xe1;
    for (unsigned code = 1; code <= 8; code++)
        memset(v->font_rom + 0x800 + code * 16, 0x80 >> (code - 1), 16);
    upd7220_t *g = setup_text_display(d);

    /* A 40/360 scanline split falls halfway through a 16-line row.
       Distinct glyphs also catch using screen rows to offset the second SAD. */
    text_partition(g, 0, 0x300, 40);
    text_partition(g, 1, 0x600, 360);
    v->tvram[0x300] = 1;
    v->tvram[0x350] = 2;
    v->tvram[0x3a0] = 3;
    v->tvram[0x600] = 5;
    v->tvram[0x650] = 6;
    pc98_render_text(d, g, 0, 400);
    CHECK(b->line[0][0] == 0xffffffffu);
    CHECK(b->line[16][1] == 0xffffffffu);
    CHECK(b->line[39][2] == 0xffffffffu);
    CHECK(b->line[40][4] == 0xffffffffu && b->line[40][2] == 0);
    CHECK(b->line[47][4] == 0xffffffffu);
    CHECK(b->line[48][5] == 0xffffffffu);

    /* Empty areas consume no raster lines, and a short area is clipped
       exactly even when LEN is not divisible by the character height. */
    memset(b->dat, 0, b->w * b->h * sizeof(*b->dat));
    text_partition(g, 1, 0x600, 23);
    text_partition(g, 2, 0x800, 0);
    text_partition(g, 3, 0x900, 17);
    v->tvram[0x900] = 7;
    v->tvram[0x950] = 8;
    pc98_render_text(d, g, 0, 400);
    CHECK(b->line[62][5] == 0xffffffffu);
    CHECK(b->line[63][6] == 0xffffffffu);
    CHECK(b->line[64][7] == 0xffffffffu);
    CHECK(b->line[79][7] == 0xffffffffu);
    CHECK(b->line[80][7] == 0);

    /* The row clock continues across the 40-line split. With an eight-line
       scroll, its carry selects the row after the second area's SAD. */
    memset(b->dat, 0, b->w * b->h * sizeof(*b->dat));
    memset(v->font_rom + 0x800 + 9 * 16, 0x80, 8);
    memset(v->font_rom + 0x800 + 9 * 16 + 8, 0x01, 8);
    v->tvram[0x300] = v->tvram[0x600] = 9;
    v->tvram[0x650]                   = 9;
    v->tvram[0x6a0]                   = 6;
    v->txt_scroll[3]                  = 8;
    v->txt_scroll[4]                  = 0; /* Whole screen scroll window. */
    v->txt_scroll[5]                  = 31;
    pc98_render_text(d, g, 0, 400);
    CHECK(b->line[0][7] == 0xffffffffu && b->line[0][0] == 0);
    CHECK(b->line[8][1] == 0xffffffffu);
    CHECK(b->line[40][0] == 0xffffffffu && b->line[40][7] == 0);
    CHECK(b->line[48][7] == 0xffffffffu && b->line[48][0] == 0);
    CHECK(b->line[56][5] == 0xffffffffu);

    /* Normal one-area text still reaches the bottom row and wraps TVRAM. */
    memset(b->dat, 0, b->w * b->h * sizeof(*b->dat));
    memset(g->ra, 0, sizeof(g->ra));
    memset(v->txt_scroll, 0, sizeof(v->txt_scroll));
    text_partition(g, 0, 0xff0, 400);
    v->tvram[0xff0]                     = 1;
    v->tvram[0x040]                     = 2;
    v->tvram[(0xff0 + 24 * 80) & 0xfff] = 3;
    pc98_render_text(d, g, 0, 400);
    CHECK(b->line[0][0] == 0xffffffffu);
    CHECK(b->line[16][1] == 0xffffffffu);
    CHECK(b->line[399][2] == 0xffffffffu);
    memset(b->dat, 0, b->w * b->h * sizeof(*b->dat));
    pc98_render_text(d, g, 17, 18);
    CHECK(b->line[16][1] == 0 && b->line[17][1] == 0xffffffffu && b->line[18][1] == 0);
    detach_screen();
    free_video_core(d);
}

static void
test_raster_page_switch(void)
{
    pc98_86box_t *d = new_video_core();
    bitmap_t     *b = attach_screen(d);
    pc98_video_t *v = &d->core;
    upd7220_t    *g = &v->graph_gdc;
    pc98_video_out8(v, 0x68, 0x0f);
    pc98_video_out8(v, 0xaa, 0x10); /* Pen 1: blue. */
    pc98_video_out8(v, 0xac, 0x20); /* Pen 2: red. */
    g->mode          = 2;
    g->de            = 1;
    g->lr            = 1;
    g->pitch = g->aw = 40;
    g->al            = 400;
    g->vs            = 8;
    g->vbp           = 25;
    g->vfp           = 7;
    text_partition(g, 0, 0, 400);
    v->gvram[0][PC98_PLANE_B][0]  = 1;
    v->gvram[1][PC98_PLANE_R][0]  = 1;
    v->gvram[1][PC98_PLANE_R][40] = 1;

    pc98_update_layout(d);
    pc98_86box_t *saved = pc98_active;
    pc98_active         = d;
    d->raster_phase     = 4;
    d->raster_line      = 24;
    pc98_scan_tick(d); /* First active scanline, after the back porch. */
    CHECK(b->line[0][0] == makecol(0, 0, 0xff));
    pc98_video_out8(v, 0xa4, 1);
    pc98_scan_tick(d);
    pc98_scan_tick(d);
    pc98_scan_tick(d);
    pc98_scan_tick(d);
    CHECK(b->line[1][0] == makecol(0xff, 0, 0));
    CHECK(b->line[0][0] == makecol(0, 0, 0xff));
    pc98_present_frame(d);
    CHECK(b->line[0][0] == makecol(0, 0, 0xff));
    pc98_video_out8(v, 0x68, 0x0e);
    pc98_render_lines(d, 2, 3);
    CHECK(b->line[2][0] == 0 && b->line[1][0] == makecol(0xff, 0, 0));
    pc98_video_out8(v, 0x68, 0x0f);
    g->disp = 1;
    pc98_render_lines(d, 2, 3);
    CHECK(b->line[2][0] == makecol(0xff, 0, 0) && b->line[3][0] == 0);

    g->disp = 0;
    g->lr   = 2;
    pc98_video_out8(v, 0x68, 0x02);
    pc98_video_out8(v, 0x68, 0x09);
    pc98_render_lines(d, 0, 2);
    CHECK(b->line[0][0] == makecol(0xff, 0, 0) && b->line[1][0] == 0);

    g->lr = 1;
    pc98_render_lines(d, 0, 2);
    CHECK(b->line[1][0] == makecol(0xff, 0, 0));

    g->lr = 2;
    pc98_video_out8(v, 0x68, 0x02);
    pc98_video_out8(v, 0x68, 0x08);
    pc98_render_lines(d, 0, 2);
    CHECK(b->line[1][0] == makecol(0xff, 0, 0));

    pc98_active = saved;
    detach_screen();
    free_video_core(d);
}

static void
test_pic_special_fully_nested_mode(void)
{
    pic_t slave = { .icw1 = 0x11, .icw3 = 7, .icw4 = 0x01,
                    .isr = 1u << 4, .irr = (1u << 3) | (1u << 5) };
    pic_t master = { .icw1 = 0x11, .icw3 = 1u << 7, .icw4 = 0x01, .is_master = 1,
                     .isr = 1u << 7, .irr = 1u << 7, .slaves = { [7] = &slave } };

    /* A floppy interrupt outranks the FM interrupt on the slave. */
    CHECK(find_best_interrupt(&slave) == 3);
    CHECK(find_best_interrupt(&master) == -1);
    master.icw4 = 0x11;
    CHECK(find_best_interrupt(&master) == 7);

    slave.irr = 1u << 5;
    CHECK(find_best_interrupt(&slave) == -1);
    master.irr = 1u << 1;
    CHECK(find_best_interrupt(&master) == 1);

    master.irr |= 1u << 7;
    master.isr |= 1u << 1;
    CHECK(find_best_interrupt(&master) == -1);
    master.isr = 1u << 7;
    master.irr = 1u << 7;
    master.imr = 1u << 7;
    CHECK(find_best_interrupt(&master) == -1);
}

static void
test_pic_shared_edge_line(void)
{
    uint8_t holder = 0, other = 0;

    /* A source that does not hold an edge-triggered line must not withdraw another's request. */
    picintlevel(1 << 5, &holder);
    picintclevel(1 << 5, &other);
    CHECK(pic.irr & (1u << 5));
    picintclevel(1 << 5, &holder);
    CHECK(!(pic.irr & (1u << 5)));
}

static void
setup_clock_test(pc98_86box_t *d)
{
    for (unsigned i = 0; i < 2; i++) {
        upd7220_t *g = i ? &d->core.graph_gdc : &d->core.text_gdc;
        g->aw        = 40;
        g->hfp       = 4;
        g->hs        = 4;
        g->hbp       = 5;
        g->vbp       = 25;
        g->al        = 400;
        g->vfp       = 7;
        g->vs        = 8;
    }
    pc98_arm_raster(d, 1000);
}

static void
test_gdc_clock_domains(void)
{
    pc98_86box_t *d         = new_video_core();
    uint64_t      saved_tsc = tsc, saved_usec = TIMER_USEC;
    TIMER_USEC = 1ULL << 32;
    tsc        = 0;
    pc98_arm_raster(d, 1000);
    upd7220_write(&d->core.text_gdc, 1, 0x47);
    upd7220_write(&d->core.graph_gdc, 1, 0x47);
    CHECK(pc98_gdc_deadline(d, 0, 10) == 2);
    CHECK(pc98_gdc_deadline(d, 1, 10) == 4);
    bios_gdc_clock = 4;
    CHECK(pc98_gdc_deadline(d, 1, 10) == 4); /* RAM cannot change board clocks. */
    tsc = 2;
    pc98_gdc_sync(d);
    CHECK(d->core.text_gdc.cr == 0x47 && !d->core.text_gdc.busy_clocks);
    CHECK(d->core.graph_gdc.cr == 0 && d->core.graph_gdc.busy_clocks == 5);
    d->core.graph_clock_fast = 1;
    pc98_gdc_sync(d); /* Clock switch preserves the fractional phase. */
    CHECK(pc98_gdc_deadline(d, 1, 5) == 1);
    tsc++;
    pc98_gdc_sync(d);
    CHECK(d->core.graph_gdc.cr == 0x47 && !d->core.graph_gdc.busy_clocks);
    bios_gdc_clock = 0;
    pc98_video_reset(&d->core);
    CHECK(d->core.graph_clock_fast); /* CPU reset retains physical selection. */
    d->core.graph_clock_fast = 0;

    /* One second must yield identical clock counts and residual phase,
     * whether the guest polls thousands of times or makes one access. */
    pc98_86box_t *other = new_video_core();
    pc98_video_reset(&d->core);
    TIMER_USEC = 8ULL << 32;
    tsc        = 0;
    setup_clock_test(d);
    setup_clock_test(other);
    tsc = 8000000;
    pc98_gdc_sync(d);
    for (tsc = 1; tsc < 8000000; tsc += 613)
        pc98_gdc_sync(other);
    tsc = 8000000;
    pc98_gdc_sync(other);
    CHECK(d->core.text_gdc.bus_hclock == 5263150u % 106u);
    CHECK(d->core.graph_gdc.bus_hclock == 2631575u % 106u);
    CHECK(d->core.text_gdc.bus_hclock == other->core.text_gdc.bus_hclock);
    CHECK(d->core.graph_gdc.bus_line == other->core.graph_gdc.bus_line);
    CHECK(!d->gdc_clock_remainder[0] && !d->gdc_clock_remainder[1]);
    CHECK(!other->gdc_clock_remainder[0] && !other->gdc_clock_remainder[1]);

    /* Programmed porches, rather than one hardcoded blanking duration. */
    d->core.text_gdc.aw       = 80;
    d->core.text_gdc.hfp      = 8;
    d->core.text_gdc.hs       = 8;
    d->core.text_gdc.hbp      = 10;
    d->raster_clock_remainder = 0;
    uint64_t line             = 0;
    for (unsigned i = 1; i <= 4; i++)
        line += pc98_raster_phase_delay(d, i);
    CHECK(line == (uint64_t) ((uint128_t) TIMER_USEC * 848000000u / PC98_DOT_CLOCK_HZ));
    CHECK(pc98_raster_phase_delay(d, 2) < pc98_raster_phase_delay(d, 4));
    free_video_core(other);
    free_video_core(d);
    tsc        = saved_tsc;
    TIMER_USEC = saved_usec;
}

static void
test_gdc_pram_burst(void)
{
    pc98_86box_t  *d         = new_video_core();
    const uint64_t saved_tsc = tsc, saved_usec = TIMER_USEC;
    TIMER_USEC = 21ULL << 32;
    tsc        = 0;
    setup_clock_test(d);

    /* Policenauts ends a screen shake with two sets of indexed PRAM writes.
     * Both repeat the last byte. Losing the second SAD low byte leaves 0040h. */
    static const uint8_t scroll[][8] = {
        { 0x40, 0x01, 0x80, 0x18, 0, 0, 0x80, 0 },
        { 0x00, 0x00, 0x00, 0x19, 0, 0, 0x00, 0 }
    };
    for (unsigned i = 0; i < 2; i++) {
        for (unsigned j = 0; j < 9; j++) {
            unsigned addr = j < 8 ? j : 7;
            pc98_outb(0xa2, 0x70 + addr, d);
            tsc += 30;
            pc98_outb(0xa0, scroll[i][addr], d);
            tsc += 30;
        }
    }
    tsc += 2000;
    pc98_gdc_sync(d);
    upd7220_partition_t area;
    upd7220_get_graphics_partition(&d->core.graph_gdc, 0, &area);
    CHECK(area.sad == 0 && area.len == 400);

    /* The two chips can accept commands independently. Their data ports
     * share the respective command port's recovery time. */
    uint64_t start = tsc;
    uint64_t text  = pc98_gdc_deadline(d, 0, 4);
    uint64_t graph = pc98_gdc_deadline(d, 1, 4);
    pc98_outb(0xa2, 0x70, d);
    pc98_outb(0x62, 0x70, d);
    CHECK(tsc == start);
    pc98_outb(0x60, 0, d);
    CHECK(tsc == start + text);
    pc98_outb(0xa0, 0, d);
    CHECK(tsc == start + graph);

    free_video_core(d);
    tsc        = saved_tsc;
    TIMER_USEC = saved_usec;
}

static void
test_gdc_vertical_blank_status(void)
{
    pc98_86box_t *d     = new_video_core();
    pc98_86box_t *saved = pc98_active;
    pc98_active         = d;

    /* Two back porch lines, four active lines, two front porch lines and
     * two VSYNC lines. P6's VH bit selects vertical blank for the master. */
    const uint8_t sync[] = { 0x20, 0x02, 0x40, 0x00, 0x00, 0x82, 0x04, 0x08 };
    pc98_video_out8(&d->core, 0x62, 0x0e);
    for (unsigned i = 0; i < sizeof(sync); i++)
        pc98_video_out8(&d->core, 0x60, sync[i]);
    upd7220_advance(&d->core.text_gdc, 64);
    pc98_update_layout(d);

    const uint8_t status_bits = UPD7220_SR_HBLANK | UPD7220_SR_VSYNC;
    d->raster_line  = 1;
    d->raster_phase = 4;
    pc98_scan_tick(d); /* First active line. */
    CHECK((pc98_video_in8(&d->core, 0x60) & status_bits) == 0);
    pc98_scan_tick(d); /* Horizontal blank within the active picture. */
    CHECK((pc98_video_in8(&d->core, 0x60) & status_bits) == 0);
    CHECK((pc98_video_in8(&d->core, 0xa0) & status_bits) == UPD7220_SR_HBLANK);

    d->raster_line  = 5;
    d->raster_phase = 4;
    pc98_scan_tick(d); /* Start of the vertical front porch. */
    CHECK((pc98_video_in8(&d->core, 0x60) & status_bits) == UPD7220_SR_HBLANK);
    CHECK((pc98_video_in8(&d->core, 0xa0) & status_bits) == 0);

    d->raster_line  = 7;
    d->raster_phase = 4;
    pc98_scan_tick(d); /* Both vertical blank and sync are active. */
    CHECK((pc98_video_in8(&d->core, 0x60) & status_bits) == status_bits);
    CHECK((pc98_video_in8(&d->core, 0xa0) & status_bits) == UPD7220_SR_VSYNC);

    d->raster_line  = 9;
    d->raster_phase = 4;
    pc98_scan_tick(d); /* Back porch keeps blanking after VSYNC falls. */
    CHECK((pc98_video_in8(&d->core, 0x60) & status_bits) == UPD7220_SR_HBLANK);

    /* Zero vertical fields give 64 + 1024 + 64 + 32 raster lines. */
    const uint8_t maximum[] = { 0x20, 0x4e, 0x07, 0x1c, 0x09, 0x80, 0, 0 };
    pc98_video_out8(&d->core, 0x62, 0x0e);
    for (unsigned i = 0; i < sizeof(maximum); i++)
        pc98_video_out8(&d->core, 0x60, maximum[i]);
    upd7220_advance(&d->core.text_gdc, 64);
    pc98_update_layout(d);
    d->raster_line  = 1151;
    d->raster_phase = 4;
    pc98_scan_tick(d);
    CHECK((pc98_video_in8(&d->core, 0x60) & status_bits) == status_bits);
    d->raster_line  = 1183;
    d->raster_phase = 4;
    pc98_scan_tick(d);
    CHECK(d->raster_line == 0);
    CHECK((pc98_video_in8(&d->core, 0x60) & status_bits) == UPD7220_SR_HBLANK);

    pc98_active = saved;
    free_video_core(d);
}

static void
test_vram_stock_waits_and_upgrades(void)
{
    const uint64_t saved_tsc = tsc, saved_usec = TIMER_USEC;
    pc98_86box_t *d = open_video(&pc9801_video_device);
    if (!d)
        return;
    CPU           selected      = { .multi = 1.0 };
    cpu_family_t  family        = { .package = CPU_PKG_286, .internal_name = "286" };
    CPU          *saved_cpu     = cpu_s;
    cpu_family_t *saved_family  = cpu_f;
    const int     saved_machine = machine;
    cpu_s                       = &selected;
    cpu_f                       = &family;
    const struct {
        uint64_t     type;
        unsigned     mhz;
        int          model;
        pc98_model_t video_model;
        int          waits;
    } variants[] = {
        { CPU_286,    8,  0, PC98_MODEL_VX,  1 },
        { CPU_286,    10, 0, PC98_MODEL_VX,  1 },
        { CPU_286,    16, 0, PC98_MODEL_VX,  0 },
        { CPU_386SX,  8,  0, PC98_MODEL_VX,  0 },
        { CPU_386SX,  20, 0, PC98_MODEL_VX,  0 },
        { CPU_386DX,  10, 0, PC98_MODEL_VX,  0 },
        { CPU_386DX,  32, 0, PC98_MODEL_VX,  0 },
        { CPU_i486DX, 8,  0, PC98_MODEL_VX,  0 },
        { CPU_i486DX, 33, 0, PC98_MODEL_VX,  0 },
        { CPU_286,    8,  1, PC98_MODEL_BX4, 0 },
        { CPU_286,    8,  0, PC98_MODEL_BX4, 0 },
        { CPU_286,    10, 2, PC98_MODEL_VX,  0 }
    };
    for (unsigned n = 0; n < sizeof(variants) / sizeof(variants[0]); n++) {
        selected.cpu_type      = variants[n].type;
        selected.rspeed        = variants[n].mhz * 1000000u;
        machine                = variants[n].model;
        cpu_pc98_hooks_update();
        const int expect_waits = variants[n].waits;
        is286                  = 1;
        TIMER_USEC             = (uint64_t) variants[n].mhz << 32;
        tsc                    = 1000;
        d->core.model          = PC98_MODEL_VX;
        pc98_reset(d);
        d->core.model          = variants[n].video_model;
        vram_stall_clocks      = 0;
        const uint64_t start   = tsc;
        bus_writeb(0xa0000, 0x35);
        bus_writew(0xa0000, 0xa135);
        bus_writew(0xa0001, 0x4567);
        CHECK(bus_readb(0xa0001) == 0x67 && bus_readb(0xa0002) == 0x45);
        bus_writeb(0xa2000, 0xe1);
        CHECK(bus_readw(0xa2000) == 0xffe1);
        bus_writeb(0xa8000, 0x23);
        bus_writew(0xa8000, 0xa123);
        CHECK(bus_readw(0xa8000) == 0xa123);
        bus_writew(0xa8001, 0x4567);
        CHECK(bus_readw(0xa8001) == 0x4567);
        CHECK((tsc > start) == expect_waits);
        CHECK((vram_stall_clocks > 0) == expect_waits);
        CHECK(!d->core.text_gdc.host_bus_requested && !d->core.graph_gdc.host_bus_requested);

        io_out(0x7c, 0x80); /* GRCG TDW still writes parallel planes. */
        for (unsigned i = 0; i < 4; i++)
            io_out(0x7e, 0xff);
        for (unsigned i = 0; i < 512; i++)
            bus_writew(0xa8000 + 2 * i, 0);
        io_out(0x7c, 0); /* Read back each plane with the charger off. */
        CHECK(bus_readw(0xa8000) == 0xffff);
        CHECK(bus_readw(0xb0000) == 0xffff);
        CHECK(bus_readw(0xb8000) == 0xffff);
        io_out(0x6a, 1); /* The fourth plane needs 16-color mode. */
        CHECK(bus_readw(0xe0000) == 0xffff);
        bus_writew(0xe0000, 0x1234);
        CHECK(bus_readw(0xe0000) == 0x1234);
        io_out(0x6a, 0);
        io_out(0x7c, 0xc0); /* GRCG RMW retains its functional mask. */
        for (unsigned i = 0; i < 4; i++)
            io_out(0x7e, 0);
        bus_writew(0xa8000, 0x00ff);
        io_out(0x7c, 0);
        CHECK(bus_readw(0xa8000) == 0xff00);
        CHECK((tsc > start) == expect_waits);
        CHECK((vram_stall_clocks > 0) == expect_waits);
        CHECK(!d->core.text_gdc.host_bus_requested && !d->core.graph_gdc.host_bus_requested);

        io_out(0x6a, 7);
        io_out(0x6a, 5);
        io_out(0x6a, 6);
        CHECK(d->core.egc_enabled); /* CG clear still bypasses EGC. */
        bus_writew(0xa8000, 0x2345);
        CHECK(bus_readw(0xa8000) == 0x2345);
        io_out(0x7c, 0x80);
        io_outw(0x4a4, 0x0400); /* CPU-source readback. */
        bus_readw(0xa8000);
        io_out(0x7c, 0);

        io_out(0xa6, 1); /* Subsequent stock VRAM access includes page settling. */
        bus_writew(0xa8000, 0x789a);
        CHECK(io_in(0xa6) == 1 && bus_readw(0xa8000) == 0x789a);
        io_out(0xa4, 1);
        CHECK(io_in(0xa4) == 1);
        CHECK((tsc > start) == expect_waits);
        CHECK((vram_stall_clocks > 0) == expect_waits);
        CHECK(!d->core.text_gdc.host_bus_requested && !d->core.graph_gdc.host_bus_requested);

        /* Refresh/GDC arbitration adds waits only for the stock CPU. */
        upd7220_t *g = &d->core.graph_gdc;
        g->aw        = 80;
        g->hfp       = 8;
        g->hs        = 8;
        g->hbp       = 10;
        g->vbp       = 25;
        g->al        = 400;
        g->vfp       = 7;
        g->vs        = 8;
        g->mode      = 6;
        g->de        = 0;
        upd7220_set_bus_position(g, 176, 25);
        bus_readb(0xa8000);
        CHECK((tsc > start) == expect_waits);
        CHECK((vram_stall_clocks > 0) == expect_waits);
        CHECK(!d->core.text_gdc.host_bus_requested && !d->core.graph_gdc.host_bus_requested);
    }
    /* A pending stock page delay follows a valid clock change, then is
     * discarded when the CPU is replaced by an upgrade. */
    d->core.model     = PC98_MODEL_VX;
    selected.cpu_type = CPU_286;
    selected.rspeed   = 8000000;
    machine           = 0;
    cpu_pc98_hooks_update();
    TIMER_USEC        = 8ULL << 32;
    tsc               = 1000;
    pc98_reset(d);
    io_out(0xa6, 1);
    CHECK(d->vram_page_deadline == 1007);
    selected.rspeed = 10000000;
    TIMER_USEC      = 10ULL << 32;
    pc98_speed_changed(d);
    CHECK(d->vram_page_deadline == 1009);
    selected.cpu_type = CPU_386SX;
    pc98_speed_changed(d);
    CHECK(!d->vram_page_deadline);
    vram_stall_clocks = 0;
    bus_readw(0xa8000);
    CHECK(tsc == 1000 && !vram_stall_clocks);
    close_video(&pc9801_video_device, d);
    cpu_s      = saved_cpu;
    cpu_f      = saved_family;
    machine    = saved_machine;
    cpu_pc98_hooks_update();
    is286      = 0;
    tsc        = saved_tsc;
    TIMER_USEC = saved_usec;
}

static void
test_font_selection(void)
{
    const device_t *boards[] = { &pc9821ap2_video_device, &pc9821an_video_device,
                                 &pc9801bx4_video_device, &pc9821xe10_video_device };

    vx_roms = da_roms = ap2_roms = an_roms = bx4_roms = 1;
    pc9821_font_size = 0;
    CHECK(pc9801_video_device.available() && pc9801da_video_device.available());
    for (unsigned i = 0; i < sizeof(boards) / sizeof(boards[0]); i++) {
        CHECK(!boards[i]->available());
        CHECK(boards[i]->init(boards[i]) == NULL);
    }
    pc9821_font_size = PC98_FONT_DUMP_SIZE - 1;
    CHECK(!pc9821ap2_video_device.available());
    CHECK(pc9821ap2_video_device.init(&pc9821ap2_video_device) == NULL);

    pc9821_font_size = PC98_FONT_DUMP_SIZE;
    font_roms = 0; /* No VX/DA font or 24256C chips. */
    CHECK(!pc9801_video_device.available() && !pc9801da_video_device.available());
    for (unsigned i = 0; i < sizeof(boards) / sizeof(boards[0]); i++) {
        pc98_86box_t *d = open_video(boards[i]);
        CHECK(boards[i]->available());
        if (d) {
            /* Row 01h comes from the complete dump, as does Heisei at 0D5Fh. */
            CHECK(pc98_text_glyph_row(&d->core, 0x2101, 0, 0, 16) == (uint8_t) (5 * 31 + 0x18 + 0x20));
            CHECK(pc98_text_glyph_row(&d->core, 0x5f0d, 0, 1, 16) == (uint8_t) (5 * 31 + 0xaf + 0xf0));
            close_video(boards[i], d);
        }
    }
    font_roms = 1;
    vx_roms = da_roms = ap2_roms = an_roms = bx4_roms = 0;
}

static void
test_amate_firmware(void)
{
    ap2_roms = 1;
    CHECK(pc9821ap2_video_device.available());
    CHECK(!pc9821an_video_device.available());
    ap2_roms = 0;
    an_roms  = 1;
    CHECK(!pc9821ap2_video_device.available());
    CHECK(pc9821an_video_device.available());

    pc98_86box_t *d = open_video(&pc9821an_video_device);
    if (d) {
        CHECK(chipset->ipl[0x10000] == (uint8_t) (14 * 31));
        close_video(&pc9821an_video_device, d);
    }
    CHECK(!pc9821ap2_video_device.available());
    CHECK(pc9821an_video_device.available());
}

static void
test_ap2_backup_ram(void)
{
    pc98_86box_t *d = open_video(&pc9821ap2_video_device);
    if (!d)
        return;

    /* Gaiji RAM: the KAC mode arbitrates display/host but never moves the
     * host's view.  DS Vol. 10 defines glyphs in dot access (0Bh) and then
     * reads them back through INT 18h AH=14h, which runs in code access. */
    io_out(0xa1, 0x24);
    io_out(0xa3, 0x57);
    io_out(0xa5, 0x23);
    io_out(0x68, 0x0b);
    mem_writeb_phys(0xa4007, 0x3c);
    io_out(0x68, 0x0a);
    CHECK(mem_readb_phys(0xa4007) == 0x3c);
    CHECK(io_in(0xa9) == 0x3c);

    /* SDIP 8E1Eh bit 2 maps the backup RAM over the same 56xx/57xx cells. */
    d->core.cg_backup_select = true;
    CHECK(mem_readb_phys(0xa4007) == 0xff);
    io_out(0xa1, 0x20);
    io_out(0xa3, 0x56);
    CHECK(io_in(0xa9) == 0xff);
    io_out(0xa9, 0x35);
    CHECK(mem_readb_phys(0xa4007) == 0x35);
    mem_writeb_phys(0xa4027, 0x69);
    CHECK(io_in(0xa9) == 0x69);

    io_out(0xa5, 0x03);
    CHECK(io_in(0xa9) == 0xff); /* Other half of the same CG cell. */
    io_out(0xa5, 0x23);
    io_out(0xa3, 0x57);
    CHECK(io_in(0xa9) == 0xff);
    io_out(0xa9, 0x97);
    io_out(0xa3, 0x56);
    CHECK(io_in(0xa9) == 0x69);
    io_out(0x68, 0x0b); /* KAC does not leave the backup RAM. */
    CHECK(io_in(0xa9) == 0x69);
    io_out(0x68, 0x0a);

    /* Deselected: the gaiji cells are back, untouched by the backup writes. */
    d->core.cg_backup_select = false;
    io_out(0xa9, 0xa5);
    CHECK(mem_readb_phys(0xa4007) == 0xa5);
    io_out(0xa1, 0x24);
    io_out(0xa3, 0x57);
    CHECK(io_in(0xa9) == 0x3c);
    d->core.cg_backup_select = true;
    io_out(0xa1, 0x20);
    io_out(0xa3, 0x56);
    CHECK(io_in(0xa9) == 0x69);

    pc98_reset(d);
    d->core.cg_backup_select = true;
    io_out(0xa1, 0x20);
    io_out(0xa3, 0x57);
    io_out(0xa5, 0x23);
    CHECK(io_in(0xa9) == 0x97);
    close_video(&pc9821ap2_video_device, d);
}

static void
test_ap2_sound_bios(void)
{
    pc98_86box_t *d = open_video(&pc9821ap2_video_device);
    if (!d)
        return;

    CHECK(bus_readb(0xa3fee) == 0x08);
    io_out(0x68, 0x0d);
    bus_writeb(0xa3fee, 0x00);
    io_out(0x68, 0x0c);
    reset_video(&pc9821ap2_video_device, d);
    CHECK(bus_readb(0xa3fee) == 0x00);

    /* SETUP writes the inverted sound setting at CG 5620h, line 4. */
    CHECK(!internal_sound_enabled && !mapping_at(0xcc000));
    pc9801_video_set_cg_backup(d, 1);
    io_out(0xa1, 0x20);
    io_out(0xa3, 0x56);
    io_out(0xa5, 0x04);
    io_out(0xa9, 0xfc);
    CHECK(pc9801_video_set_cg_backup(d, 0) == 1);
    CHECK(pc9801_video_set_cg_backup(d, 0) == 0); /* only a release reports one */
    nec_pc98_update_sound_switch(chipset);
    CHECK(internal_sound_enabled && mapped(0xcc000, 0x4000));
    CHECK(bus_readb(0xcc000) == 0xc0); /* Synthetic flash at offset C000h. */

    pc9801_video_set_cg_backup(d, 1);
    io_out(0xa9, 0xfd);
    CHECK(pc9801_video_set_cg_backup(d, 0) == 1);
    CHECK(pc9801_video_set_cg_backup(d, 0) == 0); /* only a release reports one */
    nec_pc98_update_sound_switch(chipset);
    CHECK(internal_sound_enabled && !mapping_at(0xcc000));
    close_video(&pc9821ap2_video_device, d);
}

/* 043Fh selects flash banks and the EMS window through one register. */
static void
test_ap2_ems_select(void)
{
    pc98_86box_t *d = open_video(&pc9821ap2_video_device);
    if (!d)
        return;

    bus_writeb(0xb0000, 0x5a);
    io_out(0x43f, 0x22);
    CHECK(d->core.ems_selected == 1 && bus_readb(0xb0000) == 0x00);
    bus_writeb(0xb0000, 0xa5);
    CHECK(d->ems[0] == 0xa5 && bus_readb(0xb0000) == 0xa5);
    io_out(0x43f, 0xe0); /* A flash bank leaves the EMS window alone. */
    CHECK(d->core.ems_selected == 1 && chipset->flash_bank == 0);
    io_out(0x43f, 0x20);
    CHECK(d->core.ems_selected == 0 && chipset->flash_bank == 0);
    CHECK(bus_readb(0xb0000) == 0x5a && d->ems[0] == 0xa5);
    io_out(0x43f, 0x22);
    reset_video(&pc9821ap2_video_device, d);
    CHECK(d->core.ems_selected == 0);
    close_video(&pc9821ap2_video_device, d);
}

/* In 8-color mode E0000h-E7FFFh reads FFh and keeps nothing (MiSTer_PC9821
 * docs/probes/VRAM2.TXT and DMAROUTE-XE10.TXT, real PC-9821Xe10). */
static void
test_e_plane_window(const device_t *dev)
{
    pc98_86box_t *d = open_video(dev);
    if (!d)
        return;

    CHECK(mapped(0xe0000, 0x8000));
    CHECK(bus_readb(0xe0000) == 0xff && bus_readl(0xe7ffc) == 0xffffffffu);

    io_out(0x6a, 1);
    CHECK(bus_readl(0xe0000) == 0); /* the plane itself is clear */
    bus_writel(0xe0000, 0x44332211u);
    CHECK(bus_readl(0xe0000) == 0x44332211u && bus_readw(0xe0001) == 0x3322);

    io_out(0x6a, 0);
    bus_writeb(0xe0000, 0);
    bus_writew(0xe0001, 0);
    bus_writel(0xe0000, 0);
    CHECK(bus_readl(0xe0000) == 0xffffffffu && bus_readw(0xe0001) == 0xffff);
    bus_writew(0xb8000, 0x5aa5); /* the other planes stay */
    CHECK(bus_readw(0xb8000) == 0x5aa5);

    io_out(0x6a, 1);
    CHECK(bus_readl(0xe0000) == 0x44332211u);
    close_video(dev, d);
}

static void
test_ap2_pegc_mapping(void)
{
    pc98_86box_t *d = open_video(&pc9821ap2_video_device);
    if (!d)
        return;

    CHECK(!io_slots[0xfaa].in && !io_slots[0xfab].out);
    CHECK(!mapping_at(0x00f00000) && !mapping_at(0xfff00000));
    CHECK(gfx_mode == 0);

    /* Mode 2 (6Ah) reports 16- and 256-colour mode to window accelerators. */
    io_out(0x6a, 0x21);
    CHECK(gfx_mode == PC98_GFX_256COLOR);
    io_out(0x6a, 0x01);
    CHECK(gfx_mode == (PC98_GFX_16COLOR | PC98_GFX_256COLOR));
    io_out(0x6a, 0x00);
    CHECK(gfx_mode == PC98_GFX_256COLOR);
    io_out(0x6a, 0x69);
    io_out(0x6a, 0x83);
    io_out(0x6a, 0x85);
    io_out(0x09a0, 0x0a);
    CHECK((io_in(0x09a0) & 0x03u) == 0x03u);
    io_out(0x09a0, 0x0d);
    CHECK((io_in(0x09a0) & 0x03u) == 0x03u);

    bus_writeb(0x000e0100u, 0x00u);
    bus_writeb(0x000e0102u, 0x01u);
    CHECK(mapped(0x00f00000, 0x80000));
    CHECK(mapped(0xfff00000, 0x80000));

    bus_writel(0x00f00004u, 0x44332211u);
    CHECK(bus_readl(0x00f00004u) == 0x44332211u);
    CHECK(bus_readb(0xfff00004) == 0x11 && bus_readb(0xfff00007) == 0x44);

    /* Verify the palette component order on the displayed pixel. */
    bitmap_t *b = attach_screen(d);
    d->core.graph_gdc.de    = 1;
    d->core.graph_gdc.al    = 400;
    d->core.graph_gdc.pitch = 80;
    pc98_update_layout(d);
    io_out(0x68, 0x0f);
    io_out(0xa8, 0x11);
    io_out(0xaa, 0x12);
    io_out(0xac, 0x34);
    io_out(0xae, 0x56);
    pc98_render_lines(d, 0, 1);
    CHECK(b->line[0][4] == makecol(0x34, 0x12, 0x56));
    detach_screen();

    bus_writeb(0x000e0004u, 0x01u);
    bus_writeb(0x000e0006u, 0x02u);
    bus_writel(0x000a8000u, 0x88776655u);
    bus_writew(0x000b0002u, 0xaabbu);
    CHECK(bus_readl(0x00f08000) == 0x88776655u);
    CHECK(bus_readw(0xfff10002) == 0xaabb);
    CHECK(bus_readl(0x000b8000u) == 0xffffffffu);

    bus_writeb(0x000e0102u, 0x00u);
    CHECK(!mapping_at(0x00f00000) && !mapping_at(0xfff00000));
    bus_writeb(0xe0102, 1);
    CHECK(mapping_at(0x00f00000) && mapping_at(0xfff00000));
    reset_video(&pc9821ap2_video_device, d);
    CHECK(!mapping_at(0x00f00000) && !mapping_at(0xfff00000));
    io_out(0x09a0, 0x0a);
    CHECK(!(io_in(0x09a0) & 1));
    CHECK(gfx_mode == 0);
    io_out(0x6a, 0x21);
    close_video(&pc9821ap2_video_device, d);
    CHECK(gfx_mode == 0);
}

static void
test_ap2_wab(void)
{
    wab_option = 1;
    pc98_86box_t *d = open_video(&pc9821ap2_video_device);
    wab_option = 0;
    CHECK(io_slots[0xfaa].in && io_slots[0xfaa].out && io_slots[0xfab].in && io_slots[0xfab].out);
    if (!d)
        return;
    CHECK(!wab_selected && !mapping_at(0xf80000) && !wab_window_enabled && !wab_prefix);
    io_out(0xfaa, 0);
    io_out(0xfab, 0xff); /* XF98_NECS3's presence test. */
    CHECK(io_in(0xfab) == 0x12);

    io_out(0xfaa, 3);
    io_out(0xfab, 1);
    CHECK(!wab_selected && mapped(0xf80000, 0x1000));
    io_out(0xfaa, 1);
    static const uint8_t pages[] = { 0x80, 0x88, 0x90, 0x98, 0x5f };
    static const uint32_t bases[] = { 0xf80000, 0xf88000, 0xf90000, 0xf98000, 0xdf000 };
    for (unsigned i = 0; i < sizeof(pages); i++) {
        io_out(0xfab, pages[i]);
        CHECK(io_in(0xfab) == pages[i]);
        CHECK(mapped(bases[i], 0x1000));
    }

    /* ACCMXX selects one local-bus window with the same low MMIO page code. */
    io_out(0xfab, 0x80);
    io_out(0xfaa, 2);
    for (unsigned segment = 0xf0; segment <= 0xfc; segment += 4) {
        uint32_t prefix = (uint32_t) segment << 24;
        io_out(0xfab, segment);
        CHECK(io_in(0xfab) == segment);
        CHECK(wab_prefix == prefix);
        CHECK(mapped(prefix | 0xf80000, 0x1000));
    }
    io_out(0xfaa, 3);
    io_out(0xfab, 2);
    CHECK(wab_selected && !mapping_at(0xfcf80000) && !wab_window_enabled && !wab_prefix);
    io_out(0xfab, 1);
    CHECK(!wab_selected && mapped(0xfcf80000, 0x1000) && wab_prefix == 0xfc000000);

    io_out(0xfaa, 2);
    io_out(0xfab, 0);
    CHECK(wab_window_enabled && mapped(0xf80000, 0x1000) && !wab_prefix);
    io_out(0xfaa, 1);
    io_out(0xfab, 0xff);
    CHECK(!wab_window_enabled && !mapping_at(0xf80000));
    io_out(0xfab, 0x88);

    /* The built-in display keeps time while the WAB owns the output. */
    attach_screen(d);
    CHECK(pc98_present_frame(d) == 1);
    const unsigned before_resize = resize_count;
    const int      before_frames = frames;
    const uint32_t before_tick   = d->frame_no;
    io_out(0xfaa, 3);
    io_out(0xfab, 3);
    CHECK(wab_selected && mapped(0xf88000, 0x1000));
    CHECK(pc98_present_frame(d) == 0 && frames == before_frames);
    CHECK(d->frame_no == before_tick + 1);
    io_out(0xfab, 2);
    CHECK(wab_selected && !mapping_at(0xf88000));
    io_out(0xfab, 1);
    CHECK(!wab_selected && mapped(0xf88000, 0x1000));
    CHECK(pc98_present_frame(d) == 1 && frames == before_frames + 1);
    CHECK(resize_count == before_resize + 1);
    io_out(0xfab, 3);
    io_out(0xfaa, 2);
    io_out(0xfab, 0xf8);
    CHECK(wab_prefix == 0xf8000000 && mapped(0xf8f88000, 0x1000));
    reset_video(&pc9821ap2_video_device, d);
    CHECK(!wab_selected && !mapping_at(0xf8f88000) && !wab_window_enabled && !wab_prefix);
    CHECK(io_in(0xfab) == 0x12);
    detach_screen();
    close_video(&pc9821ap2_video_device, d);
    CHECK(!io_slots[0xfaa].in && !io_slots[0xfaa].out && !io_slots[0xfab].in && !io_slots[0xfab].out);
}

static void
test_undocumented_video_ports(void)
{
    pc98_86box_t *d = open_video(&pc9801bx4_video_device);
    if (!d)
        return;

    /* 0463h: A0000h-BFFFFh RAM window bank (R/W on BX4, masked bit 0 = 0). */
    CHECK(io_in(0x0463) == 0x0au);
    io_out(0x0463, 0x15u);
    CHECK(io_in(0x0463) == 0x14u);

    /* 0EAAh: detach/reattach planar & text VRAM from CPU bus. */
    CHECK(io_in(0x0eaa) == 0x00u);
    CHECK(mapping_at(0xa0000) && mapping_at(0xa8000) && mapping_at(0xe0000));
    io_out(0x0eaa, 0x01u);
    CHECK(io_in(0x0eaa) == 0x01u);
    CHECK(!mapping_at(0xa0000) && !mapping_at(0xa8000) && !mapping_at(0xe0000));
    io_out(0x0eaa, 0x00u);
    CHECK(mapping_at(0xa0000) && mapping_at(0xa8000) && mapping_at(0xe0000));

    /* 0FACh: display output relay (bits 1-0). */
    CHECK(io_in(0x0fac) == 0xfcu);
    io_out(0x0fac, 0x03u);
    CHECK(io_in(0x0fac) == 0xffu);

    /* 09A2h: DPMS HSYNC/VSYNC mask blanks display in pc98_render_lines. */
    bitmap_t *b = attach_screen(d);
    io_out(0x68, 0x0f);
    io_out(0x68, 0x07);
    text_partition(setup_text_display(d), 0, 0, 25);
    bus_writew(0xa0000, 1);
    bus_writeb(0xa2000, 0xe1);
    memset(d->core.font_rom + 0x810, 0xff, 16);
    pc98_render_lines(d, 0, 16);
    CHECK(b->line[0][0] != 0u);

    io_out(0x09a2, 0x40u);
    pc98_render_lines(d, 0, 16);
    CHECK(b->line[0][0] == 0u);
    io_out(0x09a2, 0x00u);

    detach_screen();
    close_video(&pc9801bx4_video_device, d);
}

static unsigned
map_index(const mem_mapping_t *m)
{
    for (unsigned i = 0; i < map_count; i++) {
        if (maps[i] == m)
            return i;
    }
    CHECK(!"mapping is registered");
    return 0;
}

static void
simm_row(uint8_t row, uint8_t start, uint8_t end)
{
    io_out(0x0530, row);
    io_out(0x0531, start);
    io_out(0x0530, 0x80 | row);
    io_out(0x0531, end);
}

/* BX4 DRAM rows, 0530h/0531h: cold sizing writes the last MiB of a row, and
 * the restore from CG backup RAM on the next boot the MiB after it. */
static void
test_bx4_simm(void)
{
    const uint32_t saved_mem_size = mem_size;

    mem_size        = 32768;
    ram             = calloc(1, (size_t) mem_size << 10);
    pc98_86box_t *d = open_video(&pc9801bx4_video_device);
    if (!d || !ram)
        return;
    const mem_mapping_t *map = &chipset->simm->map;

    CHECK(!ram_remaps && !map->enable);
    /* Both the rows and their direct pointers go above the PEGC frame buffer
     * and the ROM windows. */
    CHECK(map_index(&d->gvram_map[4]) < map_index(map) && map_index(&d->gvram_map[5]) < map_index(map));
    CHECK(map_index(&chipset->ipl_high_map) < map_index(map));
    CHECK(map_index(map) < map_index(&chipset->simm->exec[0]));
    CHECK(map->base == chipset->simm->fixed && map->base + map->size == PC98_SIMM_TOP);

    /* Power-on: the fixed 16 MiB wraps above itself until a row is written. */
    nec_pc98_reset_board(chipset);
    CHECK(map->enable && ram_high_mapping.size == 0x00f00000);
    ram[0x1234] = 0x5a;
    CHECK(map->read_b(0x01001234, map->priv) == 0x5a);
    CHECK(chipset->simm->exec[15].enable && chipset->simm->exec[15].exec == ram);

    simm_row(0, 0x10, 0x1f);
    CHECK(pc98_simm_is_flat(chipset) && !map->enable && !chipset->simm->exec[15].enable);
    CHECK(ram_high_mapping.enable && ram_high_mapping.base == 0x00100000 &&
          ram_high_mapping.size == (32u << 20) - 0x00100000);

    simm_row(0, 0x10, 0x20);
    simm_row(1, 0x20, 0x20);
    CHECK(pc98_simm_is_flat(chipset) && !map->enable);

    /* Rows saved for 16 MiB with 32 MiB fitted: the fixed DRAM stays mapped
     * for paging and execution. */
    simm_row(0, 0x10, 0x10);
    CHECK(!pc98_simm_is_flat(chipset) && map->enable);
    CHECK(ram_high_mapping.enable && ram_high_mapping.base == 0x00100000 &&
          ram_high_mapping.size == chipset->simm->fixed - 0x00100000);
    ram[0x01000010] = 0xa5;
    CHECK(map->read_b(0x01000010, map->priv) == 0xa5);
    CHECK(map->read_b(0x01100000, map->priv) == 0xff); /* no row decodes it */
    close_video(&pc9801bx4_video_device, d);

    mem_size = 16384;
    d        = open_video(&pc9801bx4_video_device);
    if (d) {
        nec_pc98_reset_board(chipset);
        simm_row(0, 0x10, 0x10);
        CHECK(pc98_simm_is_flat(chipset));
        close_video(&pc9801bx4_video_device, d);
    }
    free(ram);
    ram      = NULL;
    mem_size = saved_mem_size;
}

static void
test_board_memory_ports(void)
{
    pc98_86box_t *d = open_video(&pc9801da_video_device);
    if (!d)
        return;

    /* DA: 861Eh bit 5 removes 80000h-9FFFFh; there is no row controller. */
    CHECK(ram_remaps == 1 && !chipset->simm && !io_slots[0x530].in && !io_slots[0x43b].in);
    CHECK(!mapping_at(0x80000));
    nec_pc98_set_da_ram_hole(chipset, 1);
    CHECK(mapped(0x80000, 0x20000) && bus_readb(0x80000) == 0xff);
    bus_writeb(0x80000, 0x00);
    CHECK(bus_readb(0x80000) == 0xff);
    nec_pc98_set_da_ram_hole(chipset, 0);
    CHECK(!mapping_at(0x80000));
    io_out(0x0567, 0x5a);
    CHECK(io_in(0x0567) == 0x5a);
    nec_pc98_reset_board(chipset);
    CHECK(io_in(0x0567) == 0x00);
    close_video(&pc9801da_video_device, d);

    d = open_video(&pc9821ap2_video_device);
    if (!d)
        return;
    const uint32_t saved_mem_size = mem_size;
    mem_size                      = 32768;
    CHECK(ram_remaps == 2 && !chipset->simm);
    nec_pc98_reset_board(chipset);
    CHECK(io_in(0x043b) == 0x00 && hole_15m_access == (MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL));
    io_out(0x043b, 0xff);
    CHECK(io_in(0x043b) == 0x04 && hole_15m_access == (MEM_READ_INTERNAL | MEM_WRITE_INTERNAL));
    nec_pc98_set_da_ram_hole(chipset, 1); /* DA only */
    CHECK(!mapping_at(0x80000));
    close_video(&pc9821ap2_video_device, d);
    mem_size = saved_mem_size;
}

/* The BX4 and the Xe10 are one board: both have the GD5430, unless a C-bus
 * accelerator replaces it. */
static void
test_onboard_gd5430(void)
{
    static const device_t *const boards[] = { &pc9801bx4_video_device, &pc9821xe10_video_device };

    for (unsigned b = 0; b < 2; b++) {
        for (unsigned n = 0; n < 4; n++) {
            gd5430_option    = n & 1;
            pc98_wab_enabled = n >> 1;
            gd5430_added     = 0;
            pc98_86box_t *d = open_video(boards[b]);
            CHECK(gd5430_added == (n == 1));
            if (d)
                close_video(boards[b], d);
        }
        CHECK(boards[b]->config == pc9801bx4_video_device.config);
    }
    gd5430_option    = 0;
    pc98_wab_enabled = 0;
}

int
main(void)
{
    update_pending = test_update_pending;
    pic.icw1       = 0x11; /* Actual edge-PIC IRR and acknowledge behavior. */
    pic.imr        = 0xff; /* A request still latches while masked during POST. */
    pic_set_irq_callback(irq_notification, NULL);
    CHECK(!pc9801_video_device.available());
    CHECK(!pc9801bx4_video_device.available());
    CHECK(pc9801vx_chipset_device.init(&pc9801vx_chipset_device) == NULL);
    vx_roms = 1;
    CHECK(pc9801_video_device.available());
    CHECK(!pc9801bx4_video_device.available()); /* VX ROMs cannot satisfy BX4. */
    font_roms = 0;
    CHECK(!pc9801_video_device.available());
    CHECK(pc9801_video_device.init(&pc9801_video_device) == NULL);
    font_roms = 1;
    test_microcode_config();
    test_model(&pc9801_video_device, 2, 3);
    is386        = 1;
    cpu_16bitbus = 0;
    test_model(&pc9801da_video_device, 3, 3);
    onboard_sound = 0;
    pc98_86box_t *da = open_video(&pc9801da_video_device);
    if (da) {
        CHECK(bus_readb(0xa3fee) == 0x00);
        close_video(&pc9801da_video_device, da);
    }
    onboard_sound = 1;
    cpu_16bitbus = 1;
    is386        = 0;
    bx4_roms = 1;
    CHECK(pc9801bx4_video_device.available());
    test_model(&pc9801bx4_video_device, 3, 14);
    test_e_plane_window(&pc9801_video_device);
    test_e_plane_window(&pc9801da_video_device);
    test_e_plane_window(&pc9821ap2_video_device);
    test_e_plane_window(&pc9801bx4_video_device);
    test_ide_bios_window();
    test_text_glyph_halves();
    test_cg_display_fetch();
    test_text_partitions();
    test_raster_page_switch();
    test_pic_special_fully_nested_mode();
    test_pic_shared_edge_line();
    test_gdc_clock_domains();
    test_gdc_pram_burst();
    test_gdc_vertical_blank_status();
    test_vram_stock_waits_and_upgrades();
    test_font_selection();
    test_amate_firmware();
    test_ap2_backup_ram();
    test_ap2_sound_bios();
    test_ap2_ems_select();
    test_ap2_pegc_mapping();
    test_ap2_wab();
    test_undocumented_video_ports();
    test_onboard_gd5430();
    ram_remaps = 0;
    test_bx4_simm();
    test_board_memory_ports();

    /* A hard reset recreates the generic RAM map before chipset init. */
    const uint32_t installed = mem_size;
    const int remaps = ram_remaps;
    for (int i = 0; i < 2; i++) {
        da_clock = i ? 16 : 8;
        ram_high_mapping.enable = 1;
        pc98_86box_t *da = open_video(&pc9801da_video_device);
        CHECK(!!ram_high_mapping.enable == i && ram_remaps == remaps + i);
        reset_video(&pc9801da_video_device, da);
        nec_pc98_reset_board(chipset);
        CHECK(!!ram_high_mapping.enable == i && ram_remaps == remaps + i);
        CHECK(mem_size == installed);
        close_video(&pc9801da_video_device, da);
    }
    da_clock = 20;
    printf("PC-98 video mappings and rendering: %u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}

int             machine;
const machine_t machines[] = {
    { .internal_name = "pc9801vx",  .bus_flags = MACHINE_PC98 },
    { .internal_name = "pc9801bx4", .bus_flags = MACHINE_PC98 },
    { .internal_name = "ibmat",     .bus_flags = MACHINE_AT   }
};

int
machine_has_bus(int m, uintptr_t bus_flags)
{
    return machines[m].bus_flags & bus_flags;
}

int
machine_at_tandy_vis_init(const machine_t *model)
{
    (void) model;
    abort();
}

CPU          *cpu_s;
cpu_family_t *cpu_f;
