/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Emulation-thread bridge between guest sensors and the cooling model. */
#include <stdatomic.h>
#include <string.h>
#include <86box/storage_physics.h>
#include <86box/86box.h>
#include <86box/plat.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include "host.h"
#include <86box/device.h>
#include <86box/hwm.h>
#include <86box/cpu_events.h>
#include "thermal.h"
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/machine.h>
#include <86box/video.h>

static atomic_int       fan_tach[PS_FAN_COUNT];
static int              controlled, cpu_control, builtin_fan, sampling;
static uint32_t         fan_frames, last_idle;
static thermal_activity activity;
static ps_heat          heat;

/* Socketed 386 upgrades and later desktop coolers. Use the actual
 * installed package, not the board's list of possible upgrades. */
int
storage_cpu_fan_supported(uint32_t package)
{
    return !!(package & (CPU_PKG_386DX | CPU_PKG_386DX_DESKPRO386 | CPU_PKG_486DLC | CPU_PKG_486BL | CPU_PKG_SOCKET1 | CPU_PKG_SOCKET3 | CPU_PKG_SOCKET3_PC330 | CPU_PKG_SOCKET4 | CPU_PKG_SOCKET5_7 | CPU_PKG_SOCKET8 | CPU_PKG_SLOT1 | CPU_PKG_SLOT2 | CPU_PKG_SOCKET370));
}

/* The integrated coolers run from a fixed supply. See FANS.md for
 * the comparable rotor profiles used where Intel gives no RPM. */
const ps_fan_profile *
storage_cpu_builtin_fan(const char *family)
{
    if (!family)
        return NULL;
    if (!strcmp(family, "pentium_p24t") || !strcmp(family, "pentium_p54c_od5v") ||
        !strcmp(family, "pentium_p54c_od3v") || !strcmp(family, "pentium_p55c_od"))
        return ps_fan_profile_find(PS_FAN_CPU, "486-clip-1992");
    if (!strcmp(family, "pentium2_od"))
        return ps_fan_profile_find(PS_FAN_CPU, "fanp1003ld");
    return NULL;
}

int
storage_fan_rpm(unsigned role)
{
    return role < PS_FAN_COUNT ? atomic_load_explicit(&fan_tach[role], memory_order_relaxed) : 0;
}

void
host_cooling_publish(const ps_cooling *state)
{
    for (unsigned i = 0; i < PS_FAN_COUNT; ++i)
        atomic_store_explicit(&fan_tach[i], state ? state->rpm[i] : 0, memory_order_relaxed);
}

void
storage_physics_sample_cpu(uint32_t address)
{
    if (sampling)
        thermal_sample(&activity, address);
}

/* Resolve board and adapter identities once, after machine_init. */
static float
chipset_heat(void)
{
    switch (machine_get_chipset(machine)) {
        case MACHINE_CHIPSET_INTEL_440BX:
        case MACHINE_CHIPSET_INTEL_440GX:
        case MACHINE_CHIPSET_INTEL_440LX:
        case MACHINE_CHIPSET_INTEL_440ZX:
            return 7.f;
        case MACHINE_CHIPSET_INTEL_430FX:
        case MACHINE_CHIPSET_INTEL_430HX:
        case MACHINE_CHIPSET_INTEL_430VX:
        case MACHINE_CHIPSET_INTEL_430TX:
            return 4.5f;
        case MACHINE_CHIPSET_ALI_ALADDIN_IV_PLUS:
        case MACHINE_CHIPSET_ALI_ALADDIN_V:
            return 5.f;
        default:
            break;
    }
    const int type = machine_get_type(machine);
    return type <= MACHINE_TYPE_286 ? 2.f : type <= MACHINE_TYPE_SOCKET3_4 ? 3.f
        : type < MACHINE_TYPE_SOCKET8                                      ? 5.f
                                                                           : 7.f;
}

static float
graphics_heat(void)
{
    float watts = 0.f;
    for (unsigned i = 0; i < GFXCARD_MAX; ++i)
        watts += video_card_get_heat(gfxcard[i]);
    if (voodoo_enabled)
        watts += config_get_int(voodoo_device.name, "sli", 0) ? 20.f : 10.f;
    return watts;
}

static float
disk_heat(const drive_slot *disks)
{
    float watts = 0.f;
    for (unsigned i = 0; i < HDD_COUNT; ++i) {
        const drive_slot *slot = &disks[i];
        if (!slot->drive)
            continue;
        if (!slot->running) {
            watts += .8f;
            continue;
        }
        const float rpm = slot->config.nominal_rpm;
        watts += slot->bus_kind == PS_ST506 ? 12.f : 2.f + .00065f * rpm;
        if (slot->idle)
            watts += 2.f; /* recent head activity */
    }
    return watts;
}

_Static_assert((int) PS_FAN_CPU == (int) HWM_FAN_CPU && (int) PS_FAN_PSU == (int) HWM_FAN_PSU && (int) PS_FAN_CASE == (int) HWM_FAN_CASE, "Fan roles must match HWM channels");

/* Called on the emulation thread after the preceding mixer block has
 * completed. No worker accesses guest registers or CPU state. */
void
host_cooling_update(ps_fans *fans, const drive_slot *disks, unsigned frames, int trace)
{
    fan_frames += frames;
    if (fan_frames < RATE / 10)
        return;
    const uint32_t idle          = cpu_events.hlt_cycles - last_idle;
    last_idle                    = cpu_events.hlt_cycles;
    const float dt               = (float) fan_frames / RATE;
    fan_frames                   = 0;
    const float cycles_in_window = cpu_s ? cpu_s->rspeed * dt : 0.f;
    const float load             = thermal_load(&activity, idle, cycles_in_window);
    if (!heat.chipset) {
        heat.chipset  = chipset_heat();
        heat.graphics = graphics_heat();
    }
    if (cpu_s) {
        const thermal_point point = thermal_cpu(cpu_s, hwm_get_vcore());
        heat.cpu_idle             = point.idle;
        heat.cpu_active           = point.active;
    }
    heat.disks = disk_heat(disks);

    ps_cooling sample;
    ps_fans_sample(fans, &sample);
    host_cooling_publish(&sample);
    /* The package fan has no tach lead on the motherboard header. */
    if (builtin_fan)
        sample.rpm[PS_FAN_CPU] = 0;
    uint8_t duty[PS_FAN_COUNT] = { 0 };
    /* Signed, whole-degree temperature sensors saturate on fan failure. */
    const uint8_t cpu_c  = sample.cpu_c >= 127.f ? 127 : (uint8_t) (sample.cpu_c + .5f);
    unsigned      manual = hwm_fan_update(sample.enabled, cpu_c, sample.rpm, duty);
    manual &= (1u << PS_FAN_CPU) | (1u << PS_FAN_CASE);
    if (cpu_control == FAN_THERMISTOR)
        manual &= ~(1u << PS_FAN_CPU);
    if (cpu_control == FAN_FIXED || (cpu_control == FAN_MOTHERBOARD && !(manual & (1u << PS_FAN_CPU)))) {
        manual |= 1u << PS_FAN_CPU;
        duty[PS_FAN_CPU] = 255;
    }
    ps_fans_control_heat(fans, dt, load, manual, duty, &heat);
    if (trace)
        always_log("Cooling load %.3f CPU %.2f C case %.2f C rpm %u/%u/%u duty %u/%u/%u manual %u W idle/active %.2f/%.2f chipset/GPU/HDD %.2f/%.2f/%.2f\n",
                   load, sample.cpu_c, sample.case_c, storage_fan_rpm(PS_FAN_CPU), sample.rpm[1], sample.rpm[2],
                   sample.duty[0], sample.duty[1], sample.duty[2], manual, heat.cpu_idle, heat.cpu_active,
                   heat.chipset, heat.graphics, heat.disks);
}

void
host_cooling_start(ps_fans *fans)
{
    controlled  = fans != NULL;
    heat        = (ps_heat) { 0 };
    activity    = (thermal_activity) { 0 };
    builtin_fan = cpu_f && storage_cpu_builtin_fan(cpu_f->internal_name);
    cpu_control = builtin_fan ? FAN_FIXED : fan_control;
    fan_frames  = 0;
    last_idle   = cpu_events.hlt_cycles;
    sampling    = controlled;
}

void
host_cooling_cut_power(ps_fans *fans)
{
    sampling = 0;
    ps_fans_power_cut(fans);
}

void
host_cooling_close(void)
{
    if (controlled) {
        uint16_t rpm[PS_FAN_COUNT]  = { 0 };
        uint8_t  duty[PS_FAN_COUNT] = { 0 };
        hwm_fan_update(0, 0, rpm, duty);
        controlled = 0;
    }
    sampling = 0;
    host_cooling_publish(NULL);
}
