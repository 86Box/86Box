/* SPDX-License-Identifier: GPL-2.0-or-later
 * Private bounded track-window model. Domain length and position share an
 * angular grid, measured in nominal channel cells at nominal RPM.
 * Index 0 is the first cell, its driver changes sign at 0.5.
 */
#ifndef PS_FLUX_H
#define PS_FLUX_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct ps_flux_config {
    uint32_t fidelity, seed, pass; /* field seed stable, pass changes read noise */
    double clock_hz, nominal_rpm, rpm, radius_mm;
    double write_ma, rise_ns, coercive_ma, precomp_ns; /* rise = L/R time constant */
    double pw50_um, spacing_um;  /* isolated head PW50 and extra lift */
    double offtrack, wear, age_years, noise; /* tracks, fraction, years, RMS/nominal */
    double defect_center, defect_width, defect_depth; /* cell index, full width, fraction */
    uint32_t minimum_gap; /* two for MFM, three for 2,7 RLL */
    uint32_t separator; /* enum ps_separator_model, zero selects generic */
    double separator_hz; /* controller reference, zero selects clock_hz */
} ps_flux_config;
typedef struct ps_flux_transition {
    uint32_t position_q16;
    int16_t magnetization_q15; /* signed change in remanence / twice saturation */
    uint16_t width_q12;        /* intrinsic PW50 in nominal cells, before head */
} ps_flux_transition;
typedef struct ps_flux_stats {
    uint32_t transitions, lost, detected, rejected;
    double peak_ma, rms_ma, peak_mv, rms_mv, max_shift_ns, margin_mv, clock_ppm;
    double gain, threshold_mv; /* final VGA and input-referred decision threshold */
} ps_flux_stats;

void ps_flux_defaults(ps_flux_config *c);
/* Return 1 on completion, including a physically weak or unreadable result.
 * Allocate up to count records. stats->transitions is the written length. */
int ps_flux_write(const ps_flux_config *c,const uint8_t *cells,uint32_t count,
                  ps_flux_transition *out,uint32_t capacity,ps_flux_stats *stats);
int ps_flux_read(const ps_flux_config *c,const ps_flux_transition *flux,
                 uint32_t n,uint8_t *cells,uint32_t count,ps_flux_stats *stats);
int ps_flux_read_retry(const ps_flux_config *c,const ps_flux_transition *flux,
                       uint32_t n,uint8_t *cells,uint32_t count,ps_flux_stats *stats,
                       unsigned attempt);
/* Drive READ DATA pulses, in increasing picoseconds from the start
 * of the local angular window. A zero return from sink aborts the scan.
 * The controller uses pulse timing alone. signed_mv is a scope tap. */
typedef int (*ps_flux_pulse_fn)(void *user,uint64_t time_ps,double signed_mv);
int ps_flux_detect(const ps_flux_config *c,const ps_flux_transition *flux,
                   uint32_t n,unsigned attempt,ps_flux_pulse_fn sink,void *user,
                   ps_flux_stats *stats);
/* Waveform previews. The write trace uses clock time. Read trace uses
 * angular position, pre-separator and uncorrected for the recovered clock. */
int ps_flux_wave(const ps_flux_config *c,const ps_flux_transition *flux,
                 uint32_t n,double start,double increment,float *millivolts,uint32_t samples);
int ps_flux_current(const ps_flux_config *c,const uint8_t *cells,uint32_t count,
                    double start,double increment,float *ma,uint32_t samples);
#ifdef __cplusplus
}
#endif
#endif
