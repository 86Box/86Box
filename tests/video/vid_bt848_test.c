/* SPDX-License-Identifier: GPL-2.0-or-later
 * Tuner and audio tests for the Brooktree Bt848 family and the Fusion 878A:
 * - the shared source-audio tap (every reader gets the whole stream)
 * - the audio out cabled to the sound card's line in (all four chips)
 * - the 878A's A/D capture through the audio RISC program: 16-bit and 8-bit
 *   samples, A_PWRDN and the unconnected A_SEL inputs
 */
#undef NDEBUG
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/device.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/timer.h>
#include <86box/thread.h>
#include <86box/video.h>
#include <86box/vid_video_input.h>
#include <86box/tv_station.h>

/* ---- Stubs ---- */
uint64_t TIMER_USEC = 1000;
int      machine    = 0;

void pclog(const char *fmt, ...) { (void) fmt; }
void fatal(const char *fmt, ...) { (void) fmt; abort(); }

const device_t *machine_get_vid_device(int id) { (void) id; return NULL; }
const device_t *video_card_getdevice(int c) { (void) c; return NULL; }
void            device_set_context(device_context_t *ctx, const device_t *d, int inst) { memset(ctx, 0, sizeof(*ctx)); (void) d; (void) inst; }
ini_section_t   ini_find_section(ini_t i, const char *h) { (void) i; (void) h; return NULL; }
ini_section_t   ini_find_or_create_section(ini_t i, const char *h) { (void) i; (void) h; return NULL; }
char           *ini_section_get_string(ini_section_t s, const char *n, char *def) { (void) s; (void) n; return def; }
int             ini_section_get_int(ini_section_t s, const char *n, int def) { (void) s; (void) n; return def; }
void            ini_section_set_string(ini_section_t s, const char *n, const char *v) { (void) s; (void) n; (void) v; }
void            ini_section_set_int(ini_section_t s, const char *n, int v) { (void) s; (void) n; (void) v; }
void            ini_section_delete_var(ini_section_t s, const char *n) { (void) s; (void) n; }
void            ini_delete_section_if_empty(ini_t i, ini_section_t s) { (void) i; (void) s; }
mutex_t        *thread_create_mutex(void) { return NULL; }
int             thread_wait_mutex(mutex_t *m) { (void) m; return 0; }
int             thread_release_mutex(mutex_t *m) { (void) m; return 0; }

const device_t verite_v2200_research_device      = { .name = "V2200", .internal_name = "v2200" };
const device_t verite_hercules_thriller3d_device = { .name = "Thriller", .internal_name = "thriller" };
const device_t s3_trio64vplus_pci_device         = { .name = "Trio64V+ PCI", .internal_name = "trio64vp_pci" };
const device_t s3_trio64vplus_vlb_device         = { .name = "Trio64V+ VLB", .internal_name = "trio64vp_vlb" };
const device_t gd5446_pci_device                 = { .name = "GD5446", .internal_name = "cl_gd5446_pci" };
const device_t gd5480_pci_device                 = { .name = "GD5480", .internal_name = "cl_gd5480_pci" };
const device_t voodoo_3_3500_agp_device          = { .name = "Voodoo3 3500", .internal_name = "voodoo3_3500_agp" };
uint64_t       tsc = 0;
FILE          *plat_fopen(const char *path, const char *mode) { return fopen(path, mode); }
ini_t          config_get_ini(void) { return NULL; }
int64_t        sound_in_line_lead_us(void) { return 0; }
static int     g_config_tuner;
static int     g_config_fm_radio;
int            device_get_config_int(const char *name)
{
    if (!strcmp(name, "tuner"))
        return g_config_tuner;
    if (!strcmp(name, "fm_radio"))
        return g_config_fm_radio;
    return 0;
}
int            device_available(const device_t *d) { return d != NULL; }

void mem_mapping_add(mem_mapping_t *m, uint32_t b, uint32_t s, uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *), uint32_t (*rl)(uint32_t, void *), void (*wb)(uint32_t, uint8_t, void *), void (*ww)(uint32_t, uint16_t, void *), void (*wl)(uint32_t, uint32_t, void *), uint8_t *exec, uint32_t fl, void *priv)
{ memset(m, 0, sizeof(*m)); (void) b; (void) s; (void) rb; (void) rw; (void) rl; (void) wb; (void) ww; (void) wl; (void) exec; (void) fl; (void) priv; }
void mem_mapping_set_addr(mem_mapping_t *m, uint32_t b, uint32_t s) { (void) m; (void) b; (void) s; }
void mem_mapping_disable(mem_mapping_t *m) { (void) m; }

static int g_irq;
void pci_add_card(uint8_t t, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *p, uint8_t *slot) { (void) t; (void) r; (void) w; (void) p; *slot = 1; }
void pci_irq(uint8_t slot, uint8_t pci_int, int level, int set, uint8_t *irq_state) { (void) slot; (void) pci_int; (void) level; if (irq_state) *irq_state = (uint8_t) set; g_irq = set; }

void timer_add(pc_timer_t *t, void (*cb)(void *), void *p, int start) { memset(t, 0, sizeof(*t)); t->callback = cb; t->priv = p; t->flags = start ? TIMER_ENABLED : 0; }
void timer_on_auto(pc_timer_t *t, double us) { (void) us; if (t) t->flags |= TIMER_ENABLED; }
void timer_disable(pc_timer_t *t) { if (t) t->flags &= ~TIMER_ENABLED; }

/* Host memory for the RISC programs and their data. */
static uint8_t g_ram[0x10000];
uint32_t mem_readl_phys(uint32_t a) { uint32_t v; memcpy(&v, &g_ram[a & 0xfffc], 4); return v; }
void     dma_bm_write(uint32_t pa, const uint8_t *src, uint32_t ts, int tsz) { (void) tsz; memcpy(&g_ram[pa & 0xffff], src, ts); }

/* The sound card's line in: the stub records the cabled source. */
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
    if ((mix == g_line_in_mix) && (priv == g_line_in_priv)) {
        g_line_in_mix  = NULL;
        g_line_in_priv = NULL;
        g_line_in_sources--;
    }
}

#include "../../src/video/vid_bt848.c"

/* ---- A host source whose audio is either constant or a ramp ---- */
static int     g_ramp;
static uint8_t g_test_frame[720 * 480 * 2];
static bool    g_send_frame;

/* TV station programmes "station-a" and "station-b" have their own sound. */
static void *src_open(const video_input_config_t *cfg, char *e, size_t sz)
{
    (void) e; (void) sz;
    if (cfg->file_path && !strcmp(cfg->file_path, "station-a"))
        return (void *) 0x11;
    if (cfg->file_path && !strcmp(cfg->file_path, "station-b"))
        return (void *) 0x12;
    return (void *) 0x1;
}
static void  src_close(void *c) { (void) c; }
static bool  src_signal(void *c) { return c != NULL; }
static bool  src_acquire(void *c, uint64_t t, video_input_frame_t *out, void **ref)
{
    (void) c; (void) t;
    if (!g_send_frame || !out)
        return false;
    *out = (video_input_frame_t) {
        .data       = g_test_frame,
        .width      = 720,
        .height     = 480,
        .stride     = 720 * 2,
        .has_signal = true,
    };
    if (ref)
        *ref = NULL;
    return true;
}
static size_t
src_audio(void *c, int16_t *buf, size_t frames, uint64_t first)
{
    for (size_t i = 0; i < frames; ++i) {
        if (c != (void *) 0x1) {
            buf[2u * i]      = (c == (void *) 0x11) ? 1000 : 3000;
            buf[2u * i + 1u] = (c == (void *) 0x11) ? 2000 : -3000;
        } else if (g_ramp) {
            buf[2u * i]      = (int16_t) (first + i);
            buf[2u * i + 1u] = -buf[2u * i];
        } else {
            buf[2u * i]      = 8000;
            buf[2u * i + 1u] = -4000;
        }
    }
    return frames;
}

static const video_input_host_ops_t src_ops = {
    .open          = src_open,
    .close         = src_close,
    .has_signal    = src_signal,
    .acquire_frame = src_acquire,
    .read_audio    = src_audio,
};

/* Two readers each get the whole stream, not half of it. */
static void
test_shared_audio(void)
{
    video_input_audio_reader_t a = { 0 }, b = { 0 };
    int16_t                    ba[16 * 2], bb[16 * 2];

    g_ramp = 1;
    /* Both readers start at the same programme frame. Advance the emulated
     * clock by 16 frames per block at 48 kHz. */
    video_input_set_emu_time_override(true, 0);
    assert(video_input_audio_read(&a, ba, 16, VIDEO_INPUT_AUDIO_RATE, 0) == 16);
    assert(video_input_audio_read(&b, bb, 16, VIDEO_INPUT_AUDIO_RATE, 0) == 16);
    assert(ba[0] == 0 && ba[2] == 1 && ba[30] == 15 && ba[31] == -15);
    assert(!memcmp(ba, bb, sizeof(ba)));
    video_input_set_emu_time_override(true, 334);
    assert(video_input_audio_read(&a, ba, 16, VIDEO_INPUT_AUDIO_RATE, 0) == 16);
    assert(ba[0] == 16 && ba[2] == 17 && ba[30] == 31);
    assert(video_input_audio_read(&b, bb, 16, VIDEO_INPUT_AUDIO_RATE, 0) == 16);
    assert(!memcmp(ba, bb, sizeof(ba)));
    video_input_set_emu_time_override(true, 667);
    assert(video_input_audio_read(&a, ba, 4, VIDEO_INPUT_AUDIO_RATE / 2, 0) == 4);
    assert(ba[0] == 33 && ba[2] == 35 && ba[6] == 39);
    video_input_set_emu_time_override(false, 0);
    g_ramp = 0;
    video_input_apply(); /* Discard cached ramp samples. */
}

static void
bt_w(bt848_t *dev, int func, uint32_t addr, uint32_t val)
{
    bt_mmio_write_f(dev, func, addr, val, 0xffffffffu);
}

static uint8_t
bt_tuner_status(bt848_t *dev)
{
    const uint32_t hw = bt_is878(dev) ? 0x80u : 0x10u;

    bt_w(dev, 0, 0x110, 0xc3000000u | hw | 3u);
    bt_i2c_done(dev);
    assert(dev->i2c_ack);
    return (uint8_t) (bt_video_read(dev, 0x110) >> 8);
}

static void
bt_tuner_write(bt848_t *dev, uint8_t first, uint8_t second)
{
    const uint32_t hw = bt_is878(dev) ? 0x80u : 0x10u;

    bt_w(dev, 0, 0x110, 0xc2000000u | ((uint32_t) first << 16) | ((uint32_t) second << 8) | hw | 7u);
    bt_i2c_done(dev);
    assert(dev->i2c_ack);
}

static void
test_tuner(const device_t *info, bool pal)
{
    video_input_standard = pal ? VIDEO_INPUT_PAL : VIDEO_INPUT_NTSC;
    video_input_rf_channel = pal ? 2 : 3;
    video_input_apply();
    video_input_set_emu_time_override(true, 1000);
    bt848_t *dev = bt_init(info);
    assert(bt_tuner_status(dev) == 0x80);
    assert(bt_tuner_status(dev) == 0x00);

    bt_w(dev, 0, 0x004, 2u << 5); /* RF. */
    assert(!(bt_video_read(dev, 0x000) & 0xc0));

    /* 62.5 kHz steps, VHF low. Channel 3 (NTSC) or E2 (PAL). */
    const uint16_t divider = pal ? 1394 : 1712;
    bt_tuner_write(dev, 0x8e, 0xa0);
    bt_tuner_write(dev, divider >> 8, divider & 0xff);
    assert(bt_tuner_status(dev) == 0x00);
    video_input_set_emu_time_override(true, 2024);
    assert(bt_tuner_status(dev) == 0x42);
    assert((bt_video_read(dev, 0x000) & 0xd0) == (pal ? 0xd0 : 0xc0));

    int16_t line_in[16 * 2] = { 0 };
    g_line_in_mix(line_in, 16, 48000, g_line_in_priv);
    assert(line_in[30] == 8000 && line_in[31] == -4000);

    /* An adjacent channel still locks the PLL and loses the picture and sound. */
    const uint16_t other = divider + 112;
    bt_tuner_write(dev, other >> 8, other & 0xff);
    video_input_set_emu_time_override(true, 3200);
    assert(bt_tuner_status(dev) == 0x40);
    assert(!(bt_video_read(dev, 0x000) & 0xc0));
    memset(line_in, 0, sizeof(line_in));
    g_line_in_mix(line_in, 16, 48000, g_line_in_priv);
    assert(line_in[30] == 0 && line_in[31] == 0);

    bt_w(dev, 0, 0x004, 3u << 5); /* Composite bypasses the tuner. */
    assert(bt_video_read(dev, 0x000) & 0xc0);
    bt_reset(dev);
    assert(bt_tuner_status(dev) == 0x80);
    bt_close(dev);
    video_input_set_emu_time_override(false, 0);
}

/* Every video standard's station: its RF channel, at the IF of the region's
   tuner. A wrong band locks the PLL and receives nothing. */
static void
test_tuner_standards(const device_t *info)
{
    static const struct {
        int      standard;
        uint32_t station_khz;
        uint32_t if_khz;
    } stations[] = {
        { VIDEO_INPUT_NTSC_M, 61250, 45750 },    { VIDEO_INPUT_NTSC_M_JP, 91250, 58750 },
        { VIDEO_INPUT_NTSC_KR, 61250, 45750 },   { VIDEO_INPUT_PAL_M, 61250, 45750 },
        { VIDEO_INPUT_PAL_N, 61250, 45750 },     { VIDEO_INPUT_PAL_NC, 61250, 45750 },
        { VIDEO_INPUT_PAL_B, 55250, 38900 },     { VIDEO_INPUT_PAL_G, 591250, 38900 },
        { VIDEO_INPUT_PAL_H, 591250, 38900 },    { VIDEO_INPUT_PAL_I, 591250, 38900 },
        { VIDEO_INPUT_PAL_D, 49750, 38900 },     { VIDEO_INPUT_PAL_60, 591250, 38900 },
        { VIDEO_INPUT_SECAM_B, 55250, 38900 },   { VIDEO_INPUT_SECAM_G, 591250, 38900 },
        { VIDEO_INPUT_SECAM_H, 591250, 38900 },  { VIDEO_INPUT_SECAM_D, 49750, 38900 },
        { VIDEO_INPUT_SECAM_K, 591250, 38900 },  { VIDEO_INPUT_SECAM_L, 591250, 38900 },
        { VIDEO_INPUT_SECAM_LC, 55750, 33950 },  { VIDEO_INPUT_PAL_DK, 49750, 38900 }
    };
    uint64_t now = 1000;

    assert(sizeof(stations) / sizeof(stations[0]) == VIDEO_INPUT_STANDARD_COUNT);
    video_input_set_emu_time_override(true, now);
    bt848_t *dev = bt_init(info);
    assert(bt_tuner_status(dev) == 0x80);
    bt_w(dev, 0, 0x004, 2u << 5); /* RF, IFORM auto. */

    for (size_t i = 0; i < sizeof(stations) / sizeof(stations[0]); i++) {
        video_input_standard = stations[i].standard;
        video_input_rf_channel = video_input_rf_default_channel(video_input_standard);
        video_input_apply();

        /* 62.5 kHz steps, to the nearest. */
        const uint32_t lo_khz  = stations[i].station_khz + stations[i].if_khz;
        const uint16_t divider = (uint16_t) ((lo_khz * 2u + 62u) / 125u);
        const uint8_t  band    = (stations[i].station_khz < 160000) ? 0xa0 : 0x30;

        bt_tuner_write(dev, 0x8e, band ^ 0x90);
        bt_tuner_write(dev, divider >> 8, divider & 0xff);
        now += 2000;
        video_input_set_emu_time_override(true, now);
        assert(bt_tuner_status(dev) == 0x40);
        assert(!(bt_video_read(dev, 0x000) & 0xc0));

        bt_tuner_write(dev, 0x8e, band);
        now += 2000;
        video_input_set_emu_time_override(true, now);
        assert(bt_tuner_status(dev) == 0x42);
        const uint8_t dstatus = bt_video_read(dev, 0x000);
        assert((dstatus & 0xc0) == 0xc0);
        assert(!!(dstatus & 0x10) == video_input_standard_is_50hz(stations[i].standard));
    }

    bt_close(dev);
    video_input_set_emu_time_override(false, 0);
    video_input_standard = VIDEO_INPUT_NTSC;
    video_input_apply();
}

/* The station follows the configured RF channel: the UHF range's ends, the
   VHF-high band (band byte 90h) and the other plans' modulator channels. The
   default channel stops receiving; a channel outside the plan is the default. */
static void
test_tuner_channels(const device_t *info)
{
    static const struct {
        int      standard;
        int      channel;
        uint32_t station_khz;
        uint32_t if_khz;
        uint8_t  band;
    } channels[] = {
        { VIDEO_INPUT_PAL_G, 21, 471250, 38900, 0x30 },   { VIDEO_INPUT_PAL_I, 69, 855250, 38900, 0x30 },
        { VIDEO_INPUT_SECAM_L, 40, 623250, 38900, 0x30 }, { VIDEO_INPUT_PAL_B, 4, 62250, 38900, 0xa0 },
        { VIDEO_INPUT_PAL_B, 12, 224250, 38900, 0x90 },   { VIDEO_INPUT_PAL_D, 5, 93250, 38900, 0xa0 },
        { VIDEO_INPUT_SECAM_D, 12, 223250, 38900, 0x90 }, { VIDEO_INPUT_NTSC_M, 4, 67250, 45750, 0xa0 },
        { VIDEO_INPUT_NTSC_M_JP, 2, 97250, 58750, 0xa0 }, { VIDEO_INPUT_SECAM_LC, 4, 63750, 33950, 0xa0 },
        { VIDEO_INPUT_PAL_G, 99, 591250, 38900, 0x30 }, { VIDEO_INPUT_PAL_DK, 12, 216250, 38900, 0x90 },
        { VIDEO_INPUT_PAL_DK, 25, 607250, 38900, 0x30 }
    };
    uint64_t now = 1000;

    video_input_set_emu_time_override(true, now);
    bt848_t *dev = bt_init(info);
    assert(bt_tuner_status(dev) == 0x80);
    bt_w(dev, 0, 0x004, 2u << 5); /* RF, IFORM auto. */

    for (size_t i = 0; i < sizeof(channels) / sizeof(channels[0]); i++) {
        video_input_standard   = channels[i].standard;
        video_input_rf_channel = channels[i].channel;
        video_input_apply();

        const uint32_t lo_khz  = channels[i].station_khz + channels[i].if_khz;
        const uint16_t divider = (uint16_t) ((lo_khz * 2u + 62u) / 125u);
        bt_tuner_write(dev, 0x8e, channels[i].band);
        bt_tuner_write(dev, divider >> 8, divider & 0xff);
        now += 2000;
        video_input_set_emu_time_override(true, now);
        assert(bt_tuner_status(dev) == 0x42);
        assert((bt_video_read(dev, 0x000) & 0xc0) == 0xc0);

        /* The plan's default channel now has nothing on it. */
        if (video_input_rf_channel_for(channels[i].standard, channels[i].channel) != channels[i].channel)
            continue;
        video_input_rf_channel = video_input_rf_default_channel(channels[i].standard);
        assert(bt_tuner_status(dev) == 0x40);
        assert(!(bt_video_read(dev, 0x000) & 0xc0));
    }

    bt_close(dev);
    video_input_set_emu_time_override(false, 0);
    video_input_standard   = VIDEO_INPUT_NTSC;
    video_input_rf_channel = 0;
    video_input_apply();
}

static void
test_line_out(const device_t *info)
{
    bt848_t *dev = bt_init(info);
    int16_t  line_in[64 * 2];

    bt_w(dev, 0, 0x004, 3u << 5); /* External composite. */
    assert(g_line_in_sources == 1 && g_line_in_mix == bt_line_out_mix && g_line_in_priv == dev);
    for (int pass = 0; pass < 2; ++pass) { /* the first primes the resampler */
        for (int i = 0; i < 64 * 2; ++i)
            line_in[i] = 100;
        g_line_in_mix(line_in, 64, 44100, g_line_in_priv);
    }
    for (int i = 0; i < 64; ++i)
        assert(line_in[2 * i] == 100 + 8000 && line_in[2 * i + 1] == 100 - 4000);
    /* saturates */
    for (int i = 0; i < 64 * 2; ++i)
        line_in[i] = 30000;
    g_line_in_mix(line_in, 64, 44100, g_line_in_priv);
    assert(line_in[0] == 32767 && line_in[1] == 26000);

    bt_close(dev);
    assert(g_line_in_sources == 0);
}

/* Two TV stations, US channels 3 and 4: each channel has its station's
   sound at the line out and the A/D; between them there is nothing. */
static void
test_tv_stations(const device_t *info)
{
    static const struct {
        uint16_t divider;
        int      station;
    } tunes[] = { { 1712, 0 }, { 1808, 1 }, { 1760, -1 }, { 1712, 0 } };
    static const int16_t sound[2][2] = { { 1000, 2000 }, { 3000, -3000 } };

    video_input_standard = VIDEO_INPUT_NTSC;
    memset(tv_stations, 0, sizeof(tv_stations));
    tv_stations[0] = (tv_station_t) { .channel = 3, .source = TV_STATION_SOURCE_FILE, .path = "station-a" };
    tv_stations[1] = (tv_station_t) { .channel = 4, .source = TV_STATION_SOURCE_FILE, .path = "station-b" };
    tv_station_count = 2;
    tv_station_apply();

    uint64_t now = 1000;
    video_input_set_emu_time_override(true, now);
    bt848_t *dev = bt_init(info);
    bt_w(dev, 0, 0x004, 2u << 5); /* RF. */
    bt_tuner_write(dev, 0x8e, 0xa0);
    for (size_t t = 0; t < sizeof(tunes) / sizeof(tunes[0]); t++) {
        bt_tuner_write(dev, tunes[t].divider >> 8, tunes[t].divider & 0xff);
        now += 2000;
        video_input_set_emu_time_override(true, now);
        const int st = tunes[t].station;
        assert(bt_tuner_status(dev) == (st >= 0 ? 0x42 : 0x40));
        assert(!!(bt_video_read(dev, 0x000) & 0xc0) == (st >= 0));

        int16_t line_in[64 * 2] = { 0 };
        g_line_in_mix(line_in, 64, 48000, g_line_in_priv);
        assert(line_in[126] == (st >= 0 ? sound[st][0] : 0));
        assert(line_in[127] == (st >= 0 ? sound[st][1] : 0));
    }

    /* Composite: the VM's video input. */
    bt_w(dev, 0, 0x004, 3u << 5);
    int16_t line_in[64 * 2] = { 0 };
    g_line_in_mix(line_in, 64, 48000, g_line_in_priv);
    g_line_in_mix(line_in, 64, 48000, g_line_in_priv);
    assert(line_in[126] >= 8000 && line_in[127] <= -4000);

    bt_close(dev);
    tv_station_count = 0;
    tv_station_apply();
    video_input_set_emu_time_override(false, 0);
}

/* Selecting the FM1236 model makes the card's line out carry the FM station
   for Linux 2.2's legacy 62.5 kHz radio programming. */
static void
test_model_fm_line_out(const device_t *info)
{
    memset(fm_radio_stations, 0, sizeof(fm_radio_stations));
    fm_radio_stations[0].freq_khz = 88500;
    fm_radio_stations[0].source   = FM_RADIO_SOURCE_TONE;
    fm_radio_stations[0].stereo   = false;
    snprintf(fm_radio_stations[0].path, sizeof(fm_radio_stations[0].path), "1000");
    fm_radio_station_count = 1;
    fm_radio_apply();

    g_config_tuner    = PHILIPS_TUNER_FM1236;
    g_config_fm_radio = 0;
    uint64_t now      = 1000;
    video_input_set_emu_time_override(true, now);
    bt848_t *dev = bt_init(info);
    assert(dev->fm_radio);
    bt_w(dev, 0, 0x004, 2u << 5); /* RF. */
    bt_tuner_write(dev, 0x06, 0x33); /* divider 1587 = 0x633 */
    bt_tuner_write(dev, 0x8e, 0xa5); /* 62.5 kHz control, P2 */
    now += 2000;
    video_input_set_emu_time_override(true, now);
    assert((bt_tuner_status(dev) & 0x47) == 0x42);

    int16_t line_in[64 * 2];
    int     peak = 0;
    for (int pass = 0; pass < 2; pass++) {
        memset(line_in, 0, sizeof(line_in));
        g_line_in_mix(line_in, 64, 48000, g_line_in_priv);
    }
    for (int i = 0; i < 64 * 2; i++) {
        const int level = abs(line_in[i]);
        if (level > peak)
            peak = level;
    }
    assert(peak > 1000);

    bt_close(dev);
    g_config_tuner    = PHILIPS_TUNER_AUTO;
    g_config_fm_radio = 0;
    fm_radio_station_count = 0;
    fm_radio_apply();
    video_input_set_emu_time_override(false, 0);
}

/* Explicit tuner models own FM capability; only Automatic uses the board
   checkbox. A stale board option must not enable radio on a TV-only tuner. */
static void
test_model_fm_setting(const device_t *info)
{
    g_config_tuner    = PHILIPS_TUNER_FI1236;
    g_config_fm_radio = 1;
    bt848_t *dev = bt_init(info);
    assert(!dev->fm_radio);
    bt_close(dev);

    g_config_tuner    = PHILIPS_TUNER_FI1216;
    g_config_fm_radio = 1;
    dev = bt_init(info);
    assert(!dev->fm_radio);
    bt_close(dev);

    g_config_tuner    = PHILIPS_TUNER_FM1236;
    g_config_fm_radio = 0;
    dev = bt_init(info);
    assert(dev->fm_radio);
    bt_close(dev);

    g_config_tuner    = PHILIPS_TUNER_FM1216;
    g_config_fm_radio = 0;
    dev = bt_init(info);
    assert(dev->fm_radio);
    bt_close(dev);

    g_config_tuner    = PHILIPS_TUNER_AUTO;
    g_config_fm_radio = 1;
    dev = bt_init(info);
    assert(dev->fm_radio);
    bt_close(dev);

    g_config_tuner    = PHILIPS_TUNER_AUTO;
    g_config_fm_radio = 0;
    dev = bt_init(info);
    assert(!dev->fm_radio);
    bt_close(dev);
}

#define PROG 0x1000u
#define DATA 0x8000u
#define ALP  64u

static void
put32(uint32_t a, uint32_t v)
{
    memcpy(&g_ram[a], &v, 4);
}

static void
test_878a_capture(void)
{
    bt848_t *dev = bt_init(&cx878a_device);
    /* Tune the NTSC station before starting the TV audio DMA. */
    video_input_set_emu_time_override(true, 1000);
    bt_tuner_write(dev, 0x06, 0xb0);
    bt_tuner_write(dev, 0x8e, 0xa0);
    video_input_set_emu_time_override(true, 2024);

    /* SYNC FM1 (resync), WRITE SOL|EOL ALP bytes to DATA (RISCI), JUMP back */
    put32(PROG + 0x00, ((uint32_t) OP_SYNC << 28) | (1u << 15) | ST_FM1);
    put32(PROG + 0x04, 0);
    put32(PROG + 0x08, (OP_WRITE << 28) | (1u << 27) | (1u << 26) | (1u << 24) | ALP);
    put32(PROG + 0x0c, DATA);
    put32(PROG + 0x10, (uint32_t) OP_JUMP << 28);
    put32(PROG + 0x14, PROG);

    dev->pci[1][0x04] = 0x06; /* memory, bus master */
    bt_w(dev, 1, 0x110, ALP | (1u << 16)); /* one line a field */
    bt_w(dev, 1, 0x114, PROG);
    bt_w(dev, 1, 0x104, INT_RISCI);

    /* 1792 kHz / 7 = 256 kHz, 16-bit: 512 bytes a millisecond */
    memset(&g_ram[DATA], 0x55, ALP);
    bt_w(dev, 1, 0x10c, DMA_FIFO_ENABLE | DMA_RISC_ENABLE | DMA_ACAP_EN | (7u << 8));
    for (int i = 0; i < 3; ++i)
        bt_audio_timer(dev);
    assert(dev->audio.int_stat & INT_RISCI);
    assert(g_irq);
    for (uint32_t i = 0; i < ALP; i += 2) /* mono: (8000 - 4000) / 2 */
        assert(g_ram[DATA + i] == (2000 & 0xff) && g_ram[DATA + i + 1] == (2000 >> 8));

    /* 8-bit: the top byte, signed */
    bt_w(dev, 1, 0x10c, DMA_FIFO_ENABLE | DMA_RISC_ENABLE | DMA_ACAP_EN | DMA_DA_SBR | (7u << 8));
    for (int i = 0; i < 3; ++i)
        bt_audio_timer(dev);
    for (uint32_t i = 0; i < ALP; i++)
        assert(g_ram[DATA + i] == (2000 >> 8));

    /* the A/D powered down: silence */
    bt_w(dev, 1, 0x10c, DMA_FIFO_ENABLE | DMA_RISC_ENABLE | DMA_ACAP_EN | DMA_A_PWRDN | (7u << 8));
    for (int i = 0; i < 3; ++i)
        bt_audio_timer(dev);
    for (uint32_t i = 0; i < ALP; i++)
        assert(g_ram[DATA + i] == 0);

    /* back to the TV input, then an input with nothing connected */
    bt_w(dev, 1, 0x10c, DMA_FIFO_ENABLE | DMA_RISC_ENABLE | DMA_ACAP_EN | (7u << 8));
    for (int i = 0; i < 3; ++i)
        bt_audio_timer(dev);
    assert(g_ram[DATA + ALP - 2] == (2000 & 0xff));
    bt_w(dev, 1, 0x10c, DMA_FIFO_ENABLE | DMA_RISC_ENABLE | DMA_ACAP_EN | (1u << DMA_A_SEL_SHIFT) | (7u << 8));
    for (int i = 0; i < 3; ++i)
        bt_audio_timer(dev);
    assert(g_ram[DATA + ALP - 2] == 0 && g_ram[DATA + ALP - 1] == 0);

    /* the line out still carries the source alongside the capture */
    {
        int16_t line_in[16 * 2] = { 0 };

        g_line_in_mix(line_in, 16, 48000, g_line_in_priv);
        g_line_in_mix(line_in, 16, 48000, g_line_in_priv);
        assert(line_in[30] == 8000 * 2 && line_in[31] == -4000 * 2);
    }

    /* capture stopped: nothing more arrives */
    bt_w(dev, 1, 0x10c, 0);
    dev->audio.int_stat = 0;
    bt_audio_timer(dev);
    assert(!(dev->audio.int_stat & INT_RISCI));

    bt_close(dev);
    video_input_set_emu_time_override(false, 0);
}

static void
capture_test_lines(bt848_t *dev, uint8_t *out_yuyv, uint32_t lines, bool odd)
{
    /* Write one SOL|EOL YUY2 line per active line, looping back after VRO/VRE. */
    const uint32_t stride = 720u * 2u;
    const uint32_t mark   = odd ? ST_VRO : ST_VRE;
    uint32_t       p      = PROG;

    put32(p, ((uint32_t) OP_SYNC << 28) | (1u << 15) | ST_FM1);
    put32(p + 4u, 0);
    p += 8u;
    for (uint32_t i = 0; i < lines; i++) {
        put32(p, (OP_WRITE << 28) | (1u << 27) | (1u << 26) | stride);
        put32(p + 4u, DATA + (i % 4u) * stride);
        p += 8u;
    }
    put32(p, ((uint32_t) OP_SYNC << 28) | mark);
    put32(p + 4u, 0);
    put32(p + 8u, (uint32_t) OP_JUMP << 28);
    put32(p + 12u, PROG);

    memset(out_yuyv, 0, lines * stride);
    dev->video.dma_ctl = DMA_FIFO_ENABLE | DMA_RISC_ENABLE;
    dev->video.start   = PROG;
    dev->video.pc      = PROG;
    dev->video.halted  = 0;
    dev->video.abort_sync = 0;
    dev->video.line_open  = 0;
    dev->video.line_short = 0;
    bt_q_flush(&dev->video);

    dev->blanking = 0;
    dev->field    = odd ? 0 : 1;
    bt_field_timer(dev);
    memcpy(out_yuyv, &g_ram[DATA], 4u * stride);
}

static void
test_rf_static(const device_t *info)
{
    static uint8_t field_a[4u * 720u * 2u];
    static uint8_t field_b[4u * 720u * 2u];
    static uint8_t clean[4u * 720u * 2u];
    const uint32_t stride = 720u * 2u;

    /* Solid mid-grey UYVY source frame with distinct chroma on odd lines. */
    for (uint32_t y = 0; y < 480u; y++) {
        uint8_t *row = g_test_frame + y * stride;
        for (uint32_t p = 0; p < 360u; p++) {
            row[p * 4u + 0] = (uint8_t) ((y & 1u) ? 160u : 128u); /* U */
            row[p * 4u + 1] = 120u;                               /* Y0 */
            row[p * 4u + 2] = (uint8_t) ((y & 1u) ? 100u : 128u); /* V */
            row[p * 4u + 3] = 120u;                               /* Y1 */
        }
    }

    video_input_standard   = VIDEO_INPUT_NTSC;
    video_input_rf_channel = 3;
    video_input_apply();
    video_input_set_emu_time_override(true, 1000);
    g_send_frame = true;

    bt848_t *dev = bt_init(info);
    dev->pci[0][0x04] = 0x06; /* memory, bus master */
    /* Full 720x480 YUY2, nominal NTSC H/V delays, color bars off, RF mux. */
    bt_w(dev, 0, 0x004, 2u << 5);
    bt_w(dev, 0, 0x00c, 0x12); /* HACTIVE[9:8]=2 (720), VACTIVE[9:8]=1 (480) */
    bt_w(dev, 0, 0x010, 0x1a);
    bt_w(dev, 0, 0x014, 0xe0);
    bt_w(dev, 0, 0x018, 135);
    bt_w(dev, 0, 0x01c, 0xd0);
    bt_w(dev, 0, 0x020, 0x00);
    bt_w(dev, 0, 0x024, 0x00);
    bt_w(dev, 0, 0x08c, 0x12);
    bt_w(dev, 0, 0x090, 0x1a);
    bt_w(dev, 0, 0x094, 0xe0);
    bt_w(dev, 0, 0x098, 135);
    bt_w(dev, 0, 0x09c, 0xd0);
    bt_w(dev, 0, 0x0a0, 0x00);
    bt_w(dev, 0, 0x0a4, 0x00);
    bt_w(dev, 0, 0x0d4, 0x44); /* YUY2 */
    bt_w(dev, 0, 0x0d8, 0x10); /* gamma bypass, bars off */
    bt_w(dev, 0, 0x0dc, 0x03); /* odd + even image capture */

    /* Untuned RF: must emit varying snow (not flat black) while DSTATUS stays unlocked. */
    bt_tuner_write(dev, 0x8e, 0xa0);
    bt_tuner_write(dev, 1824 >> 8, 1824 & 0xff);
    video_input_set_emu_time_override(true, 2200);
    capture_test_lines(dev, field_a, 4u, true);
    capture_test_lines(dev, field_b, 4u, false);
    assert(!(bt_video_read(dev, 0x000) & 0xc0));
    bool varied = false;
    for (uint32_t i = 0; i < stride; i += 2u) {
        if (field_a[i] != 16u)
            varied = true;
    }
    assert(varied);
    assert(memcmp(field_a, field_b, stride) != 0);
    assert(dev->snow_bar_y == 8u);

    /* Color bars override untuned RF snow cleanly. */
    bt_w(dev, 0, 0x0d8, 0x50);
    capture_test_lines(dev, field_a, 4u, true);
    assert(field_a[0] == 235u && field_a[1] == 128u);
    bt_w(dev, 0, 0x0d8, 0x10);

    /* Disconnected Composite/S-Video stays flat black once past the switch sync bar. */
    g_send_frame = false;
    bt_w(dev, 0, 0x004, 3u << 5);
    for (int i = 0; i < 18; i++)
        capture_test_lines(dev, field_a, 4u, (i & 1) == 0);
    capture_test_lines(dev, field_a, 4u, true);
    for (uint32_t i = 0; i < stride; i += 2u)
        assert(field_a[i] == 16u && field_a[i + 1u] == 128u);

    /* Retune onto NTSC channel 3 with a live frame: disturbed at first, clean after 18 fields. */
    g_send_frame = true;
    bt_w(dev, 0, 0x004, 2u << 5);
    bt_tuner_write(dev, 1712 >> 8, 1712 & 0xff);
    video_input_set_emu_time_override(true, 3400);
    capture_test_lines(dev, field_a, 4u, true);
    assert((bt_video_read(dev, 0x000) & 0xc0) == 0xc0);
    assert(dev->trouble_fields == 17);
    for (int i = 0; i < 17; i++)
        capture_test_lines(dev, field_b, 4u, (i & 1) == 0);
    assert(dev->trouble_fields == 0);
    capture_test_lines(dev, clean, 4u, true);
    assert(memcmp(field_a, clean, stride) != 0);
    assert(clean[0] == 120u && clean[1] == 160u && clean[2] == 120u && clean[3] == 100u);

    g_send_frame = false;
    bt_close(dev);
    video_input_set_emu_time_override(false, 0);
}

/* VRO/VRE come with FIELD's edge, a blanking interval after the last line, so
   that a program looping back at the end of a frame (Linux's bttv) still waits
   at its SYNC while the driver takes the last line's interrupt. */
static void
test_vreset_timing(const device_t *info)
{
    bt848_t *dev = bt_init(info);

    dev->pci[0][0x04] = 0x06;  /* memory, bus master */
    bt_w(dev, 0, 0x00c, 0x12); /* 720x480 YUY2, both fields */
    bt_w(dev, 0, 0x08c, 0x12);
    bt_w(dev, 0, 0x01c, 0xd0);
    bt_w(dev, 0, 0x09c, 0xd0);
    bt_w(dev, 0, 0x014, 0x04); /* VACTIVE 104h: 130 lines a field */
    bt_w(dev, 0, 0x094, 0x04);
    bt_w(dev, 0, 0x0d4, 0x44);
    bt_w(dev, 0, 0x0dc, 0x03);

    /* SYNC FM1, the lines (dropped), JUMP (RISCI), SYNC VRO/VRE, JUMP back */
    for (int odd = 1; odd >= 0; odd--) {
        const uint32_t lines = 130;
        uint32_t       p     = PROG;
        uint32_t       sync;

        put32(p, ((uint32_t) OP_SYNC << 28) | (1u << 15) | ST_FM1);
        put32(p + 4, 0);
        p += 8;
        for (uint32_t i = 0; i < lines; i++, p += 4)
            put32(p, (OP_SKIP << 28) | (1u << 27) | (1u << 26) | (720 * 2));
        sync = p + 8;
        put32(p, ((uint32_t) OP_JUMP << 28) | (1u << 24));
        put32(p + 4, sync);
        put32(sync, ((uint32_t) OP_SYNC << 28) | (odd ? ST_VRO : ST_VRE));
        put32(sync + 4, 0);
        put32(sync + 8, (uint32_t) OP_JUMP << 28);
        put32(sync + 12, PROG);

        dev->field    = !odd;
        dev->blanking = 0;
        bt_w(dev, 0, 0x10c, 0);
        bt_w(dev, 0, 0x114, PROG);
        bt_w(dev, 0, 0x10c, DMA_FIFO_ENABLE | DMA_RISC_ENABLE);
        bt_w(dev, 0, 0x100, 0xffffffff);

        /* the field's lines are out: interrupt, same FIELD, waiting at the SYNC */
        bt_field_timer(dev);
        assert(dev->video.int_stat & INT_RISCI);
        assert(!(dev->video.int_stat & INT_FDSR));
        assert(!!(bt_video_read(dev, 0x100) & INT_FIELD) == !odd);
        assert(bt_video_read(dev, 0x120) == sync);

        /* FIELD's edge: past it, waiting for the next field's data */
        bt_field_timer(dev);
        assert(!!(bt_video_read(dev, 0x100) & INT_FIELD) == odd);
        assert(bt_video_read(dev, 0x120) == PROG);
        assert(!(dev->video.int_stat & INT_FDSR));
    }

    /* a FIFO turned off in the blanking interval gets no stray VRO/VRE */
    bt_field_timer(dev);
    bt_w(dev, 0, 0x10c, 0);
    bt_field_timer(dev);
    assert(!dev->video.qcount);

    bt_close(dev);
}

int
main(void)
{
    video_input_set_host_ops(&src_ops);
    video_input_mode = VIDEO_INPUT_STREAM;

    {
        /* the source opens for its first consumer */
        video_input_consumer_t *c = video_input_consumer_attach(NULL, NULL);
        video_input_apply();
        test_shared_audio();
        test_line_out(&bt848_device);
        test_line_out(&bt849a_device);
        test_line_out(&cx878a_device);
        test_tuner(&bt848_device, false);
        test_tuner(&bt848a_device, true);
        test_tuner(&bt849a_device, true);
        test_tuner(&cx878a_device, false);
        test_tuner_standards(&bt848_device);
        test_tuner_standards(&cx878a_device);
        test_tuner_channels(&bt848_device);
        test_tv_stations(&bt848_device);
        test_tv_stations(&cx878a_device);
        test_model_fm_line_out(&bt848_device);
        test_model_fm_line_out(&cx878a_device);
        test_model_fm_setting(&bt848_device);
        test_model_fm_setting(&cx878a_device);
        test_rf_static(&bt848_device);
        test_rf_static(&cx878a_device);
        test_vreset_timing(&bt848_device);
        test_vreset_timing(&cx878a_device);
        test_878a_capture();
        video_input_consumer_detach(c);
    }

    video_input_shutdown();
    video_input_set_host_ops(NULL);
    printf("Bt848 tuner and audio tests passed\n");
    return 0;
}
