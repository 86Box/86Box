/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_optical_channel.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"channel test %d: %s\n",__LINE__,#x); return 1; } } while(0)

static unsigned bit(const uint8_t *p,unsigned k)
{
    return !!(p[k>>3]&(128u>>(k&7)));
}

static unsigned qbyte(const uint8_t *pw)
{
    unsigned v=0;
    for(unsigned i=0;i<8;i++) v=(v<<1)|!!(pw[i]&0x40);
    return v;
}

static int verify_runs(unsigned kind,const uint8_t *p,unsigned bits)
{
    unsigned gap=0, syncs=0, first=bits, previous=0;
    for(unsigned i=0;i<bits;i++) {
        if(!bit(p,i)) continue;
        if(first==bits) first=i;
        else {
            gap=i-previous;
            if(gap==14 && kind==PS_DVD && i%1488==27) syncs++;
            else CHECK(gap>=3 && gap<=11);
        }
        previous=i;
    }
    CHECK(first<bits);
    gap=bits-previous+first;
    CHECK(gap>=3 && gap<=11);
    CHECK(syncs==(kind==PS_DVD?26:0));
    if(kind==PS_CD) {
        unsigned word=0;
        for(unsigned i=0;i<bits+23;i++) {
            word=((word<<1)|bit(p,i%bits))&0xffffff;
            CHECK((word==0x801002)==(i%588==23));
        }
    }
    return 0;
}

int main(void)
{
    uint8_t data[2448], out[2448], packed[PS_CD_CHANNEL_BYTES];
    static const unsigned kinds[]={PS_CD,PS_CD,PS_CD,PS_DVD,PS_DVD};
    static const unsigned sizes[]={2048,2352,2448,2048,2366};
    uint32_t seed=1;
    CHECK(ps_channel_period_ps(PS_CD)==231385 && ps_channel_period_ps(PS_DVD)==38232);
    CHECK(!ps_channel_period_ps(PS_HDD));
    for(unsigned t=0;t<5;t++) {
        unsigned kind=kinds[t], bytes=sizes[t];
        unsigned bits=kind==PS_CD?57624:38688;
        for(unsigned j=0;j<20;j++) {
            for(unsigned k=0;k<bytes;k++) {
                seed=1664525u*seed+1013904223u;
                data[k]=(uint8_t)(j==0 ? 0 : j==1 ? 255 : seed>>24);
            }
            CHECK(ps_channel_encode_lba(kind,17*j,data,bytes,packed,bits/8)==(int)bits);
            CHECK(!verify_runs(kind,packed,bits));
            CHECK(ps_channel_decode(kind,packed,bits,out,bytes));
            CHECK(!memcmp(data,out,bytes));
            if(kind==PS_CD) {
                CHECK(packed[0]==0x80 && packed[1]==0x10 && packed[2]==0x02);
                CHECK(ps_channel_level(packed,bits,0)==1 && ps_channel_level(packed,bits,11)==0);
            }
            if(bytes==2048) {
                packed[8]^=0x40;
                CHECK(ps_channel_decode(kind,packed,bits,out,bytes));
                CHECK(!memcmp(data,out,bytes));
                packed[8]^=0x40;
            }
            CHECK(ps_channel_alter(packed,bits,0,100,32,32768));
            CHECK(ps_channel_decode(kind,packed,bits,out,bytes));
            CHECK(ps_channel_alter(packed,bits,0,100,0,0));
            CHECK(!ps_channel_decode(kind,packed,bits,out,bytes));
        }
        CHECK(!ps_channel_encode(kind,data,bytes,packed,bits/8-1));
        CHECK(!ps_channel_decode(kind,packed,bits-1,out,bytes));
        CHECK(!ps_channel_alter(packed,bits,bits-1,2,-512,0));
    }
    /* Check physical byte layout across input formats, including
     * a countdown in a later track's pause. */
    memset(data,0,sizeof data);
    CHECK(ps_channel_encode_track(PS_CD,4350,12,4,-78,data,2048,packed,sizeof packed)==57624);
    CHECK(ps_channel_decode(PS_CD,packed,57624,out,2448));
    CHECK(!memcmp(out+12,(uint8_t[]){0x01,0,0,1},4));
    const uint8_t *pw=out+2352;
    CHECK(qbyte(pw)==0x41 && qbyte(pw+8)==0x12 && qbyte(pw+16)==0);
    CHECK(qbyte(pw+32)==1 && qbyte(pw+40)==3 && qbyte(pw+56)==1);
    for(unsigned i=0;i<96;i++) CHECK(pw[i]&0x80);
    CHECK(ps_channel_encode(PS_DVD,data,2366,packed,sizeof packed)==38688);
    /* Table G.1 or G.2, byte zero in state one after SY0. */
    CHECK((packed[4]==0x20 && packed[5]==0x09) ||
          (packed[4]==0x04 && packed[5]==0x80));
    memset(packed,0,8);
    packed[0]=0x20;
    CHECK(ps_channel_alter(packed,64,0,8,256,32768) && packed[0]==0x10);
    CHECK(ps_channel_alter(packed,64,0,8,-256,32768) && packed[0]==0x20);
    /* Short marks lose slope before a long isolated edge. */
    memset(packed,0,sizeof packed);
    packed[0]=0x92;
    packed[4]=0x80;
    CHECK(ps_channel_alter(packed,PS_DVD_CHANNEL_BITS,0,40,0,12000));
    CHECK(packed[0]==0x82 && packed[4]==0x80);
    puts("optical channel checks passed");
    return 0;
}
