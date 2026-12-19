/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_codec.h"
#include "ps_flux.h"
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) {fprintf(stderr,"codec check at %d: %s\n",__LINE__,#x);return 1;} } while(0)
static uint8_t raw[PS_CODEC_MAX_CELLS],recovered[PS_CODEC_MAX_CELLS];
static uint8_t sector[512],output[512];
static ps_flux_transition transitions[PS_CODEC_MAX_CELLS];

static unsigned word(unsigned at)
{
    unsigned v=0;
    for (unsigned i=0;i<16;i++) v=(v<<1)|raw[at+i];
    return v;
}

static unsigned mfm_bytes(unsigned at)
{
    unsigned v=0;
    for (unsigned i=0;i<16;i++) v=(v<<1)|raw[at+2*i+1];
    return v;
}

static int records(unsigned codec)
{
    const int mfm=codec==PS_CODEC_MFM;
    unsigned n=ps_codec_cells(codec),data=ps_codec_data_offset(codec);
    unsigned id=mfm ? 224 : 288,mark=mfm ? 0x4489 : 0x1008;
    CHECK(n==(mfm?9184:9344) && n<=sizeof raw && data==(mfm?672:832));
    CHECK(!ps_codec_encode(codec,0,sector,raw,n-1));
    CHECK(!ps_codec_encode_chs(codec,0,sector,raw,n,4,256));
    CHECK(!ps_codec_decode(codec,0,raw,n-1,output));
    memset(sector,0,sizeof sector);
    CHECK(ps_codec_encode(codec,0,sector,raw,n)==n);
    CHECK(word(id)==mark && word(data-32)==mark);
    if (mfm) {
        CHECK(mfm_bytes(id+16)==0xfe00 && mfm_bytes(id+48)==0x2001);
        CHECK(mfm_bytes(id+80)==0xbae9 && mfm_bytes(data+8192)==0x5d75);
    } else {
        /* F8 followed by zeros expands to 1000 1000 0100 000100 ... */
        CHECK(word(data-16)==0x8841);
    }
    uint32_t rng=12345;
    for (unsigned sample=0;sample<128;sample++) {
        const uint32_t lba=sample==0?0:sample==1?UINT32_MAX:rng;
        for (unsigned i=0;i<sizeof sector;i++) {
            rng=rng*1664525u+1013904223u;
            sector[i]=sample<4 ? (uint8_t)(sample*85) : (uint8_t)(rng>>24);
        }
        CHECK(ps_codec_encode(codec,lba,sector,raw,n)==n);
        unsigned previous=n;
        for (unsigned j=0;j<n;j++) {
            CHECK(raw[j]<=1);
            if (!raw[j]) continue;
            if (previous!=n) {
                unsigned d=j-previous;
                if (!mfm && (j==id+12 || j==data-32+12)) CHECK(d==9);
                else CHECK(mfm ? (d>=2 && d<=4) : (d>=3 && d<=8));
            }
            previous=j;
        }
        CHECK(ps_codec_decode(codec,lba,raw,n,output));
        CHECK(!memcmp(output,sector,sizeof output));
        CHECK(!ps_codec_decode(codec,lba^1,raw,n,output));
        memset(output,0x55,sizeof output);
        unsigned bad=data+(rng%8192);
        raw[bad]^=1;
        CHECK(!ps_codec_decode(codec,lba,raw,n,output));
        for (unsigned j=0;j<sizeof output;j++) CHECK(output[j]==0x55);
    }
    CHECK(ps_codec_encode_chs(codec,209000,sector,raw,n,12,17)==n);
    CHECK(ps_codec_decode_chs(codec,209000,raw,n,output,12,17));
    CHECK(!ps_codec_decode_chs(codec,209000,raw,n,output,3,17));
    if (mfm) CHECK(!ps_codec_decode_chs(codec,104,raw,n,output,12,17));
    /* Legal transition patterns spliced into a different record must
     * still fail CRC, independently of symbol and clock validation. */
    CHECK(ps_codec_encode(codec,0,sector,raw,n)==n);
    sector[120]^=8;
    CHECK(ps_codec_encode(codec,0,sector,recovered,n)==n);
    memcpy(raw+data+800,recovered+data+800,1280);
    CHECK(!ps_codec_decode(codec,0,raw,n,output));
    CHECK(ps_codec_encode(codec,0,sector,raw,n)==n);
    memmove(raw+5,raw,n-5);
    CHECK(ps_codec_decode(codec,0,raw,n,output));
    raw[id+5+3]^=1;
    CHECK(!ps_codec_decode(codec,0,raw,n,output));
    return 0;
}

static int headers(unsigned codec)
{
    const int mfm=codec==PS_CODEC_MFM;
    unsigned n=ps_codec_cells(codec),partial=ps_codec_data_offset(codec)-96;
    unsigned at=mfm?224:288,heads=mfm?8:16,spt=mfm?17:26;
    uint32_t highest=(mfm?1024u:65536u)*heads*spt-1;
    uint32_t found=UINT32_MAX;
    CHECK(ps_codec_encode_chs(codec,highest,sector,raw,n,heads,spt)==n);
    CHECK(!ps_codec_header(codec,NULL,partial,heads,spt,&found));
    CHECK(!ps_codec_header(codec,raw,partial,heads,spt,NULL));
    CHECK(!ps_codec_header(codec,raw,at+32,heads,spt,&found));
    CHECK(!ps_codec_header(codec,raw,partial,heads-1,spt,&found));
    CHECK(!ps_codec_header(codec,raw,partial,heads,spt-1,&found));
    CHECK(!ps_codec_header(codec,raw,partial,257,spt,&found));
    CHECK(!ps_codec_header(codec,raw,partial,heads,256,&found));
    CHECK(found==UINT32_MAX);
    CHECK(ps_codec_header(codec,raw,partial,heads,spt,&found)==1&&found==highest);
    CHECK(ps_codec_id(codec,found,raw,partial,heads,spt)==1);
    CHECK(!ps_codec_id(codec,found-1,raw,partial,heads,spt));
    CHECK(ps_codec_flag(codec,highest,raw,heads,spt));
    found=0;
    CHECK(ps_codec_header(codec,raw,partial,heads,spt,&found)==-1&&found==highest);
    CHECK(ps_codec_id(codec,highest,raw,n,heads,spt)==-1);
    CHECK(!ps_codec_decode_chs(codec,highest,raw,n,output,heads,spt));
    raw[at+4]^=1;
    CHECK(!ps_codec_header(codec,raw,partial,heads,spt,&found));
    CHECK(ps_codec_encode(codec,0,sector,raw,n)==n);
    CHECK(ps_codec_header(codec,raw,partial,0,0,&found)==1&&found==0);
    /* A valid sync and valid channel symbols with the wrong check bytes.
     * The MFM sector number changes by two so the last data bit agrees.
     * For RLL, replace the entire check field including its boundary. */
    CHECK(ps_codec_encode(codec,2,sector,recovered,n)==n);
    unsigned crc_at=at+(mfm?5:6)*16;
    memcpy(raw+crc_at,recovered+crc_at,48);
    CHECK(!ps_codec_header(codec,raw,partial,0,0,&found)&&found==0);
    CHECK(ps_codec_encode(codec,17,sector,raw,n)==n);
    memmove(raw+16,raw,partial-16);
    CHECK(ps_codec_header(codec,raw,partial,0,0,&found)==1&&found==17);
    CHECK(ps_codec_encode_chs(codec,highest+1,sector,raw,n,heads,spt)==n);
    CHECK(!ps_codec_header(codec,raw,partial,heads,spt,&found));
    CHECK(ps_codec_id(codec,highest+1,raw,partial,heads,spt)==1);
    CHECK(ps_codec_flag(codec,highest+1,raw,heads,spt));
    CHECK(ps_codec_id(codec,highest+1,raw,partial,heads,spt)==-1);
    return 0;
}

static int symbols(unsigned codec)
{
    unsigned n=ps_codec_cells(codec),at=ps_codec_data_offset(codec);
    /* Exercise every repeated-byte symbol and its boundary history.
       Alter one physical cell with a nonbinary value that has the same
       low bit. Prefix extraction alone must never validate this. */
    for (unsigned byte=0;byte<256;byte++) {
        memset(sector,byte,sizeof sector);
        CHECK(ps_codec_encode(codec,byte,sector,raw,n)==n);
        CHECK(ps_codec_decode(codec,byte,raw,n,output));
        CHECK(!memcmp(output,sector,sizeof output));
        raw[at+byte]|=2;
        memset(output,0x55,sizeof output);
        CHECK(!ps_codec_decode(codec,byte,raw,n,output));
        for(unsigned j=0;j<sizeof output;j++)CHECK(output[j]==0x55);
    }
    return 0;
}

static int channel(unsigned mode,unsigned mhz)
{
    ps_flux_config c;
    ps_flux_defaults(&c);
    c.fidelity=mode;
    c.clock_hz=mhz*1e6;
    unsigned codec=mhz==10 ? PS_CODEC_MFM : PS_CODEC_RLL27;
    if (mhz!=10) c.minimum_gap=3;
    if (mhz==30) {
        c.nominal_rpm=c.rpm=3211;
        c.rise_ns=6;c.pw50_um=.53;
    }
    unsigned n=ps_codec_encode(codec,44,sector,raw,sizeof raw);
    ps_flux_stats w,r;
    CHECK(n && ps_flux_write(&c,raw,n,transitions,n,&w));
    CHECK(w.transitions>1000);
    CHECK(ps_flux_read(&c,transitions,w.transitions,recovered,n,&r));
    CHECK(ps_codec_decode(codec,44,recovered,n,output));
    CHECK(!memcmp(output,sector,sizeof output));
    c.write_ma=0;
    CHECK(ps_flux_write(&c,raw,n,transitions,n,&w));
    CHECK(!w.transitions);
    CHECK(ps_flux_read(&c,transitions,w.transitions,recovered,n,&r));
    CHECK(!ps_codec_decode(codec,44,recovered,n,output));
    return 0;
}

int main(void)
{
    CHECK(ps_codec_profile("seagate-st225")==PS_CODEC_MFM);
    CHECK(ps_codec_profile("seagate-st3120a")==PS_CODEC_RLL27);
    CHECK(!ps_codec_profile("quantum-bigfoot") && !ps_codec_profile(NULL));
    CHECK(!ps_codec_data_offset(0) && !ps_codec_cells(3));
    CHECK(!ps_codec_encode(0,0,sector,raw,sizeof raw));
    CHECK(!ps_codec_decode(0,0,raw,0,output));
    CHECK(!records(PS_CODEC_MFM));
    CHECK(!records(PS_CODEC_RLL27));
    CHECK(!headers(PS_CODEC_MFM));
    CHECK(!headers(PS_CODEC_RLL27));
    CHECK(!symbols(PS_CODEC_MFM));
    CHECK(!symbols(PS_CODEC_RLL27));
    for(unsigned i=0;i<sizeof sector;i++)sector[i]=(uint8_t)(i*73+17);
    for (unsigned mode=0;mode<2;mode++) {
        CHECK(!channel(mode,10));
        CHECK(!channel(mode,15));
        CHECK(!channel(mode,30));
    }
    return 0;
}
