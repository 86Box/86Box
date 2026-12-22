/* SPDX-License-Identifier: GPL-2.0-or-later
 * Fixed ATA disk power policy. Populated at attachment, never during I/O. */
#ifndef EMU_IDE_POWER_H
#define EMU_IDE_POWER_H
#include <stdint.h>

typedef struct ide_power_profile {
    uint32_t standby[256]; /* Sector Count -> seconds, UINT32_MAX means reserved */
    uint32_t apm[128];     /* Vendor policy for APM levels allowing standby */
    uint8_t  initial_timer;
    uint8_t  initial_apm;
    uint8_t  idle_report;
    uint8_t  sleep_to_standby;
    uint8_t  standard_timer;
} ide_power_profile_t;

#ifdef __cplusplus
extern "C" {
#endif
extern void (*ide_power_load_profile)(const char *id, ide_power_profile_t *profile);
#ifdef __cplusplus
}
#endif
#endif
