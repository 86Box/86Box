/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_LOADER_H
#define PS_LOADER_H
#include "physical_storage.h"

typedef struct ps_loader_mode {
    double x,y,c,s;
} ps_loader_mode;

typedef struct ps_contact {
    double impulse, gap, speed, direction;
    ps_loader_mode pole[4];
} ps_contact;

typedef struct ps_loader {
    /* Visible stroke from 0 (out) to 1 (in). The terminal cam stroke
     * is separate, so the tray can be fully in with the deck lowered. */
    double position,velocity,current,clamp,shutter,force,sound;
    unsigned target,busy,loaded,media,stalled,tail;
    /* Post-load interlock, independent of the mechanical end switch. */
    unsigned verify;
    double seat_envelope, lens_wait, focus_hold, current_limit;
    unsigned toc_tracks, directory_valid;
    double directory_blocks;
    /* SI units. x is rack travel, including cam overtravel on optical
     * drives. y is the independent holder/door cam on floppy drives. */
    double x,v,y,w,omega,angle,belt,limit,blocked;
    double button, button_speed;
    unsigned ejecting;
    double reaction,exciter,slip,grip;
    ps_contact stop, latch, chuck;
    /* Closing clamp travel and compliant support, in SI units. */
    double hub_gap, hub_speed, deck_x, deck_v;
    double tooth_load;
    ps_loader_mode mode[6];
    double mount,contact,air,foot,rail;
} ps_loader;

void ps_loader_initial(ps_drive *d,int closed);
void ps_loader_reset(ps_drive *d);
void ps_loader_command(ps_drive *d,unsigned loaded);
/* Advance only the mechanics for predicting completion on a snapshot. */
void ps_loader_step_motion(ps_drive *d);
/* Advance one solver sample. Return signed mount excitation, leave
 * near-field radiation in loader.sound. Both paths decay after contact. */
double ps_loader_tick(ps_drive *d);
#endif
