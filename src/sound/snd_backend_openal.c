/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Interface to the OpenAL sound processing library.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2019 Miran Grca.
 */
#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#undef AL_API
#undef ALC_API
#define AL_LIBTYPE_STATIC
#define ALC_LIBTYPE_STATIC

#include "AL/al.h"
#include "AL/alc.h"
#include "AL/alext.h"
#include <86box/86box.h>
#include <86box/sound.h>
#include <86box/plat_unused.h>
#include <86box/runctl.h>
#include <86box/thread.h>

/* Four are queued at the start; the rest absorb a guest running slightly
   ahead of the host, so that a block is not dropped (which would pop). */
#define OPENAL_BUFFERS 8

#define SNDIN_CAPTURE_BUFLEN (SOUNDBUFLEN * 16)

/* A source that replaces another one can start at the exact device time the
   other one runs out. */
#if defined(AL_SOFT_source_latency) && defined(AL_SOFT_source_start_delay)
#    define OPENAL_TIMED_HANDOFF
#endif

/* A device opened as the system default can move to the new default when
   that changes. */
#if defined(ALC_SOFT_system_events) && defined(ALC_SOFT_reopen_device)
#    define OPENAL_FOLLOW_DEFAULT
#endif

typedef struct _openal_source_ {
    ALuint      source;
    int         sample_rate;

    ALuint      buffers[OPENAL_BUFFERS];
    ALuint      free_buffers[OPENAL_BUFFERS]; /* Not queued at the moment. */
    int         free_count;
    long        queued_frames; /* In the queue, played or not: AL_SAMPLE_OFFSET counts from its start. */
} openal_source_t;

/* Replaced sources (their card changed its rate) playing out their last blocks. */
#define OPENAL_DRAINING 8

typedef struct _openal_ {
    ALCcontext *Context;
    ALCdevice  *Device;
#ifdef AL_DIRECT_CHANNELS_SOFT
    ALint       direct_channels; /* AL_DIRECT_CHANNELS_SOFT value, 0 if unsupported. */
#endif
    ALint       resampler; /* Index of the selected resampler, -1 for OpenAL's default. */
#ifdef OPENAL_TIMED_HANDOFF
    LPALGETSOURCEI64VSOFT    get_source_i64; /* NULL if this OpenAL lacks either. */
    LPALSOURCEPLAYATTIMESOFT play_at_time;
#endif

    /* Sources are fed from several threads (the emulation thread, the disk
       sound threads, the MIDI synths), and each of them takes the played-out
       sources off this list, so the list has a lock. */
    mutex_t         *draining_mutex;
    openal_source_t *draining[OPENAL_DRAINING];
    int              draining_count;

#ifdef OPENAL_FOLLOW_DEFAULT
    /* Set if the device was opened as the system default, and this OpenAL
       can tell when that changes. */
    LPALCREOPENDEVICESOFT reopen;
#endif
} openal_t;

#ifdef OPENAL_FOLLOW_DEFAULT
/* Set on OpenAL's own thread when the system's default output changes. */
static atomic_int openal_default_changed;

static void ALC_APIENTRY
openal_system_event(ALCenum event_type, ALCenum device_type, UNUSED(ALCdevice *device),
                    UNUSED(ALCsizei length), UNUSED(const ALCchar *message), UNUSED(void *priv))
{
    if ((event_type == ALC_EVENT_TYPE_DEFAULT_DEVICE_CHANGED_SOFT) && (device_type == ALC_PLAYBACK_DEVICE_SOFT))
        atomic_store(&openal_default_changed, 1);
}

/* Starts or stops listening for changes of the default output. Returns 1 if
   OpenAL reports them. */
static int
openal_watch_default(const int enable)
{
    const ALCenum          event = ALC_EVENT_TYPE_DEFAULT_DEVICE_CHANGED_SOFT;
    LPALCEVENTCONTROLSOFT  control;
    LPALCEVENTCALLBACKSOFT callback;

    if (!alcIsExtensionPresent(NULL, "ALC_SOFT_system_events"))
        return 0;

    control  = (LPALCEVENTCONTROLSOFT) alcGetProcAddress(NULL, "alcEventControlSOFT");
    callback = (LPALCEVENTCALLBACKSOFT) alcGetProcAddress(NULL, "alcEventCallbackSOFT");
    if ((control == NULL) || (callback == NULL))
        return 0;

    if (!enable) {
        control(1, &event, ALC_FALSE);
        callback(NULL, NULL);
        return 0;
    }

    atomic_store(&openal_default_changed, 0);
    callback(openal_system_event, NULL);

    return (control(1, &event, ALC_TRUE) == ALC_TRUE);
}
#endif

typedef struct _openal_input_ {
    ALCdevice  *device;
    int         channels;
    int         rate;
} openal_input_t;

/* AL source and buffer IDs are scoped to a context, and different devices
   can issue the same IDs. The backend serializes selection and AL calls. */
static int
openal_select(const openal_t *dev)
{
    return alcGetCurrentContext() == dev->Context || alcMakeContextCurrent(dev->Context);
}

static void openal_close_drained(openal_t *dev, int all);

static void
openal_give_buffer(void *priv, void *src, const void *buf, const int size, UNUSED(int gain))
{
    openal_t *             dev    = (openal_t *) priv;
    openal_source_t *      source = (openal_source_t *) src;

    if ((runctl_mode() != RUN_MODE_FAST) && (dev != NULL) && (source != NULL) && openal_select(dev)) {
        int    processed;
        int    state;
        ALuint buffer = 0;

#ifdef OPENAL_FOLLOW_DEFAULT
        /* The system's default output changed: move the device to the new one,
           as OpenAL keeps playing on the old one. The sources and their queues
           stay as they are. This is done here rather than in the event
           callback, as reopening a device may wait for the thread that runs
           the callback. */
        if ((dev->reopen != NULL) && atomic_exchange(&openal_default_changed, 0))
            dev->reopen(dev->Device, NULL, NULL);
#endif


        const double master_gain = (sound_muted) ? 0.0 : pow(10.0, (double) sound_gain / 20.0);
        alListenerf(AL_GAIN, (float) master_gain);

        alGetSourcei(source->source, AL_BUFFERS_PROCESSED, &processed);

        while ((processed-- > 0) && (source->free_count < OPENAL_BUFFERS)) {
            ALint bytes = 0;

            alSourceUnqueueBuffers(source->source, 1, &buffer);
            alGetBufferi(buffer, AL_SIZE, &bytes);
            source->queued_frames -= bytes / (2 * (int) sizeof(int16_t));
            source->free_buffers[source->free_count++] = buffer;
        }

        /* A source that ran dry or was left idle, e.g. because the emulation
           thread was held up, has stopped. Playing it again starts over at
           the head of its queue, so it is restarted only once the played
           buffers are off the queue, and with the silence a new source starts
           with, so that the next block coming a little late doesn't stop it
           again. */
        if ((state != AL_PLAYING) && (source->free_count > 1)) {
            const int frames  = 3 * (size / 2);
            int16_t  *silence = (int16_t *) calloc(2 * frames, sizeof(int16_t));

            buffer = source->free_buffers[--source->free_count];
            alBufferData(buffer, AL_FORMAT_STEREO16, silence, frames * 2 * (int) sizeof(int16_t), source->sample_rate);
            alSourceQueueBuffers(source->source, 1, &buffer);
            source->queued_frames += frames;
            free(silence);
        }

        if (source->free_count > 0) {
            buffer = source->free_buffers[--source->free_count];

            alBufferData(buffer, AL_FORMAT_STEREO16, buf, size * (int) sizeof(int16_t), source->sample_rate);

            alSourceQueueBuffers(source->source, 1, &buffer);
            source->queued_frames += size / 2;
        }

        alGetSourcei(source->source, AL_SOURCE_STATE, &state);
        if (state != AL_PLAYING)
            alSourcePlay(source->source);

        openal_close_drained(dev, 0);
    }
}

/* alGetStringiSOFT of AL_SOFT_source_resampler, or NULL without it. Needs a
   current context. */
static LPALGETSTRINGISOFT
openal_resampler_names(void)
{
    if (!alIsExtensionPresent("AL_SOFT_source_resampler"))
        return NULL;

    return (LPALGETSTRINGISOFT) alGetProcAddress("alGetStringiSOFT");
}

/* The index of the named resampler in the current context, or -1 for none
   (empty name, unknown name or no way to choose). */
static ALint
openal_find_resampler(const char *name)
{
    const LPALGETSTRINGISOFT get_name = openal_resampler_names();

    if ((name[0] == '\0') || (get_name == NULL))
        return -1;

    const ALint num = alGetInteger(AL_NUM_RESAMPLERS_SOFT);

    for (ALint i = 0; i < num; i++) {
        if (!strcmp(get_name(AL_RESAMPLER_NAME_SOFT, i), name))
            return i;
    }

    return -1;
}

/* A source with its buffers, nothing queued yet. */
static openal_source_t *
openal_new_source(const openal_t *dev, int sample_rate)
{
    openal_source_t *source = (openal_source_t *) calloc(1, sizeof(openal_source_t));

    if (!source)
        return NULL;
    alGetError();
    alGenBuffers(OPENAL_BUFFERS, source->buffers);
    if (alGetError() != AL_NO_ERROR) {
        free(source);
        return NULL;
    }

    /* Create source. */
    alGenSources(1, &source->source);
    if (alGetError() != AL_NO_ERROR) {
        alDeleteBuffers(OPENAL_BUFFERS, source->buffers);
        free(source);
        return NULL;
    }

    alSource3f(source->source, AL_POSITION, 0.0f, 0.0f, 0.0f);
    alSource3f(source->source, AL_VELOCITY, 0.0f, 0.0f, 0.0f);
    alSource3f(source->source, AL_DIRECTION, 0.0f, 0.0f, 0.0f);
    alSourcef(source->source, AL_ROLLOFF_FACTOR, 0.0f);
    alSourcei(source->source, AL_SOURCE_RELATIVE, AL_TRUE);
    if ((dev != NULL) && (dev->resampler >= 0))
        alSourcei(source->source, AL_SOURCE_RESAMPLER_SOFT, dev->resampler);

#ifdef AL_DIRECT_CHANNELS_SOFT
    /* Feed the left and right channels straight to the matching output
       channels, instead of playing them through two virtual speakers which
       HRTF or surround output would then filter and spread. */
    if ((dev != NULL) && (dev->direct_channels != 0))
        alSourcei(source->source, AL_DIRECT_CHANNELS_SOFT, dev->direct_channels);
#endif

    source->sample_rate = sample_rate;

    return source;
}

static void *
openal_init_source(void *priv, int sample_rate, int buffer_size)
{
    if (!openal_select(priv))
        return NULL;
    int16_t *buf16 = calloc(buffer_size, sizeof(*buf16));
    if (!buf16)
        return NULL;
    openal_source_t *source = openal_new_source((openal_t *) priv, sample_rate);
    if (!source) {
        free(buf16);
        return NULL;
    }

    for (uint8_t c = 0; c < 4; c++) {
        alBufferData(source->buffers[c], AL_FORMAT_STEREO16,
                     buf16, (int) buffer_size * (int) sizeof(int16_t),
                     (int) sample_rate);
    }

    alSourceQueueBuffers(source->source, 4, source->buffers);
    source->queued_frames = 4 * (buffer_size / 2);

    for (int c = 4; c < OPENAL_BUFFERS; c++)
        source->free_buffers[source->free_count++] = source->buffers[c];
    alSourcePlay(source->source);

    free(buf16);

    return source;
}

static void
openal_close_source(void *priv, void *src)
{
    if (priv && !openal_select(priv)) {
        free(src);
        return;
    }
    openal_source_t *source = (openal_source_t *) src;

    alSourceStopv(1, &source->source);

    alDeleteSources(1, &source->source);

    alDeleteBuffers(OPENAL_BUFFERS, source->buffers);

    free(source);
}

/* Deletes the replaced sources that have played out, or all of them. */
static void
openal_close_drained(openal_t *dev, const int all)
{
    openal_source_t *done[OPENAL_DRAINING];
    int              done_count = 0;
    int              kept       = 0;

    thread_wait_mutex(dev->draining_mutex);

    for (int i = 0; i < dev->draining_count; i++) {
        ALint state = AL_STOPPED;

        alGetSourcei(dev->draining[i]->source, AL_SOURCE_STATE, &state);
        if (all || (state != AL_PLAYING))
            done[done_count++] = dev->draining[i];
        else
            dev->draining[kept++] = dev->draining[i];
    }

    dev->draining_count = kept;

    thread_release_mutex(dev->draining_mutex);

    /* Off the list, these belong to this thread alone: close them without
       holding up the other threads. */
    for (int i = 0; i < done_count; i++)
        openal_close_source(dev, done[i]);
}

/* A card changed its rate. The old source is no longer fed, but plays what it
   still has queued; the new one starts where the old one ends, so that the
   card's sound goes on without a gap or an overlap. */
static void *
openal_replace_source(void *priv, void *src, int sample_rate, int buffer_size)
{
    openal_t        *dev = (openal_t *) priv;
    openal_source_t *old = (openal_source_t *) src;
    if (!openal_select(dev)) {
        free(old);
        return NULL;
    }
    openal_source_t *source;
    int16_t         *silence;
    ALint            state  = AL_STOPPED;
    ALint            offset = 0;
    long             left   = 0;
    int              frames;
    int              queued = 0;
    double           end    = 0.0; /* Device time (ns) the old source runs out, 0 if unknown. */

    alGetSourcei(old->source, AL_SOURCE_STATE, &state);
    if (state == AL_PLAYING) {
#ifdef OPENAL_TIMED_HANDOFF
        if ((dev->get_source_i64 != NULL) && (dev->play_at_time != NULL)) {
            /* Where the old source is, and the device time it was there, read
               together: OpenAL may mix in between two separate reads. */
            ALint64SOFT pos[2] = { 0, 0 };
            double      played;

            dev->get_source_i64(old->source, AL_SAMPLE_OFFSET_CLOCK_SOFT, pos);
            played = (double) pos[0] / 4294967296.0;
            left   = old->queued_frames - (long) played;
            end    = (double) pos[1] + ((((double) old->queued_frames - played) * 1000000000.0) / (double) old->sample_rate);
        } else
#endif
        {
            alGetSourcei(old->source, AL_SAMPLE_OFFSET, &offset);
            left = old->queued_frames - offset;
        }
    }

    if (left > 0) {
        thread_wait_mutex(dev->draining_mutex);
        queued = (dev->draining_count < OPENAL_DRAINING);
        if (queued)
            dev->draining[dev->draining_count++] = old;
        thread_release_mutex(dev->draining_mutex);
    }

    if (!queued) {
        openal_close_source(priv, old);
        return openal_init_source(priv, sample_rate, buffer_size);
    }

    source = openal_new_source(dev, sample_rate);
    if (!source)
        return NULL;
    frames = (int) (((double) left * sample_rate / old->sample_rate) + 0.5);

    /* A source that had run nearly dry gets the margin a new source starts
       with back, instead of starving, and the sound a gap. What is queued at
       a given moment goes up and down by a block as blocks come in, so one
       with its normal margin may well have a little less than that. */
    if (frames < (2 * (buffer_size / 2))) {
        frames = 4 * (buffer_size / 2);
        end    = 0.0;
    }

    /* Knowing when the old source runs out, the new one needs only a block of
       silence ahead of the card's sound, started so that the sound follows
       the old source's last sample exactly. Otherwise it starts now with as
       much silence as the old source has left, which is right to within a
       frame as long as OpenAL mixes nothing in between. */
    if (end > 0.0)
        frames = buffer_size / 2;

    silence = (int16_t *) calloc(2 * frames, sizeof(int16_t));
    if (!silence) {
        openal_close_source(dev, source);
        return NULL;
    }

    alBufferData(source->buffers[0], AL_FORMAT_STEREO16, silence, frames * 2 * (int) sizeof(int16_t), sample_rate);
    alSourceQueueBuffers(source->source, 1, &source->buffers[0]);
    source->queued_frames = frames;
    free(silence);

    for (int c = 1; c < OPENAL_BUFFERS; c++)
        source->free_buffers[source->free_count++] = source->buffers[c];

#ifdef OPENAL_TIMED_HANDOFF
    if (end > 0.0)
        dev->play_at_time(source->source, (ALint64SOFT) (end - (((double) frames * 1000000000.0) / (double) sample_rate) + 0.5));
    else
#endif
        alSourcePlay(source->source);

    return source;
}

static const char *
openal_get_output_devices(void)
{
    const char *output_devices = NULL;

    if (alcIsExtensionPresent(NULL, "ALC_ENUMERATE_ALL_EXT"))
        output_devices = alcGetString(NULL, ALC_ALL_DEVICES_SPECIFIER);
    else if (alcIsExtensionPresent(NULL, "ALC_ENUMERATION_EXT"))
        output_devices = alcGetString(NULL, ALC_DEVICE_SPECIFIER);

    return output_devices;
}

static void
openal_close(void *priv)
{
    openal_t *dev = (openal_t *) priv;

    if (dev != NULL) {
#ifdef OPENAL_FOLLOW_DEFAULT
        if (dev->reopen != NULL)
            openal_watch_default(0);
#endif

        if (dev->Context && openal_select(dev))
            openal_close_drained(dev, 1);

        if (dev->Context != NULL) {
            /* Disable context */
            alcMakeContextCurrent(NULL);

            /* Release context(s) */
            alcDestroyContext(dev->Context);

            if (dev->Device != NULL) {
                /* Close device */
                alcCloseDevice(dev->Device);
            }
        }

        thread_close_mutex(dev->draining_mutex);
        free(dev);
    }
}

static void *
openal_init(const char *device_name)
{
    openal_t *dev = (openal_t *) calloc(1, sizeof(openal_t));

    if (!dev)
        return NULL;
    dev->draining_mutex = thread_create_mutex();
    dev->resampler      = -1;

    const int is_default = !*device_name;
    dev->Device = alcOpenDevice(is_default ? NULL : device_name);

    if (dev->Device != NULL) {
        /* Create context(s) */
        dev->Context = alcCreateContext(dev->Device, NULL);

        if (dev->Context != NULL) {
            /* Set active context */
            alcMakeContextCurrent(dev->Context);

#ifdef AL_DIRECT_CHANNELS_SOFT
#    ifdef AL_REMIX_UNMATCHED_SOFT
            /* Remix a channel the output lacks instead of dropping it. */
            if (alIsExtensionPresent("AL_SOFT_direct_channels_remix"))
                dev->direct_channels = AL_REMIX_UNMATCHED_SOFT;
            else
#    endif
            if (alIsExtensionPresent("AL_SOFT_direct_channels"))
                dev->direct_channels = AL_TRUE;
#endif

            /* A name this OpenAL does not know (e.g. one saved with another
               version) leaves the default in place. */
            dev->resampler = openal_find_resampler(sound_resampler);

#ifdef OPENAL_TIMED_HANDOFF
            if (alIsExtensionPresent("AL_SOFT_source_latency") && alIsExtensionPresent("AL_SOFT_source_start_delay")) {
                dev->get_source_i64 = (LPALGETSOURCEI64VSOFT) alGetProcAddress("alGetSourcei64vSOFT");
                dev->play_at_time   = (LPALSOURCEPLAYATTIMESOFT) alGetProcAddress("alSourcePlayAtTimeSOFT");
            }
#endif

#ifdef OPENAL_FOLLOW_DEFAULT
            /* Like other programs, play on whatever the system's default
               output is at the time, unless the user chose a device. */
            if (is_default && alcIsExtensionPresent(NULL, "ALC_SOFT_reopen_device") && openal_watch_default(1))
                dev->reopen = (LPALCREOPENDEVICESOFT) alcGetProcAddress(NULL, "alcReopenDeviceSOFT");
#else
            (void) is_default;
#endif
        }
    }

    if (!dev->Context || !openal_select(dev)) {
        if (!dev->Context && dev->Device)
            alcCloseDevice(dev->Device);
        openal_close(dev);
        return NULL;
    }
    return dev;
}

static const char *
openal_get_input_devices(void)
{
    if (alcIsExtensionPresent(NULL, "ALC_EXT_CAPTURE"))
        return alcGetString(NULL, ALC_CAPTURE_DEVICE_SPECIFIER);

    return NULL;
}

static ALCdevice *
openal_capture_try(const ALCchar *name, const int rate, int *channels)
{
    ALCdevice *device = alcCaptureOpenDevice(name, rate, AL_FORMAT_STEREO16, SNDIN_CAPTURE_BUFLEN);

    *channels = 2;

    if (device == NULL) {
        device = alcCaptureOpenDevice(name, rate, AL_FORMAT_MONO16, SNDIN_CAPTURE_BUFLEN);
        if (device != NULL)
            *channels = 1;
    }

    return device;
}

static void *
openal_init_input(UNUSED(void *priv), const int sample_rate, const char *device_name)
{
    const ALCchar  *cap_name = *device_name ? device_name : NULL;
    openal_input_t *in       = (openal_input_t *) calloc(1, sizeof(openal_input_t));

    if (!in)
        return NULL;
    in->rate   = sample_rate;
    in->device = openal_capture_try(cap_name, in->rate, &in->channels);

    if (in->device == NULL) {
        in->rate   = (sample_rate == FREQ_48000) ? FREQ_44100 : FREQ_48000;
        in->device = openal_capture_try(cap_name, in->rate, &in->channels);
    }

    if (in->device == NULL) {
        free(in);
        in = NULL;
    }

    return in;
}

static void
openal_close_input(UNUSED(void *priv), void *input)
{
    openal_input_t *in = (openal_input_t *) input;

    if (in != NULL) {
        alcCaptureCloseDevice(in->device);
        free(in);
    }
}

static void
openal_start_input(UNUSED(void *priv), void *input)
{
    const openal_input_t *in = (openal_input_t *) input;

    if (in != NULL)
        alcCaptureStart(in->device);
}

static void
openal_stop_input(UNUSED(void *priv), void *input)
{
    const openal_input_t *in = (openal_input_t *) input;

    if (in != NULL)
        alcCaptureStop(in->device);
}

static int
openal_get_input_rate(UNUSED(void *priv), void *input)
{
    const openal_input_t *in = (openal_input_t *) input;

    return (in != NULL) ? in->rate : 0;
}

static void
openal_get_input_data(UNUSED(void *priv), void *input, int16_t *buf, size_t *len)
{
    const openal_input_t *in        = (openal_input_t *) input;
    ALCint                available = 0;

    if (in == NULL) {
        *len = 0;
        return;
    }

    alcGetIntegerv(in->device, ALC_CAPTURE_SAMPLES, 1, &available);
    if (available <= 0) {
        *len = 0;
        return;
    }

    if ((size_t) available > *len)
        available = (ALCint) *len;

    alcCaptureSamples(in->device, buf, available);
    if (alcGetError(in->device) != ALC_NO_ERROR) {
        *len = 0;
        return;
    }

    if (in->channels == 1) {
        for (int i = available - 1; i >= 0; i--) {
            buf[i * 2]     = buf[i];
            buf[i * 2 + 1] = buf[i];
        }
    }

    *len = (size_t) available;
}

static int
openal_get_supported_rates(const char *device_name, int *rates_out, const int max_rates)
{
    static const int candidates[] = { FREQ_44100, FREQ_48000 };
    const int        num_cands    = (int) (sizeof(candidates) / sizeof(candidates[0]));

    const ALCchar   *dev_name     = (device_name && device_name[0]) ? device_name : NULL;
    ALCdevice       *dev          = alcOpenDevice(dev_name);
    int              count        = 0;

    if (dev != NULL) {
        for (int i = 0; (i < num_cands) && (count < max_rates); i++) {
            ALCint      attrs[] = { ALC_FREQUENCY, candidates[i], 0 };
            ALCcontext *ctx     = alcCreateContext(dev, attrs);
            ALCint      got     = 0;

            if (ctx != NULL) {
                /* This device query must not switch the playback context. */
                alcGetIntegerv(dev, ALC_FREQUENCY, 1, &got);
                alcDestroyContext(ctx);
            }

            if (got == candidates[i])
                rates_out[count++] = candidates[i];
        }

        alcCloseDevice(dev);
    }

    /* Fallback: if detection failed entirely, return all candidates. */
    if (count == 0) {
        for (int i = 0; (i < num_cands) && (i < max_rates); i++)
            rates_out[i] = candidates[i];
        count = (num_cands < max_rates) ? num_cands : max_rates;
    }

    return count;
}

static void
openal_list_resamplers(char *list, const size_t size, int *default_index)
{
    const LPALGETSTRINGISOFT get_name = openal_resampler_names();
    size_t                   pos      = 0;

    if (get_name != NULL) {
        const ALint num = alGetInteger(AL_NUM_RESAMPLERS_SOFT);

        *default_index = alGetInteger(AL_DEFAULT_RESAMPLER_SOFT);

        for (ALint i = 0; i < num; i++) {
            const char  *name = get_name(AL_RESAMPLER_NAME_SOFT, i);
            const size_t len  = strlen(name);

            if ((len == 0) || ((pos + len + 2) > size))
                break;
            memcpy(list + pos, name, len + 1);
            pos += len + 1;
        }
    }

    list[pos] = '\0';
}

static const char *
openal_get_resamplers(int *default_index)
{
    static char list[2048];

    list[0]        = '\0';
    *default_index = -1;

    /* The names need a context: the running one, or (in the manager, or with
       another backend selected) a short-lived one on the default device. */
    if (alcGetCurrentContext() != NULL)
        openal_list_resamplers(list, sizeof(list), default_index);
    else {
        ALCdevice *dev = alcOpenDevice(NULL);

        if (dev != NULL) {
            ALCcontext *ctx = alcCreateContext(dev, NULL);

            if (ctx != NULL) {
                alcMakeContextCurrent(ctx);
                openal_list_resamplers(list, sizeof(list), default_index);
                alcMakeContextCurrent(NULL);
                alcDestroyContext(ctx);
            }
            alcCloseDevice(dev);
        }
    }

    return (list[0] != '\0') ? list : NULL;
}

const sound_backend_t sound_backend_openal = {
    .name               = "OpenAL",
    .internal_name      = "openal",
    .give_buffer        = openal_give_buffer,
    .init_source        = openal_init_source,
    .close_source       = openal_close_source,
    .replace_source     = openal_replace_source,
    .get_output_devices = openal_get_output_devices,
    .init               = openal_init,
    .close              = openal_close,
    .get_input_devices  = openal_get_input_devices,
    .init_input         = openal_init_input,
    .close_input        = openal_close_input,
    .start_input        = openal_start_input,
    .stop_input         = openal_stop_input,
    .get_input_rate     = openal_get_input_rate,
    .get_input_data     = openal_get_input_data,
    .get_device_supported_rates = openal_get_supported_rates,
    .get_resamplers             = openal_get_resamplers
};
