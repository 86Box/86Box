/* SPDX-License-Identifier: GPL-2.0-or-later
 * Virtual FM radio stations (see fm_radio.h).
 *
 * A station's field strength falls off with the receiver's offset from its
 * carrier, as through an FM receiver's IF filter: full within 50 kHz (the
 * 3500 TV driver tunes in 62.5 kHz steps, up to 50 kHz off the channel), gone
 * beyond 200 kHz. The programme is heard from three steps of strength up;
 * below that the receiver's mute holds it off. File programmes are decoded
 * in emulated time, so a station nobody listens to waits where it was;
 * network streams run live.
 */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/ini.h>
#include <86box/thread.h>
#include <86box/sound.h>
#include <86box/vid_video_input.h>
#include <86box/fm_radio.h>

#define FM_RADIO_AUDIBLE  3
#define FM_RADIO_MAX_IN   8192u
#define FM_RADIO_MAX_RX   8
#define FM_RADIO_RANGE_HZ 200000 /* how far off a station is still heard */

fm_radio_station_t fm_radio_stations[FM_RADIO_MAX_STATIONS];
int                fm_radio_station_count;

typedef struct fm_radio_programme_t {
    void *ctx;  /* host decoder */
    bool  open; /* tried to open (ctx may be NULL on failure) */
} fm_radio_programme_t;

struct fm_radio_receiver_t {
    uint32_t freq_hz;
    int      station; /* index, -1 for none */
    int32_t  offset_hz;
    int      signal;

    /* Resampling state of host programmes (48 kHz to the reader's rate). */
    uint32_t pos;
    int16_t  prev[2];

    double                     tone_phase[2];
    uint32_t                   noise_rng;
    int32_t                    noise_lpf[2];
    video_input_audio_reader_t vin;
};

static const fm_radio_host_ops_t *host_ops;
static fm_radio_programme_t       programmes[FM_RADIO_MAX_STATIONS];
static fm_radio_receiver_t       *receivers[FM_RADIO_MAX_RX];
static mutex_t                   *fm_radio_mutex;

static void
fm_radio_lock(void)
{
    if (!fm_radio_mutex)
        fm_radio_mutex = thread_create_mutex();
    thread_wait_mutex(fm_radio_mutex);
}

static void
fm_radio_unlock(void)
{
    thread_release_mutex(fm_radio_mutex);
}

void
fm_radio_set_host_ops(const fm_radio_host_ops_t *ops)
{
    host_ops = ops;
}

const char *
fm_radio_source_name(int source)
{
    static const char *names[FM_RADIO_SOURCE_COUNT] = {
        [FM_RADIO_SOURCE_FILE]        = "file",
        [FM_RADIO_SOURCE_STREAM]      = "stream",
        [FM_RADIO_SOURCE_VIDEO_INPUT] = "video_input",
        [FM_RADIO_SOURCE_TONE]        = "tone"
    };
    return (source >= 0 && source < FM_RADIO_SOURCE_COUNT) ? names[source] : names[0];
}

static int
fm_radio_source_from_name(const char *name)
{
    for (int i = 0; i < FM_RADIO_SOURCE_COUNT; i++) {
        if (!strcmp(name, fm_radio_source_name(i)))
            return i;
    }
    return -1;
}

static int
fm_radio_strength(int32_t offset_hz)
{
    const uint32_t d = (uint32_t) abs(offset_hz);
    if (d <= 50000u)
        return 4;
    if (d <= 100000u)
        return 3;
    if (d <= 150000u)
        return 2;
    if (d <= FM_RADIO_RANGE_HZ)
        return 1;
    return 0;
}

/* Finds the station nearest the receiver. Called with the lock held. */
static void
fm_radio_receiver_retune(fm_radio_receiver_t *rx)
{
    int     best        = -1;
    int32_t best_offset = 0;

    if (rx->freq_hz) {
        for (int i = 0; i < fm_radio_station_count; i++) {
            const int64_t d = (int64_t) rx->freq_hz - (int64_t) fm_radio_stations[i].freq_khz * 1000;
            if (d < -FM_RADIO_RANGE_HZ || d > FM_RADIO_RANGE_HZ)
                continue;
            if (best < 0 || llabs(d) < llabs(best_offset)) {
                best        = i;
                best_offset = (int32_t) d;
            }
        }
    }

    if (best != rx->station) {
        rx->pos     = 0;
        rx->prev[0] = rx->prev[1] = 0;
        rx->tone_phase[0] = rx->tone_phase[1] = 0.0;
        video_input_audio_reader_reset(&rx->vin);
    }
    rx->station   = best;
    rx->offset_hz = best_offset;
    rx->signal    = best < 0 ? 0 : fm_radio_strength(best_offset);
}

static void
fm_radio_close_programmes(void)
{
    for (int i = 0; i < FM_RADIO_MAX_STATIONS; i++) {
        if (programmes[i].ctx && host_ops && host_ops->close)
            host_ops->close(programmes[i].ctx);
        programmes[i].ctx  = NULL;
        programmes[i].open = false;
    }
}

/* Called with the lock held. */
static void
fm_radio_retune_all(void)
{
    for (int i = 0; i < FM_RADIO_MAX_RX; i++) {
        if (receivers[i]) {
            receivers[i]->station = -2; /* station indices changed: reset the audio state */
            fm_radio_receiver_retune(receivers[i]);
        }
    }
}

void
fm_radio_apply(void)
{
    fm_radio_lock();
    fm_radio_close_programmes();
    fm_radio_retune_all();
    fm_radio_unlock();
}

void
fm_radio_close(void)
{
    fm_radio_lock();
    fm_radio_close_programmes();
    fm_radio_unlock();
}

void
fm_radio_load_ini(void *ini_ptr)
{
    ini_t         ini = (ini_t) ini_ptr;
    ini_section_t cat = ini_find_section(ini, "FM Radio");
    char          key[64];

    fm_radio_lock();
    fm_radio_close_programmes();
    memset(fm_radio_stations, 0, sizeof(fm_radio_stations));
    fm_radio_station_count = 0;

    for (int i = 0; cat && i < FM_RADIO_MAX_STATIONS; i++) {
        snprintf(key, sizeof(key), "station_%02i_frequency", i + 1);
        const int khz = ini_section_get_int(cat, key, 0);
        if (khz < (int) FM_RADIO_MIN_KHZ || khz > (int) FM_RADIO_MAX_KHZ)
            continue;

        fm_radio_station_t *st = &fm_radio_stations[fm_radio_station_count];
        st->freq_khz           = (uint32_t) khz;

        snprintf(key, sizeof(key), "station_%02i_source", i + 1);
        st->source = fm_radio_source_from_name(ini_section_get_string(cat, key, "file"));
        if (st->source < 0)
            continue;

        snprintf(key, sizeof(key), "station_%02i_stereo", i + 1);
        st->stereo = ini_section_get_int(cat, key, 1) != 0;

        snprintf(key, sizeof(key), "station_%02i_name", i + 1);
        snprintf(st->name, sizeof(st->name), "%s", ini_section_get_string(cat, key, ""));

        snprintf(key, sizeof(key), "station_%02i_path", i + 1);
        snprintf(st->path, sizeof(st->path), "%s", ini_section_get_string(cat, key, ""));

        fm_radio_station_count++;
    }
    fm_radio_retune_all();
    fm_radio_unlock();
}

void
fm_radio_save_ini(void *ini_ptr)
{
    ini_t         ini = (ini_t) ini_ptr;
    ini_section_t cat = ini_find_or_create_section(ini, "FM Radio");
    char          key[64];

    for (int i = 0; i < FM_RADIO_MAX_STATIONS; i++) {
        static const char *fields[] = { "frequency", "source", "stereo", "name", "path" };
        for (size_t f = 0; f < sizeof(fields) / sizeof(fields[0]); f++) {
            snprintf(key, sizeof(key), "station_%02i_%s", i + 1, fields[f]);
            ini_section_delete_var(cat, key);
        }
    }

    for (int i = 0; i < fm_radio_station_count; i++) {
        const fm_radio_station_t *st = &fm_radio_stations[i];

        snprintf(key, sizeof(key), "station_%02i_frequency", i + 1);
        ini_section_set_int(cat, key, (int) st->freq_khz);
        snprintf(key, sizeof(key), "station_%02i_source", i + 1);
        ini_section_set_string(cat, key, fm_radio_source_name(st->source));
        if (!st->stereo) {
            snprintf(key, sizeof(key), "station_%02i_stereo", i + 1);
            ini_section_set_int(cat, key, 0);
        }
        if (st->name[0]) {
            snprintf(key, sizeof(key), "station_%02i_name", i + 1);
            ini_section_set_string(cat, key, st->name);
        }
        if (st->path[0]) {
            snprintf(key, sizeof(key), "station_%02i_path", i + 1);
            ini_section_set_string(cat, key, st->path);
        }
    }

    ini_delete_section_if_empty(ini, cat);
}

fm_radio_receiver_t *
fm_radio_receiver_create(void)
{
    fm_radio_receiver_t *rx = calloc(1, sizeof(*rx));

    rx->station   = -1;
    rx->noise_rng = 0x2468ace1u;
    fm_radio_lock();
    for (int i = 0; i < FM_RADIO_MAX_RX; i++) {
        if (!receivers[i]) {
            receivers[i] = rx;
            break;
        }
    }
    fm_radio_unlock();
    return rx;
}

void
fm_radio_receiver_destroy(fm_radio_receiver_t *rx)
{
    if (!rx)
        return;
    fm_radio_lock();
    for (int i = 0; i < FM_RADIO_MAX_RX; i++) {
        if (receivers[i] == rx)
            receivers[i] = NULL;
    }
    fm_radio_unlock();
    free(rx);
}

void
fm_radio_receiver_tune(fm_radio_receiver_t *rx, uint32_t freq_hz)
{
    if (!rx)
        return;
    fm_radio_lock();
    rx->freq_hz = freq_hz;
    fm_radio_receiver_retune(rx);
    fm_radio_unlock();
}

int
fm_radio_receiver_signal(fm_radio_receiver_t *rx)
{
    return rx ? rx->signal : 0;
}

int32_t
fm_radio_receiver_offset(fm_radio_receiver_t *rx)
{
    return (rx && rx->station >= 0) ? rx->offset_hz : 0;
}

bool
fm_radio_receiver_stereo(fm_radio_receiver_t *rx)
{
    if (!rx || rx->station < 0 || rx->signal < FM_RADIO_AUDIBLE)
        return false;
    return fm_radio_stations[rx->station].stereo;
}

/* A host programme (file or stream) at 48 kHz, resampled to `rate`. */
static void
fm_radio_read_host(fm_radio_receiver_t *rx, int station, int16_t *buf, size_t frames, uint32_t rate)
{
    static int16_t        in[(FM_RADIO_MAX_IN + 1u) * 2u];
    fm_radio_programme_t *prog = &programmes[station];

    if (!prog->open) {
        prog->open = true;
        if (host_ops && host_ops->open && fm_radio_stations[station].path[0])
            prog->ctx = host_ops->open(fm_radio_stations[station].source, fm_radio_stations[station].path);
    }

    const uint32_t step   = (uint32_t) (((uint64_t) FM_RADIO_AUDIO_RATE << 16) / rate);
    uint64_t       needed = ((uint64_t) rx->pos + (uint64_t) step * frames) >> 16;
    if (needed > FM_RADIO_MAX_IN)
        needed = FM_RADIO_MAX_IN;

    in[0]      = rx->prev[0];
    in[1]      = rx->prev[1];
    size_t got = 0;
    if (prog->ctx && host_ops->read_audio)
        got = host_ops->read_audio(prog->ctx, &in[2], (size_t) needed);
    if (got < needed)
        memset(&in[2u + got * 2u], 0, (size_t) (needed - got) * 2u * sizeof(int16_t));

    uint32_t pos = rx->pos;
    for (size_t f = 0; f < frames; f++) {
        pos += step;
        uint32_t idx = pos >> 16;
        if (idx > (uint32_t) needed)
            idx = (uint32_t) needed;
        const uint32_t frac = idx ? (pos & 0xffffu) : 0u;
        const int16_t *a    = &in[(idx ? idx - 1u : 0u) * 2u];
        const int16_t *b    = &in[idx * 2u];
        for (int c = 0; c < 2; c++)
            buf[f * 2 + c] = (int16_t) (a[c] + (((int64_t) (b[c] - a[c]) * frac) >> 16));
    }
    rx->pos     = pos - (uint32_t) (needed << 16);
    rx->prev[0] = in[needed * 2u];
    rx->prev[1] = in[needed * 2u + 1u];
}

/* Test tone: the path's frequency (1 kHz by default) at -12 dBFS; a stereo
   station puts half that frequency on the right channel so the channels
   can be told apart. */
static void
fm_radio_read_tone(fm_radio_receiver_t *rx, int station, int16_t *buf, size_t frames, uint32_t rate)
{
    double hz = atof(fm_radio_stations[station].path);
    if (hz < 20.0 || hz > 15000.0)
        hz = 1000.0;
    const double inc[2] = { 2.0 * M_PI * hz / rate, 2.0 * M_PI * (hz / 2.0) / rate };

    for (size_t f = 0; f < frames; f++) {
        for (int c = 0; c < 2; c++) {
            buf[f * 2 + c] = (int16_t) (sin(rx->tone_phase[c]) * 8192.0);
            rx->tone_phase[c] += inc[c];
            if (rx->tone_phase[c] >= 2.0 * M_PI)
                rx->tone_phase[c] -= 2.0 * M_PI;
        }
    }
}

static int32_t
fm_radio_next_noise(fm_radio_receiver_t *rx, int ch)
{
    uint32_t x = rx->noise_rng;
    if (!x)
        x = 0x2468ace1u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rx->noise_rng = x;

    /* 1-pole low-pass over signed 16-bit white noise for analog FM hiss. */
    const int32_t white = (int16_t) (x >> 16);
    rx->noise_lpf[ch]   = (rx->noise_lpf[ch] * 3 + white) >> 2;
    return rx->noise_lpf[ch];
}

void
fm_radio_receiver_read(fm_radio_receiver_t *rx, int16_t *buf, size_t frames, uint32_t rate)
{
    if (!buf || !frames)
        return;
    memset(buf, 0, frames * 2u * sizeof(int16_t));
    if (!rx || !rate)
        return;

    fm_radio_lock();
    const bool tuned_band = rx->freq_hz != 0u;
    const int  station    = rx->station;
    int        noise_amp  = tuned_band ? 4200 : 0;

    if (tuned_band && station >= 0 && station < fm_radio_station_count) {
        switch (fm_radio_stations[station].source) {
            case FM_RADIO_SOURCE_FILE:
            case FM_RADIO_SOURCE_STREAM:
                fm_radio_read_host(rx, station, buf, frames, rate);
                break;
            case FM_RADIO_SOURCE_VIDEO_INPUT:
                video_input_audio_read(&rx->vin, buf, frames, rate, sound_in_line_lead_us());
                break;
            case FM_RADIO_SOURCE_TONE:
                fm_radio_read_tone(rx, station, buf, frames, rate);
                break;
            default:
                break;
        }

        if (rx->signal < FM_RADIO_AUDIBLE) {
            memset(buf, 0, frames * 2u * sizeof(int16_t));
            noise_amp = 4200;
        } else {
            if (!fm_radio_stations[station].stereo || rx->signal <= 2) {
                for (size_t f = 0; f < frames; f++)
                    buf[f * 2] = buf[f * 2 + 1] = (int16_t) ((buf[f * 2] + buf[f * 2 + 1]) / 2);
            }
            if (rx->signal >= 4)
                noise_amp = 0;
            else if (rx->signal == 3)
                noise_amp = 450;
            else if (rx->signal == 2)
                noise_amp = 1800;
            else
                noise_amp = 3200;
        }
    }

    if (noise_amp > 0) {
        for (size_t f = 0; f < frames; f++) {
            for (int ch = 0; ch < 2; ch++) {
                const int32_t n = (fm_radio_next_noise(rx, ch) * noise_amp) >> 15;
                int32_t       s = buf[f * 2 + ch] + n;
                if (s > 32767)
                    s = 32767;
                else if (s < -32768)
                    s = -32768;
                buf[f * 2 + ch] = (int16_t) s;
            }
        }
    }
    fm_radio_unlock();
}
