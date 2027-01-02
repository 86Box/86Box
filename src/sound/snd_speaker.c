/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the PC speaker.
 *
 *          Band-limited step synthesis ported from the "impulse" PC
 *          speaker model of DOSBox Staging. Every change of the speaker
 *          level adds a windowed-sinc impulse at its exact sub-sample
 *          time, and the output is the leaky running integral of those
 *          impulses. The edges come from 86Box's own PIT, which reports
 *          each OUT change at its emulated time, so the separate counter
 *          model of the original is not needed.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          The DOSBox Staging Team
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2019 Miran Grca.
 *          SPDX-FileCopyrightText: 2025-2026 The DOSBox Staging Team
 *          SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <86box/device.h>
#include <86box/snd_speaker.h>
#include <86box/sound.h>
#include <86box/timer.h>

#ifndef M_PI
#    define M_PI 3.14159265358979323846
#endif

int speaker_mute   = 0;
int speaker_gated  = 0;
int speaker_enable = 0;
int speaker_profile = SPEAKER_DEFAULT;

/* Representative drivers. Frequencies from Visaton K 50 (8 ohm) and
   Murata PKM22EPPH2001 / PKM13EPYH4000. Damping, acoustic loading and
   insertion losses are estimates, not measured case responses. */
static const struct {
    const char *id;
    double resonance, q, upper, upper_q, aperture, gain;
} speaker_profiles[SPEAKER_PROFILE_COUNT] = {
    [SPEAKER_DEFAULT]       = { "default",        0,   0,     0,    0,    0,   0 },
    [SPEAKER_FRONT_PIEZO]   = { "front-piezo", 2000, 3.2,  2500, 0.83, 7000, .39 },
    [SPEAKER_FRONT_CONE]    = { "front-cone",   500, 1.1, 10000, 0.71, 7200, .95 },
    [SPEAKER_BOTTOM_CONE]   = { "bottom-cone",  500, 1.1, 10000, 0.71, 2400, .79 },
    [SPEAKER_ONBOARD_PIEZO] = { "board-piezo", 4000, 4.5,  4750, 0.80, 5100, .30 }
};

const char *
speaker_profile_name(int profile)
{
    if (profile < 0 || profile >= SPEAKER_PROFILE_COUNT)
        profile = SPEAKER_DEFAULT;
    return speaker_profiles[profile].id;
}

/* Height of one level step, as the old model's 0 to 0x1400 swing. */
#define SPEAKER_STEP          5120.0

/* The impulse spans 3.125 ms at any rate, as in Staging. */
#define SINC_DURATION_US      3125
/* Staging uses 32; a PIT clock is 0.84 us, so finer phases keep the
   duty steps of a PWM player apart (a 1/32 sample is 0.65 us). */
#define SINC_OVERSAMPLING     256

/* Staging keeps the cutoff of its original 32 kHz model at every rate. */
#define SINC_REF_RATE         32000.0
#define SINC_REF_MARGIN       0.2

/* The leak of the integrator, per sample at 48 kHz. */
#define SINC_FADE_48K         0.999

/* Below this, the integrator and the filter states count as zero. */
#define SPEAKER_REST          1e-15

/* 3rd-order high-pass and low-pass. The high-pass is Staging's; its
   4300 Hz low-pass took most of the edge off a square-wave beep, so the
   cutoff sits higher, kept below Nyquist at low output rates. */
#define FILTER_HP_HZ          120.0
#define FILTER_LP_HZ          8000.0
#define FILTER_LP_MAX_NYQUIST 0.8

/* Rapid reloads of an undersampled mode 2/3 count, up to 1 ms apart,
   are a noise source, as in Staging. */
#define UNDERSAMPLED_GAP_MS   1.0
#define PIT_RATE_HZ           1193182.0

/* Mindset's fixed-tone self-oscillating beeper (BP1). */
#define MINDSET_SPEAKER_FREQ_HZ    896.5
#define MINDSET_SPEAKER_HALF_TICKS ((uint64_t) ((double) TIMER_USEC * 500000.0 / MINDSET_SPEAKER_FREQ_HZ))

/* Holds a block and the tail of the impulses past it. */
#define RING_SIZE             8192
#define RING_MASK             (RING_SIZE - 1)

typedef struct biquad_t {
    double b0, b1, b2, a1, a2;
    double z1, z2;
} biquad_t;

typedef struct speaker_t {
    void      *source;    /* Own source, NULL while routed. */
    void      *clock_src; /* Source whose clock places the edges. */
    const int *clock;
    int        pin_driven; /* PC-98: the pin state is given directly. */
    int        mindset;    /* Mindset fixed-tone beeper mode. */

    /* Impulse table, built for the rate of the clock source. */
    int    rate;
    int    quality; /* Taps per impulse. */
    float *lut;
    double fade;

    /* Impulses not yet integrated, indexed by absolute sample number. */
    float    ring[RING_SIZE];
    uint64_t rd;       /* Absolute number of sample 0 of the open block. */
    uint64_t ring_end; /* Absolute number of the sample after the last tap. */
    double   acc;

    int profile;
    /* High-pass (1st order + biquad), then low-pass (same). */
    biquad_t filt[4];

    int level; /* Level last emitted, in half steps (0 low, 1 mid, 2 high). */
    int out;   /* Counter output. */
    int pc98_enabled;
    int pc98_output;
    int mindset_on;
    int mindset_out;
    pc_timer_t tone_timer;

    /* Undersampled mode 2/3 handling. */
    int    min_count;
    int    undersampled; /* Undersampled count, 0 when none. */
    int    have_reload;
    double reload_time; /* Absolute samples. */
} speaker_t;

static speaker_t *speaker      = NULL;
static void      *speaker_route = NULL;

static void speaker_get_buffer(int32_t *buffer, uint16_t len, void *priv);

/* Raised-cosine-windowed sinc at time t (s) after the start of the impulse. */
static double
speaker_calc_impulse(const double t, const double fs, const double q)
{
    const double margin = (fs / SINC_REF_RATE) * (2.0 + SINC_REF_MARGIN) - 2.0;
    const double fc     = fs / (2.0 + margin);
    const double mid    = q / (2.0 * fs);
    double       x;
    double       sinc;

    if ((t <= 0.0) || ((t * fs) >= q))
        return 0.0;

    x    = 2.0 * fc * M_PI * (t - mid);
    sinc = (x == 0.0) ? 1.0 : (sin(x) / x);

    return (1.0 + cos(2.0 * fs * M_PI * (mid - t) / q)) * sinc / 2.0;
}

static void
speaker_set_biquad(biquad_t *f, const int high, const int first_order, const double fc, const double fs, const double q)
{
    const double k = tan(M_PI * fc / fs);

    memset(f, 0, sizeof(biquad_t));

    if (first_order) {
        const double n = 1.0 / (k + 1.0);

        f->b0 = high ? n : (k * n);
        f->b1 = high ? -n : (k * n);
        f->a1 = (k - 1.0) * n;
    } else {
        /* Bilinear transform of the damped pole pair. */
        const double n = 1.0 / (1.0 + k / q + (k * k));

        f->b0 = high ? n : (k * k * n);
        f->b1 = high ? (-2.0 * n) : (2.0 * f->b0);
        f->b2 = f->b0;
        f->a1 = 2.0 * ((k * k) - 1.0) * n;
        f->a2 = (1.0 - k / q + (k * k)) * n;
    }
}

static __inline double
speaker_biquad(biquad_t *f, const double x)
{
    const double y = (f->b0 * x) + f->z1;

    f->z1 = (f->b1 * x) - (f->a1 * y) + f->z2;
    f->z2 = (f->b2 * x) - (f->a2 * y);

    return y;
}

static int
speaker_active_profile(const speaker_t *dev)
{
    /* A sound chip or mixer receives the electrical signal directly. */
    if (dev->pin_driven || speaker_route || filter_pc_speaker ||
        speaker_profile < 0 || speaker_profile >= SPEAKER_PROFILE_COUNT)
        return SPEAKER_DEFAULT;
    return speaker_profile;
}

static void
speaker_set_filters(speaker_t *dev, int profile)
{
    const double fs = dev->rate;
    const double limit = FILTER_LP_MAX_NYQUIST * fs / 2.0;
    dev->profile = profile;
    speaker_set_biquad(&dev->filt[0], 1, 1, fmin(FILTER_HP_HZ, limit), fs, 1);
    if (profile == SPEAKER_DEFAULT) {
        const double lp = fmin(FILTER_LP_HZ, limit);
        speaker_set_biquad(&dev->filt[1], 1, 0, fmin(FILTER_HP_HZ, limit), fs, 1);
        speaker_set_biquad(&dev->filt[2], 0, 1, lp, fs, 1);
        speaker_set_biquad(&dev->filt[3], 0, 0, lp, fs, 1);
        return;
    }

    /* Pressure follows diaphragm acceleration, s²/(s² + w*s/Q + w²).
       A piezo's narrow bending mode feeds its acoustic cavity. For a
       cone the upper pair represents the driver bandwidth. One extra
       pole models the grille, floor gap or path out of the chassis. */
    speaker_set_biquad(&dev->filt[1], 1, 0, fmin(speaker_profiles[profile].resonance, limit),
                       fs, speaker_profiles[profile].q);
    speaker_set_biquad(&dev->filt[2], 0, 1, fmin(speaker_profiles[profile].aperture, limit), fs, 1);
    speaker_set_biquad(&dev->filt[3], 0, 0, fmin(speaker_profiles[profile].upper, limit),
                       fs, speaker_profiles[profile].upper_q);
    dev->filt[1].b0 *= speaker_profiles[profile].gain;
    dev->filt[1].b1 *= speaker_profiles[profile].gain;
    dev->filt[1].b2 *= speaker_profiles[profile].gain;
}

static void
speaker_set_rate(speaker_t *dev, int rate)
{
    double sum = 0.0;

    if (rate <= 0)
        rate = SOUND_FREQ;

    free(dev->lut);

    dev->rate    = rate;
    dev->quality = (int) (((int64_t) rate * SINC_DURATION_US + 999999) / 1000000);
    dev->lut     = (float *) calloc(dev->quality * SINC_OVERSAMPLING, sizeof(float));

    for (int i = 0; i < (dev->quality * SINC_OVERSAMPLING); i++)
        dev->lut[i] = (float) speaker_calc_impulse((double) i / ((double) rate * SINC_OVERSAMPLING),
                                                   (double) rate, (double) dev->quality);

    /* Make one step integrate to exactly SPEAKER_STEP. */
    for (int k = 0; k < dev->quality; k++)
        sum += dev->lut[k * SINC_OVERSAMPLING];
    if (sum > 0.0) {
        for (int i = 0; i < (dev->quality * SINC_OVERSAMPLING); i++)
            dev->lut[i] = (float) (dev->lut[i] * (SPEAKER_STEP / sum));
    }

    dev->fade      = pow(SINC_FADE_48K, 48000.0 / (double) rate);
    dev->min_count = (int) ceil(2.0 * PIT_RATE_HZ / (double) rate);

    speaker_set_filters(dev, speaker_active_profile(dev));

    memset(dev->ring, 0, sizeof(dev->ring));
    dev->ring_end = dev->rd;
    dev->acc      = 0.0;
}

/* Where the clock source is now, in samples since the open block started. */
static double
speaker_now(const speaker_t *dev)
{
    return (double) *dev->clock + sound_source_get_phase(dev->clock_src);
}

static void
speaker_add_impulse(speaker_t *dev, double t, const float step)
{
    int64_t base;
    int     phase_raw;
    int     phase;
    int     k_start;

    if (t < 0.0)
        t = 0.0;

    base      = (int64_t) t;
    phase_raw = (int) (((t - (double) base) * SINC_OVERSAMPLING) + 0.5);
    if (phase_raw >= SINC_OVERSAMPLING) {
        base++;
        phase_raw = 0;
    }

    /* Tap k lands on sample base + k (+1 when between samples), at
       (sample - t) after the edge, which the oversampled table rounds. */
    if (phase_raw != 0) {
        base++;
        phase   = SINC_OVERSAMPLING - phase_raw;
        k_start = 0;
    } else {
        phase   = 0;
        k_start = 1;
    }

    for (int k = k_start; k < dev->quality; k++)
        dev->ring[(dev->rd + (uint64_t) base + (uint64_t) k) & RING_MASK] +=
            step * dev->lut[phase + (k * SINC_OVERSAMPLING)];

    if ((dev->rd + (uint64_t) base + (uint64_t) dev->quality) > dev->ring_end)
        dev->ring_end = dev->rd + (uint64_t) base + (uint64_t) dev->quality;
}

/* Emits a step to the given level at the given time, if it changes. */
static void
speaker_emit(speaker_t *dev, const int level, const double t)
{
    if (level == dev->level)
        return;

    /* A full low-to-high transition keeps the original impulse gain. */
    speaker_add_impulse(dev, t, (float) (level - dev->level) * 0.5f);
    dev->level = level;
}

/* The level the speaker sees: data bit AND counter output. */
static int
speaker_ibm_level(const speaker_t *dev)
{
    if (!speaker_enable)
        return 0;

    /* An undersampled count is ultrasonic and is heard as its average.
       Divisor 2 has equal high and low times, so it averages to the
       midpoint; divisor 1 has no low half-cycle and stays high, as do
       the other ultrasonic divisors. Paratrooper switches between 1 and
       2 for its helicopter rotor sound. */
    if (dev->undersampled)
        return (speaker_gated && (dev->undersampled == 2)) ? 1 : 2;

    return dev->out ? 2 : 0;
}

static int
speaker_ready(const speaker_t *dev)
{
    return (dev != NULL) && (dev->clock != NULL) && (dev->lut != NULL);
}

/* PIT load function: counter mode and count, 0x10000 for 0. */
void
speaker_set_count(const uint8_t new_m, const int new_count)
{
    speaker_t   *dev = speaker;
    const int    m   = new_m & 7;
    const int    periodic = (m == 2) || (m == 3) || (m == 6) || (m == 7);
    double       t;
    double       now;

    if (!speaker_ready(dev) || dev->pin_driven)
        return;

    t   = speaker_now(dev);
    now = (double) dev->rd + t;

    if (periodic && (new_count > 0) && (new_count < dev->min_count)) {
        /* Too fast to represent: the counter edges would only alias. */
        const int prev = dev->undersampled;
        int       rapid;

        dev->undersampled = new_count;

        /* Divisors 1 and 2 have distinct average levels. */
        if (new_count <= 2) {
            dev->have_reload = 0;
            speaker_emit(dev, speaker_ibm_level(dev), t);
            return;
        }

        /* Rapid reloads of the other undersampled counts are used as a
           noise source, so toggle the level for each one, as Staging
           does. */
        rapid = dev->have_reload &&
                ((now - dev->reload_time) <= (UNDERSAMPLED_GAP_MS * dev->rate / 1000.0));

        dev->have_reload = 1;
        dev->reload_time = now;

        if (rapid && speaker_gated && speaker_enable)
            speaker_emit(dev, (dev->level == 2) ? 0 : 2, t);
        else if (prev <= 2)
            speaker_emit(dev, speaker_ibm_level(dev), t);
        return;
    }

    dev->have_reload = 0;
    if (dev->undersampled) {
        dev->undersampled = 0;
        speaker_emit(dev, speaker_ibm_level(dev), t);
    }
}

/* Counter output edge, at the time it happens. */
void
speaker_set_out(const int out)
{
    speaker_t *dev = speaker;

    if (!speaker_ready(dev) || dev->pin_driven) {
        if (dev != NULL)
            dev->out = !!out;
        return;
    }

    dev->out = !!out;
    if (!dev->undersampled)
        speaker_emit(dev, speaker_ibm_level(dev), speaker_now(dev));
}

/* Port 61h (or equivalent): timer gate and speaker data bits. */
void
speaker_set_input(const int gated, const int enable)
{
    speaker_t *dev = speaker;

    speaker_gated  = !!gated;
    speaker_enable = !!enable;

    if (!speaker_ready(dev) || dev->pin_driven)
        return;

    speaker_emit(dev, speaker_ibm_level(dev), speaker_now(dev));
}

/* PC-98: the speaker is PIT OUT1 gated by /BUZ. Software plays samples by
   pulse-width modulating it, which the band-limited steps resolve. */
void
speaker_set_pc98_state(const int enabled, const int output)
{
    speaker_t *dev = speaker;

    if ((dev == NULL) || !dev->pin_driven)
        return;

    dev->pc98_enabled = !!enabled;
    dev->pc98_output  = !!output;

    if (speaker_ready(dev))
        speaker_emit(dev, (dev->pc98_enabled && dev->pc98_output) ? 2 : 0, speaker_now(dev));
}

static void
speaker_mindset_tick(void *priv)
{
    speaker_t *dev = (speaker_t *) priv;

    if (!dev->mindset_on || !speaker_ready(dev))
        return;

    dev->mindset_out = !dev->mindset_out;
    speaker_emit(dev, dev->mindset_out ? 2 : 0, speaker_now(dev));
    timer_advance_u64(&dev->tone_timer, MINDSET_SPEAKER_HALF_TICKS);
}

/* Mindset BP1: fixed-tone self-oscillating beeper, switched on and off by
   the system controller's P2.5 pin. */
void
speaker_set_mindset_state(const int on)
{
    speaker_t *dev = speaker;

    if ((dev == NULL) || !dev->mindset || !speaker_ready(dev))
        return;

    if (dev->mindset_on == !!on)
        return;

    dev->mindset_on = !!on;

    if (dev->mindset_on) {
        dev->mindset_out = 1;
        speaker_emit(dev, 2, speaker_now(dev));
        timer_set_delay_u64(&dev->tone_timer, MINDSET_SPEAKER_HALF_TICKS);
    } else {
        timer_disable(&dev->tone_timer);
        dev->mindset_out = 0;
        speaker_emit(dev, 0, speaker_now(dev));
    }
}

/* No impulse left to integrate, and the integrator and the filters hold
   exactly zero: every sample of the open block is zero. */
static int
speaker_at_rest(const speaker_t *dev)
{
    if ((dev->ring_end > dev->rd) || (dev->acc != 0.0))
        return 0;

    for (int f = 0; f < 4; f++) {
        if ((dev->filt[f].z1 != 0.0) || (dev->filt[f].z2 != 0.0))
            return 0;
    }

    return 1;
}

/* Once the speaker has gone quiet, the leak of the integrator stops at the
   smallest denormal instead of zero, and the filters follow it into the
   denormals, where every operation is slow on x86. Values this small are
   far below one output step: set them to zero, which puts the speaker at
   rest. */
static void
speaker_settle(speaker_t *dev)
{
    if ((dev->ring_end > dev->rd) || (fabs(dev->acc) >= SPEAKER_REST))
        return;

    for (int f = 0; f < 4; f++) {
        if ((fabs(dev->filt[f].z1) >= SPEAKER_REST) || (fabs(dev->filt[f].z2) >= SPEAKER_REST))
            return;
    }

    dev->acc = 0.0;
    for (int f = 0; f < 4; f++)
        dev->filt[f].z1 = dev->filt[f].z2 = 0.0;
}

/* Integrates the open block into the buffer. */
static void
speaker_integrate(speaker_t *dev, int32_t *buffer, const uint16_t len, const int mute)
{
    for (uint16_t c = 0; c < len; c++) {
        float  *w = &dev->ring[(dev->rd + c) & RING_MASK];
        double  v;
        double  val_l;
        double  val_r;

        dev->acc += *w;
        *w = 0.0f;

        v = dev->acc;
        dev->acc *= dev->fade;

        /* The low-pass models a PC speaker cone; the PC-98 beeper keeps
           its highs, as DOSBox-X recordings show. */
        for (int f = 0; f < (dev->pin_driven ? 2 : 4); f++)
            v = speaker_biquad(&dev->filt[f], v);

        if (mute || (buffer == NULL))
            continue;

        val_l = val_r = v;
        /* Sound card mixers with a PC speaker input. */
        if (filter_pc_speaker != NULL) {
            filter_pc_speaker(0, &val_l, filter_pc_speaker_p);
            filter_pc_speaker(1, &val_r, filter_pc_speaker_p);
        }
        buffer[c << 1] += (int32_t) val_l;
        buffer[(c << 1) + 1] += (int32_t) val_r;
    }
}

/* Integrates the open block into the buffer and starts the next one. */
static void
speaker_render(speaker_t *dev, int32_t *buffer, const uint16_t len, const int mute)
{
    const int rate = sound_source_get_rate(dev->clock_src);

    /* A mixer input may have attached after the speaker was created. */
    const int profile = speaker_active_profile(dev);
    if (profile != dev->profile)
        speaker_set_filters(dev, profile);

    /* At rest, every sample of the block is zero and there is nothing to
       do, unless a sound card mixer with a PC speaker input runs its own
       filters on them. */
    if (!speaker_at_rest(dev) || (!mute && (buffer != NULL) && (filter_pc_speaker != NULL)))
        speaker_integrate(dev, buffer, len, mute);

    dev->rd += len;

    speaker_settle(dev);

    /* The host rate changed: rebuild for the new one at a block boundary. */
    if (rate != dev->rate)
        speaker_set_rate(dev, rate);
}

static void
speaker_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    speaker_t *dev = (speaker_t *) priv;

    speaker_render(dev, buffer, len, speaker_mute);
}

/* For a sound chip that mixes the speaker into its own output (the
   Tandy 1000 76496 AUDIO IN pin): called from its buffer callback. */
void
speaker_render_routed(int32_t *buffer, const uint16_t len, const int mute)
{
    speaker_t *dev = speaker;

    if (!speaker_ready(dev) || (dev->source != NULL))
        return;

    speaker_render(dev, buffer, len, mute || speaker_mute);
}

static void
speaker_use_clock(speaker_t *dev, void *src)
{
    dev->clock_src = src;
    dev->clock     = (src != NULL) ? sound_source_get_pos_ptr(src) : NULL;
    if (src != NULL)
        speaker_set_rate(dev, sound_source_get_rate(src));
}

/* Makes the speaker follow another source's clock and render from its
   callback instead of having its own. NULL ends the routing. */
void
speaker_set_route(void *source)
{
    speaker_t *dev = speaker;

    speaker_route = source;

    if (dev == NULL)
        return;

    if (dev->source != NULL) {
        if (source == NULL)
            return;
        sound_source_remove(dev->source);
        dev->source = NULL;
    }

    /* Once unrouted, the speaker stays silent until it is reinitialised. */
    speaker_use_clock(dev, source);
}

/* Use the 48 kHz case clock only for a standalone PC speaker. Preserve
   sound card mixer inputs, routed chips and the separate PC-98 buzzer.
   This temporary attachment must not set the persistent speaker_route. */
int
speaker_mount_case(void *source)
{
    speaker_t *dev = speaker;
    if (!source || !speaker_ready(dev) || !dev->source || dev->pin_driven ||
        speaker_route || filter_pc_speaker)
        return 0;
    sound_source_remove(dev->source);
    dev->source = NULL;
    speaker_use_clock(dev, source);
    return 1;
}

void
speaker_render_case(void *source, int32_t *buffer, uint16_t len)
{
    speaker_t *dev = speaker;
    if (speaker_ready(dev) && dev->clock_src == source && !dev->source)
        speaker_render(dev, buffer, len, speaker_mute);
}

static void
speaker_close(void *priv)
{
    speaker_t *dev = (speaker_t *) priv;

    if (dev->mindset)
        timer_disable(&dev->tone_timer);

    if (dev->source != NULL)
        sound_source_remove(dev->source);

    free(dev->lut);
    free(dev);

    speaker = NULL;
}

static void *
speaker_init(const device_t *info)
{
    speaker_t *dev = (speaker_t *) calloc(1, sizeof(speaker_t));

    if (dev == NULL)
        return NULL;

    speaker_mute   = 0;
    speaker_gated  = 0;
    speaker_enable = 0;

    dev->pin_driven = (info->local == 1);
    dev->mindset    = (info->local == 2);
    dev->out        = 1;

    if ((speaker_route != NULL) && !dev->pin_driven && !dev->mindset)
        speaker_use_clock(dev, speaker_route);
    else {
        dev->source = sound_source_add_stream(I_NORMAL, speaker_get_buffer, dev);
        speaker_use_clock(dev, dev->source);
    }

    if (dev->mindset)
        timer_add(&dev->tone_timer, speaker_mindset_tick, dev, 0);

    speaker = dev;

    return dev;
}

const device_t speaker_device = {
    .name          = "PC Speaker",
    .internal_name = "speaker",
    .flags         = 0,
    .local         = 0,
    .init          = speaker_init,
    .close         = speaker_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t speaker_pc98_device = {
    .name          = "NEC PC-98 System Speaker",
    .internal_name = "speaker_pc98",
    .flags         = 0,
    .local         = 1,
    .init          = speaker_init,
    .close         = speaker_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t speaker_mindset_device = {
    .name          = "Mindset PC System Speaker",
    .internal_name = "speaker_mindset",
    .flags         = 0,
    .local         = 2,
    .init          = speaker_init,
    .close         = speaker_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
