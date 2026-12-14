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
#include <86box/chipset.h>
#include <86box/m_pc98.h>
#include <86box/machine.h>
#include <86box/pci.h>
#include <86box/pic.h>
#include <86box/pc98_log.h>
#include <86box/pc98_rom.h>
#include <86box/vid_pc98.h>
#include <86box/sound.h>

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
    /* Keep the keyboard setting first so machine_available() also checks
       the shared font ROMs and the exact sizes of the VX firmware files. */
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "yll",
        /* Low pair (even, odd), then high pair (even, odd) including ITF. */
        .bios           = {
            {
                .name          = "YLL (1986)",
                .internal_name = "yll",
                .bios_type     = BIOS_INTERLEAVED,
                .files_no      = 4,
                .size          = 0x20000,
                .files         = {
                    "roms/machines/pc9801vx/nec_d27c256d-15_cpu_extboard_yll01.bin",
                    "roms/machines/pc9801vx/nec_d27c256d-15_cpu_extboard_yll03.bin",
                    "roms/machines/pc9801vx/nec_d27c256d-15_cpu_extboard_yll02.bin",
                    "roms/machines/pc9801vx/nec_d27c256d-15_cpu_extboard_yll04.bin"
                }
            },
            {
                .name          = "APC (1987, APC01/03/05/07)",
                .internal_name = "apc_1357",
                .bios_type     = BIOS_INTERLEAVED,
                .files_no      = 4,
                .size          = 0x20000,
                .files         = {
                    "roms/machines/pc9801vx/apc03.bin", "roms/machines/pc9801vx/apc07.bin",
                    "roms/machines/pc9801vx/apc01.bin", "roms/machines/pc9801vx/apc05.bin"
                }
            },
            {
                .name          = "APC (1987, APC02/04/06/08, EGC)",
                .internal_name = "apc_2468",
                .bios_type     = BIOS_INTERLEAVED,
                .files_no      = 4,
                .size          = 0x20000,
                .files         = {
                    "roms/machines/pc9801vx/apc04.bin", "roms/machines/pc9801vx/apc08.bin",
                    "roms/machines/pc9801vx/apc02.bin", "roms/machines/pc9801vx/apc06.bin"
                }
            },
            { .files_no = 0 }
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
        .description = "Channel 2 (COM2) bit rate (bps)",
        .type        = CONFIG_SELECTION,
        .default_int = 9600,
        .selection   = {
            { .description = "75",   .value = 75    },
            { .description = "150",  .value = 150   },
            { .description = "300",  .value = 300   },
            { .description = "600",  .value = 600   },
            { .description = "1200", .value = 1200  },
            { .description = "2400", .value = 2400  },
            { .description = "4800", .value = 4800  },
            { .description = "9600", .value = 9600  },
            { .description = "19200",.value = 19200 },
            { .description = "38400",.value = 38400 },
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
        .description = "Channel 3 (COM3) bit rate (bps)",
        .type        = CONFIG_SELECTION,
        .default_int = 9600,
        .selection   = {
            { .description = "75",   .value = 75    },
            { .description = "150",  .value = 150   },
            { .description = "300",  .value = 300   },
            { .description = "600",  .value = 600   },
            { .description = "1200", .value = 1200  },
            { .description = "2400", .value = 2400  },
            { .description = "4800", .value = 4800  },
            { .description = "9600", .value = 9600  },
            { .description = "19200",.value = 19200 },
            { .description = "38400",.value = 38400 },
            { .description = ""                          }
        }
    },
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

static const device_t pc9801vx_motherboard_device = {
    .name          = "NEC PC-9801VX motherboard",
    .internal_name = "pc9801vx_motherboard",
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
machine_pc9801vx_init(const machine_t *model)
{
    if (!pc9801_video_firmware_available_for_model(PC98_MODEL_VX))
        return 0;
    if (bios_only)
        return 1;

    void *video = device_add(model->vid_device);
    if (!video)
        return 0;
    device_add_params(&pc9801vx_motherboard_device, video);
    if (model->ide_device)
        device_add(model->ide_device);
    if ((sound_card_current[0] == SOUND_INTERNAL) && (machine_get_snd_device(machine) != NULL))
        machine_snd = device_add(machine_get_snd_device(machine));

    return 1;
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
        .description = "Onboard FM sound (SW7)",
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
        .description = "Channel 2 (COM2) bit rate (bps)",
        .type        = CONFIG_SELECTION,
        .default_int = 9600,
        .selection   = {
            { .description = "75",   .value = 75    },
            { .description = "150",  .value = 150   },
            { .description = "300",  .value = 300   },
            { .description = "600",  .value = 600   },
            { .description = "1200", .value = 1200  },
            { .description = "2400", .value = 2400  },
            { .description = "4800", .value = 4800  },
            { .description = "9600", .value = 9600  },
            { .description = "19200",.value = 19200 },
            { .description = "38400",.value = 38400 },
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
        .description = "Channel 3 (COM3) bit rate (bps)",
        .type        = CONFIG_SELECTION,
        .default_int = 9600,
        .selection   = {
            { .description = "75",   .value = 75    },
            { .description = "150",  .value = 150   },
            { .description = "300",  .value = 300   },
            { .description = "600",  .value = 600   },
            { .description = "1200", .value = 1200  },
            { .description = "2400", .value = 2400  },
            { .description = "4800", .value = 4800  },
            { .description = "9600", .value = 9600  },
            { .description = "19200",.value = 19200 },
            { .description = "38400",.value = 38400 },
            { .description = ""                          }
        }
    },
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

static const device_t pc9801da_motherboard_device = {
    .name          = "NEC PC-9801DA motherboard (experimental)",
    .internal_name = "pc9801da_motherboard",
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
machine_pc9801da_init(const machine_t *model)
{
    if (!pc9801_video_firmware_available_for_model(PC98_MODEL_DA))
        return 0;
    if (bios_only)
        return 1;

    void *video = device_add(model->vid_device);
    if (!video)
        return 0;
    void *motherboard = device_add_params(&pc9801da_motherboard_device, video);
    if (model->ide_device)
        device_add(model->ide_device);

    /* Slot 1 is fixed onboard hardware. The front DIP SW7 is the
     * physical onboard-sound disconnect; System Setup only owns the
     * software sound BIOS/interrupt options. */
    if (sound_card_current[0] > SOUND_INTERNAL)
        pclog("[PC98] DA: slot 1 is onboard-only, ignoring configured card\n");
    sound_card_current[0] = SOUND_INTERNAL;

    if (machine_get_config_int("onboard_sound")) {
        pc98_26k_set_internal_irq(3);
        machine_snd = device_add(&pc98_26k_internal_device);
        if (motherboard != NULL)
            pc98_26k_set_internal_bios(!(pc98_mb_sdip(motherboard, 0) & 0x02u));
    } else {
        pc98_log("[PC98] DA: onboard sound disconnected by front DIP SW7\n");
    }

    return 1;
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
        .description = "Channel 2 (COM2) bit rate (bps)",
        .type        = CONFIG_SELECTION,
        .default_int = 9600,
        .selection   = {
            { .description = "75",   .value = 75    },
            { .description = "150",  .value = 150   },
            { .description = "300",  .value = 300   },
            { .description = "600",  .value = 600   },
            { .description = "1200", .value = 1200  },
            { .description = "2400", .value = 2400  },
            { .description = "4800", .value = 4800  },
            { .description = "9600", .value = 9600  },
            { .description = "19200",.value = 19200 },
            { .description = "38400",.value = 38400 },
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
        .description = "Channel 3 (COM3) bit rate (bps)",
        .type        = CONFIG_SELECTION,
        .default_int = 9600,
        .selection   = {
            { .description = "75",   .value = 75    },
            { .description = "150",  .value = 150   },
            { .description = "300",  .value = 300   },
            { .description = "600",  .value = 600   },
            { .description = "1200", .value = 1200  },
            { .description = "2400", .value = 2400  },
            { .description = "4800", .value = 4800  },
            { .description = "9600", .value = 9600  },
            { .description = "19200",.value = 19200 },
            { .description = "38400",.value = 38400 },
            { .description = ""                          }
        }
    },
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

static const device_t pc9801bx4_motherboard_device = {
    .name          = "NEC PC-9801BX4 legacy motherboard (experimental)",
    .internal_name = "pc9801bx4_motherboard",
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
machine_pc9801bx4_init(const machine_t *model)
{
    pc98_board_variant = PC98_VARIANT_BX4;
    if (!bios_only)
        pclog("[PC98] BX4 experimental: running supplied BX4 firmware; PMC is not "
              "implemented; onboard IDE uses the Ap2 model\n");
    if (!pc9801_video_firmware_available_for_model(PC98_MODEL_BX4))
        return 0;
    if (bios_only)
        return 1;

    /* Internal PCI bus (no slots): mechanism #1 at CF8h/CFCh for the bank-0
     * PCI BIOS, with the host bridge and the onboard GD5430 as its only
     * devices.  It must exist before the video device adds the GD5430.  The
     * device numbers are not known; the PCI BIOS scans every one. */
    pci_init(PCI_CONFIG_TYPE_1 | PCI_NO_IRQ_STEERING);
    /* pci_init() marks the PIC as PCI-attached, which rejects ICW1 values with
     * bits 7-5 set; the PC-98 BIOS's PIC programming predates that rule. */
    pic_set_pci_flag(0);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x0a, PCI_CARD_VIDEO, 1, 2, 3, 4);
    device_add(&nec_bx4_pci_device);

    void *video = device_add(model->vid_device);
    if (!video)
        return 0;
    device_add_params(&pc9801bx4_motherboard_device, video);
    device_add(&pc9801bx4_cache_device);
    if (model->ide_device)
        device_add(model->ide_device);
    if ((sound_card_current[0] == SOUND_INTERNAL) && (machine_get_snd_device(machine) != NULL))
        machine_snd = device_add(machine_get_snd_device(machine));

    return 1;
}

/* PC-9821Xe10: the BX4's firmware (the same eight flash banks) on a board
 * without a PCI bus or onboard GD5430, an Am486DX4 that resets with the DX2
 * signature 0432h, the 063Dh strap that makes the ITF call it a DX4, and a
 * 2nd CCU.  Measured on a real machine by the MiSTer PC-9821 core
 * (github.com/doublej472/MiSTer_PC9821, docs/user/hardware.md,
 * docs/pc9821-port-status.md, docs/probes/PORTS.TXT). */
const device_t pc9821xe10_device = {
    .name          = "NEC PC-9821Xe10",
    .internal_name = "pc9821xe10",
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

static const device_t pc9821xe10_motherboard_device = {
    .name          = "NEC PC-9821Xe10 motherboard (experimental)",
    .internal_name = "pc9821xe10_motherboard",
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

/* Whether COM slot port (0-based) has a serial port behind it on PC-98
 * machine m: COM1 is the built-in 8251, COM2 and COM3 the two channels of a
 * PC-9861K board, and COM4 the PC-9821Xe10's 2nd CCU (m_pc98.c), which no
 * other board has.  The Ports settings grey out the rest. */
int
machine_pc98_com_available(int m, int port)
{
    if ((port >= 0) && (port < 3))
        return 1;
    return (port == 3) && (machines[m].init == machine_pc9821xe10_init);
}

/* Whether PC-98 machine m has a keyboard with host-driven NUM, CAPS and
 * KANA LEDs: only the 486 boards answer the 9Dh LED command (m_pc98.c). */
int
machine_pc98_has_kbd_leds(int m)
{
    return (machines[m].init == machine_pc9801bx4_init) || (machines[m].init == machine_pc9821xe10_init) ||
           (machines[m].init == machine_pc9821ap2_init);
}

int
machine_pc9821xe10_init(const machine_t *model)
{
    pc98_board_variant = PC98_VARIANT_XE10;
    if (!bios_only)
        pclog("[PC98] Xe10 experimental: running supplied Xe10 firmware; PMC is not "
              "implemented\n");
    if (!pc9801_video_firmware_available_for_model(PC98_MODEL_BX4))
        return 0;
    if (bios_only)
        return 1;

    /* No PCI bus: 0CF8h-0CFFh float, and the BIOS then takes its non-PCI IDE
     * path (the MiSTer core removed a host bridge for that reason). */
    void *video = device_add(model->vid_device);
    if (!video)
        return 0;
    device_add_params(&pc9821xe10_motherboard_device, video);
    device_add(&pc9801bx4_cache_device);
    if (model->ide_device)
        device_add(model->ide_device);
    if ((sound_card_current[0] == SOUND_INTERNAL) && (machine_get_snd_device(machine) != NULL))
        machine_snd = device_add(machine_get_snd_device(machine));

    return 1;
}
