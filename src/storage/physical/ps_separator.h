/* SPDX-License-Identifier: GPL-2.0-or-later
 * Private controller-side time domain. Time is in ps at the cable.
 * Neither an audio block size nor a mechanical solver step is used.
 */
#ifndef PS_SEPARATOR_H
#define PS_SEPARATOR_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum ps_separator_model { PS_SEPARATOR_GENERIC, PS_SEPARATOR_XT, PS_SEPARATOR_WD1003 };

/* One instance per open read gate. These are all the state variables.
 * Copying a separator at a pulse boundary preserves its clock history. */
typedef struct ps_separator {
    uint64_t previous_ps, pulses;
    int64_t cell;
    double cells_per_ps, phase, rate, max_error;
    double acquire_kp, acquire_ki, track_kp, track_ki, pull;
    uint32_t acquire_edges, reacquire_gap;
} ps_separator;

int ps_separator_init(ps_separator *s,unsigned model,double reference_hz,
                      uint64_t gate_open_ps,double delay_ns,unsigned attempt);
/* Return 1 and the nearest recovered channel cell. A previous cell
 * index may recur if two input pulses land inside one decision window.
 * Caller owns index wrap, cell buffering and overflow policy. */
int ps_separator_accept(ps_separator *s,uint64_t time_ps,int64_t *cell);

/* Controller WRITE DATA edge in fractional clock cells, including any
 * selected early/late precompensation. count denotes gate closure. */
double ps_separator_arrival(const uint8_t *cells,unsigned count,unsigned i,
                            unsigned gap,double precomp_cells);
#ifdef __cplusplus
}
#endif
#endif
