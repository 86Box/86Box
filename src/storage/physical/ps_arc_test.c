/* SPDX-License-Identifier: GPL-2.0-or-later
 * Exercise sparse reconstruction against the continuous-domain API.
 * A cold sector read, a full revolution and a partial overlay must agree. */
#include "physical_st412.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"%s line %d: %s\n",__func__,__LINE__,#x);exit(1);}}while(0)
static int load(void *user,uint32_t first,unsigned n,uint8_t *bytes){
    ++*(unsigned *)user;
    for(unsigned j=0;j<n;j++)
        for(unsigned i=0;i<512;i++)bytes[512*j+i]=(uint8_t)((i*13)^(first+j)^((first+j)>>8));
    return 1;
}
static void check_window(ps_platter *p,unsigned c,unsigned h,uint64_t start,uint64_t len,
                         const ps_domain *full,unsigned count,ps_domain *out){
    ps_window w;
    CHECK(ps_platter_scan(p,c,h,start,len,out,PS_DOMAIN_LIMIT,&w));
    unsigned i=0;
    while(i<count&&full[i].at<start)i++;
    CHECK(w.initial==full[i?i-1:count-1].level);
    for(unsigned j=0;j<w.count;j++){
        const ps_domain *ref=&full[(i+j)%count];
        CHECK(out[j].at==((ref->at-start)&PS_MASK)&&out[j].at<len);
        CHECK(out[j].level==ref->level&&out[j].born==ref->born&&out[j].width==ref->width);
    }
    CHECK(w.count==count||((full[(i+w.count)%count].at-start)&PS_MASK)>=len);
}
static void run(unsigned fmt){
    ps_config config;
    CHECK(ps_profile_config(&config,"seagate-st225",48000));
    unsigned spt=fmt==PS_MFM?17:26,calls=0;
    ps_medium *src=ps_media_create(&config,fmt,4,spt,2);
    ps_port *port=ps_port_open(src,NULL,615,0,load,&calls);
    CHECK(port);
    ps_platter *p=ps_port_platter(port);
    ps_domain *full=malloc(sizeof(*full)*PS_DOMAIN_LIMIT),*tmp=malloc(sizeof(*tmp)*PS_DOMAIN_LIMIT);
    CHECK(full&&tmp);
    ps_window w;
    CHECK(ps_platter_scan(p,301,1,0,PS_TURN,full,PS_DOMAIN_LIMIT,&w)&&w.count>1000);
    for(unsigned i=0;i<4;i++)CHECK(ps_platter_scan(p,i,0,1,10,tmp,PS_DOMAIN_LIMIT,&(ps_window){0}));
    CHECK(calls==5);
    for(unsigned i=0;i<spt;i++){
        uint64_t edge=PS_TURN*((i*7)%spt)/spt;
        check_window(p,301,1,(edge-1)&PS_MASK,3,full,w.count,tmp);
        check_window(p,301,1,edge,PS_TURN/(2*spt),full,w.count,tmp);
        check_window(p,301,1,edge+1,PS_TURN/(3*spt),full,w.count,tmp);
    }
    CHECK(calls==6);
    check_window(p,301,1,PS_TURN-111111,PS_TURN,full,w.count,tmp);
    /* Partially seeded bands must retain separate source bytes despite
     * unrelated cold loads and a controller write into a third track. */
    unsigned first=400*4*spt;
    uint8_t bytes[512],expected[512];ps_transfer tr;
    ps_pass pass;
    CHECK(ps_media_pass(src,&pass,NULL,.5));
    for(unsigned i=0;i<4;i++)CHECK(ps_port_sector(port,first+i*spt,bytes,0,&pass,&tr));
    memset(expected,0xb7,512);
    CHECK(ps_port_sector(port,first+2*spt+1,expected,1,&pass,&tr));
    for(unsigned i=0;i<4;i++){
        unsigned lba=first+i*spt+spt-1;
        CHECK(ps_port_sector(port,lba,bytes,0,&pass,&tr));
        load(&(unsigned){0},lba,1,expected);
        CHECK(!memcmp(bytes,expected,512));
    }
    for(unsigned i=0;i<5;i++)CHECK(ps_port_sector(port,first+(i+6)*spt,bytes,0,&pass,&tr));
    CHECK(ps_port_sector(port,first+2*spt+1,bytes,0,&pass,&tr));
    for(unsigned i=0;i<512;i++)CHECK(bytes[i]==0xb7);
    /* Compare a fully resident reference against cold, overlapping
     * writes with missing source arcs. Keep the importer deterministic. */
    ps_medium *ref=ps_media_create(&config,fmt,4,spt,2);
    ps_port *other=ps_port_open(ref,NULL,615,0,load,&calls);
    CHECK(other);
    ps_platter *hot=ps_port_platter(other);
    CHECK(ps_platter_scan(hot,112,2,0,PS_TURN,full,PS_DOMAIN_LIMIT,&w));
    const uint64_t tile=PS_TURN/64;
    ps_gate gates[]={
        /* Constant saturated polarity removes every edge across several
         * tiles, including the seam. The powered-off suffix is untouched. */
        {57*tile,18*tile,14*tile,0,0,0,48,14,24,3600,17},
        {17*tile,13*tile,11*tile,0,0,0,48,14,24,3600,19},
        {25*tile+123,7*tile,5*tile,.12,.02,.4,18,14,22,3600,21},
        {62*tile,2*tile,2*tile,0,0,0,44,14,22,3600,23}
    };
    const ps_domain changes[]={{tile/5,27000,5,0},{tile,-29000,2,0}};
    for(unsigned k=0;k<sizeof gates/sizeof *gates;k++){
        for(unsigned j=0;j<5;j++)CHECK(ps_platter_scan(p,j,0,1,7,tmp,PS_DOMAIN_LIMIT,&w));
        unsigned n=k<2?0:2;
        CHECK(ps_platter_write(hot,112,2,gates+k,changes,n));
        CHECK(ps_platter_write(p,112,2,gates+k,changes,n));
        CHECK(ps_platter_scan(hot,112,2,0,PS_TURN,full,PS_DOMAIN_LIMIT,&w)&&w.count>1000);
        for(unsigned j=0;j<5;j++)CHECK(ps_platter_scan(p,j,0,1,7,tmp,PS_DOMAIN_LIMIT,&(ps_window){0}));
        check_window(p,112,2,0,tile,full,w.count,tmp);
        check_window(p,112,2,24*tile,2*tile,full,w.count,tmp);
        check_window(p,112,2,63*tile,3*tile,full,w.count,tmp);
        check_window(p,112,2,0,PS_TURN,full,w.count,tmp);
    }
    ps_port_close(other);ps_media_destroy(ref);
    free(tmp);free(full);ps_port_close(port);ps_media_destroy(src);
}
int main(void){run(PS_MFM);run(PS_RLL27);return 0;}
