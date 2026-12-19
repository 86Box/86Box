/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_optical_media.h"
#include "ps_optical_channel.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#define test_pid _getpid
#else
#include <unistd.h>
#define test_pid getpid
#endif

#define CHECK(x) do { if(!(x)) {fprintf(stderr,"DVD stream line %d: %s\n",__LINE__,#x); exit(1);} } while(0)
enum { SECTORS=65, N=PS_DVD_CHANNEL_BYTES, BITS=PS_DVD_CHANNEL_BITS };

static void payload(uint8_t *p,unsigned n,unsigned seed)
{
    while(n--) {
        seed=1664525u*seed+1013904223u;
        *p++=(uint8_t)(seed>>24);
    }
}

/* Independent polynomial-basis arithmetic for syndrome checks. */
static unsigned mul(unsigned a,unsigned b)
{
    unsigned v=0;
    for(;b;b>>=1) {
        if(b&1) v^=a;
        a<<=1;
        if(a&256) a^=0x11d;
    }
    return v;
}

static void check_rs(const uint8_t *p,unsigned n,unsigned stride,unsigned checks)
{
    unsigned root=1;
    for(unsigned i=0;i<checks;i++) {
        unsigned v=0;
        for(unsigned j=0;j<n;j++) v=mul(v,root)^p[j*stride];
        CHECK(!v);
        root=mul(root,2);
    }
}

static void check_block(ps_86o *im,unsigned first)
{
    uint8_t m[208*182],raw[2366],a[N],b[N];
    CHECK(ps_86o_transitions(im,first,0,a,N)==BITS);
    for(unsigned i=0;i<16;i++) {
        CHECK(ps_86o_transitions(im,first+i+1,0,b,N)==BITS);
        /* The low-level independent-sector decoder uses initial SY0
         * as the final symbol's lookahead. Supply the actual next SY0. */
        memcpy(a,b,2);
        CHECK(ps_channel_decode(PS_DVD,a,BITS,raw,sizeof raw));
        memcpy(m+12*i*182,raw,12*182);
        memcpy(m+(192+i)*182,raw+12*182,182);
        memcpy(a,b,N);
    }
    for(unsigned i=0;i<208;i++) check_rs(m+i*182,182,1,10);
    for(unsigned j=0;j<172;j++) check_rs(m+j,208,182,16);
}

static void make(const char *path,int altered)
{
    const ps_86o_track track={1,1,4,0,SECTORS,2048,0};
    ps_86o *o=ps_86o_create(path,PS_DVD,&track,1);
    CHECK(o);
    const ps_86o_defect loss={0,BITS,0,0};
    uint8_t src[2048];
    for(unsigned i=0;i<SECTORS;i++) {
        payload(src,sizeof src,i);
        if(altered && i==12) src[683]^=1;
        int erase=!altered && (i==3 || i==22 || i==23 || i==64);
        CHECK(ps_86o_append(o,src,sizeof src,erase ? &loss : NULL,erase,NULL,0));
    }
    CHECK(ps_86o_finish(o));
}

int main(void)
{
    char path[80],other[80];
    snprintf(path,sizeof path,"dvd_stream_%lu.86o",(unsigned long)test_pid());
    snprintf(other,sizeof other,"dvd_changed_%lu.86o",(unsigned long)test_pid());
    make(path,0);
    make(other,1);
    ps_86o *im=ps_86o_open(path),*alt=ps_86o_open(other);
    CHECK(im && alt);
    uint8_t a[N],b[N],src[2366],out[2366];
    CHECK(ps_86o_transitions(im,3,1,a,N)==BITS);
    for(unsigned i=0;i<N;i++) CHECK(!a[i]);
    check_block(im,0);
    check_block(im,16);
    /* Altering a later sector must reach the first sector through PO. */
    CHECK(ps_86o_transitions(im,0,0,a,N)==BITS);
    CHECK(ps_86o_transitions(alt,0,0,b,N)==BITS);
    CHECK(!memcmp(a,b,24*186));
    CHECK(memcmp(a+24*186,b+24*186,2*186));
    for(unsigned mode=0;mode<2;mode++) {
        for(unsigned j=0;j<SECTORS;j++) {
            const unsigned i=(j*31)%SECTORS;
            payload(src,2048,i);
            memset(out,0xbb,sizeof out);
            unsigned n=ps_86o_readback(im,i,mode,out,sizeof out);
            if(i==22 || i==23) CHECK(!n && out[0]==0xbb);
            else CHECK(n==2048 && !memcmp(out,src,2048));
        }
    }
    CHECK(ps_86o_transitions(im,0,0,b,N)==BITS && !memcmp(a,b,N));
    CHECK(!ps_86o_readback(im,0,1,out,2047));
    ps_86o_close(im);
    ps_86o_close(alt);
    CHECK(!remove(path) && !remove(other));

    const ps_86o_track raw={1,1,4,0,17,2366,0};
    ps_86o *w=ps_86o_create(path,PS_DVD,&raw,1);
    CHECK(w);
    for(unsigned i=0;i<17;i++) {
        payload(src,sizeof src,i+100);
        CHECK(ps_86o_append(w,src,sizeof src,NULL,0,NULL,0));
    }
    CHECK(ps_86o_finish(w));
    im=ps_86o_open(path);
    CHECK(im);
    for(unsigned i=0;i<17;i++) {
        payload(src,sizeof src,i+100);
        CHECK(ps_86o_readback(im,i,1,out,sizeof out)==sizeof out);
        CHECK(!memcmp(out,src,sizeof src));
    }
    ps_86o_close(im);
    CHECK(!remove(path));
    puts("DVD ECC, EFMPlus boundaries, erasure recovery, raw frames and cache eviction passed.");
    return 0;
}
