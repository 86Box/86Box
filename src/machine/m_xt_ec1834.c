/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the Robotron EC 1834.
 *
 * Authors: Falk Ahlendorf
 *
 *          Copyright 2026 Falk Ahlendorf.
 */
#include <stdint.h>
#include <stdio.h>
#include <wchar.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/ec1834.h>
#include <86box/fdc.h>
#include <86box/fdc_ext.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/pit.h>
#include <86box/rom.h>
#include <86box/video.h>

static const device_config_t ec1834_config[] = {
    // clang-format off
    {
        .name           = "fdc_type",
        .description    = "Floppy disk controller",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "U 8272 D C04 (4 MHz)",       .value = 0 },
            { .description = "U 8272 D C08 (4 and 8 MHz)", .value = 1 },
            { .description = ""                                       }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t ec1834_device = {
    .name          = "Robotron EC 1834",
    .internal_name = "ec1834_device",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = ec1834_config
};

int
machine_xt_ec1834_init(const machine_t *model)
{
    /* Two 8K x 8 EPROMs, dumped as one linear image. The sockets below
       them at F8000h-FBFFFh are empty. */
    int ret = bios_load_linear("roms/machines/ec1834/ec1834_bios_1988-12-09.bin",
                               0x000fc000, 16384, 0);

    if (bios_only || !ret)
        return ret;

    machine_common_init_ex(model, MACHINE_NONSTANDARD_DMA);
    device_add(&dma_i8257_ec1834_device);

    /* Timer channel 1 requests a refresh cycle on DMA channel 0. */
    pit_devs[0].set_out_func(pit_devs[0].data, 1, pit_refresh_timer_xt);

    device_add(&kbc_ec1834_device);

    if (fdc_current[0] == FDC_INTERNAL) {
        device_context(model->device);
        const uintptr_t fdc_type = device_get_config_int("fdc_type");
        device_context_restore();

        device_add_params(&fdc_ec1834_device, (void *) fdc_type);
    }

    if (gfxcard[0] == VID_INTERNAL)
        device_add(&ec1834_col_device);

    return ret;
}
