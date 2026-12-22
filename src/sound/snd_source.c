/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Sound source management.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2026 Miran Grca.
 */
#include <stdint.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#ifdef QT_RECORDING
#    include <86box/recording.h>
#endif
#include <86box/86box.h>
#include <86box/runctl.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/sound.h>
#ifdef PHYSICAL_STORAGE
#    include <86box/storage_physics.h>
#endif
#include <86box/timer.h>
#include <86box/automation.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <stdio.h>
#include <math.h>
#include "snd_outputs.h"

typedef struct sound_source_t {
    const char *           name;

    void *                 src;
    int32_t *              buf;

    int16_t *              buf16;

    int                    cls;        /* Stream class + 1, 0 for none. */
    int                    pos;
    int                    gain;       /* Per-source gain in dB. */
    int                    muted;      /* Per-source mute override. */
    int                    playback_route; /* Sound card slot or system playback route. */
    sound_output_list_t    outputs;
    char                   key[64];    /* Configuration key of the gain. */
    char                   label[192]; /* What the user sees. */
    char                   what[32];   /* What the source is of its device (FM, PCM...). */

    int                    inst;
    int                    sample_rate;
    int                    buffer_size;

    double                 req_rate;   /* Rate the card asked for, 0 for none. */
    int                    in_block;   /* get_buffer is running: a new rate waits for the block's end. */
    double                 tpos;       /* Where its running block starts on its class's timeline, in frames. */
    int                    tsplit;     /* After a CPU speed change, the samples of the running block before it (-1: none), */
    double                 tstep0;     /* which each take this many frames, */
    double                 tfix;       /* and what the sample being made at the change takes more than one at the new clock. */

    pc_timer_t             timer;
    uint64_t               latch;

    void                   (*get_buffer)(int32_t *buffer, uint16_t len, void *priv);
    void *                 priv;

    const device_t *       info;
    const device_t *       dev;        /* Device that created the source. */

    struct sound_source_t *prev;
    struct sound_source_t *next;
} sound_source_t;

/* Needed for recalculation on backend change. */
static sound_source_t *first_sound_source = NULL;
static sound_source_t *last_sound_source  = NULL;
static atomic_uint playback_routes = SOUND_PLAYBACK_ALL;
static sound_output_list_t playback_devices[SOUND_PLAYBACK_COUNT];

const sound_output_list_t *
sound_playback_get_outputs(int route)
{
    return (route >= 0 && route < SOUND_PLAYBACK_COUNT) ? &playback_devices[route] : NULL;
}

void
sound_playback_set_outputs(int route, const sound_output_list_t *outputs)
{
    if (route >= 0 && route < SOUND_PLAYBACK_COUNT && outputs)
        playback_devices[route] = *outputs;
}

unsigned
sound_playback_get_routes(void)
{
    return atomic_load_explicit(&playback_routes, memory_order_relaxed);
}

void
sound_playback_set_routes(unsigned routes)
{
    atomic_store_explicit(&playback_routes, routes & SOUND_PLAYBACK_ALL, memory_order_relaxed);
}

/* What the sources of a stream class have produced together, for automation.
   The class has a timeline of frames at its stream's rate, and each source's
   samples go on it by emulated time: a source that runs at another rate, or
   whose blocks end at other times, is still mixed with the others at the
   moment it was heard. A frame is handed out once every source has passed it. */
typedef struct sound_class_mix_t {
    double * acc;    /* Stereo frames of the timeline from emit on. */
    int16_t *out;
    int      cap;    /* Frames acc holds. */
    int      rate;
    double   period; /* Of a frame, in timer units. */
    int64_t  emit;   /* Timeline frame of acc[0]: all before it is handed out. */
} sound_class_mix_t;

static sound_class_mix_t class_mix[I_MAX] = { 0 };

static void
sound_source_clip(int16_t *out, const int32_t *in, int len)
{
    for (int c = 0; c < len; c++) {
        const int32_t v = in[c];
        out[c] = (int16_t) ((v > 32767) ? 32767 : ((v < -32768) ? -32768 : v));
    }
}

static void sound_source_identify(sound_source_t *src);

static sound_source_t *
sound_source_class_first(const int cls)
{
    for (sound_source_t *src = first_sound_source; src != NULL; src = src->next) {
        if (src->cls == cls)
            return src;
    }

    return NULL;
}

/* A frame of a class's timeline in timer units: what a source running at the
   stream's own rate takes per sample, so that such a source lands on the
   timeline one sample per frame, unchanged. */
static double
sound_class_period(const int rate)
{
    return (double) (uint64_t) ((double) TIMER_USEC * (1000000.0 / (double) rate));
}

static sound_class_mix_t *sound_class_mix_get(uint8_t stream);

/* Frames of its class's timeline per sample of a source. */
static double
sound_source_class_step(const sound_source_t *src)
{
    return (double) src->latch / sound_class_mix_get((uint8_t) (src->cls - 1))->period;
}

/* Frames that the first n samples of a source's running block take, each
   one since the last CPU speed change step frames. */
static inline double
sound_source_class_span_at(const sound_source_t *src, const double step, const int n)
{
    if ((src->tsplit < 0) || (n <= src->tsplit))
        return (double) n * ((src->tsplit < 0) ? step : src->tstep0);

    return ((double) src->tsplit * src->tstep0) + src->tfix + ((double) (n - src->tsplit) * step);
}

static double
sound_source_class_span(const sound_source_t *src, const int n)
{
    return sound_source_class_span_at(src, sound_source_class_step(src), n);
}

static sound_class_mix_t *
sound_class_mix_get(const uint8_t stream)
{
    sound_class_mix_t *mix  = &class_mix[stream];
    const int          rate = sound_stream_rate(stream);

    if ((mix->acc == NULL) || (mix->rate != rate)) {
        /* The sources keep their places, in frames at the new rate. */
        if ((mix->acc != NULL) && (mix->rate > 0)) {
            for (sound_source_t *s = first_sound_source; s != NULL; s = s->next) {
                if (s->cls == (stream + 1)) {
                    s->tpos = (s->tpos - (double) mix->emit) * (double) rate / (double) mix->rate;
                    s->tstep0 *= (double) rate / (double) mix->rate;
                    s->tfix *= (double) rate / (double) mix->rate;
                }
            }
        }

        free(mix->acc);
        free(mix->out);
        mix->rate   = rate;
        mix->period = sound_class_period(rate);
        mix->cap    = (rate / 50) * 8;
        mix->acc    = (double *) calloc(mix->cap * 2, sizeof(double));
        mix->out    = (int16_t *) calloc(mix->cap * 2, sizeof(int16_t));
        mix->emit   = 0;
    }

    return mix;
}

/* Hands out the first frames of the timeline, at most the frames acc holds. */
static void
sound_class_emit_part(const uint8_t stream, sound_class_mix_t *mix, const int frames)
{
    for (int c = 0; c < (frames * 2); c++) {
        const double v = mix->acc[c];

        mix->out[c] = (int16_t) ((v >= 32767.0) ? 32767 : ((v <= -32768.0) ? -32768 : lrint(v)));
    }

    automation_audio(stream, mix->out, frames * 2);

    memmove(mix->acc, mix->acc + (frames * 2), (mix->cap - frames) * 2 * sizeof(double));
    memset(mix->acc + ((mix->cap - frames) * 2), 0x00, frames * 2 * sizeof(double));
    mix->emit += frames;
}

static void
sound_class_emit(const uint8_t stream, sound_class_mix_t *mix, int64_t frames)
{
    while (frames > 0) {
        const int n = (frames > mix->cap) ? mix->cap : (int) frames;

        sound_class_emit_part(stream, mix, n);
        frames -= n;
    }
}

/* Makes room in acc for the timeline up to frame end (exclusive). acc grows
   to hold a block that spans more frames than it does (a source slowed down by
   a CPU clock divider); past ten seconds, the oldest frames are handed out as
   they are, without waiting for a source that far behind. */
static void
sound_class_reserve(const uint8_t stream, sound_class_mix_t *mix, const int64_t end)
{
    const int64_t need = end - mix->emit;
    const int     max  = mix->rate * 10;

    if ((need > mix->cap) && (mix->cap < max)) {
        const int cap = (need > max) ? max : (int) need;

        mix->acc = (double *) realloc(mix->acc, (size_t) cap * 2 * sizeof(double));
        mix->out = (int16_t *) realloc(mix->out, (size_t) cap * 2 * sizeof(int16_t));
        memset(mix->acc + ((size_t) mix->cap * 2), 0x00, (size_t) (cap - mix->cap) * 2 * sizeof(double));
        mix->cap = cap;
    }

    if (need > mix->cap)
        sound_class_emit(stream, mix, need - mix->cap);
}

/* A source's finished block, onto its class's timeline. Sample k covers
   [tpos + k * step, tpos + (k + 1) * step): each frame it overlaps gets it
   weighted by the overlap, which for a source at the stream's rate is the
   sample itself in one frame. */
static void
sound_source_class_tap(sound_source_t *src, const int frames)
{
    const uint8_t      stream = (uint8_t) (src->cls - 1);
    sound_class_mix_t *mix    = sound_class_mix_get(stream);
    const double       step   = sound_source_class_step(src);
    const double       base   = src->tpos;
    const double       end    = base + sound_source_class_span_at(src, step, frames);
    double             low;

    sound_class_reserve(stream, mix, (int64_t) ceil(end));

    for (int k = 0; k < frames; k++) {
        double       a = base + sound_source_class_span_at(src, step, k);
        const double b = base + sound_source_class_span_at(src, step, k + 1);
        const double l = (double) src->buf[k * 2];
        const double r = (double) src->buf[k * 2 + 1];
        int64_t      j;

        if (b <= (double) mix->emit)
            continue;
        if (a < (double) mix->emit)
            a = (double) mix->emit;

        j = (int64_t) floor(a);
        while (a < b) {
            const double e = ((double) (j + 1) < b) ? (double) (j + 1) : b;
            double      *d = &mix->acc[(j - mix->emit) * 2];

            d[0] += l * (e - a);
            d[1] += r * (e - a);
            a = e;
            j++;
        }
    }

    src->tpos = end;

    /* A block cut short before the sample being made at a speed change: that
       sample is the next block's first. */
    if ((src->tsplit >= 0) && (frames == src->tsplit)) {
        src->tsplit = 0;
        src->tstep0 = 0.0;
    } else {
        src->tsplit = -1;
        src->tfix   = 0.0;
    }

    low = end;
    for (const sound_source_t *s = first_sound_source; s != NULL; s = s->next) {
        if ((s->cls == src->cls) && (s->tpos < low))
            low = s->tpos;
    }

    if ((int64_t) floor(low) > mix->emit)
        sound_class_emit(stream, mix, (int64_t) floor(low) - mix->emit);
}

/* Timer units from a source's last sample to now. Its timer is due one period
   after that sample, or already overdue, if the CPU has run past it. It fires
   once the TSC reaches the whole cycle it is due in, so now can also be a
   fraction of a cycle short of it: the count is then less than one period, or
   below zero right after a sample, and the next one starts that much sooner. */
static double
sound_source_since_last(const sound_source_t *src)
{
    /* Modulo 2^64 cycles, as TIMER_LESS_THAN_VAL does: the TSC can wrap. */
    const int64_t cycles = (int64_t) ((uint64_t) tsc - src->timer.ts_integer);

    return ((double) cycles * 4294967296.0) - (double) src->timer.ts_frac + (double) src->latch;
}

/* Frames of its class's timeline from the start of a source's running block
   to now: its samples so far, and the part of the one being made. */
static double
sound_source_class_now(sound_source_t *src)
{
    const double period = sound_class_mix_get((uint8_t) (src->cls - 1))->period;
    double       frames = sound_source_class_span(src, src->pos);

    if (timer_is_enabled(&src->timer))
        frames += sound_source_since_last(src) / period;
    if (src->tsplit == src->pos)
        frames += src->tfix;

    return frames;
}

/* The CPU clock has changed, and with it the timer units: each source's
   period is worked out again, and the sample being made keeps the time it has
   left, at the new clock. What the running blocks have so far keeps the length
   it took at the old clock on the timelines. */
void
sound_source_speed_changed(void)
{
    for (sound_source_t *src = first_sound_source; src != NULL; src = src->next) {
        const double   rate    = (src->req_rate > 0.0) ? src->req_rate : (double) src->sample_rate;
        const uint64_t old     = src->latch;
        const uint64_t latch   = (rate > 0.0) ? (uint64_t) ((double) TIMER_USEC * (1000000.0 / rate)) : old;
        const int      running = timer_is_enabled(&src->timer);
        double         left    = 0.0; /* Timer units to the next sample, at the old clock; < 0 if overdue. */
        double         left_new = 0.0;

        if ((latch == old) || (old == 0))
            continue;

        if (running) {
            left     = (double) old - sound_source_since_last(src);
            left_new = (double) llrint(left * ((double) latch / (double) old));
            timer_advance_u64(&src->timer, (uint64_t) (int64_t) (left_new - left));
        }

        if (src->cls != 0) {
            const sound_class_mix_t *mix  = sound_class_mix_get((uint8_t) (src->cls - 1));
            const double             p_old = mix->period;
            const double             p_new = sound_class_period(mix->rate);
            /* The sample being made: the part before the change, as it went at
               the old clock, and the rest at the new one. */
            const double             made  = ((double) old - left) / p_old;
            const double             fix   = running ? (made + (left_new / p_new) - ((double) latch / p_new)) : 0.0;

            if (src->tsplit == src->pos)
                /* Still the sample being made at the last change. */
                src->tfix += fix;
            else {
                /* The samples before the change share what they took. */
                const double span = sound_source_class_span(src, src->pos);

                src->tstep0 = (src->pos > 0) ? (span / (double) src->pos) : 0.0;
                src->tsplit = src->pos;
                src->tfix   = fix;
            }
        }

        src->latch = latch;
    }

    for (int i = 0; i < I_MAX; i++) {
        if (class_mix[i].acc != NULL)
            class_mix[i].period = sound_class_period(class_mix[i].rate);
    }
}

/* Frames of a stream class's timeline up to now, as its first source counts
   them, that have not been handed out yet. */
int
sound_source_class_pending(const uint8_t stream)
{
    const sound_source_t    *src;
    const sound_class_mix_t *mix;
    double                   span;
    int64_t                  frames;

    if (stream >= I_MAX)
        return 0;

    src = sound_source_class_first(stream + 1);
    mix = &class_mix[stream];
    if ((src == NULL) || (mix->acc == NULL))
        return 0;

    /* First, as it can move the timeline. */
    span   = sound_source_class_span(src, src->pos);
    frames = (int64_t) floor(src->tpos + span) - mix->emit;
    return (frames < 0) ? 0 : ((frames > INT32_MAX) ? INT32_MAX : (int) frames);
}

/* See sound_poll_offset_delay(): the phase of the main stream's sources. */
uint64_t
sound_source_offset_delay(pc_timer_t *timer, uint64_t latch)
{
    return sound_source_phase_delay(sound_source_class_first(I_NORMAL + 1), timer, latch);
}

/* The same against one source, for a card timer running at that source's
   rate: halfway between two of its samples. */
uint64_t
sound_source_phase_delay(void *priv, pc_timer_t *timer, uint64_t latch)
{
    const sound_source_t *ref = (sound_source_t *) priv;
    int64_t               period;
    int64_t               diff;

    if ((ref == NULL) || !ref->latch || !timer_is_enabled((pc_timer_t *) &ref->timer))
        return latch;

    period = (int64_t) ref->latch;

    diff = (int64_t) ((ref->timer.ts_integer - timer->ts_integer) << 32) +
           (int64_t) ref->timer.ts_frac - (int64_t) timer->ts_frac;
    diff = (diff + (period / 2)) % period;
    if (diff < 0)
        diff += period;
    if (diff < (period / 2))
        diff += period;

    return (uint64_t) diff;
}

int
sound_source_get_pos(void *priv)
{
    const sound_source_t *src = (sound_source_t *) priv;

    return src->pos;
}

static void
sound_source_give_buffer(const sound_source_t *src, const void *buf, const int frames)
{
    if ((src->src != NULL) && (runctl_mode() != RUN_MODE_FAST))
        sound_backend_give_buffer(src->src, buf, frames * 2, src->gain);
}

static void
sound_source_dealloc_buffers(sound_source_t *src)
{
    if (src->buf16 != NULL) {
        free(src->buf16);
        src->buf16 = NULL;
    }

    if (src->buf != NULL) {
        free(src->buf);
        src->buf = NULL;
    }

    src->pos = 0;
}

static void
sound_source_alloc_buffers(sound_source_t *src)
{
    src->buf = (int32_t *) calloc(sizeof(int32_t), 2 * src->buffer_size);
    src->buf16 = (int16_t *) calloc(sizeof(int16_t), 2 * src->buffer_size);
}

static void
sound_source_do_close(sound_source_t *src)
{
    timer_disable(&src->timer);

    sound_backend_close_source(src->src);

    src->src = NULL;
}

static void
sound_source_do_init(sound_source_t *src)
{
    src->src = sound_backend_init_source_for(src->sample_rate, src->buffer_size * 2,
                                             src->playback_route, &src->outputs);
}

void
sound_source_set_sample_rate(void *priv)
{
    sound_source_t *src = (sound_source_t *) priv;
    /* The running block is dropped: its time is silence, and the first new
       sample starts now. */
    const double    now = (src->cls != 0) ? (src->tpos + sound_source_class_now(src)) : 0.0;

    sound_source_do_close(src);
    sound_source_dealloc_buffers(src);

    src->buffer_size    = src->sample_rate / 50;
    src->latch          = (uint64_t) ((double) TIMER_USEC * (1000000.0 / (double) src->sample_rate));

    sound_source_alloc_buffers(src);
    sound_source_do_init(src);

    timer_set_delay_u64(&src->timer, src->latch);
    src->tsplit = -1;
    src->tfix   = 0.0;
    src->tpos   = now;
}

static void sound_source_switch_rate(sound_source_t *src);

/* A card tells which rate its output is generated at. A new rate is taken at
   once, so that none of the sound at that rate goes into a block at the old
   one, which could only carry it crudely (each sample held or dropped, without
   filtering): what the running block has so far is handed out as a shorter
   block first. A card that asks from its get_buffer gets the new rate from the
   next block on. The exact period of the same rate is followed at the next
   block. */
void
sound_source_set_rate(void *priv, const double rate)
{
    sound_source_t *src = (sound_source_t *) priv;
    double          r   = rate;

    if (src == NULL)
        return;

    if ((r <= 0.0) || (r > (double) sound_sample_rate))
        r = (double) sound_sample_rate;
    else if (r < (double) SOUND_MIN_RATE)
        r = (double) SOUND_MIN_RATE;

    src->req_rate = r;

    if (!src->in_block && ((int) (r + 0.5) != src->sample_rate))
        sound_source_switch_rate(src);
}

/* For cards that only know their clock. */
void
sound_source_set_rate_by_clock(const int *clock, const double rate)
{
    if (clock == NULL)
        return;

    for (sound_source_t *src = first_sound_source; src != NULL; src = src->next) {
        if (&src->pos == clock) {
            sound_source_set_rate(src, rate);
            return;
        }
    }
}

int
sound_source_get_rate(void *priv)
{
    const sound_source_t *src = (sound_source_t *) priv;

    return (src != NULL) ? src->sample_rate : sound_sample_rate;
}

/* At a block boundary. */
static void
sound_source_apply_rate(sound_source_t *src)
{
    const int rate = (int) (src->req_rate + 0.5);

    if (rate <= 0)
        return;

    if (rate == src->sample_rate) {
        /* Same host rate: only follow the exact period, to stay in step with the card. */
        const uint64_t latch = (uint64_t) ((double) TIMER_USEC * (1000000.0 / src->req_rate));

        /* The next sample is due one old period on: it takes the difference
           more on the timeline. */
        if ((src->cls != 0) && (latch != src->latch)) {
            src->tsplit = 0;
            src->tstep0 = 0.0;
            src->tfix   = ((double) src->latch - (double) latch) / sound_class_mix_get((uint8_t) (src->cls - 1))->period;
        }

        src->latch = latch;
        return;
    }

    sound_source_switch_rate(src);
}

/* The gain of a source in dB, as a factor. */
static double
sound_source_gain_factor(const int gain)
{
    return pow(10.0, (double) gain / 20.0);
}

static void
sound_source_block(sound_source_t *src, const int frames, const int coasting)
{
    memset(src->buf, 0x00, frames * 2 * sizeof(int32_t));

    if (src->get_buffer != NULL) {
        src->in_block = 1;
        src->get_buffer(src->buf, frames, src->priv);
        src->in_block = 0;
    }

    if (!coasting && (src->cls != 0) && (frames > 0))
        sound_source_class_tap(src, frames);

#ifdef QT_RECORDING
    if (!coasting)
        recording_audio(src, src->playback_route, src->key, src->buf, frames, src->sample_rate, src->gain, 1,
                        !src->muted && (sound_playback_get_routes() & (1u << src->playback_route)));
#endif
    if (src->muted || !(sound_playback_get_routes() & (1u << src->playback_route))) {
        memset(src->buf16, 0, frames * 2 * sizeof(*src->buf16));
        sound_source_give_buffer(src, src->buf16, frames);
        return;
    }

    if (!src->gain) {
        sound_source_clip(src->buf16, src->buf, frames * 2);
        sound_source_give_buffer(src, src->buf16, frames);
        return;
    }

    const double factor = sound_source_gain_factor(src->gain);

    for (uint32_t c = 0; c < (uint32_t) (frames * 2); c++) {
        double v = (double) src->buf[c] * factor;
        if (v > 32767.0)
            v = 32767.0;
        if (v < -32768.0)
            v = -32768.0;

        src->buf16[c] = (int16_t) v;
    }

    sound_source_give_buffer(src, src->buf16, frames);
}

#ifdef PHYSICAL_STORAGE
int
sound_coast_tick(void)
{
    if (!storage_physics_coasting()) return 0;
    for (sound_source_t *src = first_sound_source; src; src = src->next) {
        if (src->get_buffer != storage_physics_mix) continue;
        sound_source_block(src, src->buffer_size, 1);
        return 1;
    }
    return 0;
}
#endif

/* Takes the requested rate now. What the running block holds so far, all at
   the old rate, is handed out first, as a shorter block. */
static void
sound_source_switch_rate(sound_source_t *src)
{
    void *       old;
    /* The first sample at the new rate is one new period from now: the time
       since the last one at the old rate is in neither. */
    const double now = (src->cls != 0) ? (src->tpos + sound_source_class_now(src)) : 0.0;

    if (src->pos > 0)
        sound_source_block(src, src->pos, 0);

    old      = src->src;
    src->src = NULL;

    sound_source_dealloc_buffers(src);

    src->sample_rate = (int) (src->req_rate + 0.5);
    src->buffer_size = src->sample_rate / 50;
    src->latch       = (uint64_t) ((double) TIMER_USEC * (1000000.0 / src->req_rate));

    sound_source_alloc_buffers(src);

    /* The old stream still has its last blocks queued: the new one takes over
       where they end instead of dropping them. */
    src->src = sound_backend_replace_source_for(old, src->sample_rate, src->buffer_size * 2,
                                                src->playback_route, &src->outputs);

    /* The next sample at the new rate is one new period away. */
    if (timer_is_enabled(&src->timer)) {
        timer_set_delay_u64(&src->timer, src->latch);
        src->tsplit = -1;
        src->tfix   = 0.0;
        src->tpos   = now;
    }
}

void
sound_source_poll(void *priv)
{
    sound_source_t *src = (sound_source_t *) priv;

    timer_advance_u64(&src->timer, src->latch);

    src->pos++;

    if (src->pos == src->buffer_size) {
        sound_source_block(src, src->buffer_size, 0);

        src->pos = 0;

        if (src->req_rate != 0.0)
            sound_source_apply_rate(src);
    }
}

void
sound_source_close_all(void)
{
    sound_source_t *src = first_sound_source;

    /* The timer and the position keep running, so that whoever reads the
       position is not disturbed by a backend change. */
    while (src != NULL) {
        void *old = src->src;

        src->src = NULL;
        sound_backend_close_source(old);

        src = src->next;
    }
}

void
sound_source_reopen_all(void)
{
    sound_source_t *src = first_sound_source;

    while (src != NULL) {
        if (src->src == NULL)
            sound_source_do_init(src);

        src = src->next;
    }
}

const char *
sound_source_get_name(void *priv)
{
    const sound_source_t *src = (sound_source_t *) priv;

    return src->name;
}

void
sound_source_set_name(void *priv, const char *name)
{
    sound_source_t *src = (sound_source_t *) priv;

    src->name = name;
}

const device_t *
sound_source_get_device(void *priv)
{
    const sound_source_t *src = (sound_source_t *) priv;

    return src->info;
}

static void
sound_source_close(void *priv)
{
    sound_source_t *src = (sound_source_t *) priv;

    sound_source_do_close(src);

    if (src->prev != NULL)
        src->prev->next    = src->next;

    if (src->next != NULL)
        src->next->prev    = src->prev;

    if (first_sound_source == src)
        first_sound_source = src->next;

    if (last_sound_source == src)
        last_sound_source  = src->prev;

    sound_source_dealloc_buffers(src);

    free(src);
}

static void *
sound_source_init(const device_t *info)
{
    sound_source_t *src     = (sound_source_t *) calloc(1, sizeof(sound_source_t));

    src->sample_rate        = info->local;
    src->tsplit             = -1;
    src->buffer_size        = src->sample_rate / 50;
    src->latch              = (uint64_t) ((double) TIMER_USEC * (1000000.0 / (double) src->sample_rate));

    timer_add(&src->timer, sound_source_poll, src, 1);

    sound_source_alloc_buffers(src);

    src->info               = info;

    if (first_sound_source == NULL)
        first_sound_source = src;

    src->prev               = last_sound_source;

    if (last_sound_source != NULL)
        last_sound_source->next = src;

    last_sound_source       = src;

    sound_source_identify(src);
    sound_source_do_init(src);

    return src;
}

/* A source owned by a sound card: it has its own clock, which the card (and the
   FM chip drivers) read through sound_source_get_pos_ptr(), and its own timer,
   which calls get_buffer once per block. */
static void
sound_source_link(sound_source_t *src)
{
    if (first_sound_source == NULL)
        first_sound_source = src;

    src->prev = last_sound_source;

    if (last_sound_source != NULL)
        last_sound_source->next = src;

    last_sound_source = src;
}

static void *sound_source_add_unmerged(int sample_rate, int frames,
                                       void (*get_buffer)(int32_t *buffer, uint16_t len, void *priv),
                                       void *priv);

/* Names the source after the device that creates it and loads its gain. */
static void
sound_source_identify(sound_source_t *src)
{
    int ordinal = 0;
    const device_context_t *owner = device_context_get_owner();
    const int slot = owner->instance - 1;
    src->playback_route = SOUND_PLAYBACK_OTHER;
#ifdef PHYSICAL_STORAGE
    /* Both sample players are disabled in this build. Reuse the disk
       destination for the engine's single chassis mix. */
    if (src->get_buffer == storage_physics_mix)
        src->playback_route = SOUND_PLAYBACK_HDD;
    else
#endif
    if (owner->dev == &speaker_device || owner->dev == &speaker_pc98_device)
        src->playback_route = SOUND_PLAYBACK_SPEAKER;
    else if (owner->dev && slot >= 0 && slot < SOUND_CARD_MAX &&
             sound_card_current[slot] > SOUND_INTERNAL && sound_card_getdevice(sound_card_current[slot]) == owner->dev)
        src->playback_route = slot;
    else if (owner->dev && owner->instance == 0 && sound_card_current[0] == SOUND_INTERNAL &&
             machine_get_snd_device(machine) == owner->dev)
        src->playback_route = 0;

    src->dev  = device_get_current();
    src->inst = (src->dev != NULL) ? device_get_instance() : 0;

    for (const sound_source_t *o = first_sound_source; o != NULL; o = o->next) {
        if ((o != src) && (o->dev == src->dev) && (o->inst == src->inst))
            ordinal++;
    }

    if (src->dev != NULL) {
        char name[128] = { 0 };

        device_get_name(src->dev, 0, name);
        snprintf(src->key, sizeof(src->key), "%s_%i_%i",
                 device_get_internal_name(src->dev), src->inst, ordinal);
        snprintf(src->label, sizeof(src->label), "%s #%i", name, ordinal + 1);
    } else {
        snprintf(src->key, sizeof(src->key), "source_%i", ordinal);
        snprintf(src->label, sizeof(src->label), "Source #%i", ordinal + 1);
    }

    src->gain  = config_get_int("Sound gains", src->key, 0);
    src->muted = config_get_int("Sound source muted", src->key, 0) != 0;
    sound_outputs_load(ini_find_section(config_get_ini(), "Sound source devices"), src->key, &src->outputs, 1);
}

void *
sound_source_add(const int sample_rate, const int frames,
                 void (*get_buffer)(int32_t *buffer, uint16_t len, void *priv), void *priv)
{
    return sound_source_add_unmerged(sample_rate, frames, get_buffer, priv);
}

static void *
sound_source_add_unmerged(const int sample_rate, const int frames,
                          void (*get_buffer)(int32_t *buffer, uint16_t len, void *priv), void *priv)
{
    sound_source_t *src = (sound_source_t *) calloc(1, sizeof(sound_source_t));

    if (src == NULL)
        return NULL;

    src->sample_rate = sample_rate;
    src->buffer_size = frames;
    src->tsplit      = -1;
    src->latch       = (uint64_t) ((double) TIMER_USEC * (1000000.0 / (double) sample_rate));
    src->get_buffer  = get_buffer;
    src->priv        = priv;

    sound_source_alloc_buffers(src);
    sound_source_link(src);
    sound_source_identify(src);
    sound_source_do_init(src);

    timer_add(&src->timer, sound_source_poll, src, 1);

    return src;
}

void *
sound_source_add_stream(const uint8_t stream,
                        void (*get_buffer)(int32_t *buffer, uint16_t len, void *priv), void *priv)
{
    sound_source_t *peer = sound_source_class_first(stream + 1);
    sound_source_t *src  = NULL;

    switch (stream) {
        case I_NORMAL:
            src = (sound_source_t *) sound_source_add_unmerged(sound_sample_rate, sound_sample_rate / 50, get_buffer, priv);
            break;
        case I_MUSIC:
            src = (sound_source_t *) sound_source_add_unmerged(MUSIC_FREQ, MUSICBUFLEN, get_buffer, priv);
            break;
        case I_YM2151:
            src = (sound_source_t *) sound_source_add_unmerged(YM2151_FREQ, YM2151BUFLEN, get_buffer, priv);
            break;
        case I_WT:
            src = (sound_source_t *) sound_source_add_unmerged(WT_FREQ, WTBUFLEN, get_buffer, priv);
            break;
        default:
            break;
    }

    if (src != NULL) {
        src->cls = stream + 1;

        /* Join the phase of the class, so that its blocks complete together.
           Its next sample is due with the peer's, which places it on the
           timeline. */
        if ((peer != NULL) && (peer != src) && timer_is_enabled(&peer->timer)) {
            /* Due with the peer's next sample, or now if that is overdue. */
            const double next = sound_source_class_span(peer, peer->pos + 1);
            const double now  = sound_source_class_now(peer);

            src->pos  = (int) (((int64_t) peer->pos * src->buffer_size) / peer->buffer_size);
            timer_set_delay_u64(&src->timer, timer_get_remaining_u64(&peer->timer));
            src->tpos = peer->tpos + ((now > next) ? now : next) - ((double) (src->pos + 1) * sound_source_class_step(src));
        } else if ((peer != NULL) && (peer != src)) {
            const double now = sound_source_class_now(peer);

            src->tpos = peer->tpos + now;
        } else {
            /* The first of its class: what the last ones left is gone. */
            sound_class_mix_t *mix = sound_class_mix_get(stream);

            memset(mix->acc, 0x00, mix->cap * 2 * sizeof(double));
            src->tpos = (double) mix->emit;
        }
    }

    return src;
}

const int *
sound_source_get_pos_ptr(void *priv)
{
    const sound_source_t *src = (sound_source_t *) priv;

    return (src == NULL) ? NULL : &src->pos;
}

/* How far into the current sample period the source's clock is, from 0
   (the position has just advanced) to 1, for a card that needs sub-sample
   timing, such as a one-bit output toggled faster than the sample rate. */
double
sound_source_get_phase(void *priv)
{
    sound_source_t *src = (sound_source_t *) priv;
    double          phase;

    if ((src == NULL) || !src->latch || !timer_is_enabled(&src->timer))
        return 0.0;

    /* In a timer callback, take the time the event was due: the CPU may
       have run on past it before timers were processed. */
    {
        const int128_t rem = (int128_t) ((((uint128_t) src->timer.ts_integer << 32) | src->timer.ts_frac) -
                                         timer_get_now_u64());

        phase = 1.0 - ((double) ((rem > 0) ? rem : 0) / (double) src->latch);
    }
    if (phase < 0.0)
        phase = 0.0;
    else if (phase > 1.0)
        phase = 1.0;

    return phase;
}

/* Safe to call on a source that has already been removed. */
void
sound_source_remove(void *priv)
{
    for (sound_source_t *src = first_sound_source; src != NULL; src = src->next) {
        if (src == (sound_source_t *) priv) {
            sound_source_close(src);
            return;
        }
    }
}

/* For when the cards are gone: whatever they have left behind. */
void
sound_source_remove_all(void)
{
    while (first_sound_source != NULL)
        sound_source_remove(first_sound_source);
}

const device_t sound_source_device = {
    .name          = "Sound source",
    .internal_name = "sound_source",
    .flags         = 0,
    .local         = 0,
    .init          = sound_source_init,
    .close         = sound_source_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

/* Per-source gain, for the sound gain dialog. The sources of the cards come
   first, the streams that are fed directly (CD, floppy, hard disk, MIDI) last. */
static sound_source_t *
sound_source_nth(int n)
{
    for (sound_source_t *src = first_sound_source; src != NULL; src = src->next) {
        if (n-- == 0)
            return src;
    }

    return NULL;
}

static int
sound_source_card_count(void)
{
    int n = 0;

    for (const sound_source_t *src = first_sound_source; src != NULL; src = src->next)
        n++;

    return n;
}

int
sound_source_get_card_count(void)
{
    return sound_source_card_count();
}

int
sound_source_get_count(void)
{
    return sound_source_card_count() + sound_stream_extra_count();
}

/* The part of a device a source is, by what it is when the card did not say. */
static const char *
sound_source_class_what(const sound_source_t *src)
{
    switch (src->cls - 1) {
        case I_MUSIC:
        case I_YM2151:
            return "FM";
        case I_WT:
            return "Wavetable";
        default:
            return NULL;
    }
}

static void
sound_source_relabel(sound_source_t *src)
{
    const char *what = (src->what[0] != '\0') ? src->what : NULL;
    char        name[128] = { 0 };
    int         others    = 0;

    if (src->dev == NULL)
        return;

    for (const sound_source_t *o = first_sound_source; o != NULL; o = o->next) {
        if ((o != src) && (o->dev == src->dev) && (o->inst == src->inst))
            others++;
    }

    /* A device with a single source needs no telling apart. */
    if (others == 0)
        return;

    if (what == NULL)
        what = sound_source_class_what(src);

    if (what == NULL)
        return;

    device_get_name(src->dev, 0, name);
    if (src->inst > 0)
        snprintf(src->label, sizeof(src->label), "%s #%i - %s", name, src->inst + 1, what);
    else
        snprintf(src->label, sizeof(src->label), "%s - %s", name, what);
}

/* Says what part of its device a source is: "FM", "PCM"... */
void
sound_source_set_label(void *priv, const char *what)
{
    sound_source_t *src = (sound_source_t *) priv;

    if ((src == NULL) || (what == NULL))
        return;

    snprintf(src->what, sizeof(src->what), "%s", what);
}

const char *
sound_source_get_label(const int n)
{
    sound_source_t *src = (sound_source_t *) sound_source_nth(n);

    if (src == NULL)
        return sound_stream_extra_label(n - sound_source_card_count());

    sound_source_relabel(src);

    return src->label;
}

const char *
sound_source_get_key(const int n)
{
    const sound_source_t *src = sound_source_nth(n);

    return (src != NULL) ? src->key : "";
}

const char *
sound_source_get_what(const int n)
{
    const sound_source_t *src = sound_source_nth(n);

    if (src == NULL)
        return "";
    if (src->what[0] != '\0')
        return src->what;
    const char *cls = sound_source_class_what(src);
    return cls ? cls : "Output";
}

int
sound_source_get_playback_route(const int n)
{
    const sound_source_t *src = sound_source_nth(n);

    return (src != NULL) ? src->playback_route : -1;
}

int
sound_source_get_muted(const int n)
{
    const sound_source_t *src = sound_source_nth(n);

    return (src != NULL) ? src->muted : 0;
}

void
sound_source_set_muted(const int n, const int muted)
{
    sound_source_t *src = sound_source_nth(n);

    if (src != NULL)
        src->muted = muted ? 1 : 0;
}

const sound_output_list_t *
sound_source_get_outputs(const int n)
{
    const sound_source_t *src = sound_source_nth(n);
    return src ? &src->outputs : NULL;
}

void
sound_source_set_outputs(const int n, const sound_output_list_t *outputs)
{
    sound_source_t *src = sound_source_nth(n);
    if (src && outputs)
        src->outputs = *outputs;
}

int
sound_source_get_gain(const int n)
{
    const sound_source_t *src = sound_source_nth(n);

    return (src != NULL) ? src->gain : sound_stream_extra_get_gain(n - sound_source_card_count());
}

void
sound_source_set_gain(const int n, const int gain)
{
    sound_source_t *src = sound_source_nth(n);

    if (src != NULL)
        src->gain = gain;
    else
        sound_stream_extra_set_gain(n - sound_source_card_count(), gain);
}

/* Puts the gains into the configuration. */
void
sound_source_save_gains(void)
{
    for (const sound_source_t *src = first_sound_source; src != NULL; src = src->next) {
        if (src->gain != 0)
            config_set_int("Sound gains", (char *) src->key, src->gain);
        else
            config_delete_var("Sound gains", (char *) src->key);
    }

    sound_stream_extra_save_gains();
}

void
sound_source_save_routes(void)
{
    ini_section_t devices = ini_find_section(config_get_ini(), "Sound source devices");
    for (const sound_source_t *src = first_sound_source; src != NULL; src = src->next) {
        if (src->muted)
            config_set_int("Sound source muted", (char *) src->key, 1);
        else
            config_delete_var("Sound source muted", (char *) src->key);
        if (!devices && src->outputs.count)
            devices = ini_find_or_create_section(config_get_ini(), "Sound source devices");
        if (devices)
            sound_outputs_save(devices, src->key, &src->outputs, 1);
    }
}
