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

#include "../pc98_video_bus.h"

void mem_mapping_set_base_ignore(mem_mapping_t *m, uint32_t b) { (void) m, (void) b; }
void mem_debug_add(uint8_t (*rb)(uint32_t, void *), void (*wb)(uint32_t, uint8_t, void *), mem_debug_ptr_t dp) { (void) rb, (void) wb, (void) dp; }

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

static svga_t *test_svga;

int
svga_init(const device_t *d, svga_t *svga, void *priv, int memsize, void (*rc)(svga_t *),
          uint8_t (*in)(uint16_t, void *), void (*out)(uint16_t, uint8_t, void *),
          void (*hc)(svga_t *, int), void (*ov)(svga_t *, int))
{
    static monitor_t monitor;
    (void) d, (void) in, (void) out;
    test_svga = svga;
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
void
svga_close(svga_t *svga)
{
    free(svga->vram);
    free(svga->changedvram);
    test_svga = NULL;
}
void svga_recalctimings(svga_t *svga) { (void) svga; }

/* ---- Display output selection ---- */
static int output_selected;
int  video_set_override(int selected) { output_selected = selected; return 0; }
void svga_set_override(svga_t *svga, int val) { (void) svga, (void) val; }
void video_force_resize_set_monitor(uint8_t res, monitor_t *monitor) { (void) res, (void) monitor; }

/* ---- Configuration ---- */
static int         test_memory_mb;
static const char *test_model;

const char *
device_get_config_string(const char *name)
{
    return !strcmp(name, "model") ? test_model : "";
}

void
device_set_config_string(const char *name, const char *value)
{
    if (!strcmp(name, "model"))
        test_model = value;
}

int
device_get_config_int(const char *name)
{
    return (name && !strcmp(name, "memory")) ? test_memory_mb : 0;
}

#include "../../src/video/vid_cl54xx.c"
#include "pc98_wab_cirrus_stubs.h"

static void
test_model_selection(void)
{
    CHECK(pc98_wab_get_model("")->device == &pc98_wab_b3_device);
    CHECK(pc98_wab_get_model("unknown")->device == &pc98_wab_b3_device);
    CHECK(pc98_wab_get_model("1")->device == &pc98_wab_b_device);
    CHECK(pc98_wab_get_model("9")->device == &pc98_melco_wsn_v2_device);
    CHECK(pc98_wab_get_model("10")->device == &pc98_melco_wsn_v4_device);
    CHECK(pc98_wab_get_model("11")->device == &pc98_iodata_ga1280a_device);

    for (const pc98_wab_model_t *model = pc98_wab_models; model->device; model++)
        CHECK(pc98_wab_get_model(model->device->internal_name) == model);

    video_bus_reset();
    test_model = "8";
    void *wab = pc98_wab_device.init(&pc98_wab_device);
    CHECK(wab != NULL);
    CHECK(!strcmp(test_model, "pc98_iodata_ga98nb4"));
    CHECK(pc98_wab_get_model(test_model)->device == &pc98_iodata_ga98nb4_device);
    if (wab)
        pc98_wab_device.close(wab);
}

static gd54xx_t *
open_board(const device_t *dev, unsigned vram_mb)
{
    video_bus_reset();
    pc98_gfx_mode_set(0);
    output_selected = 0;
    gd54xx_t *gd = dev->init(dev);
    if (!gd || !test_svga)
        abort();
    CHECK(test_svga->vram_max == (vram_mb << 20));
    return gd;
}

/* MISC: colour addressing (CRTC at 3D4h) and display memory enabled. SR07
   bit 0 (extended mode) makes the windows banked linear VRAM. */
static void
enable_memory(uint16_t ofs)
{
    io_out(0x42e0 + ofs, 0x03);
    io_outw(0x44e0 + ofs, 0x1206); /* Unlock extended registers. */
    io_outw(0x44e0 + ofs, 0x0107);
}

static void
test_io_map(void)
{
    gd54xx_t *wab = open_board(&pc98_melco_wab_s_device, 1);
    gd54xx_t *wsn;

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
    pc98_melco_wab_s_device.close(wab);

    wsn = open_board(&pc98_melco_wsn_a2f_device, 2);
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
    io_out(0x54e2, 0x27);
    CHECK(io_in(0x55e2) == CIRRUS_ID_CLGD5434);
    io_out(0x54e2, 0x28);
    CHECK(io_in(0x55e2) == 0x03); /* CR28 */
    pc98_melco_wsn_a2f_device.close(wsn);

    wsn = open_board(&pc98_melco_wsn_a4f_device, 4);
    CHECK(io_in(0x5be3) == 0xf7);
    pc98_melco_wsn_a4f_device.close(wsn);
}

static void
test_output_relay(void)
{
    gd54xx_t *wsn = open_board(&pc98_melco_wsn_a4f_device, 4);

    /* 7Bh at reset with bit 0 set, but the board's output stays off. */
    CHECK(io_in(0x40e3) == 0x7b && !output_selected);
    io_out(0x40e3, 0x7b);
    CHECK(output_selected);
    io_out(0x40e3, 0x7a);
    CHECK(!output_selected && io_in(0x40e3) == 0x7a);
    io_out(0x40e3, 0x01);
    pc98_melco_wsn_a4f_device.reset(wsn);
    CHECK(!output_selected && io_in(0x40e3) == 0x7b);
    pc98_melco_wsn_a4f_device.close(wsn);
}

static void
test_windows(void)
{
    gd54xx_t      *gd   = open_board(&pc98_melco_wsn_a4f_device, 4);
    const uint8_t *vram = test_svga->vram;

    /* MISC bit 1 clear at reset: nothing decoded yet. */
    CHECK(!mapping_at(0xe0000) && !mapping_at(0xf10000) && !mapping_at(0xf00000));
    enable_memory(2);
    CHECK(mapped(0xe0000, 0x8000));
    CHECK(mapped(0xfe0000, 0x8000));
    CHECK(mapped(0xf10000, 0x10000));
    CHECK(!mapping_at(0xf00000) && !mapping_at(0xa0000));

    /* 42E1h bits 4-3 open F00000h; SR07 bits 7-4 also select a megabyte. */
    io_out(0x42e3, 0x18);
    CHECK(mapped(0xf00000, 0x10000));
    io_out(0x42e3, 0x00);
    CHECK(!mapping_at(0xf00000));
    io_outw(0x44e2, 0xe107);
    CHECK(mapped(0xe00000, 0x10000));
    io_outw(0x4ee2, 0x200b); /* 16 KB granularity ignores SR07 bit 4 */
    io_outw(0x44e2, 0xf107);
    CHECK(mapped(0xe00000, 0x10000));
    io_outw(0x4ee2, 0x000b);
    io_outw(0x44e2, 0xf107);
    CHECK(mapped(0xf00000, 0x10000));

    /* 16-colour mode gives E0000h back to the fourth plane; 256-colour
       mode also gives up the F00000h area. */
    pc98_gfx_mode_set(PC98_GFX_16COLOR);
    CHECK(!mapping_at(0xe0000) && !mapping_at(0xfe0000));
    CHECK(mapping_at(0xf00000) && mapping_at(0xf10000));
    pc98_gfx_mode_set(PC98_GFX_16COLOR | PC98_GFX_256COLOR);
    CHECK(!mapping_at(0xe0000) && !mapping_at(0xf00000) && !mapping_at(0xf10000));
    pc98_gfx_mode_set(0);
    CHECK(mapping_at(0xe0000) && mapping_at(0xf00000) && mapping_at(0xf10000));

    /* 46E8h bit 3 disables all of the board's memory. */
    io_out(0x46e8, 0x10);
    CHECK(!mapping_at(0xe0000) && !mapping_at(0xf00000) && !mapping_at(0xf10000));
    io_out(0x46e8, 0x18);
    CHECK(mapping_at(0xe0000));

    /* Single bank: the 32 KB window is contiguous from GR09. */
    io_outw(0x4ee2, 0x1009); /* 64 KB at 4 KB granularity */
    bus_writeb(0xe0000, 0x11);
    bus_writeb(0xe4000, 0x22);
    bus_writew(0xe7ffe, 0x4433);
    CHECK(vram[0x10000] == 0x11 && vram[0x14000] == 0x22);
    CHECK(vram[0x17ffe] == 0x33 && vram[0x17fff] == 0x44);
    CHECK(bus_readb(0xfe4000) == 0x22); /* mirror */

    /* Dual banking: GR09 for the lower 16 KB, GR0A for the upper. */
    io_outw(0x4ee2, 0x010b);
    io_outw(0x4ee2, 0x400a);
    bus_writeb(0xe3fff, 0x55);
    bus_writeb(0xe4000, 0x66);
    bus_writeb(0xe7fff, 0x77);
    CHECK(vram[0x13fff] == 0x55);
    CHECK(vram[0x40000] == 0x66 && vram[0x43fff] == 0x77);
    CHECK(bus_readw(0xe3fff) == 0x6655);

    /* The 64 KB F00000h window splits at 8000h, as on the chip. */
    bus_writeb(0xf07fff, 0x88);
    bus_writeb(0xf08000, 0x99);
    CHECK(vram[0x17fff] == 0x88 && vram[0x40000] == 0x99);
    CHECK(bus_readb(0xf08000) == 0x99);

    /* MMIO: VGA ports by address below F18000h, BitBLT registers above. */
    io_out(0x54e2, 0x27);
    CHECK(bus_readb(0xf103d5) == CIRRUS_ID_CLGD5434);
    CHECK(bus_readb(0xf10100) == 0xff);
    bus_writeb(0xf18000, 0x5a);
    CHECK(bus_readb(0xf18000) == 0x5a);
    CHECK(bus_readb(0xf10000) == 0xff);
    CHECK(bus_readb(0xf18100) == 0xff);
    pc98_melco_wsn_a4f_device.close(gd);
}

static void
test_iodata(void)
{
    gd54xx_t      *gd   = open_board(&pc98_iodata_ga98nb2_device, 2);
    const uint8_t *vram = test_svga->vram;

    CHECK(io_slots[0x44e0].in && !io_slots[0x59e1].in && !io_slots[0x42e1].in);
    CHECK(io_in(0x40e1) == 0xc2 && io_in(0x46e8) == 0x10);

    /* Windows 95 ALP98.DRV checks SR06 after a single OUT DX, AX. */
    CHECK(io_slots[0x44e0].outw && io_slots[0x4ee0].outw && io_slots[0x54e0].outw && io_slots[0x58e0].outw);
    CHECK(!io_slots[0x40e1].outw && !io_slots[0x46e8].outw);
    io_outw(0x44e0, 0x1206);
    CHECK(io_in(0x45e0) == 0x12);

    /* 46E8h bit 3 is clear at reset; the F00000h window is always open. */
    enable_memory(0);
    CHECK(!mapping_at(0xe0000) && !mapping_at(0xf00000));
    io_out(0x46e8, 0x18);
    CHECK(mapped(0xe0000, 0x8000));
    CHECK(mapped(0xf00000, 0x10000));

    bus_writeb(0xf00123, 0x42);
    CHECK(bus_readb(0xe0123) == 0x42);
    CHECK(bus_readb(0xf00123) == 0x42);
    io_out(0x40e1, 0xc0); /* bit 1 clear: reads return FFh, writes still land */
    CHECK(bus_readb(0xe0123) == 0xff);
    CHECK(bus_readb(0xf00123) == 0xff);
    bus_writeb(0xe0124, 0x43);
    io_out(0x40e1, 0xc2);
    CHECK(bus_readb(0xf00124) == 0x43);

    /* F10000h: VGA ports below F18000h and the BitBLT registers from it,
       as on the MELCO boards. */
    io_out(0x54e0, 0x27);
    CHECK(bus_readb(0xf103d5) == CIRRUS_ID_CLGD5434);
    bus_writeb(0xf18000, 0x12);
    CHECK(bus_readb(0xf18000) == 0x12);
    CHECK(bus_readb(0xf10000) == 0xff);
    CHECK(bus_readb(0xf18100) == 0xff);

    /* Single bank: the upper 16 KB of the E0000h window are the BitBLT
       registers, at the offset within the 4 KB page. */
    io_outw(0x4ee0, 0x000b);
    io_outw(0x4ee0, 0x0009);
    bus_writeb(0xf04000, 0x99);
    bus_writeb(0xe4000, 0x34);
    CHECK(bus_readb(0xf18000) == 0x34 && bus_readb(0xf04000) == 0x99);
    CHECK(bus_readb(0xe4000) == 0x34);
    CHECK(bus_readb(0xe7000) == 0x34);  /* page offset 000h */
    CHECK(bus_readb(0xfe5000) == 0x34); /* and in the mirror */
    CHECK(bus_readb(0xe4100) == 0xff);  /* past FFh */
    CHECK(bus_readw(0xe4000) == bus_readw(0xf18000));
    gd->blt.status |= CIRRUS_BLT_BUSY;
    bus_writeb(0xe4000, 0x56);
    CHECK(bus_readb(0xf18000) == 0x34); /* ignored during a BitBLT */
    gd->blt.status &= ~CIRRUS_BLT_BUSY;
    io_out(0x40e1, 0xc0);
    CHECK(bus_readb(0xe4000) == 0xff);
    io_out(0x40e1, 0xc2);
    CHECK(bus_readb(0xe3fff) == bus_readb(0xf03fff));

    /* Dual banking: the upper 16 KB are VRAM again, through GR0A. */
    io_outw(0x4ee0, 0x010b);
    io_outw(0x4ee0, 0x200a);
    bus_writeb(0xe4000, 0x78);
    CHECK(vram[0x20000] == 0x78 && bus_readb(0xf18000) == 0x34);
    CHECK(bus_readb(0xe4000) == 0x78);
    pc98_iodata_ga98nb2_device.close(gd);
}

static void
test_onboard_gd5430_linear_mmio(void)
{
    test_memory_mb = 1;
    gd54xx_t      *gd   = open_board(&pc98_gd5430_onboard_device, 1);
    const uint8_t *vram = test_svga->vram;

    io_out(0x0ca2, 0x03); /* MISC: colour addressing + memory enable */
    io_out(0x0faa, 0x02);
    io_out(0x0fab, 0xf0); /* 4 MB linear aperture at F0000000h */
    CHECK(mapped(0xf0000000u, 0x400000u));
    io_out(0x0fab, 0x00); /* Without it there is no aperture. */
    CHECK(!mapped(0xf0000000u, 0x400000u));
    io_out(0x0fab, 0xf0);

    io_out(0x0ca4, 0x06);
    io_out(0x0ca5, 0x12);
    io_out(0x0ca4, 0x17); /* SR17 bits 5-3: on the local bus. */
    CHECK(((io_in(0x0ca5) >> 3) & 7) == CL_GD543X_SYSTEM_BUS_VESA);
    io_out(0x0ca4, 0x07);
    io_out(0x0ca5, 0x13); /* SVGA 16-bpp */
    io_out(0x0ca4, 0x17);
    io_out(0x0ca5, 0x64); /* CIRRUS_MMIO_ENABLE | CIRRUS_MMIO_USE_PCIADDR */

    /* End of 1 MB VRAM must behave as VRAM, not MMIO. */
    gd->blt.status = 0x00;
    bus_writeb(0xf00fff00u, 0x5a);
    bus_writew(0xf00fff08u, 0x1234);
    bus_writel(0xf00fff40u, 0xdeadbeefu);
    CHECK(bus_readb(0xf00fff00u) == 0x5a && vram[0x0fff00] == 0x5a);
    CHECK(bus_readw(0xf00fff08u) == 0x1234);
    CHECK(bus_readl(0xf00fff40u) == 0xdeadbeefu);
    CHECK(gd->blt.bg_col == 0 && gd->blt.width == 0 && gd->blt.status == 0);

    /* Top 256 bytes of the 4 MB aperture decode the BitBLT MMIO registers. */
    bus_writeb(0xf03fff00u, 0xaa);
    bus_writew(0xf03fff08u, 0x0007);
    bus_writel(0xf03fff04u, 0x0000beefu);
    CHECK(bus_readb(0xf03fff00u) == 0xaa && gd->blt.bg_col == 0xaa);
    CHECK(bus_readw(0xf03fff08u) == 0x0007 && gd->blt.width == 0x0007);
    CHECK((bus_readl(0xf03fff04u) & 0xffffu) == 0xbeefu && gd->blt.fg_col == 0xbeefu);

    /* Trigger a 16-bpp color-expanding pattern fill through F03FFF40h. */
    test_svga->vram[0x1000] = 0xf0;
    bus_writew(0xf03fff08u, 0x000f); /* 8 pixels (16 bytes) - 1 */
    bus_writew(0xf03fff0au, 0x0000); /* height = 1 */
    bus_writew(0xf03fff0cu, 0x0010); /* dst pitch */
    bus_writel(0xf03fff10u, 0x0000); /* dst addr = 0 */
    bus_writel(0xf03fff14u, 0x1000); /* src pattern addr */
    bus_writeb(0xf03fff18u, 0xd0);   /* pattern copy | color expand | 16-bpp */
    bus_writeb(0xf03fff1au, 0x0d);   /* SRCCOPY */
    bus_writeb(0xf03fff40u, 0x02);   /* start */
    CHECK(vram[0] == 0xef && vram[1] == 0xbe);
    CHECK(vram[6] == 0xef && vram[7] == 0xbe);
    CHECK(vram[8] == 0xaa && vram[9] == 0x00);
    CHECK(vram[14] == 0xaa && vram[15] == 0x00);

    /* With SR17[6] clear, F03FFF00h no longer decodes MMIO. */
    io_out(0x0ca4, 0x17);
    io_out(0x0ca5, 0x04);
    bus_writeb(0xf03fff00u, 0x33);
    CHECK(gd->blt.bg_col == 0xaa);

    pc98_gd5430_onboard_device.close(gd);
    test_memory_mb = 0;
}

int
main(void)
{
    test_model_selection();
    test_io_map();
    test_output_relay();
    test_windows();
    test_iodata();
    test_onboard_gd5430_linear_mmio();
    printf("PC-98 C-bus GD54xx boards: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
