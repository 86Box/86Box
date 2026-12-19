/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_86o.h"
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

#define CHECK(x) do { if(!(x)) { fprintf(stderr,"86O check %d: %s\n",__LINE__,#x); exit(1); } } while(0)

static void pattern(uint8_t *p,unsigned n,unsigned seed)
{
    while(n--) {
        seed=1664525u*seed+1013904223u;
        *p++=(uint8_t)(seed>>24);
    }
}

static void toggle(const char *path,long offset)
{
    FILE *f=fopen(path,"r+b");
    CHECK(f && !fseek(f,offset,offset<0 ? SEEK_END : SEEK_SET));
    int ch=fgetc(f);
    CHECK(ch!=EOF && !fseek(f,-1,SEEK_CUR) && fputc(ch^0x40,f)!=EOF && !fclose(f));
}

static long length(const char *path)
{
    FILE *f=fopen(path,"rb");
    CHECK(f && !fseek(f,0,SEEK_END));
    long n=ftell(f);
    CHECK(n>0 && !fclose(f));
    return n;
}

static void roundtrip(unsigned kind)
{
    char path[80];
    snprintf(path,sizeof path,"ps_86o_tracks_%lu_%u.86o",(unsigned long)test_pid(),kind);
    const int cd=kind==PS_CD;
    const unsigned bits=cd ? PS_CD_CHANNEL_BITS : PS_DVD_CHANNEL_BITS;
    const ps_86o_track tracks[]={{1,1,4,0,35,2048,0},
                                 {2,1,cd ? 0u : 4u,35,27,cd ? 2352u : 2366u,cd ? 2u : 0u},
                                 {3,cd ? 2u : 1u,4,62,7,cd ? 2448u : 2048u,0}};
    ps_86o_track bad=tracks[0];
    bad.first_lba=1;
    CHECK(!ps_86o_create(path,kind,&bad,1));
    CHECK(!ps_86o_create(path,PS_HDD,tracks,3));
    CHECK(!ps_86o_create(path,kind,tracks,PS_86O_MAX_TRACKS+1));
    ps_86o *o=ps_86o_create(path,kind,tracks,3);
    CHECK(o && !ps_86o_verify(o));
    uint8_t input[PS_86O_MAX_BYTES]={0},output[PS_86O_MAX_BYTES];
    uint8_t sparse[PS_CD_CHANNEL_BYTES],dense[PS_CD_CHANNEL_BYTES],map[PS_CD_CHANNEL_BYTES];
    const ps_86o_defect loss[]={{0,103,-209,32154},{bits-1,1,77,0}};
    ps_86o_defect wrong={bits-1,2,0,32768};
    CHECK(!ps_86o_append(o,input,2048,&wrong,1,NULL,0));
    CHECK(!ps_86o_append(o,input,2048,loss,PS_86O_MAX_DEFECTS+1,NULL,0));
    CHECK(!ps_86o_append(o,input,2048,NULL,0,sparse,bits-1));
    CHECK(!ps_86o_append(o,input,2049,NULL,0,NULL,0));
    pattern(dense,bits/8,97);
    for(unsigned i=0;i<69;i++) {
        const unsigned n=tracks[i<35 ? 0 : i<62 ? 1 : 2].sector_size;
        pattern(input,n,i);
        if(i==32) {
            CHECK(ps_channel_encode_lba(kind,i,input,n,sparse,sizeof sparse)==(int)bits);
            sparse[0]^=0x40;
            sparse[bits/8-1]^=1;
            CHECK(ps_86o_append(o,input,n,loss,2,sparse,bits));
        } else if(i==68) CHECK(ps_86o_append(o,input,n,NULL,0,dense,bits));
        else CHECK(ps_86o_append(o,input,n,NULL,0,NULL,0));
    }
    CHECK(!ps_86o_append(o,input,2048,NULL,0,NULL,0));
    CHECK(ps_86o_finish(o));
    CHECK(!ps_86o_create(path,kind,tracks,3));
    o=ps_86o_open(path);
    CHECK(o && ps_86o_verify(o) && ps_86o_sectors(o)==69 && ps_86o_kind(o)==kind);
    CHECK(ps_86o_tracks(o)==3);
    ps_86o_track t;
    for(unsigned i=0;i<3;i++) {
        CHECK(ps_86o_track_get(o,i,&t));
        CHECK(t.number==i+1 && t.session==tracks[i].session && t.pregap==tracks[i].pregap);
        CHECK(t.sector_size==tracks[i].sector_size && t.first_lba==tracks[i].first_lba);
    }
    CHECK(!ps_86o_track_get(o,3,&t));
    CHECK(!ps_86o_read(o,69,output,sizeof output));
    CHECK(!ps_86o_read(o,0,output,2047));
    CHECK(ps_86o_defects(o,UINT32_MAX,NULL,0)==-1);
    CHECK(ps_86o_override(o,32,map,1)==-1);
    for(unsigned k=0;k<69;k++) {
        const unsigned i=(k*29)%69;
        const unsigned n=tracks[i<35 ? 0 : i<62 ? 1 : 2].sector_size;
        pattern(input,n,i);
        CHECK(ps_86o_read(o,i,output,sizeof output)==(int)n && !memcmp(input,output,n));
        CHECK(ps_86o_defects(o,i,NULL,0)==(i==32 ? 2 : 0));
        CHECK(ps_86o_override(o,i,NULL,0)==(i==32 || i==68 ? (int)bits : 0));
        if(i==32 || i==68) {
            CHECK(ps_86o_override(o,i,map,sizeof map)==(int)bits);
            CHECK(!memcmp(map,i==32 ? sparse : dense,bits/8));
        }
    }
    ps_86o_defect d[2];
    CHECK(ps_86o_defects(o,32,d,1)==-1 && ps_86o_defects(o,32,d,2)==2);
    CHECK(d[0].edge_shift_q8==-209 && d[0].reflectivity_q15==32154 &&
          d[1].first_cell==bits-1 && d[1].cell_count==1 && !d[1].reflectivity_q15);
    ps_86o_close(o);
    toggle(path,4);
    CHECK(!ps_86o_open(path));
    toggle(path,4);
    toggle(path,65);
    CHECK(!ps_86o_open(path));
    toggle(path,65);
    toggle(path,-1);
    o=ps_86o_open(path);
    CHECK(o && !ps_86o_verify(o) && !ps_86o_read(o,68,output,sizeof output));
    CHECK(ps_86o_read(o,1,output,sizeof output)==2048);
    ps_86o_close(o);
    CHECK(!remove(path));

    /* A sparse edit to a noisy sector should not cost a full channel map. */
    t=(ps_86o_track){1,1,4,0,1,2048,0};
    o=ps_86o_create(path,kind,&t,1);
    pattern(input,2048,373);
    CHECK(o && ps_channel_encode_lba(kind,0,input,2048,sparse,sizeof sparse)==(int)bits);
    sparse[42]^=1;
    CHECK(ps_86o_append(o,input,2048,NULL,0,sparse,bits) && ps_86o_finish(o));
    CHECK(length(path)<2300);
    CHECK(!remove(path));
    sparse[42]^=1;
    o=ps_86o_create(path,kind,&t,1);
    CHECK(o && ps_86o_append(o,input,2048,NULL,0,sparse,bits) && ps_86o_finish(o));
    CHECK(length(path)<2300);
    o=ps_86o_open(path);
    CHECK(o && ps_86o_override(o,0,map,sizeof map)==(int)bits && !memcmp(map,sparse,bits/8));
    ps_86o_close(o);
    CHECK(!remove(path));
}

static void check_pregap(void)
{
    char path[80];
    snprintf(path,sizeof path,"ps_86o_pregap_%lu.86o",(unsigned long)test_pid());
    const ps_86o_track tracks[]={{1,1,0,0,6,2352,0},{2,1,0,6,3,2352,2}};
    uint8_t input[2352]={0},map[PS_CD_CHANNEL_BYTES],expected[PS_CD_CHANNEL_BYTES];
    ps_86o *o=ps_86o_create(path,PS_CD,tracks,2);
    CHECK(o);
    for(unsigned i=0;i<9;i++) {
        const unsigned track=i<4 ? 1 : 2;
        const int relative=(int)i-(track==2 ? 6 : 0);
        CHECK(ps_channel_encode_track(PS_CD,i,track,0,relative,input,sizeof input,
                                       expected,sizeof expected)==PS_CD_CHANNEL_BITS);
        CHECK(ps_86o_nominal(o,i,input,sizeof input,map,sizeof map)==PS_CD_CHANNEL_BITS);
        CHECK(!memcmp(map,expected,sizeof map));
        CHECK(ps_86o_append(o,input,sizeof input,NULL,0,map,PS_CD_CHANNEL_BITS));
    }
    CHECK(ps_86o_finish(o));
    o=ps_86o_open(path);
    CHECK(o && ps_86o_verify(o) && !ps_86o_nominal(o,9,input,sizeof input,map,sizeof map));
    ps_86o_close(o);
    CHECK(!remove(path));
}

int main(void)
{
    roundtrip(PS_CD);
    roundtrip(PS_DVD);
    check_pregap();
    const unsigned long pid=(unsigned long)test_pid();
    char src[80],dst[80],image[80];
    snprintf(src,sizeof src,"ps_86o_src_%lu.iso",pid);
    snprintf(dst,sizeof dst,"ps_86o_dst_%lu.iso",pid);
    snprintf(image,sizeof image,"ps_86o_image_%lu.86o",pid);
    FILE *f=fopen(src,"wbx");
    uint8_t sector[2048]={0};
    CHECK(f);
    for(unsigned i=0;i<65;i++) CHECK(fwrite(sector,1,sizeof sector,f)==sizeof sector);
    CHECK(!fclose(f));
    CHECK(ps_86o_pack_iso(src,image,PS_DVD));
    CHECK(length(image)<1000 && !ps_86o_pack_iso(src,image,PS_CD));
    CHECK(ps_86o_unpack_iso(image,dst) && length(dst)==length(src));
    f=fopen(dst,"rb");
    CHECK(f);
    for(unsigned i=0;i<65*2048;i++) CHECK(fgetc(f)==0);
    CHECK(!fclose(f) && !remove(src) && !remove(dst) && !remove(image));
    const ps_86o_track t={1,1,4,0,2,2048,0};
    ps_86o *o=ps_86o_create(image,PS_CD,&t,1);
    CHECK(o && ps_86o_append(o,sector,2048,NULL,0,NULL,0));
    CHECK(!ps_86o_finish(o) && !ps_86o_open(image));
    CHECK(!remove(image));
    puts("86O mixed tracks, defects, sparse and literal transitions, corruption and ISO passed.");
    return 0;
}
