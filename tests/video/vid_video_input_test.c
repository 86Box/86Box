/* SPDX-License-Identifier: GPL-2.0-or-later
 * Unit tests for shared VM-wide video input, multi-consumer frame-pair pinning,
 * pause/resume, live source replacement, and capability resolution.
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
#include <86box/machine.h>
#include <86box/video.h>
#include <86box/thread.h>
#include <86box/vid_s3_scenic_mx2.h>
#include <86box/vid_video_input.h>

/* ---- Minimal stubs for standalone linking of vid_video_input.c ---- */
uint64_t tsc        = 0;
uint64_t TIMER_USEC = 1000;
int      machines_count = 0;

FILE *plat_fopen(const char *path, const char *mode) { return fopen(path, mode); }

void pclog(const char *fmt, ...) { (void) fmt; }

static int stub_mutex;
static int stub_mutex_depth;
mutex_t *thread_create_mutex(void) { return &stub_mutex; }
int      thread_wait_mutex(mutex_t *m) { assert(m == &stub_mutex); assert(stub_mutex_depth == 0); ++stub_mutex_depth; return 1; }
int      thread_release_mutex(mutex_t *m) { assert(m == &stub_mutex); assert(stub_mutex_depth == 1); --stub_mutex_depth; return 1; }

static char        stub_cfg_bios[64]    = "4mb";
static int         stub_cfg_vpx         = 0;
static int         stub_cfg_mx2         = 0;
static int         stub_cfg_mx2_vpx     = 0;
static const device_t *stub_internal_dev = NULL;
static const device_t *stub_card_devs[11] = { NULL };

typedef struct mem_kv_t {
    char key[64];
    char val[256];
    bool used;
} mem_kv_t;

typedef struct mem_sec_t {
    char     name[128];
    mem_kv_t kv[16];
    bool     used;
} mem_sec_t;

typedef struct mem_ini_t {
    mem_sec_t sec[8];
} mem_ini_t;

static mem_ini_t *stub_active_ini = NULL;

ini_t config_get_ini(void) { return (ini_t) stub_active_ini; }

ini_section_t ini_find_section(ini_t ini, const char *name)
{
    if (!ini)
        return (ini_section_t) (uintptr_t) 1;
    mem_ini_t *m = (mem_ini_t *) ini;
    for (int i = 0; i < 8; ++i) {
        if (m->sec[i].used && strcmp(m->sec[i].name, name) == 0)
            return (ini_section_t) &m->sec[i];
    }
    return NULL;
}

ini_section_t ini_find_or_create_section(ini_t ini, const char *name)
{
    ini_section_t s = ini_find_section(ini, name);
    if (s || !ini)
        return s;
    mem_ini_t *m = (mem_ini_t *) ini;
    for (int i = 0; i < 8; ++i) {
        if (!m->sec[i].used) {
            m->sec[i].used = true;
            snprintf(m->sec[i].name, sizeof(m->sec[i].name), "%s", name);
            memset(m->sec[i].kv, 0, sizeof(m->sec[i].kv));
            return (ini_section_t) &m->sec[i];
        }
    }
    return NULL;
}

char *ini_section_get_string(ini_section_t section, const char *name, char *def)
{
    if (!section)
        return def;
    if ((uintptr_t) section == 1u) {
        if (name && strcmp(name, "bios") == 0)
            return stub_cfg_bios;
        return def;
    }
    mem_sec_t *s = (mem_sec_t *) section;
    for (int i = 0; i < 16; ++i) {
        if (s->kv[i].used && strcmp(s->kv[i].key, name) == 0)
            return s->kv[i].val;
    }
    return def;
}

int ini_section_get_int(ini_section_t section, const char *name, int def)
{
    if (!section)
        return def;
    if ((uintptr_t) section == 1u) {
        if (name && strcmp(name, "vpx_capture") == 0)
            return stub_cfg_vpx;
        if (name && strcmp(name, "scenic_mx2") == 0)
            return stub_cfg_mx2;
        if (name && strcmp(name, "scenic_mx2_vpx") == 0)
            return stub_cfg_mx2_vpx;
        return def;
    }
    char *sv = ini_section_get_string(section, name, NULL);
    return sv ? atoi(sv) : def;
}

void ini_section_set_string(ini_section_t section, const char *name, const char *val)
{
    if (!section || (uintptr_t) section == 1u)
        return;
    mem_sec_t *s = (mem_sec_t *) section;
    for (int i = 0; i < 16; ++i) {
        if (s->kv[i].used && strcmp(s->kv[i].key, name) == 0) {
            snprintf(s->kv[i].val, sizeof(s->kv[i].val), "%s", val ? val : "");
            return;
        }
    }
    for (int i = 0; i < 16; ++i) {
        if (!s->kv[i].used) {
            s->kv[i].used = true;
            snprintf(s->kv[i].key, sizeof(s->kv[i].key), "%s", name);
            snprintf(s->kv[i].val, sizeof(s->kv[i].val), "%s", val ? val : "");
            return;
        }
    }
}

void ini_section_set_int(ini_section_t section, const char *name, int val)
{
    char buf[32];
    snprintf(buf, sizeof(buf), "%d", val);
    ini_section_set_string(section, name, buf);
}

void ini_section_delete_var(ini_section_t section, const char *name)
{
    if (!section || (uintptr_t) section == 1u)
        return;
    mem_sec_t *s = (mem_sec_t *) section;
    for (int i = 0; i < 16; ++i) {
        if (s->kv[i].used && strcmp(s->kv[i].key, name) == 0)
            s->kv[i].used = false;
    }
}

void ini_delete_section_if_empty(ini_t ini, ini_section_t section)
{
    (void) ini;
    if (!section || (uintptr_t) section == 1u)
        return;
    mem_sec_t *s = (mem_sec_t *) section;
    for (int i = 0; i < 16; ++i) {
        if (s->kv[i].used)
            return;
    }
    s->used = false;
}

void device_set_context(device_context_t *ctx, const device_t *dev, int inst)
{
    memset(ctx, 0, sizeof(*ctx));
    const char *n = dev && dev->name ? dev->name : "none";
    if (inst > 0)
        snprintf(ctx->name, sizeof(ctx->name), "%s #%d", n, inst);
    else
        snprintf(ctx->name, sizeof(ctx->name), "%s", n);
}

int device_available(const device_t *dev) { return dev != NULL; }

const device_t *machine_get_vid_device(int id)
{
    (void) id;
    return stub_internal_dev;
}

const device_t *video_card_getdevice(int card)
{
    if (card >= 0 && card < 11)
        return stub_card_devs[card];
    return NULL;
}

const device_t verite_v2200_research_device    = { .name = "V2200", .internal_name = "v2200" };
const device_t verite_hercules_thriller3d_device = { .name = "Thriller", .internal_name = "thriller" };
const device_t voodoo_3_3500_agp_device        = { .name = "V3 3500", .internal_name = "v3_3500" };
const device_t gd5446_pci_device               = { .name = "GD5446", .internal_name = "gd5446" };
const device_t gd5480_pci_device               = { .name = "GD5480", .internal_name = "gd5480" };
const device_t dummy_plain_device              = { .name = "Plain", .internal_name = "plain" };
static const device_config_t s3_digitizer_config[] = {
    { .name = "scenic_mx2_vpx", .type = CONFIG_SELECTION, .default_int = SCENIC_MX2_DIGITIZER_NONE },
    { .type = CONFIG_END }
};
const device_t s3_trio64vplus_pci_device       = { .name = "Trio64V+ PCI", .internal_name = "trio64vp_pci", .config = s3_digitizer_config };
const device_t s3_trio64vplus_vlb_device       = { .name = "Trio64V+ VLB", .internal_name = "trio64vp_vlb", .config = s3_digitizer_config };

/* ---- Deterministic mock host backend ---- */
typedef struct mock_frame_t {
    uint8_t  data[VIDEO_INPUT_WIDTH * VIDEO_INPUT_NTSC_HEIGHT * 2u];
    uint64_t seq;
    int      refcount;
} mock_frame_t;

typedef struct mock_host_t {
    uint64_t     next_seq;
    bool         paused;
    int          tag;
    mock_frame_t *active_frames[16];
} mock_host_t;

static int g_open_count      = 0;
static int g_close_count     = 0;
static int g_pause_true      = 0;
static int g_pause_false     = 0;
static int g_outstanding_refs = 0;

static void *
mock_open(const video_input_config_t *cfg, char *err_buf, size_t err_size)
{
    (void) err_buf;
    (void) err_size;
    ++g_open_count;
    mock_host_t *h = calloc(1, sizeof(*h));
    assert(h != NULL);
    h->tag      = (cfg && cfg->image_path && strcmp(cfg->image_path, "second") == 0) ? 2 : 1;
    h->next_seq = 1;
    return h;
}

static void
mock_close(void *ctx)
{
    mock_host_t *h = (mock_host_t *) ctx;
    assert(g_outstanding_refs == 0); /* All consumer refs must be released BEFORE close! */
    ++g_close_count;
    free(h);
}

static void
mock_set_paused(void *ctx, bool paused)
{
    mock_host_t *h = (mock_host_t *) ctx;
    h->paused      = paused;
    if (paused)
        ++g_pause_true;
    else
        ++g_pause_false;
}

static bool
mock_has_signal(void *ctx)
{
    return ctx != NULL;
}

static bool
mock_acquire_frame(void *ctx, uint64_t emu_time_us, video_input_frame_t *out, void **ref_out)
{
    (void) emu_time_us;
    mock_host_t  *h = (mock_host_t *) ctx;
    mock_frame_t *f = calloc(1, sizeof(*f));
    assert(f != NULL);
    f->seq      = h->next_seq++;
    f->refcount = 1;
    memset(f->data, (uint8_t) (h->tag * 32u + (f->seq & 0x1fu)), sizeof(f->data));

    out->data       = f->data;
    out->width      = VIDEO_INPUT_WIDTH;
    out->height     = VIDEO_INPUT_NTSC_HEIGHT;
    out->stride     = VIDEO_INPUT_WIDTH * 2u;
    out->standard   = VIDEO_INPUT_NTSC;
    out->has_signal = true;
    out->sequence   = f->seq;
    *ref_out        = f;
    ++g_outstanding_refs;
    return true;
}

static void
mock_release_frame(void *ctx, void *ref)
{
    (void) ctx;
    mock_frame_t *f = (mock_frame_t *) ref;
    if (f) {
        --g_outstanding_refs;
        free(f);
    }
}

static size_t g_audio_frames_asked = 0;

static size_t
mock_read_audio(void *ctx, int16_t *buf, size_t frames, uint64_t first)
{
    (void) ctx;
    g_audio_frames_asked += frames;
    for (size_t i = 0; i < frames * 2u; ++i) {
        const uint64_t sample = first * 2u + i;
        buf[i] = sample < 6 ? (int16_t) (100 + sample) : 0;
    }
    return frames;
}

static const video_input_host_ops_t mock_ops = {
    .open          = mock_open,
    .close         = mock_close,
    .set_paused    = mock_set_paused,
    .has_signal    = mock_has_signal,
    .acquire_frame = mock_acquire_frame,
    .release_frame = mock_release_frame,
    .validate      = NULL,
    .read_audio    = mock_read_audio,
};

typedef struct consumer_log_t {
    int  notify_count;
    bool last_active;
    bool last_pal;
} consumer_log_t;

static void
on_consumer_notify(void *priv, bool active, bool pal)
{
    consumer_log_t *log = (consumer_log_t *) priv;
    ++log->notify_count;
    log->last_active = active;
    log->last_pal    = pal;
}

static void
test_emu_time_conversion(void)
{
    /* TIMER_USEC is cycles per microsecond in 32.32 fixed point; tsc is whole cycles. */
    const uint64_t saved_tsc = tsc, saved_usec = TIMER_USEC;
    TIMER_USEC = 66ULL << 32; /* 66 MHz */
    tsc        = 66000000ULL; /* one second */
    assert(video_input_get_emu_time_us() == 1000000ULL);
    TIMER_USEC = (uint64_t) ((33333333.0 / 1000000.0) * (double) (1ULL << 32)); /* 33.33 MHz */
    tsc        = 33333333ULL * 10ULL; /* ten seconds */
    const uint64_t us = video_input_get_emu_time_us();
    assert(us >= 9999999ULL && us <= 10000001ULL);
    tsc        = saved_tsc;
    TIMER_USEC = saved_usec;
}

static void
test_producer_and_two_consumers(void)
{
    video_input_set_host_ops(&mock_ops);
    video_input_mode     = VIDEO_INPUT_IMAGE;
    video_input_standard = VIDEO_INPUT_NTSC;
    snprintf(video_input_image, sizeof(video_input_image), "first");

    consumer_log_t log_a = { 0 };
    consumer_log_t log_b = { 0 };

    video_input_consumer_t *ca = video_input_consumer_attach(on_consumer_notify, &log_a);
    video_input_consumer_t *cb = video_input_consumer_attach(on_consumer_notify, &log_b);
    assert(ca != NULL && cb != NULL);

    video_input_sync_active();
    assert(g_open_count == 1);
    assert(log_a.last_active && !log_a.last_pal);
    assert(log_b.last_active && !log_b.last_pal);

    /* Consumer A starts even/odd pair -> gets seq 1. */
    video_input_frame_t fa0 = { 0 }, fb0 = { 0 }, fa1 = { 0 }, fa2 = { 0 };
    assert(video_input_consumer_acquire_frame(ca, false, &fa0));
    assert(fa0.sequence == 1);
    assert(g_outstanding_refs == 1);

    /* Consumer B advances producer -> gets seq 2, while A still pins seq 1! */
    assert(video_input_consumer_acquire_frame(cb, false, &fb0));
    assert(fb0.sequence == 2);
    assert(g_outstanding_refs == 2);

    /* Consumer A acquires odd field -> must still get seq 1 (same pair). */
    assert(video_input_consumer_acquire_frame(ca, true, &fa1));
    assert(fa1.sequence == 1);
    assert(fa1.data == fa0.data);
    assert(g_outstanding_refs == 2);

    /* Consumer A acquires next even field -> advances to seq 3. */
    assert(video_input_consumer_acquire_frame(ca, false, &fa2));
    assert(fa2.sequence == 3);
    assert(g_outstanding_refs == 2);

    /* The source supplies three frames, then silence. */
    int16_t audio[8] = { 0 };
    assert(video_input_read_audio(audio, 4) == 4);
    assert(audio[0] == 100 && audio[5] == 105 && audio[6] == 0);
    assert(g_audio_frames_asked == 5); /* Includes the interpolation lookahead. */

    /* Pause / resume forwarding. */
    g_pause_true  = 0;
    g_pause_false = 0;
    video_input_set_paused(true);
    video_input_set_paused(false);
    assert(g_pause_true == 1 && g_pause_false == 1);

    /* Live source replacement: releases all consumer refs before closing old source. */
    snprintf(video_input_image, sizeof(video_input_image), "second");
    video_input_standard = VIDEO_INPUT_PAL;
    video_input_apply();
    assert(g_close_count == 1);
    assert(g_open_count == 2);
    assert(g_outstanding_refs == 0);
    assert(log_a.last_active && log_a.last_pal);

    video_input_frame_t fnew = { 0 };
    assert(video_input_consumer_acquire_frame(ca, false, &fnew));
    assert(fnew.data[0] == (uint8_t) (2u * 32u + 1u));

    /* Detaching first consumer keeps source open; detaching last closes it. */
    video_input_consumer_detach(ca);
    assert(g_close_count == 1);
    video_input_consumer_detach(cb);
    assert(g_close_count == 2);
    assert(g_outstanding_refs == 0);
    assert(video_input_read_audio(audio, 4) == 0); /* no source open */

    video_input_set_host_ops(NULL);
}

static void
test_capability_resolver(void)
{
    const device_t flagged_card = { .flags = DEVICE_PCI | DEVICE_VIDEO_IN };
    assert(video_input_device_is_capable(&flagged_card, 1));

    stub_card_devs[8] = &verite_v2200_research_device;
    stub_card_devs[3] = &verite_hercules_thriller3d_device;
    stub_card_devs[4] = &voodoo_3_3500_agp_device;
    stub_card_devs[5] = &gd5446_pci_device;
    stub_card_devs[6] = &gd5480_pci_device;
    stub_card_devs[7] = &dummy_plain_device;

    /* Plain card is not */
    assert(!video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 7, 0 }));

#ifdef RDV2X_RESEARCH_CARD
    /* V2200 is always capable */
    assert(video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 8, 0 }));

    /* Thriller 4 MB is not capable; 8 MB is capable */
    strcpy(stub_cfg_bios, "4mb");
    assert(!video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 3, 0 }));
    strcpy(stub_cfg_bios, "8mb");
    assert(video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 3, 0 }));
#endif

    /* Voodoo3 3500 variants vs Compaq OEM */
    strcpy(stub_cfg_bios, "voodoo3_3500_agp_ntsc");
    assert(video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 4, 0 }));
    strcpy(stub_cfg_bios, "voodoo3_3500_agp_pal");
    assert(video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 4, 0 }));
    strcpy(stub_cfg_bios, "voodoo3_3500_se_agp");
    assert(video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 4, 0 }));
    strcpy(stub_cfg_bios, "voodoo3_3500_si_agp");
    assert(video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 4, 0 }));
    strcpy(stub_cfg_bios, "compaq_voodoo3_3500_agp");
    assert(!video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 4, 0 }));

    /* GD5446 / GD5480 opt-in */
    stub_cfg_vpx = 0;
    assert(!video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 5, 0 }));
    assert(!video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 6, 0 }));
    stub_cfg_vpx = 1;
    assert(video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 5, 0 }));
    assert(video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 0, 6 })); /* Secondary adapter */
    assert(video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 7, 0, 0, 6 }));

    /* Onboard internal video */
    stub_internal_dev = &gd5446_pci_device;
    stub_cfg_vpx      = 1;
    assert(video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { VID_INTERNAL, 0 }));
    stub_cfg_vpx = 0;
    assert(!video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { VID_INTERNAL, 0 }));

    /* Trio64V+: a Scenic/MX2 board with its digitizer */
    stub_card_devs[9]  = &s3_trio64vplus_pci_device;
    stub_card_devs[10] = &s3_trio64vplus_vlb_device;
    stub_cfg_mx2       = 1;
    stub_cfg_mx2_vpx   = SCENIC_MX2_DIGITIZER_NONE;
    assert(!video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 9, 0 }));
    stub_cfg_mx2_vpx = SCENIC_MX2_DIGITIZER_VPX;
    assert(video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 9, 0 }));
    assert(video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 10, 0 }));
    stub_cfg_mx2_vpx = SCENIC_MX2_DIGITIZER_SAA7110;
    assert(video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 0, 9 })); /* Secondary adapter */
    stub_cfg_mx2 = 0;
    assert(!video_input_vm_is_capable(0, (const int[GFXCARD_MAX]) { 9, 0 }));

    /* ViRGE: the legacy zero setting uses the direct port, and S3 Live needs no MX2. */
    const device_t virge = { .flags = DEVICE_PCI | DEVICE_VIDEO_IN, .config = s3_digitizer_config };
    stub_cfg_mx2_vpx = SCENIC_MX2_DIGITIZER_NONE;
    assert(video_input_device_is_capable(&virge, 1));
    stub_cfg_mx2_vpx = S3_VIDEO_INPUT_SAA7110_TUNER;
    stub_cfg_mx2     = 0;
    assert(video_input_device_is_capable(&virge, 1));
    stub_cfg_mx2_vpx = SCENIC_MX2_DIGITIZER_SAA7110;
    assert(!video_input_device_is_capable(&virge, 1));
    stub_cfg_mx2 = 1;
    assert(video_input_device_is_capable(&virge, 1));
    stub_cfg_mx2_vpx = S3_VIDEO_INPUT_DISABLED;
    assert(!video_input_device_is_capable(&virge, 1));

    stub_cfg_mx2 = 0;
    stub_cfg_mx2_vpx = SCENIC_MX2_DIGITIZER_NONE;
}

static void
test_config_persistence_and_migration(void)
{
    stub_card_devs[8] = &verite_v2200_research_device;
    stub_card_devs[4] = &voodoo_3_3500_agp_device;
    stub_card_devs[7] = &dummy_plain_device;

    /* 1. One-time migration: primary takes precedence over secondary when both enabled. */
    mem_ini_t ini;
    char legacy_ffmpeg[sizeof(video_input_ffmpeg)];
    strcpy(video_input_ffmpeg, "global-ffmpeg.exe");
    memset(&ini, 0, sizeof(ini));
    ini_section_t pri = ini_find_or_create_section(&ini, "V2200 #1");
    ini_section_set_int(pri, "vin_source_mode", 1); /* File */
    ini_section_set_int(pri, "vin_standard", 1);    /* PAL */
    ini_section_set_string(pri, "vin_file", "pri.mp4");
    ini_section_set_string(pri, "vin_ffmpeg", "ffmpeg.exe");
    ini_section_t sec = ini_find_or_create_section(&ini, "V3 3500 #2");
    ini_section_set_int(sec, "vin_source_mode", 2); /* Stream */
    ini_section_set_string(sec, "vin_url", "rtsp://sec");

    video_input_load_ini(&ini, 0, (const int[GFXCARD_MAX]) { 8, 4 }, NULL, legacy_ffmpeg, sizeof(legacy_ffmpeg));
    assert(video_input_mode == VIDEO_INPUT_FILE);
    assert(video_input_standard == VIDEO_INPUT_PAL);
    assert(strcmp(video_input_file, "pri.mp4") == 0);
    assert(strcmp(legacy_ffmpeg, "ffmpeg.exe") == 0);
    assert(strcmp(video_input_ffmpeg, "global-ffmpeg.exe") == 0);
    assert(video_input_configured == 1);
    /* Legacy keys deleted */
    assert(ini_find_section(&ini, "V2200 #1") == NULL);
    assert(ini_find_section(&ini, "V3 3500 #2") == NULL);

    /* Save and verify [Video] keys written, then reload on non-capable card -> retained! */
    video_input_save_ini(&ini);
    ini_section_t vid = ini_find_section(&ini, "Video");
    assert(vid != NULL);
    assert(ini_section_get_int(vid, "video_input_mode", -1) == VIDEO_INPUT_FILE);
    assert(ini_section_get_int(vid, "video_input_standard", -1) == VIDEO_INPUT_PAL);
    assert(strcmp(ini_section_get_string(vid, "video_input_file", ""), "pri.mp4") == 0);

    video_input_load_ini(&ini, 0, (const int[GFXCARD_MAX]) { 7, 0 }, NULL, legacy_ffmpeg, sizeof(legacy_ffmpeg)); /* Plain card */
    assert(video_input_mode == VIDEO_INPUT_FILE);
    assert(strcmp(video_input_file, "pri.mp4") == 0);
    assert(legacy_ffmpeg[0] == '\0');
    assert(strcmp(video_input_ffmpeg, "global-ffmpeg.exe") == 0);
    video_input_save_ini(&ini);
    assert(ini_section_get_int(ini_find_section(&ini, "Video"), "video_input_mode", -1) == VIDEO_INPUT_FILE);

    /* 2. Secondary used when primary is off/absent. */
    memset(&ini, 0, sizeof(ini));
    pri = ini_find_or_create_section(&ini, "V2200 #1");
    ini_section_set_int(pri, "vin_source_mode", 0);
    sec = ini_find_or_create_section(&ini, "V3 3500 #2");
    ini_section_set_int(sec, "vin_source_mode", 2);
    ini_section_set_string(sec, "vin_url", "rtsp://sec2");

    video_input_load_ini(&ini, 0, (const int[GFXCARD_MAX]) { 8, 4 }, NULL, legacy_ffmpeg, sizeof(legacy_ffmpeg));
    assert(video_input_mode == VIDEO_INPUT_STREAM);
    assert(strcmp(video_input_url, "rtsp://sec2") == 0);

    /* 3. Explicit [Video] video_input_mode = 0 (Off) takes precedence over legacy vin_*. */
    memset(&ini, 0, sizeof(ini));
    vid = ini_find_or_create_section(&ini, "Video");
    ini_section_set_int(vid, "video_input_mode", VIDEO_INPUT_OFF);
    ini_section_set_string(vid, "video_input_ffmpeg", "vm-ffmpeg.exe");
    pri = ini_find_or_create_section(&ini, "V2200 #1");
    ini_section_set_int(pri, "vin_source_mode", 1);
    ini_section_set_string(pri, "vin_file", "ignored.mp4");

    video_input_load_ini(&ini, 0, (const int[GFXCARD_MAX]) { 8, 0 }, NULL, legacy_ffmpeg, sizeof(legacy_ffmpeg));
    assert(video_input_mode == VIDEO_INPUT_OFF);
    assert(video_input_configured == 1);
    assert(strcmp(legacy_ffmpeg, "vm-ffmpeg.exe") == 0);
    assert(strcmp(video_input_ffmpeg, "global-ffmpeg.exe") == 0);
    video_input_save_ini(&ini);
    assert(ini_section_get_int(vid, "video_input_mode", -1) == VIDEO_INPUT_OFF);
    assert(ini_section_get_string(vid, "video_input_ffmpeg", NULL) == NULL);
    video_input_ffmpeg[0] = '\0';
}

static void
test_standard_variants(void)
{
    mem_ini_t ini = { 0 };
    char legacy_ffmpeg[sizeof(video_input_ffmpeg)];
    video_input_field_t field = { .consumer = video_input_consumer_attach(NULL, NULL) };
    assert(field.consumer != NULL);

    for (int standard = 0; standard < VIDEO_INPUT_STANDARD_COUNT; ++standard) {
        const bool is_50hz = standard != VIDEO_INPUT_NTSC_M && standard != VIDEO_INPUT_NTSC_M_JP &&
                             standard != VIDEO_INPUT_NTSC_KR && standard != VIDEO_INPUT_PAL_M &&
                             standard != VIDEO_INPUT_PAL_60;
        video_input_mode       = VIDEO_INPUT_PATTERN;
        video_input_standard   = standard;
        video_input_configured = 1;
        video_input_save_ini(&ini);
        video_input_load_ini(&ini, 0, (const int[GFXCARD_MAX]) { 0, 0 }, NULL, legacy_ffmpeg, sizeof(legacy_ffmpeg));
        assert(video_input_standard == standard);
        assert(video_input_is_50hz() == is_50hz);

        video_input_field_reset(&field);
        video_input_apply();
        video_input_set_emu_time_override(true, 0);
        assert(video_input_field_next(&field));
        assert(field.frame.standard == (video_input_standard_t) standard);
        assert(field.frame.height == (is_50hz ? 576u : 480u));
        assert(field.frame.sequence == 0);

        video_input_set_emu_time_override(true, 35000);
        assert(video_input_field_next(&field));
        assert(field.frame.sequence == 0);
        assert(video_input_field_next(&field));
        assert(field.frame.sequence == (is_50hz ? 0u : 1u));
    }

    ini_section_t video = ini_find_section(&ini, "Video");
    ini_section_set_int(video, "video_input_standard", VIDEO_INPUT_STANDARD_COUNT);
    video_input_load_ini(&ini, 0, (const int[GFXCARD_MAX]) { 0, 0 }, NULL, legacy_ffmpeg, sizeof(legacy_ffmpeg));
    assert(video_input_standard == VIDEO_INPUT_NTSC_M);
    video_input_shutdown();
    video_input_consumer_detach(field.consumer);
    video_input_set_emu_time_override(false, 0);
}

/* Channel plans, and the RF channel kept in [Video] unless it is the default. */
static void
test_rf_channels(void)
{
    mem_ini_t ini = { 0 };
    char      legacy_ffmpeg[sizeof(video_input_ffmpeg)];

    assert(video_input_rf_channel_hz(VIDEO_INPUT_NTSC_M, 3) == 61250000u);
    assert(video_input_rf_channel_hz(VIDEO_INPUT_PAL_N, 4) == 67250000u);
    assert(video_input_rf_channel_hz(VIDEO_INPUT_NTSC_M, 5) == 77250000u);
    assert(video_input_rf_channel_hz(VIDEO_INPUT_NTSC_M, 1) == 0);
    assert(video_input_rf_channel_hz(VIDEO_INPUT_NTSC_M_JP, 2) == 97250000u);
    assert(video_input_rf_channel_hz(VIDEO_INPUT_PAL_B, 2) == 48250000u);
    assert(video_input_rf_channel_hz(VIDEO_INPUT_SECAM_B, 5) == 175250000u);
    assert(video_input_rf_channel_hz(VIDEO_INPUT_PAL_B, 12) == 224250000u);
    assert(video_input_rf_channel_hz(VIDEO_INPUT_PAL_D, 3) == 77250000u);
    assert(video_input_rf_channel_hz(VIDEO_INPUT_SECAM_D, 6) == 175250000u);
    assert(video_input_rf_channel_hz(VIDEO_INPUT_SECAM_LC, 3) == 60500000u);
    assert(video_input_rf_channel_hz(VIDEO_INPUT_PAL_G, 21) == 471250000u);
    assert(video_input_rf_channel_hz(VIDEO_INPUT_PAL_I, 36) == 591250000u);
    assert(video_input_rf_channel_hz(VIDEO_INPUT_SECAM_K, 69) == 855250000u);
    assert(video_input_rf_channel_hz(VIDEO_INPUT_PAL_60, 20) == 0);
    assert(video_input_rf_default_channel(VIDEO_INPUT_SECAM_L) == 36);
    assert(video_input_rf_channel_for(VIDEO_INPUT_PAL_G, 0) == 36);
    assert(video_input_rf_channel_for(VIDEO_INPUT_PAL_G, 44) == 44);
    assert(video_input_rf_channel_for(VIDEO_INPUT_NTSC_M, 44) == 44);
    assert(video_input_rf_channel_for(VIDEO_INPUT_NTSC_M, 70) == 3);

    /* PAL-D/K selects the China mainland DS plan; legacy PAL-D keeps OIRT. */
    assert(video_input_rf_channel_count(VIDEO_INPUT_PAL_DK) == 68);
    assert(video_input_rf_default_channel(VIDEO_INPUT_PAL_DK) == 1);
    assert(video_input_rf_channel_hz(VIDEO_INPUT_PAL_DK, 0) == 0);
    assert(video_input_rf_channel_hz(VIDEO_INPUT_PAL_DK, 69) == 0);
    assert(video_input_rf_channel_for(VIDEO_INPUT_PAL_DK, 69) == 1);
    for (int n = 1; n <= 68; ++n) {
        uint32_t picture;
        if (n <= 3)
            picture = 49750000u + 8000000u * (uint32_t) (n - 1);
        else if (n <= 5)
            picture = 77250000u + 8000000u * (uint32_t) (n - 4);
        else if (n <= 12)
            picture = 168250000u + 8000000u * (uint32_t) (n - 6);
        else if (n <= 24)
            picture = 471250000u + 8000000u * (uint32_t) (n - 13);
        else
            picture = 607250000u + 8000000u * (uint32_t) (n - 25);
        char name[16], expected[16];
        assert(video_input_rf_channel_at(VIDEO_INPUT_PAL_DK, n - 1) == n);
        assert(video_input_rf_channel_hz(VIDEO_INPUT_PAL_DK, n) == picture);
        assert(video_input_rf_channel_name(VIDEO_INPUT_PAL_DK, n, name, sizeof(name)) == VIDEO_INPUT_RF_NAME_PREFIXED);
        snprintf(expected, sizeof(expected), "DS-%d", n);
        assert(strcmp(name, expected) == 0);
    }
    {
        char name[16];
        assert(video_input_rf_default_channel(VIDEO_INPUT_PAL_D) == 1);
        assert(video_input_rf_channel_hz(VIDEO_INPUT_PAL_D, 3) == 77250000u);
        assert(video_input_rf_channel_name(VIDEO_INPUT_PAL_D, 3, name, sizeof(name)) == VIDEO_INPUT_RF_NAME_PREFIXED);
        assert(strcmp(name, "R3") == 0);
    }

    video_input_mode       = VIDEO_INPUT_PATTERN;
    video_input_standard   = VIDEO_INPUT_PAL_G;
    video_input_rf_channel = 44;
    video_input_configured = 1;
    video_input_save_ini(&ini);
    video_input_rf_channel = 0;
    video_input_load_ini(&ini, 0, (const int[GFXCARD_MAX]) { 0, 0 }, NULL, legacy_ffmpeg, sizeof(legacy_ffmpeg));
    assert(video_input_rf_channel == 44);

    video_input_rf_channel = 36;
    video_input_save_ini(&ini);
    assert(ini_section_get_int(ini_find_section(&ini, "Video"), "video_input_rf_channel", -1) == -1);
    video_input_load_ini(&ini, 0, (const int[GFXCARD_MAX]) { 0, 0 }, NULL, legacy_ffmpeg, sizeof(legacy_ffmpeg));
    assert(video_input_rf_channel == 0);
    video_input_standard = VIDEO_INPUT_NTSC;
    video_input_mode     = VIDEO_INPUT_OFF;
}

static void
test_builtin_sources(void)
{
    video_input_set_host_ops(NULL);
    video_input_mode     = VIDEO_INPUT_PATTERN;
    video_input_standard = VIDEO_INPUT_PAL;

    video_input_field_t field = { .consumer = video_input_consumer_attach(NULL, NULL) };
    video_input_field_reset(&field);
    video_input_apply();

    video_input_set_emu_time_override(true, 0);
    assert(video_input_field_next(&field));
    assert(!field.odd && field.frame.sequence == 0);
    assert(field.frame.width == VIDEO_INPUT_RAW_WIDTH && field.frame.height == VIDEO_INPUT_PAL_HEIGHT);

    uint8_t line[VIDEO_INPUT_RAW_WIDTH * 2];
    assert(video_input_field_yuyv_line(&field, 0, line, VIDEO_INPUT_RAW_WIDTH));
    assert(memcmp(line, (const uint8_t[]) { 180, 128, 180, 128 }, 4) == 0);

    const uint8_t *first = field.frame.data;
    video_input_set_emu_time_override(true, 40000);
    assert(video_input_field_next(&field));
    assert(field.odd && field.frame.data == first && field.frame.sequence == 0);
    assert(video_input_field_next(&field));
    assert(!field.odd && field.frame.sequence == 1);

    video_input_shutdown();
    video_input_consumer_detach(field.consumer);
    video_input_set_emu_time_override(false, 0);
}

int
main(void)
{
    test_emu_time_conversion();
    test_producer_and_two_consumers();
    assert(stub_mutex_depth == 0);
    test_capability_resolver();
    test_config_persistence_and_migration();
    test_standard_variants();
    test_rf_channels();
    test_builtin_sources();
    printf("vid_video_input_test: ALL PASSED\n");
    return 0;
}
