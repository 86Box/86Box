/* SPDX-License-Identifier: GPL-2.0-or-later
 * Reduced-order cooling fans. All state belongs to the audio
 * worker. Rotor dynamics are slow compared to the pressure waveform.
 */
#include "ps_internal.h"
#include <stdlib.h>
#include <string.h>

enum { CONTROL_FRAMES = 32 };

/* Frame dimensions, nominal speeds and known blade counts are from
 * period hardware reviews and component specifications. See FANS.md. */
typedef struct {
    ps_fan_profile profile;
    unsigned poles;
    int second_mm;
} fan_entry;

/* Electrical poles describe DC commutation, independent of blade count.
 * Sunon specifies eight poles on -8 parts. Use four as a DC fallback.
 * A second rotor shares the RPM control but has its own motor state. */
static const fan_entry cpu_fans[] = {
    { { "sunon-kd0502pfb3-8", "Sunon KD0502PFB3-8 (5 V)", 7000, 25, 0, 0 }, 8, 0 },
    { { "sunon-kde1203pfb3-8", "Sunon KDE1203PFB3-8", 6500, 30, 0, 0 }, 8, 0 },
    { { "sunon-kde1235pfb2-8", "Sunon KDE1235PFB2-8", 6000, 35, 0, 0 }, 8, 0 },
    { { "486-clip-1992", "486 clip-on (1992)", 5000, 40, 0, 0 }, 4, 0 },
    { { "sunon-kde1204pfb2-8", "Sunon KDE1204PFB2-8", 6100, 40, 0, 0 }, 8, 0 },
    { { "sunon-kde1245pfb2-8", "Sunon KDE1245PFB2-8", 5500, 45, 0, 0 }, 8, 0 },
    { { "386-486-tape-1992", "386/486 adhesive (1992)", 5500, 48, 0, 0 }, 4, 0 },
    { { "fanp1003ld", "StarTech FANP1003LD Socket 7/370", 4500, 50, 0, 0 }, 4, 0 },
    { { "p-22a", "Pentium II Slot 1 P-22A twin", 4500, 50, 0, 0 }, 4, 50 },
    { { "fanp2secc", "Pentium II/III Slot 1 FANP2SECC", 3500, 50, 0, 0 }, 4, 0 },
    { { "molex-371660003", "Molex 371660003", 4800, 50, 7, 0 }, 4, 0 },
    { { "sunon-kde1205phb2", "Sunon KDE1205PHB2", 5300, 52, 0, 0 }, 4, 0 },
    { { "sunon-kde1255pfb2-8", "Sunon KDE1255PFB2-8", 5000, 55, 0, 0 }, 8, 0 },
    { { "fan370", "StarTech FAN370 Socket 7/370", 5500, 58, 0, 0 }, 4, 0 },
    { { "delta-afb0612eh", "Delta AFB0612EH", 6800, 60, 0, 0 }, 4, 0 },
    { { "vantec-gsn-7015", "Vantec GSN-7015", 5400, 70, 11, 0 }, 4, 0 }
};
static const fan_entry psu_fans[] = {
    { { "rotron-su2c1", "Rotron Sprite SU2C1 (IBM PC/XT, AC)", 1900, 80, 0, 60 }, 2, 0 },
    { { "adda-ad0812mx-a70gl", "ADDA AD0812MX-A70GL (DC)", 2400, 80, 0, 0 }, 4, 0 },
    { { "nmb-3110gl-b4w-b30", "NMB 3110GL-B4W-B30 (DC)", 2800, 80, 0, 0 }, 4, 0 },
    { { "eg365p-ve-min", "Enermax EG365P-VE min + 92 mm", 1500, 80, 0, 0 }, 4, 92 },
    { { "eg365p-ve-max", "Enermax EG365P-VE max + 92 mm", 3000, 80, 0, 0 }, 4, 92 },
    { { "yate-loon-d12sm-12", "Yate Loon D12SM-12 (DC)", 1650, 120, 0, 0 }, 4, 0 }
};
static const fan_entry case_fans[] = {
    { { "sunon-kde1206ptb2-v", "Sunon KDE1206PTB2 V", 4000, 60, 0, 0 }, 4, 0 },
    { { "panaflo-fba08a12l1a", "Panaflo FBA08A12L1A", 1900, 80, 0, 0 }, 4, 0 },
    { { "panaflo-fba08a12h1a", "Panaflo FBA08A12H1A", 2950, 80, 0, 0 }, 4, 0 },
    { { "panaflo-fba09a12l", "Panaflo FBA09A12L", 2100, 92, 0, 0 }, 4, 0 },
    { { "panaflo-fba12g12l1a", "Panaflo FBA12G12L1A", 1700, 120, 0, 0 }, 4, 0 }
};

static const fan_entry *entry_at(unsigned role, unsigned index)
{
    static const struct {
        const fan_entry *items;
        unsigned count;
    } catalog[PS_FAN_COUNT] = {
        { cpu_fans, sizeof(cpu_fans) / sizeof(*cpu_fans) },
        { psu_fans, sizeof(psu_fans) / sizeof(*psu_fans) },
        { case_fans, sizeof(case_fans) / sizeof(*case_fans) }
    };
    if (role >= PS_FAN_COUNT || index >= catalog[role].count)
        return NULL;
    return &catalog[role].items[index];
}

static const fan_entry *find_entry(unsigned role, const char *id)
{
    const fan_entry *entry;
    for (unsigned j = 0; id && (entry = entry_at(role, j)); ++j)
        if (!strcmp(entry->profile.id, id))
            return entry;
    return NULL;
}

const ps_fan_profile *ps_fan_profile_at(unsigned role, unsigned index)
{
    const fan_entry *entry = entry_at(role, index);
    return entry ? &entry->profile : NULL;
}

const ps_fan_profile *ps_fan_profile_find(unsigned role, const char *id)
{
    const fan_entry *entry = find_entry(role, id);
    return entry ? &entry->profile : NULL;
}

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
    fan_model model;
    uint32_t line_phase, line_step, poles;
    float torque_slope;
    uint32_t phase, step, random;
    float rated_step, dt, speed, tip_speed, drag;
    float pressure, air, bass, air_k, bass_k, wake;
} rotor;

struct ps_fans {
    rotor fan[2 * PS_FAN_COUNT];
    unsigned count, remaining;
    float leak, cover, cover_k;
    struct ps_room *room;
};

ps_fans *ps_fans_create(uint32_t rate, const char *name, int cpu_rpm, int psu_rpm, int case_rpm)
{
    return ps_fans_create_models(rate, name, cpu_rpm, psu_rpm, case_rpm, NULL);
}

ps_fans *ps_fans_create_models(uint32_t rate, const char *name,
                               int cpu_rpm, int psu_rpm, int case_rpm,
                               const char *const ids[PS_FAN_COUNT])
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
    for (unsigned i = 0; i < PS_FAN_COUNT; ++i) {
        if (rpm[i] <= 0 || rpm[i] > 8000)
            continue;
        const fan_entry *entry = ids ? find_entry(i, ids[i]) : NULL;
        const unsigned rotors = entry && entry->second_mm ? 2 : 1;
        for (unsigned j = 0; j < rotors; ++j) {
            rotor *r = &f->fan[f->count++];
            r->model = models[i];
            r->poles = entry ? entry->poles : 4;
            r->torque_slope = .35f;
            if (entry) {
                const ps_fan_profile *p = &entry->profile;
                /* Frame width approximates swept diameter. Scale the
                 * spin-up time with size at similar tip speeds. */
                const float diameter = .001f * (j ? entry->second_mm : p->width_mm);
                r->model.inertia_s *= diameter / r->model.diameter_m;
                r->model.diameter_m = diameter;
                r->model.blades = p->blades ? (unsigned)p->blades : 7;
                if (p->line_hz) {
                    /* Linearize induction torque against slip using
                     * synchronous RPM = 120 * line frequency / poles. */
                    r->torque_slope = p->rpm * r->poles / (120.f * p->line_hz);
                    r->line_step = (uint32_t)(4294967296.0 * 2 * p->line_hz / rate);
                }
            }
            const unsigned seed = i + j * PS_FAN_COUNT;
            r->phase = 0x592f371bu * seed;
            r->random = 0xd192ed03u ^ (seed * 0x9e3779b9u);
            r->dt = CONTROL_FRAMES / (rate * r->model.inertia_s);
            r->rated_step = (float)(4294967296.0 * rpm[i] / (60.0 * rate));
            r->tip_speed = (float)(.5 * PS_TAU * r->model.diameter_m * rpm[i] / 60.);
            r->wake = (float)(PS_TAU * r->model.wake_hz / rate);
            r->bass_k = (float)-expm1(-PS_TAU * 120 / rate);
        }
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
    /* Torque falls with DC back EMF or reduced AC slip. Aerodynamic load
     * grows with speed squared. Small correlated drag variations allow
     * two fans at the same setpoint to drift in and out of phase. */
    r->drag += .011f * (.20f * noise(r) - r->drag);
    float x = r->speed;
    const float slope = r->torque_slope;
    x += r->dt * (1.f - slope * x - (1.f - slope + r->drag) * x * x);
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
            /* AC magnetic force varies at twice the line frequency,
             * independent of shaft slip. DC commutation follows speed. */
            r->line_phase += r->line_step;
            const float poles = wave(r->line_step ? r->line_phase : r->phase * r->poles);
            const float blade = wave(r->phase * r->model.blades);
            /* Blade wakes modulate both the broadband turbulence and
             * tonal radiation. Shaft imbalance and commutation ripple
             * transmit through the mounting screws to the case. */
            r->air += r->air_k * (noise(r) - r->air);
            r->bass += r->bass_k * (r->air - r->bass);
            const float wake = (r->air - r->bass) * (1.f + .19f * blade);
            const float tone = blade * (1.f + .12f * shaft);
            air += r->pressure * (wake + r->model.tone * tone + .055f * poles);
            reaction += r->pressure * r->model.mount * (shaft + .22f * poles);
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
