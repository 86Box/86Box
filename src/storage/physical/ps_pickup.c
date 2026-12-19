/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_pickup.h"
#include "ps_arc.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Q48 turns to gate-local Q16 channel cells. Use the high half of
 * the product where available. In a narrow interval around a rounding
 * tie, evaluate the original expression to preserve bit-exact results.
 * The coefficient is truncated by <1 unit, x < 2^48 and the output
 * is <2^32, so the worst-case error is below 2^-15 cell quanta. */
static inline uint32_t position(uint64_t x,double unit,uint64_t scale){
#if defined(__SIZEOF_INT128__) && !defined(PS_FLOAT_COORDS)
    if(scale){
        __uint128_t v=(__uint128_t)x*scale+(UINT64_C(1)<<63);
        if((uint64_t)v+(UINT64_C(1)<<49)>(UINT64_C(1)<<50))return (uint32_t)(v>>64);
    }
#else
    (void)scale;
#endif
    return (uint32_t)(x/unit*65536+.5);
}
static int compare(const void *a,const void *b){
    uint32_t x=((const ps_flux_transition *)a)->position_q16;
    uint32_t y=((const ps_flux_transition *)b)->position_q16;
    return (x>y)-(x<y);
}
int ps_capture(ps_platter *p,unsigned cyl,unsigned head,uint64_t start,
               unsigned cells,double unit,ps_flux_config *c,ps_domain *tmp,
               ps_flux_transition *out,unsigned capacity,unsigned *count){
    unsigned n=0;
    double offset=c->offtrack;
    if(!isfinite(offset)||fabs(offset)>16)return 0;
    /* Finite pole and side erase band. Beyond the centered footprint,
     * the two domain trains overlap at the head before differentiation. */
    double side=fmin(1.,fmax(0.,(fabs(offset)-.12)/.88));
    int mix=side>0&&fabs(offset)<2;
    if(fabs(offset)<2)c->offtrack=0;
    uint64_t multiplier=unit>65536?(uint64_t)(0x1p80/unit):0;
    unsigned used=0,split=0;
    for(int adj=0;adj<=mix;adj++){
        if(adj)split=n;
        int source=(int)cyl+(adj?(offset<0?-1:1):0);
        double weight=adj?side:1-side;
        if(!mix)weight=1;
        if(adj&&fabs(offset)>1)weight=2-fabs(offset);
        if(weight<=0||source<0)continue;
        ps_window w;
        uint64_t lo=(start+1)&PS_MASK,len=(uint64_t)(unit*cells);
        const ps_domain *span=NULL;
        int view=ps_platter_view(p,(unsigned)source,head,lo,len,&span,&w);
        if(view<0||(!view&&!ps_platter_scan(p,(unsigned)source,head,lo,len,
                                           tmp,PS_DOMAIN_LIMIT,&w))){
            if(!adj)return 0;
            continue;
        }
        if(!view){span=tmp;lo=0;}
        int last=w.initial;
        double age_before=c->age_years;
        uint32_t previous=UINT32_MAX;
        double aging=0;
        for(unsigned i=0;i<w.count;i++){
            const ps_domain *d=span+i;
            int change=(d->level-last)/2;
            last=d->level;
            uint64_t local=d->at-lo;
            if(!change||((double)local<unit&&(local+1)/unit<.35))continue;
            uint32_t q=position(local+1,unit,multiplier);
            if(n>=capacity)return 0;
            /* Keep the age of old fragments at an incomplete splice.
             * Weak spots stay fixed in material coordinates. */
            if(d->born!=previous||!i){
                previous=d->born;
                aging=log1p(fmax(0.,age_before-previous/65536.))*(.006+.075*c->wear);
            }
            double scale=weight;
            if(aging){
                uint32_t x=(uint32_t)(local+start)^c->seed;
                x^=x>>16;x*=0x7feb352du;x^=x>>15;
                double weak=x/4294967296.;
                scale*=fmax(0,1-aging*(.3+1.6*weak*weak));
            }
            double width=d->width*65536.*4096./unit+.5;
            int16_t level=scale==1?(int16_t)change:(int16_t)lround(change*scale);
            if(!mix&&n&&q==out[n-1].position_q16){
                int a=out[n-1].magnetization_q15+level;
                out[n-1].magnetization_q15=(int16_t)(a>32767?32767:a< -32767?-32767:a);
            }else out[n++]=(ps_flux_transition){q,level,(uint16_t)(width<65535?width:65535)};
        }
    }
    c->age_years=0;
    if(!mix){*count=n;return 1;}
    /* Each radial strip is already time ordered. Only overlapping heads
     * need this merge. Reuse the caller's domain workspace after scanning. */
    if(split&&split<n){
        if(n<=PS_DOMAIN_LIMIT*sizeof(*tmp)/sizeof(*out)){
            unsigned i=0,j=split;
            unsigned char *dst=(unsigned char *)tmp;
            for(unsigned k=0;k<n;k++){
                unsigned index=(j==n||(i<split&&out[i].position_q16<=out[j].position_q16))?i++:j++;
                memcpy(dst+k*sizeof(*out),out+index,sizeof(*out));
            }
            memcpy(out,dst,n*sizeof(*out));
        }else qsort(out,n,sizeof *out,compare);
    }
    for(unsigned i=0;i<n;i++){
        if(used&&out[i].position_q16==out[used-1].position_q16){
            int a=out[used-1].magnetization_q15+out[i].magnetization_q15;
            out[used-1].magnetization_q15=(int16_t)(a>32767?32767:a< -32767?-32767:a);
        }else out[used++]=out[i];
    }
    *count=used;
    return 1;
}

typedef struct {
    uint64_t base,left,right,last;
    int seen;
    ps_pulse_sink sink;
    void *user;
} relay;
static int pulse(void *user,uint64_t time,double mv){
    relay *r=user;
    if(time<r->left||time>=r->right)return 1;
    uint64_t t=r->base+time-r->left;
    if(r->seen&&t<=r->last)return 1;
    r->last=t;r->seen=1;
    return r->sink(r->user,t,mv);
}
int ps_platter_read_data(ps_platter *p,unsigned cyl,unsigned head,uint64_t start,uint64_t span,
                         const ps_pickup *h,ps_pulse_sink sink,void *user){
    if(!p||!h||!sink||!span||span>PS_TURN||!(h->rpm>=60&&h->rpm<=20000))return 0;
    ps_domain *tmp=malloc(sizeof *tmp*PS_DOMAIN_LIMIT);
    ps_flux_transition *f=malloc(sizeof *f*65535u);
    if(!tmp||!f){free(tmp);free(f);return 0;}
    /* Reference grid for the analog solver only. No codeword or bit
     * boundary enters this path. Guard bands maintain pulse tails. */
    const double unit=PS_TURN/250000.,ps=60e12/h->rpm/PS_TURN;
    const uint64_t guard=(uint64_t)(32*unit),max=(uint64_t)(16000*unit);
    int ok=1;
    relay r={.sink=sink,.user=user};
    for(uint64_t a=0;a<span&&ok;){
        uint64_t size=span-a<max?span-a:max;
        ps_flux_config c;ps_flux_defaults(&c);
        c.rpm=c.nominal_rpm=h->rpm;c.clock_hz=h->rpm*250000./60;
        c.seed=h->seed;c.pass=h->pass;c.fidelity=h->detail;c.radius_mm=h->radius_mm;
        c.wear=h->wear;c.age_years=h->years;c.pw50_um=h->pw50_um;
        c.offtrack=h->offset;c.spacing_um=h->spacing_um;
        unsigned n=0;
        ps_flux_stats stats;
        r.base=(uint64_t)(ps*a+.5);r.left=(uint64_t)(ps*guard+.5);
        r.right=r.left+(uint64_t)(ps*size+.5);
        ok=ps_capture(p,cyl,head,(start+a-guard)&PS_MASK,(unsigned)ceil(size/unit)+64,
                      unit,&c,tmp,f,65535,&n)&&ps_flux_detect(&c,f,n,0,pulse,&r,&stats);
        a+=size;
    }
    free(f);free(tmp);return ok;
}
