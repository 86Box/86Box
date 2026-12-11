/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NEC PC-98 Window Accelerator Board model selection.
 *
 * Authors: BlueRain, <bluerain.debug@gmail.com>
 *
 *          Copyright 2026 BlueRain.
 */
#include <stdint.h>
#include <stdlib.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/vid_pc98_wab.h>
#include <86box/plat_unused.h>

typedef struct pc98_wab_t {
    const device_t *device;
    void           *gpu;
} pc98_wab_t;

int
pc98_wab_supports_a2(int machine_id)
{
    return machine_id == machine_get_machine_from_internal_name("pc9821ap2");
}

static void *
pc98_wab_init(UNUSED(const device_t *info))
{
    pc98_wab_t *wab = calloc(1, sizeof(*wab));

    int model = device_get_config_int("model");
    if (model == PC98_WAB_A2 && pc98_wab_supports_a2(machine))
        wab->device = &pc9821a_e11_device;
    else if (model == PC98_WAB_B)
        wab->device = &pc98_wab_b_device;
    else
        wab->device = &pc98_wab_b3_device;
    /* Keep the common configuration context while initializing the GPU. */
    wab->gpu = wab->device->init(wab->device);
    if (!wab->gpu) {
        free(wab);
        return NULL;
    }
    return wab;
}

static void
pc98_wab_close(void *priv)
{
    pc98_wab_t *wab = priv;

    wab->device->close(wab->gpu);
    free(wab);
}

static void
pc98_wab_reset(void *priv)
{
    pc98_wab_t *wab = priv;

    wab->device->reset(wab->gpu);
}

static void
pc98_wab_speed_changed(void *priv)
{
    pc98_wab_t *wab = priv;

    wab->device->speed_changed(wab->gpu);
}

static void
pc98_wab_force_redraw(void *priv)
{
    pc98_wab_t *wab = priv;

    wab->device->force_redraw(wab->gpu);
}

static const device_config_t pc98_wab_config[] = {
    {
        .name        = "model",
        .description = "Model",
        .type        = CONFIG_SELECTION,
        .default_int = PC98_WAB_B3,
        .selection   = {
            { .description = "[C-BUS] NEC Window Accelerator Board B (PC-9801-85, S3 86c928)", .value = PC98_WAB_B },
            { .description = "[C-BUS] NEC Window Accelerator Board B3 (PC-9801-96, Cirrus Logic GD5428)", .value = PC98_WAB_B3 },
            { .description = "[MATE Local] NEC Window Accelerator Board A2 (PC-9821A-E11, Matrox MGA-II)", .value = PC98_WAB_A2 },
            { .description = "" }
        }
    },
    {
        .name        = "vram_addr",
        .description = "B3 VRAM window address (SW1-1, SW1-2)",
        .type        = CONFIG_SELECTION,
        .default_int = 0,
        .selection   = {
            { .description = "F00000-F0FFFF", .value = 0 },
            { .description = "F20000-F2FFFF", .value = 1 },
            { .description = "F40000-F4FFFF", .value = 2 },
            { .description = "F60000-F6FFFF", .value = 3 },
            { .description = "" }
        }
    },
    { .name = "", .type = CONFIG_END }
};

const device_t pc98_wab_device = {
    .name          = "PC-98 Window Accelerator Board",
    .internal_name = "pc98_wab",
    .flags         = DEVICE_CBUS,
    .local         = 0,
    .init          = pc98_wab_init,
    .close         = pc98_wab_close,
    .reset         = pc98_wab_reset,
    .available     = NULL,
    .speed_changed = pc98_wab_speed_changed,
    .force_redraw  = pc98_wab_force_redraw,
    .config        = pc98_wab_config
};
