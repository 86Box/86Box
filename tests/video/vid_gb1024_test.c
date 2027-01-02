/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests of the Hercules Graphics Station GB1024: the GSP
 *          address decode, the memory probes the Hercules software runs,
 *          the 46E8h/102h VGA enable, the BIOS board set-up, the Bt473,
 *          the clocks, the VRAM the VGA and the GSP share, the line
 *          renderer and the bus time of the host port.
 *
 *          The board and the RAMDAC are included as C, for their private
 *          functions; the svga, VGA and TMS34010 code is linked as it is.
 *          Memory and I/O handlers go to a small bus model here, so a
 *          test reaches the card the way the CPU does.
 *
 *          With --plain-vga, the 46E8h/102h and shared-VRAM rows run
 *          against the stock IBM VGA instead; they are expected to fail.
 *
 *          Rows 1-10 run the card as configured by default, with no
 *          memory option; rows 11-14 run it with the 2 MB DRAM option;
 *          rows 15-26 run it again with no memory option; row 27 sets
 *          the option itself; rows 28-32 run with no memory option.
 *
 * Authors: skiretic
 *
 *          Copyright 2026 skiretic.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Every free() the board makes is recorded, so a test can tell that close
   released the board's arrays. */
#define MAX_FREES 64

static void *freed[MAX_FREES];
static int   n_freed;

static void
tracked_free(void *p)
{
    if (p && (n_freed < MAX_FREES))
        freed[n_freed++] = p;
    free(p);
}

static int
was_freed(const void *p)
{
    for (int i = 0; i < n_freed; i++) {
        if (freed[i] == p)
            return 1;
    }
    return 0;
}

#define free(p) tracked_free(p)
#include "../../src/video/vid_gb1024.c"
#undef free
#include "../../src/video/ramdac/vid_ramdac_bt473.c"

/* ------------------------------------------------------------------------
   Host services the card calls
   ------------------------------------------------------------------------ */

static monitor_t test_monitor;
monitor_t *video_monitor_pending = &test_monitor;
monitor_t *video_primary_monitor = &test_monitor;
uint64_t  tsc;
double    cpuclock = 33333333.0;
uint64_t  TIMER_USEC;
int       frames;
int       machine;
int       ibm8514_active;
uint64_t  VGACONST1;
uint64_t  VGACONST2;
cpu_state_t cpu_state;
uint8_t   edatlookup[4][4];
int       enable_overscan;
int       disable_doubling;
int       suppress_overscan;
double    isa_timing;
double    bus_timing;
double    pci_timing;
int       is386;
dbcs_font_t *fontdatksc5601;
dbcs_font_t *fontdatksc5601_user;
int       xga_active;
vga_window_t vga_window;
int       vid_cga_contrast;
int       video_grayscale;
int       video_graytype;
uint32_t *video_6to8;
uint32_t *video_8togs;
uint32_t *video_8to32;
uint32_t *video_15to32;
uint32_t *video_16to32;
const machine_t machines[] = { { .bus_flags = MACHINE_AT } };

static int blits;

void pclog(const char *fmt, ...) { (void) fmt; }
void pclog_ex(const char *fmt, va_list ap) { (void) fmt; (void) ap; }
void fatal(const char *fmt, ...) { (void) fmt; abort(); }

/* Enabled timers, as the timer list would hold them. */
#define MAX_TIMERS 32

static pc_timer_t *live_timers[MAX_TIMERS];

static void
timer_list_set(pc_timer_t *timer, int on)
{
    int slot = -1;

    for (int i = 0; i < MAX_TIMERS; i++) {
        if (live_timers[i] == timer) {
            if (!on)
                live_timers[i] = NULL;
            return;
        }
        if (!live_timers[i] && (slot < 0))
            slot = i;
    }
    if (on && (slot >= 0))
        live_timers[slot] = timer;
}

void timer_enable(pc_timer_t *timer) { timer->flags |= TIMER_ENABLED; timer_list_set(timer, 1); }
void timer_disable(pc_timer_t *timer) { timer->flags &= ~TIMER_ENABLED; timer_list_set(timer, 0); }
void timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start_timer)
{
    timer->callback = callback;
    timer->priv     = priv;
    timer->flags    = 0;
    if (start_timer)
        timer_enable(timer);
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
void video_wait_for_buffer_monitor(monitor_t *monitor) { (void) monitor; }
void video_blit_memtoscreen_monitor(int x, int y, int w, int h, monitor_t *monitor) { (void) x; (void) y; (void) w; (void) h; (void) monitor; blits++; }
uint8_t video_force_resize_get_monitor(monitor_t *monitor) { (void) monitor; return 0; }
void video_force_resize_set_monitor(uint8_t res, monitor_t *monitor) { (void) res; (void) monitor; }
void set_screen_size_monitor(int x, int y, monitor_t *monitor) { (void) x; (void) y; (void) monitor; }
void video_lightpen_hsync(monitor_t *monitor) { (void) monitor; }
void video_lightpen_vsync(monitor_t *monitor) { (void) monitor; }
void video_lightpen_check_trigger_strobe(int x_offset, int y, int x_offset_from_hsync, int firstline, double pix_clock, monitor_t *monitor)
{
    (void) x_offset; (void) y; (void) x_offset_from_hsync; (void) firstline; (void) pix_clock; (void) monitor;
}
int machine_has_bus(int m, uintptr_t bus_flags) { (void) m; return !!(machines[0].bus_flags & bus_flags); }
void mem_debug_add(uint8_t (*read_b)(uint32_t addr, void *priv), void (*write_b)(uint32_t addr, uint8_t val, void *priv), mem_debug_ptr_t debug_ptr)
{
    (void) read_b; (void) write_b; (void) debug_ptr;
}

/* The 8514/A and XGA are never attached here; svga calls the XGA test
   hooks on every legacy-window access, which do nothing without one. */
void ibm8514_set_poll(svga_t *svga) { (void) svga; abort(); }
void ibm8514_recalctimings(svga_t *svga) { (void) svga; abort(); }
void ibm8514_output_recalctimings(svga_t *svga) { (void) svga; abort(); }
void ibm8514_redraw(svga_t *svga) { (void) svga; abort(); }
void xga_write_test(uint32_t addr, uint8_t val, void *priv) { (void) addr; (void) val; (void) priv; }
uint8_t xga_read_test(uint32_t addr, void *priv) { (void) addr; (void) priv; return 0xff; }
void xga_set_poll(svga_t *svga) { (void) svga; abort(); }
void xga_recalctimings(svga_t *svga) { (void) svga; abort(); }

const char *machine_get_internal_name(void) { return "test"; }
int rom_present(const char *fn) { (void) fn; return 1; }
void picint_common(uint16_t num, int level, int set, uint8_t *irq_state) { (void) num; (void) level; (void) set; (void) irq_state; }

void *device_add(const device_t *dev) { return dev->init(dev); }

/* The card's "memory" setting: 0 = plain GB1024, 2 = the 2 MB DRAM
   option. */
static int cfg_memory;

int
device_get_config_int(const char *name)
{
    if (!strcmp(name, "memory"))
        return cfg_memory;
    abort();
}

int
rom_init(rom_t *rom, const char *fn, uint32_t address, int size, int mask, int file_offset, uint32_t flags)
{
    (void) fn; (void) address; (void) mask; (void) file_offset; (void) flags;
    rom->rom = malloc(size);
    memset(rom->rom, 0xff, size);
    rom->sz = size;
    return 0;
}

/* ------------------------------------------------------------------------
   Bus model
   ------------------------------------------------------------------------ */

#define MAX_MAPPINGS 16

static mem_mapping_t *mappings[MAX_MAPPINGS];
static int            n_mappings;

typedef struct io_entry_t {
    uint8_t (*inb)(uint16_t port, void *priv);
    void (*outb)(uint16_t port, uint8_t val, void *priv);
    void *priv;
} io_entry_t;

/* Like src/io.c: several handlers may share a port, all of them see a
   write, reads are ANDed, and a remove takes out only the identical
   handler. */
#define IO_CHAIN 4

static io_entry_t io_table[0x10000][IO_CHAIN];
static int        io_overflow;

void
mem_mapping_add(mem_mapping_t *map, uint32_t base, uint32_t size,
                uint8_t (*read_b)(uint32_t addr, void *priv), uint16_t (*read_w)(uint32_t addr, void *priv), uint32_t (*read_l)(uint32_t addr, void *priv),
                void (*write_b)(uint32_t addr, uint8_t val, void *priv), void (*write_w)(uint32_t addr, uint16_t val, void *priv), void (*write_l)(uint32_t addr, uint32_t val, void *priv),
                uint8_t *exec, uint32_t flags, void *priv)
{
    map->base    = base;
    map->size    = size;
    map->read_b  = read_b;
    map->read_w  = read_w;
    map->read_l  = read_l;
    map->write_b = write_b;
    map->write_w = write_w;
    map->write_l = write_l;
    map->exec    = exec;
    map->flags   = flags;
    map->priv    = priv;
    map->enable  = 1;
    if (n_mappings < MAX_MAPPINGS)
        mappings[n_mappings++] = map;
}

void mem_mapping_enable(mem_mapping_t *map) { map->enable = 1; }
void mem_mapping_disable(mem_mapping_t *map) { map->enable = 0; }
void mem_mapping_set_handler(mem_mapping_t *map,
                             uint8_t (*read_b)(uint32_t addr, void *priv), uint16_t (*read_w)(uint32_t addr, void *priv), uint32_t (*read_l)(uint32_t addr, void *priv),
                             void (*write_b)(uint32_t addr, uint8_t val, void *priv), void (*write_w)(uint32_t addr, uint16_t val, void *priv), void (*write_l)(uint32_t addr, uint32_t val, void *priv))
{
    map->read_b  = read_b;
    map->read_w  = read_w;
    map->read_l  = read_l;
    map->write_b = write_b;
    map->write_w = write_w;
    map->write_l = write_l;
}
/* As in mem.c, moving a mapping also enables it. */
void mem_mapping_set_addr(mem_mapping_t *map, uint32_t base, uint32_t size) { map->base = base; map->size = size; map->enable = 1; }
void mem_mapping_set_p(mem_mapping_t *map, void *priv) { map->priv = priv; }

void
io_sethandler(uint16_t base, uint16_t size,
              uint8_t (*inb)(uint16_t port, void *priv), uint16_t (*inw)(uint16_t port, void *priv), uint32_t (*inl)(uint16_t port, void *priv),
              void (*outb)(uint16_t port, uint8_t val, void *priv), void (*outw)(uint16_t port, uint16_t val, void *priv), void (*outl)(uint16_t port, uint32_t val, void *priv),
              void *priv)
{
    (void) inw; (void) inl; (void) outw; (void) outl;
    for (int p = base; p < base + size; p++) {
        int i;

        for (i = 0; i < IO_CHAIN; i++) {
            if (!io_table[p][i].inb && !io_table[p][i].outb) {
                io_table[p][i].inb  = inb;
                io_table[p][i].outb = outb;
                io_table[p][i].priv = priv;
                break;
            }
        }
        if (i == IO_CHAIN)
            io_overflow++;
    }
}

void
io_removehandler(uint16_t base, uint16_t size,
                 uint8_t (*inb)(uint16_t port, void *priv), uint16_t (*inw)(uint16_t port, void *priv), uint32_t (*inl)(uint16_t port, void *priv),
                 void (*outb)(uint16_t port, uint8_t val, void *priv), void (*outw)(uint16_t port, uint16_t val, void *priv), void (*outl)(uint16_t port, uint32_t val, void *priv),
                 void *priv)
{
    (void) inw; (void) inl; (void) outw; (void) outl;
    for (int p = base; p < base + size; p++) {
        for (int i = 0; i < IO_CHAIN; i++) {
            if ((io_table[p][i].inb == inb) && (io_table[p][i].outb == outb) && (io_table[p][i].priv == priv)) {
                memset(&io_table[p][i], 0, sizeof(io_entry_t));
                break;
            }
        }
    }
}

static mem_mapping_t *
bus_find(uint32_t addr)
{
    for (int i = n_mappings - 1; i >= 0; i--) {
        mem_mapping_t *m = mappings[i];
        if (m->enable && (addr >= m->base) && (addr < (m->base + m->size)))
            return m;
    }
    return NULL;
}

static void
bus_writeb(uint32_t addr, uint8_t val)
{
    mem_mapping_t *m = bus_find(addr);

    if (m && m->write_b)
        m->write_b(addr, val, m->priv);
}

static uint8_t
bus_readb(uint32_t addr)
{
    mem_mapping_t *m = bus_find(addr);

    if (m && m->read_b)
        return m->read_b(addr, m->priv);
    return 0xff;
}

static void
bus_writew(uint32_t addr, uint16_t val)
{
    mem_mapping_t *m = bus_find(addr);

    if (m && m->write_w)
        m->write_w(addr, val, m->priv);
    else {
        bus_writeb(addr, val & 0xff);
        bus_writeb(addr + 1, val >> 8);
    }
}

static uint16_t
bus_readw(uint32_t addr)
{
    mem_mapping_t *m = bus_find(addr);

    if (m && m->read_w)
        return m->read_w(addr, m->priv);
    return bus_readb(addr) | (bus_readb(addr + 1) << 8);
}

static void
bus_outb(uint16_t port, uint8_t val)
{
    for (int i = 0; i < IO_CHAIN; i++) {
        if (io_table[port][i].outb)
            io_table[port][i].outb(port, val, io_table[port][i].priv);
    }
}

/* A word OUT with no word handler is two byte OUTs, as on the ISA bus. */
static void
bus_outw(uint16_t port, uint16_t val)
{
    bus_outb(port, val & 0xff);
    bus_outb(port + 1, val >> 8);
}

static uint8_t
bus_inb(uint16_t port)
{
    uint8_t ret = 0xff;

    for (int i = 0; i < IO_CHAIN; i++) {
        if (io_table[port][i].inb)
            ret &= io_table[port][i].inb(port, io_table[port][i].priv);
    }
    return ret;
}

/* Handlers live on a port. */
static int
io_count(uint16_t port)
{
    int n = 0;

    for (int i = 0; i < IO_CHAIN; i++)
        n += (io_table[port][i].inb != NULL) || (io_table[port][i].outb != NULL);
    return n;
}

static int
vga_io_present(void)
{
    return io_count(0x3c4) || io_count(0x3d4) || io_count(0x3b4);
}

/* ------------------------------------------------------------------------
   Card under test
   ------------------------------------------------------------------------ */

static int       plain_vga;
static void     *card;
static gb1024_t *gb;
static bitmap_t  screen;

static void
card_reset(void)
{
    if (card) {
        if (plain_vga)
            vga_device.close(card);
        else
            gb1024_device.close(card);
    }
    n_mappings = 0;
    memset(live_timers, 0, sizeof(live_timers));
    memset(io_table, 0, sizeof(io_table));
    io_overflow = 0;
    if (plain_vga) {
        card = vga_device.init(&vga_device);
        gb   = NULL;
    } else {
        card = gb1024_device.init(&gb1024_device);
        gb   = (gb1024_t *) card;
    }
}

/* The board's VRAM array, NULL for a card without one. */
static uint8_t *
card_vram(void)
{
    return gb ? gb->vram : NULL;
}

/* The board's DRAM array, NULL when the option is not fitted. */
static uint8_t *
card_dram(void)
{
    return gb ? gb->dram : NULL;
}

static uint16_t
card_gsp_read(uint32_t bitaddr)
{
    return gb ? tms34010_read_word(gb->gsp, bitaddr) : 0xffff;
}

static void
host_adr(uint32_t a)
{
    bus_writew(0xc7e00, a & 0xffff);
    bus_writew(0xc7f00, a >> 16);
}

static void
host_poke(uint32_t a, uint16_t v)
{
    host_adr(a);
    bus_writew(0xc7000, v);
}

static uint16_t
host_peek(uint32_t a)
{
    host_adr(a);
    return bus_readw(0xc7000);
}

/* The BIOS POST sequence that turns the 82706 on. */
static void
vga_on(void)
{
    bus_outw(0x46e8, 0x0016);
    bus_outw(0x0102, 0x0001);
    bus_outw(0x46e8, 0x000e);
}

/* The 82706 dot clock its Miscellaneous Output bits 3-2 select: OS3, OS2,
   or EXTCLK, taken as unwired (I706 p. 4-621 / PDF 4, pins 50-52). */
static uint32_t
vga_hz(void)
{
    static const uint32_t hz[4] = { 25175000, 28322000, 0, 0 };

    return hz[(gb->vga.svga.miscout >> 2) & 3];
}

/* ------------------------------------------------------------------------
   Checks
   ------------------------------------------------------------------------ */

static int pass_count;
static int fail_count;
static int row_fail;

#define CHECK(cond, ...)                                     \
    do {                                                     \
        if (cond)                                            \
            pass_count++;                                    \
        else {                                               \
            fprintf(stderr, "  FAIL %s:%d: ", __FILE__, __LINE__); \
            fprintf(stderr, __VA_ARGS__);                    \
            fputc('\n', stderr);                             \
            fail_count++;                                    \
            row_fail++;                                      \
        }                                                    \
    } while (0)

static int rows_run;
static int rows_failed;

static void
row(const char *name, void (*fn)(void))
{
    int p0 = pass_count;

    row_fail = 0;
    card_reset();
    fn();
    CHECK(io_overflow == 0, "I/O handler chain overflow");
    rows_run++;
    if (row_fail)
        rows_failed++;
    printf("%-44s %s (%d checks passed, %d failed)\n", name, row_fail ? "FAIL" : "PASS", pass_count - p0, row_fail);
}

/* Row 1: GSP address decode. */
static void
row1_decode(void)
{
    uint8_t *v = gb->vram;
    uint32_t sum;

    gb1024_gsp_write(gb, 0x00000000 >> 4, 0x1234, 0xffff);
    CHECK((v[0] == 0x34) && (v[1] == 0x12), "0 -> VRAM 0");
    gb1024_gsp_write(gb, 0x007ffff0 >> 4, 0xbeef, 0xffff);
    CHECK((v[0xffffe] == 0xef) && (v[0xfffff] == 0xbe), "7FFFF0 -> VRAM FFFFE");
    gb1024_gsp_write(gb, 0x07800000 >> 4, 0x5a5a, 0xffff);
    CHECK((v[0] == 0x5a) && (v[1] == 0x5a), "07800000 -> VRAM 0");
    /* Outside the core's VRAM window: the core hands it to the board. */
    tms34010_write_word(gb->gsp, 0xfffffee0, 0xa080);
    CHECK((v[0xfffdc] == 0x80) && (v[0xfffdd] == 0xa0), "FFFFFEE0 -> VRAM FFFDC");
    CHECK(tms34010_read_word(gb->gsp, 0x007ffee0) == 0xa080, "NMI vector visible at 007FFEE0");

    sum = 0;
    for (int i = 0; i < GB1024_VRAM_SIZE; i++)
        sum += v[i];
    gb1024_gsp_write(gb, 0x00800000 >> 4, 0x1111, 0xffff);
    gb1024_gsp_write(gb, 0x06000040 >> 4, 0x2222, 0xffff);
    gb1024_gsp_write(gb, 0x07000000 >> 4, 0x3333, 0xffff);
    for (int i = 0; i < GB1024_VRAM_SIZE; i++)
        sum -= v[i];
    CHECK(sum == 0, "undriven writes leave VRAM alone");
    CHECK(gb1024_gsp_read(gb, 0x00800000 >> 4) == 0xffff, "00800000 undriven");
    CHECK(gb1024_gsp_read(gb, 0x06000040 >> 4) == 0xffff, "06000040 undriven");
    CHECK(gb1024_gsp_read(gb, 0x07000000 >> 4) == 0xffff, "07000000 undriven");

    gb1024_gsp_write(gb, 0x06000000 >> 4, 0x0005, 0xffff);
    CHECK(gb->vga.svga.dac_addr == 5, "06000000 = RS 0 (address)");
    gb1024_gsp_write(gb, 0x06000010 >> 4, 0x0001, 0xffff);
    gb1024_gsp_write(gb, 0x06000010 >> 4, 0x0002, 0xffff);
    gb1024_gsp_write(gb, 0x06000010 >> 4, 0x0003, 0xffff);
    CHECK((gb->vga.svga.vgapal[5].r == 0x04) && (gb->vga.svga.vgapal[5].g == 0x08) && (gb->vga.svga.vgapal[5].b == 0x0c), "06000010 = RS 1 (palette, 6-bit data in the MSBs)");
    gb1024_gsp_write(gb, 0x06000020 >> 4, 0x007f, 0xffff);
    CHECK(gb->vga.svga.dac_mask == 0x7f, "06000020 = RS 2 (read mask)");
    CHECK(gb1024_gsp_read(gb, 0x06000030 >> 4) == 0xff06, "06000030 = RS 3 (address read, undriven high byte)");

    gb1024_gsp_write(gb, 0x060000c0 >> 4, 0x00fb, 0xffff);
    CHECK(gb->clk_latch == 0x0b, "C0 stores 4 bits");
    CHECK(gb1024_gsp_read(gb, 0x060001c0 >> 4) == 0xfffb, "C0 read-back at 1C0, 4 bits");
    CHECK(gb1024_gsp_read(gb, 0x060000c0 >> 4) == 0xffff, "C0 write address does not read");
    gb1024_gsp_write(gb, 0x060000e0 >> 4, 0x00ef, 0xffff);
    CHECK(gb->pix_latch == 0x0f, "E0 stores 5 bits");
    CHECK(gb1024_gsp_read(gb, 0x060001e0 >> 4) == 0xffef, "E0 read-back at 1E0, 5 bits");
}

/* Row 2: the memory probes, replayed through the host port. */
static void
row2_probes(void)
{
    int miss;

    /* STATION: 100h words 7A65h + k * 31Dh at 07000000h, read back. */
    bus_writew(0xc7d00, 0xd800);
    host_adr(0x07000000);
    for (int k = 0; k < 0x100; k++)
        bus_writew(0xc7000, 0x7a65 + k * 0x31d);
    host_adr(0x07000000);
    miss = 0;
    for (int k = 0; k < 0x100; k++)
        miss += bus_readw(0xc7000) != (uint16_t) (0x7a65 + k * 0x31d);
    CHECK(miss > 0, "STATION probe: no SIMM memory");

    /* TEST: REP STOSW 10 x 1234h over C000:7000-7012, REPE SCASW back. */
    host_adr(0x07000000);
    for (int k = 0; k < 10; k++)
        bus_writew(0xc7000 + (k << 1), 0x1234);
    host_adr(0x07000000);
    miss = 0;
    for (int k = 0; k < 10; k++)
        miss += bus_readw(0xc7000 + (k << 1)) != 0x1234;
    CHECK(miss > 0, "TEST probe: no SIMM memory");

    /* TIGACD: 64 words F0F0h + 113h * n. */
    host_adr(0x07000000);
    for (int n = 0; n < 64; n++)
        bus_writew(0xc7000, 0xf0f0 + n * 0x113);
    bus_writew(0xc7d00, 0xc000);
    bus_writew(0xc7d00, 0xd800);
    host_adr(0x07000000);
    miss = 0;
    for (int n = 0; n < 64; n++)
        miss += bus_readw(0xc7000) != (uint16_t) (0xf0f0 + n * 0x113);
    CHECK(miss > 0, "TIGACD probe: no DRAM option");

    /* TEST address test: a unique word at every word address of the 1 MB,
       through both copies. */
    for (int base = 0; base < 2; base++) {
        uint32_t start = base ? 0x07800000 : 0x00000000;

        host_adr(start);
        for (uint32_t w = 0; w < (GB1024_VRAM_SIZE >> 1); w++)
            bus_writew(0xc7000, (w * 0x9e37) ^ (w >> 7) ^ base);
        host_adr(start);
        miss = 0;
        for (uint32_t w = 0; w < (GB1024_VRAM_SIZE >> 1); w++)
            miss += bus_readw(0xc7000) != (uint16_t) ((w * 0x9e37) ^ (w >> 7) ^ base);
        CHECK(miss == 0, "address test at %08X: %d mismatches", start, miss);
    }
}

/* Row 3: 46E8h and 102h. Runs against the plain VGA too. */
static void
row3_46e8(void)
{
    mem_mapping_t *m;

    CHECK(!vga_io_present(), "reset: VGA I/O off");
    m = bus_find(0xa0000);
    CHECK(!gb || (m == &gb->fast_mapping), "reset: A0000 is the host data port");

    vga_on();
    CHECK(vga_io_present(), "16, 102 <- 1, 0E: VGA I/O on");
    m = bus_find(0xa0000);
    CHECK(gb && (m == &gb->vga.svga.mapping), "16, 102 <- 1, 0E: A0000 is the VGA");

    /* A 102h write outside setup is ignored. */
    bus_outw(0x0102, 0x0000);
    CHECK(vga_io_present(), "102 write outside setup ignored");

    bus_outw(0x46e8, 0x0006);
    CHECK(!vga_io_present(), "06: VGA I/O off");
    CHECK(gb && (bus_find(0xa0000) == &gb->fast_mapping), "06: A0000 is the host data port");
    /* The BIOS other-CRTC probe: CRTC index 0Fh at 3D4h, read back. */
    bus_outb(0x3d4, 0x0f);
    CHECK(bus_inb(0x3d4) == 0xff, "06: 3D4 answers nothing");
    bus_outw(0x46e8, 0x000e);
    CHECK(vga_io_present(), "0E: VGA back");
    bus_outw(0x46e8, 0x0000);
    CHECK(!vga_io_present() && gb && (bus_find(0xa0000) == &gb->fast_mapping), "00: VGA off, A0000 host data");

    /* Mono addressing (Misc 3C2h bit 0 = 0, BIOS mode 7) must not leave a
       3Bxh handler that outlives VGAEN. */
    bus_outw(0x46e8, 0x000e);
    bus_outb(0x3c2, 0xa6);
    CHECK(io_count(0x3b4) == 1, "mono: one 3B4 handler (%d)", io_count(0x3b4));
    bus_outb(0x3b4, 0x0f);
    bus_outb(0x3b5, 0x5a);
    CHECK(bus_inb(0x3b5) == 0x5a, "mono: 3B5 answers while VGA is on");
    bus_outw(0x46e8, 0x0006);
    CHECK(io_count(0x3b4) == 0, "mono, 06: no 3B4 handler left (%d)", io_count(0x3b4));
    CHECK(bus_inb(0x3b5) == 0xff, "mono, 06: 3B5 answers nothing");
    bus_outw(0x46e8, 0x000e);
    bus_outb(0x3c2, 0x63);
    bus_outw(0x46e8, 0x0000);

    /* C7000h answers in every state. */
    for (int s = 0; s < 4; s++) {
        static const uint16_t vals[4] = { 0x0000, 0x0006, 0x000e, 0x0016 };

        bus_outw(0x46e8, vals[s]);
        host_poke(0x00001000, 0x4321 + s);
        CHECK(host_peek(0x00001000) == 0x4321 + s, "46E8 %02X: C7000 works", vals[s]);
    }

    /* The A0000 window ignores the offset: each access is HSTDATA. */
    bus_outw(0x46e8, 0x0006);
    bus_writew(0xc7d00, 0xd800);
    host_adr(0x00002000);
    bus_writew(0xa0000, 0x1111);
    bus_writew(0xa1234, 0x2222);
    CHECK(card_vram() && (card_vram()[0x400] == 0x11) && (card_vram()[0x402] == 0x22), "A0000 offset ignored");
}

/* Row 4: the BIOS POST board set-up, as the ROM writes it. */
static void
row4_post(void)
{
    uint8_t mask;

    bus_outw(0x46e8, 0x0016);
    bus_outw(0x0102, 0x0001);
    bus_outw(0x46e8, 0x000e);
    bus_outb(0x0094, 0x20);
    bus_writew(0xc7d00, 0xc000);
    bus_writew(0xc7e00, 0x00b0);
    bus_writew(0xc7f00, 0xc000);
    bus_writew(0xc7000, 0x0004);
    bus_writew(0xc7e00, 0x00e0);
    bus_writew(0xc7f00, 0x0600);
    bus_writew(0xc7000, 0x0000);
    bus_writew(0xc7e00, 0x00c0);
    bus_writew(0xc7f00, 0x0600);
    bus_writew(0xc7000, 0x000a);
    mask = gb->vga.svga.dac_mask;
    bus_outb(0x03c6, 0x4b);
    bus_writew(0xc7e00, 0x00c0);
    bus_writew(0xc7f00, 0x0600);
    bus_writew(0xc7000, 0x0002);
    bus_writew(0xc7e00, 0x0000);
    bus_writew(0xc7f00, 0x0000);

    CHECK(bus_readw(0xc7d00) == 0xc000, "HSTCTL C000 (%04X)", bus_readw(0xc7d00));
    CHECK(gb->gsp->ioregs[TMS34010_CONTROL] == 0x0004, "CONTROL 0004");
    CHECK(gb->pix_latch == 0x00, "E0 0");
    CHECK(gb->clk_latch == 0x02, "C0 2");
    CHECK(bt473_ramdac_get_command(gb->ramdac) == 0x4b, "Bt473 command 4B");
    CHECK(gb->vga.svga.dac_mask == mask, "3C6 write while RS2 = 1 left the read mask alone");
    CHECK((bus_readw(0xc7e00) == 0) && (bus_readw(0xc7f00) == 0), "HSTADR 0");
    CHECK(vga_io_present() && !gb->tiga_source, "VGA on, VGA source");
    CHECK(vga_hz() && ((gb->vclk * 8) == vga_hz()) && timer_is_enabled(&gb->line_timer),
          "code 2: VCLK = 82706 dot clock / 8 (%u Hz)", (unsigned) (gb->vclk * 8));
    CHECK(gb->bios_rom.rom[0x6000] == 0x00 && gb->bios_rom.rom[0x6fff] == 0x00, "C6000-C6FFF reads 00");
}

static void
dac_gsp_w(int rs, uint8_t val)
{
    gb1024_gsp_write(gb, (0x06000000 + (rs << 4)) >> 4, val, 0xffff);
}

static uint8_t
dac_gsp_r(int rs)
{
    return gb1024_gsp_read(gb, (0x06000000 + (rs << 4)) >> 4) & 0xff;
}

/* Row 5: Bt473. */
static void
row5_bt473(void)
{
    svga_t *svga = &gb->vga.svga;
    uint8_t r;
    uint8_t g;
    uint8_t b;

    vga_on();

    /* ADDRa/b counts modulo 3; the address wraps from FFh to 00h. */
    dac_gsp_w(0, 0xff);
    dac_gsp_w(1, 0x11);
    dac_gsp_w(1, 0x22);
    CHECK((dac_gsp_r(3) == 0xff) && (svga->dac_pos == 2), "two writes: address held, counter at blue");
    dac_gsp_w(1, 0x33);
    CHECK(dac_gsp_r(0) == 0x00, "FFh wraps to 00h after blue");
    CHECK((svga->vgapal[0xff].r == 0x44) && (svga->vgapal[0xff].g == 0x88) && (svga->vgapal[0xff].b == 0xcc), "entry FFh written, 6-bit data in the MSBs");

    /* Overlay: one address register, ADDR4-7 ignored. */
    gb1024_set_clock(gb, 0x08);
    dac_gsp_w(0, 0x13);
    dac_gsp_w(1, 0x01);
    dac_gsp_w(1, 0x02);
    dac_gsp_w(1, 0x03);
    CHECK(dac_gsp_r(0) == 0x14, "overlay write steps the shared address");
    CHECK((((bt473_ramdac_t *) gb->ramdac)->overlay[3].r == 0x04) && (((bt473_ramdac_t *) gb->ramdac)->overlay[3].b == 0x0c), "overlay 13h lands in overlay 3, 6-bit data in the MSBs");
    dac_gsp_w(3, 0x23);
    r = dac_gsp_r(1);
    g = dac_gsp_r(1);
    b = dac_gsp_r(1);
    CHECK((r == 1) && (g == 2) && (b == 3), "overlay 23h reads overlay 3 (%02X %02X %02X)", r, g, b);
    dac_gsp_w(2, 0x5f);
    CHECK((bt473_ramdac_get_command(gb->ramdac) == 0x5f) && (dac_gsp_r(2) == 0x5f), "RS 110 = command");
    CHECK(svga->ramdac_type == RAMDAC_8BIT, "svga holds the palette as 8 bits");
    gb1024_set_clock(gb, 0x00);

    /* CR4 masks color reads to 6 bits. */
    dac_gsp_w(0, 0x40);
    dac_gsp_w(1, 0xff);
    dac_gsp_w(1, 0xff);
    dac_gsp_w(1, 0xff);
    dac_gsp_w(3, 0x40);
    CHECK(dac_gsp_r(1) == 0xff, "8-bit read");
    gb1024_set_clock(gb, 0x08);
    bus_outb(0x3c6, 0x4b);
    gb1024_set_clock(gb, 0x00);
    CHECK(bt473_ramdac_get_command(gb->ramdac) == 0x4b, "host 3C6 with RS2 = 1 reaches the command register");
    dac_gsp_w(3, 0x40);
    CHECK(dac_gsp_r(1) == 0x3f, "6-bit read");

    /* Host 3C7 read is the 82706's DAC state; GSP RS 011 is the address. */
    bus_outb(0x3c7, 0x20);
    CHECK(bus_inb(0x3c7) == 0x03, "host 3C7 read = DAC state after a read-mode load");
    CHECK(dac_gsp_r(3) == 0x21, "GSP RS 011 = address register");
    bus_outb(0x3c8, 0x20);
    CHECK(bus_inb(0x3c7) == 0x00, "host 3C7 read = DAC state after a write-mode load");

    /* The command values the Hercules software writes, through the
       renderer's DAC model. */
    svga->dac_mask = 0xff;
    svga_set_ramdac_type(svga, RAMDAC_8BIT);
    svga->vgapal[0x9c].r = 0x10;
    svga->vgapal[0x9c].g = 0x20;
    svga->vgapal[0x9c].b = 0x30;
    svga->pallook[0x9c] = makecol32(0x10, 0x20, 0x30);
    CHECK(gb1024_dac_pixel(svga, 0x4b, 0, 0x9c, 0) == makecol32(0x10, 0x20, 0x30), "4B: pseudo color on G");
    CHECK(gb1024_dac_pixel(svga, 0x5b, 0, 0x9c, 0) == makecol32(0x10, 0x20, 0x30), "5B: pseudo color on G");
    CHECK(gb1024_dac_pixel(svga, 0x5f, 0, 0x9c, 0) == makecol32(0x80, 0xe0, 0x00), "5F: rrrgggbb bypass");
    CHECK(gb1024_dac_pixel(svga, 0xdf, 0x7c, 0x00, 0) == makecol32(0xf8, 0, 0), "DF: 15-bit red");
    CHECK(gb1024_dac_pixel(svga, 0xcf, 0x03, 0xe0, 0) == makecol32(0, 0xf8, 0), "CF: 15-bit green");
    CHECK(gb1024_dac_pixel(svga, 0xdf, 0x00, 0x1f, 0) == makecol32(0, 0, 0xf8), "DF: 15-bit blue");
    CHECK(gb1024_dac_pixel(svga, 0x17, 0x12, 0x34, 0x56) == makecol32(0x12, 0x34, 0x56), "17: 24-bit bypass");
    CHECK(gb1024_dac_pixel(svga, 0x37, 0x12, 0x34, 0x56) == makecol32(0x12, 0x34, 0x56), "37: 24-bit bypass, pedestal not shown");
}

/* Row 6: clocks and line rates. Mode timing (HTOTAL, clock code) of the
   six Hercules CFG modes. */
static void
row6_clocks(void)
{
    /* Code 2 with the 82706 on OS3 (Miscellaneous Output 63h). */
    static const uint32_t hz[8] = { 0, 20000000, 25175000, 36000000, 44900000, 64000000, 25175000, 50350000 };
    static const struct {
        int    code;
        int    htotal;
        int    interlaced;
        double khz;
    } modes[6] = {
        { 6, 0x63, 0, 31.47 }, { 7, 0xc7, 0, 31.47 }, { 3, 0x7f, 0, 35.16 },
        { 5, 0xa4, 0, 48.48 }, { 4, 0x9d, 1, 35.52 }, { 1, 0x4e, 0, 31.65 }
    };

    gb->vga.svga.miscout = 0x63;
    for (int c = 0; c < 8; c++) {
        gb1024_gsp_write(gb, 0x060000c0 >> 4, c, 0xffff);
        CHECK((gb->vclk * 8) == hz[c], "code %d -> %u Hz", c, hz[c]);
        CHECK(gb->gsp->vclk == hz[c] / 8, "code %d -> core VCLK", c);
        CHECK(timer_is_enabled(&gb->line_timer) == !!hz[c], "code %d: line timer %s", c, hz[c] ? "on" : "off");
    }

    for (int m = 0; m < 6; m++) {
        uint64_t before;
        uint64_t after;
        double   khz;

        tms34010_io_write(gb->gsp, TMS34010_HTOTAL, modes[m].htotal, 0xffff);
        tms34010_io_write(gb->gsp, TMS34010_VTOTAL, 0x20c, 0xffff);
        tms34010_io_write(gb->gsp, TMS34010_VESYNC, 0x0001, 0xffff);
        tms34010_io_write(gb->gsp, TMS34010_DPYCTL, modes[m].interlaced ? 0x0040 : 0x4020, 0xffff);
        gb->gsp->ioregs[TMS34010_VCOUNT] = 0x100;
        gb1024_gsp_write(gb, 0x060000c0 >> 4, modes[m].code, 0xffff);
        gb1024_line_poll(gb); /* settles the next line length */
        before = (gb->line_timer.ts_integer << 32) | gb->line_timer.ts_frac;
        gb1024_line_poll(gb);
        after = (gb->line_timer.ts_integer << 32) | gb->line_timer.ts_frac;
        khz   = cpuclock / ((double) (after - before) / 4294967296.0) / 1000.0;
        CHECK((khz > modes[m].khz - 0.01) && (khz < modes[m].khz + 0.01), "mode %d: %.3f kHz, want %.2f", m, khz, modes[m].khz);
    }
}

/* Writes A5h through the VGA to plane 2 byte 10h, which is byte 42h of
   the 82706's memory. */
static void
vga_plane2_write(void)
{
    vga_on();
    bus_outb(0x3c2, 0x63);
    bus_outb(0x3c4, 0x04);
    bus_outb(0x3c5, 0x06);
    bus_outb(0x3c4, 0x02);
    bus_outb(0x3c5, 0x04);
    bus_outb(0x3ce, 0x05);
    bus_outb(0x3cf, 0x00);
    bus_outb(0x3ce, 0x06);
    bus_outb(0x3cf, 0x05);
    bus_outb(0x3ce, 0x08);
    bus_outb(0x3cf, 0xff);
    bus_writeb(0xa0010, 0xa5);
}

/* Row 7: VRAM shared by the VGA and the GSP. Runs against the plain VGA
   too. */
static void
row7_shared(void)
{
    uint8_t *v;

    vga_plane2_write();

    v = card_vram();
    CHECK(v && (v[GB1024_VGA_BASE + 4 * 0x10 + 2] == 0xa5), "plane 2 byte 10h at VRAM C0042h");
    CHECK((card_gsp_read(0x00600210) & 0xff) == 0xa5, "GSP reads it at 00600210h");
    CHECK(!gb || (gb->vga.svga.vram == gb->vram + GB1024_VGA_BASE), "svga VRAM is the board's top quarter");
}

/* Row 8: the line renderer. */
static void
row8_render(void)
{
    svga_t         *svga = &gb->vga.svga;
    tms34010_line_t line = { 0 };
    int             b0;

    tms34010_io_write(gb->gsp, TMS34010_VEBLNK, 0x21, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_VSBLNK, 0x201, 0xffff);

    gb1024_set_pixel_size(gb, 0x0f);
    CHECK(gb->tiga_source && svga->override, "E0 0F: GSP drives the monitor");

    gb1024_set_clock(gb, 0x0e);
    bt473_ramdac_out(0x3c6, 1, 0x5b, gb->ramdac, svga);
    gb1024_set_clock(gb, 0x06);
    bt473_ramdac_out(0x3c6, 0, 0x03, gb->ramdac, svga);
    bt473_ramdac_out(0x3c8, 0, 0x03, gb->ramdac, svga);
    bt473_ramdac_out(0x3c9, 0, 0x40, gb->ramdac, svga);
    bt473_ramdac_out(0x3c9, 0, 0x80, gb->ramdac, svga);
    bt473_ramdac_out(0x3c9, 0, 0xc0, gb->ramdac, svga);
    /* Line 1 of the screen starts at bit address 2000h = byte 400h. */
    gb->vram[0x400] = 0x07;
    gb->vram[0x401] = 0x02;

    line.vcount  = 0x22;
    line.rowaddr = 0x2000 >> 12;
    line.coladdr = 0;
    line.enabled = 1;
    line.heblnk  = 0x10;
    line.hsblnk  = 0x60;
    gb1024_render_line(gb, &line);
    CHECK(screen.line[1][0] == makecol32(0x40, 0x80, 0xc0), "8 bpp: pixel 07h through mask 03h");
    CHECK(screen.line[1][1] == svga->pallook[2], "8 bpp: pixel 02h");
    CHECK(screen.line[1][639] == svga->pallook[0], "8 bpp: 640 pixels");

    gb1024_set_pixel_size(gb, 0x0e);
    gb1024_set_clock(gb, 0x0f);
    bt473_ramdac_out(0x3c6, 1, 0xdf, gb->ramdac, svga);
    gb1024_set_clock(gb, 0x07);
    gb->vram[0x400] = 0x00;
    gb->vram[0x401] = 0x7c;
    gb->vram[0x402] = 0x1f;
    gb->vram[0x403] = 0x00;
    line.hsblnk = 0xb0;
    gb1024_render_line(gb, &line);
    CHECK(screen.line[1][0] == makecol32(0xf8, 0, 0), "16 bpp: 7C00h red");
    CHECK(screen.line[1][1] == makecol32(0, 0, 0xf8), "16 bpp: 001Fh blue");

    b0         = blits;
    line.vblank = 1;
    line.vcount = 0x201;
    gb1024_render_line(gb, &line);
    CHECK(blits == b0 + 1, "frame blitted at the start of vertical blanking");

    gb1024_set_pixel_size(gb, 0x00);
    CHECK(!gb->tiga_source && !svga->override, "E0 00: VGA drives the monitor");
    gb1024_set_pixel_size(gb, 0x0c);
    CHECK(!gb->tiga_source && !svga->override, "E0 0C: VGA drives the monitor");
}

/* Row 9: GSP code that stops VCLK from inside the line callback. The
   program, run from VRAM byte 1000h through the reset vector, is
   MOVI 0,A0; MOVE A0,@060000C0h; JRUC $. */
static void
row9_gsp_stops_vclk(void)
{
    static const uint16_t prog[] = { 0x09c0, 0x0000, 0x0580, 0x00c0, 0x0600, 0xc0ff };

    for (unsigned i = 0; i < sizeof(prog) / sizeof(prog[0]); i++) {
        gb->vram[0x1000 + 2 * i]     = prog[i] & 0xff;
        gb->vram[0x1000 + 2 * i + 1] = prog[i] >> 8;
    }
    /* Reset vector FFFFFFE0h = VRAM byte FFFFCh through the alias. */
    gb->vram[0xffffc] = 0x00;
    gb->vram[0xffffd] = 0x80;
    gb->vram[0xffffe] = 0x00;
    gb->vram[0xfffff] = 0x00;

    tms34010_io_write(gb->gsp, TMS34010_HTOTAL, 0x63, 0xffff);
    gb1024_gsp_write(gb, 0x060000c0 >> 4, 0x0006, 0xffff);
    bus_writew(0xc7d00, 0x0000);
    tsc += 1000000;
    /* A callback that does not return is caught by the ctest timeout. */
    gb1024_line_poll(gb);
    CHECK(gb->clk_latch == 0x00, "GSP wrote clock code 0 (%X)", gb->clk_latch);
    CHECK(!timer_is_enabled(&gb->line_timer), "line timer left off");
}

/* Row 10: closing the card leaves no enabled timer inside the tms34010_t
   it frees (the core's slice timer lives there). */
static void
row10_close(void)
{
    uintptr_t lo = (uintptr_t) gb->gsp;
    uintptr_t hi = lo + sizeof(tms34010_t);
    int       left = 0;

    gb1024_gsp_write(gb, 0x060000c0 >> 4, 0x0005, 0xffff);
    CHECK(timer_is_enabled(&gb->line_timer), "line timer running before close");
    gb1024_device.close(card);
    card = NULL;
    gb   = NULL;
    for (int i = 0; i < MAX_TIMERS; i++) {
        uintptr_t t = (uintptr_t) live_timers[i];

        if (t && (t >= lo) && (t < hi))
            left++;
    }
    CHECK(left == 0, "%d enabled timer(s) left in the freed tms34010_t", left);
}

static uint32_t
vram_sum(void)
{
    uint32_t sum = 0;

    for (int i = 0; i < GB1024_VRAM_SIZE; i++)
        sum += gb->vram[i];
    return sum;
}

/* Row 11: GSP address decode with the DRAM option. */
static void
row11_dram_decode(void)
{
    uint8_t *v = gb->vram;
    uint8_t *d = card_dram();
    uint32_t sum;

    CHECK(d != NULL, "DRAM array allocated");
    v[0] = 0x00;
    v[1] = 0x00;
    sum  = vram_sum();

    gb1024_gsp_write(gb, 0x07000000 >> 4, 0x1234, 0xffff);
    CHECK(d && (d[0] == 0x34) && (d[1] == 0x12), "07000000 -> DRAM 0");
    gb1024_gsp_write(gb, 0x077ffff0 >> 4, 0x2345, 0xffff);
    CHECK(d && (d[0xffffe] == 0x45) && (d[0xfffff] == 0x23), "077FFFF0 -> DRAM FFFFE");
    gb1024_gsp_write(gb, 0x07800000 >> 4, 0x3456, 0xffff);
    CHECK(d && (d[0x100000] == 0x56) && (d[0x100001] == 0x34), "07800000 -> DRAM 100000");
    gb1024_gsp_write(gb, 0x07fffff0 >> 4, 0x4567, 0xffff);
    CHECK(d && (d[0x1ffffe] == 0x67) && (d[0x1fffff] == 0x45), "07FFFFF0 -> DRAM 1FFFFE");
    CHECK(vram_sum() == sum, "07xxxxxx writes leave VRAM alone");

    /* Bit 27 is not on the pins. */
    CHECK(tms34010_read_word(gb->gsp, 0x0f000000) == 0x1234, "0F000000 = 07000000");
    CHECK(tms34010_read_word(gb->gsp, 0x07000000) == 0x1234, "07000000 reads back");
    CHECK(tms34010_read_word(gb->gsp, 0x07800000) == 0x3456, "07800000 reads back");

    /* Outside the core's VRAM window: the core hands it to the board. */
    tms34010_write_word(gb->gsp, 0xfffffee0, 0xa080);
    CHECK(d && (d[0x1fffdc] == 0x80) && (d[0x1fffdd] == 0xa0), "FFFFFEE0 -> DRAM 1FFFDC");
    CHECK((v[0xfffdc] == 0x00) && (v[0xfffdd] == 0x00), "FFFFFEE0 leaves VRAM FFFDC alone");
    CHECK(tms34010_read_word(gb->gsp, 0x07fffee0) == 0xa080, "NMI vector visible at 07FFFEE0");

    gb1024_gsp_write(gb, 0x00000000 >> 4, 0x5678, 0xffff);
    CHECK((v[0] == 0x78) && (v[1] == 0x56), "0 -> VRAM 0");
    CHECK(d && (d[0x100000] == 0x56) && (d[0x100001] == 0x34), "VRAM 0 write leaves DRAM 100000 alone");
    gb1024_gsp_write(gb, 0x007ffff0 >> 4, 0xbeef, 0xffff);
    CHECK((v[0xffffe] == 0xef) && (v[0xfffff] == 0xbe), "7FFFF0 -> VRAM FFFFE");
    CHECK(gb1024_gsp_read(gb, 0x00800000 >> 4) == 0xffff, "00800000 undriven");

    gb1024_gsp_write(gb, 0x07000000 >> 4, 0xaa55, 0x00ff);
    CHECK(d && (d[0] == 0x55) && (d[1] == 0x12), "low-byte write keeps the high byte");
    gb1024_gsp_write(gb, 0x07000000 >> 4, 0xaa55, 0xff00);
    CHECK(d && (d[0] == 0x55) && (d[1] == 0xaa), "high-byte write keeps the low byte");
}

/* Row 12: the memory probes with the DRAM option, replayed through the
   host port as in row 2. */
static void
row12_dram_probes(void)
{
    uint8_t *d = card_dram();
    int      miss;

    /* STATION: 100h words 7A65h + k * 31Dh at 07000000h, read back. */
    bus_writew(0xc7d00, 0xd800);
    host_adr(0x07000000);
    for (int k = 0; k < 0x100; k++)
        bus_writew(0xc7000, 0x7a65 + k * 0x31d);
    host_adr(0x07000000);
    miss = 0;
    for (int k = 0; k < 0x100; k++)
        miss += bus_readw(0xc7000) != (uint16_t) (0x7a65 + k * 0x31d);
    CHECK(miss == 0, "STATION probe: SIMMs present (%d mismatches)", miss);

    /* TEST: REP STOSW 10 x 1234h over C000:7000-7012, REPE SCASW back. */
    host_adr(0x07000000);
    for (int k = 0; k < 10; k++)
        bus_writew(0xc7000 + (k << 1), 0x1234);
    host_adr(0x07000000);
    miss = 0;
    for (int k = 0; k < 10; k++)
        miss += bus_readw(0xc7000 + (k << 1)) != 0x1234;
    CHECK(miss == 0, "TEST probe: SIMMs present (%d mismatches)", miss);

    /* TIGACD: 64 words F0F0h + 113h * n. */
    host_adr(0x07000000);
    for (int n = 0; n < 64; n++)
        bus_writew(0xc7000, 0xf0f0 + n * 0x113);
    bus_writew(0xc7d00, 0xc000);
    bus_writew(0xc7d00, 0xd800);
    host_adr(0x07000000);
    miss = 0;
    for (int n = 0; n < 64; n++)
        miss += bus_readw(0xc7000) != (uint16_t) (0xf0f0 + n * 0x113);
    CHECK(miss == 0, "TIGACD probe: DRAM option present (%d mismatches)", miss);

    /* TIGACD restore: HSTADRL = 0 and HSTADRH = 0700h + k before each
       word, so word k goes to 07000000h + k * 10000h. */
    for (int k = 0; k < 64; k++) {
        bus_writew(0xc7e00, 0x0000);
        bus_writew(0xc7f00, 0x0700 + k);
        bus_writew(0xc7000, 0x6000 + k);
    }
    miss = 0;
    for (int k = 0; k < 64; k++)
        miss += !d || (d[k * 0x2000] != (uint8_t) k) || (d[k * 0x2000 + 1] != 0x60);
    CHECK(miss == 0, "TIGACD restore: 64 words at DRAM k * 2000h (%d mismatches)", miss);

    /* TEST Mem5 over 2 MB: zero fill, FFFFh at the base only, then only
       the first word reads FFFFh. */
    host_adr(0x07000000);
    for (uint32_t w = 0; w < (GB1024_DRAM_SIZE >> 1); w++)
        bus_writew(0xc7000, 0x0000);
    host_adr(0x07000000);
    bus_writew(0xc7000, 0xffff);
    host_adr(0x07000000);
    CHECK(bus_readw(0xc7000) == 0xffff, "Mem5: base reads FFFF");
    miss = 0;
    for (uint32_t w = 1; w < (GB1024_DRAM_SIZE >> 1); w++)
        miss += bus_readw(0xc7000) != 0x0000;
    CHECK(miss == 0, "Mem5: %d words echo the base", miss);

    /* Address test: a unique word at every word address of the 2 MB DRAM
       and of the 1 MB VRAM; both are written before either is read. */
    host_adr(0x07000000);
    for (uint32_t w = 0; w < (GB1024_DRAM_SIZE >> 1); w++)
        bus_writew(0xc7000, (w * 0x9e37) ^ (w >> 7) ^ 1);
    host_adr(0x00000000);
    for (uint32_t w = 0; w < (GB1024_VRAM_SIZE >> 1); w++)
        bus_writew(0xc7000, (w * 0x9e37) ^ (w >> 7));
    host_adr(0x07000000);
    miss = 0;
    for (uint32_t w = 0; w < (GB1024_DRAM_SIZE >> 1); w++)
        miss += bus_readw(0xc7000) != (uint16_t) ((w * 0x9e37) ^ (w >> 7) ^ 1);
    CHECK(miss == 0, "address test at 07000000, 2 MB: %d mismatches", miss);
    host_adr(0x00000000);
    miss = 0;
    for (uint32_t w = 0; w < (GB1024_VRAM_SIZE >> 1); w++)
        miss += bus_readw(0xc7000) != (uint16_t) ((w * 0x9e37) ^ (w >> 7));
    CHECK(miss == 0, "address test at 00000000, 1 MB: %d mismatches", miss);
}

static void
fill_words(uint32_t start, uint32_t words, uint16_t seed)
{
    for (uint32_t w = 0; w < words; w++)
        gb1024_gsp_write(gb, (start >> 4) + w, (uint16_t) (w * 0x3b1d) ^ seed, 0xffff);
}

static int
check_words(uint32_t start, uint32_t words, uint16_t seed)
{
    int miss = 0;

    for (uint32_t w = 0; w < words; w++)
        miss += gb1024_gsp_read(gb, (start >> 4) + w) != (uint16_t) ((uint16_t) (w * 0x3b1d) ^ seed);
    return miss;
}

/* One 8 bpp line whose refresh address is the given bit address; returns
   the first pixel. Palette 07h and FFh differ, the source byte is 07h. */
static uint32_t
render_at(uint32_t bitaddr)
{
    svga_t         *svga = &gb->vga.svga;
    tms34010_line_t line = { 0 };

    tms34010_io_write(gb->gsp, TMS34010_VEBLNK, 0x21, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_VSBLNK, 0x201, 0xffff);
    gb1024_set_pixel_size(gb, 0x0f);
    gb1024_set_clock(gb, 0x0e);
    bt473_ramdac_out(0x3c6, 1, 0x5b, gb->ramdac, svga);
    gb1024_set_clock(gb, 0x06);
    bt473_ramdac_out(0x3c6, 0, 0xff, gb->ramdac, svga);
    bt473_ramdac_out(0x3c8, 0, 0x07, gb->ramdac, svga);
    bt473_ramdac_out(0x3c9, 0, 0x40, gb->ramdac, svga);
    bt473_ramdac_out(0x3c9, 0, 0x80, gb->ramdac, svga);
    bt473_ramdac_out(0x3c9, 0, 0xc0, gb->ramdac, svga);
    bt473_ramdac_out(0x3c8, 0, 0xff, gb->ramdac, svga);
    bt473_ramdac_out(0x3c9, 0, 0x11, gb->ramdac, svga);
    bt473_ramdac_out(0x3c9, 0, 0x22, gb->ramdac, svga);
    bt473_ramdac_out(0x3c9, 0, 0x33, gb->ramdac, svga);

    line.vcount  = 0x21;
    line.rowaddr = bitaddr >> 12;
    line.coladdr = (bitaddr >> 4) & 0x7ff;
    line.enabled = 1;
    line.heblnk  = 0x10;
    line.hsblnk  = 0x60;
    screen.line[0][0] = 0xdeadbeef;
    gb1024_render_line(gb, &line);
    return screen.line[0][0];
}

/* Row 13: the upper 1 MB of DRAM is not VRAM. */
static void
row13_dram_not_vram(void)
{
    uint8_t *d = card_dram();
    uint32_t vram_words = GB1024_VRAM_SIZE >> 1;
    uint32_t pix_07     = makecol32(0x40, 0x80, 0xc0);
    uint32_t pix_ff     = makecol32(0x11, 0x22, 0x33);
    uint32_t pix;

    fill_words(0x00000000, vram_words, 0xa5a5);
    fill_words(0x07800000, vram_words, 0x5a5a);
    CHECK(check_words(0x00000000, vram_words, 0xa5a5) == 0, "VRAM keeps pattern A after B at 07800000");
    CHECK(check_words(0x07800000, vram_words, 0x5a5a) == 0, "07800000 keeps pattern B");

    fill_words(0x07800000, vram_words, 0x0f0f);
    fill_words(0x00000000, vram_words, 0xf0f0);
    CHECK(check_words(0x07800000, vram_words, 0x0f0f) == 0, "07800000 keeps its pattern after VRAM is written");
    CHECK(check_words(0x00000000, vram_words, 0xf0f0) == 0, "VRAM keeps its pattern");

    /* Plain DRAM has no serial port: a refresh address there reads the
       undriven bus. */
    gb->vram[0] = 0x07;
    if (d)
        d[0x100000] = 0x07;
    pix = render_at(0x07800000);
    CHECK(pix == pix_ff, "option 2: refresh at 07800000 reads FFh (%08X)", pix);
    pix = render_at(0x00000000);
    CHECK(pix == pix_07, "option 2: refresh at 0 reads VRAM (%08X)", pix);

    /* The same line on the plain board reads the VRAM copy. */
    cfg_memory = 0;
    card_reset();
    gb->vram[0] = 0x07;
    pix = render_at(0x07800000);
    CHECK(pix == pix_07, "option 0: refresh at 07800000 reads VRAM 0 (%08X)", pix);
    cfg_memory = 2;
}

/* Row 14: close with the DRAM option frees both arrays and leaves no
   enabled timer inside the freed tms34010_t. */
static void
row14_dram_close(void)
{
    uintptr_t lo   = (uintptr_t) gb->gsp;
    uintptr_t hi   = lo + sizeof(tms34010_t);
    uint8_t  *vram = gb->vram;
    uint8_t  *dram = card_dram();
    int       left = 0;

    CHECK(dram != NULL, "DRAM array allocated");
    gb1024_gsp_write(gb, 0x060000c0 >> 4, 0x0005, 0xffff);
    CHECK(timer_is_enabled(&gb->line_timer), "line timer running before close");
    n_freed = 0;
    gb1024_device.close(card);
    card = NULL;
    gb   = NULL;
    CHECK(was_freed(vram), "VRAM array freed");
    CHECK(dram && was_freed(dram), "DRAM array freed");
    for (int i = 0; i < MAX_TIMERS; i++) {
        uintptr_t t = (uintptr_t) live_timers[i];

        if (t && (t >= lo) && (t < hi))
            left++;
    }
    CHECK(left == 0, "%d enabled timer(s) left in the freed tms34010_t", left);
}

/* Palette entry i of rows 15 and 17: a color no other index has. */
static uint32_t
pal_rgb(int i)
{
    return makecol32(i, i ^ 0x5a, 0x33);
}

static int
pal_index(uint32_t c)
{
    for (int i = 0; i < 256; i++) {
        if (pal_rgb(i) == c)
            return i;
    }
    return -1;
}

/* Bt473 command 5B (8-bit pseudo color on G), read mask FFh and the
   palette of pal_rgb. */
static void
load_pal_rgb(void)
{
    svga_t *svga = &gb->vga.svga;

    gb1024_set_clock(gb, 0x0c);
    bt473_ramdac_out(0x3c6, 1, 0x5b, gb->ramdac, svga);
    gb1024_set_clock(gb, 0x04);
    bt473_ramdac_out(0x3c6, 0, 0xff, gb->ramdac, svga);
    bt473_ramdac_out(0x3c8, 0, 0x00, gb->ramdac, svga);
    for (int i = 0; i < 256; i++) {
        bt473_ramdac_out(0x3c9, 0, i, gb->ramdac, svga);
        bt473_ramdac_out(0x3c9, 0, i ^ 0x5a, gb->ramdac, svga);
        bt473_ramdac_out(0x3c9, 0, 0x33, gb->ramdac, svga);
    }
}

/* Row 15: interlaced field order. The Hercules 1024x768 interlaced mode
   (INTER_N: 44.9 MHz, DPYCTL B040h, DPYSTRT FFFCh, 1024-byte pitch) with
   VRAM line n holding n in its first two pixels; once a whole frame has
   been drawn, screen row y must show VRAM line y. */
static void
row15_interlace(void)
{
    tms34010_line_t line;
    int             bad   = 0;
    int             first = -1;

    load_pal_rgb();
    gb1024_set_pixel_size(gb, 0x03);
    for (int n = 0; n < 768; n++) {
        gb->vram[n * 1024]     = n & 0xff;
        gb->vram[n * 1024 + 1] = n >> 8;
    }
    tms34010_io_write(gb->gsp, TMS34010_HESYNC, 0x0015, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_HEBLNK, 0x001c, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_HSBLNK, 0x009c, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_HTOTAL, 0x009d, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_VESYNC, 0x0003, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_VEBLNK, 0x0016, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_VSBLNK, 0x0196, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_VTOTAL, 0x0198, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_DPYSTRT, 0xfffc, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_DPYCTL, 0xb040, 0xffff);
    gb->gsp->ioregs[TMS34010_VCOUNT] = 0;

    /* The first frame starts from the reset DPYADR and is not scored. */
    for (int l = 0; l < 2 * 0x199; l++) {
        tms34010_video_line(gb->gsp, &line);
        gb1024_render_line(gb, &line);
    }
    for (int y = 0; y < 768; y++)
        screen.line[y][0] = screen.line[y][1] = 0xdeadbeef;
    for (int l = 0; l < 4 * 0x199; l++) {
        tms34010_video_line(gb->gsp, &line);
        gb1024_render_line(gb, &line);
    }

    for (int y = 0; y < 768; y++) {
        int n = pal_index(screen.line[y][0]) | (pal_index(screen.line[y][1]) << 8);

        if (n != y) {
            bad++;
            if (first < 0)
                first = y;
        }
    }
    CHECK(bad == 0, "%d of 768 rows show another VRAM line (first: row %d shows line %d)", bad, first,
          (first < 0) ? -1 : (pal_index(screen.line[first][0]) | (pal_index(screen.line[first][1]) << 8)));
}

/* One line of up to 8 pixels of the given byte size from VRAM 0, through
   pixel size latch pix_size and Bt473 command cmd. The pixels are stored
   low byte first, as the host writes them. */
static void
render_pixels(uint8_t pix_size, uint8_t cmd, int bytes, const uint32_t *pix, int n)
{
    svga_t         *svga = &gb->vga.svga;
    tms34010_line_t line = { 0 };

    tms34010_io_write(gb->gsp, TMS34010_VEBLNK, 0x21, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_VSBLNK, 0x201, 0xffff);
    gb1024_set_pixel_size(gb, pix_size);
    gb1024_set_clock(gb, 0x09);
    bt473_ramdac_out(0x3c6, 1, cmd, gb->ramdac, svga);
    gb1024_set_clock(gb, 0x01);
    for (int i = 0; i < n; i++) {
        for (int b = 0; b < bytes; b++)
            gb->vram[bytes * i + b] = pix[i] >> (8 * b);
    }

    line.vcount  = 0x21;
    line.enabled = 1;
    line.heblnk  = 0x10;
    line.hsblnk  = 0x12;
    gb1024_render_line(gb, &line);
}

/* Row 16: 32 bpp byte order. The 512x480x32 colors of the Hercules TEST
   program through command 17h (24-bit true color, bypass). */
static void
row16_32bpp(void)
{
    static const struct {
        uint32_t    pix;
        uint32_t    rgb;
        const char *name;
    } t[6] = {
        { 0x0000ff00, makecol32(0xff, 0x00, 0x00), "red" },
        { 0x000000ff, makecol32(0x00, 0xff, 0x00), "green" },
        { 0x00ff0000, makecol32(0x00, 0x00, 0xff), "blue" },
        { 0x00ffff00, makecol32(0xff, 0x00, 0xff), "magenta" },
        { 0x00ff00ff, makecol32(0x00, 0xff, 0xff), "cyan" },
        { 0x00ffffff, makecol32(0xff, 0xff, 0xff), "white" }
    };
    uint32_t pix[6];

    for (int i = 0; i < 6; i++)
        pix[i] = t[i].pix;
    render_pixels(0x0d, 0x17, 4, pix, 6);
    for (int i = 0; i < 6; i++)
        CHECK(screen.line[0][i] == t[i].rgb, "%08X -> %s (%08X)", t[i].pix, t[i].name, screen.line[0][i]);
}

/* Row 17: Bt473 overlay. The overlay colors are loaded as the Hercules
   TEST program loads them: command 4Bh (6-bit), RS2 set, overlay n =
   gray 4 * n. */
static void
row17_overlay(void)
{
    svga_t  *svga = &gb->vga.svga;
    uint32_t pix[4];
    uint8_t  r;
    uint8_t  g;
    uint8_t  b;

    gb1024_set_clock(gb, 0x09);
    bt473_ramdac_out(0x3c6, 1, 0x4b, gb->ramdac, svga);
    bt473_ramdac_out(0x3c8, 1, 0x01, gb->ramdac, svga);
    for (int n = 1; n < 16; n++) {
        bt473_ramdac_out(0x3c9, 1, 4 * n, gb->ramdac, svga);
        bt473_ramdac_out(0x3c9, 1, 4 * n, gb->ramdac, svga);
        bt473_ramdac_out(0x3c9, 1, 4 * n, gb->ramdac, svga);
    }

    /* T9: 6-bit reads return the value written, 8-bit reads the 8 bits
       the DAC sees. */
    bt473_ramdac_out(0x3c7, 1, 0x03, gb->ramdac, svga);
    r = bt473_ramdac_in(0x3c9, 1, gb->ramdac, svga);
    g = bt473_ramdac_in(0x3c9, 1, gb->ramdac, svga);
    b = bt473_ramdac_in(0x3c9, 1, gb->ramdac, svga);
    CHECK((r == 0x0c) && (g == 0x0c) && (b == 0x0c), "T9: overlay 3 reads 0C in 6-bit mode (%02X %02X %02X)", r, g, b);
    bt473_ramdac_out(0x3c6, 1, 0x5b, gb->ramdac, svga);
    bt473_ramdac_out(0x3c7, 1, 0x03, gb->ramdac, svga);
    r = bt473_ramdac_in(0x3c9, 1, gb->ramdac, svga);
    CHECK(r == 0x30, "T9: overlay 3 reads 30 in 8-bit mode (%02X)", r);
    gb1024_set_clock(gb, 0x01);

    /* T1: 8-bit true color, overlay off. */
    pix[0] = 0xff;
    pix[1] = 0xe0;
    pix[2] = 0x1c;
    pix[3] = 0x03;
    render_pixels(0x0f, 0x5f, 1, pix, 4);
    CHECK(screen.line[0][0] == makecol32(0xe0, 0xe0, 0xc0), "T1: 5F, FF -> (E0,E0,C0) (%08X)", screen.line[0][0]);
    CHECK(screen.line[0][1] == makecol32(0xe0, 0x00, 0x00), "T1: 5F, E0 -> red (%08X)", screen.line[0][1]);
    CHECK(screen.line[0][2] == makecol32(0x00, 0xe0, 0x00), "T1: 5F, 1C -> green (%08X)", screen.line[0][2]);
    CHECK(screen.line[0][3] == makecol32(0x00, 0x00, 0xc0), "T1: 5F, 03 -> blue (%08X)", screen.line[0][3]);

    /* T2: pseudo color, overlay off. */
    load_pal_rgb();
    pix[0] = 0x9c;
    pix[1] = 0x01;
    render_pixels(0x0f, 0x5b, 1, pix, 2);
    CHECK(screen.line[0][0] == pal_rgb(0x9c), "T2: 5B, pixel 9C -> palette 9C (%08X)", screen.line[0][0]);
    CHECK(screen.line[0][1] == pal_rgb(0x01), "T2: 5B, pixel 01 -> palette 01 (%08X)", screen.line[0][1]);

    /* T3-T5: 32 bpp, bits 31-28 drive OL3-OL0 under CR1-CR0 = 00 only. */
    pix[0] = 0x30ff0000;
    pix[1] = 0x00ff0000;
    pix[2] = 0xf0ff0000;
    render_pixels(0x0d, 0x14, 4, pix, 3);
    CHECK(screen.line[0][0] == makecol32(0x30, 0x30, 0x30), "T3: 14, 30FF0000 -> overlay 3 (%08X)", screen.line[0][0]);
    CHECK(screen.line[0][1] == makecol32(0x00, 0x00, 0xff), "T4: 14, 00FF0000 -> blue (%08X)", screen.line[0][1]);
    CHECK(screen.line[0][2] == makecol32(0xf0, 0xf0, 0xf0), "T3: 14, F0FF0000 -> overlay 15 (%08X)", screen.line[0][2]);
    render_pixels(0x0d, 0x17, 4, pix, 3);
    CHECK(screen.line[0][0] == makecol32(0x00, 0x00, 0xff), "T5: 17, 30FF0000 -> blue (%08X)", screen.line[0][0]);
    CHECK(screen.line[0][2] == makecol32(0x00, 0x00, 0xff), "T5: 17, F0FF0000 -> blue (%08X)", screen.line[0][2]);

    /* T6-T8: 16 bpp, bit 15 drives OL3 under CR1-CR0 = 10 only. */
    pix[0] = 0x801f;
    pix[1] = 0x7fff;
    pix[2] = 0x001f;
    render_pixels(0x0e, 0xce, 2, pix, 3);
    CHECK(screen.line[0][0] == makecol32(0x80, 0x80, 0x80), "T6: CE, 801F -> overlay 8 (%08X)", screen.line[0][0]);
    CHECK(screen.line[0][1] == makecol32(0xf8, 0xf8, 0xf8), "T7: CE, 7FFF -> white (%08X)", screen.line[0][1]);
    CHECK(screen.line[0][2] == makecol32(0x00, 0x00, 0xf8), "T7: CE, 001F -> blue (%08X)", screen.line[0][2]);
    render_pixels(0x0e, 0xcf, 2, pix, 3);
    CHECK(screen.line[0][0] == makecol32(0x00, 0x00, 0xf8), "T8: CF, 801F -> blue (%08X)", screen.line[0][0]);
    render_pixels(0x0e, 0xdf, 2, pix, 3);
    CHECK(screen.line[0][0] == makecol32(0x00, 0x00, 0xf8), "T8: DF, 801F -> blue (%08X)", screen.line[0][0]);
}

/* Row 18: the Bt473 takes 6-bit color data into the upper 6 bits of the
   8-bit RAM when it is written, and reads back the upper 6 bits, so a
   change of CR4 later does not rescale the colors already loaded. The two
   checks on data written in 8-bit mode, then read and shown in 6-bit
   mode, are modeled: BT p. 4-47 does not state them. */
static void
row18_dac_width(void)
{
    svga_t  *svga = &gb->vga.svga;
    uint32_t pix[1];
    uint8_t  r;
    uint8_t  g;
    uint8_t  b;

    bt473_ramdac_out(0x3c6, 1, 0x4b, gb->ramdac, svga);
    bt473_ramdac_out(0x3c6, 0, 0xff, gb->ramdac, svga);
    bt473_ramdac_out(0x3c8, 0, 0x01, gb->ramdac, svga);
    bt473_ramdac_out(0x3c9, 0, 0x2a, gb->ramdac, svga);
    bt473_ramdac_out(0x3c9, 0, 0x2a, gb->ramdac, svga);
    bt473_ramdac_out(0x3c9, 0, 0x2a, gb->ramdac, svga);

    pix[0] = 0x01;
    render_pixels(0x0f, 0x4b, 1, pix, 1);
    CHECK(screen.line[0][0] == makecol32(0xa8, 0xa8, 0xa8), "4B: 2A written in 6-bit mode shows A8 (%08X)", screen.line[0][0]);
    render_pixels(0x0f, 0x5b, 1, pix, 1);
    CHECK(screen.line[0][0] == makecol32(0xa8, 0xa8, 0xa8), "5B: 2A written in 6-bit mode still shows A8 (%08X)", screen.line[0][0]);
    CHECK(svga->pallook[1] == makecol32(0xa8, 0xa8, 0xa8), "5B: VGA palette entry 1 is A8 (%08X)", svga->pallook[1]);
    bt473_ramdac_out(0x3c7, 0, 0x01, gb->ramdac, svga);
    r = bt473_ramdac_in(0x3c9, 0, gb->ramdac, svga);
    CHECK(r == 0xa8, "5B: entry 1 reads A8 in 8-bit mode (%02X)", r);

    bt473_ramdac_out(0x3c8, 0, 0x02, gb->ramdac, svga);
    bt473_ramdac_out(0x3c9, 0, 0xa5, gb->ramdac, svga);
    bt473_ramdac_out(0x3c9, 0, 0x5a, gb->ramdac, svga);
    bt473_ramdac_out(0x3c9, 0, 0xff, gb->ramdac, svga);
    bt473_ramdac_out(0x3c6, 1, 0x4b, gb->ramdac, svga);
    bt473_ramdac_out(0x3c7, 0, 0x02, gb->ramdac, svga);
    r = bt473_ramdac_in(0x3c9, 0, gb->ramdac, svga);
    g = bt473_ramdac_in(0x3c9, 0, gb->ramdac, svga);
    b = bt473_ramdac_in(0x3c9, 0, gb->ramdac, svga);
    CHECK((r == 0x29) && (g == 0x16) && (b == 0x3f), "4B: A5 5A FF written in 8-bit mode read 29 16 3F (%02X %02X %02X)", r, g, b);
    pix[0] = 0x02;
    render_pixels(0x0f, 0x4b, 1, pix, 1);
    CHECK(screen.line[0][0] == makecol32(0xa5, 0x5a, 0xff), "4B: A5 5A FF written in 8-bit mode still shows A5 5A FF (%08X)", screen.line[0][0]);
}

/* Rows 19-26: each host-port access, at C7000h and at A0000h, costs the
   ISA bus time the card declares for its memory, as a VGA memory access
   does. The timings are set to distinct test values so a charge of the
   wrong size or none at all shows. */
static void
bus_time_row(uint32_t addr, int word, int write)
{
    video_timing_t *tm = &gb->vga.svga.timing;
    int             want;
    int             before;

    tm->read_b  = 11;
    tm->read_w  = 13;
    tm->write_b = 17;
    tm->write_w = 19;
    want = write ? (word ? 19 : 17) : (word ? 13 : 11);

    CHECK(bus_find(addr) == ((addr >= 0xc0000) ? &gb->slow_mapping : &gb->fast_mapping), "%05X is the host port", addr);
    host_adr(0x00001000);
    cycles = 1000;
    before = cycles;
    if (write) {
        if (word)
            bus_writew(addr, 0x1234);
        else
            bus_writeb(addr, 0x12);
    } else {
        if (word)
            (void) bus_readw(addr);
        else
            (void) bus_readb(addr);
    }
    CHECK(before - cycles == want, "%05X %s %s charges %d cycles (%d)", addr, word ? "word" : "byte", write ? "write" : "read", want, before - cycles);
}

static void row19_slow_readb(void) { bus_time_row(0xc7000, 0, 0); }
static void row20_slow_readw(void) { bus_time_row(0xc7000, 1, 0); }
static void row21_slow_writeb(void) { bus_time_row(0xc7000, 0, 1); }
static void row22_slow_writew(void) { bus_time_row(0xc7000, 1, 1); }
static void row23_fast_readb(void) { bus_time_row(0xa0000, 0, 0); }
static void row24_fast_readw(void) { bus_time_row(0xa0000, 1, 0); }
static void row25_fast_writeb(void) { bus_time_row(0xa0000, 0, 1); }
static void row26_fast_writew(void) { bus_time_row(0xa0000, 1, 1); }

/* Row 27: the 82706 window moves to the bottom quarter of the VRAM with
   the DRAM option and stays in the top quarter without it. */
static void
row27_vga_base(void)
{
    uint8_t *v;

    cfg_memory = 2;
    card_reset();
    vga_plane2_write();
    v = card_vram();
    CHECK(gb->vga.svga.vram == gb->vram + 0x00000, "option 2: svga VRAM is the board's bottom quarter");
    CHECK(v[0x00042] == 0xa5, "option 2: plane 2 byte 10h at VRAM 00042h");
    CHECK(v[0xc0042] == 0x00, "option 2: VRAM C0042h untouched");
    CHECK((card_gsp_read(0x00000210) & 0xff) == 0xa5, "option 2: GSP reads it at 00000210h");

    cfg_memory = 0;
    card_reset();
    vga_plane2_write();
    v = card_vram();
    CHECK(gb->vga.svga.vram == gb->vram + 0xc0000, "option 0: svga VRAM is the board's top quarter");
    CHECK(v[0xc0042] == 0xa5, "option 0: plane 2 byte 10h at VRAM C0042h");
    CHECK(v[0x00042] == 0x00, "option 0: VRAM 00042h untouched");
    CHECK((card_gsp_read(0x00600210) & 0xff) == 0xa5, "option 0: GSP reads it at 00600210h");
}

/* Rows 28-31: the 82706 reaches the shared VRAM only while the pixel size
   latch hands it the memory (RAMEN, I706 p. 4-620 / PDF 3, pin 28).
   Windows 3.0's display VxD clears A0000h with all planes enabled after
   it has restored the GSP code and set E0 to 0Fh; the clear must not
   reach that code. The GSP word under VGA offset 0 depends on the memory
   option, so it is taken from the card's VGA base. */
static uint32_t
vga_all_planes(void)
{
    vga_on();
    bus_outb(0x3c2, 0x63);
    bus_outb(0x3c4, 0x04);
    bus_outb(0x3c5, 0x06);
    bus_outb(0x3c4, 0x02);
    bus_outb(0x3c5, 0x0f);
    bus_outb(0x3ce, 0x05);
    bus_outb(0x3cf, 0x00);
    bus_outb(0x3ce, 0x06);
    bus_outb(0x3cf, 0x05);
    bus_outb(0x3ce, 0x08);
    bus_outb(0x3cf, 0xff);
    return gb ? (uint32_t) (gb->vga.svga.vram - gb->vram) << 3 : 0;
}

static void
ramen_off_row(int option)
{
    uint32_t a;

    cfg_memory = option;
    card_reset();
    a = vga_all_planes();
    gb1024_gsp_write(gb, a >> 4, 0x1234, 0xffff);
    gb1024_gsp_write(gb, 0x060000e0 >> 4, 0x000f, 0xffff);
    bus_writeb(0xa0000, 0x00);
    CHECK(card_gsp_read(a) == 0x1234, "option %d, E0 0F: A0000 write left GSP %08Xh alone (%04X)", option, a, card_gsp_read(a));
    cfg_memory = 0;
}

static void row28_ramen_off(void) { ramen_off_row(0); }
static void row29_ramen_off_dram(void) { ramen_off_row(2); }

static void
row30_ramen_gr6(void)
{
    uint32_t a = vga_all_planes();

    gb1024_gsp_write(gb, a >> 4, 0x1234, 0xffff);
    gb1024_gsp_write(gb, 0x060000e0 >> 4, 0x000f, 0xffff);
    bus_outb(0x3ce, 0x06);
    bus_outb(0x3cf, 0x05);
    bus_outb(0x3cf, 0x01);
    bus_outb(0x3cf, 0x05);
    bus_writeb(0xa0000, 0x00);
    CHECK(card_gsp_read(a) == 0x1234, "E0 0F: GR6 05 01 05, A0000 write left GSP %08Xh alone (%04X)", a, card_gsp_read(a));

    gb1024_gsp_write(gb, 0x060000e0 >> 4, 0x0000, 0xffff);
    bus_writeb(0xa0000, 0x00);
    CHECK(card_gsp_read(a) == 0x0000, "E0 00: A0000 write reaches GSP %08Xh (%04X)", a, card_gsp_read(a));
}

/* Row 31: with 46E8h bit 3 clear the 82706 leaves the I/O bus, which the
   BIOS relies on when it looks for a second adapter at POST. */
static void
row31_vgaen_io(void)
{
    vga_on();
    bus_outb(0x3ce, 0x08);
    bus_outb(0x3cf, 0xaa);
    bus_outw(0x46e8, 0x0006);
    bus_outb(0x3cf, 0x55);
    CHECK(bus_inb(0x3cf) == 0xff, "06: 3CF answers nothing");
    bus_outw(0x46e8, 0x000e);
    CHECK(bus_inb(0x3cf) == 0xaa, "0E: GR8 kept AA, the write at 06 did not land");
}


/* Emulated seconds from the line timer's start to the next display
   interrupt, polling one scan line per call; -1 if none comes within two
   frames. */
static double
next_di(void)
{
    uint64_t t0 = (gb->line_timer.ts_integer << 32) | gb->line_timer.ts_frac;

    gb->gsp->ioregs[TMS34010_INTPEND] &= ~TMS34010_DI;
    for (int l = 0; l < 2 * 0x20d; l++) {
        gb1024_line_poll(gb);
        if (gb->gsp->ioregs[TMS34010_INTPEND] & TMS34010_DI) {
            uint64_t t1 = (gb->line_timer.ts_integer << 32) | gb->line_timer.ts_frac;

            return ((double) (t1 - t0) / 4294967296.0) / cpuclock;
        }
    }
    return -1.0;
}

/* Row 32: with clock code 2 latched the GSP's video timing runs from the
   82706's dot clock / 8, so a display interrupt (UG p. 9-13 / PDF 204)
   still comes once a frame, and the frame follows a Miscellaneous Output
   clock change. 640 x 480 timing: 100 VCLKs a line, 525 lines. */
static void
row32_code2_di(void)
{
    static const uint32_t hz[2] = { 25175000, 28322000 };
    static const uint8_t  misc[2] = { 0x63, 0x67 };

    vga_on();
    bus_outb(0x3c2, 0x63);
    tms34010_io_write(gb->gsp, TMS34010_HESYNC, 0x000b, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_HEBLNK, 0x000c, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_HSBLNK, 0x005c, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_HTOTAL, 0x0063, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_VESYNC, 0x0001, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_VEBLNK, 0x0022, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_VSBLNK, 0x0202, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_VTOTAL, 0x020c, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_DPYINT, 0x0131, 0xffff);
    tms34010_io_write(gb->gsp, TMS34010_DPYCTL, 0xc020, 0xffff);
    gb->gsp->ioregs[TMS34010_VCOUNT] = 0;

    /* The Hercules hand-back to the VGA: C0 <- 0Ah, then 02h. */
    gb1024_gsp_write(gb, 0x060000c0 >> 4, 0x000a, 0xffff);
    gb1024_gsp_write(gb, 0x060000c0 >> 4, 0x0002, 0xffff);

    for (int m = 0; m < 2; m++) {
        double want = 525.0 * 100.0 * 8.0 / (double) hz[m];
        double t;

        bus_outb(0x3c2, misc[m]);
        CHECK((gb->vclk * 8) == hz[m], "Misc %02X, code 2: VCLK %u Hz, want %u / 8", misc[m], (unsigned) gb->vclk, hz[m]);
        CHECK(timer_is_enabled(&gb->line_timer), "Misc %02X, code 2: line timer on", misc[m]);
        next_di();
        t = next_di();
        CHECK((t > want * 0.999) && (t < want * 1.001), "Misc %02X, code 2: DI every %.4f ms, want %.4f", misc[m], t * 1000.0, want * 1000.0);
    }

    bus_outb(0x3c2, 0x6b);
    CHECK(!timer_is_enabled(&gb->line_timer) && !gb->vclk, "Misc 6B (EXTCLK, not wired), code 2: VCLK stopped");
    gb1024_gsp_write(gb, 0x060000c0 >> 4, 0x0006, 0xffff);
    bus_outb(0x3c2, 0x67);
    CHECK((gb->vclk * 8) == 25175000, "code 6: Misc change leaves the TIGA clock alone");
}

int
main(int argc, char **argv)
{
    static uint32_t six_to_eight[64];

    plain_vga = (argc > 1) && !strcmp(argv[1], "--plain-vga");

    for (int c = 0; c < 64; c++)
        six_to_eight[c] = (c << 2) | (c >> 4);
    video_6to8 = six_to_eight;
    TIMER_USEC = (uint64_t) ((cpuclock / 1000000.0) * (double) (1ULL << 32));

    screen.w   = 2048;
    screen.h   = 2048;
    screen.dat = calloc(2048 * 2048, sizeof(uint32_t));
    for (int y = 0; y < 2048; y++)
        screen.line[y] = &screen.dat[y * 2048];
    test_monitor.target_buffer = &screen;

    if (plain_vga) {
        printf("Plain IBM VGA model (rows 3 and 7 must fail)\n");
        row("3. 46E8/102 VGA enable", row3_46e8);
        row("7. shared VRAM", row7_shared);
    } else {
        printf("Hercules GB1024 model\n");
        row("1. GSP address decode", row1_decode);
        row("2. memory probes", row2_probes);
        row("3. 46E8/102 VGA enable", row3_46e8);
        row("4. BIOS POST board set-up", row4_post);
        row("5. Bt473", row5_bt473);
        row("6. clocks and line rates", row6_clocks);
        row("7. shared VRAM", row7_shared);
        row("8. line renderer", row8_render);
        row("9. GSP stops VCLK in the line callback", row9_gsp_stops_vclk);
        row("10. close stops the card's timers", row10_close);

        cfg_memory = 2;
        printf("Hercules GB1024 model, 2 MB DRAM option\n");
        row("11. GSP address decode, DRAM option", row11_dram_decode);
        row("12. memory probes, DRAM option", row12_dram_probes);
        row("13. upper DRAM is not VRAM", row13_dram_not_vram);
        row("14. close frees the DRAM", row14_dram_close);
        cfg_memory = 0;

        printf("Hercules GB1024 model, display\n");
        row("15. interlaced field order", row15_interlace);
        row("16. 32 bpp byte order", row16_32bpp);
        row("17. Bt473 overlay", row17_overlay);
        row("18. Bt473 6-bit data at write time", row18_dac_width);
        row("19. C7000 byte read bus time", row19_slow_readb);
        row("20. C7000 word read bus time", row20_slow_readw);
        row("21. C7000 byte write bus time", row21_slow_writeb);
        row("22. C7000 word write bus time", row22_slow_writew);
        row("23. A0000 byte read bus time", row23_fast_readb);
        row("24. A0000 word read bus time", row24_fast_readw);
        row("25. A0000 byte write bus time", row25_fast_writeb);
        row("26. A0000 word write bus time", row26_fast_writew);
        row("27. VGA window per memory option", row27_vga_base);
        row("28. 82706 off the VRAM while the GSP owns it", row28_ramen_off);
        row("29. same with the DRAM option", row29_ramen_off_dram);
        row("30. GR6 map change keeps the 82706 off", row30_ramen_gr6);
        row("31. VGAEN off takes the 82706 off the I/O bus", row31_vgaen_io);
        row("32. code 2: display interrupts at the 82706 clock", row32_code2_di);
    }

    printf("rows run %d, rows failed %d, checks passed %d, checks failed %d\n", rows_run, rows_failed, pass_count, fail_count);
    if (plain_vga)
        return (rows_failed == rows_run) ? 0 : 1;
    return fail_count ? 1 : 0;
}
