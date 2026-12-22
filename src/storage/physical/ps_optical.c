/* SPDX-License-Identifier: GPL-2.0-or-later
 * Moving objective above a geared sled. Coarse travel is in mm, lens
 * displacement in um, winding current in A, and the timebase in seconds.
 * See optical-servo.md for sources, approximations and test conditions. */
#include "ps_internal.h"
#include "ps_disc_field.h"

/* Moving coils react on a compliant magnetic yoke. Two bending axes
 * and a weaker torsional mode load both windings. Their displacements
 * feed back into the detector, while only their velocities radiate.
 * See US7379397B2. Frequencies, modal masses and damping are estimates.
 * Exact zero-order-hold update of x'' + 2*z*w*x' + w^2*x = w^2*u.
 * x is normalized to resonant current, v = x'/w. */
void ps_pickup_init(ps_drive *d)
{
    static const double modes[2][3]={{3680,5120,7370},{4250,5980,8260}};
    static const double q[3]={54,68,38};
    /* A shallow pickup sits much closer to the cover. Use effective
     * groups of bending modes with higher loss for this assembly. */
    static const double shallow[3]={4410,5390,7800};
    static const double shallow_q[3]={13,16,11};
    const int dvd=d->c.kind==PS_DVD;
    ps_pickup *p=&d->pickup;
    for (int i=0;i<3;i++) {
        ps_yoke *m=&p->yoke[i];
        const double w=PS_TAU*(d->slim_start ? shallow[i] : modes[dvd][i]);
        const double wn=w*d->dt;
        const double z=(.80+.4*d->c.mounting)/(2*(d->slim_start ? shallow_q[i] : q[i]));
        const double r=exp(-wn*z), b=sqrt(1-z*z);
        m->c=r*cos(wn*b);
        m->s=r*sin(wn*b)/b;
        m->z=z;
        /* Reaction acceleration per amp, times modal participation,
         * converted to micrometres per resonant amp. */
        m->compliance=570e6*.023/(2*z*w*w);
    }
    p->detector_gain=sqrt(d->c.sample_rate/48000.0);
    p->detector_pole=1-exp(-PS_TAU*8500*d->dt);
}

static double yoke_tick(ps_yoke *m,double current)
{
    const double u=2*m->z*current, dx=m->x-u;
    m->x=u+m->c*dx+m->s*(m->v+m->z*dx);
    m->v=m->c*m->v-m->s*(dx+m->z*m->v);
    if (fabs(m->x)+fabs(m->v)<1e-22) m->x=m->v=0;
    return m->compliance*m->x;
}

/* Equivalent detector input noise, deterministic in emulated time.
 * This enters the two servo amplifiers, never the audio buffer. */
static double sense(uint32_t key)
{
    key^=key>>16; key*=UINT32_C(0x7feb352d);
    key^=key>>15; key*=UINT32_C(0x846ca68b);
    key^=key>>16;
    return (double)key*(1./2147483648.)-1.;
}

int ps_get_optical(const ps_drive *d, ps_optical_state *out)
{
    if (!d || d->c.kind < PS_CD || !out) return 0;
    *out = d->pickup.state;
    return 1;
}

int ps_optical_speed(ps_drive *d, double multiple)
{
    if (!d || d->c.kind < PS_CD || !(multiple >= .5 && multiple <= 64)) return 0;
    d->pickup.multiple = multiple;
    return 1;
}

unsigned ps_optical_leadin_progress(const ps_drive *d)
{
    if(!d || d->c.kind<PS_CD) return 0;
    const unsigned limit=d->c.kind==PS_CD ? 6*(d->loader.toc_tracks+3) : 32;
    return d->loader.directory_blocks>=limit ? limit : (unsigned)d->loader.directory_blocks;
}

int ps_optical_toc(ps_drive *d,unsigned tracks)
{
    if(!d || d->c.kind!=PS_CD || !tracks || tracks>99) return 0;
    d->loader.toc_tracks=tracks;
    return 1;
}

double ps_optical_rpm(const ps_drive *d, double r)
{
    const ps_config *c = &d->c;
    const double n = d->pickup.multiple;
    /* High speed ratings describe the outer edge in CAV mode. */
    const double radius = n > (c->kind == PS_CD ? 16 : 6) ? c->outer_mm : r;
    const double rpm=c->nominal_rpm*n*c->inner_mm/radius;
    return rpm<10000 ? rpm : 10000;
}

/* A generic speed qualification policy, not firmware from one OEM.
 * Read the lead-in at base speed. Settle at intermediate plateaus only
 * when traversing them. Retain the completed checks across later seeks.
 * Qualification counts good turns, so an oscillating spindle or loss of
 * focus extends the plateau instead of expiring a wall-clock delay. */
static double speed_goal(ps_drive *d)
{
    ps_pickup *p=&d->pickup;
    ps_optical_state *o=&p->state;
    const double request=d->loader.loaded && d->loader.media && !d->loader.busy &&
                         !d->brake_for_eject ? d->cmd.rpm : 0;
    o->requested_rpm=request;
    ps_loader *l=&d->loader;
    if(l->verify) {
        /* Ring-down envelope of the suspended deck after the end
         * switch. Require a stationary focus check before rotation
         * (US5963705A, steps 1217-1225). Repeated reads must not
         * restart the check. Estimates, not OEM firmware constants. */
        const double tau=(.041+.015*d->c.wear)/(1+.25*d->c.mounting);
        l->seat_envelope*=tau/(tau+d->dt);
        if(request && l->seat_envelope<.012 && o->focus_locked &&
           o->reflected>.80 && !(d->s.faults&PS_FAULT_FOCUS))
            l->focus_hold+=d->dt;
        else l->focus_hold=0;
        if(l->focus_hold>=.025) l->verify=0;
        else {
            o->speed_stage=0;
            p->qualified=0;
            p->turns=p->peak=0;
            o->speed_limit=10000;
            return 0;
        }
    }
    if (!request) {
        p->qualified=0;
        p->turns=p->peak=0;
        o->speed_limit=10000;
        o->speed_stage=0;
        return 0;
    }
    const double base=d->c.nominal_rpm;
    const double goal=request<o->speed_limit ? request : o->speed_limit;
    if (!p->qualified) {
        o->speed_stage=1;
        return base;
    }
    if (p->qualified<2 && goal>2250 && base<2000) {
        o->speed_stage=2;
        return 2000;
    }
    if (p->qualified<3 && goal>4900 && base<4400) {
        o->speed_stage=3;
        return 4400;
    }
    o->speed_stage=4;
    return goal;
}

static void qualify_speed(ps_drive *d, int ready)
{
    ps_pickup *p=&d->pickup;
    ps_optical_state *o=&p->state;
    ps_loader *l=&d->loader;
    if (!o->speed_stage || o->speed_stage==4 || !ready) {
        p->turns=p->peak=0;
        if(!l->directory_valid) l->directory_blocks=0;
        return;
    }
    p->turns+=d->s.rpm*d->dt/60;
    if (fabs(d->s.vibration)>p->peak) p->peak=fabs(d->s.vibration);
    const double check_turns=o->speed_stage==1 ? 3 : o->speed_stage==2 ? 7 : 12;
    if(o->speed_stage==1 && !l->directory_valid) {
        /* Time the physical channel at the lead-in, even if a pending
         * command wants an outer LBA. CD Q points occur in triplets,
         * including A0/A1/A2. DVD repeats a 16-sector control block.
         * This controller verifies two copies. The image backend owns
         * the actual contents. Count only uninterrupted channel lock. */
        const int cd=d->c.kind==PS_CD;
        const double rate=cd ? 75. : 11.08e6/(8*2048);
        const unsigned needed=cd ? 6*(l->toc_tracks+3) : 2*16;
        l->directory_blocks+=rate*d->dt*d->s.rpm/d->c.nominal_rpm;
        if(l->directory_blocks<needed || p->turns<check_turns) return;
        l->directory_valid=1;
    }
    if (p->turns<check_turns) return;
    /* Imbalance force is proportional to squared speed. Estimate the
     * upper usable speed from the largest mount response on this plateau. */
    if (p->peak>.0001) {
        const double ceiling=d->s.rpm*sqrt(.55/p->peak);
        o->speed_limit=fmin(o->speed_limit,fmax(d->s.target_rpm,ceiling));
    }
    p->qualified=o->speed_stage;
    p->turns=p->peak=0;
}

/* Suspended moving coil. Finite voltage, back EMF and an equivalent
 * electrical pole precede the mass-spring-damper. Feedback supplies
 * spring compensation only while powered. The relative coordinate
 * also feels the reaction to acceleration of the sled. */
static void lens(double *x, double *v, double *i, double error, double speed,
                 double bandwidth, double sensitivity, double spring, double base, double estimate,
                 double power, double h)
{
    const double drag = .29*spring;
    const double restoring = spring*spring*(*x) + drag*(*v);
    double demand = bandwidth*(bandwidth*error + 1.65*(speed-*v));
    const double volts = ps_clip((demand+restoring+estimate)/(sensitivity*1e6),-power,power);
    const double amps = (volts - .48e-6*(*v))/6.0;
    *i += (amps-*i)*h/(h+.000015);
    *v += h*(sensitivity*6e6*(*i)-restoring-base);
    *x += h*(*v);
    if (fabs(*x)>480) {
        *x = copysign(480,*x);
        *v *= -.12;
    }
}

/* Reduced two-mass sled. Motor and gears are reflected through the
 * screw onto its linear axis. Positions in mm, speeds in mm/s, SI
 * for currents, forces and shaft constants. See LOADING.md. */
static void carriage(ps_drive *d, double goal, double h,int powered)
{
    ps_state *s=&d->s;
    const ps_config *c=&d->c;
    ps_pickup *p=&d->pickup;
    /* Leave part of the 8 um positioning tolerance for the fine
     * actuator instead of commanding the sled into a limit stop. */
    const double diff=ps_clip(goal,c->inner_mm+.006,c->outer_mm-.006)-s->radius;
    const double vmax=c->max_velocity;
    if (fabs(diff)>.062) p->carriage=1;
    if (fabs(diff)<.008 && fabs(s->velocity)<1.8) p->carriage=0;
    if (!powered) p->carriage=0;
    /* Brake at the remaining stopping distance. Near the track the
     * velocity loop hands over to a damped position loop. */
    /* The free screw length and flex cable load grow as the pickup
     * moves outwards. Approximate the series compliance of the drive. */
    const double reach=(s->radius-c->inner_mm)/(c->outer_mm-c->inner_mm);
    const double limit=135*vmax/(1+.15*reach);
    const double backlash=.005+.012*c->wear;
    const double motor_mass=.006, sled_mass=.021;
    double aim=0;
    if (p->carriage) {
        const double brake=sqrt(1.43*limit*fabs(diff));
        const double speed=brake<vmax ? brake : vmax;
        aim=ps_clip(175*diff,-speed,speed);
    }
    const double kt=3.9, resistance=9.6;
    const double friction=.053+.052*c->wear+.012*reach;
    const double available=fmin(5,s->bus_voltage*.44);
    const double feedback=.66*s->velocity+.34*p->screw_speed;
    double force=.001*(motor_mass+sled_mass)*ps_clip(455*(aim-feedback),-limit,limit);
    if(p->carriage) force+=friction*ps_clip(aim/1.2,-1,1);
    /* Seat the nut at low torque before accelerating from rest.
     * Don't restrict braking at speed, even when changing flanks. */
    if(p->carriage && fabs(s->velocity)<1.8 && p->screw_offset*copysign(1,force)<backlash)
        force=ps_clip(force,-.035,.035);
    /* Limit torque slew while the screw takes up slack. A sudden
     * full-current request stores kinetic energy on the free flank
     * before the nut has even begun to move. */
    const double slew=.001*(motor_mass+sled_mass)*limit/.0022;
    p->drive_force+=ps_clip((powered?force:0)-p->drive_force,-h*slew,h*slew);
    const double emf=.001*kt*p->screw_speed;
    const double volts=powered ? ps_clip(resistance*ps_clip(p->drive_force/kt,-.30,.30)+emf,
                                          -available,available) : 0;
    s->actuator_current=ps_decay_tail(s->actuator_current+
        (h/(.00034+h))*((volts-emf)/resistance-s->actuator_current));
    /* No torque through the dead band. Each flank transmits compression
     * only. The spring and dashpot act equally on shaft and nut. */
    const double dx=p->screw_offset-ps_clip(p->screw_offset,-backlash,backlash);
    const double rel=p->screw_speed-s->velocity;
    /* Finite contact area. The dashpot also vanishes at separation. */
    const double contact=ps_clip(fabs(dx)/.007,0,1);
    double push=dx*38+.018*rel*contact*(2-contact);
    if(push*dx<=0) push=0;
    p->flank_force=push;
    const double shaft=kt*s->actuator_current-push-.00017*p->screw_speed;
    p->screw_speed+=1000*h*shaft/motor_mass;
    const double loss=1000*h*.009/motor_mass;
    p->screw_speed-=ps_clip(p->screw_speed,-loss,loss);
    p->old_sled_speed=s->velocity;
    s->velocity+=1000*h*(push+p->lens_reaction-.00010*s->velocity)/sled_mass;
    const double drag=1000*h*friction/sled_mass;
    s->velocity-=ps_clip(s->velocity,-drag,drag);
    s->velocity=ps_clip(s->velocity,-vmax,vmax);
    p->screw_offset+=h*(p->screw_speed-s->velocity);
    s->radius+=s->velocity*h;
    if (s->radius<c->inner_mm || s->radius>c->outer_mm) {
        s->impact=fabs(s->velocity)/vmax;
        s->radius=ps_clip(s->radius,c->inner_mm,c->outer_mm);
        s->velocity=0;
    }
    d->audio.screw_turn=(s->radius-c->inner_mm+p->screw_offset)/.8+1;
    d->audio.screw_rate=fabs(p->screw_speed)/.8;
}

/* One turn of disc eccentricity and axial wobble, plus a two-lobed
 * warpage term. Both are synchronous with the integrated shaft angle.
 * The controller uses a reduced once-per-turn velocity estimate. */
void ps_optical_tick(ps_drive *d)
{
    ps_state *s=&d->s;
    const ps_config *c=&d->c;
    ps_pickup *p=&d->pickup;
    ps_optical_state *o=&p->state;
    const double h=d->dt, pitch=1000*c->track_pitch_mm;
    s->target_rpm=speed_goal(d);
    const int dvd=c->kind==PS_DVD, on=s->target_rpm>0;
    const int checking=d->loader.verify && o->requested_rpm;
    const double goal=d->loader.directory_valid ? d->cmd.radius_mm : c->inner_mm;
    /* Retract the objective while returning the pickup to the inner
     * limit. DP-880SG and DVD-S1500 give representative waits for
     * this step, before raising the lens to search for focus. */
    if(checking) d->loader.lens_wait+=h;
    const int lowering=checking && (d->loader.lens_wait<(dvd?.400:.350) ||
        d->loader.seat_envelope>=.012 || fabs(goal-s->radius)>.012 || fabs(s->velocity)>1.8);
    const int focus_on=on || (checking && !lowering);
    s->impact=s->step_impulse=0;
    if (focus_on && !p->active) {
        p->sweep=1;
        p->ramp=o->focus_um;
        ++o->focus_sweeps;
    }
    const double delta=fabs(goal-p->previous_goal);
    const int jump=on && delta>.45*c->track_pitch_mm;
    if (jump) {
        /* A new address changes the desired track, not the position
         * of the grooves already passing under the lens. */
        double off=p->crossing_offset+1000*(p->previous_goal-goal);
        p->crossing_offset=off-pitch*round(off/pitch);
        if (p->active && fabs(goal-s->radius)<=.062 && !p->jumping) ++o->jumps;
        p->jumping=1;
        d->settle=0;
        o->tracking_locked=0;
    }
    p->previous_goal=goal;
    p->active=focus_on;
    carriage(d,goal,h,on || checking);
    const double accel=1000*(s->velocity-p->old_sled_speed)/h;
    /* A finite-bandwidth estimate, not instantaneous knowledge of
     * contact acceleration, drives lens feed-forward. */
    p->base_estimate=ps_decay_tail(p->base_estimate+(accel-p->base_estimate)*h/(.00052+h));
    const double angle=PS_TAU*s->phase+d->rotor_offset;
    const double sn=sin(angle), cs=cos(angle), w=d->omega;
    const double eccentric=7+32*c->imbalance;
    const double warp=(16+54*c->imbalance)*s->radius/c->inner_mm;
    ps_optical_spot(d);
    /* A finite spot averages the pits. A reduced RF envelope estimates
     * modulation from the number of usable edges per illuminated area.
     * A blank track can still return enough DC light to keep focus. */
    const double contrast=ps_clip(p->density/.22,0,1.35);
    const double rf=p->light*contrast;
    const int dropout=on && (p->light<.24 || rf<.16);
    p->loss_s=dropout ? p->loss_s+h : 0;
    const int hold=dropout && p->loss_s<.00018 && o->focus_locked;
    double z=164+warp*(sn+.22*(cs*cs-sn*sn));
    double vz=warp*w*(cs-.88*sn*cs);
    double x=1000*(goal-s->radius)+eccentric*cs;
    double vx=-1000*s->velocity-eccentric*w*sn;
    /* The objective scans the material even during pull-in or a coarse
     * seek. Only bulk runout has a velocity feed-forward estimate. Short
     * spatial errors reach the controller through the optical detector. */
    if(focus_on && d->loader.media) {
        const double spot=s->radius+.001*o->tracking_um;
        const ps_relief relief=disc_relief(c->seed,spot,s->phase,s->rpm*h/60,pitch);
        z+=relief.height;
        x+=relief.wander;
    }
    /* Short defects coast on the last observable trajectory. During a
     * long loss the existing focus sweep and radial search take over. */
    if(hold) {
        z=p->last_z+p->loss_s*p->last_vz;
        x=p->last_x+p->loss_s*p->last_vx;
        vz=p->last_vz;
        vx=p->last_vx;
    } else if(!dropout) {
        p->last_z=z; p->last_vz=vz; p->last_x=x; p->last_vx=vx;
    }
    const double fe=z-o->focus_um;
    const double te=x-o->tracking_um;
    const double q=fe/(dvd ? 3.2 : 5.4);
    const double reflection=focus_on && !(s->faults&PS_FAULT_FOCUS) ? p->light/(1+q*q) : 0;
    o->reflected=reflection;
    /* Residual tracking-to-focus crosstalk (JP2541756Y2, US5768228A).
     * Actual transverse spot velocity divided by pitch is the crossing
     * rate. Remove ultrasonic crossings before sampling the leakage.
     * Raw contrast can remain during loss of the decoded tracking signal. */
    const double rate=fabs(vx-p->vx)/pitch;
    const double pass=ps_clip((.45-h*rate)/.13,0,1);
    p->crossing_offset=ps_decay_tail(p->crossing_offset-p->crossing_offset*h/(.0007+h));
    const double crossing=reflection*pass*sin(PS_TAU*(te+p->crossing_offset)/pitch);
    const uint32_t key=(uint32_t)s->frame^(c->seed*UINT32_C(0x9e3779b9));
    /* Detector imbalance converts changes in RF sum to differential
     * error. Disc tilt changes the projection onto each detector pair.
     * Gain control compensates dim returns up to its noise limit. */
    /* A balanced detector rejects the common-mode optical pedestal.
     * The relative tilt of the local disc normal changes that rejection
     * over a turn. Use the actual derivative of the warp profile. */
    const double slope=(cs-.88*sn*cs)*warp/(1000*s->radius);
    const double residual=d->slim_start ? .38+fmin(.28,170*fabs(slope)) :
                                          .22+fmin(.56,510*fabs(slope));
    const double noise=residual*p->detector_gain*sqrt(reflection)/fmax(.32,p->light);
    const double sum_error=reflection*((contrast-1)*.5-p->fill);
    /* A seek crosses the focus band twice. Subtract the part of
     * focus error coherent with the tracking detector, using its own
     * noise and finite contrast rather than an audio mute. Estimated
     * residual from unequal detector paths. See US5199011A. */
    const double tes=reflection*pass*sin(PS_TAU*(te+p->crossing_offset+p->det_t)/pitch);
    const double reject=(o->focus_locked && !(s->faults&PS_FAULT_TRACKING)) ?
                        .091*tes*fmin(1,contrast) : 0;
    const double raw_f=hold ? p->det_f : .105*crossing*contrast-reject+
        (.32+280*slope)*sum_error+.032*noise*sense(key);
    const double raw_t=hold ? p->det_t : pitch*(.086+.073*sn)*sum_error+
        .014*noise*sense(key^UINT32_C(0xa511e9b3))/fmax(.5,contrast);
    p->det_f+=p->detector_pole*(raw_f-p->det_f);
    p->det_t+=p->detector_pole*(raw_t-p->det_t);
    if (fabs(p->det_f)<1e-22) p->det_f=0;
    if (fabs(p->det_t)<1e-22) p->det_t=0;
    const double bias_f=p->det_f-p->flex_f;
    const double bias_t=p->det_t-p->flex_t;
    o->focus_signal=ps_clip(2*q*reflection+2*bias_f*reflection/(dvd ? 3.2 : 5.4),-1,1);
    o->tracking_signal=(s->faults&PS_FAULT_TRACKING) ? 0 :
        reflection*fmin(1,contrast)*pass*sin(PS_TAU*(te+bias_t)/pitch);
    if (o->focus_locked && (!focus_on || (s->faults&PS_FAULT_FOCUS) ||
        (!hold && (reflection<.10 || p->light<.24)))) {
        o->focus_locked=0;
        p->sweep=-1;
        p->ramp=o->focus_um;
        if (on) ++o->recoveries;
    }
    if (focus_on && !o->focus_locked) {
        p->ramp+=p->sweep*5600*h;
        if (p->ramp>350) p->sweep=-1;
        if (p->ramp< -45) { p->sweep=1; ++o->focus_sweeps; }
        /* Require both a usable sum signal and the central branch of
         * the S curve. Zero difference alone also occurs in the dark. */
        if (reflection>.84 && fabs(o->focus_signal)<.56) o->focus_locked=1;
    }
    const int signal=o->focus_locked && (!dropout || hold) && !(s->faults&PS_FAULT_TRACKING);
    if (!signal && o->tracking_locked && on) ++o->recoveries;
    if (!signal || p->carriage || !on) {
        o->tracking_locked=0;
    }
    const double available=s->bus_voltage*.27;
    const double power=(focus_on || lowering) ? (available<1.45 ? available : 1.45) : 0;
    /* Controlled radial search when the differential signal is lost.
     * Reverse at a measured lens displacement. Recover on return of
     * contrast, even if the spindle never stopped. */
    if (!signal && o->focus_locked) {
        if (!p->signal_loss) p->signal_loss=1;
        if (fabs(p->reacquire)>15) p->signal_loss=-copysign(1,p->reacquire);
        p->reacquire+=h*3500*p->signal_loss;
    } else p->signal_loss=p->reacquire=0;
    const int catch_track=on && signal && !p->carriage;
    double target=catch_track ? x : p->reacquire;
    double target_v=catch_track ? vx : 0;
    /* The lens does not snap to the suspension centre during coarse
     * travel or to a new moving setpoint at capture. Hand over from
     * its current position and velocity with a quintic blend. Leave
     * the measured surface and locked tracking bandwidth untouched. */
    if(catch_track!=p->following || (jump && catch_track)) {
        p->following=catch_track;
        p->transfer_x=o->tracking_um;
        p->transfer_v=p->vx;
        p->transfer_age=0;
        const double travel=fabs(target-p->transfer_x);
        p->transfer_time=ps_clip(sqrt(6*travel/5.e6),.0025,.008);
    }
    const int transfer=p->transfer_age<p->transfer_time;
    if(transfer) {
        const double u=p->transfer_age/p->transfer_time;
        const double blend=u*u*u*(10+u*(6*u-15));
        const double rate=30*u*u*(1-u)*(1-u)/p->transfer_time;
        const double prior=p->transfer_x+p->transfer_v*p->transfer_age;
        target_v=p->transfer_v+blend*(target_v-p->transfer_v)+rate*(target-prior);
        target=prior+blend*(target-prior);
        p->transfer_age+=h;
    }
    const int n=(c->fidelity==PS_DETAILED ? 4 : c->sample_rate<40000 ? 2 : 1);
    const double lens_velocity=p->vx;
    const double focus_velocity=p->vz;
    const double dt=h/n;
    /* Reduce lens/disc closing speed on the approaching shoulder of
     * the reflection peak before handing over to the fine loop. The
     * relative-speed estimate represents the focus brake in US6633522B2.
     * Fade in radial bandwidth over several track crossings so a new
     * target cannot put a full voltage step into a stationary coil. */
    const double closing=(p->vz-vz)*fe;
    const int brake=!o->focus_locked && reflection>.16 && closing>0;
    /* Close the error amplifiers progressively when leaving search.
     * A sudden gain step would inject a current impulse into the
     * objective at every lock, even at zero spindle speed. */
    if(!o->focus_locked) p->focus_gain=0;
    else p->focus_gain+=(1-p->focus_gain)*h/(.00034+h);
    if(!catch_track || jump) p->tracking_gain=0;
    if(catch_track && !transfer) p->tracking_gain+=(1-p->tracking_gain)*h/(.00042+h);
    const double fband=o->focus_locked ? (3800+((dvd ? 13200 : 10900)-3800)*p->focus_gain)*
        (hold ? 1 : sqrt(p->light)) : brake ? 3800 : 1250;
    const double capture=catch_track ? p->tracking_gain*(hold?1:sqrt(fmin(rf,1)))/(1+fabs(te)/(2*pitch)) : 0;
    const double tband=1650+capture*((dvd ? 15800 : 12200)-1650);
    /* Pull-in depends on both spot position and relative velocity
     * (JP2576217B2). Estimate the excursion remaining in each damped
     * loop from its position and velocity error at this sample. A fast
     * pass through zero is not capture. Use the wider tracking window
     * only after acquisition, to tolerate normal detector noise. */
    const double radial_v=(vx-p->vx)/tband;
    const double axial_v=(vz-p->vz)/fband;
    const double radial_limit=pitch*(o->tracking_locked ? .24 : .10);
    const double axial_limit=(dvd ? .65 : 1.2)*(o->tracking_locked ? 1 : .5);
    o->tracking_locked=catch_track && !transfer &&
        te*te+radial_v*radial_v < radial_limit*radial_limit &&
        fe*fe+axial_v*axial_v < axial_limit*axial_limit;
    if (o->tracking_locked) p->jumping=0;
    for (int j=0;j<n;++j) {
        const double t=j*dt;
        /* Withdraw at the search speed. At the reflection shoulder
         * match the stopping ramp instead of applying the full
         * out-of-focus distance as a step to the fast controller. */
        const double withdraw=o->focus_um+ps_clip(-42-o->focus_um,-7.4,7.4);
        const double stop=o->focus_um+ps_clip(fe,-2.35,2.35)+vz*t;
        const double fgoal=lowering ? withdraw : o->focus_locked ? z+vz*t+bias_f : brake ? stop : p->ramp;
        lens(&o->focus_um,&p->vz,&o->focus_a,fgoal-o->focus_um,
             (o->focus_locked || brake) ? vz : 0,fband,97,PS_TAU*47,0,0,power,dt);
        double e=target+target_v*t-o->tracking_um+(catch_track ? bias_t : 0);
        /* Track counter supplies direction outside the local TE lobe.
         * Limit the approach velocity so the reverse drive can brake
         * before overshooting the destination. */
        if (catch_track && !transfer && fabs(e)<.18*pitch)
            e=sin(PS_TAU*e/pitch)*pitch/PS_TAU;
        const double bound=1.65*sqrt(1.5*92e6*power*fabs(e))/tband;
        lens(&o->tracking_um,&p->vx,&o->tracking_a,ps_clip(e,-bound,bound),target_v,
             tband,92,PS_TAU*55,accel,p->base_estimate,power,dt);
    }
    s->focus_error=fe;
    /* Equal and opposite reaction of the 0.19 g suspended objective.
     * vx is relative to the sled in um/s. */
    p->lens_reaction=-.00019e-6*((p->vx-lens_velocity)/h+accel);
    s->radial_error=te*.001;
    /* First-order channel clock recovery and speed qualification. */
    p->clock+=(s->rpm-p->clock)*h/(.002+h);
    o->clock_error=on ? (p->clock-s->target_rpm)/s->target_rpm : 0;
    if (o->tracking_locked && fabs(o->clock_error)<.018 && fabs(s->rpm-s->target_rpm)<.02*s->target_rpm) d->settle+=h;
    else d->settle=0;
    qualify_speed(d,d->settle>.006);
    s->locked=o->speed_stage==4 && d->settle>.006;
    s->seek_busy=on && !o->tracking_locked;
    s->read_gate=s->locked && !dropout && d->cmd.gate==PS_READ;
    s->write_gate=s->locked && d->cmd.gate==PS_WRITE;
    s->head_load=ps_decay_tail(s->head_load+(o->focus_locked-s->head_load)*h/(.003+h));
    /* Orthogonal reaction and twist, with reciprocal projection back
     * into the sensor axes. The observer never drives the mechanics. */
    const double f=o->focus_a, t=o->tracking_a;
    const double bend=yoke_tick(&p->yoke[0],f+.22*t);
    const double yaw=yoke_tick(&p->yoke[1],t-.19*f);
    const double twist=yoke_tick(&p->yoke[2],.54*f-.43*t);
    p->flex_f=bend-.19*yaw+.54*twist;
    p->flex_t=.22*bend+yaw-.43*twist;
    /* Two support reactions and rail bending change how each yoke
     * mode radiates as the pickup traverses the disc. */
    const double reach=(s->radius-c->inner_mm)/(c->outer_mm-c->inner_mm);
    /* Net inertial reaction of the suspended objective, after winding
     * force and suspension forces cancel at equilibrium. The radial
     * component changes moment arm as the rail support moves. */
    const double focus_load=-.00019e-6*(p->vz-focus_velocity)/h;
    /* The deck already receives the common sled acceleration through
     * the mounts. Only differential motion bends the pickup shoe.
     * Retain the full absolute reaction in the sled equation above. */
    const double radial_load=-.00019e-6*(p->vx-lens_velocity)/h;
    d->audio.objective_load=3.6*(focus_load+(.54-.28*reach)*radial_load);
    const double bow=4*reach*(1-reach);
    d->audio.pickup_velocity=(1-.23*reach)*p->yoke[0].v
                           -(.83-.22*bow)*p->yoke[1].v
                           +(.46+.13*reach)*p->yoke[2].v;
    d->audio.mesh_load=fmin(1.5,fabs(p->flank_force)/1.17);
    /* A small fraction of local yoke motion reaches the base. The
     * primary drive at the bearings is the net inertial reaction.
     * Using full resonant velocity as a force here would count the
     * yoke peak twice when a beam mode happens to coincide with it. */
    const double normal=focus_load+.19*p->yoke[0].v;
    const double moment=.44*radial_load+.12*p->yoke[1].v+.07*p->yoke[2].v;
    d->audio.rail_input[0]=(1-reach)*normal+moment;
    d->audio.rail_input[1]=reach*normal-moment;
}
