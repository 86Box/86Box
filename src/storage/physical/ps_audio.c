/* SPDX-License-Identifier: GPL-2.0-or-later
 * 86Box physical storage. Force-excited drive and enclosure acoustics.
 *
 * One sample follows each mechanics tick. No callbacks, global mutable state,
 * allocation, recordings or independent seek/spindle clock. The observer has
 * its own noise keys and can never feed a disturbance back into the servo.
 */

#include "ps_internal.h"
#include "ps_profiles.h"

#include <math.h>
#include <string.h>


/* Frequencies in Hz. These are engineering starting values for eight classes
 * of construction, not measurements of individual mechanisms. The columns
 * after the frequencies are relative radiation gains and the actuator scale.
 */
typedef struct {
    double hz[PS_AUDIO_MODES];
    double magnetic, bearing, air, surface, step, seek, coil_a;
} acoustic_body;

static const acoustic_body bodies[PS_KIND_COUNT] = {
    /* 3.5 inch floppy, direct drive */
    { { 136, 312, 511, 906, 1422, 2313, 3845, 5262, 674, 1733, 3226, 7420 },
      1.0, .63, .22, 1.0, 1.0, .65, .30 },
    /* 5.25 inch floppy, belt and cast base */
    { { 95, 205, 376, 647, 1107, 1675, 2994, 4250, 481, 884, 2200, 6370 },
      1.2, .88, .37, 1.1, 1.15, .81, .30 },
    /* Rotary hard disk */
    { { 152, 344, 681, 1128, 1932, 3128, 4894, 7800, 853, 2401, 3912, 9430 },
      .85, .92, .91, .04, 0, 1.0, .80 },
    /* Full-height stepper hard disk */
    { { 107, 241, 507, 805, 1382, 2213, 3342, 5343, 607, 1741, 2921, 7273 },
      1.5, 1.35, 1.2, .08, 1.25, 1.0, .60 },
    /* Zip linear actuator */
    { { 169, 421, 798, 1174, 1851, 2874, 4590, 6192, 580, 1460, 3489, 8263 },
      .91, .81, .68, .47, .55, .89, .45 },
    /* Magneto-optical */
    { { 143, 369, 569, 952, 1581, 2603, 4243, 6242, 720, 1906, 3480, 8210 },
      .85, .86, .86, 0, .76, .83, .28 },
    /* CD */
    { { 106, 269, 472, 838, 1320, 2345, 3624, 5367, 596, 1771, 2983, 7280 },
      .77, .70, .64, 0, .65, .86, .28 },
    /* DVD */
    { { 121, 299, 566, 915, 1517, 2508, 4055, 5910, 721, 1978, 3263, 8752 },
      .82, .78, .85, 0, .70, .90, .28 }
};

/* Isolated strokes transfer force twice. The rotor loads the screw,
 * then the guide takes up the carriage momentum. The first pair
 * radiates opposite residues. The guide and shell add wider modes.
 * The last row is the signed guide breakaway transfer, fitted to the
 * peak frequency, high band and energy span of single steps in both
 * directions. The same modes continue to ring on subsequent strokes.
 * Frequencies in Hz, amplitude time constants in ms. */
typedef struct {
    double hz[6], ms[6], drive[6], guide[6], release[6];
} step_body;

static const step_body step_bodies[] = {
    /* 3.5 inch */
    { {1277,1305,1006,673,2140,367},
      {19,15,21,14,9,16},
      { .017,-.017,.014,-.010,.016,-.004 },
      { .008,-.006,.048, .021,.007,-.011 },
      {-.049, .049,0,0,.032,0} },
    /* Softer carriage */
    { {798,821,758,550,1675,308},
      {29,23,24,16,12,19},
      { .018,-.018,.010,-.009,.018,-.005 },
      { .011,-.008,.029, .017,.008,-.017 },
      {-.063, .063,0,0,.032,0} },
    /* 5.25 inch, 96 tracks per inch */
    { {645,672,910,482,2370,196},
      {35,29,27,17,20,46},
      { .0065,-.0065,.010,-.006,.019,-.008 },
      { .004,-.0025,.015, .011,.005,-.020 },
      {0,0,0,0,.029,-.038} },
    /* Longer travel per step */
    { {486,510,642,813,2180,317},
      {30,26,22,17,14,18},
      { .018,-.018,.014,-.010,.016,-.004 },
      { .007,-.005,.015, .011,.006,-.007 },
      {.034,-.034,0,0,.032,0} }
};

/* Fit the upper carriage response separately from the stronger low
 * modes. Three support paths per mechanism plus the moving guide.
 * Estimated poles from isolated steps in both directions. Each row
 * gives Hz, amplitude decay in ms, and signed modal residue. */
typedef struct { double hz, ms, residue; } shoe_fit;
static const shoe_fit shoe_modes[4][3] = {
    {{2040,6,.49},{2320,9,-.55},{2658,7,.55}},
    {{1380,10,.28},{1528,12,-.67},{1818,10,.73}},
    {{2145,7,.38},{2440,11,.87},{2695,6,-.36}},
    {{1725,12,.44},{2244,9,-.53},{2870,9,.58}}
};

/* Modal participation by excitation point. Negative entries are modes
 * whose shape changes sign between the load and the observation position.
 * tau_ms is time to 1/e amplitude, not the time to -60 dB.
 */
typedef struct {
    double tau_ms, spindle, disk, head;
} mode_shape;

static const mode_shape shapes[PS_AUDIO_MODES] = {
    { 32,  .55,  .28,  .31 }, { 24,  .65,  .35, -.26 },
    { 16, -.37,  .53,  .44 }, { 11,  .42, -.24,  .48 },
    {  8,  .24,  .34, -.49 }, {  6, -.22,  .26,  .43 },
    {  4,  .14, -.18,  .31 }, {  3,  .09,  .14, -.21 },
    { 19,  .30, -.15,  .21 }, {  9, -.20,  .14,  .25 },
    {  5,  .11, -.15, -.20 }, {  2, -.06,  .09,  .14 }
};

/* Approximate the mode shape along the guide by a linear twist and a
 * bending term. Each pair is the signed change from the outer-track
 * calibration, per unit travel and per unit midspan bow, respectively.
 * These are estimates of mode participation, not measured guide scans. */
typedef struct {
    double twist, bend;
} guide_shape;

static const guide_shape frame_path[PS_AUDIO_MODES] = {
    { .10, .04}, {-.12, .02}, { .07,-.12}, {-.08, .13},
    { .14,-.04}, {-.14,-.04}, { .11, .07}, {-.10, .10},
    {-.07,-.08}, { .08, .09}, {-.13, .06}, { .12,-.10}
};

static const guide_shape carriage_path[6] = {
    { .10, .06}, {-.08, .09}, {-.14,-.04},
    { .14,-.08}, {-.10, .10}, { .09, .04}
};

/* Approximate signed modal residues at the two guide bearings, plus
 * the first bending term. Estimated from relative order changes in
 * long SD-800, DF354, SD-700 and JU-475 sweeps. The first eight deck
 * modes are present at both fidelities. No cylinder/time envelopes. */
typedef struct { double outer, inner, bend; } guide_residue;
static const guide_residue guide_modes[4][8] = {
    {{.75,1.15,.12}, {.46,1.30,.19}, {-.42,1.29,-.44}, {1.52,.08,-.14},
     {1.04,.90,.05}, {1.05,.95,-.66}, {.84,1.13,.11}, {1.20,.74,-.08}},
    {{.78,.78,.02}, {1.55,.18,-.21}, {.27,.30,1.17}, {1.61,.12,-.17},
     {1.32,.94,-.44}, {.58,1.20,.11}, {1.15,.68,-.08}, {.65,1.27,.09}},
    {{1.02,.92,.16}, {.39,1.32,-.22}, {.13,1.46,.06}, {-.26,1.22,-.34},
     {.13,.64,.15}, {.48,1.06,.24}, {1.21,.65,-.13}, {.51,1.25,.04}},
    {{.71,1.14,.20}, {.39,1.32,.08}, {-.36,1.12,-.27}, {1.03,.82,.22},
     {1.27,.54,-.22}, {.62,1.21,.19}, {1.22,.75,.03}, {.82,1.13,-.14}}
};

static inline double
clip(double x, double lo, double hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}

static inline double
filter(double *z, double x, double k)
{
    *z += k * (x - *z);
    if (fabs(*z) < 1e-22)
        *z = 0.0;
    return *z;
}

static void
support_init(ps_audio_mode *m, double hz, double tau, double gain, double dt)
{
    const double r=exp(-dt/tau), w=PS_TAU*hz*dt;
    m->re=r*cos(w);
    m->im=r*sin(w);
    m->gain=gain;
}

static inline double
support_tick(ps_audio_mode *m, double impulse)
{
    const double x=m->re*m->x-m->im*m->y+m->gain*impulse;
    m->y=m->im*m->x+m->re*m->y;
    m->x=x;
    if (fabs(x)+fabs(m->y)<1e-22) m->x=m->y=0;
    return x;
}

/* The same panel responds to the sum of mount forces. Integrate its
 * linear response per drive to keep independent owners and sample clocks.
 * Bay columns are 3.5 floppy, 5.25 floppy and other drives. Amplitude
 * decay in ms. PB is a fit to a single recorded POST. Other enclosures
 * are illustrative estimates for different span, mass and damping. */
typedef struct {
    const char *name;
    /* Unsupported spans and effective steel gauge in metres. */
    double width, length, gauge, decay_ms, cutoff, preload, panel_transfer_ms;
    struct {
        double panel, bracket_hz, bracket, leak, cage_hz, cage;
        double lower_hz, lower_ms, upper_hz, upper_ms, guide;
        double shoe, flex_gain, local_hz, local_gain;
    } bay[3];
} case_model;
static const case_model cases[] = {
    { .name="bench" },
    { "pb300sx", .218,.241,.00090,40,1750,.19,27,
      {{.016,410,.015,.63,966,.002,306,45,338,60,.032, .7,.013,2280,.022},
       {.035,490,.012,.48,328,.008, .flex_gain=.013,.local_hz=2050,.local_gain=.010},
       {.010,332,.005,.54}} },
    { "desktop", .194,.220,.001,24,2350,.08,0,
      {{.013,364,.007,.64}, {.018,307,.009,.58}, {.009,287,.006,.56}} },
    { "tower", .248,.289,.001,51,2950,.06,0,
      {{.019,295,.006,.72}, {.024,251,.008,.66}, {.011,231,.006,.62}} },
    { "damped", .211,.234,.001,12,1200,.04,0,
      {{.006,340,.003,.34}, {.008,277,.004,.31}, {.004,262,.002,.25}} }
};

/* Simply supported steel panel. Broadside Rayleigh radiation cancels
 * modes even in either index. See LOADING.md for the projection and
 * normalization. The fitted PB carrier couples the bay to the sheet. */
static void panel_init(ps_audio *a,const case_model *model,unsigned bay,double contact)
{
    static const unsigned index[6][2]={{1,1},{1,3},{3,1},{3,3},{1,5},{5,1}};
    const double pi=.5*PS_TAU, h=model->gauge, rho=7850;
    const double area=model->width*model->length;
    const double D=2.e11*h*h*h/(12*(1-.30*.30)), mass=rho*h*area/4;
    const double wave=pi*pi*sqrt(D/(rho*h));
    const double x=bay==1 ? .25 : .18, y=bay==0 ? .29 : bay==1 ? .225 : .38;
    const double tau=model->decay_ms*.001;
    const double transfer=bay<2 ? model->panel_transfer_ms*.001 : 0;
    const double dt=a->inv_rate;
    a->bay.k=-expm1(-PS_TAU*320*dt);
    a->bay.scale=model->bay[bay].panel*contact/(dt*PS_TAU*82);
    for(unsigned i=0;i<6;i++) {
        const unsigned m=index[i][0], n=index[i][1];
        const double kx=m/model->width, ky=n/model->length;
        const double w=wave*(kx*kx+ky*ky);
        /* Constant loss factor above the fundamental, plus joint losses. */
        const double loss=(!i && transfer) ? 1/transfer :
            1/tau+.021*(w-wave*(1/(model->width*model->width)+1/(model->length*model->length)));
        const double wd=sqrt(w*w-loss*loss);
        const double shape=sin(pi*m*x)*sin(pi*n*y);
        const double radiation=4*area/(pi*pi*m*n);
        /* Reference mobility for the normalized mount impulse bus. */
        double gain=shape*radiation/mass*12;
        if(transfer) gain*=tau/transfer;
        if(!i && transfer) {
            support_init(&a->carrier,wd/PS_TAU,transfer,2*dt/transfer,dt);
            support_init(&a->panel,wd/PS_TAU,transfer,2*dt/transfer,dt);
        }
        ps_audio_mode *p=&a->bay.mode[i];
        support_init(p,wd/PS_TAU,1/loss,gain,dt);
        p->harmonic=loss/wd;
    }
}

static inline double panel_tick(ps_audio *a,double impulse)
{
    /* Spread the input over the joint compliance before differentiating.
     * For impulse response e^-ct sin(wd t)/wd the velocity is x-c*y/wd.
     * Differencing includes the direct acceleration during contact. */
    a->bay.load+=a->bay.k*(impulse-a->bay.load);
    if(fabs(a->bay.load)<1e-22) a->bay.load=0;
    double v=0;
    for(unsigned i=0;i<6;i++) {
        ps_audio_mode *p=&a->bay.mode[i];
        support_tick(p,a->bay.load);
        v+=p->x-p->harmonic*p->y;
    }
    if(a->panel.gain) v=support_tick(&a->panel,support_tick(&a->carrier,v));
    const double out=(v-a->bay.velocity)*a->bay.scale;
    a->bay.velocity=v;
    return out;
}

/* Append the acoustic variants so the existing indices stay stable. */
static const char *const rooms[] = {
    "pb300sx-room", "desktop-room", "tower-room", "damped-room",
    "pb300sx-coupled", "desktop-coupled", "tower-coupled", "damped-coupled"
};
enum { dry_count=sizeof(cases)/sizeof(*cases) };
unsigned ps_surface_index(const char *name)
{
    for (unsigned j=0;name && j<4;++j)
        if (!strcmp(rooms[4+j],name)) return j+1;
    return 0;
}
const char *ps_case_name(uint32_t index)
{
    if (index<dry_count) return cases[index].name;
    index-=dry_count;
    return index<sizeof(rooms)/sizeof(*rooms) ? rooms[index] : NULL;
}

/* The two banks of room variants follow the dry enclosure order. */
unsigned ps_room_index(unsigned case_index)
{
    return case_index < dry_count ? 0 : 1 + (case_index - dry_count) % (dry_count - 1);
}

int ps_set_case(ps_drive *d, const char *name)
{
    if (!d || d->s.frame || !name) return 0;
    unsigned i=0;
    const int muted=!strcmp(name,PS_CASE_MUTED);
    if (!muted)
        while (ps_case_name(i) && strcmp(name,ps_case_name(i))) ++i;
    if (!ps_case_name(i)) return 0;
    ps_audio *a=&d->audio;
    const unsigned coupled=ps_surface_index(name);
    const unsigned enclosure=ps_room_index(i);
    ps_surface *surface=coupled ? ps_surface_create(d->c.sample_rate,name) : NULL;
    if ((coupled && !surface) || !ps_room_setup(a,&d->c,enclosure)) {
        ps_surface_destroy(surface);
        return 0;
    }
    ps_surface_destroy(a->surface);
    a->surface=surface;
    a->mount_load=0;
    a->muted=muted;
    a->case_name=muted ? PS_CASE_MUTED : ps_case_name(i);
    if (enclosure) i=enclosure;
    const case_model *model=&cases[i];
    memset(&a->bay,0,sizeof a->bay);
    a->guide_mount[0].gain=0;
    a->upper[0].gain=0;
    a->clamp_loss=0;
    a->panel.gain=0;
    if (!i) return 1;
    const unsigned j=d->c.kind<=PS_FLOPPY_525 ? d->c.kind : 2;
    const double contact=.35+d->c.mounting;
    const double loss=.84+.25*d->c.mounting;
    panel_init(a,model,j,contact);
    support_init(&a->bracket,model->bay[j].bracket_hz,.013/loss,
                 model->bay[j].bracket*contact,a->inv_rate);
    support_init(&a->cage,model->bay[j].cage_hz,.017/loss,
                 model->bay[j].cage*contact,a->inv_rate);
    /* Higher bending modes fitted to the upper bands of the two PB
     * bays. Estimated poles, not individual STEP orders. The shared
     * response near 1.43 kHz and the local sheet-metal response above
     * 2 kHz are most exposed as the guide releases between strokes. */
    a->shoe=model->bay[j].shoe;
    if (model->bay[j].flex_gain) {
        const double flex=model->bay[j].flex_gain*contact;
        const double local=model->bay[j].local_gain*contact;
        support_init(&a->upper[0],1435,.007/loss,.74*flex,a->inv_rate);
        support_init(&a->upper[1],model->bay[j].local_hz,.005/loss,.62*local,a->inv_rate);
        support_init(&a->upper[2],j ? 1785 : 1705,.006/loss,(j ? -1.05 : -.66)*flex,a->inv_rate);
        support_init(&a->upper[3],j ? 2210 : 2540,.004/loss,-.71*local,a->inv_rate);
    }
    /* A pair of coupled guide and frame modes. The in-phase and
     * out-of-phase motions have opposite residues at the bracket.
     * Pole estimates from the first PB 3.5-inch seek only. */
    if (model->bay[j].guide) {
        const double gain=model->bay[j].guide*contact;
        /* Reduced joint loss on the paired guide modes. Estimate
         * from the spread of upper partials with the PB case fitted.
         * Applied to the freely decaying state, never to the STEP. */
        a->clamp_loss=-expm1(-85*contact*a->inv_rate);
        /* The local guide flexes before loading the bracket. The
         * driving pole follows the early 330 Hz peak, between the two
         * fitted modes. Its origin cannot be isolated from one mic. */
        support_init(&a->guide_base,330,
                     .060,2*a->inv_rate/.060,a->inv_rate);
        support_init(&a->guide_mount[0],model->bay[j].lower_hz,
                     .001*model->bay[j].lower_ms/loss,gain,a->inv_rate);
        support_init(&a->guide_mount[1],model->bay[j].upper_hz,
                     .001*model->bay[j].upper_ms/loss,-gain,a->inv_rate);
    }
    a->preload=model->preload*(j==0 ? 1 : .15);
    a->leakage=model->bay[j].leak;
    a->cover_k=1-exp(-PS_TAU*model->cutoff*a->inv_rate);
    return 1;
}

/* Seekable decorrelated noise with zero mean, addressed by sample and source.
 * Do not consume the medium or controller RNG even for one-shot impacts. */
static inline double
noise(uint32_t x)
{
    x ^= x >> 16;
    x *= UINT32_C(0x7feb352d);
    x ^= x >> 15;
    x *= UINT32_C(0x846ca68b);
    x ^= x >> 16;
    return ((double) x + .5) * (1.0 / 2147483648.0) - 1.0;
}

/* Interpolated spatial roughness. The disk map wraps once per turn.
 * The rail is indexed by absolute position, so it retraces on return.
 * Attenuate features too fine to resolve at the current travel rate. */
static inline double
texture(uint32_t key, double pos, double cells_per_sample, uint32_t mask)
{
    if (cells_per_sample>=.50) return 0;
    const uint32_t i=(uint32_t)pos;
    const double u=pos-i;
    const double t=u*u*(3-2*u);
    const double a=noise(key^(i&mask)), b=noise(key^((i+1)&mask));
    return (a+t*(b-a))*clip((.5-cells_per_sample)/.24,0,1);
}

/* Phase in turns. Shaft, belt and gear coordinates are nonnegative,
 * bounded by the current turn or the sled stroke. Truncation therefore
 * gives floor exactly, even at the largest supported harmonic. */
static inline double
wave(double turns)
{
    double x = turns - (int)(turns + .5);
    x = PS_TAU * (x > .25 ? .5 - x : (x < -.25 ? -.5 - x : x));
    const double x2 = x * x;
    return x * (1 + x2 * (-1.0 / 6 + x2 * (1.0 / 120 + x2 * (-1.0 / 5040 +
                x2 * (1.0 / 362880 - x2 / 39916800)))));
}

/* Fade the highest orders before they reach Nyquist on a fast spindle. */
static inline double
order(double phase, double turns_per_sample, double multiplier)
{
    const double h = turns_per_sample * multiplier;
    if (h >= .47)
        return 0;
    const double value=wave(phase * multiplier);
    /* Avoid division across the passband. Leave the rounded transition
     * at .38 to the original expression. */
    return h<=.375 ? value : value * clip((.47 - h) / .09, 0, 1);
}

/* Optical profiles select loader behaviour only. Custom voices and
 * the built-in catalog use the same representation on the sample path. */
static inline const ps_voice *
audio_profile(const ps_audio *a, const ps_config *c)
{
    return a->has_custom_voice || c->kind >= PS_CD ? NULL : ps_voice_get(c->profile);
}

static inline const ps_voice_spec *
resolve_voice(const ps_audio *a, const ps_voice *profile)
{
    if (a->has_custom_voice)
        return &a->custom_voice;
    return profile ? &profile->spec : NULL;
}

int
ps_audio_default_voice(uint32_t kind, ps_voice_spec *out)
{
    static const double finish[PS_KIND_COUNT][2]={
        {.006,.012}, {.008,.013}, {.145,.009}, {.012,.014},
        {.055,.009}, {.022,.007}, {.023,.005}, {.023,.005}
    };
    if (!out || kind >= PS_KIND_COUNT) return 0;
    ps_config def;
    if (!ps_defaults(&def, kind, 48000)) return 0;
    memset(out, 0, sizeof(*out));
    out->kind = kind;
    out->rpm = def.nominal_rpm;
    out->finish_mm = finish[kind][0];
    out->finish_gain = finish[kind][1];
    for (int i = 0; i < PS_AUDIO_MODES; i++) {
        out->hz[i] = bodies[kind].hz[i];
        out->weight[i] = 1.0;
        out->decay_ms[i] = shapes[i].tau_ms;
    }
    out->motor = 1.0;
    out->surface = 1.0;
    out->step = 1.0;
    out->slide = 1.0;
    return 1;
}

void
ps_audio_init(ps_audio *a, const ps_config *c)
{
    const int has_cv = a->has_custom_voice;
    const ps_voice_spec cv = a->custom_voice;
    const acoustic_body *body = &bodies[c->kind];
    memset(a, 0, sizeof(*a));
    a->has_custom_voice = has_cv;
    a->custom_voice = cv;
    const ps_voice      *profile = audio_profile(a, c);
    const ps_voice_spec *v       = resolve_voice(a, profile);
    a->slim = c->kind >= PS_CD && (has_cv ? cv.slim_start : ps_profile_is_slim(c->profile));
    ps_bearing_init(&a->bearing_model,c);
    a->single_hall = v && v->single_hall;
    a->count        = c->fidelity == PS_DETAILED ? PS_AUDIO_MODES : 8;
    a->noise_key    = c->seed ^ (UINT32_C(0x9e3779b9) * (c->kind + 1));
    a->rate         = c->sample_rate;
    a->inv_rate     = 1.0 / a->rate;
    if(a->slim) {
        const double tau=.00056;
        support_init(&a->stator_flex,3190,tau,.20*a->inv_rate/tau,a->inv_rate);
    }
    if(c->kind>=PS_CD) {
        /* Simply supported round steel guides. For a solid cylinder
         * sqrt(I/A)=diameter/4. The estimated free span, screw root
         * and joint loss differ from the yoke's own resonances. */
        const double span=c->kind==PS_CD ? .080 : .074;
        /* Lossy pickup shoe between the suspended objective and guide.
         * Approximate its mobility by two real poles. */
        a->shoe_kl=-expm1(-PS_TAU*620*a->inv_rate);
        a->shoe_kh=-expm1(-PS_TAU*2800*a->inv_rate);
        const double pi=PS_TAU/2;
        for(unsigned j=0;j<3;j++) {
            double k=(j==2?3:2)*pi/(span*(j==1?.78:1));
            double omega=k*k*(j==1?.0024:.003)*.25*sqrt(2e11/7850);
            double loss=.046+.049*c->mounting+(j==1?.023:0);
            if(omega*a->inv_rate<.88*pi)
                support_init(&a->rail_bend[j],omega/PS_TAU,1/(loss*omega),
                             omega*a->inv_rate*(j==2?.29:.56),a->inv_rate);
        }
    }
    a->inv_speed    = 1.0 / (c->kind>=PS_CD ? 6500 : c->nominal_rpm);
    a->inv_current  = 1.0 / c->max_current;
    a->inv_velocity = 1.0 / c->max_velocity;
    a->k_air        = 1 - exp(-PS_TAU * 2700 * a->inv_rate);
    a->k_rumble     = 1 - exp(-PS_TAU * 510 * a->inv_rate);
    a->k_hiss       = 1 - exp(-PS_TAU * 7300 * a->inv_rate);
    a->radiation_k  = ps_radiation_k(a->rate);
    a->k_body       = 1 - exp(-PS_TAU * 10700 * a->inv_rate);
    a->k_shock      = 1 - exp(-PS_TAU * 3100 * a->inv_rate);
    a->k_motor      = 1 - exp(-PS_TAU * 76 * a->inv_rate);
    a->k_act        = 1 - exp(-PS_TAU * 158 * a->inv_rate);
    a->k_load       = 1 - exp(-PS_TAU * 92 * a->inv_rate);
    a->k_flux       = 1 - exp(-PS_TAU * 450 * a->inv_rate);
    /* Equivalent roughness spacing in mm, acoustic transfer from the
     * loaded guide, and transmission of a motor step to the housing.
     * Rotating pivots and linear guides have different contact areas. */
    static const double guide[PS_KIND_COUNT][3]={
        {.045,.010,.81}, {.072,.012,.78}, {.27,.0035,1}, {.073,.009,.70},
        {.120,.010,1}, {.100,.008,1}, {.085,.007,1}, {.085,.007,1}
    };
    a->guide_mm=guide[c->kind][0];
    a->guide_level=guide[c->kind][1]*(v ? v->slide : 1);
    a->step_path=guide[c->kind][2];
    if (c->kind==PS_ST506) {
        /* Cushion the transmitted force at the mount. Keep electrical
         * step edges and the carriage timing independent of this pole. */
        a->k_strike=1-exp(-PS_TAU*1100*a->inv_rate);
        if (v && v->index_recal) a->step_path=1.02;
        else a->guide_level*=1.6;
    }
    /* Effective fine-feature spacing projected onto radial travel.
     * Each voice has its own surface finish. At low output rates the
     * moving contact averages unresolved features over a larger patch. */
    static const double finish[PS_KIND_COUNT][2]={
        {.006,.012}, {.008,.013}, {.145,.009}, {.012,.014},
        {.055,.009}, {.022,.007}, {.023,.005}, {.023,.005}
    };
    a->finish_mm=v ? v->finish_mm : finish[c->kind][0];
    a->finish_gain=v ? v->finish_gain : finish[c->kind][1];
    if (v && v->soft_carriage) {
        a->step_path=.68;
        a->guide_mm=.080;
        a->k_shock=1-exp(-PS_TAU*1350*a->inv_rate);
    }
    if (profile && profile->step_path)
        a->step_path = profile->step_path;

    if (c->kind == PS_HDD) {
        /* Three pivot modes use the otherwise idle carriage state. */
        static const ps_pivot generic = {
            {681,1128,1932}, {7,6,4}, {.037,-.054,.051}, .032, .53
        };
        const ps_pivot *pivot = profile && profile->pivot ? profile->pivot : &generic;
        a->pivot_path = pivot->pivot_path;
        a->frame_path = pivot->frame_path;
        /* Load transfer through the pivot seat and slower flex loop. */
        a->pivot_k=a->inv_rate/(.000115+a->inv_rate);
        a->flex_k=a->inv_rate/(.00062+a->inv_rate);
        for (int i=0;i<3;i++) {
            ps_audio_mode *m=&a->carriage[i];
            const double w=PS_TAU*pivot->hz[i]*a->inv_rate;
            const double r=exp(-1000*a->inv_rate*(.85+.30*c->mounting)/pivot->ms[i]);
            m->re=r*cos(w);
            m->im=r*sin(w);
            m->gain=pivot->drive[i];
        }
    }

    /* Motor shell, actuator bracket and brake carrier are outside the
     * sealed pack. Keep their direct radiation separate from the mount. */
    if (c->motor_exposure>0) {
        const double hz[3]={1070,2385,3480};
        const double tau[3]={.010,.0055,.0039};
        for (int i=0;i<3;++i) {
            ps_audio_mode *m=&a->exposed[i];
            const double w=PS_TAU*hz[i]*a->inv_rate;
            const double r=exp(-a->inv_rate/tau[i]);
            m->re=r*cos(w);
            m->im=r*sin(w);
            m->harmonic=2*(1-r);
            m->diffuse=sqrt(2*(1-r*r));
        }
    }
    /* Broad transfer of base and cover, separate from rolling geometry.
     * The ST-225 has stronger seat and low plate participation. Couple
     * the same contact force into these modes. A fixed seat mobility
     * spans the falling outer-race line during coast without retuning
     * the cage. Reduce the upper plate response near inner orders 3/9. */
    const int fitted_seat = profile && profile->fitted_seat;
    if (c->balls) {
        const double center[]={619,1100,1665,135,413}, width[]={72,95,145,32,55};
        const double gain[]={1.65,.55,1.16};
        const double seat_gain[]={1.04,.94,.22,.46,1.40};
        a->support_count=fitted_seat ? 5 : 3;
        for (unsigned i=0;i<a->support_count;i++) {
            ps_audio_mode *m=&a->support[i];
            const double w=PS_TAU*center[i]*a->inv_rate;
            const double r=exp(-PS_TAU*width[i]*a->inv_rate*(.6+.6*c->mounting));
            m->re=r*cos(w); m->im=r*sin(w);
            m->gain=fitted_seat ? seat_gain[i] : gain[i]; m->harmonic=2*(1-r);
        }
    }
    if (fitted_seat) {
        /* Equivalent mount, fixture and acoustic pickup. The MP3's 1x
         * sweep peaks and valleys recur at the same speeds on the way
         * down. Fit four damped mobilities to both sweeps. These are
         * estimates of the recording setup, not bare chassis modes.
         * Use trapezoidal integration of x'' + 2*zeta*w*x' + w^2*x = F.
         * k is w*dt/2. Store velocity and w times displacement. */
        static const double hz[]={29.8,38.7,42.5,50.2};
        static const double damping[]={.056,.044,.040,.027};
        static const double gain[]={4.94,1.47,2.20,1.18};
        /* The recording includes motion of the test fixture. Keep its
         * speed-dependent peaks but reduce that path by 6 dB relative
         * to the raw fit, independently of the bearing and actuator. */
        const double mount_coupling=.501187;
        for (unsigned i=0;i<4;i++) {
            double k=.5*PS_TAU*hz[i]*a->inv_rate;
            double loss=2*damping[i]*(1.36-.50*c->mounting);
            a->mount[i].k=k;
            a->mount[i].scale=1/(1+k*(k+loss));
            a->mount[i].gain=mount_coupling*gain[i]*(.28+c->mounting)*2*damping[i];
        }
        /* Effective seat compliance / damping time from the roll-off
         * of higher ball-pass harmonics relative to the low orders. */
        a->seat_k=a->inv_rate/(.00030+a->inv_rate);
        /* Fixed outer race seated in the casting. A broad, compliant
         * load path carries its fundamental into the low modes but
         * transmits less of each sharp pulse to the upper plate. */
        a->outer_h=tan(PS_TAU*.5*162*a->inv_rate);
        a->outer_scale=1/(1+a->outer_h*(a->outer_h+1.28));
        const double cage_ratio=.5*(1-c->ball_ratio*cos(c->contact_angle));
        /* Average rolling excitation over one nominal outer-race ball
         * passage. A finite time constant lets it unload at standstill. */
        const double pass_hz=c->balls*cage_ratio*c->nominal_rpm/60;
        a->contact_k=1-exp(-pass_hz*a->inv_rate);
    }
    a->wind_gain=c->wind_gain;
    a->step_gap = 1;
    if (c->kind == PS_FLOPPY_35 || c->kind == PS_FLOPPY_525) {
        if (profile && profile->compliant_guide) {
            /* The Epson samples share a housing and a 250-253 Hz band.
             * Model a compliant guide support as one possible source.
             * The damping and impulse transfer are estimates. */
            const int small=c->kind==PS_FLOPPY_35;
            const double damping=.84+.25*c->mounting;
            support_init(&a->rail,252,.012/damping,small ? .006 : .010,a->inv_rate);

            /* A guide shoe bears on several fine asperities at once.
             * Average uncorrelated loads as 1/sqrt(N), estimating the
             * loaded length at a quarter of the coarse feature spacing.
             * Use material lengths before the sample-rate clamp. */
            a->finish_gain*=sqrt(a->finish_mm/(a->finish_mm+.25*a->guide_mm));
        }
        const int family = c->kind == PS_FLOPPY_35 ? (v && v->soft_carriage) :
                           (c->track_pitch_mm < .4 ? 2 : 3);
        const step_body *body_step = &step_bodies[family];
        a->guide_family=family;
        /* Preloaded sliding guide (e.g. US4528607A). Estimate a
         * characteristic renewal distance from the fine surface pitch.
         * Recovery time and relative coupling to each deck are estimates.
         * The softer 3.5-inch guide transmits less of the release and
         * the long-travel carriage has a stronger breakaway impulse. */
        static const double guide_transfer[] = {.104,.072,.18,.18};
        a->relaxed=a->junction=1;
        a->healing=a->inv_rate/.006;
        a->slip_mm=.12*a->finish_mm;
        a->breakaway=guide_transfer[family];
        /* Estimated guide rocking and bending participation. Longer
         * carriages give more leverage to the loaded screw flank. */
        static const double guide_shape_by_family[][2] = {
            {.36,.32}, {.28,.41}, {.72,.43}, {.57,.50}
        };
        a->rocking=guide_shape_by_family[family][0];
        a->flexure=guide_shape_by_family[family][1];
        a->step_path*=1.32;
        const double damping=.84+.25*c->mounting;
        for (int i=0;i<3;i++) {
            const shoe_fit *fit=&shoe_modes[family][i];
            support_init(&a->shoe_modes[i],fit->hz,.001*fit->ms/damping,fit->residue,a->inv_rate);
        }
        for (int i=0; i<6; ++i) {
            ps_audio_mode *m=&a->carriage[i];
            const double w=PS_TAU*body_step->hz[i]*a->inv_rate;
            const double tau=i==4 ? .71*body_step->ms[i] : body_step->ms[i];
            const double r=exp(-1000*a->inv_rate*damping/tau);
            m->re=r*cos(w);
            m->im=r*sin(w);
            m->gain=body_step->drive[i];
            m->diffuse=body_step->guide[i];
            m->harmonic=body_step->release[i];
        }
    }
    a->deck.travel=-1;
    for (unsigned i = 0; i < a->count; i++) {
        a->deck.disk[i]=shapes[i].disk;
        a->deck.anchor[i]=i<2 ? .18*shapes[i].head : shapes[i].head;
        const double hz = v ? v->hz[i] : body->hz[i];
        const double tau = v ? v->decay_ms[i] : shapes[i].tau_ms;
        const double   w = PS_TAU * hz * a->inv_rate;
        const double   damping = i < 2 ? 1.4 - .65 * c->mounting : .9 + .32 * c->mounting;
        const double   r = exp(-1000 * a->inv_rate * damping / tau);
        a->deck.base_re[i] = r * cos(w);
        a->deck.base_im[i] = r * sin(w);
        a->deck.gain[i]    = (i < 2 ? .18 + 1.12 * c->mounting : .94 - .19 * c->mounting);
        a->deck.gain[i]   *= clip((.47 - hz * a->inv_rate) / .1, 0, 1);
        if (v) a->deck.gain[i] *= v->weight[i];
        /* The two low ST3120A modes dominate head motion but couple
         * weakly to the spindle in the supplied run-up. Keep their full
         * actuator transfer even while the motor sweeps through them. */
        a->deck.spindle[i] = shapes[i].spindle;
        if (i < 2 && profile && profile->low_spindle)
            a->deck.spindle[i] *= profile->low_spindle;
        /* ST-225. The isolated early commutations excite the 1.13 kHz
         * cover mode about 6 dB above the 585 Hz base mode. Estimate
         * participation at the winding seat separately from imbalance,
         * rolling contact and the carriage attachment. */
        static const double winding_path[PS_AUDIO_MODES]={
            .20,.90,.45,1.65,.50,.50,.50,.50,1.05,3.8,.50,.50
        };
        a->deck.winding[i]=a->deck.spindle[i]*(a->seat_k ? winding_path[i] : 1);
        a->deck.harmonic[i] = 2 * (1 - r);
        a->deck.diffuse[i]  = sqrt(2 * (1 - r * r));
    }
}

/* The radius and the engaged flank determine participation and
 * the shifted poles. Keep the oscillator states continuous on seeks. */
static void
project_deck(ps_audio *a, const ps_config *c, double travel, double bow, double rock)
{
    a->deck.travel=travel;
    a->deck.rock=rock;
    const int floppy=c->kind<=PS_FLOPPY_525;
    const double mobility = floppy ? 1 : c->kind == PS_ST506 ? .55 :
                            c->kind >= PS_CD ? .85 : c->kind == PS_HDD ? .30 : 0;
    const double twist_load = mobility * travel;
    const double bend_load = mobility * bow;
    for (unsigned i = 0; i < a->count; i++) {
        const mode_shape *p = &shapes[i];
        const double change = frame_path[i].twist*twist_load + frame_path[i].bend*bend_load;
        double projection=1+change;
        if (floppy && i<8) {
            const guide_residue *g=&guide_modes[a->guide_family][i];
            projection=g->outer+(g->inner-g->outer)*travel+g->bend*bow;
            projection+=1.5*frame_path[i].twist*rock;
        }
        a->deck.head[i] = p->head * projection;
        /* A moving point mass adds m*shape^2 to modal mass. For a floppy
         * carriage estimated at 15% of effective mass, linearize the inverse
         * at shape=1. The modal frequency changes by half the fractional
         * inverse-mass change. Rotate the existing state without resetting
         * its phase or changing motor order frequencies. */
        a->deck.inverse_mass[i] = floppy ? 1 - .30*change : 1;
        double re=a->deck.base_re[i], im=a->deck.base_im[i];
        if (floppy) {
            const double angle=-.15*change*im;
            const double cosine=1-.5*angle*angle;
            re=a->deck.base_re[i]*cosine-a->deck.base_im[i]*angle;
            im=a->deck.base_im[i]*cosine+a->deck.base_re[i]*angle;
        }
        a->deck.re[i]=re;
        a->deck.im[i]=im;
    }
}

/* Bearing impacts follow cage geometry. A two-sample fractional impulse
 * avoids snapping every contact to the closest output sample. */
static inline double
bearing_impact(ps_audio *a, double phase, double severity)
{
    double d = phase - a->shaft_last;
    a->shaft_last = phase;
    d = fabs(d - floor(d + .5));
    const double travel = 3.6 * d;
    double       out    = a->race_tail;
    a->race_tail = 0;
    a->race += travel;
    if (a->race >= 1.0) {
        a->race -= 1.0;
        const double fraction = a->race / travel;
        out += fraction * severity;
        a->race_tail = (1 - fraction) * severity;
    }
    return out;
}

float
ps_audio_tick(ps_audio *a, const ps_config *c, const ps_state *s, double field_sq,
              double loader_sound, double loader_kick)
{
    const ps_voice      *profile = audio_profile(a, c);
    const ps_voice_spec *v       = resolve_voice(a, profile);
    const acoustic_body *b = &bodies[c->kind];
    const uint32_t key = (uint32_t) s->frame ^ (uint32_t) (s->frame >> 32) ^ a->noise_key;
    const double rolling_sound=ps_bearing_surface(&a->bearing_model,c,s);
    const double bearing_n = noise(key);
    const double air_n     = noise(key ^ UINT32_C(0xa511e9b3));
    const int floppy = c->kind == PS_FLOPPY_35 || c->kind == PS_FLOPPY_525;
    const double reference = floppy ? ps_head_rated(c->kind) : b->coil_a;
    const double coil = clip(s->actuator_current / reference, -1.5, 1.5);
    /* Skip the resonators only after both output paths have rung down.
     * The motor, head, controller and loader still run on every sample.
     * A step or a tray movement can make sound even with the motor off. */
    if (c->kind < PS_CD && !s->rpm && !s->target_rpm && !s->faults &&
        !s->seek_busy && !s->step_impulse && !s->impact && !loader_sound && !loader_kick &&
        !s->head_load && !s->current && fabs(s->velocity)<1e-8 &&
        fabs(coil-a->last_coil)<1e-14 && !rolling_sound) {
        if (a->silent_frames >= 2*c->sample_rate) {
            /* Keep the background noise history in phase for restart. */
            filter(&a->bearing,bearing_n,a->k_rumble);
            a->mount_load=0;
            if (!floppy)
                filter(&a->airflow,air_n,a->k_air);
            filter(&a->air_dc,a->airflow,a->k_rumble);
            return 0;
        }
        ++a->silent_frames;
    } else a->silent_frames=0;
    const double slip_n    = noise(key ^ UINT32_C(0x63d83595));
    const double slide_n   = noise(key ^ UINT32_C(0xc2b2ae35));
    const double phase     = s->phase;
    const double frequency = fabs(s->rpm) * (1.0 / 60) * a->inv_rate;
    const double speed     = clip(fabs(s->rpm) * a->inv_speed, 0, 1.6);
    const double moving    = clip(7 * speed, 0, 1);
    const double pole      = s->pole_pairs;
    const double shaft     = wave(phase);
    const double twice     = wave(2 * phase + .13);
    const double wear      = c->wear;
    const double bad_race  = (s->faults & PS_FAULT_BEARING) ? 1.0 : wear * wear * .32;
    /* A short mechanical averaging time attenuates individual switched
     * winding samples. The magnetic orders are evaluated analytically. */
    const double current   = fabs(filter(&a->winding, s->current * a->inv_current, a->k_flux));
    const double drive     = clip(fabs(s->duty * s->bus_voltage / c->voltage), 0, 1.2);
    const double torque    = clip(s->torque * a->inv_current / c->torque_constant, -1.5, 1.5);
    const double load      = clip(s->load_torque * a->inv_current / c->torque_constant, -1.5, 1.5);
    const double reaction  = filter(&a->torque, torque, a->k_flux);
    const double ac_torque = reaction - filter(&a->motor_dc, reaction, a->k_motor);
    const double ac_load   = load - filter(&a->load_dc, load, a->k_load);

    /* Current excites magnetic forces. The mechanical phase is authoritative
     * even across motor restarts, changing CLV and voltage-limited ramps. */
    double motor_phase = phase;
    double motor_freq  = frequency;
    if (c->kind == PS_FLOPPY_525) {
        /* Ideal 26:7 belt. Include the turn count so a disk index crossing
         * cannot truncate the motor waveform at a fractional motor turn. */
        motor_phase = ((double) (s->revolutions % 7) + phase) * (26.0 / 7.0);
        motor_freq *= 26.0 / 7.0;
    }
    /* A two-winding motor already drives the shell through the Hall
     * torque notches and its measured shaft orders. A six-step field
     * here would superimpose a second, incompatible commutation train. */
    double mag = 0;
    if (moving && !a->single_hall) {
        mag = .56 * order(motor_phase, motor_freq, 2 * pole)
            + order(motor_phase, motor_freq, 6 * pole)
            + .35 * order(motor_phase, motor_freq, 12 * pole);
        if (c->fidelity == PS_DETAILED)
            mag += .19 * order(motor_phase, motor_freq, 18 * pole)
                 + .11 * order(motor_phase, motor_freq, 24 * pole);
        mag *= b->magnetic * moving * (.014 * current + .006 * drive) * (1 + .11 * twice);
    }
    /* A slim spindle is isolated from the main chassis. Keep the
     * radial pressure path separate from torque at the bearing boss. */
    if(a->slim) mag*=.075;
    const double imbalance = speed * speed * (.003 + .009 * c->imbalance);
    const double rotation  = imbalance * (shaft + .27 * twice) + .021 * s->vibration + mag;
    /* A slim deck carries more of the radial force through its shell
     * and less of the reaction torque through the spindle boss. */
    const double mount_torque=a->slim ? .27*ac_torque : ac_torque;
    double motor = rotation + .020 * mount_torque + .017 * ac_load;
    if(a->slim) {
        /* Radial pressure depends on squared gap flux. Use the actual
         * winding current and eccentric gap. The DC preload cannot
         * radiate. The ordinary shaft orders above continue throughout. */
        const double field=s->current*a->inv_current*(1+c->imbalance*shaft);
        const double pressure=field*field;
        const double force=pressure-filter(&a->stator_pressure,pressure,a->k_flux);
        motor+=.021*force+.15*support_tick(&a->stator_flex,force);
    }
    if (v) {
        motor *= v->motor;
        /* Rotor orders of the direct-drive winding disappear on coast.
         * Local changes in air gap modulate the magnetic force. */
        const double excitation = (c->kind == PS_FLOPPY_35 || v->index_recal) ?
            clip(4*drive + .8*current,0,1) * (.93 + .14*shaft + .12*twice) : 1;
        /* A stationary rotor has no shaft orders. Keep the current
         * filters, stepper, frame and room running during coast-down. */
        if (speed)
            for (int j=0; j<6; ++j)
                motor += v->level[j] * excitation * speed * order(phase,frequency,v->order[j]) *
                         (.78 + .22*drive + .04*twice);
    }

    /* Independent bearing, turbulence and surface noise. Only the excitation
     * vanishes at rest. The structure must still be free to ring down. */
    const double rumble = filter(&a->bearing, bearing_n, a->k_rumble);
    const double ambience = v ? v->surface : 1;
    const double bearing = (c->kind==PS_HDD || c->kind==PS_ST506 ? .18 : .75) * ambience * b->bearing * speed * (.006 + .009 * wear + .025 * bad_race)
                         * (1 + .15 * shaft + .19 * bad_race * twice) * (2.1 * rumble + .38 * bearing_n);
    const double rim_mm = PS_TAU * frequency * c->outer_mm;
    /* A slow diskette convects disturbances past the jacket opening.
     * Estimate the air correlation length at 0.14 mm of rim travel. */
    const double air = filter(&a->airflow, air_n, floppy ? rim_mm / (rim_mm + .14) : a->k_air);
    /* Smooth only the radiation gain. Windage torque is independent. */
    const double wind_gain=filter(&a->wind_gain,c->wind_gain,a->inv_rate/(.015+a->inv_rate));
    const double wind = wind_gain * (c->kind==PS_HDD || c->kind==PS_ST506 ? .51 : a->slim ? .46 : .85) * ambience * b->air * speed * speed * (.032 + .004 * twice)
                      * (air - filter(&a->air_dc, air, a->k_rumble));
    const double rub = clip(s->contact, 0, 1) * moving;
    const double rub_spot = rub * (.68 + .32 * twice);
    /* Only a flexible disk has normal head contact in this model.
     * The liner spans the outer pack. The smaller head footprint moves
     * at the local tangential speed. Pressure follows actual loading.
     * Low spatial orders recur each turn, finer fibres change as they
     * slip. Both components vanish with the sliding speed. */
    double friction=0;
    if (floppy) {
        const double head_mm=PS_TAU*frequency*s->radius;
        const double angular=texture(a->noise_key^0x7ab126u,phase*512,frequency*512,511);
        const double liner=filter(&a->liner,slip_n,rim_mm/(rim_mm+.32));
        const double head=filter(&a->head_grain,noise(key^UINT32_C(0xb27bc8f3)),
                                 head_mm/(head_mm+.17));
        const double pressure=s->head_load*(1+1.5*wear)*s->radius/c->outer_mm;
        const double drag=.0022*liner+.0038*pressure*(.74*head+.26*angular);
        friction=ambience*b->surface*speed*drag*(1+.18*shaft+.09*twice);
    } else if (c->kind==PS_ZIP) {
        const double mm=PS_TAU*frequency*s->radius;
        friction=.0035*speed*s->head_load*filter(&a->head_grain,slip_n,mm/(mm+.35));
    }
    /* A real rub has greater pressure and shorter surface features.
     * Keep this independent of carriage motion and ordinary head load. */
    if (s->faults & PS_FAULT_RUB) {
        const double mm=PS_TAU*frequency*s->radius;
        const double patch=texture(a->noise_key^0xb47c31u,phase*32,frequency*32,31);
        friction+=.055*rub_spot*(1+.58*patch)*filter(&a->friction,slip_n,mm/(mm+.075));
    } else a->friction=0;
    const double race = bearing_impact(a, phase, .036 * speed * bad_race);

    /* Sampled coil reaction, including reversals. The arm is silent at a
     * constant holding current. Sliding and impulse energy can coexist. */
    const double velocity = clip(fabs(s->velocity) * a->inv_velocity, 0, 1.4);
    const double ac_coil = coil - filter(&a->coil_dc, coil, a->k_act);
    const double delta_coil = clip(coil - a->last_coil, -.9, .9);
    /* Winding pairs couple differently to the metalwork. Timing comes only
     * from the commanded steps. No artificial dither of their arrival. */
    static const double coupling[4] = { 1.0, .66, .91, .78 };
    if (s->step_impulse != 0)
        a->phase_step = (a->phase_step + (s->step_impulse > 0 ? 1u : 3u)) & 3u;
    const double step = (v ? v->step : 1) * b->step * s->step_impulse * coupling[a->phase_step];
    const double lever = (c->kind == PS_HDD || c->kind == PS_ZIP) ? 2.6 : 1;
    /* Sample the mechanical follower, including the motion between pulses.
     * The fixed HDD pivot transmits less position-dependent reaction than
     * a carriage riding on rails. Keep the unrelated spindle path fixed. */
    const double span = c->outer_mm - c->inner_mm;
    const double travel = clip((c->outer_mm - s->radius) / span, 0, 1);
    const double bow = 4 * travel * (1 - travel);
    double seat = 0, mount_kick = 0, normal_kick = 0, rock = 0, bend = 0;
    double guide_release = 0, radial = 0, guide_force=0;
    if (floppy) {
        /* Air-gap pressure scales as B^2. The variable part due to
         * winding flux falls during a polarity change and recovers
         * as the new phase builds. It also unloads when seek power
         * expires, even if rotor torque has already gone to zero. */
        const double pressure=field_sq/(reference*reference);
        radial=pressure-a->pole_load;
        a->pole_load=pressure;
        /* After a pause the follower unloads. A moving train keeps it
         * preloaded. Vary local coupling with guide position and winding
         * phase while retaining exact controller pulse times. */
        if (step != 0) {
            a->isolated = a->relaxed;
            a->step_gap = 0;
            a->flank=s->step_impulse;
            /* Reactions at the two guide supports follow carriage
             * position. Rail compliance is highest at midspan. */
            const double support=1-.28*bow;
            a->guide_load=support*(.82+.18*coupling[a->phase_step]);
        }
        /* The two guide reactions are proportional to 1-travel and
         * travel. Their difference drives rocking. The screw moment
         * changes sign on reversal, staying engaged through braking.
         * Use the moving follower radius, including fractional tracks. */
        rock=a->rocking*a->flank*(2*travel-1);
        bend=a->flexure*bow;
        a->step_gap+=a->inv_rate;
        if (a->step_gap>1) a->step_gap=1;
        /* React to finite changes of winding torque, including the
         * unloading half of each stroke. STEP itself carries no energy. */
        const double force = a->isolated * delta_coil * (.6+.4*coupling[a->phase_step]);
        /* Lost momentum per frame, normalized to a full-speed stroke.
         * Do not count continued acceleration as a second impact. */
        const double speed_now = s->velocity*a->inv_velocity;
        /* Velocity alone crosses zero even between regular STEP pulses.
         * Allow a settling interval (15 ms on the Panasonic JU-475,
         * estimated for other families) before the guide re-seats.
         * Driver hold time is a separate, controller-specific quantity.
         * Backward Euler for dq/dt=(1-q)/tau-|v|q/D. Only sliding can
         * release the stored shear. Spindle and read gate are independent. */
        const double q=a->junction;
        const double slip=fabs(s->velocity)*a->inv_rate/a->slip_mm;
        /* Elastic unloading of the screw contact starts as sliding
         * stops, before the slower process of junction reformation.
         * A stationary crossing lasting one frame recovers very little. */
        const double unload=fabs(speed_now)<.003 ? a->healing : 0;
        a->relaxed=(a->relaxed+unload)/(1+unload+slip);
        const double recovery=a->step_gap>.015 && fabs(speed_now)<.003 ? a->healing : 0;
        a->junction=(q+recovery)/(1+recovery+slip);
        if (a->junction<1e-22) a->junction=0;
        /* Friction force is proportional to the real contact area q.
         * Its change, rather than a change in energy, loads the frame. */
        if (a->junction<q)
            guide_release=copysign((q-a->junction)*a->guide_load,s->velocity);
        const double arrest = fabs(speed_now) < fabs(a->speed_last) ?
            (a->speed_last-speed_now)*a->isolated*a->guide_load : 0;
        /* Signed impulse from the actual change of carriage momentum.
         * Starting and braking act oppositely. Steady motion adds no
         * energy, and a stopped carriage lets the support ring down. */
        const double kick=(speed_now-a->speed_last)*a->guide_load;
        /* Travel over a fixed guide finish changes normal force.
         * Use the absolute sliding coordinate, so this component
         * retraces the same features in reverse and vanishes at rest.
         * Integrate force over dt before exciting the modes. */
        if (velocity>1e-6) {
            const double grain_mm=2*a->finish_mm;
            const double profile=texture(a->noise_key^0x9bfe3u,travel*span/grain_mm,
                                         fabs(s->velocity)*a->inv_rate/grain_mm,UINT32_MAX);
            guide_force=2900*a->inv_rate*profile*velocity*a->guide_load*(.7+.3*fabs(coil));
        }
        if (a->rail.gain) seat+=support_tick(&a->rail,kick*(1-.5*rock+.5*bend));
        if (a->bay.scale) {
            /* Opposite flanks push the base in the same normal direction.
             * Project the change in speed onto that contact, keeping the
             * axial impulse signed for the cage. Deceleration unloads
             * both contacts, even when the head reverses. */
            const double contact=1.35*a->guide_load*(1+a->flank*a->preload);
            normal_kick=contact*(fabs(speed_now)-fabs(a->speed_last));
            mount_kick=contact*(speed_now-a->speed_last);
        }
        a->speed_last=speed_now;
        for (int i=0; i<6; ++i) {
            ps_audio_mode *m=&a->carriage[i];
            const double shape = 2*carriage_path[i].twist*travel + 2*carriage_path[i].bend*bow;
            const double projection=shape+4*(carriage_path[i].twist*rock+carriage_path[i].bend*bend);
            /* The rotor mount is fixed. Only part of its reaction travels
             * via the screw. The entire arrest force acts through the guide. */
            /* Approximate the small phase change from the follower's
             * modal mass. Use the same orthogonal rotation in both modes. */
            const double phase_load=-.080*shape*m->im;
            const double re=m->re-m->im*phase_load;
            const double im=m->im+m->re*phase_load;
            const double joint=i<2 ? a->clamp_loss*(1-travel)*(1-travel) : 0;
            const double norm=(1-.5*phase_load*phase_load)*(1-joint);
            double impulse=m->gain*force*(1+.45*projection) + m->diffuse*arrest*(1+projection) +
                           m->harmonic*guide_release*(1+projection);
            if (i==4) {
                /* The load point moves with the shoe, while support
                 * poles are fixed to the base. Project the reactions
                 * on the two ends and first bending shape of the rail. */
                const double drive=impulse+m->gain*guide_force;
                seat+=support_tick(&a->shoe_modes[0],drive*(1-.65*travel));
                seat+=support_tick(&a->shoe_modes[1],drive*(.68+.50*bow));
                seat+=support_tick(&a->shoe_modes[2],drive*(.62+.54*travel));
                impulse=.57*drive;
            }
            const double x=norm*(re*m->x-im*m->y)+impulse;
            m->y=norm*(im*m->x+re*m->y);
            m->x=x;
            if (fabs(x)+fabs(m->y)<1e-22) m->x=m->y=0;
            seat+=x;
        }
    }
    const double running = v && v->index_recal ? .17 : 1;
    /* The lead screw and lens do not hit a stop on every current
     * change or focus capture. Retain genuine rail impacts. */
    const double knock = (c->kind>=PS_CD || c->kind==PS_HDD) ? 0 :
        b->seek * (c->kind==PS_ZIP || c->kind==PS_MO ? .012 : .056) * lever * delta_coil;
    const double transmitted = c->kind==PS_ST506 ? filter(&a->strike,step,a->k_strike) :
        floppy ? (v ? v->step : 1)*b->step*delta_coil*coupling[a->phase_step]*(.40+.60*a->guide_load) : step;
    const double bump = .23 * s->impact + a->step_path*
        (running*(.142 * transmitted + knock) + (c->kind==PS_FLOPPY_525 ? .068 : .075)*radial +
         a->breakaway*guide_release);
    const double latch = c->kind>=PS_CD ? 0 : .14 * (s->head_load - a->last_head);
    /* Reaction from the physical change in air-gap torque. A DC held
     * winding supplies no periodic excitation. The finite difference
     * drives an impulse while the AC reaction drives the case modes. */
    /* Average the electrical carrier before differentiating the
     * housing load. Two mechanical poles reject the PWM residue. */
    const double shaft_loss=s->commutation_torque*a->inv_current/c->torque_constant;
    const double loss=filter(&a->flux_reaction,shaft_loss,a->k_shock);
    const double lost=filter(&a->mount_reaction,loss,a->k_shock);
    const double release=s->breakaway_torque*a->inv_current/c->torque_constant;
    const double edge=lost-a->commutation_last;
    a->commutation_last=lost;
    /* Angular averaging through the mount. At speed, adjacent changes
     * overlap and the force is predominantly a continuous vibration. */
    /* On the ST-225 the measured modes resolve overlap themselves.
     * The current transfer already weakens when the governor unloads. */
    /* The slim bridge already excites the stator from actual winding
     * pressure. Only the small tangential reaction reaches the deck. */
    const double winding_hit=(a->slim?.003:.039)*edge/(a->seat_k ? 1 : 1+5*speed*speed)
                            +(a->slim?.009:.27)*release;
    motor+=(a->slim?.002:.008)*(lost-filter(&a->commutation_dc,lost,a->k_motor));
    const double shock = bump + latch + .05 * (load - a->last_load) + .09 * (rub_spot - a->rub_last);
    a->last_coil = coil;
    a->last_head = s->head_load;
    a->last_load = load;
    a->rub_last  = rub_spot;
    /* Sliding friction needs actual travel. No conversion of arbitrary
     * shocks, holding currents or a lock transition to white noise. */
    double slide=0;
    double frame_force=0, flex_force=0;
    if (c->kind==PS_HDD) {
        /* Average the pivot reaction before taking its change. The
         * resulting impulse is independent of the sampling interval. */
        filter(&a->pivot_load,coil,a->pivot_k);
        /* The stationary magnet reacts against the base directly.
         * Its load bypasses compliance in the bearing seat. */
        frame_force=.056*delta_coil;

        /* Presliding shear of the pivot contact. Integrate
         * dz/dt = (v-|v|z)/L implicitly. The flex anchor takes up
         * the slower reaction as the cable bends. All lengths are
         * estimates referred to radial head travel in mm. */
        const double dx=s->velocity*a->inv_rate;
        const double distance=fabs(dx);
        const double shear_change=(dx-distance*a->shear)/(.014+distance);
        a->shear+=shear_change;
        const double previous=a->flex;
        filter(&a->flex,a->shear*(.74+.26*bow),a->flex_k);
        flex_force=.012*shear_change+.033*(a->flex-previous);
        if (velocity>1e-6) {
            /* Rolling contact consumes work per distance. Resolve two
             * scales on the same race on return, averaging fine detail
             * as travel exceeds the width of the contact patch. */
            const double x=travel*span;
            const double coarse=texture(a->noise_key^0xa1391u,x/a->finish_mm,
                                        distance/a->finish_mm,UINT32_MAX);
            const double fine_mm=.14*a->finish_mm;
            const double fine=texture(a->noise_key^0x9bfe3u,x/fine_mm,
                                      distance/fine_mm,UINT32_MAX);
            /* A much finer contact patch is resolved only during
             * slow motion. Couple changes in local shear through the
             * frame. The passing shaft load modulates its preload. */
            const double patch_mm=.045*a->finish_mm;
            const double patch=texture(a->noise_key^0x7d18ab2u,x/patch_mm,
                                       distance/patch_mm,UINT32_MAX);
            const double pressure=(.76+.24*fabs(a->pivot_load))*(1+1.6*wear)*
                                  (1+.11*speed*shaft);
            const double release=pressure*shear_change*patch;
            frame_force+=.091*release;
            const double work=velocity*pressure*fabs(a->shear);
            /* The local path radiates shear rate. The deck integrates
             * the per-sample change in force above. */
            slide=sqrt(work)*(.012+.85*a->finish_gain)*(.81*coarse+.68*fine)
                  +.20*release*(a->rate/48000);
        }
        frame_force*=a->frame_path;
        flex_force*=a->frame_path;
        slide*=a->frame_path;
    } else if (velocity>1e-6) {
        const double dx=fabs(s->velocity)*a->inv_rate;
        const double cells=dx/a->guide_mm;
        const double grain=texture(a->noise_key^0xa1391u,travel*span/a->guide_mm,cells,UINT32_MAX);
        const double slip=filter(&a->slide,slide_n,cells/(cells+.62));
        const double normal=(.65+.35*fabs(coil))*(1+1.6*wear);
        const double pressure=floppy ? (.75+.25*a->guide_load) : 1;
        slide=a->guide_level*velocity*normal*pressure*(.62*grain+.38*slip);
        /* Fine texture follows distance too. Coarse variations in
         * preload modulate the smaller asperities on the same path. */
        const double minimum=c->max_velocity*a->inv_rate*3.2;
        const double spacing=a->finish_mm>minimum ? a->finish_mm : minimum;
        const double fine=texture(a->noise_key^0x9bfe3u,travel*span/spacing,dx/spacing,UINT32_MAX);
        slide+=a->finish_gain*pressure*normal*velocity*(1+.25*grain)*fine;
    }
    /* Periodic loading from the optical sled transmission. Its phase follows
     * actual position, including reversals. The assumed pitch is 0.8 mm. */
    double sled = 0;
    if (c->kind >= PS_CD && a->screw_rate>0) {
        /* Reduction train and lead screw. Both orders reverse with the
         * sled. The mesh force depends on transmitted torque. */
        const double turn=a->screw_turn;
        const double rate=a->screw_rate*a->inv_rate;
        /* Axial load on the nut is not a once-per-turn force. Only
         * rotor imbalance (estimated 0.7 g at 2 um eccentricity)
         * acts at shaft speed. Mesh stiffness variation and motor
         * torque ripple act on a fraction of the contact load. */
        const double omega=PS_TAU*a->screw_rate;
        const double imbalance=.0007*2.e-6*omega*omega;
        const double load=1.17*a->mesh_load*fmin(1,a->screw_rate*.8*a->inv_velocity);
        const double ripple=.009*order(turn,rate,3)+.025*order(turn,rate,11)
                            +.008*order(turn,rate,22);
        sled=.23*(.77+.23*travel)*(imbalance*order(turn,rate,1)+load*ripple);
    } else if (c->kind == PS_MO && velocity > 0) {
        const double gear = s->radius / .8;
        const double rate = fabs(s->velocity) * a->inv_rate / .8;
        sled = .036 * velocity * (order(gear, rate, 1) + .42 * order(gear, rate, 3));
    }
    const double impact = filter(&a->shock, shock, a->k_shock);

    /* The moving yoke radiates through its surface velocity. Holding
     * currents and static offsets have no direct acoustic output. */
    const double pickup = (a->slim?2.45:2.15)*a->pickup_velocity;
    double rail=0;
    if(c->kind>=PS_CD) {
        const double left=a->rail_input[0],right=a->rail_input[1];
        rail=support_tick(&a->rail_bend[0],left-right)
            +support_tick(&a->rail_bend[1],right-.45*left)
            +support_tick(&a->rail_bend[2],left+right);
        /* Broadband inertia path in parallel with local beam bending.
         * A stationary load has no radiated velocity. */
        const double reaction=a->objective_load-filter(&a->shoe_low,a->objective_load,a->shoe_kl);
        rail+=filter(&a->shoe_high,reaction,a->shoe_kh);
    }
    double output = pickup + .82 * motor + .67 * bearing + .88 * wind + .78 * friction + slide + impact + sled + a->step_path*seat + .5*winding_hit;
    /* A change in pivot torque loads the frame on acceleration and
     * braking. Uniform travel carries only weak bearing noise. */
    if (c->kind==PS_HDD) {
        /* The reaction rotates with the arm. Project onto three
         * estimated signed modal directions and differentiate each
         * force, including rotation of its axis during the stroke. */
        const double sn=ps_arm_sine(c,s->radius);
        const double cs=sqrt(1-sn*sn);
        const double path[]={.73*cs-.69*sn, .74*cs+.65*sn, .82*cs+.50*sn};
        for (int i=0;i<3;i++) {
            ps_audio_mode *m=&a->carriage[i];
            const double force=a->pivot_load*path[i];
            const double x=m->re*m->x-m->im*m->y+m->gain*(force-a->pivot_force[i]);
            a->pivot_force[i]=force;
            m->y=m->im*m->x+m->re*m->y;
            m->x=x;
            if (fabs(x)+fabs(m->y)<1e-22) m->x=m->y=0;
            output+=x;
        }
    }
    const double transfer=c->kind==PS_HDD ? a->pivot_path :
        (c->kind==PS_ZIP || c->kind==PS_MO ? .030 : .061)*a->step_path;
    if (travel!=a->deck.travel || rock!=a->deck.rock)
        project_deck(a,c,travel,bow,rock);
    const double head_force=running*transfer*lever*b->seek*ac_coil+sled;
    const double air_force=wind+friction;
    for (unsigned i=0;i<a->count;++i) {
        const double spindle=a->deck.spindle[i], head=a->deck.head[i], disk=a->deck.disk[i];
        const double tonal=spindle*motor+head*head_force;
        const double diffuse=spindle*bearing+disk*air_force+head*slide;
        const double impulse=spindle*race+a->deck.winding[i]*winding_hit+
            head*impact+a->deck.anchor[i]*frame_force+disk*flex_force;
        const double inv_mass=a->deck.inverse_mass[i];
        const double re=a->deck.re[i], im=a->deck.im[i];
        const double x=re*a->deck.x[i]-im*a->deck.y[i]+inv_mass*impulse+
            inv_mass*(a->deck.harmonic[i]*tonal)+inv_mass*(a->deck.diffuse[i]*diffuse);
        const double y=im*a->deck.x[i]+re*a->deck.y[i];
        const int quiet=fabs(x)+fabs(y)<1e-22;
        a->deck.x[i]=quiet ? 0 : x;
        a->deck.y[i]=quiet ? 0 : y;
    }
    for (unsigned i=0;i<a->count;++i)
        output+=a->deck.gain[i]*a->deck.x[i];

    if (c->motor_exposure>0) {
        /* Exterior air path. The original ST-506 alternates two coils
         * under Hall control. Approximate the force spectrum with a
         * band-limited series at twice electrical frequency. */
        const double e=c->motor_exposure;
        const double hall=2*pole;
        const double reaction_tone = (v && v->index_recal) ?
            moving*(.0028*current+.0008*drive) *
            (order(phase,frequency,hall)+.50*order(phase,frequency,2*hall)
             +.30*order(phase,frequency,3*hall)+.18*order(phase,frequency,5*hall)) :
            .55*mag;
        const double wake=noise(key^UINT32_C(0xb163c2a9));
        /* Resolve wake correlation by rim travel on the ST-225.
         * The estimated 0.56 mm length is referred to platter radius.
         * Its rolling roughness reaches the cover through the seat
         * below, so omit the generic direct bearing noise here. */
        const double flow=filter(&a->air_path,wake,a->seat_k ? rim_mm/(rim_mm+.56) : a->k_hiss);
        const double high=flow-filter(&a->air_low,flow,a->k_rumble);
        const double pressure=(v && v->index_recal && !s->target_rpm) ? moving : 0;
        const double pad=filter(&a->brake_pressure,pressure,a->inv_rate/(.008+a->inv_rate));
        /* Sliding power falls as the hub slows. The pad follows both
         * once-per-turn runout and finer circumferential roughness. */
        const double brake_rub=pad*speed*(.010*high+.018*a->air_low+
            .007*order(phase,frequency,9)+.005*order(phase,frequency,23));
        const double exposed_contact=a->bearing_model.transmitted ?
            .0038*a->bearing_model.direct : .005*bearing_n;
        const double turbulence=(wind_gain*high*.013*speed*speed+brake_rub)*
            (1+.16*shaft+.11*twice)+(a->seat_k ? 0 : speed*exposed_contact);
        const double click=.15*winding_hit+a->step_path*(.041*transmitted+.021*delta_coil*running)+.11*(pressure-pad)*a->inv_rate/.008;
        const double metal=.35*slide;
        double direct=reaction_tone+turbulence+metal+click;
        for (int i=0;i<3;++i) {
            ps_audio_mode *m=&a->exposed[i];
            const double x=m->re*m->x-m->im*m->y
                +m->harmonic*reaction_tone+m->diffuse*(turbulence+metal)+click;
            m->y=m->im*m->x+m->re*m->y;
            m->x=x;
            if (fabs(x)+fabs(m->y)<1e-22) m->x=m->y=0;
            direct+=x*(i==0 ? .62 : i==1 ? -.56 : .41);
        }
        output+=e*direct;
    }

    if (a->seat_k) {
        /* The motor already computes imbalance * (rpm/rated)^2 times
         * shaft projection. The support also reacts to bearing faults.
         * No independent oscillator or constant 1x order is needed. */
        for (unsigned i=0;i<4;i++) {
            const double k=a->mount[i].k;
            const double v0=a->mount[i].v;
            const double vm=(v0+k*(s->vibration-a->mount[i].x))*a->mount[i].scale;
            a->mount[i].x+=2*k*vm;
            a->mount[i].v=2*vm-v0;
            if (fabs(vm)+fabs(a->mount[i].x)<1e-22)
                a->mount[i].x=a->mount[i].v=0;
            output+=a->mount[i].gain*vm;
        }
    }
    if (c->balls) {
        double force=s->bearing_force;
        if (a->seat_k) {
            /* The rolling model resolves individual surface features.
             * Other loaded contacts still roll between those pulses.
             * Use their estimated RMS load for distributed roughness,
             * then transmit both forces through the same compliant seat. */
            const double power=filter(&a->contact_power,force*force,a->contact_k);
            const double h=a->outer_h;
            const double vm=(a->outer_v+h*(a->outer_force-a->outer_x))*a->outer_scale;
            a->outer_x+=2*h*vm;
            a->outer_v=2*vm-a->outer_v;
            if (fabs(a->outer_x)+fabs(a->outer_v)<1e-22) a->outer_x=a->outer_v=0;
            force+=1.17*a->outer_x-a->outer_force;
            force+=sqrt(power)*(.21+.38*wear)*a->bearing_model.roughness;
            force=filter(&a->seat_force,force,a->seat_k);
        }
        const double delta=(force-a->force_last)*a->rate/48000;
        a->force_last=force;
        for (unsigned i=0;i<a->support_count;i++) {
            ps_audio_mode *m=&a->support[i];
            const double x=m->re*m->x-m->im*m->y+m->harmonic*(.15*force+delta);
            m->y=m->im*m->x+m->re*m->y;
            m->x=x;
            if (fabs(x)+fabs(m->y)<1e-22) m->x=m->y=0;
            output+=.45*m->gain*x;
        }
    } else output += ps_bearing_tick(&a->bearing_model,c,s);
    output+=rolling_sound;
    output+=loader_sound;
    if (!a->bay.scale) output+=rail;
    /* Band-limit body radiation, reject subsonic shaft displacement and
     * leave headroom for the mixer. Keep normal operating levels linear. */
    if (a->bay.scale) {
        /* Signed impulse from the actuator plus dynamic shaft loading.
         * Scale continuous force by dt. */
        if (!floppy) {
            const double speed_now=s->velocity*a->inv_velocity;
            normal_kick=mount_kick=.35*(speed_now-a->mount_speed);
            a->mount_speed=speed_now;
        }
        /* The panel sees the net reaction. The local supports see
         * different moments. Do not modulate spindle force or an
         * already ringing mode as the carriage passes a node. */
        const double shaft_kick=a->inv_rate*(65*rotation+4*mount_torque)+loader_kick;
        const double bracket=1+rock-.65*bend;
        const double cage=1-.62*rock+.36*bend;
        const double panel=panel_tick(a,normal_kick+shaft_kick);
        const double bracket_load=normal_kick+a->shoe*guide_release;
        double structure=panel+support_tick(&a->bracket,bracket*bracket_load+shaft_kick);
        /* Pickup guide and screw bosses excite the tray frame directly.
         * The parallel air path still traverses the cover filter. */
        structure+=rail*(.35+c->mounting);
        if (a->cage.gain) structure+=support_tick(&a->cage,cage*mount_kick+shaft_kick);
        if (a->upper[0].gain) {
            const double local=bracket*guide_release+.35*delta_coil+.55*radial+guide_force;
            structure+=support_tick(&a->upper[0],local);
            structure+=support_tick(&a->upper[1],local);
            structure+=support_tick(&a->upper[2],local*cage);
            structure+=support_tick(&a->upper[3],local*bracket);
        }
        if (a->guide_mount[0].gain) {
            const double moment=support_tick(&a->guide_base,bracket*guide_release);
            structure+=support_tick(&a->guide_mount[0],moment);
            structure+=support_tick(&a->guide_mount[1],moment);
        }
        /* Air escapes directly through apertures and through the cover. */
        const double covered=filter(&a->cover,output,a->cover_k);
        const double vents=a->leakage*(.22*output+.78*covered);
        /* Signed projection onto the base, before airborne leakage, room
         * radiation or the audio output limiter. */
        /* Send the support velocity to the feet, not the acoustic
         * pressure derivative at the listening position. */
        const double base=a->bay.velocity*a->bay.scale*a->inv_rate*PS_TAU*82;
        a->mount_load=(float)(base+.42*(structure-panel));
        output=structure+vents;
        if (a->room) output=ps_room_tick(a->room,output,vents);
    }
    output = filter(&a->body, output, a->k_body);
    output = ps_radiate(&a->radiation_lp,a->radiation_k,output);
    if (fabs(output) > .75) {
        const double excess = fabs(output) - .75;
        output = copysign(.75 + excess / (1 + 4 * excess), output);
    }
    if (a->silent_frames && (fabs(output)>1e-12 || fabsf(a->mount_load)>1e-12f))
        a->silent_frames=0;
    return (float) output;
}
