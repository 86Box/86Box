/*
 * 86Box experimental NEC PC-9821Ap2 and PC-9821An machine definitions.
 *
 * This file carries the machine configuration table, the public device
 * descriptor and the machine entry point. The shared PC-9801 motherboard
 * initialization lives in m_pc98.c.
 */
#include <stdint.h>
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/chipset.h>
#include <86box/m_pc98.h>
#include <86box/plat_unused.h>
#include <86box/nec_pc98.h>
#include <86box/machine.h>
#include <86box/pc98_rom.h>
#include <86box/vid_pc98.h>
#include <86box/sound.h>

static const device_config_t pc9821ap2_config[] = {
    // clang-format off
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
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

int
machine_pc9821ap2_init(const machine_t *model)
{
    if (!device_available(model->vid_device))
        return 0;
    if (bios_only)
        return 1;

    /* The chipset's ROM windows go below the video and onboard IDE mappings. */
    nec_pc98_t *chipset = (nec_pc98_t *) device_add(&pc9821ap2_chipset_device);
    if (!chipset)
        return 0;
    void *video = device_add(model->vid_device);
    if (!video)
        return 0;
    nec_pc98_attach_video(chipset, video);
    device_add_params(&pc9821ap2_motherboard_device, chipset);
    device_add(&pc9821_cache_device);
    if (model->ide_device)
        device_add(model->ide_device);
    sound_card_current[0] = SOUND_INTERNAL;
    machine_snd           = device_add(model->snd_device);

    return 1;
}

/* PC-9821An (98MATE A, May 1994): the Ap2's board in the same case with a
 * Pentium 90 (60 MHz x 1.5, i82497 cache controller, 256 KiB write-back L2)
 * and no PCI.  It differs from the Ap2 in pc98_features() only by its DRAM
 * decoding, and has its own firmware, NVR and SDIP files.  Its getitf98 banks follow the Ap2's logical
 * layout, with the IDE BIOS in bank 3; that IDE BIOS uses the Ap2's ports and
 * differs only by 32-bit sector arithmetic (drives up to 4.56 GB).  Not
 * modelled: the 82497 and its L2 beyond the ITF's cache test, and ITF
 * revision 0.51 (PnP), which has not been dumped.  See
 * doc/specifications/pc98-an-experimental.md. */
static const device_config_t pc9821an_config[] = {
    // clang-format off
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
    /* Off: the new-core K6s pass the ITF's cache test (pc9821_cache.c). */
    {
        .name        = "k6_cache_error",
        .description = "Cache error with newer AMD K6 CPUs",
        .type        = CONFIG_BINARY,
        .default_int = 1
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t pc9821an_device = {
    .name          = "NEC PC-9821An",
    .internal_name = "pc9821an",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = pc9821an_config
};

static const device_t pc9821an_motherboard_device = {
    .name          = "NEC PC-9821An motherboard",
    .internal_name = "pc9821an_motherboard",
    .flags         = DEVICE_ONBOARD | DEVICE_CBUS,
    .local         = 0,
    .init          = pc98_mb_init,
    .close         = pc98_mb_close,
    .reset         = pc98_mb_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

/* The PC-9821An's bus runs at 60 MHz whatever CPU is fitted. */
void
machine_pc9821an_cpu_board(UNUSED(int m), machine_cpu_board_t *board)
{
    board->bus = 60000000;
}

int
machine_pc9821an_init(const machine_t *model)
{
    if (!device_available(model->vid_device))
        return 0;
    if (bios_only)
        return 1;

    pclog("[PC98] An: Ap2 board model with the An's firmware\n");

    /* The chipset's ROM windows go below the video and onboard IDE mappings. */
    nec_pc98_t *chipset = (nec_pc98_t *) device_add(&pc9821an_chipset_device);
    if (!chipset)
        return 0;
    void *video = device_add(model->vid_device);
    if (!video)
        return 0;
    nec_pc98_attach_video(chipset, video);
    device_add_params(&pc9821an_motherboard_device, chipset);
    device_add(&pc9821an_cache_device);
    if (model->ide_device)
        device_add(model->ide_device);
    sound_card_current[0] = SOUND_INTERNAL;
    machine_snd           = device_add(model->snd_device);

    return 1;
}
