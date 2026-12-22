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
    float free_cfm, shutoff_pa; /* per rotor at catalogue RPM */
    ps_fan_appearance appearance;
    /* Optional thermal overrides. Zero keeps frame-size scaling. */
    float sink_mass, contact, passive, forced;
} fan_entry;

/* Electrical poles describe DC commutation, independent of blade count.
 * Sunon specifies eight poles on -8 parts. Use four as a DC fallback.
 * A second rotor shares the RPM control but has its own motor state. */
static const fan_entry cpu_fans[] = {
    { { "sunon-kd0502pfb3-8", "Sunon KD0502PFB3-8 (5 V)", 7000, 25, 0, 0 }, 8, 0, 2.2f, 32,
      { PS_MOUNT_SQUARE, 5, 25, .80, 0x44484a } },
    { { "sunon-kde1203pfb3-8", "Sunon KDE1203PFB3-8", 6500, 30, 0, 0 }, 8, 0, 3.5f, 28,
      { PS_MOUNT_SQUARE, 5, 25, .80, 0x44484a } },
    { { "sunon-kde1235pfb2-8", "Sunon KDE1235PFB2-8", 6000, 35, 0, 0 }, 8, 0, 5, 30,
      { PS_MOUNT_SQUARE, 7, 25, .80, 0x44484a } },
    { { "486-clip-1992", "486 clip-on (1992)", 5000, 40, 0, 0 }, 4, 0, 6, 21,
      { PS_MOUNT_CLIP, 7, 22, .80, 0x56595c } },
    { { "sunon-kde1204pfb2-8", "Sunon KDE1204PFB2-8", 6100, 40, 0, 0 }, 8, 0, 7.7f, 34,
      { PS_MOUNT_SQUARE, 7, 21, .82, 0x44484a } },
    { { "sunon-kde1245pfb2-8", "Sunon KDE1245PFB2-8", 5500, 45, 0, 0 }, 8, 0, 8, 28,
      { PS_MOUNT_SQUARE, 7, 21, .82, 0x44484a } },
    { { "386-486-tape-1992", "386/486 adhesive (1992)", 5500, 48, 0, 0 }, 4, 0, 9, 24,
      { PS_MOUNT_TAPE, 5, 23, .81, 0x35373a }, .contact = 1.8f },
    { { "fanp1003ld", "StarTech FANP1003LD Socket 7/370", 4500, 50, 0, 0 }, 4, 0, 8.84f, 22,
      { PS_MOUNT_OPEN_BLACK, 7, 20, .80, 0xdedfdc } },
    { { "p-22a", "Pentium II Slot 1 P-22A twin", 4500, 50, 0, 0 }, 4, 50, 8.84f, 22,
      { PS_MOUNT_TWIN, 7, 21, .80, 0x373c40 }, 66, 5, .34f, .40f },
    { { "fanp2secc", "Pentium II/III Slot 1 FANP2SECC", 3500, 50, 0, 0 }, 4, 0, 7.2f, 14,
      { PS_MOUNT_SLOT, 7, 23, .80, 0xeeeef1 }, 58, 4.5f, .32f, 0 },
    { { "molex-371660003", "Molex 371660003", 4800, 50, 7, 0 }, 4, 0, 10, 24,
      { PS_MOUNT_OPEN, 7, 22, .80, 0xcacbc9 } },
    { { "sunon-kde1205phb2", "Sunon KDE1205PHB2", 5300, 52, 0, 0 }, 4, 0, 12, 32,
      { PS_MOUNT_SQUARE, 7, 21, .82, 0x44484a } },
    { { "sunon-kde1255pfb2-8", "Sunon KDE1255PFB2-8", 5000, 55, 0, 0 }, 8, 0, 13, 30,
      { PS_MOUNT_SQUARE, 7, 21, .82, 0x44484a } },
    { { "fan370", "StarTech FAN370 Socket 7/370", 5500, 58, 0, 0 }, 4, 0, 15, 36,
      { PS_MOUNT_SINK, 11, 19, .83, 0xf0f0ec } },
    { { "delta-afb0612eh", "Delta AFB0612EH", 6800, 60, 0, 0 }, 4, 0, 38, 95,
      { PS_MOUNT_SQUARE, 7, 26, 50./60, 0x2e3337 } },
    { { "vantec-gsn-7015", "Vantec GSN-7015", 5400, 70, 11, 0 }, 4, 0, 34, 55,
      { PS_MOUNT_COPPER, 11, 20, .86, 0x90979b }, 98, 6, .38f, 0 }
};
static const fan_entry psu_fans[] = {
    { { "rotron-su2c1", "Rotron Sprite SU2C1 (IBM PC/XT, AC)", 1900, 80, 0, 60 }, 2, 0, 18, 13,
      { PS_MOUNT_SPRITE, 5, 27, .89, 0x363739 } },
    { { "adda-ad0812mx-a70gl", "ADDA AD0812MX-A70GL (DC)", 2400, 80, 0, 0 }, 4, 0, 31, 26,
      { PS_MOUNT_SQUARE, 7, 21, 71.5/80, 0x373839 } },
    { { "nmb-3110gl-b4w-b30", "NMB 3110GL-B4W-B30 (DC)", 2800, 80, 0, 0 }, 4, 0, 35, 33,
      { PS_MOUNT_SQUARE, 7, 24, 71.5/80, 0x191d21 } },
    { { "eg365p-ve-min", "Enermax EG365P-VE min + 92 mm", 1500, 80, 0, 0 }, 4, 92, 19, 10,
      { PS_MOUNT_DUAL, 7, 21, .894, 0x343b3c } },
    { { "eg365p-ve-max", "Enermax EG365P-VE max + 92 mm", 3000, 80, 0, 0 }, 4, 92, 38, 40,
      { PS_MOUNT_DUAL, 7, 21, .894, 0x343b3c } },
    { { "yate-loon-d12sm-12", "Yate Loon D12SM-12 (DC)", 1650, 120, 0, 0 }, 4, 0, 70, 22,
      { PS_MOUNT_SQUARE, 7, 18, .875, 0x232528 } }
};
static const fan_entry case_fans[] = {
    { { "sunon-kde1206ptb2-v", "Sunon KDE1206PTB2 V", 4000, 60, 0, 0 }, 4, 0, 20, 35,
      { PS_MOUNT_SQUARE, 7, 21, .82, 0x44484a } },
    { { "panaflo-fba08a12l1a", "Panaflo FBA08A12L1A", 1900, 80, 0, 0 }, 4, 0, 24, 15.4f,
      { PS_MOUNT_SQUARE, 7, 22.5, 71.5/80, 0x242727 } },
    { { "panaflo-fba08a12h1a", "Panaflo FBA08A12H1A", 2950, 80, 0, 0 }, 4, 0, 39.6f, 37.1f,
      { PS_MOUNT_SQUARE, 7, 22.5, 71.5/80, 0x242727 } },
    { { "panaflo-fba09a12l", "Panaflo FBA09A12L", 2100, 92, 0, 0 }, 4, 0, 42, 22,
      { PS_MOUNT_SQUARE, 7, 22.5, 82.5/92, 0x242727 } },
    { { "panaflo-fba12g12l1a", "Panaflo FBA12G12L1A", 1700, 120, 0, 0 }, 4, 0, 69, 23,
      { PS_MOUNT_SQUARE, 7, 19, .875, 0x242727 } }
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

const ps_fan_appearance *
ps_fan_appearance_find(const char *id)
{
    for (unsigned role = 0; role < PS_FAN_COUNT; ++role) {
        const fan_entry *entry = find_entry(role, id);
        if (entry)
            return &entry->appearance;
    }
    return NULL;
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
    unsigned role;
    float drive;
    float flow_cfm; /* installed flow at configured maximum RPM */
    uint32_t line_phase, line_step, poles;
    float torque_slope;
    uint32_t phase, step, random;
    float rated_step, dt, speed, tip_speed, drag;
    float pressure, air, bass, air_k, bass_k, wake;
} rotor;

struct ps_fans {
    rotor fan[2 * PS_FAN_COUNT];
    unsigned count, remaining, enclosure, rate;
    const fan_entry *entries[PS_FAN_COUNT];
    rotor *primary[PS_FAN_COUNT];
    int rated[PS_FAN_COUNT];
    float cpu_c, sink_c, case_c, inlet_c;
    float sink_mass, contact, passive, forced;
    float vent, case_mass, exchange;
    uint8_t duty[PS_FAN_COUNT];
    int unpowered;
    float leak, cover, cover_k;
    struct ps_room *room;
};

/* The acoustic room variants share the physical enclosure. Resistance is
 * in Pa / CFM^2. Exchange accounts for bypass and recirculation. */
static const struct enclosure_heat {
    float resistance, passive, capacity, exchange;
} enclosures[] = {
    { .002f, 3.3f,  65, .041f }, /* bench */
    { .045f, 1.3f,  68, .091f }, /* PB300SX */
    { .022f, 1.8f,  85, .087f }, /* desktop */
    { .010f, 2.2f, 120, .090f }, /* tower */
    { .055f, 1.2f, 105, .078f }  /* damped */
};

/* Solve P0 (1 - (Q/Q0)^2) = K Q^2 once. By the fan laws,
 * Q0 scales with RPM and P0 with RPM squared, so the installed flow
 * then scales linearly with actual shaft speed. */
static float installed_flow(const rotor *r, const fan_entry *entry, int rpm,
                            const struct enclosure_heat *box)
{
    const float d = r->model.diameter_m;
    const float ratio = entry ? d * 1000.f / entry->profile.width_mm : d / .05f;
    const float speed = (float)rpm / (entry ? entry->profile.rpm : 4500);
    const float q = (entry ? entry->free_cfm : 9.f) * ratio * ratio * ratio;
    const float p = (entry ? entry->shutoff_pa : 22.f) * ratio * ratio;
    const float area = (.05f * .05f) / (d * d);
    const float loss = r->role == PS_FAN_CPU ? .14f * area * area :
                       box->resistance + (r->role == PS_FAN_PSU ? .018f : .004f);
    return speed * q / sqrtf(1.f + loss * q * q / p);
}

static void setup_heat(ps_fans *f, unsigned enclosure)
{
    const struct enclosure_heat *box = &enclosures[enclosure];
    f->case_mass = box->capacity;
    f->vent = box->passive;
    f->exchange = box->exchange;
    for (unsigned j = 0; j < f->count; ++j) {
        rotor *r = &f->fan[j];
        r->flow_cfm = installed_flow(r, f->entries[r->role], f->rated[r->role], box);
    }

    /* Estimated aluminium sink capacity (J/K), package-to-sink conductance
     * (W/K), natural convection and forced convection per sqrt(CFM). */
    const fan_entry *cpu = f->entries[PS_FAN_CPU];
    const float size = cpu ? cpu->profile.width_mm / 50.f : 1.f;
    f->sink_mass = 32.f * size * size;
    f->contact = 4.f * size;
    f->passive = .22f * size;
    f->forced = .35f * sqrtf(size);
    if (!f->primary[PS_FAN_CPU]) {
        /* Leave the board's implicit cooling in place when only a PSU
         * or chassis fan is modelled. */
        f->passive = 1.25f;
    } else if (cpu) {
        if (cpu->sink_mass)
            f->sink_mass = cpu->sink_mass;
        if (cpu->contact)
            f->contact = cpu->contact;
        if (cpu->passive)
            f->passive = cpu->passive;
        if (cpu->forced)
            f->forced = cpu->forced;
    }
}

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
    f->rate = rate;
    f->enclosure = index;
    f->cpu_c = f->sink_c = 33.f;
    f->case_c = f->inlet_c = 27.f;
    for (unsigned i = 0; i < PS_FAN_COUNT; ++i) {
        if (rpm[i] <= 0 || rpm[i] > 8000)
            continue;
        const fan_entry *entry = ids ? find_entry(i, ids[i]) : NULL;
        f->entries[i] = entry;
        const unsigned rotors = entry && entry->second_mm ? 2 : 1;
        for (unsigned j = 0; j < rotors; ++j) {
            rotor *r = &f->fan[f->count++];
            r->model = models[i];
            r->role = i;
            r->drive = 1.f;
            if (!j) {
                f->primary[i] = r;
                f->rated[i] = rpm[i];
                f->duty[i] = 255;
            }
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
    setup_heat(f, room ? room : index);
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

void ps_fans_sample(const ps_fans *f, ps_cooling *out)
{
    if (!out) return;
    *out = (ps_cooling){0};
    if (!f) return;
    out->cpu_c = f->cpu_c;
    out->case_c = f->case_c;
    for (unsigned i = 0; i < PS_FAN_COUNT; ++i) {
        if (!f->primary[i]) continue;
        out->enabled |= 1u << i;
        out->rpm[i] = (uint16_t)(f->rated[i] * f->primary[i]->speed + .5f);
        out->duty[i] = f->duty[i];
    }
}

void ps_fans_control(ps_fans *f, float seconds, float load, unsigned manual,
                     const uint8_t duty[PS_FAN_COUNT])
{
    const ps_heat reference = { 4, 28, 4, 3, 5 };
    ps_fans_control_heat(f, seconds, load, manual, duty, &reference);
}

void ps_fans_control_heat(ps_fans *f, float seconds, float load, unsigned manual,
                          const uint8_t duty[PS_FAN_COUNT], const ps_heat *heat)
{
    if (!f || f->unpowered || !heat || !(seconds > 0.f && seconds <= 1.f) || !isfinite(load)) return;
    const float power = heat->cpu_idle + (heat->cpu_active - heat->cpu_idle) * fminf(1.f, fmaxf(0.f, load));
    const float other = heat->chipset + heat->graphics + heat->disks;
    if (!isfinite(power) || !isfinite(other) || power < 0 || other < 0) return;

    float flow[PS_FAN_COUNT] = {0};
    for (unsigned j = 0; j < f->count; ++j) {
        const rotor *r = &f->fan[j];
        flow[r->role] += r->flow_cfm * r->speed;
    }
    /* The PSU pair ventilates one duct. Side-by-side CPU fans each
     * ventilate their own part of the heatsink. */
    const fan_entry *psu = f->entries[PS_FAN_PSU];
    const float exhaust = flow[PS_FAN_PSU] * (psu && psu->second_mm ? .6f : 1.f);
    const float vent = f->vent + f->exchange * (flow[PS_FAN_CASE] + .72f * exhaust);
    const float sink = f->passive + f->forced * sqrtf(flow[PS_FAN_CPU]);

    /* Backward Euler on package -> sink -> case -> room. Eliminate
     * the two outer nodes before solving for the sink. Stable even
     * at the API's one-second step with a small cooler. */
    const float chip = 4.f / seconds, mass = f->sink_mass / seconds, box = f->case_mass / seconds;
    const float a = f->contact / (chip + f->contact);
    const float b = sink / (box + vent + sink);
    const float cpu_rhs = chip * f->cpu_c + power;
    const float case_rhs = box * f->case_c + other + 24.f * vent;
    f->sink_c = (mass * f->sink_c + a * cpu_rhs + b * case_rhs)
              / (mass + a * chip + b * (box + vent));
    f->cpu_c = (cpu_rhs + f->contact * f->sink_c) / (chip + f->contact);
    f->case_c = (case_rhs + sink * f->sink_c) / (box + vent + sink);

    /* Inlet thermistor on the CPU cooler. A small fraction of warm
     * exhaust recirculates. The sensor responds more slowly than air. */
    const float inlet = f->case_c + .10f * (f->cpu_c - f->case_c);
    f->inlet_c += (inlet - f->inlet_c) * seconds / (2.f + seconds);
    const float fraction = fminf(1.f, fmaxf(0.f, (f->inlet_c - 30.f) / 9.f));
    /* Invert the DC torque balance to get a linear speed ramp. */
    const float speed = .45f + .55f * fraction;
    const float drive = .35f * speed + .65f * speed * speed;
    f->duty[PS_FAN_CPU] = (uint8_t)(255.f * drive + .5f);
    f->duty[PS_FAN_PSU] = f->duty[PS_FAN_CASE] = 255;
    if (duty && (manual & (1u << PS_FAN_CPU))) f->duty[PS_FAN_CPU] = duty[PS_FAN_CPU];
    if (duty && (manual & (1u << PS_FAN_CASE))) f->duty[PS_FAN_CASE] = duty[PS_FAN_CASE];
    for (unsigned j = 0; j < f->count; ++j) {
        rotor *r = &f->fan[j];
        r->drive = f->duty[r->role] / 255.f;
    }
}

void ps_fans_resume(ps_fans *f, ps_fans *previous)
{
    if (!f || !previous || f == previous || f->rate != previous->rate) return;
    f->remaining = previous->remaining;
    f->cpu_c = previous->cpu_c;
    f->sink_c = previous->sink_c;
    f->case_c = previous->case_c;
    f->inlet_c = previous->inlet_c;
    for (unsigned i = 0; i < PS_FAN_COUNT; ++i) {
        if (!f->primary[i] || !previous->primary[i] ||
            f->entries[i] != previous->entries[i] || f->rated[i] != previous->rated[i])
            continue;
        /* Paired fans occupy consecutive rotor slots. Copy their complete
         * state so even a reset between motor updates preserves phase. */
        const unsigned count = f->entries[i] && f->entries[i]->second_mm ? 2 : 1;
        for (unsigned j = 0; j < count; ++j) {
            rotor *r = &f->primary[i][j];
            const uint32_t line_step = r->line_step;
            const float drive = r->drive;
            const float flow = r->flow_cfm;
            *r = previous->primary[i][j];
            r->flow_cfm = flow;
            /* A power cycle restores motor voltage, including AC excitation.
             * A reset without power loss preserves the previous PWM instead. */
            if (previous->unpowered) {
                r->line_step = line_step;
                r->drive = drive;
            }
        }
        if (!previous->unpowered) f->duty[i] = previous->duty[i];
    }
    if (f->enclosure == previous->enclosure) {
        f->cover = previous->cover;
        free(f->room);
        f->room = previous->room;
        previous->room = NULL;
    }
}

void ps_fans_power_cut(ps_fans *f)
{
    if (!f) return;
    f->unpowered = 1;
    memset(f->duty, 0, sizeof(f->duty));
    for (unsigned j = 0; j < f->count; ++j) {
        f->fan[j].drive = 0;
        f->fan[j].line_step = 0;
    }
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
    x += r->dt * (r->drive - slope * x - (1.f - slope + r->drag) * x * x);
    if (!r->drive && x < .002f) x = 0.f;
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

/* Evaluate independent harmonics in batches between motor updates.
 * Keep the recursive noise filters in sample order, separate from the
 * vectorizable pressure and mounting force calculations. */
static void render_rotor(rotor *r, float *air, float *reaction, unsigned n)
{
    float turbulence[CONTROL_FRAMES];
    for (unsigned i = 0; i < n; ++i) {
        r->air += r->air_k * (noise(r) - r->air);
        r->bass += r->bass_k * (r->air - r->bass);
        turbulence[i] = r->air - r->bass;
    }

    /* AC magnetic force varies at twice the line frequency, independent
     * of shaft slip. DC commutation follows the mechanical phase. */
    const uint32_t step = r->step;
    uint32_t phase = r->phase;
    uint32_t blade_phase = phase * r->model.blades;
    const uint32_t blade_step = step * r->model.blades;
    uint32_t pole_phase = r->line_step ? r->line_phase : r->phase * r->poles;
    const uint32_t pole_step = r->line_step ? r->line_step : step * r->poles;
    for (unsigned i = 0; i < n; ++i) {
        phase += step;
        pole_phase += pole_step;
        blade_phase += blade_step;
        const float shaft = wave(phase);
        const float poles = wave(pole_phase);
        const float blade = wave(blade_phase);
        /* Blade wakes modulate both the broadband turbulence and
         * tonal radiation. Shaft imbalance and commutation ripple
         * transmit through the mounting screws to the case. */
        const float wake = turbulence[i] * (1.f + .19f * blade);
        const float tone = blade * (1.f + .12f * shaft);
        air[i] += r->pressure * (wake + r->model.tone * tone + .055f * poles);
        if (reaction)
            reaction[i] += r->pressure * r->model.mount * (shaft + .22f * poles);
    }
    r->phase = phase;
    r->line_phase += n * r->line_step;
}

void ps_fans_render(ps_fans *f, float *mix, float *load, uint32_t frames)
{
    if (!f)
        return;
    for (uint32_t offset = 0; offset < frames; ) {
        if (!f->remaining) {
            for (unsigned j = 0; j < f->count; ++j)
                advance_motor(&f->fan[j]);
            f->remaining = CONTROL_FRAMES;
        }
        const unsigned n = frames - offset < f->remaining ? frames - offset : f->remaining;
        float air[CONTROL_FRAMES] = {0}, reaction[CONTROL_FRAMES] = {0};
        for (unsigned j = 0; j < f->count; ++j)
            render_rotor(&f->fan[j], air, load ? reaction : NULL, n);
        for (unsigned i = 0; i < n; ++i) {
            f->cover += f->cover_k * (air[i] - f->cover);
            float out = f->leak * air[i] + .47f * (1.f - f->leak) * f->cover;
            if (f->room)
                out = (float)ps_room_tick(f->room, out, air[i]);
            if (mix)
                mix[offset + i] += out;
            if (load)
                load[offset + i] += reaction[i];
        }
        f->remaining -= n;
        offset += n;
    }
}
