/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Interface to the XAudio2 / FAudio sound libraries.
 *
 * Authors: Cacodemon345,
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2022-2026 Cacodemon345.
 *          Copyright 2026 Miran Grca.
 */
#include <math.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#if defined(_WIN32) && !defined(USE_FAUDIO)
#    define COBJMACROS
#    include <xaudio2.h>
#    include <mmdeviceapi.h>
#else
#    include <FAudio.h>
#    include <FAudio_compat.h>
#endif

#include <86box/86box.h>
#include <86box/plat_dynld.h>
#include <86box/sound.h>
#include <86box/plat_unused.h>
#include <86box/runctl.h>
#include <86box/thread.h>

#define FREQ   SOUND_FREQ
#define BUFLEN SOUNDBUFLEN

static IXAudio2 *xaudio2 = NULL;

typedef struct _xaudio2_source_ {
    IXAudio2SourceVoice *   srcvoice;
    int                     sample_rate;
    uint64_t                submitted; /* Frames, to compare with the voice's SamplesPlayed. */
} xaudio2_source_t;

/* Replaced voices (their card changed its rate) playing out their last blocks. */
#define XAUDIO2_DRAINING 8

typedef struct _xaudio2l_ {
    IXAudio2MasteringVoice *mastervoice;

    /* Voices are fed from several threads (the emulation thread, the disk
       sound threads, the MIDI synths), and each of them takes the played-out
       voices off this list, so the list has a lock. */
    mutex_t          *draining_mutex;
    xaudio2_source_t *draining[XAUDIO2_DRAINING];
    int               draining_count;
} xaudio2_t;

#if defined(_WIN32) && !defined(USE_FAUDIO)
static void *xaudio2_handle = NULL;
static HRESULT(WINAPI *pXAudio2Create)(IXAudio2 **ppXAudio2, uint32_t Flags, XAUDIO2_PROCESSOR XAudio2Processor);
static dllimp_t xaudio2_imports[] = {
    {"XAudio2Create", &pXAudio2Create },
    { NULL,           NULL            },
};
#    define XAudio2Create pXAudio2Create
#endif

static void WINAPI
OnVoiceProcessingPassStart(UNUSED(IXAudio2VoiceCallback *callback), UNUSED(uint32_t bytesRequired))
{
    //
}
static void WINAPI
OnVoiceProcessingPassEnd(UNUSED(IXAudio2VoiceCallback *callback))
{
    //
}
static void WINAPI
OnStreamEnd(UNUSED(IXAudio2VoiceCallback *callback))
{
    //
}
static void WINAPI
OnBufferStart(UNUSED(IXAudio2VoiceCallback *callback), UNUSED(void *pBufferContext))
{
    //
}
static void WINAPI
OnLoopEnd(UNUSED(IXAudio2VoiceCallback *callback), UNUSED(void *pBufferContext))
{
    //
}
static void WINAPI
OnVoiceError(UNUSED(IXAudio2VoiceCallback *callback), UNUSED(void *pBufferContext), UNUSED(HRESULT error))
{
    //
}

static void WINAPI
OnBufferEnd(UNUSED(IXAudio2VoiceCallback *callback), UNUSED(void *pBufferContext))
{
    free(pBufferContext);
}

#if defined(_WIN32) && !defined(USE_FAUDIO)
static IXAudio2VoiceCallbackVtbl callbacksVtbl =
#else
static FAudioVoiceCallback callbacks =
#endif
    {
    .OnVoiceProcessingPassStart = OnVoiceProcessingPassStart,
    .OnVoiceProcessingPassEnd   = OnVoiceProcessingPassEnd,
    .OnStreamEnd                = OnStreamEnd,
    .OnBufferStart              = OnBufferStart,
    .OnBufferEnd                = OnBufferEnd,
    .OnLoopEnd                  = OnLoopEnd,
    .OnVoiceError               = OnVoiceError
};

#if defined(_WIN32) && !defined(USE_FAUDIO)
static IXAudio2VoiceCallback callbacks = { &callbacksVtbl };
#endif

#if defined(_WIN32) && !defined(USE_FAUDIO)
/* GUIDs defined locally to avoid INITGUID/linking complications. */
static const GUID   xa2_CLSID_MMDeviceEnumerator = { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
static const GUID   xa2_IID_IMMDeviceEnumerator  = { 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
static const PROPERTYKEY xa2_FriendlyNameKey     = { { 0xA45C254E, 0xDF1C, 0x4EFD, { 0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0 } }, 14 };

static char    xa2_dev_list[8192]; /* double-null-terminated list of UTF-8 friendly names */
static LPWSTR  xa2_dev_ids[64];   /* parallel array of device IDs (CoTaskMemAlloc'd) */
static int     xa2_dev_count = 0;

static void
xa2_free_dev_ids(void)
{
    for (int i = 0; i < xa2_dev_count; i++) {
        CoTaskMemFree(xa2_dev_ids[i]);
        xa2_dev_ids[i] = NULL;
    }
    xa2_dev_count = 0;
}

static void
xa2_build_dev_list(void)
{
    IMMDeviceEnumerator *penum = NULL;
    IMMDeviceCollection *pcoll = NULL;
    UINT                 count = 0;
    char                *p    = xa2_dev_list;
    size_t               rem  = sizeof(xa2_dev_list);
    HRESULT              co_hr;

    xa2_free_dev_ids();
    memset(xa2_dev_list, 0, sizeof(xa2_dev_list));

    co_hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);

    if (FAILED(CoCreateInstance(&xa2_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                                &xa2_IID_IMMDeviceEnumerator, (void **) &penum)))
        goto done;

    if (FAILED(IMMDeviceEnumerator_EnumAudioEndpoints(penum, eRender,
                                                       DEVICE_STATE_ACTIVE, &pcoll))) {
        IMMDeviceEnumerator_Release(penum);
        goto done;
    }

    IMMDeviceCollection_GetCount(pcoll, &count);

    for (UINT i = 0; i < count && xa2_dev_count < 64; i++) {
        IMMDevice      *pdev   = NULL;
        IPropertyStore *pprops = NULL;
        PROPVARIANT     var;
        LPWSTR          pwszId = NULL;

        if (FAILED(IMMDeviceCollection_Item(pcoll, i, &pdev)))
            continue;

        if (FAILED(IMMDevice_GetId(pdev, &pwszId))) {
            IMMDevice_Release(pdev);
            continue;
        }

        memset(&var, 0, sizeof(var));
        if (FAILED(IMMDevice_OpenPropertyStore(pdev, STGM_READ, &pprops))) {
            CoTaskMemFree(pwszId);
            IMMDevice_Release(pdev);
            continue;
        }

        if (SUCCEEDED(IPropertyStore_GetValue(pprops, &xa2_FriendlyNameKey, &var))
            && var.vt == VT_LPWSTR) {
            char name_u8[512];
            int  len = WideCharToMultiByte(CP_UTF8, 0, var.pwszVal, -1,
                                           name_u8, (int) sizeof(name_u8), NULL, NULL);
            if (len > 1 && (size_t) len < rem) {
                memcpy(p, name_u8, len); /* len includes the null terminator */
                p   += len;
                rem -= len;
                xa2_dev_ids[xa2_dev_count++] = pwszId;
                pwszId = NULL;           /* ownership transferred */
            }
            CoTaskMemFree(var.pwszVal);
        }

        IPropertyStore_Release(pprops);
        if (pwszId)
            CoTaskMemFree(pwszId);
        IMMDevice_Release(pdev);
    }

    if (rem > 0)
        *p = '\0'; /* double-null terminator */

    IMMDeviceCollection_Release(pcoll);
    IMMDeviceEnumerator_Release(penum);

done:
    if (SUCCEEDED(co_hr))
        CoUninitialize();
}

/* Returns the device ID (LPWSTR) matching the given UTF-8 friendly name,
   or NULL if not found or name is empty (caller should use system default). */
static LPWSTR
xa2_find_dev_id(const char *friendly_name)
{
    if (friendly_name[0] == '\0')
        return NULL;

    xa2_build_dev_list();

    const char *p   = xa2_dev_list;
    int         idx = 0;
    while (*p && idx < xa2_dev_count) {
        if (strcmp(p, friendly_name) == 0)
            return xa2_dev_ids[idx];
        p += strlen(p) + 1;
        idx++;
    }
    return NULL; /* not found — fall back to system default */
}
#endif /* _WIN32 && !USE_FAUDIO */

static void xaudio2_close_drained(xaudio2_t *dev, int all);

static void
xaudio2_give_buffer(void *priv, void *src, const void *buf, const int size, UNUSED(int gain))
{
    xaudio2_t *             dev    = (xaudio2_t *) priv;
    xaudio2_source_t *      source = (xaudio2_source_t *) src;

    if ((runctl_mode() != RUN_MODE_FAST) && (dev != NULL) && (source != NULL)) {
        (void) IXAudio2MasteringVoice_SetVolume(dev->mastervoice,
                                                sound_muted ? 0.0 :
                                                    pow(10.0, (double) sound_gain / 20.0),
                                                XAUDIO2_COMMIT_NOW);
        XAUDIO2_BUFFER buffer = { 0 };
        buffer.Flags          = 0;
        buffer.pAudioData = calloc(size, sizeof(int16_t));
        buffer.AudioBytes = size * sizeof(int16_t);
        if (buffer.pAudioData == NULL) {
            fatal("xaudio2: Out Of Memory!");
        }
        memcpy((void *) buffer.pAudioData, buf, buffer.AudioBytes);
        buffer.PlayBegin = buffer.PlayLength = 0;
        buffer.PlayLength                    = (uint32_t) (size >> 1);
        buffer.pContext                      = (void *) buffer.pAudioData;
        (void) IXAudio2SourceVoice_SubmitSourceBuffer(source->srcvoice, &buffer, NULL);
        source->submitted += (uint32_t) (size >> 1);

        xaudio2_close_drained(dev, 0);
    }
}

/* Queues frames of silence; returns 0 if it could not. */
static int
xaudio2_queue_silence(xaudio2_source_t *source, const uint32_t frames)
{
    XAUDIO2_BUFFER buffer = { 0 };

    buffer.pAudioData = calloc(frames * 2, sizeof(int16_t));
    if (buffer.pAudioData == NULL)
        return 0;
    buffer.AudioBytes = frames * 2 * sizeof(int16_t);
    buffer.PlayLength = frames;
    buffer.pContext   = (void *) buffer.pAudioData;
    (void) IXAudio2SourceVoice_SubmitSourceBuffer(source->srcvoice, &buffer, NULL);
    source->submitted += frames;

    return 1;
}

/* A source with its voice, nothing queued and not started yet. */
static xaudio2_source_t *
xaudio2_new_source(int sample_rate)
{
    xaudio2_source_t *source = (xaudio2_source_t *) calloc(1, sizeof(xaudio2_source_t));

    WAVEFORMATEX fmt;
    fmt.nChannels = 2;

    fmt.wFormatTag     = WAVE_FORMAT_PCM;
    fmt.wBitsPerSample = 16;

    source->sample_rate = sample_rate;

    fmt.nSamplesPerSec  = sample_rate;
    fmt.nBlockAlign     = fmt.nChannels * fmt.wBitsPerSample / 8;
    fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
    fmt.cbSize          = 0;

    if (IXAudio2_CreateSourceVoice(xaudio2, &source->srcvoice, &fmt, 0, 2.0f, &callbacks, NULL, NULL)) {
        free(source);
        return NULL;
    }

    (void) IXAudio2SourceVoice_SetVolume(source->srcvoice, 1, XAUDIO2_COMMIT_NOW);

    return source;
}

static void *
xaudio2_init_source(UNUSED(void *priv), int sample_rate, int buffer_size)
{
    xaudio2_source_t *source = xaudio2_new_source(sample_rate);

    if (source == NULL)
        return NULL;

    /* Queue silence ahead of the first real block, as the other backends do, so
       that a source that has just been (re)opened does not run dry and glitch
       before the guest's audio catches up. */
    for (int c = 0; c < 4; c++) {
        if (!xaudio2_queue_silence(source, (uint32_t) (buffer_size >> 1)))
            break;
    }

    (void) IXAudio2SourceVoice_Start(source->srcvoice, 0, XAUDIO2_COMMIT_NOW);

    return source;
}

static void
xaudio2_close_source(UNUSED(void *priv), void *src)
{
    xaudio2_source_t *source = (xaudio2_source_t *) src;

    (void) IXAudio2SourceVoice_Stop(source->srcvoice, 0, XAUDIO2_COMMIT_NOW);
    (void) IXAudio2SourceVoice_FlushSourceBuffers(source->srcvoice);

    IXAudio2SourceVoice_DestroyVoice(source->srcvoice);

    source->srcvoice = NULL;

    free(source);
}

/* Destroys the replaced voices that have played out, or all of them. */
static void
xaudio2_close_drained(xaudio2_t *dev, const int all)
{
    xaudio2_source_t *done[XAUDIO2_DRAINING];
    int               done_count = 0;
    int               kept       = 0;

    thread_wait_mutex(dev->draining_mutex);

    for (int i = 0; i < dev->draining_count; i++) {
        XAUDIO2_VOICE_STATE state;

        IXAudio2SourceVoice_GetState(dev->draining[i]->srcvoice, &state, 0);
        if (all || (state.BuffersQueued == 0))
            done[done_count++] = dev->draining[i];
        else
            dev->draining[kept++] = dev->draining[i];
    }

    dev->draining_count = kept;

    thread_release_mutex(dev->draining_mutex);

    /* Off the list, these belong to this thread alone: destroy them without
       holding up the other threads (DestroyVoice waits for the audio thread). */
    for (int i = 0; i < done_count; i++)
        xaudio2_close_source(dev, done[i]);
}

/* A card changed its rate. The old voice is no longer fed, but plays what it
   still has queued; the new one starts with as much silence, so that the
   card's sound goes on where the old one ends, without a gap or an overlap. */
static void *
xaudio2_replace_source(void *priv, void *src, int sample_rate, int buffer_size)
{
    xaudio2_t          *dev = (xaudio2_t *) priv;
    xaudio2_source_t   *old = (xaudio2_source_t *) src;
    xaudio2_source_t   *source;
    XAUDIO2_VOICE_STATE state;
    int64_t             left;
    uint32_t            frames;
    int                 queued = 0;

    IXAudio2SourceVoice_GetState(old->srcvoice, &state, 0);
    left = (int64_t) old->submitted - (int64_t) state.SamplesPlayed;

    if ((left > 0) && (state.BuffersQueued != 0)) {
        thread_wait_mutex(dev->draining_mutex);
        queued = (dev->draining_count < XAUDIO2_DRAINING);
        if (queued)
            dev->draining[dev->draining_count++] = old;
        thread_release_mutex(dev->draining_mutex);
    }

    if (!queued) {
        xaudio2_close_source(priv, old);
        return xaudio2_init_source(priv, sample_rate, buffer_size);
    }

    /* The old voice plays out in any case. */
    if ((source = xaudio2_new_source(sample_rate)) == NULL)
        return NULL;

    /* At least the silence a new voice starts with, so that one that had run
       nearly dry gets its margin back instead of starving. */
    frames = (uint32_t) (((double) left * sample_rate / old->sample_rate) + 0.5);
    if (frames < (uint32_t) (4 * (buffer_size >> 1)))
        frames = (uint32_t) (4 * (buffer_size >> 1));
    (void) xaudio2_queue_silence(source, frames);
    (void) IXAudio2SourceVoice_Start(source->srcvoice, 0, XAUDIO2_COMMIT_NOW);

    return source;
}

static const char *
xaudio2_get_output_devices(void)
{
#if defined(_WIN32) && !defined(USE_FAUDIO)
    xa2_build_dev_list();
    return (xa2_dev_count > 0) ? xa2_dev_list : NULL;
#else
    return NULL; /* FAudio: device enumeration not supported */
#endif
}

static void
xaudio2_close(void *priv)
{
    xaudio2_t *dev = (xaudio2_t *) priv;

    if (dev != NULL) {
        xaudio2_close_drained(dev, 1);

        IXAudio2MasteringVoice_DestroyVoice(dev->mastervoice);
        IXAudio2_Release(xaudio2);

        dev->mastervoice = NULL;
        xaudio2          = NULL;

        thread_close_mutex(dev->draining_mutex);
        free(dev);
    }

#if defined(_WIN32) && !defined(USE_FAUDIO)
    if (xaudio2_handle != NULL) {
        dynld_close(xaudio2_handle);
        xaudio2_handle = NULL;
    }
#endif
}

static int
xaudio2_get_supported_rates(UNUSED(const char *device_name), int *rates_out, const int max_rates)
{
    static const int candidates[] = { FREQ_44100, FREQ_48000 };
    int              count        = 0;

    /* No probing is possible, so every candidate is offered. */
    for (int i = 0; (i < 2) && (i < max_rates); i++)
        rates_out[count++] = candidates[i];

    return count;
}

static void *
xaudio2_init(void)
{
    xaudio2_t *dev = (xaudio2_t *) calloc(1, sizeof(xaudio2_t));

#if defined(_WIN32) && !defined(USE_FAUDIO)
    if (xaudio2_handle == NULL)
        xaudio2_handle = dynld_module("xaudio2_9.dll", xaudio2_imports);

    if (xaudio2_handle == NULL)
        xaudio2_handle = dynld_module("xaudio2_9redist.dll", xaudio2_imports);

    if (xaudio2_handle == NULL)
        goto fail;
#endif

    if (XAudio2Create(&xaudio2, 0, XAUDIO2_DEFAULT_PROCESSOR))
        goto fail;

#if defined(_WIN32) && !defined(USE_FAUDIO)
    LPWSTR dev_id = xa2_find_dev_id(sound_output_device);
    if (IXAudio2_CreateMasteringVoice(xaudio2, &dev->mastervoice, 2, FREQ, 0, dev_id, NULL, 0)) {
#else
    if (IXAudio2_CreateMasteringVoice(xaudio2, &dev->mastervoice, 2, FREQ, 0, 0, NULL, 0)) {
#endif
        IXAudio2_Release(xaudio2);
        xaudio2 = NULL;
        goto fail;
    }

    dev->draining_mutex = thread_create_mutex();

    return dev;

fail:
    free(dev);
    return NULL;
}

const sound_backend_t sound_backend_xaudio2 = {
#if defined(_WIN32) && !defined(USE_FAUDIO)
    .name               = "XAudio2",
#else
    .name               = "FAudio",
#endif
    .internal_name      = "xaudio2",
    .give_buffer        = xaudio2_give_buffer,
    .init_source        = xaudio2_init_source,
    .close_source       = xaudio2_close_source,
    .replace_source     = xaudio2_replace_source,
    .get_output_devices = xaudio2_get_output_devices,
    .init               = xaudio2_init,
    .close              = xaudio2_close,
    .get_input_devices  = NULL,
    .init_input         = NULL,
    .close_input        = NULL,
    .start_input        = NULL,
    .stop_input         = NULL,
    .get_input_rate     = NULL,
    .get_input_data     = NULL,
    .get_device_supported_rates = xaudio2_get_supported_rates
};
