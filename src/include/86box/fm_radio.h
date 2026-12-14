/* SPDX-License-Identifier: GPL-2.0-or-later
 * Virtual FM radio stations, received by the FM tuners of emulated cards.
 *
 * The stations are VM-wide (Sound settings, [FM Radio] in the VM config).
 * Each one broadcasts on a frequency in the FM band and takes its programme
 * from an audio file, a network stream, the VM's video input audio or a test
 * tone. A tuner card makes a receiver and tunes it; the receiver reports the
 * signal strength and stereo pilot of what it is tuned to and delivers the
 * station's audio.
 */
#ifndef EMU_FM_RADIO_H
#define EMU_FM_RADIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FM_RADIO_MAX_STATIONS 32
#define FM_RADIO_AUDIO_RATE   48000u /* host source audio: interleaved stereo 16-bit */

/* The band the stations can be put in: OIRT/Japan 64 MHz up to 108 MHz. */
#define FM_RADIO_MIN_KHZ 64000u
#define FM_RADIO_MAX_KHZ 108000u

#ifdef __cplusplus
extern "C" {
#endif

typedef enum fm_radio_source_t {
    FM_RADIO_SOURCE_FILE = 0,    /* audio (or video) file, looped */
    FM_RADIO_SOURCE_STREAM,      /* network stream (internet radio) */
    FM_RADIO_SOURCE_VIDEO_INPUT, /* simulcast of the VM's video input audio */
    FM_RADIO_SOURCE_TONE,        /* test tone; path is its frequency in Hz */
    FM_RADIO_SOURCE_COUNT
} fm_radio_source_t;

typedef struct fm_radio_station_t {
    uint32_t freq_khz;
    int      source; /* fm_radio_source_t */
    bool     stereo; /* broadcasts the 19 kHz pilot and L-R subcarrier */
    char     name[64];
    char     path[1024]; /* file path, stream URL or tone frequency */
} fm_radio_station_t;

extern fm_radio_station_t fm_radio_stations[FM_RADIO_MAX_STATIONS];
extern int                fm_radio_station_count;

/* Host decoders of file and stream programmes (the Qt frontend registers FFmpeg). */
typedef struct fm_radio_host_ops_t {
    void  *(*open)(int source, const char *path);
    void   (*close)(void *ctx);
    /* Copies up to `frames` stereo frames at FM_RADIO_AUDIO_RATE; fewer when
       the audio is not there yet. */
    size_t (*read_audio)(void *ctx, int16_t *buf, size_t frames);
} fm_radio_host_ops_t;

void fm_radio_set_host_ops(const fm_radio_host_ops_t *ops);

const char *fm_radio_source_name(int source);

void fm_radio_load_ini(void *ini);
void fm_radio_save_ini(void *ini);
/* Station list changed: drops the open programmes and retunes receivers. */
void fm_radio_apply(void);
void fm_radio_close(void);

/* A tuner's receiver. */
typedef struct fm_radio_receiver_t fm_radio_receiver_t;

fm_radio_receiver_t *fm_radio_receiver_create(void);
void                 fm_radio_receiver_destroy(fm_radio_receiver_t *rx);
/* The frequency the tuner's PLL is at; 0 when it is not receiving FM. */
void                 fm_radio_receiver_tune(fm_radio_receiver_t *rx, uint32_t freq_hz);
/* Field strength on a 0..4 scale (0: no station). */
int                  fm_radio_receiver_signal(fm_radio_receiver_t *rx);
/* Offset of the tuned frequency from the station's carrier, in Hz. */
int32_t              fm_radio_receiver_offset(fm_radio_receiver_t *rx);
bool                 fm_radio_receiver_stereo(fm_radio_receiver_t *rx);
/* Fills `frames` stereo frames of demodulated audio at `rate` Hz (silence
   when there is no station). Called from the sound thread. */
void                 fm_radio_receiver_read(fm_radio_receiver_t *rx, int16_t *buf, size_t frames,
                                            uint32_t rate);

#ifdef __cplusplus
}
#endif

#endif /* EMU_FM_RADIO_H */
