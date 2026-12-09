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
#include <86box/chipset.h>
#include <86box/m_pc98.h>
#include <86box/machine.h>
#include <86box/pc98_rom.h>
#include <86box/vid_pc98.h>
#include <86box/sound.h>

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
    {
        .name        = "",
        .description = "PC-9861K serial board",
        .type        = CONFIG_ADVANCED
    },
    {
        .name        = "pc9861k_ch2_irq",
        .description = "Channel 2 (COM2) interrupt",
        .type        = CONFIG_SELECTION,
        .default_int = 0,
        .selection   = {
            { .description = "INT0 (IRQ 3)", .value = 0 },
            { .description = "INT1 (IRQ 5)", .value = 1 },
            { .description = "INT2 (IRQ 6)", .value = 2 },
            { .description = "INT3 (IRQ 9)", .value = 3 },
            { .description = ""                         }
        }
    },
    {
        .name        = "pc9861k_ch2_baud",
        .description = "Channel 2 (COM2) bit rate",
        .type        = CONFIG_SELECTION,
        .default_int = 9600,
        .selection   = {
            { .description = "75 bps",    .value = 75    },
            { .description = "150 bps",   .value = 150   },
            { .description = "300 bps",   .value = 300   },
            { .description = "600 bps",   .value = 600   },
            { .description = "1200 bps",  .value = 1200  },
            { .description = "2400 bps",  .value = 2400  },
            { .description = "4800 bps",  .value = 4800  },
            { .description = "9600 bps",  .value = 9600  },
            { .description = "19200 bps", .value = 19200 },
            { .description = "38400 bps", .value = 38400 },
            { .description = ""                          }
        }
    },
    {
        .name        = "pc9861k_ch3_irq",
        .description = "Channel 3 (COM3) interrupt",
        .type        = CONFIG_SELECTION,
        .default_int = 2,
        .selection   = {
            { .description = "INT0 (IRQ 3)",   .value = 0 },
            { .description = "INT41 (IRQ 10)", .value = 1 },
            { .description = "INT5 (IRQ 12)",  .value = 2 },
            { .description = "INT6 (IRQ 13)",  .value = 3 },
            { .description = ""                           }
        }
    },
    {
        .name        = "pc9861k_ch3_baud",
        .description = "Channel 3 (COM3) bit rate",
        .type        = CONFIG_SELECTION,
        .default_int = 9600,
        .selection   = {
            { .description = "75 bps",    .value = 75    },
            { .description = "150 bps",   .value = 150   },
            { .description = "300 bps",   .value = 300   },
            { .description = "600 bps",   .value = 600   },
            { .description = "1200 bps",  .value = 1200  },
            { .description = "2400 bps",  .value = 2400  },
            { .description = "4800 bps",  .value = 4800  },
            { .description = "9600 bps",  .value = 9600  },
            { .description = "19200 bps", .value = 19200 },
            { .description = "38400 bps", .value = 38400 },
            { .description = ""                          }
        }
    },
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

static const device_t pc9821ap2_motherboard_device = {
    .name          = "NEC PC-9821Ap2 motherboard",
    .internal_name = "pc9821ap2_motherboard",
    .flags         = DEVICE_ONBOARD | DEVICE_CBUS,
    .local         = 0,
    .init          = pc98_mb_init,
    .close         = pc98_mb_close,
    .reset         = pc98_mb_reset,
    .available     = NULL,
    .speed_changed = pc98_mb_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

int
machine_pc9821ap2_init(const machine_t *model)
{
    if (!pc9801_video_firmware_available_for_model(PC98_MODEL_AP2))
        return 0;
    if (bios_only)
        return 1;

    void *video = device_add(model->vid_device);
    if (!video)
        return 0;
    device_add_params(&pc9821ap2_motherboard_device, video);
    device_add(&pc9821_cache_device);
    if (model->ide_device)
        device_add(model->ide_device);
    sound_card_current[0] = SOUND_INTERNAL;
    machine_snd           = device_add(model->snd_device);

    return 1;
}
