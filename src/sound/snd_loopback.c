/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Mixing the machine's sound streams to memory with an OpenAL
 *          loopback device.
 *
 *          The output device can't be recorded from: it runs on the host's
 *          clock and drops and repeats sound to stay with it. Instead, the
 *          same blocks that go to the output are also queued on a second,
 *          loopback device, which has no clock: it mixes as much as it is
 *          asked for. Asking for as much as the emulated time that has
 *          passed gives sound that fits the picture exactly, while the
 *          speakers go on playing undisturbed.
 *
 *          The loopback's context is made current for the calling thread
 *          only (ALC_EXT_thread_local_context), so the output's context
 *          remains the current one on all the other threads.
 */
#include <math.h>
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
#include <86box/snd_loopback.h>

#if defined(ALC_SOFT_loopback) && defined(ALC_EXT_thread_local_context)

/* Blocks may come in unevenly, but an offset that stays this large is heard. */
#    define LOOPBACK_MAX_OFFSET 0.020

/* A stream at one rate: the buffers of a source must all have the same. */
typedef struct loopback_voice_t {
    struct loopback_voice_t *next;
    const void              *stream;
    ALuint                   source;
    int                      rate;
    int                      retired; /* No longer fed: plays out, then goes. */
    double                   end;     /* When its queue runs out. */
    double                   offset;  /* How far the blocks are from where they belong, averaged. */
} loopback_voice_t;

struct sound_loopback_t {
    ALCdevice             *device;
    ALCcontext            *context;
    LPALCRENDERSAMPLESSOFT render;
    PFNALCSETTHREADCONTEXTPROC set_thread_context;
    ALint                  direct_channels;
    ALint                  resampler;
    int                    rate;
    uint64_t               rendered; /* Frames. */
    loopback_voice_t      *voices;
};

sound_loopback_t *
sound_loopback_open(const int rate)
{
    LPALCLOOPBACKOPENDEVICESOFT      open_device;
    LPALCISRENDERFORMATSUPPORTEDSOFT is_supported;
    sound_loopback_t                *lb;
    const ALCint                     attrs[] = {
        ALC_FORMAT_CHANNELS_SOFT, ALC_STEREO_SOFT,
        ALC_FORMAT_TYPE_SOFT, ALC_SHORT_SOFT,
        ALC_FREQUENCY, rate,
#ifdef ALC_SOFT_HRTF
        ALC_HRTF_SOFT, ALC_FALSE,
#endif
        0
    };

    if (!alcIsExtensionPresent(NULL, "ALC_SOFT_loopback") || !alcIsExtensionPresent(NULL, "ALC_EXT_thread_local_context"))
        return NULL;

    lb = (sound_loopback_t *) calloc(1, sizeof(sound_loopback_t));
    if (lb == NULL)
        return NULL;

    open_device            = (LPALCLOOPBACKOPENDEVICESOFT) alcGetProcAddress(NULL, "alcLoopbackOpenDeviceSOFT");
    is_supported           = (LPALCISRENDERFORMATSUPPORTEDSOFT) alcGetProcAddress(NULL, "alcIsRenderFormatSupportedSOFT");
    lb->render             = (LPALCRENDERSAMPLESSOFT) alcGetProcAddress(NULL, "alcRenderSamplesSOFT");
    lb->set_thread_context = (PFNALCSETTHREADCONTEXTPROC) alcGetProcAddress(NULL, "alcSetThreadContext");
    lb->rate               = rate;

    if ((open_device != NULL) && (is_supported != NULL) && (lb->render != NULL) && (lb->set_thread_context != NULL))
        lb->device = open_device(NULL);

    if ((lb->device != NULL) && is_supported(lb->device, rate, ALC_STEREO_SOFT, ALC_SHORT_SOFT))
        lb->context = alcCreateContext(lb->device, attrs);

    if ((lb->context == NULL) || !lb->set_thread_context(lb->context)) {
        sound_loopback_close(lb);
        return NULL;
    }

    /* As for the output: left and right go straight through. */
#    ifdef AL_DIRECT_CHANNELS_SOFT
    if (alIsExtensionPresent("AL_SOFT_direct_channels"))
        lb->direct_channels = AL_TRUE;
#    endif
    lb->resampler = sound_openal_find_resampler(sound_resampler);

    return lb;
}

static void
loopback_voice_delete(loopback_voice_t *voice)
{
    ALint queued = 0;

    alSourceStop(voice->source);
    alGetSourcei(voice->source, AL_BUFFERS_QUEUED, &queued);
    while (queued-- > 0) {
        ALuint buffer = 0;

        alSourceUnqueueBuffers(voice->source, 1, &buffer);
        alDeleteBuffers(1, &buffer);
    }
    alDeleteSources(1, &voice->source);
    free(voice);
}

void
sound_loopback_close(sound_loopback_t *lb)
{
    if (lb == NULL)
        return;

    while (lb->voices != NULL) {
        loopback_voice_t *voice = lb->voices;

        lb->voices = voice->next;
        loopback_voice_delete(voice);
    }

    if (lb->context != NULL) {
        lb->set_thread_context(NULL);
        alcDestroyContext(lb->context);
    }
    if (lb->device != NULL)
        alcCloseDevice(lb->device);

    free(lb);
}

void
sound_loopback_set_gain(UNUSED(sound_loopback_t *lb), const float gain)
{
    alListenerf(AL_GAIN, gain);
}

static void
loopback_queue(loopback_voice_t *voice, const int16_t *buf, const int frames)
{
    ALuint buffer = 0;

    alGenBuffers(1, &buffer);
    alBufferData(buffer, AL_FORMAT_STEREO16, buf, frames * 2 * (int) sizeof(int16_t), voice->rate);
    alSourceQueueBuffers(voice->source, 1, &buffer);
    voice->end += (double) frames / (double) voice->rate;
}

static void
loopback_queue_silence(loopback_voice_t *voice, double seconds)
{
    if (seconds <= 0.0)
        return;
    if (seconds > 3600.0)
        seconds = 3600.0;

    int64_t frames = (int64_t) ((seconds * (double) voice->rate) + 0.5);

    while (frames > 0) {
        const int n       = (frames > voice->rate) ? voice->rate : (int) frames;
        int16_t  *silence = (int16_t *) calloc((size_t) n * 2, sizeof(int16_t));

        if (silence == NULL)
            return;
        loopback_queue(voice, silence, n);
        free(silence);
        frames -= n;
    }
}

void
sound_loopback_feed(sound_loopback_t *lb, const void *stream, const int16_t *buf, int frames, const int rate,
                    double start, const double tolerance)
{
    const double      now   = (double) lb->rendered / (double) lb->rate;
    loopback_voice_t *voice = NULL;
    ALint             state = AL_STOPPED;

    if ((frames <= 0) || (rate <= 0))
        return;

    for (loopback_voice_t *v = lb->voices; v != NULL; v = v->next) {
        if (v->retired || (v->stream != stream))
            continue;
        if (v->rate == rate)
            voice = v;
        else
            v->retired = 1;
    }

    if (voice == NULL) {
        voice = (loopback_voice_t *) calloc(1, sizeof(loopback_voice_t));
        if (voice == NULL)
            return;
        voice->stream = stream;
        voice->rate   = rate;
        voice->next   = lb->voices;
        lb->voices    = voice;

        alGenSources(1, &voice->source);
        alSourcei(voice->source, AL_SOURCE_RELATIVE, AL_TRUE);
        alSourcef(voice->source, AL_ROLLOFF_FACTOR, 0.0f);
        if (lb->resampler >= 0)
            alSourcei(voice->source, AL_SOURCE_RESAMPLER_SOFT, lb->resampler);
#    ifdef AL_DIRECT_CHANNELS_SOFT
        if (lb->direct_channels)
            alSourcei(voice->source, AL_DIRECT_CHANNELS_SOFT, lb->direct_channels);
#    endif
    } else
        alGetSourcei(voice->source, AL_SOURCE_STATE, &state);

    if (state != AL_PLAYING) {
        /* It ran out: nothing of it is left to follow on from. */
        ALint processed = 0;

        alSourceStop(voice->source);
        alGetSourcei(voice->source, AL_BUFFERS_PROCESSED, &processed);
        while (processed-- > 0) {
            ALuint buffer = 0;

            alSourceUnqueueBuffers(voice->source, 1, &buffer);
            alDeleteBuffers(1, &buffer);
        }
        voice->end    = now;
        voice->offset = 0.0;
    }

    voice->offset += ((start - voice->end) - voice->offset) / 16.0;

    if ((state != AL_PLAYING) || (fabs(start - voice->end) > tolerance) || (fabs(voice->offset) > LOOPBACK_MAX_OFFSET)) {
        voice->offset = 0.0;

        if (start > voice->end)
            loopback_queue_silence(voice, start - voice->end);
        else {
            /* The head of the block is for a time that is already taken. */
            const int skip = (int) (((voice->end - start) * (double) rate) + 0.5);

            if (skip >= frames)
                return;
            buf += skip * 2;
            frames -= skip;
        }
    }

    loopback_queue(voice, buf, frames);

    if (state != AL_PLAYING)
        alSourcePlay(voice->source);
}

void
sound_loopback_render(sound_loopback_t *lb, int16_t *buf, const int frames)
{
    loopback_voice_t **link = &lb->voices;

    lb->render(lb->device, buf, frames);
    lb->rendered += (uint64_t) frames;

    while (*link != NULL) {
        loopback_voice_t *voice     = *link;
        ALint             processed = 0;
        ALint             state     = AL_STOPPED;

        alGetSourcei(voice->source, AL_SOURCE_STATE, &state);

        if (state != AL_PLAYING) {
            /* Run out, or its device is gone; the next block starts it anew. */
            *link = voice->next;
            loopback_voice_delete(voice);
            continue;
        }

        alGetSourcei(voice->source, AL_BUFFERS_PROCESSED, &processed);
        while (processed-- > 0) {
            ALuint buffer = 0;

            alSourceUnqueueBuffers(voice->source, 1, &buffer);
            alDeleteBuffers(1, &buffer);
        }
        link = &voice->next;
    }
}

#else

sound_loopback_t *
sound_loopback_open(UNUSED(const int rate))
{
    return NULL;
}

void
sound_loopback_close(UNUSED(sound_loopback_t *lb))
{
}

void
sound_loopback_set_gain(UNUSED(sound_loopback_t *lb), UNUSED(const float gain))
{
}

void
sound_loopback_feed(UNUSED(sound_loopback_t *lb), UNUSED(const void *stream), UNUSED(const int16_t *buf),
                    UNUSED(int frames), UNUSED(const int rate), UNUSED(double start), UNUSED(const double tolerance))
{
}

void
sound_loopback_render(UNUSED(sound_loopback_t *lb), int16_t *buf, const int frames)
{
    memset(buf, 0x00, (size_t) frames * 2 * sizeof(int16_t));
}

#endif
