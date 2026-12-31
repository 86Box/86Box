/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Optional microcode ROM loader for uPD7220 and uPD7220A boards.
 *
 * Authors: BlueRain-debug.
 *          mika-sc.
 *
 *          Copyright 2026 BlueRain-debug.
 *          Copyright 2026 mika-sc.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef EMU_VID_UPD7220_ROM_H
#define EMU_VID_UPD7220_ROM_H

#include <86box/vid_upd7220.h>

#define UPD7220_ROM_PATH "roms/video/upd7220/upd7220.bin"
#define UPD7220_MICROCODE_CONFIG                 \
    { .name        = "gdc_microcode",            \
      .description = "Use GDC microcode",        \
      .type        = CONFIG_BINARY,              \
      .default_int = 0 }

static const device_config_t upd7220_config[] = {
    UPD7220_MICROCODE_CONFIG,
    { .name = "", .type = CONFIG_END }
};

static void
upd7220_configure_microcode(upd7220_t *first, upd7220_t *second)
{
    if (first->model == upd72020 || !device_get_config_int("gdc_microcode"))
        return;

    uint8_t rom[UPD7220_ROM_SIZE];
    FILE   *fp = rom_fopen(UPD7220_ROM_PATH, "rb");
    if (fp) {
        bool valid = fread(rom, 1, sizeof(rom), fp) == sizeof(rom) && fgetc(fp) == EOF && !ferror(fp);
        fclose(fp);
        if (valid && upd7220_set_microcode(first, rom, sizeof(rom))) {
            if (!second || upd7220_set_microcode(second, rom, sizeof(rom))) {
                always_log("GDC: using microcode from %s\n", UPD7220_ROM_PATH);
                return;
            }
            upd7220_set_microcode(first, NULL, 0);
        }
    }
    always_log("GDC: missing or invalid %s, using high-level command processor\n", UPD7220_ROM_PATH);
}

#endif
