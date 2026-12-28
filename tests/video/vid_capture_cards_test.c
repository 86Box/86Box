/* SPDX-License-Identifier: GPL-2.0-or-later
 * Register-level capture tests for Voodoo3 3500 TV, Cirrus GD5446, and Cirrus GD5480:
 * - I2C probe of VPX3225D (JEDEC/part ID) and MSP 3405D (version/product code)
 * - Philips RF tuner programming and capture for the NTSC and PAL 3500 TV
 * - Signal lock and field parity
 * - Deterministic UYVY pattern capture into VRAM (stride, clipping, decimation,
 *   byte order, buffer rotation, completion status/IRQ, overlay address update)
 * - GD5446 CR25 (0x22/0x23), CR27 (0xb8), SR0F/SR17
 * - GD5480 CR27 (0xbc), independent CB1/CB2/CB3, dword offset, vflip, CR6E, CR62
 */
#undef NDEBUG
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Test-time hooks: capture tests include the device C files directly, just like
 * vid_ati_mach64_display_test.c and vid_voodoo_lod_log2_test.c. */
#include <86box/86box.h>
#include "cpu.h"
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/io.h>
#include <86box/mca.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/pic.h>
#include <86box/rom.h>
#include <86box/sound.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/plat.h>
#include <86box/thread.h>
#include <86box/video.h>
#include <86box/i2c.h>
#include <86box/vid_ddc.h>
#include <86box/vid_xga.h>
#include <86box/vid_svga.h>
#include <86box/vid_svga_render.h>
#include <86box/vid_voodoo_common.h>
#include <86box/vid_voodoo_display.h>
#include <86box/vid_voodoo_fb.h>
#include <86box/vid_voodoo_fifo.h>
#include <86box/vid_voodoo_regs.h>
#include <86box/vid_voodoo_render.h>
#include <86box/vid_voodoo_texture.h>
#include <86box/vid_video_input.h>
#include <86box/vid_vpx3225d.h>
#include <86box/vid_msp3405d.h>
#include <86box/fm_radio.h>
#include <86box/tv_station.h>
#include <86box/vid_s3_scenic_mx2.h>
#include <86box/vid_saa7110.h>

/* ---- Global stubs ---- */
int       dopause = 0;
uint64_t  tsc = 0, TIMER_USEC = 1000;
static monitor_t test_monitor;
monitor_t *video_monitor_pending = &test_monitor;
int       machines_count = 0, cpu_effective = 0, cpus_in_group = 0;
int      romspresent[256] = { 0 };
int      pci_switch = 0;
uint32_t svga_color_key = 0;

FILE *plat_fopen(const char *path, const char *mode) { return fopen(path, mode); }

void pclog(const char *fmt, ...) { (void) fmt; }
void fatal(const char *fmt, ...) { (void) fmt; abort(); }

/* Stubs for 86Box subsystems */
static int g_cfg_memory   = 4;
static int g_cfg_revision = 0x23;
static int g_cfg_vpx      = 1;
static int g_cfg_video_decoder;
static char g_cfg_bios[64] = "voodoo3_3500_agp_ntsc";

int   device_get_config_int(const char *name)
{
    if (strcmp(name, "memory") == 0) return g_cfg_memory;
    if (strcmp(name, "revision") == 0) return g_cfg_revision;
    if (strcmp(name, "vpx_capture") == 0) return g_cfg_vpx;
    if (strcmp(name, "video_decoder") == 0) return g_cfg_video_decoder;
    if (strcmp(name, "framebuffer_memory") == 0) return 16;
    if (strcmp(name, "bilinear") == 0) return 1;
    if (strcmp(name, "dither") == 0) return 1;
    if (strcmp(name, "render_threads") == 0) return 1;
    return 0;
}
const char *device_get_config_bios(const char *name) { (void) name; return g_cfg_bios; }
const char *device_get_bios_file(const device_t *d, const char *n, unsigned int i) { (void) d; (void) n; (void) i; return NULL; }
extern const device_t gd5446_pci_device;
extern const device_t gd5480_pci_device;
uint32_t    device_get_bios_local(const device_t *d, const char *n)
{
    if (d == &gd5446_pci_device) return 0xb8; /* CIRRUS_ID_CLGD5446 */
    if (d == &gd5480_pci_device) return 0xbc; /* CIRRUS_ID_CLGD5480 */
    if (n && strcmp(n, "compaq_voodoo3_3500_agp") == 0) return 6; /* TYPE_V3_3500_COMPAQ */
    if (n && strcmp(n, "voodoo3_3500_si_agp") == 0) return 7;     /* TYPE_V3_3500_SI */
    return 5;                                                      /* TYPE_V3_3500 */
}
void device_set_context(device_context_t *ctx, const device_t *d, int inst) { memset(ctx, 0, sizeof(*ctx)); (void) d; (void) inst; }
int  device_available(const device_t *d) { return d != NULL; }
const device_t *machine_get_vid_device(int id) { (void) id; return NULL; }
const device_t *video_card_getdevice(int c) { (void) c; return NULL; }
ini_t         config_get_ini(void) { return NULL; }
ini_section_t ini_find_section(ini_t i, const char *h) { (void) i; (void) h; return NULL; }
ini_section_t ini_find_or_create_section(ini_t i, const char *h) { (void) i; (void) h; return NULL; }
char         *ini_section_get_string(ini_section_t s, const char *n, char *def) { (void) s; (void) n; return def; }
int           ini_section_get_int(ini_section_t s, const char *n, int def) { (void) s; (void) n; return def; }
void          ini_section_set_string(ini_section_t s, const char *n, const char *v) { (void) s; (void) n; (void) v; }
void          ini_section_set_int(ini_section_t s, const char *n, int v) { (void) s; (void) n; (void) v; }
void          ini_section_delete_var(ini_section_t s, const char *n) { (void) s; (void) n; }
void          ini_delete_section_if_empty(ini_t i, ini_section_t s) { (void) i; (void) s; }

int  rom_init(rom_t *r, const char *fn, uint32_t addr, int sz, int mask, int off, uint32_t flags)
{
    (void) fn; (void) addr; (void) mask; (void) off; (void) flags;
    r->rom = calloc(1, (size_t) sz);
    return 0;
}
int  rom_init_interleaved(rom_t *r, const char *a, const char *b, uint32_t addr, int sz, int mask, int off, uint32_t flags) { (void) r; (void) a; (void) b; (void) addr; (void) sz; (void) mask; (void) off; (void) flags; return 0; }
int  rom_present(const char *fn) { (void) fn; return 1; }

void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; }
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; }

void mem_mapping_add(mem_mapping_t *m, uint32_t b, uint32_t s, uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *), uint32_t (*rl)(uint32_t, void *), void (*wb)(uint32_t, uint8_t, void *), void (*ww)(uint32_t, uint16_t, void *), void (*wl)(uint32_t, uint32_t, void *), uint8_t *exec, uint32_t fl, void *priv)
{ memset(m, 0, sizeof(*m)); (void) b; (void) s; (void) rb; (void) rw; (void) rl; (void) wb; (void) ww; (void) wl; (void) exec; (void) fl; (void) priv; }
void mem_mapping_set_handler(mem_mapping_t *m, uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *), uint32_t (*rl)(uint32_t, void *), void (*wb)(uint32_t, uint8_t, void *), void (*ww)(uint32_t, uint16_t, void *), void (*wl)(uint32_t, uint32_t, void *))
{ (void) m; (void) rb; (void) rw; (void) rl; (void) wb; (void) ww; (void) wl; }
void mem_mapping_set_addr(mem_mapping_t *m, uint32_t b, uint32_t s) { (void) m; (void) b; (void) s; }
void mem_mapping_disable(mem_mapping_t *m) { (void) m; }
void mem_mapping_enable(mem_mapping_t *m) { (void) m; }
void mem_mapping_set_base_ignore(mem_mapping_t *m, uint32_t b) { (void) m; (void) b; }
void mem_debug_add(uint8_t (*rb)(uint32_t, void *), void (*wb)(uint32_t, uint8_t, void *), mem_debug_ptr_t dp) { (void) rb; (void) wb; (void) dp; }

static int g_pci_irq_state = 0;
void pci_add_card(uint8_t t, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *p, uint8_t *slot) { (void) t; (void) r; (void) w; (void) p; *slot = 1; }
void pci_irq(uint8_t slot, uint8_t pci_int, int level, int set, uint8_t *irq_state) { (void) slot; (void) pci_int; (void) level; if (irq_state) *irq_state = (uint8_t) set; g_pci_irq_state = set; }
uint8_t mca_add(uint8_t (*r)(uint16_t, void *), void (*w)(uint16_t, uint8_t, void *), uint8_t (*fb)(void *), void (*rs)(void *), void *p) { (void) r; (void) w; (void) fb; (void) rs; (void) p; return 0; }

static pc_timer_t *last_added_timer;
void timer_add(pc_timer_t *t, void (*cb)(void *), void *p, int start) { memset(t, 0, sizeof(*t)); t->callback = cb; t->priv = p; t->flags = start ? TIMER_ENABLED : 0; last_added_timer = t; }
void timer_on_auto(pc_timer_t *t, double us) { (void) us; if (t) t->flags |= TIMER_ENABLED; }
void timer_disable(pc_timer_t *t) { if (t) t->flags &= ~TIMER_ENABLED; }

uint32_t video_timing_generation = 1;
/* Colour tables of the 15/16bpp renderers. */
uint32_t *video_15to32;
uint32_t *video_16to32;
void video_timing_update(video_timing_t *timing) { timing->generation = video_timing_generation; }
void video_inform_card(video_timing_t *timing, const video_timings_t *desc, int type, monitor_t *monitor)
{
    if (timing) {
        timing->desc       = desc;
        timing->generation = video_timing_generation;
    }
    (void) type;
    (void) monitor;
}
void video_clamp_vram(uint64_t fl, int *v) { (void) fl; (void) v; }
int  monitor_edid            = 0;
char monitor_edid_path[1024] = { 0 };
char *plat_get_string(int id) { (void) id; return ""; }
size_t ddc_load_edid(char *path, uint8_t *buf, size_t size) { (void) path; (void) buf; (void) size; return 0; }
int ui_msgbox_header(int flags, char *header, char *message) { (void) flags; (void) header; (void) message; return 0; }

int svga_init(const device_t *d, svga_t *svga, void *priv, int memsize, void (*rc)(svga_t *), uint8_t (*in)(uint16_t, void *), void (*out)(uint16_t, uint8_t, void *), void (*hc)(svga_t *, int), void (*ov)(svga_t *, int))
{
    (void) d;
    memset(svga, 0, sizeof(*svga));
    svga->priv             = priv;
    svga->monitor          = video_monitor_pending;
    svga->vram_max         = (uint32_t) memsize;
    svga->vram_mask        = (uint32_t) memsize - 1u;
    svga->vram             = calloc(1, (size_t) memsize);
    svga->changedvram      = calloc(1, ((size_t) memsize >> 12) + 16u);
    svga->recalctimings_ex = rc;
    svga->hwcursor_draw    = hc;
    svga->overlay_draw     = ov;
    svga->bpp              = 16;
    svga->hdisp            = 640;
    svga->dispend          = 480;
    svga->miscout          = 0x01;
    (void) in; (void) out;
    return 0;
}
void svga_close(svga_t *svga) { free(svga->vram); free(svga->changedvram); }
void svga_recalctimings(svga_t *svga) { if (svga->recalctimings_ex) svga->recalctimings_ex(svga); }
void svga_out(uint16_t a, uint8_t v, void *p) { (void) a; (void) v; (void) p; }
uint8_t svga_in(uint16_t a, void *p) { (void) a; (void) p; return 0; }
/* No PC-98 display relay or companion sound board on the capture test rig. */
const device_t pc98_wsn_sound_device = { 0 };
void *device_add(const device_t *dev) { (void) dev; return NULL; }
int pc98_gfx_mode(void) { return 0; }
void pc98_gfx_mode_listen(void (*changed)(void *), void *priv) { (void) changed; (void) priv; }
void pc98_wsn_snd_set_ctrl(void *p, uint8_t fm, uint8_t sys, uint8_t pcm)
{
    (void) p; (void) fm; (void) sys; (void) pcm;
}
int video_set_override(int val) { (void) val; return 0; }
void video_force_resize_set_monitor(uint8_t res, monitor_t *mon) { (void) res; (void) mon; }
void svga_set_override(svga_t *s, int val) { (void) s; (void) val; }

void svga_set_ramdac_type(svga_t *s, int t) { (void) s; (void) t; }
uint8_t  svga_read(uint32_t a, void *p) { (void) a; (void) p; return 0xff; }
uint16_t svga_readw(uint32_t a, void *p) { (void) a; (void) p; return 0xffff; }
uint32_t svga_readl(uint32_t a, void *p) { (void) a; (void) p; return 0xffffffffu; }
void     svga_write(uint32_t a, uint8_t v, void *p) { (void) a; (void) v; (void) p; }
void     svga_writew(uint32_t a, uint16_t v, void *p) { (void) a; (void) v; (void) p; }
void     svga_writel(uint32_t a, uint32_t v, void *p) { (void) a; (void) v; (void) p; }
uint8_t  svga_read_linear(uint32_t a, void *p) { (void) a; (void) p; return 0xff; }
uint16_t svga_readw_linear(uint32_t a, void *p) { (void) a; (void) p; return 0xffff; }
uint32_t svga_readl_linear(uint32_t a, void *p) { (void) a; (void) p; return 0xffffffffu; }
void     svga_write_linear(uint32_t a, uint8_t v, void *p) { (void) a; (void) v; (void) p; }
void     svga_writew_linear(uint32_t a, uint16_t v, void *p) { (void) a; (void) v; (void) p; }
void     svga_writel_linear(uint32_t a, uint32_t v, void *p) { (void) a; (void) v; (void) p; }
uint8_t *svga_debug_ptr_common(uint32_t a, uint8_t l, int w, svga_t *s) { (void) a; (void) l; (void) w; (void) s; return NULL; }
uint8_t  xga_read_test(uint32_t a, void *p) { (void) a; (void) p; return 0; }
void     xga_write_test(uint32_t a, uint8_t v, void *p) { (void) a; (void) v; (void) p; }
int      agp_burst_time = 0, agp_nonburst_time = 0, disable_doubling = 0;
int      pci_burst_time = 0, pci_nonburst_time = 0, xga_active = 0, machine = 0;
const machine_t machines[2] = { { 0 } };
double   cpuclock = 0.0;
uint32_t *video_16to32 = NULL, *video_6to8 = NULL, *video_8to32 = NULL, *video_8togs = NULL;
uint8_t   edatlookup[4][4] = { { 0 } };
dbcs_font_t *fontdatksc5601 = NULL, *fontdatksc5601_user = NULL;
cpu_state_t cpu_state;

/* Voodoo 2D/3D stubs */
void *voodoo_2d3d_card_init(int type, monitor_t *monitor)
{
    (void) type;
    voodoo_t *voodoo = calloc(1, sizeof(*voodoo));
    voodoo->monitor = monitor;
    return voodoo;
}
void voodoo_card_close(voodoo_t *v) { free(v); }
void voodoo_generate_filter_v1(voodoo_t *v) { (void) v; }
void voodoo_threshold_check(voodoo_t *v) { (void) v; }
void voodoo_queue_command(voodoo_t *v, uint32_t a, uint32_t d) { (void) v; (void) a; (void) d; }
void voodoo_flush(voodoo_t *v) { (void) v; }
void voodoo_cmdfifo_publish(voodoo_t *v) { (void) v; }
void voodoo_wake_fifo_thread(voodoo_t *v) { (void) v; }
void voodoo_wake_fifo_threads(voodoo_set_t *s, voodoo_t *v) { (void) s; (void) v; }
void voodoo_2d_reg_writel(voodoo_t *v, uint32_t a, uint32_t d) { (void) v; (void) a; (void) d; }
void banshee_do_2d_blit(voodoo_t *v, int count, uint32_t data) { (void) v; (void) count; (void) data; }
void voodoo_2d_write(voodoo_t *v, uint32_t a, uint32_t d) { (void) v; (void) a; (void) d; }
void flush_texture_cache(voodoo_t *v, uint32_t a, int tmu) { (void) v; (void) a; (void) tmu; }
void voodoo_fb_writel(uint32_t a, uint32_t d, void *p) { (void) a; (void) d; (void) p; }
void voodoo_tex_writel(uint32_t a, uint32_t d, void *p) { (void) a; (void) d; (void) p; }
void dma_bm_read(uint32_t pa, uint8_t *dr, uint32_t ts, int tsz) { (void) pa; (void) dr; (void) ts; (void) tsz; }
uint32_t mem_readl_phys(uint32_t a) { (void) a; return 0; }
uint64_t device_get_bios_flags(const device_t *d, const char *n) { (void) d; (void) n; return 0; }
int machine_at_advantage40xxd_init(const machine_t *m) { (void) m; return 0; }
int machine_at_acera1g_init(const machine_t *m) { (void) m; return 0; }
int machine_at_sb486pv_init(const machine_t *m) { (void) m; return 0; }
uint8_t  rom_read(uint32_t a, void *p) { (void) a; (void) p; return 0xff; }
uint16_t rom_readw(uint32_t a, void *p) { (void) a; (void) p; return 0xffff; }
uint32_t rom_readl(uint32_t a, void *p) { (void) a; (void) p; return 0xffffffffu; }
mutex_t *thread_create_mutex(void) { return NULL; }
int  thread_wait_mutex(mutex_t *m) { (void) m; return 0; }
int  thread_release_mutex(mutex_t *m) { (void) m; return 0; }
void thread_set_event(event_t *e) { (void) e; }

/* Stubs for Rendition symbols referenced by vid_video_input.c (not used here) */
const device_t verite_v2200_research_device      = { .name = "V2200", .internal_name = "v2200" };
const device_t verite_hercules_thriller3d_device = { .name = "Thriller", .internal_name = "thriller" };
const device_t s3_trio64vplus_pci_device         = { .name = "Trio64V+ PCI", .internal_name = "trio64vp_pci" };
const device_t s3_trio64vplus_vlb_device         = { .name = "Trio64V+ VLB", .internal_name = "trio64vp_vlb" };

/* Include real I2C + device implementations */
#include "../../src/video/vid_voodoo_banshee.c"
#undef CLAMP
#undef DECODE_RGB565
#undef OVERLAY_SAMPLE
#include "../../src/video/vid_cl54xx.c"

/* Scenic/MX2 capture does not use the MPEG audio output or ISA interrupts. */
void picint_common(uint16_t num, int level, int set, uint8_t *irq_state) { abort(); }
void *sound_source_add_stream(uint8_t stream, void (*get_buffer)(int32_t *, uint16_t, void *), void *priv) { return NULL; }
int sound_source_get_rate(void *src) { abort(); }
void sound_source_set_label(void *src, const char *label) { abort(); }
void sound_source_remove(void *src) { abort(); }

/* ---- Sound card line in: the stub records the cabled source ---- */
static void (*g_line_in_mix)(int16_t *, int, int, void *) = NULL;
static void *g_line_in_priv                               = NULL;
static int   g_line_in_sources                            = 0;

void
sound_in_add_source(void (*mix)(int16_t *buffer, int frames, int rate, void *priv), void *priv)
{
    g_line_in_mix  = mix;
    g_line_in_priv = priv;
    g_line_in_sources++;
}

void
sound_in_remove_source(void (*mix)(int16_t *buffer, int frames, int rate, void *priv), void *priv)
{
    if (mix == g_line_in_mix && priv == g_line_in_priv) {
        g_line_in_mix  = NULL;
        g_line_in_priv = NULL;
        g_line_in_sources--;
    }
}

int64_t
sound_in_line_lead_us(void)
{
    return 0;
}

/* ---- Deterministic UYVY test pattern host backend ---- */
static uint8_t  g_pattern_uyvy[VIDEO_INPUT_WIDTH * VIDEO_INPUT_PAL_HEIGHT * 2u];
static uint64_t g_pattern_seq = 1;

/* TV station programmes: "station-a" and "station-b" are plain fields with
   their own sound; anything else is the VM's video input pattern. */
static uint8_t g_station_uyvy[2][VIDEO_INPUT_WIDTH * VIDEO_INPUT_PAL_HEIGHT * 2u];
static int     g_station_opens;

static int
pat_station(void *c)
{
    return (c == (void *) 0x11) ? 0 : (c == (void *) 0x12) ? 1 : -1;
}

static void *pat_open(const video_input_config_t *cfg, char *e, size_t err_sz)
{
    (void) e; (void) err_sz;
    if (cfg->file_path && !strcmp(cfg->file_path, "station-a")) {
        g_station_opens++;
        return (void *) 0x11;
    }
    if (cfg->file_path && !strcmp(cfg->file_path, "station-b")) {
        g_station_opens++;
        return (void *) 0x12;
    }
    return (void *) 0x1;
}
static void  pat_close(void *c) { (void) c; }
static void  pat_paused(void *c, bool p) { (void) c; (void) p; }
static bool  pat_signal(void *c) { return c != NULL; }
static bool  pat_acquire(void *c, uint64_t t, video_input_frame_t *out, void **ref)
{
    (void) t;
    out->data       = pat_station(c) >= 0 ? g_station_uyvy[pat_station(c)] : g_pattern_uyvy;
    out->width      = VIDEO_INPUT_WIDTH;
    out->height     = video_input_is_50hz() ? VIDEO_INPUT_PAL_HEIGHT : VIDEO_INPUT_NTSC_HEIGHT;
    out->stride     = VIDEO_INPUT_WIDTH * 2u;
    out->standard   = video_input_standard;
    out->has_signal = true;
    out->sequence   = g_pattern_seq++;
    *ref            = (void *) 0x2;
    return true;
}
static void pat_release(void *c, void *r) { (void) c; (void) r; }
/* Source audio: a constant left/right pair. */
static size_t pat_audio(void *c, int16_t *buf, size_t frames, uint64_t time_us)
{
    (void) time_us;
    static const int16_t levels[3][2] = { { 8000, -4000 }, { 6000, -2000 }, { 2000, 4000 } };
    const int16_t       *l = levels[pat_station(c) + 1];
    for (size_t i = 0; i < frames; ++i) {
        buf[2u * i]      = l[0];
        buf[2u * i + 1u] = l[1];
    }
    return frames;
}

static const video_input_host_ops_t pat_ops = {
    .open          = pat_open,
    .close         = pat_close,
    .set_paused    = pat_paused,
    .has_signal    = pat_signal,
    .acquire_frame = pat_acquire,
    .release_frame = pat_release,
    .validate      = NULL,
    .read_audio    = pat_audio,
};

static void
fill_deterministic_pattern(void)
{
    for (unsigned y = 0; y < VIDEO_INPUT_PAL_HEIGHT; ++y) {
        uint8_t *row = g_pattern_uyvy + y * VIDEO_INPUT_WIDTH * 2u;
        for (unsigned x = 0; x < VIDEO_INPUT_WIDTH; x += 2u) {
            row[x * 2u + 0u] = (uint8_t) (0x20u + ((x >> 4) & 0x7fu)); /* U */
            row[x * 2u + 1u] = (uint8_t) (0x30u + (y & 0x7fu));        /* Y0 */
            row[x * 2u + 2u] = (uint8_t) (0x80u + ((x >> 4) & 0x3fu)); /* V */
            row[x * 2u + 3u] = (uint8_t) (0x31u + (y & 0x7fu));        /* Y1 */
        }
    }
}

/* ---- Software I2C bit-bang helpers ---- */
typedef struct i2c_pins_t {
    void (*set)(void *ctx, bool scl, bool sda);
    bool (*get_scl)(void *ctx);
    bool (*get_sda)(void *ctx);
    void *ctx;
} i2c_pins_t;

static void
sw_i2c_start(const i2c_pins_t *p)
{
    p->set(p->ctx, true, true);
    p->set(p->ctx, true, false);
    p->set(p->ctx, false, false);
}

static void
sw_i2c_stop(const i2c_pins_t *p)
{
    p->set(p->ctx, false, false);
    p->set(p->ctx, true, false);
    p->set(p->ctx, true, true);
}

static bool
sw_i2c_write_byte(const i2c_pins_t *p, uint8_t b)
{
    for (int i = 7; i >= 0; --i) {
        p->set(p->ctx, false, (b >> i) & 1);
        p->set(p->ctx, true, (b >> i) & 1);
        p->set(p->ctx, false, (b >> i) & 1);
    }
    p->set(p->ctx, false, true); /* release SDA for ACK */
    p->set(p->ctx, true, true);
    const bool ack = !p->get_sda(p->ctx);
    p->set(p->ctx, false, true);
    return ack;
}

static uint8_t
sw_i2c_read_byte(const i2c_pins_t *p, bool ack)
{
    uint8_t v = 0;
    for (int i = 7; i >= 0; --i) {
        p->set(p->ctx, false, true);
        p->set(p->ctx, true, true);
        if (p->get_sda(p->ctx))
            v |= (uint8_t) (1u << i);
        p->set(p->ctx, false, true);
    }
    p->set(p->ctx, false, !ack);
    p->set(p->ctx, true, !ack);
    p->set(p->ctx, false, true);
    return v;
}

static uint8_t
sw_vpx_read_direct(const i2c_pins_t *p, uint8_t sub)
{
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x86u));
    assert(sw_i2c_write_byte(p, sub));
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x87u));
    const uint8_t v = sw_i2c_read_byte(p, false);
    sw_i2c_stop(p);
    return v;
}

static void
sw_vpx_write_direct(const i2c_pins_t *p, uint8_t sub, uint8_t val)
{
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x86u));
    assert(sw_i2c_write_byte(p, sub));
    assert(sw_i2c_write_byte(p, val));
    sw_i2c_stop(p);
}

static void
sw_vpx_write_fp(const i2c_pins_t *p, uint16_t reg, uint16_t val)
{
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x86u));
    assert(sw_i2c_write_byte(p, 0x37u));
    assert(sw_i2c_write_byte(p, (uint8_t) (reg >> 8)));
    assert(sw_i2c_write_byte(p, (uint8_t) reg));
    sw_i2c_stop(p);

    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x86u));
    assert(sw_i2c_write_byte(p, 0x38u));
    assert(sw_i2c_write_byte(p, (uint8_t) (val >> 8)));
    assert(sw_i2c_write_byte(p, (uint8_t) val));
    sw_i2c_stop(p);
}

static uint16_t
sw_vpx_read_fp(const i2c_pins_t *p, uint16_t reg)
{
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x86u));
    assert(sw_i2c_write_byte(p, 0x36u));
    assert(sw_i2c_write_byte(p, (uint8_t) (reg >> 8)));
    assert(sw_i2c_write_byte(p, (uint8_t) reg));
    sw_i2c_stop(p);

    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x86u));
    assert(sw_i2c_write_byte(p, 0x38u));
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x87u));
    const uint8_t hi = sw_i2c_read_byte(p, true);
    const uint8_t lo = sw_i2c_read_byte(p, false);
    sw_i2c_stop(p);
    return (uint16_t) (((uint16_t) hi << 8) | lo);
}

static void
program_vpx_640x240_ntsc(const i2c_pins_t *p)
{
    /* Probe JEDEC & Part ID */
    assert(sw_vpx_read_direct(p, 0x00u) == 0xecu);
    assert(sw_vpx_read_direct(p, 0x01u) == 0x30u);
    assert(sw_vpx_read_direct(p, 0x02u) == 0x72u);

    sw_vpx_write_fp(p, 0x154u, 0x200u); /* Enable V-port mux */
    sw_vpx_write_fp(p, 0x150u, 0x000u); /* Standard UYVY */
    sw_vpx_write_fp(p, 0x120u, 22u);    /* Window 1 first_line = active_start */
    sw_vpx_write_fp(p, 0x121u, 240u);   /* lines_in */
    sw_vpx_write_fp(p, 0x122u, 240u);   /* lines_out */
    sw_vpx_write_fp(p, 0x123u, 0u);     /* left */
    sw_vpx_write_fp(p, 0x124u, 640u);   /* width */
    sw_vpx_write_fp(p, 0x125u, 640u);   /* scaled_width */
    sw_vpx_write_fp(p, 0x140u, 0x020u); /* Latch Window 1 */
    sw_vpx_write_direct(p, 0xf2u, 0x0fu); /* OENA */
    sw_vpx_write_direct(p, 0xaau, 0x00u); /* LLC active */
}

/* ---- Voodoo3 3500 TV Test ---- */
static void
v3_i2c_set(void *ctx, bool scl, bool sda)
{
    banshee_t *b = (banshee_t *) ctx;
    uint32_t   v = b->vidSerialParallelPort & ~(VIDSERIAL_I2C_SCK_W | VIDSERIAL_I2C_SDA_W);
    v |= VIDSERIAL_I2C_EN;
    if (scl) v |= VIDSERIAL_I2C_SCK_W;
    if (sda) v |= VIDSERIAL_I2C_SDA_W;
    banshee_ext_outl(Video_vidSerialParallelPort, v, b);
}
static bool v3_i2c_get_scl(void *ctx) { return (banshee_ext_inl(Video_vidSerialParallelPort, ctx) & VIDSERIAL_I2C_SCK_R) != 0; }
static bool v3_i2c_get_sda(void *ctx) { return (banshee_ext_inl(Video_vidSerialParallelPort, ctx) & VIDSERIAL_I2C_SDA_R) != 0; }

static void
sw_tuner_write(const i2c_pins_t *p, const uint8_t *data, size_t len)
{
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0xc0));
    for (size_t i = 0; i < len; ++i)
        assert(sw_i2c_write_byte(p, data[i]));
    sw_i2c_stop(p);
}

static uint8_t
sw_tuner_status(const i2c_pins_t *p)
{
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0xc1));
    const uint8_t status = sw_i2c_read_byte(p, true);
    assert(sw_i2c_read_byte(p, false) == status);
    sw_i2c_stop(p);
    return status;
}

static bool
sw_msp_probe(const i2c_pins_t *p)
{
    sw_i2c_start(p);
    const bool ack = sw_i2c_write_byte(p, 0x80u);
    sw_i2c_stop(p);
    return ack;
}

static void
sw_msp_write(const i2c_pins_t *p, uint8_t sub, uint16_t reg, uint16_t val)
{
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x80u));
    assert(sw_i2c_write_byte(p, sub));
    assert(sw_i2c_write_byte(p, (uint8_t) (reg >> 8)));
    assert(sw_i2c_write_byte(p, (uint8_t) reg));
    assert(sw_i2c_write_byte(p, (uint8_t) (val >> 8)));
    assert(sw_i2c_write_byte(p, (uint8_t) val));
    sw_i2c_stop(p);
}

static uint16_t
sw_msp_read(const i2c_pins_t *p, uint8_t sub, uint16_t reg)
{
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x80u));
    assert(sw_i2c_write_byte(p, sub));
    assert(sw_i2c_write_byte(p, (uint8_t) (reg >> 8)));
    assert(sw_i2c_write_byte(p, (uint8_t) reg));
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x81u));
    const uint8_t hi = sw_i2c_read_byte(p, true);
    const uint8_t lo = sw_i2c_read_byte(p, false);
    sw_i2c_stop(p);
    return (uint16_t) ((hi << 8) | lo);
}

static void
test_voodoo3_msp(banshee_t *b)
{
    i2c_pins_t pins = { v3_i2c_set, v3_i2c_get_scl, v3_i2c_get_sda, b };

    assert(sw_msp_probe(&pins));
    /* mspapi.dll MSPInit reads DSP 001Eh/001Fh first. */
    assert(sw_msp_read(&pins, 0x13u, 0x001eu) == MSP3405D_VERSION_CODE);
    assert(sw_msp_read(&pins, 0x13u, 0x001fu) == MSP3405D_PRODUCT_CODE);

    /* Reset telegrams <80 00 80 00>, <80 00 00 00>. */
    sw_msp_write(&pins, 0x12u, 0x0000u, 0x7300u);
    sw_i2c_start(&pins);
    assert(sw_i2c_write_byte(&pins, 0x80u));
    assert(sw_i2c_write_byte(&pins, 0x00u));
    assert(sw_i2c_write_byte(&pins, 0x80u));
    assert(sw_i2c_write_byte(&pins, 0x00u));
    sw_i2c_stop(&pins);
    assert(sw_msp_read(&pins, 0x13u, 0x0000u) == 0x0000u);
    sw_i2c_start(&pins);
    assert(sw_i2c_write_byte(&pins, 0x80u));
    assert(sw_i2c_write_byte(&pins, 0x00u));
    assert(sw_i2c_write_byte(&pins, 0x00u));
    assert(sw_i2c_write_byte(&pins, 0x00u));
    sw_i2c_stop(&pins);

    /* The board's audio out is cabled to the line in: SCART1 at the driver's
     * setting (SCART source, STEREO, prescale 0 dB, linear 40h = 0 dB) gives
     * the 1 Vrms source at half scale, resampled to the card's rate. */
    assert(g_line_in_sources == 1 && g_line_in_mix && g_line_in_priv == &b->msp);
    sw_msp_write(&pins, 0x12u, 0x000au, 0x0220u);
    sw_msp_write(&pins, 0x12u, 0x000du, 0x1900u);
    sw_msp_write(&pins, 0x12u, 0x0007u, 0x4000u);
    int16_t line_in[64 * 2];
    for (int i = 0; i < 64 * 2; ++i)
        line_in[i] = 100;
    g_line_in_mix(line_in, 64, 44100, g_line_in_priv); /* primes the resampler */
    for (int i = 0; i < 64 * 2; ++i)
        line_in[i] = 100;
    g_line_in_mix(line_in, 64, 44100, g_line_in_priv);
    for (int i = 0; i < 64; ++i)
        assert(line_in[2 * i] == 100 + 8000 / 2 && line_in[2 * i + 1] == 100 - 4000 / 2);
    sw_msp_write(&pins, 0x12u, 0x0007u, 0x0000u); /* off: adds nothing */
    for (int i = 0; i < 64 * 2; ++i)
        line_in[i] = 100;
    g_line_in_mix(line_in, 64, 44100, g_line_in_priv);
    assert(line_in[126] == 100 && line_in[127] == 100);

    /* DSP registers read back; autodetect follows the NTSC video input. */
    sw_msp_write(&pins, 0x12u, 0x0008u, 0x0320u);
    assert(sw_msp_read(&pins, 0x13u, 0x0008u) == 0x0320u);
    sw_msp_write(&pins, 0x10u, 0x0020u, 0x0001u);
    assert(sw_msp_read(&pins, 0x11u, 0x007eu) == 0x0002u);

    /* The VPX at 43h still answers alongside. */
    assert(sw_vpx_read_direct(&pins, 0x00u) == 0xecu);
}

/* VMI host-port cycles exactly as 3dfxv3.vxd drives them through
   vidSerialParallelPort. */
static uint8_t
v3_vmi_read(banshee_t *b, uint8_t addr)
{
    uint32_t v = (banshee_ext_inl(Video_vidSerialParallelPort, b) & 0xfffc002fu) | 0x2fu;
    banshee_ext_outl(Video_vidSerialParallelPort, v, b);
    v |= (uint32_t) addr << 14;
    banshee_ext_outl(Video_vidSerialParallelPort, v, b);
    v &= ~2u; /* CS_N */
    banshee_ext_outl(Video_vidSerialParallelPort, v, b);
    v &= ~4u; /* DS_N */
    banshee_ext_outl(Video_vidSerialParallelPort, v, b);
    const uint32_t r = banshee_ext_inl(Video_vidSerialParallelPort, b);
    v |= 4u;
    banshee_ext_outl(Video_vidSerialParallelPort, v, b);
    v |= 2u;
    banshee_ext_outl(Video_vidSerialParallelPort, v, b);
    v &= ~1u;
    banshee_ext_outl(Video_vidSerialParallelPort, v, b);
    return (uint8_t) (r >> 6);
}

static void
v3_vmi_write(banshee_t *b, uint8_t addr, uint8_t data)
{
    uint32_t v = (banshee_ext_inl(Video_vidSerialParallelPort, b) & 0xfffc002fu) | 0x2fu;
    banshee_ext_outl(Video_vidSerialParallelPort, v, b);
    v |= (((uint32_t) addr << 8) | data) << 6;
    banshee_ext_outl(Video_vidSerialParallelPort, v, b);
    v &= ~2u; /* CS_N */
    banshee_ext_outl(Video_vidSerialParallelPort, v, b);
    v &= ~0x20u; /* drive data */
    banshee_ext_outl(Video_vidSerialParallelPort, v, b);
    v &= ~8u; /* RW_N low: write strobe */
    banshee_ext_outl(Video_vidSerialParallelPort, v, b);
    v |= 8u;
    banshee_ext_outl(Video_vidSerialParallelPort, v, b);
    v |= 0x20u;
    banshee_ext_outl(Video_vidSerialParallelPort, v, b);
    v |= 2u;
    banshee_ext_outl(Video_vidSerialParallelPort, v, b);
    v &= ~1u;
    banshee_ext_outl(Video_vidSerialParallelPort, v, b);
}

/* The 3500 TV PLD on the VMI host bus: what 3dfxv3.vxd checks before the
   display driver offers the CCIR656 video port, and the registers it uses. */
static void
test_voodoo3_pld(banshee_t *b)
{
    /* Detection as in the VxD: reg 1 bits 7:5 = 100b, revision in reg 3 bits 7:2. */
    assert((v3_vmi_read(b, 1u) & 0xe0u) == 0x80u);
    const uint8_t rev = v3_vmi_read(b, 3u) >> 2;
    assert(rev >= 1u && rev < 0x3fu);

    /* Field line count: reg 2 = bits 7:0, reg 3 bits 1:0 = bits 9:8. */
    v3_vmi_write(b, 2u, 0xf4u);
    v3_vmi_write(b, 3u, 0xffu);
    assert(v3_vmi_read(b, 2u) == 0xf4u);
    assert((v3_vmi_read(b, 3u) & 3u) == 3u);
    assert((v3_vmi_read(b, 3u) >> 2) == rev); /* revision is read-only */

    /* Reg 1 bits 4:0 are R/W; the ID bits are not. */
    v3_vmi_write(b, 1u, 0x15u);
    assert(v3_vmi_read(b, 1u) == (0x80u | 0x15u));
    v3_vmi_write(b, 1u, 0x00u);
    assert(v3_vmi_read(b, 1u) == 0x80u);

    /* Reg 0: mode bits 3:0 R/W; bit 5 = VMI stream active, bit 4 = last field odd. */
    const uint8_t  saved_oena = b->vpx.direct[0xf2];
    const uint16_t saved_mux  = b->vpx.fp[0x154];
    const uint8_t  saved_llc  = b->vpx.direct[0xaa];
    const uint8_t  saved_tm   = b->vpx.timing_mode;
    v3_vmi_write(b, 0u, 0xf6u);
    b->vpx.direct[0xf2] = 0x00u;
    b->vmi_last_even    = true;
    assert(v3_vmi_read(b, 0u) == 0x06u);
    b->vpx.direct[0xf2] = 0x09u;
    b->vpx.direct[0xaa] = 0x00u;
    b->vpx.fp[0x154]    = 0x200u;
    b->vpx.timing_mode  = 0u;
    b->vmi_last_even    = false;
    assert(v3_vmi_read(b, 0u) == (0x06u | 0x20u | 0x10u));
    b->vpx.direct[0xf2] = saved_oena;
    b->vpx.fp[0x154]    = saved_mux;
    b->vpx.direct[0xaa] = saved_llc;
    b->vpx.timing_mode  = saved_tm;
    v3_vmi_write(b, 0u, 0x00u);

    /* A read with the host interface disabled does not drive the data lines. */
    banshee_ext_outl(Video_vidSerialParallelPort, (b->vidSerialParallelPort & ~1u) & ~6u, b);
    assert(((banshee_ext_inl(Video_vidSerialParallelPort, b) >> 6) & 0xffu) == 0u);
    banshee_ext_outl(Video_vidSerialParallelPort, b->vidSerialParallelPort | 6u, b);
}

static bool
v3_row_is_black(const banshee_t *b, uint32_t addr, unsigned bytes)
{
    for (unsigned x = 0; x < bytes; x += 2u) {
        if (b->svga.vram[addr + x] != 0x80u || b->svga.vram[addr + x + 1u] != 0x10u)
            return false;
    }
    return true;
}

/* With the VPX VBI window on, the VMI port stores the VBI lines ahead of the
   picture (the 3dfx drivers size a field as 12 VBI + 240 picture lines), and
   a window starting at line 23 still yields 240 lines, the last one past the
   host picture. */
static void
test_voodoo3_vbi_rows(banshee_t *b, const i2c_pins_t *pins, uint32_t buf)
{
    const unsigned row = 1280u;

    memset(b->svga.vram, 0, b->svga.vram_max);
    sw_vpx_write_fp(pins, 0x134u, 273u); /* even field VBI lines 273..284 */
    sw_vpx_write_fp(pins, 0x135u, 284u);
    sw_vpx_write_fp(pins, 0x136u, 10u);  /* odd field VBI lines 10..21 */
    sw_vpx_write_fp(pins, 0x137u, 21u);
    sw_vpx_write_fp(pins, 0x138u, 0x801u);
    sw_vpx_write_fp(pins, 0x120u, 23u);  /* window starts one line late */
    sw_vpx_write_fp(pins, 0x140u, 0x020u);
    banshee_ext_outl(Video_vidInStride, row, b);
    banshee_ext_outl(Video_vidInFormat, (1u << 14) | (6u << 1), b); /* single buffer UYVY */
    banshee_vmi_poll(b);
    banshee_vmi_poll(b); /* both latched at the even field */

    const unsigned odd = b->vin_odd ? 1u : 0u;
    banshee_vmi_poll(b);
    for (unsigned y = 0; y < 12u; ++y)
        assert(v3_row_is_black(b, buf + y * row, row));
    assert(memcmp(b->svga.vram + buf + 12u * row, g_pattern_uyvy + (2u * 1u + odd) * row, row) == 0);
    assert(memcmp(b->svga.vram + buf + 250u * row, g_pattern_uyvy + (2u * 239u + odd) * row, row) == 0);
    assert(v3_row_is_black(b, buf + 251u * row, row));

    sw_vpx_write_fp(pins, 0x138u, 0x800u);
    sw_vpx_write_fp(pins, 0x120u, 22u);
    sw_vpx_write_fp(pins, 0x140u, 0x020u);
    banshee_vmi_poll(b);
    banshee_vmi_poll(b);
}

/* Brightness and saturation as vpxapi32 programs them: FP 127h brightness is
   two's complement (driver level - 80h), FP 30h scales chroma around 128 with
   2070 (the reset value) as unity. */
static void
test_voodoo3_vpx_colour(banshee_t *b, const i2c_pins_t *pins, uint32_t buf)
{
    const unsigned row = 1280u;

    sw_vpx_write_fp(pins, 0x127u, 0xffe4u); /* brightness -28 */
    sw_vpx_write_fp(pins, 0x128u, 0x020u);  /* contrast 1.0 */
    sw_vpx_write_fp(pins, 0x030u, 1035u);   /* half saturation */
    sw_vpx_write_fp(pins, 0x140u, 0x020u);
    banshee_ext_outl(Video_vidInStride, row, b);
    banshee_ext_outl(Video_vidInFormat, (1u << 14) | (6u << 1), b);
    banshee_vmi_poll(b);
    banshee_vmi_poll(b);

    const unsigned odd = b->vin_odd ? 1u : 0u;
    banshee_vmi_poll(b);
    const uint8_t *src = g_pattern_uyvy + (2u * 10u + odd) * row;
    const uint8_t *dst = b->svga.vram + buf + 10u * row;
    assert(dst[0] == 128u - (128u - src[0]) / 2u); /* U 20h -> 50h */
    assert(dst[1] == src[1] - 28u);                 /* Y0 */
    assert(dst[2] == 128u + (src[2] - 128u) / 2u);  /* V 80h stays */
    assert(dst[3] == src[3] - 28u);                 /* Y1 */

    sw_vpx_write_fp(pins, 0x127u, 0x000u);
    sw_vpx_write_fp(pins, 0x030u, 2070u);
    sw_vpx_write_fp(pins, 0x140u, 0x020u);
    banshee_vmi_poll(b);
    banshee_vmi_poll(b);
    banshee_vmi_poll(b);
    assert(memcmp(b->svga.vram + buf + 10u * row,
                  g_pattern_uyvy + (2u * 10u + (b->vin_odd ? 0u : 1u)) * row, row) == 0);
}

static void
test_voodoo3_3500(void)
{
    /* Compaq OEM must NOT attach VPX */
    strcpy(g_cfg_bios, "compaq_voodoo3_3500_agp");
    banshee_t *compaq = v3_3500_agp_bios_init(&voodoo_3_3500_agp_device);
    assert(!compaq->vpx_present);
    {
        i2c_pins_t cpins = { v3_i2c_set, v3_i2c_get_scl, v3_i2c_get_sda, compaq };
        assert(!sw_msp_probe(&cpins)); /* no MSP 3405D either */
        sw_i2c_start(&cpins);
        assert(!sw_i2c_write_byte(&cpins, 0xc1));
        sw_i2c_stop(&cpins);
    }
    assert((v3_vmi_read(compaq, 1u) & 0xe0u) != 0x80u); /* and no VMI PLD */
    banshee_close(compaq);

    /* Retail 3500 NTSC */
    strcpy(g_cfg_bios, "voodoo3_3500_agp_ntsc");
    banshee_t *b = v3_3500_agp_bios_init(&voodoo_3_3500_agp_device);
    assert(b->vpx_present);
    video_input_sync_active();

    i2c_pins_t pins = { v3_i2c_set, v3_i2c_get_scl, v3_i2c_get_sda, b };
    program_vpx_640x240_ntsc(&pins);
    sw_vpx_write_fp(&pins, 0x21, 0x225); /* Composite on VIN2. */
    test_voodoo3_msp(b);
    test_voodoo3_pld(b);

    /* Before capture: vidInStatusCurrentLine buffer bits [17:16] == 3 */
    assert(((banshee_ext_inl(Video_vidInStatusCurrentLine, b) >> 16) & 3u) == 3u);

    /* Configure double-buffered linear UYVY capture + auto overlay display + VMI IRQ */
    const uint32_t buf0 = 0x100000u;
    const uint32_t buf1 = 0x200000u;
    banshee_ext_outl(Video_vidInAddr0, buf0, b);
    banshee_ext_outl(Video_vidInAddr1, buf1, b);
    banshee_ext_outl(Video_vidInStride, 1280u, b);
    banshee_ext_outl(Video_vidProcCfg, VIDPROCCFG_VIDPROC_ENABLE | VIDPROCCFG_OVERLAY_ENABLE |
                                           (1u << 9) | (OVERLAY_FMT_UYVY422 << VIDPROCCFG_OVERLAY_PIX_FORMAT_SHIFT), b);
    banshee_ext_outl(Video_vidSerialParallelPort, b->vidSerialParallelPort | (1u << 28), b); /* VMI_RESET_N = 1 */
    banshee_write_intr_ctrl(b, (1u << 21)); /* Enable VMI IRQ */
    banshee_ext_outl(Video_vidInFormat, (1u << 14) | (1u << 9) | (6u << 1), b); /* VMI on, double-buf, UYVY */

    /* Field 0 (even) -> captures into buf0, completes buf0 */
    banshee_vmi_poll(b);
    assert(b->vpx.signal);
    assert((sw_vpx_read_fp(&pins, 0x13u) & 0x0ffu) == 0x083u); /* ASR locked */
    assert(((banshee_ext_inl(Video_vidInStatusCurrentLine, b) >> 16) & 3u) == 0u);
    assert((banshee_ext_inl(Video_vidInStatusCurrentLine, b) & (1u << 18)) != 0u); /* Even */
    assert(banshee_ext_inl(Video_vidCurrOverlayStartAddr, b) == buf0);
    assert(g_pci_irq_state == 1);
    assert(memcmp(b->svga.vram + buf0 + 10u * 1280u,
                  g_pattern_uyvy + (2u * 10u + 0u) * 1280u, 1280u) == 0);

    /* Clear VMI IRQ via bit 31 */
    banshee_write_intr_ctrl(b, (1u << 31) | (1u << 21));
    assert(g_pci_irq_state == 0);

    /* The VMI and display VSYNC sources share INTA and are acknowledged independently. */
    const uint32_t vmi_enable = 1u << 21;
    const uint32_t vsync_enable = 1u << 2;
    const uint32_t vmi_pending = 1u << 23;
    const uint32_t vsync_pending = 1u << 8;
    const uint32_t irq_inactive = 1u << 31;

    banshee_vsync_callback(&b->svga);
    assert(g_pci_irq_state == 0 && !(banshee_read_intr_ctrl(b) & vsync_pending));
    banshee_write_intr_ctrl(b, vmi_enable | vsync_enable);
    banshee_vsync_callback(&b->svga);
    assert(g_pci_irq_state == 1 && !(banshee_read_intr_ctrl(b) & irq_inactive));
    assert(banshee_read_intr_ctrl(b) & vsync_pending);

    /* Field 1 (odd) -> captures into buf1, completes buf1, flips overlay to buf1 */
    banshee_vmi_poll(b);
    assert(((banshee_ext_inl(Video_vidInStatusCurrentLine, b) >> 16) & 3u) == 1u);
    assert((banshee_ext_inl(Video_vidInStatusCurrentLine, b) & (1u << 18)) == 0u); /* Odd */
    assert(banshee_ext_inl(Video_vidCurrOverlayStartAddr, b) == buf1);
    assert(memcmp(b->svga.vram + buf1 + 10u * 1280u,
                  g_pattern_uyvy + (2u * 10u + 1u) * 1280u, 1280u) == 0);

    banshee_write_intr_ctrl(b, irq_inactive | vmi_enable | vsync_enable | vmi_pending);
    assert(g_pci_irq_state == 1 && !(banshee_read_intr_ctrl(b) & vsync_pending));
    banshee_write_intr_ctrl(b, irq_inactive | vmi_enable);
    assert(g_pci_irq_state == 0 && (banshee_read_intr_ctrl(b) & irq_inactive));

    /* Test YUYV byte-swap format (fmt = 5) */
    banshee_ext_outl(Video_vidInFormat, (1u << 14) | (5u << 1), b); /* Single-buf YUYV */
    banshee_vmi_poll(b);
    assert(b->svga.vram[buf0 + 0] == g_pattern_uyvy[1]); /* Y0 */
    assert(b->svga.vram[buf0 + 1] == g_pattern_uyvy[0]); /* U */
    assert(b->svga.vram[buf0 + 2] == g_pattern_uyvy[3]); /* Y1 */
    assert(b->svga.vram[buf0 + 3] == g_pattern_uyvy[2]); /* V */

    /* Test Weave deinterlacing (bit 4) */
    memset(b->svga.vram, 0, b->svga.vram_max);
    banshee_ext_outl(Video_vidInFormat, (1u << 14) | (1u << 4) | (6u << 1), b);
    banshee_vmi_poll(b); /* Odd/first field -> even lines */
    banshee_vmi_poll(b); /* Second field -> odd lines */
    assert(memcmp(b->svga.vram + buf0 + 0u * 1280u, g_pattern_uyvy + 0u * 1280u, 1280u) == 0);
    assert(memcmp(b->svga.vram + buf0 + 1u * 1280u, g_pattern_uyvy + 1u * 1280u, 1280u) == 0);

    test_voodoo3_vbi_rows(b, &pins, buf0);
    test_voodoo3_vpx_colour(b, &pins, buf0);

    banshee_close(b);
    assert(g_line_in_sources == 0 && !g_line_in_mix); /* uncabled on close */
    printf("test_voodoo3_3500: PASSED\n");
}

static void
test_voodoo3_tuner(bool pal)
{
    strcpy(g_cfg_bios, pal ? "voodoo3_3500_agp_pal" : "voodoo3_3500_agp_ntsc");
    video_input_standard = pal ? VIDEO_INPUT_PAL : VIDEO_INPUT_NTSC;
    video_input_rf_channel = pal ? 2 : 3;
    video_input_set_emu_time_override(true, 1000);
    banshee_t *b = v3_3500_agp_bios_init(&voodoo_3_3500_agp_device);
    video_input_apply();
    assert(b->pci_regs[0x2c] == 0x1a && b->pci_regs[0x2d] == 0x12 &&
           b->pci_regs[0x2e] == (pal ? 0x61 : 0x60) && b->pci_regs[0x2f] == 0x00);

    const i2c_pins_t pins = { v3_i2c_set, v3_i2c_get_scl, v3_i2c_get_sda, b };
    const uint32_t buf = 0x100000;
    assert(!i2c_start(i2c_gpio_get_bus(b->i2c_ddc), 0x60, 1));
    program_vpx_640x240_ntsc(&pins);
    if (pal) {
        sw_vpx_write_fp(&pins, 0x20, 0);
        sw_vpx_write_fp(&pins, 0x120, 23);
    }
    sw_vpx_write_fp(&pins, 0x21, 0x224); /* Tuner on VIN3. */
    banshee_ext_outl(Video_vidSerialParallelPort, b->vidSerialParallelPort | (1u << 28), b);
    banshee_ext_outl(Video_vidInAddr0, buf, b);
    banshee_ext_outl(Video_vidInStride, VIDEO_INPUT_WIDTH * 2u, b);
    banshee_ext_outl(Video_vidInFormat, (1u << 14) | (6u << 1), b);

    assert(sw_tuner_status(&pins) == 0x80);
    memset(b->svga.vram + buf, 0, VIDEO_INPUT_WIDTH * 2u);
    banshee_vmi_poll(b);
    /* Untuned RF still captures live snow into VMI buffers so the overlay flips,
       while vpx.signal stays false for autoscan. */
    assert(!b->vpx.signal && b->vmi_last_buf == 0);
    bool snow_nonzero = false;
    for (size_t i = 0; i < VIDEO_INPUT_WIDTH * 2u; i++) {
        if (b->svga.vram[buf + i] != 0) {
            snow_nonzero = true;
            break;
        }
    }
    assert(snow_nonzero);
    sw_msp_write(&pins, 0x10, 0x20, 1);
    assert(sw_msp_read(&pins, 0x11, 0x7e) == 0);

    if (pal) /* 48.25 MHz + 38.9 MHz IF. Control bytes first. */
        sw_tuner_write(&pins, (const uint8_t[]) { 0x8e, 0xa0, 0x05, 0x72 }, 4);
    else /* 61.25 MHz + 45.75 MHz IF. Divider bytes first. */
        sw_tuner_write(&pins, (const uint8_t[]) { 0x06, 0xb0, 0x8e, 0xa0 }, 4);
    video_input_set_emu_time_override(true, 2023);
    assert(sw_tuner_status(&pins) == 0x00);
    video_input_set_emu_time_override(true, 2024);
    assert(sw_tuner_status(&pins) == 0x42);

    /* Let channel-switch lock-in trouble settle over 18 fields, then check clean video. */
    for (int f = 0; f < 18; f++)
        banshee_vmi_poll(b);
    const unsigned odd = b->vin_odd;
    banshee_vmi_poll(b);
    assert(b->vpx.signal && b->vpx.pal == pal && b->vmi_last_buf == 0);
    assert(memcmp(b->svga.vram + buf, g_pattern_uyvy + odd * VIDEO_INPUT_WIDTH * 2u, VIDEO_INPUT_WIDTH * 2u) == 0);
    sw_msp_write(&pins, 0x10, 0x20, 1);
    assert(sw_msp_read(&pins, 0x11, 0x7e) == (pal ? 3 : 2));
    sw_msp_write(&pins, 0x12, 0x0a, 0x0220);
    sw_msp_write(&pins, 0x12, 0x0d, 0x1900);
    sw_msp_write(&pins, 0x12, 0x07, 0x4000);
    int16_t audio[16 * 2] = { 0 };
    g_line_in_mix(audio, 16, 48000, g_line_in_priv);
    assert(audio[30] == 4000 && audio[31] == -2000);

    /* A partial divider leaves the current channel, including AFC, intact. */
    sw_tuner_write(&pins, (const uint8_t[]) { 0x07 }, 1);
    assert(sw_tuner_status(&pins) == 0x42);
    sw_tuner_write(&pins, (const uint8_t[]) { 0x07, 0x10, 0x8e }, 3);
    video_input_set_emu_time_override(true, 3200);
    assert(sw_tuner_status(&pins) == 0x40);
    memset(b->svga.vram + buf, 0, VIDEO_INPUT_WIDTH * 2u);
    banshee_vmi_poll(b);
    assert(!b->vpx.signal);
    snow_nonzero = false;
    for (size_t i = 0; i < VIDEO_INPUT_WIDTH * 2u; i++) {
        if (b->svga.vram[buf + i] != 0) {
            snow_nonzero = true;
            break;
        }
    }
    assert(snow_nonzero);
    memset(audio, 0, sizeof(audio));
    g_line_in_mix(audio, 16, 48000, g_line_in_priv);
    assert(audio[0] == 0 && audio[31] == 0);

    sw_vpx_write_fp(&pins, 0x21, 0x225); /* Composite on VIN2. */
    for (int f = 0; f < 19; f++)
        banshee_vmi_poll(b);
    assert(b->vpx.signal && b->svga.vram[buf] == g_pattern_uyvy[0]);

    /* A valid PLL stays locked after the VM's source is disconnected. */
    sw_tuner_write(&pins, (const uint8_t[]) { 0x8c, 0xa0, pal ? 0x06 : 0x08, pal ? 0xcf : 0x5c }, 4);
    video_input_set_emu_time_override(true, 4480);
    assert(sw_tuner_status(&pins) == 0x42); /* 50 kHz reference step. */
    video_input_shutdown();
    assert(sw_tuner_status(&pins) == 0x40);

    banshee_close(b);
    video_input_set_emu_time_override(false, 0);
    video_input_rf_channel = 0;
    video_input_standard = VIDEO_INPUT_NTSC;
}

/* FM radio on the NTSC boards' FM1236, the way 3dfxV3TV.sys tunes it: FM
   mode (P2) on the low band with a 62.5 kHz step and 10.7 MHz IF, the field
   strength in the status ADC, then MSP autodetection and STATUS. */
static void
test_voodoo3_fm_radio(const char *bios)
{
    strcpy(g_cfg_bios, bios);
    video_input_standard = VIDEO_INPUT_NTSC;
    video_input_set_emu_time_override(true, 1000);

    memset(fm_radio_stations, 0, sizeof(fm_radio_stations));
    fm_radio_stations[0] = (fm_radio_station_t) { .freq_khz = 95500, .source = FM_RADIO_SOURCE_TONE, .stereo = false };
    fm_radio_stations[1] = (fm_radio_station_t) { .freq_khz = 101100, .source = FM_RADIO_SOURCE_TONE, .stereo = true };
    strcpy(fm_radio_stations[1].path, "1000");
    fm_radio_station_count = 2;
    fm_radio_apply();

    banshee_t *b = v3_3500_agp_bios_init(&voodoo_3_3500_agp_device);
    video_input_apply();
    assert(b->tuner);

    const i2c_pins_t pins = { v3_i2c_set, v3_i2c_get_scl, v3_i2c_get_sda, b };
    assert(sw_tuner_status(&pins) == 0x80);

    /* 87.5 MHz: (875 * 8 + 856) / 5 = 1571, 87.4875 MHz. No station. */
    sw_tuner_write(&pins, (const uint8_t[]) { 0xce, 0xac, 0x06, 0x23 }, 4);
    video_input_set_emu_time_override(true, 3000);
    assert(sw_tuner_status(&pins) == 0x60);
    sw_tuner_write(&pins, (const uint8_t[]) { 0x8e, 0xa5 }, 2);
    sw_msp_write(&pins, 0x10, 0x20, 1);
    assert(sw_msp_read(&pins, 0x11, 0x7e) == 0); /* no TV carrier in FM mode */
    assert(sw_msp_read(&pins, 0x11, 0x200) == 0);

    /* Untuned FM produces audible interstation static once SCART1 is unmuted. */
    sw_msp_write(&pins, 0x12, 0x0a, 0x0320);
    sw_msp_write(&pins, 0x12, 0x07, 0x7303);
    int16_t audio[480 * 2] = { 0 };
    g_line_in_mix(audio, 480, 48000, g_line_in_priv);
    int static_peak = 0;
    for (int i = 0; i < 480 * 2; i++)
        static_peak = abs(audio[i]) > static_peak ? abs(audio[i]) : static_peak;
    assert(static_peak > 500);

    /* 101.1 MHz: divider 1788 (6FCh), 101.05 MHz, 50 kHz low: full strength. */
    sw_tuner_write(&pins, (const uint8_t[]) { 0xce, 0xac, 0x06, 0xfc }, 4);
    video_input_set_emu_time_override(true, 5000);
    assert(sw_tuner_status(&pins) == 0x64);
    /* P0 selects AFC. Tuning 50 kHz low raises the centre code from 2 to 3. */
    sw_tuner_write(&pins, (const uint8_t[]) { 0x8e, 0xa5 }, 2);
    assert(sw_tuner_status(&pins) == 0x6b);

    /* Autodetection does not find FM radio; STATUS shows the pilot. */
    sw_msp_write(&pins, 0x10, 0x20, 1);
    assert(sw_msp_read(&pins, 0x11, 0x7e) == 0);
    assert(sw_msp_read(&pins, 0x11, 0x200) == 0x0040);
    sw_msp_write(&pins, 0x10, 0x20, MSP3405D_STD_FM_RADIO);
    assert(b->msp.dem[MSP3405D_DEM_STANDARD] == MSP3405D_STD_FM_RADIO);
    assert(sw_msp_read(&pins, 0x13, 0x18) == 0x7f00);

    /* The tone reaches SCART1 at 0 dB (7303h, as the driver unmutes). */
    sw_msp_write(&pins, 0x12, 0x0a, 0x0320);
    sw_msp_write(&pins, 0x12, 0x07, 0x7303);
    memset(audio, 0, sizeof(audio));
    g_line_in_mix(audio, 480, 48000, g_line_in_priv);
    int peak_l = 0;
    int peak_r = 0;
    for (int i = 0; i < 480; i++) {
        peak_l = abs(audio[i * 2]) > peak_l ? abs(audio[i * 2]) : peak_l;
        peak_r = abs(audio[i * 2 + 1]) > peak_r ? abs(audio[i * 2 + 1]) : peak_r;
    }
    assert(peak_l > 3500 && peak_l <= 4200);
    assert(peak_r > 3500 && peak_r <= 4200);

    /* 95.5 MHz is mono: no pilot. */
    sw_tuner_write(&pins, (const uint8_t[]) { 0xce, 0xac, 0x06, 0xa3 }, 4);
    video_input_set_emu_time_override(true, 7000);
    assert(sw_tuner_status(&pins) == 0x64);
    sw_tuner_write(&pins, (const uint8_t[]) { 0x8e, 0xa5 }, 2);
    sw_msp_write(&pins, 0x10, 0x20, 1);
    assert(sw_msp_read(&pins, 0x11, 0x200) == 0);

    /* Back to TV: the radio is off the air. */
    sw_tuner_write(&pins, (const uint8_t[]) { 0x06, 0xb0, 0x8e, 0xa0 }, 4);
    memset(audio, 0, sizeof(audio));
    g_line_in_mix(audio, 480, 48000, g_line_in_priv);
    assert(audio[0] == 0 && audio[2] == 0);

    banshee_close(b);
    fm_radio_station_count = 0;
    fm_radio_apply();
    video_input_set_emu_time_override(false, 0);
    printf("test_voodoo3_fm_radio(%s): PASSED\n", bios);
}

/* Two TV stations on the NTSC board: US channel 3 (61.25 MHz) has station A,
   channel 4 (67.25 MHz) station B. Each channel gives its own station's
   picture and sound; 64.25 MHz, between them, gives nothing. */
static void
v3_tune_and_check(banshee_t *b, const i2c_pins_t *pins, uint16_t divider, uint64_t *now, int station)
{
    const uint32_t buf = 0x100000;
    const size_t   row = VIDEO_INPUT_WIDTH * 2u;

    sw_tuner_write(pins, (const uint8_t[]) { divider >> 8, divider & 0xff, 0x8e, 0xa0 }, 4);
    *now += 2000;
    video_input_set_emu_time_override(true, *now);
    assert(sw_tuner_status(pins) == (station >= 0 ? 0x42 : 0x40));

    memset(b->svga.vram + buf, 0, row);
    banshee_vmi_poll(b);
    if (station >= 0) {
        /* First field after switching shows lock-in trouble rather than pristine video. */
        assert(memcmp(b->svga.vram + buf, g_station_uyvy[station], row) != 0);
    }
    for (int f = 0; f < 18; f++)
        banshee_vmi_poll(b);
    assert(b->vpx.signal == (station >= 0));
    if (station >= 0) {
        assert(memcmp(b->svga.vram + buf, g_station_uyvy[station], row) == 0);
    } else {
        bool snow_nonzero = false;
        for (size_t i = 0; i < row; i++) {
            if (b->svga.vram[buf + i] != 0) {
                snow_nonzero = true;
                break;
            }
        }
        assert(snow_nonzero);
    }

    sw_msp_write(pins, 0x10, 0x20, 1);
    assert(sw_msp_read(pins, 0x11, 0x7e) == (station >= 0 ? 2 : 0));
    int16_t audio[64 * 2] = { 0 };
    g_line_in_mix(audio, 64, 48000, g_line_in_priv);
    static const int16_t expect[2][2] = { { 3000, -1000 }, { 1000, 2000 } };
    if (station >= 0)
        assert(audio[126] == expect[station][0] && audio[127] == expect[station][1]);
    else
        assert(audio[126] == 0 && audio[127] == 0);
}

static void
test_voodoo3_tv_stations(void)
{
    strcpy(g_cfg_bios, "voodoo3_3500_agp_ntsc");
    video_input_standard = VIDEO_INPUT_NTSC;
    uint64_t now         = 1000;
    video_input_set_emu_time_override(true, now);
    memset(g_station_uyvy[0], 0x40, sizeof(g_station_uyvy[0]));
    memset(g_station_uyvy[1], 0xa0, sizeof(g_station_uyvy[1]));

    memset(tv_stations, 0, sizeof(tv_stations));
    tv_stations[0] = (tv_station_t) { .channel = 3, .source = TV_STATION_SOURCE_FILE };
    strcpy(tv_stations[0].path, "station-a");
    tv_stations[1] = (tv_station_t) { .channel = 4, .source = TV_STATION_SOURCE_FILE };
    strcpy(tv_stations[1].path, "station-b");
    tv_station_count = 2;
    tv_station_apply();
    g_station_opens = 0;

    banshee_t *b = v3_3500_agp_bios_init(&voodoo_3_3500_agp_device);
    video_input_apply();
    const i2c_pins_t pins = { v3_i2c_set, v3_i2c_get_scl, v3_i2c_get_sda, b };
    program_vpx_640x240_ntsc(&pins);
    sw_vpx_write_fp(&pins, 0x21, 0x224); /* Tuner on VIN3. */
    banshee_ext_outl(Video_vidSerialParallelPort, b->vidSerialParallelPort | (1u << 28), b);
    banshee_ext_outl(Video_vidInAddr0, 0x100000, b);
    banshee_ext_outl(Video_vidInStride, VIDEO_INPUT_WIDTH * 2u, b);
    banshee_ext_outl(Video_vidInFormat, (1u << 14) | (6u << 1), b);
    sw_msp_write(&pins, 0x12, 0x0a, 0x0220);
    sw_msp_write(&pins, 0x12, 0x0d, 0x1900);
    sw_msp_write(&pins, 0x12, 0x07, 0x4000);

    /* Programmes open when they are first received. */
    assert(g_station_opens == 0);
    v3_tune_and_check(b, &pins, 0x06b0, &now, 0); /* 107 MHz: channel 3 */
    assert(g_station_opens == 1);
    v3_tune_and_check(b, &pins, 0x0710, &now, 1); /* 113 MHz: channel 4 */
    v3_tune_and_check(b, &pins, 0x06e0, &now, -1); /* 110 MHz: between */
    v3_tune_and_check(b, &pins, 0x06b0, &now, 0);
    assert(g_station_opens == 2);

    /* Composite still has the VM's video input. */
    sw_vpx_write_fp(&pins, 0x21, 0x225);
    for (int f = 0; f < 19; f++)
        banshee_vmi_poll(b);
    assert(b->vpx.signal && b->svga.vram[0x100000] == g_pattern_uyvy[0]);
    sw_vpx_write_fp(&pins, 0x21, 0x224);

    /* A station can carry the video input; the others go off the air when
       the list changes. The video input off, the station list keeps the
       card's capture active. */
    tv_stations[0].source = TV_STATION_SOURCE_VIDEO_INPUT;
    tv_station_count      = 1;
    tv_station_apply();
    v3_tune_and_check(b, &pins, 0x0710, &now, -1);
    sw_tuner_write(&pins, (const uint8_t[]) { 0x06, 0xb0, 0x8e, 0xa0 }, 4);
    now += 2000;
    video_input_set_emu_time_override(true, now);
    assert(sw_tuner_status(&pins) == 0x42);
    for (int f = 0; f < 18; f++)
        banshee_vmi_poll(b);
    const unsigned odd = b->vin_odd;
    memset(b->svga.vram + 0x100000, 0, VIDEO_INPUT_WIDTH * 2u);
    banshee_vmi_poll(b);
    assert(b->vpx.signal);
    assert(memcmp(b->svga.vram + 0x100000, g_pattern_uyvy + odd * VIDEO_INPUT_WIDTH * 2u, VIDEO_INPUT_WIDTH * 2u) == 0);

    banshee_close(b);
    tv_station_count = 0;
    tv_station_apply();
    video_input_set_emu_time_override(false, 0);
    printf("test_voodoo3_tv_stations: PASSED\n");
}

/* The board's tuner receives only its own RF systems: the FM1236 M and N,
   the FI1216 B/G/H and the Voodoo3 PAL's D/K. The MSP's autodetect follows
   the station's sound carrier. */
static void
test_voodoo3_tuner_system(bool pal_board, int standard, int rf_channel, uint32_t station_khz,
                          uint32_t if_khz, bool receives, uint8_t afc_code, uint16_t msp_code)
{
    strcpy(g_cfg_bios, pal_board ? "voodoo3_3500_agp_pal" : "voodoo3_3500_agp_ntsc");
    video_input_standard = standard;
    video_input_rf_channel = rf_channel ? rf_channel : video_input_rf_default_channel(standard);
    video_input_set_emu_time_override(true, 1000);
    banshee_t *b = v3_3500_agp_bios_init(&voodoo_3_3500_agp_device);
    video_input_apply();

    const i2c_pins_t pins = { v3_i2c_set, v3_i2c_get_scl, v3_i2c_get_sda, b };
    program_vpx_640x240_ntsc(&pins);
    if (video_input_standard_is_50hz(standard)) {
        sw_vpx_write_fp(&pins, 0x20, 0);
        sw_vpx_write_fp(&pins, 0x120, 23);
    }
    sw_vpx_write_fp(&pins, 0x21, 0x224); /* Tuner on VIN3. */
    banshee_ext_outl(Video_vidSerialParallelPort, b->vidSerialParallelPort | (1u << 28), b);
    banshee_ext_outl(Video_vidInAddr0, 0x100000, b);
    banshee_ext_outl(Video_vidInStride, VIDEO_INPUT_WIDTH * 2u, b);
    banshee_ext_outl(Video_vidInFormat, (1u << 14) | (6u << 1), b);
    assert(sw_tuner_status(&pins) == 0x80);

    const uint32_t lo_khz  = station_khz + if_khz;
    const uint16_t divider = (uint16_t) ((lo_khz * 2u + 62u) / 125u);
    const uint8_t  band    = (station_khz < 160000) ? 0xa0 : 0x30;
    sw_tuner_write(&pins, (const uint8_t[]) { 0x8e, band, divider >> 8, divider & 0xff }, 4);
    video_input_set_emu_time_override(true, 3000);
    assert(sw_tuner_status(&pins) == (receives ? (0x40 | afc_code) : 0x40));

    banshee_vmi_poll(b);
    assert(b->vpx.signal == receives);
    sw_msp_write(&pins, 0x10, 0x20, 1);
    assert(sw_msp_read(&pins, 0x11, 0x7e) == (receives ? msp_code : 0));

    banshee_close(b);
    video_input_set_emu_time_override(false, 0);
    video_input_rf_channel = 0;
    video_input_standard = VIDEO_INPUT_NTSC;
}

static void
test_voodoo3_tuner_systems(void)
{
    /* NTSC board: Argentina's PAL-N and Japan's J1 (at the US IF); not B. */
    test_voodoo3_tuner_system(false, VIDEO_INPUT_PAL_N, 0, 61250, 45750, true, 2, 2);
    test_voodoo3_tuner_system(false, VIDEO_INPUT_NTSC_M_JP, 0, 91250, 45750, true, 2, 2);
    test_voodoo3_tuner_system(false, VIDEO_INPUT_PAL_B, 0, 55250, 45750, false, 0, 0);
    /* PAL board: UHF 36 in G and SECAM G; not I or L. */
    test_voodoo3_tuner_system(true, VIDEO_INPUT_PAL_G, 0, 591250, 38900, true, 2, 3);
    test_voodoo3_tuner_system(true, VIDEO_INPUT_SECAM_G, 0, 591250, 38900, true, 2, 3);
    test_voodoo3_tuner_system(true, VIDEO_INPUT_PAL_I, 0, 591250, 38900, false, 0, 0);
    test_voodoo3_tuner_system(true, VIDEO_INPUT_SECAM_L, 0, 591250, 38900, false, 0, 0);
    /* Voodoo3 3500 PAL with AmigaSport 3.0's 3dfxV3TV.sys and China's table:
       DS-1 is saved as 49.5 MHz and programs 059Ah for its 40.125 MHz IF;
       DS-13 is saved as 471.25 MHz and programs 1FF6h for the same IF.
       DS-1 sits 250 kHz below its station, at the low edge of AFC code 0. */
    test_voodoo3_tuner_system(true, VIDEO_INPUT_PAL_DK, 1, 49500, 40125, true, 0, 9);
    test_voodoo3_tuner_system(true, VIDEO_INPUT_PAL_DK, 13, 471250, 40125, true, 2, 9);
    printf("test_voodoo3_tuner_systems: PASSED\n");
}

/* ---- Cirrus GD5446 / GD5480 I2C & CRTC helpers ---- */
static void cl_wr_sr(gd54xx_t *g, uint8_t idx, uint8_t val) { gd54xx_out(0x3c4, idx, g); gd54xx_out(0x3c5, val, g); }
static uint8_t cl_rd_sr(gd54xx_t *g, uint8_t idx) { gd54xx_out(0x3c4, idx, g); return gd54xx_in(0x3c5, g); }
static void cl_wr_cr(gd54xx_t *g, uint8_t idx, uint8_t val) { gd54xx_out(0x3d4, idx, g); gd54xx_out(0x3d5, val, g); }
static uint8_t cl_rd_cr(gd54xx_t *g, uint8_t idx) { gd54xx_out(0x3d4, idx, g); return gd54xx_in(0x3d5, g); }
static void cl_wr_gr(gd54xx_t *g, uint8_t idx, uint8_t val) { gd54xx_out(0x3ce, idx, g); gd54xx_out(0x3cf, val, g); }
static uint8_t cl_rd_gr(gd54xx_t *g, uint8_t idx) { gd54xx_out(0x3ce, idx, g); return gd54xx_in(0x3cf, g); }

static void
cl_i2c_set(void *ctx, bool scl, bool sda)
{
    uint8_t v = 0x40u; /* DDC2B/I2C mode bit per pvcl.c */
    if (scl) v |= 0x01u;
    if (sda) v |= 0x02u;
    cl_wr_sr((gd54xx_t *) ctx, 0x08u, v);
}
static bool cl_i2c_get_scl(void *ctx) { return (cl_rd_sr((gd54xx_t *) ctx, 0x08u) & 0x04u) != 0u; }
static bool cl_i2c_get_sda(void *ctx) { return (cl_rd_sr((gd54xx_t *) ctx, 0x08u) & 0x80u) != 0u; }

static void
test_cirrus_gd5446(void)
{
    /* Verify CR25 = 0x22 (Rev A) and 0x23 (Rev B), CR27 = 0xb8, SR0F/SR17 */
    g_cfg_memory   = 4;
    g_cfg_revision = 0x22;
    g_cfg_vpx      = 1;
    gd54xx_t *g    = gd54xx_init(&gd5446_pci_device);
    assert(g->vpx_present);
    cl_wr_sr(g, 0x06u, 0x12u); /* Unlock */
    assert(cl_rd_cr(g, 0x27u) == CIRRUS_ID_CLGD5446);
    assert(cl_rd_cr(g, 0x25u) == 0x22u);
    gd54xx_close(g);

    g_cfg_revision = 0x23;
    g              = gd54xx_init(&gd5446_pci_device);
    cl_wr_sr(g, 0x06u, 0x12u);
    assert(cl_rd_cr(g, 0x25u) == 0x23u);
    assert((cl_rd_sr(g, 0x0fu) & 0x98u) == 0x98u); /* 4 MB */
    assert((cl_rd_sr(g, 0x17u) & 0x82u) == 0x00u);
    video_input_sync_active();

    i2c_pins_t pins = { cl_i2c_set, cl_i2c_get_scl, cl_i2c_get_sda, g };
    program_vpx_640x240_ntsc(&pins);
    sw_vpx_write_fp(&pins, 0x21, 0x225); /* Composite on VIN2. */

    /* Configure GD5446 V-Port capture:
     * Buf1 = 0x100000 (dword 0x40000), Buf2 = 0x200000 (dword 0x80000)
     * Pitch = 1280 bytes = 160 qwords (0xA0)
     * Auto-switch CR5E[5:4] = 10b, V-Port IRQ enabled (CR3F = 0x22, GR17 = 0x04) */
    cl_wr_cr(g, 0x3au, 0x00u);
    cl_wr_cr(g, 0x3bu, 0x00u);
    cl_wr_cr(g, 0x3cu, 0x04u);
    cl_wr_cr(g, 0x59u, 0x00u);
    cl_wr_cr(g, 0x5au, 0x00u);
    cl_wr_cr(g, 0x58u, 0x08u);
    cl_wr_cr(g, 0x3du, 160u);
    cl_wr_cr(g, 0x5eu, 0x20u);
    cl_wr_cr(g, 0x50u, 0x0bu); /* 8-bit double-edge, rising/falling HREF */
    cl_wr_cr(g, 0x51u, 0x08u); /* Capture enable, YUV16 */
    cl_wr_cr(g, 0x57u, 240u);  /* Max height = 240 */
    cl_wr_gr(g, 0x17u, 0x04u); /* Enable INTA# */
    cl_wr_cr(g, 0x3fu, 0x22u); /* VREF IRQ source + enable */

    /* VREF rising edge -> captures into Buf2 (0x200000), toggles cur_buf -> 1 */
    gd54xx_vport_poll(g);
    assert((cl_rd_cr(g, 0x3fu) & 0x80u) != 0u);
    assert((cl_rd_gr(g, 0x17u) & 0x10u) != 0u);
    assert(g_pci_irq_state == 1);
    assert(memcmp(g->svga.vram + 0x200000u + 5u * 1280u,
                  g_pattern_uyvy + (2u * 5u + 0u) * 1280u, 1280u) == 0);
    /* Overlay now displays Buf2 (0x200000 -> dword 0x80000) */
    assert(g->svga.overlay.addr == 0x80000u);

    /* Clear V-Port IRQ via CR3F[1] = 0 */
    cl_wr_cr(g, 0x3fu, 0x20u);
    assert((cl_rd_gr(g, 0x17u) & 0x10u) == 0u);
    assert(g_pci_irq_state == 0);

    /* VREF falling edge -> VREF = 0 */
    gd54xx_vport_poll(g);
    assert((cl_rd_cr(g, 0x3fu) & 0x80u) == 0u);

    /* Next field -> captures into Buf1 (0x100000) */
    gd54xx_vport_poll(g);
    assert(memcmp(g->svga.vram + 0x100000u + 5u * 1280u,
                  g_pattern_uyvy + (2u * 5u + 1u) * 1280u, 1280u) == 0);
    assert(g->svga.overlay.addr == 0x40000u);

    /* Test Y-only capture + horizontal/vertical 1/2 reduction + clipping */
    gd54xx_vport_poll(g); /* falling */
    cl_wr_cr(g, 0x5eu, 0x00u); /* Fixed Buf2 capture */
    cl_wr_cr(g, 0x51u, 0x0fu); /* Y-only */
    cl_wr_cr(g, 0x52u, 0x01u); /* Keep every 2nd pixel pair */
    cl_wr_cr(g, 0x53u, 0x01u); /* Keep every 2nd line */
    cl_wr_cr(g, 0x54u, 4u);    /* HDelay = 4 pixels */
    cl_wr_cr(g, 0x56u, 2u);    /* VDelay = 2 lines */
    cl_wr_cr(g, 0x57u, 10u);   /* Max height = 10 lines */
    memset(g->svga.vram + 0x200000u, 0, 1280u * 12u);
    gd54xx_vport_poll(g);
    assert(g->svga.vram[0x200000u + 0u] == g_pattern_uyvy[(2u * 2u + 0u) * 1280u + 4u * 2u + 1u]);
    assert(g->svga.vram[0x200000u + 1u] == g_pattern_uyvy[(2u * 2u + 0u) * 1280u + 4u * 2u + 3u]);

    gd54xx_close(g);
    printf("test_cirrus_gd5446: PASSED\n");
}

static void
test_cirrus_gd5480(void)
{
    g_cfg_memory = 4;
    g_cfg_vpx    = 1;
    gd54xx_t *g  = gd54xx_init(&gd5480_pci_device);
    assert(g->vpx_present);
    cl_wr_sr(g, 0x06u, 0x12u);
    assert(cl_rd_cr(g, 0x27u) == CIRRUS_ID_CLGD5480);

    /* Verify ROM-backed PCI subsystem ID bytes 0x2c..0x2f */
    g->bios_rom.rom[0x7ffc] = 0x13u;
    g->bios_rom.rom[0x7ffd] = 0x10u;
    g->bios_rom.rom[0x7ffe] = 0x80u;
    g->bios_rom.rom[0x7fff] = 0x54u;
    assert(cl_pci_read(0, 0x2c, 1, g) == 0x13u);
    assert(cl_pci_read(0, 0x2d, 1, g) == 0x10u);
    assert(cl_pci_read(0, 0x2e, 1, g) == 0x80u);
    assert(cl_pci_read(0, 0x2f, 1, g) == 0x54u);

    video_input_sync_active();
    i2c_pins_t pins = { cl_i2c_set, cl_i2c_get_scl, cl_i2c_get_sda, g };
    program_vpx_640x240_ntsc(&pins);
    sw_vpx_write_fp(&pins, 0x21, 0x225); /* Composite on VIN2. */

    /* Independent addressing (CR66[6]=1), CB1=0x100000, CB2=0x200000, CB3=0x300000
     * Dword pitch = 1280/4 = 320 (0x140 -> CR67=0x40, CR66[4]=1; CR6B=0x40, CR6A[4]=1) */
    cl_wr_cr(g, 0x59u, 0x00u); cl_wr_cr(g, 0x5au, 0x00u); cl_wr_cr(g, 0x58u, 0x04u); /* CB1=0x100000 */
    cl_wr_cr(g, 0x64u, 0x00u); cl_wr_cr(g, 0x65u, 0x00u); cl_wr_cr(g, 0x66u, 0x58u); /* CB2=0x200000, ind=1, off[8]=1 */
    cl_wr_cr(g, 0x67u, 0x40u); /* CB1/2 offset = 320 dwords = 1280 bytes */
    cl_wr_cr(g, 0x68u, 0x00u); cl_wr_cr(g, 0x69u, 0x00u); cl_wr_cr(g, 0x6au, 0x1cu); /* CB3=0x300000, off[8]=1 */
    cl_wr_cr(g, 0x6bu, 0x40u); /* CB3 offset = 320 dwords */
    cl_wr_cr(g, 0x6fu, 0x03u); /* Enable CB2 and CB3 */
    cl_wr_cr(g, 0x50u, 0x09u); /* CCIR601 + double-edge */
    cl_wr_cr(g, 0x51u, 0x08u); /* Capture enable, YUV16 */
    cl_wr_cr(g, 0x57u, 200u);  /* Max height = 200 */
    cl_wr_gr(g, 0x17u, 0x04u); /* Enable INTA# */

    gd54xx_vport_poll(g);
    assert(cl_rd_cr(g, 0x6eu) == 200u); /* Capture line readback */
    assert((cl_rd_cr(g, 0x62u) & 0x01u) != 0u); /* CR62 VREF IRQ pending */
    assert(g_pci_irq_state == 1);
    assert(memcmp(g->svga.vram + 0x100000u + 10u * 1280u,
                  g_pattern_uyvy + (2u * 10u + 0u) * 1280u, 1280u) == 0);

    /* W1C CR62[0] clears IRQ */
    cl_wr_cr(g, 0x62u, 0x01u);
    assert((cl_rd_cr(g, 0x62u) & 0x01u) == 0u);
    assert(g_pci_irq_state == 0);

    /* Next field goes to CB2 (0x200000) */
    gd54xx_vport_poll(g); /* falling */
    gd54xx_vport_poll(g); /* rising -> CB2 */
    assert(memcmp(g->svga.vram + 0x200000u + 10u * 1280u,
                  g_pattern_uyvy + (2u * 10u + 1u) * 1280u, 1280u) == 0);

    /* Next field goes to CB3 (0x300000) */
    gd54xx_vport_poll(g); /* falling */
    gd54xx_vport_poll(g); /* rising -> CB3 */
    assert(memcmp(g->svga.vram + 0x300000u + 10u * 1280u,
                  g_pattern_uyvy + (2u * 10u + 0u) * 1280u, 1280u) == 0);

    /* Test vertical flip (CR66[7]=1) on CB1 */
    cl_wr_cr(g, 0x6fu, 0x00u); /* Only CB1 */
    cl_wr_cr(g, 0x66u, 0xd4u); /* vflip=1, ind=1, off[8]=1, addr[21:18]=0x4 */
    cl_wr_cr(g, 0x5au, 0x00u); cl_wr_cr(g, 0x59u, 0x00u); /* CB1 = 0x100000 (last line) */
    cl_wr_cr(g, 0x57u, 4u); /* 4 lines: writes 0x100000, 0x100000-1280, ... */
    gd54xx_vport_poll(g); /* falling */
    gd54xx_vport_poll(g); /* rising */
    assert(memcmp(g->svga.vram + 0x100000u - 1280u,
                  g_pattern_uyvy + (2u * 1u + 1u) * 1280u, 1280u) == 0);

    gd54xx_close(g);
    printf("test_cirrus_gd5480: PASSED\n");
}

static uint8_t
sw_px0002_read(const i2c_pins_t *p, uint8_t reg)
{
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x8eu));
    assert(sw_i2c_write_byte(p, reg));
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x8fu));
    const uint8_t v = sw_i2c_read_byte(p, false);
    sw_i2c_stop(p);
    return v;
}

static void
sw_px0002_write(const i2c_pins_t *p, uint8_t reg, uint8_t val)
{
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x8eu));
    assert(sw_i2c_write_byte(p, reg));
    assert(sw_i2c_write_byte(p, val));
    sw_i2c_stop(p);
}

static bool
pxi2c_write_byte(const i2c_pins_t *p, uint8_t b, bool is_read_addr)
{
    for (int i = 7; i >= 0; --i) {
        const bool bit = ((b >> i) & 1u) != 0u;
        p->set(p->ctx, false, bit);
        p->set(p->ctx, true, bit);
        p->set(p->ctx, false, bit);
    }
    p->set(p->ctx, false, true);
    const bool ack = !p->get_sda(p->ctx); /* PXI2C samples ACK while SCL == 0 */
    p->set(p->ctx, true, true);
    p->set(p->ctx, false, true);
    if (ack && !is_read_addr)
        assert(p->get_sda(p->ctx));
    return ack;
}

static uint8_t
pxi2c_read_byte(const i2c_pins_t *p, bool ack)
{
    uint8_t v = 0;
    for (int i = 7; i >= 0; --i) {
        if (p->get_sda(p->ctx)) /* PXI2C samples SDA while SCL == 0 */
            v |= (uint8_t) (1u << i);
        p->set(p->ctx, true, true);
        p->set(p->ctx, false, true);
    }
    if (ack) {
        p->set(p->ctx, false, false);
        p->set(p->ctx, true, false);
        p->set(p->ctx, false, false);
        p->set(p->ctx, false, true);
    } else {
        p->set(p->ctx, false, true);
        assert(p->get_sda(p->ctx)); /* PXI2C verifies NACK (SDA == 1) while SCL == 0 */
        p->set(p->ctx, true, true);
        p->set(p->ctx, false, true);
    }
    return v;
}

static void
sw_px4072_write_fp(const i2c_pins_t *p, uint16_t reg, uint16_t val)
{
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x86u));
    assert(sw_i2c_write_byte(p, 0x27u));
    assert(sw_i2c_write_byte(p, (uint8_t) (reg >> 8)));
    assert(sw_i2c_write_byte(p, (uint8_t) reg));
    sw_i2c_stop(p);

    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x86u));
    assert(sw_i2c_write_byte(p, 0x28u));
    assert(sw_i2c_write_byte(p, (uint8_t) (val >> 8)));
    assert(sw_i2c_write_byte(p, (uint8_t) val));
    sw_i2c_stop(p);
}

static uint16_t
sw_px4072_read_fp(const i2c_pins_t *p, uint16_t reg)
{
    assert((sw_vpx_read_direct(p, 0x29u) & 4u) == 0u);
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x86u));
    assert(sw_i2c_write_byte(p, 0x26u));
    assert(sw_i2c_write_byte(p, (uint8_t) (reg >> 8)));
    assert(sw_i2c_write_byte(p, (uint8_t) reg));
    sw_i2c_stop(p);

    assert((sw_vpx_read_direct(p, 0x29u) & 4u) == 0u);
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x86u));
    assert(sw_i2c_write_byte(p, 0x28u));
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0x87u));
    const uint8_t hi = sw_i2c_read_byte(p, true);
    const uint8_t lo = sw_i2c_read_byte(p, false);
    sw_i2c_stop(p);
    return (uint16_t) (((uint16_t) hi << 8) | lo);
}

static void
test_cirrus_gd5446_px4072(void)
{
    g_cfg_memory   = 4;
    g_cfg_revision = 0x23;
    g_cfg_vpx      = CL_CAPTURE_PX4072;
    gd54xx_t *g    = gd54xx_init(&gd5446_pci_device);
    assert(g->vpx_present && g->capture_mode == CL_CAPTURE_PX4072);
    cl_wr_sr(g, 0x06u, 0x12u);
    assert(g->overlay.hzoom == 256 && g->overlay.vzoom == 256);
    cl_wr_cr(g, 0x31u, 0x00u);
    cl_wr_cr(g, 0x32u, 0x00u);
    cl_wr_cr(g, 0x3eu, 0x91u);
    assert(g->overlay.hzoom == 256 && g->overlay.vzoom == 256);
    cl_wr_cr(g, 0x3eu, 0x00u);
    video_input_sync_active();

    i2c_pins_t pins = { cl_i2c_set, cl_i2c_get_scl, cl_i2c_get_sda, g };

    /* CL-PX0002 at 0x8E: board type strap bits [7:6] = 00b (PCI TVTap 0x0E) */
    assert((sw_px0002_read(&pins, 0x03u) & 0xc0u) == 0x00u);
    sw_px0002_write(&pins, 0x03u, 0xffu);
    assert(sw_px0002_read(&pins, 0x03u) == 0x3fu);
    assert((sw_px0002_read(&pins, 0x04u) & 0x02u) == 0x02u);

    /* PXI2C.DLL bit-bang timing: read SDA/ACK while SCL == 0 */
    sw_i2c_start(&pins);
    assert(pxi2c_write_byte(&pins, 0x8eu, false));
    assert(pxi2c_write_byte(&pins, 0x03u, false));
    sw_i2c_start(&pins);
    assert(pxi2c_write_byte(&pins, 0x8fu, true));
    assert((pxi2c_read_byte(&pins, false) & 0xc0u) == 0x00u);
    sw_i2c_stop(&pins);

    sw_i2c_start(&pins);
    assert(pxi2c_write_byte(&pins, 0x8eu, false));
    assert(pxi2c_write_byte(&pins, 0x04u, false));
    sw_i2c_start(&pins);
    assert(pxi2c_write_byte(&pins, 0x8fu, true));
    assert((pxi2c_read_byte(&pins, false) & 0x02u) == 0x02u);
    sw_i2c_stop(&pins);

    /* Probe missing Bt82x at 0x88 -> NACK while SCL == 0 and clean STOP */
    sw_i2c_start(&pins);
    assert(!pxi2c_write_byte(&pins, 0x88u, false));
    sw_i2c_stop(&pins);

    /* PXI2C read of CL-PX4072 FP_STATUS (0x29) and FP VERSION (0x0050 -> 0x0400) */
    sw_i2c_start(&pins);
    assert(pxi2c_write_byte(&pins, 0x86u, false));
    assert(pxi2c_write_byte(&pins, 0x29u, false));
    sw_i2c_start(&pins);
    assert(pxi2c_write_byte(&pins, 0x87u, true));
    assert((pxi2c_read_byte(&pins, false) & 4u) == 0u);
    sw_i2c_stop(&pins);

    sw_i2c_start(&pins);
    assert(pxi2c_write_byte(&pins, 0x86u, false));
    assert(pxi2c_write_byte(&pins, 0x26u, false));
    assert(pxi2c_write_byte(&pins, 0x00u, false));
    assert(pxi2c_write_byte(&pins, 0x50u, false));
    sw_i2c_stop(&pins);

    sw_i2c_start(&pins);
    assert(pxi2c_write_byte(&pins, 0x86u, false));
    assert(pxi2c_write_byte(&pins, 0x28u, false));
    sw_i2c_start(&pins);
    assert(pxi2c_write_byte(&pins, 0x87u, true));
    assert(pxi2c_read_byte(&pins, true) == 0x04u);
    assert(pxi2c_read_byte(&pins, false) == 0x00u);
    sw_i2c_stop(&pins);

    /* CL-PX4072 (VPX 3220A) at 0x86 */
    assert(sw_vpx_read_direct(&pins, 0x00u) == 0xecu);
    assert(sw_vpx_read_direct(&pins, 0x01u) == 0x46u);
    assert(sw_vpx_read_direct(&pins, 0x02u) == 0x80u);
    assert((sw_vpx_read_direct(&pins, 0x29u) & 4u) == 0u);
    assert(sw_px4072_read_fp(&pins, 0x50u) == 0x400u);
    vpx3225d_field(&g->vpx, true, VIDEO_INPUT_SECAM_LC, false);
    assert(sw_px4072_read_fp(&pins, 0xf3u) == 0x7c8u);
    assert(sw_px4072_read_fp(&pins, 0xebu) == 312u);
    vpx3225d_field(&g->vpx, true, VIDEO_INPUT_PAL_60, false);
    assert(sw_px4072_read_fp(&pins, 0xf3u) == 0x3d8u);
    assert(sw_px4072_read_fp(&pins, 0xebu) == 262u);
    vpx3225d_field(&g->vpx, false, VIDEO_INPUT_NTSC_M, false);
    assert(sw_px4072_read_fp(&pins, 0xf3u) == 0x020u);

    /* Program CL-PX4072 per PX4072.INI */
    sw_vpx_write_direct(&pins, 0x33u, 0x8eu);
    sw_vpx_write_direct(&pins, 0xe6u, 0x00u);
    sw_vpx_write_direct(&pins, 0xe7u, 0x20u);
    sw_vpx_write_direct(&pins, 0xe8u, 0xf8u);
    sw_vpx_write_direct(&pins, 0xf0u, 0x80u);
    sw_vpx_write_direct(&pins, 0xf1u, 0x09u);
    sw_vpx_write_direct(&pins, 0xf2u, 0x49u);
    sw_px4072_write_fp(&pins, 0x88u, 22u);
    sw_px4072_write_fp(&pins, 0x89u, 240u);
    sw_px4072_write_fp(&pins, 0x8au, 240u);
    sw_px4072_write_fp(&pins, 0x8bu, 0u);
    sw_px4072_write_fp(&pins, 0x8cu, 640u);
    sw_px4072_write_fp(&pins, 0x8du, 640u);
    sw_px4072_write_fp(&pins, 0xf2u, 0x11u); /* 0-IRE mode for bit-exact capture check */
    sw_px4072_write_fp(&pins, 0xf0u, 0x77u);

    cl_wr_cr(g, 0x3au, 0x00u);
    cl_wr_cr(g, 0x3bu, 0x00u);
    cl_wr_cr(g, 0x3cu, 0x04u);
    cl_wr_cr(g, 0x59u, 0x00u);
    cl_wr_cr(g, 0x5au, 0x00u);
    cl_wr_cr(g, 0x58u, 0x08u);
    cl_wr_cr(g, 0x3du, 160u);
    cl_wr_cr(g, 0x5eu, 0x00u); /* Fixed Buf2 (0x200000) */
    cl_wr_cr(g, 0x50u, 0x0bu);
    cl_wr_cr(g, 0x51u, 0x08u);
    cl_wr_cr(g, 0x57u, 240u);

    /* Latch on even field and capture */
    gd54xx_vport_poll(g);
    assert(sw_px4072_read_fp(&pins, 0xebu) == 262u);
    assert(memcmp(g->svga.vram + 0x200000u + 5u * 1280u,
                  g_pattern_uyvy + (2u * 5u + 0u) * 1280u, 1280u) == 0);

    /* CBM_BRI (-28 = 0xE4) adjusts luma */
    gd54xx_vport_poll(g); /* falling */
    sw_vpx_write_direct(&pins, 0xe6u, 0xe4u);
    gd54xx_vport_poll(g); /* rising */
    assert(g->svga.vram[0x200000u + 10u * 1280u + 1u] ==
           g_pattern_uyvy[(2u * 10u + 1u) * 1280u + 1u] - 28u);

    /* Single-field mode per TVTap + 5446VPM.DLL: VLINI1 disables even field,
     * CR58[6] inverts CL-PX4072 active-low ODD FIELD, CR50[7] captures only when FIELD==1. */
    gd54xx_vport_poll(g); /* falling */
    sw_vpx_write_direct(&pins, 0xe6u, 0x00u);
    sw_px4072_write_fp(&pins, 0x89u, 0x800u | 240u);
    sw_px4072_write_fp(&pins, 0xf0u, 0x77u);
    cl_wr_cr(g, 0x58u, 0x48u); /* CR58[6] = 1 */
    cl_wr_cr(g, 0x50u, 0x8bu); /* fmode = 2 (CR50[7] = 1, CR50[2] = 0) */
    memset(g->svga.vram + 0x200000u, 0, 1280u * 20u);
    gd54xx_vport_poll(g); /* rising (even field): CR3F[6] == 0, buffer remains cleared */
    assert((cl_rd_cr(g, 0x3fu) & 0x40u) == 0u);
    assert(g->svga.vram[0x200000u + 5u * 1280u + 1u] == 0u);
    gd54xx_vport_poll(g); /* falling */
    gd54xx_vport_poll(g); /* rising (odd field): CR3F[6] == 1, captures odd field */
    assert((cl_rd_cr(g, 0x3fu) & 0x40u) != 0u);
    assert(memcmp(g->svga.vram + 0x200000u + 5u * 1280u,
                  g_pattern_uyvy + (2u * 5u + 1u) * 1280u, 1280u) == 0);

    /* NTSC-M 7.5 IRE setup pedestal (SDT=0x13) with PX4072.INI defaults (CBM_BRI=0xDF, CBM_CON=0x25):
     * luma should not be crushed and should stay within +/-3 of input, while CBM_BRI=-10 shifts by -10. */
    gd54xx_vport_poll(g); /* falling */
    sw_px4072_write_fp(&pins, 0xf2u, 0x13u);
    sw_vpx_write_direct(&pins, 0xe6u, 0xdfu);
    sw_vpx_write_direct(&pins, 0xe7u, 0x25u);
    gd54xx_vport_poll(g); /* rising (even, skipped) */
    gd54xx_vport_poll(g); /* falling */
    gd54xx_vport_poll(g); /* rising (odd) */
    const uint8_t y_ntsc = g->svga.vram[0x200000u + 10u * 1280u + 1u];
    const uint8_t y_ref  = g_pattern_uyvy[(2u * 10u + 1u) * 1280u + 1u];
    assert(abs((int) y_ntsc - (int) y_ref) <= 3);
    assert(g->svga.vram[0x200000u + 10u * 1280u + 0u] == g_pattern_uyvy[(2u * 10u + 1u) * 1280u + 0u]);
    gd54xx_vport_poll(g); /* falling */
    sw_vpx_write_direct(&pins, 0xe6u, 0xd5u); /* CBM_BRI = 0xDF - 10 */
    gd54xx_vport_poll(g); /* rising (even, skipped) */
    gd54xx_vport_poll(g); /* falling */
    gd54xx_vport_poll(g); /* rising (odd) */
    assert(g->svga.vram[0x200000u + 10u * 1280u + 1u] == (uint8_t) (y_ntsc - 10u));

    /* OENA=0x40 disables output */
    gd54xx_vport_poll(g); /* falling */
    sw_vpx_write_direct(&pins, 0xf2u, 0x40u);
    memset(g->svga.vram + 0x200000u, 0, 1280u);
    gd54xx_vport_poll(g); /* rising */
    assert(g->svga.vram[0x200000u + 1u] == 0u);

    gd54xx_close(g);
    printf("test_cirrus_gd5446_px4072: PASSED\n");
}

/* ---- EDID readback tests over i2c_gpio + i2c_eeprom + vid_ddc ---- */
static void
gpio_i2c_set_cb(void *ctx, bool scl, bool sda)
{
    i2c_gpio_set(ctx, scl ? 1u : 0u, sda ? 1u : 0u);
}

static bool
gpio_i2c_get_scl_cb(void *ctx)
{
    return i2c_gpio_get_scl(ctx) != 0u;
}

static bool
gpio_i2c_get_sda_cb(void *ctx)
{
    return i2c_gpio_get_sda(ctx) != 0u;
}

static void
v3_ddc_set(void *ctx, bool scl, bool sda)
{
    banshee_t *b = (banshee_t *) ctx;
    uint32_t   v = b->vidSerialParallelPort & ~(VIDSERIAL_DDC_DCK_W | VIDSERIAL_DDC_DDA_W);
    v |= VIDSERIAL_DDC_EN;
    if (scl) v |= VIDSERIAL_DDC_DCK_W;
    if (sda) v |= VIDSERIAL_DDC_DDA_W;
    banshee_ext_outl(Video_vidSerialParallelPort, v, b);
}

static bool
v3_ddc_get_scl(void *ctx)
{
    return (banshee_ext_inl(Video_vidSerialParallelPort, ctx) & VIDSERIAL_DDC_DCK_R) != 0u;
}

static bool
v3_ddc_get_sda(void *ctx)
{
    return (banshee_ext_inl(Video_vidSerialParallelPort, ctx) & VIDSERIAL_DDC_DDA_R) != 0u;
}

static void
cl_ddc_plain_set(void *ctx, bool scl, bool sda)
{
    uint8_t v = 0x00u; /* Plain GD5446 without VPX: no SR08 bit 6 needed */
    if (scl) v |= 0x01u;
    if (sda) v |= 0x02u;
    cl_wr_sr((gd54xx_t *) ctx, 0x08u, v);
}

static uint8_t
sim_i2c_read_byte(const i2c_pins_t *p, bool ack)
{
    /* Master changes SCL and SDA simultaneously on bit 0 falling edge and ACK falling edge. */
    uint8_t v = 0;
    for (int i = 7; i >= 0; --i) {
        p->set(p->ctx, true, true);
        if (p->get_sda(p->ctx))
            v |= (uint8_t) (1u << i);
        if (i == 0)
            p->set(p->ctx, false, !ack); /* release/drive ACK on bit 0 falling edge */
        else
            p->set(p->ctx, false, true);
    }
    p->set(p->ctx, true, !ack);
    p->set(p->ctx, false, true); /* release SDA on ACK falling edge */
    return v;
}

static void
read_edid_std(const i2c_pins_t *p, uint8_t *out, size_t n, bool stop_before_read)
{
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0xa0u));
    assert(sw_i2c_write_byte(p, 0x00u));
    if (stop_before_read)
        sw_i2c_stop(p);
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0xa1u));
    for (size_t i = 0; i < n; ++i)
        out[i] = sw_i2c_read_byte(p, i + 1u < n);
    sw_i2c_stop(p);
}

static void
read_edid_pxi2c(const i2c_pins_t *p, uint8_t *out, size_t n)
{
    sw_i2c_start(p);
    assert(pxi2c_write_byte(p, 0xa0u, false));
    assert(pxi2c_write_byte(p, 0x00u, false));
    sw_i2c_start(p);
    assert(pxi2c_write_byte(p, 0xa1u, true));
    for (size_t i = 0; i < n; ++i)
        out[i] = pxi2c_read_byte(p, i + 1u < n);
    sw_i2c_stop(p);
}

static void
read_edid_simultaneous(const i2c_pins_t *p, uint8_t *out, size_t n)
{
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0xa0u));
    assert(sw_i2c_write_byte(p, 0x00u));
    sw_i2c_start(p);
    assert(sw_i2c_write_byte(p, 0xa1u));
    for (size_t i = 0; i < n; ++i)
        out[i] = sim_i2c_read_byte(p, i + 1u < n);
    sw_i2c_stop(p);
}

static void
test_edid_readback(void)
{
    static const uint8_t edid_magic[8] = { 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00 };
    uint8_t             *expected      = NULL;
    const size_t         edid_len      = ddc_create_default_edid(&expected);
    assert(edid_len == 256u);
    assert(memcmp(expected, edid_magic, 8) == 0);
    assert(memcmp(expected + 113, "86Box Monitor", 13) == 0);
    uint8_t sum0 = 0, sum1 = 0;
    for (size_t i = 0; i < 128u; ++i) sum0 += expected[i];
    for (size_t i = 128u; i < 256u; ++i) sum1 += expected[i];
    assert(sum0 == 0u && sum1 == 0u);

    uint8_t got[256];

    /* 1. Standalone i2c_gpio + ddc_init */
    void      *gpio = i2c_gpio_init("test_ddc_edid");
    void      *ddc  = ddc_init(i2c_gpio_get_bus(gpio));
    i2c_pins_t pins = { gpio_i2c_set_cb, gpio_i2c_get_scl_cb, gpio_i2c_get_sda_cb, gpio };
    gpio_i2c_set_cb(gpio, true, true);

    /* Repeated START (SCL=1 sampling) */
    memset(got, 0xaa, sizeof(got));
    read_edid_std(&pins, got, sizeof(got), false);
    assert(memcmp(got, expected, sizeof(got)) == 0);

    /* STOP + START (SCL=1 sampling) */
    memset(got, 0xaa, sizeof(got));
    read_edid_std(&pins, got, sizeof(got), true);
    assert(memcmp(got, expected, sizeof(got)) == 0);

    /* Current-address continuation: read 0..127, STOP, START 0xA1, read 128..255 */
    memset(got, 0xaa, sizeof(got));
    read_edid_std(&pins, got, 128u, false);
    sw_i2c_start(&pins);
    assert(sw_i2c_write_byte(&pins, 0xa1u));
    for (size_t i = 128u; i < 256u; ++i)
        got[i] = sw_i2c_read_byte(&pins, i + 1u < 256u);
    sw_i2c_stop(&pins);
    assert(memcmp(got, expected, sizeof(got)) == 0);

    /* Cirrus PXI2C.DLL (SCL=0 sampling) */
    memset(got, 0xaa, sizeof(got));
    read_edid_pxi2c(&pins, got, sizeof(got));
    assert(memcmp(got, expected, sizeof(got)) == 0);

    /* Simultaneous SCL/SDA transitions on bit 0 and ACK falling edges */
    memset(got, 0xaa, sizeof(got));
    read_edid_simultaneous(&pins, got, sizeof(got));
    assert(memcmp(got, expected, sizeof(got)) == 0);

    /* NACK recovery: probe non-existent 0x55 (0xAA/0xAB), read 0xFF, STOP, then full EDID */
    sw_i2c_start(&pins);
    assert(!sw_i2c_write_byte(&pins, 0xaau));
    sw_i2c_start(&pins);
    assert(!sw_i2c_write_byte(&pins, 0xabu));
    assert(sw_i2c_read_byte(&pins, false) == 0xffu);
    sw_i2c_stop(&pins);
    memset(got, 0xaa, sizeof(got));
    read_edid_std(&pins, got, sizeof(got), false);
    assert(memcmp(got, expected, sizeof(got)) == 0);

    ddc_close(ddc);
    i2c_gpio_close(gpio);

    /* 2. Voodoo3 3500 TV DDC bus */
    g_cfg_memory = 16;
    snprintf(g_cfg_bios, sizeof(g_cfg_bios), "voodoo3_3500_agp_ntsc");
    banshee_t *b      = v3_3500_agp_bios_init(&voodoo_3_3500_agp_device);
    i2c_pins_t v3_ddc = { v3_ddc_set, v3_ddc_get_scl, v3_ddc_get_sda, b };
    memset(got, 0xaa, sizeof(got));
    read_edid_std(&v3_ddc, got, sizeof(got), false);
    assert(memcmp(got, expected, sizeof(got)) == 0);
    banshee_close(b);

    /* 3a. Cirrus GD5446 without VPX (SR08 without bit 6) */
    g_cfg_memory   = 4;
    g_cfg_revision = 0x23;
    g_cfg_vpx      = 0;
    gd54xx_t *g    = gd54xx_init(&gd5446_pci_device);
    cl_wr_sr(g, 0x06u, 0x12u);
    i2c_pins_t cl_plain = { cl_ddc_plain_set, cl_i2c_get_scl, cl_i2c_get_sda, g };
    memset(got, 0xaa, sizeof(got));
    read_edid_std(&cl_plain, got, sizeof(got), false);
    assert(memcmp(got, expected, sizeof(got)) == 0);
    gd54xx_close(g);

    /* 3b. Cirrus GD5446 with CL-PX4072 + CL-PX0002 (SR08 bit 6): EDID + capture chips + EDID */
    g_cfg_vpx = 2;
    g         = gd54xx_init(&gd5446_pci_device);
    cl_wr_sr(g, 0x06u, 0x12u);
    i2c_pins_t cl_vpx = { cl_i2c_set, cl_i2c_get_scl, cl_i2c_get_sda, g };
    memset(got, 0xaa, sizeof(got));
    read_edid_std(&cl_vpx, got, sizeof(got), false);
    assert(memcmp(got, expected, sizeof(got)) == 0);
    sw_i2c_start(&cl_vpx);
    assert(pxi2c_write_byte(&cl_vpx, 0x8eu, false));
    assert(pxi2c_write_byte(&cl_vpx, 0x03u, false));
    sw_i2c_start(&cl_vpx);
    assert(pxi2c_write_byte(&cl_vpx, 0x8fu, true));
    assert((pxi2c_read_byte(&cl_vpx, false) & 0xc0u) == 0x00u);
    sw_i2c_stop(&cl_vpx);
    assert(sw_vpx_read_direct(&cl_vpx, 0x00u) == 0xecu);
    assert(sw_vpx_read_direct(&cl_vpx, 0x01u) == 0x46u);
    assert(sw_vpx_read_direct(&cl_vpx, 0x02u) == 0x80u);
    memset(got, 0xaa, sizeof(got));
    read_edid_std(&cl_vpx, got, sizeof(got), false);
    assert(memcmp(got, expected, sizeof(got)) == 0);
    gd54xx_close(g);

    free(expected);
    printf("test_edid_readback: PASSED\n");
}

static void
test_saa7114_capture(void)
{
    strcpy(g_cfg_bios, "voodoo3_3500_agp_ntsc");
    g_cfg_video_decoder = 1;
    banshee_t *b = v3_3500_agp_bios_init(&voodoo_3_3500_agp_device);
    video_input_sync_active();

    i2c_pins_t pins = { v3_i2c_set, v3_i2c_get_scl, v3_i2c_get_sda, b };
    sw_i2c_start(&pins);
    assert(sw_i2c_write_byte(&pins, SAA7114_I2C_ADDR << 1));
    sw_i2c_stop(&pins);

    const uint32_t buf = 0x100000u;
    banshee_ext_outl(Video_vidInAddr0, buf, b);
    banshee_ext_outl(Video_vidInStride, VIDEO_INPUT_WIDTH * 2u, b);
    banshee_ext_outl(Video_vidInFormat, (1u << 14) | (6u << 1), b);
    banshee_vmi_poll(b);
    assert(memcmp(b->svga.vram + buf, g_pattern_uyvy, VIDEO_INPUT_WIDTH * 2u) == 0);
    assert((banshee_ext_inl(Video_vidInStatusCurrentLine, b) >> 16 & 3u) == 0);

    /* Select AI12, the tuner input on the alternate decoder. */
    sw_i2c_start(&pins);
    assert(sw_i2c_write_byte(&pins, SAA7114_I2C_ADDR << 1));
    assert(sw_i2c_write_byte(&pins, 0x02));
    assert(sw_i2c_write_byte(&pins, 0x01));
    sw_i2c_stop(&pins);
    memset(b->svga.vram + buf, 0, VIDEO_INPUT_WIDTH * 2u);
    banshee_vmi_poll(b);
    bool saa_snow = false;
    for (size_t i = 0; i < VIDEO_INPUT_WIDTH * 2u; i++) {
        if (b->svga.vram[buf + i] != 0) {
            saa_snow = true;
            break;
        }
    }
    assert(saa_snow);

    video_input_set_emu_time_override(true, 1000);
    sw_tuner_write(&pins, (const uint8_t[]) { 0x06, 0xb0, 0x8e, 0xa0 }, 4);
    video_input_set_emu_time_override(true, 2024);
    for (int f = 0; f < 18; f++)
        banshee_vmi_poll(b);
    banshee_vmi_poll(b);
    assert(memcmp(b->svga.vram + buf, g_pattern_uyvy, VIDEO_INPUT_WIDTH * 2u) == 0);
    video_input_set_emu_time_override(false, 0);

    banshee_close(b);
    g_cfg_video_decoder = 0;
}

static void
test_cirrus_direct_accupak(void)
{
    g_cfg_vpx = CL_CAPTURE_DIRECT;
    gd54xx_t *g = gd54xx_init(&gd5446_pci_device);
    cl_wr_sr(g, 0x06u, 0x12u);
    video_input_sync_active();

    cl_wr_cr(g, 0x58u, 0x08u); /* Buffer 2 at 0x200000. */
    cl_wr_cr(g, 0x3du, 80u);
    cl_wr_cr(g, 0x50u, 0x0bu);
    cl_wr_cr(g, 0x51u, 0x0bu); /* Capture AccuPak. */
    cl_wr_cr(g, 0x57u, 1u);
    gd54xx_vport_poll(g);
    assert((cl_rd_cr(g, 0x3fu) & 0x80u) != 0);
    assert(memcmp(g->svga.vram + 0x200000u, (const uint8_t[]) { 0x20, 0x62, 0x8c, 0x31 }, 4) == 0);

    gd54xx_close(g);
}

/* Scenic/MX2 register access via the same Direct Read/Write interface as the LPB. */
static void
mx2_test_i2c_set(void *ctx, bool scl, bool sda)
{
    scenic_mx2_direct_write(ctx, 0x100060, 0x10 | scl | (sda << 1));
}

static bool
mx2_test_i2c_sda(void *ctx)
{
    return (scenic_mx2_direct_read(ctx, 0x300060) & 8) != 0;
}

static uint8_t
saa7110_test_read(const i2c_pins_t *pins, uint8_t address)
{
    sw_i2c_start(pins);
    assert(sw_i2c_write_byte(pins, address | 1));
    const uint8_t value = sw_i2c_read_byte(pins, false);
    sw_i2c_stop(pins);
    return value;
}

typedef struct mx2_capture_t {
    int     width, height, fields;
    uint8_t line[SCENIC_MX2_MAX_WIDTH * 2];
} mx2_capture_t;

static const uint8_t saa7110_setup[] = { 0x06, 0x18, 0x90, 0, 0x2c, 0x40, 0x46, 0, 0, 0, 0, 0, 0x8b };

static void
saa7110_test_setup(const i2c_pins_t *pins, uint8_t address)
{
    sw_i2c_start(pins);
    assert(sw_i2c_write_byte(pins, address));
    assert(sw_i2c_write_byte(pins, 0x0d));
    for (unsigned i = 0; i < sizeof(saa7110_setup); i++)
        assert(sw_i2c_write_byte(pins, saa7110_setup[i]));
    sw_i2c_stop(pins);
}

static void
mx2_test_frame(void *priv, int width, int height, scenic_mx2_line_fn get_line, void *src)
{
    mx2_capture_t *capture = priv;
    capture->width        = width;
    capture->height       = height;
    capture->fields++;
    get_line(src, 0, capture->line);
}

static void
test_saa7110_capture(void)
{
    mx2_capture_t           capture = { 0 };
    const scenic_mx2_host_t host    = { .priv = &capture, .frame = mx2_test_frame };
    scenic_mx2_t           *mx2     = scenic_mx2_init(&host, 0, SCENIC_MX2_DIGITIZER_SAA7110);
    const i2c_pins_t        pins    = { .set = mx2_test_i2c_set, .get_sda = mx2_test_i2c_sda, .ctx = mx2 };
    pc_timer_t             *field   = last_added_timer;

    assert(scenic_mx2_direct_read(mx2, 0x300500) == 0x40000);
    assert(scenic_mx2_direct_read(mx2, 0x300060) == 0);
    sw_i2c_start(&pins);
    assert(!sw_i2c_write_byte(&pins, 0x9c)); /* SA is strapped high. */
    sw_i2c_stop(&pins);
    assert(saa7110_test_read(&pins, 0x9e) == 0x01);

    video_input_sync_active();
    scenic_mx2_direct_write(mx2, 0x100500, 1);
    field->callback(field->priv);
    assert(capture.fields == 0); /* Outputs are high impedance after reset. */

    /* Write a block starting at MODE, with auto field detection and CCIR gains. */
    saa7110_test_setup(&pins, 0x9e);
    assert(saa7110_test_read(&pins, 0x9e) == 0x21);

    field->callback(field->priv);
    assert(capture.fields == 1 && capture.width == 640 && capture.height == 240);
    assert(memcmp(capture.line, (const uint8_t[]) { 0x20, 0x31, 0x80, 0x32 }, 4) == 0);
    assert(scenic_mx2_direct_read(mx2, 0x300500) == 0x40101);

    scenic_mx2_direct_write(mx2, 0x100500, 0x21);
    video_input_standard = VIDEO_INPUT_PAL;
    video_input_apply();
    field->callback(field->priv);
    assert(saa7110_test_read(&pins, 0x9e) == 0x03);
    assert(capture.fields == 2 && capture.width == 768 && capture.height == 288);
    assert(memcmp(capture.line, (const uint8_t[]) { 0x30, 0x20, 0x30, 0x80 }, 4) == 0);

    video_input_standard = VIDEO_INPUT_SECAM_B;
    video_input_apply();
    field->callback(field->priv);
    assert(saa7110_test_read(&pins, 0x9e) == 0x03);
    assert(capture.fields == 3 && capture.line[1] == 0x80);
    sw_i2c_start(&pins);
    assert(sw_i2c_write_byte(&pins, 0x9e));
    assert(sw_i2c_write_byte(&pins, 0x0d));
    assert(sw_i2c_write_byte(&pins, 0x07)); /* Select SECAM chroma. */
    sw_i2c_stop(&pins);
    field->callback(field->priv);
    assert(capture.fields == 4 && capture.line[1] == 0x20);

    video_input_shutdown();
    assert(!(field->flags & TIMER_ENABLED));
    assert(saa7110_test_read(&pins, 0x9e) == 0x40);
    assert(scenic_mx2_direct_read(mx2, 0x300500) == 0x40021);
    scenic_mx2_reset(mx2);
    assert(saa7110_test_read(&pins, 0x9e) == 0x01);
    scenic_mx2_close(mx2);
    video_input_standard = VIDEO_INPUT_NTSC;
}

static void
mx2_test_lpb_set(void *ctx, bool scl, bool sda)
{
    i2c_gpio_set(ctx, scl, sda);
}

static bool
mx2_test_lpb_sda(void *ctx)
{
    return i2c_gpio_get_sda(ctx);
}

static void
mx2_test_video_in(void *priv, int lines, int line_bytes, scenic_mx2_line_fn get_line, void *src)
{
    mx2_test_frame(priv, line_bytes / 2, lines, get_line, src);
}

static void
test_diamond_saa7110_lpb(void)
{
    mx2_capture_t capture = { 0 };
    void         *gpio    = i2c_gpio_init("Diamond LPB");
    const scenic_mx2_host_t host = {
        .priv           = &capture,
        .i2c_bus        = i2c_gpio_get_bus(gpio),
        .video_in       = mx2_test_video_in,
        .saa7110_on_lpb = 1
    };
    const i2c_pins_t pins = { .set = mx2_test_lpb_set, .get_sda = mx2_test_lpb_sda, .ctx = gpio };
    scenic_mx2_t    *mx2  = scenic_mx2_init(&host, 0, SCENIC_MX2_DIGITIZER_SAA7110);
    pc_timer_t      *field = last_added_timer;

    assert(saa7110_test_read(&pins, 0x9e) == 0x01);
    saa7110_test_setup(&pins, 0x9e);
    video_input_sync_active();
    field->callback(field->priv);
    assert(capture.fields == 1 && capture.width == 640 && capture.height == 240);
    assert(memcmp(capture.line, (const uint8_t[]) { 0x30, 0x20, 0x31, 0x80 }, 4) == 0);
    assert((scenic_mx2_direct_read(mx2, 0x300500) & 1) == 0);

    scenic_mx2_close(mx2);
    sw_i2c_start(&pins);
    assert(!sw_i2c_write_byte(&pins, 0x9e));
    sw_i2c_stop(&pins);
    i2c_gpio_close(gpio);
    video_input_shutdown();
}

static void
test_saa7110_s3live_rf_mux(void)
{
    saa7110_t         dev;
    void             *gpio = i2c_gpio_init("S3Live");
    const i2c_pins_t  pins = { .set = mx2_test_lpb_set, .get_sda = mx2_test_lpb_sda, .ctx = gpio };

    saa7110_init(&dev);
    saa7110_i2c_attach(i2c_gpio_get_bus(gpio), SAA7110_I2C_ADDR, &dev);

    /* RFMK2V.DLL VIDEO1 (Composite 1): R06=00h, R0E bit 0 = 1 -> not RF. */
    sw_i2c_start(&pins);
    assert(sw_i2c_write_byte(&pins, 0x9e));
    assert(sw_i2c_write_byte(&pins, 0x06));
    assert(sw_i2c_write_byte(&pins, 0x00));
    sw_i2c_stop(&pins);
    sw_i2c_start(&pins);
    assert(sw_i2c_write_byte(&pins, 0x9e));
    assert(sw_i2c_write_byte(&pins, 0x0e));
    assert(sw_i2c_write_byte(&pins, 0x19));
    sw_i2c_stop(&pins);
    assert(!saa7110_rf_selected(&dev));

    /* RFMK2V.DLL VIDEO2 (TV Tuner): R06=00h, R0E bit 0 = 0 -> RF. */
    sw_i2c_start(&pins);
    assert(sw_i2c_write_byte(&pins, 0x9e));
    assert(sw_i2c_write_byte(&pins, 0x0e));
    assert(sw_i2c_write_byte(&pins, 0x18));
    sw_i2c_stop(&pins);
    assert(saa7110_rf_selected(&dev));

    /* RFMK2V.DLL SVIDEO: R06=80h (leaves R0E unchanged) -> not RF. */
    sw_i2c_start(&pins);
    assert(sw_i2c_write_byte(&pins, 0x9e));
    assert(sw_i2c_write_byte(&pins, 0x06));
    assert(sw_i2c_write_byte(&pins, 0x80));
    sw_i2c_stop(&pins);
    assert(!saa7110_rf_selected(&dev));

    /* Untuned RF snow outputs active frames while keeping HLCK = 1 (unlocked). */
    saa7110_test_setup(&pins, 0x9e);
    video_input_standard = VIDEO_INPUT_NTSC;
    int width = 0;
    assert(!saa7110_field(&dev, false, false, &width));
    assert(saa7110_snow_field(&dev, false, &width) && width == 640);
    assert(!saa7110_locked(&dev) && (saa7110_test_read(&pins, 0x9e) & 0x40));
    video_input_field_t empty_in = { 0 };
    uint8_t             snow_a[640 * 2], snow_b[640 * 2];
    saa7110_render_line(&dev, &empty_in, 10, 640, true, snow_a);
    assert(saa7110_snow_field(&dev, false, &width) && width == 640);
    saa7110_render_line(&dev, &empty_in, 10, 640, true, snow_b);
    assert(memcmp(snow_a, snow_b, sizeof(snow_a)) != 0);

    saa7110_i2c_detach(i2c_gpio_get_bus(gpio), SAA7110_I2C_ADDR, &dev);
    i2c_gpio_close(gpio);
}

int
main(void)
{
    fill_deterministic_pattern();
    video_input_set_host_ops(&pat_ops);
    video_input_mode     = VIDEO_INPUT_IMAGE;
    video_input_standard = VIDEO_INPUT_NTSC;

    test_saa7110_capture();
    test_diamond_saa7110_lpb();
    test_saa7110_s3live_rf_mux();
    test_voodoo3_3500();
    test_voodoo3_tuner(false);
    test_voodoo3_tuner(true);
    test_voodoo3_tuner_systems();
    test_voodoo3_tv_stations();
    test_voodoo3_fm_radio("voodoo3_3500_agp_ntsc");
    test_voodoo3_fm_radio("voodoo3_3500_se_agp");
    test_saa7114_capture();
    test_cirrus_gd5446();
    test_cirrus_direct_accupak();
    test_cirrus_gd5446_px4072();
    test_cirrus_gd5480();
    test_edid_readback();

    video_input_shutdown();
    video_input_set_host_ops(NULL);
    return 0;
}
