/* SPDX-License-Identifier: GPL-2.0-or-later
 * Air paths radiating from a drive bay. Independent linear copies of
 * the room superpose in the 86Box mixer. Only the image paths depend
 * on bay height. No feedback into the drive or guest timing.
 */
#include "ps_internal.h"
#include <stdlib.h>
#include <string.h>

enum { AXES=4, WALLS=6, LATE=8 };
typedef struct {
    unsigned length, pos;
    double feed, pole, last;
    float *buffer;
} path;

struct ps_room {
    size_t capacity;
    path box[AXES], late[LATE], early;
    unsigned tap[WALLS];
    double reflection[WALLS], fraction[WALLS];
    double air_lp, air_hp, room_hp, wall_lp;
    double k_shell, k_wall, k_high, k_room, vent_gain, late_gain;
    float samples[];
};

/* Round trip lengths in metres, mean amplitudes falling 60 dB in
 * 'low' seconds near DC and 'high' seconds at 4 kHz. A one-pole loss
 * filter follows the delay. Solve its pole from the desired ratio
 * |H(w)|^2/|H(0)|^2 = (1-p)^2 / ((1-p)^2 + 2p(1-cos(w))).
 * An orthonormal scattering matrix and all DC gains < 1 bound the loop. */
static void delay_init(path *p, double rate, double metres, double low, double high)
{
    p->length=(unsigned)lround(rate*metres/343.);
    const double t=p->length/rate;
    const double dc=exp(-6.907755279*t/low);
    const double ratio=expm1(13.815510558*t*(1/high-1/low));
    const double h=1-cos(PS_TAU*4000/rate);
    p->pole=ratio/(ratio+h+sqrt(h*(h+2*ratio)));
    p->feed=dc*(1-p->pole);
}

/* Mean square of the diffuse tail for a unit impulse. The normalized
 * readout cancels the number of input lines, but every recirculation
 * contributes energy. Use the low-frequency bound on each return. */
static double diffuse_energy(const path *lines,unsigned count)
{
    double sum=0;
    for(unsigned i=0;i<count;i++) {
        const double g=lines[i].feed/(1-lines[i].pole);
        sum+=1/(1-g*g);
    }
    return sum/count;
}

static inline double clean(double x)
{
    return fabs(x)<1e-20 ? 0 : x;
}

static inline void advance(path *p, double v)
{
    p->buffer[p->pos]=(float)clean(v);
    if (++p->pos==p->length) p->pos=0;
}

/* Source and microphone project onto different combinations of paths.
 * Each line gets the same impulse. The normalized output keeps the
 * first-pass energy scale independent of the number of paths. */
static inline double scatter(path *lines, unsigned n, double input)
{
    double v[LATE], sum=0;
    const double norm=n==AXES ? .5 : .3535533905932738;
    for (unsigned i=0;i<n;++i) {
        path *p=&lines[i];
        const double s=p->buffer[p->pos];
        sum+=(i&2) ? -s : s;
        v[i]=p->last=clean(p->feed*s+p->pole*p->last);
    }
    for (unsigned span=1;span<n;span*=2)
        for (unsigned j=0;j<n;j+=span*2)
            for (unsigned i=j;i<j+span;++i) {
                const double a=v[i], b=v[i+span];
                v[i]=a+b;
                v[i+span]=a-b;
            }
    for (unsigned i=0;i<n;++i)
        advance(&lines[i],norm*v[i]+((i&1) ? -input : input));
    return norm*sum;
}

static int room_setup(ps_audio *a, const ps_config *c, unsigned enclosure,
                      double height, int on_desk)
{
    /* Effective free spans of the cavity, seconds to -60 dB, and
     * transmission through openings. Estimates for populated cases. */
    static const struct { double width, depth, height, low, high, vents; } box[] = {
        { .386,.343,.142,.030,.013,.32 },
        { .412,.371,.159,.033,.014,.29 },
        { .181,.414,.462,.040,.017,.34 },
        { .188,.396,.408,.014,.008,.16 }
    };
    if (!enclosure) { free(a->room); a->room=NULL; return 1; }
    if (enclosure>sizeof(box)/sizeof(*box)) return 0;
    const unsigned k=enclosure-1;
    const double rate=c->sample_rate;
    /* Listening position in a small furnished room, lengths in m.
     * Six first-order image paths: desk, rear, left, ceiling, right,
     * front. Subtract direct time so the dry path adds no latency. */
    const double z=height+(k>=2 && !on_desk ? .18 : 0);
    const double x=.18, y=.68, mic=.39, dz=mic-z;
    const double direct=sqrt(x*x+y*y+dz*dz);
    const double images[WALLS][3]={
        {x,y,mic+z}, {x,y+2*.58,dz}, {x+2*.81,y,dz},
        {x,y,2*1.78-mic-z}, {2*2.39-x,y,dz}, {x,2*3.47-y,dz}
    };
    const double surface[WALLS]={.46,.65,.53,.47,.42,.52};
    /* Diffuse paths in the same 3.2 x 4.05 x 2.5 m room. The lengths
     * approximate scattered returns over several mean free paths.
     * They are not synchronized to the spindle or STEP rate. */
    static const double paths[LATE]={4.13,5.21,6.32,7.79,8.48,9.43,10.67,12.17};
    const double w=box[k].width, d=box[k].depth, h=box[k].height;
    const double spans[AXES]={w,d,h,sqrt(w*w+d*d+h*h)};
    struct ps_room init={0};
    for (unsigned i=0;i<WALLS;i++) {
        const double *s=images[i];
        const double dist=sqrt(s[0]*s[0]+s[1]*s[1]+s[2]*s[2]);
        const double offset=rate*(dist-direct)/343.;
        init.tap[i]=(unsigned)offset;
        init.fraction[i]=offset-init.tap[i];
        init.reflection[i]=surface[i]*direct/dist;
        if (init.early.length<init.tap[i]+2) init.early.length=init.tap[i]+2;
    }
    size_t count=init.early.length;
    for (unsigned i=0;i<AXES;i++) {
        delay_init(&init.box[i],rate,2*spans[i],box[k].low,box[k].high);
        count+=init.box[i].length;
    }
    for (unsigned i=0;i<LATE;i++) {
        delay_init(&init.late[i],rate,paths[i],.54,.345);
        count+=init.late[i].length;
    }
    /* Allocate only on selection. A reset on the same drive reuses
     * the storage. The rate is fixed for the drive's entire lifetime. */
    struct ps_room *r=a->room;
    if (!r || r->capacity<count) {
        r=realloc(r,sizeof(*r)+count*sizeof(float));
        if (!r) return 0;
        a->room=r;
        init.capacity=count;
    } else init.capacity=r->capacity;
    *r=init;
    memset(r->samples,0,count*sizeof(float));
    float *next=r->samples;
    r->early.buffer=next;
    next+=r->early.length;
    for (unsigned i=0;i<AXES;i++) {
        r->box[i].buffer=next;
        next+=r->box[i].length;
    }
    for (unsigned i=0;i<LATE;i++) {
        r->late[i].buffer=next;
        next+=r->late[i].length;
    }
    r->vent_gain=box[k].vents/sqrt(diffuse_energy(r->box,AXES));
    /* Diffuse/direct energy ~ (distance / critical distance)^2.
     * Front-facing source next to a reflecting surface, Q estimated
     * as 4. Deduct the first-order images already in the wet signal. */
    const double rc=.057*sqrt(4*3.2*4.05*2.5/.54);
    double early_energy=0;
    for(unsigned i=0;i<WALLS;i++)
        early_energy+=r->reflection[i]*r->reflection[i];
    const double budget=fmax(0,direct*direct/(rc*rc)-early_energy);
    r->late_gain=sqrt(budget/((1+.35*.35*early_energy)*diffuse_energy(r->late,LATE)));
    r->k_shell=-expm1(-PS_TAU*5600/rate);
    r->k_wall=-expm1(-PS_TAU*5900/rate);
    r->k_high=-expm1(-PS_TAU*310/rate);
    r->k_room=-expm1(-PS_TAU*285/rate);
    return 1;
}

int ps_room_setup(ps_audio *a, const ps_config *c, unsigned enclosure)
{
    const double height=c->kind==PS_FLOPPY_35 ? .115 :
                        c->kind==PS_FLOPPY_525 ? .079 : c->kind>=PS_CD ? .135 : .050;
    return room_setup(a,c,enclosure,height,0);
}

static inline double lowpass(double *state, double sample, double k)
{
    return *state=clean(*state+k*(sample-*state));
}

static inline double room_response(struct ps_room *r, double source)
{
    const double band=source-lowpass(&r->room_hp,source,r->k_room);
    const double wall=lowpass(&r->wall_lp,band,r->k_wall);
    path *p=&r->early;
    double early=0;
    for (unsigned i=0;i<WALLS;++i) {
        unsigned n=p->pos+p->length-r->tap[i];
        if (n>=p->length) n-=p->length;
        const double a=p->buffer[n], b=p->buffer[n ? n-1 : p->length-1];
        early+=r->reflection[i]*(a+(b-a)*r->fraction[i]);
    }
    advance(p,wall);
    const double late=scatter(r->late,LATE,wall+.35*early);
    /* Fixed headroom for the added paths. No automatic gain pumping
     * as the spindle, individual strokes and their tails overlap. */
    return .84*(source+early+r->late_gain*late);
}

double ps_room_tick(struct ps_room *r, double direct, double vents)
{
    /* The air inside the shell is driven mostly by local radiation.
     * The radiating cover drives the room, not another copy of the
     * cavity at the strong low panel resonance. */
    const double air=vents-lowpass(&r->air_hp,vents,r->k_high);
    const double cavity=scatter(r->box,AXES,lowpass(&r->air_lp,air,r->k_shell));
    const double source=direct+r->vent_gain*cavity;
    return room_response(r,source);
}

/* A reduced model of the loaded desktop, foot and lower case seam.
 * Mass-normalized modes: dx/dt=w*v, dv/dt=w*(b*(u-F)-x-v/Q).
 * Relative joint displacement q=sum(b*x) uses the same projection as
 * the reaction, so contact work is F*dq. Input and displacement are
 * normalized, not calibrated newtons or metres. */
enum { MODES=4, SLIDERS=3 };
typedef struct {
    double x,v,h,scale,b,response,radiation;
} surface_mode;
struct ps_surface {
    struct ps_room *room;
    struct ps_room *speaker;
    double grille, grille_k, basket, basket_k;
    double direct_gain, cavity_gain, basket_gain;
    double radiation_lp, radiation_k;
    unsigned speaker_tail, surface_tail, rate;
    surface_mode m[MODES];
    double limit[SLIDERS], spring[SLIDERS];
    double gap, compliance, coupling;
};

ps_surface *ps_surface_create(uint32_t rate,const char *name)
{
    unsigned k=ps_surface_index(name);
    if (!k || rate<22050 || rate>192000) return NULL;
    ps_surface *s=calloc(1,sizeof(*s));
    if (!s) return NULL;
    ps_audio a={0};
    ps_config c={.sample_rate=rate};
    if (!room_setup(&a,&c,k,.018,1)) { free(s); return NULL; }
    s->room=a.room;
    a.room=NULL;
    if (!room_setup(&a,&c,k,.065,0)) { ps_surface_destroy(s); return NULL; }
    s->speaker=a.room;
    s->rate=rate;
    s->radiation_k=ps_radiation_k(rate);
    ps_surface_speaker_mount(s,NULL);
    s->basket_k=-expm1(-PS_TAU*780/rate);
    /* Estimated modal frequencies in Hz, joint preload scale, free
     * clearance, transmission, loss multiplier. Same desk, different
     * mass loading and cover stiffness. */
    static const struct { double hz[MODES], preload,gap,transfer,loss; } model[]={
        {{111,287,551,1510},1,.229,1,1},
        {{151,309,606,1670},1.2,.115,.92,1.14},
        {{147,343,492,1310},.8,.094,1.07,.91},
        {{136,298,632,1780},1.6,.174,.54,1.9}
    };
    --k;
    static const double Q[]={6.4,8.5,10,7.5};
    static const double b[]={.71,.51,.37,.22};
    static const double rad[]={.365,-.19,.25,.21};
    for (unsigned i=0;i<MODES;i++) {
        surface_mode *m=s->m+i;
        m->h=tan(.5*PS_TAU*model[k].hz[i]/rate);
        m->scale=1/(1+m->h*(m->h+model[k].loss/Q[i]));
        m->b=b[i];
        m->response=m->h*m->scale*b[i];
        m->radiation=rad[i];
        s->compliance+=2*m->h*m->b*m->response;
    }
    s->gap=model[k].gap;
    s->coupling=model[k].transfer;
    s->limit[0]=.003*model[k].preload;
    s->limit[1]=.017*model[k].preload;
    s->limit[2]=.048*model[k].preload;
    return s;
}

void ps_surface_destroy(ps_surface *s)
{
    if (s) { free(s->room); free(s->speaker); free(s); }
}

/* The delay-line pointers refer into the trailing samples allocation.
 * Copy both room history and its current write heads without sharing
 * any storage with the original acoustic system. */
static struct ps_room *room_clone(const struct ps_room *r)
{
    if (!r) return NULL;
    size_t bytes=sizeof(*r)+r->capacity*sizeof(float);
    struct ps_room *copy=malloc(bytes);
    if (!copy) return NULL;
    memcpy(copy,r,bytes);
    copy->early.buffer=copy->samples+(r->early.buffer-r->samples);
    for (unsigned i=0;i<AXES;i++)
        copy->box[i].buffer=copy->samples+(r->box[i].buffer-r->samples);
    for (unsigned i=0;i<LATE;i++)
        copy->late[i].buffer=copy->samples+(r->late[i].buffer-r->samples);
    return copy;
}

int ps_audio_copy_paths(ps_audio *dst,const ps_audio *src)
{
    dst->room=room_clone(src->room);
    if (src->room && !dst->room) return 0;
    if (src->surface) {
        const ps_surface *s=src->surface;
        dst->surface=malloc(sizeof(*s));
        if (!dst->surface) return 0;
        *dst->surface=*s;
        dst->surface->room=room_clone(s->room);
        dst->surface->speaker=room_clone(s->speaker);
        if (!dst->surface->room || !dst->surface->speaker) return 0;
    }
    return 1;
}

void ps_surface_speaker_mount(ps_surface *s,const char *profile)
{
    if (!s) return;
    /* Relative acoustic projections. An open cone radiates backwards in
     * opposite phase. A closed piezo has little basket reaction and the
     * onboard sounder radiates mainly into the enclosure. The underside
     * couples more strongly to the desk than a vertical front baffle. */
    static const struct {
        const char *name;
        double direct, cavity, basket, grille_hz;
    } mounts[]={
        {"front-piezo",  1.00,-.05,-.012,7100},
        {"front-cone",   1.00,-1.0,-.120,5200},
        {"bottom-cone",   .78,-1.0,-.290,3100},
        {"board-piezo",   .36, 1.0,-.008,4100},
        {NULL,           1.00,-1.0,-.160,3950}
    };
    unsigned i=0;
    while (mounts[i].name && (!profile || strcmp(mounts[i].name,profile)))
        ++i;
    s->direct_gain=mounts[i].direct;
    s->cavity_gain=mounts[i].cavity;
    s->basket_gain=mounts[i].basket;
    s->grille_k=-expm1(-PS_TAU*mounts[i].grille_hz/s->rate);
}

void ps_surface_speaker(ps_surface *s,float *mix,float *load,
                        const int32_t *stereo,uint32_t frames)
{
    if (!s) return;
    for (uint32_t i=0;i<frames;i++) {
        const double p=stereo ? (stereo[2*i]+(double)stereo[2*i+1])/65536. : 0;
        if (p) s->speaker_tail=2*s->rate;
        else if (!s->speaker_tail) continue;
        else --s->speaker_tail;
        /* PIT integration and transducer filtering happened in 86Box. */
        double front=s->direct_gain*(.22*p+.78*lowpass(&s->grille,p,s->grille_k));
        double reaction=s->basket_gain*lowpass(&s->basket,p,s->basket_k);
        double sound=ps_room_tick(s->speaker,front,s->cavity_gain*p);
        if (mix) mix[i]+=(float)sound;
        if (load) load[i]+=(float)reaction;
    }
}

static double surface_tick(ps_surface *s,double drive)
{
    double mid[MODES], q=0, free_dx=0;
    for (unsigned i=0;i<MODES;i++) {
        surface_mode *m=s->m+i;
        mid[i]=(m->v-m->h*m->x)*m->scale+m->response*drive*s->coupling;
        q+=m->b*m->x;
        free_dx+=2*m->h*m->b*mid[i];
    }
    /* Parallel Jenkins elements (discrete Iwan distribution). Each
     * stores its own elastic travel until slip. A one-sided stop can
     * close on the positive excursion only. Integrate the force over
     * the displacement within each sample, splitting at each crossing.
     * This makes the work of the stop exactly the change of spring
     * energy, while each slipping slider dissipates its yield force
     * times its sliding distance. Solve dx + compliance*F(dx) = free_dx. */
    static const double stiffness[SLIDERS]={.32,.21,.11};
    double dx=free_dx,force=0;
    for (unsigned step=0;step<5;step++) {
        const double a=q-s->gap, b=a+dx;
        double slope=0;
        force=0;
        if (a>=0 && b>=0) {
            force=2.75*(a+b);
            slope=2.75;
        } else if (a>0 || b>0) {
            const double fraction=a/dx;
            force=2.75*(b>0 ? b*b : -a*a)/dx;
            slope=2.75*(b>0 ? 1-fraction*fraction : fraction*fraction);
        }
        for (unsigned j=0;j<SLIDERS;j++) {
            const double e=s->spring[j], k=stiffness[j];
            if (fabs(e+dx)<=s->limit[j]) {
                force+=k*(e+.5*dx);
                slope+=.5*k;
            } else {
                const double stop=copysign(s->limit[j],dx), f=(stop-e)/dx;
                force+=k*(stop-.5*f*(stop-e));
                slope+=.5*k*f*f;
            }
        }
        double err=dx+s->compliance*force-free_dx;
        if (fabs(err)<1e-16) break;
        dx-=err/(1+s->compliance*slope);
    }
    for (unsigned j=0;j<SLIDERS;j++)
        s->spring[j]=ps_clip(s->spring[j]+dx,-s->limit[j],s->limit[j]);
    double out=0;
    for (unsigned i=0;i<MODES;i++) {
        surface_mode *m=s->m+i;
        double v=mid[i]-m->response*force;
        m->x+=2*m->h*v;
        m->v=clean(2*v-m->v);
        out+=m->radiation*v;
    }
    /* The desk radiates from below the case. Its radiation reaches the
     * room once, without traversing the drive bay or the case vents. */
    /* The desk radiates directly. Its own room has no vent input. */
    return ps_radiate(&s->radiation_lp,s->radiation_k,room_response(s->room,clean(out)));
}
void ps_surface_add(ps_surface *s,float *mix,const float *load,uint32_t frames)
{
    if (!s) return;
    for (uint32_t i=0;i<frames;i++) {
        /* A quiet desk has no independent source of excitation. Let the
         * room and supports decay before skipping the contact solver. */
        const float drive=load ? load[i] : 0;
        if (!drive && !s->surface_tail) continue;
        const float y=(float)surface_tick(s,drive);
        if (drive || fabsf(y)>1e-12f) s->surface_tail=2*s->rate;
        else --s->surface_tail;
        if (mix) mix[i]+=y;
    }
}
