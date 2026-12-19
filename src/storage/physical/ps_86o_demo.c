/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Exercise a mounted image and the simulated drive on one sample clock. */
#include "ps_leadin.h"
#include "ps_optical_channel.h"
#include "ps_optical_media.h"
#include "ps_optical_signal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { RATE=48000, SLICE=240, LIMIT=RATE*90, MAX_Q=3*(PS_86O_MAX_TRACKS+3) };
#define REQUIRE(x) do { if(!(x)) { fprintf(stderr,"Demo failed at %d: %s\n",__LINE__,#x); goto done; } } while(0)

static void put32(uint8_t *p,unsigned n)
{
    for(int i=0;i<4;i++,n>>=8) p[i]=(uint8_t)n;
}
static int wav(const char *path,const float *audio,unsigned length)
{
    FILE *f=fopen(path,"wbx");
    if(!f) return 0;
    uint8_t h[44]="RIFF\0\0\0\0WAVEfmt \020\0\0\0\001\0\001\0";
    put32(h+4,36+length*2);
    put32(h+24,RATE);
    put32(h+28,RATE*2);
    h[32]=2; h[34]=16;
    memcpy(h+36,"data",4);
    put32(h+40,length*2);
    fwrite(h,1,sizeof h,f);
    float peak=0.00001f;
    for(unsigned i=0;i<length;i++) {
        float a=audio[i];
        if(a>peak) peak=a;
        if(-a>peak) peak=-a;
    }
    for(unsigned i=0;i<length;i++) {
        float fade=length-i<960 ? (length-i-1)/960.f : 1.f;
        unsigned sample=(uint16_t)(int)(audio[i]*fade*29000.f/peak);
        fputc(sample&255,f);
        fputc(sample>>8,f);
    }
    int ok=!ferror(f);
    return !fclose(f) && ok;
}

/* Route the lead-in through the physical EFM map, then recover Q. */
static int subcode(ps_86o *im,unsigned block,uint8_t *q)
{
    uint8_t bits[PS_CD_CHANNEL_BYTES],raw[2448];
    if(ps_86o_leadin_channel(im,block,bits,sizeof bits)!=PS_CD_CHANNEL_BITS ||
       !ps_channel_decode(PS_CD,bits,PS_CD_CHANNEL_BITS,raw,sizeof raw)) return 0;
    memset(q,0,12);
    for(unsigned i=0;i<96;i++)
        if(raw[2352+i]&64) q[i/8]|=(uint8_t)(128>>(i%8));
    return 1;
}

static int benchmark(ps_86o *im,unsigned count)
{
    uint8_t sector[PS_86O_MAX_BYTES];
    if(!count || count>ps_86o_sectors(im)) return 1;
    const double base=ps_86o_kind(im)==PS_CD ? 75.0 : 11.08e6/(8*2048);
    unsigned reference=0;
    for(int full=0;full<=1;full++) {
        unsigned hash=0,n=0;
        clock_t start=clock();
        do {
            hash=0;
            for(unsigned i=0;i<count;i++) {
                unsigned size=ps_86o_readback(im,i,full,sector,sizeof sector);
                if(!size) { fprintf(stderr,"Unreadable sector %u\n",i); return 1; }
                for(unsigned j=0;j<size;j++) hash=hash*33u^sector[j];
            }
            n+=count;
        } while(clock()-start<CLOCKS_PER_SEC/4);
        double speed=n*(double)CLOCKS_PER_SEC/(clock()-start);
        printf("%s %u reads  %.0f sectors/s  %.2fx  %08x\n",full?"detailed":"realtime",n,speed,speed/base,hash);
        if(full && hash!=reference) return 1;
        reference=hash;
    }
    return 0;
}

int main(int argc,char **argv)
{
    const int fast=argc>1 && !strcmp(argv[1],"--realtime");
    if(fast) { --argc; ++argv; }
    const char *profile=NULL;
    if(argc>2 && !strcmp(argv[1],"--profile")) {
        profile=argv[2]; argc-=2; argv+=2;
    }
    if(argc<4) {
        fprintf(stderr,"ps_86o_demo [--realtime] [--profile NAME] IMAGE.86o OUTPUT.wav TRACE.csv LBA [LBA ...]\n"
                       "ps_86o_demo IMAGE.86o bench COUNT\n");
        return 2;
    }
    ps_86o *im=ps_86o_open(argv[1]);
    if(!im) return 1;
    if(argc==4) {
        int rc=strcmp(argv[2],"bench") ? 2 : benchmark(im,(unsigned)strtoul(argv[3],NULL,10));
        ps_86o_close(im);
        return rc;
    }
    const unsigned kind=ps_86o_kind(im), tracks=ps_86o_tracks(im), cycle=3*(tracks+3);
    const int cd=kind==PS_CD;
    const double capacity=cd ? 360000.0 : 2295104.0;
    unsigned *lbas=calloc(argc,sizeof *lbas);
    float *audio=calloc(LIMIT,sizeof *audio);
    FILE *f=NULL;
    ps_drive *d=NULL;
    ps_config config;
    int success=0;
    REQUIRE(lbas && audio);
    for(int i=4;i<argc;i++) {
        char *end;
        unsigned long value=strtoul(argv[i],&end,10);
        REQUIRE(*argv[i] && !*end && value<ps_86o_sectors(im));
        lbas[i]=(unsigned)value;
    }
    if(profile) {
        REQUIRE(ps_profile_config(&config,profile,RATE) && config.kind==kind);
    } else REQUIRE(ps_defaults(&config,kind,RATE));
    config.fidelity=fast?PS_REALTIME:PS_DETAILED;
    d=ps_create(&config);
    REQUIRE(d && ps_set_case(d,"tower-room") && ps_load_initial(d,0,0));
    f=fopen(argv[3],"wx");
    REQUIRE(f);
    fprintf(f,"ms,tray,clamp,rpm,radius,focus,tracking,stage,blocks,point,verified,target,read,bytes,hex\n");
    uint8_t q[MAX_Q*12],pfi[2048],data[PS_86O_MAX_BYTES];
    ps_86o_track toc[PS_86O_MAX_TRACKS];
    unsigned seen=0,end_frame=0,next=0;
    unsigned scan=UINT32_MAX,lead=0,passed=0;
    ps_optical_signal light;
    int cmd=4,started=0,verified=0,point=-1;
    clock_t start=clock();
    for(unsigned frame=0;frame<LIMIT;frame+=SLICE) {
        if(frame==RATE/5) REQUIRE(ps_load_command(d,PS_INSERT));
        /* Drive the same optical receiver as the worker. Follow the
         * recorded spiral while the simulated reader is streaming. */
        for(unsigned j=0;j<SLICE;j++) {
            if(started && !ps_optical_pending(d)) {
                if(lead<(cd?2*cycle:32)) {
                    REQUIRE(ps_86o_signal(im,lead++,1,&light));
                    REQUIRE(ps_optical_observe(d,&light));
                } else if(scan<ps_86o_sectors(im)) {
                    REQUIRE(fast && passed ? ps_86o_signal_fast(im,scan,&light) :
                                            ps_86o_signal(im,scan,0,&light));
                    ++scan;
                    REQUIRE(ps_optical_observe(d,&light));
                }
            }
            unsigned before=ps_optical_pending(d);
            ps_render(d,audio+frame+j,1);
            if(before && !ps_optical_pending(d) && !light.leadin) passed++;
        }
        ps_load_state load;
        ps_state state;
        ps_optical_state o;
        REQUIRE(ps_get_load(d,&load) && ps_get_state(d,&state) && ps_get_optical(d,&o));
        unsigned now=frame+SLICE;
        if(!started && load.closed && load.media && !load.moving) {
            REQUIRE(!cd || ps_optical_toc(d,tracks));
            REQUIRE(ps_optical_speed(d,cd?8:4));
            started=1;
        }
        unsigned blocks=ps_optical_leadin_progress(d);
        if(blocks<seen) {
            seen=lead=0; point=-1; verified=0;
            REQUIRE(ps_optical_observe(d,NULL));
        }
        while(seen<blocks) {
            if(cd) {
                uint8_t *p=q+12*(seen%cycle);
                REQUIRE(subcode(im,seen,p));
                point=p[2];
                if((seen+1)%cycle==0) {
                    REQUIRE(ps_86o_toc_decode(q,cycle,toc,PS_86O_MAX_TRACKS)==tracks);
                    printf("%.3f s  TOC copy %u: %u track(s), lead-out %u\n",
                           now/(double)RATE,(seen+1)/cycle,tracks,
                           toc[tracks-1].first_lba+toc[tracks-1].sectors);
                    verified++;
                }
            } else if((seen+1)%16==0) {
                REQUIRE(ps_86o_dvd_pfi(im,pfi));
                printf("%.3f s  DVD PFI last PSN %02x%02x%02x\n",now/(double)RATE,pfi[9],pfi[10],pfi[11]);
                verified++;
            }
            seen++;
        }
        int read=-1;
        unsigned n=0;
        if(started && cmd<argc && now>=next) {
            double position=lbas[cmd]/capacity;
            REQUIRE(ps_access(d,position>1 ? 1 : position,PS_READ,1));
            if(verified) REQUIRE(ps_optical_observe(d,NULL));
            scan=lbas[cmd];
            passed=0;
            next=UINT32_MAX;
        } else if(next==UINT32_MAX && state.read_gate && verified==2 &&
                  passed>=(cd && ps_86o_sectors(im)-lbas[cmd]>=3 ? 3u:1u)) {
            read=(int)lbas[cmd];
            n=ps_86o_readback(im,read,!fast,data,sizeof data);
            REQUIRE(n);
            printf("%.3f s  %4.0f rpm  LBA %d  %u bytes  %02x %02x %02x %02x\n",
                   now/(double)RATE,state.rpm,read,n,data[0],data[1],data[2],data[3]);
            /* Leave a short listening interval between host requests. */
            next=now+RATE*3/5;
            if(++cmd==argc) end_frame=now+RATE;
        }
        fprintf(f,"%u,%.5f,%.4f,%.2f,%.4f,%u,%u,%u,%u,%d,%d,%d,%d,%u,",
                now/48,load.position,load.clamp,state.rpm,state.radius,o.focus_locked,o.tracking_locked,
                o.speed_stage,blocks,point,verified,next==UINT32_MAX?(int)lbas[cmd]:-1,read,n);
        for(unsigned j=0;j<n && j<32;j++) fprintf(f,"%02x",data[j]);
        fputc('\n',f);
        if(end_frame && now>=end_frame) {
            REQUIRE(!ferror(f) && wav(argv[2],audio,now));
            const double wall=(clock()-start)/(double)CLOCKS_PER_SEC;
            if(wall>0) printf("%s %.3fs rendered in %.3fs (%.2fx)\n",fast?"realtime":"detailed",
                              now/(double)RATE,wall,now/(RATE*wall));
            success=1;
            break;
        }
    }
done:
    if(f && fclose(f)) success=0;
    if(d) ps_destroy(d);
    ps_86o_close(im);
    free(audio);
    free(lbas);
    return !success;
}
