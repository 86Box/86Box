/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "physical_media.h"
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <time.h>
#define CHECK(e) do { if(!(e)){fprintf(stderr,"%s line %d: %s\n",name,__LINE__,#e);return 1;} }while(0)

int main(void)
{
    const char *name="generic";
    uint8_t src[512],dst[512],unchanged[512];
    uint32_t seed=123456;
    ps_config c;
    CHECK(ps_defaults(&c,PS_HDD,48000) && !ps_media_create(&c,0,0,0,1));
    for(unsigned f=0;f<2;f++)for(unsigned id=1;ps_profile_name(id);id++){
        name=ps_profile_name(id);
        CHECK(ps_profile_config(&c,name,48000));
        c.fidelity=f;
        if(!ps_media_encoding(&c))continue;
        ps_medium *m=ps_media_create(&c,PS_AUTO_FORMAT,0,0,2);
        CHECK(m);
        ps_pass p;
        for(unsigned j=0;j<=10;j++){
            for(int i=0;i<512;i++){seed=1664525*seed+1013904223;src[i]=seed>>24;}
            CHECK(ps_media_pass(m,&p,NULL,j/10.));
            CHECK(ps_media_write(m,j,src,&p)==PS_SECTOR_OK);
            CHECK(ps_media_read(m,j,NULL,dst,&p)==PS_SECTOR_OK && !memcmp(src,dst,512));
        }
        ps_recording r;
        CHECK(ps_media_report(m,&r) && r.cached && r.transitions>1000 && r.detected>=1000);
        if(!strcmp(name,"seagate-st225"))CHECK(r.precomp_ns==12);
        if(!strcmp(name,"seagate-st3120a"))CHECK(r.clock_hz==22e6 && r.encoding==PS_RLL27);
        float ma[640],mv[640];
        CHECK(ps_media_scope(m,r.payload_cell,.0625,640,ma,mv));
        double swing=0;
        for(unsigned i=0;i<640;i++)swing+=fabs(ma[i]*mv[i]);
        CHECK(swing>1 && isfinite(swing));
        CHECK(ps_media_read(m,0,NULL,dst,&p)==PS_SECTOR_ABSENT);
        memset(dst,0xaa,512);memcpy(unchanged,dst,512);
        p.offtrack=1;
        CHECK(ps_media_read(m,10,src,dst,&p)==PS_SECTOR_UNREADABLE && !memcmp(dst,unchanged,512));
        p.offtrack=0;p.pass++;
        CHECK(ps_media_read(m,10,NULL,dst,&p)==PS_SECTOR_OK && !memcmp(src,dst,512));
        p.write_ma=4;
        CHECK(ps_media_write(m,10,src,&p)==PS_SECTOR_OK);
        p.write_ma=35;
        CHECK(ps_media_read(m,10,src,dst,&p)==PS_SECTOR_UNREADABLE);
        CHECK(ps_media_write(m,10,src,&p)==PS_SECTOR_OK);
        CHECK(ps_media_read(m,10,NULL,dst,&p)==PS_SECTOR_OK);
        src[500]^=128;
        CHECK(ps_media_read(m,10,src,dst,&p)==PS_SECTOR_OK && !memcmp(src,dst,512));
        CHECK(ps_media_report(m,&r)&&!r.cached);
        ps_media_destroy(m);
    }
    name="seagate-st225";
    for(unsigned f=0;f<2;f++)for(unsigned fmt=1;fmt<=2;fmt++){
        CHECK(ps_profile_config(&c,name,48000));c.fidelity=f;
        ps_medium *m=ps_media_create(&c,fmt,4,0,8);
        ps_pass p;
        CHECK(ps_media_pass(m,&p,NULL,.87));
        clock_t start=clock();
        for(unsigned j=0;j<320;j++){
            src[j%512]^=j;
            CHECK(ps_media_read(m,j,src,dst,&p)==PS_SECTOR_OK && !memcmp(src,dst,512));
        }
        double elapsed=(clock()-start)/(double)CLOCKS_PER_SEC;
        printf("Mode %u format %u cold sectors/s %.0f\n",f,fmt,320./(elapsed+.00001));
        ps_media_destroy(m);
    }
    return 0;
}
