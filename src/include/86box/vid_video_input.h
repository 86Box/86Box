/* SPDX-License-Identifier: GPL-2.0-or-later
 * Shared VM-wide video input interface for capture-capable display adapters.
 */
#ifndef EMU_VID_VIDEO_INPUT_H
#define EMU_VID_VIDEO_INPUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VIDEO_INPUT_WIDTH       640u
#define VIDEO_INPUT_RAW_WIDTH   720u
#define VIDEO_INPUT_NTSC_HEIGHT 480u
#define VIDEO_INPUT_PAL_HEIGHT  576u

/* Source audio, when the host backend has it: interleaved stereo 16-bit. */
#define VIDEO_INPUT_AUDIO_RATE  48000u

#ifdef __cplusplus
extern "C" {
#endif

struct _device_;

typedef enum video_input_mode_t {
    VIDEO_INPUT_OFF    = 0,
    VIDEO_INPUT_IMAGE  = 1,
    VIDEO_INPUT_FILE   = 2,
    VIDEO_INPUT_STREAM = 3,
    VIDEO_INPUT_PATTERN = 4,
    VIDEO_INPUT_RAW = 5,
    VIDEO_INPUT_SCREEN,
    VIDEO_INPUT_CAMERA
} video_input_mode_t;

typedef enum video_input_standard_t {
    VIDEO_INPUT_NTSC_M = 0, /* Original NTSC preset. */
    VIDEO_INPUT_PAL_B  = 1, /* Original PAL preset. */
    VIDEO_INPUT_NTSC_M_JP,
    VIDEO_INPUT_NTSC_KR,
    VIDEO_INPUT_PAL_G,
    VIDEO_INPUT_PAL_H,
    VIDEO_INPUT_PAL_I,
    VIDEO_INPUT_PAL_D,
    VIDEO_INPUT_PAL_M,
    VIDEO_INPUT_PAL_N,
    VIDEO_INPUT_PAL_NC,
    VIDEO_INPUT_PAL_60,
    VIDEO_INPUT_SECAM_B,
    VIDEO_INPUT_SECAM_G,
    VIDEO_INPUT_SECAM_H,
    VIDEO_INPUT_SECAM_D,
    VIDEO_INPUT_SECAM_K,
    VIDEO_INPUT_SECAM_L,
    VIDEO_INPUT_SECAM_LC,
    VIDEO_INPUT_PAL_DK, /* PAL-D/K with the China mainland DS channel plan. */
    VIDEO_INPUT_STANDARD_COUNT,

    VIDEO_INPUT_NTSC = VIDEO_INPUT_NTSC_M,
    VIDEO_INPUT_PAL  = VIDEO_INPUT_PAL_B
} video_input_standard_t;

/* How a picture source's frames are fitted into the 4:3 frame. */
typedef enum video_input_aspect_t {
    VIDEO_INPUT_ASPECT_LETTERBOX  = 0, /* Keep the source's aspect ratio, pad with black. */
    VIDEO_INPUT_ASPECT_STRETCH_43 = 1, /* Stretch to fill the whole 4:3 frame. */
    VIDEO_INPUT_ASPECT_STRETCH_169 = 2, /* Stretch to a 16:9 band, letterboxed in the frame. */
    VIDEO_INPUT_ASPECT_COUNT
} video_input_aspect_t;

typedef struct video_input_frame_t {
    const uint8_t         *data;
    uint32_t               width;
    uint32_t               height;
    uint32_t               stride;
    video_input_standard_t standard;
    bool                   has_signal;
    uint64_t               sequence;
} video_input_frame_t;

typedef void (*video_input_frame_visit_t)(const video_input_frame_t *frame, void *arg);

enum { VIDEO_INPUT_PREVIEW_OFF, VIDEO_INPUT_PREVIEW_VIDEO, VIDEO_INPUT_PREVIEW_AUDIO };

typedef struct video_input_config_t {
    int         mode;
    int         standard;
    const char *image_path;
    const char *file_path;
    const char *stream_url;
    const char *ffmpeg_path;
    int         aspect; /* video_input_aspect_t; image, file and stream sources */
    int         preview;
} video_input_config_t;

typedef struct video_input_host_ops_t {
    void *(*open)(const video_input_config_t *cfg, char *err_buf, size_t err_size);
    void (*close)(void *ctx);
    void (*set_paused)(void *ctx, bool paused);
    bool (*has_signal)(void *ctx);
    bool (*acquire_frame)(void *ctx, uint64_t emu_time_us,
                          video_input_frame_t *frame_out, void **ref_out);
    void (*release_frame)(void *ctx, void *ref);
    bool (*validate)(const video_input_config_t *cfg, char *err_buf, size_t err_size);
    /* Optional. Fills `frames` stereo frames at VIDEO_INPUT_AUDIO_RATE with
     * the source's audio from programme frame `first` on (see audio_clock),
     * silence where it has none. Returns frames, or 0 when it had no audio
     * for them at all. */
    size_t (*read_audio)(void *ctx, int16_t *buf, size_t frames, uint64_t first);
    /* Optional, with read_audio. Advances the source's clock to emulated time
     * emu_time_us and returns the programme frame (VIDEO_INPUT_AUDIO_RATE)
     * due now; the source's pictures follow the same clock. */
    uint64_t (*audio_clock)(void *ctx, uint64_t emu_time_us);
    /* Optional. Views an existing frame without advancing playback. */
    bool (*peek_frame)(void *ctx, video_input_frame_t *frame, void **ref);
} video_input_host_ops_t;

typedef struct video_input_route_ops_t {
    void *(*open)(const video_input_config_t *cfg, const char *encoded,
                  const char *const *endpoints, size_t count);
    void (*close)(void *ctx);
    void (*set_paused)(void *ctx, bool paused);
    bool (*connected)(void *ctx, const char *key);
    bool (*has_signal)(void *ctx, const char *key);
    bool (*acquire_frame)(void *ctx, const char *key, uint64_t time_us,
                          video_input_frame_t *frame, void **ref);
    void (*release_frame)(void *ref);
    int (*audio_source)(void *ctx, const char *key);
    size_t (*read_audio)(void *ctx, int source, int16_t *buf, size_t frames, uint64_t first);
    uint64_t (*audio_clock)(void *ctx, int source, uint64_t emu_time_us);
    bool (*visit_source)(void *ctx, int id, int mode, const char *value,
                         video_input_frame_visit_t visit, void *arg);
} video_input_route_ops_t;

typedef struct video_input_consumer_t video_input_consumer_t;
typedef void (*video_input_notify_cb_t)(void *priv, bool active, bool is_50hz);

/* Field-oriented view for capture ports which expect YUYV rather than UYVY. */
typedef struct video_input_field_t {
    video_input_consumer_t *consumer;
    video_input_frame_t     frame;
    bool                    odd;
} video_input_field_t;

/* VM-wide configuration stored under [Video] in config.c. */
extern int  video_input_mode;
extern int  video_input_standard;
extern int  video_input_configured;
extern char video_input_image[1024];
extern char video_input_file[1024];
extern char video_input_url[1024];
/* RF channel of the virtual station TV tuners receive, in the channel plan
   of the video standard (video_input_rf_*); 0 for the plan's default. */
extern int  video_input_rf_channel;
/* How image, file and stream sources fit the frame (video_input_aspect_t). */
extern int  video_input_aspect;

/* Application-wide FFmpeg executable override stored under [Emulator]. */
extern char video_input_ffmpeg[1024];

/* Host backend registration (called by Qt UI at startup). */
void video_input_set_route_ops(const video_input_route_ops_t *ops);
void video_input_set_host_ops(const video_input_host_ops_t *ops);
bool video_input_has_host_backend(void);

/* Shared capability resolver used by both Display settings UI and runtime. */
bool video_input_device_is_capable(const struct _device_ *dev, int instance);
bool video_input_vm_is_capable(int machine_id, const int *cards);

/* VM-wide lifecycle & source control. */
void video_input_load_ini(void *ini, int machine_id, const int *cards,
                          const struct _device_ *capture_device,
                          char *legacy_ffmpeg, size_t legacy_ffmpeg_size);
void video_input_save_ini(void *ini);
void video_input_apply(void);
void video_input_sync_active(void);
void video_input_shutdown(void);
void video_input_set_paused(bool paused);
bool video_input_validate_config(const video_input_config_t *cfg, char *err_buf, size_t err_size);
/* Calls visit while the frame is valid. Returns whether the source is applied,
 * even if it hasn't delivered a frame yet. */
bool video_input_preview_source(int id, int mode, const char *value,
                                video_input_frame_visit_t visit, void *arg);
/* 625-line variants use 50 fields/s. The 525-line variants use 59.94. */
static inline bool
video_input_standard_is_50hz(int standard)
{
    switch (standard) {
        case VIDEO_INPUT_NTSC_M:
        case VIDEO_INPUT_NTSC_M_JP:
        case VIDEO_INPUT_NTSC_KR:
        case VIDEO_INPUT_PAL_M:
        case VIDEO_INPUT_PAL_60:
            return false;
        default:
            return standard >= 0 && standard < VIDEO_INPUT_STANDARD_COUNT;
    }
}

bool video_input_is_50hz(void);

/* The RF channels of the standard's region: broadcast, and its cable plan
   where it has one: US 2-69 and cable 1-125 (M/N), J1-J62 and cable
   C13-C63, E2-E12 and cable S1-S41 (B), R1-R12 (D), DS-1 to DS-68
   (PAL-D/K), French 2-4 (L'),
   French 5-10 and 21-69 (L), and UHF E21-E70 (the other systems). Cable
   channels are numbered from VIDEO_INPUT_RF_CABLE. */
#define VIDEO_INPUT_RF_CABLE 1000

enum {
    VIDEO_INPUT_RF_NAME_NONE,     /* not in the plan: the bare number */
    VIDEO_INPUT_RF_NAME_PLAIN,    /* a plain broadcast number ("Channel 5") */
    VIDEO_INPUT_RF_NAME_CABLE,    /* a plain cable number ("Cable 5") */
    VIDEO_INPUT_RF_NAME_PREFIXED  /* a name of its own ("E5", "S21", "C13") */
};

/* The plan's channels in order: count, and the channel at an index. */
int      video_input_rf_channel_count(int standard);
int      video_input_rf_channel_at(int standard, int index);
int      video_input_rf_default_channel(int standard);
/* The channel's number or name, and which kind it is (VIDEO_INPUT_RF_NAME_*). */
int      video_input_rf_channel_name(int standard, int channel, char *buf, size_t size);
/* Picture carrier of a channel in the standard's plan; 0 when not in it. */
uint32_t video_input_rf_channel_hz(int standard, int channel);
/* The configured channel, or the plan's default when it is not in the plan. */
int      video_input_rf_channel_for(int standard, int channel);

/* Emulated time helper (with optional deterministic override for unit tests). */
uint64_t video_input_get_emu_time_us(void);
void     video_input_set_emu_time_override(bool enabled, uint64_t time_us);

/* Consumer API (one per capture-capable card instance). */
video_input_consumer_t *video_input_consumer_attach(video_input_notify_cb_t on_change, void *priv);
void                    video_input_consumer_detach(video_input_consumer_t *consumer);
bool                    video_input_consumer_has_signal(video_input_consumer_t *consumer);
bool                    video_input_consumer_acquire_frame(video_input_consumer_t *consumer,
                                                           bool odd, video_input_frame_t *out);
double                  video_input_field_period(bool is_50hz);
void                    video_input_field_reset(video_input_field_t *field);
bool                    video_input_field_next(video_input_field_t *field);
bool                    video_input_field_yuyv_line(const video_input_field_t *field, unsigned line,
                                                    uint8_t *out, unsigned width);
uint32_t                video_input_snow_rng(uint32_t *rng);
void                    video_input_fill_snow_line(uint32_t *rng, uint8_t *dst, unsigned width,
                                                   unsigned line_y, unsigned field_h,
                                                   unsigned bar_y, unsigned bar_h, bool yfirst);

/* Sources. A consumer receives the VM's video input unless its card tunes
 * it to something else: a TV station's programme (vid_tv_station.c), or
 * nothing (NULL). A station's programme is a picture source of the kind of
 * the video input modes (path: its image, file or stream URL), in the VM's
 * video standard, opened the first time it is received. */
typedef struct video_input_source_t video_input_source_t;

video_input_source_t   *video_input_main_source(void);
video_input_source_t   *video_input_source_create(int mode, const char *path);
void                    video_input_source_destroy(video_input_source_t *src);
bool                    video_input_source_has_signal(video_input_source_t *src);
/* There are TV stations: capture cards are active with the video input off. */
void                    video_input_set_stations_present(bool present);
void                    video_input_consumer_set_source(video_input_consumer_t *consumer,
                                                        video_input_source_t *src);
/* The consumer receives something: a station, or the video input when it is on. */
bool                    video_input_consumer_on_air(video_input_consumer_t *consumer);

/* Built-in sources work independently of the frontend backend. */
const video_input_host_ops_t *video_input_native_ops(int mode);

/* Source audio for capture devices with an audio path (see read_audio).
 * Returns the number of stereo frames copied; 0 with no source or no audio. */
size_t video_input_read_audio(int16_t *buf, size_t frames);

/* A tap on the source audio. Every reader sees the whole stream: what one
 * reader pulls from the source is kept for the others, so a card's line out
 * and its own A/D can both listen. Each reader is held to the source's clock
 * (the frames due when they are heard, see lead_us), with small rate nudges
 * for small errors, and the audio is resampled to the reader's rate.
 * Zero-initialize (or video_input_audio_reader_reset) before use. */
typedef struct video_input_audio_reader_t {
    uint64_t pos;   /* the next source frame */
    uint64_t epoch; /* the source it is reading */
    uint64_t gen;   /* the source's clock run it is reading */
    uint32_t frac;  /* 16.16 position between prev and the next frame */
    int16_t  prev[2];
    bool     joined;
    int      source;
} video_input_audio_reader_t;

void   video_input_audio_reader_reset(video_input_audio_reader_t *reader);
/* Fills `frames` stereo frames at `rate` Hz; silence where the source has no
 * audio. lead_us is when the first frame is heard (or digitized), relative to
 * the current emulated time: positive for later, negative for the past.
 * Returns frames, or 0 when there is no source audio at all. */
size_t video_input_audio_read(video_input_audio_reader_t *reader, int16_t *buf,
                              size_t frames, uint32_t rate, int64_t lead_us);
/* The same from what the consumer receives. */
size_t video_input_consumer_audio_read(video_input_consumer_t *consumer, video_input_audio_reader_t *reader,
                                       int16_t *buf, size_t frames, uint32_t rate, int64_t lead_us);

#ifdef __cplusplus
}
#endif

#endif /* EMU_VID_VIDEO_INPUT_H */
