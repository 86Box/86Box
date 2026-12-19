/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_FLOPPY_FLUX_H
#define PS_FLOPPY_FLUX_H
#include "physical_storage.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Timing and readback for an already clocked stream of flux transitions.
 * The caller owns the small snapshot, one per mechanism. No disk pointers
 * or mutable channel state are shared with the rendering thread. */
typedef struct ps_floppy_flux {
    double period_scale, peak, width2;
    uint32_t seed, detailed;
} ps_floppy_flux;

PS_API int ps_floppy_flux_update(ps_floppy_flux *channel, const ps_drive *drive, unsigned detailed);
/* Offsets are signed sixteenths of a recovered cell. The interval ends at
 * the next boundary. Zero offsets select just the shaft-speed correction. */
PS_API uint64_t ps_floppy_flux_period(const ps_floppy_flux *channel, uint64_t ticks,
                                      int phase, int next_phase);
/* surface=1 denotes a weak cell (transition=1) or missing coating (0).
 * Pass a stable address and the index count to repeat a measurement. */
PS_API unsigned ps_floppy_flux_read(const ps_floppy_flux *channel, uint32_t track_side,
                                    uint32_t position, uint32_t turn, unsigned transition,
                                    unsigned surface, int phase, unsigned distance);

#ifdef __cplusplus
}
#endif
#endif
