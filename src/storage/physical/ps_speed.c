/* SPDX-License-Identifier: GPL-2.0-or-later
 * Comparative CPU throughput and repeatability probe. No guest or sound
 * device. Give both DLLs exactly the same program, machine and workload. */
#include "physical_st412.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
static double now(void){
    LARGE_INTEGER t,f;
    QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f);
    return (double)t.QuadPart/f.QuadPart;
}
#else
static double now(void){
    struct timespec t;
    timespec_get(&t,TIME_UTC);
    return t.tv_sec+t.tv_nsec*1e-9;
}
#endif
#define CHECK(e) do{if(!(e)){fprintf(stderr,"%s failed at %d\n",#e,__LINE__);exit(1);}}while(0)
static uint32_t hash(uint32_t h,const void *data,size_t n){
    const unsigned char *p=data;
    while(n--)h=(h^*p++)*16777619u;
    return h;
}
static int seed(void *user,uint32_t first,unsigned n,uint8_t *bytes){
    (void)user;
    for(unsigned i=0;i<n;i++){
        uint32_t x=first+i+1;
        for(unsigned j=0;j<512;j++){
            x^=x<<13;x^=x>>17;x^=x<<5;*bytes++=(uint8_t)x;
        }
    }
    return 1;
}
static void channel(unsigned fmt,unsigned detail){
    ps_config c;
    CHECK(ps_profile_config(&c,"seagate-st225",48000));
    c.fidelity=detail;
    unsigned spt=fmt==PS_MFM?17:26;
    ps_medium *src=ps_media_create(&c,fmt,4,spt,64);
    ps_port *b=ps_port_open(src,NULL,615,0,seed,NULL);
    ps_pass p;
    CHECK(b&&ps_media_pass(src,&p,NULL,.5));
    const unsigned first=(304*4+2)*spt;
    uint8_t bytes[512],expected[512];
    const char *names[]={"stream","cached","seek","write"};
    for(unsigned test=0;test<4;test++){
        uint32_t h=0;
        unsigned n=test==2?32:test==3?128:384;
        double t=now();
        for(unsigned i=0;i<n;i++){
            unsigned lba=first+(test==0?i:test==2?i*7*spt:i%spt);
            seed(NULL,lba,1,expected);
            if(test==3)memcpy(bytes,expected,512);
            ps_transfer tr={0};
            ps_port_attempt(b,0);
            double us=ps_port_wait(b,lba,(double)(lba%spt)/spt,3600,0);
            CHECK(us>=0);
            CHECK(ps_port_sector(b,lba,bytes,test==3,&p,&tr));
            CHECK(!memcmp(bytes,expected,512));
            h=hash(h,bytes,sizeof bytes);
            h=hash(h,&tr.pulses,sizeof tr.pulses);
            h=hash(h,&tr.peak_mv,sizeof tr.peak_mv);
            h=hash(h,&tr.shift_ns,sizeof tr.shift_ns);
        }
        double elapsed=now()-t;
        printf("%s_%s_%u %.3f %08x\n",fmt==PS_MFM?"MFM":"RLL",names[test],detail,n/elapsed,h);
        fflush(stdout);
    }
    ps_port_close(b);ps_media_destroy(src);
}
static void drive(const char *profile,unsigned detail){
    ps_config c;
    if(profile)CHECK(ps_profile_config(&c,profile,48000));
    else ps_defaults(&c,PS_CD,48000);
    c.fidelity=detail;
    ps_drive *d=ps_create(&c);
    CHECK(d);
    CHECK(ps_set_case(d,"pb300sx-coupled"));
    uint32_t h=0;
    float samples[960];
    double t=now();
    for(unsigned i=0;i<200;i++){
        if(!(i%25))CHECK(ps_access(d,i%50?.9:.1,PS_READ,1));
        ps_render(d,samples,960);
        h=hash(h,samples,sizeof samples);
    }
    double elapsed=now()-t;
    printf("%s_%u %.3f %08x\n",profile?profile:"cd",detail,4/elapsed,h);
    fflush(stdout);
    ps_destroy(d);
}
int main(int argc,char **argv){
    for(unsigned f=0;f<=1;f++){
        if(argc<2||strcmp(argv[1],"audio")){
            channel(PS_MFM,f);channel(PS_RLL27,f);
        }
        if(argc<2||strcmp(argv[1],"flux")){
            drive("epson-sd700",f);drive("seagate-st225",f);
            drive("seagate-st3120a",f);drive(NULL,f);
        }
    }
    return 0;
}
