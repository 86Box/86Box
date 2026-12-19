/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <wchar.h>

#include <86box/device.h>

static device_context_t context;

void
test_input_route_device(const device_t *device, int instance)
{
    context.dev = device;
    context.instance = instance;
}

const device_context_t *
device_context_get_owner(void)
{
    return &context;
}

const device_t *
device_context_get_device(void)
{
    return context.dev;
}

int
device_get_instance(void)
{
    return context.instance;
}
