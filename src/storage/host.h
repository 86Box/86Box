/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef EMU_STORAGE_HOST_H
#define EMU_STORAGE_HOST_H

#include "physical/physical_storage.h"
#include <86box/hdd.h>

enum { RATE      = 48000,
       BLOCK     = 960,
       FDD_COUNT = 8,
       HDD_COUNT = HDD_NUM,
       CD_COUNT  = MEDIA_MAX_DRIVES };
typedef struct {
    ps_drive *drive;
    ps_config config;
    uint32_t  idle, generation;
    unsigned  rendered, bus_kind, last_controller, toc_tracks;
    double    position;
    int       running, muted, floppy_rpm, loading_known;
    unsigned  last_lines;
} drive_slot;

/* Called on the emulation thread with the mixer idle. */
void host_cooling_start(ps_fans *fans);
void host_cooling_close(void);
void host_cooling_publish(const ps_cooling *state);
void host_cooling_cut_power(ps_fans *fans);
void host_cooling_update(ps_fans *fans, const drive_slot *disks, unsigned frames, int trace);

void host_motors_preserve(drive_slot *slots, int power_cut, int hardware_change, unsigned frame);
void host_motors_restore(drive_slot *slots, int enabled, int trace);
void host_motors_close(void);
int  host_motor_bind(drive_slot *slot, unsigned id, const char *path, unsigned bus,
                     unsigned preset, unsigned profile, unsigned rpm, int trace);
void host_drive_advance(drive_slot *slot, unsigned end);

#endif
