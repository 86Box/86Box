/* SPDX-License-Identifier: GPL-2.0-or-later
 * The controller issues a pulse train. The drive provides the track-zero
 * switch. Keep the magnetic step index separate from the mechanical follower.
 */
#include "ps_internal.h"

int ps_get_floppy(const ps_drive *d, ps_floppy_state *out)
{
    if (!d || !out || d->c.kind>PS_FLOPPY_525) return 0;
    *out=d->head;
    return 1;
}

/* Two-phase PM head motor, one electrical quadrant per track. The
 * PL15S-020 is a scale reference for the small drive (20 steps/rev,
 * 10 ohms per phase, 3 mNm holding with both phases on). The large
 * motor, L/R times and reflected masses are equivalent estimates.
 * Retriggerable seek power follows the FD-235HF and FD-55 families.
 * The controller never supplies a sound envelope or a seek class. */
double ps_floppy_effort(ps_drive *d, double w, double follower)
{
    ps_floppy_state *m=&d->head;
    ps_state *s=&d->s;
    const ps_config *c=&d->c;
    const int small=c->kind==PS_FLOPPY_35;
    const double pitch=c->track_pitch_mm;
    if (s->step_impulse) {
        m->boost_left_s=small ? .015 : .050;
        d->head_phase=(d->head_phase+(s->step_impulse>0 ? 1u : 3u))&3u;
        /* Re-index the synchronised model after contact with an end stop. */
        if (!d->overrun)
            d->head_phase=(unsigned)(-lround((c->outer_mm-d->step_pos)/pitch))&3u;
    }
    if (!m->boost_left_s && !m->phase_a && !m->phase_b && !s->velocity)
        return follower;
    const double r=small ? 10 : 55;
    const double kt=small ? .00424264 : .024;
    const double angle=PS_TAU/(small ? 20 : 48);
    const double rated=ps_head_rated(c->kind);
    const double duty=m->boost_left_s>0 ? (small ? 1 : 11./12) : (small ? 0 : 4./12);
    m->boost_left_s-=d->dt;
    if (m->boost_left_s<1e-12) m->boost_left_s=0;
    /* A+,B+ at track zero. Positive rotation increases radius.
     * The same flux derivative sets back EMF and torque. Freeze rotor
     * speed and rail over one frame and integrate L di/dt=V-Ri-e
     * analytically. No current discontinuity on a phase reversal. */
    static const int polarity[4]={1,-1,-1,1};
    const double a=duty*polarity[d->head_phase];
    const double b=duty*polarity[(d->head_phase+3)&3u];
    const double phi=PS_TAU*(.125+.25*(s->radius-c->outer_mm)/pitch);
    const double qa=-sin(phi), qb=cos(phi);
    const double emf=kt*angle*s->velocity/pitch;
    m->phase_a+=d->head_alpha*((s->bus_voltage*a-emf*qa)/r-m->phase_a);
    m->phase_b+=d->head_alpha*((s->bus_voltage*b-emf*qb)/r-m->phase_b);
    if (fabs(m->phase_a)+fabs(m->phase_b)<1e-20) m->phase_a=m->phase_b=0;
    m->copper_w=r*(m->phase_a*m->phase_a+m->phase_b*m->phase_b);
    /* Diode recirculation cannot source the common supply in this model. */
    const double current=a*m->phase_a+b*m->phase_b;
    m->rail_a=current>0 ? current : 0;
    s->actuator_current=qa*m->phase_a+qb*m->phase_b;
    m->torque_nm=kt*s->actuator_current;
    /* Choose reflected inertia from small-signal stiffness:
     * w^2 = (Kt I / J) * (pi/2) / angle. Preserve the existing
     * mechanical stop compliance and a bounded following approximation
     * beyond synchronism (the FDC has no missed-step feedback). */
    const double lag=fabs(d->step_pos-s->radius)/pitch;
    if (d->overrun || !duty || lag>=1.5) return follower;
    const double driven=w*w*pitch*(4/PS_TAU)*s->actuator_current/rated-1.63*w*s->velocity;
    return driven+ps_clip(2*lag-2,0,1)*(follower-driven);
}

double ps_step_period_us(uint32_t srt, uint32_t kbps)
{
    if (srt > 15 || (kbps!=250 && kbps!=300 && kbps!=500 && kbps!=1000 && kbps!=2000))
        return 0;
    return (16-srt)*500000.0/kbps;
}

int ps_floppy_seek(ps_drive *d, uint32_t cylinder, double period_us, uint32_t limit)
{
    if (!d || d->c.kind > PS_FLOPPY_525 || !(period_us>=250 && period_us<=100000) ||
        cylinder>255 || limit>255 || d->s.seek_busy) return 0;
    const ps_config *c = &d->c;
    double target = c->outer_mm - (limit ? 0 : cylinder*c->track_pitch_mm);
    if (target < c->inner_mm-.000001) return 0;
    ps_read_cancel(d);
    d->cmd.radius_mm = ps_clip(target,c->inner_mm,c->outer_mm);
    d->cmd.gate = PS_IDLE;
    d->step_interval = period_us*1e-6;
    d->step_limit = limit;
    d->pulse_train = 0;
    d->s.steps = d->s.equipment_check = 0;
    d->s.track_zero = d->step_pos > c->outer_mm-c->track_pitch_mm*.5 &&
                      !(d->s.faults & PS_FAULT_TRK0);
    d->s.seek_busy = limit ? !d->s.track_zero : fabs(target-d->step_pos)>c->track_pitch_mm*.49;
    d->step_clock = d->dt; /* first pulse falls on the first rendered frame */
    return 1;
}

int ps_floppy_pulses(ps_drive *d, int32_t count, double period_us)
{
    if (!d || count < -255 || count > 255 || !ps_floppy_seek(d,0,period_us,0)) return 0;
    d->cmd.radius_mm = ps_clip(d->step_pos - count*d->c.track_pitch_mm,d->c.inner_mm,d->c.outer_mm);
    d->pulse_train = count;
    d->s.seek_busy = count != 0;
    return 1;
}

void ps_step_tick(ps_drive *d, double dest)
{
    ps_state *s = &d->s;
    const ps_config *c = &d->c;
    const double pitch = c->track_pitch_mm;
    const int home = s->seek_busy && d->step_limit;
    const int train = s->seek_busy && d->pulse_train;
    d->step_clock -= d->dt;
    if (d->step_clock > 1e-12) return;
    if (!home && !train && fabs(dest-d->step_pos)<pitch*.49) return;
    double sign = train ? (d->pulse_train>0 ? -1 : 1) : (home || dest>d->step_pos ? 1 : -1);
    double next = d->step_pos + sign*pitch;
    if (next>c->outer_mm+pitch*.45 || next<c->inner_mm-pitch*.45) {
        /* A blocked step still advances the phase sequencer. The third
         * phase unloads the stop, the next one seats the carriage again.
         * Limited compliance stays inside the first track. */
        static const double pull[4] = { .08, .02, -.24, 0 };
        unsigned p = d->overrun++ & 3u;
        d->stop_pull = sign*pitch*pull[p];
        if (p==0) s->impact = .95;
    } else {
        d->overrun = 0;
        d->stop_pull = 0;
    }
    d->step_pos = ps_clip(next,c->inner_mm,c->outer_mm);
    s->step_impulse = sign;
    s->track_zero = d->step_pos>c->outer_mm-pitch*.5 && !(s->faults & PS_FAULT_TRK0);
    if (s->seek_busy) {
        ++s->steps;
        if (train) d->pulse_train += sign>0 ? 1 : -1;
        if (home ? (s->track_zero || s->steps >= d->step_limit)
                 : (train ? !d->pulse_train : fabs(dest-d->step_pos)<pitch*.49)) {
            s->equipment_check = home && !s->track_zero;
            s->seek_busy = 0;
            d->cmd.radius_mm = d->step_pos;
        }
        d->step_clock += d->step_interval; /* Carry fractional frames for 300 kb/s. */
    } else if ((s->read_status==PS_READ_OUT || s->read_status==PS_READ_RETURN) && d->request.step_us>0) {
        d->step_clock += d->request.step_us*1e-6;
    } else d->step_clock = pitch/c->max_velocity;
}
