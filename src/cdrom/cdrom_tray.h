/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef EMU_CDROM_TRAY_H
#define EMU_CDROM_TRAY_H

#include <stdint.h>

/* State of the mechanism, independent of the currently selected image. */
int cdrom_tray_moving(uint8_t id);
int cdrom_tray_open(uint8_t id);

#endif
