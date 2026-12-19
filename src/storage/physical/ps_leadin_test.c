/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_leadin.h"
#include "ps_optical_channel.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#define pid _getpid
#else
#include <unistd.h>
#define pid getpid
#endif

#define CHECK(x) do { if(!(x)) {fprintf(stderr,"lead-in check %d: %s\n",__LINE__,#x); exit(1);} } while(0)

static void test_cd(const char *path)
{
    const ps_86o_track tracks[]={{1,1,4,0,80,2048,0},{2,1,0,80,4,2352,2}};
    uint8_t raw[2448]={0},q[15*12],map[PS_CD_CHANNEL_BYTES];
    ps_86o *im=ps_86o_create(path,PS_CD,tracks,2);
    CHECK(im);
    for(unsigned i=0;i<84;i++) CHECK(ps_86o_append(im,raw,i<80 ? 2048 : 2352,NULL,0,NULL,0));
    CHECK(ps_86o_finish(im));
    im=ps_86o_open(path);
    CHECK(im && !ps_86o_dvd_pfi(im,raw));
    CHECK(!ps_86o_leadin_q(im,450000,raw) && !ps_86o_leadin_q(im,0,NULL));
    for(unsigned i=0;i<15;i++) {
        CHECK(ps_86o_leadin_q(im,i,q+12*i));
        CHECK(ps_86o_leadin_channel(im,i,map,sizeof map)==PS_CD_CHANNEL_BITS);
        CHECK(ps_channel_decode(PS_CD,map,PS_CD_CHANNEL_BITS,raw,sizeof raw));
        for(unsigned j=0;j<96;j++)
            CHECK(raw[2352+j]==((q[i*12+j/8]&(128u>>(j&7))) ? 0x40 : 0));
    }
    /* CRC constants from binascii.crc_hqx(bytes, 0) XOR 0xffff. */
    const uint8_t a0[]={0x41,0,0xa0,0,0,0,0,1,0,0,0x53,0x79};
    const uint8_t a1[]={0x01,0,0xa1,0,0,3,0,2,0,0,0xd1,0x32};
    const uint8_t a2[]={0x01,0,0xa2,0,0,6,0,0,3,9,0x90,0x0a};
    const uint8_t t1[]={0x41,0,1,0,0,9,0,0,2,0,0x6b,0x6d};
    CHECK(!memcmp(q,a0,12) && !memcmp(q+36,a1,12) && !memcmp(q+72,a2,12) && !memcmp(q+108,t1,12));
    CHECK(q[146]==2 && q[152]==3 && q[153]==5);
    CHECK(ps_86o_leadin_q(im,4500,raw) && raw[2]==0xa0 && raw[3]==1 && !raw[4] && !raw[5]);
    ps_86o_track t[2]={{0}};
    CHECK(!ps_86o_toc_read(im,t,1) && !t[0].number);
    CHECK(ps_86o_toc_read(im,t,2)==2);
    CHECK(t[0].first_lba==0 && t[0].sectors==80 && t[0].control==4 && t[0].sector_size==2048);
    CHECK(t[1].first_lba==80 && t[1].sectors==4 && !t[1].control && t[1].pregap==2);
    CHECK(!ps_86o_toc_decode(q,14,t,2) && !ps_86o_toc_decode(q,15,t,1));
    q[5]^=1; /* Bad first timestamp. */
    q[72+7]^=1; /* One bad lead-out copy. */
    CHECK(ps_86o_toc_decode(q,15,t,2)==2 && t[1].sectors==4);
    q[84+7]^=1;
    t[0].number=77;
    CHECK(!ps_86o_toc_decode(q,15,t,2) && t[0].number==77);
    ps_86o_close(im);
    CHECK(!remove(path));
}

static void test_boundaries(const char *path)
{
    ps_86o_track t[99],out[99];
    uint8_t q[12];
    for(unsigned i=0;i<99;i++) t[i]=(ps_86o_track){i+1,1,4,i*20,20,2048,0};
    ps_86o *im=ps_86o_create(path,PS_CD,t,99);
    CHECK(im && ps_86o_toc_read(im,out,99)==99 && out[98].first_lba==1960);
    CHECK(ps_86o_leadin_q(im,303,q) && q[2]==0x99 && q[4]==4 && q[5]==3);
    ps_86o_close(im);
    CHECK(!remove(path));
    t[1].session=2;
    im=ps_86o_create(path,PS_CD,t,2);
    CHECK(im && !ps_86o_toc_read(im,out,99) && !ps_86o_leadin_q(im,0,q));
    ps_86o_close(im);
    CHECK(!remove(path));
}

static void test_dvd(const char *path)
{
    ps_86o_track t={1,1,4,0,0x102,2048,0};
    uint8_t data[2048];
    ps_86o *im=ps_86o_create(path,PS_DVD,&t,1);
    CHECK(im && !ps_86o_toc_read(im,&t,1) && !ps_86o_leadin_q(im,0,data));
    CHECK(ps_86o_dvd_pfi(im,data));
    const uint8_t expected[2048]={1,2,1,0,0,3,0,0,0,3,1,1};
    CHECK(!memcmp(data,expected,sizeof data));
    ps_86o_close(im);
    CHECK(!remove(path));
}

int main(void)
{
    char path[80];
    snprintf(path,sizeof path,"ps_leadin_%lu.86o",(unsigned long)pid());
    test_cd(path);
    test_boundaries(path);
    test_dvd(path);
    puts("CD Q lead-in and single-layer DVD physical format tests passed");
    return 0;
}
