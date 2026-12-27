/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the video controller module.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2019 Miran Grca.
 *          Copyright 2017-2019 Fred N. van Kempen.
 */
#ifndef EMU_VIDEO_H
#define EMU_VIDEO_H

#ifdef __cplusplus
#    include <atomic>
using atomic_bool = std::atomic_bool;
using atomic_int  = std::atomic_int;
#else
#    include <stdatomic.h>
#endif

#define makecol(r, g, b)   ((b) | ((g) << 8) | ((r) << 16) | 0xff000000)
#define makecol32(r, g, b) ((b) | ((g) << 8) | ((r) << 16) | 0xff000000)
#define getcolr(color) (((color) >> 16) & 0xFF)
#define getcolg(color) (((color) >> 8) & 0xFF)
#define getcolb(color) ((color) & 0xFF)

#ifdef __cplusplus
extern "C" {
#endif

enum {
    VID_NONE = 0,
    VID_INTERNAL,
    VID_EXTERNAL
};

enum {
    FULLSCR_SCALE_FULL = 0,
    FULLSCR_SCALE_43,
    FULLSCR_SCALE_KEEPRATIO,
    FULLSCR_SCALE_INT,
    FULLSCR_SCALE_INT43,
    FULLSCR_SCALE_CENTER,
    FULLSCR_SCALE_CENTER43,
    FULLSCR_SCALE_INT43_VERT
};

enum {
    VIDEO_ISA = 0,
    VIDEO_MCA,
    VIDEO_BUS,
    VIDEO_PCI,
    VIDEO_AGP
};

typedef enum video_font_format_e
{
    FONT_FORMAT_MDA = 0,
    FONT_FORMAT_PC200 = 1,
    FONT_FORMAT_CGA = 2,
    FONT_FORMAT_WY700 = 3,
    FONT_FORMAT_MDSI_GENIUS = 4,
    FONT_FORMAT_TOSHIBA_3100E = 5,
    FONT_FORMAT_KSC6501 = 6,
    FONT_FORMAT_SIGMA = 7,
    FONT_FORMAT_PC1512_T1000 = 8,
    FONT_FORMAT_IM1024 = 9,
    FONT_FORMAT_PRAVETZ = 10,
    FONT_FORMAT_IM1024_8X12 = 11,
} video_font_format;

#define VIDEO_FLAG_TYPE_CGA     0
#define VIDEO_FLAG_TYPE_MDA     1
#define VIDEO_FLAG_TYPE_SEC     2
#define VIDEO_FLAG_TYPE_DA2     3
#define VIDEO_FLAG_TYPE_XGA     4
#define VIDEO_FLAG_TYPE_8514    5
#define VIDEO_FLAG_TYPE_NONE    6
#define VIDEO_FLAG_TYPE_SPECIAL 7

#define FONT_IBM_MDA_437_PATH        "roms/video/mda/mda.rom"
#define FONT_IBM_MDA_437_NORDIC_PATH "roms/video/mda/4733197.bin"
#define FONT_KAM_PATH                "roms/video/mda/kam.bin"
#define FONT_KAMCL16_PATH            "roms/video/mda/kamcl16.bin"
#define FONT_TULIP_DGA_PATH          "roms/video/mda/tulip-dga-bios.bin"

typedef unsigned (*video_wait_states_cb_t)(uint32_t address,
                                           int write,
                                           unsigned size,
                                           uint64_t cpu_cycle,
                                           void *priv);

typedef struct video_timings_t {
    int type;
    int write_b;
    int write_w;
    int write_l;
    int read_b;
    int read_w;
    int read_l;
    video_wait_states_cb_t wait_states;
    void                  *wait_states_priv;
    /* Optional: when non-zero, the six charges above are in 1/clock_div bus clocks (PCI and AGP cards), for
       devices whose measured cost is not a whole number of clocks. Zero keeps whole clocks. */
    int                    clock_div;
} video_timings_t;

/* Bus access costs of a video card, in CPU cycles. Each card that charges
   them keeps its own copy: they belong to the card and its bus, not to the
   monitors it drives. Read them through video_timing_get(), which follows
   CPU and bus speed changes. */
typedef struct video_timing_t {
    const video_timings_t *desc;
    uint32_t               generation;
    int                    read_b;
    int                    read_w;
    int                    read_l;
    int                    write_b;
    int                    write_w;
    int                    write_l;
} video_timing_t;

// All bitmaps (including buffer32 and target_buffer) follow the 0xXXRRGGBB format, DWORD-wise.
typedef struct bitmap_t {
    int       w;
    int       h;
    uint32_t *dat;
    uint32_t *line[2112];
} bitmap_t;

typedef struct rgb_t {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} rgb_t;

typedef struct dbcs_font_t {
    uint8_t chr[32];
} dbcs_font_t;

struct blit_data_struct;

typedef struct monitor_t {
    /* What the display is called, set by the device driving it; empty for none. */
    char                     name[512];
    /* What the display's window settings are kept under, set by the device
       driving it; empty to keep them under the display's number. */
    char                     settings_name[64];
    unsigned                 flags;
    void                    *ui_data;
    int                      mon_xsize;
    int                      mon_ysize;
    int                      mon_scrnsz_x;
    int                      mon_scrnsz_y;
    int                      mon_efscrnsz_y;
    int                      mon_unscaled_size_x;
    int                      mon_unscaled_size_y;
    int                      mon_device_aspect_x;
    int                      mon_device_aspect_y;
    double                   mon_res_x;
    double                   mon_res_y;
    /* Size of the picture on the host screen, set by the renderer; scales the mouse movement. */
    double                   mon_picture_x;
    double                   mon_picture_y;
    int                      mon_bpp;
    bitmap_t                *target_buffer;
    int                      mon_overscan_x;
    int                      mon_overscan_y;
    int                      mon_force_resize;
    int                      mon_fullchange;
    int                      mon_changeframecount;
    int                      mon_renderedframes;
    atomic_int               mon_actualrenderedframes;
    atomic_int               mon_screenshots;
    atomic_int               mon_screenshots_clipboard;
    atomic_int               mon_screenshots_raw;
    atomic_int               mon_screenshots_raw_clipboard;
    uint32_t                *mon_pal_lookup;
    int                     *mon_cga_palette;
    int                      mon_pal_lookup_static;  /* Whether it should not be freed by the API. */
    int                      mon_cga_palette_static; /* Whether it should not be freed by the API. */
    int                      mon_vid_type;
    atomic_bool              mon_interlace;
    atomic_bool              mon_composite;
    atomic_bool              mon_dpms;
    /* Set by the device when a refresh rate means nothing for its display. */
    atomic_bool              mon_hide_refresh_rate;
    struct blit_data_struct *mon_blit_data_ptr;
} monitor_t;

typedef struct monitor_settings_t {
    int mon_window_x; /* (C) window size and position info. */
    int mon_window_y;
    int mon_window_w;
    int mon_window_h;
    int mon_window_maximized;
    int mon_window_hidden; /* (C) window not shown, even with show_second_monitors set. */
} monitor_settings_t;

enum {
    VIDEO_MONITOR_INPUT = 1 << 0,
    VIDEO_MONITOR_SCREENSHOT = 1 << 1,
    VIDEO_MONITOR_VIDEO = VIDEO_MONITOR_INPUT | VIDEO_MONITOR_SCREENSHOT
};

extern monitor_t *video_primary_monitor;
/* Capture this pointer during initialization. Its value can change when another card is added. */
extern monitor_t *video_monitor_pending;

extern int video_monitor_id(const monitor_t *monitor);
extern int video_get_last_blit_monitor(const monitor_t *monitor, int *x, int *y, int *w, int *h);
extern monitor_t *video_monitor_by_id(int id);
extern void video_monitor_for_each(void (*callback)(monitor_t *monitor, void *priv), void *priv);
extern monitor_settings_t monitor_primary_settings;
extern monitor_settings_t *config_get_monitor_settings(int id);
/* Settings kept under a name instead of a display number. */
extern monitor_settings_t *config_get_monitor_settings_by_name(const char *name);
/* The settings of the display: under its settings name if it has one,
   otherwise under its number. */
extern monitor_settings_t *video_monitor_settings(const monitor_t *monitor);
extern int                show_second_monitors;
extern int                video_fullscreen_scale_maximized;

typedef rgb_t PALETTE[256];

#if 0
extern int changeframecount;
#endif

#if 0
extern bitmap_t *buffer32;
#endif

#define CGAPAL_CGA_START    16            // Where the 16-color cga text/composite starts


extern PALETTE      cgapal;
extern PALETTE      cgapal_mono[6];
#if 0
extern uint32_t     pal_lookup[256];
#endif
extern int          video_fullscreen;
extern int          video_fullscreen_scale;
extern uint8_t      fontdat[2048][8];      /* IBM CGA font */
extern uint8_t      fontdatm[2048][16];    /* IBM MDA font */
extern uint8_t      fontdatw[512][32];     /* Wyse700 font */
extern uint8_t      fontdat8x12[256][16];  /* MDSI Genius font */
extern uint8_t      fontdat12x18[256][36]; /* IM1024 12x18 font */
extern uint8_t      fontdat8x12im1024[256][12]; /* IM1024 8x12 font */
extern dbcs_font_t *fontdatksc5601;        /* Korean KSC-5601 font */
extern dbcs_font_t *fontdatksc5601_user;   /* Korean KSC-5601 user defined font */
extern uint32_t    *video_6to8;
extern uint32_t    *video_8togs;
extern uint32_t    *video_8to32;
extern uint32_t    *video_15to32;
extern uint32_t    *video_16to32;
extern int          enable_overscan;
extern int          force_43;
extern int          force_device_aspect;
extern int          vid_resize;
extern int          herc_blend;
extern int          vid_cga_contrast;
extern int          video_grayscale;
extern int          video_graytype;

extern double cpuclock;
extern int    emu_fps;
extern int    frames;
extern int    readflash;
extern int    ibm8514_active;
extern int    xga_active;

/* Function handler pointers. */
extern void (*video_recalctimings)(void);
extern void video_screenshot_monitor(uint32_t *buf, int start_x, int start_y, int row_len, monitor_t *monitor);

#ifdef _WIN32
extern void * (__cdecl *video_copy)(void *_Dst, const void *_Src, size_t _Size);
extern void *__cdecl video_transform_copy(void *_Dst, const void *_Src, size_t _Size);
#else
extern void *(*video_copy)(void *__restrict _Dst, const void *__restrict _Src, size_t _Size);
extern void *video_transform_copy(void *__restrict _Dst, const void *__restrict _Src, size_t _Size);
#endif

/* Table functions. */
extern int video_card_available(int card);
#ifdef EMU_DEVICE_H
extern const device_t *video_card_getdevice(int card);
#endif
extern int         video_card_has_config(int card);
extern const char *video_get_internal_name(int card);
extern int         video_get_video_from_internal_name(char *s);
#ifdef EMU_DEVICE_H
extern const device_t *video_get_video_from_old_internal_name(char *s);
#endif
extern int         video_is_mda(void);
extern int         video_is_cga(void);
extern int         video_card_get_flags(int card);
extern int         video_get_primary_flags(int m, int card);
extern int         video_card_can_select(int m, const int *cards, int slot, int card);
/* Query the active video implementation before a memory transfer so
 * pin-level CPU cores can model READY without hardcoding a card. */
extern unsigned    video_get_wait_states(uint32_t address, int write,
                                         unsigned size, uint64_t cpu_cycle);
/* Tell the video core what a card is. type is the kind of display the card
   presents on monitor; desc is the card's bus timing. timing, if the card
   charges its accesses, receives the card's own cycle costs. A card driving
   the primary monitor also provides the bus wait-state model for the CPU. */
extern void        video_inform_card(video_timing_t *timing, const video_timings_t *desc,
                                     int type, monitor_t *monitor);
extern int         video_get_type_monitor(monitor_t *monitor);
extern const video_timings_t *video_get_primary_timings(void);
extern void        video_timing_set(video_timing_t *timing, const video_timings_t *desc);
extern void        video_timing_update(video_timing_t *timing);
extern uint32_t    video_timing_generation;

/* The costs are a cache of the card's descriptor: refreshing them does not
   change the card, so a card seen through a const pointer can read them. */
static inline const video_timing_t *
video_timing_get(const video_timing_t *timing)
{
    if (timing->generation != video_timing_generation)
        video_timing_update((video_timing_t *) timing);
    return timing;
}

extern void video_setblit(void (*blit)(int, int, int, int, monitor_t *));
extern void video_blend_monitor(int x, int y, monitor_t *monitor);
extern void video_process_8_monitor(int x, int y, monitor_t *monitor);
extern void video_blit_memtoscreen_monitor(int x, int y, int w, int h, monitor_t *monitor);
extern void video_reblit_monitor(monitor_t *monitor);
extern void video_blit_complete_monitor(monitor_t *monitor);
extern void video_wait_for_blit_monitor(monitor_t *monitor);
extern void video_wait_for_buffer_monitor(monitor_t *monitor);
/* Asynchronous producers must finish writing before this monitor's bitmap is freed. */
extern void video_set_target_release_monitor(monitor_t *monitor, void (*release)(void *), void *opaque);

extern int video_6845_get_hsync_delay(const uint8_t *crtc, int hsync_width);

extern bitmap_t *create_bitmap(int w, int h);
extern void      destroy_bitmap(bitmap_t *b);
extern void      cgapal_rebuild_monitor(monitor_t *monitor);
extern void      hline(bitmap_t *b, int x1, int y, int x2, uint32_t col);
extern void      updatewindowsize(int x, int y);

/* Devices own the instances they create and close them after their last blit.
   Pass 0 for a display with no guest input or screenshot participation. */
extern monitor_t *video_monitor_create(unsigned flags);
/* The same, keeping the display's window settings under settings_name, so
   they follow the display whatever number it gets. The UI reads them as the
   display is created, so the name cannot change later. It must not start
   with '#' nor hold ']'. */
extern monitor_t *video_monitor_create_named(unsigned flags, const char *settings_name);
extern void       video_monitor_close(monitor_t *monitor);
extern void       video_monitor_close_secondary(void);
/* For a display without a meaningful refresh rate, such as a character LCD:
   the UI then leaves the rate out. Reset when the monitor changes hands. */
extern void       video_monitor_hide_refresh_rate(monitor_t *monitor, int hide);
/* Name the display. The core names a card's monitor after the card before
   the card starts, so a device only needs this to name it otherwise. */
extern void       video_monitor_set_name(monitor_t *monitor, const char *name);
extern void    video_init(void);
extern void    video_close(void);
extern void    video_reset_close(void);
extern void    video_lightpen_set_callbacks(void* priv, void (*lightpen_hsync)(void*), void (*lightpen_vsync)(void*), void (*lightpen_trigger_strobe)(void* priv, int x, int y, int x_offset_from_hsync, int firstline, double pix_clock, monitor_t *monitor));
extern void    video_lightpen_hsync(monitor_t *monitor);
extern void    video_lightpen_vsync(monitor_t *monitor);
extern void    video_lightpen_check_trigger_strobe(int x_offset, int y, int x_offset_from_hsync, int firstline, double pix_clock, monitor_t *monitor);
extern void    video_pre_reset(int card);
extern void    video_reset(int card);
extern void    video_post_reset(void);
extern void    video_voodoo_init(void);
extern void    video_set_override_handler(void *priv, void (*set_override)(void *priv, int val));
extern int     video_set_override(int val);
extern uint8_t video_force_resize_get_monitor(monitor_t *monitor);
extern void    video_force_resize_set_monitor(uint8_t res, monitor_t *monitor);
extern void    video_update_timing(void);

#define LOAD_FONT_NO_OFFSET       0
extern void     video_load_font(char *fn, int format, int offset);
extern uint32_t video_color_transform(uint32_t color);

extern void     video_clamp_vram(uint64_t bios_flags, int *vram);
extern void     video_clamp_vram_2(uint64_t bios_flags, int *vram);

#define video_get_type()                      video_get_type_monitor(video_primary_monitor)

#ifdef __cplusplus
}
#endif

#ifdef EMU_DEVICE_H
/* IBM XGA and XGA-2 */
extern void xga_device_add(void);

/* IBM 8514/A and clones */
extern void ibm8514_device_add(void);
extern const device_t mach8_vga_isa_device;
extern const device_t mach32_isa_device;
extern const device_t mach32_vlb_device;
extern const device_t mach32_eisa_device;
extern const device_t mach32_mca_device;
extern const device_t mach32_pci_device;
extern const device_t mach32_onboard_pci_device;

/* IBM PS/55 Display Adapter */
extern void da2_device_add(void);

/* IBM PS/2 Plasma Display Adapter */
extern const device_t ibm_plasma_vga_device;

/* ATi Mach64 */
extern const device_t mach64gx_isa_device;
extern const device_t mach64gx_vlb_device;
extern const device_t mach64gx_vlb_onboard_device;
extern const device_t mach64gx_xpression_vlb_device;
extern const device_t mach64gx_pci_device;
extern const device_t mach64gx_pci_onboard_device;
extern const device_t mach64ct_device;
extern const device_t mach64ct_onboard_device;
extern const device_t mach64vt_device;
extern const device_t mach64vt2_device;
extern const device_t mach64gt_device;
extern const device_t mach64gt_onboard_device;
extern const device_t mach64rage2_device;
extern const device_t mach64rage2_onboard_device;
extern const device_t mach64gtb_device;
extern const device_t mach64gtb_onboard_device;
extern const device_t mach64gtc_device;
extern const device_t mach64gtc_agp_device;
extern const device_t mach64gtc_agp_onboard_device;
extern const device_t mach64ragepro_device;
extern const device_t mach64ragepro_pci_device;
extern const device_t mach64ragexl_pci_device;
extern const device_t mach64ragelt_agp_device;
extern const device_t mach64ragepro_onboard_device;
extern const device_t mach64ragepro_v70ma_device;
extern const device_t mach64ragepro_gd_onboard_device;
extern const device_t mach64vt3_onboard_device;
extern const device_t ati_rage128_pro_device;
extern const device_t ati_xpert128_pci_device;
extern const device_t ati_aiw128_pci_device;
extern const device_t ati_rage128_maxx_device;

/* ATi 18800 */
extern const device_t ati18800_wonder_device;
extern const device_t ati18800_vga88_device;
extern const device_t ati18800_device;

/* ATi 28800 */
extern const device_t ati28800_5_device;
extern const device_t ati28800_wonder1024d_xl_plus_device;
extern const device_t ati28800k_device;
extern const device_t ati28800k_spc4620p_device;
extern const device_t ati28800k_spc6033p_device;
extern const device_t ati28800_wonderxl24_device;

/* Bochs */
extern const device_t bochs_svga_device;

/* Chips & Technologies */
extern const device_t chips_69000_device;
extern const device_t chips_69000_onboard_device;
extern const device_t chips_82c450_device;
extern const device_t chips_82c451_device;
extern const device_t chips_82c452_device;
extern const device_t chips_82c451_pc5086_device;
extern const device_t chips_82c452_pc5286_device;

/* Cirrus Logic GD54xx */
extern const device_t gd5401_isa_device;
extern const device_t gd5401_onboard_device;
extern const device_t gd5402_isa_device;
extern const device_t gd5402_onboard_device;
extern const device_t gd5402_onboard_commodore_device;
extern const device_t gd5420_isa_device;
extern const device_t gd5420_onboard_device;
extern const device_t gd5422_isa_device;
extern const device_t gd5424_vlb_device;
extern const device_t gd5424_onboard_device;
extern const device_t gd5426_isa_device;
extern const device_t gd5426_vlb_device;
extern const device_t gd5426_mca_device;
extern const device_t gd5426_onboard_isa_device;
extern const device_t gd5426_onboard_device;
extern const device_t gd5428_isa_device;
extern const device_t gd5428_vlb_device;
extern const device_t gd5428_vlb_onboard_device;
extern const device_t gd5428_vlb_onboard_pb450_device;
extern const device_t gd5428_vlb_onboard_tandy_device;
extern const device_t gd5428_mca_jp_device;
extern const device_t gd5428_mca_us_device;
extern const device_t gd5428_onboard_device;
extern const device_t gd5428_onboard_vlb_device;
extern const device_t gd5429_isa_device;
extern const device_t gd5429_vlb_device;
extern const device_t gd5430_vlb_device;
extern const device_t gd5430_onboard_vlb_device;
extern const device_t gd5430_pci_device;
extern const device_t gd5430_onboard_pci_device;
extern const device_t gd5434_isa_device;
extern const device_t gd5434_onboard_pci_device;
extern const device_t gd5434_vlb_device;
extern const device_t gd5434_pci_device;
extern const device_t gd5436_pci_device;
extern const device_t gd5436_onboard_pci_device;
extern const device_t gd5436_onboard_pci_ics_device;
extern const device_t gd5440_pci_device;
extern const device_t gd5440_onboard_pci_device;
enum {
    CL_CAPTURE_NONE,
    CL_CAPTURE_VPX3225D,
    CL_CAPTURE_PX4072,
    CL_CAPTURE_DIRECT
};

extern const device_t gd5446_pci_device;
extern const device_t gd5480_pci_device;

/* IBM CGA */
extern const device_t cga_device;

/* IBM 3270 PC Display Adapter */
extern const device_t ibm3270pc_vid_device;

/* Pravetz CGA */
extern const device_t cga_pravetz_device;

/* Compaq CGA */
extern const device_t compaq_cga_device;
extern const device_t compaq_cga_2_device;
extern const device_t compaq_plasma_device;

/* Compaq QVision */
extern const device_t compaq_qvision_1024e_device;
extern const device_t compaq_qvision_1024i_device;

/* Olivetti OGC */
extern const device_t ogc_device;
extern const device_t ogc_m24_device;

/* Chips & Technologies 82C425 */
extern const device_t f82c425_video_device;

/* NCR NGA */
extern const device_t nga_device;

/* Tseng ET3000AX */
extern const device_t et3000_isa_device;

/* Tseng ET4000AX */
extern const device_t et4000_isa_device;
extern const device_t et4000_mca_device;

/* Tseng ET4000-W32x */
extern const device_t et4000w32_isa_device;
extern const device_t et4000w32_vlb_device;
extern const device_t et4000w32_onboard_device;
extern const device_t et4000w32i_isa_device;
extern const device_t et4000w32i_vlb_device;
extern const device_t et4000w32p_vlb_device;
extern const device_t et4000w32p_pci_device;

/* MDSI Genius VHR */
extern const device_t genius_device;

/* Hercules */
extern const device_t hercules_device;
extern const device_t herculesplus_device;
extern const device_t incolor_device;
extern const device_t gb1024_device;

/* Headland GC-2xx/HT-2xx */
extern const device_t g2_gc205_device;
extern const device_t v7_vga_1024i_device;
extern const device_t v7_vram_2_ergo_device;
extern const device_t radius_svga_multiview_mca_device;
extern const device_t ht216_standalone_device;
extern const device_t ht216_32_pb410a_device;
extern const device_t ht216_32_standalone_device;

/* Professional Graphics Controller */
extern const device_t im1024_device;
extern const device_t pgc_device;

/* Matrox MGA */
extern const device_t millennium_device;
extern const device_t mga_impression_plus_isa_device;
extern const device_t mga_impression_plus_vlb_device;
extern const device_t mga_impression_plus_pci_device;
extern const device_t mystique_device;
extern const device_t mystique_220_device;
extern const device_t millennium_ii_device;
extern const device_t millennium_ii_agp_device;
#ifdef USE_G100
extern const device_t productiva_g100_device;
#endif /* USE_G100 */

/* JEGA */
extern const device_t if386jega_device;

/* NeoMagic */
extern const device_t neomagic_nm2093_device;
extern const device_t neomagic_nm2093_onboard_device;

/* Oak OTI-0x7 */
extern const device_t oti037c_device;
extern const device_t oti037_pbl300sx_device;
extern const device_t oti067_device;
extern const device_t oti067_acer386_device;
extern const device_t oti067_ama932j_device;
extern const device_t oti077_acer100t_device;
extern const device_t oti077_pb400_device;
extern const device_t oti077_pcs44c_device;
extern const device_t oti077_device;

/* Paradise/WD (S)VGA */
extern const device_t paradise_pvga1a_pc2086_device;
extern const device_t paradise_pvga1a_pc3086_device;
extern const device_t paradise_pvga1a_ncr3302_device;
extern const device_t paradise_pvga1a_device;
extern const device_t paradise_wd90c11_megapc_device;
extern const device_t paradise_wd90c11_device;
extern const device_t paradise_wd90c20_5535s_device;
extern void           paradise_wd90c20_vga_disable(void *priv, uint16_t port);
extern void           paradise_wd90c20_vga_enable(void *priv, uint16_t port);
extern const device_t paradise_wd90c30_device;
extern const device_t paradise_wd90c31_device;
extern const device_t paradise_wd90c31_onboard_device;
extern const device_t paradise_wd90c33_device;
extern const device_t paradise_wd90c33_vlb_device;
extern const device_t paradise_wd90c33_onboard_device;

/* Quadram Quadcolor I / I + II */
extern const device_t quadcolor_device;

/* Realtek (S)VGA */
extern const device_t realtek_rtg3105_device;
extern const device_t realtek_rtg3106_device;

/* S3 9XX/8XX/Vision/Trio */
/* On-board */
extern const device_t s3_86c805_onboard_vlb_device;
extern const device_t s3_trio32_onboard_vlb_device;
extern const device_t s3_trio32_onboard_pci_device;
extern const device_t s3_trio64_onboard_pci_device;
extern const device_t s3_trio64vplus_onboard_pci_device;
extern const device_t s3_trio64v2dx_onboard_pci_device;
/* External */
extern const device_t s3_86c911_isa_device;
extern const device_t s3_86c924_isa_device;
extern const device_t s3_86c928_isa_device;
extern const device_t s3_86c928_vlb_device;
extern const device_t s3_86c928_pci_device;
extern const device_t s3_86c801_isa_device;
extern const device_t s3_86c805_isa_device;
extern const device_t s3_86c805_vlb_device;
extern const device_t s3_vision864_vlb_device;
extern const device_t s3_vision864_pci_device;
extern const device_t s3_trio32_vlb_device;
extern const device_t s3_trio32_pci_device;
extern const device_t s3_vision964_vlb_device;
extern const device_t s3_vision964_pci_device;
extern const device_t s3_trio64_vlb_device;
extern const device_t s3_trio64_pci_device;
extern const device_t s3_vision868_pci_device;
extern const device_t s3_vision968_vlb_device;
extern const device_t s3_vision968_pci_device;
extern const device_t s3_trio64vplus_vlb_device;
extern const device_t s3_trio64vplus_pci_device;
extern const device_t s3_trio64v2dx_pci_device;

/* S3 ViRGE */
extern const device_t s3_virge_pci_device;
extern const device_t s3_virge_325_onboard_pci_device;
extern const device_t s3_virge_vx_pci_device;
extern const device_t s3_virge_dx_pci_device;
extern const device_t s3_virge_375_onboard_pci_device;
extern const device_t s3_virge_gx_pci_device;
extern const device_t s3_virge_gx2_pci_device;
extern const device_t s3_virge_gx2_agp_device;

/* S3 Savage4 */
extern const device_t s3_savage4_pci_device;
extern const device_t s3_savage4_agp_device;
extern const device_t s3_trio3d2x_pci_device;
extern const device_t s3_trio3d2x_agp_device;

/* Sigma Color 400 */
extern const device_t sigma_device;

/* SiS */
extern const device_t sis6306_onboard_device;

/* Trident TGUI 94x0 */
extern const device_t tgui9400cxi_device;
extern const device_t tgui9440_vlb_device;
extern const device_t tgui9440_pci_device;
extern const device_t tgui9440_onboard_pci_device;
extern const device_t tgui9660_pci_device;
extern const device_t tgui9660_onboard_pci_device;
extern const device_t tgui9680_pci_device;

/* Weitek Power 9100 */
extern const device_t p9100_viper_se_vlb_device; /* Not yet ready */
extern const device_t p9100_viper_se_pci_device;
extern const device_t p9100_papilio_pci_device;

/* Number Nine Ticket to Ride */
extern const device_t number9_revolution3d_pci_device;

/* IBM PS/1 (S)VGA */
extern const device_t ibm_ps1_2121_device;

/* Trident TVGA 8900 */
extern const device_t tvga8900_device;
extern const device_t tvga8900d_onboard_device;
extern const device_t tvga9000b_device;

/* IBM VGA */
extern const device_t vga_device;
extern const device_t ps1vga_device;
extern const device_t ps1vga_mca_device;

/* 3DFX Voodoo Graphics */
extern const device_t voodoo_device;
extern const device_t voodoo_banshee_pci_device;
extern const device_t voodoo_banshee_agp_device;
extern const device_t voodoo_3_1000_device;
extern const device_t voodoo_3_1000_agp_device;
extern const device_t voodoo_3_2000_device;
extern const device_t voodoo_3_2000_agp_device;
extern const device_t voodoo_3_2000_agp_onboard_8m_device;
extern const device_t voodoo_3_3000_device;
extern const device_t voodoo_3_3000_agp_device;
extern const device_t voodoo_3_3500_agp_device;
extern const device_t velocity_100_agp_device;
extern const device_t velocity_200_agp_device;

/* PowerVR PCX1/PCX2 */
extern const device_t powervr_pcx_device;

/* Wyse 700 */
extern const device_t wy700_device;

/* Yamaha V6355 */
extern const device_t v6355d_device;

/* Tandy */
extern const device_t tandy_1000_video_device;
extern const device_t tandy_1000hx_video_device;
extern const device_t tandy_1000sl_video_device;

/* Hitachi HD44780 character LCD */
extern const device_t hd44780_device;
extern const device_t hd44780_cobalt3k_device;
/* The board's own LCD bus, for an HD44780 whose port is set to it: 'e' has a
   bit for each E line a cycle drives, bit 0 for E0. */
extern uint8_t hd44780_bus_read(uint8_t e, int rs);
extern void    hd44780_bus_write(uint8_t e, int rs, uint8_t val);
enum {
    HD44780_COLOR_GREEN = 0,
    HD44780_COLOR_BLUE,
    HD44780_COLOR_NONE,
    HD44780_COLOR_MAX
};

#endif

#endif /*EMU_VIDEO_H*/
