/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of select Cirrus Logic cards (CL-GD 5428,
 *          CL-GD 5429, CL-GD 5430, CL-GD 5434 and CL-GD 5436 are supported).
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          tonioni,
 *          TheCollector1995,
 *          BlueRain, <bluerain.debug@gmail.com>
 *
 *          Copyright 2016-2020 Miran Grca.
 *          Copyright 2020      tonioni.
 *          Copyright 2016-2020 TheCollector1995.
 *          Copyright 2026 BlueRain.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#include <stdlib.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "cpu.h"
#include <86box/io.h>
#include <86box/mca.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/rom.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/timer.h>
#include <86box/video.h>
#include <86box/i2c.h>
#include <86box/vid_ddc.h>
#include <86box/vid_xga.h>
#include <86box/vid_svga.h>
#include <86box/vid_pc98_wab.h>
#include <86box/vid_svga_render.h>
#include <86box/plat_fallthrough.h>
#include <86box/plat_unused.h>
#include <86box/bswap.h>
#include <86box/vid_philips_tuner.h>
#include <86box/vid_video_input.h>
#include <86box/vid_vpx3225d.h>
#include "vid_cl54xx_pc98.h"
#include <86box/snd_pc98_wsn.h>

#ifdef ENABLE_CL54XX_LOG
int cl54xx_do_log = ENABLE_CL54XX_LOG;

static void
cl54xx_log(const char *fmt, ...)
{
    va_list ap;

    if (cl54xx_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define cl54xx_log(fmt, ...)
#endif

#define BIOS_GD5401_PATH                "roms/video/cirruslogic/avga1.rom"
#define BIOS_GD5401_ONBOARD_PATH        "roms/machines/drsm35286/qpaw01-6658237d5e3c2611427518.bin"
#define BIOS_GD5402_PATH                "roms/video/cirruslogic/avga2.rom"
#define BIOS_GD5402_ONBOARD_PATH        "roms/machines/cmdsl386sx25/c000.rom"
#define BIOS_GD5420_PATH                "roms/video/cirruslogic/5420.vbi"
#define BIOS_GD5422_PATH                "roms/video/cirruslogic/cl5422.bin"
#define BIOS_GD5422_BOCA_ISA_PATH_1     "roms/video/cirruslogic/boca_gd5428_1.30b_1.bin"
#define BIOS_GD5422_BOCA_ISA_PATH_2     "roms/video/cirruslogic/boca_gd5428_1.30b_2.bin"
#define BIOS_GD5426_DIAMOND_A1_ISA_PATH "roms/video/cirruslogic/diamond5426.vbi"
#define BIOS_GD5426_MCA_PATH            "roms/video/cirruslogic/Reply.BIN"
#define BIOS_GD5428_DIAMOND_B1_VLB_PATH "roms/video/cirruslogic/Diamond SpeedStar PRO VLB v3.04.bin"
#define BIOS_GD5428_ISA_PATH            "roms/video/cirruslogic/5428.bin"
#define BIOS_GD5428_MCA_JP_PATH         "roms/video/cirruslogic/84G7129.BIN"
#define BIOS_GD5428_MCA_US_PATH         "roms/video/cirruslogic/06H6915.BIN"
#define BIOS_GD5428_ONBOARD_ACER_PATH   "roms/machines/acera1g/4alo001.bin"
#define BIOS_GD5428_PATH                "roms/video/cirruslogic/vlbusjapan.BIN"
#define BIOS_GD5429_PATH                "roms/video/cirruslogic/5429.vbi"
#define BIOS_GD5430_DIAMOND_A8_VLB_PATH "roms/video/cirruslogic/diamondvlbus.bin"
#define BIOS_GD5430_ORCHID_VLB_PATH     "roms/video/cirruslogic/orchidvlbus.bin"
#define BIOS_GD5434_ORCHID_VLB_PATH     "roms/video/cirruslogic/CL5434_Kelvin.BIN"
#define BIOS_GD5430_PATH                "roms/video/cirruslogic/pci.bin"
#define BIOS_GD5434_DIAMOND_A3_ISA_PATH "roms/video/cirruslogic/Diamond Multimedia SpeedStar 64 v2.02 EPROM Backup from ST M27C256B-12F1.BIN"
#define BIOS_GD5434_PATH                "roms/video/cirruslogic/gd5434.BIN"
#define BIOS_GD5436_PATH                "roms/video/cirruslogic/5436.vbi"
#define BIOS_GD5440_PATH                "roms/video/cirruslogic/BIOS.BIN"
#define BIOS_GD5446_PATH                "roms/video/cirruslogic/5446bv.vbi"
#define BIOS_GD5446_STB_PATH            "roms/video/cirruslogic/stb nitro64v.BIN"
#define BIOS_GD5480_PATH                "roms/video/cirruslogic/clgd5480.rom"

#define CIRRUS_ID_CLGD5401              0x88
#define CIRRUS_ID_CLGD5402              0x89
#define CIRRUS_ID_CLGD5420              0x8a
#define CIRRUS_ID_CLGD5422              0x8c
#define CIRRUS_ID_CLGD5424              0x94
#define CIRRUS_ID_CLGD5426              0x90
#define CIRRUS_ID_CLGD5428              0x98
#define CIRRUS_ID_CLGD5429              0x9c
#define CIRRUS_ID_CLGD5430              0xa0
#define CIRRUS_ID_CLGD5432              0xa2
#define CIRRUS_ID_CLGD5434_4            0xa4
#define CIRRUS_ID_CLGD5434              0xa8
#define CIRRUS_ID_CLGD5436              0xac
#define CIRRUS_ID_CLGD5440              0xa0 /* Yes, the 5440 has the same ID as the 5430. */
#define CIRRUS_ID_CLGD5446              0xb8
#define CIRRUS_ID_CLGD5480              0xbc

#define CIRRUS_ID_USE_CONFIG_BIOS       0xff
/* Device-local flag: GD54xx built into a PC-98 motherboard (BX4-style). */
#define CIRRUS_PC98_BUILTIN             0x2000
/* Board ID returned by built-in PC-98 GD5430s (FAAh/FABh register 0). The
   BX4 ITF writes this value there; NP2kai reports it for the PC-9821Xe10
   family's built-in GD5430. */
#define CIRRUS_PC98_ID_BUILTIN          0x5b
#define CIRRUS_PC98_ID_96               0x60
/* Device-local fields of the third-party C-bus boards: the maker in bits
   17-16, the MELCO WSN in bit 18 and the board's VRAM in MB in bits 22-20. */
#define CIRRUS_PC98_MELCO               0x10000
#define CIRRUS_PC98_IODATA              0x20000
#define CIRRUS_PC98_WSN                 0x40000
#define CIRRUS_PC98_VRAM(mb)            ((mb) << 20)
#define CIRRUS_PC98_VENDOR(local)       (((local) >> 16) & 3)
#define CIRRUS_PC98_VRAM_MB(local)      (((local) >> 20) & 7)

enum {
    PC98_CL_NEC = 0, /* PC-9801-96 and the built-in GD54xx: FA2h/FAAh */
    PC98_CL_MELCO,   /* WAB-S, WSN-A2F/A4F */
    PC98_CL_IODATA   /* GA-98NB series */
};

/* sequencer 0x07 */
#define CIRRUS_SR7_BPP_VGA           0x00
#define CIRRUS_SR7_BPP_SVGA          0x01
#define CIRRUS_SR7_BPP_MASK          0x0e
#define CIRRUS_SR7_BPP_8             0x00
#define CIRRUS_SR7_BPP_16_DOUBLEVCLK 0x02
#define CIRRUS_SR7_BPP_24            0x04
#define CIRRUS_SR7_BPP_16            0x06
#define CIRRUS_SR7_BPP_32            0x08
#define CIRRUS_SR7_ISAADDR_MASK      0xe0

/* sequencer 0x12 */
#define CIRRUS_CURSOR_SHOW      0x01
#define CIRRUS_CURSOR_HIDDENPEL 0x02
#define CIRRUS_CURSOR_LARGE     0x04 /* 64x64 if set, 32x32 if clear */

/* sequencer 0x17 */
#define CIRRUS_BUSTYPE_VLBFAST   0x10
#define CIRRUS_BUSTYPE_PCI       0x20
#define CIRRUS_BUSTYPE_VLBSLOW   0x30
#define CIRRUS_BUSTYPE_ISA       0x38
#define CIRRUS_MMIO_ENABLE       0x04
#define CIRRUS_MMIO_USE_PCIADDR  0x40 /* 0xb8000 if cleared. */
#define CIRRUS_MEMSIZEEXT_DOUBLE 0x80

/* control 0x0b */
#define CIRRUS_BANKING_DUAL            0x01
#define CIRRUS_BANKING_GRANULARITY_16K 0x20 /* set:16k, clear:4k */

/* control 0x30 */
#define CIRRUS_BLTMODE_BACKWARDS       0x01
#define CIRRUS_BLTMODE_MEMSYSDEST      0x02
#define CIRRUS_BLTMODE_MEMSYSSRC       0x04
#define CIRRUS_BLTMODE_TRANSPARENTCOMP 0x08
#define CIRRUS_BLTMODE_PATTERNCOPY     0x40
#define CIRRUS_BLTMODE_COLOREXPAND     0x80
#define CIRRUS_BLTMODE_PIXELWIDTHMASK  0x30
#define CIRRUS_BLTMODE_PIXELWIDTH8     0x00
#define CIRRUS_BLTMODE_PIXELWIDTH16    0x10
#define CIRRUS_BLTMODE_PIXELWIDTH24    0x20
#define CIRRUS_BLTMODE_PIXELWIDTH32    0x30

/* control 0x31 */
#define CIRRUS_BLT_BUSY      0x01
#define CIRRUS_BLT_START     0x02
#define CIRRUS_BLT_RESET     0x04
#define CIRRUS_BLT_PROGRESS  0x08
#define CIRRUS_BLT_FIFOUSED  0x10
#define CIRRUS_BLT_PAUSED    0x20
#define CIRRUS_BLT_APERTURE2 0x40
#define CIRRUS_BLT_AUTOSTART 0x80

/* control 0x33 */
#define CIRRUS_BLTMODEEXT_COMMAND_LIST     0x80
#define CIRRUS_BLTMODEEXT_XY_POSITION_SPEC 0x40
#define CIRRUS_BLTMODEEXT_CLIP_RECTANGLE   0x20
#define CIRRUS_BLTMODEEXT_BACKGROUNDONLY   0x08
#define CIRRUS_BLTMODEEXT_SOLIDFILL        0x04
#define CIRRUS_BLTMODEEXT_COLOREXPINV      0x02
#define CIRRUS_BLTMODEEXT_DWORDGRANULARITY 0x01

#define CL_GD5428_SYSTEM_BUS_MCA           5
#define CL_GD5428_SYSTEM_BUS_VESA          6
#define CL_GD5428_SYSTEM_BUS_ISA           7

#define CL_GD5429_SYSTEM_BUS_VESA          5
#define CL_GD5429_SYSTEM_BUS_ISA           7

#define CL_GD543X_SYSTEM_BUS_PCI           4
#define CL_GD543X_SYSTEM_BUS_VESA          6
#define CL_GD543X_SYSTEM_BUS_ISA           7

/* Video window occlusion (TRM 9.5.8). */
#define GD54XX_CK_NONE   0 /* no occlusion: video everywhere in the window */
#define GD54XX_CK_GFX8   1 /* graphics byte compared to GRC under the GRD mask */
#define GD54XX_CK_GFX16  2 /* graphics word compared to GRD:GRC */
#define GD54XX_CK_TAG    3 /* graphics bit 15 compared to GRD[7] */
#define GD54XX_CK_CHROMA 4 /* video pixel inside the GRC/GRD/GR1C-GR1F ranges shows graphics */

/* GD5480 UV matrix start address registers (alternate set behind CR4C[4]) */
#define GD5480_UV_CR3A 0
#define GD5480_UV_CR3B 1
#define GD5480_UV_CR3C 2
#define GD5480_UV_CR60 3
#define GD5480_UV_CR61 4
#define GD5480_UV_CR63 5

#define CL_PX0002_I2C_ADDR  0x47u
/* The TV tuner at C2h/C3h, the first address the TVTap PXTUNER.DLL probes. */
#define CL_TUNER_I2C_ADDR   0x61u

typedef struct gd54xx_t {
    mem_mapping_t mmio_mapping;
    mem_mapping_t linear_mapping;
    mem_mapping_t aperture2_mapping;
    mem_mapping_t vgablt_mapping;

    svga_t svga;

    struct {
        int     present;
        int     builtin;
        uint8_t id;
        uint8_t index;
        uint8_t window;
        uint8_t dip_switches;
        uint8_t linear;
        uint8_t relay;
        uint8_t video_enable;

        /* MELCO and I-O DATA boards (vendor != PC98_CL_NEC). */
        uint8_t       vendor;
        uint8_t       wsn;
        uint8_t       maps_added;
        uint16_t      io_ofs;
        uint8_t       ctrl;    /* 40E1h */
        uint8_t       wnd;     /* 42E1h */
        uint8_t       setup;   /* 46E8h */
        uint8_t       check;   /* 51E3h */
        uint8_t       vram_id; /* 5BE1h */
        uint8_t       fm_ctrl;  /* 51E0h, WSN sound */
        uint8_t       mode;     /* 56E1h, WSN */
        uint8_t       snd_id;   /* 57E1h, WSN sound */
        uint8_t       pcm_ctrl; /* 5BE1h bits other than 3, WSN sound */
        void         *snd;      /* WSN sound part */
        mem_mapping_t ext_window;
        mem_mapping_t ext_window_mirror;
        mem_mapping_t ext_window3;
        mem_mapping_t ext_mmio;
    } pc98;

    int   onboard_disabled;
    int   has_bios;
    int   rev;
    int   bit32;
    rom_t bios_rom;

    uint32_t vram_size;
    uint32_t vram_mask;

    uint8_t vclk_n[4];
    uint8_t vclk_d[4];

    struct {
        uint8_t state;
        int     ctrl;
    } ramdac;

    struct {
        uint16_t width;
        uint16_t width_backup;
        uint16_t x_max_xy;
        uint16_t height;
        uint16_t height_backup;
        uint16_t dst_pitch;
        uint16_t dst_pitch_backup;
        uint16_t dst_start_x;
        uint16_t dst_start_y;
        uint16_t src_start_x;
        uint16_t src_start_y;
        uint16_t src_pitch;
        uint16_t src_pitch_backup;
        uint16_t trans_col;
        uint16_t trans_mask;
        uint8_t  trans_first; /* first byte of a 16-bpp pixel being compared */
        uint16_t height_internal;
        uint16_t msd_buf_pos;
        uint16_t msd_buf_cnt;
        uint16_t clip_start_x;
        uint16_t clip_start_y;
        uint16_t clip_end_x;
        uint16_t clip_end_y;

        uint8_t status;
        uint8_t mask;
        uint8_t mode;
        uint8_t mode_backup;
        uint8_t rop;
        uint8_t rop_backup;
        uint8_t modeext;
        uint8_t modeext_backup;
        uint8_t ms_is_dest;
        uint8_t msd_buf[32];

        uint32_t fg_col;
        uint32_t bg_col;
        uint32_t dst_xy;
        uint32_t src_xy;
        uint32_t dst_addr_backup;
        uint32_t src_addr_backup;
        uint32_t dst_addr_xy;
        uint32_t src_addr_xy;
        uint32_t dst_addr;
        uint32_t src_addr;
        uint32_t src_addr_last;
        uint32_t sys_src32;
        uint32_t sys_cnt;
        uint32_t cmd_list;
        uint32_t cmd_list_dword[4];
        uint32_t cmd_list_backup;
        uint32_t width_xy;

        /* Internal state */
        int pixel_width;
        int pattern_x;
        int src_x_pos;
        int dst_x_pos;
        int src_y_pos;
        int dst_y_pos;
        int x_count;
        int y_count;
        int xx_count;
        int dir;
        int unlock_special;
        int blit_list_continue;
    } blt;

    struct {
        int      mode;
        uint16_t stride;
        uint16_t r1sz;
        uint16_t r1adjust;
        uint16_t r2sz;
        uint16_t r2adjust;
        uint16_t r2sdz;
        uint16_t wvs;
        uint16_t wve;
        uint16_t hzoom;
        uint16_t vzoom;
        uint8_t  occlusion;
        uint8_t  colorkeycomparemask;
        uint8_t  colorkeycompare;
        int      region1size;
        int      region2size;
        int      colorkeymode;
        uint32_t ck;
        uint8_t  ckmode;        /* GD54XX_CK_*, resolved from CR3E[7] and CR1D[5:3] */
        uint8_t  ck_min[3];     /* chroma key ranges: Y/R, U/G, V/B */
        uint8_t  ck_max[3];
        uint8_t  start_lsb;     /* CR5D[3:2]: byte offset of the window's first pixel */

        /* GD5480 YUV 4:2:0: the UV (chrominance) matrix start addresses, the
           alternate register set CR3A-CR3C and CR60/CR61/CR63 reach while
           CR4C[4] is set. Indexed as GD5480_UV_CR3A ... GD5480_UV_CR63. */
        uint8_t  uv_regs[6];
        uint32_t uv_addr;       /* UV matrix of the buffer being displayed, in dwords */
        uint32_t uv_latch_addr; /* ... latched at the window's first line */
        int      src_row;       /* source (luminance) row within the window */
#ifdef ENABLE_CL54XX_LOG
        uint32_t dbg_video_px;  /* window pixels showing video in the last frame */
        uint32_t dbg_gfx_px;    /* ... and showing graphics (occluded) */
        uint32_t dbg_lines;
#endif
    } overlay;

    int pci;
    int vlb;
    int mca;
    int countminusone;
    int vblank_irq;
    int vportsync;

    uint8_t pci_regs[256];
    uint8_t int_line;
    uint8_t unlocked;
    uint8_t status;
    uint8_t extensions;
    uint8_t crtcreg_mask;
    uint8_t aperture_mask;

    uint8_t fc; /* Feature Connector */

    int id;

    uint8_t pci_slot;
    uint8_t irq_state;

    uint8_t pos_regs[8];

    uint32_t vlb_lfb_base;
    uint32_t linear_mask; /* an ISA-style aperture is 1 or 2 MB wide and need not sit on a 4 MB boundary */

    uint32_t lfb_base;
    uint32_t vgablt_base;

    int mmio_vram_overlap;

    uint32_t extpallook[256];
    PALETTE  extpal;

    void *i2c;
    void *ddc;

    uint8_t                 cr25_rev;
    vpx3225d_t              vpx;
    bool                    vpx_present;
    int                     capture_mode;
    uint8_t                 px0002_regs[8];
    uint8_t                 px0002_subaddr;
    uint8_t                 px0002_byte_index;
    bool                    px0002_addressed;
    video_input_consumer_t *vin_consumer;
    philips_tuner_t        *tuner;
    bool                    vin_active;
    bool                    vin_odd;
    bool                    vin_pal;
    uint8_t                *vpx_field_pixels;
    uint8_t                *vpx_snow_frame;
    uint32_t                vpx_snow_rng;
    uint16_t                vpx_snow_bar_y;
    pc_timer_t              vport_timer;
    bool                    vport_timer_registered;
    pc_timer_t              blt_timer; /* runs while the blitter is busy */
    bool                    vport_vref;
    bool                    vport_field_id;
    bool                    vport_irq_status;
    uint8_t                 vport_cur_buf;
    uint8_t                 vport_cb_idx;
    uint8_t                 vport_field_phase;
    uint8_t                 vport_line_count;
    uint8_t                 cr62_status;
    uint8_t                 cr62_overrun;
} gd54xx_t;

static video_timings_t timing_gd54xx_isa = { .type = VIDEO_ISA,
                                             .write_b = 3, .write_w = 3, .write_l = 6,
                                             .read_b = 8, .read_w = 8, .read_l = 12 };
static video_timings_t timing_gd54xx_vlb = { .type = VIDEO_BUS,
                                             .write_b = 4, .write_w = 4, .write_l = 8,
                                             .read_b = 10, .read_w = 10, .read_l = 20 };
static video_timings_t timing_gd54xx_pci = { .type = VIDEO_PCI, .write_b = 4,
                                             .write_w = 4, .write_l = 8, .read_b = 10,
                                             .read_w = 10, .read_l = 20 };

static void
gd543x_mmio_write(uint32_t addr, uint8_t val, void *priv);
static void
gd543x_mmio_writeb(uint32_t addr, uint8_t val, void *priv);
static void
gd543x_mmio_writew(uint32_t addr, uint16_t val, void *priv);
static void
gd543x_mmio_writel(uint32_t addr, uint32_t val, void *priv);
static uint8_t
gd543x_mmio_read(uint32_t addr, void *priv);
static uint16_t
gd543x_mmio_readw(uint32_t addr, void *priv);
static uint32_t
gd543x_mmio_readl(uint32_t addr, void *priv);

static void
gd54xx_recalc_banking(gd54xx_t *gd54xx);

static void
gd543x_recalc_mapping(gd54xx_t *gd54xx);

static void
gd54xx_reset_blit(gd54xx_t *gd54xx);
static void
pc98_wab_reset(gd54xx_t *gd54xx);
static void
pc98_cbus_reset(gd54xx_t *gd54xx);
static void
pc98_cbus_recalc_mapping(gd54xx_t *gd54xx);
static void
gd54xx_close(void *priv);
static void
gd54xx_command_list_blit(gd54xx_t *gd54xx, svga_t *svga);
static void
gd54xx_start_blit(uint32_t cpu_dat, uint32_t count, gd54xx_t *gd54xx, svga_t *svga);
static void
gd54xx_normal_blit(uint32_t count, gd54xx_t *gd54xx, svga_t *svga);

/* Keeps a YUV source pixel's components for the chroma key comparison. */
#define CKEY_YUV(i, yv, uv, vv) \
    do {                        \
        ky[i] = (yv);           \
        ku[i] = (uv);           \
        kv[i] = (vv);           \
    } while (0)

#define CLAMP(x)                      \
    do {                              \
        if ((x) & ~0xff)              \
            x = ((x) < 0) ? 0 : 0xff; \
    } while (0)

#define DECODE_YCbCr()                      \
    do {                                    \
        int c;                              \
                                            \
        for (c = 0; c < 2; c++) {           \
            uint8_t y1, y2;                 \
            int8_t  Cr, Cb;                 \
            int     dR, dG, dB;             \
                                            \
            y1 = src[0];                    \
            Cr = src[1] - 0x80;             \
            y2 = src[2];                    \
            Cb = src[3] - 0x80;             \
            src += 4;                       \
                                            \
            dR = (359 * Cr) >> 8;           \
            dG = (88 * Cb + 183 * Cr) >> 8; \
            dB = (453 * Cb) >> 8;           \
                                            \
            r[x_write] = y1 + dR;           \
            CLAMP(r[x_write]);              \
            g[x_write] = y1 - dG;           \
            CLAMP(g[x_write]);              \
            b[x_write] = y1 + dB;           \
            CLAMP(b[x_write]);              \
                                            \
            r[x_write + 1] = y2 + dR;       \
            CLAMP(r[x_write + 1]);          \
            g[x_write + 1] = y2 - dG;       \
            CLAMP(g[x_write + 1]);          \
            b[x_write + 1] = y2 + dB;       \
            CLAMP(b[x_write + 1]);          \
                                            \
            x_write = (x_write + 2) & 7;    \
        }                                   \
    } while (0)

/*Both YUV formats are untested*/
#define DECODE_YUV211()                  \
    do {                                 \
        int     y1, y2, y3, y4;          \
        int8_t  U, V;                    \
        int     dR, dG, dB;              \
                                         \
        U  = src[0] - 0x80;              \
        y1 = (298 * (src[1] - 16)) >> 8; \
        y2 = (298 * (src[2] - 16)) >> 8; \
        V  = src[3] - 0x80;              \
        y3 = (298 * (src[4] - 16)) >> 8; \
        y4 = (298 * (src[5] - 16)) >> 8; \
        CKEY_YUV(x_write, src[1], src[0], src[3]);     \
        CKEY_YUV(x_write + 1, src[2], src[0], src[3]); \
        CKEY_YUV(x_write + 2, src[4], src[0], src[3]); \
        CKEY_YUV(x_write + 3, src[5], src[0], src[3]); \
        src += 6;                        \
                                         \
        dR = (409 * V) >> 8;             \
        dG = (100 * U + 208 * V) >> 8;   \
        dB = (516 * U) >> 8;             \
                                         \
        r[x_write] = y1 + dR;            \
        CLAMP(r[x_write]);               \
        g[x_write] = y1 - dG;            \
        CLAMP(g[x_write]);               \
        b[x_write] = y1 + dB;            \
        CLAMP(b[x_write]);               \
                                         \
        r[x_write + 1] = y2 + dR;        \
        CLAMP(r[x_write + 1]);           \
        g[x_write + 1] = y2 - dG;        \
        CLAMP(g[x_write + 1]);           \
        b[x_write + 1] = y2 + dB;        \
        CLAMP(b[x_write + 1]);           \
                                         \
        r[x_write + 2] = y3 + dR;        \
        CLAMP(r[x_write + 2]);           \
        g[x_write + 2] = y3 - dG;        \
        CLAMP(g[x_write + 2]);           \
        b[x_write + 2] = y3 + dB;        \
        CLAMP(b[x_write + 2]);           \
                                         \
        r[x_write + 3] = y4 + dR;        \
        CLAMP(r[x_write + 3]);           \
        g[x_write + 3] = y4 - dG;        \
        CLAMP(g[x_write + 3]);           \
        b[x_write + 3] = y4 + dB;        \
        CLAMP(b[x_write + 3]);           \
                                         \
        x_write = (x_write + 4) & 7;     \
    } while (0)

/* planar: Y0 Y1 V U pairs written through the GD5446 YUV12 planar assist,
   otherwise U Y0 V Y1. */
#define DECODE_YUV422(planar)                \
    do {                                     \
        int c;                               \
                                             \
        for (c = 0; c < 2; c++) {            \
            int     y1, y2;                  \
            int8_t  U, V;                    \
            int     dR, dG, dB;              \
                                             \
            if (planar) {                    \
                y1 = (298 * (src[0] - 16)) >> 8; \
                y2 = (298 * (src[1] - 16)) >> 8; \
                V  = src[2] - 0x80;          \
                U  = src[3] - 0x80;          \
                CKEY_YUV(x_write, src[0], src[3], src[2]);     \
                CKEY_YUV(x_write + 1, src[1], src[3], src[2]); \
            } else {                         \
                U  = src[0] - 0x80;          \
                y1 = (298 * (src[1] - 16)) >> 8; \
                V  = src[2] - 0x80;          \
                y2 = (298 * (src[3] - 16)) >> 8; \
                CKEY_YUV(x_write, src[1], src[0], src[2]);     \
                CKEY_YUV(x_write + 1, src[3], src[0], src[2]); \
            }                                \
            src += 4;                        \
                                             \
            dR = (409 * V) >> 8;             \
            dG = (100 * U + 208 * V) >> 8;   \
            dB = (516 * U) >> 8;             \
                                             \
            r[x_write] = y1 + dR;            \
            CLAMP(r[x_write]);               \
            g[x_write] = y1 - dG;            \
            CLAMP(g[x_write]);               \
            b[x_write] = y1 + dB;            \
            CLAMP(b[x_write]);               \
                                             \
            r[x_write + 1] = y2 + dR;        \
            CLAMP(r[x_write + 1]);           \
            g[x_write + 1] = y2 - dG;        \
            CLAMP(g[x_write + 1]);           \
            b[x_write + 1] = y2 + dB;        \
            CLAMP(b[x_write + 1]);           \
                                             \
            x_write = (x_write + 2) & 7;     \
        }                                    \
    } while (0)

#define DECODE_RGB555()                                                      \
    do {                                                                     \
        int c;                                                               \
                                                                             \
        for (c = 0; c < 4; c++) {                                            \
            uint16_t dat;                                                    \
                                                                             \
            dat = *(uint16_t *) src;                                         \
            src += 2;                                                        \
                                                                             \
            r[x_write + c] = ((dat & 0x7c00) >> 7) | ((dat & 0x7c00) >> 12); \
            g[x_write + c] = ((dat & 0x03e0) >> 2) | ((dat & 0x03e0) >> 7);  \
            b[x_write + c] = ((dat & 0x001f) << 3) | ((dat & 0x001f) >> 2);  \
        }                                                                    \
        x_write = (x_write + 4) & 7;                                         \
    } while (0)

#define DECODE_RGB565()                                                      \
    do {                                                                     \
        int c;                                                               \
                                                                             \
        for (c = 0; c < 4; c++) {                                            \
            uint16_t dat;                                                    \
                                                                             \
            dat = *(uint16_t *) src;                                         \
            src += 2;                                                        \
                                                                             \
            r[x_write + c] = ((dat & 0xf800) >> 8) | ((dat & 0xf800) >> 13); \
            g[x_write + c] = ((dat & 0x07e0) >> 3) | ((dat & 0x07e0) >> 9);  \
            b[x_write + c] = ((dat & 0x001f) << 3) | ((dat & 0x001f) >> 2);  \
        }                                                                    \
        x_write = (x_write + 4) & 7;                                         \
    } while (0)

#define DECODE_CLUT()                                             \
    do {                                                          \
        int c;                                                    \
                                                                  \
        for (c = 0; c < 4; c++) {                                 \
            uint8_t dat;                                          \
                                                                  \
            dat = *(uint8_t *) src;                               \
            src++;                                                \
                                                                  \
            r[x_write + c] = (svga->pallook[dat] >> 16) & 0xff;   \
            g[x_write + c] = (svga->pallook[dat] >> 8) & 0xff;    \
            b[x_write + c] = (svga->pallook[dat] >> 0) & 0xff;    \
        }                                                         \
        x_write = (x_write + 4) & 7;                              \
    } while (0)

/* GD5480 YUV 4:2:0: Y from the luminance matrix (Y0 Y1 Y2 Y3), one U/V pair
   per two pixels from the chrominance matrix (U0 V0 U2 V2). */
#define DECODE_YUV420()                          \
    do {                                         \
        int c;                                   \
                                                 \
        for (c = 0; c < 2; c++) {                \
            int     y1, y2;                      \
            int8_t  U, V;                        \
            int     dR, dG, dB;                  \
                                                 \
            y1 = (298 * (src[0] - 16)) >> 8;     \
            y2 = (298 * (src[1] - 16)) >> 8;     \
            U  = uvsrc[0] - 0x80;                \
            V  = uvsrc[1] - 0x80;                \
            CKEY_YUV(x_write, src[0], uvsrc[0], uvsrc[1]);     \
            CKEY_YUV(x_write + 1, src[1], uvsrc[0], uvsrc[1]); \
            src += 2;                            \
            uvsrc += 2;                          \
                                                 \
            dR = (409 * V) >> 8;                 \
            dG = (100 * U + 208 * V) >> 8;       \
            dB = (516 * U) >> 8;                 \
                                                 \
            r[x_write] = y1 + dR;                \
            CLAMP(r[x_write]);                   \
            g[x_write] = y1 - dG;                \
            CLAMP(g[x_write]);                   \
            b[x_write] = y1 + dB;                \
            CLAMP(b[x_write]);                   \
                                                 \
            r[x_write + 1] = y2 + dR;            \
            CLAMP(r[x_write + 1]);               \
            g[x_write + 1] = y2 - dG;            \
            CLAMP(g[x_write + 1]);               \
            b[x_write + 1] = y2 + dB;            \
            CLAMP(b[x_write + 1]);               \
                                                 \
            x_write = (x_write + 2) & 7;         \
        }                                        \
    } while (0)

/* 8-bpp AccuPak (CL-GD5446 TRM 9.3.2.4): four pixels in a dword, Y0-Y3
   5 bits each in 16:12, 21:17, 26:22, 31:27, a shared U in 11:6 and V in 5:0
   (excess 128), expanded to YUV 4:2:2 before the colour space conversion. */
#define DECODE_ACCUPAK()                                                                       \
    do {                                                                                       \
        const uint32_t pk = src[0] | (src[1] << 8) | (src[2] << 16) | ((uint32_t) src[3] << 24); \
        const int8_t   U  = (int8_t) (((pk >> 4) & 0xfc) - 0x80);                                \
        const int8_t   V  = (int8_t) (((pk << 2) & 0xfc) - 0x80);                                \
        const int      dR = (409 * V) >> 8;                                                    \
        const int      dG = (100 * U + 208 * V) >> 8;                                          \
        const int      dB = (516 * U) >> 8;                                                    \
                                                                                               \
        src += 4;                                                                              \
        for (int c = 0; c < 4; c++) {                                                          \
            const uint8_t yy = ((pk >> (12 + 5 * c)) & 0x1f) << 3;                             \
            const int     y  = (298 * (yy - 16)) >> 8;                                         \
                                                                                               \
            CKEY_YUV(x_write + c, yy, U + 0x80, V + 0x80);                                       \
            r[x_write + c] = y + dR;                                                           \
            CLAMP(r[x_write + c]);                                                             \
            g[x_write + c] = y - dG;                                                           \
            CLAMP(g[x_write + c]);                                                             \
            b[x_write + c] = y + dB;                                                           \
            CLAMP(b[x_write + c]);                                                             \
        }                                                                                      \
        x_write = (x_write + 4) & 7;                                                           \
    } while (0)

#define OVERLAY_SAMPLE()                \
    do {                                \
        switch (gd54xx->overlay.mode) { \
            case 0:                     \
                DECODE_YUV422((svga->crtc[0x27] == CIRRUS_ID_CLGD5446) && \
                              (svga->crtc[0x3f] & 0x10)); \
                break;                  \
            case 1:                     \
                DECODE_ACCUPAK();       \
                break;                  \
            case 2:                     \
                DECODE_CLUT();          \
                break;                  \
            case 3:                     \
                if (yuv420)             \
                    DECODE_YUV420();    \
                else                    \
                    DECODE_YUV211();    \
                break;                  \
            case 4:                     \
                DECODE_RGB555();        \
                break;                  \
            case 5:                     \
                DECODE_RGB565();        \
                break;                  \
        }                               \
    } while (0)

static int
gd54xx_interrupt_enabled(gd54xx_t *gd54xx)
{
    return !gd54xx->pci || (gd54xx->svga.gdcreg[0x17] & 0x04);
}

static int
gd54xx_vga_vsync_enabled(gd54xx_t *gd54xx)
{
    if (!(gd54xx->svga.crtc[0x11] & 0x20) && (gd54xx->svga.crtc[0x11] & 0x10) &&
        gd54xx_interrupt_enabled(gd54xx))
        return 1;
    return 0;
}

static void
gd54xx_update_irqs(gd54xx_t *gd54xx)
{
    if (!gd54xx->pci)
        return;

    /* With a VPX fitted, CR3F bit 5 routes the interrupt to V-Port VREF instead
       of VGA vsync. Other boards keep the plain vsync interrupt whatever CR3F holds. */
    const bool vref_irq  = gd54xx->capture_mode != CL_CAPTURE_NONE && (gd54xx->svga.crtc[0x3f] & 0x20);
    const bool vga_vsync = !vref_irq &&
                           (gd54xx->vblank_irq > 0) && gd54xx_vga_vsync_enabled(gd54xx);
    const bool vport_vref = gd54xx->capture_mode != CL_CAPTURE_NONE &&
                            (gd54xx->svga.crtc[0x3f] & 0x20) &&
                            (gd54xx->svga.crtc[0x3f] & 0x02) &&
                            gd54xx->vport_irq_status &&
                            gd54xx_interrupt_enabled(gd54xx);
    const bool cr62_vref = gd54xx->vpx_present &&
                           (gd54xx->svga.crtc[0x27] == CIRRUS_ID_CLGD5480) &&
                           (gd54xx->cr62_status & 0x01) &&
                           gd54xx_interrupt_enabled(gd54xx);

    if (vga_vsync || vport_vref || cr62_vref)
        pci_set_irq(gd54xx->pci_slot, PCI_INTA, &gd54xx->irq_state);
    else
        pci_clear_irq(gd54xx->pci_slot, PCI_INTA, &gd54xx->irq_state);
}

static void
gd54xx_vblank_start(svga_t *svga)
{
    gd54xx_t *gd54xx = (gd54xx_t *) svga->priv;
    if (gd54xx->vblank_irq >= 0) {
        gd54xx->vblank_irq = 1;
        gd54xx_update_irqs(gd54xx);
    }
}

/*
   On the GD5480, CR4C[4] swaps the Window 1 source address registers
   (CR3A/CR3B/CR3C[3:0] and CR60/CR61/CR63[7:4]) for a second set holding the
   UV matrix start addresses used to display YUV 4:2:0. Returns the index into
   overlay.uv_regs, or -1 if the register isn't banked right now.
*/
static int
gd5480_uv_reg(const gd54xx_t *gd54xx, uint8_t reg)
{
    const svga_t *svga = &gd54xx->svga;

    if ((svga->crtc[0x27] != CIRRUS_ID_CLGD5480) || !(svga->crtc[0x4c] & 0x10))
        return -1;

    switch (reg) {
        case 0x3a:
            return GD5480_UV_CR3A;
        case 0x3b:
            return GD5480_UV_CR3B;
        case 0x3c:
            return GD5480_UV_CR3C;
        case 0x60:
            return GD5480_UV_CR60;
        case 0x61:
            return GD5480_UV_CR61;
        case 0x63:
            return GD5480_UV_CR63;
        default:
            return -1;
    }
}

/* Mask of the bits of a banked register that are part of the UV address. */
static uint8_t
gd5480_uv_reg_mask(int idx)
{
    if (idx == GD5480_UV_CR3C)
        return 0x0f;
    if (idx == GD5480_UV_CR63)
        return 0xf0;
    return 0xff;
}

/* Returns 1 if the card is a 5422+ */
static int
gd54xx_is_5422(svga_t *svga)
{
    if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5422)
        return 1;
    else
        return 0;
}

static void
gd54xx_overlay_draw(svga_t *svga, int displine)
{
    gd54xx_t       *gd54xx = (gd54xx_t *) svga->priv;
    int             shift  = (svga->crtc[0x27] >= CIRRUS_ID_CLGD5446) ? 2 : 0;
    int             h_acc  = svga->overlay_latch.h_acc;
    const bool      yuv420 = (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) && (gd54xx->overlay.mode == 3);
    const uint8_t  *uvsrc  = svga->vram;
    int             r[8];
    int             g[8];
    int             b[8];
    uint8_t         ky[8] = { 0 };
    uint8_t         ku[8] = { 0 };
    uint8_t         kv[8] = { 0 };
    int             x_read = 4;
    int             x_write = 4;
    uint32_t       *p;
    uint8_t        *src         = &svga->vram[((svga->overlay_latch.addr << shift) +
                                              gd54xx->overlay.start_lsb) & svga->vram_mask];
    int             bpp         = svga->bpp;
    int             bytesperpix = (bpp + 7) / 8;
    uint8_t        *src2        = &svga->vram[svga->memaddr_backup & svga->vram_display_mask];
    const uint8_t   ckmode      = (bytesperpix <= 2) ? gd54xx->overlay.ckmode : GD54XX_CK_NONE;
    /* The chroma key compares YUV video as YUV and everything else as RGB. */
    const bool      ck_yuv      = (gd54xx->overlay.mode == 0) || (gd54xx->overlay.mode == 1) || (gd54xx->overlay.mode == 3);

    p = &(svga->monitor->target_buffer->line[displine])[gd54xx->overlay.region1size + svga->x_add];
    src2 += gd54xx->overlay.region1size * bytesperpix;

    /* svga counts overlay_on down from this value, so it marks the window's first line. */
    if (svga->overlay_on == (svga->overlay_latch.cur_ysize - svga->overlay_latch.yoff)) {
#ifdef ENABLE_CL54XX_LOG
        {
            static char last[192];
            char        cur[192];

            snprintf(cur, sizeof(cur),
                     "line=%d y=%d ysize=%d yoff=%d addr=%06X pitch=%03X lines=%u video=%u gfx=%u",
                     displine, svga->overlay_latch.y, svga->overlay_latch.cur_ysize,
                     svga->overlay_latch.yoff, svga->overlay_latch.addr, svga->overlay_latch.pitch,
                     gd54xx->overlay.dbg_lines, gd54xx->overlay.dbg_video_px, gd54xx->overlay.dbg_gfx_px);
            if (strcmp(cur, last)) {
                cl54xx_log("CL54xx: window frame %s\n", cur);
                strcpy(last, cur);
            }
            gd54xx->overlay.dbg_lines    = 0;
            gd54xx->overlay.dbg_video_px = 0;
            gd54xx->overlay.dbg_gfx_px   = 0;
        }
#endif
        gd54xx->overlay.src_row       = 0;
        gd54xx->overlay.uv_latch_addr = gd54xx->overlay.uv_addr;
    }
#ifdef ENABLE_CL54XX_LOG
    gd54xx->overlay.dbg_lines++;
#endif

    if (yuv420) {
        /* The chrominance matrix has the luminance matrix's pitch and one row
           for every two luminance rows. */
        const uint32_t uv_addr = (gd54xx->overlay.uv_latch_addr << 2) +
                                 (uint32_t) (gd54xx->overlay.src_row >> 1) *
                                 (svga->overlay_latch.pitch << 3);

        uvsrc = &svga->vram[uv_addr & svga->vram_mask];
    }

    OVERLAY_SAMPLE();

    for (int x = 0; (x < gd54xx->overlay.region2size) &&
                    ((x + gd54xx->overlay.region1size) < svga->hdisp); x++) {
        bool show_video = true;

        switch (ckmode) {
            default:
                break;
            case GD54XX_CK_GFX8:
                /* A 1 in the mask makes the bit position a don't care. */
                show_video = !((src2[0] ^ gd54xx->overlay.colorkeycompare) &
                               ~gd54xx->overlay.colorkeycomparemask);
                break;
            case GD54XX_CK_GFX16:
                if (bytesperpix == 2)
                    show_video = (*((uint16_t *) src2) == (uint16_t) gd54xx->overlay.ck);
                else
                    show_video = (src2[0] == gd54xx->overlay.colorkeycompare);
                break;
            case GD54XX_CK_TAG:
                show_video = (bytesperpix == 2) &&
                             (((src2[1] ^ gd54xx->overlay.colorkeycomparemask) & 0x80) == 0);
                break;
            case GD54XX_CK_CHROMA: {
                const int c0 = ck_yuv ? ky[x_read] : r[x_read];
                const int c1 = ck_yuv ? ku[x_read] : g[x_read];
                const int c2 = ck_yuv ? kv[x_read] : b[x_read];

                /* A video pixel inside all three ranges lets the graphics through. */
                show_video = !((c0 >= gd54xx->overlay.ck_min[0]) && (c0 <= gd54xx->overlay.ck_max[0]) &&
                               (c1 >= gd54xx->overlay.ck_min[1]) && (c1 <= gd54xx->overlay.ck_max[1]) &&
                               (c2 >= gd54xx->overlay.ck_min[2]) && (c2 <= gd54xx->overlay.ck_max[2]));
                break;
            }
        }

        if (show_video)
            *p = makecol32(r[x_read], g[x_read], b[x_read]);
#ifdef ENABLE_CL54XX_LOG
        if (show_video)
            gd54xx->overlay.dbg_video_px++;
        else
            gd54xx->overlay.dbg_gfx_px++;
#endif
        p++;
        src2 += bytesperpix;

        h_acc += gd54xx->overlay.hzoom;
        if (h_acc >= 256) {
            if ((x_read ^ (x_read + 1)) & ~3)
                OVERLAY_SAMPLE();
            x_read = (x_read + 1) & 7;

            h_acc -= 256;
        }
    }

    svga->overlay_latch.v_acc += gd54xx->overlay.vzoom;
    if (svga->overlay_latch.v_acc >= 256) {
        svga->overlay_latch.v_acc -= 256;
        svga->overlay_latch.addr += svga->overlay.pitch << 1;
        gd54xx->overlay.src_row++;
    }
}

static void
gd54xx_update_overlay(gd54xx_t *gd54xx)
{
    svga_t *svga = &gd54xx->svga;
    int     bpp  = svga->bpp;

    /* CR37-CR39 count the scanline counter, which CR17 bit 2 clocks every second line. */
    const int vscale            = (svga->crtc[0x17] & 0x04) ? 2 : 1;

    svga->overlay.cur_ysize     = (gd54xx->overlay.wve - gd54xx->overlay.wvs + 1) * vscale;
    gd54xx->overlay.hzoom       = svga->crtc[0x31] == 0 ? 256 : svga->crtc[0x31];
    gd54xx->overlay.vzoom       = svga->crtc[0x32] == 0 ? 256 : svga->crtc[0x32];
    if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5446) {
        /* CR5D: byte adjustments of the region sizes and the window start. */
        gd54xx->overlay.r1adjust  = svga->crtc[0x5d] & 0x03;
        gd54xx->overlay.r2adjust  = (svga->crtc[0x5d] >> 4) & 0x03;
        gd54xx->overlay.start_lsb = (svga->crtc[0x5d] >> 2) & 0x03;
    } else {
        gd54xx->overlay.r1adjust  = 0;
        gd54xx->overlay.r2adjust  = 0;
        gd54xx->overlay.start_lsb = 0;
    }
    svga->overlay.y = gd54xx->overlay.wvs * vscale;

    gd54xx->overlay.region1size = 32 * gd54xx->overlay.r1sz / bpp +
                                  (gd54xx->overlay.r1adjust * 8 / bpp);
    gd54xx->overlay.region2size = 32 * gd54xx->overlay.r2sz / bpp +
                                  (gd54xx->overlay.r2adjust * 8 / bpp);

    /* Occlusion works in 8- and 16-bpp graphics modes only. */
    gd54xx->overlay.occlusion = (svga->crtc[0x3e] & 0x80) != 0 && svga->bpp <= 16;

    if (gd54xx->overlay.colorkeymode & 4) /* CR1D[5]: chroma key on the video */
        gd54xx->overlay.ckmode = GD54XX_CK_CHROMA;
    else switch (gd54xx->overlay.colorkeymode & 3) {
        case 0:
            gd54xx->overlay.ckmode = GD54XX_CK_GFX8;
            break;
        case 1:
            gd54xx->overlay.ckmode = GD54XX_CK_GFX16;
            break;
        case 3:
            gd54xx->overlay.ckmode = GD54XX_CK_TAG;
            break;
        default: /* reserved */
            gd54xx->overlay.ckmode = GD54XX_CK_NONE;
            break;
    }
    if (!gd54xx->overlay.occlusion)
        gd54xx->overlay.ckmode = GD54XX_CK_NONE;

    gd54xx->overlay.ck = gd54xx->overlay.colorkeycompare |
                         (gd54xx->overlay.colorkeycomparemask << 8);

    gd54xx->overlay.ck_min[0] = gd54xx->overlay.colorkeycompare;
    gd54xx->overlay.ck_max[0] = gd54xx->overlay.colorkeycomparemask;
    gd54xx->overlay.ck_min[1] = svga->gdcreg[0x1c];
    gd54xx->overlay.ck_max[1] = svga->gdcreg[0x1d];
    gd54xx->overlay.ck_min[2] = svga->gdcreg[0x1e];
    gd54xx->overlay.ck_max[2] = svga->gdcreg[0x1f];

    const uint8_t *uv       = gd54xx->overlay.uv_regs;
    const uint32_t uv_w1s1  = ((uint32_t) (uv[GD5480_UV_CR3C] & 0x0fu) << 16) |
                              ((uint32_t) uv[GD5480_UV_CR3B] << 8) | uv[GD5480_UV_CR3A];
    const uint32_t uv_w1s2  = ((uint32_t) (uv[GD5480_UV_CR63] & 0xf0u) << 12) |
                              ((uint32_t) uv[GD5480_UV_CR61] << 8) | uv[GD5480_UV_CR60];
    gd54xx->overlay.uv_addr = uv_w1s1;

    if (gd54xx->capture_mode != CL_CAPTURE_NONE) {
        const uint32_t w1s1 = ((uint32_t) (svga->crtc[0x3c] & 0x0fu) << 16) |
                              ((uint32_t) svga->crtc[0x3b] << 8) | svga->crtc[0x3a];
        const uint32_t cb1  = ((uint32_t) (svga->crtc[0x58] & 0x0fu) << 16) |
                              ((uint32_t) svga->crtc[0x5a] << 8) | svga->crtc[0x59];
        const uint32_t w1s2 = ((uint32_t) (svga->crtc[0x63] & 0xf0u) << 12) |
                              ((uint32_t) svga->crtc[0x61] << 8) | svga->crtc[0x60];
        const uint8_t  db   = (svga->crtc[0x5e] >> 4) & 3u;
        const bool     ind  = (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) && ((svga->crtc[0x66] & 0x40u) != 0u);

        if (ind) {
            /* Only the two window sources have a UV matrix (Table 9-21). */
            bool src2 = false;
            if (db == 0u)
                svga->overlay.addr = w1s1;
            else if (db == 1u) {
                svga->overlay.addr = w1s2;
                src2               = true;
            } else if (db == 2u) {
                src2               = (gd54xx->vport_cb_idx == 1u);
                svga->overlay.addr = src2 ? w1s2 : w1s1;
            }
            if (src2)
                gd54xx->overlay.uv_addr = uv_w1s2;
        } else {
            if (db == 0u)
                svga->overlay.addr = w1s1;
            else if (db == 1u)
                svga->overlay.addr = cb1;
            else if (db == 2u)
                svga->overlay.addr = gd54xx->vport_cur_buf ? cb1 : w1s1;
        }
    }
#ifdef ENABLE_CL54XX_LOG
    {
        static char last[256];
        char        cur[256];

        snprintf(cur, sizeof(cur),
                 "ena=%d mode=%d bpp=%d x=%d w=%d y=%d-%d addr=%06X pitch=%03X hz=%d vz=%d "
                 "occl=%d keymode=%d ckmode=%d ck=%04X gr0c=%02X gr0d=%02X cr3e=%02X cr5d=%02X cr5e=%02X",
                 svga->overlay.ena, gd54xx->overlay.mode, svga->bpp,
                 gd54xx->overlay.region1size, gd54xx->overlay.region2size,
                 gd54xx->overlay.wvs, gd54xx->overlay.wve, svga->overlay.addr, svga->overlay.pitch,
                 gd54xx->overlay.hzoom, gd54xx->overlay.vzoom, gd54xx->overlay.occlusion,
                 gd54xx->overlay.colorkeymode, gd54xx->overlay.ckmode, gd54xx->overlay.ck,
                 svga->gdcreg[0x0c], svga->gdcreg[0x0d], svga->crtc[0x3e], svga->crtc[0x5d], svga->crtc[0x5e]);
        if (strcmp(cur, last)) {
            cl54xx_log("CL54xx: overlay %s\n", cur);
            strcpy(last, cur);
        }
    }
#endif
}

static void
cl_px0002_reset(gd54xx_t *gd54xx)
{
    memset(gd54xx->px0002_regs, 0, sizeof(gd54xx->px0002_regs));
    /* Bits 7:6 = 00b selects PCI TVTap (board type 0x0E); reg 4 bit 1 = 1 releases 4072 reset. */
    gd54xx->px0002_regs[3]    = 0x00u;
    gd54xx->px0002_regs[4]    = 0x02u;
    gd54xx->px0002_subaddr    = 0;
    gd54xx->px0002_byte_index = 0;
    gd54xx->px0002_addressed  = false;
}

static uint8_t
cl_px0002_i2c_start(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t read, void *priv)
{
    gd54xx_t *gd54xx          = (gd54xx_t *) priv;
    gd54xx->px0002_byte_index = 0;
    if (!read)
        gd54xx->px0002_addressed = false;
    return 1;
}

static uint8_t
cl_px0002_i2c_read(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    if (!gd54xx->px0002_addressed || gd54xx->px0002_byte_index != 0)
        return 0xffu;
    gd54xx->px0002_byte_index++;
    return (gd54xx->px0002_subaddr < 8u) ? gd54xx->px0002_regs[gd54xx->px0002_subaddr] : 0xffu;
}

static uint8_t
cl_px0002_i2c_write(UNUSED(void *bus), UNUSED(uint8_t addr), uint8_t byte, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    if (!gd54xx->px0002_addressed) {
        gd54xx->px0002_subaddr   = byte;
        gd54xx->px0002_addressed = true;
        return 1;
    }
    if (gd54xx->px0002_byte_index != 0)
        return 0;
    gd54xx->px0002_byte_index++;
    if (gd54xx->px0002_subaddr < 8u) {
        if (gd54xx->px0002_subaddr == 3u)
            gd54xx->px0002_regs[3] = byte & 0x3fu;
        else {
            if (gd54xx->px0002_subaddr == 4u && (gd54xx->px0002_regs[4] & 0x02u) && !(byte & 0x02u))
                vpx3225d_reset_model(&gd54xx->vpx, VPX_MODEL_3220A);
            gd54xx->px0002_regs[gd54xx->px0002_subaddr] = byte;
        }
    }
    return 1;
}

static void
cl_px0002_i2c_stop(UNUSED(void *bus), UNUSED(uint8_t addr), void *priv)
{
    gd54xx_t *gd54xx         = (gd54xx_t *) priv;
    gd54xx->px0002_addressed = false;
}

static double
gd54xx_vport_half_period(const gd54xx_t *gd54xx)
{
    const bool pal = gd54xx->vpx_present ? vpx3225d_50hz(&gd54xx->vpx) : gd54xx->vin_pal;
    return (pal ? 20000.0 : (1000000.0 * 1001.0 / 60000.0)) * 0.5;
}

static uint16_t
gd54xx_uyvy_to_rgb16(uint8_t u_in, uint8_t y_in, uint8_t v_in, bool rgb555)
{
    const int y = (298 * ((int) y_in - 16)) >> 8;
    const int u = (int) u_in - 128;
    const int v = (int) v_in - 128;
    int       r = y + ((409 * v + 128) >> 8);
    int       g = y - ((100 * u + 208 * v - 128) >> 8);
    int       b = y + ((516 * u + 128) >> 8);
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return rgb555 ? ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3) :
                    ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
}

static void
gd54xx_vport_capture_field(gd54xx_t *gd54xx)
{
    svga_t             *svga    = &gd54xx->svga;
    const bool          is_5480 = (svga->crtc[0x27] == CIRRUS_ID_CLGD5480);
    const bool          odd     = gd54xx->vin_odd;
    const uint8_t       pins    = svga->crtc[0x50] & 3u;
    const bool          pins_ok = is_5480 ? (pins >= 1u) : (pins == 2u || pins == 3u);
    const bool          cap_en  = pins_ok && ((svga->crtc[0x51] & 0x08u) != 0u);
    const bool          direct  = gd54xx->capture_mode == CL_CAPTURE_DIRECT;
    const bool          vpx_out = direct || (vpx3225d_output(&gd54xx->vpx) && !vpx3225d_scanning(&gd54xx->vpx));
    video_input_frame_t frame   = { 0 };
    bool                signal  = false;

    /* The tuner feeds VIN2 on the TVTap (TVTAPI's TV source, PX4072.DRV
       input 1, sets AFEND bits 1:0 to 01) and VIN3 on the PixelView, as on
       the VPX reference design. */
    const unsigned rf_input = (gd54xx->capture_mode == CL_CAPTURE_PX4072) ? 1u : 0u;
    const bool     rf       = !direct && gd54xx->tuner && (vpx3225d_luma_input(&gd54xx->vpx) == rf_input);
    const bool     source   = gd54xx->vin_active &&
                              (direct || philips_tuner_select(gd54xx->tuner, rf));

    if (gd54xx->vin_consumer && source) {
        if (cap_en && vpx_out)
            (void) video_input_consumer_acquire_frame(gd54xx->vin_consumer, odd, &frame);
        signal = frame.data != NULL || video_input_consumer_has_signal(gd54xx->vin_consumer);
    }

    if (!direct)
        vpx3225d_field(&gd54xx->vpx, signal, video_input_standard, odd);
    /* CL-PX4072 (VPX 3220A) drives FIELD low on odd fields; 5446VPM.DLL sets CR58[6] to invert it back. */
    const bool raw_field   = (gd54xx->capture_mode == CL_CAPTURE_PX4072) ? !odd : odd;
    gd54xx->vport_field_id = raw_field ^ ((svga->crtc[0x58] & 0x40u) != 0u);

    const bool snow = rf && !signal;
    if (snow && cap_en && vpx_out && gd54xx->vpx_field_pixels) {
        const unsigned h = gd54xx->vin_pal ? VIDEO_INPUT_PAL_HEIGHT : VIDEO_INPUT_NTSC_HEIGHT;
        if (!gd54xx->vpx_snow_frame)
            gd54xx->vpx_snow_frame = malloc(VIDEO_INPUT_RAW_WIDTH * VIDEO_INPUT_PAL_HEIGHT * 2u);
        if (gd54xx->vpx_snow_frame) {
            gd54xx->vpx_snow_bar_y = (uint16_t) ((gd54xx->vpx_snow_bar_y + 4u) % (h / 2u));
            for (unsigned y = odd ? 1u : 0u; y < h; y += 2u)
                video_input_fill_snow_line(&gd54xx->vpx_snow_rng,
                                           gd54xx->vpx_snow_frame + (size_t) y * VIDEO_INPUT_RAW_WIDTH * 2u,
                                           VIDEO_INPUT_RAW_WIDTH, y / 2u, h / 2u,
                                           gd54xx->vpx_snow_bar_y, 9u, false);
            frame = (video_input_frame_t) {
                .data       = gd54xx->vpx_snow_frame,
                .width      = VIDEO_INPUT_RAW_WIDTH,
                .height     = h,
                .stride     = VIDEO_INPUT_RAW_WIDTH * 2u,
                .standard   = (video_input_standard_t) video_input_standard,
                .has_signal = true
            };
        }
    }

    if (!cap_en || !vpx_out || !frame.data ||
        (direct ? !frame.has_signal : ((!gd54xx->vpx.signal && !snow) || !gd54xx->vpx_field_pixels))) {
        gd54xx->vport_line_count = 0;
        return;
    }

    const uint8_t fmode = ((svga->crtc[0x50] >> 6) & 2u) | ((svga->crtc[0x50] >> 2) & 1u);
    bool          take_field = true;
    if (fmode == 1u)
        take_field = (gd54xx->vport_field_phase & 1u) == 0u;
    else if (fmode == 2u)
        take_field = gd54xx->vport_field_id;
    else if (fmode == 3u)
        take_field = gd54xx->vport_field_id && ((gd54xx->vport_field_phase & 2u) == 0u);
    gd54xx->vport_field_phase = (gd54xx->vport_field_phase + 1u) & 3u;
    if (!take_field)
        return;

    vpx3225d_field_line_t lines[VPX3225D_MAX_FIELD_LINES];
    unsigned count;
    if (direct) {
        count = MIN(frame.height / 2, VPX3225D_MAX_FIELD_LINES);
        for (unsigned y = 0; y < count; ++y) {
            lines[y] = (vpx3225d_field_line_t) {
                .data  = frame.data + (y * 2 + odd) * frame.stride,
                .bytes = frame.width * 2,
            };
        }
    } else {
        count = vpx3225d_build_field(&gd54xx->vpx, odd, frame.data,
                                     frame.width, frame.height, frame.stride,
                                     gd54xx->vin_pal, gd54xx->vpx_field_pixels,
                                     lines, VPX3225D_MAX_FIELD_LINES);
    }

    const bool     ind      = is_5480 && ((svga->crtc[0x66] & 0x40u) != 0u);
    const unsigned hdelay   = is_5480 ? (unsigned) (svga->crtc[0x54] | ((svga->crtc[0x5f] & 3u) << 8))
                                      : (unsigned) (svga->crtc[0x54] & 0x1fu);
    const unsigned vdelay   = (svga->crtc[0x5c] & 0x20u)
                                  ? 0u
                                  : (is_5480 ? (unsigned) (svga->crtc[0x56] | ((svga->crtc[0x58] & 0x80u) << 1))
                                             : (unsigned) (svga->crtc[0x56] & 0x1fu));
    const unsigned max_h    = is_5480 ? (unsigned) (svga->crtc[0x57] | ((svga->crtc[0x58] & 0x20u) << 3) | ((svga->crtc[0x58] & 0x10u) << 5))
                                      : (unsigned) (svga->crtc[0x57] | ((svga->crtc[0x58] & 0x20u) << 3));
    const unsigned hwidth_b = ind ? ((unsigned) (svga->crtc[0x55] | ((svga->crtc[0x5f] & 4u) << 6)) * 4u) : 0u;
    const uint8_t  fmt      = svga->crtc[0x51] & 7u;
    const bool     accupak  = !is_5480 && (fmt == 2u || fmt == 3u);
    const bool     rgb555   = !is_5480 && gd54xx->overlay.mode == 4;
    const unsigned lum      = is_5480 ? 0u : (svga->crtc[0x5c] >> 5) & 3u;
    const bool     var_shr  = is_5480 && ((svga->crtc[0x51] & 0x10u) != 0u);

    uint32_t base  = 0;
    uint32_t pitch = 0;
    bool     vflip = false;
    uint8_t  h_shr = 0;
    uint8_t  v_shr = 0;

    if (ind) {
        if (gd54xx->vport_cb_idx == 2u && (svga->crtc[0x6f] & 0x01u)) {
            base  = ((uint32_t) (svga->crtc[0x6a] & 0x0fu) << 18) |
                    ((uint32_t) svga->crtc[0x69] << 10) | ((uint32_t) svga->crtc[0x68] << 2);
            pitch = (((uint32_t) (svga->crtc[0x6a] & 0x10u) << 4) | svga->crtc[0x6b]) * 4u;
            vflip = (svga->crtc[0x6a] & 0x80u) != 0u;
            h_shr = svga->crtc[0x6c];
            v_shr = svga->crtc[0x6d];
        } else if (gd54xx->vport_cb_idx == 1u && (svga->crtc[0x6f] & 0x02u)) {
            base  = ((uint32_t) (svga->crtc[0x66] & 0x0fu) << 18) |
                    ((uint32_t) svga->crtc[0x65] << 10) | ((uint32_t) svga->crtc[0x64] << 2);
            pitch = (((uint32_t) (svga->crtc[0x66] & 0x10u) << 4) | svga->crtc[0x67]) * 4u;
            vflip = (svga->crtc[0x66] & 0x80u) != 0u;
            h_shr = svga->crtc[0x52];
            v_shr = svga->crtc[0x53];
        } else {
            gd54xx->vport_cb_idx = 0u;
            base  = ((uint32_t) (svga->crtc[0x58] & 0x0fu) << 18) |
                    ((uint32_t) svga->crtc[0x5a] << 10) | ((uint32_t) (svga->crtc[0x59] & 0xfeu) << 2);
            pitch = (((uint32_t) (svga->crtc[0x66] & 0x10u) << 4) | svga->crtc[0x67]) * 4u;
            vflip = (svga->crtc[0x66] & 0x80u) != 0u;
            h_shr = svga->crtc[0x52];
            v_shr = svga->crtc[0x53];
        }
    } else {
        const uint8_t db = (svga->crtc[0x5e] >> 4) & 3u;
        bool          use_buf1;
        if (db == 0u)
            use_buf1 = false;
        else if (db == 1u)
            use_buf1 = true;
        else
            use_buf1 = (gd54xx->vport_cur_buf != 0u);

        if (use_buf1) {
            base = ((uint32_t) (svga->crtc[0x3c] & 0x0fu) << 18) |
                   ((uint32_t) svga->crtc[0x3b] << 10) | ((uint32_t) (svga->crtc[0x3a] & 0xfeu) << 2);
        } else {
            base = ((uint32_t) (svga->crtc[0x58] & 0x0fu) << 18) |
                   ((uint32_t) svga->crtc[0x5a] << 10) | ((uint32_t) (svga->crtc[0x59] & 0xfeu) << 2);
        }
        if (!is_5480 && (svga->crtc[0x5c] & 0x80u))
            pitch = 1024u;
        else
            pitch = (((uint32_t) (svga->crtc[0x3c] & 0x20u) << 3) | svga->crtc[0x3d]) * 8u;
        h_shr = var_shr ? svga->crtc[0x52] : (svga->crtc[0x52] & 7u);
        v_shr = var_shr ? svga->crtc[0x53] : (svga->crtc[0x53] & 7u);
    }

    if (accupak)
        h_shr = v_shr = 0;

    const bool interlaced = ((svga->crtc[0x50] & 0x40u) != 0u) && ((svga->crtc[0x50] & 0x84u) == 0u);
    const uint32_t row_step = interlaced ? (pitch * 2u) : pitch;
    uint32_t       row_addr = base;
    if (interlaced && gd54xx->vport_field_id)
        row_addr = vflip ? (base - pitch) : (base + pitch);

    unsigned active_idx = 0;
    unsigned captured   = 0;
    unsigned v_acc      = 0;
    unsigned video_lines = 0;

    for (unsigned y = 0; y < count; ++y) {
        if (!lines[y].data || lines[y].bytes < 4u)
            continue;
        const unsigned line = active_idx++;
        const bool luma_line = (lum == 1u && line == vdelay) || (lum == 3u && line < vdelay);
        if (!luma_line && line < vdelay)
            continue;

        bool keep_line = true;
        if (var_shr && v_shr != 0u) {
            v_acc += v_shr;
            if (v_acc < 256u)
                keep_line = false;
            else
                v_acc -= 256u;
        } else if (!var_shr && (v_shr & 7u) != 0u) {
            const unsigned step = 1u << (v_shr & 7u);
            if (((active_idx - 1u - vdelay) & (step - 1u)) != 0u)
                keep_line = false;
        }
        if (!luma_line && !keep_line)
            continue;
        if (!luma_line && max_h != 0u && video_lines >= max_h)
            break;
        if (!luma_line)
            ++video_lines;

        const unsigned total_px = lines[y].bytes / 2u;
        if (hdelay < total_px) {
            const bool pack         = accupak && !luma_line;
            const unsigned start_px = hdelay & (pack ? ~3u : ~1u);
            const uint8_t *src      = lines[y].data + start_px * 2u;
            const unsigned rem_px   = total_px - start_px;
            const unsigned pairs    = rem_px / 2u;
            unsigned       h_acc    = 0;
            uint32_t       dst_off  = 0;

            for (unsigned p = 0; p + pack < pairs; p += pack ? 2u : 1u) {
                bool keep_pair = true;
                if (var_shr && h_shr != 0u) {
                    h_acc += h_shr;
                    if (h_acc < 256u)
                        keep_pair = false;
                    else
                        h_acc -= 256u;
                } else if (!var_shr && (h_shr & 7u) != 0u) {
                    const unsigned step = 1u << (h_shr & 7u);
                    if ((p & (step - 1u)) != 0u)
                        keep_pair = false;
                }
                if (!keep_pair)
                    continue;

                const uint8_t u  = src[p * 4u + 0u];
                const uint8_t y0 = src[p * 4u + 1u];
                const uint8_t v  = src[p * 4u + 2u];
                const uint8_t y1 = src[p * 4u + 3u];

                uint8_t  out[4];
                unsigned out_len = 4u;
                if (pack) {
                    const uint8_t *px = &src[p * 4u];
                    const unsigned u6 = (px[0] + px[4] + 1u) >> 3;
                    const unsigned v6 = (px[2] + px[6] + 1u) >> 3;
                    const uint32_t packed = ((uint32_t) (px[7] >> 3) << 27) |
                                            ((uint32_t) (px[5] >> 3) << 22) |
                                            ((uint32_t) (y1 >> 3) << 17) |
                                            ((uint32_t) (y0 >> 3) << 12) |
                                            (u6 << 6) | v6;
                    for (unsigned b = 0; b < 4; ++b)
                        out[b] = packed >> (b * 8u);
                } else if (fmt == 7u || luma_line) {
                    out[0]  = y0;
                    out[1]  = y1;
                    out_len = 2u;
                } else if (fmt == 1u) {
                    const uint16_t p0 = gd54xx_uyvy_to_rgb16(u, y0, v, rgb555);
                    const uint16_t p1 = gd54xx_uyvy_to_rgb16(u, y1, v, rgb555);
                    out[0]            = (uint8_t) (p0 & 0xffu);
                    out[1]            = (uint8_t) (p0 >> 8);
                    out[2]            = (uint8_t) (p1 & 0xffu);
                    out[3]            = (uint8_t) (p1 >> 8);
                } else {
                    out[0] = u;
                    out[1] = y0;
                    out[2] = v;
                    out[3] = y1;
                }

                for (unsigned b = 0; b < out_len; ++b) {
                    if (hwidth_b != 0u && dst_off >= hwidth_b)
                        break;
                    const uint32_t addr = row_addr + dst_off;
                    if (addr < gd54xx->vram_size) {
                        svga->vram[addr]              = out[b];
                        svga->changedvram[addr >> 12] = svga->monitor->mon_changeframecount;
                    }
                    ++dst_off;
                }
                if (hwidth_b != 0u && dst_off >= hwidth_b)
                    break;
            }
        }

        ++captured;
        row_addr = vflip ? (row_addr - row_step) : (row_addr + row_step);
    }

    gd54xx->vport_line_count = (captured > 255u) ? 255u : (uint8_t) captured;

    if (svga->crtc[0x3f] & 0x02u)
        gd54xx->vport_irq_status = true;
    if (is_5480) {
        gd54xx->cr62_status |= 0x01u;
        if (!(svga->crtc[0x7f] & 0x02u)) {
            if (gd54xx->cr62_status & 0x02u)
                gd54xx->cr62_overrun = (uint8_t) ((gd54xx->cr62_overrun + 1u) & 7u);
            else
                gd54xx->cr62_status |= 0x02u;
        }
    }

    if (ind) {
        uint8_t next = (uint8_t) ((gd54xx->vport_cb_idx + 1u) % 3u);
        for (int tries = 0; tries < 3; ++tries) {
            if (next == 0u || (next == 1u && (svga->crtc[0x6f] & 0x02u)) ||
                (next == 2u && (svga->crtc[0x6f] & 0x01u)))
                break;
            next = (uint8_t) ((next + 1u) % 3u);
        }
        gd54xx->vport_cb_idx = next;
    } else if (((svga->crtc[0x5e] >> 4) & 3u) == 2u) {
        gd54xx->vport_cur_buf ^= 1u;
    }

    gd54xx_update_overlay(gd54xx);
    svga->fullchange = svga->monitor->mon_changeframecount;
    gd54xx_update_irqs(gd54xx);
}

static void
gd54xx_vport_poll(void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    if (gd54xx->capture_mode == CL_CAPTURE_NONE)
        return;

    gd54xx->vport_vref = !gd54xx->vport_vref;
    if (gd54xx->vport_vref) {
        gd54xx_vport_capture_field(gd54xx);
        gd54xx->vin_odd = !gd54xx->vin_odd;
    }

    timer_on_auto(&gd54xx->vport_timer, gd54xx_vport_half_period(gd54xx));
}

static void
gd54xx_vin_notify(void *priv, bool active, bool pal)
{
    gd54xx_t *gd54xx  = (gd54xx_t *) priv;
    gd54xx->vin_active = active;
    gd54xx->vin_odd    = false;
    gd54xx->vin_pal    = pal;
    gd54xx->vpx.signal = false;
    gd54xx->vpx.pal    = pal;

    if (active && gd54xx->vpx_present && !gd54xx->vpx_field_pixels) {
        gd54xx->vpx_field_pixels = malloc(VPX3225D_MAX_WIDTH * VIDEO_INPUT_PAL_HEIGHT);
        if (!gd54xx->vpx_field_pixels)
            fatal("GD54xx: could not allocate VPX field buffer\n");
    }
    if (gd54xx->vport_timer_registered)
        timer_on_auto(&gd54xx->vport_timer, gd54xx_vport_half_period(gd54xx));
}

/* Returns 1 if the card supports the 8-bpp/16-bpp transparency color or mask. */
static int
gd54xx_has_transp(svga_t *svga, int mask)
{
    if (((svga->crtc[0x27] == CIRRUS_ID_CLGD5446) || (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)) &&
        !mask)
        return 1; /* 5446 and 5480 have mask but not transparency. */
    if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5426) || (svga->crtc[0x27] == CIRRUS_ID_CLGD5428))
        return 1; /* 5426 and 5428 have both. */
    else
        return 0; /* The rest have neither. */
}

/* The time the blitter takes is only known for the GD5426, '28 and '29. */
static int
gd54xx_has_blt_timing(svga_t *svga)
{
    return (svga->crtc[0x27] == CIRRUS_ID_CLGD5426) || (svga->crtc[0x27] == CIRRUS_ID_CLGD5428) ||
           (svga->crtc[0x27] == CIRRUS_ID_CLGD5429);
}

/* Returns 1 if the card is a 5434, 5436/46, or 5480. */
static int
gd54xx_is_5434(svga_t *svga)
{
    if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5434)
        return 1;
    else
        return 0;
}

static void
gd54xx_set_svga_fast(gd54xx_t *gd54xx)
{
    svga_t   *svga   = &gd54xx->svga;

    if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5422) || (svga->crtc[0x27] == CIRRUS_ID_CLGD5424))
        svga->fast = ((svga->gdcreg[8] == 0xff) && !(svga->gdcreg[3] & 0x18) &&
                      !svga->gdcreg[1]) &&
                      ((svga->chain4 && svga->packed_chain4) || svga->fb_only) &&
                      !(svga->adv_flags & FLAG_ADDR_BY8);
                      /* TODO: needs verification on other Cirrus chips */
    else
        svga->fast = ((svga->gdcreg[8] == 0xff) && !(svga->gdcreg[3] & 0x18) &&
                     !svga->gdcreg[1]) && ((svga->chain4 && svga->packed_chain4) ||
                     svga->fb_only);
}

static void
gd54xx_out(uint16_t addr, uint8_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;
    uint8_t   old;
    uint8_t   o;
    uint8_t   index;
    uint32_t  o32;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c0:
        case 0x3c1:
            if (!svga->attrff) {
                svga->attraddr = val & 31;
                if ((val & 0x20) != svga->attr_palette_enable) {
                    svga->fullchange          = 3;
                    svga->attr_palette_enable = val & 0x20;
                    svga_recalctimings(svga);
                }
            } else {
                o                                   = svga->attrregs[svga->attraddr & 31];
                if ((svga->attraddr & 31) > 0x14)
                    val = o;
                svga->attrregs[svga->attraddr & 31] = val;
                if (svga->attraddr < 16)
                    svga->fullchange = svga->monitor->mon_changeframecount;
                if (svga->attraddr == 0x10 || svga->attraddr == 0x14 || svga->attraddr < 0x10) {
                    for (uint8_t c = 0; c < 16; c++) {
                        if (svga->attrregs[0x10] & 0x80)
                            svga->egapal[c] = (svga->attrregs[c] & 0xf) |
                                              ((svga->attrregs[0x14] & 0xf) << 4);
                        else
                            svga->egapal[c] = (svga->attrregs[c] & 0x3f) |
                                              ((svga->attrregs[0x14] & 0xc) << 4);
                    }
                }
                /*
                   Recalculate timings on change of attribute register
                   0x11 (overscan border color) too.
                 */
                if (svga->attraddr == 0x10) {
                    if (o != val)
                        svga_recalctimings(svga);
                } else if (svga->attraddr == 0x11) {
                    if (!(svga->seqregs[0x12] & 0x80)) {
                        svga->overscan_color = svga->pallook[svga->attrregs[0x11]];
                        if (o != val)
                            svga_recalctimings(svga);
                    }
                } else if (svga->attraddr == 0x12) {
                    if ((val & 0xf) != svga->plane_mask)
                        svga->fullchange = svga->monitor->mon_changeframecount;
                    svga->plane_mask = val & 0xf;
                }
            }
            svga->attrff ^= 1;
            return;

        case 0x3c4:
            svga->seqaddr = val;
            break;
        case 0x3c5:
            if ((svga->seqaddr == 2) && !gd54xx->unlocked) {
                o = svga->seqregs[svga->seqaddr & 0x1f];
                svga_out(addr, val, svga);
                if (svga->gdcreg[0xb] & 0x04)
                    svga->seqregs[svga->seqaddr & 0x1f] = (o & 0xf0) | (val & 0x0f);
                return;
            } else if ((svga->seqaddr > 6) && !gd54xx->unlocked)
                return;

            if (svga->seqaddr > 5) {
                o                                   = svga->seqregs[svga->seqaddr & 0x1f];
                svga->seqregs[svga->seqaddr & 0x1f] = val;
                switch (svga->seqaddr) {
                    case 6:
                        val &= 0x17;
                        if (val == 0x12)
                            svga->seqregs[6] = 0x12;
                        else
                            svga->seqregs[6] = 0x0f;
                        if (svga->crtc[0x27] < CIRRUS_ID_CLGD5429)
                            gd54xx->unlocked = (svga->seqregs[6] == 0x12);
                        else
                            gd54xx->unlocked = 1;
                        break;
                    case 0x08:
                        /* On the VPX board, SR08 bit 6 hands the pins to the I2C
                           bus; without it the plain DDC path is unchanged. */
                        if (gd54xx->i2c) {
                            if (!gd54xx->vpx_present || (svga->crtc[0x27] != CIRRUS_ID_CLGD5446) || (val & 0x40))
                                i2c_gpio_set(gd54xx->i2c, !!(val & 0x01), !!(val & 0x02));
                        }
                        break;
                    case 0x0b:
                    case 0x0c:
                    case 0x0d:
                    case 0x0e: /* VCLK stuff */
                        gd54xx->vclk_n[svga->seqaddr - 0x0b] = val;
                        break;
                    case 0x1b:
                    case 0x1c:
                    case 0x1d:
                    case 0x1e: /* VCLK stuff */
                        gd54xx->vclk_d[svga->seqaddr - 0x1b] = val;
                        break;
                    case 0x10:
                    case 0x30:
                    case 0x50:
                    case 0x70:
                    case 0x90:
                    case 0xb0:
                    case 0xd0:
                    case 0xf0:
                        svga->hwcursor.x = (val << 3) | (svga->seqaddr >> 5);
                        break;
                    case 0x11:
                    case 0x31:
                    case 0x51:
                    case 0x71:
                    case 0x91:
                    case 0xb1:
                    case 0xd1:
                    case 0xf1:
                        svga->hwcursor.y = (val << 3) | (svga->seqaddr >> 5);
                        break;
                    case 0x12:
                        svga->ext_overscan = !!(val & 0x80);
                        if (svga->ext_overscan && (svga->crtc[0x27] >= CIRRUS_ID_CLGD5426))
                            svga->overscan_color = gd54xx->extpallook[2];
                        else
                            svga->overscan_color = svga->pallook[svga->attrregs[0x11]];
                        svga_recalctimings(svga);
                        svga->hwcursor.ena = val & CIRRUS_CURSOR_SHOW;
                        if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5422)
                            svga->hwcursor.cur_xsize = svga->hwcursor.cur_ysize =
                                ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5422) &&
                                 (val & CIRRUS_CURSOR_LARGE)) ? 64 : 32;
                        else
                            svga->hwcursor.cur_xsize = 32;

                        if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5422) &&
                            (svga->seqregs[0x12] & CIRRUS_CURSOR_LARGE))
                            svga->hwcursor.addr = ((gd54xx->vram_size - 0x4000) +
                                                  ((svga->seqregs[0x13] & 0x3c) * 256));
                        else
                            svga->hwcursor.addr = ((gd54xx->vram_size - 0x4000) +
                                                  ((svga->seqregs[0x13] & 0x3f) * 256));
                        break;
                    case 0x13:
                        if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5422) &&
                            (svga->seqregs[0x12] & CIRRUS_CURSOR_LARGE))
                            svga->hwcursor.addr = ((gd54xx->vram_size - 0x4000) +
                                                  ((val & 0x3c) * 256));
                        else
                            svga->hwcursor.addr = ((gd54xx->vram_size - 0x4000) +
                                                  ((val & 0x3f) * 256));
                        break;
                    case 0x07:
                        svga->packed_chain4 = svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA;
                        if (gd54xx_is_5422(svga))
                            gd543x_recalc_mapping(gd54xx);
                        else
                            svga->seqregs[svga->seqaddr] &= 0x0f;
                        if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5429)
                            svga->set_reset_disabled = svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA;

                        gd54xx_set_svga_fast(gd54xx);
                        svga_recalctimings(svga);
                        break;
                    case 0x17:
                        if (gd54xx_is_5422(svga))
                            gd543x_recalc_mapping(gd54xx);
                        else
                            return;
                        break;

                    default:
                        break;
                }
                return;
            }
            break;
        case 0x3c6:
            if (!gd54xx->unlocked)
                break;
            if (gd54xx->ramdac.state == 4) {
                gd54xx->ramdac.state = 0;
                gd54xx->ramdac.ctrl  = val;
                svga_recalctimings(svga);
                return;
            }
            gd54xx->ramdac.state = 0;
            break;
        case 0x3c7:
        case 0x3c8:
            gd54xx->ramdac.state = 0;
            break;
        case 0x3c9:
            gd54xx->ramdac.state = 0;
            svga->dac_status     = 0;
            svga->fullchange     = svga->monitor->mon_changeframecount;
            switch (svga->dac_pos) {
                case 0:
                    svga->dac_r = val;
                    svga->dac_pos++;
                    break;
                case 1:
                    svga->dac_g = val;
                    svga->dac_pos++;
                    break;
                case 2:
                    index = svga->dac_addr & 0xff;
                    if (svga->seqregs[0x12] & 2) {
                        index &= 0x0f;
                        gd54xx->extpal[index].r   = svga->dac_r;
                        gd54xx->extpal[index].g   = svga->dac_g;
                        gd54xx->extpal[index].b   = val;
                        gd54xx->extpallook[index] = makecol32(video_6to8[gd54xx->extpal[index].r & 0x3f],
                                                              video_6to8[gd54xx->extpal[index].g & 0x3f],
                                                              video_6to8[gd54xx->extpal[index].b & 0x3f]);
                        if (svga->ext_overscan && (index == 2)) {
                            o32                  = svga->overscan_color;
                            svga->overscan_color = gd54xx->extpallook[2];
                            if (o32 != svga->overscan_color)
                                svga_recalctimings(svga);
                        }
                    } else {
                        svga->vgapal[index].r = svga->dac_r;
                        svga->vgapal[index].g = svga->dac_g;
                        svga->vgapal[index].b = val;
                        svga->pallook[index]  = makecol32(video_6to8[svga->vgapal[index].r & 0x3f],
                                                          video_6to8[svga->vgapal[index].g & 0x3f],
                                                          video_6to8[svga->vgapal[index].b & 0x3f]);
                    }
                    svga->dac_addr = (svga->dac_addr + 1) & 255;
                    svga->dac_pos  = 0;
                    break;

                default:
                    break;
            }
            return;
        case 0x3ce:
            /* Per the CL-GD 5446 manual: bits 0-5 are the GDC register index, bits 6-7 are reserved. */
            svga->gdcaddr = val /* & 0x3f*/;
            return;
        case 0x3cf:
            if (((svga->crtc[0x27] <= CIRRUS_ID_CLGD5422) || (svga->crtc[0x27] == CIRRUS_ID_CLGD5424)) &&
                (svga->gdcaddr > 0x1f))
                return;

            o = svga->gdcreg[svga->gdcaddr];

            if ((svga->gdcaddr < 2) && !gd54xx->unlocked)
                svga->gdcreg[svga->gdcaddr] = (svga->gdcreg[svga->gdcaddr] & 0xf0) | (val & 0x0f);
            else if ((svga->gdcaddr <= 8) || gd54xx->unlocked)
                svga->gdcreg[svga->gdcaddr] = val;

            if (svga->gdcaddr <= 8) {
                switch (svga->gdcaddr) {
                    case 0:
                        gd543x_mmio_write(0xb8000, val, gd54xx);
                        break;
                    case 1:
                        gd543x_mmio_write(0xb8004, val, gd54xx);
                        break;
                    case 2:
                        svga->colourcompare = val;
                        break;
                    case 4:
                        svga->readplane = val & 3;
                        break;
                    case 5:
                        if (svga->gdcreg[0xb] & 0x04)
                            svga->writemode = val & 7;
                        else
                            svga->writemode = val & 3;
                        svga->readmode    = val & 8;
                        svga->chain2_read = val & 0x10;
                        break;
                    case 6:
                        if ((o ^ val) & 0x0c)
                            gd543x_recalc_mapping(gd54xx);
                        break;
                    case 7:
                        svga->colournocare = val;
                        break;

                    default:
                        break;
                }

                gd54xx_set_svga_fast(gd54xx);

                if (((svga->gdcaddr == 5) && ((val ^ o) & 0x70)) ||
                    ((svga->gdcaddr == 6) && ((val ^ o) & 1)))
                    svga_recalctimings(svga);
            } else {
                switch (svga->gdcaddr) {
                    case 0x0b:
                        svga->adv_flags = 0;
                        if (svga->gdcreg[0xb] & 0x01)
                            svga->adv_flags = FLAG_EXTRA_BANKS;
                        if (svga->gdcreg[0xb] & 0x02)
                            svga->adv_flags |= FLAG_ADDR_BY8;
                        if (svga->gdcreg[0xb] & 0x04)
                            svga->adv_flags |= FLAG_EXT_WRITE;
                        if (svga->gdcreg[0xb] & 0x08)
                            svga->adv_flags |= FLAG_LATCH8;
                        if ((svga->gdcreg[0xb] & 0x10) && (svga->adv_flags & FLAG_EXT_WRITE))
                            svga->adv_flags |= FLAG_ADDR_BY16;
                        if (svga->gdcreg[0xb] & 0x04)
                            svga->writemode = svga->gdcreg[5] & 7;
                        else if (o & 0x4) {
                            svga->gdcreg[5] &= ~0x04;
                            svga->writemode = svga->gdcreg[5] & 3;
                            svga->adv_flags &= (FLAG_EXTRA_BANKS | FLAG_ADDR_BY8 | FLAG_LATCH8);
                            if (svga->crtc[0x27] != CIRRUS_ID_CLGD5436) {
                                svga->gdcreg[0] &= 0x0f;
                                gd543x_mmio_write(0xb8000, svga->gdcreg[0], gd54xx);
                                svga->gdcreg[1] &= 0x0f;
                                gd543x_mmio_write(0xb8004, svga->gdcreg[1], gd54xx);
                            }
                            svga->seqregs[2] &= 0x0f;
                        }
                        fallthrough;
                    case 0x09:
                    case 0x0a:
                        gd54xx_recalc_banking(gd54xx);
                        break;

                    case 0x0c:
                        cl54xx_log("CL54xx: GR0C (key compare / Y min) = %02X\n", val);
                        gd54xx->overlay.colorkeycompare = val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x0d:
                        cl54xx_log("CL54xx: GR0D (key mask/high / Y max) = %02X\n", val);
                        gd54xx->overlay.colorkeycomparemask = val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x1c:
                    case 0x1d:
                    case 0x1e:
                    case 0x1f:
                        cl54xx_log("CL54xx: GR%02X (chroma key) = %02X\n", svga->gdcaddr, val);
                        gd54xx_update_overlay(gd54xx);
                        break;

                    case 0x0e:
                        if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5429) {
                            svga->dpms = (val & 0x06) && ((svga->miscout & ((val & 0x06) << 5)) != 0xc0);
                            svga_recalctimings(svga);
                        }
                        break;

                    case 0x10:
                        gd543x_mmio_write(0xb8001, val, gd54xx);
                        break;
                    case 0x11:
                        gd543x_mmio_write(0xb8005, val, gd54xx);
                        break;
                    case 0x12:
                        gd543x_mmio_write(0xb8002, val, gd54xx);
                        break;
                    case 0x13:
                        gd543x_mmio_write(0xb8006, val, gd54xx);
                        break;
                    case 0x14:
                        gd543x_mmio_write(0xb8003, val, gd54xx);
                        break;
                    case 0x15:
                        gd543x_mmio_write(0xb8007, val, gd54xx);
                        break;

                    case 0x20:
                        gd543x_mmio_write(0xb8008, val, gd54xx);
                        break;
                    case 0x21:
                        gd543x_mmio_write(0xb8009, val, gd54xx);
                        break;
                    case 0x22:
                        gd543x_mmio_write(0xb800a, val, gd54xx);
                        break;
                    case 0x23:
                        gd543x_mmio_write(0xb800b, val, gd54xx);
                        break;
                    case 0x24:
                        gd543x_mmio_write(0xb800c, val, gd54xx);
                        break;
                    case 0x25:
                        gd543x_mmio_write(0xb800d, val, gd54xx);
                        break;
                    case 0x26:
                        gd543x_mmio_write(0xb800e, val, gd54xx);
                        break;
                    case 0x27:
                        gd543x_mmio_write(0xb800f, val, gd54xx);
                        break;

                    case 0x28:
                        gd543x_mmio_write(0xb8010, val, gd54xx);
                        break;
                    case 0x29:
                        gd543x_mmio_write(0xb8011, val, gd54xx);
                        break;
                    case 0x2a:
                        gd543x_mmio_write(0xb8012, val, gd54xx);
                        break;

                    case 0x2c:
                        gd543x_mmio_write(0xb8014, val, gd54xx);
                        break;
                    case 0x2d:
                        gd543x_mmio_write(0xb8015, val, gd54xx);
                        break;
                    case 0x2e:
                        gd543x_mmio_write(0xb8016, val, gd54xx);
                        break;

                    case 0x2f:
                        gd543x_mmio_write(0xb8017, val, gd54xx);
                        break;
                    case 0x30:
                        gd543x_mmio_write(0xb8018, val, gd54xx);
                        break;

                    case 0x32:
                        gd543x_mmio_write(0xb801a, val, gd54xx);
                        break;

                    case 0x33:
                        gd543x_mmio_write(0xb801b, val, gd54xx);
                        break;

                    case 0x31:
                        gd543x_mmio_write(0xb8040, val, gd54xx);
                        break;

                    case 0x34:
                        gd543x_mmio_write(0xb801c, val, gd54xx);
                        break;

                    case 0x35:
                        gd543x_mmio_write(0xb801d, val, gd54xx);
                        break;

                    case 0x38:
                        gd543x_mmio_write(0xb8020, val, gd54xx);
                        break;

                    case 0x39:
                        gd543x_mmio_write(0xb8021, val, gd54xx);
                        break;

                    case 0x40:
                        gd543x_mmio_write(0xb8028, val, gd54xx);
                        break;

                    case 0x41:
                        gd543x_mmio_write(0xb8029, val, gd54xx);
                        break;

                    case 0x42:
                        gd543x_mmio_write(0xb802a, val, gd54xx);
                        break;

                    case 0x43:
                        gd543x_mmio_write(0xb802b, val, gd54xx);
                        break;

                    case 0x44:
                        gd543x_mmio_write(0xb802c, val, gd54xx);
                        break;

                    case 0x45:
                        gd543x_mmio_write(0xb802d, val, gd54xx);
                        break;

                    case 0x46:
                        gd543x_mmio_write(0xb802e, val, gd54xx);
                        break;

                    case 0x47:
                        gd543x_mmio_write(0xb802f, val, gd54xx);
                        break;

                    case 0x48:
                        gd543x_mmio_write(0xb8030, val, gd54xx);
                        break;

                    case 0x49:
                        gd543x_mmio_write(0xb8031, val, gd54xx);
                        break;

                    case 0x4a:
                        gd543x_mmio_write(0xb8032, val, gd54xx);
                        break;

                    case 0x4b:
                        gd543x_mmio_write(0xb8033, val, gd54xx);
                        break;

                    case 0x4c:
                        gd543x_mmio_write(0xb8034, val, gd54xx);
                        break;

                    case 0x4d:
                        gd543x_mmio_write(0xb8035, val, gd54xx);
                        break;

                    case 0x4e:
                        gd543x_mmio_write(0xb8036, val, gd54xx);
                        break;

                    case 0x4f:
                        gd543x_mmio_write(0xb8037, val, gd54xx);
                        break;

                    case 0x17:
                        svga->gdcreg[0x17] = val;
                        gd54xx_update_irqs(gd54xx);
                        break;

                    default:
                        break;
                }
            }
            return;

        case 0x3d4:
            svga->crtcreg = val & gd54xx->crtcreg_mask;
            return;
        case 0x3d5:
            if (!gd54xx->unlocked &&
                ((svga->crtcreg == 0x19) || (svga->crtcreg == 0x1a) ||
                 (svga->crtcreg == 0x1b) || (svga->crtcreg == 0x1d) ||
                 (svga->crtcreg == 0x25) || (svga->crtcreg == 0x27)))
                return;
            if ((svga->crtcreg == 0x25) || (svga->crtcreg == 0x27))
                return;
            if ((svga->crtcreg == 0x6e) && (svga->crtc[0x27] == CIRRUS_ID_CLGD5480))
                return;
            {
                const int uv_idx = gd5480_uv_reg(gd54xx, svga->crtcreg);
                if (uv_idx >= 0) {
                    const uint8_t mask = gd5480_uv_reg_mask(uv_idx);

                    /* Only the address bits are banked; the rest (CR3C[5] pitch,
                       CR63[1:0] aperture controls) stay in the normal register. */
                    gd54xx->overlay.uv_regs[uv_idx] = val & mask;
                    if (mask != 0xff) {
                        svga->crtc[svga->crtcreg] = (svga->crtc[svga->crtcreg] & mask) | (val & ~mask);
                        if (svga->crtcreg == 0x3c) {
                            svga->overlay.pitch &= ~0x100;
                            svga->overlay.pitch |= (val & 0x20) << 3;
                        }
                    }
                    gd54xx_update_overlay(gd54xx);
                    return;
                }
            }
            if ((svga->crtcreg == 0x3f) && gd54xx->capture_mode != CL_CAPTURE_NONE) {
                svga->crtc[0x3f] = (svga->crtc[0x3f] & 0xc4u) | (val & 0x3bu);
                if (!(val & 0x02u))
                    gd54xx->vport_irq_status = false;
                gd54xx_update_irqs(gd54xx);
                return;
            }
            if ((svga->crtcreg == 0x62) && (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) && gd54xx->vpx_present) {
                gd54xx->cr62_status &= (uint8_t) ~(val & 0x1fu);
                if (val & 0x02u)
                    gd54xx->cr62_overrun = 0;
                gd54xx_update_irqs(gd54xx);
                return;
            }
            if ((svga->crtcreg == 0x6f) && (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) && gd54xx->vpx_present) {
                svga->crtc[0x6f] = (svga->crtc[0x6f] & 0x0cu) | (val & 0xf3u);
                return;
            }
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80))
                val = (svga->crtc[7] & ~0x10) | (val & 0x10);
            old                       = svga->crtc[svga->crtcreg];
            svga->crtc[svga->crtcreg] = val;

            if (svga->crtcreg == 0x11) {
                if (!(val & 0x10)) {
                    if (gd54xx->vblank_irq > 0)
                        gd54xx->vblank_irq = -1;
                } else if (gd54xx->vblank_irq < 0)
                    gd54xx->vblank_irq = 0;
                gd54xx_update_irqs(gd54xx);
                if ((val & ~0x30) == (old & ~0x30))
                    old = val;
            }

            if (old != val) {
                if ((svga->crtcreg == 0x1d) ||
                    ((svga->crtcreg >= 0x31) && (svga->crtcreg <= 0x3f)) ||
                    ((svga->crtcreg >= 0x50) && (svga->crtcreg <= 0x66)))
                    cl54xx_log("CL54xx: CR%02X %02X -> %02X\n", svga->crtcreg, old, val);
                /* Overlay registers */
                switch (svga->crtcreg) {
                    case 0x17: /* bit 2 changes what the window's vertical registers count */
                        if ((old ^ val) & 0x04)
                            gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x1d:
                        if (((old >> 3) & 7) != ((val >> 3) & 7)) {
                            gd54xx->overlay.colorkeymode = (val >> 3) & 7;
                            gd54xx_update_overlay(gd54xx);
                        }
                        break;
                    case 0x31:
                        gd54xx->overlay.hzoom = val == 0 ? 256 : val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x32:
                        gd54xx->overlay.vzoom = val == 0 ? 256 : val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x33:
                        gd54xx->overlay.r1sz &= ~0xff;
                        gd54xx->overlay.r1sz |= val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x34:
                        gd54xx->overlay.r2sz &= ~0xff;
                        gd54xx->overlay.r2sz |= val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x35:
                        gd54xx->overlay.r2sdz &= ~0xff;
                        gd54xx->overlay.r2sdz |= val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x36:
                        gd54xx->overlay.r1sz &= 0xff;
                        gd54xx->overlay.r1sz |= (val << 8) & 0x300;
                        gd54xx->overlay.r2sz &= 0xff;
                        gd54xx->overlay.r2sz |= (val << 6) & 0x300;
                        gd54xx->overlay.r2sdz &= 0xff;
                        gd54xx->overlay.r2sdz |= (val << 4) & 0x300;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x37:
                        gd54xx->overlay.wvs &= ~0xff;
                        gd54xx->overlay.wvs |= val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x38:
                        gd54xx->overlay.wve &= ~0xff;
                        gd54xx->overlay.wve |= val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x39:
                        gd54xx->overlay.wvs &= 0xff;
                        gd54xx->overlay.wvs |= (val << 8) & 0x300;
                        gd54xx->overlay.wve &= 0xff;
                        gd54xx->overlay.wve |= (val << 6) & 0x300;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x3a:
                        svga->overlay.addr &= ~0xff;
                        svga->overlay.addr |= val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x3b:
                        svga->overlay.addr &= ~0xff00;
                        svga->overlay.addr |= val << 8;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x3c:
                        svga->overlay.addr &= ~0x0f0000;
                        svga->overlay.addr |= (val << 16) & 0x0f0000;
                        svga->overlay.pitch &= ~0x100;
                        svga->overlay.pitch |= (val & 0x20) << 3;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x3d:
                        svga->overlay.pitch &= ~0xff;
                        svga->overlay.pitch |= val;
                        gd54xx_update_overlay(gd54xx);
                        break;
                    case 0x3e:
                        gd54xx->overlay.mode = (val >> 1) & 7;
                        svga->overlay.ena    = (val & 1) != 0;
                        gd54xx_update_overlay(gd54xx);
                        break;

                    case 0x58:
                    case 0x59:
                    case 0x5a:
                    case 0x5d:
                    case 0x5e:
                    case 0x60:
                    case 0x61:
                    case 0x63:
                    case 0x66:
                        gd54xx_update_overlay(gd54xx);
                        break;

                    default:
                        break;
                }

                if (svga->crtcreg < 0xe || svga->crtcreg > 0x10) {
                    if ((svga->crtcreg == 0xc) || (svga->crtcreg == 0xd)) {
                        svga->fullchange = 3;
                        svga->memaddr_latch   = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) |
                                                ((svga->crtc[0x1b] & 0x01) << 16);
                        if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5420)
                            svga->memaddr_latch |= ((svga->crtc[0x1b] & 0x04) << 15);
                        if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5426) ||
                            (svga->crtc[0x27] >= CIRRUS_ID_CLGD5428))
                            svga->memaddr_latch |= ((svga->crtc[0x1b] & 0x08) << 15);
                        if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5430)
                            svga->memaddr_latch |= ((svga->crtc[0x1d] & 0x80) << 12);
                        svga->memaddr_latch  += ((svga->crtc[8] & 0x60) >> 5);
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
            }
            break;

        default:
            break;
    }
    svga_out(addr, val, svga);
    if (addr == 0x3c2)
        gd543x_recalc_mapping(gd54xx);
}

static uint8_t
gd54xx_in(uint16_t addr, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;

    uint8_t index;
    uint8_t ret = 0xff;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    switch (addr) {
        case 0x3c2:
            ret = svga_in(addr, svga);
            ret |= gd54xx->vblank_irq > 0 ? 0x80 : 0x00;
            break;

        case 0x3c4:
            if (svga->seqregs[6] == 0x12) {
                ret = svga->seqaddr;
                if ((ret & 0x1e) == 0x10) {
                    if (ret & 1)
                        ret = ((svga->hwcursor.y & 7) << 5) | 0x11;
                    else
                        ret = ((svga->hwcursor.x & 7) << 5) | 0x10;
                }
            } else
                ret = svga->seqaddr;
            break;

        case 0x3c5:
            if ((svga->seqaddr == 2) && !gd54xx->unlocked)
                ret = svga_in(addr, svga) & 0x0f;
            else if ((svga->seqaddr > 6) && !gd54xx->unlocked)
                ret = 0xff;
            else if (svga->seqaddr > 5) {
                ret = svga->seqregs[svga->seqaddr & 0x3f];
                switch (svga->seqaddr) {
                    case 6:
                        ret = svga->seqregs[6];
                        break;
                    case 0x08:
                        if (gd54xx->i2c) {
                            if (!gd54xx->vpx_present || (svga->crtc[0x27] != CIRRUS_ID_CLGD5446) || (ret & 0x40)) {
                                ret &= 0x7b;
                                if (i2c_gpio_get_scl(gd54xx->i2c))
                                    ret |= 0x04;
                                if (i2c_gpio_get_sda(gd54xx->i2c))
                                    ret |= 0x80;
                            }
                        }
                        break;
                    case 0x0a:
                        /* Scratch Pad 1 (Memory size for 5402/542x) */
                        ret = svga->seqregs[0x0a] & ~0x1a;
                        if (svga->crtc[0x27] == CIRRUS_ID_CLGD5402) {
                            if ((gd54xx->vram_size >> 10) == 512)
                                ret |= 0x01; /*512K of memory*/
                            else
                                ret &= 0xfe; /*256K of memory*/
                        } else if (svga->crtc[0x27] > CIRRUS_ID_CLGD5402) {
                            switch (gd54xx->vram_size >> 10) {
                                case 512:
                                    ret |= 0x08;
                                    break;
                                case 1024:
                                    ret |= 0x10;
                                    break;
                                case 2048:
                                    ret |= 0x18;
                                    break;

                                default:
                                    break;
                            }
                        }
                        break;
                    case 0x0b:
                    case 0x0c:
                    case 0x0d:
                    case 0x0e:
                        ret = gd54xx->vclk_n[svga->seqaddr - 0x0b];
                        break;
                    case 0x0f: /* DRAM control */
                        ret = svga->seqregs[0x0f] & ~0x98;
                        switch (gd54xx->vram_size >> 10) {
                            case 512:
                                ret |= 0x08; /* 16-bit DRAM data bus width */
                                break;
                            case 1024:
                                ret |= 0x10; /* 32-bit DRAM data bus width for 1M of memory */
                                break;
                            case 2048:
                                /*
                                   32-bit (Pre-5434)/64-bit (5434 and up) DRAM data bus width
                                   for 2M of memory
                                 */
                                ret |= 0x18;
                                break;
                            case 4096:
                                ret |= 0x98; /*64-bit (5434 and up) DRAM data bus width for 4M of memory*/
                                break;

                            default:
                                break;
                        }
                        break;
                    case 0x15: /*Scratch Pad 3 (Memory size for 543x)*/
                        ret = svga->seqregs[0x15] & ~0x0f;
                        if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5430) {
                            switch (gd54xx->vram_size >> 20) {
                                case 1:
                                    ret |= 0x02;
                                    break;
                                case 2:
                                    ret |= 0x03;
                                    break;
                                case 4:
                                    ret |= 0x04;
                                    break;

                                default:
                                    break;
                            }
                        }
                        break;
                    case 0x17:
                        ret = svga->seqregs[0x17] & ~(7 << 3);
                        if (svga->crtc[0x27] <= CIRRUS_ID_CLGD5429) {
                            if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5428) ||
                                (svga->crtc[0x27] == CIRRUS_ID_CLGD5426)) {
                                if (gd54xx->vlb)
                                    ret |= (CL_GD5428_SYSTEM_BUS_VESA << 3);
                                else if (gd54xx->mca)
                                    ret |= (CL_GD5428_SYSTEM_BUS_MCA << 3);
                                else
                                    ret |= (CL_GD5428_SYSTEM_BUS_ISA << 3);
                            } else {
                                if (gd54xx->vlb)
                                    ret |= (CL_GD5429_SYSTEM_BUS_VESA << 3);
                                else
                                    ret |= (CL_GD5429_SYSTEM_BUS_ISA << 3);
                            }
                        } else {
                            if (gd54xx->pci)
                                ret |= (CL_GD543X_SYSTEM_BUS_PCI << 3);
                            else if (gd54xx->vlb)
                                ret |= (CL_GD543X_SYSTEM_BUS_VESA << 3);
                            else
                                ret |= (CL_GD543X_SYSTEM_BUS_ISA << 3);
                        }
                        break;
                    case 0x18:
                        ret = svga->seqregs[0x18] & 0xfe;
                        break;
                    case 0x1b:
                    case 0x1c:
                    case 0x1d:
                    case 0x1e:
                        ret = gd54xx->vclk_d[svga->seqaddr - 0x1b];
                        break;

                    default:
                        break;
                }
                break;
            } else
                ret = svga_in(addr, svga);
            break;
        case 0x3c6:
            if (!gd54xx->unlocked)
                ret = svga_in(addr, svga);
            else if (gd54xx->ramdac.state == 4) {
                /* CL-GD 5428 does not lock the register when it's read. */
                if (svga->crtc[0x27] != CIRRUS_ID_CLGD5428)
                    gd54xx->ramdac.state = 0;
                ret = gd54xx->ramdac.ctrl;
            } else {
                gd54xx->ramdac.state++;
                if (gd54xx->ramdac.state == 4)
                    ret = gd54xx->ramdac.ctrl;
                else
                    ret = svga_in(addr, svga);
            }
            break;
        case 0x3c7:
        case 0x3c8:
            gd54xx->ramdac.state = 0;
            ret                  = svga_in(addr, svga);
            break;
        case 0x3c9:
            gd54xx->ramdac.state = 0;
            svga->dac_status     = 3;
            index                = (svga->dac_addr - 1) & 0xff;
            if (svga->seqregs[0x12] & 2)
                index &= 0x0f;
            switch (svga->dac_pos) {
                case 0:
                    svga->dac_pos++;
                    if (svga->seqregs[0x12] & 2)
                        ret = gd54xx->extpal[index].r & 0x3f;
                    else
                        ret = svga->vgapal[index].r & 0x3f;
                    break;
                case 1:
                    svga->dac_pos++;
                    if (svga->seqregs[0x12] & 2)
                        ret = gd54xx->extpal[index].g & 0x3f;
                    else
                        ret = svga->vgapal[index].g & 0x3f;
                    break;
                case 2:
                    svga->dac_pos  = 0;
                    svga->dac_addr = (svga->dac_addr + 1) & 255;
                    if (svga->seqregs[0x12] & 2)
                        ret = gd54xx->extpal[index].b & 0x3f;
                    else
                        ret = svga->vgapal[index].b & 0x3f;
                    break;

                default:
                    break;
            }
            break;
        case 0x3ce:
            ret = svga->gdcaddr & 0x3f;
            break;
        case 0x3cf:
            if (svga->gdcaddr >= 0x10) {
                if ((svga->gdcaddr > 8) && !gd54xx->unlocked)
                    ret = 0xff;
                else if (((svga->crtc[0x27] <= CIRRUS_ID_CLGD5422) ||
                          (svga->crtc[0x27] == CIRRUS_ID_CLGD5424)) &&
                         (svga->gdcaddr > 0x1f))
                    ret = 0xff;
                else
                    switch (svga->gdcaddr) {
                        case 0x10:
                            ret = gd543x_mmio_read(0xb8001, gd54xx);
                            break;
                        case 0x11:
                            ret = gd543x_mmio_read(0xb8005, gd54xx);
                            break;
                        case 0x12:
                            ret = gd543x_mmio_read(0xb8002, gd54xx);
                            break;
                        case 0x13:
                            ret = gd543x_mmio_read(0xb8006, gd54xx);
                            break;
                        case 0x14:
                            ret = gd543x_mmio_read(0xb8003, gd54xx);
                            break;
                        case 0x15:
                            ret = gd543x_mmio_read(0xb8007, gd54xx);
                            break;

                        case 0x16: /* active display line readback, byte 0 */
                            if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5446)
                                ret = svga->vc & 0xff;
                            break;
                        case 0x18: /* extended DRAM controls / memory option */
                            if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                                ret = svga->gdcreg[0x18] & 0xe8;
                            else if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5436)
                                ret = svga->gdcreg[0x18] & 0x7f;
                            else if (svga->crtc[0x27] == CIRRUS_ID_CLGD5430) /* and the 5440 */
                                ret = svga->gdcreg[0x18] & 0x03;
                            break;
                        case 0x19: /* GPIO port configuration */
                        case 0x1a: /* scratch pads 4 and 5 */
                        case 0x1b:
                            if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5446)
                                ret = svga->gdcreg[svga->gdcaddr];
                            break;
                        case 0x1c: /* chroma key */
                        case 0x1d:
                        case 0x1e:
                        case 0x1f:
                            if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5440) || (svga->crtc[0x27] >= CIRRUS_ID_CLGD5446))
                                ret = svga->gdcreg[svga->gdcaddr];
                            break;

                        case 0x20:
                            ret = gd543x_mmio_read(0xb8008, gd54xx);
                            break;
                        case 0x21:
                            ret = gd543x_mmio_read(0xb8009, gd54xx);
                            break;
                        case 0x22:
                            ret = gd543x_mmio_read(0xb800a, gd54xx);
                            break;
                        case 0x23:
                            ret = gd543x_mmio_read(0xb800b, gd54xx);
                            break;
                        case 0x24:
                            ret = gd543x_mmio_read(0xb800c, gd54xx);
                            break;
                        case 0x25:
                            ret = gd543x_mmio_read(0xb800d, gd54xx);
                            break;
                        case 0x26:
                            ret = gd543x_mmio_read(0xb800e, gd54xx);
                            break;
                        case 0x27:
                            ret = gd543x_mmio_read(0xb800f, gd54xx);
                            break;

                        case 0x28:
                            ret = gd543x_mmio_read(0xb8010, gd54xx);
                            break;
                        case 0x29:
                            ret = gd543x_mmio_read(0xb8011, gd54xx);
                            break;
                        case 0x2a:
                            ret = gd543x_mmio_read(0xb8012, gd54xx);
                            break;

                        case 0x2c:
                            ret = gd543x_mmio_read(0xb8014, gd54xx);
                            break;
                        case 0x2d:
                            ret = gd543x_mmio_read(0xb8015, gd54xx);
                            break;
                        case 0x2e:
                            ret = gd543x_mmio_read(0xb8016, gd54xx);
                            break;

                        case 0x2f:
                            ret = gd543x_mmio_read(0xb8017, gd54xx);
                            break;
                        case 0x30:
                            ret = gd543x_mmio_read(0xb8018, gd54xx);
                            break;

                        case 0x32:
                            ret = gd543x_mmio_read(0xb801a, gd54xx);
                            break;

                        case 0x33:
                            ret = gd543x_mmio_read(0xb801b, gd54xx);
                            break;

                        case 0x31:
                            ret = gd543x_mmio_read(0xb8040, gd54xx);
                            break;

                        case 0x34:
                            ret = gd543x_mmio_read(0xb801c, gd54xx);
                            break;

                        case 0x35:
                            ret = gd543x_mmio_read(0xb801d, gd54xx);
                            break;

                        case 0x38:
                            ret = gd543x_mmio_read(0xb8020, gd54xx);
                            break;

                        case 0x39:
                            ret = gd543x_mmio_read(0xb8021, gd54xx);
                            break;

                        case 0x2b: /* 5480: BLT command list offset, stream engine fill value bytes 2 and 3 */
                        case 0x3a:
                        case 0x3b:
                            if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                                ret = svga->gdcreg[svga->gdcaddr];
                            break;
                        case 0x40 ... 0x4f: /* 5480: BLT X-Y positions and clip rectangle */
                            if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                                ret = gd543x_mmio_read(0xb8028 + (svga->gdcaddr & 0x0f), gd54xx);
                            break;

                        case 0x17:
                            ret = (svga->gdcreg[0x17] & 0xecu) |
                                  (gd54xx->vport_irq_status ? 0x10u : 0x00u) |
                                  ((uint8_t) (svga->vc >> 8) & 0x03u);
                            break;

                        case 0x3f:
                            if (gd54xx->capture_mode != CL_CAPTURE_NONE)
                                ret = gd54xx->vport_vref ? 0x80 : 0x00;
                            else {
                                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5446)
                                    gd54xx->vportsync = !gd54xx->vportsync;

                                ret = gd54xx->vportsync ? 0x80 : 0x00;
                            }
                            break;

                        default:
                            break;
                    }
            } else {
                if ((svga->gdcaddr < 2) && !gd54xx->unlocked)
                    ret = (svga->gdcreg[svga->gdcaddr] & 0x0f);
                else {
                    if (svga->gdcaddr == 0)
                        ret = gd543x_mmio_read(0xb8000, gd54xx);
                    else if (svga->gdcaddr == 1)
                        ret = gd543x_mmio_read(0xb8004, gd54xx);
                    else
                        ret = svga->gdcreg[svga->gdcaddr];
                }
            }
            break;
        case 0x3d4:
            ret = svga->crtcreg;
            break;
        case 0x3d5:
            ret = svga->crtc[svga->crtcreg];
            if (((svga->crtcreg == 0x19) || (svga->crtcreg == 0x1a) ||
                (svga->crtcreg == 0x1b) || (svga->crtcreg == 0x1d) ||
                (svga->crtcreg == 0x25) || (svga->crtcreg == 0x27)) &&
                !gd54xx->unlocked)
                ret = 0xff;
            else
                switch (svga->crtcreg) {
                    case 0x22: /*Graphics Data Latches Readback Register*/
                        /*Should this be & 7 if 8 byte latch is enabled? */
                        ret = svga->latch.b[svga->gdcreg[4] & 3];
                        break;
                    case 0x24: /*Attribute controller toggle readback (R)*/
                        ret = svga->attrff << 7;
                        break;
                    case 0x25: /* Part ID */
                        if (svga->crtc[0x27] == CIRRUS_ID_CLGD5434)
                            ret = 0xb0;
                        else if (svga->crtc[0x27] == CIRRUS_ID_CLGD5446)
                            ret = gd54xx->cr25_rev;
                        break;
                    case 0x3f:
                        if (gd54xx->capture_mode != CL_CAPTURE_NONE) {
                            ret = (svga->crtc[0x3f] & 0x3bu) |
                                  (gd54xx->vport_vref ? 0x80u : 0u) |
                                  (gd54xx->vport_field_id ? 0x40u : 0u) |
                                  (gd54xx->vport_cur_buf ? 0x04u : 0u);
                        }
                        break;
                    case 0x62:
                        if (gd54xx->vpx_present && (svga->crtc[0x27] == CIRRUS_ID_CLGD5480))
                            ret = (uint8_t) (((gd54xx->cr62_overrun & 7u) << 5) | (gd54xx->cr62_status & 0x1fu));
                        break;
                    case 0x3a:
                    case 0x3b:
                    case 0x3c:
                    case 0x60:
                    case 0x61:
                    case 0x63: {
                        const int uv_idx = gd5480_uv_reg(gd54xx, svga->crtcreg);
                        if (uv_idx >= 0) {
                            const uint8_t mask = gd5480_uv_reg_mask(uv_idx);
                            ret = (ret & ~mask) | gd54xx->overlay.uv_regs[uv_idx];
                        }
                        break;
                    }
                    case 0x6e:
                        if (gd54xx->vpx_present && (svga->crtc[0x27] == CIRRUS_ID_CLGD5480))
                            ret = gd54xx->vport_line_count;
                        break;
                    case 0x6f:
                        if (gd54xx->vpx_present && (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)) {
                            const bool active = ((svga->crtc[0x50] & 3u) != 0u) && ((svga->crtc[0x51] & 0x08u) != 0u);
                            const uint8_t st  = active ? (uint8_t) ((gd54xx->vport_cb_idx + 1u) & 3u) : 0u;
                            ret = (svga->crtc[0x6f] & 0xf3u) | (uint8_t) (st << 2);
                        }
                        break;
                    case 0x26: /*Attribute controller index readback (R)*/
                        ret = svga->attraddr & 0x3f;
                        break;
                    case 0x27:                  /*ID*/
                        ret = svga->crtc[0x27]; /*GD542x/GD543x*/
                        break;
                    case 0x28: /*Class ID*/
                        /* NP2kai's MELCO WSN and I-O DATA GA-98NB return 03h. */
                        if ((gd54xx->pc98.vendor != PC98_CL_NEC) &&
                            (svga->crtc[0x27] == CIRRUS_ID_CLGD5434))
                            ret = 0x03;
                        else if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5430) ||
                            (svga->crtc[0x27] == CIRRUS_ID_CLGD5440))
                            ret = 0xff; /*Standard CL-GD5430/40*/
                        break;

                    default:
                        break;
                }
            break;
        default:
            ret = svga_in(addr, svga);
            break;
    }

    return ret;
}

static void
gd54xx_recalc_banking(gd54xx_t *gd54xx)
{
    svga_t *svga = &gd54xx->svga;

    if (!gd54xx_is_5422(svga)) {
        svga->extra_banks[0] = (svga->gdcreg[0x09] & 0x7f) << 12;

        if (svga->gdcreg[0x0b] & CIRRUS_BANKING_DUAL)
            svga->extra_banks[1] = (svga->gdcreg[0x0a] & 0x7f) << 12;
        else
            svga->extra_banks[1] = svga->extra_banks[0] + 0x8000;
    } else {
        if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5426) && (svga->crtc[0x27] != CIRRUS_ID_CLGD5424) &&
            (svga->gdcreg[0x0b] & CIRRUS_BANKING_GRANULARITY_16K))
            svga->extra_banks[0] = svga->gdcreg[0x09] << 14;
        else
            svga->extra_banks[0] = svga->gdcreg[0x09] << 12;

        if (svga->gdcreg[0x0b] & CIRRUS_BANKING_DUAL) {
            if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5426) && (svga->crtc[0x27] != CIRRUS_ID_CLGD5424) &&
                (svga->gdcreg[0x0b] & CIRRUS_BANKING_GRANULARITY_16K))
                svga->extra_banks[1] = svga->gdcreg[0x0a] << 14;
            else
                svga->extra_banks[1] = svga->gdcreg[0x0a] << 12;
        } else
            svga->extra_banks[1] = svga->extra_banks[0] + 0x8000;
    }
}

static uint32_t
pc98_wab_window_base(uint8_t window)
{
    switch (window) {
        case 0x10:
            return 0x0b0000;
        case 0x80:
            return 0xf20000;
        case 0xa0:
            return 0xf00000;
        case 0xc0:
            return 0xf60000;
        case 0xe0:
            return 0xf40000;
        default:
            return 0;
    }
}

static void
gd543x_recalc_mapping(gd54xx_t *gd54xx)
{
    svga_t  *svga = &gd54xx->svga;
    xga_t   *xga  = (xga_t *) svga->xga;
    uint32_t base;
    uint32_t size;

    gd54xx->aperture_mask = 0x00;

    if (gd54xx->pc98.vendor != PC98_CL_NEC) {
        pc98_cbus_recalc_mapping(gd54xx);
        return;
    }

    /* MISC[1] enables display-memory accesses on all GD54xx adapters. */
    if (!(svga->miscout & 0x02) ||
        (gd54xx->pci && !(gd54xx->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM))) {
        mem_mapping_disable(&svga->mapping);
        mem_mapping_disable(&gd54xx->linear_mapping);
        mem_mapping_disable(&gd54xx->mmio_mapping);
        mem_mapping_disable(&gd54xx->aperture2_mapping);
        return;
    }

    if (gd54xx->pc98.present) {
        base = pc98_wab_window_base(gd54xx->pc98.window);
        svga->banked_mask = 0xffff;
        if (base)
            mem_mapping_set_addr(&svga->mapping, base, 0x10000);
        else
            mem_mapping_disable(&svga->mapping);

        mem_mapping_disable(&gd54xx->mmio_mapping);
        mem_mapping_disable(&gd54xx->aperture2_mapping);

        /* A built-in GD5430 also decodes a 4 MB linear aperture at the 16 MB
           boundary FAAh/FABh register 2 selects. The B3 board exposes only the
           banked C-Bus window. */
        base = 0;
        if (gd54xx->pc98.builtin && (gd54xx->pc98.linear != 0x00) && (gd54xx->pc98.linear != 0xff))
            base = (uint32_t) gd54xx->pc98.linear << 24;
        if (base) {
            gd54xx->linear_mask = 0x003fffff;
            mem_mapping_set_addr(&gd54xx->linear_mapping, base, 4 * 1024 * 1024);
        } else
            mem_mapping_disable(&gd54xx->linear_mapping);
        return;
    }

    gd54xx->mmio_vram_overlap = 0;

    if (!gd54xx_is_5422(svga) || !(svga->seqregs[0x07] & 0xf0) ||
        !(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA)) {
        mem_mapping_disable(&gd54xx->linear_mapping);
        mem_mapping_disable(&gd54xx->aperture2_mapping);
        switch (svga->gdcreg[6] & 0x0c) {
            case 0x0: /*128k at A0000*/
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
                svga->banked_mask = 0xffff;
                break;
            case 0x4: /*64k at A0000*/
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
                svga->banked_mask = 0xffff;
                if (xga_active && (svga->xga != NULL)) {
                    xga->on = 0;
                    mem_mapping_set_handler(&svga->mapping, svga->read, svga->readw, svga->readl, svga->write, svga->writew, svga->writel);
                }
                break;
            case 0x8: /*32k at B0000*/
                mem_mapping_set_addr(&svga->mapping, 0xb0000, 0x08000);
                svga->banked_mask = 0x7fff;
                break;
            case 0xC: /*32k at B8000*/
                mem_mapping_set_addr(&svga->mapping, 0xb8000, 0x08000);
                svga->banked_mask         = 0x7fff;
                gd54xx->mmio_vram_overlap = 1;
                break;

            default:
                break;
        }

        if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5429) && (svga->seqregs[0x17] & CIRRUS_MMIO_ENABLE) &&
            (svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA)) {
            if (gd54xx->mmio_vram_overlap) {
                mem_mapping_disable(&svga->mapping);
                mem_mapping_set_addr(&gd54xx->mmio_mapping, 0xb8000, 0x08000);
            } else
                mem_mapping_set_addr(&gd54xx->mmio_mapping, 0xb8000, 0x00100);
        } else
            mem_mapping_disable(&gd54xx->mmio_mapping);
    } else {
        if ((svga->crtc[0x27] <= CIRRUS_ID_CLGD5429) ||
            (!gd54xx->pci && !gd54xx->vlb)) {
            if (svga->gdcreg[0x0b] & CIRRUS_BANKING_GRANULARITY_16K) {
                base = (svga->seqregs[0x07] & 0xf0) << 16;
                size = 1 * 1024 * 1024;
            } else {
                base = (svga->seqregs[0x07] & 0xe0) << 16;
                size = 2 * 1024 * 1024;
            }
            gd54xx->linear_mask = size - 1;
        } else if (gd54xx->pci) {
            base = gd54xx->lfb_base;
            if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                size = 32 * 1024 * 1024;
            else if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5436)
                size = 16 * 1024 * 1024;
            else
                size = 4 * 1024 * 1024;
        } else { /*VLB/ISA/MCA*/
            if (gd54xx->vlb_lfb_base != 0x00000000)
                base = gd54xx->vlb_lfb_base;
            else
                base = 128 * 1024 * 1024;
            if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5436)
                size = 16 * 1024 * 1024;
            else
                size = 4 * 1024 * 1024;
        }

        if (size >= (4 * 1024 * 1024))
            gd54xx->linear_mask = 0x003fffff;
        if (size >= (16 * 1024 * 1024))
            gd54xx->aperture_mask = 0x03;

        mem_mapping_disable(&svga->mapping);
        mem_mapping_set_addr(&gd54xx->linear_mapping, base, size);
        if ((svga->seqregs[0x17] & CIRRUS_MMIO_ENABLE) &&
            (svga->crtc[0x27] >= CIRRUS_ID_CLGD5429)) {
            if (svga->seqregs[0x17] & CIRRUS_MMIO_USE_PCIADDR)
                /* MMIO is handled in the linear read/write functions */
                mem_mapping_disable(&gd54xx->mmio_mapping);
            else
                mem_mapping_set_addr(&gd54xx->mmio_mapping, 0xb8000, 0x00100);
        } else
            mem_mapping_disable(&gd54xx->mmio_mapping);

        if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5436) &&
            (gd54xx->blt.status & CIRRUS_BLT_APERTURE2) &&
            ((gd54xx->blt.mode & (CIRRUS_BLTMODE_COLOREXPAND | CIRRUS_BLTMODE_MEMSYSSRC)) ==
             (CIRRUS_BLTMODE_COLOREXPAND | CIRRUS_BLTMODE_MEMSYSSRC))) {
            if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                mem_mapping_set_addr(&gd54xx->aperture2_mapping,
                                     gd54xx->lfb_base + 16777216, 16777216);
            else
                mem_mapping_set_addr(&gd54xx->aperture2_mapping, 0xbc000, 0x04000);
        } else
            mem_mapping_disable(&gd54xx->aperture2_mapping);
    }
}

static void
gd54xx_recalctimings(svga_t *svga)
{
    const gd54xx_t *gd54xx = (gd54xx_t *) svga->priv;
    uint8_t         clocksel;
    uint8_t         rdmask;
    int             paired;
    uint8_t         m = 0;
    int             d = 0;
    int             n = 0;

    if (svga->crtc[0x27] != CIRRUS_ID_CLGD5480) {
        svga->hblankstart = svga->crtc[2];

        if (svga->crtc[0x1b] & ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5424) ? 0xa0 : 0x20)) {
            /*
               Special blanking mode: the blank start and end become components
               of the window generator, and the actual blanking comes from the
               display enable signal.

               This means blanking during overscan, we already calculate it that
               way, so just use the same calculation and force otvercan to 0.
             */
            svga->hblank_end_val = (svga->crtc[3] & 0x1f) | ((svga->crtc[5] & 0x80) ? 0x20 : 0x00) |
                                   (((svga->crtc[0x1a] >> 4) & 3) << 6);

            svga->hblank_end_mask = 0x000000ff;

            if (svga->crtc[0x1b] & 0x20) {
                svga->hblankstart = svga->crtc[1]/* + ((svga->crtc[3] >> 5) & 3) + 1*/;
                svga->hblank_end_val = svga->htotal - 1 /* + ((svga->crtc[3] >> 5) & 3)*/;

                /* In this mode, the dots per clock are always 8 or 16, never 9 or 18. */
                if (!svga->scrblank && svga->attr_palette_enable)
                    svga->dots_per_clock = (svga->seqregs[1] & 8) ? 16 : 8;

                svga->monitor->mon_overscan_y = 0;
                svga->monitor->mon_overscan_x = 0;

                /* Also make sure vertical blanking starts on display end. */
                svga->vblankstart = svga->dispend;
            }
        }
    } else
        svga->hoverride = 1;

    /* The GD5401's BIOS ends the horizontal blanking where the character counter
       wraps in its 800-dot modes (total 128, blanking end 0). The blanking is over
       by the line's first character then, which svga.c would count as blanked and
       take off the display: 792 dots instead of 800. */
    if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5401) && ((svga->hblank_end_val & 0x3f) == (svga->htotal & 0x3f)) &&
        (svga->hblankstart < svga->htotal))
        svga->hblank_end_val = (svga->htotal - 1) & 0x3f;

    svga->rowoffset = (svga->crtc[0x13]) | (((int) (uint32_t) (svga->crtc[0x1b] & 0x10)) << 4);

    svga->interlace = (svga->crtc[0x1a] & 0x01);

    if (!svga->scrblank && svga->attr_palette_enable) {
        if (!(svga->gdcreg[6] & 1) && !(svga->attrregs[0x10] & 1)) /*Text mode*/
            svga->interlace = 0;
    }

    clocksel = (svga->miscout >> 2) & 3;

    if (!gd54xx->vclk_n[clocksel] || !gd54xx->vclk_d[clocksel])
        svga->clock = (cpuclock * (float) (1ULL << 32)) /
                      ((svga->miscout & 0xc) ? 28322000.0 : 25175000.0);
    else {
        n    = gd54xx->vclk_n[clocksel] & 0x7f;
        d    = (gd54xx->vclk_d[clocksel] & 0x3e) >> 1;
        m    = gd54xx->vclk_d[clocksel] & 0x01 ? 2 : 1;
        float   freq = (14318184.0F * ((float) n / ((float) d * m)));
        if (gd54xx_is_5422(svga)) {
            switch (svga->seqregs[0x07] & (gd54xx_is_5434(svga) ? 0xe : 6)) {
                case 2:
                    freq /= 2.0F;
                    break;
                case 4:
                    if (!gd54xx_is_5434(svga))
                        freq /= 3.0F;
                    break;
                default:
                    break;
            }
        }
        svga->clock = (cpuclock * (double) (1ULL << 32)) / freq;
    }

    svga->bpp = 8;
    svga->map8 = svga->pallook;
    if (svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) {
        svga->render = svga_render_8bpp_highres;
    } else if (svga->gdcreg[5] & 0x40)
        svga->render = svga_render_8bpp_lowres;

    svga->memaddr_latch   = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) |
                            ((svga->crtc[0x1b] & 0x01) << 16);
    if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5420)
        svga->memaddr_latch |= ((svga->crtc[0x1b] & 0x04) << 15);
    if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5426) ||
        (svga->crtc[0x27] >= CIRRUS_ID_CLGD5428))
        svga->memaddr_latch |= ((svga->crtc[0x1b] & 0x08) << 15);
    if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5430)
        svga->memaddr_latch |= ((svga->crtc[0x1d] & 0x80) << 12);

    svga->memaddr_latch  += ((svga->crtc[8] & 0x60) >> 5);

    if (gd54xx->ramdac.ctrl & 0x80) {
        if (gd54xx->ramdac.ctrl & 0x40) {
            if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5428) || (svga->crtc[0x27] == CIRRUS_ID_CLGD5426))
                rdmask = 0x0f;
            else
                rdmask = 0x07;

            switch (gd54xx->ramdac.ctrl & rdmask) {
                case 0:
                    svga->bpp = 15;
                    if (gd54xx->ramdac.ctrl & 0x10)
                        svga->render = svga_render_15bpp_mix_highres;
                    else
                        svga->render = svga_render_15bpp_highres;
                    break;

                case 1:
                    svga->bpp = 16;
                    svga->render = svga_render_16bpp_highres;
                    break;

                case 5:
                    if (gd54xx_is_5434(svga) && (svga->seqregs[0x07] & CIRRUS_SR7_BPP_32)) {
                        svga->bpp = 32;
                        svga->render = svga_render_32bpp_highres;
                        if (svga->crtc[0x27] < CIRRUS_ID_CLGD5436) {
                            svga->rowoffset *= 2;
                        }
                    } else {
                        svga->bpp = 24;
                        svga->render = svga_render_24bpp_highres;
                    }
                    break;

                case 8:
                    svga->bpp  = 8;
                    svga->map8 = video_8togs;
                    svga->render = svga_render_8bpp_highres;
                    break;

                case 9:
                    svga->bpp  = 8;
                    svga->map8 = video_8to32;
                    svga->render = svga_render_8bpp_highres;
                    break;

                case 0xf:
                    switch (svga->seqregs[0x07] & CIRRUS_SR7_BPP_MASK) {
                        case CIRRUS_SR7_BPP_32:
                            if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5430) {
                                svga->bpp = 32;
                                svga->render = svga_render_32bpp_highres;
                                svga->rowoffset *= 2;
                            }
                            break;

                        case CIRRUS_SR7_BPP_24:
                            svga->bpp = 24;
                            svga->render = svga_render_24bpp_highres;
                            break;

                        case CIRRUS_SR7_BPP_16:
                            if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5428) ||
                                (svga->crtc[0x27] == CIRRUS_ID_CLGD5426)) {
                                svga->bpp = 16;
                                svga->render = svga_render_16bpp_highres;
                            }
                            break;

                        case CIRRUS_SR7_BPP_16_DOUBLEVCLK:
                            svga->bpp = 16;
                            svga->render = svga_render_16bpp_highres;
                            break;

                        case CIRRUS_SR7_BPP_8:
                            svga->bpp = 8;
                            svga->render = svga_render_8bpp_highres;
                            break;

                        default:
                            break;
                    }
                    break;

                default:
                    break;
            }
        } else {
            svga->bpp = 15;
            if (gd54xx->ramdac.ctrl & 0x10)
                svga->render = svga_render_15bpp_mix_highres;
            else
                svga->render = svga_render_15bpp_highres;
        }
    }

    /* The DAC makes a 15 or 16 bpp pixel of two VCLKs in clocking mode 2. Without the
       character clock divided by 2 as well, a character is 4 pixels and not 8. */
    paired = (svga->render == svga_render_15bpp_highres) || (svga->render == svga_render_15bpp_mix_highres) ||
             (svga->render == svga_render_16bpp_highres);
    if (paired && (gd54xx->ramdac.ctrl & 0x20) && gd54xx_is_5422(svga) && !gd54xx_is_5434(svga) &&
        !(svga->seqregs[0x07] & 6)) {
        if (svga->render == svga_render_15bpp_highres)
            svga->render = svga_render_15bpp_lowres;
        else if (svga->render == svga_render_15bpp_mix_highres)
            svga->render = svga_render_15bpp_mix_lowres;
        else
            svga->render = svga_render_16bpp_lowres;
    }

    svga->vram_display_mask = (svga->crtc[0x1b] & 0x02) ? gd54xx->vram_mask : 0x3ffff;

    if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5430)
        svga->htotal += ((svga->crtc[0x1c] >> 3) & 0x07);

    if (!(svga->gdcreg[6] & 0x01) && !(svga->attrregs[0x10] & 0x01)) { /*Text mode*/
        if (svga->seqregs[1] & 8)
            svga->render = svga_render_text_40;
        else
            svga->render = svga_render_text_80;
    } else {
        if (svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) {
            switch (svga->seqregs[0x07] & (gd54xx_is_5434(svga) ? 0xe : 6)) {
                case 2:
                    /* A character is 16 VCLKs. At 8 bpp that is 16 pixels, not 8. */
                    if (gd54xx_is_5422(svga) && !gd54xx_is_5434(svga) && (svga->bpp == 8)) {
                        svga->hdisp <<= 1;
                        svga->dots_per_clock <<= 1;
                    }
                    break;
                case 4:
                    if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) {
                        if (svga->bpp == 24) {
                            if (svga->dispend == 1024) {
                                svga->clock /= 2.0;
                            }
                        }
                    }
                    break;
                case 6:
                    /*
                       Clock-doubled 8 bpp mode, used for pixel rates above ~85 MHz:
                       the sequencer uses the 16-bit data path with the palette DAC in
                       8 bpp mode, VCLK is programmed to half the pixel rate and the DAC
                       unpacks two pixels per VCLK, so each character clock is 16 pixels
                       wide and the CRTC horizontal timings are programmed halved.
                     */
                    if (gd54xx_is_5434(svga) && (svga->bpp == 8)) {
                        svga->render = svga_render_8bpp_highres;
                        svga->hdisp <<= 1;
                        svga->dots_per_clock <<= 1;
                    }
                    break;
                default:
                    break;
            }
        }
    }

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) && (((svga->gdcreg[6] >> 2) & 0x03) != 0x01)) {
        svga->extra_banks[0] = 0;
        svga->extra_banks[1] = 0x8000;
    }
}

static void
gd54xx_hwcursor_draw(svga_t *svga, int displine)
{
    const gd54xx_t *gd54xx = (gd54xx_t *) svga->priv;
    int             comb;
    int             b0;
    int             b1;
    uint8_t         dat[2];
    int             offset  = svga->hwcursor_latch.x - svga->hwcursor_latch.xoff;
    int             pitch   = (svga->hwcursor.cur_xsize == 64) ? 16 : 4;
    uint32_t        bgcol   = gd54xx->extpallook[0x00];
    uint32_t        fgcol   = gd54xx->extpallook[0x0f];
    uint8_t         linedbl = (svga->dispend * 9 / 10 >= svga->hdisp) && !disable_doubling;

    offset <<= linedbl;

    if (svga->interlace && svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += pitch;

    for (int x = 0; x < svga->hwcursor.cur_xsize; x += 8) {
        dat[0] = svga->vram[svga->hwcursor_latch.addr & gd54xx->vram_mask];
        if (svga->hwcursor.cur_xsize == 64)
            dat[1] = svga->vram[(svga->hwcursor_latch.addr + 0x08) & gd54xx->vram_mask];
        else
            dat[1] = svga->vram[(svga->hwcursor_latch.addr + 0x80) & gd54xx->vram_mask];
        for (uint8_t xx = 0; xx < 8; xx++) {
            b0   = (dat[0] >> (7 - xx)) & 1;
            b1   = (dat[1] >> (7 - xx)) & 1;
            comb = (b1 | (b0 << 1));
            if (offset >= svga->hwcursor_latch.x) {
                switch (comb) {
                    case 0:
                        /* The original screen pixel is shown (invisible cursor) */
                        break;
                    case 1:
                        /* The pixel is shown in the cursor background color */
                        (svga->monitor->target_buffer->line[displine])[offset + svga->x_add] = bgcol;
                        break;
                    case 2:
                        /* The pixel is shown as the inverse of the original screen pixel
                           (XOR cursor) */
                        (svga->monitor->target_buffer->line[displine])[offset + svga->x_add] ^= 0xffffff;
                        break;
                    case 3:
                        /* The pixel is shown in the cursor foreground color */
                        (svga->monitor->target_buffer->line[displine])[offset + svga->x_add] = fgcol;
                        break;

                    default:
                        break;
                }
            }

            offset++;
        }
        svga->hwcursor_latch.addr++;
    }

    if (svga->hwcursor.cur_xsize == 64)
        svga->hwcursor_latch.addr += 8;

    if (svga->interlace && !svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += pitch;
}

static void
gd54xx_rop(gd54xx_t *gd54xx, uint8_t *res, uint8_t *dst, const uint8_t *src)
{
    switch (gd54xx->blt.rop) {
        case 0x00:
            *res = 0x00;
            break;
        case 0x05:
            *res = *src & *dst;
            break;
        case 0x06:
            *res = *dst;
            break;
        case 0x09:
            *res = *src & ~*dst;
            break;
        case 0x0b:
            *res = ~*dst;
            break;
        case 0x0d:
            *res = *src;
            break;
        case 0x0e:
            *res = 0xff;
            break;
        case 0x50:
            *res = ~*src & *dst;
            break;
        case 0x59:
            *res = *src ^ *dst;
            break;
        case 0x6d:
            *res = *src | *dst;
            break;
        case 0x90:
            *res = ~(*src | *dst);
            break;
        case 0x95:
            *res = ~(*src ^ *dst);
            break;
        case 0xad:
            *res = *src | ~*dst;
            break;
        case 0xd0:
            *res = ~*src;
            break;
        case 0xd6:
            *res = ~*src | *dst;
            break;
        case 0xda:
            *res = ~(*src & *dst);
            break;

        default:
            break;
    }
}

static uint8_t
gd54xx_get_aperture(gd54xx_t *gd54xx, uint32_t addr)
{
    uint32_t ap = addr >> 22;
    return (uint8_t) (ap & gd54xx->aperture_mask);
}

/*
   The fourth linear aperture (12-16 MB) is the video aperture. What it does
   depends on the chip and the video window configuration:

   GD5446, CR3F[4] = 1 and CR3E[3:1] = 000 (YUV): YUV12 planar assist. Each
   1 MB area of the aperture covers 1 MB of frame buffer and is split into a
   Y plane (0-512K), a V plane (512K-768K) and a U plane (768K-1M). The bytes
   are steered into Y0 Y1 V U pixel pairs (Figure 9-1 of the TRM), which the
   video window then displays in place of CCIR YUYV.

   GD5446, CR3F[4] = 1 and CR3E[3:1] != 000: RGB 2:1 auto-decimation. The high
   word of every dword is dropped and the offset is halved, with CR3F[0]
   standing in for frame buffer A21.

   GD5480, CR63[0] = 1: YUV 4:2:0 assist. The offset is doubled; the first
   2 MB store U into the even bytes, the last 2 MB store V into the odd bytes.

   GD5480, CR3F[4] = 1: RGB auto-decimation, 2:1 as on the GD5446 or 4:1 if
   CR63[1] is set (one pixel in four kept, offset divided by four). YUV 4:2:2
   decimation (CR3F[3] = 1) is not emulated and its writes are dropped.

   With none of these assists enabled, each 1 MB area of the aperture reaches
   the same frame buffer as the other apertures, without byte swapping.

   Returns 1 and the frame buffer address if the byte at linear address addr
   lands somewhere, 0 if it is discarded.
*/
static int
gd54xx_video_aperture_map(gd54xx_t *gd54xx, uint32_t addr, uint32_t *fb_addr)
{
    const svga_t  *svga = &gd54xx->svga;
    const uint8_t  cr3f = svga->crtc[0x3f];
    const uint8_t  fmt  = (svga->crtc[0x3e] >> 1) & 7;
    const uint32_t off  = addr & 0x003fffff;
    uint32_t       fb;

    if (svga->crtc[0x27] == CIRRUS_ID_CLGD5446) {
        if (!(cr3f & 0x10)) {
            /* No assist enabled: a plain, unswapped view of the frame
               buffer, which is what the Windows 9x driver's overlay
               surfaces are written through. */
            *fb_addr = off;
            return 1;
        }

        if (fmt == 0) {
            const uint32_t area = off & 0x000fffff;

            if (area < 0x80000)       /* Y: bytes 0 and 1 of each 4-byte pixel pair */
                fb = ((area & ~1u) << 1) | (area & 1u);
            else if (area < 0xc0000)  /* V: byte 2 */
                fb = ((area - 0x80000) << 2) | 2u;
            else                      /* U: byte 3 */
                fb = ((area - 0xc0000) << 2) | 3u;

            *fb_addr = (off & 0x00300000) | fb;
            return 1;
        }
    } else if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) {
        /* The fourth aperture of the BitBLT range (28-32 MB) is reserved. */
        if (addr & 0x01000000)
            return 0;

        if (svga->crtc[0x63] & 0x01) {
            if (off < 0x200000)
                *fb_addr = off << 1;
            else
                *fb_addr = ((off - 0x200000) << 1) | 1u;
            return 1;
        }

        if (!(cr3f & 0x10)) {
            *fb_addr = off;
            return 1;
        }
        if (cr3f & 0x08)
            return 0;

        if (svga->crtc[0x63] & 0x02) {
            /* 4:1 - keep the low word of every other dword. */
            if (off & 0x06)
                return 0;
            *fb_addr = ((off >> 3) << 1) | (off & 1u);
            return 1;
        }
    } else
        return 0;

    /* 2:1 RGB auto-decimation: keep the low word of every dword. */
    if (off & 0x02)
        return 0;
    fb       = ((off >> 2) << 1) | (off & 1u);
    *fb_addr = (fb & ~0x00200000) | ((uint32_t) (cr3f & 0x01) << 21);
    return 1;
}

static uint8_t
gd54xx_video_aperture_readb(gd54xx_t *gd54xx, uint32_t addr)
{
    uint32_t fb;

    if (!gd54xx_video_aperture_map(gd54xx, addr, &fb))
        return 0xff;

    return svga_read_linear(fb & gd54xx->vram_mask, &gd54xx->svga);
}

static void
gd54xx_video_aperture_writeb(gd54xx_t *gd54xx, uint32_t addr, uint8_t val)
{
    uint32_t fb;

    if (gd54xx_video_aperture_map(gd54xx, addr, &fb))
        svga_write_linear(fb & gd54xx->vram_mask, val, &gd54xx->svga);
}

static uint32_t
gd54xx_mem_sys_pos_adj(gd54xx_t *gd54xx, uint8_t ap, uint32_t pos)
{
    uint32_t ret = pos;

    /*
       Apertures 1 and 2 swap the byte lanes (16-bit and 32-bit swap
       respectively). That is a property of the memory window itself, so it
       applies to the blitter's system source data regardless of the color
       expansion granularity - the Windows 3.1x driver feeds dword granularity
       color expands through aperture 2 and byte granularity ones through
       aperture 1.
    */
    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
        switch (ap) {
            case 1:
                ret ^= 1;
                break;
            case 2:
                ret ^= 3;
                break;
        }
    }

    return ret;
}

static uint8_t
gd54xx_mem_sys_dest_read(gd54xx_t *gd54xx, uint8_t ap)
{
    uint32_t adj_pos = gd54xx_mem_sys_pos_adj(gd54xx, ap, gd54xx->blt.msd_buf_pos);
    uint8_t ret = 0xff;

    if (gd54xx->blt.msd_buf_cnt != 0) {
        ret = gd54xx->blt.msd_buf[adj_pos];

        gd54xx->blt.msd_buf_pos++;
        gd54xx->blt.msd_buf_cnt--;

        if (gd54xx->blt.msd_buf_cnt == 0) {
            if (gd54xx->countminusone == 1) {
                gd54xx->blt.msd_buf_pos = 0;
                if ((gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) &&
                    !(gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_DWORDGRANULARITY))
                    gd54xx_start_blit(0xff, 8, gd54xx, &gd54xx->svga);
                else
                    gd54xx_start_blit(0xffffffff, 32, gd54xx, &gd54xx->svga);
            } else
                gd54xx_reset_blit(gd54xx); /* End of blit, do no more. */
        }
    }

    return ret;
}

/* Blitter timing. A page mode cycle of the display memory is 2 MCLK (CL-GD542X
   TRM, tPC). The rest was measured on a CL-GD5428 with 1 MB on a 32-bit bus:
   moving to another row costs about 10 MCLK, turning a read into a write of the
   same row about 8, and data moves in groups of four dwords. */
#define BLT_PAGE_CYCLE 2
#define BLT_ROW_CHANGE 10
#define BLT_TURNAROUND 8
#define BLT_GROUP      4

/* How much longer the blitter takes because of the display's own fetches. */
static double
gd54xx_blt_contention(gd54xx_t *gd54xx, double mclk)
{
    const svga_t *svga = &gd54xx->svga;
    const double  line = (double) (svga->dispontime + svga->dispofftime) / 4294967296.0 / cpuclock;
    double        used;

    if ((svga->seqregs[1] & 0x20) || (svga->vtotal <= 0) || (line <= 0.0))
        return 1.0;

    /* A page mode cycle for each dword, and a row change for each FIFO fill of
       about 16 dwords. */
    used = (svga->hdisp * ((svga->bpp > 8) ? ((svga->bpp + 7) >> 3) : 1) / 4.0) *
           (BLT_PAGE_CYCLE + (BLT_ROW_CHANGE / 16.0));
    used = (used * svga->dispend) / (svga->vtotal * line * mclk);

    return 1.0 / (1.0 - ((used > 0.75) ? 0.75 : used));
}

static double
gd54xx_blt_mclk(const gd54xx_t *gd54xx)
{
    const int sel = gd54xx->svga.seqregs[0x1f] & 0x3f;

    return (14318184.0 * (sel ? sel : 0x1c)) / 8.0;
}

/* The time of a blit within display memory, in us. */
static double
gd54xx_blt_time(gd54xx_t *gd54xx)
{
    const double mclk   = gd54xx_blt_mclk(gd54xx);
    const int    dwords = (gd54xx->blt.width + 4) >> 2;
    const int    groups = (dwords + BLT_GROUP - 1) / BLT_GROUP;
    int          clocks = dwords * BLT_PAGE_CYCLE; /* writing the destination */

    if (gd54xx->blt.mode & CIRRUS_BLTMODE_PATTERNCOPY)
        clocks += BLT_ROW_CHANGE;
    else if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
        /* A dword of source is 32 pixels. */
        const int sources = ((gd54xx->blt.width / gd54xx->blt.pixel_width) >> 5) + 1;

        clocks += sources * (BLT_PAGE_CYCLE + (2 * BLT_ROW_CHANGE));
    } else
        clocks += (dwords * BLT_PAGE_CYCLE) + (groups * 2 * BLT_ROW_CHANGE);

    switch (gd54xx->blt.rop) {
        case 0x00: /* 0 */
        case 0x0d: /* source */
        case 0x0e: /* 1 */
        case 0xd0: /* inverted source */
            break;
        default: /* the destination is read too */
            clocks += (dwords * BLT_PAGE_CYCLE) + (groups * BLT_TURNAROUND);
            break;
    }

    return ((double) clocks * (gd54xx->blt.height + 1) * gd54xx_blt_contention(gd54xx, mclk) * 1000000.0) / mclk;
}

static void
gd54xx_blt_done(void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;

    gd54xx->blt.status &= ~CIRRUS_BLT_BUSY;
}

/* The CPU cycles of writing a dword of source data to the blitter: that of the
   bus, or that of the blitter drawing the previous one if it takes longer. */
static int
gd54xx_blt_host_cycles(gd54xx_t *gd54xx)
{
    svga_t *svga = &gd54xx->svga;
    int     bus  = video_timing_get(&svga->timing)->write_l;

    if (gd54xx_has_blt_timing(svga) && (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)) {
        const double mclk   = gd54xx_blt_mclk(gd54xx);
        const int    pixels = MIN(32, (gd54xx->blt.width / gd54xx->blt.pixel_width) + 1);
        const int    clocks = (((pixels * gd54xx->blt.pixel_width) >> 2) * BLT_PAGE_CYCLE) +
                              BLT_ROW_CHANGE + BLT_TURNAROUND;
        const int    draw   = (int) ((clocks * gd54xx_blt_contention(gd54xx, mclk) * cpuclock) / mclk);

        if (draw > bus)
            return draw;
    }

    return bus;
}

static void
gd54xx_mem_sys_src_write(gd54xx_t *gd54xx, uint8_t val, uint8_t ap)
{
    uint32_t adj_pos = gd54xx_mem_sys_pos_adj(gd54xx, ap, gd54xx->blt.sys_cnt);

    gd54xx->blt.sys_src32 &= ~(0xff << (adj_pos << 3));
    gd54xx->blt.sys_src32 |= (val << (adj_pos << 3));
    gd54xx->blt.sys_cnt = (gd54xx->blt.sys_cnt + 1) & 3;

    if (gd54xx->blt.sys_cnt == 0) {
        cycles -= gd54xx_blt_host_cycles(gd54xx);

        if ((gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) &&
            !(gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_DWORDGRANULARITY)) {
            for (uint8_t i = 0; i < 32; i += 8)
                gd54xx_start_blit((gd54xx->blt.sys_src32 >> i) & 0xff, 8, gd54xx, &gd54xx->svga);
        } else
            gd54xx_start_blit(gd54xx->blt.sys_src32, 32, gd54xx, &gd54xx->svga);
    }
}

static void
gd54xx_write(uint32_t addr, uint8_t val, void *priv)
{
    svga_t   *svga   = (svga_t *) priv;
    gd54xx_t *gd54xx = (gd54xx_t *) svga->local;

    if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
        !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        gd54xx_mem_sys_src_write(gd54xx, val, 0);
        return;
    }

    xga_write_test(addr, val, svga);

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) && (((svga->gdcreg[6] >> 2) & 0x03) != 0x01)) {
        svga_write(addr, val, svga);
        return;
    }

    addr &= svga->banked_mask;
    addr = (addr & 0x7fff) + svga->extra_banks[(addr >> 15) & 1];

    svga_write_linear(addr, val, svga);
}

static void
gd54xx_writew(uint32_t addr, uint16_t val, void *priv)
{
    svga_t   *svga   = (svga_t *) priv;
    gd54xx_t *gd54xx = (gd54xx_t *) svga->local;

    if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
        !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        gd54xx_write(addr, val, svga);
        gd54xx_write(addr + 1, val >> 8, svga);
        return;
    }

    xga_write_test(addr, val, svga);
    xga_write_test(addr + 1, val >> 8, svga);

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) && (((svga->gdcreg[6] >> 2) & 0x03) != 0x01)) {
        svga_writew(addr, val, svga);
        return;
    }

    addr &= svga->banked_mask;
    addr = (addr & 0x7fff) + svga->extra_banks[(addr >> 15) & 1];

    if (svga->writemode < 4)
        svga_writew_linear(addr, val, svga);
    else {
        svga_write_linear(addr, val, svga);
        svga_write_linear(addr + 1, val >> 8, svga);
    }
}

static void
gd54xx_writel(uint32_t addr, uint32_t val, void *priv)
{
    svga_t   *svga   = (svga_t *) priv;
    gd54xx_t *gd54xx = (gd54xx_t *) svga->local;

    if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
        !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        gd54xx_write(addr, val, svga);
        gd54xx_write(addr + 1, val >> 8, svga);
        gd54xx_write(addr + 2, val >> 16, svga);
        gd54xx_write(addr + 3, val >> 24, svga);
        return;
    }

    xga_write_test(addr, val, svga);
    xga_write_test(addr + 1, val >> 8, svga);
    xga_write_test(addr + 2, val >> 16, svga);
    xga_write_test(addr + 3, val >> 24, svga);

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) && (((svga->gdcreg[6] >> 2) & 0x03) != 0x01)) {
        svga_writel(addr, val, svga);
        return;
    }

    addr &= svga->banked_mask;
    addr = (addr & 0x7fff) + svga->extra_banks[(addr >> 15) & 1];

    if (svga->writemode < 4)
        svga_writel_linear(addr, val, svga);
    else {
        svga_write_linear(addr, val, svga);
        svga_write_linear(addr + 1, val >> 8, svga);
        svga_write_linear(addr + 2, val >> 16, svga);
        svga_write_linear(addr + 3, val >> 24, svga);
    }
}

/* This adds write modes 4 and 5 to SVGA. */
static void
gd54xx_write_modes45(svga_t *svga, uint8_t val, uint32_t addr)
{
    uint32_t i;
    uint32_t j;

    switch (svga->writemode) {
        case 4:
            if (svga->adv_flags & FLAG_ADDR_BY16) {
                addr &= svga->decode_mask;

                for (i = 0; i < 8; i++) {
                    if (val & svga->seqregs[2] & (0x80 >> i)) {
                        svga->vram[addr + (i << 1)]     = svga->gdcreg[1];
                        svga->vram[addr + (i << 1) + 1] = svga->gdcreg[0x11];
                    }
                }
            } else {
                addr <<= 1;
                addr &= svga->decode_mask;

                for (i = 0; i < 8; i++) {
                    if (val & svga->seqregs[2] & (0x80 >> i))
                        svga->vram[addr + i] = svga->gdcreg[1];
                }
            }
            break;

        case 5:
            if (svga->adv_flags & FLAG_ADDR_BY16) {
                addr &= svga->decode_mask;

                for (i = 0; i < 8; i++) {
                    j = (0x80 >> i);
                    if (svga->seqregs[2] & j) {
                        svga->vram[addr + (i << 1)]     = (val & j) ?
                                                              svga->gdcreg[1] : svga->gdcreg[0];
                        svga->vram[addr + (i << 1) + 1] = (val & j) ?
                                                              svga->gdcreg[0x11] : svga->gdcreg[0x10];
                    }
                }
            } else {
                addr <<= 1;
                addr &= svga->decode_mask;

                for (i = 0; i < 8; i++) {
                    j = (0x80 >> i);
                    if (svga->seqregs[2] & j)
                        svga->vram[addr + i] = (val & j) ? svga->gdcreg[1] : svga->gdcreg[0];
                }
            }
            break;

        default:
            break;
    }

    svga->changedvram[addr >> 12] = svga->monitor->mon_changeframecount;
}

static int
gd54xx_aperture2_enabled(gd54xx_t *gd54xx)
{
    const svga_t *svga = &gd54xx->svga;

    if (svga->crtc[0x27] < CIRRUS_ID_CLGD5436)
        return 0;

    if (!(gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND))
        return 0;

    if (!(gd54xx->blt.status & CIRRUS_BLT_APERTURE2))
        return 0;

    return 1;
}

static int
gd54xx_linear_is_mmio(const gd54xx_t *gd54xx, uint32_t addr)
{
    const svga_t *svga = &gd54xx->svga;

    /* With SR17[6] set, the 256-byte MMIO window sits at the top of the
       linear aperture (offset 3FFF00h-3FFFFFh in a 4 MB aperture), not at the
       end of installed VRAM. */
    return ((svga->seqregs[0x17] & CIRRUS_MMIO_ENABLE) &&
            (svga->seqregs[0x17] & CIRRUS_MMIO_USE_PCIADDR) &&
            (gd54xx->linear_mask >= 0xff) &&
            (addr >= (gd54xx->linear_mask - 0xff)));
}

static uint8_t
gd54xx_readb_linear(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx   = (gd54xx_t *) priv;
    svga_t   *svga     = &gd54xx->svga;
    uint32_t  old_addr = addr;

    uint8_t ap = gd54xx_get_aperture(gd54xx, addr);
    addr &= gd54xx->linear_mask; /* the aperture's own width: 4 MB, or 1-2 MB on ISA */

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA))
        return svga_read_linear(addr, svga);

    if (gd54xx_linear_is_mmio(gd54xx, addr))
        return gd543x_mmio_read(addr & 0x000000ff, gd54xx);

    /*
       Do mem sys dest reads here if the blitter is neither paused,
       nor is there a second aperture.
     */
    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        !gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED))
        return gd54xx_mem_sys_dest_read(gd54xx, ap);

    switch (ap) {
        default:
        case 0:
            break;
        case 1:
            /* 0 -> 1, 1 -> 0, 2 -> 3, 3 -> 2 */
            addr ^= 0x00000001;
            break;
        case 2:
            /* 0 -> 3, 1 -> 2, 2 -> 1, 3 -> 0 */
            addr ^= 0x00000003;
            break;
        case 3:
            return gd54xx_video_aperture_readb(gd54xx, old_addr);
    }

    return svga_read_linear(addr, svga);
}

static uint16_t
gd54xx_readw_linear(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx   = (gd54xx_t *) priv;
    svga_t   *svga     = &gd54xx->svga;
    uint32_t  old_addr = addr;

    uint8_t  ap = gd54xx_get_aperture(gd54xx, addr);
    uint16_t temp;

    addr &= gd54xx->linear_mask; /* the aperture's own width: 4 MB, or 1-2 MB on ISA */

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA))
        return svga_readw_linear(addr, svga);

    if (gd54xx_linear_is_mmio(gd54xx, addr)) {
        temp = gd543x_mmio_readw(addr & 0x000000ff, gd54xx);
        return temp;
    }

    /*
       Do mem sys dest reads here if the blitter is neither paused,
       nor is there a second aperture.
     */
    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        !gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        temp = gd54xx_readb_linear(old_addr, priv);
        temp |= gd54xx_readb_linear(old_addr + 1, priv) << 8;
        return temp;
    }

    switch (ap) {
        default:
        case 0:
            return svga_readw_linear(addr, svga);
        case 2:
            /* 0 -> 3, 1 -> 2, 2 -> 1, 3 -> 0 */
            addr ^= 0x00000002;
            fallthrough;
        case 1:
            return bswap16(svga_readw_linear(addr, svga));
        case 3:
            return gd54xx_video_aperture_readb(gd54xx, old_addr) |
                   (gd54xx_video_aperture_readb(gd54xx, old_addr + 1) << 8);
    }
}

static uint32_t
gd54xx_readl_linear(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx   = (gd54xx_t *) priv;
    svga_t   *svga     = &gd54xx->svga;
    uint32_t  old_addr = addr;

    uint8_t  ap = gd54xx_get_aperture(gd54xx, addr);
    uint32_t temp;

    addr &= gd54xx->linear_mask; /* the aperture's own width: 4 MB, or 1-2 MB on ISA */

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA))
        return svga_readl_linear(addr, svga);

    if (gd54xx_linear_is_mmio(gd54xx, addr)) {
        temp = gd543x_mmio_readl(addr & 0x000000ff, gd54xx);
        return temp;
    }

    /*
       Do mem sys dest reads here if the blitter is neither paused,
       nor is there a second aperture.
     */
    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        !gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        temp = gd54xx_readb_linear(old_addr, priv);
        temp |= gd54xx_readb_linear(old_addr + 1, priv) << 8;
        temp |= gd54xx_readb_linear(old_addr + 2, priv) << 16;
        temp |= gd54xx_readb_linear(old_addr + 3, priv) << 24;
        return temp;
    }

    switch (ap) {
        default:
        case 0:
            return svga_readl_linear(addr, svga);
        case 1:
            temp = bswap32(svga_readl_linear(addr, svga));
            temp = ((temp & 0xFFFF0000) >> 16) | ((temp & 0xFFFF) << 16);

            return temp;
        case 2:
            return bswap32(svga_readl_linear(addr, svga));
        case 3:
            return gd54xx_video_aperture_readb(gd54xx, old_addr) |
                   (gd54xx_video_aperture_readb(gd54xx, old_addr + 1) << 8) |
                   (gd54xx_video_aperture_readb(gd54xx, old_addr + 2) << 16) |
                   ((uint32_t) gd54xx_video_aperture_readb(gd54xx, old_addr + 3) << 24);
    }
}

static uint8_t
gd5436_aperture2_readb(UNUSED(uint32_t addr), void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    uint8_t  ap = gd54xx_get_aperture(gd54xx, addr);

    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED))
        return gd54xx_mem_sys_dest_read(gd54xx, ap);

    return 0xff;
}

static uint16_t
gd5436_aperture2_readw(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    uint16_t  ret    = 0xffff;

    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        ret = gd5436_aperture2_readb(addr, priv);
        ret |= gd5436_aperture2_readb(addr + 1, priv) << 8;
        return ret;
    }

    return ret;
}

static uint32_t
gd5436_aperture2_readl(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    uint32_t  ret    = 0xffffffff;

    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        ret = gd5436_aperture2_readb(addr, priv);
        ret |= gd5436_aperture2_readb(addr + 1, priv) << 8;
        ret |= gd5436_aperture2_readb(addr + 2, priv) << 16;
        ret |= gd5436_aperture2_readb(addr + 3, priv) << 24;
        return ret;
    }

    return ret;
}

static void
gd5436_aperture2_writeb(UNUSED(uint32_t addr), uint8_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    uint8_t  ap = gd54xx_get_aperture(gd54xx, addr);

    if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
        gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED))
        gd54xx_mem_sys_src_write(gd54xx, val, ap);
}

static void
gd5436_aperture2_writew(uint32_t addr, uint16_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;

    if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
        gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        gd5436_aperture2_writeb(addr, val, gd54xx);
        gd5436_aperture2_writeb(addr + 1, val >> 8, gd54xx);
    }
}

static void
gd5436_aperture2_writel(uint32_t addr, uint32_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;

    if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
        gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        gd5436_aperture2_writeb(addr, val, gd54xx);
        gd5436_aperture2_writeb(addr + 1, val >> 8, gd54xx);
        gd5436_aperture2_writeb(addr + 2, val >> 16, gd54xx);
        gd5436_aperture2_writeb(addr + 3, val >> 24, gd54xx);
    }
}

#ifdef ENABLE_CL54XX_LOG
/* Linear aperture write trace: logs each run of writes to one 32 KB block of
   one aperture, with the number of bytes written, when the run ends. */
static void
cl54xx_trace_lfb(gd54xx_t *gd54xx, uint8_t ap, uint32_t addr, int size)
{
    static uint32_t run_blk = 0xffffffff;
    static uint32_t run_first;
    static uint32_t run_bytes;
    const uint32_t  blk = ((uint32_t) ap << 28) | ((addr & 0x00ffffff) >> 15);

    if (blk != run_blk) {
        if (run_blk != 0xffffffff)
            cl54xx_log("CL54xx: LFB ap=%u %06X.. %u bytes (cr3e=%02X cr3f=%02X sr7=%02X)\n",
                       run_blk >> 28, run_first, run_bytes,
                       gd54xx->svga.crtc[0x3e], gd54xx->svga.crtc[0x3f], gd54xx->svga.seqregs[7]);
        run_blk   = blk;
        run_first = addr & 0x00ffffff;
        run_bytes = 0;
    }
    run_bytes += size;
}
#else
#    define cl54xx_trace_lfb(gd54xx, ap, addr, size)
#endif

static void
gd54xx_writeb_linear(uint32_t addr, uint8_t val, void *priv)
{
    gd54xx_t *gd54xx   = (gd54xx_t *) priv;
    svga_t   *svga     = &gd54xx->svga;
    uint32_t  old_addr = addr;

    uint8_t ap         = gd54xx_get_aperture(gd54xx, addr);

    cl54xx_trace_lfb(gd54xx, ap, addr, 1);

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA)) {
        svga_write_linear(addr, val, svga);
        return;
    }

    addr &= gd54xx->linear_mask; /* the aperture's own width: 4 MB, or 1-2 MB on ISA */

    if (gd54xx_linear_is_mmio(gd54xx, addr)) {
        gd543x_mmio_write(addr & 0x000000ff, val, gd54xx);
        return;
    }

    /*
       Do mem sys src writes here if the blitter is neither paused,
       nor is there a second aperture.
     */
    if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
        !gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        gd54xx_mem_sys_src_write(gd54xx, val, ap);
        return;
    }

    switch (ap) {
        default:
        case 0:
            break;
        case 1:
            /* 0 -> 1, 1 -> 0, 2 -> 3, 3 -> 2 */
            addr ^= 0x00000001;
            break;
        case 2:
            /* 0 -> 3, 1 -> 2, 2 -> 1, 3 -> 0 */
            addr ^= 0x00000003;
            break;
        case 3:
            gd54xx_video_aperture_writeb(gd54xx, old_addr, val);
            return;
    }

    svga_write_linear(addr, val, svga);
}

static void
gd54xx_writew_linear(uint32_t addr, uint16_t val, void *priv)
{
    gd54xx_t *gd54xx   = (gd54xx_t *) priv;
    svga_t   *svga     = &gd54xx->svga;
    uint32_t  old_addr = addr;
    uint8_t ap         = gd54xx_get_aperture(gd54xx, addr);

    cl54xx_trace_lfb(gd54xx, ap, addr, 2);

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA)) {
        svga_writew_linear(addr, val, svga);
        return;
    }

    addr &= gd54xx->linear_mask; /* the aperture's own width: 4 MB, or 1-2 MB on ISA */

    if (gd54xx_linear_is_mmio(gd54xx, addr)) {
        gd543x_mmio_writew(addr & 0x000000ff, val, gd54xx);
        return;
    }

    /*
       Do mem sys src writes here if the blitter is neither paused,
       nor is there a second aperture.
     */
    if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
        !gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        gd54xx_writeb_linear(old_addr, val, gd54xx);
        gd54xx_writeb_linear(old_addr + 1, val >> 8, gd54xx);
        return;
    }

    if (ap == 3) {
        gd54xx_video_aperture_writeb(gd54xx, old_addr, val & 0xff);
        gd54xx_video_aperture_writeb(gd54xx, old_addr + 1, val >> 8);
        return;
    }

    if (svga->writemode < 4) {
        switch (ap) {
            default:
            case 0:
                svga_writew_linear(addr, val, svga);
                return;
            case 2:
                addr ^= 0x00000002;
            case 1:
                svga_writew_linear(addr, bswap16(val), svga);
                return;
            case 3:
                return;
        }
    } else {
        int cycles_lcl = cycles - video_timing_get(&svga->timing)->write_w;
        switch (ap) {
            default:
            case 0:
                svga_write_linear(addr, val & 0xff, svga);
                svga_write_linear(addr + 1, val >> 8, svga);
                cycles = cycles_lcl;
                return;
            case 2:
                addr ^= 0x00000002;
                fallthrough;
            case 1:
                svga_write_linear(addr + 1, val & 0xff, svga);
                svga_write_linear(addr, val >> 8, svga);
                cycles = cycles_lcl;
                return;
            case 3:
                return;
        }
    }
}

static void
gd54xx_writel_linear(uint32_t addr, uint32_t val, void *priv)
{
    gd54xx_t *gd54xx   = (gd54xx_t *) priv;
    svga_t   *svga     = &gd54xx->svga;
    uint32_t  old_addr = addr;
    uint8_t ap         = gd54xx_get_aperture(gd54xx, addr);

    cl54xx_trace_lfb(gd54xx, ap, addr, 4);

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA)) {
        svga_writel_linear(addr, val, svga);
        return;
    }

    addr &= gd54xx->linear_mask; /* the aperture's own width: 4 MB, or 1-2 MB on ISA */

    if (gd54xx_linear_is_mmio(gd54xx, addr)) {
        gd543x_mmio_writel(addr & 0x000000ff, val, gd54xx);
        return;
    }

    /*
       Do mem sys src writes here if the blitter is neither paused,
       nor is there a second aperture.
     */
    if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
        !gd54xx_aperture2_enabled(gd54xx) && !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        gd54xx_writeb_linear(old_addr, val, gd54xx);
        gd54xx_writeb_linear(old_addr + 1, val >> 8, gd54xx);
        gd54xx_writeb_linear(old_addr + 2, val >> 16, gd54xx);
        gd54xx_writeb_linear(old_addr + 3, val >> 24, gd54xx);
        return;
    }

    if (ap == 3) {
        gd54xx_video_aperture_writeb(gd54xx, old_addr, val & 0xff);
        gd54xx_video_aperture_writeb(gd54xx, old_addr + 1, (val >> 8) & 0xff);
        gd54xx_video_aperture_writeb(gd54xx, old_addr + 2, (val >> 16) & 0xff);
        gd54xx_video_aperture_writeb(gd54xx, old_addr + 3, val >> 24);
        return;
    }

    if (svga->writemode < 4) {
        switch (ap) {
            default:
            case 0:
                svga_writel_linear(addr, val, svga);
                return;
            case 1:
                val = bswap32(val);
                val = ((val & 0xFFFF0000) >> 16) | ((val & 0xFFFF) << 16);
                svga_writel_linear(addr, val, svga);
                return;
            case 2:
                svga_writel_linear(addr, bswap32(val), svga);
                return;
            case 3:
                return;
        }
    } else {
        int cycles_lcl = cycles - video_timing_get(&svga->timing)->write_l;
        switch (ap) {
            default:
            case 0:
                svga_write_linear(addr, val & 0xff, svga);
                svga_write_linear(addr + 1, val >> 8, svga);
                svga_write_linear(addr + 2, val >> 16, svga);
                svga_write_linear(addr + 3, val >> 24, svga);
                cycles = cycles_lcl;
                return;
            case 1:
                svga_write_linear(addr + 1, val & 0xff, svga);
                svga_write_linear(addr, val >> 8, svga);
                svga_write_linear(addr + 3, val >> 16, svga);
                svga_write_linear(addr + 2, val >> 24, svga);
                cycles = cycles_lcl;
                return;
            case 2:
                svga_write_linear(addr + 3, val & 0xff, svga);
                svga_write_linear(addr + 2, val >> 8, svga);
                svga_write_linear(addr + 1, val >> 16, svga);
                svga_write_linear(addr, val >> 24, svga);
                cycles = cycles_lcl;
                return;
            case 3:
                return;
        }
    }
}

static uint8_t
gd54xx_read(uint32_t addr, void *priv)
{
    svga_t   *svga   = (svga_t *) priv;
    gd54xx_t *gd54xx = (gd54xx_t *) svga->local;

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) && (((svga->gdcreg[6] >> 2) & 0x03) != 0x01))
        return svga_read(addr, svga);

    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        !(gd54xx->blt.status & CIRRUS_BLT_PAUSED))
        return gd54xx_mem_sys_dest_read(gd54xx, 0);

    (void) xga_read_test(addr, svga);

    addr &= svga->banked_mask;
    addr = (addr & 0x7fff) + svga->extra_banks[(addr >> 15) & 1];
    return svga_read_linear(addr, svga);
}

/* For the memory viewer: the byte gd54xx_read() returns, without its side
   effects; none while the processor would read the blitter's results. */
static uint8_t *
gd54xx_debug_ptr(uint32_t addr, int write, void *priv)
{
    svga_t         *svga   = (svga_t *) priv;
    const gd54xx_t *gd54xx = (gd54xx_t *) svga->local;

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) && (((svga->gdcreg[6] >> 2) & 0x03) != 0x01))
        return svga_debug_ptr_common(addr, 0, write, svga);

    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        !(gd54xx->blt.status & CIRRUS_BLT_PAUSED))
        return NULL;

    addr &= svga->banked_mask;
    addr = (addr & 0x7fff) + svga->extra_banks[(addr >> 15) & 1];
    return svga_debug_ptr_common(addr, 1, write, svga);
}

static uint16_t
gd54xx_readw(uint32_t addr, void *priv)
{
    svga_t   *svga   = (svga_t *) priv;
    gd54xx_t *gd54xx = (gd54xx_t *) svga->local;
    uint16_t  ret;

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) && (((svga->gdcreg[6] >> 2) & 0x03) != 0x01))
        return svga_readw(addr, svga);

    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        ret = gd54xx_read(addr, svga);
        ret |= gd54xx_read(addr + 1, svga) << 8;
        return ret;
    }

    (void) xga_read_test(addr, svga);
    (void) xga_read_test(addr + 1, svga);

    addr &= svga->banked_mask;
    addr = (addr & 0x7fff) + svga->extra_banks[(addr >> 15) & 1];
    return svga_readw_linear(addr, svga);
}

static uint32_t
gd54xx_readl(uint32_t addr, void *priv)
{
    svga_t   *svga   = (svga_t *) priv;
    gd54xx_t *gd54xx = (gd54xx_t *) svga->local;
    uint32_t  ret;

    if (!(svga->seqregs[0x07] & CIRRUS_SR7_BPP_SVGA) && (((svga->gdcreg[6] >> 2) & 0x03) != 0x01))
        return svga_readl(addr, svga);

    if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
        !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        ret = gd54xx_read(addr, svga);
        ret |= gd54xx_read(addr + 1, svga) << 8;
        ret |= gd54xx_read(addr + 2, svga) << 16;
        ret |= gd54xx_read(addr + 3, svga) << 24;
        return ret;
    }

    (void) xga_read_test(addr, svga);
    (void) xga_read_test(addr + 1, svga);
    (void) xga_read_test(addr + 2, svga);
    (void) xga_read_test(addr + 3, svga);

    addr &= svga->banked_mask;
    addr = (addr & 0x7fff) + svga->extra_banks[(addr >> 15) & 1];
    return svga_readl_linear(addr, svga);
}

static void
gd54xx_command_list_blit(gd54xx_t *gd54xx, svga_t *svga)
{
    gd54xx->blt.width = gd54xx->blt.cmd_list_dword[0] & 0x1fff;
    gd54xx->blt.height = (gd54xx->blt.cmd_list_dword[0] >> 16) & 0x07ff;

    gd54xx->blt.dst_start_x = gd54xx->blt.cmd_list_dword[1] & 0xffff;
    gd54xx->blt.dst_start_y = (gd54xx->blt.cmd_list_dword[1] >> 16) & 0xffff;

    if (!(gd54xx->blt.cmd_list_dword[0] & (1 << 30)))
        gd54xx->blt.src_addr = gd54xx->blt.cmd_list_dword[2] & 0x3fffff;

    switch ((gd54xx->blt.cmd_list_dword[0] >> 28) & 0x03) {
        case 0x00:
            gd54xx->blt.dst_pitch = gd54xx->blt.cmd_list_dword[3] & 0x1fff;
            gd54xx->blt.src_pitch = (gd54xx->blt.cmd_list_dword[3] >> 16) & 0x1fff;
            break;
        case 0x01:
            gd54xx->blt.mode = gd54xx->blt.cmd_list_dword[3] & 0xff;
            gd543x_recalc_mapping(gd54xx);

            gd54xx->blt.rop = (gd54xx->blt.cmd_list_dword[3] >> 16) & 0xff;
            gd54xx->blt.modeext = (gd54xx->blt.cmd_list_dword[3] >> 24) & 0xff;
            break;

        default:
            break;
    }
}

static void
gd54xx_last_command_params(gd54xx_t *gd54xx, svga_t *svga)
{
    //pclog("WidthLast=%d, HeightLast=%d, CurrentWidth=%d, CurrentHeight=%d, ModeExtLast=%02x, CurrentModeExt=%02x.\n", gd54xx->blt.width_backup, gd54xx->blt.height_backup, gd54xx->blt.width, gd54xx->blt.height, gd54xx->blt.modeext_backup, gd54xx->blt.modeext);
    gd54xx->blt.width = gd54xx->blt.width_backup;
    gd54xx->blt.height = gd54xx->blt.height_backup;

    gd54xx->blt.src_addr = gd54xx->blt.src_addr_last;

    gd54xx->blt.dst_pitch = gd54xx->blt.dst_pitch_backup;
    gd54xx->blt.src_pitch = gd54xx->blt.src_pitch_backup;

    gd54xx->blt.mode = gd54xx->blt.mode_backup;
    gd543x_recalc_mapping(gd54xx);

    gd54xx->blt.rop = gd54xx->blt.rop_backup;
    gd54xx->blt.modeext = gd54xx->blt.modeext_backup;
}

static int
gd543x_do_mmio(svga_t *svga, uint32_t addr)
{
    if (svga->seqregs[0x17] & CIRRUS_MMIO_USE_PCIADDR)
        return 1;
    else
        return ((addr & ~0xff) == 0xb8000);
}

static void
gd543x_mmio_write(uint32_t addr, uint8_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;
    uint8_t   old;

    if (gd543x_do_mmio(svga, addr)) {
        switch (addr & 0xff) {
            case 0x00:
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.bg_col = (gd54xx->blt.bg_col & 0xffffff00) | val;
                else
                    gd54xx->blt.bg_col = (gd54xx->blt.bg_col & 0xff00) | val;
                break;
            case 0x01:
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.bg_col = (gd54xx->blt.bg_col & 0xffff00ff) | (val << 8);
                else
                    gd54xx->blt.bg_col = (gd54xx->blt.bg_col & 0x00ff) | (val << 8);
                break;
            case 0x02:
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.bg_col = (gd54xx->blt.bg_col & 0xff00ffff) | (val << 16);
                break;
            case 0x03:
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.bg_col = (gd54xx->blt.bg_col & 0x00ffffff) | (val << 24);
                break;

            case 0x04:
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.fg_col = (gd54xx->blt.fg_col & 0xffffff00) | val;
                else
                    gd54xx->blt.fg_col = (gd54xx->blt.fg_col & 0xff00) | val;
                break;
            case 0x05:
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.fg_col = (gd54xx->blt.fg_col & 0xffff00ff) | (val << 8);
                else
                    gd54xx->blt.fg_col = (gd54xx->blt.fg_col & 0x00ff) | (val << 8);
                break;
            case 0x06:
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.fg_col = (gd54xx->blt.fg_col & 0xff00ffff) | (val << 16);
                break;
            case 0x07:
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.fg_col = (gd54xx->blt.fg_col & 0x00ffffff) | (val << 24);
                break;

            case 0x08:
                gd54xx->blt.width = (gd54xx->blt.width & 0xff00) | val;
                break;
            case 0x09:
                gd54xx->blt.width = (gd54xx->blt.width & 0x00ff) | (val << 8);
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.width &= 0x1fff;
                else
                    gd54xx->blt.width &= 0x07ff;

                gd54xx->blt.width_backup = gd54xx->blt.width;
                break;
            case 0x0a:
                gd54xx->blt.height = (gd54xx->blt.height & 0xff00) | val;
                break;
            case 0x0b:
                gd54xx->blt.height = (gd54xx->blt.height & 0x00ff) | (val << 8);
                if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5436)
                    gd54xx->blt.height &= 0x07ff;
                else
                    gd54xx->blt.height &= 0x03ff;

                gd54xx->blt.height_backup = gd54xx->blt.height;
                break;
            case 0x0c:
                gd54xx->blt.dst_pitch = (gd54xx->blt.dst_pitch & 0xff00) | val;
                break;
            case 0x0d:
                gd54xx->blt.dst_pitch = (gd54xx->blt.dst_pitch & 0x00ff) | (val << 8);
                gd54xx->blt.dst_pitch &= 0x1fff;

                gd54xx->blt.dst_pitch_backup = gd54xx->blt.dst_pitch;
                break;
            case 0x0e:
                gd54xx->blt.src_pitch = (gd54xx->blt.src_pitch & 0xff00) | val;
                break;
            case 0x0f:
                gd54xx->blt.src_pitch = (gd54xx->blt.src_pitch & 0x00ff) | (val << 8);
                gd54xx->blt.src_pitch &= 0x1fff;

                gd54xx->blt.src_pitch_backup = gd54xx->blt.src_pitch;
                break;

            case 0x10:
                gd54xx->blt.dst_addr = (gd54xx->blt.dst_addr & 0xffff00) | val;
                break;
            case 0x11:
                gd54xx->blt.dst_addr = (gd54xx->blt.dst_addr & 0xff00ff) | (val << 8);
                break;
            case 0x12:
                gd54xx->blt.dst_addr = (gd54xx->blt.dst_addr & 0x00ffff) | (val << 16);
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.dst_addr &= 0x3fffff;
                else
                    gd54xx->blt.dst_addr &= 0x1fffff;

                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) {
                    if (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_COMMAND_LIST) {
                        gd54xx->blt.cmd_list = 0x3c0000;
                        gd54xx->blt.cmd_list |= (((val >> 6) & 0x03) << 8);
                    }
                }
                if ((svga->crtc[0x27] >= CIRRUS_ID_CLGD5436) &&
                    (gd54xx->blt.status & CIRRUS_BLT_AUTOSTART) &&
                    !(gd54xx->blt.status & CIRRUS_BLT_BUSY)) {
                    if (!(gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_XY_POSITION_SPEC)) {
                        gd54xx->blt.status |= CIRRUS_BLT_BUSY;
                        //pclog("Normal AutoStart.\n");
                        gd54xx_start_blit(0, 0xffffffff, gd54xx, svga);
                    }
                }
                break;
            case 0x13:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) {
                    if (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_COMMAND_LIST) {
                        gd54xx->blt.cmd_list |= (val << 10);
                        gd54xx->blt.cmd_list &= 0x3fff00;
                        gd54xx->blt.cmd_list_backup = gd54xx->blt.cmd_list;

                        uint8_t *vram = svga->vram;

                        gd54xx->blt.cmd_list_dword[0] = *(uint32_t *)&vram[gd54xx->blt.cmd_list_backup & gd54xx->vram_mask];
                        gd54xx->blt.cmd_list_dword[1] = *(uint32_t *)&vram[(gd54xx->blt.cmd_list_backup + 4) & gd54xx->vram_mask];
                        gd54xx->blt.cmd_list_dword[2] = *(uint32_t *)&vram[(gd54xx->blt.cmd_list_backup + 8) & gd54xx->vram_mask];
                        gd54xx->blt.cmd_list_dword[3] = *(uint32_t *)&vram[(gd54xx->blt.cmd_list_backup + 12) & gd54xx->vram_mask];
                        gd54xx->blt.blit_list_continue = !(gd54xx->blt.cmd_list_dword[0] & (1 << 31));

                        //pclog("Initial PatternX=%d.\n", gd54xx->blt.pattern_x);
                        gd54xx_command_list_blit(gd54xx, svga);
                        gd54xx_start_blit(0, -1, gd54xx, svga);
                        //pclog("Current PatternX=%d.\n", gd54xx->blt.pattern_x);

                        //pclog("CMDList=%08x, val=%02x, autostart=%02x, dword0=%08x.\n", gd54xx->blt.cmd_list_backup, val, gd54xx->blt.status & CIRRUS_BLT_AUTOSTART, gd54xx->blt.cmd_list_dword[0]);
                        //pclog(".\n");
                    }
                }
                break;

            case 0x14:
                gd54xx->blt.src_addr = (gd54xx->blt.src_addr & 0xffff00) | val;
                break;
            case 0x15:
                gd54xx->blt.src_addr = (gd54xx->blt.src_addr & 0xff00ff) | (val << 8);
                break;
            case 0x16:
                gd54xx->blt.src_addr = (gd54xx->blt.src_addr & 0x00ffff) | (val << 16);
                if (gd54xx_is_5434(svga))
                    gd54xx->blt.src_addr &= 0x3fffff;
                else
                    gd54xx->blt.src_addr &= 0x1fffff;

                gd54xx->blt.src_addr_last = gd54xx->blt.src_addr;
                break;

            case 0x17:
                gd54xx->blt.mask = val;
                break;
            case 0x18:
                gd54xx->blt.mode = val;
                gd543x_recalc_mapping(gd54xx);
                gd54xx->blt.mode_backup = gd54xx->blt.mode;
                break;

            case 0x1a:
                gd54xx->blt.rop = val;
                gd54xx->blt.rop_backup = gd54xx->blt.rop;
                break;

            case 0x1b:
                if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5436) {
                    gd54xx->blt.modeext = val;
                    if (!(gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_COMMAND_LIST)) {
                        gd54xx->blt.cmd_list_dword[0] = 0x00000000;
                        gd54xx->blt.cmd_list_dword[1] = 0x00000000;
                        gd54xx->blt.cmd_list_dword[2] = 0x00000000;
                        gd54xx->blt.cmd_list_dword[3] = 0x00000000;
                    }
                    gd54xx->blt.modeext_backup = gd54xx->blt.modeext;
                }
                break;

            case 0x1c:
                gd54xx->blt.trans_col = (gd54xx->blt.trans_col & 0xff00) | val;
                break;
            case 0x1d:
                gd54xx->blt.trans_col = (gd54xx->blt.trans_col & 0x00ff) | (val << 8);
                break;

            case 0x20:
                gd54xx->blt.trans_mask = (gd54xx->blt.trans_mask & 0xff00) | val;
                break;
            case 0x21:
                gd54xx->blt.trans_mask = (gd54xx->blt.trans_mask & 0x00ff) | (val << 8);
                break;

            case 0x28:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.dst_start_x = (gd54xx->blt.dst_start_x & 0xff00) | val;
                break;
            case 0x29:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.dst_start_x = (gd54xx->blt.dst_start_x & 0x00ff) | (val << 8);
                break;

            case 0x2a:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.dst_start_y = (gd54xx->blt.dst_start_y & 0xff00) | val;
                break;
            case 0x2b:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) {
                    gd54xx->blt.dst_start_y = (gd54xx->blt.dst_start_y & 0x00ff) | (val << 8);

                    if ((gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_XY_POSITION_SPEC) &&
                        (gd54xx->blt.status & CIRRUS_BLT_AUTOSTART) &&
                        !(gd54xx->blt.status & CIRRUS_BLT_BUSY)) {
                        //pclog("DEST XY Start dword0=%08x, modeext=%02x.\n", gd54xx->blt.cmd_list_dword[0], gd54xx->blt.modeext);
                        gd54xx->blt.status |= CIRRUS_BLT_BUSY;
                        if (!gd54xx->blt.blit_list_continue)
                            gd54xx_last_command_params(gd54xx, svga);

                        gd54xx_start_blit(0, -1, gd54xx, svga);
                        //pclog(".\n");
                    }
                }
                break;

            case 0x2c:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.src_start_x = (gd54xx->blt.src_start_x & 0xff00) | val;
                break;
            case 0x2d:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.src_start_x = (gd54xx->blt.src_start_x & 0x00ff) | (val << 8);
                break;

            case 0x2e:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.src_start_y = (gd54xx->blt.src_start_y & 0xff00) | val;
                break;
            case 0x2f:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.src_start_y = (gd54xx->blt.src_start_y & 0x00ff) | (val << 8);
                break;

            case 0x30:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.clip_start_x = (gd54xx->blt.clip_start_x & 0xff00) | val;
                break;
            case 0x31:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.clip_start_x = (gd54xx->blt.clip_start_x & 0x00ff) | (val << 8);
                break;

            case 0x32:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.clip_start_y = (gd54xx->blt.clip_start_y & 0xff00) | val;
                break;
            case 0x33:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.clip_start_y = (gd54xx->blt.clip_start_y & 0x00ff) | (val << 8);
                break;

            case 0x34:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.clip_end_x = (gd54xx->blt.clip_end_x & 0xff00) | val;
                break;
            case 0x35:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.clip_end_x = (gd54xx->blt.clip_end_x & 0x00ff) | (val << 8);
                break;

            case 0x36:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.clip_end_y = (gd54xx->blt.clip_end_y & 0xff00) | val;
                break;
            case 0x37:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    gd54xx->blt.clip_end_y = (gd54xx->blt.clip_end_y & 0x00ff) | (val << 8);
                break;

            case 0x40:
                old                = gd54xx->blt.status;
                /* The progress bit is read-only. */
                gd54xx->blt.status = val & ~CIRRUS_BLT_PROGRESS;
                if (timer_is_on(&gd54xx->blt_timer))
                    gd54xx->blt.status |= CIRRUS_BLT_BUSY;
                gd543x_recalc_mapping(gd54xx);
                if (!(old & CIRRUS_BLT_RESET) && (gd54xx->blt.status & CIRRUS_BLT_RESET)) {
                    timer_disable(&gd54xx->blt_timer);
                    gd54xx_reset_blit(gd54xx);
                } else if (!(old & CIRRUS_BLT_START) && (gd54xx->blt.status & CIRRUS_BLT_START)) {
                    gd54xx->blt.status |= CIRRUS_BLT_BUSY;
                    gd54xx_start_blit(0, 0xffffffff, gd54xx, svga);
                    /* The blit is drawn at once, but stays busy for as long as it takes. */
                    if (gd54xx_has_blt_timing(svga) &&
                        !(gd54xx->blt.mode & (CIRRUS_BLTMODE_MEMSYSSRC | CIRRUS_BLTMODE_MEMSYSDEST))) {
                        double left = timer_is_on(&gd54xx->blt_timer) ? timer_get_remaining_us(&gd54xx->blt_timer) : 0.0;

                        gd54xx->blt.status |= CIRRUS_BLT_BUSY;
                        timer_on_auto(&gd54xx->blt_timer, left + gd54xx_blt_time(gd54xx));
                    }
                }
                break;

            default:
                break;
        }
    } else if (gd54xx->mmio_vram_overlap)
        gd54xx_write(addr, val, svga);
}

static void
gd543x_mmio_writeb(uint32_t addr, uint8_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;

    if (!gd543x_do_mmio(svga, addr) && !gd54xx->blt.ms_is_dest && gd54xx->countminusone &&
        !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        gd54xx_mem_sys_src_write(gd54xx, val, 0);
        return;
    }

    gd543x_mmio_write(addr, val, priv);
}

static void
gd543x_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;

    if (gd543x_do_mmio(svga, addr)) {
        gd543x_mmio_write(addr, val & 0xff, gd54xx);
        gd543x_mmio_write(addr + 1, val >> 8, gd54xx);
    } else if (gd54xx->mmio_vram_overlap) {
        if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
            !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
            gd543x_mmio_write(addr, val & 0xff, gd54xx);
            gd543x_mmio_write(addr + 1, val >> 8, gd54xx);
        } else {
            gd54xx_write(addr, val, svga);
            gd54xx_write(addr + 1, val >> 8, svga);
        }
    }
}

static void
gd543x_mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;

    if (gd543x_do_mmio(svga, addr)) {
        gd543x_mmio_write(addr, val & 0xff, gd54xx);
        gd543x_mmio_write(addr + 1, val >> 8, gd54xx);
        gd543x_mmio_write(addr + 2, val >> 16, gd54xx);
        gd543x_mmio_write(addr + 3, val >> 24, gd54xx);
    } else if (gd54xx->mmio_vram_overlap) {
        if (gd54xx->countminusone && !gd54xx->blt.ms_is_dest &&
            !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
            gd543x_mmio_write(addr, val & 0xff, gd54xx);
            gd543x_mmio_write(addr + 1, val >> 8, gd54xx);
            gd543x_mmio_write(addr + 2, val >> 16, gd54xx);
            gd543x_mmio_write(addr + 3, val >> 24, gd54xx);
        } else {
            gd54xx_write(addr, val, svga);
            gd54xx_write(addr + 1, val >> 8, svga);
            gd54xx_write(addr + 2, val >> 16, svga);
            gd54xx_write(addr + 3, val >> 24, svga);
        }
    }
}

static uint8_t
gd543x_mmio_read(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;
    uint8_t   ret    = 0xff;

    if (gd543x_do_mmio(svga, addr)) {
        switch (addr & 0xff) {
            case 0x00:
                ret = gd54xx->blt.bg_col & 0xff;
                break;
            case 0x01:
                ret = (gd54xx->blt.bg_col >> 8) & 0xff;
                break;
            case 0x02:
                if (gd54xx_is_5434(svga))
                    ret = (gd54xx->blt.bg_col >> 16) & 0xff;
                break;
            case 0x03:
                if (gd54xx_is_5434(svga))
                    ret = (gd54xx->blt.bg_col >> 24) & 0xff;
                break;

            case 0x04:
                ret = gd54xx->blt.fg_col & 0xff;
                break;
            case 0x05:
                ret = (gd54xx->blt.fg_col >> 8) & 0xff;
                break;
            case 0x06:
                if (gd54xx_is_5434(svga))
                    ret = (gd54xx->blt.fg_col >> 16) & 0xff;
                break;
            case 0x07:
                if (gd54xx_is_5434(svga))
                    ret = (gd54xx->blt.fg_col >> 24) & 0xff;
                break;

            case 0x08:
                ret = gd54xx->blt.width & 0xff;
                break;
            case 0x09:
                if (gd54xx_is_5434(svga))
                    ret = (gd54xx->blt.width >> 8) & 0x1f;
                else
                    ret = (gd54xx->blt.width >> 8) & 0x07;
                break;
            case 0x0a:
                ret = gd54xx->blt.height & 0xff;
                break;
            case 0x0b:
                if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5436)
                    ret = (gd54xx->blt.height >> 8) & 0x07;
                else
                    ret = (gd54xx->blt.height >> 8) & 0x03;
                break;
            case 0x0c:
                ret = gd54xx->blt.dst_pitch & 0xff;
                break;
            case 0x0d:
                ret = (gd54xx->blt.dst_pitch >> 8) & 0x1f;
                break;
            case 0x0e:
                ret = gd54xx->blt.src_pitch & 0xff;
                break;
            case 0x0f:
                ret = (gd54xx->blt.src_pitch >> 8) & 0x1f;
                break;

            case 0x10:
                ret = gd54xx->blt.dst_addr & 0xff;
                break;
            case 0x11:
                ret = (gd54xx->blt.dst_addr >> 8) & 0xff;
                break;
            case 0x12:
                if (gd54xx_is_5434(svga))
                    ret = (gd54xx->blt.dst_addr >> 16) & 0x3f;
                else
                    ret = (gd54xx->blt.dst_addr >> 16) & 0x1f;

                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret |= (((gd54xx->blt.cmd_list >> 8) & 0x03) << 6);
                break;
            case 0x13:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = (gd54xx->blt.cmd_list >> 10) & 0xff;
                break;

            case 0x14:
                ret = gd54xx->blt.src_addr & 0xff;
                break;
            case 0x15:
                ret = (gd54xx->blt.src_addr >> 8) & 0xff;
                break;
            case 0x16:
                if (gd54xx_is_5434(svga))
                    ret = (gd54xx->blt.src_addr >> 16) & 0x3f;
                else
                    ret = (gd54xx->blt.src_addr >> 16) & 0x1f;
                break;

            case 0x17:
                ret = gd54xx->blt.mask;
                break;
            case 0x18:
                ret = gd54xx->blt.mode;
                break;

            case 0x1a:
                ret = gd54xx->blt.rop;
                break;

            case 0x1b:
                if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5436)
                    ret = gd54xx->blt.modeext;
                break;

            case 0x1c:
                ret = gd54xx->blt.trans_col & 0xff;
                break;
            case 0x1d:
                ret = (gd54xx->blt.trans_col >> 8) & 0xff;
                break;

            case 0x20:
                ret = gd54xx->blt.trans_mask & 0xff;
                break;
            case 0x21:
                ret = (gd54xx->blt.trans_mask >> 8) & 0xff;
                break;

            case 0x28:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = gd54xx->blt.dst_start_x & 0xff;
                break;
            case 0x29:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = (gd54xx->blt.dst_start_x >> 8) & 0xff;
                break;

            case 0x2a:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = gd54xx->blt.dst_start_y & 0xff;
                break;
            case 0x2b:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = (gd54xx->blt.dst_start_y >> 8) & 0xff;
                break;

            case 0x2c:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = gd54xx->blt.src_start_x & 0xff;
                break;
            case 0x2d:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = (gd54xx->blt.src_start_x >> 8) & 0xff;
                break;

            case 0x2e:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = gd54xx->blt.src_start_y & 0xff;
                break;
            case 0x2f:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = (gd54xx->blt.src_start_y >> 8) & 0xff;
                break;

            case 0x30:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = gd54xx->blt.clip_start_x & 0xff;
                break;
            case 0x31:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = (gd54xx->blt.clip_start_x >> 8) & 0xff;
                break;

            case 0x32:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = gd54xx->blt.clip_start_y & 0xff;
                break;
            case 0x33:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = (gd54xx->blt.clip_start_y >> 8) & 0xff;
                break;

            case 0x34:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = gd54xx->blt.clip_end_x & 0xff;
                break;
            case 0x35:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = (gd54xx->blt.clip_end_x >> 8) & 0xff;
                break;

            case 0x36:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = gd54xx->blt.clip_end_y & 0xff;
                break;
            case 0x37:
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret = (gd54xx->blt.clip_end_y >> 8) & 0xff;
                break;

            case 0x40:
                ret = gd54xx->blt.status;
                break;

            default:
                break;
        }
    } else if (gd54xx->mmio_vram_overlap)
        ret = gd54xx_read(addr, svga);
    else if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
             !(gd54xx->blt.status & CIRRUS_BLT_PAUSED))
        ret = gd54xx_mem_sys_dest_read(gd54xx, 0);

    return ret;
}

static uint16_t
gd543x_mmio_readw(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;
    uint16_t  ret    = 0xffff;

    if (gd543x_do_mmio(svga, addr))
        ret = gd543x_mmio_read(addr, gd54xx) | (gd543x_mmio_read(addr + 1, gd54xx) << 8);
    else if (gd54xx->mmio_vram_overlap)
        ret = gd54xx_read(addr, svga) | (gd54xx_read(addr + 1, svga) << 8);
    else if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
             !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        ret = gd543x_mmio_read(addr, priv);
        ret |= gd543x_mmio_read(addr + 1, priv) << 8;
        return ret;
    }

    return ret;
}

static uint32_t
gd543x_mmio_readl(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;
    uint32_t  ret    = 0xffffffff;

    if (gd543x_do_mmio(svga, addr))
        ret = gd543x_mmio_read(addr, gd54xx) | (gd543x_mmio_read(addr + 1, gd54xx) << 8) |
              (gd543x_mmio_read(addr + 2, gd54xx) << 16) |
              (gd543x_mmio_read(addr + 3, gd54xx) << 24);
    else if (gd54xx->mmio_vram_overlap)
        ret = gd54xx_read(addr, svga) | (gd54xx_read(addr + 1, svga) << 8) |
              (gd54xx_read(addr + 2, svga) << 16) | (gd54xx_read(addr + 3, svga) << 24);
    else if (gd54xx->countminusone && gd54xx->blt.ms_is_dest &&
             !(gd54xx->blt.status & CIRRUS_BLT_PAUSED)) {
        ret = gd543x_mmio_read(addr, priv);
        ret |= gd543x_mmio_read(addr + 1, priv) << 8;
        ret |= gd543x_mmio_read(addr + 2, priv) << 16;
        ret |= gd543x_mmio_read(addr + 3, priv) << 24;
        return ret;
    }

    return ret;
}

static void
gd5480_vgablt_write(uint32_t addr, uint8_t val, void *priv)
{
    addr &= 0x00000fff;

    if ((addr >= 0x00000100) && (addr < 0x00000200))
        gd543x_mmio_writeb((addr & 0x000000ff) | 0x000b8000, val, priv);
    else if (addr < 0x00000100)
        gd54xx_out(0x03c0 + addr, val, priv);
}

static void
gd5480_vgablt_writew(uint32_t addr, uint16_t val, void *priv)
{
    addr &= 0x00000fff;

    if ((addr >= 0x00000100) && (addr < 0x00000200))
        gd543x_mmio_writew((addr & 0x000000ff) | 0x000b8000, val, priv);
    else if (addr < 0x00000100) {
        gd5480_vgablt_write(addr, val & 0xff, priv);
        gd5480_vgablt_write(addr + 1, val >> 8, priv);
    }
}

static void
gd5480_vgablt_writel(uint32_t addr, uint32_t val, void *priv)
{
    addr &= 0x00000fff;

    if ((addr >= 0x00000100) && (addr < 0x00000200))
        gd543x_mmio_writel((addr & 0x000000ff) | 0x000b8000, val, priv);
    else if (addr < 0x00000100) {
        gd5480_vgablt_writew(addr, val & 0xffff, priv);
        gd5480_vgablt_writew(addr + 2, val >> 16, priv);
    }
}

static uint8_t
gd5480_vgablt_read(uint32_t addr, void *priv)
{
    uint8_t ret = 0xff;

    addr &= 0x00000fff;

    if ((addr >= 0x00000100) && (addr < 0x00000200))
        ret = gd543x_mmio_read((addr & 0x000000ff) | 0x000b8000, priv);
    else if (addr < 0x00000100)
        ret = gd54xx_in(0x03c0 + addr, priv);

    return ret;
}

static uint16_t
gd5480_vgablt_readw(uint32_t addr, void *priv)
{
    uint16_t ret = 0xffff;

    addr &= 0x00000fff;

    if ((addr >= 0x00000100) && (addr < 0x00000200))
        ret = gd543x_mmio_readw((addr & 0x000000ff) | 0x000b8000, priv);
    else if (addr < 0x00000100) {
        ret = gd5480_vgablt_read(addr, priv);
        ret |= (gd5480_vgablt_read(addr + 1, priv) << 8);
    }
    return ret;
}

static uint32_t
gd5480_vgablt_readl(uint32_t addr, void *priv)
{
    uint32_t ret = 0xffffffff;

    addr &= 0x00000fff;

    if ((addr >= 0x00000100) && (addr < 0x00000200))
        ret = gd543x_mmio_readl((addr & 0x000000ff) | 0x000b8000, priv);
    else if (addr < 0x00000100) {
        ret = gd5480_vgablt_readw(addr, priv);
        ret |= (gd5480_vgablt_readw(addr + 2, priv) << 16);
    }
    return ret;
}

static uint8_t
gd54xx_color_expand(gd54xx_t *gd54xx, int mask, int shift)
{
    uint8_t ret;

    if (gd54xx->blt.mode & CIRRUS_BLTMODE_TRANSPARENTCOMP)
        ret = gd54xx->blt.fg_col >> (shift << 3);
    else
        ret = mask ? (gd54xx->blt.fg_col >> (shift << 3)) : (gd54xx->blt.bg_col >> (shift << 3));

    return ret;
}

static int
gd54xx_get_pixel_width(gd54xx_t *gd54xx)
{
    int ret = 1;

    switch (gd54xx->blt.mode & CIRRUS_BLTMODE_PIXELWIDTHMASK) {
        case CIRRUS_BLTMODE_PIXELWIDTH8:
            ret = 1;
            break;
        case CIRRUS_BLTMODE_PIXELWIDTH16:
            ret = 2;
            break;
        case CIRRUS_BLTMODE_PIXELWIDTH24:
            ret = 3;
            break;
        case CIRRUS_BLTMODE_PIXELWIDTH32:
            ret = 4;
            break;

        default:
            break;
    }

    return ret;
}

/* Transparency compare without color expansion. "The result of the ROP is
   compared to the Transparent Color register for each pixel. If the compare is
   a match, then the data are not written" (CL-GD542X TRM, GR30[3]), and a 1 in
   GR38/GR39 makes that bit a don't care. xx counts the bytes of the pixel: a
   16-bpp pixel is decided as a whole, once its second byte is there. That is the
   low byte when the addresses are decremented. */
static void
gd54xx_transparent_write(gd54xx_t *gd54xx, uint32_t addr, int xx, uint8_t target)
{
    svga_t  *svga = &gd54xx->svga;
    uint16_t mask = gd54xx_has_transp(svga, 1) ? ~gd54xx->blt.trans_mask : 0xffff;

    if ((gd54xx->blt.pixel_width > 2) || !gd54xx_has_transp(svga, 0))
        svga->vram[addr & gd54xx->vram_mask] = target;
    else if (gd54xx->blt.pixel_width == 1) {
        if ((target ^ gd54xx->blt.trans_col) & mask & 0xff)
            svga->vram[addr & gd54xx->vram_mask] = target;
    } else if (!(xx & 1))
        gd54xx->blt.trans_first = target;
    else {
        uint16_t pixel = (gd54xx->blt.dir == -1) ? (target | (gd54xx->blt.trans_first << 8)) :
                                                   (gd54xx->blt.trans_first | (target << 8));

        if ((pixel ^ gd54xx->blt.trans_col) & mask) {
            svga->vram[(addr - gd54xx->blt.dir) & gd54xx->vram_mask] = gd54xx->blt.trans_first;
            svga->vram[addr & gd54xx->vram_mask]                     = target;
        }
    }
}

static void
gd54xx_blit(gd54xx_t *gd54xx, uint8_t mask, uint8_t *dst, int xx, uint8_t target, int skip)
{
    int is_transp;
    int is_bgonly;

    /*
       skip indicates whether or not it is a pixel to be skipped (used for left skip);
       mask indicates transparency or not (only when transparent comparison is enabled):
           color expand: direct pattern bit; 1 = write, 0 = do not write
                         (the other way around in inverse mode);
       normal 8-bpp or 16-bpp: see gd54xx_transparent_write()
     */

    /* Make sure to always ignore transparency and skip in case of mem sys dest. */
    is_transp = (gd54xx->blt.mode & CIRRUS_BLTMODE_MEMSYSDEST) ?
                    0 : (gd54xx->blt.mode & CIRRUS_BLTMODE_TRANSPARENTCOMP);
    is_bgonly = (gd54xx->blt.mode & CIRRUS_BLTMODE_MEMSYSDEST) ?
                    0 : (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_BACKGROUNDONLY);
    skip      = (gd54xx->blt.mode & CIRRUS_BLTMODE_MEMSYSDEST) ? 0 : skip;

    if (is_transp && !(gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)) {
        if (!skip)
            gd54xx_transparent_write(gd54xx, dst - gd54xx->svga.vram, xx, target);
    } else if (is_transp) {
        if ((gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) &&
            (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_COLOREXPINV))
            mask = !mask;

        /* If mask is 1 and it is not a pixel to be skipped, write it. */
        if (mask && !skip)
            *dst = target;
    } else if ((gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) && is_bgonly) {
        /* If mask is 1 or it is not a pixel to be skipped, write it.
           (Skip only background pixels.) */
        if (mask || !skip)
            *dst = target;
    } else {
        /* If if it is not a pixel to be skipped, write it. */
        if (!skip)
            *dst = target;
    }
}

static void
gd54xx_pattern_copy(gd54xx_t *gd54xx)
{
    uint8_t  target;
    uint8_t  src;
    uint8_t *dst;
    int      pattern_y;
    int      pattern_pitch;
    uint32_t bitmask = 0;
    uint32_t pixel;
    uint32_t srca;
    uint32_t srca2;
    uint32_t dsta;
    svga_t  *svga = &gd54xx->svga;

    pattern_pitch = gd54xx->blt.pixel_width << 3;

    if (gd54xx->blt.pixel_width == 3)
        pattern_pitch = 32;

    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
        pattern_pitch = 1;

    if (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_XY_POSITION_SPEC) {
        gd54xx->blt.dst_x_pos = gd54xx->blt.dst_start_x * gd54xx->blt.pixel_width;
        gd54xx->blt.dst_y_pos = gd54xx->blt.dst_start_y;
        dsta = gd54xx->blt.dst_addr + (gd54xx->blt.dst_y_pos * gd54xx->blt.dst_pitch);
    } else
        dsta = gd54xx->blt.dst_addr & gd54xx->vram_mask;

    /* The vertical offset is in the three low-order bits of the Source Address register. */
    pattern_y = gd54xx->blt.src_addr & 0x07;

    /* Mode             Pattern bytes   Pattern line bytes
       ---------------------------------------------------
       Color Expansion    8              1
       8-bpp             64              8
       16-bpp           128             16
       24-bpp           256             32
       32-bpp           256             32
     */

    /* The boundary has to be equal to the size of the pattern. */
    srca = (gd54xx->blt.src_addr & ~0x07) & gd54xx->vram_mask;

    if (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_XY_POSITION_SPEC) {
        uint16_t clip_l = gd54xx->blt.clip_start_x * gd54xx->blt.pixel_width;
        uint16_t clip_r = (gd54xx->blt.clip_end_x * gd54xx->blt.pixel_width) + gd54xx->blt.pixel_width - 1;
        uint16_t clip_t = gd54xx->blt.clip_start_y;
        uint16_t clip_b = gd54xx->blt.clip_end_y;
        int xx = 0;
        uint16_t x = 0;
        uint16_t y = 0;

        /* Go to the correct pattern line. */
        srca2 = srca + (pattern_y * pattern_pitch);
        pixel = 0;
        gd54xx->blt.width_xy = gd54xx->blt.width * gd54xx->blt.pixel_width;

        while (y <= gd54xx->blt.height) {
            if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                if (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_SOLIDFILL)
                    bitmask = 1;
                else
                    bitmask = svga->vram[srca2 & gd54xx->vram_mask] & (0x80 >> pixel);
            }
            while (xx < gd54xx->blt.pixel_width) {
                if (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_CLIP_RECTANGLE) {
                    if (((gd54xx->blt.dst_x_pos + xx) >= clip_l) && ((gd54xx->blt.dst_x_pos + xx) <= clip_r) &&
                        (gd54xx->blt.dst_y_pos >= clip_t) && (gd54xx->blt.dst_y_pos <= clip_b)) {
                        if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
                            src = gd54xx_color_expand(gd54xx, bitmask, xx);
                        else {
                            src     = svga->vram[(srca2 + (x % (gd54xx->blt.pixel_width << 3)) + xx) & gd54xx->vram_mask];
                        }
                        dst    = &(svga->vram[(dsta + gd54xx->blt.dst_x_pos + xx) & gd54xx->vram_mask]);
                        target = *dst;
                        gd54xx_rop(gd54xx, &target, &target, &src);
                        if (gd54xx->blt.pixel_width == 3)
                            gd54xx_blit(gd54xx, bitmask, dst, xx, target, ((x + xx) < gd54xx->blt.pattern_x));
                        else
                            gd54xx_blit(gd54xx, bitmask, dst, xx, target, (x < gd54xx->blt.pattern_x));
                    }
                } else {
                    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
                        src = gd54xx_color_expand(gd54xx, bitmask, xx);
                    else {
                        src     = svga->vram[(srca2 + (x % (gd54xx->blt.pixel_width << 3)) + xx) & gd54xx->vram_mask];
                    }
                    dst    = &(svga->vram[(dsta + gd54xx->blt.dst_x_pos + xx) & gd54xx->vram_mask]);
                    target = *dst;
                    gd54xx_rop(gd54xx, &target, &target, &src);
                    if (gd54xx->blt.pixel_width == 3)
                        gd54xx_blit(gd54xx, bitmask, dst, xx, target, ((x + xx) < gd54xx->blt.pattern_x));
                    else
                        gd54xx_blit(gd54xx, bitmask, dst, xx, target, (x < gd54xx->blt.pattern_x));
                }
                xx++;
                if (xx == gd54xx->blt.pixel_width) {
                    xx = 0;
                    break;
                }
            }
            pixel = (pixel + 1) & 7;
            gd54xx->blt.dst_x_pos += gd54xx->blt.pixel_width;
            svga->changedvram[((dsta + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask) >> 12] = svga->monitor->mon_changeframecount;

            x += gd54xx->blt.pixel_width;
            if (x > gd54xx->blt.width_xy) {
                x = 0;

                pattern_y = (pattern_y + 1) & 7;

                /* Go to the correct pattern line. */
                srca2 = srca + (pattern_y * pattern_pitch);
                pixel = 0;

                gd54xx->blt.dst_x_pos = gd54xx->blt.dst_start_x * gd54xx->blt.pixel_width;
                gd54xx->blt.dst_y_pos++;
                dsta = gd54xx->blt.dst_addr + (gd54xx->blt.dst_y_pos * gd54xx->blt.dst_pitch);

                y++;
                if (y > gd54xx->blt.height)
                    break;
            }
        }
    } else {
        for (uint16_t y = 0; y <= gd54xx->blt.height; y++) {
            /* Go to the correct pattern line. */
            srca2 = srca + (pattern_y * pattern_pitch);
            pixel = 0;
            for (uint16_t x = 0; x <= gd54xx->blt.width; x += gd54xx->blt.pixel_width) {
                if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                    if (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_SOLIDFILL)
                        bitmask = 1;
                    else
                        bitmask = svga->vram[srca2 & gd54xx->vram_mask] & (0x80 >> pixel);
                }
                for (int xx = 0; xx < gd54xx->blt.pixel_width; xx++) {
                    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
                        src = gd54xx_color_expand(gd54xx, bitmask, xx);
                    else {
                        src     = svga->vram[(srca2 + (x % (gd54xx->blt.pixel_width << 3)) + xx) & gd54xx->vram_mask];
                    }
                    dst    = &(svga->vram[(dsta + x + xx) & gd54xx->vram_mask]);
                    target = *dst;
                    gd54xx_rop(gd54xx, &target, &target, &src);
                    if (gd54xx->blt.pixel_width == 3)
                        gd54xx_blit(gd54xx, bitmask, dst, xx, target, ((x + xx) < gd54xx->blt.pattern_x));
                    else
                        gd54xx_blit(gd54xx, bitmask, dst, xx, target, (x < gd54xx->blt.pattern_x));
                }
                pixel = (pixel + 1) & 7;
                svga->changedvram[((dsta + x) & gd54xx->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
            }
            pattern_y = (pattern_y + 1) & 7;
            dsta += gd54xx->blt.dst_pitch;
        }
    }
}

static void
gd54xx_reset_blit(gd54xx_t *gd54xx)
{
    gd54xx->countminusone = 0;
    gd54xx->blt.status &= ~(CIRRUS_BLT_START | CIRRUS_BLT_BUSY | CIRRUS_BLT_FIFOUSED);
}

/* Each blit is either 1 byte -> 1 byte (non-color expand blit)
   or 1 byte -> 8/16/24/32 bytes (color expand blit). */
static void
gd54xx_mem_sys_src(gd54xx_t *gd54xx, uint32_t cpu_dat, uint32_t count)
{
    uint8_t *dst = NULL;
    uint8_t  exp;
    uint8_t  target;
    uint16_t clip_l = gd54xx->blt.clip_start_x * gd54xx->blt.pixel_width;
    uint16_t clip_r = (gd54xx->blt.clip_end_x * gd54xx->blt.pixel_width) + gd54xx->blt.pixel_width - 1;
    uint16_t clip_t = gd54xx->blt.clip_start_y;
    uint16_t clip_b = gd54xx->blt.clip_end_y;
    int      mask_shift;
    int      x_width = gd54xx->blt.pixel_width;
    uint32_t byte_pos = 0;
    uint32_t bitmask = 0;
    svga_t  *svga = &gd54xx->svga;

    gd54xx->blt.ms_is_dest = 0;

    if (gd54xx->blt.mode & (CIRRUS_BLTMODE_MEMSYSDEST | CIRRUS_BLTMODE_PATTERNCOPY))
        gd54xx_reset_blit(gd54xx);
    else if (count == 0xffffffff) {
        gd54xx->blt.dst_addr_backup = gd54xx->blt.dst_addr;
        gd54xx->blt.src_addr_backup = gd54xx->blt.src_addr;
        gd54xx->blt.x_count = gd54xx->blt.xx_count = 0;
        gd54xx->blt.y_count                        = 0;
        gd54xx->countminusone                      = 1;
        gd54xx->blt.sys_src32                      = 0x00000000;
        gd54xx->blt.sys_cnt                        = 0;
        if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5480) &&
            (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_XY_POSITION_SPEC)) {
            gd54xx->blt.dst_x_pos = gd54xx->blt.dst_start_x * gd54xx->blt.pixel_width;
            gd54xx->blt.dst_y_pos = gd54xx->blt.dst_start_y;

            gd54xx->blt.dst_addr_xy = gd54xx->blt.dst_addr + (gd54xx->blt.dst_y_pos * gd54xx->blt.dst_pitch);
            gd54xx->blt.width_xy = 0;
            gd54xx->blt.x_max_xy = 0;

            if (gd54xx->blt.dir == -1)
                gd54xx->blt.dst_x_pos += (gd54xx->blt.pixel_width - 1);
        }
    } else if (gd54xx->countminusone) {
        if (!(gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) ||
            (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_DWORDGRANULARITY)) {
            if (!gd54xx->blt.xx_count && !gd54xx->blt.x_count)
                byte_pos = (((gd54xx->blt.mask >> 5) & 3) << 3);
            else
                byte_pos = 0;

            mask_shift = 31 - byte_pos;
            if (!(gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND))
                cpu_dat >>= byte_pos;
            else
                /*
                   The dword has been assembled from the host byte stream in little
                   endian order, but the color expansion consumes it from the most
                   significant bit downwards, and "the most-significant bit of the
                   first source byte is expanded to the first pixel in the
                   destination" (CL-GD5446 TRM, GR30 bit 7). Swap the bytes so the
                   first byte written by the host is the first one expanded - this
                    also makes the GR2F[6:5] source byte skip select the correct byte.
                */
                cpu_dat = (cpu_dat >> 24) | ((cpu_dat >> 8) & 0x0000ff00) |
                          ((cpu_dat << 8) & 0x00ff0000) | (cpu_dat << 24);
        } else
            mask_shift = 7;

        if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5480) &&
            (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_XY_POSITION_SPEC)) {
            while (mask_shift > -1) {
                if (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_CLIP_RECTANGLE) {
                    if ((gd54xx->blt.dst_x_pos >= clip_l) && (gd54xx->blt.dst_x_pos <= clip_r) &&
                        (gd54xx->blt.dst_y_pos >= clip_t) && (gd54xx->blt.dst_y_pos <= clip_b)) {
                        if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                            bitmask = (cpu_dat >> mask_shift) & 0x01;
                            exp = gd54xx_color_expand(gd54xx, bitmask, gd54xx->blt.xx_count);
                        } else {
                            exp = cpu_dat & 0xff;
                        }
                        dst = &(svga->vram[(gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask]);
                        target = *dst;
                        gd54xx_rop(gd54xx, &target, &target, &exp);
                        if ((gd54xx->blt.pixel_width == 3) && (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND))
                            gd54xx_blit(gd54xx, bitmask, dst, gd54xx->blt.x_count, target,
                                        ((gd54xx->blt.x_count + gd54xx->blt.xx_count) < gd54xx->blt.pattern_x));
                        else {
                            gd54xx_blit(gd54xx, bitmask, dst, gd54xx->blt.x_count, target, (gd54xx->blt.x_count < gd54xx->blt.pattern_x));
                        }
                        svga->changedvram[((gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                    }
                } else {
                    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                        bitmask = (cpu_dat >> mask_shift) & 0x01;
                        exp = gd54xx_color_expand(gd54xx, bitmask, gd54xx->blt.xx_count);
                    } else {
                        exp = cpu_dat & 0xff;
                    }

                    dst = &(svga->vram[(gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask]);
                    target = *dst;
                    gd54xx_rop(gd54xx, &target, &target, &exp);
                    if ((gd54xx->blt.pixel_width == 3) && (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND))
                        gd54xx_blit(gd54xx, bitmask, dst, gd54xx->blt.x_count, target,
                                    ((gd54xx->blt.x_count + gd54xx->blt.xx_count) < gd54xx->blt.pattern_x));
                    else
                        gd54xx_blit(gd54xx, bitmask, dst, gd54xx->blt.x_count, target, (gd54xx->blt.x_count < gd54xx->blt.pattern_x));

                    svga->changedvram[((gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                }

                gd54xx->blt.dst_x_pos += gd54xx->blt.dir;

                if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
                    gd54xx->blt.xx_count = (gd54xx->blt.xx_count + 1) % gd54xx->blt.pixel_width;

                if (!gd54xx->blt.xx_count) {
                    /* 1 mask bit = 1 blitted pixel */
                    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
                        mask_shift--;
                    else {
                        cpu_dat >>= 8;
                        mask_shift -= 8;
                    }

                    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                        gd54xx->blt.x_count = (gd54xx->blt.x_count + gd54xx->blt.pixel_width) % (gd54xx->blt.width + 1);
                        gd54xx->blt.width_xy++;
                    } else {
                        gd54xx->blt.x_count = (gd54xx->blt.x_count + 1) % ((gd54xx->blt.width + 1) * x_width);
                        gd54xx->blt.x_max_xy++;
                        if (gd54xx->blt.x_max_xy == gd54xx->blt.pixel_width) {
                            gd54xx->blt.width_xy++;
                            gd54xx->blt.x_max_xy = 0;
                        }
                    }

                    if (gd54xx->blt.width_xy > gd54xx->blt.width) {
                        gd54xx->blt.y_count = (gd54xx->blt.y_count + 1) % (gd54xx->blt.height + 1);
                        gd54xx->blt.width_xy = 0;
                        gd54xx->blt.x_max_xy = 0;
                        if (gd54xx->blt.y_count) {
                            gd54xx->blt.dst_x_pos = gd54xx->blt.dst_start_x * gd54xx->blt.pixel_width;

                            if (gd54xx->blt.dir == -1) {
                                gd54xx->blt.dst_x_pos += (gd54xx->blt.pixel_width - 1);
                            }
                            gd54xx->blt.dst_y_pos += gd54xx->blt.dir;

                            gd54xx->blt.dst_addr_xy = gd54xx->blt.dst_addr + (gd54xx->blt.dst_y_pos * gd54xx->blt.dst_pitch);
                        } else
                            gd54xx_reset_blit(gd54xx);

                        break;
                    }
                }
            }
        } else {
            while (mask_shift > -1) {
                if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                    bitmask = (cpu_dat >> mask_shift) & 0x01;
                    exp     = gd54xx_color_expand(gd54xx, bitmask, gd54xx->blt.xx_count);
                } else {
                    exp     = cpu_dat & 0xff;
                }

                dst    = &(svga->vram[gd54xx->blt.dst_addr_backup & gd54xx->vram_mask]);
                target = *dst;
                gd54xx_rop(gd54xx, &target, &target, &exp);
                if ((gd54xx->blt.pixel_width == 3) && (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND))
                    gd54xx_blit(gd54xx, bitmask, dst, gd54xx->blt.x_count, target,
                                ((gd54xx->blt.x_count + gd54xx->blt.xx_count) < gd54xx->blt.pattern_x));
                else
                    gd54xx_blit(gd54xx, bitmask, dst, gd54xx->blt.x_count, target, (gd54xx->blt.x_count < gd54xx->blt.pattern_x));

                gd54xx->blt.dst_addr_backup += gd54xx->blt.dir;

                if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
                    gd54xx->blt.xx_count = (gd54xx->blt.xx_count + 1) % gd54xx->blt.pixel_width;

                svga->changedvram[(gd54xx->blt.dst_addr_backup & gd54xx->vram_mask) >> 12] = svga->monitor->mon_changeframecount;

                if (!gd54xx->blt.xx_count) {
                    /* 1 mask bit = 1 blitted pixel */
                    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
                        mask_shift--;
                    else {
                        cpu_dat >>= 8;
                        mask_shift -= 8;
                    }

                    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
                        gd54xx->blt.x_count = (gd54xx->blt.x_count + gd54xx->blt.pixel_width) % (gd54xx->blt.width + 1);
                    else
                        gd54xx->blt.x_count = (gd54xx->blt.x_count + 1) % (gd54xx->blt.width + 1);

                    if (!gd54xx->blt.x_count) {
                        gd54xx->blt.y_count = (gd54xx->blt.y_count + 1) % (gd54xx->blt.height + 1);
                        if (gd54xx->blt.y_count)
                            gd54xx->blt.dst_addr_backup = gd54xx->blt.dst_addr +
                                                          (gd54xx->blt.dst_pitch * gd54xx->blt.y_count *
                                                           gd54xx->blt.dir);
                        else
                            /* If we're here, the blit is over, reset. */
                            gd54xx_reset_blit(gd54xx);
                        /* Stop blitting and request new data if end of line reached. */
                        break;
                    }
                }
            }
        }
    }
}

static void
gd54xx_normal_write(gd54xx_t *gd54xx, uint32_t addr, int xx, uint8_t target)
{
    if ((gd54xx->blt.mode & (CIRRUS_BLTMODE_TRANSPARENTCOMP | CIRRUS_BLTMODE_COLOREXPAND)) == CIRRUS_BLTMODE_TRANSPARENTCOMP)
        gd54xx_transparent_write(gd54xx, addr, xx, target);
    else
        gd54xx->svga.vram[addr & gd54xx->vram_mask] = target;
}

static void
gd54xx_normal_blit(uint32_t count, gd54xx_t *gd54xx, svga_t *svga)
{
    uint8_t  src   = 0;
    uint8_t  dst;
    uint16_t width = gd54xx->blt.width;
    uint16_t clip_l = gd54xx->blt.clip_start_x * gd54xx->blt.pixel_width;
    uint16_t clip_r = (gd54xx->blt.clip_end_x * gd54xx->blt.pixel_width) + gd54xx->blt.pixel_width - 1;
    uint16_t clip_t = gd54xx->blt.clip_start_y;
    uint16_t clip_b = gd54xx->blt.clip_end_y;
    uint16_t x_width = 0;
    int      x_max_xy_count = 0;
    int      x_max = 0;
    int      shift = 0;
    uint32_t mask = 0;
    uint32_t src_addr = gd54xx->blt.src_addr;
    uint32_t dst_addr = gd54xx->blt.dst_addr;

    x_max = gd54xx->blt.pixel_width << 3;

    gd54xx->blt.dst_addr_backup = gd54xx->blt.dst_addr;
    gd54xx->blt.src_addr_backup = gd54xx->blt.src_addr;
    gd54xx->blt.height_internal = gd54xx->blt.height;
    gd54xx->blt.x_count         = 0;
    gd54xx->blt.y_count         = 0;

    if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5480) &&
        (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_XY_POSITION_SPEC)) {
        gd54xx->blt.src_x_pos = gd54xx->blt.src_start_x * gd54xx->blt.pixel_width;
        gd54xx->blt.src_y_pos = gd54xx->blt.src_start_y;
        gd54xx->blt.dst_x_pos = gd54xx->blt.dst_start_x * gd54xx->blt.pixel_width;
        gd54xx->blt.dst_y_pos = gd54xx->blt.dst_start_y;
        gd54xx->blt.src_addr_xy = gd54xx->blt.src_addr + (gd54xx->blt.src_y_pos * gd54xx->blt.src_pitch);
        gd54xx->blt.dst_addr_xy = gd54xx->blt.dst_addr + (gd54xx->blt.dst_y_pos * gd54xx->blt.dst_pitch);
        //pclog("Normal blit: SRCPitch=%d, DSTPitch=%d, width=%d, height=%d, dx=%d, dxpos=%d, dy=%d, cx=%d, cy=%d, cl=%d, cr=%d, csx=%d, cex=%d, dir=%d.\n", gd54xx->blt.src_pitch, gd54xx->blt.dst_pitch, gd54xx->blt.width, gd54xx->blt.height, gd54xx->blt.dst_x_pos, gd54xx->blt.dst_start_x, gd54xx->blt.dst_y_pos, gd54xx->blt.src_x_pos, gd54xx->blt.src_y_pos, clip_l, clip_r, gd54xx->blt.clip_start_x, gd54xx->blt.clip_end_x, gd54xx->blt.dir);

        if (gd54xx->blt.dir == -1) {
            gd54xx->blt.src_x_pos += (gd54xx->blt.pixel_width - 1);
            gd54xx->blt.dst_x_pos += (gd54xx->blt.pixel_width - 1);
        }

        if (gd54xx->blt.dir == -1)
            gd54xx->blt.x_count = (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) ? x_max : 8;

        while (count--) {
            src  = 0;
            mask = 0;

            if (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_CLIP_RECTANGLE) {
                //pclog("XY Clipping Blit: pix=%d, DSTX=%d, DSTY=%d, SRCX=%d, SRCY=%d, cl=%d, cr=%d, xcount=%d, xx=%d, width=%d, height=%d, modeext=%02x.\n", gd54xx->blt.pixel_width, gd54xx->blt.dst_x_pos, gd54xx->blt.dst_y_pos, gd54xx->blt.src_x_pos, gd54xx->blt.src_y_pos, clip_l, clip_r, gd54xx->blt.x_count, xx, width, gd54xx->blt.height_internal, gd54xx->blt.modeext);
                if ((gd54xx->blt.dst_x_pos >= clip_l) && (gd54xx->blt.dst_x_pos <= clip_r) &&
                    (gd54xx->blt.dst_y_pos >= clip_t) && (gd54xx->blt.dst_y_pos <= clip_b)) {
                    if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                        mask  = svga->vram[src_addr & gd54xx->vram_mask] & (0x80 >> ((gd54xx->blt.x_count) / gd54xx->blt.pixel_width));
                        shift = ((gd54xx->blt.x_count) % gd54xx->blt.pixel_width);
                        src = gd54xx_color_expand(gd54xx, mask, shift);
                    } else {
                        src = svga->vram[(gd54xx->blt.src_addr_xy + gd54xx->blt.src_x_pos) & gd54xx->vram_mask];
                        mask = 1;
                    }

                    dst = svga->vram[(gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask];
                    svga->changedvram[((gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                    gd54xx_rop(gd54xx, &dst, &dst, (const uint8_t *) &src);

                    if ((gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) && (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_COLOREXPINV))
                        mask = !mask;

                    if ((((gd54xx->blt.width) - width) >= gd54xx->blt.pattern_x) &&
                        !((gd54xx->blt.mode & CIRRUS_BLTMODE_TRANSPARENTCOMP) && !mask))
                        gd54xx_normal_write(gd54xx, gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos,
                                            gd54xx->blt.dst_x_pos ^ (gd54xx->blt.dir == -1), dst);
                }
            } else {
                if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                    mask  = svga->vram[src_addr & gd54xx->vram_mask] & (0x80 >> ((gd54xx->blt.x_count) / gd54xx->blt.pixel_width));
                    shift = (gd54xx->blt.x_count % gd54xx->blt.pixel_width);
                    src = gd54xx_color_expand(gd54xx, mask, shift);
                } else {
                    src = svga->vram[(gd54xx->blt.src_addr_xy + gd54xx->blt.src_x_pos) & gd54xx->vram_mask];
                    mask = 1;
                }

                dst = svga->vram[(gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask];
                svga->changedvram[((gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos) & gd54xx->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
                gd54xx_rop(gd54xx, &dst, &dst, (const uint8_t *) &src);

                if ((gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) && (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_COLOREXPINV))
                    mask = !mask;

                if ((((gd54xx->blt.width) - width) >= gd54xx->blt.pattern_x) &&
                    !((gd54xx->blt.mode & CIRRUS_BLTMODE_TRANSPARENTCOMP) && !mask)) {
                    gd54xx_normal_write(gd54xx, gd54xx->blt.dst_addr_xy + gd54xx->blt.dst_x_pos,
                                        gd54xx->blt.dst_x_pos ^ (gd54xx->blt.dir == -1), dst);
                    //pclog("NoClipNormal: PATX=%d, ROP=%02x, DSTData=%02x, DX=%d, DY=%d, CX=%d, CY=%d, dir=%d, mode=%02x, modeext=%02x, fgcol=%08x, shift=%d.\n", gd54xx->blt.pattern_x, gd54xx->blt.rop, dst, gd54xx->blt.dst_x_pos, gd54xx->blt.dst_y_pos, gd54xx->blt.src_x_pos, gd54xx->blt.src_y_pos, gd54xx->blt.dir, gd54xx->blt.mode, gd54xx->blt.modeext, gd54xx->blt.fg_col, shift);
                } else
                    ;//pclog("NoClipNormalNoWrite: PATX=%d, ROP=%02x, DSTData=%02x, DX=%d, DY=%d, CX=%d, CY=%d, dir=%d, mode=%02x, modeext=%02x, fg=%08x, shift=%d.\n", gd54xx->blt.pattern_x, gd54xx->blt.rop, dst, gd54xx->blt.dst_x_pos, gd54xx->blt.dst_y_pos, gd54xx->blt.src_x_pos, gd54xx->blt.src_y_pos, gd54xx->blt.dir, gd54xx->blt.mode, gd54xx->blt.modeext, gd54xx->blt.fg_col, shift);
            }

            gd54xx->blt.src_x_pos += gd54xx->blt.dir;
            gd54xx->blt.dst_x_pos += gd54xx->blt.dir;

            x_max_xy_count++;
            if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                if (x_max_xy_count == gd54xx->blt.pixel_width) {
                    x_max_xy_count = 0;
                    x_width++;
                    width--;
                }
                gd54xx->blt.x_count += gd54xx->blt.dir;
                if (gd54xx->blt.dir == -1) {
                    if (gd54xx->blt.x_count == 0) {
                        gd54xx->blt.x_count = x_max;
                        src_addr++;
                    }
                } else {
                    if (gd54xx->blt.x_count == x_max) {
                        gd54xx->blt.x_count = 0;
                        src_addr++;
                    }
                }
            } else {
                if (x_max_xy_count == gd54xx->blt.pixel_width) {
                    x_max_xy_count = 0;
                    x_width++;
                    width--;

                    gd54xx->blt.x_count += gd54xx->blt.dir;
                    if (gd54xx->blt.dir == -1) {
                        if (gd54xx->blt.x_count == 0) {
                            gd54xx->blt.x_count = 8;
                        }
                    } else {
                        if (gd54xx->blt.x_count == 8) {
                            gd54xx->blt.x_count = 0;
                        }
                    }
                }
            }

            if (x_width > gd54xx->blt.width) {
                x_width = 0;
                width = gd54xx->blt.width;
                x_max_xy_count = 0;
                gd54xx->blt.y_count = (gd54xx->blt.y_count + gd54xx->blt.dir) & 7;

                gd54xx->blt.dst_x_pos = gd54xx->blt.dst_start_x * gd54xx->blt.pixel_width;
                gd54xx->blt.src_x_pos = gd54xx->blt.src_start_x * gd54xx->blt.pixel_width;

                if (gd54xx->blt.dir == -1) {
                    gd54xx->blt.src_x_pos += (gd54xx->blt.pixel_width - 1);
                    gd54xx->blt.dst_x_pos += (gd54xx->blt.pixel_width - 1);
                }

                gd54xx->blt.dst_y_pos += gd54xx->blt.dir;
                gd54xx->blt.src_y_pos += gd54xx->blt.dir;

                gd54xx->blt.dst_addr_xy = gd54xx->blt.dst_addr + (gd54xx->blt.dst_y_pos * gd54xx->blt.dst_pitch);
                gd54xx->blt.src_addr_xy = gd54xx->blt.src_addr + (gd54xx->blt.src_y_pos * gd54xx->blt.src_pitch);

                if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                    if (gd54xx->blt.dir == -1) {
                        if (gd54xx->blt.x_count != x_max)
                            src_addr++;
                    } else {
                        if (gd54xx->blt.x_count != 0)
                            src_addr++;
                    }
                } else
                    src_addr = gd54xx->blt.src_addr_backup = gd54xx->blt.src_addr_backup +
                                                             (gd54xx->blt.src_pitch * gd54xx->blt.dir);

                src_addr &= gd54xx->vram_mask;
                gd54xx->blt.src_addr_backup &= gd54xx->vram_mask;

                gd54xx->blt.x_count = 0;
                if (gd54xx->blt.dir == -1)
                    gd54xx->blt.x_count = (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) ? x_max : 8;

                gd54xx->blt.height_internal--;
                if (gd54xx->blt.height_internal == 0xffff)
                    break;
            }
        }
    } else {
        while (count) {
            src  = 0;
            mask = 0;

            if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                mask  = svga->vram[src_addr & gd54xx->vram_mask] & (0x80 >> (gd54xx->blt.x_count / gd54xx->blt.pixel_width));
                shift = (gd54xx->blt.x_count % gd54xx->blt.pixel_width);
                src   = gd54xx_color_expand(gd54xx, mask, shift);
            } else {
                src = svga->vram[src_addr & gd54xx->vram_mask];
                src_addr += gd54xx->blt.dir;
                mask = 1;
            }
            count--;

            dst = svga->vram[dst_addr & gd54xx->vram_mask];
            svga->changedvram[(dst_addr & gd54xx->vram_mask) >> 12] = svga->monitor->mon_changeframecount;

            gd54xx_rop(gd54xx, &dst, &dst, (const uint8_t *) &src);

            if ((gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) && (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_COLOREXPINV))
                mask = !mask;

            if (((gd54xx->blt.width - width) >= gd54xx->blt.pattern_x) &&
                !((gd54xx->blt.mode & CIRRUS_BLTMODE_TRANSPARENTCOMP) && !mask))
                gd54xx_normal_write(gd54xx, dst_addr, gd54xx->blt.width - width, dst);

            dst_addr += gd54xx->blt.dir;
            gd54xx->blt.x_count++;

            if (gd54xx->blt.x_count == x_max) {
                gd54xx->blt.x_count = 0;
                if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND)
                    src_addr++;
            }

            width--;
            if (width == 0xffff) {
                width    = gd54xx->blt.width;
                dst_addr = gd54xx->blt.dst_addr_backup = gd54xx->blt.dst_addr_backup +
                                                         (gd54xx->blt.dst_pitch * gd54xx->blt.dir);
                gd54xx->blt.y_count                    = (gd54xx->blt.y_count + gd54xx->blt.dir) & 7;

                if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
                    if (gd54xx->blt.x_count != 0)
                        src_addr++;
                } else
                    src_addr = gd54xx->blt.src_addr_backup = gd54xx->blt.src_addr_backup +
                                                             (gd54xx->blt.src_pitch * gd54xx->blt.dir);

                dst_addr &= gd54xx->vram_mask;
                gd54xx->blt.dst_addr_backup &= gd54xx->vram_mask;
                src_addr &= gd54xx->vram_mask;
                gd54xx->blt.src_addr_backup &= gd54xx->vram_mask;

                gd54xx->blt.x_count = 0;

                gd54xx->blt.height_internal--;
                if (gd54xx->blt.height_internal == 0xffff)
                    break;
            }
        }
    }

    /* The address registers advance with the blit and end up past it. */
    gd54xx->blt.dst_addr = dst_addr;
    gd54xx->blt.src_addr = src_addr;

    /* Count exhausted, stuff still left to blit. */
    gd54xx_reset_blit(gd54xx);

    if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5480) &&
        ((gd54xx->blt.modeext & (CIRRUS_BLTMODEEXT_XY_POSITION_SPEC | CIRRUS_BLTMODEEXT_COMMAND_LIST)) == (CIRRUS_BLTMODEEXT_XY_POSITION_SPEC | CIRRUS_BLTMODEEXT_COMMAND_LIST))) {
        if (gd54xx->blt.blit_list_continue) {
            uint8_t *vram = svga->vram;

            gd54xx->blt.cmd_list_backup += 0x10;
            gd54xx->blt.cmd_list_dword[0] = *(uint32_t *)&vram[gd54xx->blt.cmd_list_backup & gd54xx->vram_mask];
            gd54xx->blt.cmd_list_dword[1] = *(uint32_t *)&vram[(gd54xx->blt.cmd_list_backup + 4) & gd54xx->vram_mask];
            gd54xx->blt.cmd_list_dword[2] = *(uint32_t *)&vram[(gd54xx->blt.cmd_list_backup + 8) & gd54xx->vram_mask];
            gd54xx->blt.cmd_list_dword[3] = *(uint32_t *)&vram[(gd54xx->blt.cmd_list_backup + 12) & gd54xx->vram_mask];
            gd54xx->blt.blit_list_continue = !(gd54xx->blt.cmd_list_dword[0] & (1 << 31));

            gd54xx_command_list_blit(gd54xx, svga);
            gd54xx_start_blit(0, -1, gd54xx, svga);
        }
    }
}

static void
gd54xx_mem_sys_dest(uint32_t count, gd54xx_t *gd54xx, svga_t *svga)
{
    gd54xx->blt.ms_is_dest = 1;

    if (gd54xx->blt.mode & CIRRUS_BLTMODE_PATTERNCOPY) {
        fatal("mem sys dest pattern copy not allowed (see 1994 manual)\n");
        gd54xx_reset_blit(gd54xx);
    } else if (gd54xx->blt.mode & CIRRUS_BLTMODE_COLOREXPAND) {
        fatal("mem sys dest color expand not allowed (see 1994 manual)\n");
        gd54xx_reset_blit(gd54xx);
    } else {
        if (count == 0xffffffff) {
            gd54xx->blt.dst_addr_backup = gd54xx->blt.dst_addr;
            gd54xx->blt.msd_buf_cnt     = 0;
            gd54xx->blt.src_addr_backup = gd54xx->blt.src_addr;
            gd54xx->blt.x_count = gd54xx->blt.xx_count = 0;
            gd54xx->blt.y_count                        = 0;
            gd54xx->countminusone                      = 1;
            count                                      = 32;
        }

        gd54xx->blt.msd_buf_pos = 0;

        while (gd54xx->blt.msd_buf_pos < 32) {
            gd54xx->blt.msd_buf[gd54xx->blt.msd_buf_pos & 0x1f] = svga->vram[gd54xx->blt.src_addr_backup &
                                                                  gd54xx->vram_mask];
            gd54xx->blt.src_addr_backup += gd54xx->blt.dir;
            gd54xx->blt.msd_buf_pos++;

            gd54xx->blt.x_count = (gd54xx->blt.x_count + 1) % (gd54xx->blt.width + 1);

            if (!gd54xx->blt.x_count) {
                gd54xx->blt.y_count = (gd54xx->blt.y_count + 1) % (gd54xx->blt.height + 1);

                if (gd54xx->blt.y_count)
                    gd54xx->blt.src_addr_backup = gd54xx->blt.src_addr +
                                                  (gd54xx->blt.src_pitch * gd54xx->blt.y_count * gd54xx->blt.dir);
                else
                    gd54xx->countminusone = 2; /* Signal end of blit. */
                /* End of line reached, stop and notify regardless of how much we already transferred. */
                break;
            }
        }

        /*
           End of while.

           If the byte count we have blitted are not divisible by 4,
           round them up.
         */
        if (gd54xx->blt.msd_buf_pos & 3)
            gd54xx->blt.msd_buf_cnt = (gd54xx->blt.msd_buf_pos & ~3) + 4;
        else
            gd54xx->blt.msd_buf_cnt = gd54xx->blt.msd_buf_pos;
        gd54xx->blt.msd_buf_pos = 0;
        return;
    }
}

static void
gd54xx_start_blit(uint32_t cpu_dat, uint32_t count, gd54xx_t *gd54xx, svga_t *svga)
{
    if ((gd54xx->blt.mode & CIRRUS_BLTMODE_BACKWARDS) &&
        !(gd54xx->blt.mode & (CIRRUS_BLTMODE_PATTERNCOPY | CIRRUS_BLTMODE_COLOREXPAND)))
        gd54xx->blt.dir = -1;
    else
        gd54xx->blt.dir = 1;

    gd54xx->blt.pixel_width = gd54xx_get_pixel_width(gd54xx);

    if (gd54xx->blt.mode & (CIRRUS_BLTMODE_PATTERNCOPY | CIRRUS_BLTMODE_COLOREXPAND)) {
        if (gd54xx->blt.pixel_width == 3)
            gd54xx->blt.pattern_x = gd54xx->blt.mask & 0x1f; /* (Mask & 0x1f) bytes. */
        else
            /* (Mask & 0x07) pixels. */
            gd54xx->blt.pattern_x = (gd54xx->blt.mask & 0x07) * gd54xx->blt.pixel_width;
    } else
        gd54xx->blt.pattern_x = 0; /* No skip in normal blit mode. */

    if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5480) && (gd54xx->blt.modeext & CIRRUS_BLTMODEEXT_COMMAND_LIST))
        gd54xx_normal_blit(count, gd54xx, svga);
    else {
        if (gd54xx->blt.mode & CIRRUS_BLTMODE_MEMSYSSRC)
            gd54xx_mem_sys_src(gd54xx, cpu_dat, count);
        else if (gd54xx->blt.mode & CIRRUS_BLTMODE_MEMSYSDEST)
            gd54xx_mem_sys_dest(count, gd54xx, svga);
        else if (gd54xx->blt.mode & CIRRUS_BLTMODE_PATTERNCOPY) {
            gd54xx_pattern_copy(gd54xx);
            gd54xx_reset_blit(gd54xx);
        } else
            gd54xx_normal_blit(count, gd54xx, svga);
    }
}

static uint8_t
cl_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    const gd54xx_t *gd54xx = (gd54xx_t *) priv;
    const svga_t   *svga   = &gd54xx->svga;
    uint8_t         ret    = 0x00;

    if ((addr >= 0x30) && (addr <= 0x33) && (!gd54xx->has_bios))
        ret = 0x00;
    else  switch (addr) {
            case 0x00:
                ret = 0x13; /*Cirrus Logic*/
                break;
            case 0x01:
                ret = 0x10;
                break;

            case 0x02:
                ret = svga->crtc[0x27];
                break;
            case 0x03:
                ret = 0x00;
                break;

            case PCI_REG_COMMAND:
                /* Respond to IO and memory accesses */
                ret = gd54xx->pci_regs[PCI_REG_COMMAND];
                break;

            case 0x07:
                ret = 0x02; /*Fast DEVSEL timing*/
                break;

            case 0x08:
                ret = gd54xx->rev; /*Revision ID*/
                break;
            case 0x09:
                ret = 0x00; /*Programming interface*/
                break;

            case 0x0a:
                ret = 0x00; /*Supports VGA interface*/
                break;
            case 0x0b:
                ret = 0x03;
                break;

            case 0x10:
                ret = 0x08; /*Linear frame buffer address*/
                break;
            case 0x11:
                ret = 0x00;
                break;
            case 0x12:
                ret = 0x00;
                break;
            case 0x13:
                ret = gd54xx->lfb_base >> 24;
                if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                    ret &= 0xfe;
                break;

            case 0x14:
                ret = 0x00; /*PCI VGA/BitBLT Register Base Address*/
                break;
            case 0x15:
                ret = (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) ? ((gd54xx->vgablt_base >> 8) & 0xf0) : 0x00;
                break;
            case 0x16:
                ret = (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) ? ((gd54xx->vgablt_base >> 16) & 0xff) : 0x00;
                break;
            case 0x17:
                ret = (svga->crtc[0x27] == CIRRUS_ID_CLGD5480) ? ((gd54xx->vgablt_base >> 24) & 0xff) : 0x00;
                break;

            case 0x2c:
                ret = (svga->crtc[0x27] == CIRRUS_ID_CLGD5480 && gd54xx->bios_rom.rom) ? gd54xx->bios_rom.rom[0x7ffc] : 0x00;
                break;
            case 0x2d:
                ret = (svga->crtc[0x27] == CIRRUS_ID_CLGD5480 && gd54xx->bios_rom.rom) ? gd54xx->bios_rom.rom[0x7ffd] : 0x00;
                break;
            case 0x2e:
                ret = (svga->crtc[0x27] == CIRRUS_ID_CLGD5480 && gd54xx->bios_rom.rom) ? gd54xx->bios_rom.rom[0x7ffe] : 0x00;
                break;
            case 0x2f:
                ret = (svga->crtc[0x27] == CIRRUS_ID_CLGD5480 && gd54xx->bios_rom.rom) ? gd54xx->bios_rom.rom[0x7fff] : 0x00;
                break;

            case 0x30:
                ret = (gd54xx->pci_regs[0x30] & 0x01); /*BIOS ROM address*/
                break;
            case 0x31:
                ret = 0x00;
                break;
            case 0x32:
                ret = gd54xx->pci_regs[0x32];
                break;
            case 0x33:
                ret = gd54xx->pci_regs[0x33];
                break;

            case 0x3c:
                ret = gd54xx->int_line;
                break;
            case 0x3d:
                ret = PCI_INTA;
                break;

            default:
                break;
    }

    return ret;
}

static void
cl_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    gd54xx_t     *gd54xx = (gd54xx_t *) priv;
    const svga_t *svga   = &gd54xx->svga;
    uint32_t      byte;

    if ((addr >= 0x30) && (addr <= 0x33) && (!gd54xx->has_bios))
        return;

    switch (addr) {
        case PCI_REG_COMMAND:
            gd54xx->pci_regs[PCI_REG_COMMAND] = val & 0x23;
            mem_mapping_disable(&gd54xx->vgablt_mapping);
            io_removehandler(0x03a0, 0x0040, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);
            if (val & PCI_COMMAND_IO) {
                if (!(gd54xx->svga.miscout & 0x01))
                    io_sethandler(0x03a0, 0x0020, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);
                io_sethandler(0x03c0, 0x0020, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);
            }
            if ((val & PCI_COMMAND_MEM) && (gd54xx->vgablt_base != 0x00000000) && (gd54xx->vgablt_base < 0xfff00000))
                mem_mapping_set_addr(&gd54xx->vgablt_mapping, gd54xx->vgablt_base, 0x1000);
            if ((gd54xx->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM) && (gd54xx->pci_regs[0x30] & 0x01)) {
                uint32_t biosaddr = (gd54xx->pci_regs[0x32] << 16) | (gd54xx->pci_regs[0x33] << 24);
                mem_mapping_set_addr(&gd54xx->bios_rom.mapping, biosaddr, 0x8000);
            } else
                mem_mapping_disable(&gd54xx->bios_rom.mapping);

            gd543x_recalc_mapping(gd54xx);
            break;

        case 0x13:
            /*
               5480, like 5446 rev. B, has a 32 MB aperture, with the second set used for
               BitBLT transfers.
             */
            if (svga->crtc[0x27] == CIRRUS_ID_CLGD5480)
                val &= 0xfe;

            gd54xx->lfb_base = val << 24;
            gd543x_recalc_mapping(gd54xx);
            break;

        case 0x15:
        case 0x16:
        case 0x17:
            if (svga->crtc[0x27] != CIRRUS_ID_CLGD5480)
                return;
            byte = (addr & 3) << 3;
            gd54xx->vgablt_base &= ~(0xff << byte);
            if (addr == 0x15)
                val &= 0xf0;
            gd54xx->vgablt_base |= (val << byte);
            mem_mapping_disable(&gd54xx->vgablt_mapping);
            if ((gd54xx->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM) &&
                (gd54xx->vgablt_base != 0x00000000) && (gd54xx->vgablt_base < 0xfff00000))
                mem_mapping_set_addr(&gd54xx->vgablt_mapping, gd54xx->vgablt_base, 0x1000);
            break;

        case 0x30:
        case 0x32:
        case 0x33:
            gd54xx->pci_regs[addr] = val;
            if ((gd54xx->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM) && (gd54xx->pci_regs[0x30] & 0x01)) {
                uint32_t vbiosaddr = (gd54xx->pci_regs[0x32] << 16) | (gd54xx->pci_regs[0x33] << 24);
                mem_mapping_set_addr(&gd54xx->bios_rom.mapping, vbiosaddr, 0x8000);
            } else
                mem_mapping_disable(&gd54xx->bios_rom.mapping);
            return;

        case 0x3c:
            gd54xx->int_line = val;
            return;

        default:
            break;
    }
}

static uint8_t
gd5428_mca_read(const uint16_t port, void *priv)
{
    const gd54xx_t *gd54xx = (gd54xx_t *) priv;

    return gd54xx->pos_regs[port & 7];
}

static void
gd5428_mca_write(const uint16_t port, uint8_t val, void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;

    if (port < 0x102)
        return;

    gd54xx->pos_regs[port & 7] = val;
    mem_mapping_disable(&gd54xx->bios_rom.mapping);
    if (gd54xx->pos_regs[2] & 0x01)
        mem_mapping_enable(&gd54xx->bios_rom.mapping);
}

static uint8_t
gd5428_mca_feedb(void *priv)
{
    const gd54xx_t *gd54xx = (gd54xx_t *) priv;

    return gd54xx->pos_regs[2] & 0x01;
}

static void
gd54xx_reset(void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;
    svga_t   *svga   = &gd54xx->svga;

    memset(svga->crtc, 0x00, sizeof(svga->crtc));
    memset(svga->seqregs, 0x00, sizeof(svga->seqregs));
    memset(svga->gdcreg, 0x00, sizeof(svga->gdcreg));
    svga->crtc[0]     = 63;
    svga->crtc[6]     = 255;
    gd54xx->onboard_disabled = 0;

    if (gd54xx->capture_mode != CL_CAPTURE_NONE) {
        if (gd54xx->vpx_present)
            vpx3225d_reset_model(&gd54xx->vpx,
                             (gd54xx->capture_mode == CL_CAPTURE_PX4072) ? VPX_MODEL_3220A : VPX_MODEL_3225D);
        if (gd54xx->capture_mode == CL_CAPTURE_PX4072)
            cl_px0002_reset(gd54xx);
        if (gd54xx->tuner)
            philips_tuner_reset(gd54xx->tuner);
        gd54xx->vport_vref        = false;
        gd54xx->vport_field_id    = false;
        gd54xx->vport_irq_status  = false;
        gd54xx->vport_cur_buf     = 0;
        gd54xx->vport_cb_idx      = 0;
        gd54xx->vport_field_phase = 0;
        gd54xx->vport_line_count  = 0;
        gd54xx->cr62_status       = 0;
        gd54xx->cr62_overrun      = 0;
    }
    svga->dispontime  = 1000ULL << 32;
    svga->dispofftime = 1000ULL << 32;
    svga->bpp         = 8;
    gd54xx->overlay.hzoom = 256;
    gd54xx->overlay.vzoom = 256;

    if (!gd54xx->pc98.present) {
        io_removehandler(0x03a0, 0x0040, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);
        if (!(svga->miscout & 0x01))
            io_sethandler(0x03a0, 0x0020, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);
        io_sethandler(0x03c0, 0x0020, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);
    }

    mem_mapping_disable(&gd54xx->vgablt_mapping);
    if (gd54xx->has_bios && (gd54xx->pci || gd54xx->mca))
        mem_mapping_disable(&gd54xx->bios_rom.mapping);

    memset(gd54xx->pci_regs, 0x00, 256);

    mem_mapping_disable(&gd54xx->mmio_mapping);
    mem_mapping_disable(&gd54xx->linear_mapping);
    mem_mapping_disable(&gd54xx->aperture2_mapping);
    mem_mapping_disable(&gd54xx->vgablt_mapping);

    gd543x_recalc_mapping(gd54xx);
    gd54xx_recalc_banking(gd54xx);

    svga->hwcursor.yoff = svga->hwcursor.xoff = 0;

    if (gd54xx->id >= CIRRUS_ID_CLGD5420) {
        gd54xx->vclk_n[0] = 0x4a;
        gd54xx->vclk_d[0] = 0x2b;
        gd54xx->vclk_n[1] = 0x5b;
        gd54xx->vclk_d[1] = 0x2f;
        gd54xx->vclk_n[2] = 0x45;
        gd54xx->vclk_d[2] = 0x30;
        gd54xx->vclk_n[3] = 0x7e;
        gd54xx->vclk_d[3] = 0x33;
    } else {
        gd54xx->vclk_n[0] = 0x66;
        gd54xx->vclk_d[0] = 0x3b;
        gd54xx->vclk_n[1] = 0x5b;
        gd54xx->vclk_d[1] = 0x2f;
        gd54xx->vclk_n[2] = 0x45;
        gd54xx->vclk_d[2] = 0x2c;
        gd54xx->vclk_n[3] = 0x7e;
        gd54xx->vclk_d[3] = 0x33;
    }

    svga->extra_banks[1] = 0x8000;

    gd54xx->pci_regs[PCI_REG_COMMAND] = 7;

    gd54xx->pci_regs[0x30] = 0x00;
    gd54xx->pci_regs[0x32] = 0x0c;
    gd54xx->pci_regs[0x33] = 0x00;

    timer_disable(&gd54xx->blt_timer);
    gd54xx->blt.status &= ~CIRRUS_BLT_BUSY;

    svga->crtc[0x27] = gd54xx->id;

    svga->seqregs[6] = 0x0f;
    if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5429)
        gd54xx->unlocked = 1;
    else
        gd54xx->unlocked = 0;

    if (gd54xx->pc98.vendor != PC98_CL_NEC)
        pc98_cbus_reset(gd54xx);
    else if (gd54xx->pc98.present)
        pc98_wab_reset(gd54xx);
}

/* Dell System 333s/L: bit 2 of port E0h disables the onboard video. */
static void
gd54xx_dell_e0_write(UNUSED(uint16_t addr), uint8_t val, void *priv)
{
    gd54xx_t *gd54xx   = (gd54xx_t *) priv;
    svga_t   *svga     = &gd54xx->svga;
    int       disabled = !!(val & 0x04);

    if (disabled == gd54xx->onboard_disabled)
        return;

    gd54xx->onboard_disabled = disabled;

    if (disabled) {
        io_removehandler(0x03a0, 0x0040, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);
        mem_mapping_disable(&svga->mapping);
    } else {
        io_sethandler(0x03a0, 0x0040, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);
        gd543x_recalc_mapping(gd54xx);
    }
}

static uint8_t
gd54xx_dell_e0_read(UNUSED(uint16_t addr), UNUSED(void *priv))
{
    return 0xff;
}

static void *
gd54xx_init(const device_t *info)
{
    gd54xx_t   *gd54xx = calloc(1, sizeof(gd54xx_t));
    svga_t     *svga   = &gd54xx->svga;
    uint32_t    local  = info->local;
    if (local == CIRRUS_ID_USE_CONFIG_BIOS)
        local = device_get_bios_local(info, device_get_config_bios("bios"));
    int         id     = local & 0xff;
    int         vram;
    const char *romfn  = NULL;
    const char *romfn1 = NULL;
    const char *romfn2 = NULL;

    const uint64_t bios_flags = (info->local == CIRRUS_ID_USE_CONFIG_BIOS) ?
                                device_get_bios_flags(info, device_get_config_bios("bios")) :
                                0x0000000000000000ULL;

    gd54xx->pc98.builtin = !!(local & CIRRUS_PC98_BUILTIN);
    gd54xx->pc98.present = !!(info->flags & DEVICE_CBUS) || gd54xx->pc98.builtin;
    gd54xx->pc98.id      = gd54xx->pc98.builtin ? CIRRUS_PC98_ID_BUILTIN : CIRRUS_PC98_ID_96;
    gd54xx->pc98.vendor  = CIRRUS_PC98_VENDOR(local);
    gd54xx->pc98.wsn     = !!(local & CIRRUS_PC98_WSN);
    gd54xx->pci   = !!(info->flags & DEVICE_PCI);
    gd54xx->vlb   = !!(info->flags & DEVICE_VLB);
    gd54xx->mca   = !!(info->flags & DEVICE_MCA);
    gd54xx->bit32 = gd54xx->pci || gd54xx->vlb;

    gd54xx->rev      = 0;
    gd54xx->has_bios = 1;

    gd54xx->id = id;

    /* The PC-98 onboard GD5430 places its aperture through FAAh/FABh. */
    if (gd54xx->vlb && !gd54xx->pc98.present &&
        ((gd54xx->id == CIRRUS_ID_CLGD5430) ||
         (gd54xx->id == CIRRUS_ID_CLGD5434) ||
         (gd54xx->id == CIRRUS_ID_CLGD5434_4) ||
         (gd54xx->id == CIRRUS_ID_CLGD5440)))
        gd54xx->vlb_lfb_base = device_get_config_int("lfb_base") << 20;

    switch (id) {
        case CIRRUS_ID_CLGD5401:
        if (local & 0x100)
                romfn = BIOS_GD5401_ONBOARD_PATH;
            else
				romfn = BIOS_GD5401_PATH;
			break;

        case CIRRUS_ID_CLGD5402:
            if (local & 0x200)
                romfn = NULL;
            else if (local & 0x100)
                romfn = BIOS_GD5402_ONBOARD_PATH;
            else
                romfn = BIOS_GD5402_PATH;
            break;

        case CIRRUS_ID_CLGD5420:
            if (local & 0x200)
                romfn = NULL;
            else
                romfn = BIOS_GD5420_PATH;
            break;

        case CIRRUS_ID_CLGD5422:
            if (local & 0x100) {
                romfn1 = BIOS_GD5422_BOCA_ISA_PATH_1;
                romfn2 = BIOS_GD5422_BOCA_ISA_PATH_2;
            }
            else
            romfn = BIOS_GD5422_PATH;
            break;

        case CIRRUS_ID_CLGD5424:
            if ((local & 0x200) && (machines[machine].init == machine_at_advantage40xxd_init))
                romfn = "roms/machines/advantage40xxd/AST101.09A";
            else if (local & 0x200)
                romfn = NULL;
            else
                romfn = BIOS_GD5422_PATH;
            break;

        case CIRRUS_ID_CLGD5426:
            if (local & 0x200)
                romfn = NULL;
            else {
                if (local & 0x100)
                    romfn = BIOS_GD5426_DIAMOND_A1_ISA_PATH;
                else {
                    if (gd54xx->vlb)
                        romfn = BIOS_GD5428_PATH;
                    else if (gd54xx->mca)
                        romfn = BIOS_GD5426_MCA_PATH;
                    else
                        romfn = BIOS_GD5428_ISA_PATH;
                }
            }
            break;

        case CIRRUS_ID_CLGD5428:
            if (local & 0x200) {
                if (machines[machine].init == machine_at_acera1g_init)
                    romfn = BIOS_GD5428_ONBOARD_ACER_PATH;
                else
                    romfn            = NULL;
                gd54xx->has_bios = 0;
            } else if (local & 0x100)
                romfn = BIOS_GD5428_DIAMOND_B1_VLB_PATH;
            else {
                if (gd54xx->vlb)
                    romfn = BIOS_GD5428_PATH;
                else if (gd54xx->mca)
                    romfn = (local & 0x400) ? BIOS_GD5428_MCA_US_PATH : BIOS_GD5428_MCA_JP_PATH;
                else
                    romfn = BIOS_GD5428_ISA_PATH;
            }
            break;

        case CIRRUS_ID_CLGD5429:
            romfn = BIOS_GD5429_PATH;
            break;

        case CIRRUS_ID_CLGD5432:
        case CIRRUS_ID_CLGD5434_4:
            if (local & 0x200) {
                romfn            = NULL;
                gd54xx->has_bios = 0;
            }
            break;

        case CIRRUS_ID_CLGD5434:
            if (local & 0x200) {
                romfn            = NULL;
                gd54xx->has_bios = 0;
            } else if (gd54xx->vlb) {
                romfn = BIOS_GD5434_ORCHID_VLB_PATH;
            } else {
                if (local & 0x100)
                    romfn = BIOS_GD5434_DIAMOND_A3_ISA_PATH;
                else
                    romfn = BIOS_GD5434_PATH;
            }
            break;

        case CIRRUS_ID_CLGD5436:
            if ((local & 0x200) &&
                (machines[machine].init != machine_at_sb486pv_init)) {
                romfn            = NULL;
                gd54xx->has_bios = 0;
            } else
                romfn = BIOS_GD5436_PATH;
            break;

        case CIRRUS_ID_CLGD5430:
            if (local & 0x400) {
                /* CL-GD 5440 */
                gd54xx->rev = 0x47;
                if (local & 0x200) {
                    romfn            = NULL;
                    gd54xx->has_bios = 0;
                } else
                    romfn = BIOS_GD5440_PATH;
            } else {
                /* CL-GD 5430 */
                if (local & 0x200) {
                    romfn            = NULL;
                    gd54xx->has_bios = 0;
                } else if (gd54xx->pci)
                    romfn = BIOS_GD5430_PATH;
                else if ((gd54xx->vlb) && (local & 0x100))
                    romfn = BIOS_GD5430_ORCHID_VLB_PATH;
                else
                    romfn = BIOS_GD5430_DIAMOND_A8_VLB_PATH;
            }
            break;

        case CIRRUS_ID_CLGD5446:
            if (local & 0x100)
                romfn = BIOS_GD5446_STB_PATH;
            else
                romfn = BIOS_GD5446_PATH;
            break;

        case CIRRUS_ID_CLGD5480:
            romfn = BIOS_GD5480_PATH;
            break;

        default:
            break;
    }

    if (info->flags & DEVICE_MCA) {
        if ((id == CIRRUS_ID_CLGD5428) && (local & 0x400))
            vram              = 1024;
        else
            vram = device_get_config_int("memory");

        video_clamp_vram(bios_flags, &vram);

        gd54xx->vram_size = vram << 10;
    } else {
        if (id <= CIRRUS_ID_CLGD5428) {
            if ((id == CIRRUS_ID_CLGD5428) && (local & 0x200) && (local & 0x1000))
                vram = 1024;
            else if ((id == CIRRUS_ID_CLGD5426) && (local & 0x200) && (local & 0x1000))
                vram = 1024;
            else if ((id == CIRRUS_ID_CLGD5420) && (local & 0x200))
                vram = 512;
            else if (id == CIRRUS_ID_CLGD5401)
                vram = 256;
            else
                vram = device_get_config_int("memory");

            video_clamp_vram(bios_flags, &vram);

            gd54xx->vram_size = vram << 10;
        } else {
            if ((id == CIRRUS_ID_CLGD5436) && (local & 0x200) && (local & 0x1000))
                vram = 1;
            else if (CIRRUS_PC98_VRAM_MB(local))
                vram = CIRRUS_PC98_VRAM_MB(local);
            else
                vram              = device_get_config_int("memory");

            video_clamp_vram(bios_flags, &vram);

            gd54xx->vram_size = vram << 20;
        }
    }
    gd54xx->vram_mask = gd54xx->vram_size - 1;

    if (romfn)
        rom_init(&gd54xx->bios_rom, romfn, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
    else if (romfn1 && romfn2)
        rom_init_interleaved(&gd54xx->bios_rom, BIOS_GD5422_BOCA_ISA_PATH_1, BIOS_GD5422_BOCA_ISA_PATH_2, 0xc0000,
                             0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);

    if ((info->flags & DEVICE_ISA) || (info->flags & DEVICE_ISA16) || (info->flags & DEVICE_CBUS))
        video_inform_card(&gd54xx->svga.timing, &timing_gd54xx_isa, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
    else if (info->flags & DEVICE_PCI)
        video_inform_card(&gd54xx->svga.timing, &timing_gd54xx_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
    else
        video_inform_card(&gd54xx->svga.timing, &timing_gd54xx_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);

    if (id >= CIRRUS_ID_CLGD5426) {
        svga_init(info, &gd54xx->svga, gd54xx, gd54xx->vram_size,
                  gd54xx_recalctimings, gd54xx_in, gd54xx_out,
                  gd54xx_hwcursor_draw, gd54xx_overlay_draw);
    } else {
        svga_init(info, &gd54xx->svga, gd54xx, gd54xx->vram_size,
                  gd54xx_recalctimings, gd54xx_in, gd54xx_out,
                  gd54xx_hwcursor_draw, NULL);
    }
    svga->vblank_start = gd54xx_vblank_start;
    svga->ven_write    = gd54xx_write_modes45;
    if ((vram == 1) || (vram >= 256 && vram <= 1024))
        svga->decode_mask = gd54xx->vram_mask;

    svga->read = gd54xx_read;
    svga->readw = gd54xx_readw;
    svga->write = gd54xx_write;
    svga->writew = gd54xx_writew;
    mem_debug_add(gd54xx_read, gd54xx_write, gd54xx_debug_ptr);
    if (gd54xx->bit32) {
        svga->readl = gd54xx_readl;
        svga->writel = gd54xx_writel;
        mem_mapping_set_handler(&svga->mapping, gd54xx_read, gd54xx_readw, gd54xx_readl,
                                gd54xx_write, gd54xx_writew, gd54xx_writel);
        mem_mapping_add(&gd54xx->mmio_mapping, 0, 0,
                        gd543x_mmio_read, gd543x_mmio_readw, gd543x_mmio_readl,
                        gd543x_mmio_writeb, gd543x_mmio_writew, gd543x_mmio_writel,
                        NULL, MEM_MAPPING_EXTERNAL, gd54xx);
        mem_mapping_add(&gd54xx->linear_mapping, 0, 0,
                        gd54xx_readb_linear, gd54xx_readw_linear, gd54xx_readl_linear,
                        gd54xx_writeb_linear, gd54xx_writew_linear, gd54xx_writel_linear,
                        NULL, MEM_MAPPING_EXTERNAL, gd54xx);
        mem_mapping_add(&gd54xx->aperture2_mapping, 0, 0,
                        gd5436_aperture2_readb, gd5436_aperture2_readw, gd5436_aperture2_readl,
                        gd5436_aperture2_writeb, gd5436_aperture2_writew, gd5436_aperture2_writel,
                        NULL, MEM_MAPPING_EXTERNAL, gd54xx);
        mem_mapping_add(&gd54xx->vgablt_mapping, 0, 0,
                        gd5480_vgablt_read, gd5480_vgablt_readw, gd5480_vgablt_readl,
                        gd5480_vgablt_write, gd5480_vgablt_writew, gd5480_vgablt_writel,
                        NULL, MEM_MAPPING_EXTERNAL, gd54xx);
    } else {
        svga->readl = NULL;
        svga->writel = NULL;
        mem_mapping_set_handler(&svga->mapping, gd54xx_read, gd54xx_readw, NULL,
                                gd54xx_write, gd54xx_writew, NULL);
        mem_mapping_add(&gd54xx->mmio_mapping, 0, 0,
                        gd543x_mmio_read, gd543x_mmio_readw, NULL,
                        gd543x_mmio_writeb, gd543x_mmio_writew, NULL,
                        NULL, MEM_MAPPING_EXTERNAL, gd54xx);
        mem_mapping_add(&gd54xx->linear_mapping, 0, 0,
                        gd54xx_readb_linear, gd54xx_readw_linear, NULL,
                        gd54xx_writeb_linear, gd54xx_writew_linear, NULL,
                        NULL, MEM_MAPPING_EXTERNAL, gd54xx);
        mem_mapping_add(&gd54xx->aperture2_mapping, 0, 0,
                        gd5436_aperture2_readb, gd5436_aperture2_readw, NULL,
                        gd5436_aperture2_writeb, gd5436_aperture2_writew, NULL,
                        NULL, MEM_MAPPING_EXTERNAL, gd54xx);
        mem_mapping_add(&gd54xx->vgablt_mapping, 0, 0,
                        gd5480_vgablt_read, gd5480_vgablt_readw, NULL,
                        gd5480_vgablt_write, gd5480_vgablt_writew, NULL,
                        NULL, MEM_MAPPING_EXTERNAL, gd54xx);
    }
    if (!gd54xx->pc98.present)
        io_sethandler(0x03a0, 0x0040, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);

    if ((id == CIRRUS_ID_CLGD5420) && (local & 0x200) && (machines[machine].init == machine_at_dells333sl_init))
        io_sethandler(0x00e0, 0x0001, gd54xx_dell_e0_read, NULL, NULL, gd54xx_dell_e0_write, NULL, NULL, gd54xx);

    if (gd54xx->pci && (id >= CIRRUS_ID_CLGD5430)) {
        if (local & 0x200)
            pci_add_card(PCI_ADD_VIDEO, cl_pci_read, cl_pci_write, gd54xx, &gd54xx->pci_slot);
        else
            pci_add_card(PCI_ADD_NORMAL, cl_pci_read, cl_pci_write, gd54xx, &gd54xx->pci_slot);
        mem_mapping_disable(&gd54xx->bios_rom.mapping);
    }

    if (!gd54xx->pc98.present && ((id <= CIRRUS_ID_CLGD5429) || (!gd54xx->pci && !gd54xx->vlb)))
        mem_mapping_set_base_ignore(&gd54xx->linear_mapping, 0xff000000);

    mem_mapping_disable(&gd54xx->mmio_mapping);
    mem_mapping_disable(&gd54xx->linear_mapping);
    mem_mapping_disable(&gd54xx->aperture2_mapping);
    mem_mapping_disable(&gd54xx->vgablt_mapping);

    svga->hwcursor.yoff = svga->hwcursor.xoff = 0;

    if (id >= CIRRUS_ID_CLGD5420) {
        gd54xx->vclk_n[0] = 0x4a;
        gd54xx->vclk_d[0] = 0x2b;
        gd54xx->vclk_n[1] = 0x5b;
        gd54xx->vclk_d[1] = 0x2f;
        gd54xx->vclk_n[2] = 0x45;
        gd54xx->vclk_d[2] = 0x30;
        gd54xx->vclk_n[3] = 0x7e;
        gd54xx->vclk_d[3] = 0x33;
    } else {
        gd54xx->vclk_n[0] = 0x66;
        gd54xx->vclk_d[0] = 0x3b;
        gd54xx->vclk_n[1] = 0x5b;
        gd54xx->vclk_d[1] = 0x2f;
        gd54xx->vclk_n[2] = 0x45;
        gd54xx->vclk_d[2] = 0x2c;
        gd54xx->vclk_n[3] = 0x7e;
        gd54xx->vclk_d[3] = 0x33;
    }

    svga->extra_banks[1] = 0x8000;

    gd54xx->pci_regs[PCI_REG_COMMAND] = 7;

    gd54xx->pci_regs[0x30] = 0x00;
    gd54xx->pci_regs[0x32] = 0x0c;
    gd54xx->pci_regs[0x33] = 0x00;

    timer_add(&gd54xx->blt_timer, gd54xx_blt_done, gd54xx, 0);

    svga->crtc[0x27] = id;

    svga->seqregs[6] = 0x0f;

    if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5429)
        gd54xx->unlocked = 1;

    if (gd54xx->mca) {
        gd54xx->pos_regs[0] = svga->crtc[0x27] == CIRRUS_ID_CLGD5426 ? 0x82 : ((local & 0x400) ? 0x7b : 0x7a);
        gd54xx->pos_regs[1] = svga->crtc[0x27] == CIRRUS_ID_CLGD5426 ? 0x81 : 0x91;
        mem_mapping_disable(&gd54xx->bios_rom.mapping);
        mca_add(gd5428_mca_read, gd5428_mca_write, gd5428_mca_feedb, NULL, gd54xx);
        io_sethandler(0x46e8, 0x0001, gd54xx_in, NULL, NULL, gd54xx_out, NULL, NULL, gd54xx);
    }

    if (gd54xx_is_5434(svga)) {
        gd54xx->i2c = i2c_gpio_init("ddc_cl54xx");
        gd54xx->ddc = ddc_init(i2c_gpio_get_bus(gd54xx->i2c));
    }

    if (svga->crtc[0x27] == CIRRUS_ID_CLGD5446)
        gd54xx->cr25_rev = (uint8_t) device_get_config_int("revision");

    const int cap = device_get_config_int("vpx_capture");
    if ((svga->crtc[0x27] == CIRRUS_ID_CLGD5446 || svga->crtc[0x27] == CIRRUS_ID_CLGD5480) &&
        cap != CL_CAPTURE_NONE && gd54xx->i2c) {
        gd54xx->capture_mode = (cap == CL_CAPTURE_DIRECT && svga->crtc[0x27] == CIRRUS_ID_CLGD5446)
                                   ? CL_CAPTURE_DIRECT
                                   : (cap == CL_CAPTURE_PX4072 ? CL_CAPTURE_PX4072 : CL_CAPTURE_VPX3225D);
        gd54xx->vpx_present = gd54xx->capture_mode != CL_CAPTURE_DIRECT;
        if (gd54xx->vpx_present) {
            vpx3225d_reset_model(&gd54xx->vpx,
                                 (gd54xx->capture_mode == CL_CAPTURE_PX4072) ? VPX_MODEL_3220A : VPX_MODEL_3225D);
            i2c_gpio_set(gd54xx->i2c, 1, 1);
            vpx3225d_i2c_attach(i2c_gpio_get_bus(gd54xx->i2c), VPX3225D_DEFAULT_ADDRESS, &gd54xx->vpx);
            gd54xx->vpx_field_pixels = malloc(VPX3225D_MAX_WIDTH * VIDEO_INPUT_PAL_HEIGHT);
        }
        if (gd54xx->capture_mode == CL_CAPTURE_PX4072) {
            cl_px0002_reset(gd54xx);
            i2c_sethandler(i2c_gpio_get_bus(gd54xx->i2c), CL_PX0002_I2C_ADDR, 1,
                           cl_px0002_i2c_start, cl_px0002_i2c_read,
                           cl_px0002_i2c_write, cl_px0002_i2c_stop, gd54xx);
        }
        timer_add(&gd54xx->vport_timer, gd54xx_vport_poll, gd54xx, 0);
        gd54xx->vport_timer_registered = true;
        gd54xx->vin_consumer = video_input_consumer_attach(gd54xx_vin_notify, gd54xx);
        /* The PixelView ComboTV and the TVTap have a Philips-type TV tuner on
           the same bus; the TVTap software receives every TV system. */
        if (gd54xx->vpx_present)
            gd54xx->tuner = philips_tuner_init(i2c_gpio_get_bus(gd54xx->i2c), CL_TUNER_I2C_ADDR,
                                               PHILIPS_TUNER_AUTO, gd54xx->vin_consumer, false);
        timer_on_auto(&gd54xx->vport_timer, gd54xx_vport_half_period(gd54xx));
    }

    if (svga->crtc[0x27] >= CIRRUS_ID_CLGD5446)
        gd54xx->crtcreg_mask = 0x7f;
    else
        gd54xx->crtcreg_mask = 0x3f;

    gd54xx->overlay.colorkeycompare = 0xff;
    gd54xx->overlay.hzoom           = 256;
    gd54xx->overlay.vzoom           = 256;

    svga->local = gd54xx;

    return gd54xx;
}

static int
gd5401_available(void)
{
    return rom_present(BIOS_GD5401_PATH);
}

static int
gd5402_available(void)
{
    return rom_present(BIOS_GD5402_PATH);
}

static int
gd5420_available(void)
{
    return rom_present(BIOS_GD5420_PATH);
}

static int
gd5424_available(void)
{
    return rom_present(BIOS_GD5422_PATH);
}

/* NEC PC-9801-96 / PC-9801B3-E02, CL-GD5428 with 1 MB VRAM. */
static uint16_t
pc98_wab_vga_port(uint16_t port)
{
    if (port >= 0x0c50 && port <= 0x0c5f)
        return 0x03c0 + (port - 0x0c50);
    /* Built-in GD54xx (BX4, Xe10 family): VGA ports at CA0h-CAFh. */
    if (port >= 0x0ca0 && port <= 0x0caf)
        return 0x03c0 + (port - 0x0ca0);
    if (port == 0x0b54 || port == 0x0b55 || port == 0x0ba4 || port == 0x0ba5)
        return 0x03b4 + (port & 1);
    if (port == 0x0d54 || port == 0x0d55 || port == 0x0da4 || port == 0x0da5)
        return 0x03d4 + (port & 1);
    return (port == 0x0b5a || port == 0x0baa) ? 0x03ba : 0x03da;
}

static void
pc98_wab_select_output(gd54xx_t *gd54xx, int selected)
{
    video_set_override(selected);
    svga_set_override(&gd54xx->svga, !selected);
    video_force_resize_set_monitor(1, gd54xx->svga.monitor);
}

static uint8_t
pc98_wab_in(uint16_t port, void *priv)
{
    gd54xx_t *gd54xx = priv;

    switch (port) {
        case 0x0902:
        case 0xff82:
            return gd54xx->pc98.video_enable;
        case 0x0fa2:
        case 0x0faa:
            return gd54xx->pc98.index;
        case 0x0fa3:
        case 0x0fab:
            switch (gd54xx->pc98.index) {
                case 0:
                    return gd54xx->pc98.id;
                case 1:
                    return gd54xx->pc98.window;
                case 2:
                    return gd54xx->pc98.linear;
                case 3:
                    return gd54xx->pc98.relay | gd54xx->pc98.video_enable;
                case 4:
                    return gd54xx->pc98.dip_switches;
                default:
                    return 0xff;
            }
        default:
            return gd54xx_in(pc98_wab_vga_port(port), gd54xx);
    }
}

static void
pc98_wab_out(uint16_t port, uint8_t val, void *priv)
{
    gd54xx_t *gd54xx = priv;

    switch (port) {
        case 0x0902:
        case 0xff82:
            gd54xx->pc98.video_enable = val & 1;
            gd54xx->pc98.relay = (gd54xx->pc98.relay & ~2) | ((val & 1) << 1);
            pc98_wab_select_output(gd54xx, val & 1);
            break;
        case 0x0fa2:
        case 0x0faa:
            gd54xx->pc98.index = val;
            break;
        case 0x0fa3:
        case 0x0fab:
            switch (gd54xx->pc98.index) {
                case 1:
                    gd54xx->pc98.window = pc98_wab_window_base(val) ? val : 0;
                    gd543x_recalc_mapping(gd54xx);
                    break;
                case 2:
                    gd54xx->pc98.linear = val;
                    gd543x_recalc_mapping(gd54xx);
                    break;
                case 3:
                    gd54xx->pc98.relay = val & ~1;
                    pc98_wab_select_output(gd54xx, !!(val & 2));
                    break;
                default:
                    break;
            }
            break;
        default:
            gd54xx_out(pc98_wab_vga_port(port), val, gd54xx);
            break;
    }
}

static void
pc98_wab_reset(gd54xx_t *gd54xx)
{
    static const uint8_t windows[] = { 0xa0, 0x80, 0xe0, 0xc0 };

    gd54xx->pc98.index        = 0;
    gd54xx->pc98.window       = windows[gd54xx->pc98.dip_switches];
    gd54xx->pc98.linear       = 0;
    gd54xx->pc98.relay        = 0;
    gd54xx->pc98.video_enable = 0;
    gd54xx->svga.miscout      = 0;
    gd54xx_reset_blit(gd54xx);
    gd543x_recalc_mapping(gd54xx);
    pc98_wab_select_output(gd54xx, 0);
}

static void *
pc98_wab_init(const device_t *info)
{
    gd54xx_t *gd54xx = gd54xx_init(info);

    gd54xx->pc98.dip_switches = device_get_config_int("vram_addr") & 3;

    /* The board relocates VGA I/O; SVGA must not install the PC mono ports. */
    gd54xx->svga.priv_parent = gd54xx;
    io_sethandler(0x0c50, 16, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0b54, 2, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0b5a, 1, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0d54, 2, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0d5a, 1, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0902, 1, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0fa2, 2, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0faa, 2, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    pc98_wab_reset(gd54xx);
    return gd54xx;
}

/* GD5430 built into a PC-98 motherboard (PC-9801BX4 and PC-9821Xe10). The ITF
   drives it on the built-in ports: VGA at CA0h-CAFh, CRTC at BA4h/DA4h and the
   board registers at FA2h/FAAh. Its PC VGA ports are never decoded. NEC's
   PC-9801BX4 specification gives it as a local bus connection. */
static void *
pc98_gd5430_onboard_init(const device_t *info)
{
    gd54xx_t *gd54xx = gd54xx_init(info);

    gd54xx->svga.priv_parent = gd54xx;
    io_sethandler(0x0ca0, 16, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0ba4, 2, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0baa, 1, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0da4, 2, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0daa, 1, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0xff82, 1, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0fa2, 2, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    io_sethandler(0x0faa, 2, pc98_wab_in, NULL, NULL, pc98_wab_out, NULL, NULL, gd54xx);
    pc98_wab_reset(gd54xx);
    return gd54xx;
}

/* Third-party C-bus window accelerators with a Cirrus Logic GD54xx: the
   MELCO WAB-S and WSN-A2F/A4F and the I-O DATA GA-98NB series. No board
   documentation was available; this follows NP2kai's cirrus_vga.c.

   The chip's VGA ports are at 40E0h-4FE0h (3C0h-3CFh, one per 100h),
   54E0h/55E0h/5AE0h (3D4h/3D5h/3DAh) and 58E0h/59E0h (3B4h/3B5h), plus a
   board offset: 0 on the WAB-S and GA-98NB, 2 on the WSN. Next to them are
   the board's registers, at the same offset:

     40E1h  control: bit 0 shows the board's output. On the GA-98NB bit 1
            enables memory reads; while it is clear the windows read FFh.
     42E1h  WSN: bits 4-3 = 11b open the F00000h window.
     46E8h  (no offset) bit 3 enables the board's memory.
     51E1h/51E3h (no offset), 59E1h, 5BE1h  WSN identification.
     51E0h, 57E1h, 5BE1h  WSN: sound part controls, see snd_pc98_wsn.c.
            57E1h sets the sound ID on A460h, 5BE1h enables the PCM.

   Windows 95's SYSDETMG.DLL and the board's WAB.VXD identify MELCO boards
   from a signature: the low nibble of 59E1h (after 80h to 56E1h) in bits
   11-8, the GD54xx (CR27) in bits 7-6, bit 3 of 5BE1h with the chip in
   bits 1-0, whether A460h follows 57E1h (40h, 70h, 50h give 30h, 00h, 20h
   in bits 5-4) in bit 5, else whether a mono CRTC answers in bit 4, and
   51E1h = C2h in bit 3. The WSN-A2F is 0CAAh and the A4F 0CABh; a board
   no signature matches falls through to the GA-98NB probe, which accepts
   any GD5434 whose 40E1h reads back.

   Memory, while 46E8h bit 3 and the chip's MISC bit 1 are set:

     E0000h-E7FFFh, also at FE0000h: 32 KB banked window. With dual banking
         (GR0B bit 0) GR09 serves the lower 16 KB and GR0A the upper 16 KB.
         With a single bank the GA-98NB's upper 16 KB reach the BitBLT
         registers instead, at the offset within the 4 KB page (NP2kai
         marks this as a guess, for KOEI games); writes to them are
         ignored during a BitBLT. Off while the 98 graphics is in 16- or
         256-colour mode, when E0000h is its fourth plane.
     F00000h-F0FFFFh: 64 KB banked window, opened by 42E1h or by SR07 bits
         7-4 (the chip's linear address, here a 64 KB window at that
         megabyte). Off in 256-colour mode.
     F10000h-F1FFFFh: the chip's VGA ports at F10000h + port and the BitBLT
         registers at F18000h. Off in 256-colour mode. */
static uint16_t
pc98_cbus_vga_port(const gd54xx_t *gd54xx, uint16_t port)
{
    const uint16_t p = port - gd54xx->pc98.io_ofs;

    if ((p & 0xf0ff) == 0x40e0)
        return 0x03c0 | ((p >> 8) & 0x0f);
    switch (p) {
        case 0x54e0:
            return 0x03d4;
        case 0x55e0:
            return 0x03d5;
        case 0x5ae0:
            return 0x03da;
        case 0x58e0:
            return 0x03b4;
        case 0x59e0:
            return 0x03b5;
        default:
            return 0x0000;
    }
}

static void
pc98_cbus_select_output(gd54xx_t *gd54xx, int selected)
{
    if (selected == (gd54xx->pc98.relay & 1))
        return;
    gd54xx->pc98.relay = selected;
    pc98_wab_select_output(gd54xx, selected);
}

static void
pc98_cbus_snd_update(gd54xx_t *gd54xx)
{
    if (gd54xx->pc98.snd)
        pc98_wsn_snd_set_ctrl(gd54xx->pc98.snd, gd54xx->pc98.fm_ctrl,
                              gd54xx->pc98.snd_id, gd54xx->pc98.pcm_ctrl);
}

static uint8_t
pc98_cbus_in(uint16_t port, void *priv)
{
    gd54xx_t      *gd54xx = priv;
    const uint16_t ofs    = gd54xx->pc98.io_ofs;
    uint16_t       vga;

    if (port == (0x40e1 + ofs))
        return gd54xx->pc98.ctrl;
    if (port == 0x46e8)
        return gd54xx->pc98.setup;
    if (gd54xx->pc98.wsn) {
        if (port == 0x51e1)
            return 0xff;
        if (port == 0x51e3)
            return gd54xx->pc98.check;
        if (port == (0x59e1 + ofs))
            return 0x0c;
        if (port == (0x51e0 + ofs))
            return gd54xx->pc98.fm_ctrl;
        if (port == (0x56e1 + ofs))
            return gd54xx->pc98.mode;
        if (port == (0x57e1 + ofs))
            return gd54xx->pc98.snd_id;
        if (port == (0x5be1 + ofs))
            return (gd54xx->pc98.vram_id & 0x08) | (gd54xx->pc98.pcm_ctrl & ~0x08);
        if (port == (0x42e1 + ofs))
            return gd54xx->pc98.wnd;
    }
    vga = pc98_cbus_vga_port(gd54xx, port);
    return vga ? gd54xx_in(vga, gd54xx) : 0xff;
}

static void
pc98_cbus_out(uint16_t port, uint8_t val, void *priv)
{
    gd54xx_t      *gd54xx = priv;
    const uint16_t ofs    = gd54xx->pc98.io_ofs;
    uint16_t       vga;

    if (port == (0x40e1 + ofs)) {
        gd54xx->pc98.ctrl = val;
        pc98_cbus_select_output(gd54xx, val & 1);
        return;
    }
    if (port == 0x46e8) {
        gd54xx->pc98.setup = val;
        gd543x_recalc_mapping(gd54xx);
        return;
    }
    if (gd54xx->pc98.wsn) {
        if ((port == 0x51e1) || (port == 0x51e3)) {
            gd54xx->pc98.check = val;
            return;
        }
        if (port == (0x51e0 + ofs)) {
            gd54xx->pc98.fm_ctrl = val;
            pc98_cbus_snd_update(gd54xx);
            return;
        }
        if (port == (0x56e1 + ofs)) {
            gd54xx->pc98.mode = val;
            return;
        }
        if (port == (0x57e1 + ofs)) {
            gd54xx->pc98.snd_id = val;
            pc98_cbus_snd_update(gd54xx);
            return;
        }
        if (port == (0x5be1 + ofs)) {
            gd54xx->pc98.pcm_ctrl = val & ~0x08;
            pc98_cbus_snd_update(gd54xx);
            return;
        }
        if (port == (0x59e1 + ofs))
            return;
        if (port == (0x42e1 + ofs)) {
            gd54xx->pc98.wnd = val;
            gd543x_recalc_mapping(gd54xx);
            return;
        }
    }
    vga = pc98_cbus_vga_port(gd54xx, port);
    if (vga)
        gd54xx_out(vga, val, gd54xx);
}

/* A 16-bit cycle at one of the chip's ports reaches the chip as a word
   access, index and data together: the WSN's Windows 95 driver programs the
   sequencer, graphics controller and CRTC with OUT DX,AX to 44E2h, 4EE2h and
   54E2h. The data registers are 100h further up, so splitting the word into
   two byte cycles would lose the data. */
static uint16_t
pc98_cbus_inw(uint16_t port, void *priv)
{
    gd54xx_t      *gd54xx = priv;
    const uint16_t vga    = pc98_cbus_vga_port(gd54xx, port);

    return gd54xx_in(vga, gd54xx) | (gd54xx_in(vga + 1, gd54xx) << 8);
}

static void
pc98_cbus_outw(uint16_t port, uint16_t val, void *priv)
{
    gd54xx_t      *gd54xx = priv;
    const uint16_t vga    = pc98_cbus_vga_port(gd54xx, port);

    gd54xx_out(vga, val & 0xff, gd54xx);
    gd54xx_out(vga + 1, val >> 8, gd54xx);
}

static int
pc98_cbus_readable(const gd54xx_t *gd54xx)
{
    return (gd54xx->pc98.vendor != PC98_CL_IODATA) || (gd54xx->pc98.ctrl & 0x02);
}

/* The BitBLT registers as NP2kai decodes them: 00h-FFh, FFh above. */
static uint8_t
pc98_cbus_blt_read(gd54xx_t *gd54xx, uint32_t reg)
{
    return (reg > 0xff) ? 0xff : gd543x_mmio_read(0xb8000 | reg, gd54xx);
}

static void
pc98_cbus_blt_write(gd54xx_t *gd54xx, uint32_t reg, uint8_t val)
{
    if (reg <= 0xff)
        gd543x_mmio_write(0xb8000 | reg, val, gd54xx);
}

/* The GA-98NB's single-bank upper 16 KB of the E0000h window. */
static int
pc98_cbus_window_is_blt(const gd54xx_t *gd54xx, uint32_t addr)
{
    return (gd54xx->pc98.vendor == PC98_CL_IODATA) && (addr & 0x4000) &&
           !(gd54xx->svga.gdcreg[0x0b] & CIRRUS_BANKING_DUAL);
}

/* The 32 KB window as an offset into the chip's 64 KB banked window. */
static uint32_t
pc98_cbus_window_addr(const gd54xx_t *gd54xx, uint32_t addr)
{
    uint32_t off = addr & 0x7fff;

    if (gd54xx->svga.gdcreg[0x0b] & CIRRUS_BANKING_DUAL)
        off = (off & 0x3fff) | ((off & 0x4000) << 1);
    return off;
}

static uint8_t
pc98_cbus_window_readb(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx = priv;

    if (!pc98_cbus_readable(gd54xx))
        return 0xff;
    if (pc98_cbus_window_is_blt(gd54xx, addr))
        return pc98_cbus_blt_read(gd54xx, addr & 0x0fff);
    return gd54xx_read(pc98_cbus_window_addr(gd54xx, addr), &gd54xx->svga);
}

static uint16_t
pc98_cbus_window_readw(uint32_t addr, void *priv)
{
    return pc98_cbus_window_readb(addr, priv) | (pc98_cbus_window_readb(addr + 1, priv) << 8);
}

static void
pc98_cbus_window_writeb(uint32_t addr, uint8_t val, void *priv)
{
    gd54xx_t *gd54xx = priv;

    if (pc98_cbus_window_is_blt(gd54xx, addr)) {
        if (!(gd54xx->blt.status & CIRRUS_BLT_BUSY))
            pc98_cbus_blt_write(gd54xx, addr & 0x0fff, val);
        return;
    }
    gd54xx_write(pc98_cbus_window_addr(gd54xx, addr), val, &gd54xx->svga);
}

static void
pc98_cbus_window_writew(uint32_t addr, uint16_t val, void *priv)
{
    pc98_cbus_window_writeb(addr, val & 0xff, priv);
    pc98_cbus_window_writeb(addr + 1, val >> 8, priv);
}

static uint8_t
pc98_cbus_window3_readb(uint32_t addr, void *priv)
{
    gd54xx_t *gd54xx = priv;

    if (!pc98_cbus_readable(gd54xx))
        return 0xff;
    return gd54xx_read(addr & 0xffff, &gd54xx->svga);
}

static uint16_t
pc98_cbus_window3_readw(uint32_t addr, void *priv)
{
    return pc98_cbus_window3_readb(addr, priv) | (pc98_cbus_window3_readb(addr + 1, priv) << 8);
}

static void
pc98_cbus_window3_writeb(uint32_t addr, uint8_t val, void *priv)
{
    gd54xx_t *gd54xx = priv;

    gd54xx_write(addr & 0xffff, val, &gd54xx->svga);
}

static void
pc98_cbus_window3_writew(uint32_t addr, uint16_t val, void *priv)
{
    pc98_cbus_window3_writeb(addr, val & 0xff, priv);
    pc98_cbus_window3_writeb(addr + 1, val >> 8, priv);
}

static uint8_t
pc98_cbus_mmio_readb(uint32_t addr, void *priv)
{
    gd54xx_t      *gd54xx = priv;
    const uint32_t off    = addr & 0xffff;

    if (off < 0x8000)
        return ((off >= 0x03b0) && (off <= 0x03df)) ? gd54xx_in(off, gd54xx) : 0xff;
    return pc98_cbus_blt_read(gd54xx, off - 0x8000);
}

static uint16_t
pc98_cbus_mmio_readw(uint32_t addr, void *priv)
{
    return pc98_cbus_mmio_readb(addr, priv) | (pc98_cbus_mmio_readb(addr + 1, priv) << 8);
}

static void
pc98_cbus_mmio_writeb(uint32_t addr, uint8_t val, void *priv)
{
    gd54xx_t      *gd54xx = priv;
    const uint32_t off    = addr & 0xffff;

    if (off < 0x8000) {
        if ((off >= 0x03b0) && (off <= 0x03df))
            gd54xx_out(off, val, gd54xx);
        return;
    }
    pc98_cbus_blt_write(gd54xx, off - 0x8000, val);
}

static void
pc98_cbus_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    pc98_cbus_mmio_writeb(addr, val & 0xff, priv);
    pc98_cbus_mmio_writeb(addr + 1, val >> 8, priv);
}

static void
pc98_cbus_recalc_mapping(gd54xx_t *gd54xx)
{
    svga_t   *svga = &gd54xx->svga;
    const int gfx  = pc98_gfx_mode();
    const int on   = gd54xx->pc98.maps_added && (gd54xx->pc98.setup & 0x08) && (svga->miscout & 0x02);
    uint32_t  base = 0;

    svga->banked_mask = 0xffff;
    mem_mapping_disable(&svga->mapping);
    mem_mapping_disable(&gd54xx->linear_mapping);
    mem_mapping_disable(&gd54xx->mmio_mapping);
    mem_mapping_disable(&gd54xx->aperture2_mapping);
    if (!gd54xx->pc98.maps_added)
        return;

    if (on && !(gfx & (PC98_GFX_16COLOR | PC98_GFX_256COLOR))) {
        mem_mapping_set_addr(&gd54xx->pc98.ext_window, 0x0e0000, 0x8000);
        mem_mapping_set_addr(&gd54xx->pc98.ext_window_mirror, 0xfe0000, 0x8000);
    } else {
        mem_mapping_disable(&gd54xx->pc98.ext_window);
        mem_mapping_disable(&gd54xx->pc98.ext_window_mirror);
    }

    if (on && !(gfx & PC98_GFX_256COLOR)) {
        if ((gd54xx->pc98.wnd & 0x18) == 0x18)
            base = 0xf00000;
        else if (svga->seqregs[0x07] & 0xf0)
            base = (uint32_t) (svga->seqregs[0x07] & 0xf0 & ~((svga->gdcreg[0x0b] >> 1) & 0x10)) << 16;
        mem_mapping_set_addr(&gd54xx->pc98.ext_mmio, 0xf10000, 0x10000);
    } else
        mem_mapping_disable(&gd54xx->pc98.ext_mmio);

    if (base)
        mem_mapping_set_addr(&gd54xx->pc98.ext_window3, base, 0x10000);
    else
        mem_mapping_disable(&gd54xx->pc98.ext_window3);
}

static void
pc98_cbus_gfx_mode_changed(void *priv)
{
    gd543x_recalc_mapping((gd54xx_t *) priv);
}

/* Register values at reset, as NP2kai sets them. The WSN's 40E1h reads 7Bh
   but its output stays off until the driver writes the register. */
static void
pc98_cbus_reset(gd54xx_t *gd54xx)
{
    if (gd54xx->pc98.vendor == PC98_CL_IODATA) {
        gd54xx->pc98.ctrl  = 0xc2;
        gd54xx->pc98.wnd   = 0x18;
        gd54xx->pc98.setup = 0x10;
    } else {
        gd54xx->pc98.ctrl  = 0x7b;
        gd54xx->pc98.wnd   = 0x00;
        gd54xx->pc98.setup = 0x18;
    }
    gd54xx->pc98.check   = 0xc2;
    /* Sound: ID off A460h, codec on (5BE1h bits 2-1 = 11b, as NP2kai's
       F7h has them), FM interrupt unmasked. */
    gd54xx->pc98.fm_ctrl  = 0x00;
    gd54xx->pc98.mode     = 0x00;
    gd54xx->pc98.snd_id   = 0x00;
    gd54xx->pc98.pcm_ctrl = 0xf7;
    pc98_cbus_snd_update(gd54xx);
    gd54xx->pc98.vram_id = (gd54xx->vram_size == (2 << 20)) ? 0xff : 0xf7;
    gd54xx->svga.miscout = 0;
    gd54xx_reset_blit(gd54xx);
    gd543x_recalc_mapping(gd54xx);
    gd54xx->pc98.relay = 1;
    pc98_cbus_select_output(gd54xx, 0);
}

static void *
pc98_cbus_init(const device_t *info)
{
    static const uint16_t vga_ports[] = { 0x54e0, 0x55e0, 0x5ae0, 0x58e0, 0x59e0 };
    gd54xx_t             *gd54xx      = gd54xx_init(info);
    uint16_t              ofs;

    gd54xx->pc98.io_ofs = gd54xx->pc98.wsn ? 2 : 0;
    ofs                 = gd54xx->pc98.io_ofs;

    /* The board relocates VGA I/O; SVGA must not install the PC ports. */
    gd54xx->svga.priv_parent = gd54xx;
    for (uint16_t i = 0; i < 16; i++)
        io_sethandler(0x40e0 + ofs + (i << 8), 1, pc98_cbus_in, pc98_cbus_inw, NULL, pc98_cbus_out, pc98_cbus_outw, NULL, gd54xx);
    for (size_t i = 0; i < (sizeof(vga_ports) / sizeof(vga_ports[0])); i++)
        io_sethandler(vga_ports[i] + ofs, 1, pc98_cbus_in, pc98_cbus_inw, NULL, pc98_cbus_out, pc98_cbus_outw, NULL, gd54xx);
    io_sethandler(0x40e1 + ofs, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
    io_sethandler(0x46e8, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
    if (gd54xx->pc98.wsn) {
        io_sethandler(0x51e1, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
        io_sethandler(0x51e3, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
        io_sethandler(0x56e1 + ofs, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
        io_sethandler(0x57e1 + ofs, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
        io_sethandler(0x59e1 + ofs, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
        io_sethandler(0x51e0 + ofs, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
        io_sethandler(0x5be1 + ofs, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
        io_sethandler(0x42e1 + ofs, 1, pc98_cbus_in, NULL, NULL, pc98_cbus_out, NULL, NULL, gd54xx);
    }

    mem_mapping_add(&gd54xx->pc98.ext_window, 0, 0,
                    pc98_cbus_window_readb, pc98_cbus_window_readw, NULL,
                    pc98_cbus_window_writeb, pc98_cbus_window_writew, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, gd54xx);
    mem_mapping_add(&gd54xx->pc98.ext_window_mirror, 0, 0,
                    pc98_cbus_window_readb, pc98_cbus_window_readw, NULL,
                    pc98_cbus_window_writeb, pc98_cbus_window_writew, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, gd54xx);
    mem_mapping_add(&gd54xx->pc98.ext_window3, 0, 0,
                    pc98_cbus_window3_readb, pc98_cbus_window3_readw, NULL,
                    pc98_cbus_window3_writeb, pc98_cbus_window3_writew, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, gd54xx);
    mem_mapping_add(&gd54xx->pc98.ext_mmio, 0, 0,
                    pc98_cbus_mmio_readb, pc98_cbus_mmio_readw, NULL,
                    pc98_cbus_mmio_writeb, pc98_cbus_mmio_writew, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, gd54xx);
    mem_mapping_disable(&gd54xx->pc98.ext_window);
    mem_mapping_disable(&gd54xx->pc98.ext_window_mirror);
    mem_mapping_disable(&gd54xx->pc98.ext_window3);
    mem_mapping_disable(&gd54xx->pc98.ext_mmio);
    gd54xx->pc98.maps_added = 1;

    pc98_gfx_mode_listen(pc98_cbus_gfx_mode_changed, gd54xx);
    if (gd54xx->pc98.wsn)
        gd54xx->pc98.snd = device_add(&pc98_wsn_sound_device);
    pc98_cbus_reset(gd54xx);
    return gd54xx;
}

static void
pc98_cbus_close(void *priv)
{
    pc98_gfx_mode_listen(NULL, NULL);
    gd54xx_close(priv);
}

static int
gd5428_available(void)
{
    return rom_present(BIOS_GD5428_PATH);
}

static int
gd5428_isa_available(void)
{
    return rom_present(BIOS_GD5428_ISA_PATH);
}

static int
gd5426_mca_available(void)
{
    return rom_present(BIOS_GD5426_MCA_PATH);
}

static int
gd5428_mca_jp_available(void)
{
    return rom_present(BIOS_GD5428_MCA_JP_PATH);
}

static int
gd5428_mca_us_available(void)
{
    return rom_present(BIOS_GD5428_MCA_US_PATH);
}

static int
gd5429_available(void)
{
    return rom_present(BIOS_GD5429_PATH);
}

static int
gd5430_available(void)
{
    return rom_present(BIOS_GD5430_PATH);
}

static int
gd5434_available(void)
{
    return rom_present(BIOS_GD5434_PATH);
}

static int
gd5434_orchid_vlb_available(void)
{
    return rom_present(BIOS_GD5434_ORCHID_VLB_PATH);
}

static int
gd5436_available(void)
{
    return rom_present(BIOS_GD5436_PATH);
}

static int
gd5440_available(void)
{
    return rom_present(BIOS_GD5440_PATH);
}

static int
gd5480_available(void)
{
    return rom_present(BIOS_GD5480_PATH);
}

void
gd54xx_close(void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;

    timer_disable(&gd54xx->blt_timer);
    if (gd54xx->vport_timer_registered)
        timer_disable(&gd54xx->vport_timer);
    if (gd54xx->tuner) {
        philips_tuner_close(gd54xx->tuner);
        gd54xx->tuner = NULL;
    }
    if (gd54xx->vin_consumer) {
        video_input_consumer_detach(gd54xx->vin_consumer);
        gd54xx->vin_consumer = NULL;
    }
    if (gd54xx->vpx_present && gd54xx->i2c) {
        if (gd54xx->capture_mode == CL_CAPTURE_PX4072) {
            i2c_removehandler(i2c_gpio_get_bus(gd54xx->i2c), CL_PX0002_I2C_ADDR, 1,
                              cl_px0002_i2c_start, cl_px0002_i2c_read,
                              cl_px0002_i2c_write, cl_px0002_i2c_stop, gd54xx);
        }
        vpx3225d_i2c_detach(i2c_gpio_get_bus(gd54xx->i2c), VPX3225D_DEFAULT_ADDRESS, &gd54xx->vpx);
    }
    free(gd54xx->vpx_field_pixels);
    free(gd54xx->vpx_snow_frame);

    svga_close(&gd54xx->svga);

    if (gd54xx->i2c) {
        ddc_close(gd54xx->ddc);
        i2c_gpio_close(gd54xx->i2c);
    }

    free(gd54xx);
}

void
gd54xx_speed_changed(void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;

    svga_recalctimings(&gd54xx->svga);
}

void
gd54xx_force_redraw(void *priv)
{
    gd54xx_t *gd54xx = (gd54xx_t *) priv;

    gd54xx->svga.fullchange = gd54xx->svga.monitor->mon_changeframecount;
}

// clang-format off
static const device_config_t gd5402_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 512,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "256 KB", .value =  256 },
            { .description = "512 KB", .value =  512 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd542x_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 512,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "512 KB", .value =  512 },
            { .description = "1 MB",   .value = 1024 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd542x_1mb_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 1024,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1 MB",   .value = 1024 },
            { .description = "2 MB",   .value = 2048 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd542x_2mb_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2048,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "512 KB", .value =  512 },
            { .description = "1 MB",   .value = 1024 },
            { .description = "2 MB",   .value = 2048 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd5422_isa_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "cl_gd5422_isa",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "BOCA Research BRI4610",
                .internal_name = "cl_gd5422_boca_isa",
                .bios_type     = BIOS_INTERLEAVED,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5422 | 0x100,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5422_BOCA_ISA_PATH_1, BIOS_GD5422_BOCA_ISA_PATH_2, "" }
            },
            {
                .name          = "Generic",
                .internal_name = "cl_gd5422_isa",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5422,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5422_PATH, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 512,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "512 KB", .value =  512 },
            { .description = "1 MB",   .value = 1024 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd5426_isa_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "cl_gd5426_isa",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            /* According to a Diamond bios file listing and vgamuseum. */
            {
                .name          = "Diamond SpeedStar Pro Rev. A1",
                .internal_name = "cl_gd5426_diamond_a1_isa",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5426 | 0x100,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5426_DIAMOND_A1_ISA_PATH, "" }
            },
            {
                .name          = "Generic",
                .internal_name = "cl_gd5426_isa",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5426,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5428_ISA_PATH, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2048,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "512 KB", .value =  512 },
            { .description = "1 MB",   .value = 1024 },
            { .description = "2 MB",   .value = 2048 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd5428_vlb_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "cl_gd5428_vlb",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            /* According to a Diamond bios file listing and vgamuseum. */
            {
                .name          = "Diamond SpeedStar Pro Rev. B1",
                .internal_name = "cl_gd5428_diamond_b1_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5428 | 0x100,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5428_DIAMOND_B1_VLB_PATH, "" }
            },
            {
                .name          = "Generic",
                .internal_name = "cl_gd5428_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5428,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5428_PATH, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2048,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "512 KB", .value =  512 },
            { .description = "1 MB",   .value = 1024 },
            { .description = "2 MB",   .value = 2048 },
            { .description = ""                      }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd543x_2mb_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1 MB", .value = 1 },
            { .description = "2 MB", .value = 2 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd543x_4mb_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1 MB", .value = 1 },
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd5430_vlb_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "cl_gd5430_vlb",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            /* According to a Diamond bios file listing and vgamuseum. */
            {
                .name          = "Diamond SpeedStar Pro SE Rev. A8",
                .internal_name = "cl_gd5430_vlb_diamond",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5430,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5430_DIAMOND_A8_VLB_PATH, "" }
            },
            {
                .name          = "Orchid KELVIN EZ",
                .internal_name = "cl_gd5430_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5430 | 0x100,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5430_ORCHID_VLB_PATH, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1 MB", .value = 1 },
            { .description = "2 MB", .value = 2 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "lfb_base",
        .description    = "Linear framebuffer base",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2048,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "32 MB", .value = 32 },
            { .description = "64 MB", .value = 64 },
            { .description = "2048 MB", .value = 2048 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd5430_onboard_vlb_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1 MB", .value = 1 },
            { .description = "2 MB", .value = 2 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "lfb_base",
        .description    = "Linear framebuffer base",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2048,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "32 MB", .value = 32 },
            { .description = "64 MB", .value = 64 },
            { .description = "2048 MB", .value = 2048 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd5434_isa_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "cl_gd5434_isa",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            /* According to a Diamond bios file listing and vgamuseum. */
            {
                .name          = "Diamond SpeedStar 64 Rev. A3",
                .internal_name = "cl_gd5434_diamond_a3_isa",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5434 | 0x100,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { BIOS_GD5434_DIAMOND_A3_ISA_PATH, "" }
            },
            {
                .name          = "Generic",
                .internal_name = "cl_gd5434_isa",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5434,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5434_PATH, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1 MB", .value = 1 },
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd5434_vlb_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1 MB", .value = 1 },
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "lfb_base",
        .description    = "Linear framebuffer base",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2048,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "32 MB", .value = 32 },
            { .description = "64 MB", .value = 64 },
            { .description = "2048 MB", .value = 2048 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd5446_pci_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "cl_gd5446_pci",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Generic",
                .internal_name = "cl_gd5446_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5446,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5446_PATH, "" }
            },
            {
                .name          = "STB Nitro 64V",
                .internal_name = "cl_gd5446_stb_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = CIRRUS_ID_CLGD5446 | 0x100,
                .size          = 32768,
                .flags         = 0,
                .files         = { BIOS_GD5446_STB_PATH, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1 MB", .value = 1 },
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "revision",
        .description    = "Chip revision",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0x23,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Revision B (CR25 = 0x23)", .value = 0x23 },
            { .description = "Revision A (CR25 = 0x22)", .value = 0x22 },
            { .description = ""                                        }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "vpx_capture",
        .description    = "Video capture",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Disabled",                               .value = CL_CAPTURE_NONE     },
            { .description = "VPX 3225D (PixelView ComboTV)",          .value = CL_CAPTURE_VPX3225D },
            { .description = "CL-PX4072 + CL-PX0002 (Cirrus TVTap)",   .value = CL_CAPTURE_PX4072   },
            { .description = "Direct V-Port input",                    .value = CL_CAPTURE_DIRECT   },
            { .description = ""                                                                    }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gd5480_config[] = {
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 4,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "vpx_capture",
        .description    = "Video capture",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "Disabled",                               .value = CL_CAPTURE_NONE     },
            { .description = "VPX 3225D (PixelView ComboTV)",          .value = CL_CAPTURE_VPX3225D },
            { .description = "CL-PX4072 + CL-PX0002 (Cirrus TVTap)",   .value = CL_CAPTURE_PX4072   },
            { .description = ""                                                                    }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t gd5401_isa_device = {
    .name          = "Cirrus Logic GD5401 (ISA)",
    .internal_name = "cl_gd5401_isa",
    .flags         = DEVICE_ISA | DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5401,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5401_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .alias         = "ACUMOS AVGA1",
    .config        = NULL
};

const device_t gd5401_onboard_device = {
    .name          = "Cirrus Logic GD5401 (ISA) (On-Board)",
    .internal_name = "cl_gd5402_onboard",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5401 | 0x100,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .alias         = "ACUMOS AVGA1",
    .config        = NULL
};

const device_t gd5402_isa_device = {
    .name          = "Cirrus Logic GD5402 (ISA)",
    .internal_name = "cl_gd5402_isa",
    .flags         = DEVICE_ISA | DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5402,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5402_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .alias         = "ACUMOS AVGA2",
    .config        = gd5402_config
};

const device_t gd5402_onboard_device = {
    .name          = "Cirrus Logic GD5402 (ISA) (On-Board)",
    .internal_name = "cl_gd5402_onboard",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5402 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .alias         = "ACUMOS AVGA2",
    .config        = gd5402_config
};

const device_t gd5402_onboard_commodore_device = {
    .name          = "Cirrus Logic GD5402 (ISA) (On-Board) (Commodore)",
    .internal_name = "cl_gd5402_onboard_commodore",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5402 | 0x100,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .machine       = "Commodore",
    .alias         = "ACUMOS AVGA2",
    .config        = gd5402_config
};

const device_t gd5420_isa_device = {
    .name          = "Cirrus Logic GD5420 (ISA)",
    .internal_name = "cl_gd5420_isa",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5420,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5420_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd542x_config,
};

const device_t gd5420_onboard_device = {
    .name          = "Cirrus Logic GD5420 (ISA) (On-Board)",
    .internal_name = "cl_gd5420_onboard",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5420 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL,
};

const device_t gd5422_isa_device = {
    .name          = "Cirrus Logic GD5422 (ISA)",
    /*
       Migrate this to without _migrated once the migration from unmerged to merged is removed:
       This is because the Generic variant uses the internal name without _migrated that would
       be expected here, which would cause the migrated variants to recursively migrate.
     */
    .internal_name = "cl_gd5422_migrated_isa",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_USE_CONFIG_BIOS,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd5422_isa_config,
};

const device_t gd5424_vlb_device = {
    .name          = "Cirrus Logic GD5424 (VLB)",
    .internal_name = "cl_gd5424_vlb",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5424,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5424_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd542x_config,
};

const device_t gd5424_onboard_device = {
    .name          = "Cirrus Logic GD5424 (VLB) (On-Board)",
    .internal_name = "cl_gd5424_onboard",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5424 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd542x_config,
};

const device_t gd5426_isa_device = {
    .name          = "Cirrus Logic GD5426 (ISA)",
    /*
       Migrate this to without _migrated once the migration from unmerged to merged is removed:
       This is because the Generic variant uses the internal name without _migrated that would
       be expected here, which would cause the migrated variants to recursively migrate.
     */
    .internal_name = "cl_gd5426_migrated_isa",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_USE_CONFIG_BIOS,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd5426_isa_config
};

const device_t gd5426_vlb_device = {
    .name          = "Cirrus Logic GD5426 (VLB)",
    .internal_name = "cl_gd5426_vlb",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5426,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5428_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd542x_2mb_config
};

const device_t gd5426_mca_device = {
    .name          = "Cirrus Logic GD5426 (MCA)",
    .internal_name = "replymcasvga",
    .flags         = DEVICE_MCA,
    .local         = CIRRUS_ID_CLGD5426,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5426_mca_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .alias         = "Reply Video Adapter",
    .config        = gd542x_1mb_config
};

const device_t gd5426_onboard_isa_device = {
    .name          = "Cirrus Logic GD5426 (ISA) (On-Board)",
    .internal_name = "cl_gd5426_onboard",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5426 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5428_isa_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd542x_config
};

const device_t gd5426_onboard_device = {
    .name          = "Cirrus Logic GD5426 (VLB) (On-Board)",
    .internal_name = "cl_gd5426_onboard",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5426 | 0x200 | 0x1000,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL
};

const device_t gd5428_isa_device = {
    .name          = "Cirrus Logic GD5428 (ISA)",
    .internal_name = "cl_gd5428_isa",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5428,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5428_isa_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd542x_2mb_config
};

const device_t pc98_wab_b3_device = {
    .name          = "NEC Window Accelerator Board B3 (PC-9801-96)",
    .internal_name = "pc98_wab_b3",
    .flags         = DEVICE_CBUS,
    .local         = CIRRUS_ID_CLGD5428 | 0x200 | 0x1000,
    .init          = pc98_wab_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL
};

static const device_config_t pc98_gd5430_onboard_config[] = {
    // clang-format off
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_int    = 1,
        .selection      = {
            { .description = "1 MB", .value = 1 },
            { .description = "2 MB", .value = 2 },
            { .description = ""                 }
        }
    },
    { .name = "", .type = CONFIG_END }
    // clang-format on
};

const device_t pc98_melco_wab_s_device = {
    .name          = "MELCO WAB-S",
    .internal_name = "pc98_melco_wab_s",
    .flags         = DEVICE_CBUS,
    .local         = CIRRUS_ID_CLGD5426 | 0x200 | 0x1000 | CIRRUS_PC98_MELCO,
    .init          = pc98_cbus_init,
    .close         = pc98_cbus_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL
};

const device_t pc98_melco_wsn_a2f_device = {
    .name          = "MELCO WSN-A2F",
    .internal_name = "pc98_melco_wsn_a2f",
    .flags         = DEVICE_CBUS,
    .local         = CIRRUS_ID_CLGD5434 | 0x200 | CIRRUS_PC98_MELCO | CIRRUS_PC98_WSN | CIRRUS_PC98_VRAM(2),
    .init          = pc98_cbus_init,
    .close         = pc98_cbus_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL
};

const device_t pc98_melco_wsn_a4f_device = {
    .name          = "MELCO WSN-A4F",
    .internal_name = "pc98_melco_wsn_a4f",
    .flags         = DEVICE_CBUS,
    .local         = CIRRUS_ID_CLGD5434 | 0x200 | CIRRUS_PC98_MELCO | CIRRUS_PC98_WSN | CIRRUS_PC98_VRAM(4),
    .init          = pc98_cbus_init,
    .close         = pc98_cbus_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL
};

const device_t pc98_iodata_ga98nb1_device = {
    .name          = "I-O DATA GA-98NBI/C",
    .internal_name = "pc98_iodata_ga98nb1",
    .flags         = DEVICE_CBUS,
    .local         = CIRRUS_ID_CLGD5434 | 0x200 | CIRRUS_PC98_IODATA | CIRRUS_PC98_VRAM(1),
    .init          = pc98_cbus_init,
    .close         = pc98_cbus_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL
};

const device_t pc98_iodata_ga98nb2_device = {
    .name          = "I-O DATA GA-98NBII",
    .internal_name = "pc98_iodata_ga98nb2",
    .flags         = DEVICE_CBUS,
    .local         = CIRRUS_ID_CLGD5434 | 0x200 | CIRRUS_PC98_IODATA | CIRRUS_PC98_VRAM(2),
    .init          = pc98_cbus_init,
    .close         = pc98_cbus_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL
};

const device_t pc98_iodata_ga98nb4_device = {
    .name          = "I-O DATA GA-98NBIV",
    .internal_name = "pc98_iodata_ga98nb4",
    .flags         = DEVICE_CBUS,
    .local         = CIRRUS_ID_CLGD5434 | 0x200 | CIRRUS_PC98_IODATA | CIRRUS_PC98_VRAM(4),
    .init          = pc98_cbus_init,
    .close         = pc98_cbus_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = NULL
};

const device_t pc98_gd5430_onboard_device = {
    /* Also on the Xe10. The name is the configuration section, so keep it. */
    .name          = "NEC PC-9801BX4 onboard Cirrus Logic GD5430",
    .internal_name = "pc98_gd5430_onboard",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5430 | 0x200 | CIRRUS_PC98_BUILTIN,
    .init          = pc98_gd5430_onboard_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = pc98_gd5430_onboard_config
};

const device_t gd5428_vlb_device = {
    .name          = "Cirrus Logic GD5428 (VLB)",
    /*
       Migrate this to without _migrated once the migration from unmerged to merged is removed:
       This is because the Generic variant uses the internal name without _migrated that would
       be expected here, which would cause the migrated variants to recursively migrate.
     */
    .internal_name = "cl_gd5428_migrated_vlb",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_USE_CONFIG_BIOS,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd5428_vlb_config
};

const device_t gd5428_mca_jp_device = {
    .name          = "Cirrus Logic GD5428 (MCA) (Japanese)",
    .internal_name = "japanesesvga",
    .flags         = DEVICE_MCA,
    .local         = CIRRUS_ID_CLGD5428,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5428_mca_jp_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd542x_1mb_config
};

const device_t gd5428_mca_us_device = {
    .name          = "Cirrus Logic GD5428 (MCA) (US/EMEA)",
    .internal_name = "ibm1mbsvga",
    .flags         = DEVICE_MCA,
    .local         = CIRRUS_ID_CLGD5428 | 0x400,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5428_mca_us_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .alias         = "IBM 1MB Short SVGA",
    .config        = NULL
};

const device_t gd5428_onboard_device = {
    .name          = "Cirrus Logic GD5428 (ISA) (On-Board)",
    .internal_name = "cl_gd5428_onboard",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5428 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5428_isa_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd542x_config
};

const device_t gd5428_vlb_onboard_device = {
    .name          = "Cirrus Logic GD5428 (VLB) (On-Board)",
    .internal_name = "cl_gd5428_vlb_onboard",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5428 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd542x_2mb_config
};

const device_t gd5428_onboard_vlb_device = {
    .name          = "Cirrus Logic GD5428 (VLB) (On-Board) (1MB)",
    .internal_name = "cl_gd5428_onboard_vlb",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5428 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    /* Not really a machine but let's reuse it. */
    .machine       = "1MB",
    .config        = gd542x_config
};

const device_t gd5428_vlb_onboard_pb450_device = {
    .name          = "Cirrus Logic GD5428 (VLB) (On-Board) (PB450)",
    .internal_name = "cl_gd5428_vlb_onboard_pb450",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5428 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .machine       = "PB450",
    .config        = gd542x_1mb_config
};

const device_t gd5428_vlb_onboard_tandy_device = {
    .name          = "Cirrus Logic GD5428 (VLB) (On-Board) (Tandy)",
    .internal_name = "cl_gd5428_vlb_onboard_tandy",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5428 | 0x200 | 0x1000,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .machine       = "Tandy",
    .config        = NULL
};

const device_t gd5429_isa_device = {
    .name          = "Cirrus Logic GD5429 (ISA)",
    .internal_name = "cl_gd5429_isa",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_CLGD5429,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5429_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_2mb_config
};

const device_t gd5429_vlb_device = {
    .name          = "Cirrus Logic GD5429 (VLB)",
    .internal_name = "cl_gd5429_vlb",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5429,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5429_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_2mb_config
};

const device_t gd5430_vlb_device = {
    .name          = "Cirrus Logic GD5430 (VLB)",
    /*
       Migrate this to without _migrated once the migration from unmerged to merged is removed:
       This is because the Orchid variant uses the internal name without _migrated that would
       be expected here, which would cause the migrated variants to recursively migrate.
     */
    .internal_name = "cl_gd5430_migrated_vlb",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_USE_CONFIG_BIOS,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd5430_vlb_config
};

const device_t gd5430_onboard_vlb_device = {
    .name          = "Cirrus Logic GD5430 (VLB) (On-Board)",
    .internal_name = "cl_gd5430_onboard_vlb",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5430 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd5430_onboard_vlb_config
};

const device_t gd5430_pci_device = {
    .name          = "Cirrus Logic GD5430 (PCI)",
    .internal_name = "cl_gd5430_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5430,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5430_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_2mb_config
};

const device_t gd5430_onboard_pci_device = {
    .name          = "Cirrus Logic GD5430 (PCI) (On-Board)",
    .internal_name = "cl_gd5430_onboard_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5430 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_2mb_config
};

const device_t gd5434_isa_device = {
    .name          = "Cirrus Logic GD5434 (ISA)",
    /*
       Migrate this to without _migrated once the migration from unmerged to merged is removed:
       This is because the Generic variant uses the internal name without _migrated that would
       be expected here, which would cause the migrated variants to recursively migrate.
     */
    .internal_name = "cl_gd5434_migrated_isa",
    .flags         = DEVICE_ISA16,
    .local         = CIRRUS_ID_USE_CONFIG_BIOS,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd5434_isa_config
};

const device_t gd5434_onboard_pci_device = {
    .name          = "Cirrus Logic GD5434-4 (PCI) (On-Board)",
    .internal_name = "cl_gd5434_onboard_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5434 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_2mb_config
};

const device_t gd5434_vlb_device = {
    .name          = "Cirrus Logic GD5434 (VLB) (Orchid KELVIN 64)",
    .internal_name = "cl_gd5434_vlb",
    .flags         = DEVICE_VLB,
    .local         = CIRRUS_ID_CLGD5434,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5434_orchid_vlb_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd5434_vlb_config
};

const device_t gd5434_pci_device = {
    .name          = "Cirrus Logic GD5434 (PCI)",
    .internal_name = "cl_gd5434_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5434,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5434_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_4mb_config
};

const device_t gd5436_onboard_pci_device = {
    .name          = "Cirrus Logic GD5436 (PCI) (On-Board)",
    .internal_name = "cl_gd5436_onboard_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5436 | 0x200,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_2mb_config
};

const device_t gd5436_onboard_pci_ics_device = {
    .name          = "Cirrus Logic GD5436 (PCI) (On-Board) (ICS)",
    .internal_name = "cl_gd5436_onboard_pci_ics",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5436 | 0x200 | 0x1000,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .machine       = "ICS",
    .config        = NULL
};

const device_t gd5436_pci_device = {
    .name          = "Cirrus Logic GD5436 (PCI)",
    .internal_name = "cl_gd5436_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5436,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5436_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_4mb_config
};

const device_t gd5440_onboard_pci_device = {
    .name          = "Cirrus Logic GD5440 (PCI) (On-Board)",
    .internal_name = "cl_gd5440_onboard_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5440 | 0x600,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_2mb_config
};

const device_t gd5440_pci_device = {
    .name          = "Cirrus Logic GD5440 (PCI)",
    .internal_name = "cl_gd5440_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5440 | 0x400,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5440_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd543x_2mb_config
};

const device_t gd5446_pci_device = {
    .name          = "Cirrus Logic GD5446 (PCI)",
    /*
       Migrate this to without _migrated once the migration from unmerged to merged is removed:
       This is because the Generic variant uses the internal name without _migrated that would
       be expected here, which would cause the migrated variants to recursively migrate.
     */
    .internal_name = "cl_gd5446_migrated_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_USE_CONFIG_BIOS,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = NULL,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd5446_pci_config
};

const device_t gd5480_pci_device = {
    .name          = "Cirrus Logic GD5480 (PCI)",
    .internal_name = "cl_gd5480_pci",
    .flags         = DEVICE_PCI,
    .local         = CIRRUS_ID_CLGD5480,
    .init          = gd54xx_init,
    .close         = gd54xx_close,
    .reset         = gd54xx_reset,
    .available     = gd5480_available,
    .speed_changed = gd54xx_speed_changed,
    .force_redraw  = gd54xx_force_redraw,
    .config        = gd5480_config
};
