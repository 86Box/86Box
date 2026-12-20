/* SPDX-License-Identifier: GPL-2.0-or-later
 * Reduced-order brushless cooling fans. All state belongs to the audio
 * worker. Rotor dynamics are slow compared to the pressure waveform.
 */
#include "ps_internal.h"
#include <stdlib.h>
#include <string.h>

enum { CONTROL_FRAMES = 32 };

typedef struct {
    unsigned blades;
    float diameter_m, inertia_s, wake_hz, tone, mount;
} fan_model;

/* Representative heatsink, PSU exhaust and chassis rotors. The time
 * scale is J * rated angular speed / starting torque. */
static const fan_model models[] = {
    { 7, .050f, .29f, 3400, .28f, .19f },
    { 7, .080f, .48f, 1900, .18f, .38f },
    { 9, .092f, .63f, 1400, .14f, .52f }
};

typedef struct {
    const fan_model *model;
    uint32_t phase, step, random;
    float rated_step, dt, speed, tip_speed, drag;
    float pressure, air, bass, air_k, bass_k, wake;
} rotor;

struct ps_fans {
    rotor fan[3];
    unsigned count, remaining;
    float leak, cover, cover_k;
    struct ps_room *room;
};

ps_fans *ps_fans_create(uint32_t rate, const char *name, int cpu_rpm, int psu_rpm, int case_rpm)
{
    const int rpm[] = { cpu_rpm, psu_rpm, case_rpm };
    if (rate < 22050 || rate > 192000 || (!cpu_rpm && !psu_rpm && !case_rpm))
        return NULL;
    unsigned index = 0;
    while (name && ps_case_name(index) && strcmp(name, ps_case_name(index)))
        ++index;
    if (!ps_case_name(index))
        return NULL;

    ps_fans *f = calloc(1, sizeof(*f));
    if (!f)
        return NULL;
    for (unsigned i = 0; i < 3; ++i) {
        if (rpm[i] <= 0 || rpm[i] > 8000)
            continue;
        rotor *r = &f->fan[f->count++];
        r->model = &models[i];
        r->phase = 0x592f371bu * i;
        r->random = 0xd192ed03u ^ (i * 0x9e3779b9u);
        r->dt = CONTROL_FRAMES / (rate * r->model->inertia_s);
        r->rated_step = (float)(4294967296.0 * rpm[i] / (60.0 * rate));
        r->tip_speed = (float)(.5 * PS_TAU * r->model->diameter_m * rpm[i] / 60.);
        r->wake = (float)(PS_TAU * r->model->wake_hz / rate);
        r->bass_k = (float)-expm1(-PS_TAU * 120 / rate);
    }
    if (!f->count) {
        free(f);
        return NULL;
    }

    /* Direct vent transmission and a low-pass cover path. One set of
     * room returns for all fans, independent of drive count. */
    static const float leak[] = { 1, .32f, .29f, .34f, .16f };
    const unsigned room = ps_room_index(index);
    f->leak = leak[room ? room : index];
    f->cover_k = (float)-expm1(-PS_TAU * 950 / rate);
    if (room) {
        ps_audio a = {0};
        const ps_config c = { .sample_rate = rate };
        if (!ps_room_setup(&a, &c, room)) {
            free(f);
            return NULL;
        }
        f->room = a.room;
    }
    return f;
}

void ps_fans_destroy(ps_fans *f)
{
    if (f) {
        free(f->room);
        free(f);
    }
}

static inline float noise(rotor *r)
{
    uint32_t x = r->random;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    r->random = x;
    return (float)(x >> 8) * (2.f / 16777216.f) - 1.f;
}

static void advance_motor(rotor *r)
{
    /* Normalized drive torque falls with back EMF. Aerodynamic load
     * grows with speed squared. Small correlated drag variations allow
     * two fans at the same setpoint to drift in and out of phase. */
    r->drag += .011f * (.20f * noise(r) - r->drag);
    float x = r->speed;
    x += r->dt * (1.f - .35f * x - (.65f + r->drag) * x * x);
    r->speed = x;
    r->step = (uint32_t)(x * r->rated_step);

    /* Dynamic pressure scales with squared tip speed. Limit the
     * observer gain smoothly at extreme user-selected RPM. */
    float v = x * r->tip_speed;
    r->pressure = .10f * v * v / (490.f + v * v);
    float w = r->wake * (.18f + .82f * x);
    r->air_k = w / (1.f + w);
}

/* Periodic parabolic sine with a correction term. Integer harmonics
 * wrap with the rotor phase, including across mixer block boundaries. */
static inline float wave(uint32_t phase)
{
    float x = phase * (2.f / 4294967296.f) - 1.f;
    float y = -4.f * x * (1.f - fabsf(x));
    return y * (.775f + .225f * fabsf(y));
}

void ps_fans_render(ps_fans *f, float *mix, float *load, uint32_t frames)
{
    if (!f)
        return;
    for (uint32_t i = 0; i < frames; ++i) {
        if (!f->remaining) {
            for (unsigned j = 0; j < f->count; ++j)
                advance_motor(&f->fan[j]);
            f->remaining = CONTROL_FRAMES;
        }
        --f->remaining;
        float air = 0, reaction = 0;
        for (unsigned j = 0; j < f->count; ++j) {
            rotor *r = &f->fan[j];
            r->phase += r->step;
            const float shaft = wave(r->phase);
            const float poles = wave(r->phase * 4u);
            const float blade = wave(r->phase * r->model->blades);
            /* Blade wakes modulate both the broadband turbulence and
             * tonal radiation. Shaft imbalance and commutation ripple
             * transmit through the mounting screws to the case. */
            r->air += r->air_k * (noise(r) - r->air);
            r->bass += r->bass_k * (r->air - r->bass);
            const float wake = (r->air - r->bass) * (1.f + .19f * blade);
            const float tone = blade * (1.f + .12f * shaft);
            air += r->pressure * (wake + r->model->tone * tone + .055f * poles);
            reaction += r->pressure * r->model->mount * (shaft + .22f * poles);
        }
        f->cover += f->cover_k * (air - f->cover);
        float out = f->leak * air + .47f * (1.f - f->leak) * f->cover;
        if (f->room)
            out = (float)ps_room_tick(f->room, out, air);
        if (mix)
            mix[i] += out;
        if (load)
            load[i] += reaction;
    }
}
