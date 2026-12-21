/* SPDX-License-Identifier: GPL-2.0-or-later
 * Reference operating points for the cooling adapter. See physical/FANS.md.
 * Numbers represent an estimated active envelope, not measured TDP bins. */
#ifndef EMU_STORAGE_THERMAL_H
#define EMU_STORAGE_THERMAL_H
#include <math.h>
#include <stdint.h>
#include "../cpu/cpu_table.h"

typedef struct {
    float mhz, volts, idle, active;
} thermal_point;

static inline thermal_point
thermal_reference(const CPU *c)
{
    switch (c->cpu_type) {
        case CPU_8088: case CPU_8086: case CPU_8086_MAZOVIA:
            return (thermal_point){ 5, 5, .65f, 1.7f };
        case CPU_80C88: case CPU_V20: case CPU_V30:
            return (thermal_point){ 8, 5, .15f, .8f };
        case CPU_188: case CPU_186: case CPU_286:
            return (thermal_point){ 12, 5, .8f, 2.8f };
        case CPU_386SX: case CPU_IBM386SLC:
            return (thermal_point){ 20, 5, .65f, 2.1f };
        case CPU_386DX: case CPU_RAPIDCAD:
            return (thermal_point){ 33, 5, 1, 3.5f };
        case CPU_486SLC: case CPU_486DLC: case CPU_IBM486SLC: case CPU_IBM486BL:
        case CPU_i486SX: case CPU_Am486SX: case CPU_Cx486S: case CPU_i486SX_SLENH:
            return (thermal_point){ 33, 5, .8f, 3.3f };
        case CPU_i486DX: case CPU_Am486DX: case CPU_Cx486DX: case CPU_i486DX_SLENH:
        case CPU_Am486DXL: case CPU_ENH_Am486DX: case CPU_Cx5x86: case CPU_STPC:
            if (c->voltage && c->voltage < 4000) return (thermal_point){ 100, 3.3f, .6f, 5 };
            return (thermal_point){ 66, 5, 1, 7 };
        case CPU_P24T: return (thermal_point){ 83, 5, 2, 14 };
        case CPU_PENTIUM:
            if (c->voltage >= 4500 && c->rspeed <= 66666667)
                return (thermal_point){ 66, 5, 4, 16 };
            return (thermal_point){ 100, 3.3f, 1.4f, 10.1f };
        case CPU_PENTIUMMMX: return (thermal_point){ 233, 2.8f, 2, 17 };
        case CPU_WINCHIP: case CPU_WINCHIP2: return (thermal_point){ 200, 3.3f, 1.4f, 12 };
        case CPU_Cx6x86: case CPU_Cx6x86L: case CPU_Cx6x86MX:
            return (thermal_point){ 150, 3.3f, 3, 21 };
        case CPU_CxGX1: return (thermal_point){ 233, 2.9f, 2, 9 };
        case CPU_K5: case CPU_5K86: return (thermal_point){ 100, 3.52f, 3, 14 };
        case CPU_K6: return (thermal_point){ 233, 3.2f, 3, 28 };
        case CPU_K6_2: case CPU_K6_2C: return (thermal_point){ 350, 2.2f, 3, 19 };
        case CPU_K6_3: return (thermal_point){ 450, 2.4f, 4, 30 };
        case CPU_K6_2P: case CPU_K6_3P: return (thermal_point){ 500, 2, 2, 18 };
        case CPU_CYRIX3S: return (thermal_point){ 600, 1.9f, 1, 11 };
        case CPU_PENTIUMPRO: return (thermal_point){ 200, 3.3f, 6, 35 };
        case CPU_PENTIUM2: return (thermal_point){ 300, 2.8f, 5, 43 };
        case CPU_PENTIUM2D: return (thermal_point){ 450, 2, 4, 27.1f };
        default: return (thermal_point){ 100, 3.3f, 1.5f, 10 };
    }
}

static inline thermal_point
thermal_cpu(const CPU *cpu, unsigned millivolts)
{
    thermal_point p = thermal_reference(cpu);
    /* OverDrive modules have a regulator between the socket and core. */
    if (cpu->cpu_type == CPU_PENTIUM && cpu->rspeed > 66666667 && millivolts >= 4500)
        millivolts = 3300;
    if (cpu->cpu_type == CPU_PENTIUMMMX && millivolts > 3100)
        millivolts = 2800;
    const float ratio = millivolts ? millivolts / (1000.f * p.volts) : 1.f;
    const float frequency = cpu->rspeed / (1.e6f * p.mhz);
    const float dynamic = (p.active - p.idle) * ratio * ratio * frequency;
    p.idle *= ratio;
    p.active = p.idle + dynamic;
    return p;
}

/* Sample at guest block boundaries, never per instruction. Treat sustained
 * execution within a tiny loop as reduced switching, never as a halted CPU. */
typedef struct {
    uint32_t last, samples, repeated;
} thermal_activity;

static inline void
thermal_sample(thermal_activity *a, uint32_t address)
{
    if (a->samples && (address - a->last + 32u) < 65u) ++a->repeated;
    a->last = address;
    ++a->samples;
}

static inline float
thermal_load(thermal_activity *a, uint32_t idle, float cycles)
{
    float busy = cycles > idle ? 1.f - idle / cycles : 0.f;
    if (a->samples >= 8) {
        const float fraction = (float)a->repeated / (a->samples - 1);
        if (fraction > .75f) busy *= 1.f - (fraction - .75f);
    }
    a->samples = a->repeated = 0;
    return busy;
}
#endif
