/*
 * 86Box experimental NEC PC-9801 series machine definitions.
 *
 * This file carries the per-machine configuration tables, the public device
 * descriptors and the machine entry points. The shared motherboard
 * implementation lives in m_pc98.c.
 */
#include <stdint.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/m_pc98.h>
#include <86box/machine.h>
#include <86box/pc98_rom.h>

/* PC-9801VX */
static const device_config_t pc9801vx_config[] = {
    // clang-format off
    {
        .name        = "host_keyboard_layout",
        .description = "Host keyboard mapping",
        .type        = CONFIG_SELECTION,
        .default_int = PC98_HOST_KEYS_NATIVE,
        .selection   = {
            { .description = "PC-98 key positions",            .value = PC98_HOST_KEYS_NATIVE   }, /* Preserve the original PC-98 key-position mapping. */
            { .description = "US ANSI symbols (PC-98 keymap)", .value = PC98_HOST_KEYS_US_PC98  }, /* Adapt US ANSI symbols for a PC-98 alphanumeric guest keymap. */
            { .description = "US ANSI symbols (Plamo Linux)",  .value = PC98_HOST_KEYS_US_PLAMO }, /* The tested Plamo installer exchanges the grave and tilde positions. */
            { .description = ""                                                                 }
        }
    },
    {
        .name        = "floppy_fixed_ports",
        .description = "Floppy port switching (SW3-1)",
        .type        = CONFIG_SELECTION,
        .default_int = 0,
        .selection   = {
            { .description = "Automatic port exchange", .value = 0 },
            { .description = "Fixed port range",        .value = 1 },
            { .description = ""                                    }
        }
    },
    {
        .name        = "floppy_startup_density",
        .description = "Floppy density preference (SW3-2)",
        .type        = CONFIG_SELECTION,
        .default_int = PC98_FLOPPY_DENSITY_AUTO,
        .selection   = {
            { .description = "From configured drives", .value = PC98_FLOPPY_DENSITY_AUTO },
            { .description = "1 MB (2HD)",             .value = PC98_FLOPPY_DENSITY_HD   },
            { .description = "640 KB (2DD)",           .value = PC98_FLOPPY_DENSITY_DD   },
            { .description = ""                                                          }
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
    {
        .name        = "",
        .description = "Compatibility",
        .type        = CONFIG_ADVANCED
    },
    {
        .name        = "continuous_vrtc",
        .description = "Raise IRQ 2 on every vertical retrace",
        .type        = CONFIG_BINARY,
        .default_int = 1
    },
    {
        .name        = "skip_timer_checks",
        .description = "Skip BIOS timer checks (CPU upgrades)",
        .type        = CONFIG_BINARY,
        .default_int = 0
    },
    {
        .name        = "override_cpu_type",
        .description = "Override CPU type in BDA (0480h)",
        .type        = CONFIG_BINARY,
        .default_int = 0
    },
    {
        .name = "",
        .type = CONFIG_ADVANCED
    },
    {
        .name        = "gdc_clock_fast",
        .description = "Graphics GDC clock (SW2-8)",
        .type        = CONFIG_SELECTION,
        .default_int = 0,
        .selection   = {
            { .description = "2.5 MHz", .value = 0 },
            { .description = "5 MHz",   .value = 1 },
            { .description = ""                    }
        }
    },
    PC98_PC9861K_CONFIG,
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t pc9801vx_device = {
    .name          = "NEC PC-9801VX",
    .internal_name = "pc9801vx",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = pc9801vx_config
};

int
machine_pc9801vx_init(const machine_t *model)
{
    return pc98_machine_init(model, PC98_MODEL_VX);
}

/* PC-9801DA */
static const device_config_t pc9801da_config[] = {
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
        .name        = "initialize_memory_switch",
        .description = "Initialize memory switch on boot (SW3)",
        .type        = CONFIG_BINARY,
        .default_int = 0
    },
    {
        .name        = "onboard_sound",
        .description = "Onboard 26K sound (SW7)",
        .type        = CONFIG_BINARY,
        .default_int = 1
    },
    {
        .name        = "",
        .description = "Compatibility",
        .type        = CONFIG_ADVANCED
    },
    {
        .name        = "continuous_vrtc",
        .description = "Raise IRQ 2 on every vertical retrace",
        .type        = CONFIG_BINARY,
        .default_int = 1
    },
    {
        .name        = "skip_timer_checks",
        .description = "Skip BIOS timer checks (CPU upgrades)",
        .type        = CONFIG_BINARY,
        .default_int = 0
    },
    PC98_PC9861K_CONFIG,
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t pc9801da_device = {
    .name          = "NEC PC-9801DA",
    .internal_name = "pc9801da",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = pc9801da_config
};

int
machine_pc9801da_init(const machine_t *model)
{
    return pc98_machine_init(model, PC98_MODEL_DA);
}

/* PC-9801BX4 */
static const device_config_t pc9801bx4_config[] = {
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

const device_t pc9801bx4_device = {
    .name          = "NEC PC-9801BX4",
    .internal_name = "pc9801bx4",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = pc9801bx4_config
};

int
machine_pc9801bx4_init(const machine_t *model)
{
    if (!bios_only)
        pclog("[PC98] BX4 experimental: running supplied BX4 firmware on legacy "
              "PC-98 peripherals; GD5430, PMC and onboard IDE are not implemented\n");
    return pc98_machine_init(model, PC98_MODEL_BX4);
}
