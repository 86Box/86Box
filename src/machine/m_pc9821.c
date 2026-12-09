/*
 * 86Box experimental NEC PC-9821Ap2 machine definitions.
 *
 * This file carries the machine configuration table, the public device
 * descriptor and the machine entry point. The shared PC-9801 motherboard
 * implementation lives in m_pc98.c.
 */
#include <stdint.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/m_pc98.h>
#include <86box/machine.h>
#include <86box/pc98_rom.h>

static const device_config_t pc9821ap2_config[] = {
    // clang-format off
    {
        .name        = "host_keyboard_layout",
        .description = "Host keyboard mapping",
        .type        = CONFIG_SELECTION,
        .default_int = PC98_HOST_KEYS_NATIVE,
        .selection   = {
            { .description = "PC-98 key positions",            .value = PC98_HOST_KEYS_NATIVE   },
            { .description = "US ANSI symbols (PC-98 keymap)", .value = PC98_HOST_KEYS_US_PC98  },
            { .description = "US ANSI symbols (Plamo Linux)",  .value = PC98_HOST_KEYS_US_PLAMO },
            { .description = ""                                                                 }
        }
    },
    {
        .name        = "odd_line_brightness",
        .description = "Odd raster brightness (200-line mode)",
        .type        = CONFIG_SELECTION,
        .default_int = 0,
        .selection   = {
            { .description = "0% (black)", .value = 0   },
            { .description = "25%",        .value = 25  },
            { .description = "50%",        .value = 50  },
            { .description = "75%",        .value = 75  },
            { .description = "100%",       .value = 100 },
            { .description = ""                         }
        }
    },
    PC98_PC9861K_CONFIG,
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t pc9821ap2_device = {
    .name          = "NEC PC-9821Ap2",
    .internal_name = "pc9821ap2",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = pc9821ap2_config
};

int
machine_pc9821ap2_init(const machine_t *model)
{
    return pc98_machine_init(model, PC98_MODEL_AP2);
}
