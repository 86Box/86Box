/* SPDX-License-Identifier: GPL-2.0-or-later
 * ECMA-267 clauses 16-21. Included after the stateless channel codec.
 * The file-format predictor stays sector-local. A mounted image provides
 * the adjacent scrambled frames needed for actual outer parity. */
enum { DVD_FRAME=2366, DVD_BITS=PS_DVD_CHANNEL_BITS, DVD_MAP=PS_DVD_CHANNEL_BYTES };
typedef struct {
    uint32_t first;
    unsigned valid, tail, received, recovered, good, physical;
    uint8_t raw[16][DVD_FRAME];
    uint8_t channel[16][DVD_MAP];
    uint8_t sensed[16][DVD_MAP];
    uint8_t data[16][2048];
    uint8_t mask[2064];
} dvd_group;

typedef struct {
    dvd_group group[3]; /* active ECC block and both adjacent blocks */
    uint8_t pi[256][10],po[256][16];
    /* Lower eight bits represent sum+16, high byte is sign inversion. */
    uint16_t dc[65536],decode[131072];
    uint32_t edc_byte[256];
    uint8_t matrix[208][182],erase[208][182];
    unsigned initialized;
} dvd_session;

static dvd_session *dvd_get_session(ps_86o *im)
{
    dvd_session *s=ps_master_cache(im,sizeof(dvd_session));
    if(!s || s->initialized) return s;
    /* G_PO(x) = product of x + alpha^j for j=0..15. Precompute
     * feedback products in the same field as PI and IED. */
    uint8_t g[17]={1};
    for(unsigned j=0;j<16;j++)
        for(unsigned k=j+1;k;k--)
            g[k]^=(uint8_t)product(g[k-1],gf_exp[j]);
    for(unsigned v=0;v<256;v++) {
        const uint8_t symbol=(uint8_t)v;
        s->edc_byte[v]=edc(&symbol,1,1);
        for(unsigned k=0;k<10;k++) s->pi[v][k]=(uint8_t)product(v,pi_gen[k]);
        for(unsigned k=0;k<16;k++) s->po[v][k]=(uint8_t)product(v,g[k+1]);
    }
    for(unsigned w=0;w<65536;w++) {
        balance b={1,0,0};
        integrate(&b,w,16);
        s->dc[w]=(uint16_t)(b.sum+16+(b.level<0 ? 256 : 0));
    }
    for(unsigned k=0;k<COUNT(dvd_inv);k++)
        s->decode[dvd_inv[k]>>8]=(uint16_t)((dvd_inv[k]&255)+1);
    s->initialized=1;
    return s;
}

static uint32_t dvd_edc(const dvd_session *s,const uint8_t *p,unsigned n)
{
    uint32_t r=0;
    for(unsigned i=0;i<n;i++) r=(r<<8)^s->edc_byte[(r>>24)^p[i]];
    return r;
}

/* Return the residual sum in the local NRZI polarity. Flipping the
 * reference sign after a word keeps the next lookup independent of the
 * initial land/pit convention. */
static int dvd_sum(const dvd_session *s,int sum,unsigned word)
{
    unsigned dc=s->dc[word&65535];
    sum+=(int)(dc&255)-16;
    return dc&256 ? -sum : sum;
}

static unsigned dvd_row_index(unsigned s,unsigned r)
{
    return r==12 ? 192+s : 12*s+r;
}

static void dvd_encode_pi(const dvd_session *s,uint8_t *row)
{
    uint8_t rem[11]={0};
    for(unsigned j=0;j<172;j++) {
        const uint8_t *a=s->pi[row[j]^rem[0]];
        for(unsigned k=0;k<10;k++) rem[k]=rem[k+1]^a[k];
    }
    memcpy(row+172,rem,10);
}

static void dvd_encode_po(const dvd_session *s,dvd_group *b)
{
    for(unsigned j=0;j<172;j++) {
        uint8_t rem[17]={0};
        for(unsigned i=0;i<16;i++)
            for(unsigned r=0;r<12;r++) {
                const uint8_t *a=s->po[b->raw[i][182*r+j]^rem[0]];
                for(unsigned k=0;k<16;k++) rem[k]=rem[k+1]^a[k];
            }
        for(unsigned i=0;i<16;i++)
            if(!(b->physical&(1u<<i))) b->raw[i][12*182+j]=rem[i];
    }
    for(unsigned i=0;i<16;i++)
        if(!(b->physical&(1u<<i)))
            for(unsigned r=0;r<13;r++) dvd_encode_pi(s,b->raw[i]+182*r);
}

/* Spread each PO row to the end of one Recording Frame, then write
 * 26 sync frames per sector. Carry EFMPlus state across every sector.
 * SY0 at the block entrance is filled from the preceding block on
 * delivery. Re-anchor the DC objective just after this sync so seeking
 * to a late LBA needs at most one preceding block. */
static void dvd_modulate(const dvd_session *s,dvd_group *b)
{
    int sum=0;
    unsigned state=0;
    for(unsigned i=0;i<16;i++) {
        for(unsigned f=0;f<26;f++) {
            uint8_t *out=b->channel[i]+186*f;
            const uint8_t *in=b->raw[i]+91*f;
            const uint16_t *pair=sync_hi[state>>1][sync_id(f)];
            unsigned sy=pair[0];
            if(i || f) {
                int a=dvd_sum(s,dvd_sum(s,sum,pair[0]),0x11);
                int alt=dvd_sum(s,dvd_sum(s,sum,pair[1]),0x11);
                if(abs(alt)<abs(a)) { sy=pair[1]; a=alt; }
                sum=a;
            }
            write16(out,sy);
            write16(out+2,0x11);
            state=0;
            for(unsigned j=0;j<91;j++) {
                unsigned v=in[j],word=plus[v][state],alt=0;
                if(v<88) alt=plus[v+256][state];
                else if(state==0 || state==3) {
                    const unsigned other=plus[v][3-state];
                    if(joins(read16(out+2+2*j),other&65535)) alt=other;
                }
                int a=dvd_sum(s,sum,word);
                if(alt) {
                    const int x=dvd_sum(s,sum,alt);
                    if(abs(x)<abs(a)) { word=alt; a=x; }
                }
                sum=a;
                write16(out+4+2*j,word);
                state=word>>16;
            }
        }
    }
    b->tail=state>>1;
}

static dvd_group *dvd_block(ps_86o *im,dvd_session *s,uint32_t first)
{
    dvd_group *b=&s->group[(first/16)%3];
    if(b->valid && b->first==first) return b;
    b->valid=b->received=b->recovered=b->good=b->physical=0;
    b->first=first;
    /* All sixteen data frames of an aligned block share a scrambler
     * preset. Padding sectors have their own PSN, IED and EDC. */
    memset(b->mask,0,sizeof b->mask);
    b->mask[3]=(uint8_t)first;
    dvd_scramble(b->mask);
    for(unsigned i=0;i<16;i++) {
        uint8_t frame[2064]={0};
        uint8_t *raw=b->raw[i];
        if(first+i<ps_86o_sectors(im)) {
            int n=ps_86o_read(im,first+i,raw,DVD_FRAME);
            if(n==DVD_FRAME) {
                b->physical|=1u<<i;
                continue;
            }
            if(n!=2048) return NULL;
            memcpy(frame+12,raw,2048);
        }
        const unsigned psn=0x30000+first+i;
        frame[1]=(uint8_t)(psn>>16);
        frame[2]=(uint8_t)(psn>>8);
        frame[3]=(uint8_t)psn;
        parity(frame,6,4,2,ied_coeff);
        uint32_t crc=dvd_edc(s,frame,2060);
        for(unsigned k=0;k<4;k++) frame[2060+k]=(uint8_t)(crc>>(24-8*k));
        for(unsigned j=12;j<2060;j++) frame[j]^=b->mask[j];
        for(unsigned r=0;r<12;r++) memcpy(raw+182*r,frame+172*r,172);
    }
    dvd_encode_po(s,b);
    dvd_modulate(s,b);
    b->valid=1;
    return b;
}

int ps_dvd_master(ps_86o *im,uint32_t lba,uint8_t *packed)
{
    if(!im || !packed || ps_86o_kind(im)!=PS_DVD || lba>=ps_86o_sectors(im)) return 0;
    dvd_session *s=dvd_get_session(im);
    if(!s) return 0;
    dvd_group *b=dvd_block(im,s,lba&~15u);
    if(!b) return 0;
    if(lba && !(lba&15)) {
        dvd_group *prev=dvd_block(im,s,lba-16);
        if(!prev) return 0;
        write16(b->channel[0],sync_hi[prev->tail][0][0]);
    }
    memcpy(packed,b->channel[lba&15],DVD_MAP);
    return DVD_BITS;
}

/* Shortened RS with generator roots alpha^0..alpha^(m-1). Cancel
 * known erasures from the syndrome sequence, solve unknown locations
 * by Berlekamp-Massey, then solve the small Vandermonde system for all
 * magnitudes. Commit only if every syndrome vanishes. */
static unsigned dvd_div(unsigned a,unsigned b)
{
    return a ? gf_exp[255+gf_log[a]-gf_log[b]] : 0;
}

static int dvd_rs(uint8_t *row,const uint8_t *lost,unsigned n,unsigned m)
{
    unsigned pos[16],x[16],count=0;
    for(unsigned i=0;i<n;i++) if(lost[i]) {
        if(count==m) return 0;
        pos[count]=i;
        x[count++]=gf_exp[n-1-i];
    }
    unsigned syn[16],seq[16],any=0;
    for(unsigned k=0;k<m;k++) {
        unsigned v=0;
        for(unsigned j=0;j<n;j++) v=product(v,gf_exp[k])^row[j];
        seq[k]=syn[k]=v;
        any|=v;
    }
    if(!any) return 1;
    for(unsigned i=0;i<count;i++)
        for(unsigned k=0;k+1<m-i;k++) seq[k]=seq[k+1]^product(seq[k],x[i]);
    unsigned loc[17]={1},prior[17]={1},degree=0,shift=1,scale=1;
    for(unsigned k=0;k<m-count;k++) {
        unsigned delta=seq[k];
        for(unsigned j=1;j<=degree;j++) delta^=product(loc[j],seq[k-j]);
        if(!delta) { shift++; continue; }
        unsigned tmp[17];
        memcpy(tmp,loc,sizeof tmp);
        const unsigned factor=dvd_div(delta,scale);
        for(unsigned j=shift;j<=m;j++) loc[j]^=product(factor,prior[j-shift]);
        if(2*degree<=k) {
            degree=k+1-degree;
            scale=delta;
            memcpy(prior,tmp,sizeof prior);
            shift=1;
        } else shift++;
    }
    if(count+2*degree>m) return 0;
    const unsigned target=count+degree;
    for(unsigned j=0;j<n && count<target;j++) {
        const unsigned z=gf_exp[n-1-j];
        unsigned v=1;
        for(unsigned k=1;k<=degree;k++) v=product(v,z)^loc[k];
        if(!v && !lost[j]) { pos[count]=j; x[count++]=z; }
    }
    if(!count || count!=target) return 0;
    unsigned a[16][17];
    for(unsigned j=0;j<count;j++) {
        unsigned v=1;
        for(unsigned k=0;k<count;k++) {
            a[k][j]=v;
            v=product(v,x[j]);
        }
        a[j][count]=syn[j];
    }
    /* Distinct evaluation points imply all leading minors are nonzero. */
    for(unsigned j=0;j<count;j++) {
        if(!a[j][j]) return 0;
        const unsigned inv=dvd_div(1,a[j][j]);
        for(unsigned k=j;k<=count;k++) a[j][k]=product(a[j][k],inv);
        for(unsigned i=0;i<count;i++) if(i!=j && a[i][j]) {
            const unsigned v=a[i][j];
            for(unsigned k=j;k<=count;k++) a[i][k]^=product(v,a[j][k]);
        }
    }
    for(unsigned j=0;j<count;j++) {
        unsigned v=a[j][count];
        for(unsigned k=0;k<m;k++) {
            syn[k]^=v;
            v=product(v,x[j]);
        }
    }
    for(unsigned k=0;k<m;k++) if(syn[k]) return 0;
    for(unsigned j=0;j<count;j++) row[pos[j]]^=(uint8_t)a[j][count];
    return 1;
}

static int dvd_fetch(ps_86o *im,dvd_session *s,uint32_t lba,uint8_t **out)
{
    dvd_group *b=dvd_block(im,s,lba&~15u);
    if(!b) return 0;
    const unsigned i=lba&15;
    if(lba>=ps_86o_sectors(im)) {
        *out=b->channel[i];
        return 1;
    }
    *out=b->sensed[i];
    if(!(b->received&(1u<<i))) {
        if(ps_master_sensed(im,lba,*out)!=DVD_BITS) return 0;
        b->received|=1u<<i;
    }
    return 1;
}

/* The next sync's first bit resolves the preceding symbol, even
 * across an ECC boundary. The last sector uses a virtual lead-out. */
static int dvd_demodulate(ps_86o *im,dvd_session *s,dvd_group *b,unsigned i)
{
    uint8_t *p=NULL;
    const uint32_t lba=b->first+i;
    if(!dvd_fetch(im,s,lba,&p)) return 0;
    unsigned after=sync_hi[b->tail][0][0];
    if(i<15 || lba+1<ps_86o_sectors(im)) {
        uint8_t *next=NULL;
        if(!dvd_fetch(im,s,lba+1,&next)) return 0;
        after=read16(next);
    }
    for(unsigned f=0;f<26;f++) {
        const unsigned r=dvd_row_index(i,f/2);
        unsigned w=read16(p+186*f);
        const uint16_t *pair=sync_hi[w>>15][sync_id(f)];
        const int valid=(w==pair[0] || w==pair[1]) && read16(p+186*f+2)==0x11;
        for(unsigned j=0;j<91;j++) {
            unsigned off=186*f+4+2*j;
            unsigned next=off+2==DVD_MAP ? after : read16(p+off+2);
            unsigned k=91*(f&1)+j;
            unsigned sym=s->decode[(read16(p+off)<<1)|!!(next&0x8008)];
            s->matrix[r][k]=(uint8_t)(sym ? sym-1 : 0);
            s->erase[r][k]=(uint8_t)(!sym || !valid);
        }
    }
    return 1;
}

static int dvd_extract(dvd_session *s,dvd_group *b,unsigned i)
{
    uint8_t frame[2064];
    for(unsigned j=0;j<12;j++) memcpy(frame+j*172,s->matrix[12*i+j],172);
    const uint32_t psn=0x30000+b->first+i;
    if(frame[1]!=(uint8_t)(psn>>16) || frame[2]!=(uint8_t)(psn>>8) ||
       frame[3]!=(uint8_t)psn) return 0;
    for(unsigned j=12;j<2060;j++) frame[j]^=b->mask[j];
    if(dvd_edc(s,frame,2064)) return 0;
    memcpy(b->data[i],frame+12,2048);
    b->good|=1u<<i;
    return 1;
}

static void dvd_repair_block(dvd_session *s)
{
    uint8_t failed[208];
    for(unsigned i=0;i<208;i++)
        failed[i]=(uint8_t)!dvd_rs(s->matrix[i],s->erase[i],182,10);
    /* A failed PI line is an erasure in every PO column. Known channel
     * erasures can be more selective when too many PI lines are bad. */
    for(unsigned j=0;j<172;j++) {
        uint8_t col[208],lost[208];
        for(unsigned i=0;i<208;i++) {
            col[i]=s->matrix[i][j];
            lost[i]=(uint8_t)(failed[i] && s->erase[i][j]);
        }
        if(!dvd_rs(col,failed,208,16) && !dvd_rs(col,lost,208,16)) continue;
        for(unsigned i=0;i<208;i++) {
            s->matrix[i][j]=col[i];
            s->erase[i][j]=0;
        }
    }
    for(unsigned i=0;i<192;i++)
        if(failed[i]) dvd_rs(s->matrix[i],s->erase[i],182,10);
}

unsigned ps_dvd_recover(ps_86o *im,uint32_t lba,uint8_t *out,unsigned bytes)
{
    if(!im || !out || ps_86o_kind(im)!=PS_DVD || lba>=ps_86o_sectors(im)) return 0;
    dvd_session *s=dvd_get_session(im);
    if(!s) return 0;
    dvd_group *b=dvd_block(im,s,lba&~15u);
    if(!b) return 0;
    const unsigned i=lba&15;
    if(b->physical&(1u<<i)) {
        /* Raw Recording Frame consumers explicitly request the channel
         * symbols, including the original parity, before correction. */
        if(bytes!=DVD_FRAME || !dvd_demodulate(im,s,b,i)) return 0;
        for(unsigned r=0;r<13;r++)
            if(memchr(s->erase[dvd_row_index(i,r)],1,182)) return 0;
        for(unsigned r=0;r<13;r++)
            memcpy(out+182*r,s->matrix[dvd_row_index(i,r)],182);
        return DVD_FRAME;
    }
    if(bytes!=2048) return 0;
    if(!b->recovered) {
        int damage=0;
        for(unsigned j=0;j<16;j++) {
            if(!dvd_demodulate(im,s,b,j)) return 0;
            if(!(b->physical&(1u<<j)) && !dvd_extract(s,b,j)) damage=1;
        }
        if(damage) {
            dvd_repair_block(s);
            for(unsigned j=0;j<16;j++)
                if(!((b->good|b->physical)&(1u<<j))) dvd_extract(s,b,j);
        }
        b->recovered=1;
    }
    if(!(b->good&(1u<<i))) return 0;
    memcpy(out,b->data[i],2048);
    return 2048;
}
