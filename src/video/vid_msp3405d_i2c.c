/* SPDX-License-Identifier: GPL-2.0-or-later
 * 86Box I2C adapter for the MSP 3405D sound processor model.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/i2c.h>
#include <86box/sound.h>
#include <86box/vid_video_input.h>
#include <86box/vid_msp3405d.h>
#include <86box/fm_radio.h>

static bool
msp3405d_input_enabled(const msp3405d_t *msp)
{
    return !msp->input_enabled || msp->input_enabled(msp->input_priv);
}

/* The sound carrier of the VM video standard's TV system. */
static msp3405d_sound_if_t
msp3405d_sound_if(int standard)
{
    switch (standard) {
        case VIDEO_INPUT_NTSC_M:
        case VIDEO_INPUT_NTSC_M_JP:
        case VIDEO_INPUT_NTSC_KR:
        case VIDEO_INPUT_PAL_M:
        case VIDEO_INPUT_PAL_N:
        case VIDEO_INPUT_PAL_NC:
            return MSP3405D_SIF_4_5;
        case VIDEO_INPUT_PAL_I:
            return MSP3405D_SIF_6_0;
        case VIDEO_INPUT_PAL_D:
        case VIDEO_INPUT_SECAM_D:
        case VIDEO_INPUT_SECAM_K:
        case VIDEO_INPUT_SECAM_L:
        case VIDEO_INPUT_SECAM_LC:
            return MSP3405D_SIF_6_5;
        default: /* B/G/H, and PAL-60 from a European VCR's modulator */
            return MSP3405D_SIF_5_5;
    }
}

static fm_radio_receiver_t *
msp3405d_radio(const msp3405d_t *msp)
{
    return msp->radio ? msp->radio(msp->input_priv) : NULL;
}

static uint8_t
msp3405d_i2c_start(void *bus, uint8_t addr, uint8_t read, void *priv)
{
    msp3405d_t *msp = (msp3405d_t *) priv;

    (void) bus;
    (void) addr;
    fm_radio_receiver_t *rx = msp3405d_radio(msp);
    msp3405d_set_radio(msp, rx && fm_radio_receiver_signal(rx) >= 3, fm_radio_receiver_stereo(rx));
    /* A tuner in FM mode has no TV sound carrier to give. */
    const bool enabled = !rx && msp3405d_input_enabled(msp);
    const bool on_air  = msp->source ? video_input_consumer_on_air(msp->source) : video_input_mode != VIDEO_INPUT_OFF;
    msp3405d_set_input(msp, enabled && on_air,
                       msp3405d_sound_if(video_input_standard));
    msp3405d_start(msp, read != 0u);
    return 1;
}

static uint8_t
msp3405d_i2c_read(void *bus, uint8_t addr, void *priv)
{
    (void) bus;
    (void) addr;
    return msp3405d_read((msp3405d_t *) priv);
}

static uint8_t
msp3405d_i2c_write(void *bus, uint8_t addr, uint8_t byte, void *priv)
{
    (void) bus;
    (void) addr;
    return msp3405d_write((msp3405d_t *) priv, byte) ? 1u : 0u;
}

static void
msp3405d_i2c_stop(void *bus, uint8_t addr, void *priv)
{
    (void) bus;
    (void) addr;
    msp3405d_stop((msp3405d_t *) priv);
}

void
msp3405d_i2c_attach(void *i2c_bus, uint8_t addr7, msp3405d_t *msp,
                    bool (*input_enabled)(void *priv), void *input_priv)
{
    if (!i2c_bus || !msp)
        return;
    msp->input_enabled = input_enabled;
    msp->input_priv    = input_priv;
    i2c_sethandler(i2c_bus, addr7, 1,
                   msp3405d_i2c_start, msp3405d_i2c_read,
                   msp3405d_i2c_write, msp3405d_i2c_stop, msp);
}

void
msp3405d_set_radio_source(msp3405d_t *msp, fm_radio_receiver_t *(*radio)(void *priv))
{
    if (msp)
        msp->radio = radio;
}

void
msp3405d_set_video_source(msp3405d_t *msp, struct video_input_consumer_t *source)
{
    if (msp) {
        msp->source = source;
        video_input_audio_reader_reset(&msp->source_reader);
    }
}

void
msp3405d_i2c_detach(void *i2c_bus, uint8_t addr7, msp3405d_t *msp)
{
    if (!i2c_bus || !msp)
        return;
    i2c_removehandler(i2c_bus, addr7, 1,
                      msp3405d_i2c_start, msp3405d_i2c_read,
                      msp3405d_i2c_write, msp3405d_i2c_stop, msp);
}

/* Line-in source: SCART1 output at the rate the sound cards take input at.
 * The source audio (48 kHz) is pulled in emulated time, run through the
 * SCART1 path and resampled linearly; missing source audio is silence. */
#define MSP_AUDIO_MAX_IN 8192u

static void
msp3405d_audio_mix(int16_t *buffer, int frames, int rate, void *priv)
{
    static int16_t in[(MSP_AUDIO_MAX_IN + 1u) * 2u];
    msp3405d_t    *msp = (msp3405d_t *) priv;

    if (frames <= 0 || rate <= 0)
        return;

    const uint32_t step   = (uint32_t) (((uint64_t) VIDEO_INPUT_AUDIO_RATE << 16) / (uint32_t) rate);
    uint64_t       needed = ((uint64_t) msp->audio_pos + (uint64_t) step * (uint32_t) frames) >> 16;
    if (needed > MSP_AUDIO_MAX_IN)
        needed = MSP_AUDIO_MAX_IN;

    /* in[0] is the last frame of the previous block. */
    in[0] = msp->audio_prev[0];
    in[1] = msp->audio_prev[1];
    fm_radio_receiver_t *rx = msp3405d_radio(msp);
    size_t got = 0;
    if (rx) {
        /* The tuner is in FM mode: the demodulator hears the radio station. */
        fm_radio_receiver_read(rx, &in[2], (size_t) needed, VIDEO_INPUT_AUDIO_RATE);
        got = (size_t) needed;
    }
    const bool enabled = rx || msp3405d_input_enabled(msp);
    if (!rx) {
        if (msp->source)
            got = video_input_consumer_audio_read(msp->source, &msp->source_reader, &in[2], (size_t) needed,
                                                  VIDEO_INPUT_AUDIO_RATE, sound_in_line_lead_us()) ? (size_t) needed : 0;
        else
            got = video_input_read_audio(&in[2], (size_t) needed);
    }
    if (!enabled) {
        in[0] = in[1] = 0;
        got = 0;
    }
    if (got < needed)
        memset(&in[2u + got * 2u], 0, (size_t) (needed - got) * 2u * sizeof(int16_t));
    msp3405d_render(msp, &in[2], (unsigned) needed);

    uint32_t pos = msp->audio_pos;
    for (int f = 0; f < frames; ++f) {
        pos += step;
        uint32_t idx = pos >> 16;
        if (idx > (uint32_t) needed)
            idx = (uint32_t) needed;
        const uint32_t frac = idx ? (pos & 0xffffu) : 0u;
        const int16_t *a    = &in[(idx ? idx - 1u : 0u) * 2u];
        const int16_t *b    = &in[idx * 2u];
        for (int c = 0; c < 2; ++c) {
            const int32_t v = a[c] + (int32_t) (((int64_t) (b[c] - a[c]) * frac) >> 16);
            int32_t       m = buffer[f * 2 + c] + v;
            buffer[f * 2 + c] = (int16_t) (m > 32767 ? 32767 : m < -32768 ? -32768 : m);
        }
    }
    msp->audio_pos     = pos - (uint32_t) (needed << 16);
    msp->audio_prev[0] = in[needed * 2u];
    msp->audio_prev[1] = in[needed * 2u + 1u];
}

void
msp3405d_audio_attach(msp3405d_t *msp)
{
    if (!msp || msp->audio_attached)
        return;
    msp->audio_pos      = 0;
    msp->audio_prev[0]  = msp->audio_prev[1] = 0;
    msp->audio_attached = true;
    sound_in_add_source(msp3405d_audio_mix, msp);
}

void
msp3405d_audio_set_id(msp3405d_t *msp, const char *id)
{
    if (!msp || !msp->audio_attached)
        return;
    sound_in_set_source_id(msp3405d_audio_mix, msp, id);
}

void
msp3405d_audio_detach(msp3405d_t *msp)
{
    if (!msp || !msp->audio_attached)
        return;
    sound_in_remove_source(msp3405d_audio_mix, msp);
    msp->audio_attached = false;
}
