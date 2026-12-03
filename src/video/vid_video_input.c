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

struct video_input_consumer_t {
    video_input_notify_cb_t        on_change;
    void                          *priv;
    void                          *held_ref;
    video_input_frame_t            held_frame;
    struct video_input_consumer_t *next;
};

/* host_ctx is opened and closed on the CPU thread (resets) or on the UI thread
 * while the CPU is parked (live Apply), but pause changes arrive from whichever
 * thread changes the run state. host_lock serializes every host_ctx access. */
static mutex_t                      *host_lock;
static const video_input_host_ops_t *host_ops;
static void                         *host_ctx;
static video_input_consumer_t       *consumers;
static bool                          current_paused;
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
        if (host_ctx && host_ops && host_ops->release_frame)
            host_ops->release_frame(host_ctx, c->held_ref);
        c->held_ref = NULL;
    }
    if (c)
        memset(&c->held_frame, 0, sizeof(c->held_frame));
}

static void
release_all_consumer_frames(void)
{
    for (video_input_consumer_t *c = consumers; c != NULL; c = c->next)
        release_consumer_frame(c);
}

static void
notify_all_consumers(void)
{
    const bool active = host_ctx != NULL;
    const bool pal    = video_input_is_pal();
    for (video_input_consumer_t *c = consumers; c != NULL; c = c->next) {
        if (c->on_change)
            c->on_change(c->priv, active, pal);
    }
}

/* Callers hold host_lock. */
static void
close_host_source(void)
{
    release_all_consumer_frames();
    if (host_ctx) {
        if (host_ops && host_ops->close)
            host_ops->close(host_ctx);
        host_ctx = NULL;
    }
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

void
video_input_set_host_ops(const video_input_host_ops_t *ops)
{
    /* Called on the main thread before emulation starts. */
    if (!host_lock)
        host_lock = thread_create_mutex();
    host_lock_acquire();
    if (host_ctx)
        close_host_source();
    host_ops = ops;
    host_lock_release();
}

bool
video_input_has_host_backend(void)
{
    return host_ops != NULL;
}

bool
video_input_is_pal(void)
{
    return video_input_standard == VIDEO_INPUT_PAL;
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

    return false;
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

    if (consumers != NULL && host_ops != NULL && host_ops->open != NULL &&
        video_input_mode != VIDEO_INPUT_OFF) {
        const video_input_config_t cfg = current_config();
        char                       err[256];
        err[0]   = '\0';
        host_ctx = host_ops->open(&cfg, err, sizeof(err));
        if (!host_ctx && err[0] != '\0')
            pclog("Video input: %s\n", err);
        if (host_ctx && host_ops->set_paused)
            host_ops->set_paused(host_ctx, current_paused);
    }
    host_lock_release();

    notify_all_consumers();
}

void
video_input_sync_active(void)
{
    const bool want_active = (consumers != NULL) && (host_ops != NULL) &&
                             (video_input_mode != VIDEO_INPUT_OFF);
    if (!want_active) {
        host_lock_acquire();
        const bool was_open = host_ctx != NULL;
        close_host_source();
        host_lock_release();
        if (was_open)
            notify_all_consumers();
        return;
    }

    host_lock_acquire();
    const bool is_open = host_ctx != NULL;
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
    host_lock_release();
    notify_all_consumers();
}

void
video_input_set_paused(bool paused)
{
    host_lock_acquire();
    current_paused = paused;
    if (host_ctx && host_ops && host_ops->set_paused)
        host_ops->set_paused(host_ctx, paused);
    host_lock_release();
}

bool
video_input_validate_config(const video_input_config_t *cfg, char *err_buf, size_t err_size)
{
    if (err_buf && err_size > 0)
        err_buf[0] = '\0';
    if (!cfg || cfg->mode == VIDEO_INPUT_OFF)
        return true;
    if (!host_ops || !host_ops->validate)
        return true;
    return host_ops->validate(cfg, err_buf, err_size);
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

video_input_consumer_t *
video_input_consumer_attach(video_input_notify_cb_t on_change, void *priv)
{
    video_input_consumer_t *c = calloc(1, sizeof(*c));
    if (!c)
        return NULL;
    c->on_change = on_change;
    c->priv      = priv;
    c->next      = consumers;
    consumers    = c;

    host_lock_acquire();
    const bool active = host_ctx != NULL;
    host_lock_release();
    if (active && on_change)
        on_change(priv, true, video_input_is_pal());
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

    if (consumers == NULL && host_ctx != NULL)
        close_host_source();
    host_lock_release();
}

bool
video_input_consumer_has_signal(video_input_consumer_t *consumer)
{
    if (!consumer)
        return false;
    host_lock_acquire();
    bool signal = false;
    if (host_ctx && host_ops) {
        if (consumer->held_frame.data != NULL && consumer->held_frame.has_signal)
            signal = true;
        else if (host_ops->has_signal)
            signal = host_ops->has_signal(host_ctx);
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
    if (!host_ctx || !host_ops || !host_ops->acquire_frame) {
        host_lock_release();
        return false;
    }

    if (!odd || consumer->held_ref == NULL) {
        release_consumer_frame(consumer);
        video_input_frame_t frame;
        void               *ref = NULL;
        memset(&frame, 0, sizeof(frame));
        if (!host_ops->acquire_frame(host_ctx, video_input_get_emu_time_us(), &frame, &ref) ||
            frame.data == NULL) {
            if (ref && host_ops->release_frame)
                host_ops->release_frame(host_ctx, ref);
            host_lock_release();
            return false;
        }
        consumer->held_frame = frame;
        consumer->held_ref   = ref;
    }

    /* The held reference keeps the pixels alive after the lock is dropped;
     * only this consumer's own acquire/detach or a source close (on this
     * thread, or with the CPU parked) releases it. */
    if (out)
        *out = consumer->held_frame;
    const bool ok = consumer->held_frame.data != NULL;
    host_lock_release();
    return ok;
}

size_t
video_input_read_audio(int16_t *buf, size_t frames)
{
    size_t got = 0;
    if (!buf || !frames)
        return 0;
    host_lock_acquire();
    if (host_ctx && host_ops && host_ops->read_audio)
        got = host_ops->read_audio(host_ctx, buf, frames);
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
    const bool has_file   = ini_section_get_string(sec, "vin_file", NULL) != NULL;
    const bool has_url    = ini_section_get_string(sec, "vin_url", NULL) != NULL;
    const bool has_ffmpeg = ini_section_get_string(sec, "vin_ffmpeg", NULL) != NULL;
    const bool has_std    = ini_section_get_string(sec, "vin_standard", NULL) != NULL;
    if (!has_mode && !has_file && !has_url && !has_ffmpeg && !has_std)
        return false;

    const int legacy_mode = ini_section_get_int(sec, "vin_source_mode", 0);
    if (legacy_mode == 1)
        *out_mode = VIDEO_INPUT_FILE;
    else if (legacy_mode == 2)
        *out_mode = VIDEO_INPUT_STREAM;
    else
        *out_mode = VIDEO_INPUT_OFF;

    *out_std = ini_section_get_int(sec, "vin_standard", 0) ? VIDEO_INPUT_PAL : VIDEO_INPUT_NTSC;
    strncpy(out_file, ini_section_get_string(sec, "vin_file", ""), file_size - 1);
    out_file[file_size - 1] = '\0';
    strncpy(out_url, ini_section_get_string(sec, "vin_url", ""), url_size - 1);
    out_url[url_size - 1] = '\0';
    strncpy(out_ffmpeg, ini_section_get_string(sec, "vin_ffmpeg", ""), ffmpeg_size - 1);
    out_ffmpeg[ffmpeg_size - 1] = '\0';

    ini_section_delete_var(sec, "vin_source_mode");
    ini_section_delete_var(sec, "vin_file");
    ini_section_delete_var(sec, "vin_url");
    ini_section_delete_var(sec, "vin_ffmpeg");
    ini_section_delete_var(sec, "vin_standard");
    ini_delete_section_if_empty(ini, sec);
    return true;
}

void
video_input_load_ini(void *ini_ptr, int machine_id, int primary_card, int secondary_card)
{
    ini_t         ini = (ini_t) ini_ptr;
    ini_section_t cat = ini_find_section(ini, "Video");

    video_input_mode       = VIDEO_INPUT_OFF;
    video_input_standard   = VIDEO_INPUT_NTSC;
    video_input_configured = 0;
    video_input_image[0]   = '\0';
    video_input_file[0]    = '\0';
    video_input_url[0]     = '\0';
    video_input_ffmpeg[0]  = '\0';

    video_input_standard = ini_section_get_int(cat, "video_input_standard", VIDEO_INPUT_NTSC) ? VIDEO_INPUT_PAL : VIDEO_INPUT_NTSC;
    strncpy(video_input_image, ini_section_get_string(cat, "video_input_image", (char *) ""), sizeof(video_input_image) - 1);
    strncpy(video_input_file, ini_section_get_string(cat, "video_input_file", (char *) ""), sizeof(video_input_file) - 1);
    strncpy(video_input_url, ini_section_get_string(cat, "video_input_url", (char *) ""), sizeof(video_input_url) - 1);
    strncpy(video_input_ffmpeg, ini_section_get_string(cat, "video_input_ffmpeg", (char *) ""), sizeof(video_input_ffmpeg) - 1);

    if (ini_section_get_string(cat, "video_input_mode", NULL) != NULL) {
        int mode = ini_section_get_int(cat, "video_input_mode", VIDEO_INPUT_OFF);
        if (mode < VIDEO_INPUT_OFF || mode > VIDEO_INPUT_STREAM)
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
            memcpy(video_input_ffmpeg, use_pri ? (has_pri ? p_ff : s_ff) : s_ff, sizeof(video_input_ffmpeg));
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

    if (video_input_ffmpeg[0])
        ini_section_set_string(cat, "video_input_ffmpeg", video_input_ffmpeg);
    else
        ini_section_delete_var(cat, "video_input_ffmpeg");

    ini_delete_section_if_empty(ini, cat);
}
