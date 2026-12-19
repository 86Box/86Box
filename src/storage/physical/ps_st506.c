/* SPDX-License-Identifier: GPL-2.0-or-later
 * Original Seagate ST-506. Service manual May 1982 pp. 11, 14, 22-24.
 * Counters, phase sequencer and gate timing, no CPU or audio clock. */
#include "ps_internal.h"

int ps_st506_rest(ps_drive *d, uint32_t cylinder)
{
    if (!d || !d->index_recal || cylinder>152 || d->s.frame || d->s.target_rpm)
        return 0;
    double r=d->c.outer_mm-cylinder*d->c.track_pitch_mm;
    if (r<d->c.inner_mm-1e-6) return 0;
    d->step_pos=d->s.radius=d->cmd.radius_mm=r;
    d->s.track_zero=!cylinder;
    return 1;
}

void ps_st506_tick(ps_drive *d, double dest)
{
    ps_state *s=&d->s;
    const ps_config *c=&d->c;
    const double half=.5*c->track_pitch_mm;
    const int index=d->previous_turn!=s->revolutions;
    d->previous_turn=s->revolutions;
    d->step_age+=d->dt;
    int sign=0;
    if (!s->target_rpm) {
        d->index_base=s->revolutions;
        d->homed=d->second_half=0;
        s->seek_busy=0;
        return;
    }
    if (!d->homed) {
        s->seek_busy=1;
        if (!index || s->revolutions-d->index_base<512) return;
        if (s->track_zero) {
            d->homed=1;
            d->step_age=.003;
        } else {
            sign=1;
            d->step_age=0;
        }
    } else if (d->second_half) {
        if (d->step_age+1e-12>=.0028) {
            sign=d->second_half;
            d->second_half=0;
        }
    } else if (fabs(dest-d->step_pos)>.49*half && d->step_age+1e-12>=.003) {
        sign=d->second_half=dest>d->step_pos ? 1 : -1;
        d->mfm.host_steps++;
        /* Carry fractional samples only during continuous stepping. */
        d->step_age=d->step_age>=.003+d->dt ? 0 : d->step_age-.003;
    }
    if (sign) {
        d->step_pos=ps_clip(d->step_pos+sign*half,c->inner_mm,c->outer_mm);
        s->step_impulse=sign;
        ++s->steps;
        s->track_zero=d->step_pos>c->outer_mm-.49*half;
        if (s->track_zero && !d->homed) {
            d->homed=1;
            d->step_age=.003;
        }
    }
    s->seek_busy=!d->homed || d->second_half || d->step_age<.018 || fabs(dest-d->step_pos)>.49*half;
}
