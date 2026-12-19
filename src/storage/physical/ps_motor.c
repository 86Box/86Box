/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_internal.h"
#include "mini_fw.h"
#include <float.h>

/* At zero speed and zero duty the passive winding decays to an exact
 * floating-point fixed point, often a nonzero subnormal. Preserve those
 * bits for restart. Once a full tick leaves every branch unchanged, the
 * winding can only cool, decreasing R and hence 1-exp(-hR/L). A smaller
 * relaxation step also rounds back to the same currents. Firmware drives
 * can switch the winding topology and must always use the full solver. */
static void parked_tick(ps_drive *d)
{
    const ps_config *c=&d->c;
    ps_state *s=&d->s;
    const double h=d->dt/d->substeps;
    const double load=c->kind>=PS_CD ? 0 : s->head_load;
    const double lens=fabs(d->pickup.state.focus_a)+fabs(d->pickup.state.tracking_a);
    const double actuator=c->kind<=PS_FLOPPY_525 ? d->head.rail_a : fabs(s->actuator_current);
    const double supply=c->voltage-c->supply_r*(actuator+lens+.06*s->write_gate+fabs(d->loader.current));
    if (c->balls) ps_rolling_tick(d);
    s->contact=ps_clip(.24*c->wear*load,0,1);
    for (unsigned j=0;j<d->substeps;++j) {
        s->bus_voltage+=(ps_clip(supply,.01,c->voltage)-s->bus_voltage)*h/(.00033+h);
        /* I squared underflows exactly. Retain the original substeps
         * for cooling and the free-running PWM carrier. */
        s->winding_c-=h*((s->winding_c-24)*.16)/8;
        if (d->substeps>1) {
            d->ripple+=22000*h;
            if (d->ripple>=1) d->ripple-=1;
        }
    }
}

/* Closed-loop equivalent brushless drive. SI units at the spindle.
 * Integrate the RL branch analytically over each commutation interval.
 * Back EMF and torque share Ke = Kt in SI units. */
static void motor_tick(ps_drive *d)
{
    const ps_config *c = &d->c;
    ps_state *s = &d->s;
    const double h = d->dt/d->substeps;
    const double speed_ratio = d->mfm.mini && !d->mfm.fallback ? mini_fw_rpm_factor(d->mfm.mini) : 1;
    const double rpm = (d->scsi.signals & PS_SCSI_MOTOR) ? d->scsi.motor_rpm : s->target_rpm;
    const double target = d->scsi.inhibit>0 ? 0 : speed_ratio*rpm*PS_TAU/60;
    /* ST-225 START energizes two phase windings in series. Reduce
     * the pair to its line resistance, inductance and flux linkage.
     * The controller changes connection after counting Hall events. */
    const double series = d->mfm.io.bipolar ? 2 : 1;
    const double kt = c->torque_constant*series;
    /* Optical heads have no contact drag. Their coils draw rail current. */
    const double load = c->kind >= PS_CD ? 0 : s->head_load;
    const double lens = fabs(d->pickup.state.focus_a) + fabs(d->pickup.state.tracking_a);
    const double old_omega = d->omega;
    const double fault = !!(s->faults & PS_FAULT_BEARING);
    const double rub = !!(s->faults & PS_FAULT_RUB);
    const double v0 = c->voltage * ((s->faults & PS_FAULT_SUPPLY) ? .52 : 1);
    const double drag = d->nominal_drag * (1 + .6*c->wear + 1.4*fault);
    /* Speed governor. The ratio of angular momentum to rated torque
     * sets the ideal acceleration time. Scale the capture time with it,
     * bounded by the response of the speed detector and controller. */
    const double inertia_per_amp = c->inertia/kt;
    const double governor_speed = c->kind >= PS_CD ? target : d->drag_speed;
    const double tau = ps_clip(.075*governor_speed*inertia_per_amp/c->max_current,.035,.205);
    const double kp = inertia_per_amp/tau;
    const double ki = .36*kp/tau;

    /* Equivalent power-off brake. ST-506 has a spring brake. The
     * 8425SA coast constrains net torque, not brake construction. */
    if (d->brake_torque)
        d->brake += ((!target && d->omega>0) - d->brake)*d->dt/(.008+d->dt);
    /* ST-225 OEM rev F §8.2: the output drivers self-bias from back
     * EMF at power loss. Fit the release of the powered driver bias
     * and effective parallel paths to the measured 4x coast sweep.
     * The circuit constants cannot be identified from sound alone.
     * Keep bias state across short interruptions and spin restarts. */
    double brake_paths=0;
    if (d->self_bias) {
        d->driver_bias+=((target>0)-d->driver_bias)*d->dt/((target?.035:2.60)+d->dt);
        if (!target && d->omega>0) {
            double u=ps_clip((.48-d->driver_bias)/.245,0,1);
            double release=.055+.945*u*u*(3-2*u);
            /* As generated voltage falls, fewer output devices can
             * conduct. This is equivalent conductance in units of 1/R. */
            double v=kt*d->omega/1.69, v3=v*v*v;
            brake_paths=release*(.61+.82*v3*v3/(1+v3*v3));
        }
    }
    if (c->balls) ps_rolling_tick(d);
    s->commutation_torque=s->breakaway_torque=0;
    for (unsigned j=0; j<d->substeps; ++j) {
        double angle = PS_TAU*s->phase + d->rotor_offset;
        double ratio = d->omega / d->drag_speed;
        /* Reduced Hall speed detector and integrator lag. */
        if (d->index_recal)
            d->sensed_speed+=(d->omega-d->sensed_speed)*h/(.018+h);
        else d->sensed_speed=d->omega;
        double err = target - d->sensed_speed;
        /* Supply the estimated running losses separately. The available
         * headroom limits accelerating torque with a continuous slope,
         * so current can taper before the rotor reaches the set point.
         * The trim integrator sees only the unsaturated fraction of
         * the error, and corrects residual drag and commutation losses. */
        const double feed = d->nominal_drag *
            (1+.6*c->wear)*(.46+.25*ratio+.29*ratio*ratio+
            (.23+1.7*.24*c->wear)*load)/kt;
        const double base = ps_clip(feed+d->integral,-.65*c->max_current,c->max_current);
        const double room = err>=0 ? c->max_current-base : .65*c->max_current+base;
        const double demand = kp*err;
        const double fraction = room/sqrt(room*room+demand*demand+1e-24);
        double ref = base+demand*fraction;
        /* Soft-start the spindle bridge after a disc change. Limit
         * the current command upstream of back EMF and winding losses.
         * Braking and ordinary speed changes keep full authority. */
        if (c->kind>=PS_CD && target && (!d->loader.directory_valid || d->loader.current_limit<1)) {
            double *limit=&d->loader.current_limit;
            /* Budget acceleration torque J*omega/t for gentle lead-in
             * acquisition. Full current is available after validation. */
            const double ceiling=d->loader.directory_valid ? 1 :
                fmin(1,(inertia_per_amp*target/.95+feed)/c->max_current);
            *limit+=(ceiling-*limit)*h/(.115+h);
            if (ceiling==1 && *limit>.9999) *limit=1;
            ref=fmin(ref,*limit*c->max_current);
        }
        if (!target) d->integral = 0;
        else {
            const double offset = err/(.012*target);
            const double trim = fraction*fraction/(1+offset*offset);
            d->integral = ps_clip(d->integral + ki*err*trim*h,
                                  -.65*c->max_current,c->max_current);
        }
        double resistance = series*c->winding_r*(1+.00393*(s->winding_c-24));
        if (brake_paths>0) resistance/=brake_paths;
        const double actuator = c->kind<=PS_FLOPPY_525 ? d->head.rail_a : fabs(s->actuator_current);
        double supply = v0 - c->supply_r*(fabs(s->current*s->duty)+actuator+lens+.06*s->write_gate+fabs(d->loader.current));
        s->bus_voltage += (ps_clip(supply,.01,c->voltage)-s->bus_voltage)*h/(.00033+h);
        double emf = kt*d->omega;
        s->duty = target ? ps_clip((emf + ref*resistance)/s->bus_voltage,-1,1) : 0;
        /* Equivalent shorted winding during power-off. Generator current
         * opposes rotation and dissipates the stored kinetic energy.
         * The ST3120A reference constrains coast time, not topology. */
        const double loop_r=resistance+(!target ? d->brake_ohms : 0);
        double equilibrium = target ? (s->bus_voltage*s->duty-emf)/resistance :
                             brake_paths>0 ? -emf/resistance :
                             d->brake_ohms>0 ? -emf/loop_r : 0;
        /* The return path sets the RL time constant but only winding
         * resistance heats the copper. Do not energize a stopped motor. */
        const double alpha=d->substeps==1 && !brake_paths && (target||!d->brake_ohms)
                           ? d->winding_alpha : -expm1(-h*loop_r/(series*c->winding_l));
        if (d->substeps != 1) {
            /* In detailed mode resolve the switching carrier and winding heat. */
            /* Integrate the on-time across both PWM edges. A point sample
             * quantizes the duty and can make the speed loop hunt. */
            const double advance = 22000*h;
            const double end = d->ripple + advance;
            const double duty = fabs(s->duty);
            /* Duty is in [0,1] and a substep spans at most 1/8 turn
             * of the PWM carrier. Integrate the same two intervals,
             * bypassing the second interval unless an edge was crossed. */
            double on = (end<duty ? end : duty) - (d->ripple<duty ? d->ripple : duty);
            if (end>=1) {
                d->ripple=end-1;
                on+=d->ripple<duty ? d->ripple : duty;
            } else d->ripple=end;
            double applied = copysign(s->bus_voltage*(on/advance),s->duty);
            if (target) equilibrium = (applied-emf)/resistance;
        }
        /* Reduced sensorless start. Estimate an audible low-speed
         * current regulator from the ~800 Hz harmonic spacing in the
         * slim drive. As the back EMF becomes usable the normal bridge
         * takes over. Both paths command the same mean voltage. */
        if(d->slim_start && target && ref>0 && emf<.137) {
            double blend=ps_clip((.137-emf)/.039,0,1);
            blend*=blend*(3-2*blend);
            /* Keep holding current between pulses until the mean
             * torque can sustain rotation against bearing drag. */
            const double margin=ps_clip((ref*kt/drag-.46)/.51,0,1);
            blend*=margin*margin*(3-2*margin);
            /* A current-controlled switching cycle stretches with
             * incremental inductance. Use the actual electrical angle
             * to estimate pole saliency and winding transfer ripple. */
            const double electrical=angle*c->pole_pairs;
            const double inductance=1+.012*sin(2*electrical)+.009*sin(6*electrical);
            const double advance=800*h/inductance;
            const double rail=fmin(s->bus_voltage,fmax(3.3,emf+ref*resistance));
            const double duty=ps_clip((emf+ref*resistance)/rail,0,1);
            const double end=d->launch_phase+advance;
            /* Split the active time between two half-cycles. A small
             * imbalance in the conducting paths leaves the fundamental
             * alongside the two switching edges per electrical cycle. */
            const double skew=.09*sin(electrical)*fmin(duty,1-duty);
            const double first=.5*duty+skew,second=.5*duty-skew;
            double on=fmin(end,first)-fmin(d->launch_phase,first)
                     +ps_clip(end-.5,0,second)-ps_clip(d->launch_phase-.5,0,second);
            d->launch_phase=end;
            if(end>=1) {
                d->launch_phase-=1;
                on+=fmin(d->launch_phase,first);
            }
            const double pulsed=(rail*on/advance-emf)/resistance;
            equilibrium+=blend*(pulsed-equilibrium);
        }
        s->current += (equilibrium-s->current)*alpha;
        s->current = ps_clip(s->current,target ? -c->max_current : -d->brake_limit,c->max_current);
        double r = sin(angle);
        const double motor_turn=c->kind==PS_FLOPPY_525 ?
            (s->revolutions%7 + angle/PS_TAU)*(26./7.) : angle/PS_TAU;
        const double commutations=(d->single_hall ? 2 : 6)*c->pole_pairs;
        double cog = sin(PS_TAU*commutations*motor_turn);
        double edge = ps_clip((r-.7)*3.34,0,1);
        s->contact = ps_clip(rub*(.18+.82*edge)+.24*c->wear*load,0,1);
        /* Resolve current transfer on actual rotor sector crossings. The
         * two-coil Hall drive alternates every electrical half-turn. A
         * three-phase bridge changes one conducting leg every sixth turn.
         * The outgoing winding freewheels while the incoming one builds
         * current. Its reduced tangential leverage causes a torque notch.
         * Keep mean winding current and copper losses in the RL branch. */
        /* Rotor phase and the fixed mounting offset are nonnegative.
         * Only the belt drive can exceed two motor turns here. */
        const int sector=(int)((motor_turn-(int)motor_turn)*commutations);
        const int exchange=target && sector!=d->commutation_sector;
        d->commutation_sector=target ? sector : -1;
        if (exchange) {
            d->outgoing_current=d->incoming_current;
            d->incoming_current=0;
        }
        d->outgoing_current*=1-alpha;
        d->incoming_current+=alpha*(s->current-d->incoming_current);
        /* Eccentric air gap varies flux linkage over a revolution. */
        const double transfer=(d->single_hall ? .68 : .27) * (1+.45*c->imbalance*r);
        /* During a chopped launch, current in an already selected leg
         * follows the RL branch. Only the freewheeling phase carries
         * a commutation deficit. A PWM edge is not a sector change. */
        const double deficit=d->slim_start ? .76*d->outgoing_current :
                             s->current-d->incoming_current-.24*d->outgoing_current;
        const double missing=transfer*deficit;
        const double notch=kt*missing;
        s->commutation_torque+=notch/d->substeps;
        s->torque = s->current*kt*(1+.026*cog)-notch;
        s->load_torque = drag*(.46+.25*ratio+.29*ratio*ratio +
            .035*c->imbalance*r + .14*fault*cog + .23*load + 1.7*s->contact);
        s->load_torque += s->rolling_drag;
        s->load_torque += d->brake*d->brake_torque;
        if (s->faults & PS_FAULT_STALL) s->load_torque += c->max_current*c->torque_constant*2;
        /* Static friction holds the rotor until breakaway. A stalled
         * rotor stays in its current sector regardless of elapsed time. */
        /* Current chopping can move the hub a fraction of a turn and
         * let it pause between pulses. Bearing contacts need dwell to
         * regain the full static preload after the first slip. */
        if(d->slim_start) {
            if(d->omega>0) d->static_preload=0;
            else if(!target) d->static_preload=1;
            else d->static_preload+=(1-d->static_preload)*h/(.022+h);
        }
        if (d->omega==0 && s->torque>0) {
            const double stiction=drag*(.30+.55*c->wear)*d->static_preload;
            if (s->torque<=s->load_torque+stiction) s->load_torque=s->torque;
            else {
                s->breakaway_torque=stiction;
                if(d->slim_start) d->static_preload=0;
            }
        }
        double before = d->omega;
        d->omega = ps_clip(before+h*(s->torque-s->load_torque)/c->inertia,0,PS_TAU*400);
        if (d->omega == 0) s->load_torque = fmax(0,s->torque);
        s->phase += .5*(before+d->omega)*h/PS_TAU;
        if (s->phase >= 1) { s->phase -= 1; ++s->revolutions; }
        s->vibration = ps_clip(ratio*ratio*(c->imbalance*r + fault*.26*cog + .35*rub*edge),-1,1);
        s->winding_c += h*(s->current*s->current*resistance-(s->winding_c-24)*.16)/8;
        s->winding_c = ps_clip(s->winding_c,24,200);
    }
    s->rpm = d->omega*(60/PS_TAU);
    s->acceleration = (d->omega-old_omega)/d->dt;
}

void ps_motor_tick(ps_drive *d)
{
    const ps_state *s=&d->s;
    if (s->target_rpm || d->omega || s->faults || d->c.kind==PS_ST506) {
        d->parked_winding=0;
        motor_tick(d);
        return;
    }
    if (d->parked_winding) {
        parked_tick(d);
        return;
    }
    const double current=s->current, incoming=d->incoming_current, outgoing=d->outgoing_current;
    motor_tick(d);
    d->parked_winding=!d->omega && !s->duty && !s->breakaway_torque &&
        fabs(current)<DBL_MIN && fabs(incoming)<DBL_MIN && fabs(outgoing)<DBL_MIN &&
        s->current==current && d->incoming_current==incoming && d->outgoing_current==outgoing;
}
