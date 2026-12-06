/* SPDX-License-Identifier: GPL-2.0-or-later
 * Shared VM-wide video input hub, consumer frame-pair pinning, and capability resolver.
 */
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
#include <86box/timer.h>
#include <86box/thread.h>
#include <86box/video.h>
#include <86box/vid_s3_scenic_mx2.h>
#include <86box/vid_video_input.h>

#ifdef RDV2X_RESEARCH_CARD
extern const device_t verite_v2200_research_device;
extern const device_t verite_hercules_thriller3d_device;
#endif

int  video_input_mode       = VIDEO_INPUT_OFF;
int  video_input_standard   = VIDEO_INPUT_NTSC;
int  video_input_configured = 0;
char video_input_image[1024];
char video_input_file[1024];
char video_input_url[1024];
char video_input_ffmpeg[1024];
int  video_input_rf_channel = 0;

/* The source audio already pulled, kept for the readers behind the first. */
#define AUDIO_HUB_FRAMES 16384u

/* A picture and sound source: the VM's video input, or a TV station's
 * programme (opened on first use). */
struct video_input_source_t {
    const video_input_host_ops_t *ops; /* while open */
    void                         *ctx;
    bool                          is_main;
    bool                          tried; /* station programmes open once */
    int                           mode;
    char                          path[1024];
    uint64_t                      epoch; /* changes with every open and close */
    /* The hub holds programme frames [hub_wr - hub_fill, hub_wr). */
    uint64_t                      hub_wr;
    uint64_t                      hub_fill;
    uint64_t                      hub_gen; /* changes when the programme clock restarts */
    bool                          hub_valid;
    uint64_t                      clock_last; /* the programme frame due at the last read */
    /* For a source without its own clock: emulated time since it opened. */
    bool                          clock_based;
    uint64_t                      clock_emu_us, clock_us;
    int16_t                       hub[AUDIO_HUB_FRAMES * 2u];
    struct video_input_source_t  *next;
};

struct video_input_consumer_t {
    video_input_notify_cb_t        on_change;
    void                          *priv;
    video_input_source_t          *src;      /* what it receives; NULL: nothing */
    video_input_source_t          *held_src; /* where held_ref came from */
    void                          *held_ref;
    video_input_frame_t            held_frame;
    struct video_input_consumer_t *next;
};

/* Sources are opened and closed on the CPU thread (resets) or on the UI
 * thread while the CPU is parked (live Apply); station programmes also open
 * on first use from the sound thread. Pause changes arrive from whichever
 * thread changes the run state. host_lock serializes every source access. */
static mutex_t                      *host_lock;
static const video_input_host_ops_t *host_ops;
static video_input_source_t          main_source = { .is_main = true };
static video_input_source_t         *station_sources;
static uint64_t                      source_epochs;
static video_input_consumer_t       *consumers;
static bool                          current_paused;
static bool                          stations_present;
static bool                          emu_time_override_enabled;
static uint64_t                      emu_time_override_us;

static void
host_lock_acquire(void)
{
    if (host_lock)
        thread_wait_mutex(host_lock);
}

static void
host_lock_release(void)
{
    if (host_lock)
        thread_release_mutex(host_lock);
}

/* Callers hold host_lock. */
static void
release_consumer_frame(video_input_consumer_t *c)
{
    if (c && c->held_ref) {
        if (c->held_src && c->held_src->ops && c->held_src->ops->release_frame)
            c->held_src->ops->release_frame(c->held_src->ctx, c->held_ref);
        c->held_ref = NULL;
    }
    if (c) {
        c->held_src = NULL;
        memset(&c->held_frame, 0, sizeof(c->held_frame));
    }
}

static void
notify_all_consumers(void)
{
    const bool active  = main_source.ctx != NULL || stations_present;
    const bool is_50hz = video_input_is_50hz();
    for (video_input_consumer_t *c = consumers; c != NULL; c = c->next) {
        if (c->on_change)
            c->on_change(c->priv, active, is_50hz);
    }
}

/* Callers hold host_lock. Forgets the pulled audio and the clock. */
static void
audio_hub_reset(video_input_source_t *s)
{
    s->hub_wr      = 0;
    s->hub_fill    = 0;
    s->hub_valid   = false;
    s->hub_gen++;
    s->clock_last  = 0;
    s->clock_based = false;
    s->clock_us    = 0;
}

/* Callers hold host_lock. */
static void
close_source(video_input_source_t *s)
{
    s->epoch = ++source_epochs;
    audio_hub_reset(s);
    for (video_input_consumer_t *c = consumers; c != NULL; c = c->next) {
        if (c->held_src == s)
            release_consumer_frame(c);
    }
    if (s->ctx) {
        if (s->ops && s->ops->close)
            s->ops->close(s->ctx);
        s->ctx = NULL;
    }
    s->ops   = NULL;
    s->tried = false;
}

static void
close_host_source(void)
{
    close_source(&main_source);
}

static void
close_station_sources(void)
{
    for (video_input_source_t *s = station_sources; s != NULL; s = s->next)
        close_source(s);
}

static const video_input_host_ops_t *
source_ops(int mode)
{
    const video_input_host_ops_t *native = video_input_native_ops(mode);
    return native ? native : host_ops;
}

static video_input_config_t
current_config(void)
{
    video_input_config_t cfg;
    cfg.mode        = video_input_mode;
    cfg.standard    = video_input_standard;
    cfg.image_path  = video_input_image;
    cfg.file_path   = video_input_file;
    cfg.stream_url  = video_input_url;
    cfg.ffmpeg_path = video_input_ffmpeg;
    return cfg;
}

/* Opens a station's programme the first time it is received. Callers hold
 * host_lock. Returns whether the source is open. */
static bool
source_ready(video_input_source_t *s)
{
    if (!s)
        return false;
    if (!s->is_main && !s->tried) {
        s->tried = true;
        const video_input_host_ops_t *ops = source_ops(s->mode);
        if (ops && ops->open) {
            const video_input_config_t cfg = {
                .mode        = s->mode,
                .standard    = video_input_standard,
                .image_path  = s->path,
                .file_path   = s->path,
                .stream_url  = s->path,
                .ffmpeg_path = video_input_ffmpeg
            };
            char err[256];
            err[0] = '\0';
            s->ctx = ops->open(&cfg, err, sizeof(err));
            if (!s->ctx && err[0] != '\0')
                pclog("TV station: %s\n", err);
            if (s->ctx) {
                s->ops    = ops;
                s->epoch = ++source_epochs;
                audio_hub_reset(s);
                if (ops->set_paused)
                    ops->set_paused(s->ctx, current_paused);
            }
        }
    }
    return s->ctx != NULL;
}

void
video_input_set_host_ops(const video_input_host_ops_t *ops)
{
    /* Called on the main thread before emulation starts. */
    if (!host_lock)
        host_lock = thread_create_mutex();
    host_lock_acquire();
    close_host_source();
    close_station_sources();
    host_ops = ops;
    host_lock_release();
}

bool
video_input_has_host_backend(void)
{
    return host_ops != NULL;
}

bool
video_input_is_50hz(void)
{
    return video_input_standard_is_50hz(video_input_standard);
}

enum {
    RF_PLAN_US,
    RF_PLAN_JP,
    RF_PLAN_CCIR_VHF,
    RF_PLAN_OIRT_VHF,
    RF_PLAN_FR_VHF,
    RF_PLAN_UHF
};

static const video_input_rf_plan_t rf_plans[] = {
    [RF_PLAN_US]       = { "", 3, 4, 3 },
    [RF_PLAN_JP]       = { "J", 1, 2, 1 },
    [RF_PLAN_CCIR_VHF] = { "E", 2, 12, 2 },
    [RF_PLAN_OIRT_VHF] = { "R", 1, 12, 1 },
    [RF_PLAN_FR_VHF]   = { "", 2, 4, 2 },
    [RF_PLAN_UHF]      = { "E", 21, 69, 36 }
};

static int
rf_plan_index(int standard)
{
    switch (standard) {
        case VIDEO_INPUT_NTSC_M:
        case VIDEO_INPUT_NTSC_KR:
        case VIDEO_INPUT_PAL_M:
        case VIDEO_INPUT_PAL_N:
        case VIDEO_INPUT_PAL_NC:
            return RF_PLAN_US;
        case VIDEO_INPUT_NTSC_M_JP:
            return RF_PLAN_JP;
        case VIDEO_INPUT_PAL_B:
        case VIDEO_INPUT_SECAM_B:
            return RF_PLAN_CCIR_VHF;
        case VIDEO_INPUT_PAL_D:
        case VIDEO_INPUT_SECAM_D:
            return RF_PLAN_OIRT_VHF;
        case VIDEO_INPUT_SECAM_LC:
            return RF_PLAN_FR_VHF;
        default: /* G/H/I/K/L, and PAL-60 from a European VCR's modulator */
            return RF_PLAN_UHF;
    }
}

const video_input_rf_plan_t *
video_input_rf_plan(int standard)
{
    return &rf_plans[rf_plan_index(standard)];
}

uint32_t
video_input_rf_channel_hz(int standard, int channel)
{
    static const uint32_t oirt_band1_2[] = { 49750000, 59250000, 77250000, 85250000, 93250000 };
    static const uint32_t fr_band1[]     = { 55750000, 60500000, 63750000 };
    const int             plan           = rf_plan_index(standard);

    if (channel < rf_plans[plan].first || channel > rf_plans[plan].last)
        return 0;
    switch (plan) {
        case RF_PLAN_US:
            return 61250000u + 6000000u * (channel - 3);
        case RF_PLAN_JP:
            return 91250000u + 6000000u * (channel - 1);
        case RF_PLAN_CCIR_VHF:
            if (channel <= 4)
                return 48250000u + 7000000u * (channel - 2);
            return 175250000u + 7000000u * (channel - 5);
        case RF_PLAN_OIRT_VHF:
            if (channel <= 5)
                return oirt_band1_2[channel - 1];
            return 175250000u + 8000000u * (channel - 6);
        case RF_PLAN_FR_VHF:
            return fr_band1[channel - 2];
        default:
            return 471250000u + 8000000u * (channel - 21);
    }
}

int
video_input_rf_channel_for(int standard, int channel)
{
    const video_input_rf_plan_t *plan = video_input_rf_plan(standard);

    return (channel >= plan->first && channel <= plan->last) ? channel : plan->def;
}

static const device_config_t *
video_input_find_s3_digitizer(const device_t *dev)
{
    for (const device_config_t *option = dev->config; option && option->type != CONFIG_END; option++) {
        if (option->type == CONFIG_SELECTION && !strcmp(option->name, "scenic_mx2_vpx"))
            return option;
    }
    return NULL;
}

bool
video_input_device_is_capable(const device_t *dev, int instance)
{
    if (!dev)
        return false;

#ifdef RDV2X_RESEARCH_CARD
    if (dev == &verite_v2200_research_device)
        return true;

    if (dev == &verite_hercules_thriller3d_device) {
        device_context_t ctx;
        device_set_context(&ctx, dev, instance);
        const char *bios = config_get_string(ctx.name, "bios", "4mb");
        return bios != NULL && strcmp(bios, "8mb") == 0;
    }
#endif

    if (dev == &voodoo_3_3500_agp_device) {
        device_context_t ctx;
        device_set_context(&ctx, dev, instance);
        const char *bios = config_get_string(ctx.name, "bios", "voodoo3_3500_si_agp");
        return bios == NULL || strcmp(bios, "compaq_voodoo3_3500_agp") != 0;
    }

    if (dev == &gd5446_pci_device || dev == &gd5480_pci_device) {
        device_context_t ctx;
        device_set_context(&ctx, dev, instance);
        return config_get_int(ctx.name, "vpx_capture", 0) != 0;
    }

    const device_config_t *digitizer = video_input_find_s3_digitizer(dev);
    if (digitizer) {
        device_context_t ctx;
        device_set_context(&ctx, dev, instance);
        const int selection = config_get_int(ctx.name, digitizer->name, digitizer->default_int);
        if (selection == SCENIC_MX2_DIGITIZER_NONE)
            return (dev->flags & DEVICE_VIDEO_IN) != 0;
        return (selection == SCENIC_MX2_DIGITIZER_VPX || selection == SCENIC_MX2_DIGITIZER_VPX_TUNER ||
                selection == SCENIC_MX2_DIGITIZER_SAA7110) &&
               config_get_int(ctx.name, "scenic_mx2", 0) != 0;
    }

    return (dev->flags & DEVICE_VIDEO_IN) != 0;
}

bool
video_input_vm_is_capable(int machine_id, int primary_card, int secondary_card)
{
    if (primary_card == VID_INTERNAL) {
        const device_t *dev = machine_get_vid_device(machine_id);
        if (dev && device_available(dev) && video_input_device_is_capable(dev, 0))
            return true;
    } else if (primary_card > VID_INTERNAL) {
        const device_t *dev = video_card_getdevice(primary_card);
        if (video_input_device_is_capable(dev, 1))
            return true;
    }

    if (secondary_card > VID_INTERNAL) {
        const device_t *dev = video_card_getdevice(secondary_card);
        if (video_input_device_is_capable(dev, 2))
            return true;
    }

    return false;
}

void
video_input_apply(void)
{
    host_lock_acquire();
    close_host_source();
    /* The stations' programmes reopen in the (new) standard. */
    close_station_sources();

    const video_input_host_ops_t *ops = source_ops(video_input_mode);
    if (consumers && ops && ops->open && video_input_mode != VIDEO_INPUT_OFF) {
        const video_input_config_t cfg = current_config();
        char                       err[256];
        err[0]          = '\0';
        main_source.ctx = ops->open(&cfg, err, sizeof(err));
        if (!main_source.ctx && err[0] != '\0')
            pclog("Video input: %s\n", err);
        if (main_source.ctx) {
            main_source.ops = ops;
            if (ops->set_paused)
                ops->set_paused(main_source.ctx, current_paused);
        }
    }
    host_lock_release();

    notify_all_consumers();
}

void
video_input_sync_active(void)
{
    const bool want_active = (consumers != NULL) && (source_ops(video_input_mode) != NULL) &&
                             (video_input_mode != VIDEO_INPUT_OFF);
    if (!want_active) {
        host_lock_acquire();
        const bool was_open = main_source.ctx != NULL;
        close_host_source();
        host_lock_release();
        if (was_open || stations_present)
            notify_all_consumers();
        return;
    }

    host_lock_acquire();
    const bool is_open = main_source.ctx != NULL;
    host_lock_release();
    if (!is_open)
        video_input_apply();
    else
        notify_all_consumers();
}

void
video_input_shutdown(void)
{
    host_lock_acquire();
    close_host_source();
    close_station_sources();
    host_lock_release();
    notify_all_consumers();
}

void
video_input_set_paused(bool paused)
{
    host_lock_acquire();
    current_paused = paused;
    if (main_source.ctx && main_source.ops->set_paused)
        main_source.ops->set_paused(main_source.ctx, paused);
    for (video_input_source_t *s = station_sources; s != NULL; s = s->next) {
        if (s->ctx && s->ops->set_paused)
            s->ops->set_paused(s->ctx, paused);
    }
    host_lock_release();
}

bool
video_input_validate_config(const video_input_config_t *cfg, char *err_buf, size_t err_size)
{
    if (err_buf && err_size > 0)
        err_buf[0] = '\0';
    if (!cfg || cfg->mode == VIDEO_INPUT_OFF)
        return true;
    const video_input_host_ops_t *ops = source_ops(cfg->mode);
    if (!ops || !ops->validate)
        return true;
    return ops->validate(cfg, err_buf, err_size);
}

uint64_t
video_input_get_emu_time_us(void)
{
    if (emu_time_override_enabled)
        return emu_time_override_us;
    if (TIMER_USEC == 0)
        return 0;
    /* tsc counts whole CPU cycles; TIMER_USEC is cycles per microsecond in
     * 32.32 fixed point. The guest can rewrite tsc, so consumers must cope
     * with time going backwards. */
    return (uint64_t) (((uint128_t) tsc << 32) / TIMER_USEC);
}

void
video_input_set_emu_time_override(bool enabled, uint64_t time_us)
{
    emu_time_override_enabled = enabled;
    emu_time_override_us      = time_us;
}

video_input_source_t *
video_input_main_source(void)
{
    return &main_source;
}

video_input_source_t *
video_input_source_create(int mode, const char *path)
{
    video_input_source_t *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->mode = mode;
    snprintf(s->path, sizeof(s->path), "%s", path ? path : "");
    if (!host_lock)
        host_lock = thread_create_mutex();
    host_lock_acquire();
    s->epoch        = ++source_epochs;
    s->next         = station_sources;
    station_sources = s;
    host_lock_release();
    return s;
}

void
video_input_source_destroy(video_input_source_t *s)
{
    if (!s || s->is_main)
        return;
    host_lock_acquire();
    close_source(s);
    for (video_input_consumer_t *c = consumers; c != NULL; c = c->next) {
        if (c->src == s)
            c->src = NULL;
    }
    for (video_input_source_t **pp = &station_sources; *pp; pp = &(*pp)->next) {
        if (*pp == s) {
            *pp = s->next;
            break;
        }
    }
    host_lock_release();
    free(s);
}

bool
video_input_source_has_signal(video_input_source_t *s)
{
    host_lock_acquire();
    const bool signal = source_ready(s) && (!s->ops->has_signal || s->ops->has_signal(s->ctx));
    host_lock_release();
    return signal;
}

void
video_input_set_stations_present(bool present)
{
    if (stations_present == present)
        return;
    stations_present = present;
    notify_all_consumers();
}

video_input_consumer_t *
video_input_consumer_attach(video_input_notify_cb_t on_change, void *priv)
{
    video_input_consumer_t *c = calloc(1, sizeof(*c));
    if (!c)
        return NULL;
    c->on_change = on_change;
    c->priv      = priv;
    c->src       = &main_source;
    c->next      = consumers;
    consumers    = c;

    host_lock_acquire();
    const bool active = main_source.ctx != NULL || stations_present;
    host_lock_release();
    if (active && on_change)
        on_change(priv, true, video_input_is_50hz());
    return c;
}

void
video_input_consumer_detach(video_input_consumer_t *consumer)
{
    if (!consumer)
        return;

    host_lock_acquire();
    release_consumer_frame(consumer);

    video_input_consumer_t **pp = &consumers;
    while (*pp) {
        if (*pp == consumer) {
            *pp = consumer->next;
            break;
        }
        pp = &(*pp)->next;
    }
    free(consumer);

    if (consumers == NULL) {
        close_host_source();
        close_station_sources();
    }
    host_lock_release();
}

void
video_input_consumer_set_source(video_input_consumer_t *consumer, video_input_source_t *src)
{
    if (!consumer)
        return;
    host_lock_acquire();
    if (consumer->src != src) {
        release_consumer_frame(consumer);
        consumer->src = src;
    }
    host_lock_release();
}

bool
video_input_consumer_on_air(video_input_consumer_t *consumer)
{
    if (!consumer)
        return false;
    host_lock_acquire();
    const video_input_source_t *s  = consumer->src;
    const bool                  on = s && (!s->is_main || video_input_mode != VIDEO_INPUT_OFF);
    host_lock_release();
    return on;
}

bool
video_input_consumer_has_signal(video_input_consumer_t *consumer)
{
    if (!consumer)
        return false;
    host_lock_acquire();
    bool                  signal = false;
    video_input_source_t *s      = consumer->src;
    if (source_ready(s)) {
        if (consumer->held_src == s && consumer->held_frame.data != NULL && consumer->held_frame.has_signal)
            signal = true;
        else if (s->ops->has_signal)
            signal = s->ops->has_signal(s->ctx);
    }
    host_lock_release();
    return signal;
}

bool
video_input_consumer_acquire_frame(video_input_consumer_t *consumer,
                                   bool odd, video_input_frame_t *out)
{
    if (out)
        memset(out, 0, sizeof(*out));
    if (!consumer)
        return false;

    host_lock_acquire();
    video_input_source_t *s = consumer->src;
    if (!source_ready(s) || !s->ops->acquire_frame) {
        host_lock_release();
        return false;
    }

    if (!odd || consumer->held_ref == NULL || consumer->held_src != s) {
        release_consumer_frame(consumer);
        video_input_frame_t frame;
        void               *ref = NULL;
        memset(&frame, 0, sizeof(frame));
        if (!s->ops->acquire_frame(s->ctx, video_input_get_emu_time_us(), &frame, &ref) ||
            frame.data == NULL) {
            if (ref && s->ops->release_frame)
                s->ops->release_frame(s->ctx, ref);
            host_lock_release();
            return false;
        }
        consumer->held_frame = frame;
        consumer->held_ref   = ref;
        consumer->held_src   = s;
    }

    /* The held reference keeps the pixels alive after the lock is dropped;
     * only this consumer's own acquire/detach/source change or a source
     * close (on this thread, or with the CPU parked) releases it. */
    if (out)
        *out = consumer->held_frame;
    const bool ok = consumer->held_frame.data != NULL;
    host_lock_release();
    return ok;
}

double
video_input_field_period(bool is_50hz)
{
    return is_50hz ? 20000.0 : 1001000.0 / 60.0;
}

void
video_input_field_reset(video_input_field_t *field)
{
    field->odd   = true;
    field->frame = (video_input_frame_t) { 0 };
}

bool
video_input_field_next(video_input_field_t *field)
{
    field->odd = !field->odd;
    return video_input_consumer_acquire_frame(field->consumer, field->odd, &field->frame) &&
           field->frame.has_signal;
}

bool
video_input_field_yuyv_line(const video_input_field_t *field, unsigned line, uint8_t *out, unsigned width)
{
    const video_input_frame_t *frame = &field->frame;
    if (!frame->has_signal || !frame->data || frame->width < 2 || (frame->width & 1) ||
        width < 2 || (width & 1) || line >= frame->height / 2)
        return false;

    const uint8_t *src = frame->data + (line * 2 + field->odd) * frame->stride;
    if (width == frame->width) {
        for (unsigned i = 0; i < width * 2; i += 2) {
            out[i]     = src[i + 1];
            out[i + 1] = src[i];
        }
        return true;
    }
    for (unsigned x = 0; x < width; x += 2) {
        const unsigned a = x * frame->width / width;
        const unsigned b = (x + 1) * frame->width / width;
        const unsigned c = a & ~1u;
        out[x * 2]     = src[a * 2 + 1];
        out[x * 2 + 1] = src[c * 2];
        out[x * 2 + 2] = src[b * 2 + 1];
        out[x * 2 + 3] = src[c * 2 + 2];
    }
    return true;
}

/* A reader this far off its place on the source's clock joins again at its
 * place; closer than that, it is pulled in by nudging its rate. */
#define AUDIO_HARD_FRAMES  (VIDEO_INPUT_AUDIO_RATE / 50u) /* 20 ms */
/* The largest nudge: 0.5 % of the frames read. */
#define AUDIO_NUDGE_DIV    200u
/* A clock that steps back more than this has restarted its programme. */
#define AUDIO_RESTART_FRAMES (VIDEO_INPUT_AUDIO_RATE / 10u)

/* Callers hold host_lock and have checked the source has audio. Advances the
 * source's clock to now and returns the programme frame due now. */
static uint64_t
audio_clock(video_input_source_t *s)
{
    const uint64_t now = video_input_get_emu_time_us();
    uint64_t       clock;

    if (s->ops->audio_clock)
        clock = s->ops->audio_clock(s->ctx, now);
    else {
        /* Emulated time since the source opened, at most 1 s per step (the
         * guest can rewrite the TSC). */
        if (s->clock_based && (now >= s->clock_emu_us))
            s->clock_us += ((now - s->clock_emu_us) > 1000000u) ? 1000000u : (now - s->clock_emu_us);
        s->clock_based  = true;
        s->clock_emu_us = now;
        clock           = s->clock_us * VIDEO_INPUT_AUDIO_RATE / 1000000u;
    }
    if (s->hub_valid && ((clock + AUDIO_RESTART_FRAMES) < s->clock_last)) {
        /* The programme started again: what the hub holds is another run. */
        s->hub_valid = false;
        s->hub_fill  = 0;
        s->hub_gen++;
    }
    s->clock_last = clock;
    return clock;
}

/* Callers hold host_lock and have checked the source has audio. Copies
 * programme frames [first, first + frames) into buf, pulling from the source
 * what the hub does not have yet; what is gone is silence. */
static void
audio_hub_get(video_input_source_t *s, uint64_t first, int16_t *buf, size_t frames)
{
    const uint64_t end = first + frames;

    if (!s->hub_valid || (first > (s->hub_wr + AUDIO_HUB_FRAMES)) || (end + AUDIO_HUB_FRAMES < s->hub_wr)) {
        /* nothing useful pulled yet: start where this reader is */
        s->hub_wr    = first;
        s->hub_fill  = 0;
        s->hub_valid = true;
    }
    while (s->hub_wr < end) {
        const size_t idx = (size_t) (s->hub_wr % AUDIO_HUB_FRAMES);
        size_t       n   = (size_t) (end - s->hub_wr);
        if (n > AUDIO_HUB_FRAMES - idx)
            n = AUDIO_HUB_FRAMES - idx;
        if (!s->ops->read_audio(s->ctx, &s->hub[idx * 2u], n, s->hub_wr))
            memset(&s->hub[idx * 2u], 0, n * 2u * sizeof(int16_t));
        s->hub_wr += n;
        s->hub_fill += n;
        if (s->hub_fill > AUDIO_HUB_FRAMES)
            s->hub_fill = AUDIO_HUB_FRAMES;
    }

    const uint64_t oldest = s->hub_wr - s->hub_fill;
    for (size_t done = 0; done < frames;) {
        const uint64_t at  = first + done;
        const size_t   idx = (size_t) (at % AUDIO_HUB_FRAMES);
        size_t         n   = frames - done;
        if (n > AUDIO_HUB_FRAMES - idx)
            n = AUDIO_HUB_FRAMES - idx;
        if (at < oldest) {
            if (n > (oldest - at))
                n = (size_t) (oldest - at);
            memset(&buf[done * 2u], 0, n * 2u * sizeof(int16_t));
        } else
            memcpy(&buf[done * 2u], &s->hub[idx * 2u], n * 2u * sizeof(int16_t));
        done += n;
    }
}

/* The reader of video_input_read_audio's callers. */
static video_input_audio_reader_t audio_default_reader;

static size_t source_audio_read(video_input_source_t *s, video_input_audio_reader_t *r, int16_t *buf, size_t frames,
                                uint32_t rate, int64_t lead_us);

size_t
video_input_read_audio(int16_t *buf, size_t frames)
{
    if (!buf || !frames)
        return 0;
    host_lock_acquire();
    const size_t got = source_audio_read(&main_source, &audio_default_reader, buf, frames,
                                         VIDEO_INPUT_AUDIO_RATE, 0);
    host_lock_release();
    return got;
}

void
video_input_audio_reader_reset(video_input_audio_reader_t *reader)
{
    if (reader)
        memset(reader, 0, sizeof(*reader));
}

#define AUDIO_READ_MAX_IN 4096u

/* Callers hold host_lock. */
static size_t
source_audio_read(video_input_source_t *s, video_input_audio_reader_t *r, int16_t *buf, size_t frames,
                  uint32_t rate, int64_t lead_us)
{
    int16_t in[(AUDIO_READ_MAX_IN + 1u) * 2u];

    if (!source_ready(s) || !s->ops->read_audio) {
        video_input_audio_reader_reset(r);
        memset(buf, 0, frames * 2u * sizeof(int16_t));
        return 0;
    }

    /* Where the first frame belongs: the programme frame due when it is heard. */
    const int64_t clock  = (int64_t) audio_clock(s);
    int64_t       target = clock + (lead_us * (int64_t) VIDEO_INPUT_AUDIO_RATE) / 1000000;
    if (target < 0)
        target = 0;

    /* Linear interpolation; in[0] (prev) is frame pos - 1, so the reader is
     * at pos - 1 + frac. */
    const uint32_t step = (uint32_t) (((uint64_t) VIDEO_INPUT_AUDIO_RATE << 16) / rate);
    const int64_t  at65 = (((int64_t) r->pos - 1) << 16) + r->frac;
    int64_t        err  = at65 - (target << 16); /* 16.16 frames; > 0: the reader is ahead */
    if (!r->joined || (r->epoch != s->epoch) || (r->gen != s->hub_gen) ||
        (err > ((int64_t) AUDIO_HARD_FRAMES << 16)) || (err < -((int64_t) AUDIO_HARD_FRAMES << 16))) {
        /* (re)join at its place */
        r->pos    = (uint64_t) target + 1u;
        r->frac   = 0;
        r->epoch  = s->epoch;
        r->gen    = s->hub_gen;
        r->joined = true;
        audio_hub_get(s, (uint64_t) target, r->prev, 1);
        err = 0;
    }

    size_t chunk = (size_t) (((uint64_t) (AUDIO_READ_MAX_IN - 2u) << 16) / ((uint64_t) step + (step / AUDIO_NUDGE_DIV) + 1u));
    if (chunk < 1)
        chunk = 1;

    for (size_t done = 0; done < frames;) {
        const size_t n = (frames - done < chunk) ? (frames - done) : chunk;

        /* Nudge: read up to 0.5 % more or fewer source frames than the rate
         * asks, to take out the error within this block if it is small. */
        int64_t       fix   = -err; /* 16.16 source frames to add */
        const int64_t limit = ((int64_t) step * (int64_t) n) / AUDIO_NUDGE_DIV;
        if (fix > limit)
            fix = limit;
        else if (fix < -limit)
            fix = -limit;
        if ((err < 65536) && (err > -65536))
            fix = 0; /* within a frame */
        uint32_t nstep = (uint32_t) ((int64_t) step + fix / (int64_t) n);

        const size_t needed = (size_t) (((uint64_t) r->frac + (uint64_t) nstep * n) >> 16);

        in[0] = r->prev[0];
        in[1] = r->prev[1];
        if (needed)
            audio_hub_get(s, r->pos, &in[2], needed);

        uint32_t pos = r->frac;
        for (size_t f = 0; f < n; ++f) {
            pos += nstep;
            size_t idx = pos >> 16;
            if (idx > needed)
                idx = needed;
            const uint32_t frac = idx ? (pos & 0xffffu) : 0u;
            const int16_t *a    = &in[(idx ? idx - 1u : 0u) * 2u];
            const int16_t *b    = &in[idx * 2u];
            for (int c = 0; c < 2; ++c)
                buf[(done + f) * 2u + c] = (int16_t) (a[c] + (int32_t) (((int64_t) (b[c] - a[c]) * frac) >> 16));
        }
        r->frac    = pos - (uint32_t) (needed << 16);
        r->pos += needed;
        r->prev[0] = in[needed * 2u];
        r->prev[1] = in[needed * 2u + 1u];
        err += ((int64_t) nstep - (int64_t) step) * (int64_t) n;
        done += n;
    }
    return frames;
}

size_t
video_input_audio_read(video_input_audio_reader_t *r, int16_t *buf, size_t frames, uint32_t rate, int64_t lead_us)
{
    if (!r || !buf || !frames)
        return 0;
    if (!rate) {
        memset(buf, 0, frames * 2u * sizeof(int16_t));
        return 0;
    }
    host_lock_acquire();
    const size_t got = source_audio_read(&main_source, r, buf, frames, rate, lead_us);
    host_lock_release();
    return got;
}

size_t
video_input_consumer_audio_read(video_input_consumer_t *consumer, video_input_audio_reader_t *r,
                                int16_t *buf, size_t frames, uint32_t rate, int64_t lead_us)
{
    if (!r || !buf || !frames)
        return 0;
    if (!rate || !consumer) {
        memset(buf, 0, frames * 2u * sizeof(int16_t));
        return 0;
    }
    host_lock_acquire();
    const size_t got = source_audio_read(consumer->src, r, buf, frames, rate, lead_us);
    host_lock_release();
    return got;
}

static bool
migrate_legacy_vin_section(ini_t ini, const device_t *dev, int instance,
                           int *out_mode, int *out_std,
                           char *out_file, size_t file_size,
                           char *out_url, size_t url_size,
                           char *out_ffmpeg, size_t ffmpeg_size)
{
    if (!ini || !dev)
        return false;

    device_context_t ctx;
    device_set_context(&ctx, dev, instance);
    ini_section_t sec = ini_find_section(ini, ctx.name);
    if (!sec)
        return false;

    const bool has_mode   = ini_section_get_string(sec, "vin_source_mode", NULL) != NULL;
    const bool has_raw    = ini_section_get_string(sec, "vin_source", NULL) != NULL;
    const bool has_file   = ini_section_get_string(sec, "vin_file", NULL) != NULL;
    const bool has_url    = ini_section_get_string(sec, "vin_url", NULL) != NULL;
    const bool has_ffmpeg = ini_section_get_string(sec, "vin_ffmpeg", NULL) != NULL;
    const bool has_std    = ini_section_get_string(sec, "vin_standard", NULL) != NULL;
    if (!has_mode && !has_raw && !has_file && !has_url && !has_ffmpeg && !has_std)
        return false;

    const int legacy_mode = ini_section_get_int(sec, "vin_source_mode", 0);
    if (legacy_mode == 1)
        *out_mode = VIDEO_INPUT_FILE;
    else if (legacy_mode == 2)
        *out_mode = VIDEO_INPUT_STREAM;
    else if (!has_mode && has_raw) {
        const int private_mode = ini_section_get_int(sec, "vin_source", 0);
        *out_mode = private_mode == 1 ? VIDEO_INPUT_PATTERN :
                    private_mode == 2 ? VIDEO_INPUT_RAW : VIDEO_INPUT_OFF;
        if (*out_mode != VIDEO_INPUT_OFF) {
            if (dev == &gd5446_pci_device && !ini_section_get_string(sec, "vpx_capture", NULL))
                ini_section_set_int(sec, "vpx_capture", CL_CAPTURE_DIRECT);
            if (dev == &voodoo_3_3500_agp_device && !ini_section_get_string(sec, "video_decoder", NULL))
                ini_section_set_int(sec, "video_decoder", 1);
        }
    } else
        *out_mode = VIDEO_INPUT_OFF;

    *out_std = ini_section_get_int(sec, "vin_standard", 0) ? VIDEO_INPUT_PAL : VIDEO_INPUT_NTSC;
    strncpy(out_file, ini_section_get_string(sec, "vin_file", ""), file_size - 1);
    out_file[file_size - 1] = '\0';
    strncpy(out_url, ini_section_get_string(sec, "vin_url", ""), url_size - 1);
    out_url[url_size - 1] = '\0';
    strncpy(out_ffmpeg, ini_section_get_string(sec, "vin_ffmpeg", ""), ffmpeg_size - 1);
    out_ffmpeg[ffmpeg_size - 1] = '\0';

    ini_section_delete_var(sec, "vin_source_mode");
    ini_section_delete_var(sec, "vin_source");
    ini_section_delete_var(sec, "vin_file");
    ini_section_delete_var(sec, "vin_url");
    ini_section_delete_var(sec, "vin_ffmpeg");
    ini_section_delete_var(sec, "vin_standard");
    ini_delete_section_if_empty(ini, sec);
    return true;
}

void
video_input_load_ini(void *ini_ptr, int machine_id, int primary_card, int secondary_card,
                     const device_t *capture_device, char *legacy_ffmpeg, size_t legacy_ffmpeg_size)
{
    ini_t         ini = (ini_t) ini_ptr;
    ini_section_t cat = ini_find_section(ini, "Video");

    video_input_mode       = VIDEO_INPUT_OFF;
    video_input_standard   = VIDEO_INPUT_NTSC;
    video_input_rf_channel = 0;
    video_input_configured = 0;
    video_input_image[0]   = '\0';
    video_input_file[0]    = '\0';
    video_input_url[0]     = '\0';

    const int standard = ini_section_get_int(cat, "video_input_standard", VIDEO_INPUT_NTSC);
    if (standard >= 0 && standard < VIDEO_INPUT_STANDARD_COUNT)
        video_input_standard = standard;
    video_input_rf_channel = ini_section_get_int(cat, "video_input_rf_channel", 0);
    strncpy(video_input_image, ini_section_get_string(cat, "video_input_image", (char *) ""), sizeof(video_input_image) - 1);
    strncpy(video_input_file, ini_section_get_string(cat, "video_input_file", (char *) ""), sizeof(video_input_file) - 1);
    strncpy(video_input_url, ini_section_get_string(cat, "video_input_url", (char *) ""), sizeof(video_input_url) - 1);
    snprintf(legacy_ffmpeg, legacy_ffmpeg_size, "%s", ini_section_get_string(cat, "video_input_ffmpeg", ""));

    if (ini_section_get_string(cat, "video_input_mode", NULL) != NULL) {
        int mode = ini_section_get_int(cat, "video_input_mode", VIDEO_INPUT_OFF);
        if (mode < VIDEO_INPUT_OFF || mode > VIDEO_INPUT_RAW)
            mode = VIDEO_INPUT_OFF;
        video_input_mode       = mode;
        video_input_configured = 1;
    } else {
        const device_t *pri_dev  = (primary_card == VID_INTERNAL)
                                       ? machine_get_vid_device(machine_id)
                                       : ((primary_card > VID_INTERNAL) ? video_card_getdevice(primary_card) : NULL);
        const int       pri_inst = (primary_card == VID_INTERNAL) ? 0 : 1;
        const device_t *sec_dev  = (secondary_card > VID_INTERNAL) ? video_card_getdevice(secondary_card) : NULL;

        int  p_mode = 0, p_std = 0, s_mode = 0, s_std = 0;
        char p_file[sizeof(video_input_file)] = "", p_url[sizeof(video_input_url)] = "", p_ff[sizeof(video_input_ffmpeg)] = "";
        char s_file[sizeof(video_input_file)] = "", s_url[sizeof(video_input_url)] = "", s_ff[sizeof(video_input_ffmpeg)] = "";

        const bool has_pri = migrate_legacy_vin_section(ini, pri_dev, pri_inst, &p_mode, &p_std,
                                                        p_file, sizeof(p_file), p_url, sizeof(p_url), p_ff, sizeof(p_ff));
        const bool has_sec = migrate_legacy_vin_section(ini, sec_dev, 2, &s_mode, &s_std,
                                                        s_file, sizeof(s_file), s_url, sizeof(s_url), s_ff, sizeof(s_ff));
        if (has_pri || has_sec) {
            const bool use_pri     = (has_pri && p_mode != VIDEO_INPUT_OFF) || (!has_sec || s_mode == VIDEO_INPUT_OFF);
            video_input_mode       = use_pri ? (has_pri ? p_mode : s_mode) : s_mode;
            video_input_standard   = use_pri ? (has_pri ? p_std : s_std) : s_std;
            memcpy(video_input_file, use_pri ? (has_pri ? p_file : s_file) : s_file, sizeof(video_input_file));
            memcpy(video_input_url, use_pri ? (has_pri ? p_url : s_url) : s_url, sizeof(video_input_url));
            if (!legacy_ffmpeg[0])
                snprintf(legacy_ffmpeg, legacy_ffmpeg_size, "%s", use_pri ? (has_pri ? p_ff : s_ff) : s_ff);
            video_input_configured = 1;
        }

        if (capture_device && video_input_mode == VIDEO_INPUT_OFF) {
            int  mode = VIDEO_INPUT_OFF;
            int  standard = video_input_standard;
            char file[sizeof(video_input_file)] = "";
            char url[sizeof(video_input_url)] = "";
            char ffmpeg[sizeof(video_input_ffmpeg)] = "";

            if (migrate_legacy_vin_section(ini, capture_device, 0, &mode, &standard,
                                           file, sizeof(file), url, sizeof(url), ffmpeg, sizeof(ffmpeg))) {
                video_input_mode     = mode;
                video_input_standard = standard;
                memcpy(video_input_file, file, sizeof(file));
                memcpy(video_input_url, url, sizeof(url));
                if (!legacy_ffmpeg[0])
                    snprintf(legacy_ffmpeg, legacy_ffmpeg_size, "%s", ffmpeg);
            } else if (!video_input_configured) {
                /* Legacy Bt8x8 settings defaulted to the built-in pattern. */
                video_input_mode = VIDEO_INPUT_PATTERN;
            }
            video_input_configured = 1;
        }
    }
}

void
video_input_save_ini(void *ini_ptr)
{
    ini_t         ini = (ini_t) ini_ptr;
    ini_section_t cat = ini_find_or_create_section(ini, "Video");

    if (video_input_configured || video_input_mode != VIDEO_INPUT_OFF)
        ini_section_set_int(cat, "video_input_mode", video_input_mode);
    else
        ini_section_delete_var(cat, "video_input_mode");

    if (video_input_standard != VIDEO_INPUT_NTSC)
        ini_section_set_int(cat, "video_input_standard", video_input_standard);
    else
        ini_section_delete_var(cat, "video_input_standard");

    if (video_input_rf_channel &&
        video_input_rf_channel != video_input_rf_plan(video_input_standard)->def)
        ini_section_set_int(cat, "video_input_rf_channel", video_input_rf_channel);
    else
        ini_section_delete_var(cat, "video_input_rf_channel");

    if (video_input_image[0])
        ini_section_set_string(cat, "video_input_image", video_input_image);
    else
        ini_section_delete_var(cat, "video_input_image");

    if (video_input_file[0])
        ini_section_set_string(cat, "video_input_file", video_input_file);
    else
        ini_section_delete_var(cat, "video_input_file");

    if (video_input_url[0])
        ini_section_set_string(cat, "video_input_url", video_input_url);
    else
        ini_section_delete_var(cat, "video_input_url");

    ini_section_delete_var(cat, "video_input_ffmpeg");

    ini_delete_section_if_empty(ini, cat);
}
