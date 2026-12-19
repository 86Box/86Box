/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef DRIVE_FW_IO_H
#define DRIVE_FW_IO_H
#include <stdint.h>
struct drive_fw_io {
    /* Inputs, one tick per drive update. Asserted signals are 1. */
    unsigned rate;           /* Hz */
    unsigned powered, at_speed, index, track_zero, settled;
    unsigned step, inward;   /* host pulse and direction for MFM */
    unsigned cylinder, target, cylinders, gate;  /* gate 0 idle, 1 read, 2 write */
    double rpm;
    /* Outputs, persist until changed, except motion reset by caller each tick. */
    uint32_t pc, status;     /* status 0 running, nonzero if unimplemented/halted */
    uint64_t cycles;
    unsigned ready, seek_complete, fault, phase, motor;
    unsigned bipolar;         /* ST-225 PC6 selects startup winding connection */
    int motion;              /* signed step delta for this tick, inward positive */
    unsigned steps_per_track; /* default 1, set e.g. 2 for half steps */
};
#endif
