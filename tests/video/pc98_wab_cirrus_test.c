/* Exercise the third-party PC-98 C-bus GD54xx boards (MELCO WAB-S, WSN-A2F/A4F,
 * I-O DATA GA-98NB) in vid_cl54xx.c: their I/O map, board registers, memory
 * windows and the 98 graphics modes they yield to. The SVGA core, memory and
 * I/O layers are replaced by recording stubs; the board glue, the GD54xx
 * banking and the BitBLT register file are the production code. */
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include "cpu.h"
#include <86box/io.h>
#include <86box/mca.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/rom.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/thread.h>
#include <86box/video.h>
#include <86box/vid_svga.h>
#include <86box/vid_pc98_wab.h>

static unsigned checks, failures;
#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                \
        }                                                              \
    } while (0)

/* ---- Recording I/O and memory layers ---- */
typedef struct {
    uint8_t (*in)(uint16_t, void *);
    void (*out)(uint16_t, uint8_t, void *);
    void (*outw)(uint16_t, uint16_t, void *);
    void *priv;
} io_slot_t;
static io_slot_t io_slots[0x10000];

void
io_sethandler(uint16_t base, uint16_t size, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *),
              uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *),
              void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *priv)
{
    (void) iw, (void) il, (void) ol;
    for (uint32_t p = base; p < (uint32_t) base + size; p++) {
        io_slots[p].in   = ib;
        io_slots[p].out  = ob;
        io_slots[p].outw = ow;
        io_slots[p].priv = priv;
    }
}

void
io_removehandler(uint16_t base, uint16_t size, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *),
                 uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *),
                 void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *priv)
{
    (void) ib, (void) iw, (void) il, (void) ob, (void) ow, (void) ol, (void) priv;
    for (uint32_t p = base; p < (uint32_t) base + size; p++)
        memset(&io_slots[p], 0, sizeof(io_slots[p]));
}

static uint8_t
io_in(uint16_t port)
{
    return io_slots[port].in ? io_slots[port].in(port, io_slots[port].priv) : 0xff;
}

static void
io_out(uint16_t port, uint8_t val)
{
    if (io_slots[port].out)
        io_slots[port].out(port, val, io_slots[port].priv);
}

void
mem_mapping_add(mem_mapping_t *m, uint32_t base, uint32_t size, uint8_t (*rb)(uint32_t, void *),
                uint16_t (*rw)(uint32_t, void *), uint32_t (*rl)(uint32_t, void *),
                void (*wb)(uint32_t, uint8_t, void *), void (*ww)(uint32_t, uint16_t, void *),
                void (*wl)(uint32_t, uint32_t, void *), uint8_t *exec, uint32_t flags, void *priv)
{
    memset(m, 0, sizeof(*m));
    m->base    = base;
    m->size    = size;
    m->read_b  = rb;
    m->read_w  = rw;
    m->read_l  = rl;
    m->write_b = wb;
    m->write_w = ww;
    m->write_l = wl;
    m->exec    = exec;
    m->flags   = flags;
    m->priv    = priv;
    m->enable  = size != 0;
}
void
mem_mapping_set_handler(mem_mapping_t *m, uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *),
                        uint32_t (*rl)(uint32_t, void *), void (*wb)(uint32_t, uint8_t, void *),
                        void (*ww)(uint32_t, uint16_t, void *), void (*wl)(uint32_t, uint32_t, void *))
{
    m->read_b  = rb;
    m->read_w  = rw;
    m->read_l  = rl;
    m->write_b = wb;
    m->write_w = ww;
    m->write_l = wl;
}
void
mem_mapping_set_addr(mem_mapping_t *m, uint32_t base, uint32_t size)
{
    m->base   = base;
    m->size   = size;
    m->enable = 1;
}
void mem_mapping_disable(mem_mapping_t *m) { m->enable = 0; }
void mem_mapping_enable(mem_mapping_t *m) { m->enable = 1; }
void mem_mapping_set_base_ignore(mem_mapping_t *m, uint32_t b) { (void) m, (void) b; }
void mem_debug_add(uint8_t (*rb)(uint32_t, void *), void (*wb)(uint32_t, uint8_t, void *), mem_debug_ptr_t dp) { (void) rb, (void) wb, (void) dp; }

static int
mapped(const mem_mapping_t *m, uint32_t base, uint32_t size)
{
    return m->enable && (m->base == base) && (m->size == size);
}

/* ---- SVGA memory path: linear accesses land in VRAM ---- */
uint8_t
svga_read_linear(uint32_t addr, void *priv)
{
    const svga_t *svga = priv;
    return svga->vram[addr & svga->vram_mask];
}
void
svga_write_linear(uint32_t addr, uint8_t val, void *priv)
{
    svga_t *svga                       = priv;
    svga->vram[addr & svga->vram_mask] = val;
}
uint16_t svga_readw_linear(uint32_t a, void *p) { return svga_read_linear(a, p) | (svga_read_linear(a + 1, p) << 8); }
uint32_t svga_readl_linear(uint32_t a, void *p) { return svga_readw_linear(a, p) | ((uint32_t) svga_readw_linear(a + 2, p) << 16); }
void     svga_writew_linear(uint32_t a, uint16_t v, void *p) { svga_write_linear(a, v & 0xff, p); svga_write_linear(a + 1, v >> 8, p); }
void     svga_writel_linear(uint32_t a, uint32_t v, void *p) { svga_writew_linear(a, v & 0xffff, p); svga_writew_linear(a + 2, v >> 16, p); }
uint8_t  svga_read(uint32_t a, void *p) { (void) a, (void) p; return 0xee; }
uint16_t svga_readw(uint32_t a, void *p) { (void) a, (void) p; return 0xeeee; }
uint32_t svga_readl(uint32_t a, void *p) { (void) a, (void) p; return 0xeeeeeeeeu; }
void     svga_write(uint32_t a, uint8_t v, void *p) { (void) a, (void) v, (void) p; }
void     svga_writew(uint32_t a, uint16_t v, void *p) { (void) a, (void) v, (void) p; }
void     svga_writel(uint32_t a, uint32_t v, void *p) { (void) a, (void) v, (void) p; }

/* svga_out/svga_in keep only the index registers and MISC the tests use. */
void
svga_out(uint16_t addr, uint8_t val, void *priv)
{
    svga_t *svga = priv;
    switch (addr) {
        case 0x3c2:
            svga->miscout = val;
            break;
        case 0x3c4:
            svga->seqaddr = val;
            break;
        case 0x3ce:
            svga->gdcaddr = val;
            break;
        case 0x3d4:
            svga->crtcreg = val;
            break;
        default:
            break;
    }
}
uint8_t
svga_in(uint16_t addr, void *priv)
{
    const svga_t *svga = priv;
    switch (addr) {
        case 0x3c4:
            return svga->seqaddr;
        case 0x3ce:
            return svga->gdcaddr;
        case 0x3d4:
            return svga->crtcreg;
        case 0x3d5:
            return svga->crtc[svga->crtcreg];
        default:
            return 0xff;
    }
}

int
svga_init(const device_t *d, svga_t *svga, void *priv, int memsize, void (*rc)(svga_t *),
          uint8_t (*in)(uint16_t, void *), void (*out)(uint16_t, uint8_t, void *),
          void (*hc)(svga_t *, int), void (*ov)(svga_t *, int))
{
    static monitor_t monitor;
    (void) d, (void) in, (void) out;
    memset(svga, 0, sizeof(*svga));
    svga->priv             = priv;
    svga->local            = priv;
    svga->monitor          = &monitor;
    svga->vram_max         = (uint32_t) memsize;
    svga->vram_mask        = (uint32_t) memsize - 1u;
    svga->decode_mask      = (uint32_t) memsize - 1u;
    svga->vram             = calloc(1, (size_t) memsize);
    svga->changedvram      = calloc(1, ((size_t) memsize >> 12) + 16u);
    svga->recalctimings_ex = rc;
    svga->hwcursor_draw    = hc;
    svga->overlay_draw     = ov;
    return 0;
}
void svga_close(svga_t *svga) { free(svga->vram); free(svga->changedvram); }
void svga_recalctimings(svga_t *svga) { (void) svga; }

/* ---- Display output selection ---- */
static int output_selected;
int  video_set_override(int selected) { output_selected = selected; return 0; }
void svga_set_override(svga_t *svga, int val) { (void) svga, (void) val; }
void video_force_resize_set_monitor(uint8_t res, monitor_t *monitor) { (void) res, (void) monitor; }

/* ---- Configuration: the boards have none ---- */
int device_get_config_int(const char *name) { (void) name; return 0; }

#include "../../src/video/vid_cl54xx.c"
#include "pc98_wab_cirrus_stubs.h"

static gd54xx_t *
board(const device_t *dev)
{
    memset(io_slots, 0, sizeof(io_slots));
    pc98_gfx_mode_set(0);
    output_selected = 0;
    return pc98_cbus_init(dev);
}

/* MISC: colour addressing (CRTC at 3D4h) and display memory enabled. SR07
   bit 0 (extended mode) makes the windows banked linear VRAM. */
static void
enable_memory(gd54xx_t *gd, uint16_t ofs)
{
    io_out(0x42e0 + ofs, 0x03);
    gd->svga.seqregs[0x07] = 0x01;
    gd543x_recalc_mapping(gd);
}

static void
test_io_map(void)
{
    gd54xx_t *wab = board(&pc98_melco_wab_s_device);
    gd54xx_t *wsn;

    CHECK(wab->svga.crtc[0x27] == CIRRUS_ID_CLGD5426);
    CHECK(wab->vram_size == (1 << 20));
    CHECK(pc98_cbus_vga_port(wab, 0x40e0) == 0x3c0);
    CHECK(pc98_cbus_vga_port(wab, 0x4fe0) == 0x3cf);
    CHECK(pc98_cbus_vga_port(wab, 0x54e0) == 0x3d4);
    CHECK(pc98_cbus_vga_port(wab, 0x55e0) == 0x3d5);
    CHECK(pc98_cbus_vga_port(wab, 0x5ae0) == 0x3da);
    CHECK(pc98_cbus_vga_port(wab, 0x58e0) == 0x3b4);
    CHECK(pc98_cbus_vga_port(wab, 0x59e0) == 0x3b5);
    CHECK(pc98_cbus_vga_port(wab, 0x40e2) == 0);
    CHECK(io_slots[0x44e0].in && io_slots[0x46e8].in && io_slots[0x40e1].in);
    CHECK(!io_slots[0x59e1].in && !io_slots[0x42e1].in); /* WSN registers only */
    CHECK(io_in(0x40e1) == 0x7b && io_in(0x46e8) == 0x18);
    /* CR27 through the relocated CRTC ports, with colour addressing; a
       GD5426 shows it once SR06 unlocks the extensions. */
    io_out(0x42e0, 0x03);
    io_out(0x44e0, 0x06);
    io_out(0x45e0, 0x12);
    io_out(0x54e0, 0x27);
    CHECK(io_in(0x55e0) == CIRRUS_ID_CLGD5426);
    pc98_cbus_close(wab);

    wsn = board(&pc98_melco_wsn_a2f_device);
    CHECK(wsn->svga.crtc[0x27] == CIRRUS_ID_CLGD5434);
    CHECK(wsn->vram_size == (2 << 20));
    CHECK(wsn->pc98.io_ofs == 2);
    CHECK(pc98_cbus_vga_port(wsn, 0x40e2) == 0x3c0);
    CHECK(pc98_cbus_vga_port(wsn, 0x40e0) == 0);
    CHECK(!io_slots[0x44e0].in && io_slots[0x44e2].in);
    CHECK(io_in(0x40e3) == 0x7b);
    CHECK(io_in(0x59e3) == 0x0c);
    CHECK(io_in(0x5be3) == 0xff); /* bit 3 set: 2 MB */
    CHECK(io_in(0x51e1) == 0xff && io_in(0x51e3) == 0xc2);
    io_out(0x51e3, 0x5a);
    CHECK(io_in(0x51e3) == 0x5a && io_in(0x51e1) == 0xff);
    io_out(0x59e3, 0x00); /* read-only */
    CHECK(io_in(0x59e3) == 0x0c);
    io_out(0x42e2, 0x03);
    io_out(0x54e2, 0x28);
    CHECK(io_in(0x55e2) == 0x03); /* CR28 */
    pc98_cbus_close(wsn);

    wsn = board(&pc98_melco_wsn_a4f_device);
    CHECK(wsn->vram_size == (4 << 20) && io_in(0x5be3) == 0xf7);
    pc98_cbus_close(wsn);
}

static void
test_output_relay(void)
{
    gd54xx_t *wsn = board(&pc98_melco_wsn_a4f_device);

    /* 7Bh at reset with bit 0 set, but the board's output stays off. */
    CHECK(io_in(0x40e3) == 0x7b && !output_selected);
    io_out(0x40e3, 0x7b);
    CHECK(output_selected);
    io_out(0x40e3, 0x7a);
    CHECK(!output_selected && io_in(0x40e3) == 0x7a);
    io_out(0x40e3, 0x01);
    gd54xx_reset(wsn);
    CHECK(!output_selected && io_in(0x40e3) == 0x7b);
    pc98_cbus_close(wsn);
}

static void
test_windows(void)
{
    gd54xx_t *gd = board(&pc98_melco_wsn_a4f_device);
    svga_t   *svga = &gd->svga;

    /* MISC bit 1 clear at reset: nothing decoded yet. */
    CHECK(!gd->pc98.ext_window.enable && !gd->pc98.ext_mmio.enable && !gd->pc98.ext_window3.enable);
    enable_memory(gd, 2);
    CHECK(mapped(&gd->pc98.ext_window, 0xe0000, 0x8000));
    CHECK(mapped(&gd->pc98.ext_window_mirror, 0xfe0000, 0x8000));
    CHECK(mapped(&gd->pc98.ext_mmio, 0xf10000, 0x10000));
    CHECK(!gd->pc98.ext_window3.enable && !svga->mapping.enable);

    /* 42E1h bits 4-3 open F00000h; SR07 bits 7-4 also select a megabyte. */
    io_out(0x42e3, 0x18);
    CHECK(mapped(&gd->pc98.ext_window3, 0xf00000, 0x10000));
    io_out(0x42e3, 0x00);
    CHECK(!gd->pc98.ext_window3.enable);
    svga->seqregs[0x07] = 0xe1;
    gd543x_recalc_mapping(gd);
    CHECK(mapped(&gd->pc98.ext_window3, 0xe00000, 0x10000));
    svga->gdcreg[0x0b] = 0x20; /* 16 KB granularity ignores SR07 bit 4 */
    svga->seqregs[0x07] = 0xf1;
    gd543x_recalc_mapping(gd);
    CHECK(mapped(&gd->pc98.ext_window3, 0xe00000, 0x10000));
    svga->gdcreg[0x0b] = 0x00;
    gd543x_recalc_mapping(gd);
    CHECK(mapped(&gd->pc98.ext_window3, 0xf00000, 0x10000));

    /* 16-colour mode gives E0000h back to the fourth plane; 256-colour
       mode also gives up the F00000h area. */
    pc98_gfx_mode_set(PC98_GFX_16COLOR);
    CHECK(!gd->pc98.ext_window.enable && !gd->pc98.ext_window_mirror.enable);
    CHECK(gd->pc98.ext_window3.enable && gd->pc98.ext_mmio.enable);
    pc98_gfx_mode_set(PC98_GFX_16COLOR | PC98_GFX_256COLOR);
    CHECK(!gd->pc98.ext_window.enable && !gd->pc98.ext_window3.enable && !gd->pc98.ext_mmio.enable);
    pc98_gfx_mode_set(0);
    CHECK(gd->pc98.ext_window.enable && gd->pc98.ext_window3.enable && gd->pc98.ext_mmio.enable);

    /* 46E8h bit 3 disables all of the board's memory. */
    io_out(0x46e8, 0x10);
    CHECK(!gd->pc98.ext_window.enable && !gd->pc98.ext_window3.enable && !gd->pc98.ext_mmio.enable);
    io_out(0x46e8, 0x18);
    CHECK(gd->pc98.ext_window.enable);

    /* Single bank: the 32 KB window is contiguous from GR09. */
    svga->gdcreg[0x09] = 0x10; /* 64 KB at 4 KB granularity */
    gd54xx_recalc_banking(gd);
    pc98_cbus_window_writeb(0xe0000, 0x11, gd);
    pc98_cbus_window_writeb(0xe4000, 0x22, gd);
    pc98_cbus_window_writew(0xe7ffe, 0x4433, gd);
    CHECK(svga->vram[0x10000] == 0x11 && svga->vram[0x14000] == 0x22);
    CHECK(svga->vram[0x17ffe] == 0x33 && svga->vram[0x17fff] == 0x44);
    CHECK(pc98_cbus_window_readb(0xfe4000, gd) == 0x22); /* mirror */

    /* Dual banking: GR09 for the lower 16 KB, GR0A for the upper. */
    svga->gdcreg[0x0b] = CIRRUS_BANKING_DUAL;
    svga->gdcreg[0x0a] = 0x40;
    gd54xx_recalc_banking(gd);
    pc98_cbus_window_writeb(0xe3fff, 0x55, gd);
    pc98_cbus_window_writeb(0xe4000, 0x66, gd);
    pc98_cbus_window_writeb(0xe7fff, 0x77, gd);
    CHECK(svga->vram[0x13fff] == 0x55);
    CHECK(svga->vram[0x40000] == 0x66 && svga->vram[0x43fff] == 0x77);
    CHECK(pc98_cbus_window_readw(0xe3fff, gd) == 0x6655);

    /* The 64 KB F00000h window splits at 8000h, as on the chip. */
    pc98_cbus_window3_writeb(0xf07fff, 0x88, gd);
    pc98_cbus_window3_writeb(0xf08000, 0x99, gd);
    CHECK(svga->vram[0x17fff] == 0x88 && svga->vram[0x40000] == 0x99);
    CHECK(pc98_cbus_window3_readb(0xf08000, gd) == 0x99);

    /* MMIO: VGA ports by address below F18000h, BitBLT registers above. */
    io_out(0x54e2, 0x27);
    CHECK(pc98_cbus_mmio_readb(0xf103d5, gd) == CIRRUS_ID_CLGD5434);
    CHECK(pc98_cbus_mmio_readb(0xf10100, gd) == 0xff);
    pc98_cbus_mmio_writeb(0xf18000, 0x5a, gd);
    CHECK((gd->blt.bg_col & 0xff) == 0x5a && pc98_cbus_mmio_readb(0xf18000, gd) == 0x5a);
    CHECK(pc98_cbus_mmio_readb(0xf10000, gd) == 0xff);
    CHECK(pc98_cbus_mmio_readb(0xf18100, gd) == 0xff);
    pc98_cbus_close(gd);
}

static void
test_iodata(void)
{
    gd54xx_t *gd = board(&pc98_iodata_ga98nb2_device);
    svga_t   *svga = &gd->svga;

    CHECK(svga->crtc[0x27] == CIRRUS_ID_CLGD5434 && gd->vram_size == (2 << 20));
    CHECK(gd->pc98.io_ofs == 0 && !io_slots[0x59e1].in && !io_slots[0x42e1].in);
    CHECK(io_in(0x40e1) == 0xc2 && io_in(0x46e8) == 0x10);

    /* Windows 95 ALP98.DRV checks SR06 after a single OUT DX, AX. */
    CHECK(io_slots[0x44e0].outw && io_slots[0x4ee0].outw && io_slots[0x54e0].outw && io_slots[0x58e0].outw);
    CHECK(!io_slots[0x40e1].outw && !io_slots[0x46e8].outw);
    if (io_slots[0x44e0].outw)
        io_slots[0x44e0].outw(0x44e0, 0x1206, io_slots[0x44e0].priv);
    CHECK(io_in(0x45e0) == 0x12);

    /* 46E8h bit 3 is clear at reset; the F00000h window is always open. */
    enable_memory(gd, 0);
    CHECK(!gd->pc98.ext_window.enable && !gd->pc98.ext_window3.enable);
    io_out(0x46e8, 0x18);
    CHECK(mapped(&gd->pc98.ext_window, 0xe0000, 0x8000));
    CHECK(mapped(&gd->pc98.ext_window3, 0xf00000, 0x10000));

    svga->vram[0x0123] = 0x42;
    CHECK(pc98_cbus_window_readb(0xe0123, gd) == 0x42);
    CHECK(pc98_cbus_window3_readb(0xf00123, gd) == 0x42);
    io_out(0x40e1, 0xc0); /* bit 1 clear: reads return FFh, writes still land */
    CHECK(pc98_cbus_window_readb(0xe0123, gd) == 0xff);
    CHECK(pc98_cbus_window3_readb(0xf00123, gd) == 0xff);
    pc98_cbus_window_writeb(0xe0124, 0x43, gd);
    CHECK(svga->vram[0x0124] == 0x43);
    io_out(0x40e1, 0xc2);

    /* F10000h: VGA ports below F18000h and the BitBLT registers from it,
       as on the MELCO boards. */
    io_out(0x54e0, 0x27);
    CHECK(pc98_cbus_mmio_readb(0xf103d5, gd) == CIRRUS_ID_CLGD5434);
    pc98_cbus_mmio_writeb(0xf18000, 0x12, gd);
    CHECK((gd->blt.bg_col & 0xff) == 0x12 && pc98_cbus_mmio_readb(0xf18000, gd) == 0x12);
    CHECK(pc98_cbus_mmio_readb(0xf10000, gd) == 0xff);
    CHECK(pc98_cbus_mmio_readb(0xf18100, gd) == 0xff);

    /* Single bank: the upper 16 KB of the E0000h window are the BitBLT
       registers, at the offset within the 4 KB page. */
    svga->gdcreg[0x0b] = 0x00;
    svga->gdcreg[0x09] = 0x00;
    gd54xx_recalc_banking(gd);
    svga->vram[0x4000] = 0x99;
    pc98_cbus_window_writeb(0xe4000, 0x34, gd);
    CHECK((gd->blt.bg_col & 0xff) == 0x34 && svga->vram[0x4000] == 0x99);
    CHECK(pc98_cbus_window_readb(0xe4000, gd) == 0x34);
    CHECK(pc98_cbus_window_readb(0xe7000, gd) == 0x34);  /* page offset 000h */
    CHECK(pc98_cbus_window_readb(0xfe5000, gd) == 0x34); /* and in the mirror */
    CHECK(pc98_cbus_window_readb(0xe4100, gd) == 0xff);  /* past FFh */
    CHECK(pc98_cbus_window_readw(0xe4000, gd) == ((gd->blt.bg_col & 0xffff)));
    gd->blt.status |= CIRRUS_BLT_BUSY;
    pc98_cbus_window_writeb(0xe4000, 0x56, gd);
    CHECK((gd->blt.bg_col & 0xff) == 0x34); /* ignored during a BitBLT */
    gd->blt.status &= ~CIRRUS_BLT_BUSY;
    io_out(0x40e1, 0xc0);
    CHECK(pc98_cbus_window_readb(0xe4000, gd) == 0xff);
    io_out(0x40e1, 0xc2);
    CHECK(pc98_cbus_window_readb(0xe3fff, gd) == svga->vram[0x3fff]);

    /* Dual banking: the upper 16 KB are VRAM again, through GR0A. */
    svga->gdcreg[0x0b] = CIRRUS_BANKING_DUAL;
    svga->gdcreg[0x0a] = 0x20;
    gd54xx_recalc_banking(gd);
    pc98_cbus_window_writeb(0xe4000, 0x78, gd);
    CHECK(svga->vram[0x20000] == 0x78 && (gd->blt.bg_col & 0xff) == 0x34);
    CHECK(pc98_cbus_window_readb(0xe4000, gd) == 0x78);
    pc98_cbus_close(gd);
}

int
main(void)
{
    test_io_map();
    test_output_relay();
    test_windows();
    test_iodata();
    printf("PC-98 C-bus GD54xx boards: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
