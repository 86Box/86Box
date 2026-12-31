/* S3 911/924 planar BIOS modes and accelerated Windows 3.x 16-color modes. */
#undef NDEBUG
#include <assert.h>

#include "../../src/video/vid_s3.c"

double cpuclock = 50000000.0;
uint64_t  tsc;
uint32_t *video_15to32, *video_16to32;

/* These RAMDACs are not used by the tested cards. */
void bt48x_recalctimings(void *priv, svga_t *svga) { abort(); }
void ibm_rgb528_recalctimings(void *priv, svga_t *svga) { abort(); }
void tvp3026_recalctimings(void *priv, svga_t *svga) { abort(); }

/* Display tests do not access the CPU's video-memory aperture. */
uint8_t svga_read_linear(uint32_t addr, void *priv) { abort(); }
uint16_t svga_readw_linear(uint32_t addr, void *priv) { abort(); }
uint32_t svga_readl_linear(uint32_t addr, void *priv) { abort(); }
void svga_write_linear(uint32_t addr, uint8_t val, void *priv) { abort(); }
void svga_writew_linear(uint32_t addr, uint16_t val, void *priv) { abort(); }
void svga_writel_linear(uint32_t addr, uint32_t val, void *priv) { abort(); }
uint8_t xga_read_test(uint32_t addr, void *priv) { abort(); }
void xga_write_test(uint32_t addr, uint8_t val, void *priv) { abort(); }

/* Outside the tested paths; the shared ones are in vid_s3_test_stubs.c. */
int xga_active;
// clang-format off
void bt48x_hwcursor_draw(svga_t *svga, int displine) { abort(); }
void bt48x_ramdac_out(uint16_t addr, int rs2, int rs3, uint8_t val, void *priv, svga_t *svga) { abort(); }
uint8_t bt48x_ramdac_in(uint16_t addr, int rs2, int rs3, void *priv, svga_t *svga) { abort(); }
void att49x_ramdac_out(uint16_t addr, int rs2, uint8_t val, void *priv, svga_t *svga) { abort(); }
uint8_t att49x_ramdac_in(uint16_t addr, int rs2, void *priv, svga_t *svga) { abort(); }
void att498_ramdac_out(uint16_t addr, int rs2, uint8_t val, void *priv, svga_t *svga) { abort(); }
uint8_t att498_ramdac_in(uint16_t addr, int rs2, void *priv, svga_t *svga) { abort(); }
void ibm_rgb528_ramdac_out(uint16_t addr, int rs2, uint8_t val, void *priv, svga_t *svga) { abort(); }
uint8_t ibm_rgb528_ramdac_in(uint16_t addr, int rs2, void *priv, svga_t *svga) { abort(); }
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
bool nmc93cxx_eeprom_read(nmc93cxx_eeprom_t *dev) { abort(); }
void nmc93cxx_eeprom_write(nmc93cxx_eeprom_t *dev, bool eecs, bool eesk, bool eedi) { abort(); }
void i2c_gpio_set(void *dev_handle, uint8_t scl, uint8_t sda) { abort(); }
uint8_t i2c_gpio_get_sda(void *dev_handle) { abort(); }
uint8_t i2c_gpio_get_scl(void *dev_handle) { abort(); }
void io_sethandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t port, void *priv),
                   uint16_t (*inw)(uint16_t port, void *priv), uint32_t (*inl)(uint16_t port, void *priv),
                   void (*outb)(uint16_t port, uint8_t val, void *priv), void (*outw)(uint16_t port, uint16_t val, void *priv),
                   void (*outl)(uint16_t port, uint32_t val, void *priv), void *priv) { abort(); }
void io_removehandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t port, void *priv),
                      uint16_t (*inw)(uint16_t port, void *priv), uint32_t (*inl)(uint16_t port, void *priv),
                      void (*outb)(uint16_t port, uint8_t val, void *priv), void (*outw)(uint16_t port, uint16_t val, void *priv),
                      void (*outl)(uint16_t port, uint32_t val, void *priv), void *priv) { abort(); }
void mem_mapping_enable(mem_mapping_t *map) { abort(); }
void mem_mapping_disable(mem_mapping_t *map) { abort(); }
void mem_mapping_set_addr(mem_mapping_t *map, uint32_t base, uint32_t size) { abort(); }
void mem_mapping_set_handler(mem_mapping_t *map, uint8_t (*read_b)(uint32_t addr, void *priv),
                             uint16_t (*read_w)(uint32_t addr, void *priv),
                             uint32_t (*read_l)(uint32_t addr, void *priv),
                             void (*write_b)(uint32_t addr, uint8_t val, void *priv),
                             void (*write_w)(uint32_t addr, uint16_t val, void *priv),
                             void (*write_l)(uint32_t addr, uint32_t val, void *priv)) { abort(); }
void pci_irq(uint8_t slot, uint8_t pci_int, int level, int set, uint8_t *irq_state) { abort(); }
uint64_t plat_timer_read(void) { abort(); }
void thread_set_event(event_t *arg) { abort(); }
void thread_reset_event(event_t *arg) { abort(); }
int thread_wait_event(event_t *arg, int timeout) { abort(); }
uint8_t svga_in(uint16_t addr, void *priv) { abort(); }
void svga_out(uint16_t addr, uint8_t val, void *priv) { abort(); }
void svga_recalctimings(svga_t *svga) { abort(); }
void svga_vert_int_crtc_write(svga_t *svga) { abort(); }
int svga_vert_int_active(const svga_t *svga) { abort(); }
// clang-format on

static float
test_clock(int clock, void *priv)
{
    return 40000000.0f;
}

static void
test_16color(int chip, int width, int accelerated)
{
    static s3_t      s3;
    static uint8_t   vram[1 << 20];
    static uint8_t   changed[257];
    static uint32_t  pixels[1040];
    static bitmap_t bitmap;
    monitor_t       monitor = { 0 };
    svga_t         *svga = &s3.svga;
    int             height = (width == 800) ? 600 : 768;
    int             stride = accelerated ? 1024 : width / 2;

    memset(&s3, 0, sizeof(s3));
    memset(vram, 0, sizeof(vram));
    bitmap.line[0] = pixels;
    monitor.target_buffer = &bitmap;
    svga->priv = &s3;
    svga->monitor = &monitor;
    svga->getclock = test_clock;
    svga->vram = vram;
    svga->changedvram = changed;
    svga->map8 = svga->pallook;
    svga->pallook[1] = 0xff0000;
    svga->egapal[1] = 1;
    svga->dac_mask = 0xff;
    svga->plane_mask = 0x0f;
    svga->force_old_addr = 1;
    svga->fullchange = 1;
    svga->bpp = 8;
    svga->hdisp_old = width;
    svga->dispend = height;
    svga->seqregs[1] = 1;
    svga->crtc[0x17] = 0xe3;
    svga->crtc[0x14] = (width == 1024) ? 0x60 : 0;
    /* HP C.02.02 VBE 102h/104h versus the S3 Windows driver's register values. */
    svga->crtc[0x31] = accelerated ? 0x8b : 0x89;
    svga->crtc[0x13] = stride / 8;
    svga->rowoffset = svga->crtc[0x13];
    svga->render = svga_render_4bpp_highres;
    s3.chip = chip;
    s3.vram_mask = sizeof(vram) - 1;
    s3.accel.advfunc_cntl = accelerated ? 7 : 0;

    s3_recalctimings(svga);
    assert(svga->rowoffset * 8 == stride);
    assert(svga->render == (accelerated ? svga_render_8bpp_highres : s3_render_4bpp_highres));
    assert(svga->hdisp == width);
    assert(svga->dispend == height);

    /* Check separate rows, including the bottom of the screen, through the real renderer. */
    for (int y = 1; y < height; y += height - 2) {
        if (accelerated) {
            s3.accel.cmd = 0x40b0; /* One-pixel rectangle, foreground copy. */
            s3.accel.cur_x = 0;
            s3.accel.cur_y = y;
            s3.accel.frgd_color = 1;
            s3.accel.frgd_mix = 0x27;
            s3.accel.wrt_mask = 0x0f;
            s3.accel.multifunc[3] = 1023;
            s3.accel.multifunc[4] = 2047;
            s3_accel_start(1, 0, ~0u, 0, &s3);
            assert(vram[y * stride] == 0x10);
        } else
            vram[y * stride] = 0x80;
        svga->memaddr = y * (svga->rowoffset << 3);
        memset(pixels, 0xff, sizeof(pixels));
        svga->render(svga);
        assert(pixels[0] == 0xff0000);
        assert(pixels[1] == 0);
        assert(pixels[width - 1] == 0);
        assert(svga->crtc[0x14] == ((width == 1024) ? 0x60 : 0));
        assert(svga->crtc[0x17] == 0xe3);
    }

    if (accelerated) {
        assert(s3.width == 2048);
        assert(svga->packed_4bpp);
        /* CPU readback and uploads must agree on two pixels per byte. */
        s3.accel_start = s3_accel_start;
        for (int mix_select = 0; mix_select <= 0x80; mix_select += 0x80) {
            s3.accel.cmd = 0x53b1;
            s3.accel.cur_x = 1;
            vram[10 * stride] = 0xab;
            vram[10 * stride + 2] = 0xef;
            s3.accel.cur_y = 10;
            s3.accel.maj_axis_pcnt = 3;
            s3.accel.frgd_mix = 0x47;
            s3.accel.bkgd_mix = mix_select ? 0x47 : 0x07;
            s3.accel.multifunc[0xa] = mix_select;
            s3_accel_start(0, 0, ~0u, 0, &s3);
            s3_accel_out_pixtrans_w(&s3, 0x1234);
            assert(vram[10 * stride] == 0xa3);
            assert(vram[10 * stride + 1] == 0x41);
            assert(vram[10 * stride + 2] == 0x2f);
            assert(s3_accel_read_transfer(&s3, 10 * s3.width + 1, 0) == 0x34);
            assert(s3_accel_read_transfer(&s3, 10 * s3.width + 1, 1) == 0x12);
            assert(s3.accel.sy == -1);
        }
        /* Monochrome transfers still consume one bit per pixel. */
        s3.accel.cmd = 0x43b3;
        s3.accel.cur_x = 0;
        s3.accel.cur_y = 12;
        s3.accel.maj_axis_pcnt = 15;
        s3.accel.frgd_mix = 0x27;
        s3.accel.bkgd_mix = 0x07;
        s3_accel_start(0, 0, ~0u, 0, &s3);
        s3_accel_out_pixtrans_w(&s3, 0x8000);
        assert(vram[12 * stride] == 0x10);
        for (int i = 1; i < 8; i++)
            assert(vram[12 * stride + i] == 0);
        assert(s3.accel.sy == -1);

        /* Cursor masks must remain raw VRAM bytes in the packed display mode. */
        svga->hwcursor_latch.addr = 0x80000;
        svga->crtc[0x0e] = 0xf1;
        for (int i = 0; i < 16; i += 4) {
            vram[0x80000 + i] = 0xff;
            vram[0x80001 + i] = 0xff;
            vram[0x80002 + i] = vram[0x80003 + i] = 0;
        }
        vram[0x80000] = 0x3f;
        vram[0x80002] = 0x40;
        for (int i = 0; i < 1040; i++)
            pixels[i] = 0x777777;
        s3_hwcursor_draw(svga, 0);
        assert(pixels[0] == 0);
        assert(pixels[1] == 0xff0000);
        for (int i = 2; i < 1040; i++)
            assert(pixels[i] == 0x777777);
        assert(svga->hwcursor_latch.addr == 0x80010);
    }

    /* The ordinary 256-color path must retain the same pitch. */
    svga->crtc[0x3a] = 0x10;
    svga->rowoffset = 128;
    s3_recalctimings(svga);
    assert(svga->rowoffset == 128);
    assert(svga->render == svga_render_8bpp_highres);

    assert(!svga->packed_4bpp);
    s3_accel_write_pixel(&s3, 0x123, 0xa5);
    assert(vram[0x123] == 0xa5);
    assert(s3_accel_read_transfer(&s3, 0x123, 0) == 0xa5);

    /* High-color byte lanes must not be mistaken for packed 16-color pixels. */
    svga->bpp = 15;
    svga->crtc[0x43] = 8;
    s3_recalctimings(svga);
    assert(!svga->packed_4bpp);
    s3_accel_write_pixel(&s3, 0x401, 0x5a);
    assert(vram[3] == 0x5a);
    assert(s3_accel_read_pixel(&s3, 0x401) == 0x5a);
    svga->bpp = 8;
    svga->crtc[0x43] = 0;

    /* Returning to ordinary VGA must leave its renderer and offset alone. */
    svga->crtc[0x31] = 0;
    svga->crtc[0x3a] = 0;
    svga->rowoffset = 40;
    svga->render = svga_render_4bpp_highres;
    s3_recalctimings(svga);
    assert(svga->rowoffset == 40);
    assert(svga->render == svga_render_4bpp_highres);

    /* The 80x/928 handle enhanced 4bpp modes like the 911/924. */
    s3.chip = S3_86C928;
    svga->crtc[0x31] = 0x08;
    svga->crtc[0x3a] = 0;
    svga->rowoffset = 64;
    s3_recalctimings(svga);
    assert(svga->rowoffset == 64);
    assert(svga->render == (accelerated ? svga_render_8bpp_highres : s3_render_4bpp_highres));
}

static void
test_packed_vga_scanline(void)
{
    uint8_t vram[16] = { 0x19, 0x21, 0x3a, 0x43, 0, 0, 0, 0, 0, 0, 0, 0, 0x54, 0x6c, 0x72, 0x8d };
    uint8_t changed[2] = { 1, 0 };
    uint32_t palette[256];
    uint32_t pixels[18] = { 0 };
    static bitmap_t bitmap;
    static svga_t svga;
    monitor_t monitor = { .target_buffer = &bitmap };
    const uint8_t expected[] = { 0x54, 0x6c, 0x72, 0x8d, 0x19, 0x21, 0x3a, 0x43 };

    for (unsigned i = 0; i < 256; i++)
        palette[i] = 0xff000000u | i;
    bitmap.line[0] = pixels;
    svga.monitor = &monitor;
    svga.vram = vram;
    svga.changedvram = changed;
    svga.vram_display_mask = sizeof(vram) - 1;
    svga.map8 = palette;
    svga.memaddr = 15;
    svga.plane_mask = 0xf;
    svga.dac_mask = 0x3f;
    svga.force_old_addr = 1;
    svga.gdcreg[5] = 0x40;
    svga.crtc[0x14] = 0x40;
    svga.crtc[0x17] = 0xa3;
    svga.x_add = 1;
    svga.hdisp = 8;
    svga.firstline_draw = 2000;

    svga_render_8bpp_lowres(&svga);
    for (unsigned i = 0; i < sizeof(expected); i++) {
        assert(pixels[1 + 2 * i] == palette[expected[i] & svga.dac_mask]);
        assert(pixels[2 + 2 * i] == pixels[1 + 2 * i]);
    }
    assert(pixels[0] == 0 && pixels[17] == 0);
    assert(svga.memaddr == 7 && svga.firstline_draw == 0 && svga.lastline_draw == 0);
}

/* Horizontal blanking: an end of 0 that isn't reached before the line wraps blanks until the end of
   the line (a real Trio64V+ shows the first character; ends of 1 and 2 hide the first 2 and 3). The
   CRTC values are those of VBE modes 101h and 103h in BIOSes of the Vision864. */
static void
test_hblank_end(int chip, void (*recalc)(svga_t *))
{
    static const struct {
        uint8_t cr0, cr2, cr3, cr5;
        int     end; /* Expected hblank_end_val */
    } cases[] = {
        { 0x64, 0x4f, 0x80, 0x1a, 104 }, /* Phoenix, 640x480: ends at 0, at the wrap */
        { 0x7b, 0x64, 0x80, 0x11, 127 }, /* DEC, 800x600: the same */
        { 0x64, 0x4f, 0x81, 0x1a, 1   }, /* Ends at 1 after the wrap */
        { 0x64, 0x50, 0x80, 0x1a, 104 }, /* Blank starts past the display end: ends at 0, at the wrap */
        { 0x7f, 0x63, 0x00, 0x10, 0   }, /* Phoenix, 800x600: ends at 80h, before the wrap */
        { 0x5f, 0x50, 0x82, 0x80, 34  }  /* VGA, 640x480: ends before the wrap */
    };
    static s3_t      s3;
    static uint8_t   vram[0x100000];
    static monitor_t monitor;
    svga_t          *svga = &s3.svga;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        memset(&s3, 0, sizeof(s3));
        svga->priv                = &s3;
        svga->monitor             = &monitor;
        svga->getclock            = test_clock;
        svga->vram                = vram;
        svga->bpp                 = 8;
        svga->miscout             = 0x01;
        svga->attr_palette_enable = 1;
        svga->gdcreg[6]           = 5;
        svga->crtc[0]             = cases[i].cr0;
        svga->crtc[2]             = cases[i].cr2;
        svga->crtc[3]             = cases[i].cr3;
        svga->crtc[5]             = cases[i].cr5;
        svga->htotal              = cases[i].cr0 + 5;
        svga->hblankstart         = cases[i].cr2; /* As svga_recalctimings() sets them before the card's part */
        svga->hblank_end_val      = (cases[i].cr3 & 0x1f) | ((cases[i].cr5 & 0x80) ? 0x20 : 0x00);
        s3.chip                   = chip;
        s3.vram_mask              = sizeof(vram) - 1;
        recalc(svga);
        assert(svga->hblankstart == cases[i].cr2);
        assert(svga->hblank_end_val == cases[i].end);
    }
}

/* An 8 bpp pixel is ANDed with the DAC mask (3C6h) before the palette lookup: Trio32/64 8.1.1 and Trio64V+
   8.2.1 (p. 8-2). "Selected bits in a pixel can be masked off from being displayed by programming the DAC Mask
   register (3C6H)": 86C928 pp. 3-5 and 6-38, Vision864 and Vision964 pp. 11-2 and 14-40, Vision868 and Vision968
   p. 5-5, Trio32/64 pp. 13-2 and 14-49, Trio64V+ pp. 15-2 and 16-49. A real Trio64V+ shows entry 05h for F5h
   with a mask of 0Fh (checked with the SENSE bit, 3C2h bit 4). */
static void
test_dac_mask(int chip)
{
    static const uint8_t masks[] = { 0xff, 0x0f, 0x06, 0xf0, 0x00 };
    static s3_t          s3;
    static uint8_t       vram[1 << 20];
    static uint8_t       changed[257];
    static uint32_t      pixels[1040];
    static bitmap_t      bitmap;
    monitor_t            monitor = { 0 };
    svga_t              *svga    = &s3.svga;

    memset(&s3, 0, sizeof(s3));
    for (int i = 0; i < 256; i++) {
        vram[i]          = i;
        svga->pallook[i] = 0x010203 * i;
    }
    bitmap.line[0]        = pixels;
    monitor.target_buffer = &bitmap;
    svga->priv            = &s3;
    svga->monitor         = &monitor;
    svga->getclock        = test_clock;
    svga->vram            = vram;
    svga->changedvram     = changed;
    svga->map8            = svga->pallook;
    svga->plane_mask      = 0x0f;
    svga->force_old_addr  = 1;
    svga->fullchange      = 1;
    svga->bpp             = 8;
    svga->hdisp_old       = 640;
    svga->dispend         = 480;
    svga->seqregs[1]      = 1;
    svga->crtc[0x13]      = 80;
    svga->crtc[0x17]      = 0xe3;
    svga->crtc[0x31]      = 0x09; /* Enhanced mode, as VBE mode 101h */
    svga->crtc[0x3a]      = 0x15;
    svga->crtc[0x50]      = 0x40;
    svga->rowoffset       = svga->crtc[0x13];
    s3.chip               = chip;
    s3.vram_mask          = sizeof(vram) - 1;

    if (chip == S3_TRIO64V || chip == S3_TRIO64V2)
        s3_trio64v_recalctimings(svga);
    else
        s3_recalctimings(svga);

    for (size_t i = 0; i < sizeof(masks) / sizeof(masks[0]); i++) {
        svga->dac_mask = masks[i];
        svga->memaddr  = 0;
        memset(pixels, 0xff, sizeof(pixels));
        svga->render(svga);
        for (int x = 0; x < 256; x++)
            assert(pixels[x] == svga->pallook[x & masks[i]]);
    }
}

/* The streams processor's secondary window: the guest sets its address, stride and position through
   MMIO (81D0h-81FCh), and may change them while the overlay is on. The overlay must neither read
   outside video memory nor write outside the picture or the target buffer. */
static void
test_streams_overlay_bounds(void)
{
    static const struct {
        int      vga_bg, pri_x, pri_w, sec_x, sec_w, hdisp, displine, x_add;
        uint32_t addr;
        int      first, count; /* Pixels expected to be written */
    } cases[] = {
        { 0, 0,    2047, 2047, 2047, 2048, 2047, 0, 0,          2047, 1  }, /* Last pixel of the last line */
        { 0, 0,    2047, 2047, 2047, 2048, 2047, 1, 0,          0,    0  }, /* Starts past the last pixel of the last line */
        { 0, 2047, 1023, 0,    100,  1024, 0,    0, 0,          0,    0  }, /* Left of the primary window, first line */
        { 0, 1,    1023, 1000, 100,  1024, 5,    0, 0,          999,  25 }, /* Clipped by the primary window */
        { 1, 1,    0,    700,  100,  640,  0,    0, 0,          0,    0  }, /* Starts past a 640-pixel VGA picture */
        { 0, 1,    639,  1,    63,   640,  1,    0, 0x80000000, 0,    64 }, /* Address far beyond video memory */
        { 0, 1,    639,  1,    63,   640,  2,    0, 0x000ffff0, 0,    64 }, /* A line that runs past the end of it */
    };
    static s3_t      s3;
    static uint8_t   vram[0x100000];
    static monitor_t monitor;
    static bitmap_t  target;
    svga_t          *svga  = &s3.svga;
    const size_t     guard = 4096;
    const size_t     size  = 2048 * 2048;
    uint32_t        *mem   = malloc((size + 2 * guard) * sizeof(uint32_t));

    assert(mem != NULL);
    for (size_t i = 0; i < sizeof(vram); i++)
        vram[i] = (uint8_t) (i >> 2);
    target.w   = 2048;
    target.h   = 2048;
    target.dat = mem + guard;
    for (int y = 0; y < 2048; y++)
        target.line[y] = target.dat + (y * 2048);

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const uint32_t *line;

        for (size_t j = 0; j < size + 2 * guard; j++)
            mem[j] = 0xdeadbeef;
        memset(&s3, 0, sizeof(s3));
        monitor.target_buffer    = &target;
        svga->priv               = &s3;
        svga->monitor            = &monitor;
        svga->vram               = vram;
        svga->vram_mask          = sizeof(vram) - 1;
        svga->hdisp              = cases[i].hdisp;
        svga->x_add              = cases[i].x_add;
        svga->overlay_latch.addr = cases[i].addr;
        s3.chip                  = S3_TRIO64V;
        s3.streams.vga_bg        = cases[i].vga_bg;
        s3.streams.vga_line_rep  = 1;
        s3.streams.pri_x         = cases[i].pri_x;
        s3.streams.pri_w         = cases[i].pri_w;
        s3.streams.sec_x         = cases[i].sec_x;
        s3.streams.sec_w         = cases[i].sec_w;
        s3.streams.sdif          = 7; /* XRGB-32, one pixel for each one shown */
        s3_trio64v_overlay_draw(svga, cases[i].displine);

        for (size_t j = 0; j < guard; j++)
            assert(mem[j] == 0xdeadbeef && mem[guard + size + j] == 0xdeadbeef);
        line = target.line[cases[i].displine];
        for (int x = 0; x < 2048; x++) {
            const int      in  = (x >= cases[i].first) && (x < (cases[i].first + cases[i].count));
            const uint32_t pos = cases[i].addr + ((x - cases[i].first) * 4);
            const uint8_t  c   = vram[pos & svga->vram_mask];

            assert(line[x] == (in ? (c | (c << 8) | (c << 16)) : 0xdeadbeef));
        }
    }
    free(mem);
}

static void
test_pc98_24bpp(void)
{
    static s3_t s3;
    monitor_t monitor = { 0 };
    svga_t *svga = &s3.svga;
    const double vga_clock = cpuclock * (double) (1ULL << 32) / 28322000.0;

    s3.card_type = S3_PC9821AP2;
    s3.chip = S3_86C928;
    s3.ramdac_type = SC1502X;
    svga->priv = &s3;
    svga->monitor = &monitor;
    svga->getclock = av9194_getclock;
    svga->bpp = 24;
    svga->clock = vga_clock;
    svga->miscout = 0x0d;
    svga->hdisp_old = 960;
    svga->dots_per_clock = 8;
    svga->attr_palette_enable = 1;
    svga->seqregs[1] = 1;
    svga->gdcreg[5] = 0x40;
    svga->crtc[0x31] = 0x8f;
    svga->crtc[0x3a] = 0x95;
    svga->crtc[0x42] = 3;
    svga->crtc[0x43] = 0x84;
    svga->crtc[0x50] = 0x10;
    s3_recalctimings(svga);
    assert(svga->clock == vga_clock);
    assert(svga->render == svga_render_24bpp_highres);
    assert(svga->hdisp == 640);
    assert(svga->rowoffset * 8 == 2048);

    svga->crtc[0x42] = 5;
    s3_recalctimings(svga);
    assert(svga->clock == cpuclock * (double) (1ULL << 32) / 77000000.0);
}

int
main(void)
{
    static const int dac_mask_chips[] = { S3_86C928, S3_86C928PCI, S3_VISION964, S3_VISION968, S3_VISION864, S3_VISION868,
                                          S3_TRIO32, S3_TRIO64, S3_TRIO64V, S3_TRIO64V2 };
    static const int hblank_chips[] = { S3_86C911, S3_86C924, S3_86C928, S3_86C928PCI, S3_86C801, S3_86C805, S3_86C805I,
                                        S3_VISION964, S3_VISION864, S3_VISION868, S3_TRIO32, S3_TRIO64 };
    static const int hblank_trio64v_chips[] = { S3_TRIO64V, S3_TRIO64V2 };

    test_pc98_24bpp();
    test_streams_overlay_bounds();
    for (size_t i = 0; i < sizeof(hblank_chips) / sizeof(hblank_chips[0]); i++)
        test_hblank_end(hblank_chips[i], s3_recalctimings);
    for (size_t i = 0; i < sizeof(hblank_trio64v_chips) / sizeof(hblank_trio64v_chips[0]); i++)
        test_hblank_end(hblank_trio64v_chips[i], s3_trio64v_recalctimings);

    for (size_t i = 0; i < sizeof(dac_mask_chips) / sizeof(dac_mask_chips[0]); i++)
        test_dac_mask(dac_mask_chips[i]);

    for (int chip = S3_86C911; chip <= S3_86C924; chip += 2) {
        for (int accelerated = 0; accelerated <= 1; accelerated++) {
            test_16color(chip, 800, accelerated);
            test_16color(chip, 1024, accelerated);
        }
    }
    test_packed_vga_scanline();
    return 0;
}
