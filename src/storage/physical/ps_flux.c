/* SPDX-License-Identifier: GPL-2.0-or-later
 * Windowed longitudinal recording. Quantize boundary positions and
 * the signed difference of the two neighboring magnetic domains. Outside
 * a pulse the field remains in the previous domain. No encoded bit array is
 * retained and no image data participate in readback.
 *
 * ST-225 OEM rev F sections 7.1.1-7.1.4 (bipolar drive and precompensation)
 * https://retrocmp.de/hdd/seagate/Seagate_ST225_OEM-Manual_Oct85_OCR.pdf#page=37
 * EP0455749B1, longitudinal readback, pulse crowding and peak detection
 * https://patents.google.com/patent/EP0455749B1/en
 *
 * Head current, coercive thresholds, noise, remanence, equivalent voltage
 * and the reduced spatial kernel below are representative parameters.
 * They are not measurements of a named head or a transistor simulation.
 */
#include "ps_flux.h"
#include "ps_separator.h"
#include <math.h>
#include <string.h>

#define Q16 65536.
#define MAX_COUNT 65535u
#define WITHIN(x,a,b) ((x)>=(a)&&(x)<=(b))

static inline double clip(double x,double lo,double hi)
{
    return x<lo ? lo : x>hi ? hi : x;
}

/* Coordinate-based random fields. Margins do not depend on host packet
 * boundaries, execution order, drive selection or frame rate. */
static inline double grain(uint32_t x)
{
    x^=x>>16; x*=UINT32_C(0x7feb352d); x^=x>>15;
    x*=UINT32_C(0x846ca68b); x^=x>>16;
    return (x+.5)*(1./2147483648.)-1;
}

void ps_flux_defaults(ps_flux_config *c)
{
    if(!c)return;
    memset(c,0,sizeof *c);
    c->clock_hz=1e7; c->nominal_rpm=c->rpm=3600; c->radius_mm=44;
    c->write_ma=35; c->rise_ns=14; c->coercive_ma=11; c->pw50_um=2.2;
    c->noise=.012; c->minimum_gap=2;
}
static int valid(const ps_flux_config *c)
{
    return c && c->fidelity<=1 && WITHIN(c->clock_hz,1e5,2e9) &&
           WITHIN(c->nominal_rpm,60,20000) && WITHIN(c->rpm,0,2*c->nominal_rpm) &&
           WITHIN(c->radius_mm,1,200) && WITHIN(c->write_ma,0,500) &&
           WITHIN(c->rise_ns,.01,5000) && WITHIN(c->coercive_ma,.01,500) &&
           WITHIN(c->precomp_ns,0,.4e9/c->clock_hz) && WITHIN(c->pw50_um,.001,80) &&
           WITHIN(c->spacing_um,0,100) && WITHIN(c->offtrack,-16,16) &&
           WITHIN(c->wear,0,1) && WITHIN(c->age_years,0,10000) &&
           WITHIN(c->noise,0,2) && WITHIN(c->defect_center,-65536,65536) &&
           WITHIN(c->defect_width,0,131072) && WITHIN(c->defect_depth,0,1) &&
           c->minimum_gap<=10;
}

static double pitch_um(const ps_flux_config *c)
{
    return (6.283185307179586*1000./60)*c->radius_mm*c->nominal_rpm/c->clock_hz;
}

static unsigned next_edge(const uint8_t *cells,unsigned count,unsigned i)
{
    while(i<count && !cells[i])++i;
    return i;
}

/* Collect the next sixteen WRITE DATA cells at once on x86-64.
 * The bit mask consumes only nonzero cells and preserves their order. */
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && !defined(PS_FLUX_SCALAR)
#include <emmintrin.h>
typedef struct {unsigned offset,mask;} EdgeScan;
static inline unsigned scan_edge(EdgeScan *s,const uint8_t *cells,unsigned count)
{
    while(!s->mask){
        if(count-s->offset<16){
            unsigned i=next_edge(cells,count,s->offset);
            s->offset=i+(i<count);
            return i;
        }
        __m128i block=_mm_loadu_si128((const __m128i *)(cells+s->offset));
        s->mask=(unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(block,_mm_setzero_si128()))^65535u;
        s->offset+=16;
    }
    unsigned i=s->offset-16+(unsigned)__builtin_ctz(s->mask);
    s->mask&=s->mask-1;
    return i;
}
#else
typedef struct {unsigned offset;} EdgeScan;
static inline unsigned scan_edge(EdgeScan *s,const uint8_t *cells,unsigned count)
{
    unsigned i=next_edge(cells,count,s->offset);
    s->offset=i+(i<count);
    return i;
}
#endif

/* ST-225 table 3. Bring close pairs toward one another before the
 * opposing tails of the read pulses push their apparent peaks apart. */
static double arrival(const ps_flux_config *c,const uint8_t *cells,unsigned count,unsigned i)
{
    if(!c->precomp_ns)return i<count?i+.5:count;
    return ps_separator_arrival(cells,count,i,c->minimum_gap,c->precomp_ns*1e-9*c->clock_hz);
}

static int window(double start,double increment,uint32_t samples)
{
    return samples<=1048576 && WITHIN(start,0,Q16) && WITHIN(increment,1e-8,Q16) &&
        (!samples || start+increment*(samples-1)<=Q16);
}

int ps_flux_current(const ps_flux_config *c,const uint8_t *cells,uint32_t count,
                    double start,double increment,float *ma,uint32_t samples)
{
    if(!valid(c)||!cells||!count||count>MAX_COUNT||!ma||!window(start,increment,samples))return 0;
    const double tau=c->rise_ns*1e-9*c->clock_hz;
    unsigned i=next_edge(cells,count,0);
    double next=arrival(c,cells,count,i),last=0,target=-c->write_ma,state=target;
    for(unsigned j=0;j<samples;j++){
        double t=start+j*increment;
        while(i<count&&next<=t){
            state=target+(state-target)*exp((last-next)/tau);
            last=next;target=-target;
            i=next_edge(cells,count,i+1);next=arrival(c,cells,count,i);
        }
        ma[j]=(float)(target+(state-target)*exp((last-t)/tau));
    }
    return 1;
}

int ps_flux_write(const ps_flux_config *c,const uint8_t *cells,uint32_t count,
                  ps_flux_transition *out,uint32_t capacity,ps_flux_stats *stats)
{
    if(!valid(c)||!cells||!count||count>MAX_COUNT||!out||!stats)return 0;
    memset(stats,0,sizeof *stats);
    const double speed=c->rpm/c->nominal_rpm;
    const double tau=c->rise_ns*1e-9*c->clock_hz;
    const double pitch=pitch_um(c);
    const double full=c->write_ma;
    const double head=c->pw50_um/pitch;
    const double threshold=c->coercive_ma*(1+1.5*c->spacing_um/c->pw50_um);
    const int settled=full>1.5*threshold;
    const double delay0=settled ? tau*log(2*full/(full-threshold)) : 0;
    const double inv_over=settled ? 1/(full-threshold) : 0;
    EdgeScan scan={0};
    unsigned i=scan_edge(&scan,cells,count);
    double t=arrival(c,cells,count,i),state=-full,target=full;
    double sum=full*full*t, rem=-1, prev_x=-1;
    stats->peak_ma=full;
    while(i<count){
        unsigned next=scan_edge(&scan,cells,count);
        double end=arrival(c,cells,count,next),dt=end-t;
        /* Exact evolution of the head's RL equivalent over one run.
         * Integral of i^2 drives the winding load estimate. */
        const double ratio=dt/tau;
        /* After twelve time constants the remaining error from a full
         * reversal is below one Q15 unit of the normalized signal. */
        double decay=ratio>12 ? 0 : exp(-ratio);
        const double delta=state-target;
        const double final=target+delta*decay;
        sum+=target*target*dt+tau*(1-decay)*delta*(2*target+.5*delta*(1+decay));
        uint32_t key=c->seed+i*UINT32_C(0x9e3779b9);
        const double grain_field=grain(key);
        /* Coercivity varies with the material. Clearance increases the
         * required coil drive. Saturation is gradual above coercivity.
         * A sub-threshold reversal leaves the preceding domain in place. */
        const double hc=threshold*(1+(.055+.22*c->wear)*grain_field);
        const double direction=target>0?1:-1;
        double over=direction*final-hc;
        if(speed>0 && over>0 && direction*state<hc){
            double delay;
            double u=(hc-threshold)*inv_over;
            /* Expand -log(1-u) about the settled edge. Use only where
             * the neglected term is below one spatial quantum. */
            if(settled && direction*state==-full && fabs(u)<.0625 && tau<1)
                delay=delay0+tau*u*(1+u*(.5+u*(1./3+u*.25)));
            else delay=tau*log((full-direction*state)/(full-hc));
            /* Position is evaluated when the head first switches the
             * medium. A distribution of grain switching fields spreads
             * the boundary by dH/(dI/dt) times local velocity. */
            double jitter=grain(key^UINT32_C(0x5624ad43))*(.006+.026*c->wear)*head;
            double x=(t+delay)*speed+jitter;
            double width=.10*head+speed*tau*(.18+.45*c->wear)*hc/(full-hc);
            if(x<0)x=0;
            if(x>=Q16||x-prev_x<1./Q16){
                ++stats->lost;
            }else{
                double fill=over/(over+.12*hc);
                double after=direction*fill;
                int q=(int)((after-rem)*16383.5+(after<rem?-.5:.5));
                if(q){
                    if(stats->transitions>=capacity)return 0;
                    ps_flux_transition *f=&out[stats->transitions++];
                    f->position_q16=(uint32_t)(x*Q16);
                    f->magnetization_q15=(int16_t)q;
                    f->width_q12=(uint16_t)clip(width*4096+.5,1,65535);
                    prev_x=x;rem=after;
                }else ++stats->lost;
            }
        }else ++stats->lost;
        state=final;target=-target;t=end;i=next;
    }
    stats->rms_ma=sqrt(clip(sum/count,0,full*full));
    return 1;
}


typedef struct {
    double width, strength, noise, age;
    const ps_flux_config *c;
} Reader;
typedef struct { double x, amplitude, h; } Pulse;

static Reader reader(const ps_flux_config *c)
{
    /* Inductive voltage scales with linear speed. Normalize the read
     * gain for the nominal radius. A wider head-medium separation
     * spreads each transition and shrinks its peak at equal pulse area.
     * Track overlap is the intersection of two equal read/write strips. */
    const double overlap=clip(1-fabs(c->offtrack),0,1);
    const double width=c->pw50_um+2*c->spacing_um;
    Reader r={.5*width/pitch_um(c),
              (c->rpm/c->nominal_rpm)*overlap*c->pw50_um/width,
              c->noise*(1+.5*c->wear),
              log1p(c->age_years)*(.006+.075*c->wear),c};
    return r;
}

static inline Pulse pulse(const Reader *r,const ps_flux_transition *f)
{
    const ps_flux_config *c=r->c;
    double x=f->position_q16/Q16;
    double strength=r->strength*f->magnetization_q15/32767.;
    double h=r->width+.5*f->width_q12/4096.;
    /* Log-time magnetic aftereffect, grain-to-grain variation and a
     * stationary patch of missing coating. None of these reroll on retry. */
    if(c->wear || r->age){
        double weak=.5+.5*grain(f->position_q16^c->seed^UINT32_C(0x59294651));
        strength*=clip(1-c->wear*.47*weak-r->age*(.3+1.6*weak*weak),0,1);
    }
    if(c->defect_width>0){
        double u=2*(x-c->defect_center)/c->defect_width;
        if(fabs(u)<1)strength*=1-c->defect_depth*(1-u*u)*(1-u*u);
    }
    Pulse p={x,strength*r->width/h,h};return p;
}

static inline double voltage(Pulse p,double x)
{
    double u=(x-p.x)/p.h;
    return p.amplitude/(1+u*u);
}

static inline double read_noise(const Reader *r,double x)
{
    /* One noise knot per half cell, independent of preview sample rate.
     * A pass changes only the electronic contribution. */
    if(!r->noise)return 0;
    x=2*clip(x,0,Q16);
    uint32_t i=(uint32_t)x;
    double t=x-i;
    i+=r->c->seed+UINT32_C(0xac58c431)*r->c->pass;
    return r->noise*2.12132034356*((1-t)*grain(i)+t*grain(i+1));
}

static int ordered(const ps_flux_transition *f,uint32_t n)
{
    if(n>MAX_COUNT || (!f&&n))return 0;
    for(uint32_t i=1;i<n;i++)if(f[i].position_q16<=f[i-1].position_q16)return 0;
    return 1;
}

int ps_flux_wave(const ps_flux_config *c,const ps_flux_transition *flux,
                 uint32_t n,double start,double increment,float *millivolts,uint32_t samples)
{
    if(!valid(c)||!ordered(flux,n)||!millivolts||!window(start,increment,samples))return 0;
    Reader r=reader(c);
    unsigned right=0;
    unsigned span=c->fidelity?7:2;
    for(unsigned j=0;j<samples;j++){
        double x=start+j*increment;
        while(right<n&&flux[right].position_q16/Q16<x)++right;
        double v=read_noise(&r,x);
        for(unsigned k=right>span?right-span:0;k<n&&k<right+span;k++)
            v+=voltage(pulse(&r,&flux[k]),x);
        millivolts[j]=(float)v;
    }
    return 1;
}

/* Drive peak detector. A transition is a candidate peak, not necessarily
 * detectable. Solve the displacement of the local extremum due to
 * opposite-polarity tails. Fast mode uses a single perturbation about
 * the isolated peak. Detailed mode refines it against the wider field. */
static double extremum(const Pulse *p,int first,int last)
{
    double x=p->x;
    if(fabs(p->amplitude)<.01)return x;
    for(int it=0;it<3;it++){
        double slope=0,curvature=0;
        for(int i=first;i<=last;i++){
            const double h=p[i].h,u=(x-p[i].x)/h,z=1/(1+u*u);
            const double weight=p[i].amplitude*z*z/h;
            slope+=weight*u;
            curvature+=weight*(4*z-3)/h;
        }
        if(curvature*p->amplitude<=0)break;
        double dx=clip(slope/curvature,-.5*p->h,.5*p->h);
        x-=dx;
        if(fabs(dx)<.00025)break;
    }
    return x;
}

/* Nearest-neighbor peak detector for real-time use. Normalize the
 * derivative by isolated-peak curvature. The two tails are sampled
 * at the pulse center. Keeping their slope term is what distinguishes
 * early and late shifts even in this approximation. */
static inline double fast_peak(Pulse a,Pulse p,Pulse b,double *v)
{
    double da=(p.x-a.x)/a.h,db=(p.x-b.x)/b.h;
    double za=1/(1+da*da),zb=1/(1+db*db);
    double left=a.amplitude*za,right=b.amplitude*zb;
    *v=p.amplitude+left+right;
    if(fabs(p.amplitude)<.01)return p.x;
    double grad=left*da*za/a.h+right*db*zb/b.h;
    return p.x-clip(grad*p.h*p.h/p.amplitude,-.5*p.h,.5*p.h);
}

#include "ps_flux_avx2.h"

int ps_flux_detect(const ps_flux_config *c,const ps_flux_transition *flux,
                   uint32_t n,unsigned attempt,ps_flux_pulse_fn sink,void *user,
                   ps_flux_stats *stats)
{
    if(!valid(c)||!ordered(flux,n)||!sink||!stats||attempt>2)return 0;
    memset(stats,0,sizeof *stats);
    stats->transitions=n;
    stats->gain=1;
    stats->threshold_mv=.215;
    if(c->rpm<.05*c->nominal_rpm||!n){stats->rejected=n;return 1;}
    Reader r=reader(c);
    const double speed=c->rpm/c->nominal_rpm;
    const double ps_per_cell=1e12/(speed*c->clock_hz);
    double envelope=0;
    /* Differentiate across a pulse, not across the whole bandwidth
     * of the acquisition circuit. Broader peaks average more knots. */
    const double span_inverse=1/(1+r.width);
    const unsigned span=c->fidelity?6:1;
    double previous_peak=-100,sum=0;
    Pulse empty={0,0,1},prev=empty,cur=empty,next=empty;
#ifdef PS_FLUX_AVX2
    const int vector=n>=64&&__builtin_cpu_supports("avx2")&&__builtin_cpu_supports("fma")&&
                     _MM_GET_ROUNDING_MODE()==_MM_ROUND_NEAREST;
    PeakBlock block;
#endif
    if(!c->fidelity)next=pulse(&r,flux);
    /* Ring is doubled so signed indexing stays local across wrap. */
    Pulse cache[32];
    for(uint32_t i=0;i<n;i++){
        double x,v,dv;
#ifdef PS_FLUX_AVX2
        if(vector){
            unsigned k=i%BLOCK;
            if(!k){
                unsigned length=n-i<BLOCK?n-i:BLOCK;
                unsigned padded=(length+3)&~3u;
                prepare4(&block,&r,flux,n,i,padded);
                peaks4(&block,&r,padded);
            }
            x=block.peak[k];v=block.v[k];dv=block.dv[k];
            cur.amplitude=block.a[k+6];cur.h=block.h[k+6];
        }else
#endif
        if(!c->fidelity){
            prev=cur;cur=next;next=i+1<n?pulse(&r,flux+i+1):empty;
            x=fast_peak(prev,cur,next,&v);
            /* A single piecewise linear noise segment supplies both
             * voltage and the approximate local slope. */
            double q=2*clip(x,0,Q16);
            uint32_t knot=(uint32_t)q;
            double t=q-knot;
            knot+=c->seed+UINT32_C(0xac58c431)*c->pass;
            double base=grain(knot);
            dv=r.noise*2.12132034356*(grain(knot+1)-base);
            v+=r.noise*2.12132034356*base+t*dv;
        }else{
            unsigned last=i+span<n?i+span:n-1;
            for(unsigned j=i?i+span:0;j<=last;j++)
                cache[j%16]=cache[j%16+16]=pulse(&r,flux+j);
            Pulse *p=cache+8+(i+8)%16;
            int left=-(int)(i>span?span:i),right=(int)(last-i);
            cur=*p;
            x=extremum(p,left,right);
            v=read_noise(&r,x);
            for(int j=left;j<=right;j++)v+=voltage(p[j],x);
            dv=read_noise(&r,x+.25)-read_noise(&r,x-.25);
        }
        double signal=cur.amplitude<0?-v:v;
        /* Adaptive pulse qualification (US5150050) and recovery settings
         * (US20030202268A1). These are estimated drive-internal settings,
         * not gain commands on the ST-506 cable. Acquire the envelope
         * quickly on sync, then follow slow changes. Gain scales both
         * signal and electronics noise. Keep a four-sigma input floor. */
        if(attempt){
            envelope+=(i==0?1:i<16?.25:.02)*(fabs(v)-envelope);
            stats->gain=clip(.68/fmax(.08,envelope),1,attempt==1?1.6:2.2);
            stats->threshold_mv=fmax((attempt==1?.205:.18)/stats->gain,4*r.noise);
        }
        double margin=signal-stats->threshold_mv;
        if(!i||stats->margin_mv>margin)stats->margin_mv=margin;
        if(fabs(v)>stats->peak_mv)stats->peak_mv=fabs(v);
        sum+=v*v;
        if(margin<0){++stats->rejected;continue;}
        /* Noise on the differentiator input becomes timing uncertainty
         * inversely proportional to pulse curvature. */
        x+=clip((cur.amplitude<0?-dv:dv)*cur.h*cur.h*span_inverse/signal,-.6,.6);
        if(x<0||x-previous_peak<.65*speed){++stats->rejected;continue;}
        previous_peak=x;
        if(!sink(user,(uint64_t)(x*ps_per_cell+.5),v))return 0;
        ++stats->detected;
    }
    stats->rms_mv=sqrt(sum/n);
    return 1;
}
