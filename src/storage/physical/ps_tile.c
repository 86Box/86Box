/* SPDX-License-Identifier: GPL-2.0-or-later
 * Reversible circular magnetic storage. No synthetic transitions on read.
 * All bit fields are least significant bit first. See 86D.md. */
#include "ps_tile.h"
#include <string.h>

#define SPAN (PS_TURN/64)
#define MAX_DICT 32
static unsigned bits(uint64_t v){
    unsigned b=0;
    while(v){b++;v>>=1;}
    return b;
}
static uint64_t mask(unsigned b){return (UINT64_C(1)<<b)-1;}
static unsigned mag(int x){return x<0?(unsigned)-x:(unsigned)x;}
uint32_t ps_tile_digest(const unsigned char *p,unsigned n){
    uint32_t v=2166136261u;
    while(n--)v=(v^*p++)*16777619u;
    return v;
}
typedef struct {unsigned char *p,*end;uint64_t acc;unsigned used;} writer;
static inline int put(writer *w,uint64_t v,unsigned b){
    w->acc|=v<<w->used;
    w->used+=b;
    while(w->used>=8){
        if(w->p==w->end)return 0;
        *w->p++=(unsigned char)w->acc;
        w->acc>>=8;w->used-=8;
    }
    return 1;
}
typedef struct {const unsigned char *p,*end;uint64_t acc;unsigned used;int bad;} reader;
static inline uint64_t get(reader *r,unsigned b){
    while(r->used<b){
        if(r->p==r->end){r->bad=1;return 0;}
        r->acc|=(uint64_t)*r->p++<<r->used;r->used+=8;
    }
    uint64_t v=r->acc&mask(b);
    r->acc>>=b;r->used-=b;return v;
}
/* At 3600 RPM a Q16 cell spans 3*2^32/500000 angular quanta
 * for MFM, 2*2^32/500000 for RLL. Each difference of two rounded
 * locations can be the floor OR ceiling of the ideal difference.
 * Keep that bit explicitly. Other deltas use a literal, never a snap. */
static inline uint64_t span(unsigned q,unsigned grid){
    return ((uint64_t)q*grid<<32)/500000;
}
static inline unsigned quant(uint64_t dt,unsigned grid){
    if(dt>=(UINT64_C(1)<<35))return 0;
    /* Only 10 and 15 MHz grids reach here. Avoid a 64-bit divide per edge. */
    unsigned scaled=(unsigned)((dt*500000+((uint64_t)grid<<31))>>32);
    unsigned q=grid==2?scaled/2:scaled/3;
    return q<(1u<<20)&&dt-span(q,grid)<=1?q:0;
}
static unsigned grid_for(const ps_domain *v,unsigned n){
    unsigned m=0,r=0;
    for(unsigned i=1;i<n&&i<=32;i++){
        uint64_t dt=v[i].at-v[i-1].at;
        m+=quant(dt,3)!=0;r+=quant(dt,2)!=0;
    }
    if(m+r<8)return 0;
    return m>=r?3:2;
}
/* Center bins on multiples of 1/16 cell to absorb both ordinary
 * write jitter and the early/late clusters after precompensation. */
static unsigned bin(unsigned q){return (q+2048)>>12;}
typedef struct {
    unsigned width,lo,hi,shift,nb;
} entry;
/* The native journal has a short code for clocked, alternating flux.
 * MFM uses gaps of 2..4 cells and RLL(2,7) uses 3..8. Any phase farther
 * than 1/16 cell from a nominal gap, off-grid pulse or repeated polarity
 * remains an exact 42-bit literal with an explicit sign. */
static inline unsigned gap_code(unsigned q,unsigned grid,int flip){
    unsigned cell=(q+4096)>>16;
    if(!flip||((q+4096)&65535)>=8192||cell<5-grid||cell>(grid==2?8u:4u))return 0;
    return cell-(4-grid);
}
static unsigned packed(const ps_domain *v,unsigned n,unsigned char *out,int native){
    if(n<8)return 0;
    unsigned grid=grid_for(v,n),nbin=0,nw=0,alt=1;
    unsigned char bins[257]={0},widths[256]={0};
    unsigned centers[MAX_DICT];
    entry dict[MAX_DICT];
    uint32_t epoch=v[0].born,last=epoch;
    uint64_t maxdt=0;
    /* Cache quantization between the statistics and output passes.
     * Dense or irregular inputs still work without unbounded scratch. */
    enum { CACHE=1024 };
    unsigned phase[CACHE],gap_bits=0,literals=0;
    for(unsigned i=0;i<n;i++){
        if(v[i].born<epoch)epoch=v[i].born;
        if(v[i].born>last)last=v[i].born;
        if(i){
            uint64_t dt=v[i].at-v[i-1].at;
            if(dt>maxdt)maxdt=dt;
            int flip=(v[i].level<0)!=(v[i-1].level<0);
            if(!flip)alt=0;
            if(grid){
                unsigned q=quant(dt,grid);
                if(i<CACHE)phase[i]=q;
                if(native){
                    unsigned code=gap_code(q,grid,flip);
                    gap_bits+=(code?16:45)+(grid==2&&(!code||code>3)?2:0);
                }
                if(q&&!bins[bin(q)]&&nbin<MAX_DICT){
                    centers[nbin]=bin(q);bins[bin(q)]=(unsigned char)++nbin;
                }
                if(!q||!bins[bin(q)])literals++;
            }
        }
        unsigned j=v[i].width&255;
        while(widths[j]&&dict[widths[j]-1].width!=v[i].width)j=(j+1)&255;
        unsigned a=mag(v[i].level);
        if(!widths[j]){
            if(nw==MAX_DICT)return 0;
            dict[nw]=(entry){v[i].width,a,a,1,0};
            widths[j]=(unsigned char)++nw;
        }else{
            entry *e=dict+widths[j]-1;
            if((a^e->lo)&1)e->shift=0;
            if(a<e->lo)e->lo=a;
            if(a>e->hi)e->hi=a;
        }
    }
    unsigned age=bits(last-epoch),wb=bits(nw-1),db=grid?bits(nbin):bits(maxdt);
    unsigned old_bits=9*nbin+(db+!alt+13)*(n-1)+29*literals;
    int compact=native&&grid&&gap_bits<old_bits;
    writer w={out,out+n*14,0,0};
#define PUT(x,b) do { if(!put(&w,(x),(b)))return 0; } while(0)
    if(compact){nbin=0;db=0;alt=1;}
    PUT(compact?3:1,8);PUT(n,18);PUT(grid,2);PUT(nbin,6);PUT(db,6);
    PUT(nw,6);PUT(alt,1);PUT(v[0].level<0,1);PUT(epoch,32);PUT(age,6);PUT(v[0].at,48);
    for(unsigned i=0;i<nbin;i++)PUT(centers[i],9);
    for(unsigned i=0;i<nw;i++){
        entry *e=dict+i;e->nb=bits((e->hi-e->lo)>>e->shift);
        PUT(e->width,16);PUT(e->lo,16);PUT(e->shift,1);PUT(e->nb,5);
    }
    for(unsigned i=0;i<n;i++){
        if(i){
            uint64_t dt=v[i].at-v[i-1].at;
            unsigned q=grid?(i<CACHE?phase[i]:quant(dt,grid)):0;
            if(compact){
                unsigned code=gap_code(q,grid,(v[i].level<0)!=(v[i-1].level<0));
                if(code){
                    unsigned delta=(((q+4096)&8191)<<1)|(unsigned)(dt-span(q,grid));
                    if(code<=3)PUT((delta<<2)|code,16);
                    else PUT((delta<<4)|((code-3)<<2),18);
                }else{
                    PUT(0,grid==2?4:2);PUT(dt,42);PUT(v[i].level<0,1);
                }
            }else if(grid){
                unsigned id=q?bins[bin(q)]:0;
                PUT(id,db);
                if(id){
                    PUT((q+2048)&4095,12);PUT(dt-span(q,grid),1);
                }else PUT(dt,42);
            }else PUT(dt,db);
            if(!alt)PUT(v[i].level<0,1);
        }
        unsigned j=v[i].width&255;
        while(dict[widths[j]-1].width!=v[i].width)j=(j+1)&255;
        entry *e=dict+widths[j]-1;
        PUT(widths[j]-1,wb);PUT((mag(v[i].level)-e->lo)>>e->shift,e->nb);
        PUT(v[i].born-epoch,age);
    }
    if(w.used)PUT(0,8-w.used);
#undef PUT
    return (unsigned)(w.p-out);
}
unsigned ps_tile_encode(unsigned version,const ps_domain *v,unsigned n,unsigned char *out){
    if(version==3||version==PS_TILE_NATIVE){
        unsigned len=packed(v,n,out,version==PS_TILE_NATIVE);
        if(len)return len;
        *out++=0;
    }
    for(unsigned i=0;i<n;i++,out+=14){
        uint64_t at=v[i].at;
        for(unsigned j=0;j<6;j++,at>>=8)out[j]=(unsigned char)at;
        out[6]=(unsigned char)v[i].level;out[7]=(uint16_t)v[i].level>>8;
        out[8]=(unsigned char)v[i].width;out[9]=v[i].width>>8;
        for(unsigned j=0;j<4;j++)out[10+j]=(unsigned char)(v[i].born>>(8*j));
    }
    return 14*n+(version==3||version==PS_TILE_NATIVE);
}
int ps_tile_decode(unsigned version,unsigned tile,const unsigned char *p,unsigned bytes,ps_domain *out){
    if(tile>=64||bytes>PS_TILE_CAPACITY||(!p&&bytes))return -1;
    uint64_t lo=tile*SPAN,hi=lo+SPAN;
    if(version==3||version==PS_TILE_NATIVE){
        if(!bytes)return -1;
        int compact=version==PS_TILE_NATIVE&&*p==3;
        if(!compact&&*p>1)return -1;
        if(*p++){
            reader r={p,p+bytes-1,0,0,0};
            unsigned n=get(&r,18),grid=get(&r,2),nbin=get(&r,6),db=get(&r,6);
            unsigned nw=get(&r,6),alt=get(&r,1),sign=get(&r,1);
            uint32_t epoch=(uint32_t)get(&r,32);
            unsigned age=get(&r,6);
            uint64_t at=get(&r,48);
            if(r.bad||!n||n>PS_DOMAIN_LIMIT||grid==1||nbin>MAX_DICT||
               (compact?(!grid||nbin||db||!alt):
                grid?(db!=bits(nbin)||!nbin):(nbin||!db||db>42))||
               !nw||nw>MAX_DICT||age>32||at<lo||at>=hi)return -1;
            unsigned centers[MAX_DICT],wb=bits(nw-1);
            for(unsigned i=0;i<nbin;i++){
                centers[i]=get(&r,9);
                if(centers[i]>256)return -1;
            }
            entry dict[MAX_DICT];
            for(unsigned i=0;i<nw;i++){
                entry *e=dict+i;
                e->width=get(&r,16);e->lo=get(&r,16);e->shift=get(&r,1);e->nb=get(&r,5);
                if(r.bad||e->lo>32768||e->nb>16)return -1;
            }
            for(unsigned i=0;i<n;i++){
                if(i){
                    uint64_t dt;
                    if(compact){
                        unsigned code=(unsigned)get(&r,2);
                        if(grid==2&&!code){
                            code=(unsigned)get(&r,2);
                            if(code)code+=3;
                        }
                        if(code){
                            unsigned phase=(unsigned)get(&r,14);
                            unsigned q=((code+4-grid)<<16)+(phase>>1)-4096;
                            dt=span(q,grid)+(phase&1);
                            sign=!sign;
                        }else{
                            dt=get(&r,42);
                            sign=(unsigned)get(&r,1);
                        }
                    }else{
                        dt=get(&r,db);
                        if(grid){
                            if(dt>nbin)return -1;
                            if(dt){
                                unsigned q=centers[dt-1]*4096+(unsigned)get(&r,12)-2048;
                                if(!q||q>=(1u<<20))return -1;
                                dt=span(q,grid)+get(&r,1);
                            }else dt=get(&r,42);
                        }
                        sign=alt?!sign:(unsigned)get(&r,1);
                    }
                    at+=dt;
                    if(!dt||at>=hi)return -1;
                }
                unsigned j=get(&r,wb);
                if(j>=nw)return -1;
                const entry *e=dict+j;
                unsigned a=e->lo+((unsigned)get(&r,e->nb)<<e->shift);
                uint64_t born=epoch+get(&r,age);
                if(r.bad||a>32767+sign||born>UINT32_MAX)return -1;
                out[i]=(ps_domain){at,(int16_t)(sign?-(int)a:(int)a),(uint16_t)e->width,(uint32_t)born};
            }
            return r.p==r.end&&!r.acc?(int)n:-1;
        }
        bytes--;
    }else if(version!=2)return -1;
    if(bytes%14||bytes/14>PS_DOMAIN_LIMIT)return -1;
    for(unsigned i=0;i<bytes/14;i++,p+=14){
        uint64_t at=0;
        for(int j=5;j>=0;j--)at=(at<<8)|p[j];
        if(at<lo||at>=hi||(i&&at<=out[i-1].at))return -1;
        uint32_t born=0;
        for(int j=13;j>=10;j--)born=(born<<8)|p[j];
        out[i]=(ps_domain){at,(int16_t)(p[6]+256*p[7]),(uint16_t)(p[8]+256*p[9]),born};
    }
    return (int)(bytes/14);
}
