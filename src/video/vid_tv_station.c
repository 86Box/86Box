/* SPDX-License-Identifier: GPL-2.0-or-later
 * Virtual TV stations (see tv_station.h).
 *
 * A station's programme is a video input source of its own, so every
 * station has its own picture and sound; the tuned card's consumer is
 * switched to it (philips_tuner_select). Programmes open the first time a
 * tuner receives them and stay open until the list or the video settings
 * change.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/ini.h>
#include <86box/thread.h>
#include <86box/vid_video_input.h>
#include <86box/tv_station.h>

tv_station_t tv_stations[TV_STATION_MAX];
int          tv_station_count;

static video_input_source_t *sources[TV_STATION_MAX];
static mutex_t              *tv_station_mutex;

void
tv_station_lock(void)
{
    if (!tv_station_mutex)
        tv_station_mutex = thread_create_mutex();
    thread_wait_mutex(tv_station_mutex);
}

void
tv_station_unlock(void)
{
    thread_release_mutex(tv_station_mutex);
}

const char *
tv_station_source_name(int source)
{
    static const char *names[TV_STATION_SOURCE_COUNT] = {
        [TV_STATION_SOURCE_FILE]        = "file",
        [TV_STATION_SOURCE_STREAM]      = "stream",
        [TV_STATION_SOURCE_IMAGE]       = "image",
        [TV_STATION_SOURCE_PATTERN]     = "pattern",
        [TV_STATION_SOURCE_VIDEO_INPUT] = "video_input"
    };
    return (source >= 0 && source < TV_STATION_SOURCE_COUNT) ? names[source] : names[0];
}

static int
tv_station_source_from_name(const char *name)
{
    for (int i = 0; i < TV_STATION_SOURCE_COUNT; i++) {
        if (!strcmp(name, tv_station_source_name(i)))
            return i;
    }
    return -1;
}

int
tv_station_source_mode(int source)
{
    switch (source) {
        case TV_STATION_SOURCE_FILE:
            return VIDEO_INPUT_FILE;
        case TV_STATION_SOURCE_STREAM:
            return VIDEO_INPUT_STREAM;
        case TV_STATION_SOURCE_IMAGE:
            return VIDEO_INPUT_IMAGE;
        case TV_STATION_SOURCE_PATTERN:
            return VIDEO_INPUT_PATTERN;
        default:
            return VIDEO_INPUT_OFF;
    }
}

/* Called with the lock held. */
static void
tv_station_destroy_sources(void)
{
    for (int i = 0; i < TV_STATION_MAX; i++) {
        video_input_source_destroy(sources[i]);
        sources[i] = NULL;
    }
}

/* Called with the lock held. */
static void
tv_station_create_sources(void)
{
    for (int i = 0; i < tv_station_count; i++) {
        const tv_station_t *st = &tv_stations[i];
        if (st->source != TV_STATION_SOURCE_VIDEO_INPUT)
            sources[i] = video_input_source_create(tv_station_source_mode(st->source), st->path);
    }
}

void
tv_station_apply(void)
{
    tv_station_lock();
    tv_station_destroy_sources();
    tv_station_create_sources();
    tv_station_unlock();
    video_input_set_stations_present(tv_station_count > 0);
}

void
tv_station_close(void)
{
    tv_station_lock();
    tv_station_destroy_sources();
    tv_station_unlock();
}

void
tv_station_load_ini(void *ini_ptr)
{
    ini_t         ini = (ini_t) ini_ptr;
    ini_section_t cat = ini_find_section(ini, "TV Stations");
    char          key[64];

    tv_station_lock();
    tv_station_destroy_sources();
    memset(tv_stations, 0, sizeof(tv_stations));
    tv_station_count = 0;

    for (int i = 0; cat && i < TV_STATION_MAX; i++) {
        snprintf(key, sizeof(key), "station_%02i_channel", i + 1);
        const int channel = ini_section_get_int(cat, key, 0);
        if (channel <= 0)
            continue;

        tv_station_t *st = &tv_stations[tv_station_count];
        st->channel      = channel;

        snprintf(key, sizeof(key), "station_%02i_source", i + 1);
        st->source = tv_station_source_from_name(ini_section_get_string(cat, key, "file"));
        if (st->source < 0)
            continue;

        snprintf(key, sizeof(key), "station_%02i_name", i + 1);
        snprintf(st->name, sizeof(st->name), "%s", ini_section_get_string(cat, key, ""));

        snprintf(key, sizeof(key), "station_%02i_path", i + 1);
        snprintf(st->path, sizeof(st->path), "%s", ini_section_get_string(cat, key, ""));

        tv_station_count++;
    }
    tv_station_create_sources();
    tv_station_unlock();
    video_input_set_stations_present(tv_station_count > 0);
}

void
tv_station_save_ini(void *ini_ptr)
{
    ini_t         ini = (ini_t) ini_ptr;
    ini_section_t cat = ini_find_or_create_section(ini, "TV Stations");
    char          key[64];

    for (int i = 0; i < TV_STATION_MAX; i++) {
        static const char *fields[] = { "channel", "source", "name", "path" };
        for (size_t f = 0; f < sizeof(fields) / sizeof(fields[0]); f++) {
            snprintf(key, sizeof(key), "station_%02i_%s", i + 1, fields[f]);
            ini_section_delete_var(cat, key);
        }
    }

    for (int i = 0; i < tv_station_count; i++) {
        const tv_station_t *st = &tv_stations[i];

        snprintf(key, sizeof(key), "station_%02i_channel", i + 1);
        ini_section_set_int(cat, key, st->channel);
        snprintf(key, sizeof(key), "station_%02i_source", i + 1);
        ini_section_set_string(cat, key, tv_station_source_name(st->source));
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

int
tv_station_receivable(void)
{
    return tv_station_count ? tv_station_count : 1;
}

static int
tv_station_standard(void)
{
    return (video_input_standard >= 0 && video_input_standard < VIDEO_INPUT_STANDARD_COUNT) ?
               video_input_standard : VIDEO_INPUT_NTSC_M;
}

uint32_t
tv_station_picture_hz(int station)
{
    const int standard = tv_station_standard();

    if (!tv_station_count)
        return station ? 0 : video_input_rf_channel_hz(standard,
                                                       video_input_rf_channel_for(standard, video_input_rf_channel));
    if (station < 0 || station >= tv_station_count)
        return 0;
    return video_input_rf_channel_hz(standard, tv_stations[station].channel);
}

video_input_source_t *
tv_station_source(int station)
{
    if (!tv_station_count)
        return station ? NULL : video_input_main_source();
    if (station < 0 || station >= tv_station_count)
        return NULL;
    if (tv_stations[station].source == TV_STATION_SOURCE_VIDEO_INPUT)
        return video_input_main_source();
    return sources[station];
}
