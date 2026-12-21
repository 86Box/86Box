/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          S3 emulation.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2019 Miran Grca.
 */
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <wchar.h>
#include <stdatomic.h>
#include <stdbool.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/io.h>
#include <86box/timer.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/rom.h>
#include <86box/nmc93cxx.h>
#include <86box/plat.h>
#include <86box/thread.h>
#include <86box/video.h>
#include <86box/i2c.h>
#include <86box/vid_ddc.h>
#include <86box/vid_s3_scenic_mx2.h>
#include <86box/vid_xga.h>
#include <86box/vid_svga.h>
#include <86box/vid_svga_render.h>
#include <86box/vid_pc98_wab.h>
#include <86box/snd_pc98_wsn.h>
#include "vid_s3_pc98.h"
#ifdef ENABLE_S3_LOG
#include "cpu.h"
#endif

#define ROM_ORCHID_86C911              "roms/video/s3/BIOS.BIN"
#define ROM_DIAMOND_STEALTH_VRAM_911   "roms/video/s3/Diamond Stealth VRAM BIOS v2.31 U14.BIN"
#define ROM_AMI_86C924                 "roms/video/s3/S3924AMI.BIN"
#define ROM_DIAMOND_STEALTH_VRAM_924   "roms/video/s3/STEALTH.BIN"
#define ROM_METHEUS_86C928             "roms/video/s3/928.VBI"
#define ROM_ELSAWIN1KVL_86C928         "roms/video/s3/ELSA_Winner_XHR_1000VL.BIN"
#define ROM_ELSAWIN1KPCI_86C928        "roms/video/s3/ELSA_Winner_10000_PCI_BIOS_3.04.02.BIN"
#define ROM_ELSAWIN2K_86C928           "roms/video/s3/elsa-winner-2000-vga-bios-v1-02-03-66b7554c706d6962736994.bin"
#define ROM_SPEA_MERCURY_LITE_PCI      "roms/video/s3/SPEAVGA.VBI"
#define ROM_SPEA_MIRAGE_86C801         "roms/video/s3/V7MIRAGE.VBI"
#define ROM_SPEA_MIRAGE_86C805         "roms/video/s3/86c805pspeavlbus.BIN"
#define ROM_MIROCRYSTAL8S_805          "roms/video/s3/S3_805VL_ATT20C491_miroCRYSTAL_8s_ver1.4.BIN"
#define ROM_MIROCRYSTAL10SD_805        "roms/video/s3/MIROcrystal10SD_VLB.VBI"
#define ROM_MIROCRYSTAL20SV_964_VLB    "roms/video/s3/S3_964VL_BT485_27C256_miroCRYSTAL_20sv_ver1.2.bin"
#define ROM_MIROCRYSTAL20SV_964_PCI    "roms/video/s3/mirocrystal.VBI"
#define ROM_MIROCRYSTAL20SD_864_VLB    "roms/video/s3/Miro20SD.BIN"
#define ROM_PHOENIX_86C80X             "roms/video/s3/805.VBI"
#define ROM_WINNER1000_805             "roms/video/s3/W1000ISA 01.03.00-B.BIN"
#define ROM_PARADISE_BAHAMAS64         "roms/video/s3/bahamas64.bin"
#define ROM_PHOENIX_VISION864          "roms/video/s3/86c864p.bin"
#define ROM_DEC_VISION864              "roms/video/s3/S3_864_DEC_PCXAG-AL_19941117.bin"
#define ROM_DIAMOND_STEALTH64_964      "roms/video/s3/964_107h.rom"
#define ROM_PHOENIX_TRIO32             "roms/video/s3/86c732p.bin"
#define ROM_SPEA_MIRAGE_P64            "roms/video/s3/S3_764VL_SPEAMirageP64VL_ver5_03.BIN"
#define ROM_NUMBER9_9FX                "roms/video/s3/s3_764.bin"
#define ROM_PHOENIX_TRIO64             "roms/video/s3/86c764x1.bin"
#define ROM_EXPERTCOLOR_DSP3364P       "roms/video/s3/64V1506.ROM"
#define ROM_DIAMOND_STEALTH64_764      "roms/video/s3/stealt64.bin"
#define ROM_TRIO64V2_DX_VBE20          "roms/video/s3/86c775_2.bin"
#define ROM_STB_POWERGRAPH_64_VIDEO    "roms/video/s3/VBIOS.BIN"
#define ROM_PHOENIX_TRIO64VPLUS        "roms/video/s3/octekmirage64.VBI"
#define ROM_CARDEX_TRIO64VPLUS         "roms/video/s3/S3T64VP.VBI"
#define ROM_DIAMOND_STEALTH_SE         "roms/video/s3/DiamondStealthSE.VBI"
#define ROM_ELSAWIN2KPROX_964          "roms/video/s3/elsaw20004m.BIN"
#define ROM_ELSAWIN2KPROX              "roms/video/s3/elsaw20008m.BIN"
#define ROM_NUMBER9_9FX_531            "roms/video/s3/numbernine.BIN"
#define ROM_PHOENIX_VISION868          "roms/video/s3/1-DSV3868.BIN"
#define ROM_MIROVIDEO40SV_ERGO_968_PCI "roms/video/s3/S3_968PCI_TVP3026_miroVideo40SV_PCI_1.04.BIN"
#define ROM_SPEA_MERCURY_P64V          "roms/video/s3/S3_968PCI_TVP3026_SPEAMecuryP64V_ver1.01.BIN"
#define ROM_SPEA_MERCURY_P64V_RGB525   "roms/video/s3/SPEA V7-Mercury P-64V (S3 Vision968 PCI, IBM RGB525).bin"
#define ROM_NUMBER9_9FX_771            "roms/video/s3/no9motionfx771.BIN"
#define ROM_PHOENIX_VISION968          "roms/video/s3/1-DSV3968P.BIN"
#define ROM_DIAMOND_STEALTH64_968      "roms/video/s3/vv_303.rom"
#define ROM_ORCHID_86C801              "roms/video/s3/Orchid Technology Fahrenheit 1280+ (S3 86c801 ISA, SC15025).bin"
#define ROM_DIGITAL_86C805             "roms/video/s3/DEC PC76H-EA (S3 86c805 VLB, ATT20C491).bin"
#define ROM_ORCHID_86C805              "roms/video/s3/Orchid Technology Fahrenheit 1280+ (S3 86c805 VLB, ATT20C491).bin"
#define ROM_DIAMOND_STEALTH64_864      "roms/video/s3/Diamond Stealth64 Graphics 2000 PCI (S3 Vision864).BIN"
#define ROM_LEADTEK_VISION864          "roms/video/s3/Leadtek WinFast S430 PCI (S3 Vision864).bin"
#define ROM_SPEA_86C964                "roms/video/s3/SPEA V7-Mercury P-64 (S3 Vision964 PCI, BT485).bin"
#define ROM_GENOA_VISION868            "roms/video/s3/Genoa Phantom 64 PCI (S3 Vision868).bin"
#define ROM_MIROVIDEO_VISION868        "roms/video/s3/miroVIDEO 20SD PCI (S3 Vision868).bin"
#define ROM_SPEA_TRIO32                "roms/video/s3/SPEA V7-Mirage P-32 (S3 Trio32 PCI).bin"
#define ROM_DIAMOND_TRIO64V            "roms/video/s3/Diamond Stealth64 Video 2001 (S3 Trio64V+ PCI).bin"
#define ROM_ELSAWIN1K_TRIO64V          "roms/video/s3/ELSA Winner 1000 Trio-V (S3 Trio64V+ PCI).bin"
#define ROM_HERCULES_TRIO64V           "roms/video/s3/Hercules Terminator 64 Video (S3 Trio64V+ PCI).BIN"
#define ROM_MIROMEDIA_TV               "roms/video/s3/miroMEDIA TV (S3 Trio64V+ PCI).rom"
#define ROM_MIRO_TRIO64V               "roms/video/s3/miroVIDEO 22SD (S3 Trio64V+ PCI).BIN"
#define ROM_ACER_TRIO64V2              "roms/video/s3/Acer Win-Artist PV70 (S3 Trio64V2 PCI).bin"
#define ROM_ASUS_TRIO64V2              "roms/video/s3/ASUS PCI-V775V2C (S3 Trio64V2 PCI).bin"

enum {
    S3_NUMBER9_9FX,
    S3_PARADISE_BAHAMAS64,
    S3_DIAMOND_STEALTH64_964,
    S3_PHOENIX_TRIO32,
    S3_PHOENIX_TRIO32_ONBOARD,
    S3_PHOENIX_TRIO64,
    S3_PHOENIX_TRIO64_ONBOARD,
    S3_PHOENIX_VISION864,
    S3_DEC_VISION864,
    S3_DIAMOND_STEALTH64_764,
    S3_SPEA_MIRAGE_86C801,
    S3_SPEA_MIRAGE_86C805,
    S3_PHOENIX_86C801,
    S3_PHOENIX_86C805,
    S3_ORCHID_86C911,
    S3_METHEUS_86C928,
    S3_ELSAWIN1K_86C928,
    S3_ELSAWIN1KPCI_86C928,
    S3_ELSAWIN2K_86C928,
    S3_AMI_86C924,
    S3_TRIO64V2_DX,
    S3_TRIO64V2_DX_ONBOARD,
    S3_STB_POWERGRAPH_64_VIDEO,
    S3_PHOENIX_TRIO64VPLUS,
    S3_PHOENIX_TRIO64VPLUS_ONBOARD,
    S3_CARDEX_TRIO64VPLUS,
    S3_EXPERTCOLOR_DSP3364P,
    S3_DIAMOND_STEALTH_SE,
    S3_DIAMOND_STEALTH_VRAM_911,
    S3_DIAMOND_STEALTH_VRAM_924,
    S3_ELSAWIN2KPROX_964,
    S3_ELSAWIN2KPROX,
    S3_PHOENIX_VISION868,
    S3_MIROVIDEO40SV_ERGO_968,
    S3_MIROCRYSTAL10SD_805,
    S3_SPEA_MIRAGE_P64,
    S3_SPEA_MERCURY_P64V,
    S3_SPEA_MERCURY_P64V_RGB525,
    S3_MIROCRYSTAL20SV_964,
    S3_MIROCRYSTAL20SD_864,
    S3_PHOENIX_VISION968,
    S3_MIROCRYSTAL8S_805,
    S3_NUMBER9_9FX_531,
    S3_NUMBER9_9FX_771,
    S3_SPEA_MERCURY_LITE_PCI,
    S3_86C805_ONBOARD,
    S3_DIAMOND_STEALTH64_968,
    S3_WINNER1000_805,
    S3_ORCHID_86C801,
    S3_DIGITAL_86C805,
    S3_ORCHID_86C805,
    S3_DIAMOND_STEALTH64_864,
    S3_LEADTEK_VISION864,
    S3_SPEA_86C964,
    S3_GENOA_VISION868,
    S3_MIROVIDEO_VISION868,
    S3_SPEA_TRIO32,
    S3_DIAMOND_TRIO64V,
    S3_HERCULES_TRIO64V,
    S3_MIROMEDIA_TV,
    S3_MIRO_TRIO64V,
    S3_ACER_TRIO64V2,
    S3_ASUS_TRIO64V2,
    S3_ELSAWIN1K_TRIO64V,
    S3_USE_CONFIG_BIOS,
    S3_PC9821AP2,
    S3_PC9801_85,
    S3_MELCO_WSN_V2,
    S3_MELCO_WSN_V4
};

enum {
    S3_86C911    = 0x00,
    S3_86C924    = 0x02,
    S3_86C928    = 0x04,
    S3_86C928PCI = 0x06,
    S3_86C801    = 0x07,
    S3_86C805    = 0x08,
    S3_86C805I   = 0x09,
    S3_VISION964 = 0x18,
    S3_VISION968 = 0x20,
    S3_VISION864 = 0x28,
    S3_VISION868 = 0x30,
    S3_TRIO32    = 0x38,
    S3_TRIO64    = 0x40,
    S3_TRIO64V   = 0x48,
    S3_TRIO64V2  = 0x50
};

/* Chips with the CR33/CR35 write-protection locks (CR33 bits 1 and 6,
   CR35 bits 5-4). The 86C928 (pp. 7-3 and 7-5, and the backward
   compatibility setup in section 3.4.2), Vision864/964 and Trio32/64/V+
   books document them. The Vision868/968 and Trio64V2 books describe only
   how those chips differ from the Vision864/964 and the Trio64V+ ("Most
   Vision868 registers operate exactly as their Vision864 counterparts",
   Vision868/968 section 2.1; Trio64V2 section 1.5), and none of them lists
   CR33 or CR35 as changed, so those chips have the locks too. The
   Vision868/968 drop only the CGA and MDA/HGC register sets (sections 12
   and 13 of the Vision864/964 books). The 86C911/924/801/805 are left
   out: there is no primary source for them here. */
#define S3_HAS_CR33_CR35_LOCKS(s3) \
    (((s3)->chip == S3_86C928) || ((s3)->chip == S3_86C928PCI) || ((s3)->chip >= S3_VISION964))

static video_timings_t timing_s3_86c911        = { .type = VIDEO_ISA, .write_b = 4, .write_w = 4, .write_l = 5, .read_b = 20, .read_w = 20, .read_l = 35 };
static video_timings_t timing_s3_86c801        = { .type = VIDEO_ISA, .write_b = 4, .write_w = 4, .write_l = 5, .read_b = 20, .read_w = 20, .read_l = 35 };
static video_timings_t timing_s3_86c805        = { .type = VIDEO_BUS, .write_b = 4, .write_w = 4, .write_l = 5, .read_b = 20, .read_w = 20, .read_l = 35 };
static video_timings_t timing_s3_86c928pci     = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 4, .read_b = 26, .read_w = 26, .read_l = 42 };
static video_timings_t timing_s3_stealth64_vlb = { .type = VIDEO_BUS, .write_b = 2, .write_w = 2, .write_l = 4, .read_b = 26, .read_w = 26, .read_l = 42 };
static video_timings_t timing_s3_stealth64_pci = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 4, .read_b = 26, .read_w = 26, .read_l = 42 };
static video_timings_t timing_s3_vision864_vlb = { .type = VIDEO_BUS, .write_b = 4, .write_w = 4, .write_l = 5, .read_b = 20, .read_w = 20, .read_l = 35 };
static video_timings_t timing_s3_vision864_pci = { .type = VIDEO_PCI, .write_b = 4, .write_w = 4, .write_l = 5, .read_b = 20, .read_w = 20, .read_l = 35 };
static video_timings_t timing_s3_vision868_pci = { .type = VIDEO_PCI, .write_b = 4, .write_w = 4, .write_l = 5, .read_b = 20, .read_w = 20, .read_l = 35 };
static video_timings_t timing_s3_vision964_vlb = { .type = VIDEO_BUS, .write_b = 2, .write_w = 2, .write_l = 4, .read_b = 20, .read_w = 20, .read_l = 35 };
static video_timings_t timing_s3_vision964_pci = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 4, .read_b = 20, .read_w = 20, .read_l = 35 };
static video_timings_t timing_s3_vision968_vlb = { .type = VIDEO_BUS, .write_b = 2, .write_w = 2, .write_l = 4, .read_b = 20, .read_w = 20, .read_l = 35 };
static video_timings_t timing_s3_vision968_pci = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 4, .read_b = 20, .read_w = 20, .read_l = 35 };
static video_timings_t timing_s3_trio32_vlb    = { .type = VIDEO_BUS, .write_b = 4, .write_w = 3, .write_l = 5, .read_b = 26, .read_w = 26, .read_l = 42 };
static video_timings_t timing_s3_trio32_pci    = { .type = VIDEO_PCI, .write_b = 4, .write_w = 3, .write_l = 5, .read_b = 26, .read_w = 26, .read_l = 42 };
static video_timings_t timing_s3_trio64_vlb    = { .type = VIDEO_BUS, .write_b = 3, .write_w = 2, .write_l = 4, .read_b = 25, .read_w = 25, .read_l = 40 };
static video_timings_t timing_s3_trio64_pci    = { .type = VIDEO_PCI, .write_b = 3, .write_w = 2, .write_l = 4, .read_b = 25, .read_w = 25, .read_l = 40 };
static video_timings_t timing_s3_trio64vp_cardex_pci    = { .type = VIDEO_PCI, .write_b = 2, .write_w = 2, .write_l = 3, .read_b = 19, .read_w = 19, .read_l = 30 };

#define FIFO_SIZE       65536
#define FIFO_MASK       (FIFO_SIZE - 1)
#define FIFO_ENTRY_SIZE (1 << 31)

#define FIFO_ENTRIES    (s3->fifo_write_idx - s3->fifo_read_idx)
#define FIFO_FULL       ((s3->fifo_write_idx - s3->fifo_read_idx) >= (FIFO_SIZE - 4))
#define FIFO_EMPTY      (s3->fifo_read_idx == s3->fifo_write_idx)

#define FIFO_TYPE       0xff000000
#define FIFO_ADDR       0x00ffffff

enum {
    FIFO_INVALID     = (0x00 << 24),
    FIFO_WRITE_BYTE  = (0x01 << 24),
    FIFO_WRITE_WORD  = (0x02 << 24),
    FIFO_WRITE_DWORD = (0x03 << 24),
    FIFO_OUT_BYTE    = (0x04 << 24),
    FIFO_OUT_WORD    = (0x05 << 24),
    FIFO_OUT_DWORD   = (0x06 << 24)
};

typedef enum {
    BUILT_IN = 0,
    SC1148X,
    SC1502X,
    STG170X,
    MU9C1880,
    ATT49X,
    ATT498,
    BT48X,
    BT481,
    IBM_RGB,
    S3_SDAC,
    TVP3026
} s3_ramdac_type;

typedef struct {
    uint32_t addr_type;
    uint32_t val;
} fifo_entry_t;

/* The Trio64V+ Local Peripheral Bus in Scenic Highway mode, and in the
   Video 16 and Video 8 In modes for a digitizer on a Scenic/MX2 board. */
typedef struct s3_lpb_t {
    uint32_t mode, intr;
    uint32_t fb[2];
    uint32_t direct_addr, direct_data;
    uint32_t window, offsets;
    uint32_t hmask, vmask, stride;
    uint8_t  gpio;
    bool     read_latched;
    bool     skip_frame;
    int      pending_buffer; /* zero for none, or one plus the buffer index */
} s3_lpb_t;

typedef struct s3_t {
    struct s3_t *reset_state;
    mem_mapping_t linear_mapping;
    mem_mapping_t mmio_mapping;
    mem_mapping_t new_mmio_mapping;

    int elsa_eeprom;
    s3_ramdac_type ramdac_type;

    uint8_t has_bios;
    rom_t   bios_rom;

    svga_t svga;

    uint8_t bank;
    uint8_t ma_ext;   /* Display start bits 19-16 from CR31 bits 5-4 and CR51 bits 1-0. */
    uint8_t ma_ext69; /* CR69, the extended system control register 3. */
    int     width, bpp;

    int chip;
    int pci, vlb;

    uint8_t id, id_ext, id_ext_pci;

    uint8_t int_line;

    int packed_mmio;

    uint32_t linear_base, linear_size;
    uint32_t pc98_window_prefix;
    bool     pc98_window_enabled;
    struct {
        mem_mapping_t mapping;
        uint8_t       index;
        uint8_t       regs[5];
        uint8_t       io_enable;
    } pc98_wab;
    struct {
        mem_mapping_t f0_map;
        mem_mapping_t f1_map;
        mem_mapping_t ebank_map;
        uint8_t       bank_vram;
        uint8_t       bank_mmio;
        uint8_t       mask_53e3;
        uint8_t       reg_54e2;
        uint8_t       mask_54e3;
        uint8_t       reg_55e2;
        uint8_t       reg_55e3;
        uint8_t       reg_58e3;
        uint8_t       fm_ctrl;
        uint8_t       reg_52e2;
        uint8_t       reg_52e3;
        uint8_t       reg_56e2;
        uint8_t       mode;
        uint8_t       reg_57e2;
        uint8_t       snd_id;
        uint8_t       reg_59e2;
        uint8_t       reg_5ae2;
        uint8_t       reg_5ae3;
        uint8_t       reg_5be2;
        uint8_t       pcm_ctrl;
        uint8_t       relay;
        int           maps_added;
        void         *snd;
    } pc98_wsn;

    uint8_t pci_regs[256];

    uint8_t pci_slot;
    uint8_t irq_state;
    int     mx2_inta;
    scenic_mx2_t *mx2;
    s3_lpb_t      lpb;

    uint32_t vram_mask;
    uint8_t  data_available;
    uint16_t port_82ec;

    uint32_t card_type;

    struct
    {
        uint16_t subsys_cntl;
        uint16_t setup_md;
        uint8_t  advfunc_cntl;
        uint16_t cur_y, cur_y2;
        uint16_t cur_x, cur_x2;
        uint16_t destx_overflow;
        uint16_t x2, ropmix;
        uint16_t pat_x, pat_y;
        int16_t  desty_axstp, desty_axstp2;
        int16_t  destx_distp, destx_distp2;
        int16_t  maj_axis_pcnt, maj_axis_pcnt2;
        int16_t  err_term, err_term2;
        uint16_t cmd, cmd2;
        uint16_t short_stroke;
        uint32_t pat_bg_color, pat_fg_color;
        uint32_t bkgd_color;
        uint32_t frgd_color;
        uint32_t wrt_mask;
        uint32_t rd_mask;
        uint32_t color_cmp;
        uint8_t  bkgd_mix;
        uint8_t  frgd_mix;
        uint16_t multifunc_cntl;
        uint16_t multifunc[16];
        uint16_t height;
        uint8_t  pix_trans[4];
        int      ssv_state;
        int      read_sel_reg;
        int      multifunc_phase;

        int16_t  cx, cy;
        int16_t  px, py;
        int16_t  sx, sy;
        int16_t  dx, dy;
        int16_t  xy_count;
        uint32_t src, dest, pattern;

        int poly_cx, poly_cx2;
        int poly_cy, poly_cy2;
        int poly_line_cx;
        int point_1_updated, point_2_updated;
        int poly_x;

        /* The two polygon edges, each stepped as a Bresenham line from its start to its end point. */
        struct {
            int x, y;
            int err, dia, ax, sx, ymaj, left; /* error term, diagonal and axial steps, X direction */
            int end_x, end_y;
        } poly_edge[2];
        int poly_trapezoid; /* 1: 4-point trapezoid, 2: Bresenham trapezoid (edges in either order) */

        uint32_t dat_buf;
        int      dat_count;
        int      b2e8_pix, temp_cnt;
        int      line_wait; /* A textured line waits for data from the CPU */
        int      ssv_len;
        uint8_t  ssv_dir;
        uint8_t  ssv_draw;
    } accel;

    struct {
        uint32_t   nop;
        uint32_t   cntl;
        uint32_t   stretch_filt_const;
        uint32_t   src_dst_step;
        uint32_t   crop;
        uint32_t   src_base, dest_base;
        uint32_t   src, dest;
        int32_t    dda_init_accumulator;
        int32_t    k1, k2;
        int        dm_index;
        int        src_step, dst_step;
        int        sx, sx_backup;
        double     cx, dx;
        int        sx_scale_int;
        double     sx_scale;
        double     sx_scale_dec;
        double     sx_scale_inc;
        double     sx_scale_backup;
        int        dither, host_data, scale_down;
        int        input;
        int        len, start;
        int        odf, idf, yuv;
        uint32_t   mask[(0x1000 + 0x40) / 32];
        int        mask_count, mask_need, line_pending;
        int32_t    idx[0x1000 * 2 + 2];
        ATOMIC_INT busy;
    } videoengine;

    struct
    {
        uint32_t pri_ctrl;
        uint32_t chroma_ctrl;
        uint32_t sec_ctrl;
        uint32_t chroma_upper_bound;
        uint32_t sec_filter;
        uint32_t blend_ctrl;
        uint32_t pri_fb0, pri_fb1;
        uint32_t pri_stride;
        uint32_t buffer_ctrl;
        uint32_t sec_fb0, sec_fb1;
        uint32_t sec_stride;
        uint32_t overlay_ctrl;
        int32_t  k1_vert_scale;
        int32_t  k2_vert_scale;
        int32_t  dda_vert_accumulator;
        int32_t  k1_horiz_scale;
        int32_t  k2_horiz_scale;
        int32_t  dda_horiz_accumulator;
        uint32_t fifo_ctrl;
        uint32_t pri_start;
        uint32_t pri_size;
        uint32_t sec_start;
        uint32_t sec_size;

        int sdif;

        int pri_x, pri_y, pri_w, pri_h;
        int sec_x, sec_y, sec_w, sec_h;

        /* CR67 3-2 = 01b: the secondary stream over a VGA mode background
           (D, E, 10, 12 or 13). The background is the VGA display, at the
           screen origin, and the window follows its scan lines. */
        int vga_bg;
        int vga_line_rep; /* displayed lines per VGA row (double scan) */
    } streams;

    /* Secondary stream line being drawn: source pixels (RGB and stored YUV bytes) and the source pixel of each output
       pixel. */
    uint32_t ovl_pix[2056];
    uint32_t ovl_key[2056];
    int16_t  ovl_map[2056];

    fifo_entry_t fifo[FIFO_SIZE];
    ATOMIC_INT   fifo_read_idx, fifo_write_idx;

    uint8_t fifo_thread_run;

    thread_t *fifo_thread;
    event_t  *wake_fifo_thread;
    event_t  *fifo_not_full_event;

    ATOMIC_INT blitter_busy;
    ATOMIC_INT ge_reset;
    uint64_t blitter_time;

    uint8_t subsys_cntl, subsys_stat;

    uint32_t hwc_fg_col, hwc_bg_col;
    int      hwc_col_stack_fg_pos;
    int      hwc_col_stack_bg_pos;

    int        translate;
    int        enable_8514;
    int        color_16bit;
    int        is_24bpp;
    ATOMIC_INT force_busy;

    uint8_t vse_3c3; /* Trio64V+/V2 Video Subsystem Enable, 3C3h bit 0 */

    bool color_key_enabled;

    uint8_t serialport;
    uint8_t eeprom_inst;
    uint16_t eeprom_data[128];
    void   *i2c, *ddc;

    nmc93cxx_eeprom_t *eeprom;

    int vram;

    void (*accel_start)(int count, int cpu_input, uint32_t mix_dat, uint32_t cpu_dat, void *priv);
} s3_t;

static int
s3_is_pc98_wsn_v(const s3_t *s3)
{
    return s3->card_type == S3_MELCO_WSN_V2 || s3->card_type == S3_MELCO_WSN_V4;
}

static int
s3_is_pc98(const s3_t *s3)
{
    return s3->card_type == S3_PC9821AP2 || s3->card_type == S3_PC9801_85 || s3_is_pc98_wsn_v(s3);
}

#define INT_VSY         (1 << 0)
#define INT_GE_BSY      (1 << 1)
#define INT_FIFO_OVR    (1 << 2)
#define INT_FIFO_EMP    (1 << 3)
#define INT_MASK        0xf

#define S3_LPB_ENABLE         (1 << 0)
#define S3_LPB_MODE_MASK      (7 << 1)
#define S3_LPB_MODE_V16       (1 << 1)
#define S3_LPB_MODE_V8        (2 << 1)
#define S3_LPB_RESET          (1 << 4)
#define S3_LPB_SKIP_FRAMES    (1 << 5)
#define S3_LPB_NO_SWAP        (1 << 6)
#define S3_LPB_CPU_VSYNC      (1 << 11)
#define S3_LPB_CPU_HSYNC      (1 << 12)
#define S3_LPB_INT_FIFO_EMPTY (1 << 0)
#define S3_LPB_INT_LINE       (1 << 1)
#define S3_LPB_INT_FRAME      (1 << 2)
#define S3_LPB_INT_STATUS     0x0f

#define SERIAL_PORT_SCW (1 << 0)
#define SERIAL_PORT_SDW (1 << 1)
#define SERIAL_PORT_SCR (1 << 2)
#define SERIAL_PORT_SDR (1 << 3)

static void s3_updatemapping(s3_t *s3);

static void     s3_accel_write(uint32_t addr, uint8_t val, void *priv);
static void     s3_accel_write_w(uint32_t addr, uint16_t val, void *priv);
static void     s3_accel_write_l(uint32_t addr, uint32_t val, void *priv);
static uint8_t  s3_accel_read(uint32_t addr, void *priv);
static uint16_t s3_accel_read_w(uint32_t addr, void *priv);
static uint32_t s3_accel_read_l(uint32_t addr, void *priv);

static void    s3_out(uint16_t addr, uint8_t val, void *priv);
static uint8_t s3_in(uint16_t addr, void *priv);

static void     s3_accel_out_fifo(s3_t *s3, uint16_t port, uint8_t val);
static void     s3_accel_out(uint16_t port, uint8_t val, void *priv);
static void     s3_accel_out_w(uint16_t port, uint16_t val, void *priv);
static void     s3_accel_out_l(uint16_t port, uint32_t val, void *priv);
static uint8_t  s3_accel_in(uint16_t port, void *priv);
static uint16_t s3_accel_in_w(uint16_t port, void *priv);
static uint32_t s3_accel_in_l(uint16_t port, void *priv);
static uint8_t  s3_pci_read(int func, int addr, int len, void *priv);
static void     s3_pci_write(int func, int addr, int len, uint8_t val, void *priv);
static void     s3_visionx68_video_engine_op(uint32_t cpu_dat, s3_t *s3);
static void     s3_visionx68_video_engine_line(s3_t *s3);
static void     s3_accel_start(int count, int cpu_input, uint32_t mix_dat, uint32_t cpu_dat, void *priv);
static void     s3_short_stroke_start(s3_t *s3, uint8_t ssv);

/* Video Engine pixel formats (8088h bits 22-20 input, 18-16 output): bytes per pixel and, for RGB, each component's
   shift and width (000 RGB 3-3-2, 011 x-8-8-8, 110 5-5-5, 111 5-6-5; 100 YCbCr/YUV 4:2:2 and 101 raw are 16-bit;
   001 and 010 are reserved). */
static const uint8_t s3_ve_bytes[8]    = { 1, 1, 1, 4, 2, 2, 2, 2 };
static const uint8_t s3_ve_shift[8][3] = {
    { 5,  2, 0 },
    { 5,  2, 0 },
    { 5,  2, 0 },
    { 16, 8, 0 },
    { 0,  0, 0 },
    { 0,  0, 0 },
    { 10, 5, 0 },
    { 11, 5, 0 }
};
static const uint8_t s3_ve_width[8][3] = {
    { 3, 3, 2 },
    { 3, 3, 2 },
    { 3, 3, 2 },
    { 8, 8, 8 },
    { 8, 8, 8 },
    { 8, 8, 8 },
    { 5, 5, 5 },
    { 5, 6, 5 }
};
static const uint8_t s3_ve_bayer[8][8] = {
    { 0,  32, 8,  40, 2,  34, 10, 42 },
    { 48, 16, 56, 24, 50, 18, 58, 26 },
    { 12, 44, 4,  36, 14, 46, 6,  38 },
    { 60, 28, 52, 20, 62, 30, 54, 22 },
    { 3,  35, 11, 43, 1,  33, 9,  41 },
    { 51, 19, 59, 27, 49, 17, 57, 25 },
    { 15, 47, 7,  39, 13, 45, 5,  37 },
    { 63, 31, 55, 23, 61, 29, 53, 21 }
};

/* This is needed in order to shorten the obnoxiously long type name. */
#define eep_params_t nmc93cxx_eeprom_params_t

#ifdef ENABLE_S3_LOG
int s3_do_log = ENABLE_S3_LOG;

static void
s3_log(const char *fmt, ...)
{
    va_list ap;

    if (s3_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define s3_log(fmt, ...)
#endif

/*Remap address for chain-4/doubleword style layout.
  These will stay for convenience.*/
static __inline uint32_t
dword_remap(const svga_t *svga, const uint32_t in_addr)
{
    if (svga->packed_chain4 || svga->force_old_addr)
        return in_addr;

    return ((in_addr << 2) & 0x3fff0) | ((in_addr >> 14) & 0xc) | (in_addr & ~0x3fffc);
}

static __inline void
wake_fifo_thread(const s3_t *s3)
{
    thread_set_event(s3->wake_fifo_thread); /*Wake up FIFO thread if moving from idle*/
}

static void
s3_wait_fifo_idle(const s3_t *s3)
{
    while (!FIFO_EMPTY) {
        wake_fifo_thread(s3);
        thread_wait_event(s3->fifo_not_full_event, 1);
    }
}

static void
s3_queue(s3_t *s3, const uint32_t addr, const uint32_t val, const uint32_t type)
{
    fifo_entry_t *fifo = &s3->fifo[s3->fifo_write_idx & FIFO_MASK];

    if (FIFO_FULL) {
        thread_reset_event(s3->fifo_not_full_event);
        if (FIFO_FULL) {
            thread_wait_event(s3->fifo_not_full_event, -1); /*Wait for room in ringbuffer*/
        }
    }

    fifo->val       = val;
    fifo->addr_type = (addr & FIFO_ADDR) | type;

    s3->fifo_write_idx++;

    if (FIFO_ENTRIES > 0xe000 || FIFO_ENTRIES < 8)
        wake_fifo_thread(s3);
}

static void
s3_update_irqs(s3_t *s3)
{
    if (!s3->pci)
        return;

    if (s3->mx2_inta || (s3->lpb.intr & (s3->lpb.intr >> 16) & S3_LPB_INT_STATUS) ||
        (s3->subsys_cntl & s3->subsys_stat & INT_MASK) ||
        ((s3->svga.crtc[0x32] & 0x10) && svga_vert_int_active(&s3->svga)))
        pci_set_irq(s3->pci_slot, PCI_INTA, &s3->irq_state);
    else
        pci_clear_irq(s3->pci_slot, PCI_INTA, &s3->irq_state);
}

static void
s3_vert_int_update(svga_t *svga)
{
    s3_update_irqs((s3_t *) svga->priv);
}

static uint32_t
s3_secondary_addr(const s3_t *s3)
{
    unsigned buffer = (s3->streams.buffer_ctrl >> 1) & 1;

    if (s3->mx2 && (s3->streams.buffer_ctrl & 4))
        buffer ^= (s3->streams.buffer_ctrl >> 4) & 1;
    return buffer ? s3->streams.sec_fb1 : s3->streams.sec_fb0;
}

static bool
s3_lpb_scenic_enabled(const s3_t *s3)
{
    return (s3->lpb.mode & (S3_LPB_ENABLE | S3_LPB_MODE_MASK | S3_LPB_RESET)) == S3_LPB_ENABLE;
}

static void
s3_lpb_frame_end(s3_t *s3)
{
    s3_lpb_t *lpb  = &s3->lpb;
    svga_t   *svga = &s3->svga;

    if (lpb->pending_buffer) {
        s3->streams.buffer_ctrl = (s3->streams.buffer_ctrl & ~0x10) | ((lpb->pending_buffer - 1) << 4);
        lpb->pending_buffer = 0;
    } else if (s3->streams.buffer_ctrl & 0x40)
        s3->streams.buffer_ctrl ^= 0x10;

    if (svga->crtc[0x67] & 0x0c)
        svga->overlay.addr = s3_secondary_addr(s3);
    svga->fullchange = svga->monitor->mon_changeframecount;

    lpb->intr |= S3_LPB_INT_FRAME;
    s3_update_irqs(s3);
}

static void
s3_mx2_frame(void *priv, int width, int height, scenic_mx2_line_fn get_line, void *src)
{
    s3_t     *s3   = priv;
    s3_lpb_t *lpb  = &s3->lpb;
    svga_t   *svga = &s3->svga;
    uint8_t   line[SCENIC_MX2_MAX_WIDTH * 2];
    uint32_t  base = lpb->fb[(s3->streams.buffer_ctrl >> 4) & 1];

    if (!s3_lpb_scenic_enabled(s3))
        return;

    /* Scenic mode receives complete lines. FF24/FF28 apply to video input modes. */
    if (!(lpb->mode & S3_LPB_SKIP_FRAMES) || !lpb->skip_frame) {
        const unsigned byte_swap = (lpb->mode & S3_LPB_NO_SWAP) ? 0 : 1;

        for (int y = 0; y < height; y++) {
            if (lpb->vmask & (1u << (y & 31)))
                continue;

            get_line(src, y, line);
            unsigned bytes = 0;
            for (int x = 0; x < width * 2; x++) {
                if (lpb->hmask & (1u << (x & 31)))
                    continue;
                const uint32_t addr = (base + (bytes++ ^ byte_swap)) & svga->vram_mask;
                svga->vram[addr] = line[x];
                svga->changedvram[addr >> 12] = svga->monitor->mon_changeframecount;
            }
            base += lpb->stride ? lpb->stride : ((bytes + byte_swap) & ~byte_swap);
        }
    }
    lpb->skip_frame = (lpb->mode & S3_LPB_SKIP_FRAMES) && !lpb->skip_frame;
    lpb->intr |= S3_LPB_INT_LINE;
    s3_lpb_frame_end(s3);
}

/* A field from the Scenic/MX2 board's digitizer in Video 16 (a pixel a
   clock) or Video 8 In (a byte a clock): the vertical offset (MMFF28
   24:16) and horizontal offset (11:0, in clocks) clip it, the line and
   byte masks decimate it (a 1 discards), the window (MMFF24) bounds it. */
static void
s3_mx2_video_in(void *priv, int lines, int line_bytes, scenic_mx2_line_fn get_line, void *src)
{
    s3_t       *s3   = priv;
    s3_lpb_t   *lpb  = &s3->lpb;
    svga_t     *svga = &s3->svga;
    const int   mode = lpb->mode & S3_LPB_MODE_MASK;
    uint8_t     line[SCENIC_MX2_MAX_WIDTH * 2];

    if (((lpb->mode & (S3_LPB_ENABLE | S3_LPB_RESET)) != S3_LPB_ENABLE) ||
        ((mode != S3_LPB_MODE_V16) && (mode != S3_LPB_MODE_V8)))
        return;
    if (line_bytes > (int) sizeof(line))
        line_bytes = sizeof(line);

    const int      unit      = (mode == S3_LPB_MODE_V16) ? 2 : 1;
    const int      width     = ((lpb->window & 0xfff) + 2) * unit;
    const int      height    = ((lpb->window >> 16) & 0x1ff) + 1;
    const int      hoff      = (lpb->offsets & 0xfff) * unit;
    const int      voff      = (lpb->offsets >> 16) & 0x1ff;
    const unsigned byte_swap = (lpb->mode & S3_LPB_NO_SWAP) ? 0 : 1;
    uint32_t       base      = lpb->fb[(s3->streams.buffer_ctrl >> 4) & 1];
    int            written   = 0;

    if (!(lpb->mode & S3_LPB_SKIP_FRAMES) || !lpb->skip_frame) {
        for (int l = voff; (l < lines) && (written < height); l++) {
            if (lpb->vmask & (1u << (l & 31)))
                continue; /* the line mask counts from VSYNC */

            get_line(src, l, line);
            unsigned bytes = 0;
            for (int b = 0; (b < width) && ((hoff + b) < line_bytes); b++) {
                if (lpb->hmask & (1u << ((b / unit) & 31)))
                    continue;
                const uint32_t addr = (base + (bytes++ ^ byte_swap)) & svga->vram_mask;
                svga->vram[addr] = line[hoff + b];
                svga->changedvram[addr >> 12] = svga->monitor->mon_changeframecount;
            }
            base += lpb->stride ? lpb->stride : ((bytes + byte_swap) & ~byte_swap);
            written++;
        }
        if (written)
            lpb->intr |= S3_LPB_INT_LINE;
    }
    lpb->skip_frame = (lpb->mode & S3_LPB_SKIP_FRAMES) && !lpb->skip_frame;
    s3_lpb_frame_end(s3);
}

static void
s3_mx2_set_irq(void *priv, int level)
{
    s3_t *s3 = priv;

    s3->mx2_inta = level;
    s3_update_irqs(s3);
}

static bool
s3_lpb_mmio(const s3_t *s3, uint32_t addr)
{
    /* FF20 is the serial port, which also exists without a decoder. */
    return s3->mx2 && (addr >= 0xff00) && (addr <= 0xff5c) && (addr != 0xff20);
}

static uint32_t
s3_lpb_read(s3_t *s3, uint32_t addr)
{
    s3_lpb_t *lpb = &s3->lpb;

    switch (addr) {
        case 0xff00:
            return lpb->mode;
        case 0xff04: /* eight slots available and all FIFOs empty */
            return 0x40201008;
        case 0xff08:
            return lpb->intr;
        case 0xff0c:
        case 0xff10:
            return lpb->fb[(addr - 0xff0c) >> 2];
        case 0xff14:
            return lpb->direct_addr;
        case 0xff18:
            /* Also accept a read without a preceding MMFF18 trigger, as on ViRGE. */
            if (!lpb->read_latched && s3_lpb_scenic_enabled(s3) && (lpb->direct_addr >> 21) == 1) {
                lpb->direct_data = scenic_mx2_direct_read(s3->mx2, lpb->direct_addr);
                lpb->read_latched = true;
            }
            return lpb->direct_data;
        case 0xff1c:
            return s3->pci ? lpb->gpio | 0xf0 : 0;
        case 0xff24:
            return lpb->window;
        case 0xff28:
            return lpb->offsets;
        case 0xff2c:
            return lpb->hmask;
        case 0xff30:
            return lpb->vmask;
        case 0xff34:
            return lpb->stride;
        default:
            return 0;
    }
}

static void
s3_lpb_write(s3_t *s3, uint32_t addr, uint32_t val, uint32_t mask)
{
    s3_lpb_t *lpb = &s3->lpb;

    switch (addr) {
        case 0xff00:
            if (val & S3_LPB_RESET) {
                lpb->skip_frame = false;
                lpb->read_latched = false;
                lpb->pending_buffer = 0;
                lpb->intr &= ~S3_LPB_INT_STATUS;
            }
            /* Mask reserved bits and the write-only CPU sync and load commands. */
            lpb->mode = ((lpb->mode & ~mask) | val) & 0x0763067f;
            if (val & S3_LPB_CPU_HSYNC)
                lpb->intr |= S3_LPB_INT_LINE;
            if (val & S3_LPB_CPU_VSYNC)
                s3_lpb_frame_end(s3);
            s3_update_irqs(s3);
            break;
        case 0xff08:
            lpb->intr &= ~(val & S3_LPB_INT_STATUS);
            lpb->intr = (lpb->intr & ~(mask & 0x010f0000)) | (val & 0x010f0000);
            s3_update_irqs(s3);
            break;
        case 0xff0c:
        case 0xff10: {
            uint32_t *fb = &lpb->fb[(addr - 0xff0c) >> 2];
            *fb = ((*fb & ~mask) | val) & 0x3ffff8;
            break;
        }
        case 0xff14:
            lpb->direct_addr = ((lpb->direct_addr & ~mask) | val) & 0xffffff;
            lpb->read_latched = false;
            break;
        case 0xff18:
            lpb->direct_data = (lpb->direct_data & ~mask) | val;
            lpb->read_latched = false;
            if (s3_lpb_scenic_enabled(s3) && (mask & 0xff000000)) {
                switch (lpb->direct_addr >> 21) {
                    case 0:
                        scenic_mx2_direct_write(s3->mx2, lpb->direct_addr, lpb->direct_data);
                        break;
                    case 1:
                        lpb->direct_data = scenic_mx2_direct_read(s3->mx2, lpb->direct_addr);
                        lpb->read_latched = true;
                        break;
                    default:
                        break;
                }
            }
            break;
        case 0xff1c:
            if (s3->pci && (mask & 0xff))
                lpb->gpio = val & 0x0f;
            break;
        case 0xff24:
            lpb->window = ((lpb->window & ~mask) | val) & 0x01ff0fff;
            break;
        case 0xff28:
            lpb->offsets = ((lpb->offsets & ~mask) | val) & 0x01ff0fff;
            break;
        case 0xff2c:
            lpb->hmask = (lpb->hmask & ~mask) | val;
            break;
        case 0xff30:
            lpb->vmask = (lpb->vmask & ~mask) | val;
            break;
        case 0xff34:
            lpb->stride = ((lpb->stride & ~mask) | val) & 0xfff;
            break;
        case 0xff40 ... 0xff5c:
            if ((mask == 0xffffffff) && s3_lpb_scenic_enabled(s3)) {
                scenic_mx2_burst_write(s3->mx2, val);
                lpb->intr |= S3_LPB_INT_FIFO_EMPTY;
                s3_update_irqs(s3);
            }
            break;
        default:
            break;
    }
}

#define WRITE8(addr, var, val)                        \
    switch ((addr) &3) {                              \
        case 0:                                       \
            var = (var & 0xffffff00) | (val);         \
            break;                                    \
        case 1:                                       \
            var = (var & 0xffff00ff) | ((val) << 8);  \
            break;                                    \
        case 2:                                       \
            var = (var & 0xff00ffff) | ((val) << 16); \
            break;                                    \
        case 3:                                       \
            var = (var & 0x00ffffff) | ((val) << 24); \
            break;                                    \
    }

/*86C911/924-style 15/16/24bpp (CR43 bit 3 with an 8-bit engine pixel length): the engine stays
  8 bits per pixel and sees a 2048 byte wide surface. X bit 10 selects the byte of each 16-bit
  pixel and X bits 9-0 the pixel, so the driver issues every operation twice: at X with the low
  bytes of the colours, then at X + 0x400 (clip rectangle included) with the high bytes. The
  colour, mask and compare registers are 8 bits wide; the upper byte of a word write is ignored.*/
static __inline int
s3_accel_16bit_lanes(const s3_t *s3)
{
    return (s3->bpp == 0) && s3->color_16bit;
}

static __inline uint32_t
s3_accel_addr(const s3_t *s3, uint32_t addr)
{
    if (s3_accel_16bit_lanes(s3))
        return (addr & ~0x7ff) | ((addr & 0x3ff) << 1) | ((addr >> 10) & 1);

    return addr;
}

/* The early chips pack enhanced 16-color pixels in VRAM and CPU transfers. */
static __inline int
s3_accel_packed4(const s3_t *s3)
{
    return !s3->color_16bit && (s3->svga.crtc[0x31] & 0x08) &&
           (s3->accel.advfunc_cntl & 0x01) && !(s3->svga.crtc[0x3a] & 0x10);
}

static __inline uint32_t
s3_accel_read_pixel(const s3_t *s3, uint32_t addr)
{
    if (s3_accel_packed4(s3))
        return (s3->svga.vram[(addr >> 1) & s3->vram_mask] >> ((addr & 1) ? 0 : 4)) & 0x0f;

    return s3->svga.vram[s3_accel_addr(s3, addr) & s3->vram_mask];
}

static __inline void
s3_accel_write_pixel(s3_t *s3, uint32_t addr, uint8_t color)
{
    if (s3_accel_packed4(s3)) {
        int shift = (addr & 1) ? 0 : 4;
        addr = (addr >> 1) & s3->vram_mask;
        s3->svga.vram[addr] = (s3->svga.vram[addr] & ~(0x0f << shift)) | ((color & 0x0f) << shift);
    } else {
        addr = s3_accel_addr(s3, addr) & s3->vram_mask;
        s3->svga.vram[addr] = color;
    }
    s3->svga.changedvram[addr >> 12] = s3->svga.monitor->mon_changeframecount;
}

/*The scissors compare the pixel (X bits 9-0) only: some drivers keep the clip rectangle
  at 0-1023 for both passes, others shift it by 0x400 along with X.*/
static __inline int
s3_accel_clip_x(const s3_t *s3, int x)
{
    if (s3_accel_16bit_lanes(s3))
        return x & 0x3ff;

    return x;
}

/*Scissors test. With external clipping (MULT_MISC bit 5) only pixels outside the
  clipping rectangle are drawn.*/
static __inline int
s3_accel_clip(const s3_t *s3, int x, int y, int clip_l, int clip_r, int clip_t, int clip_b)
{
    const int inside = (x >= clip_l) && (x <= clip_r) && (y >= clip_t) && (y <= clip_b);

    return (s3->accel.multifunc[0xe] & 0x20) ? !inside : inside;
}

static __inline uint32_t
s3_accel_read_transfer(const s3_t *s3, uint32_t addr, int offset)
{
    if (s3_accel_packed4(s3)) {
        addr += offset * 2;
        return (s3_accel_read_pixel(s3, addr) << 4) | s3_accel_read_pixel(s3, addr + 1);
    }
    return s3_accel_read_pixel(s3, addr + offset);
}

#define READ_PIXTRANS_BYTE_IO(n) \
    s3->accel.pix_trans[n] = s3_accel_read_transfer(s3, (s3->accel.dest + s3->accel.cx) * x_mul, n * x_mul);

#define READ_PIXTRANS_BYTE_MM \
    temp = s3_accel_read_transfer(s3, s3->accel.dest + (s3->accel.cx * x_mul), 0);

#define READ_PIXTRANS_WORD                                                                                                      \
    if (s3->bpp == 0) {                                                                                                         \
        temp = s3_accel_read_transfer(s3, s3->accel.dest + (s3->accel.cx * x_mul), 0);                                 \
        temp |= (s3_accel_read_transfer(s3, s3->accel.dest + (s3->accel.cx * x_mul), x_mul) << 8);                     \
    } else                                                                                                                      \
        temp = *(uint16_t *)&vram[(s3->accel.dest + (s3->accel.cx * x_mul)) & s3->vram_mask];

#define READ_PIXTRANS_LONG                                                                                                      \
    if (s3->bpp == 0) {                                                                                                         \
        temp = s3_accel_read_transfer(s3, s3->accel.dest + (s3->accel.cx * x_mul), 0);                                 \
        temp |= (s3_accel_read_transfer(s3, s3->accel.dest + (s3->accel.cx * x_mul), x_mul) << 8);                     \
        temp |= (s3_accel_read_transfer(s3, s3->accel.dest + (s3->accel.cx * x_mul), 2 * x_mul) << 16);                \
        temp |= (s3_accel_read_transfer(s3, s3->accel.dest + (s3->accel.cx * x_mul), 3 * x_mul) << 24);                \
    } else if (s3->bpp == 1) {                                                                                                  \
        temp = *(uint16_t *)&vram[(s3->accel.dest + (s3->accel.cx * x_mul)) & s3->vram_mask];                                   \
        temp |= (*(uint16_t *)&vram[(s3->accel.dest + ((s3->accel.cx + 2) * x_mul)) & s3->vram_mask] << 16);                    \
    } else if (s3->bpp == 2) {                                                                           \
        temp = (*(uint32_t *) &vram[(s3->accel.dest + (s3->accel.cx * x_mul)) & s3->vram_mask]) & 0xffffff;                     \
    } else                                                                                                                      \
        temp = *(uint32_t *)&vram[(s3->accel.dest + (s3->accel.cx * x_mul)) & s3->vram_mask];

static int
s3_cpu_src(s3_t *s3)
{
    if (!(s3->accel.cmd & 0x100))
        return 0;

    if (s3->chip >= S3_VISION964)
        return 1;

    if (s3->accel.cmd & 1)
        return 1;

    return 0;
}

static int
s3_cpu_dest(s3_t *s3)
{
    if (!(s3->accel.cmd & 0x100))
        return 0;

    if (s3->chip >= S3_VISION964)
        return 0;

    if (s3->accel.cmd & 1)
        return 0;

    return 1;
}

static int
s3_enable_fifo(s3_t *s3)
{
    const svga_t *svga = &s3->svga;

    if ((s3->chip == S3_TRIO32) || (s3->chip == S3_TRIO64) || (s3->chip == S3_TRIO64V) || (s3->chip == S3_TRIO64V2) || (s3->chip == S3_VISION864) || (s3->chip == S3_VISION964) || (s3->chip == S3_VISION968) || (s3->chip == S3_VISION868))
        return 1; /* FIFO always enabled on these chips. */

    return !!((svga->crtc[0x40] & 0x08) || (s3->accel.advfunc_cntl & 0x40));
}

static void
s3_accel_out_pixtrans_w(s3_t *s3, uint16_t val)
{
    const svga_t *svga = &s3->svga;

    if (s3->accel.cmd & 0x100) {
        s3_log("S3 PIXTRANS_W write: cmd=%03x, pixelcntl=%02x, frgdmix=%02x, bkgdmix=%02x, "
               "curx=%d, val=%04x.\n", s3->accel.cmd, s3->accel.multifunc[0x0a],
               s3->accel.frgd_mix, s3->accel.bkgd_mix, s3->accel.cur_x, val);
        switch (s3->accel.cmd & 0x600) {
            case 0x000:
                if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                    if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                        if (s3->accel.cmd & 0x1000)
                            val = (val >> 8) | (val << 8);

                        s3->accel_start(8, 1, val | (val << 16), 0, s3);
                    } else
                        s3->accel_start(1, 1, 0xffffffff, val | (val << 16), s3);
                } else
                    s3->accel_start(1, 1, 0xffffffff, val | (val << 16), s3);
                break;
            case 0x200:
                if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                    if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                        if (s3->accel.cmd & 0x1000)
                            val = (val >> 8) | (val << 8);

                        s3->accel_start(16, 1, val | (val << 16), 0, s3);
                    } else
                        s3->accel_start(2, 1, 0xffffffff, val | (val << 16), s3);
                } else
                    s3->accel_start(2, 1, 0xffffffff, val | (val << 16), s3);
                break;
            case 0x400:
                if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                    if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                        if (s3->accel.cmd & 0x1000)
                            val = (val >> 8) | (val << 8);

                        if (svga->crtc[0x53] & 0x08)
                            s3->accel_start(32, 1, val | (val << 16), 0, s3);
                        else
                            s3->accel_start(16, 1, val | (val << 16), 0, s3);
                    } else
                        s3->accel_start(4, 1, 0xffffffff, val | (val << 16), s3);
                } else
                    s3->accel_start(4, 1, 0xffffffff, val | (val << 16), s3);
                break;
            case 0x600:
                if (s3->chip == S3_TRIO32 || s3->chip == S3_VISION968 || s3->chip == S3_VISION868 || s3->chip >= S3_TRIO64V) {
                    if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                        if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                            if (s3->accel.cmd & 0x1000)
                                val = (val >> 8) | (val << 8);
                            s3->accel_start(8, 1, (val >> 8) & 0xff, 0, s3);
                            s3->accel_start(8, 1, val & 0xff, 0, s3);
                        }
                    }
                }
                break;

            default:
                break;
        }
    }
}

static void
s3_accel_out_pixtrans_l(s3_t *s3, uint32_t val)
{
    if (s3->accel.cmd & 0x100) {
        switch (s3->accel.cmd & 0x600) {
            case 0x000:
                if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                    if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                        if (s3->accel.cmd & 0x1000)
                            val = ((val & 0xff00ff00) >> 8) | ((val & 0x00ff00ff) << 8);

                        s3->accel_start(8, 1, val, 0, s3);
                        s3->accel_start(8, 1, val >> 16, 0, s3);
                    } else {
                        s3->accel_start(1, 1, 0xffffffff, val, s3);
                        s3->accel_start(1, 1, 0xffffffff, val >> 16, s3);
                    }
                } else {
                    s3->accel_start(1, 1, 0xffffffff, val, s3);
                    s3->accel_start(1, 1, 0xffffffff, val >> 16, s3);
                }
                break;
            case 0x200:
                if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                    if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                        if (s3->accel.cmd & 0x1000)
                            val = ((val & 0xff00ff00) >> 8) | ((val & 0x00ff00ff) << 8);

                        s3->accel_start(16, 1, val, 0, s3);
                        s3->accel_start(16, 1, val >> 16, 0, s3);
                    } else {
                        s3->accel_start(2, 1, 0xffffffff, val, s3);
                        s3->accel_start(2, 1, 0xffffffff, val >> 16, s3);
                    }
                } else {
                    s3->accel_start(2, 1, 0xffffffff, val, s3);
                    s3->accel_start(2, 1, 0xffffffff, val >> 16, s3);
                }
                break;
            case 0x400:
                if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                    if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                        if (s3->accel.cmd & 0x1000)
                            val = ((val & 0xff000000) >> 24) | ((val & 0x00ff0000) >> 8) | ((val & 0x0000ff00) << 8) | ((val & 0x000000ff) << 24);

                        s3->accel_start(32, 1, val, 0, s3);
                    } else
                        s3->accel_start(4, 1, 0xffffffff, val, s3);
                } else
                    s3->accel_start(4, 1, 0xffffffff, val, s3);
                break;
            case 0x600:
                if ((s3->chip == S3_TRIO32) || (s3->chip == S3_VISION968) || (s3->chip == S3_VISION868) || (s3->chip >= S3_TRIO64V)) {
                    if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                        if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                            if (s3->accel.cmd & 0x1000)
                                val = ((val & 0xff000000) >> 24) | ((val & 0x00ff0000) >> 8) | ((val & 0x0000ff00) << 8) | ((val & 0x000000ff) << 24);

                            s3->accel_start(8, 1, (val >> 24) & 0xff, 0, s3);
                            s3->accel_start(8, 1, (val >> 16) & 0xff, 0, s3);
                            s3->accel_start(8, 1, (val >> 8) & 0xff, 0, s3);
                            s3->accel_start(8, 1, val & 0xff, 0, s3);
                        }
                    }
                }
                break;

            default:
                break;
        }
    }
}

/* Besides from PIX_TRANS, a textured line takes its pattern from a write to COLOR_CMP, "repeated an
   appropriate number of times to render the textured line" (86C928 11.3.2, p. 11-4). The later books
   don't have it, but a real Trio64V+ does it too, with BUS SIZE bits (8, 16 or 32) of the write. */
static void
s3_accel_line_pattern(s3_t *s3, uint32_t val)
{
    if ((s3->chip < S3_86C928) || ((s3->accel.multifunc[0xa] & 0xc0) != 0x80) || ((s3->accel.cmd & 0xe902) != 0x2102) || ((s3->accel.cmd & 0x600) == 0x600))
        return;

    for (int i = 0; s3->accel.line_wait && (i < 4096); i++) { /* Each pass draws one pixel or more */
        if (s3->accel.cmd & 0x400)
            s3_accel_out_pixtrans_l(s3, val);
        else
            s3_accel_out_pixtrans_w(s3, val);
    }
}

static void
s3_accel_out_fifo(s3_t *s3, uint16_t port, uint8_t val)
{
    svga_t *svga = &s3->svga;

    switch (port) {
        case 0x8148:
        case 0x82e8:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x.\n", CS, cpu_state.pc, port, val);
            s3->accel.cur_y        = (s3->accel.cur_y & 0xf00) | val;
            s3->accel.poly_cy      = s3->accel.cur_y;
            break;
        case 0x8149:
        case 0x82e9:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x.\n", CS, cpu_state.pc, port, val);
            s3->accel.cur_y        = (s3->accel.cur_y & 0xff) | ((val & 0x0f) << 8);
            s3->accel.poly_cy      = s3->accel.cur_y;
            break;
        case 0x814a:
        case 0x82ea:
            s3->accel.cur_y2   = (s3->accel.cur_y2 & 0xf00) | val;
            s3->accel.poly_cy2 = s3->accel.cur_y2;
            break;
        case 0x814b:
        case 0x82eb:
            s3->accel.cur_y2   = (s3->accel.cur_y2 & 0xff) | ((val & 0x0f) << 8);
            s3->accel.poly_cy2 = s3->accel.cur_y2;
            break;

        case 0x8548:
        case 0x86e8:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x.\n", CS, cpu_state.pc, port, val);
            s3->accel.cur_x = (s3->accel.cur_x & 0xf00) | val;
            s3->accel.poly_cx = s3->accel.cur_x << 20;
            s3->accel.poly_x = s3->accel.poly_cx >> 20;
            break;
        case 0x8549:
        case 0x86e9:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x.\n", CS, cpu_state.pc, port, val);
            s3->accel.cur_x        = (s3->accel.cur_x & 0xff) | ((val & 0x0f) << 8);
            s3->accel.poly_cx = s3->accel.poly_x = s3->accel.cur_x << 20;
            s3->accel.poly_x = s3->accel.poly_cx >> 20;
            break;
        case 0x854a:
        case 0x86ea:
            s3->accel.cur_x2   = (s3->accel.cur_x2 & 0xf00) | val;
            s3->accel.poly_cx2 = s3->accel.cur_x2 << 20;
            break;
        case 0x854b:
        case 0x86eb:
            s3->accel.cur_x2   = (s3->accel.cur_x2 & 0xff) | ((val & 0x0f) << 8);
            s3->accel.poly_cx2 = s3->accel.cur_x2 << 20;
            break;

        case 0xcae8:
        case 0x8948:
        case 0x8ae8:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x.\n", CS, cpu_state.pc, port, val);
            s3->accel.desty_axstp     = (int16_t) ((s3->accel.desty_axstp & 0x3f00) | val);
            s3->accel.point_1_updated = 1;
            break;
        case 0xcae9:
        case 0x8949:
        case 0x8ae9:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x.\n", CS, cpu_state.pc, port, val);
            s3->accel.desty_axstp = (int16_t) ((s3->accel.desty_axstp & 0xff) | ((val & 0x3f) << 8));
            if (val & 0x20)
                s3->accel.desty_axstp |= ~0x3fff;

            s3->accel.point_1_updated = 1;
            break;
        case 0x894a:
        case 0x8aea:
            s3->accel.desty_axstp2    = (int16_t) ((s3->accel.desty_axstp2 & 0x3f00) | val);
            s3->accel.point_2_updated = 1;
            break;
        case 0x849b:
        case 0x8aeb:
            s3->accel.desty_axstp2 = (int16_t) ((s3->accel.desty_axstp2 & 0xff) | ((val & 0x3f) << 8));
            if (val & 0x20)
                s3->accel.desty_axstp2 |= ~0x3fff;

            s3->accel.point_2_updated = 1;
            break;

        case 0x8d48:
        case 0x8ee8:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x.\n", CS, cpu_state.pc, port, val);
            s3->accel.destx_distp     = (int16_t) ((s3->accel.destx_distp & 0x3f00) | val);
            s3->accel.destx_overflow  = (s3->accel.destx_overflow & 0xff00) | val;
            s3->accel.point_1_updated = 1;
            break;
        case 0x8d49:
        case 0x8ee9:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x.\n", CS, cpu_state.pc, port, val);
            s3->accel.destx_distp = (int16_t) ((s3->accel.destx_distp & 0xff) | ((val & 0x3f) << 8));
            s3->accel.destx_overflow  = (s3->accel.destx_overflow & 0xff) | (val << 8);
            if (val & 0x20)
                s3->accel.destx_distp |= ~0x3fff;

            s3->accel.point_1_updated = 1;
            break;
        case 0x8d4a:
        case 0x8eea:
            s3->accel.x2              = (s3->accel.x2 & 0xf00) | val;
            s3->accel.destx_distp2    = (int16_t) ((s3->accel.destx_distp2 & 0x3f00) | val);
            s3->accel.point_2_updated = 1;
            break;
        case 0x8d4b:
        case 0x8eeb:
            s3->accel.x2           = (s3->accel.x2 & 0xff) | ((val & 0x0f) << 8);
            s3->accel.destx_distp2 = (int16_t) ((s3->accel.destx_distp2 & 0xff) | ((val & 0x3f) << 8));
            if (val & 0x20)
                s3->accel.destx_distp2 |= ~0x3fff;

            s3->accel.point_2_updated = 1;
            break;

        case 0x9148:
        case 0x92e8:
            s3->accel.err_term = (int16_t)((s3->accel.err_term & 0x3f00) | val);
            break;
        case 0x9149:
        case 0x92e9:
            s3->accel.err_term = (int16_t) ((s3->accel.err_term & 0xff) | ((val & 0x3f) << 8));
            if (val & 0x20)
                s3->accel.err_term |= ~0x1fff;
            break;
        case 0x914a:
        case 0x92ea:
            s3->accel.err_term2 = (int16_t) ((s3->accel.err_term2 & 0x3f00) | val);
            break;
        case 0x914b:
        case 0x92eb:
            s3->accel.err_term2 = (int16_t) ((s3->accel.err_term2 & 0xff) | ((val & 0x3f) << 8));
            if (val & 0x20)
                s3->accel.err_term2 |= ~0x1fff;
            break;

        case 0x9548:
        case 0x96e8:
            s3->accel.maj_axis_pcnt = (int16_t) ((s3->accel.maj_axis_pcnt & 0xf00) | val);
            break;
        case 0x9459:
        case 0x96e9:
            s3->accel.maj_axis_pcnt = (int16_t) ((s3->accel.maj_axis_pcnt & 0xff) | ((val & 0x0f) << 8));
            s3_log("[%04X:%08X] OUT PORTB=%04x, valmajx=%d.\n", CS, cpu_state.pc, port - 1, s3->accel.maj_axis_pcnt);
            break;
        case 0x954a:
        case 0x96ea:
            s3->accel.maj_axis_pcnt2 = (int16_t) ((s3->accel.maj_axis_pcnt2 & 0xf00) | val);
            break;
        case 0x954b:
        case 0x96eb:
            s3->accel.maj_axis_pcnt2 = (int16_t) ((s3->accel.maj_axis_pcnt2 & 0xff) | ((val & 0x0f) << 8));
            break;

        case 0x9948:
        case 0x9ae8:
            s3->accel.cmd      = (s3->accel.cmd & 0xff00) | val;
            s3->data_available = 0;
            s3->accel.b2e8_pix = 0;
            break;
        case 0x9949:
        case 0x9ae9:
            s3->accel.cmd       = (s3->accel.cmd & 0xff) | (val << 8);
            s3->accel.ssv_state = 0;
            if (s3->bpp == 3) {
                s3_log("Command Misc1=%04x.\n", s3->accel.multifunc[0xe]);
                if (!(s3->accel.multifunc[0xe] & 0x200))
                    s3->accel.multifunc[0xe] &= ~0x10;
            }
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%04x.\n", CS, cpu_state.pc, port - 1, s3->accel.cmd);
            s3->accel_start(-1, 0, 0xffffffff, 0, s3);
            break;

        case 0x994a:
        case 0x9aea:
            s3->accel.cmd2 = (s3->accel.cmd2 & 0xff00) | val;
            break;
        case 0x994b:
        case 0x9aeb:
            s3->accel.cmd2 = (s3->accel.cmd2 & 0xff) | (val << 8);
            break;

        case 0x9d48:
        case 0x9ee8:
            s3->accel.short_stroke = (s3->accel.short_stroke & 0xff00) | val;
            break;
        case 0x9d49:
        case 0x9ee9:
            s3->accel.short_stroke = (s3->accel.short_stroke & 0xff) | (val << 8);
            s3->accel.ssv_state    = 1;

            s3->accel.cx = (int16_t) (s3->accel.cur_x & 0xfff);
            s3->accel.cy = (int16_t) (s3->accel.cur_y & 0xfff);

            if (s3->accel.cmd & 0x1000) {
                s3_short_stroke_start(s3, s3->accel.short_stroke & 0xff);
                s3_short_stroke_start(s3, s3->accel.short_stroke >> 8);
            } else {
                s3_short_stroke_start(s3, s3->accel.short_stroke >> 8);
                s3_short_stroke_start(s3, s3->accel.short_stroke & 0xff);
            }
            break;

        case 0xa148:
        case 0xa2e8:
            s3_log("[%04X:%08X] OUT PORTB=%04x (Background Color), val=%02x.\n", CS, cpu_state.pc, port, val);
            if (s3->bpp == 3) {
                if ((s3->chip >= S3_86C928) && (s3->chip < S3_VISION964)) {
                    if (s3->accel.multifunc[0xe] & 0x10)
                        s3->accel.bkgd_color = (s3->accel.bkgd_color & ~0x00ff0000) | (val << 16);
                    else
                        s3->accel.bkgd_color = (s3->accel.bkgd_color & ~0x000000ff) | val;
                } else if (s3->chip >= S3_VISION964) {
                    if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                        s3->accel.bkgd_color = (s3->accel.bkgd_color & ~0x00ff0000) | (val << 16);
                    else
                        s3->accel.bkgd_color = (s3->accel.bkgd_color & ~0x000000ff) | val;
                }
            } else
                s3->accel.bkgd_color = (s3->accel.bkgd_color & ~0x000000ff) | val;
            break;
        case 0xa149:
        case 0xa2e9:
            s3_log("[%04X:%08X] OUT PORTB=%04x (Background Color), val=%02x.\n", CS, cpu_state.pc, port, val);
            if (s3->bpp == 3) {
                if ((s3->chip >= S3_86C928) && (s3->chip < S3_VISION964)) {
                    if (s3->accel.multifunc[0xe] & 0x10)
                        s3->accel.bkgd_color = (s3->accel.bkgd_color & ~0xff000000) | (val << 24);
                    else
                        s3->accel.bkgd_color = (s3->accel.bkgd_color & ~0x0000ff00) | (val << 8);

                    s3->accel.multifunc[0xe] ^= 0x10;
                } else if (s3->chip >= S3_VISION964) {
                    if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                        s3->accel.bkgd_color = (s3->accel.bkgd_color & ~0xff000000) | (val << 24);
                    else
                        s3->accel.bkgd_color = (s3->accel.bkgd_color & ~0x0000ff00) | (val << 8);

                    if (!(s3->accel.multifunc[0xe] & 0x200))
                        s3->accel.multifunc[0xe] ^= 0x10;
                }
            } else {
                s3->accel.bkgd_color = (s3->accel.bkgd_color & ~0x0000ff00) | (val << 8);

                if ((s3->chip >= S3_86C928) && (s3->chip < S3_VISION964))
                    s3->accel.multifunc[0xe] ^= 0x10;
                else if (s3->chip >= S3_VISION964) {
                    if (!(s3->accel.multifunc[0xe] & 0x200))
                        s3->accel.multifunc[0xe] ^= 0x10;
                }
            }
            break;
        case 0xa14a:
        case 0xa2ea:
            if (s3->chip >= S3_VISION964) {
                if (s3->accel.multifunc[0xe] & 0x200)
                    s3->accel.bkgd_color = (s3->accel.bkgd_color & ~0x00ff0000) | (val << 16);
                else if (s3->bpp == 3) {
                    if (s3->accel.multifunc[0xe] & 0x10)
                        s3->accel.bkgd_color = (s3->accel.bkgd_color & ~0x00ff0000) | (val << 16);
                    else
                        s3->accel.bkgd_color = (s3->accel.bkgd_color & ~0x000000ff) | val;
                }
            }
            break;
        case 0xa14b:
        case 0xa2eb:
            if (s3->chip >= S3_VISION964) {
                if (s3->accel.multifunc[0xe] & 0x200)
                    s3->accel.bkgd_color = (s3->accel.bkgd_color & ~0xff000000) | (val << 24);
                else if (s3->bpp == 3) {
                    if (s3->accel.multifunc[0xe] & 0x10)
                        s3->accel.bkgd_color = (s3->accel.bkgd_color & ~0xff000000) | (val << 24);
                    else
                        s3->accel.bkgd_color = (s3->accel.bkgd_color & ~0x0000ff00) | (val << 8);

                    s3->accel.multifunc[0xe] ^= 0x10;
                }
            }
            break;

        case 0xa548:
        case 0xa6e8:
            s3_log("[%04X:%08X] OUT PORTB=%04x (Foreground Color), val=%02x.\n", CS, cpu_state.pc, port, val);
            if (s3->bpp == 3) {
                if ((s3->chip >= S3_86C928) && (s3->chip < S3_VISION964)) {
                    if (s3->accel.multifunc[0xe] & 0x10)
                        s3->accel.frgd_color = (s3->accel.frgd_color & ~0x00ff0000) | (val << 16);
                    else
                        s3->accel.frgd_color = (s3->accel.frgd_color & ~0x000000ff) | val;
                } else if (s3->chip >= S3_VISION964) {
                    if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                        s3->accel.frgd_color = (s3->accel.frgd_color & ~0x00ff0000) | (val << 16);
                    else
                        s3->accel.frgd_color = (s3->accel.frgd_color & ~0x000000ff) | val;
                }
            } else
                s3->accel.frgd_color = (s3->accel.frgd_color & ~0x000000ff) | val;
            break;
        case 0xa549:
        case 0xa6e9:
            if (s3->bpp == 3) {
                if ((s3->chip >= S3_86C928) && (s3->chip < S3_VISION964)) {
                    if (s3->accel.multifunc[0xe] & 0x10)
                        s3->accel.frgd_color = (s3->accel.frgd_color & ~0xff000000) | (val << 24);
                    else
                        s3->accel.frgd_color = (s3->accel.frgd_color & ~0x0000ff00) | (val << 8);

                    s3->accel.multifunc[0xe] ^= 0x10;
                } else if (s3->chip >= S3_VISION964) {
                    if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                        s3->accel.frgd_color = (s3->accel.frgd_color & ~0xff000000) | (val << 24);
                    else
                        s3->accel.frgd_color = (s3->accel.frgd_color & ~0x0000ff00) | (val << 8);

                    if (!(s3->accel.multifunc[0xe] & 0x200))
                        s3->accel.multifunc[0xe] ^= 0x10;
                }
            } else {
                s3->accel.frgd_color = (s3->accel.frgd_color & ~0x0000ff00) | (val << 8);

                if ((s3->chip >= S3_86C928) && (s3->chip < S3_VISION964))
                    s3->accel.multifunc[0xe] ^= 0x10;
                else if (s3->chip >= S3_VISION964) {
                    if (!(s3->accel.multifunc[0xe] & 0x200))
                        s3->accel.multifunc[0xe] ^= 0x10;
                }
            }
            break;
        case 0xa54a:
        case 0xa6ea:
            if (s3->chip >= S3_VISION964) {
                if (s3->accel.multifunc[0xe] & 0x200)
                    s3->accel.frgd_color = (s3->accel.frgd_color & ~0x00ff0000) | (val << 16);
                else if (s3->bpp == 3) {
                    if ((s3->accel.multifunc[0xe] & 0x10))
                        s3->accel.frgd_color = (s3->accel.frgd_color & ~0x00ff0000) | (val << 16);
                    else
                        s3->accel.frgd_color = (s3->accel.frgd_color & ~0x000000ff) | val;
                }
            }
            break;
        case 0xa54b:
        case 0xa6eb:
            if (s3->chip >= S3_VISION964) {
                if (s3->accel.multifunc[0xe] & 0x200)
                    s3->accel.frgd_color = (s3->accel.frgd_color & ~0xff000000) | (val << 24);
                else if (s3->bpp == 3) {
                    if (s3->accel.multifunc[0xe] & 0x10)
                        s3->accel.frgd_color = (s3->accel.frgd_color & ~0xff000000) | (val << 24);
                    else
                        s3->accel.frgd_color = (s3->accel.frgd_color & ~0x0000ff00) | (val << 8);

                    s3->accel.multifunc[0xe] ^= 0x10;
                }
            }
            break;

        case 0xa948:
        case 0xaae8:
            s3_log("[%04X:%08X] OUT PORTB=%04x (Write Mask), val=%02x.\n", CS, cpu_state.pc, port, val);
            if (s3->bpp == 3) {
                if ((s3->chip >= S3_86C928) && (s3->chip < S3_VISION964)) {
                    if (s3->accel.multifunc[0xe] & 0x10)
                        s3->accel.wrt_mask = (s3->accel.wrt_mask & ~0x00ff0000) | (val << 16);
                    else
                        s3->accel.wrt_mask = (s3->accel.wrt_mask & ~0x000000ff) | val;
                } else if (s3->chip >= S3_VISION964) {
                    if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                        s3->accel.wrt_mask = (s3->accel.wrt_mask & ~0x00ff0000) | (val << 16);
                    else
                        s3->accel.wrt_mask = (s3->accel.wrt_mask & ~0x000000ff) | val;
                }
            } else
                s3->accel.wrt_mask = (s3->accel.wrt_mask & ~0x000000ff) | val;
            break;
        case 0xa949:
        case 0xaae9:
            s3_log("[%04X:%08X] OUT PORTB=%04x (Write Mask), val=%02x.\n", CS, cpu_state.pc, port, val);
            if (s3->bpp == 3) {
                if ((s3->chip >= S3_86C928) && (s3->chip < S3_VISION964)) {
                    if (s3->accel.multifunc[0xe] & 0x10)
                        s3->accel.wrt_mask = (s3->accel.wrt_mask & ~0xff000000) | (val << 24);
                    else
                        s3->accel.wrt_mask = (s3->accel.wrt_mask & ~0x0000ff00) | (val << 8);

                    s3->accel.multifunc[0xe] ^= 0x10;
                } else if (s3->chip >= S3_VISION964) {
                    if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                        s3->accel.wrt_mask = (s3->accel.wrt_mask & ~0xff000000) | (val << 24);
                    else
                        s3->accel.wrt_mask = (s3->accel.wrt_mask & ~0x0000ff00) | (val << 8);

                    if (!(s3->accel.multifunc[0xe] & 0x200))
                        s3->accel.multifunc[0xe] ^= 0x10;
                }
            } else {
                s3->accel.wrt_mask = (s3->accel.wrt_mask & ~0x0000ff00) | (val << 8);

                if ((s3->chip >= S3_86C928) && (s3->chip < S3_VISION964))
                    s3->accel.multifunc[0xe] ^= 0x10;
                else if (s3->chip >= S3_VISION964) {
                    if (!(s3->accel.multifunc[0xe] & 0x200))
                        s3->accel.multifunc[0xe] ^= 0x10;
                }
            }
            break;
        case 0xa94a:
        case 0xaaea:
            s3_log("[%04X:%08X] OUT PORTB=%04x (Write Mask), val=%02x.\n", CS, cpu_state.pc, port, val);
            if (s3->chip >= S3_VISION964) {
                if (s3->accel.multifunc[0xe] & 0x200)
                    s3->accel.wrt_mask = (s3->accel.wrt_mask & ~0x00ff0000) | (val << 16);
                else if (s3->bpp == 3) {
                    if (s3->accel.multifunc[0xe] & 0x10)
                        s3->accel.wrt_mask = (s3->accel.wrt_mask & ~0x00ff0000) | (val << 16);
                    else
                        s3->accel.wrt_mask = (s3->accel.wrt_mask & ~0x000000ff) | val;
                }
            }
            break;
        case 0xa94b:
        case 0xaaeb:
            if (s3->chip >= S3_VISION964) {
                if (s3->accel.multifunc[0xe] & 0x200)
                    s3->accel.wrt_mask = (s3->accel.wrt_mask & ~0xff000000) | (val << 24);
                else if (s3->bpp == 3) {
                    if (s3->accel.multifunc[0xe] & 0x10)
                        s3->accel.wrt_mask = (s3->accel.wrt_mask & ~0xff000000) | (val << 24);
                    else
                        s3->accel.wrt_mask = (s3->accel.wrt_mask & ~0x0000ff00) | (val << 8);

                    s3->accel.multifunc[0xe] ^= 0x10;
                }
            }
            break;

        case 0xad48:
        case 0xaee8:
            s3_log("[%04X:%08X] OUT PORTB=%04x (Read Mask), val=%02x.\n", CS, cpu_state.pc, port, val);
            if (s3->bpp == 3) {
                if ((s3->chip >= S3_86C928) && (s3->chip < S3_VISION964)) {
                    if (s3->accel.multifunc[0xe] & 0x10)
                        s3->accel.rd_mask = (s3->accel.rd_mask & ~0x00ff0000) | (val << 16);
                    else
                        s3->accel.rd_mask = (s3->accel.rd_mask & ~0x000000ff) | val;
                } else if (s3->chip >= S3_VISION964) {
                    if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                        s3->accel.rd_mask = (s3->accel.rd_mask & ~0x00ff0000) | (val << 16);
                    else
                        s3->accel.rd_mask = (s3->accel.rd_mask & ~0x000000ff) | val;
                }
            } else
                s3->accel.rd_mask = (s3->accel.rd_mask & ~0x000000ff) | val;
            break;
        case 0xad49:
        case 0xaee9:
            s3_log("[%04X:%08X] OUT PORTB=%04x (Read Mask), val=%02x.\n", CS, cpu_state.pc, port, val);
            if (s3->bpp == 3) {
                if ((s3->chip >= S3_86C928) && (s3->chip < S3_VISION964)) {
                    if (s3->accel.multifunc[0xe] & 0x10)
                        s3->accel.rd_mask = (s3->accel.rd_mask & ~0xff000000) | (val << 24);
                    else
                        s3->accel.rd_mask = (s3->accel.rd_mask & ~0x0000ff00) | (val << 8);

                    s3->accel.multifunc[0xe] ^= 0x10;
                } else if (s3->chip >= S3_VISION964) {
                    if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                        s3->accel.rd_mask = (s3->accel.rd_mask & ~0xff000000) | (val << 24);
                    else
                        s3->accel.rd_mask = (s3->accel.rd_mask & ~0x0000ff00) | (val << 8);

                    if (!(s3->accel.multifunc[0xe] & 0x200))
                        s3->accel.multifunc[0xe] ^= 0x10;
                }
            } else {
                s3->accel.rd_mask = (s3->accel.rd_mask & ~0x0000ff00) | (val << 8);

                if ((s3->chip >= S3_86C928) && (s3->chip < S3_VISION964))
                    s3->accel.multifunc[0xe] ^= 0x10;
                else if (s3->chip >= S3_VISION964) {
                    if (!(s3->accel.multifunc[0xe] & 0x200))
                        s3->accel.multifunc[0xe] ^= 0x10;
                }
            }
            break;
        case 0xad4a:
        case 0xaeea:
            if (s3->chip >= S3_VISION964) {
                if (s3->accel.multifunc[0xe] & 0x200)
                    s3->accel.rd_mask = (s3->accel.rd_mask & ~0x00ff0000) | (val << 16);
                else if (s3->bpp == 3) {
                    if (s3->accel.multifunc[0xe] & 0x10)
                        s3->accel.rd_mask = (s3->accel.rd_mask & ~0x00ff0000) | (val << 16);
                    else
                        s3->accel.rd_mask = (s3->accel.rd_mask & ~0x000000ff) | val;
                }
            }
            break;
        case 0xad4b:
        case 0xaeeb:
            if (s3->chip >= S3_VISION964) {
                if (s3->accel.multifunc[0xe] & 0x200)
                    s3->accel.rd_mask = (s3->accel.rd_mask & ~0xff000000) | (val << 24);
                else if (s3->bpp == 3) {
                    if (s3->accel.multifunc[0xe] & 0x10)
                        s3->accel.rd_mask = (s3->accel.rd_mask & ~0xff000000) | (val << 24);
                    else
                        s3->accel.rd_mask = (s3->accel.rd_mask & ~0x0000ff00) | (val << 8);

                    s3->accel.multifunc[0xe] ^= 0x10;
                }
            }
            break;

        case 0xb148:
        case 0xb2e8:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x, CMD=%04x, C(%d,%d).\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y);
            if ((s3->accel.multifunc[0xe] & 0x100) || (s3->chip >= S3_86C928)) {
                s3->accel.b2e8_pix = 0;
                if (s3->bpp == 3) {
                    if ((s3->chip >= S3_86C928) && (s3->chip < S3_VISION964)) {
                        if (s3->accel.multifunc[0xe] & 0x10)
                            s3->accel.color_cmp = (s3->accel.color_cmp & ~0x00ff0000) | (val << 16);
                        else
                            s3->accel.color_cmp = (s3->accel.color_cmp & ~0x000000ff) | val;
                    } else if (s3->chip >= S3_VISION964) {
                        if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                            s3->accel.color_cmp = (s3->accel.color_cmp & ~0x00ff0000) | (val << 16);
                        else
                            s3->accel.color_cmp = (s3->accel.color_cmp & ~0x000000ff) | val;
                    }
                } else
                    s3->accel.color_cmp = (s3->accel.color_cmp & ~0x000000ff) | val;
            } else {
                s3->accel.b2e8_pix = 1;
                if (s3_cpu_dest(s3))
                    break;
                s3->accel.pix_trans[0] = val;
                if (s3->accel.cmd & 0x100) {
                    switch (s3->accel.cmd & 0x600) {
                        case 0x000:
                            if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                                if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40))
                                    s3->accel_start(8, 1, s3->accel.pix_trans[0], 0, s3);
                                else
                                    s3->accel_start(1, 1, 0xffffffff, s3->accel.pix_trans[0], s3);
                            } else
                                s3->accel_start(1, 1, 0xffffffff, s3->accel.pix_trans[0], s3);
                            break;

                        default:
                            break;
                    }
                }
            }
            break;
        case 0xb149:
        case 0xb2e9:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x, CMD=%04x, C(%d,%d).\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y);
            if ((s3->accel.multifunc[0xe] & 0x100) || (s3->chip >= S3_86C928)) {
                s3->accel.b2e8_pix = 0;
                if (s3->bpp == 3) {
                    if ((s3->chip >= S3_86C928) && (s3->chip < S3_VISION964)) {
                        if (s3->accel.multifunc[0xe] & 0x10)
                            s3->accel.color_cmp = (s3->accel.color_cmp & ~0xff000000) | (val << 24);
                        else
                            s3->accel.color_cmp = (s3->accel.color_cmp & ~0x0000ff00) | (val << 8);

                        s3->accel.multifunc[0xe] ^= 0x10;
                    } else if (s3->chip >= S3_VISION964) {
                        if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                            s3->accel.color_cmp = (s3->accel.color_cmp & ~0xff000000) | (val << 24);
                        else
                            s3->accel.color_cmp = (s3->accel.color_cmp & ~0x0000ff00) | (val << 8);

                        if (!(s3->accel.multifunc[0xe] & 0x200))
                            s3->accel.multifunc[0xe] ^= 0x10;
                    }
                } else {
                    s3->accel.color_cmp = (s3->accel.color_cmp & ~0x0000ff00) | (val << 8);

                    if ((s3->chip >= S3_86C928) && (s3->chip < S3_VISION964))
                        s3->accel.multifunc[0xe] ^= 0x10;
                    else if (s3->chip >= S3_VISION964) {
                        if (!(s3->accel.multifunc[0xe] & 0x200))
                            s3->accel.multifunc[0xe] ^= 0x10;
                    }
                }
            } else {
                s3->accel.b2e8_pix = 1;
                if (s3_cpu_dest(s3))
                    break;
                s3->accel.pix_trans[1] = val;
                if (s3->accel.cmd & 0x100) {
                    switch (s3->accel.cmd & 0x600) {
                        case 0x000:
                            if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                                if (((s3->accel.frgd_mix & 0x60) != 0x40) ||
                                    ((s3->accel.bkgd_mix & 0x60) != 0x40))
                                    s3->accel_start(8, 1, s3->accel.pix_trans[0] |
                                                    (s3->accel.pix_trans[1] << 8), 0, s3);
                                else
                                    s3->accel_start(1, 1, 0xffffffff, s3->accel.pix_trans[0] |
                                                    (s3->accel.pix_trans[1] << 8), s3);
                            } else
                                s3->accel_start(1, 1, 0xffffffff, s3->accel.pix_trans[0] |
                                                (s3->accel.pix_trans[1] << 8), s3);
                            break;
                        case 0x200:
                            if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                                if (((s3->accel.frgd_mix & 0x60) != 0x40) ||
                                    ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                                    if (s3->accel.cmd & 0x1000)
                                        s3->accel_start(16, 1, s3->accel.pix_trans[1] |
                                                        (s3->accel.pix_trans[0] << 8), 0, s3);
                                    else
                                        s3->accel_start(16, 1, s3->accel.pix_trans[0] |
                                                        (s3->accel.pix_trans[1] << 8), 0, s3);
                                } else {
                                    if (s3->accel.cmd & 0x1000)
                                        s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[1] |
                                                        (s3->accel.pix_trans[0] << 8), s3);
                                    else
                                        s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[0] |
                                                        (s3->accel.pix_trans[1] << 8), s3);
                                }
                            } else {
                                if (s3->accel.cmd & 0x1000)
                                    s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[1] |
                                                    (s3->accel.pix_trans[0] << 8), s3);
                                else
                                    s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[0] |
                                                    (s3->accel.pix_trans[1] << 8), s3);
                            }
                            break;
                        case 0x400:
                            if (svga->crtc[0x53] & 0x08) {
                                if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                                    if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40))
                                        s3->accel_start(32, 1, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8), 0, s3);
                                    else
                                        s3->accel_start(4, 1, 0xffffffff, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8), s3);
                                } else
                                    s3->accel_start(4, 1, 0xffffffff, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8), s3);
                            }
                            break;
                        case 0x600:
                            if (s3->chip == S3_TRIO32 || s3->chip == S3_VISION968 || s3->chip == S3_VISION868 || s3->chip >= S3_TRIO64V) {
                                if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                                    if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                                        s3->accel_start(8, 1, s3->accel.pix_trans[1], 0, s3);
                                        s3->accel_start(8, 1, s3->accel.pix_trans[0], 0, s3);
                                    }
                                }
                            }
                            break;

                        default:
                            break;
                    }

                }
            }
            break;
        case 0xb14a:
        case 0xb2ea:
            if (s3->accel.multifunc[0xe] & 0x200)
                s3->accel.color_cmp = (s3->accel.color_cmp & ~0x00ff0000) | (val << 16);
            else if (s3->bpp == 3) {
                if (s3->accel.multifunc[0xe] & 0x10)
                    s3->accel.color_cmp = (s3->accel.color_cmp & ~0x00ff0000) | (val << 16);
                else
                    s3->accel.color_cmp = (s3->accel.color_cmp & ~0x000000ff) | val;
            }
            break;
        case 0xb14b:
        case 0xb2eb:
            if (s3->accel.multifunc[0xe] & 0x200)
                s3->accel.color_cmp = (s3->accel.color_cmp & ~0xff000000) | (val << 24);
            else if (s3->bpp == 3) {
                if (s3->accel.multifunc[0xe] & 0x10)
                    s3->accel.color_cmp = (s3->accel.color_cmp & ~0xff000000) | (val << 24);
                else
                    s3->accel.color_cmp = (s3->accel.color_cmp & ~0x0000ff00) | (val << 8);

                s3->accel.multifunc[0xe] ^= 0x10;
            }
            break;

        case 0xb548:
        case 0xb6e8:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x, CMD=%04x, C(%d,%d).\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y);
            s3->accel.bkgd_mix = val;
            break;

        case 0xb549:
        case 0xb6e9:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x, CMD=%04x, C(%d,%d).\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y);
            break;

        case 0xb948:
        case 0xbae8:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x, CMD=%04x, C(%d,%d).\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y);
            s3->accel.frgd_mix = val;
            break;

        case 0xb949:
        case 0xbae9:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x, CMD=%04x, C(%d,%d).\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y);
            break;

        case 0xbd48:
        case 0xbee8:
            if ((s3->accel.multifunc_cntl >> 12) == 0x00) {
                s3->accel.multifunc_phase = 1;
                s3->accel.height = s3->accel.multifunc[0];
            }
            s3->accel.multifunc_cntl = (s3->accel.multifunc_cntl & 0xff00) | val;
            break;
        case 0xbd49:
        case 0xbee9:
            s3->accel.multifunc_cntl = (s3->accel.multifunc_cntl & 0xff) | (val << 8);
            if ((val >> 4) == 0x0f) {
                s3->accel.read_sel_reg = s3->accel.multifunc_cntl & 0xfff;
                s3_log("[%04X:%08X] OUT PORTB=%04x, val=%x, multifunc idx=%x, multifunc_val=%03x.\n", CS, cpu_state.pc, port - 1, val >> 4, s3->accel.multifunc_cntl >> 12, s3->accel.multifunc_cntl & 0xfff);
            } else {
                s3->accel.multifunc[s3->accel.multifunc_cntl >> 12] = s3->accel.multifunc_cntl & 0xfff;
                if (s3->accel.multifunc_phase == 2) {
                    if (s3->accel.height != s3->accel.multifunc[0])
                        s3->accel.multifunc[0] = s3->accel.height;

                    s3->accel.multifunc_phase = 0;
                }
                s3_log("[%04X:%08X] OUT PORTB=%04x, val=%x, multifunc idx=%x, multifunc_val=%03x.\n", CS, cpu_state.pc, port - 1, val >> 4, s3->accel.multifunc_cntl >> 12, s3->accel.multifunc_cntl & 0xfff);
            }
            break;

        case 0xd148:
        case 0xd2e8:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x, CMD=%04x, C(%d,%d).\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y);
            s3->accel.ropmix = (s3->accel.ropmix & 0xff00) | val;
            break;
        case 0xd149:
        case 0xd2e9:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x, CMD=%04x, C(%d,%d).\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y);
            s3->accel.ropmix = (s3->accel.ropmix & 0x00ff) | (val << 8);
            break;
        case 0xe548:
        case 0xe6e8:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x, CMD=%04x, C(%d,%d).\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y);
            if (s3->bpp == 3) {
                if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                    s3->accel.pat_bg_color = (s3->accel.pat_bg_color & ~0x00ff0000) | (val << 16);
                else
                    s3->accel.pat_bg_color = (s3->accel.pat_bg_color & ~0x000000ff) | val;
            } else
                s3->accel.pat_bg_color = (s3->accel.pat_bg_color & ~0x000000ff) | val;
            break;
        case 0xe549:
        case 0xe6e9:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x, CMD=%04x, C(%d,%d).\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y);
            if (s3->bpp == 3) {
                if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                    s3->accel.pat_bg_color = (s3->accel.pat_bg_color & ~0xff000000) | (val << 24);
                else
                    s3->accel.pat_bg_color = (s3->accel.pat_bg_color & ~0x0000ff00) | (val << 8);
            } else
                s3->accel.pat_bg_color = (s3->accel.pat_bg_color & ~0x0000ff00) | (val << 8);

            if (!(s3->accel.multifunc[0xe] & 0x200))
                s3->accel.multifunc[0xe] ^= 0x10;
            break;
        case 0xe54a:
        case 0xe6ea:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x, CMD=%04x, C(%d,%d).\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y);
            if (s3->accel.multifunc[0xe] & 0x200)
                s3->accel.pat_bg_color = (s3->accel.pat_bg_color & ~0x00ff0000) | (val << 16);
            else if (s3->bpp == 3) {
                if (s3->accel.multifunc[0xe] & 0x10)
                    s3->accel.pat_bg_color = (s3->accel.pat_bg_color & ~0x00ff0000) | (val << 16);
                else
                    s3->accel.pat_bg_color = (s3->accel.pat_bg_color & ~0x000000ff) | val;
            }
            break;
        case 0xe54b:
        case 0xe6eb:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x, CMD=%04x, C(%d,%d).\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y);
            if (s3->accel.multifunc[0xe] & 0x200)
                s3->accel.pat_bg_color = (s3->accel.pat_bg_color & ~0xff000000) | (val << 24);
            else if (s3->bpp == 3) {
                if (s3->accel.multifunc[0xe] & 0x10)
                    s3->accel.pat_bg_color = (s3->accel.pat_bg_color & ~0xff000000) | (val << 24);
                else
                    s3->accel.pat_bg_color = (s3->accel.pat_bg_color & ~0x0000ff00) | (val << 8);

                s3->accel.multifunc[0xe] ^= 0x10;
            }
            break;
        case 0xe948:
        case 0xeae8:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%04x.\n", CS, cpu_state.pc, port, s3->accel.cmd);
            s3->accel.pat_y = (s3->accel.pat_y & 0xf00) | val;
            break;
        case 0xe949:
        case 0xeae9:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%04x.\n", CS, cpu_state.pc, port, s3->accel.cmd);
            s3->accel.pat_y = (s3->accel.pat_y & 0xff) | ((val & 0x0f) << 8);
            break;
        case 0xe94a:
        case 0xeaea:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%04x.\n", CS, cpu_state.pc, port, s3->accel.cmd);
            s3->accel.pat_x = (s3->accel.pat_x & 0xf00) | val;
            break;
        case 0xe94b:
        case 0xeaeb:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%04x.\n", CS, cpu_state.pc, port, s3->accel.cmd);
            s3->accel.pat_x = (s3->accel.pat_x & 0xff) | ((val & 0x0f) << 8);
            break;
        case 0xed48:
        case 0xeee8:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x, CMD=%04x, C(%d,%d).\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y);
            if (s3->bpp == 3) {
                if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                    s3->accel.pat_fg_color = (s3->accel.pat_fg_color & ~0x00ff0000) | (val << 16);
                else
                    s3->accel.pat_fg_color = (s3->accel.pat_fg_color & ~0x000000ff) | val;
            } else
                s3->accel.pat_fg_color = (s3->accel.pat_fg_color & ~0x000000ff) | val;
            break;
        case 0xed49:
        case 0xeee9:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x, CMD=%04x, C(%d,%d).\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y);
            if (s3->bpp == 3) {
                if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                    s3->accel.pat_fg_color = (s3->accel.pat_fg_color & ~0xff000000) | (val << 24);
                else
                    s3->accel.pat_fg_color = (s3->accel.pat_fg_color & ~0x0000ff00) | (val << 8);
            } else
                s3->accel.pat_fg_color = (s3->accel.pat_fg_color & ~0x0000ff00) | (val << 8);

            if (!(s3->accel.multifunc[0xe] & 0x200))
                s3->accel.multifunc[0xe] ^= 0x10;
            break;
        case 0xed4a:
        case 0xeeea:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x, CMD=%04x, C(%d,%d).\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y);
            if (s3->accel.multifunc[0xe] & 0x200)
                s3->accel.pat_fg_color = (s3->accel.pat_fg_color & ~0x00ff0000) | (val << 16);
            else if (s3->bpp == 3) {
                if (s3->accel.multifunc[0xe] & 0x10)
                    s3->accel.pat_fg_color = (s3->accel.pat_fg_color & ~0x00ff0000) | (val << 16);
                else
                    s3->accel.pat_fg_color = (s3->accel.pat_fg_color & ~0x000000ff) | val;
            }
            break;
        case 0xed4b:
        case 0xeeeb:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x, CMD=%04x, C(%d,%d).\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y);
            if (s3->accel.multifunc[0xe] & 0x200)
                s3->accel.pat_fg_color = (s3->accel.pat_fg_color & ~0xff000000) | (val << 24);
            else if (s3->bpp == 3) {
                if (s3->accel.multifunc[0xe] & 0x10)
                    s3->accel.pat_fg_color = (s3->accel.pat_fg_color & ~0xff000000) | (val << 24);
                else
                    s3->accel.pat_fg_color = (s3->accel.pat_fg_color & ~0x0000ff00) | (val << 8);

                s3->accel.multifunc[0xe] ^= 0x10;
            }
            break;

        case 0xe148:
        case 0xe2e8:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x, CMD=%04x, C(%d,%d), WRTMASK=%04x.\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y, s3->accel.wrt_mask);
            s3_log(".\n");
            s3->accel.b2e8_pix = 0;
            if (s3_cpu_dest(s3))
                break;
            s3->accel.pix_trans[0] = val;
            if (s3->accel.cmd & 0x100) {
                switch (s3->accel.cmd & 0x600) {
                    case 0x000:
                        if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                            if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40))
                                s3->accel_start(8, 1, s3->accel.pix_trans[0], 0, s3);
                            else
                                s3->accel_start(1, 1, 0xffffffff, s3->accel.pix_trans[0], s3);
                        } else
                            s3->accel_start(1, 1, 0xffffffff, s3->accel.pix_trans[0], s3);
                        break;

                    default:
                        break;
                }
            }
            break;
        case 0xe149:
        case 0xe2e9:
            s3_log("[%04X:%08X] OUT PORTB=%04x, val=%02x, CMD=%04x, C(%d,%d), WRTMASK=%04x.\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y, s3->accel.wrt_mask);
            s3_log(".\n");
            s3->accel.b2e8_pix = 0;
            if (s3_cpu_dest(s3))
                break;
            s3->accel.pix_trans[1] = val;
            if (s3->accel.cmd & 0x100) {
                switch (s3->accel.cmd & 0x600) {
                    case 0x000:
                        if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                            if (((s3->accel.frgd_mix & 0x60) != 0x40) ||
                                ((s3->accel.bkgd_mix & 0x60) != 0x40))
                                s3->accel_start(8, 1, s3->accel.pix_trans[0] |
                                                (s3->accel.pix_trans[1] << 8), 0, s3);
                            else
                                s3->accel_start(1, 1, 0xffffffff, s3->accel.pix_trans[0] |
                                                (s3->accel.pix_trans[1] << 8), s3);
                        } else
                            s3->accel_start(1, 1, 0xffffffff, s3->accel.pix_trans[0] |
                                            (s3->accel.pix_trans[1] << 8), s3);
                        break;
                    case 0x200:
                        if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                            if (((s3->accel.frgd_mix & 0x60) != 0x40) ||
                                ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                                if (s3->accel.cmd & 0x1000)
                                    s3->accel_start(16, 1, s3->accel.pix_trans[1] |
                                                    (s3->accel.pix_trans[0] << 8), 0, s3);
                                else
                                    s3->accel_start(16, 1, s3->accel.pix_trans[0] |
                                                    (s3->accel.pix_trans[1] << 8), 0, s3);
                            } else {
                                if (s3->accel.cmd & 0x1000)
                                    s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[1] |
                                                    (s3->accel.pix_trans[0] << 8), s3);
                                else
                                    s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[0] |
                                                    (s3->accel.pix_trans[1] << 8), s3);
                            }
                        } else {
                            if (s3->accel.cmd & 0x1000)
                                s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[1] |
                                                (s3->accel.pix_trans[0] << 8), s3);
                            else
                                s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[0] |
                                                (s3->accel.pix_trans[1] << 8), s3);
                        }
                        break;
                    case 0x400:
                        if (svga->crtc[0x53] & 0x08) {
                            if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                                if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40))
                                    s3->accel_start(32, 1, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8), 0, s3);
                                else
                                    s3->accel_start(4, 1, 0xffffffff, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8), s3);
                            } else
                                s3->accel_start(4, 1, 0xffffffff, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8), s3);
                        }
                        break;
                    case 0x600:
                        if (s3->chip == S3_TRIO32 || s3->chip == S3_VISION968 || s3->chip == S3_VISION868 || s3->chip >= S3_TRIO64V) {
                            if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                                if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                                    s3->accel_start(8, 1, s3->accel.pix_trans[1], 0, s3);
                                    s3->accel_start(8, 1, s3->accel.pix_trans[0], 0, s3);
                                }
                            }
                        }
                        break;

                    default:
                        break;
                }

            }
            break;
        case 0xe14a:
        case 0xe2ea:
            if (s3_cpu_dest(s3))
                break;
            s3->accel.pix_trans[2] = val;
            break;
        case 0xe14b:
        case 0xe2eb:
            if (s3_cpu_dest(s3))
                break;
            s3->accel.pix_trans[3] = val;
            if (s3->accel.cmd & 0x100) {
                switch (s3->accel.cmd & 0x600) {
                    case 0x000:
                        if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                            if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40))
                                s3->accel_start(8, 1, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8) | (s3->accel.pix_trans[2] << 16) | (s3->accel.pix_trans[3] << 24), 0, s3);
                            else
                                s3->accel_start(1, 1, 0xffffffff, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8) | (s3->accel.pix_trans[2] << 16) | (s3->accel.pix_trans[3] << 24), s3);
                        } else
                            s3->accel_start(1, 1, 0xffffffff, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8) | (s3->accel.pix_trans[2] << 16) | (s3->accel.pix_trans[3] << 24), s3);
                        break;
                    case 0x200:
                        if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                            if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                                if (s3->accel.cmd & 0x1000)
                                    s3->accel_start(16, 1, s3->accel.pix_trans[3] | (s3->accel.pix_trans[2] << 8) | (s3->accel.pix_trans[1] << 16) | (s3->accel.pix_trans[0] << 24), 0, s3);
                                else
                                    s3->accel_start(16, 1, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8) | (s3->accel.pix_trans[2] << 16) | (s3->accel.pix_trans[3] << 24), 0, s3);
                            } else {
                                if (s3->accel.cmd & 0x1000)
                                    s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[3] | (s3->accel.pix_trans[2] << 8) | (s3->accel.pix_trans[1] << 16) | (s3->accel.pix_trans[0] << 24), s3);
                                else
                                    s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8) | (s3->accel.pix_trans[2] << 16) | (s3->accel.pix_trans[3] << 24), s3);
                            }
                        } else {
                            if (s3->accel.cmd & 0x1000)
                                s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[3] | (s3->accel.pix_trans[2] << 8) | (s3->accel.pix_trans[1] << 16) | (s3->accel.pix_trans[0] << 24), s3);
                            else
                                s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8) | (s3->accel.pix_trans[2] << 16) | (s3->accel.pix_trans[3] << 24), s3);
                        }
                        break;
                    case 0x400:
                        if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                            if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40))
                                s3->accel_start(32, 1, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8) | (s3->accel.pix_trans[2] << 16) | (s3->accel.pix_trans[3] << 24), 0, s3);
                            else
                                s3->accel_start(4, 1, 0xffffffff, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8) | (s3->accel.pix_trans[2] << 16) | (s3->accel.pix_trans[3] << 24), s3);
                        } else
                            s3->accel_start(4, 1, 0xffffffff, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8) | (s3->accel.pix_trans[2] << 16) | (s3->accel.pix_trans[3] << 24), s3);
                        break;
                    case 0x600:
                        if (s3->chip == S3_TRIO32 || s3->chip == S3_VISION968 || s3->chip == S3_VISION868 || s3->chip >= S3_TRIO64V) {
                            if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                                if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                                    s3->accel_start(8, 1, s3->accel.pix_trans[3], 0, s3);
                                    s3->accel_start(8, 1, s3->accel.pix_trans[2], 0, s3);
                                    s3->accel_start(8, 1, s3->accel.pix_trans[1], 0, s3);
                                    s3->accel_start(8, 1, s3->accel.pix_trans[0], 0, s3);
                                }
                            }
                        }
                        break;

                    default:
                        break;
                }
            }
            break;

        default:
            break;
    }
}

static void
s3_accel_out_fifo_w(s3_t *s3, uint16_t port, uint16_t val)
{
    int port_pixtrans = ((port != 0x9ae8) && (port != 0x9948) && (port != 0x9ee8) && (port != 0x9d48));

    if (port_pixtrans) {
        s3_log("[%04X:%08X] OUT PORTW=%04x, val=%04x, CMD=%04x, C(%d,%d), WRTMASK=%04x.\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y, s3->accel.wrt_mask);
        s3_log(".\n");
        if ((port == 0xb2e8) || (port == 0xb148)) {
            if ((s3->accel.multifunc[0xe] & 0x100) || (s3->chip >= S3_86C928)) {
                s3->accel.b2e8_pix = 0;
                s3_accel_out_fifo(s3, port, val);
                s3_accel_out_fifo(s3, port + 1, val >> 8);
                s3_accel_line_pattern(s3, val);
            } else {
                s3->accel.b2e8_pix = 1;
                s3_accel_out_pixtrans_w(s3, val);
            }
        } else {
            s3->accel.b2e8_pix = 0;
            if ((port == 0xe2e8) || (port == 0xe2ea) || (port == 0xe148) || (port == 0xe14a))
                s3_accel_out_pixtrans_w(s3, val);
            else {
                s3_accel_out_fifo(s3, port, val);
                s3_accel_out_fifo(s3, port + 1, val >> 8);
            }
        }
    } else {
        switch (port) {
            case 0x9948:
            case 0x9ae8:
                s3_accel_out_fifo(s3, port, val);
                s3_accel_out_fifo(s3, port + 1, val >> 8);
                break;
            case 0x9d48:
            case 0x9ee8:
                s3->accel.short_stroke = val;
                s3->accel.ssv_state    = 1;

                s3->accel.cx = (int16_t) (s3->accel.cur_x & 0xfff);
                s3->accel.cy = (int16_t) (s3->accel.cur_y & 0xfff);

                if (s3->accel.cmd & 0x1000) {
                    s3_short_stroke_start(s3, s3->accel.short_stroke & 0xff);
                    s3_short_stroke_start(s3, s3->accel.short_stroke >> 8);
                } else {
                    s3_short_stroke_start(s3, s3->accel.short_stroke >> 8);
                    s3_short_stroke_start(s3, s3->accel.short_stroke & 0xff);
                }
                break;
            default:
                break;
        }
    }
}

static void
s3_accel_out_fifo_l(s3_t *s3, uint16_t port, uint32_t val)
{
    if ((port == 0xb2e8) || (port == 0xb148)) {
        s3_log("[%04X:%08X] OUT PORTL=%04x, val=%08x, CMD=%04x, C(%d,%d).\n", CS, cpu_state.pc, port, val, s3->accel.cmd, s3->accel.cur_x, s3->accel.cur_y);
        if ((s3->accel.multifunc[0xe] & 0x100) || (s3->chip >= S3_86C928)) {
            s3->accel.b2e8_pix = 0;
            s3_accel_out_fifo(s3, port, val);
            s3_accel_out_fifo(s3, port + 1, val >> 8);
            s3_accel_out_fifo(s3, port + 2, val >> 16);
            s3_accel_out_fifo(s3, port + 3, val >> 24);
            s3_accel_line_pattern(s3, val);
        } else {
            s3->accel.b2e8_pix = 1;
            s3_accel_out_pixtrans_l(s3, val);
        }
    } else {
        s3->accel.b2e8_pix = 0;
        if ((port == 0xe2e8) || (port == 0xe148))
            s3_accel_out_pixtrans_l(s3, val);
        else {
            s3_accel_out_fifo(s3, port, val);
            s3_accel_out_fifo(s3, port + 1, val >> 8);
            s3_accel_out_fifo(s3, port + 2, val >> 16);
            s3_accel_out_fifo(s3, port + 3, val >> 24);
        }
    }
}

static void
s3_accel_write_fifo(s3_t *s3, uint32_t addr, uint8_t val)
{
    const svga_t *svga = &s3->svga;

    if (s3->packed_mmio) {
        const int addr_lo = (int) (addr & 1);
        if (svga->crtc[0x53] & 0x08) {
            if ((addr >= 0x08000) && (addr <= 0x0803f))
                s3_pci_write(0, (uint8_t) (addr & 0xff), 1, val, s3);
        }

        switch (addr & 0x1fffe) {
            case 0x8100:
                addr = 0x82e8;
                break; /*ALT_CURXY*/
            case 0x8102:
                addr = 0x86e8;
                break;

            case 0x8104:
                addr = 0x82ea;
                break; /*ALT_CURXY2*/
            case 0x8106:
                addr = 0x86ea;
                break;

            case 0x8108:
                addr = 0x8ae8;
                break; /*ALT_STEP*/
            case 0x810a:
                addr = 0x8ee8;
                break;

            case 0x810c:
                addr = 0x8aea;
                break; /*ALT_STEP2*/
            case 0x810e:
                addr = 0x8eea;
                break;

            case 0x8110:
                addr = 0x92e8;
                break; /*ALT_ERR*/
            case 0x8112:
                addr = 0x92ea;
                break;

            case 0x8118:
                addr = 0x9ae8;
                break; /*ALT_CMD*/
            case 0x811a:
                addr = 0x9aea;
                break;

            case 0x811c:
                addr = 0x9ee8;
                break;

            case 0x8120:
                addr = 0xa2e8;
                break;
            case 0x8122: /*BKGD_COLOR*/
                addr = 0xa2ea;
                break;

            case 0x8124:
                addr = 0xa6e8;
                break;
            case 0x8126: /*FRGD_COLOR*/
                addr = 0xa6ea;
                break;

            case 0x8128:
                addr = 0xaae8;
                break;
            case 0x812a: /*WRT_MASK*/
                addr = 0xaaea;
                break;

            case 0x812c:
                addr = 0xaee8;
                break;
            case 0x812e: /*RD_MASK*/
                addr = 0xaeea;
                break;

            case 0x8130:
                addr = 0xb2e8;
                break;
            case 0x8132: /*COLOR_CMP*/
                addr = 0xb2ea;
                break;

            case 0x8134:
                addr = 0xb6e8;
                break; /*ALT_MIX*/
            case 0x8136:
                addr = 0xbae8;
                break;

            case 0x8138: /*SCISSORS_T*/
                WRITE8(addr & 1, s3->accel.multifunc[1], val);
                return;
            case 0x813a: /*SCISSORS_L*/
                WRITE8(addr & 1, s3->accel.multifunc[2], val);
                return;
            case 0x813c: /*SCISSORS_B*/
                WRITE8(addr & 1, s3->accel.multifunc[3], val);
                return;
            case 0x813e: /*SCISSORS_R*/
                WRITE8(addr & 1, s3->accel.multifunc[4], val);
                return;

            case 0x8140: /*PIX_CNTL*/
                WRITE8(addr & 1, s3->accel.multifunc[0xa], val);
                return;
            case 0x8142: /*MULT_MISC2*/
                WRITE8(addr & 1, s3->accel.multifunc[0xd], val);
                return;
            case 0x8144: /*MULT_MISC*/
                WRITE8(addr & 1, s3->accel.multifunc[0xe], val);
                return;
            case 0x8146: /*READ_SEL*/
                WRITE8(addr & 1, s3->accel.multifunc[0xf], val);
                return;

            case 0x8148: /*ALT_PCNT*/
                WRITE8(addr & 1, s3->accel.multifunc[0], val);
                return;
            case 0x814a:
                addr = 0x96e8;
                break;
            case 0x814c:
                addr = 0x96ea;
                break;

            case 0x8150:
                addr = 0xd2e8;
                break;

            case 0x8154:
                addr = 0x8ee8;
                break;
            case 0x8156:
                addr = 0x96e8;
                break;

            case 0x8164:
                addr = 0xe6e8;
                break;
            case 0x8166:
                addr = 0xe6ea;
                break;

            case 0x8168:
                addr = 0xeae8;
                break;
            case 0x816a:
                addr = 0xeaea;
                break;

            case 0x816c:
                addr = 0xeee8;
                break;
            case 0x816e:
                addr = 0xeeea;
                break;

            default:
                break;
        }
        addr |= addr_lo;
    }

    if (svga->crtc[0x53] & 0x08) {
        if ((addr & 0x1ffff) < 0x8000) {
            if (s3->accel.cmd & 0x100) {
                if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                    if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40))
                        s3->accel_start(8, 1, val | (val << 8) | (val << 16) | (val << 24), 0, s3);
                    else
                        s3->accel_start(1, 1, 0xffffffff, val | (val << 8) | (val << 16) | (val << 24), s3);
                } else
                    s3->accel_start(1, 1, 0xffffffff, val | (val << 8) | (val << 16) | (val << 24), s3);
            }
        } else {
            s3_accel_out_fifo(s3, addr & 0xffff, val);
        }
    } else {
        if (addr & 0x8000) {
            if ((addr == 0xe2e8) || (addr == 0xe2e9) || (addr == 0xe2ea) || (addr == 0xe2eb)) {
                if ((s3->chip == S3_86C801) || (s3->chip == S3_86C805))
                    goto mmio_byte_write;
                else
                    s3_accel_out_fifo(s3, addr & 0xffff, val);
            } else
                s3_accel_out_fifo(s3, addr & 0xffff, val);
        } else {
mmio_byte_write:
            if (s3->accel.cmd & 0x100) {
                if ((s3->accel.cmd & 0x600) == 0x200) {
                    if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                        if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40))
                            s3->accel_start(16, 1, val | (val << 8) | (val << 16) | (val << 24), 0, s3);
                        else
                            s3->accel_start(2, 1, 0xffffffff, val | (val << 8) | (val << 16) | (val << 24), s3);
                    } else
                        s3->accel_start(2, 1, 0xffffffff, val | (val << 8) | (val << 16) | (val << 24), s3);
                } else {
                    if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                        if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40))
                            s3->accel_start(8, 1, val | (val << 8) | (val << 16) | (val << 24), 0, s3);
                        else
                            s3->accel_start(1, 1, 0xffffffff, val | (val << 8) | (val << 16) | (val << 24), s3);
                    } else
                        s3->accel_start(1, 1, 0xffffffff, val | (val << 8) | (val << 16) | (val << 24), s3);
                }
            }
        }
    }
}

static void
s3_accel_write_fifo_w(s3_t *s3, uint32_t addr, uint16_t val)
{
    if ((addr & 0x1fffe) < 0x8000) {
        s3_accel_out_pixtrans_w(s3, val);
    } else if ((addr & 0x1fffe) == 0x811c) {
        s3_accel_out_fifo_w(s3, 0x9ee8, val);
    } else if (((addr & 0x1fffe) >= 0x8000) && (addr & 0x1fffe) < 0x10000) {
        if (((addr & 0x1fffe) == 0xe2e8) || ((addr & 0x1fffe) == 0xe2ea)) {
            if ((s3->chip == S3_86C801) || (s3->chip == S3_86C805) ||
                (s3->chip == S3_86C928) ||
                (s3->chip == S3_86C928PCI))
                s3_accel_out_pixtrans_w(s3, val);
            else {
                s3_accel_write_fifo(s3, addr, val);
                s3_accel_write_fifo(s3, addr + 1, val >> 8);
            }
        } else {
            s3_accel_write_fifo(s3, addr, val);
            s3_accel_write_fifo(s3, addr + 1, val >> 8);
            if (((addr & 0x1fffe) == 0xb2e8) || (s3->packed_mmio && ((addr & 0x1fffe) == 0x8130)))
                s3_accel_line_pattern(s3, val);
        }
    }
}

static void
s3_accel_write_fifo_l(s3_t *s3, uint32_t addr, uint32_t val)
{
    if ((addr & 0x1fffc) >= 0x10000 && (addr & 0x1fffc) < 0x18000) {
        if (((s3->chip == S3_VISION868) || (s3->chip == S3_VISION968)) && !s3->videoengine.host_data) {
            /* Key mask data for the line started by the last 809Ch write. */
            if (s3->videoengine.line_pending) {
                s3->videoengine.mask[s3->videoengine.mask_count++] = val;
                if (s3->videoengine.mask_count >= s3->videoengine.mask_need) {
                    s3->videoengine.line_pending = 0;
                    s3_visionx68_video_engine_line(s3);
                }
            }
        } else
            s3_visionx68_video_engine_op(val, s3);
    } else if ((addr & 0x1fffc) < 0x8000) {
        s3_accel_out_pixtrans_l(s3, val);
    } else if ((addr & 0x1fffc) >= 0x18000) {
        switch (addr & 0x1fffc) {
            case 0x18080:
                s3->videoengine.nop = 1;
                break;

            case 0x18088:
                s3->videoengine.cntl                 = val;
                s3->videoengine.dda_init_accumulator = (int32_t) (val & 0xfff);
                s3->videoengine.odf                  = (int32_t) ((val >> 16) & 7);
                s3->videoengine.yuv                  = !!(val & (1 << 19));
                s3->videoengine.idf                  = (int32_t) ((val >> 20) & 7);
                s3->videoengine.dither               = !!(val & (1 << 29));
                s3->videoengine.dm_index             = (int32_t) ((val >> 23) & 7);
                break;

            case 0x1808c:
                s3->videoengine.stretch_filt_const = val;
                s3->videoengine.k2                 = (int32_t) (val & 0x7ff);
                s3->videoengine.k1                 = (int32_t) ((val >> 16) & 0x7ff);
                s3->videoengine.host_data          = !!(val & (1 << 30));
                s3->videoengine.scale_down         = !!(val & (1 << 31));
                break;

            case 0x18090:
                s3->videoengine.src_dst_step = val;
                s3->videoengine.dst_step     = (int32_t) (val & 0x1fff);
                s3->videoengine.src_step     = (int32_t) ((val >> 16) & 0x1fff);
                break;

            case 0x18094:
                s3->videoengine.crop  = val;
                s3->videoengine.len   = (int32_t) (val & 0xfff);
                s3->videoengine.start = (int32_t) ((val >> 16) & 0xfff);
                s3->videoengine.input = 1;
                break;

            case 0x18098:
                s3->videoengine.src_base = val & 0xffffff;
                break;

            case 0x1809c:
                s3->videoengine.dest_base = val & 0xffffff;
                /* With display memory as the source, the destination address starts a line; with the key mask on
                   it waits for one mask bit per pixel from the start of the destination's 8 bytes. */
                if (((s3->chip == S3_VISION868) || (s3->chip == S3_VISION968)) && !s3->videoengine.host_data) {
                    const int lead = (s3->videoengine.dest_base & 7) / s3_ve_bytes[s3->videoengine.odf];

                    s3->videoengine.mask_count   = 0;
                    s3->videoengine.mask_need    = (lead + (s3->videoengine.crop & 0xfff) + 31) >> 5;
                    s3->videoengine.line_pending = (s3->videoengine.cntl & (1 << 26)) && s3->videoengine.mask_need;
                    if (!s3->videoengine.line_pending)
                        s3_visionx68_video_engine_line(s3);
                }
                break;

            default:
                break;
        }
    } else if (((addr & 0x1fffc) >= 0x8000) && ((addr & 0x1fffc) < 0x10000)) {
        if ((addr & 0x1fffc) == 0xe2e8) {
            if ((s3->chip == S3_86C928) || (s3->chip == S3_86C928PCI))
                s3_accel_out_pixtrans_l(s3, val);
            else {
                s3_accel_write_fifo(s3, addr, val);
                s3_accel_write_fifo(s3, addr + 1, val >> 8);
                s3_accel_write_fifo(s3, addr + 2, val >> 16);
                s3_accel_write_fifo(s3, addr + 3, val >> 24);
            }
        } else {
            s3_accel_write_fifo(s3, addr, val);
            s3_accel_write_fifo(s3, addr + 1, val >> 8);
            s3_accel_write_fifo(s3, addr + 2, val >> 16);
            s3_accel_write_fifo(s3, addr + 3, val >> 24);
            if (((addr & 0x1fffc) == 0xb2e8) || (s3->packed_mmio && ((addr & 0x1fffc) == 0x8130)))
                s3_accel_line_pattern(s3, val);
        }
    }
}


static void
s3_vblank_start(svga_t *svga)
{
    s3_t *s3 = (s3_t *) svga->priv;

    s3->subsys_stat |= INT_VSY;
    s3_update_irqs(s3);
}

static void
s3_serialport_ddc_write(s3_t *s3, uint8_t *reg, uint8_t val)
{
    *reg = val & ~(SERIAL_PORT_SCR | SERIAL_PORT_SDR);
    if (val & 0x10)
        i2c_gpio_set(s3->i2c, !!(val & SERIAL_PORT_SCW), !!(val & SERIAL_PORT_SDW));
}

static uint8_t
s3_serialport_ddc_read(s3_t *s3, uint8_t reg)
{
    uint8_t temp;

    temp = reg;
    if (reg & 0x10) {
        if (i2c_gpio_get_scl(s3->i2c) && (reg & SERIAL_PORT_SCW))
            temp |= SERIAL_PORT_SCR;
        if (i2c_gpio_get_sda(s3->i2c) && (reg & SERIAL_PORT_SDW))
            temp |= SERIAL_PORT_SDR;
    }
    return temp;
}

static uint32_t
s3_hwcursor_convert_addr(s3_t *s3, svga_t *svga)
{
    if ((svga->bpp >= 8) && (((svga->gdcreg[5] & 0x60) == 0x20) || (svga->crtc[0x3a] & 0x10) || s3_accel_packed4(s3)) && (svga->crtc[0x45] & 0x10)) {
        if (svga->crtc[0x3a] & 0x10)
            return ((svga->hwcursor_latch.addr & 0xfffff1ff) | ((svga->hwcursor_latch.addr & 0x200) << 2)) | 0x600;
        else if (((svga->gdcreg[5] & 0x60) == 0x20) || s3_accel_packed4(s3))
            return ((svga->hwcursor_latch.addr & 0xfffff0ff) | ((svga->hwcursor_latch.addr & 0x300) << 2)) | 0x300;
        else
            return svga->hwcursor_latch.addr;
    } else
        return svga->hwcursor_latch.addr;
}

static void
s3_hwcursor_draw(svga_t *svga, int displine)
{
    s3_t *s3 = (s3_t *) svga->priv;
    int         shift = 1;
    int         width = 16;
    uint16_t    dat[4] = { 0, 0, 0, 0 };
    int         xx;
    int         offset = svga->hwcursor_latch.x - svga->hwcursor_latch.xoff;
    uint32_t    fg;
    uint32_t    bg;

    s3_log("BPP=%d, crtc45=%02x, color16bitengine=%x.\n", svga->bpp, svga->crtc[0x45], svga->crtc[0x43] & 0x08);
    switch (svga->bpp) {
        case 15:
            if (s3->chip <= S3_86C924) {
                shift = 2;
                width = 8;
                fg = svga->pallook[svga->crtc[0xe]];
                bg = svga->pallook[svga->crtc[0xf]];
            } else {
                if ((s3->chip >= S3_86C928) && (s3->chip <= S3_86C805I)) {
                    if (s3->color_16bit) {
                        shift = 2;
                        width = 8;
                        fg = svga->pallook[svga->crtc[0xe]];
                        bg = svga->pallook[svga->crtc[0xf]];
                    } else {
                        if (s3->chip != S3_86C805I) {
                            if (!(svga->crtc[0x45] & 0x04)) {
                                shift = 2;
                                width = 8;
                            }
                        }
                        fg = video_15to32[s3->hwc_fg_col & 0xffff];
                        bg = video_15to32[s3->hwc_bg_col & 0xffff];
                    }
                } else {
                    fg = video_15to32[s3->hwc_fg_col & 0xffff];
                    bg = video_15to32[s3->hwc_bg_col & 0xffff];
                }
            }
            break;

        case 16:
            if (s3->chip <= S3_86C924) {
                shift = 2;
                width = 8;
                fg = svga->pallook[svga->crtc[0xe]];
                bg = svga->pallook[svga->crtc[0xf]];
            } else {
                if ((s3->chip >= S3_86C928) && (s3->chip <= S3_86C805I)) {
                    if (s3->color_16bit) {
                        shift = 2;
                        width = 8;
                        fg = svga->pallook[svga->crtc[0xe]];
                        bg = svga->pallook[svga->crtc[0xf]];
                    } else {
                        if (s3->chip != S3_86C805I) {
                            if (!(svga->crtc[0x45] & 0x04)) {
                                shift = 2;
                                width = 8;
                            }
                        }
                        fg = video_16to32[s3->hwc_fg_col & 0xffff];
                        bg = video_16to32[s3->hwc_bg_col & 0xffff];
                    }
                } else {
                    fg = video_16to32[s3->hwc_fg_col & 0xffff];
                    bg = video_16to32[s3->hwc_bg_col & 0xffff];
                }
            }
            break;

        case 24:
            if (s3->chip <= S3_86C924) {
                fg = svga->pallook[svga->crtc[0xe]];
                bg = svga->pallook[svga->crtc[0xf]];
            } else {
                fg = s3->hwc_fg_col;
                bg = s3->hwc_bg_col;
            }
            break;

        case 32:
            fg = s3->hwc_fg_col;
            bg = s3->hwc_bg_col;
            break;

        default:
            if (s3->chip >= S3_TRIO32) {
                fg = svga->pallook[s3->hwc_fg_col & 0xff];
                bg = svga->pallook[s3->hwc_bg_col & 0xff];
            } else {
                uint8_t color_mask = s3_accel_packed4(s3) ? 0x0f : 0xff;
                fg = svga->pallook[svga->crtc[0xe] & color_mask];
                bg = svga->pallook[svga->crtc[0xf] & color_mask];
            }
            break;
    }

    if (svga->interlace && svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += 16;

    uint32_t real_addr = s3_hwcursor_convert_addr(s3, svga);

    for (uint8_t x = 0; x < 64; x += 16) {
        const uint32_t remapped_addr = dword_remap(svga, real_addr);
        if (((svga->bpp == 15) || (svga->bpp == 16) || (svga->bpp == 24)) && s3->color_16bit) {
            dat[0] = svga->vram[remapped_addr & s3->vram_mask];
            dat[1] = svga->vram[(remapped_addr + 1) & s3->vram_mask];
            dat[2] = svga->vram[(remapped_addr + 2) & s3->vram_mask];
            dat[3] = svga->vram[(remapped_addr + 3) & s3->vram_mask];

            /*Windows*/
            for (xx = 0; xx < width; xx++) {
                if (offset >= 0) {
                    if (width == 8) {
                        if (!(dat[(xx & 4) ? 2 : 0] & 0x80))
                            svga->monitor->target_buffer->line[displine][offset + svga->x_add] = (dat[(xx & 4) ? 3 : 1] & 0x80) ? fg : bg;
                        else if (dat[(xx & 4) ? 3 : 1] & 0x80)
                            svga->monitor->target_buffer->line[displine][offset + svga->x_add] ^= 0xffffff;
                    } else {
                        if (!(dat[(xx & 8) ? 2 : 0] & 0x80))
                            svga->monitor->target_buffer->line[displine][offset + svga->x_add] = (dat[(xx & 8) ? 3 : 1] & 0x80) ? fg : bg;
                        else if (dat[(xx & 8) ? 3 : 1] & 0x80)
                            svga->monitor->target_buffer->line[displine][offset + svga->x_add] ^= 0xffffff;
                    }
                }

                offset++;
                s3_log("Up: Data0=%04x, Data1=%04x, Data2=%04x, Data3=%04x, xx=%d addr=%06x.\n", dat[0], dat[1], dat[2], dat[3], xx, remapped_addr);
                if (shift == 2) {
                    dat[(xx & 4) ? 2 : 0] <<= shift;
                    dat[(xx & 4) ? 3 : 1] <<= shift;
                } else {
                    dat[(xx & 8) ? 2 : 0] <<= shift;
                    dat[(xx & 8) ? 3 : 1] <<= shift;
                }
            }
        } else {
            dat[0] = (svga->vram[remapped_addr & s3->vram_mask] << 8) | svga->vram[(remapped_addr + 1) & s3->vram_mask];
            dat[1] = (svga->vram[(remapped_addr + 2) & s3->vram_mask] << 8) | svga->vram[(remapped_addr + 3) & s3->vram_mask];

            if (svga->crtc[0x55] & 0x10) {
                /*X11*/
                for (xx = 0; xx < 16; xx++) {
                    if (offset >= 0) {
                        if (dat[0] & 0x8000)
                            svga->monitor->target_buffer->line[displine][offset + svga->x_add] = (dat[1] & 0x8000) ? fg : bg;
                    }

                    offset++;
                    dat[0] <<= shift;
                    dat[1] <<= shift;
                }
            } else {
                /*Windows*/
                for (xx = 0; xx < width; xx++) {
                    if (offset >= 0) {
                        if (!(dat[0] & 0x8000))
                            svga->monitor->target_buffer->line[displine][offset + svga->x_add] = (dat[1] & 0x8000) ? fg : bg;
                        else if (dat[1] & 0x8000)
                            svga->monitor->target_buffer->line[displine][offset + svga->x_add] ^= 0xffffff;
                    }

                    offset++;
                    dat[0] <<= shift;
                    dat[1] <<= shift;
                }
            }
        }
        svga->hwcursor_latch.addr += 4;
        real_addr = s3_hwcursor_convert_addr(s3, svga);
    }

    if (svga->interlace && !svga->hwcursor_oddeven)
        svga->hwcursor_latch.addr += 16;
}

#define CLAMP(x)                      \
    do {                              \
        if ((x) & ~0xff)              \
            x = ((x) < 0) ? 0 : 0xff; \
    } while (0)

/* The secondary stream is read through the VRAM mask: the guest sets its
   address and stride, and a line that runs past the end of video memory
   wraps within it instead of reading host memory. */
#define OVL(n)   svga->vram[(src + (n)) & svga->vram_mask]
#define OVL16(n) (OVL(n) | (OVL((n) + 1) << 8))

/* The stored Y, U/Cb and V/Cr bytes of a pixel, laid out like the chroma key registers, for chroma keying (the 16-bit
   RGB formats keep their stored value there for the key bit). */
#define YUV_RAW(i, y, u, v) kyuv[i] = ((uint32_t) (y) << 16) | ((uint32_t) (u) << 8) | (uint32_t) (v)

/* One pixel from luma and colour differences scaled by 256. r[] holds the low byte of the 0x00RRGGBB output (blue)
   and b[] the high byte (red), as in the RGB decoders. */
#define YUV_PIXEL(i, y, dr, dg, db)     \
    do {                                \
        b[i] = ((y) + (dr) + 128) >> 8; \
        CLAMP(b[i]);                    \
        g[i] = ((y) - (dg) + 128) >> 8; \
        CLAMP(g[i]);                    \
        r[i] = ((y) + (db) + 128) >> 8; \
        CLAMP(r[i]);                    \
    } while (0)

/* YCbCr-16 (4:2:2), 16-240 input range: Y0 Cb Y1 Cr, ITU-R BT.601 studio range (as measured on a Trio64V+ and a
   ViRGE/VX). x256: luma 1.164, Cr to red 1.596, Cb and Cr to green 0.392 and 0.813, Cb to blue 2.017. */
#define DECODE_YCbCr()                                    \
    do {                                                  \
        for (int c = 0; c < 2; c++) {                     \
            int y0 = 298 * (OVL(0) - 16);                 \
            int cb = OVL(1) - 128;                        \
            int y1 = 298 * (OVL(2) - 16);                 \
            int cr = OVL(3) - 128;                        \
            YUV_RAW(x_write, OVL(0), OVL(1), OVL(3));     \
            YUV_RAW(x_write + 1, OVL(2), OVL(1), OVL(3)); \
            src += 4;                                     \
                                                          \
            YUV_PIXEL(x_write, y0, 409 * cr,              \
                      100 * cb + 208 * cr, 516 * cb);     \
            YUV_PIXEL(x_write + 1, y1, 409 * cr,          \
                      100 * cb + 208 * cr, 516 * cb);     \
                                                          \
            x_write = (x_write + 2) & 7;                  \
        }                                                 \
    } while (0)

/* YUV (2:1:1): Y0 U Y2 V for four pixels, each luma sample shown on two pixels, U and V as in YUV-16 (as measured on a
   Trio64V+ and a ViRGE/VX). */
#define DECODE_YUV211()                                                 \
    do {                                                                \
        int y0 = OVL(0) << 8;                                           \
        int u  = (int8_t) OVL(1);                                       \
        int y2 = OVL(2) << 8;                                           \
        int v  = (int8_t) OVL(3);                                       \
        YUV_RAW(x_write, OVL(0), OVL(1), OVL(3));                       \
        YUV_RAW(x_write + 1, OVL(0), OVL(1), OVL(3));                   \
        YUV_RAW(x_write + 2, OVL(2), OVL(1), OVL(3));                   \
        YUV_RAW(x_write + 3, OVL(2), OVL(1), OVL(3));                   \
        src += 4;                                                       \
                                                                        \
        YUV_PIXEL(x_write, y0, 359 * v, 88 * u + 183 * v, 454 * u);     \
        YUV_PIXEL(x_write + 1, y0, 359 * v, 88 * u + 183 * v, 454 * u); \
        YUV_PIXEL(x_write + 2, y2, 359 * v, 88 * u + 183 * v, 454 * u); \
        YUV_PIXEL(x_write + 3, y2, 359 * v, 88 * u + 183 * v, 454 * u); \
                                                                        \
        x_write = (x_write + 4) & 7;                                    \
    } while (0)

/* YUV-16 (4:2:2): Y0 U Y1 V, full-range luma and signed U and V, BT.601 matrix (as measured on a Trio64V+ and a
   ViRGE/VX; DB018 only says "0-255 input range", the ViRGE book "-128 to 127"). x256: V to red 1.402, U and V to green
   0.344 and 0.714, U to blue 1.772. */
#define DECODE_YUV422()                                   \
    do {                                                  \
        for (int c = 0; c < 2; c++) {                     \
            int y0 = OVL(0) << 8;                         \
            int u  = (int8_t) OVL(1);                     \
            int y1 = OVL(2) << 8;                         \
            int v  = (int8_t) OVL(3);                     \
            YUV_RAW(x_write, OVL(0), OVL(1), OVL(3));     \
            YUV_RAW(x_write + 1, OVL(2), OVL(1), OVL(3)); \
            src += 4;                                     \
                                                          \
            YUV_PIXEL(x_write, y0, 359 * v,               \
                      88 * u + 183 * v, 454 * u);         \
            YUV_PIXEL(x_write + 1, y1, 359 * v,           \
                      88 * u + 183 * v, 454 * u);         \
                                                          \
            x_write = (x_write + 2) & 7;                  \
        }                                                 \
    } while (0)

#define DECODE_RGB555()                                                         \
    do {                                                                        \
        int c;                                                                  \
                                                                                \
        for (c = 0; c < 4; c++) {                                               \
            uint16_t dat;                                                       \
                                                                                \
            dat = OVL16(0);                                                     \
            src += 2;                                                           \
                                                                                \
            r[x_write + c]    = ((dat & 0x001f) << 3) | ((dat & 0x001f) >> 2);  \
            g[x_write + c]    = ((dat & 0x03e0) >> 2) | ((dat & 0x03e0) >> 7);  \
            b[x_write + c]    = ((dat & 0x7c00) >> 7) | ((dat & 0x7c00) >> 12); \
            kyuv[x_write + c] = dat;                                            \
        }                                                                       \
        x_write = (x_write + 4) & 7;                                            \
    } while (0)

#define DECODE_RGB565()                                                         \
    do {                                                                        \
        int c;                                                                  \
                                                                                \
        for (c = 0; c < 4; c++) {                                               \
            uint16_t dat;                                                       \
                                                                                \
            dat = OVL16(0);                                                     \
            src += 2;                                                           \
                                                                                \
            r[x_write + c]    = ((dat & 0x001f) << 3) | ((dat & 0x001f) >> 2);  \
            g[x_write + c]    = ((dat & 0x07e0) >> 3) | ((dat & 0x07e0) >> 9);  \
            b[x_write + c]    = ((dat & 0xf800) >> 8) | ((dat & 0xf800) >> 13); \
            kyuv[x_write + c] = dat;                                            \
        }                                                                       \
        x_write = (x_write + 4) & 7;                                            \
    } while (0)

#define DECODE_RGB888()              \
    do {                             \
        int c;                       \
                                     \
        for (c = 0; c < 4; c++) {    \
            r[x_write + c] = OVL(0); \
            g[x_write + c] = OVL(1); \
            b[x_write + c] = OVL(2); \
            src += 3;                \
        }                            \
        x_write = (x_write + 4) & 7; \
    } while (0)

#define DECODE_XRGB8888()            \
    do {                             \
        int c;                       \
                                     \
        for (c = 0; c < 4; c++) {    \
            r[x_write + c] = OVL(0); \
            g[x_write + c] = OVL(1); \
            b[x_write + c] = OVL(2); \
            src += 4;                \
        }                            \
        x_write = (x_write + 4) & 7; \
    } while (0)

#define OVERLAY_SAMPLE()            \
    do {                            \
        switch (s3->streams.sdif) { \
            case 1:                 \
                DECODE_YCbCr();     \
                break;              \
            case 2:                 \
                DECODE_YUV422();    \
                break;              \
            case 3:                 \
                DECODE_RGB555();    \
                break;              \
            case 4:                 \
                DECODE_YUV211();    \
                break;              \
            case 5:                 \
                DECODE_RGB565();    \
                break;              \
            case 6:                 \
                DECODE_RGB888();    \
                break;              \
            case 7:                 \
            default:                \
                DECODE_XRGB8888();  \
                break;              \
        }                           \
    } while (0)

/* Blend modes (MM81A0 26-24 = 010b, 011b): (Pp x Kp + Ps x Ks) / 8 per colour. */
static uint32_t
s3_trio64v_blend(uint32_t pri, uint32_t sec, int kp, int ks)
{
    uint32_t out = 0;

    for (int sh = 0; sh < 24; sh += 8) {
        int c = ((((pri >> sh) & 0xff) * kp) + (((sec >> sh) & 0xff) * ks)) >> 3;

        out |= (uint32_t) MIN(c, 0xff) << sh;
    }

    return out;
}

/* 2x stretch of the primary stream (MM8180 30-28): 001 replicates the pixels, 010 interpolates them. */
static bool
s3_trio64v_pri_stretch(const s3_t *s3)
{
    const int psfc = (s3->streams.pri_ctrl >> 28) & 7;

    return (psfc == 1) || (psfc == 2);
}

static uint32_t
s3_trio64v_pri_pixel(const s3_t *s3, uint32_t addr)
{
    svga_t        *svga = (svga_t *) &s3->svga;
    const uint32_t mask = svga->vram_display_mask;
    const uint32_t b0   = svga->vram[addr & mask];
    const uint32_t b1   = svga->vram[(addr + 1) & mask];
    const uint32_t b2   = svga->vram[(addr + 2) & mask];

    switch ((s3->streams.pri_ctrl >> 24) & 7) {
        case 0: /* RGB-8 (CLUT) */
            return svga->map8[b0 & svga->dac_mask];
        case 3: /* KRGB-16 (1.5.5.5) */
            return svga->conv_16to32(svga, b0 | (b1 << 8), 15);
        case 5: /* RGB-16 (5.6.5) */
            return svga->conv_16to32(svga, b0 | (b1 << 8), 16);
        default: /* RGB-24 (8.8.8), XRGB-32 (X.8.8.8) */
            return b0 | (b1 << 8) | (b2 << 16);
    }
}

/* One line of a primary stream stretched by 2 (as measured on a Trio64V+): every stored pixel on two output pixels, or
   with interpolation the stored pixel and its average with the next one. The first stored line is shown once and the
   others twice; linedbl repeats every line, so the odd output lines take the next one. */
static void
s3_trio64v_render_pri_stretch(svga_t *svga)
{
    static const uint8_t bytes[8] = { 1, 1, 1, 2, 1, 2, 3, 4 };
    const s3_t          *s3       = (const s3_t *) svga->priv;
    const int            bpp      = bytes[(s3->streams.pri_ctrl >> 24) & 7];
    const bool           interp   = ((s3->streams.pri_ctrl >> 28) & 7) == 2;
    const uint32_t       addr     = svga->memaddr + ((svga->displine & 1) ? s3->streams.pri_stride : 0);
    const uint32_t       last     = addr + (((uint32_t) svga->hdisp >> 1) * bpp);
    const int            y        = svga->displine + svga->y_add;
    bitmap_t            *target   = svga->monitor->target_buffer;
    bool                 changed  = !!svga->fullchange;
    uint32_t            *p;
    uint32_t             px;

    if ((target == NULL) || (y < 0) || (y >= target->h) || (target->line[y] == NULL))
        return;

    for (uint32_t page = addr >> 12; page <= (last >> 12); page++)
        changed |= !!svga->changedvram[page & (svga->vram_display_mask >> 12)];
    if (!changed)
        return;

    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    p  = &target->line[y][svga->x_add];
    px = s3_trio64v_pri_pixel(s3, addr);
    for (int x = 0; (x < svga->hdisp) && ((svga->x_add + x + 1) < target->w); x += 2) {
        const uint32_t next = s3_trio64v_pri_pixel(s3, addr + ((x >> 1) + 1) * bpp);

        p[x]     = px;
        p[x + 1] = interp ? s3_trio64v_blend(px, next, 4, 4) : px;
        px       = next;
    }
}

static bool
s3_trio64v_colorkey(s3_t* s3, uint32_t x, uint32_t y)
{
    svga_t* svga = &s3->svga;
    uint8_t comp_r = 0, comp_g = 0, comp_b = 0;
    uint8_t r = 0, g = 0, b = 0;
    uint8_t bytes_per_pel = 1;
    uint8_t shift = ((s3->streams.chroma_ctrl >> 24) & 7) ^ 7;
    bool is15bpp = false;

    uint32_t  base_addr = svga->memaddr_latch << 2;
    uint32_t  stride    = s3->streams.pri_stride;
    const int format    = (s3->streams.pri_ctrl >> 24) & 7;

    if (!s3->color_key_enabled)
        return true;

    if (y > 2048)
        return true;
    if (s3_trio64v_pri_stretch(s3)) {
        x >>= 1;
        y = (y + 1) >> 1;
    }
    if (!(s3->streams.chroma_ctrl & (1 << 28))) {
        /* Key disabled: the K bit of a KRGB-16 pixel decides, 0 shows the secondary stream. The chip takes the top bit of
           an RGB-16 pixel (red) or of an 8 bpp index the same way (as measured on a Trio64V+). */
        if ((format == 3) || (format == 5))
            return !(svga->vram[(base_addr + (stride * y) + x * 2 + 1) & svga->vram_mask] & 0x80);
        if (format == 0)
            return !(svga->vram[(base_addr + (stride * y) + x) & svga->vram_mask] & 0x80);
        return true;
    }

    comp_r = (s3->streams.chroma_ctrl >> 16) & 0xFF;
    comp_g = (s3->streams.chroma_ctrl >> 8) & 0xFF;
    comp_b = (s3->streams.chroma_ctrl) & 0xFF;

    if (format == 7)
        bytes_per_pel = 4;
    else if (format == 6)
        bytes_per_pel = 3;
    else if ((format == 5) || (format == 3)) {
        bytes_per_pel = 2;
        is15bpp       = (format == 3);
    }

    switch (bytes_per_pel) {
        default:
            break;
        case 1: {
            const uint8_t index = svga->vram[(base_addr + (stride * y) + x * bytes_per_pel) & svga->vram_mask];
            r = svga->vgapal[index].r << 2;
            g = svga->vgapal[index].g << 2;
            b = svga->vgapal[index].b << 2;
            break;
        }
        case 2: {
            const uint16_t col = *(uint16_t*)&svga->vram[(base_addr + (stride * y) + x * bytes_per_pel) & svga->vram_mask];
            if (is15bpp) {
                r = ((col >> 10) & 0x1f) << 3;
                g = ((col >> 5) & 0x1f) << 3;
                b = (col & 0x1f) << 3;
            } else {
                r = ((col >> 11) & 0x1f) << 3;
                g = ((col >> 5) & 0x3f) << 2;
                b = (col & 0x1f) << 3;
            }
            break;
        }
        case 3: {
            uint8_t *col = &svga->vram[(base_addr + (stride * y) + x * bytes_per_pel) & svga->vram_mask];
            r = col[0];
            g = col[1];
            b = col[2];
            break;
        }
        case 4: {
            const uint32_t col = *(uint32_t*)&svga->vram[(base_addr + (stride * y) + x * bytes_per_pel) & svga->vram_mask];
            r = (col >> 16) & 0xFF;
            g = (col >> 8) & 0xFF;
            b = col & 0xFF;
            break;
        }
    }

    r >>= shift;
    g >>= shift;
    b >>= shift;
    comp_r >>= shift;
    comp_g >>= shift;
    comp_b >>= shift;

    return !!(r == comp_r && g == comp_g && b == comp_b);
}

/* Color key against a VGA background pixel: the key is an RGB 8.8.8 value
   compared to the given number of bits. The pixel is a 6-bit palette entry
   widened with zeros, as for an 8 bpp primary stream (measured on a
   Trio64V+), so leave out the two bits the palette conversion filled in. */
static bool
s3_trio64v_colorkey_vga(const s3_t *s3, uint32_t pixel)
{
    const uint32_t key   = s3->streams.chroma_ctrl;
    const int      shift = ((key >> 24) & 7) ^ 7;
    const uint32_t mask  = (0xffu >> shift) << shift;

    if (!s3->color_key_enabled || !(key & (1 << 28)))
        return true;

    pixel &= 0xfcfcfc;

    return ((((pixel >> 16) ^ (key >> 16)) & mask) == 0) &&
           ((((pixel >> 8) ^ (key >> 8)) & mask) == 0) &&
           (((pixel ^ key) & mask) == 0);
}

/* Colour or chroma key on the secondary stream (MM81A0 26-24 = 110b): a YUV or YCbCr pixel matches when its stored
   bytes lie within MM8184 and MM8194 (inclusive, the precision field is not used), an RGB pixel when it equals the
   colour in MM8184 in the bits the precision field selects.
   With the key disabled (MM8184 bit 28 = 0) the K bit of a KRGB-16 pixel decides: 0 shows the primary stream. The chip
   takes bit 15 of the stored 16 bits also in the other 16-bit formats (as measured on a Trio64V+): the top bit of red in
   RGB-16, and of U/Cb for the first and V/Cr for the second pixel of a 4:2:2 pair (i = source pixel). */
static bool
s3_trio64v_sec_key(const s3_t *s3, uint32_t sec, uint32_t yuv, int i)
{
    const uint32_t lo   = s3->streams.chroma_ctrl;
    const uint32_t hi   = s3->streams.chroma_upper_bound;
    const int      sdif = s3->streams.sdif;

    if (!s3->color_key_enabled)
        return false;

    if (!(lo & (1 << 28))) {
        if ((sdif == 3) || (sdif == 5))
            return !(yuv & 0x8000);
        if ((sdif == 1) || (sdif == 2))
            return !(yuv & ((i & 1) ? 0x0080 : 0x8000));
        return false;
    }

    if ((sdif == 1) || (sdif == 2) || (sdif == 4)) {
        for (int sh = 0; sh < 24; sh += 8) {
            const uint32_t c = (yuv >> sh) & 0xff;

            if ((c < ((lo >> sh) & 0xff)) || (c > ((hi >> sh) & 0xff)))
                return false;
        }
        return true;
    }

    const int      shift = ((lo >> 24) & 7) ^ 7;
    const uint32_t mask  = ((0xffu >> shift) << shift) * 0x010101u;

    return (sec & mask) == (lo & mask);
}

/* 001b (primary stream on top) shows the secondary stream only outside the primary stream window, which is not
   displayed here (the picture is the primary stream window); 100b and 111b are reserved. */
static bool
s3_trio64v_secondary_shown(const s3_t *s3)
{
    const int compose = (s3->streams.blend_ctrl >> 24) & 7;

    return (compose != 0b001) && (compose != 0b100) && (compose != 0b111);
}

/* Decodes the secondary stream pixels of one line: ovl_pix[i] (RGB) and ovl_key[i] (stored YUV bytes) for source pixel
   i, and ovl_map[x], the source pixel of output pixel x from the horizontal DDA (Bresenham from the initial value
   2(W0-1) - (W1-1): test, then add 2 K2 and go to the next source pixel, or add 2 K1). Includes the source pixel after
   the last one shown. Returns the number of source pixels decoded. */
static int
s3_trio64v_overlay_fetch(s3_t *s3, uint32_t src, int x_size)
{
    const svga_t *svga = &s3->svga;
    int           r[8];
    int           g[8];
    int           b[8];
    uint32_t      kyuv[8] = { 0 };
    int           x_read  = 4;
    int           x_write = 4;
    int           acc     = s3->streams.dda_horiz_accumulator;
    int           n       = 0;

    OVERLAY_SAMPLE();
    s3->ovl_pix[0] = r[x_read] | (g[x_read] << 8) | (b[x_read] << 16);
    s3->ovl_key[0] = kyuv[x_read];

    for (int x = 0; x < x_size; x++) {
        s3->ovl_map[x] = n;
        if (acc >= 0) {
            if ((x_read ^ (x_read + 1)) & ~3)
                OVERLAY_SAMPLE();

            x_read = (x_read + 1) & 7;
            n++;
            s3->ovl_pix[n] = r[x_read] | (g[x_read] << 8) | (b[x_read] << 16);
            s3->ovl_key[n] = kyuv[x_read];

            acc += 2 * s3->streams.k2_horiz_scale;
        } else
            acc += 2 * s3->streams.k1_horiz_scale;
    }

    return n + 1;
}

/* Weight in eighths of the next source pixel for output position k of a run of n output pixels showing the same source
   pixel: about 8k/n, at most 5, as measured on a Trio64V+ for runs of 1 to 4 (0, 4; 0, 3, 5; 0, 2, 4, 5). */
static int
s3_trio64v_run_weight(int k, int n)
{
    return k ? MIN((16 * k + n) / (2 * n), 5) : 0;
}

/* Weighted sum (weights in eighths, total 8) of the pixels around output pixel x. */
static uint32_t
s3_trio64v_filter(const s3_t *s3, int x, int x_size, const int *w, int taps)
{
    uint32_t out = 0;

    for (int sh = 0; sh < 24; sh += 8) {
        int c = 0;

        for (int t = 0; t < taps; t++) {
            const int xt = MIN(MAX(x + t - (taps / 2), 0), x_size - 1);

            c += ((s3->ovl_pix[s3->ovl_map[xt]] >> sh) & 0xff) * w[t];
        }

        out |= (uint32_t) MIN(c >> 3, 0xff) << sh;
    }

    return out;
}

static void
s3_trio64v_overlay_draw(svga_t *svga, int displine)
{
    s3_t       *s3     = (s3_t *) svga->priv;
    const int   vga_bg = s3->streams.vga_bg;
    const int   pri_x  = vga_bg ? 1 : s3->streams.pri_x;
    const int   pri_w  = vga_bg ? (svga->hdisp - 1) : s3->streams.pri_w;
    /* Both start registers hold X + 1 (DB018 MM81F0/MM81F8), so their difference is the screen position. */
    const int   offset = s3->streams.sec_x - pri_x;
    const int   mode   = (s3->streams.blend_ctrl >> 24) & 7;
    const int   kp     = (s3->streams.blend_ctrl >> 10) & 7;
    const int   ks     = (s3->streams.blend_ctrl >> 2) & 7;
    const int   sfc    = (s3->streams.sec_ctrl >> 28) & 7; /* horizontal filter */
    int         x_size;
    int         ns;
    int         run_start = 0;
    int         run_len   = 0;
    bitmap_t   *target    = svga->monitor->target_buffer;
    uint32_t   *line      = NULL;
    int         left;
    int         right;

    /* Draw only within the picture and the target buffer. The window
       registers can change while the overlay is on, and a window that
       starts left of the primary one or ends past the line must not
       reach outside them. */
    if ((target != NULL) && (displine >= 0) && (displine < target->h))
        line = target->line[displine];
    left  = MAX(svga->x_add, 0);
    right = (target != NULL) ? MIN(svga->x_add + svga->hdisp + svga->scrollcache, target->w) : 0;

    if ((offset + s3->streams.sec_w) > pri_w)
        x_size = (pri_w - offset) + 1;
    else
        x_size = s3->streams.sec_w + 1;
    x_size = MIN(x_size, 2048);

    ns = s3_trio64v_overlay_fetch(s3, svga->overlay_latch.addr, x_size);

    for (int x = 0; x < x_size; x++) {
        static const int linear2[3] = { 2, 4, 2 };
        static const int linear4[5] = { 1, 2, 2, 2, 1 };
        const int        pos        = svga->x_add + offset + x;
        const int        i          = s3->ovl_map[x];
        uint32_t         sec        = s3->ovl_pix[i];
        int              wn;

        switch (sfc) {
            case 1: /* linear 0-2-4-2-0 over the replicated pixels */
                sec = s3_trio64v_filter(s3, x, x_size, linear2, 3);
                break;
            case 2: /* bi-linear: weight of the next source pixel by the position in the run */
                if ((x == 0) || (i != s3->ovl_map[x - 1])) {
                    run_start = x;
                    run_len   = 1;
                    while (((x + run_len) < x_size) && (s3->ovl_map[x + run_len] == i))
                        run_len++;
                }
                wn  = s3_trio64v_run_weight(x - run_start, run_len);
                sec = s3_trio64v_blend(sec, s3->ovl_pix[MIN(i + 1, ns - 1)], 8 - wn, wn);
                break;
            case 3: /* linear 1-2-2-2-1 over the replicated pixels */
                sec = s3_trio64v_filter(s3, x, x_size, linear4, 5);
                break;
            default:
                break;
        }

        if ((line != NULL) && (pos >= left) && (pos < right)) {
            switch (mode) {
                case 0b010: /* Dissolve: the 3-bit weight 8 - Kp is 0 for Kp = 0 (black on a Trio64V+) */
                    line[pos] = s3_trio64v_blend(line[pos], sec, kp, (8 - kp) & 7);
                    break;
                case 0b011: /* Fade */
                    line[pos] = s3_trio64v_blend(line[pos], sec, kp, ks);
                    break;
                case 0b110: /* Key on the secondary stream: on a match the primary stream pixel stays */
                    if (!s3_trio64v_sec_key(s3, sec, s3->ovl_key[i], i))
                        line[pos] = sec;
                    break;
                case 0b101: /* Colour key on the primary stream */
                    if (vga_bg ? s3_trio64v_colorkey_vga(s3, line[pos]) : s3_trio64v_colorkey(s3, offset + x, displine - svga->y_add))
                        line[pos] = sec;
                    break;
                default: /* 000: opaque, the key is only compared in 101 and 110 (DB018 10.3.3) */
                    line[pos] = sec;
                    break;
            }
        }
    }

    /* From the initial value -(H1-1): add 2 K1, then on >= 0 add 2 (K2 - K1) and go to the next source line. Over a VGA
       mode background a source line lasts until the end of a VGA row: a step on another scan line of the row is lost
       (as measured on a Trio64V+ in mode 13h). */
    svga->overlay_latch.v_acc += 2 * s3->streams.k1_vert_scale;
    if (svga->overlay_latch.v_acc >= 0) {
        svga->overlay_latch.v_acc += 2 * (s3->streams.k2_vert_scale - s3->streams.k1_vert_scale);
        if (!vga_bg || (((displine - svga->y_add + 1) % s3->streams.vga_line_rep) == 0))
            svga->overlay_latch.addr += s3->streams.sec_stride;
    }
}

static void
s3_io_remove_alt(s3_t *s3)
{
    if (!s3->translate)
        return;

    io_removehandler(0x4148, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0x4548, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0x4948, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0x8148, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0x8548, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0x8948, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0x8d48, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0x9148, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0x9548, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0x9948, 0x0004, s3_accel_in, s3_accel_in_w, NULL, s3_accel_out, s3_accel_out_w, NULL, s3);
    io_removehandler(0x9d48, 0x0002, s3_accel_in, s3_accel_in_w, NULL, s3_accel_out, s3_accel_out_w, NULL, s3);
    io_removehandler(0xa148, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xa548, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xa948, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xad48, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    if (s3->chip >= S3_86C928)
        io_removehandler(0xb148, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, s3_accel_out_w, s3_accel_out_l, s3);
    else
        io_removehandler(0xb148, 0x0002, s3_accel_in, s3_accel_in_w, NULL, s3_accel_out, s3_accel_out_w, s3_accel_out_l, s3);
    io_removehandler(0xb548, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xb948, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xbd48, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xd148, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xe148, 0x0004, s3_accel_in, s3_accel_in_w, s3_accel_in_l, s3_accel_out, s3_accel_out_w, s3_accel_out_l, s3);
    io_removehandler(0xe548, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xe948, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xed48, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
}

static void
s3_io_remove(s3_t *s3)
{
    io_removehandler(0x03a0, 0x0040, s3_in, NULL, NULL, s3_out, NULL, NULL, s3);
    io_removehandler(0x82ec, 0x0002, s3_in, NULL, NULL, s3_out, NULL, NULL, s3);

    io_removehandler(0x02e8, 0x0002, s3_in, NULL, NULL, NULL, NULL, NULL, s3);
    io_removehandler(0x42e8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0x46e8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0x4ae8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0x82e8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0x86e8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0x8ae8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0x8ee8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0x92e8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0x96e8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0x9ae8, 0x0004, s3_accel_in, s3_accel_in_w, NULL, s3_accel_out, s3_accel_out_w, NULL, s3);
    io_removehandler(0x9ee8, 0x0002, s3_accel_in, s3_accel_in_w, NULL, s3_accel_out, s3_accel_out_w, NULL, s3);
    io_removehandler(0xa2e8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xa6e8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xaae8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xaee8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    if (s3->chip >= S3_86C928)
        io_removehandler(0xb2e8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, s3_accel_out_w, s3_accel_out_l, s3);
    else
        io_removehandler(0xb2e8, 0x0002, s3_accel_in, s3_accel_in_w, NULL, s3_accel_out, s3_accel_out_w, s3_accel_out_l, s3);
    io_removehandler(0xb6e8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xbae8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xbee8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xcae8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xd2e8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xe2e8, 0x0004, s3_accel_in, s3_accel_in_w, s3_accel_in_l, s3_accel_out, s3_accel_out_w, s3_accel_out_l, s3);
    io_removehandler(0xe6e8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xeae8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xeee8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_removehandler(0xfee8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);

    s3_io_remove_alt(s3);
}

static void
s3_io_set_alt(s3_t *s3)
{
    const svga_t *svga = &s3->svga;

    if (!s3->translate)
        return;

    if ((s3->chip == S3_VISION968 || s3->chip == S3_VISION868) && (svga->seqregs[9] & 0x80))
        return;

    io_sethandler(0x4148, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_sethandler(0x46e8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_sethandler(0x4948, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    if (s3->chip == S3_TRIO64 || s3->chip >= S3_TRIO64V || s3->chip == S3_VISION968 || s3->chip == S3_VISION868) {
        io_sethandler(0x8148, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x8548, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x8948, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x8d48, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x9148, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x9548, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    } else {
        io_sethandler(0x8148, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x8548, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x8948, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x8d48, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x9148, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x9548, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    }
    if (s3->chip == S3_VISION968 || s3->chip == S3_VISION868 || s3->chip == S3_TRIO64) /* with CMD2 */
        io_sethandler(0x9948, 0x0004, s3_accel_in, s3_accel_in_w, NULL, s3_accel_out, s3_accel_out_w, NULL, s3);
    else
        io_sethandler(0x9948, 0x0002, s3_accel_in, s3_accel_in_w, NULL, s3_accel_out, s3_accel_out_w, NULL, s3);

    io_sethandler(0x9d48, 0x0002, s3_accel_in, s3_accel_in_w, NULL, s3_accel_out, s3_accel_out_w, NULL, s3);
    io_sethandler(0xa148, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_sethandler(0xa548, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_sethandler(0xa948, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_sethandler(0xad48, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    if (s3->chip >= S3_86C928)
        io_sethandler(0xb148, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, s3_accel_out_w, s3_accel_out_l, s3);
    else
        io_sethandler(0xb148, 0x0002, s3_accel_in, s3_accel_in_w, NULL, s3_accel_out, s3_accel_out_w, s3_accel_out_l, s3);
    io_sethandler(0xb548, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_sethandler(0xb948, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_sethandler(0xbd48, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_sethandler(0xe148, 0x0004, s3_accel_in, s3_accel_in_w, s3_accel_in_l, s3_accel_out, s3_accel_out_w, s3_accel_out_l, s3);
    if (s3->chip == S3_VISION968 || s3->chip == S3_VISION868) {
        io_sethandler(0xd148, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0xe548, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0xe948, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0xed48, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    }
}

static void
s3_io_set(s3_t *s3)
{
    const svga_t *svga = &s3->svga;

    if (s3_is_pc98(s3))
        return;
    s3_io_remove(s3);

    if (!(svga->miscout & 0x01))
        io_sethandler(0x03a0, 0x0020, s3_in, NULL, NULL, s3_out, NULL, NULL, s3);
    io_sethandler(0x03c0, 0x0020, s3_in, NULL, NULL, s3_out, NULL, NULL, s3);

    if ((s3->chip == S3_VISION968 || s3->chip == S3_VISION868) && (svga->seqregs[9] & 0x80)) {
        return;
    }

    io_sethandler(0x82ec, 0x0002, s3_in, NULL, NULL, s3_out, NULL, NULL, s3);

    io_sethandler(0x02e8, 0x0002, s3_in, NULL, NULL, NULL, NULL, NULL, s3);
    io_sethandler(0x42e8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_sethandler(0x46e8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_sethandler(0x4ae8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    if (s3->chip == S3_TRIO64 || s3->chip >= S3_TRIO64V || s3->chip == S3_VISION968 || s3->chip == S3_VISION868) {
        io_sethandler(0x82e8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x86e8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x8ae8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x8ee8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x92e8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x96e8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    } else {
        io_sethandler(0x82e8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x86e8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x8ae8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x8ee8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x92e8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0x96e8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    }
    if (s3->chip == S3_VISION968 || s3->chip == S3_VISION868 || s3->chip == S3_TRIO64) /* with CMD2 (9AEAh) */
        io_sethandler(0x9ae8, 0x0004, s3_accel_in, s3_accel_in_w, NULL, s3_accel_out, s3_accel_out_w, NULL, s3);
    else
        io_sethandler(0x9ae8, 0x0002, s3_accel_in, s3_accel_in_w, NULL, s3_accel_out, s3_accel_out_w, NULL, s3);

    io_sethandler(0x9ee8, 0x0002, s3_accel_in, s3_accel_in_w, NULL, s3_accel_out, s3_accel_out_w, NULL, s3);
    io_sethandler(0xa2e8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_sethandler(0xa6e8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_sethandler(0xaae8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_sethandler(0xaee8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    if (s3->chip >= S3_86C928)
        io_sethandler(0xb2e8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, s3_accel_out_w, s3_accel_out_l, s3);
    else
        io_sethandler(0xb2e8, 0x0002, s3_accel_in, s3_accel_in_w, NULL, s3_accel_out, s3_accel_out_w, s3_accel_out_l, s3);
    io_sethandler(0xb6e8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_sethandler(0xbae8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_sethandler(0xbee8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_sethandler(0xcae8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_sethandler(0xe2e8, 0x0004, s3_accel_in, s3_accel_in_w, s3_accel_in_l, s3_accel_out, s3_accel_out_w, s3_accel_out_l, s3);
    if (s3->chip == S3_VISION968 || s3->chip == S3_VISION868) {
        io_sethandler(0xd2e8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0xe6e8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        io_sethandler(0xeee8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    }
    /* PAT_Y/PAT_X: the 868/968 and the Trio64 (Trio32/64 book p. 18-25) */
    if ((s3->chip == S3_VISION968) || (s3->chip == S3_VISION868) || (s3->chip == S3_TRIO64))
        io_sethandler(0xeae8, 0x0004, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
    io_sethandler(0xfee8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);

    s3_io_set_alt(s3);
}

/* Display start address bits 16 and up. CR69 is a register of its own:
   when it is not 0, it replaces the older bits in CR31 and CR51, and
   writing CR31 or CR51 does not change it. */
static uint32_t
s3_ma_ext(const s3_t *s3)
{
    return s3->ma_ext69 ? s3->ma_ext69 : s3->ma_ext;
}

/* Work out the 64 KB page at A0000h from the plain CR35/CR51/CR6A registers and
   apply it. CR35, CR51 and CR6A stay plain registers (svga->crtc[]); the page is
   computed here, in one place. On the chips with CR6A (Vision864/868/964/968 and
   the Trio family, everything >= S3_VISION964 in the enum) a non-zero CR6A field
   holds CPU base address bits and takes priority over the CR35 bits 3-0 / CR51
   bits 3-2 fields: bits 6-0 (0x7F) on Vision964/968, bits 5-0 (0x3F) on
   Vision864/868 and the Trios. CR31 bit 0 = 0 disables the bank registers on
   these chips, in enhanced mode (CR31 bit 3) as well as in normal VGA mode. */
static void
s3_update_bank(s3_t *s3)
{
    svga_t *svga = &s3->svga;
    uint8_t bank = 0;

    if (s3->chip >= S3_TRIO32) {
        if (svga->crtc[0x31] & 0x01) {
            if (svga->crtc[0x6a] & 0x3f)
                bank = svga->crtc[0x6a] & 0x3f;
            else
                bank = (svga->crtc[0x35] & 0x0f) | ((svga->crtc[0x51] & 0x0c) << 2);
        }
    } else if (s3->chip >= S3_VISION964) {
        const uint8_t cr6a_mask = ((s3->chip == S3_VISION864) || (s3->chip == S3_VISION868)) ? 0x3f : 0x7f;

        if (svga->crtc[0x31] & 0x01) {
            if (svga->crtc[0x6a] & cr6a_mask)
                bank = svga->crtc[0x6a] & cr6a_mask;
            else
                bank = (svga->crtc[0x35] & 0x0f) | ((svga->crtc[0x51] & 0x0c) << 2);
        }
    } else if ((s3->chip == S3_86C801) || (s3->chip == S3_86C805) || (s3->chip == S3_86C805I)) {
        bank = (svga->crtc[0x35] & 0x0f) | ((svga->crtc[0x51] & 0x04) << 2);
    } else {
        bank = (svga->crtc[0x35] & 0x0f) | ((svga->crtc[0x51] & 0x0c) << 2);
    }

    s3->bank = bank;
    if (svga->chain4)
        svga->write_bank = svga->read_bank = bank << 16;
    else
        svga->write_bank = svga->read_bank = bank << 14;
}

/* SR15 bit 4 divides DCLK by 2 on the Trio32/64 and Trio64V+, which halves the
   pixel rate. In the clock-doubled 8-bit mode (SR18 bit 7 set), DCLK / 2 is VCLK
   and the undivided DCLK clocks the pixels out, so the pixel rate stays at DCLK. */
static int
s3_dclk_div2(const s3_t *s3)
{
    const svga_t *svga = &s3->svga;

    if ((s3->chip != S3_TRIO32) && (s3->chip != S3_TRIO64) && (s3->chip != S3_TRIO64V))
        return 0;

    return (((svga->miscout >> 2) & 3) == 3) && (svga->seqregs[0x15] & 0x10) && !(svga->seqregs[0x18] & 0x80);
}

/* Vision964/968/864/868 and Trio32/64 have one setup register. CR65 bit 2
   relocates it between 46E8h and 3C3h; bit 3 is AD DEC at either address
   (Vision964 p. 14-39, Vision864 p. 14-39, Trio32/64 p. 14-48). */
static int
s3_has_setup_enable(const s3_t *s3)
{
    return !s3_is_pc98(s3) && (s3->chip >= S3_VISION964) && (s3->chip < S3_TRIO64V);
}

/* Trio64V+ and V2/DX instead have a separate Video Subsystem Enable register
   at 3C3h. Bit 0 is VGA ENB and CR65 bits 2-0 are reserved (Trio64V+ p. 16-4;
   Trio64V2 1.5 and 4.1 inherit it unchanged). */
static int
s3_has_vse_3c3(const s3_t *s3)
{
    return !s3_is_pc98(s3) && (s3->chip >= S3_TRIO64V);
}

/* The setup family's AD DEC bit disables all video I/O and memory decoding.
   The V+/V2 book only defines VGA ENB as a VGA display enable, so it does not
   gate the accelerator, MMIO or linear windows here. */
static int
s3_video_decoding_enabled(const s3_t *s3)
{
    if (s3_has_setup_enable(s3))
        return !!(s3->accel.setup_md & 0x0008);

    return 1;
}

static int
s3_vga_decoding_enabled(const s3_t *s3)
{
    if (s3_has_vse_3c3(s3))
        return !!s3->vse_3c3;

    return s3_video_decoding_enabled(s3);
}

/* Recompute I/O and memory decoding from the family-specific enable and PCI
   COMMAND. All writers converge here, so neither a PCI config write nor a
   sequencer write can undo an enable write. Only the selected setup port stays
   decoded while that family is disabled; V+/V2 retain 3C3h under the same PCI
   I/O gate so the guest can turn VGA back on. */
static void
s3_update_decoding(s3_t *s3)
{
    svga_t *svga      = &s3->svga;
    int     video_ena = s3_video_decoding_enabled(s3);
    int     vga_ena   = s3_vga_decoding_enabled(s3);
    int     pci_io    = !s3->pci || (s3->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_IO);
    int     io_on     = video_ena && pci_io;

    if (s3_is_pc98(s3)) {
        s3_updatemapping(s3);
        return;
    }

    if (!io_on) {
        s3_io_remove(s3);
        if (pci_io && s3_has_setup_enable(s3)) {
            if (svga->crtc[0x65] & 0x04)
                io_sethandler(0x03c3, 0x0001, s3_in, NULL, NULL, s3_out, NULL, NULL, s3);
            else
                io_sethandler(0x46e8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
        }
    } else {
        s3_io_set(s3);
        if (s3_has_setup_enable(s3)) {
            if (svga->crtc[0x65] & 0x04)
                io_removehandler(0x46e8, 0x0002, s3_accel_in, NULL, NULL, s3_accel_out, NULL, NULL, s3);
            else
                io_removehandler(0x03c3, 0x0001, s3_in, NULL, NULL, s3_out, NULL, NULL, s3);
        } else if (s3_has_vse_3c3(s3) && !vga_ena) {
            io_removehandler(0x03a0, 0x0040, s3_in, NULL, NULL, s3_out, NULL, NULL, s3);
            io_sethandler(0x03c3, 0x0001, s3_in, NULL, NULL, s3_out, NULL, NULL, s3);
        }
    }

    if (s3->chip >= S3_TRIO64V) {
        io_removehandler(0x00e2, 0x0002, s3_in, NULL, NULL, s3_out, NULL, NULL, s3);
        io_removehandler(0x00e8, 0x0002, s3_in, NULL, NULL, s3_out, NULL, NULL, s3);
        if (io_on && !(svga->crtc[0x6f] & 0x04))
            io_sethandler((svga->crtc[0x6f] & 0x02) ? 0x00e2 : 0x00e8, 0x0002, s3_in, NULL, NULL, s3_out, NULL, NULL, s3);
    }

    s3_updatemapping(s3);
}

static void
s3_out(uint16_t addr, uint8_t val, void *priv)
{
    s3_t   *s3   = (s3_t *) priv;
    svga_t *svga = &s3->svga;
    uint8_t old;
    int     rs2;
    int     rs3;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    s3_log("%04X:%08X: %03X: s3_out: val=%02x.\n", CS, cpu_state.pc, addr, val);

    switch (addr) {
        case 0x3C0:
        case 0x3C1:
            /* CR33 bit 6 (LOCK PLTW) locks the palette registers AR00-AR0F.
               Only the data write is locked; the index write (attrff = 0,
               including the AR index bit 5 palette address source) always
               goes through. A locked data write must still toggle attrff so
               the flip-flop stays in step with the port. The books disagree
               on AR11 (overscan): the bit is named "Lock Palette/Border
               Color Registers", but the register summary tables limit it to
               AR0-ARF (Trio64V+ Table A-2, Vision864/964 Table A-4). Only
               AR00-AR0F are locked here; AR10-AR14 always go through. */
            if (S3_HAS_CR33_CR35_LOCKS(s3) && (svga->crtc[0x33] & 0x40) && svga->attrff && (svga->attraddr < 0x10)) {
                svga->attrff ^= 1;
                return;
            }
            break;

        case 0x3c2:
                if (svga->getclock == icd2061_getclock) {
                    if (((val >> 2) & 0x03) != 0x03)
                        icd2061_write(svga->clock_gen, (val >> 2) & 0x03);
                    else
                        icd2061_write(svga->clock_gen, svga->crtc[0x42] & 0x0f);
                }
                break;

        case 0x3c3:
            if (s3_has_vse_3c3(s3)) {
                s3->vse_3c3 = !!(val & 0x01);
                s3_update_decoding(s3);
            } else if (s3_has_setup_enable(s3) && (svga->crtc[0x65] & 0x04)) {
                /* CR65 relocates the same SETUP_MD register, including AD DEC
                   on bit 3, rather than selecting a different enable bit. */
                s3->accel.setup_md = (s3->accel.setup_md & 0xff00) | val;
                s3_update_decoding(s3);
            }
            break;

        case 0x3c5:
            if (s3->chip == S3_TRIO64V2) {
                if (svga->seqaddr >= 0x10) {
                    svga->seqregs[svga->seqaddr] = val;
                    svga_recalctimings(svga);
                    return;
                }
            } else {
                if (svga->seqaddr >= 0x10 && svga->seqaddr < 0x20) {
                    svga->seqregs[svga->seqaddr] = val;
                    switch (svga->seqaddr) {
                        case 0x12:
                        case 0x13:
                        case 0x15:
                        case 0x18:
                            svga_recalctimings(svga);
                            return;

                        default:
                            break;
                    }
                }
            }
            if (svga->seqaddr == 4) /*Chain-4 - update banking*/
            {
                svga->chain2_write = !(val & 4);
                svga->chain4 = (svga->chain4 & ~8) | (val & 8);
                s3_update_bank(s3);

                s3_log("Chain4=%02x.\n", svga->chain4);
                svga_recalctimings(svga);
            } else if (svga->seqaddr == 9) {
                svga->seqregs[9] = val & 0x80;
                if (s3_has_setup_enable(s3) || s3_has_vse_3c3(s3))
                    s3_update_decoding(s3);
                else
                    s3_io_set(s3);
                return;
            } else if (svga->seqaddr == 0xa) {
                svga->seqregs[0xa] = val & 0x80;
                return;
            } else if (s3->chip >= S3_VISION964) {
                if (svga->seqaddr == 8) {
                    svga->seqregs[8] = val & 0x0f;
                    return;
                } else if ((svga->seqaddr == 0xd) && (svga->seqregs[8] == 0x06)) {
                    svga->seqregs[0xd] = val;
                    svga->dpms                   = ((s3->chip >= S3_VISION964) && (svga->seqregs[0x0d] & 0x50)) || (svga->crtc[0x56] & ((s3->chip >= S3_TRIO32) ? 0x06 : 0x20));
                    svga_recalctimings(svga);
                    return;
                }
            }
            break;

        case 0x3C6:
        case 0x3C7:
        case 0x3C8:
        case 0x3C9:
        case 0x3CA: /*0x3c6 alias*/
        case 0x3CB: /*0x3c7 alias*/
            /* CR33 bit 4 (LOCK DACW) disables writes to the RAMDAC (3C6h-3C9h).
               It applies to every chip, as it did before the other CR33/CR35
               locks were added. */
            if ((svga->crtc[0x33] & 0x10) && (addr <= 0x3c9))
                return;

            if ((svga->crtc[0x55] & 0x03) == 0x00)
                rs2 = !!(svga->crtc[0x43] & 2);
            else
                rs2 = (svga->crtc[0x55] & 0x01);
            // rs2 = (svga->crtc[0x55] & 0x01) || !!(svga->crtc[0x43] & 2);
            switch (s3->ramdac_type) {
                case BUILT_IN:
                default:
                    svga_out(addr, val, svga);
                    break;
                case SC1148X:
                    sc1148x_ramdac_out(addr, rs2, val, svga->ramdac, svga);
                    break;
                case SC1502X:
                    sc1502x_ramdac_out(addr, val, svga->ramdac, svga);
                    break;
                case STG170X:
                    stg_ramdac_out(addr, val, svga->ramdac, svga);
                    break;
                case MU9C1880:
                    mu9c1880_ramdac_out(addr, rs2, val, svga->ramdac, svga);
                    break;
                case ATT49X:
                    att49x_ramdac_out(addr, rs2, val, svga->ramdac, svga);
                    break;
                case ATT498:
                    att498_ramdac_out(addr, rs2, val, svga->ramdac, svga);
                    break;
                case BT481:
                    bt481_ramdac_out(addr, rs2, val, svga->ramdac, svga);
                    break;
                case BT48X:
                    rs3 = !!(svga->crtc[0x55] & 0x02);
                    bt48x_ramdac_out(addr, rs2, rs3, val, svga->ramdac, svga);
                    break;
                case IBM_RGB:
                    ibm_rgb528_ramdac_out(addr, rs2, val, svga->ramdac, svga);
                    break;
                case S3_SDAC:
                    sdac_ramdac_out(addr, rs2, val, svga->ramdac, svga);
                    break;
                case TVP3026:
                    rs3 = !!(svga->crtc[0x55] & 0x02);
                    tvp3026_ramdac_out(addr, rs2, rs3, val, svga->ramdac, svga);
                    break;
            }
            return;

        case 0x3CF:
            /* GR06 maps the VGA window; svga_out() re-enables svga->mapping
               even when CR53 bit 4 (MMIO at A0000h) or the linear framebuffer
               has taken the window away. Re-run the S3 mapping after the
               write so the window stays with whichever mapping owns it. */
            if ((svga->gdcaddr & 0x0f) == 6) {
                old = svga->gdcreg[6];
                svga_out(addr, val, svga);
                if ((old ^ val) & 0x0c)
                    s3_updatemapping(s3);
                return;
            }
            break;

        case 0x3D4:
            svga->crtcreg = (s3->chip >= S3_TRIO64V) ? val : (val & 0x7f);
            return;
        case 0x3D5:
            if ((svga->crtcreg < 7) && (svga->crtc[0x11] & 0x80))
                return;
            if ((svga->crtcreg == 7) && (svga->crtc[0x11] & 0x80)) {
                /* CR11 bit 7 protects CR7; bit 4 (line compare bit 8) stays
                   writable. CR33 bit 1 (DIS VDE) also releases bits 1 and 6
                   on the chips that have it. */
                uint8_t cr7_writable = 0x10;

                if (S3_HAS_CR33_CR35_LOCKS(s3) && (svga->crtc[0x33] & 0x02))
                    cr7_writable |= 0x42;
                val = (svga->crtc[7] & ~cr7_writable) | (val & cr7_writable);
            }
            if ((svga->crtcreg >= 0x20) && (svga->crtcreg < 0x40) && (svga->crtcreg != 0x36) && (svga->crtcreg != 0x38) && (svga->crtcreg != 0x39) && ((svga->crtc[0x38] & 0xcc) != 0x48))
                return;
            if ((svga->crtcreg >= 0x40) && ((svga->crtc[0x39] & 0xe0) != 0xa0))
                return;
            if ((svga->crtcreg == 0x36) && (svga->crtc[0x39] != 0xa5))
                return;
            if ((s3->chip <= S3_86C924) && (svga->crtcreg >= 0x50))
                return;

            /* CR35 bit 5 (LOCK HTMG) and bit 4 (LOCK VTMG) lock the timing
               registers. Merge the locked bits from the old value before the
               store so a fully locked write leaves old == val and the
               recalc below is skipped. CR35 bits 3-0 (the bank nibble) are
               never locked. */
            if (S3_HAS_CR33_CR35_LOCKS(s3)) {
                uint8_t lock = 0x00;

                if (svga->crtc[0x35] & 0x20) { /* LOCK HTMG */
                    if (svga->crtcreg <= 0x05)
                        lock = 0xff;
                    else if (svga->crtcreg == 0x17)
                        lock = 0x04;
                }
                if (svga->crtc[0x35] & 0x10) { /* LOCK VTMG */
                    switch (svga->crtcreg) {
                        case 0x06:
                        case 0x10:
                        case 0x15:
                        case 0x16:
                            lock = 0xff;
                            break;
                        case 0x07:
                            lock = 0xad; /* bits 7, 5, 3, 2, 0 */
                            break;
                        case 0x09:
                            lock = 0x20; /* bit 5 */
                            break;
                        case 0x11:
                            lock = 0x0f; /* bits 3-0 */
                            break;
                        default:
                            break;
                    }
                }
                val = (svga->crtc[svga->crtcreg] & lock) | (val & ~lock);
            }

            /* The accelerator runs from the FIFO thread, let it finish the
               queued writes before a register it depends on changes. The
               hardware cursor registers are excluded, they change with every
               mouse move. */
            if ((svga->crtcreg >= 0x30) && ((svga->crtcreg < 0x45) || (svga->crtcreg > 0x4f)) && s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            old                       = svga->crtc[svga->crtcreg];
            svga->crtc[svga->crtcreg] = val;

            switch (svga->crtcreg) {
                case 0x11:
                    svga_vert_int_crtc_write(svga);
                    /* The interrupt bits don't affect the timings */
                    if ((val & ~0x30) == (old & ~0x30))
                        old = val;
                    break;

                case 0x32:
                    s3_update_irqs(s3);
                    break;

                case 0x31:
                    s3->ma_ext             = (s3->ma_ext & 0x1c) | ((val & 0x30) >> 4);
                    svga->force_dword_mode = !!(val & 0x08);
                    /* Bit 0 disables the bank registers, so the page must be
                       worked out again on a write, not only in recalctimings. */
                    s3_update_bank(s3);
                    /* Bit 3 selects the enhanced (64k at A0000) window instead of the
                       GR06-mapped one; leaving enhanced mode must bring the VGA window
                       back when linear addressing is off (e.g. Win98 full-screen DOS box). */
                    s3_updatemapping(s3);
                    break;

                case 0x40:
                    s3->enable_8514 = val & 0x01;
                    s3_log("Enable 8514/A functions=%02x.\n", val & 0x01);
                    break;

                case 0x50:
                    s3->bpp = (svga->crtc[0x50] >> 4) & 3;
                    s3_log("S3 BPP=%d, VGA=%d, Misc1=%04x.\n", s3->bpp, svga->bpp, s3->accel.multifunc[0xe]);
                    if (s3->bpp == 3) {
                        if (!(s3->accel.multifunc[0xe] & 0x200)) /*On True Color mode change, reset bit 4 of Misc Index register*/
                            s3->accel.multifunc[0xe] &= ~0x10;
                    }
                    break;

                case 0x5c:
                    if (s3->elsa_eeprom)
                        nmc93cxx_eeprom_write(s3->eeprom, !!(val & 0x80), !!(val & 0x40), !!(val & 0x10));

                    if ((s3->card_type == S3_PHOENIX_VISION868) || (s3->card_type == S3_PHOENIX_VISION968) || (s3->card_type == S3_SPEA_MERCURY_P64V_RGB525)) {
                        /* The Phoenix Vision868/968 BIOSes, and the SPEA BIOS built on them,
                           drive the DDC lines from the General Output Port: GOP4 is SDA and
                           GOP5 is SCL. */
                        i2c_gpio_set(s3->i2c, !!(val & 0x20), !!(val & 0x10));
                    } else if (s3->card_type == S3_MIROVIDEO40SV_ERGO_968) {
                        /* The miroVIDEO 40SV drives the DDC lines from the General
                           Output Port: GOP6 is SDA and GOP7 is SCL. */
                        i2c_gpio_set(s3->i2c, !!(val & 0x80), !!(val & 0x40));
                    } else if (s3->card_type == S3_MIRO_TRIO64V) {
                        /* The miroVIDEO 22SD drives the DDC lines from the General
                           Output Port pins: GOP0 is SDA and GOP1 is SCL. */
                        i2c_gpio_set(s3->i2c, !!(val & 0x02), !!(val & 0x01));
                    }
                    break;

                case 0x69:
                    if (s3->chip >= S3_VISION964)
                        s3->ma_ext69 = val & 0x1f;
                    break;

                case 0x35:
                    s3_update_bank(s3);

                    s3_log("CRTC35 Chain4=%x, Bank=%02x.\n", svga->chain4, s3->bank);
                    break;

                case 0x51:
                    if ((s3->chip == S3_86C801) || (s3->chip == S3_86C805) || (s3->chip == S3_86C805I)) {
                        s3->ma_ext = (s3->ma_ext & ~0x4) | ((val & 1) << 2);
                    } else {
                        s3->ma_ext = (s3->ma_ext & ~0xc) | ((val & 3) << 2);
                    }
                    s3_update_bank(s3);
                    break;

                case 0x6a:
                    if (s3->chip >= S3_VISION964)
                        s3_update_bank(s3);
                    break;

                case 0x45:
                    s3_log("Write CRTC45=%02x.\n", val);
                    if ((s3->chip == S3_VISION964) || (s3->chip == S3_VISION968))
                        break;
                    svga->hwcursor.ena = val & 0x01;
                    break;
                case 0x46:
                case 0x47:
                case 0x48:
                case 0x49:
                case 0x4c:
                case 0x4d:
                case 0x4e:
                case 0x4f:
                    ;
                    uint16_t x_mask = 0x7ff;

                    if ((s3->chip == S3_VISION964) || (s3->chip == S3_VISION968))
                        break;

                    if (((s3->chip >= S3_86C928) && (s3->chip <= S3_86C805I) && ((svga->bpp == 15) || (svga->bpp == 16)) && s3->elsa_eeprom && (svga->hwcursor_draw != NULL)))
                        x_mask = 0xfff;

                    svga->hwcursor.x = ((svga->crtc[0x46] << 8) | svga->crtc[0x47]) & x_mask;
                    if (svga->bpp == 32)
                        svga->hwcursor.x >>= 1;

                    svga->hwcursor.y    = ((svga->crtc[0x48] << 8) | svga->crtc[0x49]) & 0x7ff;
                    svga->hwcursor.xoff = svga->crtc[0x4e] & 0x3f;
                    svga->hwcursor.yoff = svga->crtc[0x4f] & 0x3f;
                    svga->hwcursor.addr = ((((svga->crtc[0x4c] << 8) | svga->crtc[0x4d]) & 0xfff) * 1024) + (svga->hwcursor.yoff * 16);
                    if (s3->chip >= S3_TRIO32) {
                        if (svga->bpp == 32)
                            svga->hwcursor.x <<= 1;
                    } else if (s3->chip <= S3_86C805) {
                        if ((svga->bpp == 15) || (svga->bpp == 16))
                            svga->hwcursor.x >>= 1;
                        else if (svga->bpp == 24)
                            svga->hwcursor.x /= 3;
                        else if (svga->bpp == 32)
                            svga->hwcursor.x <<= 1;
                    }
                    s3_log("Write CRTC46=%02x, CRTC47=%02x, CRTC45=%02x.\n", svga->crtc[0x46], svga->crtc[0x47], svga->crtc[0x45]);
                    break;

                case 0x4a:
                    switch (s3->hwc_col_stack_fg_pos) {
                        case 0:
                            s3->hwc_fg_col = (s3->hwc_fg_col & 0xffff00) | val;
                            break;
                        case 1:
                            s3->hwc_fg_col = (s3->hwc_fg_col & 0xff00ff) | (val << 8);
                            break;
                        case 2:
                            s3->hwc_fg_col = (s3->hwc_fg_col & 0x00ffff) | (val << 16);
                            break;

                        default:
                            break;
                    }
                    s3_log("HwColStackPos4a=%d, val=%06x.\n", s3->hwc_col_stack_fg_pos, s3->hwc_fg_col);
                    s3->hwc_col_stack_fg_pos = (s3->hwc_col_stack_fg_pos + 1) % 3;
                    break;
                case 0x4b:
                    switch (s3->hwc_col_stack_bg_pos) {
                        case 0:
                            s3->hwc_bg_col = (s3->hwc_bg_col & 0xffff00) | val;
                            break;
                        case 1:
                            s3->hwc_bg_col = (s3->hwc_bg_col & 0xff00ff) | (val << 8);
                            break;
                        case 2:
                            s3->hwc_bg_col = (s3->hwc_bg_col & 0x00ffff) | (val << 16);
                            break;

                        default:
                            break;
                    }
                    s3_log("HwColStackPos4b=%d, val=%06x.\n", s3->hwc_col_stack_bg_pos, s3->hwc_bg_col);
                    s3->hwc_col_stack_bg_pos = (s3->hwc_col_stack_bg_pos + 1) % 3;
                    break;

                case 0x53:
                case 0x58:
                case 0x59:
                case 0x5a:
                    s3_updatemapping(s3);
                    break;

                case 0x55:
                    s3_log("[%04X:%08X]: Write CRTC%02x=%02x.\n", CS, cpu_state.pc, svga->crtcreg, svga->crtc[svga->crtcreg]);
                    if (s3->chip == S3_86C928) {
                        if (s3->ramdac_type == BT48X) {
                            if (val & 0x28) {
                                svga->hwcursor_draw     = NULL;
                                svga->dac_hwcursor_draw = bt48x_hwcursor_draw;
                            } else {
                                svga->hwcursor_draw     = s3_hwcursor_draw;
                                svga->dac_hwcursor_draw = NULL;
                            }
                        }
                    }
                    break;

                case 0x42:
                    if (svga->getclock == icd2061_getclock) {
                        if (((svga->miscout >> 2) & 3) == 3)
                            icd2061_write(svga->clock_gen, val & 0x0f);
                        else
                            icd2061_write(svga->clock_gen, (svga->miscout >> 2) & 3);
                    }
                    break;

                case 0x43:
                    if (s3->chip < S3_VISION964) {
                        if (s3->chip <= S3_86C805I)
                            svga_recalctimings(svga);

                        s3_io_remove_alt(s3);
                        s3->translate = !!(val & 0x10);
                        s3_log("Translate=%02x.\n", s3->translate);
                        if (!s3_is_pc98(s3))
                            s3_io_set_alt(s3);
                    }
                    break;

                case 0x56:
                    svga->dpms = ((s3->chip >= S3_VISION964) && (svga->seqregs[0x0d] & 0x50)) || (svga->crtc[0x56] & ((s3->chip >= S3_TRIO32) ? 0x06 : 0x20));
                    old        = ~val; /* force recalc */
                    break;

                case 0x65:
                    if (((old ^ val) & 0x04) && s3_has_setup_enable(s3))
                        s3_update_decoding(s3);
                    break;

                case 0x67:
                    if (s3->chip >= S3_TRIO32) {
                        switch (val >> 4) {
                            case 3:
                                svga->bpp = 15;
                                break;
                            case 5:
                                svga->bpp = 16;
                                break;
                            case 7:
                                svga->bpp = 24;
                                break;
                            case 13:
                                svga->bpp = 32;
                                break;
                            default:
                                svga->bpp = 8;
                                break;
                        }
                    } else if (s3->chip == S3_VISION864) {
                        switch (val >> 4) {
                            case 2:
                            case 3:
                                svga->bpp = 15;
                                break;
                            case 4:
                                svga->bpp = 24;
                                break;
                            case 5:
                            case 6:
                                svga->bpp = 16;
                                break;
                            case 7:
                                svga->bpp = 32;
                                break;
                            default:
                                svga->bpp = 8;
                                break;
                        }
                    }
                    break;

                default:
                    break;
            }
            if (old != val) {
                if (svga->crtcreg < 0xe || svga->crtcreg > 0x10) {
                    if ((svga->crtcreg == 0xc) || (svga->crtcreg == 0xd)) {
                        svga->fullchange = 3;
                        svga->memaddr_latch   = ((svga->crtc[0xc] << 8) | svga->crtc[0xd]) + ((svga->crtc[8] & 0x60) >> 5);
                        if ((((svga->crtc[0x67] & 0xc) != 0xc) && (s3->chip >= S3_TRIO64V)) || (s3->chip < S3_TRIO64V))
                            svga->memaddr_latch |= (s3_ma_ext(s3) << 16);
                    } else {
                        svga->fullchange = svga->monitor->mon_changeframecount;
                        svga_recalctimings(svga);
                    }
                }
            }
            break;

        case 0xe2:
        case 0xe8:
            if (s3->chip >= S3_TRIO64V)
                s3_serialport_ddc_write(s3, &s3->serialport, val);
            break;

        case 0x82ec:
            s3->port_82ec = (s3->port_82ec & 0xff00) | val;
            break;
        case 0x82ed:
            s3->port_82ec = (s3->port_82ec & 0xff) | (val << 8);
            break;
        default:
            break;
    }
    svga_out(addr, val, svga);
}

static uint8_t
s3_in(uint16_t addr, void *priv)
{
    s3_t   *s3   = (s3_t *) priv;
    svga_t *svga = &s3->svga;
    int     rs2;
    int     rs3;
    uint8_t temp;

    if (((addr & 0xfff0) == 0x3d0 || (addr & 0xfff0) == 0x3b0) && !(svga->miscout & 1))
        addr ^= 0x60;

    s3_log("%04X:%08X: %03X: s3_in.\n", CS, cpu_state.pc, addr);

    switch (addr) {
        case 0x2e8:
            temp = 0;
            if (svga->vc == svga->dispend) {
                if (s3->accel.advfunc_cntl & 0x04)
                    temp |= 0x02;
            }
            return temp;

        case 0x3c1:
            if (svga->attraddr > 0x14)
                return 0xff;
            break;

        case 0x3c2:
            if (s3->elsa_eeprom) {
                temp = nmc93cxx_eeprom_read(s3->eeprom) ? 0x10 : 0x00;
                const uint8_t temp2 = (svga_in(addr, svga) & 0xef) | temp;
                return temp2;
            }
            if (s3->chip <= S3_86C924)
                return svga_in(addr, svga) | 0x10;
            break;

        case 0x3c3:
            if (s3_has_vse_3c3(s3))
                return s3->vse_3c3 & 0x01;
            if (s3_has_setup_enable(s3))
                return 0xff; /* SETUP_MD is write-only at either address. */
            break;

        case 0x3c5:
            if (((svga->seqaddr >= 0x10) && (svga->seqaddr < 0x20)) &&
                (s3->chip < S3_TRIO64V2)) {
                temp = svga->seqregs[svga->seqaddr];
                /*
                   This is needed for the Intel Advanced/ATX's built-in
                   S3 Trio64V+ BIOS to not get stuck in an infinite loop.
                 */
                if (((s3->card_type == S3_STB_POWERGRAPH_64_VIDEO) ||
                    (s3->card_type == S3_PHOENIX_TRIO64VPLUS) ||
                    (s3->card_type == S3_PHOENIX_TRIO64VPLUS_ONBOARD) ||
                    (s3->card_type == S3_CARDEX_TRIO64VPLUS) ||
                    (s3->card_type == S3_DIAMOND_TRIO64V) ||
                    (s3->card_type == S3_ELSAWIN1K_TRIO64V) ||
                    (s3->card_type == S3_HERCULES_TRIO64V) ||
                    (s3->card_type == S3_MIROMEDIA_TV) ||
                    (s3->card_type == S3_MIRO_TRIO64V)) && (svga->seqaddr == 0x17))
                    svga->seqregs[svga->seqaddr] ^= 0x01;
                return temp;
            }

            if ((svga->seqaddr >= 5) && (svga->seqaddr < 8))
                return 0xff;

            return svga->seqregs[svga->seqaddr];
            break;

        case 0x3c6:
        case 0x3c7:
        case 0x3c8:
        case 0x3c9:
            /* CR55 bit 2 turns a 3C8h read into a General Input Port read, where
               the cards that drive DDC from the General Output Port read the lines
               back: SDA on bit 0, and SCL on bit 1 (miro) or bit 5 (Phoenix). */
            if ((addr == 0x3c8) && (svga->crtc[0x55] & 0x04)) {
                switch (s3->card_type) {
                    case S3_MIRO_TRIO64V:
                    case S3_MIROVIDEO40SV_ERGO_968:
                        return 0xfc | (i2c_gpio_get_scl(s3->i2c) << 1) | i2c_gpio_get_sda(s3->i2c);
                    case S3_PHOENIX_VISION868:
                    case S3_PHOENIX_VISION968:
                    case S3_SPEA_MERCURY_P64V_RGB525:
                        return 0xde | (i2c_gpio_get_scl(s3->i2c) << 5) | i2c_gpio_get_sda(s3->i2c);
                    default:
                        break;
                }
            }

            rs2 = (svga->crtc[0x55] & 0x01) || !!(svga->crtc[0x43] & 2);
            switch (s3->ramdac_type) {
                case BUILT_IN:
                default:
                    temp = svga_in(addr, svga);
                    break;
                case SC1148X:
                    temp = sc1148x_ramdac_in(addr, rs2, svga->ramdac, svga);
                    break;
                case SC1502X:
                    temp = sc1502x_ramdac_in(addr, svga->ramdac, svga);
                    break;
                case STG170X:
                    temp = stg_ramdac_in(addr, svga->ramdac, svga);
                    break;
                case MU9C1880:
                    temp = mu9c1880_ramdac_in(addr, rs2, svga->ramdac, svga);
                    break;
                case ATT49X:
                    temp = att49x_ramdac_in(addr, rs2, svga->ramdac, svga);
                    break;
                case ATT498:
                    temp = att498_ramdac_in(addr, rs2, svga->ramdac, svga);
                    break;
                case BT481:
                    temp = bt481_ramdac_in(addr, rs2, svga->ramdac, svga);
                    break;
                case BT48X:
                    if (s3->card_type == S3_METHEUS_86C928)
                        rs3 = !!(svga->crtc[0x55] & 0x28) || !!(svga->crtc[0x45] & 0x20) || !!(svga->crtc[0x55] & 0x02); /*Quite insane but Win95's S3 driver wants it set at all costs for 8bpp+ mode in the Metheus card*/
                    else
                        rs3 = !!(svga->crtc[0x55] & 0x02);

                    temp = bt48x_ramdac_in(addr, rs2, rs3, svga->ramdac, svga);
                    break;
                case IBM_RGB:
                    temp = ibm_rgb528_ramdac_in(addr, rs2, svga->ramdac, svga);
                    break;
                case S3_SDAC:
                    temp = sdac_ramdac_in(addr, rs2, svga->ramdac, svga);
                    break;
                case TVP3026:
                    rs3 = !!(svga->crtc[0x55] & 0x02);
                    temp = tvp3026_ramdac_in(addr, rs2, rs3, svga->ramdac, svga);
                    break;
            }
            return temp;

        case 0x3d4:
            return svga->crtcreg;
        case 0x3d5:
            s3_log("%04X:%08X: s3_in: crtc=%02x.\n", CS, cpu_state.pc, svga->crtcreg);
            switch (svga->crtcreg) {
                case 0x2d:
                    return (s3->chip == S3_TRIO64V2) ? 0x89 : 0x88; /*Extended chip ID*/
                case 0x2e:
                    return s3->id_ext; /*New chip ID*/
                case 0x2f: switch (s3->chip) { /*Revision level*/
                    case S3_TRIO64V:
                        return 0x40;
                    case S3_TRIO64V2:
                        return 0x16; /*Confirmed on an onboard 64V2/DX*/
                    default:
                        return 0x00;
                    }
                    break;
                case 0x30:
                    temp = (((svga->crtc[0x38] & 0xcc) == 0x48) ||
                            ((svga->crtc[0x39] & 0xe0) == 0xa0)) ? s3->id : 0xff; /*Chip ID*/
                    return temp;
                case 0x31:
                    return (svga->crtc[0x31] & 0xcf) | ((s3->ma_ext & 3) << 4);
                case 0x35:
                    return svga->crtc[0x35];
                case 0x45:
                    s3->hwc_col_stack_fg_pos = 0;
                    s3->hwc_col_stack_bg_pos = 0;
                    return svga->crtc[0x45];
                case 0x51:
                    return svga->crtc[0x51];
                case 0x5c: /* General Output Port Register */
                    temp = svga->crtc[0x5c] & 0xf0;
                    if (((svga->miscout >> 2) & 3) == 0x03)
                        temp |= svga->crtc[0x42] & 0x0f;
                    else
                        temp |= ((svga->miscout >> 2) & 0x03);
                    if (s3->elsa_eeprom) {
                        temp &= 0xaf;
                        if ((svga->crtc[0x5c] & 0x10) && nmc93cxx_eeprom_read(s3->eeprom))
                            temp |= 0x10;
                    }
                    return temp;
                case 0x69:
                    return s3->ma_ext69;
                case 0x6a:
                    /* Plain register readback on the chips that have CR6A. */
                    return (s3->chip >= S3_VISION964) ? svga->crtc[0x6a] : s3->bank;
                /* Phoenix S3 video BIOS'es seem to expect CRTC registers 6B and 6C
                   to be mirrors of 59 and 5A. */
                case 0x6b:
                    s3_log("[%04X:%08X]: Read CRTC6b=%02x.\n", CS, cpu_state.pc, svga->crtc[0x6b]);
                    if (s3->chip != S3_TRIO64V2) {
                        if (svga->crtc[0x53] & 0x08)
                            return (s3->chip == S3_TRIO64V) ? (svga->crtc[0x59] & 0xfc) : (svga->crtc[0x59] & 0xfe);
                        else
                            return svga->crtc[0x59];
                    } else
                        return svga->crtc[0x6b];
                    break;
                case 0x6c:
                    s3_log("[%04X:%08X]: Read CRTC6c=%02x.\n", CS, cpu_state.pc, svga->crtc[0x6c]);
                    if (s3->chip != S3_TRIO64V2) {
                        if (svga->crtc[0x53] & 0x08)
                            return 0x00;
                        else
                            return (svga->crtc[0x5a] & 0x80);
                    } else
                        return svga->crtc[0x6c];
                    break;

                default:
                    break;
            }
            return svga->crtc[svga->crtcreg];

        case 0xe2:
        case 0xe3:
        case 0xe8:
        case 0xe9:
            if (s3->chip >= S3_TRIO64V) {
                temp = s3_serialport_ddc_read(s3, s3->serialport);
                return temp;
            }
            return 0xff;

        case 0x82ec:
            return s3->port_82ec & 0xff;
        case 0x82ed:
            return s3->port_82ec >> 8;

        default:
            break;
    }
    return svga_in(addr, svga);
}

uint32_t
s3_decode_addr(svga_t *svga, uint32_t addr, int write)
{
    int memory_map_mode = (svga->gdcreg[6] >> 2) & 3;

    s3_log("CRTC31 bit 3=%x, map=%x, write=%x, wrtbank=%x, chain4=%x, vrammask=%08x.\n", svga->crtc[0x31] & 0x08, memory_map_mode, write, svga->write_bank, svga->chain4, svga->vram_display_mask);

    if (svga->crtc[0x31] & 0x08)
        memory_map_mode = 1;

    addr &= 0x1ffff;

    switch (memory_map_mode) {
        case 0:
            break;
        case 1:
            if (addr >= 0x10000)
                return 0xffffffff;
            break;
        case 2:
            addr -= 0x10000;
            if (addr >= 0x8000)
                return 0xffffffff;
            break;
        default:
        case 3:
            addr -= 0x18000;
            if (addr >= 0x8000)
                return 0xffffffff;
            break;
    }

    if (memory_map_mode <= 1) {
        if (write)
            addr += svga->write_bank;
        else
            addr += svga->read_bank;
    }

    return addr;
}

static void
s3_write(uint32_t addr, uint8_t val, void *priv)
{
    s3_t *s3 = (s3_t *) priv;
    svga_t *svga = &s3->svga;

    xga_write_test(addr, val, svga);
    addr = s3_decode_addr(svga, addr, 1);
    if (addr == 0xffffffff)
        return;

    svga_write_linear(addr, val, svga);
}

static void
s3_writew(uint32_t addr, uint16_t val, void *priv)
{
    s3_t *s3 = (s3_t *) priv;
    svga_t *svga = &s3->svga;

    xga_write_test(addr, val, svga);
    xga_write_test(addr + 1, val >> 8, svga);
    addr = s3_decode_addr(svga, addr, 1);
    if (addr == 0xffffffff)
        return;

    svga_writew_linear(addr, val, svga);
}

static void
s3_writel(uint32_t addr, uint32_t val, void *priv)
{
    s3_t *s3 = (s3_t *) priv;
    svga_t *svga = &s3->svga;

    xga_write_test(addr, val, svga);
    xga_write_test(addr + 1, val >> 8, svga);
    xga_write_test(addr + 2, val >> 16, svga);
    xga_write_test(addr + 3, val >> 24, svga);
    addr = s3_decode_addr(svga, addr, 1);
    if (addr == 0xffffffff)
        return;

    svga_writel_linear(addr, val, svga);
}

static uint8_t
s3_read(uint32_t addr, void *priv)
{
    s3_t *s3 = (s3_t *) priv;
    svga_t *svga = &s3->svga;

    (void) xga_read_test(addr, svga);
    addr = s3_decode_addr(svga, addr, 0);
    if (addr == 0xffffffff)
        return 0xff;

    return svga_read_linear(addr, svga);
}

/* For the memory viewer: the byte s3_read() returns, without its side
   effects. */
static uint8_t *
s3_debug_ptr(uint32_t addr, int write, void *priv)
{
    s3_t   *s3   = (s3_t *) priv;
    svga_t *svga = &s3->svga;

    addr = s3_decode_addr(svga, addr, 0);
    if (addr == 0xffffffff)
        return NULL;

    return svga_debug_ptr_common(addr, 1, write, svga);
}

static uint16_t
s3_readw(uint32_t addr, void *priv)
{
    s3_t *s3 = (s3_t *) priv;
    svga_t *svga = &s3->svga;

    (void) xga_read_test(addr, svga);
    (void) xga_read_test(addr + 1, svga);
    addr = s3_decode_addr(svga, addr, 0);
    if (addr == 0xffffffff)
        return 0xffff;

    return svga_readw_linear(addr, svga);
}

static uint32_t
s3_readl(uint32_t addr, void *priv)
{
    s3_t *s3 = (s3_t *) priv;
    svga_t *svga = &s3->svga;

    (void) xga_read_test(addr, svga);
    (void) xga_read_test(addr + 1, svga);
    (void) xga_read_test(addr + 2, svga);
    (void) xga_read_test(addr + 3, svga);
    addr = s3_decode_addr(svga, addr, 0);
    if (addr == 0xffffffff)
        return 0xffffffff;

    return svga_readl_linear(addr, svga);
}

static void
s3_render_4bpp_highres(svga_t *svga)
{
    uint8_t cr14 = svga->crtc[0x14];
    uint8_t cr17 = svga->crtc[0x17];

    /* Enhanced planar memory uses linear addressing, bypassing VGA word/dword fetch controls. */
    svga->crtc[0x14] &= ~0x60;
    svga->crtc[0x17] = (cr17 & ~0x08) | 0x40;
    svga_render_4bpp_highres(svga);
    svga->crtc[0x14] = cr14;
    svga->crtc[0x17] = cr17;
}

static void
s3_recalctimings(svga_t *svga)
{
    s3_t *s3 = (s3_t *) svga->priv;
    int clk_sel = (svga->miscout >> 2) & 3;
    uint8_t mask = 0xc0;
    int enhanced_8bpp_modes = 0x00;

    svga->hdisp = svga->hdisp_old;

    if (svga->crtc[0x33] & 0x20) {
        /* In this mode, the dots per clock are always 8 or 16, never 9 or 18. */
        if (!svga->scrblank && svga->attr_palette_enable)
            svga->dots_per_clock = (svga->seqregs[1] & 8) ? 16 : 8;
    } else {
        if (!svga->scrblank && svga->attr_palette_enable && (svga->crtc[0x43] & 0x80)) {
            /* TODO: In case of bug reports, disable 9-dots-wide character clocks in graphics modes. */
            svga->dots_per_clock = ((svga->seqregs[1] & 1) ? 16 : 18);
            /* CR43 bit 7 doubles all the horizontal parameters, the display width too. */
            svga->hdisp <<= 1;
        }
    }

    svga->memaddr_latch |= (s3_ma_ext(s3) << 16);

    svga->lowres = (!!(svga->attrregs[0x10] & 0x40) && !(svga->crtc[0x3a] & 0x10));

    if (s3->chip >= S3_86C928) {
        if (svga->crtc[0x5d] & 0x01)
            svga->htotal += 0x100;
        if (svga->crtc[0x5d] & 0x02) {
            svga->hdisp_time += 0x100;
            svga->hdisp += (0x100 * svga->dots_per_clock);
        }

        svga->vtotal = svga->crtc[6];

        if (svga->crtc[7] & 0x01)
            svga->vtotal |= 0x100;
        if (svga->crtc[7] & 0x20)
            svga->vtotal |= 0x200;
        if (svga->crtc[0x5e] & 0x01)
            svga->vtotal |= 0x400;

        svga->vtotal += 2;

        if (svga->crtc[0x5e] & 0x02)
            svga->dispend |= 0x400;
        if (svga->crtc[0x5e] & 0x04)
            svga->vblankstart |= 0x400;
        else if ((svga->crtc[0x3a] & 0x10) && !svga->lowres)
            svga->vblankstart = svga->dispend; /*Applies only to Enhanced modes*/
        if (svga->crtc[0x5e] & 0x10)
            svga->vsyncstart |= 0x400;

        svga->split = svga->crtc[0x18];
        if (svga->crtc[7] & 0x10)
            svga->split |= 0x100;
        if (svga->crtc[9] & 0x40)
            svga->split |= 0x200;
        if (svga->crtc[0x5e] & 0x40)
            svga->split |= 0x400;

        svga->split++;
        if (s3->accel.advfunc_cntl & 0x01)
            svga->split = 0x7fff;
        s3_log("SPLIT=%d, crtc5e bit 6=%02x, advfunccntl bit 0=%x.\n", svga->split, svga->crtc[0x5e] & 0x40, s3->accel.advfunc_cntl & 0x01);

        if (svga->crtc[0x51] & 0x30)
            svga->rowoffset |= (svga->crtc[0x51] & 0x30) << 4;
        else if (svga->crtc[0x43] & 0x04)
            svga->rowoffset |= 0x100;
    } else if (svga->crtc[0x43] & 0x04)
        svga->rowoffset |= 0x100;

    if (!svga->rowoffset)
        svga->rowoffset = 0x100;

    if ((((svga->miscout >> 2) & 3) == 3) && (s3->chip < S3_TRIO32))
        clk_sel = svga->crtc[0x42] & 0x0f;

    enhanced_8bpp_modes = !!((svga->crtc[0x3a] & 0x10) && !svga->lowres);

    s3_log("MiscOut=%02x, cr42=%02x.\n", (svga->miscout >> 2) & 3, svga->crtc[0x42] & 0x0f);

    const double dot_clock = svga->getclock(clk_sel, svga->clock_gen);
    /* A board may leave some clock selections unused. Keep the VGA timing
     * fallback while a mode change selects such an input. */
    if (dot_clock > 0.0)
        svga->clock = (cpuclock * (double) (1ULL << 32)) / dot_clock;
    if (s3_dclk_div2(s3))
        svga->clock *= 2.0;

    switch (s3->ramdac_type) {
        case BT48X:
            bt48x_recalctimings(svga->ramdac, svga);
            svga->interlace |= (!!(svga->crtc[0x42] & 0x20));
            break;
        case IBM_RGB:
            ibm_rgb528_recalctimings(svga->ramdac, svga);
            break;
        case TVP3026:
            tvp3026_recalctimings(svga->ramdac, svga);
            break;
        default:
            svga->interlace = !!(svga->crtc[0x42] & 0x20);
            break;
    }

    if ((s3->chip >= S3_TRIO32) || (s3->chip == S3_86C805I)) {
        switch (svga->crtc[0x67] >> 4) {
            case 3:
            case 5:
            case 7:
                svga->clock /= 2.0;
                break;

            default:
                break;
        }
    } else if (s3->chip == S3_VISION864) {
        s3_log("CRTC67=%02x, CRTC0=%02x.\n", svga->crtc[0x67], svga->crtc[0]);
        switch (svga->crtc[0x67] >> 4) {
            case 2:
            case 5:
            case 6:
            case 7:
                svga->clock /= 2.0;
                break;
            case 4:
                svga->clock = (svga->clock * 4.0) / 3.0;
                break;
            default:
                break;
        }
    }

    if (s3->chip >= S3_86C928) {
        if (s3->chip != S3_86C801)
            mask |= 0x01;

        switch (svga->crtc[0x50] & mask) {
            case 0x00:
                s3->width = (svga->crtc[0x31] & 0x02) ? 2048 : 1024;
                break;
            case 0x01:
                s3->width = 1152;
                break;
            case 0x40:
                s3->width = 640;
                break;
            case 0x80:
                /*For later chips, bit 2 of port 0x4ae8 means 1600x1200x4bpp if the original width is 800 (per Vision864 manual).*/
                s3->width = ((s3->chip > S3_86C805I) && (s3->accel.advfunc_cntl & 0x04) && !enhanced_8bpp_modes) ? 1600 : 800;
                break;
            case 0x81:
                s3->width = 1600;
                break;
            case 0xc0:
                s3->width = 1280;
                break;
            default:
                break;
        }
    }

    if (s3->chip <= S3_86C805I) {
        s3->color_16bit = !!(svga->crtc[0x43] & 0x08);
        s3_log("Color 16bit=%x, bpp=%d, 256color=%x.\n", s3->color_16bit, svga->bpp, (svga->attrregs[0x10] & 0x40));
        if (svga->bpp == 8)
            s3->color_16bit = 0;

        if (s3->color_16bit)
            s3->width = s3_accel_16bit_lanes(s3) ? 2048 : 1024;
        else {
            if (s3->chip <= S3_86C924)
                s3->width = (s3_accel_packed4(s3) && (svga->crtc[0x31] & 0x02)) ? 2048 : 1024;
        }
    }

    if (svga->crtc[0x33] & 0x20) {
        /* The S3 version of the Cirrus' special blanking mode, with identical behavior. */
        svga->hblankstart = (((svga->crtc[0x5d] & 0x02) >> 1) << 8) + svga->crtc[1]/* +
                            ((svga->crtc[3] >> 5) & 3) + 1*/;
        svga->hblank_end_val = svga->htotal - 1 /* + ((svga->crtc[3] >> 5) & 3)*/;

        svga->monitor->mon_overscan_y = 0;
        svga->monitor->mon_overscan_x = 0;

        /* Also make sure vertical blanking starts on display end. */
        svga->vblankstart = svga->dispend;

        svga->hblank_ext  = (svga->crtc[0x5d] & 0x08) ? 64 : 0;
        svga->hsync_ext   = (svga->crtc[0x5d] & 0x20) ? 32 : 0;
    } else if (s3->chip >= S3_86C801) {
        svga->hblankstart    = (((svga->crtc[0x5d] & 0x04) >> 2) << 8) + svga->crtc[2];

        if (s3->chip >= S3_VISION964) {
            /*
               What does does, is simple: extend by 64 or 32 cycles, but the comparison
               is not affected.
             */
            svga->hblank_end_val = (svga->crtc[3] & 0x1f) | (((svga->crtc[5] & 0x80) >> 7) << 5);

            svga->hblank_ext     = (svga->crtc[0x5d] & 0x08) ? 64 : 0;
            svga->hsync_ext      = (svga->crtc[0x5d] & 0x20) ? 32 : 0;
        }
    }

    /* An end of 0 that isn't reached before the line wraps blanks until the end of the line. Other
       ends after the wrap also blank the first characters, up to the end (checked on a Trio64V+). */
    const int last_char = (svga->htotal & 0x7fff) - 1;

    if (!(svga->hblank_end_val & 0x3f) && (((svga->hblankstart + 0x3f) & ~0x3f) > last_char))
        svga->hblank_end_val = last_char;

    svga->packed_4bpp = s3_accel_packed4(s3);

    if (enhanced_8bpp_modes) {
        s3_log("BPP=%d, pitch=%d, width=%02x, double?=%x, 16bit?=%d, highres?=%d, "
               "attr=%02x, hdisp=%d, dotsperclock=%x, clksel=%x, clockmultiplier=%d, multiplexingrate=%d, mapenable=%x, ramdac type=%d, clksel=%d.\n", svga->bpp, s3->width, svga->crtc[0x50],
               svga->crtc[0x31] & 0x02, s3->color_16bit, s3->accel.advfunc_cntl & 0x04,
               svga->attrregs[0x10] & 0x40, svga->hdisp, svga->dots_per_clock, clk_sel, svga->clock_multiplier, svga->multiplexing_rate, svga->mapping.enable, s3->ramdac_type, clk_sel);
        switch (svga->bpp) {
            case 8:
                svga->render = svga_render_8bpp_highres;
                switch (s3->chip) {
                    case S3_86C928:
                        if (!svga->chain4)
                            svga->chain4 |= 0x08;
                        switch (s3->ramdac_type) {
                            case BT48X: /*BT485 RAMDAC*/
                                if (svga->getclock == icd2061_getclock) { /*ICD2061 clock chip*/
                                    if ((svga->clock_multiplier == 1) || (s3->width >= 1024)) {
                                        if (svga->multiplexing_rate == 2) {
                                            if (svga->clock_multiplier == 1) {
                                                svga->hdisp <<= 2;
                                                svga->dots_per_clock <<= 2;
                                                svga->clock *= 2.0;
                                            } else {
                                                if (clk_sel > 2) {
                                                    svga->hdisp <<= 2;
                                                    svga->dots_per_clock <<= 2;
                                                    svga->clock *= 4.0;
                                                }
                                            }
                                        } else {
                                            if (!svga->clock_multiplier) {
                                                svga->hdisp <<= 1;
                                                svga->dots_per_clock <<= 1;
                                                svga->clock *= 2.0;
                                            }
                                        }
                                    } else {
                                        if (svga->multiplexing_rate == 0) {
                                            svga->hdisp <<= 1;
                                            svga->dots_per_clock <<= 1;
                                            svga->clock *= 2.0;
                                        }
                                    }
                                } else if (svga->getclock == ics2494_getclock) { /*ICS2494 clock chip*/
                                    if (svga->clock_multiplier == 1) {
                                        if (svga->multiplexing_rate == 2) {
                                            svga->hdisp <<= 2;
                                            svga->dots_per_clock <<= 2;
                                        }
                                        svga->clock *= 2.0;
                                    } else {
                                        if (svga->multiplexing_rate == 2) {
                                            svga->hdisp <<= 2;
                                            svga->dots_per_clock <<= 2;
                                            svga->clock *= 4.0;
                                        }
                                    }
                                }
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_86C801:
                    case S3_86C805:
                    case S3_86C805I:
                    case S3_86C928PCI:
                        if (!svga->chain4)
                            svga->chain4 |= 0x08;
                        break;
                    case S3_VISION964:
                        switch (s3->ramdac_type) {
                            case BT48X: /*BT485 RAMDAC*/
                                if (svga->getclock == icd2061_getclock) { /*ICD2061 clock chip*/
                                    svga->hdisp *= (svga->clock_multiplier + 1);
                                    svga->dots_per_clock *= (svga->clock_multiplier + 1);
                                }
                                break;
                            case IBM_RGB: /*IBM RGB528 RAMDAC and clock chip*/
                                svga->hdisp *= (svga->clock_multiplier + 1);
                                svga->dots_per_clock *= (svga->clock_multiplier + 1);
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_VISION868:
                        switch (s3->ramdac_type) {
                            case ATT498: /*AT&T 498 RAMDAC*/
                                if (svga->getclock == icd2061_getclock) { /*ICD2061 clock chip*/
                                    if (s3->width >= 1024)
                                        svga->clock /= 2.0;
                                }
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_VISION968:
                        switch (s3->ramdac_type) {
                            case IBM_RGB: /*IBM RGB528 RAMDAC and clock chip*/
                                svga->hdisp *= (svga->clock_multiplier + 1);
                                svga->dots_per_clock *= (svga->clock_multiplier + 1);
                                if (!s3->elsa_eeprom) {
                                    if (svga->hdisp == 832)
                                        svga->hdisp -= 32;
                                }
                                break;
                            case TVP3026: /*TVP3026 RAMDAC and clock chip*/
                                s3_log("TVP3026 968 8bpp: clksel=%x, pitch=%d.\n", clk_sel, s3->width);
                                if (clk_sel == 2) {
                                    if (svga->multiplexing_rate && (s3->width >= 1024)) {
                                        svga->hdisp <<= 1;
                                        svga->dots_per_clock <<= 1;
                                        svga->clock *= 2.0;
                                    } else {
                                        svga->hdisp *= (svga->clock_multiplier + 1);
                                        svga->dots_per_clock *= (svga->clock_multiplier + 1);
                                        svga->clock = (svga->clock * (double)(svga->clock_multiplier + 1.0));
                                    }
                                } else if ((clk_sel == 3) && (s3->width >= 1024)) {
                                    svga->hdisp <<= 1;
                                    svga->dots_per_clock <<= 1;
                                    svga->clock *= 2.0;
                                }
                                if (svga->hdisp == 832)
                                    svga->hdisp -= 32;
                                break;
                            default:
                                break;
                        }
                        break;

                    default:
                        break;
                }
                break;
            case 15:
                svga->render = svga_render_15bpp_highres;
                switch (s3->chip) {
                    case S3_86C911:
                    case S3_86C924:
                        svga->hdisp >>= 1;
                        svga->dots_per_clock >>= 1;
                        break;

                    case S3_86C801:
                    case S3_86C805:
                        if (!svga->chain4)
                            svga->chain4 |= 0x08;
                        switch (s3->ramdac_type) {
                            case S3_SDAC: /*S3 SDAC/GENDAC RAMDAC with its clock chip*/
                            case ATT49X: /*AT&T 490/1/2 RAMDAC*/
                            case SC1502X: /*SC15025 RAMDAC*/
                                svga->hdisp >>= 1;
                                if (svga->dots_per_clock == 16) {
                                    svga->clock *= 2.0;
                                    svga->dots_per_clock >>= 1;
                                }
                                svga->dots_per_clock >>= 1;
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_86C805I:
                        if (!svga->chain4)
                            svga->chain4 |= 0x08;
                        switch (s3->ramdac_type) {
                            case S3_SDAC: /*S3 SDAC/GENDAC RAMDAC with its clock chip*/
                                svga->hdisp >>= 1;
                                svga->dots_per_clock >>= 1;
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_86C928:
                        if (!svga->chain4)
                            svga->chain4 |= 0x08;
                        switch (s3->ramdac_type) {
                            case BT48X: /*BT485 RAMDAC*/
                                if (svga->getclock == icd2061_getclock) { /*ICD2061 clock chip*/
                                    if ((svga->clock_multiplier == 1) || (s3->width >= 1024)) {
                                        if (svga->multiplexing_rate == 1) {
                                            if (svga->true_color_bypass) {
                                                if (svga->crtc[0x31] & 0x02) {
                                                    svga->hdisp <<= 2;
                                                    svga->dots_per_clock <<= 2;
                                                } else {
                                                    svga->hdisp <<= 1;
                                                    svga->dots_per_clock <<= 1;
                                                }
                                                svga->clock *= 2.0;
                                            } else {
                                                svga->hdisp <<= 1;
                                                svga->dots_per_clock <<= 1;
                                                if (!svga->clock_multiplier)
                                                    svga->clock *= 2.0;
                                            }
                                        }
                                    } else {
                                        if (svga->multiplexing_rate == 1) {
                                            svga->hdisp <<= 1;
                                            svga->dots_per_clock <<= 1;
                                            svga->clock *= 2.0;
                                        }
                                    }
                                } else if (svga->getclock == ics2494_getclock) { /*ICS2494 clock chip*/
                                    if (svga->multiplexing_rate == 1) {
                                        svga->hdisp <<= 1;
                                        svga->dots_per_clock <<= 1;
                                        svga->clock *= 2.0;
                                    }
                                }
                                break;
                            case SC1502X: /*SC15025 RAMDAC*/
                                if (svga->getclock == icd2061_getclock) { /*ICD2061 clock chip*/
                                    if (svga->dots_per_clock == 16) {
                                        svga->hdisp >>= 1;
                                        svga->dots_per_clock >>= 1;
                                        svga->clock *= 2.0;
                                    } else {
                                        svga->hdisp >>= 1;
                                        svga->dots_per_clock >>= 1;
                                    }
                                }
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_86C928PCI:
                        if (!svga->chain4)
                            svga->chain4 |= 0x08;
                        switch (s3->ramdac_type) {
                            case SC1502X: /*SC15025 RAMDAC*/
                                if (svga->getclock == icd2061_getclock) { /*ICD2061 clock chip*/
                                    if (svga->dots_per_clock == 16) {
                                        svga->hdisp >>= 1;
                                        svga->dots_per_clock >>= 1;
                                        svga->clock *= 2.0;
                                    } else {
                                        svga->hdisp >>= 1;
                                        svga->dots_per_clock >>= 1;
                                    }
                                } else if (svga->getclock == av9194_getclock) { /*AV9194 clock chip*/
                                    if (svga->dots_per_clock == 16) {
                                        svga->hdisp >>= 1;
                                        svga->dots_per_clock >>= 1;
                                        svga->clock *= 2.0;
                                    } else {
                                        if (s3->width == 640) {
                                            svga->hdisp >>= 1;
                                            svga->dots_per_clock >>= 1;
                                        }
                                    }
                                }
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_VISION864:
                        svga->hdisp >>= 1;
                        svga->dots_per_clock >>= 1;
                        break;
                    case S3_VISION964:
                        switch (s3->ramdac_type) {
                            case BT48X: /*BT485 RAMDAC*/
                                if (svga->getclock == icd2061_getclock) { /*ICD2061 clock chip*/
                                    svga->hdisp *= (svga->clock_multiplier + 1);
                                    svga->dots_per_clock *= (svga->clock_multiplier + 1);
                                }
                                break;
                            case IBM_RGB: /*IBM RGB528 RAMDAC and clock chip*/
                                svga->hdisp *= (svga->clock_multiplier + 1);
                                svga->dots_per_clock *= (svga->clock_multiplier + 1);
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_VISION868:
                        switch (s3->ramdac_type) {
                            case ATT498: /*AT&T 498 RAMDAC*/
                                if (svga->getclock == icd2061_getclock) { /*ICD2061 clock chip*/
                                    svga->hdisp >>= 1;
                                    svga->dots_per_clock >>= 1;
                                    svga->clock /= 2.0;
                                }
                                break;
                            case S3_SDAC: /*S3 SDAC/GENDAC RAMDAC with its clock chip*/
                                svga->hdisp >>= 1;
                                svga->dots_per_clock >>= 1;
                                svga->clock /= 2.0;
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_VISION968:
                        switch (s3->ramdac_type) {
                            case IBM_RGB: /*IBM RGB528 RAMDAC and clock chip*/
                                svga->hdisp *= (svga->clock_multiplier + 1);
                                svga->dots_per_clock *= (svga->clock_multiplier + 1);
                                if (!s3->elsa_eeprom) {
                                    if (svga->hdisp == 832)
                                        svga->hdisp -= 32;
                                } else {
                                    if (clk_sel > 7)
                                        svga->clock *= 2.0;
                                }
                                break;
                            case TVP3026: /*TVP3026 RAMDAC and clock chip*/
                                s3_log("TVP3026 968 15bpp: clksel=%x, pitch=%d.\n", clk_sel, s3->width);
                                if (clk_sel == 2) {
                                    svga->hdisp *= (svga->clock_multiplier + 1);
                                    svga->dots_per_clock *= (svga->clock_multiplier + 1);
                                    svga->clock = (svga->clock * (double)(svga->clock_multiplier + 1.0));
                                } else if ((clk_sel == 3) && (s3->width >= 1024)) {
                                    svga->hdisp <<= 1;
                                    svga->dots_per_clock <<= 1;
                                    svga->clock *= 2.0;
                                }
                                if (svga->hdisp == 832)
                                    svga->hdisp -= 32;
                                break;
                            default:
                                break;
                        }
                        break;

                    case S3_TRIO64:
                    case S3_TRIO32:
                        svga->hdisp >>= 1;
                        svga->dots_per_clock >>= 1;
                        break;

                    default:
                        break;
                }
                break;
            case 16:
                svga->render = svga_render_16bpp_highres;
                switch (s3->chip) {
                    case S3_86C911:
                    case S3_86C924:
                        svga->hdisp >>= 1;
                        svga->dots_per_clock >>= 1;
                        break;

                    case S3_86C801:
                    case S3_86C805:
                        if (!svga->chain4)
                            svga->chain4 |= 0x08;
                        switch (s3->ramdac_type) {
                            case S3_SDAC: /*S3 SDAC/GENDAC RAMDAC with its clock chip*/
                            case ATT49X: /*AT&T 490/1/2 RAMDAC*/
                            case SC1502X: /*SC15025 RAMDAC*/
                                svga->hdisp >>= 1;
                                if (svga->dots_per_clock == 16) {
                                    svga->clock *= 2.0;
                                    svga->dots_per_clock >>= 1;
                                }
                                svga->dots_per_clock >>= 1;
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_86C805I:
                        if (!svga->chain4)
                            svga->chain4 |= 0x08;
                        switch (s3->ramdac_type) {
                            case S3_SDAC: /*S3 SDAC/GENDAC RAMDAC with its clock chip*/
                                svga->hdisp >>= 1;
                                svga->dots_per_clock >>= 1;
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_86C928:
                        if (!svga->chain4)
                            svga->chain4 |= 0x08;
                        switch (s3->ramdac_type) {
                            case BT48X: /*BT485 RAMDAC*/
                                if (svga->getclock == icd2061_getclock) { /*ICD2061 clock chip*/
                                    if ((svga->clock_multiplier == 1) || (s3->width >= 1024)) {
                                        if (svga->multiplexing_rate == 1) {
                                            if (svga->true_color_bypass) {
                                                if (svga->crtc[0x31] & 0x02) {
                                                    svga->hdisp <<= 2;
                                                    svga->dots_per_clock <<= 2;
                                                } else {
                                                    svga->hdisp <<= 1;
                                                    svga->dots_per_clock <<= 1;
                                                }
                                                svga->clock *= 2.0;
                                            } else {
                                                svga->hdisp <<= 1;
                                                svga->dots_per_clock <<= 1;
                                                if (!svga->clock_multiplier)
                                                    svga->clock *= 2.0;
                                            }
                                        }
                                    } else {
                                        if (svga->multiplexing_rate == 1) {
                                            svga->hdisp <<= 1;
                                            svga->dots_per_clock <<= 1;
                                            svga->clock *= 2.0;
                                        }
                                    }
                                } else if (svga->getclock == ics2494_getclock) { /*ICS2494 clock chip*/
                                    if (svga->multiplexing_rate == 1) {
                                        svga->hdisp <<= 1;
                                        svga->dots_per_clock <<= 1;
                                        svga->clock *= 2.0;
                                    }
                                }
                                break;
                            case SC1502X: /*SC15025 RAMDAC*/
                                if (svga->getclock == icd2061_getclock) { /*ICD2061 clock chip*/
                                    if (svga->dots_per_clock == 16) {
                                        svga->hdisp >>= 1;
                                        svga->dots_per_clock >>= 1;
                                        svga->clock *= 2.0;
                                    } else {
                                        svga->hdisp >>= 1;
                                        svga->dots_per_clock >>= 1;
                                    }
                                }
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_86C928PCI:
                        if (!svga->chain4)
                            svga->chain4 |= 0x08;
                        switch (s3->ramdac_type) {
                            case SC1502X: /*SC15025 RAMDAC*/
                                if (svga->getclock == icd2061_getclock) { /*ICD2061 clock chip*/
                                    if (svga->dots_per_clock == 16) {
                                        svga->hdisp >>= 1;
                                        svga->dots_per_clock >>= 1;
                                        svga->clock *= 2.0;
                                    } else {
                                        svga->hdisp >>= 1;
                                        svga->dots_per_clock >>= 1;
                                    }
                                } else if (svga->getclock == av9194_getclock) { /*AV9194 clock chip*/
                                    if (svga->dots_per_clock == 16) {
                                        svga->hdisp >>= 1;
                                        svga->dots_per_clock >>= 1;
                                        svga->clock *= 2.0;
                                    } else {
                                        if (s3->width == 640) {
                                            svga->hdisp >>= 1;
                                            svga->dots_per_clock >>= 1;
                                        }
                                    }
                                }
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_VISION864:
                        svga->hdisp >>= 1;
                        svga->dots_per_clock >>= 1;
                        break;
                    case S3_VISION868:
                        switch (s3->ramdac_type) {
                            case ATT498: /*AT&T 498 RAMDAC*/
                                if (svga->getclock == icd2061_getclock) { /*ICD2061 clock chip*/
                                    svga->hdisp >>= 1;
                                    svga->dots_per_clock >>= 1;
                                    svga->clock /= 2.0;
                                }
                                break;
                            case S3_SDAC: /*S3 SDAC/GENDAC RAMDAC with its clock chip*/
                                svga->hdisp >>= 1;
                                svga->dots_per_clock >>= 1;
                                svga->clock /= 2.0;
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_VISION964:
                        switch (s3->ramdac_type) {
                            case BT48X: /*BT485 RAMDAC*/
                                if (svga->getclock == icd2061_getclock) { /*ICD2061 clock chip*/
                                    svga->hdisp *= (svga->clock_multiplier + 1);
                                    svga->dots_per_clock *= (svga->clock_multiplier + 1);
                                }
                                break;
                            case IBM_RGB: /*IBM RGB528 RAMDAC and clock chip*/
                                svga->hdisp *= (svga->clock_multiplier + 1);
                                svga->dots_per_clock *= (svga->clock_multiplier + 1);
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_VISION968:
                        switch (s3->ramdac_type) {
                            case IBM_RGB: /*IBM RGB528 RAMDAC and clock chip*/
                                svga->hdisp *= (svga->clock_multiplier + 1);
                                svga->dots_per_clock *= (svga->clock_multiplier + 1);
                                if (!s3->elsa_eeprom) {
                                    if (svga->hdisp == 832)
                                        svga->hdisp -= 32;
                                }
                                break;
                            case TVP3026: /*TVP3026 RAMDAC and clock chip*/
                                s3_log("TVP3026 968 16bpp: clksel=%x, pitch=%d.\n", clk_sel, s3->width);
                                if (clk_sel == 2) {
                                    svga->hdisp *= (svga->clock_multiplier + 1);
                                    svga->dots_per_clock *= (svga->clock_multiplier + 1);
                                    svga->clock = (svga->clock * (double)(svga->clock_multiplier + 1.0));
                                } else if ((clk_sel == 3) && (s3->width >= 1024)) {
                                    svga->hdisp <<= 1;
                                    svga->dots_per_clock <<= 1;
                                    svga->clock *= 2.0;
                                }
                                if (svga->hdisp == 832)
                                    svga->hdisp -= 32;
                                break;
                            default:
                                break;
                        }
                        break;

                    case S3_TRIO64:
                    case S3_TRIO32:
                        svga->hdisp >>= 1;
                        svga->dots_per_clock >>= 1;
                        break;

                    default:
                        break;
                }
                break;
            case 24:
                svga->render = svga_render_24bpp_highres;
                switch (s3->chip) {
                    case S3_86C924:
                        switch (s3->card_type) {
                            case S3_AMI_86C924:
                            case S3_DIAMOND_STEALTH_VRAM_924:
                                svga->hdisp /= 3;
                                svga->dots_per_clock /= 3;
                                /* TODO: Is this still needed? */
                                if (svga->hdisp == 645)
                                    svga->hdisp -= 5;
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_86C801:
                    case S3_86C805:
                    case S3_86C805I:
                        if (!svga->chain4)
                            svga->chain4 |= 0x08;
                        switch (s3->ramdac_type) {
                            case S3_SDAC: /*S3 SDAC/GENDAC RAMDAC with its clock chip*/
                                if (s3->card_type == S3_SPEA_MIRAGE_86C805) {
                                    svga->hdisp = (svga->hdisp / 3) << 1;
                                    svga->dots_per_clock = (svga->dots_per_clock / 3) << 1;
                                } else {
                                    svga->hdisp /= 3;
                                    svga->dots_per_clock /= 3;
                                }
                                svga->clock *= 2.0;
                                break;
                            case ATT49X: /*AT&T 490/1/2 RAMDAC*/
                            case SC1502X: /*SC15025 RAMDAC*/
                                svga->hdisp /= 3;
                                svga->dots_per_clock /= 3;
                                svga->clock *= 2.0;
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_86C928:
                        if (!svga->chain4)
                            svga->chain4 |= 0x08;
                        if (s3->card_type == S3_PC9821AP2) {
                            /* NEC programs the display count in bytes for the
                             * Sierra DAC's packed 24-bit mode. */
                            svga->hdisp /= 3;
                            svga->dots_per_clock /= 3;
                        }
                        break;
                    case S3_86C928PCI: /*Technically the 928 cards don't support 24bpp.*/
                        if (!svga->chain4)
                            svga->chain4 |= 0x08;
                        switch (s3->ramdac_type) {
                            case SC1502X: /*SC15025 RAMDAC*/
                                if (svga->getclock == icd2061_getclock) { /*ICD2061 clock chip*/
                                    if (svga->dots_per_clock == 16) {
                                        svga->dots_per_clock >>= 1;
                                        svga->hdisp = (svga->hdisp << 1) / 3;
                                        svga->dots_per_clock = (svga->dots_per_clock << 1) / 3;
                                        svga->clock = (svga->clock * 4.0) / 3.0;
                                        if (svga->hdisp == 640)
                                            s3->width = 640;
                                    }
                                } else if (svga->getclock == av9194_getclock) { /*AV9194 clock chip*/
                                    svga->hdisp = (svga->hdisp << 1) / 3;
                                    svga->dots_per_clock = (svga->dots_per_clock << 1) / 3;
                                }
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_VISION864:
                        svga->hdisp = (svga->hdisp << 1) / 3;
                        svga->dots_per_clock = (svga->dots_per_clock << 1) / 3;
                        break;

                    case S3_VISION968:
                        switch (s3->ramdac_type) {
                            case IBM_RGB: /*IBM RGB528 RAMDAC and clock chip*/
                                svga->hdisp = (svga->hdisp << 2) / 3;
                                svga->dots_per_clock = (svga->dots_per_clock << 2) / 3;
                                svga->clock = (svga->clock * 4.0) / 3.0;
                                svga->clock /= 2.0;
                                if (!s3->elsa_eeprom) {
                                    if (svga->hdisp == 832)
                                        svga->hdisp -= 32;
                                }
                                break;

                            case TVP3026: /*TVP3026 RAMDAC and clock chip*/
                                svga->hdisp = (svga->hdisp << 1) / 3;
                                if (clk_sel >= 2) {
                                    svga->hdisp <<= 1;
                                    svga->dots_per_clock <<= 1;
                                    svga->clock = (svga->clock * 4.0) / 3.0;
                                }
                                svga->dots_per_clock = (svga->dots_per_clock << 1) / 3;

                                s3_log("TVP3026 968 24bpp: MiscOut=%x, clksel=%x.\n", (svga->miscout >> 2) & 3, clk_sel);
                                if (svga->hdisp == 832)
                                    svga->hdisp -= 32;
                                break;
                            default:
                                break;
                        }
                        break;

                    case S3_TRIO64:
                    case S3_TRIO32:
                        svga->hdisp /= 3;
                        svga->dots_per_clock /= 3;
                        break;

                    default:
                        break;
                }
                break;
            case 32:
                svga->render = svga_render_32bpp_highres;
                switch (s3->chip) {
                    case S3_86C805I:
                        if (!svga->chain4)
                            svga->chain4 |= 0x08;
                        switch (s3->ramdac_type) {
                            case S3_SDAC: /*S3 SDAC/GENDAC RAMDAC with its clock chip*/
                                svga->hdisp >>= 2;
                                svga->dots_per_clock >>= 2;
                                break;
                            default:
                                break;
                        }
                        break;

                    case S3_86C928:
                        if (!svga->chain4)
                            svga->chain4 |= 0x08;
                        switch (s3->ramdac_type) {
                            case BT48X: /*BT485 RAMDAC*/
                                if (svga->getclock == icd2061_getclock) { /*ICD2061 clock chip*/
                                    if ((svga->clock_multiplier == 1) || (s3->width >= 1024)) {
                                        if (svga->true_color_bypass) {
                                            svga->hdisp <<= 1;
                                            svga->dots_per_clock <<= 1;
                                            svga->clock *= 2.0;
                                        }
                                    }
                                    if (svga->hdisp == 800)
                                        s3->width = 1024;
                                }
                                break;
                            case SC1502X: /*SC15025 RAMDAC*/
                                if (svga->getclock == icd2061_getclock) { /*ICD2061 clock chip*/
                                    s3_log("32bpp 928 ISA VL SC1502X double=%02x, highres=%02x, dotperclock=%d, clksel=%d, pitch=%d, hdisp=%d, clock=%02x.\n",
                                            svga->crtc[0x31] & 0x02, s3->accel.advfunc_cntl & 0x04, svga->dots_per_clock, clk_sel, s3->width, svga->hdisp, svga->crtc[0x67] >> 4);
                                    if (svga->crtc[0x31] & 0x02) {
                                        if (svga->dots_per_clock == 16) {
                                            svga->hdisp >>= 2;
                                            svga->dots_per_clock >>= 2;
                                            svga->clock *= 2.0;
                                            if (svga->hdisp == 640)
                                                s3->width = 1024;
                                        }
                                    } else {
                                        svga->hdisp >>= 2;
                                        svga->dots_per_clock >>= 2;
                                    }
                                }
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_86C928PCI:
                        if (!svga->chain4)
                            svga->chain4 |= 0x08;
                        switch (s3->ramdac_type) {
                            case SC1502X: /*SC15025 RAMDAC*/
                                if (svga->getclock == icd2061_getclock) { /*ICD2061 clock chip*/
                                    if (svga->crtc[0x31] & 0x02) {
                                        if (svga->dots_per_clock == 16) {
                                            svga->hdisp >>= 2;
                                            svga->dots_per_clock >>= 2;
                                            svga->clock *= 2.0;
                                            if (svga->hdisp == 640)
                                                s3->width = 1024;
                                        }
                                    } else {
                                        svga->hdisp >>= 2;
                                        svga->dots_per_clock >>= 2;
                                    }
                                }
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_VISION864:
                        svga->hdisp >>= 2;
                        svga->dots_per_clock >>= 2;
                        break;
                    case S3_VISION868:
                        /* HCTR x2 (CR43 bit 7) has already doubled dots_per_clock but not
                           hdisp, so undo that doubling too, or the blanking (and overscan)
                           widths come out twice as large as the active display. */
                        switch (s3->ramdac_type) {
                            case ATT498: /*AT&T 498 RAMDAC*/
                                if (svga->getclock == icd2061_getclock) { /*ICD2061 clock chip*/
                                    svga->hdisp >>= 2;
                                    svga->dots_per_clock >>= (svga->dots_per_clock == 16) ? 2 : 1;
                                }
                                break;
                            case S3_SDAC: /*S3 SDAC/GENDAC RAMDAC with its clock chip*/
                                svga->hdisp >>= 2;
                                svga->dots_per_clock >>= (svga->dots_per_clock == 16) ? 2 : 1;
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_VISION964:
                        switch (s3->ramdac_type) {
                            case IBM_RGB: /*IBM RGB528 RAMDAC and clock chip*/
                                svga->hdisp *= (svga->clock_multiplier + 1);
                                svga->dots_per_clock *= (svga->clock_multiplier + 1);
                                break;
                            default:
                                break;
                        }
                        break;
                    case S3_VISION968:
                        switch (s3->ramdac_type) {
                            case IBM_RGB: /*IBM RGB528 RAMDAC and clock chip*/
                                svga->hdisp *= (svga->clock_multiplier + 1);
                                svga->dots_per_clock *= (svga->clock_multiplier + 1);
                                if (!s3->elsa_eeprom) {
                                    if (svga->hdisp == 832)
                                        svga->hdisp -= 32;
                                } else {
                                    if (clk_sel > 7)
                                        svga->clock *= 2.0;
                                }
                                break;
                            case TVP3026: /*TVP3026 RAMDAC and clock chip*/
                                s3_log("TVP3026 968 32bpp: MiscOut=%x, clksel=%x.\n", (svga->miscout >> 2) & 3, clk_sel);
                                if (clk_sel == 2) {
                                    svga->hdisp *= (svga->clock_multiplier + 1);
                                    svga->dots_per_clock *= (svga->clock_multiplier + 1);
                                    svga->clock = (svga->clock * (double)(svga->clock_multiplier + 1.0));
                                } else if ((clk_sel == 3) && (s3->width >= 1024)) {
                                    svga->hdisp <<= 1;
                                    svga->dots_per_clock <<= 1;
                                    svga->clock *= 2.0;
                                }
                                if (svga->hdisp == 832)
                                    svga->hdisp -= 32;
                                break;
                            default:
                                break;
                        }
                        break;

                    default:
                        break;
                }
                break;

            default:
                break;
        }
        svga->vram_display_mask = s3->vram_mask;
    } else {
        if (svga->crtc[0x31] & 0x08) {
            if (!(svga->crtc[0x5e] & 0x04))
                svga->vblankstart = svga->dispend; /*Applies only to Enhanced modes*/

            /* On 911/924, ENH MAP also serves planar VGA modes; 4AE8 bit 0 selects the accelerator display. */
            s3_log("Advanced Cntl=%02x.\n", s3->accel.advfunc_cntl & 0x01);
            if (s3->accel.advfunc_cntl & 0x01)
                svga->render = svga_render_8bpp_highres;
            else if (svga->render == svga_render_4bpp_highres)
                svga->render = s3_render_4bpp_highres;

            svga->vram_display_mask = s3->vram_mask;
        } else {
            svga->vram_display_mask = (svga->crtc[0x32] & 0x40) ? 0x3ffff : s3->vram_mask;
            s3_log("CRTC31 bit 0=%x, CRTC32 bit 6=%02x.\n", (svga->crtc[0x31] & 0x01), svga->crtc[0x32] & 0x40);
            if (!(svga->crtc[0x31] & 0x01)) { /*Bank Enable bit*/
                svga->write_bank = 0;
                svga->read_bank = 0;
            }
            /*In non-enhanced/IBM VGA modes, reset the misc index registers.*/
            s3->accel.multifunc[0xd] = 0x000;
            s3->accel.multifunc[0xe] = 0x000;
        }
    }

    const int is_vga_mode = ((svga->bpp <= 8) || ((svga->gdcreg[5] & 0x60) <= 0x20));
    if (!is_vga_mode && ((s3->elsa_eeprom && (svga->bpp == 32)) ||
        (s3->chip == S3_86C928PCI) || (s3->chip == S3_TRIO32) ||
        (s3->chip == S3_TRIO64) || (s3->chip == S3_VISION864) ||
        (s3->chip == S3_VISION868) || (s3->chip == S3_VISION968)))
        svga->hoverride = 1;
    else {
        svga->hoverride = 0;
        if (((s3->chip == S3_TRIO32) || (s3->chip == S3_TRIO64) || (s3->chip == S3_VISION868) || (s3->chip == S3_VISION968)) && enhanced_8bpp_modes)
            svga->hoverride = 1;
        else if ((s3->bpp == 2) && enhanced_8bpp_modes)
            svga->hoverride = 1;
        else if (((s3->bpp == 0) || (s3->bpp == 3)) && (svga->bpp == 24) && enhanced_8bpp_modes) /*Windows 95 80x drivers at 24bpp uses Pixel BPP 3 in S3 Enhanced Modes*/
            svga->hoverride = 1;
        else if ((s3->chip <= S3_86C805I) && enhanced_8bpp_modes) /*More issues going on with the SPEA V7 Mirage ISA/VL drivers with horizontal displays*/
            svga->hoverride = 1;

        s3_log("Color16bit=%x, vgabpp=%d, enhanced8bpp=%d, pixelbpp=%d.\n", s3->color_16bit, svga->bpp, enhanced_8bpp_modes, s3->bpp);
    }
    if (svga->render == svga_render_2bpp_lowres)
        svga->render = svga_render_2bpp_s3_lowres;
    else if (svga->render == svga_render_2bpp_highres)
        svga->render = svga_render_2bpp_s3_highres;

    if (s3->ramdac_type == BT481)
        bt481_recalctimings(svga->ramdac, svga);

    s3_log("Hoverride = %d.\n", svga->hoverride);
}

static void
s3_trio64v_recalctimings(svga_t *svga)
{
    s3_t *s3                  = (s3_t *) svga->priv;
    int   clk_sel             = (svga->miscout >> 2) & 3;
    int   enhanced_8bpp_modes = 0;

    if (!svga->scrblank && svga->attr_palette_enable && (svga->crtc[0x43] & 0x80)) {
        /* TODO: In case of bug reports, disable 9-dots-wide character clocks in graphics modes. */
        svga->dots_per_clock = ((svga->seqregs[1] & 1) ? 16 : 18);
    }

    if ((svga->crtc[0x33] & 0x20) ||((svga->crtc[0x67] & 0xc) == 0xc)) {
        /* In this mode, the dots per clock are always 8 or 16, never 9 or 18. */
        if (!svga->scrblank && svga->attr_palette_enable)
            svga->dots_per_clock = (svga->seqregs[1] & 8) ? 16 : 8;
    }

    svga->hdisp = svga->hdisp_old;
    if (svga->crtc[0x5d] & 0x01)
        svga->htotal |= 0x100;
    if (svga->crtc[0x5d] & 0x02) {
        svga->hdisp_time |= 0x100;
        svga->hdisp |= (0x100 * svga->dots_per_clock);
    }
    if (svga->crtc[0x5e] & 0x01)
        svga->vtotal |= 0x400;
    if (svga->crtc[0x5e] & 0x02)
        svga->dispend |= 0x400;
    if (svga->crtc[0x5e] & 0x04)
        svga->vblankstart |= 0x400;
    if (svga->crtc[0x5e] & 0x10)
        svga->vsyncstart |= 0x400;
    svga->split = svga->crtc[0x18];
    if (svga->crtc[7] & 0x10)
        svga->split |= 0x100;
    if (svga->crtc[9] & 0x40)
        svga->split |= 0x200;
    if (svga->crtc[0x5e] & 0x40)
        svga->split |= 0x400;
    svga->split++;

    svga->interlace = svga->crtc[0x42] & 0x20;

    svga->clock = (cpuclock * (double) (1ULL << 32)) / svga->getclock(clk_sel, svga->clock_gen);
    if (s3_dclk_div2(s3))
        svga->clock *= 2.0;

    switch (svga->crtc[0x50] & 0xc1) {
        case 0x00:
            s3->width = (svga->crtc[0x31] & 2) ? 2048 : 1024;
            break;
        case 0x01:
            s3->width = 1152;
            break;
        case 0x40:
            s3->width = 640;
            break;
        case 0x80:
            s3->width = (s3->accel.advfunc_cntl & 4) ? 1600 : 800;
            break;
        case 0x81:
            s3->width = 1600;
            break;
        case 0xc0:
            s3->width = 1280;
            break;

        default:
            break;
    }

    if ((svga->crtc[0x33] & 0x20) || ((svga->crtc[0x67] & 0xc) == 0xc)) {
        /* The S3 version of the Cirrus' special blanking mode, with identical behavior. */
        svga->hblankstart = (((svga->crtc[0x5d] & 0x02) >> 1) << 8) + svga->crtc[1]/* +
                            ((svga->crtc[3] >> 5) & 3)*/;
        svga->hblank_end_val = svga->htotal - 1 /* + ((svga->crtc[3] >> 5) & 3)*/;
        svga->monitor->mon_overscan_y = 0;
        svga->monitor->mon_overscan_x = 0;

        /* Also make sure vertical blanking starts on display end. */
        svga->vblankstart = svga->dispend;

        svga->hblank_ext     = (svga->crtc[0x5d] & 0x08) ? 64 : 0;
        svga->hsync_ext      = (svga->crtc[0x5d] & 0x20) ? 32 : 0;
    } else {
        svga->hblankstart    = (((svga->crtc[0x5d] & 0x04) >> 2) << 8) + svga->crtc[2];

        /*
           What does does, is simple: extend by 64 or 32 cycles, but the comparison
           is not affected.
         */
        svga->hblank_end_val = (svga->crtc[3] & 0x1f) | (((svga->crtc[5] & 0x80) >> 7) << 5);

        svga->hblank_ext     = (svga->crtc[0x5d] & 0x08) ? 64 : 0;
        svga->hsync_ext      = (svga->crtc[0x5d] & 0x20) ? 32 : 0;
    }

    /* An end of 0 that isn't reached before the line wraps blanks until the end of the line. Other
       ends after the wrap also blank the first characters, up to the end (checked on a Trio64V+). */
    const int last_char = (svga->htotal & 0x7fff) - 1;

    if (!(svga->hblank_end_val & 0x3f) && (((svga->hblankstart + 0x3f) & ~0x3f) > last_char))
        svga->hblank_end_val = last_char;

    if ((svga->crtc[0x67] & 0xc) != 0xc) /*VGA mode*/
    {
        svga->memaddr_latch |= (s3_ma_ext(s3) << 16);
        if (svga->crtc[0x51] & 0x30)
            svga->rowoffset |= (svga->crtc[0x51] & 0x30) << 4;
        else if (svga->crtc[0x43] & 0x04)
            svga->rowoffset |= 0x100;
        if (!svga->rowoffset)
            svga->rowoffset = 256;

        svga->lowres = (!!(svga->attrregs[0x10] & 0x40) && !(svga->crtc[0x3a] & 0x10));

        if ((svga->crtc[0x3a] & 0x10) && !svga->lowres) {
            switch (svga->bpp) {
                case 8:
                    svga->render = svga_render_8bpp_highres;
                    break;
                case 15:
                    svga->render = svga_render_15bpp_highres;
                    svga->hdisp >>= 1;
                    svga->dots_per_clock >>= 1;
                    svga->clock /= 2.0;
                    break;
                case 16:
                    svga->render = svga_render_16bpp_highres;
                    svga->hdisp >>= 1;
                    svga->dots_per_clock >>= 1;
                    svga->clock /= 2.0;
                    break;
                case 24:
                    svga->render = svga_render_24bpp_highres;
                    svga->hdisp /= 3;
                    svga->dots_per_clock /= 3;
                    break;
                case 32:
                    svga->render = svga_render_32bpp_highres;
                    break;

                default:
                    break;
            }
            svga->vram_display_mask = s3->vram_mask;
        } else {
            svga->vram_display_mask = (svga->crtc[0x32] & 0x40) ? 0x3ffff : s3->vram_mask;
            if (!(svga->crtc[0x31] & 0x01)) { /*Bank Enable bit*/
                svga->write_bank = 0;
                svga->read_bank = 0;
            }
        }
    } else /*Streams mode*/
    {
        if (s3->streams.buffer_ctrl & 1)
            svga->memaddr_latch = s3->streams.pri_fb1 >> 2;
        else
            svga->memaddr_latch = s3->streams.pri_fb0 >> 2;

        svga->hdisp = s3->streams.pri_w + 1;
        if (s3->streams.pri_h < svga->dispend)
            svga->dispend = s3->streams.pri_h;

        svga->overlay.x         = s3->streams.sec_x - s3->streams.pri_x;
        svga->overlay.y         = s3->streams.sec_y - s3->streams.pri_y;
        svga->overlay.cur_ysize = s3->streams.sec_h;

        svga->overlay.addr = s3_secondary_addr(s3);

        svga->overlay.ena   = (svga->overlay.x >= 0);
        svga->overlay.h_acc = s3->streams.dda_horiz_accumulator;
        svga->overlay.v_acc = s3->streams.dda_vert_accumulator;
        svga->rowoffset     = (int32_t) (s3->streams.pri_stride >> 3);

        if (svga->overlay.ena)
            svga->overlay.ena = s3_trio64v_secondary_shown(s3);
        switch ((s3->streams.pri_ctrl >> 24) & 0x7) {
            case 0: /*RGB-8 (CLUT)*/
                svga->render = svga_render_8bpp_highres;
                break;
            case 3: /*KRGB-16 (1.5.5.5)*/
                svga->render = svga_render_15bpp_highres;
                svga->clock /= 2.0;
                break;
            case 5: /*RGB-16 (5.6.5)*/
                svga->render = svga_render_16bpp_highres;
                svga->clock /= 2.0;
                break;
            case 6: /*RGB-24 (8.8.8)*/
                svga->render = svga_render_24bpp_highres;
                break;
            case 7: /*XRGB-32 (X.8.8.8)*/
                svga->render = svga_render_32bpp_highres;
                break;

            default:
                break;
        }
        if (s3_trio64v_pri_stretch(s3)) {
            /* MM81F4 holds the size after the stretch. */
            svga->render  = s3_trio64v_render_pri_stretch;
            svga->linedbl = 1;
        }
        svga->vram_display_mask = s3->vram_mask;
    }

    enhanced_8bpp_modes = !!((svga->crtc[0x3a] & 0x10) && !svga->lowres);

    const int is_vga_mode = ((svga->bpp <= 8) || ((svga->gdcreg[5] & 0x60) <= 0x20));
    svga->hoverride = !is_vga_mode;

    if (is_vga_mode) {
        /* A blank end of 0 at the line rollover is handled above, as in s3_recalctimings(). */
        svga->hoverride = enhanced_8bpp_modes;
    } else
        svga->hoverride = 1;

    if (svga->render == svga_render_2bpp_lowres)
        svga->render = svga_render_2bpp_s3_lowres;
    else if (svga->render == svga_render_2bpp_highres)
        svga->render = svga_render_2bpp_s3_highres;

    s3->streams.vga_bg = ((svga->crtc[0x67] & 0x0c) == 0x04);
    if (s3->streams.vga_bg) {
        /* The VGA display is the primary stream: the window coordinates
           count from its first pixel and line (1, 1), and the next secondary
           line only starts with a VGA row, so the double scan of modes 13h
           and the like repeats it. */
        s3->streams.vga_line_rep = ((svga->crtc[9] & 0x80) ? 2 : 1) *
                                   ((svga->gdcreg[6] & 1) ? ((svga->crtc[9] & 0x1f) + 1) : 1);

        svga->overlay.x         = s3->streams.sec_x - 1;
        svga->overlay.y         = s3->streams.sec_y - 1;
        svga->overlay.cur_ysize = s3->streams.sec_h;
        svga->overlay.addr      = s3_secondary_addr(s3);
        svga->overlay.h_acc     = s3->streams.dda_horiz_accumulator;
        svga->overlay.v_acc     = s3->streams.dda_vert_accumulator;
        svga->overlay.ena       = (svga->overlay.x >= 0) && (svga->overlay.y >= 0) && s3_trio64v_secondary_shown(s3);
    } else if ((svga->crtc[0x67] & 0x0c) != 0x0c)
        svga->overlay.ena = 0;
}

static uint32_t
s3_linear_window_size(const s3_t *s3)
{
    static const uint32_t sizes[] = { 0x10000, 0x100000, 0x200000 };
    unsigned size_code = s3->svga.crtc[0x58] & 3u;
    if (size_code < 3u)
        return sizes[size_code];

    switch (s3->chip) {
        case S3_TRIO64:
        case S3_TRIO64V:
        case S3_TRIO64V2:
        case S3_86C928:
        case S3_86C928PCI:
            return 0x400000;
        default:
            return 0x800000;
    }
}

/* Do the byte regions [base1, base1+size1) and [base2, base2+size2) overlap? */
static bool
s3_regions_overlap(uint32_t base1, uint32_t size1, uint32_t base2, uint32_t size2)
{
    return size1 && size2 && (base1 < base2 + size2) && (base2 < base1 + size1);
}

static void
s3_updatemapping(s3_t *s3)
{
    svga_t *svga = &s3->svga;
    xga_t  *xga  = (xga_t *) svga->xga;
    /* The VGA window that CR31 bit 3 or GR06 bits 3-2 select, as set below.
       Zero size means no window (VGA decoding disabled). */
    uint32_t vga_base = 0, vga_size = 0;

    if (s3_is_pc98(s3)) {
        if (s3_is_pc98_wsn_v(s3)) {
            mem_mapping_disable(&svga->mapping);
            mem_mapping_disable(&s3->linear_mapping);
            mem_mapping_disable(&s3->mmio_mapping);
            mem_mapping_disable(&s3->new_mmio_mapping);
            s3->linear_size = s3_linear_window_size(s3);
            s3->linear_base = (((uint32_t) svga->crtc[0x59] << 24) |
                               ((uint32_t) svga->crtc[0x5a] << 16)) &
                              ~(s3->linear_size - 1);
            svga->fb_only = !!((svga->crtc[0x58] & 0x10) || (s3->accel.advfunc_cntl & 0x10));
            return;
        }
        const bool wab = s3->card_type == S3_PC9801_85;
        const bool enabled = wab ? (s3->pc98_wab.regs[3] & 1) : s3->pc98_window_enabled;
        const bool linear = enabled && ((svga->crtc[0x58] & 0x10) ||
                                       (s3->accel.advfunc_cntl & 0x10));
        const uint32_t size = s3_linear_window_size(s3);
        const uint32_t base = s3->pc98_window_prefix | ((uint32_t) svga->crtc[0x5a] << 16);

        /* The 64 KiB aperture still uses CR35/CR51 banking, even in the
         * Ap2 local-bus window (Windows 3.1 uploads cursors at F040FC00h). */
        if (linear && size != 0x10000 && (wab || s3->pc98_window_prefix)) {
            mem_mapping_disable(&svga->mapping);
            s3->linear_size = size;
            s3->linear_base = base & ~(size - 1);
            mem_mapping_set_addr(&s3->linear_mapping, s3->linear_base, size);
            svga->fb_only = true;
        } else {
            /* Without a high prefix, G8PHH decodes the F0/F2/F4/F6 windows. */
            const bool valid_base = s3->pc98_window_prefix || (svga->crtc[0x5a] & 0xf9) == 0xf0;
            const bool banked = wab ? enabled : linear && size == 0x10000 && valid_base;

            mem_mapping_disable(&s3->linear_mapping);
            if (banked) {
                svga->banked_mask = 0xffff;
                mem_mapping_set_addr(&svga->mapping, wab ? 0xf00000 : base, 0x10000);
            } else
                mem_mapping_disable(&svga->mapping);
            svga->fb_only = banked && linear;
        }
        return;
    }

    if (!s3_video_decoding_enabled(s3) || (s3->pci && !(s3->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM))) {
        mem_mapping_disable(&svga->mapping);
        mem_mapping_disable(&s3->linear_mapping);
        mem_mapping_disable(&s3->mmio_mapping);
        mem_mapping_disable(&s3->new_mmio_mapping);
        return;
    }

    /*Banked framebuffer*/
    if (!s3_vga_decoding_enabled(s3))
        mem_mapping_disable(&svga->mapping);
    else if (svga->crtc[0x31] & 0x08) /*Enhanced mode mappings*/
    {
        s3_log("Enhanced Mode Mapping, gdc6=%02x.\n", svga->gdcreg[6] & 0xc);
        /* Enhanced mode forces 64kb at 0xa0000*/
        mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
        svga->banked_mask = 0xffff;
        vga_base          = 0xa0000;
        vga_size          = 0x10000;
        if (xga_active && (svga->xga != NULL)) {
            xga->on = 0;
            mem_mapping_set_handler(&svga->mapping, svga->read, svga->readw, svga->readl, svga->write, svga->writew, svga->writel);
        }
    } else
        switch (svga->gdcreg[6] & 0xc) { /*VGA mapping*/
            case 0x0: /*128k at A0000*/
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
                svga->banked_mask = 0xffff;
                vga_base          = 0xa0000;
                vga_size          = 0x20000;
                break;
            case 0x4: /*64k at A0000*/
                mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
                svga->banked_mask = 0xffff;
                vga_base          = 0xa0000;
                vga_size          = 0x10000;
                if (xga_active && (svga->xga != NULL)) {
                    xga->on = 0;
                    mem_mapping_set_handler(&svga->mapping, svga->read, svga->readw, svga->readl, svga->write, svga->writew, svga->writel);
                }
                break;
            case 0x8: /*32k at B0000*/
                mem_mapping_set_addr(&svga->mapping, 0xb0000, 0x08000);
                svga->banked_mask = 0x7fff;
                vga_base          = 0xb0000;
                vga_size          = 0x08000;
                break;
            case 0xC: /*32k at B8000*/
                mem_mapping_set_addr(&svga->mapping, 0xb8000, 0x08000);
                svga->banked_mask = 0x7fff;
                vga_base          = 0xb8000;
                vga_size          = 0x08000;
                break;

            default:
                break;
        }

    if (s3->chip >= S3_86C928) {
        s3->linear_base = (svga->crtc[0x5a] << 16) | (svga->crtc[0x59] << 24);

        s3_log("Initial linear base=%08x, crtc58=%02x, crtc53=%02x.\n", s3->linear_base, svga->crtc[0x58], svga->crtc[0x53]);
        if (s3->chip <= S3_86C805I) {
            if (s3->vlb)
                s3->linear_base &= 0x03ffffff;
            else if (!s3->pci)
                s3->linear_base &= 0x00ffffff;
        }

        if ((svga->crtc[0x58] & 0x10) || (s3->accel.advfunc_cntl & 0x10)) {
            /*Linear framebuffer*/
            /* Enabling linear addressing disables only the A0000h-AFFFFh
               region, not the whole VGA window (Trio32/64 CR58 bit 4,
               Vision964 CR58 bit 4, Trio64V+ CR58 bit 4): a VGA window at
               B0000h or B8000h stays mapped. Turn the window off only when
               it overlaps A0000h-AFFFFh. The 64K-at-A0000h banking exception
               below is unchanged. GR06 = 00h (128K at A0000h-BFFFFh)
               straddles the region; the books describe only the four whole
               GR06 windows and never a partial one, so any overlap turns
               the whole window off. */
            if (s3_regions_overlap(vga_base, vga_size, 0xa0000, 0x10000))
                mem_mapping_disable(&svga->mapping);

            s3->linear_size = s3_linear_window_size(s3);
            s3->linear_base &= ~(s3->linear_size - 1);
            s3_log("First LinearBase update=%x, size=%x, mmio1=%02x, mmio2=%02x, mapenable=%x.\n", s3->linear_base, s3->linear_size, svga->crtc[0x53] & 0x10, s3->accel.advfunc_cntl & 0x20, svga->mapping.enable);
            if ((s3->linear_base == 0xa0000) || (s3->linear_size == 0x10000)) {
                mem_mapping_disable(&s3->linear_mapping);
                if (!(svga->crtc[0x53] & 0x10) && s3_vga_decoding_enabled(s3)) {
                    mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x10000);
                    svga->banked_mask = 0xffff;
                    /* The MMIO overlap test below must see this window,
                       not the one GR06 selected. */
                    vga_base = 0xa0000;
                    vga_size = 0x10000;
                    s3_log("Actually enable banked mapping=%d.\n", svga->mapping.enable);
                }
            } else {
                if (s3->pci) {
                    if (s3->chip >= S3_TRIO64V)
                        s3->linear_base &= 0xfc000000;
                    else if ((s3->chip == S3_VISION968) || (s3->chip == S3_VISION868))
                        s3->linear_base &= 0xfe000000;
                }
                s3_log("Update LinearBase update=%x, size=%x.\n", s3->linear_base, s3->linear_size);
                if (s3->linear_base)
                    mem_mapping_set_addr(&s3->linear_mapping, s3->linear_base, s3->linear_size);
                else
                    mem_mapping_disable(&s3->linear_mapping);
            }
            svga->fb_only = 1;
        } else {
            mem_mapping_disable(&s3->linear_mapping);
            svga->fb_only = 0;
        }

        /* Memory mapped I/O. */
        s3_log("CRTC53=%02x, SEQREG9=%02x.\n", svga->crtc[0x53] & 0x18, svga->seqregs[9] & 0x80);
        if ((svga->crtc[0x53] & 0x10) || (s3->accel.advfunc_cntl & 0x20)) {
            /* The MMIO window takes A0000h-AFFFFh (Vision964 CR53 bit 4:
               A0000h-A7FFFh image transfers, A8000h-AFFFFh command
               registers; Trio32/64 13.3.1). On the Trio64V+/V2 (the chips
               with CR53 bit 5, MMIO WIN), CR53 bit 5 moves it to
               B8000h-BFFFFh and leaves A0000h-B7FFFh free for VGA memory
               (Trio64V+ CR53 bit 5 and 15.3.1), so a VGA window at A0000h
               or B0000h must stay mapped there. Turn the VGA window off
               only when it overlaps the MMIO window; as with the linear
               window above, GR06 = 00h straddles the region and turns the
               whole window off. */
            uint32_t mmio_base = 0xa0000, mmio_size = 0x10000;

            if ((s3->chip >= S3_TRIO64V) && (svga->crtc[0x53] & 0x20)) {
                mmio_base = 0xb8000;
                mmio_size = 0x8000;
            }
            if (s3_regions_overlap(vga_base, vga_size, mmio_base, mmio_size))
                mem_mapping_disable(&svga->mapping);
            if (s3->chip >= S3_TRIO64V) {
                if (svga->crtc[0x53] & 0x20)
                    mem_mapping_set_addr(&s3->mmio_mapping, 0xb8000, 0x8000);
                else
                    mem_mapping_set_addr(&s3->mmio_mapping, 0xa0000, 0x10000);
            } else
                mem_mapping_enable(&s3->mmio_mapping);
        } else {
            mem_mapping_disable(&s3->mmio_mapping);
        }

        /* New MMIO. */
        if (svga->crtc[0x53] & 0x08) {
            if (s3->linear_base)
                mem_mapping_set_addr(&s3->new_mmio_mapping, s3->linear_base + 0x1000000, 0x20000);
            else
                mem_mapping_disable(&s3->new_mmio_mapping);
        } else
            mem_mapping_disable(&s3->new_mmio_mapping);
    }
}

static float
s3_trio64_getclock(int clock, void *priv)
{
    const s3_t   *s3   = (s3_t *) priv;
    const svga_t *svga = &s3->svga;
    float         t;
    int           m;
    int           n1;
    int           n2;

    if (clock == 0)
        return 25175000.0f;
    if (clock == 1)
        return 28322000.0f;

    m  = svga->seqregs[0x13] + 2;
    n1 = (svga->seqregs[0x12] & 0x1f) + 2;
    n2 = ((svga->seqregs[0x12] >> 5) & 0x07);
    t  = (14318184.0f * ((float) m / (float) n1)) / (float) (1 << n2);
    return t;
}

static void
s3_ge_reset(s3_t *s3)
{
    /* 42E8h bits 15-14 = 10b: graphics engine software reset.  The FIFO thread
       owns the queue and the engine, so it aborts the running command, drops
       what is queued and clears the engine state (s3_ge_reset_fifo()).  Wait
       for it here, so that nothing the guest writes after the reset is
       dropped with it. */
    s3->ge_reset = 1;
    while (s3->ge_reset) {
        wake_fifo_thread(s3);
        thread_wait_event(s3->fifo_not_full_event, 1);
    }
    s3_update_irqs(s3);
}

static void
s3_accel_out(uint16_t port, uint8_t val, void *priv)
{
    s3_t   *s3   = (s3_t *) priv;
    svga_t *svga = &s3->svga;

    s3_log("%04X:%08X: OUTB FIFO=%04x, val=%02x, 8514/A functions=%x.\n", CS, cpu_state.pc, port, val, s3->enable_8514);

    if (port >= 0x8000) {
        if (!s3->enable_8514)
            return;

        if (s3_enable_fifo(s3))
            s3_queue(s3, port, val, FIFO_OUT_BYTE);
        else
            s3_accel_out_fifo(s3, port, val);
    } else {
        switch (port) {
            case 0x4148:
            case 0x42e8:
                s3->subsys_stat &= ~val;
                s3->accel.subsys_cntl = (s3->accel.subsys_cntl & 0xff00) | val;
                s3_update_irqs(s3);
                break;
            case 0x4149:
            case 0x42e9:
                s3->accel.subsys_cntl = (s3->accel.subsys_cntl & 0xff) | (val << 8);
                if ((val & 0xc0) == 0x80) /* bits 15-14 = 10b: graphics engine reset */
                    s3_ge_reset(s3);
                s3_update_irqs(s3);
                break;
            case 0x45e8:
            case 0x46e8:
                if (s3_has_setup_enable(s3) && (svga->crtc[0x65] & 0x04))
                    break; /* CR65 has relocated SETUP_MD to 3C3h. */
                s3->accel.setup_md = (s3->accel.setup_md & 0xff00) | val;
                if (s3_has_setup_enable(s3))
                    s3_update_decoding(s3);
                /* On V+/V2 this is not an enable register; CR65 bits 2-0 are
                   reserved and 3C3h bit 0 alone controls VGA ENB. */
                break;
            case 0x45e9:
            case 0x46e9:
                if (s3_has_setup_enable(s3) && (svga->crtc[0x65] & 0x04))
                    break;
                s3->accel.setup_md = (s3->accel.setup_md & 0xff) | (val << 8);
                break;
            case 0x4948:
            case 0x4ae8:
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);

                s3->accel.advfunc_cntl = val;
                if ((s3->chip <= S3_86C805I) ||
                    ((s3->chip > S3_86C805I) && ((svga->crtc[0x50] & 0xc1) == 0x80))) {
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    svga_recalctimings(svga);
                }
                s3_updatemapping(s3);
                break;

            default:
                break;
        }
    }
}

static void
s3_accel_out_w(uint16_t port, uint16_t val, void *priv)
{
    s3_t *s3 = (s3_t *) priv;

    s3_log("%04X:%08X: OUTW FIFO=%04x, val=%04x, 8514/A functions=%x.\n", CS, cpu_state.pc, port, val, s3->enable_8514);

    if (!s3->enable_8514)
        return;

    if (s3_enable_fifo(s3))
        s3_queue(s3, port, val, FIFO_OUT_WORD);
    else
        s3_accel_out_fifo_w(s3, port, val);
}

static void
s3_accel_out_l(uint16_t port, uint32_t val, void *priv)
{
    s3_t *s3 = (s3_t *) priv;

    s3_log("%04X:%08X: OUTL FIFO=%04x, val=%08x.\n", CS, cpu_state.pc, port, val);

    if (!s3->enable_8514)
        return;

    if (s3_enable_fifo(s3))
        s3_queue(s3, port, val, FIFO_OUT_DWORD);
    else
        s3_accel_out_fifo_l(s3, port, val);
}

static uint8_t
s3_accel_in(uint16_t port, void *priv)
{
    s3_t   *s3   = (s3_t *) priv;
    svga_t *svga = &s3->svga;
    int     temp;
    uint8_t temp2 = 0x00;
    int enhanced_8bpp_modes = !!((svga->crtc[0x3a] & 0x10) && !svga->lowres);
    int x_mul = s3->bpp + 1;

    s3_log("%04X:%08X: INB=%04x, 8514/A functions=%x.\n", CS, cpu_state.pc, port, s3->enable_8514);

    if (!s3->enable_8514)
        return 0xff;

    switch (port) {
        case 0x4148:
        case 0x42e8:
            return s3->subsys_stat | (enhanced_8bpp_modes ? 0x80 : 0x00);
        case 0x4149:
        case 0x42e9:
            return s3->accel.subsys_cntl >> 8;

        case 0x4948:
        case 0x4ae8:
            return s3->accel.advfunc_cntl;
        case 0x4949:
        case 0x4ae9:
            return 0x00;

        case 0x8148:
        case 0x82e8:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);
            return s3->accel.cur_y & 0xff;
        case 0x8149:
        case 0x82e9:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);
            return s3->accel.cur_y >> 8;

        case 0x8548:
        case 0x86e8:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);
            return s3->accel.cur_x & 0xff;
        case 0x8549:
        case 0x86e9:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);
            return s3->accel.cur_x >> 8;

        case 0x8948:
        case 0x8ae8:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                return s3->accel.desty_axstp & 0xff;
            }
            break;
        case 0x8949:
        case 0x8ae9:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                return (s3->accel.desty_axstp >> 8) & 0x3f; /* 14-bit register, bits 15-14 read 0 */
            }
            break;

        case 0x8d48:
        case 0x8ee8:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                return s3->accel.destx_distp & 0xff;
            }
            break;
        case 0x8d49:
        case 0x8ee9:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                return (s3->accel.destx_distp >> 8) & 0x3f;
            }
            break;

        case 0x9148:
        case 0x92e8:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);
            return s3->accel.err_term & 0xff;
        case 0x9149:
        case 0x92e9:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);
            return (s3->accel.err_term >> 8) & 0x3f;

        case 0x9548:
        case 0x96e8:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                return s3->accel.maj_axis_pcnt & 0xff;
            }
            break;
        case 0x9549:
        case 0x96e9:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                return s3->accel.maj_axis_pcnt >> 8;
            }
            break;

        case 0x8118:
        case 0x9948:
        case 0x9ae8:
            temp = 0; /* FIFO empty */
            if (s3_enable_fifo(s3)) {
                if (!s3->blitter_busy)
                    wake_fifo_thread(s3);
                if (FIFO_FULL)
                    temp = 0xff;
            }
            s3_log("Read port=%04x, val=%02x.\n", port, temp);
            return temp;
        case 0x8119:
        case 0x9949:
        case 0x9ae9:
            temp = 0;
            s3_log("FIFO=%x, cmd=%d, sy=%d.\n", s3_enable_fifo(s3), s3->accel.cmd >> 13, s3->accel.sy);
            if (s3_enable_fifo(s3)) {
                if (!s3->blitter_busy)
                    wake_fifo_thread(s3);

                if (!FIFO_EMPTY)
                    temp |= 0x02; /* Hardware busy */
                else
                    temp |= 0x04; /* FIFO empty */

                if (s3->chip >= S3_VISION964) {
                    if (FIFO_FULL)
                        temp |= 0xf8; /*FIFO full*/
                }
            } else {
                /* Synchronous command writes leave no entries in the FIFO,
                 * even while the engine waits for host transfer data. */
                temp |= 0x04;
            }
            if (s3->force_busy) {
                temp |= 0x02;
                s3->force_busy = 0;
            }
            if (s3->data_available) {
                temp |= 0x01;
                s3->data_available = 0;
            }
            s3_log("Read port=%04x, val=%02x.\n", port, temp);
            return temp;

        case 0x9d48:
        case 0x9ee8:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                return s3->accel.short_stroke & 0xff;
            }
            break;
        case 0x9d49:
        case 0x9ee9:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                return s3->accel.short_stroke >> 8;
            }
            break;

        case 0xa148:
        case 0xa2e8:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);

                if (s3->bpp == 3) {
                    if (s3->chip < S3_VISION964) {
                        if (s3->accel.multifunc[0xe] & 0x10)
                            temp2 = s3->accel.bkgd_color >> 16;
                        else
                            temp2 = s3->accel.bkgd_color & 0xff;
                    } else {
                        if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                            temp2 = s3->accel.bkgd_color >> 16;
                        else
                            temp2 = s3->accel.bkgd_color & 0xff;
                    }
                } else
                    temp2 = s3->accel.bkgd_color & 0xff;

                return temp2;
            }
            break;
        case 0xa149:
        case 0xa2e9:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);

                if (s3->bpp == 3) {
                    if (s3->chip < S3_VISION964) {
                        if (s3->accel.multifunc[0xe] & 0x10)
                            temp2 = s3->accel.bkgd_color >> 24;
                        else
                            temp2 = s3->accel.bkgd_color >> 8;

                        s3->accel.multifunc[0xe] ^= 0x10;
                    } else {
                        if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                            temp2 = s3->accel.bkgd_color >> 24;
                        else
                            temp2 = s3->accel.bkgd_color >> 8;

                        if (!(s3->accel.multifunc[0xe] & 0x200))
                            s3->accel.multifunc[0xe] ^= 0x10;
                    }
                } else {
                    temp2 = s3->accel.bkgd_color >> 8;

                    if (s3->chip < S3_VISION964)
                        s3->accel.multifunc[0xe] ^= 0x10;
                    else {
                        if (!(s3->accel.multifunc[0xe] & 0x200))
                            s3->accel.multifunc[0xe] ^= 0x10;
                    }
                }
                return temp2;
            }
            break;
        case 0xa14a:
        case 0xa2ea:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            if (s3->accel.multifunc[0xe] & 0x200)
                temp2 = s3->accel.bkgd_color >> 16;
            else if (s3->bpp == 3) {
                if (s3->accel.multifunc[0xe] & 0x10)
                    temp2 = s3->accel.bkgd_color & 0xff;
                else
                    temp2 = s3->accel.bkgd_color >> 16;
            }
            return temp2;
        case 0xa14b:
        case 0xa2eb:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            if (s3->accel.multifunc[0xe] & 0x200)
                temp2 = s3->accel.bkgd_color >> 24;
            else if (s3->bpp == 3) {
                if (s3->accel.multifunc[0xe] & 0x10)
                    temp2 = s3->accel.bkgd_color >> 8;
                else
                    temp2 = s3->accel.bkgd_color >> 24;

                s3->accel.multifunc[0xe] ^= 0x10;
            }
            return temp2;
        case 0xa548:
        case 0xa6e8:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);

                if (s3->bpp == 3) {
                    if (s3->chip < S3_VISION964) {
                        if (s3->accel.multifunc[0xe] & 0x10)
                            temp2 = s3->accel.frgd_color >> 16;
                        else
                            temp2 = s3->accel.frgd_color & 0xff;
                    } else {
                        if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                            temp2 = s3->accel.frgd_color >> 16;
                        else
                            temp2 = s3->accel.frgd_color & 0xff;
                    }
                } else
                    temp2 = s3->accel.frgd_color & 0xff;

                return temp2;
            }
            break;
        case 0xa549:
        case 0xa6e9:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);

                if (s3->bpp == 3) {
                    if (s3->chip < S3_VISION964) {
                        if (s3->accel.multifunc[0xe] & 0x10)
                            temp2 = s3->accel.frgd_color >> 24;
                        else
                            temp2 = s3->accel.frgd_color >> 8;

                        s3->accel.multifunc[0xe] ^= 0x10;
                    } else {
                        if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                            temp2 = s3->accel.frgd_color >> 24;
                        else
                            temp2 = s3->accel.frgd_color >> 8;

                        if (!(s3->accel.multifunc[0xe] & 0x200))
                            s3->accel.multifunc[0xe] ^= 0x10;
                    }
                } else {
                    temp2 = s3->accel.frgd_color >> 8;

                    if (s3->chip < S3_VISION964)
                        s3->accel.multifunc[0xe] ^= 0x10;
                    else {
                        if (!(s3->accel.multifunc[0xe] & 0x200))
                            s3->accel.multifunc[0xe] ^= 0x10;
                    }
                }
                return temp2;
            }
            break;
        case 0xa54a:
        case 0xa6ea:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            if (s3->accel.multifunc[0xe] & 0x200)
                temp2 = s3->accel.frgd_color >> 16;
            else if (s3->bpp == 3) {
                if (s3->accel.multifunc[0xe] & 0x10)
                    temp2 = s3->accel.frgd_color & 0xff;
                else
                    temp2 = s3->accel.frgd_color >> 16;
            }
            return temp2;
        case 0xa54b:
        case 0xa6eb:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            if (s3->accel.multifunc[0xe] & 0x200)
                temp2 = s3->accel.frgd_color >> 24;
            else if (s3->bpp == 3) {
                if (s3->accel.multifunc[0xe] & 0x10)
                    temp2 = s3->accel.frgd_color >> 8;
                else
                    temp2 = s3->accel.frgd_color >> 24;

                s3->accel.multifunc[0xe] ^= 0x10;
            }
            return temp2;

        case 0xa948:
        case 0xaae8:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);

                if (s3->bpp == 3) {
                    if (s3->chip < S3_VISION964) {
                        if (s3->accel.multifunc[0xe] & 0x10)
                            temp2 = s3->accel.wrt_mask >> 16;
                        else
                            temp2 = s3->accel.wrt_mask & 0xff;
                    } else {
                        if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                            temp2 = s3->accel.wrt_mask >> 16;
                        else
                            temp2 = s3->accel.wrt_mask & 0xff;
                    }
                } else
                    temp2 = s3->accel.wrt_mask & 0xff;

                return temp2;
            }
            break;
        case 0xa949:
        case 0xaae9:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);

                if (s3->bpp == 3) {
                    if (s3->chip < S3_VISION964) {
                        if (s3->accel.multifunc[0xe] & 0x10)
                            temp2 = s3->accel.wrt_mask >> 24;
                        else
                            temp2 = s3->accel.wrt_mask >> 8;

                        s3->accel.multifunc[0xe] ^= 0x10;
                    } else {
                        if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                            temp2 = s3->accel.wrt_mask >> 24;
                        else
                            temp2 = s3->accel.wrt_mask >> 8;

                        if (!(s3->accel.multifunc[0xe] & 0x200))
                            s3->accel.multifunc[0xe] ^= 0x10;
                    }
                } else {
                    temp2 = s3->accel.wrt_mask >> 8;

                    if (s3->chip < S3_VISION964)
                        s3->accel.multifunc[0xe] ^= 0x10;
                    else {
                        if (!(s3->accel.multifunc[0xe] & 0x200))
                            s3->accel.multifunc[0xe] ^= 0x10;
                    }
                }
                return temp2;
            }
            break;
        case 0xa94a:
        case 0xaaea:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            if (s3->accel.multifunc[0xe] & 0x200)
                temp2 = s3->accel.wrt_mask >> 16;
            else if (s3->bpp == 3) {
                if (s3->accel.multifunc[0xe] & 0x10)
                    temp2 = s3->accel.wrt_mask & 0xff;
                else
                    temp2 = s3->accel.wrt_mask >> 16;
            }
            return temp2;
        case 0xa94b:
        case 0xaaeb:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            if (s3->accel.multifunc[0xe] & 0x200)
                temp2 = s3->accel.wrt_mask >> 24;
            else if (s3->bpp == 3) {
                if (s3->accel.multifunc[0xe] & 0x10)
                    temp2 = s3->accel.wrt_mask >> 8;
                else
                    temp2 = s3->accel.wrt_mask >> 24;

                s3->accel.multifunc[0xe] ^= 0x10;
            }
            return temp2;

        case 0xad48:
        case 0xaee8:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);

                if (s3->bpp == 3) {
                    if (s3->chip < S3_VISION964) {
                        if (s3->accel.multifunc[0xe] & 0x10)
                            temp2 = s3->accel.rd_mask >> 16;
                        else
                            temp2 = s3->accel.rd_mask & 0xff;
                    } else {
                        if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                            temp2 = s3->accel.rd_mask >> 16;
                        else
                            temp2 = s3->accel.rd_mask & 0xff;
                    }
                } else
                    temp2 = s3->accel.rd_mask & 0xff;

                return temp2;
            }
            break;
        case 0xad49:
        case 0xaee9:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);

                if (s3->bpp == 3) {
                    if (s3->chip < S3_VISION964) {
                        if (s3->accel.multifunc[0xe] & 0x10)
                            temp2 = s3->accel.rd_mask >> 24;
                        else
                            temp2 = s3->accel.rd_mask >> 8;

                        s3->accel.multifunc[0xe] ^= 0x10;
                    } else {
                        if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                            temp2 = s3->accel.rd_mask >> 24;
                        else
                            temp2 = s3->accel.rd_mask >> 8;

                        if (!(s3->accel.multifunc[0xe] & 0x200))
                            s3->accel.multifunc[0xe] ^= 0x10;
                    }
                } else {
                    temp2 = s3->accel.rd_mask >> 8;

                    if (s3->chip < S3_VISION964)
                        s3->accel.multifunc[0xe] ^= 0x10;
                    else {
                        if (!(s3->accel.multifunc[0xe] & 0x200))
                            s3->accel.multifunc[0xe] ^= 0x10;
                    }
                }

                return temp2;
            }
            break;
        case 0xad4a:
        case 0xaeea:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            if (s3->accel.multifunc[0xe] & 0x200)
                temp2 = s3->accel.rd_mask >> 16;
            else if (s3->bpp == 3) {
                if (s3->accel.multifunc[0xe] & 0x10)
                    temp2 = s3->accel.rd_mask & 0xff;
                else
                    temp2 = s3->accel.rd_mask >> 16;
            }
            return temp2;
        case 0xad4b:
        case 0xaeeb:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            if (s3->accel.multifunc[0xe] & 0x200)
                temp2 = s3->accel.rd_mask >> 24;
            else if (s3->bpp == 3) {
                if (s3->accel.multifunc[0xe] & 0x10)
                    temp2 = s3->accel.rd_mask >> 8;
                else
                    temp2 = s3->accel.rd_mask >> 24;

                s3->accel.multifunc[0xe] ^= 0x10;
            }
            return temp2;

        case 0xb148:
        case 0xb2e8:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);

                if (s3->bpp == 3) {
                    if (s3->chip < S3_VISION964) {
                        if (s3->accel.multifunc[0xe] & 0x10)
                            temp2 = s3->accel.color_cmp >> 16;
                        else
                            temp2 = s3->accel.color_cmp & 0xff;
                    } else {
                        if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                            temp2 = s3->accel.color_cmp >> 16;
                        else
                            temp2 = s3->accel.color_cmp & 0xff;
                    }
                } else
                    temp2 = s3->accel.color_cmp & 0xff;

                return temp2;
            }
            break;
        case 0xb149:
        case 0xb2e9:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);

                if (s3->bpp == 3) {
                    if (s3->chip < S3_VISION964) {
                        if (s3->accel.multifunc[0xe] & 0x10)
                            temp2 = s3->accel.color_cmp >> 24;
                        else
                            temp2 = s3->accel.color_cmp >> 8;

                        s3->accel.multifunc[0xe] ^= 0x10;
                    } else {
                        if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                            temp2 = s3->accel.color_cmp >> 24;
                        else
                            temp2 = s3->accel.color_cmp >> 8;

                        if (!(s3->accel.multifunc[0xe] & 0x200))
                            s3->accel.multifunc[0xe] ^= 0x10;
                    }
                } else {
                    temp2 = s3->accel.color_cmp >> 8;

                    if (s3->chip < S3_VISION964)
                        s3->accel.multifunc[0xe] ^= 0x10;
                    else {
                        if (!(s3->accel.multifunc[0xe] & 0x200))
                            s3->accel.multifunc[0xe] ^= 0x10;
                    }
                }
                return temp2;
            }
            break;
        case 0xb14a:
        case 0xb2ea:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);
            if ((s3->bpp == 3) && (s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                temp2 = s3->accel.color_cmp & 0xff;
            else
                temp2 = s3->accel.color_cmp >> 16;

            return temp2;
        case 0xb14b:
        case 0xb2eb:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);
            if ((s3->bpp == 3) && (s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                temp2 = s3->accel.color_cmp >> 8;
            else
                temp2 = s3->accel.color_cmp >> 24;

            if (!(s3->accel.multifunc[0xe] & 0x200))
                s3->accel.multifunc[0xe] ^= 0x10;
            return temp2;

        case 0xb548:
        case 0xb6e8:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                return s3->accel.bkgd_mix;
            }
            break;

        case 0xb948:
        case 0xbae8:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                return s3->accel.frgd_mix;
            }
            break;
        case 0xb549:
        case 0xb6e9:
        case 0xb949:
        case 0xbae9:
            return (s3->card_type == S3_PC9801_85) ? 0x00 : 0xff;

        case 0xbd48:
        case 0xbee8:
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                if (s3->chip >= S3_VISION964) {
                    temp = s3->accel.read_sel_reg & 0xf;
                    s3_log("964 and up: ReadSelReg=%x.\n", temp);
                    if (s3->accel.multifunc_phase == 1)
                        s3->accel.multifunc_phase = 2;

                    switch (temp) {
                        case 0x0:
                            return s3->accel.multifunc[0x0] & 0xff;
                        case 0x1:
                            return s3->accel.multifunc[0x1] & 0xff;
                        case 0x2:
                            return s3->accel.multifunc[0x2] & 0xff;
                        case 0x3:
                            return s3->accel.multifunc[0x3] & 0xff;
                        case 0x4:
                            return s3->accel.multifunc[0x4] & 0xff;
                        case 0x5:
                            return s3->accel.multifunc[0xa] & 0xff;
                        case 0x6:
                            return s3->accel.multifunc[0xe] & 0xff;
                        case 0x7:
                            return s3->accel.cmd & 0xff;
                        case 0x8:
                            return s3->accel.subsys_cntl & 0xff;
                        case 0x9:
                            return s3->accel.setup_md & 0xff;
                        case 0xa:
                            return s3->accel.multifunc[0xd] & 0xff;

                        default:
                            break;
                    }
                } else {
                    temp = s3->accel.read_sel_reg & 7;
                    switch (temp) {
                        case 0x0:
                            return s3->accel.multifunc[0x0] & 0xff;
                        case 0x1:
                            return s3->accel.multifunc[0x1] & 0xff;
                        case 0x2:
                            return s3->accel.multifunc[0x2] & 0xff;
                        case 0x3:
                            return s3->accel.multifunc[0x3] & 0xff;
                        case 0x4:
                            return s3->accel.multifunc[0x4] & 0xff;
                        case 0x5:
                            return s3->accel.multifunc[0xa] & 0xff;
                        case 0x6:
                            return s3->accel.multifunc[0xe] & 0xff;
                        case 0x7:
                            return s3->accel.cmd & 0xff;

                        default:
                            break;
                    }
                }
                return 0xff;
            }
            break;
        case 0xbd49:
        case 0xbee9:
            /* READ_SEL 5 returns PIX_CNTL with its write index A in bits 15-12. */
            if (s3->chip >= S3_86C928) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                if (s3->chip >= S3_VISION964) {
                    temp = s3->accel.read_sel_reg & 0xf;
                    s3->accel.read_sel_reg = (s3->accel.read_sel_reg + 1) & 0xf;
                    switch (temp) {
                        case 0x0:
                            return s3->accel.multifunc[0x0] >> 8;
                        case 0x1:
                            return s3->accel.multifunc[0x1] >> 8;
                        case 0x2:
                            return s3->accel.multifunc[0x2] >> 8;
                        case 0x3:
                            return s3->accel.multifunc[0x3] >> 8;
                        case 0x4:
                            return s3->accel.multifunc[0x4] >> 8;
                        case 0x5:
                            return 0xa0 | ((s3->accel.multifunc[0xa] >> 8) & 0x0f);
                        case 0x6:
                            return s3->accel.multifunc[0xe] >> 8;
                        case 0x7:
                            return (s3->accel.cmd >> 8) & ~0xf0;
                        case 0x8:
                            return (s3->accel.subsys_cntl >> 8) & ~0xe0;
                        case 0x9:
                            return s3->accel.setup_md >> 8;
                        case 0xa:
                            return s3->accel.multifunc[0xd] >> 8;

                        default:
                            break;
                    }
                } else {
                    static const uint8_t indices[] = { 0, 1, 2, 3, 4, 0xa, 0xe };

                    temp = s3->accel.read_sel_reg & 7;
                    s3->accel.read_sel_reg = (s3->accel.read_sel_reg + 1) & 7;
                    /* The 86C928 clears bits 15-13 of CMD, leaving bit 12 intact. */
                    if (temp == 7)
                        return (s3->accel.cmd >> 8) & ((s3->chip == S3_86C928) ? 0x1f : 0x0f);

                    const uint8_t index = indices[temp];
                    temp2 = s3->accel.multifunc[index] >> 8;
                    if (s3->card_type == S3_PC9801_85 || index == 0xa)
                        return (index << 4) | (temp2 & 0x0f);
                    return temp2;
                }
                return 0xff;
            }
            break;

        case 0xd148:
        case 0xd2e8:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            return s3->accel.ropmix & 0xff;

        case 0xd149:
        case 0xd2e9:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            return s3->accel.ropmix >> 8;

        case 0xe548:
        case 0xe6e8:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            if (s3->bpp == 3) {
                if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                    temp2 = s3->accel.pat_bg_color >> 16;
                else
                    temp2 = s3->accel.pat_bg_color & 0xff;
            } else
                temp2 = s3->accel.pat_bg_color & 0xff;

            return temp2;

        case 0xe549:
        case 0xe6e9:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            if (s3->bpp == 3) {
                if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                    temp2 = s3->accel.pat_bg_color >> 24;
                else
                    temp2 = s3->accel.pat_bg_color >> 8;

                if (!(s3->accel.multifunc[0xe] & 0x200))
                    s3->accel.multifunc[0xe] ^= 0x10;
            } else
                temp2 = s3->accel.pat_bg_color >> 8;

            if (!(s3->accel.multifunc[0xe] & 0x200))
                s3->accel.multifunc[0xe] ^= 0x10;

            return temp2;

        case 0xe54a:
        case 0xe6ea:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            if (s3->accel.multifunc[0xe] & 0x200)
                temp2 = s3->accel.pat_bg_color >> 16;
            else if (s3->bpp == 3) {
                if (s3->accel.multifunc[0xe] & 0x10)
                    temp2 = s3->accel.pat_bg_color & 0xff;
                else
                    temp2 = s3->accel.pat_bg_color >> 16;
            }
            return temp2;

        case 0xe54b:
        case 0xe6eb:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            if (s3->accel.multifunc[0xe] & 0x200)
                temp2 = s3->accel.pat_bg_color >> 24;
            else if (s3->bpp == 3) {
                if (s3->accel.multifunc[0xe] & 0x10)
                    temp2 = s3->accel.pat_bg_color >> 8;
                else
                    temp2 = s3->accel.pat_bg_color >> 24;

                s3->accel.multifunc[0xe] ^= 0x10;
            }
            return temp2;

        case 0xe948:
        case 0xeae8:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);
            return s3->accel.pat_y & 0xff;

        case 0xe949:
        case 0xeae9:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);
            return s3->accel.pat_y >> 8;

        case 0xe94a:
        case 0xeaea:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);
            return s3->accel.pat_x & 0xff;

        case 0xe94b:
        case 0xeaeb:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);
            return s3->accel.pat_x >> 8;

        case 0xed48:
        case 0xeee8:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            if (s3->bpp == 3) {
                if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                    temp2 = s3->accel.pat_fg_color >> 16;
                else
                    temp2 = s3->accel.pat_fg_color & 0xff;
            } else
                temp2 = s3->accel.pat_fg_color & 0xff;

            return temp2;

        case 0xed49:
        case 0xeee9:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            if (s3->bpp == 3) {
                if ((s3->accel.multifunc[0xe] & 0x10) && !(s3->accel.multifunc[0xe] & 0x200))
                    temp2 = s3->accel.pat_fg_color >> 24;
                else
                    temp2 = s3->accel.pat_fg_color >> 8;

                if (!(s3->accel.multifunc[0xe] & 0x200))
                    s3->accel.multifunc[0xe] ^= 0x10;
            } else
                temp2 = s3->accel.pat_fg_color >> 8;

            if (!(s3->accel.multifunc[0xe] & 0x200))
                s3->accel.multifunc[0xe] ^= 0x10;

            return temp2;

        case 0xed4a:
        case 0xeeea:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            if (s3->accel.multifunc[0xe] & 0x200)
                temp2 = s3->accel.pat_fg_color >> 16;
            else if (s3->bpp == 3) {
                if (s3->accel.multifunc[0xe] & 0x10)
                    temp2 = s3->accel.pat_fg_color & 0xff;
                else
                    temp2 = s3->accel.pat_fg_color >> 16;
            }
            return temp2;

        case 0xed4b:
        case 0xeeeb:
            if (s3_enable_fifo(s3))
                s3_wait_fifo_idle(s3);

            if (s3->accel.multifunc[0xe] & 0x200)
                temp2 = s3->accel.pat_fg_color >> 24;
            else if (s3->bpp == 3) {
                if (s3->accel.multifunc[0xe] & 0x10)
                    temp2 = s3->accel.pat_fg_color >> 8;
                else
                    temp2 = s3->accel.pat_fg_color >> 24;

                s3->accel.multifunc[0xe] ^= 0x10;
            }
            return temp2;

        case 0xe148:
        case 0xe2e8:
            if (!s3_cpu_dest(s3))
                break;
            READ_PIXTRANS_BYTE_IO(0);
            if (s3->accel.cmd & 0x100) {
                switch (s3->accel.cmd & 0x600) {
                    case 0x000:
                        if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                            if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40))
                                s3->accel_start(8, 1, s3->accel.pix_trans[0], 0, s3);
                            else
                                s3->accel_start(1, 1, 0xffffffff, s3->accel.pix_trans[0], s3);
                        } else
                            s3->accel_start(1, 1, 0xffffffff, s3->accel.pix_trans[0], s3);
                        break;
                    case 0x200:
                        if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                            if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40))
                                s3->accel_start(16, 1, s3->accel.pix_trans[0], 0, s3);
                            else
                                s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[0], s3);
                        } else
                            s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[0], s3);
                        break;

                    default:
                        break;
                }
            }
            return s3->accel.pix_trans[0];

        case 0xe149:
        case 0xe2e9:
            if (!s3_cpu_dest(s3))
                break;
            READ_PIXTRANS_BYTE_IO(1);
            if (s3->accel.cmd & 0x100) {
                switch (s3->accel.cmd & 0x600) {
                    case 0x000:
                        if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                            if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40))
                                s3->accel_start(8, 1, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8), 0, s3);
                            else
                                s3->accel_start(1, 1, 0xffffffff, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8), s3);
                        } else
                            s3->accel_start(1, 1, 0xffffffff, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8), s3);
                        break;
                    case 0x200:
                        if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                            if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                                if (s3->accel.cmd & 0x1000)
                                    s3->accel_start(16, 1, s3->accel.pix_trans[1] | (s3->accel.pix_trans[0] << 8), 0, s3);
                                else
                                    s3->accel_start(16, 1, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8), 0, s3);
                            } else {
                                if (s3->accel.cmd & 0x1000)
                                    s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[1] | (s3->accel.pix_trans[0] << 8), s3);
                                else
                                    s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8), s3);
                            }
                        } else {
                            if (s3->accel.cmd & 0x1000)
                                s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[1] | (s3->accel.pix_trans[0] << 8), s3);
                            else
                                s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8), s3);
                        }
                        break;

                    default:
                        break;
                }
            }
            return s3->accel.pix_trans[1];

        case 0xe14a:
        case 0xe2ea:
            if (!s3_cpu_dest(s3))
                break;
            READ_PIXTRANS_BYTE_IO(2);
            return s3->accel.pix_trans[2];

        case 0xe14b:
        case 0xe2eb:
            if (!s3_cpu_dest(s3))
                break;
            READ_PIXTRANS_BYTE_IO(3);
            if (s3->accel.cmd & 0x100) {
                switch (s3->accel.cmd & 0x600) {
                    case 0x000:
                        if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                            if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40))
                                s3->accel_start(8, 1, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8) | (s3->accel.pix_trans[2] << 16) | (s3->accel.pix_trans[3] << 24), 0, s3);
                            else
                                s3->accel_start(1, 1, 0xffffffff, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8) | (s3->accel.pix_trans[2] << 16) | (s3->accel.pix_trans[3] << 24), s3);
                        } else
                            s3->accel_start(1, 1, 0xffffffff, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8) | (s3->accel.pix_trans[2] << 16) | (s3->accel.pix_trans[3] << 24), s3);
                        break;
                    case 0x200:
                        if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                            if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                                if (s3->accel.cmd & 0x1000)
                                    s3->accel_start(16, 1, s3->accel.pix_trans[3] | (s3->accel.pix_trans[2] << 8) | (s3->accel.pix_trans[1] << 16) | (s3->accel.pix_trans[0] << 24), 0, s3);
                                else
                                    s3->accel_start(16, 1, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8) | (s3->accel.pix_trans[2] << 16) | (s3->accel.pix_trans[3] << 24), 0, s3);
                            } else {
                                if (s3->accel.cmd & 0x1000)
                                    s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[3] | (s3->accel.pix_trans[2] << 8) | (s3->accel.pix_trans[1] << 16) | (s3->accel.pix_trans[0] << 24), s3);
                                else
                                    s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8) | (s3->accel.pix_trans[2] << 16) | (s3->accel.pix_trans[3] << 24), s3);
                            }
                        } else {
                            if (s3->accel.cmd & 0x1000)
                                s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[3] | (s3->accel.pix_trans[2] << 8) | (s3->accel.pix_trans[1] << 16) | (s3->accel.pix_trans[0] << 24), s3);
                            else
                                s3->accel_start(2, 1, 0xffffffff, s3->accel.pix_trans[0] | (s3->accel.pix_trans[1] << 8) | (s3->accel.pix_trans[2] << 16) | (s3->accel.pix_trans[3] << 24), s3);
                        }
                        break;

                    default:
                        break;
                }
            }
            return s3->accel.pix_trans[3];

        default:
            break;
    }

    return 0xff;
}

static uint16_t
s3_accel_in_w(uint16_t port, void *priv)
{
    s3_t           *s3     = (s3_t *) priv;
    svga_t         *svga   = &s3->svga;
    uint16_t        temp   = 0x0000;
    const uint8_t  *vram   = svga->vram;
    int port_pixtrans = ((port != 0x9ae8) && (port != 0x9948) && (port != 0x9ee8) && (port != 0x9d48));
    int x_mul = s3->bpp + 1;

    s3_log("%04X:%08X: INW=%04x, 8514/A functions=%x.\n", CS, cpu_state.pc, port, s3->enable_8514);

    if (!s3->enable_8514)
        return 0xffff;

    if (port_pixtrans) {
        if (s3_cpu_dest(s3)) {
            READ_PIXTRANS_WORD

            s3_log("PIXTRANS WORD READ=%04x.\n", s3->accel.cmd);
            switch (s3->accel.cmd & 0x600) {
                case 0x000:
                    if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                        if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                            if (s3->accel.cmd & 0x1000)
                                temp = (temp >> 8) | (temp << 8);

                            s3->accel_start(8, 1, temp | (temp << 16), 0, s3);
                        } else
                            s3->accel_start(1, 1, 0xffffffff, temp | (temp << 16), s3);
                    } else
                        s3->accel_start(1, 1, 0xffffffff, temp | (temp << 16), s3);
                    break;
                case 0x200:
                    if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                        if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                            if (s3->accel.cmd & 0x1000)
                                temp = (temp >> 8) | (temp << 8);

                            s3->accel_start(16, 1, temp | (temp << 16), 0, s3);
                        } else
                            s3->accel_start(2, 1, 0xffffffff, temp | (temp << 16), s3);
                    } else
                        s3->accel_start(2, 1, 0xffffffff, temp | (temp << 16), s3);
                    break;

                default:
                    break;
            }
        }
    } else {
        temp = s3_accel_in(port, s3);
        temp |= (s3_accel_in(port + 1, s3) << 8);
    }

    return temp;
}

static uint32_t
s3_accel_in_l(UNUSED(uint16_t port), void *priv)
{
    s3_t           *s3     = (s3_t *) priv;
    svga_t         *svga   = &s3->svga;
    uint32_t        temp   = 0x00000000;
    const uint8_t  *vram   = svga->vram;
    int             x_mul  = s3->bpp + 1;

    if (!s3->enable_8514)
        return 0xffffffff;

    if (s3_cpu_dest(s3)) {
        READ_PIXTRANS_LONG

        s3_log("PIXTRANS LONG READ=%04x.\n", s3->accel.cmd);
        switch (s3->accel.cmd & 0x600) {
            case 0x000:
                if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                    if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                        if (s3->accel.cmd & 0x1000)
                            temp = ((temp & 0xff00ff00) >> 8) | ((temp & 0x00ff00ff) << 8);
                        s3->accel_start(8, 1, temp, 0, s3);
                        s3->accel_start(8, 1, temp >> 16, 0, s3);
                    } else {
                        s3->accel_start(1, 1, 0xffffffff, temp, s3);
                        s3->accel_start(1, 1, 0xffffffff, temp >> 16, s3);
                    }
                } else {
                    s3->accel_start(1, 1, 0xffffffff, temp, s3);
                    s3->accel_start(1, 1, 0xffffffff, temp >> 16, s3);
                }
                break;
            case 0x200:
                if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                    if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                        if (s3->accel.cmd & 0x1000)
                            temp = ((temp & 0xff00ff00) >> 8) | ((temp & 0x00ff00ff) << 8);
                        s3->accel_start(16, 1, temp, 0, s3);
                        s3->accel_start(16, 1, temp >> 16, 0, s3);
                    } else {
                        s3->accel_start(2, 1, 0xffffffff, temp, s3);
                        s3->accel_start(2, 1, 0xffffffff, temp >> 16, s3);
                    }
                } else {
                    s3->accel_start(2, 1, 0xffffffff, temp, s3);
                    s3->accel_start(2, 1, 0xffffffff, temp >> 16, s3);
                }
                break;

            default:
                break;
        }
    }

    return temp;
}

static void
s3_accel_write(uint32_t addr, uint8_t val, void *priv)
{
    s3_t         * s3        = (s3_t *) priv;
    const svga_t * svga      = &s3->svga;
    const uint32_t addr_mask = (svga->crtc[0x53] & 0x08) ? 0x1ffff : 0xffff;
    const uint32_t reg       = addr & (addr_mask - 3);

    if (s3_lpb_mmio(s3, reg)) {
        const unsigned shift = (addr & 3) * 8;
        s3_lpb_write(s3, reg, (uint32_t) val << shift, 0xffu << shift);
        return;
    }

    s3_log("%04X:%08X: WRITEB, 8514/A functions=%x.\n", CS, cpu_state.pc, s3->enable_8514);

    if ((addr & addr_mask) == 0xff20) {
        if (s3->chip >= S3_TRIO64V)
            s3_serialport_ddc_write(s3, &s3->serialport, val);
        return;
    }

    if (!s3->enable_8514)
        return;

    if (s3_enable_fifo(s3)) {
        if ((addr & addr_mask) < 0x8000) {
            s3_queue(s3, addr & addr_mask, val, FIFO_WRITE_BYTE);
        } else {
            switch (addr & addr_mask) {
                case 0x83b0 ... 0x83df:
                    s3_out(addr & 0x3ff, val, s3);
                    break;
                case 0x8504:
                    s3->subsys_stat &= ~val;
                    s3_update_irqs(s3);
                    break;
                case 0x8505:
                    s3->subsys_cntl = val;
                    if ((val & 0xc0) == 0x80) /* bits 15-14 = 10b: graphics engine reset */
                        s3_ge_reset(s3);
                    s3_update_irqs(s3);
                    break;
                case 0x850c:
                    s3->accel.advfunc_cntl = val;
                    s3_updatemapping(s3);
                    break;
                default:
                    s3_queue(s3, addr & addr_mask, val, FIFO_WRITE_BYTE);
                    break;
            }
        }
    } else
        s3_accel_write_fifo(s3, addr & 0xffff, val);
}

static void
s3_accel_write_w(uint32_t addr, uint16_t val, void *priv)
{
    s3_t *         s3        = (s3_t *) priv;
    const svga_t * svga      = &s3->svga;
    const uint32_t addr_mask = (svga->crtc[0x53] & 0x08) ? 0x1ffff : 0xffff;
    const uint32_t reg       = addr & (addr_mask - 3);

    if (s3_lpb_mmio(s3, reg)) {
        const unsigned shift = (addr & 2) * 8;
        s3_lpb_write(s3, reg, (uint32_t) val << shift, 0xffffu << shift);
        return;
    }

    if ((addr & (addr_mask - 1)) == 0xff20) {
        if (s3->chip >= S3_TRIO64V)
            s3_accel_write(addr, val, s3);
        return;
    }

    s3_log("%04X:%08X: WRITEW, 8514/A functions=%x.\n", CS, cpu_state.pc, s3->enable_8514);

    if (!s3->enable_8514)
        return;

    if (s3_enable_fifo(s3)) {
        if ((addr & (addr_mask - 1)) < 0x8000) {
            s3_queue(s3, addr & addr_mask, val, FIFO_WRITE_WORD);
        } else {
            switch (addr & (addr_mask - 1)) {
                case 0x83c8:
                case 0x83ca:
                case 0x83d4:
                case 0x8504:
                    s3_accel_write(addr, val, s3);
                    s3_accel_write(addr + 1, val >> 8, s3);
                    break;
                default:
                    s3_log("FIFOWORD Write=%04x, val=%04x.\n", addr & (addr_mask - 1), val);
                    s3_queue(s3, addr & addr_mask, val, FIFO_WRITE_WORD);
                    break;
            }
        }
    } else
        s3_accel_write_fifo_w(s3, addr & 0xffff, val);
}

static void
s3_accel_write_l(uint32_t addr, uint32_t val, void *priv)
{
    s3_t *         s3        = (s3_t *) priv;
    svga_t *       svga      = &s3->svga;
    const uint32_t addr_mask = (svga->crtc[0x53] & 0x08) ? 0x1ffff : 0xffff;
    const uint32_t reg       = addr & (addr_mask - 3);

    if (s3_lpb_mmio(s3, reg)) {
        s3_lpb_write(s3, reg, val, 0xffffffff);
        return;
    }

    if ((addr & (addr_mask - 3)) == 0xff20) {
        if (s3->chip >= S3_TRIO64V)
            s3_accel_write(addr, val, s3);
        return;
    }

    s3_log("%04X:%08X: WRITEL, 8514/A functions=%x.\n", CS, cpu_state.pc, s3->enable_8514);

    if (!s3->enable_8514)
        return;

    if (s3_enable_fifo(s3)) {
        if ((addr & (addr_mask - 3)) < 0x8000) {
            s3_queue(s3, addr & addr_mask, val, FIFO_WRITE_DWORD);
        } else {
            switch (addr & (addr_mask - 3)) {
                case 0x8180:
                    s3->streams.pri_ctrl = val;
                    svga_recalctimings(svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;;
                    break;
                case 0x8184:
                    s3->streams.chroma_ctrl = val;
                    break;
                case 0x8190:
                    s3->streams.sec_ctrl = val;
                    s3->streams.dda_horiz_accumulator = (int32_t) (val & 0xfff);
                    if (val & 0x800)
                        s3->streams.dda_horiz_accumulator |= ~0xfff;

                    s3->streams.sdif = (int32_t) ((val >> 24) & 7);
                    break;
                case 0x8194:
                    s3->streams.chroma_upper_bound = val;
                    break;
                case 0x8198:
                    s3->streams.sec_filter = val;
                    s3->streams.k1_horiz_scale = (int32_t) (val & 0x7ff);
                    if (val & 0x400)
                        s3->streams.k1_horiz_scale |= ~0x7ff;

                    s3->streams.k2_horiz_scale = (int32_t) ((val >> 16) & 0x7ff);
                    if ((val >> 16) & 0x400)
                        s3->streams.k2_horiz_scale |= ~0x7ff;

                    svga_recalctimings(svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x81a0:
                    s3->streams.blend_ctrl = val;
                    svga_recalctimings(svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x81c0:
                    s3->streams.pri_fb0 = val & 0x3fffff;
                    svga_recalctimings(svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x81c4:
                    s3->streams.pri_fb1 = val & 0x3fffff;
                    svga_recalctimings(svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x81c8:
                    s3->streams.pri_stride = val & 0xfff;
                    svga_recalctimings(svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x81cc:
                    if (s3->mx2) {
                        s3->lpb.pending_buffer = 0;
                        if (val & 0x20) {
                            s3->lpb.pending_buffer = 1 + ((val >> 4) & 1);
                            val = (val & ~0x10) | (s3->streams.buffer_ctrl & 0x10);
                        }
                    }
                    s3->streams.buffer_ctrl = val;
                    svga_recalctimings(svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x81d0:
                    s3->streams.sec_fb0 = val;
                    svga_recalctimings(svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x81d4:
                    s3->streams.sec_fb1 = val;
                    svga_recalctimings(svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x81d8:
                    s3->streams.sec_stride = val;
                    svga_recalctimings(svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x81dc:
                    s3->streams.overlay_ctrl = val;
                    break;
                case 0x81e0:
                    s3->streams.k1_vert_scale = (int32_t) (val & 0x7ff);
                    if (val & 0x400)
                        s3->streams.k1_vert_scale |= ~0x7ff;
                    break;
                case 0x81e4:
                    s3->streams.k2_vert_scale = (int32_t) (val & 0x7ff);
                    if (val & 0x400)
                        s3->streams.k2_vert_scale |= ~0x7ff;
                    break;
                case 0x81e8:
                    s3->streams.dda_vert_accumulator = (int32_t) (val & 0xfff);
                    if (val & 0x800)
                        s3->streams.dda_vert_accumulator |= ~0xfff;

                    svga_recalctimings(svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x81ec:
                    s3->streams.fifo_ctrl = val;
                    break;
                case 0x81f0:
                    s3->streams.pri_start = val;
                    s3->streams.pri_x = (int32_t) ((val >> 16) & 0x7ff);
                    s3->streams.pri_y = (int32_t) (val & 0x7ff);
                    svga_recalctimings(svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x81f4:
                    s3->streams.pri_size = val;
                    s3->streams.pri_w = (int32_t) ((val >> 16) & 0x7ff);
                    s3->streams.pri_h = (int32_t) (val & 0x7ff);
                    svga_recalctimings(svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x81f8:
                    s3->streams.sec_start = val;
                    s3->streams.sec_x = (int32_t) ((val >> 16) & 0x7ff);
                    s3->streams.sec_y = (int32_t) (val & 0x7ff);
                    svga_recalctimings(svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;
                case 0x81fc:
                    s3->streams.sec_size = val;
                    s3->streams.sec_w = (int32_t) ((val >> 16) & 0x7ff);
                    s3->streams.sec_h = (int32_t) (val & 0x7ff);
                    svga_recalctimings(svga);
                    svga->fullchange = svga->monitor->mon_changeframecount;
                    break;

                case 0x8504:
                    s3->subsys_stat &= ~(val & 0xff);
                    s3->subsys_cntl = (val >> 8);
                    if ((val & 0xc000) == 0x8000) /* bits 15-14 = 10b: graphics engine reset */
                        s3_ge_reset(s3);
                    s3_update_irqs(s3);
                    break;

                case 0x850c:
                    s3->accel.advfunc_cntl = val & 0xff;
                    s3_updatemapping(s3);
                    break;

                default:
                    s3_log("FIFOLONG Write=%04x, val=%08x.\n", addr & (addr_mask - 3), val);
                    s3_queue(s3, addr & addr_mask, val, FIFO_WRITE_DWORD);
                    break;
            }
        }
    } else
        s3_accel_write_fifo_l(s3, addr & 0xffff, val);
}

static uint8_t
s3_accel_read(uint32_t addr, void *priv)
{
    s3_t   *s3   = (s3_t *) priv;
    svga_t *svga = &s3->svga;
    uint8_t temp = 0x00;
    const uint32_t addr_mask = (svga->crtc[0x53] & 0x08) ? 0x1ffff : 0xffff;
    int x_mul = s3->bpp + 1;
    const uint32_t reg = addr & (addr_mask - 3);

    if (s3_lpb_mmio(s3, reg))
        return s3_lpb_read(s3, reg) >> ((addr & 3) * 8);

    if (((addr & addr_mask) >= 0xff20) && ((addr & addr_mask) <= 0xff23)) {
        if (s3->chip >= S3_TRIO64V) {
            temp = s3_serialport_ddc_read(s3, s3->serialport);
            s3_log("DDC Serial Read IO port=%02x, ret=%02x.\n", addr, temp);
            return temp;
        }
        return 0xff;
    }

    if (!s3->enable_8514)
        return 0xff;

    if (svga->crtc[0x53] & 0x08) {
        if ((addr >= 0x08000) && (addr <= 0x0803f))
            return s3_pci_read(0, (uint8_t) (addr & 0xff), 1, s3);
        switch (addr & 0x1ffff) {
            case 0x83b0 ... 0x83df:
                return s3_in(addr & 0x3ff, s3);
            case 0x8504:
                return s3->subsys_stat;
            case 0x8505:
                return s3->subsys_cntl;
            case 0x18080 ... 0x1809f:
                /* Video Engine registers: ELSA's NT 4.0 driver polls the busy bit with a byte read of 1809Fh. */
                return s3_accel_read_l(addr & ~3, priv) >> ((addr & 3) * 8);
            default:
                return s3_accel_in(addr & 0xffff, priv);
        }
        return 0xff;
    } else {
        if (addr & 0x8000) {
            temp = s3_accel_in(addr & 0xffff, priv);
        } else if (s3_cpu_dest(s3)) {
            READ_PIXTRANS_BYTE_MM

            switch (s3->accel.cmd & 0x600) {
                case 0x000:
                    if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                        if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40))
                            s3->accel_start(8, 1, temp | (temp << 8) | (temp << 16) | (temp << 24), 0, s3);
                        else
                            s3->accel_start(1, 1, 0xffffffff, temp | (temp << 8) | (temp << 16) | (temp << 24), s3);
                    } else
                        s3->accel_start(1, 1, 0xffffffff, temp | (temp << 8) | (temp << 16) | (temp << 24), s3);
                    break;
                case 0x200:
                    if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                        if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40))
                            s3->accel_start(16, 1, temp | (temp << 8) | (temp << 16) | (temp << 24), 0, s3);
                        else
                            s3->accel_start(2, 1, 0xffffffff, temp | (temp << 8) | (temp << 16) | (temp << 24), s3);
                    } else
                        s3->accel_start(2, 1, 0xffffffff, temp | (temp << 8) | (temp << 16) | (temp << 24), s3);
                    break;

                default:
                    break;
            }
        }
    }

    return temp;
}

static uint16_t
s3_accel_read_w(uint32_t addr, void *priv)
{
    s3_t           *s3     = (s3_t *) priv;
    svga_t         *svga   = &s3->svga;
    uint16_t        temp   = 0x0000;
    const uint8_t  *vram   = svga->vram;
    int             x_mul  = s3->bpp + 1;
    const uint32_t  addr_mask = (svga->crtc[0x53] & 0x08) ? 0x1ffff : 0xffff;
    const uint32_t  reg       = addr & (addr_mask - 3);

    if (s3_lpb_mmio(s3, reg))
        return s3_lpb_read(s3, reg) >> ((addr & 2) * 8);

    if (((addr & (addr_mask - 1)) == 0xff20) || ((addr & (addr_mask - 1)) == 0xff22)) {
        temp = s3_accel_read(addr, priv) | s3_accel_read(addr + 1, priv) << 8;
        return temp;
    }

    if (!s3->enable_8514)
        return 0xffff;

    if (svga->crtc[0x53] & 0x08) {
        switch (addr & 0x1fffe) {
            case 0x811c:
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                return s3->accel.short_stroke;

            default:
                return s3_accel_read(addr, priv) | s3_accel_read(addr + 1, priv) << 8;
        }
        return 0xffff;
    } else {
        if (addr & 0x8000) {
            if (addr == 0x811c) {
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                temp = s3->accel.short_stroke;
            } else {
                temp = s3_accel_read((addr & 0xfffe), priv);
                temp |= s3_accel_read((addr & 0xfffe) + 1, priv) << 8;
            }
        } else if (s3_cpu_dest(s3)) {
            READ_PIXTRANS_WORD

            switch (s3->accel.cmd & 0x600) {
                case 0x000:
                    if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                        if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40))
                            s3->accel_start(8, 1, temp | (temp << 16), 0, s3);
                        else
                            s3->accel_start(1, 1, 0xffffffff, temp | (temp << 16), s3);
                    } else
                        s3->accel_start(1, 1, 0xffffffff, temp | (temp << 16), s3);
                    break;
                case 0x200:
                    if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                        if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40))
                            s3->accel_start(16, 1, temp | (temp << 16), 0, s3);
                        else
                            s3->accel_start(2, 1, 0xffffffff, temp | (temp << 16), s3);
                    } else
                        s3->accel_start(2, 1, 0xffffffff, temp | (temp << 16), s3);
                    break;

                default:
                    break;
            }
        }
    }

    return temp;
}

static uint32_t
s3_accel_read_l(uint32_t addr, void *priv)
{
    s3_t           *s3     = (s3_t *) priv;
    svga_t         *svga   = &s3->svga;
    uint32_t        temp   = 0x00000000;
    const uint8_t  *vram   = svga->vram;
    int             x_mul  = s3->bpp + 1;
    const uint32_t  addr_mask = (svga->crtc[0x53] & 0x08) ? 0x1ffff : 0xffff;
    const uint32_t  reg       = addr & (addr_mask - 3);

    if (s3_lpb_mmio(s3, reg))
        return s3_lpb_read(s3, reg);

    if (((addr & (addr_mask - 3)) == 0xff20)) {
        temp = s3_accel_read_w(addr, priv) | (s3_accel_read_w(addr + 2, priv) << 16);
        return temp;
    }

    if (!s3->enable_8514)
        return 0xffffffff;

    if ((svga->crtc[0x53] & 0x08) ||
        ((s3->chip >= S3_TRIO64V) && (svga->crtc[0x53] & 0x10) &&
         ((addr & 0xfffc) >= 0x8180) && ((addr & 0xfffc) <= 0x81fc))) {
        switch (addr & addr_mask & ~3u) {
            case 0x8180:
                temp = s3->streams.pri_ctrl;
                break;
            case 0x8184:
                temp = s3->streams.chroma_ctrl;
                break;
            case 0x8190:
                temp = s3->streams.sec_ctrl;
                break;
            case 0x8194:
                temp = s3->streams.chroma_upper_bound;
                break;
            case 0x8198:
                temp = s3->streams.sec_filter;
                break;
            case 0x81a0:
                temp = s3->streams.blend_ctrl;
                break;
            case 0x81c0:
                temp = s3->streams.pri_fb0;
                break;
            case 0x81c4:
                temp = s3->streams.pri_fb1;
                break;
            case 0x81c8:
                temp = s3->streams.pri_stride;
                break;
            case 0x81cc:
                temp = s3->streams.buffer_ctrl;
                break;
            case 0x81d0:
                temp = s3->streams.sec_fb0;
                break;
            case 0x81d4:
                temp = s3->streams.sec_fb1;
                break;
            case 0x81d8:
                temp = s3->streams.sec_stride;
                break;
            case 0x81dc:
                temp = s3->streams.overlay_ctrl;
                break;
            case 0x81e0:
                temp = s3->streams.k1_vert_scale & 0x7ff;
                break;
            case 0x81e4:
                temp = s3->streams.k2_vert_scale & 0x7ff;
                break;
            case 0x81e8:
                temp = s3->streams.dda_vert_accumulator & 0xfff;
                break;
            case 0x81ec:
                temp = s3->streams.fifo_ctrl;
                break;
            case 0x81f0:
                temp = s3->streams.pri_start;
                break;
            case 0x81f4:
                temp = s3->streams.pri_size;
                break;
            case 0x81f8:
                temp = s3->streams.sec_start;
                break;
            case 0x81fc:
                temp = s3->streams.sec_size;
                break;

            case 0x18080:
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);

                temp = 0;
                break;
            case 0x18088:
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                temp = s3->videoengine.cntl;
                if (s3->bpp == 1) { /*The actual bpp is decided by the guest when idf is the same as odf*/
                    if (s3->videoengine.idf == 0 && s3->videoengine.odf == 0) {
                        if (svga->bpp == 15)
                            temp |= 0x600000;
                        else
                            temp |= 0x700000;
                    }
                } else if (s3->bpp > 1) {
                    if (s3->videoengine.idf == 0 && s3->videoengine.odf == 0)
                        temp |= 0x300000;
                }
                break;
            case 0x1808c:
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                temp = s3->videoengine.stretch_filt_const;
                break;
            case 0x18090:
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                temp = s3->videoengine.src_dst_step;
                break;
            case 0x18094:
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                temp = s3->videoengine.crop;
                break;
            case 0x18098:
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                temp = s3->videoengine.src_base;
                break;
            case 0x1809c:
                if (s3_enable_fifo(s3))
                    s3_wait_fifo_idle(s3);
                temp = s3->videoengine.dest_base;
                if (s3->videoengine.busy) {
                    temp |= (1 << 31);
                } else {
                    temp &= ~(1 << 31);
                }
                break;

            default:
                temp = s3_accel_read_w(addr, priv) | (s3_accel_read_w(addr + 2, priv) << 16);
                break;
        }
    } else {
        if (addr & 0x8000) {
            temp = s3_accel_read((addr & 0xfffc), priv);
            temp |= s3_accel_read((addr & 0xfffc) + 1, priv) << 8;
            temp |= s3_accel_read((addr & 0xfffc) + 2, priv) << 16;
            temp |= s3_accel_read((addr & 0xfffc) + 3, priv) << 24;
        } else if (s3_cpu_dest(s3)) {
            READ_PIXTRANS_LONG

            switch (s3->accel.cmd & 0x600) {
                case 0x000:
                    if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                        if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                            s3->accel_start(8, 1, temp, 0, s3);
                            s3->accel_start(8, 1, temp >> 16, 0, s3);
                        } else {
                            s3->accel_start(1, 1, 0xffffffff, temp, s3);
                            s3->accel_start(1, 1, 0xffffffff, temp >> 16, s3);
                        }
                    } else {
                        s3->accel_start(1, 1, 0xffffffff, temp, s3);
                        s3->accel_start(1, 1, 0xffffffff, temp >> 16, s3);
                    }
                    break;
                case 0x200:
                    if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 2)) {
                        if (((s3->accel.frgd_mix & 0x60) != 0x40) || ((s3->accel.bkgd_mix & 0x60) != 0x40)) {
                            s3->accel_start(16, 1, temp, 0, s3);
                            s3->accel_start(16, 1, temp >> 16, 0, s3);
                        } else {
                            s3->accel_start(2, 1, 0xffffffff, temp, s3);
                            s3->accel_start(2, 1, 0xffffffff, temp >> 16, s3);
                        }
                    } else {
                        s3->accel_start(2, 1, 0xffffffff, temp, s3);
                        s3->accel_start(2, 1, 0xffffffff, temp >> 16, s3);
                    }
                    break;

                default:
                    break;
            }
        }
    }

    return temp;
}

/* Polygon fills (Vision968 5.4.3.12/13): the chip steps each edge like a polyline segment (the
   Bresenham parameters the books give software for a line, the error term 1 lower if X goes right) and
   fills each row from the last pixel the left edge draws on it to the last pixel the right edge draws on
   it, if that is further right. A command fills down to the first end point either edge reaches,
   without its row; software then gives that edge its next end point. Measured on a real Vision968. */
static void
polygon_edge_start(s3_t *s3, int e, int x1, int y1, int x2, int y2)
{
    int adx = ABS(x2 - x1);
    int ady = ABS(y2 - y1);

    s3->accel.poly_edge[e].x     = x1;
    s3->accel.poly_edge[e].y     = y1;
    s3->accel.poly_edge[e].dia   = 2 * (MIN(adx, ady) - MAX(adx, ady));
    s3->accel.poly_edge[e].ax    = 2 * MIN(adx, ady);
    s3->accel.poly_edge[e].sx    = (x2 < x1) ? -1 : 1;
    s3->accel.poly_edge[e].ymaj  = (ady > adx);
    s3->accel.poly_edge[e].err   = 2 * MIN(adx, ady) - MAX(adx, ady) - (x2 > x1);
    s3->accel.poly_edge[e].left  = MAX(adx, ady);
    s3->accel.poly_edge[e].end_x = x2;
    s3->accel.poly_edge[e].end_y = y2;
}

/* The X of the last pixel edge `e` draws on its current row; leaves the edge on that pixel. */
static int
polygon_edge_row_end(s3_t *s3, int e)
{
    if (!s3->accel.poly_edge[e].ymaj) {
        while (s3->accel.poly_edge[e].left && (s3->accel.poly_edge[e].err < 0)) {
            s3->accel.poly_edge[e].x += s3->accel.poly_edge[e].sx;
            s3->accel.poly_edge[e].err += s3->accel.poly_edge[e].ax;
            s3->accel.poly_edge[e].left--;
        }
    }
    return s3->accel.poly_edge[e].x;
}

/* Step edge `e` to its first pixel on the next row. */
static void
polygon_edge_down(s3_t *s3, int e)
{
    if (!s3->accel.poly_edge[e].left)
        return;

    s3->accel.poly_edge[e].y++;
    if (s3->accel.poly_edge[e].ymaj) {
        if (s3->accel.poly_edge[e].err >= 0) {
            s3->accel.poly_edge[e].x += s3->accel.poly_edge[e].sx;
            s3->accel.poly_edge[e].err += s3->accel.poly_edge[e].dia;
        } else
            s3->accel.poly_edge[e].err += s3->accel.poly_edge[e].ax;
    } else {
        s3->accel.poly_edge[e].x += s3->accel.poly_edge[e].sx;
        s3->accel.poly_edge[e].err += s3->accel.poly_edge[e].dia;
    }
    s3->accel.poly_edge[e].left--;
}

/* An edge whose end point was written since the last command starts there from its start point
   (CUR_X/CUR_Y or CUR_X2/CUR_Y2, or the end point the edge reached last). */
static void
polygon_setup(s3_t *s3)
{
    if (s3->accel.point_1_updated) {
        polygon_edge_start(s3, 0, s3->accel.poly_cx >> 20, s3->accel.poly_cy,
                           s3->accel.destx_distp & 0xfff, s3->accel.desty_axstp & 0xfff);
        s3->accel.point_1_updated = 0;
    }
    if (s3->accel.point_2_updated) {
        polygon_edge_start(s3, 1, s3->accel.poly_cx2 >> 20, s3->accel.poly_cy2,
                           s3->accel.x2 & 0xfff, s3->accel.desty_axstp2 & 0xfff);
        s3->accel.point_2_updated = 0;
    }
    s3->accel.poly_trapezoid = 0;
}

/* A 4-point trapezoid (Vision868/968 5.4.3.14) is filled like one polygon step whose edges start at
   CUR_X/CUR_Y and CUR_X2 and end at DESTX/DESTY and DESTX2, both on CUR_Y's and DESTY's lines (a
   real Vision968 ignores CUR_Y2 and DESTY2), in either order. */
static void
trapezoid_setup(s3_t *s3)
{
    polygon_edge_start(s3, 0, s3->accel.poly_cx >> 20, s3->accel.poly_cy,
                       s3->accel.destx_distp & 0xfff, s3->accel.desty_axstp & 0xfff);
    polygon_edge_start(s3, 1, s3->accel.poly_cx2 >> 20, s3->accel.poly_cy,
                       s3->accel.x2 & 0xfff, s3->accel.desty_axstp & 0xfff);
    s3->accel.point_1_updated = 0;
    s3->accel.point_2_updated = 0;
    s3->accel.poly_trapezoid  = 1;
}

/* A Bresenham parameter trapezoid (Vision868/968 5.4.3.16) takes each edge as the programmer gives it:
   start (CUR_X/CUR_Y, CUR_X2/CUR_Y2), MAJ_AXIS_PCNT(2) steps, DESTX_DIASTP(2) and DESTY_AXSTP(2) as the
   diagonal and axial steps, ERR_TERM(2) and the direction in bits 7-5 of CMD or CMD2, downward. An edge
   stops when its steps are used up; the fill covers the lines edge 1 reaches but the last one (real
   Vision968). */
static void
trapezoid_bres_edge(s3_t *s3, int e, int x, int y, int err, int dia, int ax, int maj, uint16_t dir)
{
    s3->accel.poly_edge[e].x     = x;
    s3->accel.poly_edge[e].y     = y;
    s3->accel.poly_edge[e].err   = err;
    s3->accel.poly_edge[e].dia   = dia;
    s3->accel.poly_edge[e].ax    = ax;
    s3->accel.poly_edge[e].sx    = (dir & 0x20) ? 1 : -1;
    s3->accel.poly_edge[e].ymaj  = !!(dir & 0x40);
    s3->accel.poly_edge[e].left  = maj & 0xfff;
    s3->accel.poly_edge[e].end_x = x;
    s3->accel.poly_edge[e].end_y = 0x7fffffff; /* polygon_row() stops on edge 1's steps instead */
}

static void
trapezoid_bres_setup(s3_t *s3)
{
    trapezoid_bres_edge(s3, 0, s3->accel.poly_cx >> 20, s3->accel.poly_cy, s3->accel.err_term,
                        s3->accel.destx_distp, s3->accel.desty_axstp, s3->accel.maj_axis_pcnt, s3->accel.cmd);
    trapezoid_bres_edge(s3, 1, s3->accel.poly_cx2 >> 20, s3->accel.poly_cy2, s3->accel.err_term2,
                        s3->accel.destx_distp2, s3->accel.desty_axstp2, s3->accel.maj_axis_pcnt2, s3->accel.cmd2);
    s3->accel.point_1_updated = 0;
    s3->accel.point_2_updated = 0;
    s3->accel.poly_trapezoid  = 2;
}

/* The next row of a polygon command: sets poly_cy, poly_x (left end) and *width (0: nothing on
   this row). Returns 0 once an edge has reached its end point's row. */
static int
polygon_row(s3_t *s3, int *width)
{
    int xl;
    int xr;

    if ((s3->accel.poly_edge[0].y >= s3->accel.poly_edge[0].end_y) || (s3->accel.poly_edge[1].y >= s3->accel.poly_edge[1].end_y))
        return 0;

    xl = polygon_edge_row_end(s3, 0);
    if ((s3->accel.poly_trapezoid == 2) && !s3->accel.poly_edge[0].left)
        return 0; /* the last line edge 1 reaches */
    xr = polygon_edge_row_end(s3, 1);
    if (s3->accel.poly_trapezoid && (xl > xr)) {
        int t = xl;

        xl = xr;
        xr = t;
    }
    s3->accel.poly_cy = s3->accel.poly_edge[0].y;
    s3->accel.poly_x  = xl;
    *width            = (xl < xr) ? (xr - xl + 1) : 0;
    return 1;
}

/* After a polygon command: the position registers follow the edges, and an edge that reached its
   end point starts its next segment there. */
static void
polygon_end(s3_t *s3)
{
    for (int e = 0; e < 2; e++) {
        if (s3->accel.poly_edge[e].y >= s3->accel.poly_edge[e].end_y) {
            if (e) {
                s3->accel.poly_cx2 = s3->accel.poly_edge[e].end_x << 20;
                s3->accel.poly_cy2 = s3->accel.poly_edge[e].end_y;
            } else {
                s3->accel.poly_cx = s3->accel.poly_edge[e].end_x << 20;
                s3->accel.poly_cy = s3->accel.poly_edge[e].end_y;
            }
        }
    }
    s3->accel.cur_x  = s3->accel.poly_edge[0].x & 0xfff;
    s3->accel.cur_y  = s3->accel.poly_edge[0].y & 0xfff;
    s3->accel.cur_x2 = s3->accel.poly_edge[1].x & 0xfff;
    s3->accel.cur_y2 = s3->accel.poly_edge[1].y & 0xfff;
}

#define READ(addr, dat)                                                 \
    if (s3->bpp == 0)                                                   \
        dat = s3_accel_read_pixel(s3, addr);                            \
    else if (s3->bpp == 1)                                              \
        dat = *(uint16_t *)&vram[(addr) & s3->vram_mask];               \
    else if (s3->bpp == 2)                                              \
        dat = (*(uint32_t *)&vram[(addr) & s3->vram_mask]) & 0xffffff;  \
    else                                                                \
        dat = *(uint32_t *)&vram[(addr) & s3->vram_mask];

#define MIX_READ                                                                                  \
    {                                                                                             \
        switch ((mix_dat & mix_mask) ? (s3->accel.frgd_mix & 0xf) : (s3->accel.bkgd_mix & 0xf)) { \
            case 0x0:                                                                             \
                dest_dat = ~dest_dat;                                                             \
                break;                                                                            \
            case 0x1:                                                                             \
                dest_dat = 0;                                                                     \
                break;                                                                            \
            case 0x2:                                                                             \
                dest_dat = ~0;                                                                    \
                break;                                                                            \
            case 0x3:                                                                             \
                break;                                                                            \
            case 0x4:                                                                             \
                dest_dat = ~src_dat;                                                              \
                break;                                                                            \
            case 0x5:                                                                             \
                dest_dat = src_dat ^ dest_dat;                                                    \
                break;                                                                            \
            case 0x6:                                                                             \
                dest_dat = ~(src_dat ^ dest_dat);                                                 \
                break;                                                                            \
            case 0x7:                                                                             \
                dest_dat = src_dat;                                                               \
                break;                                                                            \
            case 0x8:                                                                             \
                dest_dat = ~(src_dat & dest_dat);                                                 \
                break;                                                                            \
            case 0x9:                                                                             \
                dest_dat = ~src_dat | dest_dat;                                                   \
                break;                                                                            \
            case 0xa:                                                                             \
                dest_dat = src_dat | ~dest_dat;                                                   \
                break;                                                                            \
            case 0xb:                                                                             \
                dest_dat = src_dat | dest_dat;                                                    \
                break;                                                                            \
            case 0xc:                                                                             \
                dest_dat = src_dat & dest_dat;                                                    \
                break;                                                                            \
            case 0xd:                                                                             \
                dest_dat = src_dat & ~dest_dat;                                                   \
                break;                                                                            \
            case 0xe:                                                                             \
                dest_dat = ~src_dat & dest_dat;                                                   \
                break;                                                                            \
            case 0xf:                                                                             \
                dest_dat = ~(src_dat | dest_dat);                                                 \
                break;                                                                            \
        }                                                                                         \
    }

#define MIX                                                            \
    {                                                                  \
        MIX_READ                                                       \
        dest_dat = (dest_dat & wrt_mask) | (old_dest_dat & ~wrt_mask); \
    }

#define ROPMIX_READ(D, P, S)                       \
    {                                              \
        switch (rop) {                             \
            case 0x00:                             \
                out = 0;                           \
                break;                             \
            case 0x01:                             \
                out = ~(D | (P | S));              \
                break;                             \
            case 0x02:                             \
                out = D & ~(P | S);                \
                break;                             \
            case 0x03:                             \
                out = ~(P | S);                    \
                break;                             \
            case 0x04:                             \
                out = S & ~(D | P);                \
                break;                             \
            case 0x05:                             \
                out = ~(D | P);                    \
                break;                             \
            case 0x06:                             \
                out = ~(P | ~(D ^ S));             \
                break;                             \
            case 0x07:                             \
                out = ~(P | (D & S));              \
                break;                             \
            case 0x08:                             \
                out = S & (D & ~P);                \
                break;                             \
            case 0x09:                             \
                out = ~(P | (D ^ S));              \
                break;                             \
            case 0x0a:                             \
                out = D & ~P;                      \
                break;                             \
            case 0x0b:                             \
                out = ~(P | (S & ~D));             \
                break;                             \
            case 0x0c:                             \
                out = S & ~P;                      \
                break;                             \
            case 0x0d:                             \
                out = ~(P | (D & ~S));             \
                break;                             \
            case 0x0e:                             \
                out = ~(P | ~(D | S));             \
                break;                             \
            case 0x0f:                             \
                out = ~P;                          \
                break;                             \
            case 0x10:                             \
                out = P & ~(D | S);                \
                break;                             \
            case 0x11:                             \
                out = ~(D | S);                    \
                break;                             \
            case 0x12:                             \
                out = ~(S | ~(D ^ P));             \
                break;                             \
            case 0x13:                             \
                out = ~(S | (D & P));              \
                break;                             \
            case 0x14:                             \
                out = ~(D | ~(P ^ S));             \
                break;                             \
            case 0x15:                             \
                out = ~(D | (P & S));              \
                break;                             \
            case 0x16:                             \
                out = P ^ (S ^ (D & ~(P & S)));    \
                break;                             \
            case 0x17:                             \
                out = ~(S ^ ((S ^ P) & (D ^ S)));  \
                break;                             \
            case 0x18:                             \
                out = (S ^ P) & (P ^ D);           \
                break;                             \
            case 0x19:                             \
                out = ~(S ^ (D & ~(P & S)));       \
                break;                             \
            case 0x1a:                             \
                out = P ^ (D | (S & P));           \
                break;                             \
            case 0x1b:                             \
                out = ~(S ^ (D & (P ^ S)));        \
                break;                             \
            case 0x1c:                             \
                out = P ^ (S | (D & P));           \
                break;                             \
            case 0x1d:                             \
                out = ~(D ^ (S & (P ^ D)));        \
                break;                             \
            case 0x1e:                             \
                out = P ^ (D | S);                 \
                break;                             \
            case 0x1f:                             \
                out = ~(P & (D | S));              \
                break;                             \
            case 0x20:                             \
                out = D & (P & ~S);                \
                break;                             \
            case 0x21:                             \
                out = ~(S | (D ^ P));              \
                break;                             \
            case 0x22:                             \
                out = D & ~S;                      \
                break;                             \
            case 0x23:                             \
                out = ~(S | (P & ~D));             \
                break;                             \
            case 0x24:                             \
                out = (S ^ P) & (D ^ S);           \
                break;                             \
            case 0x25:                             \
                out = ~(P ^ (D & ~(S & P)));       \
                break;                             \
            case 0x26:                             \
                out = S ^ (D | (P & S));           \
                break;                             \
            case 0x27:                             \
                out = S ^ (D | ~(P ^ S));          \
                break;                             \
            case 0x28:                             \
                out = D & (P ^ S);                 \
                break;                             \
            case 0x29:                             \
                out = ~(P ^ (S ^ (D | (P & S))));  \
                break;                             \
            case 0x2a:                             \
                out = D & ~(P & S);                \
                break;                             \
            case 0x2b:                             \
                out = ~(S ^ ((S ^ P) & (P ^ D)));  \
                break;                             \
            case 0x2c:                             \
                out = S ^ (P & (D | S));           \
                break;                             \
            case 0x2d:                             \
                out = P ^ (S | ~D);                \
                break;                             \
            case 0x2e:                             \
                out = P ^ (S | (D ^ P));           \
                break;                             \
            case 0x2f:                             \
                out = ~(P & (S | ~D));             \
                break;                             \
            case 0x30:                             \
                out = P & ~S;                      \
                break;                             \
            case 0x31:                             \
                out = ~(S | (D & ~P));             \
                break;                             \
            case 0x32:                             \
                out = S ^ (D | (P | S));           \
                break;                             \
            case 0x33:                             \
                out = ~S;                          \
                break;                             \
            case 0x34:                             \
                out = S ^ (P | (D & S));           \
                break;                             \
            case 0x35:                             \
                out = S ^ (P | ~(D ^ S));          \
                break;                             \
            case 0x36:                             \
                out = S ^ (D | P);                 \
                break;                             \
            case 0x37:                             \
                out = ~(S & (D | P));              \
                break;                             \
            case 0x38:                             \
                out = P ^ (S & (D | P));           \
                break;                             \
            case 0x39:                             \
                out = S ^ (P | ~D);                \
                break;                             \
            case 0x3a:                             \
                out = S ^ (P | (D ^ S));           \
                break;                             \
            case 0x3b:                             \
                out = ~(S & (P | ~D));             \
                break;                             \
            case 0x3c:                             \
                out = P ^ S;                       \
                break;                             \
            case 0x3d:                             \
                out = S ^ (P | ~(D | S));          \
                break;                             \
            case 0x3e:                             \
                out = S ^ (P | (D & ~S));          \
                break;                             \
            case 0x3f:                             \
                out = ~(P & S);                    \
                break;                             \
            case 0x40:                             \
                out = P & (S & ~D);                \
                break;                             \
            case 0x41:                             \
                out = ~(D | (P ^ S));              \
                break;                             \
            case 0x42:                             \
                out = (S ^ D) & (P ^ D);           \
                break;                             \
            case 0x43:                             \
                out = ~(S ^ (P & ~(D & S)));       \
                break;                             \
            case 0x44:                             \
                out = S & ~D;                      \
                break;                             \
            case 0x45:                             \
                out = ~(D | (P & ~S));             \
                break;                             \
            case 0x46:                             \
                out = D ^ (S | (P & D));           \
                break;                             \
            case 0x47:                             \
                out = ~(P ^ (S & (D ^ P)));        \
                break;                             \
            case 0x48:                             \
                out = S & (D ^ P);                 \
                break;                             \
            case 0x49:                             \
                out = ~(P ^ (D ^ (S | (P & D))));  \
                break;                             \
            case 0x4a:                             \
                out = D ^ (P & (S | D));           \
                break;                             \
            case 0x4b:                             \
                out = P ^ (D | ~S);                \
                break;                             \
            case 0x4c:                             \
                out = S & ~(D & P);                \
                break;                             \
            case 0x4d:                             \
                out = ~(S ^ ((S ^ P) | (D ^ S)));  \
                break;                             \
            case 0x4e:                             \
                out = P ^ (D | (S ^ P));           \
                break;                             \
            case 0x4f:                             \
                out = ~(P & (D | ~S));             \
                break;                             \
            case 0x50:                             \
                out = P & ~D;                      \
                break;                             \
            case 0x51:                             \
                out = ~(D | (S & ~P));             \
                break;                             \
            case 0x52:                             \
                out = D ^ (P | (S & D));           \
                break;                             \
            case 0x53:                             \
                out = ~(S ^ (P & (D ^ S)));        \
                break;                             \
            case 0x54:                             \
                out = ~(D | ~(P | S));             \
                break;                             \
            case 0x55:                             \
                out = ~D;                          \
                break;                             \
            case 0x56:                             \
                out = D ^ (P | S);                 \
                break;                             \
            case 0x57:                             \
                out = ~(D & (P | S));              \
                break;                             \
            case 0x58:                             \
                out = P ^ (D & (S | P));           \
                break;                             \
            case 0x59:                             \
                out = D ^ (P | ~S);                \
                break;                             \
            case 0x5a:                             \
                out = D ^ P;                       \
                break;                             \
            case 0x5b:                             \
                out = D ^ (P | ~(S | D));          \
                break;                             \
            case 0x5c:                             \
                out = D ^ (P | (S ^ D));           \
                break;                             \
            case 0x5d:                             \
                out = ~(D & (P | ~S));             \
                break;                             \
            case 0x5e:                             \
                out = D ^ (P | (S & ~D));          \
                break;                             \
            case 0x5f:                             \
                out = ~(D & P);                    \
                break;                             \
            case 0x60:                             \
                out = P & (D ^ S);                 \
                break;                             \
            case 0x61:                             \
                out = ~(D ^ (S ^ (P | (D & S))));  \
                break;                             \
            case 0x62:                             \
                out = D ^ (S & (P | D));           \
                break;                             \
            case 0x63:                             \
                out = S ^ (D | ~P);                \
                break;                             \
            case 0x64:                             \
                out = S ^ (D & (P | S));           \
                break;                             \
            case 0x65:                             \
                out = D ^ (S | ~P);                \
                break;                             \
            case 0x66:                             \
                out = D ^ S;                       \
                break;                             \
            case 0x67:                             \
                out = S ^ (D | ~(P | S));          \
                break;                             \
            case 0x68:                             \
                out = ~(D ^ (S ^ (P | ~(D | S)))); \
                break;                             \
            case 0x69:                             \
                out = ~(P ^ (D ^ S));              \
                break;                             \
            case 0x6a:                             \
                out = D ^ (P & S);                 \
                break;                             \
            case 0x6b:                             \
                out = ~(P ^ (S ^ (D & (P | S))));  \
                break;                             \
            case 0x6c:                             \
                out = S ^ (D & P);                 \
                break;                             \
            case 0x6d:                             \
                out = ~(P ^ (D ^ (S & (P | D))));  \
                break;                             \
            case 0x6e:                             \
                out = S ^ (D & (P | ~S));          \
                break;                             \
            case 0x6f:                             \
                out = ~(P & ~(D ^ S));             \
                break;                             \
            case 0x70:                             \
                out = P & ~(D & S);                \
                break;                             \
            case 0x71:                             \
                out = ~(S ^ ((S ^ D) & (P ^ D)));  \
                break;                             \
            case 0x72:                             \
                out = S ^ (D | (P ^ S));           \
                break;                             \
            case 0x73:                             \
                out = ~(S & (D | ~P));             \
                break;                             \
            case 0x74:                             \
                out = D ^ (S | (P ^ D));           \
                break;                             \
            case 0x75:                             \
                out = ~(D & (S | ~P));             \
                break;                             \
            case 0x76:                             \
                out = S ^ (D | (P & ~S));          \
                break;                             \
            case 0x77:                             \
                out = ~(D & S);                    \
                break;                             \
            case 0x78:                             \
                out = P ^ (D & S);                 \
                break;                             \
            case 0x79:                             \
                out = ~(D ^ (S ^ (P & (D | S))));  \
                break;                             \
            case 0x7a:                             \
                out = D ^ (P & (S | ~D));          \
                break;                             \
            case 0x7b:                             \
                out = ~(S & ~(D ^ P));             \
                break;                             \
            case 0x7c:                             \
                out = S ^ (P & (D | ~S));          \
                break;                             \
            case 0x7d:                             \
                out = ~(D & ~(P ^ S));             \
                break;                             \
            case 0x7e:                             \
                out = (S ^ P) | (D ^ S);           \
                break;                             \
            case 0x7f:                             \
                out = ~(D & (P & S));              \
                break;                             \
            case 0x80:                             \
                out = D & (P & S);                 \
                break;                             \
            case 0x81:                             \
                out = ~((S ^ P) | (D ^ S));        \
                break;                             \
            case 0x82:                             \
                out = D & ~(P ^ S);                \
                break;                             \
            case 0x83:                             \
                out = ~(S ^ (P & (D | ~S)));       \
                break;                             \
            case 0x84:                             \
                out = S & ~(D ^ P);                \
                break;                             \
            case 0x85:                             \
                out = ~(P ^ (D & (S | ~P)));       \
                break;                             \
            case 0x86:                             \
                out = D ^ (S ^ (P & (D | S)));     \
                break;                             \
            case 0x87:                             \
                out = ~(P ^ (D & S));              \
                break;                             \
            case 0x88:                             \
                out = D & S;                       \
                break;                             \
            case 0x89:                             \
                out = ~(S ^ (D | (P & ~S)));       \
                break;                             \
            case 0x8a:                             \
                out = D & (S | ~P);                \
                break;                             \
            case 0x8b:                             \
                out = ~(D ^ (S | (P ^ D)));        \
                break;                             \
            case 0x8c:                             \
                out = S & (D | ~P);                \
                break;                             \
            case 0x8d:                             \
                out = ~(S ^ (D | (P ^ S)));        \
                break;                             \
            case 0x8e:                             \
                out = S ^ ((S ^ D) & (P ^ D));     \
                break;                             \
            case 0x8f:                             \
                out = ~(P & ~(D & S));             \
                break;                             \
            case 0x90:                             \
                out = P & ~(D ^ S);                \
                break;                             \
            case 0x91:                             \
                out = ~(S ^ (D & (P | ~S)));       \
                break;                             \
            case 0x92:                             \
                out = D ^ (P ^ (S & (D | P)));     \
                break;                             \
            case 0x93:                             \
                out = ~(S ^ (P & D));              \
                break;                             \
            case 0x94:                             \
                out = P ^ (S ^ (D & (P | S)));     \
                break;                             \
            case 0x95:                             \
                out = ~(D ^ (P & S));              \
                break;                             \
            case 0x96:                             \
                out = D ^ (P ^ S);                 \
                break;                             \
            case 0x97:                             \
                out = P ^ (S ^ (D | ~(P | S)));    \
                break;                             \
            case 0x98:                             \
                out = ~(S ^ (D | ~(P | S)));       \
                break;                             \
            case 0x99:                             \
                out = ~(D ^ S);                    \
                break;                             \
            case 0x9a:                             \
                out = D ^ (P & ~S);                \
                break;                             \
            case 0x9b:                             \
                out = ~(S ^ (D & (P | S)));        \
                break;                             \
            case 0x9c:                             \
                out = S ^ (P & ~D);                \
                break;                             \
            case 0x9d:                             \
                out = ~(D ^ (S & (P | D)));        \
                break;                             \
            case 0x9e:                             \
                out = D ^ (S ^ (P | (D & S)));     \
                break;                             \
            case 0x9f:                             \
                out = ~(P & (D ^ S));              \
                break;                             \
            case 0xa0:                             \
                out = D & P;                       \
                break;                             \
            case 0xa1:                             \
                out = ~(P ^ (D | (S & ~P)));       \
                break;                             \
            case 0xa2:                             \
                out = D & (P | ~S);                \
                break;                             \
            case 0xa3:                             \
                out = ~(D ^ (P | (S ^ D)));        \
                break;                             \
            case 0xa4:                             \
                out = ~(P ^ (D | ~(S | P)));       \
                break;                             \
            case 0xa5:                             \
                out = ~(P ^ D);                    \
                break;                             \
            case 0xa6:                             \
                out = D ^ (S & ~P);                \
                break;                             \
            case 0xa7:                             \
                out = ~(P ^ (D & (S | P)));        \
                break;                             \
            case 0xa8:                             \
                out = D & (P | S);                 \
                break;                             \
            case 0xa9:                             \
                out = ~(D ^ (P | S));              \
                break;                             \
            case 0xaa:                             \
                out = D;                           \
                break;                             \
            case 0xab:                             \
                out = D | ~(P | S);                \
                break;                             \
            case 0xac:                             \
                out = S ^ (P & (D ^ S));           \
                break;                             \
            case 0xad:                             \
                out = ~(D ^ (P | (S & D)));        \
                break;                             \
            case 0xae:                             \
                out = D | (S & ~P);                \
                break;                             \
            case 0xaf:                             \
                out = D | ~P;                      \
                break;                             \
            case 0xb0:                             \
                out = P & (D | ~S);                \
                break;                             \
            case 0xb1:                             \
                out = ~(P ^ (D | (S ^ P)));        \
                break;                             \
            case 0xb2:                             \
                out = S ^ ((S ^ P) | (D ^ S));     \
                break;                             \
            case 0xb3:                             \
                out = ~(S & ~(D & P));             \
                break;                             \
            case 0xb4:                             \
                out = P ^ (S & ~D);                \
                break;                             \
            case 0xb5:                             \
                out = ~(D ^ (P & (S | D)));        \
                break;                             \
            case 0xb6:                             \
                out = D ^ (P ^ (S | (D & P)));     \
                break;                             \
            case 0xb7:                             \
                out = ~(S & (D ^ P));              \
                break;                             \
            case 0xb8:                             \
                out = P ^ (S & (D ^ P));           \
                break;                             \
            case 0xb9:                             \
                out = ~(D ^ (S | (P & D)));        \
                break;                             \
            case 0xba:                             \
                out = D | (P & ~S);                \
                break;                             \
            case 0xbb:                             \
                out = D | ~S;                      \
                break;                             \
            case 0xbc:                             \
                out = S ^ (P & ~(D & S));          \
                break;                             \
            case 0xbd:                             \
                out = ~((S ^ D) & (P ^ D));        \
                break;                             \
            case 0xbe:                             \
                out = D | (P ^ S);                 \
                break;                             \
            case 0xbf:                             \
                out = D | ~(P & S);                \
                break;                             \
            case 0xc0:                             \
                out = P & S;                       \
                break;                             \
            case 0xc1:                             \
                out = ~(S ^ (P | (D & ~S)));       \
                break;                             \
            case 0xc2:                             \
                out = ~(S ^ (P | ~(D | S)));       \
                break;                             \
            case 0xc3:                             \
                out = ~(P ^ S);                    \
                break;                             \
            case 0xc4:                             \
                out = S & (P | ~D);                \
                break;                             \
            case 0xc5:                             \
                out = ~(S ^ (P | (D ^ S)));        \
                break;                             \
            case 0xc6:                             \
                out = S ^ (D & ~P);                \
                break;                             \
            case 0xc7:                             \
                out = ~(P ^ (S & (D | P)));        \
                break;                             \
            case 0xc8:                             \
                out = S & (D | P);                 \
                break;                             \
            case 0xc9:                             \
                out = ~(S ^ (P | D));              \
                break;                             \
            case 0xca:                             \
                out = D ^ (P & (S ^ D));           \
                break;                             \
            case 0xcb:                             \
                out = ~(S ^ (P | (D & S)));        \
                break;                             \
            case 0xcc:                             \
                out = S;                           \
                break;                             \
            case 0xcd:                             \
                out = S | ~(D | P);                \
                break;                             \
            case 0xce:                             \
                out = S | (D & ~P);                \
                break;                             \
            case 0xcf:                             \
                out = S | ~P;                      \
                break;                             \
            case 0xd0:                             \
                out = P & (S | ~D);                \
                break;                             \
            case 0xd1:                             \
                out = ~(P ^ (S | (D ^ P)));        \
                break;                             \
            case 0xd2:                             \
                out = P ^ (D & ~S);                \
                break;                             \
            case 0xd3:                             \
                out = ~(S ^ (P & (D | S)));        \
                break;                             \
            case 0xd4:                             \
                out = S ^ ((S ^ P) & (P ^ D));     \
                break;                             \
            case 0xd5:                             \
                out = ~(D & ~(P & S));             \
                break;                             \
            case 0xd6:                             \
                out = P ^ (S ^ (D | (P & S)));     \
                break;                             \
            case 0xd7:                             \
                out = ~(D & (P ^ S));              \
                break;                             \
            case 0xd8:                             \
                out = P ^ (D & (S ^ P));           \
                break;                             \
            case 0xd9:                             \
                out = ~(S ^ (D | (P & S)));        \
                break;                             \
            case 0xda:                             \
                out = D ^ (P & ~(S & D));          \
                break;                             \
            case 0xdb:                             \
                out = ~((S ^ P) & (D ^ S));        \
                break;                             \
            case 0xdc:                             \
                out = S | (P & ~D);                \
                break;                             \
            case 0xdd:                             \
                out = S | ~D;                      \
                break;                             \
            case 0xde:                             \
                out = S | (D ^ P);                 \
                break;                             \
            case 0xdf:                             \
                out = S | ~(D & P);                \
                break;                             \
            case 0xe0:                             \
                out = P & (D | S);                 \
                break;                             \
            case 0xe1:                             \
                out = ~(P ^ (D | S));              \
                break;                             \
            case 0xe2:                             \
                out = D ^ (S & (P ^ D));           \
                break;                             \
            case 0xe3:                             \
                out = ~(P ^ (S | (D & P)));        \
                break;                             \
            case 0xe4:                             \
                out = S ^ (D & (P ^ S));           \
                break;                             \
            case 0xe5:                             \
                out = ~(P ^ (D | (S & P)));        \
                break;                             \
            case 0xe6:                             \
                out = S ^ (D & ~(P & S));          \
                break;                             \
            case 0xe7:                             \
                out = ~((S ^ P) & (P ^ D));        \
                break;                             \
            case 0xe8:                             \
                out = S ^ ((S ^ P) & (D ^ S));     \
                break;                             \
            case 0xe9:                             \
                out = ~(D ^ (S ^ (P & ~(D & S)))); \
                break;                             \
            case 0xea:                             \
                out = D | (P & S);                 \
                break;                             \
            case 0xeb:                             \
                out = D | ~(P ^ S);                \
                break;                             \
            case 0xec:                             \
                out = S | (D & P);                 \
                break;                             \
            case 0xed:                             \
                out = S | ~(D ^ P);                \
                break;                             \
            case 0xee:                             \
                out = D | S;                       \
                break;                             \
            case 0xef:                             \
                out = S | (D | ~P);                \
                break;                             \
            case 0xf0:                             \
                out = P;                           \
                break;                             \
            case 0xf1:                             \
                out = P | ~(D | S);                \
                break;                             \
            case 0xf2:                             \
                out = P | (D & ~S);                \
                break;                             \
            case 0xf3:                             \
                out = P | ~S;                      \
                break;                             \
            case 0xf4:                             \
                out = P | (S & ~D);                \
                break;                             \
            case 0xf5:                             \
                out = P | ~D;                      \
                break;                             \
            case 0xf6:                             \
                out = P | (D ^ S);                 \
                break;                             \
            case 0xf7:                             \
                out = P | ~(D & S);                \
                break;                             \
            case 0xf8:                             \
                out = P | (D & S);                 \
                break;                             \
            case 0xf9:                             \
                out = P | ~(D ^ S);                \
                break;                             \
            case 0xfa:                             \
                out = D | P;                       \
                break;                             \
            case 0xfb:                             \
                out = D | (P | ~S);                \
                break;                             \
            case 0xfc:                             \
                out = P | S;                       \
                break;                             \
            case 0xfd:                             \
                out = P | (S | ~D);                \
                break;                             \
            case 0xfe:                             \
                out = D | (P | S);                 \
                break;                             \
            case 0xff:                             \
                out = ~0;                          \
                break;                             \
        }                                          \
    }

#define ROPMIX                                                                   \
    {                                                                            \
        old_dest_dat = dest_dat;                                                 \
        ROPMIX_READ(dest_dat, pat_dat, src_dat);                                 \
    }

#define WRITE(addr, dat)                                                                                                   \
    if (s3->bpp == 0) {                                                                                                    \
        s3_accel_write_pixel(s3, addr, dat);                                                                            \
    } else if (s3->bpp == 1) {                                                                                             \
        *(uint16_t *)&vram[(addr) & s3->vram_mask] = dat;                                                                  \
        svga->changedvram[((addr) & s3->vram_mask) >> 12] = svga->monitor->mon_changeframecount;                           \
    } else if (s3->bpp == 2) {                                                                                             \
        *(uint32_t *)&vram[(addr) & s3->vram_mask] = (dat & 0xffffff) | (vram[(addr + 3) & s3->vram_mask] << 24);          \
        svga->changedvram[((addr) & s3->vram_mask) >> 12] = svga->monitor->mon_changeframecount;                           \
    } else {                                                                                                               \
        *(uint32_t *)&vram[(addr) & s3->vram_mask] = dat;                                                                  \
        svga->changedvram[((addr) & s3->vram_mask) >> 12] = svga->monitor->mon_changeframecount;                           \
    }

static __inline void
convert_to_rgb32(const int idf, const int is_yuv, const uint32_t val,
                 uint8_t *r, uint8_t *g, uint8_t *b,
                 uint8_t *r2, uint8_t *g2, uint8_t *b2)
{
    static double dR  = 0.0;
    static double dg  = 0.0;
    static double db  = 0.0;
    static double dY1 = 0.0;
    static double dCr = 0.0;
    static double dY2 = 0.0;
    static double dCb = 0.0;
    static double dU  = 0.0;
    static double dV  = 0.0;

    switch (idf) {
        case 0: /* 8 bpp, RGB 3-3-2 */
            dR = (double) ((val >> 5) & 0x07);
            dg = (double) ((val >> 2) & 0x07);
            db = (double) (val & 0x03);
            dR = (dR / 7.0) * 255.0;
            dg = (dg / 7.0) * 255.0;
            db = (db / 3.0) * 255.0;
            break;
        case 3: /* 32bpp, RGB 8-8-8 */
            dR = (double) ((val >> 16) & 0xff);
            dg = (double) ((val >> 8) & 0xff);
            db = (double) (val & 0xff);
            break;
        case 4: /* YCbCr */
            if (is_yuv) {
                dU  = ((double) (val & 0xff)) - 128.0;
                dY1 = (double) ((val >> 8) & 0xff);
                dY1 = (298.0 * (dY1 - 16.0)) / 256.0;
                dV  = ((double) ((val >> 16) & 0xff)) - 128.0;
                dY2 = (double) ((val >> 24) & 0xff);
                dY2 = (298.0 * (dY2 - 16.0)) / 256.0;

                dR = (309.0 * dV) / 256.0;
                dg = ((100.0 * dU) + (208.0 * dV)) / 256.0;
                db = (516.0 * dU) / 256.0;
            } else {
                dY1 = (double) (val & 0xff);
                dCr = ((double) ((val >> 8) & 0xff)) - 128.0;
                dY2 = (double) ((val >> 16) & 0xff);
                dCb = ((double) ((val >> 24) & 0xff)) - 128.0;

                dR = (359.0 * dCr) / 256.0;
                dg = ((88.0 * dCb) + (183.0 * dCr)) / 2560.0;
                db = (453.0 * dCr) / 256.0;
            }

            *r = (uint8_t) round(dY1 + dR);
            CLAMP(*r);
            *g = (uint8_t) round(dY1 - dg);
            CLAMP(*g);
            *b = (uint8_t) round(dY1 + db);
            CLAMP(*b);

            *r2 = (uint8_t) round(dY2 + dR);
            CLAMP(*r2);
            *g2 = (uint8_t) round(dY2 - dg);
            CLAMP(*g2);
            *b2 = (uint8_t) round(dY2 + db);
            CLAMP(*b2);
            return;
        case 5: /* 16bpp, raw */
        case 7: /* 16bpp, RGB 5-6-5 */
            dR = (double) ((val >> 11) & 0x1f);
            dg = (double) ((val >> 5) & 0x03f);
            db = (double) (val & 0x1f);
            dR = (dR / 31.0) * 255.0;
            dg = (dg / 63.0) * 255.0;
            db = (db / 31.0) * 255.0;
            break;
        case 6: /* 15bpp, RGB 5-5-5 */
            dR = (double) ((val >> 10) & 0x1f);
            dg = (double) ((val >> 5) & 0x01f);
            db = (double) (val & 0x1f);
            dR = (dR / 31.0) * 255.0;
            dg = (dg / 31.0) * 255.0;
            db = (db / 31.0) * 255.0;
            break;

        default:
            break;
    }

    *r = (uint8_t) round(dR);
    *g = (uint8_t) round(dg);
    *b = (uint8_t) round(db);
}

static __inline void
convert_from_rgb32(const int idf, const int odf, const int is_yuv, uint32_t *val,
                   const uint8_t r, const uint8_t g, const uint8_t b,
                   const uint8_t r2, const uint8_t g2, const uint8_t b2)
{
    static double dR  = 0.0;
    static double dg  = 0.0;
    static double db  = 0.0;
    static double dr2 = 0.0;
    static double dg2 = 0.0;
    static double db2 = 0.0;
    static double dY1 = 0.0;
    static double dCr = 0.0;
    static double dY2 = 0.0;
    static double dCb = 0.0;
    static double dU  = 0.0;
    static double dV  = 0.0;

    dR = (double) r;
    dg = (double) g;
    db = (double) b;

    switch (odf) {
        case 0: /* 8 bpp, RGB 3-3-2 */
            switch (idf) {
                case 3:
                    *val = (((uint32_t) round(dR)) << 16) + (((uint32_t) round(dg)) << 8) + ((uint32_t) round(db));
                    break;
                case 5:
                case 7:
                    dR   = (dR / 255.0) * 31.0;
                    dg   = (dg / 255.0) * 63.0;
                    db   = (db / 255.0) * 31.0;
                    *val = (((uint32_t) round(dR)) << 11) + (((uint32_t) round(dg)) << 5) + ((uint32_t) round(db));
                    break;
                case 6:
                    dR   = (dR / 255.0) * 31.0;
                    dg   = (dg / 255.0) * 31.0;
                    db   = (db / 255.0) * 31.0;
                    *val = (((uint32_t) round(dR)) << 10) + (((uint32_t) round(dg)) << 5) + ((uint32_t) round(db));
                    break;
                case 0:
                default:
                    dR   = (dR / 255.0) * 7.0;
                    dg   = (dg / 255.0) * 7.0;
                    db   = (db / 255.0) * 3.0;
                    *val = (((uint32_t) round(dR)) << 5) + (((uint32_t) round(dg)) << 2) + ((uint32_t) round(db));
                    break;
            }
            break;
        case 3: /* 32bpp, RGB 8-8-8 */
            *val = (((uint32_t) round(dR)) << 16) + (((uint32_t) round(dg)) << 8) + ((uint32_t) round(db));
            break;
        case 4: /* YCbCr */
            dr2 = (double) r2;
            dg2 = (double) g2;
            db2 = (double) b2;

            if (is_yuv) {
                dU  = ((113046.0 * dg2) - (71552.0 * dr2) - (69488.0 * db2)) / 28509.0;
                dV  = ((3328.0 * dr2) + (800.0 * db2) - (4128.0 * dg2)) / 663.0;
                dY1 = dR - ((309 * dV) / 256.0);
                dY2 = dr2 - ((309 * dV) / 256.0);

                *val = ((uint32_t) round(dU)) + (((uint32_t) round(dY1)) << 8) + (((uint32_t) round(dV)) << 16) + (((uint32_t) round(dY2)) << 24);
            } else {
                dCr = ((128.0 * db2) - (128.0 * dr2)) / 47.0;
                dCb = ((128.0 * dr2) - (128.0 * dg2) - (271.0 * dCr)) / 44.0;
                dY1 = dR - ((359.0 * dCr) / 256.0);
                dY2 = dr2 - ((359.0 * dCr) / 256.0);

                *val = ((uint32_t) round(dY1)) + (((uint32_t) round(dCr)) << 8) + (((uint32_t) round(dY2)) << 16) + (((uint32_t) round(dCb)) << 24);
            }
            return;
        case 5: /* 16bpp, raw */
        case 7: /* 16bpp, RGB 5-6-5 */
            dR   = (dR / 255.0) * 31.0;
            dg   = (dg / 255.0) * 63.0;
            db   = (db / 255.0) * 31.0;
            *val = (((uint32_t) round(dR)) << 11) + (((uint32_t) round(dg)) << 5) + ((uint32_t) round(db));
            break;
        case 6: /* 15bpp, RGB 5-5-5 */
            dR   = (dR / 255.0) * 31.0;
            dg   = (dg / 255.0) * 31.0;
            db   = (db / 255.0) * 31.0;
            *val = (((uint32_t) round(dR)) << 10) + (((uint32_t) round(dg)) << 5) + ((uint32_t) round(db));
            break;

        default:
            break;
    }
}

static uint32_t
s3_visionx68_video_engine_read(const s3_t *s3, uint32_t addr, int bytes)
{
    uint32_t val = 0;

    for (int b = 0; b < bytes; b++)
        val |= s3->svga.vram[(addr + b) & s3->vram_mask] << (8 * b);
    return val;
}

/* Source pixel j of the line at 8098h: its components widened to 8 bits with zeros (RGB), or Y, Cb, Cr (U, V) of
   its pair (4:2:2: bytes Y0 Cb Y1 Cr). */
static void
s3_visionx68_video_engine_fetch(const s3_t *s3, int fmt, int j, int *c)
{
    const uint32_t base = s3->videoengine.src_base;

    if (fmt == 4) {
        c[0] = s3->svga.vram[(base + (j * 2)) & s3->vram_mask];
        c[1] = s3->svga.vram[(base + ((j >> 1) * 4) + 1) & s3->vram_mask];
        c[2] = s3->svga.vram[(base + ((j >> 1) * 4) + 3) & s3->vram_mask];
        return;
    }

    const uint32_t val = s3_visionx68_video_engine_read(s3, base + (j * s3_ve_bytes[fmt]), s3_ve_bytes[fmt]);

    for (int i = 0; i < 3; i++)
        c[i] = ((val >> s3_ve_shift[fmt][i]) & ((1 << s3_ve_width[fmt][i]) - 1)) << (8 - s3_ve_width[fmt][i]);
}

/* A chroma term of the YCbCr conversion: k / 2^n times c, rounded in sign and magnitude. */
static int
s3_visionx68_video_engine_term(int k, int n, int c)
{
    const int m = ((k * abs(c)) + (1 << (n - 1))) >> n;

    return (c < 0) ? -m : m;
}

/* Colour space conversion (8088h bit 30) to RGB 8-8-8, measured on a real Vision968:
   - YCbCr (bit 19 = 0): Y clamped to 16..235, Cb and Cr to 16..240, then BT.601 with these integer terms, each
     rounded on its own (exact on all measured pixels; red's and blue's chroma terms have one bit less).
   - YUV (bit 19 = 1): U and V are signed bytes, Y is taken as it is, coefficients close to full-range BT.601. The
     chip's rounding is not known: this linear fit is within 1 of the measured values for 97 % of them. */
static void
s3_visionx68_video_engine_csc(int yuv, const int *c, int *rgb)
{
    int r;
    int g;
    int b;

    if (yuv) {
        const int u = (int8_t) c[1];
        const int v = (int8_t) c[2];

        r = c[0] + (((1422 * v) + 1402) >> 10);
        g = c[0] + (((-346 * u) - (725 * v) - 530) >> 10);
        b = c[0] + (((1800 * u) + 1640) >> 10);
    } else {
        const int y  = MIN(MAX(c[0], 16), 235) - 16;
        const int cb = MIN(MAX(c[1], 16), 240) - 128;
        const int cr = MIN(MAX(c[2], 16), 240) - 128;
        const int f  = ((2385 * y) + 986) >> 11;

        r = f + (2 * s3_visionx68_video_engine_term(6537, 13, cr));
        g = f - s3_visionx68_video_engine_term(801, 11, cb) - s3_visionx68_video_engine_term(6677, 13, cr);
        b = f + (2 * s3_visionx68_video_engine_term(4131, 12, cb));
    }
    rgb[0] = MIN(MAX(r, 0), 255);
    rgb[1] = MIN(MAX(g, 0), 255);
    rgb[2] = MIN(MAX(b, 0), 255);
}

/* RGB 8-8-8 to an output format. With dithering (8088h bit 29) the 8x8 Bayer value of the pixel (line counter and
   pixel in the line), scaled to the component's step, is added before cutting. With 8088h bit 28 3-3-2 goes through
   the output table: 256 values onto palette entries 10-245, 20 adjacent pairs merged. */
static uint32_t
s3_visionx68_video_engine_pack(const s3_t *s3, int fmt, const int *rgb, int k)
{
    const int dither = s3->videoengine.dither ? s3_ve_bayer[s3->videoengine.dm_index & 7][k & 7] : 0;
    uint32_t  val    = 0;

    if (fmt == 3)
        return (rgb[0] << 16) | (rgb[1] << 8) | rgb[2];

    for (int i = 0; i < 3; i++) {
        const int w = s3_ve_width[fmt][i];

        val |= MIN((rgb[i] + ((dither << (8 - w)) >> 6)) >> (8 - w), (1 << w) - 1) << s3_ve_shift[fmt][i];
    }
    if ((fmt == 0) && (s3->videoengine.cntl & (1 << 28)))
        val = 10 + val - (((val * 20) + 124) >> 8);
    return val;
}

typedef struct s3_ve_dda_t {
    int32_t e;
    int32_t k1;
    int32_t k2;
    int32_t i;
    int     shrink;
} s3_ve_dda_t;

/* The source pixel for the next destination pixel. Stretch (808Ch bit 31 = 0): source pixel i, then if the
   accumulator is >= 0 i advances and K2 is added, else K1. Shrink: the same per source pixel j: if the accumulator
   is >= 0 pixel j - 1 is written (none at j = 0) and K2 is added, else K1. */
static int32_t
s3_visionx68_video_engine_dda(s3_ve_dda_t *dda)
{
    if (dda->shrink) {
        for (int guard = 0; guard < 0x10000; guard++) {
            const int32_t j = dda->i++;

            if (dda->e >= 0) {
                dda->e += dda->k2;
                if (j > 0)
                    return j - 1;
            } else
                dda->e += dda->k1;
        }
        return dda->i;
    }

    const int32_t i = dda->i;

    if (dda->e >= 0) {
        dda->i++;
        dda->e += dda->k2;
    } else
        dda->e += dda->k1;
    return i;
}

/* Video Engine with display memory as the source (808Ch bit 30 = 0): each 809Ch write draws one line, a horizontal
   stretch or shrink from 8098h to 809Ch; the driver does the vertical scaling by choosing the lines. Measured on a
   real Vision968 (SPEA V7-Mercury P-64V) with SPEA's and ELSA's DirectDraw blits and sweeps of the registers:
   - DDA (s3_visionx68_video_engine_dda()): the accumulator starts at half of 8088h bits 11-0 (signed); K1 and K2 are
     808Ch bits 26-16 and 10-0 (signed). A stretch reads source pixels up to K1 - 1 and repeats the last; 4:2:2
     repeats the last pair instead, its two Y values in turn. A shrink reads on.
   - 8094h: the first START (bits 27-16) pixels of the DDA's sequence are skipped, then LENGTH (bits 11-0) pixels
     are written from 809Ch on.
   - Filter (8088h bit 31) on the input's components widened to 8 bits (Y, Cb, Cr before a conversion), over the
     stretched pixels r[]: 01 = 2-4-2 of r[k-1..k+1], 10 = 1-2-2-2-1 of r[k-2..k+2], 00 = bilinear between source
     pixels i and i + 1, weight 0 at the first pixel taken from a source pixel and round(8 * j / L) eighths, at
     most 5, at its j-th repeat of L; the first source pixel of a line ramps up to 5/8 instead. The sum of eighths
     is rounded at a half and cut back to the component's width.
   - The same format in and out is copied (unused bits 0); others go through RGB 8-8-8, see the helpers above.
   - Key mask (8088h bit 26): one bit per pixel from the start of the 8 bytes the destination starts in, sent to
     the data window after the 809Ch write; a pixel is written where its bit equals 808Ch bit 29 (the opposite of
     the book's description of that bit).
   - The dithering matrix index (8088h bits 25-23) counts the lines.
   Not modelled: with the accumulator starting at 0 or more (no driver does that), the real engine sometimes reads
   source pixel K1 too; a shrink to 1 or 2 pixels leaves it busy for good; 8090h steps other than the drivers' 8/8
   are not measured. */
static void
s3_visionx68_video_engine_line(s3_t *s3)
{
    svga_t     *svga      = &s3->svga;
    int32_t    *idx       = s3->videoengine.idx;
    const int   idf       = s3->videoengine.idf;
    const int   odf       = s3->videoengine.odf;
    const int   bytes     = s3_ve_bytes[odf];
    const int   mode      = (s3->videoengine.cntl & 0x80000000) ? ((s3->videoengine.stretch_filt_const >> 14) & 3) : 3;
    const int   csc       = (idf == 4) && (s3->videoengine.cntl & (1 << 30)) && (odf != 4) && (odf != 5);
    const int   len       = s3->videoengine.crop & 0xfff;
    const int   start     = (s3->videoengine.crop >> 16) & 0xfff;
    const int   n         = start + len + 2;
    const int   lead      = (s3->videoengine.dest_base & 7) / bytes;
    const int   sense     = !!(s3->videoengine.stretch_filt_const & (1 << 29));
    s3_ve_dda_t dda       = { 0 };
    int32_t     last      = 0;
    int         run_start = 0;
    int         run_len   = 0;

    dda.e      = s3->videoengine.cntl & 0xfff;
    dda.k1     = (s3->videoengine.stretch_filt_const >> 16) & 0x7ff;
    dda.k2     = s3->videoengine.stretch_filt_const & 0x7ff;
    dda.shrink = s3->videoengine.scale_down;
    if (dda.e & 0x800)
        dda.e -= 0x1000;
    if (dda.k1 & 0x400)
        dda.k1 -= 0x800;
    if (dda.k2 & 0x400)
        dda.k2 -= 0x800;
    /* Halving rounds down. */
    dda.e = (dda.e >= 0) ? (dda.e / 2) : -((1 - dda.e) / 2);
    last  = dda.k1 - 1;

    /* Formats the book has no path for: RGB to 4:2:2 or raw, raw to anything else. */
    if (!len || (dda.k1 <= 0) || ((idf != 4) && (idf != 5) && ((odf == 4) || (odf == 5))) || ((idf == 5) != (odf == 5)))
        return;

    s3->videoengine.busy = 1;

    /* RGB repeats its last source pixel; 4:2:2 is clamped by pairs when it is read. */
    for (int k = 0; k < n; k++) {
        idx[k] = s3_visionx68_video_engine_dda(&dda);
        if (!dda.shrink && (idf != 4))
            idx[k] = MIN(idx[k], last);
    }

    for (int k = start; k < (start + len); k++) {
        const int p    = k - start;
        int       c[3] = { 0, 0, 0 };
        uint32_t  out;

        if ((k == 0) || (idx[k] != idx[k - 1])) {
            /* A new source pixel: find how many destination pixels take it. */
            run_start = k;
            run_len   = 1;
            while (((k + run_len) < n) && (idx[k + run_len] == idx[k]))
                run_len++;
            if ((k + run_len) == n) {
                /* The run goes on past the pixels computed: follow the DDA further. */
                s3_ve_dda_t more = dda;

                while (run_len < 0x2000) {
                    int32_t j = s3_visionx68_video_engine_dda(&more);

                    if (!more.shrink && (idf != 4))
                        j = MIN(j, last);
                    if (j != idx[k])
                        break;
                    run_len++;
                }
            }
        }

        if ((s3->videoengine.cntl & (1 << 26)) && (((s3->videoengine.mask[(lead + p) >> 5] >> ((lead + p) & 31)) & 1) != sense))
            continue;

        if (idf == 5)
            out = s3_visionx68_video_engine_read(s3, s3->videoengine.src_base + (idx[k] * 2), 2);
        else {
            int px[5][3];
            int w[5];
            int taps;
            int first;

            if (mode == 1) {
                taps  = 3;
                first = -1;
                w[0]  = 2;
                w[1]  = 4;
                w[2]  = 2;
            } else if (mode == 2) {
                taps  = 5;
                first = -2;
                w[0]  = 1;
                w[1]  = 2;
                w[2]  = 2;
                w[3]  = 2;
                w[4]  = 1;
            } else if (mode == 0) {
                const int j = k - run_start;

                taps  = 2;
                first = 0;
                w[1]  = (run_start == 0) ? MAX(0, 5 - (run_len - 1 - j)) : MIN(5, ((16 * j) + run_len) / (2 * run_len));
                w[0]  = 8 - w[1];
            } else {
                taps  = 1;
                first = 0;
                w[0]  = 8;
            }

            for (int t = 0; t < taps; t++) {
                /* Bilinear takes the next source pixel, the others neighbouring destination pixels. */
                int32_t j = (mode == 0) ? (idx[k] + t) : idx[MAX(k + first + t, 0)];

                if (!dda.shrink) {
                    if (idf == 4)
                        j = (MIN(j >> 1, last >> 1) * 2) + (j & 1);
                    else
                        j = MIN(j, last);
                }
                s3_visionx68_video_engine_fetch(s3, idf, j, px[t]);
            }
            for (int i = 0; i < 3; i++) {
                int sum = 0;

                for (int t = 0; t < taps; t++)
                    sum += w[t] * px[t][i];
                c[i] = (sum + 4) >> 3;
            }

            if (idf == 4) {
                if (csc) {
                    int rgb[3];

                    s3_visionx68_video_engine_csc(s3->videoengine.yuv, c, rgb);
                    out = s3_visionx68_video_engine_pack(s3, odf, rgb, p);
                } else /* 4:2:2 to 4:2:2: Y and the chroma byte of this pixel's half of the pair (not measured). */
                    out = c[0] | (c[(p & 1) ? 2 : 1] << 8);
            } else if (idf == odf) {
                /* Dithering changes nothing here; the output table is taken to apply as for other inputs. */
                out = 0;
                for (int i = 0; i < 3; i++)
                    out |= (c[i] >> (8 - s3_ve_width[odf][i])) << s3_ve_shift[odf][i];
                if ((odf == 0) && (s3->videoengine.cntl & (1 << 28)))
                    out = 10 + out - (((out * 20) + 124) >> 8);
            } else
                out = s3_visionx68_video_engine_pack(s3, odf, c, p);
        }

        const uint32_t addr = s3->videoengine.dest_base + (p * bytes);

        for (int b = 0; b < bytes; b++)
            svga->vram[(addr + b) & s3->vram_mask] = out >> (8 * b);
        svga->changedvram[(addr & s3->vram_mask) >> 12] = svga->monitor->mon_changeframecount;
    }

    s3->videoengine.dm_index = (s3->videoengine.dm_index + 1) & 7;
    s3->videoengine.busy     = 0;
}

/*To Do: Dithering, color space conversion.*/
static void
s3_visionx68_video_engine_op(uint32_t cpu_dat, s3_t *s3)
{
    svga_t   *svga   = &s3->svga;
    uint32_t  dest   = 0x00000000;
    uint8_t   r      = 0x00;
    uint8_t   g      = 0x00;
    uint8_t   b      = 0x00;
    uint8_t   r2     = 0x00;
    uint8_t   g2     = 0x00;
    uint8_t   b2     = 0x00;
    uint8_t  *vram = svga->vram;
    uint32_t  dda    = 0;
    uint32_t  diff   = 0;
    int32_t   k2     = 0;
    int       count  = -1;
    const int idf    = s3->videoengine.idf;
    const int odf    = s3->videoengine.odf;
    const int host   = s3->videoengine.host_data;
    const int is_yuv = s3->videoengine.yuv;
    uint32_t  src;
    int       x_mul = s3->bpp + 1;

    k2   = s3->videoengine.k2 - 0x700;
    dda  = s3->videoengine.dda_init_accumulator - 0xf00;
    diff = 0xff - k2;

    s3->videoengine.busy = 1;

    if (host) {
        if ((idf == 0) && (odf == 0)) {
            if (s3->bpp == 0)
                count = 4;
            else if (s3->bpp == 1)
                count = 2;
            else
                count = 1;
        } else {
            if (idf == 0)
                count = 4;
            else if (idf >= 2)
                count = 1;
            else
                count = 2;
        }
    }

    if (s3->videoengine.input == 1) {
        if (s3->videoengine.scale_down) {
            if (s3->bpp > 1) {
                s3->videoengine.sx        = (int32_t) (k2 - dda + diff);
                s3->videoengine.sx_backup = s3->videoengine.len - s3->videoengine.start;
            } else {
                s3->videoengine.sx        = (int32_t) (k2 - dda + diff - 1);
                s3->videoengine.sx_backup = s3->videoengine.len - s3->videoengine.start - 1;
            }
            s3->videoengine.sx_scale_inc = (double) (s3->videoengine.sx_backup >> 1);
            s3->videoengine.sx_scale_inc = s3->videoengine.sx_scale_inc / (double) (s3->videoengine.sx >> 1);
        } else {
            s3->videoengine.sx_scale     = (double) (s3->videoengine.k1 - 2);
            s3->videoengine.sx_scale_dec = (s3->videoengine.sx_scale / (double) (s3->videoengine.len - s3->videoengine.start - 2));

            if (s3->videoengine.sx_scale_dec >= 0.5) {
                s3->videoengine.sx_scale++;
            }
        }

        if (s3->bpp == 0) {
            s3->videoengine.dest = s3->videoengine.dest_base + (s3->width * x_mul);
            s3->videoengine.src  = s3->videoengine.src_base + (s3->width * x_mul);
        } else if (s3->bpp == 1) {
            s3->videoengine.dest = (s3->videoengine.dest_base >> 1) + (s3->width * x_mul);
            s3->videoengine.src  = (s3->videoengine.src_base >> 1) + (s3->width * x_mul);
        } else {
            s3->videoengine.dest = (s3->videoengine.dest_base >> 2) + (s3->width * x_mul);
            s3->videoengine.src  = (s3->videoengine.src_base >> 2) + (s3->width * x_mul);
        }
        s3->videoengine.input = 2;
        s3->videoengine.cx    = 0.0;
        s3->videoengine.dx    = 0.0;
    }

    s3_log("VideoEngine count=%d.\n", count);
    while (count) {
        if (host) /*Source data is CPU*/
            src = cpu_dat;
        else { /*Source data is display memory*/
            READ(s3->videoengine.src + lround(s3->videoengine.cx * x_mul), src);
        }

        convert_to_rgb32(idf, is_yuv, src, &r, &g, &b, &r2, &g2, &b2);

        convert_from_rgb32(idf, odf, is_yuv, &dest, r, g, b, r2, g2, b2);

        WRITE(s3->videoengine.dest + lround(s3->videoengine.dx * x_mul), dest);

        if (s3->videoengine.scale_down) { /*Data shrink*/
            s3->videoengine.dx += s3->videoengine.sx_scale_inc;
            if (!host)
                s3->videoengine.cx += s3->videoengine.sx_scale_inc;

            s3->videoengine.sx--;

            if (host) {
                if (s3->bpp == 0)
                    cpu_dat >>= 8;
                else
                    cpu_dat >>= 16;

                count--;
            }

            if (s3->videoengine.sx < 0) {
                if (s3->bpp > 1) {
                    s3->videoengine.sx        = (int32_t) (k2 - dda + diff);
                    s3->videoengine.sx_backup = s3->videoengine.len - s3->videoengine.start;
                } else {
                    s3->videoengine.sx        = (int32_t) (k2 - dda + diff - 1);
                    s3->videoengine.sx_backup = s3->videoengine.len - s3->videoengine.start - 1;
                }
                s3->videoengine.sx_scale_inc = (double) (s3->videoengine.sx_backup >> 1);
                s3->videoengine.sx_scale_inc = s3->videoengine.sx_scale_inc / (double) (s3->videoengine.sx >> 1);

                s3->videoengine.cx = 0.0;
                s3->videoengine.dx = 0.0;

                if (s3->bpp == 0) {
                    s3->videoengine.dest = s3->videoengine.dest_base + (s3->width * x_mul);
                    s3->videoengine.src  = s3->videoengine.src_base + (s3->width * x_mul);
                } else if (s3->bpp == 1) {
                    s3->videoengine.dest = (s3->videoengine.dest_base >> 1) + (s3->width * x_mul);
                    s3->videoengine.src  = (s3->videoengine.src_base >> 1) + (s3->width * x_mul);
                } else {
                    s3->videoengine.dest = (s3->videoengine.dest_base >> 2) + (s3->width * x_mul);
                    s3->videoengine.src  = (s3->videoengine.src_base >> 2) + (s3->width * x_mul);
                }

                if (s3->videoengine.input >= 1) {
                    s3->videoengine.busy = 0;
                    return;
                }
            }
        } else { /*Data stretch*/
            s3->videoengine.dx++;

            s3->videoengine.sx_scale -= s3->videoengine.sx_scale_dec;
            s3->videoengine.sx_scale_backup = (s3->videoengine.sx_scale - s3->videoengine.sx_scale_dec);

            s3->videoengine.sx           = lround(s3->videoengine.sx_scale);
            s3->videoengine.sx_scale_int = lround(s3->videoengine.sx_scale_backup);

            if (s3->videoengine.sx > s3->videoengine.sx_scale_int) {
                if (host) {
                    if (s3->bpp == 0)
                        cpu_dat >>= 8;
                    else
                        cpu_dat >>= 16;

                    count--;
                } else
                    s3->videoengine.cx++;
            }

            if (s3->videoengine.sx < 0) {
                s3->videoengine.sx_scale     = (double) (s3->videoengine.k1 - 2);
                s3->videoengine.sx_scale_dec = (s3->videoengine.sx_scale / (double) (s3->videoengine.len - s3->videoengine.start - 2));

                if (s3->videoengine.sx_scale_dec >= 0.5)
                    s3->videoengine.sx_scale++;

                s3->videoengine.cx = 0.0;
                s3->videoengine.dx = 0.0;

                if (s3->bpp == 0) {
                    s3->videoengine.dest = s3->videoengine.dest_base + (s3->width * x_mul);
                    s3->videoengine.src  = s3->videoengine.src_base + (s3->width * x_mul);
                } else if (s3->bpp == 1) {
                    s3->videoengine.dest = (s3->videoengine.dest_base >> 1) + (s3->width * x_mul);
                    s3->videoengine.src  = (s3->videoengine.src_base >> 1) + (s3->width * x_mul);
                } else {
                    s3->videoengine.dest = (s3->videoengine.dest_base >> 2) + (s3->width * x_mul);
                    s3->videoengine.src  = (s3->videoengine.src_base >> 2) + (s3->width * x_mul);
                }

                if (s3->videoengine.input >= 1) {
                    s3->videoengine.busy = 0;
                    return;
                }
            }
        }
    }
}

static void
s3_short_stroke_start(s3_t *s3, uint8_t ssv)
{
    s3->accel.ssv_len  = ssv & 0x0f;
    s3->accel.ssv_dir  = ssv & 0xe0;
    s3->accel.ssv_draw = !!(ssv & 0x10);

    if (s3_cpu_src(s3))
        return; /*Wait for data from CPU*/

    s3->accel_start(-1, 0, -1, 0, s3);
}

static void
s3_accel_start(int count, int cpu_input, uint32_t mix_dat, uint32_t cpu_data, void *priv)
{
    uint64_t  cpu_dat = cpu_data;
    s3_t     *s3      = (s3_t *)priv;
    svga_t   *svga    = &s3->svga;
    uint32_t  src_dat = 0;
    uint32_t  dest_dat;
    uint32_t  old_dest_dat;
    uint32_t  out;
    uint32_t  pat_dat = 0;
    int       frgd_mix;
    int       bkgd_mix;
    int       clip_t       = s3->accel.multifunc[1] & 0xfff;
    int       clip_l       = s3_accel_clip_x(s3, s3->accel.multifunc[2] & 0xfff);
    int       clip_b       = s3->accel.multifunc[3] & 0xfff;
    int       clip_r       = s3_accel_clip_x(s3, s3->accel.multifunc[4] & 0xfff);
    int       vram_mask    = (s3->accel.multifunc[0xa] & 0xc0) == 0xc0;
    uint32_t  mix_mask     = 0;
    uint8_t  *vram         = svga->vram;
    uint32_t  compare      = s3->accel.color_cmp;
    uint8_t   rop          = s3->accel.ropmix & 0xff;
    uint32_t  rd_mask      = s3->accel.rd_mask;
    uint32_t  wrt_mask     = s3->accel.wrt_mask;
    uint32_t  frgd_color   = s3->accel.frgd_color;
    uint32_t  bkgd_color   = s3->accel.bkgd_color;
    int       cmd          = s3->accel.cmd >> 13;
    int       update       = 1;
    uint32_t  srcbase;
    uint32_t  dstbase;
    int       x_mul;

    frgd_mix = (s3->accel.frgd_mix >> 5) & 3;
    bkgd_mix = (s3->accel.bkgd_mix >> 5) & 3;

    if (((s3->chip >= S3_TRIO64) || (s3->chip == S3_VISION968) || (s3->chip == S3_VISION868)) && (s3->accel.cmd & (1 << 11)))
        cmd |= 0x08;

    x_mul = s3->bpp + 1;

    // SRC-BASE/DST-BASE
    if (((s3->accel.multifunc[0xd] >> 4) & 7) && (s3->chip >= S3_VISION964))
        srcbase = 0x100000 * ((s3->accel.multifunc[0xd] >> 4) & 7);
    else
        srcbase = 0x100000 * ((s3->accel.multifunc[0xe] >> 2) & 3);

    if (((s3->accel.multifunc[0xd] >> 0) & 7) && (s3->chip >= S3_VISION964))
        dstbase = 0x100000 * ((s3->accel.multifunc[0xd] >> 0) & 7);
    else
        dstbase = 0x100000 * ((s3->accel.multifunc[0xe] >> 0) & 3);

    if ((s3->accel.cmd & 0x100) && (s3_cpu_src(s3) || (s3_cpu_dest(s3))) && (!cpu_input || (s3_enable_fifo(s3) == 0)))
        s3->force_busy = 1;

    if (cpu_input && s3_accel_packed4(s3) &&
        ((((s3->accel.multifunc[0xa] & 0xc0) != 0x80) && !(s3->accel.cmd & 0x02)) ||
         (((s3->accel.frgd_mix & 0x60) == 0x40) && ((s3->accel.bkgd_mix & 0x60) == 0x40)))) {
        /* Expand up to eight nibbles for the byte-oriented drawing loops. */
        cpu_dat = 0;
        for (int i = 0; i < 4; i++) {
            cpu_dat |= (uint64_t) ((cpu_data >> (i * 8 + 4)) & 0x0f) << (i * 16);
            cpu_dat |= (uint64_t) ((cpu_data >> (i * 8)) & 0x0f) << (i * 16 + 8);
        }
        count *= 2;
    }

    if (!cpu_input) {
        s3->accel.dat_count = 0;
        s3->accel.line_wait = 0;
    }

    if (cpu_input) {
        if (((s3->accel.multifunc[0xa] & 0xc0) != 0x80) || (!(s3->accel.cmd & 0x02))) {
            if ((s3->bpp == 3) && (count == 2)) {
                if (s3->accel.dat_count) {
                    cpu_dat             = ((cpu_dat & 0xffff) << 16) | s3->accel.dat_buf;
                    count               = 4;
                    s3->accel.dat_count = 0;
                } else {
                    s3->accel.dat_buf   = cpu_dat & 0xffff;
                    s3->accel.dat_count = 1;
                }
            }

            if (s3->bpp == 1)
                count >>= 1;
            else if (s3->bpp >= 2)
                count >>= 2;
        }
    }

    if (s3->bpp == 0) {
        rd_mask &= 0xff;
        if (s3_accel_packed4(s3))
            rd_mask &= 0x0f;
    } else if (s3->bpp == 1)
        rd_mask &= 0xffff;

    if (s3->bpp == 0) {
        compare &= 0xff;
        if (s3_accel_packed4(s3))
            compare &= 0x0f;
    } else if (s3->bpp == 1)
        compare &= 0xffff;

    switch (s3->accel.cmd & 0x600) {
        case 0x000:
            mix_mask = 0x80;
            break;
        case 0x200:
            mix_mask = 0x8000;
            break;
        case 0x400:
            mix_mask = 0x80000000;
            break;
        case 0x600:
            mix_mask = ((s3->chip == S3_TRIO32) || (s3->chip >= S3_TRIO64V) || (s3->chip == S3_VISION968) || (s3->chip == S3_VISION868)) ? 0x80 : 0x80000000;
            break;

        default:
            break;
    }

    if (s3->bpp == 2) {
        if (wrt_mask == ((uint16_t)-1))
            wrt_mask = -1;
        if (rd_mask == ((uint16_t)-1))
            rd_mask = -1;
    }

    /*Bit 4 of the Command register is the draw yes bit, which enables writing to memory/reading from memory when enabled.
      When this bit is disabled, no writing to memory/reading from memory is allowed. (This bit is almost meaningless on
      the NOP command)*/
    s3_log("CMD=%d, full=%04x, cnt=%d, s3bpp=%x, xmul=%d, clr=%d, clb=%d, sourcedisplay=%02x, mmio=%02x, srcbase=%08x, dstbase=%08x, cpu=%08x, mix=%08x, count=%d, rd_mask=%08x, wrt_mask=%08x, width=%d, s=%d,%d, c=%d,%d, d=%d,%d, 16bitcolor=%x, frgdcolor=%08x, bkgdcolor=%08x, frgdsel=%d, bkgdsel=%d, frgdmix=%02x, curx=%d, cury=%d, cll=%d, b2e8pix=%x, multifuncE=%03x.\n", cmd, s3->accel.cmd, count, s3->bpp, x_mul, clip_r, clip_b, s3->accel.multifunc[0x0a] & 0xc4, svga->crtc[0x53] & 0x18, srcbase, dstbase, (uint32_t) cpu_dat, mix_dat & 0xffffffff, count, rd_mask, wrt_mask, s3->width, s3->accel.sx, s3->accel.sy, s3->accel.cx, s3->accel.cy, s3->accel.destx_distp, s3->accel.desty_axstp, s3->color_16bit, frgd_color, bkgd_color, frgd_mix, bkgd_mix, s3->accel.frgd_mix & 0x0f, s3->accel.cur_x, s3->accel.cur_y, clip_l, s3->accel.b2e8_pix, s3->accel.multifunc[0xe]);

    switch (cmd) {
        case 0: /*NOP (Short Stroke Vectors)*/
            if (s3->accel.ssv_state == 0)
                break;

            if (s3->accel.cmd & 0x08) { /*Radial*/
                while (count-- && (s3->accel.ssv_len >= 0) && !s3->ge_reset) {
                    if (s3_accel_clip(s3, s3_accel_clip_x(s3, s3->accel.cx & 0xfff), s3->accel.cy & 0xfff, clip_l, clip_r, clip_t, clip_b)) {
                        switch ((mix_dat & mix_mask) ? frgd_mix : bkgd_mix) {
                            case 0:
                                src_dat = bkgd_color;
                                break;
                            case 1:
                                src_dat = frgd_color;
                                break;
                            case 2:
                                src_dat = cpu_dat;
                                break;
                            case 3:
                                src_dat = 0;
                                break;

                            default:
                                break;
                        }

                        if (s3->accel.multifunc[0xe] & 0x100) {
                            if (s3->accel.multifunc[0xe] & 0x80) {
                                if (src_dat != compare)
                                    update = 0;
                                else
                                    update = 1;
                            } else {
                                if (src_dat == compare)
                                    update = 0;
                                else
                                    update = 1;
                            }
                        } else
                            update = 1;

                        if (update) {
                            READ(dstbase + (s3->accel.cy * s3->width * x_mul) + (s3->accel.cx * x_mul), dest_dat);

                            old_dest_dat = dest_dat;
                            MIX

                            if (s3->accel.ssv_draw && (s3->accel.ssv_len || !(s3->accel.cmd & 0x04))) {
                                WRITE(dstbase + (s3->accel.cy * s3->width * x_mul) + (s3->accel.cx * x_mul), dest_dat);
                            }
                        }
                    }

                    mix_dat <<= 1;
                    mix_dat |= 1;
                    if (s3->bpp == 0)
                        cpu_dat >>= 8;
                    else
                        cpu_dat >>= 16;

                    if (!s3->accel.ssv_len) {
                        s3->accel.cur_x = s3->accel.cx & 0xfff;
                        s3->accel.cur_y = s3->accel.cy & 0xfff;
                        break;
                    }

                    switch (s3->accel.ssv_dir & 0xe0) {
                        case 0x00:
                            s3->accel.cx++;
                            break;
                        case 0x20:
                            s3->accel.cx++;
                            s3->accel.cy--;
                            break;
                        case 0x40:
                            s3->accel.cy--;
                            break;
                        case 0x60:
                            s3->accel.cx--;
                            s3->accel.cy--;
                            break;
                        case 0x80:
                            s3->accel.cx--;
                            break;
                        case 0xa0:
                            s3->accel.cx--;
                            s3->accel.cy++;
                            break;
                        case 0xc0:
                            s3->accel.cy++;
                            break;
                        case 0xe0:
                            s3->accel.cx++;
                            s3->accel.cy++;
                            break;

                        default:
                            break;
                    }

                    s3->accel.ssv_len--;
                    s3->accel.cx &= 0xfff;
                    s3->accel.cy &= 0xfff;
                }
            }
            break;

        case 1: /*Draw line*/
            if (!cpu_input) {
                s3->accel.cx = (int16_t) (s3->accel.cur_x & 0xfff);
                s3->accel.cy = (int16_t) (s3->accel.cur_y & 0xfff);
                s3->accel.sy = s3->accel.maj_axis_pcnt;

                if (s3_cpu_src(s3)) {
                    s3->accel.line_wait = 1;
                    return; /*Wait for data from CPU*/
                }
            }

            if (s3->accel.cmd & 0x08) { /*Radial*/
                while (count-- && (s3->accel.sy >= 0) && !s3->ge_reset) {
                    if (s3_accel_clip(s3, s3_accel_clip_x(s3, s3->accel.cx & 0xfff), s3->accel.cy & 0xfff, clip_l, clip_r, clip_t, clip_b)) {
                        switch ((mix_dat & mix_mask) ? frgd_mix : bkgd_mix) {
                            case 0:
                                src_dat = bkgd_color;
                                break;
                            case 1:
                                src_dat = frgd_color;
                                break;
                            case 2:
                                src_dat = cpu_dat;
                                break;
                            case 3:
                                src_dat = 0;
                                break;

                            default:
                                break;
                        }

                        if (s3->accel.multifunc[0xe] & 0x100) {
                            if (s3->accel.multifunc[0xe] & 0x80) {
                                if (src_dat != compare)
                                    update = 0;
                                else
                                    update = 1;
                            } else {
                                if (src_dat == compare)
                                    update = 0;
                                else
                                    update = 1;
                            }
                        } else
                            update = 1;

                        if (update) {
                            READ(dstbase + (s3->accel.cy * s3->width * x_mul) + (s3->accel.cx * x_mul), dest_dat);

                            old_dest_dat = dest_dat;
                            MIX

                            if ((s3->accel.cmd & 0x10) && (s3->accel.sy || !(s3->accel.cmd & 0x04))) {
                                WRITE(dstbase + (s3->accel.cy * s3->width * x_mul) + (s3->accel.cx * x_mul), dest_dat);
                            }
                        }
                    }

                    mix_dat <<= 1;
                    mix_dat |= 1;
                    if (s3->bpp == 0)
                        cpu_dat >>= 8;
                    else
                        cpu_dat >>= 16;

                    if (!s3->accel.sy) {
                        s3->accel.cur_x     = s3->accel.cx & 0xfff;
                        s3->accel.cur_y     = s3->accel.cy & 0xfff;
                        s3->accel.line_wait = 0;
                        break;
                    }

                    switch (s3->accel.cmd & 0xe0) {
                        case 0x00:
                            s3->accel.cx++;
                            break;
                        case 0x20:
                            s3->accel.cx++;
                            s3->accel.cy--;
                            break;
                        case 0x40:
                            s3->accel.cy--;
                            break;
                        case 0x60:
                            s3->accel.cx--;
                            s3->accel.cy--;
                            break;
                        case 0x80:
                            s3->accel.cx--;
                            break;
                        case 0xa0:
                            s3->accel.cx--;
                            s3->accel.cy++;
                            break;
                        case 0xc0:
                            s3->accel.cy++;
                            break;
                        case 0xe0:
                            s3->accel.cx++;
                            s3->accel.cy++;
                            break;

                        default:
                            break;
                    }
                    s3->accel.sy--;
                    s3->accel.cx &= 0xfff;
                    s3->accel.cy &= 0xfff;
                }
            } else { /*Bresenham*/
                if (s3->accel.b2e8_pix && s3_cpu_src(s3) && (count == 16)) { /*Pattern on pixtrans (911/924)*/
                    count = s3->accel.maj_axis_pcnt + 1;
                    s3->accel.temp_cnt = 16;
                }

                while (count-- && (s3->accel.sy >= 0) && !s3->ge_reset) {
                    if (s3->accel.b2e8_pix && s3_cpu_src(s3) && !s3->accel.temp_cnt) {
                        mix_dat >>= 16;
                        s3->accel.temp_cnt = 16;
                    }

                    if (s3_accel_clip(s3, s3_accel_clip_x(s3, s3->accel.cx & 0xfff), s3->accel.cy & 0xfff, clip_l, clip_r, clip_t, clip_b)) {
                        switch ((mix_dat & mix_mask) ? frgd_mix : bkgd_mix) {
                            case 0:
                                src_dat = bkgd_color;
                                break;
                            case 1:
                                src_dat = frgd_color;
                                break;
                            case 2:
                                src_dat = cpu_dat;
                                break;
                            case 3:
                                src_dat = 0;
                                break;

                            default:
                                break;
                        }

                        if (s3->accel.multifunc[0xe] & 0x100) {
                            if (s3->accel.multifunc[0xe] & 0x80) {
                                if (src_dat != compare)
                                    update = 0;
                                else
                                    update = 1;
                            } else {
                                if (src_dat == compare)
                                    update = 0;
                                else
                                    update = 1;
                            }
                        } else
                            update = 1;

                        if (update) {
                            READ(dstbase + (s3->accel.cy * s3->width * x_mul) + (s3->accel.cx * x_mul), dest_dat);

                            old_dest_dat = dest_dat;
                            MIX

                            if ((s3->accel.cmd & 0x10) && (s3->accel.sy || !(s3->accel.cmd & 0x04))) {
                                WRITE(dstbase + (s3->accel.cy * s3->width * x_mul) + (s3->accel.cx * x_mul), dest_dat);
                            }
                        }
                    }

                    if (s3->accel.b2e8_pix && s3_cpu_src(s3)) {
                        if (s3->accel.temp_cnt > 0) {
                            s3->accel.temp_cnt--;
                            mix_dat <<= 1;
                            mix_dat |= 1;
                        }
                    } else {
                        mix_dat <<= 1;
                        mix_dat |= 1;
                    }

                    if (s3->bpp == 0)
                        cpu_dat >>= 8;
                    else
                        cpu_dat >>= 16;

                    if (!s3->accel.sy) {
                        s3->accel.cur_x     = s3->accel.cx & 0xfff;
                        s3->accel.cur_y     = s3->accel.cy & 0xfff;
                        s3->accel.line_wait = 0;
                        break;
                    }

                    if (s3->accel.cmd & 0x40) {
                        if (s3->accel.cmd & 0x80)
                            s3->accel.cy++;
                        else
                            s3->accel.cy--;

                        if (s3->accel.err_term >= 0) {
                            s3->accel.err_term = (int16_t) (s3->accel.err_term + s3->accel.destx_distp);
                            if (s3->accel.cmd & 0x20)
                                s3->accel.cx++;
                            else
                                s3->accel.cx--;
                        } else
                            s3->accel.err_term = (int16_t) (s3->accel.err_term + s3->accel.desty_axstp);
                    } else {
                        if (s3->accel.cmd & 0x20)
                            s3->accel.cx++;
                        else
                            s3->accel.cx--;

                        if (s3->accel.err_term >= 0) {
                            s3->accel.err_term = (int16_t) (s3->accel.err_term + s3->accel.destx_distp);
                            if (s3->accel.cmd & 0x80)
                                s3->accel.cy++;
                            else
                                s3->accel.cy--;
                        } else
                            s3->accel.err_term = (int16_t) (s3->accel.err_term + s3->accel.desty_axstp);
                    }

                    s3->accel.sy--;
                    s3->accel.cx &= 0xfff;
                    s3->accel.cy &= 0xfff;
                }
            }
            break;

        case 2: /*Rectangle fill*/
            if (!cpu_input) /*!cpu_input is trigger to start operation*/
            {
                s3->accel.sx = (int16_t) (s3->accel.maj_axis_pcnt & 0xfff);
                s3->accel.sy = (int16_t) (s3->accel.multifunc[0] & 0xfff);
                s3->accel.cx = (int16_t) (s3->accel.cur_x & 0xfff);
                s3->accel.cy = (int16_t) (s3->accel.cur_y & 0xfff);

                s3->accel.dest = dstbase + (s3->accel.cy * s3->width * x_mul);

                if (s3_cpu_src(s3)) {
                    s3->data_available = 0;
                    return; /*Wait for data from CPU*/
                } else if (s3_cpu_dest(s3)) {
                    s3->data_available = 1;
                    return;
                }
            }

            if (s3->accel.b2e8_pix && s3_cpu_src(s3) && (count == 16)) { /*Pattern on pixtrans (911/924)*/
                count = s3->accel.maj_axis_pcnt + 1;
                s3->accel.temp_cnt = 16;
            }

            while (count-- && (s3->accel.sy >= 0) && !s3->ge_reset) {
                if (s3->accel.b2e8_pix && s3_cpu_src(s3) && !s3->accel.temp_cnt) {
                    mix_dat >>= 16;
                    s3->accel.temp_cnt = 16;
                }

                if (s3_accel_clip(s3, s3_accel_clip_x(s3, s3->accel.cx), s3->accel.cy, clip_l, clip_r, clip_t, clip_b)) {
                    if (s3_cpu_src(s3) || !cpu_input) {
                        switch ((mix_dat & mix_mask) ? frgd_mix : bkgd_mix) {
                            case 0:
                                src_dat = bkgd_color;
                                break;
                            case 1:
                                src_dat = frgd_color;
                                break;
                            case 2:
                                src_dat = cpu_dat;
                                break;
                            case 3:
                                src_dat = 0;
                                break;

                            default:
                                break;
                        }

                        if (s3->accel.multifunc[0xe] & 0x100) {
                            if (s3->accel.multifunc[0xe] & 0x80) {
                                if (src_dat != compare)
                                    update = 0;
                                else
                                    update = 1;
                            } else {
                                if (src_dat == compare)
                                    update = 0;
                                else
                                    update = 1;
                            }
                        } else
                            update = 1;

                        if (update) {
                            READ(s3->accel.dest + (s3->accel.cx * x_mul), dest_dat);

                            old_dest_dat = dest_dat;
                            MIX

                            if (s3->accel.cmd & 0x10) {
                                WRITE(s3->accel.dest + (s3->accel.cx * x_mul), dest_dat);
                            }
                        }
                    }
                }

                if (s3->accel.b2e8_pix && s3_cpu_src(s3)) {
                    if (s3->accel.temp_cnt > 0) {
                        s3->accel.temp_cnt--;
                        mix_dat <<= 1;
                        mix_dat |= 1;
                    }
                } else {
                    mix_dat <<= 1;
                    mix_dat |= 1;
                }

                if (s3->bpp == 0)
                    cpu_dat >>= 8;
                else
                    cpu_dat >>= 16;

                if (s3->accel.cmd & 0x20)
                    s3->accel.cx++;
                else
                    s3->accel.cx--;

                s3->accel.cx &= 0xfff;
                s3->accel.sx--;
                if (s3->accel.sx < 0) {
                    s3->accel.sx = (int16_t) (s3->accel.maj_axis_pcnt & 0xfff);

                    if (s3->accel.cmd & 0x20)
                        s3->accel.cx = (int16_t) (s3->accel.cx - (s3->accel.sx + 1));
                    else
                        s3->accel.cx = (int16_t) (s3->accel.cx + (s3->accel.sx + 1));

                    if (s3->accel.cmd & 0x80)
                        s3->accel.cy++;
                    else
                        s3->accel.cy--;

                    s3->accel.cy &= 0xfff;
                    s3->accel.dest = dstbase + (s3->accel.cy * s3->width * x_mul);

                    s3->accel.sy--;

                    if (cpu_input) {
                        if (s3->accel.b2e8_pix) {
                            s3->accel.cur_x = s3->accel.cx;
                            s3->accel.cur_y = s3->accel.cy;
                        } else if ((s3->accel.sy < 0) && s3_cpu_src(s3)) {
                            /* After an image transfer, BUS SIZE (CMD bits 10-9) 11b leaves the
                               position one pixel past the end of the first line, in the X direction
                               of DRWG-DIR (bit 5, 1 = +X); the other bus sizes one line past the
                               last line (Trio32/64 p. 18-12, Trio64V+ p. 20-9). */
                            if ((s3->accel.cmd & 0x600) == 0x600) {
                                if (s3->accel.cmd & 0x20)
                                    s3->accel.cur_x = (s3->accel.cur_x + s3->accel.maj_axis_pcnt + 1) & 0xfff;
                                else
                                    s3->accel.cur_x = (s3->accel.cur_x - s3->accel.maj_axis_pcnt - 1) & 0xfff;
                            } else
                                s3->accel.cur_y = s3->accel.cy;
                        }
                        return;
                    }
                    if (s3->accel.sy < 0) {
                        s3->accel.cur_x = s3->accel.cx;
                        s3->accel.cur_y = s3->accel.cy;
                        return;
                    }
                }
            }
            break;

        case 3: /*Polygon Fill Solid (Vision868/968 and Trio64 only)*/
        case 4: /*4-point Trapezoid Fill Solid (Vision868/968 and Trio64 only)*/
        case 5: /*Bresenham Parameter Trapezoid Fill Solid (Vision868/968 and Trio64 only)*/
            {
                int x_count;

                if (s3->chip != S3_TRIO64 && s3->chip != S3_VISION968 && s3->chip != S3_VISION868)
                    break;

                if (cmd == 4)
                    trapezoid_setup(s3);
                else if (cmd == 5)
                    trapezoid_bres_setup(s3);
                else
                    polygon_setup(s3);

                if ((s3->accel.cmd & 0x100) && !cpu_input)
                    return; /*Wait for data from CPU*/

                while (!s3->ge_reset && polygon_row(s3, &x_count)) {
                    int y = s3->accel.poly_cy;

                    s3->accel.dest = dstbase + (y * s3->width * x_mul);

                    while (!s3->ge_reset && x_count-- && count--) {
                        if (s3_accel_clip(s3, s3_accel_clip_x(s3, s3->accel.poly_x & 0xfff), s3->accel.poly_cy & 0xfff, clip_l, clip_r, clip_t, clip_b)) {
                            switch (frgd_mix) {
                                case 0:
                                    src_dat = s3->accel.bkgd_color;
                                    break;
                                case 1:
                                    src_dat = s3->accel.frgd_color;
                                    break;
                                case 2:
                                    src_dat = cpu_dat;
                                    break;
                                case 3:
                                    src_dat = 0; /*Not supported?*/
                                    break;

                                default:
                                    break;
                            }

                            if (s3->accel.multifunc[0xe] & 0x100) {
                                if (s3->accel.multifunc[0xe] & 0x80) {
                                    if (src_dat != compare)
                                        update = 0;
                                    else
                                        update = 1;
                                } else {
                                    if (src_dat == compare)
                                        update = 0;
                                    else
                                        update = 1;
                                }
                            } else
                                update = 1;

                            if (update) {
                                READ(s3->accel.dest + (s3->accel.poly_x * x_mul), dest_dat);

                                old_dest_dat = dest_dat;
                                MIX

                                if (s3->accel.cmd & 0x10) {
                                    WRITE(s3->accel.dest + (s3->accel.poly_x * x_mul), dest_dat);
                                }
                            }
                        }
                        if (s3->bpp == 0)
                            cpu_dat >>= 8;
                        else
                            cpu_dat >>= 16;

                        s3->accel.poly_x++;
                    }

                    polygon_edge_down(s3, 0);
                    polygon_edge_down(s3, 1);

                    if (!count)
                        break;
                }

                polygon_end(s3);
            }
            break;

        case 6: /*BitBlt*/
            if (!cpu_input) { /*!cpu_input is trigger to start operation*/
                s3->accel.sx = (int16_t) (s3->accel.maj_axis_pcnt & 0xfff);
                s3->accel.sy = (int16_t) (s3->accel.multifunc[0] & 0xfff);

                s3->accel.dx = (int16_t) (s3->accel.destx_distp & 0xfff);
                s3->accel.dy = (int16_t) (s3->accel.desty_axstp & 0xfff);

                s3->accel.cx = (int16_t) (s3->accel.cur_x & 0xfff);
                s3->accel.cy = (int16_t) (s3->accel.cur_y & 0xfff);

                s3->accel.src  = srcbase + (s3->accel.cy * s3->width * x_mul);
                s3->accel.dest = dstbase + (s3->accel.dy * s3->width * x_mul);
            }

            if ((s3->accel.cmd & 0x100) && !cpu_input)
                return; /*Wait for data from CPU*/

            if (!cpu_input && (frgd_mix == 3) && !vram_mask && !(s3->accel.multifunc[0xe] & 0x100) && ((s3->accel.cmd & 0xa0) == 0xa0) && ((s3->accel.frgd_mix & 0xf) == 7) && ((s3->accel.bkgd_mix & 0xf) == 7)) {
                s3_log("Special BitBLT.\n");
                while (1) {
                    if (s3_accel_clip(s3, s3_accel_clip_x(s3, s3->accel.dx), s3->accel.dy, clip_l, clip_r, clip_t, clip_b)) {
                        READ(s3->accel.src + (s3->accel.cx * x_mul), src_dat);
                        READ(s3->accel.dest + (s3->accel.dx * x_mul), dest_dat);
                        dest_dat = (src_dat & wrt_mask) | (dest_dat & ~wrt_mask);

                        if (s3->accel.cmd & 0x10) {
                            WRITE(s3->accel.dest + (s3->accel.dx * x_mul), dest_dat);
                        }
                    }

                    s3->accel.cx++;
                    s3->accel.dx++;
                    s3->accel.sx--;
                    s3->accel.dx &= 0xfff;

                    if (s3->accel.sx < 0) {
                        s3->accel.sx = (int16_t) (s3->accel.maj_axis_pcnt & 0xfff);
                        s3->accel.cx = (int16_t) (s3->accel.cx - ((s3->accel.maj_axis_pcnt & 0xfff) + 1));
                        s3->accel.dx = (int16_t) (s3->accel.dx - ((s3->accel.maj_axis_pcnt & 0xfff) + 1));

                        s3->accel.cy++;
                        s3->accel.dy++;

                        s3->accel.src  = srcbase + (s3->accel.cy * s3->width * x_mul);
                        s3->accel.dest = dstbase + (s3->accel.dy * s3->width * x_mul);

                        s3->accel.sy--;

                        if (s3->accel.sy < 0) {
                            s3->accel.destx_distp = s3->accel.dx;
                            s3->accel.desty_axstp = s3->accel.dy;
                            return;
                        }
                    }
                }
            } else {
                s3_log("Normal blit, srcbase=%08x, dstbase=%08x, full=%04x, wrt_mask=%08x, extmultifunc0e=%03x, frgdmixval=%02x.\n", srcbase, dstbase, s3->accel.cmd, wrt_mask, s3->accel.multifunc[0x0e] & 0x180, s3->accel.frgd_mix);
                while (count-- && (s3->accel.sy >= 0) && !s3->ge_reset) {
                    if (s3_accel_clip(s3, s3_accel_clip_x(s3, s3->accel.dx), s3->accel.dy, clip_l, clip_r, clip_t, clip_b)) {
                        if (vram_mask && (s3->accel.cmd & 0x10)) {
                            READ(s3->accel.src + (s3->accel.cx * x_mul), mix_dat);
                            mix_dat = ((mix_dat & rd_mask) == rd_mask);
                            mix_dat = mix_dat ? mix_mask : 0;
                        }
                        switch ((mix_dat & mix_mask) ? frgd_mix : bkgd_mix) {
                            case 0:
                                src_dat = bkgd_color;
                                break;
                            case 1:
                                src_dat = frgd_color;
                                break;
                            case 2:
                                src_dat = cpu_dat;
                                break;
                            case 3:
                                READ(s3->accel.src + (s3->accel.cx * x_mul), src_dat);
                                if (vram_mask && (s3->accel.cmd & 0x10))
                                    src_dat = ((src_dat & rd_mask) == rd_mask);
                                break;

                            default:
                                break;
                        }

                        if (s3->accel.multifunc[0xe] & 0x100) {
                            if (s3->accel.multifunc[0xe] & 0x80) {
                                if (src_dat != compare)
                                    update = 0;
                                else
                                    update = 1;
                            } else {
                                if (src_dat == compare)
                                    update = 0;
                                else
                                    update = 1;
                            }
                        } else
                            update = 1;

                        if (update) {
                            READ(s3->accel.dest + (s3->accel.dx * x_mul), dest_dat);

                            old_dest_dat = dest_dat;
                            MIX

                            if ((!(s3->accel.cmd & 0x10) && vram_mask) || (s3->accel.cmd & 0x10)) {
                                WRITE(s3->accel.dest + (s3->accel.dx * x_mul), dest_dat);
                            }
                        }
                    }

                    mix_dat <<= 1;
                    mix_dat |= 1;

                    if (s3->bpp == 0)
                        cpu_dat >>= 8;
                    else
                        cpu_dat >>= 16;

                    if (s3->accel.cmd & 0x20) {
                        s3->accel.cx++;
                        s3->accel.dx++;
                    } else {
                        s3->accel.cx--;
                        s3->accel.dx--;
                    }
                    s3->accel.dx &= 0xfff;

                    s3->accel.sx--;
                    if (s3->accel.sx < 0) {
                        s3->accel.sx = (int16_t) (s3->accel.maj_axis_pcnt & 0xfff);
                        if (s3->accel.cmd & 0x20) {
                            s3->accel.cx = (int16_t) (s3->accel.cx - ((s3->accel.maj_axis_pcnt & 0xfff) + 1));
                            s3->accel.dx = (int16_t) (s3->accel.dx - ((s3->accel.maj_axis_pcnt & 0xfff) + 1));
                        } else {
                            s3->accel.cx = (int16_t) (s3->accel.cx + ((s3->accel.maj_axis_pcnt & 0xfff) + 1));
                            s3->accel.dx = (int16_t) (s3->accel.dx + ((s3->accel.maj_axis_pcnt & 0xfff) + 1));
                        }

                        if (s3->accel.cmd & 0x80) {
                            s3->accel.cy++;
                            s3->accel.dy++;
                        } else {
                            s3->accel.cy--;
                            s3->accel.dy--;
                        }

                        s3->accel.src  = srcbase + (s3->accel.cy * s3->width * x_mul);
                        s3->accel.dest = dstbase + (s3->accel.dy * s3->width * x_mul);

                        s3->accel.sy--;

                        if (cpu_input)
                            return;

                        if (s3->accel.sy < 0) {
                            s3->accel.destx_distp = s3->accel.dx;
                            s3->accel.desty_axstp = s3->accel.dy;
                            return;
                        }
                    }
                }
            }
            break;

        case 7: /*Pattern fill - BitBlt but with source limited to 8x8*/
            if (!cpu_input) /*!cpu_input is trigger to start operation*/
            {
                s3->accel.sx = (int16_t) (s3->accel.maj_axis_pcnt & 0xfff);
                s3->accel.sy = (int16_t) (s3->accel.multifunc[0] & 0xfff);

                s3->accel.dx = (int16_t) (s3->accel.destx_distp & 0xfff);
                s3->accel.dy = (int16_t) (s3->accel.desty_axstp & 0xfff);

                s3->accel.cx = (int16_t) (s3->accel.cur_x & 0xfff);
                s3->accel.cy = (int16_t) (s3->accel.cur_y & 0xfff);

                /*Align source with destination*/
                s3->accel.pattern = (s3->accel.cy * s3->width * x_mul) + (s3->accel.cx * x_mul);
                s3->accel.dest    = dstbase + (s3->accel.dy * s3->width * x_mul);

                s3->accel.cx = (int16_t) (s3->accel.dx & 7);
                s3->accel.cy = (int16_t) (s3->accel.dy & 7);

                s3->accel.src = srcbase + s3->accel.pattern + (s3->accel.cy * s3->width * x_mul);
            }

            if ((s3->accel.cmd & 0x100) && !cpu_input)
                return; /*Wait for data from CPU*/

            while (count-- && (s3->accel.sy >= 0) && !s3->ge_reset) {
                if (s3_accel_clip(s3, s3_accel_clip_x(s3, s3->accel.dx), s3->accel.dy, clip_l, clip_r, clip_t, clip_b)) {
                    if (vram_mask) {
                        READ(s3->accel.src + (s3->accel.cx * x_mul), mix_dat);
                        mix_dat = ((mix_dat & rd_mask) == rd_mask);
                        mix_dat = mix_dat ? mix_mask : 0;
                    }
                    switch ((mix_dat & mix_mask) ? frgd_mix : bkgd_mix) {
                        case 0:
                            src_dat = bkgd_color;
                            break;
                        case 1:
                            src_dat = frgd_color;
                            break;
                        case 2:
                            src_dat = cpu_dat;
                            break;
                        case 3:
                            READ(s3->accel.src + (s3->accel.cx * x_mul), src_dat);
                            if (vram_mask)
                                src_dat = ((src_dat & rd_mask) == rd_mask);
                            break;

                        default:
                            break;
                    }

                    if (s3->accel.multifunc[0xe] & 0x100) {
                        if (s3->accel.multifunc[0xe] & 0x80) {
                            if (src_dat != compare)
                                update = 0;
                            else
                                update = 1;
                        } else {
                            if (src_dat == compare)
                                update = 0;
                            else
                                update = 1;
                        }
                    } else
                        update = 1;

                    if (update) {
                        READ(s3->accel.dest + (s3->accel.dx * x_mul), dest_dat);

                        old_dest_dat = dest_dat;
                        MIX

                        if (s3->accel.cmd & 0x10) {
                            WRITE(s3->accel.dest + (s3->accel.dx * x_mul), dest_dat);
                        }
                    }
                }

                mix_dat <<= 1;
                mix_dat |= 1;
                if (s3->bpp == 0)
                    cpu_dat >>= 8;
                else
                    cpu_dat >>= 16;

                if (s3->accel.cmd & 0x20) {
                    s3->accel.cx = (int16_t) (((s3->accel.cx + 1) & 7) | (s3->accel.cx & ~7));
                    s3->accel.dx++;
                } else {
                    s3->accel.cx = (int16_t) (((s3->accel.cx - 1) & 7) | (s3->accel.cx & ~7));
                    s3->accel.dx--;
                }
                s3->accel.dx &= 0xfff;
                s3->accel.sx--;
                if (s3->accel.sx < 0) {
                    if (s3->accel.cmd & 0x20) {
                        s3->accel.cx = (int16_t) (((s3->accel.cx - (((s3->accel.maj_axis_pcnt & 0xfff) + 1))) & 7) | (s3->accel.cx & ~7));
                        s3->accel.dx = (int16_t) (s3->accel.dx - ((s3->accel.maj_axis_pcnt & 0xfff) + 1));
                    } else {
                        s3->accel.cx = (int16_t) (((s3->accel.cx + (((s3->accel.maj_axis_pcnt & 0xfff) + 1))) & 7) | (s3->accel.cx & ~7));
                        s3->accel.dx = (int16_t) (s3->accel.dx + ((s3->accel.maj_axis_pcnt & 0xfff) + 1));
                    }
                    s3->accel.sx = (int16_t) (s3->accel.maj_axis_pcnt & 0xfff);

                    if (s3->accel.cmd & 0x80) {
                        s3->accel.cy = (int16_t) (((s3->accel.cy + 1) & 7) | (s3->accel.cy & ~7));
                        s3->accel.dy++;
                    } else {
                        s3->accel.cy = (int16_t) (((s3->accel.cy - 1) & 7) | (s3->accel.cy & ~7));
                        s3->accel.dy--;
                    }

                    s3->accel.src  = srcbase + s3->accel.pattern + (s3->accel.cy * s3->width * x_mul);
                    s3->accel.dest = dstbase + (s3->accel.dy * s3->width * x_mul);

                    s3->accel.sy--;

                    if (cpu_input)
                        return;

                    if (s3->accel.sy < 0) {
                        s3->accel.destx_distp = s3->accel.dx;
                        s3->accel.desty_axstp = s3->accel.dy;
                        return;
                    }
                }
            }
            break;

        case 9: /*Polyline/2-Point Line (Vision868/968 and Trio64 only)*/
            {
                if ((s3->chip != S3_TRIO64) && (s3->chip != S3_VISION968) && (s3->chip != S3_VISION868))
                    break;

                if (!cpu_input) {
                    /* A Bresenham line from CUR to DEST (Vision968 5.4.3.11, p. 5-25). The chip works out the
                       parameters as the books tell software to for a line (MAX and MIN of the distances,
                       the error term 1 lower if X goes right: Vision968 ERR_TERM2, p. 2-9), leaves them
                       in MAJ_AXIS_PCNT, DESTY_AXSTP, DESTX_DIASTP and ERR_TERM, and draws MAX + 1 pixels,
                       so both end points, the last one unless CMD bit 2 is set (real Vision968). */
                    int adx;
                    int ady;

                    s3->accel.cx = (int16_t) (s3->accel.cur_x & 0xfff);
                    s3->accel.cy = (int16_t) (s3->accel.cur_y & 0xfff);
                    s3->accel.dx = (s3->accel.destx_distp & 0xfff) - s3->accel.cx;
                    s3->accel.dy = (s3->accel.desty_axstp & 0xfff) - s3->accel.cy;
                    adx          = ABS(s3->accel.dx);
                    ady          = ABS(s3->accel.dy);

                    s3->accel.maj_axis_pcnt = MAX(adx, ady);
                    s3->accel.desty_axstp   = 2 * MIN(adx, ady);
                    s3->accel.destx_distp   = 2 * (MIN(adx, ady) - MAX(adx, ady));
                    s3->accel.err_term      = 2 * MIN(adx, ady) - MAX(adx, ady) - (s3->accel.dx > 0);
                    s3->accel.sx            = (ady > adx); /* Y major */
                    s3->accel.sy            = s3->accel.maj_axis_pcnt;
                }

                if ((s3->accel.cmd & 0x100) && !cpu_input)
                    return; /*Wait for data from CPU*/

                while (count-- && (s3->accel.sy >= 0) && !s3->ge_reset) {
                    if (s3_accel_clip(s3, s3_accel_clip_x(s3, s3->accel.cx & 0xfff), s3->accel.cy & 0xfff, clip_l, clip_r, clip_t, clip_b)) {
                        src_dat = s3->accel.frgd_color;

                        if (s3->accel.multifunc[0xe] & 0x100) {
                            if (s3->accel.multifunc[0xe] & 0x80) {
                                if (src_dat != compare)
                                    update = 0;
                                else
                                    update = 1;
                            } else {
                                if (src_dat == compare)
                                    update = 0;
                                else
                                    update = 1;
                            }
                        } else
                            update = 1;

                        if (update) {
                            READ((s3->accel.cy * s3->width * x_mul) + (s3->accel.cx * x_mul), dest_dat);

                            old_dest_dat = dest_dat;
                            MIX

                            if ((s3->accel.cmd & 0x10) && (s3->accel.sy || !(s3->accel.cmd & 0x04))) {
                                WRITE((s3->accel.cy * s3->width * x_mul) + (s3->accel.cx * x_mul), dest_dat);
                            }
                        }
                    }

                    if (!s3->accel.sy) {
                        s3->accel.sy = -1; /* done */
                        break;
                    }

                    if (s3->accel.sx) {
                        s3->accel.cy += (s3->accel.dy < 0) ? -1 : 1;
                        if (s3->accel.err_term >= 0) {
                            s3->accel.err_term = (int16_t) (s3->accel.err_term + s3->accel.destx_distp);
                            s3->accel.cx += (s3->accel.dx < 0) ? -1 : 1;
                        } else
                            s3->accel.err_term = (int16_t) (s3->accel.err_term + s3->accel.desty_axstp);
                    } else {
                        s3->accel.cx += (s3->accel.dx < 0) ? -1 : 1;
                        if (s3->accel.err_term >= 0) {
                            s3->accel.err_term = (int16_t) (s3->accel.err_term + s3->accel.destx_distp);
                            s3->accel.cy += (s3->accel.dy < 0) ? -1 : 1;
                        } else
                            s3->accel.err_term = (int16_t) (s3->accel.err_term + s3->accel.desty_axstp);
                    }

                    s3->accel.sy--;
                    s3->accel.cx &= 0xfff;
                    s3->accel.cy &= 0xfff;
                }
                s3->accel.cur_x = s3->accel.cx;
                s3->accel.cur_y = s3->accel.cy;
            }
            break;

        case 11: /*Polygon Fill Pattern (Vision868/968 and Trio64 only)*/
        case 12: /*4-point Trapezoid Fill Pattern (Vision868/968 and Trio64 only)*/
        case 13: /*Bresenham Parameter Trapezoid Fill Pattern (Vision868/968 and Trio64 only)*/
            {
                int x_count;

                if ((s3->chip != S3_TRIO64) && (s3->chip != S3_VISION968) && (s3->chip != S3_VISION868))
                    break;

                if (cmd == 12)
                    trapezoid_setup(s3);
                else if (cmd == 13)
                    trapezoid_bres_setup(s3);
                else
                    polygon_setup(s3);

                if ((s3->accel.cmd & 0x100) && !cpu_input)
                    return; /*Wait for data from CPU*/

                while (!s3->ge_reset && polygon_row(s3, &x_count)) {
                    int y = s3->accel.poly_cy;

                    /* The 8x8 pattern sits at PAT_X/PAT_Y, tiled on 8-pixel screen boundaries. */
                    s3->accel.src  = srcbase + (((s3->accel.pat_y + (y & 7)) * s3->width) + s3->accel.pat_x) * x_mul;
                    s3->accel.dest = dstbase + (y * s3->width * x_mul);

                    while (!s3->ge_reset && x_count-- && count--) {
                        int pat_x = s3->accel.poly_x & 7;

                        if (s3_accel_clip(s3, s3_accel_clip_x(s3, s3->accel.poly_x & 0xfff), s3->accel.poly_cy & 0xfff, clip_l, clip_r, clip_t, clip_b)) {
                            if (vram_mask) {
                                READ(s3->accel.src + (pat_x * x_mul), mix_dat);
                                mix_dat = ((mix_dat & rd_mask) == rd_mask);
                                mix_dat = mix_dat ? mix_mask : 0;
                            }
                            switch ((mix_dat & mix_mask) ? frgd_mix : bkgd_mix) {
                                case 0:
                                    src_dat = s3->accel.bkgd_color;
                                    break;
                                case 1:
                                    src_dat = s3->accel.frgd_color;
                                    break;
                                case 2:
                                    src_dat = cpu_dat;
                                    break;
                                case 3:
                                    READ(s3->accel.src + (pat_x * x_mul), src_dat);
                                    if (vram_mask)
                                        src_dat = ((src_dat & rd_mask) == rd_mask);
                                    break;

                                default:
                                    break;
                            }

                            if (s3->accel.multifunc[0xe] & 0x100) {
                                if (s3->accel.multifunc[0xe] & 0x80) {
                                    if (src_dat != compare)
                                        update = 0;
                                    else
                                        update = 1;
                                } else {
                                    if (src_dat == compare)
                                        update = 0;
                                    else
                                        update = 1;
                                }
                            } else
                                update = 1;

                            if (update) {
                                READ(s3->accel.dest + (s3->accel.poly_x * x_mul), dest_dat);

                                old_dest_dat = dest_dat;
                                MIX

                                if (s3->accel.cmd & 0x10) {
                                    WRITE(s3->accel.dest + (s3->accel.poly_x * x_mul), dest_dat);
                                }
                            }
                        }
                        if (s3->bpp == 0)
                            cpu_dat >>= 8;
                        else
                            cpu_dat >>= 16;

                        mix_dat <<= 1;
                        mix_dat |= 1;

                        s3->accel.poly_x++;
                    }

                    polygon_edge_down(s3, 0);
                    polygon_edge_down(s3, 1);

                    if (!count)
                        break;
                }

                polygon_end(s3);
            }
            break;

        case 14: /*ROPBlt (Vision868/968 only)*/
            ;
            uint32_t mono_pattern[8][8] = { 0 };
            int use_rop_mix = 0;

            if ((s3->chip != S3_VISION968) && (s3->chip != S3_VISION868))
                break;

            if (!cpu_input) /*!cpu_input is trigger to start operation*/
            {
                s3->accel.sx = (int16_t) (s3->accel.maj_axis_pcnt & 0xfff);
                s3->accel.sy = (int16_t) (s3->accel.multifunc[0] & 0xfff);

                s3->accel.dx = (int16_t) (s3->accel.destx_distp & 0xfff);
                s3->accel.dy = (int16_t) (s3->accel.desty_axstp & 0xfff);

                s3->accel.cx = (int16_t) (s3->accel.cur_x & 0xfff);
                s3->accel.cy = (int16_t) (s3->accel.cur_y & 0xfff);

                s3->accel.px = (int16_t) (s3->accel.pat_x & 0xfff);
                s3->accel.py = (int16_t) (s3->accel.pat_y & 0xfff);

                if (((s3->accel.multifunc[0xa] & 0xc0) != 0x80) || (!(s3->accel.cmd & 0x02))) {
                    if ((s3->bpp == 2) && ((s3->accel.cmd & 0x600) == 0x400) && (s3->accel.cmd & 0x100) && ((frgd_mix == 2) || (bkgd_mix == 2))) {
                        s3->is_24bpp = 1;
                        s3->accel.dx *= x_mul;
                        s3->accel.px *= x_mul;
                        s3->accel.sx *= x_mul;
                        s3->accel.sx += 2;
                    } else
                        s3->is_24bpp = 0;
                } else
                    s3->is_24bpp = 0;

                s3->accel.dest    = dstbase + (s3->accel.dy * s3->width * x_mul);
                s3->accel.src     = srcbase + (s3->accel.cy * s3->width * x_mul);
                s3->accel.pattern = (s3->accel.py * s3->width * x_mul);
                s3->accel.xy_count = 0;
                s3_log("ROPBLT=%04x, BPP=%d, PIXCntl=%04x, Misc1=%04x, PATBKGDCOL=%08x, PATFRGDCOL=%08x, COLBKGDCOL=%08x, COLFRGDCOL=%08x, SX=%d, SY=%d, PX=%d, PY=%d, DX=%d, DY=%d, CX=%d, CY=%d, FRGDSEL=%02x, BKGDSEL=%02x, RDMASK=%08x, WRTMASK=%08x, ROPMIX=%03x, pitch=%d.\n", s3->accel.cmd, s3->bpp, s3->accel.multifunc[0xa], s3->accel.multifunc[0xe], s3->accel.pat_bg_color, s3->accel.pat_fg_color, s3->accel.bkgd_color, s3->accel.frgd_color, s3->accel.sx, s3->accel.sy, s3->accel.pat_x, s3->accel.pat_y, s3->accel.dx, s3->accel.dy, s3->accel.cx, s3->accel.cy, s3->accel.frgd_mix, s3->accel.bkgd_mix, s3->accel.rd_mask, s3->accel.wrt_mask, s3->accel.ropmix, s3->width);
            }

            if ((s3->accel.cmd & 0x100) && !cpu_input)
                return; /*Wait for data from CPU*/

            /* Mono pattern table for the packed 24 bpp CPU transfer path below only. */
            if (s3->is_24bpp && (s3->accel.ropmix & 0x100)) {
                switch (s3->accel.cmd & 0x600) {
                    case 0x000:
                    case 0x600:
                        mix_dat &= 0xff;
                        break;
                    case 0x200:
                        mix_dat &= 0xffff;
                        break;
                    default:
                        break;
                }

                if (cpu_input) {
                    if (((s3->accel.multifunc[0xa] & 0xc0) == 0x80) || (s3->accel.cmd & 0x02)) {
                        if ((frgd_mix < 2) || (bkgd_mix < 2))
                            use_rop_mix = 3;
                    } else {
                        if ((frgd_mix == 2) || (bkgd_mix == 2))
                            use_rop_mix = 2;
                    }
                } else {
                    if ((s3->accel.multifunc[0xa] & 0xc0) != 0x80) {
                        if ((frgd_mix == 3) || (bkgd_mix == 3))
                            use_rop_mix = 1;
                    }
                }

                if (use_rop_mix == 3) {
                    for (uint8_t y = 0; y < 8; y++) {
                        for (uint8_t x = 0; x < 8; x++) {
                            mono_pattern[y][7 - x] = (mix_dat & (1 << (x + y * 8))) & 0x80000000;
                        }
                    }
                } else if (use_rop_mix == 2) {
                    for (uint8_t y = 0; y < 8; y++) {
                        for (uint8_t x = 0; x < 8; x++) {
                            mono_pattern[y][7 - x] = (cpu_dat & (1 << (x + y * 8))) & 0x80000000;
                        }
                    }
                } else if (use_rop_mix <= 1) {
                    if (use_rop_mix == 0)
                        frgd_mix = 3;

                    uint32_t vram_dat = 0;

                    for (uint8_t y = 0; y < 8; y++) {
                        for (uint8_t x = 0; x < 8; x++) {
                            switch (s3->bpp) {
                                default:
                                case 0:
                                    vram_dat = vram[(((s3->accel.py + y) * s3->width * x_mul) + ((s3->accel.px + x) * x_mul)) & s3->vram_mask];
                                    if ((s3->accel.dx & 1) == (s3->accel.dy & 1))
                                        mono_pattern[y][7 - x] = vram_dat & 0x80;
                                    else
                                        mono_pattern[y][7 - x] = !(vram_dat & 0x80);
                                    break;
                                case 1:
                                    vram_dat = *(uint16_t *)&vram[(((s3->accel.py + y) * s3->width * x_mul) + ((s3->accel.px + x) * x_mul)) & s3->vram_mask];
                                    if ((s3->accel.dx & 1) == (s3->accel.dy & 1))
                                        mono_pattern[y][7 - x] = vram_dat & 0x8000;
                                    else
                                        mono_pattern[y][7 - x] = !(vram_dat & 0x8000);
                                    break;
                                case 2:
                                    if (s3->is_24bpp && cpu_input) {
                                        vram_dat = vram[(((s3->accel.py + y) * s3->width * x_mul) + s3->accel.px + x + 3) & s3->vram_mask];
                                        if ((s3->accel.dx & 1) == (s3->accel.dy & 1))
                                            mono_pattern[y][7 - x] = vram_dat & 0x80;
                                        else
                                            mono_pattern[y][7 - x] = !(vram_dat & 0x80);
                                    } else {
                                        vram_dat = (*(uint32_t *) &vram[(((s3->accel.py + y) * s3->width * x_mul) + ((s3->accel.px + x) * x_mul)) & s3->vram_mask]) & 0xffffff;
                                        if ((s3->accel.dx & 1) == (s3->accel.dy & 1))
                                            mono_pattern[y][7 - x] = vram_dat & 0x800000;
                                        else
                                            mono_pattern[y][7 - x] = !(vram_dat & 0x800000);
                                    }
                                    break;
                                case 3:
                                    vram_dat = *(uint32_t *)&vram[(((s3->accel.py + y) * s3->width * x_mul) + ((s3->accel.px + x) * x_mul)) & s3->vram_mask];
                                    if ((s3->accel.dx & 1) == (s3->accel.dy & 1))
                                        mono_pattern[y][7 - x] = vram_dat & 0x80000000;
                                    else
                                        mono_pattern[y][7 - x] = !(vram_dat & 0x80000000);
                                    break;
                            }
                        }
                    }
                }
            }

            if (s3->is_24bpp && cpu_input) {
                uint32_t old_cpu_dat = 0;
                int x_count = 0;

                old_cpu_dat = cpu_dat;

                switch (s3->accel.xy_count) {
                    case 0: /*33221100 = 22 11 00*/
                    default:
                        s3->accel.dat_buf = (cpu_dat >> 24) & 0xff;
                        break;
                    case 1: /*33221100 = 11 00 33*/
                        cpu_dat = s3->accel.dat_buf | ((cpu_dat & 0xffffff) << 8);
                        s3->accel.dat_buf = (old_cpu_dat >> 16) & 0xffff;
                        break;
                    case 2: /*33221100 = 00 33 22*/
                        cpu_dat = s3->accel.dat_buf | ((cpu_dat & 0xffff) << 16);
                        s3->accel.dat_buf = (old_cpu_dat >> 8) & 0xffffff;
                        break;
                    case 3: /*33221100 = 33 22 11*/
                        cpu_dat = s3->accel.dat_buf | ((cpu_dat & 0xff) << 24);
                        break;
                }

                count = 4;
                while (count-- && (s3->accel.sy >= 0) && !s3->ge_reset) {
                    if (s3_accel_clip(s3, s3_accel_clip_x(s3, s3->accel.dx), s3->accel.dy, clip_l * x_mul, clip_r * x_mul, clip_t, clip_b)) {
                        src_dat = cpu_dat & 0xff;

                        if (s3->accel.ropmix & 0x100) { /*Mono pattern used*/
                            if (use_rop_mix <= 1)
                                pat_dat = mono_pattern[s3->accel.py & 7][s3->accel.px & 7] ? ((s3->accel.pat_fg_color >> (x_count << 3)) & 0xff) : ((s3->accel.pat_bg_color >> (x_count << 3)) & 0xff);
                            else {
                                switch (mono_pattern[s3->accel.py & 7][s3->accel.px & 7] ? (frgd_mix & 1) : (bkgd_mix & 1)) {
                                    case 0:
                                        pat_dat = ((s3->accel.pat_bg_color >> (x_count << 3)) & 0xff);
                                        break;
                                    case 1:
                                        pat_dat = ((s3->accel.pat_fg_color >> (x_count << 3)) & 0xff);
                                        break;
                                    default:
                                        break;
                                }
                            }
                        } else
                            pat_dat = cpu_dat & 0xff;

                        if (s3->accel.multifunc[0xe] & 0x100) {
                            if (s3->accel.multifunc[0xe] & 0x80) {
                                if (src_dat != compare)
                                    update = 0;
                                else
                                    update = 1;
                            } else {
                                if (src_dat == compare)
                                    update = 0;
                                else
                                    update = 1;
                            }
                        } else
                            update = 1;

                        if (update) {
                            dest_dat = s3_accel_read_pixel(s3, s3->accel.dest + s3->accel.dx);

                            ROPMIX
                            out = (out & wrt_mask) | (old_dest_dat & ~wrt_mask);

                            if (s3->accel.cmd & 0x10) {
                                s3_accel_write_pixel(s3, s3->accel.dest + s3->accel.dx, out & 0xff);
                            }
                        }
                    }
                    x_count++;
                    cpu_dat >>= 8;
                    s3->accel.xy_count = (s3->accel.xy_count + 1) & 3;

                    if (s3->accel.cmd & 0x20) {
                        s3->accel.dx++;
                        s3->accel.px++;
                    } else {
                        s3->accel.dx--;
                        s3->accel.px--;
                    }
                    s3->accel.sx--;
                    if (s3->accel.sx < 0) {
                        s3->accel.sx = (int16_t) (s3->accel.maj_axis_pcnt & 0xfff);
                        s3->accel.dx = (int16_t) (s3->accel.destx_distp & 0xfff);
                        s3->accel.px = (int16_t) (s3->accel.pat_x & 0xfff);

                        s3->accel.sx *= x_mul;
                        s3->accel.dx *= x_mul;
                        s3->accel.px *= x_mul;
                        s3->accel.sx += 2;
                        s3->accel.xy_count = 0;

                        if (s3->accel.cmd & 0x80) {
                            s3->accel.dy++;
                            s3->accel.py++;
                        } else {
                            s3->accel.dy--;
                            s3->accel.py--;
                        }
                        s3->accel.dest = dstbase + (s3->accel.dy * s3->width * x_mul);
                        s3->accel.sy--;
                        return;
                    }
                }
                break;
            }

            while (count-- && (s3->accel.sy >= 0) && !s3->ge_reset) {
                if (s3_accel_clip(s3, s3_accel_clip_x(s3, s3->accel.dx), s3->accel.dy, clip_l, clip_r, clip_t, clip_b)) {
                    switch ((mix_dat & mix_mask) ? frgd_mix : bkgd_mix) {
                        case 0:
                            src_dat = s3->accel.bkgd_color;
                            break;
                        case 1:
                            src_dat = s3->accel.frgd_color;
                            break;
                        case 2:
                            src_dat = cpu_dat;
                            break;
                        case 3:
                            READ(s3->accel.src + (s3->accel.cx * x_mul), src_dat);
                            break;

                        default:
                            break;
                    }

                    /* The 8x8 pattern at PAT_X/PAT_Y, aligned to the screen (column x & 7, line y & 7),
                       whatever the source; a mono pattern pixel selects PAT_FG_COLOR when it has all the
                       RD_MASK bits, else PAT_BG_COLOR (Vision968 5.4.3.18 and table 2-1). */
                    READ(srcbase + ((((s3->accel.pat_y & 0xfff) + (s3->accel.dy & 7)) * s3->width) + (s3->accel.pat_x & 0xfff) + (s3->accel.dx & 7)) * x_mul, pat_dat);
                    if (s3->accel.ropmix & 0x100)
                        pat_dat = ((pat_dat & rd_mask) == rd_mask) ? s3->accel.pat_fg_color : s3->accel.pat_bg_color;

                    if (s3->accel.multifunc[0xe] & 0x100) {
                        if (s3->accel.multifunc[0xe] & 0x80) {
                            if (src_dat != compare)
                                update = 0;
                            else
                                update = 1;
                        } else {
                            if (src_dat == compare)
                                update = 0;
                            else
                                update = 1;
                        }
                    } else
                        update = 1;

                    if (update) {
                        READ(s3->accel.dest + (s3->accel.dx * x_mul), dest_dat);

                        ROPMIX
                        out = (out & wrt_mask) | (old_dest_dat & ~wrt_mask);

                        if (s3->accel.cmd & 0x10) {
                            WRITE(s3->accel.dest + (s3->accel.dx * x_mul), out);
                        }
                    }
                }
                mix_dat <<= 1;
                mix_dat |= 1;

                if (s3->bpp == 0)
                    cpu_dat >>= 8;
                else
                    cpu_dat >>= 16;

                if (s3->accel.cmd & 0x20) {
                    s3->accel.cx++;
                    s3->accel.dx++;
                    s3->accel.px++;
                } else {
                    s3->accel.cx--;
                    s3->accel.dx--;
                    s3->accel.px--;
                }
                s3->accel.sx--;
                if (s3->accel.sx < 0) {
                    s3->accel.sx = (int16_t) (s3->accel.maj_axis_pcnt & 0xfff);
                    if (s3->accel.cmd & 0x20) {
                        s3->accel.cx = (int16_t) (s3->accel.cx - (s3->accel.sx + 1));
                        s3->accel.dx = (int16_t) (s3->accel.dx - (s3->accel.sx + 1));
                        s3->accel.px = (int16_t) (s3->accel.px - (s3->accel.sx + 1));
                    } else {
                        s3->accel.cx = (int16_t) (s3->accel.cx + (s3->accel.sx + 1));
                        s3->accel.dx = (int16_t) (s3->accel.dx + (s3->accel.sx + 1));
                        s3->accel.px = (int16_t) (s3->accel.px + (s3->accel.sx + 1));
                    }

                    if (s3->accel.cmd & 0x80) {
                        s3->accel.cy++;
                        s3->accel.dy++;
                        s3->accel.py++;
                    } else {
                        s3->accel.cy--;
                        s3->accel.dy--;
                        s3->accel.py--;
                    }
                    s3->accel.src     = srcbase + (s3->accel.cy * s3->width * x_mul);
                    s3->accel.dest    = dstbase + (s3->accel.dy * s3->width * x_mul);
                    s3->accel.pattern = (s3->accel.py * s3->width * x_mul);

                    s3->accel.sy--;

                    /* After the last line, also with a CPU source (real Vision968). */
                    if (s3->accel.sy < 0) {
                        s3->accel.destx_distp = s3->accel.dx;
                        s3->accel.desty_axstp = s3->accel.dy;
                        return;
                    }

                    if (cpu_input)
                        return;
                }
            }
            break;

        default:
            break;
    }
}

static uint8_t
s3_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    const s3_t   *s3   = (s3_t *) priv;
    const svga_t *svga = &s3->svga;

    switch (addr) {
        case 0x00:
            return 0x33; /*'S3'*/
        case 0x01:
            return 0x53;

        case 0x02:
            return s3->id_ext_pci;
        case 0x03:
            return (s3->chip == S3_TRIO64V2) ? 0x89 : 0x88;

        case PCI_REG_COMMAND:
            if (s3->chip == S3_VISION968 || s3->chip == S3_VISION868)
                return s3->pci_regs[PCI_REG_COMMAND] | 0x80; /*Respond to IO and memory accesses*/
            else
                return s3->pci_regs[PCI_REG_COMMAND]; /*Respond to IO and memory accesses*/
            break;

        case 0x07:
            return (s3->chip == S3_TRIO64V2) ? (s3->pci_regs[0x07] & 0x36) : (1 << 1); /*Medium DEVSEL timing*/

        case 0x08:
            switch (s3->chip) { /*Revision ID*/
                case S3_TRIO64V:
                    return 0x40;
                case S3_TRIO64V2:
                    return 0x16; /*Confirmed on an onboard 64V2/DX*/
                default:
                    return 0x00;
            }
            break;
        case 0x09:
            return 0; /*Programming interface*/

        case 0x0a:
            if (s3->chip >= S3_TRIO32 || s3->chip == S3_VISION968 || s3->chip == S3_VISION868)
                return 0x00; /*Supports VGA interface*/
            else
                return 0x01;
            break;
        case 0x0b:
            if (s3->chip >= S3_TRIO32 || s3->chip == S3_VISION968 || s3->chip == S3_VISION868)
                return 0x03;
            else
                return 0x00;
            break;

        case 0x0d:
            return (s3->chip == S3_TRIO64V2) ? (s3->pci_regs[0x0d] & 0xf8) : 0x00;

        case 0x12:
            return ((s3->chip == S3_VISION868) || (s3->chip == S3_VISION968) || (s3->chip >= S3_TRIO64V)) ? 0x00 :
                       (svga->crtc[0x5a] & 0x80);

        case 0x13:
            return ((s3->chip == S3_VISION868) || (s3->chip == S3_VISION968) || (s3->chip >= S3_TRIO64V)) ?
                       (svga->crtc[0x59] & 0xfc) : svga->crtc[0x59];

        case 0x2c ... 0x2f:
            if (s3->chip == S3_TRIO64V2)
                return svga->crtc[0x81 + (addr & 0x03)];
            break;

        case 0x30:
            return s3->has_bios ? (s3->pci_regs[0x30] & 0x01) : 0x00; /*BIOS ROM address*/
        case 0x31:
            return 0x00;
        case 0x32:
            return s3->has_bios ? s3->pci_regs[0x32] : 0x00;
        case 0x33:
            return s3->has_bios ? s3->pci_regs[0x33] : 0x00;

        case 0x3c:
            return s3->int_line;
        case 0x3d:
            return PCI_INTA;

        case 0x3e:
            return (s3->chip == S3_TRIO64V2) ? 0x04 : 0x00;
        case 0x3f:
            return (s3->chip == S3_TRIO64V2) ? 0xff : 0x00;

        default:
            break;
    }
    return 0;
}

static void
s3_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    s3_t   *s3   = (s3_t *) priv;
    svga_t *svga = &s3->svga;

    switch (addr) {
        case 0x00:
        case 0x01:
        case 0x02:
        case 0x03:
        case 0x08:
        case 0x09:
        case 0x0a:
        case 0x0b:
        case 0x3d:
        case 0x3e:
        case 0x3f:
            if (s3->chip == S3_TRIO64V2)
                return;
            break;

        case PCI_REG_COMMAND:
            if (s3->chip >= S3_TRIO64V)
                s3->pci_regs[PCI_REG_COMMAND] = (val & 0x27);
            else
                s3->pci_regs[PCI_REG_COMMAND] = (val & 0x23);

            s3_update_decoding(s3);
            return;

        case 0x07:
            if (s3->chip == S3_TRIO64V2) {
                s3->pci_regs[0x07] &= ~(val & 0x30);
                return;
            }
            break;

        case 0x0d:
            if (s3->chip == S3_TRIO64V2) {
                s3->pci_regs[0x0d] = val & 0xf8;
                return;
            }
            break;

        case 0x12:
            if (s3->chip < S3_TRIO64V) {
                svga->crtc[0x5a] = val & 0x80;
                s3_updatemapping(s3);
            }
            break;

        case 0x13:
            svga->crtc[0x59] = (s3->chip >= S3_TRIO64V) ? (val & 0xfc) : val;
            s3_updatemapping(s3);
            break;

        case 0x30:
        case 0x32:
        case 0x33:
            if (!s3->has_bios)
                return;
            s3->pci_regs[addr] = val;
            if (s3->pci_regs[0x30] & 0x01) {
                uint32_t vbiosaddr  = (s3->pci_regs[0x32] << 16) | (s3->pci_regs[0x33] << 24);
                mem_mapping_set_addr(&s3->bios_rom.mapping, vbiosaddr , 0x8000);
            } else {
                mem_mapping_disable(&s3->bios_rom.mapping);
            }
            return;

        case 0x3c:
            s3->int_line = val;
            return;

        default:
            break;
    }
}

/* Graphics engine reset, on the FIFO thread: drop everything queued and clear
   the engine state.  s3_ge_reset() waits on the CPU thread until this is done. */
static void
s3_ge_reset_fifo(s3_t *s3)
{
    s3->fifo_read_idx  = s3->fifo_write_idx;
    s3->accel.cmd      = 0;
    s3->force_busy     = 0;
    s3->data_available = 0;
    s3->subsys_stat &= ~INT_GE_BSY;
    s3->ge_reset = 0;
}

static void
mach64_fifo_thread(void *param)
{
    s3_t    *s3 = (s3_t *) param;
    uint64_t start_time;
    uint64_t end_time;

    while (s3->fifo_thread_run) {
        thread_set_event(s3->fifo_not_full_event);
        thread_wait_event(s3->wake_fifo_thread, -1);
        thread_reset_event(s3->wake_fifo_thread);
        if (s3->ge_reset)
            s3_ge_reset_fifo(s3);
        s3->blitter_busy = 1;
        while (!FIFO_EMPTY) {
            if (s3->ge_reset) {
                s3_ge_reset_fifo(s3);
                break;
            }
            start_time         = plat_timer_read();
            fifo_entry_t *fifo = &s3->fifo[s3->fifo_read_idx & FIFO_MASK];

            switch (fifo->addr_type & FIFO_TYPE) {
                case FIFO_WRITE_BYTE:
                    s3_accel_write_fifo(s3, fifo->addr_type & FIFO_ADDR, fifo->val);
                    break;
                case FIFO_WRITE_WORD:
                    s3_accel_write_fifo_w(s3, fifo->addr_type & FIFO_ADDR, fifo->val);
                    break;
                case FIFO_WRITE_DWORD:
                    s3_accel_write_fifo_l(s3, fifo->addr_type & FIFO_ADDR, fifo->val);
                    break;
                case FIFO_OUT_BYTE:
                    /* WSN-V drivers finish odd-byte monochrome rows with a lone
                       low byte in 16-bit, byte-swapped PIX_TRANS mode. */
                    if (((fifo->addr_type & FIFO_ADDR) == 0xe2e8) && s3_is_pc98_wsn_v(s3) &&
                        ((s3->accel.cmd & 0xff02) == 0x5302) && ((s3->accel.multifunc[0xa] & 0xc0) == 0x80) &&
                        (s3->accel.sx < 8))
                        s3_accel_out_fifo_w(s3, 0xe2e8, fifo->val);
                    else
                        s3_accel_out_fifo(s3, fifo->addr_type & FIFO_ADDR, fifo->val);
                    break;
                case FIFO_OUT_WORD:
                    s3_accel_out_fifo_w(s3, fifo->addr_type & FIFO_ADDR, fifo->val);
                    break;
                case FIFO_OUT_DWORD:
                    s3_accel_out_fifo_l(s3, fifo->addr_type & FIFO_ADDR, fifo->val);
                    break;

                default:
                    break;
            }

            s3->fifo_read_idx++;
            fifo->addr_type = FIFO_INVALID;

            if (FIFO_ENTRIES > 0xe000)
                thread_set_event(s3->fifo_not_full_event);

            end_time = plat_timer_read();
            s3->blitter_time += (end_time - start_time);
        }
        s3->blitter_busy = 0;
        s3->subsys_stat |= INT_FIFO_EMP;
        s3_update_irqs(s3);
    }
}

static int vram_sizes[] = {
    7, /*512 kB*/
    6, /*1 MB*/
    4, /*2 MB*/
    0,
    0, /*4 MB*/
    0,
    0, /*6 MB*/
    0,
    3 /*8 MB*/
};

static void
s3_disable_handlers(s3_t *s3)
{
    if (s3->pci || s3_has_setup_enable(s3) || s3_has_vse_3c3(s3))
        s3_io_remove(s3);

    mem_mapping_disable(&s3->linear_mapping);
    mem_mapping_disable(&s3->mmio_mapping);
    mem_mapping_disable(&s3->new_mmio_mapping);
    mem_mapping_disable(&s3->svga.mapping);
    if (s3->pci)
        mem_mapping_disable(&s3->bios_rom.mapping);

    /* Save all the mappings and the timers because they are part of linked lists. */
    s3->reset_state->linear_mapping   = s3->linear_mapping;
    s3->reset_state->mmio_mapping     = s3->mmio_mapping;
    s3->reset_state->new_mmio_mapping = s3->new_mmio_mapping;
    s3->reset_state->svga.mapping     = s3->svga.mapping;
    s3->reset_state->bios_rom.mapping = s3->bios_rom.mapping;

    s3->reset_state->svga.timer       = s3->svga.timer;
    s3->reset_state->svga.timer_8514  = s3->svga.timer_8514;
    s3->reset_state->svga.timer_xga   = s3->svga.timer_xga;

    /* Standalone accelerators attach after the S3 reset image is captured.
       Their port handlers still refer to this SVGA core after reset. */
    s3->reset_state->svga.dev8514       = s3->svga.dev8514;
    s3->reset_state->svga.ext8514       = s3->svga.ext8514;
    s3->reset_state->svga.clock_gen8514 = s3->svga.clock_gen8514;
    s3->reset_state->svga.xga           = s3->svga.xga;

    memset(s3->svga.vram, 0x00, s3->svga.vram_max + 8);
    memset(s3->svga.changedvram, 0x00, (s3->svga.vram_max >> 12) + 1);
}

static void
s3_reset(void *priv)
{
    s3_t *s3          = (s3_t *) priv;
    s3_t *reset_state = s3->reset_state;

    if (reset_state != NULL) {
        if (s3->mx2) {
            scenic_mx2_reset(s3->mx2);
            if (s3->pci)
                pci_clear_irq(s3->pci_slot, PCI_INTA, &s3->irq_state);
        }
        s3_disable_handlers(s3);
        s3->accel.multifunc[0xd] = 0x000;
        s3->accel.multifunc[0xe] = 0x000;
        s3_log("S3 reset done.\n");
        s3->force_busy = 0;
        s3->blitter_busy = 0;
        s3->ge_reset       = 0;
        s3->fifo_read_idx = 0;
        s3->fifo_write_idx = 0;
        if (s3->pci)
            s3->reset_state->pci_slot = s3->pci_slot;

        *s3 = *s3->reset_state;
        if (s3_has_setup_enable(s3) || s3_has_vse_3c3(s3))
            s3_update_decoding(s3);
    } else
        s3_log("NULL reset.\n");
}

/* XFree86 3.3.6, XF98_NECS3 _necportconvert(): VGA registers start
 * at 1B0h, and each 8514 register pair occupies a four-byte slot. */
static uint16_t
pc98_accel_port(unsigned off)
{
    unsigned slot = off & ~3u;
    if ((slot >= 0x240 && slot <= 0x248) ||
        (slot >= 0x280 && slot <= 0x2bc) || slot == 0x2e0)
        return (uint16_t) (((slot - 0x200 + 2) << 8) | (0xe8 + (off & 3)));
    return 0;
}

static uint8_t
pc98_s3_readb(uint32_t addr, void *priv)
{
    s3_t *s3 = priv;
    unsigned off = addr & 0xfff;
    if (s3->card_type == S3_PC9801_85 && !s3->pc98_wab.io_enable)
        return 0xff;
    if (off >= 0x1b0 && off <= 0x1df)
        return s3_in(off + 0x200, priv);
    uint16_t port = pc98_accel_port(off);
    return port ? s3_accel_in(port, priv) : 0xff;
}

static void
pc98_s3_writeb(uint32_t addr, uint8_t val, void *priv)
{
    s3_t *s3 = priv;
    unsigned off = addr & 0xfff;
    if (s3->card_type == S3_PC9801_85) {
        if (off == 2) {
            /* POS gates access but reads FFh even when enabled. */
            s3->pc98_wab.io_enable = val & 1;
            return;
        }
        if (!s3->pc98_wab.io_enable)
            return;
    }
    /* NEC's ACCMXX driver streams host pixels through the upper half of
     * the aperture, in addition to the PIX_TRANS register at 02E0h. */
    if (off >= 0x800) {
        s3_accel_write(off, val, priv);
    } else if (off >= 0x1b0 && off <= 0x1df) {
        s3_out(off + 0x200, val, s3);
        /* Generic VGA GC6 writes can re-enable the ISA banked aperture. */
        if (s3->card_type == S3_PC9801_85 || (off == 0x1cf && (s3->svga.gdcaddr & 15) == 6))
            s3_updatemapping(s3);
    } else {
        uint16_t port = pc98_accel_port(off);
        if (port)
            s3_accel_out(port, val, priv);
    }
}

static uint16_t
pc98_s3_readw(uint32_t addr, void *priv)
{
    s3_t *s3 = priv;
    if (s3->card_type == S3_PC9801_85 && !s3->pc98_wab.io_enable)
        return 0xffff;

    if ((addr & 0xfff) == 0x2e0)
        return s3_accel_in_w(0xe2e8, priv);
    uint16_t low = pc98_s3_readb(addr, priv);
    return low | ((uint16_t) pc98_s3_readb(addr + 1, priv) << 8);
}

static void
pc98_s3_writew(uint32_t addr, uint16_t val, void *priv)
{
    s3_t *s3 = priv;
    if (s3->card_type == S3_PC9801_85 && !s3->pc98_wab.io_enable && (addr & 0xfff) != 2)
        return;

    unsigned off = addr & 0xfff;
    if (off >= 0x800)
        s3_accel_write_w(off, val, priv);
    else if (off == 0x298 || off == 0x29c || off == 0x2b0 || off == 0x2e0)
        s3_accel_out_w(pc98_accel_port(off), val, priv);
    else {
        pc98_s3_writeb(addr, (uint8_t) val, priv);
        pc98_s3_writeb(addr + 1, val >> 8, priv);
    }
}

static uint32_t
pc98_s3_readl(uint32_t addr, void *priv)
{
    s3_t *s3 = priv;
    if (s3->card_type == S3_PC9801_85 && !s3->pc98_wab.io_enable)
        return 0xffffffff;

    if ((addr & 0xfff) == 0x2e0)
        return s3_accel_in_l(0xe2e8, priv);
    uint32_t low = pc98_s3_readw(addr, priv);
    return low | ((uint32_t) pc98_s3_readw(addr + 2, priv) << 16);
}

static void
pc98_s3_writel(uint32_t addr, uint32_t val, void *priv)
{
    s3_t *s3 = priv;
    if (s3->card_type == S3_PC9801_85 && !s3->pc98_wab.io_enable && (addr & 0xfff) != 2)
        return;

    unsigned off = addr & 0xfff;
    if (off >= 0x800)
        s3_accel_write_l(off, val, priv);
    else if (off == 0x2e0 || off == 0x2b0)
        s3_accel_out_l(pc98_accel_port(off), val, priv);
    else {
        pc98_s3_writew(addr, (uint16_t) val, priv);
        pc98_s3_writew(addr + 2, val >> 16, priv);
    }
}

void
s3_pc98_init_window(void *gpu, mem_mapping_t *map)
{
    mem_mapping_add(map, 0, 0, pc98_s3_readb, pc98_s3_readw, pc98_s3_readl,
                    pc98_s3_writeb, pc98_s3_writew, pc98_s3_writel,
                    NULL, MEM_MAPPING_EXTERNAL, gpu);
}

void
s3_pc98_set_window(void *gpu, bool enabled, uint32_t prefix)
{
    s3_t *s3 = gpu;
    if (s3->pc98_window_enabled == enabled && s3->pc98_window_prefix == prefix)
        return;

    s3->pc98_window_enabled = enabled;
    s3->pc98_window_prefix  = prefix;
    s3_updatemapping(s3);
}

void
s3_pc98_select_output(void *gpu, bool selected)
{
    s3_t *s3 = gpu;
    svga_set_override(&s3->svga, !selected);
}

static uint16_t
s3_calc_crc16(const int ndata, const uint16_t *data)
{
    uint16_t crc16 = 0;

    for (int i = 1; i < ndata; i++) {
        uint16_t d = data[i];
        for (int j = 0; j < 16; j++) {
            const int s = (crc16 >> 1) + (crc16 >> 14) + (crc16 >> 15) + d + 1;
            crc16 = (crc16 << 1) | (s & 1);
            d >>= 1;
        }
    }
    return crc16;
}

static void *
s3_init(const device_t *info)
{
    s3_t *       s3          = calloc(1, sizeof(s3_t));
    s3->reset_state         = calloc(1, sizeof(s3_t));
    svga_t *     svga        = &s3->svga;
    char         fn[1024]    = { 0 };
    const char * bios_fn;
    int          chip;
    int          stepping;
    eep_params_t params;
    int          vram;
    int          vram_size;

    s3->card_type       = (info->local == S3_USE_CONFIG_BIOS) ?
                          device_get_bios_local(info, device_get_config_bios("bios")) :
                          (uint32_t) info->local;

    const uint64_t bios_flags = (info->local == S3_USE_CONFIG_BIOS) ?
                                device_get_bios_flags(info, device_get_config_bios("bios")) :
                                0x0000000000000000ULL;

    switch (s3->card_type) {
        case S3_PC9821AP2:
        case S3_PC9801_85:
            bios_fn = NULL;
            chip    = S3_86C928;
            break;
        case S3_ORCHID_86C911:
            bios_fn = ROM_ORCHID_86C911;
            chip    = S3_86C911;
            video_inform_card(&s3->svga.timing, &timing_s3_86c911, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_DIAMOND_STEALTH_VRAM_911:
            bios_fn = ROM_DIAMOND_STEALTH_VRAM_911;
            chip    = S3_86C911;
            video_inform_card(&s3->svga.timing, &timing_s3_86c911, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_AMI_86C924:
            bios_fn = ROM_AMI_86C924;
            chip    = S3_86C924;
            video_inform_card(&s3->svga.timing, &timing_s3_86c911, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_DIAMOND_STEALTH_VRAM_924:
            bios_fn = ROM_DIAMOND_STEALTH_VRAM_924;
            chip    = S3_86C924;
            video_inform_card(&s3->svga.timing, &timing_s3_86c911, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_ORCHID_86C801:
            bios_fn = ROM_ORCHID_86C801;
            chip    = S3_86C801;
            video_inform_card(&s3->svga.timing, &timing_s3_86c801, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_SPEA_MIRAGE_86C801:
            bios_fn = ROM_SPEA_MIRAGE_86C801;
            chip    = S3_86C801;
            video_inform_card(&s3->svga.timing, &timing_s3_86c801, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_WINNER1000_805:
            bios_fn = ROM_WINNER1000_805;
            chip    = S3_86C805I;
            video_inform_card(&s3->svga.timing, &timing_s3_86c801, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_86C805_ONBOARD:
            bios_fn = NULL;
            chip    = S3_86C805;
            video_inform_card(&s3->svga.timing, &timing_s3_86c805, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_DIGITAL_86C805:
            bios_fn = ROM_DIGITAL_86C805;
            chip    = S3_86C805;
            video_inform_card(&s3->svga.timing, &timing_s3_86c805, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_ORCHID_86C805:
            bios_fn = ROM_ORCHID_86C805;
            chip    = S3_86C805;
            video_inform_card(&s3->svga.timing, &timing_s3_86c805, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_SPEA_MIRAGE_86C805:
            bios_fn = ROM_SPEA_MIRAGE_86C805;
            chip    = S3_86C805;
            video_inform_card(&s3->svga.timing, &timing_s3_86c805, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_MIROCRYSTAL8S_805:
            bios_fn = ROM_MIROCRYSTAL8S_805;
            chip    = S3_86C805;
            video_inform_card(&s3->svga.timing, &timing_s3_86c805, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_MIROCRYSTAL10SD_805:
            bios_fn = ROM_MIROCRYSTAL10SD_805;
            chip    = S3_86C805;
            video_inform_card(&s3->svga.timing, &timing_s3_86c805, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_PHOENIX_86C801:
            bios_fn = ROM_PHOENIX_86C80X;
            chip    = S3_86C801;
            video_inform_card(&s3->svga.timing, &timing_s3_86c801, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_PHOENIX_86C805:
            bios_fn = ROM_PHOENIX_86C80X;
            chip    = S3_86C805;
            video_inform_card(&s3->svga.timing, &timing_s3_86c805, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_METHEUS_86C928:
            bios_fn = ROM_METHEUS_86C928;
            chip    = S3_86C928;
            if (info->flags & DEVICE_VLB)
                video_inform_card(&s3->svga.timing, &timing_s3_86c805, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            else
                video_inform_card(&s3->svga.timing, &timing_s3_86c801, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_ELSAWIN1K_86C928:
            bios_fn = ROM_ELSAWIN1KVL_86C928;
            chip    = S3_86C928;
            video_inform_card(&s3->svga.timing, &timing_s3_86c805, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_ELSAWIN1KPCI_86C928:
            bios_fn = ROM_ELSAWIN1KPCI_86C928;
            chip    = S3_86C928PCI;
            video_inform_card(&s3->svga.timing, &timing_s3_86c928pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_ELSAWIN2K_86C928:
            bios_fn = ROM_ELSAWIN2K_86C928;
            chip    = S3_86C928;
            video_inform_card(&s3->svga.timing, &timing_s3_86c801, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_SPEA_MERCURY_LITE_PCI:
            bios_fn = ROM_SPEA_MERCURY_LITE_PCI;
            chip    = S3_86C928PCI;
            video_inform_card(&s3->svga.timing, &timing_s3_86c928pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_MIROCRYSTAL20SD_864:
            bios_fn = ROM_MIROCRYSTAL20SD_864_VLB;
            chip    = S3_VISION864;
            video_inform_card(&s3->svga.timing, &timing_s3_vision864_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_PARADISE_BAHAMAS64:
            bios_fn = ROM_PARADISE_BAHAMAS64;
            chip    = S3_VISION864;
            if (info->flags & DEVICE_PCI)
                video_inform_card(&s3->svga.timing, &timing_s3_vision864_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            else
                video_inform_card(&s3->svga.timing, &timing_s3_vision864_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_PHOENIX_VISION864:
            bios_fn = ROM_PHOENIX_VISION864;
            chip    = S3_VISION864;
            if (info->flags & DEVICE_PCI)
                video_inform_card(&s3->svga.timing, &timing_s3_vision864_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            else
                video_inform_card(&s3->svga.timing, &timing_s3_vision864_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_DEC_VISION864:
            bios_fn = ROM_DEC_VISION864;
            chip    = S3_VISION864;
            video_inform_card(&s3->svga.timing, &timing_s3_vision864_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_DIAMOND_STEALTH64_864:
            bios_fn = ROM_DIAMOND_STEALTH64_864;
            chip    = S3_VISION864;
            video_inform_card(&s3->svga.timing, &timing_s3_vision864_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_LEADTEK_VISION864:
            bios_fn = ROM_LEADTEK_VISION864;
            chip    = S3_VISION864;
            video_inform_card(&s3->svga.timing, &timing_s3_vision864_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_NUMBER9_9FX_531:
            bios_fn = ROM_NUMBER9_9FX_531;
            chip    = S3_VISION868;
            video_inform_card(&s3->svga.timing, &timing_s3_vision868_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_GENOA_VISION868:
            bios_fn = ROM_GENOA_VISION868;
            chip    = S3_VISION868;
            video_inform_card(&s3->svga.timing, &timing_s3_vision868_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_MIROVIDEO_VISION868:
            bios_fn = ROM_MIROVIDEO_VISION868;
            chip    = S3_VISION868;
            video_inform_card(&s3->svga.timing, &timing_s3_vision868_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_PHOENIX_VISION868:
            bios_fn = ROM_PHOENIX_VISION868;
            chip    = S3_VISION868;
            video_inform_card(&s3->svga.timing, &timing_s3_vision868_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_DIAMOND_STEALTH64_964:
            bios_fn = ROM_DIAMOND_STEALTH64_964;
            chip    = S3_VISION964;
            if (info->flags & DEVICE_PCI)
                video_inform_card(&s3->svga.timing, &timing_s3_vision964_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            else
                video_inform_card(&s3->svga.timing, &timing_s3_vision964_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_MIROCRYSTAL20SV_964:
            chip = S3_VISION964;
            if (info->flags & DEVICE_PCI) {
                bios_fn = ROM_MIROCRYSTAL20SV_964_PCI;
                video_inform_card(&s3->svga.timing, &timing_s3_vision964_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            } else {
                bios_fn = ROM_MIROCRYSTAL20SV_964_VLB;
                video_inform_card(&s3->svga.timing, &timing_s3_vision964_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            }
            break;
        case S3_SPEA_86C964:
            bios_fn = ROM_SPEA_86C964;
            chip    = S3_VISION964;
            video_inform_card(&s3->svga.timing, &timing_s3_vision964_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_DIAMOND_STEALTH64_968:
            bios_fn = ROM_DIAMOND_STEALTH64_968;
            chip    = S3_VISION968;
            if (info->flags & DEVICE_PCI)
                video_inform_card(&s3->svga.timing, &timing_s3_vision968_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            else
                video_inform_card(&s3->svga.timing, &timing_s3_vision968_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_MIROVIDEO40SV_ERGO_968:
            bios_fn = ROM_MIROVIDEO40SV_ERGO_968_PCI;
            chip    = S3_VISION968;
            video_inform_card(&s3->svga.timing, &timing_s3_vision968_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_NUMBER9_9FX_771:
            bios_fn = ROM_NUMBER9_9FX_771;
            chip    = S3_VISION968;
            video_inform_card(&s3->svga.timing, &timing_s3_vision968_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_PHOENIX_VISION968:
            bios_fn = ROM_PHOENIX_VISION968;
            chip    = S3_VISION968;
            video_inform_card(&s3->svga.timing, &timing_s3_vision968_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_ELSAWIN2KPROX_964:
            bios_fn = ROM_ELSAWIN2KPROX_964;
            chip    = S3_VISION964;
            video_inform_card(&s3->svga.timing, &timing_s3_vision964_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_ELSAWIN2KPROX:
            bios_fn = ROM_ELSAWIN2KPROX;
            chip    = S3_VISION968;
            video_inform_card(&s3->svga.timing, &timing_s3_vision968_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_SPEA_MERCURY_P64V:
            bios_fn = ROM_SPEA_MERCURY_P64V;
            chip    = S3_VISION968;
            video_inform_card(&s3->svga.timing, &timing_s3_vision968_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_SPEA_MERCURY_P64V_RGB525:
            bios_fn = ROM_SPEA_MERCURY_P64V_RGB525;
            chip    = S3_VISION968;
            video_inform_card(&s3->svga.timing, &timing_s3_vision968_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_PHOENIX_TRIO32:
            bios_fn = ROM_PHOENIX_TRIO32;
            chip    = S3_TRIO32;
            if (info->flags & DEVICE_PCI)
                video_inform_card(&s3->svga.timing, &timing_s3_trio32_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            else
                video_inform_card(&s3->svga.timing, &timing_s3_trio32_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_PHOENIX_TRIO32_ONBOARD:
            bios_fn = NULL;
            chip    = S3_TRIO32;
            if (info->flags & DEVICE_PCI)
                video_inform_card(&s3->svga.timing, &timing_s3_trio32_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            else
                video_inform_card(&s3->svga.timing, &timing_s3_trio32_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_DIAMOND_STEALTH_SE:
            bios_fn = ROM_DIAMOND_STEALTH_SE;
            chip    = S3_TRIO32;
            if (info->flags & DEVICE_PCI)
                video_inform_card(&s3->svga.timing, &timing_s3_trio32_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            else
                video_inform_card(&s3->svga.timing, &timing_s3_trio32_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_SPEA_TRIO32:
            bios_fn = ROM_SPEA_TRIO32;
            chip    = S3_TRIO32;
            video_inform_card(&s3->svga.timing, &timing_s3_trio32_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_PHOENIX_TRIO64:
            bios_fn = ROM_PHOENIX_TRIO64;
            chip    = S3_TRIO64;
            if (info->flags & DEVICE_PCI)
                video_inform_card(&s3->svga.timing, &timing_s3_trio64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            else
                video_inform_card(&s3->svga.timing, &timing_s3_trio64_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_SPEA_MIRAGE_P64:
            bios_fn = ROM_SPEA_MIRAGE_P64;
            chip    = S3_TRIO64;
            video_inform_card(&s3->svga.timing, &timing_s3_trio64_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_PHOENIX_TRIO64_ONBOARD:
            bios_fn = NULL;
            chip    = S3_TRIO64;
            if (info->flags & DEVICE_PCI)
                video_inform_card(&s3->svga.timing, &timing_s3_trio64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            else
                video_inform_card(&s3->svga.timing, &timing_s3_trio64_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_STB_POWERGRAPH_64_VIDEO:
            bios_fn = ROM_STB_POWERGRAPH_64_VIDEO;
            chip    = S3_TRIO64V;
            if (info->flags & DEVICE_PCI)
                video_inform_card(&s3->svga.timing, &timing_s3_trio64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            else
                video_inform_card(&s3->svga.timing, &timing_s3_trio64_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_PHOENIX_TRIO64VPLUS:
            bios_fn = ROM_PHOENIX_TRIO64VPLUS;
            chip    = S3_TRIO64V;
            if (info->flags & DEVICE_PCI)
                video_inform_card(&s3->svga.timing, &timing_s3_trio64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            else
                video_inform_card(&s3->svga.timing, &timing_s3_trio64_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_PHOENIX_TRIO64VPLUS_ONBOARD:
            bios_fn = NULL;
            chip    = S3_TRIO64V;
            if (info->flags & DEVICE_PCI)
                video_inform_card(&s3->svga.timing, &timing_s3_trio64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            else
                video_inform_card(&s3->svga.timing, &timing_s3_trio64_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_EXPERTCOLOR_DSP3364P:
            bios_fn = ROM_EXPERTCOLOR_DSP3364P;
            chip    = S3_TRIO64;
            if (info->flags & DEVICE_PCI)
                video_inform_card(&s3->svga.timing, &timing_s3_trio64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            else
                video_inform_card(&s3->svga.timing, &timing_s3_trio64_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_CARDEX_TRIO64VPLUS:
            bios_fn = ROM_CARDEX_TRIO64VPLUS;
            chip    = S3_TRIO64V;
            video_inform_card(&s3->svga.timing, &timing_s3_trio64vp_cardex_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_DIAMOND_TRIO64V:
            bios_fn = ROM_DIAMOND_TRIO64V;
            chip    = S3_TRIO64V;
            video_inform_card(&s3->svga.timing, &timing_s3_trio64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_ELSAWIN1K_TRIO64V:
            bios_fn = ROM_ELSAWIN1K_TRIO64V;
            chip    = S3_TRIO64V;
            video_inform_card(&s3->svga.timing, &timing_s3_trio64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_HERCULES_TRIO64V:
            bios_fn = ROM_HERCULES_TRIO64V;
            chip    = S3_TRIO64V;
            video_inform_card(&s3->svga.timing, &timing_s3_trio64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_MIROMEDIA_TV:
            bios_fn = ROM_MIROMEDIA_TV;
            chip    = S3_TRIO64V;
            video_inform_card(&s3->svga.timing, &timing_s3_trio64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_MIRO_TRIO64V:
            bios_fn = ROM_MIRO_TRIO64V;
            chip    = S3_TRIO64V;
            video_inform_card(&s3->svga.timing, &timing_s3_trio64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_DIAMOND_STEALTH64_764:
            bios_fn = ROM_DIAMOND_STEALTH64_764;
            chip    = S3_TRIO64;
            if (info->flags & DEVICE_PCI)
                video_inform_card(&s3->svga.timing, &timing_s3_stealth64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            else
                video_inform_card(&s3->svga.timing, &timing_s3_stealth64_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_NUMBER9_9FX:
            bios_fn = ROM_NUMBER9_9FX;
            chip    = S3_TRIO64;
            if (info->flags & DEVICE_PCI)
                video_inform_card(&s3->svga.timing, &timing_s3_trio64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            else
                video_inform_card(&s3->svga.timing, &timing_s3_trio64_vlb, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_TRIO64V2_DX:
            bios_fn = ROM_TRIO64V2_DX_VBE20;
            chip    = S3_TRIO64V2;
            video_inform_card(&s3->svga.timing, &timing_s3_trio64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_ACER_TRIO64V2:
            bios_fn = ROM_ACER_TRIO64V2;
            chip    = S3_TRIO64V2;
            video_inform_card(&s3->svga.timing, &timing_s3_trio64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_ASUS_TRIO64V2:
            bios_fn = ROM_ASUS_TRIO64V2;
            chip    = S3_TRIO64V2;
            video_inform_card(&s3->svga.timing, &timing_s3_trio64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_TRIO64V2_DX_ONBOARD:
            bios_fn = NULL;
            chip    = S3_TRIO64V2;
            video_inform_card(&s3->svga.timing, &timing_s3_trio64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        case S3_MELCO_WSN_V2:
        case S3_MELCO_WSN_V4:
            bios_fn = NULL;
            chip    = S3_TRIO64V;
            video_inform_card(&s3->svga.timing, &timing_s3_trio64_pci, VIDEO_FLAG_TYPE_SPECIAL, video_monitor_pending);
            break;
        default:
            free(s3);
            return NULL;
    }

    if (s3->card_type == S3_MELCO_WSN_V2)
        vram = 2;
    else if (s3->card_type == S3_MELCO_WSN_V4)
        vram = 4;
    else
        vram = s3_is_pc98(s3) ? 1 : device_get_config_int("memory");

    video_clamp_vram(bios_flags, &vram);

    if (vram)
        vram_size = vram << 20;
    else if ((s3->card_type == S3_86C805_ONBOARD) ||
             (s3->card_type == S3_PHOENIX_TRIO32_ONBOARD)) {
        vram_size = 1024 << 10;
        vram = 1;
    } else
        vram_size = 512 << 10;

    s3->vram_mask = vram_size - 1;
    s3->vram      = vram;

    s3->has_bios = (bios_fn != NULL);
    if (s3->has_bios) {
        rom_init(&s3->bios_rom, bios_fn, 0xc0000, 0x8000, 0x7fff, 0, MEM_MAPPING_EXTERNAL);
        if (info->flags & DEVICE_PCI)
            mem_mapping_disable(&s3->bios_rom.mapping);
    }

    s3->pci = !!(info->flags & DEVICE_PCI);
    s3->vlb = !!(info->flags & DEVICE_VLB) || s3->card_type == S3_PC9821AP2;


    mem_mapping_add(&s3->linear_mapping, 0, 0,
                    svga_read_linear, svga_readw_linear, svga_readl_linear,
                    svga_write_linear, svga_writew_linear, svga_writel_linear,
                    NULL, MEM_MAPPING_EXTERNAL, &s3->svga);
    /*It's hardcoded to 0xa0000 before the Trio64V+ and expects so*/
    if (chip >= S3_TRIO64V)
        mem_mapping_add(&s3->mmio_mapping, 0, 0,
                        s3_accel_read, s3_accel_read_w, s3_accel_read_l,
                        s3_accel_write, s3_accel_write_w, s3_accel_write_l,
                        NULL, MEM_MAPPING_EXTERNAL, s3);
    else
        mem_mapping_add(&s3->mmio_mapping, 0xa0000, 0x10000,
                        s3_accel_read, s3_accel_read_w, s3_accel_read_l,
                        s3_accel_write, s3_accel_write_w, s3_accel_write_l,
                        NULL, MEM_MAPPING_EXTERNAL, s3);
    mem_mapping_add(&s3->new_mmio_mapping, 0, 0,
                    s3_accel_read, s3_accel_read_w, s3_accel_read_l,
                    s3_accel_write, s3_accel_write_w, s3_accel_write_l,
                    NULL, MEM_MAPPING_EXTERNAL, s3);
    mem_mapping_disable(&s3->mmio_mapping);
    mem_mapping_disable(&s3->new_mmio_mapping);

    if ((chip == S3_VISION964) || (chip == S3_VISION968))
        svga_init(info, &s3->svga, s3, vram_size,
                  s3_recalctimings,
                  s3_in, s3_out,
                  NULL,
                  NULL);
    else {
        if (chip >= S3_TRIO64V) {
            svga_init(info, svga, s3, vram_size,
                      s3_trio64v_recalctimings,
                      s3_in, s3_out,
                      s3_hwcursor_draw,
                      s3_trio64v_overlay_draw);
            s3->color_key_enabled = s3_is_pc98_wsn_v(s3) ? true : !!device_get_config_int("colorkey");
        } else {
            svga_init(info, svga, s3, vram_size,
                      s3_recalctimings,
                      s3_in, s3_out,
                      s3_hwcursor_draw,
                      NULL);
        }
    }
    svga->read = s3_read;
    svga->readw = s3_readw;
    svga->readl = s3_readl;
    svga->write = s3_write;
    svga->writew = s3_writew;
    svga->writel = s3_writel;
    mem_mapping_set_handler(&svga->mapping, s3_read, s3_readw, s3_readl, s3_write, s3_writew, s3_writel);
    mem_debug_add(s3_read, s3_write, s3_debug_ptr);
    mem_mapping_set_p(&svga->mapping, s3);
    if (s3_is_pc98(s3)) {
        svga->priv_parent = s3; /* Mono/color port decoding is inside the NEC window. */
        mem_mapping_disable(&svga->mapping);
    }

    svga->hwcursor.cur_ysize = 64;

    switch (chip) {
        default:
            break;

        case S3_VISION964:
            switch (s3->card_type) {
                case S3_ELSAWIN2KPROX_964:
                    svga->dac_hwcursor_draw = ibm_rgb528_hwcursor_draw;
                    break;
                default:
                    svga->dac_hwcursor_draw = bt48x_hwcursor_draw;
                    break;
            }
            break;

        case S3_VISION968:
            switch (s3->card_type) {
                case S3_DIAMOND_STEALTH64_968:
                case S3_ELSAWIN2KPROX:
                case S3_PHOENIX_VISION968:
                case S3_NUMBER9_9FX_771:
                case S3_SPEA_MERCURY_P64V_RGB525:
                    svga->dac_hwcursor_draw = ibm_rgb528_hwcursor_draw;
                    break;
                default:
                    svga->dac_hwcursor_draw = tvp3026_hwcursor_draw;
                    break;
            }
            break;
    }

    if (chip >= S3_VISION964) {
        switch (vram) {
            case 0: /* 512 kB */
                svga->vram_mask = (1 << 19) - 1;
                svga->vram_max  = 1 << 19;
                break;
            case 1: /* 1 MB */
                /* VRAM in first MB, mirrored in 2nd MB, 3rd and 4th MBs are open bus.

                   This works with the #9 9FX BIOS, and matches how my real Trio64 behaves,
                   but does not work with the Phoenix EDO BIOS. Possibly an FPM/EDO difference? */
                svga->vram_mask = (1 << 20) - 1;
                svga->vram_max  = 1 << 20;
                break;
            case 2:
            default: /*2 MB */
                /* VRAM in first 2 MB, 3rd and 4th MBs are open bus. */
                svga->vram_mask = (2 << 20) - 1;
                svga->vram_max  = 2 << 20;
                break;
            case 4: /*4MB*/
                svga->vram_mask = (4 << 20) - 1;
                svga->vram_max  = 4 << 20;
                break;
            case 8: /*8MB*/
                svga->vram_mask = (8 << 20) - 1;
                svga->vram_max  = 8 << 20;
                break;
        }
    }

    if (s3->pci || s3_is_pc98_wsn_v(s3))
        svga->crtc[0x36] = 2 | (3 << 2) | (1 << 4);
    else if (s3->vlb)
        svga->crtc[0x36] = 1 | (3 << 2) | (1 << 4);
    else
        svga->crtc[0x36] = 3 | (1 << 4);

    if (chip >= S3_86C928)
        svga->crtc[0x36] |= (vram_sizes[vram] << 5);
    else {
        svga->crtc[0x36] |= ((vram == 1) ? 0x00 : 0x20) | 0x98;
        svga->crtc[0x41] = (vram == 1) ? 0x10 : 0x00;
    }

    svga->crtc[0x37] = 1 | (7 << 5);

    if (chip >= S3_86C928)
        svga->crtc[0x37] |= 0x04;

    svga->vblank_start = s3_vblank_start;
    svga->vert_int_update = s3_vert_int_update;

    s3->chip = chip;

    /* The card comes up with its decoders on; the BIOS switches them through
       the family-specific enable if it wants them off (the power-on default
       of 00h is a board matter, not emulated here). AD DEC and VGA ENB start
       set, so relocating SETUP_MD alone cannot disable the card. */
    s3->accel.setup_md |= 0x0008;
    s3->vse_3c3 = 1;

    s3_io_set(s3);

    s3->pci_regs[PCI_REG_COMMAND] = 7;

    s3->pci_regs[0x30] = 0x00;
    s3->pci_regs[0x32] = 0x0c;
    s3->pci_regs[0x33] = 0x00;

    s3->int_line = 0;

    svga->force_old_addr = 1;

    s3->accel_start = s3_accel_start;

    s3->elsa_eeprom = 0;
    s3->ramdac_type = BUILT_IN;

    switch (s3->card_type) {
        case S3_ORCHID_86C911:
        case S3_DIAMOND_STEALTH_VRAM_911:
            svga->decode_mask = (1 << 20) - 1;
            stepping          = 0x81; /*86C911*/
            s3->id            = stepping;
            s3->id_ext        = stepping;
            s3->id_ext_pci    = 0;
            s3->packed_mmio   = 0;

            svga->ramdac    = device_add(&sc11483_ramdac_device);
            s3->ramdac_type = SC1148X;
            if (s3->card_type == S3_ORCHID_86C911) {
                svga->clock_gen = device_add(&ch9204_device);
                svga->getclock  = ch9204_getclock;
            } else {
                /* DCS2824-0 = Diamond ICD2061A-compatible. */
                svga->clock_gen   = device_add(&icd2061_device);
                svga->getclock    = icd2061_getclock;
                icd2061_set_clocks(svga->clock_gen, 14318184.0f, 25175000.0f, 28322000.0f, 28322000.0f);
                svga_recalctimings(svga);
            }
            break;

        case S3_AMI_86C924:
        case S3_DIAMOND_STEALTH_VRAM_924:
            svga->decode_mask = (1 << 20) - 1;
            stepping          = 0x82; /*86C911A/86C924*/
            s3->id            = stepping;
            s3->id_ext        = stepping;
            s3->id_ext_pci    = 0;
            s3->packed_mmio   = 0;

            if (s3->card_type == S3_DIAMOND_STEALTH_VRAM_924) {
                svga->ramdac    = device_add(&mu9c1880_ramdac_device);
                s3->ramdac_type = MU9C1880;
                svga->clock_gen   = device_add(&icd2061_device);
                svga->getclock    = icd2061_getclock;
                icd2061_set_clocks(svga->clock_gen, 14318184.0f, 25175000.0f, 28322000.0f, 28322000.0f);
                svga_recalctimings(svga);
            } else {
                svga->ramdac    = device_add(&sc11483_ramdac_device);
                s3->ramdac_type = SC1148X;
                svga->clock_gen = device_add(&ics2494an_305_device);
                svga->getclock  = ics2494_getclock;
            }
            break;

        case S3_MIROCRYSTAL8S_805:
        case S3_MIROCRYSTAL10SD_805:
            svga->decode_mask = (2 << 20) - 1;
            stepping          = 0xa0; /*86C801/86C805*/
            s3->id            = stepping;
            s3->id_ext        = stepping;
            s3->id_ext_pci    = 0;
            s3->packed_mmio   = 0;
            svga->crtc[0x5a]  = 0x0a;

            svga->ramdac    = device_add(&gendac_ramdac_device);
            s3->ramdac_type = S3_SDAC;
            svga->clock_gen = svga->ramdac;
            svga->getclock  = sdac_getclock;
            sdac_set_ref_clock(svga->ramdac, 14318184.0f);
            svga_recalctimings(svga);
            break;

        case S3_DIGITAL_86C805:
        case S3_ORCHID_86C805:
        case S3_SPEA_MIRAGE_86C801:
        case S3_SPEA_MIRAGE_86C805:
            svga->decode_mask = (2 << 20) - 1;
            stepping          = 0xa2; /*86C801/86C805*/
            s3->id            = stepping;
            s3->id_ext        = stepping;
            s3->id_ext_pci    = 0;
            s3->packed_mmio   = 0;
            svga->crtc[0x5a]  = 0x0a;

            if (s3->card_type == S3_SPEA_MIRAGE_86C805) {
                svga->ramdac    = device_add(&gendac_ramdac_device);
                s3->ramdac_type = S3_SDAC;
                svga->clock_gen = svga->ramdac;
                svga->getclock  = sdac_getclock;
                sdac_set_ref_clock(svga->ramdac, 14318184.0f);
                svga_recalctimings(svga);
            } else {
                svga->ramdac    = device_add(&att491_ramdac_device);
                s3->ramdac_type = ATT49X;
                svga->clock_gen = device_add(&av9194_device);
                svga->getclock  = av9194_getclock;
            }
            break;

        case S3_WINNER1000_805:
            svga->decode_mask = (2 << 20) - 1;
            stepping          = 0xa8; /*86C801I/86C805I*/
            s3->id            = stepping;
            s3->id_ext        = stepping;
            s3->id_ext_pci    = 0;
            s3->packed_mmio   = 0;
            svga->crtc[0x5a]  = 0x0a;

            svga->ramdac = device_add(&sdac_ramdac_device);
            s3->ramdac_type = S3_SDAC;
            svga->clock_gen = svga->ramdac;
            svga->getclock = sdac_getclock;
            s3->elsa_eeprom = 1;
            sdac_set_ref_clock(svga->ramdac, 14318184.0f);
            svga_recalctimings(svga);
            break;

        case S3_86C805_ONBOARD:
            svga->decode_mask = (2 << 20) - 1;
            stepping          = 0xa0; /*86C801/86C805*/
            s3->id            = stepping;
            s3->id_ext        = stepping;
            s3->id_ext_pci    = 0;
            s3->packed_mmio   = 0;
            svga->crtc[0x5a]  = 0x0a;

            svga->ramdac    = device_add(&att490_ramdac_device);
            s3->ramdac_type = ATT49X;
            svga->clock_gen = device_add(&av9194_device);
            svga->getclock  = av9194_getclock;
            break;

        case S3_PHOENIX_86C801:
        case S3_PHOENIX_86C805:
            svga->decode_mask = (2 << 20) - 1;
            stepping          = 0xa0; /*86C801/86C805*/
            s3->id            = stepping;
            s3->id_ext        = stepping;
            s3->id_ext_pci    = 0;
            s3->packed_mmio   = 0;
            svga->crtc[0x5a]  = 0x0a;

            svga->ramdac    = device_add(&att492_ramdac_device);
            s3->ramdac_type = ATT49X;
            svga->clock_gen = device_add(&av9194_device);
            svga->getclock  = av9194_getclock;
            break;

        case S3_ORCHID_86C801:
            svga->decode_mask = (2 << 20) - 1;
            stepping          = 0xa0; /*86C801/86C805*/
            s3->id            = stepping;
            s3->id_ext        = stepping;
            s3->id_ext_pci    = 0;
            s3->packed_mmio   = 0;
            svga->crtc[0x5a]  = 0x0a;
            svga->ramdac      = device_add(&sc1502x_ramdac_device);
            s3->ramdac_type   = SC1502X;
            svga->clock_gen   = device_add(&av9194_device);
            svga->getclock    = av9194_getclock;
            break;

        case S3_PC9801_85:
            svga->decode_mask = vram_size - 1;
            s3->id = s3->id_ext = 0x90;
            svga->ramdac = device_add(&bt481_ramdac_device);
            s3->ramdac_type = BT481;
            bt481_ramdac_set_6_8(svga->ramdac, svga, 1);
            svga->clock_gen = device_add(&ics2494m_256_device);
            svga->getclock = ics2494_getclock;
            svga_set_override(svga, 1);
            break;

        case S3_PC9821AP2:
            /* XFree86 Cards98 identifies the Ap2's Sierra SC15025 and the
             * fixed AV9194-compatible clock table. NEC's ACCMXX driver
             * assumes eight-bit palette components on the G8PHH daughterboard. */
            svga->decode_mask = vram_size - 1;
            s3->id = s3->id_ext = 0x91;
            svga->ramdac = device_add(&sc1502x_ramdac_device);
            s3->ramdac_type = SC1502X;
            svga->clock_gen = device_add(&av9194_device);
            svga->getclock = av9194_getclock;
            /* Initialize Sierra auxiliary control bit 0 using the DAC's
             * command sequence and leave normal VGA palette access selected. */
            (void) sc1502x_ramdac_in(0x3c7, svga->ramdac, svga);
            for (unsigned i = 0; i < 4; i++)
                (void) sc1502x_ramdac_in(0x3c6, svga->ramdac, svga);
            sc1502x_ramdac_out(0x3c6, 0x10, svga->ramdac, svga);
            sc1502x_ramdac_out(0x3c7, 0x08, svga->ramdac, svga);
            sc1502x_ramdac_out(0x3c8, 0x01, svga->ramdac, svga);
            sc1502x_ramdac_out(0x3c6, 0x00, svga->ramdac, svga);
            svga_recalctimings(svga);
            svga_set_override(svga, 1);
            break;

        case S3_ELSAWIN1K_86C928:
            svga->decode_mask = (4 << 20) - 1;
            stepping          = 0x91; /*86C928D*/
            s3->id            = stepping;
            s3->id_ext        = stepping;
            s3->id_ext_pci    = 0;
            s3->packed_mmio   = 0;
            svga->crtc[0x5a]  = 0x0a;
            svga->ramdac      = device_add(&sc1502x_ramdac_device);
            s3->ramdac_type   = SC1502X;
            svga->clock_gen   = device_add(&icd2061_device);
            svga->getclock    = icd2061_getclock;
            s3->elsa_eeprom   = 1;
            icd2061_set_clocks(svga->clock_gen, 14318184.0f, 25175000.0f, 28322000.0f, 28322000.0f);
            svga_recalctimings(svga);
            break;

        case S3_ELSAWIN2K_86C928:
            svga->decode_mask = (4 << 20) - 1;
            stepping          = 0x91; /*86C928D*/
            s3->id            = stepping;
            s3->id_ext        = stepping;
            s3->id_ext_pci    = 0;
            s3->packed_mmio   = 0;
            svga->crtc[0x5a]  = 0x0a;
            svga->ramdac      = device_add(&bt485_ramdac_device);
            s3->ramdac_type   = BT48X;
            svga->clock_gen   = device_add(&ics9161_device);
            svga->getclock    = ics9161_getclock;
            s3->elsa_eeprom   = 1;
            icd2061_set_clocks(svga->clock_gen, 14318184.0f, 25175000.0f, 28322000.0f, 28322000.0f);
            svga_recalctimings(svga);
            break;

        case S3_METHEUS_86C928:
            svga->decode_mask = (4 << 20) - 1;
            stepping          = 0x91; /*86C928D*/
            s3->id            = stepping;
            s3->id_ext        = stepping;
            s3->id_ext_pci    = 0;
            s3->packed_mmio   = 0;
            svga->crtc[0x5a]  = 0x0a;
            svga->ramdac      = device_add(&bt485_ramdac_device);
            s3->ramdac_type   = BT48X;
            svga->clock_gen   = device_add(&ics2494an_305_device);
            svga->getclock    = ics2494_getclock;
            break;

        case S3_ELSAWIN1KPCI_86C928:
            svga->decode_mask = (4 << 20) - 1;
            stepping          = 0xb0; /*86C928PCI*/
            s3->id            = stepping;
            s3->id_ext        = stepping;
            s3->id_ext_pci    = stepping;
            s3->packed_mmio   = 0;
            svga->crtc[0x5a]  = 0x0a;
            svga->ramdac      = device_add(&sc1502x_ramdac_device);
            s3->ramdac_type   = SC1502X;
            svga->clock_gen   = device_add(&icd2061_device);
            svga->getclock    = icd2061_getclock;
            s3->elsa_eeprom   = 1;
            icd2061_set_clocks(svga->clock_gen, 14318184.0f, 25175000.0f, 28322000.0f, 28322000.0f);
            svga_recalctimings(svga);
            break;

        case S3_SPEA_MERCURY_LITE_PCI:
            svga->decode_mask = (4 << 20) - 1;
            stepping          = 0xb0; /*86C928PCI*/
            s3->id            = stepping;
            s3->id_ext        = stepping;
            s3->id_ext_pci    = stepping;
            s3->packed_mmio   = 0;
            svga->crtc[0x5a]  = 0x0a;
            svga->ramdac      = device_add(&sc1502x_ramdac_device);
            s3->ramdac_type   = SC1502X;
            svga->clock_gen   = device_add(&av9194_device);
            svga->getclock    = av9194_getclock;
            break;

        case S3_PARADISE_BAHAMAS64:
        case S3_PHOENIX_VISION864:
        case S3_DIAMOND_STEALTH64_864:
        case S3_LEADTEK_VISION864:
        case S3_DEC_VISION864:
        case S3_MIROCRYSTAL20SD_864: /*BIOS 3.xx has a SDAC ramdac.*/
            svga->decode_mask = (8 << 20) - 1;
            if (s3->card_type == S3_PARADISE_BAHAMAS64)
                stepping = 0xc0; /*Vision864*/
            else
                stepping = 0xc1; /*Vision864P*/

            s3->id     = stepping;
            s3->id_ext = s3->id_ext_pci = stepping;
            s3->packed_mmio = 0;
            svga->crtc[0x5a] = 0x0a;
            if (s3->card_type == S3_DEC_VISION864) {
                svga->ramdac = device_add(&stg1700_ramdac_device);
                s3->ramdac_type = STG170X;
                svga->clock_gen = device_add(&icd2061_device);
                svga->getclock = icd2061_getclock;
                icd2061_set_clocks(svga->clock_gen, 14318184.0f, 25175000.0f, 28322000.0f, 28322000.0f);
            } else {
                svga->ramdac = device_add(&sdac_ramdac_device);
                s3->ramdac_type = S3_SDAC;
                svga->clock_gen = svga->ramdac;
                svga->getclock = sdac_getclock;
                sdac_set_ref_clock(svga->ramdac, 14318184.0f);
            }
            svga_recalctimings(svga);
            break;

        case S3_DIAMOND_STEALTH64_964:
        case S3_ELSAWIN2KPROX_964:
        case S3_MIROCRYSTAL20SV_964:
        case S3_SPEA_86C964:
            svga->decode_mask = (8 << 20) - 1;
            stepping          = 0xd0; /*Vision964*/
            s3->id            = stepping;
            s3->id_ext = s3->id_ext_pci = stepping;
            s3->packed_mmio             = 1;
            svga->crtc[0x5a]            = 0x0a;

            switch (s3->card_type) {
                case S3_ELSAWIN2KPROX_964:
                    svga->ramdac = device_add(&ibm_rgb528_ramdac_device);
                    s3->ramdac_type = IBM_RGB;
                    svga->clock_gen = svga->ramdac;
                    svga->getclock  = ibm_rgb528_getclock;
                    s3->elsa_eeprom = 1;
                    ibm_rgb528_ramdac_set_ref_clock(svga->ramdac, svga, 28322000.0f);
                    break;
                default:
                    svga->ramdac = device_add(&bt485_ramdac_device);
                    s3->ramdac_type = BT48X;
                    svga->clock_gen = device_add(&icd2061_device);
                    svga->getclock  = icd2061_getclock;
                    icd2061_set_clocks(svga->clock_gen, 14318184.0f, 25175000.0f, 28322000.0f, 28322000.0f);
                    svga_recalctimings(svga);
                    break;
            }
            break;

        case S3_DIAMOND_STEALTH64_968:
        case S3_ELSAWIN2KPROX:
        case S3_PHOENIX_VISION968:
        case S3_NUMBER9_9FX_771:
        case S3_SPEA_MERCURY_P64V:
        case S3_SPEA_MERCURY_P64V_RGB525:
        case S3_MIROVIDEO40SV_ERGO_968:
            svga->decode_mask = (8 << 20) - 1;
            s3->id            = 0xe1; /*Vision968*/
            s3->id_ext        = 0xf0;
            s3->id_ext_pci    = s3->id_ext;
            s3->packed_mmio   = 1;
            if (s3->pci) {
                svga->crtc[0x53] = 0x18;
                svga->crtc[0x58] = 0x10;
                svga->crtc[0x59] = 0x70;
                svga->crtc[0x5a] = 0x00;
                svga->crtc[0x6c] = 0x01;
            } else {
                svga->crtc[0x53] = 0x00;
                svga->crtc[0x59] = 0x00;
                svga->crtc[0x5a] = 0x0a;
            }

            switch (s3->card_type) {
                case S3_DIAMOND_STEALTH64_968:
                case S3_ELSAWIN2KPROX:
                case S3_PHOENIX_VISION968:
                case S3_NUMBER9_9FX_771:
                case S3_SPEA_MERCURY_P64V_RGB525:
                    if (s3->card_type == S3_SPEA_MERCURY_P64V_RGB525)
                        svga->ramdac = device_add(&ibm_rgb525_ramdac_device);
                    else
                        svga->ramdac = device_add(&ibm_rgb528_ramdac_device);
                    s3->ramdac_type = IBM_RGB;
                    svga->clock_gen = svga->ramdac;
                    svga->getclock  = ibm_rgb528_getclock;
                    if (s3->card_type == S3_ELSAWIN2KPROX) {
                        s3->elsa_eeprom = 1;
                        ibm_rgb528_ramdac_set_ref_clock(svga->ramdac, svga, 28322000.0f);
                    } else if (s3->card_type == S3_DIAMOND_STEALTH64_968)
                        ibm_rgb528_ramdac_set_ref_clock(svga->ramdac, svga, 14318184.0f);
                    else
                        ibm_rgb528_ramdac_set_ref_clock(svga->ramdac, svga, 16000000.0f);
                    break;
                default:
                    svga->ramdac    = device_add(&tvp3026_ramdac_device);
                    s3->ramdac_type = TVP3026;
                    svga->clock_gen = svga->ramdac;
                    svga->getclock  = tvp3026_getclock;
                    svga->conv_16to32 = tvp3026_conv_16to32;
                    break;
            }
            break;

        case S3_GENOA_VISION868:
        case S3_MIROVIDEO_VISION868:
        case S3_NUMBER9_9FX_531:
        case S3_PHOENIX_VISION868:
            svga->decode_mask = (8 << 20) - 1;
            s3->id            = 0xe1; /*Vision868*/
            s3->id_ext        = 0x90;
            s3->id_ext_pci    = 0x80;
            s3->packed_mmio   = 1;
            if (s3->pci) {
                svga->crtc[0x53] = 0x18;
                svga->crtc[0x58] = 0x10;
                svga->crtc[0x59] = 0x70;
                svga->crtc[0x5a] = 0x00;
                svga->crtc[0x6c] = 1;
            } else {
                svga->crtc[0x53] = 0x00;
                svga->crtc[0x59] = 0x00;
                svga->crtc[0x5a] = 0x0a;
            }

            if (s3->card_type == S3_NUMBER9_9FX_531) {
                svga->ramdac    = device_add(&att498_ramdac_device);
                s3->ramdac_type = ATT498;
                svga->clock_gen = device_add(&icd2061_device);
                svga->getclock  = icd2061_getclock;
                icd2061_set_clocks(svga->clock_gen, 14318184.0f, 25175000.0f, 28322000.0f, 28322000.0f);
            } else {
                svga->ramdac    = device_add(&sdac_ramdac_device);
                s3->ramdac_type = S3_SDAC;
                svga->clock_gen = svga->ramdac;
                svga->getclock  = sdac_getclock;
                sdac_set_ref_clock(svga->ramdac, 14318184.0f);
            }
            svga_recalctimings(svga);
            break;

        case S3_PHOENIX_TRIO32:
        case S3_PHOENIX_TRIO32_ONBOARD:
        case S3_DIAMOND_STEALTH_SE:
        case S3_SPEA_TRIO32:
            svga->decode_mask = (4 << 20) - 1;
            s3->id            = 0xe1; /*Trio32*/
            s3->id_ext        = 0x10;
            s3->id_ext_pci    = 0x11;
            s3->packed_mmio   = 1;

            svga->clock_gen = s3;
            svga->getclock  = s3_trio64_getclock;
            break;

        case S3_PHOENIX_TRIO64:
        case S3_PHOENIX_TRIO64_ONBOARD:
        case S3_EXPERTCOLOR_DSP3364P:
        case S3_STB_POWERGRAPH_64_VIDEO:
        case S3_PHOENIX_TRIO64VPLUS:
        case S3_PHOENIX_TRIO64VPLUS_ONBOARD:
        case S3_CARDEX_TRIO64VPLUS:
        case S3_DIAMOND_TRIO64V:
        case S3_ELSAWIN1K_TRIO64V:
        case S3_HERCULES_TRIO64V:
        case S3_MIROMEDIA_TV:
        case S3_MIRO_TRIO64V:
        case S3_DIAMOND_STEALTH64_764:
        case S3_SPEA_MIRAGE_P64:
        case S3_NUMBER9_9FX:
        case S3_MELCO_WSN_V2:
        case S3_MELCO_WSN_V4:
            svga->decode_mask = (4 << 20) - 1;
            s3->id            = 0xe1; /*Trio64*/
            s3->id_ext = s3->id_ext_pci = 0x11;
            s3->packed_mmio             = 1;

            if ((s3->chip == S3_TRIO64V) && !s3_is_pc98_wsn_v(s3))
                svga->crtc[0x53] = 0x08;

            /* The miroMEDIA TV BIOS does its DDC through the serial port at I/O
               port E2h, so the board straps it there. */
            if (s3->card_type == S3_MIROMEDIA_TV)
                svga->crtc[0x6f] = 0x02;

            svga->clock_gen = s3;
            svga->getclock  = s3_trio64_getclock;
            break;

        case S3_TRIO64V2_DX:
        case S3_ACER_TRIO64V2:
        case S3_ASUS_TRIO64V2:
        case S3_TRIO64V2_DX_ONBOARD:
            svga->decode_mask = (4 << 20) - 1;
            s3->id            = 0xe1; /*Trio64V2*/
            s3->id_ext = s3->id_ext_pci = 0x01;
            s3->packed_mmio             = 1;
            svga->crtc[0x53]            = 0x08;
            svga->crtc[0x59]            = 0x70;
            svga->crtc[0x5a]            = 0x00;
            svga->crtc[0x6c]            = 1;
            s3->pci_regs[0x05]          = 0;
            s3->pci_regs[0x06]          = 0;
            s3->pci_regs[0x07]          = 2;
            s3->pci_regs[0x3d]          = 1;
            s3->pci_regs[0x3e]          = 4;
            s3->pci_regs[0x3f]          = 0xff;

            svga->clock_gen = s3;
            svga->getclock  = s3_trio64_getclock;
            break;

        default:
            return NULL;
    }

    if (s3->pci) {
        if (bios_fn == NULL)
            pci_add_card(PCI_ADD_VIDEO, s3_pci_read, s3_pci_write, s3, &s3->pci_slot);
        else
            pci_add_card(PCI_ADD_NORMAL, s3_pci_read, s3_pci_write, s3, &s3->pci_slot);
    }

    s3->i2c = i2c_gpio_init("ddc_s3");
    s3->ddc = ddc_init(i2c_gpio_get_bus(s3->i2c));

    if (s3->elsa_eeprom) {
        s3->eeprom_inst = device_get_instance();

        s3->eeprom_data[0x01] = 0x3353;

        switch (s3->card_type) {
            case S3_WINNER1000_805:
                s3->eeprom_data[0x02] = 0x091a;
                s3->eeprom_data[0x07] = 0x83d6;
                s3->eeprom_data[0x08] = 0x83d6;
                break;
            case S3_ELSAWIN1K_86C928:
                s3->eeprom_data[0x02] = 0x0912;
                s3->eeprom_data[0x07] = 0xa604;
                s3->eeprom_data[0x08] = 0xa604;
                break;
            case S3_ELSAWIN1KPCI_86C928:
                s3->eeprom_data[0x02] = 0x0914;
                s3->eeprom_data[0x07] = 0xa604;
                s3->eeprom_data[0x08] = 0xa604;
                break;
            case S3_ELSAWIN2K_86C928:
                s3->eeprom_data[0x02] = 0x0920;
                s3->eeprom_data[0x07] = 0xa604;
                s3->eeprom_data[0x08] = 0xa604;
                break;
            case S3_ELSAWIN2KPROX:
            case S3_ELSAWIN2KPROX_964:
                s3->eeprom_data[0x02] = 0x094a;
                s3->eeprom_data[0x07] = 0xf424;
                s3->eeprom_data[0x08] = 0xf424;
                break;
            default:
                break;
        }

        s3->eeprom_data[0x05] = 0x0040;
        s3->eeprom_data[0x0b] = 0x0c80;
        s3->eeprom_data[0x0c] = 0x0a00;
        s3->eeprom_data[0x0d] = 0x0001;

        const uint16_t checksum = s3_calc_crc16(64, s3->eeprom_data);

        s3->eeprom_data[0x00]   = checksum;
        params.type             = NMC_93C46_x16_64;
        params.default_content  = s3->eeprom_data;
        params.filename         = fn;
        snprintf(fn, sizeof(fn), "nmc93cxx_eeprom_%s_%d.nvr", info->internal_name, s3->eeprom_inst);
        s3->eeprom = device_add_inst_params(&nmc93cxx_device, s3->eeprom_inst, &params);
    }

    s3->accel.multifunc[0xd] = 0xd000;
    s3->accel.multifunc[0xe] = 0xe000;

    s3->wake_fifo_thread    = thread_create_event();
    s3->fifo_not_full_event = thread_create_event();
    s3->fifo_thread_run     = 1;
    s3->fifo_thread         = thread_create(mach64_fifo_thread, s3);

    if ((chip == S3_TRIO64V) && (info->local == S3_USE_CONFIG_BIOS)) {
        const int mx2_config = device_get_config_int("scenic_mx2");

        if (mx2_config > 0) {
            const scenic_mx2_host_t host = {
                .priv           = s3,
                .set_pci_irq    = s3_mx2_set_irq,
                .frame          = s3_mx2_frame,
                .i2c_bus        = i2c_gpio_get_bus(s3->i2c),
                .video_in       = s3_mx2_video_in,
                .saa7110_on_lpb = s3->card_type == S3_DIAMOND_TRIO64V
            };
            /* PCI shares INTA with the video card. VLB uses the selected ISA line. */
            s3->mx2 = scenic_mx2_init(&host, s3->pci ? 0 : mx2_config,
                                      device_get_config_int("scenic_mx2_vpx"));
        }
    }

    if (s3_has_setup_enable(s3) || s3_has_vse_3c3(s3))
        s3_update_decoding(s3);
    *s3->reset_state = *s3;

    return s3;
}

static void
s3_close(void *priv)
{
    s3_t *s3 = (s3_t *) priv;

    if (s3_is_pc98(s3) && s3->linear_mapping.enable)
        mem_mapping_disable(&s3->linear_mapping);

    s3->fifo_thread_run = 0;
    thread_set_event(s3->wake_fifo_thread);
    thread_wait(s3->fifo_thread);
    thread_destroy_event(s3->fifo_not_full_event);
    thread_destroy_event(s3->wake_fifo_thread);

    if (s3->mx2 && s3->pci)
        pci_clear_irq(s3->pci_slot, PCI_INTA, &s3->irq_state);
    scenic_mx2_close(s3->mx2);

    svga_close(&s3->svga);

    ddc_close(s3->ddc);
    i2c_gpio_close(s3->i2c);

    free(s3->reset_state);

    free(s3);
}

static void
s3_speed_changed(void *priv)
{
    s3_t *s3 = (s3_t *) priv;

    svga_recalctimings(&s3->svga);
}

static void
s3_force_redraw(void *priv)
{
    s3_t *s3 = (s3_t *) priv;

    s3->svga.fullchange = s3->svga.monitor->mon_changeframecount;
}

static void
pc98_wab_b_update_window(s3_t *s3)
{
    uint8_t page = s3->pc98_wab.regs[1];
    uint32_t base = (page & 0x80) ? 0xf80000 : 0x80000;

    base |= (uint32_t) (page & 0x7f) << 12;
    if (s3->pc98_wab.regs[3] & 1)
        mem_mapping_set_addr(&s3->pc98_wab.mapping, base, 0x1000);
    else
        mem_mapping_disable(&s3->pc98_wab.mapping);
    s3_updatemapping(s3);
}

static void
pc98_wab_b_select_output(s3_t *s3, int selected)
{
    video_set_override(selected);
    svga_set_override(&s3->svga, !selected);
    video_force_resize_set_monitor(1, s3->svga.monitor);
}

static uint8_t
pc98_wab_b_in(uint16_t port, void *priv)
{
    s3_t *s3 = priv;

    if (port == 0xfa2)
        return s3->pc98_wab.index;
    if (s3->pc98_wab.index == 0)
        return 0x20;
    if (s3->pc98_wab.index == 2)
        return 0xff;
    return s3->pc98_wab.index < sizeof(s3->pc98_wab.regs) ?
           s3->pc98_wab.regs[s3->pc98_wab.index] : 0xff;
}

static void
pc98_wab_b_out(uint16_t port, uint8_t val, void *priv)
{
    s3_t *s3 = priv;

    if (port == 0xfa2) {
        s3->pc98_wab.index = val;
        return;
    }
    switch (s3->pc98_wab.index) {
        case 1:
            s3->pc98_wab.regs[1] = val;
            pc98_wab_b_update_window(s3);
            break;
        case 3:
            s3->pc98_wab.regs[3] = val & 3;
            pc98_wab_b_update_window(s3);
            pc98_wab_b_select_output(s3, !!(val & 2));
            break;
        default:
            break;
    }
}

static void
pc98_wab_b_reset(void *priv)
{
    s3_t *s3 = priv;

    mem_mapping_disable(&s3->pc98_wab.mapping);
    s3->reset_state->pc98_wab.mapping = s3->pc98_wab.mapping;
    s3_reset(s3);
    pc98_wab_b_update_window(s3);
    pc98_wab_b_select_output(s3, 0);
}

static void
pc98_wab_b_init_registers(s3_t *s3)
{
    /* Use the PC-9801-85 IPL captures for the otherwise undefined MIX and PIX values. */
    s3->accel.frgd_mix       = 0x02;
    s3->accel.bkgd_mix       = 0x07;
    s3->accel.multifunc[0xa] = 0x80;
    s3->accel.advfunc_cntl   = 0x02;
}

static void *
pc98_wab_b_init(const device_t *info)
{
    s3_t *s3 = s3_init(info);

    pc98_wab_b_init_registers(s3);
    s3_pc98_init_window(s3, &s3->pc98_wab.mapping);
    io_sethandler(0xfa2, 2, pc98_wab_b_in, NULL, NULL, pc98_wab_b_out, NULL, NULL, s3);
    pc98_wab_b_select_output(s3, 0);
    *s3->reset_state = *s3;
    return s3;
}

static void
pc98_wab_b_close(void *priv)
{
    s3_t *s3 = priv;

    io_removehandler(0xfa2, 2, pc98_wab_b_in, NULL, NULL, pc98_wab_b_out, NULL, NULL, s3);
    mem_mapping_disable(&s3->pc98_wab.mapping);
    s3_close(s3);
}

/* MELCO WSN-V2 (2 MB) and WSN-V4 (4 MB) C-BUS Window Accelerator Boards:
   S3 Trio64V+ (86C765) behind a C-BUS-to-PCI gate array at board offset +2
   (51E3h = C3h, 59E3h = 04h), with a CS4231A-KL PCM codec at 0F40h-0F49h,
   optional SRO-F YMF288 FM daughterboard, and optional MBO-D S3 Scenic/MX2
   MPEG daughterboard (IRQ routed via 58E3h). */
static void
pc98_wsn_v_snd_update(s3_t *s3)
{
    if (s3->pc98_wsn.snd)
        pc98_wsn_snd_set_ctrl(s3->pc98_wsn.snd, s3->pc98_wsn.fm_ctrl,
                              s3->pc98_wsn.snd_id, s3->pc98_wsn.pcm_ctrl);
}

static void
pc98_wsn_v_select_output(s3_t *s3, int selected)
{
    if (selected == (s3->pc98_wsn.relay & 1))
        return;
    s3->pc98_wsn.relay = (uint8_t) selected;
    pc98_wab_b_select_output(s3, selected);
}

static void
pc98_wsn_v_update_mappings(s3_t *s3)
{
    const int     gfx  = pc98_gfx_mode();
    const uint8_t ctrl = s3->pc98_wsn.reg_54e2;
    const int     en   = s3->pc98_wsn.maps_added && (ctrl & 0x02);
    const uint8_t mode = ctrl & 0x0c;

    if (!s3->pc98_wsn.maps_added)
        return;

    if (en && (mode == 0x0c) && !(gfx & PC98_GFX_256COLOR)) {
        mem_mapping_set_addr(&s3->pc98_wsn.f0_map, 0xf00000, 0x10000);
        mem_mapping_set_addr(&s3->pc98_wsn.f1_map, 0xf10000, 0x10000);
    } else {
        mem_mapping_disable(&s3->pc98_wsn.f0_map);
        mem_mapping_disable(&s3->pc98_wsn.f1_map);
    }

    if (en && (mode != 0x0c) && !(gfx & (PC98_GFX_16COLOR | PC98_GFX_256COLOR)))
        mem_mapping_set_addr(&s3->pc98_wsn.ebank_map, 0x0e0000, 0x8000);
    else
        mem_mapping_disable(&s3->pc98_wsn.ebank_map);
}

static void
pc98_wsn_v_gfx_mode_changed(void *priv)
{
    pc98_wsn_v_update_mappings((s3_t *) priv);
}

static int
pc98_wsn_v_is_s3_legacy_port(uint16_t port)
{
    return ((port >= 0x03a0) && (port <= 0x03df)) ||
           (port == 0x02e8) || (port == 0x02e9) ||
           (port == 0x82ec) || (port == 0x82ed) ||
           (port == 0x00e2) || (port == 0x00e3) ||
           (port == 0x00e8) || (port == 0x00e9);
}

static int
pc98_wsn_v_is_accel_port(uint16_t port)
{
    if ((port == 0x42e8) || (port == 0x42e9) ||
        (port == 0x46e8) || (port == 0x46e9) ||
        (port == 0x4ae8) || (port == 0x4ae9))
        return 1;
    if (port < 0x8000)
        return 0;
    const uint16_t base = port & 0xfffc;
    return (base == 0x82e8) || (base == 0x86e8) || (base == 0x8ae8) || (base == 0x8ee8) ||
           (base == 0x92e8) || (base == 0x96e8) || (base == 0x9ae8) || (base == 0x9ee8) ||
           (base == 0xa2e8) || (base == 0xa6e8) || (base == 0xaae8) || (base == 0xaee8) ||
           (base == 0xb2e8) || (base == 0xb6e8) || (base == 0xbae8) || (base == 0xbee8) ||
           (base == 0xcae8) || (base == 0xe2e8) || (base == 0xeae8) || (base == 0xfee8);
}

static uint8_t
pc98_wsn_v_io_port_readb(s3_t *s3, uint16_t port)
{
    if (s3->pc98_wsn.reg_54e2 & 0x40)
        return s3_pci_read(0, port & 0xff, 1, s3);
    if (!(s3->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_IO))
        return 0xff;
    if (pc98_wsn_v_is_s3_legacy_port(port))
        return s3_in(port, s3);
    if (pc98_wsn_v_is_accel_port(port))
        return s3_accel_in(port, s3);
    return 0xff;
}

static uint16_t
pc98_wsn_v_io_port_readw(s3_t *s3, uint16_t port)
{
    if (s3->pc98_wsn.reg_54e2 & 0x40)
        return pc98_wsn_v_io_port_readb(s3, port) |
               ((uint16_t) pc98_wsn_v_io_port_readb(s3, port + 1) << 8);
    if (!(s3->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_IO))
        return 0xffff;
    if ((port == 0x9ae8) || (port == 0x9ee8) || (port == 0xe2e8) || (port == 0xe2ea))
        return s3_accel_in_w(port, s3);
    return pc98_wsn_v_io_port_readb(s3, port) |
           ((uint16_t) pc98_wsn_v_io_port_readb(s3, port + 1) << 8);
}

static uint32_t
pc98_wsn_v_io_port_readl(s3_t *s3, uint16_t port)
{
    if (s3->pc98_wsn.reg_54e2 & 0x40)
        return pc98_wsn_v_io_port_readw(s3, port) |
               ((uint32_t) pc98_wsn_v_io_port_readw(s3, port + 2) << 16);
    if (!(s3->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_IO))
        return 0xffffffff;
    if (port == 0xe2e8)
        return s3_accel_in_l(port, s3);
    return pc98_wsn_v_io_port_readw(s3, port) |
           ((uint32_t) pc98_wsn_v_io_port_readw(s3, port + 2) << 16);
}

static void
pc98_wsn_v_io_port_writeb(s3_t *s3, uint16_t port, uint8_t val)
{
    if (s3->pc98_wsn.reg_54e2 & 0x40) {
        s3_pci_write(0, port & 0xff, 1, val, s3);
        return;
    }
    if (!(s3->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_IO))
        return;
    if (pc98_wsn_v_is_s3_legacy_port(port)) {
        s3_out(port, val, s3);
        return;
    }
    if (pc98_wsn_v_is_accel_port(port))
        s3_accel_out(port, val, s3);
}

static void
pc98_wsn_v_io_port_writew(s3_t *s3, uint16_t port, uint16_t val)
{
    if (s3->pc98_wsn.reg_54e2 & 0x40) {
        pc98_wsn_v_io_port_writeb(s3, port, val & 0xff);
        pc98_wsn_v_io_port_writeb(s3, port + 1, val >> 8);
        return;
    }
    if (!(s3->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_IO))
        return;
    if ((port >= 0x8000) && pc98_wsn_v_is_accel_port(port)) {
        s3_accel_out_w(port, val, s3);
        return;
    }
    pc98_wsn_v_io_port_writeb(s3, port, val & 0xff);
    pc98_wsn_v_io_port_writeb(s3, port + 1, val >> 8);
}

static void
pc98_wsn_v_io_port_writel(s3_t *s3, uint16_t port, uint32_t val)
{
    if (s3->pc98_wsn.reg_54e2 & 0x40) {
        pc98_wsn_v_io_port_writew(s3, port, val & 0xffff);
        pc98_wsn_v_io_port_writew(s3, port + 2, val >> 16);
        return;
    }
    if (!(s3->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_IO))
        return;
    if ((port >= 0x8000) && pc98_wsn_v_is_accel_port(port)) {
        s3_accel_out_l(port, val, s3);
        return;
    }
    pc98_wsn_v_io_port_writew(s3, port, val & 0xffff);
    pc98_wsn_v_io_port_writew(s3, port + 2, val >> 16);
}

static uint32_t
pc98_wsn_v_pci_mem_addr(const s3_t *s3, uint32_t addr, int is_32k)
{
    const uint8_t bank = (s3->pc98_wsn.reg_54e2 & 0x80) ? s3->pc98_wsn.bank_mmio
                                                        : s3->pc98_wsn.bank_vram;
    if (is_32k)
        return ((uint32_t) bank << 15) | (addr & 0x7fff);
    return ((uint32_t) (bank & 0xfe) << 15) | (addr & 0xffff);
}

static int
pc98_wsn_v_in_mmio(const s3_t *s3, uint32_t pci_addr)
{
    const svga_t *svga = &s3->svga;

    if (!((svga->crtc[0x53] & 0x10) || (s3->accel.advfunc_cntl & 0x20)))
        return 0;
    if (svga->crtc[0x53] & 0x20)
        return (pci_addr >= 0xb8000) && (pci_addr < 0xc0000);
    return (pci_addr >= 0xa0000) && (pci_addr < 0xb0000);
}

static int
pc98_wsn_v_in_lfb(const s3_t *s3, uint32_t pci_addr)
{
    const svga_t *svga = &s3->svga;

    if (!((svga->crtc[0x58] & 0x10) || (s3->accel.advfunc_cntl & 0x10)))
        return 0;
    return (s3->linear_size > 0x10000) &&
           (pci_addr >= s3->linear_base) &&
           (pci_addr < (s3->linear_base + s3->linear_size));
}

static uint8_t
pc98_wsn_v_mem_readb_common(s3_t *s3, uint32_t addr, int is_32k)
{
    if (!(s3->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM))
        return 0xff;
    const uint32_t pci_addr = pc98_wsn_v_pci_mem_addr(s3, addr, is_32k);

    if (pc98_wsn_v_in_mmio(s3, pci_addr))
        return s3_accel_read(pci_addr, s3);
    if (pc98_wsn_v_in_lfb(s3, pci_addr))
        return svga_read_linear(pci_addr - s3->linear_base, &s3->svga);
    if ((pci_addr >= 0xa0000) && (pci_addr < 0xc0000))
        return s3_read(pci_addr, s3);
    return 0xff;
}

static uint16_t
pc98_wsn_v_mem_readw_common(s3_t *s3, uint32_t addr, int is_32k)
{
    if (!(s3->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM))
        return 0xffff;
    const uint32_t pci_addr = pc98_wsn_v_pci_mem_addr(s3, addr, is_32k);

    if (pc98_wsn_v_in_mmio(s3, pci_addr))
        return s3_accel_read_w(pci_addr, s3);
    if (pc98_wsn_v_in_lfb(s3, pci_addr))
        return svga_readw_linear(pci_addr - s3->linear_base, &s3->svga);
    if ((pci_addr >= 0xa0000) && (pci_addr < 0xc0000))
        return s3_readw(pci_addr, s3);
    return 0xffff;
}

static uint32_t
pc98_wsn_v_mem_readl_common(s3_t *s3, uint32_t addr, int is_32k)
{
    if (!(s3->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM))
        return 0xffffffff;
    const uint32_t pci_addr = pc98_wsn_v_pci_mem_addr(s3, addr, is_32k);

    if (pc98_wsn_v_in_mmio(s3, pci_addr))
        return s3_accel_read_l(pci_addr, s3);
    if (pc98_wsn_v_in_lfb(s3, pci_addr))
        return svga_readl_linear(pci_addr - s3->linear_base, &s3->svga);
    if ((pci_addr >= 0xa0000) && (pci_addr < 0xc0000))
        return s3_readl(pci_addr, s3);
    return 0xffffffff;
}

static void
pc98_wsn_v_mem_writeb_common(s3_t *s3, uint32_t addr, uint8_t val, int is_32k)
{
    if (!(s3->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM))
        return;
    const uint32_t pci_addr = pc98_wsn_v_pci_mem_addr(s3, addr, is_32k);

    if (pc98_wsn_v_in_mmio(s3, pci_addr))
        s3_accel_write(pci_addr, val, s3);
    else if (pc98_wsn_v_in_lfb(s3, pci_addr))
        svga_write_linear(pci_addr - s3->linear_base, val, &s3->svga);
    else if ((pci_addr >= 0xa0000) && (pci_addr < 0xc0000))
        s3_write(pci_addr, val, s3);
}

static void
pc98_wsn_v_mem_writew_common(s3_t *s3, uint32_t addr, uint16_t val, int is_32k)
{
    if (!(s3->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM))
        return;
    const uint32_t pci_addr = pc98_wsn_v_pci_mem_addr(s3, addr, is_32k);

    if (pc98_wsn_v_in_mmio(s3, pci_addr))
        s3_accel_write_w(pci_addr, val, s3);
    else if (pc98_wsn_v_in_lfb(s3, pci_addr))
        svga_writew_linear(pci_addr - s3->linear_base, val, &s3->svga);
    else if ((pci_addr >= 0xa0000) && (pci_addr < 0xc0000))
        s3_writew(pci_addr, val, s3);
}

static void
pc98_wsn_v_mem_writel_common(s3_t *s3, uint32_t addr, uint32_t val, int is_32k)
{
    if (!(s3->pci_regs[PCI_REG_COMMAND] & PCI_COMMAND_MEM))
        return;
    const uint32_t pci_addr = pc98_wsn_v_pci_mem_addr(s3, addr, is_32k);

    if (pc98_wsn_v_in_mmio(s3, pci_addr))
        s3_accel_write_l(pci_addr, val, s3);
    else if (pc98_wsn_v_in_lfb(s3, pci_addr))
        svga_writel_linear(pci_addr - s3->linear_base, val, &s3->svga);
    else if ((pci_addr >= 0xa0000) && (pci_addr < 0xc0000))
        s3_writel(pci_addr, val, s3);
}

static uint8_t  pc98_wsn_v_f0_readb(uint32_t addr, void *priv) { return pc98_wsn_v_mem_readb_common((s3_t *) priv, addr, 0); }
static uint16_t pc98_wsn_v_f0_readw(uint32_t addr, void *priv) { return pc98_wsn_v_mem_readw_common((s3_t *) priv, addr, 0); }
static uint32_t pc98_wsn_v_f0_readl(uint32_t addr, void *priv) { return pc98_wsn_v_mem_readl_common((s3_t *) priv, addr, 0); }
static void     pc98_wsn_v_f0_writeb(uint32_t addr, uint8_t val, void *priv) { pc98_wsn_v_mem_writeb_common((s3_t *) priv, addr, val, 0); }
static void     pc98_wsn_v_f0_writew(uint32_t addr, uint16_t val, void *priv) { pc98_wsn_v_mem_writew_common((s3_t *) priv, addr, val, 0); }
static void     pc98_wsn_v_f0_writel(uint32_t addr, uint32_t val, void *priv) { pc98_wsn_v_mem_writel_common((s3_t *) priv, addr, val, 0); }

static uint8_t  pc98_wsn_v_f1_readb(uint32_t addr, void *priv) { return pc98_wsn_v_io_port_readb((s3_t *) priv, (uint16_t) (addr & 0xffff)); }
static uint16_t pc98_wsn_v_f1_readw(uint32_t addr, void *priv) { return pc98_wsn_v_io_port_readw((s3_t *) priv, (uint16_t) (addr & 0xffff)); }
static uint32_t pc98_wsn_v_f1_readl(uint32_t addr, void *priv) { return pc98_wsn_v_io_port_readl((s3_t *) priv, (uint16_t) (addr & 0xffff)); }
static void     pc98_wsn_v_f1_writeb(uint32_t addr, uint8_t val, void *priv) { pc98_wsn_v_io_port_writeb((s3_t *) priv, (uint16_t) (addr & 0xffff), val); }
static void     pc98_wsn_v_f1_writew(uint32_t addr, uint16_t val, void *priv) { pc98_wsn_v_io_port_writew((s3_t *) priv, (uint16_t) (addr & 0xffff), val); }
static void     pc98_wsn_v_f1_writel(uint32_t addr, uint32_t val, void *priv) { pc98_wsn_v_io_port_writel((s3_t *) priv, (uint16_t) (addr & 0xffff), val); }

static uint8_t
pc98_wsn_v_ebank_readb(uint32_t addr, void *priv)
{
    s3_t *s3 = (s3_t *) priv;
    switch (s3->pc98_wsn.reg_54e2 & 0x0c) {
        case 0x00:
            return pc98_wsn_v_io_port_readb(s3, (uint16_t) (addr & 0x7fff));
        case 0x04:
            return pc98_wsn_v_io_port_readb(s3, (uint16_t) (0x8000 | (addr & 0x7fff)));
        case 0x08:
            return pc98_wsn_v_mem_readb_common(s3, addr, 1);
        default:
            return 0xff;
    }
}

static uint16_t
pc98_wsn_v_ebank_readw(uint32_t addr, void *priv)
{
    s3_t *s3 = (s3_t *) priv;
    switch (s3->pc98_wsn.reg_54e2 & 0x0c) {
        case 0x00:
            return pc98_wsn_v_io_port_readw(s3, (uint16_t) (addr & 0x7fff));
        case 0x04:
            return pc98_wsn_v_io_port_readw(s3, (uint16_t) (0x8000 | (addr & 0x7fff)));
        case 0x08:
            return pc98_wsn_v_mem_readw_common(s3, addr, 1);
        default:
            return 0xffff;
    }
}

static uint32_t
pc98_wsn_v_ebank_readl(uint32_t addr, void *priv)
{
    s3_t *s3 = (s3_t *) priv;
    switch (s3->pc98_wsn.reg_54e2 & 0x0c) {
        case 0x00:
            return pc98_wsn_v_io_port_readl(s3, (uint16_t) (addr & 0x7fff));
        case 0x04:
            return pc98_wsn_v_io_port_readl(s3, (uint16_t) (0x8000 | (addr & 0x7fff)));
        case 0x08:
            return pc98_wsn_v_mem_readl_common(s3, addr, 1);
        default:
            return 0xffffffff;
    }
}

static void
pc98_wsn_v_ebank_writeb(uint32_t addr, uint8_t val, void *priv)
{
    s3_t *s3 = (s3_t *) priv;
    switch (s3->pc98_wsn.reg_54e2 & 0x0c) {
        case 0x00:
            pc98_wsn_v_io_port_writeb(s3, (uint16_t) (addr & 0x7fff), val);
            break;
        case 0x04:
            pc98_wsn_v_io_port_writeb(s3, (uint16_t) (0x8000 | (addr & 0x7fff)), val);
            break;
        case 0x08:
            pc98_wsn_v_mem_writeb_common(s3, addr, val, 1);
            break;
        default:
            break;
    }
}

static void
pc98_wsn_v_ebank_writew(uint32_t addr, uint16_t val, void *priv)
{
    s3_t *s3 = (s3_t *) priv;
    switch (s3->pc98_wsn.reg_54e2 & 0x0c) {
        case 0x00:
            pc98_wsn_v_io_port_writew(s3, (uint16_t) (addr & 0x7fff), val);
            break;
        case 0x04:
            pc98_wsn_v_io_port_writew(s3, (uint16_t) (0x8000 | (addr & 0x7fff)), val);
            break;
        case 0x08:
            pc98_wsn_v_mem_writew_common(s3, addr, val, 1);
            break;
        default:
            break;
    }
}

static void
pc98_wsn_v_ebank_writel(uint32_t addr, uint32_t val, void *priv)
{
    s3_t *s3 = (s3_t *) priv;
    switch (s3->pc98_wsn.reg_54e2 & 0x0c) {
        case 0x00:
            pc98_wsn_v_io_port_writel(s3, (uint16_t) (addr & 0x7fff), val);
            break;
        case 0x04:
            pc98_wsn_v_io_port_writel(s3, (uint16_t) (0x8000 | (addr & 0x7fff)), val);
            break;
        case 0x08:
            pc98_wsn_v_mem_writel_common(s3, addr, val, 1);
            break;
        default:
            break;
    }
}

static uint8_t
pc98_wsn_v_port_in(uint16_t port, void *priv)
{
    const s3_t *s3 = (const s3_t *) priv;

    switch (port) {
        case 0x51e1:
            return 0xff;
        case 0x51e2:
            return s3->pc98_wsn.fm_ctrl;
        case 0x51e3:
            return 0xc3;
        case 0x52e2:
            return s3->pc98_wsn.reg_52e2;
        case 0x52e3:
            return s3->pc98_wsn.reg_52e3;
        case 0x53e2:
            return (s3->pc98_wsn.reg_54e2 & 0x80) ? s3->pc98_wsn.bank_mmio
                                                  : s3->pc98_wsn.bank_vram;
        case 0x53e3:
            return s3->pc98_wsn.mask_53e3;
        case 0x54e2:
            return s3->pc98_wsn.reg_54e2;
        case 0x54e3:
            return s3->pc98_wsn.mask_54e3;
        case 0x55e2:
            return s3->pc98_wsn.reg_55e2;
        case 0x55e3:
            return s3->pc98_wsn.reg_55e3;
        case 0x56e2:
            return s3->pc98_wsn.reg_56e2;
        case 0x56e3:
            return s3->pc98_wsn.mode;
        case 0x57e2:
            return s3->pc98_wsn.reg_57e2;
        case 0x57e3:
            return s3->pc98_wsn.snd_id;
        case 0x58e3:
            return s3->pc98_wsn.reg_58e3;
        case 0x59e2:
            return s3->pc98_wsn.reg_59e2;
        case 0x59e3:
            return 0x04;
        case 0x5ae2:
            return s3->pc98_wsn.reg_5ae2;
        case 0x5ae3:
            return s3->pc98_wsn.reg_5ae3;
        case 0x5be2:
            return s3->pc98_wsn.reg_5be2;
        case 0x5be3:
            return s3->pc98_wsn.pcm_ctrl;
        default:
            return 0xff;
    }
}

static void
pc98_wsn_v_port_out(uint16_t port, uint8_t val, void *priv)
{
    static const int mx2_irq_map[6] = { 0, 3, 5, 6, 10, 12 };
    s3_t            *s3             = (s3_t *) priv;

    switch (port) {
        case 0x51e2:
            s3->pc98_wsn.fm_ctrl = val;
            pc98_wsn_v_snd_update(s3);
            break;
        case 0x52e2:
            s3->pc98_wsn.reg_52e2 = val;
            break;
        case 0x52e3:
            s3->pc98_wsn.reg_52e3 = val;
            break;
        case 0x53e2:
            if (s3->pc98_wsn.reg_54e2 & 0x80)
                s3->pc98_wsn.bank_mmio = (s3->pc98_wsn.bank_mmio & ~s3->pc98_wsn.mask_53e3) |
                                         (val & s3->pc98_wsn.mask_53e3);
            else
                s3->pc98_wsn.bank_vram = (s3->pc98_wsn.bank_vram & ~s3->pc98_wsn.mask_53e3) |
                                         (val & s3->pc98_wsn.mask_53e3);
            break;
        case 0x53e3:
            s3->pc98_wsn.mask_53e3 = val;
            break;
        case 0x54e2: {
            const uint8_t prev = s3->pc98_wsn.reg_54e2;
            s3->pc98_wsn.reg_54e2 = (prev & ~s3->pc98_wsn.mask_54e3) |
                                    (val & s3->pc98_wsn.mask_54e3);
            if ((prev ^ s3->pc98_wsn.reg_54e2) & 0x0e)
                pc98_wsn_v_update_mappings(s3);
            if ((prev ^ s3->pc98_wsn.reg_54e2) & 0x01)
                pc98_wsn_v_select_output(s3, s3->pc98_wsn.reg_54e2 & 0x01);
            break;
        }
        case 0x54e3:
            s3->pc98_wsn.mask_54e3 = val;
            break;
        case 0x55e2:
            s3->pc98_wsn.reg_55e2 = val;
            break;
        case 0x55e3:
            s3->pc98_wsn.reg_55e3 = val;
            break;
        case 0x56e2:
            s3->pc98_wsn.reg_56e2 = val;
            break;
        case 0x56e3:
            s3->pc98_wsn.mode = val;
            break;
        case 0x57e2:
            s3->pc98_wsn.reg_57e2 = val;
            break;
        case 0x57e3:
            s3->pc98_wsn.snd_id = val;
            pc98_wsn_v_snd_update(s3);
            break;
        case 0x58e3:
            s3->pc98_wsn.reg_58e3 = val;
            if (s3->mx2)
                scenic_mx2_set_isa_irq(s3->mx2, (val < 6) ? mx2_irq_map[val] : 0);
            break;
        case 0x59e2:
            s3->pc98_wsn.reg_59e2 = val;
            break;
        case 0x5ae2:
            s3->pc98_wsn.reg_5ae2 = val;
            break;
        case 0x5ae3:
            s3->pc98_wsn.reg_5ae3 = val;
            break;
        case 0x5be2:
            s3->pc98_wsn.reg_5be2 = val;
            break;
        case 0x5be3:
            s3->pc98_wsn.pcm_ctrl = val;
            pc98_wsn_v_snd_update(s3);
            break;
        default:
            break;
    }
}

static void
pc98_wsn_v_reset(void *priv)
{
    s3_t *s3 = (s3_t *) priv;

    mem_mapping_disable(&s3->pc98_wsn.f0_map);
    mem_mapping_disable(&s3->pc98_wsn.f1_map);
    mem_mapping_disable(&s3->pc98_wsn.ebank_map);
    s3->reset_state->pc98_wsn.f0_map    = s3->pc98_wsn.f0_map;
    s3->reset_state->pc98_wsn.f1_map    = s3->pc98_wsn.f1_map;
    s3->reset_state->pc98_wsn.ebank_map = s3->pc98_wsn.ebank_map;
    s3_reset(s3);

    s3->pci_regs[PCI_REG_COMMAND] = 0x00;
    s3->svga.crtc[0x53]           = 0x00;
    s3->pc98_wsn.bank_vram        = 0x00;
    s3->pc98_wsn.bank_mmio        = 0x00;
    s3->pc98_wsn.mask_53e3        = 0x00;
    s3->pc98_wsn.reg_54e2         = 0x00;
    s3->pc98_wsn.mask_54e3        = 0x00;
    s3->pc98_wsn.reg_55e2         = 0x00;
    s3->pc98_wsn.reg_55e3         = 0x00;
    s3->pc98_wsn.reg_58e3         = 0x00;
    s3->pc98_wsn.fm_ctrl          = 0x00;
    s3->pc98_wsn.reg_52e2         = 0x00;
    s3->pc98_wsn.reg_52e3         = 0x00;
    s3->pc98_wsn.reg_56e2         = 0x00;
    s3->pc98_wsn.mode             = 0x00;
    s3->pc98_wsn.reg_57e2         = 0x00;
    s3->pc98_wsn.snd_id           = 0x00;
    s3->pc98_wsn.reg_59e2         = 0x00;
    s3->pc98_wsn.reg_5ae2         = 0x00;
    s3->pc98_wsn.reg_5ae3         = 0x00;
    s3->pc98_wsn.reg_5be2         = 0x00;
    s3->pc98_wsn.pcm_ctrl         = 0xf7;
    pc98_wsn_v_snd_update(s3);
    if (s3->mx2)
        scenic_mx2_set_isa_irq(s3->mx2, 0);
    pc98_wsn_v_update_mappings(s3);
    s3->pc98_wsn.relay = 1;
    pc98_wsn_v_select_output(s3, 0);
}

static void *
pc98_wsn_v_init(const device_t *info)
{
    s3_t *s3 = s3_init(info);

    if (!s3)
        return NULL;

    mem_mapping_add(&s3->pc98_wsn.f0_map, 0, 0,
                    pc98_wsn_v_f0_readb, pc98_wsn_v_f0_readw, pc98_wsn_v_f0_readl,
                    pc98_wsn_v_f0_writeb, pc98_wsn_v_f0_writew, pc98_wsn_v_f0_writel,
                    NULL, MEM_MAPPING_EXTERNAL, s3);
    mem_mapping_add(&s3->pc98_wsn.f1_map, 0, 0,
                    pc98_wsn_v_f1_readb, pc98_wsn_v_f1_readw, pc98_wsn_v_f1_readl,
                    pc98_wsn_v_f1_writeb, pc98_wsn_v_f1_writew, pc98_wsn_v_f1_writel,
                    NULL, MEM_MAPPING_EXTERNAL, s3);
    mem_mapping_add(&s3->pc98_wsn.ebank_map, 0, 0,
                    pc98_wsn_v_ebank_readb, pc98_wsn_v_ebank_readw, pc98_wsn_v_ebank_readl,
                    pc98_wsn_v_ebank_writeb, pc98_wsn_v_ebank_writew, pc98_wsn_v_ebank_writel,
                    NULL, MEM_MAPPING_EXTERNAL, s3);
    mem_mapping_disable(&s3->pc98_wsn.f0_map);
    mem_mapping_disable(&s3->pc98_wsn.f1_map);
    mem_mapping_disable(&s3->pc98_wsn.ebank_map);
    s3->pc98_wsn.maps_added = 1;

    io_sethandler(0x51e1, 3, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_sethandler(0x52e2, 2, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_sethandler(0x53e2, 2, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_sethandler(0x54e2, 2, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_sethandler(0x55e2, 2, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_sethandler(0x56e2, 2, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_sethandler(0x57e2, 2, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_sethandler(0x58e3, 1, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_sethandler(0x59e2, 2, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_sethandler(0x5ae2, 2, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_sethandler(0x5be2, 2, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);

    pc98_gfx_mode_listen(pc98_wsn_v_gfx_mode_changed, s3);

    if (device_get_config_int("wsn_v_sro_f"))
        s3->pc98_wsn.snd = device_add(&pc98_wsn_sound_device);
    else
        s3->pc98_wsn.snd = device_add(&pc98_wsn_pcm_sound_device);

    if (device_get_config_int("wsn_v_mbo_d")) {
        const scenic_mx2_host_t host = {
            .priv        = s3,
            .set_pci_irq = s3_mx2_set_irq,
            .frame       = s3_mx2_frame,
            .i2c_bus     = i2c_gpio_get_bus(s3->i2c),
            .video_in    = s3_mx2_video_in
        };
        s3->mx2 = scenic_mx2_init(&host, 0, SCENIC_MX2_DIGITIZER_NONE);
    }

    s3->pci_regs[PCI_REG_COMMAND] = 0x00;
    *s3->reset_state = *s3;
    pc98_wsn_v_reset(s3);
    return s3;
}

static void
pc98_wsn_v_close(void *priv)
{
    s3_t *s3 = (s3_t *) priv;

    pc98_gfx_mode_listen(NULL, NULL);
    io_removehandler(0x51e1, 3, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_removehandler(0x52e2, 2, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_removehandler(0x53e2, 2, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_removehandler(0x54e2, 2, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_removehandler(0x55e2, 2, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_removehandler(0x56e2, 2, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_removehandler(0x57e2, 2, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_removehandler(0x58e3, 1, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_removehandler(0x59e2, 2, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_removehandler(0x5ae2, 2, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    io_removehandler(0x5be2, 2, pc98_wsn_v_port_in, NULL, NULL, pc98_wsn_v_port_out, NULL, NULL, s3);
    mem_mapping_disable(&s3->pc98_wsn.f0_map);
    mem_mapping_disable(&s3->pc98_wsn.f1_map);
    mem_mapping_disable(&s3->pc98_wsn.ebank_map);
    s3_close(s3);
}

// clang-format off
static const device_config_t s3_trio_onboard_config[] = {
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

static const device_config_t s3_trio64v_onboard_config[] = {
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
        .name           = "colorkey",
        .description    = "Video chroma-keying",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t s3_86c805_onboard_vlb_device = {
    .name          = "S3 86c805 VLB On-Board",
    .internal_name = "px_s3_805_onboard_vlb",
    .flags         = DEVICE_VLB,
    .local         = S3_86C805_ONBOARD,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = NULL
};

const device_t s3_trio32_onboard_vlb_device = {
    .name          = "S3 Trio32 VLB On-Board",
    .internal_name = "px_trio32_onboard_vlb",
    .flags         = DEVICE_VLB,
    .local         = S3_PHOENIX_TRIO32_ONBOARD,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = NULL
};

const device_t s3_trio32_onboard_pci_device = {
    .name          = "S3 Trio32 PCI On-Board",
    .internal_name = "px_trio32_onboard_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_PHOENIX_TRIO32_ONBOARD,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_trio_onboard_config
};

const device_t s3_trio64_onboard_pci_device = {
    .name          = "S3 Trio64 PCI On-Board",
    .internal_name = "trio64_onboard_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_PHOENIX_TRIO64_ONBOARD,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_trio_onboard_config
};

const device_t s3_trio64vplus_onboard_pci_device = {
    .name          = "S3 Trio64V+ PCI On-Board",
    .internal_name = "trio64vplus_onboard_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_PHOENIX_TRIO64VPLUS_ONBOARD,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_trio64v_onboard_config
};

const device_t s3_trio64v2dx_onboard_pci_device = {
    .name          = "S3 Trio64V2/DX On-Board PCI",
    .internal_name = "trio64v2dx_onboard_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_TRIO64V2_DX_ONBOARD,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_trio64v_onboard_config
};

// clang-format off
static const device_config_t s3_86c911_isa_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "orchid_s3_911",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Diamond Stealth VRAM 911",
                .internal_name = "stealthvram911_isa",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_DIAMOND_STEALTH_VRAM_911,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_DIAMOND_STEALTH_VRAM_911, "" }
            },
            {
                .name          = "Orchid Fahrenheit 1280",
                .internal_name = "orchid_s3_911",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_ORCHID_86C911,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_ORCHID_86C911, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "512 KB", .value = 0 },
            { .description = "1 MB",   .value = 1 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_86c924_isa_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "ami_s3_924",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "AMI Graphics Accelerator 215X",
                .internal_name = "ami_s3_924",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_AMI_86C924,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_AMI_86C924, "" }
            },
            {
                .name          = "Diamond Stealth VRAM 924",
                .internal_name = "stealthvram924_isa",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_DIAMOND_STEALTH_VRAM_924,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_DIAMOND_STEALTH_VRAM_924, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "512 KB", .value = 0 },
            { .description = "1 MB",   .value = 1 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_86c928_isa_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "elsawin2k928_isa",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "ELSA Winner 2000 928",
                .internal_name = "elsawin2k928_isa",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_ELSAWIN2K_86C928,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_ELSAWIN2K_86C928, "" }
            },
            {
                .name          = "Metheus Premier 928",
                .internal_name = "metheus928_isa",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_METHEUS_86C928,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_METHEUS_86C928, "" }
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

static const device_config_t s3_86c928_vlb_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "elsawin1k928_vlb",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "ELSA Winner 1000 928",
                .internal_name = "elsawin1k928_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_ELSAWIN1K_86C928,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_ELSAWIN1KVL_86C928, "" }
            },
            {
                .name          = "Metheus Premier 928",
                .internal_name = "metheus928_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_METHEUS_86C928,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_METHEUS_86C928, "" }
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

static const device_config_t s3_86c928_pci_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "elsawin1k928_pci",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "ELSA Winner 1000 928",
                .internal_name = "elsawin1k928_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_ELSAWIN1KPCI_86C928,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MIN_MEMORY | 1,
                .files         = { ROM_ELSAWIN1KPCI_86C928, "" }
            },
            {
                .name          = "SPEA V7-Mercury Lite",
                .internal_name = "spea_mercurylite_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_SPEA_MERCURY_LITE_PCI,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (1 << 8),
                .files         = { ROM_SPEA_MERCURY_LITE_PCI, "" }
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
            { .description = "512 KB", .value = 0 },
            { .description = "1 MB",   .value = 1 },
            { .description = "2 MB",   .value = 2 },
            { .description = "4 MB",   .value = 4 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_86c801_isa_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "px_86c801_isa",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Orchid Fahrenheit 1280+",
                .internal_name = "orchid_s3_801",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_ORCHID_86C801,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_ORCHID_86C801, "" }
            },
            {
                .name          = "Phoenix",
                .internal_name = "px_86c801_isa",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_PHOENIX_86C801,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_PHOENIX_86C80X, "" }
            },
            {
                .name          = "SPEA V7-Mirage ISA",
                .internal_name = "px_s3_v7_801_isa",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_SPEA_MIRAGE_86C801,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_SPEA_MIRAGE_86C801, "" }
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
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_86c805_isa_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "winner1000_805_isa",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "ELSA Winner 1000 805i",
                .internal_name = "winner1000_805_isa",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_WINNER1000_805,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_WINNER1000_805, "" }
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
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_86c805_vlb_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "px_86c805_vlb",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Digital (DEC) PC76H-EA",
                .internal_name = "digital_s3_805",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_DIGITAL_86C805,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_DIGITAL_86C805, "" }
            },
            {
                .name          = "miroCRYSTAL 8S",
                .internal_name = "mirocrystal8s_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_MIROCRYSTAL8S_805,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_MIROCRYSTAL8S_805, "" }
            },
            {
                .name          = "miroCRYSTAL 10SD",
                .internal_name = "mirocrystal10sd_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_MIROCRYSTAL10SD_805,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_MIROCRYSTAL10SD_805, "" }
            },
            {
                .name          = "Orchid Fahrenheit 1280+",
                .internal_name = "orchid_s3_805",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_ORCHID_86C805,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_ORCHID_86C805, "" }
            },
            {
                .name          = "Phoenix",
                .internal_name = "px_86c805_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_PHOENIX_86C805,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_PHOENIX_86C80X, "" }
            },
            {
                .name          = "SPEA V7-Mirage VL",
                .internal_name = "px_s3_v7_805_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_SPEA_MIRAGE_86C805,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_SPEA_MIRAGE_86C805, "" }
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
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_vision864_vlb_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "px_vision864_vlb",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "miroCRYSTAL 20SD",
                .internal_name = "mirocrystal20sd_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_MIROCRYSTAL20SD_864,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_MIROCRYSTAL20SD_864_VLB, "" }
            },
            {
                .name          = "Paradise Bahamas 64",
                .internal_name = "bahamas64_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_PARADISE_BAHAMAS64,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_PARADISE_BAHAMAS64, "" }
            },
            {
                .name          = "Phoenix",
                .internal_name = "px_vision864_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_PHOENIX_VISION864,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_PHOENIX_VISION864, "" }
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
            { .description = "1 MB",   .value = 1 },
            { .description = "2 MB",   .value = 2 },
            { .description = "4 MB",   .value = 4 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_vision864_pci_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "px_vision864_pci",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Diamond Stealth64 Graphics 2000",
                .internal_name = "stealth64d_864_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_DIAMOND_STEALTH64_864,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_DIAMOND_STEALTH64_864, "" }
            },
            {
                .name          = "Digital (DEC) PCXAG-AL",
                .internal_name = "dec_vision864_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_DEC_VISION864,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_DEC_VISION864, "" }
            },
            {
                .name          = "Leadtek WinFast S430", /* Also known as: ASUS VideoMagic PCI-V864 */
                .internal_name = "leadtek_s430_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_LEADTEK_VISION864,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_LEADTEK_VISION864, "" }
            },
            {
                .name          = "Paradise Bahamas 64",
                .internal_name = "bahamas64_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_PARADISE_BAHAMAS64,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_PARADISE_BAHAMAS64, "" }
            },
            {
                .name          = "Phoenix",
                .internal_name = "px_vision864_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_PHOENIX_VISION864,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_PHOENIX_VISION864, "" }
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
            { .description = "1 MB",   .value = 1 },
            { .description = "2 MB",   .value = 2 },
            { .description = "4 MB",   .value = 4 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_trio32_vlb_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "px_trio32_vlb",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Diamond Stealth SE",
                .internal_name = "stealthse_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_DIAMOND_STEALTH_SE,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_DIAMOND_STEALTH_SE, "" }
            },
            {
                .name          = "Phoenix",
                .internal_name = "px_trio32_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_PHOENIX_TRIO32,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_PHOENIX_TRIO32, "" }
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
            { .description = "512 KB", .value = 0 },
            { .description = "1 MB",   .value = 1 },
            { .description = "2 MB",   .value = 2 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_trio32_pci_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "px_trio32_pci",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Diamond Stealth SE",
                .internal_name = "stealthse_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_DIAMOND_STEALTH_SE,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_DIAMOND_STEALTH_SE, "" }
            },
            {
                .name          = "Phoenix",
                .internal_name = "px_trio32_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_PHOENIX_TRIO32,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_PHOENIX_TRIO32, "" }
            },
            {
                .name          = "SPEA V7-Mirage P-32",
                .internal_name = "spea_mirage32p_pci", /* TODO: to add migration */
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_SPEA_TRIO32,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_SPEA_TRIO32, "" }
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
            { .description = "512 KB", .value = 0 },
            { .description = "1 MB",   .value = 1 },
            { .description = "2 MB",   .value = 2 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_vision964_vlb_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "stealth64v_vlb",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Diamond Stealth64 VRAM",
                .internal_name = "stealth64v_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_DIAMOND_STEALTH64_964,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_DIAMOND_STEALTH64_964, "" }
            },
            {
                .name          = "miroCRYSTAL 20SV",
                .internal_name = "mirocrystal20sv_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_MIROCRYSTAL20SV_964,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_MIROCRYSTAL20SV_964_VLB, "" }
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
            { .description = "1 MB",   .value = 1 },
            { .description = "2 MB",   .value = 2 },
            { .description = "4 MB",   .value = 4 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_vision964_pci_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "elsawin2kprox_964_pci",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Diamond Stealth64 VRAM",
                .internal_name = "stealth64v_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_DIAMOND_STEALTH64_964,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (4 << 8),
                .files         = { ROM_DIAMOND_STEALTH64_964, "" }
            },
            {
                .name          = "ELSA Winner 2000 Pro/X",
                .internal_name = "elsawin2kprox_964_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_ELSAWIN2KPROX_964,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_ELSAWIN2KPROX_964, "" }
            },
            {
                .name          = "miroCRYSTAL 20SV",
                .internal_name = "mirocrystal20sv_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_MIROCRYSTAL20SV_964,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_MIROCRYSTAL20SV_964_PCI, "" }
            },
            {
                .name          = "SPEA V7-Mercury P-64",
                .internal_name = "spea_mercury64p_964_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_SPEA_86C964,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_SPEA_86C964, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 8,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1 MB", .value = 1 },
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = "8 MB", .value = 8 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_trio64_vlb_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "px_trio64_vlb",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Diamond Stealth64 Graphics 2000",
                .internal_name = "stealth64d_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_DIAMOND_STEALTH64_764,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_DIAMOND_STEALTH64_764, "" }
            },
            {
                .name          = "Number Nine 9FX Vision 330",
                .internal_name = "n9_9fx_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_NUMBER9_9FX,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_NUMBER9_9FX, "" }
            },
            {
                .name          = "Phoenix",
                .internal_name = "px_trio64_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_PHOENIX_TRIO64,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_PHOENIX_TRIO64, "" }
            },
            {
                .name          = "SPEA V7-Mirage P-64",
                .internal_name = "spea_miragep64_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_SPEA_MIRAGE_P64,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_SPEA_MIRAGE_P64, "" }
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
            { .description = "1 MB",   .value = 1 },
            { .description = "2 MB",   .value = 2 },
            { .description = "4 MB",   .value = 4 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_trio64_pci_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "px_trio64_pci",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Diamond Stealth64 Graphics 2000",
                .internal_name = "stealth64d_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_DIAMOND_STEALTH64_764,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_DIAMOND_STEALTH64_764, "" }
            },
            {
                .name          = "ExpertColor DSP-3364P",
                .internal_name = "expertcolor_dsp3364p_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_EXPERTCOLOR_DSP3364P,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_EXPERTCOLOR_DSP3364P, "" }
            },
            {
                .name          = "Number Nine 9FX Vision 330",
                .internal_name = "n9_9fx_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_NUMBER9_9FX,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_NUMBER9_9FX, "" }
            },
            {
                .name          = "Phoenix",
                .internal_name = "px_trio64_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_PHOENIX_TRIO64,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_PHOENIX_TRIO64, "" }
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
            { .description = "1 MB",   .value = 1 },
            { .description = "2 MB",   .value = 2 },
            { .description = "4 MB",   .value = 4 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_vision868_pci_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "px_vision868_pci",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Genoa Phantom 64", /* TODO: to add the VLB version. */
                .internal_name = "phantom64_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_GENOA_VISION868,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_GENOA_VISION868, "" }
            },
            {
                .name          = "miroVIDEO 20SD",
                .internal_name = "mirovideo20sd_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_MIROVIDEO_VISION868,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_MIROVIDEO_VISION868, "" }
            },
            {
                .name          = "Number Nine 9FX Motion 531",
                .internal_name = "n9_9fx_531_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_NUMBER9_9FX_531,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_NUMBER9_9FX_531, "" }
            },
            {
                .name          = "Phoenix",
                .internal_name = "px_vision868_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_PHOENIX_VISION868,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_PHOENIX_VISION868, "" }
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
            { .description = "1 MB",   .value = 1 },
            { .description = "2 MB",   .value = 2 },
            { .description = "4 MB",   .value = 4 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_vision968_vlb_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "stealth64vv_vlb",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Diamond Stealth64 Video 3000",
                .internal_name = "stealth64vv_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_DIAMOND_STEALTH64_968,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_DIAMOND_STEALTH64_968, "" }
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
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_vision968_pci_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "elsawin2kprox_pci",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Diamond Stealth64 Video 3000 Ver. 2",
                .internal_name = "stealth64vv_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_DIAMOND_STEALTH64_968,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MIN_MEMORY | BIOS_LIMIT_MAX_MEMORY | 2 | (4 << 8),
                .files         = { ROM_DIAMOND_STEALTH64_968, "" }
            },
            {
                .name          = "ELSA Winner 2000 Pro/X",
                .internal_name = "elsawin2kprox_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_ELSAWIN2KPROX,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_ELSAWIN2KPROX, "" }
            },
            {
                .name          = "miroVIDEO 40SV Ergo",
                .internal_name = "mirovideo40sv_pcii",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_MIROVIDEO40SV_ERGO_968,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (4 << 8),
                .files         = { ROM_MIROVIDEO40SV_ERGO_968_PCI, "" }
            },
            {
                .name          = "Number Nine 9FX Motion 771",
                .internal_name = "n9_9fx_771_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_NUMBER9_9FX_771,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_NUMBER9_9FX_771, "" }
            },
            {
                .name          = "Phoenix",
                .internal_name = "px_vision968_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_PHOENIX_VISION968,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (4 << 8),
                .files         = { ROM_PHOENIX_VISION968, "" }
            },
            {
                .name          = "SPEA V7-Mercury P-64V",
                .internal_name = "spea_mercury64p_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_SPEA_MERCURY_P64V,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (4 << 8),
                .files         = { ROM_SPEA_MERCURY_P64V, "" }
            },
            {
                .name          = "SPEA V7-Mercury P-64V (IBM RGB525)",
                .internal_name = "spea_mercury64p_rgb525_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_SPEA_MERCURY_P64V_RGB525,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (4 << 8),
                .files         = { ROM_SPEA_MERCURY_P64V_RGB525, "" }
            },
            { .files_no = 0 }
        },
    },
    {
        .name           = "memory",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 8,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "1 MB", .value = 1 },
            { .description = "2 MB", .value = 2 },
            { .description = "4 MB", .value = 4 },
            { .description = "8 MB", .value = 8 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_trio64vplus_vlb_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "stb_trio64vplus_vlb",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "STB PowerGraph 64 Video",
                .internal_name = "stb_trio64vplus_vlb",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_STB_POWERGRAPH_64_VIDEO,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_STB_POWERGRAPH_64_VIDEO, "" }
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
            { .description = "1 MB",   .value = 1 },
            { .description = "2 MB",   .value = 2 },
            { .description = ""                   }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "colorkey",
        .description    = "Video chroma-keying",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name        = "scenic_mx2",
        .description = "S3 Scenic/MX2 MPEG decoder",
        .type        = CONFIG_SELECTION,
        .default_int = 0,
        .selection   = {
            { .description = "None",   .value =  0 },
            { .description = "IRQ 5",  .value =  5 },
            { .description = "IRQ 7",  .value =  7 },
            { .description = "IRQ 9",  .value =  9 },
            { .description = "IRQ 10", .value = 10 },
            { .description = "IRQ 11", .value = 11 },
            { .description = "IRQ 12", .value = 12 },
            { .description = "IRQ 15", .value = 15 },
            { .description = ""                    }
        }
    },
    {
        .name        = "scenic_mx2_vpx",
        .description = "Scenic/MX2 video digitizer",
        .type        = CONFIG_SELECTION,
        .default_int = 0,
        .selection      = {
            { .description = "None",            .value = SCENIC_MX2_DIGITIZER_NONE },
            { .description = "ITT VPX 3220A",   .value = SCENIC_MX2_DIGITIZER_VPX },
            { .description = "ITT VPX 3220A + TV tuner (Diamond TV)", .value = SCENIC_MX2_DIGITIZER_VPX_TUNER },
            { .description = "Philips SAA7110", .value = SCENIC_MX2_DIGITIZER_SAA7110 },
            { .description = "" }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_trio64vplus_pci_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "px_trio64vplus_pci",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Cardex",
                .internal_name = "cardex_trio64vplus_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_CARDEX_TRIO64VPLUS,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_CARDEX_TRIO64VPLUS, "" }
            },
            {
                .name          = "Diamond Stealth64 Video 2001",
                .internal_name = "stealth64v_2001_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_DIAMOND_TRIO64V,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_DIAMOND_TRIO64V, "" }
            },
            {
                .name          = "ELSA Winner 1000 Trio/V",
                .internal_name = "elsawin1ktriov_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_ELSAWIN1K_TRIO64V,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_ELSAWIN1K_TRIO64V, "" }
            },
            {
                .name          = "Hercules Terminator 64 Video",
                .internal_name = "terminator_64v_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_HERCULES_TRIO64V,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_HERCULES_TRIO64V, "" }
            },
            {
                .name          = "miroMEDIA TV",
                .internal_name = "miromediatv_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_MIROMEDIA_TV,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_MIROMEDIA_TV, "" }
            },
            {
                .name          = "miroVIDEO 22SD",
                .internal_name = "mirovideo22sd_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_MIRO_TRIO64V,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_MIRO_TRIO64V, "" }
            },
            {
                .name          = "Phoenix",
                .internal_name = "px_trio64vplus_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_PHOENIX_TRIO64VPLUS,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_PHOENIX_TRIO64VPLUS, "" }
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
        .name           = "colorkey",
        .description    = "Video chroma-keying",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name        = "scenic_mx2",
        .description = "S3 Scenic/MX2 MPEG decoder",
        .type        = CONFIG_BINARY,
        .default_int = 0
    },
    {
        .name        = "scenic_mx2_vpx",
        .description = "Scenic/MX2 video digitizer",
        .type        = CONFIG_SELECTION,
        .default_int = 0,
        .selection      = {
            { .description = "None",            .value = SCENIC_MX2_DIGITIZER_NONE },
            { .description = "ITT VPX 3220A",   .value = SCENIC_MX2_DIGITIZER_VPX },
            { .description = "ITT VPX 3220A + TV tuner (Diamond TV)", .value = SCENIC_MX2_DIGITIZER_VPX_TUNER },
            { .description = "Philips SAA7110", .value = SCENIC_MX2_DIGITIZER_SAA7110 },
            { .description = "" }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t s3_trio64v2dx_pci_config[] = {
    {
        .name           = "bios",
        .description    = "Variant",
        .type           = CONFIG_BIOS,
        .default_string = "trio64v2dx_pci",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .bios           = {
            {
                .name          = "Acer Win-Artist PV70",
                .internal_name = "acer_trio64v2dx_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_ACER_TRIO64V2,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_ACER_TRIO64V2, "" }
            },
            {
                .name          = "ASUS PCI-V775V2C",
                .internal_name = "asus_trio64v2dx_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_ASUS_TRIO64V2,
                .size          = 32768,
                .flags         = BIOS_LIMIT_MAX_MEMORY | (2 << 8),
                .files         = { ROM_ASUS_TRIO64V2, "" }
            },
            {
                .name          = "Generic",
                .internal_name = "trio64v2dx_pci",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = S3_TRIO64V2_DX,
                .size          = 32768,
                .flags         = 0,
                .files         = { ROM_TRIO64V2_DX_VBE20, "" }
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
        .name           = "colorkey",
        .description    = "Video chroma-keying",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t s3_86c911_isa_device = {
    .name          = "S3 86c911 ISA",
    .internal_name = "s3_86c911_isa",
    .flags         = DEVICE_ISA16,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_86c911_isa_config
};

const device_t s3_86c924_isa_device = {
    .name          = "S3 86c924 ISA",
    .internal_name = "s3_86c924_isa",
    .flags         = DEVICE_ISA16,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_86c924_isa_config
};

const device_t s3_86c928_isa_device = {
    .name          = "S3 86c928 ISA",
    .internal_name = "s3_86c928_isa",
    .flags         = DEVICE_ISA16,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_86c928_isa_config
};

const device_t pc98_wab_b_device = {
    .name          = "NEC Window Accelerator Board B (PC-9801-85)",
    .internal_name = "pc98_wab_b",
    .flags         = DEVICE_CBUS,
    .local         = S3_PC9801_85,
    .init          = pc98_wab_b_init,
    .close         = pc98_wab_b_close,
    .reset         = pc98_wab_b_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = NULL
};

const device_t pc98_melco_wsn_v2_device = {
    .name          = "MELCO WSN-V2 (S3 Trio64V+, 2 MB)",
    .internal_name = "pc98_melco_wsn_v2",
    .flags         = DEVICE_CBUS,
    .local         = S3_MELCO_WSN_V2,
    .init          = pc98_wsn_v_init,
    .close         = pc98_wsn_v_close,
    .reset         = pc98_wsn_v_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = NULL
};

const device_t pc98_melco_wsn_v4_device = {
    .name          = "MELCO WSN-V4 (S3 Trio64V+, 4 MB)",
    .internal_name = "pc98_melco_wsn_v4",
    .flags         = DEVICE_CBUS,
    .local         = S3_MELCO_WSN_V4,
    .init          = pc98_wsn_v_init,
    .close         = pc98_wsn_v_close,
    .reset         = pc98_wsn_v_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = NULL
};

const device_t s3_pc9821ap2_device = {
    .name          = "NEC PC-9821Ap2 G8PHH S3 daughterboard (86C928)",
    .internal_name = "s3_pc9821ap2",
    .flags         = DEVICE_ONBOARD,
    .local         = S3_PC9821AP2,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw
};

const device_t s3_86c928_vlb_device = {
    .name          = "S3 86c928 VLB",
    .internal_name = "s3_86c928_vlb",
    .flags         = DEVICE_VLB,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_86c928_vlb_config
};

const device_t s3_86c928_pci_device = {
    .name          = "S3 86c928 PCI",
    .internal_name = "s3_86c928_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_86c928_pci_config
};

const device_t s3_86c801_isa_device = {
    .name          = "S3 86c801 ISA",
    .internal_name = "s3_86c801_isa",
    .flags         = DEVICE_ISA16,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_86c801_isa_config
};

const device_t s3_86c805_isa_device = {
    .name          = "S3 86c805 ISA",
    .internal_name = "s3_86c805_isa",
    .flags         = DEVICE_ISA16,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_86c805_isa_config
};

const device_t s3_86c805_vlb_device = {
    .name          = "S3 86c805 VLB",
    .internal_name = "s3_86c805_vlb",
    .flags         = DEVICE_VLB,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_86c805_vlb_config
};

const device_t s3_vision864_vlb_device = {
    .name          = "S3 Vision864 VLB",
    .internal_name = "s3_vision864_vlb",
    .flags         = DEVICE_VLB,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_vision864_vlb_config
};

const device_t s3_vision864_pci_device = {
    .name          = "S3 Vision864 PCI",
    .internal_name = "s3_vision864_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_vision864_pci_config
};

const device_t s3_trio32_vlb_device = {
    .name          = "S3 Trio32 VLB",
    .internal_name = "s3_trio32_vlb",
    .flags         = DEVICE_VLB,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_trio32_vlb_config
};

const device_t s3_trio32_pci_device = {
    .name          = "S3 Trio32 PCI",
    .internal_name = "s3_trio32_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_trio32_pci_config
};

const device_t s3_vision964_vlb_device = {
    .name          = "S3 Vision964 VLB",
    .internal_name = "s3_vision964_vlb",
    .flags         = DEVICE_VLB,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_vision964_vlb_config
};

const device_t s3_vision964_pci_device = {
    .name          = "S3 Vision964 PCI",
    .internal_name = "s3_vision964_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_vision964_pci_config
};

const device_t s3_trio64_vlb_device = {
    .name          = "S3 Trio64 VLB",
    .internal_name = "s3_trio64_vlb",
    .flags         = DEVICE_VLB,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_trio64_vlb_config
};

const device_t s3_trio64_pci_device = {
    .name          = "S3 Trio64 PCI",
    .internal_name = "s3_trio64_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_trio64_pci_config
};

const device_t s3_vision868_pci_device = {
    .name          = "S3 Vision868 PCI",
    .internal_name = "s3_vision868_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_vision868_pci_config
};

const device_t s3_vision968_vlb_device = {
    .name          = "S3 Vision968 VLB",
    .internal_name = "s3_vision968_vlb",
    .flags         = DEVICE_VLB,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_vision968_vlb_config
};

const device_t s3_vision968_pci_device = {
    .name          = "S3 Vision968 PCI",
    .internal_name = "s3_vision968_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_vision968_pci_config
};

const device_t s3_trio64vplus_vlb_device = {
    .name          = "S3 Trio64V+ VLB",
    .internal_name = "s3_trio64vplus_vlb",
    .flags         = DEVICE_VLB,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_trio64vplus_vlb_config
};

const device_t s3_trio64vplus_pci_device = {
    .name          = "S3 Trio64V+ PCI",
    .internal_name = "s3_trio64vplus_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_trio64vplus_pci_config
};

const device_t s3_trio64v2dx_pci_device = {
    .name          = "S3 Trio64V2/DX PCI",
    .internal_name = "s3_trio64v2dx_pci",
    .flags         = DEVICE_PCI,
    .local         = S3_USE_CONFIG_BIOS,
    .init          = s3_init,
    .close         = s3_close,
    .reset         = s3_reset,
    .available     = NULL,
    .speed_changed = s3_speed_changed,
    .force_redraw  = s3_force_redraw,
    .config        = s3_trio64v2dx_pci_config
};
