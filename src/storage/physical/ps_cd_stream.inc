/* SPDX-License-Identifier: GPL-2.0-or-later
 * Streaming ECMA-130 CIRC and EFM. Included after the optical channel
 * primitives. Absolute frame indices never wrap at sector boundaries.
 */
#include "ps_master.h"

enum { CDS_CACHE=32, CDS_ANCHOR=8, CDS_F=98, CDS_N=PS_CD_CHANNEL_BYTES };

typedef struct {
    int32_t lba;
    unsigned present, has_input, has_q, has_bits, has_f2, sub_error;
    uint8_t input[2352], pw[96], q[CDS_F][28], bits[CDS_N];
    balance end;
    uint8_t received[CDS_F][32], received_pw[96], checked[CDS_F][32];
    uint32_t erased[CDS_F], missing[CDS_F];
    uint8_t has_c1[CDS_F];
} cds_page;

typedef struct {
    /* Per-symbol update for each possible predecessor. A packed
     * choice contains its three merge bits and the signed DSV delta. */
    uint8_t ready, count;
    int8_t delta[4], sign[4];
    uint8_t bridge[4];
} cds_options;

typedef struct {
    unsigned initialized;
    uint16_t inverse[16384];
    cds_options plans[22][258];
    cds_page page[CDS_CACHE];
} cds_cache;

static cds_cache *cds_context(ps_86o *im)
{
    cds_cache *c=ps_master_cache(im,sizeof(cds_cache));
    if(c && !c->initialized) {
        for(unsigned k=0;k<256;k++) c->inverse[efm[k]]=(uint16_t)(k+1);
        c->initialized=1;
    }
    return c;
}

static cds_page *cds_slot(cds_cache *c,int32_t lba)
{
    cds_page *p=&c->page[(uint32_t)lba%CDS_CACHE];
    if(!p->present || p->lba!=lba) {
        memset(p,0,sizeof(*p));
        p->lba=lba;
        p->present=1;
    }
    return p;
}

static int cds_input(cds_page *p,ps_86o *im)
{
    if(p->has_input) return 1;
    if(p->lba>=0 && (uint32_t)p->lba<ps_86o_sectors(im)) {
        const uint32_t lba=(uint32_t)p->lba;
        uint8_t data[2448];
        int bytes=ps_86o_read(im,lba,data,sizeof data);
        if(bytes!=2048 && bytes!=2352 && bytes!=2448) return 0;
        if(bytes==2048) cd_frame(p->input,data,lba);
        else memcpy(p->input,data,2352);
        if(!memcmp(p->input,cd_sync,12)) cd_scramble(p->input);
        if(bytes==2448) memcpy(p->pw,data+2352,96);
        else {
            ps_86o_track t={0};
            const unsigned tracks=ps_86o_tracks(im);
            for(unsigned k=0;k<tracks;k++) {
                ps_86o_track next;
                if(!ps_86o_track_get(im,k,&next)) return 0;
                if(next.first_lba>lba && next.first_lba-lba>next.pregap) break;
                t=next;
            }
            if(!t.number) return 0;
            subcode(p->pw,lba,t.number,t.control,p->lba-(int32_t)t.first_lba);
        }
    }
    /* Beyond the recorded extents the delay lines are filled/drained
     * with zero F1 frames. Never borrow data from the other disc end. */
    p->has_input=1;
    return 1;
}

/* First delay and C2. The source() permutation already accounts for
 * byte swapping and the two-frame delay, modulo 98. Select the actual
 * previous sector for the leading two delayed groups. */
static int cds_q(cds_cache *c,ps_86o *im,int32_t lba)
{
    cds_page *p=cds_slot(c,lba);
    if(p->has_q) return 1;
    cds_page *prev=cds_slot(c,lba-1);
    if(!cds_input(prev,im) || !cds_input(p,im)) return 0;
    for(unsigned f=0;f<CDS_F;f++) {
        for(unsigned j=0;j<28;j++) {
            if(j>=12 && j<16) continue;
            const cds_page *src=(j<12 && f<2) ? prev : p;
            p->q[f][j]=src->input[source(f,j)];
        }
        parity(p->q[f],28,12,4,c2_coeff);
    }
    p->has_q=1;
    return 1;
}

/* The previous word's trailing zero count and whether its last two
 * edges were 11T apart determine all legal merge candidates. Compute
 * this small table lazily. Test the actual 24-bit history on first use
 * so the accidental sync prohibition is identical to Annex E. */
static int cds_write(cds_cache *c,balance *b,uint8_t *packed,unsigned at,unsigned symbol)
{
    const unsigned word=symbol==256 ? 0x0801 : symbol==257 ? 0x0012 : efm[symbol];
    unsigned zeros=0;
    while(zeros<11 && !(b->history&(1u<<zeros))) zeros++;
    if(zeros>10) return 0;
    const unsigned prev11=((b->history>>zeros)&0xfff)==0x801;
    cds_options *plan=&c->plans[2*zeros+prev11][symbol];
    if(!plan->ready) {
        static const unsigned choices[]={4,2,1,0};
        for(unsigned i=0;i<4;i++) {
            unsigned v=(choices[i]<<14)|word, history=b->history;
            int sign=1, delta=0, ok=1;
            for(int j=16;j>=0;j--) {
                unsigned bit=(v>>j)&1;
                if(bit && (history&3)) { ok=0; break; }
                history=(history<<1)|bit;
                if(!(history&0x7ff) || (history&0xffffff)==CD_SYNC) { ok=0; break; }
                if(bit) sign=-sign;
                delta+=sign;
            }
            if(ok) {
                unsigned n=plan->count++;
                plan->bridge[n]=(uint8_t)choices[i];
                plan->sign[n]=(int8_t)sign;
                plan->delta[n]=(int8_t)delta;
            }
        }
        plan->ready=1;
    }
    if(!plan->count) return 0;
    unsigned choice=0;
    int cost=abs(b->sum+b->level*plan->delta[0]);
    for(unsigned i=1;i<plan->count;i++) {
        int n=abs(b->sum+b->level*plan->delta[i]);
        if(n<cost) { cost=n; choice=i; }
    }
    unsigned pattern=((unsigned)plan->bridge[choice]<<14)|word;
    b->sum+=b->level*plan->delta[choice];
    b->level*=plan->sign[choice];
    b->history=(b->history<<17)|pattern;
    unsigned v=pattern<<(7-(at&7));
    uint8_t *p=packed+(at>>3);
    p[0]|=(uint8_t)(v>>16);
    p[1]=(uint8_t)(v>>8);
    p[2]=(uint8_t)v;
    return 1;
}

static int cds_generate(cds_cache *c,ps_86o *im,cds_page *p,balance b)
{
    const int32_t lba=p->lba;
    /* Q(t-4j) feeds C1 symbol j. Frame -1 supplies delayed even
     * symbols to frame 0, including the previous C1 check symbols. */
    if(!cds_q(c,im,lba-2) || !cds_q(c,im,lba-1) || !cds_q(c,im,lba)) return 0;
    const cds_page *src[3]={cds_slot(c,lba-2),cds_slot(c,lba-1),p};
    uint8_t rows[2][32];
    unsigned at=0;
    memset(p->bits,0,sizeof p->bits);
    for(unsigned n=0;n<=CDS_F;n++) {
        uint8_t *row=rows[n&1];
        for(unsigned j=0;j<28;j++) {
            unsigned t=2*CDS_F+n-1-4*j;
            row[j]=src[t/CDS_F]->q[t%CDS_F][j];
        }
        parity(row,32,28,4,c1_coeff);
        if(!n) continue;
        unsigned f=n-1;
        integrate(&b,CD_SYNC,24);
        b.history=CD_SYNC;
        put(p->bits,&at,CD_SYNC,24);
        if(!cds_write(c,&b,p->bits,at,f<2 ? 256+f : p->pw[f-2])) return 0;
        at+=17;
        for(unsigned j=0;j<32;j++) {
            unsigned v=rows[(f+(j&1))&1][j];
            if(j>=28 || (j>=12 && j<16)) v^=255;
            if(!cds_write(c,&b,p->bits,at,v)) return 0;
            at+=17;
        }
        int tail=merge(&b,0,0);
        if(tail<0) return 0;
        put(p->bits,&at,(unsigned)tail,3);
    }
    p->end=b;
    p->has_bits=1;
    return 1;
}

/* Limit first-seek work with absolute DSV checkpoints. Checkpoints
 * affect the DC cost only. CIRC, subcode and the RLL constraint
 * continue through all checkpoints and track boundaries. */
static int cds_master(cds_cache *c,ps_86o *im,uint32_t lba,uint8_t *packed)
{
    balance b={1,0,0};
    for(uint32_t n=lba-lba%CDS_ANCHOR;n<=lba;n++) {
        cds_page *p=cds_slot(c,(int32_t)n);
        if(!p->has_bits && !cds_generate(c,im,p,b)) return 0;
        b=p->end;
        if(n==lba) memcpy(packed,p->bits,CDS_N);
    }
    return PS_CD_CHANNEL_BITS;
}

int ps_cd_master(ps_86o *im,uint32_t lba,uint8_t *packed)
{
    if(!im || !packed || lba>=ps_86o_sectors(im) || ps_86o_kind(im)!=PS_CD) return 0;
    cds_cache *c=cds_context(im);
    return c ? cds_master(c,im,lba,packed) : 0;
}

/* Solve known locations over GF(2^8) using the Vandermonde parity
 * checks. Keep unused equations as a consistency check. */
static int cds_erase(uint8_t *row,unsigned n,uint32_t mask,const unsigned syn[4])
{
    unsigned column[4], count=0;
    for(unsigned j=0;j<n;j++) {
        if(!(mask&(UINT32_C(1)<<j))) continue;
        if(count==4) return 0;
        column[count++]=j;
    }
    unsigned a[4][5];
    for(unsigned i=0;i<4;i++) {
        for(unsigned j=0;j<count;j++) a[i][j]=gf_exp[i*(n-1-column[j])];
        a[i][count]=syn[i];
    }
    for(unsigned p=0;p<count;p++) {
        if(!a[p][p]) return 0;
        unsigned inv=gf_exp[255-gf_log[a[p][p]]];
        for(unsigned j=p;j<=count;j++) a[p][j]=product(a[p][j],inv);
        for(unsigned i=0;i<4;i++) if(i!=p) {
            unsigned factor=a[i][p];
            for(unsigned j=p;j<=count;j++) a[i][j]^=product(a[p][j],factor);
        }
    }
    for(unsigned i=count;i<4;i++) if(a[i][count]) return 0;
    for(unsigned i=0;i<count;i++) row[column[i]]^=(uint8_t)a[i][count];
    return 1;
}

static int cds_correct(uint8_t *row,unsigned n,uint32_t mask)
{
    /* Common clean/single-error fast path. For a known gap, avoid
     * accepting an all-zero word when too few symbols were observed. */
    if(!mask && repair(row,(int)n,4)) return 1;
    unsigned erased=0;
    for(uint32_t m=mask;m;m&=m-1) erased++;
    if(erased>4) return 0;
    unsigned s[4]={0};
    for(unsigned i=0;i<4;i++)
        for(unsigned j=0;j<n;j++) s[i]=product(s[i],gf_exp[i])^row[j];
    if(mask) {
        if(cds_erase(row,n,mask,s)) return 1;
        /* One unknown error plus at most two erasures fits the four
         * check symbols. This rare branch tries each remaining site. */
        if(erased<=2) for(unsigned j=0;j<n;j++) {
            uint32_t bit=UINT32_C(1)<<j;
            if(!(mask&bit) && cds_erase(row,n,mask|bit,s)) return 1;
        }
        return 0;
    }

    /* Two unknown error locations x,y. The syndrome sequence obeys
     * S(k+2)=(x+y)S(k+1)+xy S(k). Solve both recurrences, then find
     * the two roots among actual symbol positions of the shortened code. */
    unsigned det=product(s[1],s[1])^product(s[0],s[2]);
    if(!det) return 0;
    unsigned inv=gf_exp[255-gf_log[det]];
    unsigned sum=product(inv,product(s[1],s[2])^product(s[0],s[3]));
    unsigned xy=product(inv,product(s[1],s[3])^product(s[2],s[2]));
    unsigned roots=0;
    for(unsigned j=0;j<n;j++) {
        unsigned x=gf_exp[n-1-j];
        if(product(x,x^sum)==xy) {
            mask|=UINT32_C(1)<<j;
            roots++;
        }
    }
    return roots==2 && cds_erase(row,n,mask,s);
}

static int cds_f2(cds_cache *c,ps_86o *im,cds_page *p)
{
    if(p->has_f2) return 1;
    uint8_t signal[CDS_N];
    uint32_t lba=(uint32_t)p->lba;
    int bits=lba<ps_86o_sectors(im) ? ps_master_sensed(im,lba,signal) :
                                     cds_master(c,im,lba,signal);
    if(bits!=PS_CD_CHANNEL_BITS) return 0;
    for(unsigned f=0;f<CDS_F;f++) {
        unsigned first=588*f;
        if(get(signal,first,24)!=CD_SYNC) {
            /* The PLL can free-run to the next expected frame. */
            p->erased[f]=UINT32_MAX;
            p->sub_error=1;
            continue;
        }
        unsigned ctrl=get(signal,first+27,14);
        if(f<2) {
            if(ctrl!=(f?0x0012:0x0801)) p->sub_error=1;
        } else {
            unsigned v=c->inverse[ctrl];
            if(!v) p->sub_error=1;
            p->received_pw[f-2]=(uint8_t)(v-1);
        }
        for(unsigned j=0;j<32;j++) {
            unsigned k=first+44+17*j;
            const uint8_t *a=signal+(k>>3);
            unsigned w=((unsigned)a[0]<<16)|((unsigned)a[1]<<8)|a[2];
            unsigned v=c->inverse[(w>>(10-(k&7)))&16383];
            if(!v) p->erased[f]|=UINT32_C(1)<<j;
            p->received[f][j]=(uint8_t)(v-1);
        }
    }
    p->has_f2=1;
    return 1;
}

static void cds_c1(cds_page **pages,unsigned f)
{
    cds_page *p=pages[f/CDS_F];
    unsigned at=f%CDS_F;
    if(p->has_c1[at]) return;
    uint8_t *row=p->checked[at];
    uint32_t lost=0;
    for(unsigned j=0;j<32;j++) {
        unsigned n=f+1-(j&1);
        const cds_page *r=pages[n/CDS_F];
        lost|=r->erased[n%CDS_F]&(UINT32_C(1)<<j);
        row[j]=r->received[n%CDS_F][j]^((j>=28 || (j>=12 && j<16))?255:0);
    }
    /* A whole missing frame erases alternate symbols of adjacent C1
     * words. C2 can still correct them after the four-frame unshuffle. */
    if(!cds_correct(row,32,lost)) p->missing[at]=lost ? lost : UINT32_MAX;
    p->has_c1[at]=1;
}

unsigned ps_cd_recover(ps_86o *im,uint32_t lba,uint8_t *out,unsigned bytes)
{
    if(!im || !out || lba>=ps_86o_sectors(im) || ps_86o_kind(im)!=PS_CD ||
       (bytes!=2048 && bytes!=2352 && bytes!=2448)) return 0;
    cds_cache *c=cds_context(im);
    if(!c) return 0;
    cds_page *pages[3];
    for(unsigned j=0;j<3;j++) {
        pages[j]=cds_slot(c,(int32_t)lba+(int32_t)j);
        if(!cds_f2(c,im,pages[j])) return 0;
    }
    if(bytes==2448 && pages[0]->sub_error) return 0;

    /* With Q rows 0..99, the last delayed symbol is Q(99)[27] at
     * C1(207). Only the first 13 F2 frames of page 2 are needed. */
    for(unsigned f=0;f<=207;f++) cds_c1(pages,f);
    uint8_t raw[2352];
    for(unsigned f=0;f<CDS_F+2;f++) {
        uint8_t q[28];
        uint32_t lost=0;
        for(unsigned j=0;j<28;j++) {
            unsigned n=f+4*j;
            const cds_page *p=pages[n/CDS_F];
            q[j]=p->checked[n%CDS_F][j];
            lost|=p->missing[n%CDS_F]&(UINT32_C(1)<<j);
        }
        if(!cds_correct(q,28,lost)) return 0;
        for(unsigned j=0;j<28;j++)
            if((j<12 && f>=2) || (j>=16 && f<CDS_F))
                raw[source(f,j)]=q[j];
    }
    if(!memcmp(raw,cd_sync,12)) cd_scramble(raw);
    if(bytes==2048) {
        if(memcmp(raw,cd_sync,12) || raw[15]!=1 || edc(raw,2068,0)) return 0;
        memcpy(out,raw+16,2048);
    } else {
        memcpy(out,raw,2352);
        if(bytes==2448) memcpy(out+2352,pages[0]->received_pw,96);
    }
    return bytes;
}
