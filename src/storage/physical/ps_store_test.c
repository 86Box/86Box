/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "physical_st412.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>

#define CHECK(x) do { if(!(x)){fprintf(stderr,"%s:%d %s\n",name,__LINE__,#x);return 1;} }while(0)

static int test(unsigned fmt,unsigned flags)
{
    const char *name=fmt==1?"seagate-st225":"seagate-st3120a";
    char path[128];
    snprintf(path,sizeof path,"retention-test-%u-%u-%llu-%lu.86d",fmt,flags,
             (unsigned long long)time(NULL),(unsigned long)clock());
    ps_config c;
    CHECK(ps_profile_config(&c,name,48000));
    ps_medium *m=ps_media_create(&c,fmt,0,0,2);
    CHECK(m&&!ps_media_attach(m,path,615,flags|PS_STORE_MANUAL|PS_STORE_EXISTING));
    CHECK(!fopen(path,"rb"));
    CHECK(ps_media_attach(m,path,615,flags|PS_STORE_MANUAL));
    ps_pass p;
    ps_retention h;
    ps_recording r;
    uint8_t src[512],dst[512],before[512];
    const uint8_t *back=flags&PS_STORE_BACKED?src:NULL;
    for(unsigned i=0;i<512;i++)src[i]=(uint8_t)(i*127+13);
    CHECK(ps_media_pass(m,&p,NULL,.8));
    p.write_ma=4;
    CHECK(ps_media_write(m,3,src,&p)==PS_SECTOR_OK);
    p.write_ma=32;p.offtrack=.06;
    CHECK(ps_media_write(m,4,src,&p)==PS_SECTOR_OK);
    p.offtrack=0;
    CHECK(ps_media_read(m,4,NULL,dst,&p)==PS_SECTOR_OK);
    float orig[768],aged[768],fresh[768];
    CHECK(ps_media_scope(m,960,.0625,768,NULL,orig));
    for(unsigned i=5;i<80;i++)CHECK(ps_media_read(m,i,src,dst,&p)==PS_SECTOR_OK);
    memset(dst,0x55,512);memcpy(before,dst,512);
    CHECK(ps_media_read(m,3,back,dst,&p)==PS_SECTOR_UNREADABLE&&!memcmp(dst,before,512));
    CHECK(ps_media_retention(m,&h)&&h.restored);
    CHECK(ps_media_read(m,4,back,dst,&p)==PS_SECTOR_OK);
    CHECK(ps_media_scope(m,960,.0625,768,NULL,fresh)&&!memcmp(orig,fresh,sizeof orig));
    CHECK(ps_media_age(m,40)&&!ps_media_age(m,-1));
    CHECK(ps_media_read(m,4,back,dst,&p)==PS_SECTOR_OK);
    CHECK(ps_media_scope(m,960,.0625,768,NULL,aged));
    double a=0,b=0;
    for(int i=0;i<768;i++){a+=orig[i]*orig[i];b+=aged[i]*aged[i];}
    CHECK(b<a);
    CHECK(ps_media_damage(m,7,1600,200,1));
    CHECK(ps_media_read(m,7,src,dst,&p)==PS_SECTOR_UNREADABLE);
    CHECK(ps_media_write(m,7,src,&p)==PS_SECTOR_OK);
    CHECK(ps_media_read(m,7,back,dst,&p)==PS_SECTOR_UNREADABLE);
    ps_media_destroy(m);
    c.seed+=101;
    m=ps_media_create(&c,fmt,0,0,1);
    CHECK(m&&!ps_media_attach(m,path,616,flags|PS_STORE_MANUAL));
    CHECK(ps_media_attach(m,path,615,flags|PS_STORE_MANUAL|PS_STORE_READONLY));
    CHECK(!ps_media_age(m,3)&&!ps_media_damage(m,7,0,0,0));
    CHECK(ps_media_write(m,4,src,&p)==PS_SECTOR_INVALID);
    CHECK(ps_media_read(m,3,back,dst,&p)==PS_SECTOR_UNREADABLE);
    CHECK(ps_media_read(m,4,back,dst,&p)==PS_SECTOR_OK&&!memcmp(src,dst,512));
    CHECK(ps_media_retention(m,&h)&&h.readonly&&h.restored&&h.years==40);
    CHECK(ps_media_scope(m,960,.0625,768,NULL,fresh)&&!memcmp(aged,fresh,sizeof aged));
    CHECK(ps_media_read(m,7,back,dst,&p)==PS_SECTOR_UNREADABLE);
    CHECK(ps_media_retention(m,&h)&&h.defect_depth==1&&h.years==0);
    ps_media_destroy(m);
    c.fidelity=PS_DETAILED;
    m=ps_media_create(&c,fmt,0,0,1);
    CHECK(ps_media_attach(m,path,615,flags|PS_STORE_MANUAL|PS_STORE_EXISTING));
    if(fmt==PS_MFM){
        /* Simulate a missing file at the track port's second open. */
        char missing[160];
        snprintf(missing,sizeof missing,"%s.missing.86d",path);
        CHECK(!ps_port_open(m,missing,615,0,NULL,NULL));
        CHECK(!fopen(missing,"rb"));
        ps_port *port=ps_port_open(m,path,615,0,NULL,NULL);
        CHECK(port);
        ps_port_close(port);
    }
    CHECK(ps_media_damage(m,7,0,0,0)&&ps_media_read(m,7,back,dst,&p)==PS_SECTOR_OK);
    CHECK(ps_media_read(m,4,back,dst,&p)==PS_SECTOR_OK);
    CHECK(ps_media_report(m,&r)&&r.rms_ma>20);
    CHECK(ps_media_write(m,4,src,&p)==PS_SECTOR_OK);
    CHECK(ps_media_retention(m,&h)&&h.years==0);
    CHECK(ps_media_read(m,580,src,dst,&p)==PS_SECTOR_OK);
    CHECK(ps_media_retention(m,&h)&&h.years==40);
    src[0]^=1;
    CHECK(ps_media_read(m,3,src,dst,&p)==PS_SECTOR_OK&&!memcmp(src,dst,512));
    CHECK(ps_media_read(m,7,back,dst,&p)==PS_SECTOR_OK);
    src[0]^=1;
    CHECK(ps_media_read(m,3,src,dst,&p)==PS_SECTOR_OK&&!memcmp(src,dst,512));
    ps_media_destroy(m);
    m=ps_media_reopen(path,0);
    CHECK(m&&ps_media_elapsed(m)==40);
    p.age_years=25;p.dropout_cell=1100;p.dropout_width=140;p.dropout_depth=1;
    CHECK(ps_media_write(m,1,src,&p)==PS_SECTOR_OK);
    CHECK(ps_media_read(m,1,back,dst,&p)==PS_SECTOR_UNREADABLE);
    CHECK(ps_media_scope(m,960,.0625,768,NULL,orig));
    ps_media_destroy(m);
    m=ps_media_reopen(path,1);
    CHECK(m&&ps_media_pass(m,&p,NULL,.8));
    CHECK(ps_media_read(m,1,back,dst,&p)==PS_SECTOR_UNREADABLE);
    CHECK(ps_media_retention(m,&h)&&h.years==25);
    CHECK(ps_media_scope(m,960,.0625,768,NULL,fresh)&&!memcmp(orig,fresh,sizeof orig));
    ps_media_destroy(m);
    CHECK(!remove(path));
    printf("%s %s 40-year RMS ratio %.6f\n",name,flags?"image":"standalone",sqrt(b/a));
    return 0;
}
int main(void)
{
    for(unsigned fmt=1;fmt<=2;fmt++)
        for(unsigned backed=0;backed<=1;backed++)
            if(test(fmt,backed))return 1;
    return 0;
}
