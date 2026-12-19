/* SPDX-License-Identifier: GPL-2.0-or-later
 * 86H predictor 1. Only the encoder fits curves. All stored predictions
 * decode with bounded integer arithmetic, independently of the simulator.
 * A bad fit costs bytes, never magnetization or angular precision. */
#include "ps_hcodec.h"
#include "ps_tile.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define SCALE 1048576LL
#define GOLD 0x9e3779b9u
typedef unsigned char byte;
typedef struct { unsigned cell,q; int g,u,pc; } Edge;
typedef struct { int32_t t[8],w[4],m[4]; } Model;
static int field(uint32_t x){
    x^=x>>16;x*=0x7feb352du;x^=x>>15;x*=0x846ca68bu;x^=x>>16;
    return (int)(x>>12)-524288;
}
static void grain(Edge *e,unsigned seed){
    unsigned x=seed+e->cell*GOLD;
    e->g=field(x);e->u=field(x^0x5624ad43u);
}
/* All predictor coefficients are signed fixed point. Time uses 8 fractional
 * bits, width uses 16 and remanence uses 15. Convert the grain field to the range [-1,1). */
static int64_t poly(const int32_t *a,int g){
    int64_t x=2LL*g;
    return a[0]+x*(a[1]+x*(a[2]+x*a[3]/SCALE)/SCALE)/SCALE;
}
static int64_t rnd(int64_t v,int64_t unit){return (v+(v<0?-unit/2:unit/2))/unit;}
static int64_t time_q(const Model *a,const Edge *e){
    return (int64_t)e->cell*65536+rnd(poly(a->t,e->g)+
       (int64_t)a->t[4]*e->u/524288+(int64_t)a->t[5]*e->cell/16384+
       (int64_t)a->t[6]*e->pc,256);
}
static uint64_t angle(unsigned q,unsigned grid){
    return (((uint64_t)q*grid<<32)+250000)/500000;
}
static int width(const Model *a,const Edge *e,unsigned grid){
    int64_t w=rnd(poly(a->w,e->g),65536);
    return (int)rnd(w*grid*4294967296LL,2048000000LL);
}
static int level(const Model *a,const Edge *e,int prev){
    int64_t sum=poly(a->m,e->g)+poly(a->m,(e-1)->g);
    int delta=(int)rnd(sum,2*32768)*2;
    return prev+(prev>0?-delta:delta);
}
static byte *put(byte *dst,int64_t x){
    uint64_t u=x<0?(uint64_t)(-x)*2-1:(uint64_t)x*2;
    while(u>=128){*dst++=(byte)(u|128);u>>=7;}
    *dst++=(byte)u;return dst;
}
static int64_t take(const byte **src,const byte *end,int *bad){
    uint64_t u=0;
    for(int k=0;k<56&&*src<end;k+=7){
        byte b=*(*src)++;u|=(uint64_t)(b&127)<<k;
        if(b<128)return b||!k?((u&1)?-1-(int64_t)(u>>1):(int64_t)(u>>1)):(*bad=1,0);
    }
    *bad=1;return 0;
}
static void precomp(Edge *e,unsigned n,unsigned gap){
    for(unsigned i=0;i<n;i++)
        e[i].pc=(i+1<n&&e[i+1].cell-e[i].cell==gap)-(i&&e[i].cell-e[i-1].cell==gap);
}
static uint32_t guess(h_params p,Edge *e,const ps_domain *v,unsigned n){
    double best=-1e30;unsigned seed=0;
    /* Infer interleave from the grain/width covariance, never CHS order. */
    unsigned limit=n<64?n:64;
    double mean=0;
    for(unsigned i=0;i<limit;i++)mean+=v[i].width;
    mean/=limit;
    for(unsigned s=0;s<p.spt;s++){
        unsigned k=p.seed^((p.band*p.spt+s)*GOLD);
        double score=0;
        for(unsigned i=0;i<limit;i++)score+=(v[i].width-mean)*field(k+e[i].cell*GOLD);
        if(score>best){best=score;seed=k;}
    }
    return seed;
}
typedef struct { double a[7][8]; } Fit;
static void train(Fit *f,double *x,double y,int d){
    for(int j=0;j<d;j++){
        for(int k=0;k<d;k++)f->a[j][k]+=x[j]*x[k];
        f->a[j][d]+=x[j]*y;
    }
}
static void solve(Fit *f,int32_t *a,int d,double scale){
    for(int j=0;j<d;j++)f->a[j][j]+=1e-8;
    for(int j=0;j<d;j++){
        double t=f->a[j][j];
        if(!(t>1e-12))return;
        for(int k=j;k<=d;k++)f->a[j][k]/=t;
        for(int i=0;i<d;i++)if(i!=j){
            double r=f->a[i][j];
            for(int k=j;k<=d;k++)f->a[i][k]-=f->a[j][k]*r;
        }
    }
    for(int j=0;j<d;j++){
        double t=f->a[j][d]*scale;
        if(t>=INT32_MIN&&t<=INT32_MAX)a[j]=(int32_t)llround(t);
    }
}
static void fit(Model *m,Edge *e,const ps_domain *v,unsigned n,unsigned grid){
    Fit t={0},w={0},r={0};
    for(unsigned i=0;i<n;i++){
        double g=e[i].g/524288.,u=e[i].u/524288.;
        double x[]={1,g,g*g,g*g*g,u,e[i].cell/16384.,e[i].pc};
        double y=(double)e[i].q-65536.*e[i].cell;
        if(v[i].width<=1||y<0||y>65535)continue;
        train(&t,x,y,7);
        train(&w,x,round(v[i].width*(2048000000./4294967296.)/grid),4);
        if(i&&v[i-1].width>1){
            double f=e[i-1].g/524288.;
            x[0]=2;x[1]+=f;x[2]+=f*f;x[3]+=f*f*f;
            train(&r,x,abs(v[i].level-v[i-1].level),4);
        }
    }
    solve(&t,m->t,7,256);solve(&w,m->w,4,65536);solve(&r,m->m,4,32768);
}
static unsigned predict(h_params p,const ps_domain *v,unsigned n,byte *raw,Edge *e){
    unsigned grid=p.code==1?3:2,gap=5-grid;
    if(p.spt<4||p.spt>64||p.code<1||p.code>2)return 0;
    byte *o=raw;
    *o++=1;*o++=(byte)grid;*o++=(byte)p.spt;
    unsigned first=0;
    for(unsigned s=0;s<p.spt;s++){
        uint64_t base=PS_TURN*s/p.spt,end=PS_TURN*(s+1)/p.spt;
        unsigned count=0;
        while(first+count<n&&v[first+count].at<end)count++;
        o=put(o,count);
        if(!count)continue;
        const ps_domain *d=v+first;
        for(unsigned i=0;i<count;i++){
            uint64_t q=(uint64_t)((d[i].at-base)*(500000./(grid*4294967296.))+.5);
            if(q>UINT32_MAX/grid)return 0;
            e[i].q=(unsigned)q;
            /* A gate splice can reset the nominal phase independently
             * of the ID and trailing gap. Re-anchor at such boundaries. */
            e[i].cell=i&&d[i-1].width!=1&&d[i].width!=1?
                e[i-1].cell+((q-e[i-1].q+32768)>>16):(q>>16);
            if(e[i].cell>65535||(i&&e[i].cell<e[i-1].cell))return 0;
        }
        unsigned skip=count>1&&d[0].width==1;
        unsigned key=guess(p,e+skip,d+skip,count-skip);
        o=put(o,key);
        for(unsigned i=0;i<count;i++){
            grain(e+i,key);o=put(o,i?e[i].cell-e[i-1].cell:e[i].cell);
        }
        precomp(e,count,gap);
        Model m={0};fit(&m,e,d,count,grid);
        for(int j=0;j<7;j++)o=put(o,m.t[j]);
        for(int j=0;j<4;j++)o=put(o,m.w[j]);
        for(int j=0;j<4;j++)o=put(o,m.m[j]);
        for(unsigned i=0;i<count;i++)o=put(o,e[i].q-time_q(&m,e+i));
        for(unsigned i=0;i<count;i++)o=put(o,(int64_t)(d[i].at-base)-(int64_t)angle(e[i].q,grid));
        for(unsigned i=0;i<count;i++)o=put(o,d[i].width-width(&m,e+i,grid));
        for(unsigned i=0;i<count;i++)o=put(o,d[i].level-(i?level(&m,e+i,d[i-1].level):0));
        for(unsigned i=0;i<count;i++)o=put(o,(int64_t)d[i].born-(i?d[i-1].born:0));
        first+=count;
    }
    return first==n?(unsigned)(o-raw):0;
}
unsigned h_encode(h_params p,const ps_domain *v,unsigned n,byte *raw){
    if(n>PS_DOMAIN_LIMIT)return 0;
    if(n>=256){
        Edge *e=malloc(sizeof *e*n);
        if(e){
            unsigned len=predict(p,v,n,raw,e);free(e);
            if(len&&len<=H_RAW_MAX)return len;
        }
    }
    raw[0]=0;
    return 1+ps_tile_encode(2,v,n,raw+1);
}
static int recover(const byte *raw,unsigned bytes,ps_domain *v,unsigned n,Edge *e){
    unsigned grid=raw[1],spt=raw[2],first=0;
    if((grid!=2&&grid!=3)||spt<4||spt>64)return 0;
    const byte *o=raw+3,*end=raw+bytes;
    int bad=0;
#define READ(dst,base,lo,hi) do{int64_t val=(int64_t)(base)+take(&o,end,&bad);if(bad||val<(int64_t)(lo)||val>(int64_t)(hi))return 0;dst=val;}while(0)
    for(unsigned s=0;s<spt;s++){
        uint64_t start=PS_TURN*s/spt,limit=PS_TURN*(s+1)/spt;
        unsigned count,key;
        READ(count,0,0,n-first);
        if(!count)continue;
        READ(key,0,0,UINT32_MAX);
        ps_domain *d=v+first;
        for(unsigned i=0;i<count;i++){
            unsigned prev=i?e[i-1].cell:0;
            READ(e[i].cell,prev,prev,65535);grain(e+i,key);
        }
        precomp(e,count,5-grid);
        Model m={0};
        for(int j=0;j<7;j++)READ(m.t[j],0,INT32_MIN,INT32_MAX);
        for(int j=0;j<4;j++)READ(m.w[j],0,INT32_MIN,INT32_MAX);
        for(int j=0;j<4;j++)READ(m.m[j],0,INT32_MIN,INT32_MAX);
        for(unsigned i=0;i<count;i++)READ(e[i].q,time_q(&m,e+i),0,UINT32_MAX/grid);
        for(unsigned i=0;i<count;i++){
            READ(d[i].at,start+angle(e[i].q,grid),start,limit-1);
            if(i&&d[i].at<=d[i-1].at)return 0;
        }
        for(unsigned i=0;i<count;i++)READ(d[i].width,width(&m,e+i,grid),0,65535);
        for(unsigned i=0;i<count;i++)READ(d[i].level,i?level(&m,e+i,d[i-1].level):0,-32768,32767);
        for(unsigned i=0;i<count;i++)READ(d[i].born,i?d[i-1].born:0,0,UINT32_MAX);
        first+=count;
    }
#undef READ
    return first==n&&o==end;
}
int h_decode(const byte *raw,unsigned bytes,ps_domain *v,unsigned n){
    if(!bytes||bytes>H_RAW_MAX||n>PS_DOMAIN_LIMIT)return 0;
    if(!raw[0]){
        if(bytes!=1+14*n)return 0;
        for(unsigned i=0;i<n;i++){
            const byte *p=raw+1+i*14;
            if(ps_tile_decode(2,p[5]>>2,p,14,v+i)!=1||(i&&v[i].at<=v[i-1].at))return 0;
        }
        return 1;
    }
    if(bytes<3||raw[0]!=1||!n)return 0;
    Edge *e=malloc(sizeof *e*n);
    int ok=e&&recover(raw,bytes,v,n,e);
    free(e);return ok;
}
