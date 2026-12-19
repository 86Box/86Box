/* SPDX-License-Identifier: GPL-2.0-or-later
 * WD-style MFM and IBM Endec RLL(2,7). One bounded record at a time.
 * This models the serializer and separator, independent of host bus.
 */
#include "ps_codec.h"
#include <string.h>

enum {
    MFM_ID = 14, MFM_DATA = MFM_ID+7+3+4+12,
    RLL_ID = 3+15, RLL_DATA = RLL_ID+8+3+3+3+15,
    DATA_LEN = 1+PS_CODEC_SECTOR_BYTES+2,
    MFM_BYTES = MFM_DATA+1+DATA_LEN+3+15,
    RLL_BYTES = RLL_DATA+1+DATA_LEN+3+15,
    MFM_MARK = 0x4489, RLL_MARK = 0x1008
};

unsigned ps_codec_profile(const char *name)
{
    static const char *const mfm[]={
        "seagate-st506","seagate-st506-early","seagate-st412","seagate-st225",
        "seagate-st251","miniscribe-4020","miniscribe-8425"
    };
    if (!name) return 0;
    for (unsigned i=0;i<sizeof mfm/sizeof *mfm;i++)
        if (!strcmp(name,mfm[i])) return PS_CODEC_MFM;
    return !strcmp(name,"seagate-st3120a") ? PS_CODEC_RLL27 : 0;
}

unsigned ps_codec_cells(unsigned codec)
{
    return codec==PS_CODEC_MFM ? MFM_BYTES*16 : codec==PS_CODEC_RLL27 ? RLL_BYTES*16 : 0;
}

unsigned ps_codec_data_offset(unsigned codec)
{
    return codec==PS_CODEC_MFM ? (MFM_DATA+2)*16 : codec==PS_CODEC_RLL27 ? (RLL_DATA+2)*16 : 0;
}

/* Non-reflected CRC-16, x^16+x^12+x^5+1, MSB first. */
static unsigned crc16(unsigned crc,const uint8_t *p,unsigned n)
{
    /* Image of each high octet advanced by eight clocks. */
#define RESIDUE(x) (((x)<<12 ^ (x)<<5 ^ (x)) & 0xffff)
#define ENTRY(i) RESIDUE(((i)^((i)>>4)))
#define ROW(i) ENTRY(i), ENTRY(i+1), ENTRY(i+2), ENTRY(i+3), ENTRY(i+4), ENTRY(i+5), ENTRY(i+6), ENTRY(i+7)
    static const uint16_t table[256]={
        ROW(0),ROW(8),ROW(16),ROW(24),ROW(32),ROW(40),ROW(48),ROW(56),
        ROW(64),ROW(72),ROW(80),ROW(88),ROW(96),ROW(104),ROW(112),ROW(120),
        ROW(128),ROW(136),ROW(144),ROW(152),ROW(160),ROW(168),ROW(176),ROW(184),
        ROW(192),ROW(200),ROW(208),ROW(216),ROW(224),ROW(232),ROW(240),ROW(248)
    };
#undef ROW
#undef ENTRY
#undef RESIDUE
    while (n--) crc=(uint16_t)((crc<<8)^table[(crc>>8)^*p++]);
    return crc;
}

static void seal(uint8_t *p,unsigned bytes,unsigned seed)
{
    unsigned v=crc16(seed,p,bytes);
    p[bytes]=(uint8_t)(v>>8);
    p[bytes+1]=(uint8_t)v;
}

static unsigned header(unsigned codec,uint32_t lba,unsigned heads,unsigned spt,uint8_t *id)
{
    const int mfm=codec==PS_CODEC_MFM;
    if (!heads) heads=4;
    if (!spt) spt=mfm ? 17 : 26;
    if (heads>256 || spt>255) return 0;
    unsigned cylinder=lba/spt/heads,head=lba/spt%heads,sector=lba%spt+1;
    unsigned n=0,seed=0xffff;
    /* Address translated beyond this physical ID format. Preserve the
     * lower fields and protect overflow bits in the ID check as an
     * emulator extension. Native geometry uses the standard initial CRC. */
    unsigned extra=cylinder>>(mfm ? 10 : 16);
    if (extra || (mfm && head>7)) {
        uint8_t ext[]={(uint8_t)(extra>>16),(uint8_t)(extra>>8),(uint8_t)extra,
                       (uint8_t)(mfm ? head>>3 : 0)};
        seed=crc16(seed,ext,sizeof ext);
    }
    id[n++]=mfm ? 0xa1 : 0x4b;
    id[n++]=(uint8_t)(mfm ? 0xfe^((cylinder>>8)&3) : 0xfe);
    if (!mfm) id[n++]=(uint8_t)(cylinder>>8);
    id[n++]=(uint8_t)cylinder;
    id[n++]=(uint8_t)(mfm ? 0x20|(head&7) : head);
    id[n++]=(uint8_t)sector;
    seal(id,n,seed);
    return n+2;
}

static void mark(uint8_t *cells,unsigned value)
{
    for (unsigned i=0;i<16;i++) cells[i]=(uint8_t)((value>>(15-i))&1);
}

/* Clock recovery can shift the ID and data fields independently near
 * write splices. Search within one serialized byte on either side. */
static const uint8_t *sync_field(const uint8_t *cells,unsigned expected,unsigned value)
{
    unsigned word=0;
    for (unsigned j=expected*16-16;j<expected*16+32;j++) {
        word=((word<<1)|cells[j])&0xffff;
        if (j>=expected*16-1 && word==value) return cells+j+1;
    }
    return NULL;
}

/* Four data bits plus the preceding bit select eight alternating clock
 * and data cells. Each clock is present iff its adjacent data bits are 0.
 * The table is byte-oriented to permit unaligned I/O on either endian. */
#define PAIR(x) !((x)&3), ((x)&1)
#define NIBBLE(x) {PAIR((x)>>3), PAIR((x)>>2), PAIR((x)>>1), PAIR(x)}
#define EIGHT(x) NIBBLE(x), NIBBLE(x+1), NIBBLE(x+2), NIBBLE(x+3), \
                 NIBBLE(x+4), NIBBLE(x+5), NIBBLE(x+6), NIBBLE(x+7)
static const uint8_t mfm_cells[32][8]={EIGHT(0),EIGHT(8),EIGHT(16),EIGHT(24)};
#undef EIGHT
#undef NIBBLE
#undef PAIR

static void mfm_write(uint8_t *cells,const uint8_t *p,unsigned n,unsigned previous)
{
    for (unsigned i=0;i<n;i++,cells+=16) {
        const unsigned byte=p[i];
        memcpy(cells,mfm_cells[(previous<<4)|(byte>>4)],8);
        memcpy(cells+8,mfm_cells[byte&31],8);
        previous=byte&1;
    }
}

static unsigned mfm_nibble(const uint8_t *cells)
{
#if defined(_WIN32) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
    /* Each odd-indexed byte contributes 8, 4, 2 or 1 to the top byte.
       Valid cells cannot carry between bytes. Non-binary cells are
       rejected by the full comparison in mfm_read. */
    uint64_t word;
    memcpy(&word,cells,sizeof word);
    return (unsigned)((word*UINT64_C(0x0008000400020001))>>56)&15;
#else
    return ((cells[1]<<3)|(cells[3]<<2)|(cells[5]<<1)|cells[7])&15;
#endif
}

static int mfm_read(const uint8_t *cells,uint8_t *p,unsigned n)
{
    unsigned previous=1; /* A1 ends in a one */
    for (unsigned i=0;i<n;i++,cells+=16) {
        unsigned high=mfm_nibble(cells);
        unsigned low=mfm_nibble(cells+8);
        /* Compare all 16 cells, including malformed values outside 0/1. */
        if (memcmp(cells,mfm_cells[(previous<<4)|high],8) ||
            memcmp(cells+8,mfm_cells[((high&1)<<4)|low],8)) return 0;
        p[i]=(uint8_t)((high<<4)|low);
        previous=low&1;
    }
    return 1;
}

/* A1 F8 precedes both WD ECC and the earlier CRC16 fixture.
 * The controller handles ECC. Recover data bits even when a short burst
 * has disturbed the corresponding MFM clock bits. */
void ps_codec_long_encode(uint8_t *cells,const uint8_t *sector,const uint8_t check[4])
{
    uint8_t block[1+512+4]={0xf8};
    memcpy(block+1,sector,512);memcpy(block+513,check,4);
    mfm_write(cells+(MFM_DATA+1)*16,block,sizeof block,1);
}
static void long_read(const uint8_t *cells,uint8_t *out,unsigned count)
{
    for(unsigned i=0;i<count;i++,cells+=16){
        unsigned value=0;
        for(unsigned j=0;j<8;j++)value=(value<<1)|cells[j*2+1];
        out[i]=(uint8_t)value;
    }
}

int ps_codec_long_decode(const uint8_t *cells,uint8_t *sector,uint8_t check[4])
{
    const uint8_t *start=sync_field(cells,MFM_DATA,MFM_MARK);
    uint8_t dam;
    if(!start||!mfm_read(start,&dam,1))return -1;
    if(dam!=0xf8)return -1;
    start+=16;
    long_read(start,sector,PS_CODEC_SECTOR_BYTES);
    long_read(start+PS_CODEC_SECTOR_BYTES*16,check,4);
    return 1;
}

/* IBM (2,7) prefix code. A 4-bit lookahead spans adjacent input bytes.
 * Each data bit consumes two clock cells on average and per codeword. */
struct codeword { uint8_t bits,data,cell[8]; };
static const struct codeword codes[]={
    {2,3,{1,0,0,0}}, {2,2,{0,1,0,0}},
    {3,0,{0,0,0,1,0,0}}, {3,2,{1,0,0,1,0,0}}, {3,3,{0,0,1,0,0,0}},
    {4,2,{0,0,1,0,0,1,0,0}}, {4,3,{0,0,0,0,1,0,0,0}},
    {0,0,{0}} /* invalid prefix */
};

static void rll_write(uint8_t *cells,const uint8_t *p,unsigned n,unsigned span)
{
    static const unsigned index[]={2,2,5,6,3,3,4,4,1,1,1,1,0,0,0,0};
    /* Eight source bits always identify two complete symbols. For each
       possible first symbol, replicate the second symbol's prefix table
       over the remaining 0, 1 or 2 bits of lookahead. */
#define ONE(x) (x)
#define TWO(x) ONE(x),ONE(x)
#define FOUR(x) TWO(x),TWO(x)
#define SECOND(i,R) R(i*8+2),R(i*8+2),R(i*8+5),R(i*8+6),R(i*8+3),R(i*8+3),R(i*8+4),R(i*8+4), \
                    R(i*8+1),R(i*8+1),R(i*8+1),R(i*8+1),R(i*8),R(i*8),R(i*8),R(i*8)
    static const uint8_t pairs[256]={
        SECOND(2,TWO),SECOND(5,ONE),SECOND(6,ONE),SECOND(3,TWO),
        SECOND(4,TWO),SECOND(1,FOUR),SECOND(0,FOUR)
    };
#undef SECOND
#undef FOUR
#undef TWO
#undef ONE
    unsigned acc=0,bits=0;
    while (n || bits>=8) {
        if (bits<8) {
            acc=(acc<<8)|*p++;
            bits+=8;
            --n;
        }
        unsigned pair=pairs[(acc>>(bits-8))&255];
        const struct codeword *a=codes+(pair>>3),*b=codes+(pair&7);
        unsigned used=a->bits+b->bits;
        memcpy(cells,a->cell,8);
        memcpy(cells+2*a->bits,b->cell,8);
        cells+=2*used;span-=2*used;bits-=used;
    }
    /* Zero-extend across the CRC boundary into the postamble. Terminate
     * with complete filler symbols so the next mark stays cell aligned. */
    while (bits) {
        unsigned key=bits>=4 ? acc>>(bits-4) : acc<<(4-bits);
        const struct codeword *w=codes+index[key&15];
        unsigned len=w->bits*2;
        /* There are at least 18 bytes of postamble in both records.
         * Store a full word and let the next symbol overwrite padding.
         * The final filler loop below stores only the exact length. */
        memcpy(cells,w->cell,8);
        cells+=len;span-=len;
        bits=bits>w->bits ? bits-w->bits : 0;
    }
    /* Remaining span is even and contains at least two postamble bytes. */
    while (span) {
        const struct codeword *w=codes+(span==4 || span==8 ? 1 : 2);
        unsigned len=w->bits*2;
        memcpy(cells,w->cell,len);
        cells+=len;span-=len;
    }
}

static int rll_read(const uint8_t *cells,uint8_t *p,unsigned n)
{
    unsigned acc=0,bits=0;
    while (n) {
        /* 0010 is the sole shared prefix. Cell six distinguishes its two
         * continuations. All other symbols ignore this bit in the key. */
        static const uint8_t prefix[32]={6,6,2,2,4,5,7,7,1,1,7,7,7,7,7,7,
                                         0,0,3,3,7,7,7,7,7,7,7,7,7,7,7,7};
        uint64_t actual,expected,mask;
        memcpy(&actual,cells,8);
#if defined(_WIN32) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
        /* Gather bits from cells 0,1,2,3,5 into the high byte with a
           weighted sum. The exact masked comparison still follows. */
        unsigned key=(unsigned)(((actual&UINT64_C(0x0000010001010101))*UINT64_C(0x1008040200010000))>>56);
#else
        unsigned key=(cells[0]<<4)|(cells[1]<<3)|(cells[2]<<2)|(cells[3]<<1)|(cells[5]&1);
#endif
        const struct codeword *w=codes+prefix[key&31];
        unsigned len=w->bits*2;
        /* A final symbol has at least 2 remaining cells and 6 postamble
         * cells available. Check only the cells consumed by this symbol. */
        static const uint8_t masks[5][8]={
            {0},{0},{255,255,255,255},{255,255,255,255,255,255},
            {255,255,255,255,255,255,255,255}
        };
        memcpy(&expected,w->cell,8);
        memcpy(&mask,masks[w->bits],8);
        if (!len || ((actual^expected)&mask)) return 0;
        cells+=len;
        acc=(acc<<w->bits)|w->data;
        bits+=w->bits;
        if (bits>=8) {
            bits-=8;
            *p++=(uint8_t)(acc>>bits);
            --n;
        }
    }
    return 1;
}

unsigned ps_codec_encode_chs(unsigned codec,uint32_t lba,const uint8_t *sector,
                             uint8_t *cells,unsigned capacity,unsigned heads,unsigned spt)
{
    unsigned count=ps_codec_cells(codec);
    if (!count || !cells || !sector || capacity<count) return 0;
    uint8_t id[8],data[1+DATA_LEN];
    unsigned n=header(codec,lba,heads,spt,id);
    if (!n) return 0;
    data[0]=id[0];data[1]=0xf8;
    memcpy(data+2,sector,PS_CODEC_SECTOR_BYTES);
    seal(data,sizeof data-2,0xffff);
    if (codec==PS_CODEC_MFM) {
        uint8_t bytes[MFM_BYTES]={0};
        memcpy(bytes+MFM_ID,id,n);
        memset(bytes+MFM_ID+n+3,0x4e,4);
        memcpy(bytes+MFM_DATA,data,sizeof data);
        memset(bytes+sizeof bytes-15,0x4e,15);
        mfm_write(cells,bytes,sizeof bytes,0);
        mark(cells+MFM_ID*16,MFM_MARK);
        mark(cells+MFM_DATA*16,MFM_MARK);
    } else {
        rll_write(cells,NULL,0,RLL_ID*16);
        mark(cells+RLL_ID*16,RLL_MARK);
        rll_write(cells+(RLL_ID+1)*16,id+1,n-1,(RLL_DATA-RLL_ID-1)*16);
        mark(cells+RLL_DATA*16,RLL_MARK);
        rll_write(cells+(RLL_DATA+1)*16,data+1,DATA_LEN,(RLL_BYTES-RLL_DATA-1)*16);
    }
    return count;
}

/* A flagged ID keeps a valid CRC. This simulation reserves the top bit
 * of the ID head byte. Physical encodings varied by controller. */
int ps_codec_flag(unsigned codec,uint32_t lba,uint8_t *cells,unsigned heads,unsigned spt)
{
    uint8_t id[8];
    unsigned n=header(codec,lba,heads,spt,id);
    if(!n||!cells)return 0;
    id[n-4]|=0x80;seal(id,n-2,0xffff);
    if(codec==PS_CODEC_MFM)mfm_write(cells+(MFM_ID+1)*16,id+1,n-1,1);
    else rll_write(cells+(RLL_ID+1)*16,id+1,n-1,(RLL_DATA-RLL_ID-1)*16);
    return 1;
}

static unsigned read_id(unsigned codec,const uint8_t *cells,unsigned count,uint8_t id[8])
{
    int mfm=codec==PS_CODEC_MFM;
    unsigned at=mfm?MFM_ID:RLL_ID,n=mfm?7:8;
    if(!cells||!ps_codec_cells(codec)||count<at*16+32)return 0;
    const uint8_t *ip=sync_field(cells,at,mfm?MFM_MARK:RLL_MARK);
    /* A final RLL symbol can extend three data bits into the postamble. */
    if(!ip||count-(unsigned)(ip-cells)<(n-1)*16+(mfm?0:6))return 0;
    id[0]=mfm?0xa1:0x4b;
    if(!(mfm?mfm_read(ip,id+1,n-1):rll_read(ip,id+1,n-1)))return 0;
    return n;
}

int ps_codec_header(unsigned fmt,const uint8_t *cells,unsigned count,unsigned heads,
                    unsigned spt,uint32_t *lba)
{
    uint8_t id[8];
    unsigned n=read_id(fmt,cells,count,id);
    if(!n||!lba||heads>256||spt>255||crc16(0xffff,id,n))return 0;
    int mfm=fmt==PS_CODEC_MFM;
    if(!heads)heads=4;
    if(!spt)spt=mfm?17:26;
    unsigned cylinder,head=id[n-4],sector=id[n-3];
    if(mfm){
        if((id[1]&0xfc)!=0xfc||(head&0x78)!=0x20)return 0;
        cylinder=((id[1]^0xfeu)<<8)|id[2];
    }else{
        if(id[1]!=0xfe)return 0;
        cylinder=(id[2]<<8)|id[3];
    }
    /* Above 128 RLL heads the high bit belongs to the head number.
     * The old format cannot distinguish a mark on an aliased low head. */
    int bad=(head&0x80)&&(mfm||head>=heads);
    if(mfm)head&=7;
    else if(bad)head&=0x7f;
    if(head>=heads||!sector||sector>spt)return 0;
    *lba=(cylinder*heads+head)*spt+sector-1;
    return bad?-1:1;
}

int ps_codec_id(unsigned codec,uint32_t lba,const uint8_t *cells,unsigned count,unsigned heads,unsigned spt)
{
    uint32_t found;
    if(!ps_codec_cells(codec)||heads>256||spt>255)return 0;
    int mfm=codec==PS_CODEC_MFM;
    if(!heads)heads=4;
    if(!spt)spt=mfm?17:26;
    if(lba/spt/heads<(mfm?1024u:65536u)&&(!mfm||lba/spt%heads<8)){
        int status=ps_codec_header(codec,cells,count,heads,spt,&found);
        if(status&&found==lba)return status;
        if(mfm||heads<=128)return 0;
    }
    /* Legacy translated LBAs protect overflow in the CRC seed. They
     * can be verified against a known address, not inferred from CHS. */
    uint8_t id[8],expected[8];
    unsigned n=header(codec,lba,heads,spt,expected);
    if(!n||read_id(codec,cells,count,id)!=n)return 0;
    if(!memcmp(expected,id,n))return 1;
    expected[n-4]|=0x80;seal(expected,n-2,0xffff);
    return !memcmp(expected,id,n)?-1:0;
}

int ps_codec_decode_chs(unsigned codec,uint32_t lba,const uint8_t *cells,
                        unsigned count,uint8_t *sector,unsigned heads,unsigned spt)
{
    if (!cells || !sector || !count || count!=ps_codec_cells(codec)) return 0;
    uint8_t data[1+DATA_LEN];
    if (ps_codec_id(codec,lba,cells,count,heads,spt)!=1) return 0;
    int mfm=codec==PS_CODEC_MFM;
    unsigned code=mfm ? MFM_MARK : RLL_MARK;
    const uint8_t *dp=sync_field(cells,mfm ? MFM_DATA : RLL_DATA,code);
    if (!dp) return 0;
    /* Even the latest sync leaves at least 17 bytes of postamble.
     * RLL lookahead may consume three data bits beyond the CRC. */
    data[0]=mfm?0xa1:0x4b;
    if (!(mfm ? mfm_read(dp,data+1,DATA_LEN) : rll_read(dp,data+1,DATA_LEN)) ||
        data[1]!=0xf8 || crc16(0xffff,data,sizeof data)) return 0;
    memcpy(sector,data+2,PS_CODEC_SECTOR_BYTES);
    return 1;
}

unsigned ps_codec_encode(unsigned codec,uint32_t lba,const uint8_t *sector,
                         uint8_t *cells,unsigned capacity)
{
    return ps_codec_encode_chs(codec,lba,sector,cells,capacity,0,0);
}
int ps_codec_decode(unsigned codec,uint32_t lba,const uint8_t *cells,
                    unsigned count,uint8_t *sector)
{
    return ps_codec_decode_chs(codec,lba,cells,count,sector,0,0);
}
