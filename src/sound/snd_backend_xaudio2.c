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

#define FREQ   SOUND_FREQ
#define BUFLEN SOUNDBUFLEN

typedef struct _xaudio2l_ {
    IXAudio2               *engine;
    IXAudio2MasteringVoice *mastervoice;
#if defined(_WIN32) && !defined(USE_FAUDIO)
    void                   *module;
#endif
} xaudio2_t;

typedef struct _xaudio2_source_ {
    IXAudio2SourceVoice *   srcvoice;
    int                     sample_rate;
} xaudio2_source_t;

#if defined(_WIN32) && !defined(USE_FAUDIO)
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

/* Name lookups use a private list, so an open on the emulation thread
   cannot invalidate the list or endpoint ID used by the settings UI. */
typedef struct {
    char   names[8192];
    size_t used;
} output_list_t;

static int
name_exists(const output_list_t *list, const char *name)
{
    for (const char *p = list->names; *p; p += strlen(p) + 1) {
        if (!strcmp(p, name))
            return 1;
    }
    return 0;
}

/* Preserve the plain name for the first endpoint for old configurations. */
static const char *
append_name(output_list_t *list, const char *base)
{
    char        numbered[sizeof(sound_output_device)];
    const char *name = base;

    for (int n = 2; name_exists(list, name); n++) {
        if (snprintf(numbered, sizeof(numbered), "%s (%d)", base, n) >= (int) sizeof(numbered))
            return NULL;
        name = numbered;
    }
    const size_t len = strlen(name) + 1;
    if (len <= 1 || len > sizeof(sound_output_device) || list->used + len >= sizeof(list->names))
        return NULL;
    char *result = list->names + list->used;
    memcpy(result, name, len);
    list->used += len;
    return result;
}

#if defined(_WIN32) && !defined(USE_FAUDIO)
/* GUIDs defined locally to avoid INITGUID/linking complications. */
static const GUID   xa2_CLSID_MMDeviceEnumerator = { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
static const GUID   xa2_IID_IMMDeviceEnumerator  = { 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
static const PROPERTYKEY xa2_FriendlyNameKey     = { { 0xA45C254E, 0xDF1C, 0x4EFD, { 0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0 } }, 14 };

static LPWSTR
xa2_enumerate(output_list_t *list, const char *target)
{
    IMMDeviceEnumerator *penum = NULL;
    IMMDeviceCollection *pcoll = NULL;
    UINT                 count = 0;
    LPWSTR               result = NULL;
    HRESULT              co_hr;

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

    for (UINT i = 0; i < count && !result; i++) {
        IMMDevice      *pdev   = NULL;
        IPropertyStore *pprops = NULL;
        PROPVARIANT     var;

        if (FAILED(IMMDeviceCollection_Item(pcoll, i, &pdev)))
            continue;

        memset(&var, 0, sizeof(var));
        if (FAILED(IMMDevice_OpenPropertyStore(pdev, STGM_READ, &pprops))) {
            IMMDevice_Release(pdev);
            continue;
        }

        if (SUCCEEDED(IPropertyStore_GetValue(pprops, &xa2_FriendlyNameKey, &var))
            && var.vt == VT_LPWSTR) {
            char name_u8[512];
            int  len = WideCharToMultiByte(CP_UTF8, 0, var.pwszVal, -1,
                                           name_u8, (int) sizeof(name_u8), NULL, NULL);
            const char *name = len > 1 ? append_name(list, name_u8) : NULL;
            if (target && name && !strcmp(target, name))
                IMMDevice_GetId(pdev, &result);
        }

        PropVariantClear(&var);
        IPropertyStore_Release(pprops);
        IMMDevice_Release(pdev);
    }

    IMMDeviceCollection_Release(pcoll);
    IMMDeviceEnumerator_Release(penum);

done:
    if (SUCCEEDED(co_hr))
        CoUninitialize();
    return result;
}

#else
/* FAudio supplies up to 256 UTF-16 code units even on platforms where
   wchar_t is 32 bits. Convert independently of the host locale. */
static int
faudio_device_name(const FAudioDeviceDetails *details, char *out)
{
    const size_t count = sizeof(details->DisplayName) / sizeof(details->DisplayName[0]);
    size_t used = 0;
    for (size_t i = 0; i < count && details->DisplayName[i]; i++) {
        uint32_t cp = (uint16_t) details->DisplayName[i];
        if (cp >= 0xd800 && cp <= 0xdfff) {
            if (cp > 0xdbff || ++i >= count)
                return 0;
            uint32_t low = (uint16_t) details->DisplayName[i];
            if (low < 0xdc00 || low > 0xdfff)
                return 0;
            cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
        }
        int bytes = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
        if (used + bytes >= sizeof(sound_output_device))
            return 0;
        for (int j = bytes - 1; j > 0; j--) {
            out[used + j] = (char) (0x80 | (cp & 0x3f));
            cp >>= 6;
        }
        out[used] = (char) (cp | (bytes == 1 ? 0 : (0xff << (8 - bytes))));
        used += bytes;
    }
    out[used] = '\0';
    return used > 0;
}

static int
faudio_enumerate(FAudio *engine, output_list_t *list, const char *target)
{
    uint32_t count = 0;
    if (FAudio_GetDeviceCount(engine, &count))
        return -1;

    /* Index zero is the default endpoint, represented by an empty name. */
    for (uint32_t i = 1; i < count; i++) {
        FAudioDeviceDetails details = { 0 };
        char name_u8[sizeof(sound_output_device)];
        if (FAudio_GetDeviceDetails(engine, i, &details) || !faudio_device_name(&details, name_u8))
            continue;
        const char *name = append_name(list, name_u8);
        if (target && name && !strcmp(name, target))
            return (int) i;
    }
    return -1;
}
#endif /* _WIN32 && !USE_FAUDIO */

static void
xaudio2_give_buffer(void *priv, void *src, const void *buf, const int size, UNUSED(int gain))
{
    const xaudio2_t *       dev    = (xaudio2_t *) priv;
    const xaudio2_source_t *source = (xaudio2_source_t *) src;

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
        if (IXAudio2SourceVoice_SubmitSourceBuffer(source->srcvoice, &buffer, NULL))
            free(buffer.pContext);
    }
}

static void *
xaudio2_init_source(void *priv, int sample_rate, int buffer_size)
{
    const xaudio2_t *dev = priv;
    xaudio2_source_t *source = (xaudio2_source_t *) calloc(1, sizeof(xaudio2_source_t));

    if (!source)
        return NULL;

    WAVEFORMATEX fmt;
    fmt.nChannels = 2;

    fmt.wFormatTag     = WAVE_FORMAT_PCM;
    fmt.wBitsPerSample = 16;

    source->sample_rate = sample_rate;

    fmt.nSamplesPerSec  = sample_rate;
    fmt.nBlockAlign     = fmt.nChannels * fmt.wBitsPerSample / 8;
    fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
    fmt.cbSize          = 0;

    if (IXAudio2_CreateSourceVoice(dev->engine, &source->srcvoice, &fmt, 0, 2.0f, &callbacks, NULL, NULL)) {
        free(source);
        return NULL;
    }

    (void) IXAudio2SourceVoice_SetVolume(source->srcvoice, 1, XAUDIO2_COMMIT_NOW);

    /* Queue silence ahead of the first real block, as the other backends do, so
       that a source that has just been (re)opened, e.g. after a rate change,
       does not run dry and glitch before the guest's audio catches up. */
    for (int c = 0; c < 4; c++) {
        XAUDIO2_BUFFER buffer = { 0 };

        buffer.pAudioData = calloc(buffer_size, sizeof(int16_t));
        if (buffer.pAudioData == NULL)
            break;
        buffer.AudioBytes = buffer_size * sizeof(int16_t);
        buffer.PlayLength = (uint32_t) (buffer_size >> 1);
        buffer.pContext   = (void *) buffer.pAudioData;
        if (IXAudio2SourceVoice_SubmitSourceBuffer(source->srcvoice, &buffer, NULL)) {
            free(buffer.pContext);
            break;
        }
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

static const char *
xaudio2_get_output_devices(void)
{
    static output_list_t list;
    memset(&list, 0, sizeof(list));
#if defined(_WIN32) && !defined(USE_FAUDIO)
    xa2_enumerate(&list, NULL);
#else
    FAudio *engine = NULL;
    if (!FAudioCreate(&engine, 0, FAUDIO_DEFAULT_PROCESSOR)) {
        faudio_enumerate(engine, &list, NULL);
        FAudio_Release(engine);
    }
#endif
    return list.used ? list.names : NULL;
}

static void
xaudio2_close(void *priv)
{
    xaudio2_t *dev = (xaudio2_t *) priv;

    if (dev != NULL) {
        if (dev->mastervoice)
            IXAudio2MasteringVoice_DestroyVoice(dev->mastervoice);
        if (dev->engine)
            IXAudio2_Release(dev->engine);
#if defined(_WIN32) && !defined(USE_FAUDIO)
        dynld_close(dev->module);
#endif
        free(dev);
    }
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
xaudio2_init(const char *device_name)
{
    xaudio2_t *dev = (xaudio2_t *) calloc(1, sizeof(xaudio2_t));

    if (!dev)
        return NULL;

#if defined(_WIN32) && !defined(USE_FAUDIO)
    dev->module = dynld_module("xaudio2_9.dll", xaudio2_imports);
    if (!dev->module)
        dev->module = dynld_module("xaudio2_9redist.dll", xaudio2_imports);

    if (!dev->module)
        goto fail;
#endif

    /* Each XAudio2 engine supports only one mastering voice. */
    if (XAudio2Create(&dev->engine, 0, XAUDIO2_DEFAULT_PROCESSOR))
        goto fail;

    output_list_t list = { 0 };
#if defined(_WIN32) && !defined(USE_FAUDIO)
    LPWSTR dev_id = *device_name ? xa2_enumerate(&list, device_name) : NULL;
    if (*device_name && !dev_id)
        goto fail;
    HRESULT hr = IXAudio2_CreateMasteringVoice(dev->engine, &dev->mastervoice, 2, FREQ, 0, dev_id, NULL, 0);
    CoTaskMemFree(dev_id);
    if (FAILED(hr))
#else
    int index = *device_name ? faudio_enumerate(dev->engine, &list, device_name) : 0;
    if (index < 0 || FAudio_CreateMasteringVoice(dev->engine, &dev->mastervoice, 2, FREQ, 0, index, NULL))
#endif
        goto fail;

    return dev;

fail:
    xaudio2_close(dev);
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
