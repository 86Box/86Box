/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Experimental NeoMagic MagicGraph 128ZV (NM2093) emulation.
 *
 * Authors: Dizzy O'Malley-Morrison <dizzy@domad.science>
 *
 *          Copyright 2026 Dizzy O'Malley-Morrison.
 */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/plat.h>
#include <86box/rom.h>
#include <86box/timer.h>
#include <86box/i2c.h>
#include <86box/video.h>
#include <86box/vid_neomagic.h>
#include <86box/vid_ddc.h>
#include <86box/vid_svga.h>
#include <86box/vid_svga_render.h>
#include "cpu.h"
#include "vid_dstn.h"

#define NM2093_380D_ROM                 "roms/video/neomagic/380d.rom"
#define NM2093_CFM31_ROM                "roms/video/neomagic/cfm31.rom"
#define NM2093_VRAM_SIZE                0x120000
#define NM2093_APERTURE_SIZE            0x400000
#define NM2093_ADDRESS_MASK             0x1fffffu
#define NM2093_SENSE_LEVEL              0x2a
#define NM_REJECT_LOG_MAX               256

/* GRa1 DDC bits, from the VBE 4F15h code in both VBIOSes. */
#define NM_DDC_SCL_OUT                  0x01
#define NM_DDC_SCL_IN                   0x02
#define NM_DDC_SDA_OUT                  0x04
#define NM_DDC_SDA_IN                   0x08
#define NM_DDC_SDA_ENABLE               0x10
#define NM_DDC_SCL_ENABLE               0x20

#define NM_BLT_CONTROL                  0x04
#define NM_BLT_KEY                      0x08
#define NM_BLT_FG                       0x0c
#define NM_BLT_BG                       0x10
#define NM_BLT_PITCH                    0x14
#define NM_BLT_CLIP_LT                  0x18
#define NM_BLT_CLIP_RB                  0x1c
#define NM_BLT_BITOFF                   0x20
#define NM_BLT_SRC                      0x24
#define NM_BLT_DST                      0x2c
#define NM_BLT_EXTENT                   0x30
#define NM_BLT_DEPTH_WIDTH_MASK         0x00001f00u
#define NM_BLT_SOLID_FILL               0x8b000008u
#define NM_BLT_LINEAR_FILL              0x60000008u
#define NM_BLT_LINEAR_COPY              0x60000000u
#define NM_BLT_WINDOWS_DDRAW_KEY_COPY_8 0x700c0904u
#define NM_BLT_LINEAR_HOST_COLOR        0x60000080u
#define NM_BLT_WINDOWS_TRANSFER         0x620c0e80u
#define NM_BLT_WINDOWS_VRAM_MONO        0x62000e40u
#define NM_BLT_LINEAR_VRAM_MONO         0x60000040u
#define NM_BLT_LINEAR_HOST_MONO         0x600000c0u
#define NM_BLT_ROP_MASK                 0x000f0000u
#define NM_BLT_PATTERN_Y_MASK           0x00700000u
#define NM_BLT_UNUSED_NIBBLE            0x00f00000u
#define NM_BLT_TRIGGER_DST              0x10000000u
#define NM_BLT_SRC_XY                   0x01000000u
#define NM_BLT_DST_XY                   0x02000000u
#define NM_BLT_CLIP                     0x04000000u
#define NM_BLT_SOURCE_TRANS             0x00000004u
#define NM_BLT_SRC_MONO                 0x00000040u
#define NM_BLT_LINEAR_PATTERN           0x60000020u
/* Coordinate operations, without their ROP, depth and width fields. */
#define NM_BLT_XY_FILL         0x62000008u
#define NM_BLT_XY_COPY         0x62000000u
#define NM_BLT_XY_REVERSE_COPY 0x62000013u
#define NM_BLT_XY_PATTERN      0x62000020u
#define NM_BLT_XY_HOST_MONO    0x620000c0u
#define NM_VRAM_MONO_STRIDE    8u
/* Coordinate source and destination; each axis can run backwards. */
#define NM_BLT_XY_SCREEN_COPY 0x63000000u
#define NM_BLT_XY_X_DEC       0x00000002u
#define NM_BLT_XY_Y_DEC       0x00000011u
/* The other coordinate copy encoding seen: FIFO and skip-mapping bits set. */
#define NM_BLT_SCREEN_COPY  0x8b000000u
/* Driver-derived: XFree86 3.3 expands host monochrome data in the same form. */
#define NM_BLT_HOST_MONO    0x8a0000c0u
#define NM_BLT_DATA         0x100000u

/* GRb0: overlay control. */
#define NM_OVERLAY_ENABLE 0x01
#define NM_OVERLAY_KEYED  0x02
#define NM_OVERLAY_RGB    0x20 /* RGB565 source instead of YUY2 */

#define NM_CURSOR_CONTROL   0x100u
#define NM_CURSOR_X         0x104u
#define NM_CURSOR_Y         0x108u
#define NM_CURSOR_BG        0x10cu
#define NM_CURSOR_FG        0x110u
#define NM_CURSOR_ADDRESS   0x114u
#define NM_CURSOR_SIZE      64u
#define NM_CURSOR_ROW_BYTES 16u

#ifdef ENABLE_NEOMAGIC_LOG
int neomagic_do_log = ENABLE_NEOMAGIC_LOG;

static void
neomagic_log(const char *fmt, ...)
{
    va_list ap;

    if (neomagic_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define neomagic_log(fmt, ...)
#endif

typedef struct neomagic_t {
    svga_t        svga;
    rom_t         rom;
    mem_mapping_t linear_mapping;
    mem_mapping_t mmio_mapping;
    pc_timer_t    gr_a1_timer;
    pc_timer_t    blt_timer;
    void         *i2c;
    void         *ddc;
    uint8_t       gr_a1_clock;
    uint8_t       panel_id;
    uint8_t       panel_scaling;
    uint8_t       monitor; /* An external monitor is attached. */
    bitmap_t     *panel_buf;
    dstn_t       *dstn;
    atomic_int    panel_controls;
    int           applied_controls;
    int           instance;
    uint64_t      panel_tsc;
    uint64_t      panel_retrace_end;
    uint8_t       gr[256];
    uint8_t       pci_slot;
    uint8_t       pci_command;
    uint8_t       int_line;
    uint8_t       onboard;
    uint32_t      fb_bar;
    uint32_t      rom_bar;
    /* Device reset clears everything from here to the end of the structure. */
    uint64_t vram_write_deadline;
    uint64_t write_done[3];
    uint64_t read_done;
    uint8_t  read_width;
    uint8_t  single_write;
    uint32_t vram_write_addr;
    uint32_t vram_read_addr;
    int      vram_read_turnaround;
    uint8_t  vram_stream_count;
    uint8_t  vram_read_stream;
    int      vram_cycle_rem;
    uint8_t  scanout_enabled;
    int      scanout_total_lines;
    int      scanout_start_line;
    int      scanout_end_line;
    int      scanout_write_fp;
    int      scanout_read_fp;
    int      unbursted_write_fp;
    int      linear_write_w_fp;
    int      linear_write_l_fp;
    int      paced_read_fp;
    int      idle_read_fp;
    int      turnaround_fp;
    uint32_t blt_control;
    uint16_t blt_key_writes;
    uint8_t  blt_key_written;
    uint32_t blt_fg;
    uint32_t blt_bg;
    uint32_t blt_pitch_writes;
    uint8_t  blt_pitch_written;
    uint32_t blt_clip_lt;
    uint32_t blt_clip_rb;
    uint32_t blt_bitoff;
    uint32_t blt_src;
    uint32_t blt_dst;
    uint32_t blt_extent;
    uint32_t transfer_x;
    uint32_t transfer_y;
    uint32_t transfer_width;
    uint32_t transfer_height;
    uint32_t transfer_pitch;
    uint32_t transfer_row;
    uint32_t transfer_col;
    uint32_t transfer_mono_offset;
    uint32_t transfer_bit_start;
    uint32_t transfer_fg;
    uint32_t transfer_bg;
    uint32_t transfer_base;
    uint32_t transfer_clip_lt;
    uint32_t transfer_clip_rb;
    uint32_t transfer_byte_offset;
    uint8_t  transfer_linear;
    uint8_t  transfer_bytes;
    uint8_t  transfer_keyed;
    uint16_t transfer_key;
    uint8_t  transfer_mono;
    uint8_t  transfer_opaque;
    uint8_t  transfer_rop;
    uint8_t  transfer_active;
    uint32_t blt_rejects;
    uint8_t  cursor_regs[0x18];
} neomagic_t;

/*
 * CPU-visible VRAM cost above RAM, in quarters of a PCI clock, fitted to the physical 380D (S3 matched
 * RAM/VRAM controls, ainotes/380d-s3-results.md): a dword store 1.5 clocks, a word store 1.75, a byte store
 * 2.25, a load 15 whatever its width. The packed framebuffer handlers
 * below add the access-pattern costs measured by T6b.
 */
static video_timings_t neomagic_timing = {
    .type = VIDEO_PCI, .write_b = 9, .write_w = 7, .write_l = 6, .read_b = 60, .read_w = 60, .read_l = 60, .clock_div = 4
};

static int
neomagic_pci_cycles(int quarter_clocks)
{
    return (int) (pci_timing * quarter_clocks / 4);
}

static int
neomagic_planar_dword(svga_t *svga, uint32_t addr, unsigned int width, int linear)
{
    return !linear && width == 4 && !(addr & 3) && (svga->gdcreg[6] & 1) &&
           !svga->chain4 && !svga->fb_only && !svga->chain2_read && !svga->chain2_write;
}

static int
neomagic_scanout_active(const neomagic_t *dev, const svga_t *svga)
{
    if (!dev->scanout_enabled)
        return 0;
    if (dev->scanout_total_lines > 0) {
        if (svga->vtotal <= 0)
            return 0;
        const int vsync = (svga->vsyncstart > 0 && svga->vsyncstart < svga->vtotal) ? svga->vsyncstart : 0;
        const int since = (svga->vc >= vsync) ? (svga->vc - vsync) : (svga->vtotal - vsync + svga->vc);
        const int pline = (since * dev->scanout_total_lines) / svga->vtotal;

        return pline >= dev->scanout_start_line && pline < dev->scanout_end_line;
    }
    return svga->dispon;
}

/* Carry fractional service time between accesses, in 1/256 CPU cycles. */
static int
neomagic_service_cycles(neomagic_t *dev, int cost_fp)
{
    const int total = dev->vram_cycle_rem + cost_fp;

    dev->vram_cycle_rem = total & 0xff;
    return total >> 8;
}

static int
neomagic_linear_access(const neomagic_t *dev, uint32_t addr, unsigned int width, int linear)
{
    return linear && !(dev->gr[0x10] & 0x30) && (width == 2 || width == 4) && !(addr & (width - 1));
}

/*
 * Only the timing is posted. The SVGA handlers still update memory on issue.
 * Three completion times approximate the overlap measured with short bursts
 * of aligned linear writes on a 380D. Track each transfer separately so a
 * width or scanout change cannot alter the cost of a store already in flight.
 */
static int
neomagic_post_write(neomagic_t *dev, uint64_t now, unsigned int width, int active)
{
    const uint64_t first = dev->write_done[0];
    const uint64_t last  = dev->write_done[2];
    int            cost  = (width == 2) ? dev->linear_write_w_fp : dev->linear_write_l_fp;

    if (active)
        cost += dev->scanout_write_fp >> 3;

    dev->single_write  = last <= now;
    dev->write_done[0] = dev->write_done[1];
    dev->write_done[1] = last;
    dev->write_done[2] = MAX(now, last) + neomagic_service_cycles(dev, cost);
    return first > now ? (int) (first - now) : 0;
}

static int
neomagic_drain_writes(neomagic_t *dev, uint64_t now)
{
    const uint64_t last = dev->write_done[2];

    memset(dev->write_done, 0, sizeof(dev->write_done));
    dev->single_write = 0;
    return last > now ? (int) (last - now) : 0;
}

/* A remap, bank switch or change of burst policy ends the current stream. */
static void
neomagic_end_stream(neomagic_t *dev)
{
    if (dev->write_done[2])
        cycles -= neomagic_drain_writes(dev, cpu_bus_timestamp());
    dev->vram_write_deadline = 0;
    dev->vram_stream_count   = 0;
    dev->vram_read_stream    = 0;
    dev->read_done           = 0;
}

/* Interpolate the measured active-display wait by time since the last
   completed read. The idle intervals are expressed in PCI clocks. */
static int
neomagic_read_service(const neomagic_t *dev, uint64_t now, unsigned int width)
{
    const int dense = dev->scanout_read_fp;

    if (!dev->read_done || width != dev->read_width || now <= dev->read_done)
        return dense;

    const uint64_t idle  = now - dev->read_done;
    const int      begin = neomagic_pci_cycles(22);
    const int      peak  = neomagic_pci_cycles(28);
    const int      decay = neomagic_pci_cycles(34);
    const int      end   = neomagic_pci_cycles(45);

    if (idle <= (uint64_t) begin)
        return dense;
    if (idle < (uint64_t) peak)
        return dense + (dev->paced_read_fp - dense) * ((int) idle - begin) / (peak - begin);
    if (idle <= (uint64_t) decay)
        return dev->paced_read_fp;
    if (idle < (uint64_t) end)
        return dev->paced_read_fp + (dev->idle_read_fp - dev->paced_read_fp) * ((int) idle - decay) / (end - decay);
    return dev->idle_read_fp;
}

static void
neomagic_vram_read_timing(svga_t *svga, uint32_t addr, unsigned int width, int linear)
{
    neomagic_t    *dev      = svga->priv;
    const uint32_t prev     = dev->vram_read_addr;
    const uint32_t distance = addr > prev ? addr - prev : prev - addr;
    const uint64_t now      = cpu_bus_timestamp();
    const int      aligned  = svga->fast && neomagic_linear_access(dev, addr, width, linear);
    const int      single   = dev->single_write;
    const int      pending  = neomagic_drain_writes(dev, now);
    int            wait     = pending;

    dev->vram_stream_count = 0;
    dev->vram_read_addr    = addr;
    if (distance == width) {
        if (dev->vram_read_stream < 32)
            dev->vram_read_stream++;
    } else {
        dev->vram_read_stream = 0;
    }

    if (svga->fast) {
        /* Turnaround starts when the last posted transfer completes. */
        const uint64_t ready = now + pending;
        if (dev->vram_write_deadline > ready) {
            const uint64_t remaining = dev->vram_write_deadline - ready;

            wait += MIN(remaining, (uint64_t) dev->vram_read_turnaround);
        }
        if (width == 4 && (addr & 3)) {
            /* A split dword needs a second bus read and turnaround. */
            int split_cost = 68;

            if (linear)
                split_cost = 74;
            else if ((addr & 3) == 1 && (addr & 31) + width <= 32)
                split_cost = 64;
            wait += neomagic_pci_cycles(split_cost);
        }
    } else if (neomagic_planar_dword(svga, addr, width, linear)) {
        /* 800x600 16-colour planar graphics: one 15-clock read per aligned dword. */
        const video_timing_t *timing = video_timing_get(&svga->timing);

        cycles += 4 * timing->read_b - timing->read_l;
    }

    if (dev->scanout_read_fp && neomagic_scanout_active(dev, svga)) {
        if (aligned) {
            /* Scanout can overlap the drain. A lone outstanding store has
               an additional active-display penalty in the 380D measurements. */
            int service = neomagic_read_service(dev, now, width);

            service = MAX(0, service - wait * 256);
            if (single && pending)
                service += dev->turnaround_fp;
            wait += neomagic_service_cycles(dev, service);
        } else if (dev->vram_read_stream >= 32 && (svga->fast || neomagic_planar_dword(svga, addr, width, linear)))
            wait += neomagic_service_cycles(dev, dev->scanout_read_fp);
    }
    cycles -= wait;
    dev->vram_write_deadline = 0;
    dev->read_done           = 0;
    if (aligned) {
        const video_timing_t *timing = video_timing_get(&svga->timing);

        dev->read_done  = now + wait + ((width == 4) ? timing->read_l : timing->read_w);
        dev->read_width = width;
    }
}

static int
neomagic_vram_write_timing(svga_t *svga, uint32_t addr, unsigned int width, int linear, int base_cost)
{
    neomagic_t    *dev     = svga->priv;
    const uint64_t now     = cpu_bus_timestamp();
    const int      aligned = svga->fast && neomagic_linear_access(dev, addr, width, linear);
    const int      drain   = aligned ? 0 : neomagic_drain_writes(dev, now);
    int            cost    = base_cost;

    dev->read_done        = 0;
    dev->vram_read_stream = 0;
    if (!svga->fast) {
        dev->vram_write_deadline = 0;
        dev->vram_stream_count   = 0;
        if (neomagic_planar_dword(svga, addr, width, linear)) {
            /* 800x600 16-colour planar graphics: about 5.5 PCI clocks per dword above RAM. */
            const video_timing_t *timing = video_timing_get(&svga->timing);

            return drain + neomagic_pci_cycles(22) - 4 * timing->write_b;
        }
        return drain;
    }

    const uint32_t prev     = dev->vram_write_addr;
    const uint32_t distance = addr > prev ? addr - prev : prev - addr;
    const int      posted   = dev->vram_write_deadline > now + drain;
    const int      new_page = posted && (addr >> 12) != (prev >> 12);

    /*
     * Both VBIOSes set GR10 bits 5:4 for bursting in 8/15/16-bit modes.
     * They clear them for 24-bit mode, as does the Windows 98 driver for
     * linear copies. Banked and split stores pay their cost on issue.
     */
    if (aligned) {
        dev->vram_stream_count = 0;
        cost                   = neomagic_post_write(dev, now, width, neomagic_scanout_active(dev, svga));
    } else if (!(dev->gr[0x10] & 0x30)) {
        int extra_fp = dev->unbursted_write_fp;

        dev->vram_stream_count = 0;
        if (neomagic_scanout_active(dev, svga))
            extra_fp += dev->scanout_write_fp >> 3;
        cost = neomagic_service_cycles(dev, extra_fp);
    } else if (posted && (distance == width || (width == 1 && distance == 4))) {
        if (width == 1 && distance == 4)
            cost = neomagic_pci_cycles(6);
        if (dev->vram_stream_count < 32)
            dev->vram_stream_count++;
        else if (dev->scanout_write_fp && neomagic_scanout_active(dev, svga))
            cost += neomagic_service_cycles(dev, dev->scanout_write_fp);
    } else {
        dev->vram_stream_count = 0;
        cost                   = neomagic_pci_cycles(new_page ? 12 : 11);
    }

    /* Misaligned page-stride bursts pay less extra cost per split store
       than bursts whose stores stay within one page. */
    if (width == 4 && (addr & 3))
        cost += neomagic_pci_cycles(new_page && distance != width ? 8 : 16);

    /* After completion, the measured turnaround decays within six PCI clocks. */
    const uint64_t complete = aligned ? dev->write_done[2] : now + drain + cost;

    dev->vram_write_addr      = addr;
    dev->vram_write_deadline  = complete + neomagic_pci_cycles(24);
    dev->vram_read_turnaround = neomagic_pci_cycles(posted ? 17 : 14);
    return drain + cost - base_cost;
}

#define NM_VRAM_HANDLERS(size, type, width, suffix, linear, lane)                    \
    static type                                                                    \
    neomagic_read##size##suffix(uint32_t addr, void *priv)                           \
    {                                                                              \
        neomagic_vram_read_timing(priv, addr, width, linear);                        \
        return svga_read##size##suffix(addr, priv);                                 \
    }                                                                              \
    static void                                                                    \
    neomagic_write##size##suffix(uint32_t addr, type val, void *priv)                 \
    {                                                                              \
        svga_t   *svga      = priv;                                                 \
        const int base_cost = video_timing_get(&svga->timing)->write_##lane;         \
                                                                                   \
        cycles -= neomagic_vram_write_timing(svga, addr, width, linear, base_cost);  \
        svga_write##size##suffix(addr, val, priv);                                   \
    }

NM_VRAM_HANDLERS(, uint8_t, 1, , 0, b)
NM_VRAM_HANDLERS(w, uint16_t, 2, , 0, w)
NM_VRAM_HANDLERS(l, uint32_t, 4, , 0, l)
NM_VRAM_HANDLERS(, uint8_t, 1, _linear, 1, b)
NM_VRAM_HANDLERS(w, uint16_t, 2, _linear, 1, w)
NM_VRAM_HANDLERS(l, uint32_t, 4, _linear, 1, l)
#undef NM_VRAM_HANDLERS

static uint8_t *
neomagic_debug_ptr(uint32_t addr, int write, void *priv)
{
    return svga_debug_ptr_common(addr, 0, write, priv);
}

static uint8_t *
neomagic_debug_ptr_linear(uint32_t addr, int write, void *priv)
{
    return svga_debug_ptr_common(addr, 1, write, priv);
}

static void
neomagic_gr_a1_tick(void *priv)
{
    neomagic_t *dev = priv;
    /* Provisional half-cycle from the 380D mode 03h measurements. */
    dev->gr_a1_clock ^= 0x80;
    timer_advance_u64(&dev->gr_a1_timer, (TIMER_USEC * 15625) / 1024);
}

/*
 * GR20 bit 1 drives the LCD and bit 0 the CRT. The IBM VBIOS cycles them for
 * Fn+F7 (LCD 0ah, both 0bh, CRT 09h; measured on a 380D). The window stands
 * for whichever of them is on, so it goes blank when the LCD is off and no
 * monitor is attached to take the picture [E]. Power states (GR1A) also blank it.
 */
static void
neomagic_output_update(neomagic_t *dev)
{
    svga_t *svga = &dev->svga;
    const uint8_t out = dev->gr[0x20];
    const int off = !(out & 0x02) && !((out & 0x01) && dev->monitor);

    if (!(out & 0x02))
        dev->panel_retrace_end = 0;
    if (!(out & 0x02) && dev->dstn && dev->panel_tsc) {
        dstn_reset(dev->dstn);
        dev->panel_tsc = 0;
    }
    svga->dpms = !!(dev->gr[0x1a] & 0x30) || off;
}

/*
 * DDC through GRa1. Both VBIOSes drive SCL with bit 0 and SDA with bit 2,
 * and read them back on bits 1 and 3. They set bit 4 to drive SDA and
 * clear it to let the monitor answer, and always keep bit 5 set; treating
 * bit 5 as the matching SCL enable is inferred. A line that is not driven
 * low floats high.
 */
static void
neomagic_ddc_update(neomagic_t *dev)
{
    const uint8_t val = dev->gr[0xa1];

    i2c_gpio_set(dev->i2c, !(val & NM_DDC_SCL_ENABLE) || (val & NM_DDC_SCL_OUT),
                 !(val & NM_DDC_SDA_ENABLE) || (val & NM_DDC_SDA_OUT));
}

static void
neomagic_mapping(neomagic_t *dev)
{
    neomagic_end_stream(dev);
    if ((dev->pci_command & PCI_COMMAND_MEM) && (dev->gr[0x11] & 0x80) && dev->fb_bar)
        mem_mapping_set_addr(&dev->linear_mapping, dev->fb_bar, 0x200000);
    else
        mem_mapping_disable(&dev->linear_mapping);

    if ((dev->pci_command & PCI_COMMAND_MEM) && (dev->gr[0x11] & 0x40) && dev->fb_bar)
        mem_mapping_set_addr(&dev->mmio_mapping, dev->fb_bar + 0x200000, 0x200000);
    else
        mem_mapping_disable(&dev->mmio_mapping);

    if ((dev->pci_command & PCI_COMMAND_MEM) && (dev->rom_bar & 1))
        mem_mapping_set_addr(&dev->rom.mapping, dev->rom_bar & 0xffff0000, 0x10000);
    else
        mem_mapping_disable(&dev->rom.mapping);

    if (dev->pci_command & PCI_COMMAND_MEM)
        mem_mapping_enable(&dev->svga.mapping);
    else
        mem_mapping_disable(&dev->svga.mapping);
}

static uint32_t
neomagic_cursor_reg(const neomagic_t *dev, unsigned offset)
{
    const uint8_t *reg = &dev->cursor_regs[offset - NM_CURSOR_CONTROL];
    return reg[0] | ((uint32_t) reg[1] << 8) | ((uint32_t) reg[2] << 16) | ((uint32_t) reg[3] << 24);
}

static void
neomagic_cursor_update(neomagic_t *dev)
{
    svga_t  *svga    = &dev->svga;
    uint32_t address = neomagic_cursor_reg(dev, NM_CURSOR_ADDRESS);

    svga->hwcursor.ena  = !!(dev->gr[0x82] & 1);
    svga->hwcursor.x    = neomagic_cursor_reg(dev, NM_CURSOR_X) & 0x0fff;
    svga->hwcursor.y    = neomagic_cursor_reg(dev, NM_CURSOR_Y) & 0x0fff;
    svga->hwcursor.addr = (((address & 0xff) << 4) | ((address >> 8) & 0x0f)) << 10;
    svga->fullchange    = svga->monitor->mon_changeframecount;
}

static uint32_t
neomagic_cursor_color(uint32_t color)
{
    return ((color & 0xff) << 16) | (color & 0xff00) | ((color >> 16) & 0xff);
}

static void
neomagic_cursor_draw(svga_t *svga, int displine)
{
    neomagic_t *dev     = svga->priv;
    uint32_t    address = svga->hwcursor_latch.addr;
    int         xbase   = svga->hwcursor_latch.x + svga->x_add;

    if (svga->interlace && svga->hwcursor_oddeven)
        address += NM_CURSOR_ROW_BYTES;
    if (address + NM_CURSOR_ROW_BYTES <= NM2093_VRAM_SIZE && displine >= 0 && displine < 2048 && svga->monitor->target_buffer && svga->monitor->target_buffer->line[displine]) {
        uint32_t fg = neomagic_cursor_color(neomagic_cursor_reg(dev, NM_CURSOR_FG));
        uint32_t bg = neomagic_cursor_color(neomagic_cursor_reg(dev, NM_CURSOR_BG));
        for (unsigned x = 0; x < NM_CURSOR_SIZE; x++) {
            int     dst    = xbase + x;
            uint8_t bit    = 0x80 >> (x & 7);
            int     source = !!(svga->vram[address + x / 8] & bit);
            int     mask   = !!(svga->vram[address + 8 + x / 8] & bit);
            if (dst < 0 || dst >= 2048)
                continue;
            if (mask)
                svga->monitor->target_buffer->line[displine][dst] = source ? bg : fg;
            else if (source)
                svga->monitor->target_buffer->line[displine][dst] ^= 0xffffff;
        }
    }
    svga->hwcursor_latch.addr += NM_CURSOR_ROW_BYTES * (svga->interlace ? 2 : 1);
}

/*
 * The RGB source is read as RGB565 at every display depth, the 15 bit mode
 * included (physical 380D).
 */
static int
neomagic_overlay_supported(const uint8_t *gr)
{
    return (gr[0xb0] & NM_OVERLAY_ENABLE) && !(gr[0xb0] & ~(NM_OVERLAY_ENABLE | NM_OVERLAY_KEYED | NM_OVERLAY_RGB));
}

static void
neomagic_overlay_update(neomagic_t *dev)
{
    svga_t        *svga = &dev->svga;
    const uint8_t *gr   = dev->gr;
    int            x1   = gr[0xb2] | ((gr[0xb1] & 0x0f) << 8);
    int            x2   = gr[0xb3] | ((gr[0xb1] & 0xf0) << 4);
    int            y1   = gr[0xb5] | ((gr[0xb4] & 0x0f) << 8);
    int            y2   = gr[0xb6] | ((gr[0xb4] & 0xf0) << 4);

    svga->overlay.ena       = neomagic_overlay_supported(gr) && x2 >= x1 && y2 >= y1 && (gr[0xc0] || gr[0xc1]) && (gr[0xc2] || gr[0xc3]);
    svga->overlay.x         = x1;
    svga->overlay.y         = y1;
    svga->overlay.cur_xsize = x2 - x1 + 1;
    svga->overlay.cur_ysize = y2 - y1 + 1;
    svga->overlay.addr      = ((gr[0xb7] << 16) | (gr[0xb8] << 8) | gr[0xb9]) << 1;
    svga->overlay.pitch     = ((gr[0xba] << 8) | gr[0xbb]) << 1;
    svga->overlay.xoff = svga->overlay.yoff = 0;
    svga->fullchange                        = svga->monitor->mon_changeframecount;
}

static int
neomagic_overlay_key_match(const neomagic_t *dev, int x)
{
    const svga_t  *svga    = &dev->svga;
    const uint8_t *gr      = dev->gr;
    uint32_t       mask    = svga->vram_display_mask;
    uint32_t       address = svga->memaddr_backup;
    uint32_t       pixel;

    switch (gr[0x90] & 7) {
        case 1:
            return svga->vram[(address + x) & mask] == gr[0xc5];
        case 2:
        case 3:
            address += x * 2;
            pixel = svga->vram[address & mask] | (svga->vram[(address + 1) & mask] << 8);
            if ((gr[0x90] & 7) == 2)
                return ((pixel >> 10) & 31) == gr[0xc5] && ((pixel >> 5) & 31) == gr[0xc6] && (pixel & 31) == gr[0xc7];
            /* RGB565 ordering follows a raw-register test on the 380D. */
            return (pixel & 31) == gr[0xc5] && ((pixel >> 5) & 63) == gr[0xc6] && ((pixel >> 11) & 31) == gr[0xc7];
        case 4:
            address += x * 3;
            return svga->vram[address & mask] == gr[0xc7] && svga->vram[(address + 1) & mask] == gr[0xc6] && svga->vram[(address + 2) & mask] == gr[0xc5];
        default:
            return 0;
    }
}

static uint32_t
neomagic_overlay_yuy2(const uint8_t *p, unsigned odd)
{
    int y = 298 * ((int) p[odd ? 2 : 0] - 16);
    int u = (int) p[1] - 128;
    int v = (int) p[3] - 128;
    int r = (y + 409 * v + 128) >> 8;
    int g = (y - 100 * u - 208 * v + 128) >> 8;
    int b = (y + 516 * u + 128) >> 8;

    r = r < 0 ? 0 : r > 255 ? 255
                            : r;
    g = g < 0 ? 0 : g > 255 ? 255
                            : g;
    b = b < 0 ? 0 : b > 255 ? 255
                            : b;
    return (r << 16) | (g << 8) | b;
}

static uint32_t
neomagic_overlay_pixel(const uint8_t *row, uint32_t x, int rgb)
{
    if (rgb)
        return video_16to32[row[2 * x] | (row[2 * x + 1] << 8)];
    return neomagic_overlay_yuy2(row + 2 * (x & ~1u), x & 1);
}

/* The 380D shows intermediate levels across enlarged horizontal edges in
   both formats. Approximate the filter in RGB using the 12 fractional
   bits of the source position. The exact coefficients are unknown. */
static uint32_t
neomagic_overlay_blend(uint32_t a, uint32_t b, uint32_t frac)
{
    uint32_t result = 0;

    for (unsigned shift = 0; shift < 24; shift += 8) {
        uint32_t first  = (a >> shift) & 0xff;
        uint32_t second = (b >> shift) & 0xff;
        uint32_t value  = (first * (4096 - frac) + second * frac + 2048) >> 12;

        result |= value << shift;
    }
    return result;
}

static void
neomagic_panel_size(uint8_t panel_id, int *pw, int *ph)
{
    switch (panel_id & 0x07) {
        case 0:
        case 1:
            *pw = 1024;
            *ph = 768;
            break;
        case 4:
        case 5:
            *pw = 640;
            *ph = 480;
            break;
        default:
            *pw = 800;
            *ph = 600;
            break;
    }
}

static dstn_t *
neomagic_dstn_create(uint8_t panel_id)
{
    int pw, ph;

    if (panel_id != 1 && panel_id != 3 && panel_id != 4 && panel_id != 7)
        return NULL;
    neomagic_panel_size(panel_id, &pw, &ph);
    return dstn_create(pw, ph, &dstn_380d_profile);
}

/* Publish both slider values together. Only the emulation thread updates
   the drive coefficients and backlight lookup, between panel renders. */
static int
neomagic_controls(int brightness, int contrast)
{
    brightness = brightness < 0 ? 0 : (brightness > 100 ? 100 : brightness);
    contrast   = contrast < 0 ? 0 : (contrast > 100 ? 100 : contrast);
    return brightness | (contrast << 8);
}

static neomagic_t *
neomagic_panel_for_monitor(const monitor_t *monitor)
{
    if (!monitor)
        return NULL;
    neomagic_t *dev = device_get_priv(&neomagic_nm2093_onboard_device);
    if (dev && dev->svga.monitor == monitor && dev->dstn)
        return dev;
    for (int i = 1; i <= GFXCARD_MAX; i++) {
        dev = device_get_priv_inst(&neomagic_nm2093_device, i);
        if (dev && dev->svga.monitor == monitor && dev->dstn)
            return dev;
    }
    return NULL;
}

int
neomagic_dstn_get(const monitor_t *monitor, int *brightness, int *contrast)
{
    neomagic_t *dev = neomagic_panel_for_monitor(monitor);
    if (!dev)
        return 0;
    int controls = atomic_load(&dev->panel_controls);
    if (brightness)
        *brightness = controls & 255;
    if (contrast)
        *contrast = controls >> 8;
    return 1;
}

void
neomagic_dstn_set(const monitor_t *monitor, int brightness, int contrast, int save)
{
    neomagic_t *dev = neomagic_panel_for_monitor(monitor);
    if (!dev)
        return;
    int controls = neomagic_controls(brightness, contrast);
    atomic_store(&dev->panel_controls, controls);
    if (save) {
        device_context_t context;
        const device_t *card = dev->onboard ? &neomagic_nm2093_onboard_device : &neomagic_nm2093_device;
        device_set_context(&context, card, dev->instance);
        config_set_int(context.name, "dstn_brightness", controls & 255);
        config_set_int(context.name, "dstn_contrast", controls >> 8);
    }
}

#define NM2093_LCD_FRAME_HZ 60.45
#define NM2093_LCD_VBLANK_LINES 28

/*
 * The 380D reports about 96-111 us of retrace at both 640 and 800 pixels.
 * Approximate this as four panel lines (105 us at 628 lines per frame).
 * Keep the rising edge tied to the frame latch. CR11 ends the source
 * CRTC pulse independently, including when the source is centered.
 */
static void
neomagic_vsync(svga_t *svga)
{
    neomagic_t *dev = svga->priv;
    int         pw, ph;

    if (dev->gr[0x20] & 0x02) {
        neomagic_panel_size(dev->panel_id, &pw, &ph);
        const double line_hz = (ph + NM2093_LCD_VBLANK_LINES) * NM2093_LCD_FRAME_HZ;

        dev->panel_retrace_end = cpu_bus_timestamp() + (uint64_t) (4.0 * cpuclock / line_hz + 0.5);
    }
}

static uint8_t
neomagic_status(const neomagic_t *dev, uint8_t status)
{
    if (!(dev->gr[0x20] & 0x02))
        return status;

    return (status & ~0x08) | ((cpu_bus_timestamp() < dev->panel_retrace_end) ? 0x08 : 0);
}

/* Supply native panel pixels. Without expansion the LCD has black borders,
   with larger modes clipped at the right and bottom. */
static void
neomagic_panel_copy(svga_t *svga, bitmap_t *src_buf, bitmap_t *dst_buf,
                    int x_start, int y_start, int src_w, int src_h, int pw, int ph)
{
    neomagic_t *dev = svga->priv;
    int blank     = svga->dpms || svga->scrblank;
    int oversized = src_w > pw || src_h > ph;
    int stretch   = dev->panel_scaling && !(dev->gr[0x30] & 0x10);
    /* Each dot is two pixels wide in 40-column modes. */
    int dot_w     = (svga->seqregs[1] & 8) ? 2 : 1;
    int cell_w    = 8 * dot_w;
    int text_8dot = !(svga->gdcreg[6] & 1) && (svga->seqregs[1] & 1) && !(src_w % cell_w) && (src_w <= 160 * 8);

    /* Copy the visible span once, clearing only exposed borders. Native
       graphics, centred modes and oversized modes all use a 1:1 mapping. */
    if (blank || oversized || !stretch || (src_w == pw && src_h == ph && !text_8dot)) {
        int ox = oversized ? 0 : (pw - src_w) / 2;
        int oy = oversized ? 0 : (ph - src_h) / 2;
        int cw = MIN(src_w, pw);
        int ch = MIN(src_h, ph);
        int visible = !blank && x_start > -cw && x_start < 2048;
        int left  = visible && x_start < 0 ? -x_start : 0;
        int right = visible ? MIN(cw, 2048 - x_start) : 0;
        for (int y = 0; y < ph; y++) {
            uint32_t *dst = dst_buf->line[y];
            if (!dst)
                continue;
            int sy = y_start + (y - oy);
            if (!visible || y < oy || y >= oy + ch || sy < 0 || sy >= 2048 || !src_buf->line[sy]) {
                memset(dst, 0, (size_t) pw * sizeof(*dst));
                continue;
            }
            if (ox + left)
                memset(dst, 0, (size_t) (ox + left) * sizeof(*dst));
            memcpy(dst + ox + left, src_buf->line[sy] + (x_start + left), (size_t) (right - left) * sizeof(*dst));
            if (ox + right < pw)
                memset(dst + ox + right, 0, (size_t) (pw - ox - right) * sizeof(*dst));
        }
        return;
    }

    /* The horizontal expansion map is common to all scan lines. */
    for (int y = 0; y < ph; y++) {
        if (dst_buf->line[y])
            memset(dst_buf->line[y], 0, (size_t) pw * sizeof(uint32_t));
    }
    /* On a stretched 8-dot text mode (e.g. 640x350 EGA/mode 3 with
       SR01 bit 0 set), the NM2093 emits an extra background-colour
       column after each 8-dot character cell before scaling to the
       panel width (80*8=640 -> 80*9=720 -> 800) [M: 380D, 80 columns].
       The same ninth dot, doubled, is assumed for 40 columns [I]. */
    int xmap[1024];
    int expanded = text_8dot ? (src_w / 8) * 9 : src_w;
    for (int x = 0; x < pw; x++)
        xmap[x] = (x * expanded) / pw;
    if (text_8dot) {
        int      cols     = src_w / cell_w;
        int      cell_h   = (svga->crtc[9] & 0x1f) + 1;
        int      blink    = (svga->attrregs[0x10] & 0x08) != 0;
        uint32_t exp_line[160 * 9];

        for (int y = 0; y < ph; y++) {
            int src_y = (int) ((uint64_t) y * (uint64_t) src_h / (uint64_t) ph);
            int sy    = y_start + src_y;
            if (sy < 0 || sy >= 2048 || !src_buf->line[sy] || !dst_buf->line[y])
                continue;
            int      text_row = (cell_h > 0) ? (src_y / cell_h) : 0;
            uint32_t row_base = svga->memaddr_latch + (uint32_t) text_row * ((uint32_t) svga->rowoffset << 1);

            for (int c = 0; c < cols; c++) {
                int       sx_base = x_start + c * cell_w;
                uint32_t *e       = exp_line + c * 9 * dot_w;
                for (int bit = 0; bit < cell_w; bit++) {
                    int sx = sx_base + bit;
                    e[bit] = (sx >= 0 && sx < 2048) ? src_buf->line[sy][sx] : 0;
                }
                /* The cell as the text renderer finds it. */
                uint32_t cell = svga->remap_func(svga, (row_base + (uint32_t) c) << 2) & svga->vram_display_mask;
                uint8_t  attr = svga->vram[cell + 1];
                uint8_t  bg   = (attr >> 4) & (blink ? 0x07 : 0x0f);
                for (int i = 0; i < dot_w; i++)
                    e[cell_w + i] = svga->pallook[svga->egapal[bg]];
            }
            uint32_t *dst = dst_buf->line[y];
            for (int x = 0; x < pw; x++)
                dst[x] = exp_line[xmap[x]];
        }
    } else {
        for (int y = 0; y < ph; y++) {
            int sy = y_start + (int) ((uint64_t) y * (uint64_t) src_h / (uint64_t) ph);
            if (sy < 0 || sy >= 2048 || !src_buf->line[sy] || !dst_buf->line[y])
                continue;
            uint32_t *dst = dst_buf->line[y];
            for (int x = 0; x < pw; x++) {
                int sx = x_start + xmap[x];
                if (sx >= 0 && sx < 2048)
                    dst[x] = src_buf->line[sy][sx];
            }
        }
    }
}

static int
neomagic_panel_blit(svga_t *svga, int x_start, int y_start, int src_w, int src_h)
{
    neomagic_t *dev = svga->priv;
    int         pw, ph;

    if ((!dev->panel_scaling && !dev->dstn) || !(dev->gr[0x20] & 0x02))
        return 0;
    if (!svga->monitor || !svga->monitor->target_buffer || src_w <= 0 || src_h <= 0)
        return 0;

    neomagic_panel_size(dev->panel_id, &pw, &ph);
    if (!dev->panel_buf) {
        /* Allocate one extra guard texel past right/bottom edges for the Qt
           renderer's edge-ring copy (qt_rendererstack.cpp). */
        dev->panel_buf = create_bitmap(pw + 1, ph + 1);
        if (!dev->panel_buf)
            return 0;
    }

    if ((pw != svga->monitor->mon_xsize) || (ph != svga->monitor->mon_ysize) || video_force_resize_get_monitor(svga->monitor)) {
        svga->monitor->mon_xsize = pw;
        svga->monitor->mon_ysize = ph;
        if (!svga->dpms)
            set_screen_size_monitor(pw, ph, svga->monitor);
        if (video_force_resize_get_monitor(svga->monitor))
            video_force_resize_set_monitor(0, svga->monitor);
    }

    bitmap_t *src_buf = svga->monitor->target_buffer;
    bitmap_t *dst_buf = dev->panel_buf;

    video_wait_for_blit_monitor(svga->monitor);

    neomagic_panel_copy(svga, src_buf, dst_buf, x_start, y_start, src_w, src_h, pw, ph);
    if (dev->dstn) {
        int controls = atomic_load(&dev->panel_controls);
        if (controls != dev->applied_controls) {
            dstn_set_controls(dev->dstn, controls & 255, controls >> 8);
            dev->applied_controls = controls;
        }
        /* Use guest time, including modes with different frame intervals.
           The first blit after a clock change uses one nominal LCD frame. */
        uint64_t now = (uint64_t) (timer_get_now_u64() >> 32);
        unsigned us  = (unsigned) (1000000.0 / NM2093_LCD_FRAME_HZ + 0.5);
        if (dev->panel_tsc && now >= dev->panel_tsc && TIMER_USEC) {
            uint128_t delta = ((uint128_t) (now - dev->panel_tsc) << 32) / TIMER_USEC;
            if (delta <= UINT32_MAX)
                us = (unsigned) delta;
        }
        dev->panel_tsc = now;
        dstn_render(dev->dstn, dst_buf->line, us, NULL, NULL);
    }

    svga->monitor->target_buffer = dst_buf;
    video_blit_memtoscreen_monitor(0, 0, pw, ph, svga->monitor);
    video_wait_for_blit_monitor(svga->monitor);
    svga->monitor->target_buffer = src_buf;
    return 1;
}

static int64_t
neomagic_ceil_div(int64_t a, int64_t b)
{
    return a >= 0 ? (a + b - 1) / b : -((-a) / b);
}

/* With Native Panel Scaling and Fn+F8 expansion on, the overlay is stepped in
   panel pixels (the driver programs 95/800 of a pixel per panel pixel for a
   640-wide destination on the 800x600 panel) while the destination rectangle
   stays in desktop coordinates. The panel copy replicates one desktop pixel
   over the panel pixels that map to it, so sample the overlay at the first
   panel pixel and line of each desktop pixel. Same conditions as the copy. */
static int
neomagic_overlay_stretch(svga_t *svga, int *pw, int *ph, int *sw, int *sh)
{
    neomagic_t *dev = svga->priv;

    if (!dev->panel_scaling || !(dev->gr[0x20] & 0x02) || (dev->gr[0x30] & 0x10) || svga->dpms || svga->scrblank)
        return 0;
    neomagic_panel_size(dev->panel_id, pw, ph);
    *sw = svga->hdisp;
    *sh = svga->vdisp;
    if (*sw <= 0 || *sh <= 0 || *sw > *pw || *sh > *ph || (*sw == *pw && *sh == *ph))
        return 0;
    return 1;
}

static void
neomagic_overlay_draw(svga_t *svga, int displine)
{
    neomagic_t       *dev     = svga->priv;
    const uint8_t    *gr      = dev->gr;
    const hwcursor_t *overlay = &svga->overlay_latch;
    uint32_t          hstep   = (gr[0xc0] << 8) | gr[0xc1];
    uint32_t          vstep   = (gr[0xc2] << 8) | gr[0xc3];
    int               line    = svga->displine - overlay->y;
    int               start   = overlay->x;
    int               end     = overlay->x + overlay->cur_xsize;
    uint64_t          row;
    int               pw = 0, ph = 0, sw = 0, sh = 0;
    int               stretch = neomagic_overlay_stretch(svga, &pw, &ph, &sw, &sh);
    int64_t           pline   = line;

    if (line < 0 || displine < 0 || displine >= 2048 || !svga->monitor->target_buffer || !svga->monitor->target_buffer->line[displine])
        return;
    if (stretch)
        pline = neomagic_ceil_div((int64_t) svga->displine * ph, sh) - neomagic_ceil_div((int64_t) overlay->y * ph, sh);
    row = (uint64_t) overlay->addr + (((uint64_t) pline * vstep) >> 12) * overlay->pitch;
    if (start < -svga->x_add)
        start = -svga->x_add;
    if (end > svga->hdisp)
        end = svga->hdisp;
    if (end > 2048 - svga->x_add)
        end = 2048 - svga->x_add;
    if (row >= NM2093_VRAM_SIZE)
        return;

    /* Limit both taps to the current row. A YUY2 fetch needs a full pair. */
    int      rgb    = gr[0xb0] & NM_OVERLAY_RGB;
    uint32_t bytes  = MIN(overlay->pitch, NM2093_VRAM_SIZE - row);
    uint32_t pixels = rgb ? bytes / 2 : (bytes / 4) * 2;

    for (int x = start; x < end; x++) {
        int64_t  dx   = x - overlay->x;
        uint32_t pos;
        uint32_t sx;
        uint32_t frac;
        uint32_t colour;

        if (stretch)
            dx = neomagic_ceil_div((int64_t) x * pw, sw) - neomagic_ceil_div((int64_t) overlay->x * pw, sw);
        pos  = (uint32_t) (dx * hstep);
        sx   = pos >> 12;
        frac = pos & 0xfff;
        if (sx >= pixels)
            break;
        if ((gr[0xb0] & NM_OVERLAY_KEYED) && !neomagic_overlay_key_match(dev, x))
            continue;
        colour = neomagic_overlay_pixel(&svga->vram[row], sx, rgb);
        if (hstep < 4096 && frac && sx + 1 < pixels)
            colour = neomagic_overlay_blend(colour, neomagic_overlay_pixel(&svga->vram[row], sx + 1, rgb), frac);
        svga->monitor->target_buffer->line[displine][svga->x_add + x] = colour;
    }
}

static int
neomagic_blt_rect_valid(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                        uint32_t pitch, uint32_t bytes, int reverse_x, int reverse_y)
{
    if (!width || !height)
        return 1;
    if ((reverse_x && x < width - 1) || (reverse_y && y < height - 1))
        return 0;
    uint64_t right  = reverse_x ? (uint64_t) x + 1 : (uint64_t) x + width;
    uint64_t bottom = reverse_y ? y : (uint64_t) y + height - 1;
    return right <= pitch && (bottom * pitch + right) * bytes <= NM2093_VRAM_SIZE;
}

static void
neomagic_mark_vram_changed(svga_t *svga, uint32_t offset, uint32_t length)
{
    uint32_t first_page = offset >> 12;
    uint32_t last_page  = (offset + length - 1) >> 12;
    for (uint32_t page = first_page; page <= last_page; page++)
        svga->changedvram[page] = svga->monitor->mon_changeframecount;
}

static uint32_t
neomagic_rop(uint32_t rop, uint32_t source, uint32_t destination)
{
    return ((rop & 1) ? ~source & ~destination : 0) | ((rop & 2) ? ~source & destination : 0) | ((rop & 4) ? source & ~destination : 0) | ((rop & 8) ? source & destination : 0);
}

static int
neomagic_ddraw_operation(uint32_t control, uint32_t operation)
{
    return (control & ~NM_BLT_DEPTH_WIDTH_MASK) == (operation & ~NM_BLT_DEPTH_WIDTH_MASK);
}

static void
neomagic_linear_fill_row(uint8_t *dst, uint32_t length, uint16_t color, unsigned phase)
{
    uint8_t first  = color >> (phase * 8);
    uint8_t second = color >> ((phase ^ 1) * 8);

    if (length == 1 || first == second) {
        memset(dst, first, length);
        return;
    }

    dst[0] = first;
    dst[1] = second;
    for (uint32_t done = 2; done < length;) {
        uint32_t chunk = (length - done < done) ? length - done : done;
        memcpy(dst + done, dst, chunk);
        done += chunk;
    }
}

static int
neomagic_linear_operation(uint32_t control, uint32_t operation)
{
    /*
     * Bits 20-22 are the pattern row, inferred to be ignored without a pattern
     * source. Bit 23 is ignored: Win98 and Win3.1 GDI set it on some steps of
     * their three-operand ROP sequences (physical 380D for pattern fills).
     */
    const uint32_t variable = NM_BLT_DEPTH_WIDTH_MASK | NM_BLT_ROP_MASK | NM_BLT_TRIGGER_DST | NM_BLT_UNUSED_NIBBLE;

    return (control & ~variable) == (operation & ~variable);
}

static int
neomagic_linear_rows_overlap(uint32_t delta, uint32_t pitch, uint32_t length, uint32_t height)
{
    uint32_t rows      = delta / pitch;
    uint32_t remainder = delta % pitch;

    return (rows < height && remainder < length) || (remainder && rows + 1 < height && pitch - remainder < length);
}

/* Matches a coordinate operation with any ROP, depth and width. */
static int
neomagic_xy_operation(uint32_t control, uint32_t operation)
{
    return (control & ~(NM_BLT_DEPTH_WIDTH_MASK | NM_BLT_ROP_MASK)) == operation;
}

static int
neomagic_linear_pattern(uint32_t control)
{
    return neomagic_linear_operation(control & ~NM_BLT_SRC_MONO, NM_BLT_LINEAR_PATTERN);
}

static int
neomagic_blt_trigger_on_dst(uint32_t control)
{
    return ((neomagic_linear_operation(control, NM_BLT_LINEAR_FILL) || neomagic_linear_operation(control & ~(NM_BLT_XY_X_DEC | NM_BLT_XY_Y_DEC), NM_BLT_LINEAR_COPY) || neomagic_linear_operation(control & ~NM_BLT_SOURCE_TRANS, NM_BLT_LINEAR_VRAM_MONO) || neomagic_linear_operation(control & ~NM_BLT_SOURCE_TRANS, NM_BLT_LINEAR_HOST_COLOR) || neomagic_linear_operation(control & ~NM_BLT_SOURCE_TRANS, NM_BLT_LINEAR_HOST_MONO) || neomagic_linear_pattern(control & ~NM_BLT_SOURCE_TRANS)) && (control & NM_BLT_TRIGGER_DST)) || neomagic_ddraw_operation(control, NM_BLT_WINDOWS_DDRAW_KEY_COPY_8);
}

/*
 * Fill with an 8x8 pattern held in video memory: one byte per row when
 * monochrome, otherwise eight pixels per row. Driver-derived from Win98 GDI
 * traces and pattern memory. The row phase is the destination row in
 * coordinate mode and control bits 20-22 in linear mode, where the column
 * follows each pixel's address, even if the pitch then shears the pattern
 * (physical 380D, 8bpp monochrome). Coordinate mode ignores those bits: a physical 380D drew the same 8bpp
 * pattern with them zero, equal to the destination column's phase (as the
 * OS/2 driver sets them) and different from it. Colour patterns can be keyed
 * like copies, and a transparent monochrome pattern leaves the pixels of its
 * clear bits alone (both driver-derived).
 */
static int
neomagic_blt_pattern(neomagic_t *dev, uint32_t pitch, uint32_t bytes)
{
    svga_t  *svga    = &dev->svga;
    uint32_t control = dev->blt_control;
    int      linear  = neomagic_linear_pattern(control & ~NM_BLT_SOURCE_TRANS);
    int      mono    = !!(control & NM_BLT_SRC_MONO);
    int      keyed   = !!(control & NM_BLT_SOURCE_TRANS);
    uint32_t rop     = (control & NM_BLT_ROP_MASK) >> 16;
    uint32_t width = dev->blt_extent & 0xffff, height = dev->blt_extent >> 16;
    uint32_t x = dev->blt_dst & 0xffff, y = dev->blt_dst >> 16;
    uint32_t dst_pitch = linear ? dev->blt_pitch_writes >> 16 : pitch * bytes;
    uint32_t first     = linear ? dev->blt_dst : (y * pitch + x) * bytes;
    uint32_t phase_y   = linear ? (control & NM_BLT_PATTERN_Y_MASK) >> 20 : y & 7;
    /* A monochrome linear pattern is read from its 8-byte row, whatever the low three bits of the source
     * address: the Windows 98 driver offsets the source by the destination row (&7) and a physical 380D
     * started the same row either way, from control bits 20-22 alone (tp380d_s3_pat2_probe.asm). */
    uint32_t src_base  = (linear && mono) ? dev->blt_src & ~7u : dev->blt_src;
    uint32_t length    = mono ? 8 : 64 * bytes;
    uint64_t end       = (uint64_t) first + (uint64_t) (height ? height - 1 : 0) * dst_pitch + (uint64_t) width * bytes;

    if ((!pitch && !linear) || !bytes || !width || !height || (uint64_t) dev->blt_src + length > NM2093_VRAM_SIZE || end > NM2093_VRAM_SIZE || (dev->blt_src < end && dev->blt_src + length > first))
        return 0;
    if (keyed && !mono && (dev->blt_key_written != 0x03 || (bytes == 1 && (dev->blt_key_writes & 0xff) != (dev->blt_key_writes >> 8))))
        return 0;
    uint32_t key = bytes == 2 ? (uint16_t) ((dev->blt_key_writes >> 8) | (dev->blt_key_writes << 8)) : (dev->blt_key_writes & 0xff);
    if (linear ? ((dev->blt_pitch_written & 0x0c) != 0x0c || !dst_pitch || first % bytes || dst_pitch % bytes)
               : (uint64_t) x + width > pitch)
        return 0;

    for (uint32_t row = 0; row < height; row++) {
        uint32_t offset  = first + row * dst_pitch;
        uint32_t pattern = (phase_y + row) & 7;
        for (uint32_t col = 0; col < width; col++) {
            uint32_t pixel  = offset + col * bytes;
            uint32_t column = (pixel / bytes) & 7;
            uint32_t source;
            if (mono) {
                int set = !!(svga->vram[src_base + pattern] & (0x80 >> column));
                if (keyed && !set)
                    continue;
                source = set ? dev->blt_fg : dev->blt_bg;
            } else {
                uint32_t texel = dev->blt_src + (pattern * 8 + column) * bytes;
                source         = svga->vram[texel];
                if (bytes == 2)
                    source |= (uint32_t) svga->vram[texel + 1] << 8;
            }
            if (keyed && !mono && source == key)
                continue;
            uint32_t destination = svga->vram[pixel];
            if (bytes == 2)
                destination |= (uint32_t) svga->vram[pixel + 1] << 8;
            uint32_t result   = neomagic_rop(rop, source, destination);
            svga->vram[pixel] = result;
            if (bytes == 2)
                svga->vram[pixel + 1] = result >> 8;
        }
        neomagic_mark_vram_changed(svga, offset, width * bytes);
    }
    svga->fullchange = svga->monitor->mon_changeframecount;
    return 1;
}

/*
 * An unsupported command draws nothing, ends any host transfer and leaves the
 * engine idle, so that the guest does not hang; no layout is guessed. A guest
 * can repeat one without limit, so only the first ones are logged.
 */
static int
neomagic_blt_log_reject(neomagic_t *dev)
{
    if (dev->blt_rejects > NM_REJECT_LOG_MAX)
        return 0;
    if (dev->blt_rejects++ < NM_REJECT_LOG_MAX)
        return 1;
    pclog("NM2093: further unsupported commands are not logged\n");
    return 0;
}

static void
neomagic_blt_add_busy_time(neomagic_t *dev, uint64_t picoseconds)
{
    uint64_t now = cpu_bus_timestamp();
    /* Preserve the remaining service time of earlier accepted commands. */
    if (timer_is_enabled(&dev->blt_timer) && !TIMER_LESS_THAN_VAL(&dev->blt_timer, now))
        now = timer_get_ts_int(&dev->blt_timer);
    /* Arm from the bus cycle, which may be ahead of the global TSC in a CPU block. */
    timer_disable(&dev->blt_timer);
    dev->blt_timer.ts_integer = now + (uint64_t) (picoseconds * (cpuclock / 1.0e12) + 0.5);
    timer_enable(&dev->blt_timer);
}

static void
neomagic_blt_time_rectangle(neomagic_t *dev, int fill, uint32_t bytes,
                            uint32_t width, uint32_t height)
{
    /*
     * ThinkPad 380D D6, fitted between the last busy and first idle samples
     * after submission. Setup and row costs are in ns, pixel costs in ps.
     * The fit is from linear SRCCOPY and solid fills at both pixel depths.
     * Other ROPs and addressing modes in those families use the same rates.
     */
    static const struct {
        unsigned setup_ns;
        unsigned row_ns;
        unsigned pixel_ps;
    } timing[2][2] = {
        /* VRAM copy, 8 and 16 bpp */
        { { 1030, 457, 10983 }, { 1540, 500, 24932 } },
        /* Solid fill, 8 and 16 bpp */
        { { 1340, 211,  3294 }, { 1360, 223,  7849 } }
    };
    unsigned depth       = bytes - 1;
    uint64_t duration_ps = (timing[fill][depth].setup_ns + (uint64_t) height * timing[fill][depth].row_ns) * 1000;
    duration_ps += (uint64_t) width * height * timing[fill][depth].pixel_ps;
    neomagic_blt_add_busy_time(dev, duration_ps);
}

static void
neomagic_blt(neomagic_t *dev)
{
    static const uint16_t widths[] = { 0, 320, 640, 800, 1024, 1152, 1280, 1600 };
    svga_t               *svga     = &dev->svga;
    uint32_t              control  = dev->blt_control;
    /*
     * Bits above bit 20 of a linear address are not decoded. The OS/2 driver
     * sets them; a physical 380D ignored them in a pattern source address
     * (the destination case is driver-derived).
     */
    if (!(control & NM_BLT_SRC_XY))
        dev->blt_src &= NM2093_ADDRESS_MASK;
    if (!(control & NM_BLT_DST_XY))
        dev->blt_dst &= NM2093_ADDRESS_MASK;
    uint32_t pitch = widths[(control >> 10) & 7];
    uint32_t depth = (control >> 8) & 3;
    uint32_t x = dev->blt_dst & 0xffff, y = dev->blt_dst >> 16;
    uint32_t src_x = dev->blt_src & 0xffff, src_y = dev->blt_src >> 16;
    uint32_t width = dev->blt_extent & 0xffff, height = dev->blt_extent >> 16;
    uint32_t bytes          = depth == 1 ? 1 : depth == 2 ? 2
                                                          : 0;
    uint32_t pitch_bytes    = pitch * bytes;
    uint32_t operation      = control & ~NM_BLT_DEPTH_WIDTH_MASK;
    int      linear_fill    = neomagic_linear_operation(control, NM_BLT_LINEAR_FILL);
    uint32_t directions     = control & (NM_BLT_XY_X_DEC | NM_BLT_XY_Y_DEC);
    /* The source and destination Y directions have only been seen together. */
    int y_dec_valid = !(directions & NM_BLT_XY_Y_DEC) || (directions & NM_BLT_XY_Y_DEC) == NM_BLT_XY_Y_DEC;
    int linear_copy = y_dec_valid && neomagic_linear_operation(control & ~directions, NM_BLT_LINEAR_COPY);
    /* Driver-derived: the 128XD driver copies 24 bpp rows rightwards with X_DEC alone. */
    int      linear_x_dec   = linear_copy && (directions & NM_BLT_XY_X_DEC);
    int      linear_y_dec   = linear_copy && (directions & NM_BLT_XY_Y_DEC);
    uint32_t rop            = (control & NM_BLT_ROP_MASK) >> 16;
    /* Compare the two source halves of the ROP truth table. */
    int linear_copy_uses_source    = linear_copy && ((rop ^ (rop >> 2)) & 3);
    int linear_mono                = neomagic_linear_operation(control & ~NM_BLT_SOURCE_TRANS, NM_BLT_LINEAR_VRAM_MONO);
    int windows_ddraw_key_copy     = neomagic_ddraw_operation(control, NM_BLT_WINDOWS_DDRAW_KEY_COPY_8);
    int windows_ddraw_copy         = linear_copy || windows_ddraw_key_copy;
    int windows_ddraw_transfer     = neomagic_linear_operation(control & ~NM_BLT_SOURCE_TRANS,
                                                               NM_BLT_LINEAR_HOST_COLOR);
    int windows_ddraw_key_transfer = windows_ddraw_transfer && (control & NM_BLT_SOURCE_TRANS);
    /* A solid fill reads no source, so its addressing mode does not matter. */
    int coordinate_fill     = neomagic_xy_operation(control & ~NM_BLT_SRC_XY, NM_BLT_XY_FILL);
    /* Driver-derived: the X.Org driver fills with this form using any ROP. */
    int solid_fill          = neomagic_xy_operation(control, NM_BLT_SOLID_FILL);
    int fill                = solid_fill || coordinate_fill || linear_fill;
    int windows_copy        = neomagic_xy_operation(control, NM_BLT_XY_REVERSE_COPY);
    int windows_forward     = neomagic_xy_operation(control, NM_BLT_XY_COPY);
    int windows_uses_source = (windows_copy || windows_forward) && ((rop ^ (rop >> 2)) & 3);
    int pattern             = neomagic_linear_pattern(control & ~NM_BLT_SOURCE_TRANS)
        || neomagic_xy_operation(control & ~(NM_BLT_SRC_MONO | NM_BLT_PATTERN_Y_MASK | NM_BLT_SOURCE_TRANS), NM_BLT_XY_PATTERN);
    int screen_copy = (neomagic_xy_operation(control & ~directions, NM_BLT_XY_SCREEN_COPY)
                       || neomagic_xy_operation(control & ~directions, NM_BLT_SCREEN_COPY))
        && y_dec_valid;
    int copy      = windows_ddraw_copy || windows_copy || windows_forward || screen_copy;
    int      reverse_x      = linear_x_dec || windows_copy || (screen_copy && (directions & NM_BLT_XY_X_DEC));
    int      reverse_y      = linear_y_dec || windows_copy || (screen_copy && (directions & NM_BLT_XY_Y_DEC));
    int transfer  = windows_ddraw_transfer || (operation & ~NM_BLT_ROP_MASK) == (NM_BLT_WINDOWS_TRANSFER & ~(NM_BLT_DEPTH_WIDTH_MASK | NM_BLT_ROP_MASK));
    uint32_t mono_operation = control & ~(NM_BLT_SOURCE_TRANS | NM_BLT_CLIP | NM_BLT_SRC_XY);
    int      mono           = neomagic_xy_operation(mono_operation, NM_BLT_XY_HOST_MONO)
        || neomagic_xy_operation(mono_operation, NM_BLT_HOST_MONO);
    /* Physical 380D, 8bpp: each row of the stream starts on the next byte. */
    int      linear_host_mono = neomagic_linear_operation(control & ~NM_BLT_SOURCE_TRANS, NM_BLT_LINEAR_HOST_MONO);
    int      vram_mono        = linear_mono || (operation & ~(NM_BLT_ROP_MASK | NM_BLT_SOURCE_TRANS)) == (NM_BLT_WINDOWS_VRAM_MONO & ~NM_BLT_DEPTH_WIDTH_MASK);
    int      vram_mono_trans  = vram_mono && (control & NM_BLT_SOURCE_TRANS);
    uint32_t mono_stride      = (dev->blt_pitch_written & 3) ? dev->blt_pitch_writes & 0xffff : NM_VRAM_MONO_STRIDE;
    /* Driver-derived: the source pitch covers only (width + (bitoff & 7)) bits. */
    uint32_t mono_bit_start = dev->blt_bitoff & 0x07;
    uint64_t source_end     = (uint64_t) dev->blt_src + (uint64_t) (height ? height - 1 : 0) * mono_stride + ((uint64_t) width + mono_bit_start + 7) / 8;
    /* Pre-write fallback matches the reverse-copy probe, not a confirmed reset value. */
    uint32_t windows_src_pitch       = (dev->blt_pitch_written & 3) ? dev->blt_pitch_writes & 0xffff : windows_copy ? 12
                                                                                                                    : pitch_bytes;
    uint64_t windows_forward_end     = (uint64_t) dev->blt_src + (uint64_t) (height ? height - 1 : 0) * windows_src_pitch + (uint64_t) width * bytes;
    uint64_t windows_reverse_span    = (uint64_t) (height ? height - 1 : 0) * windows_src_pitch + (uint64_t) (width ? width - 1 : 0) * bytes;
    uint32_t linear_pitch            = dev->blt_pitch_writes >> 16;
    uint32_t linear_src_pitch        = dev->blt_pitch_writes & 0xffff;
    uint64_t linear_end              = (uint64_t) dev->blt_dst + (uint64_t) (height ? height - 1 : 0) * linear_pitch + (uint64_t) width * bytes;
    uint64_t linear_src_end          = (uint64_t) dev->blt_src + (uint64_t) (height ? height - 1 : 0) * linear_src_pitch + (uint64_t) width * bytes;
    /* A linear copy's address is its first pixel; it extends back along each decrementing axis. */
    uint64_t linear_cols             = (uint64_t) (width ? width - 1 : 0) * bytes;
    uint64_t linear_dst_rows         = (uint64_t) (height ? height - 1 : 0) * linear_pitch;
    uint64_t linear_src_rows         = (uint64_t) (height ? height - 1 : 0) * linear_src_pitch;
    uint64_t linear_dst_before       = (linear_y_dec ? linear_dst_rows : 0) + (linear_x_dec ? linear_cols : 0);
    uint64_t linear_src_before       = (linear_y_dec ? linear_src_rows : 0) + (linear_x_dec ? linear_cols : 0);
    uint64_t linear_dst_after        = (linear_y_dec ? 0 : linear_dst_rows) + (linear_x_dec ? 0 : linear_cols) + bytes;
    uint64_t linear_src_after        = (linear_y_dec ? 0 : linear_src_rows) + (linear_x_dec ? 0 : linear_cols) + bytes;
    int      linear_dst_outside      = dev->blt_dst < linear_dst_before || dev->blt_dst + linear_dst_after > NM2093_VRAM_SIZE;
    int      linear_src_outside      = dev->blt_src < linear_src_before || dev->blt_src + linear_src_after > NM2093_VRAM_SIZE;
    uint64_t dst_start               = ((uint64_t) y * pitch + x) * bytes;
    uint64_t dst_end                 = ((uint64_t) (y + (height ? height - 1 : 0)) * pitch + x + width) * bytes;
    /*
     * The width field (bits 10-12) gives the screen width for coordinate
     * addresses; linear operations take their pitches from the pitch
     * register. Driver-derived: the NT 3.51 driver leaves it zero for
     * linear operations.
     */
    int linear_addressing = linear_fill || windows_ddraw_copy || windows_ddraw_transfer || linear_mono || linear_host_mono;
    /*
     * A single row never steps by the source pitch. Driver-derived: the NT 4
     * IBM 3.34 driver copies one 24 bpp row from offscreen with it zero.
     */
    int linear_src_pitch_invalid = bytes && height > 1
        && (dev->blt_pitch_written != 0x0f || !linear_src_pitch || linear_src_pitch % bytes
            || (uint64_t) width * bytes > linear_src_pitch);

    neomagic_log("NM2093: blit control=%08x dst=%08x extent=%08x src=%08x bitoff=%08x fg=%08x bg=%08x pitch=%08x\n",
                 control, dev->blt_dst, dev->blt_extent, dev->blt_src, dev->blt_bitoff,
                 dev->blt_fg, dev->blt_bg, dev->blt_pitch_writes);
    /* Host-monochrome bits arrive through the data window, not blt_src. */
    if (pattern && !dev->transfer_active && neomagic_blt_pattern(dev, pitch, bytes))
        return;
    if (dev->transfer_active || (!fill && !copy && !transfer && !mono && !vram_mono && !linear_host_mono) || (!pitch && !linear_addressing) || !bytes || (linear_fill && ((dev->blt_pitch_written & 0x0c) != 0x0c || !linear_pitch || dev->blt_dst % bytes || linear_pitch % bytes || !width || !height || linear_end > NM2093_VRAM_SIZE)) || (windows_ddraw_copy && (((dev->blt_pitch_written & 0x0c) != 0x0c) || !linear_pitch || !width || !height || dev->blt_dst % bytes || linear_pitch % bytes || (uint64_t) width * bytes > linear_pitch || ((linear_copy_uses_source || windows_ddraw_key_copy) && (dev->blt_src % bytes || linear_src_pitch_invalid)) || linear_dst_outside || ((linear_copy_uses_source || windows_ddraw_key_copy) && (linear_src_outside || (!linear_x_dec && !linear_y_dec && dev->blt_src < linear_end && dev->blt_dst < linear_src_end && (windows_ddraw_key_copy || linear_pitch != linear_src_pitch || (dev->blt_dst > dev->blt_src && neomagic_linear_rows_overlap(dev->blt_dst - dev->blt_src, linear_pitch, width * bytes, height)))))))) || ((windows_ddraw_key_copy || windows_ddraw_key_transfer) && (dev->blt_key_written != 0x03 || dev->blt_bitoff || (bytes == 1 ? (dev->blt_key_writes & 0xff) != (dev->blt_key_writes >> 8) : bytes != 2))) || (windows_ddraw_transfer && ((dev->blt_pitch_written & 0x0c) != 0x0c || !linear_pitch || (uint64_t) width * bytes > linear_pitch || !width || !height || dev->blt_src || linear_end > NM2093_VRAM_SIZE || (((uint64_t) width * bytes + 3) & ~3ull) * height > NM_BLT_DATA)) || (transfer && !windows_ddraw_transfer && (dev->blt_src || !width || !height)) || ((mono || linear_host_mono) && (!width || !height)) || ((mono || linear_host_mono) && (dev->blt_bitoff > 7 || (dev->blt_bitoff && height > 1))) || (linear_host_mono && (dev->blt_dst % bytes || linear_end > NM2093_VRAM_SIZE || (height > 1 && ((dev->blt_pitch_written & 0x0c) != 0x0c || !linear_pitch || linear_pitch % bytes)))) || (windows_copy && windows_uses_source && width && height && (dev->blt_src < windows_reverse_span || (uint64_t) dev->blt_src + bytes > NM2093_VRAM_SIZE)) || (windows_forward && windows_uses_source && width && height && windows_forward_end > NM2093_VRAM_SIZE) || (linear_mono && (dev->blt_pitch_written != 0x0f || !linear_pitch || !linear_src_pitch || !width || !height || dev->blt_dst % bytes || linear_pitch % bytes || linear_end > NM2093_VRAM_SIZE || source_end > NM2093_VRAM_SIZE || (dev->blt_src < linear_end && source_end > dev->blt_dst))) || (vram_mono && !linear_mono && width && height && (source_end > NM2093_VRAM_SIZE || (dev->blt_src < dst_end && source_end > dst_start))) || (!linear_fill && !linear_mono && !linear_host_mono && !windows_ddraw_copy && !windows_ddraw_transfer && !neomagic_blt_rect_valid(x, y, width, height, pitch, bytes, reverse_x, reverse_y)) || (copy && !windows_ddraw_copy && !windows_copy && !windows_forward && !neomagic_blt_rect_valid(src_x, src_y, width, height, pitch, bytes, reverse_x, reverse_y))) {
        if (neomagic_blt_log_reject(dev))
            pclog("NM2093: unsupported blit control=%08x dst=%08x extent=%08x src=%08x bitoff=%08x fg=%08x bg=%08x clip=%08x/%08x transfer_active=%u pitch=%08x/%02x key=%04x/%02x\n",
                  control, dev->blt_dst, dev->blt_extent, dev->blt_src, dev->blt_bitoff, dev->blt_fg, dev->blt_bg,
                  dev->blt_clip_lt, dev->blt_clip_rb, dev->transfer_active, dev->blt_pitch_writes,
                  dev->blt_pitch_written, dev->blt_key_writes, dev->blt_key_written);
        neomagic_log("NM2093: clip lt=%08x rb=%08x\n", dev->blt_clip_lt, dev->blt_clip_rb);
        dev->transfer_active = 0;
        return;
    }
    if (vram_mono) {
        if (!width || !height)
            return;
        for (uint32_t row = 0; row < height; row++) {
            for (uint32_t col = 0; col < width; col++) {
                uint32_t bit  = col + mono_bit_start;
                uint8_t  bits = svga->vram[dev->blt_src + row * mono_stride + bit / 8];
                if (vram_mono_trans && !(bits & (0x80 >> (bit & 7))))
                    continue;
                uint32_t offset      = linear_mono ? dev->blt_dst + row * linear_pitch + col * bytes : ((y + row) * pitch + x + col) * bytes;
                uint32_t destination = svga->vram[offset];
                if (bytes == 2)
                    destination |= (uint32_t) svga->vram[offset + 1] << 8;
                uint32_t source    = (bits & (0x80 >> (bit & 7))) ? dev->blt_fg : dev->blt_bg;
                uint32_t result    = neomagic_rop((control & NM_BLT_ROP_MASK) >> 16, source, destination);
                svga->vram[offset] = result;
                if (bytes == 2)
                    svga->vram[offset + 1] = result >> 8;
            }
            uint32_t row_offset = linear_mono ? dev->blt_dst + row * linear_pitch : ((y + row) * pitch + x) * bytes;
            neomagic_mark_vram_changed(svga, row_offset, width * bytes);
        }
        svga->fullchange = svga->monitor->mon_changeframecount;
        return;
    }
    if (transfer || mono || linear_host_mono) {
        dev->transfer_x      = windows_ddraw_transfer ? dev->blt_dst : x;
        dev->transfer_y      = y;
        dev->transfer_width  = width;
        dev->transfer_height = height;
        dev->transfer_pitch  = windows_ddraw_transfer ? linear_pitch : pitch;
        dev->transfer_base   = 0;
        if (linear_host_mono) {
            /* The destination pitch only matters from the second row on. */
            dev->transfer_base  = dev->blt_dst;
            dev->transfer_pitch = (height > 1) ? linear_pitch / bytes : 0;
            dev->transfer_x     = 0;
            dev->transfer_y     = 0;
        }
        dev->transfer_row         = 0;
        dev->transfer_col         = 0;
        dev->transfer_mono_offset = 0;
        dev->transfer_byte_offset = 0;
        /* The linear form skips the same way (driver-derived: NT 3.51 text). */
        dev->transfer_bit_start   = (mono || linear_host_mono) ? dev->blt_bitoff : 0;
        dev->transfer_linear      = windows_ddraw_transfer;
        dev->transfer_bytes       = bytes;
        dev->transfer_keyed       = windows_ddraw_key_transfer;
        /* The 16-bit key register holds the colour byte-swapped (as for the keyed copy). */
        dev->transfer_key         = bytes == 2 ? (uint16_t) ((dev->blt_key_writes >> 8) | (dev->blt_key_writes << 8)) : (dev->blt_key_writes & 0xff);
        dev->transfer_mono        = mono || linear_host_mono;
        dev->transfer_rop         = (control & NM_BLT_ROP_MASK) >> 16;
        dev->transfer_fg          = dev->blt_fg;
        dev->transfer_bg          = dev->blt_bg;
        dev->transfer_opaque      = !(control & NM_BLT_SOURCE_TRANS);
        dev->transfer_clip_lt     = (control & NM_BLT_CLIP) ? dev->blt_clip_lt : 0;
        dev->transfer_clip_rb     = (control & NM_BLT_CLIP) ? dev->blt_clip_rb : 0xffffffffu;
        dev->transfer_active      = 1;
        return;
    }
    if (!width || !height)
        return;
    neomagic_blt_time_rectangle(dev, fill, bytes, width, height);
    if (linear_fill) {
        uint32_t length      = width * bytes;
        uint8_t *first       = svga->vram + dev->blt_dst;
        uint16_t color       = dev->blt_fg;
        int      phase_steps = bytes == 1 && (linear_pitch & 1) && (uint8_t) color != (color >> 8);

        if (rop != 0x0c) {
            for (uint32_t row = 0; row < height; row++) {
                uint32_t offset = dev->blt_dst + row * linear_pitch;
                for (uint32_t col = 0; col < width; col++) {
                    uint32_t pixel       = offset + col * bytes;
                    uint32_t destination = svga->vram[pixel];
                    if (bytes == 2)
                        destination |= (uint32_t) svga->vram[pixel + 1] << 8;
                    uint32_t source = color;
                    if (bytes == 1)
                        source >>= (pixel & 1) * 8;
                    uint32_t result   = neomagic_rop(rop, source, destination);
                    svga->vram[pixel] = result;
                    if (bytes == 2)
                        svga->vram[pixel + 1] = result >> 8;
                }
                neomagic_mark_vram_changed(svga, offset, length);
            }
            svga->fullchange = svga->monitor->mon_changeframecount;
            return;
        }
        /* D6 measured alternating foreground bytes in linear 8-bit fills.
           Select the byte by destination parity, as for coordinate fills. */
        neomagic_linear_fill_row(first, length, color, bytes == 1 ? dev->blt_dst & 1 : 0);
        neomagic_mark_vram_changed(svga, dev->blt_dst, length);
        for (uint32_t row = 1; row < height; row++) {
            uint32_t offset = dev->blt_dst + row * linear_pitch;
            if (phase_steps)
                neomagic_linear_fill_row(svga->vram + offset, length, color, offset & 1);
            else if (linear_pitch >= length)
                memcpy(svga->vram + offset, first, length);
            else
                memmove(svga->vram + offset, first, length);
            neomagic_mark_vram_changed(svga, offset, length);
        }
        svga->fullchange = svga->monitor->mon_changeframecount;
        return;
    }
    for (uint32_t row = 0; row < height; row++) {
        uint32_t dst_row = reverse_y ? y - row : y + row;
        uint32_t src_row = reverse_y ? src_y - row : src_y + row;
        /* Linear row and pixel steps; negative ones wrap in unsigned arithmetic. */
        uint32_t dst_line = dev->blt_dst + row * (linear_y_dec ? 0u - linear_pitch : linear_pitch);
        uint32_t src_line = dev->blt_src + row * (linear_y_dec ? 0u - linear_src_pitch : linear_src_pitch);
        uint32_t step     = linear_x_dec ? 0u - bytes : bytes;
        for (uint32_t col = 0; col < width; col++) {
            uint32_t dst_col = reverse_x ? x - col : x + col;
            uint32_t src_col = reverse_x ? src_x - col : src_x + col;
            uint32_t offset  = (linear_fill || windows_ddraw_copy) ? dst_line + col * step : (dst_row * pitch + dst_col) * bytes;
            uint32_t value   = dev->blt_fg;
            if (coordinate_fill && bytes == 1)
                value >>= (dst_col & 1) * 8;
            if (copy) {
                value = 0;
                if ((!linear_copy && !windows_copy && !windows_forward) || linear_copy_uses_source || windows_uses_source) {
                    uint32_t source = windows_ddraw_copy ? src_line + col * step
                        : windows_copy                   ? dev->blt_src - row * windows_src_pitch - col * bytes
                        : windows_forward                ? dev->blt_src + row * windows_src_pitch + col * bytes
                                                         : (src_row * pitch + src_col) * bytes;
                    value           = svga->vram[source];
                    if (bytes == 2)
                        value |= (uint32_t) svga->vram[source + 1] << 8;
                }
                if (windows_ddraw_key_copy && value == (bytes == 2 ? (uint16_t) ((dev->blt_key_writes >> 8) | (dev->blt_key_writes << 8)) : (dev->blt_key_writes & 0xff)))
                    continue;
                if (rop != 0x0c && !windows_ddraw_key_copy) {
                    uint32_t destination = svga->vram[offset] | (bytes == 2 ? (uint32_t) svga->vram[offset + 1] << 8 : 0);
                    value                = neomagic_rop(rop, value, destination);
                }
            } else if (rop != 0x0c) {
                uint32_t destination = svga->vram[offset] | (bytes == 2 ? (uint32_t) svga->vram[offset + 1] << 8 : 0);
                value                = neomagic_rop(rop, value, destination);
            }
            svga->vram[offset] = value;
            if (bytes == 2)
                svga->vram[offset + 1] = value >> 8;
        }
        uint32_t dst_col    = reverse_x ? x - (width - 1) : x;
        uint32_t row_offset = (linear_fill || windows_ddraw_copy) ? dst_line - (linear_x_dec ? (width - 1) * bytes : 0)
                                                                  : (dst_row * pitch + dst_col) * bytes;
        neomagic_mark_vram_changed(svga, row_offset, width * bytes);
    }
    svga->fullchange = svga->monitor->mon_changeframecount;
}

static void
neomagic_color_transfer_complete(neomagic_t *dev)
{
    /*
     * D6: busy survives the last dword in linear and coordinate colour
     * uploads. The observed tail is short across all tested stream lengths.
     */
    dev->transfer_active = 0;
    neomagic_blt_add_busy_time(dev, 1200000);
}

static void
neomagic_transfer_write(neomagic_t *dev, uint32_t offset, uint32_t val, unsigned size)
{
    if (!dev->transfer_active) {
        neomagic_log("NM2093: transfer data without active command offset=%06x size=%u\n", offset, size);
        return;
    }
    /*
     * The data window is a port: the offset within it does not place the data.
     * Physical 380D: it takes dwords written at the window base or at rising
     * offsets. Drivers also restart it each row or wrap it at 4 KiB.
     */
    if (size != 4) {
        if (neomagic_blt_log_reject(dev))
            pclog("NM2093: unsupported transfer data offset=%06x size=%u\n", offset, size);
        dev->transfer_active = 0;
        return;
    }
    if (dev->transfer_linear) {
        /*
         * Each row is consumed as whole dwords and its padding bytes are discarded.
         * Physical 380D: coordinate transfers matched row padding, an odd-width
         * 16-bit linear transfer stayed busy after a tightly packed stream, and a
         * driver-mediated 347x20 upload matched the padded model. No register
         * trace of the physical linear path exists, and the extent trigger is
         * unmeasured.
         */
        uint32_t position     = dev->transfer_byte_offset;
        uint32_t row_bytes    = dev->transfer_width * dev->transfer_bytes;
        uint32_t stream_pitch = (row_bytes + 3) & ~3u;
        uint32_t total        = stream_pitch * dev->transfer_height;
        for (unsigned i = 0; i < 4 && position + i < total; i++) {
            uint32_t byte_position = position + i;
            if (byte_position % stream_pitch >= row_bytes)
                continue;
            uint8_t value = val >> (i * 8);
            /* A 16-bit pixel is compared whole: rows are dword aligned, so both its bytes are in this dword. */
            if (dev->transfer_keyed && (dev->transfer_bytes == 2 ? (uint16_t) (val >> ((i & ~1u) * 8)) : value) == dev->transfer_key)
                continue;
            uint32_t dst = dev->transfer_x + (byte_position / stream_pitch) * dev->transfer_pitch + byte_position % stream_pitch;
            if (dev->transfer_rop != 0x0c)
                value = neomagic_rop(dev->transfer_rop, value, dev->svga.vram[dst]);
            dev->svga.vram[dst] = value;
            neomagic_mark_vram_changed(&dev->svga, dst, 1);
        }
        dev->svga.fullchange = dev->svga.monitor->mon_changeframecount;
        dev->transfer_byte_offset += 4;
        if (dev->transfer_byte_offset >= total)
            neomagic_color_transfer_complete(dev);
        return;
    }
    if (dev->transfer_mono) {
        uint32_t left = dev->transfer_clip_lt & 0xffff, top = dev->transfer_clip_lt >> 16;
        uint32_t right = dev->transfer_clip_rb & 0xffff, bottom = dev->transfer_clip_rb >> 16;
        /*
         * A row skips its first bitoff bits (driver-derived: the OS/2 4.52 GRADD
         * driver sends enough data for them). Only single rows use a skip.
         */
        uint32_t row_bytes = (dev->transfer_width + dev->transfer_bit_start + 7) / 8;
        for (unsigned i = 0; i < 4; i++) {
            uint32_t byte_position = dev->transfer_mono_offset + i;
            uint32_t row           = byte_position / row_bytes;
            if (row >= dev->transfer_height)
                break;
            uint32_t byte_column = byte_position % row_bytes;
            uint32_t y           = dev->transfer_y + row;
            uint8_t  bits        = val >> (i * 8);
            for (uint32_t bit = 0; bit < 8; bit++) {
                uint32_t col = byte_column * 8 + bit;
                if (col < dev->transfer_bit_start)
                    continue;
                col -= dev->transfer_bit_start;
                if (col >= dev->transfer_width)
                    break;
                uint32_t x   = dev->transfer_x + col;
                int      set = !!(bits & (0x80 >> bit));
                if (y >= top && y < bottom && x >= left && x < right && (set || dev->transfer_opaque)) {
                    uint32_t dst         = dev->transfer_base + (y * dev->transfer_pitch + x) * dev->transfer_bytes;
                    uint32_t destination = dev->svga.vram[dst];
                    if (dev->transfer_bytes == 2)
                        destination |= (uint32_t) dev->svga.vram[dst + 1] << 8;
                    uint32_t source = set ? dev->transfer_fg : dev->transfer_bg;
                    /*
                     * Physical 380D: at 8bpp the two low colour bytes
                     * alternate by destination address, as in a fill.
                     */
                    if (dev->transfer_bytes == 1)
                        source >>= (dst & 1) * 8;
                    uint32_t value      = neomagic_rop(dev->transfer_rop, source, destination);
                    dev->svga.vram[dst] = value;
                    if (dev->transfer_bytes == 2)
                        dev->svga.vram[dst + 1] = value >> 8;
                    neomagic_mark_vram_changed(&dev->svga, dst, dev->transfer_bytes);
                }
            }
        }
        dev->svga.fullchange = dev->svga.monitor->mon_changeframecount;
        dev->transfer_mono_offset += 4;
        if (dev->transfer_mono_offset >= row_bytes * dev->transfer_height)
            dev->transfer_active = 0;
        return;
    }
    uint32_t dst              = ((dev->transfer_y + dev->transfer_row) * dev->transfer_pitch + dev->transfer_x + dev->transfer_col) * dev->transfer_bytes;
    unsigned pixels_per_write = 4 / dev->transfer_bytes;
    for (unsigned pixel = 0; pixel < pixels_per_write; pixel++) {
        if (dev->transfer_col + pixel >= dev->transfer_width)
            break;
        uint32_t offset = dst + pixel * dev->transfer_bytes;
        uint16_t value  = val >> (pixel * dev->transfer_bytes * 8);
        if (dev->transfer_rop != 0x0c) {
            uint16_t destination = dev->svga.vram[offset] | (dev->transfer_bytes == 2 ? (uint16_t) dev->svga.vram[offset + 1] << 8 : 0);
            value                = neomagic_rop(dev->transfer_rop, value, destination);
        }
        dev->svga.vram[offset] = value;
        if (dev->transfer_bytes == 2)
            dev->svga.vram[offset + 1] = value >> 8;
    }
    uint32_t pixels_written = dev->transfer_width - dev->transfer_col;
    if (pixels_written > pixels_per_write)
        pixels_written = pixels_per_write;
    neomagic_mark_vram_changed(&dev->svga, dst, pixels_written * dev->transfer_bytes);
    dev->svga.fullchange = dev->svga.monitor->mon_changeframecount;
    dev->transfer_col += pixels_per_write;
    if (dev->transfer_col >= dev->transfer_width) {
        dev->transfer_col = 0;
        if (++dev->transfer_row == dev->transfer_height)
            neomagic_color_transfer_complete(dev);
    }
}

static uint32_t *
neomagic_blt_register(neomagic_t *dev, uint32_t offset)
{
    switch (offset & ~3u) {
        case NM_BLT_CONTROL:
            return &dev->blt_control;
        case NM_BLT_FG:
            return &dev->blt_fg;
        case NM_BLT_BG:
            return &dev->blt_bg;
        case NM_BLT_CLIP_LT:
            return &dev->blt_clip_lt;
        case NM_BLT_CLIP_RB:
            return &dev->blt_clip_rb;
        case NM_BLT_BITOFF:
            return &dev->blt_bitoff;
        case NM_BLT_SRC:
            return &dev->blt_src;
        case NM_BLT_DST:
            return &dev->blt_dst;
        case NM_BLT_EXTENT:
            return &dev->blt_extent;
        default:
            return NULL;
    }
}

/* The drawing engine is busy: a host transfer is open, or the measured service time has not elapsed. */
static int
neomagic_blt_busy(neomagic_t *dev)
{
    return dev->transfer_active || (timer_is_enabled(&dev->blt_timer) &&
                                    !TIMER_LESS_THAN_VAL(&dev->blt_timer, cpu_bus_timestamp()));
}

static uint8_t
neomagic_mmio_read(uint32_t addr, void *priv)
{
    neomagic_t *dev    = priv;
    uint32_t    offset = addr - dev->fb_bar - 0x200000;
    uint32_t   *reg    = neomagic_blt_register(dev, offset);

    /*
     * D6 observed 00000800h idle and 00000801h busy. VRAM writes
     * are synchronous here, with bit 0 held for the measured service
     * time. The FIFO field stays at eight.
     */
    if (offset == 0)
        return neomagic_blt_busy(dev);
    if (offset < 4)
        return offset == 1 ? 0x08 : 0x00;
    /* DOS text and active 16-bit cursor probes read zero; writes remain latched. */
    if (offset >= NM_CURSOR_CONTROL && offset < NM_CURSOR_CONTROL + sizeof(dev->cursor_regs))
        return 0;
    if (reg)
        return *reg >> ((offset & 3) * 8);
    return 0xff;
}

static void
neomagic_mmio_write(uint32_t addr, uint8_t val, void *priv)
{
    neomagic_t *dev    = priv;
    uint32_t    offset = addr - dev->fb_bar - 0x200000;
    uint32_t   *reg    = neomagic_blt_register(dev, offset);

    if (offset >= NM_CURSOR_CONTROL && offset < NM_CURSOR_CONTROL + sizeof(dev->cursor_regs)) {
        dev->cursor_regs[offset - NM_CURSOR_CONTROL] = val;
        if (offset == NM_CURSOR_CONTROL)
            dev->gr[0x82] = val;
        neomagic_cursor_update(dev);
    } else if (offset >= NM_BLT_DATA) {
        neomagic_transfer_write(dev, offset, val, 1);
    } else if (offset >= NM_BLT_KEY && offset < NM_BLT_KEY + 2) {
        unsigned shift      = (offset - NM_BLT_KEY) * 8;
        dev->blt_key_writes = (dev->blt_key_writes & ~(0xffu << shift)) | ((uint16_t) val << shift);
        dev->blt_key_written |= 1u << (offset - NM_BLT_KEY);
    } else if (offset >= NM_BLT_PITCH && offset < NM_BLT_PITCH + 4) {
        unsigned shift        = (offset - NM_BLT_PITCH) * 8;
        dev->blt_pitch_writes = (dev->blt_pitch_writes & ~(0xffu << shift)) | ((uint32_t) val << shift);
        dev->blt_pitch_written |= 1u << (offset - NM_BLT_PITCH);
    } else if (reg) {
        unsigned shift = (offset & 3) * 8;
        *reg           = (*reg & ~(0xffu << shift)) | ((uint32_t) val << shift);
        if (offset == NM_BLT_CONTROL + 1)
            dev->gr[0x45] = val;
        int linear_trigger = neomagic_blt_trigger_on_dst(dev->blt_control);
        if ((linear_trigger && offset == NM_BLT_DST + 3) || (!linear_trigger && offset == NM_BLT_EXTENT + 3))
            neomagic_blt(dev);
    } else {
        neomagic_log("NM2093: unimplemented MMIO write offset=%06x value=%02x\n", offset, val);
    }
}

static uint16_t
neomagic_mmio_readw(uint32_t addr, void *priv)
{
    return neomagic_mmio_read(addr, priv) | (neomagic_mmio_read(addr + 1, priv) << 8);
}

static uint32_t
neomagic_mmio_readl(uint32_t addr, void *priv)
{
    return neomagic_mmio_readw(addr, priv) | ((uint32_t) neomagic_mmio_readw(addr + 2, priv) << 16);
}

static void
neomagic_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    neomagic_t *dev    = priv;
    uint32_t    offset = addr - dev->fb_bar - 0x200000;
    if (offset >= NM_BLT_DATA) {
        neomagic_transfer_write(dev, offset, val, 2);
        return;
    }
    neomagic_mmio_write(addr, val, priv);
    neomagic_mmio_write(addr + 1, val >> 8, priv);
}

static void
neomagic_mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    neomagic_t *dev    = priv;
    uint32_t    offset = addr - dev->fb_bar - 0x200000;
    if (offset >= NM_BLT_DATA) {
        neomagic_transfer_write(dev, offset, val, 4);
        return;
    }
    neomagic_mmio_writew(addr, val, priv);
    neomagic_mmio_writew(addr + 2, val >> 16, priv);
}

/*
 * VCLK0-3 are selected by Misc Output bits 2-3. GR98-9B hold the numerators
 * (bit 7 halves the result) and GR9C-9F the denominators. The formula and
 * VCLK3 layout come from the X.Org/Linux drivers; the VCLK0-2 pairing is
 * inferred from the VBIOS values, which give the standard VGA, 40 and 65 MHz
 * clocks. Not measured on hardware.
 */
static double
neomagic_vclk(const neomagic_t *dev, svga_t *svga)
{
    const unsigned select = (svga->miscout >> 2) & 3;
    const uint8_t  num    = dev->gr[0x98 + select];
    const uint8_t  den    = dev->gr[0x9c + select];
    double         freq;

    /* Not programmed yet (before VBIOS POST): keep the VGA clock. */
    if (!num && !den)
        return (cpuclock * (double) (1ULL << 32)) / svga->clock;

    freq = 14318181.0 * ((num & 0x7f) + 1) / ((den & 0x1f) + 1);
    if (num & 0x80)
        freq /= 2.0;

    /*
     * With the LCD on, the vertical retrace status follows the panel, not
     * the CRTC timings: on the 380D every mode (text 03h, 12h, 13h, VBE 101h,
     * 103h, 110h, 111h, 113h, 114h) showed 60-61 retraces per second while
     * GR98-9F stayed at the same VCLK, and the blanking edges per second were
     * the mode's active line count times that rate (tests/machine/
     * tp380d_retrace_probe.asm, ainotes/380d-jztime-results.md) [M]. 60.45 Hz
     * is what the 800x600 VBIOS timings give (1056x628 at 40.09 MHz). Set the
     * dot clock so the frame, as the CRTC programs it, lasts one panel frame.
     * The line time here is the one svga_recalctimings() derives, including
     * the doubling for SR01 bit 3.
     */
    if (dev->gr[0x20] & 0x02) {
        const double dots = (double) svga->htotal * svga->char_width * ((svga->seqregs[1] & 8) ? 2.0 : 1.0) * svga->vtotal;

        if (dots > 0.0)
            freq = dots * NM2093_LCD_FRAME_HZ;
    }
    svga->clock = (cpuclock * (double) (1ULL << 32)) / freq;
    return freq;
}

/* Effective bandwidth and read headroom fitted to the 380D's banked
   transfer rates. Both are in bytes per second. */
#define NM2093_DRAM_BYTES_PER_SEC 253e6
#define NM2093_READ_SLACK_BPS     12.2e6

static void
neomagic_update_scanout_timing(neomagic_t *dev, svga_t *svga, double dot_freq)
{
    dev->read_done           = 0;
    dev->linear_write_w_fp   = (int) (pci_timing * 4.45 * 256.0 + 0.5);
    dev->linear_write_l_fp   = (int) (pci_timing * 4.95 * 256.0 + 0.5);
    dev->unbursted_write_fp  = (int) (pci_timing * 3.6 * 256.0 + 0.5);
    dev->scanout_enabled     = 0;
    dev->scanout_total_lines = 0;
    dev->scanout_start_line  = 0;
    dev->scanout_end_line    = 0;
    dev->scanout_write_fp    = 0;
    dev->scanout_read_fp     = 0;

    if (svga->dpms || (svga->scrblank & 0x20) || !(svga->gdcreg[6] & 1) ||
        svga->render == svga_render_blank || svga->dispend <= 0 || svga->vtotal <= 0 || svga->hdisp <= 0)
        return;

    int scan_bytes;
    switch (dev->gr[0x90] & 7) {
        case 1:
            scan_bytes = svga->hdisp;
            break;
        case 2:
        case 3:
            scan_bytes = svga->hdisp * 2;
            break;
        case 4:
            scan_bytes = svga->hdisp * 3;
            break;
        default:
            scan_bytes = svga->chain4 ? (svga->lowres ? (svga->hdisp >> 1) : svga->hdisp) : (svga->hdisp >> 1);
            break;
    }
    if (scan_bytes <= 0)
        return;

    double line_hz = 0.0;
    if (dev->gr[0x20] & 0x02) {
        int pw = 800;
        int ph = 600;

        neomagic_panel_size(dev->panel_id, &pw, &ph);
        const int panel_vtotal = ph + NM2093_LCD_VBLANK_LINES;
        const int active_lines = (svga->dispend < ph) ? svga->dispend : ph;
        const int border_top   = (ph > active_lines) ? ((ph - active_lines) / 2) : 0;

        /*
         * Center smaller modes inside the panel frame, splitting the 28-line
         * vertical blanking period into 10 front-porch lines before VSYNC and
         * 18 sync/back-porch lines after VSYNC (matching the 640x480 CRTC
         * dispend=480, vsyncstart=490 split).
         */
        dev->scanout_total_lines = panel_vtotal;
        dev->scanout_start_line  = 18 + border_top;
        dev->scanout_end_line    = dev->scanout_start_line + active_lines;
        line_hz                  = (double) panel_vtotal * NM2093_LCD_FRAME_HZ;
    } else {
        const double line_dots = (double) svga->htotal * svga->char_width * ((svga->seqregs[1] & 8) ? 2.0 : 1.0);

        if (line_dots > 0.0 && dot_freq > 0.0)
            line_hz = dot_freq / line_dots;
    }
    if (line_hz <= 0.0)
        return;

    double b_scan = (double) scan_bytes * line_hz;
    if (b_scan > 0.75 * NM2093_DRAM_BYTES_PER_SEC)
        b_scan = 0.75 * NM2093_DRAM_BYTES_PER_SEC;

    const double w_extra  = (pci_timing * 2.8) * (b_scan / (NM2093_DRAM_BYTES_PER_SEC - b_scan));
    const double b_eff    = (b_scan > NM2093_READ_SLACK_BPS) ? (b_scan - NM2093_READ_SLACK_BPS) : 0.0;
    const double pressure = 15.0 * b_eff / (NM2093_DRAM_BYTES_PER_SEC - b_eff);
    const double r_extra  = pci_timing * pressure;

    dev->scanout_enabled  = 1;
    dev->scanout_write_fp = (int) (w_extra * 256.0 + 0.5);
    dev->scanout_read_fp  = (int) (r_extra * 256.0 + 0.5);

    /*
     * Interpolate the 380D active-minus-retrace waits for linear reads.
     * Use the dense read cost in PCI clocks as the measure of scanout
     * demand. At low demand the measured wait stays near the dense cost.
     * At intermediate demand a short idle interval increases contention,
     * while at higher demand the same interval reduces it. Bound the
     * corrections outside the measured range. The turnaround after one
     * outstanding write peaks in the same intermediate region.
     */
    const double middle = MIN(1.0, MAX(0.0, (pressure - 1.0) / 1.5));
    const double high   = MIN(1.0, MAX(0.0, pressure - 2.5));
    const double scale  = pci_timing * 256.0;

    dev->paced_read_fp = (int) ((pressure + middle - 3.25 * high) * scale + 0.5);
    dev->idle_read_fp  = (int) ((pressure - middle) * scale + 0.5);
    dev->turnaround_fp = (int) (3.5 * (middle - high) * scale + 0.5);
}

static void
neomagic_recalctimings(svga_t *svga)
{
    neomagic_t *dev = svga->priv;

    /*
     * With the LCD on, the panel drives its own vertical frame timing and
     * ignores CRTC vertical sync/total values shorter than the active display
     * height (for example, the Win98 driver leaves CR07=F0h when switching
     * 800x600 -> 1024x768, giving vsyncstart=515 and vtotal=550 for dispend=600).
     * Keep vsyncstart and vtotal past dispend so all active rows are rendered.
     */
    if ((dev->gr[0x20] & 0x02) && svga->dispend > 0) {
        if (svga->vsyncstart < svga->dispend)
            svga->vsyncstart = svga->dispend + 1;
        if (svga->vtotal < svga->vsyncstart + 2)
            svga->vtotal = svga->vsyncstart + 27;
    }

    const double dot_freq = neomagic_vclk(dev, svga);

    svga->rowoffset |= (dev->gr[0x0f] & 0x0f) << 8;
    svga->memaddr_latch = (svga->crtc[0x0c] << 8) | svga->crtc[0x0d] | ((dev->gr[0x0e] & 0x0f) << 16);
    svga->memaddr_latch += (svga->crtc[8] & 0x60) >> 5;
    if ((svga->gdcreg[6] & 1) && svga->render != svga_render_blank) {
        switch (dev->gr[0x90] & 7) {
            case 1:
                svga->map8   = svga->pallook;
                svga->render = svga->lowres ? svga_render_8bpp_lowres : svga_render_8bpp_highres;
                break;
            case 2:
                svga->render = svga->lowres ? svga_render_15bpp_lowres : svga_render_15bpp_highres;
                break;
            case 3:
                svga->render = svga->lowres ? svga_render_16bpp_lowres : svga_render_16bpp_highres;
                break;
            case 4:
                svga->render = svga->lowres ? svga_render_24bpp_lowres : svga_render_24bpp_highres;
                break;
            default:
                break;
        }

        /*
         * SR01 bit 3 halves the dot clock (physical 380D, 16 bpp; other
         * depths inferred). The SVGA core already doubles the character time
         * for it, but also doubles the line width for VGA low resolution modes,
         * which would make the packed pixel renderers draw twice as many pixels.
         */
        if ((svga->seqregs[1] & 8) && (dev->gr[0x90] & 7) >= 1 && (dev->gr[0x90] & 7) <= 4) {
            svga->hdisp >>= 1;
            svga->dots_per_clock >>= 1;
        }
    }
    neomagic_update_scanout_timing(dev, svga, dot_freq);
}

static uint8_t
neomagic_in(uint16_t addr, void *priv)
{
    neomagic_t *dev  = priv;
    svga_t     *svga = &dev->svga;

    if (((addr & 0xfff0) == 0x3b0 || (addr & 0xfff0) == 0x3d0) && !(svga->miscout & 1))
        addr ^= 0x60;

    /* The 380D reports the next index after green, but blue still comes
       from the current entry. Leave the shared DAC data cursor alone. */
    if (addr == 0x3c8 && svga->dac_status == 3 && svga->dac_pos == 2)
        return (svga->dac_addr + 1) & 0xff;

    if (addr == 0x3c5 && svga->seqaddr > 4)
        return 0x00;
    if (addr == 0x3c2) {
        /*
         * Monitor sense for an attached colour monitor. The IBM VBIOS needs
         * bit 4 set for greys up to 20h, and the Panasonic VBIOS calibrates
         * at POST, expecting the trip level above 26h; otherwise they assume
         * a monochrome monitor or none. The 380D reads it set at 21h. The
         * exact trip level is not measured.
         */
        const uint8_t value = svga_in(addr, svga) & ~0x10;
        const rgb_t  *rgb   = &svga->vgapal[0];

        if (dev->monitor && rgb->r < NM2093_SENSE_LEVEL && rgb->g < NM2093_SENSE_LEVEL && rgb->b < NM2093_SENSE_LEVEL)
            return value | 0x10;
        return value;
    }
    if (addr == 0x3cf && svga->gdcaddr >= 9) {
        uint8_t index = svga->gdcaddr;
        uint8_t value;
        if (index == 9)
            value = dev->gr[9];
        else if (dev->gr[9] != 0x26)
            value = 0xff;
        else if (index == 0xa1) {
            value = (dev->gr[0xa1] & ~(0x80 | NM_DDC_SCL_IN | NM_DDC_SDA_IN)) | dev->gr_a1_clock;
            if (i2c_gpio_get_scl(dev->i2c))
                value |= NM_DDC_SCL_IN;
            if (i2c_gpio_get_sda(dev->i2c))
                value |= NM_DDC_SDA_IN;
        } else if (index == 0x40) {
            /*
             * GR40 bit 0 follows the engine's busy state (a 380D, polled between MMIO status reads,
             * read 01h for every busy sample and 00h for every idle one; NEOM.DLL tests GR40 & 05h
             * before each Blt and Flip). Bit 2 was never seen set.
             */
            value = (dev->gr[0x40] & ~0x01) | (neomagic_blt_busy(dev) ? 0x01 : 0x00);
        } else
            value = dev->gr[index];
        if (index != 0xa1 && index != 0x40) {
            neomagic_log("NM2093 %04x:%08x GR%02x -> %02x (lock %02x)\n",
                         CS, cpu_state.pc, index, value, dev->gr[9]);
        }
        return value;
    }
    if (addr == 0x3d4)
        return svga->crtcreg;
    if (addr == 0x3d5) {
        if (svga->crtcreg == 0x1a && dev->gr[9] == 0x26)
            return 0x43;
        /*
         * Panel ID straps on bits 2-0: the IBM VBIOS reads them when the
         * system BIOS does not answer INT 15h 5F40h. It sets GR17 bit 3
         * first, but a physical 380D returns them with the bit clear too.
         */
        if (svga->crtcreg == 0x2e && dev->gr[9] == 0x26)
            return (svga->crtc[0x2e] & ~0x07) | dev->panel_id;
        /*
         * Bit 1: the panel power-down sequence has finished. The IBM VBIOS
         * requests it with GR1C bit 3 and waits for this bit before powering
         * the panel up or down again. Inferred; the sequence takes no time.
         */
        if (svga->crtcreg == 0x25 && dev->gr[9] == 0x26)
            return (svga->crtc[0x25] & ~0x02) | ((dev->gr[0x1c] & 0x08) ? 0x02 : 0x00);
        /*
         * The IBM VBIOS monitor query (C000:113F) clears GR18 bit 3
         * around a read of CR27. It treats bit 1 set as no CRT. Outside
         * that sense window a 380D reads 00h with GR18 = 19h.
         */
        if (svga->crtcreg == 0x27 && dev->gr[9] == 0x26 && !(dev->gr[0x18] & 0x08))
            return (svga->crtc[0x27] & ~0x02) | (dev->monitor ? 0x00 : 0x02);
        return svga->crtc[svga->crtcreg];
    }
    if (addr == 0x3da)
        return neomagic_status(dev, svga_in(addr, svga));
    return svga_in(addr, svga);
}

static void
neomagic_out(uint16_t addr, uint8_t val, void *priv)
{
    neomagic_t *dev  = priv;
    svga_t     *svga = &dev->svga;

    if (((addr & 0xfff0) == 0x3b0 || (addr & 0xfff0) == 0x3d0) && !(svga->miscout & 1))
        addr ^= 0x60;

    /*
     * Only the VGA sequencer registers exist. A physical 380D reads SR05h-1Fh
     * as zero and SR06h ignores writes, locked or not; the other writes are
     * inferred to be ignored too. XFree86 3.3 takes a readable SR06h for a
     * Cirrus chip.
     */
    if (addr == 0x3c5 && svga->seqaddr > 4)
        return;

    if (addr == 0x3cf && svga->gdcaddr >= 9) {
        uint8_t index = svga->gdcaddr;
        neomagic_log("NM2093 %04x:%08x GR%02x <- %02x (lock %02x)\n",
                     CS, cpu_state.pc, index, val, dev->gr[9]);
        if (index == 9 || dev->gr[9] == 0x26) {
            if (index == 0x10 && ((dev->gr[index] ^ val) & 0x30))
                neomagic_end_stream(dev);
            dev->gr[index] = val;
            if (index == 0x82) {
                dev->cursor_regs[0] = val;
                neomagic_cursor_update(dev);
            }
            /*
             * Position and colours through the graphics controller, for when
             * the MMIO window is off (driver-derived: the Win3.1 24bpp driver).
             */
            if (index >= 0x70 && index <= 0x79) {
                static const uint16_t cursor_alias[10] = {
                    NM_CURSOR_X, NM_CURSOR_X + 1, NM_CURSOR_Y, NM_CURSOR_Y + 1,
                    NM_CURSOR_BG, NM_CURSOR_BG + 1, NM_CURSOR_BG + 2,
                    NM_CURSOR_FG, NM_CURSOR_FG + 1, NM_CURSOR_FG + 2
                };
                dev->cursor_regs[cursor_alias[index - 0x70] - NM_CURSOR_CONTROL] = val;
                neomagic_cursor_update(dev);
            }
            if (index == 0x11)
                neomagic_mapping(dev);
            if (index == 0xa1)
                neomagic_ddc_update(dev);
            /*
             * Power states from the IBM VBIOS VBE 4F10h code: standby writes
             * bit 4, suspend bit 5, off both, which matches the usual DPMS
             * horizontal and vertical sync disables (inferred).
             */
            if (index == 0x1a || index == 0x20) {
                neomagic_output_update(dev);
                svga_recalctimings(svga);
            }
            if (index == 0x15) {
                neomagic_end_stream(dev);
                svga->read_bank = svga->write_bank = (uint32_t) val << 14;
            }
            if (index >= 0xb0 && index <= 0xc7) {
                if (index == 0xb0 && (val & NM_OVERLAY_ENABLE) && !neomagic_overlay_supported(dev->gr))
                    neomagic_log("NM2093: unsupported overlay control %02x\n", val);
                if (index == 0xc4 && val)
                    neomagic_log("NM2093: unsupported overlay brightness %02x\n", val);
                neomagic_overlay_update(dev);
            }
            if (index == 0x0e || index == 0x0f || index == 0x90 || (index >= 0x98 && index <= 0x9f)) {
                svga->fullchange = svga->monitor->mon_changeframecount;
                svga_recalctimings(svga);
            }
        }
        return;
    }
    if (addr == 0x3d4) {
        svga->crtcreg = val;
        return;
    }
    if (addr == 0x3d5) {
        uint8_t index = svga->crtcreg;
        if (index < 7 && (svga->crtc[0x11] & 0x80))
            return;
        if (index == 7 && (svga->crtc[0x11] & 0x80))
            val = (svga->crtc[7] & ~0x10) | (val & 0x10);
        if (svga->crtc[index] != val) {
            svga->crtc[index] = val;
            svga->fullchange  = svga->monitor->mon_changeframecount;
            svga_recalctimings(svga);
        }
        return;
    }
    if (addr == 0x3c9 && svga->dac_pos == 2 && svga->dac_addr < 16) {
        neomagic_log("NM2093 %04x:%08x DAC%02x <- %02x %02x %02x\n",
                     CS, cpu_state.pc, svga->dac_addr, svga->dac_r, svga->dac_g, val);
    }
    svga_out(addr, val, svga);
    if (addr == 0x3cf && svga->gdcaddr == 6 && !(dev->pci_command & PCI_COMMAND_MEM))
        mem_mapping_disable(&svga->mapping);
}

/*
 * Time one VGA I/O instruction takes on the 380D beyond the base IN/OUT cost.
 * Measured with tests/machine/tp380d_jztime_probe.asm in real-mode DOS
 * (ainotes/380d-jztime-results.md): index+data byte writes, word writes, DAC
 * writes, CRTC start updates and 3DAh reads each cost 55-60 cycles per
 * instruction on the laptop (152.14 MHz) against 12-17 in the emulator, i.e.
 * 42-43 cycles (0.28 us) more. A 16-bit access costs the same as an 8-bit
 * one (60 against 57.5 cycles), so it is charged once, not per byte.
 */
#define NM2093_IO_SECONDS 283e-9

static void
neomagic_io_cost(void)
{
    sub_cycles((int) (cpuclock * NM2093_IO_SECONDS + 0.5));
}

static uint8_t
neomagic_inb_timed(uint16_t addr, void *priv)
{
    neomagic_io_cost();
    return neomagic_in(addr, priv);
}

static uint16_t
neomagic_inw_timed(uint16_t addr, void *priv)
{
    neomagic_io_cost();
    return neomagic_in(addr, priv) | (neomagic_in(addr + 1, priv) << 8);
}

static void
neomagic_outb_timed(uint16_t addr, uint8_t val, void *priv)
{
    neomagic_io_cost();
    neomagic_out(addr, val, priv);
}

static void
neomagic_outw_timed(uint16_t addr, uint16_t val, void *priv)
{
    neomagic_io_cost();
    neomagic_out(addr, val & 0xff, priv);
    neomagic_out(addr + 1, val >> 8, priv);
}

static void
neomagic_io(neomagic_t *dev)
{
    /* The SVGA core registers the same byte handlers for the monochrome ports
       (video_in/video_out); remove those too so disabling PCI I/O gates them. */
    io_removehandler(0x03a0, 0x0040, neomagic_inb_timed, NULL, NULL, neomagic_outb_timed, NULL, NULL, dev);
    io_removehandler(0x03a0, 0x0040, neomagic_inb_timed, neomagic_inw_timed, NULL, neomagic_outb_timed, neomagic_outw_timed, NULL, dev);
    if (dev->pci_command & PCI_COMMAND_IO)
        io_sethandler(0x03a0, 0x0040, neomagic_inb_timed, neomagic_inw_timed, NULL, neomagic_outb_timed, neomagic_outw_timed, NULL, dev);
}

static uint8_t
neomagic_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    neomagic_t *dev = priv;
    uint8_t     value;
    switch (addr) {
        case 0x00:
            value = 0xc8;
            break;
        case 0x01:
            value = 0x10;
            break;
        case 0x02:
            value = 0x03;
            break;
        case 0x04:
            value = dev->pci_command;
            break;
        case 0x06:
            value = 0x80;
            break;
        case 0x07:
            value = 0x02;
            break;
        case 0x08:
            value = 0x02;
            break;
        case 0x0b:
            value = 0x03;
            break;
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13:
            value = (dev->fb_bar >> ((addr - 0x10) * 8)) | ((addr == 0x10) ? 0x08 : 0);
            break;
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
            value = dev->onboard ? 0 : (dev->rom_bar >> ((addr - 0x30) * 8));
            break;
        case 0x3c:
            value = dev->int_line;
            break;
        case 0x3d:
            value = PCI_INTA;
            break;
        default:
            value = 0;
            break;
    }
    neomagic_log("NM2093 %04x:%08x PCI%02x -> %02x\n", CS, cpu_state.pc, addr, value);
    return value;
}

static void
neomagic_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    neomagic_t *dev = priv;
    neomagic_log("NM2093 %04x:%08x PCI%02x <- %02x\n", CS, cpu_state.pc, addr, val);
    if (addr == 0x04) {
        dev->pci_command = val & 0x03;
        neomagic_io(dev);
        neomagic_mapping(dev);
    } else if (addr >= 0x10 && addr <= 0x13) {
        int shift   = (addr - 0x10) * 8;
        dev->fb_bar = (dev->fb_bar & ~(0xffu << shift)) | ((uint32_t) val << shift);
        dev->fb_bar &= ~(NM2093_APERTURE_SIZE - 1);
        neomagic_mapping(dev);
    } else if (addr >= 0x30 && addr <= 0x33 && !dev->onboard) {
        int shift    = (addr - 0x30) * 8;
        dev->rom_bar = (dev->rom_bar & ~(0xffu << shift)) | ((uint32_t) val << shift);
        dev->rom_bar &= 0xffff0001;
        neomagic_mapping(dev);
    } else if (addr == 0x3c) {
        dev->int_line = val;
    }
}

/* Power-on state, shared by device creation and PCI bus reset. */
static void
neomagic_reset(void *priv)
{
    neomagic_t *dev  = priv;
    svga_t     *svga = &dev->svga;

    timer_disable(&dev->blt_timer);
    memset((uint8_t *) dev + offsetof(neomagic_t, vram_write_deadline), 0,
           sizeof(*dev) - offsetof(neomagic_t, vram_write_deadline));
    if (dev->dstn)
        dstn_reset(dev->dstn);
    dev->panel_tsc         = 0;
    dev->panel_retrace_end = 0;
    memset(dev->gr, 0, sizeof(dev->gr));
    /* The ThinkPad 380D reads 02h from CR1B after a cold boot. */
    if (dev->onboard)
        svga->crtc[0x1b] = 0x02;
    dev->pci_command = 3;
    dev->int_line    = 0;
    dev->fb_bar      = 0;
    dev->rom_bar     = 0;

    /* Windows and X.Org reserve the last 2 KiB on NM2093. */
    dev->cursor_regs[NM_CURSOR_ADDRESS - NM_CURSOR_CONTROL]     = 0x47;
    dev->cursor_regs[NM_CURSOR_ADDRESS - NM_CURSOR_CONTROL + 1] = 0x0e;

    svga->read_bank = svga->write_bank = 0;
    svga->overlay.ena                  = 0;
    svga->dpms                         = 0;
    neomagic_ddc_update(dev);
    neomagic_cursor_update(dev);
    neomagic_io(dev);
    neomagic_mapping(dev);
    svga_recalctimings(svga);
}

static void *
neomagic_init(const device_t *info)
{
    device_context_t context = { 0 };
    const char      *bios;
    const char      *rom_path;
    neomagic_t      *dev = calloc(1, sizeof(*dev));
    if (!dev)
        return NULL;
    dev->onboard = !!info->local;

    device_set_context(&context, info, device_get_instance());
    bios = device_get_config_bios("bios");
    if (!config_get_string(context.name, "bios", NULL) && !rom_present(NM2093_380D_ROM) && rom_present(NM2093_CFM31_ROM)) {
        bios = "cfm31";
        device_set_config_string("bios", bios);
        neomagic_log("NeoMagic: selected Panasonic CF-M31 VBIOS (ThinkPad 380D VBIOS not present)\n");
    }
    rom_path = device_get_bios_file(info, bios, 0);
    if (!rom_path || rom_init(&dev->rom, rom_path, 0xc0000, 0x10000, 0xffff, 0, MEM_MAPPING_EXTERNAL) != 0) {
        fatal("NeoMagic: unable to load the selected VBIOS: %s", rom_path ? rom_path : bios);
        free(dev);
        return NULL;
    }

    video_inform_card(&dev->svga.timing, &neomagic_timing, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
    svga_init(info, &dev->svga, dev, 0x200000, neomagic_recalctimings,
              neomagic_inb_timed, neomagic_outb_timed, neomagic_cursor_draw, neomagic_overlay_draw);
    dev->svga.vram_max           = NM2093_VRAM_SIZE;
    dev->svga.decode_mask        = 0x1fffff;
    dev->svga.vsync_callback     = neomagic_vsync;
    dev->svga.panel_blit         = neomagic_panel_blit;
    dev->svga.adv_flags |= FLAG_CHAIN2_LATCH | FLAG_NM_WIDE_READ;
    dev->svga.packed_chain4      = 1;
    dev->svga.hwcursor.cur_xsize = dev->svga.hwcursor.cur_ysize = NM_CURSOR_SIZE;
    mem_mapping_set_handler(&dev->svga.mapping, neomagic_read, neomagic_readw, neomagic_readl,
                            neomagic_write, neomagic_writew, neomagic_writel);
    mem_mapping_add(&dev->linear_mapping, 0, 0, neomagic_read_linear, neomagic_readw_linear, neomagic_readl_linear,
                    neomagic_write_linear, neomagic_writew_linear, neomagic_writel_linear, NULL, MEM_MAPPING_EXTERNAL, &dev->svga);
    mem_debug_add(neomagic_read, neomagic_write, neomagic_debug_ptr);
    mem_debug_add(neomagic_read_linear, neomagic_write_linear, neomagic_debug_ptr_linear);
    mem_mapping_add(&dev->mmio_mapping, 0, 0, neomagic_mmio_read, neomagic_mmio_readw, neomagic_mmio_readl,
                    neomagic_mmio_write, neomagic_mmio_writew, neomagic_mmio_writel, NULL, MEM_MAPPING_EXTERNAL, dev);
    timer_add(&dev->gr_a1_timer, neomagic_gr_a1_tick, dev, 0);
    timer_add(&dev->blt_timer, NULL, dev, 0);
    timer_set_delay_u64(&dev->gr_a1_timer, (TIMER_USEC * 15625) / 1024);
    dev->i2c      = i2c_gpio_init("ddc_neomagic");
    /* With no external monitor attached nothing answers on the DDC bus. */
    if (device_get_config_int("ddc_monitor"))
        dev->ddc = ddc_init(i2c_gpio_get_bus(dev->i2c));
    dev->monitor       = device_get_config_int("ddc_monitor");
    dev->panel_id      = device_get_config_int("panel") & 0x07;
    dev->panel_scaling = device_get_config_int("panel_scaling");
    if (device_get_config_int("panel_dstn"))
        dev->dstn = neomagic_dstn_create(dev->panel_id);
    if (dev->dstn) {
        dev->instance = context.instance;
        dev->applied_controls = neomagic_controls(50, 50);
        atomic_init(&dev->panel_controls, neomagic_controls(device_get_config_int("dstn_brightness"),
                                                          device_get_config_int("dstn_contrast")));
    }
    pci_add_card(PCI_ADD_NORMAL, neomagic_pci_read, neomagic_pci_write, dev, &dev->pci_slot);
    cpu_bus_timestamp_users++;
    neomagic_reset(dev);
    return dev;
}

static void
neomagic_close(void *priv)
{
    neomagic_t *dev = priv;
    cpu_bus_timestamp_users--;
    timer_disable(&dev->gr_a1_timer);
    timer_disable(&dev->blt_timer);
    ddc_close(dev->ddc);
    i2c_gpio_close(dev->i2c);
    dstn_destroy(dev->dstn);
    svga_close(&dev->svga);
    if (dev->panel_buf)
        destroy_bitmap(dev->panel_buf);
    free(dev->rom.rom);
    free(dev);
}

static void
neomagic_speed_changed(void *priv)
{
    neomagic_t *dev = priv;

    neomagic_end_stream(dev);
    dev->vram_cycle_rem    = 0;
    dev->panel_tsc         = 0;
    dev->panel_retrace_end = 0;
    svga_recalctimings(&dev->svga);
}

static void
neomagic_force_redraw(void *priv)
{
    neomagic_t *dev      = priv;
    dev->svga.fullchange = dev->svga.monitor->mon_changeframecount;
}

#define NEOMAGIC_CONFIG_COMMON \
    { .name           = "bios", \
     .description    = "BIOS", \
     .type           = CONFIG_BIOS, \
     .default_string = "380d", \
     .bios           = { \
          { .name          = "ThinkPad 380D 1.14 VBIOS", \
                      .internal_name = "380d", \
                      .bios_type     = BIOS_NORMAL, \
                      .files_no      = 1, \
                      .size          = 0xa000, \
                      .files         = { NM2093_380D_ROM } }, \
          { .name          = "Panasonic CF-M31 VBIOS", \
                      .internal_name = "cfm31", \
                      .bios_type     = BIOS_NORMAL, \
                      .files_no      = 1, \
                      .size          = 0xa000, \
                      .files         = { NM2093_CFM31_ROM } }, \
          { .files_no = 0 } } }, \
    /* \
     * Panel ID straps; the names are those in the IBM VBIOS panel table. The \
     * default is the ID measured on the ThinkPad 380D. \
     */ \
    { \
        .name           = "panel", \
        .description    = "Panel ID", \
        .type           = CONFIG_SELECTION, \
        .default_string = NULL, \
        .default_int    = 6, \
        .file_filter    = NULL, \
        .spinner        = { 0 }, \
        .selection      = { \
            { .description = "0: 36-bit XGA TFT",         .value = 0 }, \
            { .description = "1: XGA DSTN",               .value = 1 }, \
            { .description = "2: Color 18-bit SVGA TFT",  .value = 2 }, \
            { .description = "3: SVGA DSTN 120/170Hz",    .value = 3 }, \
            { .description = "4: Color 16-bit VGA DSTN",  .value = 4 }, \
            { .description = "5: Color 18-bit VGA TFT",   .value = 5 }, \
            { .description = "6: Color 18-bit SVGA TFT",  .value = 6 }, \
            { .description = "7: Color 16-bit SVGA DSTN", .value = 7 }, \
            { .description = "" } \
        }, \
        .bios           = { { 0 } } \
    }, \
    { \
        .name           = "panel_dstn", \
        .description    = "Simulate DSTN panel response", \
        .type           = CONFIG_BINARY, \
        .default_int    = 0 \
    }, \
    { \
        .name           = "dstn_brightness", \
        .description    = "DSTN brightness", \
        .type           = CONFIG_SPINNER, \
        .default_int    = 50, \
        .spinner        = { .min = 0, .max = 100, .step = 1 } \
    }, \
    { \
        .name           = "dstn_contrast", \
        .description    = "DSTN contrast", \
        .type           = CONFIG_SPINNER, \
        .default_int    = 50, \
        .spinner        = { .min = 0, .max = 100, .step = 1 } \
    }, \
    { \
        .name           = "panel_scaling", \
        .description    = "Native Panel Scaling (Fn+F8)", \
        .type           = CONFIG_BINARY, \
        .default_string = NULL, \
        .default_int    = 0, \
        .file_filter    = NULL, \
        .spinner        = { 0 }, \
        .selection      = { { 0 } }, \
        .bios           = { { 0 } } \
    },

#define NEOMAGIC_DDC_CONFIG(DEF) \
    { \
        .name           = "ddc_monitor", \
        .description    = "External monitor answers DDC", \
        .type           = CONFIG_BINARY, \
        .default_string = NULL, \
        .default_int    = DEF, \
        .file_filter    = NULL, \
        .spinner        = { 0 }, \
        .selection      = { { 0 } }, \
        .bios           = { { 0 } } \
    },

static const device_config_t neomagic_config[] = {
    NEOMAGIC_CONFIG_COMMON
    NEOMAGIC_DDC_CONFIG(1)
    { .name = "", .description = "", .type = CONFIG_END }
};

/* The on-board chip sits in a laptop: no external monitor unless the user attaches one. */
static const device_config_t neomagic_onboard_config[] = {
    NEOMAGIC_CONFIG_COMMON
    NEOMAGIC_DDC_CONFIG(0)
    { .name = "", .description = "", .type = CONFIG_END }
};

const device_t neomagic_nm2093_device = {
    .name          = "NeoMagic MagicGraph 128ZV",
    .internal_name = "neomagic_nm2093",
    .flags         = DEVICE_PCI,
    .init          = neomagic_init,
    .close         = neomagic_close,
    .reset         = neomagic_reset,
    .speed_changed = neomagic_speed_changed,
    .force_redraw  = neomagic_force_redraw,
    .config        = neomagic_config
};

/*
   The NM2093 as fitted in notebooks, where the VBIOS is part of the system ROM. It has no
   expansion ROM BAR: 30h-33h read as zero. On a ThinkPad 380D, Windows 98 lists no NeoMagic
   memory range besides the legacy VGA ones and the 4 MiB BAR 0 [measured], and Windows
   allocates any ROM BAR that reports a size; that the BAR reads as zero is inferred from
   this. The add-in card above keeps a ROM BAR, which PCI BIOSes need to run its VBIOS.
 */
const device_t neomagic_nm2093_onboard_device = {
    .name          = "NeoMagic MagicGraph 128ZV (On-Board)",
    .internal_name = "neomagic_nm2093_onboard",
    .flags         = DEVICE_PCI,
    .local         = 1,
    .init          = neomagic_init,
    .close         = neomagic_close,
    .reset         = neomagic_reset,
    .speed_changed = neomagic_speed_changed,
    .force_redraw  = neomagic_force_redraw,
    .config        = neomagic_onboard_config
};
