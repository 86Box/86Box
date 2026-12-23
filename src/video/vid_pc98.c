/*
 * 86Box integration for the PC-9801 video core.
 *
 * This device maps the standard low-resolution PC-98 video apertures and I/O
 * ports, and loads the PC-9801VX banked IPL plus a 0x46800-byte font
 * dump.  The VX exposes a 96 KiB CPU window into a 192 KiB IPL region: bank 0
 * contains the ITF reset firmware, bank 1 the main BIOS.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pic.h>
#include <86box/rom.h>
#include <86box/pc98_log.h>
#include <86box/pc98_rom.h>
#include <86box/pc98_bios_patch.h>
#include <86box/sound.h>
#include <86box/timer.h>
#include <86box/nvr.h>
#include <86box/vid_cga.h>
#include <86box/vid_pc98.h>
#include "vid_s3_pc98.h"
#include "vid_cl54xx_pc98.h"
#include <86box/vid_pc98_wab.h>
#include <86box/video.h>
#include <86box/ui.h>
#include "cpu.h"
#include <limits.h>
#include "vid_pc98_internal.h"

#define PC98_FONT_PATH            "roms/machines/pc9801/font.rom"
#define PC98_KANJI_X01_PATH       "roms/machines/pc9801/24256c-x01.bin"
#define PC98_KANJI_X02_PATH       "roms/machines/pc9801/24256c-x02.bin"
#define PC98_KANJI_X03_PATH       "roms/machines/pc9801/24256c-x03.bin"
#define PC98_KANJI_X04_PATH       "roms/machines/pc9801/24256c-x04.bin"
#define PC9821AP2_BACKUP_RAM_FILE "pc9821ap2_sram.nvr"
#define PC9801BX4_BACKUP_RAM_FILE "pc9801bx4_sram.nvr"
#define PC9821XE10_BACKUP_RAM_FILE "pc9821xe10_sram.nvr"
#define PC9821AP2_MEMSW_FILE      "pc9821ap2_memsw.nvr"
#define PC9821AN_BACKUP_RAM_FILE  "pc9821an_sram.nvr"
#define PC9821AN_MEMSW_FILE       "pc9821an_memsw.nvr"
#define PC98_MEMSW_FILE           "pc98_memsw.nvr"

static void pc98_ap2_apply_sound_switch(pc98_86box_t *d);
static void pc98_gdc_schedule(pc98_86box_t *d);
static void pc98_vram_begin(pc98_86box_t *d, unsigned index, int write);
static void pc98_gdc_stall(pc98_86box_t *d, unsigned index, uint32_t clocks);

static void
pc98_graph_write(pc98_plane_map_t *m, uint16_t off,
                 uint16_t val, uint16_t mask)
{
    uint16_t        before[4];
    const uint16_t *captured = NULL;
    if (m->dev->vram_write_read) {
        pc98_gvram_capture(&m->dev->core, off, before);
        captured = before;
        pc98_gdc_stall(m->dev, 1, 2); /* Write follows the captured read. */
    }
    pc98_gvram_write16_latched(&m->dev->core, m->plane, off, val, mask, captured);
}

static void
pc98_vram_end(pc98_86box_t *d, unsigned index)
{
    upd7220_t *g = index ? &d->core.graph_gdc : &d->core.text_gdc;
    if (g->host_bus_requested) {
        upd7220_host_bus_end(g);
        pc98_gdc_schedule(d);
    }
}

static uint8_t
tvram_read_lane(uint32_t addr, pc98_86box_t *d)
{
    uint32_t off = (addr - 0xa0000u) & 0x3fffu;

    /* A3FE2-A3FFF is the firmware memory-switch window.  It occupies the
     * low byte of each word; the high byte remains the ordinary nonexistent
     * attribute lane. */
    if (off >= 0x3fe2u) {
        if (off & 1u)
            return 0xff;
        return d->core.memsw[(off >> 1) & 0x0fu];
    }

    /* Attribute RAM has no odd byte lane on real PC-98 hardware. */
    if (off >= 0x2000u && (off & 1u))
        return 0xff;

    uint16_t w = d->core.tvram[(off >> 1) & 0x1fffu];
    return (off & 1u) ? (uint8_t) (w >> 8) : (uint8_t) w;
}

static uint8_t
tvram_rb(uint32_t addr, void *priv)
{
    pc98_86box_t *d = priv;
    pc98_vram_begin(d, 0, 0);
    uint8_t value = tvram_read_lane(addr, d);
    pc98_vram_end(d, 0);
    return value;
}

static uint16_t
tvram_rw(uint32_t addr, void *priv)
{
    pc98_86box_t *d = priv;
    if (addr & 1u) {
        uint8_t lo = tvram_rb(addr, priv);
        return (uint16_t) (lo | ((uint16_t) mem_readb_phys(addr + 1u) << 8));
    }
    pc98_vram_begin(d, 0, 0);
    uint16_t value = tvram_read_lane(addr, d) | ((uint16_t) tvram_read_lane(addr + 1u, d) << 8);
    pc98_vram_end(d, 0);
    return value;
}

static void
tvram_write_lane(uint32_t addr, uint8_t val, pc98_86box_t *d)
{
    uint32_t off = (addr - 0xa0000u) & 0x3fffu;
    if (off >= 0x3fe2u) {
        if (!(off & 1u) && d->core.video_ff[6]) {
            const unsigned index = (off >> 1) & 0x0fu;
            if ((d->core.model == PC98_MODEL_AP2) && (d->core.memsw[index] != val))
                d->memsw_dirty = 1;
            d->core.memsw[index] = val;
        }
        return;
    }
    if (off >= 0x2000u && (off & 1u))
        return;

    uint16_t *p = &d->core.tvram[(off >> 1) & 0x1fffu];
    if (off & 1u)
        *p = (uint16_t) ((*p & 0x00ffu) | ((uint16_t) val << 8));
    else
        *p = (uint16_t) ((*p & 0xff00u) | val);
}

static void
tvram_wb(uint32_t addr, uint8_t val, void *priv)
{
    pc98_86box_t *d = priv;
    pc98_vram_begin(d, 0, 1);
    tvram_write_lane(addr, val, d);
    pc98_vram_end(d, 0);
}

static void
tvram_ww(uint32_t addr, uint16_t val, void *priv)
{
    pc98_86box_t *d = priv;
    if (addr & 1u) {
        tvram_wb(addr, (uint8_t) val, priv);
        mem_writeb_phys(addr + 1u, (uint8_t) (val >> 8));
        return;
    }
    pc98_vram_begin(d, 0, 1);
    tvram_write_lane(addr, (uint8_t) val, d);
    tvram_write_lane(addr + 1u, (uint8_t) (val >> 8), d);
    pc98_vram_end(d, 0);
}

static uint8_t
cg_rb(uint32_t addr, void *priv)
{
    pc98_86box_t *d = priv;
    return pc98_cg_window_read(&d->core, addr - 0xa4000u);
}

static uint16_t
cg_rw(uint32_t addr, void *priv)
{
    return (uint16_t) (cg_rb(addr, priv) | ((uint16_t) cg_rb(addr + 1u, priv) << 8));
}

static void
cg_wb(uint32_t addr, uint8_t val, void *priv)
{
    pc98_86box_t *d = priv;
    pc98_cg_window_write(&d->core, addr - 0xa4000u, val);
}

static void
cg_ww(uint32_t addr, uint16_t val, void *priv)
{
    /* Model the word access as the two CPU byte-lane cycles the hardware
     * sees.  For ordinary Kanji they select opposite halves; for 56xx/57xx
     * PCG both lanes use the A5h L/R latch and therefore target the same
     * selected half. */
    cg_wb(addr, (uint8_t) val, priv);
    cg_wb(addr + 1u, (uint8_t) (val >> 8), priv);
}

static int
gvram_ems_plane(const pc98_plane_map_t *m)
{
    return (m->plane == PC98_PLANE_R) || (m->plane == PC98_PLANE_G);
}

static uint32_t
gvram_ems_offset(const pc98_plane_map_t *m, uint32_t addr)
{
    /* 0x43F=0x22 selects a 64 KiB EMS window at B0000-BFFFF.  The R
     * plane occupies the first half and the G plane the second half. */
    return ((m->plane == PC98_PLANE_G) ? 0x8000u : 0u) + (addr & 0x7fffu);
}

static void
pc98_pegc_sync_linear_map(pc98_86box_t *d)
{
    if (!d->core.has_pegc)
        return;

    if (d->core.pegc_linear_enabled) {
        mem_mapping_enable(&d->gvram_map[4]);
        mem_mapping_enable(&d->gvram_map[5]);
    } else {
        mem_mapping_disable(&d->gvram_map[4]);
        mem_mapping_disable(&d->gvram_map[5]);
    }
    flushmmucache();
}

static uint8_t
gvram_rb(uint32_t addr, void *priv)
{
    pc98_plane_map_t *m = (pc98_plane_map_t *) priv;

    if (m->dev->core.ems_selected && gvram_ems_plane(m))
        return m->dev->ems[gvram_ems_offset(m, addr)];

    if (m->dev->core.has_pegc && m->dev->core.pegc_palette_active) {
        if (m->plane == 3)
            return pc98_pegc_mmio_read8(&m->dev->core, addr & 0x7fffu);
        return pc98_pegc_vram_read8(&m->dev->core, addr - 0xa8000u);
    }

    pc98_vram_begin(m->dev, 1, 0);
    uint16_t off   = (uint16_t) (addr & 0x7fffu);
    uint8_t  value = pc98_gvram_read8(&m->dev->core, m->plane, off);
    pc98_vram_end(m->dev, 1);
    return value;
}

static uint16_t
gvram_rw(uint32_t addr, void *priv)
{
    pc98_plane_map_t *m = (pc98_plane_map_t *) priv;

    if (m->dev->core.ems_selected && gvram_ems_plane(m)) {
        uint32_t off = gvram_ems_offset(m, addr);
        uint8_t  lo  = m->dev->ems[off];
        uint8_t  hi  = (off < 0xffffu) ? m->dev->ems[off + 1u] : 0u;
        return (uint16_t) (lo | ((uint16_t) hi << 8));
    }

    if (m->dev->core.has_pegc && m->dev->core.pegc_palette_active) {
        if (m->plane == 3)
            return pc98_pegc_mmio_read16(&m->dev->core, addr & 0x7fffu);
        return pc98_pegc_vram_read16(&m->dev->core, addr - 0xa8000u);
    }

    if (addr & 1) {
        /* The VX has a 16-bit bus: an unaligned word is two byte cycles.
         * Dispatch the second cycle through its actual aperture, including
         * accesses crossing a plane or ROM boundary. */
        uint8_t lo = gvram_rb(addr, priv);
        uint8_t hi = mem_readb_phys(addr + 1u);
        return (uint16_t) (lo | ((uint16_t) hi << 8));
    }
    pc98_vram_begin(m->dev, 1, 0);
    uint16_t off   = (uint16_t) ((addr & 0x7fffu) >> 1);
    uint16_t value = pc98_gvram_read16(&m->dev->core, m->plane, off, 0xffff);
    pc98_vram_end(m->dev, 1);
    return value;
}

static uint32_t
gvram_rl(uint32_t addr, void *priv)
{
    pc98_plane_map_t *m = (pc98_plane_map_t *) priv;

    if (m->dev->core.has_pegc && m->dev->core.pegc_palette_active && !(m->dev->core.ems_selected && gvram_ems_plane(m))) {
        if (m->plane == 3)
            return pc98_pegc_mmio_read32(&m->dev->core, addr & 0x7fffu);
        return pc98_pegc_vram_read32(&m->dev->core, addr - 0xa8000u);
    }

    return (uint32_t) gvram_rw(addr, priv) | ((uint32_t) gvram_rw(addr + 2u, priv) << 16);
}

static void
gvram_wb(uint32_t addr, uint8_t val, void *priv)
{
    pc98_plane_map_t *m = (pc98_plane_map_t *) priv;

    if (m->dev->core.ems_selected && gvram_ems_plane(m)) {
        m->dev->ems[gvram_ems_offset(m, addr)] = val;
        return;
    }

    if (m->dev->core.has_pegc && m->dev->core.pegc_palette_active) {
        if (m->plane == 3) {
            const bool prev_linear = m->dev->core.pegc_linear_enabled;
            pc98_pegc_mmio_write8(&m->dev->core, addr & 0x7fffu, val);
            if (prev_linear != m->dev->core.pegc_linear_enabled)
                pc98_pegc_sync_linear_map(m->dev);
        } else {
            pc98_pegc_vram_write8(&m->dev->core, addr - 0xa8000u, val);
        }
        return;
    }

    pc98_vram_begin(m->dev, 1, 1);
    uint16_t off = (uint16_t) (addr & 0x7fffu);
    pc98_graph_write(m, off >> 1, (off & 1) ? (uint16_t) val << 8 : val,
                     (off & 1) ? 0xff00 : 0x00ff);
    pc98_vram_end(m->dev, 1);
}

static void
gvram_ww(uint32_t addr, uint16_t val, void *priv)
{
    pc98_plane_map_t *m = (pc98_plane_map_t *) priv;

    if (m->dev->core.ems_selected && gvram_ems_plane(m)) {
        uint32_t off = gvram_ems_offset(m, addr);
        m->dev->ems[off] = (uint8_t) val;
        if (off < 0xffffu)
            m->dev->ems[off + 1u] = (uint8_t) (val >> 8);
        return;
    }

    if (m->dev->core.has_pegc && m->dev->core.pegc_palette_active) {
        if (m->plane == 3) {
            const bool prev_linear = m->dev->core.pegc_linear_enabled;
            pc98_pegc_mmio_write16(&m->dev->core, addr & 0x7fffu, val);
            if (prev_linear != m->dev->core.pegc_linear_enabled)
                pc98_pegc_sync_linear_map(m->dev);
        } else {
            pc98_pegc_vram_write16(&m->dev->core, addr - 0xa8000u, val);
        }
        return;
    }

    if (addr & 1) {
        gvram_wb(addr, (uint8_t) val, priv);
        mem_writeb_phys(addr + 1u, (uint8_t) (val >> 8));
        return;
    }
    pc98_vram_begin(m->dev, 1, 1);
    uint16_t off = (uint16_t) ((addr & 0x7fffu) >> 1);
    pc98_graph_write(m, off, val, 0xffff);
    pc98_vram_end(m->dev, 1);
}

static void
gvram_wl(uint32_t addr, uint32_t val, void *priv)
{
    pc98_plane_map_t *m = (pc98_plane_map_t *) priv;

    if (m->dev->core.has_pegc && m->dev->core.pegc_palette_active && !(m->dev->core.ems_selected && gvram_ems_plane(m))) {
        if (m->plane == 3) {
            const bool prev_linear = m->dev->core.pegc_linear_enabled;
            pc98_pegc_mmio_write32(&m->dev->core, addr & 0x7fffu, val);
            if (prev_linear != m->dev->core.pegc_linear_enabled)
                pc98_pegc_sync_linear_map(m->dev);
        } else {
            pc98_pegc_vram_write32(&m->dev->core, addr - 0xa8000u, val);
        }
        return;
    }

    gvram_ww(addr, (uint16_t) val, priv);
    gvram_ww(addr + 2u, (uint16_t) (val >> 16), priv);
}

static uint8_t
ext_gvram_rb(uint32_t addr, void *priv)
{
    pc98_plane_map_t *m = (pc98_plane_map_t *) priv;
    return m->dev->core.ext_gvram[addr & 0x7ffffu];
}

static uint16_t
ext_gvram_rw(uint32_t addr, void *priv)
{
    pc98_plane_map_t *m   = (pc98_plane_map_t *) priv;
    const uint32_t    off = addr & 0x7ffffu;
    if (off <= 0x7fffeu) {
        return (uint16_t) (m->dev->core.ext_gvram[off] |
                           ((uint16_t) m->dev->core.ext_gvram[off + 1u] << 8));
    }
    return (uint16_t) (ext_gvram_rb(addr, priv) | ((uint16_t) ext_gvram_rb(addr + 1u, priv) << 8));
}

static uint32_t
ext_gvram_rl(uint32_t addr, void *priv)
{
    pc98_plane_map_t *m   = (pc98_plane_map_t *) priv;
    const uint32_t    off = addr & 0x7ffffu;
    if (off <= 0x7fffcu) {
        return (uint32_t) m->dev->core.ext_gvram[off] |
               ((uint32_t) m->dev->core.ext_gvram[off + 1u] << 8) |
               ((uint32_t) m->dev->core.ext_gvram[off + 2u] << 16) |
               ((uint32_t) m->dev->core.ext_gvram[off + 3u] << 24);
    }
    return (uint32_t) ext_gvram_rw(addr, priv) | ((uint32_t) ext_gvram_rw(addr + 2u, priv) << 16);
}

static void
ext_gvram_wb(uint32_t addr, uint8_t val, void *priv)
{
    pc98_plane_map_t *m                      = (pc98_plane_map_t *) priv;
    m->dev->core.ext_gvram[addr & 0x7ffffu] = val;
}

static void
ext_gvram_ww(uint32_t addr, uint16_t val, void *priv)
{
    pc98_plane_map_t *m   = (pc98_plane_map_t *) priv;
    const uint32_t    off = addr & 0x7ffffu;
    if (off <= 0x7fffeu) {
        m->dev->core.ext_gvram[off]      = (uint8_t) val;
        m->dev->core.ext_gvram[off + 1u] = (uint8_t) (val >> 8);
        return;
    }
    ext_gvram_wb(addr, (uint8_t) val, priv);
    ext_gvram_wb(addr + 1u, (uint8_t) (val >> 8), priv);
}

static void
ext_gvram_wl(uint32_t addr, uint32_t val, void *priv)
{
    pc98_plane_map_t *m   = (pc98_plane_map_t *) priv;
    const uint32_t    off = addr & 0x7ffffu;
    if (off <= 0x7fffcu) {
        m->dev->core.ext_gvram[off]      = (uint8_t) val;
        m->dev->core.ext_gvram[off + 1u] = (uint8_t) (val >> 8);
        m->dev->core.ext_gvram[off + 2u] = (uint8_t) (val >> 16);
        m->dev->core.ext_gvram[off + 3u] = (uint8_t) (val >> 24);
        return;
    }
    ext_gvram_ww(addr, (uint16_t) val, priv);
    ext_gvram_ww(addr + 2u, (uint16_t) (val >> 16), priv);
}

static uint8_t
pc98_inb(uint16_t port, void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;
    pc98_gdc_sync(d);
    uint8_t value = (port == 0x09a0u) ? pc98_video_ext2_ff_in(&d->core)
                                      : pc98_video_in8(&d->core, port);
    pc98_gdc_schedule(d);
    return value;
}

static void
pc98_page_changed(pc98_86box_t *d, uint8_t display, uint8_t cpu)
{
    if (d->core.model != PC98_MODEL_VX || !cpu_pc98_vx_bus_active() || !TIMER_USEC || (display == d->core.display_page && cpu == d->core.cpu_page))
        return;
    /* NEC Hardware p.188: 700-800 ns after a page switch on the dedicated
     * CRT used by this raster model. Round the upper bound to a CPU edge.
     * Standard-CRT mode's 1.2 us requires a separate raster/clock profile. */
    uint128_t clocks      = (uint128_t) TIMER_USEC * 800u;
    uint64_t  divisor     = 1000ULL << 32;
    d->vram_page_deadline = tsc + (uint64_t) ((clocks + divisor - 1) / divisor);
}

/* Report the graphics modes that C-bus window accelerators yield to. */
static void
pc98_gfx_mode_sync(const pc98_86box_t *d)
{
    pc98_gfx_mode_set((d->core.ex_video_ff[0x00] ? PC98_GFX_16COLOR : 0) |
                      (d->core.ex_video_ff[0x10] ? PC98_GFX_256COLOR : 0));
}

static void
pc98_outb(uint16_t port, uint8_t val, void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;
    pc98_gdc_sync(d);
    if ((port == 0x60 || port == 0x62 || port == 0xa0 || port == 0xa2) && TIMER_USEC) {
        /* Model the host interface pacing writes to each GDC at one byte
         * per four 2xWCLK cycles (NEC uPD7220/7220A User's Manual, 5-2).
         * The FIFO can still overflow while the command processor is busy. */
        unsigned index = port >= 0xa0;
        pc98_gdc_stall(d, index, d->gdc_write_wait[index]);
        d->gdc_write_wait[index] = 4;
    }
    if (port == 0x09a0u) {
        pc98_video_ext2_ff_out(&d->core, val);
    } else {
        uint8_t display = d->core.display_page, cpu = d->core.cpu_page;
        pc98_video_out8(&d->core, port, val);
        pc98_page_changed(d, display, cpu);
        if (port == 0x006au)
            pc98_gfx_mode_sync(d);
    }
    pc98_gdc_schedule(d);
}

static uint16_t
pc98_inw(uint16_t port, void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;
    pc98_gdc_sync(d);
    uint16_t value = pc98_video_in16(&d->core, port);
    pc98_gdc_schedule(d);
    return value;
}

static void
pc98_outw(uint16_t port, uint16_t val, void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;
    pc98_gdc_sync(d);
    uint8_t display = d->core.display_page, cpu = d->core.cpu_page;
    pc98_video_out16(&d->core, port, val);
    pc98_page_changed(d, display, cpu);
    pc98_gdc_schedule(d);
}

/*
 * BX4 BIOS shadow RAM.  There is no NEC documentation; this is what the ITF
 * (logical bank 4) does with it:
 *
 *   F800:01D3  0461h <- 0Eh, then copies F800:0 (32 KiB) to 9800:0 and
 *              E800:0 (64 KiB) to 8800:0: the 80000h-9FFFFh window now
 *              reaches E0000h-FFFFFh, so this fills the RAM under the BIOS.
 *   F800:0201  0461h <- 0Ch: the window reaches C0000h-DFFFFh (the IDE BIOS
 *              is copied to D8000h when F0h reports an IDE drive).
 *   F800:025B  053Dh <- 02h and the ITF checksums E800/F800 again: from now
 *              on E8000h-FFFFFh read the RAM copy.  0461h <- 08h (F800:0265)
 *              puts the window back on 80000h.
 *   F800:19DA  0461h <- 0Eh, and the ITF patches the copy: 98E8:0010 is the
 *              IDE drive mask the IDE BIOS later reads at F8E8:0010.
 *
 * So 0461h selects the window bank as (value & FEh) << 16, with 08h the
 * identity mapping, and 053Dh bit 1 shows the RAM at E8000h-FFFFFh in place of
 * the BIOS ROM whenever 043Dh selects the normal BIOS.  The other 053Dh bits
 * (2, 4, 6) are stored but not modelled.  The RAM is kept apart from the
 * 384 KiB hole backing that 86Box remaps to the top of memory.
 */
#define PC98_SHADOW_BASE       0x000c0000u
#define PC98_SHADOW_SIZE       0x00040000u
#define PC98_SHADOW_IPL_OFFSET (0x000e8000u - PC98_SHADOW_BASE)
#define PC98_WINDOW_BASE       0x00080000u
#define PC98_WINDOW_SIZE       0x00020000u
#define PC98_WINDOW_IDENTITY   0x08u
#define PC98_RAM_BIOS_E8000    0x02u
#define PC98_RAM_BIOS_D8000    0x10u

static uint32_t
pc98_window_target(const pc98_86box_t *d, uint32_t addr)
{
    return ((uint32_t) (d->window_bank & 0xfeu) << 16) + (addr & (PC98_WINDOW_SIZE - 1u));
}

static uint8_t
window_rb(uint32_t addr, void *priv)
{
    const pc98_86box_t *d      = (const pc98_86box_t *) priv;
    const uint32_t      target = pc98_window_target(d, addr);

    if ((target >= PC98_SHADOW_BASE) && (target < PC98_SHADOW_BASE + PC98_SHADOW_SIZE))
        return d->shadow_ram[target - PC98_SHADOW_BASE];
    return mem_readb_phys(target);
}

static uint16_t
window_rw(uint32_t addr, void *priv)
{
    return (uint16_t) (window_rb(addr, priv) | ((uint16_t) window_rb(addr + 1u, priv) << 8));
}

static uint32_t
window_rl(uint32_t addr, void *priv)
{
    return (uint32_t) window_rw(addr, priv) | ((uint32_t) window_rw(addr + 2u, priv) << 16);
}

static void
window_wb(uint32_t addr, uint8_t val, void *priv)
{
    pc98_86box_t  *d      = (pc98_86box_t *) priv;
    const uint32_t target = pc98_window_target(d, addr);

    if ((target >= PC98_SHADOW_BASE) && (target < PC98_SHADOW_BASE + PC98_SHADOW_SIZE))
        d->shadow_ram[target - PC98_SHADOW_BASE] = val;
    else
        mem_writeb_phys(target, val);
}

static void
window_ww(uint32_t addr, uint16_t val, void *priv)
{
    window_wb(addr, (uint8_t) val, priv);
    window_wb(addr + 1u, (uint8_t) (val >> 8), priv);
}

static void
window_wl(uint32_t addr, uint32_t val, void *priv)
{
    window_ww(addr, (uint16_t) val, priv);
    window_ww(addr + 2u, (uint16_t) (val >> 16), priv);
}

static void
window_bank_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;
    (void) port;

    d->window_bank = val;
    if ((val & 0xfeu) == PC98_WINDOW_IDENTITY)
        mem_mapping_disable(&d->window_map);
    else
        mem_mapping_enable(&d->window_map);
    flushmmucache();
}

static uint8_t
window_bank_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_86box_t *) priv)->window_bank;
}

static void
ram_bios_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;
    (void) port;

    /* On the An, the ITF sets bit 4 to copy the IDE BIOS (F800:1D71)
     * and again for the option ROM scan (F800:332A). Approximate the
     * D8000h window with the ROM itself until shadow RAM is modelled. */
    if ((d->core.model == PC98_MODEL_AP2) && ((val ^ d->ram_bios_ctrl) & PC98_RAM_BIOS_D8000)) {
        if (val & PC98_RAM_BIOS_D8000)
            mem_mapping_enable(&d->ide_bios_map);
        else
            mem_mapping_disable(&d->ide_bios_map);
    }
    d->ram_bios_ctrl = val;
    flushmmucache();
}

static uint8_t
ram_bios_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_86box_t *) priv)->ram_bios_ctrl;
}

static void
window_a_bank_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;
    (void) port;

    d->window_a_bank = val & 0xfeu;
    flushmmucache();
}

static uint8_t
window_a_bank_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_86box_t *) priv)->window_a_bank;
}

static void
vram_detach_apply(pc98_86box_t *d)
{
    const int attach = !(d->vram_detach & 1u);

    if (attach) {
        mem_mapping_enable(&d->tvram_map);
        for (unsigned i = 0; i < 4u; i++)
            mem_mapping_enable(&d->gvram_map[i]);
    } else {
        mem_mapping_disable(&d->tvram_map);
        for (unsigned i = 0; i < 4u; i++)
            mem_mapping_disable(&d->gvram_map[i]);
    }
    flushmmucache();
}

static uint8_t
vram_detach_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_86box_t *) priv)->vram_detach & 1u;
}

static void
vram_detach_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;
    (void) port;

    d->vram_detach = val & 1u;
    vram_detach_apply(d);
}

static uint8_t
display_relay_in(uint16_t port, void *priv)
{
    (void) port;
    return (uint8_t) (0xfcu | (((const pc98_86box_t *) priv)->display_relay & 0x03u));
}

static void
display_relay_out(uint16_t port, uint8_t val, void *priv)
{
    (void) port;
    ((pc98_86box_t *) priv)->display_relay = val & 0x03u;
}

static uint8_t
ipl_rb(uint32_t addr, void *priv)
{
    pc98_86box_t *d   = (pc98_86box_t *) priv;
    uint32_t      off = pc98_ipl_window_offset(addr);
    if (!d->ipl || off >= PC98_IPL_WINDOW_SIZE)
        return 0xff;
    if (d->firmware_banks && d->flash_bank < 8 && off >= 0x10000u)
        return d->firmware_banks[d->flash_bank * PC98_BX4_BANK_SIZE + off - 0x10000u];
    if (d->shadow_ram && d->ipl_bank && (d->ram_bios_ctrl & PC98_RAM_BIOS_E8000))
        return d->shadow_ram[PC98_SHADOW_IPL_OFFSET + off];
    return d->ipl[(uint32_t) d->ipl_bank * PC98_IPL_WINDOW_SIZE + off];
}

static uint16_t
ipl_rw(uint32_t addr, void *priv)
{
    return (uint16_t) (ipl_rb(addr, priv) | ((uint16_t) ipl_rb(addr + 1u, priv) << 8));
}

static uint32_t
ipl_rl(uint32_t addr, void *priv)
{
    return (uint32_t) ipl_rw(addr, priv) | ((uint32_t) ipl_rw(addr + 2u, priv) << 16);
}

/* The onboard IDE interface's BIOS (hdc_ide_pc98.c maps none of its own):
 * 8 KiB of the machine's flash at D8000h. On the Ap2 it is the first 8 KiB of
 * logical bank 3, an expansion-ROM image with 55h AAh at offset 9 that sums to
 * 00h; its own code puts it at segment D800h in normal mode (bank 3 offset
 * 0C79h). Not modelled: the hi-res placement at E6000h/E8000h (port 063Dh
 * bit 1). Other models map nothing until their copy has been located. */
#define PC98_IDE_BIOS_BASE 0x000d8000u
#define PC98_IDE_BIOS_SIZE 0x2000u

static const uint8_t *
pc98_ide_bios_find(const pc98_86box_t *d)
{
    const uint8_t *bios;
    uint8_t        sum = 0;

    /* The BX4's bank 3 is the same kind of image (55h AAh at offset 9,
     * 8 KiB summing to 00h). */
    if (!d->firmware_banks ||
        ((d->core.model != PC98_MODEL_AP2) && (d->core.model != PC98_MODEL_BX4)))
        return NULL;

    bios = d->firmware_banks + 3u * PC98_BX4_BANK_SIZE;
    for (uint32_t i = 0; i < PC98_IDE_BIOS_SIZE; i++)
        sum += bios[i];
    if ((bios[9] != 0x55u) || (bios[10] != 0xaau) || (sum != 0u))
        return NULL;

    return bios;
}

static uint8_t
ide_bios_rb(uint32_t addr, void *priv)
{
    const pc98_86box_t *d = (const pc98_86box_t *) priv;
    return d->ide_bios[addr & (PC98_IDE_BIOS_SIZE - 1u)];
}

static uint16_t
ide_bios_rw(uint32_t addr, void *priv)
{
    return (uint16_t) (ide_bios_rb(addr, priv) | ((uint16_t) ide_bios_rb(addr + 1u, priv) << 8));
}

static uint32_t
ide_bios_rl(uint32_t addr, void *priv)
{
    return (uint32_t) ide_bios_rw(addr, priv) | ((uint32_t) ide_bios_rw(addr + 2u, priv) << 16);
}

static void
pc98_install_ide_bios(pc98_86box_t *d)
{
    d->ide_bios = pc98_ide_bios_find(d);
    if (!d->ide_bios)
        return;

    mem_mapping_add(&d->ide_bios_map, PC98_IDE_BIOS_BASE, PC98_IDE_BIOS_SIZE,
                    ide_bios_rb, ide_bios_rw, ide_bios_rl, NULL, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, d);

    if ((d->core.model == PC98_MODEL_AP2) && (pc98_board_variant == PC98_VARIANT_AN)) {
        mem_mapping_disable(&d->ide_bios_map);
        io_sethandler(0x053d, 1, ram_bios_in, NULL, NULL, ram_bios_out, NULL, NULL, d);
    }
}

/*
 * BX4 flash window select, port 063Ch.  The BX4 shows one 16 KiB half of a
 * flash bank at D8000h-DBFFFh: bit 0 picks logical bank 0 (1) or the IDE
 * BIOS in bank 3 (0), and with bank 0 bit 1 picks its upper half.  There is
 * no NEC documentation; this is what the firmware does with it:
 *
 *   - The system BIOS's PCI BIOS gates (bank 6 offsets 56C3h and 56D2h, the
 *     targets of the F000:560Ch/560Fh jump table) read 063Ch, clear bit 1,
 *     set bit 0 and far-jump to D800:0018h (AH=CCh) or D800:001Bh (AH=B1h),
 *     the bank-0 PCI BIOS dispatchers, restoring 063Ch on the way out.  The
 *     BIOS32 service directory (_32_ at bank 6 offset 4C40h) enters through
 *     the same gates.
 *   - The ACFG gate (bank 6 offset 5672h, F560:0018h) sets bit 0, copies
 *     BL bit 0 to bit 1 and far-calls the pointer at 0000:04ACh.
 *     F560:0015h enters it with BL = 1 and D800:000Ch (so 03h); POST does
 *     this once, from FD80:2690h, before the option-ROM scan.  The
 *     upper half of bank 0 is NEC's ACFG (C-bus plug and play) ROM: its
 *     000Ch entry copies 16 KiB from D800:0000h to 4000:0000h, i.e. itself,
 *     runs the copy, then switches to 01h for 3 KiB of the PCI BIOS
 *     (bank 0 offsets 4133h-418Dh) and back to 03h.  Its 0018h entry is a
 *     PnP-BIOS style dispatcher (function 40h, else 82h), which the IDE BIOS
 *     and the bank-0 halves reach through the shared gate at offset 003Ah
 *     that sets 03h and jumps to D800:0018h.
 *   - The BIOS's IDE BIOS data reader (bank 6 offset 6000h) writes 00h and
 *     reads IDE BIOS tables at D9C0h.  With no IDE device the ITF leaves 01h
 *     (bank 4 offset 0231h), which hides the IDE BIOS from the option-ROM
 *     scan.
 *
 * So 01h shows the PCI BIOS, 03h the ACFG ROM, and 00h/02h the IDE BIOS.
 * Neither bank-0 half is an option ROM at D8000h (the ACFG ROM's 55AAh sits
 * at offset 4009h, i.e. at its offset 0009h only while 03h is selected,
 * which the scan never sees).  The IDE BIOS work RAM at DA000h-DBFFFh stays
 * in front of the window while its 1E8Eh gate is open; the real-mode PCI
 * BIOS functions (bank 0 offsets 065Eh and 02EFh-03BCh) are below DA000h.
 */
#define PC98_FLASH_WINDOW_BASE 0x000d8000u
#define PC98_FLASH_WINDOW_SIZE 0x00004000u
#define PC98_FLASH_WINDOW_INIT 0xfeu

static uint8_t
pci_bios_rb(uint32_t addr, void *priv)
{
    const pc98_86box_t *d = (const pc98_86box_t *) priv;
    /* 063Ch bit 1: the upper half of bank 0 (the ACFG ROM). */
    const uint32_t      half = (d->flash_window & 0x02u) ? PC98_FLASH_WINDOW_SIZE : 0u;
    return d->firmware_banks[half + (addr & (PC98_FLASH_WINDOW_SIZE - 1u))];
}

static uint16_t
pci_bios_rw(uint32_t addr, void *priv)
{
    return (uint16_t) (pci_bios_rb(addr, priv) | ((uint16_t) pci_bios_rb(addr + 1u, priv) << 8));
}

static uint32_t
pci_bios_rl(uint32_t addr, void *priv)
{
    return (uint32_t) pci_bios_rw(addr, priv) | ((uint32_t) pci_bios_rw(addr + 2u, priv) << 16);
}

static void
flash_window_update(pc98_86box_t *d)
{
    /* Bit 0: bank 0 (PCI BIOS or ACFG ROM) instead of the IDE BIOS. */
    if (d->flash_window & 0x01u)
        mem_mapping_enable(&d->pci_bios_map);
    else
        mem_mapping_disable(&d->pci_bios_map);
    flushmmucache();
}

static void
flash_window_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;
    (void) port;

    d->flash_window = val;
    flash_window_update(d);
}

static uint8_t
flash_window_in(uint16_t port, void *priv)
{
    (void) port;
    return ((const pc98_86box_t *) priv)->flash_window;
}

static void
ipl_bank_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;
    (void) port;
    if (((val & 0xf0u) == 0x00u || (val & 0xf0u) == 0x10u) && ((val & 0xedu) == 0x00u)) {
        uint8_t bank = (val >> 1) & 1u;
#if PC98_LOG_ENABLED
        if (bank != d->ipl_bank)
            pc98_log("[PC98] IPL bank %u -> %u (43D=%02X)\n", d->ipl_bank, bank, val);
#endif
        d->ipl_bank   = bank;
        d->flash_bank = 0xffu;
    }
}

static void
pc98_flash_bank_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_86box_t *d = priv;
    (void) port;
    /* getitf98's documented E0,E2,...EE logical bank selection at F8000h. */
    if ((val & 0xf1u) == 0xe0u)
        d->flash_bank = (val >> 1) & 7u;
    else if (PC98_MODEL_IS_486(d->core.model)) {
        if ((val & 0xf0) == 0x20)
            d->core.ems_selected = !!(val & 0x02);
    }
}

static void
pc98_ems_bank_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;
    (void) port;

    /* PC-98 B0000-BFFFF bank latch.  0x22 selects the 64 KiB EMS window;
     * 0x20 restores the normal graphics planes. */
    if (val == 0x20u)
        d->core.ems_selected = 0;
    else if (val == 0x22u)
        d->core.ems_selected = 1;
}

static int
load_font_from_rom_path(pc98_video_t *v)
{
    uint8_t                 *dump     = (uint8_t *) malloc(PC98_FONT_DUMP_SIZE);
    uint8_t                 *raw      = (uint8_t *) malloc(PC98_RAW_KANJI_SIZE);
    uint8_t                 *part     = (uint8_t *) malloc(0x8000u);
    static const char *const paths[4] = {
        PC98_KANJI_X01_PATH, PC98_KANJI_X02_PATH,
        PC98_KANJI_X03_PATH, PC98_KANJI_X04_PATH
    };
    int ok = 0;

    if (!dump || !raw || !part)
        goto done;
    if (!pc98_rom_read_exact(PC98_FONT_PATH, dump, PC98_FONT_DUMP_SIZE))
        goto done;

    /* Reproduce MAME's ROM_LOAD16_BYTE + ROM_CONTINUE layout.  X01/X02
     * supply even/odd bytes at 00000h and 20000h; X03/X04 do the same at
     * 40000h and 60000h. */
    memset(raw, 0xff, PC98_RAW_KANJI_SIZE);
    for (unsigned rom = 0; rom < 4u; rom++) {
        const size_t bank = (rom >> 1) ? 0x40000u : 0u;
        const size_t lane = rom & 1u;
        if (!pc98_rom_read_exact(paths[rom], part, 0x8000u))
            goto done;
        for (unsigned half = 0; half < 2u; half++)
            for (unsigned i = 0; i < 0x4000u; i++)
                raw[bank + half * 0x20000u + lane + i * 2u] = part[half * 0x4000u + i];
    }

    ok = pc98_video_install_font_set(v, dump, PC98_FONT_DUMP_SIZE,
                                     raw, PC98_RAW_KANJI_SIZE)
        == 0;
done:
    free(part);
    free(raw);
    free(dump);
    return ok;
}

uint8_t *
pc9801_video_load_font_rom(void)
{
    pc98_video_t *v    = calloc(1, sizeof(*v));
    uint8_t      *font = NULL;

    if (v && load_font_from_rom_path(v))
        font = v->font_rom;
    free(v);
    return font;
}

static const video_timings_t pc98_timings = {
    .type    = VIDEO_ISA,
    .write_b = 4,
    .write_w = 8,
    .write_l = 16,
    .read_b  = 4,
    .read_w  = 8,
    .read_l  = 16
};

/* The device that currently owns the display.
 *
 * pc98_init() can run more than once for a single emulator session - 86Box
 * initialises the machine again after its first pass - and each run registers
 * a frame timer that lives *inside* the device allocation.  A device that is
 * no longer current must not present: otherwise two timers fight over the
 * frame buffer, and the stale one, whose guest never runs, has display enable
 * clear and so blanks the screen every time it fires.  That is what left the
 * display dead until the first machine reset, which is where 86Box purges the
 * timer list.
 *
 * The check is a pointer comparison only.  A stale device may already have
 * been freed, so the callback must not touch it - and returning without
 * re-arming is what stops the timer for good. */
static pc98_86box_t *pc98_active = NULL;

pc98_86box_t *
pc98_active_display(void)
{
    return pc98_active;
}

static uint64_t
pc98_gdc_deadline(const pc98_86box_t *d, unsigned index,
                  uint32_t clocks)
{
    if (!clocks)
        return UINT64_MAX;
    uint128_t clock_denominator = (uint128_t) TIMER_USEC * (1000000u * pc98_gdc_clock_divisor(d, index));
    uint128_t numerator         = clocks * clock_denominator - d->gdc_clock_remainder[index];
    uint128_t denominator       = (uint128_t) pc98_dot_clock_hz(d) << 32;
    uint64_t  cpu_clocks        = (uint64_t) ((numerator + denominator - 1) / denominator);
    return cpu_clocks ? cpu_clocks : 1;
}

static void
pc98_gdc_schedule(pc98_86box_t *d)
{
    uint32_t text  = upd7220_next_event(&d->core.text_gdc);
    uint32_t graph = upd7220_next_event(&d->core.graph_gdc);
    timer_disable(&d->gdc_timer);
    if ((!text && !graph) || !TIMER_USEC)
        return;

    /* Round the deadline up to a CPU cycle, since the timer dispatcher uses
     * integer TSC timestamps. Preserve fractional GDC clocks between events. */
    uint64_t text_deadline  = pc98_gdc_deadline(d, 0, text);
    uint64_t graph_deadline = pc98_gdc_deadline(d, 1, graph);
    uint64_t cpu_clocks     = text_deadline < graph_deadline ? text_deadline : graph_deadline;
    timer_set_delay_u64(&d->gdc_timer, cpu_clocks << 32);
}

void
pc98_gdc_sync(pc98_86box_t *d)
{
    uint64_t elapsed = tsc >= d->gdc_last_tsc ? tsc - d->gdc_last_tsc : 0;
    d->gdc_last_tsc  = tsc;
    for (unsigned index = 0; index < 2; index++) {
        upd7220_t *g           = index ? &d->core.graph_gdc : &d->core.text_gdc;
        uint128_t  denominator = (uint128_t) TIMER_USEC * (1000000u * pc98_gdc_clock_divisor(d, index));
        uint128_t  previous    = d->gdc_clock_denominator[index];
        if (!previous)
            previous = (uint128_t) d->gdc_timer_usec * (1000000u * pc98_gdc_clock_divisor(d, index));
        if (previous) {
            uint128_t numerator           = ((uint128_t) elapsed << 32) * pc98_dot_clock_hz(d) + d->gdc_clock_remainder[index];
            uint64_t  clocks              = (uint64_t) (numerator / previous);
            d->gdc_clock_remainder[index] = numerator % previous;
            uint8_t wait = d->gdc_write_wait[index];
            if (wait)
                d->gdc_write_wait[index] = clocks >= wait ? 0 : (uint8_t) (wait - clocks);
            while (clocks) {
                uint32_t step = clocks > UINT32_MAX ? UINT32_MAX : (uint32_t) clocks;
                upd7220_advance(g, step);
                clocks -= step;
            }
            /* Preserve subclock phase when the CPU speed or graphics divider
             * changes. Normal execution carries the exact division remainder;
             * polling frequency therefore cannot accumulate clock drift. */
            if (previous != denominator) {
                uint128_t fraction            = (d->gdc_clock_remainder[index] << 32) / previous;
                d->gdc_clock_remainder[index] = (fraction * denominator) >> 32;
            }
        }
        d->gdc_clock_denominator[index] = denominator;
    }
    d->gdc_timer_usec = TIMER_USEC;
    pc98_gdc_schedule(d);
}

static void
pc98_gdc_stall(pc98_86box_t *d, unsigned index, uint32_t clocks)
{
    if (!clocks)
        return;
    uint64_t remaining = pc98_gdc_deadline(d, index, clocks);
    while (remaining) {
        int step = remaining > INT_MAX ? INT_MAX : (int) remaining;
        cpu_bus_stall(step);
        remaining -= step;
        pc98_gdc_sync(d);
    }
}

static void
pc98_vram_begin(pc98_86box_t *d, unsigned index, int write)
{
    pc98_gdc_sync(d);
    d->vram_write_read = 0;
    /* This host interface applies only to the stock VX 8/10 MHz 286.
     * Upgraded CPUs and later boards keep the pre-existing access path. */
    if (d->core.model != PC98_MODEL_VX || !cpu_pc98_vx_bus_active() || !TIMER_USEC)
        return;
    if (index) {
        while (d->vram_page_deadline > tsc) {
            uint64_t remaining = d->vram_page_deadline - tsc;
            cpu_bus_stall(remaining > INT_MAX ? INT_MAX : (int) remaining);
            pc98_gdc_sync(d);
        }
    }
    upd7220_t *g      = index ? &d->core.graph_gdc : &d->core.text_gdc;
    unsigned   phases = index ? pc98_gvram_access_phases(&d->core, write) : write ? PC98_VRAM_WRITE
                                                                                  : PC98_VRAM_READ;
    if (!phases) {
        /* CPU-source readback and shifter priming clock internal latches,
         * leaving the GDC memory bus available throughout. */
        pc98_gdc_stall(d, index, 2);
        return;
    }
    uint32_t finish = upd7220_host_bus_begin(g);
    pc98_gdc_stall(d, index, finish);

    /* The GDC manual defines two clocks per normal memory cycle, four for
     * RMW. Charger planes operate in parallel, not as four CPU accesses.
     * Using these costs for the external CPU glue is a model assumption;
     * CPU/display fetch slots and EGC-specific READY traces remain unverified. */
    d->vram_write_read = write && phases == (PC98_VRAM_READ | PC98_VRAM_WRITE);
    uint32_t cost      = d->vram_write_read ? 4 : 2;
    uint32_t wait      = upd7220_host_bus_wait(g, cost);
    pc98_gdc_stall(d, index, wait);
    pc98_gdc_stall(d, index, 2); /* Read or single write; RMW write follows. */
}

static void
pc98_gdc_tick(void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;
    if (d == pc98_active)
        pc98_gdc_sync(d);
}

static void
pc98_speed_changed(void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;
    if (!cpu_pc98_vx_bus_active())
        d->vram_page_deadline = 0;
    else if (d->gdc_timer_usec && d->gdc_timer_usec != TIMER_USEC && d->vram_page_deadline > tsc) {
        uint128_t remaining   = (uint128_t) (d->vram_page_deadline - tsc) * TIMER_USEC;
        d->vram_page_deadline = tsc + (uint64_t) ((remaining + d->gdc_timer_usec - 1) / d->gdc_timer_usec);
    }
    pc98_gdc_sync(d);
}

/* Port 09A8h: the horizontal scan rate, bit 0 set for 31.47 kHz, clear for
 * 24.83 kHz.  Both GDCs and the raster run from the selected dot clock, so
 * account the time spent so far at the old rate before switching. */
void
pc9801_video_set_display_freq(void *priv, uint8_t freq)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;
    if (!d)
        return;
    if (!((d->core.display_freq ^ freq) & 1u)) {
        d->core.display_freq = freq;
        return;
    }
    if (d == pc98_active && TIMER_USEC)
        pc98_gdc_sync(d);
    d->core.display_freq      = freq;
    d->raster_clock_remainder = 0;
    d->need_resize            = 1;
    if (d == pc98_active && TIMER_USEC)
        pc98_gdc_schedule(d);
}

void
pc9801_video_vrtc_reset(void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;
    if (!d)
        return;
    picintc(1u << 2);
    d->vrtc_armed = 1;
}

/* Undocumented 9801/9821 vol. 2, io_wab.txt, onboard interface FAA/FAB.
 * XF98_NECS3 uses the low 5Fh window. NEC's ACCMXX driver writes the high
 * address byte to register 02h for its F0/F4/F8/FC local-bus windows. */
static void
pc98_wab_update_windows(pc98_86box_t *d)
{
    const uint8_t page    = d->wab_regs[1];
    const uint8_t segment = d->wab_regs[2] & 0xfcu;
    const bool    enabled = (d->wab_regs[3] & 1u) != 0;
    const bool    high    = (segment & 0xf0u) == 0xf0u;
    const uint32_t prefix = high ? (uint32_t) segment << 24 : 0;
    uint32_t       base   = 0;

    if (page == 0x5f)
        base = 0xdf000;
    else if ((page & 0xe7) == 0x80 && (high || d->wab_regs[2] == 0))
        base = prefix | (0xf80000 + ((uint32_t) (page & 0x18) << 12));

    if (enabled && base)
        mem_mapping_set_addr(&d->wab_map, base, 0x1000);
    else
        mem_mapping_disable(&d->wab_map);

    /* A zero segment selects the 15 MB window. Keep it distinct from disabled. */
    s3_pc98_set_window(d->wab_gpu, enabled && (high || (base && !d->wab_regs[2])), prefix);
}

static uint8_t
pc98_wab_in(uint16_t port, void *priv)
{
    pc98_86box_t *d = priv;
    if (port == 0xfaa)
        return d->wab_index;
    if (d->wab_index == 0)
        return 0x12;
    return d->wab_index < sizeof(d->wab_regs) ? d->wab_regs[d->wab_index] : 0xff;
}

static void
pc98_wab_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_86box_t *d = priv;
    if (port == 0xfaa) {
        d->wab_index = val;
        return;
    }
    switch (d->wab_index) {
        case 1:
            d->wab_regs[1] = val;
            pc98_wab_update_windows(d);
            break;
        case 2:
            d->wab_regs[2] = val;
            pc98_wab_update_windows(d);
            break;
        case 3: {
            uint8_t changed = d->wab_regs[3] ^ val;
            d->wab_regs[3] = val & 3;
            if (changed & 1)
                pc98_wab_update_windows(d);
            if (changed & 2) {
                s3_pc98_select_output(d->wab_gpu, !!(val & 2));
                d->need_resize = 1;
            }
            break;
        }
        case 4:
            d->wab_regs[4] = val & 0x8c;
            break;
    }
}

static void
pc98_wab_reset(pc98_86box_t *d)
{
    d->wab_index = 0;
    memset(d->wab_regs, 0, sizeof(d->wab_regs));
    d->wab_regs[1] = 0x80;
    pc98_wab_update_windows(d);
    s3_pc98_select_output(d->wab_gpu, false);
}

/* Pass-through output, using the same override interface as the Voodoo. */
static void
pc98_set_override(void *priv, int val)
{
    pc98_86box_t *d = priv;

    if (d->output_override && !val) {
        d->need_resize = 1;
        video_force_resize_set_monitor(1, d->monitor);
    }
    d->output_override = !!val;
}

int
pc9801_video_firmware_available_for_model(pc98_model_t model)
{
    int have_ipl = pc98_ipl_available_for_model(model);
    return have_ipl && pc98_rom_has_size(PC98_FONT_PATH, PC98_FONT_DUMP_SIZE) && pc98_rom_has_size(PC98_KANJI_X01_PATH, 0x8000u) && pc98_rom_has_size(PC98_KANJI_X02_PATH, 0x8000u) && pc98_rom_has_size(PC98_KANJI_X03_PATH, 0x8000u) && pc98_rom_has_size(PC98_KANJI_X04_PATH, 0x8000u);
}

int
pc9801_video_firmware_available(void)
{
    return pc9801_video_firmware_available_for_model(PC98_MODEL_VX);
}

static int
pc98_available(void)
{
    return pc9801_video_firmware_available();
}

static int
pc9821ap2_available(void)
{
    return pc9801_video_firmware_available_for_model(PC98_MODEL_AP2);
}

static int
pc9821an_available(void)
{
    return pc9821an_ipl_available() && pc98_rom_has_size(PC98_FONT_PATH, PC98_FONT_DUMP_SIZE) && pc98_rom_has_size(PC98_KANJI_X01_PATH, 0x8000u) && pc98_rom_has_size(PC98_KANJI_X02_PATH, 0x8000u) && pc98_rom_has_size(PC98_KANJI_X03_PATH, 0x8000u) && pc98_rom_has_size(PC98_KANJI_X04_PATH, 0x8000u);
}

/* The A-Mate family's memory-switch NVR file. */
static const char *
pc98_ap2_memsw_file(void)
{
    return (pc98_board_variant == PC98_VARIANT_AN) ? PC9821AN_MEMSW_FILE : PC9821AP2_MEMSW_FILE;
}

static int
pc98_fonts_available(void)
{
    return pc98_rom_has_size(PC98_FONT_PATH, PC98_FONT_DUMP_SIZE) && pc98_rom_has_size(PC98_KANJI_X01_PATH, 0x8000u) && pc98_rom_has_size(PC98_KANJI_X02_PATH, 0x8000u) && pc98_rom_has_size(PC98_KANJI_X03_PATH, 0x8000u) && pc98_rom_has_size(PC98_KANJI_X04_PATH, 0x8000u);
}

/* The BX4 and the Xe10 share one ROM set. */
static int
pc98_bx4_available(void)
{
    return pc98_bx4_banks_available() && pc98_fonts_available();
}

/* The NVR file of a model's battery-backed CG backup RAM, or NULL. */
static const char *
pc98_backup_ram_file(pc98_model_t model)
{
    if (model == PC98_MODEL_AP2)
        return (pc98_board_variant == PC98_VARIANT_AN) ? PC9821AN_BACKUP_RAM_FILE : PC9821AP2_BACKUP_RAM_FILE;
    if (model == PC98_MODEL_BX4)
        return (pc98_board_variant == PC98_VARIANT_XE10) ? PC9821XE10_BACKUP_RAM_FILE : PC9801BX4_BACKUP_RAM_FILE;
    return NULL;
}

static void
pc98_backup_ram_save(pc98_86box_t *d)
{
    const char *file = pc98_backup_ram_file(d->core.model);

    if (!d->core.backup_ram_dirty || !file)
        return;
    FILE *f = nvr_fopen((char *) file, "wb");
    if (f) {
        (void) fwrite(d->backup_ram, 1, sizeof(d->backup_ram), f);
        fclose(f);
        d->core.backup_ram_dirty = false;
    }
}

/* The board's CG backup RAM select line.  The firmware releases it after each
 * access to its settings (and the BX4 PCI BIOS after each ESCD access), so
 * the contents are written out then: device close does not run on every
 * way out of the emulator. */
void
pc9801_video_set_cg_backup(void *priv, int select)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;

    if (!d)
        return;
    if (d->core.cg_backup_select && !select) {
        pc98_backup_ram_save(d);
        pc98_ap2_apply_sound_switch(d);
    }
    d->core.cg_backup_select = !!select;
}

/* The Ap2 memory switches sit in battery-backed RAM behind the tail of text
 * VRAM, so they keep their values across power cycles.  Whether POST then
 * keeps them is the guest's choice: SETUP's memory-switch option (DIP SW2-5)
 * makes the BIOS rewrite its defaults at every boot. */
static void
pc98_memsw_load(pc98_86box_t *d)
{
    /* MSW4 bit 3 (A3FEEh) defaults on for built-in FM sound. A saved
     * switch image takes precedence, even when the guest cleared it. */
    if ((d->core.model == PC98_MODEL_AP2) ||
        ((d->core.model == PC98_MODEL_DA) && machine_get_config_int("onboard_sound")))
        d->core.memsw[7] |= 0x08u;

    d->memsw_dirty = 0;
    if (d->core.model == PC98_MODEL_AP2) {
        uint8_t memsw[sizeof(d->core.memsw)];
        FILE   *f = nvr_fopen((char *) pc98_ap2_memsw_file(), "rb");

        if (!f)
            return;
        if (fread(memsw, 1, sizeof(memsw), f) == sizeof(memsw))
            memcpy(d->core.memsw, memsw, sizeof(memsw));
        fclose(f);
    } else {
        FILE   *fp = nvr_fopen(PC98_MEMSW_FILE, "rb");
        uint8_t buf[sizeof(d->core.memsw)];

        if (!fp)
            return;
        if (fread(buf, 1, sizeof(buf), fp) == sizeof(buf))
            memcpy(d->core.memsw, buf, sizeof(buf));
        fclose(fp);
    }
}

static int
pc98_memsw_save(pc98_86box_t *d)
{
    if (d->core.model == PC98_MODEL_AP2) {
        FILE *f = nvr_fopen((char *) pc98_ap2_memsw_file(), "wb");

        if (!f)
            return 0;
        const int ok = fwrite(d->core.memsw, 1, sizeof(d->core.memsw), f) == sizeof(d->core.memsw);
        fclose(f);
        return ok;
    } else {
        FILE *fp = nvr_fopen(PC98_MEMSW_FILE, "wb");

        if (!fp)
            return 0;
        const int ok = fwrite(d->core.memsw, 1, sizeof(d->core.memsw), fp) == sizeof(d->core.memsw);
        fclose(fp);
        return ok;
    }
}

void
pc9801_video_memsw_commit(void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;

    if (!d || (d->core.model != PC98_MODEL_AP2) || !d->memsw_dirty)
        return;

    if (pc98_memsw_save(d))
        d->memsw_dirty = 0;
    pc98_ap2_apply_sound_switch(d);
}

static void
pc98_ap2_apply_sound_switch(pc98_86box_t *d)
{
    if (!d || (d->core.model != PC98_MODEL_AP2))
        return;

    /* SETUP stores inverted sound bits at CG 5620h, line 4 (RAM 409h):
     * 0 = disabled, 2 = sound without BIOS, 3 = sound with BIOS.
     * The firmware treats the remaining encoding, 1, as 3. */
    const uint8_t sound = (uint8_t) ~d->backup_ram[0x409u] & 3u;
    pc98_86_set_internal_enabled(sound != 0);
    if (d->sound_bios) {
        if (sound & 1u)
            mem_mapping_enable(&d->sound_bios->mapping);
        else
            mem_mapping_disable(&d->sound_bios->mapping);
    }
}

static int
pc98_da_available(void)
{
    return pc9801_video_firmware_available_for_model(PC98_MODEL_DA);
}

static void *
pc98_init(const device_t *info)
{
    pc98_86box_t *d = (pc98_86box_t *) calloc(1, sizeof(*d));
    if (!d)
        return NULL;

    pc98_video_init(&d->core);

    if (!load_font_from_rom_path(&d->core)) {
        pc98_video_destroy(&d->core);
        free(d);
        return NULL;
    }

    d->core.model = (pc98_model_t) info->local;
    pc98_memsw_load(d);
    /* The BX4 has the PEGC too: its ITF turns on 256-colour mode (6Ah <- 07h,
     * 21h), sets E0102h = 1 and tests 512 KiB of linear VRAM at F00000h
     * (F800:1416, EXTENDED GVRAM ERROR if absent), and its BIOS switches to
     * 256 colours itself (bank 6 offsets 6231h and 7D4Fh, BDA 054Dh bit 7). */
    d->core.has_pegc = (d->core.model == PC98_MODEL_AP2) || (d->core.model == PC98_MODEL_BX4);

    d->odd_line_level = (uint16_t) ((machine_get_config_int("odd_line_brightness") * 256) / 100);
    d->ipl            = pc98_ipl_load_for_model(d->core.model);
    if (d->ipl && d->core.model == PC98_MODEL_BX4) {
        d->firmware_banks = pc98_bx4_banks_load();
        if (!d->firmware_banks) {
            free(d->ipl);
            d->ipl = NULL;
        }
    } else if (d->ipl && d->core.model == PC98_MODEL_AP2) {
        /* NULL with a separate itf.rom + bios.rom: 043Fh then selects nothing. */
        d->firmware_banks = pc9821ap2_banks_load();
    }
    if (!d->ipl) {
        pc98_video_destroy(&d->core);
        free(d);
        return NULL;
    }
    if (d->core.model == PC98_MODEL_DA && machine_get_config_int("skip_timer_checks") && pc98_bios_patch_da_timer(d->ipl + 0x10000u, 0x8000u) == PC98_BIOS_PATCH_UNSUPPORTED) {
        ui_msgbox_header(MBX_ERROR, "PC-9801DA BIOS timer patch",
                         "The loaded DA BIOS revision is not supported by the timer patch. "
                         "Disable Skip BIOS timer checks to start with the original firmware.");
        free(d->ipl);
        pc98_video_destroy(&d->core);
        free(d);
        return NULL;
    }
    if (device_get_config_int("linear_line_doubling")) {
        d->linear_graphics = malloc((PC98_MAX_LINES / 2u) * sizeof(*d->linear_graphics));
        if (!d->linear_graphics) {
            free(d->ipl);
            free(d->firmware_banks);
            pc98_video_destroy(&d->core);
            free(d);
            return NULL;
        }
        cga_interpolate_init();
    }
    d->ipl_bank   = 0; /* hardware reset enters the ITF bank */
    d->flash_bank = 0xffu;
#if PC98_LOG_ENABLED
    pc98_log("[PC98] IPL reset vector bytes:");
    for (unsigned i = 0; i < 16; i++)
        pc98_log(" %02X", d->ipl[0x17ff0u + i]);
    pc98_log("\n");
#endif
    d->core.ipl_rom  = d->ipl;
    d->core.ipl_size = PC98_IPL_REGION_SIZE;
    d->core.owns_ipl = 0;

    /* The Ap2 maps its CG backup RAM with SDIP 8E1Eh bit 2, the BX4 with
     * 18F2h index 17h bit 0 (both in pc98_board.c). */
    if (pc98_backup_ram_file(d->core.model)) {
        FILE *f = nvr_fopen((char *) pc98_backup_ram_file(d->core.model), "rb");
        if (!f || fread(d->backup_ram, 1, sizeof(d->backup_ram), f) != sizeof(d->backup_ram))
            memset(d->backup_ram, 0xff, sizeof(d->backup_ram));
        if (f)
            fclose(f);
        d->core.backup_ram = d->backup_ram;
    }

    /* VX presents a 0x18000 banked IPL window at E8000-FFFFF and mirrors the
     * same window at FE8000-FFFFFF for the 80286 reset vector. */
    mem_mapping_add(&d->ipl_low_map, 0x000e8000, PC98_IPL_WINDOW_SIZE,
                    ipl_rb, ipl_rw, ipl_rl, NULL, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, d);
    mem_mapping_add(&d->ipl_high_map, 0x00fe8000, PC98_IPL_WINDOW_SIZE,
                    ipl_rb, ipl_rw, ipl_rl, NULL, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, d);
    /* 32-bit upgrades fetch the reset vector at FFFFFFF0h. */
    if (PC98_MODEL_IS_486(d->core.model) || (is386 && !cpu_16bitbus))
        mem_mapping_add(&d->ipl_reset_map, 0xfffe8000u, PC98_IPL_WINDOW_SIZE,
                        ipl_rb, ipl_rw, ipl_rl, NULL, NULL, NULL,
                        NULL, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, d);

    if (d->core.model == PC98_MODEL_BX4) {
        d->shadow_ram = (uint8_t *) calloc(1, PC98_SHADOW_SIZE);
        if (d->shadow_ram) {
            d->window_bank = PC98_WINDOW_IDENTITY;
            mem_mapping_add(&d->window_map, PC98_WINDOW_BASE, PC98_WINDOW_SIZE,
                            window_rb, window_rw, window_rl,
                            window_wb, window_ww, window_wl,
                            NULL, MEM_MAPPING_INTERNAL, d); /* overrides conventional RAM */
            mem_mapping_disable(&d->window_map);
            io_sethandler(0x0461, 1, window_bank_in, NULL, NULL, window_bank_out, NULL, NULL, d);
            io_sethandler(0x053d, 1, ram_bios_in, NULL, NULL, ram_bios_out, NULL, NULL, d);
        }
    }
    d->window_a_bank = 0x0au;
    io_sethandler(0x0463, 1, (d->core.model == PC98_MODEL_BX4) ? window_a_bank_in : NULL, NULL, NULL,
                  window_a_bank_out, NULL, NULL, d);

    pc98_install_ide_bios(d);

    if ((d->core.model == PC98_MODEL_BX4) && d->firmware_banks) {
        /* Added before the onboard IDE device (machine init order), so the
         * IDE BIOS work RAM, when its gate is open, takes priority. */
        mem_mapping_add(&d->pci_bios_map, PC98_FLASH_WINDOW_BASE, PC98_FLASH_WINDOW_SIZE,
                        pci_bios_rb, pci_bios_rw, pci_bios_rl, NULL, NULL, NULL,
                        NULL, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM, d);
        mem_mapping_disable(&d->pci_bios_map);
        d->flash_window = PC98_FLASH_WINDOW_INIT;
        io_sethandler(0x063c, 1, flash_window_in, NULL, NULL, flash_window_out, NULL, NULL, d);
    }

    mem_mapping_add(&d->tvram_map, 0x000a0000, 0x4000,
                    tvram_rb, tvram_rw, NULL, tvram_wb, tvram_ww, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, d);
    mem_mapping_add(&d->cg_map, 0x000a4000, 0x1000,
                    cg_rb, cg_rw, NULL, cg_wb, cg_ww, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, d);

    static const uint32_t base[6] = { 0x000a8000, 0x000b0000, 0x000b8000, 0x000e0000, 0x00f00000, 0xfff00000};
    for (unsigned i = 0; i < 6; i++) {
        d->plane_map[i].dev   = d;
        d->plane_map[i].plane = (uint8_t) i;
        if (i >= 4) {
            if (d->core.has_pegc) {
                mem_mapping_add(&d->gvram_map[i], base[i], 0x80000,
                                ext_gvram_rb, ext_gvram_rw, ext_gvram_rl,
                                ext_gvram_wb, ext_gvram_ww, ext_gvram_wl,
                                NULL, MEM_MAPPING_EXTERNAL, &d->plane_map[i]);
                mem_mapping_disable(&d->gvram_map[i]);
            }
        } else {
            mem_mapping_add(&d->gvram_map[i], base[i], 0x8000,
                            gvram_rb, gvram_rw, gvram_rl, gvram_wb, gvram_ww, gvram_wl,
                            NULL, MEM_MAPPING_EXTERNAL, &d->plane_map[i]);
        }
    }

    /* Install only real video ports.  In particular the odd 71/73/75/77
     * ports are the motherboard PIT and must remain available. */
    {
        static const uint16_t vp[] = {
            0x0060, 0x0062, 0x0068, 0x006a, 0x006c, 0x006e,
            0x0070, 0x0072, 0x0074, 0x0076, 0x0078, 0x007a, 0x007c, 0x007e,
            0x00a0, 0x00a1, 0x00a2, 0x00a3, 0x00a4, 0x00a5, 0x00a6, 0x00a8, 0x00a9, 0x00aa, 0x00ac, 0x00ae
        };
        for (unsigned i = 0; i < sizeof(vp) / sizeof(vp[0]); i++)
            io_sethandler(vp[i], 1, pc98_inb, NULL, NULL, pc98_outb, NULL, NULL, d);

        io_sethandler(0x04a0, 0x10, pc98_inb, pc98_inw, NULL, pc98_outb, pc98_outw, NULL, d);

        io_sethandler(0x043d, 1, NULL, NULL, NULL, ipl_bank_out, NULL, NULL, d);
        if (d->core.model == PC98_MODEL_DA)
            io_sethandler(0x043f, 1, NULL, NULL, NULL, pc98_ems_bank_out, NULL, NULL, d);
        else if (PC98_MODEL_IS_486(d->core.model))
            io_sethandler(0x043f, 1, NULL, NULL, NULL, pc98_flash_bank_out, NULL, NULL, d);
        if (d->core.has_pegc) {
            io_sethandler(0x00a7, 1, pc98_inb, NULL, NULL, pc98_outb, NULL, NULL, d);
            io_sethandler(0x09a0, 1, pc98_inb, NULL, NULL, pc98_outb, NULL, NULL, d);
            io_sethandler(0x09a2, 1, pc98_inb, NULL, NULL, pc98_outb, NULL, NULL, d);
            io_sethandler(0x0eaa, 1, vram_detach_in, NULL, NULL, vram_detach_out, NULL, NULL, d);
        }
        if (d->core.model == PC98_MODEL_BX4)
            io_sethandler(0x0fac, 1, display_relay_in, NULL, NULL, display_relay_out, NULL, NULL, d);
    }

    d->monitor = video_monitor_pending;
    video_inform_card(NULL, &pc98_timings, VIDEO_FLAG_TYPE_SPECIAL, d->monitor);
    d->need_resize = 1;
    pc98_active    = d; /* this device now owns the display; see pc98_scan_tick */
    pc98_gfx_mode_sync(d);
    video_set_override_handler(d, pc98_set_override);
    d->vrtc_armed  = 1; /* The hardware produces one initial CRTV request. */
    timer_add(&d->scan_timer, pc98_scan_tick, d, 0);
    timer_add(&d->gdc_timer, pc98_gdc_tick, d, 0);
    pc98_arm_raster(d, 1000u);

    /* The BX4's GD5430 sits on the FAAh/FABh registers too, so a C-Bus WAB
     * replaces it rather than sharing those ports. */
    if ((d->core.model == PC98_MODEL_BX4) && (pc98_board_variant == PC98_VARIANT_BX4) && !pc98_wab_enabled &&
        device_get_config_int("onboard_gd5430"))
        d->onboard_gd5430 = device_add(&pc98_gd5430_onboard_device);

    if (d->core.model == PC98_MODEL_AP2 && !pc98_wab_enabled && device_get_config_int("onboard_s3")) {
        d->wab_gpu = device_add(&s3_pc9821ap2_device);
        if (d->wab_gpu) {
            s3_pc98_init_window(d->wab_gpu, &d->wab_map);
            pc98_wab_reset(d);
            io_sethandler(0xfaa, 2, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, d);
        }
    }

    /* Deliberately no frame is presented here.  Composing one would mean
     * blitting from inside machine initialisation, before the renderer is
     * guaranteed to have a target buffer or a running blit thread - a null
     * dereference in the first case and a wait that never completes in the
     * second.  need_resize makes the first scheduled frame establish the
     * geometry instead, which is a millisecond away. */
    if ((d->core.model == PC98_MODEL_AP2) && d->firmware_banks) {
        d->sound_bios = calloc(1, sizeof(*d->sound_bios));
        if (d->sound_bios && rom_init_data(d->sound_bios,
                                          d->firmware_banks + 0x0c000u,
                                          0xcc000u, 0x4000, 0x3fff,
                                          MEM_MAPPING_EXTERNAL) != 0) {
            free(d->sound_bios);
            d->sound_bios = NULL;
        }
    }
    pc98_ap2_apply_sound_switch(d);
    return d;
}

static void
pc98_reset(void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;

    pc9801_video_memsw_commit(d);
    pc98_ap2_apply_sound_switch(d);
    d->ipl_bank        = 0;
    d->flash_bank      = 0xffu;
    if ((d->core.model == PC98_MODEL_BX4) && d->firmware_banks) {
        d->flash_window = PC98_FLASH_WINDOW_INIT;
        flash_window_update(d);
    }
    if ((d->core.model == PC98_MODEL_AP2) && (d->ram_bios_ctrl & PC98_RAM_BIOS_D8000))
        mem_mapping_disable(&d->ide_bios_map);
    d->ram_bios_ctrl = 0;
    if (d->shadow_ram) {
        /* Power-on: the ITF runs from ROM and fills the RAM copy itself. */
        d->window_bank = PC98_WINDOW_IDENTITY;
        mem_mapping_disable(&d->window_map);
    }
    d->window_a_bank   = 0x0au;
    d->vram_detach     = 0;
    d->display_relay   = 0;
    vram_detach_apply(d);
    d->need_resize     = 1;
    d->output_override = 0;
    d->core.ems_selected = 0;
    memset(d->ems, 0, sizeof(d->ems));
#if PC98_LOG_ENABLED
    d->logged_state = 0;
#endif
    pc98_video_reset(&d->core);
    pc98_gfx_mode_sync(d);
    if (d->wab_gpu)
        pc98_wab_reset(d);
    pc98_pegc_sync_linear_map(d);
    d->vram_page_deadline = 0;
    d->vram_write_read    = 0;
    pc9801_video_vrtc_reset(d);
    pc98_arm_raster(d, 1000u);
    video_force_resize_set_monitor(1, d->monitor);
}

static void
pc98_force_redraw(void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;
    d->need_resize  = 1;
}

static void
pc98_close(void *priv)
{
    pc98_86box_t *d = (pc98_86box_t *) priv;

    if (d->wab_gpu) {
        io_removehandler(0xfaa, 2, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, d);
        mem_mapping_disable(&d->wab_map);
    }
    /* The frame timer lives inside this allocation and is linked into 86Box's
     * timer list, so it has to be taken out before the memory goes away. */
    if (d->core.model == PC98_MODEL_AP2)
        pc9801_video_memsw_commit(d);
    else
        (void) pc98_memsw_save(d);
    timer_disable(&d->scan_timer);
    timer_disable(&d->gdc_timer);
    if (pc98_active == d) {
        video_set_override_handler(NULL, NULL);
        pc98_active = NULL;
        pc98_gfx_mode_set(0);
    }

    pc98_backup_ram_save(d);

    if (d->sound_bios) {
        /* Keep the registered mapping node alive until the memory reset. */
        mem_mapping_disable(&d->sound_bios->mapping);
        mem_mapping_set_handler(&d->sound_bios->mapping, NULL, NULL, NULL, NULL, NULL, NULL);
        mem_mapping_set_exec(&d->sound_bios->mapping, NULL);
        mem_mapping_set_p(&d->sound_bios->mapping, NULL);
        free(d->sound_bios->rom);
        d->sound_bios->rom = NULL;
    }
    free(d->ipl);
    free(d->firmware_banks);
    free(d->shadow_ram);
    free(d->linear_graphics);
    d->ipl          = NULL;
    d->core.ipl_rom = NULL;
    pc98_video_destroy(&d->core);
    free(d);
}

pc98_video_t *
pc9801_video_get_core(void *priv)
{
    return priv ? &((pc98_86box_t *) priv)->core : NULL;
}

pc98_model_t
pc9801_video_get_model(void *priv)
{
    return priv ? ((pc98_86box_t *) priv)->core.model : PC98_MODEL_VX;
}

static const device_config_t pc98_video_config[] = {
    { .name        = "linear_line_doubling",
      .description = "Linear interpolation (200-line graphics)",
      .type        = CONFIG_BINARY,
      .default_int = 0 },
    { .name = "", .type = CONFIG_END }
};

const device_t pc9801_video_device = {
    .name          = "NEC PC-9801 dual GDC + GRCG/EGC",
    .internal_name = "pc9801_video",
    .flags         = DEVICE_ONBOARD,
    .local         = PC98_MODEL_VX,
    .init          = pc98_init,
    .close         = pc98_close,
    .reset         = pc98_reset,
    .available     = pc98_available,
    .speed_changed = pc98_speed_changed,
    .force_redraw  = pc98_force_redraw,
    .config        = pc98_video_config
};

static const device_config_t pc9821ap2_video_config[] = {
    { .name = "onboard_s3", .description = "G8PHH S3 daughterboard (86C928, 1 MB, Ap2/U8W and Ap2/C9W)",
      .type = CONFIG_BINARY, .default_int = 0 },
    { .name = "", .type = CONFIG_END }
};

const device_t pc9821ap2_video_device = {
    .name          = "NEC PC-9821 dual GDC + GRCG/EGC/PEGC",
    .internal_name = "pc9821ap2_video",
    .flags         = DEVICE_ONBOARD,
    .local         = PC98_MODEL_AP2,
    .init          = pc98_init,
    .close         = pc98_close,
    .reset         = pc98_reset,
    .available     = pc9821ap2_available,
    .speed_changed = pc98_speed_changed,
    .force_redraw  = pc98_force_redraw,
    .config        = pc9821ap2_video_config
};

/* The PC-9821An/U8W's S3 is on the motherboard (PC-9821A-E01 equivalent, a
 * dedicated connector under the C-Bus unit), modelled as the Ap2's G8PHH
 * design; one teardown gives it 2 MB of VRAM.  The An/C9T instead has an
 * MGA-II PC-9821A-E11 in slot 4. */
static const device_config_t pc9821an_video_config[] = {
    { .name = "onboard_s3", .description = "Onboard S3 86C928 (1 MB, An/U8W)",
      .type = CONFIG_BINARY, .default_int = 0 },
    { .name = "", .type = CONFIG_END }
};

const device_t pc9821an_video_device = {
    .name          = "NEC PC-9821 dual GDC + GRCG/EGC/PEGC",
    .internal_name = "pc9821an_video",
    .flags         = DEVICE_ONBOARD,
    .local         = PC98_MODEL_AP2,
    .init          = pc98_init,
    .close         = pc98_close,
    .reset         = pc98_reset,
    .available     = pc9821an_available,
    .speed_changed = pc98_speed_changed,
    .force_redraw  = pc98_force_redraw,
    .config        = pc9821an_video_config
};

static const device_config_t pc9801bx4_video_config[] = {
    { .name        = "linear_line_doubling",
      .description = "Linear interpolation (200-line graphics)",
      .type        = CONFIG_BINARY,
      .default_int = 0 },
    { .name        = "onboard_gd5430",
      .description = "Onboard Cirrus Logic GD5430 window accelerator",
      .type        = CONFIG_BINARY,
      .default_int = 1 },
    { .name = "", .type = CONFIG_END }
};

const device_t pc9801bx4_video_device = {
    .name          = "NEC PC-9801BX4 graphics",
    .internal_name = "pc9801bx4_video",
    .flags         = DEVICE_ONBOARD,
    .local         = PC98_MODEL_BX4,
    .init          = pc98_init,
    .close         = pc98_close,
    .reset         = pc98_reset,
    .available     = pc98_bx4_available,
    .speed_changed = pc98_speed_changed,
    .force_redraw  = pc98_force_redraw,
    .config        = pc9801bx4_video_config
};

/* The PC-9821Xe10 runs the BX4 firmware on a board without a PCI bus or the
 * onboard GD5430 (MiSTer PC-9821 core, docs/user/hardware.md); a C-bus
 * window accelerator can still be fitted. */
static const device_config_t pc9821xe10_video_config[] = {
    { .name        = "linear_line_doubling",
      .description = "Linear interpolation (200-line graphics)",
      .type        = CONFIG_BINARY,
      .default_int = 0 },
    { .name = "", .type = CONFIG_END }
};

const device_t pc9821xe10_video_device = {
    .name          = "NEC PC-9821Xe10 graphics",
    .internal_name = "pc9821xe10_video",
    .flags         = DEVICE_ONBOARD,
    .local         = PC98_MODEL_BX4,
    .init          = pc98_init,
    .close         = pc98_close,
    .reset         = pc98_reset,
    .available     = pc98_bx4_available,
    .speed_changed = pc98_speed_changed,
    .force_redraw  = pc98_force_redraw,
    .config        = pc9821xe10_video_config
};

/* The DA is VX-class video: dual GDC, GRCG and EGC, 640x400.  What differs
 * is the firmware: 256 KiB in two EPROMs and a software-DIP setup menu. */
const device_t pc9801da_video_device = {
    .name          = "NEC PC-9801DA dual GDC + GRCG/EGC",
    .internal_name = "pc9801da_video",
    .flags         = DEVICE_ONBOARD,
    .local         = PC98_MODEL_DA,
    .init          = pc98_init,
    .close         = pc98_close,
    .reset         = pc98_reset,
    .available     = pc98_da_available,
    .speed_changed = pc98_speed_changed,
    .force_redraw  = pc98_force_redraw
};
