/*
* 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Sound backend management.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2026 Miran Grca.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/input_routing.h>
#include <86box/sound.h>
#include <86box/thread.h>

static const sound_backend_t sound_backend_none = {
    .name               = "None",
    .internal_name      = "none"
};

typedef struct {
    const sound_backend_t *backend;
} SOUND_BACKEND;

static const SOUND_BACKEND sound_backends[] = {
    // clang-format off
    { &sound_backend_none                  },
#ifdef SND_BACKEND_OPENAL
    { &sound_backend_openal                },
#endif
#ifdef SND_BACKEND_XAUDIO2
    { &sound_backend_xaudio2               },
#endif
#ifdef SND_BACKEND_AUDIO4
    { &sound_backend_audio4                },
#endif
#ifdef SND_BACKEND_SNDIO
    { &sound_backend_sndio                 },
#endif
    { NULL                                 }
    // clang-format on
};

int           sound_backend_current = 0;

/* One host device per distinct destination, shared by all sources using it.
   Index zero is the preference, other indices are per-VM overrides. */
typedef struct {
    char  name[sizeof(sound_output_device)];
    void *handle;
    int   attempted;
} playback_device_t;

typedef struct {
    void *device;
    void *voice;
} playback_voice_t;

typedef struct {
    int              count;
    playback_voice_t voices[SOUND_ROUTE_OUTPUTS];
} playback_source_t;

#define SOUND_OUTPUT_MAX (SOUND_PLAYBACK_COUNT + 24)
static playback_device_t outputs[SOUND_OUTPUT_MAX];
static int               output_count;
static sound_output_list_t destinations[SOUND_PLAYBACK_COUNT];
/* The emulation, MIDI, CD and drive threads share the current AL context. */
static mutex_t          *output_mutex;
static mutex_t          *input_mutex;

/* The backend the current handles belong to; sound_backend_current may already
   point at a newly selected one while the old one is still open. */
static int    active_backend        = 0;

#define CUR_BACKEND (sound_backends[active_backend].backend)

int
sound_backend_get_count(void)
{
    int c = 0;

    while (sound_backends[c].backend != NULL)
        c++;

    return c;
}

static int
sound_backend_valid(const int backend)
{
    return (backend >= 0) && (backend < sound_backend_get_count());
}

const char *
sound_backend_get_name(const int backend)
{
    return sound_backend_valid(backend) ? sound_backends[backend].backend->name : "None";
}

/* OpenAL if available, otherwise the first real backend, or None if there is none. */
int
sound_backend_get_default(void)
{
    for (int c = 1; sound_backends[c].backend != NULL; c++) {
        if (!strcmp(sound_backends[c].backend->internal_name, "openal"))
            return c;
    }

    return (sound_backend_get_count() > 1) ? 1 : 0;
}

const char *
sound_backend_get_output_devices_of(const int backend)
{
    if (sound_backend_valid(backend) && (sound_backends[backend].backend->get_output_devices != NULL))
        return sound_backends[backend].backend->get_output_devices();

    return NULL;
}

static int
sound_backend_input_provider(const int backend)
{
    if (!sound_backend_valid(backend))
        return -1;

    if (sound_backends[backend].backend->init_input != NULL)
        return backend;

    for (int c = 0; sound_backends[c].backend != NULL; c++) {
        if ((sound_backends[c].backend->init_input != NULL) &&
            !strcmp(sound_backends[c].backend->internal_name, "openal"))
            return c;
    }

    return -1;
}

const char *
sound_backend_get_input_devices_of(const int backend)
{
    const int prov = sound_backend_input_provider(backend);

    if ((prov >= 0) && (sound_backends[prov].backend->get_input_devices != NULL))
        return sound_backends[prov].backend->get_input_devices();

    return NULL;
}

int
sound_backend_get_supported_rates_of(const int backend, const char *device_name,
                                     int *rates_out, const int max_rates)
{
    int count = 0;

    if (sound_backend_valid(backend) && (sound_backends[backend].backend->get_device_supported_rates != NULL))
        count = sound_backends[backend].backend->get_device_supported_rates(device_name, rates_out, max_rates);

    if (count == 0) {
        /* The backend can not tell, so offer the usual ones. */
        if (max_rates > 0)
            rates_out[count++] = FREQ_44100;
        if (max_rates > 1)
            rates_out[count++] = FREQ_48000;
    }

    return count;
}

const char *
sound_backend_get_resamplers_of(const int backend, int *default_index)
{
    *default_index = -1;

    if (sound_backend_valid(backend) && (sound_backends[backend].backend->get_resamplers != NULL))
        return sound_backends[backend].backend->get_resamplers(default_index);

    return NULL;
}

const char *
sound_backend_get_internal_name(const int backend)
{
    return sound_backend_valid(backend) ? sound_backends[backend].backend->internal_name : "none";
}

int
sound_backend_get_from_internal_name(const char *s)
{
    int c = 0;

    while (sound_backends[c].backend != NULL) {
        if (!strcmp(sound_backends[c].backend->internal_name, s))
            return c;
        c++;
    }

    return 0;
}

void
sound_backend_give_buffer(void *src, const void *buf, const int size, const int gain)
{
    const playback_source_t *source = src;

    if (!source || !buf || size <= 0)
        return;

    thread_wait_mutex(output_mutex);
    for (int i = 0; i < source->count; ++i)
        CUR_BACKEND->give_buffer(source->voices[i].device, source->voices[i].voice, buf, size, gain);
    thread_release_mutex(output_mutex);
}

void
sound_backend_close_source(void *src)
{
    playback_source_t *source = src;

    if (!source)
        return;

    thread_wait_mutex(output_mutex);
    for (int i = 0; i < source->count; ++i)
        CUR_BACKEND->close_source(source->voices[i].device, source->voices[i].voice);
    thread_release_mutex(output_mutex);
    free(source);
}

/* Open only devices with active sources. Cache failed opens as well, so a
   missing device is retried on reopen, not on every guest rate change. */
static void *
playback_open(int index)
{
    playback_device_t *output = &outputs[index];

    if (!output->attempted) {
        output->attempted = 1;
        output->handle    = CUR_BACKEND->init(output->name);
        if (!output->handle && !index && output->name[0])
            output->handle = CUR_BACKEND->init("");
    }

    return output->handle;
}

static void
playback_add_voice(playback_source_t *source, const char *name, int sample_rate, int buffer_size)
{
    int index = 0;
    if (*name) {
        while (index < output_count && strcmp(name, outputs[index].name))
            ++index;
        if (index == SOUND_OUTPUT_MAX)
            return;
        if (index == output_count) {
            snprintf(outputs[index].name, sizeof(outputs[index].name), "%s", name);
            ++output_count;
        }
    }

    void *device = playback_open(index);
    if (!device)
        return;

    /* Preferences and an explicit destination may resolve to the same device. */
    for (int i = 0; i < source->count; ++i)
        if (source->voices[i].device == device)
            return;

    void *voice = CUR_BACKEND->init_source(device, sample_rate, buffer_size);
    if (voice)
        source->voices[source->count++] = (playback_voice_t) { device, voice };
}

void *
sound_backend_init_source_for(const int sample_rate, const int buffer_size, const int route,
                              const sound_output_list_t *override_outputs)
{
    if (!output_mutex || sample_rate <= 0 || buffer_size <= 0)
        return NULL;

    playback_source_t *source = NULL;
    thread_wait_mutex(output_mutex);
    if (output_count)
        source = calloc(1, sizeof(*source));
    if (source) {
        const sound_output_list_t *list = override_outputs;
        if ((!list || !list->count) && route >= 0 && route < SOUND_PLAYBACK_COUNT)
            list = &destinations[route];
        if (list) {
            for (int i = 0; i < list->count && i < SOUND_ROUTE_OUTPUTS; ++i)
                playback_add_voice(source, list->names[i], sample_rate, buffer_size);
        }
        /* An unplugged mirror must not also play on an unintended output. */
        if (!source->count)
            playback_add_voice(source, "", sample_rate, buffer_size);
        if (!source->count) {
            free(source);
            source = NULL;
        }
    }
    thread_release_mutex(output_mutex);
    return source;
}

void *
sound_backend_init_source(const int sample_rate, const int buffer_size, const int route)
{
    return sound_backend_init_source_for(sample_rate, buffer_size, route, NULL);
}

/* A source at another rate that takes over from old. A backend that can lets
   old play what it still has queued first; otherwise that is dropped. */
void *
sound_backend_replace_source_for(void *old, const int sample_rate, const int buffer_size,
                                 const int route, const sound_output_list_t *override_outputs)
{
    playback_source_t *source = old;
    if (source && CUR_BACKEND->replace_source) {
        thread_wait_mutex(output_mutex);
        int kept = 0;
        for (int i = 0; i < source->count; ++i) {
            playback_voice_t target = source->voices[i];
            target.voice = CUR_BACKEND->replace_source(target.device, target.voice, sample_rate, buffer_size);
            if (target.voice)
                source->voices[kept++] = target;
        }
        source->count = kept;
        thread_release_mutex(output_mutex);
        if (kept)
            return source;
        free(source);
        return NULL;
    }

    sound_backend_close_source(old);
    return sound_backend_init_source_for(sample_rate, buffer_size, route, override_outputs);
}

void *
sound_backend_replace_source(void *old, const int sample_rate, const int buffer_size, const int route)
{
    return sound_backend_replace_source_for(old, sample_rate, buffer_size, route, NULL);
}

void
sound_backend_close(void)
{
    sound_source_close_all();

    sound_backend_input_close();

    thread_wait_mutex(output_mutex);
    for (int i = 0; i < output_count; i++) {
        if (outputs[i].handle)
            CUR_BACKEND->close(outputs[i].handle);
    }
    memset(outputs, 0, sizeof(outputs));
    output_count = 0;
    thread_release_mutex(output_mutex);
}

void
sound_backend_init(void)
{
    if (!sound_backend_valid(sound_backend_current))
        sound_backend_current = 0;

    if (input_mutex == NULL)
        input_mutex = thread_create_mutex();

    if (output_mutex == NULL)
        output_mutex = thread_create_mutex();

    thread_wait_mutex(output_mutex);
    thread_wait_mutex(input_mutex);
    active_backend = sound_backend_current;
    thread_release_mutex(input_mutex);

    if (CUR_BACKEND->init) {
        /* Snapshot the mapping for the lifetime of this backend. */
        snprintf(outputs[0].name, sizeof(outputs[0].name), "%s", sound_output_device);
        output_count = 1;
        for (int route = 0; route < SOUND_PLAYBACK_COUNT; ++route)
            destinations[route] = *sound_playback_get_outputs(route);
    }
    thread_release_mutex(output_mutex);

    sound_source_reopen_all();
}

/* Input handles can be closed from settings while the machine polls. */
static void
sound_backend_input_lock(void)
{
    if (input_mutex != NULL)
        thread_wait_mutex(input_mutex);
}

static void
sound_backend_input_unlock(void)
{
    if (input_mutex != NULL)
        thread_release_mutex(input_mutex);
}

/* Capture backends are independent of playback. In particular, OpenAL
   capture for XAudio2/FAudio must not open another output device. */
typedef struct {
    const sound_backend_t *backend;
    void                  *handle;
    int                    rate;
} capture_t;

typedef struct {
    capture_t capture;
    unsigned  retry_ticks;
    unsigned  attempts;
    unsigned  empty_reads;
    unsigned  good_reads;
    unsigned  wedge_attempts;
} capture_slot_t;

static capture_slot_t inputs[INPUT_ROUTE_HOSTS];
static unsigned       input_generation;

static void
capture_close(capture_t *capture)
{
    if (!capture->handle)
        return;

    if (capture->backend->stop_input)
        capture->backend->stop_input(NULL, capture->handle);
    capture->backend->close_input(NULL, capture->handle);
    memset(capture, 0, sizeof(*capture));
}

/* All ADCs share one guest-facing rate, even when a host only opens
   successfully at the other supported rate. */
int
sound_backend_input_get_rate(void)
{
    return (sound_input_enabled && sb_input_rate == FREQ_44100) ? FREQ_44100 : SOUND_FREQ;
}

static capture_t
capture_open(int provider, const char *name, int rate)
{
    const sound_backend_t *backend = sound_backends[provider].backend;
    capture_t capture = { .backend = backend };
    capture.handle = backend->init_input(NULL, rate, name);
    if (capture.handle) {
        capture.rate = backend->get_input_rate(NULL, capture.handle);
        if (backend->start_input)
            backend->start_input(NULL, capture.handle);
        if (capture.rate <= 0)
            capture_close(&capture);
    }
    return capture;
}

/* Settings owns its preview handles. Closing a meter must not close a
   recording device or consume samples destined for an emulated ADC. */
void *
sound_backend_input_preview_open(const char *name)
{
    const int provider = sound_backend_input_provider(sound_backend_current);
    if (!sound_input_enabled || provider < 0 || !name || strlen(name) >= sizeof(sound_input_dev_name))
        return NULL;

    capture_t *capture = malloc(sizeof(*capture));
    if (capture) {
        *capture = capture_open(provider, *name ? name : sound_input_dev_name, sound_backend_input_get_rate());
        if (!capture->handle) {
            free(capture);
            return NULL;
        }
    }
    return capture;
}

void
sound_backend_input_preview_close(void *preview)
{
    if (preview) {
        capture_close(preview);
        free(preview);
    }
}

size_t
sound_backend_input_preview_read(void *preview, int16_t *buf, size_t frames)
{
    capture_t *capture = preview;
    if (!capture || !buf || !sound_input_enabled)
        return 0;
    capture->backend->get_input_data(NULL, capture->handle, buf, &frames);
    return frames;
}

void
sound_backend_input_close(void)
{
    sound_backend_input_lock();
    input_generation++;
    for (int i = 0; i < INPUT_ROUTE_HOSTS; ++i)
        capture_close(&inputs[i].capture);
    memset(inputs, 0, sizeof(inputs));
    sound_backend_input_unlock();
}

static size_t
capture_read(capture_t *capture, int16_t *buf, int rate)
{
    int16_t raw[SOUNDBUFLEN * 2];
    size_t frames = (size_t) capture->rate / 50;
    if (frames > SOUNDBUFLEN)
        frames = SOUNDBUFLEN;

    const int resample = capture->rate != rate;
    capture->backend->get_input_data(NULL, capture->handle, resample ? raw : buf, &frames);
    if (!resample || !frames)
        return frames;

    /* Convert only the frames that arrived, never stretch across an outage. */
    size_t count = (frames * rate + capture->rate / 2) / capture->rate;
    if (count > SOUNDBUFLEN)
        count = SOUNDBUFLEN;
    for (size_t i = 0; i < count; ++i) {
        const size_t pos  = i * (size_t) capture->rate;
        const size_t base = pos / rate;
        const size_t next = base + 1 < frames ? base + 1 : base;
        const int    frac = (int) (pos % rate);
        for (int ch = 0; ch < 2; ++ch)
            buf[i * 2 + ch] = (int16_t) ((raw[base * 2 + ch] * (rate - frac) + raw[next * 2 + ch] * frac) / rate);
    }
    return count;
}

/* The poll runs at 50 Hz. Each endpoint has its own recovery backoff so
   unplugging one microphone never closes another working stream. */
size_t
sound_backend_input_read(int slot, int16_t *buf)
{
    if (slot < 0 || slot >= INPUT_ROUTE_HOSTS)
        return 0;

    sound_backend_input_lock();
    capture_slot_t *state = &inputs[slot];
    const int provider = buf && sound_input_enabled ? sound_backend_input_provider(active_backend) : -1;
    const char *device = slot ? input_route_host(slot) : sound_input_dev_name;
    size_t frames = 0;

    if (provider < 0 || !device) {
        capture_close(&state->capture);
        memset(state, 0, sizeof(*state));
        goto done;
    }

    const int rate = sound_backend_input_get_rate();
    if (!state->capture.handle) {
        if (state->retry_ticks) {
            --state->retry_ticks;
            goto done;
        }
        /* The settings thread may reset all slots during a slow open. */
        const unsigned generation = input_generation;
        char name[sizeof(sound_input_dev_name)];
        strcpy(name, device);
        sound_backend_input_unlock();
        capture_t capture = capture_open(provider, name, rate);
        sound_backend_input_lock();
        if (generation != input_generation || !sound_input_enabled || state->capture.handle) {
            capture_close(&capture);
            goto done;
        }
        state->capture = capture;
        if (!capture.handle) {
            state->retry_ticks = 10u << state->attempts;
            if (state->attempts < 6)
                ++state->attempts;
            goto done;
        }
    }

    frames = capture_read(&state->capture, buf, rate);
    if (frames) {
        state->empty_reads = 0;
        if (++state->good_reads >= 250) {
            state->attempts = 0;
            state->wedge_attempts = 0;
            state->good_reads = 0;
        }
    } else {
        state->good_reads = 0;
        /* A stalled input may have failed before delivering its first
           frame. Bound reopen attempts until it has run for five seconds. */
        if (state->wedge_attempts < 3 && ++state->empty_reads >= 500) {
            capture_close(&state->capture);
            ++state->wedge_attempts;
            state->empty_reads = 0;
        }
    }

done:
    sound_backend_input_unlock();
    return frames;
}
