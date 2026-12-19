/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_optical_media.h"
#include "ps_optical_channel.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) {fprintf(stderr,"media line %d: %s\n",__LINE__,#x); return 1;} } while(0)

/* A legacy sparse map uses the original sector-local encoder. Retag
 * the header and checksum to reproduce a revision 1 file. */
static int legacy(unsigned kind,const char *path)
{
    const ps_86o_track track={1,1,4,0,3,2048,0};
    uint8_t src[2048]={0x86,0x0f},dst[2048],map[PS_CD_CHANNEL_BYTES],h[64];
    int bits=ps_channel_encode_lba(kind,1,src,sizeof src,map,sizeof map);
    ps_86o *w=ps_86o_create(path,kind,&track,1);
    CHECK(w && bits>0);
    for(unsigned i=0;i<3;i++)
        CHECK(ps_86o_append(w,src,sizeof src,NULL,0,i==1?map:NULL,i==1?bits:0));
    CHECK(ps_86o_finish(w));
    FILE *f=fopen(path,"r+b");
    CHECK(f && fread(h,1,sizeof h,f)==sizeof h && h[32]==2);
    h[32]=1;
    uint32_t hash=2166136261u;
    for(unsigned i=0;i<60;i++) hash=(hash^h[i])*16777619u;
    for(unsigned i=0;i<4;i++) h[60+i]=(uint8_t)(hash>>(8*i));
    rewind(f);
    CHECK(fwrite(h,1,sizeof h,f)==sizeof h && !fclose(f));
    ps_86o *im=ps_86o_open(path);
    CHECK(im && ps_86o_verify(im));
    for(unsigned full=0;full<=1;full++)
        for(unsigned i=0;i<3;i++) {
            CHECK(ps_86o_readback(im,i,full,dst,sizeof dst)==sizeof dst);
            CHECK(!memcmp(src,dst,sizeof src));
        }
    ps_86o_close(im);
    CHECK(!remove(path));
    return 0;
}

static int exercise(unsigned kind,const char *path)
{
    const ps_86o_track track={1,1,4,0,40,2048,0};
    const unsigned n=kind==PS_CD ? PS_CD_CHANNEL_BITS : PS_DVD_CHANNEL_BITS;
    uint8_t src[2048], dst[2048], override[PS_CD_CHANNEL_BYTES];
    uint8_t nominal[PS_CD_CHANNEL_BYTES], sensed[PS_CD_CHANNEL_BYTES];
    for(unsigned i=0;i<sizeof src;i++) src[i]=(uint8_t)(i*83+i/109);
    ps_86o *w=ps_86o_create(path,kind,&track,1);
    CHECK(w);
    for(unsigned i=0;i<track.sectors;i++)
        CHECK(ps_86o_append(w,src,sizeof src,NULL,0,NULL,0));
    CHECK(ps_86o_finish(w));
    ps_86o *base=ps_86o_open(path);
    CHECK(base && ps_86o_transitions(base,1,0,override,sizeof override)==n);
    ps_86o_close(base);
    CHECK(!remove(path));
    w=ps_86o_create(path,kind,&track,1);
    CHECK(w);
    const ps_86o_defect loss={0,n,0,0};
    CHECK(ps_86o_append(w,src,sizeof src,NULL,0,NULL,0));
    CHECK(ps_86o_append(w,src,sizeof src,NULL,0,override,n));
    for(unsigned i=2;i<34;i++) {
        int damaged=i>=16 && i<32;
        CHECK(ps_86o_append(w,src,sizeof src,damaged?&loss:NULL,damaged,NULL,0));
    }
    override[7]^=4;
    CHECK(ps_86o_append(w,src,sizeof src,NULL,0,override,n));
    for(unsigned i=35;i<track.sectors;i++)
        CHECK(ps_86o_append(w,src,sizeof src,NULL,0,NULL,0));
    CHECK(ps_86o_finish(w));
    ps_86o *im=ps_86o_open(path);
    CHECK(im && ps_86o_verify(im));
    CHECK(ps_86o_transitions(im,18,0,nominal,sizeof nominal)==n);
    CHECK(ps_86o_transitions(im,18,1,sensed,sizeof sensed)==n);
    CHECK(memcmp(nominal,sensed,n/8));
    CHECK(ps_86o_transitions(im,34,0,sensed,sizeof sensed)==n);
    CHECK(!memcmp(override,sensed,n/8));
    for(unsigned full=0;full<=1;full++) {
        for(unsigned j=0;j<2;j++) {
            CHECK(ps_86o_readback(im,j,full,dst,sizeof dst)==sizeof dst);
            CHECK(!memcmp(dst,src,sizeof src));
        }
        memset(dst,0x33,sizeof dst);
        CHECK(!ps_86o_readback(im,18,full,dst,sizeof dst) && dst[0]==0x33);
        CHECK(!ps_86o_readback(im,0,full,dst,10));
        CHECK(!ps_86o_readback(im,40,full,dst,sizeof dst));
    }
    ps_86o_close(im);
    CHECK(!remove(path));
    return 0;
}
int main(void)
{
    return exercise(PS_CD,"test-media-cd.86o") || exercise(PS_DVD,"test-media-dvd.86o") ||
           legacy(PS_CD,"test-media-cd.86o") || legacy(PS_DVD,"test-media-dvd.86o");
}
