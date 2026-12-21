/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Common functions for hardware monitoring chips.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2020 RichardG.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include "cpu.h"
#include <86box/machine.h>
#include <86box/hwm.h>

/* Refer to specific hardware monitor implementations for the meaning of hwm_values. */
hwm_values_t hwm_values;

uint16_t
hwm_get_vcore(void)
{
    /* Determine Vcore for the active CPU. */
    return (cpu_s == NULL) ? 0x0000 : cpu_s->voltage;
}

/* One board owns the shared hardware monitor inputs. Device callbacks
 * only run on the emulation thread. The sound worker has no device
 * pointers and never accesses guest registers directly. */
static struct {
    void *owner;
    unsigned cpu_sensor, tach[3], outputs, active;
    uint8_t saved_temp;
    uint16_t saved_fans[3];
    hwm_fan_control_t control;
} fan_bus;

void
hwm_fan_attach(void *priv, unsigned cpu_sensor, unsigned fan1, unsigned fan2, unsigned fan3,
               unsigned outputs, hwm_fan_control_t control)
{
    if (!priv || cpu_sensor >= 3 || fan1 > HWM_FAN_NONE || fan2 > HWM_FAN_NONE || fan3 > HWM_FAN_NONE)
        return;
    fan_bus.owner = priv;
    fan_bus.cpu_sensor = cpu_sensor;
    fan_bus.tach[0] = fan1;
    fan_bus.tach[1] = fan2;
    fan_bus.tach[2] = fan3;
    fan_bus.control = control;
    /* PSU headers are monitored only. */
    fan_bus.outputs = outputs & ((1u << HWM_FAN_CPU) | (1u << HWM_FAN_CASE)) &
                      ((1u << fan1) | (1u << fan2) | (1u << fan3));
    fan_bus.active = 0;
}

void
hwm_fan_detach(void *priv)
{
    if (fan_bus.owner == priv) {
        hwm_fan_update(0, 0, NULL, NULL);
        memset(&fan_bus, 0, sizeof(fan_bus));
    }
}

unsigned
hwm_fan_capabilities(void)
{
    return fan_bus.outputs;
}

int
hwm_fan_live(void *priv, unsigned pin)
{
    return fan_bus.owner == priv && pin < 3 && (fan_bus.active & (1u << fan_bus.tach[pin]));
}

unsigned
hwm_fan_update(unsigned enabled, uint8_t cpu_c, const uint16_t rpm[3], uint8_t duty[3])
{
    enabled &= 7;
    if (!fan_bus.owner || (!enabled && !fan_bus.active))
        return 0;

    /* Take the snapshot after the board has applied BIOS offsets and
     * disconnected unused headers. Restore it when simulation stops. */
    if (!fan_bus.active) {
        fan_bus.saved_temp = hwm_values.temperatures[fan_bus.cpu_sensor];
        memcpy(fan_bus.saved_fans, hwm_values.fans, sizeof(fan_bus.saved_fans));
    }
    hwm_values.temperatures[fan_bus.cpu_sensor] = enabled ? cpu_c : fan_bus.saved_temp;
    for (unsigned i = 0; i < 3; ++i) {
        unsigned role = fan_bus.tach[i];
        if (role != HWM_FAN_NONE)
            hwm_values.fans[i] = (enabled & (1u << role)) ? rpm[role] : fan_bus.saved_fans[i];
    }
    fan_bus.active = enabled;
    unsigned attached = enabled & fan_bus.outputs;
    if (!attached || !fan_bus.control)
        return 0;
    return attached & fan_bus.control(fan_bus.owner, attached, duty);
}
