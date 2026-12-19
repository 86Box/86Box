/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Media transport on the drive's mechanical clock. Mechanism references:
 * US20050114872A1 (belt, compound pinion, tray rack and sliding lift cam),
 * US5956205A and JPH0319166A (eject plate, trigger and shutter opener),
 * US4839757A (lever, collet and sequential head load).
 * These are representative mechanisms. Masses, spring rates, transmission
 * losses and radiation gains are engineering estimates, not factory data.
 */
#include "ps_internal.h"
#include "ps_loader.h"
#include <string.h>

/* m of travel. The lift cam continues after the tray reaches its stop. */
#define RACK .131
#define LIFT .016
#define TOTAL (RACK+LIFT)
#define PINION .000120 /* 4.2 mm pitch radius / 35:1 total reduction */

static double stroke(const ps_drive *d)
{
    return d->c.kind==PS_FLOPPY_35 ? .086 : .121;
}

static double lever(const ps_drive *d)
{
    return d->c.kind==PS_FLOPPY_35 ? .007 : .022;
}

static double ease(double u)
{
    u=ps_clip(u,0,1);
    return u*u*(3-2*u);
}

/* Exact dry friction projection for one step. At rest the reaction can
 * balance any applied force below breakaway without numerical chatter. */
static double friction(double speed,double dv)
{
    return speed>dv ? speed-dv : speed< -dv ? speed+dv : 0;
}

static int crossed(double from,double to,double mark)
{
    return (from<mark&&to>=mark)||(from>=mark&&to<mark);
}

static void contact_init(ps_contact *p,double dt,const double hz[4],double q)
{
    for(unsigned i=0;i<4;i++) {
        const double a=PS_TAU*hz[i]*dt;
        const double r=exp(-a/(2*q));
        p->pole[i].c=r*cos(a);
        p->pole[i].s=r*sin(a);
    }
}

void ps_loader_initial(ps_drive *d,int closed)
{
    ps_loader *l=&d->loader;
    memset(l,0,sizeof(*l));
    l->toc_tracks=1;
    const int optical=d->c.kind>=PS_CD;
    const int small=d->c.kind==PS_FLOPPY_35;
    if(!optical&&!small&&d->c.kind!=PS_FLOPPY_525) return;
    /* Local bending of the stop tab, switch leaf and hub retainer.
     * Short wavelengths radiate near the slot before the mount moves. */
    contact_init(&l->stop,d->dt,(double[]){1410,2470,3890,5230},6);
    contact_init(&l->latch,d->dt,(double[]){1920,2780,4210,6320},9);
    contact_init(&l->chuck,d->dt,(double[]){478,872,1680,2940},optical?9:5);
    if(d->quick_tray) {
        contact_init(&l->stop,d->dt,(double[]){610,1290,2060,4420},7);
        contact_init(&l->latch,d->dt,(double[]){1410,1820,2230,5170},6);
    }
    if(closed) {
        l->target=l->loaded=l->media=1;
        l->position=l->clamp=1;
        l->shutter=small;
        l->x=optical ? TOTAL : stroke(d);
        if(!optical) l->y=lever(d);
    }
    /* Chassis rail, carrier bending, latch, spring, bezel and cover.
     * Each mode is a damped complex pole driven by local reaction forces. */
    static const double frequency[3][6]={
        {211,571,1360,2120,2760,4370},
        {237,418,690,1150,1770,3280},
        {246,493,750,1110,1740,3120}
    };
    static const double q[6]={4,5,6,8,7,5};
    for(unsigned i=0;i<6;i++) {
        static const double quick[6]={171,486,610,1400,1750,2020};
        const double hz=d->quick_tray ? quick[i] : frequency[optical?2:small?0:1][i];
        const double a=PS_TAU*hz*d->dt;
        const double loss=optical && i==0 ? 5.3 : q[i];
        const double r=exp(-a*(1+.45*d->c.mounting)/(2*loss));
        l->mode[i].c=r*cos(a);
        l->mode[i].s=r*sin(a);
    }
}

void ps_loader_reset(ps_drive *d)
{
    ps_loader_initial(d,1);
}

void ps_loader_command(ps_drive *d,unsigned loaded)
{
    ps_loader *l=&d->loader;
    if(d->c.kind>PS_FLOPPY_525&&d->c.kind<PS_CD) return;
    loaded=!!loaded;
    if(l->target==loaded&&!l->stalled) return;
    /* Changing direction does not reset current, belt strain, the
     * moving masses or the acoustic state. */
    l->target=loaded;
    if(d->c.kind>=PS_CD) {
        /* Rubber support and disc contact dissipate hub motion on
         * closure. The unloaded retainer rings freely on release.
         * Retune the losses without resetting an in-flight response. */
        const double q=loaded ? (l->media?2.45:3.6) : 4.5;
        if(d->quick_tray)
            contact_init(&l->chuck,d->dt,(double[]){437,1410,1810,2240},loaded?4:6);
        else contact_init(&l->chuck,d->dt,(double[]){478,872,1680,2940},q);
    }
    l->button=l->button_speed=0;
    l->ejecting=0;
    l->verify=0;
    l->directory_valid=0;
    l->directory_blocks=l->lens_wait=0;
    l->focus_hold=0;
    l->busy=1;
    l->loaded=l->stalled=0;
    l->limit=l->blocked=0;
    l->grip=0;
}

static void switch_off(ps_loader *l,int jam)
{
    l->busy=0;
    l->stalled=jam;
    l->loaded=!jam&&l->target;
}

static double surface(double coordinate,uint32_t seed);

/* Participating mass of the upper bridge and supported disc. */
static double bridge_mass(const ps_loader *l)
{
    return .042+(l->media?.008:0);
}

/* Rack coordinate is positive inwards. Solve a brushed motor, the
 * reduction and elastic belt separately from the driven tray. The belt
 * can slip, and changing flanks takes up clearance before it loads. */
static void optical_motion(ps_drive *d)
{
    ps_loader *l=&d->loader;
    const double h=d->dt,wear=d->c.wear;
    const int drive=l->busy ? (l->target ? 1 : -1) : 0;
    const int jam=!!(d->s.faults&PS_FAULT_STALL);
    const double rail=fmin(5.,d->c.voltage*(5./12.))*
                      ((d->s.faults&PS_FAULT_SUPPLY) ? .52 : 1);
    const double r=10.4+d->c.supply_r;
    const double ke=.0046; /* V s/rad == N m/A */
    /* Reduce drive over the run-out before hitting the limit switch.
     * The deck cam still needs torque, even at low rack speed. */
    const double remaining=drive>0 ? TOTAL-l->x : l->x;
    const double ramp=.68+.32*ease(l->limit/.054);
    const double approach=.73+.27*ease(remaining/.019);
    const double voltage=drive*rail*(d->quick_tray || d->c.kind==PS_DVD ? 1 : .945)*ramp*approach;
    /* Backward Euler for the winding, including a shorted brake on
     * the loading motor when the end switch cuts power. */
    l->current+=h*(voltage-ke*l->omega-r*l->current)/(.00064+h*r);
    const double armature=l->current*ke;
    /* Pulley eccentricity modulates belt extension and reflected torque.
     * Use the same instantaneous lever for virtual work in both directions. */
    const double pulley=cos(.25*l->angle);
    const double radius=(d->quick_tray?.000159:PINION)*(1+(.008+.014*wear)*pulley+.004*cos(l->angle));
    const double speed=l->omega*radius;
    const double slack=.00008+.00012*wear;
    const double stiffness=14800*(1-.37*wear);
    const double traction=6.9-2.8*wear;
    l->belt+=(speed-l->v)*h;
    double extension=l->belt-ps_clip(l->belt,-slack,slack);
    const double vmax=traction/stiffness;
    l->slip=0;
    if(fabs(extension)>vmax) {
        const double excess=extension-copysign(vmax,extension);
        l->belt-=excess;
        l->slip=excess/h;
        extension-=excess;
    }
    double pull=extension ? stiffness*extension+19*(speed-l->v) : 0;
    pull=ps_clip(pull,-traction,traction);
    /* A three-segment commutator has six brush edges per turn.
     * Tooth contact on the driven pulley changes normal force too. */
    const double brush=cos(6*l->angle);
    /* Seven or eleven teeth after the belt reduction. */
    const double mesh=cos((d->quick_tray?1.75:2.75)*l->angle);
    const double torque=armature*(1+.046*brush)-radius*pull-
                        .00000016*l->omega;
    l->omega=friction(l->omega+torque*h/8.4e-8,.000115*h/8.4e-8);
    l->angle+=h*l->omega;
    if(fabs(l->angle)>PS_TAU*4) l->angle-=copysign(PS_TAU*4,l->angle);
    const double x=l->x;
    const double u=ps_clip((x-RACK)/LIFT,0,1);
    const double deck=ease(u);
    /* Virtual work F dx = (weight + spring - chuck attraction) dz.
     * The magnetic clamp pulls the last part of the travel closed. */
    const double slope=.0045*6*u*(1-u)/LIFT;
    const double cam=slope*(1.28+1.6*deck-(l->media?4.7:2.4)*deck*deck*deck);
    /* Once the pinion hands over, the tray and disc no longer slide.
     * The cam then sees slider mass and reflected vertical inertia. */
    const double mass=x<RACK ? .072+.016*l->media : .022+(.11+.016*l->media)*slope*slope;
    const double guide=surface(x/.009,d->c.seed^0x931c12u);
    /* Two shoes cross the same rail finish. As the tray projects out
     * of the slot its weight puts a couple on the guides. */
    const double overhang=fmax(0,1-x/RACK);
    const double guide_rear=surface((x+.036)/.009,d->c.seed^0x931c12u);
    const double drag=(.43+.31*wear+.23*slope+(u>0?.24:0)+.38*overhang*overhang)*
                      (1+.047*mesh+.43*guide+.23*guide_rear);
    l->force=pull;
    if(drive) {
        const double old_v=l->v;
        l->v=jam ? 0 : friction(l->v+h*(pull-cam-2.25*l->v)/mass,h*drag/mass);
        l->x+=h*l->v;
        if(jam) l->stop.impulse+=mass*old_v;
        else l->reaction+=mass*(old_v-l->v)/h;
        /* Gear transfer to the lift slider and the clamp's snap to
         * its pole face transfer momentum into different supports. */
        if(crossed(x,l->x,RACK)) {
            if(l->target) l->stop.impulse+=(.072+.016*l->media)*l->v;
            else l->latch.impulse+=.041*l->v;
        }
        /* Cam unloading releases the switch spring, then the clamp.
         * The follower crosses the opposite face of the transfer slot
         * before the rack picks up the tray. */
        if(!l->target && l->v<0) {
            if(crossed(x,l->x,TOTAL-.00061))
                l->latch.impulse+=sqrt(2*.0035*1.35*.00061);
            if(crossed(x,l->x,RACK+.51*LIFT))
                l->stop.impulse+=.035*l->v;
            if(crossed(x,l->x,RACK+.00053+.00018*wear))
                l->latch.impulse-=.022*l->v;
        }
        /* Runner edges pass the retaining pads at either end of
         * the guide. The projecting tray has more angular play.
         * Available impulse is limited by the moving rail mass. */
        if(!d->quick_tray && (crossed(x,l->x,.036) || crossed(x,l->x,RACK-.036)))
            l->stop.impulse+=.014*l->v;
        /* The open limit feeler makes and breaks before the plastic
         * stop bottoms, in both directions. */
        if(crossed(x,l->x,.0026))
            l->latch.impulse+=copysign(sqrt(2*.0031*.48*.0011),l->v);
        if(l->target && l->v>0) {
            if(crossed(x,l->x,RACK+.00053+.00018*wear)) {
                /* The pin catches the opposite wall of the slot.
                 * The trapped tray loads the compliant face. */
                l->latch.impulse+=.022*l->v;
                l->deck_v-=.022*l->v/bridge_mass(l);
            }
            if(crossed(x,l->x,TOTAL-.00061))
                l->latch.impulse-=sqrt(2*.0022*.39*.00061);
        }
        if(crossed(x,l->x,RACK+.79*LIFT)) {
            /* Let the clamp travel through the remaining air gap.
             * On the return stroke it hits the retaining shoulder. */
            const double gap=.0045*(1-ease(.79));
            if(l->v>0) {
                l->hub_gap=gap;
                l->hub_speed=slope*l->v;
                /* The magnetic pull unloads the retaining bridge
                 * before impact. Release its stored spring work,
                 * 1/2 F x, as the puck leaves the shoulder. The
                 * bridge springs back against the magnetic force. */
                const double preload=l->media ? 2.4 : 1.3;
                l->deck_v+=sqrt(preload*.00032/bridge_mass(l));
            } else {
                l->hub_gap=l->hub_speed=0;
                l->chuck.impulse-=sqrt(2*.042*gap*1.65);
            }
        }
        const int stop=l->x>=TOTAL ? 1 : l->x<=0 ? -1 : 0;
        if(stop) {
            l->x=stop>0 ? TOTAL : 0;
            /* On closing only the lift slider reaches this switch.
             * The tray already transferred its momentum at RACK. */
            if(stop>0) l->latch.impulse+=.022*l->v;
            else l->stop.impulse+=mass*l->v;
            l->v=0;
            if(stop==drive) {
                switch_off(l,0);
                if(l->loaded && l->media) {
                    l->verify=1;
                    l->seat_envelope=1;
                    l->current_limit=0;
                }
            }
        }
        /* An obstruction trips overcurrent/no-progress protection,
         * never the position switch. A new command can retry. */
        l->blocked=fabs(l->v)<.001 ? l->blocked+h : 0;
        l->limit+=h;
        if(l->busy&&(l->blocked>.42||l->limit>8)) switch_off(l,1);
    }
    l->position=fmin(1,l->x/RACK);
    l->velocity=l->x<RACK ? l->v : 0;
    l->clamp=ease((l->x-RACK)/LIFT);
    if(l->hub_gap>0) {
        /* Magnet pulls the floating puck and the turntable towards
         * each other. The supported deck sees the opposite reaction
         * before the puck reaches the contact face. */
        const double a=(l->media ? 3.9 : 2.)/.042;
        const double ratio=.042/bridge_mass(l);
        const double v=l->hub_speed;
        const double dx=h*(v+.5*h*a);
        if(dx>=l->hub_gap) {
            const double hit=sqrt(v*v+2*a*l->hub_gap);
            l->deck_v-=ratio*(hit-v);
            l->chuck.impulse+=.042*hit;
            l->hub_gap=l->hub_speed=0;
        } else {
            l->deck_v-=ratio*h*a;
            l->hub_speed+=h*a;
            l->hub_gap-=dx;
        }
    }
    /* Ripple pressure is proportional to transmitted load. With a
     * stationary motor the teeth and brushes cannot excite the cover. */
    const double moving=fmin(1,fabs(l->omega)*.002);
    const double load=sqrt(fabs(pull)+.18)*(1+.12*pulley);
    const double teeth=cos(PS_TAU*l->x/.00132); /* rack tooth pitch */
    /* A tooth enters and leaves contact in a fraction of a pitch.
     * Resolve its first three orders and vary the pressure with the
     * actual eccentric pulley and the tooth under load. */
    const double third=mesh*(4*mesh*mesh-3);
    const double flank=surface(l->x/.00132,d->c.seed^0x3371cu);
    const double meshing=fmin(1,fabs(l->v)*14);
    const double rack=ease((RACK-l->x)/.00132);
    l->exciter=meshing*load*(.49+.51*rack)*((.012*mesh+.008*(2*mesh*mesh-1)+.012*third)*
                  (1+.45*teeth+.8*flank)+.013*teeth)+
                  moving*.088*fabs(l->current)*(brush+.31*(2*brush*brush-1));
    if(d->quick_tray) {
        /* More flexible, narrower contact. Project the pressure from
         * each loaded tooth through a finite contact arc. */
        const double half=.5+.5*mesh;
        const double fourth=half*half*half*half;
        const double eighth=fourth*fourth;
        const double face=eighth*eighth*eighth*eighth;
        const double pressure=meshing*load*(1+.31*flank+.27*pulley);
        l->exciter=(l->target?.051:.040)*pressure*(face-.09935)+.002*pressure*teeth+
                   moving*.025*fabs(l->current)*brush;
        /* A light pinion radiates the change in contact force.
         * The steady part merely deflects the plastic rack. */
        const double load_now=l->exciter;
        l->exciter=(load_now-l->tooth_load)/(.00009+h)*.00008;
        l->tooth_load+=h*(load_now-l->tooth_load)/(.00009+h);
    }
}

/* 3.5-inch pushbutton. Free play, lift, release, partial ejection and
 * withdrawal are separate strokes (US5956205A). The eject arm pushes
 * the cartridge only while it can reach it. A hand must take it out. */
static void diskette_motion(ps_drive *d)
{
    ps_loader *l=&d->loader;
    const double h=d->dt, length=stroke(d), travel=lever(d);
    const double wear=d->c.wear;
    l->force=0;
    if(l->grip>0) {
        l->grip-=h;
        return;
    }
    if(!l->target && l->y>0 && l->button<.0014) {
        const double mass=.008;
        l->force=1.3-170*l->button;
        l->button_speed+=h*(l->force-9*l->button_speed)/mass;
        l->button+=h*l->button_speed;
        if(l->button>=.0014) {
            l->latch.impulse-=mass*l->button_speed;
            l->button_speed=0;
        }
        return;
    }
    if(l->y>0 || (l->target && l->x>=length)) {
        /* Cam plate and follower. The button loads the return spring
         * on ejection. On insertion the trigger releases that spring. */
        const double y=l->y, u=y/travel, old=l->w, mass=.038;
        const double press=l->target ? 0 : 3.65;
        l->force=2.08-.66*u-press;
        const double force=l->force-.36*ease((u-.35)/.43)-(l->target?8.6:12.0)*old;
        l->w=friction(old+h*force/mass,h*(.18+.16*wear)/mass);
        l->y+=l->w*h;
        l->reaction+=mass*(old-l->w)/h;
        if(crossed(y,l->y,travel*.52)) l->chuck.impulse+=.016*l->w;
        if(crossed(y,l->y,travel*.86)) l->latch.impulse-=.013*l->w;
        if(l->y>=travel || l->y<=0) {
            l->y=l->y>0 ? travel : 0;
            l->latch.impulse+=mass*l->w;
            l->w=0;
            if(l->y==travel && l->target) switch_off(l,0);
            if(!l->y && !l->target) l->ejecting=1;
        }
        l->clamp=ease(l->y/travel);
        return;
    }

    const double x=l->x, old=l->v, mass=.021;
    const double arm=.019, compression=fmax(0,x-length+arm);
    const double spring=compression>0 ? .43+49*compression : 0;
    const double shutter=x>length-.023 && x<length-.002 ?
                         .10+.18*l->shutter : 0;
    const double hand=l->target ? 1.77+.68*l->shutter : l->ejecting ? 0 : -1.32;
    const double damping=l->target ? 4.65 : l->ejecting ? .88 : 3.05;
    const double drag=.24+.11*wear;
    l->force=hand-spring-shutter;
    l->v=friction(old+h*(l->force-damping*old)/mass,h*drag/mass);
    l->x+=h*l->v;
    l->reaction+=mass*(old-l->v)/h;
    if(crossed(x,l->x,length-.023))
        l->latch.impulse+=(l->target?.007:.011)*l->v;
    if(crossed(x,l->x,length-.002)) l->latch.impulse-=.009*l->v;
    l->shutter=ease((l->x-length+.023)/.021);
    if(l->ejecting && crossed(x,l->x,length-arm))
        l->stop.impulse+=.012*l->v;
    if(l->ejecting && !l->v && l->x>0) {
        /* The shell rests in the guides as the finger moves from the
         * button to the exposed edge. Estimated reach / hand speed. */
        l->ejecting=0;
        l->grip=.049/.23;
    }
    if(l->x>=length || l->x<=0) {
        l->x=l->x>0 ? length : 0;
        if(l->x) l->stop.impulse+=mass*l->v;
        else if(!l->target) {
            /* The sprung dust flap returns to its bezel once clear. */
            l->stop.impulse-=sqrt(2*.0025*.09*.006);
            switch_off(l,0);
        }
        l->v=0;
    }
    l->position=l->x/length;
    l->velocity=l->v;
}

/* 5.25-inch jacket: the user moves a separate over-centre door lever,
 * centring the collet before the pressure arm contacts the medium. */
static void floppy_motion(ps_drive *d)
{
    ps_loader *l=&d->loader;
    const double h=d->dt,length=stroke(d),travel=lever(d);
    const double direction=l->target ? 1 : -1;
    const double wear=d->c.wear;
    /* The jacket and door are operated separately. A hand moving
     * between the slot and the lever cannot act on both at once. */
    if(l->grip>0) {
        l->grip-=h;
        l->force=0;
        return;
    }
    if(l->y>0||(l->target&&l->x>=length)) {
        const double y=l->y,u=y/travel;
        const double mass=.058, damping=15.6;
        const double actuator=direction*1.94+(2*u-1)*.77;
        const double load=.68*ease((u-.35)/.43);
        const double force=actuator-load-damping*l->w;
        const double previous=l->w;
        l->w=friction(previous+h*force/mass,h*(.18+.16*wear)/mass);
        l->y+=l->w*h;
        l->force=actuator;
        l->reaction+=mass*(previous-l->w)/h;
        /* Capture of the hub and, later, the upper head stop. */
        if(crossed(y,l->y,travel*.60)) l->chuck.impulse+=.026*l->w;
        /* Cam follower goes over centre and takes up the opposite
         * flank. Its spring supplies energy even on slow hand strokes. */
        if(crossed(y,l->y,travel*.32))
            l->latch.impulse+=direction*sqrt(2*.009*.77*.0016);
        if(crossed(y,l->y,travel*.88)) l->latch.impulse-=.009*l->w;
        if(l->y>=travel||l->y<=0) {
            l->y=l->y>0 ? travel : 0;
            l->latch.impulse+=mass*l->w;
            l->w=0;
            if(!l->target) l->grip=.053/.32;
            if(l->y==travel&&l->target) switch_off(l,0);
        }
        l->clamp=ease(l->y/travel);
        return;
    }

    const double x=l->x,old_v=l->v;
    const double mass=.016, drag=.31+wear*.12;
    const double hand=l->target ? 1.15 : -1.40;
    const double force=hand-3.65*l->v;
    l->v=friction(l->v+h*force/mass,h*drag/mass);
    l->x+=l->v*h;
    l->force=direction*fabs(hand);
    l->reaction+=mass*(old_v-l->v)/h;
    if(crossed(x,l->x,length-.011)) {
        /* The jacket deflects the rear presence feeler. */
        l->latch.impulse+=.005*l->v;
    }
    if(l->x>=length||l->x<=0) {
        l->x=l->x>0 ? length : 0;
        /* The hand carries a withdrawn disk away with its momentum. */
        if(l->x) l->stop.impulse+=mass*l->v;
        if(l->x && l->target) l->grip=.053/.32;
        l->v=0;
        if(!l->x&&!l->target) switch_off(l,0);
    }
    l->position=l->x/length;
    l->velocity=l->v;
}

void ps_loader_step_motion(ps_drive *d)
{
    ps_loader *l=&d->loader;
    l->stop.impulse=l->latch.impulse=l->chuck.impulse=0;
    l->reaction=l->exciter=l->slip=0;
    if(l->busy) l->tail=(unsigned)(.154*d->c.sample_rate);
    if(d->c.kind>=PS_CD) {
        if(l->busy||l->tail) optical_motion(d);
    } else if(l->busy) {
        if(d->c.kind==PS_FLOPPY_35) diskette_motion(d);
        else floppy_motion(d);
    }
    if(!l->busy) l->force=0;
}

/* Stationary rail texture. Reversing the mechanism crosses the same
 * asperities in reverse order. No independent time-domain noise source. */
static double grain(uint32_t n)
{
    n^=n>>16;
    n*=0x7feb352du;
    n^=n>>15;
    n*=0x846ca68bu;
    n^=n>>16;
    return n/2147483648.-1;
}

static double surface(double coordinate,uint32_t seed)
{
    double base=floor(coordinate);
    uint32_t i=(uint32_t)(int32_t)base;
    double f=ease(coordinate-base);
    return (1-f)*grain(seed+i)+f*grain(seed+i+1);
}

/* A local stop can flex away and touch again under preload. Integrate
 * the free flight of the small participating mass. Only returning to
 * zero gap can cause another strike. The main carriage does not bounce
 * through its end switch. Its net momentum goes to the mount once. */
static double contact_sound(ps_contact *p,double h,double mass,double preload,
                            double restitution,double coupled)
{
    double hit=p->impulse;
    if(hit) {
        p->direction=copysign(1.,hit);
        p->gap=0;
        p->speed=restitution*fabs(hit)/mass;
    } else if(p->speed || p->gap) {
        const double dv=h*preload/mass;
        p->gap+=h*(p->speed-.5*dv);
        p->speed-=dv;
        if(p->gap<=0) {
            /* Remove the fractional last step from the impact energy. */
            const double speed=sqrt(fmax(0,p->speed*p->speed+2*preload*p->gap/mass));
            hit=p->direction*mass*speed;
            p->gap=0;
            p->speed=restitution*speed>dv ? restitution*speed : 0;
        }
    }
    static const double weight[4]={.64,.94,.71,.44};
    double out=0;
    for(unsigned i=0;i<4;i++) {
        ps_loader_mode *m=&p->pole[i];
        const double v=m->x+(hit+coupled)/.01;
        if(v==0 && m->y==0) continue;
        m->x=m->c*v-m->s*m->y;
        m->y=m->s*v+m->c*m->y;
        out+=weight[i]*m->y;
        if(fabs(m->x)+fabs(m->y)<1e-18) m->x=m->y=0;
    }
    return out;
}

static double motion_sound(ps_drive *d)
{
    ps_loader *l=&d->loader;
    const int optical=d->c.kind>=PS_CD;
    const int small=d->c.kind==PS_FLOPPY_35;
    const double h=d->dt;
    const double speed=fabs(l->v)+fabs(l->w);
    const double travel=l->x+l->y;
    const double wear=d->c.wear;
    /* Guide force varies with sliding speed and surface finish. On the
     * metal shutter the contact patch is smaller than on the jacket. */
    const double fine=surface(travel*(optical ? 55000 : small ? 38900 : 26400),d->c.seed);
    const double coarse=surface(travel*3380,d->c.seed^0x73f19a2du);
    const double pressure=small ? (l->w!=0 ? .32 : (l->target?.23:.105)+
                                  .60*l->shutter*(1-l->clamp)) :
                          optical ? .37+.50*ease((RACK-l->x)/.00132) : .24+.45*l->position;
    const double roughness=pressure*(1+.7*wear)*sqrt(speed)*(.19*fine+.09*coarse);
    /* Brush surface runs at shaft speed, not at tray speed. Its force
     * follows current and vanishes on a stopped commutator. */
    /* Sample the same circular commutator on every turn, including
     * when the belt is slipping against a stationary rack. */
    const double phase=32*(l->angle/PS_TAU-floor(l->angle/PS_TAU));
    const unsigned cell=(unsigned)phase;
    const double f=ease(phase-cell);
    const uint32_t key=d->c.seed^0xa90d2ef3u;
    const double brush=optical ? (1-f)*grain(key+(cell&31))+f*grain(key+((cell+1)&31)) : 0;
    const double finish=optical ? surface(travel/.0035,d->c.seed^0xb9a3775u) : 0;
    const double rubbing=(optical?.52+.31*finish:1)*roughness+brush*(.15*sqrt(fabs(l->slip))+
        sqrt(fabs(l->omega)*.001)*(.005+.048*fabs(l->current)));
    l->rail+=h*(rubbing-l->rail)/((small?.000052:optical?.00029:.00015)+h);
    const double scrape=rubbing-l->rail;
    /* Reject slow preload. Split the contact impulse between the stiff
     * local faces and the compliant supports. The latter carry momentum
     * while the change of contact force excites the nearby bezel. */
    l->mount+=h*(l->reaction-l->mount)/(.0017+h);
    const double dynamic=l->reaction-l->mount;
    /* A moulded stop has a longer force pulse than a switch leaf.
     * The contact poles above the slot retain the local edge. */
    const double compliance=small?.000029:optical?.000145:.000069;
    l->contact+=(l->stop.impulse+l->latch.impulse+l->chuck.impulse)/.01;
    const double kick=l->contact*h/(compliance+h);
    l->contact-=kick;
    l->foot+=kick;
    const double strike=l->foot*h/(compliance+h);
    l->foot-=strike;
    const int seating=optical && l->target;
    const int caught=seating && l->x>=RACK;
    const double stop=contact_sound(&l->stop,h,.019,.74,caught?.19:.34,0);
    const double latch=contact_sound(&l->latch,h,.011,.55,.31,0);
    const double chuck=contact_sound(&l->chuck,h,.042,l->target?(seating&&!l->media?2.:3.9):1.65,
                                     seating ? .075 : .18,0);
    const double isolation=d->quick_tray?.16:1;
    const double drive=(isolation*(.004*dynamic+.034*scrape)+.015*l->exciter)*48e3*h;
    /* Changes in normal force excite the tray at its supports.
     * The followers see the same surface displaced by their spacing.
     * The front and rear loads have opposite signs in the rocking
     * mode. The rack stops sliding during vertical cam travel. */
    double roll=0,bend=0;
    if(optical && l->velocity) {
        const double open=1-l->position;
        const double load=sqrt(fabs(l->velocity)*10)*(1+.7*wear)*(1+.75*finish);
        const uint32_t rail=d->c.seed^0x158ab133u;
        const double front=(1+.85*open)*surface(l->x/.00014,rail);
        const double rear=(.85+.65*open)*surface((l->x+.036)/.00014,rail);
        roll=.00065*load*(front-rear)*48e3*h;
        bend=.00072*load*(front+rear)*48e3*h;
    }
    double radiation=0;
    for(unsigned i=0;i<6;i++) {
        ps_loader_mode *m=&l->mode[i];
        const double participation=small ? (i<2?.095:1.68) :
                                   optical ? (i<3?.68:.49) : (i<3?.63:.74);
        const double rail_force=isolation*(i==0 ? roll : i==1 ? bend : 0);
        /* Radiating face of the short rack. Its bending modes see
         * tooth forces directly, ahead of the compliant mounting. */
        const double rack_force=d->quick_tray && i>=4 ?
            (i==4?.75:.91)*l->exciter*48e3*h : 0;
        const double coupling=d->quick_tray && i<2 ? (i==0?.34:.24) :
                              optical && i<2 ? (i==0 ? .98 : .54) : (i<3?.29:.56);
        const double excitation=participation*(coupling*strike+(i<2?.05:.18)*drive)+rail_force+rack_force;
        const double x=m->c*m->x-m->s*m->y+excitation;
        m->y=m->s*m->x+m->c*m->y;
        m->x=x;
        radiation+=(i&1 ? .020 : -.017)*m->x;
    }
    const double exposed=optical ? .65+.35*(1-l->position) : 1;
    const double direct=radiation+isolation*(small?.106:optical?.077:.048)*scrape+.034*l->exciter;
    l->air+=h*(direct-l->air)/((small?.000010:.000024)+h);
    /* The captured hub bends the upper bridge relative to the deck.
     * The disc adds participating mass. Only relative velocity radiates
     * here, with no second impulse to the chassis or switch leaf. */
    double bridge=0;
    if(optical && (l->deck_v || l->deck_x || (seating && l->chuck.impulse))) {
        const double m=bridge_mass(l);
        const double k=d->quick_tray?58000:186000, c=l->media ? 38 : 23;
        const double impulse=seating ? l->chuck.impulse : 0;
        l->deck_v=(m*l->deck_v+impulse-h*k*l->deck_x)/(m+h*(c+h*k));
        l->deck_x+=h*l->deck_v;
        bridge=(d->quick_tray?.14:.085)*l->deck_v;
        if(fabs(l->deck_v)+2000*fabs(l->deck_x)<1e-14)
            l->deck_v=l->deck_x=0;
    }
    if(d->quick_tray) {
        /* The short runner leaves the sliding contact exposed at the
         * slot. During lift the collar instead rubs on the shoulder
         * while it separates. Its travel is axial, not rack travel. */
        const double u=ps_clip((l->x-RACK)/LIFT,0,1);
        const double vz=.0045*6*u*(1-u)*l->v/LIFT;
        const double overlap=ease((u-.61)/.18)*ease((.97-u)/.18);
        const double drag=overlap*sqrt(fabs(vz))*
            surface(.0045*l->clamp/.0000035,d->c.seed^0x7bc46u);
        l->sound=exposed*l->air+(caught?.002:.017)*stop+.021*latch+
                 (seating?.017:.038)*chuck+bridge+.028*l->exciter+
                 .026*scrape+(seating?.013:.044)*drag;
    } else {
        l->sound=exposed*l->air+(caught?.009:optical?.010:.028)*stop+
                 (seating?.019:optical?.020:.024)*latch+
                 (seating?.004:optical?.011:.012)*chuck+bridge;
    }
    return .026*strike+(.00011*dynamic+.00022*(rubbing+l->exciter))*isolation*48e3*h;
}

double ps_loader_tick(ps_drive *d)
{
    ps_loader *l=&d->loader;
    if(!l->busy&&!l->tail) return 0;
    ps_loader_step_motion(d);
    double result=motion_sound(d);
    if(!l->busy&&l->tail&&!--l->tail) {
        l->sound=l->contact=l->mount=l->air=0;
        l->foot=l->rail=0;
        l->omega=l->current=l->belt=0;
        l->deck_v=l->deck_x=l->hub_gap=l->hub_speed=l->tooth_load=0;
        for(unsigned i=0;i<6;i++) l->mode[i].x=l->mode[i].y=0;
    }
    return result;
}
