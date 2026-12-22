/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_tile.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"%d %s\n",__LINE__,#x);exit(1);}}while(0)
static ps_domain v[PS_DOMAIN_LIMIT],out[PS_DOMAIN_LIMIT];
static unsigned char encoded[PS_TILE_CAPACITY];
static unsigned state=413105;
static uint32_t next(void){state^=state<<13;state^=state>>17;state^=state<<5;return state;}
static void test(unsigned tile,unsigned n,unsigned native_tag){
    unsigned legacy=0;
    for(unsigned version=2;version<=PS_TILE_NATIVE;version++){
        unsigned len=ps_tile_encode(version,v,n,encoded);
        CHECK(len<=14*n+1);
        CHECK(ps_tile_decode(version,tile,encoded,len,out)==(int)n);
        CHECK(!memcmp(out,v,n*sizeof(*v)));
        if(version==3)legacy=len;
        if(version==PS_TILE_NATIVE){
            CHECK(len<=legacy);
            if(native_tag)CHECK(encoded[0]==native_tag);
            if(encoded[0]==3)CHECK(ps_tile_decode(3,tile,encoded,len,out)<0);
        }
        if(version>=3&&native_tag){
            if(version==3)CHECK(encoded[0]==1);
            CHECK(ps_tile_decode(version,tile,encoded,len-1,out)<0);
            CHECK(ps_tile_decode(version,(tile+1)%64,encoded,len,out)<0);
            encoded[len]=0;
            CHECK(ps_tile_decode(version,tile,encoded,len+1,out)<0);
            if(tile==0&&n<=600)for(unsigned j=0;j<len;j++)CHECK(ps_tile_decode(version,tile,encoded,j,out)<0);
        }
    }
}
int main(void){
    test(0,0,0);
    for(unsigned t=0;t<64;t++){
        for(unsigned grid=2;grid<=3;grid++){
            uint64_t at=t*(PS_TURN/64);
            for(unsigned i=0;i<600;i++){
                unsigned q=((grid==2?3+next()%6:2+next()%3)<<16)+(next()%4300)-2150;
                if(i)at+=i==117?55555:(((uint64_t)q*grid<<32)/500000+(next()&1));
                unsigned w=next()%21;
                v[i]=(ps_domain){at,(int16_t)((i&1?1:-1)*(31000+next()%59)),(uint16_t)(3400+7*w),22};
            }
            test(t,600,3);
            v[2].born=UINT32_MAX;v[1].level=0;v[8].level=INT16_MIN;
            test(t,600,3);
        }
    }
    /* Phase limits, polarity repeats, and edges beyond the scratch cache. */
    uint64_t at=0;
    for(unsigned i=0;i<1100;i++){
        static const int offset[]={-4096,0,4095,-2500,2500};
        unsigned q=(3u<<16)+offset[i%5];
        if(i==42)q+=8192;
        if(i)at+=((uint64_t)q*2<<32)/500000+(i&1);
        v[i]=(ps_domain){at,(int16_t)(i==33||!(i&1)?1:-1),3400,17};
    }
    test(0,1100,3);
    for(unsigned i=0;i<PS_DOMAIN_LIMIT;i++)v[i]=(ps_domain){i,0,0,0};
    test(0,PS_DOMAIN_LIMIT,1);
    for(unsigned i=0;i<PS_DOMAIN_LIMIT;i++)v[i]=(ps_domain){i,(int16_t)next(),(uint16_t)next(),next()};
    test(0,PS_DOMAIN_LIMIT,0);
    for(unsigned i=0;i<2000;i++){
        unsigned len=next()%256;
        for(unsigned j=0;j<len;j++)encoded[j]=(unsigned char)next();
        encoded[0]=1;
        CHECK(ps_tile_decode(3,0,encoded,len,out)<0);
        encoded[0]=3;
        CHECK(ps_tile_decode(PS_TILE_NATIVE,0,encoded,len,out)<0);
    }
    puts("PASS raw, MFM, RLL, signed extremes, ages, empty and malformed tiles");
    return 0;
}
