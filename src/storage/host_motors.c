/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Preserve mechanical state across controller reset and power cycling. */
#include <stdlib.h>
#include <string.h>
#include <86box/storage_physics.h>
#include <86box/86box.h>
#include <86box/plat.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include "host.h"
#include "physical/ps_optical_signal.h"

/* A board reset drops controller and image handles, not spindle power.
 * Keep only the mechanical object between sound_close and hdd_audio_reset.
 * The identity was captured at attachment, before Settings could edit it. */
static struct powered_hdd {
    char      *path;
    unsigned   bus, preset, profile, rpm, enclosure;
    drive_slot saved;
} powered[HDD_COUNT];

static drive_slot coasting_media[FDD_COUNT + CD_COUNT];

static int
spinning(const drive_slot *slot)
{
    ps_state state;
    return slot->drive && ps_get_state(slot->drive, &state) && state.rpm > 1.;
}

void
host_motors_preserve(drive_slot *slots, int power_cut, int hardware_change, unsigned frame)
{
    if (power_cut && !hardware_change) {
        /* Removable mechanisms coast until the new controller asserts its
         * motor line. Discard old read requests and their completion IDs. */
        for (unsigned i = 0; i < FDD_COUNT + CD_COUNT; i++) {
            drive_slot *slot = &slots[i < FDD_COUNT ? i : i + HDD_COUNT];
            if (!spinning(slot))
                continue;
            if (i >= FDD_COUNT)
                ps_optical_observe(slot->drive, NULL);
            slot->generation = slot->rendered = 0;
            slot->floppy_rpm                  = 0;
            coasting_media[i]                 = *slot;
            slot->drive                       = NULL;
        }
    }
    for (unsigned i = 0; i < HDD_COUNT; i++) {
        drive_slot *slot = &slots[FDD_COUNT + i];
        if (!powered[i].path || !slot->drive)
            continue;
        if (power_cut ? !spinning(slot) : !slot->running)
            continue;
        if (!power_cut)
            host_drive_advance(slot, frame);
        powered[i].saved = *slot;
        slot->drive      = NULL;
    }
}

int
host_motor_bind(drive_slot *slot, unsigned id, const char *path, unsigned bus,
                unsigned preset, unsigned profile, unsigned rpm, int trace)
{
    struct powered_hdd *p = &powered[id];
    if (p->saved.drive && !slot->drive && p->bus == bus && p->preset == preset && p->profile == profile && p->rpm == rpm && p->enclosure == storage_case && !strcmp(p->path, path)) {
        *slot          = p->saved;
        p->saved.drive = NULL;
        slot->rendered = slot->idle = 0;
        slot->running               = 1;
        ps_access(slot->drive, slot->position, PS_IDLE, 1);
        if (trace) {
            ps_state state;
            ps_get_state(slot->drive, &state);
            always_log("Storage HDD %u resumed at %.3f rpm after reset\n", id, state.rpm);
        }
        return 1;
    }
    ps_destroy(p->saved.drive);
    free(p->path);
    *p = (struct powered_hdd) { .path = strdup(path), .bus = bus, .preset = preset, .profile = profile, .rpm = rpm, .enclosure = storage_case };
    return 0;
}

void
storage_physics_release_hdds(void)
{
    for (unsigned i = 0; i < HDD_COUNT; i++) {
        if (!powered[i].saved.drive)
            continue;
        ps_destroy(powered[i].saved.drive);
        free(powered[i].path);
        powered[i] = (struct powered_hdd) { 0 };
    }
}

void
host_motors_close(void)
{
    for (unsigned i = 0; i < HDD_COUNT; i++) {
        if (!powered[i].saved.drive) {
            free(powered[i].path);
            powered[i].path = NULL;
        }
    }
}

void
host_motors_restore(drive_slot *slots, int enabled, int trace)
{
    for (unsigned i = 0; i < FDD_COUNT + CD_COUNT; i++) {
        drive_slot *saved = &coasting_media[i];
        if (!saved->drive)
            continue;
        if (enabled) {
            slots[i < FDD_COUNT ? i : i + HDD_COUNT] = *saved;
            if (trace) {
                ps_state state;
                ps_get_state(saved->drive, &state);
                always_log("Storage %s %u coasting at %.3f rpm after power-on\n",
                           i < FDD_COUNT ? "FDD" : "optical", i < FDD_COUNT ? i : i - FDD_COUNT, state.rpm);
            }
        } else
            ps_destroy(saved->drive);
        *saved = (drive_slot) { 0 };
    }
}
