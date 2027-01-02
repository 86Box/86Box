/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include "../../../src/sound/snd_speaker.c"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

static int rate = 48000;
static int pos;
void (*filter_pc_speaker)(int, double *, void *);
void *filter_pc_speaker_p;

void *sound_source_add_stream(uint8_t stream, void (*get)(int32_t *, uint16_t, void *), void *priv)
{
    (void) stream;
    (void) get;
    return priv;
}
const int *sound_source_get_pos_ptr(void *src) { (void) src; return &pos; }
double sound_source_get_phase(void *src) { (void) src; return 0; }
int sound_source_get_rate(void *src) { (void) src; return rate; }
void sound_source_remove(void *src) { (void) src; }

/* For the Mindset beeper, which these tests do not use. */
uint64_t tsc;
uint64_t TIMER_USEC = 1ULL << 32;
void timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start_timer)
{
    timer->callback = callback;
    timer->priv     = priv;
    timer->flags    = start_timer ? TIMER_ENABLED : 0;
}
void timer_enable(pc_timer_t *timer) { timer->flags |= TIMER_ENABLED; }
void timer_disable(pc_timer_t *timer) { timer->flags &= ~TIMER_ENABLED; }

static void mixer(int channel, double *sample, void *priv)
{
    (void) channel;
    (void) sample;
    (void) priv;
}

static double
tone(int profile, int hz)
{
    speaker_profile = profile;
    speaker_t *dev = speaker_init(&speaker_device);
    CHECK(dev && speaker_ready(dev));
    double energy = 0;
    int32_t buf[2 * 480];
    for (int n = 0; n < 20; ++n) {
        memset(buf, 0, sizeof(buf));
        for (pos = 0; pos < 480; pos += rate / (2 * hz))
            speaker_set_input(0, !(pos / (rate / (2 * hz)) % 2));
        speaker_get_buffer(buf, 480, dev);
        for (int i = 0; i < 480; ++i) {
            CHECK(buf[2*i] == buf[2*i+1] && abs(buf[2*i]) < 16000);
            if (n >= 10)
                energy += (double) buf[2*i] * buf[2*i];
        }
    }
    pos = 0;
    speaker_set_input(0, 0);
    for (int i = 0; i < 160; ++i)
        speaker_render(dev, NULL, 480, 1);
    CHECK(speaker_at_rest(dev));
    speaker_close(dev);
    return energy;
}

int
main(void)
{
    CHECK(tone(SPEAKER_FRONT_PIEZO, 2000) > 3 * tone(SPEAKER_FRONT_PIEZO, 4000));
    CHECK(tone(SPEAKER_ONBOARD_PIEZO, 4000) > 3 * tone(SPEAKER_ONBOARD_PIEZO, 2000));
    CHECK(tone(SPEAKER_FRONT_CONE, 4000) > 2 * tone(SPEAKER_BOTTOM_CONE, 4000));
    CHECK(tone(SPEAKER_FRONT_CONE, 500) > 3 * tone(SPEAKER_ONBOARD_PIEZO, 500));
    CHECK(tone(SPEAKER_DEFAULT, 1000) == tone(-1, 1000));
    filter_pc_speaker = mixer;
    CHECK(tone(SPEAKER_DEFAULT, 1000) == tone(SPEAKER_FRONT_PIEZO, 1000));
    filter_pc_speaker = NULL;
    speaker_profile = SPEAKER_BOTTOM_CONE;
    speaker_t *dev = speaker_init(&speaker_pc98_device);
    CHECK(dev && dev->profile == SPEAKER_DEFAULT && !speaker_mount_case(dev));
    speaker_close(dev);
    dev = speaker_init(&speaker_device);
    CHECK(speaker_mount_case(dev) && dev->profile == SPEAKER_BOTTOM_CONE);
    speaker_set_route(dev);
    CHECK(dev->profile == SPEAKER_DEFAULT);
    speaker_close(dev);
    speaker_set_route(NULL);
    for (int i = 0; i < SPEAKER_PROFILE_COUNT; ++i) {
        speaker_profile = i;
        dev = speaker_init(&speaker_device);
        for (rate = 8000; rate <= 192000; rate *= 2) {
            speaker_render(dev, NULL, 256, 1);
            CHECK(dev->rate == rate && dev->profile == i);
            for (int k = 0; k < 4; ++k) {
                biquad_t *f = &dev->filt[k];
                CHECK(fabs(f->a2) < 1 && fabs(f->a1) < 1 + f->a2);
            }
        }
        rate = 48000;
        speaker_close(dev);
    }
    return 0;
}
