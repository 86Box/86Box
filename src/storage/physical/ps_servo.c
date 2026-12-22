/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_internal.h"

/* Position in mm. Stepper drives share the same mechanical follower as the
 * continuous actuators but the electrical setpoint advances one track at a time. */
void ps_servo_tick(ps_drive *d)
{
    ps_state *s = &d->s;
    const ps_config *c = &d->c;
    double h = d->dt;
    int stepped = c->kind < PS_HDD || c->kind == PS_ST506;
    if (c->kind >= PS_CD) { ps_optical_tick(d); return; }
    double pitch = c->track_pitch_mm, dest = d->cmd.radius_mm;
    s->step_impulse = s->impact = 0;
    if (d->scsi.model) dest=ps_scsi_tick(d,dest);
    if (stepped) {
        dest = c->outer_mm - round((c->outer_mm-dest)/pitch)*pitch;
        dest = ps_clip(dest,c->inner_mm,c->outer_mm);
        if (d->index_recal) ps_st506_tick(d,dest);
        else if (d->scsi.model) d->step_pos=dest;
        else if (d->mfm.spec) ps_mfm_tick(d,dest);
        else ps_step_tick(d,dest);
    } else d->step_pos = dest;
    double w = stepped ? 1700 : 1550;
    /* For short VCM seeks the track-to-track rating includes read
     * qualification. Reserve most of that interval for settling after
     * a force-limited acceleration/braking pair. A single slow pole
     * spread over the full interval suppresses the current transient. */
    if (d->servo_rate) {
        w=d->servo_rate*(1+6*d->short_seek);
        if (w>.35/h) w=.35/h;
    }
    double effort = w*w*(d->step_pos+d->stop_pull-s->radius) - 1.63*w*s->velocity;
    double limit = c->max_velocity*(stepped ? 2800 : 480);
    if (d->acceleration_limit) limit = d->acceleration_limit;
    if (c->kind==PS_HDD) {
        double radial_limit=limit, drive=1;
        /* Project angular acceleration onto the radial coordinate.
         * Pole overlap falls at the ends of the arc. Torque per amp
         * and the current required by drag change together. */
        const double sn=ps_arm_sine(c,s->radius);
        radial_limit*=sqrt(1-sn*sn)*(1-.55*sn*sn);
        /* The distance needed for acceleration plus braking at cruise
         * is v^2/a. Taper launch current on shorter approaches. Reserve
         * full braking authority for reversals and final capture. */
        if (effort*s->velocity>=0) {
            const double distance=fabs(dest-s->radius);
            const double run=c->max_velocity*c->max_velocity/radial_limit;
            drive=.38+.62*distance/(distance+run);
        }
        /* Command a current rather than imposing the desired
         * acceleration. Allow for the current loop lag when reaching
         * cruise. Short seeks use the higher bandwidth track servo.
         * The voltage clamp includes winding loss and back EMF. */
        const double loop=.42/w;
        const double tau=loop<.00032 ? loop : .00032;
        const double drag=.14*limit*s->velocity/c->max_velocity;
        /* Reserve braking distance for the moving arm and the lagged
         * winding current. Feed back estimated acceleration so the
         * first and last data cylinders are approached under control. */
        const double v=s->velocity;
        const double actual=radial_limit*s->actuator_current/.80-drag;
        effort-=w*w*v*(tau+.30*fabs(v)/radial_limit)+w*tau*actual;
        const double slew=ps_clip(effort,(-c->max_velocity-s->velocity)/(tau+h),
                                          (c->max_velocity-s->velocity)/(tau+h));
        const double demand=.80*(ps_clip(slew,-radial_limit*drive,radial_limit*drive)+drag)/radial_limit;
        const double drop=7.5*s->actuator_current+1.6*s->velocity/c->max_velocity;
        const double voltage=ps_clip(drop+.0019*(demand-s->actuator_current)/(h+tau),
                                     -s->bus_voltage,s->bus_voltage);
        s->actuator_current+=h*(voltage-drop)/.0019;
        const double acceleration=radial_limit*s->actuator_current/.80-drag;
        s->velocity=ps_clip(s->velocity+h*acceleration,-c->max_velocity,c->max_velocity);
    } else if (c->kind<=PS_FLOPPY_525) {
        const double acceleration=ps_clip(ps_floppy_effort(d,w,effort),-limit,limit);
        s->velocity=ps_clip(s->velocity+h*acceleration,-c->max_velocity,c->max_velocity);
    } else {
        const double acceleration=ps_clip(effort,-limit,limit);
        const double next_v=ps_clip(s->velocity+h*acceleration,-c->max_velocity,c->max_velocity);
        const double reaction=stepped ? acceleration : (next_v-s->velocity)/h;
        const double amps=.30*(reaction/limit+.14*s->velocity/c->max_velocity+.28*s->step_impulse);
        s->actuator_current+=(amps-s->actuator_current)*h/(h+.00032);
        s->velocity=next_v;
    }
    s->radius += s->velocity*h;
    if (s->radius < c->inner_mm || s->radius > c->outer_mm) {
        if (!d->overrun || fabs(s->velocity)>c->max_velocity*.04)
            s->impact = fmax(s->impact,fabs(s->velocity)/c->max_velocity);
        s->radius = ps_clip(s->radius,c->inner_mm,c->outer_mm);
        s->velocity = 0;
    }
    int at_speed = s->target_rpm > 0 && fabs(s->rpm-s->target_rpm)<.018*s->target_rpm;
    /* Speed qualification is a digital signal. Mechanical loading is
     * independent of its edges. Approximate the travel of the loading
     * mechanism over the final part of run-up, with zero slope at each
     * stop. Drag can otherwise pull the spindle repeatedly out of lock
     * and make the head bounce between loaded and unloaded. */
    double load = 0;
    int media=c->kind>PS_FLOPPY_525 || (d->loader.loaded && d->loader.media && !d->loader.busy);
    if (media && s->target_rpm > 0 && (c->kind == PS_HDD || d->cmd.gate != PS_IDLE)) {
        const double q = ps_clip((s->rpm/s->target_rpm-.85)/.15,0,1);
        load = q*q*(3-2*q);
    }
    s->head_load = ps_decay_tail(s->head_load + (load-s->head_load)*h/(h+.004));
    double runout = s->vibration + ((s->faults & PS_FAULT_TRACKING) ? 1.8 : 0);
    s->radial_error = dest - s->radius + pitch*.35*runout;
    if (!s->seek_busy && at_speed && fabs(s->radial_error)<.35*pitch && fabs(s->focus_error)<.36 &&
        fabs(s->velocity)<c->max_velocity*.003 && !(s->faults & PS_FAULT_TRACKING))
        d->settle += h;
    else d->settle = 0;
    s->locked = d->settle > (d->settle_hold ? d->settle_hold*(1+1.78*d->short_seek) : .002);
    if (d->index_recal) s->locked &= d->homed && d->step_age >= .018;
    int accessible = media && s->locked && (!d->scsi.model || d->scsi.status.phase==PS_SCSI_READY);
    if ((d->scsi.signals&PS_SCSI_POSITION) && fabs(d->cmd.radius_mm-s->radius)>=.5*pitch)
        accessible=0;
    s->read_gate = accessible && d->cmd.gate == PS_READ;
    s->write_gate = accessible && d->cmd.gate == PS_WRITE;
}

/* Infer the actuator bandwidth and cruise speed from neighboring-track
 * and full-stroke specifications. Intermediate moves follow the actual
 * force limit, feedback damping and starting velocity. */
int ps_set_travel(ps_drive *d, uint32_t cylinders, double adjacent_us, double full_us)
{
    if (!d || d->s.frame || d->c.kind != PS_HDD || cylinders < 2 ||
        !(adjacent_us >= 250 && adjacent_us <= 50000) ||
        !(full_us > 2*adjacent_us && full_us <= 1000000)) return 0;
    if (ps_scsi_travel(d,0)) return 1;
    const double span = d->c.outer_mm - d->c.inner_mm;
    const double step = adjacent_us * 1e-6;
    d->c.track_pitch_mm = ps_clip(span/(cylinders-1),.00001,2);
    /* Budget the current rise, controlled deceleration and tracking
     * qualification at both ends of a full-stroke calibration. */
    const double full=full_us*1e-6;
    d->c.max_velocity = ps_clip(span/(full-fmin(.60*full,2.35*step)),1,5000);
    d->servo_rate = fmin(3.8/step,.28/d->dt);
    d->settle_hold = .30*step;
    d->acceleration_limit = 1.8*d->c.max_velocity/step;
    d->audio.inv_velocity = 1/d->c.max_velocity;
    return 1;
}

uint32_t ps_hdd_lines(const ps_drive *d)
{
    if (!d || (d->c.kind != PS_HDD && d->c.kind != PS_ST506))
        return 0;
    const ps_state *s = &d->s;
    if (s->target_rpm <= 0 || fabs(s->rpm - s->target_rpm) >= .018 * s->target_rpm)
        return 0;
    /* A spindle at speed still has to finish its startup sequence. */
    if (d->scsi.model && d->scsi.status.phase!=PS_SCSI_READY) return 0;
    if ((d->index_recal && !d->homed) ||
        (d->mfm.spec && (!d->mfm.ready || !d->mfm.io.at_speed)))
        return 0;
    /* STEP may have arrived in this very sample. Reuse the servo's
     * target quantization so two LBAs on one cylinder stay settled. */
    double dest = d->cmd.radius_mm;
    const double pitch = d->c.track_pitch_mm;
    if (d->c.kind == PS_ST506)
        dest = ps_clip(d->c.outer_mm - round((d->c.outer_mm - dest) / pitch) * pitch,
                       d->c.inner_mm, d->c.outer_mm);
    if (!s->locked || s->seek_busy || fabs(dest - s->radius) >= .5 * pitch)
        return PS_HDD_READY;
    return PS_HDD_READY | PS_HDD_SEEK_COMPLETE;
}

static double predict_seek(const ps_drive *drive,double position,uint32_t gate,
                           uint32_t sector,uint32_t spt)
{
    if (!drive) return -1;
    if (drive->scsi.model && drive->scsi.status.phase!=PS_SCSI_READY) return -1;
    ps_drive probe = *drive;
    if (!ps_access(&probe,position,gate,1)) return -1;
    /* Same mechanical and electrical ticks as playback. The acoustic
     * observer cannot affect the solution, so skip it in the forecast.
     * Always re-evaluate lock at the new destination before accepting it. */
    /* Qualified Cheetahs execute host tasks against immutable flash.
     * Borrow that mapping instead of cloning 4 MiB of cache per seek. */
    if (!drive->scsi.cheetah && !ps_mfm_copy(&probe,drive)) return -1;
    const uint32_t limit = probe.c.sample_rate * 30u;
    double result=-1;
    for (uint32_t frames = 0; frames < limit; ++frames) {
        ps_servo_tick(&probe);
        if (probe.s.locked && (!(probe.scsi.signals&PS_SCSI_POSITION) ||
                               (ps_hdd_lines(&probe)&PS_HDD_SEEK_COMPLETE))) {
            result=frames ? (frames+1)*1e6/probe.c.sample_rate : 0;
            if (spt) {
                /* At lock, integrate to the next sector header at the
                 * actual spindle speed. The residual speed error over
                 * at most one revolution is negligible at regulation. */
                double turn=60e6/probe.s.rpm;
                double wait=(double)sector/spt-probe.s.phase;
                if (wait<0) wait+=1;
                result+=(wait+1.0/spt)*turn;
            }
            break;
        }
        ps_motor_tick(&probe);
        ++probe.s.frame;
    }
    if (!drive->scsi.cheetah) ps_mfm_close(&probe);
    return result;
}

double ps_seek_time_us(const ps_drive *drive,double position,uint32_t gate)
{
    return predict_seek(drive,position,gate,0,0);
}

double ps_scsi_sector_us(const ps_drive *d,double position,uint32_t gate,uint32_t sector,uint32_t spt)
{
    if (!d || !ps_scsi_is_18lp(d) || !spt || sector>=spt || !gate) return -1;
    return predict_seek(d,position,gate,sector,spt);
}
