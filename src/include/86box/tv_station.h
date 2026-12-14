/* SPDX-License-Identifier: GPL-2.0-or-later
 * Virtual TV stations, received by the TV tuners of emulated cards.
 *
 * The stations are VM-wide (Display settings, [TV Stations] in the VM
 * config). Each one broadcasts on a channel of the channel plan of the VM's
 * video standard (video_input_rf_channel_*) and takes its picture and sound from
 * a video file, a network stream, a still image, the built-in test pattern
 * or the VM's video input. With no stations set up, the video input is the
 * one station, on its RF channel (video_input_rf_channel).
 */
#ifndef EMU_TV_STATION_H
#define EMU_TV_STATION_H

#include <stdbool.h>
#include <stdint.h>

#define TV_STATION_MAX 32

#ifdef __cplusplus
extern "C" {
#endif

struct video_input_source_t;

typedef enum tv_station_source_t {
    TV_STATION_SOURCE_FILE = 0,    /* video file, looped */
    TV_STATION_SOURCE_STREAM,      /* network stream */
    TV_STATION_SOURCE_IMAGE,       /* still image, no sound */
    TV_STATION_SOURCE_PATTERN,     /* test pattern; path "#RRGGBB" for a plain field */
    TV_STATION_SOURCE_VIDEO_INPUT, /* the VM's video input */
    TV_STATION_SOURCE_COUNT
} tv_station_source_t;

typedef struct tv_station_t {
    int  channel; /* in the plan of the VM's video standard */
    int  source;  /* tv_station_source_t */
    char name[64];
    char path[1024]; /* file path, stream URL, image path or pattern colour */
} tv_station_t;

extern tv_station_t tv_stations[TV_STATION_MAX];
extern int          tv_station_count;

const char *tv_station_source_name(int source);
/* The video input mode that gives a station's programme. */
int         tv_station_source_mode(int source);

void tv_station_load_ini(void *ini);
void tv_station_save_ini(void *ini);
/* Station list changed: reopens the programmes. */
void tv_station_apply(void);
void tv_station_close(void);

/* What the tuners receive. Hold the lock while using a station index or its
   source: the list may change from the UI thread. */
void                         tv_station_lock(void);
void                         tv_station_unlock(void);
/* The stations on the air: the list, or the video input alone. */
int                          tv_station_receivable(void);
/* Picture carrier of a receivable station; 0 when its channel is not in the
   plan of the VM's video standard. */
uint32_t                     tv_station_picture_hz(int station);
struct video_input_source_t *tv_station_source(int station);

#ifdef __cplusplus
}
#endif

#endif /* EMU_TV_STATION_H */
