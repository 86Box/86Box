/* SPDX-License-Identifier: GPL-2.0-or-later
 * Local projection of the air bearing and the relative head/disc geometry.
 * Seagate ST-506 Service Manual (May 1982), pp. 11, 24 of PDF:
 * https://www.minuszerodegrees.net/manuals/Seagate/Seagate%20ST506%20-%20Service%20Manual%20-%20May82.pdf
 * ST-506/412 OEM Manual, p. 6 of PDF (motor isolation and HDA circulation):
 * https://www.minuszerodegrees.net/manuals/Seagate/Seagate%20ST506%20ST412%20-%20OEM%20Manual.pdf
 * EP0129973B1: differential expansion in open-loop head positioning.
 * US20030210060A1: repeatable and non-repeatable spindle runout.
 * Except for the ST-506 clearance endpoints and normal write current,
 * these are bounded engineering estimates, not factory calibrations.
 */
#include "ps_footprint.h"
#include <math.h>
#include <string.h>

static double bound(double x,double lo,double hi)
{
    return x<lo?lo:x>hi?hi:x;
}

void ps_footprint_apply(const ps_config *c,const ps_state *motion,double turn,ps_pass *p)
{
    if(!c||!motion||!p||c->kind!=PS_ST506||!motion->locked||motion->seek_busy||
       !(c->track_pitch_mm>0&&c->outer_mm>c->inner_mm&&c->nominal_rpm>0&&c->voltage>0)||
       !isfinite(turn)||!isfinite(motion->winding_c)||!isfinite(motion->vibration)||
       !isfinite(motion->bus_voltage)||!isfinite(p->radius_mm)||!isfinite(p->rpm))return;

    /* Common expansion of the aluminum base and disc largely cancels.
     * Estimate 10% of the motor's rise within the isolated HDA and
     * only a fifth of that differential between disc and actuator. */
    const double rise=bound((motion->winding_c-24)*.10,-4,18);
    const double thermal_mm=23e-6*p->radius_mm*rise*.20;

    /* Geometric center offset fixed to the spindle, independent of the
     * mass imbalance already in ps_servo's radial_error. Do not apply
     * radial_error or the dynamic imbalance displacement a second time. */
    const uint32_t key=c->seed*UINT32_C(2654435761);
    const double phase=6.283185307179586*((turn-floor(turn))+key/4294967296.);
    const double eccentric_mm=.0006*cos(phase);
    p->offtrack+=bound((thermal_mm+eccentric_mm)/c->track_pitch_mm,-.08,.08);

    /* ST-506: 19 to 24 microinches (each +/-3) from ID to OD. Use
     * that slope as a family proxy. A reduced thin-film wedge has
     * load proportional to surface velocity / gap^2 at fixed geometry.
     * Model only excess spacing: the reference pulse width already
     * includes flight at the local radius, one microinch below nominal.
     * Axial wobble and vibration perturb this clearance, in micrometres. */
    const double u=bound((p->radius_mm-c->inner_mm)/(c->outer_mm-c->inner_mm),0,1);
    const double nominal_um=.0254*(19+5*u);
    const double speed=bound(p->rpm/c->nominal_rpm,0,2);
    const double lift=nominal_um*(sqrt(speed)-1);
    const double wobble=.009*u*sin(phase)+.022*bound(motion->vibration,-1,1);
    p->spacing_um+=bound(.0254+lift+wobble,0,.0762);

    /* The two named ST-506 models source +/-25 mA. The reduced-current
     * input is a distinct cable signal and is not inferred from radius.
     * Preserve the other drives' calibrated nominal current and any
     * regulator clipping already applied to the default 35 mA pass. */
    const char *name=c->profile?ps_profile_name(c->profile):NULL;
    if(name&&(!strcmp(name,"seagate-st506")||!strcmp(name,"seagate-st506-early")))
        p->write_ma*=25./35.;

    /* Copper resistance moves the regulator compliance knee slightly.
     * Apply just the ratio of hot to cold compliance, not a second rail
     * derating. Above both knees the drive remains current regulated. */
    const double rail=motion->bus_voltage/(.85*c->voltage);
    const double cold=bound(rail,0,1);
    const double hot=bound(rail/(1+.00393*rise),0,1);
    if(cold>0)p->write_ma*=hot/cold;
}
