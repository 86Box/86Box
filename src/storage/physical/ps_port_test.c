/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "physical_st412.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <stdlib.h>
#include <math.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"%s:%d %s fmt=%u slot=%u code=%x seen=%u of %u\n",__FILE__,__LINE__,#x,fmt,tr.slot,tr.code,tr.pulses,tr.transitions);return 1;}}while(0)
static int seed(void *user,uint32_t first,unsigned n,uint8_t *data){
    (void)user;
    for(unsigned i=0;i<n;i++)memset(data+512*i,(uint8_t)(first+i),512);
    return 1;
}
typedef struct { unsigned n;uint64_t last;unsigned matched; } count_pulses;
static int pulse_counter(void *user,uint64_t time,double mv){
    count_pulses *a=user;
    if((a->n&&time<=a->last)||mv==0)return 0;
    a->last=time;a->n++;
    for(unsigned i=1;i<=5;i++)if(time>=i*300000&&time<i*300000+50000)a->matched++;
    return 1;
}
static int fail_mirror(void *user,uint32_t first,unsigned n,const uint8_t *bytes){
    (void)user;(void)first;(void)n;(void)bytes;return 0;
}
static int replay_mirror(void *user,uint32_t first,unsigned n,const uint8_t *bytes){
    (void)first;if(n!=1)return 0;memcpy(user,bytes,512);return 1;
}
static int one(unsigned fmt,unsigned mode){
    ps_transfer tr={0};
    unsigned spt=fmt==1?17:26;
    ps_config c;
    CHECK(ps_profile_config(&c,"seagate-st225",48000));
    c.fidelity=mode;
    ps_medium *src=ps_media_create(&c,fmt,4,spt,2);
    CHECK(src);
    ps_pass p;
    CHECK(ps_media_pass(src,&p,NULL,.5));
    uint8_t bytes[512],dst[512],pairs[52]={0};
    char path[128];
    snprintf(path,sizeof path,"probe-%u-%u-%lld-%lu.86d",fmt,mode,(long long)time(NULL),(unsigned long)clock());
    ps_port *port=ps_port_open(src,path,615,0,NULL,NULL);
    unsigned first=(304*4+2)*spt;
    CHECK(port);
    const double turn=60e6/3600;
    ps_port_attempt(port,0);
    CHECK(fabs(ps_port_wait(port,first,.93,3600,24000)+turn)<1e-6);
    CHECK(!ps_port_bad_id(port));
    CHECK(!ps_port_sector(port,first,dst,0,&p,&tr)&&tr.code==0x10);
    ps_gate raw={.start=PS_TURN-PS_TURN/20000,.length=PS_TURN/6000,
                 .current_ma=35,.coercive_ma=11,.rise_ns=14,.rpm=3600};
    raw.powered=raw.length;
    const uint64_t pulses[]={300000,600000,900000,1200000,1500000};
    ps_pickup h={.rpm=3600,.radius_mm=52,.pw50_um=2.2,.detail=mode};
    count_pulses tap={0};
    CHECK(ps_platter_pulses(ps_port_platter(port),1,0,&raw,pulses,5));
    CHECK(ps_platter_read_data(ps_port_platter(port),1,0,raw.start,PS_TURN,&h,pulse_counter,&tap));
    CHECK(tap.matched==5);
    h.offset=-.65;tap=(count_pulses){0};
    CHECK(ps_platter_read_data(ps_port_platter(port),2,0,raw.start,raw.length,&h,pulse_counter,&tap));
    CHECK(tap.matched==5);
    h.offset=0;tap=(count_pulses){0};
    CHECK(ps_platter_read_data(ps_port_platter(port),2,0,raw.start,raw.length,&h,pulse_counter,&tap));
    CHECK(!tap.n);
    for(unsigned i=0;i<spt;i++)pairs[2*i+1]=(i*3)%spt+1;
    pairs[2]=0x80;
    CHECK(ps_port_format(port,first,spt,pairs,&p));
    ps_port_attempt(port,0);
    CHECK(fabs(ps_port_wait(port,first+3,.99,3600,.02*turn)-(1./spt-.01)*turn)<1e-6);
    CHECK(ps_port_bad_id(port));
    CHECK(!ps_port_sector(port,first+3,dst,0,&p,&tr)&&tr.code==0x80);
    pairs[2]=0;
    CHECK(ps_port_format(port,first,spt,pairs,&p));
    memset(bytes,0x6c,512);
    for(unsigned i=0;i<spt;i++){
        CHECK(ps_port_sector(port,first+i,dst,0,&p,&tr));
        CHECK(pairs[tr.slot*2+1]==i+1&&!memcmp(dst,bytes,512));
    }
    for(unsigned i=0;i<512;i++)bytes[i]=(i*17+159)^(i>>3);
    CHECK(ps_port_sector(port,first+3,bytes,1,&p,&tr));
    CHECK(ps_port_sector(port,first+3,dst,0,&p,&tr)&&!memcmp(dst,bytes,512));
    if(fmt==PS_MFM){
        uint8_t check[4],raw[4];
        ps_port_long(port,check,0);
        CHECK(ps_port_sector(port,first+3,dst,0,&p,&tr));
        check[2]^=4;
        ps_port_long(port,check,1);
        CHECK(ps_port_sector(port,first+3,bytes,1,&p,&tr));
        CHECK(ps_port_sector(port,first+3,dst,0,&p,&tr)&&tr.corrected==1&&!memcmp(dst,bytes,512));
        ps_port_long(port,raw,0);
        CHECK(ps_port_sector(port,first+3,dst,0,&p,&tr)&&!memcmp(raw,check,4));
    }
    CHECK(ps_port_mirror(port,fail_mirror,NULL));
    bytes[431]^=42;
    CHECK(!ps_port_sector(port,first+3,bytes,1,&p,&tr));
    ps_port_close(port);
    port=ps_port_open(src,path,615,0,seed,NULL);
    CHECK(ps_port_mirror(port,replay_mirror,dst)&&!memcmp(dst,bytes,512));
    CHECK(!ps_port_sector(port,0,dst,0,&p,&tr)&&tr.code==0x10);
    /* No slot hints survive reopening. The first seek must include the
     * wrap from slot 2 to slot 1, even after several turns of travel. */
    ps_port_attempt(port,0);
    CHECK(fabs(ps_port_wait(port,first+3,0,3600,(4+2./spt)*turn)-(1-1./spt)*turn)<1e-6);
    CHECK(!ps_port_bad_id(port));
    CHECK(port&&ps_port_sector(port,first+3,dst,0,&p,&tr)&&tr.slot==1&&!memcmp(dst,bytes,512));
    ps_gate g={.start=PS_TURN/spt+PS_TURN/(2*spt),.length=PS_TURN/(8*spt),
        .current_ma=35,.coercive_ma=11,.rise_ns=14,.rpm=3600};
    g.powered=g.length/2;
    CHECK(ps_platter_pulses(ps_port_platter(port),304,2,&g,NULL,0));
    for(unsigned a=0;a<4;a++){
        ps_port_attempt(port,a);
        CHECK(fabs(ps_port_wait(port,first+3,1./spt,3600,0))<1e-6);
        CHECK(!ps_port_sector(port,first+3,dst,0,&p,&tr)&&tr.code==0x40&&tr.attempt==(a<2?a:2));
    }
    CHECK(!ps_port_sector(port,first+3,dst,0,&p,&tr)&&tr.code==0x40);
    CHECK(ps_port_sector(port,first,dst,0,&p,&tr));
    ps_port_close(port);
    port=ps_port_open(src,path,615,1,NULL,NULL);
    CHECK(!ps_port_sector(port,first+3,dst,0,&p,&tr)&&tr.code==0x40);
    ps_port_close(port);
    port=ps_port_open(src,path,615,0,NULL,NULL);
    CHECK(port);
    /* Duplicate IDs are reached in physical order, including across INDEX. */
    pairs[4]=0x80;pairs[5]=pairs[3];
    CHECK(ps_port_format(port,first,spt,pairs,&p));
    CHECK(fabs(ps_port_wait(port,first+3,1.5/spt,3600,0)-turn*.5/spt)<1e-6);
    CHECK(ps_port_bad_id(port));
    CHECK(!ps_port_sector(port,first+3,dst,0,&p,&tr)&&tr.slot==2&&tr.code==0x80);
    CHECK(fabs(ps_port_wait(port,first+3,.99,3600,0)-turn*(.01+1./spt))<1e-6);
    CHECK(ps_port_sector(port,first+3,dst,0,&p,&tr)&&tr.slot==1);
    /* Erase both headers through the raw gate. No stale ID can survive. */
    g.start=PS_TURN/spt;g.length=g.powered=2*(PS_TURN/spt);
    CHECK(ps_platter_pulses(ps_port_platter(port),304,2,&g,NULL,0));
    CHECK(ps_port_wait(port,first+3,0,3600,0)==-turn);
    CHECK(!ps_port_sector(port,first+3,dst,0,&p,&tr)&&tr.code==0x10);
    ps_port_close(port);CHECK(!remove(path));
    port=ps_port_open(src,NULL,615,0,seed,NULL);
    CHECK(port);
    clock_t t=clock();
    for(unsigned i=0;i<320;i++){
        unsigned lba=first+i;
        ps_port_attempt(port,0);
        CHECK(ps_port_wait(port,lba,(i%spt)/(double)spt,3600,0)>=0);
        CHECK(ps_port_sector(port,lba,dst,0,&p,&tr)&&dst[0]==(uint8_t)lba);
    }
    printf("format %u mode %u sequential %.0f sectors/s\n",fmt,mode,320.*CLOCKS_PER_SEC/((clock()-t)+1));
    /* A temporary track store still mirrors writes into the disk image. */
    CHECK(ps_port_mirror(port,replay_mirror,dst));
    memset(dst,0,512);
    CHECK(ps_port_sector(port,first,bytes,1,&p,&tr)&&!memcmp(dst,bytes,512));
    CHECK(!fopen(path,"rb"));
    ps_port_close(port);ps_media_destroy(src);return 0;
}
int main(void){
    for(unsigned i=0;i<=1;i++)for(unsigned f=1;f<=2;f++)if(one(f,i))return 1;
    return 0;
}
