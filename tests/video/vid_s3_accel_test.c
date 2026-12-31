/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tests of the S3 graphics engine, through its port and MMIO
 *          registers, on every chip vid_s3.c emulates.
 *
 *          The engine is included as C, for its private functions. The
 *          FIFO thread runs on the test's own thread. Every test runs on
 *          every chip, but is only asserted on the chips it lists: those
 *          whose S3 databook (or S3.TXT, below) states its rule, with the
 *          page or line cited at the test. -v lists every result per chip.
 *
 *          The Vision868, Vision968 and Trio64V2 books describe their
 *          changes against the Vision864, Vision964 and Trio64V+ books
 *          (Vision868 p. 1-1, Vision968 p. 1-1, Trio64V2 p. 1-5): a page
 *          cited from the older book also covers the newer chip, unless
 *          its own book changes the rule. For the 86C911, 86C924, 86C801,
 *          86C805 and 86C805i, which have no databook here, the rules come
 *          from S3.TXT in Finn Thoegersen's VGADOC, cited by line; it has
 *          the 86C928PCI as the PCI version of the 86C928 (line 14):
 *          https://pdos.csail.mit.edu/6.828/2018/readings/hardware/vgadoc/S3.TXT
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

#include "../../src/video/vid_s3.c"

#define VRAM_SIZE (2 << 20)

/* One bit per chip, for the chips a test is asserted on. */
#define C_911      (1 << 0)
#define C_924      (1 << 1)
#define C_928      (1 << 2)
#define C_928PCI   (1 << 3)
#define C_801      (1 << 4)
#define C_805      (1 << 5)
#define C_805I     (1 << 6)
#define C_964      (1 << 7)
#define C_968      (1 << 8)
#define C_864      (1 << 9)
#define C_868      (1 << 10)
#define C_TRIO32   (1 << 11)
#define C_TRIO64   (1 << 12)
#define C_TRIO64V  (1 << 13)
#define C_TRIO64V2 (1 << 14)
#define C_ALL          ((1 << 15) - 1)
#define C_SETUP_DECODE (C_964 | C_968 | C_864 | C_868 | C_TRIO32 | C_TRIO64)
#define C_VSE_DECODE   (C_TRIO64V | C_TRIO64V2)
#define C_DECODE       (C_SETUP_DECODE | C_VSE_DECODE)

typedef struct {
    int         chip;
    int         bit;
    const char *name;
    int         packed_mmio; /* As s3_init() sets it */
    int         max_bpp;     /* CR50 pixel length (S3.TXT lines 428, 433-435): none on the 911/924 */
} chip_t;

static const chip_t chips[] = {
    { S3_86C911,    C_911,      "911",       0, 8  },
    { S3_86C924,    C_924,      "924",       0, 8  },
    { S3_86C928,    C_928,      "928",       0, 32 },
    { S3_86C928PCI, C_928PCI,   "928PCI",    0, 32 },
    { S3_86C801,    C_801,      "801",       0, 16 },
    { S3_86C805,    C_805,      "805",       0, 16 },
    { S3_86C805I,   C_805I,     "805i",      0, 16 },
    { S3_VISION964, C_964,      "Vision964", 1, 32 },
    { S3_VISION968, C_968,      "Vision968", 1, 32 },
    { S3_VISION864, C_864,      "Vision864", 0, 32 },
    { S3_VISION868, C_868,      "Vision868", 1, 32 },
    { S3_TRIO32,    C_TRIO32,   "Trio32",    1, 32 },
    { S3_TRIO64,    C_TRIO64,   "Trio64",    1, 32 },
    { S3_TRIO64V,   C_TRIO64V,  "Trio64V+",  1, 32 },
    { S3_TRIO64V2,  C_TRIO64V2, "Trio64V2",  1, 32 }
};

#define NUM_CHIPS (sizeof(chips) / sizeof(chips[0]))
#define MAX_TESTS 80

double    cpuclock = 50000000.0;
uint64_t  tsc;
uint32_t *video_15to32, *video_16to32;
int       xga_active;
static uint8_t i2c_scl = 1, i2c_sda = 1, i2c_slave_sda = 1;

static s3_t      s3;
static uint8_t   vram[VRAM_SIZE + 4096]; /* As svga_init() allocates. */
static uint8_t   changed[(VRAM_SIZE >> 12) + 1];
static monitor_t monitor;
static int       fifo_waits;
static char      wake_event, not_full_event;

static int           verbose;
static int           failures;
static const chip_t *cur_chip;
static int           cur_bpp;
static int           asserted; /* The current test lists the current chip */
static int           cur_failed;
static int           num_tests;
static const char   *test_names[MAX_TESTS];
static char          results[MAX_TESTS][NUM_CHIPS];

// clang-format off
/* Outside the tested paths. */
void bt48x_hwcursor_draw(svga_t *svga, int displine) { abort(); }
void bt48x_ramdac_out(uint16_t addr, int rs2, int rs3, uint8_t val, void *priv, svga_t *svga) { abort(); }
uint8_t bt48x_ramdac_in(uint16_t addr, int rs2, int rs3, void *priv, svga_t *svga) { abort(); }
void bt48x_recalctimings(void *priv, svga_t *svga) { abort(); }
void att49x_ramdac_out(uint16_t addr, int rs2, uint8_t val, void *priv, svga_t *svga) { abort(); }
uint8_t att49x_ramdac_in(uint16_t addr, int rs2, void *priv, svga_t *svga) { abort(); }
void att498_ramdac_out(uint16_t addr, int rs2, uint8_t val, void *priv, svga_t *svga) { abort(); }
uint8_t att498_ramdac_in(uint16_t addr, int rs2, void *priv, svga_t *svga) { abort(); }
void ibm_rgb528_ramdac_out(uint16_t addr, int rs2, uint8_t val, void *priv, svga_t *svga) { abort(); }
uint8_t ibm_rgb528_ramdac_in(uint16_t addr, int rs2, void *priv, svga_t *svga) { abort(); }
void ibm_rgb528_recalctimings(void *priv, svga_t *svga) { abort(); }
void mu9c1880_ramdac_out(uint16_t addr, int rs2, uint8_t val, void *priv, svga_t *svga) { abort(); }
uint8_t mu9c1880_ramdac_in(uint16_t addr, int rs2, void *priv, svga_t *svga) { abort(); }
void sc1148x_ramdac_out(uint16_t addr, int rs2, uint8_t val, void *priv, svga_t *svga) { abort(); }
uint8_t sc1148x_ramdac_in(uint16_t addr, int rs2, void *priv, svga_t *svga) { abort(); }
void sc1502x_ramdac_out(uint16_t addr, uint8_t val, void *priv, svga_t *svga) { abort(); }
uint8_t sc1502x_ramdac_in(uint16_t addr, void *priv, svga_t *svga) { abort(); }
void sdac_ramdac_out(uint16_t addr, int rs2, uint8_t val, void *priv, svga_t *svga) { abort(); }
uint8_t sdac_ramdac_in(uint16_t addr, int rs2, void *priv, svga_t *svga) { abort(); }
void stg_ramdac_out(uint16_t addr, uint8_t val, void *priv, svga_t *svga) { abort(); }
uint8_t stg_ramdac_in(uint16_t addr, void *priv, svga_t *svga) { abort(); }
void tvp3026_ramdac_out(uint16_t addr, int rs2, int rs3, uint8_t val, void *priv, svga_t *svga) { abort(); }
uint8_t tvp3026_ramdac_in(uint16_t addr, int rs2, int rs3, void *priv, svga_t *svga) { abort(); }
void tvp3026_recalctimings(void *priv, svga_t *svga) { abort(); }
bool nmc93cxx_eeprom_read(nmc93cxx_eeprom_t *dev) { abort(); }
void nmc93cxx_eeprom_write(nmc93cxx_eeprom_t *dev, bool eecs, bool eesk, bool eedi) { abort(); }
void i2c_gpio_set(void *dev_handle, uint8_t scl, uint8_t sda) { i2c_scl = scl; i2c_sda = sda; }
uint8_t i2c_gpio_get_sda(void *dev_handle) { return i2c_sda && i2c_slave_sda; }
uint8_t i2c_gpio_get_scl(void *dev_handle) { return i2c_scl; }
uint8_t svga_in(uint16_t addr, void *priv) { abort(); }
uint8_t svga_read_linear(uint32_t addr, void *priv) { const svga_t *svga = priv; return svga->vram[addr & svga->vram_mask]; }
uint16_t svga_readw_linear(uint32_t addr, void *priv) { return svga_read_linear(addr, priv) | (svga_read_linear(addr + 1, priv) << 8); }
uint32_t svga_readl_linear(uint32_t addr, void *priv) { return svga_readw_linear(addr, priv) | ((uint32_t) svga_readw_linear(addr + 2, priv) << 16); }
void svga_write_linear(uint32_t addr, uint8_t val, void *priv) { svga_t *svga = priv; svga->vram[addr & svga->vram_mask] = val; }
void svga_writew_linear(uint32_t addr, uint16_t val, void *priv) { svga_write_linear(addr, val & 0xff, priv); svga_write_linear(addr + 1, val >> 8, priv); }
void svga_writel_linear(uint32_t addr, uint32_t val, void *priv) { svga_writew_linear(addr, val & 0xffff, priv); svga_writew_linear(addr + 2, val >> 16, priv); }
uint8_t xga_read_test(uint32_t addr, void *priv) { abort(); }
void xga_write_test(uint32_t addr, uint8_t val, void *priv) { abort(); }

/* Mappings only need their state, for the MMIO window; IRQs and timings don't matter here. */
void mem_mapping_enable(mem_mapping_t *map) { map->enable = 1; }
void mem_mapping_disable(mem_mapping_t *map) { map->enable = 0; }
void mem_mapping_set_addr(mem_mapping_t *map, uint32_t base, uint32_t size) { map->base = base; map->size = size; map->enable = 1; }
void mem_mapping_set_handler(mem_mapping_t *map, uint8_t (*read_b)(uint32_t addr, void *priv),
                             uint16_t (*read_w)(uint32_t addr, void *priv),
                             uint32_t (*read_l)(uint32_t addr, void *priv),
                             void (*write_b)(uint32_t addr, uint8_t val, void *priv),
                             void (*write_w)(uint32_t addr, uint16_t val, void *priv),
                             void (*write_l)(uint32_t addr, uint32_t val, void *priv)) { }
void pci_irq(uint8_t slot, uint8_t pci_int, int level, int set, uint8_t *irq_state) { }
static int dac_writes;  /* Writes that reach the DAC (3C6h-3C9h) */
static int attr_writes; /* Writes that reach the attribute controller (3C0h-3C1h) */
void svga_out(uint16_t addr, uint8_t val, void *priv) {
    svga_t *svga = priv;
    dac_writes  += (addr >= 0x3c6) && (addr <= 0x3c9);
    attr_writes += (addr == 0x3c0) || (addr == 0x3c1);
    /* The GDC index/data registers and GR06's window remap, as the real
       svga_out() does them (vid_svga.c): the CR53 MMIO window test exercises
       that remap, which is what re-enables the VGA window behind the MMIO
       window. */
    if (addr == 0x3ce)
        svga->gdcaddr = val;
    else if (addr == 0x3cf) {
        if (((svga->gdcaddr & 15) == 6) && ((svga->gdcreg[6] ^ val) & 0x0c)) {
            switch (val & 0xc) {
                case 0x0:
                    mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
                    svga->banked_mask = 0xffff;
                    break;
                case 0x4:
                    mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
                    svga->banked_mask = 0xffff;
                    break;
                case 0x8:
                    mem_mapping_set_addr(&svga->mapping, 0xb0000, 0x08000);
                    svga->banked_mask = 0x7fff;
                    break;
                case 0xc:
                    mem_mapping_set_addr(&svga->mapping, 0xb8000, 0x08000);
                    svga->banked_mask = 0x7fff;
                    break;
            }
        }
        svga->gdcreg[svga->gdcaddr & 15] = val;
    }
}
void svga_recalctimings(svga_t *svga) { }
void svga_vert_int_crtc_write(svga_t *svga) { }
int svga_vert_int_active(const svga_t *svga) { return 0; }
uint64_t plat_timer_read(void) { return 0; }
// clang-format on

/* The ports as vid_s3.c registers them, per chip. */
static struct {
    uint8_t (*inb)(uint16_t port, void *priv);
    uint16_t (*inw)(uint16_t port, void *priv);
    void (*outb)(uint16_t port, uint8_t val, void *priv);
    void (*outw)(uint16_t port, uint16_t val, void *priv);
    void (*outl)(uint16_t port, uint32_t val, void *priv);
} io[0x10000];

/* B2E8h's handlers as io.c keeps them: a list per port, from which io_removehandler() takes
   only a match (io.c compares all six handlers; the write handlers and priv tell vid_s3.c's
   sets apart). */
#define B2E8_MAX 4
static struct {
    void (*outb)(uint16_t port, uint8_t val, void *priv);
    void (*outw)(uint16_t port, uint16_t val, void *priv);
    void (*outl)(uint16_t port, uint32_t val, void *priv);
    void *priv;
} b2e8[B2E8_MAX];
static int b2e8_num;

static int
is_b2e8(uint16_t base, uint16_t size)
{
    return (base <= 0xb2e8) && ((base + size) > 0xb2e8);
}

void
io_sethandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t port, void *priv),
              uint16_t (*inw)(uint16_t port, void *priv), uint32_t (*inl)(uint16_t port, void *priv),
              void (*outb)(uint16_t port, uint8_t val, void *priv),
              void (*outw)(uint16_t port, uint16_t val, void *priv),
              void (*outl)(uint16_t port, uint32_t val, void *priv), void *priv)
{
    for (int i = 0; i < size; i++) {
        io[base + i].inb  = inb;
        io[base + i].inw  = inw;
        io[base + i].outb = outb;
        io[base + i].outw = outw;
        io[base + i].outl = outl;
    }
    if (is_b2e8(base, size) && (b2e8_num < B2E8_MAX)) {
        b2e8[b2e8_num].outb   = outb;
        b2e8[b2e8_num].outw   = outw;
        b2e8[b2e8_num].outl   = outl;
        b2e8[b2e8_num++].priv = priv;
    }
}

void
io_removehandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t port, void *priv),
                 uint16_t (*inw)(uint16_t port, void *priv), uint32_t (*inl)(uint16_t port, void *priv),
                 void (*outb)(uint16_t port, uint8_t val, void *priv),
                 void (*outw)(uint16_t port, uint16_t val, void *priv),
                 void (*outl)(uint16_t port, uint32_t val, void *priv), void *priv)
{
    memset(&io[base], 0, size * sizeof(io[0]));
    if (is_b2e8(base, size)) {
        for (int i = 0; i < b2e8_num; i++) {
            if ((b2e8[i].outb == outb) && (b2e8[i].outw == outw) && (b2e8[i].outl == outl) && (b2e8[i].priv == priv)) {
                b2e8[i] = b2e8[--b2e8_num];
                break;
            }
        }
    }
}

static float
test_clock(int clock, void *priv)
{
    return 40000000.0f;
}

/* Run the FIFO thread's loop once: its second wait for work ends it. */
static void
drain(void)
{
    fifo_waits         = 0;
    s3.fifo_thread_run = 1;
    mach64_fifo_thread(&s3);
}

void
thread_set_event(event_t *event)
{
}
void
thread_reset_event(event_t *event)
{
}

int
thread_wait_event(event_t *event, int timeout)
{
    if (event == s3.wake_fifo_thread) {
        if (++fifo_waits > 1)
            s3.fifo_thread_run = 0;
    } else
        drain(); /* Waiting for room or for the engine to go idle. */
    return 0;
}

static void
check(int cond, const char *fmt, ...)
{
    va_list ap;

    if (cond)
        return;
    cur_failed = 1;
    if (!asserted && !verbose)
        return;
    fprintf(stderr, "%s: %s, %d bpp: ", asserted ? "FAIL" : "differs", cur_chip->name, cur_bpp);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    if (asserted)
        failures++;
}

static void
crtc_w(uint8_t index, uint8_t val)
{
    s3_out(0x3d4, index, &s3);
    s3_out(0x3d5, val, &s3);
}

static uint8_t
crtc_r(uint8_t index)
{
    s3_out(0x3d4, index, &s3);
    return s3_in(0x3d5, &s3);
}

/* As the I/O bus does it: a port without a word handler takes two byte accesses. */
static void
port_w(uint16_t port, uint16_t val)
{
    if (io[port].outw)
        io[port].outw(port, val, &s3);
    else if (io[port].outb) {
        io[port].outb(port, val, &s3);
        if (io[port + 1].outb)
            io[port + 1].outb(port + 1, val >> 8, &s3);
    }
}

static void
port_l(uint16_t port, uint32_t val)
{
    if (io[port].outl)
        io[port].outl(port, val, &s3);
    else {
        port_w(port, val);
        port_w(port + 2, val >> 16);
    }
}

static uint16_t
port_r(uint16_t port)
{
    uint16_t val = 0xffff;

    drain();
    if (io[port].inw)
        val = io[port].inw(port, &s3);
    else if (io[port].inb) {
        /* Reading the high byte of BEE8h advances READ_SEL. */
        val = io[port].inb(port, &s3);
        val |= (io[port + 1].inb ? io[port + 1].inb(port + 1, &s3) : 0xff) << 8;
    }
    return val;
}

/* A doubleword store into the MMIO window that vid_s3.c maps for the chip. */
static void
mmio_l(uint32_t addr, uint32_t val)
{
    const mem_mapping_t *map = &s3.mmio_mapping;

    check(map->enable && (addr >= map->base) && (addr < map->base + map->size), "no MMIO at %05X", addr);
    if (map->enable)
        s3_accel_write_l(addr, val, &s3);
}

static void
mmio_w(uint32_t addr, uint16_t val)
{
    const mem_mapping_t *map = &s3.mmio_mapping;

    check(map->enable && (addr >= map->base) && (addr < map->base + map->size), "no MMIO at %05X", addr);
    if (map->enable)
        s3_accel_write_w(addr, val, &s3);
}

static uint32_t
pix(int x, int y)
{
    uint32_t addr = (y * s3.width + x) * (cur_bpp / 8);

    drain();
    switch (cur_bpp) {
        case 8:
            return vram[addr];
        case 16:
            return vram[addr] | (vram[addr + 1] << 8);
        default:
            return vram[addr] | (vram[addr + 1] << 8) | (vram[addr + 2] << 16) | ((uint32_t) vram[addr + 3] << 24);
    }
}

/* In 32 bpp a colour takes two word writes, low half first (RSF, BEE8h index E bit 4). */
static void
color_w(uint16_t port, uint32_t val)
{
    port_w(port, val);
    if (cur_bpp == 32)
        port_w(port, val >> 16);
}

/* The bits of a pixel at the current depth. */
static uint32_t
depth_mask(void)
{
    return (cur_bpp == 32) ? 0xffffffff : ((1 << cur_bpp) - 1);
}

/* A colour that fits the depth. */
static uint32_t
color(void)
{
    return 0x00c3a5e1 & depth_mask();
}

/* Rectangle fill solid as in Trio32/64 13.3.3.3 (p. 13-12), up to the height and the command. */
static void
rect_start(int x, int y, int width)
{
    port_w(0xbae8, 0x0027); /* FRGD_MIX: FRGD_COLOR, NEW */
    color_w(0xa6e8, color());
    port_w(0xbee8, 0xa000); /* PIX_CNTL: FRGD_MIX selects */
    port_w(0x86e8, x);
    port_w(0x82e8, y);
    port_w(0x96e8, width - 1); /* MAJ_AXIS_PCNT */
}

/* A 1024-pixel-wide enhanced mode as a driver sets it, with standard MMIO and open scissors. */
static void
card_setup(const chip_t *c, int bpp)
{
    svga_t *svga = &s3.svga;

    memset(&s3, 0, sizeof(s3));
    memset(vram, 0, sizeof(vram));
    monitor.mon_changeframecount = 2;
    svga->priv                   = &s3;
    svga->monitor                = &monitor;
    svga->vram                   = vram;
    svga->changedvram            = changed;
    svga->vram_max               = VRAM_SIZE;
    svga->decode_mask            = VRAM_SIZE - 1;
    svga->getclock               = test_clock;
    svga->miscout                = 0x01; /* CRTC at 3D4h */
    svga->bpp                    = bpp;
    svga->hdisp_old              = 1024;
    svga->dispend                = 768;
    s3.chip                      = c->chip;
    s3.packed_mmio               = c->packed_mmio;
    s3.vram_mask                 = VRAM_SIZE - 1;
    s3.accel_start               = s3_accel_start;
    s3.wake_fifo_thread          = &wake_event;
    s3.fifo_not_full_event       = &not_full_event;
    s3.mmio_mapping.base         = 0xa0000; /* As s3_init() adds it */
    s3.mmio_mapping.size         = 0x10000;
    s3.accel.setup_md            = 0x0008; /* AD DEC starts set, as in s3_init(). */
    s3.vse_3c3                   = 1;      /* V+/V2 VGA ENB starts set. */
    s3.pci_regs[PCI_REG_COMMAND] = 7;

    memset(io, 0, sizeof(io));
    s3_update_decoding(&s3);
    crtc_w(0x38, 0x48); /* Unlock the S3 registers */
    crtc_w(0x39, 0xa5);
    crtc_w(0x40, 0x01); /* Enhanced register access */
    crtc_w(0x50, (bpp == 32) ? 0x30 : ((bpp == 16) ? 0x10 : 0x00));
    crtc_w(0x53, 0x10); /* Standard MMIO */
    s3_accel_out(0x4ae8, 0x01, &s3);
    s3_recalctimings(svga);

    port_w(0xbee8, 0x1000); /* SCISSORS_T */
    port_w(0xbee8, 0x2000); /* SCISSORS_L */
    port_w(0xbee8, 0x3000 | 767);
    port_w(0xbee8, 0x4000 | 1023);
    port_w(0xbee8, 0xe000); /* MULT_MISC */
    port_w(0xaae8, 0xffff); /* WRT_MASK */
    if (bpp == 32)
        port_w(0xaae8, 0xffff);
    drain();

    cur_chip = c;
    cur_bpp  = bpp;
}

/* Run a test on every chip at each depth it has; assert it on the chips in `asserted_on`. */
static void
run(const char *name, void (*test)(void), int asserted_on)
{
    static const int depths[] = { 8, 16, 32 };

    test_names[num_tests] = name;
    for (size_t i = 0; i < NUM_CHIPS; i++) {
        char result = '-';

        for (size_t d = 0; d < sizeof(depths) / sizeof(depths[0]); d++) {
            if (depths[d] > chips[i].max_bpp)
                continue;
            card_setup(&chips[i], depths[d]);
            asserted   = !!(asserted_on & chips[i].bit);
            cur_failed = 0;
            test();
            if (cur_failed)
                result = asserted ? 'F' : 'x';
            else if (result == '-')
                result = 'o';
        }
        results[num_tests][i] = result;
    }
    num_tests++;
}

static void
print_matrix(void)
{
    printf("%-24s", "");
    for (size_t i = 0; i < NUM_CHIPS; i++)
        printf(" %-9s", chips[i].name);
    printf("\n");
    for (int t = 0; t < num_tests; t++) {
        printf("%-24s", test_names[t]);
        for (size_t i = 0; i < NUM_CHIPS; i++)
            printf(" %-9c", results[t][i]);
        printf("\n");
    }
    printf("o = passes, F = fails, x = fails on a chip the test isn't asserted on\n");
}

static void
test_pc98_wab_b_readback(void)
{
    asserted = 1;
    card_setup(&chips[2], 8);
    s3.card_type = S3_PC9801_85;
    pc98_wab_b_init_registers(&s3);

    pc98_wab_b_out(0xfa2, 2, &s3);
    pc98_wab_b_out(0xfa3, 0, &s3);
    check(pc98_wab_b_in(0xfa3, &s3) == 0xff, "WAB-B register 02h after writing zero");
    check(pc98_s3_readb(0xdf002, &s3) == 0xff, "WAB-B POS before enable");
    pc98_s3_writeb(0xdf002, 1, &s3);
    check(pc98_s3_readb(0xdf002, &s3) == 0xff, "WAB-B POS after enable");
    check(pc98_s3_readw(0xdf2b8, &s3) == 0x0002, "WAB-B initial FRGD_MIX");
    check(pc98_s3_readw(0xdf2b4, &s3) == 0x0007, "WAB-B initial BKGD_MIX");
    check(pc98_s3_readw(0xdf248, &s3) == 0x0002, "WAB-B initial ADVFUNC_CNTL");
    pc98_s3_writew(0xdf2bc, 0xf005, &s3);
    check(pc98_s3_readw(0xdf2bc, &s3) == 0xa080, "WAB-B initial PIX_CNTL");

    /* Supply the captured contents explicitly, including MULT_MISC after card_setup's WRT_MASK. */
    static const uint16_t regs[] = { 0x0f6f, 0x1c42, 0x22e4, 0x3798, 0x4920, 0xa080, 0xe000, 0x120b };
    for (unsigned i = 0; i < 7; i++)
        pc98_s3_writew(0xdf2bc, regs[i], &s3);
    pc98_s3_writew(0xdf298, regs[7], &s3);
    for (unsigned i = 0; i < 8; i++) {
        pc98_s3_writew(0xdf2bc, 0xf000 | i, &s3);
        uint16_t value = pc98_s3_readw(0xdf2bc, &s3);
        check(value == regs[i], "WAB-B direct READ_SEL %u: %04x, expected %04x", i, value, regs[i]);
    }
    pc98_s3_writew(0xdf2bc, 0xf000, &s3);
    for (unsigned i = 0; i < 8; i++) {
        uint16_t value = pc98_s3_readw(0xdf2bc, &s3);
        check(value == regs[i], "WAB-B sequential READ_SEL %u: %04x, expected %04x", i, value, regs[i]);
    }
    check(pc98_s3_readw(0xdf2bc, &s3) == regs[0], "WAB-B READ_SEL wraps to zero");

    pc98_s3_writew(0xdf2b8, 0x0027, &s3);
    check(pc98_s3_readw(0xdf2b8, &s3) == 0x0027, "WAB-B FRGD_MIX word");
    crtc_w(0x40, 0x08);
    pc98_s3_writew(0xdf2bc, 0xa000, &s3);
    pc98_s3_writew(0xdf2b8, 0x0000, &s3);
    check(pc98_s3_readw(0xdf2b8, &s3) == 0xffff, "WAB-B disabled FRGD_MIX");
    crtc_w(0x40, 0x01);
    check(pc98_s3_readw(0xdf2b8, &s3) == 0x0027, "WAB-B disabled write changed FRGD_MIX");
    pc98_s3_writeb(0xdf002, 0, &s3);
    check(pc98_s3_readw(0xdf2b8, &s3) == 0xffff, "WAB-B POS disable");
    check(pc98_s3_readb(0xdf002, &s3) == 0xff, "WAB-B POS after disable");
}

static void
test_pc98_linear_window(void)
{
    asserted = 1;
    card_setup(&chips[2], 8);
    s3.card_type = S3_PC9821AP2;
    mem_mapping_disable(&s3.mmio_mapping); /* The onboard card initializes with this off. */

    /* NT 3.5 selects bank 15 to upload the cursor at VRAM offset FFC00h. */
    pc98_s3_writew(0xf801d4, 0xf05a, &s3);
    pc98_s3_writew(0xf801d4, 0x1058, &s3);
    check(!s3.svga.mapping.enable, "unselected 64 KiB aperture stays disabled");
    s3_pc98_set_window(&s3, true, 0);
    check(s3.svga.mapping.enable && s3.svga.mapping.base == 0xf00000 && s3.svga.mapping.size == 0x10000 &&
          !s3.linear_mapping.enable && s3.svga.fb_only, "Ap2 banked window at F00000h");
    s3.svga.chain4 = 8;
    pc98_s3_writew(0xf801d4, 0x0f35, &s3);
    check(s3_decode_addr(&s3.svga, 0xf0fc00, 1) == 0xffc00, "bank 15 cursor upload");
    pc98_s3_writew(0xf801d4, 0x0058, &s3);
    check(!s3.svga.mapping.enable && !s3.svga.fb_only, "CR58 closes the banked window");
    pc98_s3_writew(0xf801d4, 0x1058, &s3);
    s3_pc98_set_window(&s3, false, 0);
    check(!s3.svga.mapping.enable && !s3.svga.fb_only, "controller closes the banked window");

    /* Windows 3.1 ACCH8J uses the same bank through the local-bus window. */
    s3_pc98_set_window(&s3, true, 0xf0000000);
    pc98_s3_writew(0xf0f801d4, 0x405a, &s3);
    check(s3.svga.mapping.enable && s3.svga.mapping.base == 0xf0400000 &&
          s3.svga.mapping.size == 0x10000 && !s3.linear_mapping.enable, "Ap2 high banked window");
    check(s3_decode_addr(&s3.svga, 0xf040fc00, 1) == 0xffc00, "local-bus cursor upload");
    pc98_s3_writew(0xf0f801d4, 0x1258, &s3);
    check(!s3.svga.mapping.enable && s3.linear_mapping.enable, "wide window replaces banked aperture");
    s3_pc98_set_window(&s3, false, 0);

    /* Program the 86C928 through the NEC register window, as ACCMXX does. */
    pc98_s3_writew(0xf0f801d4, 0x1258, &s3);
    pc98_s3_writew(0xf0f801d4, 0x405a, &s3);
    pc98_s3_writew(0xf0f801d4, 0x0059, &s3);
    check(!s3.linear_mapping.enable && !s3.svga.fb_only, "unselected PC-98 framebuffer is disabled");

    s3_pc98_set_window(&s3, true, 0xf0000000);
    check(s3.linear_mapping.enable && s3.svga.fb_only, "PC-98 framebuffer is enabled");
    check(s3.linear_mapping.base == 0xf0400000 && s3.linear_mapping.size == 0x200000,
          "PC-98 framebuffer uses F0400000h and a two-megabyte aperture");
    check(!s3.svga.mapping.enable && !s3.mmio_mapping.enable, "PC-98 avoids the generic low VGA windows");

    s3_pc98_set_window(&s3, true, 0xfc000000);
    check(s3.linear_mapping.enable && s3.linear_mapping.base == 0xfc400000,
          "PC-98 framebuffer follows the controller's high byte");
    pc98_s3_writew(0xfcf801d4, 0x0258, &s3);
    check(!s3.linear_mapping.enable && !s3.svga.fb_only, "CR58 disables the PC-98 framebuffer");

    pc98_s3_writew(0xfcf801d4, 0x1158, &s3);
    check(s3.linear_mapping.enable && s3.linear_mapping.size == 0x100000,
          "CR58 sets the PC-98 framebuffer aperture size");
    s3_pc98_set_window(&s3, false, 0);
    check(!s3.linear_mapping.enable && !s3.svga.fb_only, "controller reset disables the PC-98 framebuffer");
}

/* After the card's init and the BIOS enabling I/O in the PCI command register, a word write to
   B2E8h (COLOR_CMP) reaches the card once. As io.c's outw() dispatches it: once per handler with
   a word handler, and once as two byte writes if a handler has only byte handlers. A leftover
   set of handlers made it twice, which in 32 bpp swapped the RSF halves. Run once, on the
   Trio64V+ without ROM, outside the per-chip matrix. */
static void
test_init_io(void)
{
    s3_t *dev;
    int   n     = 0;
    int   bytes = 0;

    cur_chip = &chips[13];
    cur_bpp  = 8;
    asserted = 1;
    b2e8_num = 0;
    dev      = s3_trio64vplus_onboard_pci_device.init(&s3_trio64vplus_onboard_pci_device);
    s3_pci_write(0, PCI_REG_COMMAND, 1, PCI_COMMAND_IO | PCI_COMMAND_MEM, dev);
    for (int i = 0; i < b2e8_num; i++) {
        if (b2e8[i].outw)
            n++;
        else if (b2e8[i].outb)
            bytes = 1;
    }
    check(dev->chip == S3_TRIO64V, "init set chip %d", dev->chip);
    check((n + bytes) == 1, "a word write to B2E8h runs %d times (%d word handlers)", n + bytes, n);
}

static void
check_mapped_bank(uint8_t expected, const char *what)
{
    const uint32_t addr = (uint32_t) expected << 16; /* These tests select chain-4. */

    check(s3.svga.write_bank == addr && s3.svga.read_bank == addr && s3_decode_addr(&s3.svga, 0, 1) == addr && s3_decode_addr(&s3.svga, 0, 0) == addr,
          "%s: bank %02X should map to %08X, write bank is %08X", what, expected, addr, s3.svga.write_bank);
}

static void
check_bank(uint8_t expected, const char *what)
{
    check_mapped_bank(expected, what);
    check(s3.bank == expected, "%s: computed bank is %02X, not %02X", what, s3.bank, expected);
}

static void
bank_setup(int enhanced)
{
    s3.svga.gdcreg[6]  = 0x04;                   /* 64 KB at A0000h; enhanced mode forces the same map mode. */
    s3.svga.crtc[0x3a] = enhanced ? 0x10 : 0x00; /* Enhanced 8bpp path; see the recalc comment below. */
    s3.svga.lowres     = 0;
    crtc_w(0x31, enhanced ? 0x09 : 0x01);
    crtc_w(0x35, 0x00);
    crtc_w(0x51, 0x00);
    crtc_w(0x6a, 0x02);
    s3.svga.seqaddr = 4;
    s3_out(0x3c5, 0x08, &s3); /* Chain-4, and apply its bank shift. */
    check_mapped_bank(0x02, "bank setup");
}

/* CR6A takes priority over later CR35/CR51 writes in normal and enhanced
   modes; zero falls back to the old bank fields (Trio32/64 CR6A, Vision864
   CR6A, Vision964 CR6A). */
static void
test_bank_priority(void)
{
    if (cur_chip->chip < S3_VISION964)
        return;

    for (int enhanced = 0; enhanced <= 1; enhanced++) {
        bank_setup(enhanced);
        crtc_w(0x35, 0x05);
        check_bank(0x02, enhanced ? "enhanced CR35 priority" : "normal CR35 priority");
        crtc_w(0x51, 0x0c);
        check_bank(0x02, enhanced ? "enhanced CR51 priority" : "normal CR51 priority");
        crtc_w(0x6a, 0x00);
        check_bank(0x35, enhanced ? "enhanced zero fallback" : "normal zero fallback");
    }
}

/* Model the existing non-enhanced recalculation side effect of a changed CR31
   write with bit 0 clear. The acceleration harness stubs recalculation, so the
   normal-mode test applies that side effect itself. The enhanced setup selects
   CR3A bit 4 with lowres clear (enhanced_8bpp_modes): both old recalculation
   implementations then leave the banks alone, so the CR31 write handler itself
   must clear them and this case is checked without the model. */
static void
bank_model_recalc_disable(int enhanced)
{
    if (!enhanced) {
        s3.svga.write_bank = 0;
        s3.svga.read_bank  = 0;
    }
}

/* Bit 0 gates bank writes immediately, including a same-value CR6A rewrite
   (whose old == new tail skips recalculation), and re-enabling restores the
   selected page on the CR31 write itself, in normal and enhanced modes. */
static void
test_bank_enable_write(void)
{
    if (cur_chip->chip < S3_VISION964)
        return;

    for (int enhanced = 0; enhanced <= 1; enhanced++) {
        const uint8_t off = enhanced ? 0x08 : 0x00;
        const uint8_t on  = enhanced ? 0x09 : 0x01;

        bank_setup(enhanced);
        crtc_w(0x31, off);
        bank_model_recalc_disable(enhanced);
        check_mapped_bank(0x00, enhanced ? "enhanced bit 0 clear on write" : "normal bit 0 clear");
        crtc_w(0x31, on);
        check_mapped_bank(0x02, enhanced ? "enhanced re-enable" : "normal re-enable");

        crtc_w(0x31, off);
        bank_model_recalc_disable(enhanced);
        check_mapped_bank(0x00, enhanced ? "enhanced second bit 0 clear" : "normal second bit 0 clear");
        crtc_w(0x6a, 0x02); /* Same value: the generic recalc tail is skipped. */
        check_mapped_bank(0x00, enhanced ? "enhanced same-value rewrite" : "normal same-value rewrite");
    }
}

/* CR35, CR51 and CR6A read back their own bits, not the computed bank. */
static void
test_bank_readback(void)
{
    if (cur_chip->chip < S3_VISION964)
        return;

    bank_setup(0);
    crtc_w(0x35, 0x05);
    crtc_w(0x51, 0x08);
    crtc_w(0x6a, 0x12); /* Last: the old computed bank cannot alias CR35/CR51. */
    check(crtc_r(0x35) == 0x05, "CR35 readback is %02X, not 05h", crtc_r(0x35));
    check(crtc_r(0x51) == 0x08, "CR51 readback is %02X, not 08h", crtc_r(0x51));
    check(crtc_r(0x6a) == 0x12, "CR6A readback is %02X, not 12h", crtc_r(0x6a));
    crtc_w(0x35, 0x05); /* Same value: old code still changes its computed bank. */
    check(crtc_r(0x6a) == 0x12, "CR6A readback after CR35 is %02X, not 12h", crtc_r(0x6a));
    crtc_w(0x6a, 0x00);
    check(crtc_r(0x6a) == 0x00, "CR6A zero readback is %02X", crtc_r(0x6a));
    check_bank(0x25, "readback fallback");
}

/* Visionx64/x68 use CR6A bits 6-0. The Trios use bits 5-0;
   a bit outside that field does not take priority over the old bank fields. */
static void
test_bank_masks(void)
{
    int wide;

    if (cur_chip->chip < S3_VISION964)
        return;

    wide = (cur_chip->chip == S3_VISION864) || (cur_chip->chip == S3_VISION868) || (cur_chip->chip == S3_VISION964) || (cur_chip->chip == S3_VISION968);
    bank_setup(0);
    crtc_w(0x35, 0x05);
    crtc_w(0x51, 0x00);
    crtc_w(0x6a, 0x40);
    check_bank(wide ? 0x40 : 0x05, wide ? "Vision bit 6" : "narrow bit 6 is outside CR6A");
    crtc_w(0x6a, 0x80);
    check_bank(0x05, "bit 7 is outside CR6A on every chip");
    crtc_w(0x6a, 0x7f);
    check_bank(wide ? 0x7f : 0x3f, wide ? "Vision mask 7Fh" : "narrow mask 3Fh");
}

/* CR33 bit 4 disables writes to the RAMDAC, 3C6h-3C9h: 86C928 p. 7-3, Vision864 p. 15-3, Trio32/64
   p. 15-4, Trio64V+ pp. 14-2 and 17-5, S3.TXT line 171. A real Trio64V+ drops all four. */
static void
test_dac_lock(void)
{
    for (int lock = 0; lock <= 1; lock++) {
        crtc_w(0x33, lock ? 0x10 : 0x00);
        for (uint16_t port = 0x3c6; port <= 0x3c9; port++) {
            dac_writes = 0;
            s3_out(port, 0x0f, &s3);
            check(dac_writes == !lock, "CR33 bit 4 = %d: a write to %03Xh reaches the DAC %d times", lock, port, dac_writes);
        }
    }
}

/* CR35 bit 5 (LOCK HTMG) and bit 4 (LOCK VTMG) lock the timing registers:
   86C928 pp. 7-5, Trio32/64 Table 12-1, Trio64V+ Table 14-1, Vision864
   Table 10-1, Vision964 Table 10-1. HTMG locks CR0-CR5 and CR17 bit 2; VTMG
   locks CR6, CR7 bits 7/5/3/2/0, CR9 bit 5, CR10, CR11 bits 3-0, CR15 and
   CR16. */
static void
test_timing_locks(void)
{
    svga_t *svga = &s3.svga;

    /* CR35 bit 5 (LOCK HTMG): CR0-CR5 fully locked, CR17 bit 2 locked. */
    for (int lock = 0; lock <= 1; lock++) {
        /* Set known initial values while unlocked. */
        crtc_w(0x35, 0x00);
        for (uint8_t reg = 0x00; reg <= 0x05; reg++)
            crtc_w(reg, 0x00);
        crtc_w(0x17, 0x00);
        crtc_w(0x06, 0x00);
        /* Enable the lock and try to write new values. */
        crtc_w(0x35, lock ? 0x20 : 0x00);
        for (uint8_t reg = 0x00; reg <= 0x05; reg++) {
            crtc_w(reg, 0xff);
            check(svga->crtc[reg] == (lock ? 0x00 : 0xff),
                  "CR35 bit 5 = %d: CR%02X is %02X", lock, reg, svga->crtc[reg]);
        }
        /* CR17: only bit 2 is locked; the other bits stay writable. */
        crtc_w(0x17, 0xff);
        check(svga->crtc[0x17] == (lock ? 0xfb : 0xff),
              "CR35 bit 5 = %d: CR17 is %02X", lock, svga->crtc[0x17]);
        /* CR6 is a vertical timing register, not locked by HTMG. */
        crtc_w(0x06, 0xff);
        check(svga->crtc[0x06] == 0xff,
              "CR35 bit 5 = %d: CR6 is %02X (not an HTMG register)", lock, svga->crtc[0x06]);
    }
    crtc_w(0x35, 0x00);

    /* CR35 bit 4 (LOCK VTMG): CR6, CR10, CR15, CR16 fully locked;
       CR7 bits 7/5/3/2/0, CR9 bit 5, CR11 bits 3-0 locked. */
    for (int lock = 0; lock <= 1; lock++) {
        /* Set known initial values while unlocked. */
        crtc_w(0x35, 0x00);
        crtc_w(0x06, 0x00);
        crtc_w(0x10, 0x00);
        crtc_w(0x15, 0x00);
        crtc_w(0x16, 0x00);
        crtc_w(0x07, 0x00);
        crtc_w(0x09, 0x00);
        crtc_w(0x11, 0x00);
        crtc_w(0x00, 0x00);
        /* Enable the lock and try to write new values. */
        crtc_w(0x35, lock ? 0x10 : 0x00);
        crtc_w(0x06, 0xff);
        check(svga->crtc[0x06] == (lock ? 0x00 : 0xff),
              "CR35 bit 4 = %d: CR6 is %02X", lock, svga->crtc[0x06]);
        crtc_w(0x10, 0xff);
        check(svga->crtc[0x10] == (lock ? 0x00 : 0xff),
              "CR35 bit 4 = %d: CR10 is %02X", lock, svga->crtc[0x10]);
        crtc_w(0x15, 0xff);
        check(svga->crtc[0x15] == (lock ? 0x00 : 0xff),
              "CR35 bit 4 = %d: CR15 is %02X", lock, svga->crtc[0x15]);
        crtc_w(0x16, 0xff);
        check(svga->crtc[0x16] == (lock ? 0x00 : 0xff),
              "CR35 bit 4 = %d: CR16 is %02X", lock, svga->crtc[0x16]);
        /* CR7: bits 7/5/3/2/0 locked (mask 0xAD), bits 6/4/1 writable. */
        crtc_w(0x07, 0xff);
        check(svga->crtc[0x07] == (lock ? 0x52 : 0xff),
              "CR35 bit 4 = %d: CR7 is %02X", lock, svga->crtc[0x07]);
        /* CR9: only bit 5 locked. */
        crtc_w(0x09, 0xff);
        check(svga->crtc[0x09] == (lock ? 0xdf : 0xff),
              "CR35 bit 4 = %d: CR9 is %02X", lock, svga->crtc[0x09]);
        /* CR11: bits 3-0 locked, bits 7-4 writable. Use 0x7F (bit 7 clear)
           so the CR11 bit 7 protect does not block the CR0 check below. */
        crtc_w(0x11, 0x7f);
        check(svga->crtc[0x11] == (lock ? 0x70 : 0x7f),
              "CR35 bit 4 = %d: CR11 is %02X", lock, svga->crtc[0x11]);
        /* CR0 is a horizontal timing register, not locked by VTMG. */
        crtc_w(0x00, 0xff);
        check(svga->crtc[0x00] == 0xff,
              "CR35 bit 4 = %d: CR0 is %02X (not a VTMG register)", lock, svga->crtc[0x00]);
    }
    crtc_w(0x35, 0x00);
}

/* CR33 bit 1 (DIS VDE) releases CR7 bits 1 and 6 from the CR11 bit 7 write
   protect: 86C928 p. 7-3, Trio32/64 p. 12-1, Trio64V+ p. 14-1, Vision864/964
   p. 10-1. Without DIS VDE, CR11 bit 7 leaves only CR7 bit 4 writable; with
   it, bits 1, 4 and 6 are writable. */
static void
test_cr7_dis_vde(void)
{
    svga_t *svga = &s3.svga;

    for (int dis_vde = 0; dis_vde <= 1; dis_vde++) {
        /* Set a known CR7 value while CR11 bit 7 is clear. */
        crtc_w(0x11, 0x00);
        crtc_w(0x07, 0x00);
        /* Set CR11 bit 7 (write protect) and CR33 bit 1 (DIS VDE). */
        crtc_w(0x11, 0x80);
        crtc_w(0x33, dis_vde ? 0x02 : 0x00);
        /* Write all-ones to CR7: only the writable bits should change. */
        crtc_w(0x07, 0xff);
        /* CR11.7 alone: only bit 4 writable -> 0x10.
           CR11.7 + CR33.1: bits 1, 4, 6 writable -> 0x52. */
        check(svga->crtc[0x07] == (dis_vde ? 0x52 : 0x10),
              "CR33 bit 1 = %d: CR7 is %02X after write with CR11.7 set",
              dis_vde, svga->crtc[0x07]);
    }
    crtc_w(0x11, 0x00);
    crtc_w(0x33, 0x00);
}

/* The strapping registers CR36, CR37 and CR68 take writes only with CR39 = A5h, and CR36 bits 1-0 are read only:
   Vision864 and Trio32/64 pp. 15-7 to 15-9, Trio64V+ pp. 17-8 to 17-10 and 19-13. The Trio64V+ also has CR6F
   (p. 19-16). */
static void
test_strapping_locks(void)
{
    static const uint8_t regs[] = { 0x36, 0x37, 0x68, 0x6f };
    svga_t              *svga   = &s3.svga;

    for (int i = 0; i < 4; i++) {
        const uint8_t ro = (regs[i] == 0x36) ? 0x03 : 0x00;

        if ((regs[i] == 0x6f) && (s3.chip < S3_TRIO64V))
            continue;
        svga->crtc[regs[i]] = 0x12;
        crtc_w(0x39, 0xa0);
        crtc_w(regs[i], 0x65);
        check(svga->crtc[regs[i]] == 0x12, "CR%02X written with CR39 = A0h", regs[i]);
        crtc_w(0x39, 0xa5);
        crtc_w(regs[i], 0x65);
        check(svga->crtc[regs[i]] == ((0x65 & ~ro) | (0x12 & ro)), "CR%02X is %02X after a write with CR39 = A5h",
              regs[i], svga->crtc[regs[i]]);
    }
}

/* CR5C is a plain register on the Trios (Trio64V+ p. 19-8). On the Vision864 and Vision964 bits 3-0 show the clock
   select (p. 17-8). */
static void
test_cr5c_readback(void)
{
    svga_t *svga = &s3.svga;

    svga->miscout    = 0x05;
    svga->crtc[0x42] = 0x0a;
    crtc_w(0x5c, 0x56);
    s3_out(0x3d4, 0x5c, &s3);
    check(s3_in(0x3d5, &s3) == ((s3.chip >= S3_TRIO32) ? 0x56 : 0x51), "CR5C reads %02X", s3_in(0x3d5, &s3));
    svga->miscout = 0x0d;
    check(s3_in(0x3d5, &s3) == ((s3.chip >= S3_TRIO32) ? 0x56 : 0x5a), "CR5C reads %02X with CR42 = 0Ah selected",
          s3_in(0x3d5, &s3));
}

/* Bits 2 and 3 of the serial port show the pins, also while bit 4 = 0 keeps bits 0 and 1 off them (MMFF20 in the
   Trio64V+ book). */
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

    i2c_scl = i2c_sda = 1;
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        s3_accel_write(0x1ff20, steps[i].write, &s3);
        i2c_slave_sda = steps[i].slave_sda;
        check(s3_accel_read(0x1ff20, &s3) == steps[i].read, "step %i: MMFF20 = %02X reads %02X, not %02X", (int) i,
              steps[i].write, s3_accel_read(0x1ff20, &s3), steps[i].read);
        check((i2c_scl | (i2c_sda << 1)) == steps[i].lines, "step %i: MMFF20 = %02X: SCL = %i, SDA = %i", (int) i,
              steps[i].write, i2c_scl, i2c_sda);
    }
}

static void
seq_w(uint8_t reg, uint8_t val)
{
    s3.svga.seqaddr = reg;
    s3_out(0x3c5, val, &s3);
}

static uint8_t
seq_r(uint8_t reg)
{
    s3.svga.seqaddr = reg;
    return s3_in(0x3c5, &s3);
}

static void
misc_w(uint8_t val)
{
    s3_out(0x3c2, val, &s3);
    s3.svga.miscout = val; /* As svga_out() does */
}

static void
check_dclk(int khz, const char *what)
{
    const int dclk = (int) ((s3.svga.getclock((s3.svga.miscout >> 2) & 3, s3.svga.clock_gen) / 1000.0) + 0.5);

    check(dclk == khz, "%s: DCLK is %i kHz, not %i", what, dclk, khz);
}

/* Let the clock test counter run on DCLK or MCLK for 100 us (section 9.4). */
static void
check_count(int mclk, int want, const char *what)
{
    const uint8_t sel = mclk ? 0x08 : 0x00;
    int           count;

    seq_w(0x14, 0x10 | sel);
    seq_w(0x14, 0x04 | sel);
    tsc += (uint64_t) (cpuclock / 10000.0);
    seq_w(0x14, sel);
    tsc += (uint64_t) (cpuclock / 10000.0); /* Stopped */
    count = (seq_r(0x16) << 8) | seq_r(0x17);
    check(abs(count - want) <= 3, "%s: %s counts to %i, not %i", what, mclk ? "MCLK" : "DCLK", count, want);
}

/* The PLLs run on what was loaded into them, not on what SR10-SR13 hold: Trio32/64 and Trio64V+ section 9.2 and
   the descriptions of SR10-SR15. */
static void
test_clock_load(void)
{
    s3.svga.getclock  = s3_trio64_getclock;
    s3.svga.clock_gen = &s3;
    s3_clkgen_init(&s3.clkgen, s3.svga.seqregs);

    /* SR12 and SR13 = 40.27 MHz */
    check_dclk(25175, "power-on");
    misc_w(0x0f);
    seq_w(0x12, 0x42);
    seq_w(0x13, 0x2b);
    check_dclk(25175, "SR15 = 00h");
    seq_w(0x15, 0x02);
    check_dclk(40270, "SR15 = 02h");
    seq_w(0x13, 0x28);
    check_dclk(37585, "SR13 written with SR15 = 02h");
    seq_w(0x15, 0x00);
    seq_w(0x13, 0x2b);
    check_dclk(37585, "SR13 written with SR15 = 00h");
    seq_w(0x15, 0x20);
    seq_w(0x15, 0x00);
    check_dclk(40270, "SR15 bit 5 toggled");

    /* 3C2h bits 3-2 = 00b and 01b put their values in SR12 and SR13. */
    seq_w(0x15, 0x02);
    misc_w(0x07);
    check_dclk(28322, "3C2h = 07h");
    misc_w(0x0f);
    check_dclk(28311, "3C2h = 0Fh after 07h");
    misc_w(0x03);
    check_dclk(25175, "3C2h = 03h");
    check((seq_r(0x12) == 0x61) && (seq_r(0x13) == 0x28), "SR12, SR13 = %02X, %02X after 3C2h = 03h", seq_r(0x12), seq_r(0x13));
    seq_w(0x15, 0x00);
    misc_w(0x07);
    check_dclk(25175, "3C2h = 07h with SR15 = 00h");
    seq_w(0x12, 0x42);
    seq_w(0x13, 0x2b);
    seq_w(0x15, 0x20);
    seq_w(0x15, 0x00);
    check_dclk(28322, "SR15 bit 5 toggled with 3C2h = 07h");
    misc_w(0x0f);
    check_dclk(40270, "3C2h = 0Fh after that");

    check_count(0, 4027, "loaded");
    check_count(1, 4500, "power-on");
    seq_w(0x10, 0x22);
    seq_w(0x11, 0x20);
    check_count(1, 4500, "SR10 and SR11 written");
    seq_w(0x15, 0x01);
    seq_w(0x15, 0x00);
    check_count(1, 6085, "SR15 bit 0 toggled");
    check_count(0, 4027, "SR15 bit 0 toggled");
}

/* CR33 bit 6 (LOCK PLTW) locks the palette registers AR00-AR0F:
   86C928 p. 7-3, Trio32/64 Table 12-1, Trio64V+ Table 14-1, Vision864/964
   Table 10-1. Only the data write is locked; the index write (attrff = 0) and
   AR10-AR14 always go through. A locked data write must still toggle attrff. */
static void
test_palette_lock(void)
{
    svga_t *svga = &s3.svga;

    for (int lock = 0; lock <= 1; lock++) {
        crtc_w(0x33, lock ? 0x40 : 0x00);

        /* Index write (attrff = 0): always reaches the attribute controller. */
        svga->attrff = 0;
        attr_writes  = 0;
        s3_out(0x3C0, 0x05, &s3);
        check(attr_writes == 1,
              "CR33 bit 6 = %d: index write reaches svga_out %d times", lock, attr_writes);

        /* Data write to AR00-AR0F (attrff = 1, attraddr < 0x10). */
        svga->attrff   = 1;
        svga->attraddr = 0x05;
        attr_writes    = 0;
        s3_out(0x3C0, 0xaa, &s3);
        if (lock) {
            /* Locked: svga_out not called, but attrff still toggles (1 -> 0). */
            check(attr_writes == 0,
                  "CR33 bit 6 = 1: locked AR05 data write reaches svga_out %d times", attr_writes);
            check(svga->attrff == 0,
                  "CR33 bit 6 = 1: locked AR05 data write leaves attrff = %d", svga->attrff);
        } else {
            check(attr_writes == 1,
                  "CR33 bit 6 = 0: AR05 data write reaches svga_out %d times", attr_writes);
        }

        /* Data write to AR10 (attrff = 1, attraddr >= 0x10): never locked. */
        svga->attrff   = 1;
        svga->attraddr = 0x10;
        attr_writes    = 0;
        s3_out(0x3C0, 0xbb, &s3);
        check(attr_writes == 1,
              "CR33 bit 6 = %d: AR10 data write reaches svga_out %d times", lock, attr_writes);

        /* Same checks through 3C1h, which shares the attribute controller. */
        svga->attrff   = 1;
        svga->attraddr = 0x0f;
        attr_writes    = 0;
        s3_out(0x3C1, 0xcc, &s3);
        if (lock) {
            check(attr_writes == 0,
                  "CR33 bit 6 = 1: locked AR0F data write via 3C1h reaches svga_out %d times", attr_writes);
            check(svga->attrff == 0,
                  "CR33 bit 6 = 1: locked AR0F data write via 3C1h leaves attrff = %d", svga->attrff);
        } else {
            check(attr_writes == 1,
                  "CR33 bit 6 = 0: AR0F data write via 3C1h reaches svga_out %d times", attr_writes);
        }
    }
    crtc_w(0x33, 0x00);
    svga->attrff = 0;
}

/* A GR06 write must not bring the VGA window back over a region the MMIO
   window or linear addressing has taken, but it also must not kill a VGA
   window that does not overlap the taken region. The shared svga_out()
   remaps svga->mapping on GR06 bits 3-2, so s3_out() re-runs
   s3_updatemapping() after the write, and s3_updatemapping() turns the
   VGA window off only when it overlaps the taken region: MMIO at
   A0000h-AFFFFh (Trio32/64 book 13.3.1, Vision964 CR53 bit 4), MMIO at
   B8000h-BFFFFh on the Trio64V+/V2 with CR53 bit 5 (which leaves
   A0000h-B7FFFh free for VGA memory, Trio64V+ 15.3.1 and CR53 bit 5), and
   linear addressing, which takes only A0000h-AFFFFh (Trio32/64 CR58 bit
   4). With neither enabled, GR06 maps the VGA window as usual. */
static void
test_gr06_mmio_window(void)
{
    svga_t *svga = &s3.svga;

    /* card_setup() leaves CR53 = 10h and GR06 = 00h: the MMIO window is at
       A0000h and the 128K VGA window overlaps it, so the VGA window is off.
       A mode 3 set writes GR06 = 04h (then 0Eh) for the font load. */
    check(!svga->mapping.enable && s3.mmio_mapping.enable && (s3.mmio_mapping.base == 0xa0000),
          "CR53 = 10h: setup leaves the MMIO window at A0000h");
    s3_out(0x3ce, 6, &s3);
    s3_out(0x3cf, 0x04, &s3);
    /* GR06 = 04h: 64K at A0000h still overlaps the MMIO window, so the VGA
       window stays off. */
    check(!svga->mapping.enable, "CR53 = 10h: GR06 = 04h re-enables the VGA window at %05Xh",
          svga->mapping.base);
    check(s3.mmio_mapping.enable && (s3.mmio_mapping.base == 0xa0000),
          "CR53 = 10h: GR06 = 04h moves the MMIO window to %05Xh", s3.mmio_mapping.base);
    check(svga->gdcreg[6] == 0x04, "CR53 = 10h: GR06 reads back %02Xh", svga->gdcreg[6]);
    /* GR06 = 0Eh: 32K at B8000h does not overlap the MMIO window at
       A0000h-AFFFFh, so the VGA window comes back at B8000h. */
    s3_out(0x3cf, 0x0e, &s3);
    check(svga->mapping.enable && (svga->mapping.base == 0xb8000) && (svga->mapping.size == 0x8000),
          "CR53 = 10h: GR06 = 0Eh gives VGA window %05Xh/%05Xh, not B8000h/8000h",
          svga->mapping.base, svga->mapping.size);
    check(s3.mmio_mapping.enable && (s3.mmio_mapping.base == 0xa0000),
          "CR53 = 10h: GR06 = 0Eh moves the MMIO window to %05Xh", s3.mmio_mapping.base);

    /* Trio64V+/V2, CR53 bit 5: the MMIO window moves to B8000h-BFFFFh and
       A0000h-B7FFFh is left free for VGA memory, so GR06 = 04h (64K at
       A0000h) must map VGA. GR06 is 0Eh here, so 04h changes its bits 3-2
       and exercises the remap. */
    if (s3.chip >= S3_TRIO64V) {
        crtc_w(0x53, 0x30);
        s3_out(0x3ce, 6, &s3);
        s3_out(0x3cf, 0x04, &s3);
        check(svga->mapping.enable && (svga->mapping.base == 0xa0000) && (svga->mapping.size == 0x10000),
              "CR53 = 30h: GR06 = 04h gives VGA window %05Xh/%05Xh, not A0000h/10000h",
              svga->mapping.base, svga->mapping.size);
        check(s3.mmio_mapping.enable && (s3.mmio_mapping.base == 0xb8000),
              "CR53 = 30h: GR06 = 04h moves the MMIO window to %05Xh", s3.mmio_mapping.base);
    }

    /* CR58 bit 4 (linear addressing) takes only A0000h-AFFFFh, so GR06 =
       0Eh (32K at B8000h) stays mapped. A 2MB linear window at 400000h
       keeps the 64K-at-A0000h banking exception from applying; the base
       stays below 1000000h so the 24-bit mask the 86C928/801/805 apply
       to the linear base does not clear it. On the Trio64V+/V2 GR06 is
       04h here, so the 0Eh write moves the window; on the other chips it
       is already 0Eh and the CR58 write above ran the recalc with the
       B8000h window. */
    crtc_w(0x53, 0x00);
    crtc_w(0x59, 0x00);
    crtc_w(0x5a, 0x40);
    crtc_w(0x58, 0x12);
    s3_out(0x3ce, 6, &s3);
    s3_out(0x3cf, 0x0e, &s3);
    check(svga->mapping.enable && (svga->mapping.base == 0xb8000) && (svga->mapping.size == 0x8000),
          "CR58 = 12h: GR06 = 0Eh gives VGA window %05Xh/%05Xh, not B8000h/8000h",
          svga->mapping.base, svga->mapping.size);
    check(s3.linear_mapping.enable && (s3.linear_mapping.base == 0x400000),
          "CR58 = 12h: linear window is at %05Xh, not 400000h", s3.linear_mapping.base);
    crtc_w(0x58, 0x00);

    /* MMIO and linear both off: GR06 maps the VGA window as usual. GR06 is
       0Eh here, so 00h changes its bits 3-2 on every chip. */
    s3_out(0x3ce, 6, &s3);
    s3_out(0x3cf, 0x00, &s3);
    check(svga->mapping.enable && (svga->mapping.base == 0xa0000) && (svga->mapping.size == 0x20000) && !s3.mmio_mapping.enable,
          "CR53 = 00h: GR06 = 00h gives VGA window %05Xh/%05Xh, MMIO %d",
          svga->mapping.base, svga->mapping.size, s3.mmio_mapping.enable);
}

/* Linear addressing with a 64K window at A0000h leaves A0000h-AFFFFh to
   the banked VGA window (Trio32/64 CR58 bit 4), so s3_updatemapping() maps
   the VGA window there whatever GR06 selects. MMIO turned on through
   4AE8h bit 5 instead of CR53 bit 4 ("ORed with bit 4 of CR53 and is
   equivalent to it", Trio32/64 4AE8h bit 5) must still take that window
   away: the overlap test has to use the A0000h window, not the B8000h one
   GR06 selects. On the Trio64V+/V2, CR53 bit 5 puts the MMIO window at
   B8000h instead, so the banked window at A0000h stays. */
static void
test_banked_linear_mmio_window(void)
{
    svga_t *svga = &s3.svga;

    crtc_w(0x53, 0x00);
    s3_out(0x3ce, 6, &s3);
    s3_out(0x3cf, 0x0e, &s3); /* 32K at B8000h */
    crtc_w(0x59, 0x00);
    crtc_w(0x5a, 0x0a); /* Linear base A0000h */
    crtc_w(0x58, 0x10); /* Linear addressing, 64K window */
    check(svga->mapping.enable && (svga->mapping.base == 0xa0000) && (svga->mapping.size == 0x10000),
          "64K linear window at A0000h: VGA window %05Xh/%05Xh, not A0000h/10000h",
          svga->mapping.base, svga->mapping.size);

    s3_accel_out(0x4ae8, 0x21, &s3); /* 4AE8h bit 5: MMIO */
    check(!svga->mapping.enable, "4AE8h bit 5: the VGA window stays at %05Xh over the MMIO window",
          svga->mapping.base);
    check(s3.mmio_mapping.enable && (s3.mmio_mapping.base == 0xa0000),
          "4AE8h bit 5: MMIO window %d at %05Xh, not at A0000h", s3.mmio_mapping.enable, s3.mmio_mapping.base);

    if (s3.chip >= S3_TRIO64V) {
        crtc_w(0x53, 0x20); /* MMIO window at B8000h */
        check(svga->mapping.enable && (svga->mapping.base == 0xa0000) && (svga->mapping.size == 0x10000),
              "4AE8h bit 5, CR53 = 20h: VGA window %d at %05Xh/%05Xh, not A0000h/10000h",
              svga->mapping.enable, svga->mapping.base, svga->mapping.size);
        check(s3.mmio_mapping.enable && (s3.mmio_mapping.base == 0xb8000),
              "4AE8h bit 5, CR53 = 20h: MMIO window %d at %05Xh, not at B8000h",
              s3.mmio_mapping.enable, s3.mmio_mapping.base);
        crtc_w(0x53, 0x00);
    }

    s3_accel_out(0x4ae8, 0x01, &s3);
    crtc_w(0x58, 0x00);
    crtc_w(0x5a, 0x00);
}

/* CUR_X and CUR_Y (86E8h, 82E8h) are read/write: 86C928 p. 10-5, Vision864 p. 18-4,
   Vision964 p. 18-4, Trio32/64 pp. 18-4 and 18-5, Trio64V+ p. 20-4, S3.TXT lines 844-848. */
static void
test_cur_xy(void)
{
    port_w(0x86e8, 123);
    port_w(0x82e8, 456);
    check(port_r(0x86e8) == 123, "CUR_X reads %u", port_r(0x86e8));
    check(port_r(0x82e8) == 456, "CUR_Y reads %u", port_r(0x82e8));
}

/* Rows filled by a rectangle at (10, 20), 8 wide, after its height was set. */
static void
check_rows(int rows)
{
    for (int y = 20; y < 20 + rows; y++)
        check((pix(10, y) == color()) && (pix(17, y) == color()), "row %d not filled", y - 20);
    check((pix(10, 20 + rows) == 0) && (pix(18, 20) == 0), "drew outside %dx8", rows);
}

/* MULTIFUNC_CNTL (BEE8h) index 0 is MIN_AXIS_PCNT, the rectangle height - 1: 86C928 p. 10-15,
   Vision864 p. 18-15, Vision964 p. 18-15, Trio32/64 p. 18-20, Trio64V+ p. 20-15, S3.TXT
   lines 1109-1112. */
static void
test_bee8_port(void)
{
    rect_start(10, 20, 8);
    port_w(0xbee8, 0x0000 | 7);
    port_w(0x9ae8, 0x40b1);
    check_rows(8);
}

static void
test_pix_cntl_readback(void)
{
    port_w(0xbee8, 0xa000);
    port_w(0xbee8, 0xf005);
    if (cur_chip->bit & (C_911 | C_924)) {
        check(port_r(0xbee8) == 0xffff, "unexpected PIX_CNTL readback");
        return;
    }
    check(port_r(0xbee8) == 0xa000, "PIX_CNTL index");
    port_w(0xbee8, 0xa084);
    port_w(0xbee8, 0xe020);
    port_w(0xbee8, 0xf005);
    check(port_r(0xbee8) == 0xa084, "PIX_CNTL index and data");
    check(port_r(0xbee8) == 0x0020, "READ_SEL advances to MULT_MISC");
}

/* A doubleword store to BEE8h in the standard MMIO window writes one 16-bit register:
   there is no register at BEEAh (86C928 table 3-1, p. 3-4; Vision864 and Vision964 table 9-5,
   p. 9-8; Vision868 and Vision968 table 5-1, p. 5-2; Trio32/64 table 13-1, p. 13-5; Trio64V+
   table 15-1, p. 15-5). XFree86 3.3's S3 server sets the height this way. S3.TXT puts the
   86C801/805 MMIO at A0000h-A7FFFh (lines 477-478), not at A8000h-AFFFFh like the 86C928's
   command registers (lines 479-482), so those chips aren't asserted. */
static void
test_bee8_mmio32(void)
{
    rect_start(10, 20, 8);
    mmio_l(0xabee8, 0x00000007);
    port_w(0x9ae8, 0x40b1);
    check_rows(8);
}

/* Packed MMIO: a doubleword store from A8100h writes two registers, the first in the low half
   (Vision868 and Vision968 table 5-1, p. 5-2; Trio32/64 table 13-1, p. 13-5; Trio64V+ table 15-1,
   p. 15-5). The Vision864 and Vision964 books have no packed MMIO (table 9-5, p. 9-8). */
static void
test_packed_mmio(void)
{
    mmio_l(0xa8100, (123 << 16) | 456); /* ALT_CURXY: CUR_Y, CUR_X */
    check((port_r(0x86e8) == 123) && (port_r(0x82e8) == 456), "ALT_CURXY");

    /* An 8x8 rectangle at (10, 20) that only the packed FRGD_MIX lets draw. */
    rect_start(0, 0, 1);
    port_w(0xbae8, 0x0023);                   /* FRGD_MIX: leave the destination */
    mmio_l(0xa8100, (10 << 16) | 20);         /* ALT_CURXY */
    mmio_l(0xa8148, (7 << 16) | 7);           /* ALT_PCNT: MIN_AXIS_PCNT, MAJ_AXIS_PCNT */
    mmio_l(0xa8134, (0x0027 << 16) | 0x0003); /* ALT_MIX: BKGD_MIX, FRGD_MIX */
    mmio_l(0xa8138, (12 << 16) | 22);         /* SCISSORS_T, SCISSORS_L */
    mmio_l(0xa813c, (1023 << 16) | 767);      /* SCISSORS_B, SCISSORS_R */
    port_w(0x9ae8, 0x40b1);
    check((pix(12, 22) == color()) && (pix(17, 27) == color()), "rectangle not drawn");
    check((pix(11, 22) == 0) && (pix(12, 21) == 0), "scissors not applied");
}

/* SUBSYS_CNTL (42E8h) bits 15-14 = 10b resets the graphics engine, 01b enables it again
   (Vision864 p. 18-3, Vision964 p. 18-3, Trio32/64 p. 18-3, Trio64V+ p. 20-3). A rectangle
   still in the command FIFO at the reset is dropped; one started after it is drawn. Only the
   chips whose FIFO is always on are asserted: the others draw at the command write. */
static void
test_ge_reset_port(void)
{
    rect_start(10, 20, 8);
    port_w(0xbee8, 0x0000 | 7);
    port_w(0x9ae8, 0x40b1);
    port_w(0x42e8, 0x8000); /* GE-RST = 10b: reset */
    check(pix(10, 20) == 0, "the queued rectangle was drawn after the reset");

    port_w(0x42e8, 0x4000); /* GE-RST = 01b: enable */
    rect_start(10, 20, 8);
    port_w(0xbee8, 0x0000 | 7);
    port_w(0x9ae8, 0x40b1);
    check_rows(8);
}

/* The same reset through the new MMIO, where SUBSYS_CNTL is at 8504h (Vision868 and Vision968
   table 5-2; Trio64V+ table 15-2), by word and by doubleword store. */
static void
test_ge_reset_mmio(void)
{
    static const int sizes[] = { 2, 4 };

    crtc_w(0x53, 0x18); /* New and standard MMIO */
    for (int i = 0; i < 2; i++) {
        memset(vram, 0, sizeof(vram));
        rect_start(10, 20, 8);
        port_w(0xbee8, 0x0000 | 7);
        port_w(0x9ae8, 0x40b1);
        if (sizes[i] == 2)
            s3_accel_write_w(0x1008504, 0x8000, &s3);
        else
            s3_accel_write_l(0x1008504, 0x8000, &s3);
        check(pix(10, 20) == 0, "the queued rectangle was drawn after a %d-byte reset", sizes[i]);

        port_w(0x42e8, 0x4000);
        rect_start(10, 20, 8);
        port_w(0xbee8, 0x0000 | 7);
        port_w(0x9ae8, 0x40b1);
        check_rows(8);
    }
}

/* The pixels from (x0, y0) to (x1, y1) have the colour and the ring around them is untouched. */
static void
check_area(int x0, int y0, int x1, int y1)
{
    int bad = 0;

    for (int y = y0 - 1; y <= y1 + 1; y++) {
        for (int x = x0 - 1; x <= x1 + 1; x++) {
            int inside = (x >= x0) && (x <= x1) && (y >= y0) && (y <= y1);

            if (pix(x, y) != (inside ? color() : pix(0, 0)) && !bad++)
                check(0, "pixel (%d, %d) is %X", x, y, pix(x, y));
        }
    }
}

/* Rectangle fill solid (CMD 010: 86C928 p. 10-10, Vision864 p. 18-9, Vision964 p. 18-9;
   Vision868 and Vision968 5.4.3.3, p. 5-14; Trio32/64 13.3.3.3, p. 13-12; Trio64V+ 15.4.3.3,
   p. 15-12; S3.TXT lines 977-981). The scissors hold the lowest and highest X and Y that are
   drawn (86C928 pp. 10-16 and 10-17, Vision864 pp. 18-15 and 18-16, Vision964 pp. 18-15 and
   18-16, Trio32/64 pp. 18-20 and 18-21, Trio64V+ pp. 20-15 and 20-16), the lowest and highest
   coordinates of the clipping rectangle (S3.TXT lines 1115-1136). */
static void
test_rect_scissors(void)
{
    memset(vram, 0x5a, sizeof(vram));
    rect_start(100, 50, 20);
    port_w(0xbee8, 0x0000 | 9);
    port_w(0x9ae8, 0x40b1);
    check_area(100, 50, 119, 59);

    memset(vram, 0x5a, sizeof(vram));
    port_w(0xbee8, 0x1000 | 52);  /* SCISSORS_T */
    port_w(0xbee8, 0x2000 | 105); /* SCISSORS_L */
    port_w(0xbee8, 0x3000 | 55);  /* SCISSORS_B */
    port_w(0xbee8, 0x4000 | 110); /* SCISSORS_R */
    rect_start(100, 50, 20);
    port_w(0xbee8, 0x0000 | 9);
    port_w(0x9ae8, 0x40b1);
    check_area(105, 52, 110, 55);
}

/* The 16 mixes of BKGD_MIX and FRGD_MIX bits 3-0, as the books list them, between the current
   bitmap colour c and the new colour n (86C928 p. 10-14, Vision864 p. 18-14, Vision964 p. 18-14,
   Trio32/64 p. 18-19, Trio64V+ p. 20-14, S3.TXT lines 1060-1079). */
static uint32_t
mix_result(int mix, uint32_t c, uint32_t n)
{
    switch (mix) {
        case 0x0:
            return ~c;
        case 0x1:
            return 0;
        case 0x2:
            return ~0;
        case 0x3:
            return c;
        case 0x4:
            return ~n;
        case 0x5:
            return c ^ n;
        case 0x6:
            return ~(c ^ n);
        case 0x7:
            return n;
        case 0x8:
            return ~c | ~n;
        case 0x9:
            return c | ~n;
        case 0xa:
            return ~c | n;
        case 0xb:
            return c | n;
        case 0xc:
            return c & n;
        case 0xd:
            return ~c & n;
        case 0xe:
            return c & ~n;
        default:
            return ~c & ~n;
    }
}

/* Fill a 4x2 rectangle at (10, 20) with the mix and colours set up, and check that `want` is
   drawn there and the pixels around it are still `old`. */
static void
check_small_rect(uint32_t want, uint32_t old, const char *what, int arg)
{
    port_w(0xbee8, 0x0000 | 1);
    port_w(0x9ae8, 0x40b1);
    check((pix(10, 20) == want) && (pix(13, 21) == want), "%s %X draws %X, not %X", what, arg, pix(10, 20), want);
    check((pix(9, 20) == old) && (pix(14, 21) == old) && (pix(10, 22) == old), "%s %X draws outside", what, arg);
}

/* Each mix over a bitmap of CCh bytes with a foreground colour of AAh bytes, so that every
   pixel holds all four pairs of current and new bits. FRGD_MIX bits 6-5 pick the colour
   source: 01b the foreground colour, 00b the background colour (86C928 p. 10-14,
   Vision864 p. 18-14, Vision964 p. 18-14, Trio32/64 p. 18-19, Trio64V+ p. 20-14, S3.TXT
   lines 1080-1093). */
static void
test_mixes(void)
{
    uint32_t old = 0xcccccccc & depth_mask();
    uint32_t bg  = ~color() & depth_mask();

    for (int mix = 0; mix < 16; mix++) {
        memset(vram, 0xcc, sizeof(vram));
        rect_start(10, 20, 4);
        port_w(0xbae8, 0x0020 | mix); /* FRGD_MIX: FRGD_COLOR */
        color_w(0xa6e8, 0xaaaaaaaa & depth_mask());
        check_small_rect(mix_result(mix, 0xcccccccc, 0xaaaaaaaa) & depth_mask(), old, "mix", mix);
    }

    memset(vram, 0xcc, sizeof(vram));
    rect_start(10, 20, 4);
    color_w(0xa2e8, bg);    /* BKGD_COLOR */
    port_w(0xbae8, 0x0007); /* FRGD_MIX: BKGD_COLOR, NEW */
    check_small_rect(bg, old, "FRGD_MIX", 0x0007);
}

/* WRT_MASK (AAE8h) leaves the bitplanes whose bits are 0 as they are. In 32 bpp it is two 16-bit
   registers, written low half first (86C928 p. 10-12, Vision864 p. 18-12, Vision964 p. 18-12,
   Trio32/64 p. 18-17, Trio64V+ p. 20-12, S3.TXT lines 1031-1037). */
static void
test_wrt_mask(void)
{
    uint32_t mask = 0x0ff0f03c & depth_mask();
    uint32_t old  = 0x5a5a5a5a & depth_mask();

    memset(vram, 0x5a, sizeof(vram));
    rect_start(10, 20, 4);
    color_w(0xaae8, mask);
    check_small_rect((color() & mask) | (old & ~mask), old, "WRT_MASK", mask);
}

/* Chips with a 32-bit PIX_TRANS (CMD bits 10-9 = 10b): Vision864 p. 18-9, Vision964 p. 18-9,
   Trio32/64 p. 18-12, Trio64V+ p. 20-9, S3.TXT lines 963-965. The 86C928 has bit 9 only, 8 or
   16 bits (p. 10-10). */
#define C_BUS32 (C_864 | C_964 | C_868 | C_968 | C_TRIO32 | C_TRIO64 | C_TRIO64V | C_TRIO64V2)
/* Chips that have the image transfer window at A0000h-A7FFFh (Trio32/64 13.3.1, p. 13-4), the
   ones test_bee8_mmio32() is asserted on. */
#define C_MMIO (C_928 | C_928PCI | C_BUS32)

/* Image transfer commands: rectangle fill, byte swap on (low byte first), wait for CPU data,
   +Y, X major, +X, draw (Trio32/64 13.3.3.4, p. 13-13). Bits 10-9 are the bus size. */
#define CMD_XFER  0x51b1
#define CMD_PX_MD 0x0002 /* Across the plane, one bit per pixel */

/* The images start at (XX, XY) and are XH lines high. */
#define XX 40
#define XY 30
#define XH 3

static uint32_t want[XH][16];

enum {
    PIX_TRANS_PORT,
    PIX_TRANS_MMIO,
    PIX_TRANS_PC98_MMIO
};

/* Send `len` bytes to PIX_TRANS, `unit` bytes per write, through E2E8h or the image transfer
   window. */
static void
pix_trans(const uint8_t *data, int len, int unit, int mmio)
{
    for (int i = 0; i < len; i += unit) {
        uint32_t val = 0;

        for (int b = 0; b < unit; b++)
            val |= (uint32_t) data[i + b] << (b * 8);
        if (mmio == PIX_TRANS_PC98_MMIO) {
            uint32_t addr = 0xf0f80800 + i;

            if (unit == 4)
                pc98_s3_writel(addr, val, &s3);
            else if (unit == 2)
                pc98_s3_writew(addr, val, &s3);
            else
                pc98_s3_writeb(addr, val, &s3);
        } else if (mmio && (unit == 4))
            mmio_l(0xa0000 + i, val);
        else if (mmio)
            mmio_w(0xa0000 + i, val);
        else if (unit == 4)
            port_l(0xe2e8, val);
        else if (unit == 2)
            port_w(0xe2e8, val);
        else
            io[0xe2e8].outb(0xe2e8, val, &s3);
    }
}

/* The image is `want` and the ring around it still holds `old`. */
static void
check_image(int width, uint32_t old, const char *what, int unit, int mmio)
{
    int bad = 0;

    for (int y = XY - 1; y <= XY + XH; y++) {
        for (int x = XX - 1; x <= XX + width; x++) {
            int      inside = (x >= XX) && (x < XX + width) && (y >= XY) && (y < XY + XH);
            uint32_t w      = inside ? want[y - XY][x - XX] : old;

            if ((pix(x, y) != w) && !bad++)
                check(0, "%s, %d-bit %s: pixel (%d, %d) is %X, not %X", what, unit * 8, mmio ? "MMIO" : "port",
                      x - XX, y - XY, pix(x, y), w);
        }
    }
}

/* Start an image transfer of `width` pixels per line with the mixes set up. */
static void
xfer_start(int width, uint16_t cmd)
{
    port_w(0x86e8, XX);
    port_w(0x82e8, XY);
    port_w(0x96e8, width - 1);
    port_w(0xbee8, 0x0000 | (XH - 1));
    port_w(0x9ae8, cmd);
}

/* A colour image whose pixels differ. */
static uint32_t
image_pixel(int x, int y)
{
    return (0x9e3779b9 * (uint32_t) (y * 16 + x + 1)) & depth_mask();
}

/* Image transfer through the plane: CPU data is the colour, pixels in increasing addresses, each
   line padded with dummy pixels to the bus width (86C928 11.3.4, p. 11-6; Vision868 and Vision968
   5.4.3.4, p. 5-15; Trio32/64 13.3.3.4, pp. 13-13 and 13-14; Trio64V+ 15.4.3.4, p. 15-13). An
   8-bit bus isn't for 16 and 32 bpp (Trio32/64 p. 13-14). 5 pixels need dummies at 8 bpp with 16
   and 32 bits and at 16 bpp with 32 bits. */
static void
xfer_through(int unit, int mmio)
{
    uint8_t  data[256];
    int      len = 0;
    uint32_t old = 0x5a5a5a5a & depth_mask();

    for (int y = 0; y < XH; y++) {
        int start = len;

        for (int x = 0; x < 5; x++) {
            want[y][x] = image_pixel(x, y);
            for (int b = 0; b < cur_bpp / 8; b++)
                data[len++] = want[y][x] >> (b * 8);
        }
        while ((len - start) % unit)
            data[len++] = 0xee;
    }

    memset(vram, 0x5a, sizeof(vram));
    port_w(0xbae8, 0x0047); /* FRGD_MIX: CPU data, NEW */
    port_w(0xbee8, 0xa000); /* PIX_CNTL: FRGD_MIX selects */
    xfer_start(5, CMD_XFER | ((unit / 2) << 9));
    if (mmio == PIX_TRANS_PC98_MMIO) {
        uint16_t status = pc98_s3_readw(0xf0f80298, &s3);

        check((status & 0x0600) == 0x0600, "PC-98 host command can be busy with an empty FIFO");
        status = pc98_s3_readw(0xf0f80298, &s3);
        check(status & 0x0400, "PC-98 command FIFO stays empty while waiting for host pixels");
    }
    pix_trans(data, len, unit, mmio);
    check_image(5, old, "through", unit, mmio);
}

static void
test_xfer_through(void)
{
    for (int unit = 1; unit <= 4; unit *= 2) {
        if (((unit == 1) && (cur_bpp != 8)) || ((unit == 4) && !(cur_chip->bit & C_BUS32)))
            continue;
        xfer_through(unit, 0);
        if ((unit > 1) && (cur_chip->bit & C_MMIO))
            xfer_through(unit, 1);
    }
}

/* A 13-pixel-wide glyph. The bits past the width are 1s, which would draw if they weren't
   discarded. */
static const uint8_t glyph[XH][2] = {
    { 0xb5, 0x3f },
    { 0x0f, 0xaf },
    { 0xc3, 0x57 }
};

/* Image transfer across the plane: each CPU bit selects FRGD_MIX (1) or BKGD_MIX (0), here
   FRGD_COLOR with NEW and BKGD_COLOR with XOR as in the books' example (86C928 11.3.5, p. 11-7;
   Vision868 and Vision968 5.4.3.5, p. 5-17; Trio32/64 13.3.3.5, pp. 13-15 and 13-16; Trio64V+
   15.4.3.5, p. 15-15). With bus size 11b only the bits to the next byte are discarded at the end
   of a line, otherwise the rest of the write (Trio32/64 p. 18-12, Trio64V+ p. 20-9, Vision868 and
   Vision968 p. 2-3). The books don't say which bit is the leftmost pixel; as in the code, it is
   bit 7 of the first byte. */
static void
xfer_across(int unit, int mmio, int bus)
{
    uint8_t  data[64];
    int      len = 0;
    uint32_t old = 0x5a5a5a5a & depth_mask();
    uint32_t bg  = 0x9669a55a & depth_mask();

    for (int y = 0; y < XH; y++) {
        for (int x = 0; x < 13; x++)
            want[y][x] = ((glyph[y][x / 8] >> (7 - (x % 8))) & 1) ? color() : (old ^ bg);
        data[len++] = glyph[y][0];
        data[len++] = glyph[y][1];
        while ((bus != 3) && (len % unit))
            data[len++] = 0xff;
    }
    while (len % unit)
        data[len++] = 0xff;

    memset(vram, 0x5a, sizeof(vram));
    port_w(0xbae8, 0x0027); /* FRGD_MIX: FRGD_COLOR, NEW */
    port_w(0xb6e8, 0x0005); /* BKGD_MIX: BKGD_COLOR, XOR */
    color_w(0xa6e8, color());
    color_w(0xa2e8, bg);
    port_w(0xbee8, 0xa080); /* PIX_CNTL: CPU data selects the mix */
    xfer_start(13, CMD_XFER | CMD_PX_MD | (bus << 9));
    pix_trans(data, len, unit, mmio);
    check_image(13, old, (bus == 3) ? "across 11b" : "across", unit, mmio);
}

static void
test_xfer_across(void)
{
    for (int unit = 1; unit <= 4; unit *= 2) {
        if ((unit == 4) && !(cur_chip->bit & C_BUS32))
            continue;
        xfer_across(unit, 0, unit / 2);
        if ((unit > 1) && (cur_chip->bit & C_MMIO))
            xfer_across(unit, 1, unit / 2);
    }
}

static void
test_xfer_across_11b(void)
{
    xfer_across(4, 0, 3);
    if (cur_chip->bit & C_MMIO)
        xfer_across(4, 1, 3);
}

static void
test_pc98_host_data(void)
{
    asserted = 1;
    card_setup(&chips[2], 8);
    s3.card_type = S3_PC9821AP2;

    for (int unit = 1; unit <= 4; unit *= 2) {
        xfer_through(unit, PIX_TRANS_PC98_MMIO);
        xfer_across(unit, PIX_TRANS_PC98_MMIO, unit / 2);
    }
}

static void
test_pc98_melco_wsn_v(void)
{
    asserted = 1;

    /* Test WSN-V2 (2 MB) and WSN-V4 (4 MB) board ID, PCI enable, CRTC IDs,
       F00000h 64 KB VRAM banking, Old MMIO Streams read/write, and E-Bank. */
    for (int is_v4 = 0; is_v4 <= 1; is_v4++) {
        card_setup(&chips[13], 8); /* Trio64V+ */
        s3.card_type                  = is_v4 ? S3_MELCO_WSN_V4 : S3_MELCO_WSN_V2;
        s3.id                         = 0xe1;
        s3.id_ext                     = 0x11;
        s3.id_ext_pci                 = 0x11;
        s3.vram                       = is_v4 ? 4 : 2;
        s3.svga.vram_mask             = VRAM_SIZE - 1;
        s3.svga.crtc[0x36]            = (uint8_t) (2 | (3 << 2) | (1 << 4) | (vram_sizes[s3.vram] << 5));
        s3.svga.crtc[0x53]            = 0x00;
        s3.pci_regs[PCI_REG_COMMAND]  = 0x00;
        memset(&s3.pc98_wsn, 0, sizeof(s3.pc98_wsn));
        s3.pc98_wsn.maps_added        = 1;
        s3.pc98_wsn.pcm_ctrl          = 0xf7;

        /* Board identification at offset +2. */
        check(pc98_wsn_v_port_in(0x51e1, &s3) == 0xff, "WSN-V: 51E1h should float");
        check(pc98_wsn_v_port_in(0x51e3, &s3) == 0xc3, "WSN-V: 51E3h ID should be C3h");
        check(pc98_wsn_v_port_in(0x59e3, &s3) == 0x04, "WSN-V: 59E3h ID should be 04h");

        /* Bit write-enable mask on 54E3h/54E2h. */
        pc98_wsn_v_port_out(0x54e3, 0x0e, &s3);
        pc98_wsn_v_port_out(0x54e2, 0xff, &s3);
        check(pc98_wsn_v_port_in(0x54e2, &s3) == 0x0e, "WSN-V: 54E2h mask 0Eh failed");

        /* Before PCI Command enable, F103D4 reads FFh. */
        check(pc98_wsn_v_f1_readb(0xf103d4, &s3) == 0xff, "WSN-V: F103D4 should float before PCI IO enable");

        /* Enable PCI IO+MEM via 54E2h bit 6 (PCI config space) -> [F10004] = 0x03. */
        pc98_wsn_v_port_out(0x54e3, 0xff, &s3);
        pc98_wsn_v_port_out(0x54e2, 0x4e, &s3);
        check(pc98_wsn_v_f1_readb(0xf10000, &s3) == 0x33 && pc98_wsn_v_f1_readb(0xf10001, &s3) == 0x53,
              "WSN-V: PCI vendor ID should be 5333h");
        pc98_wsn_v_f1_writeb(0xf10004, 0x03, &s3);
        pc98_wsn_v_port_out(0x54e2, 0x0e, &s3);

        /* Unlock CR38/CR39 via word writes to F103D4, verify CR2D/2E/2F/36. */
        pc98_wsn_v_f1_writeb(0xf103c2, 0x23, &s3);
        pc98_wsn_v_f1_writew(0xf103d4, 0x4838, &s3);
        pc98_wsn_v_f1_writew(0xf103d4, 0xa539, &s3);
        pc98_wsn_v_f1_writeb(0xf103d4, 0x2d, &s3);
        uint8_t cr2d = pc98_wsn_v_f1_readb(0xf103d5, &s3);
        pc98_wsn_v_f1_writeb(0xf103d4, 0x2e, &s3);
        uint8_t cr2e = pc98_wsn_v_f1_readb(0xf103d5, &s3);
        pc98_wsn_v_f1_writeb(0xf103d4, 0x2f, &s3);
        uint8_t cr2f = pc98_wsn_v_f1_readb(0xf103d5, &s3);
        pc98_wsn_v_f1_writeb(0xf103d4, 0x36, &s3);
        uint8_t cr36 = pc98_wsn_v_f1_readb(0xf103d5, &s3);
        check((cr2d == 0x88) && (cr2e == 0x11), "WSN-V: CR2D/CR2E should be 88h/11h");
        check((cr2f & 0x40) == 0x40, "WSN-V: CR2F should have bit 6 set");
        check((cr36 & 0xe0) == (is_v4 ? 0x00 : 0x80), "WSN-V: CR36 VRAM size mismatch");

        /* Configure 4 MB LFB at 0x00400000 and Old MMIO (CR53 = 0x10). */
        pc98_wsn_v_f1_writew(0xf103d4, 0x0140, &s3); /* enable 8514 */
        pc98_wsn_v_f1_writew(0xf103d4, 0x1053, &s3); /* Old MMIO */
        pc98_wsn_v_f1_writew(0xf103d4, 0x1358, &s3); /* 4 MB LFB */
        pc98_wsn_v_f1_writew(0xf103d4, 0x0059, &s3);
        pc98_wsn_v_f1_writew(0xf103d4, 0x405a, &s3);

        /* The Windows 95 driver ends odd-byte monochrome rows with a byte at PIX_TRANS. */
        port_w(0xbae8, 0x0027);
        port_w(0xb6e8, 0x0007);
        color_w(0xa6e8, color());
        color_w(0xa2e8, 0);
        port_w(0xbee8, 0xa080);
        xfer_start(24, CMD_XFER | CMD_PX_MD | 0x200);
        for (int y = 0; y < XH; y++) {
            pc98_wsn_v_f1_writew(0xf1e2e8, 0x0080 >> y, &s3);
            pc98_wsn_v_f1_writeb(0xf1e2e8, 0x01 << y, &s3);
        }
        for (int y = 0; y < XH; y++)
            for (int x = 0; x <= 24; x++)
                check(pix(XX + x, XY + y) == ((x == y || x == 23 - y) ? color() : 0),
                      "WSN-V%d: mixed word/byte PIX_TRANS at (%d, %d)", is_v4 ? 4 : 2, x, y);

        /* Program 53E2h VRAM bank = 0x80 (bank 0) and MMIO bank = 0x15 (0xA8000). */
        pc98_wsn_v_port_out(0x53e3, 0xff, &s3);
        pc98_wsn_v_port_out(0x53e2, 0x80, &s3);
        pc98_wsn_v_port_out(0x54e3, 0x80, &s3);
        pc98_wsn_v_port_out(0x54e2, 0x80, &s3);
        pc98_wsn_v_port_out(0x53e3, 0x15, &s3);
        pc98_wsn_v_port_out(0x53e2, 0x15, &s3);
        pc98_wsn_v_port_out(0x54e2, 0x00, &s3);
        check(pc98_wsn_v_port_in(0x53e2, &s3) == 0x80, "WSN-V: bank_vram should remain 80h");

        /* F00000h 64 KB VRAM banking across bank 0 and bank 1 (64 KB offset). */
        pc98_wsn_v_f0_writeb(0xf00010, 0x5a, &s3);
        pc98_wsn_v_port_out(0x53e3, 0x7e, &s3);
        pc98_wsn_v_port_out(0x53e2, 0x02, &s3); /* 64 KB bank 1 -> 0x82 */
        pc98_wsn_v_f0_writeb(0xf00010, 0xa5, &s3);
        check(vram[0x00010] == 0x5a && vram[0x10010] == 0xa5, "WSN-V: F00000h 64 KB banking failed");

        /* Streams Processor 32-bit write & read via Old MMIO (54E2h |= 0xA0). */
        pc98_wsn_v_port_out(0x54e3, 0xa0, &s3);
        pc98_wsn_v_port_out(0x54e2, 0xa0, &s3);
        pc98_wsn_v_f0_writel(0xf08180, 0x05000000u, &s3);
        check(pc98_wsn_v_f0_readl(0xf08180, &s3) == 0x05000000u, "WSN-V: Streams 8180h R/W failed");
        pc98_wsn_v_port_out(0x54e2, 0x00, &s3);

        /* E-Bank mode: I/O low (00b), 32 KB VRAM (10b), and MMIO (10b + A0h). */
        pc98_wsn_v_port_out(0x54e3, 0x0c, &s3);
        pc98_wsn_v_port_out(0x54e2, 0x00, &s3);
        pc98_wsn_v_ebank_writeb(0xe03d4, 0x2d, &s3);
        check(pc98_wsn_v_ebank_readb(0xe03d5, &s3) == 0x88, "WSN-V: E-Bank I/O low failed");
        pc98_wsn_v_port_out(0x54e2, 0x08, &s3);
        pc98_wsn_v_port_out(0x53e3, 0x7f, &s3);
        pc98_wsn_v_port_out(0x53e2, 0x03, &s3); /* 32 KB bank 3 -> offset 0x18000 */
        pc98_wsn_v_ebank_writeb(0xe0020, 0x3c, &s3);
        check(vram[0x18020] == 0x3c, "WSN-V: E-Bank 32 KB VRAM banking failed");
        pc98_wsn_v_port_out(0x54e3, 0xa0, &s3);
        pc98_wsn_v_port_out(0x54e2, 0xa0, &s3);
        check(pc98_wsn_v_ebank_readl(0xe0180, &s3) == 0x05000000u, "WSN-V: E-Bank Streams read failed");
    }
}

/* Where an image transfer leaves the drawing position: with bus size 10b "one pixel below the
   lower left hand corner of the image rectangle", with 11b "one pixel to the right of the top
   right corner" (Trio32/64 p. 18-12, Trio64V+ p. 20-9, Vision868 and Vision968 p. 2-3). The books
   don't say it for 8 and 16 bits; a real Trio64V+ ends 16-bit transfers like 10b ones. */
static void
check_xfer_end(int width, int bus, const char *what, int mmio)
{
    int x = (bus == 3) ? (XX + width) : XX;
    int y = (bus == 3) ? XY : (XY + XH);

    check((port_r(0x86e8) == x) && (port_r(0x82e8) == y), "%s %s: CUR_X/CUR_Y end at %u,%u, not %d,%d", what,
          mmio ? "MMIO" : "port", port_r(0x86e8), port_r(0x82e8), x, y);
}

static void
xfer_end(int unit, int bus)
{
    for (int mmio = 0; mmio <= !!(cur_chip->bit & C_MMIO); mmio++) {
        if (bus != 3) {
            xfer_through(unit, mmio);
            check_xfer_end(5, bus, "through", mmio);
        }
        xfer_across(unit, mmio, bus);
        check_xfer_end(13, bus, "across", mmio);
    }
}

static void
test_xfer_end_16(void)
{
    xfer_end(2, 1);
}

static void
test_xfer_end_10b(void)
{
    if (cur_chip->bit & C_BUS32)
        xfer_end(4, 2);
}

static void
test_xfer_end_11b(void)
{
    xfer_end(4, 3);
}

/* Chips with a databook here, whose BitBLT examples the BitBLT tests encode. */
#define C_BOOK (C_928 | C_928PCI | C_864 | C_964 | C_868 | C_968 | C_TRIO32 | C_TRIO64 | C_TRIO64V | C_TRIO64V2)

/* Chips with the CR33/CR35 write-protection locks: the 86C928 (pp. 7-3
   and 7-5), Vision864/964 and Trio32/64/V+ books document them, and the
   Vision868/968 and Trio64V2 books, which describe only how those chips
   differ, list no change to CR33 or CR35. S3_HAS_CR33_CR35_LOCKS() in
   vid_s3.c has the details. */
#define C_CR33_CR35_LOCKS (C_928 | C_928PCI | C_BUS32)

/* BitBLT, draw, write, X major (bit 6 = 0); bits 7 and 5 are the Y and X directions. */
#define CMD_BLT 0xc011

/* What the screen holds around the BitBLT sources. */
#define BLT_OLD 0x5a5a5a5a

/* The bitmap the BitBLT tests copy from. */
static uint32_t
blt_pixel(int x, int y)
{
    return ((0x2545f491 * (uint32_t) (y * 1024 + x + 7)) >> 3) & depth_mask();
}

static void
pix_w(int x, int y, uint32_t val)
{
    uint32_t addr = (y * s3.width + x) * (cur_bpp / 8);

    for (int b = 0; b < cur_bpp / 8; b++)
        vram[addr + b] = val >> (b * 8);
}

/* A w x h source of blt_pixel() at (x, y) on a screen of BLT_OLD. */
static void
blt_source(int x, int y, int w, int h)
{
    memset(vram, 0x5a, sizeof(vram));
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++)
            pix_w(x + i, y + j, blt_pixel(x + i, y + j));
}

/* BitBLT as in the books' example: (x1, y1) and (x2, y2) are the top left corners of the source and
   the destination; for X negative both start at x + WIDTH - 1, for Y negative at y + HEIGHT - 1. */
static void
blt(int x1, int y1, int x2, int y2, int w, int h, int xpos, int ypos, uint16_t extra)
{
    if (!xpos) {
        x1 += w - 1;
        x2 += w - 1;
    }
    if (!ypos) {
        y1 += h - 1;
        y2 += h - 1;
    }
    port_w(0x86e8, x1); /* CUR_X: the source */
    port_w(0x82e8, y1); /* CUR_Y */
    port_w(0x8ee8, x2); /* DESTX_DISTP: the destination */
    port_w(0x8ae8, y2); /* DESTY_AXSTP */
    port_w(0x96e8, w - 1);
    port_w(0xbee8, 0x0000 | (h - 1));
    port_w(0x9ae8, CMD_BLT | (xpos ? 0x20 : 0) | (ypos ? 0x80 : 0) | extra);
}

/* The expected pixel after a copy of the w x h source at (x1, y1) to (x2, y2), with `dst` the value
   of a copied pixel: the destination holds the source as it was before, the rest of the source is
   unchanged, everything else still BLT_OLD. */
static uint32_t
blt_want(int x, int y, int x1, int y1, int x2, int y2, int w, int h, uint32_t dst)
{
    if ((x >= x2) && (x < x2 + w) && (y >= y2) && (y < y2 + h))
        return dst;
    if ((x >= x1) && (x < x1 + w) && (y >= y1) && (y < y1 + h))
        return blt_pixel(x, y);
    return BLT_OLD & depth_mask();
}

/* Check the copy over both rectangles and the ring around them. */
static void
check_blt(int x1, int y1, int x2, int y2, int w, int h, const char *what)
{
    int bad = 0;

    for (int y = MIN(y1, y2) - 1; y <= MAX(y1, y2) + h; y++) {
        for (int x = MIN(x1, x2) - 1; x <= MAX(x1, x2) + w; x++) {
            uint32_t want = blt_want(x, y, x1, y1, x2, y2, w, h, blt_pixel(x - x2 + x1, y - y2 + y1));

            if ((pix(x, y) != want) && !bad++)
                check(0, "%s: pixel (%d, %d) is %X, not %X", what, x, y, pix(x, y), want);
        }
    }
}

static const char *const dir_names[4] = { "-X-Y", "+X-Y", "-X+Y", "+X+Y" };

/* BitBLT through the plane: display memory as the colour source and FRGD_MIX NEW (0067h) copy the
   source rectangle (86C928 11.3.8, p. 11-10; Vision864 and Vision964 11.3.3.6, p. 11-15;
   Vision868 and Vision968 5.4.3.6, p. 5-19; Trio32/64 13.3.3.6, p. 13-17; Trio64V+ 15.4.3.6,
   p. 15-17). The 86C928 book writes the X negative start as x1 - WIDTH - 1, the later books as
   x1 + WIDTH - 1. With PIX_CNTL A000h FRGD_MIX always selects, so BKGD_MIX doesn't matter: each
   copy runs with it left at "leave" (0003h) and at NEW (0007h). */
static void
blt_copy(int x1, int y1, int x2, int y2, int w, int h, int xpos, int ypos, const char *what)
{
    char name[48];

    for (int i = 0; i < 2; i++) {
        uint16_t bkgd_mix = i ? 0x0007 : 0x0003;

        blt_source(x1, y1, w, h);
        port_w(0xbee8, 0xa000); /* PIX_CNTL: FRGD_MIX selects */
        port_w(0xbae8, 0x0067); /* FRGD_MIX: display memory, NEW */
        port_w(0xb6e8, bkgd_mix);
        blt(x1, y1, x2, y2, w, h, xpos, ypos, 0);
        snprintf(name, sizeof(name), "%s, BKGD_MIX %04X", what, bkgd_mix);
        check_blt(x1, y1, x2, y2, w, h, name);
    }
}

/* Disjoint rectangles, each direction. */
static void
test_blt_dirs(void)
{
    char what[32];

    for (int d = 0; d < 4; d++) {
        snprintf(what, sizeof(what), "disjoint %s", dir_names[d]);
        blt_copy(20, 10, 60, 30, 9, 5, d & 1, d & 2, what);
    }
}

/* Overlapping rectangles: "If x1 > x2 then X Positive, else X Negative", the same for Y (the books'
   case 2, same pages). Shifts by one pixel, by several and diagonally. */
static void
test_blt_overlap(void)
{
    static const int shifts[][2] = {
        { 3,  2  },
        { -3, 2  },
        { 3,  -2 },
        { -3, -2 },
        { 1,  0  },
        { -1, 0  },
        { 8,  0  },
        { -8, 0  },
        { 0,  1  },
        { 0,  -1 }
    };
    char what[32];

    for (size_t i = 0; i < sizeof(shifts) / sizeof(shifts[0]); i++) {
        int x2 = 30 + shifts[i][0];
        int y2 = 20 + shifts[i][1];

        snprintf(what, sizeof(what), "overlap %+d,%+d", shifts[i][0], shifts[i][1]);
        blt_copy(30, 20, x2, y2, 12, 5, 30 >= x2, 20 >= y2, what);
    }
}

/* A BitBLT goes through the mix and the write mask like any drawing (FRGD_MIX bits 3-0 and WRT_MASK,
   same pages as in test_mixes() and test_wrt_mask()): XOR with the destination, and NEW with a
   write mask in both directions. The scissors clip the destination, not the source (as in
   test_rect_scissors()). */
static void
test_blt_mix_mask(void)
{
    uint32_t mask = 0x0ff0f03c & depth_mask();
    uint32_t old  = BLT_OLD & depth_mask();
    int      bad  = 0;

    blt_source(20, 10, 9, 5);
    port_w(0xbee8, 0xa000);
    port_w(0xbae8, 0x0065); /* FRGD_MIX: display memory, XOR */
    blt(20, 10, 60, 30, 9, 5, 1, 1, 0);
    for (int y = 29; y <= 35; y++)
        for (int x = 59; x <= 69; x++) {
            uint32_t want = blt_want(x, y, 20, 10, 60, 30, 9, 5, blt_pixel(x - 40, y - 20) ^ old);

            if ((pix(x, y) != want) && !bad++)
                check(0, "XOR: pixel (%d, %d) is %X, not %X", x, y, pix(x, y), want);
        }

    for (int d = 0; d < 4; d += 3) {
        bad = 0;
        blt_source(20, 10, 9, 5);
        color_w(0xaae8, mask);
        port_w(0xbae8, 0x0067);
        port_w(0xb6e8, 0x0007); /* BKGD_MIX NEW too, as a driver may leave it */
        blt(20, 10, 60, 30, 9, 5, d & 1, d & 2, 0);
        for (int y = 29; y <= 35; y++)
            for (int x = 59; x <= 69; x++) {
                uint32_t src  = blt_pixel(x - 40, y - 20);
                uint32_t want = blt_want(x, y, 20, 10, 60, 30, 9, 5, (src & mask) | (old & ~mask));

                if ((pix(x, y) != want) && !bad++)
                    check(0, "WRT_MASK %s: pixel (%d, %d) is %X, not %X", dir_names[d], x, y, pix(x, y), want);
            }
    }

    bad = 0;
    blt_source(20, 10, 9, 5);
    color_w(0xaae8, 0xffffffff);
    port_w(0xbee8, 0x1000 | 31); /* SCISSORS_T */
    port_w(0xbee8, 0x2000 | 62); /* SCISSORS_L */
    port_w(0xbee8, 0x3000 | 32); /* SCISSORS_B */
    port_w(0xbee8, 0x4000 | 65); /* SCISSORS_R */
    blt(20, 10, 60, 30, 9, 5, 1, 1, 0);
    for (int y = 29; y <= 35; y++)
        for (int x = 59; x <= 69; x++) {
            int      in   = (x >= 62) && (x <= 65) && (y >= 31) && (y <= 32);
            uint32_t want = in ? blt_pixel(x - 40, y - 20) : old;

            if ((pix(x, y) != want) && !bad++)
                check(0, "scissors: pixel (%d, %d) is %X, not %X", x, y, pix(x, y), want);
        }
}

/* BitBLT across the plane: PIX_CNTL A0C0h lets display memory select the mix. A pixel of the source
   reads as 1 if all its bits enabled in RD_MASK are 1s (86C928 11.3.9, p. 11-11; Vision864 and
   Vision964 11.3.3.7, p. 11-16; Vision868 and Vision968 5.4.3.7, p. 5-20; Trio32/64 13.3.3.7,
   pp. 13-18 and 13-19; Trio64V+ 15.4.3.7, p. 15-18). First the books' example: plane 0 read, plane 2
   written, FRGD_MIX logical 1, BKGD_MIX logical 0. Then their note: a 2-colour image from the
   source bits, here read from planes 0 and 1. CMD bit 1 (multi-pixel) set as in the example. */
static void
blt_across(uint32_t rd, uint32_t wrt, uint16_t fmix, uint16_t bmix, uint32_t fg, uint32_t bg, const char *what)
{
    int bad = 0;

    blt_source(20, 10, 9, 5);
    color_w(0xa6e8, fg);
    color_w(0xa2e8, bg);
    color_w(0xaee8, rd);
    color_w(0xaae8, wrt);
    port_w(0xbee8, 0xa0c0); /* PIX_CNTL: display memory selects the mix */
    port_w(0xbae8, fmix);
    port_w(0xb6e8, bmix);
    blt(20, 10, 60, 30, 9, 5, 1, 1, CMD_PX_MD);
    for (int y = 29; y <= 35; y++)
        for (int x = 59; x <= 69; x++) {
            uint32_t bit  = (blt_pixel(x - 40, y - 20) & rd) == rd;
            uint32_t new  = (fmix == 0x0002) ? (bit ? ~0 : 0) : (bit ? fg : bg);
            uint32_t old  = BLT_OLD & depth_mask();
            uint32_t want = blt_want(x, y, 20, 10, 60, 30, 9, 5, ((new & wrt) | (old & ~wrt)) & depth_mask());

            if ((pix(x, y) != want) && !bad++)
                check(0, "%s: pixel (%d, %d) is %X, not %X", what, x, y, pix(x, y), want);
        }
}

static void
test_blt_across(void)
{
    blt_across(0x0001, 0x0004, 0x0002, 0x0001, 0, 0, "plane 0 to plane 2");
    blt_across(0x0003, 0xffffffff, 0x0027, 0x0007, color(), ~color() & depth_mask(), "planes 0+1, 2 colours");
}

/* Colour compare (MULT_MISC, BEE8h index E, bit 8): with SRC NE (bit 7) = 0 the destination isn't
   updated where the source equals COLOR_CMP (B2E8h), with SRC NE = 1 it isn't updated where they
   differ. In 32 bpp COLOR_CMP is two 16-bit registers, low half first (86C928 p. 10-18;
   Vision864 and Vision964 p. 18-18; Vision868 and Vision968 pp. 5-5 and 5-6; Trio32/64 pp. 18-23
   and 18-24, and 13.2, p. 13-2; Trio64V+ p. 20-18). A source of two colours over a destination
   that holds the bitmap. */
static void
test_blt_color_cmp(void)
{
    uint32_t a = 0x00123456 & depth_mask();
    uint32_t b = 0x00abcdef & depth_mask();

    for (int srcne = 0; srcne <= 1; srcne++) {
        int bad = 0;

        blt_source(60, 30, 9, 5);
        for (int y = 10; y < 15; y++)
            for (int x = 20; x < 29; x++)
                pix_w(x, y, ((x > 21) && (x < 26) && (y > 10) && (y < 14)) ? b : a);
        port_w(0xbee8, 0xe100 | (srcne << 7)); /* MULT_MISC: compare on, RSF = 0 */
        color_w(0xb2e8, a);                    /* COLOR_CMP */
        port_w(0xbee8, 0xa000);
        port_w(0xbae8, 0x0067);
        blt(20, 10, 60, 30, 9, 5, 1, 1, 0);
        for (int y = 30; y < 35; y++)
            for (int x = 60; x < 69; x++) {
                uint32_t src  = (((x - 40) > 21) && ((x - 40) < 26) && ((y - 20) > 10) && ((y - 20) < 14)) ? b : a;
                int      keep = srcne ? (src != a) : (src == a);
                uint32_t want = keep ? blt_pixel(x, y) : src;

                if ((pix(x, y) != want) && !bad++)
                    check(0, "SRC NE %d: pixel (%d, %d) is %X, not %X", srcne, x, y, pix(x, y), want);
            }
    }
}

/* Where a BitBLT leaves the position registers. The books don't say; a real Trio64V+ (rev 44) leaves
   CUR_X/CUR_Y at the source start, DESTX_DISTP at the destination start X and DESTY_AXSTP one line
   past the destination's last line, in each direction. */
static void
test_blt_end(void)
{
    for (int d = 0; d < 4; d++) {
        int xpos = d & 1, ypos = d & 2;
        int sx = xpos ? 20 : 28, sy = ypos ? 10 : 14;
        int dx = xpos ? 60 : 68, dy = ypos ? 30 : 34;

        blt_copy(20, 10, 60, 30, 9, 5, xpos, ypos, dir_names[d]);
        check((port_r(0x86e8) == sx) && (port_r(0x82e8) == sy), "%s: CUR_X/CUR_Y end at %u,%u, not %d,%d",
              dir_names[d], port_r(0x86e8), port_r(0x82e8), sx, sy);
        check((port_r(0x8ee8) == dx) && (port_r(0x8ae8) == (ypos ? dy + 5 : dy - 5)),
              "%s: DESTX/DESTY end at %u,%u, not %d,%d", dir_names[d], port_r(0x8ee8), port_r(0x8ae8), dx,
              ypos ? dy + 5 : dy - 5);
    }
}

/* PatBLT, +X, +Y, draw, write, X major (bit 6 = 0). */
#define CMD_PATBLT 0xe0b1

/* Where the PatBLT tests put their 8x8 pattern: X on an 8-pixel boundary, as the books want it. */
#define PAT_X 24

/* PatBLT as in the books' example: the pattern at (PAT_X, y1), tiled into the rectangle at (x2, y2). */
static void
patblt(int y1, int x2, int y2, int w, int h, uint16_t extra)
{
    port_w(0x86e8, PAT_X); /* CUR_X: the pattern */
    port_w(0x82e8, y1);    /* CUR_Y */
    port_w(0x8ee8, x2);    /* DESTX_DISTP: the destination */
    port_w(0x8ae8, y2);    /* DESTY_AXSTP */
    port_w(0x96e8, w - 1);
    port_w(0xbee8, 0x0000 | (h - 1));
    port_w(0x9ae8, CMD_PATBLT | extra);
}

/* CMD bit 1 (multi-pixel) in the books' example of a PatBLT through the plane: set in the 86C928 and
   Vision864/964 books, not in the later ones. */
static uint16_t
patblt_px_md(void)
{
    return (cur_chip->bit & (C_928 | C_928PCI | C_864 | C_964)) ? CMD_PX_MD : 0;
}

/* The pattern pixel for the destination pixel (x, y). */
static uint32_t
pat_pixel(int y1, int x, int y)
{
    return blt_pixel(PAT_X + (x & 7), y1 + (y & 7));
}

/* A PatBLT with the colour source display memory and the mix NEW: check the destination and the ring
   around it. */
static void
patblt_copy(int y1, int x2, int y2, int w, int h)
{
    int bad = 0;

    blt_source(PAT_X, y1, 8, 8);
    port_w(0xbee8, 0xa000); /* PIX_CNTL: FRGD_MIX selects */
    port_w(0xbae8, 0x0067); /* FRGD_MIX: display memory, NEW */
    patblt(y1, x2, y2, w, h, patblt_px_md());
    for (int y = y2 - 1; y <= y2 + h; y++)
        for (int x = x2 - 1; x <= x2 + w; x++) {
            int      in   = (x >= x2) && (x < x2 + w) && (y >= y2) && (y < y2 + h);
            uint32_t want = in ? pat_pixel(y1, x, y) : (BLT_OLD & depth_mask());

            if ((pix(x, y) != want) && !bad++)
                check(0, "pattern at y %d, %dx%d at (%d, %d): pixel (%d, %d) is %X, not %X", y1, w, h, x2, y2, x, y,
                      pix(x, y), want);
        }
}

/* PatBLT through the plane: an 8x8 pattern is tiled into the destination, each copy "aligned to an
   8-pixel boundary (x coordinate = 0, 8, etc.)", "with pixels outside the destination rectangle boundary
   not being drawn" (86C928 11.3.10, p. 11-13; Vision864 and Vision964 11.3.3.8, p. 11-18; Vision868 and
   Vision968 5.4.3.8, p. 5-22; Trio32/64 13.3.3.8, p. 13-20; Trio64V+ 15.4.3.8, p. 15-20; the second
   quote only from the 868 on). The top line is a multiple of 8, as the books say nothing about Y. */
static void
test_patblt(void)
{
    static const int sizes[][2] = {
        { 1, 1 },
        { 3, 2 },
        { 8, 8 },
        { 9, 9 }
    };

    for (int k = 0; k < 8; k++)
        patblt_copy(16, 56 + k, 32, 19, 11);
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
        patblt_copy(16, 59, 32, sizes[i][0], sizes[i][1]);
}

/* The pattern's lines: a real Trio64V+ (rev 44) aligns them to the screen too, line (y & 7) counted
   from CUR_Y, also with CUR_Y not a multiple of 8. CUR_X and CUR_Y stay at the pattern, DESTX_DISTP at
   the destination's left edge, DESTY_AXSTP ends one line past its last line. */
static void
test_patblt_y(void)
{
    static const int pos[][2] = {
        { 16, 35 },
        { 16, 39 },
        { 17, 32 },
        { 17, 35 },
        { 19, 32 },
        { 22, 37 },
        { 23, 39 }
    };

    for (size_t i = 0; i < sizeof(pos) / sizeof(pos[0]); i++) {
        int y1 = pos[i][0], y2 = pos[i][1];

        patblt_copy(y1, 59, y2, 19, 11);
        check((port_r(0x86e8) == PAT_X) && (port_r(0x82e8) == y1), "CUR_X/CUR_Y end at %u,%u, not %d,%d",
              port_r(0x86e8), port_r(0x82e8), PAT_X, y1);
        check((port_r(0x8ee8) == 59) && (port_r(0x8ae8) == y2 + 11), "DESTX/DESTY end at %u,%u, not %d,%d",
              port_r(0x8ee8), port_r(0x8ae8), 59, y2 + 11);
    }
}

/* A PatBLT goes through the mix, the write mask, the scissors and the colour compare like a BitBLT
   (same pages as in test_blt_mix_mask() and test_blt_color_cmp()). Colours "are affected only by the
   mix selected" (the 868 and later books, same pages as in test_patblt()). */
static void
test_patblt_mix_mask(void)
{
    enum {
        XOR,
        MASK,
        SCISSORS,
        CMP_EQ,
        CMP_NE
    };
    static const char *const names[] = { "XOR", "WRT_MASK", "scissors", "SRC NE 0", "SRC NE 1" };
    uint32_t                 mask    = 0x0ff0f03c & depth_mask();
    uint32_t                 old     = BLT_OLD & depth_mask();
    uint32_t                 key     = blt_pixel(PAT_X + 2, 16 + 3);

    for (int kind = XOR; kind <= CMP_NE; kind++) {
        int bad = 0;

        blt_source(PAT_X, 16, 8, 8);
        for (int i = 0; i < 4; i++) /* The colour compare skips or keeps this column */
            pix_w(PAT_X + 5, 16 + i, key);
        port_w(0xbee8, 0xe000 | ((kind == CMP_EQ) ? 0x100 : ((kind == CMP_NE) ? 0x180 : 0)));
        color_w(0xb2e8, key); /* COLOR_CMP */
        color_w(0xaae8, (kind == MASK) ? mask : 0xffffffff);
        port_w(0xbee8, 0x1000 | ((kind == SCISSORS) ? 34 : 0)); /* SCISSORS_T */
        port_w(0xbee8, 0x2000 | ((kind == SCISSORS) ? 62 : 0)); /* SCISSORS_L */
        port_w(0xbee8, 0x3000 | ((kind == SCISSORS) ? 40 : 767));
        port_w(0xbee8, 0x4000 | ((kind == SCISSORS) ? 71 : 1023));
        port_w(0xbee8, 0xa000);
        port_w(0xbae8, (kind == XOR) ? 0x0065 : 0x0067);
        patblt(16, 59, 32, 19, 11, patblt_px_md());
        for (int y = 31; y <= 43; y++)
            for (int x = 58; x <= 78; x++) {
                uint32_t src  = pix(PAT_X + (x & 7), 16 + (y & 7));
                uint32_t want = src;

                if (kind == XOR)
                    want = src ^ old;
                else if (kind == MASK)
                    want = (src & mask) | (old & ~mask);
                else if (kind == SCISSORS)
                    want = ((x >= 62) && (x <= 71) && (y >= 34) && (y <= 40)) ? src : old;
                else if (kind == CMP_EQ)
                    want = (src == key) ? old : src;
                else if (kind == CMP_NE)
                    want = (src == key) ? src : old;
                if ((x < 59) || (x > 77) || (y < 32) || (y > 42))
                    want = old;

                if ((pix(x, y) != want) && !bad++)
                    check(0, "%s: pixel (%d, %d) is %X, not %X", names[kind], x, y, pix(x, y), want);
            }
    }
}

/* PatBLT across the plane: PIX_CNTL A0C0h, the pattern selects the mix. A pixel reads as 1 if all its
   bits enabled in RD_MASK are 1s (86C928 11.3.11, p. 11-14; Vision864 and Vision964 11.3.3.9, p. 11-19;
   Vision868 and Vision968 5.4.3.9, p. 5-23; Trio32/64 13.3.3.9, p. 13-21; Trio64V+ 15.4.3.9, p. 15-21).
   The books' example (plane 0 to plane 2) and their note (a 2-colour pattern, here from planes 0 and 1). */
static void
patblt_across(uint32_t rd, uint32_t wrt, uint16_t fmix, uint16_t bmix, uint32_t fg, uint32_t bg, const char *what)
{
    uint32_t old = BLT_OLD & depth_mask();
    int      bad = 0;

    blt_source(PAT_X, 16, 8, 8);
    color_w(0xa6e8, fg);
    color_w(0xa2e8, bg);
    color_w(0xaee8, rd);
    color_w(0xaae8, wrt);
    port_w(0xbee8, 0xa0c0); /* PIX_CNTL: display memory selects the mix */
    port_w(0xbae8, fmix);
    port_w(0xb6e8, bmix);
    patblt(16, 59, 32, 19, 11, CMD_PX_MD);
    for (int y = 31; y <= 43; y++)
        for (int x = 58; x <= 78; x++) {
            uint32_t bit  = (pat_pixel(16, x, y) & rd) == rd;
            uint32_t new  = (fmix == 0x0002) ? (bit ? ~0 : 0) : (bit ? fg : bg);
            int      in   = (x >= 59) && (x <= 77) && (y >= 32) && (y <= 42);
            uint32_t want = in ? (((new & wrt) | (old & ~wrt)) & depth_mask()) : old;

            if ((pix(x, y) != want) && !bad++)
                check(0, "%s: pixel (%d, %d) is %X, not %X", what, x, y, pix(x, y), want);
        }
}

static void
test_patblt_across(void)
{
    patblt_across(0x0001, 0x0004, 0x0002, 0x0001, 0, 0, "plane 0 to plane 2");
    patblt_across(0x0003, 0xffffffff, 0x0027, 0x0007, color(), ~color() & depth_mask(), "planes 0+1, 2 colours");
}

/* External clipping (MULT_MISC, BEE8h index E, bit 5): "Only pixels outside the clipping rectangle are
   drawn" (86C928 p. 10-18, Vision864 and Vision964 p. 18-18, Trio32/64 p. 18-23, Trio64V+ p. 20-18),
   and it applies to all bitmap updates (86C928 p. 11-2, Vision864 and Vision964 p. 11-5, Vision868 and
   Vision968 p. 5-9, Trio32/64 p. 13-7, Trio64V+ p. 15-8). A real Trio64V+ (rev 44) does so for a
   rectangle fill and a BitBLT. */
static void
test_ext_clip(void)
{
    uint32_t old = BLT_OLD & depth_mask();
    int      bad = 0;

    memset(vram, 0x5a, sizeof(vram));
    port_w(0xbee8, 0x1000 | 52);  /* SCISSORS_T */
    port_w(0xbee8, 0x2000 | 105); /* SCISSORS_L */
    port_w(0xbee8, 0x3000 | 55);  /* SCISSORS_B */
    port_w(0xbee8, 0x4000 | 110); /* SCISSORS_R */
    port_w(0xbee8, 0xe020);       /* MULT_MISC: external clipping */
    rect_start(100, 50, 20);
    port_w(0xbee8, 0x0000 | 9);
    port_w(0x9ae8, 0x40b1);
    for (int y = 49; y <= 60; y++)
        for (int x = 99; x <= 120; x++) {
            int      in_rect = (x >= 100) && (x <= 119) && (y >= 50) && (y <= 59);
            int      in_clip = (x >= 105) && (x <= 110) && (y >= 52) && (y <= 55);
            uint32_t want    = (in_rect && !in_clip) ? color() : old;

            if ((pix(x, y) != want) && !bad++)
                check(0, "fill: pixel (%d, %d) is %X, not %X", x, y, pix(x, y), want);
        }

    bad = 0;
    blt_source(20, 10, 9, 5);
    port_w(0xbee8, 0x1000 | 31);
    port_w(0xbee8, 0x2000 | 62);
    port_w(0xbee8, 0x3000 | 32);
    port_w(0xbee8, 0x4000 | 65);
    port_w(0xbee8, 0xe020);
    port_w(0xbee8, 0xa000);
    port_w(0xbae8, 0x0067);
    blt(20, 10, 60, 30, 9, 5, 1, 1, 0);
    for (int y = 29; y <= 35; y++)
        for (int x = 59; x <= 69; x++) {
            int      in_clip = (x >= 62) && (x <= 65) && (y >= 31) && (y <= 32);
            uint32_t want    = blt_want(x, y, 20, 10, 60, 30, 9, 5, in_clip ? old : blt_pixel(x - 40, y - 20));

            if ((pix(x, y) != want) && !bad++)
                check(0, "BitBLT: pixel (%d, %d) is %X, not %X", x, y, pix(x, y), want);
        }
}

enum {
    LINE_BRESENHAM,
    LINE_RADIAL,
    LINE_SSV
};

static const char *const line_names[3] = { "line", "radial line", "short stroke" };

/* A step in each of the 8 directions, counterclockwise from +X (Trio32/64 p. 18-12). */
static const int dir_x[8] = { 1, 1, 0, -1, -1, -1, 0, 1 };
static const int dir_y[8] = { 0, -1, -1, -1, 0, 1, 1, 1 };

/* Draw `count` connected lines of `len` + 1 pixels from (x, y), in the directions `dirs`, as in
   Trio32/64 13.3.3.1 (p. 13-9) and 13.3.3.10 (p. 13-22). `last_off` is CMD bit 2. */
static void
draw_chain(int kind, int last_off, int x, int y, const int *dirs, int count, int len)
{
    port_w(0x86e8, x);
    port_w(0x82e8, y);
    if (kind == LINE_SSV)
        port_w(0x9ae8, 0x121b | (last_off << 2));

    for (int i = 0; i < count; i++) {
        int d   = dirs[i];
        int min = dir_x[d] && dir_y[d] ? len : 0; /* The major axis is `len` long */

        switch (kind) {
            case LINE_BRESENHAM:
                port_w(0x86e8, x);
                port_w(0x82e8, y);
                port_w(0x96e8, len);
                port_w(0x8ae8, 2 * min);
                port_w(0x8ee8, 2 * (min - len));
                port_w(0x92e8, 2 * min - len - (dir_x[d] < 0));
                port_w(0x9ae8, 0x2011 | (last_off << 2) | (dir_x[d] >= 0 ? 0x20 : 0) | (!dir_x[d] ? 0x40 : 0) | (dir_y[d] >= 0 ? 0x80 : 0));
                break;
            case LINE_RADIAL:
                port_w(0x86e8, x);
                port_w(0x82e8, y);
                port_w(0x96e8, len);
                port_w(0x9ae8, 0x2019 | (last_off << 2) | (d << 5));
                break;
            default:
                if (i & 1)
                    port_w(0x9ee8, (dirs[i - 1] << 5 | 0x10 | len) | ((d << 5 | 0x10 | len) << 8));
                else if (i == count - 1)
                    port_w(0x9ee8, d << 5 | 0x10 | len);
                break;
        }
        x += dir_x[d] * len;
        y += dir_y[d] * len;
    }
}

/* CMD bit 2: "Last pixel of line or vector draw will not be drawn" (86C928 p. 10-9, Vision864 and
   Vision964 p. 18-8, Trio32/64 p. 18-11, Trio64V+ p. 20-8), and S3.TXT lines 915-918 "for mixes such
   as XOR where drawing the same pixel twice would give the wrong color". Connected lines drawn in
   XOR, each from the last one's end, with the bit set draw every pixel once. A real Trio64V+
   (rev 44) does so for all three kinds of line, also a line of one pixel. */
static void
test_last_pixel(void)
{
    static const int square[4]  = { 0, 6, 4, 2 };
    static const int diamond[4] = { 7, 5, 3, 1 };
    uint32_t         old        = 0x5a5a5a5a & depth_mask();

    for (int kind = LINE_BRESENHAM; kind <= LINE_SSV; kind++)
        for (int last_off = 0; last_off < 2; last_off++)
            for (int shape = 0; shape < 3; shape++) {
                /* A closed square, a closed diamond, and a line of one pixel. */
                const int *dirs  = (shape == 1) ? diamond : square;
                int        count = (shape == 2) ? 1 : 4;
                int        len   = (shape == 2) ? 0 : 8;
                int        hits[30][24];
                int        x   = 50;
                int        y   = 40;
                int        bad = 0;

                memset(hits, 0, sizeof(hits));
                memset(vram, 0x5a, sizeof(vram));
                port_w(0xbee8, 0xa000);
                port_w(0xbae8, 0x0025); /* FRGD_MIX: FRGD_COLOR, XOR */
                color_w(0xa6e8, color());
                draw_chain(kind, last_off, x, y, dirs, count, len);

                for (int i = 0; i < count; i++) {
                    for (int k = 0; k <= len - last_off; k++)
                        hits[y + dir_y[dirs[i]] * k - 30][x + dir_x[dirs[i]] * k - 40]++;
                    x += dir_x[dirs[i]] * len;
                    y += dir_y[dirs[i]] * len;
                }
                for (y = 30; y < 60; y++)
                    for (x = 40; x < 64; x++) {
                        uint32_t want = (hits[y - 30][x - 40] & 1) ? old ^ color() : old;

                        if ((pix(x, y) != want) && !bad++)
                            check(0, "%s, shape %d, CMD bit 2 = %d: pixel (%d, %d) is %X, not %X", line_names[kind],
                                  shape, last_off, x, y, pix(x, y), want);
                    }
            }
}

/* Where the lines start, and how far they reach. */
#define LX 60
#define LY 50
#define LR 20

static uint32_t line_want[2 * LR + 1][2 * LR + 1];

static void
line_clear(void)
{
    memset(vram, 0x5a, sizeof(vram));
    for (int y = 0; y <= 2 * LR; y++)
        for (int x = 0; x <= 2 * LR; x++)
            line_want[y][x] = BLT_OLD & depth_mask();
}

/* Pixel `k` of a line from (LX, LY) to (LX + dx, LY + dy), as an offset from its start: the nearest
   one to the ideal line. Halfway between two pixels the Bresenham constants of the books' example
   step away from the start if X goes right, else a pixel later. */
static void
line_pixel(int dx, int dy, int k, int *x, int *y)
{
    int max   = MAX(abs(dx), abs(dy));
    int min   = MIN(abs(dx), abs(dy));
    int minor = max ? ((2 * k * min + max - (dx < 0)) / (2 * max)) : 0;

    *x = (abs(dx) >= abs(dy) ? k : minor) * (dx < 0 ? -1 : 1);
    *y = (abs(dx) >= abs(dy) ? minor : k) * (dy < 0 ? -1 : 1);
}

/* What is wanted for `len` pixels of a line, the first `len` bits of `pattern` choosing the colour. */
static void
line_expect(int dx, int dy, int len, uint32_t pattern, uint32_t fg, uint32_t bg)
{
    for (int k = 0; k < len; k++) {
        int x, y;

        line_pixel(dx, dy, k, &x, &y);
        line_want[LR + y][LR + x] = (pattern & (0x80000000u >> (k & 31))) ? fg : bg;
    }
}

static void
check_line(const char *what, int dx, int dy)
{
    int bad = 0;

    for (int y = -LR; y <= LR; y++)
        for (int x = -LR; x <= LR; x++)
            if ((pix(LX + x, LY + y) != line_want[LR + y][LR + x]) && !bad++)
                check(0, "%s to %+d,%+d: pixel %+d,%+d is %X, not %X", what, dx, dy, x, y, pix(LX + x, LY + y),
                      line_want[LR + y][LR + x]);
}

/* Solid line as in the books' example, MAJ_AXIS_PCNT "the number of pixels along the major axis - 1". */
static void
line(int dx, int dy, uint16_t cmd)
{
    int max = MAX(abs(dx), abs(dy));
    int min = MIN(abs(dx), abs(dy));

    port_w(0x86e8, LX);
    port_w(0x82e8, LY);
    port_w(0x96e8, max);
    port_w(0x8ae8, 2 * min);
    port_w(0x8ee8, 2 * (min - max));
    port_w(0x92e8, 2 * min - max - (dx < 0));
    port_w(0x9ae8, cmd | (dx >= 0 ? 0x20 : 0) | (abs(dy) > abs(dx) ? 0x40 : 0) | (dy >= 0 ? 0x80 : 0));
}

/* Radial line: CMD bits 7-5 are the direction. */
static void
line_radial(int d, int len, uint16_t cmd)
{
    port_w(0x86e8, LX);
    port_w(0x82e8, LY);
    port_w(0x96e8, len);
    port_w(0x9ae8, cmd | 0x0008 | (d << 5));
}

static void
line_setup(void)
{
    line_clear();
    port_w(0xbee8, 0xa000);
    port_w(0xbae8, 0x0027); /* FRGD_MIX: FRGD_COLOR, NEW */
    color_w(0xa6e8, color());
}

/* One of the 8 octants of a line that is `a` pixels long in the major axis and `b` in the other one. */
static void
octant(int o, int a, int b, int *dx, int *dy)
{
    *dx = ((o & 1) ? b : a) * ((o & 2) ? -1 : 1);
    *dy = ((o & 1) ? a : b) * ((o & 4) ? -1 : 1);
}

/* Bresenham lines (86C928 11.3.1, p. 11-3; Vision864 and Vision964 11.3.3.1, p. 11-7; Vision868 and
   Vision968 5.4.3.1, p. 5-11; Trio32/64 13.3.3.1, p. 13-9; Trio64V+ 15.4.3.1, p. 15-9) and radial lines
   (CMD bits 7-5 and 3: 86C928 p. 10-9, Vision864 and Vision964 p. 18-8, Trio32/64 p. 18-12, Trio64V+
   p. 20-8) in all directions. The Bresenham lines have an odd length, so that no ideal point is halfway
   between two pixels, where the books say nothing. */
static void
test_lines(void)
{
    static const int minor[] = { 0, 1, 6, 13, 17 };
    int              dx, dy;

    for (size_t i = 0; i < sizeof(minor) / sizeof(minor[0]); i++)
        for (int o = 0; o < 8; o++) {
            octant(o, 17, minor[i], &dx, &dy);
            line_setup();
            line(dx, dy, 0x2011);
            line_expect(dx, dy, 18, ~0u, color(), 0);
            check_line("line", dx, dy);
        }
    for (int d = 0; d < 8; d++) {
        line_setup();
        line_radial(d, 13, 0x2011);
        line_expect(dir_x[d] * 13, dir_y[d] * 13, 14, ~0u, color(), 0);
        check_line("radial line", dir_x[d] * 13, dir_y[d] * 13);
    }
}

/* Lines go through the mix, the write mask, the scissors and the colour compare (same pages as in
   test_blt_mix_mask() and test_blt_color_cmp()). */
static void
test_line_mix_mask(void)
{
    uint32_t mask = 0x0ff0f03c & depth_mask();
    uint32_t old  = BLT_OLD & depth_mask();

    for (int steep = 0; steep < 2; steep++) {
        int dx = steep ? -6 : 17;
        int dy = steep ? 17 : 6;

        line_setup();
        port_w(0xbae8, 0x0025); /* FRGD_MIX: FRGD_COLOR, XOR */
        line(dx, dy, 0x2011);
        line_expect(dx, dy, 18, ~0u, color() ^ old, 0);
        check_line("XOR line", dx, dy);

        line_setup();
        color_w(0xaae8, mask);
        line(dx, dy, 0x2011);
        line_expect(dx, dy, 18, ~0u, (color() & mask) | (old & ~mask), 0);
        check_line("WRT_MASK line", dx, dy);
        color_w(0xaae8, 0xffffffff);

        line_setup();
        port_w(0xbee8, 0x1000 | (LY + 1)); /* SCISSORS_T */
        port_w(0xbee8, 0x2000 | (LX - 2)); /* SCISSORS_L */
        port_w(0xbee8, 0x3000 | (LY + 5)); /* SCISSORS_B */
        port_w(0xbee8, 0x4000 | (LX + 9)); /* SCISSORS_R */
        line(dx, dy, 0x2011);
        line_expect(dx, dy, 18, ~0u, color(), 0);
        for (int y = -LR; y <= LR; y++)
            for (int x = -LR; x <= LR; x++)
                if ((x < -2) || (x > 9) || (y < 1) || (y > 5))
                    line_want[LR + y][LR + x] = old;
        check_line("line with scissors", dx, dy);
        port_w(0xbee8, 0x1000);
        port_w(0xbee8, 0x2000);
        port_w(0xbee8, 0x3000 | 767);
        port_w(0xbee8, 0x4000 | 1023);

        for (int srcne = 0; srcne < 2; srcne++)
            for (int eq = 0; eq < 2; eq++) {
                line_setup();
                port_w(0xbee8, 0xe100 | (srcne << 7)); /* MULT_MISC: compare on */
                color_w(0xb2e8, eq ? color() : old);   /* COLOR_CMP */
                line(dx, dy, 0x2011);
                if (eq == srcne)
                    line_expect(dx, dy, 18, ~0u, color(), 0);
                check_line(srcne ? "line, SRC NE 1" : "line, SRC NE 0", dx, dy);
                port_w(0xbee8, 0xe000);
            }
    }
}

/* Short strokes: 8 directions, length "# pixels - 1", and with bit 4 = 0 "Move current position only -
   don't draw"; the byte swap (CMD bit 12) selects which byte goes first (86C928 11.3.12, p. 11-15, and
   p. 10-11; Vision864 and Vision964 11.3.3.10, p. 11-20, and p. 18-10; Vision868 and Vision968 5.4.3.10,
   p. 5-24; Trio32/64 13.3.3.10, p. 13-22, and p. 18-15; Trio64V+ 15.4.3.10, p. 15-22, and p. 20-10). Each
   case writes two strokes; `draw` bit 0 is the first one's bit 4, bit 1 the second one's. */
static void
test_short_strokes(void)
{
    for (int d = 0; d < 8; d++)
        for (int draw = 0; draw < 4; draw++)
            for (int swap = 0; swap < 2; swap++) {
                int      d2    = (d + 2) & 7;
                int      first = d << 5 | ((draw & 1) << 4) | 7;
                int      next  = d2 << 5 | ((draw >> 1) << 4) | 4;
                uint16_t val   = swap ? (first | (next << 8)) : ((first << 8) | next);
                int      x     = 0;
                int      y     = 0;

                line_setup();
                port_w(0x86e8, LX);
                port_w(0x82e8, LY);
                port_w(0x9ae8, 0x021b | (swap << 12));
                port_w(0x9ee8, val);
                for (int k = 0; k <= 7; k++)
                    if (draw & 1)
                        line_want[LR + dir_y[d] * k][LR + dir_x[d] * k] = color();
                x = dir_x[d] * 7;
                y = dir_y[d] * 7;
                for (int k = 0; k <= 4; k++)
                    if (draw & 2)
                        line_want[LR + y + dir_y[d2] * k][LR + x + dir_x[d2] * k] = color();
                check_line(swap ? "short strokes, swap" : "short strokes", dir_x[d], dir_y[d]);
            }
}

/* Textured lines: PIX_CNTL A080h, the CPU data selects the mix (86C928 11.3.2, p. 11-4; Vision864 and
   Vision964 11.3.3.2, p. 11-8; Vision868 and Vision968 5.4.3.2, p. 5-12; Trio32/64 13.3.3.2, p. 13-10;
   Trio64V+ 15.4.3.2, p. 15-10), in 16-bit writes and, on the chips with a 32-bit bus size, in 32-bit
   writes. The books don't say which bit is the first pixel; a real Trio64V+ (rev 44) with the byte swap
   (CMD bit 12) off, as in their example, starts with the highest one. */
static void
line_textured(int dx, int dy, int bus32, uint16_t cmd)
{
    line(dx, dy, cmd | 0x0102 | (bus32 ? 0x0400 : 0x0200));
    if (bus32)
        port_l(0xe2e8, 0x30f3a5c1);
    else {
        port_w(0xe2e8, 0x30f3);
        port_w(0xe2e8, 0xa5c1);
    }
}

static void
test_line_textured(void)
{
    uint32_t bg = ~color() & depth_mask();

    for (int bus32 = 0; bus32 < 2; bus32++) {
        if (bus32 && !(cur_chip->bit & C_BUS32))
            continue;
        for (int o = 0; o < 8; o++) {
            int dx, dy;

            octant(o, 17, 6, &dx, &dy);
            line_setup();
            port_w(0xb6e8, 0x0007); /* BKGD_MIX: BKGD_COLOR, NEW */
            color_w(0xa2e8, bg);
            port_w(0xbee8, 0xa080); /* PIX_CNTL: CPU data selects the mix */
            line_textured(dx, dy, bus32, 0x2011);
            line_expect(dx, dy, 18, 0x30f3a5c1, color(), bg);
            check_line(bus32 ? "textured line, 32-bit" : "textured line, 16-bit", dx, dy);
        }
    }
}

/* The "alternate faster method" for a textured line (86C928 11.3.2, p. 11-4): one 16-bit pattern written
   to COLOR_CMP (B2E8h) instead of the data, "repeated an appropriate number of times to render the
   textured line", here through the port and through MMIO. The later books don't have it, but a real
   Trio64V+ (rev 44) does it too. */
static void
test_line_pattern(void)
{
    uint32_t bg = ~color() & depth_mask();

    for (int mmio = 0; mmio < 2; mmio++) {
        int dx, dy;

        for (int o = 0; o <= 8; o++) {
            octant(o & 7, 19, 6, &dx, &dy);
            if (o == 8) { /* Longer, for a pattern that repeats more than once */
                dx = 50;
                dy = 0;
            }
            port_w(0xbee8, 0xe000); /* MULT_MISC: RSF = 0, no colour compare */
            line_setup();
            port_w(0xb6e8, 0x0007); /* BKGD_MIX: BKGD_COLOR, NEW */
            color_w(0xa2e8, bg);
            port_w(0xbee8, 0xa080); /* PIX_CNTL: CPU data selects the mix */
            line(dx, dy, 0x2313);
            if (mmio)
                mmio_w(0xab2e8, 0x30f3);
            else
                port_w(0xb2e8, 0x30f3);
            if (o < 8) {
                line_expect(dx, dy, 20, 0x30f330f3, color(), bg);
                check_line("textured line, COLOR_CMP", dx, dy);
            } else
                for (int x = 0; x <= 51; x++) {
                    uint32_t want = (x == 51) ? (BLT_OLD & depth_mask()) : ((0x30f3 & (0x8000 >> (x & 15))) ? color() : bg);

                    check(pix(LX + x, LY) == want, "textured line, COLOR_CMP: pixel %d is %X, not %X", x, pix(LX + x, LY),
                          want);
                }
        }

        /* Only a line that waits for data takes it: not one that is done, nor a solid one. */
        for (int kind = 0; kind < 2; kind++) {
            port_w(0xbee8, 0xe000);
            line_setup();
            port_w(0xb6e8, 0x0007);
            color_w(0xa2e8, bg);
            port_w(0xbee8, kind ? 0xa000 : 0xa080);
            if (kind)
                line(17, 6, 0x2011);
            else
                line_textured(17, 6, 0, 0x2011);
            line_expect(17, 6, 18, kind ? ~0u : 0x30f3a5c1, color(), bg);
            color_w(0xa6e8, ~bg & 0x55555555 & depth_mask());
            if (mmio)
                mmio_w(0xab2e8, 0xffff);
            else
                port_w(0xb2e8, 0xffff);
            check_line(kind ? "solid line, then COLOR_CMP" : "textured line, then COLOR_CMP", 17, 6);
        }
    }
}

/* What the 928 book leaves open, as a real Trio64V+ (rev 44) does it: BUS SIZE (CMD bits 10-9) bits of the
   write are the pattern, a word is zero-extended; the byte swap (CMD bit 12), radial lines, and colour
   compare, which compares with the written value at the same time. */
static void
test_line_pattern_var(void)
{
    static const struct {
        uint16_t cmd;
        int      dword;
        uint32_t want;
    } bus[] = {
        { 0x2113, 0, 0xf3f3f3f3 },
        { 0x2113, 1, 0xf3f3f3f3 },
        { 0x2313, 1, 0x30f330f3 },
        { 0x3313, 0, 0xf330f330 },
        { 0x2513, 0, 0x000030f3 },
        { 0x2513, 1, 0xa5c130f3 }
    };
    uint32_t bg = ~color() & depth_mask();

    for (size_t i = 0; i < sizeof(bus) / sizeof(bus[0]) + 3 + 2; i++) {
        int radial = (i >= 6) && (i < 9) ? (int) (i - 6) * 3 : -1;
        int srcne  = (i >= 9) ? (int) (i - 9) : -1;
        int dword  = (i < 6) && bus[i].dword;

        if ((cur_bpp != 8) && (i != 3)) /* At 16 and 32 bpp only the byte swap was checked on the card */
            continue;
        port_w(0xbee8, 0xe000);
        line_setup();
        port_w(0xb6e8, 0x0007);
        color_w(0xa2e8, bg);
        port_w(0xbee8, 0xa080);
        if (srcne >= 0)
            port_w(0xbee8, 0xe100 | (srcne << 7)); /* MULT_MISC: compare on */
        if (radial >= 0)
            line_radial(radial, 19, 0x2313);
        else
            line(19, 0, (i < 6) ? bus[i].cmd : 0x2313);
        if (dword && (i == 2))
            mmio_l(0xab2e8, 0xa5c130f3);
        else if (dword)
            port_l(0xb2e8, 0xa5c130f3);
        else
            port_w(0xb2e8, (srcne >= 0) ? (0x3000 | color()) : 0x30f3);
        if (radial >= 0) {
            for (int k = 0; k < 20; k++)
                line_want[LR + dir_y[radial] * k][LR + dir_x[radial] * k] = (0x30f330f3u & (0x80000000u >> k)) ? color() : bg;
        } else if (i < 6)
            line_expect(19, 0, 20, bus[i].want, color(), bg);
        else /* SRC NE = 0 keeps back the foreground pixels, 1 the background ones */
            line_expect(19, 0, 20, (0x3000 | color()) * 0x10001u, srcne ? color() : (BLT_OLD & depth_mask()),
                        srcne ? (BLT_OLD & depth_mask()) : bg);
        check_line((radial >= 0) ? "radial line, COLOR_CMP" : ((srcne >= 0) ? "line with colour compare, COLOR_CMP" : "textured line, COLOR_CMP"), (int) i, 0);
    }
    port_w(0xbee8, 0xe000);
}

/* CMD bit 4: "Move the current position only - don't draw" (86C928 p. 10-9, Vision864 and Vision964
   p. 18-8, Trio32/64 p. 18-12, Trio64V+ p. 20-8). A real Trio64V+ (rev 44) does so for these three kinds
   of line; the position ends where a drawn line ends. */
static void
test_line_draw_off(void)
{
    for (int kind = 0; kind < 3; kind++) {
        line_setup();
        if (kind == 0)
            line(17, 6, 0x2001);
        else if (kind == 1)
            line_radial(3, 13, 0x2001);
        else {
            port_w(0xbee8, 0xa080);
            line_textured(17, 6, 0, 0x2001);
        }
        drain();
        check_line("line with CMD bit 4 = 0", kind, 0);
        if (kind == 0)
            check((port_r(0x86e8) == LX + 17) && (port_r(0x82e8) == LY + 6),
                  "line, CMD bit 4 = 0: CUR_X/CUR_Y end at %u,%u", port_r(0x86e8), port_r(0x82e8));
        else if (kind == 1)
            check((port_r(0x86e8) == LX - 13) && (port_r(0x82e8) == LY - 13),
                  "radial line, CMD bit 4 = 0: CUR_X/CUR_Y end at %u,%u", port_r(0x86e8), port_r(0x82e8));
    }
}

/* What the books leave open, as a real Trio64V+ (rev 44) does it: which pixel a Bresenham line takes
   halfway between two, and that CUR_X and CUR_Y end at the last pixel, also of a textured line. */
static void
test_line_end(void)
{
    static const int slopes[][2] = {
        { 16, 4 },
        { 18, 5 },
        { 18, 9 }
    };
    int dx, dy;

    for (size_t i = 0; i < sizeof(slopes) / sizeof(slopes[0]); i++)
        for (int o = 0; o < 8; o++) {
            octant(o, slopes[i][0], slopes[i][1], &dx, &dy);
            line_setup();
            line(dx, dy, 0x2011);
            line_expect(dx, dy, slopes[i][0] + 1, ~0u, color(), 0);
            check_line("line", dx, dy);
            check((port_r(0x86e8) == LX + dx) && (port_r(0x82e8) == LY + dy),
                  "line: CUR_X/CUR_Y end at %u,%u, not %d,%d", port_r(0x86e8), port_r(0x82e8), LX + dx, LY + dy);
        }
    for (int bus32 = 0; bus32 < 2; bus32++)
        for (int o = 0; o < 8; o++) {
            octant(o, 17, 6, &dx, &dy);
            line_setup();
            port_w(0xbee8, 0xa080);
            line_textured(dx, dy, bus32, 0x2011);
            check((port_r(0x86e8) == LX + dx) && (port_r(0x82e8) == LY + dy),
                  "textured line: CUR_X/CUR_Y end at %u,%u, not %d,%d", port_r(0x86e8), port_r(0x82e8), LX + dx,
                  LY + dy);
        }
    for (int d = 0; d < 8; d++) {
        line_setup();
        line_radial(d, 13, 0x2011);
        check((port_r(0x86e8) == LX + dir_x[d] * 13) && (port_r(0x82e8) == LY + dir_y[d] * 13),
              "radial line: CUR_X/CUR_Y end at %u,%u", port_r(0x86e8), port_r(0x82e8));
    }
}

/* ERR_TERM (92E8h) and, from the 928 on, DESTY_AXSTP (8AE8h) and DESTX_DIASTP (8EE8h) read back as 14-bit
   values: bits 15-14 are reserved (Vision864 p. 18-6, Trio64V+ p. 20-5/20-6) and read 0 on a real Trio64V+
   and Vision968, also when the value is negative, like after a line. */
static void
test_bres_readback(void)
{
    static const uint16_t vals[] = { 0x3ffa, 0x2000, 0x1fff, 0x0005 };
    static const uint16_t regs[] = { 0x92e8, 0x8ae8, 0x8ee8 };

    for (size_t r = 0; r < sizeof(regs) / sizeof(regs[0]); r++) {
        if ((regs[r] != 0x92e8) && (s3.chip < S3_86C928))
            continue;
        for (size_t i = 0; i < sizeof(vals) / sizeof(vals[0]); i++) {
            port_w(regs[r], vals[i]);
            check(port_r(regs[r]) == vals[i], "%04X: wrote %04X, read %04X", regs[r], vals[i], port_r(regs[r]));
        }
    }
    line_setup();
    line(17, 6, 0x2011); /* ends with the error term at -5 */
    check(port_r(0x92e8) == 0x3ffb, "ERR_TERM after a line: %04X, not 3FFB", port_r(0x92e8));
}

/* ROPBLT (CMD type 14, Vision868 and Vision968 5.4.3.18) as a real Vision968 draws it: each pixel is the
   ROP3 code in ROPMIX (D2E8h bits 7-0) applied to the source, the pattern and the destination. The pattern
   is the 8x8 block at PAT_X/PAT_Y, aligned to the screen (column x & 7, line y & 7), whatever the source;
   with a mono pattern (ROPMIX bit 8) a pattern pixel that has all the RD_MASK bits gives PAT_FG_COLOR
   (EEE8h), any other PAT_BG_COLOR (E6E8h). After a CPU source DESTY_AXSTP ends one line below the
   rectangle, as after a screen source. */
#define ROP_PAT_X 128
#define ROP_PAT_Y 8

static uint32_t
rop3(uint8_t rop, uint32_t p, uint32_t s, uint32_t d)
{
    uint32_t r = 0;

    for (int i = 0; i < 8; i++)
        if (rop & (1 << i))
            r |= ((i & 4) ? p : ~p) & ((i & 2) ? s : ~s) & ((i & 1) ? d : ~d);
    return r & depth_mask();
}

static void
test_ropblt(void)
{
    static const uint8_t rops[]  = { 0x96, 0xb8, 0xf0, 0x5a, 0xca, 0x6c };
    static const uint8_t mono[8] = { 0xf0, 0x88, 0x84, 0x82, 0x81, 0x41, 0x21, 0x1f };
    const int            sx = 8, sy = 12, dx = 45, dy = 30, w = 22, h = 13;
    uint32_t             fg = color();
    uint32_t             bg = 0x00123456 & depth_mask();
    uint32_t             want[16][25];

    /* Cases 0-5: screen source, colour pattern; 6-7: screen source, mono pattern; 8: CPU mono source with a
       mono pattern and ROP B8h, as ELSA's Windows 95 driver draws text (CMD DBB3h). */
    for (int c = 0; c < 9; c++) {
        int     monop = c >= 6;
        int     cpu   = c == 8;
        uint8_t rop   = (c < 6) ? rops[c] : ((c == 6) ? 0xf0 : 0xb8);
        char    what[48];
        int     bad = 0;

        blt_source(0, 0, ROP_PAT_X + 8, 60);
        if (monop)
            for (int y = 0; y < 8; y++)
                for (int x = 0; x < 8; x++)
                    pix_w(ROP_PAT_X + x, ROP_PAT_Y + y, ((mono[y] << x) & 0x80) ? depth_mask() : 0);
        for (int y = dy - 1; y <= dy + h; y++)
            for (int x = dx - 1; x <= dx + w; x++) {
                uint32_t d = pix(x, y);
                uint32_t p = pix(ROP_PAT_X + (x & 7), ROP_PAT_Y + (y & 7));
                uint32_t s = cpu ? (((y - dy) & 1) ? bg : fg) : pix(sx + x - dx, sy + y - dy);

                if (monop)
                    p = ((mono[y & 7] << (x & 7)) & 0x80) ? fg : bg;
                want[y - dy + 1][x - dx + 1] = ((x < dx) || (x >= dx + w) || (y < dy) || (y >= dy + h)) ? d : rop3(rop, p, s, d);
            }

        color_w(0xaee8, 0xffffffff); /* RD_MASK */
        port_w(0xeaea, ROP_PAT_X);
        port_w(0xeae8, ROP_PAT_Y);
        color_w(0xeee8, fg); /* PAT_FG_COLOR */
        color_w(0xe6e8, bg); /* PAT_BG_COLOR */
        port_w(0xd2e8, (monop ? 0x100 : 0) | rop);
        port_w(0x8ee8, dx);
        port_w(0x8ae8, dy);
        port_w(0x96e8, w - 1);
        port_w(0xbee8, h - 1);
        if (cpu) {
            port_w(0xbee8, 0xa080); /* the CPU data selects FRGD_MIX or BKGD_MIX */
            port_w(0xbae8, 0x0020);
            port_w(0xb6e8, 0x0000);
            color_w(0xa6e8, fg);
            color_w(0xa2e8, bg);
            port_w(0x9ae8, 0xdbb3);
            for (int y = 0; y < h; y++)
                for (int i = 0; i < (w + 15) / 16; i++)
                    port_w(0xe2e8, (y & 1) ? 0x0000 : 0xffff);
        } else {
            port_w(0xbee8, 0xa000);
            port_w(0xbae8, 0x0067); /* source: display memory */
            port_w(0x86e8, sx);
            port_w(0x82e8, sy);
            port_w(0x9ae8, 0xc8f1);
        }
        snprintf(what, sizeof(what), "%s source, %s pattern, ROP %02X", cpu ? "CPU mono" : "screen",
                 monop ? "mono" : "colour", rop);
        for (int y = dy - 1; y <= dy + h; y++)
            for (int x = dx - 1; x <= dx + w; x++)
                if ((pix(x, y) != want[y - dy + 1][x - dx + 1]) && !bad++)
                    check(0, "%s: pixel (%d, %d) is %X, not %X", what, x, y, pix(x, y), want[y - dy + 1][x - dx + 1]);
        check(port_r(0x8ae8) == dy + h, "%s: DESTY_AXSTP %X, not %X", what, port_r(0x8ae8), dy + h);
    }
}

/* Polyline/2-point line (CMD type 9: Vision868 and Vision968 5.4.3.11, Trio32/64 13.3.3.11): a line from
   CUR_X/CUR_Y to DESTX/DESTY. Measured on a real Vision968: the chip computes the parameters the books
   give software for a line (MAJ_AXIS_PCNT = MAX, DESTY_AXSTP = 2 * MIN, DESTX_DIASTP = 2 * (MIN - MAX),
   the error term 1 lower if X goes right: Vision968 ERR_TERM2, p. 2-9), leaves them in those registers,
   and draws MAX + 1 pixels from start to end, the last one unless CMD bit 2 is set. CUR_X/CUR_Y end on
   the end point, so a chain draws each joint twice. */
static void
polyline_model(int x1, int y1, int x2, int y2, int last_off, int hits[80][120], int16_t *err)
{
    int dx  = x2 - x1;
    int dy  = y2 - y1;
    int max = MAX(abs(dx), abs(dy));
    int min = MIN(abs(dx), abs(dy));
    int e   = 2 * min - max - (dx > 0);

    for (int k = 0; k <= max; k++) {
        if ((k < max) || !last_off)
            hits[y1][x1]++;
        if (k == max)
            break;
        if (abs(dy) > abs(dx)) {
            y1 += (dy < 0) ? -1 : 1;
            if (e >= 0)
                x1 += (dx < 0) ? -1 : 1;
        } else {
            x1 += (dx < 0) ? -1 : 1;
            if (e >= 0)
                y1 += (dy < 0) ? -1 : 1;
        }
        e += (e >= 0) ? 2 * (min - max) : 2 * min;
    }
    *err = (int16_t) e;
}

static void
polyline_check(const char *what, int hits[80][120], uint32_t old)
{
    int bad = 0;

    for (int y = 0; y < 80; y++)
        for (int x = 0; x < 120; x++) {
            uint32_t want = (hits[y][x] & 1) ? old ^ color() : old;

            if ((pix(x, y) != want) && !bad++)
                check(0, "%s: pixel (%d, %d) is %X, not %X", what, x, y, pix(x, y), want);
        }
}

static void
test_polyline(void)
{
    static const int ends[][2] = {
        { 17,  0   },
        { 17,  6   },
        { 17,  17  },
        { 6,   17  },
        { 0,   17  },
        { -6,  17  },
        { -17, 17  },
        { -17, 6   },
        { -17, 0   },
        { -17, -6  },
        { -17, -17 },
        { -6,  -17 },
        { 0,   -17 },
        { 6,   -17 },
        { 17,  -17 },
        { 17,  -6  },
        { 0,   0   },
        { 1,   0   },
        { -1,  0   },
        { 0,   -1  }
    };
    static const int chain[][2] = {
        { 90,  20 },
        { 100, 60 },
        { 60,  70 },
        { 30,  50 },
        { 30,  20 },
        { 65,  45 }
    };
    uint32_t old = 0x5a5a5a5a & depth_mask();
    int      hits[80][120];
    int16_t  err = 0;

    port_w(0xbee8, 0xa000);
    port_w(0xbae8, 0x0025); /* FRGD_MIX: FRGD_COLOR, XOR */
    color_w(0xa6e8, color());

    /* Single segments from (60, 40): pixels, and what the chip leaves in the registers. */
    for (size_t i = 0; i < sizeof(ends) / sizeof(ends[0]); i++) {
        int dx  = ends[i][0];
        int dy  = ends[i][1];
        int max = MAX(abs(dx), abs(dy));
        int min = MIN(abs(dx), abs(dy));

        memset(hits, 0, sizeof(hits));
        memset(vram, 0x5a, sizeof(vram));
        polyline_model(60, 40, 60 + dx, 40 + dy, 0, hits, &err);
        port_w(0x86e8, 60);
        port_w(0x82e8, 40);
        port_w(0x8ee8, 60 + dx);
        port_w(0x8ae8, 40 + dy);
        port_w(0x9ae8, 0x2811);
        polyline_check("segment", hits, old);
        check((port_r(0x86e8) == 60 + dx) && (port_r(0x82e8) == 40 + dy), "segment to %+d,%+d: CUR_X/CUR_Y %u,%u",
              dx, dy, port_r(0x86e8), port_r(0x82e8));
        check((port_r(0x96e8) == max) && (port_r(0x8ae8) == 2 * min) && (port_r(0x8ee8) == ((2 * (min - max)) & 0x3fff))
                  && (port_r(0x92e8) == (err & 0x3fff)),
              "segment to %+d,%+d: MAJ_AXIS_PCNT %04X, DESTY_AXSTP %04X, DESTX_DIASTP %04X, ERR_TERM %04X", dx, dy,
              port_r(0x96e8), port_r(0x8ae8), port_r(0x8ee8), port_r(0x92e8));
    }

    /* A chain: only the next end point and CMD for each further segment; with CMD bit 2 the end points
       are left out, so the joints are drawn once. */
    for (int last_off = 0; last_off < 2; last_off++) {
        int x = 30;
        int y = 20;

        memset(hits, 0, sizeof(hits));
        memset(vram, 0x5a, sizeof(vram));
        port_w(0x86e8, x);
        port_w(0x82e8, y);
        for (size_t i = 0; i < sizeof(chain) / sizeof(chain[0]); i++) {
            polyline_model(x, y, chain[i][0], chain[i][1], last_off, hits, &err);
            x = chain[i][0];
            y = chain[i][1];
            port_w(0x8ee8, x);
            port_w(0x8ae8, y);
            port_w(0x9ae8, 0x2811 | (last_off ? 0x0004 : 0));
        }
        polyline_check(last_off ? "chain, CMD bit 2 = 1" : "chain", hits, old);
    }
}

/* Polygon fill solid (CMD type 3: Vision868 and Vision968 5.4.3.12, Trio32/64 13.3.3.12) as a real
   Vision968 draws it: each edge is stepped like a polyline segment (see test_polyline), and each row is
   filled from the last pixel the left edge draws on it to the last pixel the right edge draws on it, if
   that is further right. The bottom row isn't filled. Commands as in the books' table: each CMD fills
   down to the first end point an edge reaches, then that edge (or both) gets its next end point. */
typedef struct {
    int n;
    int pt[5][2];
} poly_edge_t;

static void
polygon_edge_ends(const poly_edge_t *e, int last[80])
{
    int16_t err;
    int     hits[80][120];

    for (int y = 0; y < 80; y++)
        last[y] = -1;
    for (int i = 0; i + 1 < e->n; i++) {
        int x1 = e->pt[i][0], y1 = e->pt[i][1], x2 = e->pt[i + 1][0], y2 = e->pt[i + 1][1];

        memset(hits, 0, sizeof(hits));
        polyline_model(x1, y1, x2, y2, 0, hits, &err);
        /* The last pixel on a row in drawing order: X steps one way along the whole segment. */
        for (int y = 0; y < 80; y++)
            for (int x = (x2 >= x1) ? 0 : 119; (x2 >= x1) ? (x < 120) : (x >= 0); x += (x2 >= x1) ? 1 : -1)
                if (hits[y][x])
                    last[y] = x;
    }
}

static void
polygon_draw(const poly_edge_t *l, const poly_edge_t *r, uint16_t cmd)
{
    int i = 1;
    int j = 1;

    port_w(0x86e8, l->pt[0][0]);
    port_w(0x82e8, l->pt[0][1]);
    port_w(0x8ee8, l->pt[1][0]);
    port_w(0x8ae8, l->pt[1][1]);
    port_w(0x86ea, r->pt[0][0]);
    port_w(0x82ea, r->pt[0][1]);
    port_w(0x8eea, r->pt[1][0]);
    port_w(0x8aea, r->pt[1][1]);
    port_w(0x9ae8, cmd);
    while ((i < l->n - 1) || (j < r->n - 1)) {
        int yl = l->pt[i][1];
        int yr = r->pt[j][1];

        if ((yl <= yr) && (i < l->n - 1)) {
            i++;
            port_w(0x8ee8, l->pt[i][0]);
            port_w(0x8ae8, l->pt[i][1]);
        }
        if ((yr <= yl) && (j < r->n - 1)) {
            j++;
            port_w(0x8eea, r->pt[j][0]);
            port_w(0x8aea, r->pt[j][1]);
        }
        port_w(0x9ae8, cmd);
    }
}

/* The pixels a polygon fill draws, per test_polygon's model. */
static void
polygon_hits(const poly_edge_t *l, const poly_edge_t *r, int hits[80][120])
{
    int left[80];
    int right[80];

    polygon_edge_ends(l, left);
    polygon_edge_ends(r, right);
    memset(hits, 0, sizeof(int) * 80 * 120);
    for (int y = 0; y < l->pt[l->n - 1][1]; y++)
        if ((left[y] >= 0) && (right[y] >= 0))
            for (int x = left[y]; x <= right[y] && left[y] < right[y]; x++)
                hits[y][x]++;
}

static void
test_polygon(void)
{
    static const poly_edge_t shapes[][2] = {
        { { 4, { { 50, 14 }, { 30, 40 }, { 38, 54 }, { 26, 66 } } }, { 4, { { 50, 14 }, { 80, 24 }, { 90, 46 }, { 60, 66 } } } },
        { { 2, { { 60, 14 }, { 28, 66 } } },                         { 2, { { 60, 14 }, { 92, 66 } } }                         },
        { { 2, { { 30, 16 }, { 60, 66 } } },                         { 2, { { 90, 16 }, { 60, 66 } } }                         },
        { { 2, { { 45, 18 }, { 25, 62 } } },                         { 2, { { 75, 18 }, { 95, 62 } } }                         },
        { { 2, { { 58, 12 }, { 54, 68 } } },                         { 2, { { 62, 12 }, { 67, 68 } } }                         },
        { { 3, { { 60, 12 }, { 30, 40 }, { 60, 68 } } },             { 3, { { 60, 12 }, { 90, 40 }, { 60, 68 } } }             },
        { { 2, { { 90, 14 }, { 25, 66 } } },                         { 2, { { 96, 14 }, { 50, 66 } } }                         },
        { { 2, { { 60, 20 }, { 60, 60 } } },                         { 2, { { 60, 20 }, { 60, 60 } } }                         },
    };
    uint32_t old = 0x5a5a5a5a & depth_mask();
    int      hits[80][120];

    port_w(0xbee8, 0xa000);
    color_w(0xa6e8, color());
    for (size_t s = 0; s < sizeof(shapes) / sizeof(shapes[0]); s++)
        for (int xor = 0; xor < 2; xor++) {
            char what[32];

            polygon_hits(&shapes[s][0], &shapes[s][1], hits);
            memset(vram, 0x5a, sizeof(vram));
            port_w(0xbae8, xor ? 0x0025 : 0x0027);
            polygon_draw(&shapes[s][0], &shapes[s][1], 0x6011);
            snprintf(what, sizeof(what), "shape %d, %s", (int) s, xor ? "XOR" : "NEW");
            if (xor)
                polyline_check(what, hits, old);
            else {
                int bad = 0;

                for (int y = 0; y < 80; y++)
                    for (int x = 0; x < 120; x++) {
                        uint32_t want = hits[y][x] ? (color() & depth_mask()) : old;

                        if ((pix(x, y) != want) && !bad++)
                            check(0, "%s: pixel (%d, %d) is %X, not %X", what, x, y, pix(x, y), want);
                    }
            }
        }
}

/* Polygon fill pattern (CMD type 11: Vision868 and Vision968 5.4.3.13, Trio32/64 13.3.3.13) as a real
   Vision968 draws it: the pixels of test_polygon, each taken from the 8x8 pattern whose top left corner
   PAT_X/PAT_Y (EAEAh/EAE8h) give, column (x & 7) and line (y & 7): "each copy is aligned to an 8-pixel
   boundary". A colour pattern goes through FRGD_MIX = display memory (PIX_CNTL A000h); with a mono
   pattern (PIX_CNTL A0C0h) a pattern pixel selects FRGD_MIX (all ones) or BKGD_MIX (zero). */
#define POLY_PAT_X 128
#define POLY_PAT_Y 8

static void
test_polygon_pattern(void)
{
    static const poly_edge_t shape[2] = {
        { 4, { { 50, 14 }, { 30, 40 }, { 38, 54 }, { 26, 66 } } },
        { 4, { { 50, 14 }, { 80, 24 }, { 90, 46 }, { 60, 66 } } }
    };
    static const uint8_t mono[8] = { 0xf0, 0x88, 0x84, 0x82, 0x81, 0x41, 0x21, 0x1f };
    uint32_t             old     = 0x5a5a5a5a & depth_mask();
    uint32_t             bg      = 0x00123456 & depth_mask();
    int                  hits[80][120];

    polygon_hits(&shape[0], &shape[1], hits);
    for (int m = 0; m < 2; m++) {
        int bad = 0;

        memset(vram, 0x5a, sizeof(vram));
        if (m) {
            for (int y = 0; y < 8; y++)
                for (int x = 0; x < 8; x++)
                    pix_w(POLY_PAT_X + x, POLY_PAT_Y + y, ((mono[y] << x) & 0x80) ? depth_mask() : 0);
            color_w(0xaee8, 0xffffffff); /* RD_MASK */
            port_w(0xbee8, 0xa0c0);
            port_w(0xbae8, 0x0027);
            port_w(0xb6e8, 0x0007);
            color_w(0xa6e8, color());
            color_w(0xa2e8, bg);
        } else {
            blt_source(POLY_PAT_X, POLY_PAT_Y, 8, 8);
            port_w(0xbee8, 0xa000);
            port_w(0xbae8, 0x0067);
        }
        port_w(0xeaea, POLY_PAT_X);
        port_w(0xeae8, POLY_PAT_Y);
        polygon_draw(&shape[0], &shape[1], m ? 0x6813 : 0x6811);
        for (int y = 0; y < 80; y++)
            for (int x = 0; x < 120; x++) {
                uint32_t want = old;

                if (hits[y][x] && m)
                    want = ((mono[y & 7] << (x & 7)) & 0x80) ? color() : bg;
                else if (hits[y][x])
                    want = blt_pixel(POLY_PAT_X + (x & 7), POLY_PAT_Y + (y & 7));
                if ((pix(x, y) != want) && !bad++)
                    check(0, "%s pattern: pixel (%d, %d) is %X, not %X", m ? "mono" : "colour", x, y, pix(x, y), want);
            }
    }
}

/* 4-point trapezoid fill (CMD type 4: Vision868 and Vision968 5.4.3.14, Trio32/64 13.3.3.14) as a real
   Vision968 draws it: one step of a polygon fill (see test_polygon) with edge 1 from CUR_X/CUR_Y to
   DESTX/DESTY and edge 2 from CUR_X2 to DESTX2 on the same two lines (CUR_Y2 and DESTY2 aren't used),
   but the edges can come in either order: each line from CUR_Y down to the one above DESTY is filled
   between the last pixels the two edges draw on it, when they differ. Type 12 tiles the pattern at
   PAT_X/PAT_Y into the same pixels. */
static void
test_trapezoid(void)
{
    static const int shapes[][4][2] = {
        { { 45, 16 }, { 28, 60 }, { 70, 16 }, { 92, 60 } }, /* the books' kind */
        { { 60, 14 }, { 28, 64 }, { 60, 14 }, { 92, 64 } }, /* point on top */
        { { 30, 16 }, { 90, 64 }, { 90, 16 }, { 30, 64 } }, /* edges crossing */
        { { 70, 16 }, { 92, 60 }, { 45, 16 }, { 28, 60 } }, /* edge 1 on the right */
        { { 56, 12 }, { 52, 68 }, { 60, 12 }, { 67, 68 } }, /* steep */
        { { 24, 34 }, { 50, 40 }, { 90, 34 }, { 96, 40 } }  /* shallow */
    };
    uint32_t old = 0x5a5a5a5a & depth_mask();
    int      hits[80][120];

    for (size_t s = 0; s < sizeof(shapes) / sizeof(shapes[0]); s++)
        for (int m = 0; m < 3; m++) {
            const int (*p)[2] = shapes[s];
            poly_edge_t e1    = {
                2, { { p[0][0], p[0][1] }, { p[1][0], p[1][1] } }
            };
            poly_edge_t e2 = {
                2, { { p[2][0], p[0][1] }, { p[3][0], p[1][1] } }
            };
            int left[80];
            int right[80];
            int bad = 0;

            polygon_edge_ends(&e1, left);
            polygon_edge_ends(&e2, right);
            memset(hits, 0, sizeof(hits));
            for (int y = p[0][1]; y < p[1][1]; y++) {
                int lo = MIN(left[y], right[y]);
                int hi = MAX(left[y], right[y]);

                for (int x = lo; (x <= hi) && (lo < hi); x++)
                    hits[y][x]++;
            }
            if (m == 2)
                blt_source(POLY_PAT_X, POLY_PAT_Y, 8, 8);
            else
                memset(vram, 0x5a, sizeof(vram));
            port_w(0xbee8, 0xa000);
            port_w(0xbae8, (m == 2) ? 0x0067 : (m ? 0x0025 : 0x0027));
            color_w(0xa6e8, color());
            port_w(0xeaea, POLY_PAT_X);
            port_w(0xeae8, POLY_PAT_Y);
            port_w(0x86e8, p[0][0]);
            port_w(0x82e8, p[0][1]);
            port_w(0x8ee8, p[1][0]);
            port_w(0x8ae8, p[1][1]);
            port_w(0x86ea, p[2][0]);
            port_w(0x82ea, 0); /* not used */
            port_w(0x8eea, p[3][0]);
            port_w(0x8aea, 0);
            port_w(0x9ae8, (m == 2) ? 0x8811 : 0x8011);
            for (int y = 0; y < 80; y++)
                for (int x = 0; x < 120; x++) {
                    uint32_t want = old;

                    if (hits[y][x] && (m == 2))
                        want = blt_pixel(POLY_PAT_X + (x & 7), POLY_PAT_Y + (y & 7));
                    else if (hits[y][x])
                        want = m ? (old ^ (color() & depth_mask())) : (color() & depth_mask());
                    if ((pix(x, y) != want) && !bad++)
                        check(0, "shape %d, %s: pixel (%d, %d) is %X, not %X", (int) s,
                              (m == 2) ? "pattern" : (m ? "XOR" : "NEW"), x, y, pix(x, y), want);
                }
        }
}

/* An edge of a Bresenham parameter trapezoid with the books' parameters for the line from (x1, y1) to
   (x2, y2): the X of its last pixel on each line, and the lines it reaches (last[] = -1 elsewhere). */
static void
trapezoid_bres_model(int x1, int y1, int x2, int y2, int last[80], int *last_y)
{
    int dx  = x2 - x1;
    int dy  = y2 - y1;
    int max = MAX(abs(dx), abs(dy));
    int min = MIN(abs(dx), abs(dy));
    int e   = 2 * min - max - (dx < 0);

    for (int y = 0; y < 80; y++)
        last[y] = -1;
    last[y1] = x1;
    for (int k = 0; k < max - 1; k++) { /* MAJ_AXIS_PCNT = MAX - 1 steps */
        if (abs(dy) > abs(dx)) {
            y1++;
            if (e >= 0)
                x1 += (dx < 0) ? -1 : 1;
        } else {
            x1 += (dx < 0) ? -1 : 1;
            if (e >= 0)
                y1++;
        }
        e += (e >= 0) ? 2 * (min - max) : 2 * min;
        last[y1] = x1;
    }
    *last_y = y1;
}

static void
trapezoid_bres_edge_w(uint16_t port_x, uint16_t port_y, uint16_t port_dia, uint16_t port_ax, uint16_t port_err,
                      uint16_t port_maj, int x1, int y1, int x2, int y2)
{
    int dx  = x2 - x1;
    int dy  = y2 - y1;
    int max = MAX(abs(dx), abs(dy));
    int min = MIN(abs(dx), abs(dy));

    port_w(port_x, x1);
    port_w(port_y, y1);
    port_w(port_maj, max - 1);
    port_w(port_dia, (2 * (min - max)) & 0x3fff);
    port_w(port_ax, 2 * min);
    port_w(port_err, (2 * min - max - (dx < 0)) & 0x3fff);
}

/* Bresenham parameter trapezoid fill (CMD type 5: Vision868 and Vision968 5.4.3.16, Trio32/64 13.3.3.16) as a
   real Vision968 draws it with the books' parameters: each edge takes MAJ_AXIS_PCNT steps with the error
   term and step constants it is given, edge 1 in the direction of CMD bits 7-5, edge 2 in that of CMD2;
   each line edge 1 reaches but its last one is filled between the last pixels of the two edges, when they
   differ, the edges in either order; an edge that has used up its steps stays where it is. Type 13 tiles
   the pattern at PAT_X/PAT_Y into the same pixels. (Edge 2 has as many steps as edge 1 or fewer here: when
   it still had steps left at the end, the real chip drew edge 2 of the next ones differently.) */
static void
test_trapezoid_bres(void)
{
    static const int shapes[][4][2] = {
        { { 45, 16 }, { 28, 60 }, { 70, 16 },  { 92, 60 } }, /* the books' kind */
        { { 60, 14 }, { 28, 64 }, { 60, 14 },  { 92, 64 } }, /* point on top */
        { { 70, 16 }, { 92, 60 }, { 45, 16 },  { 28, 60 } }, /* edge 1 on the right */
        { { 30, 30 }, { 2, 40 },  { 50, 30 },  { 76, 40 } }, /* X major */
        { { 80, 16 }, { 30, 60 }, { 110, 16 }, { 60, 60 } }, /* both going -X, X major */
        { { 45, 16 }, { 28, 60 }, { 70, 16 },  { 80, 40 } }  /* edge 2 shorter */
    };
    uint32_t old = 0x5a5a5a5a & depth_mask();
    int      hits[80][120];

    for (size_t s = 0; s < sizeof(shapes) / sizeof(shapes[0]); s++)
        for (int m = 0; m < 3; m++) {
            const int (*p)[2] = shapes[s];
            int left[80];
            int right[80];
            int y_end1;
            int y_end2;
            int bad = 0;
            int d1  = 0x80 | ((abs(p[1][1] - p[0][1]) > abs(p[1][0] - p[0][0])) ? 0x40 : 0) | ((p[1][0] >= p[0][0]) ? 0x20 : 0);
            int d2  = 0x80 | ((abs(p[3][1] - p[2][1]) > abs(p[3][0] - p[2][0])) ? 0x40 : 0) | ((p[3][0] >= p[2][0]) ? 0x20 : 0);
            int x2  = -1;

            trapezoid_bres_model(p[0][0], p[0][1], p[1][0], p[1][1], left, &y_end1);
            trapezoid_bres_model(p[2][0], p[2][1], p[3][0], p[3][1], right, &y_end2);
            memset(hits, 0, sizeof(hits));
            for (int y = p[0][1]; y < y_end1; y++) {
                int lo;
                int hi;

                if (right[y] >= 0)
                    x2 = right[y];
                lo = MIN(left[y], x2);
                hi = MAX(left[y], x2);
                for (int x = lo; (x <= hi) && (lo < hi); x++)
                    hits[y][x]++;
            }
            if (m == 2)
                blt_source(POLY_PAT_X, POLY_PAT_Y, 8, 8);
            else
                memset(vram, 0x5a, sizeof(vram));
            port_w(0xbee8, 0xa000);
            port_w(0xbae8, (m == 2) ? 0x0067 : (m ? 0x0025 : 0x0027));
            color_w(0xa6e8, color());
            port_w(0xeaea, POLY_PAT_X);
            port_w(0xeae8, POLY_PAT_Y);
            trapezoid_bres_edge_w(0x86e8, 0x82e8, 0x8ee8, 0x8ae8, 0x92e8, 0x96e8, p[0][0], p[0][1], p[1][0], p[1][1]);
            trapezoid_bres_edge_w(0x86ea, 0x82ea, 0x8eea, 0x8aea, 0x92ea, 0x96ea, p[2][0], p[2][1], p[3][0], p[3][1]);
            port_w(0x9aea, d2);
            port_w(0x9ae8, ((m == 2) ? 0xa811 : 0xa011) | d1);
            for (int y = 0; y < 80; y++)
                for (int x = 0; x < 120; x++) {
                    uint32_t want = old;

                    if (hits[y][x] && (m == 2))
                        want = blt_pixel(POLY_PAT_X + (x & 7), POLY_PAT_Y + (y & 7));
                    else if (hits[y][x])
                        want = m ? (old ^ (color() & depth_mask())) : (color() & depth_mask());
                    if ((pix(x, y) != want) && !bad++)
                        check(0, "shape %d, %s: pixel (%d, %d) is %X, not %X", (int) s,
                              (m == 2) ? "pattern" : (m ? "XOR" : "NEW"), x, y, pix(x, y), want);
                }
        }
}

/* Packed ALT_ERR: a store to 8112h, or the high half of a doubleword store to 8110h, writes ERR_TERM2 (92EAh;
   Vision868 and Vision968 table 5-1, p. 5-2; Trio32/64 table 13-1, p. 13-5). Only Bresenham parameter trapezoids
   read it, so the test draws one with ERR_TERM2 through the port, then with a wrong value through the port
   corrected through packed MMIO. On a real Vision968 a trapezoid came out the same all three ways, and a wrong
   value through 8112h after the right one through the port drew the wrong edge. */
static void
test_packed_err_term2(void)
{
    static const int p[4][2] = {
        { 45, 16 },
        { 28, 60 },
        { 70, 16 },
        { 92, 60 }
    };
    static uint32_t ref[80][120];
    int             d1   = 0xc0 | ((p[1][0] >= p[0][0]) ? 0x20 : 0);
    int             d2   = 0xc0 | ((p[3][0] >= p[2][0]) ? 0x20 : 0);
    int             dx1  = p[1][0] - p[0][0];
    int             dx2  = p[3][0] - p[2][0];
    int             e1   = (2 * MIN(abs(dx1), p[1][1] - p[0][1]) - MAX(abs(dx1), p[1][1] - p[0][1]) - (dx1 < 0)) & 0x3fff;
    int             e2   = (2 * MIN(abs(dx2), p[3][1] - p[2][1]) - MAX(abs(dx2), p[3][1] - p[2][1]) - (dx2 < 0)) & 0x3fff;
    int             diff = 0;

    for (int pass = 0; pass < 4; pass++) {
        int bad = 0;

        memset(vram, 0x5a, sizeof(vram));
        port_w(0xbee8, 0xa000);
        port_w(0xbae8, 0x0027);
        color_w(0xa6e8, color());
        trapezoid_bres_edge_w(0x86e8, 0x82e8, 0x8ee8, 0x8ae8, 0x92e8, 0x96e8, p[0][0], p[0][1], p[1][0], p[1][1]);
        trapezoid_bres_edge_w(0x86ea, 0x82ea, 0x8eea, 0x8aea, 0x92ea, 0x96ea, p[2][0], p[2][1], p[3][0], p[3][1]);
        if (pass)
            port_w(0x92ea, (e2 - 40) & 0x3fff);
        if (pass == 1)
            mmio_w(0xa8112, e2);
        else if (pass == 2)
            mmio_l(0xa8110, (e2 << 16) | e1);
        port_w(0x9aea, d2);
        port_w(0x9ae8, 0xa011 | d1);
        for (int y = 0; y < 80; y++)
            for (int x = 0; x < 120; x++) {
                if (!pass)
                    ref[y][x] = pix(x, y);
                else if (pass == 3)
                    diff += (pix(x, y) != ref[y][x]);
                else if ((pix(x, y) != ref[y][x]) && !bad++)
                    check(0, "%s: pixel (%d, %d) is %X, not %X", (pass == 1) ? "8112h" : "8110h", x, y, pix(x, y),
                          ref[y][x]);
            }
    }
    check(diff, "a wrong ERR_TERM2 draws the same trapezoid");
}

static int
setup_decode_family(void)
{
    return (cur_chip->chip >= S3_VISION964) && (cur_chip->chip < S3_TRIO64V);
}

static int
vse_decode_family(void)
{
    return cur_chip->chip >= S3_TRIO64V;
}

static void
check_mappings_off(void)
{
    check(!s3.svga.mapping.enable && !s3.linear_mapping.enable && !s3.mmio_mapping.enable && !s3.new_mmio_mapping.enable,
          "a memory mapping is still enabled while decoding is off");
}

static void
check_setup_decode_off(void)
{
    check(io[0x3d4].outb == NULL && io[0x42e8].outb == NULL,
          "video I/O is still decoded while AD DEC is clear");
    if (s3.svga.crtc[0x65] & 0x04) {
        check(io[0x3c3].outb != NULL, "the relocated 3C3h setup port is not decoded");
        check(io[0x46e8].outb == NULL, "46E8h is decoded although CR65 relocates setup to 3C3h");
    } else {
        check(io[0x46e8].outb != NULL, "the 46E8h setup port is not decoded");
        check(io[0x3c3].outb == NULL, "3C3h is decoded although CR65 selects 46E8h");
    }
    check_mappings_off();
}

static void
check_vse_decode_off(void)
{
    check(io[0x3d4].outb == NULL && io[0x3c5].outb == NULL,
          "standard VGA I/O is still decoded while VGA ENB is clear");
    check(io[0x3c3].outb != NULL, "3C3h is not decoded so VGA ENB can be set again");
    check(io[0x46e8].outb != NULL && io[0x42e8].outb != NULL,
          "VGA ENB incorrectly removed the independent accelerator ports");
    check(s3_in(0x3c3, &s3) == 0, "3C3h does not read back VGA ENB = 0");
}

static void
check_decode_on(void)
{
    check(io[0x3d4].outb != NULL && io[0x42e8].outb != NULL,
          "the card did not return to enabled I/O decoding");
    if (setup_decode_family()) {
        if (s3.svga.crtc[0x65] & 0x04) {
            check(io[0x3c3].outb != NULL && io[0x46e8].outb == NULL,
                  "CR65 did not leave setup relocated to 3C3h");
        } else {
            check(io[0x46e8].outb != NULL && io[0x3c3].outb == NULL,
                  "CR65 did not leave setup at 46E8h");
        }
    } else if (vse_decode_family()) {
        check(io[0x3c3].outb != NULL && io[0x46e8].outb != NULL,
              "V+/V2 lost either its VGA enable or accelerator register port");
        check(s3_in(0x3c3, &s3) == 1, "3C3h does not read back VGA ENB = 1");
    }
}

static void
write_decode_enable(int enabled)
{
    if (vse_decode_family())
        s3_out(0x3c3, enabled ? 0x01 : 0x00, &s3);
    else if (s3.svga.crtc[0x65] & 0x04)
        s3_out(0x3c3, enabled ? 0x08 : 0x00, &s3);
    else
        s3_accel_out(0x46e8, enabled ? 0x08 : 0x00, &s3);
}

/* Vision/Trio32/Trio64 with CR65 bit 2 clear: 46E8h bit 3 is AD DEC. The
   unselected 3C3h address is not another enable register. */
static void
test_decode_46e8(void)
{
    if (!setup_decode_family())
        return;

    check_decode_on();
    uint16_t saved = s3.accel.setup_md;
    s3_out(0x3c3, 0x00, &s3);
    check(s3.accel.setup_md == saved, "an unselected 3C3h write changed SETUP_MD");
    check_decode_on();

    s3_accel_out(0x46e8, 0x00, &s3);
    check_setup_decode_off();
    s3_accel_out(0x46e8, 0x10, &s3); /* Setup mode, but AD DEC is still clear. */
    check_setup_decode_off();
    check((s3.accel.setup_md & 0xff) == 0x10, "the repeated off write did not store SETUP_MD");

    /* SR9 writes used to call s3_io_set() directly and undo the disable. */
    s3_out(0x3c4, 0x09, &s3);
    s3_out(0x3c5, 0x00, &s3);
    check_setup_decode_off();

    s3_accel_out(0x46e8, 0x08, &s3);
    check_decode_on();
    check(s3.mmio_mapping.enable, "MMIO was not restored after repeated off writes");
}

/* CR65 bit 2 relocates the same SETUP_MD register to 3C3h. Bit 3 remains AD
   DEC: 01h turns decoding off and 08h turns it on (Trio32/64 14.6). */
static void
test_decode_3c3_relocated(void)
{
    if (!setup_decode_family())
        return;

    crtc_w(0x65, 0x04);
    check_decode_on();
    uint16_t saved = s3.accel.setup_md;
    s3_accel_out(0x46e8, 0x00, &s3);
    check(s3.accel.setup_md == saved, "an unselected 46E8h write changed the relocated register");
    check_decode_on();

    s3_out(0x3c3, 0x01, &s3);
    check_setup_decode_off();
    check((s3.accel.setup_md & 0xff) == 0x01, "3C3h bit 0 was incorrectly treated as the enable");
    s3_out(0x3c3, 0x10, &s3);
    check_setup_decode_off();
    s3_out(0x3c3, 0x08, &s3);
    check_decode_on();
    check(s3.mmio_mapping.enable, "MMIO was not restored by 3C3h AD DEC");

    crtc_w(0x65, 0x00);
    check_decode_on();
    check((s3.accel.setup_md & 0xff) == 0x08, "relocating setup did not preserve AD DEC");
    saved = s3.accel.setup_md;
    s3_out(0x3c3, 0x00, &s3);
    check(s3.accel.setup_md == saved, "3C3h changed SETUP_MD while 46E8h was selected");
    check_decode_on();
}

/* Trio64V+/V2: 3C3h bit 0 is VGA ENB, CR65 bits 2-0 are reserved, and 46E8h
   bit 3 is not an enable. The V2 booklet inherits this from the V+ book. */
static void
test_decode_vse_3c3(void)
{
    if (!vse_decode_family())
        return;

    check_decode_on();
    crtc_w(0x65, 0x07);
    check_decode_on();
    s3_accel_out(0x46e8, 0x00, &s3);
    check_decode_on();

    s3_out(0x3c3, 0x00, &s3);
    check_vse_decode_off();
    check(s3.mmio_mapping.enable, "VGA ENB incorrectly disabled the independent MMIO window");
    s3_accel_out(0x46e8, 0x08, &s3);
    check_vse_decode_off();
    s3_out(0x3c3, 0x00, &s3);
    check_vse_decode_off();

    s3_out(0x3c4, 0x09, &s3);
    s3_out(0x3c5, 0x00, &s3);
    check_vse_decode_off();
    s3_out(0x3c3, 0x01, &s3);
    check_decode_on();
    check(s3.mmio_mapping.enable, "MMIO did not survive the VGA disable/enable pair");
    crtc_w(0x65, 0x00);
    check_decode_on();
}

/* The V+ book calls bit 0 a VGA display enable but does not define it as an
   accelerator/MMIO/linear enable. Only standard VGA I/O and the banked VGA
   aperture are gated; the other windows keep their existing controls. */
static void
test_decode_vse_scope(void)
{
    if (!vse_decode_family())
        return;

    s3.pci = 1;
    s3_pci_write(0, PCI_REG_COMMAND, 1, PCI_COMMAND_IO | PCI_COMMAND_MEM, &s3);
    crtc_w(0x58, 0x11); /* Linear framebuffer, 1 MB. */
    crtc_w(0x59, 0x10); /* Linear base 10000000h. */
    crtc_w(0x53, 0x18); /* Standard and linear-base MMIO windows. */
    check(s3.linear_mapping.enable && s3.mmio_mapping.enable && s3.new_mmio_mapping.enable,
          "the test could not enable its linear and MMIO windows");

    s3_out(0x3c3, 0x00, &s3);
    check_vse_decode_off();
    check(s3.linear_mapping.enable && s3.mmio_mapping.enable && s3.new_mmio_mapping.enable,
          "VGA ENB disabled an accelerator memory window");
    s3_out(0x3c3, 0x01, &s3);

    crtc_w(0x58, 0x00);
    crtc_w(0x53, 0x00);
    check(s3.svga.mapping.enable && !s3.linear_mapping.enable && !s3.mmio_mapping.enable && !s3.new_mmio_mapping.enable,
          "the test could not select only the banked VGA aperture");
    s3_out(0x3c3, 0x00, &s3);
    check_vse_decode_off();
    check(!s3.svga.mapping.enable, "VGA ENB left the banked VGA aperture enabled");
    s3_out(0x3c3, 0x01, &s3);
    check_decode_on();
    check(s3.svga.mapping.enable, "the banked VGA aperture was not restored");
}

/* PCI COMMAND is a second enable, not a way to override AD DEC. */
static void
test_decode_pci_command(void)
{
    if (!setup_decode_family())
        return;

    s3.pci = 1;
    s3_pci_write(0, PCI_REG_COMMAND, 1, PCI_COMMAND_IO | PCI_COMMAND_MEM, &s3);
    s3_accel_out(0x46e8, 0x00, &s3);
    check_setup_decode_off();

    s3_pci_write(0, PCI_REG_COMMAND, 1, PCI_COMMAND_IO | PCI_COMMAND_MEM, &s3);
    check_setup_decode_off();
    s3_pci_write(0, 0x13, 1, 0x10, &s3);
    check_mappings_off();

    s3_accel_out(0x46e8, 0x08, &s3);
    check_decode_on();
    check(s3.mmio_mapping.enable, "the card did not re-enable with PCI memory on");

    s3_pci_write(0, PCI_REG_COMMAND, 1, PCI_COMMAND_MEM, &s3);
    check(io[0x3d4].outb == NULL && io[0x46e8].outb == NULL && io[0x3c3].outb == NULL && io[0x42e8].outb == NULL,
          "PCI COMMAND.I/O clear left an I/O port decoded");
    check(s3.mmio_mapping.enable, "PCI COMMAND.I/O clear disabled memory decoding");
    s3_pci_write(0, PCI_REG_COMMAND, 1, PCI_COMMAND_IO | PCI_COMMAND_MEM, &s3);
    check_decode_on();

    s3_accel_out(0x46e8, 0x00, &s3);
    s3_pci_write(0, PCI_REG_COMMAND, 1, PCI_COMMAND_IO, &s3);
    check_setup_decode_off();
    s3_accel_out(0x46e8, 0x08, &s3);
    check_decode_on();
    check_mappings_off();
    s3_pci_write(0, PCI_REG_COMMAND, 1, PCI_COMMAND_IO | PCI_COMMAND_MEM, &s3);
    check(s3.mmio_mapping.enable, "PCI COMMAND.MEM set did not restore MMIO");
}

/* V+/V2 PCI I/O removes every port, including 3C3h. PCI memory and VGA ENB
   remain independent, and a config write cannot revive standard VGA I/O. */
static void
test_decode_vse_pci_command(void)
{
    if (!vse_decode_family())
        return;

    s3.pci = 1;
    s3_pci_write(0, PCI_REG_COMMAND, 1, PCI_COMMAND_IO | PCI_COMMAND_MEM, &s3);
    s3_out(0x3c3, 0x00, &s3);
    check_vse_decode_off();
    check(s3.mmio_mapping.enable, "the test could not enable MMIO");

    s3_pci_write(0, PCI_REG_COMMAND, 1, PCI_COMMAND_IO | PCI_COMMAND_MEM, &s3);
    check_vse_decode_off();
    s3_pci_write(0, PCI_REG_COMMAND, 1, PCI_COMMAND_MEM, &s3);
    check(io[0x3d4].outb == NULL && io[0x3c3].outb == NULL && io[0x46e8].outb == NULL && io[0x42e8].outb == NULL,
          "PCI COMMAND.I/O clear left a V+/V2 port decoded");
    check(s3.mmio_mapping.enable, "PCI COMMAND.I/O clear disabled V+/V2 memory decoding");

    s3_pci_write(0, PCI_REG_COMMAND, 1, PCI_COMMAND_IO, &s3);
    check_vse_decode_off();
    check_mappings_off();
    s3_pci_write(0, PCI_REG_COMMAND, 1, PCI_COMMAND_IO | PCI_COMMAND_MEM, &s3);
    check_vse_decode_off();
    check(s3.mmio_mapping.enable, "PCI COMMAND.MEM did not restore the independent MMIO window");
    s3_out(0x3c3, 0x01, &s3);
    check_decode_on();
}

/* Re-enable recomputes all setup-family windows from persistent registers and
   PCI COMMAND; it does not restore a snapshot taken by an earlier off write. */
static void
test_decode_restore(void)
{
    if (!setup_decode_family())
        return;

    s3.pci = 1;
    s3_pci_write(0, PCI_REG_COMMAND, 1, PCI_COMMAND_IO | PCI_COMMAND_MEM, &s3);
    crtc_w(0x58, 0x11);
    crtc_w(0x59, 0x10);
    crtc_w(0x53, 0x18);
    check(s3.linear_mapping.enable && s3.mmio_mapping.enable && s3.new_mmio_mapping.enable,
          "the test could not enable its linear and MMIO windows");

    s3_accel_out(0x46e8, 0x00, &s3);
    check_setup_decode_off();
    s3_accel_out(0x46e8, 0x10, &s3);
    check_setup_decode_off();
    s3_accel_out(0x46e8, 0x08, &s3);
    check_decode_on();
    check(s3.linear_mapping.enable, "the linear window was not restored");
    check(s3.mmio_mapping.enable, "the standard MMIO window was not restored");
    check(s3.new_mmio_mapping.enable, "the linear-base MMIO window was not restored");
}

/* A reset copies the initialization state back over a currently disabled
   card. Non-PCI handlers must be recomputed too, while the saved mapping and
   timer list links remain intact. */
static void
test_decode_reset(void)
{
    if (cur_chip->chip < S3_VISION964)
        return;

    s3_t reset_state;
    s3.pci = 0;
    write_decode_enable(1);
    check_decode_on();
    s3.reset_state = &reset_state;
    reset_state    = s3;

    write_decode_enable(0);
    if (vse_decode_family())
        check_vse_decode_off();
    else
        check_setup_decode_off();

    s3_reset(&s3);
    check_decode_on();
    check(s3.mmio_mapping.enable, "reset did not recompute the restored MMIO mapping");
    if (vse_decode_family())
        check(s3.vse_3c3 == 1, "reset did not restore V+/V2 VGA ENB");
    else
        check(s3.accel.setup_md & 0x0008, "reset did not restore AD DEC");
}

// clang-format off
/* SPEA's 64 to 101 pixel stretch, 16 bpp, filter 0-2-4-2-0 */
static const uint16_t ve_stretch16[] = {
    0xEFFF, 0xCE9A, 0x93D1, 0x8AEC, 0xC2C9, 0xE963, 0xC223, 0x756A, 0x5F0F, 0x6EF4, 0x5E5B, 0x4E5B,
    0x5737, 0x67B7, 0x5E38, 0x6493, 0x9E0B, 0xBEAC, 0xBCF6, 0xAC18, 0x7B2F, 0x2968, 0x0969, 0x1351,
    0x1BF7, 0x32F3, 0x5927, 0x6965, 0x746F, 0x8F1B, 0x967D, 0x74F3, 0x4DC7, 0x5E48, 0x9DAF, 0xC66A,
    0x9E08, 0x3C10, 0x1AD7, 0x2A17, 0x1151, 0x3130, 0x6190, 0x3228, 0x2AA6, 0x62EE, 0x52B1, 0x42AD,
    0x5325, 0x4AA1, 0x31A6, 0x2290, 0x2BD3, 0x54EE, 0xA64D, 0xAD50, 0x5A54, 0x49B3, 0x6B8E, 0x7CCB,
    0x7D4F, 0x6514, 0x3C2F, 0x3B09, 0x61E9, 0x99CE, 0x9212, 0x5253, 0x2AD1, 0x42EE, 0x89EF, 0x9975,
    0x6175, 0x38ED, 0x6145, 0x9B84, 0x8604, 0x5DE4, 0x4BE2, 0x3A48, 0x4AB5, 0x95F8, 0xBFD0, 0xC6AB,
    0xE471, 0xE298, 0xB91A, 0x999B, 0x9436, 0xB5AC, 0xB4C6, 0x7443, 0x3DC1, 0x3E47, 0x5494, 0x42FB,
    0x325B, 0x41D9, 0x5A19, 0x62D7, 0x2AF5,
};

/* SPEA's 1:1 reference blit, 16 bpp, bilinear */
static const uint16_t ve_copy16[] = {
    0x3C1B, 0x343B, 0x14BA, 0xEE43, 0xA3C2, 0x72D2, 0xE6C9, 0x7932, 0x0012, 0xD410, 0x23F4, 0xA46C,
    0xC9E0, 0x10F4, 0x523F, 0x3BBA, 0xA02D, 0x4D1E, 0xE7FA, 0x5992, 0x8032, 0xF4F6, 0x9536, 0x7545,
    0x3EA7, 0xDB26, 0xE81A, 0x34C8, 0xA643, 0x692A, 0x568D, 0x0523, 0x67F0, 0xE372, 0x3202, 0x52BE,
    0xB0B6, 0x575A, 0xCF9E, 0xCADF, 0x8C24, 0x7455, 0xC715, 0xDFC4, 0x428D, 0x4EC1, 0x3E50, 0xE6D0,
    0x134A, 0xF5E7, 0x26E8, 0x1FC9, 0xCE10, 0x315C, 0x1BFD, 0x04F9, 0x4B86, 0x1E58, 0x1D71, 0xDBF1,
    0x0157, 0x4409, 0x4568, 0xF9D8,
};

/* 64 to 96 pixels, 16 bpp, filter 1-2-2-2-1 (not used by SPEA's driver) */
static const uint16_t ve_filter12221[] = {
    0xB9D0, 0xB9D1, 0xBA12, 0xBA93, 0xBB36, 0xA375, 0x7BD2, 0x54CE, 0x44A9, 0x44E4, 0x45C2, 0x5CE5,
    0x6C69, 0x744C, 0x93AE, 0xABED, 0xAC2A, 0x9C0C, 0x7B6E, 0x5AAD, 0x3ACD, 0x32AA, 0x3208, 0x4229,
    0x52EA, 0x542C, 0x5E0F, 0x6EF1, 0x8670, 0xA510, 0xBBF0, 0xBC0E, 0xB4D0, 0xA513, 0x8C35, 0x6AB7,
    0x6193, 0x796F, 0x9AA9, 0xB427, 0xBD67, 0xA588, 0x956A, 0x7DAB, 0x6D4C, 0x650C, 0x64A9, 0x740A,
    0x73EC, 0x73B0, 0x63D3, 0x4B93, 0x43D1, 0x44CC, 0x652B, 0x948F, 0x9B92, 0x9274, 0x81F0, 0x6A4A,
    0x6B26, 0x73E5, 0x6407, 0x53E9, 0x4C0A, 0x444C, 0x5CCF, 0x8CD3, 0xA436, 0x9B5A, 0x823C, 0x59DB,
    0x4177, 0x3974, 0x3A30, 0x430F, 0x43F1, 0x5C51, 0x6B8F, 0x6A6B, 0x79C6, 0x8245, 0x8309, 0x8C0E,
    0x7C14, 0x6379, 0x5B9B, 0x5B3A, 0x5A55, 0x79AE, 0x89A9, 0x92C7, 0x93E9, 0x8CAE, 0x94B3, 0xA3D7,
};

/* SPEA's 64 to 101 pixel stretch, 8 bpp, no filter */
static const uint8_t ve_stretch8[] = {
    0x84, 0x84, 0x54, 0x54, 0x97, 0x2F, 0x2F, 0x69, 0x69, 0x07, 0xFF, 0xFF,
    0xA0, 0xEC, 0xEC, 0x5C, 0x57, 0x57, 0x59, 0x59, 0xBD, 0xD3, 0xD3, 0x88,
    0xF1, 0xF1, 0x9D, 0x9D, 0x30, 0x72, 0x72, 0xC2, 0x5D, 0x5D, 0x31, 0x2B,
    0x2B, 0x04, 0x04, 0xF9, 0xE5, 0xE5, 0xE8, 0x56, 0x56, 0x55, 0xD7, 0xD7,
    0x3E, 0x3E, 0x00, 0x69, 0x69, 0x95, 0x60, 0x60, 0xD6, 0xD6, 0xC2, 0xB8,
    0xB8, 0xF5, 0xE7, 0xE7, 0xAF, 0xE4, 0xE4, 0x50, 0x50, 0xDF, 0x9D, 0x9D,
    0x7D, 0xE5, 0xE5, 0x0E, 0x97, 0x97, 0x0A, 0x0A, 0x7E, 0x33, 0x33, 0xF0,
    0x20, 0x20, 0xD7, 0xD7, 0x44, 0x1B, 0x1B, 0x16, 0x9C, 0x9C, 0x21, 0x14,
    0x14, 0xD4, 0xD4, 0xF0, 0x9D,
};

/* ELSA's NT 4.0 driver, 64 to 128 pixels, YCbCr 4:2:2 to RGB-15 with dithering, no filter */
static const uint16_t ve_yuy2to555d[] = {
    0x25DF, 0x25FF, 0x25DF, 0x04D7, 0x00D7, 0x54B6, 0x5096, 0x719D, 0x6D7D, 0x17D5, 0x13D4, 0x02EE,
    0x02ED, 0x2FFF, 0x2BFF, 0x037F, 0x035F, 0x7C7F, 0x7C5F, 0x7DFF, 0x7DFF, 0x3BFA, 0x3BFA, 0x02A9,
    0x0288, 0x4CFF, 0x4CFF, 0x343D, 0x343C, 0x037F, 0x037F, 0x0FFF,
};

/* ELSA's Windows 95 driver, 64 to 128 pixels, YCbCr 4:2:2 to RGB-32, filter 1-2-2-2-1, key mask */
static const uint32_t ve_yuy2to888f[] = {
    0x000B7200, 0x00056C00, 0x001C7B00, 0x0052A200, 0x008CCD54, 0x00CDFFB7, 0x00D8FFFF, 0x00A9F5FF,
    0x0074D0FF, 0x002F9FFF, 0x000276FF, 0x00004AFF, 0x00002FFF, 0x000027FF, 0x00002BD3, 0x00003970,
    0x00065A20, 0x00228B00, 0x004B9200, 0x00857300, 0x00B64A00, 0x00E01A00, 0x00F30E00, 0x00EF2700,
    0x00DE3500, 0x00C33800, 0x00B25A00, 0x00A99E33, 0x0095D879, 0x0079FFB5, 0x0057F8BB, 0x0036AD8E,
};

/* ELSA's Windows 95 driver, 64 to 32 pixels (shrink), RGB-16, bilinear, key mask */
static const uint16_t ve_shrink16[] = {
    0x0E71, 0x7FDC, 0x176A, 0xCB93, 0x743E, 0xABCF, 0xDD6E, 0x801E, 0xBF0C, 0xA2A4, 0xBDE1, 0xFA41,
    0xAD14, 0xB85D, 0x322D, 0x8952, 0x1E6A, 0x52A1, 0xF652, 0xEE17, 0xEDBA, 0x8BAB, 0x7D79, 0xA994,
    0x96F0, 0x1E7A, 0xBEFE, 0x0A2C, 0xFA5D, 0x961C, 0xC44C, 0xBD01,
};

/* ELSA's Windows 95 driver, 64 pixels 1:1 to x = 2 mod 4, RGB-16, key mask: the length runs to the end of the
   mask's last dword, the mask keeps the 30 pixels after the 64 */
static const uint16_t ve_mask16[] = {
    0x31E8, 0x31E8, 0xF117, 0xC94D, 0xE3C7, 0x43B0, 0xD1AF, 0x1269, 0x3783, 0x88EC, 0xD1CA, 0x4FF7,
    0x0A3B, 0x6FF9, 0xF138, 0xCFCB, 0xEC94, 0x395E, 0xB263, 0x3270, 0xD63C, 0xA35F, 0x22A3, 0x58FE,
    0x1DEA, 0x1148, 0xA861, 0x04AC, 0xD145, 0x6C92, 0xA5D3, 0x57B2, 0xC239, 0x8905, 0x48BD, 0xD157,
    0x7BA2, 0x1D8C, 0x3212, 0x410B, 0xA641, 0xE873, 0x98EE, 0x7FC5, 0x4FEB, 0x9D85, 0xEEB5, 0xDE7A,
    0xA2A1, 0x7797, 0x2A32, 0xD6E9, 0x7C25, 0x2C69, 0x2991, 0x8FC0, 0x9AA4, 0xE11C, 0xEA5E, 0xD6F3,
    0xEF9B, 0xAB73, 0x582A, 0x58D6, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
    0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
    0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
};

/* ELSA's Windows 95 driver, 64 to 128 pixels, RGB-32, filter 1-2-2-2-1, key mask */
static const uint32_t ve_filter888[] = {
    0x008E2F5B, 0x006D6855, 0x0057915A, 0x004CAA6B, 0x0048AA86, 0x004C90AA, 0x00487EC6, 0x003B72D9,
    0x003662D1, 0x00394DAF, 0x00424991, 0x00505778, 0x006C586E, 0x00984E74, 0x00A75982, 0x009A7997,
    0x0083A1B2, 0x0062D1D4, 0x004FC9CB, 0x004B8A97, 0x0059546C, 0x0079264A, 0x0090203B, 0x009D413E,
    0x0090643E, 0x00698A3B, 0x004B9950, 0x0037927D, 0x0026788A, 0x00194B77, 0x0019305E, 0x0026263F,
};

/* ELSA's Windows 95 driver, 64 to 128 pixels, YCbCr 4:2:2 to RGB-8 3-3-2 with dithering and the output table,
   key mask */
static const uint8_t ve_yuy2to332d[] = {
    0x18, 0x18, 0x23, 0x23, 0x9E, 0x9E, 0xBB, 0xDC, 0x65, 0x83, 0xA0, 0xBE,
    0xE3, 0xE3, 0xA0, 0xA0, 0x16, 0x1A, 0x16, 0x1A, 0xD4, 0xF5, 0xD4, 0xD8,
    0x15, 0x15, 0x3E, 0x3E, 0x0D, 0x0D, 0xAF, 0xB3, 0xDD, 0xE1, 0xEE, 0xF1,
    0xF0, 0xF1, 0xF5, 0xF5, 0xE3, 0xE6, 0xD9, 0xD9, 0x11, 0x12, 0x7F, 0x9D,
    0x24, 0x24, 0x7C, 0x7D, 0xBA, 0xD8, 0x9D, 0xBA, 0xD8, 0xD8, 0x10, 0x14,
    0xF0, 0xF3, 0xC6, 0xE4, 0x75, 0x92, 0xB4, 0xB8, 0xF3, 0xF4, 0xD6, 0xF4,
    0xD8, 0xD8, 0x9C, 0xB9, 0x24, 0x24, 0x41, 0x41, 0x6E, 0x91, 0xF5, 0xF5,
    0x9F, 0xBD, 0xE6, 0xEA, 0x24, 0x24, 0x1C, 0x20, 0xE3, 0xE3, 0xE6, 0xEA,
    0x15, 0x15, 0x41, 0x42, 0x19, 0x1C, 0x5F, 0x7C, 0x13, 0x17, 0x1C, 0x1C,
    0x17, 0x1B, 0x27, 0x27, 0x6C, 0x6C, 0xF5, 0xF5, 0xBB, 0xBB, 0xE0, 0xE0,
    0x11, 0x15, 0x1A, 0x1A, 0xE6, 0xEA, 0xD9, 0xDA,
};
// clang-format on

static const struct {
    const char *name;
    uint32_t    r8088, r808c, r8094;
    int         bytes;   /* Per pixel of the mode the real card ran in (source pattern and destination) */
    unsigned    row;     /* Of the source pattern on the real card */
    unsigned    pattern; /* Pixels of it from x = 0 */
    uint32_t    seed;
    uint32_t    dst_low; /* Destination address bits 2-0 */
    uint32_t    mask[4]; /* Key mask dwords after the 809Ch write */
    int         masks;
    const void *expected; /* 8094h bits 11-0 pixels */
} ve_lines[] = {
    // clang-format off
    { "stretch16",   0x80770F9A, 0x104047DB, 0x00000065, 2, 554,   64, 0x5105, 0, { 0 }, 0, ve_stretch16   },
    { "copy16",      0x80770FBF, 0x10400000, 0x00000040, 2, 554,   64, 0x5100, 0, { 0 }, 0, ve_copy16      },
    { "filter12221", 0x80770F9F, 0x104087E0, 0x00000060, 2, 316,   64, 0x5102, 0, { 0 }, 0, ve_filter12221 },
    { "stretch8",    0x00000F9A, 0x104007DB, 0x00000065, 1, 955,   64, 0x5105, 0, { 0 }, 0, ve_stretch8    },
    { "yuy2to555d",  0x60460F7F, 0x104007C0, 0x00000020, 2, 497, 1024, 0x5101, 0, { 0 }, 0, ve_yuy2to555d  },
    { "yuy2to888f",  0xC4430F80, 0x204087C0, 0x00000020, 4, 488,   69, 0x5101, 0, { 0xFFFFFFFF }, 1, ve_yuy2to888f },
    { "shrink16",    0x84770FC0, 0xA02007E0, 0x00000020, 2, 488,   73, 0x5104, 0, { 0xFFFFFFFF }, 1, ve_shrink16 },
    { "mask16",      0x04770FC0, 0x20400000, 0x0000005E, 2, 488,  103, 0x5102, 4, { 0xFFFFFFFC, 0xFFFFFFFF, 0x00000003 }, 3, ve_mask16 },
    { "filter888",   0x84330F80, 0x204087C0, 0x00000020, 4, 488,  137, 0x5100, 0, { 0xFFFFFFFF }, 1, ve_filter888 },
    { "yuy2to332d",  0x74400F80, 0x204087C0, 0x00000080, 1, 488,  273, 0x5101, 0, { 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF }, 4, ve_yuy2to332d },
    // clang-format on
};

/* S3RUN's pattern: the source pixels the real card had. */
static uint32_t
ve_hash(uint32_t x, uint32_t y, uint32_t seed)
{
    uint32_t h = (seed * 0x9e3779b1u) + (x * 0x85ebu) + (y * 0xc2b2ae35u);

    h ^= h >> 13;
    h *= 0x27d4eb2du;
    h ^= h >> 15;
    return h;
}

static void
ve_w(uint32_t addr, uint32_t val)
{
    s3_accel_write_l(addr, val, &s3);
    drain();
}

/* Video Engine (8080h-809Ch) with display memory as the source, as SPEA's DirectDraw driver for its
   V7-Mercury P-64V (S376DD32.DLL) and ELSA's for the WINNER 2000PRO/X (Windows 95 ELSAD16.DLL, NT 4.0
   WINNER.DLL) use it for stretch blits: one horizontal line per 809Ch write, in the drivers' order, with the key
   mask after it where the driver sends one. The expected lines were read back from a real Vision968 (SPEA board)
   after the same writes, from the same source data. The engine takes its formats from 8088h, not from the
   display depth, so this runs once. */
static void
test_video_engine(void)
{
    const uint32_t src = 0x100000;

    if (cur_bpp != 16)
        return;

    crtc_w(0x53, 0x18); /* New MMIO */
    for (size_t l = 0; l < sizeof(ve_lines) / sizeof(ve_lines[0]); l++) {
        const int      bytes = ve_lines[l].bytes;
        const int      len   = ve_lines[l].r8094 & 0xfff;
        const uint32_t dst   = 0x180000 + ve_lines[l].dst_low;
        int            wrong = 0;
        int            first = -1;
        uint32_t       got1  = 0;
        uint32_t       want1 = 0;

        memset(&vram[0x180000], 0, 0x4000);
        for (uint32_t x = 0; x < ve_lines[l].pattern; x++) {
            const uint32_t v = ve_hash(x, ve_lines[l].row, ve_lines[l].seed);

            for (int b = 0; b < bytes; b++)
                vram[src + (x * bytes) + b] = v >> (8 * b);
        }

        port_w(0x9ae8, 0x0000); /* Graphics Engine NOP, as the drivers do first */
        drain();
        ve_w(0x18088, ve_lines[l].r8088);
        ve_w(0x1808c, ve_lines[l].r808c);
        ve_w(0x18090, 0x00080008);
        ve_w(0x18094, ve_lines[l].r8094);
        ve_w(0x18080, 0);
        ve_w(0x18098, src);
        ve_w(0x1809c, dst);
        for (int m = 0; m < ve_lines[l].masks; m++)
            ve_w(0x14000, ve_lines[l].mask[m]);

        for (int k = 0; k <= len; k++) {
            uint32_t got  = 0;
            uint32_t want = 0;

            for (int b = 0; b < bytes; b++)
                got |= vram[dst + (k * bytes) + b] << (8 * b);
            if (k < len) {
                if (bytes == 4)
                    want = ((const uint32_t *) ve_lines[l].expected)[k];
                else if (bytes == 2)
                    want = ((const uint16_t *) ve_lines[l].expected)[k];
                else
                    want = ((const uint8_t *) ve_lines[l].expected)[k];
            }

            if ((got != want) && !wrong++) {
                first = k;
                got1  = got;
                want1 = want;
            }
        }
        check(!wrong, "video engine %s: %d of %d pixels wrong, the first at %d: %04X, the real card wrote %04X",
              ve_lines[l].name, wrong, len + 1, first, got1, want1);
    }
}

int
main(int argc, char **argv)
{
    verbose = (argc > 1) && !strcmp(argv[1], "-v");

    test_init_io();
    test_pc98_wab_b_readback();
    test_pc98_linear_window();
    test_pc98_host_data();
    test_pc98_melco_wsn_v();

    run("dac_lock", test_dac_lock, C_ALL);
    run("gr06_mmio_window", test_gr06_mmio_window, C_MMIO);
    run("banked_linear_mmio_window", test_banked_linear_mmio_window, C_MMIO);
    run("decode_46e8", test_decode_46e8, C_SETUP_DECODE);
    run("decode_3c3_relocated", test_decode_3c3_relocated, C_SETUP_DECODE);
    run("decode_vse_3c3", test_decode_vse_3c3, C_VSE_DECODE);
    run("decode_vse_scope", test_decode_vse_scope, C_VSE_DECODE);
    run("decode_pci_command", test_decode_pci_command, C_SETUP_DECODE);
    run("decode_vse_pci_command", test_decode_vse_pci_command, C_VSE_DECODE);
    run("decode_restore", test_decode_restore, C_SETUP_DECODE);
    run("decode_reset", test_decode_reset, C_DECODE);
    run("timing_locks", test_timing_locks, C_CR33_CR35_LOCKS);
    run("cr7_dis_vde", test_cr7_dis_vde, C_CR33_CR35_LOCKS);
    run("strapping_locks", test_strapping_locks, C_BUS32);
    run("cr5c_readback", test_cr5c_readback, C_964 | C_864 | C_TRIO32 | C_TRIO64 | C_TRIO64V | C_TRIO64V2);
    run("serial_port", test_serial_port, C_TRIO64V | C_TRIO64V2);
    run("clock_load", test_clock_load, C_TRIO32 | C_TRIO64 | C_TRIO64V | C_TRIO64V2);
    run("palette_lock", test_palette_lock, C_CR33_CR35_LOCKS);
    run("cur_xy", test_cur_xy, C_ALL);
    run("bank_priority", test_bank_priority, C_964 | C_968 | C_864 | C_868 | C_TRIO32 | C_TRIO64 | C_TRIO64V | C_TRIO64V2);
    run("bank_enable_write", test_bank_enable_write, C_964 | C_968 | C_864 | C_868 | C_TRIO32 | C_TRIO64 | C_TRIO64V | C_TRIO64V2);
    run("bank_readback", test_bank_readback, C_964 | C_968 | C_864 | C_868 | C_TRIO32 | C_TRIO64 | C_TRIO64V | C_TRIO64V2);
    run("bank_masks", test_bank_masks, C_964 | C_968 | C_864 | C_868 | C_TRIO32 | C_TRIO64 | C_TRIO64V | C_TRIO64V2);
    run("bee8_port", test_bee8_port, C_ALL);
    run("pix_cntl_readback", test_pix_cntl_readback, C_ALL);
    run("bee8_mmio32", test_bee8_mmio32,
        C_928 | C_928PCI | C_864 | C_868 | C_964 | C_968 | C_TRIO32 | C_TRIO64 | C_TRIO64V | C_TRIO64V2);
    run("packed_mmio", test_packed_mmio, C_868 | C_968 | C_TRIO32 | C_TRIO64 | C_TRIO64V | C_TRIO64V2);
    run("ge_reset_port", test_ge_reset_port, C_864 | C_964 | C_868 | C_968 | C_TRIO32 | C_TRIO64 | C_TRIO64V | C_TRIO64V2);
    run("ge_reset_mmio", test_ge_reset_mmio, C_868 | C_968 | C_TRIO64V | C_TRIO64V2);
    run("rect_scissors", test_rect_scissors, C_ALL);
    run("mixes", test_mixes, C_ALL);
    run("wrt_mask", test_wrt_mask, C_ALL);
    run("xfer_through", test_xfer_through, C_ALL);
    run("xfer_across", test_xfer_across, C_ALL);
    run("xfer_across_11b", test_xfer_across_11b, C_TRIO32 | C_868 | C_968 | C_TRIO64V | C_TRIO64V2);
    run("xfer_end_16", test_xfer_end_16, C_TRIO64V);
    run("xfer_end_10b", test_xfer_end_10b, C_TRIO32 | C_TRIO64 | C_868 | C_968 | C_TRIO64V | C_TRIO64V2);
    run("xfer_end_11b", test_xfer_end_11b, C_TRIO32 | C_868 | C_968 | C_TRIO64V | C_TRIO64V2);
    run("blt_dirs", test_blt_dirs, C_BOOK);
    run("blt_overlap", test_blt_overlap, C_BOOK);
    run("blt_mix_mask", test_blt_mix_mask, C_BOOK);
    run("blt_across", test_blt_across, C_BOOK);
    run("blt_color_cmp", test_blt_color_cmp, C_BOOK);
    run("blt_end", test_blt_end, C_TRIO64V);
    run("patblt", test_patblt, C_BOOK);
    run("patblt_y", test_patblt_y, C_TRIO64V);
    run("patblt_mix_mask", test_patblt_mix_mask, C_BOOK);
    run("patblt_across", test_patblt_across, C_BOOK);
    run("ext_clip", test_ext_clip, C_BOOK);
    run("last_pixel", test_last_pixel, C_ALL);
    run("lines", test_lines, C_BOOK);
    run("line_mix_mask", test_line_mix_mask, C_BOOK);
    run("short_strokes", test_short_strokes, C_BOOK);
    run("line_textured", test_line_textured, C_BOOK);
    run("video_engine", test_video_engine, C_868 | C_968);
    run("line_pattern", test_line_pattern, C_928 | C_928PCI | C_TRIO64V);
    run("line_pattern_var", test_line_pattern_var, C_TRIO64V);
    run("line_draw_off", test_line_draw_off, C_BOOK);
    run("line_end", test_line_end, C_TRIO64V);
    run("bres_readback", test_bres_readback, C_ALL);
    run("ropblt", test_ropblt, C_868 | C_968);
    run("polyline", test_polyline, C_TRIO64 | C_868 | C_968);
    run("polygon", test_polygon, C_TRIO64 | C_868 | C_968);
    run("polygon_pattern", test_polygon_pattern, C_TRIO64 | C_868 | C_968);
    run("trapezoid", test_trapezoid, C_TRIO64 | C_868 | C_968);
    run("trapezoid_bres", test_trapezoid_bres, C_TRIO64 | C_868 | C_968);
    run("packed_err_term2", test_packed_err_term2, C_TRIO64 | C_868 | C_968);

    if (verbose)
        print_matrix();
    if (failures)
        fprintf(stderr, "%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
