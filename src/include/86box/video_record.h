/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Video recording of a monitor and the machine's sound.
 *
 *          Everything is timed by the emulated clock, so a recording plays
 *          at the machine's own speed, with picture and sound in step, no
 *          matter how fast the host ran it.
 */
#ifndef VIDEO_RECORD_H
#define VIDEO_RECORD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct monitor_t;

enum {
    VIDEO_RECORD_WEBM = 0, /* libvpx and Opus in WebM, encoded in-process */
    VIDEO_RECORD_FFMPEG    /* handed to an FFmpeg process */
};

enum {
    VIDEO_RECORD_VP8 = 0,
    VIDEO_RECORD_VP9
};

enum {
    VIDEO_RECORD_MONITOR_ALL = -1 /* record every monitor to its own file */
};

/* Which picture is recorded. */
enum {
    VIDEO_RECORD_SOURCE_GUEST = 0, /* the guest's own pixels */
    VIDEO_RECORD_SOURCE_RENDERER   /* what the renderer made of them for the window, shaders included */
};

/* The shape of the guest's picture. That of a renderer has been corrected
   already, and is taken as it is. */
enum {
    VIDEO_RECORD_ASPECT_AUTO = 0, /* that of the display the mode was made for */
    VIDEO_RECORD_ASPECT_WINDOW,   /* as the emulator window is set to show it */
    VIDEO_RECORD_ASPECT_SQUARE,   /* square pixels: no correction */
    VIDEO_RECORD_ASPECT_FIXED     /* aspect_x : aspect_y */
};

/* The size of the video. */
enum {
    VIDEO_RECORD_CANVAS_GUEST = 0, /* the corrected size of the first frame, times scale */
    VIDEO_RECORD_CANVAS_FIXED      /* width x height */
};

/* How the picture is placed on the canvas. */
enum {
    VIDEO_RECORD_FIT_BARS = 0, /* as large as it fits, black bars */
    VIDEO_RECORD_FIT_INTEGER,  /* likewise, whole multiples of the guest's lines */
    VIDEO_RECORD_FIT_STRETCH   /* fill the canvas */
};

enum {
    VIDEO_RECORD_FILTER_SHARP = 0, /* pixels keep crisp edges at any size */
    VIDEO_RECORD_FILTER_SMOOTH,    /* linear */
    VIDEO_RECORD_FILTER_NEAREST
};

typedef struct video_record_params_t {
    int  backend;
    char path[2048];
    int  monitor_id;
    int  source;

    int canvas;
    int width;
    int height;
    int shrink_to_aspect; /* VIDEO_RECORD_CANVAS_FIXED: shrink one side so the first frame leaves no bars */
    int scale;            /* VIDEO_RECORD_CANVAS_GUEST */
    int aspect;
    int aspect_x;
    int aspect_y;
    int fit;
    int filter;

    double constant_fps; /* 0: variable, a frame for each change of the picture */
    double max_fps;      /* with a variable frame rate; 0: no limit */
    int    full_chroma;  /* 4:4:4 (WebM: VP9 only; FFmpeg: the picture is sent as RGB) */
    int    wait;         /* slow the machine down rather than drop frames */

    int audio;
    int apply_volume; /* the sound follows the emulator's volume and mute */

    /* VIDEO_RECORD_WEBM */
    int codec;
    int bitrate;   /* kbit/s; 0: constant quality */
    int quantizer; /* 0 (best) to 63, with constant quality */
    int speed;     /* 0 (best compression) to 9 (fastest) */
    int threads;   /* 0: automatic */
    int keyframe_seconds;
    int audio_bitrate; /* kbit/s */

    /* VIDEO_RECORD_FFMPEG */
    char ffmpeg[1024];      /* executable */
    char ffmpeg_args[4096]; /* options between the input and the output file */
} video_record_params_t;

enum {
    VIDEO_RECORD_IDLE = 0,
    VIDEO_RECORD_RUNNING,
    VIDEO_RECORD_FINISHING /* writing out what is left */
};

typedef enum {
    VIDEO_RECORD_OK = 0,
    VIDEO_RECORD_ERROR_UNSUPPORTED,    /* not compiled in */
    VIDEO_RECORD_ERROR_FILE,           /* the file can't be created or written */
    VIDEO_RECORD_ERROR_VIDEO_ENCODER,
    VIDEO_RECORD_ERROR_AUDIO_ENCODER,
    VIDEO_RECORD_ERROR_LOOPBACK,       /* this OpenAL can't render to memory */
    VIDEO_RECORD_ERROR_FFMPEG_START,
    VIDEO_RECORD_ERROR_FFMPEG_EXIT,
    VIDEO_RECORD_ERROR_NO_PICTURE      /* nothing was shown while recording */
} video_record_error_t;

typedef struct video_record_status_t {
    int                  state;
    uint64_t             time_us; /* length in emulated time */
    uint64_t             frames;  /* handed to the encoder */
    uint64_t             dropped; /* lost because the encoder was behind */
    int                  width;
    int                  height;
    int                  monitors; /* number of monitor files opened */
    video_record_error_t error;   /* of the running or the last recording */
    char                 detail[2048]; /* what the library or FFmpeg said */
} video_record_status_t;

extern int video_record_has_webm(void);

/* From any thread. Opening the output happens on the recorder's own thread,
   which reports failures through the status. Returns 0 if a recording is
   still running or being finished. */
extern int  video_record_start(const video_record_params_t *params);
extern void video_record_stop(int wait);
extern void video_record_get_status(video_record_status_t *status);

/* The size of the picture a w x h frame is turned into, for the dialog. */
extern void video_record_canvas_size(const video_record_params_t *params, const struct monitor_t *monitor,
                                     int w, int h, int *cw, int *ch);
/* Builds the per-monitor output path (<base>_monitor<N><ext>) for VIDEO_RECORD_MONITOR_ALL. */
extern void video_record_monitor_path(const char *base_path, int monitor_id, char *out, size_t out_size);

/* Hooks. The first three run on the CPU thread: between blocks, before a
   frame is handed to the renderer, and when the guest rewrites the TSC. */
extern void video_record_tick(void);
extern void video_record_frame(int x, int y, int w, int h, struct monitor_t *monitor);
extern void video_record_tsc_changed(uint64_t new_tsc);

/* For the renderers, from any thread, with VIDEO_RECORD_SOURCE_RENDERER.
   A picture is drawn some time after the guest made it, so the stamp of the
   frame is fetched while the emulator waits for the blit to take it, and goes
   with it until it is drawn. 0 stands for no frame in particular: the picture
   then belongs to the time it is handed over.
   wants_output() returns 1 if this monitor's output is being recorded, 2 if
   nothing has been handed over yet, and 0 otherwise. */
extern int      video_record_wants_output(const struct monitor_t *monitor);
extern uint64_t video_record_frame_stamp(const struct monitor_t *monitor);
/* 32-bit RGB, blue in the lowest byte. The stride is in bytes, and negative
   if the rows go from the bottom up; pixels is the top row. */
extern void video_record_output(const struct monitor_t *monitor, const void *pixels, int w, int h, int stride, uint64_t stamp);

/* A block of 16-bit stereo sound that ends at the current emulated time, from
   any thread. The stream is told apart by its address; jitter is set for
   streams made by a thread of their own, whose blocks come in less evenly. */
extern void video_record_audio(const void *stream, const int16_t *buf, int frames, int rate, int jitter);

#ifdef __cplusplus
}
#endif

#endif /*VIDEO_RECORD_H*/
