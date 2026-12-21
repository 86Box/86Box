/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef EMU_SPD_PROFILE_H
#define EMU_SPD_PROFILE_H

#include <stdint.h>
#include <86box/spd.h>

#ifdef __cplusplus
extern "C" {
#endif

enum spd_result {
    SPD_OK, SPD_BAD_CHECKSUM, SPD_BAD_TYPE, SPD_BAD_WIDTH, SPD_BAD_SIZE
};

void spd_build_module(spd_t *module, int board, int ecc, uint8_t ram_type, uint16_t mb);
int  spd_read_dump(const char *section, uint8_t slot, uint8_t *data);
int  spd_apply_dump(spd_t *module, const uint8_t *data);

#ifdef __cplusplus
}
#endif
#endif
