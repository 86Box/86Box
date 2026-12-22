/* SPDX-License-Identifier: GPL-2.0-or-later
 * Disposable image and sidecar, normal fflush mirror, explicit reopen.
 * Never takes a filename from the command line. */
#include "physical_st412.h"
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
static double seconds(void){
    LARGE_INTEGER q,t;QueryPerformanceCounter(&t);QueryPerformanceFrequency(&q);
    return (double)t.QuadPart/q.QuadPart;
}
#else
static double seconds(void){
    struct timespec t;timespec_get(&t,TIME_UTC);return t.tv_sec+t.tv_nsec*1e-9;
}
#endif
#define CHECK(a) do{if(!(a)){fprintf(stderr,"%s failed at %d\n",#a,__LINE__);exit(1);}}while(0)
enum { TRACKS=16, MAX_SECTORS=TRACKS*26 };
static int load(void *f,uint32_t first,unsigned n,uint8_t *data){
    return !fseek(f,(long)first*512,SEEK_SET)&&fread(data,512,n,f)==n;
}
static int store(void *f,uint32_t first,unsigned n,const uint8_t *data){
    return !fseek(f,(long)first*512,SEEK_SET)&&fwrite(data,512,n,f)==n&&!fflush(f);
}
static unsigned char ref[MAX_SECTORS][512];
static void payload(unsigned lba,unsigned version){
    uint32_t v=lba+1+version*123457;
    for(unsigned i=0;i<512;i++){
        v^=v<<13;v^=v>>17;v^=v<<5;ref[lba][i]=(uint8_t)v;
    }
}
static int compare(const void *x,const void *y){
    double a=*(const double*)x,b=*(const double*)y;
    return (a>b)-(a<b);
}
static void run(unsigned fmt,unsigned mode,unsigned sweeps){
    unsigned spt=fmt==PS_MFM?17:26;
    char side[100],image[100];
    snprintf(image,sizeof image,"ps-bench-%u-%u-%lld-%lu.img",fmt,mode,(long long)time(NULL),(unsigned long)clock());
    snprintf(side,sizeof side,"%s.86d",image);
    FILE *f=fopen(image,"w+bx");CHECK(f);
    FILE *guard=fopen(side,"wbx");CHECK(guard);fclose(guard);
    for(unsigned k=0;k<TRACKS*spt;k++)payload(k,0);
    CHECK(store(f,0,TRACKS*spt,ref[0]));
    ps_config c;
    CHECK(ps_profile_config(&c,"seagate-st225",48000));
    c.fidelity=mode;
    const char *names[]={"import","scatter_write","partial_read","stream_write","reopen_read"};
    for(unsigned stage=0;stage<5;stage++){
        ps_medium *m=ps_media_create(&c,fmt,4,spt,64);
        CHECK(m&&ps_media_attach(m,side,TRACKS/4,PS_STORE_BACKED|PS_STORE_MANUAL));
        ps_port *port=ps_port_open(m,side,TRACKS/4,0,load,f);
        CHECK(port&&ps_port_mirror(port,store,f));
        int write=stage==1||stage==3;
        unsigned n=(stage==1||stage==2)?TRACKS*4:TRACKS*spt;
        if(stage==3)n*=sweeps;
        double *times=malloc(n*sizeof(*times));
        CHECK(times);
        unsigned digest=0;
        double start=seconds();
        for(unsigned i=0;i<n;i++){
            unsigned lba=(stage==1||stage==2)?(i%TRACKS)*spt+((i%TRACKS)*7+3*(i/TRACKS))%spt:i%(TRACKS*spt);
            ps_pass pass;ps_transfer report;
            CHECK(ps_media_pass(m,&pass,NULL,(double)(lba/spt/4)/3));
            unsigned char buf[512];
            if(write){payload(lba,stage+i/(TRACKS*spt));memcpy(buf,ref[lba],512);}
            double t=seconds();
            ps_port_attempt(port,0);
            CHECK(ps_port_wait(port,lba,(double)(lba%spt)/spt,3600,0)>=0);
            if(!ps_port_sector(port,lba,buf,write,&pass,&report)){
                fprintf(stderr,"stage %u fmt %u LBA %u code %u\n",stage,fmt,lba,report.code);exit(1);
            }
            times[i]=seconds()-t;
            CHECK(!memcmp(buf,ref[lba],512));
            digest=(digest*16777619u)^report.pulses;
        }
        double elapsed=seconds()-start;
        /* A host sync can fall outside both the p99 and the timed loop. */
        ps_port_close(port);ps_media_destroy(m);
        double total=seconds()-start;
        qsort(times,n,sizeof *times,compare);
        printf("%s_%s_%u %.3f %.3f %08x incl_close=%.3f max_ms=%.3f\n",
               fmt==PS_MFM?"MFM":"RLL",names[stage],mode,n/elapsed,
               1000*times[99*n/100],digest,n/total,1000*times[n-1]);
        free(times);
        fflush(stdout);
    }
    for(unsigned k=0;k<TRACKS*spt;k++){
        uint8_t bytes[512];CHECK(load(f,k,1,bytes)&&!memcmp(bytes,ref[k],512));
    }
    fclose(f);CHECK(!remove(image));CHECK(!remove(side));
}
int main(int argc,char **argv){
    int sweeps=argc>2?atoi(argv[2]):1;
    CHECK(sweeps>=1&&sweeps<=16);
    for(unsigned mode=0;mode<2;mode++)if(argc<2||atoi(argv[1])==(int)mode)
        for(unsigned fmt=PS_MFM;fmt<=PS_RLL27;fmt++)run(fmt,mode,(unsigned)sweeps);
    return 0;
}
