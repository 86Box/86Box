/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/86box.h>
#include <86box/plat_unused.h>
#include <86box/bswap.h>
#include <86box/device.h>
#include <86box/i2c.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/rom.h>
#include <86box/timer.h>
#include <86box/video.h>
#include <86box/vid_ddc.h>
#include <86box/vid_svga.h>
#include <86box/vid_vga.h>

#include "../86box_settings.h"
#include "rdv2x/seed_rom.h"
#ifdef RDV2X_THREADED_PIXELS
#    include "../v2x00/src/graphics/software_pixel_worker.h"
#endif

#define VERITE_ROM "roms/video/verite/phx49.rom"
#define CT6240_ROM "roms/video/creative_ct6240/ct6240-cgl-rev3.rom"
#define CT6240_BOOTSTRAP_OFFSET 0x10000u
#define ROM_SIZE   0x8000
#define BAR_SIZE   0x1000000
#define TICK_US    50
#define RISC_MHZ   25
#define MODE_VESA            0x01
#define MODE_VGA             0x02
#define CRTC_CTL_DDC_DRIVE   0x20
#define CRTC_CTL_DDC_SCL     0x40
#define CRTC_CTL_DDC_SDA     0x80
#define CRTC_CTL_VSYNC       0x400
#define CRTC_CTL_VIDEO       0x1000
#define CRTC_CTL_STEREO      0x2000
#define CRTC_CTL_DISPLAYED   0x4000
#define CRTC_CTL_BGR         0x8000
#define CRTC_CTL_EVEN_FRAME  0x10000
#define CRTC_CTL_LINE_DOUBLE 0x20000
#define CRTC_CTL_SWITCHED    0x40000
#define CRTC_CTL_FRAME_FLAGS (CRTC_CTL_DISPLAYED | CRTC_CTL_EVEN_FRAME | CRTC_CTL_SWITCHED)
#define CRTC_TEST_VBLANK     0x40000
#define CRTC_TEST_NOT_VBLANK 0x10000
#define CRTC_TEST_LATENCY    0x1f
#define PLL_VGA_CLOCK 0x40000
#define PLL_WORD_MASK 0xfffff
#define PLL_REF_HZ    14318180.0

enum {
    VERITE_CREATIVE_CT6240 = 1,
};

enum {
    CRTC_TEST   = 0x80,
    CRTC_CTL    = 0x84,
    CRTC_HORZ   = 0x88,
    CRTC_VERT   = 0x8c,
    FRAME_BASE_B = 0x90,
    FRAME_BASE_A = 0x94,
    CRTC_OFFSET = 0x98,
    CRTC_STATUS = 0x9c,
    DRAM_CTL    = 0xa0,
    RAMDAC      = 0xb0,
    PLL_DEVICE  = 0xc0
};

typedef struct {
    vga_t         vga;
    rom_t         bios;
    mem_mapping_t linear;
    mem_mapping_t banked;
    pc_timer_t    timer;
    rdv_board_bus board;
    uint32_t      seeds[RDV_SEED_ROM_WORDS];
    uint32_t      fifo_partial, fifo_partial_mask;
    unsigned      tick_cycles;
    uint64_t      engine_sclk_debt;
    bool          board_fault_reported;
    void         *ramdac;
    void         *ddc_bus;
    void         *ddc_monitor;
    uint8_t       ddc1_edid[128];
    unsigned      ddc1_bit;
    int           ddc2_active;
    uint8_t       regs[256];
    uint8_t       vga_enable, vga_ext_index, vga_bandwidth, vga_trap_control;
    uint8_t       pci_slot, irq_state, irq_line, irq_asserted, command;
    uint8_t       pci_revision;
    bool          vga_bar_mirrors;
    uint8_t       bar_hi, io_hi, io_installed, pci_control, dac_command0;
    uint32_t      rom_bar, bank, frame_base_b, frame[2], pitch[2];
    unsigned      scanout_offset;
    int           native_bpp;
    uint32_t      frame_flags;
    uint32_t      crtc_horz_readback;
    uint32_t      pll_shift;
    double        pixel_clock_hz;
    uint32_t     *word_colors; /* 16-bit scanout word to output colour */
    uint32_t      word_colors_key;
    int           word_colors_valid;
    uint32_t      lfb_ops;
    uint8_t       lfb_read_synced;
} verite_t;

static const uint16_t dac_ports[] = { 0x3c8, 0x3c9, 0x3c6, 0x3c7 };

static const video_timings_t verite_timing = { VIDEO_PCI, 2, 2, 1, 20, 20, 21 };

static uint32_t
verite_reg(const verite_t *v, uint8_t reg)
{
    return v->regs[reg] | ((uint32_t) v->regs[reg + 1] << 8) | ((uint32_t) v->regs[reg + 2] << 16) | ((uint32_t) v->regs[reg + 3] << 24);
}

/* Builds the map from a 16-bit scanout word to the RAMDAC's output colour.
   Palette and format changes mark it stale. */
static const uint32_t *
verite_word_colors(verite_t *v, uint32_t ctl)
{
    svga_t  *svga       = &v->vga.svga;
    int      rgb565     = bt48x_rgb565(v->ramdac);
    int      contiguous = bt48x_clut_contiguous(v->ramdac);
    int      bgr        = !!(ctl & CRTC_CTL_BGR);
    uint32_t key        = v->native_bpp | (rgb565 << 8) | (contiguous << 9) | (svga->lut_map << 10) | (bgr << 11)
                   | (svga->ramdac_type << 12);

    if (v->word_colors_valid && v->word_colors_key == key)
        return v->word_colors;

    /* The CRTC's 1555 format holds 5:5:5 colour with bit 15 unused, whatever
       layout the RAMDAC is in. The 16-bit format passes words through in the
       RAMDAC's RGB layout. */
    int             src565 = v->native_bpp == 16 && rgb565;
    const uint32_t *colors = src565 ? video_16to32 : video_15to32;
    /* The Bt485 routes the 5/6-bit components to either end of the palette
       address, filling the unused bits with zero. 1555 pixels reach a 5:6:5
       RAMDAC with their 5-bit green in the low bits of its 6-bit field;
       Scorched Planet's identity palette puts the green ramp there. */
    unsigned green_shift      = src565 ? 2 : 3;
    unsigned rb_address_shift = contiguous ? 0 : 3;
    unsigned g_address_shift  = contiguous ? 0 : (rgb565 ? 2 : 3);

    for (uint32_t c = 0; c < 65536; c++) {
        uint32_t p = colors[c];
        if (bgr)
            p = makecol32(getcolb(p), getcolg(p), getcolr(p));
        if (svga->lut_map) {
            unsigned r = (getcolr(p) >> 3) << rb_address_shift;
            unsigned g = (getcolg(p) >> green_shift) << g_address_shift;
            unsigned b = (getcolb(p) >> 3) << rb_address_shift;
            p          = svga_lookup_lut_ram(svga, makecol32(r, g, b));
        }
        v->word_colors[c] = p;
    }
    v->word_colors_key   = key;
    v->word_colors_valid = 1;
    return v->word_colors;
}

static void
verite_render(svga_t *svga)
{
    verite_t *v = svga->priv;
    int       y = svga->displine + svga->y_add;
    if (y < 0 || y >= 2048 || !svga->monitor->target_buffer)
        return;

    uint32_t       ctl   = verite_reg(v, CRTC_CTL);
    /* Stereoscopic scanout uses A on even frames and B on odd frames. */
    unsigned       eye   = (ctl & CRTC_CTL_STEREO) && !(v->frame_flags & CRTC_CTL_EVEN_FRAME);
    unsigned       row   = svga->displine >> !!(ctl & CRTC_CTL_LINE_DOUBLE);
    uint32_t      *pixel = &svga->monitor->target_buffer->line[y][svga->x_add];
    uint32_t       mask  = svga->vram_mask;
    uint32_t       addr  = (v->frame[eye] + v->pitch[eye] * row) & mask;
    const uint8_t *ram   = svga->vram;
    int            width = svga->hdisp / svga->dots_per_clock;

    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    if (v->native_bpp == 15 || v->native_bpp == 16) {
        const uint32_t *colors = verite_word_colors(v, ctl);
        if ((uint64_t) addr + (uint64_t) width * 2u <= (uint64_t) mask + 1u) {
            const uint8_t *src = ram + addr;
            for (int x = 0; x < width; x++, src += 2)
                pixel[x] = colors[((uint32_t) src[0] << 8) | src[1]];
        } else {
            for (int x = 0; x < width; x++, addr += 2) {
                uint32_t a = addr & mask;
                pixel[x] = colors[(ram[a] << 8) | ram[(a + 1) & mask]];
            }
        }
    } else if (v->native_bpp == 8) {
        const uint8_t dac_mask = svga->dac_mask;
        if ((uint64_t) addr + (uint64_t) width <= (uint64_t) mask + 1u) {
            const uint8_t *src = ram + addr;
            for (int x = 0; x < width; x++)
                pixel[x] = svga->map8[src[x] & dac_mask];
        } else {
            for (int x = 0; x < width; x++, addr++)
                pixel[x] = svga->map8[ram[addr & mask] & dac_mask];
        }
    } else {
        const int bgr = !!(ctl & CRTC_CTL_BGR);
        const int lut = !!svga->lut_map;
        if ((uint64_t) addr + (uint64_t) width * 4u <= (uint64_t) mask + 1u) {
            const uint8_t *src = ram + addr;
            for (int x = 0; x < width; x++, src += 4) {
                uint32_t p = ((uint32_t) src[1] << 16) | ((uint32_t) src[2] << 8) | src[3];
                if (bgr)
                    p = makecol32(getcolb(p), getcolg(p), getcolr(p));
                pixel[x] = lut ? svga_lookup_lut_ram(svga, p) : p;
            }
        } else {
            for (int x = 0; x < width; x++, addr += 4) {
                uint32_t a = addr & mask;
                uint32_t p = ((uint32_t) ram[(a + 1) & mask] << 16)
                           | ((uint32_t) ram[(a + 2) & mask] << 8)
                           | ram[(a + 3) & mask];
                if (bgr)
                    p = makecol32(getcolb(p), getcolg(p), getcolr(p));
                pixel[x] = lut ? svga_lookup_lut_ram(svga, p) : p;
            }
        }
    }

    if (svga->dots_per_clock == 2) {
        /* Expand from right to left so the source pixels are still available. */
        for (int x = width - 1; x >= 0; x--)
            pixel[2 * x] = pixel[2 * x + 1] = pixel[x];
    }
}

static void
verite_update_pitch(verite_t *v, unsigned width, unsigned bpp, uint32_t ctl)
{
    unsigned bytes = width * ((bpp + 7) / 8);
    unsigned fifo  = (ctl & 0x10) ? 128 : 64;

    for (unsigned eye = 0; eye < 2; eye++) {
        unsigned pitch = (bytes - !(v->frame[eye] & 7)) / fifo * fifo + v->scanout_offset;
        v->pitch[eye]  = MAX(pitch, bytes);
    }
}

static void
verite_recalctimings(svga_t *svga)
{
    verite_t *v   = svga->priv;
    uint32_t  ctl = verite_reg(v, CRTC_CTL);
    int       native = (ctl & CRTC_CTL_VIDEO) && !(v->board.native[0x72] & MODE_VGA);

    svga_set_ramdac_type(svga, native && (v->dac_command0 & 2) ? RAMDAC_8BIT : RAMDAC_6BIT);
    svga->dac_hwcursor_draw = native ? bt48x_hwcursor_draw : NULL;
    svga->lut_map           = 0;
    svga->hoverride         = 0;
    if (!native)
        return;

    int bpp;
    switch (ctl & 15) {
        case 1:
        case 2:
            bpp = 8;
            break;
        case 4:
            bpp = 16;
            break;
        case 6:
            bpp = 15;
            break;
        case 12:
            bpp = 32;
            break;
        default:
            return;
    }

    uint32_t horz  = verite_reg(v, CRTC_HORZ);
    uint32_t vert  = verite_reg(v, CRTC_VERT);
    int      width = ((horz & 0xff) + 1) * 8;
    int      total = width + 8 * (3 + ((horz >> 9) & 63) + ((horz >> 16) & 31) + ((horz >> 21) & 7));
    int      lines = (vert & 0x7ff) + 1;
    int      front = ((vert >> 20) & 63) + 1;
    int      sync  = ((vert >> 17) & 7) + 1;
    int      back  = ((vert >> 11) & 63) + 1;

    verite_update_pitch(v, width, bpp, ctl);

    v->native_bpp                   = bpp;
    svga->lut_map                  = bpp > 8 && !bt48x_clut_bypass(v->ramdac);
    svga->render                   = verite_render;
    svga->hoverride                = 1;
    /* Low-resolution scanout repeats rows and needs matching horizontal
       expansion in the host buffer. Keep CRTC timing and pitch in source units. */
    svga->dots_per_clock           = (ctl & CRTC_CTL_LINE_DOUBLE) && width <= 1024 ? 2 : 1;
    svga->hdisp                   = width * svga->dots_per_clock;
    svga->hdisp_time              = width;
    svga->htotal                   = total;
    svga->hblankstart              = width - 1;
    svga->hblank_end_val           = total - 1;
    svga->hblank_end_mask          = 0xfff;
    svga->char_width               = 1;
    svga->dispend = svga->vblankstart = lines;
    svga->vsyncstart                  = lines + front;
    svga->vtotal                      = lines + front + sync + back;
    /* Without a programmed PLL clock, use the VGA clock selected above. */
    if (v->pixel_clock_hz)
        svga->clock = (cpuclock * (double) (1ULL << 32)) / v->pixel_clock_hz;
    if (bt48x_clock_doubled(v->ramdac))
        svga->clock *= 0.5;
    /* Cancel the VGA sequencer's dot clock divide when using native timings. */
    if (svga->seqregs[1] & 8)
        svga->clock *= 0.5;
    /* Native vertical timing counts field lines. The SVGA poller weaves them. */
    svga->interlace                = bt48x_interlaced(v->ramdac);
    svga->linedbl = svga->rowcount = 0;
    svga->split                   = 0x1000;
    svga->monitor->mon_overscan_x = svga->monitor->mon_overscan_y = 0;
}

static void
verite_redraw(void *priv)
{
    verite_t *v            = priv;
    v->vga.svga.fullchange = v->vga.svga.monitor->mon_changeframecount;
}

static uint32_t
verite_crtc_status(verite_t *v)
{
    svga_t *svga   = &v->vga.svga;
    int     native = svga->render == verite_render;
    int     line   = svga->vc;
    int     phase, end;

    if (line < svga->dispend) {
        phase = 0;
        end   = svga->dispend;
    } else if (line < svga->vsyncstart) {
        phase = 1;
        end   = svga->vsyncstart;
    } else {
        int sync_lines = native ? ((verite_reg(v, CRTC_VERT) >> 17) & 7) + 1
                                : ((svga->crtc[0x11] - svga->vsyncstart - 1) & 15) + 1;
        end   = svga->vsyncstart + sync_lines;
        phase = 3;
        if (line >= end) {
            phase = 2;
            end   = svga->vtotal;
        }
    }

    unsigned horizontal = !!svga->linepos;
    uint64_t remaining  = timer_get_remaining_u64(&svga->timer);
    uint64_t duration   = horizontal ? svga->dispofftime : svga->dispontime;
    unsigned clocks     = horizontal ? MAX(0, svga->htotal - svga->hdisp_time) : svga->hdisp_time;
    if (native)
        clocks /= 8;
    if (duration) {
        remaining = MIN(remaining, duration);
        clocks = (unsigned) (((uint128_t) remaining * clocks + duration - 1) / duration);
    }
    if (horizontal && native) {
        uint32_t horz      = verite_reg(v, CRTC_HORZ);
        unsigned back      = ((horz >> 9) & 63) + 1;
        unsigned sync      = ((horz >> 16) & 31) + 1;
        if (clocks <= back)
            horizontal = 2;
        else if (clocks <= back + sync)
            horizontal = 3;
        if (horizontal == 1)
            clocks -= back + sync;
        else if (horizontal == 3)
            clocks -= back;
    }

    /* RELDIAG5's native counters read zero on the last line or character
       clock of a phase. Convert after separating the horizontal phases. */
    unsigned lines_left = end > line ? end - line - native : 0;
    if (native && clocks)
        --clocks;
    return ((uint32_t) phase << 22) | (MIN(lines_left, 0x7ffU) << 11)
           | (horizontal << 9) | MIN(clocks, 0xffU);
}

static int
verite_ddc_data(verite_t *v)
{
    uint8_t ctl = v->regs[CRTC_CTL];
    if (!(ctl & CRTC_CTL_DDC_DRIVE))
        return i2c_gpio_get_sda(v->ddc_bus);
    if (v->ddc2_active)
        return !!(ctl & CRTC_CTL_DDC_SDA);

    /* DDC1 sends the base EDID MSB first, with a zero after each byte. */
    unsigned bit = v->ddc1_bit % 9;
    return bit < 8 && (v->ddc1_edid[v->ddc1_bit / 9] & (0x80 >> bit));
}

static void
verite_ddc_drive(verite_t *v, uint8_t previous)
{
    uint8_t ctl = v->regs[CRTC_CTL];
    if ((previous ^ ctl) & CRTC_CTL_DDC_SCL)
        v->ddc2_active = 1;
    /* The direction bit releases SDA only. The BIOS still clocks SCL
       while reading data from the monitor. */
    i2c_gpio_set(v->ddc_bus, !!(ctl & CRTC_CTL_DDC_SCL),
                 !(ctl & CRTC_CTL_DDC_DRIVE) || !!(ctl & CRTC_CTL_DDC_SDA));
}

static void
verite_latch_pixel_clock(verite_t *v)
{
    uint32_t word = v->pll_shift;
    unsigned m    = ((word >> 10) & 0xff) + 2;
    unsigned n    = (word & 0xff) + 2;
    unsigned p    = (word >> 8) & 3;
    double   hz   = (word & PLL_VGA_CLOCK) ? 0.0 : 2.0 * PLL_REF_HZ * m / (n << p);

    if (hz != v->pixel_clock_hz) {
        v->pixel_clock_hz = hz;
        svga_recalctimings(&v->vga.svga);
    }
}

static uint32_t
verite_ext_read(void *priv, uint8_t reg, uint8_t len)
{
    verite_t *v      = priv;
    /* Reading the PLL port transfers the serial word to the clock generator. */
    if (reg <= PLL_DEVICE && reg + len > PLL_DEVICE)
        verite_latch_pixel_clock(v);
    svga_t   *svga   = &v->vga.svga;
    int       video  = !!(verite_reg(v, CRTC_CTL) & CRTC_CTL_VIDEO);
    uint32_t  status = verite_reg(v, CRTC_STATUS);
    if (video && reg < CRTC_STATUS + 4 && reg + len > CRTC_STATUS)
        status = verite_crtc_status(v);
    uint32_t  test   = (verite_reg(v, CRTC_TEST) & ~(CRTC_TEST_VBLANK | CRTC_TEST_NOT_VBLANK))
                       | (svga->vc >= svga->vblankstart ? CRTC_TEST_VBLANK : CRTC_TEST_NOT_VBLANK);

    uint32_t value = 0;
    for (unsigned i = 0; i < len; i++) {
        uint8_t r    = reg + i;
        uint8_t byte = v->regs[r];
        if (r >= RAMDAC && r < RAMDAC + 16)
            byte = bt48x_ramdac_in(dac_ports[r & 3], r & 4, r & 8, v->ramdac, svga);
        else if (r >= CRTC_STATUS && r < CRTC_STATUS + 4)
            byte = status >> (8 * (r - CRTC_STATUS));
        else if (r >= CRTC_TEST && r < CRTC_TEST + 4)
            byte = test >> (8 * (r - CRTC_TEST));
        else if (r >= CRTC_HORZ && r < CRTC_HORZ + 4)
            byte = v->crtc_horz_readback >> (8 * (r - CRTC_HORZ));
        else if (r >= FRAME_BASE_B && r < FRAME_BASE_A)
            byte = v->frame_base_b >> (8 * (r - FRAME_BASE_B));
        else if (r == CRTC_CTL)
            byte = (byte & ~CRTC_CTL_DDC_SDA) | (verite_ddc_data(v) ? CRTC_CTL_DDC_SDA : 0);
        else if (r > CRTC_CTL && r < CRTC_CTL + 4) {
            unsigned shift = 8 * (r - CRTC_CTL);
            byte = (byte & ~(CRTC_CTL_FRAME_FLAGS >> shift)) | (v->frame_flags >> shift);
        }
        value |= (uint32_t) byte << (8 * i);
    }
    if (reg < CRTC_STATUS + 4 && reg + len > CRTC_TEST)
        v->crtc_horz_readback = verite_reg(v, CRTC_HORZ);
    return value;
}

static void
verite_dac_write(verite_t *v, uint16_t port, int rs2, int rs3, uint8_t value)
{
    svga_t *svga     = &v->vga.svga;
    uint8_t gdc_mode = svga->gdcreg[5];
    int     dac_type = svga->ramdac_type;
    int     command0 = port == 0x3c6 && rs2 && !rs3;

    v->word_colors_valid = 0;

    if (command0)
        v->dac_command0 = value;
    bt48x_ramdac_out(port, rs2, rs3, value, v->ramdac, svga);
    if (command0)
        svga->ramdac_type = dac_type;

    /* Native pixel formats come from CRTC_CTL. Keep the VGA mode registers
       independent of changes to the RAMDAC's native pixel format. */
    if (command0 || svga->bpp != 8 || svga->gdcreg[5] != gdc_mode) {
        svga->bpp       = 8;
        svga->gdcreg[5] = gdc_mode;
        svga_recalctimings(svga);
    }
}

static void
verite_ext_write(void *priv, uint8_t reg, uint32_t value, uint8_t len)
{
    verite_t *v = priv;
    uint8_t   previous_ctl = v->regs[CRTC_CTL];
    if (reg < CRTC_STATUS + 4 && reg + len > CRTC_TEST)
        v->crtc_horz_readback = verite_reg(v, CRTC_HORZ);
    for (unsigned i = 0; i < len; i++) {
        uint8_t r    = reg + i;
        uint8_t byte = value >> (8 * i);
        if (r >= RAMDAC && r < RAMDAC + 16) {
            verite_dac_write(v, dac_ports[r & 3], r & 4, r & 8, byte);
        } else {
            v->regs[r] = byte;
            /* The guest clocks one bit per write, most significant bit first. */
            if (r == PLL_DEVICE)
                v->pll_shift = ((v->pll_shift << 1) | (byte & 1)) & PLL_WORD_MASK;
        }
    }
    if (reg <= CRTC_CTL && reg + len > CRTC_CTL)
        verite_ddc_drive(v, previous_ctl);
    if (verite_reg(v, CRTC_CTL) & CRTC_CTL_VIDEO)
        v->crtc_horz_readback = verite_reg(v, CRTC_HORZ);
    else if (reg < CRTC_STATUS && reg + len > CRTC_HORZ) {
        /* Programming the stopped CRTC reloads its video request latency.
           Its horizontal timing crosses into readback one access later. */
        v->regs[CRTC_TEST] = (v->regs[CRTC_TEST] & ~CRTC_TEST_LATENCY) | 1;
    }
    if (reg < FRAME_BASE_A + 4 && reg + len > FRAME_BASE_A) {
        /* Writing A commits the pending B address as part of the same pair. */
        v->frame_base_b = verite_reg(v, FRAME_BASE_B);
        v->frame_flags &= ~(CRTC_CTL_DISPLAYED | CRTC_CTL_SWITCHED);
    }
    if (reg < CRTC_STATUS && reg + len > CRTC_CTL) {
        svga_recalctimings(&v->vga.svga);
        verite_redraw(v);
    }
}

static void
verite_update_bank(verite_t *v)
{
    uint32_t bank = v->board.bank_select & 0xffe000;
    int      vga  = v->board.native[0x72] & MODE_VGA;
    v->bank       = bank;
    if ((v->command & 2) && vga)
        mem_mapping_enable(&v->vga.svga.mapping);
    else
        mem_mapping_disable(&v->vga.svga.mapping);
    if ((v->command & 2) && !vga && (v->board.native[0x72] & MODE_VESA))
        mem_mapping_enable(&v->banked);
    else
        mem_mapping_disable(&v->banked);
}
static void
verite_irq(verite_t *v)
{
    const uint8_t asserted = !!(v->board.interrupt_status & v->board.interrupt_enable);
    if (v->irq_asserted != asserted) {
        pci_irq(v->pci_slot, PCI_INTA, 0, asserted, &v->irq_state);
        v->irq_asserted = asserted;
    }
}

static void
verite_sync(verite_t *v)
{
    const uint64_t period = TICK_US * TIMER_USEC;
    const uint64_t remaining = MIN(timer_get_remaining_u64(&v->timer), period);
    const unsigned elapsed = (unsigned) ((period - remaining) * (TICK_US * RISC_MHZ) / period);
    if (elapsed <= v->tick_cycles)
        return;
    unsigned budget = elapsed - v->tick_cycles;
    v->tick_cycles = elapsed;
    const unsigned repaid = (unsigned) MIN(v->engine_sclk_debt, budget);
    v->engine_sclk_debt -= repaid;
    budget -= repaid;
    if (budget && rdv_board_work_pending(&v->board)) {
        const uint64_t clock_before = v->board.clock;
        const rdv_result rc = rdv_board_run_clocks(&v->board, budget);
        const uint64_t spent = v->board.clock - clock_before;
        if (spent > budget)
            v->engine_sclk_debt += spent - budget;
        if (rc >= RDV_ERR_UNIMPLEMENTED && rc <= RDV_ERR_CONFIG &&
            !v->board.device.risc.faulted && !v->board_fault_reported) {
            v->board_fault_reported = true;
            rdv86_log_board_fault(&v->board, rc);
        }
    } else {
        v->board.clock += budget;
    }
    verite_irq(v);
}

static void
verite_sync_throttled(verite_t *v, unsigned min_cycles)
{
    const uint64_t period = TICK_US * TIMER_USEC;
    const uint64_t remaining = MIN(timer_get_remaining_u64(&v->timer), period);
    const unsigned elapsed = (unsigned) ((period - remaining) * (TICK_US * RISC_MHZ) / period);
    if (elapsed >= v->tick_cycles + min_cycles)
        verite_sync(v);
}

static void
verite_timer(void *priv)
{
    verite_t *v = priv;
    verite_sync(v);
    timer_advance_u64(&v->timer, TICK_US * TIMER_USEC);
    v->tick_cycles = 0;
    v->lfb_read_synced = 0;
}

static bool
verite_risc_read(void *priv, unsigned offset, unsigned width, uint32_t *value)
{
    *value = verite_ext_read(priv, offset, width);
    return true;
}

static bool
verite_risc_stable_read(void *priv, unsigned offset, unsigned width, uint32_t *value)
{
    verite_t *v = priv;
    /* Scanout and DDC changes are serialized with verite_sync(). Once
       CRTC_HORZ has been latched, CRTC_TEST / CRTC_CTL / CRTC_STATUS reads
       have no side effects and stay constant during the current sync slice. */
    if ((offset != CRTC_CTL && offset != CRTC_TEST && offset != CRTC_STATUS) ||
        width != 4 || v->crtc_horz_readback != verite_reg(v, CRTC_HORZ))
        return false;
    *value = verite_ext_read(v, offset, width);
    return true;
}

static void
verite_risc_write(void *priv, unsigned offset, unsigned width, uint32_t value)
{
    if (offset == RAMDAC + 1 && width == 4) {
        for (int shift = 16; shift >= 0; shift -= 8)
            verite_ext_write(priv, offset, (value >> shift) & 0xff, 1);
    } else {
        verite_ext_write(priv, offset, value, width);
    }
}

static rdv_result
verite_dma_read(void *priv, uint32_t address, uint32_t *value)
{
    (void) priv;
    if (address > UINT32_MAX - 3u)
        return RDV_ERR_MEMORY;
    *value = le32_to_cpu(mem_readl_phys(address));
    return RDV_OK;
}

static unsigned
verite_dma_read_dwords(void *priv, uint32_t address, uint32_t *words, unsigned count)
{
    (void) priv;
    const unsigned copied = mem_read_phys_block(words, address, count * sizeof(*words)) / sizeof(*words);
    for (unsigned i = 0; i < copied; ++i)
        words[i] = le32_to_cpu(words[i]);
    return copied;
}

static void
verite_vsync(svga_t *svga)
{
    verite_t *v   = svga->priv;
    uint32_t  ctl = verite_reg(v, CRTC_CTL);

    /* Address registers take effect at retrace, even with RISC retrace disabled. */
    v->frame[0]       = verite_reg(v, FRAME_BASE_A) & 0xffffff;
    v->frame[1]       = v->frame_base_b & 0xffffff;
    v->scanout_offset = verite_reg(v, CRTC_OFFSET) & 0xffff;
    if (svga->render == verite_render)
        verite_update_pitch(v, svga->hdisp / svga->dots_per_clock, v->native_bpp, ctl);

    v->frame_flags = (v->frame_flags ^ CRTC_CTL_EVEN_FRAME) | CRTC_CTL_DISPLAYED | CRTC_CTL_SWITCHED;
    if (ctl & CRTC_CTL_VSYNC) {
        v->ddc1_bit = (v->ddc1_bit + 1) % (sizeof(v->ddc1_edid) * 9);
        v->board.interrupt_status |= 1u;
        v->board.device.risc.riscintr |= 1u;
        verite_irq(v);
    }
}

static uint32_t
verite_port_read(uint16_t port, unsigned width, verite_t *v)
{
    const unsigned reg = port & 0xff;
    uint32_t value = 0;
    /* Sample the DMA status at the start of the PCI I/O read. The guest can
       patch a list's link immediately before polling busy. Running deferred
       bus work first can complete that newly linked list during the read and
       make the guest submit it again. */
    if (reg == 0x43 && width == 1) {
        (void) rdv_board_native_read(&v->board, reg, width, &value);
        verite_sync_throttled(v, 128u);
        return value;
    }
    if (reg < 0x10 || reg == 0x42 || reg == 0x48 || reg == 0x4a || reg == 0x64 ||
        (reg == 0x40 && (v->board.host_fifo_count != 0u ||
                         v->board.device.risc.input.size >= v->board.device.risc.input.limit)) ||
        (reg == 0x41 && v->board.device.risc.output.size == 0u && rdv_board_work_pending(&v->board))) {
        verite_sync(v);
    } else {
        verite_sync_throttled(v, 128u);
    }
    if (reg == 0x50 && width == 4 && v->board.initialized)
        return rdv_dma_command_status(&v->board.dma);
    if (reg >= 0x80)
        return verite_ext_read(v, reg, width);
    if (reg < 0x10) {
        (void) rdv_board_native_read(&v->board, reg & ~3u, 4, &value);
        value >>= 8 * (reg & 3);
    } else {
        (void) rdv_board_native_read(&v->board, reg, width, &value);
    }
    verite_irq(v);
    return value;
}

static void
verite_port_write(uint16_t port, uint32_t value, unsigned width, verite_t *v)
{
    const unsigned reg = port & 0xff;
    v->lfb_read_synced = 0;
    if (reg < 0x10) {
        const unsigned shift = 8 * (reg & 3);
        const uint32_t mask = width == 4 ? UINT32_MAX : ((1u << (8 * width)) - 1) << shift;
        v->fifo_partial = (v->fifo_partial & ~mask) | ((value << shift) & mask);
        v->fifo_partial_mask |= mask;
        if (v->fifo_partial_mask != UINT32_MAX)
            return;
        v->fifo_partial_mask = 0;
        const rdv_risc *r = &v->board.device.risc;
        const bool was_empty = (r->input.size == 0u && v->board.host_fifo_count == 0u);
        const bool was_full = (v->board.host_fifo_count != 0u || r->input.size >= r->input.limit);
        if (was_empty || was_full)
            verite_sync(v);
        const rdv_result rc = rdv_board_host_fifo_write(&v->board, reg & ~3u, 4, v->fifo_partial);
        if (rc >= RDV_ERR_UNIMPLEMENTED && rc <= RDV_ERR_CONFIG)
            pclog("V1000 I/O write %02x/%u: %08x, status %d\n", reg, width, value, rc);
        verite_irq(v);
        return;
    }
    verite_sync(v);
    if (reg >= 0x80) {
        verite_ext_write(v, reg, value, width);
        return;
    }
    const rdv_result rc = rdv_board_native_write(&v->board, reg, width, value);
    if (reg <= 0x48 && reg + width > 0x48) {
        if (v->board.native[0x48] & 1) {
            v->fifo_partial_mask = 0;
            v->engine_sclk_debt = 0;
            v->board_fault_reported = false;
        }
        verite_update_bank(v);
    }
    if (reg < 0x78 && reg + width > 0x72) {
        verite_update_bank(v);
        svga_recalctimings(&v->vga.svga);
    }
    if (rc >= RDV_ERR_UNIMPLEMENTED && rc <= RDV_ERR_CONFIG)
        pclog("V1000 I/O write %02x/%u: %08x, status %d\n", reg, width, value, rc);
    verite_irq(v);
}

static uint8_t
verite_in(uint16_t port, void *priv)
{
    return verite_port_read(port, 1, priv);
}
static uint16_t
verite_inw(uint16_t port, void *priv)
{
    return verite_port_read(port, 2, priv);
}
static uint32_t
verite_inl(uint16_t port, void *priv)
{
    return verite_port_read(port, 4, priv);
}
static void
verite_out(uint16_t port, uint8_t val, void *priv)
{
    verite_port_write(port, val, 1, priv);
}
static void
verite_outw(uint16_t port, uint16_t val, void *priv)
{
    verite_port_write(port, val, 2, priv);
}
static void
verite_outl(uint16_t port, uint32_t val, void *priv)
{
    verite_port_write(port, val, 4, priv);
}

static uint8_t
verite_vga_in(uint16_t port, void *priv)
{
    verite_t *v = priv;
    if (port == 0x3c3)
        return v->vga_enable;
    /* Creative's BIOS reads the PCI BAR high bytes through these VGA
       ports. The same addresses still accept indexed VGA writes. */
    if (v->vga_bar_mirrors && (port == 0x3de || port == 0x3df))
        return port == 0x3de ? v->bar_hi : v->io_hi;
    if (port == 0x3de)
        return v->vga_ext_index;
    if (port == 0x3df) {
        if (v->vga_ext_index == 0x0d)
            return v->vga_bandwidth;
        if (v->vga_ext_index == 0x0e)
            return v->vga_trap_control;
        return 0xff;
    }
    /* 3C7h reads the VGA's DAC state, not the Bt485's address register. */
    if (port == 0x3c7)
        return v->vga.svga.dac_status;
    if (port >= 0x3c6 && port <= 0x3c9)
        return bt48x_ramdac_in(port, 0, 0, v->ramdac, &v->vga.svga);
    return vga_in(port, &v->vga);
}

static void
verite_vga_out(uint16_t port, uint8_t value, void *priv)
{
    verite_t *v = priv;
    if (port == 0x3c3)
        v->vga_enable = value & 1;
    if (port == 0x3de) {
        v->vga_ext_index = value & 0x1f;
        return;
    }
    if (port == 0x3df) {
        if (v->vga_ext_index == 0x0d)
            v->vga_bandwidth = value & 0x38;
        else if (v->vga_ext_index == 0x0e)
            v->vga_trap_control = value & 0x80;
        return;
    }
    if (port >= 0x3c6 && port <= 0x3c9)
        verite_dac_write(v, port, 0, 0, value);
    else
        vga_out(port, value, &v->vga);
    if (port == 0x3cf && v->vga.svga.gdcaddr == 6)
        verite_update_bank(v);
}

static uint32_t
verite_lfb_read(verite_t *v, uint32_t offset, unsigned width)
{
    uint32_t value = 0;
    if (rdv_board_work_pending(&v->board)) {
        if (!v->lfb_read_synced) {
            verite_sync(v);
            v->lfb_read_synced = 1;
        } else if ((++v->lfb_ops & 63u) == 0u) {
            verite_sync_throttled(v, 128u);
        }
    }
    (void) rdv_board_host_lfb_read(&v->board, offset, width, &value);
    return value;
}

static void
verite_lfb_write(verite_t *v, uint32_t offset, unsigned width, uint32_t value)
{
    const uint32_t mask = v->vga.svga.vram_mask;
    if (rdv_memory_write_observed(&v->board.device.mem, offset & mask, width)) {
        verite_sync(v);
        v->lfb_read_synced = 0;
    } else if (rdv_board_work_pending(&v->board) && (++v->lfb_ops & 63u) == 0u) {
        verite_sync_throttled(v, 128u);
    }
    if (rdv_board_host_lfb_write(&v->board, offset, width, value) == RDV_OK) {
        v->vga.svga.changedvram[(offset & mask) >> 12] = v->vga.svga.monitor->mon_changeframecount;
        v->vga.svga.changedvram[((offset + width - 1) & mask) >> 12] = v->vga.svga.monitor->mon_changeframecount;
    }
}

static uint8_t
linear_read(uint32_t addr, void *priv)
{
    return verite_lfb_read(priv, addr & (BAR_SIZE - 1), 1);
}

static uint16_t
linear_readw(uint32_t addr, void *priv)
{
    return verite_lfb_read(priv, addr & (BAR_SIZE - 1), 2);
}

static uint32_t
linear_readl(uint32_t addr, void *priv)
{
    return verite_lfb_read(priv, addr & (BAR_SIZE - 1), 4);
}

static void
linear_write(uint32_t addr, uint8_t value, void *priv)
{
    verite_lfb_write(priv, addr & (BAR_SIZE - 1), 1, value);
}

static void
linear_writew(uint32_t addr, uint16_t value, void *priv)
{
    verite_lfb_write(priv, addr & (BAR_SIZE - 1), 2, value);
}

static void
linear_writel(uint32_t addr, uint32_t value, void *priv)
{
    verite_lfb_write(priv, addr & (BAR_SIZE - 1), 4, value);
}

static uint8_t
banked_read(uint32_t addr, void *priv)
{
    verite_t *v = priv;
    return verite_lfb_read(v, v->bank + (addr & 0xffff), 1);
}

static void
banked_write(uint32_t addr, uint8_t value, void *priv)
{
    verite_t *v = priv;
    verite_lfb_write(v, v->bank + (addr & 0xffff), 1, value);
}

static void
verite_decode(verite_t *v, int enable)
{
    if (v->io_installed) {
        io_removehandler((uint16_t) v->io_installed << 8, 0x100,
                         verite_in, verite_inw, verite_inl, verite_out, verite_outw, verite_outl, v);
        v->io_installed = 0;
    }
    io_removehandler(0x3a0, 0x20, verite_vga_in, NULL, NULL, verite_vga_out, NULL, NULL, v);
    io_removehandler(0x3c0, 0x20, verite_vga_in, NULL, NULL, verite_vga_out, NULL, NULL, v);
    if (!enable)
        return;
    v->vga.svga.vga_enabled = !!(v->command & 1);
    if (v->command & 1) {
        io_sethandler(0x3c0, 0x20, verite_vga_in, NULL, NULL, verite_vga_out, NULL, NULL, v);
        if (!(v->vga.svga.miscout & 1))
            io_sethandler(0x3a0, 0x20, verite_vga_in, NULL, NULL, verite_vga_out, NULL, NULL, v);
        if (v->io_hi) {
            v->io_installed = v->io_hi;
            io_sethandler((uint16_t) v->io_hi << 8, 0x100,
                          verite_in, verite_inw, verite_inl, verite_out, verite_outw, verite_outl, v);
        }
    }
    if ((v->command & 2) && v->bar_hi)
        mem_mapping_set_addr(&v->linear, (uint32_t) v->bar_hi << 24, BAR_SIZE);
    else
        mem_mapping_disable(&v->linear);
    verite_update_bank(v);

    if (v->rom_bar & 1)
        mem_mapping_set_addr(&v->bios.mapping, v->rom_bar & ~(ROM_SIZE - 1), ROM_SIZE);
    else
        mem_mapping_disable(&v->bios.mapping);
}

static uint8_t
verite_pci_read(int func, int addr, int len, void *priv)
{
    const verite_t *v = priv;
    (void) len;
    if (func)
        return 0xff;
    switch (addr) {
        case 0x00:
            return 0x63;
        case 0x01:
            return 0x11;
        case 0x02:
            return 0x01;
        case 0x04:
            return v->command;
        case 0x07:
            return 2;
        case 0x08:
            return v->pci_revision;
        case 0x0b:
            return 3;
        case 0x13:
            return v->bar_hi;
        case 0x14:
            return 1;
        case 0x15:
            return v->io_hi;
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
            return v->rom_bar >> ((addr - 0x30) * 8);
        case 0x3c:
            return v->irq_line;
        case 0x3d:
            return PCI_INTA;
        case 0x50:
            return v->pci_control;
        default:
            return 0;
    }
}

static void
verite_pci_write(int func, int addr, int len, uint8_t value, void *priv)
{
    verite_t *v = priv;
    (void) len;
    if (func)
        return;
    switch (addr) {
        case 0x04:
            v->command = value & 7;
            v->board.pci_config[4] = v->command;
            break;
        case 0x13:
            v->bar_hi = value;
            v->board.bars[0] = (uint32_t) value << 24;
            break;
        case 0x15:
            v->io_hi = value;
            break;
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
            {
                unsigned shift = (addr - 0x30) * 8;
                v->rom_bar     = ((v->rom_bar & ~(0xffU << shift)) | ((uint32_t) value << shift)) & 0xffff8001;
                break;
            }
        case 0x3c:
            v->irq_line = value;
            return;
        case 0x50:
            v->pci_control = value;
            return;
        default:
            return;
    }
    verite_decode(v, 1);
}

static int
verite_available(void)
{
    return rom_present(VERITE_ROM);
}

static bool
ct6240_valid_image(const uint8_t *image)
{
    static const uint8_t pci_identity[] = { 'P', 'C', 'I', 'R', 0x63, 0x11, 0x01, 0x00 };
    if (image[0] != 0x55 || image[1] != 0xaa || image[2] != ROM_SIZE / 512)
        return false;

    const unsigned pci_offset = image[0x18] | ((unsigned) image[0x19] << 8);
    if (pci_offset > ROM_SIZE - sizeof(pci_identity) ||
        memcmp(image + pci_offset, pci_identity, sizeof(pci_identity)))
        return false;

    unsigned checksum = 0;
    for (unsigned i = 0; i < ROM_SIZE; ++i)
        checksum += image[i];
    static const uint8_t erased_word[] = { 0xff, 0xff, 0xff, 0xff };
    return !(checksum & 255) &&
           memcmp(image + CT6240_BOOTSTRAP_OFFSET, erased_word, sizeof(erased_word)) != 0;
}

static uint8_t *
ct6240_load_image(void)
{
    FILE *file = rom_fopen(CT6240_ROM, "rb");
    if (!file)
        return NULL;

    uint8_t *image = malloc(RDV_CREATIVE_FLASH_BYTES);
    const bool loaded = image &&
        fread(image, 1, RDV_CREATIVE_FLASH_BYTES, file) == RDV_CREATIVE_FLASH_BYTES &&
        fgetc(file) == EOF && feof(file);
    fclose(file);
    if (!loaded || !ct6240_valid_image(image)) {
        free(image);
        return NULL;
    }

    return image;
}

static int
ct6240_available(void)
{
    uint8_t *image = ct6240_load_image();
    const bool available = image != NULL;
    free(image);
    return available;
}

static int
ct6240_init_rom(rom_t *bios)
{
    uint8_t *image = ct6240_load_image();
    if (!image)
        return -1;

    /* The original x86 option ROM occupies only the first 32 KiB.
       Keep the whole paired image alive for the on-card RISC. */
    bios->rom = image;
    bios->sz = ROM_SIZE;
    bios->mask = ROM_SIZE - 1;
    mem_mapping_add(&bios->mapping, 0xc0000, ROM_SIZE,
                    rom_read, rom_readw, rom_readl, NULL, NULL, NULL,
                    bios->rom, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM_WS, bios);
    return 0;
}

static void
verite_speed_changed(void *priv)
{
    verite_t *v = priv;
    svga_recalctimings(&v->vga.svga);
}

static void
verite_reset(void *priv)
{
    verite_t *v = priv;
    (void) rdv_board_native_write(&v->board, 0x48, 1, 2);
    (void) rdv_board_native_write(&v->board, 0x48, 1, 1);
    (void) rdv_board_native_write(&v->board, 0x48, 1, 2);
    (void) rdv_board_native_write(&v->board, 0x72, 1, MODE_VGA);
    v->engine_sclk_debt = 0;
    v->board_fault_reported = false;
    v->fifo_partial_mask = 0;
    (void) rdv_board_native_write(&v->board, 0x46, 2, 0);
    (void) rdv_board_native_write(&v->board, 0x43, 1, 0);
    (void) rdv_board_native_write(&v->board, 0x74, 4, 0);
    memset(v->regs, 0, sizeof(v->regs));
    v->board.pci_config[4] = v->command = 3;
    v->board.bars[0] = 0;
    v->bar_hi = v->io_hi = v->irq_line = v->pci_control = 0;
    v->rom_bar = 0xc0001;
    v->frame_flags = v->frame_base_b = 0;
    v->crtc_horz_readback = 0;
    v->vga_enable = 1;
    v->vga_ext_index = v->vga_bandwidth = v->vga_trap_control = 0;
    v->frame[0] = v->frame[1] = v->pitch[0] = v->pitch[1] = 0;
    v->scanout_offset = 0;
    v->pll_shift = PLL_VGA_CLOCK;
    v->pixel_clock_hz = 0.0;
    v->ddc1_bit = v->ddc2_active = 0;
    i2c_gpio_set(v->ddc_bus, 0, 0);
    i2c_gpio_set(v->ddc_bus, 1, 0);
    i2c_gpio_set(v->ddc_bus, 1, 1);
    verite_decode(v, 1);
    verite_irq(v);
    verite_speed_changed(v);
}

static void *
verite_init(const device_t *info)
{
    const bool creative = info->local == VERITE_CREATIVE_CT6240;
    rvux_profile profile;
    if (!rvux_profile_load(&profile, "v1000"))
        return NULL;
    profile.fabric_enabled = device_get_config_int("experimental_native_cache_timing") != 0;
    profile.fabric.native_cache_timing = profile.fabric_enabled;
    const unsigned memory_mb = !creative && device_get_config_int("memory") == 2 ? 2u : 4u;
    const unsigned vram_size = memory_mb << 20;
    verite_t *v = calloc(1, sizeof(*v));
    if (!v)
        return NULL;
    /* Rev 3 selects the supplied ge3 firmware variant. */
    v->pci_revision = creative ? 3u : 2u;
    v->vga_bar_mirrors = creative;
    v->word_colors = malloc(65536 * sizeof(*v->word_colors));
    if (!v->word_colors ||
        (creative ? ct6240_init_rom(&v->bios) :
                    rom_init(&v->bios, VERITE_ROM, 0xc0000, ROM_SIZE,
                             ROM_SIZE - 1, 0, MEM_MAPPING_EXTERNAL)))
        goto fail;
    video_inform_card(&v->vga.svga.timing, &verite_timing, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
    if (svga_init(info, &v->vga.svga, v, vram_size, verite_recalctimings,
                  verite_vga_in, verite_vga_out, NULL, NULL))
        goto fail_rom;
    v->vga.svga.chain2_page_select = 1;
    if (rdv_board_bus_init_profile(&v->board, RDV_CHIP_V1000, v->vga.svga.vram, vram_size,
                                   NULL, 0, &profile) != RDV_OK)
        goto fail_svga;
    if (creative) {
        if (rdv_board_bind_creative_flash(&v->board, v->bios.rom, RDV_CREATIVE_FLASH_BYTES) != RDV_OK)
            goto fail_board;
        v->board.pci_config[8] = v->pci_revision;
    }
    rdv86_apply_shared_settings(&v->board);
    rdv_board_jit_bind_hardware_mode(&v->board);
    v->board.dynarec_pace_dma = true;
    v->board.dynarec_paced_block_dma = true;
    if (rdv_risc_bind_v2200_seed_rom(&v->board.device.risc, v->seeds, RDV_SEED_ROM_WORDS) != RDV_OK ||
        rdv86_apply_perspective_setting(&v->board) != RDV_OK)
        goto fail_board;
    pclog("V1000 RISC execution: %s\n", v->board.dynarec ? "dynamic recompiler" : "interpreter");
    if (profile.fabric_enabled)
        pclog("V1000 native cache timing: %u-byte instruction and %u-byte data lines\n",
              profile.fabric.i_line_bytes, profile.fabric.d_line_bytes);
    v->board.native_read_hook = verite_risc_read;
    v->board.native_stable_read = verite_risc_stable_read;
    v->board.native_changed = verite_risc_write;
    v->board.native_changed_user = v;
    rdv_board_bind_host_dma(&v->board, (rdv_host_bus) {
        .read_dword = verite_dma_read, .read_dwords = verite_dma_read_dwords,
        .bus_master_enabled = true,
        .allow_unaligned_payload = device_get_config_int("compat_unaligned_dma") > 0,
        .allow_zero_terminator = device_get_config_int("compat_zero_dma_terminator") > 0
    });
#ifdef RDV2X_THREADED_PIXELS
    v->board.pixel_worker = rdv_pixel_worker_create(v->seeds, RDV_SEED_ROM_WORDS);
#endif

    v->ramdac = device_add(&bt485_ramdac_device);
    v->ddc_bus = i2c_gpio_init("Vérité DDC");
    v->ddc_monitor = ddc_init(i2c_gpio_get_bus(v->ddc_bus));
    const uint8_t *edid = ddc_get_edid(v->ddc_monitor);
    if (edid) {
        memcpy(v->ddc1_edid, edid, sizeof(v->ddc1_edid));
        /* DDC1 carries the base block only. Adjust its checksum. */
        v->ddc1_edid[127] += v->ddc1_edid[126];
        v->ddc1_edid[126] = 0;
    }
    v->vga.svga.ramdac = v->ramdac;
    v->vga.svga.vsync_callback = verite_vsync;
    mem_mapping_add(&v->linear, 0, 0, linear_read, linear_readw, linear_readl,
                    linear_write, linear_writew, linear_writel, NULL, MEM_MAPPING_EXTERNAL, v);
    mem_mapping_add(&v->banked, 0xa0000, 0x10000, banked_read, NULL, NULL,
                    banked_write, NULL, NULL, NULL, MEM_MAPPING_EXTERNAL, v);
    pci_add_card(PCI_ADD_NORMAL, verite_pci_read, verite_pci_write, v, &v->pci_slot);
    verite_reset(v);
    timer_add(&v->timer, verite_timer, v, 0);
    timer_set_delay_u64(&v->timer, TICK_US * TIMER_USEC);
    return v;

fail_board:
#ifdef RDV2X_THREADED_PIXELS
    rdv_pixel_worker_destroy(v->board.pixel_worker);
    v->board.pixel_worker = NULL;
#endif
    rdv_board_bus_destroy(&v->board);
fail_svga:
    timer_disable(&v->vga.svga.timer);
    mem_mapping_disable(&v->vga.svga.mapping);
    svga_close(&v->vga.svga);
fail_rom:
    mem_mapping_disable(&v->bios.mapping);
    free(v->bios.rom);
fail:
    free(v->word_colors);
    free(v);
    return NULL;
}

static void
verite_close(void *priv)
{
    verite_t *v = priv;
    timer_disable(&v->timer);
    timer_disable(&v->vga.svga.timer);
    mem_mapping_disable(&v->vga.svga.mapping);
    verite_decode(v, 0);
    mem_mapping_disable(&v->linear);
    mem_mapping_disable(&v->banked);
    mem_mapping_disable(&v->bios.mapping);
    v->board.interrupt_enable = 0;
    verite_irq(v);
    if (getenv("RVUX_DMA_PROFILE")) {
        rdv_board_jit_profile stats;
        if (rdv_board_jit_get_profile(&v->board, &stats))
            pclog("V1000 DMA profile: poll=%" PRIu64 " scalar=%" PRIu64 " board=%" PRIu64
                  " native_retired=%" PRIu64 "\n", stats.dma_poll_clocks, stats.dma_scalar_clocks,
                  v->board.clock, stats.native_retired);
    }
#ifdef RDV2X_THREADED_PIXELS
    rdv_pixel_worker_destroy(v->board.pixel_worker);
    v->board.pixel_worker = NULL;
#endif
    rdv_board_bus_destroy(&v->board);
    svga_close(&v->vga.svga);
    ddc_close(v->ddc_monitor);
    i2c_gpio_close(v->ddc_bus);
    free(v->bios.rom);
    free(v->word_colors);
    free(v);
}

#define VERITE_COMMON_CONFIG \
    RDV86_DYNAREC_CONFIG \
    { .name = "experimental_native_cache_timing", .description = "Model native RISC cache timing", \
      .type = CONFIG_BINARY | CONFIG_WARN_PERFORMANCE, .default_int = 0 }, \
    RDV86_RENDERING_CONFIG \
    RDV86_ADVANCED_CONFIG \
    RDV86_UNALIGNED_DMA_CONFIG \
    RDV86_ZERO_DMA_TERMINATOR_CONFIG \
    RDV86_RISC_COMPATIBILITY_CONFIG \
    RDV86_MULTIPASS_Z_CONFIG \
    { .name = "", .description = "", .type = CONFIG_END }

static const device_config_t verite_config[] = {
    RDV86_GRAPHICS_CONFIG
    { .name = "memory", .description = "Memory size", .type = CONFIG_SELECTION, .default_int = 4,
      .selection = { { .description = "2 MB", .value = 2 }, { .description = "4 MB", .value = 4 },
                     { .description = "" } } },
    VERITE_COMMON_CONFIG
};

static const device_config_t ct6240_config[] = {
    RDV86_GRAPHICS_CONFIG
    VERITE_COMMON_CONFIG
};

const device_t verite_v1000_device = {
    .name = "Rendition Vérité V1000",
    .internal_name = "verite_v1000",
    .flags = DEVICE_PCI,
    .init = verite_init,
    .close = verite_close,
    .reset = verite_reset,
    .available = verite_available,
    .speed_changed = verite_speed_changed,
    .force_redraw = verite_redraw,
    .config = verite_config
};

const device_t creative_ct6240_device = {
    .name = "Creative 3D Blaster PCI (CT6240)",
    .internal_name = "creative_ct6240",
    .flags = DEVICE_PCI,
    .local = VERITE_CREATIVE_CT6240,
    .init = verite_init,
    .close = verite_close,
    .reset = verite_reset,
    .available = ct6240_available,
    .speed_changed = verite_speed_changed,
    .force_redraw = verite_redraw,
    .config = ct6240_config
};
