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
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/runctl.h>
#include <86box/device.h>
#include <86box/sound.h>
#include <86box/timer.h>
#include <86box/automation.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/plat_unused.h>
#include <stdio.h>
#include <math.h>

typedef struct sound_source_t {
    const char *           name;

    void *                 src;
    int32_t *              buf;

    int16_t *              buf16;

    int                    cls;        /* Stream class + 1, 0 for none. */
    int                    pos;
    int                    gain;       /* Per-source gain in dB. */
    char                   key[64];    /* Configuration key of the gain. */
    char                   label[192]; /* What the user sees. */
    char                   what[32];   /* What the source is of its device (FM, PCM...). */

    int                    inst;
    int                    sample_rate;
    int                    buffer_size; /* Frames of a block: the rate's share of the block period, rounded up. */
    int                    capacity;    /* Frames the buffers hold. */

    double                 req_rate;   /* Rate the card asked for, 0 for none. */
    int                    in_block;   /* get_buffer is running: a new rate waits for the block's end. */
    int                    clamped;    /* The card asked for a rate out of range. */

    /* A card that produces its samples on its own clock moves the position
       itself (sound_source_tick_by_clock()); the source's timer only stands
       in while the card is not producing any. */
    int                    ticked;
    uint128_t              last_tick;

    /* What the source has produced since the last block period, for the
       automation tap, in runs of the same rate. */
    int32_t *              tap;
    int                    tap_frames;
    int                    tap_size;
    struct {
        int                frames;
        int                rate;
    }                      tap_run[4];
    int                    tap_runs;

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

/* Every source hands out its block at the same instants, one block period
   apart, whatever its rate. */
#define SOUND_BLOCKS_PER_SEC 50

static pc_timer_t block_timer;
static uint128_t  block_start; /* When the current block period began. */

/* What the sources of a stream class have produced together in a block
   period, for automation. */
typedef struct sound_class_mix_t {
    int32_t *buf;
    int16_t *out;
    int      size;    /* Frames buf and out hold. */
    uint64_t periods; /* Block periods mixed so far. */
} sound_class_mix_t;

static sound_class_mix_t class_mix[I_MAX] = { 0 };

static void sound_source_identify(sound_source_t *src);
static void sound_source_link(sound_source_t *src);

static int
sound_source_class_count(const int cls)
{
    int count = 0;

    for (const sound_source_t *src = first_sound_source; src != NULL; src = src->next)
        count += (src->cls == cls);

    return count;
}

static sound_source_t *
sound_source_class_first(const int cls)
{
    for (sound_source_t *src = first_sound_source; src != NULL; src = src->next) {
        if (src->cls == cls)
            return src;
    }

    return NULL;
}

/* The rate a stream class is presented at to automation: the main stream is
   always presented at the default host rate, no matter which rate its sources
   currently run at. */
static int
sound_source_class_rate(const uint8_t stream)
{
    return (stream == I_NORMAL) ? sound_sample_rate : (int) src_freqs[stream];
}

/* Keeps what a source has produced in this block period, short blocks from
   rate changes included. */
static void
sound_source_tap_add(sound_source_t *src, const int frames)
{
    if ((src->tap_frames + frames) > src->tap_size) {
        int32_t *tap = (int32_t *) realloc(src->tap, (size_t) (src->tap_frames + frames) * 2 * sizeof(int32_t));

        if (tap == NULL)
            return;

        src->tap      = tap;
        src->tap_size = src->tap_frames + frames;
    }

    memcpy(&src->tap[src->tap_frames * 2], src->buf, (size_t) frames * 2 * sizeof(int32_t));
    src->tap_frames += frames;

    /* A new rate starts a new run; past the last run, the rest is counted
       to it. */
    if ((src->tap_runs == 0) || ((src->tap_run[src->tap_runs - 1].rate != src->sample_rate) && (src->tap_runs < (int) (sizeof(src->tap_run) / sizeof(src->tap_run[0]))))) {
        src->tap_run[src->tap_runs].frames = 0;
        src->tap_run[src->tap_runs].rate   = src->sample_rate;
        src->tap_runs++;
    }

    src->tap_run[src->tap_runs - 1].frames += frames;
}

/* The frame of what the source has produced in this block period that lies
   at the given share of it, each run at its own rate. */
static int
sound_source_tap_frame(const sound_source_t *src, const int c, const int frames)
{
    double total = 0.0;
    double t;
    int    first = 0;
    int    r     = 0;

    /* One rate: plain nearest frame. */
    if (src->tap_runs == 1)
        return (int) (((int64_t) c * src->tap_frames) / frames);

    for (int i = 0; i < src->tap_runs; i++)
        total += (double) src->tap_run[i].frames / (double) src->tap_run[i].rate;

    t = ((double) c * total) / (double) frames;

    while ((r < (src->tap_runs - 1)) && (t >= ((double) src->tap_run[r].frames / (double) src->tap_run[r].rate))) {
        t -= (double) src->tap_run[r].frames / (double) src->tap_run[r].rate;
        first += src->tap_run[r].frames;
        r++;
    }

    {
        int ind = (int) (t * (double) src->tap_run[r].rate);

        if (ind >= src->tap_run[r].frames)
            ind = src->tap_run[r].frames - 1;

        return first + ind;
    }
}

/* The block period is over: what the sources of each stream class have
   produced in it, mixed at the class's rate. */
static void
sound_source_class_taps(void)
{
    for (uint8_t stream = 0; stream < I_MAX; stream++) {
        sound_class_mix_t *mix  = &class_mix[stream];
        const uint64_t     rate = (uint64_t) sound_source_class_rate(stream);
        int                frames;

        if (sound_source_class_count(stream + 1) == 0) {
            mix->periods = 0;
            continue;
        }

        /* Whole frames, but exactly the rate over time. */
        frames = (int) ((((mix->periods + 1) * rate) / SOUND_BLOCKS_PER_SEC) - ((mix->periods * rate) / SOUND_BLOCKS_PER_SEC));
        mix->periods++;

        if (frames > mix->size) {
            free(mix->buf);
            free(mix->out);
            mix->buf  = (int32_t *) calloc((size_t) frames * 2, sizeof(int32_t));
            mix->out  = (int16_t *) calloc((size_t) frames * 2, sizeof(int16_t));
            mix->size = (mix->buf != NULL) && (mix->out != NULL) ? frames : 0;
        }
        if (mix->size == 0)
            continue;

        memset(mix->buf, 0x00, (size_t) frames * 2 * sizeof(int32_t));

        for (sound_source_t *src = first_sound_source; src != NULL; src = src->next) {
            if ((src->cls != (stream + 1)) || (src->tap_frames == 0))
                continue;

            if ((src->tap_runs == 1) && (src->tap_frames == frames)) {
                /* At the class's rate: frame for frame. */
                for (int c = 0; c < (frames * 2); c++)
                    mix->buf[c] += src->tap[c];
            } else {
                for (int c = 0; c < frames; c++) {
                    const int ind = sound_source_tap_frame(src, c, frames);

                    mix->buf[c * 2]     += src->tap[ind * 2];
                    mix->buf[c * 2 + 1] += src->tap[ind * 2 + 1];
                }
            }

            src->tap_frames = 0;
            src->tap_runs   = 0;
        }

        for (int c = 0; c < (frames * 2); c++) {
            const int32_t v = mix->buf[c];

            mix->out[c] = (int16_t) ((v > 32767) ? 32767 : ((v < -32768) ? -32768 : v));
        }

        automation_audio(stream, mix->out, frames * 2);
    }
}

static uint64_t
sound_source_block_latch(void)
{
    return TIMER_USEC * (1000000ULL / SOUND_BLOCKS_PER_SEC);
}

/* Frames of a stream class that lie in the past of the current block period. */
int
sound_source_class_pending(const uint8_t stream)
{
    double elapsed;

    if ((sound_source_class_first(stream + 1) == NULL) || !timer_is_enabled(&block_timer))
        return 0;

    /* Timers due within the same cycle may run in either order: one may still
       see a time a little before the block period began. */
    elapsed = (double) (int128_t) (timer_get_now_u64() - block_start) / (double) sound_source_block_latch();
    if (elapsed < 0.0)
        elapsed = 0.0;

    return (int) ((elapsed * (double) sound_source_class_rate(stream)) / (double) SOUND_BLOCKS_PER_SEC);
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

/* The block of the source's rate: its share of the block period, rounded up,
   as a block period holds one frame more or less than the exact share
   depending on where the samples fall. */
static void
sound_source_size(sound_source_t *src)
{
    src->buffer_size = (src->sample_rate + (SOUND_BLOCKS_PER_SEC - 1)) / SOUND_BLOCKS_PER_SEC;
    src->capacity    = src->buffer_size + SOUND_BLOCK_SLACK;
}

static void
sound_source_alloc_buffers(sound_source_t *src)
{
    sound_source_size(src);

    src->buf   = (int32_t *) calloc(sizeof(int32_t), 2 * src->capacity);
    src->buf16 = (int16_t *) calloc(sizeof(int16_t), 2 * src->capacity);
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
    src->src = sound_backend_init_source(src->sample_rate, src->buffer_size * 2);
}

void
sound_source_set_sample_rate(void *priv)
{
    sound_source_t *src = (sound_source_t *) priv;

    sound_source_do_close(src);
    sound_source_dealloc_buffers(src);

    src->latch          = (uint64_t) ((double) TIMER_USEC * (1000000.0 / (double) src->sample_rate));

    sound_source_alloc_buffers(src);
    sound_source_do_init(src);

    timer_set_delay_u64(&src->timer, src->latch);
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

    /* Out of range, the card's clock no longer matches the source's: the
       source's timer then takes the card's samples as on any other card. */
    src->clamped = (r <= 0.0) || (r > (double) sound_sample_rate) || (r < (double) SOUND_MIN_RATE);

    if ((r <= 0.0) || (r > (double) sound_sample_rate))
        r = (double) sound_sample_rate;
    else if (r < (double) SOUND_MIN_RATE)
        r = (double) SOUND_MIN_RATE;

    src->req_rate = r;

    if (!src->in_block && ((int) (r + 0.5) != src->sample_rate))
        sound_source_switch_rate(src);
}

static sound_source_t *
sound_source_by_clock(const int *clock)
{
    if (clock == NULL)
        return NULL;

    for (sound_source_t *src = first_sound_source; src != NULL; src = src->next) {
        if (&src->pos == clock)
            return src;
    }

    return NULL;
}

/* For cards that only know their clock. */
void
sound_source_set_rate_by_clock(const int *clock, const double rate)
{
    sound_source_t *src = sound_source_by_clock(clock);

    if (src != NULL)
        sound_source_set_rate(src, rate);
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
        src->latch = (uint64_t) ((double) TIMER_USEC * (1000000.0 / src->req_rate));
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
sound_source_block(sound_source_t *src, const int frames)
{
    memset(src->buf, 0x00, frames * 2 * sizeof(int32_t));

    if (src->get_buffer != NULL) {
        src->in_block = 1;
        src->get_buffer(src->buf, frames, src->priv);
        src->in_block = 0;
    }

    if (src->cls != 0)
        sound_source_tap_add(src, frames);

    const int    gained = (src->gain != 0);
    const double factor = gained ? sound_source_gain_factor(src->gain) : 1.0;

    for (uint32_t c = 0; c < (uint32_t) (frames * 2); c++) {
        double v = (double) src->buf[c];

        if (gained)
            v *= factor;
        if (v > 32767.0)
            v = 32767.0;
        if (v < -32768.0)
            v = -32768.0;

        src->buf16[c] = (int16_t) v;
    }

    sound_source_give_buffer(src, src->buf16, frames);
}

/* Takes the requested rate now. What the running block holds so far, all at
   the old rate, is handed out first, as a shorter block. */
static void
sound_source_switch_rate(sound_source_t *src)
{
    void *old;

    if (src->pos > 0)
        sound_source_block(src, src->pos);

    old      = src->src;
    src->src = NULL;

    sound_source_dealloc_buffers(src);

    src->sample_rate = (int) (src->req_rate + 0.5);
    src->latch       = (uint64_t) ((double) TIMER_USEC * (1000000.0 / src->req_rate));

    sound_source_alloc_buffers(src);

    /* The old stream still has its last blocks queued: the new one takes over
       where they end instead of dropping them. */
    src->src = sound_backend_replace_source(old, src->sample_rate, src->buffer_size * 2);

    /* The next sample at the new rate is one new period away. */
    if (timer_is_enabled(&src->timer))
        timer_set_delay_u64(&src->timer, src->latch);
}

/* One more sample. */
static void
sound_source_advance(sound_source_t *src)
{
    /* Never more than the card's buffer holds: one frame past the block
       period's share, which a slight drift of the timers can bring once in a
       long while, or a card clock running faster than its rate. The rest
       goes into another block. */
    if (src->pos == (src->ticked ? src->capacity : src->buffer_size)) {
        sound_source_block(src, src->pos);
        src->pos = 0;
    }

    src->pos++;
}

void
sound_source_poll(void *priv)
{
    sound_source_t *src = (sound_source_t *) priv;

    timer_advance_u64(&src->timer, src->latch);

    /* While the card produces its samples, it moves the position itself. This
       timer takes over once the card has gone one and a half of its periods
       without one, so that it neither repeats nor drops a sample of the card's
       when both are due at the same instant, whichever runs first. Timers due
       within the same cycle may run in either order, so the card's last
       sample may even lie a little after this one. */
    if (src->ticked && (((int128_t) (timer_get_now_u64() - src->last_tick)) < (int128_t) ((((uint128_t) src->latch) * 3) / 2)))
        return;

    sound_source_advance(src);
}

/* A card that produces its samples on its own clock says when it has: its
   sample is the source's next one, instead of whichever sample the source's
   timer would take at that moment. */
void
sound_source_tick(void *priv)
{
    sound_source_t *src = (sound_source_t *) priv;

    if (src == NULL)
        return;

    /* The source's rate is not the card's: leave it to the source's timer. */
    if (src->clamped) {
        src->ticked = 0;
        return;
    }

    src->ticked    = 1;
    src->last_tick = timer_get_now_u64();

    sound_source_advance(src);
}

/* For cards that only know their clock. */
void
sound_source_tick_by_clock(const int *clock)
{
    sound_source_tick(sound_source_by_clock(clock));
}

/* The block period is over: every source hands out what it has. */
static void
sound_source_block_poll(UNUSED(void *priv))
{
    const uint128_t now = timer_get_now_u64();

    timer_advance_u64(&block_timer, sound_source_block_latch());
    block_start = now;

    for (sound_source_t *src = first_sound_source; src != NULL; src = src->next) {
        /* A sample due at this very instant goes into this block or the
           next, as the timers come: running the source's timer here would
           change its order against a card timer due at the same moment. */
        if (src->pos > 0)
            sound_source_block(src, src->pos);

        src->pos = 0;

        if (src->req_rate != 0.0)
            sound_source_apply_rate(src);
    }

    sound_source_class_taps();
}

/* The block periods run from the first source on. */
static void
sound_source_block_start(void)
{
    if (timer_is_enabled(&block_timer))
        return;

    timer_add(&block_timer, sound_source_block_poll, NULL, 0);
    timer_set_delay_u64(&block_timer, sound_source_block_latch());

    block_start = timer_get_now_u64();

    for (uint8_t stream = 0; stream < I_MAX; stream++)
        class_mix[stream].periods = 0;
}

/* The CPU clock the timers count in has changed. */
void
sound_source_speed_changed(void)
{
    for (sound_source_t *src = first_sound_source; src != NULL; src = src->next) {
        const double rate = (src->req_rate != 0.0) ? src->req_rate : (double) src->sample_rate;

        src->latch = (uint64_t) ((double) TIMER_USEC * (1000000.0 / rate));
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
    free(src->tap);

    free(src);

    if (first_sound_source == NULL)
        timer_disable(&block_timer);
}

static void *
sound_source_init(const device_t *info)
{
    sound_source_t *src     = (sound_source_t *) calloc(1, sizeof(sound_source_t));

    src->sample_rate        = info->local;
    src->latch              = (uint64_t) ((double) TIMER_USEC * (1000000.0 / (double) src->sample_rate));

    timer_add(&src->timer, sound_source_poll, src, 1);

    sound_source_alloc_buffers(src);
    sound_source_do_init(src);

    src->info               = info;

    sound_source_link(src);
    sound_source_identify(src);

    return src;
}

/* A source owned by a sound card: it has its own clock, which the card (and the
   FM chip drivers) read through sound_source_get_pos_ptr(), and calls
   get_buffer at the end of every block period. */
static void
sound_source_link(sound_source_t *src)
{
    if (first_sound_source == NULL) {
        first_sound_source = src;
        sound_source_block_start();
    }

    src->prev = last_sound_source;

    if (last_sound_source != NULL)
        last_sound_source->next = src;

    last_sound_source = src;
}

static void *sound_source_add_unmerged(int sample_rate,
                                       void (*get_buffer)(int32_t *buffer, uint16_t len, void *priv),
                                       void *priv);

/* Names the source after the device that creates it and loads its gain. */
static void
sound_source_identify(sound_source_t *src)
{
    int ordinal = 0;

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

    src->gain = config_get_int("Sound gains", src->key, 0);
}

/* The blocks follow the rate: a block period's worth. */
void *
sound_source_add(const int sample_rate, UNUSED(const int frames),
                 void (*get_buffer)(int32_t *buffer, uint16_t len, void *priv), void *priv)
{
    return sound_source_add_unmerged(sample_rate, get_buffer, priv);
}

static void *
sound_source_add_unmerged(const int sample_rate,
                          void (*get_buffer)(int32_t *buffer, uint16_t len, void *priv), void *priv)
{
    sound_source_t *src = (sound_source_t *) calloc(1, sizeof(sound_source_t));

    if (src == NULL)
        return NULL;

    src->sample_rate = sample_rate;
    src->latch       = (uint64_t) ((double) TIMER_USEC * (1000000.0 / (double) sample_rate));
    src->get_buffer  = get_buffer;
    src->priv        = priv;

    sound_source_alloc_buffers(src);
    sound_source_do_init(src);
    sound_source_link(src);
    sound_source_identify(src);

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
            src = (sound_source_t *) sound_source_add_unmerged(sound_sample_rate, get_buffer, priv);
            break;
        case I_MUSIC:
            src = (sound_source_t *) sound_source_add_unmerged(MUSIC_FREQ, get_buffer, priv);
            break;
        case I_YM2151:
            src = (sound_source_t *) sound_source_add_unmerged(YM2151_FREQ, get_buffer, priv);
            break;
        case I_WT:
            src = (sound_source_t *) sound_source_add_unmerged(WT_FREQ, get_buffer, priv);
            break;
        default:
            break;
    }

    if (src != NULL) {
        src->cls = stream + 1;

        /* Take the samples of the class at the same instants. */
        if ((peer != NULL) && (peer != src) && timer_is_enabled(&peer->timer))
            timer_set_delay_u64(&src->timer, timer_get_remaining_u64(&peer->timer));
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
