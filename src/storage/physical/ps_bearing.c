/* SPDX-License-Identifier: GPL-2.0-or-later
 * Rolling contact excitation and radiation. The equivalent spatial orders
 * are fit parameters. A recording alone cannot identify bearing geometry
 * or distinguish a ball pass line from an electromagnetic force.
 */
#include "ps_bearing.h"
#include <math.h>
#include <string.h>

#define TAU 6.2831853071795864769

typedef struct {
    double hz[8];       /* structural peaks at the reference speed */
    double weight[8];   /* amplitude participation */
    double rpm, rms, coherence;
} race_fit;

/* Family estimates. Use diffuse excitation for quiet direct-drive motors.
 * The belt ratio is reflected into the spatial order on the disk shaft. */
static const race_fit family[PS_KIND_COUNT] = {
    {{  197,  585,  824, 1314, 1710, 2380 }, { .6, .8, .7, .5, .4, .3 }, 300, .00091, .26 },
    {{  324,  658,  978, 1285, 1473, 1940 }, { .8, .8, .6, .5, .3, .3 }, 300, .00115, .35 },
    {{ 1250, 2875, 3494, 3940, 1510, 5070 }, { .5, .7, .9, .8, .4, .5 },7200, .0076, .44 },
    {{  578, 1063, 1630, 2375, 1420, 3500 }, { .7, .8, .9, .7, .5, .4 },3600, .0078, .60 },
    {{  512,  774, 1575, 2125, 2410, 3055 }, { .6, .8, .8, .5, .4, .3 },2941, .0043, .36 },
    {{  720, 1138, 1595, 2390, 2890, 3270 }, { .6, .8, .7, .7, .5, .4 },3600, .0052, .40 },
    {{  259,  471,  823, 1245, 1745, 1920 }, { .7, .9, .6, .5, .4, .3 }, 480, .0018, .30 },
    {{  313,  583,  965, 1520, 1970, 2870 }, { .5, .8, .8, .7, .5, .3 },1389, .0029, .34 }
};

/* Slim optical recording. The 4.4 and 5.4 kHz bands broaden under
 * acceleration. The lower 1.29 kHz band persists in cruise. The
 * equivalent order reference is estimated, not a measured tach. */
static const race_fit slim_optical = {
    {1290,4430,5410,2180,3010,6710}, {1,.72,.69,.68,.44,.57},3600,.0027,.13
};

/* MiniScribe idle uses the quiet 8.5-12.7 s segment. */
static const race_fit mini = {
    {2084,316.1,644.4,2037,2318,3035.7}, {1,.77,.71,.64,.53,.42},3600,.0056,.65
};
static const race_fit mini_sa = {
    {617,1112,2200,1440,1680,720}, {1,.84,.42,.3,.34,.29},3600,.0036,.23
};
/* Supplemental bands overlap the motor spectrum. Estimate only the
 * remaining coupling through the bearing in these two bands. */
static const race_fit st3120 = {
    {2590.6,3400.2,2333.3,4177.4,1554.4,3141.1}, {1,.90,.70,.63,.17,.22},3211,.0100,.75
};

static inline double
grain(uint32_t x)
{
    x ^= x >> 16;
    x *= UINT32_C(0x7feb352d);
    x ^= x >> 15;
    x *= UINT32_C(0x846ca68b);
    x ^= x >> 16;
    return (x + .5) * (1.0 / 2147483648.0) - 1;
}

/* Smooth unit-periodic sine, phase in turns. */
static inline double
wave(double turns)
{
    double x = turns - floor(turns + .5);
    x = TAU * (x > .25 ? .5 - x : (x < -.25 ? -.5 - x : x));
    const double r = x * x;
    return x * (1 + r * (-1./6 + r * (1./120 + r * (-1./5040 + r/362880))));
}

/* Distributed rolling contact. The two effective paths represent the
 * changing combinations of race and rolling-element microgeometry in
 * the loaded zone. Long-period waviness is already in the order model.
 * These lengths, loss factors and radiation strengths are acoustic fit
 * parameters, not teardown measurements of the bearing or lubricant. */
static void surface_init(ps_bearing *b,const ps_config *c,const char *name)
{
    if(c->kind!=PS_HDD && c->kind!=PS_ST506) return;
    const int old=c->kind==PS_ST506;
    const int small=c->outer_mm<50;
    const double pitch_radius=small?5.8:7.;
    double coarse=old?1350:2300, fine=old?3450:4950;
    b->transmitted=old?.0044:.0025;
    b->fine_share=.58;
    if(name && !strcmp(name,"seagate-st3120a")){
        coarse=2030; fine=5940; b->fine_share=.85; b->transmitted=.0046;
    }else if(name && !strcmp(name,"seagate-st225")){
        coarse=920; fine=3220; b->fine_share=.53; b->transmitted=.00455;
    }else if(name && !strcmp(name,"seagate-st506")){
        coarse=830; fine=1960; b->fine_share=.67; b->transmitted=.0107;
    }else if(name && !strcmp(name,"quantum-bigfoot")) b->transmitted=.0015;
    /* Effective rolling kinematics for profiles without explicit races.
     * The relative speed fitted for the ST3120A is inner ring to cage. */
    b->cage_ratio=c->balls?.5*(1-c->ball_ratio*cos(c->contact_angle)):
                  b->race_ratio?1-b->race_ratio/65536.:.39;
    for(unsigned i=0;i<2;++i){
        ps_contact_path *p=&b->contact[i];
        double radius=2*pitch_radius*(i?b->cage_ratio:1-b->cage_ratio);
        /* Cubic footprint averaging on two spatial scales. At the
         * highest shaft speeds, coarsen the grid before sampling. */
        double mm=i?.061:.144;
        double pass=(i?1-b->cage_ratio:b->cage_ratio)*c->nominal_rpm/60;
        p->cells_per_turn=fmin(TAU*radius/mm,.72*c->sample_rate/pass);
        p->h=tan(.5*TAU*(i?fine:coarse)*b->inv_rate);
        p->loss=(i?.96:1.24)*(.83+.27*c->mounting);
        p->scale=1/(1+p->h*(p->h+p->loss));
    }
}

/* The spatial lattice is indexed by distance, never by audio sample.
 * A cardinal cubic B-spline integrates many unresolved asperities
 * under a finite footprint. Advance through fresh contact pairs even
 * when the same race sector returns under a different part of a ball. */
static double surface_height(ps_contact_path *p,uint32_t key,double advance)
{
    p->position+=advance*p->cells_per_turn;
    uint32_t whole=(uint32_t)p->position;
    p->cell+=whole;
    p->position-=whole;
    double t=p->position,u=1-t;
    uint32_t k=p->cell+key;
    return .42*(u*u*u*grain(k-1)+(4-6*t*t+3*t*t*t)*grain(k)
                +(4-6*u*u+3*u*u*u)*grain(k+1)+t*t*t*grain(k+2));
}

double ps_bearing_surface(ps_bearing *b,const ps_config *c,const ps_state *s)
{
    if(!b->transmitted) return 0;
    double step=s->phase-b->prev_shaft;
    b->prev_shaft=s->phase;
    step-=floor(step);
    const double effort=fabs(s->torque)/(c->torque_constant*c->max_current);
    b->shear+=b->k_load*(effort-b->shear);
    const double wear=c->wear+((s->faults&PS_FAULT_BEARING)?.65:0);
    double cage=step*b->cage_ratio*(1-.00045*b->shear*(1+4*wear*wear));
    if(c->balls){
        cage=s->cage_turn-b->prev_cage;
        b->prev_cage=s->cage_turn;
        cage-=floor(cage);
        /* The mechanical integrator reports cage position one shaft
         * increment behind. Keep both increments nonnegative at rest. */
        if (cage>step) cage=step;
    }
    double speed=s->rpm*b->inv_rpm;
    if (speed>1.5) speed=1.5;
    double normal=1+.22*s->vibration;
    if(c->balls){
        b->patch_pressure+=b->k_load*(s->bearing_force-b->patch_pressure);
        normal+=.45*b->patch_pressure;
    }
    /* Linearized Hertz stiffness varies with the cube root of normal
     * load. Tangential excitation rises with transmitted torque. */
    const double transfer=(1+(normal-1)/3)*(1+.38*b->shear+1.4*wear);
    double radiated=0;
    for(unsigned i=0;i<2;i++){
        ps_contact_path *p=&b->contact[i];
        const double z=surface_height(p,b->key+i*UINT32_C(0xb5297a4d),i?step-cage:cage);
        if(!i)b->roughness=z;
        else {
            /* The exposed path responds to the rate of indentation.
             * Use a 30 us relaxation time to bound short-wave gain. */
            b->direct=z-b->fine_height;
            b->fine_height+=b->direct*b->inv_rate/(.000030+b->inv_rate);
        }
        /* Broadband mobility of the seat and base. Velocity is the
         * radiating quantity. No DC radiation for a static surface. */
        double force=z*transfer*speed;
        double v=(p->velocity+p->h*(force-p->x))*p->scale;
        p->x+=2*p->h*v;
        p->velocity=2*v-p->velocity;
        if(fabs(p->x)+fabs(p->velocity)<1e-22)p->x=p->velocity=0;
        radiated+=(i?b->fine_share:1-b->fine_share)*v;
    }
    return b->transmitted*radiated;
}

void
ps_bearing_init(ps_bearing *b, const ps_config *c)
{
    const race_fit *f = &family[c->kind];
    const char *name = c->profile ? ps_profile_name(c->profile) : NULL;
    if (name && !strcmp(name, "seagate-st3120a")) f = &st3120;
    if (name && !strcmp(name, "miniscribe-35-1988")) f = &mini;

    if (name && !strcmp(name, "miniscribe-8425sa")) f = &mini_sa;

    memset(b, 0, sizeof(*b));
    b->key = c->seed * UINT32_C(0x9e3779b9) ^ UINT32_C(0x742f6a63);
    b->count = c->fidelity == PS_DETAILED ? 6 : 4;
    /* Repeated 32.38 Hz spacing at 3211 rpm. Treat this as a fitted
     * relative race/cage speed, not an identification of the bearing. */
    if (f==&st3120) b->race_ratio=(uint32_t)(32.38*60/f->rpm*65536+.5);
    b->slim=name && (!strcmp(name,"cd-slim") || !strcmp(name,"dvd-slim"));
    if(b->slim) f=&slim_optical;
    b->inv_rpm = 1 / (b->slim ? f->rpm : c->nominal_rpm);
    b->inv_rate = 1.0 / c->sample_rate;
    b->k_slip = 1 - exp(-b->inv_rate / .062);
    b->k_load = 1 - exp(-b->inv_rate / .007);
    surface_init(b,c,name);
    b->slow = sqrt(3 * b->k_slip * (2 - b->k_slip));
    b->fast = sqrt(3 * b->k_load * (2 - b->k_load));
    double power = 0;
    for (unsigned i = 0; i < b->count; ++i) {
        ps_bearing_mode *m = &b->mode[i];
        /* Fixed-point cycles per turn preserve phase even after billions
         * of shaft revolutions. Integer order bits drop out of the product. */
        uint32_t units = (uint32_t)(f->hz[i] * 60 / f->rpm * 65536 + .5);
        m->order = units / 65536.0;
        m->fraction = units & 65535u;
        /* Fluctuating normal pressure couples to each radiation mode
         * differently. Correlation times approximate the observed band
         * envelopes. Phase and average frequency still follow the rotor. */
        static const double am3120[]={.25,.13,.36,.13,.31,.16};
        static const double am35[]={.05,.26,.29,.09,.13,.18};
        const double tau=.13+.021*i;
        const double am=f==&st3120 ? am3120[i] :
                        f==&mini ? am35[i] : .15;
        m->memory=exp(-b->inv_rate/tau);
        m->scatter=am*sqrt(3*(1-m->memory*m->memory));
        m->bias = .5 * grain(b->key + i);
        m->amplitude = f->weight[i];
        power += m->amplitude * m->amplitude;
        if (b->race_ratio) {
            /* Signed projection onto the housing modes. Normalize the
             * two pressure terms by their mean-square gains. */
            static const double coupling[]={.87,.42,-.75,-.90,.30,.57};
            m->radial=coupling[i];
            m->passage=.59+.21*fabs(m->radial);
            const double a=.71*m->radial;
            m->load_scale=1/sqrt((1+.5*a*a)*(1+.5*m->passage*m->passage));
        }

        /* The structure stays fixed as the travelling force sweeps past.
         * Complex pole radius set by half-power bandwidth. Normalize
         * matched sinusoidal and diffuse force gains separately. */
        double w = TAU * f->hz[i] * b->inv_rate;
        double half_width = (20 + .031 * f->hz[i]) * (.72 + .52 * c->mounting);
        /* Each peak represents a group of housing modes. Avoid making
         * every rolling order enter an equally narrow resonance at once
         * at rated speed. The grouping bandwidths are estimates. */
        if (c->kind == PS_HDD || c->kind == PS_ST506)
            half_width *= 1.45 + .22*(i%4);
        double r = exp(-TAU * half_width * b->inv_rate);
        m->re = r * cos(w);
        m->im = r * sin(w);
        m->tonal = 2 * (1 - r);
        m->diffuse = sqrt(6 * (1 - r * r) * (1 - f->coherence * f->coherence));
    }
    b->scale = f->rms * (.89 + .16 * c->mounting + .65 * c->wear) / sqrt(power);
    /* Convert from RMS to peak for the coherent component. */
    for (unsigned i = 0; i < b->count; ++i)
        b->mode[i].tonal *= sqrt(2.) * f->coherence;
}

double
ps_bearing_tick(ps_bearing *b, const ps_config *c, const ps_state *s)
{
    const double rpm = fabs(s->rpm);
    if (rpm == 0) {
        /* Clear stored energy once at rest, including an abrupt seizure. */
        b->traction = 0;
        if (b->mode[0].x || b->mode[0].y)
            for (unsigned i = 0; i < b->count; ++i)
                b->mode[i].x = b->mode[i].y = 0;
        return 0;
    }
    double speed = rpm * b->inv_rpm;
    if (speed > 1.5) speed = 1.5;
    const double travel = rpm * b->inv_rate / 60;
    uint32_t key = b->key + (uint32_t)s->frame + (uint32_t)(s->frame >> 32);
    /* Correlated micro-slip and contact-load fluctuations, unit variance
     * at any audio rate. Bounded slip is an offset, never a rotor clock. */
    b->slip += b->slow * grain(key ^ UINT32_C(0x769ace63)) - b->k_slip * b->slip;
    b->load += b->fast * grain(key ^ UINT32_C(0x9fa85de1)) - b->k_load * b->load;
    const double damage = (s->faults & PS_FAULT_BEARING) ? 1 : c->wear * c->wear;
    const double slip = (.00094 + .0013 * damage) * b->slip + .00023 * b->load;
    /* Interpolate circumferential roughness with continuous slope. The
     * same patch passes on each turn, with independent fine asperities. */
    double pos = 16 * s->phase;
    uint32_t j = (uint32_t)pos;
    double u = pos - j;
    u = u * u * (3 - 2 * u);
    const double patch = (1 - u) * grain(b->key + 91 + j)
                       + u * grain(b->key + 91 + ((j + 1) & 15u));
    const double pressure = 1 + (.18 + .23 * damage) * patch + .093 * b->load;
    /* Rolling elements must also accelerate with the shaft. Approximate
     * the added tangential contact excitation from net torque, averaged
     * before rectification so the PWM carrier cannot become noise. */
    if (c->kind == PS_HDD || c->kind == PS_ST506 || b->slim) {
        const double effort = s->acceleration*c->inertia/(c->torque_constant*c->max_current);
        b->traction += b->k_load * (effort - b->traction);
    }
    /* A healthy rotary disk at constant speed has little microslip.
     * Traction during run-up and race damage increase the diffuse
     * excitation independently of shaft-synchronous force. */
    const double slip_floor = c->kind == PS_HDD ? .40 : 1;
    const double traction=fabs(b->traction);
    const double scatter = slip_floor + damage + .80*(traction<1 ? traction : 1);
    /* A moving load zone passes the same sectors of the inner race.
     * Compression changes both contact pressure and elastic lag. Use
     * the measured shaft angle throughout run-up and braking. Eight
     * effective contacts give the second spacing near 259 Hz. */
    double radial=0, tangent=0, passage=0, deflection=0;
    if (b->race_ratio) {
        const uint32_t turns=(uint32_t)s->revolutions*b->race_ratio;
        const double phi=((turns&65535u)+b->race_ratio*(s->phase+slip))/65536.;
        radial=wave(phi);
        tangent=wave(phi+.25);
        passage=wave(8*phi+.14*radial);
        /* Elastic travel through the loaded sector varies with slip
         * and with local race roughness. Bound the displacement so
         * that it cannot accumulate as drift relative to the shaft. */
        deflection=speed*(.047*b->load+.089*patch+.045*b->slip);
    }
    double out = 0;
    for (unsigned i = 0; i < b->count; ++i) {
        ps_bearing_mode *m = &b->mode[i];
        const uint32_t cycle = (uint32_t)s->revolutions * m->fraction;
        double phase = (cycle & 65535u) / 65536.0 + m->order * (s->phase + slip) + m->bias;
        double load_zone=1;
        if (b->race_ratio) {
            load_zone=(1+.71*m->radial*radial)*(1+m->passage*passage)*m->load_scale;
            phase+=m->radial*(.093*tangent+deflection)+.084*passage;
        }
        double fade = (.45 - travel * (m->order+(b->race_ratio ? 5 : 0))) * 10;
        double tone = fade > 0 ? wave(phase) * (fade < 1 ? fade : 1) : 0;
        tone*=load_zone;
        const double rough = grain(key + UINT32_C(0x85ebca6b) * (i + 1));
        m->variation=m->memory*m->variation+m->scatter*grain(key^((i+1)*UINT32_C(0xb3624b55)));
        const double load=1+m->variation;
        const double local=pressure*(load<.10 ? .10 : load>2.1 ? 2.1 : load);
        /* Tangential force at the hub also flexes the thin cover.
         * The load contribution to power rolls off as contact dwell
         * shortens. The speed factor is applied once at the output. */
        double extra=0;
        if(b->slim && (i==1 || i==2 || i==5))
            extra=4.2*traction*traction/(speed+.08);
        double drive = local * (m->tonal * tone + m->diffuse * rough * (scatter+extra));
        double x = m->re * m->x - m->im * m->y + drive;
        m->y = m->im * m->x + m->re * m->y;
        m->x = x;
        /* A weaker direct force keeps the rising order audible between
         * structural peaks, including the unpowered coast. */
        out += m->amplitude * (.86 * x + .24 * local * tone);
    }
    /* A finite shoe averages the shorter wavelengths of the moving
     * surface. Estimate the first roll-off around 2400 rpm. */
    const double velocity=b->slim ? speed/sqrt(1+2.25*speed*speed) : speed;
    return out * b->scale * velocity * (1 + .38 * damage);
}
