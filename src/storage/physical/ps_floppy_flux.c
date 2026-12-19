/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_internal.h"
#include "ps_floppy_flux.h"

/* Evaluate mechanical terms at block rate. Normalize to the nominal
 * image clock, which already includes density, FM/MFM and RPM conversion.
 * A finite poll interval lets the timer observe the start of rotation. */
int ps_floppy_flux_update(ps_floppy_flux *f, const ps_drive *d, unsigned detailed)
{
    if (!f || !d || d->c.kind > PS_FLOPPY_525 || !(d->s.target_rpm>0)) return 0;
    const double ratio=d->s.rpm/d->s.target_rpm;
    const double offset=d->s.radial_error/d->c.track_pitch_mm;
    const double wear=d->c.wear;
    f->period_scale=1/ps_clip(ratio,.025,2);
    /* Inductive playback voltage scales with medium velocity. A simple
     * finite head width gives a flat central region, then falling overlap.
     * Beyond separator capture the clock cannot deliver useful data. */
    const double overlap=ps_clip((.89-fabs(offset))/.67,0,1);
    const double capture=ps_clip((.16-fabs(1-ratio))/.06,0,1);
    f->peak=(d->s.faults&PS_FAULT_TRACKING) ? 0 : ratio*overlap*capture*(1-.18*wear);
    f->width2=(.60+.16*wear)*(.60+.16*wear);
    f->seed=d->c.seed;
    f->detailed=!!detailed;
    return 1;
}

uint64_t ps_floppy_flux_period(const ps_floppy_flux *f, uint64_t ticks, int phase, int next_phase)
{
    if (!f || !ticks || !(f->period_scale>0)) return ticks;
    /* Difference, not absolute phase. Around a constant-rate ring these
     * corrections telescope to zero, including across the index seam. */
    const double spacing=1+(ps_clip(next_phase,-7,7)-ps_clip(phase,-7,7))/16;
    const double t=ticks*f->period_scale*spacing;
    if (t>=18446744073709551616.) return UINT64_MAX;
    return t<1 ? 1 : (uint64_t)(t+.5);
}

static uint32_t mix(uint32_t x)
{
    x^=x>>16; x*=0x7feb352du;
    x^=x>>15; x*=0x846ca68bu;
    return x^(x>>16);
}

unsigned ps_floppy_flux_read(const ps_floppy_flux *f, uint32_t track_side, uint32_t position,
                             uint32_t turn, unsigned transition, unsigned surface,
                             int phase, unsigned distance)
{
    if (!f) return !!transition;
    if (surface) {
        /* Both an unstable reversal and an empty patch can yield
         * discriminator noise. Write eligibility remains with the image. */
        const uint32_t key=f->seed ^ mix(track_side) ^ mix(turn+0x9e3779b9u);
        return mix(key+position)>>31;
    }
    if (!transition) return 0;
    if (!f->detailed) return f->peak>=.40;
    /* Approximate the sampled pulse by 1/(1+(t/w)^2). A preceding
     * reversal contributes an opposite tail. Constants model a generic
     * equalized head, not a second PLL or a measured manufacturer fit. */
    const double t=ps_clip(phase,-7,7)/16;
    const double prev=(double)distance+t;
    const double tail=distance && distance<8 ? f->width2/(f->width2+prev*prev) : 0;
    return f->peak*(f->width2/(f->width2+t*t)-tail)>=.34;
}
