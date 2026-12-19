/* SPDX-License-Identifier: GPL-2.0-or-later
 * One effective radial bearing. The unwrapped relative motions of the
 * rings, cage and a rolling element determine contact times. The reduced
 * model groups equivalent balls passing one surface feature. */
#include "ps_internal.h"

static double wrap(double x) { return x-floor(x); }

/* Local curvature over one rough patch. Compression-only Hertz load.
 * w is the contact half-width in cycles of the rolling path. */
static double contact(double path,double w)
{
    const double u=(path-floor(path+.5))/w;
    const double compression=1-u*u;
    return compression>0 ? compression*sqrt(compression) : 0;
}

void ps_rolling_tick(ps_drive *d)
{
    const ps_config *c=&d->c;
    ps_state *s=&d->s;
    const double travel=wrap(s->phase-d->previous_phase);
    d->previous_phase=s->phase;
    const double speed=ps_clip(s->rpm/c->nominal_rpm,0,1.5);
    const double load=fabs(s->torque)/(c->torque_constant*c->max_current);
    const double damage=(s->faults&PS_FAULT_BEARING) ? 1 : c->wear*c->wear;
    /* Pure rolling plus a small traction perturbation caused by load.
     * The same cage displacement affects both races with opposite sign. */
    const double slip=.00045*load*(1+4*damage);
    s->cage_turn=wrap(s->cage_turn+travel*d->cage_ratio*(1-slip));
    s->ball_turn=wrap(s->ball_turn+travel*d->spin_ratio*(1-slip));
    const double paths[]={c->balls*(s->phase-s->cage_turn),
                          c->balls*s->cage_turn,2*s->ball_turn};
    /* A rolling element presents its two sides once per spin. Nonuniform
     * load on the contact paths comes from runout and slow preload drift. */
    const double width[]={.032,.042,.030};
    const double participation[]={1,.47,.54};
    const double relax[]={.10,.37,.53};
    const double variation[]={.12,.38,.38};
    double force=0;
    for (unsigned i=0;i<3;++i) {
        uint32_t n=(uint32_t)s->frame+c->seed+(i+1)*UINT32_C(0x9e3779b9);
        n=(n^(n>>16))*UINT32_C(0x7feb352d);
        n=(n^(n>>15))*UINT32_C(0x846ca68b);
        const double k=d->dt/relax[i];
        d->pressure[i]+=sqrt(6*k)*((n^(n>>16))/2147483648.-1)-k*d->pressure[i];
        const double preload=ps_clip(1+variation[i]*d->pressure[i]+.16*s->vibration,.15,2);
        const double compression=contact(paths[i],width[i])*preload;
        /* Finite contact compliance also limits high-frequency energy. */
        d->traction[i]+=(compression-d->traction[i])*d->dt/(.000045+d->dt);
        force+=participation[i]*d->traction[i];
    }
    /* Preserve the fixed ring's contribution separately for transmission
     * through its seat. Mechanical drag still sees every contact. */
    d->audio.outer_force=participation[1]*d->traction[1]*speed*(1+1.6*damage);
    s->bearing_force=force*speed*(1+1.6*damage);
    s->rolling_drag=d->nominal_drag*.043*s->bearing_force;
}
