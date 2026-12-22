/* SPDX-License-Identifier: GPL-2.0-or-later
 * Sparse circular domains. Tiles are storage granularity only. They never
 * interrupt field continuity or impose timing on the drive or controller.
 */
#include "physical_track.h"
#include "ps_arc.h"
#include "ps_tile.h"
#include "ps_native.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define TILE (PS_TURN/64)
#define TAU 6.283185307179586
typedef struct {
    uint64_t stamp;
    unsigned cyl,head,n,cap;
    uint32_t passes[64];
    uint64_t filled,saved,loaded;
    unsigned arcs,imported;
    ps_domain *v;
} band;
struct ps_platter {
    unsigned cylinders,heads,capacity;
    int readonly,borrowed;
    ps_h *base;
    uint64_t clock,revision;
    ps_seed_track seed;
    ps_arc_seed seed_arc;
    unsigned arcs;
    int has_scars;
    void *user;
    ps_domain *scratch,*work;
    unsigned char *blob;
    const void *pending;
    unsigned pending_len;
    int internal_mirror;
    band tracks[];
};

uint64_t ps_platter_revision(const ps_platter *p){
    return p?p->revision:0;
}
/* The platter has one owner. Publish after commit only, independently
 * of LRU stamps or sector layout. */
static void publish(ps_platter *p){
    ++p->revision;
}
void ps_platter_close(ps_platter *p){
    if(!p)return;
    for(unsigned i=0;i<p->capacity;i++)free(p->tracks[i].v);
    if(p->borrowed)n_detach(p->base);
    else n_close(p->base);
    free(p->scratch);free(p->work);free(p->blob);free(p);
}
ps_platter *ps_platter_open(const char *path,unsigned cylinders,unsigned heads,
        unsigned capacity,int ro,ps_seed_track seed,void *user)
{
    return ps_platter_open_shared(path,cylinders,heads,capacity,ro,seed,user,NULL,0);
}
ps_platter *ps_platter_open_shared(const char *path,unsigned cylinders,unsigned heads,
        unsigned capacity,int ro,ps_seed_track seed,void *user,ps_h *shared,int existing)
{
    if(!capacity||capacity>32||!heads||heads>256||!cylinders||cylinders>65536)return NULL;
    ps_platter *p=calloc(1,sizeof *p+capacity*sizeof(band));
    if(!p)return NULL;
    p->capacity=capacity;p->cylinders=cylinders;p->heads=heads;p->revision=1;
    p->seed=seed;p->user=user;p->readonly=ro;
    p->scratch=malloc(PS_DOMAIN_LIMIT*sizeof(ps_domain));
    p->work=malloc(PS_DOMAIN_LIMIT*sizeof(ps_domain));
    p->blob=malloc(PS_TILE_CAPACITY);
    if(!p->scratch||!p->work||!p->blob)goto fail;
    int blank=!seed;
    if(shared){
        if(!n_attach(shared,path,ro,cylinders,heads,&blank))goto fail;
        p->base=shared;p->borrowed=1;
    }else{
        p->base=n_open(path,ro,existing,cylinders,heads,blank,NULL);
        if(!n_attach(p->base,path,ro,cylinders,heads,&blank))goto fail;
    }
    if(blank)p->seed=NULL;
    p->has_scars=n_scars(p->base)!=0;
    return p;
fail:
    ps_platter_close(p);return NULL;
}

static unsigned lower(const ps_domain *v,unsigned n,uint64_t at){
    unsigned a=0;
    while(a<n){unsigned i=a+(n-a)/2;if(v[i].at<at)a=i+1;else n=i;}
    return a;
}
static ps_domain prior(const band *b,uint64_t at){
    if(!b->n)return (ps_domain){0};
    unsigned i=lower(b->v,b->n,at);
    return b->v[i?i-1:b->n-1];
}
static int reserve(band *b,unsigned n){
    if(n>PS_DOMAIN_LIMIT)return 0;
    if(n<=b->cap)return 1;
    unsigned cap=n+n/4;
    if(cap>PS_DOMAIN_LIMIT)cap=PS_DOMAIN_LIMIT;
    ps_domain *v=realloc(b->v,cap*sizeof *v);
    if(!v)return 0;
    b->v=v;b->cap=cap;return 1;
}
static int splice(band *b,unsigned i,unsigned j,const ps_domain *v,unsigned n){
    unsigned total=b->n-(j-i)+n;
    if(!reserve(b,total))return 0;
    if(j<b->n)memmove(b->v+i+n,b->v+j,(b->n-j)*sizeof *v);
    if(n)memcpy(b->v+i,v,n*sizeof *v);
    b->n=total;return 1;
}
/* Opaque controller redo. A single token is part of the same transaction
 * as all touched bands. Replay is idempotent even if the mirror was
 * flushed immediately before an interrupted acknowledgement. */
void ps_ring_stage(ps_platter *p,const void *token,unsigned n){
    p->pending=token;p->pending_len=n;p->internal_mirror=0;
}
int ps_ring_embedded(ps_platter *p){return h_embedded(p->base);}
void ps_ring_internal(ps_platter *p,const void *token,unsigned n){
    ps_ring_stage(p,token,n);p->internal_mirror=1;
}
static int save_token(ps_platter *p){
    if(!p->pending)return 1;
    if(!h_mirror(p->base,p->pending,p->pending_len))return 0;
    if(p->internal_mirror)return 1;
    n_value row[]={N_U(1),N_U(ps_tile_digest(p->pending,p->pending_len)),N_B(p->pending,p->pending_len)};
    return n_stage(p->base,N_REDO,row);
}
int ps_ring_replay(ps_platter *p,int (*apply)(void *,const uint8_t *,unsigned),void *user){
    n_value row[3];
    int rc=n_get(p->base,N_REDO,1,row);
    if(rc<=0)return rc==0;
    if(p->readonly||!apply(user,row[2].data,row[2].len))return 0;
    return n_put(p->base,N_ACK,row);
}
static int save_tiles(ps_platter *p,band *b,uint64_t mask){
    b->saved|=mask;b->loaded|=mask;
    int ok=1;
    for(unsigned t=0;mask&&ok;t++,mask>>=1)if(mask&1){
        unsigned i=lower(b->v,b->n,t*TILE),j=lower(b->v,b->n,(t+1)*TILE);
        unsigned len=h_tile_pack(p->base,b->cyl*p->heads+b->head,b->v?b->v+i:NULL,j-i,p->blob);
        if(b->passes[t]<UINT32_MAX)b->passes[t]++;
        n_value row[]={N_U(b->cyl*p->heads+b->head),N_U(t),N_U(b->passes[t]),
                       N_U(ps_tile_digest(p->blob,len)),N_B(p->blob,len)};
        ok=n_stage(p->base,N_TILE,row);
    }
    return ok;
}
void ps_platter_lazy(ps_platter *p,unsigned arcs,ps_arc_seed seed){
    if(p&&p->seed&&arcs&&arcs<=64&&seed){p->arcs=arcs;p->seed_arc=seed;}
}

/* Sparse import is purely a reconstruction optimization. A scan needs
 * the predecessor too, even when the gate opens exactly at an arc edge.
 * The domains themselves are still one monotonically ordered ring. */
static int fill_arc(ps_platter *p,band *b,unsigned arc){
    uint64_t bit=UINT64_C(1)<<arc;
    if(b->filled&bit)return 1;
    uint64_t lo=PS_TURN*arc/b->arcs,hi=PS_TURN*(arc+1)/b->arcs;
    unsigned first=(unsigned)(lo/TILE),last=(unsigned)((hi-1)/TILE);
    uint64_t mask=(UINT64_MAX<<first)&(UINT64_MAX>>(63-last));
    if(mask&b->saved&~b->loaded){
        for(unsigned t=first;t<=last;t++){
            uint64_t bit=UINT64_C(1)<<t;
            if(!(bit&b->saved&~b->loaded))continue;
            int n=n_tile(p->base,b->cyl*p->heads+b->head,t,&b->passes[t],p->work);
            unsigned at=lower(b->v,b->n,t*TILE);
            if(n<0||!splice(b,at,at,p->work,(unsigned)n))return 0;
            b->loaded|=bit;
        }
    }
    if(mask&~b->saved){
        int n=p->seed_arc(p->user,b->cyl,b->head,(unsigned)(b-p->tracks),
                          !b->imported,arc,p->scratch,PS_DOMAIN_LIMIT);
        if(n<=0||(unsigned)n>PS_DOMAIN_LIMIT||p->scratch[0].at!=lo||
           p->scratch[n-1].at>=hi)return 0;
        b->imported=1;
        for(int k=1;k<n;k++)if(p->scratch[k].at<=p->scratch[k-1].at)return 0;
        /* Saved tiles, even empty ones, supersede the entire interval.
         * Insert reconstructed data only in the intervening gaps. */
        unsigned k=0;
        while(k<(unsigned)n){
            unsigned end=(unsigned)n;
            uint64_t at=p->scratch[k].at;
            if(mask&b->saved)end=lower(p->scratch,(unsigned)n,(at/TILE+1)*TILE);
            if(!(b->saved&(UINT64_C(1)<<(at/TILE)))){
                unsigned i=lower(b->v,b->n,at);
                if(!splice(b,i,i,p->scratch+k,end-k)){b->stamp=0;return 0;}
            }
            k=end;
        }
    }
    b->filled|=bit;
    if(b->filled==(UINT64_MAX>>(64-b->arcs)))b->arcs=0;
    return 1;
}
static int ensure(ps_platter *p,band *b,uint64_t start,uint64_t len){
    unsigned arcs=b->arcs;
    if(!arcs)return 1;
    uint64_t lo=(start-1)&PS_MASK,hi=lo+len;
    unsigned first=(unsigned)(((lo+1)*arcs-1)>>48);
    unsigned last=(unsigned)(((hi+1)*arcs-1)>>48);
    for(unsigned a=first;a<=last&&b->arcs;a++)
        if(!fill_arc(p,b,a<arcs?a:a-arcs))return 0;
    /* A stored erasure can remove the boundary at the start of an arc.
     * Walk backwards until the true incoming level is known. */
    while(b->arcs&&b->saved){
        uint64_t begin=PS_TURN*first/arcs;
        if(b->n&&((lo-prior(b,lo+1).at)&PS_MASK)<=((lo-begin)&PS_MASK))break;
        first=first?first-1:arcs-1;
        if(!fill_arc(p,b,first))return 0;
    }
    return 1;
}
static band *fetch(ps_platter *p,unsigned cyl,unsigned head){
    if(!p||cyl>=p->cylinders||head>=p->heads)return NULL;
    band *b=p->tracks;
    for(unsigned i=0;i<p->capacity;i++){
        band *t=p->tracks+i;
        if(t->stamp&&t->head==head&&t->cyl==cyl){t->stamp=++p->clock;return t;}
        if(t->stamp<b->stamp)b=t;
    }
    b->stamp=0;b->n=0;b->head=head;b->cyl=cyl;
    b->arcs=b->imported=0;b->filled=b->saved=b->loaded=0;
    memset(b->passes,0,sizeof b->passes);
    if(p->seed&&p->arcs&&n_lazy_mask(p->base,cyl*p->heads+head,&b->saved)&&b->saved!=UINT64_MAX){
        b->arcs=p->arcs;b->stamp=++p->clock;return b;
    }
    h_track t;
    if(!n_read(p->base,cyl*p->heads+head,&t,p->work,p->scratch)||!reserve(b,t.n))return NULL;
    if(t.n)memcpy(b->v,p->work,t.n*sizeof *b->v);
    b->n=t.n;b->loaded=b->saved=t.mask;memcpy(b->passes,t.passes,sizeof b->passes);
    /* Reconstruct only intervals absent from the saved track. */
    if(p->seed&&p->arcs&&b->saved!=UINT64_MAX){
        b->arcs=p->arcs;b->stamp=++p->clock;return b;
    }
    if(p->seed&&b->saved!=UINT64_MAX){
        int n=p->seed(p->user,cyl,head,p->scratch,PS_DOMAIN_LIMIT);
        if(n<0||!reserve(b,(unsigned)n))return NULL;
        for(int i=0;i<n;i++)if(p->scratch[i].at>=PS_TURN||
               (i&&p->scratch[i].at<=p->scratch[i-1].at))return NULL;
        for(unsigned tile=0;tile<64;tile++)if(!(b->saved&(UINT64_C(1)<<tile))){
            unsigned i=lower(p->scratch,n,tile*TILE),j=lower(p->scratch,n,(tile+1)*TILE);
            unsigned at=lower(b->v,b->n,tile*TILE);
            if(!splice(b,at,at,p->scratch+i,j-i))return NULL;
        }
    }
    b->stamp=++p->clock;return b;
}

int ps_ring_import(ps_platter *p,unsigned band,unsigned spt,uint8_t *dst){
    return p&&h_import(p->base,band,spt,dst);
}
static int scars(ps_platter *p,unsigned c,unsigned h,uint64_t start,ps_domain *d,unsigned n){
    if(!p->has_scars)return 1;
    for(unsigned i=0;i<n_scars(p->base);i++){
        n_value row[7];
        if(n_get(p->base,N_SCAR,i,row)!=1)return 0;
        if(c<row[0].u||c>row[1].u||h<row[2].u||h>row[3].u)continue;
        uint64_t a=row[4].u,len=row[5].u;
        double depth=row[6].d;
        for(unsigned j=0;j<n;j++){
            uint64_t x=(start+d[j].at-a)&PS_MASK;
            if(x<len){
                double k=2.*x/len-1;
                d[j].level=(int16_t)lround(d[j].level*(1-depth*(1-k*k)*(1-k*k)));
            }
        }
    }
    return 1;
}
int ps_platter_scar(ps_platter *p,unsigned c0,unsigned c1,unsigned h0,unsigned h1,
                     uint64_t at,uint64_t span,double depth){
    if(!p||p->readonly||c0>c1||h0>h1||c1>=p->cylinders||h1>=p->heads||
       !span||span>PS_TURN||!(depth>0&&depth<=1))return 0;
    n_value row[]={N_U(c0),N_U(c1),N_U(h0),N_U(h1),N_U(at&PS_MASK),N_U(span),N_D(depth)};
    if(!n_put(p->base,N_SCAR,row))return 0;
    p->has_scars=1;
    publish(p);
    return 1;
}
int ps_platter_view(ps_platter *p,unsigned cyl,unsigned head,uint64_t start,uint64_t len,
                    const ps_domain **v,ps_window *w){
    start&=PS_MASK;
    if(!p||p->has_scars||!len||len>PS_TURN-start)return 0;
    band *b=fetch(p,cyl,head);
    if(!b||!ensure(p,b,start,len))return -1;
    unsigned i=lower(b->v,b->n,start),j=lower(b->v,b->n,start+len);
    *v=b->n?b->v+i:NULL;
    *w=(ps_window){b->n?b->v[i?i-1:b->n-1].level:0,j-i,b->passes[start/TILE]};
    return 1;
}
int ps_platter_scan(ps_platter *p,unsigned cyl,unsigned head,uint64_t start,uint64_t len,
                     ps_domain *out,unsigned capacity,ps_window *w){
    if(!w||!out||!len||len>PS_TURN)return 0;
    band *b=fetch(p,cyl,head);if(!b)return 0;
    start&=PS_MASK;
    if(!ensure(p,b,start,len))return 0;
    unsigned i=lower(b->v,b->n,start),n=0;
    for(unsigned k=0;k<b->n;k++){
        if(i==b->n)i=0;
        ps_domain d=b->v[i++];
        d.at=(d.at-start)&PS_MASK;
        if(d.at>=len)break;
        if(n==capacity)return 0;
        out[n++]=d;
    }
    ps_domain before=prior(b,start);
    if(!scars(p,cyl,head,0,&before,1))return 0;
    *w=(ps_window){before.level,n,b->passes[start/TILE]};
    return scars(p,cyl,head,start,out,n);
}

static double clip01(double x){return x<0?0:x>1?1:x;}
/* Coercivity distribution across the pole width. Strong writes converge
 * rapidly while a field near the threshold leaves old domains visible.
 * The fringe of the pole erases more than it records. */
static double fraction(const ps_gate *g,double hc,uint64_t at,int delta){
    double dr=g->offset-delta;
    if(g->runout)dr+=g->runout*sin(TAU*((double)at/PS_TURN+g->phase));
    double footprint=clip01((.96-fabs(dr))/.82);
    if(!footprint)return 0;
    double dt=(double)((at-g->start)&PS_MASK)/PS_TURN*60e9/g->rpm;
    double field=g->current_ma;
    if(dt<12*g->rise_ns)field*=-expm1(-dt/g->rise_ns);
    return footprint*clip01((field/hc-.75)/1.15);
}
static int merge(ps_platter *p,band *b,const ps_gate *g,int delta,uint64_t lo,uint64_t hi,
                 const ps_domain *seq,unsigned n,uint64_t *dirty,const ps_domain *seam){
    unsigned i=lower(b->v,b->n,lo),j=lower(b->v,b->n,hi),k=i,m=0;
    uint64_t base=(lo-g->start)&PS_MASK;
    unsigned a=lower(seq,n,base);
    ps_domain old=prior(b,lo),state=old;
    if(seam)old=*seam;
    ps_domain target=a?seq[a-1]:(ps_domain){0,-32767,1,g->now};
    /* The coercivity correction only changes at a tile boundary. Once
     * the field is settled and the entire footprint saturates in both
     * polarities, old edges cannot modulate the result. Resume blending
     * in weak or offset regions without approximating the write splice. */
    const uint64_t rise=1+(uint64_t)(g->rise_ns*2.5*g->rpm*PS_TURN/60e9);
    const double settled=12*g->rise_ns;
    unsigned tile=64;
    double hc[2]={0};
    int saturated=0;
    for(uint64_t at=lo;at<hi;){
        if(tile!=at/TILE){
            tile=(unsigned)(at/TILE);
            double history=1+.03*log1p(b->passes[tile]/10000.);
            hc[0]=g->coercive_ma*.85*history;
            hc[1]=g->coercive_ma*history;
            saturated=!delta&&!g->runout&&(.96-fabs(g->offset))/.82>=1&&
                      (g->current_ma/hc[1]-.75)/1.15>=1;
        }
        if(k<j&&b->v[k].at==at)old=b->v[k++];
        if(a<n&&seq[a].at==base+(at-lo))target=seq[a++];
        int full=saturated&&(double)((at-g->start)&PS_MASK)/PS_TURN*60e9/g->rpm>=settled;
        double f=full?1:fraction(g,hc[(int)old.level*target.level<0],at,delta);
        double newlevel=target.level*(delta?f:1.);
        int level=full?target.level:(int)lround(old.level*(1-f)+f*newlevel);
        if(level!=state.level){
            if(m==PS_DOMAIN_LIMIT)return 0;
            uint16_t width=f>=.5?target.width:old.width;
            state=(ps_domain){at,(int16_t)level,width?width:1,f>=.5?g->now:old.born};
            p->work[m++]=state;
        }
        uint64_t next=k<j?b->v[k].at:hi;
        /* Time for the gate field to rise from zero before WRITE DATA. */
        if(base+at-lo<rise&&rise<base+next-lo)next=lo+(rise-base);
        if(a<n&&seq[a].at>=base&&seq[a].at-base<next-lo)next=lo+(seq[a].at-base);
        if(next<=at)return 0;
        at=next;
    }
    /* Restore the outgoing domain at gate-off, including power cuts. */
    if(hi<PS_TURN&&(j==b->n||b->v[j].at!=hi)&&state.level!=old.level){
        if(m==PS_DOMAIN_LIMIT)return 0;
        old.at=hi;p->work[m++]=old;*dirty|=UINT64_C(1)<<(hi/TILE);
    }
    for(unsigned t=lo/TILE;t<=(hi-1)/TILE;t++)*dirty|=UINT64_C(1)<<t;
    return splice(b,i,j,p->work,m);
}
static int write_one(ps_platter *p,unsigned c,unsigned h,const ps_gate *g,int delta,
                     const ps_domain *seq,unsigned n){
    band *b=fetch(p,c,h);
    if(!b)return 0;
    uint64_t lo=g->start&PS_MASK,hi=lo+g->powered,dirty=0;
    /* Rebuild complete storage tiles touched by the field, including
     * the outgoing splice at gate-off and wraparound at index. */
    uint64_t start=(lo/TILE)*TILE,len=(hi/TILE+1)*TILE-start;
    if(!ensure(p,b,start,len<PS_TURN?len:PS_TURN))return 0;
    ps_domain first=prior(b,0);
    if(!merge(p,b,g,delta,lo,hi>PS_TURN?PS_TURN:hi,seq,n,&dirty,NULL))return 0;
    if(hi>PS_TURN){
        if(!merge(p,b,g,delta,0,hi-PS_TURN,seq,n,&dirty,&first))return 0;
    }else if(hi==PS_TURN&&(!b->n||b->v[0].at)){
        first.at=0;
        if(!splice(b,0,0,&first,1))return 0;
        dirty|=1;
    }
    return save_tiles(p,b,dirty);
}
static int valid_gate(const ps_gate *g){
    return g&&g->length&&g->length<=PS_TURN&&g->powered<=g->length&&
        g->rpm>=60&&g->rpm<=20000&&g->rise_ns>=.01&&g->rise_ns<=5000&&
        g->coercive_ma>=.01&&g->coercive_ma<=500&&g->current_ma>=0&&g->current_ma<=500&&
        fabs(g->offset)<=1&&fabs(g->runout)<=1&&isfinite(g->phase);
}
int ps_platter_write(ps_platter *p,unsigned cyl,unsigned head,const ps_gate *g,
                     const ps_domain *seq,unsigned n){
    if(!p||p->readonly||cyl>=p->cylinders||head>=p->heads||!valid_gate(g)||n>PS_DOMAIN_LIMIT||(!seq&&n))return 0;
    for(unsigned i=0;i<n;i++)if(seq[i].at>=g->length||(i&&seq[i].at<=seq[i-1].at))return 0;
    if(!g->powered||g->current_ma<.63*g->coercive_ma)return 1;
    int ok=1,touched=0;
    for(int delta=-2;ok&&delta<=2;delta++){
        int tc=(int)cyl+delta;
        if(tc<0||(unsigned)tc>=p->cylinders||fabs(g->offset-delta)-fabs(g->runout)>=.96)continue;
        ok=write_one(p,(unsigned)tc,head,g,delta,seq,n);
        touched=1;
    }
    if(ok&&save_token(p)&&n_commit(p->base)){
        if(touched)publish(p);
        return 1;
    }
    n_cancel(p->base);
    for(unsigned i=0;i<p->capacity;i++)p->tracks[i].stamp=0;
    return 0;
}
int ps_platter_pulses(ps_platter *p,unsigned cyl,unsigned head,const ps_gate *g,
                      const uint64_t *time_ps,unsigned count){
    if(!p||!valid_gate(g)||count>PS_DOMAIN_LIMIT||(!time_ps&&count))return 0;
    ps_domain *seq=malloc((count+1)*sizeof *seq);
    if(!seq)return 0;
    double scale=g->rpm*PS_TURN/60e12,tau=g->rise_ns*1000;
    double end=g->length/scale,current=0,last=0,drive=-g->current_ma;
    unsigned n=0;
    for(unsigned i=0;i<=count;i++){
        double t=i==count?end:(double)time_ps[i];
        if(t<last||(i&&t==last)||(i<count&&t>=end)){free(seq);return 0;}
        double level=current+(drive-current)*(-expm1((last-t)/tau));
        if(fabs(drive)>g->coercive_ma&&level*drive>fabs(drive)*g->coercive_ma){
            double delay=tau*log(fabs(drive-current)/(fabs(drive)-g->coercive_ma));
            double crossing=(last+fmax(0,delay))*scale;
            if(crossing>=0&&crossing<g->length){
                uint64_t at=(uint64_t)crossing;
                if(!n||at>seq[n-1].at)
                    seq[n++]=(ps_domain){at,(int16_t)(drive>0?32767:-32767),
                        (uint16_t)fmin(65535,1+tau*scale/65536.),g->now};
            }
        }
        last=t;current=level;drive=-drive;
    }
    int ok=ps_platter_write(p,cyl,head,g,seq,n);free(seq);return ok;
}
